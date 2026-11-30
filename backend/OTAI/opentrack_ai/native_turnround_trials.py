"""Prepare and bind controlled original runs of a saved turnround chain."""

from pathlib import Path
from typing import Annotated

from pydantic import Field, model_validator

from . import native_execution as native
from .current_archive import catalogs, native_exclusion, native_occupation_groups as groups, writer
from .current_archive.course_factories import timetable as timetable_rows
from .current_archive.graph_references import incoming_counts
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.native_circulation import audit, native_ports
from .current_archive.native_circulation_tools import Movement, VerifyCirculation
from .current_archive.native_interlocking_tools import InterlockingCourse
from .current_archive.native_result_tools import EvaluateNativeRunTools
from .current_archive.native_run_evaluation import basename, bound_run, read_member, read_receipts
from .current_archive.network_operating_plan import route_trace
from .current_archive.operating_plan_edit import text, timetable_time, UNBOUND
from .current_archive.project_workflow.relocation import relocate_project
from .current_archive.runfile_parameters import time_seconds
from .current_archive.stock_operations import CATEGORY_LAYOUT
from .current_archive.tools import Input, PathText
from .current_archive.zero_operations.run_bundle import CATALOG_KEYS
from .errors import APIError
from .license_authorization import SoftwareAuthorizationError, require_authorization
from .native_validation_queue import frozen_catalogs, frozen_project
from .simulation_evidence import Control


Hash = Annotated[str, Field(pattern=r'^[0-9a-f]{64}$')]
HashInventory = Annotated[dict[str, Hash], Field(min_length=1, max_length=2048)]
PositionTolerance = Annotated[float, Field(ge=0.17, le=25, allow_inf_nan=False)]
ClockTolerance = Annotated[float, Field(ge=0.01, le=5, allow_inf_nan=False)]


class TurnroundProject(Input):
    project_directory: PathText
    source_sha256: HashInventory | None = None


class PrepareTurnroundTrials(Input):
    linked: TurnroundProject
    unlinked: TurnroundProject | None = None
    run_file: str = Field(min_length=1, max_length=100)
    job_directory: PathText
    executable: PathText = 'OpenTrack.app/OpenTrack.exe'
    course_ids: list[str] = Field(min_length=2, max_length=64)
    connections: list[Movement] = Field(min_length=1, max_length=63)
    position_tolerance_m: PositionTolerance = 1.75
    event_tolerance_s: ClockTolerance = 1.05
    timeout_s: int = Field(default=180, ge=1, le=86400)

    @model_validator(mode='after')
    def distinct_chain(self):
        if len({basename(cid).casefold() for cid in self.course_ids}) != len(self.course_ids):
            raise ValueError('Select each exact Course once in the circulation order')
        if len(self.connections) + 1 != len(self.course_ids):
            raise ValueError('Provide one declared transfer for each consecutive pair of Courses')
        return self


class PreparedTrial(Input):
    verification: VerifyCirculation
    effective_input_sha256: HashInventory


class VerifyPreparedTurnroundTrials(Input):
    cases: list[PreparedTrial] = Field(min_length=1, max_length=2)

    @model_validator(mode='after')
    def matched_cases(self):
        items = [case.verification for case in self.cases]
        if [row.mode for row in items] != ['linked', 'unlinked'][:len(items)]:
            raise ValueError('Provide the linked case first and optionally its unlinked control second')
        if len(items) == 2 and (items[0].courses != items[1].courses or items[0].connections != items[1].connections):
            raise ValueError('Use the same complete course and transfer expectations in both cases')
        return self


def run_window(run_blob):
    settings = {key: value for key, value, _ in native.auxiliary.records(run_blob)}
    return [time_seconds(settings[f'{kind} Time'].encode('ascii'),
                         settings[f'{kind} Day Offset'].encode('ascii')) for kind in ('Start', 'Stop')]


def chain_inputs(members, relocation, run_file, mode, course_ids, connections, position_tolerance, clock_tolerance):
    native.require(len(connections) + 1 == len(course_ids)
                   and len({basename(cid).casefold() for cid in course_ids}) == len(course_ids),
                   'Provide a distinct ordered Course chain and one transfer between each pair')
    project = frozen_project(members, relocation)
    catalog, courses, stations, _ = frozen_catalogs(members, relocation)
    stock_ids = {courses[cid]['train'] for cid in course_ids}
    native.require(len(stock_ids) == 1, 'Use the same exact saved Train identity for the ordered chain')
    stock_id, = stock_ids
    trains = catalog('trains')
    stock, = (item for item in catalogs.train_items(trains) if text(item, 0) == stock_id)
    category, = (catalogs.shape(row, 'OTTrainCategory', 19, CATEGORY_LAYOUT)
                 for row in catalogs.array(trains.contents[1].value) if text(row, 1) == text(stock, 3))
    minimum = category.contents[20].value
    native.require(0 <= minimum < 86400, 'Use an exact Category with a finite nonnegative minimum connection time')

    saved_rows = timetable_rows(catalog('timetable'))
    by_itinerary = {text(item, 1): item for item in project.dests}
    lower, upper = run_window(members[run_file])
    traces, planned, port_keys, outcomes = [], [], [], []
    last_index = len(course_ids) - 1
    for index, cid in enumerate(course_ids):
        saved = courses[cid]
        native.require(saved['enabled'] and len(saved['itineraries']) == 1,
                       f'{cid} needs one enabled, unambiguous saved Itinerary')
        itinerary, = saved['itineraries']
        trace = route_trace(project, by_itinerary[itinerary])
        first, last = trace['visits'][0], trace['visits'][-1]
        end_index = len(trace['visits']) - 1
        expected = {}
        if mode == 'linked' and index > 0:
            expected[0] = (False, course_ids[index - 1], minimum)
        if mode == 'linked' and index < last_index:
            expected[end_index] = (True, course_ids[index + 1], minimum)
        rows, ports = native_ports(saved_rows, cid, len(trace['visits']), expected)
        native.require([text(row, 5) for row in rows] == [visit['station_sign'] for visit in trace['visits']]
                       and all(text(row, 2) in UNBOUND for row in rows),
                       f'{cid} needs direct frozen timetable rows in the exact directed station order')
        depart, arrive = timetable_time(rows[0], 'departure'), timetable_time(rows[-1], 'arrival')
        native.require(depart is not None and arrive is not None and lower <= depart < arrive < upper,
                       f'{cid} does not have direct endpoint clocks inside the saved run window')
        native.require(index == last_index or rows[-1].contents[10].value & 1, f'{cid} requires a saved terminal stop')
        port_keys.extend(ports)
        traces.append(trace)
        planned.append({'course_id': cid, 'itinerary': itinerary, 'origin_end': first['end_key'],
                        'terminal_end': last['end_key'], 'departure_s': depart, 'arrival_s': arrive,
                        'native_connection_rows': ports})
        outcomes.append(InterlockingCourse(
            course_id=cid, origin_station=stations[first['station_sign']], terminal_station=stations[last['station_sign']],
            terminal_stop=True, event_tolerance_s=clock_tolerance, distance_m=trace['route_length_m'],
            distance_tolerance_m=position_tolerance,
        ))

    transfers = []
    monitors = [(doc, row) for doc, root in project.roots.items() for row in groups.records(root, doc)]
    for index, connection in enumerate(connections):
        arrival, departure = traces[index]['visits'][-1], traces[index + 1]['visits'][0]
        expected_end = (project.related(arrival['end_key']) if connection.movement == 'reverse' else arrival['end_key'])
        gap = planned[index + 1]['departure_s'] - planned[index]['arrival_s']
        native.require(expected_end == departure['end_key'] and departure['station_sign'] == arrival['station_sign']
                       and 0 < gap and gap >= minimum,
                       'Saved direction, station identity or connection time differs from the declared turnround')
        midnight = planned[index]['arrival_s'] // 86400 < planned[index + 1]['departure_s'] // 86400
        native.require(connection.crosses_midnight is None or midnight == connection.crosses_midnight,
                       'Requested midnight condition differs from the frozen planned day offsets')
        doc, name = basename(connection.resource.document), groups.name(connection.resource.group)
        matches = [(key, row) for key, row in monitors if groups.name_key(row['name']) == groups.name_key(name)]
        native.require(len(matches) == 1 and matches[0][0] == doc and matches[0][1]['name'] == name,
                       'Select a uniquely named exact worksheet occupation monitor')
        monitor = native_exclusion.bound_group(project.roots[doc], doc, matches[0][1])
        monitored = {(doc, edge) for edge in monitor['edge_ids']}
        native.require(arrival['stop_edge_key'] in monitored and
                       (connection.movement != 'reverse' or traces[index + 1]['edges'][0] in monitored),
                       'Monitor must cover the stopping Edge and, for a reversal, the first returning Edge')
        transfers.append({'predecessor_course': course_ids[index], 'successor_course': course_ids[index + 1],
                          'movement': connection.movement, 'station_sign': arrival['station_sign'],
                          'planned_gap_s': gap, 'crosses_midnight': midnight, 'monitor': monitor})

    return outcomes, {'train': stock_id, 'category': text(category, 1), 'minimum_wait_s': minimum,
                      'courses': planned, 'transfers': transfers}, port_keys


def comparison_key(members, relocation, run_file, verified_port_keys):
    root = Path(relocation['execution_root'])
    normalized, _ = relocate_project(
        members, source_root=root.as_posix(), target_root=(Path(root.anchor) / 'OpenTrackTurnroundComparison').as_posix(),
        run_file=run_file, expected_hashes={name: native.digest(raw) for name, raw in members.items()},
        project_type=EditableItineraryProject,
    )
    timetable_name = relocation['catalog_paths']['timetable']
    timetable, _ = writer.load_next_compatible(normalized.pop(timetable_name))
    rows = timetable_rows(timetable)
    if verified_port_keys:
        counts = incoming_counts(timetable)
        for key in verified_port_keys:
            row = rows[key]
            array = row.contents[9].value
            connection, = catalogs.array(array)
            native.require(counts[id(row)] == counts[id(array)] == counts[id(connection)] == 1,
                           f'A reviewed endpoint Connection6 or its parent is shared: {key}')
            writer.set_elements(array, [])
    return {**{name: native.digest(raw) for name, raw in normalized.items()},
            timetable_name: writer.fingerprint(timetable)}


class TurnroundTrialTools(EvaluateNativeRunTools):
    def prepare_trials(self, args):
        try:
            require_authorization(self.root)
            parent = self.path(args.job_directory)
            native.require(not parent.exists(), 'Select a fresh parent for the isolated original runs')
            sources = [('linked', args.linked)]
            if args.unlinked is not None:
                sources.append(('unlinked', args.unlinked))
            cases, keys = [], []
            for mode, source in sources:
                self.path(source.project_directory)
                control = Control(action='start', project_directory=source.project_directory, run_file=args.run_file,
                                  job_directory=(parent / mode).relative_to(self.root).as_posix(), executable=args.executable,
                                  source_sha256=source.source_sha256, scenarios=[0], timeout_s=args.timeout_s)
                plan = native.plan_start(self.root, control)
                project, evidence, members, relocation, _, _ = native.preview_scenario(
                    plan.job, plan.project, plan.inputs, plan.request, 0)
                outcomes, planned, reviewed = chain_inputs(members, relocation, args.run_file, mode, args.course_ids,
                                                           args.connections, args.position_tolerance_m, args.event_tolerance_s)
                control = control.model_copy(update={'source_sha256': plan.request['source_sha256'],
                    'expectations': {'courses': [row.model_dump(exclude_none=True) for row in outcomes]}})
                verification = VerifyCirculation(
                    mode=mode, courses=outcomes, connections=args.connections,
                    output_directory=(project / 'output').relative_to(self.root).as_posix(),
                    evidence_directory=evidence.relative_to(self.root).as_posix(),
                )
                frozen = PreparedTrial(verification=verification,
                                       effective_input_sha256={name: native.digest(raw) for name, raw in members.items()})
                cases.append({'mode': mode, 'start_arguments': control.model_dump(mode='json', exclude_none=True),
                              'planned_chain': planned, 'check': frozen.model_dump(mode='json', exclude_none=True)})
                if args.unlinked is not None:
                    keys.append(comparison_key(members, relocation, args.run_file, reviewed))
            if keys:
                native.require(keys[0] == keys[1],
                               'The control changes other settings, archives or timetable fields besides the reviewed endpoint connections')
            return {'state': 'prepared', 'cases': cases, 'execute_serially': True,
                    'simulation_tool': 'opentrack_simulation_control',
                    'evidence_tool': 'opentrack_verify_prepared_native_turnround_trials',
                    'evidence_arguments': {'cases': [case['check'] for case in cases]},
                    'isolated_connection_control_prepared': bool(keys), 'native_simulation_verified': False}
        except SoftwareAuthorizationError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_TURNROUND_TRIAL_PREPARE', 'Could not prepare the saved turnround chain',
                           str(exc)[:500]) from exc

    def verify_trials(self, args):
        try:
            require_authorization(self.root)
            reports, keys = [], []
            for case in args.cases:
                spec = case.verification
                evidence_dir = self.path(spec.evidence_directory)
                if not evidence_dir.exists() or not (evidence_dir / 'process.json').exists():
                    reports.append({'mode': spec.mode, 'state': 'not_run' if not evidence_dir.exists() else 'not_observed',
                                    'verified': False})
                    continue
                evidence_dir = self.directory(spec.evidence_directory)
                evidence = read_receipts(evidence_dir, secure_bytes=self.secure_bytes)
                if evidence.get('outcome') != 'exited' or evidence['exit_code'] != 0:
                    reports.append({'mode': spec.mode, 'state': 'failed', 'verified': False,
                                    'process_outcome': evidence.get('outcome'), 'process_exit_code': evidence['exit_code']})
                    continue
                native.require(evidence['input_sha256'] == case.effective_input_sha256,
                               'Original run does not match the prepared effective input hashes')
                output = self.directory(spec.output_directory)
                _, _, sealed, provenance, frozen = bound_run(evidence, output, self.secure_bytes)
                native.require(frozen and frozen['delay_scenario'] == '0' and provenance['executable_matches'],
                               'Expected the supported original executable and frozen Delay Scenario 0')
                root = frozen['project_root']
                names = {role: Path(frozen['paths'][name]).relative_to(root).as_posix() for role, name in CATALOG_KEYS.items()}
                relocation = {'execution_root': root.as_posix(), 'catalog_paths': names,
                              'documents': [Path(name).relative_to(root).as_posix() for name in frozen['topology_documents']]}
                members = {name: read_member(evidence_dir / 'inputs', name, nested=True, secure_bytes=self.secure_bytes)
                           for name in case.effective_input_sha256}
                native.require({name: native.digest(raw) for name, raw in members.items()} == case.effective_input_sha256,
                               'Frozen inputs changed during the original evidence read')
                run_file, = [name for name in members if name.lower().endswith('.run')]
                position_tolerance, = {row.distance_tolerance_m for row in spec.courses}
                clock_tolerance, = {row.event_tolerance_s for row in spec.courses}
                native.require(position_tolerance is not None, 'Prepared cases require an explicit distance tolerance')
                outcomes, _, reviewed = chain_inputs(members, relocation, run_file, spec.mode,
                                                     [row.course_id for row in spec.courses], spec.connections,
                                                     position_tolerance, clock_tolerance)
                native.require(outcomes == spec.courses, 'Native course verification differs from the frozen preparation')
                if len(args.cases) == 2:
                    keys.append(comparison_key(members, relocation, run_file, reviewed))
                request = spec.model_dump(exclude={'output_directory', 'evidence_directory'}, exclude_none=True)
                result = audit(output, evidence, request, secure_bytes=self.secure_bytes)
                native.require(result['original_output_sha256'].items() <= sealed.items(),
                               'Original turnround readback used files outside the recorded output seals')
                reports.append({'mode': spec.mode, 'state': 'read_back', **result})
            pair_bound = len(keys) == 2 and keys[0] == keys[1]
            native.require(len(keys) < 2 or pair_bound, 'The launched cases do not isolate the reviewed endpoint connections')
            return {'verified': all(row['verified'] for row in reports), 'cases': reports,
                    'isolated_connection_control_verified': pair_bound and all(row['verified'] for row in reports)}
        except SoftwareAuthorizationError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_TURNROUND_TRIAL_READBACK', 'Could not read back the prepared turnround trials',
                           str(exc)[:500]) from exc


def tool_definitions(root):
    service = TurnroundTrialTools(root)
    return [
        ('opentrack_prepare_native_turnround_trials',
         'Prepare one scenario-0 original turnround or a serial linked/unlinked pair from saved projects. '
         'Bind named Courses, directed termini, reciprocal connection rows and exact monitors. Read only.',
         PrepareTurnroundTrials, service.prepare_trials),
        ('opentrack_verify_prepared_native_turnround_trials',
         'Read prepared original turnround evidence, including frozen input seals, native activation, motion and occupation. '
         'When a control is supplied, bind the completed pair to the isolated endpoint connection change. Read only.',
         VerifyPreparedTurnroundTrials, service.verify_trials),
    ]
