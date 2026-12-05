"""Change display profiles with stock setters and reconcile every affected aspect bank."""

import hashlib
import json
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Annotated, Literal

from pydantic import Field, StrictInt, model_validator

from .current_archive import path_functions, route_factory, writer
from .current_archive.bundle_tools import Source
from .current_archive.graph_references import incoming_counts
from .current_archive.itinerary_edit_tools import bound_dest_catalog, run_infrastructure_paths
from .current_archive.itinerary_lifecycle_tools import (
    ReviewedCourseItineraryReplacement as SignalMigrationCourseRebind,
    _check_course_references, _course_bindings, rebind_retiring_itinerary_choices,
)
from .current_archive.movement_edits import _movement_project
from .current_archive.multi_document.core import ident
from .current_archive.operation_tools import I32, Name
from .current_archive.route_lifecycle_tools import RouteLifecycle
from .current_archive.saved_geometry import _movement_manifest
from .current_archive.saved_geometry_tools import ReviewedMovementSpeedRebinding, RouteIncidentSelector, SpanIncidentRebindings
from .current_archive.saved_signal_incident_rebinding import rebind_migration_signal_incidents
from .current_archive.saved_signal_path_incident import (
    rebind_whole_movement_speed_incidents, review_whole_movement_speed_rebindings,
)
from .current_archive.saved_signal_removal import _incident_impacts
from .current_archive.saved_signal_station_review import review_retained_station_signals, verify_station_stop_profiles
from .current_archive.saved_span_incident_rebinding import rebind_span_incidents
from .current_archive.saved_track_replacement import _protection_manifest
from .current_archive.signal_operating_fields import _indication_records
from .current_archive.tools import Input, PathText, sha
from .errors import APIError
from .license_authorization import plain_path
from .current_archive.native_archive_readback import native_graph_fingerprint
from .runtime_throat_tools import NativeArchiveRequest, _archive_path, _load_bridge, _publish_native_archive


GraphicID = Annotated[StrictInt, Field(ge=0, le=2147483647)]
DisplayTag = Literal[1, 2, 4, 5, 6]
SignalType = Literal[1, 2, 3, 24, 25, 26, 27]
MAIN_TYPES = {1, 2, 24, 25, 26}
ACCELERATION_FORBIDDEN = 0x40
END_CLASSES = {"OTEndModel", "OTConnModel"}


class ConfigureNativeSignalDisplay(NativeArchiveRequest):
    signal_id: GraphicID
    end_id: GraphicID
    signal_name: str = Field(max_length=256)
    expected_signal_type: SignalType
    expected_show_type: DisplayTag
    show_type: DisplayTag
    signal_type: SignalType | None = None

    @model_validator(mode="after")
    def validate_transition(self):
        target_type = self.expected_signal_type if self.signal_type is None else self.signal_type
        if self.show_type == self.expected_show_type and target_type == self.expected_signal_type:
            raise ValueError("Select a different display tag or native signal type")
        if "\x00" in self.signal_name or len(self.signal_name.encode("utf-8")) > 256:
            raise ValueError("Use the exact saved Signal name, with at most 256 UTF-8 bytes")
        return self


def _is_cross_family(args):
    target = args.expected_signal_type if args.signal_type is None else args.signal_type
    return (target in MAIN_TYPES) != (args.expected_signal_type in MAIN_TYPES)


def _route_signal_id(endpoint, models):
    attached = endpoint.contents[11].value
    if attached is None:
        return None
    route_factory.layout(attached, "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
    signal_id = attached.contents[0].value
    if models.get(signal_id) is not attached or attached.contents[7].value is not endpoint:
        raise ValueError("A touched Route endpoint has inconsistent Signal ownership")
    return signal_id if attached.contents[8].values[0] in MAIN_TYPES else None


def _inspect_endpoint_routes(models, target_end, read_bank):
    records, identities = [], set()
    route_count = 0
    for owner in models.values():
        if writer.kind(owner) not in END_CLASSES:
            continue
        holder = owner.contents[15].value
        routes = [] if holder is None else route_factory.wrapper(holder, "OTRouteList")
        route_count += len(routes)
        if route_count > 200_000:
            raise ValueError("The source worksheet exceeds the reviewed Route enumeration budget")
        for route in routes:
            if writer.kind(route) != "OTRoute":
                raise ValueError("Unrecognized native object in a RouteList")
            ends = writer.elements(route.contents[0].value)
            if not ends or (ends[0] is not target_end and ends[-1] is not target_end):
                continue
            first, last = ends[0], ends[-1]
            first_id, last_id = first.contents[0].value, last.contents[0].value
            if first is not owner or models.get(first_id) is not first or models.get(last_id) is not last:
                raise ValueError("The affected Route does not have two exact local endpoints")
            if writer.kind(first) not in END_CLASSES or writer.kind(last) not in END_CLASSES:
                raise ValueError("The affected native Route does not end at a supported End")
            info = path_functions.info(route)
            if info["name"] is None:
                raise ValueError("An affected Route has no native array name")
            identity = (first_id, info["array_id"])
            if identity in identities or len(records) >= 256:
                raise ValueError("Affected local endpoint Routes exceed the limit or have ambiguous identities")
            identities.add(identity)
            records.append({
                "name": info["name"],
                "array_id": info["array_id"],
                "first_end_id": first_id,
                "last_end_id": last_id,
                "start_signal_id": _route_signal_id(first, models),
                "end_signal_id": _route_signal_id(last, models),
                "aspect_codes": read_bank(route, 4, route),
            })
    return records


def _expected_endpoint_receipts(before, after, args, target_type):
    records = []
    for old, new in zip(before["endpoint_routes"], after["endpoint_routes"], strict=True):
        identity = {key: old[key] for key in ("name", "array_id", "first_end_id", "last_end_id")}
        if any(new[key] != value for key, value in identity.items()) or old["aspect_codes"] != new["aspect_codes"]:
            raise ValueError("A touched Route's identity or indication bank changed")
        expected = {
            key: (args.signal_id if target_type in MAIN_TYPES else None) if old[end_key] == args.end_id else old[key]
            for key, end_key in (("start_signal_id", "first_end_id"), ("end_signal_id", "last_end_id"))
        }
        if any(new[key] != value for key, value in expected.items()):
            raise ValueError("Saved Route endpoint Signal roles differ from the native family transition")
        records.append({
            **identity,
            "start_signal_id_before": old["start_signal_id"],
            "end_signal_id_before": old["end_signal_id"],
            "start_signal_id_after": new["start_signal_id"],
            "end_signal_id_after": new["end_signal_id"],
            "aspects_before": old["aspect_codes"],
            "aspects_after": new["aspect_codes"],
        })
    return records


def _inspect_state(raw, args, *, inspect_endpoint_routes=True):
    root, _ = writer.load_next_compatible(raw)
    _, models = route_factory.document(root)
    signal, end = models[args.signal_id], models[args.end_id]
    route_factory.layout(signal, "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
    route_factory.layout(end, "OTEndModel", 7, route_factory.END, graphic=True)
    name = writer.string(signal.contents[13].value) or ""
    if name != args.signal_name or signal.contents[7].value is not end or end.contents[11].value is not signal:
        raise ValueError("Signal name or reciprocal End ownership differs")

    route_list = end.contents[15].value
    routes = [] if route_list is None else route_factory.wrapper(route_list, "OTRouteList")
    if len(routes) > 256 or (signal.contents[8].values[0] not in MAIN_TYPES and routes):
        raise ValueError("Expected at most 256 local Routes originating at a main/combined Signal")

    counts = incoming_counts(root)

    def read_bank(entity, slot, owner):
        holder = entity.contents[slot].value
        if holder is None:
            return []
        rows, codes = _indication_records(holder, owner)
        if counts[id(holder)] != 1 or counts[id(holder.contents[0].value)] != 1:
            raise ValueError("The native indication bank has another observer")
        if any(counts[id(row)] != 1 for row in rows):
            raise ValueError("A native indication record is shared with another bank")
        return codes

    signal_codes = read_bank(signal, 10, end)
    records = []
    for route in routes:
        info = path_functions.info(route)
        ends = writer.elements(route.contents[0].value)
        if info["start_id"] != args.end_id or not ends or ends[0] is not end:
            raise ValueError("Expected each converted Route to have the selected local End as its origin")
        records.append({
            "array_id": info["array_id"],
            "name": info["name"],
            "end_ids": [item.contents[0].value for item in ends],
            "aspect_codes": read_bank(route, 4, route),
        })
    if len({row["array_id"] for row in records}) != len(records):
        raise ValueError("Native route array IDs are not unique at the selected End")

    state = {
        "signal_id": args.signal_id,
        "end_id": args.end_id,
        "signal_name": name,
        "signal_type": signal.contents[8].values[0],
        "show_type": signal.contents[9].values[0],
        "signal_aspect_codes": signal_codes,
        "routes": records,
    }

    cross_family = _is_cross_family(args)
    if cross_family:
        state["acceleration_forbidden"] = bool(signal.contents[9].values[2] & ACCELERATION_FORBIDDEN)
        if inspect_endpoint_routes:
            state["endpoint_routes"] = _inspect_endpoint_routes(models, end, read_bank)
        signal.contents[9].values[2] &= ~ACCELERATION_FORBIDDEN

    signal.contents[8].values[0] = 0
    if not cross_family or args.expected_show_type != args.show_type:
        signal.contents[9].values[0] = 0
        signal.contents[10].value = None
    if not cross_family:
        for route in routes:
            route.contents[4].value = None
    state["protected_graphic_graph_sha256"] = native_graph_fingerprint(root.contents[2].value)
    return state


def _verify_native_signal_display(raw, args, live, before, *, worksheet_count=1):
    target_type = args.expected_signal_type if args.signal_type is None else args.signal_type
    cross_family = _is_cross_family(args)
    try:
        after = _inspect_state(raw, args)
        expected_live = {
            "signal_id": args.signal_id,
            "end_id": args.end_id,
            "signal_name": args.signal_name,
            "previous_signal_type": before["signal_type"],
            "previous_show_type": before["show_type"],
            "signal_type": target_type,
            "show_type": args.show_type,
            "signal_aspects_before": before["signal_aspect_codes"],
            "signal_aspects_after": after["signal_aspect_codes"],
            "routes": [
                {
                    "array_id": old["array_id"],
                    "aspects_before": old["aspect_codes"],
                    "aspects_after": new["aspect_codes"],
                }
                for old, new in zip(before["routes"], after["routes"], strict=True)
            ],
        }
        if cross_family:
            if after["acceleration_forbidden"]:
                raise ValueError("The original Inspector acceleration flag reset differs in the saved Signal")
            expected_live.update({
                "cross_family": True,
                "acceleration_forbidden_before": before["acceleration_forbidden"],
                "acceleration_forbidden_after": after["acceleration_forbidden"],
                "endpoint_routes": _expected_endpoint_receipts(before, after, args, target_type),
            })
        if worksheet_count > 1:
            expected_live["bound_worksheet_count"] = worksheet_count
        if (
            after["signal_type"] != target_type or after["show_type"] != args.show_type
            or after["protected_graphic_graph_sha256"] != before["protected_graphic_graph_sha256"]
            or live != expected_live
        ):
            raise ValueError("Original and persisted Signal/Route aspect banks or protected graphic graph differ")
    except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError) as exc:
        raise APIError("NATIVE_SIGNAL_DISPLAY_READBACK_REJECTED", "The original save did not match the audited conversion.", str(exc)[:500]) from exc
    return {
        "before": before,
        "after": after,
        "graphic_graph_preserved": True,
        "original_aspect_bank_readback_verified": True,
    }


def configure_native_signal_display(root: Path, args: ConfigureNativeSignalDisplay):
    try:
        source = _archive_path(args.seed_archive).read_bytes()
        if hashlib.sha256(source).hexdigest() != args.seed_sha256:
            raise ValueError("The seed worksheet differs from the supplied SHA-256")
        before = _inspect_state(source, args)
    except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError) as exc:
        raise APIError("NATIVE_SIGNAL_DISPLAY_SOURCE_REJECTED", "Could not bind the exact saved Signal and its aspect owners.", str(exc)[:500]) from exc
    if before["signal_type"] != args.expected_signal_type or before["show_type"] != args.expected_show_type:
        raise APIError("NATIVE_SIGNAL_DISPLAY_SOURCE_REJECTED", "Saved Signal type or display differs from the requested precondition.")
    if _is_cross_family(args) and before["routes"]:
        raise APIError(
            "SIGNAL_RETYPING_REQUIRES_ROUTE_RETIREMENT",
            "The selected Route signal owns originating Routes. Review their retirement before changing signal family.",
        )

    def mutate(_bridge, client, handle):
        request = args.model_dump(include={
            "signal_id", "end_id", "signal_name", "expected_signal_type",
            "expected_show_type", "show_type", "signal_type",
        }, exclude_none=True)
        request["doc_handle"] = handle
        return client.call("configure_signal_display", request)

    def verify(path, live):
        return _verify_native_signal_display(path.read_bytes(), args, live, before)

    return _publish_native_archive(root, args, mutate, verify, open_without_images=False)


class ReviewedRouteRetirement(Input):
    document: Name
    name: Name
    array_id: I32
    start_id: GraphicID

    def identity(self):
        return self.document, self.name, self.array_id, self.start_id


class ReviewedRouteContinuationRetirement(ReviewedRouteRetirement):
    connector_end_id: GraphicID

    def identity(self):
        return (*super().identity(), self.connector_end_id)


class ReviewedItineraryRetirement(Input):
    document: Name
    name: Name

    def identity(self):
        return self.document, self.name


class SignalFamilyRetirementReview(Input):
    routes: list[ReviewedRouteRetirement] = Field(min_length=1, max_length=256)
    paths: list[ReviewedRouteRetirement] = Field(max_length=10000)
    itineraries: list[ReviewedItineraryRetirement] = Field(max_length=10000)
    continuations: list[ReviewedRouteContinuationRetirement] = Field(default_factory=list, max_length=256)

    @model_validator(mode="after")
    def unique_identities(self):
        for rows in (self.routes, self.paths, self.itineraries, self.continuations):
            if len({row.identity() for row in rows}) != len(rows):
                raise ValueError("An approved retirement identity was repeated")
        return self


class SignalMigrationIncidentRebind(Input):
    name: Name
    expected_kind: Literal[2, 10, 11]
    expected_signal_ids: list[GraphicID] = Field(min_length=1, max_length=256)
    replacement_signal_id: GraphicID
    replacement_end_id: GraphicID
    replacement_signal_name: str = Field(max_length=256)


class MigrateNativeSignalFamily(Input):
    project_run: Source
    documents: dict[Name, Source] = Field(min_length=1, max_length=32)
    target_document: Name
    dest_catalog: Source
    courses: Source
    signal_id: GraphicID
    end_id: GraphicID
    signal_name: str = Field(max_length=256)
    expected_signal_type: Literal[1, 2, 24, 25, 26]
    signal_type: Literal[3, 27]
    expected_show_type: DisplayTag
    show_type: DisplayTag
    preview_only: bool = True
    target_directory: PathText | None = None
    allow_native_launch: bool = False
    review_sha256: Annotated[str, Field(pattern=r"^[0-9a-f]{64}$")] | None = None
    approved_retirements: SignalFamilyRetirementReview | None = None
    retirement_scope: Literal["outgoing", "stock_confirmed"] = "outgoing"
    course_rebindings: list[SignalMigrationCourseRebind] = Field(default_factory=list, max_length=4096)
    route_span_incident_rebindings: SpanIncidentRebindings = Field(default_factory=list)
    direct_incident_rebindings: list[ReviewedMovementSpeedRebinding] = Field(default_factory=list, max_length=100)
    signal_incident_rebindings: list[SignalMigrationIncidentRebind] = Field(default_factory=list, max_length=100)

    @model_validator(mode="after")
    def bind_migration(self):
        if self.target_document not in self.documents:
            raise ValueError("Select the exact run-bound worksheet")
        if len(self.documents) > 1 and self.retirement_scope != "stock_confirmed":
            raise ValueError("A multi-worksheet Signal downgrade must review every Route with the selected endpoint")
        if len({item.course_id for item in self.course_rebindings}) != len(self.course_rebindings):
            raise ValueError("Review each affected Course once")
        for review in self.route_span_incident_rebindings:
            if not isinstance(review.expected_selector, RouteIncidentSelector) or not isinstance(
                    review.replacement_selector, RouteIncidentSelector):
                raise ValueError("Signal migration takes only Route-span incident selectors")
        if "\x00" in self.signal_name or len(self.signal_name.encode("utf-8")) > 256:
            raise ValueError("Use the exact saved Signal name, with at most 256 UTF-8 bytes")
        if not self.preview_only and (
            not self.allow_native_launch or self.target_directory is None
            or self.review_sha256 is None or self.approved_retirements is None
        ):
            raise ValueError("Publication requires native permission, the review hash, exact retirements and a fresh target")
        return self


def _migration_approvals(report):
    def select(rows, keys):
        return [{key: row[key] for key in keys} for row in rows]

    return {
        "routes": select(report["routes"], ("document", "name", "array_id", "start_id")),
        "paths": select(report["paths"], ("document", "name", "array_id", "start_id")),
        "itineraries": select(report["itineraries_and_dest_info"], ("document", "name")),
        "continuations": select(report["continuations"], ("document", "name", "array_id", "start_id", "connector_end_id")),
    }


def _migration_movements(project):
    movements = _movement_manifest(project)
    protection = {}
    for document in project.roots:
        protection.update(_protection_manifest(project, document))
    aspects = {}
    for route in project.routes:
        owner = project.owners[id(route)]
        holder = route.contents[4].value
        aspects[(owner, ident(route))] = _indication_records(holder, route)[1] if holder is not None else []
    return movements, protection, aspects


def _retained_movements(state, approvals):
    retired_routes = {row.identity() for row in approvals.routes}
    retired_paths = {row.identity() for row in approvals.paths}
    retired_itineraries = {row.identity() for row in approvals.itineraries}
    retired_route_objects = {((row.document, row.start_id), (row.name, row.array_id, row.start_id))
                             for row in approvals.routes}
    retired_route_objects.update(
        ((row.document, row.connector_end_id), (row.name, row.array_id, row.start_id))
        for row in approvals.continuations
    )
    movements, protection, aspects = state
    return (
        {
            key: entry
            for key, entry in movements.items()
            if not (
                (key[0] == "route" and (key[1][0], *key[2]) in retired_routes)
                or (key[0] == "path" and (key[1][0], *key[2]) in retired_paths)
                or (key[0] == "itinerary" and (key[1][0], key[2][0]) in retired_itineraries)
            )
        },
        {key: entry for key, entry in protection.items()
         if key[1] != "OTRoute" or (key[0], key[2]) not in retired_route_objects},
        {key: codes for key, codes in aspects.items() if key not in retired_route_objects},
    )


def _native_multidoc_signal(root, folder, documents, filenames, args, transition):
    bridge_root = Path(__file__).resolve().parents[3] / "native-runtime-bridge"
    launcher, stock = bridge_root / "out/ot-runtime-bridge.exe", root / "OpenTrack.app/OpenTrack.exe"
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix(".dll"), stock)):
        raise APIError("NATIVE_BRIDGE_UNAVAILABLE", "Build the local bridge and configure the original installation.")
    bridge = _load_bridge(bridge_root / "python")
    target = args.target_document

    def stage(directory, members):
        directory.mkdir()
        files = {name: _archive_path(str(directory / filenames[name])) for name in members}
        if len(set(files.values())) != len(files) or any(len(str(path)) > 240 for path in files.values()):
            raise ValueError("The original session requires distinct short .opentrack filenames")
        for name, path in files.items():
            with path.open("xb") as stream:
                stream.write(members[name])
        return files

    def open_bound(client, files, digests):
        for name, path in files.items():
            client.open_document(path, open_without_images=False)
        return {name: client.adopt_open_worksheet(path, digests[name], require_dirty=False)
                for name, path in files.items()}

    def checkpoint(client, binding, source_sha, output):
        receipt = client.checkpoint_open_worksheet(binding["doc_handle"], output, source_sha)
        raw = output.read_bytes()
        if sha(raw) != receipt["live_sha256"] or receipt["archive_format"] != "typedstream":
            raise ValueError("The original live checkpoint does not match the saved archive")
        return raw

    def native_graphs(client, bound):
        result = {}
        for name, binding in bound.items():
            graph = client.snapshot_graph(binding["doc_handle"])
            violations = bridge.verify_snapshot_invariants(graph)
            if violations:
                raise ValueError(f"Original live worksheet {name!r} has inconsistent native topology")
            result[name] = {section: {row["id"]: row for row in graph[section]}
                            for section in ("ends", "edges", "elements")}
        return result

    peer_names = [name for name in documents if name != target]
    before = _inspect_state(documents[target], args)
    if before["routes"] or before["endpoint_routes"]:
        raise ValueError("The multi-worksheet candidate still contains a saved Route at the selected Signal")
    original_paths = stage(folder / "edit", documents)
    staged_hashes = {name: sha(raw) for name, raw in documents.items()}
    shadow = folder / "observed"
    shadow.mkdir()
    try:
        with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
            bound = open_bound(client, original_paths, staged_hashes)
            if any(row["dirty"] for row in bound.values()):
                raise ValueError("The original candidate repaired or changed a bound worksheet while opening it")
            peer_checkpoints = {
                name: writer.fingerprint(writer.load_next_compatible(checkpoint(
                    client, bound[name], staged_hashes[name], shadow / f"before-{index}.opentrack",
                ))[0]) for index, name in enumerate(peer_names)
            }
            live = client.call("configure_signal_display", {
                **transition, "doc_handle": bound[target]["doc_handle"],
                "documents": [{"doc_handle": row["doc_handle"], "source_sha256": staged_hashes[name]}
                              for name, row in bound.items()],
            })
            modified = checkpoint(client, bound[target], staged_hashes[target], shadow / "result.opentrack")
            after_graphs = native_graphs(client, bound)
            for index, name in enumerate(peer_names):
                raw = checkpoint(client, bound[name], staged_hashes[name], shadow / f"after-{index}.opentrack")
                if writer.fingerprint(writer.load_next_compatible(raw)[0]) != peer_checkpoints[name]:
                    raise ValueError(f"Unedited native worksheet {name!r} changed during Signal conversion")

        verified = _verify_native_signal_display(modified, args, live, before, worksheet_count=len(documents))
        revised = {**documents, target: modified}
        reopen_paths = stage(folder / "reopen", revised)
        with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
            reopened = open_bound(client, reopen_paths, {name: sha(raw) for name, raw in revised.items()})
            if any(row["dirty"] for row in reopened.values()) or native_graphs(client, reopened) != after_graphs:
                raise ValueError("A fresh original process loaded a different candidate worksheet network")
            reopened_target = checkpoint(client, reopened[target], sha(modified), shadow / "reopened.opentrack")
            if writer.fingerprint(writer.load_next_compatible(reopened_target)[0]) != writer.fingerprint(
                    writer.load_next_compatible(modified)[0]):
                raise ValueError("The original network reopened a different saved Signal or worksheet graph")
        if any(sha(path.read_bytes()) != staged_hashes[name] for name, path in original_paths.items()):
            raise ValueError("An original candidate baseline was changed on disk")
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc)) from exc

    return modified, {
        **verified, "native_receipt": live, "output_sha256": sha(modified),
        "bound_worksheet_count": len(documents), "native_peer_checkpoints_unchanged": len(peer_names),
        "fresh_native_reopen_verified": True,
    }


class SignalFamilyMigration(RouteLifecycle):
    def migrate(self, args):
        inputs = {name: self.checked(spec) for name, spec in args.documents.items()}
        run_path, run, scope_check, scope = self.checked_document_list(args, inputs)
        dest_path, dest, _, _ = self.checked(args.dest_catalog)
        bound_dest_catalog(self, run_path, run, dest_path)
        courses = self.bound_courses(args, run_path, run)
        (course_path, course), = courses.items()
        source_path = inputs[args.target_document][0]
        dependencies = {run_path: run, dest_path: dest, **courses,
                        **{item[0]: item[1] for item in inputs.values()}}
        target = self.path(args.target_directory) if args.target_directory is not None else None
        if target is not None and (target.is_relative_to(run_path.parent) or run_path.is_relative_to(target)):
            raise APIError("DOCUMENT_SCOPE", "Choose a replacement bundle directory outside the source project")

        def recheck():
            for path, blob in dependencies.items():
                if self.secure_bytes(path) != blob:
                    raise APIError("SOURCE_CHANGED", "A run-bound migration input changed", str(path.relative_to(self.root)))
            scope_check()

        transition = args.model_dump(include={
            "signal_id", "end_id", "signal_name", "expected_signal_type", "signal_type",
            "expected_show_type", "show_type",
        })
        documents = {name: item[1] for name, item in inputs.items()}
        document_paths = run_infrastructure_paths(run)
        try:
            result = self._review_migration(args, transition, documents, document_paths, dest, course, run)
        except (ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError) as exc:
            raise APIError("NATIVE_SIGNAL_MIGRATION_REVIEW_REJECTED", str(exc)[:500]) from exc
        report, approvals, staged, staged_dest, staged_course, expected, stop_profiles = result
        recheck()
        if args.preview_only:
            return {**report, "preview_only": True, "saved": False, "native_application_started": False}
        if report["blockers"]:
            raise APIError("NATIVE_SIGNAL_MIGRATION_BLOCKED", "Resolve the migration blockers first.", report["blockers"])
        if args.review_sha256 != report["review_sha256"] or not all(
            {item.identity() for item in getattr(args.approved_retirements, group)}
            == {item.identity() for item in getattr(approvals, group)}
            for group in ("routes", "paths", "itineraries", "continuations")
        ):
            raise APIError("NATIVE_SIGNAL_MIGRATION_STALE_REVIEW", "The review hash or one or more exact retirements differ.")
        if sys.platform != "win32":
            raise APIError("NATIVE_BRIDGE_UNAVAILABLE", "The original Signal transition requires Windows.")
        if target.exists() or not target.parent.is_dir() or not plain_path(target):
            raise APIError("PATH_POLICY_REJECTED", "Use a fresh bundle directory within an existing plain parent.")

        candidate = {**documents, **staged}
        filenames = {name: item[0].name for name, item in inputs.items()}
        final_dest = staged_dest if staged_dest is not None else dest
        try:
            with TemporaryDirectory(prefix="sig-", dir=target.parent) as temporary:
                folder = Path(temporary)
                if len(candidate) > 1:
                    modified, native = _native_multidoc_signal(
                        self.root, folder, candidate, filenames, args, transition,
                    )
                else:
                    seed = _archive_path(str(folder / source_path.name))
                    native_path = _archive_path(str(folder / "out" / source_path.name))
                    if len(str(native_path)) > 240:
                        raise ValueError("The staged native worksheet path exceeds 240 characters")
                    native_path.parent.mkdir()
                    seed_blob = candidate[args.target_document]
                    with seed.open("xb") as archive:
                        archive.write(seed_blob)
                    native = configure_native_signal_display(self.root, ConfigureNativeSignalDisplay(
                        seed_archive=str(seed), seed_sha256=sha(seed_blob), output_archive=str(native_path),
                        allow_native_launch=True, **transition,
                    ))
                    modified = native_path.read_bytes()
                    native.pop("output_archive")
                if sha(modified) != native["output_sha256"]:
                    raise ValueError("The original saved worksheet changed before bundle verification")
                candidate[args.target_document] = modified
                self._verify_movements(candidate, final_dest, document_paths,
                                       staged_course if staged_course is not None else course, expected, stop_profiles)
        except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError) as exc:
            raise APIError("NATIVE_SIGNAL_MIGRATION_STAGE_FAILED", str(exc)[:500]) from exc

        members = {filenames[name]: candidate[name] for name in staged}
        replacements = {filenames[name]: inputs[name][0].relative_to(self.root).as_posix()
                        for name in staged}
        if staged_dest is not None:
            members[dest_path.name] = staged_dest
            replacements[dest_path.name] = dest_path.relative_to(self.root).as_posix()
        if staged_course is not None:
            members[course_path.name] = staged_course
            replacements[course_path.name] = course_path.relative_to(self.root).as_posix()
        manifest = {
            "format": "opentrack-native-signal-family-migration-v1",
            "files": {name: {"sha256": sha(blob), "bytes": len(blob)} for name, blob in members.items()},
            "replacement_for": replacements,
            "sources": {path.relative_to(self.root).as_posix(): sha(blob) for path, blob in dependencies.items()},
            "document_scope": scope,
            "review_sha256": report["review_sha256"],
            "complete_relocated_project": False,
        }
        return self.publish_bundle(
            inputs=dependencies, members=members, target_directory=args.target_directory,
            scope_check=scope_check, manifest=manifest,
            result={
                **report, "manifest": manifest, "native_edit": native, "preview_only": False, "saved": False,
                "remaining_movements_protection_and_route_aspects_verified": True,
                "course_itinerary_references_verified": True, "fresh_archive_reload_verified": True,
                "saved_station_stop_profiles_rechecked": len(stop_profiles),
                "stock_consequence_check_pending": False, "native_application_started": True,
            },
        )

    @staticmethod
    def _verify_movements(worksheets, dest, document_paths, course, expected, stop_profiles):
        project = _movement_project(worksheets, document_paths, dest)
        if _migration_movements(project) != expected:
            raise ValueError("An unapproved movement, protection field or Route indication changed")
        verify_station_stop_profiles(project, stop_profiles)
        bindings = _course_bindings(writer.load_next_compatible(course)[0])
        _check_course_references(bindings, {ident(item)[0] for item in project.dests})

    def _review_migration(self, args, transition, documents, document_paths, dest, course, run):
        from .current_archive.bulk_route_retirement import retire_routes_at_starts

        document = args.target_document
        baseline = _inspect_state(documents[document], args, inspect_endpoint_routes=len(documents) == 1)
        if baseline["signal_type"] != args.expected_signal_type or baseline["show_type"] != args.expected_show_type:
            raise ValueError("Saved Signal type or display differs from the requested precondition")
        if not baseline["routes"] and args.retirement_scope != "stock_confirmed":
            raise ValueError("Use stock_confirmed to review terminating Routes or configure a Signal without a retirement")

        retirement_options = {"review": None, "preview": True,
                              "include_terminating": args.retirement_scope == "stock_confirmed"}
        project = _movement_project(documents, document_paths, dest)
        outputs, staged_dest, cascade = retire_routes_at_starts(
            documents, document_paths, dest, document, [args.end_id], course, run, **retirement_options,
        )
        if not cascade["routes"]:
            raise ValueError("Use configure_native_signal_display for a Signal without reviewed Route retirements")
        approved = SignalFamilyRetirementReview.model_validate(_migration_approvals(cascade))
        staged_course, rebindings = rebind_retiring_itinerary_choices(
            project, course, {row.name for row in approved.itineraries},
            [item.model_dump() for item in args.course_rebindings],
        )
        span_rebindings, direct_rebindings = [], []
        direct_requests = [item.model_dump() for item in args.direct_incident_rebindings]
        if args.route_span_incident_rebindings or direct_requests:
            impacted = [incident for blocker in cascade["blockers"]
                        if blocker["reason"] == "incident_rebind_required" for incident in blocker["incidents"]]
            affected = {incident["name"] for incident in impacted if incident["kind"] == 13}
            if not {item.name for item in args.route_span_incident_rebindings} <= affected:
                raise ValueError("Review only Route-span incidents attached to an affected exact Route")
            reviewed_direct = review_whole_movement_speed_rebindings(direct_requests, impacted)
            scratch, scratch_dest, scratch_review = retire_routes_at_starts(
                documents, document_paths, dest, document, [args.end_id], None, run, **retirement_options,
            )
            if document not in scratch or not scratch_review["fresh_archive_reload_verified"]:
                raise ValueError("The affected Route retirement cannot yet produce a complete scratch graph")
            revised_project = _movement_project({**documents, **scratch}, document_paths,
                                                scratch_dest if scratch_dest is not None else dest)
            revised_course = staged_course if staged_course is not None else course
            if args.route_span_incident_rebindings:
                revised_course, span_rebindings = rebind_span_incidents(
                    revised_course, project, revised_project,
                    [item.model_dump() for item in args.route_span_incident_rebindings], original_courses=course,
                )
                for review in span_rebindings:
                    before, after = review["before"]["attachment"], review["after"]["attachment"]
                    if any(before[key] != after[key] for key in ("course_id", "begin", "end", "edges")):
                        raise ValueError(f"Route-span incident {review['name']!r} must keep its exact directed physical interval")
            staged_course, direct_rebindings = rebind_whole_movement_speed_incidents(
                revised_course, project, revised_project, direct_requests, reviewed_direct,
            )
        if staged_course is not None:
            outputs, staged_dest, cascade = retire_routes_at_starts(
                documents, document_paths, dest, document, [args.end_id], staged_course, run, **retirement_options,
            )
            if _migration_approvals(cascade) != approved.model_dump():
                raise ValueError("The Course rebind changed the original signal retirement identities")
        signal_rebindings = []
        if args.signal_incident_rebindings:
            staged_course, signal_rebindings = rebind_migration_signal_incidents(
                project, staged_course if staged_course is not None else course, document, args.signal_id,
                [item.model_dump() for item in args.signal_incident_rebindings],
            )
        course_for_candidate = staged_course if staged_course is not None else course
        before = _migration_movements(project)
        expected = _retained_movements(before, approved)
        blockers = list(cascade["blockers"])
        remaining_endpoints = [
            {"document": owner[0], "name": identity[0], "array_id": identity[1], "start_id": identity[2]}
            for (kind, owner, identity), (nodes, _, _) in expected[0].items()
            if kind == "route" and (document, args.end_id) in (nodes[0], nodes[-1])
        ]
        if remaining_endpoints:
            blockers.append({"reason": "remaining_signal_endpoint_routes_need_review",
                             "routes": remaining_endpoints})
        signal_incidents = _incident_impacts(course_for_candidate, document, args.signal_id, [], [])
        if signal_incidents:
            blockers.append({"reason": "signal_incident_rebind_required", "incidents": signal_incidents})
        station_review, stop_profiles, station_blockers = review_retained_station_signals(
            project, expected[0], (document, args.end_id), args.signal_id, args.signal_type,
        )
        if station_blockers:
            blockers.append({"reason": "review_retained_station_stop_or_exit", "movements": station_blockers})
        retired_routes = []
        for row in approved.routes:
            identity = row.identity()
            owner = (row.document, row.start_id)
            protection = before[1][(owner, "OTRoute", identity[1:])]
            overlap_name, overlap_start_id = protection["overlap"]
            retired_routes.append({
                **row.model_dump(), "aspect_codes": before[2][(owner, identity[1:])],
                "overlap_name": overlap_name, "overlap_start_id": overlap_start_id,
            })
        if not blockers:
            if document not in outputs or not cascade["fresh_archive_reload_verified"]:
                raise ValueError("The reviewed retirement did not produce all verified worksheet replacements")
            self._verify_movements({**documents, **outputs}, staged_dest if staged_dest is not None else dest,
                                   document_paths, course_for_candidate, expected, stop_profiles)
        receipt = {
            "target_document": document,
            "signal_transition": transition,
            "approved_retirements": approved.model_dump(),
            "retired_route_aspects_and_overlap": retired_routes,
            "route_retirement": cascade,
            "retirement_scope": args.retirement_scope,
            "course_rebindings": rebindings,
            "route_span_incident_rebindings": span_rebindings,
            "direct_incident_rebindings": direct_rebindings,
            "signal_incident_rebindings": signal_rebindings,
            "station_signal_review": station_review,
            "course_binding_inputs": {"source_sha256": sha(course), "candidate_sha256": sha(course_for_candidate)},
            "blockers": blockers,
            "stock_consequence_check_pending": True,
        }
        binding = json.dumps(receipt, ensure_ascii=False, sort_keys=True, separators=(",", ":"), allow_nan=False)
        return ({**receipt, "review_sha256": sha(binding.encode("utf-8"))},
                approved, outputs, staged_dest, staged_course, expected, stop_profiles)


def tool_definitions(root: Path):
    return [(
        "opentrack_configure_native_signal_display",
        "Change a bound Signal display or an eligible ordinary Signal family using original setters, then publish a fresh worksheet after comparing native and saved Route roles and aspects. Requires allow_native_launch=true.",
        ConfigureNativeSignalDisplay,
        lambda args: configure_native_signal_display(root, args),
        False,
        False,
    ), (
        "opentrack_migrate_native_signal_family",
        "Review and retire exact originating Routes or the stock confirmed Signal cascade. Rebind reviewed Course or Incident references and change the Signal family in the original app, then verify the coordinated replacement bundle.",
        MigrateNativeSignalFamily,
        SignalFamilyMigration(root).migrate,
        False,
        False,
    )]
