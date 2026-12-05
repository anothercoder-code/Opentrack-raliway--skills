from hashlib import sha256

import pytest

from opentrack_ai.current_archive.native_simon_format3 import preview_simon_format3


def _crlf(*lines):
    return ('\r\n'.join(lines) + '\r\n').encode('ascii')


def test_original_two_gren_fixture_preserves_menu_order_and_selection():
    raw = _crlf(
        '! Authored SIMON native parser fixture',
        'gren REVIEW108A', 'bpl', '20 lut 0 2', '190 lut 0 4', 'slut',
        'gren REVIEW108B', 'bpl', '10 lut 0 6', '341 lut 0 -3', '863 lut 0 8', 'slut',
    )
    with pytest.raises(ValueError, match="Select an exact SIMON Gren name from: 'REVIEW108A', 'REVIEW108B'"):
        preview_simon_format3(raw)
    with pytest.raises(ValueError, match="Select an exact SIMON Gren name"):
        preview_simon_format3(raw, 'review108a')
    a = preview_simon_format3(raw, 'REVIEW108A')
    b = preview_simon_format3(raw, 'REVIEW108B')
    assert a['gren_names'] == b['gren_names'] == ['REVIEW108A', 'REVIEW108B']
    assert a['selected_gren'] == 'REVIEW108A'
    assert b['selected_gren'] == 'REVIEW108B'
    assert a['source_sha256'] == b['source_sha256'] == (
        'b0aa6a941ac780dd7a4b7e4ec7a0fd133b5dd228b4379c84626cac719f1a971f'
    )
    assert [(row['position'], row['gradient']) for row in b['rows']] == [
        ('10', '6'), ('341', '-3'), ('863', '8'),
    ]
    assert [(edge['length_m'], edge['gradient_per_mille']) for edge in a['segment_overrides']] == [(170, 2)]
    assert [(edge['length_m'], edge['gradient_per_mille']) for edge in b['segment_overrides']] == [
        (331, 6), (522, -3),
    ]


def test_directional_fixture_matches_original_positions_and_segment_speeds():
    raw = _crlf(
        '! Authored SIMON native direction and station fixture',
        'gren REVIEW108A', 'bpl', '20 lut 0 2', '190 lut 0 4', 'slut',
        'gren REVIEW108B', 'spl h', '0 lh_h S,N 100,80 10', '331 lh_h S,N 75,65 10',
        'spl v', '371 lh_s S,N 55,45 10', '873 lh_s S,N 95,85 10',
        'stn AW 0 0 500 520 0 0', 'stn SIM108MISS 0 0 600 620 0 0 610', 'slut',
    )
    preview = preview_simon_format3(raw, 'REVIEW108B')
    assert preview['source_sha256'] == '837210dbf4c8edb6389616ee700818aba27057bb1c2c4b6665bed712f75f3af0'
    assert [row['position_m'] for row in preview['rows']] == [10, 341, 361, 500, 610, 863]
    assert [row['source_line'] for row in preview['rows']] == [9, 10, 12, 14, 15, 13]
    by_position = {row['position_m']: row for row in preview['rows']}
    assert (by_position[10]['speed1'], by_position[10]['speed2']) == ('100', '80')
    assert (by_position[361]['reverse_speed1'], by_position[361]['reverse_speed2']) == ('55', '45')
    assert [(row['position_m'], row['station_sign']) for row in preview['rows'] if row['is_station']] == [
        (500, 'AW'), (610, 'SIM108MISS'),
    ]
    assert [(edge['length_m'], edge['forward_speed_kmh'], edge['reverse_speed_kmh'])
            for edge in preview['segment_overrides']] == [
        (331, [100, 80], [55, 45]),
        (20, [75, 65], [55, 45]),
        (139, [75, 65], [95, 85]),
        (110, [75, 65], [95, 85]),
        (253, [75, 65], [95, 85]),
    ]
    assert all(edge['gradient_per_mille'] is None for edge in preview['segment_overrides'])


@pytest.mark.parametrize(('speed_class', 'text', 'raw_slots', 'edge_slots'), [
    ('0', '085', ('085', '085'), [85, 85]),
    ('A,B', '100,80', ('100', '80'), [100, 80]),
    ('A,B', '100,', ('100', ''), [100, None]),
    ('S,N', ',80', ('', '80'), [None, 80]),
    ('A', '85', ('85', ''), [85, None]),
    ('S', '85', ('85', ''), [85, None]),
    ('B', '65', ('', '65'), [None, 65]),
    ('N', '65', ('', '65'), [None, 65]),
])
def test_native_speed_classes_preserve_only_their_own_slots(speed_class, text, raw_slots, edge_slots):
    raw = _crlf('gren Scalar', 'spl h', f'0 lh_s {speed_class} {text}',
                'spl v', f'105 lh_h {speed_class} {text} 5', 'slut')
    preview = preview_simon_format3(raw)
    first, last = preview['rows']
    assert (first['speed1'], first['speed2']) == raw_slots
    assert (last['reverse_speed1'], last['reverse_speed2']) == raw_slots
    edge, = preview['segment_overrides']
    assert edge['length_m'] == 100
    assert edge['forward_speed_kmh'] == edge['reverse_speed_kmh'] == edge_slots


def test_sparse_pairs_merge_only_disjoint_speed_slots():
    raw = _crlf('gren Pair', 'spl h', '100 lh_h S,N 100,80', '400 lh_h S,N 70,',
                '400 lh_s A,B ,65', '700 lh_h S,N 90,50', 'slut')
    merged = preview_simon_format3(raw)['rows'][1]
    assert (merged['speed1'], merged['speed2'], merged['source_lines']) == ('70', '65', [4, 5])
    with pytest.raises(ValueError, match='overlapping fields: forward speed slot 1'):
        preview_simon_format3(raw.replace(b',65', b'65,'))


def test_single_gren_applies_first_lut_old_grade_before_sort_and_retains_source_lines():
    raw = (b'gren 100\nspl h\n  0\tlh_h\tS,N\t60,45\n'
           b'bpl\n120 lut -2,5 4\n100  lut  4  3\nslut')
    preview = preview_simon_format3(raw)
    assert preview['selected_gren'] == '100'
    assert [(row['source_line'], row['position_m'], row['gradient']) for row in preview['rows']] == [
        (3, 0, '-2,5'), (6, 100, '3'), (5, 120, '4'),
    ]
    assert [(edge['length_m'], edge['gradient_per_mille']) for edge in preview['segment_overrides']] == [
        (100, -2.5), (20, 3),
    ]
    assert preview['segment_overrides'][0]['reverse_speed_kmh'] is None


def test_first_curve_updates_earlier_records_before_sort_then_carries_new_radius():
    raw = _crlf('gren Curves', 'bpl', '100 lut 0 2', '900 lut 3 -1', '500 kur 1250 -850',
                '700 lut 2 3', '800 kur 17.5 600.5', 'slut')
    preview = preview_simon_format3(raw)
    assert [(row['position_m'], row['radius']) for row in preview['rows']] == [
        (100, '1250'), (500, '-850'), (700, ''), (800, '600.5'), (900, '1250'),
    ]
    assert [(span['length_m'], span['radius_m']) for span in preview['segment_overrides']] == [
        (400, 1250), (200, -850), (100, -850), (100, 600.5),
    ]


def test_first_curve_precedes_all_existing_rows_and_blank_radius_carries():
    raw = _crlf('gren Curves', 'bpl', '100 kur 17 1250', '500 lut 0 -3', '700 kur 1250 -850',
                '900 lut -3 0', 'slut')
    preview = preview_simon_format3(raw)
    assert [row['radius'] for row in preview['rows']] == ['1250', '', '-850', '']
    assert [span['radius_m'] for span in preview['segment_overrides']] == [1250, 1250, -850]


def test_new_bpl_resets_initial_radius_and_zero_ends_the_curve():
    raw = _crlf('gren Curves', 'bpl', '100 kur 0 1250', '200 lut 0 2', 'bpl',
                '300 kur -40 0', '400 lut 2 0', 'slut')
    preview = preview_simon_format3(raw)
    assert [row['radius'] for row in preview['rows']] == ['-40', '-40', '0', '']
    assert [span['radius_m'] for span in preview['segment_overrides']] == [-40, -40, 0]


@pytest.mark.parametrize('bad_radius', ('1,2.5', '1,2,5', '1,', '1e3', '--5', 'NaN'))
def test_curve_rejects_radius_text_outside_the_reviewed_decimal_grammar(bad_radius):
    raw = _crlf('gren Curves', 'bpl', '100 lut 0 2', f'200 kur 0 {bad_radius}', 'slut')
    with pytest.raises(ValueError, match='SIMON line 4: kur requires signed old and new radius'):
        preview_simon_format3(raw)


def test_curve_preview_preserves_commas_and_create_uses_radius_prefixes():
    raw = _crlf('gren Curves', 'bpl', '100 lut 0 2', '900 lut 3 -1', '500 kur 1250,25 -850,75', '700 lut 2 3', 'slut')
    comma = preview_simon_format3(raw)
    point = preview_simon_format3(raw.replace(b',', b'.'))
    assert [row['radius'] for row in comma['rows']] == ['1250,25', '-850,75', '', '1250,25']
    assert [edge['radius_m'] for edge in comma['segment_overrides']] == [1250, -850, -850]
    assert [edge['radius_m'] for edge in point['segment_overrides']] == [1250.25, -850.75, -850.75]


def test_unsupported_records_in_unselected_fenced_gren_do_not_enter_preview():
    raw = _crlf('gren Other', 'vxl', 'unknown data', 'slut',
                'gren Pick', 'bpl', '0 lut 0 2', '1 lut 2 3', 'slut')
    assert preview_simon_format3(raw, 'Pick')['gren_names'] == ['Other', 'Pick']
    with pytest.raises(ValueError, match='SIMON line 3: unsupported active record: unknown data'):
        preview_simon_format3(raw, 'Other')


@pytest.mark.parametrize(('active', 'reason'), [
    ('10 kur 0 700', 'unsupported active record'),
    ('10 lh_h A,B 100', 'A,B requires two comma-separated slots'),
    ('10 lh_h 0 100,70', '0 requires one positive integer speed'),
    ('10 lh_h B 1001', 'B requires one positive integer speed'),
    ('10 lh_h A,N 90,60', 'unsupported active record'),
    ('10 lh_h S,N 0,60', 'S,N requires two comma-separated slots'),
    ('10 lh_h S,N 90,60x', 'S,N requires two comma-separated slots'),
    ('10 lh_h S,N ,', 'S,N requires two comma-separated slots'),
    ('10 lh_h S,N 90,,', 'S,N requires two comma-separated slots'),
    ('10 lh_h A,B ,1001', 'A,B requires two comma-separated slots'),
    ('10 lh_h A,B -1,', 'A,B requires two comma-separated slots'),
    ('10 lh_h S,N 90,60 1.5', 'position or offset requires a meter integer'),
    ('10 lh_h S,N 90,60 16777216', 'position or offset requires a meter integer'),
    ('10 lh_h S,N\t 90,60', 'empty field between separators'),
    ('p_tspr extra', 'unsupported active record'),
    ('vxl extra', 'unsupported active record'),
    ('stn AW 0 0', 'unsupported active record'),
])
def test_active_records_reject_unreviewed_or_ambiguous_values(active, reason):
    raw = _crlf('gren Pick', 'spl h', active, '0 lh_h S,N 40,30', '2 lh_h S,N 50,35', 'slut')
    with pytest.raises(ValueError, match=f'SIMON line 3: {reason}'):
        preview_simon_format3(raw)


def test_p_tspr_suppresses_stations_through_slut_without_resetting_the_profile():
    raw = _crlf(
        'gren Latched', 'bpl', '100 lut 0 2', 'p_tspr', '500 lut 2 -3', '900 lut -3 0',
        'stn AW 0 0 600 620 0 0', 'stn AE 0 0 700 720 0 0 710', 'slut',
        'gren Next', 'bpl', '100 lut 0 4', '900 lut 4 0', 'stn AW 0 0 400 420 0 0', 'slut',
    )
    latched = preview_simon_format3(raw, 'Latched')
    assert [(row['position_m'], row['station_sign']) for row in latched['rows']] == [
        (100, ''), (500, ''), (900, ''),
    ]
    assert [span['gradient_per_mille'] for span in latched['segment_overrides']] == [2.0, -3.0]
    restored = preview_simon_format3(raw, 'Next')
    assert [(row['position_m'], row['station_sign']) for row in restored['rows']] == [
        (100, ''), (400, 'AW'), (900, ''),
    ]
    assert [span['gradient_per_mille'] for span in restored['segment_overrides']] == [4.0, 4.0]


@pytest.mark.parametrize(('marker', 'positions', 'lengths', 'slopes'), [
    ((), [100, 550, 1000], [450, 450], [2.0, -7.0]),
    (('vxl',), [100, 1000], [900], [2.0]),
])
def test_vxl_closes_profile_until_a_station_record(marker, positions, lengths, slopes):
    raw = _crlf('gren VXL108', 'bpl', '100 lut 0 2', *marker, '550 lut 2 -7',
                'stn AW 0 0 1000 1020 0 0', 'slut')
    preview = preview_simon_format3(raw)
    assert [row['position_m'] for row in preview['rows']] == positions
    assert preview['rows'][-1]['station_sign'] == 'AW'
    assert [edge['length_m'] for edge in preview['segment_overrides']] == lengths
    assert [edge['gradient_per_mille'] for edge in preview['segment_overrides']] == slopes


def test_vxl_keeps_station_suppression_and_a_new_bpl_resumes_the_profile():
    raw = _crlf('gren Resume', 'bpl', '100 lut 0 2', 'p_tspr', 'vxl', '300 lut 2 -7',
                'stn AW 0 0 500 520 0 0', 'bpl', '700 lut 2 4', '900 lut 4 0', 'slut')
    preview = preview_simon_format3(raw)
    assert [(row['position_m'], row['gradient'], row['station_sign']) for row in preview['rows']] == [
        (100, '2', ''), (700, '4', ''), (900, '0', ''),
    ]


def test_internal_gradient_and_station_merge_preserves_both_source_lines():
    raw = _crlf('gren MERGE108', 'bpl', '100 lut 0 2', '500 lut 2 -3', '900 lut -3 0',
                'stn AW 0 0 500 520 0 0', 'slut')
    preview = preview_simon_format3(raw)
    first, merged, last = preview['rows']
    assert [row['position_m'] for row in preview['rows']] == [100, 500, 900]
    assert (first['source_line'], last['source_line']) == (3, 5)
    assert 'source_lines' not in first and 'source_lines' not in last
    assert merged['source_line'] == 4 and merged['source_lines'] == [4, 6]
    assert merged['gradient'] == '-3' and merged['is_station'] and merged['station_sign'] == 'AW'
    assert [(edge['length_m'], edge['gradient_per_mille']) for edge in preview['segment_overrides']] == [
        (400, 2), (400, -3),
    ]


@pytest.mark.parametrize('sections', [
    ('spl h', '690 lh_h S,N 75,65 10', 'spl v', '710 lh_s S,N 55,45 10'),
    ('spl v', '710 lh_s S,N 55,45 10', 'spl h', '690 lh_h S,N 75,65 10'),
])
def test_internal_directional_rows_merge_after_offsets_in_either_source_order(sections):
    raw = _crlf('gren Pair', 'bpl', '100 lut 0 2', '900 lut 2 -1', *sections, 'slut')
    preview = preview_simon_format3(raw)
    assert [row['position'] for row in preview['rows']] == ['100', '700', '900']
    merged = preview['rows'][1]
    assert merged['source_line'] == 6 and merged['source_lines'] == [6, 8]
    assert (merged['speed1'], merged['speed2'], merged['reverse_speed1'], merged['reverse_speed2']) == (
        '75', '65', '55', '45',
    )
    assert [(edge['length_m'], edge['forward_speed_kmh'], edge['reverse_speed_kmh'])
            for edge in preview['segment_overrides']] == [(600, None, [55, 45]), (200, [75, 65], None)]


@pytest.mark.parametrize(('records', 'reason'), [
    (('bpl', '100 lut 0 2', '900 lut 2 3', 'stn AW 0 0 100 120 0 0'), 'must be strictly internal'),
    (('bpl', '100 lut 0 2', '900 lut 2 3', 'stn AW 0 0 900 920 0 0'), 'must be strictly internal'),
    (('bpl', '100 lut 0 2', '500 lut 2 -3', '500 lut -3 7', '900 lut 7 0'),
     'overlapping fields: gradient'),
    (('bpl', '100 lut 0 2', '900 lut 2 -1', 'spl v', '510 lh_s B 60 10', '500 lh_h N 70'),
     'overlapping fields: reverse speed slot 2'),
    (('bpl', '100 lut 0 2', '0500 lut 2 -3', '900 lut -3 0', 'stn AW 0 0 500 520 0 0'),
     'requires identical position text after offsets'),
    (('bpl', '100 lut 0 2', '500 lut 2 -3', '900 lut -3 0', 'spl h', '490 lh_h S,N 75,65 10',
      'stn AW 0 0 500 520 0 0'), 'must have exactly two records'),
    (('stn AW 0 0 500 520 0 0', 'bpl', '100 lut 1 2', '500 lut 2 -3', '900 lut -3 0'),
     'overlapping fields: gradient'),
])
def test_rejects_ambiguous_duplicate_effective_positions(records, reason):
    raw = _crlf('gren Pick', *records, 'slut')
    with pytest.raises(ValueError, match=rf'SIMON lines .*duplicate effective position .* {reason}'):
        preview_simon_format3(raw)


@pytest.mark.parametrize(('raw', 'reason'), [
    (b'', 'nonempty SIMON source'),
    (b'! only a comment\n', 'no Gren blocks'),
    (b'gren A\n', 'missing slut'),
    (b'gren A\ngren B\nslut\n', 'Gren .* is missing slut'),
    (b'gren A\nslut\ngren A\nslut\n', 'duplicate Gren'),
    (b'gren  A\nslut\n', 'one space and one name'),
    (b'gren\tA\nslut\n', 'one space and one name'),
    (b'gren A\nstn \x81 0 0 1 1 0 0\nslut\n', 'printable Windows-1252'),
    (b'gren A\nslut\r', 'printable Windows-1252'),
    (b'!' + b'a' * 1022, 'exceeds the native line size'),
    (b'gren A\nslut\nbpl\n', 'record outside a Gren block'),
    (b'gren A\nbpl\n0 lut 0 1\nslut\n', 'at least two infrastructure rows'),
])
def test_rejects_unreviewed_source_envelopes(raw, reason):
    with pytest.raises(ValueError, match=reason):
        preview_simon_format3(raw)


def test_windows_1252_gren_name_and_station_sign():
    source = ('! Västra linjen\r\ngren Första\r\nbpl\r\n100 lut 0 2\r\n200 lut 2 0\r\nslut\r\n'
              'gren Lommabana-Öst\r\nbpl\r\n100 lut 0 -3\r\n900 lut -3 0\r\n'
              'stn HJÄL 0 0 500 520 0 0\r\nslut\r\n').encode('cp1252')
    preview = preview_simon_format3(source, 'Lommabana-Öst')
    assert preview['gren_names'] == ['Första', 'Lommabana-Öst']
    assert [row['position_m'] for row in preview['rows']] == [100, 500, 900]
    assert [row['station_sign'] for row in preview['rows']] == ['', 'HJÄL', '']


def test_registered_preview_binds_source_and_reports_only_offline_facts(tmp_path):
    from opentrack_ai.errors import APIError
    from opentrack_ai.registry import Registry
    from opentrack_ai.service import Service

    raw = _crlf('gren Other', 'vxl', 'slut',
                'gren Pick', 'bpl', '0 lut 0 2', '20 lut 2 -1', 'slut')
    source_path = 'OTProjects/Input/Example.dat'
    source = tmp_path / source_path
    source.parent.mkdir(parents=True)
    source.write_bytes(raw)
    registry = Registry(Service(tmp_path, False, False), profile='all')
    tool = registry.tools['opentrack_preview_native_simon_format3']
    request = {'source': {'path': source_path, 'sha256': sha256(raw).hexdigest()}, 'gren': 'Pick'}

    result = tool.handler(tool.model.model_validate(request))

    assert tool.read_only and not tool.destructive
    assert result['source_path'] == source_path
    assert result['source_sha256'] == request['source']['sha256']
    assert result['source_bytes'] == len(raw) and result['source_readback_verified']
    assert result['selected_gren'] == 'Pick' and result['gren_names'] == ['Other', 'Pick']
    assert result['segment_overrides'][0]['length_m'] == 20
    assert result['preview_only'] and not result['saved']
    assert not result['native_application_started'] and not result['native_readback_verified']

    bad_hash = {'source': {'path': source_path, 'sha256': '0' * 64}, 'gren': 'Pick'}
    with pytest.raises(APIError) as changed:
        tool.handler(tool.model.model_validate(bad_hash))
    assert changed.value.code == 'SOURCE_CHANGED'

    with pytest.raises(APIError) as bad_gren:
        tool.handler(tool.model.model_validate({**request, 'gren': 'Missing'}))
    assert bad_gren.value.code == 'SIMON_FORMAT3_PREVIEW'
    assert list(source.parent.iterdir()) == [source] and source.read_bytes() == raw
