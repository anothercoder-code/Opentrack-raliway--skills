"""Publish reviewed geometry replacements as a fresh complete native project."""

import json
from typing import Annotated, Literal

from pydantic import Field, StrictInt, model_validator

from ..native_execution import reset_copied_actuals
from ..errors import APIError
from . import catalogs, writer
from .bundle_tools import Source
from .itinerary_edit_tools import EditableItineraryProject
from .movement_application_tools import MovementApplicationTools, PrepareMovementApplication, unique_json_keys
from .multi_document.bundle import validate_no_service_bundle
from .multi_document.core import need
from .multi_document_tools import Inventory, MultiDocumentTools, Name
from .prepare_contract import preflight
from .project_candidate_publication import ProjectSave, project_target, publish_candidate
from .project_workflow.relocation import relocate_project
from .saved_crossing_incidents import rebind_track_incidents
from .saved_full_leg_platform_switch import FullLegPlatformSwitch, apply_full_leg_platform_switch
from .saved_geometry import project_from
from .saved_span_incident_rebinding import has_span_incidents, rebind_span_incidents
from .tools import Input, PathText, sha
from .zero_generation.empty_project import worksheet_header_fingerprint


USED_REROUTES = {
    'replace_used_edge', 'replace_used_platform_edge', 'replace_used_station_track_set',
    'reroute_used_track_span', 'reroute_cross_document_track_span', 'reroute_multi_document_track_span',
    'reroute_junction_track_spans', 'reroute_local_junction_track_spans', 'patch_in_use_junction',
    'patch_in_use_cross_document_junction',
    'insert_operational_document_span',
}


class WitnessEdge(Input):
    document: Name
    edge_id: Annotated[StrictInt, Field(ge=0, le=2**31 - 1)]

    def key(self):
        return self.document, self.edge_id


class ReconnectionWitness(Input):
    course_id: Name
    itinerary: Name
    before_edges: Annotated[list[WitnessEdge], Field(min_length=1, max_length=100)]
    after_edges: Annotated[list[WitnessEdge], Field(min_length=1, max_length=100)]

    @model_validator(mode='after')
    def changed_span(self):
        before = [row.key() for row in self.before_edges]
        after = [row.key() for row in self.after_edges]
        if before == after or len(set(before)) != len(before) or len(set(after)) != len(after):
            raise ValueError('Use different ordered, nonrepeating old and replacement spans')
        return self


class PrepareGeometryEditCandidate(ProjectSave):
    source_project: Inventory
    bundle_manifest: Source
    target_directory: PathText
    profile: Literal['no_service', 'in_use_reconnection'] = 'no_service'
    witnesses: Annotated[list[ReconnectionWitness], Field(max_length=50)] = Field(default_factory=list)
    platform_switch: FullLegPlatformSwitch | None = None

    @model_validator(mode='after')
    def explicit_operating_witness(self):
        if bool(self.witnesses) != (self.profile == 'in_use_reconnection'):
            raise ValueError('Supply operating Course witnesses only for an in-use reconnection')
        if self.platform_switch is not None and self.profile != 'in_use_reconnection':
            raise ValueError('An alternate platform requires an in-use reconnection candidate')
        if len({row.course_id.casefold() for row in self.witnesses}) != len(self.witnesses):
            raise ValueError('Select each exact witness Course once')
        return self


def enabled_itineraries(course_blob):
    root, _ = writer.load_next_compatible(course_blob)
    return {catalogs.text(course.contents[0].value): list(map(catalogs.text, catalogs.array(course.contents[2].value)))
            for course in catalogs.course_items(root) if course.contents[5].value == 1}


def service_legs(project, itineraries, witness):
    need(itineraries.get(witness.course_id) == [witness.itinerary],
         f'{witness.course_id} must be enabled and bound only to the reviewed saved Itinerary')
    (itinerary,) = [item for item in project.dests if catalogs.text(item.contents[1].value) == witness.itinerary]
    nodes, _ = project.dest_view(itinerary)
    return [dict(edge=project.edge_between(first, second), entry=project.actual_related(first), exit=second)
            for first, second in zip(nodes, nodes[1:])]


def observed_span(legs, requested):
    keys = [row['edge'] for row in legs]
    target = [row.key() for row in requested]
    occurrences = [index for index in range(len(keys) - len(target) + 1) if keys[index:index + len(target)] == target]
    need(len(occurrences) == 1, 'The exact ordered span must occur once in the reviewed directed Itinerary')
    start, = occurrences
    return legs[start:start + len(target)]


def check_rebound_course_catalog(original, candidate, source, updated, review):
    track_reviews = [{
        'name': row['name'], 'document': row['document'], 'expected_edge_ids': row['before_edge_ids'],
        'edge_rebindings': row['edge_rebindings'],
    } for row in review.get('track_incident_rebindings', [])]
    expected, _ = rebind_track_incidents(original, source.blobs, updated.blobs, track_reviews)
    if has_span_incidents(expected) or review.get('span_incident_rebindings'):
        span_reviews = [{
            'name': row['name'], 'expected_selector': row['before']['selector'],
            'replacement_selector': row['after']['selector'], 'expected_edge_refs': row['before']['edge_refs'],
            'replacement_edge_refs': row['after']['edge_refs'],
        } for row in review.get('span_incident_rebindings', [])]
        expected, _ = rebind_span_incidents(expected, source, updated, span_reviews)
    need(expected == candidate, 'The Course catalogue differs outside the reviewed native Incident targets')


def witness_reconnection(state, original, moved, target, witnesses, review, *, platform_targets=None):
    members = state['document_members']
    new_paths = {document: (target / member).as_posix() for document, member in members.items()}

    def railway(files, paths):
        docs = {document: files[member] for document, member in members.items()}
        project = EditableItineraryProject(docs, document_paths=paths,
                                           expected_hashes={name: sha(blob) for name, blob in docs.items()},
                                           complete_document_set=True)
        project.check_dest_catalog(files[state['roles']['dest']])
        return project

    source = railway(original, state['document_paths'])
    candidate = railway(moved, new_paths)
    role = state['roles']['courses']
    courses = enabled_itineraries(original[role])
    if platform_targets is None:
        check_rebound_course_catalog(original[role], moved[role], source, candidate, review)
        candidate_courses = courses
        platform_targets = {}
    else:
        candidate_courses = enabled_itineraries(moved[role])
    receipts, native_legs = [], []
    for ordinal, witness in enumerate(witnesses, 1):
        old = service_legs(source, courses, witness)
        choice = platform_targets.get(witness.course_id)
        revised = witness.model_copy(update={'itinerary': choice}) if choice is not None else witness
        new = service_legs(candidate, candidate_courses, revised)
        before = observed_span(old, witness.before_edges)
        after = observed_span(new, witness.after_edges)
        keep = {row['edge'] for row in after}
        need({row['edge'] for row in before if row['edge'] not in keep}.isdisjoint(
             {row['edge'] for row in new}), 'The reconnected Course still traverses an old-only Edge')
        receipt = {'course_id': witness.course_id, 'itinerary': witness.itinerary,
                   'before': before, 'after': after}
        if revised is not witness:
            receipt['after_itinerary'] = revised.itinerary
        receipts.append(receipt)
        for number, row in enumerate(after, 1):
            native_legs.append({'label': f'reconnection-{ordinal}-{number}', 'course_id': witness.course_id,
                                'document': row['edge'][0], 'edge_id': row['edge'][1],
                                'entry_end_id': row['entry'][1], 'exit_end_id': row['exit'][1]})
    return receipts, native_legs


class GeometryEditCandidateTools(MultiDocumentTools):
    def prepare(self, args):
        target = project_target(self, args)
        state = self.load_project(args.source_project, minimum_documents=1)
        if state['root'] != state['base'].as_posix():
            raise APIError('GEOMETRY_CANDIDATE_INVALID', 'Use the source run at its actual execution root')
        run = args.source_project.run_file
        original = state['files']
        try:
            in_use = args.profile == 'in_use_reconnection'
            if not in_use:
                validate_no_service_bundle(original, run_file=run, expected_hashes=args.source_project.files,
                                           complete_file_set=True)
            manifest = self.secure_bytes(self.path(args.bundle_manifest.path))
            if sha(manifest) != args.bundle_manifest.sha256:
                raise APIError('SOURCE_CHANGED', 'The geometry bundle differs from its reviewed SHA')
            fields = json.loads(manifest, object_pairs_hook=unique_json_keys)
            need(isinstance(fields, dict) and fields.get('format') == 'opentrack-saved-geometry-v1',
                 'Select a reviewed saved-geometry bundle')
            if in_use:
                need(fields['operation']['action'] in USED_REROUTES,
                     'Use a reviewed in-use span, junction or occupied connector reconnection bundle')
            reviewed, _, changes, recheck_bundle, _ = MovementApplicationTools(self.root).review(
                PrepareMovementApplication(
                    project_run=Source(path=(state['base'] / run).relative_to(self.root).as_posix(),
                                       sha256=args.source_project.files[run]),
                    bundle_manifest=args.bundle_manifest, target_directory=args.target_directory,
                ),
            )
            replacements = {path.relative_to(state['base']).as_posix(): data for path, data in changes.items()}
            worksheets = set(state['document_members'].values())
            auxiliary = {state['roles'][role] for role in ('dest', 'courses')} if in_use else set()
            replacement_error = (
                'The bundle must replace a bound worksheet and may also replace the permitted bound catalogues'
                if in_use else 'The bundle must replace only explicitly bound worksheets'
            )
            need(worksheets.intersection(replacements) and replacements.keys() <= worksheets | auxiliary,
                 replacement_error)
            for name, data in replacements.items():
                need(name not in worksheets or data != original[name], 'The reviewed bundle includes an unchanged worksheet')
                if name not in worksheets:
                    continue
                before, _ = writer.load_next_compatible(original[name])
                after, _ = writer.load_next_compatible(data)
                need(worksheet_header_fingerprint(before) == worksheet_header_fingerprint(after),
                     'Geometry candidate cannot change the protected or other non-collection worksheet header fields')
            proposed = {name: replacements.get(name, original[name]) for name in state['selected']}
            platform_changes, platform_targets, platform_report = {}, None, {}
            if args.platform_switch is not None:
                dest, courses = (state['roles'][role] for role in ('dest', 'courses'))
                docs = {name: proposed[member] for name, member in state['document_members'].items()}
                source_graph = project_from(state['documents'], state['document_paths'], original[dest])
                staged_graph = project_from(docs, state['document_paths'], proposed[dest])
                check_rebound_course_catalog(original[courses], proposed[courses], source_graph,
                                             staged_graph, fields['operation'])
                platform_changes, platform_report = apply_full_leg_platform_switch(
                    state, run, proposed, source_graph, staged_graph, args.platform_switch, args.witnesses,
                    fields['operation'],
                )
                platform_targets = {row.course_id: args.platform_switch.target_itinerary
                                    for row in args.platform_switch.courses}
                proposed.update(platform_changes)
            moved, relocation = relocate_project(
                proposed, source_root=state['root'], target_root=target.as_posix(), run_file=run,
                expected_hashes={name: sha(data) for name, data in proposed.items()},
                project_type=EditableItineraryProject,
            )
            unchanged_catalogs = {path: sha(original[path]) for role, path in state['roles'].items()
                                  if role != 'dest' and path not in platform_changes
                                  and not (role == 'courses' and in_use and path in replacements)}
            need(all(sha(moved[name]) == value for name, value in unchanged_catalogs.items()),
                 'The fresh geometry candidate changed an operating catalogue')
            need(all(moved[name] == data for name, data in platform_changes.items()),
                 'Relocation changed a reviewed platform operating archive')
            final_hashes = {name: sha(data) for name, data in moved.items()}
            operating = {}
            if in_use:
                timetable = state['roles']['timetable']
                reset, reset_count = reset_copied_actuals(moved[timetable])
                for_preflight = {**moved, timetable: reset}
                prefix = target.as_posix() + '/'

                def bound_reader(path):
                    need(path.startswith(prefix), 'Candidate dependency must remain under its exact execution root')
                    return for_preflight[path[len(prefix):]]

                validation = preflight.check(moved[run], bound_reader)
                need(validation['passed_static_subset'], f'Operating candidate preflight failed: {validation["errors"]}')
                witnesses, native_legs = witness_reconnection(
                    state, original, moved, target, args.witnesses, fields['operation'],
                    platform_targets=platform_targets,
                )
                operating = {'reconnection_witnesses': witnesses, 'native_directed_passage_legs': native_legs,
                             'candidate_run_request': {'project_directory': target.relative_to(self.root).as_posix(),
                                                       'run_file': run, 'source_sha256': final_hashes},
                             'timetable_actuals_reset_in_preflight_only': reset_count}
                if platform_report:
                    operating['platform_switch'] = platform_report
            else:
                validation = validate_no_service_bundle(moved, run_file=run, expected_hashes=final_hashes, complete_file_set=True)
        except (ValueError, TypeError, IndexError, KeyError, OverflowError) as exc:
            raise APIError('GEOMETRY_CANDIDATE_INVALID', 'Could not validate the reviewed geometry candidate',
                           str(exc)[:500]) from exc

        def recheck():
            self.recheck(state)
            recheck_bundle()

        result = {
            'preview_only': args.preview_only, 'saved': False, 'publication_review_pending': True,
            'source_project_modified': False, 'native_application_executed': False, 'native_runtime_ready': False,
            'source_project': self.source_receipt(args, state), 'source_bundle': args.bundle_manifest.model_dump(),
            'replacements': reviewed['replacements'], 'preserved_operating_catalogue_sha256': unchanged_catalogs,
            'run_member': run, 'member_sha256': final_hashes, 'relocation': relocation, 'validation': validation,
            **operating,
        }
        recheck()
        if args.preview_only:
            return result
        return publish_candidate(self, target, moved, result, recheck)


def tool_definitions(root):
    service = GeometryEditCandidateTools(root)
    return [(
        'opentrack_prepare_geometry_edit_candidate',
        'Preview or publish a fresh complete project from a verified current saved-geometry bundle. '
        'The default no-service profile preserves its bounded input. The in_use_reconnection profile verifies '
        'old and revised directed Course spans. Its optional full-leg platform_switch binds selected existing '
        'Courses to the reviewed saved alternate platform while preserving their planned times and connections. '
        'The result never starts OpenTrack.',
        PrepareGeometryEditCandidate, service.prepare, False, False,
    )]
