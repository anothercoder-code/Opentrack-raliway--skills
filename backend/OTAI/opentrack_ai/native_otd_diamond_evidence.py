"""Read back a stock bridge-to-OTD diamond trial from its frozen artifacts."""

from hashlib import sha256
import json
import math
from pathlib import Path
import re
from struct import pack, unpack

from .catalog import EXPECTED_EXE_SHA256
from .native_otd import ROUTE_COMMANDS, _LOOPBACK, _RESPONSE_LIMIT, _soap_element, _status_element
from .native_otd_callbacks import parse_callback


CALLBACK_CLOCK_TOLERANCE = 0.051
MONITOR_CLOCK_TOLERANCE = 0.011
BRIDGE_CLOCK_TOLERANCE = 0.025
# Stock OTElement.printOccState maps 2 to elOccupied. States 3–5 are reservations.
NATIVE_OCCUPIED = 2
NATIVE_RESERVED = 1
STARTUP_COMMANDS = ('getOpenTrackVersionRequest', 'getLifeRequest')
# Stock control commands acknowledge with HTTP 200 and an empty body.
DISPATCH_COMMANDS = frozenset({*ROUTE_COMMANDS.values(), 'pauseSimulation', 'startSimulation',
                               'endSimulation', 'stepSimulation'})
DEFAULT_FROZEN_EVIDENCE = 'runs/0/evidence'


def _require(condition, message):
    if not condition:
        raise ValueError(message)


def _digest(data):
    return sha256(data).hexdigest()


def _sha(value):
    _require(isinstance(value, str) and re.fullmatch(r'[0-9a-f]{64}', value), 'Invalid SHA-256 identity')
    return value


def _clock(value):
    _require(type(value) in (float, int) and math.isfinite(value) and 0 <= value <= 172800,
             'Invalid original simulation clock')
    return float(value)


def _float32(value):
    return unpack('<f', pack('<f', _clock(value)))[0]


def _raw_clock(bits):
    _require(type(bits) is int and 0 <= bits <= 0xffffffff, 'Invalid original binary32 clock bits')
    return _clock(unpack('<f', pack('<I', bits))[0])


def _trial_file(directory, name):
    _require(isinstance(name, (str, Path)), 'Expected a trial artifact path')
    path = (directory / name).resolve(strict=True)
    _require(path.is_file() and path.is_relative_to(directory), 'Evidence must be confined to the current trial')
    return path


def _callbacks(directory, receipt):
    path = _trial_file(directory, receipt.get('callbacks_file', 'callbacks/receipt.json'))
    raw = path.read_bytes()
    capture = json.loads(raw)
    rows = capture['events']
    start, end = capture['started_monotonic_ns'], capture['finished_monotonic_ns']
    port = capture.get('listen_port')
    _require(capture['listen_host'] == _LOOPBACK and type(start) is int and type(end) is int and start < end
             and (port is None or (type(port) is int and 1 <= port <= 65535))
             and capture['callbacks_received'] == len(rows) <= 100000
             and not capture['rejected_post_count'] and not capture['overflow_post_count'],
             'Require a complete, sealed loopback callback capture')
    paths = set()
    previous = start
    events = []
    for sequence, row in enumerate(rows, 1):
        body = _trial_file(directory, row['body_file'])
        stamp = row['received_monotonic_ns']
        _require(body.parent == path.parent and body not in paths and row['sequence'] == sequence
                 and type(stamp) is int and previous <= stamp <= end and row['peer_host'] == _LOOPBACK,
                 'Callback identity, chronology, or loopback peer does not match the capture')
        paths.add(body)
        previous = stamp
        payload = body.read_bytes()
        _require(_digest(payload) == _sha(row['body_sha256']), 'Original callback bytes changed')
        parsed = parse_callback(payload)
        _require(all(row.get(key) == value for key, value in parsed.items()), 'Parsed callback does not match original bytes')
        events.append({**parsed, 'body_file': row['body_file'], 'body_sha256': row['body_sha256'],
                       'sequence': sequence, 'received_utc': row['received_utc'], 'received_monotonic_ns': stamp})
    return events, {'path': path.relative_to(directory).as_posix(), 'sha256': _digest(raw),
                    'started_monotonic_ns': start, 'finished_monotonic_ns': end, 'listen_port': port}


def _exchanges(directory, receipt, capture):
    """Check that every SOAP POST of the session is sealed, ordered and accounted for."""
    rows = receipt.get('soap_exchanges')
    _require(isinstance(rows, list) and 0 < len(rows) <= 100000, 'Require the sealed SOAP exchange inventory')
    requests_dir = (directory / 'soap-requests').resolve(strict=True)
    responses_dir = (directory / 'soap-responses').resolve(strict=True)
    _require(requests_dir.is_relative_to(directory) and responses_dir.is_relative_to(directory),
             'SOAP evidence must be confined to the current trial')
    request_names, response_names = set(), set()
    previous = capture['started_monotonic_ns']
    finished = capture['finished_monotonic_ns']
    startup, dispatch = [], []
    for number, row in enumerate(rows, 1):
        body = _trial_file(directory, row['body_file'])
        _require(body.parent == requests_dir and body.name == f'{number:04d}.xml',
                 'SOAP request files must be numbered in exchange order')
        request_names.add(body.name)
        payload = body.read_bytes()
        _require(0 < len(payload) <= _RESPONSE_LIMIT and _digest(payload) == _sha(row['body_sha256']),
                 'SOAP request bytes changed')
        element = _soap_element(payload)
        _require(element.tag == row['command'] and dict(element.attrib) == row['attributes'],
                 'Recorded SOAP command differs from its raw request')
        sent, ack = row['sent_monotonic_ns'], row['ack_monotonic_ns']
        status, length = row['http_status'], row['response_body_bytes']
        _require(type(sent) is int and previous <= sent <= finished,
                 'SOAP exchanges are not ordered within the recorded original session')
        response = None
        if 'response_file' in row:
            reply = _trial_file(directory, row['response_file'])
            _require(reply.parent == responses_dir and reply.name == f'{number:04d}.bin',
                     'SOAP response files must be numbered in exchange order')
            response_names.add(reply.name)
            response = reply.read_bytes()
            _require(_digest(response) == _sha(row['response_sha256']) and len(response) == length,
                     'SOAP response bytes changed')
        completed = ack is not None
        if completed:
            _require(type(ack) is int and sent <= ack <= finished and status == 200 and type(length) is int
                     and (length == 0) == (response is None),
                     'A completed SOAP exchange must carry HTTP 200 and its exact sealed reply')
            previous = ack
        else:
            _require(length is None and response is None, 'A failed SOAP exchange cannot carry a reply')
            previous = sent
        entry = {**row, 'number': number, 'completed': completed, 'element': element, 'response': response}
        if element.tag in STARTUP_COMMANDS and not dispatch:
            startup.append(entry)
            continue
        _require(element.tag in DISPATCH_COMMANDS, 'Unexpected SOAP command after the startup handshake')
        _require(completed and status == 200 and length == 0 and response is None,
                 'Each original control command must be acknowledged with HTTP 200 and an empty body')
        dispatch.append(entry)
    _require({path.name for path in requests_dir.iterdir()} == request_names
             and {path.name for path in responses_dir.iterdir()} == response_names,
             'SOAP evidence directories contain unrecorded requests or replies')
    return startup, dispatch


def _startup(receipt, identity, capture, startup):
    """Bind the startup receipt to the owned listener and its sealed version/watchdog replies."""
    info = receipt.get('otd_startup')
    _require(isinstance(info, dict), 'Missing the original OTD startup handshake receipt')
    listener, target, domain = info['listener'], info['callback_target'], info['argument_domain']
    port = listener.get('port')
    _require(type(port) is int and 1 <= port <= 65535
             and listener == {'host': _LOOPBACK, 'port': port, 'pid': identity['pid']},
             'OTD listener must be the owned original process on IPv4 loopback')
    callback_port = capture['listen_port']
    _require(callback_port is not None and callback_port != port
             and target == {'host': _LOOPBACK, 'port': callback_port},
             'OTD callback target must be the sealed loopback recorder')
    _require(isinstance(domain, dict) and domain.get('OT_PSMServerPort') == str(port)
             and domain.get('OT_OTDPort') == str(callback_port) and domain.get('OT_OTDHostName') == _LOOPBACK
             and domain.get('OT_OTDUseOTD') == 'YES' and domain.get('OT_OTDSoapCommunicationMode') == '1',
             'Startup argument domain differs from the sealed listener and callback ports')
    _require(len(startup) >= 2 and [row['element'].tag for row in startup[-2:]] == list(STARTUP_COMMANDS)
             and all(row['completed'] and row['response'] is not None for row in startup[-2:]),
             'Require a sealed successful version and watchdog handshake before dispatch')
    version_row, watchdog_row = startup[-2:]
    version = _status_element(version_row['response'], 'getOpenTrackVersionResponse').attrib.get('version')
    _require(re.fullmatch(r'[0-9]+(?:\.[0-9]+){1,3}', version or '') and version == info['original_soap_version'],
             'Startup receipt version differs from the sealed original reply')
    request = watchdog_row['element']
    sent_value = info['watchdog_request']
    _require(type(sent_value) is int and len(request) == 1 and request[0].tag == 'Watchdog'
             and request[0].attrib == {'value': str(sent_value)}, 'Sealed watchdog request differs from the receipt')
    echo = _status_element(watchdog_row['response'], 'getLifeResponse')
    _require(len(echo) == 1 and echo[0].tag == 'Watchdog'
             and echo[0].attrib == {'value': str(sent_value + 1), 'module': 'OT'}
             and info['watchdog_response'] == sent_value + 1,
             'Sealed watchdog echo differs from the original handshake')
    return {'status': 'verified', 'verified': True, 'listener': listener, 'callback_target': target,
            'original_soap_version': version, 'watchdog': [sent_value, sent_value + 1],
            'handshake_attempts': len(startup), 'handshake_request_files': [row['body_file'] for row in startup[-2:]]}


def _inputs(directory, receipt, binding, sheet, fingerprint):
    """Bind the complete frozen run closure to the candidate and its relocation receipt."""
    frozen = receipt.get('frozen_evidence_directory', DEFAULT_FROZEN_EVIDENCE)
    relocation_path = _trial_file(directory, f'{frozen}/relocation.json')
    raw = relocation_path.read_bytes()
    relocation = json.loads(raw)
    effective, source = receipt['effective_input_sha256'], binding['source_sha256']
    _require(isinstance(effective, dict) and effective and set(effective) == set(source),
             'Effective inputs must cover exactly the candidate run closure')
    _require(relocation['source_sha256'] == source and relocation['effective_input_sha256'] == effective
             and relocation['run_file'] == binding['run_file'] and relocation['member_count'] == len(source),
             'Relocation receipt does not bind the candidate source and the trial inputs')
    unchanged = relocation['unchanged_members']
    _require(set(unchanged) <= set(source) and all(effective[name] == source[name] for name in unchanged)
             and effective.get(sheet) == fingerprint,
             'Members reported unchanged differ from the candidate source')
    inputs = (directory / frozen / 'inputs').resolve(strict=True)
    _require(inputs.is_relative_to(directory), 'Frozen inputs must be confined to the current trial')
    files = {path.relative_to(inputs).as_posix(): path for path in inputs.rglob('*') if path.is_file()}
    _require(set(files) == set(effective), 'Frozen trial inputs are incomplete or contain extra files')
    for name, path in files.items():
        _require(_digest(path.read_bytes()) == _sha(effective[name]), f'Frozen trial input changed: {name}')
    return {'status': 'verified', 'verified': True, 'members': len(effective),
            'relocation': relocation_path.relative_to(directory).as_posix(), 'relocation_sha256': _digest(raw),
            'unchanged_members': sorted(unchanged), 'relocated_members': sorted(set(effective) - set(unchanged))}


def _commands(directory, rows, targets, capture, dispatch):
    commands = []
    seen = set()
    previous = capture['started_monotonic_ns']
    exchanges = {row['body_file']: row for row in dispatch}
    route_tags = set(ROUTE_COMMANDS.values())
    expected = {row['body_file'] for row in dispatch if row['element'].tag in route_tags
                and (row['attributes']['routeID'], row['attributes']['trainID']) in targets}
    _require({row['body_file'] for row in rows} == expected and len(rows) == len(expected),
             'Route commands must list exactly the recorded candidate Route exchanges')
    for row in rows:
        exchange = exchanges[row['body_file']]
        _require(all(row.get(key) == exchange[key] for key in (
            'command', 'attributes', 'sent_monotonic_ns', 'ack_monotonic_ns', 'http_status',
            'response_body_bytes', 'body_sha256')), 'Route command differs from its recorded exchange')
        action = row['action']
        _require(action in ROUTE_COMMANDS, 'Unexpected OTD Route command')
        route, course, clock = row['route_id'], row['course_id'], _clock(row['time_s'])
        sent, ack = row['sent_monotonic_ns'], row['ack_monotonic_ns']
        _require(type(sent) is int and type(ack) is int and previous <= sent <= ack <= capture['finished_monotonic_ns'],
                 'OTD request timing does not fall within the recorded original session')
        previous = ack
        _require((route, course) in targets, 'SOAP route and train do not match the candidate binding')
        _require(row['http_status'] == 200 and row.get('application_confirmed', False) is False,
                 'OTD transport acknowledgement must be separate from command application')
        body = _trial_file(directory, row['body_file'])
        _require(body not in seen and 0 < body.stat().st_size <= _RESPONSE_LIMIT, 'Invalid or reused SOAP request body')
        seen.add(body)
        payload = body.read_bytes()
        _require(_digest(payload) == _sha(row['body_sha256']), 'SOAP request bytes changed')
        element = _soap_element(payload)
        _require(element.tag == ROUTE_COMMANDS[action] and set(element.attrib) == {'routeID', 'trainID', 'time'}
                 and not len(element) and not (element.text or '').strip() and element.attrib['routeID'] == route
                 and element.attrib['trainID'] == course and _float32(float(element.attrib['time'])) == _float32(clock),
                 'Raw SOAP request does not match the reported route, train, or activation clock')
        commands.append({**row, 'time_s': _float32(clock)})
    return commands


def _candidate_worksheet(binding, receipt):
    matches = [name for name in binding['source_sha256'] if name.lower().endswith('.opentrack')]
    _require(len(matches) == 1, 'Select a candidate containing exactly one native worksheet')
    name, = matches
    digest = _sha(binding['source_sha256'][name])
    _require(receipt['worksheet_sha256'] == digest, 'Original trial does not name the bound worksheet SHA-256')
    return name, digest


def _samples(directory, receipt, element_id, routes, sheet, fingerprint):
    owner_ids = {route['course_id'] for route in routes.values()}
    native_path = None
    samples = []
    previous = -1
    previous_host = -1
    _require(len(receipt['samples']) <= 50000, 'Original sampling receipt is too large')
    for row in receipt['samples']:
        step = _clock(row['step_s'])
        _require(row['state'] == 2 and 0 < step <= 2, 'Require a paused original simulation sample')
        owners = [item for item in row['elements'] if item['element_id'] == element_id]
        _require(len(owners) == 1, 'Bridge sample does not identify one shared safety element')
        owner = owners[0]
        _require(owner['owner_course'] in owner_ids | {None} and type(owner['occ_state']) is int,
                 'Unexpected original safety owner or occupation state')
        _require({item['course_id'] for item in row['courses']} == owner_ids,
                 'Require both exact Courses in each original bridge query')
        queues = row.get('queues_by_edge', [row.get('pending_queue')])
        _require(queues and all(isinstance(queue, dict) for queue in queues),
                 'Require original bridge event queues for the reviewed physical Edges')
        clocks = {_raw_clock(queue['clock_f32_bits']) for queue in queues}
        _require(len(clocks) == 1, 'Original raw queue clocks differ within the same sample')
        clock, = clocks
        _require(previous <= clock and abs(clock - _clock(row['time_s'])) <= BRIDGE_CLOCK_TOLERANCE,
                 'Bridge state is not in chronological order or does not match the queue snapshot')
        host = row.get('observed_monotonic_ns')
        if host is not None:
            _require(type(host) is int and previous_host <= host, 'Bridge receipt wall-clock order differs')
            previous_host = host
        previous = clock
        edges = set()
        for queue in queues:
            path = _trial_file(directory, queue['document_path'])
            _require(path.name.casefold() == Path(sheet).name.casefold() and queue['element_id'] == element_id,
                     'Pending queue does not identify the reviewed worksheet and safety element')
            if native_path is None:
                _require(_digest(path.read_bytes()) == fingerprint, 'Loaded original worksheet differs from native bridge candidate')
                native_path = path
            _require(path == native_path, 'Original bridge snapshots identify different worksheets')
            _require(queue['edge_id'] not in edges and any(queue['edge_id'] in spec['edge_ids'] for spec in routes.values()),
                     'Unexpected or duplicated queue Edge')
            edges.add(queue['edge_id'])
        samples.append({'clock': clock, 'step': step, 'owner': owner['owner_course'], 'occ_state': owner['occ_state'],
                        'host': host, 'queues': queues})
    _require(native_path is not None, 'Missing paused original bridge evidence')
    return samples, native_path.relative_to(directory).as_posix()


def _route_events(events, spec, name):
    return [item for item in events if item['event'] == name and item.get('route_id') == spec['otd_route_id']
            and item.get('course_id') == spec['course_id']]


def _pending(sample, spec):
    name = spec.get('route_name') or spec['selector']['name']
    matches = {}
    for queue in sample['queues']:
        if queue['edge_id'] not in spec['edge_ids']:
            continue
        for event in queue['events']:
            index = event.get('route_edge_index', -1)
            if (event['kind'] == 'reserve_try' and event['course_id'] == spec['course_id']
                    and event['route_name'] == name and event['first_end_id'] == spec['end_ids'][0]
                    and event['matches_requested_edge'] is True and 0 <= index < len(spec['edge_ids'])
                    and spec['edge_ids'][index] == queue['edge_id']):
                raw = _raw_clock(event['activation_f32_bits'])
                _require(abs(raw - _clock(event['activation_s'])) <= BRIDGE_CLOCK_TOLERANCE,
                         'Pending event time disagrees with its original binary32 clock')
                matches[event['queue_index'], event['activation_f32_bits']] = {
                    **event, 'raw_activation_s': raw, 'queried_edge_id': queue['edge_id']}
    return list(matches.values())


def _has_edge_sample(sample, spec):
    return any(queue['edge_id'] in spec['edge_ids'] for queue in sample['queues'])


def _received_after(event, command):
    return event['received_monotonic_ns'] >= command['sent_monotonic_ns']


def _taken_in_window(samples, course, when):
    for before, after in zip(samples, samples[1:]):
        if (before['owner'] != course and after['owner'] == course and after['occ_state'] == NATIVE_RESERVED
                and before['clock'] - CALLBACK_CLOCK_TOLERANCE <= when <= after['clock'] + CALLBACK_CLOCK_TOLERANCE
                and after['clock'] - before['clock'] <= after['step'] + BRIDGE_CLOCK_TOLERANCE):
            return [before['clock'], after['clock']]
    return None


def _result(checks, **evidence):
    verified = all(checks.values())
    return {'status': 'verified' if verified else 'failed', 'verified': verified, 'checks': checks, **evidence}


def _reservation(commands, events, samples, routes):
    a, b = routes['A'], routes['B']
    ra = next((cmd for cmd in commands if cmd['action'] == 'reserve' and cmd['course_id'] == a['course_id']), None)
    rb = next((cmd for cmd in commands if cmd['action'] == 'reserve' and cmd['course_id'] == b['course_id']), None)
    grants_a = _route_events(events, a, 'routeReserved')
    grants_b = _route_events(events, b, 'routeReserved')
    grant = next((evt for evt in grants_a if ra is not None and _received_after(evt, ra)
                  and evt['time_s'] + CALLBACK_CLOCK_TOLERANCE >= ra['time_s']), None)
    a_queue = next((item for sample in samples if ra is not None and sample['owner'] is None and sample['occ_state'] == 0
                    and (sample['host'] is None or sample['host'] >= ra['sent_monotonic_ns'])
                    for item in _pending(sample, a)
                    if abs(item['raw_activation_s'] - ra['time_s']) <= BRIDGE_CLOCK_TOLERANCE), None)
    owner_window = None if grant is None else _taken_in_window(samples, a['course_id'], grant['time_s'])
    held = [sample for sample in samples if grant is not None and sample['owner'] == a['course_id']
            and sample['clock'] >= grant['time_s'] - CALLBACK_CLOCK_TOLERANCE]
    b_pairs = [(sample, item) for sample in held if rb is not None
               and sample['clock'] < rb['time_s']
               and (sample['host'] is None or sample['host'] >= rb['sent_monotonic_ns'])
               for item in _pending(sample, b) if abs(item['raw_activation_s'] - rb['time_s']) <= BRIDGE_CLOCK_TOLERANCE]
    blocked = None
    if b_pairs and not any(cmd['action'] == 'cancel' and cmd['course_id'] == b['course_id'] for cmd in commands):
        attempted = [
            sample for sample in held
            if rb['time_s'] < sample['clock'] <= rb['time_s'] + 2 * sample['step'] + BRIDGE_CLOCK_TOLERANCE
            and not any(item['time_s'] <= sample['clock'] + CALLBACK_CLOCK_TOLERANCE for item in grants_b)
        ]
        blocked = next(
            ((sample, retry) for sample in attempted for retry in _pending(sample, b)
             if retry['raw_activation_s'] > rb['time_s'] + BRIDGE_CLOCK_TOLERANCE
             and retry['raw_activation_s'] >= sample['clock'] - BRIDGE_CLOCK_TOLERANCE),
            None,
        )
    return _result({'soap_requests_bound_to_both_routes': ra is not None and rb is not None,
                    'scheduled_a_request_observed_in_original_queue': a_queue is not None,
                    'original_a_grant_callback_and_owner_transition': owner_window is not None,
                    'scheduled_b_request_pending_while_a_held': bool(b_pairs),
                    'b_ungranted_and_requeued_after_attempt_while_a_held': blocked is not None},
                   a_reserve_command=ra, b_reserve_command=rb, a_pending=a_queue, a_grant=grant,
                   a_owner_transition_s=owner_window, b_pending=b_pairs[0][1] if b_pairs else None,
                   b_original_retry=blocked[1] if blocked else None,
                   still_a_owner_at_s=blocked[0]['clock'] if blocked else None)


def _cancellation(commands, events, samples, routes):
    a, b = routes['A'], routes['B']
    aid = a['course_id']
    cancels = [cmd for cmd in commands if cmd['action'] == 'cancel']
    cancel = next((cmd for cmd in cancels if cmd['course_id'] == b['course_id']), None)
    valid = None
    found = None
    for index, before in enumerate(samples):
        if cancel is None or before['owner'] != aid or (
                before['host'] is not None and before['host'] >= cancel['sent_monotonic_ns']):
            continue
        for event in _pending(before, b):
            activation = event['raw_activation_s']
            if activation <= before['clock'] or cancel['time_s'] > activation + BRIDGE_CLOCK_TOLERANCE:
                continue
            key = event['activation_f32_bits']

            def pending_same(sample, key=key):
                return any(item['activation_f32_bits'] == key for item in _pending(sample, b))

            if valid is None:
                valid = before, event
            removed_at = next((at for at in range(index + 1, len(samples))
                               if samples[at]['owner'] == aid and _has_edge_sample(samples[at], b)
                               and before['clock'] <= samples[at]['clock'] < activation
                               and (samples[at]['host'] is None
                                    or samples[at]['host'] >= cancel['sent_monotonic_ns'])
                               and not pending_same(samples[at])), None)
            if removed_at is None:
                continue
            valid = before, event
            # One sample strictly after activation distinguishes deletion from an unprocessed request.
            through_at = next((at for at in range(removed_at, len(samples))
                               if samples[at]['owner'] == aid and _has_edge_sample(samples[at], b)
                               and samples[at]['clock'] > activation and not pending_same(samples[at])), None)
            found = index, removed_at, through_at, pending_same, event
            if through_at is not None:
                break
        if found is not None and found[2] is not None:
            break
    before, event = valid if valid is not None else (None, None)
    if found is not None:
        before, event = samples[found[0]], found[4]
    removed = samples[found[1]] if found is not None else None
    through_activation = samples[found[2]] if found is not None and found[2] is not None else None
    continuous = False
    if through_activation is not None:
        start, removed_at, end, pending_same, _ = found
        window = samples[start:end + 1]
        # Every observed step from the pre-cancel read through activation must keep A as owner,
        # without unobserved gaps, and the removed B request must not reappear.
        continuous = (all(row['owner'] == aid for row in window)
                      and all(0 <= nxt['clock'] - cur['clock'] <= cur['step'] + BRIDGE_CLOCK_TOLERANCE
                              for cur, nxt in zip(window, window[1:]))
                      and not any(pending_same(row) for row in samples[removed_at:end + 1]))
    last_grants = _route_events(events, b, 'routeReserved')
    holder_releases = _route_events(events, a, 'routeReleased')
    no_grant = through_activation is not None and not any(
        before['clock'] - CALLBACK_CLOCK_TOLERANCE <= row['time_s'] <= through_activation['clock'] + CALLBACK_CLOCK_TOLERANCE
        for row in last_grants)
    no_release = through_activation is not None and not any(
        removed['clock'] - CALLBACK_CLOCK_TOLERANCE <= row['time_s'] <= through_activation['clock'] + CALLBACK_CLOCK_TOLERANCE
        for row in holder_releases)
    return _result({'exact_soap_cancel_sent_to_b': cancel is not None and len(cancels) == 1,
                    'same_route_b_reserve_try_pending_before_cancel': valid is not None,
                    'pending_request_removed_before_its_activation': removed is not None,
                    'a_owner_continuous_through_cancel_window': continuous,
                    'a_kept_authority_and_no_b_grant_through_activation': bool(no_grant and no_release)},
                   cancel_command=cancel, b_pending_event=event, pre_cancel_clock_s=before['clock'] if before else None,
                   removed_at_s=removed['clock'] if removed else None,
                   verified_through_s=through_activation['clock'] if through_activation else None,
                   receipt_scope='Cancellation of an original queued ReserveTry')


def _occupation(directory, receipt, a, b):
    if receipt.get('occupation_file') is None:
        return None
    path = _trial_file(directory, receipt['occupation_file'])
    raw = path.read_bytes()
    _require(len(raw) <= 2_000_000, 'Expected a bounded original occupation log')
    text = raw.decode('ascii')
    group = receipt['occupation_group']
    _require(text.startswith('// Produced by OpenTrack:') and '// Type    : OT_TimeXPlot' in text,
             'Occupation log must identify the original OpenTrack output')
    records = {a: {}, b: {}}
    for line in text.splitlines():
        if not line.strip() or line.startswith('//'):
            continue
        stamp, label, event, course = line.split('\t')
        _require(label == group and course in records and event in ('SR', 'SO', 'EO', 'ER')
                 and event not in records[course], 'Unexpected resource or repeated exact occupation event')
        records[course][event] = _clock(float(stamp))
    for times in records.values():
        _require(set(times) == {'SR', 'SO', 'EO', 'ER'} and times['SR'] <= times['SO'] < times['EO'] <= times['ER'],
                 'Require complete reservation, physical occupation, clearance, and release for both original trains')
    return {'path': path.relative_to(directory).as_posix(), 'sha256': _digest(raw), 'group': group, 'cycles': records}


def _run_through(directory, receipt, commands, events, samples, routes):
    a, b = routes['A'], routes['B']
    aid, bid = a['course_id'], b['course_id']
    releases = _route_events(events, a, 'routeReleased')
    grants_b = _route_events(events, b, 'routeReserved')
    grant = grants_b[0] if grants_b else None
    release = releases[0] if releases else None
    handover = None if grant is None else _taken_in_window(samples, bid, grant['time_s'])
    occupation = _occupation(directory, receipt, aid, bid)
    if occupation is not None:
        ac, bc = occupation['cycles'][aid], occupation['cycles'][bid]
        waiting = bc['SR'] >= ac['ER'] - MONITOR_CLOCK_TOLERANCE
        separate = release is not None and release['time_s'] >= ac['EO'] - CALLBACK_CLOCK_TOLERANCE
        a_held = any(s['owner'] == aid and ac['SR'] <= s['clock'] < ac['ER'] for s in samples)
        physical = a_held and ac['EO'] > ac['SO']
        time_match = grant is not None and abs(grant['time_s'] - bc['SR']) <= CALLBACK_CLOCK_TOLERANCE
        shared_release = ac['ER']
        gap = round(bc['SR'] - shared_release, 5)
    else:
        held = [sample for sample in samples if sample['owner'] == aid]
        occupied = next((sample for sample in held if sample['occ_state'] == NATIVE_OCCUPIED), None)
        clear = next((row for row in held if occupied is not None and row['clock'] > occupied['clock']
                      and row['occ_state'] == NATIVE_RESERVED), None)
        free = next((row for row in samples if clear is not None and row['clock'] > clear['clock']
                     and row['owner'] != aid), None)
        physical = occupied is not None and clear is not None
        separate = release is not None and physical and release['time_s'] + CALLBACK_CLOCK_TOLERANCE >= clear['clock']
        waiting = grant is not None and free is not None and free['clock'] <= grant['time_s'] + free['step']
        time_match = handover is not None
        shared_release = [clear['clock'], free['clock']] if free is not None else None
        gap = None
    return _result({'no_soap_cancel_in_the_run_through_trial': not any(cmd['action'] == 'cancel' for cmd in commands),
                    'a_physically_occupied_and_cleared_shared_safety_element': physical,
                    'original_exact_a_route_released_callback_after_movement': separate,
                    'b_granted_after_shared_element_release': waiting and time_match,
                    'bridge_b_owner_transition_matches_b_callback': handover is not None},
                   original_a_route_released=release, original_b_route_reserved=grant,
                   a_shared_element_release_s=shared_release, b_owner_transition_s=handover,
                   shared_release_to_b_grant_s=gap, original_occupation=occupation)


def verify_diamond_trial(binding, trial_directory, trial_receipt):
    """Validate one original trial and return outcomes independently by observed effect."""
    directory = Path(trial_directory).resolve(strict=True)
    receipt = trial_receipt if isinstance(trial_receipt, dict) else json.loads(_trial_file(directory, trial_receipt).read_bytes())
    case = receipt['case']
    _require(case in ('cancel', 'run_through'), 'Choose one OTD diamond trial case')
    identity = receipt['original_process']
    _require(type(identity['pid']) is int and identity['pid'] > 0 and type(identity['created_100ns']) is int
             and identity['created_100ns'] > 0 and receipt['stock_executable_sha256'] == EXPECTED_EXE_SHA256,
             'Require exact stock OpenTrack process identity')
    routes = binding['routes']
    _require(set(routes) == {'A', 'B'} and all(row['edge_ids'] and len(row['end_ids']) == len(row['edge_ids']) + 1
                                             for row in routes.values()), 'Select two exact candidate bridge Route chains')
    targets = {(spec['otd_route_id'], spec['course_id']) for spec in routes.values()}
    _require(len({row[0] for row in targets}) == len({row[1] for row in targets}) == 2,
             'Select two distinct OTD Routes and Courses')
    sheet, fingerprint = _candidate_worksheet(binding, receipt)
    if 'occupation_file' in receipt:
        _require(receipt['occupation_group'] == binding['occupation_group'],
                 'Occupation output must monitor the exact candidate safety group')
    inputs = _inputs(directory, receipt, binding, sheet, fingerprint)
    events, callbacks = _callbacks(directory, receipt)
    startup_exchanges, dispatch = _exchanges(directory, receipt, callbacks)
    startup = _startup(receipt, identity, callbacks, startup_exchanges)
    commands = _commands(directory, receipt['commands'], targets, callbacks, dispatch)
    samples, worksheet = _samples(directory, receipt, binding['shared_element'], routes, sheet, fingerprint)
    not_run = {'status': 'not_run', 'verified': False}
    return {'case': case, 'original_process': identity, 'stock_executable_sha256': EXPECTED_EXE_SHA256,
            'worksheet_sha256': fingerprint, 'loaded_worksheet': worksheet, 'shared_element': binding['shared_element'],
            'callback_capture': callbacks, 'callbacks_cross_checked_with_original_bridge_state': True,
            'sender_process_independently_verified': False,
            'otd_startup': startup, 'input_inventory': inputs,
            'soap_exchange_inventory': {'startup': len(startup_exchanges), 'dispatch': len(dispatch),
                                        'dispatch_empty_http_200': True},
            'reservation': _reservation(commands, events, samples, routes) if case == 'run_through' else not_run,
            'cancellation': _cancellation(commands, events, samples, routes) if case == 'cancel' else not_run,
            'run_through_release': _run_through(directory, receipt, commands, events, samples, routes)
            if case == 'run_through' else not_run}
