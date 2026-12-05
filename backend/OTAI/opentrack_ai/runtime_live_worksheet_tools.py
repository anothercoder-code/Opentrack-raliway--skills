"""Live stock OpenTrack 1.7 worksheet editing, selection, transforms, layers, labels, diagnostics, clipboard and font tools."""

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
    bind_catalog_preferences,
    owned_bridge_session,
    poll_async_status,
    resolve_existing_file,
    resolve_fresh_file,
    sha256_file,
    verify_sources_unchanged,
)


class CreateDoubleVertexStep(LiveInput):
    kind: Literal["create_double_vertex"]
    x: float
    y: float
    orientation: Literal["horizontal", "vertical"] = "horizontal"
    station_end_type: int = Field(default=1, ge=0, le=16)
    vertex_name: str | None = Field(default=None, max_length=120)


class SetEndAttrsStep(LiveInput):
    kind: Literal["set_end_attrs"]
    end_id: GraphicID
    vertex_name: str | None = Field(default=None, max_length=120)
    station_end_type: int | None = Field(default=None, ge=0, le=16)
    switch_time_s: float | None = Field(default=None, ge=0.0, le=3600.0)
    switch_default_position: int | None = Field(default=None, ge=0, le=4)
    has_insulated_joint: bool | None = None
    has_axle_counter: bool | None = None


class SetEdgeAttrsStep(LiveInput):
    kind: Literal["set_edge_attrs"]
    edge_id: GraphicID
    length: int | None = Field(default=None, ge=1, le=1_000_000)
    gradient: float | None = Field(default=None, ge=-200.0, le=200.0)
    radius: int | None = Field(default=None, ge=0, le=1_000_000)
    track_name: str | None = Field(default=None, max_length=120)
    line_name: str | None = Field(default=None, max_length=120)
    equal_speed: bool | None = None
    speeds: list[dict[str, int]] | None = Field(default=None, max_length=64)


class LocateGraphicsStep(LiveInput):
    kind: Literal["locate_graphics"]
    graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    instrument_id: GraphicID | None = None
    clear: bool = False


class WorksheetSelectionStep(LiveInput):
    kind: Literal["worksheet_selection"]
    selection_kind: str = Field(min_length=1, max_length=80)
    action: Literal["inspect", "apply"] = "inspect"
    expected_selected_graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)


class WorksheetRegionSelectionStep(LiveInput):
    kind: Literal["worksheet_region_selection"]
    mode: Literal["replace", "add", "remove", "all", "clear"]
    action: Literal["inspect", "apply"] = "inspect"
    rectangle: list[float] | None = Field(default=None, min_length=4, max_length=4)
    expected_selected_graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    expected_hit_graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)


class ConnectSelectedVerticesStep(LiveInput):
    kind: Literal["worksheet_connect_selected_vertices"]
    action: Literal["inspect", "apply"] = "inspect"
    expected_selected_graphic_ids: list[GraphicID] = Field(min_length=2, max_length=512)
    expected_edge_end_pairs: list[list[GraphicID]] | None = Field(default=None, max_length=256)
    expected_element_merges: list[list[GraphicID]] | None = Field(default=None, max_length=256)


class DeleteWithShiftStep(LiveInput):
    kind: Literal["native_delete_with_shift"]
    action: Literal["inspect", "apply"] = "inspect"
    expected_selected_ids: list[GraphicID] = Field(min_length=2, max_length=8)


class ReleaseGroupDetectorsStep(LiveInput):
    kind: Literal["release_group_detectors"]
    action: Literal["place_insulated_joints", "place_axle_counters", "derive_from_detectors"]
    expected_selected_graphic_ids: list[GraphicID] = Field(min_length=1, max_length=512)


class WorksheetTransformStep(LiveInput):
    kind: Literal["worksheet_transform"]
    transform_kind: Literal[
        "flip_horizontal",
        "flip_vertical",
        "expand",
        "compress",
        "translate",
        "flip_signal_side",
        "snap_to_grid",
        "align_row",
        "align_column",
        "picture_original_size",
        "picture_natural_size",
        "calculate_kilometre_points",
    ]
    action: Literal["inspect", "select", "apply"] = "inspect"
    expected_selected_graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    drag_from_xy: list[float] | None = Field(default=None, min_length=2, max_length=2)
    drag_to_xy: list[float] | None = Field(default=None, min_length=2, max_length=2)


class WorksheetLayerOrderStep(LiveInput):
    kind: Literal["worksheet_layer_order"]
    action: Literal["inspect", "apply"] = "inspect"
    placement: Literal["front", "back", "forward", "backward"] | None = None
    expected_dirty: bool | None = None
    expected_graphic_order: list[GraphicID] | None = Field(default=None, max_length=2048)
    expected_selected_graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)


class WorksheetDisplayStep(LiveInput):
    kind: Literal["worksheet_display"]
    action: Literal["inspect", "apply"] = "inspect"
    settings: dict[str, bool | int | str] | None = None


class WorksheetPropertyLabelsStep(LiveInput):
    kind: Literal["worksheet_property_labels"]
    label_kind: str = Field(min_length=1, max_length=80)
    action: Literal["inspect", "apply"] = "inspect"
    expected_selected_graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    speed_type: dict[str, int | str] | None = None
    expected_station_labels: list[dict[str, int]] | None = None


class WorksheetDiagnosticMarkersStep(LiveInput):
    kind: Literal["worksheet_diagnostic_markers"]
    action: Literal["inspect", "mark", "clear"] = "inspect"
    rules: list[str] | None = Field(default=None, max_length=32)
    expected_selected_graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)


class SnapshotGraphStep(LiveInput):
    kind: Literal["snapshot_graph"]
    include_edge_name_presence: bool = False
    include_edge_attributes: bool = True


WorksheetSessionAction = Annotated[
    Union[
        CreateDoubleVertexStep,
        SetEndAttrsStep,
        SetEdgeAttrsStep,
        LocateGraphicsStep,
        WorksheetSelectionStep,
        WorksheetRegionSelectionStep,
        ConnectSelectedVerticesStep,
        DeleteWithShiftStep,
        ReleaseGroupDetectorsStep,
        WorksheetTransformStep,
        WorksheetLayerOrderStep,
        WorksheetDisplayStep,
        WorksheetPropertyLabelsStep,
        WorksheetDiagnosticMarkersStep,
        SnapshotGraphStep,
    ],
    Field(discriminator="kind"),
]


class NativeWorksheetEditSessionRequest(LiveBridgeRequest):
    source_path: LocalPathText
    source_sha256: SHA256Text
    open_without_images: bool = False
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    actions: list[WorksheetSessionAction] = Field(min_length=1, max_length=64)
    output_archive: LocalPathText | None = None


class NativeWorksheetGraphicsExportRequest(LiveBridgeRequest):
    source_path: LocalPathText
    source_sha256: SHA256Text
    open_without_images: bool = False
    graphic_ids: list[GraphicID] = Field(min_length=1, max_length=2048)
    format: Literal["eps", "tiff"]
    target_path: LocalPathText


class NativeMovementTableRequest(LiveBridgeRequest):
    source_path: LocalPathText
    source_sha256: SHA256Text
    table_kind: Literal["routes", "shuntings_overlaps"]
    selected_graphic_ids: list[GraphicID] = Field(min_length=1, max_length=512)
    rows: list[dict[str, int | str]] | None = Field(default=None, max_length=256)
    changes: dict[str, int | float | bool | str] | None = None
    decision: Literal["inspect", "accept", "cancel"] = "inspect"
    output_archive: LocalPathText | None = None

    @model_validator(mode="after")
    def validate_decision(self):
        if self.decision == "accept" and not self.output_archive:
            raise ValueError("Accepting movement table edits requires a fresh output_archive path.")
        return self


class ClipboardActionStep(LiveInput):
    kind: Literal[
        "locate_graphics",
        "clipboard",
        "start_cut_closed_route",
        "start_cut_closed_routes",
        "private_worksheet_pasteboard",
    ]
    graphic_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    action: str | None = Field(default=None, max_length=64)
    expected_selection_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    expected_dirty: bool | None = None
    clipboard_sha256: SHA256Text | None = None
    x: float | None = None
    y: float | None = None
    dx: float | None = None
    dy: float | None = None
    expected_local_route: dict[str, Any] | None = None
    expected_local_routes: dict[str, Any] | None = None
    allow_native_cut: bool | None = None
    clipboard_sequence: int | None = Field(default=None, ge=0)
    pbs_pid: int | None = Field(default=None, ge=1)
    session: str | None = Field(default=None, max_length=120)


class NativeWorksheetClipboardRequest(LiveBridgeRequest):
    source_path: LocalPathText
    source_sha256: SHA256Text
    open_without_images: bool = False
    actions: list[ClipboardActionStep] = Field(min_length=1, max_length=32)
    output_archive: LocalPathText | None = None


class FontRangeStep(LiveInput):
    kind: Literal["worksheet_font_range", "private_font_pasteboard"]
    action: str = Field(min_length=1, max_length=64)
    label_id: GraphicID | None = None
    label_text: str | None = Field(default=None, max_length=2000)
    location: int | None = Field(default=None, ge=0)
    length: int | None = Field(default=None, ge=0)
    source_id: GraphicID | None = None
    source_text: str | None = Field(default=None, max_length=2000)
    target_id: GraphicID | None = None
    target_text: str | None = Field(default=None, max_length=2000)
    pbs_pid: int | None = Field(default=None, ge=1)
    session: str | None = Field(default=None, max_length=120)


class NativeWorksheetFontStyleRequest(LiveBridgeRequest):
    source_path: LocalPathText
    source_sha256: SHA256Text
    open_without_images: bool = False
    actions: list[FontRangeStep] = Field(min_length=1, max_length=32)
    output_archive: LocalPathText | None = None


def edit_native_worksheet_session(root: Path, args: NativeWorksheetEditSessionRequest) -> dict[str, Any]:
    source_path, source_sha = resolve_existing_file(
        root, args.source_path, expected_sha256=args.source_sha256, suffix=".opentrack"
    )
    source_hashes = {source_path: source_sha}
    output_path = (
        resolve_fresh_file(root, args.output_archive, suffix=".opentrack", field_name="output_archive")
        if args.output_archive
        else None
    )
    step_results: list[dict[str, Any]] = []
    needs_otd = any(
        step.kind == "worksheet_diagnostic_markers"
        and any(
            rule in ("edge_without_instrument_area", "edge_with_multiple_instrument_areas")
            for rule in (step.rules or [])
        )
        for step in args.actions
    )
    with owned_bridge_session(
        root,
        connect_timeout_s=min(args.timeout_s, 30.0),
        session_kwargs={"edit_otd": True} if needs_otd else None,
    ) as (_, _, client):
        if args.catalogs:
            bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
        opened = client.open_document(source_path, open_without_images=args.open_without_images)
        doc_handle = int(opened["doc_handle"])

        for idx, step in enumerate(args.actions):
            if step.kind == "create_double_vertex":
                res = client.create_double_vertex(
                    doc_handle,
                    step.x,
                    step.y,
                    orientation=step.orientation,
                    station_end_type=step.station_end_type,
                    vertex_name=step.vertex_name,
                )
            elif step.kind == "set_end_attrs":
                res = client.set_end_attrs(
                    doc_handle,
                    step.end_id,
                    vertex_name=step.vertex_name,
                    station_end_type=step.station_end_type,
                    switch_time_s=step.switch_time_s,
                    switch_default_position=step.switch_default_position,
                    has_insulated_joint=step.has_insulated_joint,
                    has_axle_counter=step.has_axle_counter,
                )
            elif step.kind == "set_edge_attrs":
                res = client.set_edge_attrs(
                    doc_handle,
                    step.edge_id,
                    length=step.length,
                    gradient=step.gradient,
                    radius=step.radius,
                    track_name=step.track_name,
                    line_name=step.line_name,
                    equal_speed=step.equal_speed,
                    speeds=step.speeds,
                )
            elif step.kind == "locate_graphics":
                res = client.locate_worksheet_graphics(
                    doc_handle,
                    step.graphic_ids,
                    instrument_id=step.instrument_id,
                    clear=step.clear,
                )
            elif step.kind == "worksheet_selection":
                res = client.worksheet_selection(
                    doc_handle,
                    step.selection_kind,
                    action=step.action,
                    expected_selected_graphic_ids=step.expected_selected_graphic_ids,
                )
            elif step.kind == "worksheet_region_selection":
                res = client.worksheet_region_selection(
                    doc_handle,
                    step.mode,
                    action=step.action,
                    rectangle=step.rectangle,
                    expected_selected_graphic_ids=step.expected_selected_graphic_ids,
                    expected_hit_graphic_ids=step.expected_hit_graphic_ids,
                )
            elif step.kind == "worksheet_connect_selected_vertices":
                res = client.worksheet_connect_selected_vertices(
                    doc_handle,
                    step.action,
                    expected_selected_graphic_ids=step.expected_selected_graphic_ids,
                    expected_edge_end_pairs=step.expected_edge_end_pairs,
                    expected_element_merges=step.expected_element_merges,
                )
            elif step.kind == "native_delete_with_shift":
                res = client.native_delete_with_shift(
                    doc_handle,
                    step.expected_selected_ids,
                    action=step.action,
                )
            elif step.kind == "release_group_detectors":
                res = client.release_group_detectors(
                    doc_handle,
                    step.action,
                    expected_selected_graphic_ids=step.expected_selected_graphic_ids,
                )
            elif step.kind == "worksheet_transform":
                if step.transform_kind == "calculate_kilometre_points":
                    if step.action not in ("inspect", "apply"):
                        raise APIError("INVALID_ARGUMENTS", "calculate_kilometre_points supports inspect or apply.")
                    res = client.worksheet_calculate_kilometre_points(
                        doc_handle,
                        action=step.action,
                        expected_selected_graphic_ids=step.expected_selected_graphic_ids,
                    )
                else:
                    res = client.worksheet_transform(
                        doc_handle,
                        step.transform_kind,
                        action=step.action,
                        expected_selected_graphic_ids=step.expected_selected_graphic_ids,
                        graphic_ids=step.graphic_ids,
                        drag_from_xy=step.drag_from_xy,
                        drag_to_xy=step.drag_to_xy,
                    )
            elif step.kind == "worksheet_layer_order":
                payload: dict[str, Any] = {"doc_handle": doc_handle, "action": step.action}
                if step.placement is not None:
                    payload["placement"] = step.placement
                if step.expected_dirty is not None:
                    payload["expected_dirty"] = step.expected_dirty
                if step.expected_graphic_order is not None:
                    payload["expected_graphic_order"] = step.expected_graphic_order
                if step.expected_selected_graphic_ids is not None:
                    payload["expected_selected_graphic_ids"] = step.expected_selected_graphic_ids
                res = client.call("worksheet_layer_order", payload)
            elif step.kind == "worksheet_display":
                res = client.worksheet_display(
                    doc_handle,
                    action=step.action,
                    settings=step.settings,
                )
            elif step.kind == "worksheet_property_labels":
                res = client.worksheet_property_labels(
                    doc_handle,
                    step.label_kind,
                    action=step.action,
                    expected_selected_graphic_ids=step.expected_selected_graphic_ids,
                    speed_type=step.speed_type,
                    expected_station_labels=step.expected_station_labels,
                )
            elif step.kind == "worksheet_diagnostic_markers":
                res = client.worksheet_diagnostic_markers(
                    doc_handle,
                    step.action,
                    rules=step.rules,
                    expected_selected_graphic_ids=step.expected_selected_graphic_ids,
                )
            elif step.kind == "snapshot_graph":
                res = client.snapshot_graph(
                    doc_handle,
                    include_edge_name_presence=step.include_edge_name_presence,
                    include_edge_attributes=step.include_edge_attributes,
                )
            step_results.append({"index": idx, "kind": step.kind, "result": res})

        output_sha = None
        if output_path is not None:
            client.save_as(doc_handle, output_path)
            output_sha = sha256_file(output_path)

    verify_sources_unchanged(source_hashes)
    return {
        "source_path": str(source_path),
        "source_sha256": source_sha,
        "steps": step_results,
        "saved": output_path is not None,
        "output_archive": str(output_path) if output_path is not None else None,
        "output_sha256": output_sha,
        "source_unchanged": True,
        "native_application_started": True,
    }


def export_native_worksheet_graphics(root: Path, args: NativeWorksheetGraphicsExportRequest) -> dict[str, Any]:
    source_path, source_sha = resolve_existing_file(
        root, args.source_path, expected_sha256=args.source_sha256, suffix=".opentrack"
    )
    target_path = resolve_fresh_file(
        root, args.target_path, suffix=f".{args.format}", field_name="target_path"
    )
    with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
        opened = client.open_document(source_path, open_without_images=args.open_without_images)
        doc_handle = int(opened["doc_handle"])
        located = client.locate_worksheet_graphics(doc_handle, args.graphic_ids)
        selected_ids = [int(item) for item in located.get("selected_graphic_ids", args.graphic_ids)]
        exported = client.export_native_worksheet_selection(
            doc_handle,
            selected_ids,
            False,
            args.format,
            target_path,
        )
    verify_sources_unchanged({source_path: source_sha})
    return {
        "source_path": str(source_path),
        "source_sha256": source_sha,
        "format": args.format,
        "located": located,
        "exported": exported,
        "target_path": str(target_path),
        "target_sha256": sha256_file(target_path) if target_path.is_file() else None,
        "source_unchanged": True,
        "native_application_started": True,
    }


def edit_native_movement_table(root: Path, args: NativeMovementTableRequest) -> dict[str, Any]:
    source_path, source_sha = resolve_existing_file(
        root, args.source_path, expected_sha256=args.source_sha256, suffix=".opentrack"
    )
    output_path = (
        resolve_fresh_file(root, args.output_archive, suffix=".opentrack", field_name="output_archive")
        if args.output_archive
        else None
    )
    with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
        opened = client.open_document(source_path, open_without_images=True)
        doc_handle = int(opened["doc_handle"])
        located = client.locate_worksheet_graphics(doc_handle, args.selected_graphic_ids)
        selected_ids = [int(item) for item in located.get("selected_graphic_ids", args.selected_graphic_ids)]
        table_open = client.native_movement_table(
            doc_handle,
            args.table_kind,
            "open",
            expected_selected_graphic_ids=selected_ids,
        )
        inspected = client.native_movement_table(doc_handle, args.table_kind, "inspect")
        applied = None
        if args.changes is not None:
            applied = client.native_movement_table(
                doc_handle,
                args.table_kind,
                "apply",
                rows=args.rows,
                changes=args.changes,
            )
        resolved = None
        if args.decision in ("accept", "cancel"):
            resolved = client.native_movement_table(doc_handle, args.table_kind, args.decision)
        else:
            client.native_movement_table(doc_handle, args.table_kind, "cancel")
        output_sha = None
        if args.decision == "accept" and output_path is not None:
            client.save_as(doc_handle, output_path)
            output_sha = sha256_file(output_path)
    verify_sources_unchanged({source_path: source_sha})
    return {
        "source_path": str(source_path),
        "source_sha256": source_sha,
        "table_kind": args.table_kind,
        "opened": table_open,
        "inspected": inspected,
        "applied": applied,
        "resolved": resolved,
        "saved": args.decision == "accept" and output_path is not None,
        "output_archive": str(output_path) if args.decision == "accept" and output_path is not None else None,
        "output_sha256": output_sha,
        "source_unchanged": True,
        "native_application_started": True,
    }


def operate_native_worksheet_clipboard(root: Path, args: NativeWorksheetClipboardRequest) -> dict[str, Any]:
    source_path, source_sha = resolve_existing_file(
        root, args.source_path, expected_sha256=args.source_sha256, suffix=".opentrack"
    )
    output_path = (
        resolve_fresh_file(root, args.output_archive, suffix=".opentrack", field_name="output_archive")
        if args.output_archive
        else None
    )
    step_results: list[dict[str, Any]] = []
    with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
        opened = client.open_document(source_path, open_without_images=args.open_without_images)
        doc_handle = int(opened["doc_handle"])
        for idx, step in enumerate(args.actions):
            if step.kind == "locate_graphics":
                res = client.locate_worksheet_graphics(doc_handle, step.graphic_ids)
            elif step.kind == "clipboard":
                if not step.action or step.expected_selection_ids is None or step.expected_dirty is None:
                    raise APIError(
                        "INVALID_ARGUMENTS",
                        "clipboard step requires action, expected_selection_ids and expected_dirty.",
                    )
                res = client.native_worksheet_clipboard(
                    step.action,
                    doc_handle,
                    step.expected_selection_ids,
                    step.expected_dirty,
                    clipboard_sha256=step.clipboard_sha256,
                    source_sha256=source_sha,
                    x=step.x,
                    y=step.y,
                    dx=step.dx,
                    dy=step.dy,
                    expected_local_route=step.expected_local_route,
                    expected_local_routes=step.expected_local_routes,
                )
            elif step.kind == "start_cut_closed_route":
                if (
                    step.expected_selection_ids is None
                    or step.expected_local_route is None
                    or step.clipboard_sha256 is None
                    or step.allow_native_cut is not True
                ):
                    raise APIError(
                        "INVALID_ARGUMENTS",
                        "start_cut_closed_route requires expected_selection_ids, expected_local_route, clipboard_sha256 and allow_native_cut=true.",
                    )
                started = client.start_cut_closed_route(
                    doc_handle,
                    step.expected_selection_ids,
                    step.expected_local_route,
                    source_sha,
                    step.clipboard_sha256,
                    allow_native_cut=True,
                )
                job_id = started.get("job_id")
                res = (
                    poll_async_status(
                        lambda: client.cut_closed_route_status(int(job_id)),
                        timeout_s=min(args.timeout_s, 30.0),
                    )
                    if job_id is not None
                    else started
                )
            elif step.kind == "start_cut_closed_routes":
                if (
                    step.expected_selection_ids is None
                    or step.expected_local_routes is None
                    or step.clipboard_sha256 is None
                    or step.allow_native_cut is not True
                ):
                    raise APIError(
                        "INVALID_ARGUMENTS",
                        "start_cut_closed_routes requires expected_selection_ids, expected_local_routes, clipboard_sha256 and allow_native_cut=true.",
                    )
                started = client.start_cut_closed_routes(
                    doc_handle,
                    step.expected_selection_ids,
                    step.expected_local_routes,
                    source_sha,
                    step.clipboard_sha256,
                    allow_native_cut=True,
                )
                job_id = started.get("job_id")
                res = (
                    poll_async_status(
                        lambda: client.cut_closed_route_status(int(job_id)),
                        timeout_s=min(args.timeout_s, 30.0),
                    )
                    if job_id is not None
                    else started
                )
            elif step.kind == "private_worksheet_pasteboard":
                pb_action = step.action or "copy"
                if pb_action not in ("copy", "cut", "paste"):
                    raise APIError("INVALID_ARGUMENTS", "private_worksheet_pasteboard action must be copy, cut or paste.")
                payload: dict[str, Any] = {"doc_handle": doc_handle, "action": pb_action}
                if step.clipboard_sequence is not None:
                    payload["clipboard_sequence"] = step.clipboard_sequence
                if step.expected_selection_ids is not None:
                    payload["expected_selection_ids"] = step.expected_selection_ids
                if step.pbs_pid is not None:
                    payload["pbs_pid"] = step.pbs_pid
                if step.session is not None:
                    payload["session"] = step.session
                res = client.call("native_private_worksheet_pasteboard", payload)
            step_results.append({"index": idx, "kind": step.kind, "result": res})
        output_sha = None
        if output_path is not None:
            client.save_as(doc_handle, output_path)
            output_sha = sha256_file(output_path)
    verify_sources_unchanged({source_path: source_sha})
    return {
        "source_path": str(source_path),
        "source_sha256": source_sha,
        "steps": step_results,
        "saved": output_path is not None,
        "output_archive": str(output_path) if output_path is not None else None,
        "output_sha256": output_sha,
        "source_unchanged": True,
        "native_application_started": True,
    }


def edit_native_worksheet_font_style(root: Path, args: NativeWorksheetFontStyleRequest) -> dict[str, Any]:
    source_path, source_sha = resolve_existing_file(
        root, args.source_path, expected_sha256=args.source_sha256, suffix=".opentrack"
    )
    output_path = (
        resolve_fresh_file(root, args.output_archive, suffix=".opentrack", field_name="output_archive")
        if args.output_archive
        else None
    )
    step_results: list[dict[str, Any]] = []
    with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
        opened = client.open_document(source_path, open_without_images=args.open_without_images)
        doc_handle = int(opened["doc_handle"])
        for idx, step in enumerate(args.actions):
            if step.kind == "worksheet_font_range":
                payload: dict[str, Any] = {
                    "doc_handle": doc_handle,
                    "action": step.action,
                    "source_sha256": source_sha,
                }
                for key in ("label_id", "label_text", "location", "length"):
                    val = getattr(step, key)
                    if val is not None:
                        payload[key] = val
                res = client.call("native_worksheet_font_range", payload)
            else:
                payload = {
                    "doc_handle": doc_handle,
                    "action": step.action,
                    "source_sha256": source_sha,
                }
                for key in ("source_id", "source_text", "target_id", "target_text", "pbs_pid", "session"):
                    val = getattr(step, key)
                    if val is not None:
                        payload[key] = val
                res = client.call("native_private_font_pasteboard", payload)
            step_results.append({"index": idx, "kind": step.kind, "result": res})
        output_sha = None
        if output_path is not None:
            client.save_as(doc_handle, output_path)
            output_sha = sha256_file(output_path)
    verify_sources_unchanged({source_path: source_sha})
    return {
        "source_path": str(source_path),
        "source_sha256": source_sha,
        "steps": step_results,
        "saved": output_path is not None,
        "output_archive": str(output_path) if output_path is not None else None,
        "output_sha256": output_sha,
        "source_unchanged": True,
        "native_application_started": True,
    }


def tool_definitions(root: Path):
    root_path = Path(root)
    return [
        (
            "opentrack_edit_native_worksheet_session",
            "Open a SHA-bound OpenTrack 1.7 worksheet in an owned session and run ordered live GUI worksheet operations: double-vertex creation, End/Edge attribute edits, selection and rubber-band region selection, Connect Selected Vertices, Shift+Delete double-vertex contraction, release-group detector sync, geometric transforms and kilometre calculation, layer order, grid/zoom/display switches, property labels, and diagnostic markers. Optionally saves to a fresh output_archive. Requires allow_native_launch=true.",
            NativeWorksheetEditSessionRequest,
            lambda args: edit_native_worksheet_session(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_export_native_worksheet_graphics",
            "Select exact graphic IDs on a SHA-bound stock OpenTrack 1.7 worksheet and export the native rendered selection bounding box as EPS or TIFF to a fresh target_path. Requires allow_native_launch=true.",
            NativeWorksheetGraphicsExportRequest,
            lambda args: export_native_worksheet_graphics(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_edit_native_movement_table",
            "Open the stock multi-select Route or Shuntings/Overlaps table for selected worksheet graphics, inspect or apply batch changes, accept or cancel, and save accepted changes to a fresh output_archive. Requires allow_native_launch=true.",
            NativeMovementTableRequest,
            lambda args: edit_native_movement_table(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_operate_native_worksheet_clipboard",
            "Run stock worksheet Cut, Copy, Paste, closed-route Cut/Copy/Paste, and private worksheet pasteboard operations on exact selections in an owned OpenTrack 1.7 session, optionally saving to a fresh output_archive. Requires allow_native_launch=true.",
            NativeWorksheetClipboardRequest,
            lambda args: operate_native_worksheet_clipboard(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_edit_native_worksheet_font_style",
            "Inspect or copy/paste rich-text font styling across character ranges of worksheet text labels using stock font range and private font pasteboard operations, optionally saving to a fresh output_archive. Requires allow_native_launch=true.",
            NativeWorksheetFontStyleRequest,
            lambda args: edit_native_worksheet_font_style(root_path, args),
            False,
            False,
        ),
    ]
