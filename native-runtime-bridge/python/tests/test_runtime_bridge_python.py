"""Offline pytest suite for opentrack_runtime_bridge (zero OpenTrack.exe launch)."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
from datetime import datetime, timedelta, timezone
from io import StringIO
import json
from pathlib import Path
import sys
import threading
from typing import Any
import uuid

import pytest

PYTHON_ROOT = Path(__file__).resolve().parents[1]
BACKEND_ROOT = Path(__file__).resolve().parents[3] / "backend" / "OTAI"
if str(PYTHON_ROOT) not in sys.path:
    sys.path.insert(0, str(PYTHON_ROOT))
if str(BACKEND_ROOT) not in sys.path:
    sys.path.insert(0, str(BACKEND_ROOT))

from opentrack_ai import license_authorization  # noqa: E402
from opentrack_ai.current_archive import writer  # noqa: E402
from opentrack_runtime_bridge import (  # noqa: E402
    ALLOWLISTED_OPS,
    BridgeError,
    RuntimeBridgeClient,
    RuntimeBridgeSession,
    Win32NamedPipeTransport,
    build_diamond_crossing,
    build_double_slip_switch,
    build_ladder_track,
    build_scissors_crossover,
    build_single_slip_switch,
    cold_read_opentrack_archive,
    verify_saved_archive_against_snapshot,
    verify_snapshot_invariants,
)
from opentrack_runtime_bridge import client as bridge_client  # noqa: E402

EXPECTED_ALLOWLIST = frozenset(
    {
        "health",
        "open_document",
        "close_document",
        "save_as",
        "snapshot_graph",
        "create_double_vertex",
        "create_edge",
        "set_edge_attrs",
        "set_end_attrs",
        "merge_elements",
        "reset_elements",
        "release_group_detectors",
        "set_exclusion_link",
        "delete_graphic",
        "search_and_fetch_routes",
        "read_simulation_elements",
        "step_simulation",
        "signal_stop_breakpoint",
        "manual_edge_state",
        "manual_signal_state",
        "manual_turnout_position",
        "manual_course_control",
        "simulation_output_settings",
        "calculate_train_braking",
        "import_infraatlas_routes",
        "adjust_actual_timetable",
        "simulation_time_ratio",
        "adopt_open_worksheet",
        "checkpoint_open_worksheet",
        "locate_worksheet_graphics",
        "drive_sim_course",
        "switch_defaults_from_actual",
        "search_course_itineraries",
        "configure_signal_display",
        "native_timetable_display",
        "formation_curves",
        "worksheet_diagnostic_markers",
        "native_occupation_table",
        "native_messages",
        "worksheet_canvas_metrics",
        "worksheet_property_labels",
        "worksheet_document_action",
        "worksheet_selection",
        "native_power_plot",
        "native_worksheet_plot_snapshot",
        "save_all_documents",
        "export_all_databases",
        "worksheet_transform",
        "worksheet_connect_selected_vertices",
        "course_route_dispatch",
        "depot_diagram_export",
        "close_live_document",
        "create_native_balise",
        "native_document_sets",
        "native_document_print",
        "native_corridor_display",
        "native_course_corridor",
        "native_course_update",
        "native_route_retirement",
        "native_itinerary_retirement",
        "native_delay_distribution_export",
        "native_timetable_marker",
        "worksheet_display",
        "worksheet_region_selection",
        "native_window_layout",
        "native_plot_delay_station_filter",
        "native_plot_legend_group",
        "native_timetable_sync",
        "native_timetable_add",
        "native_path_retirement",
        "native_timetable_function",
        "native_timetable_function_connections",
        "native_ott_delay_panel",
        "native_protim_filter",
        "native_protim_roundtrip",
        "native_private_font_pasteboard",
        "native_private_worksheet_pasteboard",
        "native_gmodel_database",
        "native_legacy_infrastructure_picker_cancel",
        "native_transrapid_stock_export",
        "native_transrapid_stock_import",
        "native_banverket_stock_import",
        "native_etc_stock_import",
        "native_mvp_stock_import",
        "native_simon_stock_import",
        "native_worksheet_font_range",
        "capture_focused_worksheet",
        "native_ott_delay_groups",
        "native_document_batch",
        "native_recent_documents_reopen_fixture",
        "merge_native_rws_route",
        "native_movement_table",
        "export_native_worksheet_selection",
        "worksheet_layer_order",
        "native_treno_courses",
        "live_worksheet_session",
        "native_otml_export",
        "native_netvisio_export",
        "native_treno_course_import",
        "native_trafit_courses_export",
        "native_trafit_network_export",
        "native_treno_network_export",
        "native_treno_bundle_export",
        "native_treno_network_import",
        "native_trafit_network_import",
        "native_aeplan_mode",
        "native_aeplan_stock_import",
        "native_aeplan_stock_save",
        "native_aeplan_stock_export",
        "native_partner_mode_status",
        "native_puls_panels",
        "native_delete_with_shift",
        "native_live_document_edit",
        "open_gmodel_document",
        "native_itinerary_documents",
        "native_conflict_categories",
        "native_rtse_otd_export",
        "native_opn_attachment_export",
        "native_worksheet_clipboard",
        "native_preferences_session",
    }
)


class StatefulMockBridge:
    """In-memory mock of the x86 allowlisted runtime bridge enforcing OpenTrack invariants."""

    def __init__(self, nonce: str = "0123456789abcdef0123456789abcdef"):
        self.nonce = nonce
        self.world_epoch = 1
        self.next_doc_handle = 1
        self.docs: dict[int, dict[str, Any]] = {}
        self.injected_errors: dict[str, tuple[str, str]] = {}
        self.closed = False

    def _err(self, req_id: Any, code: str, message: str) -> dict[str, Any]:
        return {"id": req_id, "ok": False, "error": {"code": code, "message": message}}

    def _ok(self, req_id: Any, result: dict[str, Any]) -> dict[str, Any]:
        return {"id": req_id, "ok": True, "result": result}

    def _alloc_id(self, doc: dict[str, Any]) -> int:
        ident = doc["next_id"]
        doc["next_id"] += 1
        return ident

    def _get_doc(self, params: dict[str, Any]) -> dict[str, Any] | None:
        handle = params.get("doc_handle")
        if not isinstance(handle, int):
            return None
        return self.docs.get(handle)

    def _sync_switch_flags(self, doc: dict[str, Any]) -> None:
        for end in doc["ends"].values():
            rel = doc["ends"].get(end["related_id"])
            end["is_switch"] = bool(rel and rel["first_edge_id"] and rel["second_edge_id"])

    def _attach_edge_to_end(self, doc: dict[str, Any], end: dict[str, Any], edge_id: int) -> bool:
        if end["first_edge_id"] == 0:
            end["first_edge_id"] = edge_id
        elif end["second_edge_id"] == 0:
            end["second_edge_id"] = edge_id
        else:
            return False
        self._sync_switch_flags(doc)
        return True

    def _detach_edge_from_end(self, doc: dict[str, Any], end: dict[str, Any], edge_id: int) -> None:
        if end["first_edge_id"] == edge_id:
            end["first_edge_id"] = end["second_edge_id"]
            end["second_edge_id"] = 0
        elif end["second_edge_id"] == edge_id:
            end["second_edge_id"] = 0
        self._sync_switch_flags(doc)

    def _sync_element_members(self, doc: dict[str, Any]) -> None:
        for elem in doc["elements"].values():
            elem["end_ids"] = []
        for end in doc["ends"].values():
            elem_id = end["element_id"]
            if elem_id in doc["elements"]:
                doc["elements"][elem_id]["end_ids"].append(end["id"])

    def send_request(self, payload: dict[str, Any]) -> dict[str, Any]:
        req_id = payload.get("id")
        if payload.get("nonce") != self.nonce:
            return self._err(req_id, "UNAUTHORIZED", "missing or invalid session nonce")
        op_name = payload.get("op")
        if op_name not in EXPECTED_ALLOWLIST:
            return self._err(req_id, "OP_NOT_ALLOWED", f"operation {op_name!r} is not allowlisted")
        if op_name in self.injected_errors:
            code, msg = self.injected_errors.pop(op_name)
            return self._err(req_id, code, msg)

        params = payload.get("params") or {}
        if op_name == "health":
            return self._ok(
                req_id,
                {
                    "status": "ready",
                    "allowlisted_ops": len(EXPECTED_ALLOWLIST),
                    "world_epoch": self.world_epoch,
                    "open_documents": len(self.docs),
                    "gui_acceptance": False,
                },
            )

        if op_name == "open_document":
            file_path = str(params.get("file_path", ""))
            if not file_path:
                return self._err(req_id, "INVALID_PARAMS", "file_path required")
            handle = self.next_doc_handle
            self.next_doc_handle += 1
            self.world_epoch += 1
            self.docs[handle] = {
                "doc_handle": handle,
                "file_path": file_path,
                "next_id": 100,
                "ends": {},
                "edges": {},
                "elements": {},
                "routes": [],
            }
            return self._ok(req_id, {"doc_handle": handle, "file_path": file_path, "world_epoch": self.world_epoch})

        doc = self._get_doc(params)
        if doc is None:
            return self._err(req_id, "DOC_NOT_FOUND", "invalid or closed doc_handle")

        if op_name == "close_document":
            del self.docs[doc["doc_handle"]]
            self.world_epoch += 1
            return self._ok(req_id, {"closed": True, "world_epoch": self.world_epoch})

        if op_name == "save_as":
            target = Path(str(params.get("target_path", "")))
            if not str(target) or target.exists() or not target.parent.is_dir():
                return self._err(req_id, "PATH_POLICY_REJECTED", "target_path must be a fresh file in an existing dir")
            if str(target).lower() == doc["file_path"].lower():
                return self._err(req_id, "PATH_POLICY_REJECTED", "cannot overwrite open source document")
            target.write_bytes(b"mock-saved-opentrack")
            return self._ok(req_id, {"saved": True, "target_path": str(target)})

        if op_name == "snapshot_graph":
            self._sync_element_members(doc)
            return self._ok(
                req_id,
                {
                    "doc_handle": doc["doc_handle"],
                    "file_path": doc["file_path"],
                    "world_epoch": self.world_epoch,
                    "ends": [dict(item) for item in doc["ends"].values()],
                    "edges": [dict(item) for item in doc["edges"].values()],
                    "elements": [
                        {"id": el["id"], "end_ids": list(el["end_ids"])} for el in doc["elements"].values()
                    ],
                },
            )

        if op_name == "create_double_vertex":
            coord_x = float(params["x"])
            coord_y = float(params["y"])
            orient = str(params.get("orientation", "horizontal"))
            station_type = int(params.get("station_end_type", 1))
            vertex_name = str(params.get("vertex_name", ""))
            end1_id = self._alloc_id(doc)
            end2_id = self._alloc_id(doc)
            elem1_id = self._alloc_id(doc)
            elem2_id = self._alloc_id(doc)
            align1 = (0, 1) if orient == "vertical" else (1, 0)
            align2 = (0, 2) if orient == "vertical" else (2, 0)
            doc["elements"][elem1_id] = {"id": elem1_id, "end_ids": [end1_id]}
            doc["elements"][elem2_id] = {"id": elem2_id, "end_ids": [end2_id]}
            doc["ends"][end1_id] = {
                "id": end1_id,
                "related_id": end2_id,
                "x": coord_x,
                "y": coord_y,
                "align_x": align1[0],
                "align_y": align1[1],
                "station_end_type": station_type,
                "vertex_name": vertex_name,
                "first_edge_id": 0,
                "second_edge_id": 0,
                "element_id": elem1_id,
                "is_switch": False,
                "switch_time_s": 0.0,
                "switch_default_position": 1,
                "has_insulated_joint": False,
                "has_axle_counter": False,
                "route_count": 0,
            }
            doc["ends"][end2_id] = {
                "id": end2_id,
                "related_id": end1_id,
                "x": coord_x,
                "y": coord_y,
                "align_x": align2[0],
                "align_y": align2[1],
                "station_end_type": station_type,
                "vertex_name": vertex_name,
                "first_edge_id": 0,
                "second_edge_id": 0,
                "element_id": elem2_id,
                "is_switch": False,
                "switch_time_s": 0.0,
                "switch_default_position": 1,
                "has_insulated_joint": False,
                "has_axle_counter": False,
                "route_count": 0,
            }
            return self._ok(
                req_id,
                {
                    "end1_id": end1_id,
                    "end2_id": end2_id,
                    "element1_id": elem1_id,
                    "element2_id": elem2_id,
                },
            )

        if op_name == "create_edge":
            end1_id = int(params["end1_id"])
            end2_id = int(params["end2_id"])
            if end1_id not in doc["ends"] or end2_id not in doc["ends"]:
                return self._err(req_id, "END_NOT_FOUND", "endpoint not found")
            end1 = doc["ends"][end1_id]
            end2 = doc["ends"][end2_id]
            if end1_id == end2_id or end1["related_id"] == end2_id:
                return self._err(req_id, "TOPOLOGY_VIOLATION", "cannot connect self or related pair")
            if (end1["first_edge_id"] and end1["second_edge_id"]) or (
                end2["first_edge_id"] and end2["second_edge_id"]
            ):
                return self._err(req_id, "DEGREE_LIMIT_EXCEEDED", "OTEndModel supports at most 2 incident edges")
            edge_id = self._alloc_id(doc)
            elem_id = self._alloc_id(doc)
            doc["elements"][elem_id] = {"id": elem_id, "end_ids": []}
            speeds = params.get("speeds") or []
            speed12 = int(speeds[0]["speed12"]) if speeds else 0
            speed21 = int(speeds[0]["speed21"]) if speeds else 0
            doc["edges"][edge_id] = {
                "id": edge_id,
                "end1_id": end1_id,
                "end2_id": end2_id,
                "element_id": end1["element_id"],
                "length": int(params.get("length", 100)),
                "gradient": float(params.get("gradient", 0.0)),
                "radius": float(params.get("radius", 0.0)),
                "track_name": str(params.get("track_name", "")),
                "line_name": str(params.get("line_name", "")),
                "equal_speed": bool(params.get("equal_speed", True)),
                "xlink_to_id": 0,
                "xlink_from_id": 0,
                "speed_key_count": len(speeds),
                "speed12_0": speed12,
                "speed21_0": speed21,
            }
            self._attach_edge_to_end(doc, end1, edge_id)
            self._attach_edge_to_end(doc, end2, edge_id)
            if end1["element_id"] != end2["element_id"]:
                target_element_id = end1["element_id"]
                absorbed_element_id = end2["element_id"]
                for other_end in doc["ends"].values():
                    if other_end["element_id"] == absorbed_element_id:
                        other_end["element_id"] = target_element_id
                doc["elements"].pop(absorbed_element_id, None)
            doc["elements"].pop(elem_id, None)
            self._sync_element_members(doc)
            return self._ok(req_id, {"edge_id": edge_id, "element_id": elem_id})

        if op_name == "set_edge_attrs":
            edge_id = int(params["edge_id"])
            edge = doc["edges"].get(edge_id)
            if edge is None:
                return self._err(req_id, "EDGE_NOT_FOUND", "edge not found")
            for src_key, dst_key, cast_fn in (
                ("length", "length", int),
                ("gradient", "gradient", float),
                ("radius", "radius", float),
                ("track_name", "track_name", str),
                ("line_name", "line_name", str),
                ("equal_speed", "equal_speed", bool),
            ):
                if src_key in params:
                    edge[dst_key] = cast_fn(params[src_key])
            if "speeds" in params and params["speeds"]:
                edge["speed_key_count"] = len(params["speeds"])
                edge["speed12_0"] = int(params["speeds"][0]["speed12"])
                edge["speed21_0"] = int(params["speeds"][0]["speed21"])
            return self._ok(req_id, {"edge_id": edge_id, "updated": True})

        if op_name == "set_end_attrs":
            end_id = int(params["end_id"])
            end = doc["ends"].get(end_id)
            if end is None:
                return self._err(req_id, "END_NOT_FOUND", "end not found")
            for src_key, dst_key, cast_fn in (
                ("vertex_name", "vertex_name", str),
                ("station_end_type", "station_end_type", int),
                ("switch_default_position", "switch_default_position", int),
                ("has_insulated_joint", "has_insulated_joint", bool),
                ("has_axle_counter", "has_axle_counter", bool),
            ):
                if src_key in params:
                    end[dst_key] = cast_fn(params[src_key])
            if "switch_time_s" in params:
                end["switch_time_s"] = float(params["switch_time_s"]) if end["is_switch"] else 0.0
            return self._ok(req_id, {"end_id": end_id, "updated": True})

        if op_name == "merge_elements":
            edge_ids = [int(item) for item in params.get("edge_ids", [])]
            if len(edge_ids) < 2:
                return self._err(req_id, "INVALID_PARAMS", "at least two edge_ids required")
            if any(eid not in doc["edges"] for eid in edge_ids):
                return self._err(req_id, "EDGE_NOT_FOUND", "edge not found")
            target_elem_id = doc["edges"][edge_ids[0]]["element_id"]
            absorbed_elems: set[int] = set()
            for eid in edge_ids:
                edge = doc["edges"][eid]
                target_elem_id = doc["ends"][doc["edges"][edge_ids[0]]["end1_id"]]["element_id"]
                old_elem = doc["ends"][edge["end1_id"]]["element_id"]
                if old_elem != target_elem_id:
                    absorbed_elems.add(old_elem)
                for end in doc["ends"].values():
                    if end["element_id"] == old_elem:
                        end["element_id"] = target_elem_id
            for edge in doc["edges"].values():
                edge["element_id"] = doc["ends"][edge["end1_id"]]["element_id"]
            for old_id in absorbed_elems:
                in_use = any(ed["element_id"] == old_id for ed in doc["edges"].values()) or any(
                    en["element_id"] == old_id for en in doc["ends"].values()
                )
                if not in_use:
                    doc["elements"].pop(old_id, None)
            self._sync_element_members(doc)
            return self._ok(req_id, {"merged_element_id": target_elem_id, "edge_count": len(edge_ids)})

        if op_name == "reset_elements":
            self._sync_element_members(doc)
            edge_ids = [int(item) for item in params.get("edge_ids", [])]
            elem_ids = {int(item) for item in params.get("element_ids", [])}
            for edge_id in edge_ids:
                if edge_id not in doc["edges"]:
                    return self._err(req_id, "NOT_FOUND", "edge_id not found in document")
            if any(element_id not in doc["elements"] for element_id in elem_ids):
                return self._err(req_id, "NOT_FOUND", "element_id not found in document")
            selected = set(elem_ids)
            orphan_ids: list[int] = []
            for edge_id in edge_ids:
                element_id = doc["edges"][edge_id]["element_id"]
                if element_id:
                    selected.add(element_id)
                elif edge_id not in orphan_ids:
                    orphan_ids.append(edge_id)
            if not selected and not orphan_ids:
                return self._err(req_id, "INVALID_PARAMS", "provide non-empty element_ids or edge_ids")
            before = [
                {"element_id": item["id"], "end_ids": list(item["end_ids"])}
                for item in doc["elements"].values()
            ]
            selected_before = [dict(item) for item in before if item["element_id"] in selected]
            retired = sorted(selected)
            target_ends = [end_id for element_id in retired for end_id in doc["elements"][element_id]["end_ids"]]
            for element_id in retired:
                del doc["elements"][element_id]
            for end in doc["ends"].values():
                if end["element_id"] in selected:
                    end["element_id"] = 0
            for edge in doc["edges"].values():
                if edge["element_id"] in selected:
                    edge["element_id"] = 0
            new_elements: dict[int, list[int]] = {}
            for end_id in target_ends:
                element_id = self._alloc_id(doc)
                doc["elements"][element_id] = {"id": element_id, "end_ids": []}
                new_elements[end_id] = element_id
            for edge_id in orphan_ids:
                edge = doc["edges"][edge_id]
                element_id = self._alloc_id(doc)
                doc["elements"][element_id] = {"id": element_id, "end_ids": []}
                new_elements[edge["end1_id"]] = element_id
                new_elements[edge["end2_id"]] = element_id
            for edge in doc["edges"].values():
                end_ids = (edge["end1_id"], edge["end2_id"])
                if all(end_id in new_elements for end_id in end_ids):
                    owner = new_elements[end_ids[0]]
                    absorbed = new_elements[end_ids[1]]
                    if owner != absorbed:
                        for end_id, element_id in new_elements.items():
                            if element_id == absorbed:
                                new_elements[end_id] = owner
                        del doc["elements"][absorbed]
                for end_id in end_ids:
                    if end_id in new_elements:
                        doc["ends"][end_id]["element_id"] = new_elements[end_id]
            for edge in doc["edges"].values():
                first_id, second_id = edge["end1_id"], edge["end2_id"]
                first = doc["ends"][first_id]
                second = doc["ends"][second_id]
                if (first["element_id"] and second["element_id"]
                        and first["element_id"] != second["element_id"]):
                    target_element_id = first["element_id"]
                    absorbed_element_id = second["element_id"]
                    for other_end in doc["ends"].values():
                        if other_end["element_id"] == absorbed_element_id:
                            other_end["element_id"] = target_element_id
                    doc["elements"].pop(absorbed_element_id, None)
            for edge in doc["edges"].values():
                end_ids = (edge["end1_id"], edge["end2_id"])
                if edge["id"] in orphan_ids or any(end_id in new_elements for end_id in end_ids):
                    edge["element_id"] = doc["ends"][edge["end1_id"]]["element_id"]
            self._sync_element_members(doc)
            return self._ok(req_id, {
                "reset_count": len(selected), "orphan_count": len(orphan_ids),
                "retired_element_ids": retired, "ungrouped_edge_ids": orphan_ids,
                "safety_elements_before": before, "selected_safety_elements_before": selected_before,
                "safety_elements_after": [
                    {"element_id": item["id"], "end_ids": list(item["end_ids"])}
                    for item in doc["elements"].values()
                ],
            })

        if op_name == "release_group_detectors":
            return self._ok(req_id, {
                "action": params["action"], "native_selector": "stock-selector",
                "selected_graphic_count": len(params["expected_selected_graphic_ids"]),
            })

        if op_name == "set_exclusion_link":
            src_id = int(params["source_edge_id"])
            tgt_raw = params.get("target_edge_id")
            clear_incoming = bool(params.get("clear_incoming", False))
            src = doc["edges"].get(src_id)
            if src is None:
                return self._err(req_id, "EDGE_NOT_FOUND", "source edge not found")
            if src["xlink_to_id"] and src["xlink_to_id"] in doc["edges"]:
                doc["edges"][src["xlink_to_id"]]["xlink_from_id"] = 0
                src["xlink_to_id"] = 0
            if clear_incoming and src["xlink_from_id"] and src["xlink_from_id"] in doc["edges"]:
                doc["edges"][src["xlink_from_id"]]["xlink_to_id"] = 0
                src["xlink_from_id"] = 0
            if tgt_raw is not None:
                tgt_id = int(tgt_raw)
                tgt = doc["edges"].get(tgt_id)
                if tgt is None:
                    return self._err(req_id, "EDGE_NOT_FOUND", "target edge not found")
                if tgt_id == src_id:
                    return self._err(req_id, "XLINK_CYCLE", "self-exclusion link forbidden")
                if tgt["xlink_to_id"] == src_id:
                    return self._err(req_id, "XLINK_CYCLE", "reverse 2-cycle exclusion link forbidden")
                if tgt["xlink_from_id"] and tgt["xlink_from_id"] in doc["edges"]:
                    doc["edges"][tgt["xlink_from_id"]]["xlink_to_id"] = 0
                src["xlink_to_id"] = tgt_id
                tgt["xlink_from_id"] = src_id
            return self._ok(
                req_id,
                {
                    "source_edge_id": src_id,
                    "xlink_to_id": src["xlink_to_id"],
                    "xlink_from_id": src["xlink_from_id"],
                },
            )

        if op_name == "delete_graphic":
            raw_ids: list[int] = []
            if "graphic_id" in params:
                raw_ids.append(int(params["graphic_id"]))
            if "graphic_ids" in params:
                raw_ids.extend(int(item) for item in params["graphic_ids"])
            deleted = 0
            for gid in raw_ids:
                if gid in doc["edges"]:
                    edge = doc["edges"].pop(gid)
                    if edge["end1_id"] in doc["ends"]:
                        self._detach_edge_from_end(doc, doc["ends"][edge["end1_id"]], gid)
                    if edge["end2_id"] in doc["ends"]:
                        self._detach_edge_from_end(doc, doc["ends"][edge["end2_id"]], gid)
                    if edge["xlink_to_id"] in doc["edges"]:
                        doc["edges"][edge["xlink_to_id"]]["xlink_from_id"] = 0
                    if edge["xlink_from_id"] in doc["edges"]:
                        doc["edges"][edge["xlink_from_id"]]["xlink_to_id"] = 0
                    deleted += 1
                elif gid in doc["ends"]:
                    end = doc["ends"].pop(gid)
                    rel_id = end["related_id"]
                    if rel_id in doc["ends"]:
                        doc["ends"][rel_id]["related_id"] = 0
                    deleted += 1
                elif gid in doc["elements"]:
                    del doc["elements"][gid]
                    deleted += 1
            return self._ok(req_id, {"deleted_count": deleted})

        if op_name == "search_and_fetch_routes":
            filter_ends = set(int(item) for item in params.get("end_ids", [])) if "end_ids" in params else None
            routes: list[dict[str, Any]] = []
            for end in doc["ends"].values():
                if filter_ends is not None and end["id"] not in filter_ends:
                    continue
                incident = [eid for eid in (end["first_edge_id"], end["second_edge_id"]) if eid]
                end["route_count"] = len(incident)
                for eid in incident:
                    edge = doc["edges"][eid]
                    other_end = edge["end2_id"] if edge["end1_id"] == end["id"] else edge["end1_id"]
                    routes.append(
                        {
                            "start_end_id": end["id"],
                            "end_ids": [end["id"], other_end],
                            "edge_ids": [eid],
                            "length": edge["length"],
                        }
                    )
            doc["routes"] = routes
            return self._ok(req_id, {"route_count": len(routes), "routes": routes})

        return self._err(req_id, "OP_NOT_ALLOWED", "unexpected op")

    def close(self) -> None:
        self.closed = True


def _make_client(nonce: str = "0123456789abcdef0123456789abcdef") -> tuple[StatefulMockBridge, RuntimeBridgeClient]:
    server = StatefulMockBridge(nonce=nonce)
    client = RuntimeBridgeClient(server, nonce)
    return server, client


def test_allowlist_and_error_propagation(tmp_path: Path) -> None:
    assert ALLOWLISTED_OPS == EXPECTED_ALLOWLIST

    server, client = _make_client()
    assert client.health()["allowlisted_ops"] == len(EXPECTED_ALLOWLIST)

    with pytest.raises(BridgeError) as bad_op:
        client.call("arbitrary_objc_selector", {})
    assert bad_op.value.code == "OP_NOT_ALLOWED"

    wrong_nonce_client = RuntimeBridgeClient(server, "ffffffffffffffffffffffffffffffff")
    with pytest.raises(BridgeError) as unauth:
        wrong_nonce_client.health()
    assert unauth.value.code == "UNAUTHORIZED"

    server.injected_errors["snapshot_graph"] = ("MODAL_ALERT_BLOCKED", "NSRunAlertPanel blocked")
    doc = client.open_document(tmp_path / "source.opentrack")
    with pytest.raises(BridgeError) as alert_err:
        client.snapshot_graph(doc["doc_handle"])
    assert alert_err.value.code == "MODAL_ALERT_BLOCKED"

    server.injected_errors["search_and_fetch_routes"] = ("OBJC_EXCEPTION", "OpenStep exception code=1")
    with pytest.raises(BridgeError) as objc_err:
        client.search_and_fetch_routes(doc["doc_handle"])
    assert objc_err.value.code == "OBJC_EXCEPTION"


def test_native_worksheet_plot_snapshot_sends_exact_binding_and_pagination(tmp_path: Path, monkeypatch) -> None:
    server, client = _make_client()
    document = tmp_path / "source.opentrack"
    sha = "1" * 64
    requests = []
    point_bits = [[0x4711BCCD, 0x426A6666]]

    def reply(request):
        requests.append(request)
        return server._ok(request["id"], {"points_f32_bits": point_bits})

    monkeypatch.setattr(server, "send_request", reply)
    result = client.native_worksheet_plot_snapshot(document, sha, 62, 1, "DIA-A overwrite", "DIA-A",
                                                    offset=1024, limit=1)
    assert result["points_f32_bits"] == point_bits
    params = {
        "document": str(document), "source_sha256": sha, "plot_id": 62, "series_index": 1,
        "series_name": "DIA-A overwrite", "course_id": "DIA-A",
    }
    assert requests[0]["op"] == "native_worksheet_plot_snapshot"
    assert requests[0]["params"] == {**params, "offset": 1024, "limit": 1}
    client.native_worksheet_plot_snapshot(document, sha, 62, 1, "DIA-A overwrite", "DIA-A")
    assert requests[1]["params"] == params


def test_infraatlas_import_keeps_worksheet_indices_distinct_from_end_ids(monkeypatch) -> None:
    server, client = _make_client()
    requests = []

    def reply(request):
        requests.append(request)
        return server._ok(request["id"], {})

    monkeypatch.setattr(server, "send_request", reply)
    local = {"start_end_id": 4, "last_end_id": 8, "route_name": "Local 1"}
    remote = {"start_end_id": 8, "last_end_id": 8, "route_name": "Cross 1",
              "source_connector_id": 17, "receiving_connector_id": 0,
              "end_keys": [[0, 8], [0, 12], [0, 16], [1, 4], [1, 8]]}
    client.import_infraatlas_routes(7, "1" * 64, [local], 24, ["GL"])
    client.import_infraatlas_routes(7, "1" * 64, [local, remote], 24, ["GL"], cross_documents=[11, 5])
    common = {"doc_handle": 7, "source_sha256": "1" * 64, "mapping_signal_id": 24, "aspect_codes": ["GL"]}
    assert requests[0]["op"] == requests[1]["op"] == "import_infraatlas_routes"
    assert requests[0]["params"] == {**common, "routes": [local]}
    assert requests[1]["params"] == {**common, "routes": [local, remote], "cross_documents": [11, 5]}


def test_trafit_network_export_keeps_ordered_binding_and_local_request(tmp_path: Path, monkeypatch) -> None:
    server, client = _make_client()
    requests = []

    def reply(request):
        requests.append(request)
        return server._ok(request["id"], {})

    monkeypatch.setattr(server, "send_request", reply)
    documents = [{"doc_handle": 7, "source_sha256": "1" * 64}, {"doc_handle": 2, "source_sha256": "2" * 64}]
    target = tmp_path / "Network.xml"
    client.native_trafit_network_export("start", documents=documents, target_path=target, panel_decision="cancel")
    client.native_trafit_network_export("start", doc_handle=7, source_sha256="1" * 64, target_path=target)
    client.native_trafit_network_export("status", job_id=19)
    with pytest.raises(ValueError):
        client.native_trafit_network_export("start", documents=documents, doc_handle=7, target_path=target)
    assert [row["op"] for row in requests] == ["native_trafit_network_export"] * 3
    assert requests[0]["params"] == {"action": "start", "documents": documents, "target_path": str(target),
                                      "panel_decision": "cancel"}
    assert requests[1]["params"] == {"action": "start", "doc_handle": 7, "source_sha256": "1" * 64,
                                      "target_path": str(target)}
    assert requests[2]["params"] == {"action": "status", "job_id": 19}


def test_treno_network_import_preserves_ordered_conflict_events(tmp_path: Path, monkeypatch) -> None:
    server, client = _make_client()
    requests = []

    def reply(request):
        requests.append(request)
        return server._ok(request["id"], {})

    monkeypatch.setattr(server, "send_request", reply)
    archive_paths = {
        "xml_path": tmp_path / "Network.xml",
        "source_worksheet_path": tmp_path / "Source" / "Diamond.opentrack",
        "source_dest_path": tmp_path / "Source" / "Routes.dest",
        "candidate_dest_path": tmp_path / "Candidate" / "Routes.dest",
    }
    hashes = {"xml_sha256": "1" * 64, "source_worksheet_sha256": "2" * 64, "source_dest_sha256": "3" * 64}
    conflicts = {"policy": "replace_all", "names": ["First", "Other", "First"]}
    client.native_treno_network_import(7, **archive_paths, **hashes)
    client.native_treno_network_import(7, itinerary_conflicts=conflicts, **archive_paths, **hashes)
    expected = {"doc_handle": 7, **hashes, **{key: str(path) for key, path in archive_paths.items()}}
    assert [row["op"] for row in requests] == ["native_treno_network_import"] * 2
    assert requests[0]["params"] == expected
    assert requests[1]["params"] == {**expected, "itinerary_conflicts": conflicts}


def test_lifecycle_guards_degree_limit_and_fresh_save_as(tmp_path: Path) -> None:
    server, client = _make_client()
    src_file = tmp_path / "source.opentrack"
    src_file.write_bytes(b"existing-source")
    doc = client.open_document(src_file)
    handle = doc["doc_handle"]

    v_hub = client.create_double_vertex(handle, 100.0, 100.0, vertex_name="HUB")
    v_b1 = client.create_double_vertex(handle, 200.0, 60.0, vertex_name="B1")
    v_b2 = client.create_double_vertex(handle, 200.0, 100.0, vertex_name="B2")
    v_b3 = client.create_double_vertex(handle, 200.0, 140.0, vertex_name="B3")

    edge1 = client.create_edge(handle, v_hub["end2_id"], v_b1["end1_id"], length=50, track_name="T1")
    edge2 = client.create_edge(handle, v_hub["end2_id"], v_b2["end1_id"], length=60, track_name="T2")
    with pytest.raises(BridgeError) as deg_err:
        client.create_edge(handle, v_hub["end2_id"], v_b3["end1_id"], length=70, track_name="T3")
    assert deg_err.value.code == "DEGREE_LIMIT_EXCEEDED"

    client.set_edge_attrs(
        handle,
        edge1["edge_id"],
        length=55,
        gradient=2.5,
        radius=300.0,
        track_name="T1_UPD",
        line_name="L1",
        equal_speed=True,
        speeds=[{"index": 0, "speed12": 90, "speed21": 90}],
    )
    client.set_end_attrs(
        handle,
        v_hub["end1_id"],
        switch_time_s=4.5,
        switch_default_position=2,
        has_insulated_joint=True,
        has_axle_counter=True,
    )

    merged = client.merge_elements(handle, [edge1["edge_id"], edge2["edge_id"]])
    reset = client.reset_elements(handle, element_ids=[merged["merged_element_id"]])
    assert reset["reset_count"] == 1
    assert reset["retired_element_ids"] == [merged["merged_element_id"]]
    assert len(reset["selected_safety_elements_before"][0]["end_ids"]) == 3
    after_membership = {
        element["element_id"]: set(element["end_ids"])
        for element in reset["safety_elements_after"]
            if set(element["end_ids"]) <= set(reset["selected_safety_elements_before"][0]["end_ids"])
    }
    assert len(after_membership) == 1
    assert all(len(end_ids) == 3 for end_ids in after_membership.values())
    assert set().union(*after_membership.values()) == set(reset["selected_safety_elements_before"][0]["end_ids"])

    orphan_a = client.create_double_vertex(handle, 350.0, 60.0, vertex_name="ORPHAN_A")
    orphan_b = client.create_double_vertex(handle, 450.0, 60.0, vertex_name="ORPHAN_B")
    orphan_edge_id = client.create_edge(handle, orphan_a["end2_id"], orphan_b["end1_id"])["edge_id"]
    orphan_edge = server.docs[handle]["edges"][orphan_edge_id]
    orphan_end_ids = (orphan_edge["end1_id"], orphan_edge["end2_id"])
    server.docs[handle]["elements"].pop(orphan_edge["element_id"], None)
    orphan_edge["element_id"] = 0
    for end_id in orphan_end_ids:
        server.docs[handle]["ends"][end_id]["element_id"] = 0
    orphan_reset = client.reset_elements(handle, edge_ids=[orphan_edge_id])
    assert orphan_reset["orphan_count"] == 1
    assert orphan_reset["ungrouped_edge_ids"] == [orphan_edge_id]
    assert set(orphan_reset["safety_elements_after"][-1]["end_ids"]) == set(orphan_end_ids)
    assert verify_snapshot_invariants(client.snapshot_graph(handle)) == []

    receipt = client.release_group_detectors(
        handle, "place_axle_counters", expected_selected_graphic_ids=[v_hub["end1_id"]],
    )
    assert receipt["selected_graphic_count"] == 1

    with pytest.raises(BridgeError) as self_xlink:
        client.set_exclusion_link(handle, edge1["edge_id"], edge1["edge_id"])
    assert self_xlink.value.code == "XLINK_CYCLE"

    client.set_exclusion_link(handle, edge1["edge_id"], edge2["edge_id"])
    with pytest.raises(BridgeError) as cycle_xlink:
        client.set_exclusion_link(handle, edge2["edge_id"], edge1["edge_id"])
    assert cycle_xlink.value.code == "XLINK_CYCLE"
    client.set_exclusion_link(handle, edge1["edge_id"], None, clear_incoming=True)

    routes = client.search_and_fetch_routes(handle, [v_hub["end2_id"]])
    assert routes["route_count"] == 2

    with pytest.raises(BridgeError) as overwrite_err:
        client.save_as(handle, src_file)
    assert overwrite_err.value.code == "PATH_POLICY_REJECTED"

    fresh_out = tmp_path / "fresh_output.opentrack"
    saved = client.save_as(handle, fresh_out)
    assert saved["saved"] is True
    assert fresh_out.is_file()

    deleted = client.delete_graphic(handle, graphic_id=edge2["edge_id"])
    assert deleted["deleted_count"] == 1
    assert verify_snapshot_invariants(client.snapshot_graph(handle)) == []

    closed = client.close_document(handle)
    assert closed["closed"] is True


def test_macro_diamond_crossing(tmp_path: Path) -> None:
    _, client = _make_client()
    handle = client.open_document(tmp_path / "diamond.opentrack")["doc_handle"]

    res = build_diamond_crossing(client, handle, x=100.0, y=100.0)
    snap = client.snapshot_graph(handle)

    assert res.kind == "diamond_crossing"
    assert len(res.vertices) == 4
    assert len(res.edges) == 2
    assert len(res.merged_element_ids) == 1
    assert len(res.exclusion_links) == 1
    assert res.switch_end_ids == []
    assert len(snap["ends"]) == 8
    assert len(snap["edges"]) == 2
    assert verify_snapshot_invariants(snap) == []

    edge_elems = {edge["element_id"] for edge in snap["edges"]}
    assert edge_elems == {res.merged_element_ids[0]}
    src_id, tgt_id = res.exclusion_links[0]
    edges_by_id = {edge["id"]: edge for edge in snap["edges"]}
    assert edges_by_id[src_id]["xlink_to_id"] == tgt_id
    assert edges_by_id[tgt_id]["xlink_from_id"] == src_id


@pytest.mark.parametrize("slip_side", ["top", "bottom"])
def test_macro_single_slip_switch(tmp_path: Path, slip_side: str) -> None:
    _, client = _make_client()
    handle = client.open_document(tmp_path / f"ss_{slip_side}.opentrack")["doc_handle"]

    res = build_single_slip_switch(client, handle, x=100.0, y=100.0, slip_side=slip_side)
    snap = client.snapshot_graph(handle)

    assert res.kind == "single_slip_switch"
    assert len(res.vertices) == 4
    assert len(res.edges) == 3
    assert len(res.switch_end_ids) == 2
    assert len(res.merged_element_ids) == 1
    assert verify_snapshot_invariants(snap) == []

    switch_ends = [end["id"] for end in snap["ends"] if end["is_switch"]]
    assert sorted(switch_ends) == sorted(res.switch_end_ids)
    ends_by_id = {end["id"]: end for end in snap["ends"]}
    for sw_id in res.switch_end_ids:
        assert ends_by_id[sw_id]["switch_time_s"] == pytest.approx(4.0)
    assert {edge["element_id"] for edge in snap["edges"]} == {res.merged_element_ids[0]}


def test_macro_single_slip_invalid_side(tmp_path: Path) -> None:
    _, client = _make_client()
    handle = client.open_document(tmp_path / "ss_invalid.opentrack")["doc_handle"]
    with pytest.raises(ValueError, match="slip_side"):
        build_single_slip_switch(client, handle, x=0.0, y=0.0, slip_side="left")


def test_macro_double_slip_switch(tmp_path: Path) -> None:
    _, client = _make_client()
    handle = client.open_document(tmp_path / "double_slip.opentrack")["doc_handle"]

    res = build_double_slip_switch(client, handle, x=120.0, y=80.0)
    snap = client.snapshot_graph(handle)

    assert res.kind == "double_slip_switch"
    assert len(res.vertices) == 4
    assert len(res.edges) == 4
    assert len(res.switch_end_ids) == 4
    assert len(res.merged_element_ids) == 1
    assert verify_snapshot_invariants(snap) == []

    switch_ends = [end["id"] for end in snap["ends"] if end["is_switch"]]
    assert sorted(switch_ends) == sorted(res.switch_end_ids)
    ends_by_id = {end["id"]: end for end in snap["ends"]}
    for sw_id in res.switch_end_ids:
        assert ends_by_id[sw_id]["switch_time_s"] == pytest.approx(4.0)
    assert {edge["element_id"] for edge in snap["edges"]} == {res.merged_element_ids[0]}


def test_macro_scissors_crossover(tmp_path: Path) -> None:
    _, client = _make_client()
    handle = client.open_document(tmp_path / "scissors.opentrack")["doc_handle"]

    res = build_scissors_crossover(client, handle, x=50.0, y=100.0)
    snap = client.snapshot_graph(handle)

    assert res.kind == "scissors_crossover"
    assert len(res.vertices) == 8
    assert len(res.edges) == 8
    assert len(res.switch_end_ids) == 4
    assert len(res.merged_element_ids) == 1
    assert len(res.exclusion_links) == 1
    assert verify_snapshot_invariants(snap) == []

    switch_ends = [end["id"] for end in snap["ends"] if end["is_switch"]]
    assert sorted(switch_ends) == sorted(res.switch_end_ids)
    ends_by_id = {end["id"]: end for end in snap["ends"]}
    for sw_id in res.switch_end_ids:
        assert ends_by_id[sw_id]["switch_time_s"] == pytest.approx(4.5)
    edges_by_id = {edge["id"]: edge for edge in snap["edges"]}
    x1_id = res.edges["cross_nw_se"]
    x2_id = res.edges["cross_sw_ne"]
    assert edges_by_id[x1_id]["element_id"] == res.merged_element_ids[0]
    assert edges_by_id[x2_id]["element_id"] == res.merged_element_ids[0]
    assert edges_by_id[x1_id]["xlink_to_id"] == x2_id


@pytest.mark.parametrize("direction", ["east", "west"])
@pytest.mark.parametrize("branch_side", ["south", "north"])
def test_macro_ladder_track_orientations(tmp_path: Path, direction: str, branch_side: str) -> None:
    _, client = _make_client()
    handle = client.open_document(tmp_path / f"ladder_{direction}_{branch_side}.opentrack")["doc_handle"]

    track_count = 4
    res = build_ladder_track(
        client,
        handle,
        x=300.0,
        y=300.0,
        track_count=track_count,
        direction=direction,
        branch_side=branch_side,
    )
    snap = client.snapshot_graph(handle)

    assert res.kind == "ladder_track"
    assert len(res.vertices) == 2 * track_count + 1
    assert len(res.edges) == 2 * track_count
    assert len(res.switch_end_ids) == track_count - 1
    assert verify_snapshot_invariants(snap) == []

    ends_by_id = {end["id"]: end for end in snap["ends"]}
    for sw_id in res.switch_end_ids:
        assert ends_by_id[sw_id]["is_switch"] is True
        assert ends_by_id[sw_id]["switch_time_s"] == pytest.approx(4.0)
        assert ends_by_id[sw_id]["has_insulated_joint"] is True


def test_verify_snapshot_invariants_detects_violations() -> None:
    broken_snapshot = {
        "ends": [
            {"id": 1, "related_id": 2, "first_edge_id": 10, "second_edge_id": 11, "element_id": 999, "is_switch": False},
            {"id": 2, "related_id": 99, "first_edge_id": 0, "second_edge_id": 0, "element_id": 0, "is_switch": False},
            {"id": 3, "related_id": 0, "first_edge_id": 10, "second_edge_id": 11, "element_id": 0, "is_switch": True},
        ],
        "edges": [
            {"id": 10, "end1_id": 1, "end2_id": 3, "xlink_to_id": 11, "xlink_from_id": 11},
            {"id": 11, "end1_id": 1, "end2_id": 3, "xlink_to_id": 10, "xlink_from_id": 10},
            {"id": 12, "end1_id": 1, "end2_id": 1, "xlink_to_id": 12, "xlink_from_id": 0},
        ],
        "elements": [],
    }
    violations = verify_snapshot_invariants(broken_snapshot)
    joined = "\n".join(violations)
    assert "asymmetric" in joined
    assert "missing element" in joined
    assert "is_switch" in joined
    assert "self-loop" in joined
    assert "2-cycle" in joined
    assert "degree" in joined


def test_real_win32_named_pipe_transport_roundtrip(tmp_path: Path) -> None:
    """Test Win32NamedPipeTransport over a real local Windows Named Pipe (no OpenTrack.exe)."""
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    pipe_access_duplex = 0x00000003
    pipe_type_byte = 0x00000000
    pipe_readmode_byte = 0x00000000
    pipe_wait = 0x00000000
    invalid_handle = wintypes.HANDLE(-1).value
    error_pipe_connected = 535

    kernel32.CreateNamedPipeW.argtypes = [
        wintypes.LPCWSTR,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.LPVOID,
    ]
    kernel32.CreateNamedPipeW.restype = wintypes.HANDLE
    kernel32.ConnectNamedPipe.argtypes = [wintypes.HANDLE, wintypes.LPVOID]
    kernel32.ConnectNamedPipe.restype = wintypes.BOOL
    kernel32.ReadFile.argtypes = [
        wintypes.HANDLE,
        wintypes.LPVOID,
        wintypes.DWORD,
        ctypes.POINTER(wintypes.DWORD),
        wintypes.LPVOID,
    ]
    kernel32.ReadFile.restype = wintypes.BOOL
    kernel32.WriteFile.argtypes = [
        wintypes.HANDLE,
        wintypes.LPCVOID,
        wintypes.DWORD,
        ctypes.POINTER(wintypes.DWORD),
        wintypes.LPVOID,
    ]
    kernel32.WriteFile.restype = wintypes.BOOL
    kernel32.FlushFileBuffers.argtypes = [wintypes.HANDLE]
    kernel32.FlushFileBuffers.restype = wintypes.BOOL
    kernel32.DisconnectNamedPipe.argtypes = [wintypes.HANDLE]
    kernel32.DisconnectNamedPipe.restype = wintypes.BOOL
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL

    nonce = uuid.uuid4().hex
    pipe_name = rf"\\.\pipe\OpenTrack.RuntimeBridge.PyTest.{uuid.uuid4().hex[:12]}"
    mock_server = StatefulMockBridge(nonce=nonce)
    ready_ev = threading.Event()
    server_errors: list[BaseException] = []

    def serve_once() -> None:
        pipe_handle = kernel32.CreateNamedPipeW(
            pipe_name,
            pipe_access_duplex,
            pipe_type_byte | pipe_readmode_byte | pipe_wait,
            1,
            65536,
            65536,
            0,
            None,
        )
        if pipe_handle == invalid_handle:
            server_errors.append(OSError(ctypes.get_last_error(), "CreateNamedPipeW failed"))
            ready_ev.set()
            return
        ready_ev.set()
        try:
            connected = kernel32.ConnectNamedPipe(pipe_handle, None)
            if not connected and ctypes.get_last_error() != error_pipe_connected:
                server_errors.append(OSError(ctypes.get_last_error(), "ConnectNamedPipe failed"))
                return
            byte_buf = (ctypes.c_char * 1)()
            got = wintypes.DWORD(0)
            wrote = wintypes.DWORD(0)
            while True:
                line_bytes = bytearray()
                while True:
                    ok = kernel32.ReadFile(pipe_handle, byte_buf, 1, ctypes.byref(got), None)
                    if not ok or got.value == 0:
                        return
                    ch = byte_buf[0]
                    if ch == b"\n":
                        break
                    if ch != b"\r":
                        line_bytes.extend(ch)
                req = json.loads(line_bytes.decode("utf-8"))
                resp = mock_server.send_request(req)
                out_wire = (json.dumps(resp, separators=(",", ":"), ensure_ascii=True) + "\n").encode("utf-8")
                offset = 0
                while offset < len(out_wire):
                    chunk = out_wire[offset:]
                    if not kernel32.WriteFile(pipe_handle, chunk, len(chunk), ctypes.byref(wrote), None):
                        return
                    offset += wrote.value
                kernel32.FlushFileBuffers(pipe_handle)
        except BaseException as exc:  # pragma: no cover
            server_errors.append(exc)
        finally:
            kernel32.DisconnectNamedPipe(pipe_handle)
            kernel32.CloseHandle(pipe_handle)

    thread = threading.Thread(target=serve_once, daemon=True)
    thread.start()
    assert ready_ev.wait(timeout=5.0)
    assert not server_errors

    transport = Win32NamedPipeTransport(pipe_name, connect_timeout_s=5.0)
    client = RuntimeBridgeClient(transport, nonce)
    try:
        health = client.health()
        assert health["status"] == "ready"
        doc = client.open_document(tmp_path / "pipe_doc.opentrack")
        handle = doc["doc_handle"]
        build_double_slip_switch(client, handle, x=10.0, y=20.0)
        snap = client.snapshot_graph(handle)
        assert len(snap["ends"]) == 8
        assert len(snap["edges"]) == 4
        assert verify_snapshot_invariants(snap) == []

        mock_server.injected_errors["close_document"] = ("MODAL_ALERT_BLOCKED", "blocked modal during close")
        with pytest.raises(BridgeError) as modal_err:
            client.close_document(handle)
        assert modal_err.value.code == "MODAL_ALERT_BLOCKED"
    finally:
        client.close()
        thread.join(timeout=5.0)
    assert not thread.is_alive()
    assert not server_errors


def test_cold_verify_against_dump_verified_opentrack_fixture(tmp_path: Path) -> None:
    """Verify cold_read_opentrack_archive and reconciliation on a real v4 NXTypedStream archive."""
    ns_object = writer.Class(b"NSObject", 0, None)
    ns_array = writer.Class(b"NSMutableArray", 0, ns_object)
    ot_doc_cls = writer.Class(b"OTDocument", 4, ns_object)
    ot_graphic = writer.Class(b"OTGraphicModel", 1, ns_object)
    ot_end_cls = writer.Class(b"OTEndModel", 7, ot_graphic)
    ot_conn_cls = writer.Class(b"OTConnModel", 1, ot_end_cls)
    ot_station_end_cls = writer.Class(b"OTStationEndModel", 1, ot_end_cls)
    ot_edge_cls = writer.Class(b"OTEdgeModel", 3, ot_graphic)
    ot_elem_cls = writer.Class(b"OTElement", 0, ot_graphic)
    ot_route_cls = writer.Class(b"OTRoute", 0, ns_object)

    route_obj = writer.GenericArchivedObject(ot_route_cls, None, [writer.TypedValue(b"i", 1)])
    end_zero = writer.GenericArchivedObject(
        ot_end_cls,
        None,
        [writer.TypedValue(b"i", 0), writer.TypedValue(b"@", route_obj)],
    )
    end_conn = writer.GenericArchivedObject(ot_conn_cls, None, [writer.TypedValue(b"i", 12)])
    end_station = writer.GenericArchivedObject(ot_station_end_cls, None, [writer.TypedValue(b"i", 15)])
    edge_obj = writer.GenericArchivedObject(ot_edge_cls, None, [writer.TypedValue(b"i", 201)])
    elem_obj = writer.GenericArchivedObject(ot_elem_cls, None, [writer.TypedValue(b"i", 301)])

    graphic_array = writer.GenericArchivedObject(
        ns_array,
        None,
        [
            writer.TypedValue(b"i", 5),
            writer.TypedValue(b"@", end_zero),
            writer.TypedValue(b"@", end_conn),
            writer.TypedValue(b"@", end_station),
            writer.TypedValue(b"@", edge_obj),
            writer.TypedValue(b"@", elem_obj),
        ],
    )
    doc_root = writer.GenericArchivedObject(
        ot_doc_cls,
        None,
        [
            writer.TypedValue(b"i", 1),
            writer.TypedValue(b"i", 0),
            writer.TypedValue(b"@", graphic_array),
        ],
    )

    archive_bytes = writer.dump_verified(doc_root, 1000)
    archive_path = tmp_path / "verified_fixture.opentrack"
    archive_path.write_bytes(archive_bytes)

    summary = cold_read_opentrack_archive(archive_path)
    assert summary["system_version"] == 1000
    assert summary["root_class"] == "OTDocument"
    assert summary["end_ids"] == [0, 12, 15]
    assert summary["edge_ids"] == [201]
    assert summary["element_ids"] == [301]
    assert summary["route_count"] == 1

    matching_snapshot = {
        "ends": [{"id": 0}, {"id": 12}, {"id": 15}],
        "edges": [{"id": 201}],
        "elements": [{"id": 301}],
    }
    ok_report = verify_saved_archive_against_snapshot(archive_path, matching_snapshot)
    assert ok_report.passed is True
    assert ok_report.mismatches == []
    assert ok_report.gui_acceptance is False
    assert ok_report.archive_route_count == 1

    mismatch_snapshot = {
        "ends": [{"id": 0}, {"id": 12}],
        "edges": [{"id": 201}],
        "elements": [{"id": 999}],
    }
    bad_report = verify_saved_archive_against_snapshot(archive_path, mismatch_snapshot)
    assert bad_report.passed is False
    assert len(bad_report.mismatches) == 2


def test_session_authorization_gate_offline(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """Verify RuntimeBridgeSession enforces software-authorization.json without launching OpenTrack.exe."""
    monkeypatch.delenv("OTAI_DATA_ROOT", raising=False)
    fake_launcher = tmp_path / "ot-runtime-bridge.exe"
    fake_stock = tmp_path / "OpenTrack.exe"

    session_unset = RuntimeBridgeSession(fake_launcher, fake_stock)
    with pytest.raises(BridgeError) as unset_err:
        session_unset._require_software_authorization()
    assert unset_err.value.code == "SOFTWARE_AUTHORIZATION_REQUIRED"

    session_missing = RuntimeBridgeSession(fake_launcher, fake_stock, data_root=tmp_path)
    with pytest.raises(BridgeError) as missing_err:
        session_missing._require_software_authorization()
    assert missing_err.value.code == "SOFTWARE_AUTHORIZATION_REQUIRED"

    future_expiry = (datetime.now(timezone.utc) + timedelta(days=30)).isoformat()
    license_authorization.record_authorization(
        tmp_path,
        user_statement="Confirmed valid full OpenTrack 1.7 license for local testing.",
        user_scope="local-offline-pytest",
        purpose="verify runtime bridge authorization gate",
        expires_at=future_expiry,
    )
    session_valid = RuntimeBridgeSession(fake_launcher, fake_stock, data_root=tmp_path)
    session_valid._require_software_authorization()

    auth_file = tmp_path / "OTAI" / "software-authorization.json"
    session_by_file = RuntimeBridgeSession(fake_launcher, fake_stock, authorization_file=auth_file)
    session_by_file._require_software_authorization()

    monkeypatch.setenv("OTAI_DATA_ROOT", str(tmp_path))
    session_by_env = RuntimeBridgeSession(fake_launcher, fake_stock)
    session_by_env._require_software_authorization()

    license_authorization.revoke_authorization(tmp_path)
    with pytest.raises(BridgeError) as revoked_err:
        session_valid._require_software_authorization()
    assert revoked_err.value.code == "SOFTWARE_AUTHORIZATION_REQUIRED"

    custom_auth = tmp_path / "custom-auth.json"
    bad_payload = json.loads(auth_file.read_text(encoding="utf-8"))
    bad_payload["status"] = "active"
    bad_payload["confirmed_full_license"] = False
    custom_auth.write_text(json.dumps(bad_payload), encoding="utf-8")
    session_tampered = RuntimeBridgeSession(fake_launcher, fake_stock, authorization_file=custom_auth)
    with pytest.raises(BridgeError) as tampered_err:
        session_tampered._require_software_authorization()
    assert tampered_err.value.code == "SOFTWARE_AUTHORIZATION_REQUIRED"


@pytest.mark.parametrize("options", [
    {"inspect_puls": 1},
    {"inspect_puls": True, "edit_otd": True},
    {"inspect_puls": True, "edit_rtse": True},
    {"inspect_puls": True, "edit_aeplan": True},
    {"inspect_puls": True, "observe_runfile": "owned.run"},
    {"inspect_puls": True, "observe_runfile": "owned.run", "gui_run": True},
    {"inspect_puls": True, "observe_runfile": "owned.run", "observe_otd": (12345, 12346)},
])
def test_puls_inspection_requires_separate_session(options: dict[str, Any]) -> None:
    with pytest.raises(ValueError, match="PULS inspection requires a separate owned session"):
        RuntimeBridgeSession("bridge.exe", "OpenTrack.exe", **options)


@pytest.mark.parametrize("inspect_puls, ready_fields, accepted", [
    (False, {}, True),
    (True, {}, False),
    (True, {"puls_inspection": 1}, False),
    (True, {"puls_inspection": True}, True),
])
def test_puls_session_launcher_attestation_offline(
    monkeypatch: pytest.MonkeyPatch, inspect_puls: bool, ready_fields: dict[str, Any], accepted: bool,
) -> None:
    class Process:
        stdin = StringIO()
        stdout = StringIO(json.dumps({"status": "ready", "pipe": "test-pipe", "nonce": "test-nonce", **ready_fields}))
        stderr = StringIO()

        def wait(self, *, timeout: float) -> None:
            assert self.stdin.closed

    def launch(arguments: list[str], **_options: Any) -> Process:
        expected = ["bridge.exe", "--launch", "OpenTrack.exe", "--wait-eof"]
        assert arguments == expected + (["--inspect-puls"] if inspect_puls else [])
        return Process()

    class PanelTransport:
        def __init__(self, pipe: str, *, connect_timeout_s: float):
            assert accepted and pipe == "test-pipe"

        def send_request(self, request: dict[str, Any]) -> dict[str, Any]:
            assert request["op"] == "native_puls_panels"
            assert request["nonce"] == "test-nonce"
            return {"id": request["id"], "ok": True, "result": request["params"]}

        def close(self) -> None:
            pass

    monkeypatch.setattr(bridge_client.subprocess, "Popen", launch)
    monkeypatch.setattr(bridge_client, "Win32NamedPipeTransport", PanelTransport)
    monkeypatch.setattr(RuntimeBridgeSession, "_require_software_authorization", lambda _session: None)
    session = RuntimeBridgeSession("bridge.exe", "OpenTrack.exe", inspect_puls=inspect_puls)
    if not accepted:
        with pytest.raises(BridgeError, match="read-only PULS inspection mode"):
            with session:
                pytest.fail("Entered an unattested PULS session")
        assert session._proc is None
        return

    with session as client:
        assert client.native_puls_panels() == {"action": "inspect"}
        for action in ("settings", "control", "inspect", "close"):
            assert client.native_puls_panels(action=action) == {"action": action}


def test_native_delete_with_shift_and_live_document_edit_wire_contracts() -> None:
    sent: list[dict[str, Any]] = []

    class RecordingTransport:
        def send_request(self, request: dict[str, Any]) -> dict[str, Any]:
            sent.append(request)
            return {"id": request["id"], "ok": True, "result": request["params"]}

        def close(self) -> None:
            pass

    client = RuntimeBridgeClient(RecordingTransport(), "0123456789abcdef0123456789abcdef")
    assert client.native_delete_with_shift(7, [12, 13], "inspect") == {
        "doc_handle": 7,
        "action": "inspect",
        "expected_selected_ids": [12, 13],
    }
    assert client.native_delete_with_shift(7, [12, 13], "apply") == {
        "doc_handle": 7,
        "action": "apply",
        "expected_selected_ids": [12, 13],
    }
    assert client.native_live_document_edit(
        family="depot",
        action="add_engine",
        window_number=3,
        expected_title="chain.depot",
        expected_path=r"D:\opentrack\chain.depot",
        expected_dirty=False,
        engine_name="TEST_ENG_66",
    ) == {
        "family": "depot",
        "action": "add_engine",
        "window_number": 3,
        "expected_title": "chain.depot",
        "expected_path": r"D:\opentrack\chain.depot",
        "expected_dirty": False,
        "engine_name": "TEST_ENG_66",
    }
    assert client.native_live_document_edit(
        family="simulation_network",
        action="set_comment",
        index=0,
        expected_title="BatchSimNet",
        expected_path=r"D:\opentrack\BatchSimNet.otsimnet",
        expected_dirty=False,
        comment="Item 66 live comment",
    ) == {
        "family": "simulation_network",
        "action": "set_comment",
        "index": 0,
        "expected_title": "BatchSimNet",
        "expected_path": r"D:\opentrack\BatchSimNet.otsimnet",
        "expected_dirty": False,
        "comment": "Item 66 live comment",
    }
    assert [req["op"] for req in sent] == [
        "native_delete_with_shift",
        "native_delete_with_shift",
        "native_live_document_edit",
        "native_live_document_edit",
    ]
    with pytest.raises(ValueError, match="window_number"):
        client.native_live_document_edit(
            family="depot",
            action="add_engine",
            expected_title="chain.depot",
            expected_path=r"D:\opentrack\chain.depot",
            expected_dirty=False,
        )
    with pytest.raises(ValueError, match="index and comment"):
        client.native_live_document_edit(
            family="simulation_network",
            action="set_comment",
            expected_title="BatchSimNet",
            expected_path=r"D:\opentrack\BatchSimNet.otsimnet",
            expected_dirty=False,
        )
