"""Edit station markers and transform whole legend groups in a saved Plot."""

from copy import copy
from dataclasses import dataclass
from math import isfinite
from struct import pack, unpack
from typing import Annotated, Literal

from pydantic import Field, StrictStr, model_validator

from ..errors import APIError
from . import catalogs, writer
from .bundle_tools import Source
from .graph_references import incoming_counts
from .multi_document.core import layout, need
from .next_tools import Ordinal, Save
from .plot_annotations import (
    MARKER_CHAIN, MARKER_FIELDS, MAX_POINTS, AxisMarker, AxisValue, Caption,
    color_rgb, describe_bars, native_markers, owned_array,
)
from .plot_point_files import point
from .saved_plot_tools import PlotTools, load_worksheet, plot_fields
from .tools import Input
from .zero_generation.native_signal_routes import arr, string
from .zero_generation.topology import flt


MAX_GROUPS = 32
STATION_TYPE = unpack('<i', pack('<f', 5.0))[0]
StationSign = Annotated[Caption, Field(min_length=1, pattern=r'^[!-~]+$')]


class GroupAction(Input):
    group_index: Ordinal


class AddStationMarker(GroupAction):
    action: Literal['add']
    station_sign: StationSign
    position: AxisValue
    index: Ordinal | None = None


class ExistingStationMarker(GroupAction):
    index: Ordinal
    expected_name: StrictStr | None
    expected_position: AxisValue


class UpdateStationMarker(ExistingStationMarker):
    action: Literal['update']
    station_sign: StationSign | None = None
    position: AxisValue | None = None

    @model_validator(mode='after')
    def validate_changes(self):
        if self.station_sign is None and self.position is None:
            raise ValueError('Supply a new station sign or axis position')
        return self


class DeleteStationMarker(ExistingStationMarker):
    action: Literal['delete']


class SortStationMarkers(GroupAction):
    action: Literal['sort']
    order: Literal['ascending', 'descending'] = 'ascending'


class ClearStationMarkers(GroupAction):
    action: Literal['clear']


class RotateLegendGroup(GroupAction):
    action: Literal['rotate_group']


class FlipLegendGroup(GroupAction):
    action: Literal['flip_group']


LegendTransform = RotateLegendGroup | FlipLegendGroup
MarkerAction = Annotated[
    AddStationMarker | UpdateStationMarker | DeleteStationMarker | SortStationMarkers | ClearStationMarkers |
    LegendTransform,
    Field(discriminator='action'),
]


class EditPlotStationMarkers(Save):
    source: Source
    plot_id: Ordinal
    axis: Literal['x', 'y']
    operations: Annotated[list[MarkerAction], Field(min_length=1, max_length=128)]

    @model_validator(mode='after')
    def require_one_selection_domain(self):
        if any(isinstance(op, LegendTransform) for op in self.operations) and not all(
            isinstance(op, LegendTransform) for op in self.operations
        ):
            raise ValueError('Review legend group transforms separately from individual station marker edits')
        return self


@dataclass
class MarkerGroup:
    record: object
    original: list
    markers: list

    @classmethod
    def read(cls, record, counts):
        markers = list(owned_array(record, counts, 'axis marker group'))
        return cls(record, markers, markers.copy())

    def archived(self):
        if self.record is not None and len(self.markers) == len(self.original) and all(
            a is b for a, b in zip(self.markers, self.original, strict=True)
        ):
            return self.record
        return arr(self.markers)


def _is_station(marker):
    layout(marker, MARKER_CHAIN, MARKER_FIELDS)
    return marker.contents[0].values[0] == STATION_TYPE


def _archived_position(value):
    if isinstance(value, writer.WireFloat):
        value = float(value)
    return flt(value, 'Original station marker position')


def _station_position(marker, dimension):
    coordinates = catalogs.shape(marker.contents[1].value, 'OTPlotPoint', 0, ['ff'])
    return _archived_position(coordinates.contents[0].values[dimension])


def _station_snapshot(array, dimension, visible_range):
    if array is None:
        return []
    groups = []
    for i, group in enumerate(catalogs.array(array)):
        rows = []
        for j, marker in enumerate(catalogs.array(group)):
            if not _is_station(marker):
                continue
            coordinate = catalogs.shape(marker.contents[1].value, 'OTPlotPoint', 0, ['ff'])
            xy = list(coordinate.contents[0].values)
            axis_position = _archived_position(xy[dimension])
            rows.append({
                'index': j,
                'name': writer.string(marker.contents[2].value),
                'point': xy,
                'position': axis_position,
                'angle_deg': marker.contents[0].values[1],
                'color_rgb': color_rgb(marker.contents[3].value),
                'within_axis_range': visible_range[0] <= axis_position <= visible_range[1],
            })
        groups.append({'group_index': i, 'station_markers': rows})
    return groups


def _new_station_marker(sign, axis_position):
    position = flt(axis_position, 'Station marker position')
    groups = catalogs.array(native_markers([[AxisMarker(name=sign, point=[position, position],
                                                        kind='station', angle_deg=90)]]))
    return catalogs.array(groups[0])[0]


def _matching_station(operation, markers, dimension):
    need(operation.index < len(markers), 'Station marker index is outside its group')
    marker = markers[operation.index]
    need(_is_station(marker) and writer.string(marker.contents[2].value) == operation.expected_name
         and _station_position(marker, dimension) == flt(operation.expected_position, 'Expected station marker position'),
         'Station marker type, label, or native axis position differs from the selected row')
    return marker


def _update_station(operation, marker, dimension):
    result = copy(marker)
    result.contents = list(marker.contents)
    if operation.station_sign is not None and operation.station_sign != operation.expected_name:
        result.contents[2] = writer.TypedValue(b'@', string(operation.station_sign))
    if operation.position is not None:
        axis_position = flt(operation.position, 'Station marker position')
        coordinate = catalogs.shape(marker.contents[1].value, 'OTPlotPoint', 0, ['ff'])
        xy = list(coordinate.contents[0].values)
        if xy[dimension] != axis_position:
            xy[dimension] = axis_position
            result.contents[1] = writer.TypedValue(b'@', point(*xy))
    return marker if all(a is b for a, b in zip(marker.contents, result.contents, strict=True)) else result


def _edit_group(groups, operation, dimension):
    group_index = operation.group_index
    if isinstance(operation, AddStationMarker) and group_index == len(groups):
        need(len(groups) < MAX_GROUPS, 'The native axis already has 32 groups')
        groups.append(MarkerGroup(None, [], []))
    need(group_index < len(groups), 'Select an existing axis group, or append one with add')
    markers = groups[group_index].markers
    if isinstance(operation, AddStationMarker):
        index = len(markers) if operation.index is None else operation.index
        need(index <= len(markers), 'Station marker insertion index is outside its group')
        markers.insert(index, _new_station_marker(operation.station_sign, operation.position))
    elif isinstance(operation, ExistingStationMarker):
        marker = _matching_station(operation, markers, dimension)
        if isinstance(operation, DeleteStationMarker):
            markers.pop(operation.index)
        else:
            markers[operation.index] = _update_station(operation, marker, dimension)
    elif isinstance(operation, ClearStationMarkers):
        markers[:] = [marker for marker in markers if not _is_station(marker)]
    else:
        station_indices = [i for i, marker in enumerate(markers) if _is_station(marker)]
        ordered = sorted((markers[i] for i in station_indices), key=lambda marker: _station_position(marker, dimension),
                         reverse=operation.order == 'descending')
        for i, marker in zip(station_indices, ordered, strict=True):
            markers[i] = marker


def _legend_angles(group):
    angles = []
    for marker in catalogs.array(group):
        layout(marker, MARKER_CHAIN, MARKER_FIELDS)
        angle = marker.contents[0].values[1]
        angles.append(float(angle) if isfinite(angle) else None)
    return angles


def transform_legend_groups_archive(raw, args):
    root, stream, plots = load_worksheet(raw)
    need(args.plot_id in plots, 'No native Plot has that graphic ID')
    fields = plot_fields(plots[args.plot_id])
    axis = args.axis
    flip = any(isinstance(operation, FlipLegendGroup) for operation in args.operations)
    other_axis = 'y' if axis == 'x' else 'x'
    if axis == 'x' or flip:
        need(not any('run_updates' in bar for bar in describe_bars(fields['bars'].value)),
             'The original live delay bar owns this X-axis marker layer')
    counts = incoming_counts(root)
    axes = (axis, other_axis) if flip else (axis,)
    banks = {key: fields[f'{key}_markers'].value for key in axes}
    values = {key: list(owned_array(bank, counts, f'{key.upper()}-axis legend groups'))
              if bank is not None else [] for key, bank in banks.items()}
    original_graph = writer.fingerprint(root)
    original_angles = {}
    operations = []
    for operation in args.operations:
        index = operation.group_index
        need(index < len(values[axis]), 'Legend group index is outside the selected axis')
        group = values[axis][index]
        angles = _legend_angles(group)
        before_sha = writer.fingerprint(group)
        if isinstance(operation, FlipLegendGroup):
            # Stock removes the group and appends the same object. A nil
            # destination sends addObject: to nil and would discard the group.
            need(banks[other_axis] is not None, 'The opposite native legend bank is missing')
            values[axis].pop(index)
            destination = {'axis': other_axis, 'group_index': len(values[other_axis])}
            values[other_axis].append(group)
        else:
            destination = {'axis': axis, 'group_index': index}
            need(counts.get(id(group), 0) == 1, 'A shared legend group cannot rotate independently')
            for marker in catalogs.array(group):
                need(counts.get(id(marker), 0) == 1, 'A shared legend marker cannot rotate independently')
                slot = marker.contents[0].values
                angle = slot[1]
                updated = {0.0: 90.0, 90.0: -90.0, -90.0: 0.0}.get(angle)
                if updated is not None:
                    original_angles.setdefault(id(marker), (slot, angle))
                    slot[1] = updated
        operations.append({
            'action': operation.action, 'source': {'axis': axis, 'group_index': index},
            'destination': destination, 'before_angles_deg': angles, 'after_angles_deg': _legend_angles(group),
            'before_group_sha256': before_sha, 'after_group_sha256': writer.fingerprint(group),
        })

    original_banks = {}
    if flip:
        for key, bank in banks.items():
            original_banks[key] = bank.contents
            writer.set_elements(bank, values[key])
    expected = writer.fingerprint(root)
    changed = expected != original_graph
    output = writer.dump_verified(root, stream) if changed else raw
    cold, _, cold_plots = load_worksheet(output)
    cold_fields = plot_fields(cold_plots[args.plot_id])
    after = {key: [writer.fingerprint(group) for group in catalogs.array(cold_fields[f'{key}_markers'].value)]
             for key in axes}
    need(writer.fingerprint(cold) == expected
         and after == {key: [writer.fingerprint(group) for group in groups] for key, groups in values.items()},
         'The native legend group membership, order, or worksheet graph differs on cold reload')
    for key, contents in original_banks.items():
        banks[key].contents = contents
    for slot, angle in original_angles.values():
        slot[1] = angle
    need(writer.fingerprint(root) == original_graph, 'The original graph changed outside the selected legend operations')
    return output, {
        'plot_id': args.plot_id, 'axis': axis, 'operations': operations, 'after_group_sha256': after,
        'changed': changed, 'fresh_archive_reload_verified': True,
        'original_object_graph_preserved_outside_edits': True, 'native_execution': False,
    }


def edit_station_markers_archive(raw, args):
    if isinstance(args.operations[0], LegendTransform):
        return transform_legend_groups_archive(raw, args)
    root, stream, plots = load_worksheet(raw)
    need(args.plot_id in plots, 'No native Plot has that graphic ID')
    fields = plot_fields(plots[args.plot_id])
    axis = args.axis
    dimension = 0 if axis == 'x' else 1
    if axis == 'x':
        need(not any('run_updates' in bar for bar in describe_bars(fields['bars'].value)),
             'The original live delay bar owns this X-axis marker layer')
    visible = [fields[bound].value.contents[0].values[dimension] for bound in ('minimum', 'maximum')]
    slot = fields[f'{axis}_markers']
    original_array = slot.value
    counts = incoming_counts(root)
    original_groups = list(owned_array(original_array, counts, 'axis marker groups')) if original_array is not None else []
    need(len(original_groups) <= MAX_GROUPS, 'Only the reviewed 32-group axis layout is supported')
    groups = [MarkerGroup.read(record, counts) for record in original_groups]
    for group in groups:
        for marker in group.markers:
            _is_station(marker)
    need(sum(len(group.markers) for group in groups) <= MAX_POINTS, 'The original axis exceeds 8,192 markers')
    before = _station_snapshot(original_array, dimension, visible)
    for operation in args.operations:
        _edit_group(groups, operation, dimension)
    need(sum(len(group.markers) for group in groups) <= MAX_POINTS, 'An axis accepts up to 8,192 markers')
    updated_groups = [group.archived() for group in groups]
    changed = len(updated_groups) != len(original_groups) or any(
        first is not second for first, second in zip(updated_groups, original_groups)
    )
    if changed:
        original_graph = writer.fingerprint(root)
        slot.value = arr(updated_groups)
        expected_graph = writer.fingerprint(root)
        expected_markers = _station_snapshot(slot.value, dimension, visible)
        output = writer.dump_verified(root, stream)
        cold, _, cold_plots = load_worksheet(output)
        cold_axis = plot_fields(cold_plots[args.plot_id])[f'{axis}_markers']
        after = _station_snapshot(cold_axis.value, dimension, visible)
        need(writer.fingerprint(cold) == expected_graph and after == expected_markers,
             'Native station marker order or worksheet references changed after cold reload')
        slot.value = original_array
        need(writer.fingerprint(root) == original_graph, 'The original graph changed outside the selected axis field')
    else:
        output, after = raw, before
    return output, {
        'plot_id': args.plot_id,
        'axis': axis,
        'axis_range': visible,
        'before': before,
        'after': after,
        'operations': [operation.model_dump(exclude_none=True) for operation in args.operations],
        'changed': changed,
        'original_object_graph_preserved_outside_edits': True,
        'fresh_archive_reload_verified': changed,
    }


class PlotStationMarkerTools(PlotTools):
    def edit_station_markers(self, args):
        source, raw = self.source(args.source)
        try:
            output, receipt = edit_station_markers_archive(raw, args)
        except (ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError) as exc:
            raise APIError('NATIVE_PLOT_STATION_MARKERS_INVALID', str(exc)[:500]) from exc
        return self.publish(args, source, raw, output, receipt)
