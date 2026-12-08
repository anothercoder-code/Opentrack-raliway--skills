from hashlib import sha256
import json
from struct import pack, unpack
from xml.etree import ElementTree as ET

import pytest

from opentrack_ai import native_otd_diamond_evidence as evidence
from opentrack_ai.catalog import EXPECTED_EXE_SHA256
from opentrack_ai.native_otd import _SOAP, _request_xml


def test_callback_evidence_rechecks_the_exact_saved_body(tmp_path):
    directory = tmp_path / 'callbacks'
    directory.mkdir()
    body = directory / 'callback-000001.bin'
    payload = ('<e:Envelope xmlns:e="http://schemas.xmlsoap.org/soap/envelope/">'
               '<e:Body><routeReserved routeID="Diamond-10-R" trainID="DIA-A" time="100.0"/>'
               '</e:Body></e:Envelope>').encode('ascii')
    body.write_bytes(payload)
    event = {'event': 'routeReserved', 'time_s': 100.0, 'route_id': 'Diamond-10-R', 'course_id': 'DIA-A',
             'sequence': 1, 'received_utc': '2026-11-29T00:00:00+00:00', 'received_monotonic_ns': 2,
             'peer_host': '127.0.0.1', 'body_file': 'callbacks/callback-000001.bin',
             'body_sha256': sha256(payload).hexdigest()}
    (directory / 'receipt.json').write_text(json.dumps({'listen_host': '127.0.0.1', 'started_monotonic_ns': 1,
        'finished_monotonic_ns': 3, 'callbacks_received': 1, 'rejected_post_count': 0, 'overflow_post_count': 0,
        'events': [event]}), encoding='utf-8')
    events, _ = evidence._callbacks(tmp_path, {})
    assert events[0]['course_id'] == 'DIA-A'
    body.write_bytes(payload.replace(b'DIA-A', b'DIA-B'))
    with pytest.raises(ValueError, match='callback bytes changed'):
        evidence._callbacks(tmp_path, {})


ROUTES = {'A': {'course_id': 'DIA-A', 'otd_route_id': 'Diamond-10-A', 'route_name': 'A',
                'end_ids': [10, 11], 'edge_ids': [12]},
          'B': {'course_id': 'DIA-B', 'otd_route_id': 'Diamond-20-B', 'route_name': 'B',
                'end_ids': [20, 21], 'edge_ids': [22]}}


def _bits(value):
    return unpack('<I', pack('<f', value))[0]


def _reserve_try(line, activation):
    route = ROUTES[line]
    return {'kind': 'reserve_try', 'course_id': route['course_id'], 'route_name': line,
            'first_end_id': route['end_ids'][0], 'route_edge_index': 0, 'matches_requested_edge': True,
            'queue_index': 3, 'activation_s': activation, 'activation_f32_bits': _bits(activation)}


def _cancel_samples(*, owners=None, skip=()):
    """Dense paused reads: B pending before cancel, then removed and absent past activation."""
    clocks = [100.0, 100.0] + [round(100.0 + 0.2 * step, 1) for step in range(1, 7)]
    rows = []
    for index, clock in enumerate(clocks):
        if index in skip:
            continue
        owner = 'DIA-A' if owners is None else owners[index]
        events = [_reserve_try('B', 101.0)] if index == 0 else []
        rows.append({'clock': clock, 'host': 500 if index == 0 else 700 + index, 'step': .2,
                     'owner': owner, 'occ_state': 1 if owner else 0,
                     'queues': [{'edge_id': 22, 'events': events}]})
    return rows


CANCEL = {'action': 'cancel', 'course_id': 'DIA-B', 'route_id': 'Diamond-20-B', 'time_s': 100.0,
          'sent_monotonic_ns': 600, 'ack_monotonic_ns': 610}


def test_cancel_requires_disappearance_while_original_pending_activation_is_future():
    samples = _cancel_samples()
    result = evidence._cancellation([CANCEL], [], samples, ROUTES)
    assert result['verified'] and result['b_pending_event']['raw_activation_s'] == 101.0
    assert result['checks']['a_owner_continuous_through_cancel_window']
    too_late = evidence._cancellation([CANCEL], [], [samples[0], samples[-1]], ROUTES)
    assert not too_late['verified']
    assert not too_late['checks']['pending_request_removed_before_its_activation']


def test_cancel_rejects_owner_change_inside_the_window():
    owners = ['DIA-A', 'DIA-A', 'DIA-A', None, 'DIA-A', 'DIA-A', 'DIA-A', 'DIA-A']
    result = evidence._cancellation([CANCEL], [], _cancel_samples(owners=owners), ROUTES)
    assert result['checks']['pending_request_removed_before_its_activation']
    assert not result['checks']['a_owner_continuous_through_cancel_window']
    assert not result['verified']


def test_cancel_rejects_unobserved_steps_inside_the_window():
    result = evidence._cancellation([CANCEL], [], _cancel_samples(skip=(4, 5)), ROUTES)
    assert not result['checks']['a_owner_continuous_through_cancel_window']
    assert not result['verified']


def test_cancel_rejects_reappearing_request_after_removal():
    samples = _cancel_samples()
    samples[3]['queues'][0]['events'] = [_reserve_try('B', 101.0)]
    result = evidence._cancellation([CANCEL], [], samples, ROUTES)
    assert not result['checks']['a_owner_continuous_through_cancel_window']
    assert not result['verified']


def test_exclusion_requires_uncanceled_request_to_reach_original_retry():
    def pending(line, activation):
        return {'edge_id': ROUTES[line]['edge_ids'][0], 'events': [_reserve_try(line, activation)]}

    def sample(clock, host, owner, *queues):
        return {'clock': clock, 'host': host, 'step': .2, 'owner': owner,
                'occ_state': 1 if owner else 0, 'queues': queues}

    commands = [{'action': 'reserve', 'course_id': 'DIA-A', 'time_s': 100, 'sent_monotonic_ns': 2},
                {'action': 'reserve', 'course_id': 'DIA-B', 'time_s': 101, 'sent_monotonic_ns': 6}]
    callbacks = [{'event': 'routeReserved', 'route_id': ROUTES['A']['otd_route_id'],
                  'course_id': 'DIA-A', 'time_s': 100, 'received_monotonic_ns': 4}]
    before = [sample(99.8, 3, None, pending('A', 100.0)),
              sample(100.0, 5, 'DIA-A'),
              sample(100.2, 7, 'DIA-A', pending('B', 101.0))]
    after = sample(101.2, 9, 'DIA-A', pending('B', 101.4))

    assert evidence._reservation(commands, callbacks, [*before, after], ROUTES)['verified']
    assert not evidence._reservation(commands, callbacks, before, ROUTES)['verified']
    canceled = [*commands, {'action': 'cancel', 'course_id': 'DIA-B', 'sent_monotonic_ns': 8}]
    assert not evidence._reservation(canceled, callbacks, [*before, after], ROUTES)['verified']


# --- Full synthetic cancel trial through verify_diamond_trial -------------------------------

SHEET = 'OTDocuments/Diamond.opentrack'
SOURCES = {'diamond.run': b'Run#source#\n', 'OTData/infrastructure.dest': b'dest-source',
           'OTData/infrastructure.trains': b'trains', SHEET: b'worksheet-bytes'}
EFFECTIVE = {**SOURCES, 'diamond.run': b'Run#relocated#\n', 'OTData/infrastructure.dest': b'dest-relocated'}
SERVER_PORT, CALLBACK_PORT, PID = 49182, 49184, 4242


def _envelope(inner):
    return (f'<SOAP-ENV:Envelope xmlns:SOAP-ENV="{_SOAP}"><SOAP-ENV:Body>{inner}'
            '</SOAP-ENV:Body></SOAP-ENV:Envelope>').encode('ascii')


def _write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def _build_trial(directory):
    digest = lambda data: sha256(data).hexdigest()  # noqa: E731
    binding = {'routes': ROUTES, 'shared_element': 7, 'run_file': 'diamond.run', 'occupation_group': 'DIA',
               'source_sha256': {name: digest(raw) for name, raw in SOURCES.items()}}
    effective = {name: digest(raw) for name, raw in EFFECTIVE.items()}
    for name, raw in EFFECTIVE.items():
        _write(directory / 'runs/0/evidence/inputs' / name, raw)
        _write(directory / 'runs/0/project' / name, raw)
    unchanged = sorted(name for name in SOURCES if SOURCES[name] == EFFECTIVE[name])
    _write(directory / 'runs/0/evidence/relocation.json', json.dumps({
        'run_file': 'diamond.run', 'member_count': len(SOURCES), 'source_sha256': binding['source_sha256'],
        'effective_input_sha256': effective, 'unchanged_members': unchanged}).encode('utf-8'))

    (directory / 'soap-requests').mkdir()
    (directory / 'soap-responses').mkdir()
    exchanges, commands = [], []
    clock = [100]

    def exchange(element, response=b''):
        number = f'{len(exchanges) + 1:04d}'
        payload = _request_xml(element)
        _write(directory / 'soap-requests' / f'{number}.xml', payload)
        sent = clock[0]
        clock[0] += 10
        row = {'command': element.tag, 'attributes': dict(element.attrib), 'sent_monotonic_ns': sent,
               'ack_monotonic_ns': sent + 5, 'http_status': 200, 'response_body_bytes': len(response),
               'application_confirmed': False, 'body_file': f'soap-requests/{number}.xml',
               'body_sha256': digest(payload)}
        if response:
            _write(directory / 'soap-responses' / f'{number}.bin', response)
            row.update(response_file=f'soap-responses/{number}.bin', response_sha256=digest(response))
        exchanges.append(row)
        return row

    exchange(ET.Element('getOpenTrackVersionRequest'),
             _envelope('<getOpenTrackVersionResponse version="1.7.6"/>'))
    life = ET.Element('getLifeRequest')
    ET.SubElement(life, 'Watchdog', {'value': '48'})
    exchange(life, _envelope('<getLifeResponse><Watchdog value="49" module="OT"/></getLifeResponse>'))
    exchange(ET.Element('pauseSimulation', {'time': '100'}))
    for tag, time in (('setRouteReserve', '101'), ('cancelRoute', '100')):
        row = exchange(ET.Element(tag, {'trainID': 'DIA-B', 'routeID': 'Diamond-20-B', 'time': time}))
        commands.append({**row, 'action': 'reserve' if tag == 'setRouteReserve' else 'cancel',
                         'route_id': 'Diamond-20-B', 'course_id': 'DIA-B', 'time_s': float(time)})
    exchange(ET.Element('endSimulation', {'time': '0'}))
    # Pre-cancel read happens before the cancel POST (sent 140), the others after its acknowledgement.
    hosts = [135] + [150 + step for step in range(7)]

    samples = []
    for index, row in enumerate(_cancel_samples()):
        queue = {**row['queues'][0], 'clock_f32_bits': _bits(row['clock']),
                 'document_path': f'runs/0/project/{SHEET}', 'element_id': 7}
        samples.append({'state': 2, 'step_s': .2, 'time_s': row['clock'], 'observed_monotonic_ns': hosts[index],
                        'elements': [{'element_id': 7, 'owner_course': row['owner'], 'occ_state': row['occ_state']}],
                        'courses': [{'course_id': 'DIA-A'}, {'course_id': 'DIA-B'}], 'queues_by_edge': [queue]})
    _write(directory / 'callbacks/receipt.json', json.dumps({
        'listen_host': '127.0.0.1', 'listen_port': CALLBACK_PORT, 'started_monotonic_ns': 1,
        'finished_monotonic_ns': 10_000, 'events': [], 'callbacks_received': 0,
        'rejected_post_count': 0, 'overflow_post_count': 0}).encode('utf-8'))
    receipt = {
        'case': 'cancel', 'original_process': {'pid': PID, 'created_100ns': 1},
        'stock_executable_sha256': EXPECTED_EXE_SHA256, 'worksheet_sha256': binding['source_sha256'][SHEET],
        'commands': commands, 'samples': samples, 'soap_exchanges': exchanges,
        'callback_receipt': 'callbacks/receipt.json', 'effective_input_sha256': effective,
        'frozen_evidence_directory': 'runs/0/evidence',
        'otd_startup': {
            'listener': {'host': '127.0.0.1', 'port': SERVER_PORT, 'pid': PID},
            'callback_target': {'host': '127.0.0.1', 'port': CALLBACK_PORT},
            'argument_domain': {'OT_PSMServerPort': str(SERVER_PORT), 'OT_OTDPort': str(CALLBACK_PORT),
                                'OT_OTDHostName': '127.0.0.1', 'OT_OTDUseOTD': 'YES',
                                'OT_OTDSoapCommunicationMode': '1'},
            'original_soap_version': '1.7.6', 'watchdog_request': 48, 'watchdog_response': 49,
        },
    }
    return binding, receipt


@pytest.fixture
def trial(tmp_path):
    directory = (tmp_path / 'trial').resolve()
    directory.mkdir()
    binding, receipt = _build_trial(directory)
    return directory, binding, receipt


def test_synthetic_cancel_trial_verifies_startup_inventory_and_window(trial):
    directory, binding, receipt = trial
    result = evidence.verify_diamond_trial(binding, directory, receipt)
    assert result['cancellation']['verified'], result['cancellation']['checks']
    assert result['otd_startup']['verified'] and result['otd_startup']['original_soap_version'] == '1.7.6'
    assert result['otd_startup']['watchdog'] == [48, 49]
    assert result['input_inventory']['members'] == 4
    assert result['input_inventory']['relocated_members'] == ['OTData/infrastructure.dest', 'diamond.run']
    assert result['soap_exchange_inventory'] == {'startup': 2, 'dispatch': 4, 'dispatch_empty_http_200': True}


def test_control_reply_with_a_body_is_rejected(trial):
    directory, binding, receipt = trial
    row = receipt['soap_exchanges'][3]
    reply = b'<unexpected/>'
    _write(directory / 'soap-responses/0004.bin', reply)
    row.update(response_body_bytes=len(reply), response_file='soap-responses/0004.bin',
               response_sha256=sha256(reply).hexdigest())
    with pytest.raises(ValueError, match='empty body'):
        evidence.verify_diamond_trial(binding, directory, receipt)


def test_unrecorded_soap_request_file_is_rejected(trial):
    directory, binding, receipt = trial
    _write(directory / 'soap-requests/0099.xml', b'<x/>')
    with pytest.raises(ValueError, match='unrecorded'):
        evidence.verify_diamond_trial(binding, directory, receipt)


def test_omitted_route_command_is_rejected(trial):
    directory, binding, receipt = trial
    receipt['commands'] = receipt['commands'][1:]
    with pytest.raises(ValueError, match='exactly the recorded candidate Route exchanges'):
        evidence.verify_diamond_trial(binding, directory, receipt)


@pytest.mark.parametrize('mutate, message', [
    (lambda info: info['listener'].update(pid=PID + 1), 'owned original process'),
    (lambda info: info.update(original_soap_version='1.7.7'), 'version differs'),
    (lambda info: info.update(watchdog_response=50), 'watchdog echo'),
    (lambda info: info['argument_domain'].update(OT_OTDPort='9004'), 'argument domain'),
    (lambda info: info['callback_target'].update(port=9004), 'sealed loopback recorder'),
])
def test_startup_receipt_must_match_the_sealed_handshake(trial, mutate, message):
    directory, binding, receipt = trial
    mutate(receipt['otd_startup'])
    with pytest.raises(ValueError, match=message):
        evidence.verify_diamond_trial(binding, directory, receipt)


def test_missing_startup_handshake_exchanges_are_rejected(trial):
    directory, binding, receipt = trial
    for name in ('0001.xml', '0002.xml'):
        (directory / 'soap-requests' / name).unlink()
    for name in ('0001.bin', '0002.bin'):
        (directory / 'soap-responses' / name).unlink()
    receipt['soap_exchanges'] = receipt['soap_exchanges'][2:]
    with pytest.raises(ValueError, match='numbered in exchange order'):
        evidence.verify_diamond_trial(binding, directory, receipt)


def test_frozen_input_inventory_must_be_complete_and_unchanged(trial):
    directory, binding, receipt = trial
    extra = directory / 'runs/0/evidence/inputs/OTData/extra.bin'
    _write(extra, b'x')
    with pytest.raises(ValueError, match='incomplete or contain extra'):
        evidence.verify_diamond_trial(binding, directory, receipt)
    extra.unlink()
    _write(directory / 'runs/0/evidence/inputs/OTData/infrastructure.trains', b'changed')
    with pytest.raises(ValueError, match='Frozen trial input changed'):
        evidence.verify_diamond_trial(binding, directory, receipt)


def test_relocation_must_bind_the_candidate_source(trial):
    directory, binding, receipt = trial
    binding['source_sha256'] = {**binding['source_sha256'], 'OTData/infrastructure.trains': 'f' * 64}
    with pytest.raises(ValueError, match='Relocation receipt'):
        evidence.verify_diamond_trial(binding, directory, receipt)


def test_runner_journal_seals_replies_in_the_layout_the_verifier_reads(tmp_path):
    from opentrack_ai.native_otd_diamond import Evidence

    journal = Evidence(tmp_path, ROUTES)
    reply = _envelope('<getOpenTrackVersionResponse version="1.7.6"/>')
    request = _request_xml(ET.Element('getOpenTrackVersionRequest'))
    meta = {'command': 'getOpenTrackVersionRequest', 'attributes': {}, 'sent_monotonic_ns': 1,
            'ack_monotonic_ns': 2, 'http_status': 200, 'response_body_bytes': len(reply),
            'application_confirmed': False}
    journal.record_exchange(request, meta, reply)
    cancel = ET.Element('cancelRoute', {'trainID': 'DIA-B', 'routeID': 'Diamond-20-B', 'time': '100'})
    journal.record_exchange(_request_xml(cancel), {**meta, 'command': 'cancelRoute',
                                                   'attributes': dict(cancel.attrib), 'response_body_bytes': 0}, b'')
    first, second = journal.exchanges
    assert first['response_file'] == 'soap-responses/0001.bin'
    assert (tmp_path / first['response_file']).read_bytes() == reply
    assert first['response_sha256'] == sha256(reply).hexdigest()
    assert 'response_file' not in second and second['body_file'] == 'soap-requests/0002.xml'
    assert journal.commands[0]['action'] == 'cancel' and journal.commands[0]['body_file'] == second['body_file']
