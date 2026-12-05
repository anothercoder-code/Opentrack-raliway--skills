"""Align reviewed worksheet graphic locations using the native command rules."""

import math

from . import native_monitoring, route_factory, writer
from .multi_document.core import need
from .saved_drawing_decoration import _SUPPORTED, _drawing, _move
from .saved_geometry import _end_shape, model_id, position
from .saved_plot_tools import plot_fields
from .zero_operations.station_binding import MODEL as STATION_FIELDS
from .station_operations import _snapshot
from .zero_generation.topology import flt


_ENDS = {'OTEndModel', 'OTConnModel'}


def _grid_steps(root):
    cells = [root.contents[index] for index in (3, 4)]
    need(all(cell.encodings == [b'i'] and type(cell.value) is int and cell.value > 0
             for cell in cells), 'Grid alignment requires positive saved integer grid spacing')
    return [cell.value for cell in cells]


def _snap(value, step):
    spacing = float(flt(step, 'Grid spacing'))
    multiple = float(flt(math.floor(value / spacing + 0.5), 'Grid multiple'))
    return float(flt(multiple * spacing, 'Snapped coordinate'))


def _selection(project, document, ids):
    # Input order is the final sList order as walked by the command, not
    # chronological click order. Include implicit EndView.select members.
    chosen = dict.fromkeys(ids)
    expanded = []
    for graphic_id in ids:
        model = project.model((document, graphic_id))
        if writer.kind(model) not in _ENDS:
            continue
        _end_shape(model)
        mate = project.model(project.related((document, graphic_id)))
        _end_shape(mate)
        need(position(model) == position(mate), 'Paired Ends have different saved coordinates')
        for half in (model, mate):
            members = [half]
            members.extend(half.contents[slot].value for slot in (11, 9, 10, 13))
            for member in members:
                if member is None:
                    continue
                member_id = model_id(member)
                need(project.model((document, member_id)) is member,
                     'Implicit End selection has a foreign attachment')
                if member_id not in chosen:
                    chosen[member_id] = None
                    expanded.append(member_id)
    return list(chosen), expanded


def _translate(root, model, delta):
    graphic_id, kind = model_id(model), writer.kind(model)
    extra_slots = ()
    if kind in _SUPPORTED:
        drawing, frame_slot = _drawing(root, graphic_id, allow_label_background=True)
        _move(drawing, frame_slot, *delta)
        extra_slots = ((frame_slot, 0), (frame_slot, 1))
    elif kind == 'OTPlotModel':
        plot_fields(model)
        frame_slot = 7 + model.clazz.superclass.superclass.version
        _move(model, frame_slot, *delta)
        extra_slots = ((frame_slot, 0), (frame_slot, 1))
    else:
        if kind in _ENDS:
            _end_shape(model)
        elif kind == 'OTSignalModel':
            route_factory.layout(model, 'OTSignalModel', 11, route_factory.SIGNAL, graphic=True)
        elif kind == 'OTStationModel':
            route_factory.layout(model, 'OTStationModel', 1, STATION_FIELDS, graphic=True)
        elif kind == 'OTPowerSupplyModel':
            native_monitoring.supply_shape(model)
        elif kind == 'OTMeasuringModel':
            native_monitoring.instrument_shape(model)
            frame = [*model.contents[9].values, *model.contents[10].values]
            need(all(map(math.isfinite, frame)) and (not any(frame) or min(frame[2:]) > 0),
                 'Unrecognized native measuring-instrument frame')
            if any(frame):
                for axis, distance in enumerate(delta):
                    model.contents[9].values[axis] = flt(frame[axis] + distance, 'Instrument frame coordinate')
                extra_slots = ((9, 0), (9, 1))
        else:
            raise ValueError(f'Alignment translation is outside the reviewed layout for {kind} {graphic_id}')
        for index, (coordinate, distance) in enumerate(zip(position(model), delta, strict=True), start=2):
            model.contents[index].value = flt(coordinate + distance, 'Graphic coordinate')
    return {(id(model), slot, index) for slot, index in ((2, 0), (3, 0), *extra_slots)}


def align_selected_graphics(project, document, operation):
    root = project.roots[document]
    mode = operation['mode']
    requested = operation['selected_graphic_ids']
    ids, implicit = _selection(project, document, requested)
    models = [project.model((document, graphic_id)) for graphic_id in ids]
    need(all(writer.kind(model) != 'OTElement' for model in models), 'A native safety Element has no selectable view')
    step = _grid_steps(root) if mode == 'snap_to_grid' else None
    axis = {'row': 1, 'column': 0}.get(mode)
    anchor = None if axis is None else position(models[0])[axis]
    need(anchor is None or math.isfinite(anchor), 'Alignment anchor coordinate is not finite')
    before = _snapshot(root)
    edges, moved, allowed = [], [], set()
    for index, model in enumerate(models):
        graphic_id = model_id(model)
        if writer.kind(model) == 'OTEdgeModel':
            # The original OTEdgeView redraws using its Ends. Stored Edge
            # distance, physics and location are not changed by moveBy::.
            edges.append(graphic_id)
            continue
        if axis is not None and index == 0:
            continue
        origin = position(model)
        need(all(map(math.isfinite, origin)), 'Selected graphic position is not finite')
        if step is None:
            target = origin.copy()
            target[axis] = anchor
        else:
            target = [_snap(value, spacing) for value, spacing in zip(origin, step, strict=True)]
        delta = [float(flt(new - old, 'Alignment displacement'))
                 for old, new in zip(origin, target, strict=True)]
        if not any(delta):
            continue
        allowed.update(_translate(root, model, delta))
        moved.append({'graphic_id': graphic_id, 'type': writer.kind(model),
                      'before_xy': origin, 'after_xy': position(model)})
    after = _snapshot(root)
    need(before.keys() == after.keys() and all(after[key] == value for key, value in before.items()
                                              if key not in allowed),
         'Selected graphic alignment changed unrelated native archive fields')
    report = {
        'mode': mode, 'selected_graphic_ids': requested, 'implicit_graphic_ids': implicit,
        'anchor_graphic_id': None if axis is None else ids[0], 'anchor_coordinate': anchor,
        'grid_steps': step, 'redraw_only_edge_ids': edges, 'moved_graphics': moved,
        'unchanged_selection': before == after,
    }
    return ({document} if before != after else set()), report, writer.fingerprint(root)


def verify_alignment(project, document, report, expected_fingerprint):
    need(writer.fingerprint(project.roots[document]) == expected_fingerprint,
         'Selected graphic alignment differs after archive readback')
    report['nonselected_graph_verified'] = True
