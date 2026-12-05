"""Verify that a local staged Shunting still gives its named Route Overlaps exact protection."""

from collections import defaultdict

from . import path_functions, route_factory, writer
from .multi_document.core import ident, need
from .route_edit_tools import _route_shape
from .saved_junction_reroute import _identity, _route_edge_keys
from .saved_junction_safety_merge import _route_overlaps
from .saved_local_junction_reroute import _compose_leaf, _continuations
from .saved_terminal_overlap import _edge_locking_resources, _read_terminal_overlap, overlap_reference
from .saved_track_replacement import _protection_manifest
from .shunting_lifecycle_tools import _find, _owned_body


def _route_label(key):
    _, owner, identity = key
    return {'document': owner[0], 'name': identity[0], 'array_id': identity[1], 'start_id': identity[2]}


def _fragment_label(owner):
    return {'document': owner[0], 'end_id': owner[1]}


def _resource_geometry(project, movement, document, end_ids, edge_ids):
    sequence = movement[0]
    keys = _route_edge_keys(project, movement)
    need(sequence == [(document, number) for number in end_ids]
         and keys == [(document, number) for number in edge_ids],
         'The named Overlap does not use the exact reviewed ordered local Ends and Edges')

    first_edges, elements, representatives = {}, [], []
    for key in keys:
        edge = project.model(key)
        left = edge.contents[7].value.contents[7].value
        right = edge.contents[8].value.contents[7].value
        need(left is not None and left is right, 'A named Overlap Edge must have one exact Safety Element')
        element = project.key(left)
        need(element[0] == document, 'The named Overlap cannot reserve a nonlocal Safety Element')
        elements.append(element[1])
        representatives.append(first_edges.setdefault(element, key[1]))
    return elements, representatives


def _review_no_reentry(project, route_nodes, overlap_nodes):
    earlier = set(route_nodes[:-1])
    earlier.update(project.related(end) for end in route_nodes[:-1])
    earlier.update(project.actual_related(end) for end in route_nodes[:-1])
    earlier.add(project.related(route_nodes[-1]))
    need(earlier.isdisjoint(overlap_nodes[1:]),
         'The named Overlap returns to a physical vertex already used by its Route')


def _route_locking_review(project, movements, route, shunting):
    route_nodes, overlap_nodes = movements[route][0], movements[shunting][0]
    need(route_nodes[-1] == overlap_nodes[0] == shunting[1],
         'A named Overlap must still begin at the exact expanded terminal of every carrier Route')
    _review_no_reentry(project, route_nodes, overlap_nodes)
    a, b = (set(_route_edge_keys(project, movements[key])) for key in (route, shunting))
    need(a and b and a.isdisjoint(b), 'A Route and its Overlap must use distinct physical Edges')
    reserved, excluded = _edge_locking_resources(project, a)
    overlap_reserved, overlap_excluded = _edge_locking_resources(project, b)
    need((reserved | excluded).isdisjoint(overlap_reserved | overlap_excluded),
         'A named Overlap collides with its Route through Safety Elements or Edge exclusions')
    return {'route': _route_label(route), 'route_safety_elements': sorted(reserved),
            'route_excluded_safety_elements': sorted(excluded),
            'overlap_safety_elements': sorted(overlap_reserved), 'overlap_excluded_safety_elements': sorted(overlap_excluded)}


def _bindings(project, movements, routes, shunting, expected, *, receiving_archive=False, synchronized_carrier=None):
    continuations = _continuations(project)
    flags = defaultdict(list)
    for route in project.routes:
        owner = project.owners[id(route)]
        flags[owner].append(route.contents[_route_shape(route)].value)
    records = {}
    for key in sorted(routes):
        _, owner, identity = key
        terminal = movements[key][0][-1]
        need(terminal == shunting[1], 'The reviewed Route names an Overlap at a nonterminal anchor')
        fragment_owners = [owner]
        if key in continuations:
            fragment_owners.append(continuations[key][1])
        need(not receiving_archive or key in continuations,
             'A receiving archive reference must belong to one reviewed continued Route')
        reviewed_owner = continuations[key][1] if receiving_archive else owner
        named = []
        for fragment in fragment_owners:
            route = project.owned(fragment, 'OTRoute', identity)
            need(key == synchronized_carrier or not route.contents[_route_shape(route)].value & 1,
                 'A named Overlap on a synchronized reservation chain needs independent review')
            name, anchor = overlap_reference(route)
            if name:
                need(fragment == reviewed_owner and name == shunting[2] and anchor in (-1, terminal[1]),
                     'Preserve the exact Overlap name and terminal anchor in the approved native fragment')
                named.append((fragment, anchor))
        need(key == synchronized_carrier or not any(value & 1 for value in flags.get(terminal, ())),
             'A following synchronized Route prevents a standalone terminal Overlap review')
        need(len(named) == 1, 'A carrier Route must store exactly one named Overlap reference')
        records[key] = named[0]
    need(records == expected, 'Review every carrier Route, original fragment owner and stored Overlap anchor exactly once')
    return records


def _snapshot(project, movements, overlaps, shunting, review, *, after, receiving_archive=False,
              synchronized_carrier=None):
    choices = {route for route, key in overlaps.items() if key == shunting}
    approved = {}
    for binding in review['route_bindings']:
        route = _identity('route', binding['route']['document'], binding['route'])
        fragment = binding['fragment_owner']
        need(route not in approved, 'Review each native Route Overlap reference once')
        approved[route] = (fragment['document'], fragment['end_id']), binding['expected_stored_anchor_id']
    need(choices and choices == approved.keys(), 'Review the complete original carrier Route inventory for the named Overlap')
    if synchronized_carrier is not None:
        need(not receiving_archive and choices == {synchronized_carrier},
             'A synchronized Overlap must have one exact primary carrier')
    bindings = _bindings(project, movements, choices, shunting, approved, receiving_archive=receiving_archive,
                         synchronized_carrier=synchronized_carrier)

    fields = 'new' if after else 'old'
    end_ids = review[f'expected_{fields}_end_ids']
    edge_ids = review[f'expected_{fields}_edge_ids']
    elements, representatives = _resource_geometry(project, movements[shunting], shunting[1][0], end_ids, edge_ids)
    if after:
        need(representatives == review['expected_new_safety_representative_edge_ids'],
             'The named Overlap Safety Element grouping changed from the reviewed replacement')
    else:
        need(elements == review['expected_old_safety_element_ids'],
             'The original named Overlap Safety Element identities or order changed')
    primary = next(iter(bindings))
    profile = _read_terminal_overlap(project, movements[primary][0], {'shunting': review['shunting'], 'edge_ids': edge_ids})
    locks = [_route_locking_review(project, movements, route, shunting) for route in sorted(choices)]
    return {**profile, 'safety_element_ids': elements, 'safety_representative_edge_ids': representatives,
            'route_bindings': [{'route': _route_label(route), 'fragment_owner': _fragment_label(fragment),
                                'stored_anchor_id': anchor}
                               for route, (fragment, anchor) in bindings.items()],
            ('archived_walk_disjointness' if receiving_archive else 'protection_conflicts_reviewed'): locks}


def prepare_named_overlap_revisions(project, before, selections, reviews):
    overlaps = _route_overlaps(project, before) if selections or reviews else {}
    selected = set(selections)
    targets = selected.intersection(overlaps.values())
    planned = {}
    for row in reviews:
        ref = row['shunting']
        key = _compose_leaf(project, before, 'path', ref['document'], ref)
        need(key in targets and key not in planned, 'Review each selected named Overlap Shunting once')
        planned[key] = row
    need(planned.keys() == targets, 'Migrating a local Shunting used as a named Route Overlap requires explicit reservation review')
    return {key: (row, _snapshot(project, before, overlaps, key, row, after=False)) for key, row in planned.items()}


def plan_named_overlap_replacements(project, expected, review):
    for key, (row, _) in review.items():
        _, representatives = _resource_geometry(project, expected[key], key[1][0], row['expected_new_end_ids'],
                                                 row['expected_new_edge_ids'])
        need(representatives == row['expected_new_safety_representative_edge_ids'],
             'The replacement must give the named Overlap its exact reviewed Safety Element grouping')


def verify_named_overlap_replacements(project, expected, review):
    if not review:
        return []
    overlaps = _route_overlaps(project, expected)
    result = []
    for key, (row, before) in review.items():
        after = _snapshot(project, expected, overlaps, key, row, after=True)
        need(all(after[name] == before[name] for name in ('shunting', 'route_bindings', 'release_time_s',
                                                         'reservation_time_s', 'shunting_speed_kmh')),
             'Cold read changed the original Overlap identity, owner or timing')
        result.append({'before': before, 'after': after})
    return result


def _retained_resource_footprint(project, document, edge_ids):
    protected_edges = [(document, number) for number in edge_ids]
    elements, excluded = _edge_locking_resources(project, protected_edges)
    original_links = []
    for key in protected_edges:
        edge = project.model(key)
        original_links.append({
            'edge': key,
            'exclusions': [project.key(node) if node is not None else None
                           for node in (edge.contents[13].value, edge.contents[14].value)],
            'distance_gradient_and_curve': tuple(edge.contents[9].values),
            'speed_table_sha256': writer.fingerprint(edge.contents[16].value),
        })
    membership = []
    for key in sorted(elements | excluded):
        members = path_functions.mutable_array(project.model(key).contents[7].value)
        membership.append({
            'safety_element': key,
            'members': [{
                'end': project.key(end),
                'edges': [project.key(leg) if leg is not None else None
                          for leg in (end.contents[9].value, end.contents[10].value)],
            } for end in sorted(members, key=project.key)],
        })
    return {'protected_edge_profiles': original_links, 'locked_resource_membership': membership}


def _retained_shunting_state(project, reference):
    document = reference['document']
    path = _find(project, document, reference)
    _, body, _ = _owned_body(project, path, reference, document)
    owner = document, reference['start_id']
    protections = _protection_manifest(project, document)
    return {
        'automatic_path': path_functions.info(path),
        'shunting_identity': ident(body),
        'description': path_functions.string(body.contents[3].value),
        'indication_codes': [item.contents[0].value
                             for item in route_factory.wrapper(body.contents[4].value, 'OTSigIndList')],
        'protection': protections[owner, 'OTShunting', ident(body)],
    }


def _retained_terminal_snapshot(project, movements, overlaps, shunting, spec, receiving_archive, synchronized_carrier):
    # The stock simulator combines explicit named protection with the terminal
    # End's implicit dLink walk. The retained named-only case freezes one path.
    departure = project.model(project.actual_related(shunting[1]))
    need(all(edge is None or edge.contents[9].values[5] == 1
             for edge in (departure.contents[9].value, departure.contents[10].value)),
         'An additional implicit terminal Slip needs a separate complete protection walk review')
    profile = _snapshot(project, movements, overlaps, shunting, spec, after=False, receiving_archive=receiving_archive,
                        synchronized_carrier=synchronized_carrier)
    return {
        **profile,
        **_retained_resource_footprint(project, shunting[1][0], spec['expected_old_edge_ids']),
        'saved_shunting_state': _retained_shunting_state(project, spec['shunting']),
    }


def prepare_retained_terminal_overlap(project, before, route, spec, *, receiving_archive=False, synchronized_carrier=None):
    ref = spec['shunting']
    shunting = _compose_leaf(project, before, 'path', ref['document'], ref)
    overlaps = _route_overlaps(project, before)
    need(overlaps.get(route) == shunting and before[route][0][-1] == shunting[1],
         'The retained named Overlap must resolve at this Route’s original expanded terminal')
    need(synchronized_carrier is None or synchronized_carrier == route, 'Select the original synchronized Overlap carrier')
    if receiving_archive:
        need({key for key, target in overlaps.items() if target == shunting} == {route},
             'An archive-only Overlap must have one exact receiving-fragment reference')
    return {
        'review': spec, 'shunting': shunting, 'movement': before[shunting],
        'receiving_archive': receiving_archive, 'synchronized_carrier': synchronized_carrier,
        'before': _retained_terminal_snapshot(project, before, overlaps, shunting, spec, receiving_archive,
                                              synchronized_carrier),
    }


def verify_retained_terminal_overlap(project, expected, review):
    shunting = review['shunting']
    need(expected[shunting] == review['movement'],
         'A receiving-fragment edit may retain an Overlap but cannot also change its Shunting movement')
    after = _retained_terminal_snapshot(
        project, expected, _route_overlaps(project, expected), shunting, review['review'], review['receiving_archive'],
        review['synchronized_carrier'],
    )
    before = review['before']
    route_specific = {'protection_conflicts_reviewed', 'archived_walk_disjointness'}
    need(all(after[name] == value for name, value in before.items() if name not in route_specific),
         'The original named Overlap walk, locking footprint, timing or carrier bindings changed')
    role = ('receiving_fragment_archival_reference' if review['receiving_archive']
            else 'primary_route_terminal_overlap')
    return {'before': before, 'after': after, 'stock_reference_role': role, 'native_reservation_observed': False}
