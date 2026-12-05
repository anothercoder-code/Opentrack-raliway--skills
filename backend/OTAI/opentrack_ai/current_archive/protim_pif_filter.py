"""Reproduce stock Protim PIF course selection and filtered-file production."""
from collections import Counter
from dataclasses import dataclass, field
from datetime import date
import operator
import re
from typing import Annotated, Literal

from pydantic import Field, StrictBool, StrictStr, model_validator

from ..errors import APIError
from .bundle_tools import Source
from .next_tools import Save
from .operating_plan_edit import need
from .operating_plan_edit_tools import Id
from .protim_pif_timetable import (
    THD_WEEK_SLOTS, TIME, calendar_period, compatible_week_pattern, has_fixed_calendar,
    normalize_week_pattern, parse_pif, pif_date, source_pif_records,
)
from .tools import ArchiveTools, Input, sha


GLOBAL_RECORDS = ('REF', 'TLD', 'LOC', 'PLT', 'NWK', 'TLK')
COURSE_RECORDS = ('THD', 'TDT', 'TSP', 'TMV', 'TRF', 'NTE')
TRAILER_ORDER = (*GLOBAL_RECORDS, *COURSE_RECORDS)
RECORD_ACTIONS = ('A', 'C', 'D')
COMPARISONS = {'eq': operator.eq, 'gt': operator.gt, 'lt': operator.lt,
               'ge': operator.ge, 'le': operator.le}
LEGACY_TRAIN_ID = re.compile(r'[A-Za-z0-9]{6}')
LEGACY_TIPLOC = re.compile(r'[A-Za-z0-9]{1,7}')
LEGACY_LINE_CODE = re.compile(r'[!-~]{0,3}')
LEGACY_LEG_ORDINAL = re.compile(r'[0-9]{1,3}')
TRAIN_LAYERS = {'0': 'base', '1': 'overlay'}


class ClockCondition(Input):
    comparison: Literal['eq', 'gt', 'lt', 'ge', 'le']
    clock: Annotated[StrictStr, Field(pattern=r'^[0-9]{2}:[0-5][0-9](?::[0-5][0-9])?$')]


class ChangeSelection(Input):
    action: Literal['include', 'exclude', 'invert']
    course_ids: Annotated[list[Id], Field(min_length=1, max_length=1000)] | None = None
    station_signs: Annotated[list[Id], Field(min_length=1, max_length=1000)] | None = None
    week_pattern: Annotated[StrictStr, Field(min_length=1, max_length=7, pattern=r'^[YyNn*?]+$')] | None = None
    operating_date: Annotated[StrictStr, Field(pattern=r'^[0-9]{4}-[0-9]{2}-[0-9]{2}$')] | None = None
    bid_offer_status: Annotated[StrictStr, Field(
        min_length=2, max_length=2, pattern=r'^[A-Z]{2}$',
        description='Exact status code on a dated PIF THD.',
    )] | None = None
    train_layer: Annotated[Literal['base', 'overlay'], Field(
        description='Exact Train Layer on a dated PIF THD. Does not resolve overlapping schedules automatically.',
    )] | None = None
    departure: ClockCondition | None = None
    arrival: ClockCondition | None = None

    @model_validator(mode='after')
    def unique_identities(self):
        for group in (self.course_ids, self.station_signs):
            if group is not None and len(group) != len(set(group)):
                raise ValueError('Duplicate exact Course or Station identity')
        if self.operating_date is not None:
            need(self.week_pattern is None, 'Choose an operating_date or a legacy week_pattern per rule')
            date.fromisoformat(self.operating_date)
        return self


class FilterProtimPIF(Save):
    source: Source
    source_encoding: Literal['windows-1252', 'utf-8'] = 'windows-1252'
    selection: Annotated[list[ChangeSelection], Field(min_length=1, max_length=128)]
    legacy_timetable_output: StrictBool = False


@dataclass
class FilterCourse:
    header_line: int
    course_id: str
    source_week: bytes | None
    native_key: bytes | None
    start_s: int | None
    end_s: int | None
    stations: set[str] = field(default_factory=set)
    calendar_period: tuple[date, date] | None = None
    calendar_flags: str = ''
    bid_offer_status: str | None = None
    train_layer: Literal['base', 'overlay'] | None = None

    def describe(self):
        header = {
            'thd_line': self.header_line, 'course_id': self.course_id,
            'start_s': self.start_s, 'end_s': self.end_s,
        }
        if self.source_week is not None:
            header['week_pattern'] = self.source_week.decode('latin-1')
        elif self.calendar_period is not None:
            start, end = self.calendar_period
            header['calendar'] = {'start_date': start.isoformat(), 'end_date': end.isoformat(),
                                  'operating_day_count': self.calendar_flags.count('Y')}
            header['bid_offer_status'] = self.bid_offer_status
            header['train_layer'] = self.train_layer
        return header


def clock_seconds(value):
    match = TIME.fullmatch(value)
    if match is None:
        return None
    hours, minutes, seconds = (int(item or 0) for item in match.groups())
    return hours * 3600 + minutes * 60 + seconds


def course_from_header(record, tokens, codec, period):
    columns = record.columns
    if has_fixed_calendar(columns, period):
        # APlan PIF keeps the original fixed columns, including empty fields.
        start, end = period
        initial = pif_date(columns[5])
        flags = columns[6]
        need(columns[2] and initial is not None and start <= initial <= end
             and re.fullmatch(r'[YN]{1,420}', flags) is not None and len(flags) == (end - start).days + 1
             and ('Y' not in flags or flags.index('Y') == (initial - start).days),
             f'PIF THD at line {record.number} has an invalid dated operating calendar')
        departure = clock_seconds(columns[10]) if len(columns[10]) == 8 else None
        arrival = clock_seconds(columns[12]) if len(columns[12]) == 8 else None
        need(departure is not None and arrival is not None and departure <= arrival,
             f'PIF THD at line {record.number} has invalid fixed-column origin/destination clocks')
        return FilterCourse(record.number, columns[2], None, None, departure, arrival,
                            calendar_period=period, calendar_flags=flags, bid_offer_status=columns[13],
                            train_layer=TRAIN_LAYERS[columns[4]])
    need(len(tokens) >= 8,
         f'PIF THD at line {record.number} needs a Course ID in nonempty token 4 and a week field in token 8')
    # 0x697a6c recognises positions 11/13 by the colons in token 11.
    # Otherwise it reads positions 12/14. Do not interpret a shorter clock
    # as a timetable bound: the original setter expects eight clock bytes.
    start = 10 if len(tokens) > 10 and re.match(r'^..:..:', tokens[10]) else 11

    def header_clock(index):
        return clock_seconds(tokens[index]) if index < len(tokens) and len(tokens[index]) == 8 else None

    week = tokens[7].encode(codec)[:THD_WEEK_SLOTS]
    key = tokens[3].encode(codec) + b'#' + week
    return FilterCourse(record.number, tokens[3], week, key, header_clock(start), header_clock(start + 2))


def filter_source(raw, encoding, *, allow_empty=False):
    header, records, codec = source_pif_records(raw, encoding)
    period = calendar_period(header, codec)
    active = None
    courses = {}
    trailer = None
    for row in records:
        need(trailer is None, f'Unexpected PIF record after PIT at line {row.number}')
        tokens = row.tokens()
        need(all(len(token.encode(codec)) <= 1023 for token in tokens),
             f'PIF token exceeds the original filter buffer at line {row.number}')
        if row.kind == 'THD':
            active = courses[row.number] = course_from_header(row, tokens, codec, period)
        elif row.kind == 'PIT':
            trailer = row
        elif row.kind in COURSE_RECORDS:
            need(active is not None, f'PIF {row.kind} at line {row.number} has no Course header')
            if row.kind in ('TMV', 'TSP'):
                fields = (row.kind, *row.columns) if active.calendar_period is not None else tokens
                need(len(fields) >= 4 and fields[3], f'PIF {row.kind} at line {row.number} needs a fourth station field')
                active.stations.add(fields[3])
        else:
            need(row.kind in GLOBAL_RECORDS, f'Unsupported Protim PIF record {row.kind!r} at line {row.number}')
    need(trailer is not None and (allow_empty or courses), 'PIF filter source needs THD records and a closing PIT')
    return header, records, courses, trailer


def select_courses(courses, rules):
    found_courses = {entry.course_id for entry in courses.values()}
    found_stations = set().union(*(entry.stations for entry in courses.values()))
    selected = set()
    for rule in rules:
        ids, stations = set(rule.course_ids or ()), set(rule.station_signs or ())
        need(ids <= found_courses, f'Unknown PIF Course IDs: {sorted(ids - found_courses)}')
        need(stations <= found_stations, f'Unknown PIF Station tokens: {sorted(stations - found_stations)}')
        week = normalize_week_pattern(rule.week_pattern) if rule.week_pattern is not None else None
        operating_date = date.fromisoformat(rule.operating_date) if rule.operating_date is not None else None
        candidates = (
            entry for entry in courses.values()
            if (not ids or entry.course_id in ids)
            and (not stations or stations & entry.stations)
        )
        clock_filters = [(field_name, COMPARISONS[condition.comparison], clock_seconds(condition.clock))
                         for field_name, condition in (('start_s', rule.departure), ('end_s', rule.arrival))
                         if condition is not None]
        matches = set()
        for entry in candidates:
            if week is not None:
                need(entry.source_week is not None,
                     f'PIF THD at line {entry.header_line} has a dated calendar. Use operating_date')
                if not compatible_week_pattern(normalize_week_pattern(entry.source_week.decode('latin-1')), week):
                    continue
            if operating_date is not None:
                need(entry.calendar_period is not None,
                     f'PIF THD at line {entry.header_line} has a weekly pattern. Use week_pattern')
                start, end = entry.calendar_period
                if not start <= operating_date <= end:
                    continue
                if entry.calendar_flags[(operating_date - start).days] != 'Y':
                    continue
            if rule.bid_offer_status is not None:
                need(entry.calendar_period is not None,
                     f'PIF THD at line {entry.header_line} needs a dated calendar for bid_offer_status')
                if entry.bid_offer_status != rule.bid_offer_status:
                    continue
            if rule.train_layer is not None:
                need(entry.train_layer is not None,
                     f'PIF THD at line {entry.header_line} needs a dated calendar for train_layer')
                if entry.train_layer != rule.train_layer:
                    continue
            values = [getattr(entry, name) for name, _, _ in clock_filters]
            need(None not in values,
                 f'PIF THD at line {entry.header_line} lacks a valid eight-byte native filter clock')
            if all(compare(value, threshold) for value, (_, compare, threshold) in
                   zip(values, clock_filters, strict=True)):
                matches.add(entry.header_line)
        if rule.action == 'include':
            selected.update(matches)
        elif rule.action == 'exclude':
            selected.difference_update(matches)
        else:
            selected.symmetric_difference_update(matches)
    return selected


def render_trailer(recounted):
    return 'PIT' + ''.join(
        '\t' + kind + '\t' + '\t'.join(map(str, group)) for kind, group in recounted.items() if any(group))


def visit_schedule(visits):
    return tuple((visit.station, visit.arrival, visit.departure, visit.stop) for visit in visits)


def legacy_timetable_pif(filtered, encoding, kept, operating_date):
    need(kept, f'No PIF Courses match the selection on operating_date {operating_date}')
    course_ids = {entry.course_id for entry in kept}
    need(len(course_ids) == len(kept), f'Legacy Timetable output needs unique Course IDs on {operating_date}')
    for entry in kept:
        need(entry.bid_offer_status != 'CA', f'PIF Course {entry.course_id!r} is cancelled (CA)')
        # FS028 also defines complete Railtrack schedules for BA (base timetable) and AG (agreed train).
        need(entry.bid_offer_status in ('BI', 'BA', 'AG'),
             f'PIF Course {entry.course_id!r} has unsupported bid/offer status {entry.bid_offer_status!r}')
        need(LEGACY_TRAIN_ID.fullmatch(entry.course_id) is not None,
             f'PIF Course {entry.course_id!r} needs a six-character ASCII Train ID for legacy output')

    schedules, _, _ = parse_pif(filtered, encoding, selected_sources=course_ids)
    _, records, _ = source_pif_records(filtered, encoding)
    stop_lines = {visit.stop_marker_line for visits in schedules.values() for visit in visits
                  if visit.stop_marker_line is not None}
    pass_lines = {visit.source_line for visits in schedules.values() for visit in visits[1:-1] if not visit.stop}
    output = [('PIF', '1', '')]
    normalized_passes = 0
    for row in records:
        columns = row.columns
        if row.kind == 'THD':
            need(columns[0] == 'A', f'Unsupported legacy timetable THD action at line {row.number}')
            need(all(LEGACY_TIPLOC.fullmatch(sign) for sign in (columns[9], columns[11])),
                 f'PIF THD needs ASCII origin and destination TIPLOCs of up to seven characters at line {row.number}')
            output.append(('THD', 'ADD', '1', columns[2], '', 'A', 'B', 'C', '*******', 'selected-date',
                           'origin', columns[10], 'destination', columns[12], ''))
        if row.kind not in ('TMV', 'TSP'):
            continue
        need(len(columns) >= 3 and columns[0] == 'A',
             f'Unsupported legacy timetable {row.kind} action or fields at line {row.number}')
        need(LEGACY_LEG_ORDINAL.fullmatch(columns[1]) is not None,
             f'PIF {row.kind} needs a one-to-three-digit Journey Leg Ordinal at line {row.number}')
        need(LEGACY_TIPLOC.fullmatch(columns[2]) is not None,
             f'PIF {row.kind} needs an ASCII TIPLOC of up to seven characters at line {row.number}')
        if row.kind == 'TSP':
            if row.number in stop_lines:
                output.append(('TSP', *columns[:3], ''))
            continue
        need(len(columns) >= 8 and columns[7] in ('0', '-1')
             and all(len(clock) == 8 and TIME.fullmatch(clock) for clock in columns[5:7]),
             f'Unsupported legacy timetable TMV station, clock or stop fields at line {row.number}')
        need(LEGACY_TIPLOC.fullmatch(columns[3]) is not None,
             f'PIF TMV needs an ASCII destination TIPLOC of up to seven characters at line {row.number}')
        need(LEGACY_LINE_CODE.fullmatch(columns[4]) is not None,
             f'PIF TMV needs an ASCII running line code of up to three characters at line {row.number}')
        stop_flag = columns[7]
        # Stock 1.7 retains the last TSP even across THD boundaries. An
        # intermediate passage must not match that retained station by chance.
        if row.number in pass_lines and stop_flag == '0':
            stop_flag = '-1'
            normalized_passes += 1
        output.append(('TMV', *columns[:4], columns[4] or '0', *columns[5:7], stop_flag, ''))

    for row in records:
        if row.kind != 'THD':
            continue
        columns = row.columns
        visits = schedules[columns[2]]
        first, last = visits[0], visits[-1]
        need((columns[9], clock_seconds(columns[10]), columns[11], clock_seconds(columns[12])) ==
             (first.station, first.departure, last.station, last.arrival),
             f'PIF Course {columns[2]!r} THD endpoints or clocks differ from its TMV schedule at line {row.number}')

    counts = Counter(row[0] for row in output)
    recounted = {kind: (counts[kind], 0, 0) for kind in ('THD', 'TSP', 'TMV') if counts[kind]}
    legacy = ('\r\n'.join([*('\t'.join(row) for row in output), render_trailer(recounted)]) + '\r\n').encode('ascii')
    readback, _, _ = parse_pif(legacy, encoding)
    need({course: visit_schedule(visits) for course, visits in readback.items()} ==
         {course: visit_schedule(visits) for course, visits in schedules.items()},
         'Combined legacy timetable changes the selected Course station order, clocks or stops')
    return legacy, {
        'legacy_timetable_output': True, 'operating_date': operating_date,
        'legacy_schedule_verified': True, 'legacy_pass_markers_normalized': normalized_passes,
        'retained_record_counts': {**counts, 'PIT': 1},
        'trailer_action_counts': {kind: dict(zip(RECORD_ACTIONS, group, strict=True))
                                  for kind, group in recounted.items()},
    }


def produce_filtered_pif(raw, args):
    legacy = getattr(args, 'legacy_timetable_output', False)
    if legacy:
        dates = {rule.operating_date for rule in args.selection}
        need(len(dates) == 1 and None not in dates, 'Legacy Timetable output requires a single explicit operating_date')
        operating_date, = dates
    header, records, courses, trailer = filter_source(raw, args.source_encoding)
    selected = select_courses(courses, args.selection)
    retained_keys = {courses[line].native_key for line in selected if courses[line].native_key is not None}
    retained_lines = selected | {line for line, entry in courses.items() if entry.native_key in retained_keys}
    counts = Counter()
    actions = Counter()
    output = [header]
    active = False
    for row in records:
        if row.kind == 'PIT':
            break
        if row.kind == 'THD':
            active = row.number in retained_lines
        if row.kind in GLOBAL_RECORDS or active:
            output.append(row.raw)
            counts[row.kind] += 1
            tokens = row.tokens()
            if len(tokens) > 1 and tokens[1][0] in RECORD_ACTIONS:
                actions[row.kind, tokens[1][0]] += 1
    recounted = {kind: [actions[kind, action] for action in RECORD_ACTIONS] for kind in TRAILER_ORDER}
    newline = b'\r\n' if trailer.raw.endswith(b'\r\n') or (
        not trailer.raw.endswith(b'\n') and header.endswith(b'\r\n')) else b'\n'
    output.extend((render_trailer(recounted).encode('ascii'), newline))
    kept = [entry for entry in courses.values() if entry.header_line in retained_lines]
    report = {
        'format': 'protim_pif_filter', 'source_course_variants': len(courses),
        'selected_course_variants': len(selected), 'retained_course_variants': len(kept),
        'retained_headers': [entry.describe() for entry in kept],
        'additional_headers_retained_by_native_key': [
            entry.header_line for entry in kept if entry.header_line not in selected],
        'retained_record_counts': {'PIF': 1, **counts, 'PIT': 1},
        'trailer_action_counts': {
            key: dict(zip(RECORD_ACTIONS, group, strict=True)) for key, group in recounted.items() if any(group)},
    }
    filtered = b''.join(output)
    if legacy:
        filtered, legacy_report = legacy_timetable_pif(filtered, args.source_encoding, kept, operating_date)
        report.update(legacy_report)
    return filtered, report


class ProtimPIFFilterTools(ArchiveTools):
    def filter_pif(self, args):
        source = self.path(args.source.path)
        raw = self.secure_bytes(source)
        if sha(raw) != args.source.sha256:
            raise APIError('SOURCE_CHANGED', 'Protim PIF differs from its bound SHA-256')
        try:
            output, report = produce_filtered_pif(raw, args)
        except (TypeError, ValueError) as exc:
            raise APIError('NATIVE_PROTIM_PIF_FILTER_INVALID', str(exc)[:500]) from exc
        if self.secure_bytes(source) != raw:
            raise APIError('SOURCE_CHANGED', 'Protim PIF changed while preparing the filtered file')
        result = {
            **report, 'source_sha256': args.source.sha256, 'output_sha256': sha(output),
            'output_bytes': len(output), 'preview_only': args.preview_only, 'saved': False,
            'native_application_started': False,
        }
        if args.preview_only:
            return result
        if self.path(args.target_path).suffix.casefold() != '.pif':
            raise APIError('NATIVE_PROTIM_PIF_TARGET', 'Use a fresh .pif output path')

        def validate(saved):
            _, rows, courses, trailer = filter_source(saved, args.source_encoding, allow_empty=True)
            totals = Counter(row.kind for row in rows)
            need(len(courses) == report['retained_course_variants']
                 and {'PIF': 1, **totals} == report['retained_record_counts'],
                 'Saved PIF differs from the expected structure')
            groups = trailer.columns
            need(len(groups) % 4 == 0, 'Saved PIT has incomplete action groups')
            decoded = {}
            for offset in range(0, len(groups), 4):
                kind, add, change, delete = groups[offset:offset + 4]
                decoded[kind] = {'A': int(add), 'C': int(change), 'D': int(delete)}
            need(decoded == report['trailer_action_counts'], 'Saved PIT action counts differ')

        validate(output)
        return self.save_copy(source, raw, output, result, args.target_path, validate_output=validate)
