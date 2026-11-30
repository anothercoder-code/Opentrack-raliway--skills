"""Prepare and corroborate two independent native reverse rear-detach splits."""

from statistics import median
from typing import Annotated

from pydantic import Field, model_validator

from . import native_execution as native
from .current_archive import catalogs, course_factories, native_evaluation_formats as fmt, writer
from .current_archive import native_occupation_groups as groups
from .current_archive.catalog_batch_reuse.course_batch import course_record
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.native_circulation import lifecycle_messages
from .current_archive.native_exclusion import bound_group
from .current_archive.native_headway_tools import SpacingCourse
from .current_archive.native_incident_effects import printed_clock
from .current_archive.native_interlocking import CLOCK_TOLERANCE, FrozenRailwayRun, metres_trace, overlap_seconds
from .current_archive.native_platform_join import native_course_motion, planned_itineraries, platform_model_signal
from .current_archive.native_result_tools import EvaluateNativeRunTools, Name
from .current_archive.native_reverse_split import verify_reverse_split
from .current_archive.native_run_evaluation import basename, read_receipts
from .current_archive.native_throat_passage import advances
from .current_archive.network_operating_plan import CompositionEvent, ReverseSplit, route_trace
from .current_archive.operating_plan_edit import text
from .current_archive.project_candidate_publication import ProjectSave, publish_candidate
from .current_archive.project_workflow.relocation import relocate_project
from .current_archive.runfile_parameters import edit_runfile
from .current_archive.shunting_workflow.core import plan_connections
from .current_archive.tools import Input, PathText, sha
from .errors import APIError
from .license_authorization import SoftwareAuthorizationError, require_authorization


PREPARE_TOOL = 'opentrack_prepare_native_double_track_split'
VERIFY_TOOL = 'opentrack_verify_native_double_track_split'
Sha256 = Annotated[str, Field(pattern=r'^[a-f0-9]{64}$')]
PHASES = ('rear', 'front')
ROLES = {role: native.run_bundle.CATALOG_KEYS[role]
         for role in ('courses', 'trains', 'depot', 'stations', 'timetable')}
SIGNAL_BOUND_M = 0.15


class SplitMovement(Input):
    parent: SpacingCourse
    child: SpacingCourse
    main_visit_index: int = Field(ge=1, le=998)
    track_id: Name
    reverse_split: ReverseSplit
    rear_group: Name
    front_group: Name


class DoubleTrackSplit(Input):
    station_sign: Name
    splits: list[SplitMovement] = Field(min_length=2, max_length=2)
    position_tolerance_m: float = Field(default=0.25, ge=0.17, le=1, allow_inf_nan=False)

    @model_validator(mode='after')
    def independent_movements(self):
        ids = [basename(item.course_id).casefold() for split in self.splits for item in (split.parent, split.child)]
        names = [groups.name(name).casefold() for split in self.splits for name in (split.rear_group, split.front_group)]
        if len(set(ids)) != 4 or len(set(names)) != 4 or len({s.track_id.casefold() for s in self.splits}) != 2:
            raise ValueError('Select four independent Courses, four monitors and two different track IDs')
        return self


class PrepareDoubleTrackSplit(DoubleTrackSplit, ProjectSave):
    project_directory: PathText
    run_file: PathText
    source_sha256: dict[str, Sha256]
    target_directory: PathText
    job_directory: PathText
    executable: PathText = 'OpenTrack.app/OpenTrack.exe'
    timeout_s: int = Field(default=180, ge=1, le=86400)


class VerifyDoubleTrackSplit(DoubleTrackSplit):
    job_directory: PathText
    effective_input_sha256: dict[str, Sha256]


def selected_courses(args):
    return [side.model_dump(exclude_none=True) for pair in args.splits for side in (pair.parent, pair.child)]


def operations(args):
    return [operations_for_one(args.station_sign, row) for row in args.splits]


def static_binding(project, banks, args):
    raw = writer.load_next_compatible(banks['courses'])[0]
    courses = {row['course_id']: row for row in map(course_record, catalogs.course_items(raw))}
    expected = {row['course_id'] for row in selected_courses(args)}
    fmt.require(set(courses) == expected and all(
        row['enabled'] and row['spacing_mode'] == 'discrete' and len(row['itineraries']) == 1
        for row in courses.values()), 'Require exactly the four reviewed enabled fixed-block Courses')
    timetable = course_factories.timetable(writer.load_next_compatible(banks['timetable'])[0])
    expected_rows = {f'{split.parent.course_id}#{split.main_visit_index}' for split in args.splits}
    expected_rows.update(f'{split.child.course_id}#0' for split in args.splits)
    active_rows = {key for key, row in timetable.items() if catalogs.array(row.contents[9].value)}
    fmt.require(active_rows == expected_rows, 'Only the four exact reviewed reciprocal split rows may have connections')
    _, link_receipt = plan_connections(
        banks, {'schema': 'split-join-timetable-plan/1', 'operations': operations(args),
                'accept_unverified_spatial_and_dynamic_execution': True},
        verify_existing=True, sequential_main=True, child_before_main=False,
    )
    display_name = text(catalogs.station_items(writer.load_next_compatible(banks['stations'])[0])[args.station_sign], 2)
    fmt.require(display_name, 'The split station must have a saved display name')
    itineraries = {text(dest, 1): dest for dest in project.dests}
    records, all_edges, all_resources = [], set(), set()
    for spec, event in zip(args.splits, link_receipt['events'], strict=True):
        parent, child = (courses[cid] for cid in (spec.parent.course_id, spec.child.course_id))
        parent_label, child_label = parent['itineraries'][0], child['itineraries'][0]
        p, c = itineraries[parent_label], itineraries[child_label]
        declaration = CompositionEvent(**operations_for_one(args.station_sign, spec), reverse_split=spec.reverse_split)
        parent_trace = route_trace(project, p)
        child_trace = route_trace(project, c, reviewed_reverse_origin=spec.reverse_split.child_origin_end)
        berth = verify_reverse_split(project, declaration, p, c, parent_trace, child_trace,
                                     event['initial_main'], event['initial_other'], spec.main_visit_index)
        edges = {phase: berth[key + '_body_edge_key']
                 for phase, key in zip(PHASES, ('detached', 'retained'), strict=True)}
        resources = {phase: berth[key + '_safety_element_key']
                     for phase, key in zip(PHASES, ('detached', 'retained'), strict=True)}
        fmt.require(all(text(project.model(edge), 19) == spec.track_id for edge in edges.values())
                    and all_edges.isdisjoint(edges.values()) and all_resources.isdisjoint(resources.values()),
                    'Both reviewed berths must use their distinct track IDs, body Edges and Safety Elements')
        fmt.require(spec.child.origin_station == display_name,
                    'The child origin outcome must name the reviewed split station')
        fmt.require(all(abs(outcome.distance_m - traced['route_length_m'])
                        <= (outcome.distance_tolerance_m if outcome.distance_tolerance_m is not None else 1.75)
                        for outcome, traced in ((spec.parent, parent_trace), (spec.child, child_trace))),
                    'Both independent Course outcome distances must match the reviewed directed Itineraries')
        station_model = project.model(spec.reverse_split.parent_head_end).contents[12].value
        all_edges.update(edges.values())
        all_resources.update(resources.values())
        records.append({
            'track_id': spec.track_id, 'station_display_name': display_name,
            'station_model': project.key(station_model), 'berth': berth,
            'planned_connection': event, 'edges': edges, 'resources': resources,
            'monitors': {'rear': spec.rear_group, 'front': spec.front_group},
            'course_axes': {row['course_id']: {'itinerary': row['itineraries'][0], 'offset_m': row['output_offset_m']}
                            for row in (parent, child)},
        })
    return records


def operations_for_one(station, spec):
    return {'kind': 'split', 'main_course': spec.parent.course_id, 'other_course': spec.child.course_id,
            'station_sign': station, 'main_visit_index': spec.main_visit_index}


def monitor_bindings(project, records, *, new=False):
    selected = {}
    by_name = {}
    for doc, root in project.roots.items():
        for item in groups.records(root, doc):
            by_name.setdefault(groups.name_key(item['name']), []).append((doc, item))
    for record in records:
        for phase in PHASES:
            name = record['monitors'][phase]
            doc, edge = record['edges'][phase]
            claims = by_name.get(groups.name_key(name), [])
            if not claims and new:
                selected.setdefault(doc, []).append(
                    {'action': 'create', 'name': name, 'edge_ids': [edge], 'selected': True})
                continue
            fmt.require(len(claims) == 1 and claims[0][0] == doc and claims[0][1]['name'] == name,
                        'Occupation monitor names must bind their exact reviewed worksheets')
            membership = bound_group(project.roots[doc], doc, claims[0][1])
            fmt.require(membership['edge_ids'] == [edge]
                        and (doc, membership['safety_element_id']) == record['resources'][phase],
                        'Existing occupation monitor does not bind the reviewed split body')
    return selected


def occupation_events(run, record, parent, child, clock, tolerance, hold_end, child_departure):
    events = {phase: fmt.occupations(run.original_text(f"OT_Occ_{record['monitors'][phase]}.occ"))
              for phase in PHASES}
    for phase, rows in events.items():
        fmt.require(all(row['resource'] == record['monitors'][phase] and row['course_id'] in {parent, child}
                        for row in rows), 'The other face used a reviewed body monitor or its resource name differs')

    def cycle(phase, cid):
        rows = [row for row in events[phase] if row['course_id'] == cid]
        fmt.require(sorted(row['event'] for row in rows) == ['EO', 'ER', 'SO', 'SR']
                    and all(row['time_s'] is not None for row in rows),
                    'Original body monitor needs one complete timed cycle for each reviewed Course')
        stamps = {row['event']: row['time_s'] for row in rows}
        fmt.require(stamps['SR'] <= stamps['SO'] < stamps['EO'] <= stamps['ER'],
                    'Original body monitor cycle has invalid chronology')
        return {'reservation_s': [stamps['SR'], stamps['ER']], 'occupation_s': [stamps['SO'], stamps['EO']]}

    rear_parent, rear_child, front_parent = (cycle(phase, cid) for phase, cid in
                                            (('rear', parent), ('rear', child), ('front', parent)))
    old_start, old_end = rear_parent['occupation_s']
    child_start, child_end = rear_child['occupation_s']
    child_reserve = rear_child['reservation_s'][0]
    front_start, front_end = front_parent['occupation_s']
    fmt.require(old_start <= clock + tolerance and old_end >= clock - tolerance
                and max(abs(child_start - clock), abs(child_reserve - clock)) <= tolerance
                and child_start <= child_departure + tolerance < child_end
                and front_start <= clock + tolerance and front_end > hold_end
                and not any(row['course_id'] == child and row['event'] == 'SO' for row in events['front']),
                'Original occupation output lacks rear child activation and continued parent front occupation')
    measured_overlap = overlap_seconds(rear_parent['occupation_s'], rear_child['occupation_s'])
    authority_overlap = overlap_seconds(rear_parent['reservation_s'], rear_child['reservation_s'])
    exclusive = (max(measured_overlap, authority_overlap) <= CLOCK_TOLERANCE
                 and max(abs(old_end - clock), abs(rear_parent['reservation_s'][1] - clock)) <= tolerance)
    shared_dwell = (measured_overlap > CLOCK_TOLERANCE and
                    max(abs(old_end - hold_end), abs(rear_parent['reservation_s'][1] - hold_end)) <= tolerance
                    and child_start < old_end <= child_departure + tolerance)
    fmt.require(exclusive or shared_dwell,
                'Original rear monitor shows neither birth-time exclusive handover nor overlap through the parent dwell')
    return {
        'rear_monitor_mode': 'exclusive_handover_at_birth' if exclusive else 'shared_until_parent_departure',
        'rear_exclusive_handover_verified': exclusive, 'rear_occupation_monitor_overlap_s': measured_overlap,
        'rear_reservation_monitor_overlap_s': authority_overlap, 'rear_parent': rear_parent, 'rear_child': rear_child,
        'front_parent': front_parent, 'events': events,
    }


def formation_physics(run, record, parent, child, parent_start, parent_restart, child_start):
    planned = record['planned_connection']
    initial, detached = (planned[key]['engine_array_order'] for key in ('initial_main', 'initial_other'))
    if len(set([*initial, *detached])) != 1:
        return {'status': 'unavailable_for_nonidentical_engines', 'verified': False}

    def trace(cid):
        name = f'OT_{basename(cid)}.tsvP'
        label = record['course_axes'][cid]['itinerary']
        return fmt.physical_series(planned_itineraries(run.original_text(name), [label], 'tsvP'), cid)

    parent_trace, child_trace = (trace(cid) for cid in (parent, child))

    def moving_samples(rows, at):
        by_speed = {}
        for point in rows:
            speed, force, acceleration = (point[key] for key in ('speed_kmh', 'tractive_effort_kn', 'acceleration_mps2'))
            if (at <= point['time_s'] <= at + 12 and 0.4 <= speed <= 10
                    and force > point['resistance_kn'] and acceleration >= 0.1):
                by_speed.setdefault(speed, {**point, 'effective_dynamic_mass_t':
                    (force - point['resistance_kn']) / acceleration})
        return by_speed

    before = moving_samples(parent_trace, parent_start)
    retained = moving_samples(parent_trace, parent_restart)
    departed = moving_samples(child_trace, child_start)
    speeds = sorted(before.keys() & retained.keys() & departed.keys())
    fmt.require(len(speeds) >= 3, 'Original split needs matched positive low-speed samples in all three stock phases')
    result = {
        label: {'median_tractive_effort_kn': median(series[speed]['tractive_effort_kn'] for speed in speeds),
                'median_effective_dynamic_mass_t': median(series[speed]['effective_dynamic_mass_t'] for speed in speeds)}
        for label, series in (('arriving_parent', before), ('continuing_parent', retained), ('detached_child', departed))
    }
    checks = {}
    for label in ('continuing_parent', 'detached_child'):
        ratios = {key: result[label][key] / value for key, value in result['arriving_parent'].items()}
        checks[label] = all(abs(value - 0.5) <= 0.04 for value in ratios.values())
    fmt.require(all(checks.values()), 'Original force and effective dynamic mass do not corroborate two-to-one unit splitting')
    return {'status': 'verified', 'verified': True, 'matched_speed_count': len(speeds),
            'speed_range_kmh': [speeds[0], speeds[-1]], 'phases': result,
            'scope': 'Matched low-speed net-force and acceleration estimates, without vehicle identity telemetry'}


def signal_at(project, motion, key, expected_id, coordinate):
    sid, label = platform_model_signal(project, key)
    matches = motion['signals'].get(label, [])
    fmt.require(sid == expected_id and len(matches) == 1 and abs(matches[0][0] - coordinate) <= SIGNAL_BOUND_M,
                'Original signal position does not identify the exact reviewed parent head or child birth End')
    return {'document': key[0], 'end_id': key[1], 'signal_id': sid, 'label': label, 'distance_m': matches[0][0]}


def observed_split(run, spec, record, messages, results, tolerance_m):
    parent, child = spec.parent.course_id, spec.child.course_id
    radius_s = min(spec.parent.event_tolerance_s, spec.child.event_tolerance_s)
    relevant = [row for row in messages if row['course_id'] == child
                and row['station'] == record['planned_connection']['station_sign']]
    activation = [row for row in relevant if row['kind'] == 'activation']
    ready = [row for row in relevant if row['kind'] == 'ready']
    fmt.require(len(activation) == len(ready) == 1 and activation[0]['clock'] == ready[0]['clock'],
                'Expected one matching split and ready message for the exact child at this station')
    first, second = [native_course_motion(run, cid, record['course_axes'][cid]['offset_m']) for cid in (parent, child)]
    birth_s, birth_m = second['distance'][0]
    clock_s = printed_clock(activation[0]['clock'], birth_s)
    berth = record['berth']
    head_m = berth['head_distance_m'] + record['course_axes'][parent]['offset_m']
    fmt.require(abs(birth_s - clock_s) <= radius_s and second['speed'][0][1] == 0
                and abs(second['speed'][0][0] - birth_s) <= CLOCK_TOLERANCE,
                'Original child did not initialize at rest at the recorded split clock')
    phold = [row for row in fmt.stationary_intervals(first['speed'], first['distance'])
             if row['start_s'] - radius_s <= birth_s < row['end_s']
             and abs(row['distance_reference_m'] - head_m) <= tolerance_m]
    fmt.require(len(phold) == 1, 'Original parent does not hold at its reviewed front signal during child birth')
    hold = phold[0]
    station = record['station_display_name']
    stops = [row for row in results[parent]['events'] if row['station'] == station]
    departure = results[child]['origin_event']
    fmt.require(all(sum(row['kind'] == kind and abs(row['time_s'] - hold[edge]) <= radius_s for row in stops) == 1
                    for kind, edge in (('Arr.', 'start_s'), ('Dep.', 'end_s')))
                and departure['station'] == station and departure['time_s'] >= birth_s - radius_s
                and any(t >= departure['time_s'] - radius_s and v > 0 for t, v in second['speed'])
                and any(t > hold['end_s'] and v > 0 for t, v in first['speed']),
                'Both original Courses must depart relative to the measured parent dwell and child activation')
    parent_offset = record['course_axes'][parent]['offset_m']
    physical_head = hold['distance_reference_m'] - parent_offset
    tail_m = physical_head - record['planned_connection']['initial_main']['length_m']
    coupler_m = physical_head - record['planned_connection']['projected_main_length_m']
    fmt.require(abs(tail_m - berth['reverse_head_distance_m']) <= tolerance_m
                and abs(coupler_m - berth['reverse_tail_distance_m']) <= tolerance_m,
                'Observed parent head and saved formation lengths do not reconcile to the reviewed rear berth')
    original_signals = {
        'parent_head': signal_at(run.project, first, spec.reverse_split.parent_head_end,
                                 spec.reverse_split.parent_head_signal_id, head_m),
        'child_birth': signal_at(run.project, second, spec.reverse_split.child_origin_end,
                                 spec.reverse_split.child_origin_signal_id, birth_m),
    }
    child_steps = advances(metres_trace(run.original_text(f'OT_{child}.step1'), 'step1', child,
                                        record['course_axes'][child]['itinerary']))
    authority = next((row for row in child_steps if abs(row['from_m'] - birth_m) <= SIGNAL_BOUND_M
                      and row['to_m'] > birth_m + SIGNAL_BOUND_M
                      and birth_s - radius_s <= row['time_s'] <= departure['time_s'] + radius_s), None)
    fmt.require(authority is not None, 'Original child lacks onward authority advancing from its reviewed rear origin')
    occupation = occupation_events(run, record, parent, child, birth_s, radius_s,
                                   hold['end_s'], departure['time_s'])
    physics = formation_physics(run, record, parent, child, results[parent]['origin_event']['time_s'],
                                hold['end_s'], departure['time_s'])
    return {'parent': parent, 'child': child, 'track_id': spec.track_id, 'birth_s': birth_s,
            'original_split_message': activation[0], 'original_ready_message': ready[0],
            'parent_stationary': hold, 'observed_parent_head_m': physical_head,
            'rear_origin_from_head_and_length_m': tail_m, 'coupler_from_head_and_length_m': coupler_m,
            'birth_signals': original_signals, 'child_departure': departure, 'child_onward_authority': authority,
            'child_terminal': results[child]['last_observed_event'],
            'parent_terminal': results[parent]['last_observed_event'], 'body_occupation': occupation,
            'formation_physics': physics}


class NativeDoubleTrackSplitTools(EvaluateNativeRunTools):
    def prepare(self, args):
        try:
            return self.prepare_candidate(args)
        except SoftwareAuthorizationError as exc:
            raise APIError('SOFTWARE_AUTHORIZATION_REQUIRED', str(exc)) from exc
        except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_DOUBLE_TRACK_SPLIT_PREPARE', 'Could not prepare isolated split evidence', str(exc)[:500]) from exc

    def prepare_candidate(self, args):
        require_authorization(self.root)
        source, target, job = [native.child_path(self.root, self.path(item).relative_to(self.root).as_posix())
                               for item in (args.project_directory, args.target_directory, args.job_directory)]
        for left, right in ((source, target), (source, job), (target, job)):
            fmt.require(not left.is_relative_to(right) and not right.is_relative_to(left),
                        'Source, candidate and job directories must be disjoint')
        fmt.require(not target.exists() and not job.exists(), 'Candidate and job directories must be fresh')
        exe = native.child_path(self.root, args.executable)
        fmt.require(all(path.as_posix().isascii() for path in (target, job, exe))
                    and native.digest(exe.read_bytes()) == native.STOCK_EXE_SHA,
                    'Use ASCII candidate/job paths and the supported original executable')
        originals = native.capture_source(source, args.run_file)
        files, relocation = relocate_project(
            originals, source_root=source.as_posix(), target_root=target.as_posix(), run_file=args.run_file,
            expected_hashes=args.source_sha256, project_type=EditableItineraryProject)
        rows = native.auxiliary.records(files[args.run_file])
        fmt.require(not any(key == 'Incident' for key, _, _ in rows), 'Use an experiment source without active Incidents')
        files[args.run_file] = edit_runfile(files[args.run_file], {
            b'Output Station- & Signalpositions': b'1', b'Output Time/Dist./Speed/Power': b'1',
        })
        docfiles = {member.rsplit('/', 1)[-1][:-10]: member for member in relocation['documents']}
        banks = {role: files[relocation['catalog_paths'][role]] for role in ROLES}
        dest = files[relocation['catalog_paths']['dest']]

        def graph():
            documents = {doc: files[member] for doc, member in docfiles.items()}
            project = EditableItineraryProject(documents, document_paths={doc: (target / member).as_posix()
                for doc, member in docfiles.items()}, expected_hashes={doc: sha(raw) for doc, raw in documents.items()},
                complete_document_set=True)
            project.check_dest_catalog(dest)
            return project

        project = graph()
        plans = static_binding(project, banks, args)
        monitor_operations = monitor_bindings(project, plans, new=True)
        for doc, commands in monitor_operations.items():
            member = docfiles[doc]
            files[member], _ = groups.transform(files[member], doc, commands)
        monitor_bindings(graph(), plans)
        request = {
            'action': 'start', 'mode': 'batch', 'project_directory': target.relative_to(self.root).as_posix(),
            'job_directory': job.relative_to(self.root).as_posix(), 'run_file': args.run_file,
            'executable': args.executable, 'scenarios': [0], 'timeout_s': args.timeout_s,
            'source_sha256': {name: sha(data) for name, data in files.items()},
            'expectations': {'courses': selected_courses(args)},
        }
        _, _, effective, _, _, _ = native.preview_scenario(job, target, files, request, 0)
        verify_arguments = {**args.model_dump(include=set(DoubleTrackSplit.model_fields)),
                            'job_directory': request['job_directory'],
                            'effective_input_sha256': {name: sha(data) for name, data in effective.items()}}
        result = {'preview_only': args.preview_only, 'saved': False, 'acceptance_status': 'not_run',
                  'native_application_started': False, 'candidate_sha256': request['source_sha256'],
                  'static_split_bindings': plans, 'start_tool': 'opentrack_simulation_control',
                  'start_arguments': request, 'verify_tool': VERIFY_TOOL, 'verify_arguments': verify_arguments}

        def recheck():
            fmt.require(all(self.secure_bytes(source / member) == raw for member, raw in originals.items()),
                        'Reviewed source changed during split preparation')

        recheck()
        return result if args.preview_only else publish_candidate(self, target, files, result, recheck)

    def verify(self, args):
        try:
            require_authorization(self.root)
            selected = self.path(args.job_directory)
            if not selected.exists():
                return {'state': 'not_run', 'native_double_track_split_verified': False}
            job = self.directory(args.job_directory)
            root = job / 'runs' / '0'
            if not (root / 'evidence' / 'process.json').is_file():
                return {'state': 'not_observed', 'native_double_track_split_verified': False,
                        'missing_receipt': 'runs/0/evidence/process.json'}
            fmt.require(job.resolve(strict=True) == job and root.resolve(strict=True) == root,
                        'The owned original job and scenario paths must be canonical')
            evidence_path, output = root / 'evidence', root / 'project' / 'output'
            evidence = read_receipts(evidence_path, secure_bytes=self.secure_bytes)
            fmt.require(evidence['input_sha256'] == args.effective_input_sha256
                        and evidence['outcome'] == 'exited' and evidence.get('dispatching_rules') is None,
                        'Original job did not use the prepared exact common input snapshot')
            outcomes = selected_courses(args)
            run = FrozenRailwayRun(output, evidence, outcomes, self.secure_bytes)
            expected = {row['course_id'] for row in outcomes}
            protocol = run.receipt['protocol']
            fmt.require(set(protocol['used_courses']) == expected and len(protocol['used_courses']) == 4
                        and run.settings['delay_scenario'] == '0' and not protocol['listed_incidents'],
                        'Require one original Delay Scenario 0 run of exactly the four prepared Courses')
            banks = {role: run.dependency(run.settings['paths'][key]) for role, key in ROLES.items()}
            plans = static_binding(run.project, banks, args)
            monitor_bindings(run.project, plans)
            raw = run.original_text('OT_Messages.txt')
            messages = lifecycle_messages(raw, expected)
            children = {split.child.course_id for split in args.splits}
            activations = [row for row in messages if row['kind'] == 'activation']
            fmt.require(len(activations) == 2 and {row['course_id'] for row in activations} == children
                        and not any(len(row) == 5 and row[2] in expected and row[0].strip().upper() in
                                    {'WARNING', 'ERROR', 'FATAL'} and any(word in row[3].casefold()
                                    for word in ('split', 'composition', 'destination', 'already started'))
                                    for row in fmt.data_rows(raw)),
                        'Require exactly the two child activations without a formation or destination warning')
            results = {item['course_id']: item for item in run.receipt['courses']}
            observed = []
            for spec, plan in zip(args.splits, plans, strict=True):
                try:
                    detail = observed_split(run, spec, plan, messages, results, args.position_tolerance_m)
                    observed.append({**detail, 'status': 'verified'})
                except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError) as exc:
                    observed.append({'status': 'failed', 'track_id': spec.track_id, 'reason': str(exc)[:550]})
            return {'native_double_track_split_verified': all(row['status'] == 'verified' for row in observed),
                    'station_sign': args.station_sign, 'splits': observed,
                    'same_native_run': True, 'distinct_track_and_safety_resources_verified': True,
                    'absolute_activation_times_s': [row['birth_s'] for row in observed if row['status'] == 'verified'],
                    'both_physical_stock_changes_corroborated': all(
                        row.get('formation_physics', {}).get('verified', False) for row in observed),
                    'both_rear_exclusive_handovers_verified': all(
                        row.get('body_occupation', {}).get('rear_exclusive_handover_verified', False) for row in observed),
                    'vehicle_identity_telemetry_observed': False, 'source': run.provenance,
                    'original_output_sha256': {**run.receipt['output_sha256'], **run.files.hashes}}
        except SoftwareAuthorizationError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_DOUBLE_TRACK_SPLIT_INVALID', 'Could not corroborate two original split movements',
                           str(exc)[:500]) from exc


def tool_definitions(root):
    service = NativeDoubleTrackSplitTools(root)
    return [
        (PREPARE_TOOL, 'Prepare one stock run for two distinct reverse rear-detach movements on separate tracks in '
         'one station. Bind four exact saved Courses and four rear/front monitors. Preview or publish a fresh copy.',
         PrepareDoubleTrackSplit, service.prepare, False, False),
        (VERIFY_TOOL, 'Verify two reverse rear-detach movements in one exact sealed original job. Bind child activation, '
         'front/berth geometry, independent track occupations and downstream completion. Read only.',
         VerifyDoubleTrackSplit, service.verify),
    ]
