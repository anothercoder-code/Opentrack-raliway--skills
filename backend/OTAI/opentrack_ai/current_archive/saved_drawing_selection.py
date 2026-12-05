
"""Persistent original worksheet layering and selective native annotation removal."""

from . import writer
from .graph_references import incoming_counts
from .multi_document.core import need
from .saved_geometry import model_id
from .saved_temporary_labels import label_index
from .station_operations import _snapshot


# OTController.viewClassForModelClass: (0x421a00) supplies exact model-to-view
# mappings. OTEdgeView and OTEndView override the default true result, including
# the OTConnView and OTStationEndView subclasses. OTElement has no view.
_FIXED_LAYER_MODELS = {'OTEdgeModel', 'OTEndModel', 'OTConnModel', 'OTStationEndModel', 'OTElement'}
_MOVABLE_LAYER_MODELS = {
    'OTGraphicModel', 'OTSignalModel', 'OTStationModel', 'OTLabelModel',
    'OTRectModel', 'OTCircleModel', 'OTLineModel', 'OTMeasuringModel',
    'OTLogoModel', 'OTPlotModel', 'OTPowerSupplyModel',
}
_DELETABLE_MODELS = {'OTLabelModel', 'OTLogoModel', 'OTLineModel', 'OTCircleModel', 'OTRectModel'}


def _worksheet_graphics(project, document):
    root = project.roots[document]
    array = root.contents[2].value
    counts = incoming_counts(root)
    need(counts[id(array)] == 1, 'The worksheet graphic array has an unexpected archived observer')
    return root, array, project.models[document], counts


def reorder_graphic_layers(project, document, operation):
    root, array, original, _ = _worksheet_graphics(project, document)
    before = [model_id(obj) for obj in original]
    ids = operation['selected_graphic_ids']
    selected, ignored = [], []
    for graphic_id in ids:
        obj = project.model((document, graphic_id))
        kind = writer.kind(obj)
        if kind in _FIXED_LAYER_MODELS:
            ignored.append({'graphic_id': graphic_id, 'type': kind})
        else:
            need(kind in _MOVABLE_LAYER_MODELS, f'The native layer behavior of {kind} is outside the reviewed graphic classes')
            selected.append(graphic_id)
    movable_ids = set(selected)
    rest = [graphic_id for graphic_id in before if graphic_id not in movable_ids]
    # Stock finds each chosen model in the saved graphicArray, then appends it
    # for bringToFront or inserts it at index 0 for sendToBack.
    after = (rest + selected if operation['placement'] == 'front'
             else list(reversed(selected)) + rest)
    source_fingerprint = writer.fingerprint(root)
    if before != after:
        writer.set_elements(array, [project.model((document, graphic_id)) for graphic_id in after])
    affected = {document} if before != after else set()
    report = {
        'placement': operation['placement'], 'selected_graphic_ids': ids,
        'arranged_graphic_ids': selected, 'ignored_graphics': ignored,
        'graphic_order_before': before, 'graphic_order_after': after,
        'unchanged_selection': before == after,
    }
    return affected, report, source_fingerprint


def verify_graphic_layers(project, document, report, source_fingerprint):
    root, array, models, _ = _worksheet_graphics(project, document)
    need([model_id(obj) for obj in models] == report['graphic_order_after'],
         'The native graphic layer order differs after archive readback')
    writer.set_elements(array, [project.model((document, graphic_id)) for graphic_id in report['graphic_order_before']])
    try:
        need(writer.fingerprint(root) == source_fingerprint,
             'Native layer ordering modified unrelated archived data')
    finally:
        writer.set_elements(array, models)
    report['nonselected_graph_verified'] = True


def _graphic_label_cell(model):
    clazz = model.clazz
    while clazz is not None and clazz.name != b'OTGraphicModel':
        clazz = clazz.superclass
    need(clazz is not None and clazz.version in (0, 1), 'Expected audited native graphic-model ancestry')
    if clazz.version == 0:
        return None
    slot = model.contents[6]
    need(slot.encodings == [b'@'] and len(slot.values) == 1, 'Malformed native graphic Label slot')
    return slot


def _label_owner_cell(label):
    return label.contents[label_index(label) + 2]


def _require_local(project, document, obj):
    need(project.byid[document].get(model_id(obj)) is obj,
         'An owned native Label relationship is outside the current worksheet')


def _label_links(project, document, model, deleting, counts):
    """Identify the original GraphicModel.label and Label.owner backlinks."""
    incoming = 1  # Native GraphicArray occurrence.
    surviving_clears = []
    parent_id = None
    label_cell = _graphic_label_cell(model)
    child = None if label_cell is None else label_cell.value
    if child is not None:
        need(writer.kind(child) == 'OTLabelModel' and child is not model, 'Unexpected native child Label')
        _require_local(project, document, child)
        owner_cell = _label_owner_cell(child)
        need(owner_cell.value is model, 'Nonreciprocal native GraphicModel/Label attachment')
        incoming += 1
        child_id = model_id(child)
        if child_id not in deleting:
            surviving_clears.append((child_id, label_index(child) + 2, 'owner', model_id(model)))
    if writer.kind(model) == 'OTLabelModel':
        parent = _label_owner_cell(model).value
        if parent is not None:
            need(parent is not model, 'A native Label cannot be its own owner')
            _require_local(project, document, parent)
            parent_id = model_id(parent)
            parent_cell = _graphic_label_cell(parent)
            if parent_cell is not None:
                need(parent_cell.value is model, 'Nonreciprocal native Label/GraphicModel attachment')
                incoming += 1
                if parent_id not in deleting:
                    surviving_clears.append((parent_id, 6, 'label', model_id(model)))
    need(counts[id(model)] == incoming,
         f'Selected decoration {model_id(model)} has a saved observer outside the reviewed Label relationships')
    return parent_id, (None if child is None else model_id(child)), surviving_clears


def delete_saved_decorations(project, document, operation):
    root, array, original, counts = _worksheet_graphics(project, document)
    ids = operation['selected_graphic_ids']
    deleting = set(ids)
    requested = [project.model((document, graphic_id)) for graphic_id in reversed(ids)]
    before = _snapshot(root)
    deleted, clears = [], {}
    for model in requested:
        kind = writer.kind(model)
        need(kind in _DELETABLE_MODELS, f'{kind} is outside the reviewed native decoration removal')
        parent, child, fields = _label_links(project, document, model, deleting, counts)
        for graphic_id, slot, name, former_id in fields:
            obj = project.model((document, graphic_id))
            clears[id(obj), slot, 0] = {
                'surviving_graphic_id': graphic_id, 'field': name, 'slot': slot,
                'former_graphic_id': former_id,
            }
        deleted.append({
            'graphic_id': model_id(model), 'type': kind,
            'owner_graphic_id': parent, 'child_label_id': child,
        })

    for row in clears.values():
        model = project.model((document, row['surviving_graphic_id']))
        model.contents[row['slot']].value = None
    survivors = [obj for obj in original if model_id(obj) not in deleting]
    writer.set_elements(array, survivors)
    revised = _snapshot(root)
    need(all(before.get(key) == value for key, value in revised.items()
             if key[0] != id(array) and key not in clears),
         'An unrelated archived field changed during native decoration removal')
    observed = incoming_counts(root)
    need(not any(observed[id(obj)] for obj in requested), 'A removed decoration remains reachable in the worksheet')
    report = {
        'deleted_decorations': deleted, 'cleared_retained_bindings': list(clears.values()),
        'remaining_graphic_order': [model_id(obj) for obj in survivors],
    }
    return report, writer.fingerprint(root)


def verify_decoration_deletion(project, document, report, expected_fingerprint):
    root, _, models, _ = _worksheet_graphics(project, document)
    need([model_id(obj) for obj in models] == report['remaining_graphic_order'],
         'The surviving graphic order differs after archive readback')
    for row in report['cleared_retained_bindings']:
        obj = project.model((document, row['surviving_graphic_id']))
        need(obj.contents[row['slot']].value is None, 'A removed Label binding remains after archive readback')
    need(writer.fingerprint(root) == expected_fingerprint,
         'Native decoration removal differs after archive readback')
    report['nonselected_graph_verified'] = True

