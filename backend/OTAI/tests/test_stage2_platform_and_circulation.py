"""Stage 2 offline verification for REQ-09 (platform area/capacity/simple throat)
and REQ-11 (turnround, split, join, occupied-entry parity & circulation preflight).
"""

from copy import deepcopy
import hashlib
import json
from pathlib import Path
from types import SimpleNamespace

import pytest

from opentrack_ai.current_archive import (
    catalogs,
    course_factories as cf,
    native_connections as nc,
    writer,
)
from opentrack_ai.current_archive.circulation_preflight import (
    verify_circulation_state,
)
from opentrack_ai.current_archive.connection_tools import Bound
from opentrack_ai.current_archive.network_composition_plan import (
    configure_join_approaches,
)
from opentrack_ai.current_archive.network_operating_plan import CompositionEvent
from opentrack_ai.current_archive.reality_station_semantics import (
    validate_reality_station_plan,
)
from opentrack_ai.current_archive.route_edit_tools import (
    ProtectionChanges,
    edit_protection,
)
from opentrack_ai.semantic.templates import validate_templates

from test_route_protection_native_edit import fixture as route_protection_fixture


SKILL_ROOT = Path(__file__).resolve().parents[3]
ASSETS_REF = SKILL_ROOT / "assets" / "reference-platform"
ASSETS_AI = SKILL_ROOT / "assets" / "ai-templates"
DONORS = Path(r"D:\opentrack\OTAI\workspaces\winrelease1-acceptance-20261029\donors")


def _multi_track_example():
    return json.loads(
        (
            ASSETS_REF / "reality-station.multi-track-simple-throat.example.json"
        ).read_text(encoding="utf-8")
    )


def _issue_codes(report):
    return {row["code"] for row in report["issues"]}


# ---------------------------------------------------------------------------
# REQ-09: Platform area, standing capacity, island deduplication & simple throat
# ---------------------------------------------------------------------------


def test_multi_track_island_plus_side_simple_throat_deduplicates_island_area():
    plan = _multi_track_example()
    report = validate_reality_station_plan(plan)

    assert report["status"] == "valid_for_offline_planning"
    assert report["ready_for_offline_composition"] is True
    summary = report["platform_capacity_summary"]
    assert summary["physical_platform_count"] == 2
    assert summary["island_platform_count"] == 1
    assert summary["side_platform_count"] == 1
    assert summary["shared_island_deduplicated"] is True
    assert summary["native_binary_capacity_field_present"] is False
    # IslandA counted once (3000 gross / 2400 usable / 4800 pax) + SideFace3 (1200 / 960 / 1920)
    assert summary["total_gross_area_m2"] == pytest.approx(4200.0)
    assert summary["total_usable_area_m2"] == pytest.approx(3360.0)
    assert summary["total_standing_capacity_pax"] == 6720
    assertions = {row["assertion_id"]: row for row in report["assertions"]}
    assert assertions["platforms.area_and_capacity_semantics"]["status"] == "verified"
    assert assertions["throats.explicit_directed_connectivity"]["status"] == "verified"


def test_platform_area_and_capacity_derived_automatically_from_width_and_density():
    plan = _multi_track_example()
    for face in plan["platform_faces"]:
        face["gross_area_m2"] = None
        face["usable_area_m2"] = None
        face["standing_capacity_pax"] = None
    report = validate_reality_station_plan(plan)
    assert report["status"] == "valid_for_offline_planning"
    summary = report["platform_capacity_summary"]
    assert summary["total_gross_area_m2"] == pytest.approx(4200.0)
    assert summary["total_usable_area_m2"] == pytest.approx(3360.0)
    assert summary["total_standing_capacity_pax"] == 6720
    assert all(
        row["usable_area_source"] == "derived_usable_length_x_effective_width"
        for row in summary["platforms"]
    )


@pytest.mark.parametrize(
    ("mutator", "expected_code"),
    [
        (lambda p: p["platform_faces"][2].__setitem__("width_m", -3.0), "PLATFORM_WIDTH_INVALID"),
        (lambda p: p["platform_faces"][2].__setitem__("height_mm", 0), "PLATFORM_HEIGHT_INVALID"),
        (lambda p: p["platform_faces"][2].__setitem__("effective_width_m", 6.0), "PLATFORM_EFFECTIVE_WIDTH_EXCEEDS_WIDTH"),
        (lambda p: p["platform_faces"][2].__setitem__("usable_area_m2", 1500.0), "PLATFORM_USABLE_AREA_EXCEEDS_GROSS"),
        (lambda p: p["platform_faces"][2].__setitem__("standing_capacity_pax", 9999), "PLATFORM_STANDING_CAPACITY_EXCEEDS_DENSITY"),
        (lambda p: p["platform_faces"][1].__setitem__("width_m", 9.0), "ISLAND_WIDTH_MISMATCH"),
        (lambda p: p["platform_faces"][1].__setitem__("height_mm", 760), "ISLAND_HEIGHT_MISMATCH"),
        (lambda p: p["platform_faces"][2].__setitem__("platform_type", "island"), "PLATFORM_TYPE_ISLAND_ID_MISMATCH"),
        (lambda p: p["directed_links"][1].__setitem__("turnout_id", None), "TURNOUT_LINK_INCOMPLETE"),
        (lambda p: p["throats"][0]["turnout_end_ids"].append({"document": "Station", "end_id": 21}), "THROAT_TURNOUT_END_UNLINKED"),
        (lambda p: p["routes"][2].__setitem__("signal_id", "Exit3"), "ROUTE_SIGNAL_TRACK_MISMATCH"),
    ],
)
def test_platform_area_capacity_and_throat_rejections(mutator, expected_code):
    plan = _multi_track_example()
    mutator(plan)
    report = validate_reality_station_plan(plan)
    assert report["status"] == "invalid"
    assert expected_code in _issue_codes(report)
    assert report["ready_for_offline_composition"] is False


def test_add_platform_rectangle_reports_length_and_nominal_area_on_fresh_archive():
    from opentrack_ai.current_archive.multistation_timetable.api import generate_from_spec

    if not DONORS.is_dir():
        pytest.skip("Reference platform donors directory absent")
    req = json.loads(
        (ASSETS_REF / "reading-p9.request.example.json").read_text(encoding="utf-8")
    )
    files = {
        role: (DONORS / fname).read_bytes()
        for role, fname in (
            ("header_document", "header"),
            ("shapes", "shapes"),
            ("depot_template", "depot_template"),
            ("trains_template", "trains_template"),
            ("courses_template", "courses_template"),
            ("timetable_template", "timetable_template"),
        )
    }
    spec = deepcopy(req["spec"])
    spec["network"]["platform"]["drawing_side"] = "above"
    spec["network"]["platform"]["width_m"] = 9.5
    built_files, meta = generate_from_spec(files, spec)
    receipt = meta["topology"]["platform"]["graphics"]
    rect_bytes = built_files["OTDocuments/RDG.opentrack"]
    assert receipt["class"] == "OTRectModel"
    assert receipt["width_m"] == pytest.approx(9.5)
    assert receipt["length_m"] > 0
    assert receipt["nominal_area_m2"] == pytest.approx(
        round(receipt["length_m"] * 9.5, 6)
    )
    reloaded, _ = writer.load_next_compatible(rect_bytes)
    rects = [
        obj
        for obj in writer.objects(reloaded)
        if writer.kind(obj) == "OTRectModel"
        and obj.contents[0].value == receipt["model_id"]
    ]
    assert len(rects) == 1


# ---------------------------------------------------------------------------
# REQ-11: Operation chain templates, writer parity & circulation preflight
# ---------------------------------------------------------------------------


def test_operation_chain_turnround_split_join_example_and_negative_claims():
    example = json.loads(
        (
            ASSETS_AI / "examples" / "operation-chain.turnround-split-join.example.json"
        ).read_text(encoding="utf-8")
    )
    res = validate_templates({"operation-chain.example.json": example}, require_resolved=False)
    assert res["ok"] is True, res["issues"]
    assert res["counts"]["placeholders"] == 0

    # Reject offline claim of verified physical coupling while native_application_started is False
    bad_coupling = deepcopy(example)
    bad_coupling["join_split_plans"][0]["physical_coupling_status"] = "verified"
    res_bad = validate_templates({"bad.json": bad_coupling}, require_resolved=False)
    assert res_bad["ok"] is False
    assert "OFFLINE_PHYSICAL_COUPLING_CLAIM" in {row["code"] for row in res_bad["issues"]}

    # Reject negative turnround interval
    bad_tr = deepcopy(example)
    bad_tr["continuation"]["turnround"]["minimum_turnround_s"] = -10
    res_tr = validate_templates({"bad_tr.json": bad_tr}, require_resolved=False)
    assert res_tr["ok"] is False
    assert "OPERATION_TURNROUND_INTERVAL" in {row["code"] for row in res_tr["issues"]}

    # Reject disabled entrance signal on occupied entry
    bad_occ = deepcopy(example)
    bad_occ["occupied_entry"][0]["signal_allow_occupied_entry"] = False
    res_occ = validate_templates({"bad_occ.json": bad_occ}, require_resolved=False)
    assert res_occ["ok"] is False
    assert "OPERATION_OCCUPIED_ENTRY_SIGNAL_DISABLED" in {row["code"] for row in res_occ["issues"]}


def test_edit_route_protection_syncs_entrance_signal_occupied_entry_bit_on_reload():
    before, identity, _ = route_protection_fixture(6)
    enabled, receipt_on = edit_protection(
        before,
        identity,
        {
            "allow_occupied_entry": True,
            "occupied_entry_use_speed": True,
            "occupied_entry_use_time": True,
            "occupied_entry_speed_kmh": 20.0,
            "occupied_entry_wait_s": 12.0,
            "sync_entrance_signal_occupied_entry": True,
        },
    )
    assert receipt_on["entrance_signal_sync"]["after_allow_occupied_entry"] is True
    parsed_on, _ = writer.load_next_compatible(enabled)
    sig_id = receipt_on["entrance_signal_sync"]["signal_id"]
    sig_on = next(
        obj
        for obj in writer.objects(parsed_on)
        if writer.kind(obj) == "OTSignalModel" and obj.contents[0].value == sig_id
    )
    assert bool(sig_on.contents[9].values[2] & 1) is True

    disabled, receipt_off = edit_protection(
        enabled,
        identity,
        {
            "allow_occupied_entry": False,
            "sync_entrance_signal_occupied_entry": True,
        },
    )
    assert receipt_off["entrance_signal_sync"]["before_allow_occupied_entry"] is True
    assert receipt_off["entrance_signal_sync"]["after_allow_occupied_entry"] is False
    parsed_off, _ = writer.load_next_compatible(disabled)
    sig_off = next(
        obj
        for obj in writer.objects(parsed_off)
        if writer.kind(obj) == "OTSignalModel" and obj.contents[0].value == sig_id
    )
    assert bool(sig_off.contents[9].values[2] & 1) is False


def test_connection_bound_exposes_target_visit_index_and_composition_event_accepts_wait():
    cmd = Bound(
        action="turnround_to",
        course_id="C1",
        index=2,
        target_course_id="C2",
        target_visit_index=0,
    )
    native_cmd = nc.Command(**cmd.model_dump())
    assert native_cmd.target_visit_index == 0

    ev = CompositionEvent(
        kind="join",
        main_course="MAIN",
        other_course="DONOR",
        station_sign="HUB",
        occupied_entry_speed_kmh=20.0,
        occupied_entry_wait_s=15.0,
    )
    assert ev.occupied_entry_wait_s == 15.0
    # Model schema for ProtectionChanges exposes sync_entrance_signal_occupied_entry
    assert "sync_entrance_signal_occupied_entry" in ProtectionChanges.model_fields


def test_circulation_preflight_detects_missing_signal_bit_and_passes_when_synced():
    before, identity, _ = route_protection_fixture(6)
    if not DONORS.is_dir():
        pytest.skip("Reference platform donors directory absent")
    # Route with allow_occupied_entry=True WITHOUT syncing entrance signal bit 0x01
    unsynced_doc, _ = edit_protection(
        before,
        identity,
        {
            "allow_occupied_entry": True,
            "occupied_entry_use_speed": True,
            "occupied_entry_speed_kmh": 25.0,
        },
    )
    synced_doc, _ = edit_protection(
        before,
        identity,
        {
            "allow_occupied_entry": True,
            "occupied_entry_use_speed": True,
            "occupied_entry_use_time": True,
            "occupied_entry_speed_kmh": 25.0,
            "occupied_entry_wait_s": 10.0,
            "sync_entrance_signal_occupied_entry": True,
        },
    )
    req = json.loads(
        (ASSETS_REF / "reading-p9.request.example.json").read_text(encoding="utf-8")
    )
    from opentrack_ai.current_archive.multistation_timetable.api import generate_from_spec

    files = {
        role: (DONORS / fname).read_bytes()
        for role, fname in (
            ("header_document", "header"),
            ("shapes", "shapes"),
            ("depot_template", "depot_template"),
            ("trains_template", "trains_template"),
            ("courses_template", "courses_template"),
            ("timetable_template", "timetable_template"),
        )
    }
    spec = deepcopy(req["spec"])
    built_files, _ = generate_from_spec(files, spec)
    roles = {
        "timetable": "OTData/chain.timetable",
        "courses": "OTData/chain.courses",
        "stations": "OTData/chain.stations",
    }

    unsynced_root, _ = writer.load_next_compatible(unsynced_doc)
    bad_project = SimpleNamespace(roots={"Doc": unsynced_root})
    bad_report = verify_circulation_state(
        {"roles": roles, "files": built_files},
        bad_project,
        expected_occupied_routes=[identity["name"]],
    )
    assert bad_report["ok"] is False
    assert bad_report["evidence_level"] == "fresh_archive_reload"
    assert bad_report["native_simulation_verified"] is False
    assert "OCCUPIED_ENTRY_SIGNAL_BIT_MISSING" in _issue_codes(bad_report)

    synced_root, _ = writer.load_next_compatible(synced_doc)
    ok_project = SimpleNamespace(roots={"Doc": synced_root})
    ok_report = verify_circulation_state(
        {"roles": roles, "files": built_files},
        ok_project,
        expected_occupied_routes=[identity["name"]],
    )
    assert ok_report["ok"] is True, ok_report["issues"]
    assert ok_report["occupied_entry_route_count"] == 1
    assert ok_report["occupied_entry_routes"][0]["occupied_entry_use_time"] is True
    assert ok_report["occupied_entry_routes"][0]["occupied_entry_wait_s"] == pytest.approx(10.0)
    assert ok_report["occupied_entry_routes"][0]["entrance_signal_allow_occupied_entry"] is True
    assert ok_report["physical_coupling_observed"] == "not_run"
