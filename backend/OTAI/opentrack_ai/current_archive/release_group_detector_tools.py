"""Convert original Route release groups and track detectors on saved graphs."""

from typing import Annotated, Literal

from pydantic import Field, model_validator

from ..errors import APIError
from . import path_functions as paths, route_factory, writer
from .bundle_tools import Source
from .graph_references import incoming_counts
from .itinerary_edit_tools import bound_dest_catalog, run_infrastructure_paths
from .movement_edits import _movement_project
from .multi_document.core import ident, ref
from .next_tools import Ordinal
from .operation_tools import Name
from .project_candidate_publication import ProjectSave
from .route_lifecycle_tools import RouteLifecycle
from .tools import sha


ROUTE_SIGNAL_TYPES = {1, 2, 24, 25, 26}
DETECTOR_SLOTS = ("insulated_joint", "axle_counter")
DETECTOR_ACTIONS = {"place_insulated_joints": 0, "place_axle_counters": 1}
require = route_factory.require


class EditReleaseGroupDetectors(ProjectSave):
    project_run: Source
    documents: Annotated[dict[Name, Source], Field(min_length=1, max_length=100)]
    dest_catalog: Source
    target_document: Name
    action: Literal["place_insulated_joints", "place_axle_counters", "derive_from_detectors"]
    start_end_ids: Annotated[list[Ordinal], Field(min_length=1, max_length=10000)] | None = None
    continuation_policy: Literal["native_menu_save", "retain_derived"] = "native_menu_save"

    @model_validator(mode="after")
    def check_scope(self):
        if self.target_document not in self.documents:
            raise ValueError("Supply the active worksheet in documents")
        if self.start_end_ids is not None and len(set(self.start_end_ids)) != len(self.start_end_ids):
            raise ValueError("Select distinct route-start End IDs")
        if self.action != "derive_from_detectors" and self.continuation_policy != "native_menu_save":
            raise ValueError("A continuation policy is only applicable when deriving groups")
        return self


def end_reference(key):
    return {"document": key[0], "end_id": key[1]}


def release_array(route):
    return route.contents[12].values[0]


def release_keys(project, route):
    return [project.key(end) for end in paths.mutable_array(release_array(route))]


def detectors(project, key):
    values = project.model(key).contents[23].values
    require(len(values) == 2 and all(type(value) is int and value in (0, 1) for value in values),
            "Expected canonical native detector flags at " + str(key))
    return values


def signal_route_start(end):
    if writer.kind(end) != "OTEndModel":
        return False
    signal = end.contents[11].value
    return signal is not None and signal.contents[8].values[0] in ROUTE_SIGNAL_TYPES


def derive_release_keys(project, chain):
    intermediate = [key for key in chain[1:-1]
                    if any(detectors(project, key)) or any(detectors(project, project.actual_related(key)))]
    return [chain[0], *intermediate, chain[-1]]


def route_packet(project, route, continuation_by_primary):
    owner = project.owners[id(route)]
    identity = ident(route)
    record = continuation_by_primary.get((owner[0], identity))
    if record is None:
        return [(owner, route)]
    remote_owner = (record["target_document"], record["target_connector"])
    return [(owner, route), (remote_owner, project.owned(remote_owner, "OTRoute", identity))]


def edit_release_group_detectors(documents, document_paths, catalog, target, action, starts, continuation_policy):
    project = _movement_project(documents, document_paths, catalog)
    selected_starts = (set(starts) if starts is not None else
                       {project.key(end)[1] for end in project.ends(target) if signal_route_start(end)})
    require(all(end_id in project.byid[target] and signal_route_start(project.byid[target][end_id])
                for end_id in selected_starts), "Every selected End must be a native route start in the active worksheet")
    selected = [route for route in project.routes if project.owners[id(route)][0] == target
                and project.owners[id(route)][1] in selected_starts]
    by_primary = {(record["source_document"], (record["route"]["name"], record["route"]["array_id"],
                                                record["route"]["start_id"])): record
                  for record in project.continuations}
    changed_detectors = {}
    changed_groups = {}
    reports = {}
    for route in selected:
        packet = route_packet(project, route, by_primary)
        route_owner = packet[0][0]
        identity = ident(route)
        chain = project.route_view(route)
        before_by_owner = {owner: release_keys(project, fragment) for owner, fragment in packet}
        before = [key for owner, _ in packet for key in before_by_owner[owner]]
        require(set(before).issubset(chain), "Saved group boundary outside the expanded Route")
        if action in DETECTOR_ACTIONS:
            # The original Insulated Joints command also falls back to an axle counter.
            index = DETECTOR_ACTIONS[action] if before else 1
            marks = before or chain[:1]
            targets = {both for key in marks for both in (key, project.related(key))}
            for key in targets:
                if detectors(project, key)[index] == 0:
                    changed_detectors[key] = index
            derived = before
            reopened = before
        else:
            derived = derive_release_keys(project, chain)
            reopened = []
            for owner, fragment in packet:
                local = [key for key in derived if key[0] == owner[0]]
                if owner != route_owner and continuation_policy == "native_menu_save":
                    # OTRoute.encodeWithCoder removes the continuation from the expanded
                    # primary. This menu action never updates the independently held tail.
                    local = before_by_owner[owner]
                reopened.extend(local)
                if local != before_by_owner[owner]:
                    key = (owner, identity)
                    require(key not in changed_groups, "Selected Routes have a shared release group owner")
                    changed_groups[key] = (fragment, local)
        reports[(route_owner, identity)] = {
            "document": route_owner[0], **ref(route),
            "release_ends_before": list(map(end_reference, before)),
            "release_ends_after_operation": list(map(end_reference, derived)),
            "release_ends_after_reopen": list(map(end_reference, reopened)),
        }

    touched = {key[0] for key in changed_detectors} | {owner[0] for owner, _ in changed_groups}
    fingerprints = {name: writer.fingerprint(project.roots[name]) for name in touched}
    counts = {name: incoming_counts(project.roots[name]) for name in {owner[0] for owner, _ in changed_groups}}
    before_detectors = {key: list(detectors(project, key)) for key in changed_detectors}
    original_arrays = {}
    for (owner, identity), (fragment, local) in changed_groups.items():
        original = release_array(fragment)
        require(counts[owner[0]][id(original)] == 1, "Shared native release-group array")
        original_arrays[(owner, identity)] = original
        fragment.contents[12].values[0] = paths.array_like(original, [project.model(key) for key in local])
    for key, index in changed_detectors.items():
        detectors(project, key)[index] = 1

    outputs = {name: writer.dump_verified(project.roots[name], project.versions[name]) for name in sorted(touched)}
    checked = _movement_project({**documents, **outputs}, document_paths, catalog) if outputs else project
    for (owner, identity), (_, local) in changed_groups.items():
        require(release_keys(checked, checked.owned(owner, "OTRoute", identity)) == local,
                "Reopened archive does not contain the reviewed local Route groups")
    detector_report = []
    for key, index in sorted(changed_detectors.items()):
        new = list(before_detectors[key])
        new[index] = 1
        require(detectors(checked, key) == new, "Reopened archive detector flags differ")
        detector_report.append({**end_reference(key), "placed": DETECTOR_SLOTS[index],
                                "before": dict(zip(DETECTOR_SLOTS, map(bool, before_detectors[key]))),
                                "after": dict(zip(DETECTOR_SLOTS, map(bool, new)))})
    additional_routes = []
    if changed_detectors:
        for candidate in project.routes:
            owner = project.owners[id(candidate)]
            if writer.kind(project.model(owner)) != "OTEndModel" or (owner, ident(candidate)) in reports:
                continue
            hits = [key for key in project.route_view(candidate)[1:-1]
                    if key in changed_detectors or project.actual_related(key) in changed_detectors]
            if hits:
                additional_routes.append({"document": owner[0], **ref(candidate),
                                          "shared_detector_ends": list(map(end_reference, hits))})

    for key, values in before_detectors.items():
        detectors(project, key)[:] = values
    for change, original in original_arrays.items():
        changed_groups[change][0].contents[12].values[0] = original
    require(all(writer.fingerprint(project.roots[name]) == digest for name, digest in fingerprints.items()),
            "Unexpected change beyond the reviewed detector flags and release groups")
    return outputs, {"operation": action, "active_document": target, "start_end_ids": sorted(selected_starts),
                     "continuation_policy": continuation_policy, "routes": list(reports.values()),
                     "changed_detector_ends": detector_report, "other_routes_crossing_changed_detectors": additional_routes,
                     "changed_release_arrays": len(changed_groups)}


class ReleaseGroupDetectorTools(RouteLifecycle):
    def edit_detectors(self, args):
        inputs = {name: self.checked(spec) for name, spec in args.documents.items()}
        run_path, run, scope_check, scope = self.checked_document_list(args, inputs)
        catalog_path, catalog, _, _ = self.checked(args.dest_catalog)
        bound_dest_catalog(self, run_path, run, catalog_path)
        if args.target_directory is not None and self.path(args.target_directory).is_relative_to(run_path.parent):
            raise APIError("DOCUMENT_SCOPE", "Publish replacement archives outside the source project")
        try:
            outputs, report = edit_release_group_detectors(
                {name: entry[1] for name, entry in inputs.items()}, run_infrastructure_paths(run), catalog,
                args.target_document, args.action, args.start_end_ids, args.continuation_policy)
        except (ValueError, TypeError, KeyError, IndexError, OverflowError) as exc:
            raise APIError("CURRENT_RELEASE_GROUP_DETECTORS", str(exc)[:500]) from exc
        members = {inputs[name][0].name: blob for name, blob in outputs.items()}
        dependencies = {run_path: run, catalog_path: catalog,
                        **{entry[0]: entry[1] for entry in inputs.values()}}
        manifest = {
            "format": "opentrack-release-group-detectors-v1",
            "files": {name: {"sha256": sha(blob), "bytes": len(blob)} for name, blob in members.items()},
            "replacement_for": {inputs[name][0].name: inputs[name][0].relative_to(self.root).as_posix()
                                for name in outputs},
            "sources": {path.relative_to(self.root).as_posix(): sha(blob) for path, blob in dependencies.items()},
            "document_scope": scope, "complete_relocated_project": False,
        }
        result = {"preview_only": args.preview_only, "saved": False, "manifest": manifest,
                  "change_report": report, "no_changes": not members,
                  "fresh_archive_reload_verified": bool(outputs), "native_application_started": False}
        if not members:
            scope_check()
            for path, blob in dependencies.items():
                if self.secure_bytes(path) != blob:
                    raise APIError("SOURCE_CHANGED", "A dependency changed during the operation",
                                   path.relative_to(self.root).as_posix())
            return result
        return self.publish_bundle(inputs=dependencies, members=members, manifest=manifest, result=result,
                                   target_directory=args.target_directory, scope_check=scope_check)


def tool_definitions(root):
    service = ReleaseGroupDetectorTools(root)
    return [("opentrack_edit_release_group_detectors",
             "Place native insulated joints or axle counters from saved release group boundaries, or derive release "
             "groups from detectors. Use route-start End IDs or all eligible signal starts in the active worksheet. "
             "Review cross-document save behavior and publish fresh replacement worksheets.",
             EditReleaseGroupDetectors, service.edit_detectors, False, False)]
