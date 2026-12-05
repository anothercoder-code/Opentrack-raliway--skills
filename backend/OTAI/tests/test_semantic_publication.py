"""Controlled plan-bound publication bridge; no native application is started."""

import json
from pathlib import Path

import pytest
from pydantic import BaseModel, ConfigDict, StrictBool

from opentrack_ai.errors import APIError
from opentrack_ai.registry import Registry, Tool
from opentrack_ai.semantic.compiler import compile_plan
from opentrack_ai.semantic.models import (
    CompilePlanRequest,
    CompiledPlan,
    InvokeRailwayWriterRequest,
    RequirementNormalForm,
)
from opentrack_ai.semantic.publication import (
    REVIEWED_READERS,
    REVIEWED_WRITERS,
    publish,
)
from opentrack_ai.service import Service


class FakeWriterArguments(BaseModel):
    model_config = ConfigDict(extra="forbid")

    preview_only: StrictBool = True
    target_directory: str | None = None
    source: str = "source"


def _plan(tool_name="opentrack_generate_current_network_archives"):
    requirement = RequirementNormalForm(
        request_id="publication-boundary",
        objective="Build the required station network without native acceptance claims.",
        acceptance_wanted="offline_candidate",
        stations=["Station A"],
        tracks=["Platform 1"],
        facts=[
            {
                "fact_id": "F1",
                "statement": "The supplied design names one platform track.",
                "source_type": "provided_document",
                "source": "station.pdf",
            }
        ],
        requested_capabilities=["railway.network_archive_build"],
    )
    plan = CompiledPlan.model_validate(
        compile_plan(CompilePlanRequest(requirement=requirement))
    )
    action = next(
        row
        for row in plan.actions
        if row.capability_id == "railway.network_archive_build"
    )
    changed = plan.model_dump(mode="json")
    target_action = next(
        row
        for row in changed["actions"]
        if row["action_id"] == action.action_id
    )
    target_action["inputs"]["implementation_tools"] = [tool_name]
    # Normal callers use the compiler output. This clone exercises the bridge
    # independently of that catalog after recomputing its binding hash.
    return _rebind_plan(CompiledPlan.model_validate(changed))


def _rebind_plan(plan):
    from opentrack_ai.semantic.outcomes import _verify_plan_hash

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
    from hashlib import sha256
    import json

    plan.plan_id = sha256(
        json.dumps(
            payload, sort_keys=True, separators=(",", ":"), ensure_ascii=False
        ).encode("utf-8")
    ).hexdigest()
    _verify_plan_hash(plan)
    return plan


def _request(plan, **overrides):
    action_id = "railway_network_archive_build"
    values = {
        "plan": plan,
        "expected_plan_id": plan.plan_id,
        "action_id": action_id,
        "tool_name": "opentrack_generate_current_network_archives",
        "arguments": {
            "target_directory": "OTProjects/Output",
            "source": "source",
        },
        "allow_explicit_publish": True,
    }
    values.update(overrides)
    return InvokeRailwayWriterRequest.model_validate(values)


def _writer(handler, name="opentrack_generate_current_network_archives"):
    return Tool(
        name,
        "test writer",
        FakeWriterArguments,
        handler,
        False,
        False,
    )


class _FakeRegistry:
    def __init__(self, *fake_writers):
        self._writer_tools = {tool.name: tool for tool in fake_writers}

    def dispatch(self, name, arguments):
        tool = self._writer_tools[name]
        return tool.handler(tool.model.model_validate(arguments))


def _registry(fake_writer):
    return _FakeRegistry(fake_writer)


def _sequence_plan():
    requirement = RequirementNormalForm(
        request_id="publication-sequence",
        objective="Build the network and then bind its operating plan.",
        acceptance_wanted="offline_candidate",
        stations=["Station A"],
        tracks=["Platform 1"],
        requested_capabilities=[
            "railway.network_archive_build",
            "railway.operating_plan_write",
        ],
    )
    return CompiledPlan.model_validate(
        compile_plan(CompilePlanRequest(requirement=requirement))
    )


def test_success_forces_publication_and_calls_exactly_one_reviewed_writer():
    plan = _plan()
    calls = []

    def writer(args):
        calls.append(args)
        return {
            "saved": True,
            "commit_completed": True,
            "target_directory": "OTProjects/Output",
            "member_sha256": {"Station.opentrack": "a" * 64},
            "fresh_archive_reload_verified": True,
        }

    registry = _registry(_writer(writer))
    result = publish(
        _request(plan, arguments={"preview_only": True, "target_directory": "OTProjects/Output"}),
        registered_tools=registry._writer_tools,
        dispatch=registry.dispatch,
    )
    assert len(calls) == 1
    assert calls[0].preview_only is False
    assert result["publication"]["saved"] is True
    assert result["publication"]["commit_completed"] is True
    assert result["nested_tool_dispatch"] is False


def test_rejected_binding_never_calls_the_writer():
    plan = _plan()
    calls = []

    def writer(args):
        calls.append(args)
        return {"saved": True, "commit_completed": True}

    registry = _registry(_writer(writer))
    cases = [
        (
            "RAILWAY_PLAN_MISMATCH",
            _request(plan, expected_plan_id="1" * 64),
        ),
        (
            "RAILWAY_PLAN_ACTION",
            _request(plan, action_id="missing_action"),
        ),
        (
            "PUBLICATION_TOOL_NOT_IN_ACTION",
            _request(
                plan,
                tool_name="opentrack_build_reference_platform_corridor",
            ),
        ),
        (
            "PUBLICATION_TOOL_REFUSED",
            _request(plan, tool_name="opentrack_create_project"),
        ),
        (
            "PUBLICATION_AUTHORIZATION_REQUIRED",
            _request(plan, allow_explicit_publish=False),
        ),
        (
            "PUBLICATION_TARGET_REQUIRED",
            _request(plan, arguments={"source": "source"}),
        ),
        (
            "PUBLICATION_ARGUMENT_REFUSED",
            _request(
                plan,
                arguments={"target_directory": "OTProjects/Output", "overwrite": True},
            ),
        ),
        (
            "PUBLICATION_ARGUMENTS_INVALID",
            _request(
                plan,
                arguments={"target_directory": "OTProjects/Output", "unexpected": 1},
            ),
        ),
    ]
    for code, request in cases:
        try:
            publish(
                request,
                registered_tools=registry._writer_tools,
                dispatch=registry.dispatch,
            )
        except APIError as error:
            assert error.code == code
        else:
            pytest.fail(f"Expected {code}, but the bridge returned successfully")
    assert calls == []


def test_material_plan_edit_is_rejected_before_dispatch():
    plan = _plan()
    calls = []
    changed = plan.model_dump(mode="json")
    changed["actions"][0]["purpose"] = "silently changed"
    changed_plan = CompiledPlan.model_validate(changed)
    registry = _registry(_writer(lambda args: calls.append(args)))

    with pytest.raises(APIError) as mismatch:
        publish(
            _request(changed_plan),
            registered_tools=registry._writer_tools,
            dispatch=registry.dispatch,
        )
    assert mismatch.value.code == "RAILWAY_PLAN_MISMATCH"
    assert calls == []


def test_writer_without_saved_commit_receipt_is_an_error():
    plan = _plan()
    registry = _registry(
        _writer(lambda args: {"saved": False, "preview_only": True})
    )

    with pytest.raises(APIError) as unconfirmed:
        publish(
            _request(plan),
            registered_tools=registry._writer_tools,
            dispatch=registry.dispatch,
        )
    assert unconfirmed.value.code == "PUBLICATION_UNCONFIRMED"


def test_atomic_no_replace_save_copy_is_a_publication_receipt():
    plan = _plan()
    registry = _registry(
        _writer(
            lambda args: {
                "saved": True,
                "target_directory": "OTProjects/Output",
                "source_unchanged": True,
                "atomic_no_replace": True,
            }
        )
    )

    result = publish(
        _request(plan),
        registered_tools=registry._writer_tools,
        dispatch=registry.dispatch,
    )

    assert result["publication"]["saved"] is True
    assert result["publication"]["commit_completed"] is True
    assert result["publication"]["atomic_no_replace"] is True
    assert result["publication"]["source_unchanged"] is True


def test_saved_alone_is_not_a_publication_receipt():
    plan = _plan()
    registry = _registry(_writer(lambda args: {"saved": True}))

    with pytest.raises(APIError) as unconfirmed:
        publish(
            _request(plan),
            registered_tools=registry._writer_tools,
            dispatch=registry.dispatch,
        )

    assert unconfirmed.value.code == "PUBLICATION_UNCONFIRMED"


def test_ai_profile_hides_writer_implementations_but_exposes_contracted_bridge(tmp_path):
    registry = Registry(Service(tmp_path, False, False), profile="ai")
    assert "opentrack_publish_railway_plan" in registry.tools
    assert "opentrack_generate_current_network_archives" not in registry.tools
    assert (
        "opentrack_generate_current_network_archives"
        in registry._writer_tools
    )
    bridge = registry.tools["opentrack_publish_railway_plan"]
    schema = bridge.model.model_json_schema()
    assert schema["properties"]["tool_name"]["pattern"] == "^opentrack_[a-z0-9_]+$"
    assert bridge.read_only is False


@pytest.mark.parametrize("profile", ["generation", "simulation-evidence"])
def test_non_ai_profiles_do_not_expose_the_semantic_bridge(tmp_path, profile):
    registry = Registry(Service(tmp_path, False, False), profile=profile)

    assert "opentrack_publish_railway_plan" not in registry.tools
    assert not hasattr(registry, "_semantic_writer_bridge")


def test_reviewed_allowlists_match_registered_tool_effects(tmp_path):
    from opentrack_ai.legacy_geometry_guard import BLOCKED_TOOLS

    all_tools = Registry(Service(tmp_path, False, False), profile="all").tools
    assert REVIEWED_WRITERS.isdisjoint(BLOCKED_TOOLS)
    assert REVIEWED_READERS.isdisjoint(BLOCKED_TOOLS)
    assert REVIEWED_WRITERS.isdisjoint(REVIEWED_READERS)
    assert REVIEWED_WRITERS <= all_tools.keys()
    assert REVIEWED_READERS <= all_tools.keys()
    assert all(not all_tools[name].read_only for name in REVIEWED_WRITERS)
    assert all(all_tools[name].read_only for name in REVIEWED_READERS)
    assert "opentrack_list_catalog" not in REVIEWED_WRITERS
    assert "opentrack_list_catalog" not in REVIEWED_READERS


def test_publication_composition_example_uses_only_reviewed_writers():
    root = Path(__file__).resolve().parents[3]
    path = (
        root
        / "assets/reference-platform/"
        "reality-station.publication-plan.example.json"
    )
    example = json.loads(path.read_text(encoding="utf-8"))
    bridge_steps = [
        row for row in example["ordered_calls"] if row["kind"] == "reviewed_writer_bridge"
    ]

    assert example["status"] == "documentation_only_symbolic"
    assert len(bridge_steps) == 1
    assert bridge_steps[0]["tool_name"].startswith("<")
    assert "one reviewed writer" in example["limitations"][0]
    assert example["execution_rules"]["native_acceptance_claimed"] is False
    assert {
        row["status"]
        for row in example["required_observations_separate_from_composition"]
    } == {"not_run"}


def test_ai_toolbox_status_matches_live_registry_and_task_families(tmp_path):
    from opentrack_ai.semantic.capabilities import CAPABILITIES

    root = Path(__file__).resolve().parents[3]
    status = json.loads(
        (root / "references/coverage/ai-toolbox-status.json").read_text(
            encoding="utf-8"
        )
    )
    ai = Registry(Service(tmp_path, False, False), profile="ai")
    all_tools = Registry(Service(tmp_path, False, False), profile="all")
    generation = Registry(Service(tmp_path, False, False), profile="generation")
    implementation_tools = {
        tool_name
        for capability in CAPABILITIES
        for tool_name in capability.implementation_tools
    }

    assert status["schema"] == "opentrack-ai-toolbox-coverage/1"
    assert status["acceptance_model"] == (
        "toolbox_coverage_and_ai_orchestration_reachability"
    )
    assert status["profiles"]["ai"] == len(ai.tools)
    assert status["profiles"]["generation"] == len(generation.tools)
    assert status["profiles"]["all"] == len(all_tools.tools)
    assert status["semantic_capabilities"] == len(CAPABILITIES)
    assert status["reviewed_writers"] == len(REVIEWED_WRITERS)
    assert status["reviewed_readers"] == len(REVIEWED_READERS)
    direct = implementation_tools & ai.tools.keys()
    bridged = implementation_tools & REVIEWED_WRITERS
    bridged_readers = implementation_tools & REVIEWED_READERS
    assert status["capability_implementation_tools"] == len(implementation_tools)
    assert status["direct_ai_capability_tools"] == len(direct)
    assert status["bridge_reachable_writers"] == len(bridged)
    assert status["bridge_reachable_readers"] == len(bridged_readers)
    assert status["hidden_low_level_writers"] == len(bridged - ai.tools.keys())
    assert status["hidden_standalone_readers"] == len(bridged_readers - ai.tools.keys())
    assert status["historical_requirement_inventory"] == 176
    assert status["requirements_meaning"] == "historical_source_inventory"
    assert set(status["native_acceptance"].values()) == {"not_run"}
    assert status["missing_templates"] == []

    templates = root / "assets/reference-platform/templates"
    expected_templates = {
        "source-register.template.json",
        "topology.template.json",
        "native-id-map.template.json",
        "platform-dimensions.template.json",
        "throat-routes.template.json",
        "rolling-stock-service.template.json",
        "publication-receipt.template.json",
        "native-acceptance.template.json",
        "structured-unsupported.template.json",
    }
    assert {path.name for path in templates.glob("*.json")} == expected_templates
    for path in templates.glob("*.json"):
        template = json.loads(path.read_text(encoding="utf-8"))
        assert isinstance(template, dict) and template.get("template_id")

    acceptance = json.loads(
        (templates / "native-acceptance.template.json").read_text(encoding="utf-8")
    )
    assert set(acceptance["observations"].values()) == {"not_run"}
    unsupported = json.loads(
        (templates / "structured-unsupported.template.json").read_text(encoding="utf-8")
    )
    assert unsupported["result"]["issues"][0]["code"] == (
        "UNSUPPORTED_COMPOUND_TURNOUT"
    )
    platform = json.loads(
        (templates / "platform-dimensions.template.json").read_text(encoding="utf-8")
    )
    assert any(
        "UNSUPPORTED_NONCONTIGUOUS_PLATFORM" in rule
        for rule in platform["rules"]
    )
    service = json.loads(
        (templates / "rolling-stock-service.template.json").read_text(encoding="utf-8")
    )
    assert {
        service["evidence_boundary"]["arrival_at_platform"],
        service["evidence_boundary"]["zero_speed_stop"],
        service["evidence_boundary"]["planned_departure"],
        service["evidence_boundary"]["downstream_arrival"],
    } == {"not_run"}

    for family in status["task_families"]:
        assert family["status"] in {
            "supported",
            "composed",
            "partial",
            "unreachable",
            "requires_native_app",
        }
        assert set(family["capability_ids"]) <= set(
            capability.capability_id for capability in CAPABILITIES
        )
        assert set(family["required_tools"]) <= implementation_tools
        assert set(family["prerequisites"]) <= set(
            capability.capability_id for capability in CAPABILITIES
        )

    reachable = implementation_tools & (
        ai.tools.keys() | REVIEWED_WRITERS | REVIEWED_READERS
    )
    assert implementation_tools == reachable
    by_family = {
        family["task_family"]: family for family in status["task_families"]
    }
    assert by_family["station_run_candidate_preparation"]["status"] == "composed"
    assert by_family["end_to_end_station_replication_and_run"][
        "status"
    ] == "composed"
    assert by_family["end_to_end_station_replication_and_run"][
        "native_acceptance"
    ] == "not_run"

def test_capability_catalog_resolves_to_registered_implementation_families(tmp_path):
    from opentrack_ai.semantic.capabilities import CAPABILITIES

    registry = Registry(Service(tmp_path, False, False), profile="all")
    implementation_tools = {
        tool_name
        for capability in CAPABILITIES
        for tool_name in capability.implementation_tools
    }

    assert len(CAPABILITIES) == 27
    assert implementation_tools <= registry._writer_tools.keys()
    assert REVIEWED_WRITERS <= registry._writer_tools.keys()
    assert REVIEWED_READERS <= registry._writer_tools.keys()
    assert all(not registry._writer_tools[name].read_only for name in REVIEWED_WRITERS)
    assert all(registry._writer_tools[name].read_only for name in REVIEWED_READERS)


def test_sequential_plan_calls_are_each_bound_to_the_same_hash():
    plan = _sequence_plan()
    action_tools = [
        (action.action_id, action.inputs["implementation_tools"][0])
        for action in plan.actions
        if action.publication == "explicit_publish"
    ]
    assert [row[0] for row in action_tools] == [
        "railway_network_archive_build",
        "railway_facilities_write",
        "railway_route_interlocking_edit",
        "railway_operating_plan_write",
    ]
    registry = _FakeRegistry(
        *(_writer(lambda args: _receipt(args.target_directory), name)
          for _, name in action_tools)
    )
    calls = []

    results = []
    dispatched = []
    for action_id, tool_name in action_tools:
        writer = _writer(
            lambda args, action_id=action_id: (
                dispatched.append(action_id)
                or _receipt(args.target_directory)
            ),
            tool_name,
        )
        registry._writer_tools[tool_name] = writer
        results.append(
            publish(
                _request(
                    plan,
                    action_id=action_id,
                    tool_name=tool_name,
                    arguments={
                        "target_directory": f"OTProjects/Output/{action_id}"
                    },
                ),
                registered_tools=registry._writer_tools,
                dispatch=registry.dispatch,
            )
        )
        calls.append(writer.handler)

    assert [row["expected_plan_id"] for row in results] == [
        plan.plan_id,
        plan.plan_id,
        plan.plan_id,
        plan.plan_id,
    ]
    assert [row["action_id"] for row in results] == [
        row[0] for row in action_tools
    ]
    assert dispatched == [row[0] for row in action_tools]
    assert len({id(row) for row in calls}) == len(action_tools)


def _receipt(target):
    return {
        "saved": True,
        "commit_completed": True,
        "target_directory": target,
    }


def test_ai_profile_keeps_reviewed_writers_hidden_and_reachable(tmp_path):
    from opentrack_ai.semantic.capabilities import CAPABILITIES

    registry = Registry(Service(tmp_path, False, False), profile="ai")
    implementation_tools = {
        tool_name
        for capability in CAPABILITIES
        for tool_name in capability.implementation_tools
    }
    low_level_writers = implementation_tools & REVIEWED_WRITERS

    assert low_level_writers
    assert low_level_writers <= registry._writer_tools.keys()
    # preview_consist_workflow is both a reviewed writer and directly visible in ai profile
    directly_visible = low_level_writers & registry.tools.keys()
    assert directly_visible == {"opentrack_preview_consist_workflow"}
    assert "opentrack_publish_railway_plan" in registry.tools


def test_every_capability_tool_is_directly_or_bridge_reachable_in_ai_profile(
    tmp_path,
):
    from opentrack_ai.semantic.capabilities import CAPABILITIES

    registry = Registry(Service(tmp_path, False, False), profile="ai")
    implementation_tools = {
        tool_name
        for capability in CAPABILITIES
        for tool_name in capability.implementation_tools
    }
    direct = implementation_tools & registry.tools.keys()
    bridged = implementation_tools & REVIEWED_WRITERS
    bridged_readers = implementation_tools & REVIEWED_READERS

    assert implementation_tools == direct | bridged | bridged_readers
    # preview_consist_workflow is both directly visible and a reviewed writer
    overlap = direct & bridged
    assert overlap == {"opentrack_preview_consist_workflow"}
    assert direct & bridged_readers == {
        "opentrack_inspect_external_worksheet_windows",
        "opentrack_inspect_infraatlas_exchange",
        "opentrack_preflight_native_treno_bundle_import",
        "opentrack_prepare_external_worksheet_handoff",
        "opentrack_verify_external_worksheet_handoff",
    }
    # preview_consist_workflow is both a reviewed writer and directly visible in ai profile
    visible_writers = REVIEWED_WRITERS & registry.tools.keys()
    assert visible_writers == {"opentrack_preview_consist_workflow"}
    assert {
        "opentrack_prepare_operations",
        "opentrack_compile_route_bundle",
        "opentrack_evaluate_native_run",
        "opentrack_verify_native_timetable_visits",
        "opentrack_verify_native_throat_passage",
        "opentrack_verify_native_route_protection",
        "opentrack_verify_native_turnround_chain",
        "opentrack_create_native_balise",
        "opentrack_merge_native_rws_route",
    } <= registry.tools.keys()


def test_native_capability_tools_disclose_the_actual_ai_entry_points(tmp_path):
    _authorize_test_workspace(tmp_path)
    registry = Registry(Service(tmp_path, False, False), profile="ai")
    native_writes = {"opentrack_create_native_balise", "opentrack_merge_native_rws_route"}
    hidden_reader = "opentrack_inspect_native_rws"
    direct_reader = "opentrack_inspect_infraatlas_exchange"
    receipt = registry.dispatch("opentrack_get_railway_capabilities", {
        "query": "", "tool_names": sorted(native_writes | {hidden_reader, direct_reader}),
    })
    schemas = receipt["tool_schemas"]
    for name in native_writes:
        row = schemas[name]
        assert row["directly_callable_in_ai_profile"] is True
        assert row["reviewed_writer"] is False
        assert row["callable_via_inspect_railway"] is False
        assert "allow_native_launch" in row["inputSchema"]["required"]
        assert row["inputSchema"]["properties"]["allow_native_launch"]["const"] is True
    assert schemas[hidden_reader]["directly_callable_in_ai_profile"] is False
    assert schemas[direct_reader]["directly_callable_in_ai_profile"] is True
    assert all(schemas[name]["callable_via_inspect_railway"] for name in (hidden_reader, direct_reader))


def test_same_plan_cannot_publish_an_unbound_writer(tmp_path):
    plan = _sequence_plan()
    action_id, tool_name = next(
        (action.action_id, action.inputs["implementation_tools"][0])
        for action in plan.actions
        if action.action_id == "railway_network_archive_build"
    )
    registry = _FakeRegistry(
        _writer(lambda args: _receipt(args.target_directory), tool_name)
    )

    with pytest.raises(APIError) as refused:
        publish(
            _request(
                plan,
                action_id=action_id,
                tool_name="opentrack_edit_current_timetable",
                arguments={"target_directory": "OTProjects/Output/Other"},
            ),
            registered_tools=registry._writer_tools,
            dispatch=registry.dispatch,
        )
    assert refused.value.code == "PUBLICATION_TOOL_NOT_IN_ACTION"


def test_historical_requirement_inventory_remains_explicit_source_evidence():
    from opentrack_ai.coverage import read_packaged_coverage
    from opentrack_ai.models import FunctionCoverage

    result = read_packaged_coverage(
        FunctionCoverage(scope="packaged", section="summary", require_fresh=False)
    )

    assert result["summary"]["original_requirements"] == 176
    assert "saved_function_record_provenance" in result["summary"]
    assert result["summary"]["goal_complete"] is False
    assert "Historical function status" in result["evidence_level"]


def _authorize_test_workspace(root: Path) -> None:
    from opentrack_ai import license_authorization

    license_authorization.record_authorization(
        root,
        user_statement="I confirm a valid full OpenTrack licence for this local test.",
        user_scope="Automated local semantic gateway regression",
        purpose="Verify real AI-profile schema discovery and reviewed native publication.",
    )


def test_get_railway_capabilities_returns_live_hidden_writer_schemas_in_ai_profile(
    tmp_path,
):
    _authorize_test_workspace(tmp_path)
    registry = Registry(Service(tmp_path, False, False), profile="ai")

    response = registry.dispatch(
        "opentrack_get_railway_capabilities",
        {"query": "灯位", "include_tool_schemas": True},
    )
    cap_ids = [row["capability_id"] for row in response["capabilities"]]
    assert "railway.signal_authoring" in cap_ids
    sig_schema = response["tool_schemas"][
        "opentrack_preview_signal_type_configuration"
    ]
    assert sig_schema["reviewed_writer"] is True
    assert sig_schema["directly_callable_in_ai_profile"] is False
    assert sig_schema["read_only"] is False
    assert "properties" in sig_schema["inputSchema"]
    assert "target_path" in sig_schema["inputSchema"]["properties"]

    explicit = registry.dispatch(
        "opentrack_get_railway_capabilities",
        {
            "tool_names": [
                "opentrack_edit_saved_geometry",
                "opentrack_create_project",
                "opentrack_list_catalog",
            ]
        },
    )
    assert "opentrack_edit_saved_geometry" in explicit["tool_schemas"]
    assert "opentrack_create_project" not in explicit["tool_schemas"]
    assert "opentrack_list_catalog" not in explicit["tool_schemas"]
    unavailable = {row["tool"]: row["reason"] for row in explicit["unavailable_tools"]}
    assert unavailable["opentrack_create_project"] == "blocked_legacy_tool"
    assert (
        unavailable["opentrack_list_catalog"]
        == "not_in_capability_catalog"
    )


def test_real_ai_registry_publishes_created_signal_and_reads_back_natively(tmp_path):
    """Full AI-profile loop: capability + schema -> compile -> preview -> publish -> native readback."""
    import hashlib
    from opentrack_ai.current_archive import writer as archive_writer
    from opentrack_ai.current_archive.graphic_alignment import make_signal_placement
    from opentrack_ai.current_archive.multi_document import generate
    from opentrack_ai.current_archive.saved_geometry import position
    from opentrack_ai.current_archive.signal_type_workflow.core import (
        load as load_signal_doc,
        preview as preview_signal_doc,
    )
    from test_itinerary_native_edit import schematic_document

    _authorize_test_workspace(tmp_path)
    registry = Registry(Service(tmp_path, False, False), profile="ai")

    doc_bytes, _ = schematic_document(generate.spec(), [("left", 0), ("right", 0)])
    case_dir = tmp_path / "OTAI" / "workspaces" / "signal_case"
    case_dir.mkdir(parents=True, exist_ok=True)
    source_rel = "OTAI/workspaces/signal_case/source.opentrack"
    source_file = tmp_path / source_rel
    source_file.write_bytes(doc_bytes)
    source_sha = hashlib.sha256(doc_bytes).hexdigest()

    root, _, models, ids = load_signal_doc(doc_bytes)
    free_end = next(
        model
        for model in models
        if archive_writer.kind(model) == "OTEndModel"
        and model.contents[11].value is None
    )
    new_signal_id = max(ids) + 1
    creation_spec = {
        "action": "create",
        "signal_type": "main_distant_three_aspect",
        "main_role": "exit",
        "warning_speed_kmh": 0,
        "creation": {
            "end_id": free_end.contents[0].value,
            "name": "AI Gateway Exit",
            "model_id": new_signal_id,
            "placement": make_signal_placement(free_end, *position(free_end)),
            "sight_m": 400,
            "delay_s": 0,
            "show_symbol": True,
            "show_icon": True,
        },
    }

    plan = registry.dispatch(
        "opentrack_compile_railway_plan",
        {
            "requirement": {
                "request_id": "ai-signal-create",
                "objective": "Create a three-aspect combined exit signal on an existing worksheet.",
                "acceptance_wanted": "offline_candidate",
                "stations": ["Station A"],
                "tracks": ["Track 1"],
                "requested_capabilities": ["railway.signal_authoring"],
            }
        },
    )
    target_rel = "OTAI/workspaces/signal_case/published-signal.opentrack"
    target_file = tmp_path / target_rel

    # Preview through orchestrator using step_inputs without modifying plan hash.
    preview_result = registry.dispatch(
        "opentrack_preview_railway_plan",
        {
            "plan": plan,
            "expected_plan_id": plan["plan_id"],
            "step_inputs": {
                "railway_signal_authoring": {
                    "tool_name": "opentrack_preview_signal_type_configuration",
                    "arguments": {
                        "source": {"path": source_rel, "sha256": source_sha},
                        "configuration": creation_spec,
                        "target_path": target_rel,
                    },
                }
            },
        },
    )
    sig_step = next(
        row for row in preview_result["steps"] if row["action_id"] == "railway_signal_authoring"
    )
    assert sig_step["status"] == "previewed"
    assert preview_result["native_archive_written"] is False
    assert not target_file.exists()

    # Publish through real opentrack_publish_railway_plan (verifies registry_bridge.publish).
    published = registry.dispatch(
        "opentrack_publish_railway_plan",
        {
            "plan": plan,
            "expected_plan_id": plan["plan_id"],
            "action_id": "railway_signal_authoring",
            "tool_name": "opentrack_preview_signal_type_configuration",
            "arguments": {
                "source": {"path": source_rel, "sha256": source_sha},
                "configuration": creation_spec,
                "target_path": target_rel,
            },
            "allow_explicit_publish": True,
        },
    )
    assert published["publication"]["saved"] is True
    assert published["publication"]["commit_completed"] is True
    assert published["native_application_started"] is False
    assert target_file.is_file()
    assert source_file.read_bytes() == doc_bytes

    # Independent fresh readback of the saved native .opentrack file.
    saved_bytes = target_file.read_bytes()
    _, inspected = preview_signal_doc(saved_bytes, {"action": "inspect"})
    created = next(
        row for row in inspected["signals"] if row["model_id"] == new_signal_id
    )
    assert created["type_role_location"] == [25, 4, 2]
    assert created["warning_speed_kmh"] == 0


def test_real_ai_registry_execute_plan_writes_preferences_and_records_rollback_on_failure(
    tmp_path,
):
    """Execute a multi-step compiled plan via step_inputs on the real ai Registry."""
    import hashlib

    _authorize_test_workspace(tmp_path)
    registry = Registry(Service(tmp_path, False, False), profile="ai")

    pref_bytes = (
        b"// OpenTrack Preferences Export / Run-File\r\n"
        b"Start Day Offset##\r\nStart Time#10:20:00#\r\n"
        b"Stop Day Offset##\r\nStop Time#10:30:00#\r\n"
        b"Step#0.2#\r\nDelay Scenario#0#\r\n"
        b"Infrastructure Document#D:\\rail\\OTDocuments\\A.opentrack#\r\n"
    )
    case_dir = tmp_path / "OTAI" / "workspaces" / "prefs_case"
    case_dir.mkdir(parents=True, exist_ok=True)
    pref_rel = "OTAI/workspaces/prefs_case/base.run"
    target_rel = "OTAI/workspaces/prefs_case/updated.run"
    pref_src = tmp_path / pref_rel
    pref_src.write_bytes(pref_bytes)
    pref_sha = hashlib.sha256(pref_bytes).hexdigest()

    plan = _rebind_plan(
        CompiledPlan(
            plan_id="0" * 64,
            requirement_id="ai-exec-rollback",
            actions=[
                {
                    "action_id": "step_prefs",
                    "capability_id": "railway.simulation_config_and_disturbances",
                    "purpose": "Write updated preferences copy",
                    "depends_on": [],
                    "inputs": {
                        "implementation_tools": [
                            "opentrack_edit_runfile_parameters",
                            "opentrack_edit_native_preferences",
                        ]
                    },
                    "publication": "explicit_publish",
                },
                {
                    "action_id": "step_fail",
                    "capability_id": "railway.signal_authoring",
                    "purpose": "Trigger downstream failure after step 1 publishes",
                    "depends_on": ["step_prefs"],
                    "inputs": {
                        "implementation_tools": [
                            "opentrack_preview_signal_type_configuration"
                        ]
                    },
                    "publication": "explicit_publish",
                },
            ],
            edges=[{"source": "step_prefs", "target": "step_fail"}],
            assertions=[],
        )
    )

    executed = registry.dispatch(
        "opentrack_execute_railway_plan",
        {
            "plan": plan.model_dump(mode="json"),
            "expected_plan_id": plan.plan_id,
            "allow_explicit_publish": True,
            "step_inputs": {
                "step_prefs": {
                    "tool_name": "opentrack_edit_native_preferences",
                    "arguments": {
                        "source": {"path": pref_rel, "sha256": pref_sha},
                        "changes": {"Delay Scenario": "-1", "Step": "0.5"},
                        "target_path": target_rel,
                    },
                },
                "step_fail": {
                    "tool_name": "opentrack_preview_signal_type_configuration",
                    "arguments": {
                        "source": {
                            "path": "OTAI/workspaces/prefs_case/missing.opentrack",
                            "sha256": "0" * 64,
                        },
                        "configuration": {"action": "inspect"},
                        "target_path": "OTAI/workspaces/prefs_case/never.opentrack",
                    },
                },
            },
        },
    )
    assert executed["overall"] == "failed"
    assert executed["native_archive_written"] is True
    assert executed["steps"][0]["status"] == "published"
    assert executed["steps"][0]["tool_name"] == "opentrack_edit_native_preferences"
    assert executed["steps"][1]["status"] == "failed"
    assert len(executed["rolled_back"]) == 1
    rollback = executed["rolled_back"][0]
    assert rollback["action_id"] == "step_prefs"
    assert rollback["status"] == "rollback_recorded"
    assert rollback["rollback_action"]["tool_name"] == "__delete_fresh_target__"
    assert rollback["rollback_action"]["arguments"]["target_path"].replace(
        "\\", "/"
    ).endswith("OTAI/workspaces/prefs_case/updated.run")
    saved_text = (tmp_path / target_rel).read_text(encoding="ascii")
    assert "Delay Scenario#-1#" in saved_text
    assert "Step#0.5#" in saved_text


def test_real_ai_registry_scaffolds_project_and_reads_back_with_ai_inspectors(
    tmp_path,
):
    """Full standalone AI-profile loop: scaffold fresh native project -> read back via rebuilt AI inspectors."""
    import hashlib
    from test_empty_project import sources as empty_project_sources

    _authorize_test_workspace(tmp_path)
    registry = Registry(Service(tmp_path, False, False), profile="ai")
    assert {
        "opentrack_inspect_multi_document_project",
        "opentrack_inspect_current_archive",
        "opentrack_list_current_route_objects",
        "opentrack_query_native_worksheet",
    } <= registry.tools.keys()
    header_bytes, shape_bytes = empty_project_sources()
    donor_dir = tmp_path / "OTAI" / "workspaces" / "scaffold_donor"
    donor_dir.mkdir(parents=True, exist_ok=True)
    header_rel = "OTAI/workspaces/scaffold_donor/header.opentrack"
    shape_rel = "OTAI/workspaces/scaffold_donor/shapes.archive"
    (tmp_path / header_rel).write_bytes(header_bytes)
    (tmp_path / shape_rel).write_bytes(shape_bytes)

    plan = registry.dispatch(
        "opentrack_compile_railway_plan",
        {
            "requirement": {
                "request_id": "ai-scaffold-readback",
                "objective": "Initialize an empty native project and inspect its catalogs.",
                "acceptance_wanted": "offline_candidate",
                "stations": ["Station"],
                "requested_capabilities": ["railway.project_scaffold"],
            }
        },
    )
    target_rel = "OTProjects/AIScaffoldDemo"
    (tmp_path / "OTProjects").mkdir(parents=True, exist_ok=True)
    exec_root = (tmp_path / target_rel).resolve().as_posix()
    published = registry.dispatch(
        "opentrack_publish_railway_plan",
        {
            "plan": plan,
            "expected_plan_id": plan["plan_id"],
            "action_id": "railway_project_scaffold",
            "tool_name": "opentrack_initialize_empty_current_project",
            "allow_explicit_publish": True,
            "arguments": {
                "target_directory": target_rel,
                "header_document": {
                    "path": header_rel,
                    "sha256": hashlib.sha256(header_bytes).hexdigest(),
                },
                "shape_archive": {
                    "path": shape_rel,
                    "sha256": hashlib.sha256(shape_bytes).hexdigest(),
                },
                "document_names": ["Station", "Link"],
                "execution_root": exec_root,
                "run_filename": "starter.run",
                "train_types": ["instructional"],
            },
        },
    )
    assert published["publication"]["saved"] is True
    assert published["publication"]["commit_completed"] is True
    assert published["publication"]["target_directory"] is not None
    assert (tmp_path / target_rel / "starter.run").is_file()

    archive_info = registry.dispatch(
        "opentrack_inspect_current_archive",
        {
            "source_path": f"{target_rel}/OTData/empty.trains",
            "catalog": "trains",
        },
    )
    assert archive_info["catalog"] == "trains"
    assert len(archive_info["source_sha256"]) == 64
    route_objects = registry.dispatch(
        "opentrack_list_current_route_objects",
        {
            "source_path": f"{target_rel}/OTDocuments/Station.opentrack",
            "kind": "OTRoute",
        },
    )
    assert route_objects["total_count"] == 0
    assert route_objects["items"] == []
    assert len(route_objects["source_sha256"]) == 64
    station_doc_rel = f"{target_rel}/OTDocuments/Station.opentrack"
    station_doc_sha = hashlib.sha256((tmp_path / station_doc_rel).read_bytes()).hexdigest()
    worksheet_query = registry.dispatch(
        "opentrack_query_native_worksheet",
        {
            "source": {"path": station_doc_rel, "sha256": station_doc_sha},
            "query": {"kind": "kilometre_conflicts"},
        },
    )
    assert worksheet_query["matches"] == []
    assert worksheet_query["document"] == "Station"
    assert worksheet_query["read_only"] is True
    project_files = {
        path.relative_to(tmp_path / target_rel).as_posix(): hashlib.sha256(
            path.read_bytes()
        ).hexdigest()
        for path in sorted((tmp_path / target_rel).rglob("*"))
        if path.is_file()
    }
    project_summary = registry.dispatch(
        "opentrack_inspect_multi_document_project",
        {
            "domain": "multi_document",
            "source_project": {
                "project_directory": target_rel,
                "files": project_files,
                "complete_project_inventory": True,
                "run_file": "starter.run",
                "execution_root": exec_root,
            },
            "section": "summary",
        },
    )
    assert project_summary["domain"] == "multi_document"
    assert project_summary["counts"]["documents"] == 2
    assert project_summary["native_execution"] is False


def test_real_ai_registry_dispatches_reviewed_readers_and_publishes_page_layout(
    tmp_path,
):
    """Stage 1 E2E: schema discovery, page layout publish, reviewed-reader dispatch & guards."""
    import hashlib
    from test_saved_page_layout import worksheet as make_page_worksheet

    _authorize_test_workspace(tmp_path)
    registry = Registry(Service(tmp_path, False, False), profile="ai")
    # 1. Live schema lookup marks hidden standalone readers cleanly.
    caps = registry.dispatch(
        "opentrack_get_railway_capabilities",
        {
            "query": "",
            "tool_names": [
                "opentrack_discover_network_routes",
                "opentrack_inspect_saved_page_layout",
                "opentrack_edit_saved_page_layout",
                "opentrack_list_catalog",
            ],
        },
    )
    schemas = caps["tool_schemas"]
    assert schemas["opentrack_discover_network_routes"]["reviewed_reader"] is True
    assert (
        schemas["opentrack_discover_network_routes"]["callable_via_inspect_railway"]
        is True
    )
    assert schemas["opentrack_inspect_saved_page_layout"]["reviewed_reader"] is True
    assert schemas["opentrack_edit_saved_page_layout"]["reviewed_writer"] is True
    assert "opentrack_list_catalog" not in schemas

    # 2. Publish saved page layout via railway.worksheet_presentation and read back via inspector_calls.
    src_bytes = make_page_worksheet(4)
    src_rel = "OTAI/workspaces/PageLayout/original.opentrack"
    dst_rel = "OTAI/workspaces/PageLayout/updated.opentrack"
    (tmp_path / src_rel).parent.mkdir(parents=True, exist_ok=True)
    (tmp_path / src_rel).write_bytes(src_bytes)
    src_sha = hashlib.sha256(src_bytes).hexdigest()

    plan = registry.dispatch(
        "opentrack_compile_railway_plan",
        {
            "requirement": {
                "request_id": "ai-page-layout-e2e",
                "objective": "Update worksheet page layout to landscape and inspect result.",
                "acceptance_wanted": "offline_candidate",
                "requested_capabilities": ["railway.worksheet_presentation"],
            }
        },
    )
    published = registry.dispatch(
        "opentrack_publish_railway_plan",
        {
            "plan": plan,
            "expected_plan_id": plan["plan_id"],
            "action_id": "railway_worksheet_presentation",
            "tool_name": "opentrack_edit_saved_page_layout",
            "allow_explicit_publish": True,
            "arguments": {
                "worksheet": {"path": src_rel, "sha256": src_sha},
                "orientation": "landscape",
                "target_path": dst_rel,
            },
        },
    )
    assert published["publication"]["saved"] is True
    dst_sha = hashlib.sha256((tmp_path / dst_rel).read_bytes()).hexdigest()

    inspected = registry.dispatch(
        "opentrack_inspect_railway",
        {
            "requirement": {
                "request_id": "ai-reader-e2e",
                "objective": "Read updated worksheet layout and parse an engine curve.",
                "acceptance_wanted": "offline_candidate",
            },
            "inspector_calls": [
                {
                    "tool_name": "opentrack_inspect_saved_page_layout",
                    "arguments": {
                        "worksheet": {"path": dst_rel, "sha256": dst_sha}
                    },
                },
                {
                    "tool_name": "opentrack_parse_engine_curve_text",
                    "arguments": {"content": "0\t120\r\n100\t80\r\n"},
                },
            ],
        },
    )
    assert len(inspected["inspector_results"]) == 2
    layout_result = inspected["inspector_results"][0]["result"]
    assert layout_result["orientation"] == "landscape"
    curve_result = inspected["inspector_results"][1]["result"]
    assert len(curve_result["diagram"]["points"]) == 2
    assert any(
        obs.get("source") == "reviewed_reader"
        and obs.get("tool") == "opentrack_inspect_saved_page_layout"
        for obs in inspected["tool_observations"]
    )

    # 3. Execute a mixed-capability step using a read-only reader via step_inputs (no write).
    executed_ro = registry.dispatch(
        "opentrack_execute_railway_plan",
        {
            "plan": plan,
            "expected_plan_id": plan["plan_id"],
            "allow_explicit_publish": False,
            "step_inputs": {
                "railway_inspect_project": {
                    "tool_name": "opentrack_get_function_coverage",
                    "arguments": {},
                },
                "railway_worksheet_presentation": {
                    "tool_name": "opentrack_inspect_saved_page_layout",
                    "arguments": {
                        "worksheet": {"path": dst_rel, "sha256": dst_sha}
                    },
                },
            },
        },
    )
    assert executed_ro["overall"] == "published", executed_ro["steps"]
    assert executed_ro["native_archive_written"] is False
    assert all(step["status"] == "completed" for step in executed_ro["steps"])

    # 4. opentrack_inspect_railway refuses writers, blocked legacy tools and self-recursion.
    for bad_tool, expected_code in (
        ("opentrack_edit_native_preferences", "INSPECTOR_TOOL_REFUSED"),
        ("opentrack_create_project", "INSPECTOR_TOOL_BLOCKED"),
        ("opentrack_inspect_railway", "INSPECTOR_TOOL_REFUSED"),
    ):
        with pytest.raises(APIError) as excinfo:
            registry.dispatch(
                "opentrack_inspect_railway",
                {
                    "requirement": {
                        "request_id": "ai-reader-guard",
                        "objective": "Reject unsafe inspector call.",
                        "acceptance_wanted": "offline_candidate",
                    },
                    "inspector_calls": [{"tool_name": bad_tool, "arguments": {}}],
                },
            )
        assert excinfo.value.code == expected_code
