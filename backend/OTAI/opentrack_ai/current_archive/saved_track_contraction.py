"""Contraction of an ordinary double vertex using stock Shift+Delete profiles."""

from itertools import product
import math
from pathlib import PureWindowsPath

from . import native_occupation_groups, path_functions, route_factory, writer
from .graph_references import reference_inventory
from .multi_document.core import ident, need
from .route_edit_tools import _change_route_fragment
from .saved_geometry import (
    _end_shape, _movement_items, _movement_manifest, _selected_elements, _set_element_members,
    _speed_table, model_id, selected,
)
from .saved_track_replacement import _protection_manifest
from .saved_track_topology import _merge_edge_state, _replace_models
from .zero_generation.topology import flt


def _other_end(edge, end):
    first, second = (edge.contents[slot].value for slot in (7, 8))
    need(end in (first, second), 'An original Edge lacks its selected directional End')
    return second if first is end else first


def _old_legs(project, document, ends, expected_ids):
    root = project.roots[document]
    counts = reference_inventory(root)[1]
    legs = []
    for end in ends:
        _end_shape(end)
        need(end.contents[20].value == 1 and all(end.contents[slot].value is None for slot in (6, 11, 13))
             and end.contents[23].values == [0, 0],
             'Contract only ordinary Ends without attached graphics, signals, instruments or detector flags')
        need(all(not route_factory.wrapper(end.contents[slot].value, kind) for slot, kind in
                 ((15, 'OTRouteList'), (16, 'OTShuntingList'), (17, 'OTPathList'))),
             'A removed End owns a Route, Path or Shunting and needs explicit boundary migration')
        edges = [end.contents[slot].value for slot in (9, 10) if end.contents[slot].value is not None]
        need(edges, 'A terminal half with no track has no native contraction. Use Delete Vertex for an isolated pair')
        side = []
        for edge in edges:
            need(counts[id(edge)] == 3 and all(edge.contents[slot].value is None for slot in (6, 13, 14)),
                 'A retired Edge has a label, exclusion link or another archived observer')
            need(all(map(math.isfinite, edge.contents[9].values[2:4]))
                 and all(map(math.isfinite, edge.contents[10].values))
                 and edge.contents[11].value in (0, 1, 2, 3),
                 'Expected a finite native Edge profile with reviewed flags')
            _speed_table(edge)
            for group in edge.contents[17:19]:
                supply = group.value
                need(supply is None or (writer.kind(supply) == 'OTPowerSupplyModel'
                     and project.byid[document].get(model_id(supply)) is supply),
                     'An original Edge has an unrecognized supply or propulsion reference')
            outer = _other_end(edge, end)
            _end_shape(outer)
            need(writer.kind(outer) == 'OTEndModel' and outer not in ends,
                 'Connector terminals and self-loop tracks need another contract')
            side.append((edge, outer))
        legs.append(side)
    found_ids = [model_id(edge) for side in legs for edge, _ in side]
    need(len(set(found_ids)) == len(found_ids) and found_ids == expected_ids,
         'Reviewed original Edge IDs must match first and second legs on the selected side, then its paired side')
    outer_ids = [min(model_id(outer), project.related(project.key(outer))[1]) for side in legs for _, outer in side]
    need(len(outer_ids) == len(set(outer_ids)), 'The external legs share a logical vertex; contraction would create parallel or folded track')
    for name, graph in project.roots.items():
        for group in native_occupation_groups.records(graph, name):
            group_doc = PureWindowsPath(group['saved_document']).name.casefold().removesuffix('.opentrack')
            if group_doc == document.casefold() or name == document:
                need(not set(found_ids).intersection(group['edge_ids']),
                     f'Saved occupation monitor {group["name"]!r} refers to a retired Edge')
    return legs


def _native_paths(legs):
    left, right = legs
    rows = []
    swap = left[0][0].contents[8].value is left[0][1]
    first_length = left[0][0].contents[9].values[1] + right[0][0].contents[9].values[1]
    for (i, (incoming, start)), (j, (outgoing, finish)) in product(enumerate(left), enumerate(right)):
        # In 0x4b6458 the common End is the last selected half. The Edge
        # donors differ by branch case; both far legs of 2×2 copy right[0].
        if len(left) == 2 and len(right) == 2:
            donor = left[0][0] if i == 0 else right[0][0]
        elif len(right) == 2:
            donor = outgoing
        else:
            donor = incoming
        length_a, length_b = (edge.contents[9].values[1] for edge in (incoming, outgoing))
        length = length_a + length_b
        need(0 < length <= 2147483647, 'The contracted track length exceeds native signed range')
        gradient_a = incoming.contents[9].values[3]
        gradient_b = outgoing.contents[9].values[3]
        rise_a = (gradient_a if incoming.contents[7].value is start else -gradient_a) * length_a / 1000
        rise_b = (gradient_b if outgoing.contents[8].value is finish else -gradient_b) * length_b / 1000
        if len(right) == 1:
            rise = flt(rise_a + rise_b, 'Native combined rise')
        else:
            rise = flt(rise_a, 'Native incoming rise') + (flt(rise_b, 'Native outgoing rise') if j == 0 else rise_b)
        # The stock second leg of 2×1 and first-to-second leg of 1×2 or 2×2
        # divide by the first path length rather than their own path length.
        denominator = first_length if (i, j) == (0, 1) or (len(right) == 1 and i == 1) else length
        gradient = flt((-1 if swap else 1) * rise / denominator * 1000, 'Native contraction slope')
        rows.append((incoming, outgoing, donor, start, finish, length, gradient, swap))
    return rows


def _new_edge(row, identity):
    _, _, donor, start, finish, length, gradient, swap = row
    edge = path_functions.clone(donor)
    edge.contents[0].value = identity
    for slot in (1, 2, 3):
        edge.contents[slot].value = flt(0, 'New native Edge graphic location')
    edge.contents[4].value = edge.contents[5].value = 0
    edge.contents[7].value, edge.contents[8].value = (finish, start) if swap else (start, finish)
    edge.contents[9].values[1] = length
    edge.contents[9].values[3] = gradient
    # The native constructor supplies these defaults and initDataFromEdge does not copy them.
    edge.contents[10].values[:] = [flt(100, 'Native wire section'), flt(40, 'Native tunnel section')]
    edge.contents[15].value = path_functions.clone(donor.contents[15].value)
    speeds = path_functions.clone(donor.contents[16].value)
    for index in range(2, len(speeds.contents), 2):
        speeds.contents[index].value = path_functions.clone(speeds.contents[index].value)
    edge.contents[16].value = speeds
    return edge


def _check_outer_slots(project, rows, old_edges):
    outer = tuple(dict.fromkeys(end for row in rows for end in row[3:5]))
    available = {
        end: [edge for slot in (9, 10) if (edge := end.contents[slot].value) is not None and edge not in old_edges]
        for end in outer
    }
    for row in rows:
        start, finish = row[3:5]
        need(not any(_other_end(edge, start) is finish for edge in available[start]),
             'OpenTrack skips a duplicate connection between retained Ends. No partial contraction is published')
    for end in outer:
        count = sum(end in row[3:5] for row in rows)
        need(len(available[end]) + count <= 2,
             f'Contraction would add a third track to directional End {project.key(end)[1]}')
    return outer, available


def _rewrite_movements(project, document, ends, before, *, confirmed):
    removed_keys = {project.key(end) for end in ends}
    active = {identity for identity, (sequence, _, _) in before.items() if removed_keys.intersection(sequence)}
    need(not active or confirmed, 'The double vertex is in use. Set rebind_movements after reviewing distances and replacement profiles')
    for identity in active:
        sequence = before[identity][0]
        need(sequence[0] not in removed_keys and sequence[-1] not in removed_keys,
             f'The deleted pair starts or ends saved {identity[0]} {identity[2]!r}')
    if not active:
        return []

    counts = reference_inventory(project.roots[document])[1]
    changed = []
    for owner, movement in _movement_items(project):
        if owner[0] != document:
            continue
        array = movement.contents[0].value
        nodes = path_functions.mutable_array(array)
        surviving = [node for node in nodes if node not in ends]
        if len(surviving) == len(nodes):
            continue
        need(nodes[0] in surviving and nodes[-1] in surviving,
             'A stored local movement fragment starts or ends at a removed End')
        kind = writer.kind(movement)
        if kind == 'OTRoute':
            _change_route_fragment(movement, surviving, counts, None, primary=movement.contents[5].values[4] != -1)
        else:
            need(counts[id(array)] == 1, 'A Shunting shares the edited End sequence')
            movement.contents[0].value = path_functions.array_like(array, surviving)
        changed.append({'kind': kind, 'owner': owner, 'identity': ident(movement),
                        'old_end_ids': list(map(model_id, nodes)), 'new_end_ids': list(map(model_id, surviving))})
    need(changed, 'An active movement reference could not be rebound in its owning worksheet')
    return changed


def contract_double_vertex(project, document, operation, before):
    first = selected(project, document, operation['end_id'], 'OTEndModel')
    second = selected(project, *project.related(project.key(first)), 'OTEndModel')
    ends = (first, second)
    station = first.contents[12].value
    need(station is second.contents[12].value, 'The halves belong to different station areas')
    legs = _old_legs(project, document, ends, operation['expected_old_edge_ids'])
    old_edges = {edge for side in legs for edge, _ in side}
    rows = _native_paths(legs)
    outer, available = _check_outer_slots(project, rows, old_edges)
    need(station is None or all(end.contents[12].value is station for end in outer),
         'Contraction traverses a station boundary. Review stopping and station-area ownership separately')

    groups = list(dict.fromkeys(end.contents[7].value for end in outer))
    need(len(groups) == 1 or operation.get('allow_safety_regroup') is True,
         'Contraction merges connected Safety Elements. Review the Safety Elements and set allow_safety_regroup')
    membership = _selected_elements(project, document, list(map(model_id, groups)))
    need(all(end.contents[7].value in groups for end in ends), 'A retired End has an unexpected Safety Element')
    kept_members = [end for _, members in membership for end in members if end not in ends]
    protection = _protection_manifest(project, document)
    rewritten = _rewrite_movements(project, document, ends, before, confirmed=operation.get('rebind_movements') is True)
    high = max(project.byid[document])
    need(high + len(rows) < 2147483647, 'Graphic ID exhausted')
    replacements = [_new_edge(row, high + index) for index, row in enumerate(rows, 1)]
    edge_map = {}
    for row, edge in zip(rows, replacements, strict=True):
        for old in row[:2]:
            edge_map.setdefault(model_id(old), []).append(model_id(edge))
    for review in operation.get('track_incident_rebindings', ()):
        for binding in review['edge_rebindings']:
            need(binding['new_edge_ids'] == edge_map.get(binding['old_edge_id']),
                 'Track blockage review must bind all replacement Edges of each retired incident Edge')

    for row, edge in zip(rows, replacements, strict=True):
        for end in row[3:5]:
            available[end].append(edge)
    for end, edges in available.items():
        end.contents[9].value, end.contents[10].value = (edges + [None])[:2]
    for end in ends:
        end.contents[9].value = end.contents[10].value = None
    # After retiring old Edge objects, every removed End must be reachable
    # only from the worksheet and its existing Safety Element.
    root = project.roots[document]
    _replace_models(project, document, [obj for obj in project.models[document] if obj not in old_edges])
    counts = reference_inventory(root)[1]
    need(all(counts[id(end)] == 2 for end in ends),
         'A removed End still has an archived Route anchor, signal indication or another observer')
    _set_element_members(groups[0], kept_members)
    retired = {*ends, *old_edges, *groups[1:]}
    _replace_models(project, document, [obj for obj in project.models[document] if obj not in retired] + replacements)
    return {
        'removed_end_ids': list(map(model_id, ends)),
        'removed_edge_ids': operation['expected_old_edge_ids'],
        'removed_safety_element_ids': list(map(model_id, groups[1:])),
        'safety_element_id': model_id(groups[0]),
        'safety_element_member_ids': list(map(model_id, kept_members)),
        'safety_regrouped': len(groups) > 1,
        'degree': list(map(len, legs)),
        'replacement_edges': [
            {'old_edge_ids': list(map(model_id, row[:2])), 'donor_edge_id': model_id(row[2]),
             'storage_direction_reversed': row[-1], **_merge_edge_state(edge)}
            for row, edge in zip(rows, replacements, strict=True)
        ],
        'outer_edge_slots': [{'end_id': model_id(end), 'edge_ids': list(map(model_id, edges))}
                             for end, edges in available.items()],
        'rewritten_movements': rewritten,
    }, protection


def verify_contraction(project, document, report, before, protection, *, check_safety):
    retired = set(report['removed_end_ids'] + report['removed_edge_ids'] + report['removed_safety_element_ids'])
    need(retired.isdisjoint(project.byid[document]), 'An original End, Edge or retired Safety Element survived readback')
    for row in report['replacement_edges']:
        expected = {key: value for key, value in row.items()
                    if key not in {'old_edge_ids', 'donor_edge_id', 'storage_direction_reversed'}}
        need(_merge_edge_state(project.model((document, row['edge_id']))) == expected,
             'Contracted Edge endpoints, native length, slope or stored speed table failed readback')
    for row in report['outer_edge_slots']:
        end = project.model((document, row['end_id']))
        ids = [model_id(end.contents[slot].value) for slot in (9, 10) if end.contents[slot].value is not None]
        need(ids == row['edge_ids'], 'The retained track branch order changed during archive readback')
    group = project.model((document, report['safety_element_id']))
    need(list(map(model_id, path_functions.mutable_array(group.contents[7].value))) == report['safety_element_member_ids'],
         'The reviewed Safety Element endpoints changed during archive readback')
    need(_protection_manifest(project, document) == protection, 'Signal indications or Route protection fields changed')
    actual = _movement_manifest(project, check_safety=check_safety)
    need(actual.keys() == before.keys(), 'A saved Route, Shunting, Path or Itinerary changed identity')
    removed_keys = {(document, end_id) for end_id in report['removed_end_ids']}
    affected = []
    for identity, (sequence, refs, geometry) in before.items():
        revised = [node for node in sequence if node not in removed_keys]
        new_sequence, new_refs, new_geometry = actual[identity]
        need(new_sequence == revised and new_refs == refs,
             f'Saved {identity[0]} {identity[2]!r} changed unrelated End or movement references')
        if sequence == revised:
            need(new_geometry == geometry, f'Unrelated saved {identity[0]} {identity[2]!r} changed track profile')
        else:
            distance = sum(length for _, length in geometry)
            need(sum(length for _, length in new_geometry) == distance,
                 f'Saved {identity[0]} {identity[2]!r} changed physical distance')
            affected.append({'kind': identity[0], 'owner': identity[1], 'identity': identity[2],
                             'distance_m': distance, 'operating_profile_changed': new_geometry != geometry})
    report['affected_movement_distances'] = affected
    report['signal_and_release_settings_preserved'] = True

