"""Live stock OpenTrack 1.7 simulation dispatch, interactive control, occupation table and lamp capture tools."""

from __future__ import annotations

from pathlib import Path
import time
from typing import Annotated, Any, Literal, Union

from pydantic import Field, model_validator

from .errors import APIError
from .runtime_live_common import (
    GraphicID,
    LiveBridgeRequest,
    LiveInput,
    LocalPathText,
    SHA256Text,
    owned_bridge_session,
    resolve_existing_dir,
    resolve_existing_file,
    resolve_fresh_dir,
    resolve_fresh_file,
    sha256_file,
    stage_gui_run_project,
    verify_sources_unchanged,
    workspace_job_dir,
)
from .simulation_evidence import InteractiveBreakpoint, NativeOutputSettings


class PixelRectInput(LiveInput):
    x: int = Field(ge=0, le=16384)
    y: int = Field(ge=0, le=16384)
    width: int = Field(ge=1, le=8192)
    height: int = Field(ge=1, le=8192)


class NativeWindowInput(LiveInput):
    title: str = Field(min_length=1, max_length=500)
    width: int = Field(ge=1, le=8192)
    height: int = Field(ge=1, le=8192)
    viewport: PixelRectInput | None = None


class MainSignalPixelsInput(LiveInput):
    signal_id: GraphicID
    end_id: GraphicID
    bounds: PixelRectInput


class WaitPausedAction(LiveInput):
    kind: Literal["wait_paused"]
    timeout_s: float = Field(default=60.0, ge=1.0, le=300.0)
    min_sim_time_s: float | None = Field(default=None, ge=0.0)


class WaitCompletedAction(LiveInput):
    kind: Literal["wait_completed"]
    timeout_s: float = Field(default=120.0, ge=1.0, le=600.0)


class StepSimulationAction(LiveInput):
    kind: Literal["step_simulation"]
    steps: int = Field(default=1, ge=1, le=2000)
    timeout_s: float = Field(default=30.0, ge=1.0, le=300.0)


class ReadElementsAction(LiveInput):
    kind: Literal["read_elements"]
    document: str = Field(min_length=1, max_length=240)
    element_ids: list[GraphicID] = Field(min_length=1, max_length=16)
    course_ids: list[str] | None = Field(default=None, min_length=1, max_length=8)
    pending_edge_id: GraphicID | None = None
    include_head_routes: bool = False


class ManualEdgeStateAction(LiveInput):
    kind: Literal["manual_edge_state"]
    document: str = Field(min_length=1, max_length=240)
    edge_id: GraphicID
    element_id: GraphicID
    action: Literal["inspect", "advance", "occupy", "release"] = "inspect"
    expected_state: str | None = Field(default=None, max_length=64)


class ManualSignalStateAction(LiveInput):
    kind: Literal["manual_signal_state"]
    document: str = Field(min_length=1, max_length=240)
    signal_id: GraphicID
    expected_allows_passing: bool | None = None


class ManualTurnoutPositionAction(LiveInput):
    kind: Literal["manual_turnout_position"]
    document: str = Field(min_length=1, max_length=240)
    end_id: GraphicID
    expected_position: int | None = Field(default=None, ge=0, le=4)


class ManualCourseControlAction(LiveInput):
    kind: Literal["manual_course_control"]
    course_id: str = Field(min_length=1, max_length=200)
    expected_external_dispatch: bool | None = None
    expected_engine_on: bool | None = None


class DriveSimCourseAction(LiveInput):
    kind: Literal["drive_sim_course"]
    course_id: str = Field(min_length=1, max_length=200)
    command: Literal["read", "accelerate", "brake", "hold", "stop", "target_speed"] = "read"
    target_speed_kmh: float | None = Field(default=None, ge=0.0, le=600.0)
    expected_request_bits: int | None = Field(default=None, ge=0)


class CourseRouteDispatchAction(LiveInput):
    kind: Literal["course_route_dispatch"]
    document: str = Field(min_length=1, max_length=240)
    course_id: str = Field(min_length=1, max_length=200)
    signal_id: GraphicID
    action: Literal["inspect", "set_route", "reserve_route"] = "inspect"
    route_array_name: str | None = Field(default=None, max_length=240)
    expected_clock_f32_bits: int | None = Field(default=None, ge=0)


class SimulationTimeRatioAction(LiveInput):
    kind: Literal["simulation_time_ratio"]
    ratio_tag: int | None = Field(default=None, ge=0, le=600)


class SignalStopBreakpointAction(LiveInput):
    kind: Literal["signal_stop_breakpoint"]
    threshold_s: float | None = Field(default=None, ge=0.0, le=86400.0)
    start: bool = False


class SwitchDefaultsCaptureAction(LiveInput):
    kind: Literal["switch_defaults_from_actual"]
    document: str = Field(min_length=1, max_length=240)
    apply: bool = False


class OccupationTableStepAction(LiveInput):
    kind: Literal["occupation_table"]
    document: str = Field(min_length=1, max_length=240)
    action: Literal["list", "add", "delete", "invert", "show"] = "list"
    edge_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    group_names: list[str] | None = Field(default=None, max_length=128)
    label_id: GraphicID | None = None
    skip_existing_edges: bool = False


class PowerPlotAction(LiveInput):
    kind: Literal["power_plot"]
    document: str = Field(min_length=1, max_length=240)
    power_id: GraphicID
    expected_name: str = Field(min_length=1, max_length=200)
    plot_id: GraphicID | None = None
    limit: int | None = Field(default=None, ge=1, le=2000)


class WorksheetPlotSnapshotAction(LiveInput):
    kind: Literal["worksheet_plot_snapshot"]
    document: str = Field(min_length=1, max_length=240)
    plot_id: GraphicID
    series_index: int = Field(ge=0, le=256)
    series_name: str = Field(min_length=1, max_length=200)
    course_id: str = Field(min_length=1, max_length=200)
    offset: int | None = Field(default=None, ge=0)
    limit: int | None = Field(default=None, ge=1, le=2000)


class NativeMessagesAction(LiveInput):
    kind: Literal["messages"]
    action: Literal["search", "locate"] = "search"
    minimum_level: Literal["normal", "warning", "error"] | None = None
    filter_kind: Literal["none", "course_substring", "station_substring", "course_exact", "station_exact"] | None = None
    filter_value: str | None = Field(default=None, max_length=200)
    text_contains: str | None = Field(default=None, max_length=200)
    offset: int | None = Field(default=None, ge=0)
    scan_limit: int | None = Field(default=None, ge=1, le=2000)
    row: int | None = Field(default=None, ge=0)
    receipt: str | None = Field(default=None, max_length=200)
    target: Literal["graphic", "course"] | None = None


class CaptureSignalLampsAction(LiveInput):
    kind: Literal["capture_signal_lamps"]
    document: str = Field(min_length=1, max_length=240)
    expected_simulation_time_s: float = Field(ge=0.0, le=86400.0)
    worksheet_window: NativeWindowInput
    clock_window: NativeWindowInput
    signals: list[MainSignalPixelsInput] = Field(min_length=1, max_length=64)
    target_directory: LocalPathText
    element_ids: list[GraphicID] = Field(default_factory=list, max_length=16)


class AdjustActualTimetableAction(LiveInput):
    kind: Literal["adjust_actual_timetable"]
    target_path: LocalPathText
    course_id: str | None = Field(default=None, min_length=1, max_length=200)


class TimetableDisplayAction(LiveInput):
    kind: Literal["timetable_display"]
    course_id: str = Field(min_length=1, max_length=200)
    actuals: bool | None = None
    delay_colors: bool | None = None
    track_id: bool | None = None
    delta_load: bool | None = None
    render_path: LocalPathText | None = None


LiveSimulationAction = Annotated[
    Union[
        WaitPausedAction,
        WaitCompletedAction,
        StepSimulationAction,
        ReadElementsAction,
        ManualEdgeStateAction,
        ManualSignalStateAction,
        ManualTurnoutPositionAction,
        ManualCourseControlAction,
        DriveSimCourseAction,
        CourseRouteDispatchAction,
        SimulationTimeRatioAction,
        SignalStopBreakpointAction,
        SwitchDefaultsCaptureAction,
        OccupationTableStepAction,
        PowerPlotAction,
        WorksheetPlotSnapshotAction,
        NativeMessagesAction,
        CaptureSignalLampsAction,
        AdjustActualTimetableAction,
        TimetableDisplayAction,
    ],
    Field(discriminator="kind"),
]


class NativeLiveSimulationSessionRequest(LiveBridgeRequest):
    project_directory: LocalPathText
    run_file: str = Field(min_length=1, max_length=240)
    source_sha256: dict[str, SHA256Text] | SHA256Text | None = None
    breakpoint: InteractiveBreakpoint | None = None
    pause_if_signal_stop_s: float | None = Field(default=None, ge=0.0, le=86400.0)
    native_output: NativeOutputSettings | None = None
    start_immediately: bool = True
    actions: list[LiveSimulationAction] = Field(min_length=1, max_length=64)


class NativeOccupationTableRequest(LiveBridgeRequest):
    project_directory: LocalPathText
    run_file: str = Field(min_length=1, max_length=240)
    document: str = Field(min_length=1, max_length=240)
    source_sha256: dict[str, SHA256Text] | SHA256Text | None = None
    action: Literal["list", "add", "delete", "invert", "show"] = "list"
    edge_ids: list[GraphicID] | None = Field(default=None, max_length=512)
    group_names: list[str] | None = Field(default=None, max_length=128)
    label_id: GraphicID | None = None
    skip_existing_edges: bool = False


class NativeSwitchDefaultsRequest(LiveBridgeRequest):
    source_path: LocalPathText
    source_sha256: SHA256Text
    apply: bool = False
    output_archive: LocalPathText | None = None

    @model_validator(mode="after")
    def require_output_on_apply(self):
        if self.apply and not self.output_archive:
            raise ValueError("Applying stock switch defaults requires a fresh output_archive path.")
        return self


def _resolve_staged_doc(staged_project: Path, rel_or_name: str) -> Path:
    candidate = staged_project / rel_or_name
    if candidate.is_file():
        return candidate
    under_docs = staged_project / "OTDocuments" / rel_or_name
    if under_docs.is_file():
        return under_docs
    raise APIError("STAGED_DOCUMENT_NOT_FOUND", f"Document '{rel_or_name}' was not found in staged project.")


def _poll_sim_state(client: Any, predicate, *, timeout_s: float, label: str) -> dict[str, Any]:
    deadline = time.monotonic() + timeout_s
    last: dict[str, Any] = {}
    while time.monotonic() < deadline:
        last = client.signal_stop_breakpoint_status()
        if predicate(last):
            return last
        time.sleep(0.1)
    raise APIError("NATIVE_SIMULATION_TIMEOUT", f"Timed out waiting for {label}.", last)


def run_native_live_simulation_session(root: Path, args: NativeLiveSimulationSessionRequest) -> dict[str, Any]:
    project_dir = resolve_existing_dir(root, args.project_directory, field_name="project_directory")
    # Pre-validate fresh output paths before launching OpenTrack.
    resolved_targets: dict[int, Path] = {}
    for index, action in enumerate(args.actions):
        if action.kind == "capture_signal_lamps":
            resolved_targets[index] = resolve_fresh_dir(root, action.target_directory, field_name=f"actions[{index}].target_directory")
        elif action.kind == "adjust_actual_timetable":
            resolved_targets[index] = resolve_fresh_file(root, action.target_path, suffix=".timetable", field_name=f"actions[{index}].target_path")
        elif action.kind == "timetable_display" and action.render_path:
            resolved_targets[index] = resolve_fresh_file(
                root, action.render_path, suffix=(".png", ".tiff", ".eps"), field_name=f"actions[{index}].render_path"
            )

    with workspace_job_dir(root, prefix="otai-live-sim-") as job_dir:
        staged_project, staged_runfile, source_hashes, member_hashes = stage_gui_run_project(
            job_dir,
            project_dir,
            args.run_file,
            expected_source_sha256=args.source_sha256,
            breakpoint_payload=args.breakpoint.model_dump(mode="json") if args.breakpoint is not None else None,
            pause_if_signal_stop_s=args.pause_if_signal_stop_s,
            native_output=args.native_output.model_dump(mode="json", exclude_none=True)
            if args.native_output is not None
            else None,
        )
        timetable_paths = sorted((staged_project / "OTData").glob("*.timetable"))
        timetable_sha = sha256_file(timetable_paths[0]) if timetable_paths else None

        step_results: list[dict[str, Any]] = []
        initial_output_readback = None
        initial_breakpoint_readback = None

        with owned_bridge_session(
            root,
            connect_timeout_s=min(args.timeout_s, 30.0),
            session_kwargs={"observe_runfile": staged_runfile, "gui_run": True},
        ) as (bridge_mod, session, client):
            if args.native_output is not None:
                initial_output_readback = client.configure_simulation_output(
                    args.native_output.model_dump(mode="json", exclude_none=True)
                )
            if args.start_immediately or args.pause_if_signal_stop_s is not None:
                initial_breakpoint_readback = client.configure_signal_stop_breakpoint(
                    args.pause_if_signal_stop_s,
                    start=args.start_immediately,
                )

            for index, action in enumerate(args.actions):
                if action.kind == "wait_paused":
                    status = _poll_sim_state(
                        client,
                        lambda st: bool(st.get("paused") or st.get("finished") or st.get("completed"))
                        and (action.min_sim_time_s is None or float(st.get("simulation_time_s", 0.0)) >= action.min_sim_time_s),
                        timeout_s=action.timeout_s,
                        label="paused simulation state",
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": status})
                elif action.kind == "wait_completed":
                    status = _poll_sim_state(
                        client,
                        lambda st: bool(st.get("finished") or st.get("completed") or st.get("running") is False and not st.get("paused")),
                        timeout_s=action.timeout_s,
                        label="simulation completion",
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": status})
                elif action.kind == "step_simulation":
                    step_receipts: list[dict[str, Any]] = []
                    for _ in range(action.steps):
                        res = client.call("step_simulation", {})
                        step_receipts.append(res)
                        _poll_sim_state(
                            client,
                            lambda st: bool(st.get("paused") or st.get("finished") or st.get("completed")),
                            timeout_s=action.timeout_s,
                            label="step pause",
                        )
                    step_results.append({
                        "index": index,
                        "kind": action.kind,
                        "steps_executed": len(step_receipts),
                        "result": step_receipts[-1],
                    })
                elif action.kind == "read_elements":
                    doc = _resolve_staged_doc(staged_project, action.document)
                    payload: dict[str, Any] = {
                        "document_path": str(doc),
                        "element_ids": action.element_ids,
                    }
                    if action.course_ids is not None:
                        payload["course_ids"] = action.course_ids
                    if action.pending_edge_id is not None:
                        payload["pending_edge_id"] = action.pending_edge_id
                    if action.include_head_routes:
                        payload["include_head_routes"] = True
                    res = client.call("read_simulation_elements", payload)
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "manual_edge_state":
                    doc = _resolve_staged_doc(staged_project, action.document)
                    res = client.manual_edge_state(
                        doc,
                        action.edge_id,
                        action.element_id,
                        action=action.action,
                        expected_state=action.expected_state,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "manual_signal_state":
                    doc = _resolve_staged_doc(staged_project, action.document)
                    res = client.manual_signal_state(
                        doc,
                        action.signal_id,
                        expected_allows_passing=action.expected_allows_passing,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "manual_turnout_position":
                    doc = _resolve_staged_doc(staged_project, action.document)
                    res = client.manual_turnout_position(
                        doc,
                        action.end_id,
                        expected_position=action.expected_position,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "manual_course_control":
                    res = client.manual_course_control(
                        action.course_id,
                        expected_external_dispatch=action.expected_external_dispatch,
                        expected_engine_on=action.expected_engine_on,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "drive_sim_course":
                    res = client.drive_sim_course(
                        action.course_id,
                        action.command,
                        target_speed_kmh=action.target_speed_kmh,
                        expected_request_bits=action.expected_request_bits,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "course_route_dispatch":
                    doc = _resolve_staged_doc(staged_project, action.document)
                    res = client.course_route_dispatch(
                        doc,
                        action.course_id,
                        action.signal_id,
                        action=action.action,
                        route_array_name=action.route_array_name,
                        expected_clock_f32_bits=action.expected_clock_f32_bits,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "simulation_time_ratio":
                    res = client.simulation_time_ratio(action.ratio_tag)
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "signal_stop_breakpoint":
                    res = client.configure_signal_stop_breakpoint(action.threshold_s, start=action.start)
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "switch_defaults_from_actual":
                    doc = _resolve_staged_doc(staged_project, action.document)
                    res = client.switch_defaults_from_actual(
                        sha256_file(doc),
                        document_path=doc,
                        apply=action.apply,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "occupation_table":
                    doc = _resolve_staged_doc(staged_project, action.document)
                    res = client.native_occupation_table(
                        doc,
                        action=action.action,
                        edge_ids=action.edge_ids,
                        group_names=action.group_names,
                        label_id=action.label_id,
                        skip_existing_edges=action.skip_existing_edges,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "power_plot":
                    doc = _resolve_staged_doc(staged_project, action.document)
                    res = client.native_power_plot(
                        doc,
                        action.power_id,
                        action.expected_name,
                        plot_id=action.plot_id,
                        limit=action.limit,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "worksheet_plot_snapshot":
                    doc = _resolve_staged_doc(staged_project, action.document)
                    res = client.native_worksheet_plot_snapshot(
                        doc,
                        sha256_file(doc),
                        action.plot_id,
                        action.series_index,
                        action.series_name,
                        action.course_id,
                        offset=action.offset,
                        limit=action.limit,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "messages":
                    res = client.native_messages(
                        action=action.action,
                        minimum_level=action.minimum_level,
                        filter_kind=action.filter_kind,
                        filter_value=action.filter_value,
                        text_contains=action.text_contains,
                        offset=action.offset,
                        scan_limit=action.scan_limit,
                        row=action.row,
                        receipt=action.receipt,
                        target=action.target,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "capture_signal_lamps":
                    from opentrack_runtime_bridge.gui_capture import (
                        MainSignalPixels,
                        NativeWindow,
                        PixelRect,
                        capture_paused_signal_lamps,
                    )

                    ws_win = NativeWindow(
                        action.worksheet_window.title,
                        action.worksheet_window.width,
                        action.worksheet_window.height,
                        PixelRect(
                            action.worksheet_window.viewport.x,
                            action.worksheet_window.viewport.y,
                            action.worksheet_window.viewport.width,
                            action.worksheet_window.viewport.height,
                        )
                        if action.worksheet_window.viewport is not None
                        else None,
                    )
                    clk_win = NativeWindow(
                        action.clock_window.title,
                        action.clock_window.width,
                        action.clock_window.height,
                        PixelRect(
                            action.clock_window.viewport.x,
                            action.clock_window.viewport.y,
                            action.clock_window.viewport.width,
                            action.clock_window.viewport.height,
                        )
                        if action.clock_window.viewport is not None
                        else None,
                    )
                    sig_specs = [
                        MainSignalPixels(
                            sig.signal_id,
                            sig.end_id,
                            PixelRect(sig.bounds.x, sig.bounds.y, sig.bounds.width, sig.bounds.height),
                        )
                        for sig in action.signals
                    ]
                    doc = _resolve_staged_doc(staged_project, action.document)
                    res = capture_paused_signal_lamps(
                        session,
                        document_path=doc,
                        document_sha256=sha256_file(doc),
                        worksheet=ws_win,
                        clock=clk_win,
                        signals=sig_specs,
                        expected_simulation_time_s=action.expected_simulation_time_s,
                        output_directory=resolved_targets[index],
                        element_ids=tuple(action.element_ids),
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "adjust_actual_timetable":
                    if timetable_sha is None:
                        raise APIError("TIMETABLE_NOT_FOUND", "No staged .timetable file was found in the project.")
                    res = client.adjust_actual_timetable(
                        resolved_targets[index],
                        timetable_sha,
                        course_id=action.course_id,
                    )
                    step_results.append({"index": index, "kind": action.kind, "result": res})
                elif action.kind == "timetable_display":
                    render_target = resolved_targets.get(index)
                    res = client.native_timetable_display(
                        action.course_id,
                        actuals=action.actuals,
                        delay_colors=action.delay_colors,
                        track_id=action.track_id,
                        delta_load=action.delta_load,
                        render_path=render_target,
                    )
                    step_results.append({
                        "index": index,
                        "kind": action.kind,
                        "render_path": str(render_target) if render_target is not None else None,
                        "render_sha256": sha256_file(render_target) if render_target and render_target.is_file() else None,
                        "result": res,
                    })

    verify_sources_unchanged(source_hashes)
    return {
        "project_directory": str(project_dir),
        "run_file": args.run_file,
        "source_sha256": member_hashes,
        "initial_output_readback": initial_output_readback,
        "initial_breakpoint_readback": initial_breakpoint_readback,
        "steps": step_results,
        "source_unchanged": True,
        "native_application_started": True,
    }


def manage_native_occupation_table(root: Path, args: NativeOccupationTableRequest) -> dict[str, Any]:
    project_dir = resolve_existing_dir(root, args.project_directory, field_name="project_directory")
    with workspace_job_dir(root, prefix="otai-live-occ-") as job_dir:
        staged_project, staged_runfile, source_hashes, member_hashes = stage_gui_run_project(
            job_dir,
            project_dir,
            args.run_file,
            expected_source_sha256=args.source_sha256,
        )
        doc_path = _resolve_staged_doc(staged_project, args.document)
        with owned_bridge_session(
            root,
            connect_timeout_s=min(args.timeout_s, 30.0),
            session_kwargs={"observe_runfile": staged_runfile, "gui_run": True},
        ) as (_, _, client):
            result = client.native_occupation_table(
                doc_path,
                action=args.action,
                edge_ids=args.edge_ids,
                group_names=args.group_names,
                label_id=args.label_id,
                skip_existing_edges=args.skip_existing_edges,
            )
    verify_sources_unchanged(source_hashes)
    return {
        "project_directory": str(project_dir),
        "run_file": args.run_file,
        "document": args.document,
        "source_sha256": member_hashes,
        "action": args.action,
        "occupation_result": result,
        "source_unchanged": True,
        "native_application_started": True,
    }


def apply_native_switch_defaults(root: Path, args: NativeSwitchDefaultsRequest) -> dict[str, Any]:
    source_path, source_sha = resolve_existing_file(
        root,
        args.source_path,
        expected_sha256=args.source_sha256,
        suffix=".opentrack",
    )
    output_path = (
        resolve_fresh_file(root, args.output_archive, suffix=".opentrack", field_name="output_archive")
        if args.output_archive
        else None
    )
    with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
        opened = client.open_document(source_path, open_without_images=True)
        doc_handle = int(opened["doc_handle"])
        result = client.switch_defaults_from_actual(
            source_sha,
            doc_handle=doc_handle,
            apply=args.apply,
        )
        saved_sha = None
        if output_path is not None:
            client.save_as(doc_handle, output_path)
            saved_sha = sha256_file(output_path)
    verify_sources_unchanged({source_path: source_sha})
    return {
        "source_path": str(source_path),
        "source_sha256": source_sha,
        "applied": args.apply,
        "switch_defaults_result": result,
        "saved": output_path is not None,
        "output_archive": str(output_path) if output_path is not None else None,
        "output_sha256": saved_sha,
        "source_unchanged": True,
        "native_application_started": True,
    }


def tool_definitions(root: Path):
    root_path = Path(root)
    return [
        (
            "opentrack_run_native_live_simulation_session",
            "Launch an isolated stock OpenTrack 1.7 interactive GUI simulation session and execute an ordered sequence of live dispatch actions: manual track state, signal fault/permission, turnout position, external course dispatch/traction cut, manual course driving, route setting/reservation, simulation time ratio, step simulation, occupation table, power/worksheet plots, Messages window search/locate, switch default capture, signal-lamp PNG capture, and actual-to-planned timetable export. Requires Windows, explicit software authorization, source_sha256 binding and allow_native_launch=true.",
            NativeLiveSimulationSessionRequest,
            lambda args: run_native_live_simulation_session(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_manage_native_occupation_table",
            "List, add, delete, invert, or highlight stock OpenTrack 1.7 occupation table groups on a SHA-bound worksheet in an owned editing session, saving mutations to a fresh .opentrack path. Requires allow_native_launch=true.",
            NativeOccupationTableRequest,
            lambda args: manage_native_occupation_table(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_apply_native_switch_defaults",
            "Read current stock turnout positions or invoke stock setAllSwitchDefaultPositions: in an owned editing session, saving applied changes to a fresh .opentrack archive. Requires allow_native_launch=true.",
            NativeSwitchDefaultsRequest,
            lambda args: apply_native_switch_defaults(root_path, args),
            False,
            False,
        ),
    ]
