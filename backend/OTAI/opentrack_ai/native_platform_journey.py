"""Prepare and assess intermediate platform stops in sealed original jobs."""

from collections import defaultdict
from pathlib import Path
from typing import Annotated

from pydantic import Field, model_validator

from . import native_execution as native
from .current_archive import (
    catalogs, course_factories, native_evaluation_formats as fmt,
    native_exclusion, native_occupation_groups as groups, writer,
)
from .current_archive.catalog_batch_reuse.course_batch import course_record
from .current_archive.catalog_batch_reuse.timetable_batch import timetable_record
from .current_archive.consist_workflow.core import summary
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.native_interlocking import CLOCK_TOLERANCE, corroborate, decode_cycles, metres_trace, route_spans
from .current_archive.native_interlocking_tools import Resource
from .current_archive.native_result_tools import EvaluateNativeRunTools, Name
from .current_archive.native_run_evaluation import (
    OutputFiles, basename, bound_run, digest, evaluate_run, read_member, read_receipts,
)
from .current_archive.network_operating_plan import resolve_visit_stop, route_trace
from .current_archive.runfile_parameters import time_seconds
from .current_archive.tools import Input, PathText
from .current_archive.zero_operations.run_bundle import CATALOG_KEYS
from .errors import APIError
from .license_authorization import SoftwareAuthorizationError, require_authorization
from .simulation_evidence import Control


Hash = Annotated[str, Field(pattern=r'^[0-9a-f]{64}$')]
Tolerance = Annotated[float, Field(ge=0.17, le=25, allow_inf_nan=False)]


class VisitCheck(Input):
    visit_index: int = Field(ge=1, le=10000)
    minimum_dwell_s: float = Field(gt=0, le=604800, allow_inf_nan=False)
    maximum_departure_lateness_s: int = Field(default=5, ge=0, le=3600)
    occupation_monitor: Resource | None = None


class JourneyCourse(Input):
    course_id: Name
    visits: list[VisitCheck] = Field(min_length=1, max_length=32)

    @model_validator(mode='after')
    def ordered_visits(self):
        indices = [visit.visit_index for visit in self.visits]
        if indices != sorted(set(indices)):
            raise ValueError('Select distinct intermediate visit indices in timetable order')
        return self


class JourneyChecks(Input):
    courses: list[JourneyCourse] = Field(min_length=1, max_length=16)
    position_tolerance_m: Tolerance = 2.0

    @model_validator(mode='after')
    def unique_courses(self):
        if len({basename(course.course_id).casefold() for course in self.courses}) != len(self.courses):
            raise ValueError('Select distinct exact Course IDs')
        return self


class PreparePlatformJourney(JourneyChecks):
    project_directory: PathText
    run_file: str = Field(min_length=1, max_length=100)
    job_directory: PathText
    executable: PathText = 'OpenTrack.app/OpenTrack.exe'
    source_sha256: dict[str, Hash] | None = None
    timeout_s: int = Field(default=180, ge=1, le=86400)


class VerifyPlatformJourney(JourneyChecks):
    output_directory: PathText
    evidence_directory: PathText
    effective_input_sha256: dict[str, Hash] = Field(min_length=1, max_length=2048)


def planned_clock(row, event):
    return time_seconds(row[event].encode('ascii'), str(row[f'{event}_day_offset']).encode('ascii'))


def bound_monitor(project, itinerary, reference, stop_edge):
    doc, name = basename(reference.document), groups.name(reference.group)
    matches = [(key, row) for key, root in project.roots.items() for row in groups.records(root, key)
               if groups.name_key(row['name']) == groups.name_key(name)]
    fmt.require(len(matches) == 1 and matches[0][0] == doc and matches[0][1]['name'] == name,
                'Select an exact, uniquely named worksheet occupation monitor')
    monitor = native_exclusion.bound_group(project.roots[doc], doc, matches[0][1])
    fmt.require(stop_edge[0] == doc and stop_edge[1] in monitor['edge_ids'],
                'Selected occupation monitor does not contain the actual stopping Edge')
    spans, _ = route_spans(project, itinerary)
    span = spans.get((doc, monitor['safety_element_id']), [])
    fmt.require(len(span) == 1, 'Selected platform monitor must identify one contiguous Itinerary span')
    return {**monitor, **span[0]}


def bindings(project_root, documents, catalog_paths, member_bytes, courses, tolerance):
    """Bind visits against an exact copy of the original worksheet, Course and timetable."""
    paths = {Path(member).stem: (project_root / member).as_posix() for member in documents}
    fmt.require(len(paths) == len(documents), 'Ambiguous worksheet names')
    topologies = {Path(member).stem: member_bytes(member) for member in documents}
    project = EditableItineraryProject(topologies, document_paths=paths, complete_document_set=True,
                                       expected_hashes={key: digest(raw) for key, raw in topologies.items()})
    project.check_dest_catalog(member_bytes(catalog_paths['dest']))

    def catalog(role):
        return writer.load_next_compatible(member_bytes(catalog_paths[role]))[0]

    saved_courses = [course_record(row) for row in catalogs.course_items(catalog('courses'))]
    by_course = {row['course_id']: row for row in saved_courses}
    fmt.require(len(by_course) == len(saved_courses), 'Duplicate original Course identifiers')
    itineraries = {catalogs.text(row.contents[1].value): row for row in project.dests}
    stations = {sign: catalogs.text(row.contents[2].value) for sign, row in catalogs.station_items(catalog('stations')).items()}
    engines = {catalogs.text(row.contents[1].value): row for row in catalogs.engine_items(catalog('depot'))}
    trains = {catalogs.text(row.contents[0].value): row for row in catalogs.train_items(catalog('trains'))}
    requested = {course.course_id for course in courses}
    timetable = defaultdict(dict)
    for key, row in course_factories.timetable(catalog('timetable')).items():
        if catalogs.text(row.contents[1].value) in requested:
            item = timetable_record(key, row)
            timetable[item['course_id']][item['index']] = item

    result = []
    for course in courses:
        cid = course.course_id
        saved = by_course[cid]
        fmt.require(saved['enabled'] and len(saved['itineraries']) == 1,
                    f'{cid} requires one enabled and unambiguous saved Itinerary')
        itinerary_name, = saved['itineraries']
        itinerary = itineraries[itinerary_name]
        trace = route_trace(project, itinerary)
        directed = trace['visits']
        rows = timetable[cid]
        fmt.require(set(rows) == set(range(len(directed)))
                    and all(rows[index]['station_sign'] == location['station_sign']
                            for index, location in enumerate(directed)),
                    f'{cid} saved timetable does not match the directed station occurrence sequence')
        fmt.require(all(not row['connections'] and not row['interval_reference_course_id'] for row in rows.values()),
                    f'{cid} needs direct timetable rows without connection or interval-relative timing')
        names = [stations[location['station_sign']] for location in directed]
        consist_length = summary(trains[saved['train']], engines)['length_m']
        acceptance = []
        for spec in course.visits:
            index = spec.visit_index
            fmt.require(index < len(directed) - 1, f'{cid} visit {index} is outside the intermediate stops')
            row, location = rows[index], directed[index]
            fmt.require(row['stop_at_station'] and names.count(names[index]) == 1,
                        f'{cid} visit {index} needs an explicit stop at a unique native station display name')
            fmt.require(not location.get('halt_stop_issue'), location.get('halt_stop_issue'))
            point = resolve_visit_stop(location, consist_length)
            fmt.require(point and point['stop_edge_key'] and point['track_id']
                        and point['available_length_m'] >= consist_length
                        and (not row['track_id'] or row['track_id'] == point['track_id']),
                        f'{cid} visit {index} cannot be assigned to a reviewed directed stopping point')
            planned = [planned_clock(row, event) for event in ('arrival', 'departure')]
            fmt.require(planned[1] - planned[0] >= spec.minimum_dwell_s,
                        f'{cid} visit {index} schedules less than the requested minimum dwell')
            monitor = (bound_monitor(project, itinerary, spec.occupation_monitor, point['stop_edge_key'])
                       if spec.occupation_monitor else None)
            acceptance.append({
                'visit_index': index, 'station_sign': row['station_sign'], 'station': names[index],
                'track_id': point['track_id'], 'station_reference_end': location['end_key'],
                'stop_edge': point['stop_edge_key'], 'stop_signal_id': point['signal_id'],
                'distance_from_itinerary_start_m': point['distance_m'],
                'planned_arrival_s': planned[0], 'planned_departure_s': planned[1],
                'configured_dwell_s': row['dwell_s'], 'minimum_dwell_s': spec.minimum_dwell_s,
                'maximum_departure_lateness_s': spec.maximum_departure_lateness_s,
                'occupation_monitor': monitor,
            })
        result.append({
            'itinerary': itinerary_name, 'visits': acceptance,
            'outcome': {'course_id': cid, 'origin_station': names[0], 'terminal_station': names[-1],
                        'terminal_stop': True, 'distance_m': trace['route_length_m'], 'distance_tolerance_m': tolerance},
        })
    return result


def status(checked):
    return 'verified' if checked else 'failed'


def verify_monitor(files, course, itinerary, target, plateau, terminal, offset, tolerance):
    monitor = target['occupation_monitor']
    if monitor is None:
        return {'status': 'not_requested'}
    if plateau is None or terminal is None:
        return {'status': 'not_observed', 'reason': 'Platform dwell or downstream arrival not established'}
    name = f'OT_Occ_{monitor["resource"]}.occ'
    traces = {ext: f'OT_{course}.{ext}' for ext in ('st1', 'step1', 'step2')}
    missing = sorted({name, *traces.values()} - files.expected_hashes.keys())
    if missing:
        return {'status': 'not_observed', 'missing_sealed_files': missing}
    cycles = [row for row in decode_cycles(files.read(name), monitor['resource'], allow_empty=True)
              if row['course_id'] == course]
    if len(cycles) != 1 or any(value is None for value in (*cycles[0]['occupation_s'], *cycles[0]['reservation_s'])):
        return {'status': 'not_observed', 'reason': 'One complete original occupation and release cycle is required',
                'observed_cycles': cycles}
    span = {**monitor, **{key: monitor[key] + offset for key in ('from_m', 'to_m')}}
    try:
        observation = corroborate(cycles[0], span, {
            ext: metres_trace(files.read(member), ext, course, itinerary) for ext, member in traces.items()
        }, tolerance)
    except ValueError as exc:
        return {'status': 'failed', 'reason': str(exc)}
    entered, clear = observation['occupation_s']
    released = observation['reservation_s'][1]
    return {'status': status(entered <= plateau['start_s'] + CLOCK_TOLERANCE
                             and clear >= plateau['end_s'] - CLOCK_TOLERANCE
                             and released <= terminal['time_s'] + 1.05), 'observation': observation}


def verify_visit(files, binding, course, target, offset, tolerance):
    events = course.get('events', [])
    terminal = course.get('last_observed_event') if course['completion_verified'] else None
    selected = [event for event in events
                if event['station'] == target['station'] and event['kind'] in ('Arr.', 'Dep.')]
    assertions = dict.fromkeys(('zero_speed_at_platform', 'minimum_dwell', 'scheduled_departure',
                                'resumed_movement', 'downstream_arrival'), 'not_observed')
    plateau = None
    observation = {}
    if [event['kind'] for event in selected] == ['Arr.', 'Dep.']:
        arrival, departure = selected
        start, end = arrival['time_s'], departure['time_s']
        late = end - target['planned_departure_s']
        matches = [row for row in course['stationary_intervals']
                   if abs(row['start_s'] - start) <= 1.05 and abs(row['end_s'] - end) <= 1.05]
        position = None
        if len(matches) == 1:
            plateau, = matches
            position = plateau['distance_reference_m'] - offset
            assertions['zero_speed_at_platform'] = status(abs(position - target['distance_from_itinerary_start_m']) <= tolerance)
            assertions['minimum_dwell'] = status(plateau['duration_s'] + 0.02 >= target['minimum_dwell_s'])
        if departure.get('planned_s') is not None:
            assertions['scheduled_departure'] = status(departure['planned_s'] == target['planned_departure_s']
                                                        and 0 <= late <= target['maximum_departure_lateness_s'])
        if terminal is not None:
            assertions['downstream_arrival'] = status(end < terminal['time_s'])
            if plateau is not None:
                trajectory = course['trajectory']
                assertions['resumed_movement'] = status(any(
                    plateau['end_s'] < instant <= terminal['time_s'] + 1.05 and speed > 0
                    for instant, speed in trajectory['speed_kmh']))
        observation = {'arrival': arrival, 'departure': departure, 'actual_dwell_s': end - start,
                       'departure_lateness_s': late, 'zero_speed_interval': plateau,
                       'distance_from_itinerary_start_m': position, 'downstream_arrival': terminal}
    occupation = verify_monitor(files, course['course_id'], binding['itinerary'], target, plateau, terminal, offset, tolerance)
    return {'target': target, 'observation': observation, 'assertions': assertions, 'occupation_clear_and_release': occupation,
            'verified': all(value == 'verified' for value in assertions.values())
                        and occupation['status'] in ('verified', 'not_requested')}


class PlatformJourneyTools(EvaluateNativeRunTools):
    def prepare_journey(self, args):
        try:
            require_authorization(self.root)
            self.path(args.project_directory)
            self.path(args.job_directory)
            control = Control(action='start', project_directory=args.project_directory, run_file=args.run_file,
                              job_directory=args.job_directory, executable=args.executable,
                              source_sha256=args.source_sha256, scenarios=[0], timeout_s=args.timeout_s)
            launch = native.plan_start(self.root, control)
            project, evidence, members, relocation, _, _ = native.preview_scenario(
                launch.job, launch.project, launch.inputs, launch.request, 0)
            journeys = bindings(project, relocation['documents'], relocation['catalog_paths'],
                                members.__getitem__, args.courses, args.position_tolerance_m)
            control = control.model_copy(update={'source_sha256': launch.request['source_sha256'],
                                                 'expectations': {'courses': [journey['outcome'] for journey in journeys]}})
            checks = {
                **args.model_dump(include={'courses', 'position_tolerance_m'}, exclude_none=True),
                'output_directory': (project / 'output').relative_to(self.root).as_posix(),
                'evidence_directory': evidence.relative_to(self.root).as_posix(),
                'effective_input_sha256': {name: digest(raw) for name, raw in members.items()},
            }
            return {'state': 'prepared', 'journeys': journeys,
                    'start_tool': 'opentrack_simulation_control', 'start_profile': 'simulation-evidence',
                    'start_arguments': control.model_dump(mode='json', exclude_none=True),
                    'evidence_tool': 'opentrack_verify_native_platform_journey', 'evidence_arguments': checks,
                    'native_simulation_verified': False, 'gui_acceptance': False}
        except SoftwareAuthorizationError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_PLATFORM_JOURNEY_PREPARE', 'Could not prepare the intermediate platform journey',
                           str(exc)[:500]) from exc

    def verify_journey(self, args):
        try:
            require_authorization(self.root)
            evidence_path = self.path(args.evidence_directory)
            if not evidence_path.exists():
                return {'state': 'not_run', 'verified': False, 'reason': 'No original job evidence directory exists'}
            evidence_dir = self.directory(args.evidence_directory)
            if not (evidence_dir / 'process.json').exists():
                return {'state': 'not_observed', 'verified': False, 'reason': 'Original process has no completion receipt'}
            evidence = read_receipts(evidence_dir, secure_bytes=self.secure_bytes)
            if evidence.get('outcome') != 'exited' or evidence['exit_code'] != 0:
                return {'state': 'failed', 'verified': False, 'reason': 'Original job did not exit successfully',
                        'process_outcome': evidence.get('outcome'), 'process_exit_code': evidence['exit_code']}
            output = self.directory(args.output_directory)
            fmt.require(evidence['input_sha256'] == args.effective_input_sha256,
                        'Original execution was not bound to the prepared effective input SHA-256 inventory')
            started, names, hashes, _, frozen = bound_run(evidence, output, self.secure_bytes)
            fmt.require(frozen is not None and frozen['delay_scenario'] == '0', 'Expected the prepared original scenario 0')
            root = frozen['project_root']

            def member(path):
                return Path(path).relative_to(root).as_posix()

            def verified_bytes(name):
                data = read_member(evidence_dir / 'inputs', name, nested=True, secure_bytes=self.secure_bytes)
                fmt.require(digest(data) == args.effective_input_sha256[name], f'Frozen input changed: {name}')
                return data

            catalog_paths = {role: member(frozen['paths'][key]) for role, key in CATALOG_KEYS.items()}
            journeys = bindings(root, list(map(member, frozen['topology_documents'])), catalog_paths, verified_bytes,
                                args.courses, args.position_tolerance_m)
            evaluation = evaluate_run(output, {'courses': [item['outcome'] for item in journeys], 'include_series': True},
                                      evidence, secure_bytes=self.secure_bytes)
            provenance = evaluation['provenance']
            fmt.require(provenance['archive_hashes_verified'] and provenance['executable_matches']
                        and provenance['protocol_matches_frozen_run'] and provenance['process_exit_code'] == 0
                        and evaluation['output_sha256'].items() <= hashes.items(),
                        'Platform measurements require original protocol provenance and sealed output files')
            files = OutputFiles(output, started, names, hashes, self.secure_bytes)
            reports = []
            for binding, result in zip(journeys, evaluation['courses'], strict=True):
                cid = result['course_id']
                if 'trajectory' not in result:
                    reports.append({'course_id': cid, 'verified': False, 'state': 'not_observed',
                                    'reason': result.get('error'),
                                    'visits': [verify_visit(files, binding, result, target, None, args.position_tolerance_m)
                                               for target in binding['visits']]})
                    continue
                movement = metres_trace(files.read(f'OT_{cid}.st1'), 'st1', cid, binding['itinerary'])
                visits = [verify_visit(files, binding, result, target, movement[0][1], args.position_tolerance_m)
                          for target in binding['visits']]
                reports.append({'course_id': cid, 'itinerary': binding['itinerary'], 'visits': visits,
                                'course_checks': result['checks'], 'verified': all(row['verified'] for row in visits)})
            return {'state': 'read_back', 'verified': evaluation['native_run_verified'] and all(row['verified'] for row in reports),
                    'native_course_outcomes_verified': evaluation['native_run_verified'], 'journeys': reports,
                    'provenance': provenance, 'errors': evaluation['errors'],
                    'input_sha256': args.effective_input_sha256, 'output_sha256': {**evaluation['output_sha256'], **files.hashes},
                    'gui_acceptance': False}
        except SoftwareAuthorizationError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_PLATFORM_JOURNEY_READBACK', 'Could not read back the original platform journey',
                           str(exc)[:500]) from exc


def tool_definitions(root):
    service = PlatformJourneyTools(root)
    return [
        ('opentrack_prepare_native_platform_journey',
         'Prepare a sealed original scenario-0 request from a selected saved run. Bind indexed timetabled '
         'intermediate stops to exact directed station, track and stopping point identities. Read only.',
         PreparePlatformJourney, service.prepare_journey),
        ('opentrack_verify_native_platform_journey',
         'Read sealed original stop, dwell, on-schedule restart and downstream-arrival evidence for prepared '
         'platform visits. Optionally verify an exact occupation monitor clears and releases. Read only.',
         VerifyPlatformJourney, service.verify_journey),
    ]
