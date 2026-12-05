"""Live stock OpenTrack 1.7 document lifecycle, sets, batch open, print, depot export, window layout and preferences."""

from __future__ import annotations

from pathlib import Path
import shutil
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
    resolve_existing_dir,
    resolve_existing_file,
    resolve_fresh_dir,
    resolve_fresh_file,
    sha256_file,
    verify_sources_unchanged,
)


class SessionDocumentInput(LiveInput):
    alias: str = Field(min_length=1, max_length=64, pattern=r"^[A-Za-z0-9_.-]+$")
    family: Literal["worksheet", "depot", "corridor", "simulation_network"] = "worksheet"
    source_path: LocalPathText
    source_sha256: SHA256Text
    open_without_images: bool = True


class AdoptWorksheetAction(LiveInput):
    kind: Literal["adopt_open_worksheet"]
    alias: str = Field(min_length=1, max_length=64)
    require_dirty: bool = True


class CheckpointWorksheetAction(LiveInput):
    kind: Literal["checkpoint_open_worksheet"]
    alias: str = Field(min_length=1, max_length=64)
    target_path: LocalPathText
    expected_live_sha256: SHA256Text | None = None
    archive_format: Literal["typedstream", "keyed"] = "typedstream"


class LiveWorksheetSessionAction(LiveInput):
    kind: Literal["live_worksheet_session"]
    action: Literal[
        "adopt_untitled",
        "inspect",
        "save",
        "edit_edge_length_candidate",
        "edit_edge_profile_candidate",
    ]
    alias: str | None = Field(default=None, min_length=1, max_length=64)
    window_number: int | None = Field(default=None, ge=0)
    expected_title: str | None = Field(default=None, max_length=240)
    expected_dirty: bool | None = None
    expected_live_sha256: SHA256Text | None = None
    target_path: LocalPathText | None = None
    edge_id: GraphicID | None = None
    expected_end_ids: list[GraphicID] | None = Field(default=None, max_length=4)
    before_length_m: int | None = Field(default=None, ge=1)
    after_length_m: int | None = Field(default=None, ge=1)
    before_profile: dict[str, int | float | bool | str | None] | None = None
    after_profile: dict[str, int | float | bool | str | None] | None = None


class SaveAllDocumentsAction(LiveInput):
    kind: Literal["save_all_documents"]
    action: Literal["inspect", "save"] = "inspect"
    documents: list[dict[str, Any]] | None = Field(default=None, max_length=64)


class WorksheetDocumentActionStep(LiveInput):
    kind: Literal["worksheet_document_action"]
    alias: str = Field(min_length=1, max_length=64)
    action: Literal["inspect", "refresh", "revert"] = "inspect"
    expected_dirty: bool | None = None
    confirm_discard: bool | None = None


class CloseLiveDocumentAction(LiveInput):
    kind: Literal["close_live_document"]
    action: Literal["list", "inspect", "close"] = "list"
    family: Literal["worksheet", "depot", "corridor"] | None = None
    alias: str | None = Field(default=None, min_length=1, max_length=64)
    window_number: int | None = Field(default=None, ge=0)
    close_token: int | None = Field(default=None, ge=0)
    expected_title: str | None = Field(default=None, max_length=240)
    expected_path: LocalPathText | None = None
    expected_dirty: bool | None = None
    decision: Literal["save", "discard", "cancel"] | None = None
    target_path: LocalPathText | None = None


class LiveDocumentEditAction(LiveInput):
    kind: Literal["native_live_document_edit"]
    family: Literal["depot", "simulation_network"]
    action: Literal["add_engine", "set_comment"]
    alias: str | None = Field(default=None, min_length=1, max_length=64)
    expected_title: str = Field(min_length=1, max_length=240)
    expected_path: LocalPathText | None = None
    expected_dirty: bool
    window_number: int | None = Field(default=None, ge=0)
    engine_name: str | None = Field(default=None, min_length=1, max_length=200)
    index: int | None = Field(default=None, ge=0)
    comment: str | None = Field(default=None, max_length=4000)


class CaptureFocusedWorksheetAction(LiveInput):
    kind: Literal["capture_focused_worksheet"]
    alias: str = Field(min_length=1, max_length=64)
    target_path: LocalPathText


class WindowLayoutAction(LiveInput):
    kind: Literal["native_window_layout"]
    action: Literal[
        "inspect",
        "arrange_in_front",
        "center_current",
        "center_documents",
        "center_panels",
        "minimize_current",
        "minimize_worksheets",
        "minimize_diagrams",
        "minimize_documents",
        "minimize_selected",
        "bring_to_front",
    ] = "inspect"
    window_numbers: list[int] | None = Field(default=None, max_length=64)
    expected_key_window_number: int | None = Field(default=None, ge=0)


LiveDocumentStep = Annotated[
    Union[
        AdoptWorksheetAction,
        CheckpointWorksheetAction,
        LiveWorksheetSessionAction,
        SaveAllDocumentsAction,
        WorksheetDocumentActionStep,
        CloseLiveDocumentAction,
        LiveDocumentEditAction,
        CaptureFocusedWorksheetAction,
        WindowLayoutAction,
    ],
    Field(discriminator="kind"),
]


class NativeLiveDocumentsRequest(LiveBridgeRequest):
    documents: list[SessionDocumentInput] = Field(default_factory=list, max_length=16)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    staging_directory: LocalPathText | None = None
    actions: list[LiveDocumentStep] = Field(min_length=1, max_length=64)

    @model_validator(mode="after")
    def require_staging_for_inplace_mutations(self):
        aliases = [doc.alias for doc in self.documents]
        if len(set(aliases)) != len(aliases):
            raise ValueError("Document aliases must be unique.")
        mutates_in_place = any(
            (step.kind == "save_all_documents" and step.action == "save")
            or (step.kind == "close_live_document" and step.decision == "save" and not step.target_path)
            or (step.kind == "live_worksheet_session" and step.action == "save" and not step.target_path)
            or step.kind == "native_live_document_edit"
            for step in self.actions
        )
        if mutates_in_place and self.documents and not self.staging_directory:
            raise ValueError(
                "In-place document save/edit actions require a fresh staging_directory so source files remain unchanged."
            )
        return self


class DatabaseExportSpec(LiveInput):
    family: Literal["depot", "trains", "courses", "timetable", "stations", "dest"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    live_archive_sha256: SHA256Text | None = None
    allow_empty: bool | None = None


class NativeExportAllDatabasesRequest(LiveBridgeRequest):
    action: Literal["inspect", "export"] = "inspect"
    catalogs: list[CatalogBinding] = Field(min_length=1, max_length=6)
    databases: list[DatabaseExportSpec] | None = Field(default=None, min_length=6, max_length=6)
    target_directory: LocalPathText | None = None

    @model_validator(mode="after")
    def validate_export(self):
        if self.action == "export":
            if not self.target_directory:
                raise ValueError("Exporting all databases requires a fresh target_directory.")
            if self.databases is None:
                raise ValueError("Exporting all databases requires the ordered 6-database specification.")
            expected_order = ["depot", "trains", "courses", "timetable", "stations", "dest"]
            if [item.family for item in self.databases] != expected_order:
                raise ValueError("databases must list all six families in order: depot, trains, courses, timetable, stations, dest.")
        return self


class NativeDepotDiagramExportRequest(LiveBridgeRequest):
    depot_path: LocalPathText
    depot_sha256: SHA256Text
    action: Literal["inspect", "export"] = "inspect"
    engine_index: int | None = Field(default=None, ge=0)
    format: Literal["eps", "tiff"] | None = None
    target_path: LocalPathText | None = None

    @model_validator(mode="after")
    def validate_export_fields(self):
        if self.action == "export" and (self.format is None or not self.target_path):
            raise ValueError("Exporting a depot diagram requires format ('eps' or 'tiff') and a fresh target_path.")
        return self


class DocumentSetMemberInput(LiveInput):
    path: LocalPathText
    sha256: SHA256Text | None = None


class NativeDocumentSetsRequest(LiveBridgeRequest):
    action: Literal["list", "capture", "save", "open", "delete", "delete_all"] = "list"
    open_documents: list[SessionDocumentInput] = Field(default_factory=list, max_length=16)
    name: str | None = Field(default=None, min_length=1, max_length=200)
    replace_existing: bool | None = None
    confirm_delete_all: bool | None = None
    conflict_policy: Literal["error", "keep_open"] | None = None
    members: list[DocumentSetMemberInput] | None = Field(default=None, max_length=64)


class BatchMemberInput(LiveInput):
    path: LocalPathText
    sha256: SHA256Text | None = None


class NativeDocumentBatchRequest(LiveBridgeRequest):
    action: Literal[
        "inspect_directory",
        "open_directory",
        "inspect_recent",
        "open_recent",
        "reopen_recent_fixture",
    ]
    directory: LocalPathText | None = None
    members: list[BatchMemberInput] | None = Field(default=None, max_length=64)

    @model_validator(mode="after")
    def validate_directory(self):
        if self.action in ("inspect_directory", "open_directory", "reopen_recent_fixture") and not self.directory:
            raise ValueError(f"Action '{self.action}' requires directory.")
        return self


class NativeDocumentPrintRequest(LiveBridgeRequest):
    family: Literal["worksheet", "corridor"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    action: Literal["inspect", "file"] = "inspect"
    output_path: LocalPathText | None = None
    first_page: int | None = Field(default=None, ge=1)
    last_page: int | None = Field(default=None, ge=1)
    scale: float | None = Field(default=None, gt=0.0, le=100.0)

    @model_validator(mode="after")
    def validate_print_file(self):
        if self.action == "file" and not self.output_path:
            raise ValueError("Printing to a PostScript file requires a fresh output_path.")
        if self.first_page is not None and self.last_page is not None and self.last_page < self.first_page:
            raise ValueError("last_page must be greater than or equal to first_page.")
        return self


class NativePreferencesSessionRequest(LiveBridgeRequest):
    action: Literal["inspect", "rebind", "import", "export"] = "inspect"
    directory: LocalPathText | None = None
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    source_path: LocalPathText | None = None
    source_sha256: SHA256Text | None = None
    output_path: LocalPathText | None = None
    panel_decision: Literal["save", "cancel"] | None = None
    project_effects: dict[str, Any] | None = None

    @model_validator(mode="after")
    def validate_action(self):
        if self.action == "import" and (not self.source_path or not self.source_sha256):
            raise ValueError("Preferences import requires source_path and source_sha256.")
        if self.action == "export" and self.panel_decision != "cancel" and not self.output_path:
            raise ValueError("Preferences export requires a fresh output_path unless panel_decision='cancel'.")
        return self


def manage_native_live_documents(root: Path, args: NativeLiveDocumentsRequest) -> dict[str, Any]:
    source_hashes: dict[Path, str] = {}
    staged_dir = (
        resolve_fresh_dir(root, args.staging_directory, field_name="staging_directory")
        if args.staging_directory
        else None
    )
    doc_records: dict[str, dict[str, Any]] = {}
    for doc in args.documents:
        suffix_map = {
            "worksheet": ".opentrack",
            "depot": ".depot",
            "corridor": ".otsimcor",
            "simulation_network": ".otsimnet",
        }
        src_path, src_sha = resolve_existing_file(
            root,
            doc.source_path,
            expected_sha256=doc.source_sha256,
            suffix=suffix_map[doc.family],
            field_name=f"documents[{doc.alias}]",
        )
        source_hashes[src_path] = src_sha
        active_path = src_path
        if staged_dir is not None:
            active_path = staged_dir / f"{doc.alias}{src_path.suffix}"
            shutil.copy2(src_path, active_path)
        doc_records[doc.alias] = {
            "family": doc.family,
            "source_path": src_path,
            "active_path": active_path,
            "source_sha256": src_sha,
            "open_without_images": doc.open_without_images,
        }

    prevalidated_targets: dict[int, Path] = {}
    for idx, step in enumerate(args.actions):
        if step.kind in ("checkpoint_open_worksheet", "capture_focused_worksheet"):
            prevalidated_targets[idx] = resolve_fresh_file(
                root, step.target_path, suffix=".opentrack", field_name=f"actions[{idx}].target_path"
            )
        elif step.kind in ("live_worksheet_session", "close_live_document") and step.target_path:
            prevalidated_targets[idx] = resolve_fresh_file(
                root, step.target_path, field_name=f"actions[{idx}].target_path"
            )

    step_results: list[dict[str, Any]] = []
    with owned_bridge_session(
        root,
        connect_timeout_s=min(args.timeout_s, 30.0),
    ) as (_, _, client):
        if args.catalogs:
            bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
        for alias, rec in doc_records.items():
            if rec["family"] == "depot":
                opened = client.open_depot_document(rec["active_path"], rec["source_sha256"])
            else:
                opened = client.open_document(rec["active_path"], open_without_images=rec["open_without_images"])
            rec["opened"] = opened
            rec["doc_handle"] = opened.get("doc_handle")
            rec["window_number"] = opened.get("window_number")

        for idx, step in enumerate(args.actions):
            if step.kind == "adopt_open_worksheet":
                rec = doc_records.get(step.alias)
                if rec is None:
                    raise APIError("UNKNOWN_DOCUMENT_ALIAS", f"Document alias '{step.alias}' was not declared.")
                res = client.adopt_open_worksheet(
                    rec["active_path"],
                    rec["source_sha256"],
                    require_dirty=step.require_dirty,
                )
                if res.get("doc_handle") is not None:
                    rec["doc_handle"] = res["doc_handle"]
                step_results.append({"index": idx, "kind": step.kind, "result": res})
            elif step.kind == "checkpoint_open_worksheet":
                rec = doc_records.get(step.alias)
                if rec is None or rec.get("doc_handle") is None:
                    raise APIError("UNKNOWN_DOCUMENT_ALIAS", f"Worksheet alias '{step.alias}' has no doc_handle.")
                res = client.checkpoint_open_worksheet(
                    int(rec["doc_handle"]),
                    prevalidated_targets[idx],
                    rec["source_sha256"],
                    expected_live_sha256=step.expected_live_sha256,
                    archive_format=step.archive_format,
                )
                step_results.append({"index": idx, "kind": step.kind, "result": res})
            elif step.kind == "live_worksheet_session":
                rec = doc_records.get(step.alias) if step.alias else None
                res = client.live_worksheet_session(
                    step.action,
                    doc_handle=int(rec["doc_handle"]) if rec and rec.get("doc_handle") is not None else None,
                    window_number=step.window_number,
                    expected_title=step.expected_title,
                    expected_dirty=step.expected_dirty,
                    expected_live_sha256=step.expected_live_sha256,
                    source_sha256=rec["source_sha256"] if rec else None,
                    target_path=prevalidated_targets.get(idx),
                    edge_id=step.edge_id,
                    expected_end_ids=step.expected_end_ids,
                    before_length_m=step.before_length_m,
                    after_length_m=step.after_length_m,
                    before_profile=step.before_profile,
                    after_profile=step.after_profile,
                )
                step_results.append({"index": idx, "kind": step.kind, "result": res})
            elif step.kind == "save_all_documents":
                res = client.save_all_documents(action=step.action, documents=step.documents)
                step_results.append({"index": idx, "kind": step.kind, "result": res})
            elif step.kind == "worksheet_document_action":
                rec = doc_records.get(step.alias)
                if rec is None or rec.get("doc_handle") is None:
                    raise APIError("UNKNOWN_DOCUMENT_ALIAS", f"Worksheet alias '{step.alias}' has no doc_handle.")
                res = client.worksheet_document_action(
                    int(rec["doc_handle"]),
                    step.action,
                    source_sha256=rec["source_sha256"],
                    expected_dirty=step.expected_dirty,
                    confirm_discard=step.confirm_discard,
                )
                if res.get("doc_handle") is not None:
                    rec["doc_handle"] = res["doc_handle"]
                step_results.append({"index": idx, "kind": step.kind, "result": res})
            elif step.kind == "close_live_document":
                rec = doc_records.get(step.alias) if step.alias else None
                expected_path = (
                    str(rec["active_path"])
                    if rec is not None and step.expected_path is None
                    else step.expected_path
                )
                res = client.close_live_document(
                    action=step.action,
                    family=step.family or (rec["family"] if rec and rec["family"] != "simulation_network" else None),
                    window_number=step.window_number if step.window_number is not None else (rec.get("window_number") if rec else None),
                    close_token=step.close_token,
                    expected_title=step.expected_title,
                    expected_path=expected_path,
                    expected_dirty=step.expected_dirty,
                    decision=step.decision,
                    source_sha256=rec["source_sha256"] if rec else None,
                    target_path=prevalidated_targets.get(idx),
                )
                step_results.append({"index": idx, "kind": step.kind, "result": res})
            elif step.kind == "native_live_document_edit":
                rec = doc_records.get(step.alias) if step.alias else None
                expected_path = str(rec["active_path"]) if rec is not None else (step.expected_path or "")
                if not expected_path:
                    raise APIError("INVALID_ARGUMENTS", "native_live_document_edit requires alias or expected_path.")
                res = client.native_live_document_edit(
                    family=step.family,
                    action=step.action,
                    expected_title=step.expected_title,
                    expected_path=expected_path,
                    expected_dirty=step.expected_dirty,
                    window_number=step.window_number if step.window_number is not None else (rec.get("window_number") if rec else None),
                    engine_name=step.engine_name,
                    index=step.index,
                    comment=step.comment,
                )
                step_results.append({"index": idx, "kind": step.kind, "result": res})
            elif step.kind == "capture_focused_worksheet":
                rec = doc_records.get(step.alias)
                if rec is None:
                    raise APIError("UNKNOWN_DOCUMENT_ALIAS", f"Worksheet alias '{step.alias}' was not declared.")
                res = client.call(
                    "capture_focused_worksheet",
                    {
                        "source_sha256": rec["source_sha256"],
                        "target_path": str(prevalidated_targets[idx]),
                    },
                )
                step_results.append({"index": idx, "kind": step.kind, "result": res})
            elif step.kind == "native_window_layout":
                res = client.native_window_layout(
                    step.action,
                    window_numbers=step.window_numbers,
                    expected_key_window_number=step.expected_key_window_number,
                )
                step_results.append({"index": idx, "kind": step.kind, "result": res})

    verify_sources_unchanged(source_hashes)
    staged_outputs = (
        {
            alias: {
                "path": str(rec["active_path"]),
                "sha256": sha256_file(rec["active_path"]) if rec["active_path"].is_file() else None,
            }
            for alias, rec in doc_records.items()
        }
        if staged_dir is not None
        else None
    )
    return {
        "staging_directory": str(staged_dir) if staged_dir is not None else None,
        "staged_outputs": staged_outputs,
        "steps": step_results,
        "source_unchanged": True,
        "native_application_started": True,
    }


def export_native_all_databases(root: Path, args: NativeExportAllDatabasesRequest) -> dict[str, Any]:
    source_hashes: dict[Path, str] = {}
    target_dir = (
        resolve_fresh_dir(root, args.target_directory, field_name="target_directory")
        if args.target_directory
        else None
    )
    db_payload = None
    if args.databases is not None:
        db_payload = []
        for spec in args.databases:
            path, digest = resolve_existing_file(
                root,
                spec.source_path,
                expected_sha256=spec.source_sha256,
                field_name=f"databases[{spec.family}]",
            )
            source_hashes[path] = digest
            entry: dict[str, Any] = {
                "family": spec.family,
                "source_path": str(path),
                "source_sha256": digest,
            }
            if spec.family in ("trains", "courses", "timetable", "stations"):
                entry["live_archive_sha256"] = spec.live_archive_sha256 or digest
                entry["allow_empty"] = bool(spec.allow_empty)
            db_payload.append(entry)

    with owned_bridge_session(
        root,
        connect_timeout_s=min(args.timeout_s, 30.0),
    ) as (_, _, client):
        bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
        result = client.export_all_databases(
            action=args.action,
            target_directory=target_dir,
            databases=db_payload,
        )
    verify_sources_unchanged(source_hashes)
    return {
        "action": args.action,
        "target_directory": str(target_dir) if target_dir is not None else None,
        "export_result": result,
        "source_unchanged": True,
        "native_application_started": True,
    }


def export_native_depot_diagram(root: Path, args: NativeDepotDiagramExportRequest) -> dict[str, Any]:
    depot_path, depot_sha = resolve_existing_file(
        root,
        args.depot_path,
        expected_sha256=args.depot_sha256,
        suffix=".depot",
        field_name="depot_path",
    )
    target_path = (
        resolve_fresh_file(
            root,
            args.target_path,
            suffix=f".{args.format}" if args.format else None,
            field_name="target_path",
        )
        if args.target_path
        else None
    )
    with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
        opened = client.open_depot_document(depot_path, depot_sha)
        inspected = client.depot_diagram_export(
            action="inspect",
            window_number=int(opened["window_number"]),
        )
        selected = None
        if args.engine_index is not None and int(inspected.get("engine_index", -1)) != args.engine_index:
            selected = client.select_depot_engine(
                window_number=int(inspected["window_number"]),
                expected_title=str(inspected["title"]),
                expected_path=str(inspected["path"]),
                expected_dirty=bool(inspected["dirty"]),
                expected_engine_index=int(inspected["engine_index"]),
                engine_index=args.engine_index,
            )
            inspected = client.depot_diagram_export(
                action="inspect",
                window_number=int(opened["window_number"]),
            )
        exported = None
        if args.action == "export":
            exported = client.depot_diagram_export(
                action="export",
                window_number=int(inspected["window_number"]),
                expected_title=str(inspected["title"]),
                expected_path=str(inspected["path"]),
                expected_dirty=bool(inspected["dirty"]),
                format=args.format,
                target_path=target_path,
            )
    verify_sources_unchanged({depot_path: depot_sha})
    return {
        "depot_path": str(depot_path),
        "depot_sha256": depot_sha,
        "inspected": inspected,
        "selected": selected,
        "exported": exported,
        "target_path": str(target_path) if target_path is not None else None,
        "target_sha256": sha256_file(target_path) if target_path and target_path.is_file() else None,
        "source_unchanged": True,
        "native_application_started": True,
    }


def manage_native_document_sets(root: Path, args: NativeDocumentSetsRequest) -> dict[str, Any]:
    source_hashes: dict[Path, str] = {}
    open_paths: list[tuple[Path, str, bool]] = []
    for doc in args.open_documents:
        path, digest = resolve_existing_file(
            root, doc.source_path, expected_sha256=doc.source_sha256, field_name=f"open_documents[{doc.alias}]"
        )
        source_hashes[path] = digest
        open_paths.append((path, digest, doc.open_without_images))
    member_payload = None
    if args.members is not None:
        member_payload = []
        for member in args.members:
            mpath, msha = resolve_existing_file(
                root, member.path, expected_sha256=member.sha256, field_name="members[].path"
            )
            source_hashes[mpath] = msha
            member_payload.append({"path": str(mpath), "sha256": msha})
    with owned_bridge_session(
        root,
        connect_timeout_s=min(args.timeout_s, 30.0),
    ) as (_, _, client):
        for path, _, no_img in open_paths:
            client.open_document(path, open_without_images=no_img)
        result = client.native_document_sets(
            args.action,
            name=args.name,
            replace_existing=args.replace_existing,
            confirm_delete_all=args.confirm_delete_all,
            conflict_policy=args.conflict_policy,
            members=member_payload,
        )
    verify_sources_unchanged(source_hashes)
    return {
        "action": args.action,
        "document_sets_result": result,
        "source_unchanged": True,
        "native_application_started": True,
    }


def open_native_document_batch(root: Path, args: NativeDocumentBatchRequest) -> dict[str, Any]:
    source_hashes: dict[Path, str] = {}
    directory = resolve_existing_dir(root, args.directory, field_name="directory") if args.directory else None
    member_payload = None
    if args.members is not None:
        member_payload = []
        for member in args.members:
            mpath, msha = resolve_existing_file(
                root, member.path, expected_sha256=member.sha256, field_name="members[].path"
            )
            source_hashes[mpath] = msha
            member_payload.append({"path": str(mpath), "sha256": msha})
    with owned_bridge_session(
        root,
        connect_timeout_s=min(args.timeout_s, 30.0),
    ) as (_, _, client):
        if args.action == "reopen_recent_fixture":
            result = client.call(
                "native_recent_documents_reopen_fixture",
                {"directory": str(directory)},
            )
        else:
            result = client.native_document_batch(
                args.action,
                directory=directory,
                members=member_payload,
            )
    verify_sources_unchanged(source_hashes)
    return {
        "action": args.action,
        "batch_result": result,
        "source_unchanged": True,
        "native_application_started": True,
    }


def print_native_document(root: Path, args: NativeDocumentPrintRequest) -> dict[str, Any]:
    suffix = ".opentrack" if args.family == "worksheet" else ".otsimcor"
    source_path, source_sha = resolve_existing_file(
        root,
        args.source_path,
        expected_sha256=args.source_sha256,
        suffix=suffix,
    )
    output_path = (
        resolve_fresh_file(root, args.output_path, suffix=(".ps", ".eps"), field_name="output_path")
        if args.output_path
        else None
    )
    with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
        opened = client.open_document(source_path, open_without_images=False)
        window_number = int(opened["window_number"])
        result = client.native_document_print(
            args.family,
            window_number,
            source_sha,
            action=args.action,
            output_path=output_path,
            first_page=args.first_page,
            last_page=args.last_page,
            scale=args.scale,
        )
    verify_sources_unchanged({source_path: source_sha})
    return {
        "family": args.family,
        "source_path": str(source_path),
        "source_sha256": source_sha,
        "print_result": result,
        "output_path": str(output_path) if output_path is not None else None,
        "output_sha256": sha256_file(output_path) if output_path and output_path.is_file() else None,
        "source_unchanged": True,
        "native_application_started": True,
    }


def manage_native_preferences(root: Path, args: NativePreferencesSessionRequest) -> dict[str, Any]:
    source_hashes: dict[Path, str] = {}
    directory = resolve_existing_dir(root, args.directory, field_name="directory") if args.directory else None
    src_path = None
    src_sha = None
    if args.source_path:
        src_path, src_sha = resolve_existing_file(
            root, args.source_path, expected_sha256=args.source_sha256, field_name="source_path"
        )
        source_hashes[src_path] = src_sha
    out_path = (
        resolve_fresh_file(root, args.output_path, field_name="output_path")
        if args.output_path
        else None
    )
    with owned_bridge_session(
        root,
        connect_timeout_s=min(args.timeout_s, 30.0),
    ) as (_, _, client):
        if args.action == "rebind":
            result = bind_catalog_preferences(
                root, client, args.catalogs, directory=directory, source_hashes=source_hashes
            )
        elif args.action == "export":
            started = client.native_preferences_session(
                "export",
                output_path=out_path,
                panel_decision=args.panel_decision or "save",
            )
            export_id = started.get("export_id")
            result = (
                poll_async_status(
                    lambda: client.native_preferences_session("export_result", export_id=int(export_id)),
                    timeout_s=min(args.timeout_s, 30.0),
                )
                if export_id is not None
                else started
            )
        elif args.action == "import":
            result = client.native_preferences_session(
                "import",
                source_path=src_path,
                source_sha256=src_sha,
                project_effects=args.project_effects,
            )
        else:
            result = client.native_preferences_session("inspect")
    verify_sources_unchanged(source_hashes)
    return {
        "action": args.action,
        "preferences_result": result,
        "output_path": str(out_path) if out_path is not None else None,
        "output_sha256": sha256_file(out_path) if out_path and out_path.is_file() else None,
        "isolated_preferences": False,
        "source_unchanged": True,
        "native_application_started": True,
    }


def tool_definitions(root: Path):
    root_path = Path(root)
    return [
        (
            "opentrack_manage_native_live_documents",
            "Open SHA-bound OpenTrack 1.7 worksheets, depots, corridors, or simulation networks in an owned session and run ordered live document operations: adopt dirty/untitled worksheet, checkpoint archive, Save All Documents, Refresh/Revert worksheet, Close Live Document (save/discard/cancel), live depot/simnet edits, focused worksheet capture, and Window Layout arrange/center/minimize. In-place save/edit actions require a fresh staging_directory. Requires allow_native_launch=true.",
            NativeLiveDocumentsRequest,
            lambda args: manage_native_live_documents(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_export_native_all_databases",
            "Inspect or invoke stock OpenTrack 1.7 Export all Databases across all six bound databases (depot, trains, courses, timetable, stations, dest) into a fresh target_directory using isolated preferences. Requires allow_native_launch=true.",
            NativeExportAllDatabasesRequest,
            lambda args: export_native_all_databases(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_export_native_depot_diagram",
            "Open a SHA-bound stock .depot file, optionally switch the active engine index, and inspect or export the visible native depot diagram canvas as lossless EPS or TIFF to a fresh target_path. Requires allow_native_launch=true.",
            NativeDepotDiagramExportRequest,
            lambda args: export_native_depot_diagram(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_manage_native_document_sets",
            "List, capture, save, open, delete, or delete-all named stock OpenTrack 1.7 Document Sets inside an isolated preferences session. Requires allow_native_launch=true.",
            NativeDocumentSetsRequest,
            lambda args: manage_native_document_sets(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_open_native_document_batch",
            "Inspect or batch-open all OpenTrack documents in a directory, inspect/open recent documents, or run the recent-documents reopen fixture inside an isolated session. Requires allow_native_launch=true.",
            NativeDocumentBatchRequest,
            lambda args: open_native_document_batch(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_print_native_document",
            "Inspect original page layout or invoke stock Print to PostScript file on a SHA-bound worksheet (.opentrack) or corridor (.otsimcor) into a fresh output_path. Requires allow_native_launch=true.",
            NativeDocumentPrintRequest,
            lambda args: print_native_document(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_manage_native_preferences",
            "Inspect, rebind catalogs, export, or import OpenTrack 1.7 Preferences inside an isolated defaults session without modifying the user's daily profile. Requires allow_native_launch=true.",
            NativePreferencesSessionRequest,
            lambda args: manage_native_preferences(root_path, args),
            False,
            False,
        ),
    ]
