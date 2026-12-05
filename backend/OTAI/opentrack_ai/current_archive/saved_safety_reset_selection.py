"""Archive candidate for the original selection-based Reset Elements command."""

from . import path_functions, route_factory, writer
from .graph_references import reference_inventory
from .multi_document.core import need
from .saved_geometry import (
    _checked_element_members, _end_shape, _movement_manifest, _set_element_members, model_id, project_from,
)
from .zero_generation import native_signal_routes


END_CLASSES = frozenset({'OTEndModel', 'OTConnModel'})
ELEMENT_LAYOUT = ['i', 'f', 'f', 'f', 'i', 'i', '@', '@']
ELEMENT_DEFAULTS = (0.0, 0.0, 0.0, 0, 0, None)
MAX_GRAPHIC_ID = 2147483647


def edge_ends(edge, by_id):
    route_factory.layout(edge, 'OTEdgeModel', 3, route_factory.EDGE, graphic=True)
    first, second = (edge.contents[slot].value for slot in (7, 8))
    need(first is not second and all(
        writer.kind(end) in END_CLASSES and by_id.get(model_id(end)) is end
        and any(end.contents[slot].value is edge for slot in (9, 10))
        for end in (first, second)
    ), 'Selected reset requires exact local reciprocal Edge/End references')
    return first, second


def collect_selection(root, by_id, selected_ids):
    need(selected_ids and len({*selected_ids}) == len(selected_ids), 'Select distinct current graphic IDs')
    counts = reference_inventory(root)[1]
    selected_edges, ignored_ids, ungrouped = [], [], []
    selected_groups = {}
    for graphic_id in selected_ids:
        need(graphic_id in by_id, f'Unknown selected graphic ID {graphic_id}')
        graphic = by_id[graphic_id]
        if writer.kind(graphic) != 'OTEdgeModel':
            ignored_ids.append(graphic_id)
            continue
        selected_edges.append(graphic)
        first, second = edge_ends(graphic, by_id)
        element = first.contents[7].value  # stock OTEdgeModel.element uses the stored end1
        need(second.contents[7].value is element, 'Selected Edge halves disagree about their Safety Element')
        if element is None:
            ungrouped.append(graphic)
        else:
            need(writer.kind(element) == 'OTElement' and by_id.get(model_id(element)) is element,
                 'Selected Edge points to an Element outside the worksheet')
            selected_groups.setdefault(model_id(element), element)
    need(selected_edges, 'Reset Elements needs at least one selected Edge')

    group_members = []
    for element in selected_groups.values():
        route_factory.layout(element, 'OTElement', 0, ELEMENT_LAYOUT, graphic=True)
        members = _checked_element_members(element, counts)
        need(len(set(members)) == len(members), 'A selected Safety Element has duplicate members')
        for end in members:
            _end_shape(end)
            need(by_id.get(model_id(end)) is end and end.contents[7].value is element,
                 'A selected Safety Element lacks exact reciprocal membership')
        group_members.extend(members)
    need(len(set(group_members)) == len(group_members), 'Selected Safety Elements share a half-End')

    membership = set(group_members)
    group_edges = {}
    for end in group_members:
        for slot in (9, 10):
            edge = end.contents[slot].value
            if edge is None:
                continue
            ends = edge_ends(edge, by_id)
            need(by_id.get(model_id(edge)) is edge and end in ends and all(item in membership for item in ends),
                 'An incident Edge leaves the selected Safety Element membership')
            group_edges.setdefault(model_id(edge), ends)

    ungrouped_ends = {end for edge in ungrouped for end in edge_ends(edge, by_id)}
    ungrouped_edges = set(ungrouped)
    for end in ungrouped_ends:
        _end_shape(end)
        need(all(end.contents[slot].value is None or end.contents[slot].value in ungrouped_edges for slot in (9, 10)),
             'Select every ungrouped Edge incident to an End that would receive a new Safety Element')
    need({model for model in by_id.values()
          if writer.kind(model) in END_CLASSES and model.contents[7].value is None} == ungrouped_ends,
         'The candidate would retain an ungrouped half-End outside the selected Edge closure')
    return selected_edges, ignored_ids, selected_groups, group_members, group_edges, ungrouped


def replay_partition(seeds, edges, start_id):
    """Allocate and union in stock order, using each Edge's stored end1 as the survivor."""
    groups = {}
    owner = {}
    for ident, seed in enumerate(seeds, start=start_id):
        groups[ident] = list(seed)
        for end in seed:
            owner[end] = ident
    for first, second in edges:
        left, right = owner[first], owner[second]
        if left == right:
            continue
        target = groups[left]
        current = set(target)
        for end in groups.pop(right):
            owner[end] = left
            if end not in current:
                target.append(end)
                current.add(end)
    need(all(owner[end] == ident for ident, ends in groups.items() for end in ends)
         and sum(map(len, groups.values())) == len(owner),
         'The selected Edge order would leave asymmetric temporary Safety Elements')
    return groups


def materialize_groups(partition):
    result = []
    for ident, ends in partition.items():
        element = native_signal_routes.obj(
            [('OTElement', 0), ('OTGraphicModel', 1), ('NSObject', 0)],
            [(encoding, [value]) for encoding, value in zip(
                ELEMENT_LAYOUT, (ident, *ELEMENT_DEFAULTS, native_signal_routes.arr()), strict=True)],
        )
        _set_element_members(element, ends)
        result.append(element)
    return result


def normalized_document(raw, omitted_elements, rebound_ends):
    root, _ = writer.load(raw)
    models, by_id = route_factory.document(root)
    for ident in rebound_ends:
        end = by_id[ident]
        _end_shape(end)
        end.contents[7].value = None
    graphics = root.contents[2]
    graphics.value = path_functions.array_like(graphics.value, [
        model for model in models if model_id(model) not in omitted_elements
    ])
    return writer.fingerprint(root)


def verify_groups(project, document, partition, retired_ids):
    live = project.byid[document]
    need(not live.keys() & retired_ids, 'A retired Safety Element survived candidate readback')
    report = []
    for ident, source_ends in partition.items():
        group = live[ident]
        route_factory.layout(group, 'OTElement', 0, ELEMENT_LAYOUT, graphic=True)
        ends = path_functions.mutable_array(group.contents[7].value)
        expected = list(map(model_id, source_ends))
        need(list(map(model_id, ends)) == expected and all(end.contents[7].value is group for end in ends)
             and tuple(slot.value for slot in group.contents[1:7]) == ELEMENT_DEFAULTS,
             'Safety Element membership, order or native default fields changed after readback')
        report.append({'element_id': ident, 'end_ids': expected})
    return report


def reset_selected_safety_elements(documents, document_paths, dest, document, operation):
    source = documents[document]
    root, version = writer.load(source)
    models, by_id = route_factory.document(root)
    selection = collect_selection(root, by_id, operation['selected_graphic_ids'])
    selected_edges, ignored, retired, members, old_edges, ungrouped = selection

    # Stock allocates one Element per old member, then one per ungrouped Edge.
    # It retires transient union members instead of reusing their allocated IDs.
    start = max(by_id) + 1
    needed_ids = len(members) + len(ungrouped)
    need(start + needed_ids - 1 < MAX_GRAPHIC_ID, 'Graphic ID exhausted')
    reset = replay_partition([(end,) for end in members], old_edges.values(), start)
    ungrouped_ends = [edge_ends(edge, by_id) for edge in ungrouped]
    added = replay_partition(ungrouped_ends, ungrouped_ends, start + len(members))
    partition = {**reset, **added}

    # The common project validator requires every End to have a Safety Element.
    # A private copy with only the missing group memberships filled enables
    # before/after movement verification without weakening that validator.
    graphics = root.contents[2]
    ungrouped_groups = materialize_groups(added)
    if ungrouped_groups:
        graphics.value = path_functions.array_like(graphics.value, [*models, *ungrouped_groups])
        baseline = writer.dump_verified(root, version)
    else:
        baseline = source
    before = project_from({**documents, document: baseline}, document_paths, dest)
    expected_movements = _movement_manifest(before, check_safety=False)

    reset_groups = materialize_groups(reset)
    graphics.value = path_functions.array_like(graphics.value, [
        *(model for model in models if model_id(model) not in retired), *reset_groups, *ungrouped_groups,
    ])
    candidate = writer.dump_verified(root, version)
    checked = project_from({**documents, document: candidate}, document_paths, dest)
    need(_movement_manifest(checked, check_safety=False) == expected_movements,
         'A Route, Path, Itinerary or Shunting movement changed outside Safety Element assignments')
    rebound_ids = {model_id(end) for ends in partition.values() for end in ends}
    retired_ids = set(retired)
    need(normalized_document(source, retired_ids, rebound_ids) ==
         normalized_document(candidate, set(partition), rebound_ids),
         'An unselected graphic, reference or archive field changed')
    readback = verify_groups(checked, document, partition, retired_ids)
    return {document: candidate}, {
        'action': operation['action'],
        'document': document,
        'changed_documents': [document],
        'selected_edge_ids': list(map(model_id, selected_edges)),
        'ignored_selected_graphic_ids': ignored,
        'retired_element_ids': list(retired),
        'affected_edge_ids': list(dict.fromkeys([*old_edges, *map(model_id, ungrouped)])),
        'ungrouped_edge_ids': list(map(model_id, ungrouped)),
        'new_element_ids': list(partition),
        'native_order_allocation_count': needed_ids,
        'new_safety_elements': readback,
        'movement_count_checked': len(expected_movements),
        'destination_catalog_unchanged': True,
        'nonselected_graph_verified': True,
        'safety_regrouped': True,
        'native_execution_tested': False,
    }
