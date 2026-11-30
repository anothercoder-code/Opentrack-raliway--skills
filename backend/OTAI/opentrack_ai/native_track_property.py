"""Prepare a stock GUI track-gradient Save and compare the resulting archives."""

from dataclasses import dataclass
from math import isfinite
from pathlib import Path
from typing import Annotated

from pydantic import Field, StrictBool, StrictInt

from .current_archive import writer
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.multi_document_tools import Hash, Inventory, MultiDocumentTools, Name
from .current_archive.project_candidate_publication import project_target, publish_candidate
from .current_archive.project_workflow.relocation import relocate_project
from .current_archive.saved_geometry import _movement_manifest, model_id, position, project_from, selected
from .current_archive.saved_track_replacement import _protection_manifest
from .current_archive.saved_used_edge_profile import _profile
from .current_archive.tools import Input, PathText, sha
from .current_archive.zero_generation.topology import flt
from .errors import APIError


GraphicId = Annotated[StrictInt, Field(ge=0, le=2147483647)]


class TrackIdentity(Input):
    document: Name
    edge_id: GraphicId
    end_1_id: GraphicId
    end_2_id: GraphicId


class TrackPropertyRequest(Input):
    source_project: Inventory
    target_directory: PathText
    track: TrackIdentity
    new_gradient_per_mille: float = Field(allow_inf_nan=False)


class PrepareTrackPropertySave(TrackPropertyRequest):
    preview_only: StrictBool = True


class CompareTrackPropertySave(TrackPropertyRequest):
    baseline_worksheet_sha256: Hash
    saved_worksheet_sha256: Hash


@dataclass(frozen=True)
class TrackPropertyBaseline:
    source: dict
    target: Path
    project: EditableItineraryProject
    edge: writer.GenericArchivedObject
    worksheet_member: str
    members: dict[str, bytes]
    profile: dict
    expected_gradient: float
    end_positions: list[list[float]]
    movements: dict
    routes: list[dict]


def require(condition, message):
    if not condition:
        raise APIError('NATIVE_TRACK_PROPERTY_SAVE', message)


def track_edge(project, track):
    edge = selected(project, track.document, track.edge_id, 'OTEdgeModel')
    ends = [edge.contents[slot].value for slot in (7, 8)]
    require([model_id(end) for end in ends] == [track.end_1_id, track.end_2_id],
            'The declared End IDs do not match the saved Edge direction')
    return edge, ends


def route_users(project, movements, track):
    rows = []
    edge_key = (track.document, track.edge_id)
    for (kind, owner, identity), (nodes, _, _) in movements.items():
        if kind == 'route' and any(project.edge_between(a, b) == edge_key for a, b in zip(nodes, nodes[1:])):
            name, array_id, start_id = identity
            rows.append({'document': owner[0], 'name': name, 'array_id': array_id, 'start_id': start_id})
    require(rows, 'Choose a track used by at least one saved Route')
    return rows


def observation_status():
    return {'inspector_identity': 'not_run', 'gui_save': 'not_run', 'fresh_original_reopen': 'not_run'}


class NativeTrackPropertyTools(MultiDocumentTools):
    def _baseline(self, args, *, prepare):
        self.member(args.target_directory)
        # project_target needs a preview flag for preparing a fresh publication.
        target = project_target(self, args) if prepare else self.path(args.target_directory)
        source = self.load_project(args.source_project, minimum_documents=1)
        require(source['root'] == source['base'].as_posix(), 'Use the actual source project execution root')
        require(not (target.is_relative_to(source['base']) or source['base'].is_relative_to(target)),
                'Use a review project separate from the complete source inventory')
        if prepare:
            require(not target.exists() and not target.is_symlink(), 'The review target must be a fresh directory')

        project = self.project(source, EditableItineraryProject)
        edge, ends = track_edge(project, args.track)
        before = _profile(edge)
        gradient = float(flt(args.new_gradient_per_mille, 'Requested gradient'))
        require(isfinite(before['gradient_per_mille']) and gradient != before['gradient_per_mille'],
                'Choose a finite gradient that differs from the stored float32 value')
        ends_xy = [position(end) for end in ends]
        require(all(isfinite(value) for xy in ends_xy for value in xy), 'Selected Ends have invalid drawing coordinates')
        movements = _movement_manifest(project)
        routes = route_users(project, movements, args.track)
        member = source['document_members'][args.track.document]
        inputs = {name: source['files'][name] for name in source['selected']}
        members, _ = relocate_project(
            inputs, source_root=source['root'], target_root=target.as_posix(),
            run_file=args.source_project.run_file,
            expected_hashes={name: args.source_project.files[name] for name in inputs},
            project_type=EditableItineraryProject,
        )
        require(members[member] == source['documents'][args.track.document], 'The staged worksheet must be byte-identical')
        return TrackPropertyBaseline(source, target, project, edge, member, members, before,
                                     gradient, ends_xy, movements, routes)

    def prepare(self, args):
        baseline = self._baseline(args, prepare=True)
        member_hashes = {name: sha(blob) for name, blob in baseline.members.items()}
        result = {
            'state': 'planned' if args.preview_only else 'prepared',
            'preview_only': args.preview_only,
            'saved': False,
            'target_directory': baseline.target.as_posix(),
            'worksheet': (baseline.target / baseline.worksheet_member).as_posix(),
            'track': args.track.model_dump(mode='json'),
            'end_positions_drawing_units': baseline.end_positions,
            'before_gradient_per_mille': baseline.profile['gradient_per_mille'],
            'expected_saved_gradient_per_mille': baseline.expected_gradient,
            'gui_entry_gradient_per_mille': args.new_gradient_per_mille,
            'affected_route_count': len(baseline.routes),
            'affected_routes': baseline.routes[:100],
            'baseline_member_sha256': member_hashes,
            'compare_tool': 'opentrack_compare_native_track_property_save',
            'compare_arguments_without_saved_hash': {
                **args.model_dump(mode='json', exclude={'preview_only'}),
                'baseline_worksheet_sha256': member_hashes[baseline.worksheet_member],
            },
            'gui_steps': [
                'Open the listed worksheet copy in stock OpenTrack. Locate the selected Edge using its two Ends.',
                'In the Edge Inspector, confirm identity, old gradient and the stored End 1 to End 2 direction.',
                'Enter the reviewed signed gradient in per mille for that direction and commit the field.',
                'Use the original File Save action for the copy. Record the Inspector and save observations.',
                'Reopen the saved copy in a fresh original process and record the same Inspector field.',
                'After the native document is closed, obtain its saved SHA-256 for archive comparison.',
            ],
            'native_observations': observation_status(),
        }
        if args.preview_only:
            self.recheck(baseline.source)
            return result
        return publish_candidate(self, baseline.target, baseline.members, result, lambda: self.recheck(baseline.source))

    def compare(self, args):
        baseline = self._baseline(args, prepare=False)
        source, target, member = baseline.source, baseline.target, baseline.worksheet_member
        require(sha(baseline.members[member]) == args.baseline_worksheet_sha256, 'Prepared worksheet SHA-256 differs')
        saved = {name: self.secure_bytes(target / name) for name in baseline.members}
        require(sha(saved[member]) == args.saved_worksheet_sha256, 'Saved worksheet SHA-256 differs')
        changed = sorted(name for name, blob in baseline.members.items() if blob != saved[name])
        document_members = source['document_members']
        after_project = project_from(
            {doc: saved[name] for doc, name in document_members.items()},
            {doc: (target / name).as_posix() for doc, name in document_members.items()},
            saved[source['roles']['dest']],
        )
        after_edge, _ = track_edge(after_project, args.track)
        after = _profile(after_edge)
        # Restore the old gradient in the decoded comparison graph only. This
        # keeps whole-Route geometry comparison independent of the intended edit.
        after_edge.contents[9].values[3] = baseline.edge.contents[9].values[3]
        after_movements = _movement_manifest(after_project)
        checks = {
            'worksheet_bytes_changed': member in changed,
            'other_bound_members_unchanged': set(changed) <= {member},
            'expected_gradient_saved': after['gradient_per_mille'] == baseline.expected_gradient,
            'ordered_end_ids_preserved': True,
            'other_decoded_edge_profile_fields_preserved': _profile(after_edge) == baseline.profile,
            'saved_movement_references_and_geometry_preserved_except_gradient': after_movements == baseline.movements,
            'saved_route_protection_fields_preserved': all(
                _protection_manifest(after_project, doc) == _protection_manifest(baseline.project, doc)
                for doc in document_members
            ),
        }
        doc = args.track.document
        project = baseline.project
        normalized_before = writer.dump(project.roots[doc], project.versions[doc])
        normalized_after = writer.dump(after_project.roots[doc], after_project.versions[doc])
        self.recheck(source)
        require(all(self.secure_bytes(target / name) == blob for name, blob in saved.items()),
                'A saved project member changed during readback')
        return {
            'state': 'archive_checks_passed' if all(checks.values()) else 'archive_checks_failed',
            'archive_readback_verified': all(checks.values()),
            'worksheet': (target / member).as_posix(),
            'track': args.track.model_dump(mode='json'),
            'before_gradient_per_mille': baseline.profile['gradient_per_mille'],
            'after_gradient_per_mille': after['gradient_per_mille'],
            'expected_saved_gradient_per_mille': baseline.expected_gradient,
            'baseline_worksheet_sha256': args.baseline_worksheet_sha256,
            'saved_worksheet_sha256': args.saved_worksheet_sha256,
            'changed_bound_members': changed,
            'affected_route_count': len(baseline.routes),
            'affected_routes': baseline.routes[:100],
            'checks': checks,
            'normalized_worksheet_serialization_equal_without_gradient_edit': normalized_before == normalized_after,
            'source_inventory_rechecked': True,
            'native_observations': observation_status(),
        }


def tool_definitions(root):
    service = NativeTrackPropertyTools(root)
    return [
        ('opentrack_prepare_native_track_property_save',
         'Preview or stage a fresh relocated project for a stock GUI gradient edit of an exact used Edge. '
         'Provides the prepared worksheet hash and ordered Ends without editing the gradient or launching OpenTrack.',
         PrepareTrackPropertySave, service.prepare, False, False),
        ('opentrack_compare_native_track_property_save',
         'Read back the hash-bound saved GUI rehearsal worksheet and compare gradient, Edge identity, and movement '
         'references with its pristine baseline. Archive checks keep native GUI observations separate.',
         CompareTrackPropertySave, service.compare, True, False),
    ]
