"""Rebuild existing saved timetable visits from the selected Course's first native Itinerary."""

import json
from collections import defaultdict, deque

from . import catalogs as c, course_factories as cf, writer
from .first_service_templates import _shape_only
from .graph_references import incoming_counts
from .operating_plan_edit import UNBOUND, need, text
from .timetable_rebuild_dependencies import apply_dependencies, plan_dependencies
from .tools import sha
from .stock_operations import CATEGORY_LAYOUT
from .timetable_intervals import family_timing, reference_families
from .timetable_station_selection import select_station_ends, station_sign, track_id


def _station_geometry(project, itinerary):
    _, references = project.dest_view(itinerary)
    sequences = []
    for document, ref in references:
        owner = document, ref['start_id']
        path = project.itinerary_path(owner, (ref['name'], ref['array_id'], ref['start_id']))
        nodes, routes = project.path_view(path)
        if len(routes) == 1 and routes[0][1].get('kind') == 'shunting':
            sequences.append(nodes)
            continue
        for route_document, route in routes:
            start = route_document, route['start_id']
            sequences.append(project.route_view(project.owned(
                start, 'OTRoute', (route['name'], route['array_id'], route['start_id']))))

    all_nodes = {key for sequence in sequences for key in sequence}
    ends = {key: project.model(key) for key in all_nodes | {project.related(key) for key in all_nodes}}
    selected, evidence = select_station_ends(sequences, ends, station_vertex=lambda end: end.contents[20].value != 1)
    signs = [station_sign(ends[key]) for key in selected]
    need(not evidence['warnings'], f'The original station selection needs review: {evidence["warnings"]}')
    need(all(first != second for first, second in zip(signs, signs[1:])),
         'Original candidate has adjacent Station aliases which leave inconsistent row indices')
    return selected, ends, signs, evidence


def _new_row(template, course_id, station, reference, offset, track):
    undefined = 'HH:MM:SS'
    return _shape_only(template, (17, course_id, reference, 0, 0, station, undefined, undefined, '0', [],
                                  2, offset, '0', undefined, undefined, (0, 0, 0, 0), '', 0.0, track))


def _track_policy(course, vehicles, categories):
    train = vehicles.get(text(course, 3))
    category = categories.get(text(train, 3)) if train is not None else None
    return (None, 0) if category is None else (text(category, 1), category.contents[23].value)


def _require_bound_reused_row(row, counts):
    need(counts[id(row)] == 1, 'Shared Timetable rows cannot be rebuilt')
    array = row.contents[9].value
    need(counts[id(array)] == 1 and all(counts[id(item)] == 1 for item in c.array(array)),
         'Shared Timetable Connection ownership cannot be rebuilt')
    need(row.contents[10].value & ~3 == 0, 'Unreviewed Timetable flags cannot be copied with stock semantics')
    for slot in (8, 12):
        value = text(row, slot)
        need(value is not None and value == str(int(value)) and -(2 ** 31) <= int(value) < 2 ** 31,
             'Noncanonical dwell or mean delay would be changed by the original copying setter')


def rebuild_timetable_from_primary_itinerary(plan, project, operation, *, publishing=False):
    names = {text(item, 1): item for item in project.dests}
    trains = plan.roots[plan.roles['trains']]
    vehicles = {text(row, 0): row for row in c.train_items(trains)}
    categories = {}
    for category in c.array(trains.contents[1].value):
        c.shape(category, 'OTTrainCategory', 19, CATEGORY_LAYOUT)
        name = text(category, 1)
        need(name and name not in categories, 'Ambiguous native Train Category')
        categories[name] = category
    counts = incoming_counts(plan.table)
    selections = operation['courses']
    selected_courses = [item['course_id'] for item in selections]
    need(len(selected_courses) == len(set(selected_courses)), 'Select each Course once')
    prepared, track_changes, receipts, geometry_cache = {}, [], [], {}
    revised_station_sequences = set()

    for item in selections:
        course_id, primary = item['course_id'], item['expected_primary_itinerary']
        course = plan.course(course_id)
        choices = c.array(course.contents[2].value)
        need(choices and c.text(choices[0]) == primary and primary in names,
             f'The reviewed primary Itinerary differs for {course_id!r}')
        old = plan.course_rows(course_id)
        old_signs = [text(row, 5) for row in old]
        need(old and old_signs == item['expected_existing_station_signs'] and all(
             row.contents[3].value == i and row.contents[4].value == len(old) - 1 for i, row in enumerate(old)),
             f'The existing ordered timetable rows differ for {course_id!r}')
        if primary not in geometry_cache:
            geometry_cache[primary] = _station_geometry(project, names[primary])
        nodes, ends, signs, evidence = geometry_cache[primary]
        need(1 <= len(signs) <= 10000 and set(signs) <= plan.stations.keys(),
             'Station selection requires known signs and a finite nonempty result')
        reference, offset = text(old[0], 2), old[0].contents[11].value
        need(all((text(row, 2), row.contents[11].value) == (reference, offset) for row in old),
             f'Timetable {course_id!r} needs a uniform original interval reference and offset')
        need(reference not in UNBOUND or offset == 0, 'An unbound interval requires zero offset')

        old_by_station = defaultdict(deque)
        for row in old:
            _require_bound_reused_row(row, counts)
            old_by_station[text(row, 5)].append(row)
        name, policy = _track_policy(course, vehicles, categories)
        replacement, changes = [], []
        for index, (node, sign) in enumerate(zip(nodes, signs, strict=True)):
            original = old_by_station[sign].popleft() if old_by_station[sign] else None
            track = track_id(node, ends, policy)
            if original is None:
                row = _new_row(old[0], course_id, sign, reference, offset, track)
            else:
                row = original
                if track and track != text(original, 18):
                    track_changes.append((row, track))
            replacement.append(row)
            changes.append({'new_index': index, 'old_index': None if original is None else original.contents[3].value,
                            'station_sign': sign, 'source_end': node, 'track_id': track or text(row, 18)})

        unmatched = sorted((row for queue in old_by_station.values() for row in queue),
                           key=lambda row: row.contents[3].value)
        removed = [{'index': row.contents[3].value, 'station_sign': text(row, 5)} for row in unmatched]
        if old_signs != signs:
            revised_station_sequences.add(course_id)
            prepared[course_id] = replacement
        receipts.append({'course_id': course_id, 'primary_itinerary': primary, 'category': name,
                         'track_name_policy': policy, 'station_selection': evidence,
                         'previous_station_signs': old_signs, 'new_station_signs': signs,
                         'visits': changes, 'removed_visits': removed,
                         'new_rows_with_undefined_planned_times': sum(row['old_index'] is None for row in changes)})

    need(sum(len(item['visits']) for item in receipts) <= 10000, 'This rebuild supports up to 10000 rows per action')
    dependency_report = {}
    connection_patches, interval_patches = [], []
    has_migrations = bool(operation.get('connection_migrations') or operation.get('interval_migrations'))
    need(revised_station_sequences or not has_migrations, 'Dependency migration requires at least one changed station sequence')
    if revised_station_sequences:
        connection_patches, interval_patches, dependency_report = plan_dependencies(
            plan, prepared, revised_station_sequences, operation, receipts,
        )
        binding = json.dumps({'table_before_sha256': writer.fingerprint(plan.table), 'rebuilds': receipts,
                              'dependencies': dependency_report}, sort_keys=True, ensure_ascii=False,
                             separators=(',', ':'), allow_nan=False)
        review_sha = sha(binding.encode('utf-8'))
        dependency_report['dependency_review_sha256'] = review_sha
        if has_migrations and publishing:
            need(operation.get('expected_dependency_review_sha256') == review_sha,
                 'Publishing rebuild dependency changes requires the exact successful preview review SHA-256')
    for row, track in track_changes:
        cf.settext(row, 18, track)
    for course_id, replacement in prepared.items():
        plan.reindex(course_id, replacement)
    apply_dependencies(plan, connection_patches, interval_patches)
    if revised_station_sequences:
        groups = defaultdict(list)
        for row in plan.rows().values():
            groups[text(row, 1)].append(row)
        for rows in groups.values():
            rows.sort(key=lambda row: row.contents[3].value)
        interval_owners = {row['course_id'] for row in dependency_report['intervals']}
        for root, family, parents in reference_families(groups, revised_station_sequences | interval_owners):
            family_timing(groups, root, family, parents)
    return {'rebuilds': receipts, 'dependency_review': dependency_report, 'native_update_workflow_observed': False}
