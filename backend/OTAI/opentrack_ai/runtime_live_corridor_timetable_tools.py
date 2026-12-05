"""Live stock OpenTrack 1.7 corridor/train-diagram, timetable, retirement, plot and delay-group tools."""

from __future__ import annotations

from pathlib import Path
from typing import Annotated, Any, Literal, Union

from pydantic import Field, model_validator

from .errors import APIError
from .runtime_live_common import (
    CatalogBinding,
    GraphicID,
    LiveBridgeRequest,
    LiveInput,
    LocalPathText,
    SHA256Text,
    WorksheetBinding,
    bind_catalog_preferences,
    owned_bridge_session,
    poll_async_status,
    resolve_existing_dir,
    resolve_existing_file,
    resolve_fresh_file,
    sha256_file,
    stage_gui_run_project,
    verify_sources_unchanged,
    workspace_job_dir,
)


class CorridorDisplayOp(LiveInput):
    kind: Literal["corridor_display"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    action: Literal["inspect", "apply", "export_eps", "export_tiff"] = "inspect"
    settings: dict[str, bool | str] | None = None
    target_path: LocalPathText | None = None

    @model_validator(mode="after")
    def validate_target(self):
        if self.action in ("export_eps", "export_tiff") and not self.target_path:
            raise ValueError("Corridor EPS/TIFF export requires a fresh target_path.")
        return self


class CourseCorridorOp(LiveInput):
    kind: Literal["course_corridor"]
    action: Literal["inspect", "select_course", "start"] = "inspect"
    origin: Literal["course", "itinerary"] | None = None
    worksheets: list[WorksheetBinding] = Field(default_factory=list, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    expected_course_id: str | None = Field(default=None, max_length=200)
    expected_itinerary_name: str | None = Field(default=None, max_length=200)
    expected_station_signs: list[str] | None = Field(default=None, max_length=256)
    native_save_path: LocalPathText | None = None
    panel_decision: Literal["save", "cancel"] | None = None


class ItineraryDocumentsOp(LiveInput):
    kind: Literal["itinerary_documents"]
    action: Literal["inspect", "show_first", "show_last", "open_first", "open_all"] = "inspect"
    worksheets: list[WorksheetBinding] = Field(default_factory=list, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    selection_sha256: SHA256Text | None = None
    target_path: LocalPathText | None = None
    target_sha256: SHA256Text | None = None
    plan: dict[str, Any] | None = None


CorridorOperation = Annotated[
    Union[CorridorDisplayOp, CourseCorridorOp, ItineraryDocumentsOp],
    Field(discriminator="kind"),
]


class NativeCorridorRequest(LiveBridgeRequest):
    operation: CorridorOperation


class TimetableDisplayOp(LiveInput):
    kind: Literal["timetable_display"]
    project_directory: LocalPathText
    run_file: str = Field(min_length=1, max_length=240)
    pause_if_signal_stop_s: float | None = Field(default=None, ge=0.0, le=86400.0)
    course_id: str = Field(min_length=1, max_length=200)
    actuals: bool | None = None
    delay_colors: bool | None = None
    track_id: bool | None = None
    delta_load: bool | None = None
    render_path: LocalPathText | None = None


class TimetableAddOp(LiveInput):
    kind: Literal["timetable_add"]
    action: Literal["inspect", "apply"] = "inspect"
    source_path: LocalPathText
    source_sha256: SHA256Text
    live_archive_sha256: SHA256Text | None = None
    donor_course_id: str = Field(min_length=1, max_length=200)
    recipient_course_id: str = Field(min_length=1, max_length=200)
    station_sign: str = Field(min_length=1, max_length=120)
    expected_donor_index: int | None = Field(default=None, ge=0)
    expected_recipient_index: int | None = Field(default=None, ge=0)


class TimetableFunctionOp(LiveInput):
    kind: Literal["timetable_function"]
    action: Literal["inspect", "apply"] = "inspect"
    function: str = Field(min_length=1, max_length=80)
    source_path: LocalPathText
    source_sha256: SHA256Text
    live_archive_sha256: SHA256Text | None = None
    course_id: str = Field(min_length=1, max_length=200)
    station_signs: list[str] | None = Field(default=None, max_length=256)
    selected_indexes: list[int] | None = Field(default=None, max_length=256)
    seconds: int | float | None = None
    distribution_name: str | None = Field(default=None, max_length=200)
    propagate_interval: bool | None = None
    show_stops_only: bool | None = None
    unfiltered_view_order: bool | None = None
    expected_applied_rows: int | None = Field(default=None, ge=0)


class TimetableFunctionConnectionsOp(LiveInput):
    kind: Literal["timetable_function_connections"]
    action: Literal["inspect", "apply"] = "inspect"
    function: str = Field(min_length=1, max_length=80)
    source_path: LocalPathText
    source_sha256: SHA256Text
    live_archive_sha256: SHA256Text | None = None
    course_id: str = Field(min_length=1, max_length=200)
    station_signs: list[str] | None = Field(default=None, max_length=256)
    selected_index: int | None = Field(default=None, ge=0)
    target_course_id: str | None = Field(default=None, max_length=200)
    target_index: int | None = Field(default=None, ge=0)
    target_station_sign: str | None = Field(default=None, max_length=120)


class TimetableMarkerOp(LiveInput):
    kind: Literal["timetable_marker"]
    action: Literal["inspect", "apply"] = "inspect"
    source_path: LocalPathText
    source_sha256: SHA256Text
    live_archive_sha256: SHA256Text | None = None
    course_id: str = Field(min_length=1, max_length=200)
    station_sign: str = Field(min_length=1, max_length=120)
    index: int = Field(ge=0)
    marker: str = Field(min_length=1, max_length=64)
    scope: str = Field(min_length=1, max_length=64)
    operation: str = Field(min_length=1, max_length=64)
    propagate_interval: bool = False
    expected_marker_time_s: int | None = Field(default=None, ge=0)
    expected_stop_at_station: bool | None = None
    delta_s: int | None = None


class TimetableSyncOp(LiveInput):
    kind: Literal["timetable_sync"]
    confirm: bool = False
    expected_removed_keys: list[Any] | None = None


class CourseUpdateOp(LiveInput):
    kind: Literal["course_update"]
    confirm: bool = False
    courses: list[dict[str, Any]] = Field(min_length=1, max_length=256)


TimetableOperation = Annotated[
    Union[
        TimetableDisplayOp,
        TimetableAddOp,
        TimetableFunctionOp,
        TimetableFunctionConnectionsOp,
        TimetableMarkerOp,
        TimetableSyncOp,
        CourseUpdateOp,
    ],
    Field(discriminator="kind"),
]


class NativeTimetableOperationRequest(LiveBridgeRequest):
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    worksheets: list[WorksheetBinding] = Field(default_factory=list, max_length=32)
    operation: TimetableOperation


class RouteRetirementOp(LiveInput):
    kind: Literal["route_retirement"]
    action: Literal["inspect", "apply"] = "inspect"
    scope: str = Field(min_length=1, max_length=64)
    source_path: LocalPathText
    source_sha256: SHA256Text
    dest_path: LocalPathText
    dest_sha256: SHA256Text
    live_archive_sha256: SHA256Text | None = None
    expected_selected_graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    expected_routes: list[Any] | None = None
    confirm: bool = False
    output_archive: LocalPathText | None = None


class PathRetirementOp(LiveInput):
    kind: Literal["path_retirement"]
    action: Literal["inspect", "apply"] = "inspect"
    scope: str = Field(min_length=1, max_length=64)
    worksheets: list[WorksheetBinding] = Field(min_length=1, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    live_archive_sha256: SHA256Text | None = None
    live_dest_sha256: SHA256Text | None = None
    expected_selected_graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    expected_paths: list[Any] | None = None
    expected_itineraries: list[Any] | None = None
    inventory: dict[str, Any] | None = None
    confirm: bool = False
    target_path: LocalPathText | None = None


class ItineraryRetirementOp(LiveInput):
    kind: Literal["itinerary_retirement"]
    worksheets: list[WorksheetBinding] = Field(min_length=1, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    expected_selection_archive_sha256: SHA256Text | None = None
    inventory: dict[str, Any] | None = None
    confirm: bool = False
    target_path: LocalPathText | None = None


RetirementOperation = Annotated[
    Union[RouteRetirementOp, PathRetirementOp, ItineraryRetirementOp],
    Field(discriminator="kind"),
]


class NativeMovementRetirementRequest(LiveBridgeRequest):
    operation: RetirementOperation


class PlotDelayStationFilterOp(LiveInput):
    kind: Literal["plot_delay_station_filter"]
    action: Literal["list", "add", "sort", "delete", "clear"] = "list"
    station_signs: list[str] | None = Field(default=None, max_length=256)
    rows: list[dict[str, int | str]] | None = Field(default=None, max_length=256)
    probe_station_signs: list[str] | None = Field(default=None, max_length=256)


class PlotLegendGroupOp(LiveInput):
    kind: Literal["plot_legend_group"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    action: str = Field(min_length=1, max_length=64)
    plot_id: GraphicID
    axis: str | None = Field(default=None, max_length=32)
    group_index: int | None = Field(default=None, ge=0)
    expected_group: dict[str, Any] | None = None
    output_archive: LocalPathText | None = None


class OttDelayGroupsOp(LiveInput):
    kind: Literal["ott_delay_groups"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    timetable_path: LocalPathText
    timetable_sha256: SHA256Text
    action: Literal["inspect", "configure"] = "inspect"
    enabled_groups: list[str] | None = Field(default=None, max_length=64)
    confirm_profile_write: bool | None = None
    project_directory: LocalPathText | None = None
    run_file: str | None = Field(default=None, min_length=1, max_length=120)


class OttDelayPanelOp(LiveInput):
    kind: Literal["ott_delay_panel"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    timetable_path: LocalPathText
    timetable_sha256: SHA256Text
    toggle_group: str | None = Field(default=None, max_length=120)
    decision: Literal["ok", "cancel", "inspect"] = "inspect"
    project_directory: LocalPathText
    run_file: str = Field(min_length=1, max_length=120)


class DelayDistributionExportOp(LiveInput):
    kind: Literal["delay_distribution_export"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    category: str = Field(min_length=1, max_length=120)
    axes: dict[str, Any] | None = None
    target_path: LocalPathText


class ConflictCategoriesOp(LiveInput):
    kind: Literal["conflict_categories"]
    action: Literal["inspect", "bind", "select", "move_up", "move_down", "set_color"] = "inspect"
    selected_index: int | None = Field(default=None, ge=0)
    expected_name: str | None = Field(default=None, max_length=200)
    expected_category_type: int | None = Field(default=None, ge=0)
    expected_categories_sha256: SHA256Text | None = None
    rgb: list[int] | None = Field(default=None, min_length=3, max_length=3)
    source_path: LocalPathText | None = None
    source_sha256: SHA256Text | None = None


PlotDelayOperation = Annotated[
    Union[
        PlotDelayStationFilterOp,
        PlotLegendGroupOp,
        OttDelayGroupsOp,
        OttDelayPanelOp,
        DelayDistributionExportOp,
        ConflictCategoriesOp,
    ],
    Field(discriminator="kind"),
]


class NativePlotAndDelaysRequest(LiveBridgeRequest):
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    operation: PlotDelayOperation


def _open_worksheets_for_bridge(
    root: Path,
    client: Any,
    worksheets: list[WorksheetBinding],
    source_hashes: dict[Path, str],
) -> list[dict[str, Any]]:
    docs: list[dict[str, Any]] = []
    for ws in worksheets:
        path, sha = resolve_existing_file(
            root, ws.source_path, expected_sha256=ws.source_sha256, suffix=".opentrack"
        )
        source_hashes[path] = sha
        opened = client.open_document(path, open_without_images=ws.open_without_images)
        docs.append({"doc_handle": int(opened["doc_handle"]), "path": str(path), "source_sha256": sha})
    return docs


def _catalog_entries(
    root: Path,
    catalogs: list[CatalogBinding],
    source_hashes: dict[Path, str],
) -> list[dict[str, str]]:
    rows: list[dict[str, str]] = []
    for item in catalogs:
        path, sha = resolve_existing_file(
            root, item.source_path, expected_sha256=item.source_sha256, field_name=f"catalog[{item.family}]"
        )
        source_hashes[path] = sha
        rows.append({"family": item.family, "path": str(path), "sha256": sha})
    return rows


def manage_native_corridor(root: Path, args: NativeCorridorRequest) -> dict[str, Any]:
    op = args.operation
    source_hashes: dict[Path, str] = {}
    if op.kind == "corridor_display":
        src_path, src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, suffix=".otsimcor"
        )
        source_hashes[src_path] = src_sha
        target_path = None
        if op.target_path:
            suffix = ".eps" if op.action == "export_eps" else (".tiff" if op.action == "export_tiff" else ".otsimcor")
            target_path = resolve_fresh_file(root, op.target_path, suffix=suffix, field_name="target_path")
        with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
            client.open_document(src_path, open_without_images=False)
            if op.action == "export_eps":
                res = client.export_native_corridor_eps(src_path, src_sha, target_path)
            elif op.action == "export_tiff":
                res = client.export_native_corridor_tiff(src_path, src_sha, target_path)
            else:
                res = client.native_corridor_display(src_path, src_sha, action=op.action, settings=op.settings)
        verify_sources_unchanged(source_hashes)
        return {
            "kind": op.kind,
            "action": op.action,
            "result": res,
            "target_path": str(target_path) if target_path is not None else None,
            "target_sha256": sha256_file(target_path) if target_path and target_path.is_file() else None,
            "source_unchanged": True,
            "native_application_started": True,
        }
    if op.kind == "course_corridor":
        save_path = (
            resolve_fresh_file(root, op.native_save_path, suffix=".otsimcor", field_name="native_save_path")
            if op.native_save_path
            else None
        )
        cat_rows = _catalog_entries(root, op.catalogs, source_hashes)
        with owned_bridge_session(
            root, connect_timeout_s=min(args.timeout_s, 30.0)
        ) as (_, _, client):
            if op.catalogs:
                bind_catalog_preferences(root, client, op.catalogs, source_hashes=source_hashes)
            docs = _open_worksheets_for_bridge(root, client, op.worksheets, source_hashes)
            res = client.native_course_corridor(
                op.action,
                origin=op.origin,
                documents=docs or None,
                catalogs=cat_rows or None,
                expected_course_id=op.expected_course_id,
                expected_itinerary_name=op.expected_itinerary_name,
                expected_station_signs=op.expected_station_signs,
                native_save_path=save_path,
                panel_decision=op.panel_decision,
            )
            if op.action == "start" and isinstance(res, dict) and res.get("job_id") is not None:
                job_id = int(res["job_id"])
                res = poll_async_status(
                    lambda: client.native_course_corridor("status", job_id=job_id),
                    timeout_s=min(args.timeout_s, 60.0),
                )
        verify_sources_unchanged(source_hashes)
        return {
            "kind": op.kind,
            "action": op.action,
            "result": res,
            "native_save_path": str(save_path) if save_path is not None else None,
            "native_save_sha256": sha256_file(save_path) if save_path and save_path.is_file() else None,
            "source_unchanged": True,
            "native_application_started": True,
        }
    # itinerary_documents
    target_path = None
    target_sha = op.target_sha256
    if op.target_path:
        target_path, target_sha = resolve_existing_file(
            root, op.target_path, expected_sha256=op.target_sha256, field_name="target_path"
        )
        source_hashes[target_path] = target_sha
    with owned_bridge_session(
        root, connect_timeout_s=min(args.timeout_s, 30.0)
    ) as (_, _, client):
        if op.catalogs:
            bind_catalog_preferences(root, client, op.catalogs, source_hashes=source_hashes)
        _open_worksheets_for_bridge(root, client, op.worksheets, source_hashes)
        res = client.native_itinerary_documents(
            op.action,
            selection_sha256=op.selection_sha256,
            target_path=target_path,
            target_sha256=target_sha,
            plan=op.plan,
        )
    verify_sources_unchanged(source_hashes)
    return {
        "kind": op.kind,
        "action": op.action,
        "result": res,
        "source_unchanged": True,
        "native_application_started": True,
    }


def operate_native_timetable(root: Path, args: NativeTimetableOperationRequest) -> dict[str, Any]:
    op = args.operation
    source_hashes: dict[Path, str] = {}
    cat_rows = _catalog_entries(root, args.catalogs, source_hashes)
    render_path = None
    if op.kind == "timetable_display" and op.render_path:
        render_path = resolve_fresh_file(root, op.render_path, suffix=(".png", ".tiff", ".eps"), field_name="render_path")
    if op.kind == "timetable_display":
        project_dir = resolve_existing_dir(root, op.project_directory, field_name="operation.project_directory")
        with workspace_job_dir(root, prefix="otai-live-ttdisp-") as job_dir:
            staged_project, staged_runfile, proj_hashes, _ = stage_gui_run_project(
                job_dir,
                project_dir,
                op.run_file,
                pause_if_signal_stop_s=op.pause_if_signal_stop_s,
            )
            source_hashes.update(proj_hashes)
            with owned_bridge_session(
                root,
                connect_timeout_s=min(args.timeout_s, 30.0),
                session_kwargs={"observe_runfile": staged_runfile, "gui_run": True},
            ) as (_, _, client):
                client.configure_signal_stop_breakpoint(op.pause_if_signal_stop_s, start=True)
                poll_async_status(
                    lambda: client.signal_stop_breakpoint_status(),
                    timeout_s=min(args.timeout_s, 120.0),
                    done_predicate=lambda st: (
                        st.get("simulation_state") in ("paused", "stopped")
                        or st.get("state") in ("paused", "stopped")
                        or bool(st.get("paused"))
                    ),
                )
                res = client.native_timetable_display(
                    op.course_id,
                    actuals=op.actuals,
                    delay_colors=op.delay_colors,
                    track_id=op.track_id,
                    delta_load=op.delta_load,
                    render_path=render_path,
                )
        verify_sources_unchanged(source_hashes)
        return {
            "kind": op.kind,
            "result": res,
            "render_path": str(render_path) if render_path is not None else None,
            "render_sha256": sha256_file(render_path) if render_path and render_path.is_file() else None,
            "source_unchanged": True,
            "native_application_started": True,
        }
    op_src_path = None
    op_src_sha = None
    if hasattr(op, "source_path"):
        op_src_path, op_src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, field_name="operation.source_path"
        )
        source_hashes[op_src_path] = op_src_sha

    with owned_bridge_session(
        root,
        connect_timeout_s=min(args.timeout_s, 30.0),
    ) as (_, _, client):
        if args.catalogs:
            bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
        docs = _open_worksheets_for_bridge(root, client, args.worksheets, source_hashes)
        if op.kind == "timetable_add":
            payload = {
                "action": op.action,
                "source_path": str(op_src_path),
                "source_sha256": op_src_sha,
                "donor_course_id": op.donor_course_id,
                "recipient_course_id": op.recipient_course_id,
                "station_sign": op.station_sign,
            }
            for key in ("live_archive_sha256", "expected_donor_index", "expected_recipient_index"):
                val = getattr(op, key)
                if val is not None:
                    payload[key] = val
            res = client.call("native_timetable_add", payload)
        elif op.kind == "timetable_function":
            payload = {
                "action": op.action,
                "function": op.function,
                "source_path": str(op_src_path),
                "source_sha256": op_src_sha,
                "course_id": op.course_id,
            }
            for key in (
                "live_archive_sha256",
                "station_signs",
                "selected_indexes",
                "seconds",
                "distribution_name",
                "propagate_interval",
                "show_stops_only",
                "unfiltered_view_order",
                "expected_applied_rows",
            ):
                val = getattr(op, key)
                if val is not None:
                    payload[key] = val
            res = client.call("native_timetable_function", payload)
        elif op.kind == "timetable_function_connections":
            payload = {
                "action": op.action,
                "function": op.function,
                "source_path": str(op_src_path),
                "source_sha256": op_src_sha,
                "course_id": op.course_id,
            }
            for key in (
                "live_archive_sha256",
                "station_signs",
                "selected_index",
                "target_course_id",
                "target_index",
                "target_station_sign",
            ):
                val = getattr(op, key)
                if val is not None:
                    payload[key] = val
            res = client.call("native_timetable_function_connections", payload)
        elif op.kind == "timetable_marker":
            payload = {
                "action": op.action,
                "source_path": str(op_src_path),
                "source_sha256": op_src_sha,
                "course_id": op.course_id,
                "station_sign": op.station_sign,
                "index": op.index,
                "marker": op.marker,
                "scope": op.scope,
                "operation": op.operation,
                "propagate_interval": op.propagate_interval,
            }
            for key in ("live_archive_sha256", "expected_marker_time_s", "expected_stop_at_station", "delta_s"):
                val = getattr(op, key)
                if val is not None:
                    payload[key] = val
            res = client.call("native_timetable_marker", payload)
        elif op.kind == "timetable_sync":
            payload = {"catalogs": cat_rows, "confirm": op.confirm}
            if op.expected_removed_keys is not None:
                payload["expected_removed_keys"] = op.expected_removed_keys
            res = client.call("native_timetable_sync", payload)
        elif op.kind == "course_update":
            payload = {
                "catalogs": cat_rows,
                "documents": docs,
                "courses": op.courses,
                "confirm": op.confirm,
            }
            res = client.call("native_course_update", payload)
    verify_sources_unchanged(source_hashes)
    return {
        "kind": op.kind,
        "result": res,
        "render_path": str(render_path) if render_path is not None else None,
        "render_sha256": sha256_file(render_path) if render_path and render_path.is_file() else None,
        "source_unchanged": True,
        "native_application_started": True,
    }


def retire_native_movements(root: Path, args: NativeMovementRetirementRequest) -> dict[str, Any]:
    op = args.operation
    source_hashes: dict[Path, str] = {}
    if op.kind == "route_retirement":
        src_path, src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, suffix=".opentrack"
        )
        dest_path, dest_sha = resolve_existing_file(
            root, op.dest_path, expected_sha256=op.dest_sha256, field_name="dest_path"
        )
        source_hashes[src_path] = src_sha
        source_hashes[dest_path] = dest_sha
        out_path = (
            resolve_fresh_file(root, op.output_archive, suffix=".opentrack", field_name="output_archive")
            if op.output_archive
            else None
        )
        with owned_bridge_session(
            root, connect_timeout_s=min(args.timeout_s, 30.0)
        ) as (_, _, client):
            opened = client.open_document(src_path, open_without_images=True)
            doc_handle = int(opened["doc_handle"])
            payload: dict[str, Any] = {
                "doc_handle": doc_handle,
                "action": op.action,
                "scope": op.scope,
                "source_sha256": src_sha,
                "dest_path": str(dest_path),
                "dest_sha256": dest_sha,
                "confirm": op.confirm,
            }
            for key in ("live_archive_sha256", "expected_selected_graphic_ids", "expected_routes"):
                val = getattr(op, key)
                if val is not None:
                    payload[key] = val
            res = client.call("native_route_retirement", payload)
            out_sha = None
            if out_path is not None:
                client.save_as(doc_handle, out_path)
                out_sha = sha256_file(out_path)
        verify_sources_unchanged(source_hashes)
        return {
            "kind": op.kind,
            "result": res,
            "output_archive": str(out_path) if out_path is not None else None,
            "output_sha256": out_sha,
            "source_unchanged": True,
            "native_application_started": True,
        }
    if op.kind == "path_retirement":
        target_path = (
            resolve_fresh_file(root, op.target_path, field_name="target_path") if op.target_path else None
        )
        cat_rows = _catalog_entries(root, op.catalogs, source_hashes)
        with owned_bridge_session(
            root, connect_timeout_s=min(args.timeout_s, 30.0)
        ) as (_, _, client):
            if op.catalogs:
                bind_catalog_preferences(root, client, op.catalogs, source_hashes=source_hashes)
            docs = _open_worksheets_for_bridge(root, client, op.worksheets, source_hashes)
            payload = {
                "action": op.action,
                "scope": op.scope,
                "documents": docs,
                "catalogs": cat_rows,
                "confirm": op.confirm,
            }
            if target_path is not None:
                payload["target_path"] = str(target_path)
            for key in (
                "live_archive_sha256",
                "live_dest_sha256",
                "expected_selected_graphic_ids",
                "expected_paths",
                "expected_itineraries",
                "inventory",
            ):
                val = getattr(op, key)
                if val is not None:
                    payload[key] = val
            res = client.call("native_path_retirement", payload)
        verify_sources_unchanged(source_hashes)
        return {
            "kind": op.kind,
            "result": res,
            "target_path": str(target_path) if target_path is not None else None,
            "target_sha256": sha256_file(target_path) if target_path and target_path.is_file() else None,
            "source_unchanged": True,
            "native_application_started": True,
        }
    # itinerary_retirement
    target_path = resolve_fresh_file(root, op.target_path, field_name="target_path") if op.target_path else None
    cat_rows = _catalog_entries(root, op.catalogs, source_hashes)
    with owned_bridge_session(
        root, connect_timeout_s=min(args.timeout_s, 30.0)
    ) as (_, _, client):
        if op.catalogs:
            bind_catalog_preferences(root, client, op.catalogs, source_hashes=source_hashes)
        docs = _open_worksheets_for_bridge(root, client, op.worksheets, source_hashes)
        payload = {
            "documents": docs,
            "catalogs": cat_rows,
            "confirm": op.confirm,
        }
        if target_path is not None:
            payload["target_path"] = str(target_path)
        if op.expected_selection_archive_sha256 is not None:
            payload["expected_selection_archive_sha256"] = op.expected_selection_archive_sha256
        if op.inventory is not None:
            payload["inventory"] = op.inventory
        res = client.call("native_itinerary_retirement", payload)
    verify_sources_unchanged(source_hashes)
    return {
        "kind": op.kind,
        "result": res,
        "target_path": str(target_path) if target_path is not None else None,
        "target_sha256": sha256_file(target_path) if target_path and target_path.is_file() else None,
        "source_unchanged": True,
        "native_application_started": True,
    }


def manage_native_plot_and_delays(root: Path, args: NativePlotAndDelaysRequest) -> dict[str, Any]:
    op = args.operation
    source_hashes: dict[Path, str] = {}
    if op.kind == "plot_delay_station_filter":
        with owned_bridge_session(
            root, connect_timeout_s=min(args.timeout_s, 30.0)
        ) as (_, _, client):
            if args.catalogs:
                bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
            res = client.native_plot_delay_station_filter(
                op.action,
                station_signs=op.station_signs,
                rows=op.rows,
                probe_station_signs=op.probe_station_signs,
            )
        verify_sources_unchanged(source_hashes)
        return {"kind": op.kind, "result": res, "source_unchanged": True, "native_application_started": True}
    if op.kind == "plot_legend_group":
        src_path, src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, suffix=".opentrack"
        )
        source_hashes[src_path] = src_sha
        out_path = (
            resolve_fresh_file(root, op.output_archive, suffix=".opentrack", field_name="output_archive")
            if op.output_archive
            else None
        )
        with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
            opened = client.open_document(src_path, open_without_images=True)
            doc_handle = int(opened["doc_handle"])
            payload: dict[str, Any] = {
                "doc_handle": doc_handle,
                "action": op.action,
                "plot_id": op.plot_id,
                "source_sha256": src_sha,
            }
            for key in ("axis", "group_index", "expected_group"):
                val = getattr(op, key)
                if val is not None:
                    payload[key] = val
            res = client.call("native_plot_legend_group", payload)
            out_sha = None
            if out_path is not None:
                client.save_as(doc_handle, out_path)
                out_sha = sha256_file(out_path)
        verify_sources_unchanged(source_hashes)
        return {
            "kind": op.kind,
            "result": res,
            "output_archive": str(out_path) if out_path is not None else None,
            "output_sha256": out_sha,
            "source_unchanged": True,
            "native_application_started": True,
        }
    if op.kind in ("ott_delay_groups", "ott_delay_panel"):
        src_path, src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, field_name="source_path"
        )
        tt_path, tt_sha = resolve_existing_file(
            root, op.timetable_path, expected_sha256=op.timetable_sha256, field_name="timetable_path"
        )
        source_hashes[src_path] = src_sha
        source_hashes[tt_path] = tt_sha
        use_ott_gui = op.kind == "ott_delay_panel" or bool(op.project_directory or op.run_file)
        if op.kind == "ott_delay_groups" and op.action == "configure" and not use_ott_gui:
            raise APIError(
                "INVALID_ARGUMENTS",
                "ott_delay_groups action='configure' requires project_directory and run_file for an owned OTT GUI run.",
            )
        if use_ott_gui and (not op.project_directory or not op.run_file):
            raise APIError(
                "INVALID_ARGUMENTS",
                "Owned OTT GUI mode requires both project_directory and run_file.",
            )

        def _dispatch_ott(client) -> Any:
            if args.catalogs:
                bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
            if op.kind == "ott_delay_groups":
                return client.native_ott_delay_groups(
                    src_path,
                    src_sha,
                    tt_sha,
                    action=op.action,
                    enabled_groups=op.enabled_groups,
                    confirm_profile_write=op.confirm_profile_write,
                )
            payload = {
                "source_path": str(src_path),
                "source_sha256": src_sha,
                "timetable_sha256": tt_sha,
                "decision": op.decision,
            }
            if op.toggle_group is not None:
                payload["toggle_group"] = op.toggle_group
            return client.call("native_ott_delay_panel", payload)

        if use_ott_gui:
            project_dir = resolve_existing_dir(root, op.project_directory or "", field_name="project_directory")
            run_file_path = project_dir / (op.run_file or "")
            if not run_file_path.is_file():
                raise APIError("SOURCE_MISSING", f"run_file not found under project_directory: {op.run_file}")
            with workspace_job_dir(root, prefix="otai-live-ott-") as job_dir:
                staged_project, staged_runfile, proj_hashes, _ = stage_gui_run_project(
                    job_dir,
                    project_dir,
                    op.run_file or "",
                )
                source_hashes.update(proj_hashes)
                with owned_bridge_session(
                    root,
                    connect_timeout_s=min(args.timeout_s, 30.0),
                    isolated_preferences=True,
                    session_kwargs={
                        "observe_runfile": staged_runfile,
                        "gui_run": True,
                        "gui_ott": True,
                    },
                ) as (_, _, client):
                    res = _dispatch_ott(client)
        else:
            with owned_bridge_session(
                root,
                connect_timeout_s=min(args.timeout_s, 30.0),
            ) as (_, _, client):
                res = _dispatch_ott(client)
        verify_sources_unchanged(source_hashes)
        return {"kind": op.kind, "result": res, "source_unchanged": True, "native_application_started": True}
    if op.kind == "delay_distribution_export":
        src_path, src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, field_name="source_path"
        )
        source_hashes[src_path] = src_sha
        target_path = resolve_fresh_file(root, op.target_path, field_name="target_path")
        with owned_bridge_session(
            root, connect_timeout_s=min(args.timeout_s, 30.0)
        ) as (_, _, client):
            if args.catalogs:
                bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
            payload = {
                "source_path": str(src_path),
                "source_sha256": src_sha,
                "category": op.category,
                "target_path": str(target_path),
            }
            if op.axes is not None:
                payload["axes"] = op.axes
            res = client.call("native_delay_distribution_export", payload)
        verify_sources_unchanged(source_hashes)
        return {
            "kind": op.kind,
            "result": res,
            "target_path": str(target_path),
            "target_sha256": sha256_file(target_path) if target_path.is_file() else None,
            "source_unchanged": True,
            "native_application_started": True,
        }
    # conflict_categories
    src_path = None
    src_sha = op.source_sha256
    if op.source_path:
        src_path, src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, field_name="source_path"
        )
        source_hashes[src_path] = src_sha
    with owned_bridge_session(
        root, connect_timeout_s=min(args.timeout_s, 30.0)
    ) as (_, _, client):
        if args.catalogs:
            bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
        res = client.native_conflict_categories(
            op.action,
            selected_index=op.selected_index,
            expected_name=op.expected_name,
            expected_category_type=op.expected_category_type,
            expected_categories_sha256=op.expected_categories_sha256,
            rgb=tuple(op.rgb) if op.rgb is not None else None,
            source_path=src_path,
            source_sha256=src_sha,
        )
    verify_sources_unchanged(source_hashes)
    return {"kind": op.kind, "result": res, "source_unchanged": True, "native_application_started": True}


def tool_definitions(root: Path):
    root_path = Path(root)
    return [
        (
            "opentrack_manage_native_corridor",
            "Inspect or apply stock OpenTrack 1.7 Corridor (.otsimcor) display switches, export native Corridor EPS/TIFF, run stock Create Train Diagram from a Course or Itinerary, or inspect/show/open Itinerary worksheets. Requires allow_native_launch=true.",
            NativeCorridorRequest,
            lambda args: manage_native_corridor(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_operate_native_timetable",
            "Run stock OpenTrack 1.7 timetable and course GUI commands in an isolated session: Timetable Display (actuals/delay colors/track ID/delta load/render), Add Timetable tail, Timetable Function shifts/propagations and connections, Train-Diagram station markers, Synchronize Timetable orphan cleanup, and Course Update. Requires allow_native_launch=true.",
            NativeTimetableOperationRequest,
            lambda args: operate_native_timetable(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_retire_native_movements",
            "Run stock OpenTrack 1.7 batch Route, Path, or Itinerary retirement with explicit selection/inventory verification and confirm guard, saving updates to a fresh target path. Requires allow_native_launch=true.",
            NativeMovementRetirementRequest,
            lambda args: retire_native_movements(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_manage_native_plot_and_delays",
            "Run stock OpenTrack 1.7 Plot and delay-analysis GUI operations in an isolated session: Plot delay station filter, Plot legend groups, OTT delay groups and panel, delay distribution export, and conflict categories management. Requires allow_native_launch=true.",
            NativePlotAndDelaysRequest,
            lambda args: manage_native_plot_and_delays(root_path, args),
            False,
            False,
        ),
    ]
