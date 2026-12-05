import hashlib
from types import SimpleNamespace

import pytest
from pydantic import ValidationError

from opentrack_ai.current_archive import catalogs, course_factories, writer
from opentrack_ai.current_archive.native_connections import record
from opentrack_ai.current_archive.operating_plan_edit import text
from opentrack_ai.current_archive.protim_pif_filter import (
    ChangeSelection, FilterProtimPIF, ProtimPIFFilterTools, produce_filtered_pif,
)
from opentrack_ai.current_archive.protim_pif_timetable import ImportProtimPIF, import_pif, parse_pif
from test_operating_plan_edit import sample


def pif(*rows):
    return ('\r\n'.join('\t'.join(row) for row in rows) + '\r\n').encode('ascii')


def move(origin, destination, departure, arrival, marker='0', *, action='', record_id=''):
    return 'TMV', action, record_id, origin, destination, '', departure, arrival, marker


HEADER = ('PIF', '1')
COURSE = ('THD', '', '', 'PIF804')
TRAILER = ('PIT', '')


def request(**overrides):
    return SimpleNamespace(**({'course_by_pif_id': {'PIF804': 'A01'}, 'station_by_pif_sign': {},
                               'endpoint_clocks': 'preserve', 'mirror_passage_arrivals_for_run': False,
                               'source_encoding': 'windows-1252'} | overrides))


def three_stations():
    plan = sample()
    plan.insert_timetable_row({'course_id': 'A01', 'index': 1, 'template_course_id': 'A01',
        'template_index': 1, 'station_sign': 'RDG', 'fields': {'arrival': '23:37:00', 'departure': '23:39:00',
        'arrival_day_offset': 0, 'departure_day_offset': 0, 'stop_at_station': True, 'dwell_s': 120,
        'timing_station': True, 'track_id': '9'}})
    return plan


def test_imports_extended_hours_stop_fields_and_preserves_flow_dependencies():
    plan = three_stations()
    source = pif(HEADER, ('LOC', 'station inventory supplemental'), COURSE, move('EA', 'PIF-RDG', '23:58', '24:02:10'),
                 ('TSP', '', '', 'PIF-RDG'), move('PIF-RDG', 'WB', '24:06:10', '24:11'), TRAILER)
    before = writer.fingerprint(plan.row('A02', 0))
    previous_link = record(catalogs.array(plan.row('A01', 0).contents[9].value)[0])
    evidence = import_pif(plan, *parse_pif(source), request(station_by_pif_sign={'PIF-RDG': 'RDG'}))
    plan.validate()
    rows = course_factories.timetable(writer.load(writer.dump_verified(plan.table))[0])
    first, middle, last = (rows[f'A01#{i}'] for i in range(3))
    assert (text(first, 6), text(first, 7), first.contents[10].value) == ('HH:MM:SS', '23:58:00', 2)
    assert (text(middle, 6), text(middle, 7), text(middle, 8), text(middle, 18)) == ('00:02:10', '00:06:10', '240', '9')
    assert middle.contents[15].values == [1, 1, 0, 0] and middle.contents[10].value == 3
    assert (text(last, 6), text(last, 7), last.contents[10].value) == ('00:11:00', 'HH:MM:SS', 3)
    assert evidence['source_record_counts'] == {'LOC': 1, 'THD': 1, 'TMV': 2, 'TSP': 1, 'PIT': 1}
    assert evidence['assembly']['PIF804']['visits'][1]['stop_marker_line'] == 5
    assert record(catalogs.array(first.contents[9].value)[0]) == previous_link
    assert writer.fingerprint(rows['A02#0']) == before


def test_explicit_clock_mirroring_keeps_pass_native_stop_false():
    plan = three_stations()
    source = pif(HEADER, COURSE, move('EA', 'RDG', '23:30', '23:35'), ('TSP', '', '', 'RDG'),
                 move('RDG', 'WB', '23:36', '23:40', marker='1'), TRAILER)
    evidence = import_pif(plan, *parse_pif(source), request(endpoint_clocks='mirror_for_run',
                                                          mirror_passage_arrivals_for_run=True))
    plan.validate()
    first, middle, last = evidence['assembly']['PIF804']['visits']
    assert first['mirrored_endpoint_clock'] == 'arrival' and last['mirrored_endpoint_clock'] == 'departure'
    assert middle['arrival'] == middle['departure'] == '23:36:00'
    assert middle['mirrored_passage_arrival'] and not middle['stop_at_station'] and middle['dwell_s'] == 0


def test_thd_closes_previous_course_and_pit_closes_final_course():
    source = pif(HEADER, COURSE, move('EA', 'WB', '23:40', '23:50'), ('THD', '', '', 'PIF805'),
                 move('WB', 'EA', '23:51', '23:55'), TRAILER)
    visits, _, _ = parse_pif(source)
    assert [(row.station, row.stop) for row in visits['PIF804']] == [('EA', False), ('WB', True)]
    assert [(row.station, row.stop) for row in visits['PIF805']] == [('WB', False), ('EA', True)]


def patterned_header(pattern, course='PIF804'):
    return 'THD', 'field2', 'field3', course, '', 'field5', 'field6', 'field7', pattern


def test_filters_extended_header_clocks_in_both_native_layouts():
    from opentrack_ai.current_archive.protim_pif_filter import ChangeSelection, produce_filtered_pif

    first = (*patterned_header('YNYNYNN'), 'aux', 'aux', '23:58:00', 'aux', '24:11:00')
    second = (*patterned_header('YNYNYNN', 'PIF805'), 'aux', 'aux', 'aux', '23:40:00', 'aux', '24:11:00')
    records = pif(HEADER, first, move('EA', 'WB', '23:58', '24:11', action='A', record_id='1'),
                  second, move('EA', 'WB', '23:40', '24:11', action='A', record_id='1'), TRAILER)
    args = SimpleNamespace(source_encoding='windows-1252', selection=[ChangeSelection(
        action='include', week_pattern='Y', station_signs=['EA'],
        departure={'comparison': 'ge', 'clock': '23:55'}, arrival={'comparison': 'le', 'clock': '24:12'})])
    filtered, evidence = produce_filtered_pif(records, args)
    assert evidence['retained_headers'] == [dict(thd_line=2, course_id='PIF804', week_pattern='YNYNYNN',
                                                 start_s=86280, end_s=87060)]
    assert list(parse_pif(filtered)[0]) == ['PIF804']


def test_filters_fixed_column_clocks_and_operating_dates_without_collapsing_empty_fields():
    from opentrack_ai.current_archive.protim_pif_filter import ChangeSelection, produce_filtered_pif

    header = ('PIF', '001', 'Planner', 'TO', '10-12-2022 00:00:00', '16-12-2022 00:00:00',
              'I', 'B', '09-12-2022 15:00:00', '0')
    chosen = ('THD', 'A', 'TO', 'PIF804', '', '0', '12-12-2022 00:00:00', 'NNYYYNN', '', '',
              'EA', '09:00:00', 'WB', '09:49:00', 'BI')
    other = ('THD', 'A', 'TO', 'PIF804', '', '0', '10-12-2022 00:00:00', 'YYNNNNN', '', '',
             'EA', '09:20:00', 'WB', '09:50:00', 'BI')
    chosen_move = move('EA', 'WB', '09:00:00', '09:49:00', action='A', record_id='1')
    source = pif(header, chosen, chosen_move, other,
                 move('EA', 'WB', '09:20:00', '09:50:00', action='A', record_id='1'), TRAILER)
    args = SimpleNamespace(source_encoding='windows-1252', selection=[ChangeSelection(
        action='include', operating_date='2022-12-12', station_signs=['EA'], course_ids=['PIF804'],
        departure={'comparison': 'ge', 'clock': '09:00'}, arrival={'comparison': 'lt', 'clock': '10:00'})])
    filtered, evidence = produce_filtered_pif(source, args)
    assert filtered == pif(header, chosen, chosen_move, ('PIT', 'THD', '1', '0', '0', 'TMV', '1', '0', '0'))
    assert evidence['retained_headers'] == [dict(thd_line=2, course_id='PIF804', start_s=32400, end_s=35340,
        calendar=dict(start_date='2022-12-10', end_date='2022-12-16', operating_day_count=3),
        bid_offer_status='BI', train_layer='base')]
    assert list(parse_pif(filtered)[0]) == ['PIF804']
    with pytest.raises(ValueError, match='Filter by operating_date'):
        parse_pif(filtered, thd_week_pattern='Y')
    args.selection = [ChangeSelection(action='include', operating_date='2022-12-16')]
    assert produce_filtered_pif(source, args)[1]['retained_course_variants'] == 0
    with pytest.raises(ValueError, match='invalid dated operating calendar'):
        produce_filtered_pif(source.replace(b'NNYYYNN', b'NNYYNN'), args)


def test_preserves_cancelled_records_in_exchange_but_rejects_active_timetable_import():
    from opentrack_ai.current_archive.protim_pif_filter import ChangeSelection, produce_filtered_pif

    header = ('PIF', '001', 'Planner', 'TO', '10-12-2022 00:00:00', '16-12-2022 00:00:00',
              'I', 'B', '09-12-2022 15:00:00', '0')
    cancelled = ('THD', 'A', 'TO', 'PIF804', '', '0', '12-12-2022 00:00:00', 'NNYYYNN', '', '',
                 'EA', '09:00:00', 'WB', '09:49:00', 'CA')
    regular = cancelled[:3] + ('PIF805',) + cancelled[4:-1] + ('BI',)
    movement = move('EA', 'WB', '09:00:00', '09:49:00', action='A', record_id='1')
    source = pif(header, cancelled, movement, regular, movement, TRAILER)
    args = SimpleNamespace(source_encoding='windows-1252', selection=[ChangeSelection(
        action='include', operating_date='2022-12-12', course_ids=['PIF804'])])
    filtered, evidence = produce_filtered_pif(source, args)
    assert filtered == pif(header, cancelled, movement, ('PIT', 'THD', '1', '0', '0', 'TMV', '1', '0', '0'))
    assert evidence['retained_headers'][0]['bid_offer_status'] == 'CA'
    with pytest.raises(ValueError, match=r'PIF804.*cancelled \(CA\)'):
        parse_pif(filtered, selected_sources={'PIF804'})
    assert 'PIF805' in parse_pif(source, selected_sources={'PIF805'})[0]


def dated_pif_header():
    return ('PIF', '001', 'Planner', 'TO', '10-12-2022 00:00:00', '16-12-2022 00:00:00',
            'I', 'B', '09-12-2022 15:00:00', '0')


def dated_course(course='PIF804', *, status='BI', action='A', layer='0', initial='12-12-2022 00:00:00',
                 calendar='NNYYYNN', departure='09:00:00', arrival='09:49:00'):
    return ('THD', action, 'TO', course, '', layer, initial, calendar, '', '', 'EA', departure, 'WB', arrival, status)


def legacy_selection(source, *, selection=None, **options):
    return FilterProtimPIF(
        source={'path': 'OTProjects/Source.pif', 'sha256': hashlib.sha256(source).hexdigest()},
        selection=selection if selection is not None else [{'action': 'include', 'operating_date': '2022-12-12'}],
        legacy_timetable_output=True, **options,
    )


def test_filters_bid_offer_status_explicitly_without_changing_cancellation_rules():
    journey = move('EA', 'WB', '09:00:00', '09:49:00', action='A', record_id='1')
    source = pif(dated_pif_header(), dated_course(), journey,
                 dated_course('PIF805', status='CA'), journey, TRAILER)
    day = {'action': 'include', 'operating_date': '2022-12-12', 'station_signs': ['EA']}
    status_args = legacy_selection(source, selection=[{**day, 'bid_offer_status': 'BI'}])
    chosen_args = legacy_selection(source, selection=[{**day, 'course_ids': ['PIF804']}])
    by_status, result = produce_filtered_pif(source, status_args)
    by_id, _ = produce_filtered_pif(source, chosen_args)
    assert by_status == by_id
    assert [(row['course_id'], row['bid_offer_status']) for row in result['retained_headers']] == [('PIF804', 'BI')]

    all_args = legacy_selection(source, selection=[day])
    cancelled_args = legacy_selection(source, selection=[{**day, 'bid_offer_status': 'CA'}])
    for args in (all_args, cancelled_args):
        with pytest.raises(ValueError, match=r"PIF Course 'PIF805' is cancelled \(CA\)"):
            produce_filtered_pif(source, args)
    _, default_report = produce_filtered_pif(source, all_args.model_copy(update={'legacy_timetable_output': False}))
    cancelled, cancelled_report = produce_filtered_pif(
        source, cancelled_args.model_copy(update={'legacy_timetable_output': False}),
    )
    assert default_report['retained_course_variants'] == 2
    assert [row['bid_offer_status'] for row in cancelled_report['retained_headers']] == ['CA']
    assert pif(dated_course('PIF805', status='CA'), journey) in cancelled


@pytest.mark.parametrize(('status', 'source_line'), [('OV', 4), ('XX', 6)])
def test_saves_exact_status_variant_of_dated_exchange(tmp_path, status, source_line):
    # Selected THD fields come from Network Rail TTP2320, Appendix B, page 4.
    # The envelope, competing variants and reduced single-leg body are synthetic.
    header = ('PIF', '001', 'Fixture', 'DH', '11-02-2024 00:00:00', '17-02-2024 00:00:00',
              'S', 'B', '10-02-2024 00:00:00', '0')
    course = ('THD', 'A', 'DH', '6A90DA', '', '1', '11-02-2024 00:00:00', 'YNNNNNN', 'DH6A90', 'H12001',
              'WSTBRUY', '21:22:00', 'STHATC', '23:58:00')
    movement = move('WSTBRUY', 'STHATC', '21:22:00', '23:58:00', action='A', record_id='1')
    source = pif(header, (*course, 'BI'), movement, (*course, 'OV'), movement, (*course, 'XX'), movement, TRAILER)
    project = tmp_path / 'OTProjects'
    project.mkdir()
    original, target = project / 'Source.pif', project / 'Filtered.pif'
    original.write_bytes(source)
    args = FilterProtimPIF(
        source={'path': 'OTProjects/Source.pif', 'sha256': hashlib.sha256(source).hexdigest()},
        selection=[{'action': 'include', 'operating_date': '2024-02-11', 'course_ids': ['6A90DA'],
                    'bid_offer_status': status}],
        preview_only=False, target_path='OTProjects/Filtered.pif',
    )
    report = ProtimPIFFilterTools(tmp_path).filter_pif(args)
    assert original.read_bytes() == source
    assert target.read_bytes() == pif(header, (*course, status), movement,
                                      ('PIT', 'THD', '1', '0', '0', 'TMV', '1', '0', '0'))
    assert report['retained_headers'] == [dict(
        thd_line=source_line, course_id='6A90DA', start_s=76920, end_s=86280, bid_offer_status=status,
        train_layer='overlay',
        calendar=dict(start_date='2024-02-11', end_date='2024-02-17', operating_day_count=1),
    )]
    with pytest.raises(ValueError, match=f"unsupported bid/offer status '{status}'"):
        produce_filtered_pif(source, args.model_copy(update={'legacy_timetable_output': True}))


@pytest.mark.parametrize('invalid', ['ov', ' O', 'A1', 'ÅV', 'OV\n', 'O', 'OVX', 1])
def test_dated_exchange_status_filter_requires_two_ascii_capitals(invalid):
    with pytest.raises(ValidationError, match='bid_offer_status'):
        ChangeSelection(action='include', bid_offer_status=invalid)


def test_dated_train_layers_preserve_source_and_allow_explicit_overlap_selection():
    base = dated_course(status='AG')
    overlay = dated_course(status='AG', layer='1', initial='13-12-2022 00:00:00', calendar='NNNYNNN',
                           departure='09:30:00', arrival='10:19:00')
    base_run = move('EA', 'WB', '09:00:00', '09:49:00', action='A', record_id='1')
    overlay_run = move('EA', 'WB', '09:30:00', '10:19:00', action='A', record_id='1')
    source = pif(dated_pif_header(), base, base_run, overlay, overlay_run, TRAILER)
    day = {'action': 'include', 'operating_date': '2022-12-13', 'course_ids': ['PIF804'], 'bid_offer_status': 'AG'}
    request = legacy_selection(source, selection=[day])
    with pytest.raises(ValueError, match='needs unique Course IDs'):
        produce_filtered_pif(source, request)
    original, report = produce_filtered_pif(source, request.model_copy(update={'legacy_timetable_output': False}))
    assert [row['train_layer'] for row in report['retained_headers']] == ['base', 'overlay']
    assert original == pif(dated_pif_header(), base, base_run, overlay, overlay_run,
                           ('PIT', 'THD', '2', '0', '0', 'TMV', '2', '0', '0'))
    for layer, header, movement, clocks in (
            ('base', base, base_run, (32400, 35340)), ('overlay', overlay, overlay_run, (34200, 37140))):
        request = legacy_selection(source, selection=[{**day, 'train_layer': layer}])
        filtered, _ = produce_filtered_pif(source, request.model_copy(update={'legacy_timetable_output': False}))
        assert filtered == pif(dated_pif_header(), header, movement, ('PIT', 'THD', '1', '0', '0', 'TMV', '1', '0', '0'))
        output, report = produce_filtered_pif(source, request)
        assert report['retained_headers'][0]['train_layer'] == layer
        first, last = parse_pif(output)[0]['PIF804']
        assert (first.departure, last.arrival) == clocks

    previous_day = {**day, 'operating_date': '2022-12-12'}
    _, report = produce_filtered_pif(source, legacy_selection(source, selection=[previous_day]))
    assert [row['train_layer'] for row in report['retained_headers']] == ['base']
    with pytest.raises(ValueError, match='No PIF Courses'):
        produce_filtered_pif(source, legacy_selection(source, selection=[{**previous_day, 'train_layer': 'overlay'}]))


def test_train_layer_filter_requires_a_dated_train_header():
    args = SimpleNamespace(source_encoding='windows-1252', selection=[ChangeSelection(action='include', train_layer='base')])
    source = pif(HEADER, patterned_header('YNYNYNN'), move('EA', 'WB', '09:00', '09:49'), TRAILER)
    with pytest.raises(ValueError, match='needs a dated calendar for train_layer'):
        produce_filtered_pif(source, args)


@pytest.mark.parametrize('status', ['BA', 'AG'])
def test_legacy_timetable_converts_base_and_agreed_courses_without_changing_the_schedule(status):
    journey = (
        move('EA', 'RDG', '09:00:00', '09:20:00', action='A', record_id='1'),
        ('TSP', 'A', '2', 'RDG'),
        move('RDG', 'WB', '09:21:00', '09:49:00', action='A', record_id='3'),
    )
    bid = pif(dated_pif_header(), dated_course(status='BI'), *journey, TRAILER)
    variant = pif(dated_pif_header(), dated_course(status=status), *journey, TRAILER)
    baseline, _ = produce_filtered_pif(bid, legacy_selection(bid))
    selection = [{'action': 'include', 'operating_date': '2022-12-12', 'bid_offer_status': status}]
    converted, receipt = produce_filtered_pif(variant, legacy_selection(variant, selection=selection))
    assert converted == baseline
    assert receipt['retained_headers'][0]['bid_offer_status'] == status
    assert receipt['legacy_schedule_verified']

    incomplete = pif(dated_pif_header(), dated_course(status=status), *journey[:2], TRAILER)
    with pytest.raises(ValueError, match='THD endpoints or clocks differ'):
        produce_filtered_pif(incomplete, legacy_selection(incomplete, selection=selection))


def test_legacy_timetable_filter_writes_source_clocks_exact_stop_marker_and_unique_courses(tmp_path):
    first = (
        dated_course(), move('EA', 'RDG', '09:00:00', '09:20:00', action='A', record_id='1'),
        ('TSP', 'A', '2', 'RDG'), ('TSP', 'A', '3', 'RDG'),
        ('TMV', 'A', '4', 'RDG', 'WB', 'C', '09:21:00', '09:49:00', '0', '-1', '+00\'00'),
    )
    second = (
        dated_course('PIF805'), move('EA', 'RDG', '09:00:00', '09:10:00', action='A', record_id='1'),
        move('RDG', 'WB', '09:10:00', '09:49:00', action='A', record_id='2'),
    )
    source = pif(dated_pif_header(), *first, *second, TRAILER)
    project = tmp_path / 'OTProjects'
    project.mkdir()
    target, original = project / 'Legacy.pif', project / 'Source.pif'
    original.write_bytes(source)
    args = legacy_selection(source, preview_only=False, target_path=target.relative_to(tmp_path).as_posix())
    report = ProtimPIFFilterTools(tmp_path).filter_pif(args)
    converted = target.read_bytes()
    assert original.read_bytes() == source
    assert report['source_unchanged'] and report['legacy_schedule_verified']
    assert report['legacy_pass_markers_normalized'] == 1
    assert report['operating_date'] == '2022-12-12'
    assert report['retained_record_counts'] == {'PIF': 1, 'THD': 2, 'TMV': 4, 'TSP': 1, 'PIT': 1}
    assert converted.startswith(b'PIF\t1\t\r\n')
    assert converted.count(b'TSP\t') == 2  # Record and PIT field.
    assert b'TSP\tA\t3\tRDG\t\r\n' in converted and b'TSP\tA\t2\tRDG' not in converted
    assert b'TMV\tA\t1\tEA\tRDG\t0\t09:00:00\t09:20:00\t0\t\r\n' in converted
    assert b'TMV\tA\t4\tRDG\tWB\tC\t09:21:00\t09:49:00\t0\t\r\n' in converted
    assert b'TMV\tA\t2\tRDG\tWB\t0\t09:10:00\t09:49:00\t-1\t\r\n' in converted
    assert converted.endswith(b'PIT\tTHD\t2\t0\t0\tTSP\t1\t0\t0\tTMV\t4\t0\t0\r\n')
    schedules, _, _ = parse_pif(converted)
    assert list(schedules) == ['PIF804', 'PIF805']
    assert [(visit.station, visit.arrival, visit.departure, visit.stop) for visit in schedules['PIF804']] == [
        ('EA', None, 32400, False), ('RDG', 33600, 33660, True), ('WB', 35340, None, True),
    ]
    assert not schedules['PIF805'][1].stop


@pytest.mark.parametrize(('selection', 'status', 'header_action', 'move_action', 'marker', 'error'), [
    ([{'action': 'include'}], 'BI', 'A', 'A', '0', 'single explicit operating_date'),
    ([{'action': 'include', 'operating_date': '2022-12-12'},
      {'action': 'include', 'operating_date': '2022-12-13'}], 'BI', 'A', 'A', '0', 'single explicit operating_date'),
    ([{'action': 'include', 'operating_date': '2022-12-16'}], 'BI', 'A', 'A', '0', 'No PIF Courses'),
    (None, 'CA', 'A', 'A', '0', r'cancelled \(CA\)'),
    (None, 'XX', 'A', 'A', '0', 'unsupported bid/offer status'),
    (None, 'BI', 'C', 'A', '0', 'THD action'),
    (None, 'BI', 'A', 'D', '0', 'TMV action or fields'),
    (None, 'BI', 'A', 'A', '1', 'TMV station, clock or stop fields'),
])
def test_legacy_timetable_filter_rejects_unreviewed_dates_statuses_and_movements(
        selection, status, header_action, move_action, marker, error):
    source = pif(dated_pif_header(), dated_course(status=status, action=header_action),
                 move('EA', 'WB', '09:00:00', '09:49:00', marker, action=move_action, record_id='1'), TRAILER)
    with pytest.raises(ValueError, match=error):
        produce_filtered_pif(source, legacy_selection(source, selection=selection))


@pytest.mark.parametrize(('needle', 'replacement', 'error'), [
    (b'\tPIF804\t', b'\tPIF8040\t', 'six-character ASCII Train ID'),
    (b'\tPIF804\t', b'\tPIF80\t', 'six-character ASCII Train ID'),
    (b'\tEA\tWB\t', b'\tORIGIN99\tWB\t', 'ASCII TIPLOC'),
    (b'\tEA\tWB\t', b'\tEA\tDESTIN99\t', 'ASCII destination TIPLOC'),
    (b'\tEA\tWB\t', b'\tEA\tWB\tMAIN', 'ASCII running line code'),
    (b'\tEA\tWB\t', b'\tEA\tWB\t\xc9', 'ASCII running line code'),
    (b'TMV\tA\t1\t', b'TMV\tA\t1234\t', 'Journey Leg Ordinal'),
    (b'TMV\tA\t1\t', b'TMV\tA\t1A\t', 'Journey Leg Ordinal'),
    (b'TSP\tA\t2\t', b'TSP\tD\t2\t', 'TSP action or fields'),
    (b'\tEA\t09:00:00', b'\tXX\t09:00:00', 'THD endpoints or clocks differ'),
    (b'\tWB\t09:49:00', b'\tWB\t09:49:01', 'THD endpoints or clocks differ'),
])
def test_legacy_timetable_filter_checks_stock_field_widths_and_ascii(needle, replacement, error):
    source = pif(dated_pif_header(), dated_course(), ('TSP', 'A', '2', 'EA'),
                 move('EA', 'WB', '09:00:00', '09:49:00', action='A', record_id='1'), TRAILER)
    source = source.replace(needle, replacement)
    with pytest.raises(ValueError, match=error):
        produce_filtered_pif(source, legacy_selection(source))


@pytest.mark.parametrize(('first_status', 'second_status'), [('BI', 'BI'), ('BA', 'AG'), ('BA', 'OV'), ('AG', 'CA')])
def test_legacy_timetable_rejects_duplicate_selected_courses(first_status, second_status):
    first = (dated_course(status=first_status), move('EA', 'RDG', '09:00:00', '09:20:00', action='A', record_id='1'),
             ('TSP', 'A', '2', 'RDG'), move('RDG', 'WB', '09:21:00', '09:49:00', action='A', record_id='3'))
    second = (move('EA', 'RDG', '09:00:00', '09:10:00', action='A', record_id='1'),
              move('RDG', 'WB', '09:10:00', '09:49:00', action='A', record_id='2'))
    source = pif(dated_pif_header(), *first, dated_course(status=second_status), *second, TRAILER)
    with pytest.raises(ValueError, match='unique Course IDs'):
        produce_filtered_pif(source, legacy_selection(source))


def test_stop_markers_are_consumed_by_the_next_movement_and_stay_within_the_course():
    source = pif(
        HEADER, COURSE, ('TSP', 'A', '1', 'RDG'),
        move('EA', 'RDG', '09:00:00', '09:10:00'), move('RDG', 'WB', '09:10:00', '09:20:00'),
        move('WB', 'RDG', '09:20:00', '09:30:00'), ('TSP', 'A', '5', 'RDG'),
        move('RDG', 'WB', '09:31:00', '09:40:00'), move('WB', 'RDG', '09:40:00', '09:45:00'),
        move('RDG', 'EA', '09:45:00', '09:49:00'), ('TSP', 'A', '9', 'RDG'),
        ('THD', '', '', 'PIF805'), move('EA', 'RDG', '10:00:00', '10:10:00'),
        move('RDG', 'WB', '10:10:00', '10:20:00'), TRAILER,
    )
    schedules, _, _ = parse_pif(source)
    reading = [visit for visit in schedules['PIF804'] if visit.station == 'RDG']
    assert [(visit.stop, visit.stop_marker_line) for visit in reading] == [(False, None), (True, 7), (False, None)]
    assert schedules['PIF805'][1].stop_marker_line is None


def test_selects_one_of_two_same_id_week_patterns_by_native_positions():
    source = pif(HEADER, patterned_header('y?NYNNYtrailing'), move('EA', 'WB', '10:20', '10:30'),
                 patterned_header('NYYYYNN'), move('EA', 'WB', '11:20', '11:30'), TRAILER)
    first, counts, filter_report = parse_pif(source, thd_week_pattern='y')
    assert first['PIF804'][0].departure == 10 * 3600 + 20 * 60
    assert counts['THD'] == 2
    assert filter_report == {
        'requested_pattern': 'y', 'normalized_pattern': 'Y******', 'matched_variants': 1, 'excluded_variants': 1,
        'selected_headers': {'PIF804': {'source_thd_line': 2, 'source_thd_week_pattern': 'Y*NYNNY'}},
    }
    second, _, filter_report = parse_pif(source, thd_week_pattern='n*******Y')
    assert second['PIF804'][0].departure == 11 * 3600 + 20 * 60
    assert filter_report['normalized_pattern'] == 'N******'
    assert filter_report['selected_headers']['PIF804']['source_thd_line'] == 4
    with pytest.raises(ValueError, match='multiple THD variants'):
        parse_pif(source, thd_week_pattern='?')
    with pytest.raises(ValueError, match='Duplicate PIF Course'):
        parse_pif(source)


def test_distinguishes_excluded_unbound_and_requested_variants_and_isolates_stop_markers():
    source = pif(HEADER, patterned_header('NNNNNNN'), move('EA', 'RDG', '08:00', '08:05'),
                 ('TSP', '', '', 'RDG'), move('RDG', 'WB', '08:10', '08:15'),
                 patterned_header('YYYYYYY'), move('EA', 'RDG', '09:00', '09:05'),
                 move('RDG', 'WB', '09:10', '09:15'),
                 patterned_header('NNNNNNN', 'OTHER1'), move('EA', 'WB', '10:00', '10:10'), TRAILER)
    chosen, _, details = parse_pif(source, thd_week_pattern='Y', selected_sources={'PIF804'})
    assert not chosen['PIF804'][1].stop and chosen['PIF804'][1].stop_marker_line is None
    assert details['excluded_variants'] == 2
    with pytest.raises(ValueError, match='OTHER1.*no THD variant'):
        parse_pif(source, thd_week_pattern='Y', selected_sources={'OTHER1'})


@pytest.mark.parametrize(('header', 'error'), [
    (('THD', '', '', 'PIF804', 'f5', 'f6', 'f7', 'f8', 'f9', 'f10', 'YYYYYYY'), 'fourth-token'),
    (('THD', 'field2', 'field3', 'PIF804'), 'eighth token'),
    (patterned_header('YYN'), 'seven source'),
])
def test_filter_rejects_unverified_thd_layout_and_short_source_pattern(header, error):
    with pytest.raises(ValueError, match=error):
        parse_pif(pif(HEADER, header, move('EA', 'WB', '10:00', '10:10'), TRAILER), thd_week_pattern='Y')


def test_pif_request_rejects_absolute_date_as_week_pattern():
    field = ImportProtimPIF.model_fields['thd_week_pattern']
    from pydantic import TypeAdapter, ValidationError

    with pytest.raises(ValidationError):
        TypeAdapter(field.rebuild_annotation()).validate_python('2026-11-24')


@pytest.mark.parametrize(('rows', 'error'), [
    ([COURSE, move('EA', 'WB', '23:30', '23:31'), TRAILER], 'PIF header'),
    ([HEADER, COURSE, move('EA', 'WB', '23:50', '24:00'), TRAILER], '24:00 loses its next-day offset'),
    ([HEADER, COURSE, move('EA', 'WB', '23:50', '23:49'), TRAILER], 'arrives before'),
    ([HEADER, COURSE, move('EA', 'WB', '23:31', '23:35'), move('EA', 'RDG', '23:37', '23:42'), TRAILER], 'discontinuous'),
    ([HEADER, COURSE, move('EA', 'WB', '23:31', '23:35'), move('WB', 'RDG', '23:33', '23:42'), TRAILER], 'go backwards'),
    ([HEADER, COURSE, move('EA', 'WB', '23:30', '23:31')], 'closing PIT'),
    ([HEADER, COURSE, move('EA', 'WB', '23:50', '23:59'), ('XXX', ''), TRAILER], 'Unsupported Protim PIF record'),
])
def test_rejects_unverified_shapes_or_bad_clock_sequence(rows, error):
    with pytest.raises(ValueError, match=error):
        parse_pif(pif(*rows))
