from hashlib import sha256
import json
from struct import pack, unpack

import pytest

from opentrack_ai import native_otd_diamond_evidence as evidence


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


def test_cancel_requires_disappearance_while_original_pending_activation_is_future():
    routes = {'A': {'course_id': 'DIA-A', 'otd_route_id': 'Diamond-10-A', 'route_name': 'A',
                    'end_ids': [10, 11], 'edge_ids': [12]},
              'B': {'course_id': 'DIA-B', 'otd_route_id': 'Diamond-20-B', 'route_name': 'B',
                    'end_ids': [20, 21], 'edge_ids': [22]}}
    activation = 101.0
    pending = {'kind': 'reserve_try', 'course_id': 'DIA-B', 'route_name': 'B', 'first_end_id': 20,
               'route_edge_index': 0, 'matches_requested_edge': True, 'queue_index': 3,
               'activation_s': activation, 'activation_f32_bits': unpack('<I', pack('<f', activation))[0]}
    command = {'action': 'cancel', 'course_id': 'DIA-B', 'route_id': 'Diamond-20-B', 'time_s': 100.0,
               'sent_monotonic_ns': 15, 'ack_monotonic_ns': 17}

    def snapshot(clock, host, *events):
        return {'clock': clock, 'host': host, 'step': .2, 'owner': 'DIA-A', 'occ_state': 1,
                'queues': [{'edge_id': 22, 'events': list(events)}]}

    before = snapshot(100.0, 12, pending)
    after = snapshot(100.2, 19)
    expired = snapshot(101.2, 21)
    result = evidence._cancellation([command], [], [before, after, expired], routes)
    assert result['verified'] and result['b_pending_event']['raw_activation_s'] == activation
    too_late = evidence._cancellation([command], [], [before, expired], routes)
    assert not too_late['verified']
    assert not too_late['checks']['pending_request_removed_before_its_activation']


def test_exclusion_requires_uncanceled_request_to_reach_original_retry():
    routes = {
        'A': {'course_id': 'DIA-A', 'otd_route_id': 'Diamond-10-A', 'route_name': 'A',
              'end_ids': [10, 11], 'edge_ids': [12]},
        'B': {'course_id': 'DIA-B', 'otd_route_id': 'Diamond-20-B', 'route_name': 'B',
              'end_ids': [20, 21], 'edge_ids': [22]},
    }

    def pending(line, activation):
        route = routes[line]
        return {
            'edge_id': route['edge_ids'][0],
            'events': [{'kind': 'reserve_try', 'course_id': route['course_id'], 'route_name': line,
                        'first_end_id': route['end_ids'][0], 'route_edge_index': 0,
                        'matches_requested_edge': True, 'queue_index': 3, 'activation_s': activation,
                        'activation_f32_bits': unpack('<I', pack('<f', activation))[0]}],
        }

    def sample(clock, host, owner, *queues):
        return {'clock': clock, 'host': host, 'step': .2, 'owner': owner,
                'occ_state': 1 if owner else 0, 'queues': queues}

    commands = [{'action': 'reserve', 'course_id': 'DIA-A', 'time_s': 100, 'sent_monotonic_ns': 2},
                {'action': 'reserve', 'course_id': 'DIA-B', 'time_s': 101, 'sent_monotonic_ns': 6}]
    callbacks = [{'event': 'routeReserved', 'route_id': routes['A']['otd_route_id'],
                  'course_id': 'DIA-A', 'time_s': 100, 'received_monotonic_ns': 4}]
    before = [sample(99.8, 3, None, pending('A', 100.0)),
              sample(100.0, 5, 'DIA-A'),
              sample(100.2, 7, 'DIA-A', pending('B', 101.0))]
    after = sample(101.2, 9, 'DIA-A', pending('B', 101.4))

    assert evidence._reservation(commands, callbacks, [*before, after], routes)['verified']
    assert not evidence._reservation(commands, callbacks, before, routes)['verified']
    canceled = [*commands, {'action': 'cancel', 'course_id': 'DIA-B', 'sent_monotonic_ns': 8}]
    assert not evidence._reservation(canceled, callbacks, [*before, after], routes)['verified']
