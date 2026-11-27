"""Multi-step DAG execution orchestrator for reviewed semantic plans.

This module composes the existing single-writer publication gateway into a
task-level DAG executor.  It never implements archive semantics, accepts
arbitrary tool names, delegates to quarantined entries or launches the
original application.
"""

from __future__ import annotations

from hashlib import sha256
import json
from typing import Any, Callable, Mapping

from ..errors import APIError
from .models import (
    CompiledPlan,
    InvokeRailwayWriterRequest,
    PlanAction,
)
from .outcomes import _verify_plan_hash
from .publication import publish


# ---------------------------------------------------------------------------
# Topological sort
# ---------------------------------------------------------------------------

def _topological_order(plan: CompiledPlan) -> list[PlanAction]:
    """Return plan actions in dependency order (leaves first).

    Raises ValueError when the plan contains a cycle.
    """
    actions = {row.action_id: row for row in plan.actions}
    state: dict[str, bool] = {}
    order: list[PlanAction] = []

    def visit(action_id: str, active: tuple[str, ...] = ()):
        if action_id in state:
            return
        if action_id in active:
            raise ValueError(
                f"The compiled plan contains a dependency cycle involving {action_id!r}."
            )
        action = actions[action_id]
        active = (*active, action_id)
        for dep in action.depends_on:
            if dep not in actions:
                raise ValueError(
                    f"Plan action {action_id!r} depends on unknown action {dep!r}."
                )
            visit(dep, active)
        state[action_id] = True
        order.append(action)

    for action_id in actions:
        visit(action_id)
    return order


# ---------------------------------------------------------------------------
# Step hashing
# ---------------------------------------------------------------------------

def _step_hash(
    action: PlanAction,
    arguments: dict[str, Any],
    tool_name: str | None = None,
) -> str:
    """Compute a deterministic hash for one step's identity."""
    selected = (
        tool_name
        if tool_name is not None
        else (
            action.inputs.get("implementation_tools", [None])[0]
            if action.inputs.get("implementation_tools")
            else None
        )
    )
    payload = {
        "action_id": action.action_id,
        "capability_id": action.capability_id,
        "tool_name": selected,
        "arguments": arguments,
    }
    return sha256(
        json.dumps(payload, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode(
            "utf-8"
        )
    ).hexdigest()


# ---------------------------------------------------------------------------
# Receipt model
# ---------------------------------------------------------------------------

def _make_receipt(
    *,
    step_hash: str,
    action: PlanAction,
    status: str,
    tool_name: str | None = None,
    result: dict[str, Any] | None = None,
    rollback_action: dict[str, Any] | None = None,
    error: str | None = None,
) -> dict[str, Any]:
    selected = (
        tool_name
        if tool_name is not None
        else (
            action.inputs.get("implementation_tools", [None])[0]
            if action.inputs.get("implementation_tools")
            else None
        )
    )
    return {
        "schema_version": 1,
        "step_hash": step_hash,
        "action_id": action.action_id,
        "capability_id": action.capability_id,
        "tool_name": selected,
        "status": status,
        "publication": action.publication,
        "result": result,
        "rollback_action": rollback_action,
        "error": error,
    }


def _validate_step_inputs(
    plan: CompiledPlan,
    step_inputs: Mapping[str, Any] | None,
) -> Mapping[str, Any]:
    if not step_inputs:
        return {}
    known = {row.action_id for row in plan.actions}
    unknown = sorted(set(step_inputs) - known)
    if unknown:
        raise APIError(
            "RAILWAY_PLAN_ACTION",
            "step_inputs references an action outside the compiled plan.",
            {"unknown_action_ids": unknown},
        )
    return step_inputs


def _resolve_step(
    action: PlanAction,
    step_inputs: Mapping[str, Any],
) -> tuple[str | None, dict[str, Any], str | None]:
    """Resolve effective tool name and merged arguments without mutating plan."""
    allowed_tools = action.inputs.get("implementation_tools", [])
    if not isinstance(allowed_tools, list):
        allowed_tools = []
    override = step_inputs.get(action.action_id)
    chosen_tool: str | None = None
    override_args: dict[str, Any] = {}
    if override is not None:
        if hasattr(override, "tool_name"):
            chosen_tool = override.tool_name
            override_args = dict(override.arguments)
        elif isinstance(override, Mapping):
            chosen_tool = override.get("tool_name")
            override_args = dict(override.get("arguments") or {})
    arguments = dict(action.inputs.get("arguments", {}))
    arguments.update(override_args)
    if chosen_tool is not None:
        if chosen_tool not in allowed_tools:
            return (
                chosen_tool,
                arguments,
                f"Selected tool {chosen_tool!r} is not named by plan action {action.action_id!r}.",
            )
        return chosen_tool, arguments, None
    default_tool = allowed_tools[0] if allowed_tools else None
    return default_tool, arguments, None


def _step_saved(result: dict[str, Any] | None) -> bool:
    if not isinstance(result, dict):
        return False
    if result.get("saved") is True:
        return True
    publication = result.get("publication")
    return isinstance(publication, dict) and publication.get("saved") is True


# ---------------------------------------------------------------------------
# Rollback registry
# ---------------------------------------------------------------------------

# A rollback action is a dict with keys:
#   tool_name: str          – the writer that can undo the step
#   arguments: dict         – arguments to pass to that writer
# Rollback actions are executed in reverse topological order.

def _default_rollback(action: PlanAction, result: dict[str, Any]) -> dict[str, Any] | None:
    """Derive a rollback action from a completed step result.

    Returns None when the step does not support automatic rollback.
    """
    # For writers that produce a fresh archive (atomic_no_replace), the
    # rollback is simply deleting the newly created file.  We express this
    # as a metadata-only instruction; the actual file deletion is performed
    # by the caller, not by this orchestrator.
    if not isinstance(result, dict):
        return None
    publication = (
        result.get("publication")
        if isinstance(result.get("publication"), dict)
        else result
    )
    inner = (
        result.get("result")
        if isinstance(result.get("result"), dict)
        else {}
    )
    atomic = (
        publication.get("atomic_no_replace") is True
        or inner.get("atomic_no_replace") is True
        or result.get("atomic_no_replace") is True
        or publication.get("commit_completed") is True
    )
    target_path = (
        publication.get("target_path")
        or inner.get("target_path")
        or result.get("target_path")
    )
    if target_path and atomic:
        return {
            "tool_name": "__delete_fresh_target__",
            "arguments": {"target_path": target_path},
        }
    target_directory = (
        publication.get("target_directory")
        or inner.get("target_directory")
        or result.get("target_directory")
    )
    if target_directory and atomic:
        return {
            "tool_name": "__delete_fresh_target_directory__",
            "arguments": {"target_directory": target_directory},
        }
    # For writers that mutate an existing archive, we cannot synthesize a
    # rollback without a prior snapshot.  Return None to signal that
    # rollback must be handled externally.
    return None


# ---------------------------------------------------------------------------
# Public API
# ---------------------------------------------------------------------------

def preview_plan(
    plan: CompiledPlan,
    *,
    expected_plan_id: str,
    registered_tools: Mapping[str, Any],
    dispatch: Callable[[str, dict[str, Any]], Any],
    step_inputs: Mapping[str, Any] | None = None,
) -> dict[str, Any]:
    """Execute a plan in preview mode.

    Each action is dispatched with ``preview_only=True`` (when the underlying
    tool supports it) so no native archive is written.  The orchestrator
    returns per-step receipts and a composite preview receipt.
    """
    if plan.plan_id != expected_plan_id:
        raise APIError(
            "RAILWAY_PLAN_MISMATCH",
            "Expected plan hash differs from the compiled plan.",
        )
    try:
        _verify_plan_hash(plan)
    except ValueError as exc:
        raise APIError("RAILWAY_PLAN_MISMATCH", str(exc)) from exc

    resolved_inputs = _validate_step_inputs(plan, step_inputs)
    ordered = _topological_order(plan)
    receipts: list[dict[str, Any]] = []
    for action in ordered:
        tool_name, arguments, selection_error = _resolve_step(action, resolved_inputs)
        if selection_error is not None:
            receipts.append(
                _make_receipt(
                    step_hash=_step_hash(action, arguments, tool_name),
                    action=action,
                    tool_name=tool_name,
                    status="failed",
                    error=selection_error,
                )
            )
            continue
        if tool_name is None:
            receipts.append(
                _make_receipt(
                    step_hash=_step_hash(action, {}),
                    action=action,
                    status="skipped",
                    error="No implementation tool named by the plan action.",
                )
            )
            continue
        tool = registered_tools.get(tool_name)
        if tool is None:
            receipts.append(
                _make_receipt(
                    step_hash=_step_hash(action, arguments, tool_name),
                    action=action,
                    tool_name=tool_name,
                    status="failed",
                    error=f"Tool {tool_name!r} is not registered.",
                )
            )
            continue
        model_fields = getattr(tool.model, "model_fields", {})
        if not getattr(tool, "read_only", True) and "preview_only" not in model_fields:
            receipts.append(
                _make_receipt(
                    step_hash=_step_hash(action, arguments, tool_name),
                    action=action,
                    tool_name=tool_name,
                    status="failed",
                    error=f"Tool {tool_name!r} is non-read-only and exposes no preview_only switch.",
                )
            )
            continue
        # Force preview mode when the tool supports it.
        if "preview_only" in model_fields:
            arguments["preview_only"] = True
        step_hash = _step_hash(action, arguments, tool_name)
        try:
            result = dispatch(tool_name, arguments)
            receipts.append(
                _make_receipt(
                    step_hash=step_hash,
                    action=action,
                    tool_name=tool_name,
                    status="previewed",
                    result=result,
                )
            )
        except Exception as exc:
            receipts.append(
                _make_receipt(
                    step_hash=step_hash,
                    action=action,
                    tool_name=tool_name,
                    status="failed",
                    error=str(exc)[:2000],
                )
            )

    return {
        "schema_version": 1,
        "plan_id": plan.plan_id,
        "mode": "preview",
        "steps": receipts,
        "execution_engine": "orchestrated_preview",
        "native_archive_written": False,
        "native_application_started": False,
    }


def execute_plan(
    plan: CompiledPlan,
    *,
    expected_plan_id: str,
    registered_tools: Mapping[str, Any],
    dispatch: Callable[[str, dict[str, Any]], Any],
    allow_explicit_publish: bool = False,
    step_inputs: Mapping[str, Any] | None = None,
) -> dict[str, Any]:
    """Execute a plan atomically.

    Steps are dispatched in topological order.  If any step fails, all
    previously completed steps are rolled back in reverse order (when a
    rollback action is available).  The orchestrator returns a composite
    receipt describing the outcome of every step and any rollback performed.
    """
    if plan.plan_id != expected_plan_id:
        raise APIError(
            "RAILWAY_PLAN_MISMATCH",
            "Expected plan hash differs from the compiled plan.",
        )
    try:
        _verify_plan_hash(plan)
    except ValueError as exc:
        raise APIError("RAILWAY_PLAN_MISMATCH", str(exc)) from exc

    resolved_inputs = _validate_step_inputs(plan, step_inputs)
    ordered = _topological_order(plan)
    receipts: list[dict[str, Any]] = []
    completed: list[tuple[PlanAction, dict[str, Any], dict[str, Any] | None]] = []
    rolled_back: list[dict[str, Any]] = []
    failed = False

    for action in ordered:
        tool_name, arguments, selection_error = _resolve_step(action, resolved_inputs)
        if selection_error is not None:
            receipts.append(
                _make_receipt(
                    step_hash=_step_hash(action, arguments, tool_name),
                    action=action,
                    tool_name=tool_name,
                    status="failed",
                    error=selection_error,
                )
            )
            failed = True
            break
        if tool_name is None:
            receipts.append(
                _make_receipt(
                    step_hash=_step_hash(action, {}),
                    action=action,
                    status="skipped",
                    error="No implementation tool named by the plan action.",
                )
            )
            continue

        tool = registered_tools.get(tool_name)
        if tool is None:
            receipts.append(
                _make_receipt(
                    step_hash=_step_hash(action, arguments, tool_name),
                    action=action,
                    tool_name=tool_name,
                    status="failed",
                    error=f"Tool {tool_name!r} is not registered.",
                )
            )
            failed = True
            break

        # Force publication mode for steps that require it.
        is_read_only = bool(getattr(tool, "read_only", False))
        if (
            action.publication == "explicit_publish"
            and not is_read_only
            and not allow_explicit_publish
        ):
            receipts.append(
                _make_receipt(
                    step_hash=_step_hash(action, arguments, tool_name),
                    action=action,
                    tool_name=tool_name,
                    status="failed",
                    error="Explicit publication requires allow_explicit_publish=true.",
                )
            )
            failed = True
            break

        step_hash = _step_hash(action, arguments, tool_name)
        try:
            # Delegate to the single-writer publication gateway for
            # steps that are bound to a reviewed writer.
            if action.publication == "explicit_publish" and not is_read_only:
                publish_request = InvokeRailwayWriterRequest(
                    plan=plan,
                    expected_plan_id=expected_plan_id,
                    action_id=action.action_id,
                    tool_name=tool_name,
                    arguments=arguments,
                    allow_explicit_publish=True,
                )
                result = publish(
                    publish_request,
                    registered_tools=registered_tools,
                    dispatch=dispatch,
                )
            else:
                result = dispatch(tool_name, arguments)
            rollback_action = _default_rollback(action, result)
            receipts.append(
                _make_receipt(
                    step_hash=step_hash,
                    action=action,
                    tool_name=tool_name,
                    status=(
                        "published"
                        if action.publication == "explicit_publish" and not is_read_only
                        else "completed"
                    ),
                    result=result,
                    rollback_action=rollback_action,
                )
            )
            completed.append((action, result, rollback_action))
        except Exception as exc:
            receipts.append(
                _make_receipt(
                    step_hash=step_hash,
                    action=action,
                    tool_name=tool_name,
                    status="failed",
                    error=str(exc)[:2000],
                )
            )
            failed = True
            break

    # Rollback in reverse topological order when any step failed.
    if failed:
        for action, result, rollback_action in reversed(completed):
            if rollback_action is None:
                rolled_back.append(
                    {
                        "action_id": action.action_id,
                        "status": "rollback_unavailable",
                        "reason": "No automatic rollback action was synthesized.",
                    }
                )
                continue
            if rollback_action["tool_name"] in (
                "__delete_fresh_target__",
                "__delete_fresh_target_directory__",
            ):
                # Metadata-only rollback: the caller is responsible for
                # actually deleting the fresh target.  We record the
                # instruction here.
                rolled_back.append(
                    {
                        "action_id": action.action_id,
                        "status": "rollback_recorded",
                        "rollback_action": rollback_action,
                    }
                )
            else:
                try:
                    rollback_result = dispatch(
                        rollback_action["tool_name"], rollback_action["arguments"]
                    )
                    rolled_back.append(
                        {
                            "action_id": action.action_id,
                            "status": "rolled_back",
                            "rollback_action": rollback_action,
                            "rollback_result": rollback_result,
                        }
                    )
                except Exception as exc:
                    rolled_back.append(
                        {
                            "action_id": action.action_id,
                            "status": "rollback_failed",
                            "rollback_action": rollback_action,
                            "error": str(exc)[:2000],
                        }
                    )

    overall = "failed" if failed else "published"
    return {
        "schema_version": 1,
        "plan_id": plan.plan_id,
        "mode": "execute",
        "overall": overall,
        "steps": receipts,
        "rolled_back": rolled_back,
        "execution_engine": "orchestrated_atomic",
        "native_archive_written": any(
            _step_saved(step.get("result")) for step in receipts
        ),
        "native_application_started": False,
    }
