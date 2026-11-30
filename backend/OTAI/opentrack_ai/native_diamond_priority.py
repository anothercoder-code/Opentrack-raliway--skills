"""Prepare and compare four controlled original diamond priority runs."""

from pathlib import Path
import re
from typing import Annotated, Literal

from pydantic import Field, StrictBool, model_validator

from . import native_execution as native
from .current_archive import catalogs, course_factories, native_occupation_groups, writer
from .current_archive.catalog_batch_reuse.catalog_batch import apply_batch
from .current_archive.graph_references import incoming_counts
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.native_exclusion import bound_group
from .current_archive.native_headway_tools import Run, SpacingCourse, measure_course
from .current_archive.native_interlocking import (
    CLOCK_TOLERANCE, FrozenInterlocking, authority_handover, overlap_seconds, route_spans,
)
from .current_archive.native_interlocking_tools import Resource
from .current_archive.native_otd_reservation_effect import _launch
from .current_archive.native_result_tools import EvaluateNativeRunTools
from .current_archive.native_run_evaluation import read_receipts
from .current_archive.operating_plan_edit import UNBOUND, text, timetable_time
from .current_archive.project_workflow.relocation import relocate_project
from .current_archive.runfile_parameters import time_seconds
from .current_archive.tools import Input, PathText
from .errors import APIError
from .json_safe import checked_json
from .license_authorization import SoftwareAuthorizationError, require_authorization
from .native_headway_plan import course_pair


PREPARE_TOOL = 'opentrack_prepare_native_diamond_priority'
COMPARE_TOOL = 'opentrack_compare_native_diamond_priority'
Case = Literal['same-start', 'reversed-course-order', 'a-leads', 'b-leads']
CASES = ('same-start', 'reversed-course-order', 'a-leads', 'b-leads')
Sha256 = Annotated[str, Field(pattern=r'^[0-9a-f]{64}$')]


class DiamondStudy(Input):
    courses: list[SpacingCourse] = Field(min_length=2, max_length=2)
    resource: Resource
    lead_s: int = Field(default=2, ge=1, le=2)
    movement_boundary_tolerance_m: float = Field(default=5.0, ge=0.2, le=25, allow_inf_nan=False)

    @model_validator(mode='after')
    def distinct_courses(self):
        if len({row.course_id.casefold() for row in self.courses}) != 2:
            raise ValueError('Select distinct A and B Course identities in that order')
        return self


class PrepareDiamondPriority(DiamondStudy):
    project_directory: PathText
    run_file: PathText
    source_sha256: dict[str, Sha256]
    target_directory: PathText
    job_directory: PathText
    executable: PathText = 'OpenTrack.app/OpenTrack.exe'
    timeout_s: int = Field(default=180, ge=1, le=86400)
    preview_only: StrictBool = True


class PriorityRun(Run):
    effective_sha256: dict[str, Sha256]


class CompareDiamondPriority(DiamondStudy):
    cases: dict[Case, PriorityRun]

    @model_validator(mode='after')
    def complete_matrix(self):
        if set(self.cases) != set(CASES):
            raise ValueError('Provide all four prepared diamond priority cases')
        return self


def hashes(members):
    return {name: native.digest(blob) for name, blob in members.items()}


def course_order(blob):
    root, _ = writer.load_next_compatible(blob)
    return [catalogs.text(item.contents[0].value) for item in catalogs.course_items(root)]


def reverse_courses(blob):
    root, version = writer.load_next_compatible(blob)
    array = catalogs.course_array(root)
    native.require(incoming_counts(root)[id(array)] == 1 and len(catalogs.course_items(root)) == 2,
                   'The two-course catalog must have one owned Course array')
    before = writer.fingerprint(root)
    array.contents[1].value, array.contents[2].value = array.contents[2].value, array.contents[1].value
    updated = writer.dump_verified(root, version)
    restored, _ = writer.load_next_compatible(updated)
    restored_array = catalogs.course_array(restored)
    restored_array.contents[1].value, restored_array.contents[2].value = (
        restored_array.contents[2].value, restored_array.contents[1].value)
    native.require(writer.fingerprint(restored) == before, 'Unexpected Course graph change during order reversal')
    return updated


def departures(blob, ids):
    root, _ = writer.load_next_compatible(blob)
    rows = course_factories.timetable(root)
    native.require({text(row, 1) for row in rows.values()} == set(ids),
                   'Timetable must contain only the two reviewed Courses')
    native.require(all(text(row, 2) in UNBOUND and not catalogs.array(row.contents[9].value)
                       for row in rows.values()), 'Use independent Courses without intervals or connections')
    starts = {cid: timetable_time(rows[f'{cid}#0'], 'departure') for cid in ids}
    native.require(all(value is not None and value >= 0 for value in starts.values()),
                   'Both Courses require explicit day-aware origin departure times')
    return starts


def variant_catalogs(catalog_blobs, spec, label):
    ids = [item.course_id for item in spec.courses]
    if label == 'same-start':
        return catalog_blobs
    if label == 'reversed-course-order':
        return {**catalog_blobs, 'courses': reverse_courses(catalog_blobs['courses'])}
    leader = ids[0] if label == 'a-leads' else ids[1]
    shifted, _ = apply_batch(catalog_blobs, [{
        'kind': 'shift_timetable_rows', 'course_ids': [leader], 'seconds': -spec.lead_s,
    }])
    return shifted


def diamond_edges(membership, spans, ids):
    key = membership['document'], membership['safety_element_id']
    visits = [spans[cid].get(key, []) for cid in ids]
    native.require(all(len(rows) == 1 and len(rows[0]['route_edge_ids']) == 1 for rows in visits),
                   'Each Itinerary must traverse exactly one Edge of the monitored Safety Element once')
    edges = {cid: rows[0]['route_edge_ids'][0] for cid, rows in zip(ids, visits, strict=True)}
    native.require(len(set(edges.values())) == 2 and set(edges.values()) == set(membership['edge_ids']),
                   'The monitored Safety Element must bind exactly the two distinct crossing Edges')
    return edges


def source_crossing(source, files, relocation, blobs, spec, ids):
    members = {Path(name).stem: name for name in relocation['documents']}
    paths = {name: (source / member).as_posix() for name, member in members.items()}
    documents = {name: files[member] for name, member in members.items()}
    project = EditableItineraryProject(documents, document_paths=paths, expected_hashes=hashes(documents),
                                      complete_document_set=True)
    project.check_dest_catalog(blobs['dest'])
    pair = course_pair(blobs['courses'], ids, 'shared_fixed_block')
    itineraries = {catalogs.text(row.contents[1].value): row for row in project.dests}
    reference = spec.resource
    group = native_occupation_groups.name(reference.group)
    matches = [(name, row) for name, root in project.roots.items()
               for row in native_occupation_groups.records(root, name)
               if native_occupation_groups.name_key(row['name'])
               == native_occupation_groups.name_key(group)]
    native.require(len(matches) == 1 and matches[0][0] == reference.document
                   and matches[0][1]['name'] == group, 'Select one exact existing occupation monitor')
    membership = bound_group(project.roots[reference.document], reference.document, matches[0][1])
    spans = {row['course_id']: route_spans(project, itineraries[row['itineraries'][0]])[0] for row in pair}
    return diamond_edges(membership, spans, ids)


class DiamondPriorityTools(EvaluateNativeRunTools):
    def prepare(self, args):
        try:
            require_authorization(self.root)
            source, target, jobs = (native.child_path(self.root, self.path(name).relative_to(self.root).as_posix())
                                    for name in (args.project_directory, args.target_directory, args.job_directory))
            for first, other in ((source, target), (source, jobs), (target, jobs)):
                native.require(not first.is_relative_to(other) and not other.is_relative_to(first),
                               'Source, candidate and job directories must be separate')
            native.require(not target.exists() and not jobs.exists(), 'Candidate and job roots must be fresh')
            executable = native.child_path(self.root, args.executable)
            native.require(native.digest(executable.read_bytes()) == native.STOCK_EXE_SHA,
                           'Original OpenTrack fingerprint differs')
            native.require(all(path.as_posix().isascii() for path in (executable, target, jobs)),
                           'Original executable, candidate and job paths must be ASCII')
            inputs = native.capture_source(source, args.run_file)
            native.require(hashes(inputs) == args.source_sha256, 'Selected complete source closure differs')
            native.require(len(inputs) * len(CASES) <= 128
                           and sum(map(len, inputs.values())) * len(CASES) <= 100 * 1024 * 1024,
                           'The four copies exceed the bounded candidate publication size')
            configurations, members, results, references = {}, {}, {}, {}
            ids = [item.course_id for item in args.courses]
            outcomes = [item.model_dump(exclude_none=True) for item in args.courses]

            for label in CASES:
                candidate, job = target / label, jobs / label
                relocated, relocation = relocate_project(
                    inputs, source_root=source.as_posix(), target_root=candidate.as_posix(),
                    run_file=args.run_file, expected_hashes=args.source_sha256, project_type=EditableItineraryProject)
                roles = relocation['catalog_paths']
                blobs = {role: relocated[member] for role, member in roles.items()}
                blobs['timetable'], _ = native.reset_copied_actuals(blobs['timetable'])
                if label == 'same-start':
                    original = {role: inputs[member] for role, member in roles.items()}
                    edges = source_crossing(source, inputs, relocation, original, args, ids)
                    starts = departures(blobs['timetable'], ids)
                    values = {key: value.encode('ascii') for key, value, _ in
                              native.auxiliary.records(relocated[args.run_file]) if key is not None}
                    begin = time_seconds(values['Start Time'], values['Start Day Offset'])
                    native.require(starts[ids[0]] == starts[ids[1]] and begin < starts[ids[0]] - args.lead_s,
                                   'The source must start both Courses together, with room before the shift')
                    native.require('Incident' not in values, 'Remove active Incidents from the controlled source')
                updated = variant_catalogs(blobs, args, label)
                configuration = {**relocated, **{roles[role]: blob for role, blob in updated.items()}}
                request = {
                    'action': 'start', 'mode': 'batch', 'project_directory': candidate.relative_to(self.root).as_posix(),
                    'job_directory': job.relative_to(self.root).as_posix(), 'run_file': args.run_file,
                    'executable': args.executable, 'scenarios': [0], 'timeout_s': args.timeout_s,
                    'source_sha256': hashes(configuration), 'expectations': {'courses': outcomes},
                }
                effective_root, evidence, effective, _, _, _ = native.preview_scenario(
                    job, candidate, configuration, request, 0)
                results[label] = {'request': request, 'saved_course_order': course_order(updated['courses']),
                                  'planned_departures_s': departures(updated['timetable'], ids)}
                references[label] = {'output_directory': (effective_root / 'output').relative_to(self.root).as_posix(),
                                     'evidence_directory': evidence.relative_to(self.root).as_posix(),
                                     'effective_sha256': hashes(effective)}
                configurations[label] = configuration
                members.update({f'{label}/{name}': blob for name, blob in configuration.items()})

            comparison = {**args.model_dump(include=set(DiamondStudy.model_fields)), 'cases': references}
            result = checked_json({
                'state': 'prepared', 'preview_only': args.preview_only, 'saved': False,
                'target_directory': args.target_directory, 'start_tool': 'opentrack_simulation_control',
                'comparison_tool': COMPARE_TOOL, 'comparison_arguments': comparison,
                'source_sha256': args.source_sha256, 'crossing_edge_by_course': edges, 'cases': results,
                'run_serially': True, 'native_simulation_started': False, 'acceptance_status': 'not_run',
            })
            if args.preview_only:
                return result
            from .current_archive.project_candidate_publication import _run_bindings
            from .current_archive.windows_publish import publish_project

            def recheck():
                native.require(all(self.secure_bytes(source / name) == blob for name, blob in inputs.items()),
                               'Reviewed source bytes changed before candidate publication')

            def validate(found):
                native.require(found == members, 'Published experiment bytes differ from the prepared matrix')
                for label, configuration in configurations.items():
                    _run_bindings(configuration, (target / label).as_posix(), True)

            publication = publish_project(self.root, target, members, recheck=recheck, validate_bundle=validate,
                                          empty_directories=tuple(f'{label}/output' for label in CASES))
            return {**result, 'saved': True, 'publication': publication}
        except SoftwareAuthorizationError as exc:
            raise APIError('SOFTWARE_AUTHORIZATION_REQUIRED', str(exc)) from exc
        except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_DIAMOND_PRIORITY_PREPARE', 'Could not prepare controlled diamond cases',
                           str(exc)[:500]) from exc

    def compare(self, args):
        try:
            return self.compare_cases(args)
        except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_DIAMOND_PRIORITY_INVALID', 'Could not compare bound original diamond cases',
                           str(exc)[:500]) from exc

    def compare_cases(self, args):
        outcomes = [item.model_dump(exclude_none=True) for item in args.courses]
        ids = [item.course_id for item in args.courses]
        reference = args.resource.model_dump()
        observations, processes, directories, preferences = {}, set(), set(), set()

        for label in CASES:
            case = args.cases[label]
            output, receipt_path = map(self.directory, (case.output_directory, case.evidence_directory))
            evidence = read_receipts(receipt_path, secure_bytes=self.secure_bytes)
            process = evidence['pid'], evidence['started_utc']
            native.require(process not in processes and output not in directories and receipt_path not in directories
                           and output != receipt_path, 'Each case requires its own original process and directories')
            processes.add(process)
            directories.update((output, receipt_path))
            native.require(evidence['input_sha256'] == case.effective_sha256, 'Original inputs differ from this case')
            launch = FrozenInterlocking(output, evidence, outcomes, self.secure_bytes)
            protocol = launch.receipt['protocol']
            native.require(sorted(protocol['used_courses']) == sorted(ids) and not protocol['listed_incidents'],
                           'Each original run must use only the two declared Courses without active Incidents')
            settings = _launch(launch, evidence, None, self.secure_bytes)['configuration_sha256']
            pref = evidence['prefs_sha256_before']
            native.require(pref == evidence['prefs_sha256_after'] and
                           (pref is None or isinstance(pref, str) and re.fullmatch(r'[0-9a-f]{64}', pref)),
                           'Original Preferences must have stable recorded bytes')
            preferences.add(pref)
            native.require(len(preferences) == 1, 'Original Preferences differ between cases')
            root = launch.settings['project_root']
            catalog_paths = {role: launch.settings['paths'][key] for role, key in native.run_bundle.CATALOG_KEYS.items()}
            blobs = {role: launch.dependency(path) for role, path in catalog_paths.items()}
            course_pair(blobs['courses'], ids, 'shared_fixed_block')
            if label == 'same-start':
                baseline, base_settings = blobs, settings
                base_starts = departures(blobs['timetable'], ids)
                native.require(len(set(base_starts.values())) == 1, 'Baseline must start both Courses together')
            else:
                expected = variant_catalogs(baseline, args, label)
                expected_settings = dict(base_settings)
                for role in ('courses', 'timetable'):
                    path = Path(catalog_paths[role]).relative_to(root).as_posix()
                    expected_settings[path] = native.digest(expected[role])
                native.require(settings == expected_settings, 'A frozen input differs outside the isolated case change')
            bound, cycles = launch.resource(reference)
            edges = diamond_edges(bound, {cid: launch.routes[cid]['spans'] for cid in ids}, ids)
            native.require(len(cycles) == 2 and {row['course_id'] for row in cycles} == set(ids)
                           and all(None not in row['reservation_s'] and None not in row['occupation_s'] for row in cycles),
                           'Expected one complete occupation and reservation cycle per Course')
            first, second = sorted(cycles, key=lambda row: row['reservation_s'][0])
            separated = second['reservation_s'][0] - first['reservation_s'][0] > CLOCK_TOLERANCE
            handover = authority_handover(launch, {
                'resource': reference, 'leading_course': first['course_id'], 'following_course': second['course_id'],
                'minimum_gap_s': 0,
            }, args.movement_boundary_tolerance_m)
            occupation_overlap = overlap_seconds(first['occupation_s'], second['occupation_s'])
            planned = departures(blobs['timetable'], ids)
            measured = {row['course_id']: measure_course(row) for row in launch.receipt['courses']}
            native.require(all(abs(measured[cid]['planned_departure_s'] - planned[cid]) <= CLOCK_TOLERANCE
                               for cid in ids), 'Original timetable protocol differs from saved origin clocks')
            observations[label] = {
                'winner': first['course_id'] if separated else None, 'crossing_edge_by_course': edges,
                'exclusive_handover_verified': separated and handover['verified'] and occupation_overlap <= CLOCK_TOLERANCE,
                'occupation_overlap_s': occupation_overlap, 'handover': handover, 'course_timings': measured,
                'saved_course_order': course_order(blobs['courses']), 'planned_departures_s': planned,
                'original_output_sha256': {**launch.receipt['output_sha256'], **launch.files.hashes},
            }

        baseline_winner = observations['same-start']['winner']
        reversed_winner = observations['reversed-course-order']['winner']
        return {
            'comparison_inputs_verified': True, 'cases': observations, 'resource': reference,
            'all_exclusive_handovers_verified': all(row['exclusive_handover_verified'] for row in observations.values()),
            'winner_after_saved_order_reversal_changed': (
                baseline_winner != reversed_winner if baseline_winner and reversed_winner else None),
            'scheduled_leader_won': {label: observations[label]['winner'] == cid
                                     for label, cid in zip(('a-leads', 'b-leads'), ids, strict=True)},
            'scope': 'Observed original schedules and shared-resource authorities for this two-Course fixture',
            'internal_request_order_observed': False, 'general_priority_rule_verified': False,
        }


def tool_definitions(root):
    service = DiamondPriorityTools(root)
    return [
        (PREPARE_TOOL, 'Preview or publish four fresh exact-source diamond priority candidates. Compare equal planned '
         'departures, reversed saved Course order and reciprocal one- or two-second early departures. '
         'Returns serial original job requests without launching OpenTrack.', PrepareDiamondPriority, service.prepare,
         False, False),
        (COMPARE_TOOL, 'Compare four completed original diamond priority cases against the prepared hashes. '
         'Report each exclusive grant, release and crossing interval. Read only.', CompareDiamondPriority, service.compare),
    ]
