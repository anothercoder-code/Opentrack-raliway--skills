"""Expand a verified existing worksheet without replacing its native graph."""

import math

from . import path_functions, route_factory, writer
from .graph_references import reference_inventory
from .multi_document.core import need
from .saved_geometry import (_edge, _end_shape, _movement_items, _selected_elements, _set_element_members,
                             attached_measuring_instruments, instrument_graphics, model_id, position, selected,
                             translate_end_graphics)
from .station_operations import _snapshot
from .zero_generation import topology


def _replace_models(project, document, models):
    field = project.roots[document].contents[2]
    field.value = path_functions.array_like(field.value, models)


def _builder(project, document, shapes):
    builder = topology.Builder(shapes)
    need(builder.stream_version == project.versions[document], 'Worksheet and shape stream versions differ')
    existing_classes = {obj.clazz.name: topology.signature(obj.clazz) for obj in writer.objects(project.roots[document])}
    for sample in builder.protos.values():
        need(existing_classes.get(sample.clazz.name, topology.signature(sample.clazz)) == topology.signature(sample.clazz),
             'Shape class version conflicts with a class already in the worksheet')
    builder.high = max(project.byid[document], default=-1)
    return builder


def insert_vertex(project, document, operation, shapes):
    builder = _builder(project, document, shapes)
    ends = builder.vertex({
        'x': operation['x'], 'y': operation['y'], 'orientation': operation['orientation'],
        'names': operation['names'], 'insulated_joint': [False, False], 'axle_counter': [False, False],
    })
    _replace_models(project, document, [*project.models[document], *builder.models])
    return {'added_vertex_end_ids': list(map(model_id, ends)),
            'safety_element_ids': [model_id(end.contents[7].value) for end in ends]}


def _track_ends(project, document, end_ids, ignored_edge=None):
    first, last = [selected(project, document, ident, 'OTEndModel') for ident in end_ids]
    need(first is not last and first.contents[8].value != model_id(last),
         'Choose Ends from two distinct paired vertices')
    need(position(first) != position(last), 'Choose different graphic coordinates for the two Ends')
    for end, opposite in ((first, last), (last, first)):
        need(end.contents[13].value is None, 'An attached instrument observes the changed vertex')
        edges = [end.contents[slot].value for slot in (9, 10)
                 if end.contents[slot].value not in (None, ignored_edge)]
        need(len(edges) < 2, 'No additional track slot remains on this half-vertex')
        need(all(opposite not in [edge.contents[slot].value for slot in (7, 8)] for edge in edges),
             'A track already directly connects the selected two Ends')
    return first, last


def _isolate_groups(project, document, first, last, *, allow_regroup):
    groups = list(dict.fromkeys((first.contents[7].value, last.contents[7].value)))
    if len(groups) == 1:
        return groups
    for element, members in _selected_elements(project, document, list(map(model_id, groups))):
        need(allow_regroup or element is groups[0] or len(members) == 1,
             'Joining an existing Safety Element requires explicit allow_safety_regroup')
        _set_element_members(element, members)
    return groups


def insert_edge(project, document, operation, shapes):
    first, last = _track_ends(project, document, operation['end_ids'])
    _isolate_groups(project, document, first, last, allow_regroup=operation['allow_safety_regroup'])
    builder = _builder(project, document, shapes)
    builder.models = list(project.models[document])
    speeds = operation['speeds']
    keys = [row['train_type'] for row in speeds]
    need(len(keys) == len(set(keys)), 'Directional speed keys must be unique')
    edge = builder.edge({
        'track_type': 1, 'loop_type': 1, 'dlink_type': 1, 'length_m': operation['length_m'],
        'radius_m': operation['radius_m'], 'gradient_per_mille': operation['gradient_per_mille'],
        'equal_speed': all(item['speed12_kmh'] == item['speed21_kmh'] for item in speeds),
        'rack_rail': operation['rack_rail'], 'remark': operation['remark'], 'track_name': operation['track_name'],
        'line_name': operation['line_name'], 'speeds': speeds,
    }, first, last)
    _replace_models(project, document, builder.models)
    return {'edge_id': model_id(edge), 'end_ids': operation['end_ids'], 'length_m': operation['length_m'],
            'safety_element_id': model_id(first.contents[7].value)}


def _movement_dependencies(project, document, edge):
    edge_key = (document, model_id(edge))
    for owner, movement in _movement_items(project):
        nodes = [project.key(obj) for obj in path_functions.mutable_array(movement.contents[0].value)]
        # A continuation starts at the ordinary saved End after its owning
        # connector. Its primary Route's expanded chain covers that first leg.
        if writer.kind(movement) == 'OTRoute' and writer.kind(project.model(owner)) == 'OTEndModel':
            nodes = project.route_view(movement)
        if any(project.edge_between(a, b) == edge_key for a, b in zip(nodes, nodes[1:])):
            path = path_functions.string(movement.contents[1].value)
            raise ValueError(f"Track is used by saved movement '{path}'")


def _detach_edge_endpoints(edge, *, reviewed_instrument_ends=(), staged_instrument_ends=()):
    # Staged observers are selected and verified on a separate intact old graph.
    # The caller must move their links before serializing any affected worksheet.
    first, last = (edge.contents[slot].value for slot in (7, 8))
    need(first.contents[12].value is None or first.contents[12].value is not last.contents[12].value,
         'A station-area Edge requires an explicit station area edit')
    for end in (first, last):
        instrument = end.contents[13].value
        if instrument is not None and end not in staged_instrument_ends:
            need(end in reviewed_instrument_ends and writer.kind(instrument) == 'OTMeasuringModel'
                 and instrument.contents[7].value is end
                 and edge not in path_functions.mutable_array(instrument.contents[12].value)
                 and any(writer.kind(end.contents[slot].value) == 'OTEdgeModel'
                         and end.contents[slot].value is not edge for slot in (9, 10)),
                 'Track endpoints carry measuring instruments')
    for end in (first, last):
        other = [end.contents[slot].value for slot in (9, 10) if end.contents[slot].value is not edge]
        end.contents[9].value, end.contents[10].value = other[0], None
        # With one leg left the former 'choose branch two' flag would point at
        # nothing. Retain the rest of the End's feature settings.
        end.contents[22].value = 0
    return edge, first, last


def _detach_edge(project, document, operation):
    edge = _edge(project, document, operation)
    _movement_dependencies(project, document, edge)
    return _detach_edge_endpoints(edge)


def delete_edge(project, document, operation):
    edge, first, last = _detach_edge(project, document, operation)
    _replace_models(project, document, [obj for obj in project.models[document] if obj is not edge])
    return {'removed_edge_id': model_id(edge), 'former_end_ids': [model_id(first), model_id(last)],
            'previous_safety_groups_kept': True}


def rechain_edge(project, document, operation):
    edge = _edge(project, document, operation)
    first, last = _track_ends(project, document, operation['end_ids'], ignored_edge=edge)
    need({obj.contents[0].value for obj in (first, last)}
         != {edge.contents[slot].value.contents[0].value for slot in (7, 8)},
         'Use the reversal action to change storage direction without changing the two Ends')
    old_defaults = {end: end.contents[10 if end.contents[22].value else 9].value for end in (first, last)}
    edge, previous_first, previous_last = _detach_edge(project, document, operation)
    groups = _isolate_groups(project, document, first, last, allow_regroup=operation['allow_safety_regroup'])
    edge.contents[7].value, edge.contents[8].value = first, last
    for end in (first, last):
        slot = 9 if end.contents[9].value is None else 10
        end.contents[slot].value = edge
        end.contents[22].value = int(end.contents[10].value is not None
                                     and end.contents[10].value is old_defaults[end])
    if len(groups) == 2:
        first_group, retired = groups
        _set_element_members(first_group, [*path_functions.mutable_array(first_group.contents[7].value),
                                           *path_functions.mutable_array(retired.contents[7].value)])
        _replace_models(project, document, [obj for obj in project.models[document] if obj is not retired])
    return {'edge_id': model_id(edge), 'former_end_ids': [model_id(previous_first), model_id(previous_last)],
            'end_ids': operation['end_ids'], 'length_m': edge.contents[9].values[1]}


def _delete_isolated_vertices(project, document, end_ids):
    ends = set()
    for end_id in end_ids:
        first = selected(project, document, end_id, 'OTEndModel')
        second = selected(project, *project.related(project.key(first)), 'OTEndModel')
        need(first not in ends and second not in ends, 'Select each isolated paired vertex only once')
        ends.update((first, second))
    counts = reference_inventory(project.roots[document])[1]
    for end in ends:
        need(counts[id(end)] == 2
             and all(end.contents[slot].value is None for slot in (6, 9, 10, 11, 12, 13)),
             'The selected vertex still has track, metadata, an instrument or another graph observer')
        need(all(not route_factory.wrapper(end.contents[slot].value, name) for slot, name
                 in ((15, 'OTRouteList'), (16, 'OTShuntingList'), (17, 'OTPathList'))),
             'The selected vertex owns saved movement definitions')
    groups = list(dict.fromkeys(end.contents[7].value for end in sorted(ends, key=model_id)))
    retired = set(ends)
    for group, members in _selected_elements(project, document, list(map(model_id, groups))):
        live = [end for end in members if end not in ends]
        if live:
            _set_element_members(group, live)
        else:
            retired.add(group)
    live_models = path_functions.mutable_array(project.roots[document].contents[2].value)
    _replace_models(project, document, [obj for obj in live_models if obj not in retired])
    return {'removed_end_ids': sorted(map(model_id, ends)),
            'removed_safety_element_ids': sorted(model_id(obj) for obj in retired - ends)}


def delete_vertex(project, document, operation):
    first = operation['end_id']
    report = _delete_isolated_vertices(project, document, [first])
    report['removed_end_ids'] = [first, project.related((document, first))[1]]
    return report


def _alignment(end):
    return tuple(end.contents[slot].value for slot in (4, 5))


def _cut_attachments(end):
    return {
        'end_id': model_id(end),
        'edge_ids': [model_id(end.contents[i].value) for i in (9, 10) if end.contents[i].value is not None],
        'signal_id': None if end.contents[11].value is None else model_id(end.contents[11].value),
        'safety_element_id': model_id(end.contents[7].value),
    }


def _cut_fixed_graphics(project, document, end):
    label = end.contents[6].value
    if label is not None:
        route_factory.layout(label, 'OTLabelModel', 1,
                             ['i', 'f', 'f', 'f', 'i', 'i', '@', '@', 'ffff', '@', 'iii', '@', '@'], graphic=True)
        need(project.byid[document].get(model_id(label)) is label and label.contents[9].value is end
             and label.contents[10].values[1:] in ([0, 0], [0, 1]),
             'The original End needs a persistent reciprocal local label')
    signal = end.contents[11].value
    if signal is not None:
        need(project.byid[document].get(model_id(signal)) is signal,
             'The original End signal is not in this worksheet')
    return {
        'end_id': model_id(end),
        'signal': {'graphic_id': model_id(signal), 'position': position(signal)} if signal is not None else None,
        'label': {'graphic_id': model_id(label), 'position': position(label)} if label is not None else None,
        'instruments': [instrument_graphics(owner, instrument)
                        for owner, instrument in attached_measuring_instruments(project, document, (end,))],
    }


def cut_double_vertex(project, document, operation, shapes, active_departures, *, inherit_station=False):
    return cut_double_vertices(project, document, [operation], shapes, active_departures,
                               inherit_station=inherit_station)[0]


def cut_double_vertices(project, document, operations, shapes, active_departures, *,
                        inherit_station=False, stock_placement=False):
    builder = _builder(project, document, shapes)
    reports = [
        _cut_one_vertex(project, document, operation, builder, active_departures, inherit_station, stock_placement)
        for operation in operations
    ]
    _replace_models(project, document, [*project.models[document], *builder.models])
    return reports


def _cut_connector(project, end):
    if writer.kind(end) != 'OTConnModel':
        return None
    local = project.key(end)
    remote = project.block_end(local)
    if remote is None:
        return {'end_id': local[1], 'internal': False, 'connection_state': 'stock_unbound',
                'stored_target_document': '', 'stored_target_end_id': -1,
                'old_local_track_end_id': project.related(local)[1], 'remote_connector': None,
                'remote_track_end': None}
    need(project.block_end(remote) == local, 'Cut needs an exact reciprocal connector')
    return {
        'end_id': local[1],
        'internal': local[0] == remote[0],
        'stored_target_document': path_functions.string(end.contents[25].value),
        'old_local_track_end_id': project.related(local)[1],
        'remote_connector': list(remote),
        'remote_track_end': list(project.related(remote)),
    }


def _cut_one_vertex(project, document, operation, builder, active_departures, inherit_station, stock_placement):
    classes = ('OTEndModel', 'OTConnModel') if inherit_station else ('OTEndModel',)
    first = selected(project, document, operation['end_id'], *classes)
    second = selected(project, *project.related(project.key(first)), *classes)
    connectors = [row for end in (first, second) if (row := _cut_connector(project, end)) is not None]
    for end in (first, second):
        _end_shape(end)
        if not inherit_station:
            need(end.contents[20].value == 1 and end.contents[12].value is None,
                 'A station vertex or area member requires a reviewed cut')
        if not inherit_station or (end is second and not stock_placement):
            need(all(end.contents[slot].value is None for slot in (6, 13)),
                 'A measured or decorated moving End requires its own placement contract')
        need(project.key(end) not in active_departures,
             'A saved movement depends on passage through this double vertex')
    attachments = [_cut_attachments(end) for end in (first, second)]
    stationary = _cut_fixed_graphics(project, document, first) if inherit_station else None
    moved_end_attachments = _cut_fixed_graphics(project, document, second) if stock_placement else None
    need(not set(attachments[0]['edge_ids']).intersection(attachments[1]['edge_ids']),
         'The existing halves already share a physical track Edge')

    origin = position(first)
    need(origin == position(second) and all(map(math.isfinite, origin)), 'Different paired coordinates')
    target = [topology.flt(operation[axis], axis) for axis in ('second_x', 'second_y')]
    if not stock_placement:
        need(all(target != position(end) for end in project.models[document]
                 if writer.kind(end) in ('OTEndModel', 'OTConnModel')),
             'Choose an unoccupied position for the separated pair')
    alignments = {_alignment(first), _alignment(second)}
    horizontal = {(1, 0), (2, 0)}
    need(alignments in (horizontal, {(0, 3), (0, 4)}), 'Choose a reciprocal horizontal or vertical double vertex')

    new_ends = builder.vertex({'x': origin[0], 'y': origin[1],
        'orientation': 'horizontal' if alignments == horizontal else 'vertical',
        'names': ['', ''], 'insulated_joint': [False, False], 'axle_counter': [False, False]})
    by_alignment = {_alignment(end): end for end in new_ends}
    new_first, new_second = by_alignment[_alignment(second)], by_alignment[_alignment(first)]
    for old, new in ((first, new_first), (second, new_second)):
        old.contents[8].value = model_id(new)
        new.contents[8].value = model_id(old)
        if inherit_station:
            new.contents[12].value = old.contents[12].value
            new.contents[20].value = old.contents[20].value
    marker = None
    if not stock_placement:
        _, marker = translate_end_graphics(second, origin, target)
    for slot, coord in zip((2, 3), target, strict=True):
        # The stock cut moves two End views, not their attached views. The
        # generic view setter stores only that End model's location.
        if stock_placement:
            second.contents[slot].value = coord
        new_second.contents[slot].value = coord
    return {
        'former_end_ids': [model_id(first), model_id(second)],
        'separated_pairs': [[model_id(first), model_id(new_first)], [model_id(second), model_id(new_second)]],
        'pair_positions': [origin, target],
        'preserved_attachments': attachments,
        'moved_signal': marker,
        **({'preserved_connectors': connectors} if connectors else {}),
        **({'moved_end_fixed_graphics': moved_end_attachments} if stock_placement else {}),
        **({
            'station_inheritance': [_cut_station(end) for end in (first, second)],
            'stationary_attachments': stationary,
            'new_cap_safety_element_ids': [model_id(end.contents[7].value) for end in (new_first, new_second)],
        } if inherit_station else {}),
    }


def _cut_station(end):
    station = end.contents[12].value
    return {'station_model_id': None if station is None else model_id(station),
            'station_end_type': end.contents[20].value}


def verify_cut(project, document, report, *, cut_pairs=None):
    if cut_pairs is None:
        cut_pairs = dict(report['separated_pairs'])
    pairs = zip(report['separated_pairs'], report['pair_positions'], report['preserved_attachments'], strict=True)
    for index, (pair, coordinate, attachments) in enumerate(pairs):
        kept, cap = (project.model((document, end_id)) for end_id in pair)
        need(project.related((document, pair[0])) == (document, pair[1])
             and project.related((document, pair[1])) == (document, pair[0])
             and position(kept) == position(cap) == coordinate,
             'Separated vertex pair did not survive native readback')
        need(_cut_attachments(kept) == attachments and all(cap.contents[i].value is None for i in (9, 10, 11)),
             'The cut moved an attachment or introduced a bridging leg')
        if 'station_inheritance' in report:
            need(_cut_station(kept) == _cut_station(cap) == report['station_inheritance'][index]
                 and cap.contents[12].value is kept.contents[12].value,
                 'A new cap did not retain the exact station model and End type of its original half')
            safety = cap.contents[7].value
            need(model_id(safety) == report['new_cap_safety_element_ids'][index]
                 and path_functions.mutable_array(safety.contents[7].value) == [cap],
                 'The new empty cap lost its own Safety Element')
    for connector in report.get('preserved_connectors', ()):
        local = document, connector['end_id']
        cap = document, cut_pairs[local[1]]
        local_connector = project.model(local)
        if connector.get('connection_state') == 'stock_unbound':
            need(project.is_stock_unbound_connector(local_connector) and project.related(local) == cap
                 and project.block_end(local) is None and project.actual_related(cap) is None
                 and all(project.model(cap).contents[slot].value is None for slot in (9, 10, 11)),
                 'Cold read changed the original unbound Connector or connected its empty local cap')
            continue
        remote = tuple(connector['remote_connector'])
        former_remote_pair = tuple(connector['remote_track_end'])
        opposite_pair = ((document, cut_pairs[remote[1]])
                         if connector['internal'] and remote[1] in cut_pairs else former_remote_pair)
        need(project.related(local) == cap and project.block_end(local) == remote
             and project.block_end(remote) == local and project.related(remote) == opposite_pair
             and local_connector.contents[27].value == int(connector['internal'])
             and path_functions.string(local_connector.contents[25].value) == connector['stored_target_document']
             and project.actual_related(opposite_pair) == cap and project.actual_related(cap) == opposite_pair
             and all(project.model(cap).contents[slot].value is None for slot in (9, 10, 11)),
             'The reciprocal connector, opposite pair or empty local cap changed on cold reload')
    for kind in ('stationary_attachments', 'moved_end_fixed_graphics'):
        if kind in report:
            fixed = report[kind]
            original = project.model((document, fixed['end_id']))
            need(_cut_fixed_graphics(project, document, original) == fixed,
                 'The original End changed a preserved graphic attachment during Cut')
    if report['moved_signal']:
        marker = report['moved_signal']
        need(position(project.model((document, marker['id']))) == marker['xy'],
             'The original signal position differs from the reviewed translated attachment')
    report['no_connecting_edge_created'] = True


def _merge_edge_state(edge):
    track_type, length, radius, gradient, loop_type, link_type = edge.contents[9].values
    return {
        'edge_id': model_id(edge),
        'end_ids': [model_id(edge.contents[slot].value) for slot in (7, 8)],
        'length_m': length,
        'radius_m': radius,
        'gradient_per_mille': gradient,
        'track_type': track_type,
        'loop_type': loop_type,
        'link_type': link_type,
        'cross_sections': list(edge.contents[10].values),
        'track_flags': edge.contents[11].value,
        'speed_keys_fingerprint': writer.fingerprint(edge.contents[15].value),
        'directional_speeds_fingerprint': writer.fingerprint(edge.contents[16].value),
    }


def merge_double_vertex(project, document, operation):
    """Join two already drawn tracks using the native empty-half drag semantics."""
    caps = [selected(project, document, operation[field], 'OTEndModel')
            for field in ('source_empty_end_id', 'target_empty_end_id')]
    retained = [selected(project, *project.related(project.key(cap)), 'OTEndModel') for cap in caps]
    need(len(set(caps + retained)) == 4, 'Select empty halves of two distinct double vertices')
    reciprocal = {(1, 0): (2, 0), (2, 0): (1, 0), (0, 3): (0, 4), (0, 4): (0, 3)}
    counts = reference_inventory(project.roots[document])[1]
    station = retained[1].contents[12].value
    if station is not None:
        need(writer.kind(station) == 'OTStationModel' and project.byid[document].get(model_id(station)) is station,
             'The shared station area must belong to the selected worksheet')
    for cap, end in zip(caps, retained, strict=True):
        for half in (cap, end):
            _end_shape(half)
            need(half.contents[20].value == 1 and half.contents[12].value is station,
                 'Choose ordinary double vertices in the same station area or both outside a station area')
        need(position(cap) == position(end) and all(map(math.isfinite, position(end)))
             and reciprocal.get(_alignment(end)) == _alignment(cap),
             'Each double vertex must have one position and reciprocal axial directions')
        need(all(cap.contents[slot].value is None for slot in (6, 9, 10, 11, 13)),
             'Select empty halves without track, signals, labels or measuring instruments')
        need(counts[id(cap)] == 2, 'An empty half has saved graph references outside its worksheet and Safety Element')
        need(all(not route_factory.wrapper(cap.contents[slot].value, name) for slot, name in
                 ((15, 'OTRouteList'), (16, 'OTShuntingList'), (17, 'OTPathList'))),
             'An empty half owns saved Route, Shunting or Path definitions')
        need(end.contents[9].value is not None, 'Each retained half must carry an existing Edge')

    source, target = retained
    need(source.contents[6].value is None, 'A label attached to the moving End needs its own relocation contract')
    before_positions = list(map(position, retained))
    attachments = [_cut_attachments(end) for end in retained]
    edge_ids = [edge_id for attachment in attachments for edge_id in attachment['edge_ids']]
    need(len(set(edge_ids)) == len(edge_ids), 'The retained halves already share an Edge')
    edges = [_merge_edge_state(project.model((document, edge_id))) for edge_id in edge_ids]
    edge_count = sum(writer.kind(obj) == 'OTEdgeModel' for obj in project.models[document])

    cap_group_ids = list(dict.fromkeys(model_id(cap.contents[7].value) for cap in caps))
    retired = set(caps)
    surviving_groups = {}
    for group, members in _selected_elements(project, document, cap_group_ids):
        remaining = [member for member in members if member not in caps]
        if remaining:
            _set_element_members(group, remaining)
            surviving_groups[model_id(group)] = list(map(model_id, remaining))
        else:
            retired.add(group)

    # Stock mergeVertices:with: sets related on the retained halves, copies
    # the target location with reciprocal alignment, and adjusts the moved signal.
    source.contents[8].value, target.contents[8].value = model_id(target), model_id(source)
    alignment = reciprocal[_alignment(target)]
    source.contents[2].value = target.contents[2].value
    source.contents[3].value = target.contents[3].value
    source.contents[4].value, source.contents[5].value = alignment
    signal = source.contents[11].value
    if signal is not None:
        for slot in (2, 3, 4, 5):
            signal.contents[slot].value = source.contents[slot].value
    _replace_models(project, document, [obj for obj in project.models[document] if obj not in retired])
    return {
        'merged_end_ids': list(map(model_id, retained)),
        'removed_empty_end_ids': list(map(model_id, caps)),
        'before_positions': before_positions,
        'position': position(target),
        'alignments': [list(_alignment(end)) for end in retained],
        'station_id': None if station is None else model_id(station),
        'preserved_attachments': attachments,
        'preserved_edges': edges,
        'edge_count': edge_count,
        'remaining_safety_element_members': surviving_groups,
        'removed_safety_element_ids': sorted(model_id(obj) for obj in retired if obj not in caps),
    }


def verify_merge(project, document, report):
    first, second = ((document, end_id) for end_id in report['merged_end_ids'])
    need(project.related(first) == second and project.related(second) == first,
         'The original retained Ends did not re-pair after native readback')
    for key, alignment, attachments in zip(
            (first, second), report['alignments'], report['preserved_attachments'], strict=True):
        end = project.model(key)
        station = end.contents[12].value
        need(position(end) == report['position'] and list(_alignment(end)) == alignment
             and (None if station is None else model_id(station)) == report['station_id']
             and _cut_attachments(end) == attachments,
             'A merged End lost its reviewed location, station membership or attachments')
    signal = project.model(first).contents[11].value
    if signal is not None:
        need(position(signal) == report['position'] and list(_alignment(signal)) == report['alignments'][0],
             'The moved signal no longer matches its retained End location and direction')
    removed = report['removed_empty_end_ids'] + report['removed_safety_element_ids']
    need(not set(removed).intersection(project.byid[document]), 'A retired End or Safety Element survived readback')
    for group_id, member_ids in report['remaining_safety_element_members'].items():
        group = project.model((document, group_id))
        need(list(map(model_id, path_functions.mutable_array(group.contents[7].value))) == member_ids,
             'A surviving Safety Element lost or reordered a retained member')
    need(sum(writer.kind(obj) == 'OTEdgeModel' for obj in project.models[document]) == report['edge_count']
         and [_merge_edge_state(project.model((document, edge['edge_id']))) for edge in report['preserved_edges']]
         == report['preserved_edges'],
         'The merge inserted an Edge or changed a retained physical Edge')
    report['no_connecting_edge_created'] = True


def rotate_vertex(project, document, operation):
    first = selected(project, document, operation['end_id'], 'OTEndModel', 'OTConnModel')
    second = project.model(project.related(project.key(first)))
    pivot = position(first)
    need(pivot == position(second) and all(map(math.isfinite, pivot)), 'Different paired coordinates')
    delta = operation['delta_degrees']
    need(delta in (-90, 90), 'Original End rotation uses one quarter-turn')
    # Original OTEndView rotateGraphic:draw: stores orientation in loc.align,
    # and OTSignalView handleRotate: uses the owner's resulting alignment.
    ccw = {(1, 0): (0, 3), (2, 0): (0, 4), (0, 3): (2, 0), (0, 4): (1, 0)}
    orientation = ccw if delta == 90 else {new: old for old, new in ccw.items()}
    root = project.roots[document]
    before = _snapshot(root)
    allowed = set()
    affected = []
    # Stock OTMeasuringView inherits the no-op graphic rotation. Its display
    # frame and model placement are independent of the rotated End alignment.
    instruments = [instrument_graphics(end, instrument) for end, instrument in
                   attached_measuring_instruments(project, document, (first, second))]
    for end in (first, second):
        attached = end.contents[11].value
        alignment = tuple(end.contents[slot].value for slot in (4, 5))
        need(alignment in orientation, 'End orientation lies outside the reviewed native quarter-turn domain')
        target_alignment = orientation[alignment]
        for obj in (end, attached):
            if obj is None:
                continue
            need(tuple(obj.contents[slot].value for slot in (4, 5)) == alignment,
                 'Signal orientation disagrees with its owning End')
            for slot, coord in zip((4, 5), target_alignment):
                obj.contents[slot].value = coord
                allowed.add((id(obj), slot, 0))
            if obj is attached:
                x, y = (p - q for p, q in zip(position(obj), pivot))
                sign = delta // 90
                target = [pivot[0] - y * sign, pivot[1] + x * sign]
                for slot, coord in zip((2, 3), target):
                    value = topology.flt(coord, 'Rotated signal coordinate')
                    need(math.isclose(float(value), coord, rel_tol=0.0, abs_tol=0.0001),
                         'Signal rotation loses its offset at these stored coordinates')
                    obj.contents[slot].value = value
                    allowed.add((id(obj), slot, 0))
            affected.append({'model_id': model_id(obj), 'xy': position(obj),
                             'before_alignment': alignment, 'after_alignment': target_alignment})
    after = _snapshot(root)
    need(before.keys() == after.keys() and all(after[key] == value for key, value in before.items() if key not in allowed),
         'Rotation changed unrelated native fields')
    return {'pivot_xy': pivot, 'delta_degrees': delta, 'objects': affected,
            'instruments': [{'before': row, 'after': row} for row in instruments]}
