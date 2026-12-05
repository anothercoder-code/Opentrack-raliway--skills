from contextlib import contextmanager
from hashlib import sha256
from pathlib import Path
from types import SimpleNamespace

from pydantic import ValidationError
import pytest

from opentrack_ai.current_archive import route_factory, writer
from opentrack_ai.current_archive.multi_document import generate
from opentrack_ai.current_archive.zero_operations.speed_preferences import read_train_types
from opentrack_ai.errors import APIError
from opentrack_ai import runtime_simon_import_tools
from opentrack_ai.runtime_simon_import_tools import (
    NativeSimonImport,
    _PREFERENCE_CATALOGS,
    _PRE_READY_EXIT,
    _build_plan,
    _check_create_receipt,
    _checked_import_params,
    _preference_bytes,
    _selected_preview,
    _stock_session,
    _verify_saved,
)

from test_itinerary_native_edit import schematic_document


_SINGLE = b'! example\n\tgren Alpha\nspl h\n320 lh_h S,N 80,65\n0 lh_h S,N 100,90\nslut'
_WITH_MERGE = (
    b'gren Alpha\nbpl\n0 lut 0 2\n100 lut 2 -3\n200 lut -3 1\nspl h\n'
    b'50 lh_h S,N 100,90\n150 lh_h S,N 75,60\nspl v\n75 lh_s S,N 64,40\n250 lh_s S,N 95,82\n'
    b'stn AW 0 0 100 120 0 0\nslut\n'
)
_WITH_CURVES = (
    b'gren Curves\nbpl\n100 lut 0 2\n900 lut 3 -1\n500 kur 1250 -850\n'
    b'700 lut 2 3\n800 kur 17.5 600.5\nslut\n'
)
_WITH_SCALARS = (
    b'gren Scalar\nspl h\n0 lh_h A 85\n100 lh_h N 70\n190 lh_h S 90 10\n210 lh_s B 72 -10\n'
    b'300 lh_h 0 96\nspl v\n110 lh_s N 44 10\n250 lh_s A 73\n410 lh_h B 63 10\nslut\n'
)


def test_native_plan_keeps_original_bytes_except_crlf_and_sorting_only_applies_to_preview():
    staged, plan = _build_plan(_SINGLE, None)
    assert staged == _SINGLE.replace(b'\n', b'\r\n') + b'\r\n'
    assert plan['table_sha256'] == sha256(_SINGLE).hexdigest()
    assert plan['canonical_table_sha256'] == sha256(staged).hexdigest()
    assert plan['gren_names'] == ['Alpha'] and plan['selected_gren'] == 'Alpha'
    assert [row['source_line'] for row in plan['rows']] == [5, 4]
    assert plan['selected_rows'] == [0, 1] and plan['selected_source_lines'] == [5, 4]
    assert plan['expected_preview'][0] == {
        'position': '0', 'gradient': '', 'speed1': '100', 'speed2': '90',
        'reverse_speed1': '', 'reverse_speed2': '', 'station_sign': '', 'is_station': False,
    }
    assert plan['expected_edges'] == [{
        'from_source_line': 5, 'to_source_line': 4, 'length_m': 320, 'gradient_per_mille': None,
        'forward_speed_kmh': [100, 90], 'reverse_speed_kmh': None,
    }]


def test_native_plan_validates_even_unselected_grens_and_comment_format():
    with pytest.raises(ValueError, match='line 3: unsupported active record: unknown data'):
        _build_plan(b'gren Bad\nvxl\nunknown data\nslut\n' + _SINGLE, 'Alpha')
    with pytest.raises(ValueError, match='first column'):
        _build_plan(b' ' + _SINGLE, None)
    with pytest.raises(ValueError, match='Select an exact SIMON Gren'):
        _build_plan(_SINGLE + b'\ngren Next\nbpl\n0 lut 0 1\n30 lut 1 0\nslut\n', None)


@pytest.mark.parametrize(('pair', 'raw_slots', 'effective'), [
    ('70,60', ('70', '60'), [70, 60]),
    ('70,', ('70', ''), [70, 77]),
    (',60', ('', '60'), [95, 60]),
])
def test_sparse_pair_uses_prior_unselected_speed_per_slot(pair, raw_slots, effective):
    raw = ('gren Pair\nspl h\n100 lh_h S,N 100,80\n250 lh_s A,B 95,77\n'
           f'400 lh_h S,N {pair}\n700 lh_h 0 90\nslut\n').encode('ascii')
    _, plan = _build_plan(raw, None, [3, 5, 6])
    assert plan['selected_rows'] == [0, 2, 3]
    assert tuple(plan['expected_preview'][2][field] for field in ('speed1', 'speed2')) == raw_slots
    assert [(edge['length_m'], edge['forward_speed_kmh']) for edge in plan['expected_edges']] == [
        (300, [100, 80]), (300, effective),
    ]


def test_curve_preview_keeps_raw_tokens_and_selected_spans_inherit_native_radius():
    staged, plan = _build_plan(_WITH_CURVES, None, [3, 6, 4])
    assert staged == _WITH_CURVES.replace(b'\n', b'\r\n')
    assert [row['radius'] for row in plan['expected_preview']] == ['1250', '-850', '', '600.5', '1250']
    assert plan['selected_rows'] == [0, 2, 4]
    assert [(edge['length_m'], edge['radius_m']) for edge in plan['expected_edges']] == [(600, 1250), (200, -850)]
    plan['seed_sha256'] = '0' * 64
    params = _checked_import_params('D:/Stage/SIMON.txt', plan)
    assert params['expected_preview'] == plan['expected_preview']


def test_unselected_curve_gren_still_requires_radius_on_every_native_preview_row():
    _, plan = _build_plan(_WITH_CURVES + _SINGLE, 'Alpha')
    assert [row['radius'] for row in plan['expected_preview']] == ['', '']
    assert 'radius_m' not in plan['expected_edges'][0]


def test_native_plan_keeps_comma_radius_preview_and_selects_effective_spans():
    raw = _WITH_CURVES.replace(b'1250 -850', b'1250,25 -850,75')
    staged, plan = _build_plan(raw, None, [3, 6, 4])
    assert staged == raw.replace(b'\n', b'\r\n')
    assert [row['radius'] for row in plan['expected_preview']] == ['1250,25', '-850,75', '', '600.5', '1250,25']
    assert [(edge['length_m'], edge['radius_m']) for edge in plan['expected_edges']] == [(600, 1250), (200, -850)]


def test_subset_uses_the_complete_preview_profiles_and_retains_requested_line_aliases():
    staged, plan = _build_plan(_WITH_MERGE, None, [11, 12, 10])
    assert staged == _WITH_MERGE.replace(b'\n', b'\r\n')
    assert [row['position_m'] for row in plan['rows']] == [0, 50, 75, 100, 150, 200, 250]
    assert plan['rows'][3]['source_lines'] == [4, 12]
    assert plan['selected_rows'] == [2, 3, 6]
    assert plan['selected_source_lines'] == [10, 12, 11]
    assert [row['source_line'] for row in _selected_preview(plan) if row['is_station']] == [12]
    assert plan['expected_edges'] == [
        {'from_source_line': 10, 'to_source_line': 12, 'length_m': 25, 'gradient_per_mille': 2,
         'forward_speed_kmh': [100, 90], 'reverse_speed_kmh': [95, 82]},
        {'from_source_line': 12, 'to_source_line': 11, 'length_m': 150, 'gradient_per_mille': -3,
         'forward_speed_kmh': [100, 90], 'reverse_speed_kmh': [95, 82]},
    ]
    _, alias = _build_plan(_WITH_MERGE, None, [10, 4, 11])
    assert alias['selected_rows'] == plan['selected_rows']
    assert alias['selected_source_lines'] == [10, 4, 11]
    plan['seed_sha256'] = '0' * 64
    rpc = _checked_import_params('D:/Stage/SIMON.txt', plan)
    assert rpc['selected_rows'] == [2, 3, 6]
    assert len(rpc['expected_preview']) == 7


def test_skipped_merged_station_is_absent_and_reverse_comes_from_span_before_selected_end():
    _, plan = _build_plan(_WITH_MERGE, None, [3, 11])
    assert plan['expected_edges'] == [{
        'from_source_line': 3, 'to_source_line': 11, 'length_m': 250, 'gradient_per_mille': 2,
        'forward_speed_kmh': None, 'reverse_speed_kmh': [95, 82],
    }]
    assert plan['rows'][3]['is_station'] and not any(row['is_station'] for row in _selected_preview(plan))


def test_scalar_speed_slots_merge_and_project_through_selected_rows():
    _, plan = _build_plan(_WITH_SCALARS, None, [3, 6, 7, 11])
    assert [row['position'] for row in plan['expected_preview']] == ['0', '100', '200', '250', '300', '400']
    assert [row.get('source_lines') for row in plan['rows']] == [None, [4, 9], [5, 6], None, None, None]
    assert [(row['speed1'], row['speed2'], row['reverse_speed1'], row['reverse_speed2'])
            for row in plan['expected_preview']] == [
                ('85', '', '', ''), ('', '70', '', '44'), ('90', '72', '', ''),
                ('', '', '73', ''), ('96', '96', '', ''), ('', '', '', '63'),
            ]
    assert plan['selected_rows'] == [0, 2, 4, 5]
    assert [(edge['length_m'], edge['forward_speed_kmh'], edge['reverse_speed_kmh'])
            for edge in plan['expected_edges']] == [
                (200, [85, None], [73, 63]), (100, [90, 72], [73, 63]), (100, [96, 96], [None, 63]),
            ]
    plan['seed_sha256'] = '0' * 64
    assert _checked_import_params('D:/Stage/SIMON.txt', plan)['expected_preview'] == plan['expected_preview']


@pytest.mark.parametrize('second_category', [False, True])
def test_saved_speed_verification_checks_specified_slots_only(second_category):
    layout = generate.spec()
    edge = layout['edges'][0]
    edge['equal_speed'] = False
    if second_category:
        edge['speeds'].append({'train_type': '1', 'speed12_kmh': 65, 'speed21_kmh': 70})
    candidate, end_ids = schematic_document(layout, [])
    root, version = writer.load_next_compatible(candidate)
    _, models = route_factory.document(root)
    edge_id, = [key for key, model in models.items() if writer.kind(model) == 'OTEdgeModel']
    delta = {'direction_end_pairs': list(end_ids.values()), 'native_edges': [{'id': edge_id}],
             'new_graphic_ids': list(models)}
    writer.set_elements(root.contents[2].value, [])
    seed = writer.dump_verified(root, version)
    profile = {'forward_speed_kmh': [None, 65] if second_category else [80, None],
               'reverse_speed_kmh': [80, None]}
    plan = {'expected_edges': [profile], 'train_types': None, 'expected_stations': [
        {'source_line': line, 'station_sign': '', 'catalog_station_sign': None} for line in (3, 5)
    ]}
    saved = _verify_saved(seed, candidate, delta, plan)
    assert len(saved['saved_speed_tables'][edge_id]) == (2 if second_category else 1)
    profile['forward_speed_kmh'] = [None, 66]
    with pytest.raises(ValueError, match='speed12 category 1 differs' if second_category
                       else 'lacks the reviewed speed-category key 1'):
        _verify_saved(seed, candidate, delta, plan)


@pytest.mark.parametrize(('selection', 'diagnostic'), [
    ([4, 12], 'source lines 4 and 12 select the same preview row'),
    ([4, 4], 'source lines 4 and 4 select the same preview row'),
    ([2, 12], 'source line 2 is outside the selected Gren data'),
    ([False, 12], 'source line False is outside the selected Gren data'),
    ([12], 'Select at least two SIMON data lines'),
])
def test_selection_rejects_nondata_ids_and_duplicate_merged_aliases(selection, diagnostic):
    with pytest.raises(ValueError, match=diagnostic):
        _build_plan(_WITH_MERGE, None, selection)


def test_skipped_span_rounds_the_full_native_position_delta():
    raw = b'gren Alpha\nbpl\n-8388608 lut 0 2\n0 lut 2 3\n8388609 lut 3 4\nslut\n'
    _, plan = _build_plan(raw, None, [3, 5])
    assert plan['expected_edges'][0]['length_m'] == 16777216


@pytest.mark.parametrize('multiple', [False, True])
def test_contract_requires_correct_single_or_multiple_gren_selection(multiple):
    source = _SINGLE if not multiple else b'gren Other\nbpl\n0 lut 0 1\n30 lut 1 0\nslut\n' + _SINGLE
    _, plan = _build_plan(source, 'Alpha')
    plan['seed_sha256'] = '0' * 64
    params = _checked_import_params('D:/Stage/SIMON.txt', plan)
    assert params['gren_names'] == (['Other', 'Alpha'] if multiple else ['Alpha'])
    assert params['expected_preview'] == plan['expected_preview']
    assert 'selected_rows' not in params
    native = {
        'status': 'created', 'native_format': 3, 'input_sha256': plan['canonical_table_sha256'],
        'gren_name': 'Alpha', 'gren_index': int(multiple), 'native_preview': params['expected_preview'],
        'preview_rows': 2, 'selected_count': 2, 'selected_rows': [0, 1],
        'gren_modal_seen': multiple, 'gren_menu_verified': multiple,
        'gren_modal_callback': 2 if multiple else 0,
    }
    native.update(dict.fromkeys((
        'preview_verified', 'worksheet_disk_unchanged', 'native_panel_response_verified',
        'panel_hook_restored', 'modal_dispatch_restored', 'gren_modal_closed', 'gren_verified',
        'import_panel_closed', 'import_directory_preserved', 'process_directory_preserved',
        'create_invoked', 'create_returned',
    ), True))
    _check_create_receipt(native, plan)
    with pytest.raises(APIError) as conflict:
        _check_create_receipt({**native, 'gren_modal_seen': not multiple}, plan)
    assert conflict.value.code == 'NATIVE_SIMON_CREATE_UNVERIFIED'
    with pytest.raises(APIError):
        _check_create_receipt({**native, 'selected_count': 1}, plan)
    with pytest.raises(APIError):
        _check_create_receipt({**native, 'selected_rows': [1, 0]}, plan)


def test_request_budget_includes_all_gren_names():
    branches = [
        f'gren Branch{i:03}' + 'X' * 990 + '\nbpl\n0 lut 0 1\n20 lut 1 0\nslut\n'
        for i in range(300)
    ]
    raw = _SINGLE + b'\n' + ''.join(branches).encode('ascii')
    _, plan = _build_plan(raw, 'Alpha')
    plan['seed_sha256'] = '0' * 64
    with pytest.raises(ValueError, match='256 KiB native bridge request budget'):
        _checked_import_params('D:/Stage/SIMON.txt', plan)


def test_speed_categories_use_the_existing_staged_preferences_format():
    files = {family: (Path(f'D:/Source/input.{family}'), b'catalog') for family in _PREFERENCE_CATALOGS}
    prefs = _preference_bytes(Path('D:/Stage/Catalogs'), files, ['Project S', 'Project N'])
    assert read_train_types(prefs) == ['Project S', 'Project N']
    for family, key in _PREFERENCE_CATALOGS.items():
        assert f'{key}#{Path(f"D:/Stage/Catalogs/input.{family}")}#'.encode('ascii') in prefs
    with pytest.raises(ValueError, match='duplicate train type'):
        _preference_bytes(Path('D:/Stage/Catalogs'), files, ['Project S', 'Project s'])


def test_apply_requires_an_explicit_fresh_destination_and_launch():
    request = {
        'seed_archive': 'D:/Source/Diamond.opentrack', 'seed_sha256': '0' * 64,
        'table_path': 'D:/Source/SIMON.txt', 'table_sha256': '1' * 64,
    }
    assert NativeSimonImport.model_validate(request).preview_only
    with pytest.raises(ValidationError, match='fresh output_archive and allow_native_launch=true'):
        NativeSimonImport.model_validate({**request, 'preview_only': False})
    args = NativeSimonImport.model_validate({
        **request, 'preview_only': False, 'output_archive': 'D:/Output/Imported.opentrack',
        'allow_native_launch': True,
    })
    assert args.output_archive and args.allow_native_launch is True


class _BridgeError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code, self.message = code, message


def _fake_bridge(failures, events):
    @contextmanager
    def open_session(*args, **kwargs):
        events.append('enter')
        if failures:
            raise failures.pop(0)
        try:
            yield 'client'
        finally:
            events.append('exit')

    return SimpleNamespace(RuntimeBridgeSession=open_session, BridgeError=_BridgeError)


def test_retries_exact_pre_ready_exit_once_without_retrying_session_body(monkeypatch):
    monkeypatch.setattr(runtime_simon_import_tools.native_execution, 'process_is_open', lambda: False)
    events = []
    start_failure = _BridgeError('LAUNCH_FAILED', _PRE_READY_EXIT)
    body_failure = _BridgeError('LAUNCH_FAILED', _PRE_READY_EXIT)
    bridge = _fake_bridge([start_failure], events)
    with pytest.raises(_BridgeError) as raised:
        with _stock_session(bridge, 'launcher', 'stock', 'root') as client:
            assert client == 'client'
            raise body_failure
    assert raised.value is body_failure
    assert events == ['enter', 'enter', 'exit']


@pytest.mark.parametrize(('message', 'process_open', 'attempts'), [
    (_PRE_READY_EXIT, False, 2),
    (_PRE_READY_EXIT, True, 1),
    ('Child OpenTrack.exe exited before GUI queue init (exit_code=0x0000dead).', False, 1),
])
def test_start_retry_is_bounded_and_excludes_other_launcher_failures(message, process_open, attempts, monkeypatch):
    monkeypatch.setattr(runtime_simon_import_tools.native_execution, 'process_is_open', lambda: process_open)
    events = []
    bridge = _fake_bridge([_BridgeError('LAUNCH_FAILED', message) for _ in range(2)], events)
    with pytest.raises(_BridgeError, match='0x0000dead'):
        with _stock_session(bridge, 'launcher', 'stock', 'root'):
            pytest.fail('A failed startup must not enter the session body')
    assert events == ['enter'] * attempts
