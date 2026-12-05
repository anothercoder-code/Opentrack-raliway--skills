"""Preview and apply the stock Delete all Routes cascade within a bound project."""

import json

from . import catalogs, path_functions as paths, route_factory, writer
from .graph_references import incoming_counts
from .itinerary_lifecycle_tools import _catalog_array, _check_course_references, _course_bindings
from .itinerary_lifecycle_tools import _owner_array as itinerary_owner_array
from .movement_edits import _movement_project
from .multi_document.core import ident, ref
from .multi_document.operations import exclusive
from .path_lifecycle_tools import Changes
from .route_lifecycle_tools import _owner_array as route_owner_array
from .saved_signal_removal import _incident_impacts
from .tools import sha


ROUTE_SIGNALS = {1, 2, 24, 25, 26}
require = route_factory.require


def _key(document, reference):
    return document, reference['name'], reference['array_id'], reference['start_id']


def _movement_key(project, movement):
    return _key(project.owners[id(movement)][0], ref(movement))


def _source_routes(project, target, selected):
    selection = set(selected)
    require(len(selection) == len(selected), 'Duplicate selected End ID')
    require(selection <= {project.key(end)[1] for end in project.ends(target)},
            'A selected ID is not a directional End in the active document')
    starts, routes = [], []
    for end in project.ends(target):
        if writer.kind(end) != 'OTEndModel':
            continue
        start = project.key(end)[1]
        if selection and start not in selection:
            continue
        signal = end.contents[11].value
        if signal is not None and signal.contents[8].values[0] in ROUTE_SIGNALS:
            starts.append(start)
            holder = end.contents[15].value
            if holder is not None:
                routes.extend(reversed(route_factory.wrapper(holder, 'OTRouteList')))
    return starts, routes


def _cascade(project, target, selected, courses, *, include_terminating=False):
    starts, routes = _source_routes(project, target, selected)
    terminating = []
    if include_terminating:
        require(len(selected) == 1 and selected[0] in starts,
                'A confirmed Signal cascade requires one selected main or combined Signal')
        end_key = (target, selected[0])
        originating = {id(route) for route in routes}
        for route in reversed(project.routes):
            owner = project.owners[id(route)]
            if (id(route) not in originating and writer.kind(project.model(owner)) == 'OTEndModel'
                    and project.route_view(route)[-1] == end_key):
                terminating.append(route)
        routes.extend(terminating)
    route_ids = {_movement_key(project, route) for route in routes}
    route_rows = [{'document': project.owners[id(route)][0], **ref(route)} for route in routes]
    fragments = []
    for item in project.continuations:
        key = _key(item['source_document'], item['route'])
        if key in route_ids:
            owner = item['target_document'], item['target_connector']
            fragments.append(project.owned(owner, 'OTRoute', key[1:]))
    path_rows, path_objects = [], []
    for movement in project.paths_objects:
        linked = [dict(document=doc, **reference) for doc, reference in project.path_view(movement)[1]
                  if _key(doc, reference) in route_ids]
        if linked:
            path_objects.append(movement)
            path_rows.append({'document': project.owners[id(movement)][0], **ref(movement),
                              'removed_routes': linked})
    path_ids = {_movement_key(project, movement) for movement in path_objects}
    dest_rows, dest_objects = [], []
    for movement in project.dests:
        linked = [dict(document=doc, **reference) for doc, reference in project.dest_view(movement)[1]
                  if _key(doc, reference) in path_ids]
        if linked:
            dest_objects.append(movement)
            dest_rows.append({'document': project.owners[id(movement)][0],
                              'name': paths.string(movement.contents[1].value), 'removed_paths': linked})
    fragment_rows = [{'document': project.owners[id(item)][0], **ref(item),
                      'connector_end_id': project.owners[id(item)][1]} for item in fragments]
    blockers = []
    if routes and courses is not None:
        bound = _course_bindings(writer.load_next_compatible(courses)[0])
        _check_course_references(bound, {paths.string(dest.contents[1].value) for dest in project.dests})
        dest_names = {row['name'] for row in dest_rows}
        for course_id, (_, _, values) in bound.items():
            used = sorted(dest_names & {catalogs.text(value) for value in values})
            if used:
                blockers.append({'reason': 'course_itinerary_rebind_required', 'course_id': course_id,
                                 'itineraries': used})
        remote_incident_rows = [{key: value for key, value in row.items() if key != 'connector_end_id'}
                                for row in fragment_rows]
        remote_incident_rows.extend({**row, 'start_id': fragment['connector_end_id']}
                                    for row, fragment in zip(tuple(remote_incident_rows), fragment_rows, strict=True)
                                    if row['start_id'] != fragment['connector_end_id'])
        incidents = _incident_impacts(courses, target, None, route_rows + remote_incident_rows, path_rows)
        if incidents:
            blockers.append({'reason': 'incident_rebind_required', 'incidents': incidents})
    if routes:
        rules = [name for name, root in project.roots.items() if any(
            writer.kind(obj) in ('OTRouteRuleSet', 'OTRouteExclusionCondition') for obj in writer.objects(root))]
        if rules:
            blockers.append({'reason': 'route_rules_need_review', 'documents': rules})
    report = {
        'target_document': target, 'requested_end_ids': selected,
        'scope': 'selected_ends' if selected else 'all_route_starts_in_active_document',
        'eligible_start_end_ids': starts, 'routes': route_rows, 'paths': path_rows,
        'itineraries_and_dest_info': dest_rows, 'continuations': fragment_rows,
        'blockers': blockers, 'native_runtime_verified': False,
    }
    if include_terminating:
        report['scope'] = 'confirmed_signal_family_cascade'
        report['terminating_routes'] = [{'document': project.owners[id(route)][0], **ref(route)} for route in terminating]
    return (*routes, *fragments), path_objects, dest_objects, report


def _inventory(project):
    return {
        'routes': {(project.owners[id(route)], ident(route)) for route in project.routes},
        'paths': {_movement_key(project, movement) for movement in project.paths_objects},
        'itineraries': {paths.string(dest.contents[1].value) for dest in project.dests},
    }


def _mutate(project, catalog, routes, movements, destinations):
    changes = Changes()
    removals = {}
    counts = {name: incoming_counts(root) for name, root in project.roots.items()}

    def remove(root, array, item):
        record = removals.setdefault(id(array), (root, array, set()))
        require(record[0] is root and id(item) not in record[2], 'Ambiguous native list ownership during deletion')
        record[2].add(id(item))

    for route in routes:
        owner = project.owners[id(route)]
        remove(project.roots[owner[0]], route_owner_array(project, owner, counts), route)
    for movement in movements:
        owner = project.owners[id(movement)]
        root = project.roots[owner[0]]
        holder = project.model(owner).contents[17].value
        exclusive(root, holder)
        remove(root, holder.contents[0].value, movement)
    for destination in destinations:
        document = project.owners[id(destination)][0]
        root = project.roots[document]
        owner_array, _ = itinerary_owner_array(root, destination)
        remove(root, owner_array, destination)
    if destinations:
        cat_array, rows, cat_counts = _catalog_array(catalog)
        by_name = {paths.string(row.contents[1].value): row for row in rows}
        for destination in destinations:
            row = by_name[paths.string(destination.contents[1].value)]
            require(cat_counts[id(row)] == 1, 'Unexpected Destination catalog row owner')
            remove(catalog, cat_array, row)

    for root, array, removed in removals.values():
        old = paths.mutable_array(array)
        kept = [item for item in old if id(item) not in removed]
        require(len(old) - len(kept) == len(removed), 'Unable to retire every reviewed object exactly once')
        changes.contents(root, array, kept)
    return changes


def retire_routes_at_starts(documents, document_paths, catalog, target, selected, courses, run, *,
                            review, preview, include_terminating=False):
    project = _movement_project(documents, document_paths, catalog)
    routes, movements, destinations, report = _cascade(
        project, target, selected, courses, include_terminating=include_terminating,
    )
    source_hashes = {'run': sha(run), 'dest': sha(catalog),
                     'courses': sha(courses) if courses is not None else None,
                     'worksheets': {name: sha(raw) for name, raw in documents.items()}}
    label = sha(json.dumps({'inputs': source_hashes, 'impact': report}, ensure_ascii=False,
                           sort_keys=True, separators=(',', ':'), allow_nan=False).encode('utf-8'))
    report.update(operation='delete_at_starts', review_sha256=label, source_sha256=source_hashes,
                  fresh_archive_reload_verified=False)
    if not preview:
        require(review == label, 'Route deletion impact review is missing or stale')
        require(not report['blockers'], f"Resolve reviewed Route deletion blockers: {report['blockers']}")
    if not routes or report['blockers']:
        return {}, None, report

    cat_root, cat_version = writer.load_next_compatible(catalog)
    expected = _inventory(project)
    expected['routes'] -= {(project.owners[id(item)], ident(item)) for item in routes}
    expected['paths'] -= {_movement_key(project, item) for item in movements}
    expected['itineraries'] -= {paths.string(item.contents[1].value) for item in destinations}
    roots = [*project.roots.values(), cat_root]
    original = [writer.fingerprint(root) for root in roots]
    changes = _mutate(project, cat_root, routes, movements, destinations)
    try:
        outputs = {doc: writer.dump_verified(root, project.versions[doc])
                   for doc, root in project.roots.items() if id(root) in changes.touched}
        new_catalog = writer.dump_verified(cat_root, cat_version) if id(cat_root) in changes.touched else None
        checked = _movement_project({**documents, **outputs}, document_paths, new_catalog or catalog)
        require(_inventory(checked) == expected, 'Reopened movement inventory differs from the reviewed removal')
    finally:
        changes.restore()
    require([writer.fingerprint(root) for root in roots] == original,
            'Route retirement affected an object outside the reviewed lists')
    report['fresh_archive_reload_verified'] = True
    return outputs, new_catalog, report
