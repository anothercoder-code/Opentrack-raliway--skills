"""Review timetable references against the full before and proposed station graphs."""

from collections import defaultdict
from dataclasses import dataclass
from math import isfinite

from . import catalogs as c, course_factories as cf, writer
from .graph_references import incoming_counts
from .native_connections import connection, record
from .operating_plan_edit import ROW_INDEX, UNBOUND, need, row_key, set_sequence, text, timetable_time


class TimetableRebuildDependencyReview(ValueError):
    def __init__(self, blockers, rebuilds):
        super().__init__('Review the unresolved timetable rebuild dependencies')
        self.report = {'dependency_blockers': blockers, 'rebuilds': rebuilds}


@dataclass
class SavedConnection:
    owner: tuple
    index: int
    row: object
    item: object

    @property
    def key(self):
        return (*self.owner[:2], self.index)

    @property
    def endpoints(self):
        return (self.owner[0], self.owner[2], text(self.item, 1), text(self.item, 6) or self.owner[2])

    def receipt(self):
        _, _, course, station = self.endpoints
        return {'owner': _visit_dict(self.owner), 'connection_index': self.index,
                'expected_connection_sha256': writer.fingerprint(self.item),
                'target_course_id': course, 'effective_target_station_sign': station,
                'fields': record(self.item)}


def _visit_dict(key):
    return {'course_id': key[0], 'index': key[1], 'station_sign': key[2]}


def _visit_key(ref):
    return ref['course_id'], ref['index'], ref['station_sign']


def _row_groups(rows):
    groups = defaultdict(list)
    for row in rows:
        groups[text(row, 1)].append(row)
    for rows in groups.values():
        rows.sort(key=lambda row: row.contents[3].value)
    return groups


def _station_index(groups, reindexed=()):
    by_key, by_station = {}, defaultdict(list)
    for course_id, rows in groups.items():
        for index, row in enumerate(rows):
            saved_index = row.contents[3].value
            station = text(row, 5)
            key = course_id, index if course_id in reindexed else saved_index, station
            by_key[key] = row
            by_station[course_id, station].append(key)
    return by_key, by_station


def _connection_index(old_rows):
    result = {}
    for owner, row in old_rows.items():
        for index, item in enumerate(c.array(row.contents[9].value)):
            connection(item)
            need(text(item, 0) == owner[0] and text(item, 2) == owner[2],
                 f'Connection on {row_key(row)} has inconsistent original ownership')
            saved = SavedConnection(owner, index, row, item)
            result[saved.key] = saved
    return result


def _bind_connection_reviews(saved, reviews, revised, final_rows, final_by_station, counts):
    approved = {}
    for review in reviews:
        owner = _visit_key(review['owner'])
        key = (*owner[:2], review['connection_index'])
        original = saved.get(key)
        need(key not in approved and original is not None and owner == original.owner,
             'Connection review must select each exact old owner and Connection once')
        need(counts[id(original.row)] == counts[id(original.row.contents[9].value)] == counts[id(original.item)] == 1,
             'The original Connection and its owner must have exclusive saved ownership')
        need(writer.fingerprint(original.item) == review['expected_connection_sha256'],
             f'The original Connection differs on {row_key(original.row)}')
        need(owner[0] in revised or original.endpoints[2] in revised,
             'Review only Connections incident to a Course whose station sequence this action changes')
        if review['disposition'] == 'retire':
            approved[key] = None
            continue
        target_owner = _visit_key(review['replacement_owner'])
        target = _visit_key(review['replacement_target'])
        need(target_owner[0] == owner[0] and target[0] != target_owner[0]
             and target_owner in final_rows and final_by_station[target[0], target[2]] == [target],
             'Use the same owner Course and an exact, uniquely stored candidate target visit on another Course')
        need(owner[0] in revised or target_owner == owner,
             'An unchanged owner Course must retain the exact source visit')
        item = cf.clone(original.item)
        cf.settext(item, 2, target_owner[2])
        cf.settext(item, 1, target[0])
        if text(item, 6) or target[2] != target_owner[2]:
            cf.settext(item, 6, target[2])
        approved[key] = target_owner, target, item
    return approved


def _reverse(endpoints):
    return endpoints[2:] + endpoints[:2]


def _endpoint_groups(positions):
    lookup = defaultdict(set)
    for key, endpoints in positions.items():
        lookup[endpoints].add(key)
    return lookup


def _connection_reciprocals(saved, proposed, approved):
    original_endpoints = {key: item.endpoints for key, item in saved.items()}
    old = _endpoint_groups(original_endpoints)
    current = _endpoint_groups(proposed)
    blockers = []
    for key in approved:
        entry = saved[key]
        reciprocal = old.get(_reverse(entry.endpoints), set()) - {key}
        if len(reciprocal) > 1:
            blockers.append({'reason': 'ambiguous_original_reciprocal_connection', **entry.receipt()})
            continue
        if key not in proposed:
            if reciprocal & proposed.keys():
                blockers.extend({'reason': 'review_reciprocal_retirement', **saved[peer].receipt()}
                                for peer in reciprocal & proposed.keys())
            continue
        endpoints = proposed[key]
        peers = current.get(_reverse(endpoints), set()) - {key}
        if peers != reciprocal or (entry.item.contents[4].value & 3 and not reciprocal):
            blockers.append({'reason': 'rebind_requires_exact_reciprocal_connection',
                             **entry.receipt(), 'original_reciprocals': [saved[peer].receipt() for peer in sorted(reciprocal)]})
    return blockers


def _plan_connections(old_rows, previous_by_station, final_rows, final_by_station, revised, reviews, counts):
    saved = _connection_index(old_rows)
    final_owner = {id(row): key for key, row in final_rows.items()}
    approved = _bind_connection_reviews(saved, reviews, revised, final_rows, final_by_station, counts)
    staggered, positioned = defaultdict(list), defaultdict(list)
    blockers, proposed, touched = [], {}, set()

    for key, entry in saved.items():
        original_owner = final_owner.get(id(entry.row))
        if key not in approved:
            target = entry.endpoints[2:]
            if original_owner is None or (target[0] in revised and (
                    len(previous_by_station[target]) != 1 or len(final_by_station[target]) != 1)):
                blockers.append({'reason': 'connection_rebuild_requires_review', **entry.receipt()})
                continue
            positioned[original_owner].append((key, entry.item))
            proposed[key] = entry.endpoints
            continue

        if original_owner is not None:
            touched.add(original_owner)
        if approved[key] is not None:
            owner, target, item = approved[key]
            touched.add(owner)
            (positioned if owner == original_owner else staggered)[owner].append((key, item))
            proposed[key] = owner[0], owner[2], target[0], target[2]

    blockers.extend(_connection_reciprocals(saved, proposed, approved))
    for owner, entries in staggered.items():
        positioned[owner].extend(entries)
    patches, after = [], {}
    for owner in sorted(touched):
        entries = positioned[owner]
        targets = defaultdict(list)
        for index, (key, item) in enumerate(entries):
            target = proposed[key][2:]
            targets[target].append(key)
            if key in approved:
                after[key] = {'owner': _visit_dict(owner), 'connection_index': index,
                              'target': _visit_dict(approved[key][1]), 'fields': record(item),
                              'connection_sha256': writer.fingerprint(item)}
        for keys in targets.values():
            if len(keys) > 1 and any(key in approved for key in keys):
                for key in sorted(keys):
                    blockers.append({'reason': 'conflicting_candidate_connection_targets', **saved[key].receipt()})
        patches.append((final_rows[owner], [item for _, item in entries]))

    receipts = [{'before': saved[key].receipt(), 'after': after.get(key),
                 'disposition': 'retire' if disposition is None else 'rebind'}
                for key, disposition in approved.items()]
    return patches, receipts, blockers


def _interval_binding(rows):
    return {(text(row, 2), row.contents[11].value) for row in rows}


def _station_sequence(rows):
    return tuple(text(row, 5) for row in rows)


def _interval_clocks_match(rows, reference, offset):
    if not isfinite(offset) or offset != int(offset) or len(rows) < 2:
        return False
    for row, original in zip(rows, reference, strict=True):
        for event in ROW_INDEX:
            current, baseline = timetable_time(row, event), timetable_time(original, event)
            if (baseline is None and current is not None
                    or baseline is not None and current != baseline + offset):
                return False
    return True


def _plan_intervals(old_groups, final_groups, revised, reviews):
    approved, patches, blockers, receipts = {}, [], [], []
    for review in reviews:
        course = review['course_id']
        old_reference, old_offset = review['expected_reference_course_id'], review['expected_offset_s']
        need(course not in approved and old_reference not in UNBOUND
             and _interval_binding(old_groups.get(course, ())) == {(old_reference, old_offset)},
             'Review each exact originally bound interval Course and offset once')
        need(course in revised or old_reference in revised,
             'Review only Interval relations incident to a Course whose station sequence this action changes')
        reference = review.get('replacement_reference_course_id')
        offset = review.get('replacement_offset_s', 0)
        if review['disposition'] == 'retire':
            reference, offset = '0', 0
        else:
            need(reference not in UNBOUND and reference != course and reference in final_groups,
                 'The replacement Interval Course must have an exact different candidate timetable')
            origin = _station_sequence(final_groups[reference])
            need(origin == _station_sequence(final_groups[course]) and len(set(origin)) == len(origin),
                 'The new interval reference must resolve one ordered target visit at each station')
        approved[course] = reference
        patches.append((final_groups[course], reference, offset))
        receipts.append({'course_id': course, 'before': {'reference_course_id': old_reference, 'offset_s': old_offset},
                         'after': {'reference_course_id': reference, 'offset_s': offset},
                         'disposition': review['disposition']})

    for course, rows in final_groups.items():
        if course in approved:
            continue
        after = _station_sequence(rows)
        for reference, offset in sorted(_interval_binding(rows), key=lambda item: (item[0] or '', item[1])):
            if reference in UNBOUND or not ({reference, course} & revised):
                continue
            target_old = _station_sequence(old_groups.get(reference, ()))
            reference_rows = final_groups.get(reference, ())
            target_after = _station_sequence(reference_rows)
            if (after != target_after or (reference in revised and (
                    len(set(target_old)) != len(target_old) or len(set(target_after)) != len(target_after)))
                    or not _interval_clocks_match(rows, reference_rows, offset)):
                blockers.append({'reason': 'interval_rebuild_requires_review', 'course_id': course,
                                 'expected_reference_course_id': reference, 'expected_offset_s': offset,
                                 'new_station_signs': after, 'target_station_signs': target_after})
    return patches, receipts, blockers


def plan_dependencies(plan, prepared, revised, operation, rebuilds):
    old_groups = _row_groups(plan.rows().values())
    final_groups = {**old_groups, **prepared}
    old_rows, old_stations = _station_index(old_groups)
    final_rows, final_stations = _station_index(final_groups, reindexed=prepared)
    connections, connection_receipts, connection_blockers = _plan_connections(
        old_rows, old_stations, final_rows, final_stations, revised, operation.get('connection_migrations', ()),
        incoming_counts(plan.table),
    )
    intervals, interval_receipts, interval_blockers = _plan_intervals(
        old_groups, final_groups, revised, operation.get('interval_migrations', ()),
    )
    if connection_blockers or interval_blockers:
        raise TimetableRebuildDependencyReview([*connection_blockers, *interval_blockers], rebuilds)
    report = {'connections': connection_receipts, 'intervals': interval_receipts}
    return connections, intervals, report


def apply_dependencies(plan, connection_patches, interval_patches):
    if not (connection_patches or interval_patches):
        return
    counts = incoming_counts(plan.table)
    for row, items in connection_patches:
        need(counts[id(row)] == counts[id(row.contents[9].value)] == 1,
             'The final Connection list must have exclusive saved ownership')
        set_sequence(row, 9, items)
    for rows, reference, offset in interval_patches:
        for row in rows:
            need(counts[id(row)] == 1, 'The interval target row must have exclusive saved ownership')
            cf.settext(row, 2, reference)
            cf.put(row, 11, float(offset))
