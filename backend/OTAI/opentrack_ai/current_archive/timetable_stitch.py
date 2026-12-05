"""Saved-data counterpart of OTTimetableController Add (stock 0x685994)."""

from collections import Counter

from . import catalogs as c, course_factories as cf
from .native_connections import connection
from .operating_plan_edit import UNBOUND, need, row_key, set_sequence, text


def _copy_connection(item, donor, recipient, station):
    original = connection(item)
    need(text(original, 0) == donor and text(original, 2) == station,
         f'Donor Connection owner does not match {donor} at {station}')
    copied = cf.clone(original)
    cf.settext(copied, 0, recipient)
    return copied


def _copy_suffix_row(original, donor, recipient, seam):
    row = cf.clone(original)
    cf.settext(row, 1, recipient)
    cf.put(row, 2, seam.contents[2].value)
    cf.put(row, 11, seam.contents[11].value)
    station = text(original, 5)
    set_sequence(row, 9, [
        _copy_connection(item, donor, recipient, station)
        for item in c.array(original.contents[9].value)
    ])
    return row


def stitch_timetable(plan, command):
    recipient, donor = command['recipient_course_id'], command['donor_course_id']
    need(recipient != donor and recipient not in UNBOUND and donor not in UNBOUND,
         'Select two different existing Courses')
    plan.course(recipient)
    plan.course(donor)
    recipient_rows = plan.course_rows(recipient)
    donor_rows = plan.course_rows(donor)
    for cid, rows in ((recipient, recipient_rows), (donor, donor_rows)):
        need(rows and all(row.contents[3].value == index and row.contents[4].value == len(rows) - 1
                          for index, row in enumerate(rows)),
             f'Course {cid} requires complete consecutive timetable indices')
    recipient_index, donor_index = command['recipient_index'], command['donor_index']
    station = command['station_sign']
    need(recipient_index == len(recipient_rows) - 1 and donor_index < len(donor_rows),
         'The recipient seam must be its last row and the donor seam must exist')
    seam, donor_seam = recipient_rows[recipient_index], donor_rows[donor_index]
    need(text(seam, 5) == station == text(donor_seam, 5),
         'Both exact timetable rows must have the supplied common Station')
    plan.exclusive(plan.table, seam)

    old_departure = text(seam, 7), seam.contents[15].values[1]
    new_departure = text(donor_seam, 7), donor_seam.contents[15].values[1]
    cf.put(seam, 7, donor_seam.contents[7].value)
    seam.contents[15].values[1] = new_departure[1]

    # Add filters by the connection's target at the seam only. The source and
    # its outgoing records are left in place. Rebind ownership on the copies.
    donor_connections = c.array(donor_seam.contents[9].value)
    seam_connections = [
        _copy_connection(item, donor, recipient, station)
        for item in donor_connections if text(connection(item), 1) != recipient
    ]
    if seam_connections:
        set_sequence(seam, 9, [*c.array(seam.contents[9].value), *seam_connections])

    appended = [_copy_suffix_row(original, donor, recipient, seam)
                for original in donor_rows[donor_index + 1:]]
    if appended:
        plan.reindex(recipient, [*recipient_rows, *appended])
    else:
        plan.changed_course_visits.add(recipient)

    return ({
        'recipient_seam': row_key(seam),
        'donor_seam': row_key(donor_seam),
        'station_sign': station,
        'retained_arrival': text(seam, 6),
        'retained_arrival_day_offset': seam.contents[15].values[0],
        'departure_before': {'clock': old_departure[0], 'day_offset': old_departure[1]},
        'departure_after': {'clock': new_departure[0], 'day_offset': new_departure[1]},
        'appended_row_keys': [row_key(row) for row in appended],
        'appended_donor_indices': list(range(donor_index + 1, len(donor_rows))),
        'added_seam_connections': len(seam_connections),
        'skipped_seam_connections_to_recipient': len(donor_connections) - len(seam_connections),
        'rebound_connection_owners': len(seam_connections) + sum(len(c.array(row.contents[9].value)) for row in appended),
        'appended_interval_reference': text(seam, 2),
        'appended_interval_offset_s': seam.contents[11].value,
        'matches_native_first_donor_occurrence': all(text(row, 5) != station for row in donor_rows[:donor_index]),
        'saved_actual_columns_copied': bool(appended),
    }, seam, appended)


def validate_stitched_references(plan, seams, appended):
    # Check after the complete operation list, allowing an explicit interval
    # or Itinerary edit in the same transaction to resolve a new binding.
    from .native_timetable_import_tools import verify_references

    rows = list(plan.rows().values())
    affected = {id(row) for row in (*seams, *appended)}
    verify_references(plan, (row for row in rows if id(row) in affected))
    appended_ids = {id(row) for row in appended}
    visits = Counter((text(row, 1), text(row, 5)) for row in rows)
    new_visits = {(text(row, 1), text(row, 5)) for row in rows if id(row) in appended_ids}
    for cid, station in sorted(new_visits):
        if visits[cid, station] > 1:
            plan.require_unambiguous_visit(cid, station)
