"""Zero-dependency Windows Named Pipe JSON-RPC client for the OpenTrack 1.7 allowlisted runtime bridge."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
from hashlib import file_digest
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
from tempfile import gettempdir
import time
from typing import Any, Literal, Protocol

ALLOWLISTED_OPS = frozenset(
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
        "native_worksheet_plot_snapshot",
    }
)


class BridgeError(RuntimeError):
    """Structured error returned by the allowlisted runtime bridge."""

    def __init__(self, code: str, message: str, request_id: Any = None):
        super().__init__(f"{code}: {message}")
        self.code = code
        self.message = message
        self.request_id = request_id


class Transport(Protocol):
    def send_request(self, payload: dict[str, Any]) -> dict[str, Any]:
        ...

    def close(self) -> None:
        ...


GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
OPEN_EXISTING = 3
INVALID_HANDLE_VALUE = wintypes.HANDLE(-1).value
ERROR_PIPE_BUSY = 231

_kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
_kernel32.CreateFileW.argtypes = [
    wintypes.LPCWSTR,
    wintypes.DWORD,
    wintypes.DWORD,
    wintypes.LPVOID,
    wintypes.DWORD,
    wintypes.DWORD,
    wintypes.HANDLE,
]
_kernel32.CreateFileW.restype = wintypes.HANDLE
_kernel32.WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]
_kernel32.WaitNamedPipeW.restype = wintypes.BOOL
_kernel32.WriteFile.argtypes = [
    wintypes.HANDLE,
    wintypes.LPCVOID,
    wintypes.DWORD,
    ctypes.POINTER(wintypes.DWORD),
    wintypes.LPVOID,
]
_kernel32.WriteFile.restype = wintypes.BOOL
_kernel32.ReadFile.argtypes = [
    wintypes.HANDLE,
    wintypes.LPVOID,
    wintypes.DWORD,
    ctypes.POINTER(wintypes.DWORD),
    wintypes.LPVOID,
]
_kernel32.ReadFile.restype = wintypes.BOOL
_kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
_kernel32.CloseHandle.restype = wintypes.BOOL


class Win32NamedPipeTransport:
    """Direct Win32 Named Pipe client using stdlib ctypes (no pywin32 required)."""

    def __init__(self, pipe_name: str, connect_timeout_s: float = 10.0, max_response_bytes: int = 4 * 1024 * 1024):
        self.pipe_name = pipe_name
        self._max_response_bytes = max_response_bytes
        self._handle: int | None = None
        self._connect(connect_timeout_s)

    def _connect(self, timeout_s: float) -> None:
        deadline = time.monotonic() + timeout_s
        while True:
            handle = _kernel32.CreateFileW(
                self.pipe_name,
                GENERIC_READ | GENERIC_WRITE,
                0,
                None,
                OPEN_EXISTING,
                0,
                None,
            )
            if handle != INVALID_HANDLE_VALUE:
                self._handle = handle
                return
            err = ctypes.get_last_error()
            if time.monotonic() >= deadline:
                raise OSError(err, f"Failed to open named pipe {self.pipe_name} (Win32={err})")
            if err == ERROR_PIPE_BUSY:
                _kernel32.WaitNamedPipeW(self.pipe_name, 200)
            else:
                time.sleep(0.05)

    def send_request(self, payload: dict[str, Any]) -> dict[str, Any]:
        if self._handle is None:
            raise RuntimeError("Named pipe transport is closed")
        wire = (json.dumps(payload, separators=(",", ":"), ensure_ascii=True) + "\n").encode("utf-8")
        sent = 0
        wrote = wintypes.DWORD(0)
        while sent < len(wire):
            chunk = wire[sent:]
            ok = _kernel32.WriteFile(self._handle, chunk, len(chunk), ctypes.byref(wrote), None)
            if not ok or wrote.value == 0:
                err = ctypes.get_last_error()
                raise OSError(err, f"Named pipe WriteFile failed (Win32={err})")
            sent += wrote.value

        chunks = bytearray()
        byte_buf = (ctypes.c_char * 1)()
        got = wintypes.DWORD(0)
        while len(chunks) < self._max_response_bytes:
            ok = _kernel32.ReadFile(self._handle, byte_buf, 1, ctypes.byref(got), None)
            if not ok or got.value == 0:
                err = ctypes.get_last_error()
                raise OSError(err, f"Named pipe ReadFile failed (Win32={err})")
            ch = byte_buf[0]
            if ch == b"\n":
                break
            if ch != b"\r":
                chunks.extend(ch)
        else:
            raise BridgeError("RESPONSE_TOO_LARGE", "Response exceeded max_response_bytes")
        return json.loads(chunks.decode("utf-8"))

    def close(self) -> None:
        if self._handle is not None:
            _kernel32.CloseHandle(self._handle)
            self._handle = None


class RuntimeBridgeClient:
    """Typed client for the fixed allowlisted operations on OpenTrack 1.7."""

    def __init__(self, transport: Transport, nonce: str):
        self._transport = transport
        self._nonce = nonce
        self._next_id = 1
        self._retained_preference_projections: dict[str, str] = {}

    def call(self, op: str, params: dict[str, Any] | None = None) -> dict[str, Any]:
        if op not in ALLOWLISTED_OPS:
            raise BridgeError("OP_NOT_ALLOWED", f"Operation {op!r} is not in the fixed runtime allowlist")
        req_id = self._next_id
        self._next_id += 1
        request = {
            "id": req_id,
            "nonce": self._nonce,
            "op": op,
            "params": params if params is not None else {},
        }
        reply = self._transport.send_request(request)
        if not isinstance(reply, dict):
            raise BridgeError("PROTOCOL_ERROR", "Bridge response was not a JSON object", req_id)
        if not reply.get("ok"):
            err = reply.get("error") or {}
            raise BridgeError(
                str(err.get("code", "UNKNOWN_ERROR")),
                str(err.get("message", "unknown bridge error")),
                reply.get("id", req_id),
            )
        result = reply.get("result")
        if not isinstance(result, dict):
            raise BridgeError("PROTOCOL_ERROR", "Bridge result payload was not a JSON object", req_id)
        if op == "native_preferences_session":
            effects = result.get("project_effects")
            if isinstance(effects, dict) and effects.get("projection_cleanup") == "retained":
                directory, digest = effects.get("retained_projection_directory"), effects.get("native_projection_sha256")
                if isinstance(directory, str) and isinstance(digest, str):
                    self._retained_preference_projections[directory] = digest
        return result

    def close(self) -> None:
        self._transport.close()

    # --- Phase 1: Lifecycle & Inspection ---

    def health(self) -> dict[str, Any]:
        return self.call("health", {})

    def open_document(self, file_path: str | Path, *, open_without_images: bool = True) -> dict[str, Any]:
        return self.call(
            "open_document",
            {"file_path": str(Path(file_path)), "open_without_images": bool(open_without_images)},
        )

    def adopt_open_worksheet(
        self, source_path: str | Path, source_sha256: str, *, require_dirty: bool = True,
    ) -> dict[str, Any]:
        """Bind a worksheet already present in this owned process without opening it again."""
        return self.call("adopt_open_worksheet", {
            "source_path": str(Path(source_path)),
            "source_sha256": source_sha256,
            "require_dirty": require_dirty,
        })

    def checkpoint_open_worksheet(
        self, doc_handle: int, target_path: str | Path, source_sha256: str, *,
        expected_live_sha256: str | None = None, archive_format: str = "typedstream",
    ) -> dict[str, Any]:
        """Archive the current native object graph to a fresh copy without a GUI rebind."""
        if archive_format not in ("typedstream", "gmodel"):
            raise ValueError("Expected typedstream or native gmodel output")
        params = {
            "doc_handle": doc_handle, "target_path": str(Path(target_path)), "source_sha256": source_sha256,
        }
        if expected_live_sha256 is not None:
            params["expected_live_sha256"] = expected_live_sha256
        if archive_format == "gmodel":
            params["archive_format"] = archive_format
        return self.call("checkpoint_open_worksheet", params)

    def save_all_documents(
        self, *, action: Literal["inspect", "save"] = "inspect",
        documents: list[dict[str, Any]] | None = None,
    ) -> dict[str, Any]:
        """Inspect or explicitly save the ordered documents of this owned editing session."""
        if action == "inspect" and documents is None:
            return self.call("save_all_documents", {"action": action})
        if action != "save" or documents is None:
            raise ValueError("Use inspect or supply the complete ordered documents plan for save")
        return self.call("save_all_documents", {"action": action, "documents": documents})

    def export_all_databases(
        self, *, action: Literal["inspect", "export"] = "inspect",
        target_directory: str | Path | None = None,
        databases: list[dict[str, Any]] | None = None,
    ) -> dict[str, Any]:
        """Inspect or export the original six sources of this owned editing session."""
        if action == "inspect" and target_directory is None and databases is None:
            return self.call("export_all_databases", {"action": action})
        if action != "export" or target_directory is None or databases is None:
            raise ValueError("Export requires the reviewed six databases and a fresh target directory")
        return self.call("export_all_databases", {
            "action": action, "target_directory": str(Path(target_directory)), "databases": databases,
        })

    def open_depot_document(self, file_path: str | Path, source_sha256: str) -> dict[str, Any]:
        """Open or reuse an exact stock engine document without rebinding Preferences."""
        return self.call("depot_diagram_export", {
            "action": "open", "file_path": str(Path(file_path)), "source_sha256": source_sha256,
        })

    def select_depot_engine(
        self, *, window_number: int, expected_title: str, expected_path: str, expected_dirty: bool,
        expected_engine_index: int, engine_index: int,
    ) -> dict[str, Any]:
        """Select an engine in one bound depot window using its original menu index."""
        return self.call("depot_diagram_export", {
            "action": "select_engine", "window_number": window_number, "expected_title": expected_title,
            "expected_path": expected_path, "expected_dirty": expected_dirty,
            "expected_engine_index": expected_engine_index, "engine_index": engine_index,
        })

    def depot_diagram_export(
        self, *, action: Literal["inspect", "export"] = "inspect",
        window_number: int | None = None, expected_title: str | None = None,
        expected_path: str | None = None, expected_dirty: bool | None = None,
        format: Literal["eps", "tiff"] | None = None, target_path: str | Path | None = None,
    ) -> dict[str, Any]:
        """Export the exact visible native depot canvas as original EPS or TIFF."""
        values = (window_number, expected_title, expected_path, expected_dirty, format, target_path)
        if action == "inspect" and all(value is None for value in values):
            return self.call("depot_diagram_export", {"action": action})
        if action != "export" or any(value is None for value in values):
            raise ValueError("Export requires the inspected depot window identity, format and fresh target")
        return self.call("depot_diagram_export", {
            "action": action, "window_number": window_number, "expected_title": expected_title,
            "expected_path": expected_path, "expected_dirty": expected_dirty,
            "format": format, "target_path": str(target_path),
        })

    def close_live_document(
        self, *, action: Literal["list", "inspect", "close"] = "list",
        family: Literal["worksheet", "depot", "corridor"] | None = None,
        window_number: int | None = None, close_token: int | None = None,
        expected_title: str | None = None, expected_path: str | None = None,
        expected_dirty: bool | None = None, decision: Literal["save", "discard", "cancel"] | None = None,
        source_sha256: str | None = None, target_path: str | Path | None = None,
    ) -> dict[str, Any]:
        """Bind an original document window and resolve its save, discard or cancel decision."""
        binding = {
            "close_token": close_token, "expected_title": expected_title, "expected_path": expected_path,
            "expected_dirty": expected_dirty, "decision": decision,
        }
        options = {**binding, "source_sha256": source_sha256, "target_path": target_path}
        if action == "list" and all(value is None for value in (family, window_number, *options.values())):
            return self.call("close_live_document", {"action": action})
        if family is None or window_number is None:
            raise ValueError("Select an original document family and window")
        params: dict[str, Any] = {"action": action, "family": family, "window_number": window_number}
        if action == "inspect" and all(value is None for value in options.values()):
            return self.call("close_live_document", params)
        if action != "close" or any(value is None for value in binding.values()):
            raise ValueError("Closing requires the complete inspected identity and an explicit decision")
        params.update(binding)
        if source_sha256 is not None:
            params["source_sha256"] = source_sha256
        if target_path is not None:
            params["target_path"] = str(Path(target_path))
        return self.call("close_live_document", params)

    def native_document_sets(
        self, action: Literal["list", "capture", "save", "open", "delete", "delete_all"] = "list", *,
        name: str | None = None, replace_existing: bool | None = None, confirm_delete_all: bool | None = None,
        conflict_policy: Literal["error", "keep_open"] | None = None,
        members: list[dict[str, str]] | None = None,
    ) -> dict[str, Any]:
        """Manage original named document sets in the owned editing session."""
        params: dict[str, Any] = {"action": action}
        options = {
            "name": name, "replace_existing": replace_existing, "confirm_delete_all": confirm_delete_all,
            "conflict_policy": conflict_policy, "members": members,
        }
        params.update((key, value) for key, value in options.items() if value is not None)
        return self.call("native_document_sets", params)

    def native_document_print(
        self, family: Literal["worksheet", "corridor"], window_number: int, source_sha256: str, *,
        action: Literal["inspect", "file"] = "inspect", output_path: str | Path | None = None,
        first_page: int | None = None, last_page: int | None = None, scale: float | None = None,
    ) -> dict[str, Any]:
        """Read original page layout or print the bound document to a new PostScript file."""
        params: dict[str, Any] = {
            "action": action, "family": family, "window_number": window_number, "source_sha256": source_sha256,
        }
        options = (output_path, first_page, last_page, scale)
        if action == "inspect" and all(value is None for value in options):
            return self.call("native_document_print", params)
        if action != "file" or output_path is None or (first_page is None) != (last_page is None):
            raise ValueError("Print to a new file and supply both page endpoints when restricting the range")
        params["output_path"] = str(Path(output_path))
        if first_page is not None:
            params.update(first_page=first_page, last_page=last_page)
        if scale is not None:
            params["scale"] = scale
        return self.call("native_document_print", params)

    def native_course_corridor(
        self, action: Literal["inspect", "select_course", "start", "status"], *,
        origin: Literal["course", "itinerary"] | None = None,
        documents: list[dict[str, int | str]] | None = None,
        catalogs: list[dict[str, str | Path]] | None = None, expected_course_id: str | None = None,
        expected_itinerary_name: str | None = None, expected_station_signs: list[str] | None = None,
        native_save_path: str | Path | None = None, job_id: int | None = None,
        panel_decision: Literal["save", "cancel"] | None = None,
    ) -> dict[str, Any]:
        """Run stock Create Train Diagram for a reviewed original Inspector selection."""
        params: dict[str, Any] = {"action": action}
        if catalogs is not None:
            params["catalogs"] = [{**entry, "path": str(Path(entry["path"]))} for entry in catalogs]
        if native_save_path is not None:
            params["native_save_path"] = str(Path(native_save_path))
        for key, value in (("origin", origin), ("documents", documents), ("expected_course_id", expected_course_id),
                           ("expected_itinerary_name", expected_itinerary_name),
                           ("expected_station_signs", expected_station_signs), ("job_id", job_id),
                           ("panel_decision", panel_decision)):
            if value is not None:
                params[key] = value
        return self.call("native_course_corridor", params)

    def native_corridor_display(
        self, source_path: str | Path, source_sha256: str, *,
        action: Literal["inspect", "apply"] = "inspect", settings: dict[str, bool | str] | None = None,
    ) -> dict[str, Any]:
        """Read or change the stock display of an exact active corridor."""
        params: dict[str, Any] = {
            "action": action, "source_path": str(Path(source_path)), "source_sha256": source_sha256,
        }
        if action == "inspect" and settings is None:
            return self.call("native_corridor_display", params)
        if action != "apply" or not settings:
            raise ValueError("Provide explicit corridor display settings to apply")
        params["settings"] = settings
        return self.call("native_corridor_display", params)

    def export_native_corridor_eps(
        self, source_path: str | Path, source_sha256: str, target_path: str | Path,
    ) -> dict[str, Any]:
        """Export the active stock train-diagram layers with the original Save Picture renderer."""
        return self.call("native_corridor_display", {
            "action": "export_eps", "source_path": str(Path(source_path)), "source_sha256": source_sha256,
            "target_path": str(Path(target_path)),
        })

    def export_native_corridor_tiff(
        self, source_path: str | Path, source_sha256: str, target_path: str | Path,
    ) -> dict[str, Any]:
        """Export the active stock train-diagram layers with the original TIFF renderer."""
        return self.call("native_corridor_display", {
            "action": "export_tiff", "source_path": str(Path(source_path)), "source_sha256": source_sha256,
            "target_path": str(Path(target_path)),
        })

    def worksheet_display(
        self, doc_handle: int, *, action: Literal["inspect", "apply"] = "inspect",
        settings: dict[str, bool | int | str] | None = None,
    ) -> dict[str, Any]:
        """Read the exact active worksheet or set its stock grid, zoom or display switches."""
        params: dict[str, Any] = {"doc_handle": doc_handle, "action": action}
        if settings is not None:
            params["settings"] = settings
        return self.call("worksheet_display", params)

    def worksheet_region_selection(
        self, doc_handle: int, mode: Literal["replace", "add", "remove", "all", "clear"], *,
        action: Literal["inspect", "apply"] = "inspect",
        rectangle: list[float] | None = None, expected_selected_graphic_ids: list[int] | None = None,
        expected_hit_graphic_ids: list[int] | None = None,
    ) -> dict[str, Any]:
        """Inspect or apply a frame-based selection on the exact original worksheet."""
        options = {
            "rectangle": rectangle, "expected_selected_graphic_ids": expected_selected_graphic_ids,
            "expected_hit_graphic_ids": expected_hit_graphic_ids,
        }
        params: dict[str, Any] = {"doc_handle": doc_handle, "action": action, "mode": mode}
        params.update((key, value) for key, value in options.items() if value is not None)
        return self.call("worksheet_region_selection", params)

    def native_window_layout(
        self, action: Literal[
            "inspect", "arrange_in_front", "center_current", "center_documents", "center_panels",
            "minimize_current", "minimize_worksheets", "minimize_diagrams", "minimize_documents",
            "minimize_selected", "bring_to_front",
        ] = "inspect", *, window_numbers: list[int] | None = None, expected_key_window_number: int | None = None,
    ) -> dict[str, Any]:
        """Read or perform a fixed original editor window-management action."""
        params: dict[str, Any] = {"action": action}
        if window_numbers is not None:
            params["window_numbers"] = window_numbers
        if expected_key_window_number is not None:
            params["expected_key_window_number"] = expected_key_window_number
        return self.call("native_window_layout", params)

    def native_plot_delay_station_filter(
        self, action: Literal["list", "add", "sort", "delete", "clear"] = "list", *,
        station_signs: list[str] | None = None, rows: list[dict[str, int | str]] | None = None,
        probe_station_signs: list[str] | None = None,
    ) -> dict[str, Any]:
        """Use the original Inspector's station-sign filter for delay output plots."""
        params: dict[str, Any] = {"action": action}
        options = {"station_signs": station_signs, "rows": rows, "probe_station_signs": probe_station_signs}
        params.update((key, value) for key, value in options.items() if value is not None)
        return self.call("native_plot_delay_station_filter", params)

    def native_ott_delay_groups(
        self, source_path: str | Path, source_sha256: str, timetable_sha256: str, *,
        action: Literal["inspect", "configure"] = "inspect", enabled_groups: list[str] | None = None,
        confirm_profile_write: bool | None = None,
    ) -> dict[str, Any]:
        """Review or explicitly configure original OTT delay groups for the current timetable."""
        params: dict[str, Any] = {
            "action": action, "source_path": str(Path(source_path)), "source_sha256": source_sha256,
            "timetable_sha256": timetable_sha256,
        }
        if enabled_groups is not None:
            params["enabled_groups"] = enabled_groups
        if confirm_profile_write is not None:
            params["confirm_profile_write"] = confirm_profile_write
        return self.call("native_ott_delay_groups", params)

    def native_document_batch(
        self, action: Literal["inspect_directory", "open_directory", "inspect_recent", "open_recent"], *,
        directory: str | Path | None = None, members: list[dict[str, str | None]] | None = None,
    ) -> dict[str, Any]:
        """Review or apply an exact ordered OpenTrack directory or recent-document plan."""
        params: dict[str, Any] = {"action": action}
        if directory is not None:
            params["directory"] = str(Path(directory))
        if members is not None:
            params["members"] = members
        return self.call("native_document_batch", params)

    def merge_native_rws_route(
        self, doc_handle: int, route_name: str, array_id: int, end_ids: list[int], edge_ids: list[int],
        rws_route: dict[str, Any], rws_links: list[dict[str, Any]], source_sha256: str,
    ) -> dict[str, Any]:
        """Apply the stock RWS merge to one exactly reviewed Route in an isolated worksheet."""
        return self.call("merge_native_rws_route", {
            "doc_handle": doc_handle, "route_name": route_name, "array_id": array_id,
            "end_ids": end_ids, "edge_ids": edge_ids, "rws_route": rws_route,
            "rws_links": rws_links, "source_sha256": source_sha256,
        })

    def live_worksheet_session(
        self, action: Literal[
            "adopt_untitled", "inspect", "save", "edit_edge_length_candidate", "edit_edge_profile_candidate",
        ], *,
        doc_handle: int | None = None, window_number: int | None = None,
        expected_title: str | None = None, expected_dirty: bool | None = None,
        expected_live_sha256: str | None = None, source_sha256: str | None = None,
        target_path: str | Path | None = None,
        edge_id: int | None = None, expected_end_ids: list[int] | None = None,
        before_length_m: int | None = None, after_length_m: int | None = None,
        before_profile: dict[str, int | float | bool | str | None] | None = None,
        after_profile: dict[str, int | float | bool | str | None] | None = None,
    ) -> dict[str, Any]:
        """Continue a bridge-owned worksheet and save an isolated candidate from its live state."""
        params: dict[str, Any] = {"action": action}
        values = {
            "doc_handle": doc_handle, "window_number": window_number, "expected_title": expected_title,
            "expected_dirty": expected_dirty, "expected_live_sha256": expected_live_sha256,
            "source_sha256": source_sha256, "edge_id": edge_id, "expected_end_ids": expected_end_ids,
            "before_length_m": before_length_m, "after_length_m": after_length_m,
            "before_profile": before_profile, "after_profile": after_profile,
        }
        params.update((key, value) for key, value in values.items() if value is not None)
        if target_path is not None:
            params["target_path"] = str(Path(target_path))
        return self.call("live_worksheet_session", params)

    def native_otml_export(
        self, action: Literal["inspect", "start", "status"], *,
        doc_handle: int | None = None, source_sha256: str | None = None,
        target_path: str | Path | None = None, job_id: int | None = None,
        documents: list[dict[str, Any]] | None = None,
        stations_sha256: str | None = None, stations_live_archive_sha256: str | None = None,
        panel_decision: Literal["save", "cancel"] | None = None,
    ) -> dict[str, Any]:
        """Bind the stock OTML input scope, start its save panel, or poll the job."""
        params: dict[str, Any] = {"action": action}
        values = {
            "doc_handle": doc_handle, "source_sha256": source_sha256, "job_id": job_id,
            "documents": documents, "stations_sha256": stations_sha256,
            "stations_live_archive_sha256": stations_live_archive_sha256,
            "panel_decision": panel_decision,
        }
        params.update((key, value) for key, value in values.items() if value is not None)
        if target_path is not None:
            params["target_path"] = str(Path(target_path))
        return self.call("native_otml_export", params)

    def native_netvisio_export(
        self, action: Literal["start", "status"], *,
        doc_handle: int | None = None, source_sha256: str | None = None, station_sha256: str | None = None,
        target_path: str | Path | None = None, coordinate_mode: Literal["grid", "geographic"] | None = None,
        job_id: int | None = None,
        panel_decision: Literal["save", "cancel"] | None = None,
        documents: list[dict[str, Any]] | None = None,
    ) -> dict[str, Any]:
        """Export the bound worksheet set and its Stations catalog with stock Netvisio."""
        params: dict[str, Any] = {"action": action}
        values = {
            "doc_handle": doc_handle, "source_sha256": source_sha256, "station_sha256": station_sha256,
            "coordinate_mode": coordinate_mode, "job_id": job_id, "panel_decision": panel_decision,
            "documents": documents,
        }
        params.update((key, value) for key, value in values.items() if value is not None)
        if target_path is not None:
            params["target_path"] = str(Path(target_path))
        return self.call("native_netvisio_export", params)

    def native_treno_course_import(
        self, action: Literal["start", "start_combined", "status"], *,
        source_path: str | Path | None = None, source_sha256: str | None = None,
        courses_sha256: str | None = None, courses_live_archive_sha256: str | None = None,
        timetable_sha256: str | None = None, timetable_live_archive_sha256: str | None = None,
        target_path: str | Path | None = None, target_directory: str | Path | None = None,
        job_id: int | None = None, confirmation: Literal["keep_existing"] | None = None,
    ) -> dict[str, Any]:
        """Use the original import with optional affirmative retention of existing courses."""
        if (action == "start_combined" and (target_directory is None or target_path is not None)
                or action != "start_combined" and target_directory is not None):
            raise ValueError("A combined Treno import requires a fresh paired-output directory")
        if confirmation is not None and (action not in {"start", "start_combined"} or confirmation != "keep_existing"):
            raise ValueError("The keep-existing confirmation requires an original Course import action")
        params: dict[str, Any] = {"action": action}
        bindings = {
            "source_sha256": source_sha256, "courses_sha256": courses_sha256,
            "courses_live_archive_sha256": courses_live_archive_sha256, "timetable_sha256": timetable_sha256,
            "timetable_live_archive_sha256": timetable_live_archive_sha256, "job_id": job_id,
            "confirmation": confirmation,
        }
        params.update((key, value) for key, value in bindings.items() if value is not None)
        files = {"source_path": source_path, "target_path": target_path, "target_directory": target_directory}
        params.update((key, str(Path(value))) for key, value in files.items() if value is not None)
        return self.call("native_treno_course_import", params)

    def native_trafit_courses_export(
        self, action: Literal["inspect", "start", "status"], *,
        courses_sha256: str | None = None, courses_live_archive_sha256: str | None = None,
        timetable_sha256: str | None = None, timetable_live_archive_sha256: str | None = None,
        target_path: str | Path | None = None, job_id: int | None = None,
        panel_decision: Literal["save", "cancel"] | None = None,
    ) -> dict[str, Any]:
        """Use the stock trafIT Course writer and its original Save dialog."""
        params: dict[str, Any] = {"action": action}
        if panel_decision is not None:
            if action != "start" or panel_decision not in {"save", "cancel"}:
                raise ValueError("A panel decision requires the original save action")
            params["panel_decision"] = panel_decision
        bindings = {
            "courses_sha256": courses_sha256, "courses_live_archive_sha256": courses_live_archive_sha256,
            "timetable_sha256": timetable_sha256, "timetable_live_archive_sha256": timetable_live_archive_sha256,
            "job_id": job_id,
        }
        params.update((key, value) for key, value in bindings.items() if value is not None)
        if target_path is not None:
            params["target_path"] = str(Path(target_path))
        return self.call("native_trafit_courses_export", params)

    def native_trafit_network_export(
        self, action: Literal["start", "status"], *, doc_handle: int | None = None,
        source_sha256: str | None = None, target_path: str | Path | None = None,
        job_id: int | None = None, panel_decision: Literal["save", "cancel"] | None = None,
        documents: list[dict[str, int | str]] | None = None,
    ) -> dict[str, Any]:
        """Export one local worksheet or an exact ordered set of open worksheets using the original trafIT panel."""
        if (action == "status" and job_id is not None and panel_decision is None
                and all(item is None for item in (doc_handle, source_sha256, target_path, documents))):
            return self.call("native_trafit_network_export", {"action": action, "job_id": job_id})
        local = doc_handle is not None and source_sha256 is not None and documents is None
        network = bool(documents) and doc_handle is None and source_sha256 is None
        if action != "start" or job_id is not None or target_path is None or not (local or network):
            raise ValueError("Provide one worksheet and hash or the ordered worksheet bindings with a target, or query the job ID")
        params: dict[str, Any] = {"action": action, "target_path": str(Path(target_path))}
        if local:
            params.update(doc_handle=doc_handle, source_sha256=source_sha256)
        else:
            params["documents"] = documents
        if panel_decision is not None:
            if panel_decision not in {"save", "cancel"}:
                raise ValueError("Use save or cancel for the original save panel")
            params["panel_decision"] = panel_decision
        return self.call("native_trafit_network_export", params)

    def native_treno_bundle_export(
        self, action: Literal["inspect", "start", "status"], *,
        documents: list[dict[str, int | str]] | None = None,
        target_path: str | Path | None = None,
        courses_sha256: str | None = None, courses_live_archive_sha256: str | None = None,
        timetable_sha256: str | None = None, timetable_live_archive_sha256: str | None = None,
        dest_sha256: str | None = None, dest_live_archive_sha256: str | None = None,
        job_id: int | None = None,
        panel_decision: Literal["save", "cancel"] | None = None,
    ) -> dict[str, Any]:
        """Run stock Export all Treno-Data and check the same original XML."""
        params: dict[str, Any] = {"action": action}
        if panel_decision is not None:
            if action != "start" or panel_decision not in {"save", "cancel"}:
                raise ValueError("A panel decision requires the original save action")
            params["panel_decision"] = panel_decision
        if target_path is not None:
            params["target_path"] = str(Path(target_path))
        for key, value in (
            ("documents", documents), ("courses_sha256", courses_sha256),
            ("courses_live_archive_sha256", courses_live_archive_sha256),
            ("timetable_sha256", timetable_sha256), ("timetable_live_archive_sha256", timetable_live_archive_sha256),
            ("dest_sha256", dest_sha256), ("dest_live_archive_sha256", dest_live_archive_sha256), ("job_id", job_id),
        ):
            if value is not None:
                params[key] = value
        return self.call("native_treno_bundle_export", params)

    def native_treno_network_export(
        self, documents: list[dict[str, int | str]], target_path: str | Path,
    ) -> dict[str, Any]:
        """Export the original Treno Itinerary and Path metadata for the exact open worksheets."""
        return self.call("native_treno_network_export", {
            "documents": documents,
            "target_path": str(Path(target_path)),
        })

    def native_treno_network_import(
        self, doc_handle: int, *, xml_path: str | Path, xml_sha256: str,
        source_worksheet_path: str | Path, source_worksheet_sha256: str,
        source_dest_path: str | Path, source_dest_sha256: str, candidate_dest_path: str | Path,
        companion_worksheet: dict[str, Any] | None = None,
        worksheet_dependencies: dict[str, Any] | None = None,
        itinerary_conflicts: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        """Import reviewed Treno Itineraries into an open worksheet and its bound Dest candidate."""
        if companion_worksheet is not None and worksheet_dependencies is not None:
            raise ValueError("Specify either one companion or a complete dependency list")
        params: dict[str, Any] = {
            "doc_handle": doc_handle,
            "xml_path": str(Path(xml_path)),
            "xml_sha256": xml_sha256,
            "source_worksheet_path": str(Path(source_worksheet_path)),
            "source_worksheet_sha256": source_worksheet_sha256,
            "source_dest_path": str(Path(source_dest_path)),
            "source_dest_sha256": source_dest_sha256,
            "candidate_dest_path": str(Path(candidate_dest_path)),
        }
        if companion_worksheet is not None:
            params["companion_worksheet"] = companion_worksheet
        if worksheet_dependencies is not None:
            params["worksheet_dependencies"] = worksheet_dependencies
        if itinerary_conflicts is not None:
            params["itinerary_conflicts"] = itinerary_conflicts
        return self.call("native_treno_network_import", params)

    def native_trafit_network_import(
        self, doc_handle: int, *, xml_path: str | Path, xml_sha256: str,
        source_worksheet_path: str | Path, source_worksheet_sha256: str,
        source_dest_path: str | Path, source_dest_sha256: str, candidate_dest_path: str | Path,
        worksheet_dependencies: dict[str, Any] | None = None,
        itinerary_conflicts: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        """Run the stock trafIT Path and Itinerary passes in an exact isolated workspace."""
        params: dict[str, Any] = {
            "doc_handle": doc_handle,
            "xml_path": str(Path(xml_path)),
            "xml_sha256": xml_sha256,
            "source_worksheet_path": str(Path(source_worksheet_path)),
            "source_worksheet_sha256": source_worksheet_sha256,
            "source_dest_path": str(Path(source_dest_path)),
            "source_dest_sha256": source_dest_sha256,
            "candidate_dest_path": str(Path(candidate_dest_path)),
        }
        if worksheet_dependencies is not None:
            params["worksheet_dependencies"] = worksheet_dependencies
        if itinerary_conflicts is not None:
            params["itinerary_conflicts"] = itinerary_conflicts
        return self.call("native_trafit_network_import", params)

    def native_partner_mode_status(self, *, check_rtse_otd_startup: bool = False) -> dict[str, Any]:
        """Read the authorized original process's local integration modes and flags."""
        return self.call("native_partner_mode_status", {"check_rtse_otd_startup": True} if check_rtse_otd_startup else {})

    def native_puls_panels(
        self, action: Literal["settings", "control", "inspect", "close"] = "inspect",
    ) -> dict[str, Any]:
        """Open, inspect, or close the original PULS panels in a read-only inspection session."""
        return self.call("native_puls_panels", {"action": action})

    def native_delete_with_shift(
        self,
        doc_handle: int,
        expected_selected_ids: list[int],
        action: Literal["inspect", "apply"] = "inspect",
    ) -> dict[str, Any]:
        """Inspect or invoke stock OTDocView.deleteWithShift: on a paired non-connector double vertex."""
        return self.call(
            "native_delete_with_shift",
            {
                "doc_handle": doc_handle,
                "action": action,
                "expected_selected_ids": expected_selected_ids,
            },
        )

    def native_live_document_edit(
        self,
        *,
        family: Literal["depot", "simulation_network"],
        action: Literal["add_engine", "set_comment"],
        expected_title: str,
        expected_path: str,
        expected_dirty: bool,
        window_number: int | None = None,
        engine_name: str | None = None,
        index: int | None = None,
        comment: str | None = None,
    ) -> dict[str, Any]:
        """Edit an open OTEngineDocument (.depot) or OTSimDocument (.otsimnet) through stock selectors."""
        params: dict[str, Any] = {
            "family": family,
            "action": action,
            "expected_title": expected_title,
            "expected_path": expected_path,
            "expected_dirty": expected_dirty,
        }
        if family == "depot":
            if window_number is None:
                raise ValueError("depot edits require window_number")
            params["window_number"] = window_number
            if engine_name is not None:
                params["engine_name"] = engine_name
        else:
            if index is None or comment is None:
                raise ValueError("simulation_network edits require index and comment")
            params["index"] = index
            params["comment"] = comment
        return self.call("native_live_document_edit", params)

    def open_gmodel_document(self, source_path: str | Path, source_sha256: str) -> dict[str, Any]:
        """Open an exact original GModel in a fresh owned editing session."""
        return self.call("open_gmodel_document", {
            "source_path": str(Path(source_path)), "source_sha256": source_sha256,
        })

    def native_itinerary_documents(
        self, action: Literal["inspect", "show_first", "show_last", "open_first", "open_all"] = "inspect", *,
        selection_sha256: str | None = None, target_path: str | Path | None = None,
        target_sha256: str | None = None, plan: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        """Bind the stock Itinerary selection and use approved worksheet targets."""
        if action == "inspect":
            if any(value is not None for value in (selection_sha256, target_path, target_sha256, plan)):
                raise ValueError("Inspect only needs an action")
            return self.call("native_itinerary_documents", {"action": action})
        if selection_sha256 is None:
            raise ValueError("An Itinerary action requires the reviewed live selection")
        if action == "open_all":
            if plan is None or target_path is not None or target_sha256 is not None:
                raise ValueError("Open all requires the reviewed ordered worksheet closure")
            return self.call("native_itinerary_documents", {
                "action": action, "selection_sha256": selection_sha256, "plan": plan,
            })
        if target_path is None or target_sha256 is None or plan is not None:
            raise ValueError("A single worksheet action requires its exact path and SHA-256")
        return self.call("native_itinerary_documents", {
            "action": action, "selection_sha256": selection_sha256,
            "target_path": str(Path(target_path)), "target_sha256": target_sha256,
        })

    def native_conflict_categories(
        self, action: Literal["inspect", "bind", "select", "move_up", "move_down", "set_color"] = "inspect", *,
        selected_index: int | None = None, expected_name: str | None = None,
        expected_category_type: int | None = None, expected_categories_sha256: str | None = None,
        rgb: tuple[int, int, int] | None = None,
        source_path: str | Path | None = None, source_sha256: str | None = None,
    ) -> dict[str, Any]:
        """Review the active stock Preferences table or change its exact selected category."""
        params: dict[str, Any] = {"action": action}
        values = {
            "selected_index": selected_index, "expected_name": expected_name,
            "expected_category_type": expected_category_type,
            "expected_categories_sha256": expected_categories_sha256,
        }
        if source_path is not None or source_sha256 is not None or action in ("bind", "select"):
            if source_path is None or source_sha256 is None:
                raise ValueError("Background Preferences operations require the exact TrainFile path and SHA-256")
            params.update(source_path=str(Path(source_path)), source_sha256=source_sha256)
        if action in ("inspect", "bind"):
            if rgb is not None or any(value is not None for value in values.values()):
                raise ValueError("Inspect and bind do not take selection or color fields")
        else:
            if any(value is None for value in values.values()) or (rgb is not None) != (action == "set_color"):
                raise ValueError("A conflict category mutation requires the exact live row and reviewed table digest")
            params.update(values)
            if rgb is not None:
                params["rgb"] = list(rgb)
        return self.call("native_conflict_categories", params)

    def native_rtse_otd_export(
        self, action: Literal["start", "status"], *, format: Literal["rtse", "otd"] | None = None,
        doc_handle: int | None = None, source_sha256: str | None = None,
        target_path: str | Path | None = None, job_id: int | None = None,
        documents: list[dict[str, int | str]] | None = None,
    ) -> dict[str, Any]:
        """Reserve the matching original save panel or check its output."""
        fields = (format, doc_handle, source_sha256, target_path)
        if action == "status" and job_id is not None and documents is None and all(item is None for item in fields):
            return self.call("native_rtse_otd_export", {"action": action, "job_id": job_id})
        if action != "start" or job_id is not None or any(item is None for item in fields):
            raise ValueError("Provide the approved format, active worksheet and target, or the exact export job ID")
        params: dict[str, Any] = {
            "action": action, "format": format, "doc_handle": doc_handle,
            "source_sha256": source_sha256, "target_path": str(Path(target_path)),
        }
        if documents is not None:
            params["documents"] = documents
        return self.call("native_rtse_otd_export", params)

    def native_treno_courses(
        self, action: Literal["inspect", "export"] = "inspect", *,
        courses_sha256: str | None = None, courses_live_archive_sha256: str | None = None,
        timetable_sha256: str | None = None, timetable_live_archive_sha256: str | None = None,
        output_path: str | Path | None = None,
    ) -> dict[str, Any]:
        """Inspect the live catalogs or export their Courses with the original Treno writer."""
        params: dict[str, Any] = {"action": action}
        bindings = {
            "courses_sha256": courses_sha256,
            "courses_live_archive_sha256": courses_live_archive_sha256,
            "timetable_sha256": timetable_sha256,
            "timetable_live_archive_sha256": timetable_live_archive_sha256,
        }
        params.update((key, value) for key, value in bindings.items() if value is not None)
        if output_path is not None:
            params["output_path"] = str(Path(output_path))
        return self.call("native_treno_courses", params)

    def native_worksheet_clipboard(
        self, action: Literal["copy", "copy_closed_route", "copy_closed_routes", "cut", "cut_closed",
                             "paste_text", "paste_closed"], doc_handle: int,
        expected_selection_ids: list[int],
        expected_dirty: bool, *, clipboard_sha256: str | None = None, source_sha256: str | None = None,
        x: float | None = None, y: float | None = None, dx: float | None = None, dy: float | None = None,
        expected_local_route: dict[str, Any] | None = None,
        expected_local_routes: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        """Copy or cut the reviewed native selection, or paste its privately retained content."""
        if (action == "copy_closed_route") != (expected_local_route is not None):
            raise ValueError("Confirm one local Route only for a closed Route copy")
        if (action == "copy_closed_routes") != (expected_local_routes is not None):
            raise ValueError("Confirm the complete local Route group only for a grouped closed Route copy")
        params: dict[str, Any] = {
            "action": action, "doc_handle": doc_handle, "expected_selection_ids": expected_selection_ids,
            "expected_dirty": expected_dirty,
        }
        options = {
            "clipboard_sha256": clipboard_sha256, "source_sha256": source_sha256,
            "x": x, "y": y, "dx": dx, "dy": dy,
            "expected_local_route": expected_local_route, "expected_local_routes": expected_local_routes,
        }
        params.update((key, value) for key, value in options.items() if value is not None)
        return self.call("native_worksheet_clipboard", params)

    def start_cut_closed_route(
        self, doc_handle: int, expected_selection_ids: list[int], expected_local_route: dict[str, Any],
        source_sha256: str, clipboard_sha256: str, *, allow_native_cut: Literal[True],
    ) -> dict[str, Any]:
        """Present the original Cut confirmation for a clean, previously copied closed Route."""
        if allow_native_cut is not True:
            raise ValueError("Explicit permission is required for the native Cut operation")
        return self.call("native_worksheet_clipboard", {
            "action": "start_cut_closed_route",
            "doc_handle": doc_handle,
            "expected_selection_ids": expected_selection_ids,
            "expected_dirty": False,
            "expected_local_route": expected_local_route,
            "source_sha256": source_sha256,
            "clipboard_sha256": clipboard_sha256,
            "allow_native_cut": allow_native_cut,
        })

    def start_cut_closed_routes(
        self, doc_handle: int, expected_selection_ids: list[int], expected_local_routes: dict[str, Any],
        source_sha256: str, clipboard_sha256: str, *, allow_native_cut: Literal[True],
    ) -> dict[str, Any]:
        """Present the original Cut confirmation for a clean, previously copied closed Route group."""
        if allow_native_cut is not True:
            raise ValueError("Explicit permission is required for the native Cut operation")
        return self.call("native_worksheet_clipboard", {
            "action": "start_cut_closed_routes",
            "doc_handle": doc_handle,
            "expected_selection_ids": expected_selection_ids,
            "expected_dirty": False,
            "expected_local_routes": expected_local_routes,
            "source_sha256": source_sha256,
            "clipboard_sha256": clipboard_sha256,
            "allow_native_cut": allow_native_cut,
        })

    @staticmethod
    def verify_closed_route_paste_archive(archive_path: str | Path, paste_receipt: dict[str, Any]) -> dict[str, Any]:
        """Independently decode an original Save As against the private route paste receipt."""
        from .clipboard_verify import verify_closed_route_paste_archive
        return verify_closed_route_paste_archive(archive_path, paste_receipt)

    @staticmethod
    def verify_closed_overlap_cut_archives(
        original_source: str | Path, cut_receipt: dict[str, Any], *,
        source_after: str | Path | None = None, paste_target: str | Path | None = None,
        paste_receipt: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        """Verify native Cut and private Paste in fresh archives, or confirm the preserved source."""
        from .clipboard_verify import verify_closed_overlap_cut_archives
        return verify_closed_overlap_cut_archives(
            original_source, cut_receipt, source_after=source_after, paste_target=paste_target,
            paste_receipt=paste_receipt,
        )

    @staticmethod
    def verify_closed_route_cut_archives(
        original_source: str | Path, cut_receipt: dict[str, Any], *,
        source_after: str | Path | None = None, paste_target: str | Path | None = None,
        paste_receipt: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        """Verify the saved ordinary Path or named Overlap Cut and private Paste graphs."""
        from .clipboard_verify import verify_closed_route_cut_archives
        return verify_closed_route_cut_archives(
            original_source, cut_receipt, source_after=source_after, paste_target=paste_target,
            paste_receipt=paste_receipt,
        )

    def cut_closed_route_status(self, job_id: int) -> dict[str, Any]:
        """Read the status of the original Cut and its live worksheet checks."""
        return self.call("native_worksheet_clipboard", {"action": "cut_closed_route_status", "job_id": job_id})

    def export_native_worksheet_selection(
        self, doc_handle: int, expected_selection_ids: list[int], expected_dirty: bool,
        format: Literal["eps", "tiff"], target_path: str | Path,
    ) -> dict[str, Any]:
        """Use the stock renderer to export the exact active selection's bounding rectangle."""
        return self.call("export_native_worksheet_selection", {
            "doc_handle": doc_handle,
            "expected_selection_ids": expected_selection_ids,
            "expected_dirty": expected_dirty,
            "format": format,
            "target_path": str(Path(target_path)),
        })

    def native_movement_table(
        self, doc_handle: int, kind: Literal["routes", "shuntings_overlaps"],
        action: Literal["open", "inspect", "apply", "accept", "cancel"], *,
        expected_selected_graphic_ids: list[int] | None = None, rows: list[dict[str, int | str]] | None = None,
        changes: dict[str, int | float | bool | str] | None = None,
    ) -> dict[str, Any]:
        """Open and use a stock bulk-movement panel in the owned editor."""
        params: dict[str, Any] = {"doc_handle": doc_handle, "kind": kind, "action": action}
        options = {
            "expected_selected_graphic_ids": expected_selected_graphic_ids, "rows": rows, "changes": changes,
        }
        params.update((key, value) for key, value in options.items() if value is not None)
        return self.call("native_movement_table", params)

    def native_preferences_session(
        self, action: Literal["inspect", "rebind", "import", "export", "export_result"] = "inspect", *,
        directory: str | Path | None = None, catalogs: list[dict[str, str]] | None = None,
        source_path: str | Path | None = None, source_sha256: str | None = None,
        output_path: str | Path | None = None, export_id: int | None = None,
        project_effects: dict[str, Any] | None = None,
        panel_decision: Literal["save", "cancel"] | None = None,
    ) -> dict[str, Any]:
        """Inspect original preferences, rebind six catalogs, or coordinate its native import and export."""
        params: dict[str, Any] = {"action": action}
        files = {"directory": directory, "source_path": source_path, "output_path": output_path}
        params.update((key, str(Path(value))) for key, value in files.items() if value is not None)
        options = {"catalogs": catalogs, "source_sha256": source_sha256, "export_id": export_id,
                   "project_effects": project_effects, "panel_decision": panel_decision}
        params.update((key, value) for key, value in options.items() if value is not None)
        return self.call("native_preferences_session", params)

    def close_document(self, doc_handle: int) -> dict[str, Any]:
        return self.call("close_document", {"doc_handle": int(doc_handle)})

    def save_as(self, doc_handle: int, target_path: str | Path) -> dict[str, Any]:
        target = Path(target_path)
        if target.exists():
            raise BridgeError(
                "PATH_POLICY_REJECTED",
                f"save_as refuses to overwrite existing file: {target}",
            )
        return self.call("save_as", {"doc_handle": int(doc_handle), "target_path": str(target)})

    def locate_worksheet_graphics(
        self, doc_handle: int, graphic_ids: list[int] | None = None, *,
        instrument_id: int | None = None, clear: bool = False,
    ) -> dict[str, Any]:
        """Locate exact IDs or an instrument's Ends in the original owned worksheet."""
        if sum((graphic_ids is not None, instrument_id is not None, clear)) != 1:
            raise ValueError("Select graphic_ids, instrument_id or clear")
        params = {"doc_handle": doc_handle}
        if graphic_ids is not None:
            params.update(action="locate", graphic_ids=graphic_ids)
        elif instrument_id is not None:
            params.update(action="instrument", instrument_id=instrument_id)
        else:
            params["action"] = "clear"
        return self.call("locate_worksheet_graphics", params)

    def snapshot_graph(
        self, doc_handle: int, *, include_edge_name_presence: bool = False, include_edge_attributes: bool = False,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle)}
        if include_edge_name_presence:
            params["include_edge_name_presence"] = True
        if include_edge_attributes:
            params["include_edge_attributes"] = True
        return self.call("snapshot_graph", params)

    # --- Phase 2: Native Infrastructure & Throat Editing ---

    def create_double_vertex(
        self,
        doc_handle: int,
        x: float,
        y: float,
        *,
        orientation: str = "horizontal",
        station_end_type: int = 1,
        vertex_name: str | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {
            "doc_handle": int(doc_handle),
            "x": float(x),
            "y": float(y),
            "orientation": orientation,
            "station_end_type": int(station_end_type),
        }
        if vertex_name is not None:
            params["vertex_name"] = vertex_name
        return self.call("create_double_vertex", params)

    def create_edge(
        self,
        doc_handle: int,
        end1_id: int,
        end2_id: int,
        *,
        length: int | None = None,
        gradient: float | None = None,
        radius: float | None = None,
        track_name: str | None = None,
        line_name: str | None = None,
        equal_speed: bool | None = None,
        speeds: list[dict[str, int]] | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {
            "doc_handle": int(doc_handle),
            "end1_id": int(end1_id),
            "end2_id": int(end2_id),
        }
        if length is not None:
            params["length"] = int(length)
        if gradient is not None:
            params["gradient"] = float(gradient)
        if radius is not None:
            params["radius"] = float(radius)
        if track_name is not None:
            params["track_name"] = track_name
        if line_name is not None:
            params["line_name"] = line_name
        if equal_speed is not None:
            params["equal_speed"] = bool(equal_speed)
        if speeds is not None:
            params["speeds"] = speeds
        return self.call("create_edge", params)

    def set_edge_attrs(
        self,
        doc_handle: int,
        edge_id: int,
        *,
        length: int | None = None,
        gradient: float | None = None,
        radius: float | None = None,
        track_name: str | None = None,
        line_name: str | None = None,
        equal_speed: bool | None = None,
        speeds: list[dict[str, int]] | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle), "edge_id": int(edge_id)}
        if length is not None:
            params["length"] = int(length)
        if gradient is not None:
            params["gradient"] = float(gradient)
        if radius is not None:
            params["radius"] = float(radius)
        if track_name is not None:
            params["track_name"] = track_name
        if line_name is not None:
            params["line_name"] = line_name
        if equal_speed is not None:
            params["equal_speed"] = bool(equal_speed)
        if speeds is not None:
            params["speeds"] = speeds
        return self.call("set_edge_attrs", params)

    def set_end_attrs(
        self,
        doc_handle: int,
        end_id: int,
        *,
        vertex_name: str | None = None,
        station_end_type: int | None = None,
        switch_time_s: float | None = None,
        switch_default_position: int | None = None,
        has_insulated_joint: bool | None = None,
        has_axle_counter: bool | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle), "end_id": int(end_id)}
        if vertex_name is not None:
            params["vertex_name"] = vertex_name
        if station_end_type is not None:
            params["station_end_type"] = int(station_end_type)
        if switch_time_s is not None:
            params["switch_time_s"] = float(switch_time_s)
        if switch_default_position is not None:
            params["switch_default_position"] = int(switch_default_position)
        if has_insulated_joint is not None:
            params["has_insulated_joint"] = bool(has_insulated_joint)
        if has_axle_counter is not None:
            params["has_axle_counter"] = bool(has_axle_counter)
        return self.call("set_end_attrs", params)

    def merge_elements(self, doc_handle: int, edge_ids: list[int]) -> dict[str, Any]:
        return self.call("merge_elements", {"doc_handle": int(doc_handle), "edge_ids": [int(e) for e in edge_ids]})

    def reset_elements(
        self,
        doc_handle: int,
        *,
        element_ids: list[int] | None = None,
        edge_ids: list[int] | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle)}
        if element_ids is not None:
            params["element_ids"] = [int(x) for x in element_ids]
        if edge_ids is not None:
            params["edge_ids"] = [int(x) for x in edge_ids]
        return self.call("reset_elements", params)

    def set_exclusion_link(
        self,
        doc_handle: int,
        source_edge_id: int,
        target_edge_id: int | None = None,
        *,
        clear_incoming: bool = False,
    ) -> dict[str, Any]:
        return self.call(
            "set_exclusion_link",
            {
                "doc_handle": int(doc_handle),
                "source_edge_id": int(source_edge_id),
                "target_edge_id": None if target_edge_id is None else int(target_edge_id),
                "clear_incoming": bool(clear_incoming),
            },
        )

    def release_group_detectors(
        self, doc_handle: int, action: Literal[
            "place_insulated_joints", "place_axle_counters", "derive_from_detectors",
        ], *, expected_selected_graphic_ids: list[int],
    ) -> dict[str, Any]:
        """Invoke the stock bulk detector/release-group command on the exact native selection."""
        return self.call("release_group_detectors", {
            "doc_handle": int(doc_handle), "action": action,
            "expected_selected_graphic_ids": [int(item) for item in expected_selected_graphic_ids],
        })

    def delete_graphic(
        self,
        doc_handle: int,
        *,
        graphic_id: int | None = None,
        graphic_ids: list[int] | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle)}
        if graphic_id is not None:
            params["graphic_id"] = int(graphic_id)
        elif graphic_ids is not None:
            params["graphic_ids"] = [int(x) for x in graphic_ids]
        return self.call("delete_graphic", params)

    # --- Phase 3: Native Route Search ---

    def search_and_fetch_routes(self, doc_handle: int, end_ids: list[int] | None = None) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle)}
        if end_ids is not None:
            params["end_ids"] = [int(x) for x in end_ids]
        return self.call("search_and_fetch_routes", params)

    def configure_signal_stop_breakpoint(self, threshold_s: float | None, *, start: bool = False) -> dict[str, Any]:
        """Apply the stock signal-stop pause threshold, or disable it with None."""
        return self.call("signal_stop_breakpoint", {"threshold_s": threshold_s, "start": start})

    def signal_stop_breakpoint_status(self) -> dict[str, Any]:
        """Read the stock GUI simulation state without changing the breakpoint."""
        return self.call("signal_stop_breakpoint")

    def manual_edge_state(
        self, document_path: str | Path, edge_id: int, element_id: int, *,
        action: Literal["inspect", "advance", "occupy", "release"] = "inspect",
        expected_state: str | None = None,
    ) -> dict[str, Any]:
        """Inspect the Edge, or invoke one guarded native User track transition."""
        params = {"document_path": str(document_path), "edge_id": edge_id,
                  "element_id": element_id, "action": action}
        if expected_state is not None:
            params["expected_state"] = expected_state
        return self.call("manual_edge_state", params)

    def manual_signal_state(
        self, document_path: str | Path, signal_id: int, *, expected_allows_passing: bool | None = None,
    ) -> dict[str, Any]:
        """Read or toggle the stock Signal Inspector permission on a main signal."""
        params = {"document_path": str(document_path), "signal_id": signal_id}
        if expected_allows_passing is not None:
            params["expected_allows_passing"] = expected_allows_passing
        return self.call("manual_signal_state", params)

    def manual_turnout_position(
        self, document_path: str | Path, end_id: int, *, expected_position: int | None = None,
    ) -> dict[str, Any]:
        """Read or switch the current turnout position at a facing End."""
        params = {"document_path": str(document_path), "end_id": end_id}
        if expected_position is not None:
            params["expected_position"] = expected_position
        return self.call("manual_turnout_position", params)

    def switch_defaults_from_actual(
        self, source_sha256: str, *, doc_handle: int | None = None,
        document_path: str | Path | None = None, apply: bool = False,
    ) -> dict[str, Any]:
        """Read all stock turnout positions or apply the stock editor command."""
        if (doc_handle is None) == (document_path is None):
            raise ValueError("Supply an editing handle or an exact paused observation worksheet path")
        if apply and document_path is not None:
            raise ValueError("Use a read-only capture while the simulation is running")
        params = {"source_sha256": source_sha256}
        if doc_handle is not None:
            params.update(doc_handle=doc_handle, apply=apply)
        else:
            params["document_path"] = str(Path(document_path))
        return self.call("switch_defaults_from_actual", params)

    def drive_sim_course(
        self, course_id: str, command: str = "read", *, target_speed_kmh: float | None = None,
        expected_request_bits: int | None = None,
    ) -> dict[str, Any]:
        """Operate the original driving requests in an owned paused GUI run."""
        params = {"course_id": course_id, "command": command}
        if target_speed_kmh is not None:
            params["target_speed_kmh"] = target_speed_kmh
        if expected_request_bits is not None:
            params["expected_request_bits"] = expected_request_bits
        return self.call("drive_sim_course", params)

    def manual_course_control(
        self, course_id: str, *, expected_external_dispatch: bool | None = None,
        expected_engine_on: bool | None = None,
    ) -> dict[str, Any]:
        """Read native Course controls or toggle exactly one selected state."""
        params: dict[str, Any] = {"course_id": course_id}
        if expected_external_dispatch is not None:
            params["expected_external_dispatch"] = expected_external_dispatch
        if expected_engine_on is not None:
            params["expected_engine_on"] = expected_engine_on
        return self.call("manual_course_control", params)

    def configure_simulation_output(self, settings: dict[str, Any]) -> dict[str, Any]:
        """Set named stock GUI output controls and read them back before Start."""
        return self.call("simulation_output_settings", settings)


    def simulation_time_ratio(self, ratio_tag: int | None = None) -> dict[str, Any]:
        """Read or change the stock menu ratio during an owned native GUI run."""
        if ratio_tag is not None and (type(ratio_tag) is not int or ratio_tag not in (
            0, 1, 2, 5, 10, 20, 30, 60, 120, 300, 600,
        )):
            raise ValueError("Use a stock playback ratio tag, with 0 for Best")
        return self.call("simulation_time_ratio", {} if ratio_tag is None else {"ratio_tag": ratio_tag})

    def course_route_dispatch(
        self, document: str | Path, course_id: str, signal_id: int, *,
        action: Literal["inspect", "set_route", "reserve_route"] = "inspect",
        route_array_name: str | None = None, expected_clock_f32_bits: int | None = None,
    ) -> dict[str, Any]:
        """Inspect or apply one stock menu command at a paused reservation front."""
        if action == "inspect":
            if route_array_name is not None or expected_clock_f32_bits is not None:
                raise ValueError("Inspection does not take a route or expected clock")
        elif (action not in ("set_route", "reserve_route") or not route_array_name
              or expected_clock_f32_bits is None):
            raise ValueError("Applying a route requires the original menu name and expected clock bits")
        params: dict[str, Any] = {
            "document": str(Path(document)), "course_id": course_id, "signal_id": signal_id, "action": action,
        }
        if action != "inspect":
            params["route_array_name"] = route_array_name
            params["expected_clock_f32_bits"] = expected_clock_f32_bits
        return self.call("course_route_dispatch", params)

    def create_native_balise(
        self, doc_handle: int, end_id: int, related_end_id: int, signal_name: str, *,
        release_speed_kmh: int = 0, release_at_balise_position: bool = False,
        distant_signal_balise: bool = True, control_all_braking_actions: bool = True,
    ) -> dict[str, Any]:
        """Attach one stock Balise to an exact vacant directional End in an isolated copy."""
        return self.call("create_native_balise", {
            "doc_handle": doc_handle, "end_id": end_id, "related_end_id": related_end_id,
            "signal_name": signal_name, "release_speed_kmh": release_speed_kmh,
            "release_at_balise_position": release_at_balise_position,
            "distant_signal_balise": distant_signal_balise,
            "control_all_braking_actions": control_all_braking_actions,
        })

    def native_timetable_display(
        self, course_id: str, *, actuals: bool | None = None,
        delay_colors: bool | None = None, track_id: bool | None = None,
        delta_load: bool | None = None, render_path: str | Path | None = None,
    ) -> dict[str, Any]:
        """Show one exact original timetable and read or update GUI display controls."""
        flags = {"actuals": actuals, "delay_colors": delay_colors,
                 "track_id": track_id, "delta_load": delta_load}
        params: dict[str, Any] = {
            "course_id": course_id, **{name: value for name, value in flags.items() if value is not None},
        }
        if render_path is not None:
            params["render_path"] = str(Path(render_path))
        return self.call("native_timetable_display", params)

    def adjust_actual_timetable(
        self, target_path: str | Path, timetable_sha256: str, *, course_id: str | None = None,
    ) -> dict[str, Any]:
        """Save planned clocks from the original completed GUI run's valid actual rows."""
        params = {"target_path": str(Path(target_path)), "timetable_sha256": timetable_sha256}
        if course_id is None:
            params["all_courses"] = True
        else:
            params["course_id"] = course_id
        return self.call("adjust_actual_timetable", params)

    def import_infraatlas_routes(
        self, doc_handle: int, source_sha256: str, routes: list[dict[str, Any]],
        mapping_signal_id: int, aspect_codes: list[str], *,
        cross_documents: list[int] | None = None,
    ) -> dict[str, Any]:
        """Import the bound standalone InfraAtlas sidecar using the original document callbacks."""
        params = {
            "doc_handle": doc_handle,
            "source_sha256": source_sha256,
            "routes": routes,
            "mapping_signal_id": mapping_signal_id,
            "aspect_codes": aspect_codes,
        }
        if cross_documents is not None:
            params["cross_documents"] = cross_documents
        return self.call("import_infraatlas_routes", params)

    def calculate_train_braking(
        self,
        train_archive: str | Path,
        depot_archive: str | Path,
        *,
        train_sha256: str,
        depot_sha256: str,
        train_name: str,
        start_speed_kmh: float,
        target_speed_kmh: float,
    ) -> dict[str, Any]:
        """Run the original calculator in a dedicated one-shot owned session."""
        return self.call("calculate_train_braking", {
            "train_archive": str(train_archive),
            "depot_archive": str(depot_archive),
            "train_sha256": train_sha256,
            "depot_sha256": depot_sha256,
            "train_name": train_name,
            "start_speed_kmh": start_speed_kmh,
            "target_speed_kmh": target_speed_kmh,
        })


    def worksheet_selection(
        self, doc_handle: int, kind: str, *,
        action: Literal["inspect", "apply"] = "inspect",
        expected_selected_graphic_ids: list[int] | None = None,
    ) -> dict[str, Any]:
        """Inspect or apply the original worksheet selection operation."""
        params: dict[str, Any] = {"doc_handle": doc_handle, "kind": kind, "action": action}
        if expected_selected_graphic_ids is not None:
            params["expected_selected_graphic_ids"] = expected_selected_graphic_ids
        return self.call("worksheet_selection", params)

    def worksheet_transform(
        self, doc_handle: int,
        kind: Literal[
            "flip_horizontal", "flip_vertical", "expand", "compress", "translate", "flip_signal_side",
            "snap_to_grid", "align_row", "align_column",
            "picture_original_size", "picture_natural_size",
        ], *,
        action: Literal["inspect", "select", "apply"] = "inspect",
        expected_selected_graphic_ids: list[int] | None = None, graphic_ids: list[int] | None = None,
        drag_from_xy: tuple[float, float] | list[float] | None = None,
        drag_to_xy: tuple[float, float] | list[float] | None = None,
    ) -> dict[str, Any]:
        """Read or edit the original selection, optionally snapping a drag in worksheet coordinates."""
        params: dict[str, Any] = {"doc_handle": doc_handle, "kind": kind, "action": action}
        if expected_selected_graphic_ids is not None:
            params["expected_selected_graphic_ids"] = expected_selected_graphic_ids
        if graphic_ids is not None:
            params["graphic_ids"] = graphic_ids
        if drag_from_xy is not None:
            params["drag_from_xy"] = drag_from_xy
        if drag_to_xy is not None:
            params["drag_to_xy"] = drag_to_xy
        return self.call("worksheet_transform", params)

    def worksheet_calculate_kilometre_points(
        self, doc_handle: int, action: Literal["inspect", "apply"] = "inspect", *,
        expected_selected_graphic_ids: list[int] | None = None,
    ) -> dict[str, Any]:
        """Run the stock worksheet kilometre calculation against the current ordered selection."""
        params: dict[str, Any] = {
            "doc_handle": doc_handle, "kind": "calculate_kilometre_points", "action": action,
        }
        if expected_selected_graphic_ids is not None:
            params["expected_selected_graphic_ids"] = expected_selected_graphic_ids
        return self.call("worksheet_transform", params)

    def worksheet_connect_selected_vertices(
        self, doc_handle: int, action: Literal["inspect", "apply"], *,
        expected_selected_graphic_ids: list[int],
        expected_edge_end_pairs: list[list[int]] | None = None,
        expected_element_merges: list[list[int]] | None = None,
    ) -> dict[str, Any]:
        """Review or run native Connect Selected Vertices against the exact ordered worksheet selection."""
        params: dict[str, Any] = {
            "doc_handle": doc_handle, "action": action,
            "expected_selected_graphic_ids": expected_selected_graphic_ids,
        }
        if action == "apply":
            if expected_edge_end_pairs is None or expected_element_merges is None:
                raise ValueError("Confirm the exact Edge pairs and any native safety element merges")
            params["expected_edge_end_pairs"] = expected_edge_end_pairs
            params["expected_element_merges"] = expected_element_merges
        elif expected_edge_end_pairs is not None or expected_element_merges is not None:
            raise ValueError("Supply the confirmed pairs and safety merges only when applying")
        return self.call("worksheet_connect_selected_vertices", params)

    def native_power_plot(
        self, document: str | Path, power_id: int, expected_name: str,
        *, plot_id: int | None = None, limit: int | None = None,
    ) -> dict[str, Any]:
        """Read the paused run's original district samples and optionally redraw its Plot."""
        params: dict[str, Any] = {"document": str(document), "power_id": power_id, "expected_name": expected_name}
        if plot_id is not None:
            params["plot_id"] = plot_id
        if limit is not None:
            params["limit"] = limit
        return self.call("native_power_plot", params)

    def native_worksheet_plot_snapshot(
        self, document: str | Path, source_sha256: str, plot_id: int, series_index: int,
        series_name: str, course_id: str, *, offset: int | None = None, limit: int | None = None,
    ) -> dict[str, Any]:
        """Read exact float32 point bits from one line in a stationary owned GUI run."""
        params = {
            "document": str(Path(document)), "source_sha256": source_sha256, "plot_id": plot_id,
            "series_index": series_index, "series_name": series_name, "course_id": course_id,
        }
        if offset is not None:
            params["offset"] = offset
        if limit is not None:
            params["limit"] = limit
        return self.call("native_worksheet_plot_snapshot", params)

    def worksheet_document_action(
        self,
        doc_handle: int,
        action: Literal["inspect", "refresh", "revert"],
        *,
        source_sha256: str | None = None,
        expected_dirty: bool | None = None,
        confirm_discard: bool | None = None,
    ) -> dict[str, Any]:
        """Refresh the active worksheet or explicitly revert to its bound saved bytes."""
        params: dict[str, Any] = {"doc_handle": doc_handle, "action": action}
        if source_sha256 is not None:
            params["source_sha256"] = source_sha256
        if expected_dirty is not None:
            params["expected_dirty"] = expected_dirty
        if confirm_discard is not None:
            params["confirm_discard"] = confirm_discard
        return self.call("worksheet_document_action", params)

    def worksheet_property_labels(
        self,
        doc_handle: int,
        kind: str,
        *,
        action: Literal["inspect", "apply"] = "inspect",
        expected_selected_graphic_ids: list[int] | None = None,
        speed_type: dict[str, int | str] | None = None,
        expected_station_labels: list[dict[str, int]] | None = None,
    ) -> dict[str, Any]:
        """Apply a fixed original label action to the exact selected worksheet."""
        params: dict[str, Any] = {"doc_handle": doc_handle, "kind": kind, "action": action}
        if expected_selected_graphic_ids is not None:
            params["expected_selected_graphic_ids"] = expected_selected_graphic_ids
        if speed_type is not None:
            params["speed_type"] = speed_type
        if expected_station_labels is not None:
            params["expected_station_labels"] = expected_station_labels
        return self.call("worksheet_property_labels", params)

    def worksheet_diagnostic_markers(
        self,
        doc_handle: int,
        action: Literal["inspect", "mark", "clear"],
        *,
        rules: list[str] | None = None,
        expected_selected_graphic_ids: list[int] | None = None,
    ) -> dict[str, Any]:
        """Inspect or invoke original diagnostic labels in an owned editing session."""
        params: dict[str, Any] = {"doc_handle": doc_handle, "action": action}
        if rules is not None:
            params["rules"] = rules
        if expected_selected_graphic_ids is not None:
            params["expected_selected_graphic_ids"] = expected_selected_graphic_ids
        return self.call("worksheet_diagnostic_markers", params)

    def native_occupation_table(
        self,
        document: str | Path,
        action: Literal["list", "add", "delete", "invert", "show"] = "list",
        *,
        edge_ids: list[int] | None = None,
        group_names: list[str] | None = None,
        label_id: int | None = None,
        skip_existing_edges: bool = False,
    ) -> dict[str, Any]:
        """Use the stock occupation table with the exact loaded worksheet."""
        params: dict[str, Any] = {"document": str(document), "action": action}
        if edge_ids is not None:
            params["edge_ids"] = edge_ids
        if group_names is not None:
            params["group_names"] = group_names
        if label_id is not None:
            params["label_id"] = label_id
        if skip_existing_edges:
            params["skip_existing_edges"] = True
        return self.call("native_occupation_table", params)

    def native_messages(
        self,
        action: Literal["search", "locate"] = "search",
        *,
        minimum_level: Literal["normal", "warning", "error"] | None = None,
        filter_kind: Literal["none", "course_substring", "station_substring", "course_exact", "station_exact"] | None = None,
        filter_value: str | None = None,
        text_contains: str | None = None,
        offset: int | None = None,
        scan_limit: int | None = None,
        row: int | None = None,
        receipt: str | None = None,
        target: Literal["graphic", "course"] | None = None,
    ) -> dict[str, Any]:
        """Query the stock Messages window or locate an exact returned row."""
        optional = {
            "minimum_level": minimum_level, "filter_kind": filter_kind, "filter_value": filter_value,
            "text_contains": text_contains, "offset": offset, "scan_limit": scan_limit,
            "row": row, "receipt": receipt, "target": target,
        }
        return self.call("native_messages", {"action": action, **{
            key: value for key, value in optional.items() if value is not None
        }})

    def export_train_curves(
        self,
        train_archive: str | Path,
        depot_archive: str | Path,
        *,
        train_sha256: str,
        depot_sha256: str,
        train_name: str,
    ) -> dict[str, Any]:
        """Read original formation effort and resistance in one owned session."""
        return self.call("formation_curves", {
            "train_archive": str(train_archive),
            "depot_archive": str(depot_archive),
            "train_sha256": train_sha256,
            "depot_sha256": depot_sha256,
            "train_name": train_name,
        })


def _import_license_authorization():
    try:
        from opentrack_ai import license_authorization  # type: ignore
        return license_authorization
    except ImportError:
        backend_root = Path(__file__).resolve().parents[3] / "backend" / "OTAI"
        if backend_root.is_dir() and str(backend_root) not in sys.path:
            sys.path.insert(0, str(backend_root))
        from opentrack_ai import license_authorization  # type: ignore
        return license_authorization


class RuntimeBridgeSession:
    """Context manager for an explicitly authorized fresh child OpenTrack.exe bridge session."""

    def __init__(
        self,
        launcher_exe: str | Path,
        stock_opentrack_exe: str | Path,
        *,
        data_root: str | Path | None = None,
        authorization_file: str | Path | None = None,
        connect_timeout_s: float = 15.0,
        observe_runfile: str | Path | None = None,
        observe_otd: tuple[int, int] | None = None,
        gui_run: bool = False,
        gui_ott: bool = False,
        gui_ott_delay_window: tuple[str, str] | None = None,
        gui_ott_input: tuple[str | Path, tuple[str, ...]] | None = None,
        isolated_defaults_path: str | Path | None = None,
        edit_otd: bool = False,
        edit_rtse: bool = False,
        edit_aeplan: bool = False,
        inspect_puls: bool = False,
    ):
        self.launcher_exe = Path(launcher_exe)
        self.stock_opentrack_exe = Path(stock_opentrack_exe)
        self.data_root = Path(data_root) if data_root is not None else None
        self.authorization_file = Path(authorization_file) if authorization_file is not None else None
        self.connect_timeout_s = connect_timeout_s
        self.observe_runfile = Path(observe_runfile) if observe_runfile is not None else None
        if type(gui_run) is not bool or gui_run and (self.observe_runfile is None or observe_otd is not None):
            raise ValueError("A GUI run needs an owned prepared runfile and no OTD observation session")
        self.gui_run = gui_run
        if type(gui_ott) is not bool or (gui_ott and not gui_run):
            raise ValueError("An OTT GUI run needs an owned non-script GUI runfile")
        if gui_ott_delay_window is not None and (
            not gui_ott or not isinstance(gui_ott_delay_window, tuple) or len(gui_ott_delay_window) != 2
            or any(not isinstance(clock, str) or re.fullmatch(r"(?:[01][0-9]|2[0-3]):[0-5][0-9]:[0-5][0-9]", clock) is None
                   for clock in gui_ott_delay_window)
            or gui_ott_delay_window[0] > gui_ott_delay_window[1]
        ):
            raise ValueError("An OTT initial-delay window needs two ordered HH:MM:SS clocks on day zero")
        self.gui_ott = gui_ott
        self.gui_ott_delay_window = gui_ott_delay_window
        self.gui_ott_input: tuple[Path, tuple[str, ...]] | None = None
        if gui_ott_input is not None:
            if not gui_ott or not isinstance(gui_ott_input, tuple) or len(gui_ott_input) != 2:
                raise ValueError("An OTT argument source and enabled groups require an owned OTT GUI run")
            source, groups = gui_ott_input
            if not isinstance(source, (str, Path)) or not isinstance(groups, tuple) or not 1 <= len(groups) <= 256:
                raise ValueError("Choose one local OTT delay file and a tuple of 1–256 enabled groups")
            source = Path(source)
            if not source.is_absolute() or not source.as_posix().isascii() or source.suffix != ".txt":
                raise ValueError("Use an absolute ASCII .txt OTT delay source inside the prepared project")
            if any(not isinstance(group, str) or re.fullmatch(r"[A-Za-z0-9._-]{1,63}", group) is None for group in groups):
                raise ValueError("Use short ASCII OTT group names with letters, digits, dot, underscore or hyphen")
            if len(set(groups)) != len(groups):
                raise ValueError("Each enabled OTT group may occur only once")
            self.gui_ott_input = source, groups
        self.isolated_defaults_path = Path(isolated_defaults_path) if isolated_defaults_path is not None else None
        if self.gui_ott and self.isolated_defaults_path is None:
            raise ValueError("An owned OTT run requires an isolated original defaults domain")
        if self.isolated_defaults_path is not None and (
            not self.isolated_defaults_path.is_absolute() or not str(self.isolated_defaults_path).isascii()
            or self.isolated_defaults_path.suffix.casefold() != ".exe"
            or re.fullmatch(r"OTAI[A-Za-z0-9-]{1,59}", self.isolated_defaults_path.stem) is None
        ):
            raise ValueError("Use a unique original executable alias for the isolated defaults domain")
        self.child_exit_code: int | None = None
        if observe_otd is not None and (
            self.observe_runfile is None
            or not isinstance(observe_otd, tuple)
            or len(observe_otd) != 2
            or any(type(port) is not int or not 1 <= port <= 65535 for port in observe_otd)
            or observe_otd[0] == observe_otd[1]
        ):
            raise ValueError("OTD observation needs one owned run and two distinct loopback ports")
        editing_modes = (edit_otd, edit_rtse, edit_aeplan)
        if (any(type(mode) is not bool for mode in editing_modes) or sum(editing_modes) > 1
                or any(editing_modes) and (self.observe_runfile is not None or observe_otd is not None or gui_run)):
            raise ValueError("OTD, RTSE, and AePlan editing each use a separate owned session")
        if type(inspect_puls) is not bool or inspect_puls and (any(editing_modes) or self.observe_runfile is not None):
            raise ValueError("PULS inspection requires a separate owned session")
        self.edit_otd = edit_otd
        self.edit_rtse = edit_rtse
        self.edit_aeplan = edit_aeplan
        self.inspect_puls = inspect_puls
        self.observe_otd = observe_otd
        self._proc: subprocess.Popen[str] | None = None
        self._client: RuntimeBridgeClient | None = None
        self.session_info: dict[str, Any] | None = None
        self.preference_projection_cleanup: dict[str, str] = {}

    def _validate_custom_authorization_file(self, auth_mod: Any, auth_path: Path) -> None:
        if not auth_mod.plain_path(auth_path):
            raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", f"Authorization path is symlink/reparse: {auth_path}")
        if not auth_path.is_file() or auth_path.stat().st_size > auth_mod.MAX_RECORD_BYTES:
            raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", f"Authorization attestation missing or invalid: {auth_path}")
        try:
            raw = auth_path.read_bytes()
            if len(raw) > auth_mod.MAX_RECORD_BYTES:
                raise ValueError("record_too_large")
            data = json.loads(raw.decode("utf-8"))
        except (OSError, ValueError, UnicodeError) as exc:
            raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", f"Authorization attestation unreadable: {auth_path}") from exc
        expected = {
            "schema": auth_mod.SCHEMA,
            "software": "OpenTrack",
            "entitlement": "full",
            "confirmed_full_license": True,
            "declared_by": "user",
            "status": "active",
        }
        if (
            not isinstance(data, dict)
            or not auth_mod.FIELDS <= set(data)
            or (set(data) - auth_mod.FIELDS - {"expires_at"})
            or any(
                data.get(key) != val or (key == "confirmed_full_license" and type(data.get(key)) is not bool)
                for key, val in expected.items()
            )
        ):
            raise BridgeError(
                "SOFTWARE_AUTHORIZATION_REQUIRED",
                "Authorization file does not attest an active confirmed full OpenTrack license.",
            )
        for key, limit in (("user_statement", 4000), ("user_scope", 500), ("purpose", 1000)):
            val = data.get(key)
            if not isinstance(val, str) or not val.strip() or len(val) > limit:
                raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", f"Authorization field invalid: {key}")
        try:
            confirmed_at = datetime.fromisoformat(data["confirmed_at"])
            if confirmed_at.tzinfo is None:
                raise ValueError("timezone required")
        except (ValueError, TypeError) as exc:
            raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", "Authorization confirmed_at invalid") from exc
        if "expires_at" in data:
            try:
                expires = datetime.fromisoformat(data["expires_at"])
                if expires.tzinfo is None:
                    raise ValueError("timezone required")
                expires = expires.astimezone(timezone.utc)
            except (ValueError, TypeError) as exc:
                raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", "Authorization expires_at invalid") from exc
            if expires <= datetime.now(timezone.utc):
                raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", "Authorization attestation expired")

    def _require_software_authorization(self) -> None:
        auth_mod = _import_license_authorization()
        if self.data_root is not None:
            root = self.data_root
        elif self.authorization_file is not None:
            if (
                self.authorization_file.name == "software-authorization.json"
                and self.authorization_file.parent.name.upper() == "OTAI"
            ):
                root = self.authorization_file.parent.parent
            else:
                self._validate_custom_authorization_file(auth_mod, self.authorization_file)
                return
        else:
            env_root = os.environ.get("OTAI_DATA_ROOT", "").strip()
            if not env_root:
                raise BridgeError(
                    "SOFTWARE_AUTHORIZATION_REQUIRED",
                    "Provide data_root, authorization_file, or OTAI_DATA_ROOT pointing to a confirmed software-authorization.json.",
                )
            root = Path(env_root)
        try:
            auth_mod.require_authorization(root)
        except auth_mod.SoftwareAuthorizationError as exc:
            raise BridgeError(
                "SOFTWARE_AUTHORIZATION_REQUIRED",
                f"{exc} ({exc.details.get('reason', 'invalid')})",
            ) from exc

    def _validated_observe_runfile(self) -> str:
        from opentrack_ai import native_execution as native

        auth_mod = _import_license_authorization()
        runfile = self.observe_runfile
        try:
            native.require(self.data_root is not None and runfile is not None,
                           'Observation requires an explicit data_root and prepared .run path')
            root = self.data_root.resolve(strict=True)
            workspace = native.child_path(root, 'OTAI/workspaces')
            absolute = runfile.as_posix()
            native.require(runfile.is_absolute() and runfile.resolve(strict=True) == runfile
                           and runfile.is_relative_to(workspace) and auth_mod.plain_path(runfile)
                           and runfile.suffix == '.run' and len(absolute) <= 1000 and '=' not in absolute,
                           'Use a canonical local ASCII .run path in an isolated native job')
            native.require(native.run_bundle.root_path(absolute, 'windows') == absolute,
                           'Observation paths must use the canonical native run-file format')
            project, = [parent for parent in runfile.parents if parent.is_relative_to(workspace)
                        and parent.name == 'project' and parent.parent.parent.name == 'runs']
            native.require(project.parent.parent.parent != workspace,
                           'The prepared run must be in a specific owned job below the workspace')
            run_name = runfile.relative_to(project).as_posix()
            evidence = native.child_path(project.parent, 'evidence')
            relocated = json.loads(native.read_bounded(native.child_path(evidence, 'relocation.json'), 4 * 1024 * 1024))
            native.require(relocated['execution_root'] == project.as_posix() and relocated['run_file'] == run_name
                           and 'dispatching_rules' not in relocated,
                           'The prepared observing job requires the exact relocated run without extra launch options')
            members = native.capture_source(project, run_name)
            native.require({name: native.digest(raw) for name, raw in members.items()} == relocated['effective_input_sha256'],
                           'The prepared observing job input hashes have changed')
            inputs = native.child_path(evidence, 'inputs')
            native.require(all(native.read_bounded(native.child_path(inputs, name), len(raw)) == raw
                               for name, raw in members.items()), 'The prepared run differs from its isolated input copy')
            output = native.child_path(project, 'output')
            settings = {name: value for name, value, _ in native.auxiliary.records(members[run_name]) if name}
            native.require(settings['OutputPath'] == output.as_posix() and output.is_dir() and not any(output.iterdir()),
                           'Use a fresh empty output folder inside the observing project')
            if self.gui_run:
                native.require('Document Set Name' not in settings and 'Document Set Document' not in settings,
                               'Omit global document-set changes from an isolated GUI run')
                native.require(settings.get('Multithreaded') == '1',
                               'The owned GUI run requires multithreaded original simulation')
            else:
                native.interactive_break(members[run_name])
            return absolute
        except (KeyError, OSError, TypeError, ValueError) as exc:
            raise BridgeError('OBSERVATION_RUNFILE_REJECTED', str(exc)[:300]) from exc

    def __enter__(self) -> RuntimeBridgeClient:
        self._require_software_authorization()
        self.child_exit_code = None
        environment = None
        if self.isolated_defaults_path is not None:
            with self.isolated_defaults_path.open("rb") as alias, self.stock_opentrack_exe.open("rb") as stock:
                if file_digest(alias, "sha256").digest() != file_digest(stock, "sha256").digest():
                    raise BridgeError("LAUNCH_FAILED", "Isolated defaults alias must preserve the original executable bytes")
            environment = {key: value for key, value in os.environ.items() if key.casefold() != "nsprocesspath"}
            # The installed Foundation reads this environment key case-sensitively.
            environment["NSProcessPath"] = str(self.isolated_defaults_path)
            environment["OTRB_EXPECTED_DEFAULTS_DOMAIN"] = self.isolated_defaults_path.stem
        arguments = [str(self.launcher_exe), "--launch", str(self.stock_opentrack_exe), "--wait-eof"]
        if self.observe_runfile is not None:
            option = "--observe-gui-runfile" if self.gui_run else "--observe-runfile"
            if self.gui_ott:
                option = "--observe-gui-ott-runfile"
            runfile = self._validated_observe_runfile()
            arguments.extend((option, runfile))
            if self.gui_ott_input is not None:
                source, groups = self.gui_ott_input
                if not source.is_file() or source.resolve().parent != Path(runfile).resolve().parent:
                    raise BridgeError("OTT_DELAY_SOURCE_UNBOUND", "Bind the OTT delay source in the prepared runfile directory")
                arguments.extend(("--ott-delay-source", source.resolve().as_posix()))
                for group in groups:
                    arguments.extend(("--ott-enabled-group", group))
        if self.gui_ott_delay_window is not None:
            arguments.extend(("--ott-initial-delay-window", *self.gui_ott_delay_window))
        if self.observe_otd is not None:
            arguments.extend(("--observe-otd", *(str(port) for port in self.observe_otd)))
        if self.edit_otd:
            arguments.append("--edit-otd")
        elif self.edit_rtse:
            arguments.append("--edit-rtse")
        elif self.edit_aeplan:
            arguments.append("--edit-aeplan")
        elif self.inspect_puls:
            arguments.append("--inspect-puls")
        self._proc = subprocess.Popen(
            arguments,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            env=environment,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        assert self._proc.stdout is not None
        line = self._proc.stdout.readline().strip()
        if not line:
            stderr_text = self._proc.stderr.read().strip() if self._proc.stderr else ""
            self._cleanup_proc()
            raise BridgeError("LAUNCH_FAILED", stderr_text or "Bridge launcher exited before Ready")
        try:
            info = json.loads(line)
            if info.get("status") != "ready":
                raise BridgeError("LAUNCH_FAILED", f"Unexpected bridge status: {info}")
            if self.observe_runfile is not None and info.get("observation_only") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest an observation-only original child")
            if self.gui_run and info.get("gui_runfile") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest a non-script original GUI child")
            if self.gui_ott and info.get("gui_ott") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest the owned OTT GUI child")
            if self.observe_otd is not None and info.get("otd_loopback_only") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest an isolated OTD child")
            if self.edit_otd and info.get("otd_editing") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest the owned OTD editing mode")
            if self.edit_rtse and info.get("rtse_editing") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest the owned RTSE editing mode")
            if self.edit_aeplan and info.get("aeplan_editing") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest the owned AePlan editing mode")
            if self.inspect_puls and info.get("puls_inspection") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest the owned read-only PULS inspection mode")
            transport = Win32NamedPipeTransport(info["pipe"], connect_timeout_s=self.connect_timeout_s)
            self._client = RuntimeBridgeClient(transport, info["nonce"])
            if self.observe_runfile is not None or self.isolated_defaults_path is not None:
                health = self._client.health()
                if self.observe_runfile is not None and health.get("observation_only") is not True:
                    raise BridgeError("LAUNCH_FAILED", "Bridge did not attest observation-only dispatch")
                if (self.isolated_defaults_path is not None
                        and health.get("isolated_defaults_domain") != self.isolated_defaults_path.stem):
                    raise BridgeError("LAUNCH_FAILED", "Original Foundation did not attest the isolated defaults domain")
                if self.gui_run and health.get("gui_runfile") is not True:
                    raise BridgeError("LAUNCH_FAILED", "Bridge did not attest the owned GUI run")
                if self.gui_ott and health.get("gui_ott") is not True:
                    raise BridgeError("LAUNCH_FAILED", "Bridge did not attest the owned OTT GUI run")
                if self.observe_otd is not None and health.get("otd_loopback_only") is not True:
                    raise BridgeError("LAUNCH_FAILED", "Bridge did not attest the stock OTD loopback guard")
        except (AttributeError, KeyError, OSError, RuntimeError, TypeError, ValueError):
            self._cleanup_proc()
            raise
        self.session_info = info
        return self._client

    def interrupt_owned_child(self) -> None:
        """Signal the launcher to stop only the original child it owns."""
        proc = self._proc
        if proc is not None and proc.stdin is not None:
            try:
                proc.stdin.close()
            except OSError:
                pass

    def _cleanup_preference_projections(self, projections: dict[str, str]) -> None:
        if not projections:
            return
        self.preference_projection_cleanup.update((path, "retained") for path in projections)
        pid = (self.session_info or {}).get("pid")
        if os.name != "nt" or type(pid) is not int or pid <= 0:
            return

        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        open_process = kernel.OpenProcess
        open_process.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        open_process.restype = wintypes.HANDLE
        wait = kernel.WaitForSingleObject
        wait.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        wait.restype = wintypes.DWORD
        close = kernel.CloseHandle
        close.argtypes = [wintypes.HANDLE]
        close.restype = wintypes.BOOL
        handle = open_process(0x00100000, False, pid)  # SYNCHRONIZE
        if handle:
            try:
                if wait(handle, 0) != 0:
                    return
            finally:
                close(handle)
        elif ctypes.get_last_error() != 87:  # ERROR_INVALID_PARAMETER, original PID no longer exists
            return

        base = Path(gettempdir())
        prefix = f".otr-prefs-{pid}-"
        for raw, digest in projections.items():
            directory = Path(raw)
            if (not directory.is_absolute() or not directory.name.startswith(prefix)
                    or not directory.name[len(prefix):].isascii() or not directory.name[len(prefix):].isdigit()
                    or directory.parent != base):
                continue
            try:
                target = directory / "Effects.txt"
                if any(getattr(item.lstat(), "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
                       for item in (directory, *directory.parents)):
                    continue
                contents = tuple(directory.iterdir())
                if contents:
                    if contents != (target,):
                        continue
                    info = target.lstat()
                    if (not stat.S_ISREG(info.st_mode)
                            or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
                            or info.st_size > 1024 * 1024 + 2):
                        continue
                    with target.open("rb") as source:
                        if file_digest(source, "sha256").hexdigest() != digest:
                            continue
                    target.unlink()
                directory.rmdir()
            except OSError:
                continue
            self.preference_projection_cleanup[raw] = "removed"

    def _cleanup_proc(self) -> None:
        projections = self._client._retained_preference_projections if self._client is not None else {}
        if self._client is not None:
            self._client.close()
            self._client = None
        if self._proc is not None:
            self.interrupt_owned_child()
            try:
                self._proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self._proc.terminate()
                self._proc.wait(timeout=5)
            if self.gui_run and self._proc.stdout is not None:
                for line in self._proc.stdout:
                    try:
                        trailer = json.loads(line)
                    except ValueError:
                        continue
                    if (isinstance(trailer, dict) and trailer.get("status") == "child_exited"
                            and type(trailer.get("exit_code")) is int):
                        self.child_exit_code = trailer["exit_code"]
            self._proc = None
            self._cleanup_preference_projections(projections)

    def __exit__(self, exc_type, exc, tb) -> None:
        self._cleanup_proc()
