"""Regression coverage for direction-aware Netvisio station tracks and adjacency."""

from hashlib import sha256

import pytest

from opentrack_ai.current_archive import catalogs, route_factory, writer
from opentrack_ai.current_archive.multi_document import generate
from opentrack_ai.current_archive.zero_generation.native_signal_routes import string as archive_string
from opentrack_ai.current_archive.zero_operations.station_binding import bind_stations, dictionary
from opentrack_ai.errors import APIError
from opentrack_ai.runtime_netvisio_tools import (
    VerifyNativeNetvisio, _compare_stock_text, _saved_station_graph, _saved_station_vertices, _station_adjacency,
    verify_native_netvisio_export,
)

from test_itinerary_native_edit import schematic_document


@pytest.fixture
def branch_with_separate_line():
    line = generate.spec()
    line['vertices'] = [generate.vertex(name, index * 100) for index, name in enumerate('ATBCDE')]
    template = line['edges'][0]
    line['edges'] = [{**template, 'key': source + target, 'from': [source, 1], 'to': [target, 0]}
                     for source, target in ('AT', 'TB', 'TC', 'DE')]
    raw, end_ids = schematic_document(line, [])
    document, _, _ = bind_stations(raw, [
        {'sign': name, 'name': name, 'end_ids': end_ids[name], 'placement': generate.placement(index * 100, 45),
         'station_type_raw': 2, 'interlock_type_raw': 4, 'icon_show_type_raw': 1, 'timing_point': False}
        for index, name in enumerate('ABCDE')
    ])
    return document, end_ids


def test_branch_neighbours_follow_paired_ends_without_connecting_the_two_arms(branch_with_separate_line):
    document, _ = branch_with_separate_line
    signs, edges = _saved_station_vertices(document)

    assert signs == set('ABCDE')
    assert edges == {frozenset(pair) for pair in ('AB', 'AC', 'DE')}


def reconverging_line():
    line = generate.spec()
    vertices = {'A': (35, 75), 'Split': (75, 75), 'North': (140, 50), 'South': (140, 100),
                'Merge': (200, 75), 'B': (255, 75)}
    line['vertices'] = [{**generate.vertex(name, x), 'y': y} for name, (x, y) in vertices.items()]
    template = line['edges'][0]
    branches = (('A', 'Split'), ('Split', 'North'), ('Split', 'South'), ('North', 'Merge'),
                ('South', 'Merge'), ('Merge', 'B'))
    line['edges'] = [{**template, 'key': source + '-' + target, 'from': [source, 1], 'to': [target, 0]}
                     for source, target in branches]
    raw, end_ids = schematic_document(line, [])
    worksheet, stations, _ = bind_stations(raw, [
        {'sign': name, 'name': name, 'end_ids': end_ids[name], 'placement': generate.placement(vertices[name][0], 45),
         'station_type_raw': 2, 'interlock_type_raw': 4, 'icon_show_type_raw': 1, 'timing_point': False}
        for name in ('A', 'B')
    ])
    return worksheet, stations


def test_reconverging_approaches_share_one_neighbour_pair():
    worksheet, _ = reconverging_line()
    assert _saved_station_graph(worksheet) == ({'A': 1, 'B': 1}, {frozenset('AB')})


def isolated_station_line():
    line = generate.spec()
    vertices = {'A': (35, 40), 'A-end': (140, 40), 'B': (35, 95), 'B-end': (140, 95)}
    line['vertices'] = [{**generate.vertex(name, x), 'y': y} for name, (x, y) in vertices.items()]
    template = line['edges'][0]
    line['edges'] = [{**template, 'key': name + '-track', 'from': [name, 1], 'to': [name + '-end', 0]}
                     for name in ('A', 'B')]
    raw, end_ids = schematic_document(line, [])
    worksheet, stations, _ = bind_stations(raw, [
        {'sign': name, 'name': name, 'end_ids': end_ids[name], 'placement': generate.placement(35, y),
         'station_type_raw': 2, 'interlock_type_raw': 4, 'icon_show_type_raw': 1, 'timing_point': False}
        for name, y in (('A', 25), ('B', 80))
    ])
    return worksheet, stations


def test_isolated_stations_accept_a_bound_empty_edge_file(tmp_path):
    worksheet, stations = isolated_station_line()
    assert _saved_station_graph(worksheet) == ({'A': 1, 'B': 1}, set())
    files = {'source': worksheet, 'station': stations, 'node': b'A\tA\t0\t0\nB\tB\t0\t0\n',
             'edge': b'', 'nodeattr': b'A\tNumber of Tracks\t1\nB\tNumber of Tracks\t1\n', 'edgeattr': b''}
    paths = {key: tmp_path / f'result.{suffix}' for key, suffix in
             [('source', 'opentrack'), ('station', 'stations'), *[(key, key) for key in ('node', 'edge', 'nodeattr', 'edgeattr')]]}
    for key, path in paths.items():
        path.write_bytes(files[key])
    request = VerifyNativeNetvisio(source_path=str(paths['source']), station_path=str(paths['station']),
                                  target_path=str(paths['node']), coordinate_mode='grid',
                                  **{f'{key}_sha256': sha256(raw).hexdigest() for key, raw in files.items()})
    assert verify_native_netvisio_export(request)['station_neighbour_edges'] == 0
    connected, _ = reconverging_line()
    paths['source'].write_bytes(connected)
    with pytest.raises(APIError) as error:
        verify_native_netvisio_export(request.model_copy(update={'source_sha256': sha256(connected).hexdigest()}))
    assert 'neighbour pairs differ' in error.value.details


def test_reconvergence_check_still_rejects_a_cycle_on_the_same_approach():
    related = {index: index ^ 1 for index in range(6)}
    links = {0: [], 1: [2], 2: [], 3: [4], 4: [], 5: [2]}
    with pytest.raises(ValueError, match='revisits a directional End'):
        _station_adjacency(related, links, {0: 'A'})


def single_station_ring():
    line = generate.spec()
    corners = {'A': (60, 55), 'BendEast': (205, 55), 'BendSouthEast': (205, 170), 'BendSouthWest': (60, 170)}
    line['vertices'] = [{**generate.vertex(name, x), 'y': y} for name, (x, y) in corners.items()]
    edge = line['edges'][0]
    names = list(corners)
    line['edges'] = [{**edge, 'key': source + '-' + target, 'from': [source, 1], 'to': [target, 0]}
                     for source, target in zip(names, names[1:] + names[:1], strict=True)]
    raw, end_ids = schematic_document(line, [])
    worksheet, stations, _ = bind_stations(raw, [{
        'sign': 'A', 'name': 'Only Station', 'end_ids': end_ids['A'], 'placement': generate.placement(60, 25),
        'station_type_raw': 2, 'interlock_type_raw': 4, 'icon_show_type_raw': 1, 'timing_point': False,
    }])
    return worksheet, stations


def test_single_station_ring_has_no_self_neighbour():
    worksheet, _ = single_station_ring()
    assert _saved_station_graph(worksheet) == ({'A': 1}, set())


@pytest.mark.parametrize(('name', 'encoding'), [('Åstorp', 'cp1252'), ('Åstorp', 'utf-8'), ('Ã¥', 'cp1252')])
def test_native_text_encoding_is_confirmed_against_catalogued_names(name, encoding):
    tracks = {'A': 1}
    nodes = f'A\t{name}\t0\t0\n'.encode(encoding)
    attributes = b'A\tNumber of Tracks\t1\n'
    station = {'name': name, 'coord_x_m': 0, 'coord_y_m': 0}
    assert _compare_stock_text(nodes, b'', attributes, {'A': station}, tracks, set(), 'grid')['text_encoding'] == encoding
    with pytest.raises(ValueError, match='name or coordinates'):
        _compare_stock_text(nodes, b'', attributes, {'A': {**station, 'name': 'Different'}}, tracks, set(), 'grid')


def test_second_edge_without_first_does_not_create_an_unreviewed_station_approach(branch_with_separate_line):
    document, end_ids = branch_with_separate_line
    root, version = writer.load_next_compatible(document)
    _, models = route_factory.document(root)
    half = models[end_ids['A'][1]]
    edge = half.contents[9].value
    assert writer.kind(edge) == 'OTEdgeModel' and half.contents[10].value is None
    half.contents[9].value = None
    half.contents[10].value = edge

    with pytest.raises(ValueError, match='second Edge without its first Edge'):
        _saved_station_vertices(writer.dump_verified(root, version))


def test_paired_ends_require_the_same_station_model_even_with_matching_signs(branch_with_separate_line):
    document, end_ids = branch_with_separate_line
    root, version = writer.load_next_compatible(document)
    _, models = route_factory.document(root)
    first, second = (models[identity] for identity in end_ids['A'])
    first_station = first.contents[12].value
    different_station = models[end_ids['B'][0]].contents[12].value
    different_station.contents[7].value = first_station.contents[7].value
    second.contents[12].value = different_station

    with pytest.raises(ValueError, match='must share its saved StationModel'):
        _saved_station_vertices(writer.dump_verified(root, version))


def two_track_line(*, detached=False):
    line = generate.spec()
    vertices = ('A0', 'B0', 'A1', 'B1', 'A2') if detached else ('A0', 'B0', 'A1', 'B1')
    line['vertices'] = [{**generate.vertex(name, 100 + 100 * (name[0] == 'B')),
                         'y': 30 + 40 * int(name[1])} for name in vertices]
    template = line['edges'][0]
    line['edges'] = [{**template, 'key': source + target, 'from': [source, 1], 'to': [target, 0]}
                     for source, target in (('A0', 'B0'), ('A1', 'B1'))]
    raw, end_ids = schematic_document(line, [])
    worksheet, stations, _ = bind_stations(raw, [
        {'sign': sign, 'name': sign, 'end_ids': [end_ids[name][0] for name in vertices if name[0] == sign],
         'placement': generate.placement(index * 100, 45), 'station_type_raw': 2,
         'interlock_type_raw': 4, 'icon_show_type_raw': 1, 'timing_point': False}
        for index, sign in enumerate('AB')
    ])
    return worksheet, stations, end_ids


@pytest.mark.parametrize(('edge_records', 'node_attributes', 'error'), [
    (b'A\tB\n', b'A\tNumber of Tracks\t2\nB\tNumber of Tracks\t2\n', None),
    (b'A\tB\n', b'A\tNumber of Tracks\t3\nB\tNumber of Tracks\t2\n', 'Native track count'),
    (b'A\tB\nA\tB\n', b'A\tNumber of Tracks\t2\nB\tNumber of Tracks\t2\n', 'Unexpected Netvisio station neighbour'),
])
def test_native_bundle_counts_distinct_profiles_and_one_neighbour_pair(tmp_path, edge_records, node_attributes, error):
    worksheet, stations, _ = two_track_line()
    assert _saved_station_graph(worksheet) == ({'A': 2, 'B': 2}, {frozenset('AB')})
    contents = {'source': worksheet, 'station': stations, 'node': b'A\tA\t0\t0\nB\tB\t0\t0\n',
                'edge': edge_records, 'nodeattr': node_attributes, 'edgeattr': b''}
    paths = {key: tmp_path / f'input.{suffix}' for key, suffix in
             [('source', 'opentrack'), ('station', 'stations'), *[(key, key) for key in ('node', 'edge', 'nodeattr', 'edgeattr')]]}
    for key, path in paths.items():
        path.write_bytes(contents[key])
    request = VerifyNativeNetvisio(source_path=str(paths['source']), station_path=str(paths['station']),
                                  target_path=str(paths['node']), coordinate_mode='grid',
                                  **{f'{key}_sha256': sha256(raw).hexdigest() for key, raw in contents.items()})
    if error is None:
        result = verify_native_netvisio_export(request)
        assert result['track_counts'] == {'A': 2, 'B': 2}
        assert result['station_neighbour_edges'] == 1
    else:
        with pytest.raises(APIError) as rejected:
            verify_native_netvisio_export(request)
        assert rejected.value.code == 'NATIVE_NETVISIO_READBACK_REJECTED'
        assert error in rejected.value.details


def test_two_graphic_owners_cannot_claim_one_station_sign():
    worksheet, _, end_ids = two_track_line()
    root, version = writer.load_next_compatible(worksheet)
    _, models = route_factory.document(root)
    a = models[end_ids['A0'][0]].contents[12].value
    b = models[end_ids['B0'][0]].contents[12].value
    b.contents[7].value = a.contents[7].value

    with pytest.raises(ValueError, match='All track profiles of one station sign must share'):
        _saved_station_graph(writer.dump_verified(root, version))


def test_detached_station_pair_does_not_inflate_track_count():
    worksheet, _, _ = two_track_line(detached=True)
    with pytest.raises(ValueError, match='track profile has no physical Edge'):
        _saved_station_graph(worksheet)


def test_parallel_tracks_between_distinct_directional_ends_share_one_neighbour_pair():
    line = generate.spec()
    line['vertices'] = [generate.vertex('A', 100), generate.vertex('B', 200)]
    edge = line['edges'][0]
    line['edges'] = [{**edge, 'key': f'track-{side}', 'from': ['A', side], 'to': ['B', side]}
                     for side in range(2)]
    raw, end_ids = schematic_document(line, [])
    worksheet, _, _ = bind_stations(raw, [
        {'sign': sign, 'name': sign, 'end_ids': end_ids[sign], 'placement': generate.placement(index * 100, 45),
         'station_type_raw': 2, 'interlock_type_raw': 4, 'icon_show_type_raw': 1, 'timing_point': False}
        for index, sign in enumerate('AB')
    ])
    assert _saved_station_graph(worksheet) == ({'A': 1, 'B': 1}, {frozenset('AB')})


def test_duplicate_physical_edges_on_the_same_endpoint_pairs_remain_rejected():
    worksheet, _, _ = two_track_line()
    root, version = writer.load_next_compatible(worksheet)
    models, _ = route_factory.document(root)
    first, duplicate = (model for model in models if writer.kind(model) == 'OTEdgeModel')
    for slot in (7, 8):
        end = first.contents[slot].value
        duplicate.contents[slot].value = end
        end.contents[10].value = duplicate

    with pytest.raises(ValueError, match='duplicate physical Edge or self-loop'):
        _saved_station_graph(writer.dump_verified(root, version))


@pytest.fixture
def cross_worksheet_export(tmp_path):
    signed_stations = []
    worksheets = {}
    for sign in ('EA', 'RDG', 'WB'):
        line = generate.spec()
        line['vertices'] = [generate.vertex(key, x) for key, x in (('west', 100), ('station', 200), ('east', 300))]
        template = line['edges'][0]
        line['edges'] = [{**template, 'key': source + target, 'from': [source, 1], 'to': [target, 0]}
                         for source, target in (('west', 'station'), ('station', 'east'))]
        raw, end_ids = schematic_document(line, [])
        worksheet, station_catalog, _ = bind_stations(raw, [
            {'sign': sign, 'name': sign, 'end_ids': end_ids['station'], 'placement': generate.placement(200, 45),
             'station_type_raw': 2, 'interlock_type_raw': 4, 'icon_show_type_raw': 1, 'timing_point': False},
        ])
        root, version = writer.load_next_compatible(worksheet)
        _, by_id = route_factory.document(root)
        worksheets[sign] = (root, version, by_id, end_ids)
        signed_stations.extend(catalogs.station_items(writer.load_next_compatible(station_catalog)[0]).items())
    for source, target in (('EA', 'RDG'), ('RDG', 'WB')):
        east = worksheets[source][3]['east'][1]
        west = worksheets[target][3]['west'][0]
        for document, end_id, peer, peer_id in ((source, east, target, west), (target, west, source, east)):
            connector = worksheets[document][2][end_id]
            connector.clazz = writer.Class(b'OTConnModel', 1, connector.clazz)
            connector.contents.extend([writer.TypedValue(b'@', archive_string('')),
                                       writer.TypedValue(b'@', archive_string(peer)),
                                       writer.TypedValue(b'i', peer_id), writer.TypedValue(b'i', 0)])
    documents = []
    for handle, (sign, (root, version, _, _)) in enumerate(worksheets.items(), 1):
        path = tmp_path / f'{sign}.opentrack'
        content = writer.dump_verified(root, version)
        path.write_bytes(content)
        documents.append({'source_path': str(path), 'source_sha256': sha256(content).hexdigest(),
                          'doc_handle': handle})
    stations_path = tmp_path / 'chain.stations'
    stations_path.write_bytes(writer.dump_verified(dictionary(signed_stations)))
    target = tmp_path / 'network.node'
    output = {
        'node': b'EA\tEA\t0\t0\nRDG\tRDG\t0\t0\nWB\tWB\t0\t0\n',
        'edge': b'EA\tRDG\nRDG\tWB\n',
        'nodeattr': b'EA\tNumber of Tracks\t1\nRDG\tNumber of Tracks\t1\nWB\tNumber of Tracks\t1\n',
        'edgeattr': b'',
    }
    for suffix, payload in output.items():
        target.with_suffix('.' + suffix).write_bytes(payload)
    active = {key: documents[-1][key] for key in ('source_path', 'source_sha256')}
    return {**active, 'documents': documents, 'station_path': str(stations_path),
            'station_sha256': sha256(stations_path.read_bytes()).hexdigest(),
            'target_path': str(target), 'coordinate_mode': 'grid',
            **{f'{suffix}_sha256': sha256(payload).hexdigest() for suffix, payload in output.items()}}


def test_netvisio_binds_connector_mates_across_three_worksheets(cross_worksheet_export):
    result = verify_native_netvisio_export(VerifyNativeNetvisio(**cross_worksheet_export))
    assert result['worksheets'] == 3 and result['connector_pairs'] == 2
    assert result['track_counts'] == {'EA': 1, 'RDG': 1, 'WB': 1}
    assert result['station_neighbour_edges'] == 2


@pytest.mark.parametrize(('indices', 'error'), [
    (None, 'excludes Connector graphics'),
    ((0, 1), 'exact active worksheet'),
    ((0, 2), 'Unresolved or nonreciprocal Connector'),
    ((0, 1, 2, 0), 'worksheet handles must be unique'),
])
def test_netvisio_rejects_missing_or_duplicated_connector_worksheets(cross_worksheet_export, indices, error):
    documents = cross_worksheet_export['documents']
    request = {**cross_worksheet_export, 'documents': None if indices is None else [documents[i] for i in indices]}
    with pytest.raises(APIError) as rejected:
        verify_native_netvisio_export(VerifyNativeNetvisio(**request))
    assert rejected.value.code == 'NATIVE_NETVISIO_READBACK_REJECTED'
    assert error in rejected.value.details
