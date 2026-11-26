"""Tests for the multi-step DAG execution orchestrator."""

from __future__ import annotations

from hashlib import sha256
import json
from typing import Any
from unittest.mock import MagicMock

import pytest

from opentrack_ai.errors import APIError
from opentrack_ai.semantic.models import (
    Assertion,
    CompiledPlan,
    PlanAction,
    PlanEdge,
)
from opentrack_ai.semantic.orchestrator import (
    _step_hash,
    _topological_order,
    execute_plan,
    preview_plan,
)


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

def _plan_id(plan: CompiledPlan) -> str:
    payload = {
        "requirement_id": plan.requirement_id,
        "actions": [row.model_dump(mode="json") for row in plan.actions],
        "edges": [row.model_dump(mode="json") for row in plan.edges],
        "assertions": [row.model_dump(mode="json") for row in plan.assertions],
        "grouped_questions": plan.grouped_questions,
        "unsupported": plan.unsupported,
        "alternatives": plan.alternatives,
        "warnings": plan.warnings,
    }
    return sha256(
        json.dumps(payload, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode(
            "utf-8"
        )
    ).hexdigest()


def _make_plan(
    actions: list[PlanAction],
    edges: list[PlanEdge] | None = None,
) -> CompiledPlan:
    plan = CompiledPlan(
        plan_id="0" * 64,
        requirement_id="req-001",
        actions=actions,
        edges=edges or [],
        assertions=[],
        grouped_questions=[],
        unsupported=[],
        alternatives=[],
        warnings=[],
    )
    plan.plan_id = _plan_id(plan)
    return plan


def _mock_tool(
    name: str,
    *,
    preview_only_field: bool = True,
    target_field: str = "target_path",
) -> MagicMock:
    tool = MagicMock()
    tool.model.model_fields = {target_field: None, "preview_only": None}
    if not preview_only_field:
        tool.model.model_fields = {target_field: None}

    def _validate(values):
        validated = MagicMock()
        validated.model_dump.return_value = dict(values)
        return validated

    tool.model.model_validate.side_effect = _validate
    tool.read_only = False
    return tool


def _mock_dispatch(results: dict[str, dict[str, Any]]) -> MagicMock:
    def dispatch(name: str, arguments: dict[str, Any]) -> dict[str, Any]:
        if name in results:
            return results[name]
        raise RuntimeError(f"Unexpected tool: {name}")

    return MagicMock(side_effect=dispatch)


# ---------------------------------------------------------------------------
# Topological order
# ---------------------------------------------------------------------------

class TestTopologicalOrder:
    def test_linear_chain(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"]},
        )
        b = PlanAction(
            action_id="b",
            capability_id="railway.validate",
            purpose="validate",
            depends_on=["a"],
            inputs={"implementation_tools": ["tool_b"]},
        )
        plan = _make_plan([a, b])
        ordered = _topological_order(plan)
        assert [x.action_id for x in ordered] == ["a", "b"]

    def test_diamond(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
        )
        b = PlanAction(
            action_id="b",
            capability_id="railway.validate",
            purpose="validate",
            depends_on=["a"],
        )
        c = PlanAction(
            action_id="c",
            capability_id="railway.validate",
            purpose="validate",
            depends_on=["a"],
        )
        d = PlanAction(
            action_id="d",
            capability_id="railway.publish",
            purpose="publish",
            depends_on=["b", "c"],
        )
        plan = _make_plan([a, b, c, d])
        ordered = _topological_order(plan)
        assert [x.action_id for x in ordered] == ["a", "b", "c", "d"]

    def test_cycle_raises(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            depends_on=["b"],
        )
        b = PlanAction(
            action_id="b",
            capability_id="railway.validate",
            purpose="validate",
            depends_on=["a"],
        )
        plan = _make_plan([a, b])
        with pytest.raises(ValueError, match="dependency cycle"):
            _topological_order(plan)

    def test_unknown_dependency_raises(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            depends_on=["unknown"],
        )
        plan = _make_plan([a])
        with pytest.raises(ValueError, match="unknown action"):
            _topological_order(plan)


# ---------------------------------------------------------------------------
# Step hashing
# ---------------------------------------------------------------------------

class TestStepHash:
    def test_deterministic(self):
        action = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"], "arguments": {"x": 1}},
        )
        h1 = _step_hash(action, {"x": 1})
        h2 = _step_hash(action, {"x": 1})
        assert h1 == h2
        assert len(h1) == 64

    def test_different_arguments_different_hash(self):
        action = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"]},
        )
        h1 = _step_hash(action, {"x": 1})
        h2 = _step_hash(action, {"x": 2})
        assert h1 != h2


# ---------------------------------------------------------------------------
# Preview
# ---------------------------------------------------------------------------

class TestPreviewPlan:
    def test_preview_all_steps(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"], "arguments": {"x": 1}},
        )
        plan = _make_plan([a])
        tools = {"tool_a": _mock_tool("tool_a")}
        dispatch = _mock_dispatch({"tool_a": {"saved": True, "atomic_no_replace": True}})

        result = preview_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=dispatch,
        )
        assert result["mode"] == "preview"
        assert len(result["steps"]) == 1
        assert result["steps"][0]["status"] == "previewed"
        assert result["native_archive_written"] is False

    def test_preview_forces_preview_only(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"], "arguments": {"x": 1}},
        )
        plan = _make_plan([a])
        tools = {"tool_a": _mock_tool("tool_a")}
        captured = {}

        def dispatch(name, arguments):
            captured.update(arguments)
            return {"saved": True, "atomic_no_replace": True}

        preview_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=dispatch,
        )
        assert captured["preview_only"] is True

    def test_preview_missing_tool(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"]},
        )
        plan = _make_plan([a])
        result = preview_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools={},
            dispatch=_mock_dispatch({}),
        )
        assert result["steps"][0]["status"] == "failed"
        assert "not registered" in result["steps"][0]["error"]

    def test_preview_plan_mismatch_raises(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"]},
        )
        plan = _make_plan([a])
        with pytest.raises(APIError, match="plan hash differs"):
            preview_plan(
                plan,
                expected_plan_id="1" * 64,
                registered_tools={},
                dispatch=_mock_dispatch({}),
            )

    def test_preview_refuses_non_readonly_tool_without_preview_only(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.signal_authoring",
            purpose="write",
            inputs={"implementation_tools": ["writer_no_preview"]},
        )
        plan = _make_plan([a])
        tools = {"writer_no_preview": _mock_tool("writer_no_preview", preview_only_field=False)}
        dispatch = _mock_dispatch({})

        result = preview_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=dispatch,
        )
        assert result["steps"][0]["status"] == "failed"
        assert "preview_only" in result["steps"][0]["error"]
        assert dispatch.call_count == 0

    def test_preview_step_inputs_selects_non_first_tool_without_changing_plan_id(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.signal_authoring",
            purpose="configure signals",
            inputs={"implementation_tools": ["tool_a", "tool_b"]},
        )
        plan = _make_plan([a])
        original_plan_id = plan.plan_id
        tools = {"tool_a": _mock_tool("tool_a"), "tool_b": _mock_tool("tool_b")}
        captured = {}

        def dispatch(name, arguments):
            captured["name"] = name
            captured["arguments"] = dict(arguments)
            return {"saved": False, "preview_only": True}

        result = preview_plan(
            plan,
            expected_plan_id=original_plan_id,
            registered_tools=tools,
            dispatch=dispatch,
            step_inputs={"a": {"tool_name": "tool_b", "arguments": {"x": 7}}},
        )
        assert plan.plan_id == original_plan_id
        assert captured == {"name": "tool_b", "arguments": {"x": 7, "preview_only": True}}
        assert result["steps"][0]["tool_name"] == "tool_b"
        assert result["steps"][0]["status"] == "previewed"

    def test_preview_step_inputs_rejects_unbound_tool_and_unknown_action(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.signal_authoring",
            purpose="configure signals",
            inputs={"implementation_tools": ["tool_a", "tool_b"]},
        )
        plan = _make_plan([a])
        dispatch = _mock_dispatch({})

        unbound = preview_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools={"tool_a": _mock_tool("tool_a"), "tool_c": _mock_tool("tool_c")},
            dispatch=dispatch,
            step_inputs={"a": {"tool_name": "tool_c", "arguments": {}}},
        )
        assert unbound["steps"][0]["status"] == "failed"
        assert "not named by plan action" in unbound["steps"][0]["error"]
        assert dispatch.call_count == 0

        with pytest.raises(APIError) as excinfo:
            preview_plan(
                plan,
                expected_plan_id=plan.plan_id,
                registered_tools={"tool_a": _mock_tool("tool_a")},
                dispatch=dispatch,
                step_inputs={"unknown_action": {"tool_name": "tool_a", "arguments": {}}},
            )
        assert excinfo.value.code == "RAILWAY_PLAN_ACTION"


# ---------------------------------------------------------------------------
# Execute
# ---------------------------------------------------------------------------

class TestExecutePlan:
    def test_execute_single_step(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"], "arguments": {"x": 1}},
        )
        plan = _make_plan([a])
        tools = {"tool_a": _mock_tool("tool_a")}
        dispatch = _mock_dispatch({
            "tool_a": {
                "saved": True,
                "atomic_no_replace": True,
                "source_unchanged": True,
                "target_path": "/tmp/out.zip",
            }
        })

        result = execute_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=dispatch,
        )
        assert result["overall"] == "published"
        assert len(result["steps"]) == 1
        assert result["steps"][0]["status"] == "completed"
        assert result["native_archive_written"] is True

    def test_execute_with_explicit_publish(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.publish",
            purpose="publish",
            publication="explicit_publish",
            inputs={
                "implementation_tools": ["opentrack_generate_current_network_archives"],
                "arguments": {"target_path": "/tmp/out.zip"},
            },
        )
        plan = _make_plan([a])
        tools = {"opentrack_generate_current_network_archives": _mock_tool("opentrack_generate_current_network_archives")}
        dispatch = _mock_dispatch({
            "opentrack_generate_current_network_archives": {
                "saved": True,
                "commit_completed": True,
                "target_path": "/tmp/out.zip",
                "member_sha256": "abc123",
            }
        })

        result = execute_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=dispatch,
            allow_explicit_publish=True,
        )
        assert result["overall"] == "published"
        assert result["steps"][0]["status"] == "published"

    def test_execute_explicit_publish_without_auth_fails(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.publish",
            purpose="publish",
            publication="explicit_publish",
            inputs={
                "implementation_tools": ["opentrack_generate_current_network_archives"],
                "arguments": {"target_path": "/tmp/out.zip"},
            },
        )
        plan = _make_plan([a])
        tools = {"opentrack_generate_current_network_archives": _mock_tool("opentrack_generate_current_network_archives")}

        result = execute_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=_mock_dispatch({}),
            allow_explicit_publish=False,
        )
        assert result["overall"] == "failed"
        assert "allow_explicit_publish" in result["steps"][0]["error"]

    def test_execute_failure_triggers_rollback(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"], "arguments": {"x": 1}},
        )
        b = PlanAction(
            action_id="b",
            capability_id="railway.validate",
            purpose="validate",
            depends_on=["a"],
            inputs={"implementation_tools": ["tool_b"], "arguments": {"y": 2}},
        )
        plan = _make_plan([a, b])
        tools = {"tool_a": _mock_tool("tool_a"), "tool_b": _mock_tool("tool_b")}

        call_count = {"a": 0, "b": 0}

        def dispatch(name, arguments):
            if name == "tool_a":
                call_count["a"] += 1
                return {
                    "saved": True,
                    "atomic_no_replace": True,
                    "source_unchanged": True,
                    "target_path": "/tmp/a.zip",
                }
            if name == "tool_b":
                call_count["b"] += 1
                raise RuntimeError("Simulated failure")

        result = execute_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=dispatch,
        )
        assert result["overall"] == "failed"
        assert result["steps"][0]["status"] == "completed"
        assert result["steps"][1]["status"] == "failed"
        assert len(result["rolled_back"]) == 1
        assert result["rolled_back"][0]["action_id"] == "a"
        assert result["rolled_back"][0]["status"] == "rollback_recorded"

    def test_execute_multi_step_success(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.inspect_project",
            purpose="inspect",
            inputs={"implementation_tools": ["tool_a"], "arguments": {"x": 1}},
        )
        b = PlanAction(
            action_id="b",
            capability_id="railway.validate",
            purpose="validate",
            depends_on=["a"],
            inputs={"implementation_tools": ["tool_b"], "arguments": {"y": 2}},
        )
        plan = _make_plan([a, b])
        tools = {"tool_a": _mock_tool("tool_a"), "tool_b": _mock_tool("tool_b")}
        dispatch = _mock_dispatch({
            "tool_a": {"saved": True, "atomic_no_replace": True, "source_unchanged": True, "target_path": "/tmp/a.zip"},
            "tool_b": {"saved": True, "atomic_no_replace": True, "source_unchanged": True, "target_path": "/tmp/b.zip"},
        })

        result = execute_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=dispatch,
        )
        assert result["overall"] == "published"
        assert len(result["steps"]) == 2
        assert all(s["status"] == "completed" for s in result["steps"])
        assert len(result["rolled_back"]) == 0

    def test_execute_step_inputs_selects_non_first_reviewed_writer(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.simulation_config_and_disturbances",
            purpose="edit preferences",
            publication="explicit_publish",
            inputs={
                "implementation_tools": [
                    "opentrack_edit_runfile_parameters",
                    "opentrack_edit_native_preferences",
                ],
            },
        )
        plan = _make_plan([a])
        tools = {
            "opentrack_edit_runfile_parameters": _mock_tool("opentrack_edit_runfile_parameters"),
            "opentrack_edit_native_preferences": _mock_tool("opentrack_edit_native_preferences"),
        }
        captured = {}

        def dispatch(name, arguments):
            captured["name"] = name
            captured["arguments"] = dict(arguments)
            return {
                "saved": True,
                "atomic_no_replace": True,
                "source_unchanged": True,
                "target_path": "/tmp/updated.prefs",
            }

        result = execute_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=dispatch,
            allow_explicit_publish=True,
            step_inputs={
                "a": {
                    "tool_name": "opentrack_edit_native_preferences",
                    "arguments": {"target_path": "/tmp/updated.prefs"},
                }
            },
        )
        assert result["overall"] == "published"
        assert result["native_archive_written"] is True
        assert result["steps"][0]["tool_name"] == "opentrack_edit_native_preferences"
        assert captured["name"] == "opentrack_edit_native_preferences"
        assert captured["arguments"]["preview_only"] is False

    def test_execute_explicit_publish_directory_bundle_records_directory_rollback(self):
        a = PlanAction(
            action_id="a",
            capability_id="railway.network_archive_build",
            purpose="publish network bundle",
            publication="explicit_publish",
            inputs={"implementation_tools": ["opentrack_generate_current_network_archives"]},
        )
        b = PlanAction(
            action_id="b",
            capability_id="railway.operating_plan_write",
            purpose="publish operating bundle",
            depends_on=["a"],
            publication="explicit_publish",
            inputs={"implementation_tools": ["opentrack_generate_current_operating_archives"]},
        )
        plan = _make_plan([a, b])
        tools = {
            "opentrack_generate_current_network_archives": _mock_tool(
                "opentrack_generate_current_network_archives",
                target_field="target_directory",
            ),
            "opentrack_generate_current_operating_archives": _mock_tool(
                "opentrack_generate_current_operating_archives",
                target_field="target_directory",
            ),
        }

        def dispatch(name, arguments):
            if name == "opentrack_generate_current_network_archives":
                return {
                    "saved": True,
                    "commit_completed": True,
                    "target_directory": "/tmp/net_bundle",
                }
            raise RuntimeError("Simulated step 2 failure")

        result = execute_plan(
            plan,
            expected_plan_id=plan.plan_id,
            registered_tools=tools,
            dispatch=dispatch,
            allow_explicit_publish=True,
            step_inputs={
                "a": {"arguments": {"target_directory": "/tmp/net_bundle"}},
                "b": {"arguments": {"target_directory": "/tmp/op_bundle"}},
            },
        )
        assert result["overall"] == "failed"
        assert result["native_archive_written"] is True
        assert len(result["rolled_back"]) == 1
        rb = result["rolled_back"][0]
        assert rb["action_id"] == "a"
        assert rb["status"] == "rollback_recorded"
        assert rb["rollback_action"]["tool_name"] == "__delete_fresh_target_directory__"
        assert rb["rollback_action"]["arguments"]["target_directory"] == "/tmp/net_bundle"
