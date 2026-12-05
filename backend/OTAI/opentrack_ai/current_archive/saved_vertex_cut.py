"""Review the stock Cut impact and close its saved Route retirement transaction."""

import json

from . import catalogs, path_functions, route_factory, writer
from .bulk_route_retirement import _inventory, _key, _movement_key, _mutate
from .graph_references import incoming_counts
from .itinerary_lifecycle_tools import _check_course_references, _course_bindings, rebind_retiring_itinerary_choices
from .multi_document.core import ident, need, ref
from .multi_document.operations import exclusive
from .saved_geometry import _end_shape, _movement_manifest, model_id, position, project_from, selected
from .saved_signal_path_incident import rebind_whole_movement_speed_incidents, review_whole_movement_speed_rebindings
from .saved_signal_removal import _incident_impacts
from .saved_span_incident_rebinding import has_span_incidents, rebind_span_incidents, span_incident_bindings
from .saved_station_areas import station_model
from .saved_terminal_overlap import overlap_reference, set_overlap_reference, split_terminal_overlap
from .saved_track_topology import _cut_connector, _cut_fixed_graphics, _cut_station, cut_double_vertices, verify_cut
from .saved_vertex_cut_rules import apply_saved_rule_rebindings, review_saved_rule_bindings, verify_saved_rule_rebindings
from .station_operations import _snapshot
from .tools import sha
from .zero_generation import topology


def _reference(project, item):
    return {'document': project.owners[id(item)][0], **ref(item)}


def _departure(nodes, cut):
    # Stock informRoutesAboutCuttedEnd: retains a record when this is lastEnd.
    return any(key in cut for key in nodes[:-1])


def _review_station_and_ends(project, document, end_id, *, stock_placement=False):
    first = selected(project, document, end_id, 'OTEndModel', 'OTConnModel')
    second = selected(project, *project.related(project.key(first)), 'OTEndModel', 'OTConnModel')
    reviews = []
    for end in (first, second):
        _end_shape(end)
        station = end.contents[12].value
        kind = end.contents[20].value
        need(kind in (1, 2) and (station is not None or kind == 1),
             'The confirmed cut supports ordinary area members and native station reference Ends')
        fixed = None
        if stock_placement or end is first:
            fixed = _cut_fixed_graphics(project, document, end)
        else:
            need(all(end.contents[slot].value is None for slot in (6, 13)),
                 'A measured or decorated moving End requires its own placement contract')
        sign = None
        if station is not None:
            need(station_model(project, document, model_id(station)) is station,
                 'The original station reference is outside this worksheet')
            sign = path_functions.string(station.contents[7].value)
        row = {'end_id': model_id(end), **_cut_station(end), 'station_sign': sign, 'fixed_graphics': fixed}
        if connector := _cut_connector(project, end):
            row['connector'] = connector
        reviews.append(row)
    return (first, second), reviews


def _cut_connector_passages(project, nodes, affected):
    if not affected:
        return []
    return [(source, affected[source]) for node in nodes[:-1]
            if (source := project.related(node)) in affected]


def _retirement(project, cut, shunting_itinerary_requests, connector_route_requests):
    primary = [route for route in project.routes
               if writer.kind(project.model(project.owners[id(route)])) == 'OTEndModel']
    stock_route_ids = {_movement_key(project, route) for route in primary if _departure(project.route_view(route), cut)}
    affected = {}
    for key in cut:
        if writer.kind(project.model(key)) == 'OTConnModel':
            opposite = project.block_end(key)
            if opposite is not None:
                affected[key], affected[opposite] = opposite, key
    crossing = {}
    for route in primary:
        passages = _cut_connector_passages(project, project.route_view(route), affected)
        if passages:
            crossing[_movement_key(project, route)] = passages
    # A receiving half can occur only via actualRelated, even for an
    # internal connector with all the directed Route nodes on one worksheet.
    additional = crossing.keys() - stock_route_ids
    decisions = {_key(request['document'], request) for request in connector_route_requests}
    need(len(decisions) == len(connector_route_requests) and decisions <= additional,
         'Select only distinct connector-dependent Routes whose explicit retirement is required')
    route_ids = stock_route_ids | crossing.keys()
    routes, additional_rows = [], {}
    for route in primary:
        key = _movement_key(project, route)
        if key in route_ids:
            routes.append(route)
        if key in additional:
            passages = [{'source_connector': list(source), 'target_connector': list(target)}
                        for source, target in crossing[key]]
            additional_rows[key] = {'route': _reference(project, route), **passages[0],
                                    'affected_connector_passages': passages}
    continuations, continuations_rows = [], []
    for row in project.continuations:
        key = _key(row['source_document'], row['route'])
        if key in route_ids:
            fragment = project.owned((row['target_document'], row['target_connector']), 'OTRoute', key[1:])
            continuations.append(fragment)
            continuations_rows.append({**_reference(project, fragment), 'connector_end_id': row['target_connector']})

    paths = [path for path in project.paths_objects
             if any(_key(doc, link) in route_ids for doc, link in project.path_view(path)[1])]
    path_ids = {_movement_key(project, row) for row in paths}
    shuntings = []
    terminal_shuntings = []
    retiring_shunting = {}
    for (owner, name), nodes in project.shunting_movements.items():
        end = project.model(owner)
        collection = route_factory.wrapper(end.contents[16].value, 'OTShuntingList')
        item, = (value for value in collection if project._shunting_paths[id(value)] == (owner, name))
        if _departure(nodes, cut) or _cut_connector_passages(project, nodes, affected):
            shuntings.append(item)
            retiring_shunting[owner, name] = _reference(project, item)
        elif nodes[-1] in cut:
            terminal_shuntings.append(_reference(project, item))

    shunting_ids = {_movement_key(project, row) for row in shuntings}
    destinations, dependent_shunting_destinations = [], []
    requested = set(shunting_itinerary_requests)
    need(len(requested) == len(shunting_itinerary_requests), 'Duplicate Itinerary selected for Shunting retirement')
    for dest in project.dests:
        links = {_key(doc, link) for doc, link in project.dest_view(dest)[1]}
        if links & path_ids:
            destinations.append(dest)
        elif links & shunting_ids:
            reference = _reference(project, dest)
            dependent_shunting_destinations.append(reference)
            if reference['name'] in requested:
                destinations.append(dest)
    need(requested <= {row['name'] for row in dependent_shunting_destinations},
         'Select only an Itinerary whose direct Shunting reference would become unresolved')

    retired = {id(item) for item in (*routes, *continuations)}
    surviving_overlaps = {}
    terminal_routes = []
    for route in project.routes:
        if id(route) in retired:
            continue
        nodes = project.route_view(route)
        if route in primary and nodes[-1] in cut:
            terminal_routes.append(_reference(project, route))
        name = path_functions.string(route.contents[7].value)
        if name:
            anchor = route.contents[9].value
            terminal = nodes[-1]
            start = terminal if anchor == -1 else (terminal[0], anchor)
            if (start, name) in retiring_shunting:
                owner = project.owners[id(route)]
                surviving_overlaps[owner, ident(route)] = (route, retiring_shunting[start, name])

    report = {
        'routes': [_reference(project, item) for item in routes],
        'paths': [_reference(project, item) for item in paths],
        'itineraries': [_reference(project, item) for item in destinations],
        'shuntings': [_reference(project, item) for item in shuntings],
        'continuations': continuations_rows,
        'retained_terminal_routes': terminal_routes,
        'retained_terminal_shuntings': terminal_shuntings,
        'dependent_shunting_itineraries': dependent_shunting_destinations,
        'connector_route_retirements_requiring_explicit_review': list(additional_rows.values()),
    }
    unresolved = [row for row in dependent_shunting_destinations if row['name'] not in requested]
    blockers = [{'reason': 'itinerary_shunting_reference_requires_repair', 'itineraries': unresolved}] if unresolved else []
    unapproved_connectors = [row for key, row in additional_rows.items() if key not in decisions]
    if unapproved_connectors:
        blockers.append({'reason': 'connector_route_retirement_requires_review', 'routes': unapproved_connectors})
    return (*routes, *continuations), paths, destinations, shuntings, report, blockers, surviving_overlaps


def _overlap_key(request):
    route = request['route']
    return (route['document'], request['owner_end_id']), (route['name'], route['array_id'], route['start_id'])


def _review_overlaps(project, impacted, requests):
    changes = {}
    for request in requests:
        key = _overlap_key(request)
        need(key not in changes and key in impacted, 'Select one distinct retained Route whose Overlap is retiring')
        route, original_shunting = impacted[key]
        need(request['expected_shunting'] == original_shunting, 'The saved Overlap differs from its reviewed Shunting')
        replacement = request['replacement']
        if replacement is not None:
            reference = replacement['shunting']
            need(reference != original_shunting, 'The replacement must be a different retained Shunting')
            changes[key] = (route, (reference['name'], reference['start_id']), replacement)
        else:
            # Stock Clear Overlaps changes only the name and leaves the inert anchor.
            changes[key] = (route, ('', route.contents[9].value), None)

    dependencies = [
        {'route': _reference(project, route), 'owner_end_id': key[0][1],
         'expected_shunting': shunting, 'stored_anchor': route.contents[9].value}
        for key, (route, shunting) in impacted.items() if key not in changes
    ]
    return changes, dependencies


def _verify_rebound_overlaps(project, planned, expected):
    all_routes = {(project.owners[id(route)], ident(route)): route for route in project.routes}
    need({key: overlap_reference(route) for key, route in all_routes.items()} == expected,
         'A retained Route has a different saved Overlap than the reviewed result')
    receipts = []
    for key, (_, reference, replacement) in planned.items():
        route = all_routes[key]
        proof = None
        if replacement is not None:
            owner = key[0]
            complete = project.route_view(route)
            if writer.kind(project.model(owner)) == 'OTConnModel':
                match, = (item for item in project.continuations if item['fragment_object'] == id(route))
                source_ref = match['route']
                primary = project.owned((match['source_document'], source_ref['start_id']), 'OTRoute',
                                        (source_ref['name'], source_ref['array_id'], source_ref['start_id']))
                complete = project.route_view(primary)
            proof = split_terminal_overlap(project, route, replacement, complete)
        receipts.append({'route': _reference(project, route), 'owner_end_id': key[0][1],
                         'saved_reference': list(reference), 'replacement_overlap': proof})
    return receipts


def _course_blockers(project, document, courses, report):
    course_rows = _course_bindings(writer.load_next_compatible(courses)[0])
    _check_course_references(course_rows, {ident(item)[0] for item in project.dests})
    deleted = {row['name'] for row in report['itineraries']}
    blockers = []
    for course_id, (_, _, values) in course_rows.items():
        used = sorted(deleted & {catalogs.text(value) for value in values})
        if used:
            blockers.append({'reason': 'course_itinerary_rebind_required', 'course_id': course_id, 'itineraries': used})
    fragments = [dict(row, start_id=row['connector_end_id']) for row in report['continuations']
                 if row['start_id'] != row['connector_end_id']]
    incidents = [row for row in _incident_impacts(
        courses, document, None, report['routes'] + report['continuations'] + fragments,
        report['paths'] + report['shuntings'],
    ) if row['kind'] != 13]
    return blockers, incidents


def _affected_span_incidents(courses, project, retirement):
    if not has_span_incidents(courses):
        return [], {}
    bindings = span_incident_bindings(courses, project)
    retired_routes = {_key(row['document'], row) for row in retirement['routes']}
    retired_itineraries = {row['name'] for row in retirement['itineraries']}
    affected = {
        row['name']: row for row in bindings if row['type'] == 13 and (
            row['attachment']['itinerary'] in retired_itineraries
            or any(_key(ref['document'], ref) in retired_routes for ref in row['attachment']['routes'])
        )
    }
    return bindings, affected


def _remove_shuntings(project, shuntings, changes):
    removals = {}
    for item in shuntings:
        owner = project.owners[id(item)]
        removals.setdefault(owner, set()).add(id(item))
    for owner, removed in removals.items():
        root = project.roots[owner[0]]
        holder = project.model(owner).contents[16].value
        exclusive(root, holder)
        array = holder.contents[0].value
        original = path_functions.mutable_array(array)
        kept = [item for item in original if id(item) not in removed]
        need(len(original) - len(kept) == len(removed), 'Unable to retire each reviewed Shunting once')
        changes.contents(root, array, kept)


def _cut_selection(project, document, operation):
    if operation['action'] == 'cut_double_vertex':
        pair, station = _review_station_and_ends(project, document, operation['end_id'])
        return [(operation, pair)], station, {
            'selected_end_id': operation['end_id'],
            'second_position': [operation['second_x'], operation['second_y']],
        }

    selected_ids = operation['selected_end_ids']
    grid = operation['grid']
    offset = (float(topology.flt(2 * grid['x'], 'Native grid X offset')),
              float(topology.flt(-2 * grid['y'], 'Native grid Y offset')))
    planned, station, used, placements = [], [], set(), []
    for end_id in selected_ids:
        if end_id in used:
            continue
        pair, rows = _review_station_and_ends(project, document, end_id, stock_placement=True)
        origin = position(pair[1])
        target = [float(topology.flt(axis + delta, 'Native Cut offset'))
                  for axis, delta in zip(origin, offset, strict=True)]
        planned.append(({'end_id': end_id, 'second_x': target[0], 'second_y': target[1]}, pair))
        pair_ids = list(map(model_id, pair))
        used.update(pair_ids)
        station.extend(rows)
        placements.append({'selected_end_id': end_id, 'original_pair_ids': pair_ids,
                           'second_position': target})
    need(planned, 'The native Cut selection contains no double vertices')
    return planned, station, {
        'selected_end_ids': selected_ids, 'grid': grid, 'grid_offset': list(offset), 'selections': placements,
    }


def _protected_cut(project, document, planned, shapes, active_departures, *, stock_placement):
    root = project.roots[document]
    graphic_array = root.contents[2].value
    need(incoming_counts(root)[id(graphic_array)] == 1, 'The native graphic array has an unexpected observer')
    allowed = {(id(root), 2, 0)}
    for _, ends in planned:
        allowed.update((id(end), 8, 0) for end in ends)
        movable = (ends[1],) if stock_placement else (ends[1], ends[1].contents[11].value)
        allowed.update((id(obj), slot, 0) for obj in movable if obj is not None for slot in (2, 3))
    before = _snapshot(root)
    report = cut_double_vertices(
        project, document, [cut for cut, _ in planned], shapes, active_departures,
        inherit_station=True, stock_placement=stock_placement,
    )
    after = _snapshot(root)
    need(all(after.get(key) == value for key, value in before.items()
             if key not in allowed and key[0] != id(graphic_array)),
         'The geometry cut changed an existing native field outside pairing and chosen coordinates')
    return report


def _stock_unbound_pairs(project):
    return {project.key(model): project.related(project.key(model))
            for document in project.roots for model in project.ends(document)
            if project.is_stock_unbound_connector(model)}


def _internal_connector_names(project):
    return {
        project.key(model): path_functions.string(model.contents[25].value)
        for document in project.roots for model in project.ends(document)
        if writer.kind(model) == 'OTConnModel' and model.contents[27].value == 1
    }


def _review_internal_connector_names(project, cut, saved, requests):
    affected = {}
    for key in sorted(cut & saved.keys()):
        opposite = project.block_end(key)
        first, second = sorted((key, opposite))
        name = first[0]
        before = [saved[first], saved[second]]
        if before != [name, name]:
            group = name, first[1], second[1]
            affected[group] = {'document': name, 'connector_end_ids': list(group[1:]),
                               'stored_target_documents': before, 'native_target_document': name}
    approved = set()
    for request in requests:
        group = request['document'], *request['connector_end_ids']
        need(group in affected and group not in approved and
             list(request['stored_target_documents']) == affected[group]['stored_target_documents'],
             'Approve each affected native internal Connector pair once with its exact ordered stored names')
        approved.add(group)
    return list(affected.values()), [row for group, row in affected.items() if group not in approved]


def _apply_internal_connector_names(project, changes, previous, repairs):
    expected = dict(previous)
    for repair in repairs:
        name = repair['document']
        for end_id in repair['connector_end_ids']:
            key = name, end_id
            if previous[key] != name:
                group = project.model(key).contents[25]
                replacement = path_functions.fresh_string(group.value, name)
                changes.group(project.roots[name], group, [replacement])
                expected[key] = name
    return expected


def cut_reviewed_vertex(documents, document_paths, catalog, document, operation, shapes, courses, run):
    need(type(courses) is bytes and type(run) is bytes and type(shapes) is bytes,
         'A reviewed cut needs the complete bound CourseFile, run and shape donor')
    topology_options = {'allow_canonical_internal_connectors': True, 'allow_historical_internal_names': True,
                        'allow_stock_unbound_connectors': True}
    original = project_from(documents, document_paths, catalog, **topology_options)
    planned, station_ends, selection = _cut_selection(original, document, operation)
    cut = {original.key(end) for _, ends in planned for end in ends}
    approval = operation['reviewed_cut']
    shunting_itinerary_requests = approval.get('retire_shunting_itineraries', [])
    connector_route_requests = approval.get('retire_connector_routes', [])
    routes, paths, destinations, shuntings, retirement, blockers, impacted_overlaps = _retirement(
        original, cut, shunting_itinerary_requests, connector_route_requests,
    )
    old_connector_names = _internal_connector_names(original)
    old_unbound_pairs = _stock_unbound_pairs(original)
    connector_name_requests = approval.get('internal_connector_target_repairs', [])
    connector_name_repairs, unapproved_connector_names = _review_internal_connector_names(
        original, cut, old_connector_names, connector_name_requests,
    )
    if unapproved_connector_names:
        blockers.append({'reason': 'internal_connector_target_repair_requires_review',
                         'pairs': unapproved_connector_names})
    overlap_requests = approval.get('overlap_rebindings', [])
    overlap_edits, unresolved_overlaps = _review_overlaps(original, impacted_overlaps, overlap_requests)
    if unresolved_overlaps:
        blockers.append({'reason': 'retained_route_overlap_requires_review', 'routes': unresolved_overlaps})
    staged_courses, rebindings = rebind_retiring_itinerary_choices(
        original, courses, {row['name'] for row in retirement['itineraries']},
        operation['reviewed_cut'].get('course_rebindings', ()),
    )
    candidate_courses = staged_courses if staged_courses is not None else courses
    course_blockers, direct_impacts = _course_blockers(original, document, candidate_courses, retirement)
    blockers.extend(course_blockers)
    rule_requests = approval.get('saved_rule_route_rebindings', [])
    requested_rule_mode = approval.get('saved_rule_route_id_mode')
    rule_state, rule_review, rule_blockers, rule_edits = review_saved_rule_bindings(
        original, retirement['routes'], rule_requests, shuntings_retired=bool(retirement['shuntings']),
        requested_mode=requested_rule_mode,
    )
    blockers.extend(rule_blockers)
    direct_requests = approval.get('direct_incident_rebindings', [])
    reviewed_direct = review_whole_movement_speed_rebindings(direct_requests, direct_impacts)
    unresolved_direct = [row for row in direct_impacts if row['name'] not in reviewed_direct]
    if unresolved_direct:
        blockers.append({'reason': 'incident_rebind_required', 'incidents': unresolved_direct})
    old_span_incidents, affected_spans = _affected_span_incidents(courses, original, retirement)
    span_reviews = operation['reviewed_cut'].get('span_incident_rebindings', [])
    reviewed_spans = {row['name'] for row in span_reviews}
    need(len(reviewed_spans) == len(span_reviews) and reviewed_spans <= affected_spans.keys(),
         'Review each affected native Route-span Incident at most once')
    unresolved = [row for name, row in affected_spans.items() if name not in reviewed_spans]
    if unresolved:
        blockers.append({'reason': 'incident_span_rebind_required', 'incidents': unresolved})

    report = {
        'action': operation['action'], 'document': document, **selection,
        'station_ends': station_ends,
        'station_signs': sorted({row['station_sign'] for row in station_ends if row['station_sign']}),
        'retirement': retirement, 'course_rebindings': rebindings,
        'span_incident_rebinding_requests': span_reviews,
        'direct_incident_rebinding_requests': direct_requests,
        'overlap_rebinding_requests': overlap_requests,
        'shunting_itinerary_retirement_requests': shunting_itinerary_requests,
        'connector_route_retirement_requests': connector_route_requests,
        **({'internal_connector_name_repairs': connector_name_repairs,
            'internal_connector_target_repair_requests': connector_name_requests} if connector_name_repairs else {}),
        'saved_route_rule_review': rule_review,
        **({'saved_rule_route_rebinding_requests': rule_requests} if rule_requests else {}),
        **({'reviewed_saved_rule_id_mode': requested_rule_mode} if requested_rule_mode is not None else {}),
        'blockers': blockers, 'ready_for_confirmation': not blockers,
    }
    source_hashes = {
        'worksheets': {name: sha(raw) for name, raw in documents.items()}, 'dest': sha(catalog),
        'courses': sha(courses), 'run': sha(run), 'shapes': sha(shapes),
    }
    confirmation = sha(json.dumps({'sources': source_hashes, 'impact': report}, sort_keys=True,
                                  separators=(',', ':'), ensure_ascii=False, allow_nan=False).encode('utf-8'))
    review = operation['reviewed_cut'].get('review_sha256')
    report.update(review_sha256=confirmation, source_sha256=source_hashes, fresh_archive_reload_verified=False)
    if review is not None:
        need(review == confirmation, 'The cut impact review is missing, stale or does not bind this exact geometry')
        need(not blockers, f'Resolve the reviewed Cut dependency blockers: {blockers}')
    elif blockers or not (
        span_reviews or direct_requests or overlap_requests or shunting_itinerary_requests
        or connector_route_requests or connector_name_requests or rule_requests
    ):
        return {}, {**report, 'impact_only': True}

    before = _movement_manifest(original)
    expected_removed = {
        *(('route', original.owners[id(item)], ident(item)) for item in routes),
        *(('path', original.owners[id(item)], ident(item)) for item in paths),
        *(('itinerary', original.owners[id(item)], ident(item)) for item in destinations),
        *(('shunting', *original._shunting_paths[id(item)]) for item in shuntings),
    }
    expected_movements = {key: value for key, value in before.items() if key not in expected_removed}
    active_departures = {key for sequence, _, _ in expected_movements.values() for key in sequence[:-1]}
    expected_inventory = _inventory(original)
    expected_inventory['routes'] -= {(original.owners[id(item)], ident(item)) for item in routes}
    expected_inventory['paths'] -= {_movement_key(original, item) for item in paths}
    expected_inventory['itineraries'] -= {ident(item)[0] for item in destinations}
    dest_root, version = writer.load_next_compatible(catalog)
    retired_route_ids = {id(route) for route in routes}
    expected_overlaps = {(original.owners[id(route)], ident(route)): overlap_reference(route)
                         for route in original.routes if id(route) not in retired_route_ids}
    changes = _mutate(original, dest_root, routes, paths, destinations)
    expected_connector_names = _apply_internal_connector_names(
        original, changes, old_connector_names, connector_name_repairs,
    )
    rule_fingerprints = apply_saved_rule_rebindings(changes, rule_state, rule_edits)
    _remove_shuntings(original, shuntings, changes)
    for key, (route, reference, _) in overlap_edits.items():
        set_overlap_reference(route, reference, changes=changes, root=original.roots[key[0][0]])
        expected_overlaps[key] = reference
    stock_placement = operation['action'] == 'cut_double_vertices'
    geometry = _protected_cut(original, document, planned, shapes, active_departures, stock_placement=stock_placement)
    output = {name: writer.dump_verified(root, original.versions[name]) for name, root in original.roots.items()
              if name == document or id(root) in changes.touched}
    dest_output = writer.dump_verified(dest_root, version) if id(dest_root) in changes.touched else catalog
    checked = project_from({**documents, **output}, document_paths, dest_output, **topology_options)
    need(_internal_connector_names(checked) == expected_connector_names,
         'Cold read changed a saved internal Connector name outside the reviewed repairs')
    cut_pairs = dict(pair for row in geometry for pair in row['separated_pairs'])
    expected_unbound_pairs = {key: (document, cut_pairs[key[1]]) if key in cut else pair
                              for key, pair in old_unbound_pairs.items()}
    need(_stock_unbound_pairs(checked) == expected_unbound_pairs,
         'Cold read connected an originally unbound connector or changed an unreviewed local pairing')
    for row in geometry:
        verify_cut(checked, document, row, cut_pairs=cut_pairs)
    verify_saved_rule_rebindings(checked, rule_fingerprints)
    report['overlap_rebindings'] = _verify_rebound_overlaps(checked, overlap_edits, expected_overlaps)
    need(_inventory(checked) == expected_inventory and _movement_manifest(checked) == expected_movements,
         'Cold read changed a Route, Path, Itinerary or Shunting outside the exact Cut retirement closure')
    _check_course_references(_course_bindings(writer.load_next_compatible(candidate_courses)[0]),
                             {ident(item)[0] for item in checked.dests})
    span_receipts = []
    if span_reviews or direct_requests:
        original_graph = project_from(documents, document_paths, catalog, **topology_options)
    if span_reviews:
        candidate_courses, span_receipts = rebind_span_incidents(
            candidate_courses, original_graph, checked, span_reviews, original_courses=courses,
        )
    elif old_span_incidents:
        need(old_span_incidents == span_incident_bindings(candidate_courses, checked),
             'A saved Incident changes its exact physical attachment after this Cut')
    report['span_incident_rebindings'] = span_receipts
    direct_receipts = []
    if direct_requests:
        candidate_courses, direct_receipts = rebind_whole_movement_speed_incidents(
            candidate_courses, original_graph, checked, direct_requests, reviewed_direct,
        )
    report['direct_incident_rebindings'] = direct_receipts
    if review is None:
        return {}, {**report, 'impact_only': True}
    if dest_output != catalog:
        output['$dest_catalog'] = dest_output
    if candidate_courses != courses:
        output['$course_catalog'] = candidate_courses
    details = {'cuts': geometry} if stock_placement else geometry[0]
    return output, {**report, **details, 'impact_only': False, 'fresh_archive_reload_verified': True}

