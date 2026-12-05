"""Verify ETC format-4 directional speeds in the receipt and saved worksheet."""

import pytest

from opentrack_ai.current_archive.course_factories import dictionary
from opentrack_ai.current_archive.infrastructure_etc_import import import_etc_format4, make_etc_native_import_plan
from opentrack_ai.current_archive.infrastructure_ivt_tools import ImportEtcFormat4, InfrastructureIVTTools
from opentrack_ai.current_archive.tools import sha
from opentrack_ai.current_archive.writer import kind, string
from opentrack_ai.current_archive.zero_generation import native_signal_routes as native

from test_gmodel_materialization import donors
from test_native_ivt import catalog


def etc_rows(rows):
    return ('\r\n'.join('\t'.join([
        kilometre, distance, '', '', '1', *speeds, '', '', name, '', 'Line', 'Track',
    ]) for kilometre, distance, name, speeds in rows) + '\r\n').encode('ascii')


def assert_directional_speeds(document, report, expected):
    _, _, _, models = native.document(document)
    assert report['worksheet_typedstream_readback_verified']
    assert report['stored_speed_category_count'] == 2
    assert [[tuple(pair) for pair in edge['directional_limits_kmh']] for edge in report['edges']] == expected
    for edge, limits in zip(report['edges'], expected, strict=True):
        model = models[edge['edge_id']]
        speeds = dictionary(model.contents[16].value)
        assert model.contents[11].value == 0
        assert set(speeds) == {'0', '1'}
        assert [tuple(speeds[str(key)].contents[slot].value for slot in (1, 2)) for key in range(2)] == limits


def test_etc_native_import_plan_sorts_preview_and_maps_skipped_original_lines():
    c, a, d = etc_rows([
        ('27,500', '0,8205', 'C name ', ('75', '68', '51', '46')),
        ('12.005', '0.0000', 'A', ('105', '92', '20', '25')),
        ('31.75', '1.2505', 'D', ('95', '87', '42', '39')),
    ]).splitlines()
    b = b'30.125\t0.2505'
    source = b'// title\n' + c + b'\r\n\n  ' + a + b'\r\n// annotation\n' + d + b'\n' + b

    assert make_etc_native_import_plan(source, [4, 2, 6]) == {
        'canonical_tsv': b'\r\n'.join((c, a, d, b + b'\t' * 13)) + b'\r\n',
        'expected_preview': [
            {'position': '12.005', 'distance': '0.0000', 'forward': 'A', 'reverse': ''},
            {'position': '30.125', 'distance': '0.2505', 'forward': '', 'reverse': ''},
            {'position': '27,500', 'distance': '0,8205', 'forward': 'C name ', 'reverse': ''},
            {'position': '31.75', 'distance': '1.2505', 'forward': 'D', 'reverse': ''},
        ],
        'preview_source_lines': [4, 7, 2, 6], 'selected_source_lines': [4, 2, 6],
        'selected_rows': [0, 2, 3], 'excluded_source_lines': [7],
    }
    for selected in ([2, 4], [4, 4], [4, 5]):
        with pytest.raises(ValueError, match='distinct existing source lines'):
            make_etc_native_import_plan(source, selected)


def test_etc_native_import_plan_rejects_ambiguous_distances_and_zero_selected_spans():
    with pytest.raises(ValueError, match='unique cumulative distances'):
        make_etc_native_import_plan(b'1\t1.0\n2\t1,0\n3\t2.0', [1, 3])
    with pytest.raises(ValueError, match='nonzero signed-int32 segment'):
        make_etc_native_import_plan(b'1\t0.0000\n2\t0.0001', [1, 2])


def test_etc_windows1252_names_preserve_source_bytes_and_saved_graphics():
    header, shapes = donors()
    formatted = [
        ('12', '0', '', '', '0', '95', '85', '50', '45', '', '', 'Köln-West', '', 'Rheinbrücke', 'Gleis Süd'),
        ('13', '0.5', '', '', '0', '95', '85', '50', '45', '', '', 'Überholung', '', '', ''),
    ]
    source = ('\r\n'.join('\t'.join(row) for row in formatted) + '\r\n').encode('cp1252')
    plan = make_etc_native_import_plan(source, [1, 2])
    assert plan['canonical_tsv'] == source
    assert [row['forward'] for row in plan['expected_preview']] == ['Köln-West', 'Überholung']
    document, report = import_etc_format4(source, header, shapes, None, [1, 2], 400)
    assert report['worksheet_typedstream_readback_verified']
    _, _, _, models = native.document(document)
    assert {string(model.contents[18].value) for model in models.values() if kind(model) == 'OTEndModel'} == {
        '', 'Köln-West', 'Überholung',
    }
    assert [(edge['line_name'], edge['track_name']) for edge in report['edges']] == [('Rheinbrücke', 'Gleis Süd')]
    with pytest.raises(ValueError):
        make_etc_native_import_plan(source.replace(b'\xf6', b'\x81', 1), [1, 2])


@pytest.mark.parametrize(('field', 'value', 'message'), [
    (0, '10000001', 'kilometre exceeds the native magnitude limit'),
    (1, '10000001', 'cumulative distance exceeds the native magnitude limit'),
    (2, '-1000.1', 'gradient exceeds the native magnitude limit'),
    (3, '0.00000000000000000000000', 'radius requires a native decimal of at most 24 bytes'),
    (4, '3', 'native tunnel code must be empty or 0–2'),
    (6, '98.5', 'requires an integer in 1–1000 km/h'),
])
def test_etc_native_import_plan_checks_bridge_bounds_on_unselected_rows(field, value, message):
    fields = ['10', '1', '', '', '', '100.0', '98,0', '101', '99']
    fields[field] = value
    unselected = '\t'.join(fields).encode('ascii')
    with pytest.raises(ValueError, match=message):
        make_etc_native_import_plan(unselected + b'\n1\t0\n2\t2', [2, 3])


def test_etc_applies_stock_directional_slots_to_sorted_segments():
    header, shapes = donors()
    # Match the directional values verified in stock #15, with the rows out of distance order.
    source = etc_rows([
        ('27.5', '0.8205', 'C', ('75', '68', '51', '46')),
        ('12.005', '0.0000', 'A', ('105', '92', '20', '25')),
        ('31.75', '1.2505', 'D', ('95', '87', '42', '39')),
        ('30.125', '0.2505', 'B', ('85', '77', '63', '58')),
    ])
    document, report = import_etc_format4(source, header, shapes, None, [2, 4, 1, 3], 500)
    assert [edge['length_m'] for edge in report['edges']] == [251, 570, 430]
    assert_directional_speeds(document, report, [[(105, 63), (92, 58)],
                                                 [(85, 51), (77, 46)],
                                                 [(75, 42), (68, 39)]])


def test_etc_wraps_at_original_frame_boundaries_and_turns_both_ends():
    header, shapes = donors()
    source = etc_rows([(str(index), str(index), f'WRAP-{index}', ('95', '85', '70', '65'))
                       for index in range(14)])
    document, report = import_etc_format4(source, header, shapes, None, list(range(1, 15)), 500)
    expected = [(30 * index, 110, False) for index in range(1, 10)] + [
        (270, 80, True), (30, 80, True), (30, 50, False), (60, 50, False), (90, 50, False),
    ]
    _, _, _, models = native.document(document)
    for row, (x, y, reversed_ends) in zip(report['vertices'], expected, strict=True):
        assert row['drawing_xy'] == (x, y) and row['drawing_reversed'] == reversed_ends
        pair = [models[row[key]] for key in ('primary_end_id', 'opposite_end_id')]
        assert [[end.contents[slot].value for slot in (2, 3)] for end in pair] == [[x, y], [x, y]]
        assert [[end.contents[slot].value for slot in (4, 5)] for end in pair] == (
            [[2, 0], [1, 0]] if reversed_ends else [[1, 0], [2, 0]]
        )


def test_etc_uses_selected_row_inheritance_and_terminal_defaults_through_publication(tmp_path):
    header, shapes = donors()
    source = etc_rows([
        ('10', '0', 'A', ('100', '', '30', '')),
        ('11', '1', 'B', ('98', '96', '99', '97')),
        ('12', '2', 'C', ('', '80', '', '55')),
        ('13', '3', 'D', ('', '', '42', '')),
    ])
    work = tmp_path / 'OTAI/workspaces/ETC'
    work.mkdir(parents=True)

    def binding(name, raw):
        path = work / name
        path.write_bytes(raw)
        return {'path': path.relative_to(tmp_path).as_posix(), 'sha256': sha(raw)}

    args = dict(source=binding('ETC.txt', source), header_document=binding('Header', header),
                shapes=binding('Shapes', shapes), selected_source_lines=[1, 3, 4],
                default_directional_limits_kmh=[[None, None], [92, 45]])
    tools = InfrastructureIVTTools(tmp_path)
    expected = [[(100, 30), (92, 55)], [(100, 42), (80, 45)]]
    preview = tools.import_etc_format4(ImportEtcFormat4(**args))
    assert preview['excluded_source_lines'] == [2]
    assert [edge['directional_limits_kmh'] for edge in preview['edges']] == expected
    assert not (work / 'Output').exists()

    if not tmp_path.as_posix().isascii():
        pytest.skip('Windows candidate publishing requires an ASCII --basetemp')
    output = (work / 'Output').relative_to(tmp_path).as_posix()
    saved = tools.import_etc_format4(ImportEtcFormat4(**args, preview_only=False, target_directory=output))
    assert saved['saved'] and saved['publication']['post_commit_verified']
    assert_directional_speeds((work / 'Output/ETCWorksheet.opentrack').read_bytes(), saved, expected)
    assert saved['members'] == preview['members'] and (work / 'ETC.txt').read_bytes() == source


def test_etc_requires_only_speeds_consumed_by_the_selected_segments():
    header, shapes = donors()
    source = etc_rows([
        ('10', '0', 'A', ('100', '90', '70', '')),
        ('11', '1', 'B', ('', '', '', '55')),
    ])
    with pytest.raises(ValueError, match='ETC line 2: missing down speed for class 1'):
        import_etc_format4(source, header, shapes, None, [1, 2], 500)
    document, report = import_etc_format4(source, header, shapes, None, [1, 2], 500,
                                         default_directional_limits_kmh=[[None, 65], [None, None]])
    assert_directional_speeds(document, report, [[(100, 65), (90, 55)]])


def test_etc_radius_reads_decimal_commas_at_the_native_numeric_prefix():
    header, shapes = donors()
    source = (b'10\t0\t1,5\t850,5\t0\t80\t80\t70\t70\t\t\tA\r\n'
              b'11\t1\t-2,25\t850.5\t0\t80\t80\t70\t70\t\t\tB\r\n'
              b'12\t2\t0.5\t-450,75\t0\t80\t80\t70\t70\t\t\tC\r\n'
              b'13\t3\t0\t0\t0\t80\t80\t70\t70\t\t\tD\r\n')
    document, report = import_etc_format4(source, header, shapes, None, [1, 2, 3, 4], 500)
    _, _, _, models = native.document(document)
    expected = [(850, 1.5), (850.5, -2.25), (-450, 0.5)]
    assert [(edge['radius_m'], edge['gradient_per_mille']) for edge in report['edges']] == expected
    assert [tuple(models[edge['edge_id']].contents[9].values[2:4]) for edge in report['edges']] == expected


def test_etc_keeps_both_station_ends_for_an_unmatched_sign():
    header, shapes = donors()
    station_bank = catalog(header, shapes)
    source = (b'10\t0\t\t\t0\t80\t80\t70\t70\t\t\tA\tMissing\r\n'
              b'11\t1\t\t\t0\t80\t80\t70\t70\t\t\tB\tWest\r\n'
              b'12\t2\t\t\t0\t80\t80\t70\t70\t\t\tC\t\r\n')
    document, report = import_etc_format4(source, header, shapes, station_bank, [1, 2, 3], 500)
    _, _, _, models = native.document(document)
    missing, bound, unmarked = [
        [vertex['primary_end_id'], vertex['opposite_end_id']] for vertex in report['vertices']
    ]
    assert report['unbound_station_markers'] == [{'source_line': 1, 'sign': 'Missing', 'end_ids': missing}]
    assert [row['sign'] for row in report['stations']] == ['West']
    assert all(models[end].contents[20].value == 2 and models[end].contents[12].value is None for end in missing)
    station = models[bound[0]].contents[12].value
    assert kind(station) == 'OTStationModel' and string(station.contents[7].value) == 'West'
    assert all(models[end].contents[20].value == 2 and models[end].contents[12].value is station for end in bound)
    assert all(models[end].contents[20].value == 1 and models[end].contents[12].value is None for end in unmarked)
    with pytest.raises(ValueError, match='Explicit original station catalog required'):
        import_etc_format4(source, header, shapes, None, [1, 2, 3], 500)


def test_etc_materializes_signal_sides_detectors_and_no_tunnel():
    header, shapes = donors()
    rows = [
        ['10', '0', '', '', '2', '80', '80', '70', '70', 'SG', 'Hs', 'A'],
        ['11', '1', '', '', '0', '80', '80', '70', '70', 'is', 'Hs', 'B'],
        ['12', '2', '', '', '', '80', '80', '70', '70', 'az', 'Hv', 'C'],
        ['13', '3', '', '', '', '80', '80', '70', '70', '', 'ba', 'D'],
        ['14', '4', '', '', '', '80', '80', '70', '70', 'SG', 'BA', 'E'],
    ]
    source = ('\r\n'.join('\t'.join(row) for row in rows) + '\r\n').encode('ascii')
    selected_lines = [1, 2, 3, 4, 5]
    document, report = import_etc_format4(source, header, shapes, None, selected_lines, 500)
    assert [edge['tunnel_type_raw'] for edge in report['edges']] == [3, 1, 1, 1]
    _, _, _, models = native.document(document)
    expected_detectors = ([0, 0], [1, 0], [0, 1], [0, 0], [0, 0])
    expected_types = (1, 1, 2, 44, 44)
    for row, vertex, signal, detectors, type_raw in zip(
        rows, report['vertices'], report['signals'], expected_detectors, expected_types, strict=True,
    ):
        signal_on_pair = row[9] == 'SG'
        named = models[vertex['primary_end_id']]
        paired = models[vertex['opposite_end_id']]
        signal_end, empty_end = (paired, named) if signal_on_pair else (named, paired)
        model = models[signal['signal_id']]
        assert signal_end.contents[11].value is model and model.contents[7].value is signal_end
        assert empty_end.contents[11].value is None
        assert named.contents[23].values == paired.contents[23].values == detectors
        assert model.contents[8].values == [type_raw, 4, 1]
        assert model.contents[9].values == [2, 500, 640, 0]
        assert model.contents[11].value == -1
        assert signal['source_tag'] == row[10]
        if type_raw == 44:
            assert signal['type'] == 'ba'

    unknown_signal = source.replace(b'\tBA\t', b'\tBA_extra\t')
    with pytest.raises(ValueError, match="ETC line 5: unsupported format-4 signal tag 'BA_extra'"):
        import_etc_format4(unknown_signal, header, shapes, None, selected_lines, 500)
