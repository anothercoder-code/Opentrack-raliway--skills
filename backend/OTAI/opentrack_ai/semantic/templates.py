"""Fail-closed validation for the AI-facing railway workflow templates.

These documents describe task scope, references, composition and evidence.
They never calculate railway motion, interlocking decisions or native archive
semantics. Validation has no side effects and does not launch OpenTrack.
"""

from __future__ import annotations

from hashlib import sha256
import json
import re
from typing import Any


CORE_TEMPLATE_IDS = {
    "ai_task_brief",
    "station_scope_envelope",
    "formation",
    "operation_chain",
    "ai_composition_plan",
    "outcome_matrix",
    "preservation_rollback",
}
TASK_REF = re.compile(r"^AI-A(?:0[1-9]|1[0-9]|2[0-8])$")
HEX64 = re.compile(r"^[a-f0-9]{64}$")
PLACEHOLDER = re.compile(r"REPLACE|template_not_validated", re.IGNORECASE)
STATUSES = {"verified", "not_run", "unsupported", "failed"}
CHECK_STATUSES = {"not_run", "passed", "failed", "unsupported"}
EVIDENCE_RANK = {
    "static": 1,
    "fresh_archive_reload": 2,
    "native_gui_observation": 3,
    "native_simulation": 4,
}
ENUM_SEPARATOR = re.compile(r"\s*\|\s*")


def _is_placeholder(value: Any) -> bool:
    """Return true when a value is an editable template placeholder."""
    if value is None:
        return True
    if not isinstance(value, str):
        return False
    if PLACEHOLDER.search(value):
        return True
    # Enum-hint strings like "not_run | passed | failed" are editable hints.
    return "|" in value and ENUM_SEPARATOR.split(value)[0].strip() in (
        CHECK_STATUSES | STATUSES | set(EVIDENCE_RANK) | {"fresh_target", "per_file"}
    )


def _canonical(value: Any) -> bytes:
    return json.dumps(
        value, sort_keys=True, separators=(",", ":"), ensure_ascii=False
    ).encode("utf-8")


def _walk(value: Any, path="$"):
    if isinstance(value, dict):
        for key, child in value.items():
            yield from _walk(child, f"{path}.{key}")
    elif isinstance(value, list):
        for index, child in enumerate(value):
            yield from _walk(child, f"{path}[{index}]")
    elif isinstance(value, str) and PLACEHOLDER.search(value):
        yield path, value


def _issue(
    issues: list[dict[str, Any]],
    code: str,
    message: str,
    *,
    document: str,
    path: str,
    severity: str = "error",
) -> None:
    issues.append(
        {
            "code": code,
            "severity": severity,
            "document": document,
            "path": path,
            "message": message,
        }
    )


def _task_refs(document: str, value: Any, issues: list[dict[str, Any]]) -> None:
    if value is None:
        return
    if not isinstance(value, list):
        _issue(
            issues,
            "TASK_REFS_TYPE",
            "task_refs must be an array using the AI-A01..AI-A28 namespace.",
            document=document,
            path="$.task_refs",
        )
        return
    for index, task_ref in enumerate(value):
        if not isinstance(task_ref, str) or not TASK_REF.fullmatch(task_ref):
            _issue(
                issues,
                "TASK_REF_NAMESPACE",
                "Use AI-A01..AI-A28 for current AI task references.",
                document=document,
                path=f"$.task_refs[{index}]",
            )


def _formation(
    document: str,
    value: dict[str, Any],
    issues: list[dict[str, Any]],
    *,
    template_mode: bool,
) -> None:
    members = value.get("ordered_members")
    if not isinstance(members, list) or not members:
        _issue(
            issues,
            "FORMATION_MEMBERS",
            "A formation requires an ordered member list.",
            document=document,
            path="$.ordered_members",
        )
        return
    positions: list[int] = []
    member_ids: list[Any] = []
    has_engine = False
    for index, row in enumerate(members):
        path = f"$.ordered_members[{index}]"
        if not isinstance(row, dict):
            _issue(
                issues,
                "FORMATION_MEMBER_TYPE",
                "Each formation member must be an object.",
                document=document,
                path=path,
            )
            continue
        position = row.get("position")
        if type(position) is not int or position < 1:
            _issue(
                issues,
                "FORMATION_POSITION",
                "member position must be a positive strict integer.",
                document=document,
                path=f"{path}.position",
            )
        else:
            positions.append(position)
        member_id = row.get("member_id")
        if not (template_mode and _is_placeholder(member_id)):
            member_ids.append(member_id)
        kind = row.get("kind")
        if kind not in {"engine", "trailer"}:
            _issue(
                issues,
                "FORMATION_KIND",
                "member kind must be engine or trailer.",
                document=document,
                path=f"{path}.kind",
            )
        elif kind == "engine":
            has_engine = True
        native_ref = row.get("native_ref")
        if not isinstance(native_ref, str) or not native_ref:
            _issue(
                issues,
                "FORMATION_NATIVE_REF",
                "Every member requires one native reference.",
                document=document,
                path=f"{path}.native_ref",
            )
        elif template_mode and _is_placeholder(native_ref):
            pass
        elif not isinstance(native_ref, str) or not native_ref.strip():
            _issue(
                issues,
                "FORMATION_NATIVE_REF",
                "Every member requires one native reference.",
                document=document,
                path=f"{path}.native_ref",
            )
    if len(positions) != len(set(positions)):
        _issue(
            issues,
            "FORMATION_DUPLICATE_POSITION",
            "Formation positions must be unique.",
            document=document,
            path="$.ordered_members",
        )
    if len(member_ids) != len(set(map(str, member_ids))):
        _issue(
            issues,
            "FORMATION_DUPLICATE_MEMBER",
            "Formation member IDs must be unique.",
            document=document,
            path="$.ordered_members",
        )
    if not has_engine:
        _issue(
            issues,
            "FORMATION_ENGINE_REQUIRED",
            "A powered formation requires at least one Engine reference.",
            document=document,
            path="$.ordered_members",
        )
    checks = value.get("checks")
    if isinstance(checks, dict):
        for name, status in checks.items():
            if template_mode and _is_placeholder(status):
                continue
            if status not in CHECK_STATUSES:
                _issue(
                    issues,
                    "FORMATION_CHECK_STATUS",
                    "Checks use not_run, passed, failed or unsupported.",
                    document=document,
                    path=f"$.checks.{name}",
                )
    dynamic_status = value.get("dynamic_run_status")
    if template_mode and _is_placeholder(dynamic_status):
        pass
    elif dynamic_status not in STATUSES:
        _issue(
            issues,
            "FORMATION_RUN_STATUS",
            "dynamic_run_status uses the four-state outcome vocabulary.",
            document=document,
            path="$.dynamic_run_status",
        )


def _operation_chain(
    document: str,
    value: dict[str, Any],
    issues: list[dict[str, Any]],
    *,
    template_mode: bool,
) -> None:
    visits = value.get("visits")
    if not isinstance(visits, list) or not visits:
        _issue(
            issues,
            "OPERATION_VISITS",
            "An operation chain requires ordered station visits.",
            document=document,
            path="$.visits",
        )
        return
    previous: int | None = None
    for index, row in enumerate(visits):
        path = f"$.visits[{index}]"
        if not isinstance(row, dict):
            _issue(
                issues,
                "OPERATION_VISIT_TYPE",
                "Each visit must be an object.",
                document=document,
                path=path,
            )
            continue
        arrival = row.get("arrival_s")
        departure = row.get("departure_s")
        arrival_day = row.get("arrival_day_offset")
        departure_day = row.get("departure_day_offset")
        if not all(
            type(item) is int
            for item in (arrival, departure, arrival_day, departure_day)
        ):
            continue
        arrival_absolute = arrival_day * 86400 + arrival
        departure_absolute = departure_day * 86400 + departure
        if departure_absolute < arrival_absolute:
            _issue(
                issues,
                "OPERATION_STOP_ORDER",
                "Visit departure cannot precede its arrival, including day offsets.",
                document=document,
                path=path,
            )
        if previous is not None and arrival_absolute < previous:
            _issue(
                issues,
                "OPERATION_CHRONOLOGY",
                "Station visits must be nondecreasing in absolute time.",
                document=document,
                path=path,
            )
        previous = departure_absolute
    observations = value.get("native_acceptance_plan")
    if isinstance(observations, dict):
        for name, status in observations.items():
            if template_mode and _is_placeholder(status):
                continue
            if status not in STATUSES:
                _issue(
                    issues,
                    "NATIVE_OBSERVATION_STATUS",
                    "Native observations use verified, not_run, unsupported or failed.",
                    document=document,
                    path=f"$.native_acceptance_plan.{name}",
                )


def _composition_plan(
    document: str,
    value: dict[str, Any],
    issues: list[dict[str, Any]],
    *,
    template_mode: bool,
) -> None:
    plan_hash = value.get("plan_sha256")
    if template_mode and _is_placeholder(plan_hash):
        pass
    elif not isinstance(plan_hash, str) or not HEX64.fullmatch(plan_hash):
        _issue(
            issues,
            "COMPOSITION_PLAN_HASH",
            "A composition plan requires one lowercase SHA-256 binding.",
            document=document,
            path="$.plan_sha256",
        )
    actions = value.get("actions")
    if not isinstance(actions, list) or not actions:
        _issue(
            issues,
            "COMPOSITION_ACTIONS",
            "A composition plan requires an ordered action list.",
            document=document,
            path="$.actions",
        )
        return
    ids: list[str] = []
    dependencies: dict[str, list[str]] = {}
    for index, action in enumerate(actions):
        path = f"$.actions[{index}]"
        if not isinstance(action, dict):
            _issue(
                issues,
                "COMPOSITION_ACTION_TYPE",
                "Each action must be an object.",
                document=document,
                path=path,
            )
            continue
        action_id = action.get("action_id")
        if not isinstance(action_id, str) or not action_id:
            _issue(
                issues,
                "COMPOSITION_ACTION_ID",
                "Each action requires a stable ID.",
                document=document,
                path=f"{path}.action_id",
            )
            continue
        ids.append(action_id)
        depends_on = action.get("depends_on", [])
        if not isinstance(depends_on, list) or not all(
            isinstance(item, str) and item for item in depends_on
        ):
            _issue(
                issues,
                "COMPOSITION_DEPENDENCIES",
                "depends_on must be an array of action IDs.",
                document=document,
                path=f"{path}.depends_on",
            )
            depends_on = []
        dependencies[action_id] = depends_on
        if {"shell", "command", "nested_dispatch"} & action.keys():
            _issue(
                issues,
                "COMPOSITION_ARBITRARY_EXECUTION",
                "Workflow templates cannot carry shell, arbitrary commands or nested dispatch.",
                document=document,
                path=path,
            )
    if len(ids) != len(set(ids)):
        _issue(
            issues,
            "COMPOSITION_DUPLICATE_ACTION",
            "Composition action IDs must be unique.",
            document=document,
            path="$.actions",
        )
    known = set(ids)
    for action_id, deps in dependencies.items():
        if set(deps) - known:
            _issue(
                issues,
                "COMPOSITION_MISSING_DEPENDENCY",
                "Every dependency must name an action in the same plan.",
                document=document,
                path=f"$.actions[{ids.index(action_id)}].depends_on",
            )
    state: dict[str, int] = {}

    def visit(node: str) -> bool:
        marker = state.get(node, 0)
        if marker == 1:
            return False
        if marker == 2:
            return True
        state[node] = 1
        for dependency in dependencies.get(node, []):
            if dependency in known and not visit(dependency):
                return False
        state[node] = 2
        return True

    if not all(visit(node) for node in ids):
        _issue(
            issues,
            "COMPOSITION_DAG_CYCLE",
            "Composition dependencies must form a DAG.",
            document=document,
            path="$.actions",
        )


def _outcomes(
    document: str,
    value: dict[str, Any],
    issues: list[dict[str, Any]],
    *,
    template_mode: bool,
) -> None:
    assertions = value.get("assertions")
    if not isinstance(assertions, list) or not assertions:
        _issue(
            issues,
            "OUTCOME_ASSERTIONS",
            "An outcome matrix requires separate assertions.",
            document=document,
            path="$.assertions",
        )
        return
    ids: list[Any] = []
    for index, row in enumerate(assertions):
        path = f"$.assertions[{index}]"
        if not isinstance(row, dict):
            _issue(
                issues,
                "OUTCOME_ASSERTION_TYPE",
                "Each assertion must be an object.",
                document=document,
                path=path,
            )
            continue
        ids.append(row.get("assertion_id"))
        required = row.get("required_evidence")
        actual = row.get("evidence_level")
        status = row.get("status")
        if template_mode and _is_placeholder(status):
            pass
        elif status not in STATUSES:
            _issue(
                issues,
                "OUTCOME_STATUS",
                "status must be verified, not_run, unsupported or failed.",
                document=document,
                path=f"{path}.status",
            )
        if template_mode and _is_placeholder(required):
            pass
        elif required not in EVIDENCE_RANK:
            _issue(
                issues,
                "OUTCOME_REQUIRED_EVIDENCE",
                "required_evidence is not a supported evidence level.",
                document=document,
                path=f"{path}.required_evidence",
            )
        if template_mode and _is_placeholder(actual):
            pass
        elif actual is not None and actual not in EVIDENCE_RANK:
            _issue(
                issues,
                "OUTCOME_ACTUAL_EVIDENCE",
                "evidence_level is not a supported evidence level.",
                document=document,
                path=f"{path}.evidence_level",
            )
        if (
            status == "verified"
            and required in EVIDENCE_RANK
            and actual in EVIDENCE_RANK
            and EVIDENCE_RANK[actual] < EVIDENCE_RANK[required]
        ):
            _issue(
                issues,
                "OUTCOME_EVIDENCE_UPGRADE",
                "A lower evidence level cannot verify a stronger required outcome.",
                document=document,
                path=path,
            )
    if len(ids) != len(set(map(str, ids))):
        _issue(
            issues,
            "OUTCOME_DUPLICATE_ASSERTION",
            "Assertion IDs must be unique.",
            document=document,
            path="$.assertions",
        )


def _preservation(
    document: str,
    value: dict[str, Any],
    issues: list[dict[str, Any]],
    *,
    template_mode: bool,
) -> None:
    mode = value.get("mode")
    if template_mode and _is_placeholder(mode):
        pass
    elif mode not in {"fresh_target", "reviewed_in_place", "inspection_only"}:
        _issue(
            issues,
            "ROLLBACK_MODE",
            "mode must be fresh_target, reviewed_in_place or inspection_only.",
            document=document,
            path="$.mode",
        )
    atomicity = value.get("atomicity_claim")
    if template_mode and _is_placeholder(atomicity):
        pass
    elif atomicity not in {
        "per_file",
        "per_worksheet",
        "not_claimed",
    }:
        _issue(
            issues,
            "ROLLBACK_ATOMICITY",
            "Atomicity is limited to per_file, per_worksheet or not_claimed.",
            document=document,
            path="$.atomicity_claim",
        )
    # In template mode, mode is a placeholder so skip dependent checks.
    effective_mode = None if template_mode and _is_placeholder(mode) else mode
    before_hashes = value.get("required_before_hashes")
    if template_mode and _is_placeholder(before_hashes):
        pass
    elif effective_mode != "inspection_only" and not before_hashes:
        _issue(
            issues,
            "ROLLBACK_BEFORE_HASHES",
            "Writable modes require before-hashes before the first write.",
            document=document,
            path="$.required_before_hashes",
        )
    journal = value.get("recovery_journal")
    if template_mode and _is_placeholder(journal):
        pass
    elif effective_mode != "inspection_only" and not journal:
        _issue(
            issues,
            "ROLLBACK_JOURNAL",
            "Writable modes require a recovery journal.",
            document=document,
            path="$.recovery_journal",
        )


def validate_templates(
    templates: dict[str, dict[str, Any]], *, require_resolved: bool = False
) -> dict[str, Any]:
    """Validate a bundle without writing files or invoking implementation tools."""

    issues: list[dict[str, Any]] = []
    placeholders: list[dict[str, str]] = []
    documents: list[dict[str, Any]] = []
    seen_ids: dict[str, str] = {}
    template_mode = not require_resolved
    validators = {
        "formation": _formation,
        "operation_chain": _operation_chain,
        "ai_composition_plan": _composition_plan,
        "outcome_matrix": _outcomes,
        "preservation_rollback": _preservation,
    }
    for name, value in sorted(templates.items()):
        if not isinstance(value, dict):
            _issue(
                issues,
                "TEMPLATE_TYPE",
                "Each workflow template must be a JSON object.",
                document=name,
                path="$",
            )
            continue
        template_id = value.get("template_id")
        if not isinstance(template_id, str) or not template_id:
            _issue(
                issues,
                "TEMPLATE_ID",
                "template_id is required.",
                document=name,
                path="$.template_id",
            )
            continue
        if template_id in seen_ids:
            _issue(
                issues,
                "TEMPLATE_DUPLICATE_ID",
                f"template_id is already used by {seen_ids[template_id]}.",
                document=name,
                path="$.template_id",
            )
        seen_ids[template_id] = name
        if value.get("schema_version") != 1:
            _issue(
                issues,
                "TEMPLATE_SCHEMA_VERSION",
                "schema_version must equal 1.",
                document=name,
                path="$.schema_version",
            )
        _task_refs(name, value.get("task_refs"), issues)
        for path, text in _walk(value):
            placeholders.append({"document": name, "path": path, "value": text})
        validator = validators.get(template_id)
        if validator:
            validator(name, value, issues, template_mode=template_mode)
        documents.append(
            {
                "input_name": name,
                "template_id": template_id,
                "status": value.get("template_status"),
                "sha256": sha256(_canonical(value)).hexdigest(),
            }
        )
    missing_core = sorted(CORE_TEMPLATE_IDS - set(seen_ids))
    if missing_core and require_resolved:
        for template_id in missing_core:
            _issue(
                issues,
                "TEMPLATE_CORE_MISSING",
                "The resolved bundle lacks a required core workflow template.",
                document=template_id,
                path="$",
            )
    if require_resolved and placeholders:
        issues.append(
            {
                "code": "TEMPLATE_PLACEHOLDERS",
                "severity": "error",
                "document": "<bundle>",
                "path": "$",
                "message": f"{len(placeholders)} placeholder values remain unresolved.",
            }
        )
    return {
        "schema_version": 1,
        "contract": "opentrack-ai-workflow-templates/1",
        "ok": not any(row["severity"] == "error" for row in issues),
        "resolved_bundle_required": require_resolved,
        "template_mode": bool(placeholders),
        "documents": documents,
        "core_templates_present": sorted(CORE_TEMPLATE_IDS & set(seen_ids)),
        "core_templates_missing": missing_core,
        "placeholders": placeholders,
        "issues": issues,
        "counts": {
            "documents": len(documents),
            "placeholders": len(placeholders),
            "errors": sum(row["severity"] == "error" for row in issues),
            "warnings": sum(row["severity"] == "warning" for row in issues),
        },
        "native_archive_written": False,
        "native_application_started": False,
        "executed_tools": [],
    }


def validate_request(request) -> dict[str, Any]:
    return validate_templates(
        request.templates, require_resolved=request.require_resolved
    )
