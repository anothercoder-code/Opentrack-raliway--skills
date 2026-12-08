"""Run an isolated bridge-authored diamond with original OpenTrack SOAP dispatch."""

import argparse
from hashlib import sha256
from pathlib import Path
import sys
from time import monotonic, monotonic_ns, sleep

from . import native_execution as native
from .native_otd import OTDProtocolError, ROUTE_COMMANDS
from .native_otd_bootstrap import OTDLaunchSettings, wait_for_otd_ready
from .native_otd_callbacks import CallbackCapture
from .native_otd_diamond_candidate import load_diamond_candidate
from .native_otd_diamond_evidence import verify_diamond_trial
from .simulation_evidence import Control


INITIAL_CLOCK = 37261.0
GATES_CLOCK = 37345.0
FINAL_CLOCK = 37660.0


class Evidence:
    def __init__(self, directory, routes):
        self.directory = directory
        self.routes = routes
        self.exchanges = []
        self.commands = []
        self.samples = []
        (directory / 'soap-requests').mkdir(exist_ok=False)
        (directory / 'soap-responses').mkdir(exist_ok=False)

    def record_exchange(self, payload, result, response=None):
        number = f'{len(self.exchanges) + 1:04d}'
        path = self.directory / 'soap-requests' / f'{number}.xml'
        with path.open('xb') as request:
            request.write(payload)
        row = {
            **result, 'body_file': path.relative_to(self.directory).as_posix(),
            'body_sha256': sha256(payload).hexdigest(),
        }
        if response:
            reply = self.directory / 'soap-responses' / f'{number}.bin'
            with reply.open('xb') as stream:
                stream.write(response)
            row.update(response_file=reply.relative_to(self.directory).as_posix(),
                       response_sha256=sha256(response).hexdigest())
        self.exchanges.append(row)
        attributes = row['attributes']
        actions = {tag: action for action, tag in ROUTE_COMMANDS.items()}
        if row['command'] in actions and any(
            (attributes['routeID'], attributes['trainID']) == (spec['otd_route_id'], spec['course_id'])
            for spec in self.routes.values()
        ):
            self.commands.append({
                **row, 'action': actions[row['command']], 'route_id': attributes['routeID'],
                'course_id': attributes['trainID'], 'time_s': float(attributes['time']),
            })


class PausedSimulation:
    def __init__(self, client, bridge_error, worksheet, element_id, routes, evidence):
        courses = [routes[line]['course_id'] for line in ('A', 'B')]
        self.requests = [
            {'document_path': str(worksheet), 'element_ids': [element_id],
             'course_ids': courses, 'pending_edge_id': routes[line]['crossing_edge_id']}
            for line in ('A', 'B')
        ]
        self.client = client
        self.bridge_error = bridge_error
        self.evidence = evidence

    def wait(self, predicate, description, *, seconds=20.0):
        deadline = monotonic() + seconds
        latest = None
        while monotonic() < deadline:
            try:
                a, b = [self.client.call('read_simulation_elements', spec) for spec in self.requests]
            except self.bridge_error as exc:
                waiting_for_worksheet = (
                    exc.code == 'NOT_FOUND' and exc.message == 'reviewed worksheet is not uniquely loaded'
                )
                if exc.code != 'SIMULATION_NOT_PAUSED' and not waiting_for_worksheet:
                    raise
            else:
                native.require(all(a[key] == b[key] for key in ('state', 'time_s', 'step_s', 'elements', 'courses')),
                               'Original state changed during the two physical Edge reads')
                native.require(a['state'] == 2 and abs(a['step_s'] - .2) < .001,
                               'Expected one paused original 0.2 s simulation')
                latest = {**a, 'queues_by_edge': [a['pending_queue'], b['pending_queue']],
                          'observed_monotonic_ns': monotonic_ns()}
                del latest['pending_queue']
                if predicate(latest):
                    self.evidence.samples.append(latest)
                    return latest
            sleep(.08)
        if latest is not None:
            self.evidence.samples.append(latest)
        raise TimeoutError(f'Original simulation did not show {description}')

    def step(self, last):
        self.client.call('step_simulation', {})
        after = self.wait(lambda row: row['time_s'] > last['time_s'], 'the next paused step', seconds=10)
        native.require(abs(after['time_s'] - last['time_s'] - last['step_s']) <= .025,
                       'Original advanced by more than one configured step')
        return after

    def advance(self, last, condition, description, *, limit_s):
        start = last['time_s']
        while not condition(last) and last['time_s'] < start + limit_s:
            last = self.step(last)
        native.require(condition(last), f'Original stepping did not show {description}')
        return last


def _owner(sample):
    element, = sample['elements']
    return element['owner_course']


def _pending(sample, spec, activation):
    for queue in sample['queues_by_edge']:
        if queue['edge_id'] != spec['crossing_edge_id']:
            continue
        for event in queue['events']:
            if (event['kind'] == 'reserve_try' and event['course_id'] == spec['course_id']
                    and event['route_name'] == spec['route_name']
                    and event['first_end_id'] == spec['start_end_id'] and event['matches_requested_edge']
                    and abs(event['activation_s'] - activation) < .03):
                return True
    return False


def _at(sample, clock):
    return abs(sample['time_s'] - clock) < .03


def _route(soap, action, spec, time_s, *, approach=False):
    key = 'approach_otd_route_id' if approach else 'otd_route_id'
    soap.route(action, spec['course_id'], spec[key], time_s)


def _dispatch(soap, simulation, routes, case, transcript, callbacks):
    a, b = routes['A'], routes['B']
    aid, bid = a['course_id'], b['course_id']
    initial = simulation.wait(lambda row: _at(row, INITIAL_CLOCK), 'both Courses at the initial breakpoint')
    native.require(all(course['present'] for course in initial['courses']) and _owner(initial) is None,
                   'The dispatch fixture must start with both Courses present and an unreserved diamond')
    for spec in (a, b):
        _route(soap, 'reserve', spec, INITIAL_CLOCK + .8, approach=True)
    soap.pause(GATES_CLOCK)
    soap.start(0)
    paused = simulation.wait(lambda row: _at(row, GATES_CLOCK), 'both Courses at the gates', seconds=35)
    native.require(_owner(paused) is None, 'Original granted a crossing before its SOAP command')
    transcript['gate_baseline_s'] = paused['time_s']
    activation_a = round(paused['time_s'] + 1.0, 2)
    _route(soap, 'reserve', a, activation_a)
    paused = simulation.wait(
        lambda row: _at(row, GATES_CLOCK) and _pending(row, a, activation_a),
        'the exact pending SOAP reserve for A')
    held = simulation.advance(paused, lambda row: _owner(row) == aid, 'A becomes the owner', limit_s=5)

    activation_b = round(held['time_s'] + 1.0, 2)
    _route(soap, 'reserve', b, activation_b)
    held = simulation.wait(
        lambda row: _at(row, held['time_s']) and _owner(row) == aid and _pending(row, b, activation_b),
        'the exact pending SOAP reserve for B while A holds the diamond')
    transcript['scheduled_crossing_requests_s'] = {'A': activation_a, 'B': activation_b}
    if case == 'cancel':
        _route(soap, 'cancel', b, held['time_s'])
        after = simulation.wait(
            lambda row: _at(row, held['time_s']) and _owner(row) == aid and not _pending(row, b, activation_b),
            'SOAP cancel removes the B ReserveTry at the unchanged paused clock')
        simulation.advance(after, lambda row: row['time_s'] > activation_b + .08 and _owner(row) == aid,
                           'the canceled activation passes while A still owns the diamond', limit_s=5)
    else:
        following = simulation.advance(
            held, lambda row: _owner(row) == bid,
            'the running A clears and B takes ownership', limit_s=155)
        transcript['b_handover_sample_s'] = following['time_s']
        soap.pause(FINAL_CLOCK)
        soap.start(0)
        simulation.wait(lambda row: _at(row, FINAL_CLOCK), 'both running Courses beyond the diamond', seconds=35)
    soap.end(0)
    deadline = monotonic() + 8
    while monotonic() < deadline:
        if any(row['event'] == 'simStopped' for row in callbacks.snapshot()['events']):
            transcript['native_stop_callback_received'] = True
            break
        sleep(.1)


def run_diamond_trial(data_root, candidate_file, trial_directory, case, settings):
    root = Path(data_root).resolve(strict=True)
    binding = load_diamond_candidate(root, Path(candidate_file))
    routes = binding['routes']
    trial = native.child_path(root, Path(trial_directory).as_posix())
    workspace = native.child_path(root, 'OTAI/workspaces')
    native.require(trial != workspace and trial.is_relative_to(workspace) and not trial.exists(),
                   'Choose a fresh owned trial beneath OTAI/workspaces')
    stock = native.child_path(root, binding['executable'])
    bridge = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    sys.path.insert(0, str(bridge / 'python'))
    from opentrack_runtime_bridge.client import BridgeError, RuntimeBridgeSession

    control = Control.model_validate({
        'action': 'start', 'project_directory': binding['project_directory'],
        'job_directory': trial.relative_to(root).as_posix(), 'run_file': binding['run_file'],
        'executable': binding['executable'], 'source_sha256': binding['source_sha256'],
        'mode': 'interactive', 'scenarios': [0], 'timeout_s': 360,
        'breakpoint': {'clock': '10:21:01'}, 'expectations': binding['expectations'],
    })
    with native.native_lock():
        plan = native.plan_start(root, control)
        project, frozen, members = native.prepare_scenario(plan.job, plan.project, plan.inputs, plan.request, 0)
        worksheet = native.child_path(project, binding['worksheet_member'])
        fingerprint = binding['source_sha256'][binding['worksheet_member']]
        native.require(native.digest(worksheet.read_bytes()) == fingerprint, 'Staged runtime worksheet differs')
        journal = Evidence(trial, routes)
        transcript = {
            'case': case, 'stock_executable_sha256': native.digest(stock.read_bytes()),
            'worksheet_sha256': fingerprint, 'commands': journal.commands, 'samples': journal.samples,
            'soap_exchanges': journal.exchanges, 'callback_receipt': 'callbacks/receipt.json',
            'effective_input_sha256': {name: native.digest(raw) for name, raw in members.items()},
            'frozen_evidence_directory': frozen.relative_to(trial).as_posix(),
        }
        session = RuntimeBridgeSession(
            bridge / 'out/ot-runtime-bridge.exe', stock, data_root=root,
            observe_runfile=project / binding['run_file'],
            observe_otd=(settings.server_port, settings.callback_port),
        )
        try:
            with CallbackCapture(root, trial / 'callbacks', settings.callback_port) as capture:
                with session as client:
                    pid = session.session_info['pid']
                    transcript['original_process'] = native.process_identity(pid)
                    transcript['bridge_health'] = client.health()
                    native.require(transcript['original_process'] is not None
                                   and transcript['bridge_health']['otd_loopback_only'] is True
                                   and not transcript['bridge_health']['mock_mode'],
                                   'Require an owned original bridge and loopback-only SOAP control')
                    try:
                        soap, transcript['otd_startup'] = wait_for_otd_ready(
                            root, settings, pid, exchange_recorder=journal.record_exchange)
                    except OTDProtocolError:
                        try:
                            transcript['bridge_health_after_startup_attempt'] = client.health()
                        except (BridgeError, OSError) as exc:
                            transcript['bridge_health_after_startup_attempt'] = {'error': str(exc)}
                        raise
                    simulation = PausedSimulation(client, BridgeError, worksheet, binding['shared_element'],
                                                  routes, journal)
                    _dispatch(soap, simulation, routes, case, transcript, capture)
            transcript['owned_original_exited'] = (
                native.process_identity(pid) != transcript['original_process'])
            native.require(transcript['owned_original_exited'], 'The owned original process is still active')
            native.require(all(native.digest(native.child_path(frozen / 'inputs', name).read_bytes())
                               == expected for name, expected in transcript['effective_input_sha256'].items()),
                           'Frozen native trial inputs changed')
            load_diamond_candidate(root, Path(candidate_file))
            occupation = project / 'output' / f"OT_Occ_{binding['occupation_group']}.occ"
            if case == 'run_through' and occupation.is_file():
                transcript['occupation_file'] = occupation.relative_to(trial).as_posix()
                transcript['occupation_group'] = binding['occupation_group']
        except (OSError, RuntimeError, ValueError, TimeoutError) as exc:
            transcript['error'] = {'type': type(exc).__name__, 'message': str(exc)}
            raise
        finally:
            native.write_json(trial / 'trial.json', transcript)
        return write_verification(binding, trial)


def write_verification(binding, trial):
    result = verify_diamond_trial(binding, trial, 'trial.json')
    native.write_json(trial / 'verification.json', result)
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--data-root', type=Path, required=True)
    parser.add_argument('--candidate', type=Path, required=True)
    parser.add_argument('--trial', type=Path, required=True)
    parser.add_argument('--case', choices=('cancel', 'run_through'))
    parser.add_argument('--server-port', type=int)
    parser.add_argument('--callback-port', type=int)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args(argv)
    root = args.data_root.resolve(strict=True)
    if args.verify_only:
        binding = load_diamond_candidate(root, args.candidate)
        result = write_verification(binding, native.child_path(root, args.trial.as_posix()))
    else:
        if args.case is None or args.server_port is None or args.callback_port is None:
            parser.error('Select the original trial case and two distinct local ports.')
        settings = OTDLaunchSettings(args.server_port, args.callback_port)
        result = run_diamond_trial(root, args.candidate, args.trial, args.case, settings)
    scopes = ('cancellation',) if result['case'] == 'cancel' else ('reservation', 'run_through_release')
    for scope in scopes:
        print(scope, result[scope]['status'], flush=True)
    return 0 if all(result[scope]['verified'] for scope in scopes) else 1


if __name__ == '__main__':
    raise SystemExit(main())
