"""Offline regression for comparing the protected RWS worksheet graph."""

from opentrack_ai.current_archive import route_factory, writer
from opentrack_ai.current_archive.multi_document import generate
from opentrack_ai.current_archive.zero_generation import native_signal_routes as native
from opentrack_ai.runtime_rws_tools import (
    MergeNativeRwsRoute, _expected, _indication_codes, _ordered_native_aspects, _parse, _worksheet,
)

from test_itinerary_native_edit import schematic_document


def test_native_rws_orders_aspects_by_speed_then_code_without_changing_imported_token_order():
    metric, codes = _indication_codes('-01030001')
    assert codes == [1, 3, 0]
    assert _ordered_native_aspects(metric, codes) == [0, 3, 1]
    legacy, codes = _indication_codes('123560')
    assert codes == [1, 2, 3, 5, 6, 0]
    assert _ordered_native_aspects(legacy, codes) == [1, 5, 3, 6, 2, 0]


def test_native_rws_preserves_one_link_marker_indices_and_ignores_later_operating_sections():
    # Route 12 and its Link data from Table 10 of the 1994 RWS-1 manual (ETH IVT 103).
    source = (b'Demonstrationsbeispiel\n545 830 2 50 4\nLinkeingabe:\n29 100 0 0\n30 500 0 0\n32 200 0 2\n0\n'
              b'Fahrstrasseneingabe:\n12 3 1 200 100 31 0 0 0 -32 @ 29 @ 30\n0\nDestinationseingabe:\n1 12\n0\n')
    links, routes = _parse(source)
    route = routes[12]
    assert route['signed_link_ids'] == [-32, 29, 30]
    assert (route['slow_start_index'], route['slow_stop_index']) == (1, 1)
    before = {'signal_type': 1, 'end_ids': [4, 8, 32, 36], 'slow_zone_end_ids': [8, 36],
              'end_signal_id': None, 'edges': [{'arrival_at_end2': True, 'track_type': 1}] * 3}
    after = _expected(before, route, links)
    assert after['slow_zone_end_ids'] == [8, 36]
    assert [edge['length_m'] for edge in after['edges']] == [200, 100, 500]


def test_rws_protected_graph_accepts_native_archive_tokens_and_rejects_unscoped_edge_changes():
    raw, vertex_ids = schematic_document(generate.spec(), [('left', 0), ('right', 0)])
    end_ids = [vertex_ids[name][0] for name in ('left', 'right')]
    raw, movement = native.build_route(raw, name='RWS Route', end_ids=end_ids, description='',
                                      release_groups='global', reserve_previous=False)
    edge_id, = movement['edge_ids']
    args = MergeNativeRwsRoute(
        seed_archive='seed.opentrack', output_archive='saved.opentrack', seed_sha256='0' * 64,
        allow_native_launch=True, rws_source='source.rws', rws_sha256='0' * 64,
        rws_route_id=1, route_name=movement['name'], array_id=movement['array_id'],
        end_ids=end_ids, edge_ids=[edge_id], expected_rws_link_ids=[1],
    )
    links, routes = _parse(b'OpenTrack to RWS\n0800 1200 2 0\nLinkeingabe\n1 1000 0 0\n0\n'
                           b'Fahrstrasseneingabe\n1 -00 2 300 80 0 0 0 0 1\n0\n')
    baseline = _worksheet(raw, args, routes[1], links, review_shared=True)

    stock, version = writer.load_next_compatible(raw)
    stock_tokens = {}
    for obj in writer.objects(stock):
        for group in obj.contents:
            encoding = b''.join(group.encodings)
            group._token = stock_tokens.setdefault(encoding, writer.SharedString(encoding))
    rearchived = writer.dump_verified(stock, version)
    decoded, _ = writer.load_next_compatible(raw)
    stock_decoded, _ = writer.load_next_compatible(rearchived)
    assert writer.fingerprint(decoded.contents[2].value) != writer.fingerprint(stock_decoded.contents[2].value)
    assert _worksheet(rearchived, args, routes[1], links, review_shared=False) == baseline

    edge = route_factory.document(stock)[1][edge_id]
    edge.contents[9].values[2] = 100.0  # Radius is outside the RWS merge's permitted fields.
    changed = writer.dump_verified(stock, version)
    actual, protected = _worksheet(changed, args, routes[1], links, review_shared=False)
    assert actual == baseline[0]
    assert protected != baseline[1]
