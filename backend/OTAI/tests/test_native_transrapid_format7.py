from hashlib import sha256
import math

import pytest

from opentrack_ai.current_archive.native_transrapid_format7 import (
    inspect_transrapid_format7,
    parse_transrapid_format7,
)


EXIT_SIGNAL = 'Main Signal - Exit Signal'
STOCK_SYMMETRIC = (
    ('0', 'AW-left', 'AW-right', '', '', '60', '60', '0.00', '', '', EXIT_SIGNAL, '', 'Diamond AW'),
    ('650', 'AH-left', 'AH-right', '', '', '60', '60', '0.00', '', '', EXIT_SIGNAL, '', ''),
    ('750', 'NW-left', 'NW-right', '', '', '60', '60', '0.00', '', '', '', '', ''),
    ('905', 'SE-left', 'SE-right', '', '', '60', '60', '0.00', '', '', '', '', ''),
    ('1355', 'AE-left', 'AE-right', '', '', '60', '60', '-0.00', '', '', EXIT_SIGNAL, '', 'Diamond AE'),
)
STOCK_ASYMMETRIC = (
    ('0', 'BW-left', 'BW-right', '', '', '91', '73', '6.25', '850', '', EXIT_SIGNAL, '', 'Diamond BW'),
    ('650', 'BH-left', 'BH-right', '', '', '82', '73', '-3.50', '-1200', '', EXIT_SIGNAL, '', ''),
    ('750', 'SW-left', 'SW-right', '', '', '74', '65', '1.25', '700', '', '', '', ''),
    ('905', 'NE-left', 'NE-right', '', '', '69', '52', '-2.75', '-900', '', '', '', ''),
    ('1355', 'BE-left', 'BE-right', '', '', '41', '41', '2.75', '900', '', EXIT_SIGNAL, '', 'Diamond BE'),
)


def tsv(rows, *comments):
    return ('\r\n'.join([*comments, *('\t'.join(row) for row in rows)]) + '\r\n').encode('cp1252')


def edge_profiles(report):
    fields = ('length_m', 'speed_up_kmh', 'speed_down_kmh', 'gradient_per_mille', 'radius_m')
    return [tuple(edge[field] for field in fields) for edge in report['edges']]


def test_symmetric_stock_rows_preserve_headers_terminal_fields_and_empty_options():
    raw = tsv(STOCK_SYMMETRIC, '// Export of Itinerary IT-A', '// Desc.   : OT_topo_Transrapid',
              '// y6-Legend (Gradient): [\xc9]')
    report = inspect_transrapid_format7(raw)
    assert report['source_sha256'] == sha256(raw).hexdigest()
    assert report['native_format'] == 7 and report['source_encoding'] == 'cp1252'
    assert report['stock_format_header_present'] and report['itinerary_label'] == 'IT-A'
    assert report['comment_count'] == 3 and report['selected_source_lines'] == [4, 5, 6, 7, 8]
    assert edge_profiles(report) == [
        (650, 60, 60, 0.0, None), (100, 60, 60, 0.0, None),
        (155, 60, 60, 0.0, None), (450, 60, 60, 0.0, None),
    ]
    assert report['rows'][0]['signal_up_text'] == EXIT_SIGNAL
    assert report['rows'][0]['kilometre_up'] is None and report['rows'][0]['kilometre_down'] is None
    assert report['rows'][0]['signal_down_text'] == '' and report['rows'][0]['station_name_text'] == 'Diamond AW'
    assert math.copysign(1, report['rows'][-1]['gradient_per_mille']) == -1


def test_stock_asymmetric_profile_and_skipping_bh_match_the_original_edge_fields():
    raw = tsv(STOCK_ASYMMETRIC, '// Export of Itinerary IT-B')
    report = inspect_transrapid_format7(raw)
    assert edge_profiles(report) == [
        (650, 91, 73, 6.25, 850.0), (100, 82, 65, -3.50, -1200.0),
        (155, 74, 52, 1.25, 700.0), (450, 69, 41, -2.75, -900.0),
    ]
    subset = inspect_transrapid_format7(raw, selected_source_lines=[6, 4, 5, 2])
    assert subset['selected_source_lines'] == [2, 4, 5, 6]
    assert edge_profiles(subset) == [
        (750, 91, 65, 6.25, 850.0), (155, 74, 52, 1.25, 700.0), (450, 69, 41, -2.75, -900.0),
    ]
    assert subset['edges'][0]['start_vertex_name'] == 'BW-right'
    assert subset['edges'][0]['end_vertex_name'] == 'SW-left'
    assert subset['rows'][-1]['gradient_per_mille'] == 2.75
    assert subset['rows'][-1]['radius_m'] == 900.0
    assert subset['rows'][-1]['speed_down_kmh'] == 41


def test_source_fields_and_signed_descending_measure_are_reported_without_filling():
    rows = (
        ('100.5', 'M\xfcller-left', 'M\xfcller-right', '12.125', '-12.5', '90', '', '-1.5', '-40',
         'Tunnel label', 'Unmapped signal up', 'Unmapped signal down', 'M\xfcller'),
        ('-100', 'Exit-left', 'Exit-right', '', '13.025', '', '40', '', '', '', '', '', ''),
        ('-105', '', '', '', '', '', '', '', '', '', '', '', ''),
    )
    raw = tsv(rows).replace(b'\r\n', b'\n')
    first = parse_transrapid_format7(raw).rows[0]
    assert (first.kilometre_up, first.kilometre_down) == (12.125, -12.5)
    assert first.vertex_name_down == 'M\xfcller-right' and first.station_name_text == 'M\xfcller'
    assert (first.signal_up_text, first.signal_down_text) == ('Unmapped signal up', 'Unmapped signal down')
    report = inspect_transrapid_format7(raw)
    assert [edge['signed_position_delta_m'] for edge in report['edges']] == [-200.5, -5]
    assert edge_profiles(report) == [(201, 90, 40, -1.5, -40), (5, None, None, None, None)]
    assert edge_profiles({'edges': report['native_create_edges']}) == [
        (201, 90, 40, -1.5, -40), (5, 90, None, -1.5, 0),
    ]
    assert report['edges'][0]['tunnel_type_text'] == 'Tunnel label'
    assert report['native_create_edges'][0]['tunnel_type_raw'] is None
    assert report['rows'][2]['vertex_name_up'] == ''


@pytest.mark.parametrize(('index', 'value', 'message'), [
    (0, '', 'position'),
    (0, 'NaN', 'position'),
    (0, '10000001', 'position'),
    (3, '0,5.1', 'kilometre up'),
    (4, '+0.5', 'kilometre down'),
    (5, '0', 'speed up'),
    (5, '0.999999999', 'speed up'),
    (5, '1000.000000001', 'speed up'),
    (6, '50,5.1', 'speed down'),
    (6, '50.', 'speed down'),
    (6, '50.1234567890', 'speed down'),
    (7, '1000.0001', 'gradient'),
    (8, '-inf', 'radius'),
    (9, 'tunnel\x00', 'printable character range'),
])
def test_strict_columns_validate_numeric_and_text_representation(index, value, message):
    first = list(STOCK_ASYMMETRIC[0])
    first[index] = value
    with pytest.raises(ValueError, match=message):
        inspect_transrapid_format7(tsv([first, STOCK_ASYMMETRIC[1]]))


def test_native_decimal_comma_keeps_radius_source_and_build_values_distinct():
    rows = [('0,25', 'A-up', 'A-down', '12,25', '-12,5', '90', '61', '6,25', '850,5', '', '', '', ''),
            ('100,75', 'B-up', 'B-down', '12,5', '-12,75', '80', '52', '-3,5', '425.25', '', '', '', ''),
            ('250,5', 'C-up', 'C-down', '12,75', '-13,0', '70', '43', '0', '0', '', '', '', '')]
    report = inspect_transrapid_format7(tsv(rows))
    assert (report['rows'][0]['kilometre_up'], report['rows'][0]['kilometre_down']) == (12.25, -12.5)
    assert report['rows'][0]['radius_text'] == '850,5'
    assert edge_profiles(report) == [(101, 90, 52, 6.25, 850.5), (150, 80, 43, -3.5, 425.25)]
    assert edge_profiles({'edges': report['native_create_edges']}) == [
        (101, 90, 52, 6.25, 850), (150, 80, 43, -3.5, 425.25),
    ]


def test_point_decimal_speeds_preserve_original_text_and_convert_the_effective_speeds():
    rows = [list(row) for row in STOCK_ASYMMETRIC[:4]]
    for row, fields in zip(rows, [('091.750', '73.75'), ('', '65.999999999'), ('80.25', ''), ('1000.0', '')], strict=True):
        row[5:7] = fields
    report = inspect_transrapid_format7(tsv(rows))
    assert [(row['speed_up_text'], row['speed_down_text']) for row in report['rows']] == [
        ('091.750', '73.75'), ('', '65.999999999'), ('80.25', ''), ('1000.0', ''),
    ]
    assert [(edge['speed_up_kmh'], edge['speed_down_kmh']) for edge in report['edges']] == [
        (91.75, 65.999999999), (None, None), (80.25, None),
    ]
    assert [(edge['speed_up_kmh'], edge['speed_down_kmh']) for edge in report['native_create_edges']] == [
        (91, 66), (91, 66), (80, None),
    ]
    assert report['rows'][-1]['speed_up_kmh'] == 1000


def test_comma_decimal_speeds_preserve_source_and_use_the_native_integer_prefix():
    rows = [list(row) for row in STOCK_ASYMMETRIC[:4]]
    for row, fields in zip(rows, [('90,999999999', '73'), ('', '52,999999999'), ('80.999999999', ''),
                                  ('70', '43,25')], strict=True):
        row[5:7] = fields
    report = inspect_transrapid_format7(tsv(rows))
    assert report['rows'][0]['speed_up_text'] == '90,999999999'
    assert report['rows'][0]['speed_up_kmh'] == 90.999999999
    assert [(edge['speed_up_kmh'], edge['speed_down_kmh']) for edge in report['native_create_edges']] == [
        (90, 52), (90, 52), (81, 43),
    ]


def test_numeric_tunnel_sources_keep_text_and_project_format7_codes():
    factors = ['2,57', '7.49', '0.49']
    rows = [list(row) for row in STOCK_ASYMMETRIC[:4]]
    for row, factor in zip(rows, factors):
        row[9] = factor
    report = inspect_transrapid_format7(tsv(rows))
    assert [edge['tunnel_type_text'] for edge in report['edges']] == factors
    assert [edge['tunnel_type_raw'] for edge in report['native_create_edges']] == [10025, 10070, 1]


def test_field_count_encoding_and_selection_errors_are_explicit():
    with pytest.raises(ValueError, match='exactly 13'):
        parse_transrapid_format7(tsv([STOCK_SYMMETRIC[0][:-1], STOCK_SYMMETRIC[1]]))
    with pytest.raises(ValueError, match='exactly 13'):
        parse_transrapid_format7(tsv([STOCK_SYMMETRIC[0] + ('trailing',), STOCK_SYMMETRIC[1]]))
    raw = tsv(STOCK_SYMMETRIC, '// Export of Itinerary IT-A')
    with pytest.raises(ValueError, match='Windows-1252'):
        parse_transrapid_format7(raw.replace(b'AW-left', b'\x81'))
    with pytest.raises(ValueError, match='valid Transrapid data lines'):
        inspect_transrapid_format7(raw, selected_source_lines=[1, 3])
    with pytest.raises(ValueError, match='only once'):
        inspect_transrapid_format7(raw, selected_source_lines=[2, 2, 3])
    with pytest.raises(ValueError, match='integer source line'):
        inspect_transrapid_format7(raw, selected_source_lines=[True, 3])


def test_nonmonotonic_file_order_and_zero_metre_selected_span():
    rows = [STOCK_SYMMETRIC[0], STOCK_SYMMETRIC[2], STOCK_SYMMETRIC[2], STOCK_SYMMETRIC[1]]
    with pytest.raises(ValueError, match='rounds to zero'):
        inspect_transrapid_format7(tsv(rows))
    result = inspect_transrapid_format7(tsv(rows), selected_source_lines=[4, 2, 1])
    assert result['selected_source_lines'] == [1, 2, 4]
    assert [edge['signed_position_delta_m'] for edge in result['edges']] == [750, -100]
    assert [edge['length_m'] for edge in result['native_create_edges']] == [750, 100]

    rows = [STOCK_SYMMETRIC[0], ('0.25', *STOCK_SYMMETRIC[1][1:]), STOCK_SYMMETRIC[2]]
    with pytest.raises(ValueError, match='rounds to zero'):
        inspect_transrapid_format7(tsv(rows))
    assert inspect_transrapid_format7(tsv(rows), selected_source_lines=[1, 3])['edges'][0]['length_m'] == 750


def test_registered_preview_binds_source_and_preserves_caller_selection(tmp_path):
    from opentrack_ai.errors import APIError
    from opentrack_ai.registry import Registry
    from opentrack_ai.service import Service

    raw = tsv(STOCK_ASYMMETRIC, '// Export of Itinerary IT-B')
    source_path = 'OTProjects/Input/Transrapid.txt'
    source = tmp_path / source_path
    source.parent.mkdir(parents=True)
    source.write_bytes(raw)
    registry = Registry(Service(tmp_path, False, False), profile='all')
    tool = registry.tools['opentrack_preview_native_transrapid_format7']
    request = {'source': {'path': source_path, 'sha256': sha256(raw).hexdigest()},
               'selected_source_lines': [6, 4, 5, 2]}

    result = tool.handler(tool.model.model_validate(request))

    assert tool.read_only and not tool.destructive
    assert result['source_path'] == source_path and result['source_sha256'] == request['source']['sha256']
    assert result['source_bytes'] == len(raw) and result['source_readback_verified']
    assert result['selected_source_lines'] == [2, 4, 5, 6]
    assert edge_profiles(result)[0] == (750, 91, 65, 6.25, 850.0)
    assert result['preview_only'] and not result['saved']
    assert not result['native_application_started'] and not result['native_readback_verified']

    with pytest.raises(APIError) as changed:
        tool.handler(tool.model.model_validate({**request, 'source': {'path': source_path, 'sha256': '0' * 64}}))
    assert changed.value.code == 'SOURCE_CHANGED'

    with pytest.raises(APIError) as invalid:
        tool.handler(tool.model.model_validate({**request, 'selected_source_lines': [1, 4]}))
    assert invalid.value.code == 'TRANSRAPID_FORMAT7_PREVIEW'
    assert list(source.parent.iterdir()) == [source] and source.read_bytes() == raw
