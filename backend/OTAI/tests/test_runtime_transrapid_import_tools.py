from hashlib import sha256

from pydantic import ValidationError
import pytest

from opentrack_ai.runtime_transrapid_import_tools import (
    NativeTransrapidImport,
    _build_plan,
    _checked_import_params,
    _signal_profile,
)

from test_native_transrapid_format7 import STOCK_ASYMMETRIC, tsv


def test_native_signal_labels_match_reviewed_original_types():
    assert _signal_profile('', 1) is None
    assert _signal_profile('Main Signal - Home Signal (virtual)', 2) == (1, 2, True)
    assert _signal_profile('Main Signal - Block Signal', 3) == (1, 3, False)
    assert _signal_profile('Main Signal - Exit Signal', 4) == (1, 4, False)
    assert _signal_profile('Distant Signal', 5) == (3, None, False)
    assert _signal_profile('Shunting Signal', 6) == (4, None, False)
    assert _signal_profile('Speed Restriction Startsig.', 7) == (13, None, False)
    assert _signal_profile('Speed Restriction Endsig.', 8) == (14, None, False)
    assert _signal_profile('Power Off Signal', 9) == (39, None, False)
    assert _signal_profile('Power On Signal', 10) == (40, None, False)
    assert _signal_profile('Wind Signal', 11) == (47, None, False)
    assert _signal_profile('Coasting Signal', 12) == (49, None, False)
    with pytest.raises(ValueError, match='line 13: unsupported native signal label'):
        _signal_profile('Main Signal - ', 13)


def test_extended_transrapid_labels_use_original_roles_and_stop_projection():
    assert _signal_profile('Main Signal 2 Aspect  - Exit Signal', 1) == (24, 4, False)
    assert _signal_profile('Main/Distant Sig. 4 Asp. - Exit Signal (virtual)', 2) == (26, 4, True)
    assert _signal_profile('Distant Signal 2 Aspect', 3) == (27, None, False)
    assert _signal_profile('CAB Endsignal (ETCS L2)', 4) == (23, None, False)
    assert _signal_profile('Performance Cat. Signal', 5) == (50, None, False)
    assert _signal_profile('Stop Center (general)', 6) == (21, None, False)
    assert _signal_profile('Stop 10m', 7) == (6, None, False)
    assert _signal_profile('Stop 1000m', 8) == (6, None, False)
    with pytest.raises(ValueError, match='line 9: unsupported native signal label'):
        _signal_profile('Stop 1010m', 9)


def test_native_plan_binds_all_fields_and_uses_original_selection_order():
    raw = tsv(STOCK_ASYMMETRIC, '// Export of Itinerary IT-B').replace(b'BW-left', b'B\xf6-left')
    raw = raw.replace(b'\r\n', b'\n').replace(b'\n650\t', b'\n\n650\t')
    staged, plan = _build_plan(raw, [7, 2, 5, 6])
    assert plan['table_sha256'] == sha256(raw).hexdigest()
    assert plan['canonical_table_sha256'] == sha256(staged).hexdigest()
    assert staged == b'\r\n'.join(line for line in raw.split(b'\n') if line and not line.startswith(b'//')) + b'\r\n'
    assert plan['selected_rows'] == [0, 2, 3, 4]
    assert plan['selected_source_lines'] == [2, 5, 6, 7]
    assert plan['expected_preview'][1] == {'position': '650', 'forward': 'BH-left', 'reverse': 'BH-right'}
    assert plan['rows'][0]['vertex_name_up'] == 'Bö-left'
    first = plan['edges'][0]
    assert (first['length_m'], first['speed_up_kmh'], first['speed_down_kmh'],
            first['gradient_per_mille'], first['radius_m']) == (750, 91, 65, 6.25, 850)


def test_native_plan_preserves_sparse_speeds_kilometres_and_tunnel():
    rows = [
        ('0.00', '', '', '25.125', '', '', '', '', '', '2.5', '', 'Main Signal - Exit Signal', ''),
        ('125', '', '', '', '-26.75', '', '065', '', '', '', '', '', ''),
    ]
    staged, plan = _build_plan(tsv(rows), None)
    assert staged == tsv(rows)
    assert plan['expected_preview'] == [
        {'position': '0.00', 'forward': '', 'reverse': ''},
        {'position': '125', 'forward': '', 'reverse': ''},
    ]
    edge = plan['edges'][0]
    assert (edge['speed_up_kmh'], edge['speed_down_kmh'], edge['tunnel_type_raw']) == (None, 65, 10025)
    assert (plan['rows'][0]['kilometre_up'], plan['rows'][1]['kilometre_down']) == (25.125, -26.75)
    assert plan['rows'][0]['signal_down_text'] == 'Main Signal - Exit Signal'


@pytest.mark.parametrize('decimal', ('.', ','))
def test_native_plan_leaves_decimal_speed_bytes_unchanged(decimal):
    rows = [list(row) for row in STOCK_ASYMMETRIC[:3]]
    speeds = [(f'90{decimal}75', '61'), (f'80{decimal}25', f'52{decimal}75'), ('70', f'43{decimal}25')]
    for row, pair in zip(rows, speeds, strict=True):
        row[5:7] = pair
    raw = tsv(rows)
    canonical, plan = _build_plan(raw, None)
    assert canonical == raw and plan['canonical_table_sha256'] == sha256(raw).hexdigest()
    assert [(row['speed_up_text'], row['speed_down_text']) for row in plan['rows']] == speeds
    assert [(edge['speed_up_kmh'], edge['speed_down_kmh']) for edge in plan['edges']] == [(90, 52), (80, 43)]


@pytest.mark.parametrize(('factor', 'code'), [
    ('2,57', 10025), ('7.49', 10070), ('7.99', 10070),
    ('0.49', 1), ('0.5', 10005), ('0.499999999', 10005),
    ('6.99', 10060), ('50.09', 10500), ('50.10', 1),
    ('-1', 1), ('Tunnel Double Rough', 5), ('No Tunnel', 1),
])
def test_native_plan_projects_format7_tunnel_factors_without_rewriting_source(factor, code):
    first = list(STOCK_ASYMMETRIC[0])
    first[9] = factor
    raw = tsv([first, STOCK_ASYMMETRIC[1]])
    staged, plan = _build_plan(raw, None)
    assert staged == raw
    assert plan['rows'][0]['tunnel_type_text'] == factor
    assert plan['edges'][0]['tunnel_type_raw'] == code


@pytest.mark.parametrize('bad_factor', ('2.5.7', '7e1', 'NaN', 'factor 3'))
def test_native_plan_rejects_unreviewed_tunnel_text(bad_factor):
    first = list(STOCK_ASYMMETRIC[0])
    first[9] = bad_factor
    with pytest.raises(ValueError, match='line 1: tunnel factor requires a bounded decimal or reviewed native name'):
        _build_plan(tsv([first, STOCK_ASYMMETRIC[1]]), None)


def test_native_plan_projects_inheritance_from_selected_rows_and_a_fresh_terminal_row():
    raw = tsv([
        ('0', 'A-up', 'A-down', '', '', '90', '61', '6.25', '850', '2.5', '', '', ''),
        ('40', 'B-up', 'B-down', '', '', '71', '53', '-2.0', '500', '2.5', '', '', ''),
        ('100', 'C-up', 'C-down', '', '', '', '', '', '', '', '', '', ''),
        ('250', 'D-up', 'D-down', '', '', '', '', '', '', '', '', '', ''),
    ])
    fields = ('length_m', 'speed_up_kmh', 'speed_down_kmh', 'gradient_per_mille', 'radius_m', 'tunnel_type_raw')
    _, all_rows = _build_plan(raw, None)
    assert [tuple(edge[key] for key in fields) for edge in all_rows['edges']] == [
        (40, 90, 53, 6.25, 850.0, 10025), (60, 71, 53, -2.0, 500.0, 10025), (150, 71, None, -2.0, 0.0, 1),
    ]
    staged, subset = _build_plan(raw, [1, 3, 4])
    assert staged == raw and subset['selected_rows'] == [0, 2, 3]
    assert subset['expected_preview'][2] == {'position': '100', 'forward': 'C-up', 'reverse': 'C-down'}
    assert all(subset['rows'][2][key] is None for key in fields[1:-1])
    assert [tuple(edge[key] for key in fields) for edge in subset['edges']] == [
        (100, 90, 61, 6.25, 850.0, 10025), (150, 90, None, 6.25, 0.0, 1),
    ]


def test_native_plan_subtracts_double_precision_positions_before_rounding_the_span():
    rows = [
        ('9999999', *STOCK_ASYMMETRIC[0][1:]),
        ('9999999.25', *STOCK_ASYMMETRIC[1][1:]),
        ('10000000', *STOCK_ASYMMETRIC[2][1:]),
    ]
    _, plan = _build_plan(tsv(rows), [1, 3])
    assert plan['edges'][0]['length_m'] == 1
    with pytest.raises(ValueError, match='rounds to zero metres'):
        _build_plan(tsv(rows), [1, 2])


def test_wire_size_guard_applies_before_original_is_requested():
    _, plan = _build_plan(tsv(STOCK_ASYMMETRIC), [1, 3, 5])
    plan['seed_sha256'] = '0' * 64
    params = _checked_import_params('D:/Stage/Transrapid.txt', plan)
    assert params['selected_rows'] == [0, 2, 4]
    assert params['table_sha256'] == plan['canonical_table_sha256']
    plan['expected_preview'][0]['forward'] = '9' * (256 * 1024)
    with pytest.raises(ValueError, match='256 KiB native bridge request budget'):
        _checked_import_params('D:/Stage/Transrapid.txt', plan)


def test_native_apply_requires_explicit_fresh_destination_and_launch():
    request = {
        'seed_archive': 'D:/Source/Diamond.opentrack', 'seed_sha256': '0' * 64,
        'table_path': 'D:/Source/Transrapid.txt', 'table_sha256': '1' * 64,
    }
    assert NativeTransrapidImport.model_validate(request).preview_only
    with pytest.raises(ValidationError, match='fresh output_archive and allow_native_launch=true'):
        NativeTransrapidImport.model_validate({**request, 'preview_only': False})
    args = NativeTransrapidImport.model_validate({
        **request, 'preview_only': False, 'output_archive': 'D:/Output/Imported.opentrack',
        'allow_native_launch': True,
    })
    assert args.output_archive and args.allow_native_launch is True
