"""Saved implementation of the original corridor timetable marker edits."""

from collections import defaultdict
from math import isfinite

from .graph_references import incoming_counts
from .operating_plan_edit import (
    UNBOUND, _clock_fields, apply_row_fields, f32, need, row_key, text, timetable_time,
)


DAY_SECONDS = 86400
CLOCKS = ('arrival', 'departure')


def _peer_offset(source, candidate):
    """Select the native direct child, sibling, or parent of the exact station/index."""
    course, reference = text(source, 1), text(source, 2)
    candidate_course, candidate_reference = text(candidate, 1), text(candidate, 2)
    if candidate_course == course:
        return None
    candidate_offset = candidate.contents[11].value
    source_offset = source.contents[11].value
    if candidate_reference == course:
        return candidate_offset
    if reference in UNBOUND:
        return None
    if candidate_reference == reference:
        return f32(-source_offset + candidate_offset)
    if candidate_course == reference and candidate_reference in UNBOUND:
        return -source_offset
    return None


def _row_state(row):
    return {
        'arrival_s': timetable_time(row, 'arrival'),
        'departure_s': timetable_time(row, 'departure'),
        'dwell_s': text(row, 8),
        'stop_at_station': bool(row.contents[10].value & 1),
    }


def edit_timetable_marker(plan, op):
    course_id = op['course_id']
    need(course_id in plan.courses(), f'Unknown Course {course_id}')
    rows = plan.course_rows(course_id)
    need(rows, f'Course {course_id} has no saved timetable markers')
    marker, operation = op['marker'], op['operation']
    scope = op.get('scope', 'single')
    delta = f32(op['delta_s']) if operation == 'shift' else None
    station_rows = defaultdict(list)
    if op.get('propagate_interval', False):
        for row in plan.rows().values():
            station_rows[(row.contents[3].value, text(row, 5))].append(row)
    owners = incoming_counts(plan.table)
    touched = {}
    native_clocks = {}
    interval_updates = set()

    def prepare(row, *, interval=False):
        key = row_key(row)
        need(owners.get(id(row), 0) == 1, f'Shared timetable row {key} cannot be updated')
        if key not in touched:
            touched[key] = (row, _row_state(row))
        if interval:
            interval_updates.add(key)

    def peers(row):
        for candidate in station_rows.get((row.contents[3].value, text(row, 5)), ()):
            offset = _peer_offset(row, candidate)
            if offset is not None:
                yield candidate, offset

    def read_clock(row, event):
        key = (id(row), event)
        if key not in native_clocks:
            saved = timetable_time(row, event)
            native_clocks[key] = -1.0 if saved is None else f32(saved)
        return native_clocks[key]

    def write_clock(row, event, value, *, interval=False):
        need(isfinite(value), f'Invalid native {event} time at {row_key(row)}')
        prepare(row, interval=interval)
        native_clocks[(id(row), event)] = value if value >= 0 else -1.0
        apply_row_fields(row, _clock_fields(event, int(value) if value >= 0 else None))
        plan.changed_course_visits.add(text(row, 1))

    def write_scalar(row, field, value):
        prepare(row)
        apply_row_fields(row, {field: value})
        for candidate, _ in peers(row):
            prepare(candidate, interval=True)
            apply_row_fields(candidate, {field: value})

    def shift_clock(row, event, *, adjust_wait):
        old = read_clock(row, event)
        if old < 0:
            if adjust_wait:
                wait_s = float(text(row, 8) or 0)
                need(isfinite(wait_s), f'Invalid dwell at {row_key(row)}')
                wait_delta = -delta if event == 'arrival' else delta
                write_scalar(row, 'dwell_s', int(max(0, f32(wait_s + wait_delta))))
            return
        shifted = f32(old + delta)
        write_clock(row, event, shifted)
        for candidate, offset in peers(row):
            candidate_time = read_clock(candidate, event)
            if shifted < 0:
                transferred = -1.0
            elif event == 'departure' and candidate_time == -1.0:
                # The stock departure callback distinguishes its sentinel from prior-day clocks.
                transferred = f32(shifted + offset)
            else:
                transferred = f32(candidate_time + f32(shifted - old))
            if shifted >= 0 and event == 'departure' and transferred < 0:
                transferred = f32(transferred + DAY_SECONDS)
            write_clock(candidate, event, transferred, interval=True)

    anchor = None
    if marker == 'whole_course':
        need(operation == 'shift' and scope == 'single', 'Whole-Course marker requires a whole-Course shift')
        for row in rows:
            for event in reversed(CLOCKS):
                shift_clock(row, event, adjust_wait=False)
    else:
        anchor = plan.row(course_id, op['index'])
        need(text(anchor, 5) == op['station_sign'], f'Station identity changed for {row_key(anchor)}')
        observed = timetable_time(anchor, marker)
        if observed is not None and observed < 0:
            observed = None
        need(observed == op['expected_marker_time_s'], f'Planned {marker} marker changed for {row_key(anchor)}')
        if operation in ('toggle_stop', 'clear'):
            current = bool(anchor.contents[10].value & 1)
            need(current == op['expected_stop_at_station'], f'Stop flag changed for {row_key(anchor)}')
            if operation == 'toggle_stop':
                write_scalar(anchor, 'stop_at_station', not current)
            else:
                write_clock(anchor, marker, -1.0)
                for candidate, _ in peers(anchor):
                    write_clock(candidate, marker, -1.0, interval=True)
                if current:
                    write_scalar(anchor, 'stop_at_station', False)
        else:
            other = 'departure' if marker == 'arrival' else 'arrival'
            anchor_index = op['index']
            for row in rows:
                index = row.contents[3].value
                in_range = ((scope == 'upstream' and index < anchor_index)
                            or (scope == 'downstream' and index > anchor_index))
                if row is anchor or in_range:
                    shift_clock(row, marker, adjust_wait=True)
                if in_range:
                    shift_clock(row, other, adjust_wait=False)
    return {
        'course_id': course_id,
        'marker': marker,
        'operation': operation,
        'scope': 'whole_course' if marker == 'whole_course' else scope,
        'anchor': (
            {'row': row_key(anchor), 'station_sign': text(anchor, 5), 'expected_marker_time_s': op['expected_marker_time_s']}
            if anchor is not None else None
        ),
        'rows': [
            {'row': key, 'station_sign': text(row, 5), 'before': before, 'after': _row_state(row)}
            for key, (row, before) in touched.items()
        ],
        'interval_rows_updated': sorted(interval_updates),
    }
