"""Live stock OpenTrack 1.7 specialized format exchange, GModel databases, ProTim, OPN and partner diagnostics."""

from __future__ import annotations

from pathlib import Path
from typing import Annotated, Any, Literal, Union

from pydantic import Field, model_validator

from .runtime_live_common import (
    CatalogBinding,
    LiveBridgeRequest,
    LiveInput,
    LocalPathText,
    SHA256Text,
    WorksheetBinding,
    bind_catalog_preferences,
    owned_bridge_session,
    poll_async_status,
    resolve_existing_file,
    resolve_fresh_dir,
    resolve_fresh_file,
    sha256_file,
    verify_sources_unchanged,
)


class OtmlExportOp(LiveInput):
    kind: Literal["otml_export"]
    action: Literal["inspect", "start"] = "start"
    worksheets: list[WorksheetBinding] = Field(min_length=1, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    stations_sha256: SHA256Text | None = None
    stations_live_archive_sha256: SHA256Text | None = None
    target_path: LocalPathText | None = None
    panel_decision: Literal["save", "cancel"] = "save"


class NetvisioExportOp(LiveInput):
    kind: Literal["netvisio_export"]
    worksheets: list[WorksheetBinding] = Field(min_length=1, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    station_sha256: SHA256Text | None = None
    coordinate_mode: Literal["grid", "geographic"] = "grid"
    target_path: LocalPathText | None = None
    panel_decision: Literal["save", "cancel"] = "save"


class RtseOtdExportOp(LiveInput):
    kind: Literal["rtse_otd_export"]
    format: Literal["rtse", "otd"]
    worksheets: list[WorksheetBinding] = Field(min_length=1, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    target_path: LocalPathText


class TrafitNetworkExportOp(LiveInput):
    kind: Literal["trafit_network_export"]
    worksheets: list[WorksheetBinding] = Field(min_length=1, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    target_path: LocalPathText | None = None
    panel_decision: Literal["save", "cancel"] = "save"


class TrafitCoursesExportOp(LiveInput):
    kind: Literal["trafit_courses_export"]
    action: Literal["inspect", "start"] = "start"
    catalogs: list[CatalogBinding] = Field(min_length=1, max_length=6)
    courses_sha256: SHA256Text | None = None
    courses_live_archive_sha256: SHA256Text | None = None
    timetable_sha256: SHA256Text | None = None
    timetable_live_archive_sha256: SHA256Text | None = None
    target_path: LocalPathText | None = None
    panel_decision: Literal["save", "cancel"] = "save"


class TrenoNetworkExportOp(LiveInput):
    kind: Literal["treno_network_export"]
    worksheets: list[WorksheetBinding] = Field(min_length=1, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    target_path: LocalPathText


class TrenoBundleExportOp(LiveInput):
    kind: Literal["treno_bundle_export"]
    action: Literal["inspect", "start"] = "start"
    worksheets: list[WorksheetBinding] = Field(min_length=1, max_length=32)
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    courses_sha256: SHA256Text | None = None
    courses_live_archive_sha256: SHA256Text | None = None
    timetable_sha256: SHA256Text | None = None
    timetable_live_archive_sha256: SHA256Text | None = None
    dest_sha256: SHA256Text | None = None
    dest_live_archive_sha256: SHA256Text | None = None
    target_path: LocalPathText | None = None
    panel_decision: Literal["save", "cancel"] = "save"


SpecializedExportOperation = Annotated[
    Union[
        OtmlExportOp,
        NetvisioExportOp,
        RtseOtdExportOp,
        TrafitNetworkExportOp,
        TrafitCoursesExportOp,
        TrenoNetworkExportOp,
        TrenoBundleExportOp,
    ],
    Field(discriminator="kind"),
]


class NativeSpecializedExportRequest(LiveBridgeRequest):
    operation: SpecializedExportOperation


class TrafitNetworkImportOp(LiveInput):
    kind: Literal["trafit_network_import"]
    source_worksheet_path: LocalPathText
    source_worksheet_sha256: SHA256Text
    xml_path: LocalPathText
    xml_sha256: SHA256Text
    source_dest_path: LocalPathText
    source_dest_sha256: SHA256Text
    candidate_dest_path: LocalPathText
    output_archive: LocalPathText | None = None
    worksheet_dependencies: dict[str, Any] | None = None
    itinerary_conflicts: dict[str, Any] | None = None


class AeplanStockImportOp(LiveInput):
    kind: Literal["aeplan_stock_import"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    output_archive: LocalPathText | None = None


class AeplanStockSaveOrExportOp(LiveInput):
    kind: Literal["aeplan_stock_save", "aeplan_stock_export"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    worksheet_sha256: SHA256Text
    map_sha256: SHA256Text
    decision: Literal["save", "cancel"] = "save"
    target_path: LocalPathText | None = None


class BanverketStockImportOp(LiveInput):
    kind: Literal["banverket_stock_import"]
    seed_worksheet_path: LocalPathText
    seed_worksheet_sha256: SHA256Text
    source_path: LocalPathText
    source_sha256: SHA256Text
    table_sha256: SHA256Text | None = None
    selected_row_mask: list[bool] | list[int] | None = None
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    output_archive: LocalPathText | None = None


class EtcStockImportOp(LiveInput):
    kind: Literal["etc_stock_import"]
    seed_worksheet_path: LocalPathText
    seed_worksheet_sha256: SHA256Text
    source_path: LocalPathText
    source_sha256: SHA256Text
    table_sha256: SHA256Text | None = None
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    output_archive: LocalPathText | None = None


class LegacyInfrastructurePickerCancelOp(LiveInput):
    kind: Literal["legacy_infrastructure_picker_cancel"]
    seed_worksheet_path: LocalPathText
    seed_worksheet_sha256: SHA256Text
    format: int | str


LegacyImportOperation = Annotated[
    Union[
        TrafitNetworkImportOp,
        AeplanStockImportOp,
        AeplanStockSaveOrExportOp,
        BanverketStockImportOp,
        EtcStockImportOp,
        LegacyInfrastructurePickerCancelOp,
    ],
    Field(discriminator="kind"),
]


class NativeLegacyInfrastructureRequest(LiveBridgeRequest):
    operation: LegacyImportOperation


class NativeGModelDatabaseRequest(LiveBridgeRequest):
    action: Literal["inspect", "import", "export"]
    family: Literal["depot", "trains", "courses", "timetable", "stations"]
    bound_source_path: LocalPathText
    bound_source_sha256: SHA256Text
    gmodel_path: LocalPathText
    gmodel_sha256: SHA256Text | None = None
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)

    @model_validator(mode="after")
    def validate_gmodel_target(self):
        if self.action == "import" and not self.gmodel_sha256:
            raise ValueError("GModel import requires gmodel_sha256 to bind the input GModel file.")
        return self


class ProtimFilterOp(LiveInput):
    kind: Literal["protim_filter"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    target_path: LocalPathText
    reviewed_timetable_sha256: SHA256Text | None = None
    midnight_case: dict[str, Any] | None = None


class ProtimRoundtripOp(LiveInput):
    kind: Literal["protim_roundtrip"]
    source_path: LocalPathText
    source_sha256: SHA256Text
    source_profile: str | None = Field(default=None, max_length=120)
    reviewed_courses_sha256: SHA256Text | None = None
    reviewed_timetable_sha256: SHA256Text | None = None
    midnight_case: dict[str, Any] | None = None
    movement_line_case: dict[str, Any] | None = None


ProtimOperation = Annotated[Union[ProtimFilterOp, ProtimRoundtripOp], Field(discriminator="kind")]


class NativeProtimExchangeRequest(LiveBridgeRequest):
    catalogs: list[CatalogBinding] = Field(default_factory=list, max_length=6)
    operation: ProtimOperation


class NativeOpnAttachmentExportRequest(LiveBridgeRequest):
    worksheets: list[WorksheetBinding] = Field(min_length=1, max_length=32)
    catalogs: list[CatalogBinding] = Field(min_length=1, max_length=6)
    target_directory: LocalPathText


class NativePartnerDiagnosticsRequest(LiveBridgeRequest):
    operation: Literal["partner_mode_status", "puls_panels"] = "partner_mode_status"
    check_rtse_otd_startup: bool = False
    puls_action: Literal["settings", "control", "inspect", "close"] = "inspect"
    inspect_puls_mode: bool = False


def _open_docs(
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


def export_native_specialized_network(root: Path, args: NativeSpecializedExportRequest) -> dict[str, Any]:
    op = args.operation
    source_hashes: dict[Path, str] = {}
    target_path = (
        resolve_fresh_file(root, op.target_path, field_name="target_path")
        if getattr(op, "target_path", None)
        else None
    )
    session_kwargs: dict[str, Any] = {}
    if op.kind == "rtse_otd_export":
        if op.format == "rtse":
            session_kwargs["edit_rtse"] = True
        else:
            session_kwargs["edit_otd"] = True
    with owned_bridge_session(
        root,
        connect_timeout_s=min(args.timeout_s, 30.0),
        session_kwargs=session_kwargs,
    ) as (_, _, client):
        if getattr(op, "catalogs", None):
            bind_catalog_preferences(root, client, op.catalogs, source_hashes=source_hashes)
        docs = _open_docs(root, client, op.worksheets, source_hashes) if hasattr(op, "worksheets") else []
        first_doc = docs[0] if docs else None
        if op.kind == "otml_export":
            started = client.native_otml_export(
                op.action,
                doc_handle=first_doc["doc_handle"] if first_doc else None,
                source_sha256=first_doc["source_sha256"] if first_doc else None,
                target_path=target_path,
                documents=docs if len(docs) > 1 else None,
                stations_sha256=op.stations_sha256,
                stations_live_archive_sha256=op.stations_live_archive_sha256,
                panel_decision=op.panel_decision,
            )
            res = (
                poll_async_status(
                    lambda: client.native_otml_export("status", job_id=int(started["job_id"])),
                    timeout_s=min(args.timeout_s, 60.0),
                )
                if isinstance(started, dict) and started.get("job_id") is not None
                else started
            )
        elif op.kind == "netvisio_export":
            started = client.native_netvisio_export(
                "start",
                doc_handle=first_doc["doc_handle"],
                source_sha256=first_doc["source_sha256"],
                station_sha256=op.station_sha256,
                target_path=target_path,
                coordinate_mode=op.coordinate_mode,
                panel_decision=op.panel_decision,
                documents=docs if len(docs) > 1 else None,
            )
            res = (
                poll_async_status(
                    lambda: client.native_netvisio_export("status", job_id=int(started["job_id"])),
                    timeout_s=min(args.timeout_s, 60.0),
                )
                if isinstance(started, dict) and started.get("job_id") is not None
                else started
            )
        elif op.kind == "rtse_otd_export":
            started = client.native_rtse_otd_export(
                "start",
                format=op.format,
                doc_handle=first_doc["doc_handle"],
                source_sha256=first_doc["source_sha256"],
                target_path=target_path,
                documents=docs if len(docs) > 1 else None,
            )
            res = (
                poll_async_status(
                    lambda: client.native_rtse_otd_export("status", job_id=int(started["job_id"])),
                    timeout_s=min(args.timeout_s, 60.0),
                )
                if isinstance(started, dict) and started.get("job_id") is not None
                else started
            )
        elif op.kind == "trafit_network_export":
            started = client.native_trafit_network_export(
                "start",
                doc_handle=first_doc["doc_handle"],
                source_sha256=first_doc["source_sha256"],
                target_path=target_path,
                panel_decision=op.panel_decision,
                documents=docs if len(docs) > 1 else None,
            )
            res = (
                poll_async_status(
                    lambda: client.native_trafit_network_export("status", job_id=int(started["job_id"])),
                    timeout_s=min(args.timeout_s, 60.0),
                )
                if isinstance(started, dict) and started.get("job_id") is not None
                else started
            )
        elif op.kind == "trafit_courses_export":
            started = client.native_trafit_courses_export(
                op.action,
                courses_sha256=op.courses_sha256,
                courses_live_archive_sha256=op.courses_live_archive_sha256,
                timetable_sha256=op.timetable_sha256,
                timetable_live_archive_sha256=op.timetable_live_archive_sha256,
                target_path=target_path,
                panel_decision=op.panel_decision,
            )
            res = (
                poll_async_status(
                    lambda: client.native_trafit_courses_export("status", job_id=int(started["job_id"])),
                    timeout_s=min(args.timeout_s, 60.0),
                )
                if isinstance(started, dict) and started.get("job_id") is not None
                else started
            )
        elif op.kind == "treno_network_export":
            res = client.native_treno_network_export(docs, target_path)
        elif op.kind == "treno_bundle_export":
            started = client.native_treno_bundle_export(
                op.action,
                documents=docs,
                target_path=target_path,
                courses_sha256=op.courses_sha256,
                courses_live_archive_sha256=op.courses_live_archive_sha256,
                timetable_sha256=op.timetable_sha256,
                timetable_live_archive_sha256=op.timetable_live_archive_sha256,
                dest_sha256=op.dest_sha256,
                dest_live_archive_sha256=op.dest_live_archive_sha256,
                panel_decision=op.panel_decision,
            )
            res = (
                poll_async_status(
                    lambda: client.native_treno_bundle_export("status", job_id=int(started["job_id"])),
                    timeout_s=min(args.timeout_s, 60.0),
                )
                if isinstance(started, dict) and started.get("job_id") is not None
                else started
            )
    verify_sources_unchanged(source_hashes)
    return {
        "kind": op.kind,
        "result": res,
        "target_path": str(target_path) if target_path is not None else None,
        "target_sha256": sha256_file(target_path) if target_path and target_path.is_file() else None,
        "source_unchanged": True,
        "native_application_started": True,
    }


def import_native_legacy_infrastructure(root: Path, args: NativeLegacyInfrastructureRequest) -> dict[str, Any]:
    op = args.operation
    source_hashes: dict[Path, str] = {}
    if op.kind == "trafit_network_import":
        ws_path, ws_sha = resolve_existing_file(
            root, op.source_worksheet_path, expected_sha256=op.source_worksheet_sha256, suffix=".opentrack"
        )
        xml_path, xml_sha = resolve_existing_file(
            root, op.xml_path, expected_sha256=op.xml_sha256, field_name="xml_path"
        )
        dest_path, dest_sha = resolve_existing_file(
            root, op.source_dest_path, expected_sha256=op.source_dest_sha256, field_name="source_dest_path"
        )
        cand_dest = resolve_fresh_file(root, op.candidate_dest_path, field_name="candidate_dest_path")
        out_path = (
            resolve_fresh_file(root, op.output_archive, suffix=".opentrack", field_name="output_archive")
            if op.output_archive
            else None
        )
        source_hashes.update({ws_path: ws_sha, xml_path: xml_sha, dest_path: dest_sha})
        with owned_bridge_session(
            root, connect_timeout_s=min(args.timeout_s, 30.0)
        ) as (_, _, client):
            opened = client.open_document(ws_path, open_without_images=True)
            doc_handle = int(opened["doc_handle"])
            res = client.native_trafit_network_import(
                doc_handle,
                xml_path=xml_path,
                xml_sha256=xml_sha,
                source_worksheet_path=ws_path,
                source_worksheet_sha256=ws_sha,
                source_dest_path=dest_path,
                source_dest_sha256=dest_sha,
                candidate_dest_path=cand_dest,
                worksheet_dependencies=op.worksheet_dependencies,
                itinerary_conflicts=op.itinerary_conflicts,
            )
            out_sha = None
            if out_path is not None:
                client.save_as(doc_handle, out_path)
                out_sha = sha256_file(out_path)
        verify_sources_unchanged(source_hashes)
        return {
            "kind": op.kind,
            "result": res,
            "candidate_dest_path": str(cand_dest),
            "output_archive": str(out_path) if out_path is not None else None,
            "output_sha256": out_sha,
            "source_unchanged": True,
            "native_application_started": True,
        }
    if op.kind == "aeplan_stock_import":
        src_path, src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, field_name="source_path"
        )
        source_hashes[src_path] = src_sha
        out_path = (
            resolve_fresh_file(root, op.output_archive, suffix=".opentrack", field_name="output_archive")
            if op.output_archive
            else None
        )
        with owned_bridge_session(
            root,
            connect_timeout_s=min(args.timeout_s, 30.0),
            session_kwargs={"edit_aeplan": True},
        ) as (_, _, client):
            res = client.call(
                "native_aeplan_stock_import",
                {"source_path": str(src_path), "source_sha256": src_sha},
            )
            out_sha = None
            if out_path is not None and isinstance(res, dict) and res.get("doc_handle") is not None:
                client.save_as(int(res["doc_handle"]), out_path)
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
    if op.kind in ("aeplan_stock_save", "aeplan_stock_export"):
        src_path, src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, field_name="source_path"
        )
        source_hashes[src_path] = src_sha
        target_path = (
            resolve_fresh_file(root, op.target_path, field_name="target_path") if op.target_path else None
        )
        op_name = "native_aeplan_stock_save" if op.kind == "aeplan_stock_save" else "native_aeplan_stock_export"
        with owned_bridge_session(
            root,
            connect_timeout_s=min(args.timeout_s, 30.0),
            session_kwargs={"edit_aeplan": True},
        ) as (_, _, client):
            payload: dict[str, Any] = {
                "source_path": str(src_path),
                "worksheet_sha256": op.worksheet_sha256,
                "map_sha256": op.map_sha256,
                "decision": op.decision,
            }
            if target_path is not None:
                payload["target_path"] = str(target_path)
            res = client.call(op_name, payload)
        verify_sources_unchanged(source_hashes)
        return {
            "kind": op.kind,
            "result": res,
            "target_path": str(target_path) if target_path is not None else None,
            "target_sha256": sha256_file(target_path) if target_path and target_path.is_file() else None,
            "source_unchanged": True,
            "native_application_started": True,
        }
    if op.kind in ("banverket_stock_import", "etc_stock_import"):
        seed_path, seed_sha = resolve_existing_file(
            root, op.seed_worksheet_path, expected_sha256=op.seed_worksheet_sha256, suffix=".opentrack"
        )
        src_path, src_sha = resolve_existing_file(
            root, op.source_path, expected_sha256=op.source_sha256, field_name="source_path"
        )
        source_hashes.update({seed_path: seed_sha, src_path: src_sha})
        out_path = (
            resolve_fresh_file(root, op.output_archive, suffix=".opentrack", field_name="output_archive")
            if op.output_archive
            else None
        )
        op_name = "native_banverket_stock_import" if op.kind == "banverket_stock_import" else "native_etc_stock_import"
        with owned_bridge_session(
            root, connect_timeout_s=min(args.timeout_s, 30.0)
        ) as (_, _, client):
            if op.catalogs:
                bind_catalog_preferences(root, client, op.catalogs, source_hashes=source_hashes)
            opened = client.open_document(seed_path, open_without_images=True)
            doc_handle = int(opened["doc_handle"])
            payload = {
                "doc_handle": doc_handle,
                "source_path": str(src_path),
                "table_sha256": op.table_sha256 or src_sha,
            }
            if op.kind == "banverket_stock_import" and op.selected_row_mask is not None:
                payload["selected_row_mask"] = op.selected_row_mask
            res = client.call(op_name, payload)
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
    # legacy_infrastructure_picker_cancel
    seed_path, seed_sha = resolve_existing_file(
        root, op.seed_worksheet_path, expected_sha256=op.seed_worksheet_sha256, suffix=".opentrack"
    )
    source_hashes[seed_path] = seed_sha
    with owned_bridge_session(root, connect_timeout_s=min(args.timeout_s, 30.0)) as (_, _, client):
        opened = client.open_document(seed_path, open_without_images=True)
        res = client.call(
            "native_legacy_infrastructure_picker_cancel",
            {
                "doc_handle": int(opened["doc_handle"]),
                "format": op.format,
                "source_sha256": seed_sha,
            },
        )
    verify_sources_unchanged(source_hashes)
    return {"kind": op.kind, "result": res, "source_unchanged": True, "native_application_started": True}


def exchange_native_gmodel_database(root: Path, args: NativeGModelDatabaseRequest) -> dict[str, Any]:
    bound_path, bound_sha = resolve_existing_file(
        root, args.bound_source_path, expected_sha256=args.bound_source_sha256, field_name="bound_source_path"
    )
    source_hashes = {bound_path: bound_sha}
    if args.action == "export":
        gmodel_path = resolve_fresh_file(root, args.gmodel_path, field_name="gmodel_path")
        gmodel_sha = None
    else:
        gmodel_path, gmodel_sha = resolve_existing_file(
            root, args.gmodel_path, expected_sha256=args.gmodel_sha256, field_name="gmodel_path"
        )
        source_hashes[gmodel_path] = gmodel_sha
    with owned_bridge_session(
        root, connect_timeout_s=min(args.timeout_s, 30.0)
    ) as (_, _, client):
        if args.catalogs:
            bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
        payload: dict[str, Any] = {
            "action": args.action,
            "family": args.family,
            "bound_source_path": str(bound_path),
            "bound_source_sha256": bound_sha,
            "gmodel_path": str(gmodel_path),
        }
        if gmodel_sha is not None:
            payload["gmodel_sha256"] = gmodel_sha
        res = client.call("native_gmodel_database", payload)
    verify_sources_unchanged(source_hashes)
    return {
        "action": args.action,
        "family": args.family,
        "result": res,
        "gmodel_path": str(gmodel_path),
        "gmodel_sha256": sha256_file(gmodel_path) if gmodel_path.is_file() else None,
        "source_unchanged": True,
        "native_application_started": True,
    }


def run_native_protim_exchange(root: Path, args: NativeProtimExchangeRequest) -> dict[str, Any]:
    op = args.operation
    src_path, src_sha = resolve_existing_file(
        root, op.source_path, expected_sha256=op.source_sha256, field_name="operation.source_path"
    )
    source_hashes = {src_path: src_sha}
    target_path = None
    if op.kind == "protim_filter":
        target_path = resolve_fresh_file(root, op.target_path, field_name="operation.target_path")
    use_isolated = op.kind == "protim_filter" and op.reviewed_timetable_sha256 is None
    with owned_bridge_session(
        root, connect_timeout_s=min(args.timeout_s, 30.0), isolated_preferences=use_isolated
    ) as (_, _, client):
        if args.catalogs:
            bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
        if op.kind == "protim_filter":
            payload: dict[str, Any] = {
                "source_path": str(src_path),
                "source_sha256": src_sha,
                "target_path": str(target_path),
            }
            if op.reviewed_timetable_sha256 is not None:
                payload["reviewed_timetable_sha256"] = op.reviewed_timetable_sha256
            if op.midnight_case is not None:
                payload["midnight_case"] = op.midnight_case
            res = client.call("native_protim_filter", payload)
        else:
            payload = {"source_path": str(src_path)}
            for key in (
                "source_profile",
                "reviewed_courses_sha256",
                "reviewed_timetable_sha256",
                "midnight_case",
                "movement_line_case",
            ):
                val = getattr(op, key)
                if val is not None:
                    payload[key] = val
            res = client.call("native_protim_roundtrip", payload)
    verify_sources_unchanged(source_hashes)
    return {
        "kind": op.kind,
        "result": res,
        "target_path": str(target_path) if target_path is not None else None,
        "target_sha256": sha256_file(target_path) if target_path and target_path.is_file() else None,
        "source_unchanged": True,
        "native_application_started": True,
    }


def export_native_opn_attachments(root: Path, args: NativeOpnAttachmentExportRequest) -> dict[str, Any]:
    source_hashes: dict[Path, str] = {}
    target_dir = resolve_fresh_dir(root, args.target_directory, field_name="target_directory")
    cat_rows: list[dict[str, str]] = []
    for item in args.catalogs:
        path, sha = resolve_existing_file(
            root, item.source_path, expected_sha256=item.source_sha256, field_name=f"catalog[{item.family}]"
        )
        source_hashes[path] = sha
        cat_rows.append({"family": item.family, "path": str(path), "sha256": sha})
    with owned_bridge_session(
        root, connect_timeout_s=min(args.timeout_s, 30.0)
    ) as (_, _, client):
        bind_catalog_preferences(root, client, args.catalogs, source_hashes=source_hashes)
        docs = _open_docs(root, client, args.worksheets, source_hashes)
        res = client.call(
            "native_opn_attachment_export",
            {
                "doc_handle": docs[0]["doc_handle"],
                "source_sha256": docs[0]["source_sha256"],
                "documents": docs,
                "catalogs": cat_rows,
                "target_directory": str(target_dir),
            },
        )
    verify_sources_unchanged(source_hashes)
    return {
        "target_directory": str(target_dir),
        "result": res,
        "opn_integration_tested": False,
        "source_unchanged": True,
        "native_application_started": True,
    }


def inspect_native_partner_modes(root: Path, args: NativePartnerDiagnosticsRequest) -> dict[str, Any]:
    session_kwargs: dict[str, Any] = {}
    if args.inspect_puls_mode or args.operation == "puls_panels":
        session_kwargs["inspect_puls"] = True
    if session_kwargs.get("inspect_puls") and args.check_rtse_otd_startup:
        raise APIError(
            "INVALID_ARGUMENTS",
            "check_rtse_otd_startup cannot be combined with inspect_puls_mode.",
        )
    with owned_bridge_session(
        root,
        connect_timeout_s=min(args.timeout_s, 30.0),
        session_kwargs=session_kwargs,
    ) as (_, _, client):
        if args.operation == "partner_mode_status":
            res = client.native_partner_mode_status(check_rtse_otd_startup=args.check_rtse_otd_startup)
        else:
            res = client.native_puls_panels(args.puls_action)
    return {
        "operation": args.operation,
        "result": res,
        "partner_peer_tested": False,
        "isolated_preferences": False,
        "native_application_started": True,
    }


def tool_definitions(root: Path):
    root_path = Path(root)
    return [
        (
            "opentrack_export_native_specialized_network",
            "Invoke stock OpenTrack 1.7 specialized export flows into a fresh target_path using isolated preferences: OTML, Netvisio (grid or geographic), RTSE/OTD, trafIT network/courses, and Treno network/bundle exports. Requires allow_native_launch=true.",
            NativeSpecializedExportRequest,
            lambda args: export_native_specialized_network(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_import_native_legacy_infrastructure",
            "Invoke stock OpenTrack 1.7 specialized import/save flows on SHA-bound inputs: trafIT network import, AePlan stock import/save/export, Banverket/BVConsulting format-6 import, ETC format-4 import, and legacy infrastructure picker cancel probe. Requires allow_native_launch=true.",
            NativeLegacyInfrastructureRequest,
            lambda args: import_native_legacy_infrastructure(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_exchange_native_gmodel_database",
            "Inspect, import, or export stock OpenTrack 1.7 GModel databases across all five catalog families (depot, trains, courses, timetable, stations) inside an isolated preferences session. Requires allow_native_launch=true.",
            NativeGModelDatabaseRequest,
            lambda args: exchange_native_gmodel_database(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_run_native_protim_exchange",
            "Run stock OpenTrack 1.7 ProTim PIF filtering into a fresh target_path or ProTim PIF roundtrip import inside an isolated session. Requires allow_native_launch=true.",
            NativeProtimExchangeRequest,
            lambda args: run_native_protim_exchange(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_export_native_opn_attachments",
            "Export stock OpenTrack 1.7 OpenPowerNet railML rolling-stock and station input attachments into a fresh target_directory without mutating live documents or claiming external OPN co-simulation. Requires allow_native_launch=true.",
            NativeOpnAttachmentExportRequest,
            lambda args: export_native_opn_attachments(root_path, args),
            False,
            False,
        ),
        (
            "opentrack_inspect_native_partner_modes",
            "Inspect stock OpenTrack 1.7 external partner mode availability (PSM/OPN/PULS/OTD/RTSE) or open/inspect/close PULS settings and control panels in an isolated preferences session without modifying the user's daily profile. Requires allow_native_launch=true.",
            NativePartnerDiagnosticsRequest,
            lambda args: inspect_native_partner_modes(root_path, args),
            False,
            False,
        ),
    ]
