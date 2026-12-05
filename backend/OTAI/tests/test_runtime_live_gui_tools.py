"""Regression tests for live GUI parity MCP tools, coverage and safety gates."""

from __future__ import annotations

from hashlib import sha256
from pathlib import Path
import re
import sys

import pytest

from opentrack_ai import (
    license_authorization,
    runtime_live_common,
    runtime_live_corridor_timetable_tools,
    runtime_live_document_tools,
    runtime_live_exchange_tools,
    runtime_live_simulation_tools,
    runtime_live_worksheet_tools,
)
from opentrack_ai.errors import APIError
from opentrack_ai.registry import Registry
from opentrack_ai.semantic.capabilities import CAPABILITIES
from opentrack_ai.service import Service


NEW_LIVE_GUI_TOOLS = {
    "opentrack_run_native_live_simulation_session",
    "opentrack_manage_native_occupation_table",
    "opentrack_apply_native_switch_defaults",
    "opentrack_manage_native_live_documents",
    "opentrack_export_native_all_databases",
    "opentrack_export_native_depot_diagram",
    "opentrack_manage_native_document_sets",
    "opentrack_open_native_document_batch",
    "opentrack_print_native_document",
    "opentrack_manage_native_preferences",
    "opentrack_edit_native_worksheet_session",
    "opentrack_export_native_worksheet_graphics",
    "opentrack_edit_native_movement_table",
    "opentrack_operate_native_worksheet_clipboard",
    "opentrack_edit_native_worksheet_font_style",
    "opentrack_manage_native_corridor",
    "opentrack_operate_native_timetable",
    "opentrack_retire_native_movements",
    "opentrack_manage_native_plot_and_delays",
    "opentrack_export_native_specialized_network",
    "opentrack_import_native_legacy_infrastructure",
    "opentrack_exchange_native_gmodel_database",
    "opentrack_run_native_protim_exchange",
    "opentrack_export_native_opn_attachments",
    "opentrack_inspect_native_partner_modes",
}

NEW_CAPABILITY_IDS = {
    "railway.live_simulation_dispatch",
    "railway.live_session_and_documents",
    "railway.live_worksheet_operations",
    "railway.live_corridor_and_timetable",
    "railway.live_partner_diagnostics",
}


def _authorize(root: Path) -> None:
    license_authorization.record_authorization(
        root,
        user_statement="I confirm a valid full OpenTrack licence for automated tests.",
        user_scope="Automated unit test suite",
        purpose="Verify live GUI parity MCP tool registration, schemas and safety gates.",
    )


def test_all_120_bridge_allowlisted_ops_and_lamp_capture_are_covered_in_otai():
    worktree = Path(__file__).resolve().parents[3]
    bridge_py = worktree / "native-runtime-bridge" / "python"
    if str(bridge_py) not in sys.path:
        sys.path.insert(0, str(bridge_py))
    from opentrack_runtime_bridge.client import ALLOWLISTED_OPS

    client_src = (bridge_py / "opentrack_runtime_bridge" / "client.py").read_text(encoding="utf-8")
    op_to_methods: dict[str, set[str]] = {op: set() for op in ALLOWLISTED_OPS}
    current_method: str | None = None
    for line in client_src.splitlines():
        method_match = re.match(r"^\s+def\s+([a-zA-Z0-9_]+)\s*\(", line)
        if method_match:
            current_method = method_match.group(1)
        if current_method:
            for op_match in re.finditer(r'self\.call\(\s*"([a-z0-9_]+)"', line):
                op_name = op_match.group(1)
                if op_name in op_to_methods:
                    op_to_methods[op_name].add(current_method)

    otai_dir = worktree / "backend" / "OTAI" / "opentrack_ai"
    corpus = "\n".join(
        path.read_text(encoding="utf-8", errors="ignore")
        for path in otai_dir.rglob("*.py")
    )
    uncovered = []
    for op in sorted(ALLOWLISTED_OPS):
        if op in corpus:
            continue
        if any(f".{method}(" in corpus for method in op_to_methods[op]):
            continue
        uncovered.append(op)
    assert len(ALLOWLISTED_OPS) == 120
    assert uncovered == []
    assert "capture_paused_signal_lamps" in corpus


def test_live_gui_tools_registered_in_ai_profile_and_capability_catalog(tmp_path):
    ai = Registry(Service(tmp_path, False, False), profile="ai")
    expected_direct = NEW_LIVE_GUI_TOOLS | {
        "opentrack_simulation_control",
        "opentrack_edit_current_itinerary",
        "opentrack_export_itinerary_margins",
    }
    assert expected_direct <= ai.tools.keys()
    cap_by_id = {cap.capability_id: cap for cap in CAPABILITIES}
    assert NEW_CAPABILITY_IDS <= cap_by_id.keys()
    all_cap_tools = {tool for cap in CAPABILITIES for tool in cap.implementation_tools}
    assert expected_direct <= all_cap_tools
    assert {
        "opentrack_edit_current_route_approach_batch",
        "opentrack_get_engine_diagram",
        "opentrack_get_itinerary_margins",
        "opentrack_inspect_railml_timetable",
    } <= all_cap_tools

    for name in NEW_LIVE_GUI_TOOLS:
        schema = ai.tools[name].schema()["inputSchema"]
        assert "allow_native_launch" in schema["required"]
        assert schema["properties"]["allow_native_launch"]["const"] is True


@pytest.mark.parametrize(
    "query_text,expected_cap",
    [
        ("手动控灯", "railway.live_simulation_dispatch"),
        ("灯色截图", "railway.live_simulation_dispatch"),
        ("全部保存", "railway.live_session_and_documents"),
        ("打印文档", "railway.live_session_and_documents"),
        ("剪贴板", "railway.live_worksheet_operations"),
        ("图层顺序", "railway.live_worksheet_operations"),
        ("走廊显示", "railway.live_corridor_and_timetable"),
        ("删除进路", "railway.live_corridor_and_timetable"),
        ("OPN附件", "railway.live_partner_diagnostics"),
        ("伙伴模式", "railway.live_partner_diagnostics"),
        ("live simulation breakpoint", "railway.live_simulation_dispatch"),
        ("clipboard layer font", "railway.live_worksheet_operations"),
    ],
)
def test_live_gui_capabilities_discoverable_via_chinese_and_english_queries(
    tmp_path, query_text, expected_cap
):
    _authorize(tmp_path)
    ai = Registry(Service(tmp_path, False, False), profile="ai")
    result = ai.dispatch("opentrack_get_railway_capabilities", {"query": query_text})
    ids = {row["capability_id"] for row in result["capabilities"]}
    assert expected_cap in ids


@pytest.mark.parametrize(
    "objective,expected_cap",
    [
        ("运行实时仿真并在红灯暂停后执行手动控灯和灯色截图", "railway.live_simulation_dispatch"),
        ("执行全部保存并导出全部数据库和机务段图", "railway.live_session_and_documents"),
        ("框选工作表图形后调整图层顺序并操作剪贴板复制粘贴", "railway.live_worksheet_operations"),
        ("修改走廊显示并同步时刻表后删除进路", "railway.live_corridor_and_timetable"),
        ("导出OPN附件并检查PULS伙伴模式", "railway.live_partner_diagnostics"),
    ],
)
def test_compiler_infers_live_gui_capabilities_and_emits_launch_warning(
    tmp_path, objective, expected_cap
):
    _authorize(tmp_path)
    ai = Registry(Service(tmp_path, False, False), profile="ai")
    plan = ai.dispatch(
        "opentrack_compile_railway_plan",
        {
            "requirement": {
                "request_id": f"req-{expected_cap}",
                "objective": objective,
                "acceptance_wanted": "offline_candidate",
            }
        },
    )
    cap_ids = {action["capability_id"] for action in plan["actions"]}
    assert expected_cap in cap_ids
    assert any("allow_native_launch=true" in msg for msg in plan["warnings"])


def test_live_gui_tools_enforce_strict_validation_and_authorization(tmp_path):
    ai = Registry(Service(tmp_path, False, False), profile="ai")

    # Without software authorization, dispatch refuses before touching OpenTrack.
    unauth = ai.envelope(
        "opentrack_inspect_native_partner_modes",
        {"allow_native_launch": True, "operation": "partner_mode_status"},
    )
    assert unauth["ok"] is False
    assert unauth["error"]["code"] == "SOFTWARE_AUTHORIZATION_REQUIRED"

    _authorize(tmp_path)

    # allow_native_launch=False rejected.
    bad_launch = ai.envelope(
        "opentrack_inspect_native_partner_modes",
        {"allow_native_launch": False, "operation": "partner_mode_status"},
    )
    assert bad_launch["ok"] is False
    assert bad_launch["error"]["code"] == "INVALID_ARGUMENTS"

    # Extra unknown field rejected.
    bad_extra = ai.envelope(
        "opentrack_inspect_native_partner_modes",
        {"allow_native_launch": True, "operation": "partner_mode_status", "unexpected": 1},
    )
    assert bad_extra["ok"] is False
    assert bad_extra["error"]["code"] == "INVALID_ARGUMENTS"

    # Mutating occupation table without output_archive rejected.
    bad_occ = ai.envelope(
        "opentrack_manage_native_occupation_table",
        {
            "allow_native_launch": True,
            "source_path": "a.opentrack",
            "source_sha256": "a" * 64,
            "action": "add",
            "edge_ids": [1],
        },
    )
    assert bad_occ["ok"] is False
    assert bad_occ["error"]["code"] == "INVALID_ARGUMENTS"

    # Live documents in-place save without staging_directory rejected.
    bad_doc = ai.envelope(
        "opentrack_manage_native_live_documents",
        {
            "allow_native_launch": True,
            "documents": [
                {"alias": "ws", "source_path": "a.opentrack", "source_sha256": "a" * 64}
            ],
            "actions": [{"kind": "save_all", "action": "save"}],
        },
    )
    assert bad_doc["ok"] is False
    assert bad_doc["error"]["code"] == "INVALID_ARGUMENTS"

    # export_all_databases requires exact 6 families in stock order.
    bad_db = ai.envelope(
        "opentrack_export_native_all_databases",
        {
            "allow_native_launch": True,
            "action": "inspect",
            "target_directory": "out_db",
            "databases": [
                {"family": "trains", "source_path": "t.trains", "source_sha256": "a" * 64}
            ],
        },
    )
    assert bad_db["ok"] is False
    assert bad_db["error"]["code"] == "INVALID_ARGUMENTS"

    # Movement table accept without output_archive rejected.
    bad_mt = ai.envelope(
        "opentrack_edit_native_movement_table",
        {
            "allow_native_launch": True,
            "source_path": "a.opentrack",
            "source_sha256": "a" * 64,
            "table_kind": "routes",
            "selected_graphic_ids": [10],
            "decision": "accept",
        },
    )
    assert bad_mt["ok"] is False
    assert bad_mt["error"]["code"] == "INVALID_ARGUMENTS"


def test_owned_bridge_session_creates_ascii_exe_alias_and_yields_session_and_client(
    tmp_path, monkeypatch
):
    _authorize(tmp_path)
    fake_stock = tmp_path / "OpenTrack.exe"
    fake_stock.write_bytes(b"MZ-fake-stock-opentrack-binary")
    fake_launcher = tmp_path / "launcher.exe"
    fake_launcher.write_bytes(b"MZ-fake-launcher")

    captured: dict[str, object] = {}

    class FakeClient:
        def health(self):
            return {"ok": True}

    class FakeSession:
        def __init__(self, launcher, stock, *, data_root=None, **kwargs):
            captured["launcher"] = launcher
            captured["stock"] = stock
            captured["data_root"] = data_root
            captured["kwargs"] = dict(kwargs)
            alias = kwargs.get("isolated_defaults_path")
            if alias is not None:
                alias_path = Path(alias)
                captured["alias_exists_at_init"] = alias_path.is_file()
                captured["alias_bytes_match"] = alias_path.read_bytes() == fake_stock.read_bytes()
            self.session_info = {"pid": 4242}
            self._client = FakeClient()

        def __enter__(self):
            return self._client

        def __exit__(self, exc_type, exc, tb):
            return False

    class FakeBridgeMod:
        RuntimeBridgeSession = FakeSession

    monkeypatch.setattr(
        runtime_live_common,
        "authorized_bridge",
        lambda root: (FakeBridgeMod, fake_launcher, fake_stock),
    )

    with runtime_live_common.owned_bridge_session(
        tmp_path, isolated_preferences=True
    ) as (bridge_mod, session, client):
        assert bridge_mod is FakeBridgeMod
        assert isinstance(session, FakeSession)
        assert session.session_info["pid"] == 4242
        assert isinstance(client, FakeClient)
        alias = Path(captured["kwargs"]["isolated_defaults_path"])
        assert alias.suffix.lower() == ".exe"
        assert re.fullmatch(r"OTAI65-[0-9a-f]{24}", alias.stem)
        assert captured["alias_exists_at_init"] is True
        assert captured["alias_bytes_match"] is True


def test_authorized_bridge_rejects_missing_stock_binary(tmp_path):
    _authorize(tmp_path)
    with pytest.raises(APIError) as exc:
        runtime_live_common.authorized_bridge(tmp_path)
    assert exc.value.code == "NATIVE_BRIDGE_UNAVAILABLE"


def test_mocked_dispatch_across_new_live_modules_verifies_bridge_contracts(
    tmp_path, monkeypatch
):
    _authorize(tmp_path)
    ws = tmp_path / "sample.opentrack"
    ws.write_bytes(b"fake-opentrack-worksheet")
    ws_sha = sha256(ws.read_bytes()).hexdigest()
    out_ws = tmp_path / "out.opentrack"

    recorded: list[tuple[str, object]] = []

    class MockClient:
        def open_document(self, path, *, open_without_images=True):
            recorded.append(("open_document", (str(path), open_without_images)))
            return {"doc_handle": 7, "window_number": 11}

        def set_edge_attrs(self, doc_handle, edge_id, **kwargs):
            recorded.append(("set_edge_attrs", (doc_handle, edge_id, kwargs)))
            return {"updated": True}

        def worksheet_display(self, doc_handle, *, action="inspect", settings=None):
            recorded.append(("worksheet_display", (doc_handle, action, settings)))
            return {"action": action, "settings": settings or {}}

        def save_as(self, doc_handle, target_path):
            recorded.append(("save_as", (doc_handle, str(target_path))))
            Path(target_path).write_bytes(b"saved-worksheet-bytes")
            return {"saved": True}

        def native_preferences_session(self, action="inspect", **kwargs):
            recorded.append(("native_preferences_session", (action, kwargs)))
            return {"action": action, "isolated": True}

        def native_partner_mode_status(self, *, check_rtse_otd_startup=False):
            recorded.append(("native_partner_mode_status", check_rtse_otd_startup))
            return {"otd": False, "rtse": False, "aeplan": False, "puls": False}

        def native_occupation_table(self, doc_path, **kwargs):
            recorded.append(("native_occupation_table", (str(doc_path), kwargs)))
            return {"groups": []}

        def native_corridor_display(self, src_path, src_sha, *, action="inspect", settings=None):
            recorded.append(("native_corridor_display", (str(src_path), src_sha, action, settings)))
            return {"showRouteOccupationDirection": 3}

    class MockSession:
        session_info = {"pid": 9999}

    from contextlib import contextmanager

    @contextmanager
    def fake_session(root, **kwargs):
        recorded.append(("session", kwargs))
        yield object(), MockSession(), MockClient()

    for mod in (
        runtime_live_worksheet_tools,
        runtime_live_document_tools,
        runtime_live_exchange_tools,
        runtime_live_simulation_tools,
        runtime_live_corridor_timetable_tools,
    ):
        monkeypatch.setattr(mod, "owned_bridge_session", fake_session)

    ai = Registry(Service(tmp_path, False, False), profile="ai")

    r_ws = ai.dispatch(
        "opentrack_edit_native_worksheet_session",
        {
            "allow_native_launch": True,
            "source_path": str(ws),
            "source_sha256": ws_sha,
            "output_archive": str(out_ws),
            "actions": [
                {"kind": "set_edge_attrs", "edge_id": 40, "length": 650, "gradient": 1.5},
                {"kind": "worksheet_display", "action": "inspect"},
            ],
        },
    )
    assert r_ws["saved"] is True
    assert r_ws["source_unchanged"] is True
    assert out_ws.is_file()

    r_pref = ai.dispatch(
        "opentrack_manage_native_preferences",
        {"allow_native_launch": True, "action": "inspect"},
    )
    assert r_pref["preferences_result"]["isolated"] is True
    assert r_pref["isolated_preferences"] is False

    r_partner = ai.dispatch(
        "opentrack_inspect_native_partner_modes",
        {"allow_native_launch": True, "operation": "partner_mode_status"},
    )
    assert r_partner["result"]["puls"] is False
    assert r_partner["isolated_preferences"] is False

    sim_proj = tmp_path / "occ_proj"
    (sim_proj / "OTDocuments").mkdir(parents=True)
    (sim_proj / "OTData").mkdir(parents=True)
    (sim_proj / "OTDocuments" / "Diamond.opentrack").write_bytes(b"fake-opentrack-worksheet")
    (sim_proj / "test.run").write_text("OutputPath#OTOutput#\n", encoding="ascii")
    monkeypatch.setattr(
        runtime_live_simulation_tools,
        "stage_gui_run_project",
        lambda job_dir, proj, rf, **kw: (
            proj,
            proj / rf,
            {proj / rf: sha256((proj / rf).read_bytes()).hexdigest()},
            {rf: sha256((proj / rf).read_bytes()).hexdigest()},
        ),
    )
    r_occ = ai.dispatch(
        "opentrack_manage_native_occupation_table",
        {
            "allow_native_launch": True,
            "project_directory": str(sim_proj),
            "run_file": "test.run",
            "document": "OTDocuments/Diamond.opentrack",
            "action": "list",
        },
    )
    assert r_occ["occupation_result"]["groups"] == []

    cor = tmp_path / "sample.otsimcor"
    cor.write_bytes(b"fake-corridor")
    cor_sha = sha256(cor.read_bytes()).hexdigest()
    r_cor = ai.dispatch(
        "opentrack_manage_native_corridor",
        {
            "allow_native_launch": True,
            "operation": {
                "kind": "corridor_display",
                "source_path": str(cor),
                "source_sha256": cor_sha,
            },
        },
    )
    assert r_cor["result"]["showRouteOccupationDirection"] == 3


def test_workspace_job_dir_and_stage_gui_run_project(tmp_path: Path, monkeypatch):
    expected_parent = (tmp_path / "OTAI" / "workspaces").resolve(strict=False)
    with runtime_live_common.workspace_job_dir(tmp_path, prefix="otai-unit-") as job_dir:
        assert job_dir.is_dir()
        assert job_dir.parent == expected_parent
        assert job_dir.name.startswith("otai-unit-")
        created_path = job_dir
    assert not created_path.exists()

    proj_dir = tmp_path / "demo_proj"
    proj_dir.mkdir()
    fake_inputs = {
        "demo.run": b"OutputPath#OTOutput#\n",
        "OTDocuments/Demo.opentrack": b"doc-payload",
    }
    expected_member_hashes = {
        name: sha256(raw).hexdigest() for name, raw in fake_inputs.items()
    }
    captured_calls: list[tuple[Path, Path, dict[str, bytes], dict, int]] = []

    monkeypatch.setattr(
        runtime_live_common,
        "capture_source",
        lambda directory, run_file: dict(fake_inputs),
    )

    def fake_prepare_scenario(job_dir, project_dir, inputs, request_meta, scenario):
        captured_calls.append((job_dir, project_dir, inputs, request_meta, scenario))
        staged = job_dir / "runs" / str(scenario) / "project"
        return staged, staged / request_meta["run_file"], {}

    monkeypatch.setattr(runtime_live_common, "prepare_scenario", fake_prepare_scenario)

    job_root = tmp_path / "job_stage"
    staged_project, staged_runfile, source_hashes, member_hashes = (
        runtime_live_common.stage_gui_run_project(
            job_root,
            proj_dir,
            "demo.run",
            expected_source_sha256=expected_member_hashes,
        )
    )
    assert staged_project == job_root / "runs" / "0" / "project"
    assert staged_runfile == staged_project / "demo.run"
    assert member_hashes == expected_member_hashes
    assert source_hashes == {
        proj_dir / name: digest for name, digest in expected_member_hashes.items()
    }
    assert len(captured_calls) == 1
    call_job, call_proj, call_inputs, call_meta, call_scenario = captured_calls[0]
    assert call_job == job_root
    assert call_proj == proj_dir
    assert call_inputs == fake_inputs
    assert call_meta["source_sha256"] == expected_member_hashes
    assert call_meta["pause_if_signal_stop_s"] == 9999.0
    assert call_scenario == 0

    runtime_live_common.stage_gui_run_project(
        job_root,
        proj_dir,
        "demo.run",
        expected_source_sha256=expected_member_hashes["demo.run"],
    )

    with pytest.raises(APIError) as exc_dict:
        runtime_live_common.stage_gui_run_project(
            job_root,
            proj_dir,
            "demo.run",
            expected_source_sha256={"demo.run": "0" * 64},
        )
    assert exc_dict.value.code == "SOURCE_HASH_MISMATCH"

    with pytest.raises(APIError) as exc_str:
        runtime_live_common.stage_gui_run_project(
            job_root,
            proj_dir,
            "demo.run",
            expected_source_sha256="f" * 64,
        )
    assert exc_str.value.code == "SOURCE_HASH_MISMATCH"
