from hashlib import sha256
import struct

import pytest

from opentrack_ai import runtime_mvp_tools
from opentrack_ai.current_archive.multi_document import generate
from opentrack_ai.current_archive.native_mvp_format2 import parse_mvp_format2, select_mvp_format2_rows

from test_itinerary_native_edit import schematic_document


ORIGINAL_FOUR_ROWS = (
    b'// Authored MVP format 2 acceptance fixture\r\n'
    b'100.25\tMVP review begin\tunused-1\t65\t0.75\r\n'
    b'300.75\t\tunused-2\t75\t-1.25\r\n'
    b'421.125\tMVP review boundary\tunused-3\t55\t1.5\r\n'
    b'700\t\tunused-4\t75\t0.0\r\n'
)


def test_original_mvp_fixture_preserves_positions_selection_and_metre_rounding():
    preview = parse_mvp_format2(ORIGINAL_FOUR_ROWS)
    assert preview.omitted_source_lines == ()
    assert [row.line for row in preview.source_rows] == [2, 3, 4, 5]
    assert [row.is_station for row in preview.source_rows] == [True, False, True, False]
    assert [row.ignored_text for row in preview.source_rows] == [
        'unused-1', 'unused-2', 'unused-3', 'unused-4',
    ]
    assert preview.canonical_tsv == ORIGINAL_FOUR_ROWS.split(b'\r\n', 1)[1]
    all_rows = select_mvp_format2_rows(preview)
    assert all_rows.edge_lengths_m == (201, 120, 279)
    skipped = select_mvp_format2_rows(preview, [5, 2, 4])
    assert [row.line for row in skipped.rows] == [2, 4, 5]
    assert skipped.edge_lengths_m == (321, 279)
    assert [row.speed_kmh for row in skipped.rows[:-1]] == [65, 55]
    assert [row.gradient_per_mille for row in skipped.rows[:-1]] == [0.75, 1.5]


def test_preview_preserves_station_and_terminal_and_fills_before_selecting():
    preview = parse_mvp_format2(
        b'100.25\tAW\tSIG-AH\t65\t0.75\n'
        b'300.75\t\t\t75\t-1.25\n'
        b'// original line numbers include comments and empty lines\n'
        b'\n'
        b'421.125\tMVP review boundary\t\t75\t-1.25\n'
        b'500\t\t\t75\t-1.25\n'
        b'700\t\t\t75\t-1.25'
    )
    assert [row.line for row in preview.source_rows] == [1, 2, 5, 6, 7]
    assert preview.omitted_source_lines == (6,)
    assert [(row.source.line, row.preview_speed_kmh, row.preview_gradient_per_mille)
            for row in preview.preview_rows] == [
                (1, 65, 0.75), (2, 75, -1.25), (5, None, None), (7, None, None),
            ]
    selection = select_mvp_format2_rows(preview, [1, 5, 7])
    assert selection.edge_lengths_m == (321, 279)
    assert [(row.speed_kmh, row.gradient_per_mille) for row in selection.rows] == [
        (65, 0.75), (75, -1.25), (75, -1.25),
    ]
    with pytest.raises(ValueError, match='retained'):
        select_mvp_format2_rows(preview, [1, 6, 7])
    with pytest.raises(ValueError, match='only once'):
        select_mvp_format2_rows(preview, [1, 1, 7])
    with pytest.raises(ValueError, match='integer source line'):
        select_mvp_format2_rows(preview, [True, 7])


def test_stock_preview_suppresses_fields_independently():
    preview = parse_mvp_format2(
        b'0\t\t\t60\t0.0\n10\t\t\t65\t-0.0\n20\t\t\t65\t-1\n30\t\t\t65\t-1\n'
    )
    assert [(row.preview_speed_kmh, row.preview_gradient_per_mille) for row in preview.preview_rows] == [
        (60, 0.0), (65, None), (None, -1.0), (None, None),
    ]
    selected = select_mvp_format2_rows(preview)
    assert struct.pack('<f', selected.rows[1].gradient_per_mille) == b'\x00' * 4


def test_sparse_equal_position_merges_native_fields_and_keeps_selection_aliases(tmp_path, monkeypatch):
    raw = (b'0\tAW\t\t80\t1.25\r\n100\t\t\t095\t\r\n'
           b'100.0\tUnknownMVP\tignored\t\t-2.50\r\n300\t\t\t120\t3.75\r\n500\t\t\t120\t3.75')
    preview = parse_mvp_format2(raw)
    assert preview.canonical_tsv == raw + b'\r\n'
    assert [row.source.aliases for row in preview.preview_rows] == [(1,), (2, 3), (4,), (5,)]
    merged = preview.preview_rows[1]
    assert (merged.source.position_text, merged.speed_text, merged.gradient_text) == ('100', '095', '-2.50')
    assert merged.source.station_text == 'UnknownMVP' and not preview.omitted_source_lines
    all_rows = select_mvp_format2_rows(preview, [5, 3, 1, 4])
    assert [row.line for row in all_rows.rows] == [1, 3, 4, 5]
    assert all_rows.preview_indices == (0, 1, 2, 3)
    assert all_rows.edge_lengths_m == (100, 200, 200)
    assert [(row.speed_kmh, row.gradient_per_mille) for row in all_rows.rows[:-1]] == [
        (80, 1.25), (95, -2.5), (120, 3.75),
    ]
    with pytest.raises(ValueError, match='source lines 2 and 3 select the same preview row'):
        select_mvp_format2_rows(preview, [1, 2, 3, 5])

    seed, _ = schematic_document(generate.spec(), [])
    worksheet = tmp_path / 'Line.opentrack'
    worksheet.write_bytes(seed)
    table = tmp_path / 'MVP.txt'
    table.write_bytes(raw)
    # pytest's Windows Temp can live below a Unicode user directory.
    monkeypatch.setattr(runtime_mvp_tools, '_archive_path', lambda _value: worksheet)
    monkeypatch.setattr(runtime_mvp_tools, '_table_path', lambda _value: table)
    args = runtime_mvp_tools.NativeMvpImport(seed_archive=str(worksheet), seed_sha256=sha256(seed).hexdigest(),
                                           table_path=str(table), table_sha256=sha256(raw).hexdigest(),
                                           selected_source_lines=[3, 5])
    _, _, _, canonical, plan = runtime_mvp_tools._review(args)
    assert canonical == raw + b'\r\n'
    assert plan['expected_preview'][1] == {'position': '100', 'station': True, 'speed_kmh': '095', 'gradient': '-2.50'}
    assert plan['expected_preview'][-1] == {'position': '500', 'station': False, 'speed_kmh': '', 'gradient': ''}
    assert plan['selected_rows'] == [1, 3] and plan['selected_source_lines'] == [3, 5]
    assert plan['merged_source_lines'] == [[2, 3]]
    assert plan['expected_station_end_types'] == [2, 1]
    assert plan['expected_edges'] == [{'length_m': 400, 'speed_kmh': 95, 'gradient_per_mille': -2.5}]


def test_sparse_initial_values_can_remain_unspecified_until_their_source_updates():
    preview = parse_mvp_format2(b'0\t\t\t\t\n1\tStation\t\t\t\n10\t\t\t\t0.0\n'
                                b'20\t\t\t65\t\n30\t\t\t\t-2.5\n40\t\t\t\t\n')
    assert preview.omitted_source_lines == (1, 3)
    selected = select_mvp_format2_rows(preview)
    assert selected.edge_lengths_m == (19, 10, 10)
    assert [(row.speed_kmh, row.gradient_per_mille) for row in selected.rows] == [
        (None, None), (65, None), (65, -2.5), (65, -2.5),
    ]


def test_native_geometry_requires_zero_gradient_without_a_reviewed_override():
    before = {kind: {} for kind in ('ends', 'edges', 'elements')}
    after = {
        'ends': {0: {'related_id': 1, 'station_end_type': 2, 'element_id': 5},
                 1: {'related_id': 0, 'station_end_type': 2, 'element_id': 6},
                 2: {'related_id': 3, 'station_end_type': 1, 'element_id': 6},
                 3: {'related_id': 2, 'station_end_type': 1, 'element_id': 7}},
        'edges': {4: {'id': 4, 'end1_id': 1, 'end2_id': 2, 'length': 19, 'radius_f32_bits': 0,
                      'gradient_f32_bits': 0, 'speed_key_count': 1, 'speed12_0': 200, 'speed21_0': 200}},
        'elements': {key: {'id': key, 'end_ids': members} for key, members in ((5, [0]), (6, [1, 2]), (7, [3]))},
    }
    edge = {'length_m': 19, 'speed_kmh': None, 'gradient_per_mille': None}
    plan = {'selected_rows': [0, 1], 'expected_station_end_types': [2, 1], 'expected_edges': [edge]}
    assert runtime_mvp_tools._append_delta(before, after, plan)['native_edges'] == list(after['edges'].values())
    after['edges'][4]['gradient_f32_bits'] = 1065353216
    with pytest.raises(ValueError, match='MVP Edge 4 differs'):
        runtime_mvp_tools._append_delta(before, after, plan)
    after['edges'][4]['gradient_f32_bits'] = 0
    edge['speed_kmh'] = 95
    with pytest.raises(ValueError, match='MVP Edge 4 differs'):
        runtime_mvp_tools._append_delta(before, after, plan)


def test_descending_signed_positions_keep_source_order_and_binary32_length_rounding():
    preview = parse_mvp_format2(b'100.5\t\t\t60\t0\n-99.999999999\t\t\t65\t1\n-200\t\t\t65\t1\n')
    selection = select_mvp_format2_rows(preview)
    assert [row.position_m for row in selection.rows] == [100.5, -99.999999999, -200]
    assert selection.edge_lengths_m == (201, 100)


def test_comma_and_period_positions_merge_without_rewriting_reviewed_text():
    raw = (b'950,25\tORIGIN\t\t80\t1.25\n700,75\t\t\t95\t\n700.750\tMIDDLE\t\t\t-2.25\n'
           b'100,5\t\t\t120\t3.75\n-99,0\tEND\t\t\t\n')
    preview = parse_mvp_format2(raw)
    rows = preview.preview_rows
    assert [row.source.position_text for row in rows] == ['950,25', '700,75', '100,5', '-99,0']
    assert rows[1].source.aliases == (2, 3) and rows[1].source.is_station
    selection = select_mvp_format2_rows(preview, [1, 3, 4, 5])
    assert selection.edge_lengths_m == (250, 600, 200)


@pytest.mark.parametrize(('row', 'message'), [
    (b'100\t\t60\t1', 'exactly five'),
    (b'100\t\t\t60\t1\textra', 'exactly five'),
    (b'100\t\t\t0\t1', 'speed requires'),
    (b'100\t\t\t1001\t1', 'speed requires'),
    (b'100\t\t\t0.999999999\t1', 'speed requires'),
    (b'100\t\t\t1000.000000001\t1', 'speed requires'),
    (b'100\t\t\t0,999999999\t1', 'speed requires'),
    (b'100\t\t\t1000,000000001\t1', 'speed requires'),
    (b'100\t\t\t60,5.0\t1', 'speed requires'),
    (b'100\t\t\t60,5,0\t1', 'speed requires'),
    (b'100\t\t\t60,\t1', 'speed requires'),
    (b'100\t\t\t60,1234567890\t1', 'speed requires'),
    (b'100\t\t\t60.5.0\t1', 'speed requires'),
    (b'100\t\t\t60.1234567890\t1', 'speed requires'),
    (b'100\t\t\t60\t1000.00001', 'gradient requires'),
    (b'100\t\t\t60\t1,5.0', 'gradient requires'),
    (b'100\t\t\t60\tNaN', 'gradient requires'),
    (b'10000001\t\t\t60\t1', 'position requires'),
    (b'100.2,5\t\t\t60\t1', 'position requires'),
    (b'Inf\t\t\t60\t1', 'position requires'),
    (b'100\t   \t\t60\t1', 'station marker'),
    (b'100\t' + b'A' * 65 + b'\t\t60\t1', 'station marker'),
    (b'100\t\t' + b'Z' * 65 + b'\t60\t1', 'ignored field'),
    (b'100\t\x00\t\t60\t1', 'printable ASCII'),
    (b'100\t\xe9\t\t60\t1', 'ASCII tab-separated'),
])
def test_mvp_requires_bounded_explicit_numeric_ascii_rows(row, message):
    with pytest.raises(ValueError, match=message):
        parse_mvp_format2(row + b'\n300\t\t\t60\t1\n')


@pytest.mark.parametrize('positions', [(100, 100, 300), (100, 300, 200)])
def test_mvp_rejects_unpaired_duplicate_and_reversed_neighbours(positions):
    raw = ''.join(f'{position}\t\t\t60\t1\n' for position in positions).encode('ascii')
    with pytest.raises(ValueError, match='strictly monotonic'):
        parse_mvp_format2(raw)


def test_mvp_applies_native_metre_rounding_after_source_row_selection():
    raw = (b'0\tAW\t\t80\t1.25\n0,25\t\t\t88\t-3.5\n'
           b'0.75\t\t\t95\t-2.25\n200\tAE\t\t\t\n')
    preview = parse_mvp_format2(raw)
    assert [row.source.position_text for row in preview.preview_rows] == ['0', '0,25', '0.75', '200']
    with pytest.raises(ValueError, match='selected span rounds to zero'):
        select_mvp_format2_rows(preview)
    assert select_mvp_format2_rows(preview, [1, 3, 4]).edge_lengths_m == (1, 199)
    assert select_mvp_format2_rows(preview, [2, 3, 4]).edge_lengths_m == (1, 199)


@pytest.mark.parametrize(('first', 'second'), [
    (b'100\t\t\t80\t', b'100\t\t\t85\t'),
    (b'100\t\t\t\t1', b'100\t\t\t\t2'),
    (b'100\tAW\t\t\t', b'100\tAE\t\t\t'),
    (b'100\t\t\t80,125\t', b'100\t\t\t80,875\t'),
])
def test_mvp_rejects_overlapping_fields_at_an_equal_interior_position(first, second):
    raw = b'\n'.join((b'0\t\t\t60\t0', first, second, b'300\t\t\t80\t1'))
    with pytest.raises(ValueError, match='duplicate effective position 100 m has overlapping fields'):
        parse_mvp_format2(raw)


def test_equal_interior_rows_merge_a_station_marker_without_a_grade_update():
    preview = parse_mvp_format2(b'0\t\t\t60\t0\n100\t\t\t80\t\n100\tAW\t\t\t\n300\t\t\t80\t1\n')
    merged = preview.preview_rows[1]
    assert merged.source.aliases == (2, 3) and merged.source.is_station
    assert merged.speed_text == '80' and merged.gradient_text == ''
    selection = select_mvp_format2_rows(preview, [1, 3, 4])
    assert selection.edge_lengths_m == (100, 200)
    assert selection.rows[1].gradient_per_mille == 0


def test_equal_terminal_rows_merge_a_station_marker_and_keep_its_source_alias():
    raw = (b'0\tAW\t\t80\t1.25\n200\t\t\t95\t-2.25\n'
           b'400,0\t\t\t95\t-2.25\n400.00\tAE\t\t\t\n')
    preview = parse_mvp_format2(raw)
    assert [row.source.position_text for row in preview.preview_rows] == ['0', '200', '400,0']
    terminal = preview.preview_rows[-1]
    assert terminal.source.aliases == (3, 4) and terminal.source.is_station
    assert terminal.speed_text == terminal.gradient_text == ''
    selection = select_mvp_format2_rows(preview, [1, 2, 4])
    assert selection.edge_lengths_m == (200, 200) and selection.rows[-1].line == 4
    assert selection.rows[-1].is_station
    with pytest.raises(ValueError, match='same preview row'):
        select_mvp_format2_rows(preview, [1, 2, 3, 4])


@pytest.mark.parametrize(('tail', 'reason'), [
    (b'400\t\t\t95\t\n400\t\t\t85\t\n', 'overlapping fields'),
    (b'400\t\t\t95\t\n400\tAE\t\t\t\n400\t\t\t\t1\n', 'strictly monotonic'),
    (b'400\t\t\t95\t\n400\t\t\t\t\n', 'each equal-position row must contribute'),
])
def test_equal_terminal_rows_require_two_nonoverlapping_contributors(tail, reason):
    with pytest.raises(ValueError, match=reason):
        parse_mvp_format2(b'0\tAW\t\t80\t1.25\n200\t\t\t95\t-2.25\n' + tail)


def test_comma_gradient_is_compared_as_raw_text_and_converted_for_create():
    raw = (b'0\t\t\t80\t1,25\n100\t\t\t\t1,75\n200\t\t\t95\t1,75\n'
           b'400\t\t\t95\t1.75\n600\t\t\t120\t-2,5\n800\tEND\t\t\t\n')
    preview = parse_mvp_format2(raw)
    assert preview.omitted_source_lines == (2,)
    assert [row.gradient_text for row in preview.preview_rows] == ['1,25', '', '1.75', '-2,5', '']
    selection = select_mvp_format2_rows(preview)
    assert [row.gradient_per_mille for row in selection.rows[:-1]] == [1.25, 1.25, 1.75, -2.5]


def test_point_decimal_speed_deduplicates_before_truncating_selected_edges():
    raw = (b'0\tORIGIN\t\t80.1250\t1.25\r\n100\t\t\t80.125000001\t\r\n'
           b'200\t\t\t80.875\t\r\n300\t\t\t95.75\t\r\n400\tMID\t\t\t-2.25\r\n'
           b'600\t\t\t120.99\t3.75\r\n800\tEND\t\t\t\r\n')
    preview = parse_mvp_format2(raw)
    assert preview.canonical_tsv == raw
    assert preview.omitted_source_lines == (2,)
    assert [(row.source.line, row.speed_text) for row in preview.preview_rows] == [
        (1, '80.1250'), (3, '80.875'), (4, '95.75'), (5, ''), (6, '120.99'), (7, ''),
    ]
    selected = select_mvp_format2_rows(preview, [1, 3, 5, 6, 7])
    assert selected.edge_lengths_m == (200, 200, 200, 200)
    assert [row.speed_text for row in selected.rows[:-1]] == ['80.1250', '80.875', '95.75', '120.99']
    assert [row.speed_kmh for row in selected.rows[:-1]] == [80, 80, 95, 120]


def test_comma_decimal_speed_keeps_raw_text_and_uses_its_native_integer_prefix():
    raw = (b'0\tORIGIN\t\t80,125\t1.25\r\n100\t\t\t80,875\t\r\n'
           b'200\t\t\t80.875\t\r\n300\t\t\t95,999999999\t\r\n400\tMID\t\t\t-2.25\r\n'
           b'600\t\t\t120,99\t3.75\r\n800\tEND\t\t\t\r\n')
    preview = parse_mvp_format2(raw)
    assert preview.canonical_tsv == raw
    assert preview.omitted_source_lines == (2,)
    assert [(row.source.line, row.speed_text, row.preview_speed_kmh) for row in preview.preview_rows] == [
        (1, '80,125', 80), (3, '80.875', 80.875), (4, '95,999999999', 95),
        (5, '', None), (6, '120,99', 120), (7, '', None),
    ]
    selected = select_mvp_format2_rows(preview, [1, 3, 5, 6, 7])
    assert selected.edge_lengths_m == (200, 200, 200, 200)
    assert [row.speed_text for row in selected.rows[:-1]] == ['80,125', '80.875', '95,999999999', '120,99']
    assert [row.speed_kmh for row in selected.rows[:-1]] == [80, 80, 95, 120]


def test_mvp_bounds_the_number_of_data_rows_before_preview_filtering():
    raw = b''.join(f'{position}\t\t\t60\t0\n'.encode('ascii') for position in range(257))
    with pytest.raises(ValueError, match='at most 256 data rows'):
        parse_mvp_format2(raw)
