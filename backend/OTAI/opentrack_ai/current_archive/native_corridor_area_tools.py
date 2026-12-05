
"""Edit the original .otsimcor area bank and document legend option."""

from copy import copy
from math import isfinite
from typing import Annotated, Literal

from pydantic import Field, StrictBool, StrictFloat, StrictInt, StrictStr, model_validator

from ..errors import APIError
from . import writer as w
from .bundle_tools import Source
from .graph_references import incoming_counts
from .multi_document.core import layout, need
from .next_tools import Save
from .plot_annotations import RGB, color, color_rgb
from .plot_point_files import gray
from .project_workflow.relocation import DIAGRAM
from .tools import ArchiveTools, Input, sha
from .zero_generation.native_signal_routes import arr, obj, string
from .zero_generation.topology import flt


LEGEND_BIT = 0x100
SHOW_ACTUAL_BIT = 0x400
OPTIONS_SLOT = 13
AREA_SLOT = 25
AREA_CLASS = [('OTCorridorArea', 0), ('NSObject', 0)]
AREA_LAYOUT = ['i', 'f', 'f', 'f', 'f', 'i', '@', 'i', 'i', '@', '@']
COORDINATES = {
    'from_distance_m': 1, 'to_distance_m': 2,
    'from_time_s': 3, 'to_time_s': 4,
}
MAX_AREAS = 1024
AreaName = Annotated[StrictStr, Field(max_length=190, pattern=r'^[ -~]*$')]
Coordinate = Annotated[StrictFloat | StrictInt, Field(ge=0, le=1_000_000_000, allow_inf_nan=False)]


Alpha = Annotated[StrictFloat | StrictInt, Field(ge=0, le=1, allow_inf_nan=False)]


class AreaRef(Input):
    index: Annotated[StrictInt, Field(ge=0, lt=MAX_AREAS)]
    expected_area_sha256: Annotated[StrictStr, Field(pattern=r'^[0-9a-f]{64}$')]


class AreaChanges(Input):
    name: AreaName | None = None
    enabled: StrictBool | None = None
    from_distance_m: Coordinate | None = None
    to_distance_m: Coordinate | None = None
    from_time_s: Coordinate | None = None
    to_time_s: Coordinate | None = None
    filled: StrictBool | None = None
    patterned: StrictBool | None = None
    fill_rgb: RGB | None = None
    pattern_rgb: RGB | None = None
    fill_alpha: Alpha | None = None
    pattern_alpha: Alpha | None = None

    @model_validator(mode='after')
    def explicit_changes(self):
        if not self.model_fields_set:
            raise ValueError('Supply at least one area change')
        if any(getattr(self, field) is None for field in self.model_fields_set - COORDINATES.keys()):
            raise ValueError('Only area coordinates can be cleared')
        return self


class CreateArea(Input):
    action: Literal['create']
    area: AreaChanges


class EditArea(Input):
    action: Literal['edit']
    selection: AreaRef
    changes: AreaChanges


class DuplicateArea(Input):
    action: Literal['duplicate']
    selection: AreaRef
    name: AreaName


class DeleteArea(Input):
    action: Literal['delete']
    selection: AreaRef


AreaCommand = Annotated[CreateArea | EditArea | DuplicateArea | DeleteArea, Field(discriminator='action')]


class InspectAreas(Input):
    source: Source


class EditAreas(Save):
    source: Source
    operations: Annotated[list[AreaCommand], Field(max_length=128)] = Field(default_factory=list)
    show_legend: StrictBool | None = None

    @model_validator(mode='after')
    def explicit_action(self):
        if not self.operations and self.show_legend is None:
            raise ValueError('Supply area operations or show_legend')
        return self


def area_bank(root):
    version = root.clazz.version
    need(version in (11, 12, 13), 'Expected native Corridor document version 11, 12 or 13')
    layout(root, [('OTCorridorDocument', version), ('NSObject', 0)], DIAGRAM[:version + 13])
    flags = root.contents[OPTIONS_SLOT].value
    need(type(flags) is int and 0 <= flags <= 0xFFFF, 'Unsupported Corridor display flags')
    if version < 13 or root.contents[AREA_SLOT].value is None:
        return None, []
    bank = root.contents[AREA_SLOT].value
    need(w.kind(bank) in ('NSMutableArray', 'NSArray'), 'Expected a native Corridor area array')
    expected = ([(w.kind(bank), 0), ('NSObject', 0)] if w.kind(bank) == 'NSArray' else
                [('NSMutableArray', 0), ('NSArray', 0), ('NSObject', 0)])
    rows = w.elements(bank)
    need(len(rows) <= MAX_AREAS, 'Corridor contains too many area rows')
    layout(bank, expected, ['i'] + ['@'] * len(rows))
    counts = incoming_counts(root)
    need(counts[id(bank)] == 1 and all(counts[id(row)] == 1 for row in rows),
         'Unsupported shared Corridor area records')
    return bank, rows


def color_summary(record):
    if record is None:
        return None
    rgb = color_rgb(record)
    if rgb is None:
        return {'space': 'other_native', 'archive_sha256': w.fingerprint(record)}
    channels = record.contents[1]
    if channels.encodings != [b'f'] * len(channels.values) or not 0 <= channels.values[-1] <= 1:
        return {'space': 'other_native', 'archive_sha256': w.fingerprint(record)}
    return {'space': 'calibrated_white' if record.contents[0].value == 3 else 'calibrated_rgb',
            'values': [float(component) for component in channels.values], 'rgb': rgb}


def revised_color(existing, rgb, alpha, default):
    record = existing if existing is not None else default
    if rgb is not None:
        record = color(rgb)
    if alpha is None:
        return record
    summary = color_summary(record)
    need(summary['space'] in ('calibrated_white', 'calibrated_rgb'),
         'Supply explicit RGB when changing the opacity of an unsupported native color space')
    tag, channels = record.contents
    return obj([('NSColor', 0), ('NSObject', 0)], [
        ('c', [tag.value]),
        ('f' * len(channels.values), [*channels.values[:-1], flt(alpha, 'Area color alpha')]),
    ])


def describe_area(record, index):
    layout(record, AREA_CLASS, AREA_LAYOUT)
    groups = record.contents
    fields = {field: groups[slot].value for field, slot in COORDINATES.items()}
    need(all(isfinite(value) and (value == -1.0 or value >= 0) for value in fields.values()),
         'Unsupported native area coordinate')
    colors = [groups[slot].value for slot in (9, 10)]
    need(all(value is None or w.kind(value) == 'NSColor' for value in colors),
         'Unsupported native Corridor area color object')
    # The stock coder reads an int from each adjacent char ivar. Its second
    # decode overwrites the pattern byte read in the first int.
    return {
        'index': index,
        'area_sha256': w.fingerprint(record),
        'name': w.string(groups[6].value),
        'enabled': bool(groups[0].value & 0xFF),
        **{field: None if value == -1.0 else float(value) for field, value in fields.items()},
        'native_area_type': groups[5].value,
        'filled': bool(groups[7].value & 0xFF),
        'patterned': bool(groups[8].value & 0xFF),
        'fill_color': color_summary(colors[0]),
        'pattern_color': color_summary(colors[1]),
    }


def describe_document(root, rows):
    legend = bool(root.contents[OPTIONS_SLOT].value & LEGEND_BIT)
    areas = [describe_area(row, index) for index, row in enumerate(rows)]
    return {
        'document_class_version': root.clazz.version,
        'show_legend': legend,
        'areas': areas,
        'enabled_area_indices': [area['index'] for area in areas if area['enabled']],
    }


def default_area():
    return obj(AREA_CLASS, [
        ('i', [1]), *[('f', [-1.0])] * 4, ('i', [-1]), ('@', [string('')]),
        ('i', [1]), ('i', [0]), ('@', [gray(flt(2 / 3, 'Native light gray'))]),
        ('@', [gray(0.0)]),
    ])


def edit_area(record, changes):
    source = record.contents
    revised = obj(AREA_CLASS, [(encoding, group.values[:])
                               for encoding, group in zip(AREA_LAYOUT, source, strict=True)])
    groups = revised.contents
    if 'name' in changes:
        groups[6].value = string(changes['name'])
    if 'enabled' in changes:
        groups[0].value = (groups[0].value & ~0xFF) | int(changes['enabled'])
    for field in changes.keys() & COORDINATES.keys():
        value = changes[field]
        groups[COORDINATES[field]].value = flt(-1.0 if value is None else value, field)
    if {'from_distance_m', 'to_distance_m'} & changes.keys():
        start, end = groups[1].value, groups[2].value
        if 0 <= end < start:
            groups[1].value, groups[2].value = end, start
    if 'filled' in changes:
        groups[7].value = (groups[7].value & ~0xFF) | int(changes['filled'])
    if 'patterned' in changes:
        groups[8].value = (groups[8].value & ~0xFF) | int(changes['patterned'])
    if {'filled', 'patterned'} & changes.keys():
        groups[7].value = (groups[7].value & ~0xFF00) | ((groups[8].value & 0xFF) << 8)
    if {'fill_rgb', 'fill_alpha'} & changes.keys():
        groups[9].value = revised_color(groups[9].value, changes.get('fill_rgb'),
                                         changes.get('fill_alpha'), gray(flt(2 / 3, 'Native light gray')))
    if {'pattern_rgb', 'pattern_alpha'} & changes.keys():
        groups[10].value = revised_color(groups[10].value, changes.get('pattern_rgb'),
                                          changes.get('pattern_alpha'), gray(0.0))
    return revised


def protected_graph(root):
    projection = copy(root)
    projection.contents = root.contents[:]
    option = root.contents[OPTIONS_SLOT].value & ~LEGEND_BIT
    projection.contents[OPTIONS_SLOT] = w.TypedValue(b'i', option)
    if root.clazz.version == 13:
        projection.contents[AREA_SLOT] = w.TypedValue(b'@', None)
    return w.fingerprint(projection)


def edit_archive(raw, commands, legend):
    root, archive_version = w.load_next_compatible(raw)
    bank, original = area_bank(root)
    before = describe_document(root, original)
    if commands and root.clazz.version < 13:
        # Older archives acquire default time format fields and an empty bank in
        # the stock decoder. Replace no topology or simulation banks.
        if root.clazz.version == 11:
            root.contents.append(w.TypedGroup([b'i', b'i'], [0, 0]))
            root.contents[OPTIONS_SLOT].value |= SHOW_ACTUAL_BIT
        root.clazz = w.Class(b'OTCorridorDocument', 13, root.clazz.superclass)
        root.contents.append(w.TypedValue(b'@', None))
    protected = protected_graph(root)
    rows = original[:]
    appended = []
    for command in commands:
        if isinstance(command, CreateArea):
            appended.append(edit_area(default_area(), command.area.model_dump(exclude_unset=True)))
            continue
        index = command.selection.index
        need(index < len(original) and before['areas'][index]['area_sha256'] ==
             command.selection.expected_area_sha256,
             'Selected area differs from the reviewed original row')
        record = rows[index]
        need(record is not None, 'Selected area was already deleted by an earlier operation')
        if isinstance(command, EditArea):
            rows[index] = edit_area(record, command.changes.model_dump(exclude_unset=True))
        elif isinstance(command, DuplicateArea):
            appended.append(edit_area(record, {'name': command.name}))
        else:
            rows[index] = None
    final_rows = [row for row in rows if row is not None] + appended
    need(len(final_rows) <= MAX_AREAS, 'Result exceeds the supported number of Corridor areas')
    if commands:
        if w.kind(bank) != 'NSMutableArray':
            root.contents[AREA_SLOT].value = arr(final_rows)
        else:
            w.set_elements(bank, final_rows)
    if legend is not None:
        flags = root.contents[OPTIONS_SLOT]
        flags.value = (flags.value | LEGEND_BIT) if legend else (flags.value & ~LEGEND_BIT)
    expected = describe_document(root, final_rows)
    result = w.dump_verified(root, archive_version)
    fresh, _ = w.load_next_compatible(result)
    _, fresh_rows = area_bank(fresh)
    actual = describe_document(fresh, fresh_rows)
    need(actual == expected, 'Native area or legend settings differ after archive readback')
    need(protected_graph(fresh) == protected, 'Non-area Corridor data changed during publication')
    return result, before, actual


class CorridorAreaTools(ArchiveTools):
    def read_source(self, source):
        path = self.path(source.path)
        if path.suffix.casefold() != '.otsimcor':
            raise APIError('CORRIDOR_AREA_PATH', 'Select a saved .otsimcor running diagram')
        raw = self.secure_bytes(path)
        if sha(raw) != source.sha256:
            raise APIError('SOURCE_CHANGED', 'Corridor source differs from the inspected SHA-256')
        return path, raw

    @staticmethod
    def inspect_archive(raw):
        try:
            root, _ = w.load_next_compatible(raw)
            _, rows = area_bank(root)
            return describe_document(root, rows)
        except (ValueError, TypeError, AttributeError, IndexError, OverflowError) as exc:
            raise APIError('CORRIDOR_AREA_FORMAT', str(exc)[:500]) from exc

    def inspect(self, args):
        _, raw = self.read_source(args.source)
        return {'source': args.source.model_dump(), **self.inspect_archive(raw),
                'native_application_started': False}

    def edit(self, args):
        source, raw = self.read_source(args.source)
        try:
            output, before, after = edit_archive(raw, args.operations, args.show_legend)
        except (ValueError, TypeError, AttributeError, IndexError, OverflowError) as exc:
            raise APIError('CORRIDOR_AREA_FORMAT', str(exc)[:500]) from exc
        if len(output) > 20 * 1024 * 1024:
            raise APIError('ARCHIVE_SIZE', 'Edited Corridor archive exceeds the supported size')
        receipt = {
            'source': args.source.model_dump(),
            'output_sha256': sha(output),
            'before': before,
            'after': after,
            'saved': False,
            'preview_only': args.preview_only,
            'fresh_archive_reload_verified': True,
            'unselected_corridor_graph_preserved': True,
            'native_application_started': False,
            'native_render_verified': False,
        }
        if args.preview_only:
            if self.secure_bytes(source) != raw:
                raise APIError('SOURCE_CHANGED', 'Corridor archive changed during preview')
            return receipt
        if self.path(args.target_path).suffix.casefold() != '.otsimcor':
            raise APIError('CORRIDOR_AREA_PATH', 'Use a fresh .otsimcor destination')
        return self.save_copy(source, raw, output, receipt, args.target_path,
                              validate_output=self.inspect_archive)


def tool_definitions(root):
    service = CorridorAreaTools(root)
    return [
        ('opentrack_inspect_native_corridor_areas',
         'Read archived running-diagram areas, exact row hashes and the native legend option.',
         InspectAreas, service.inspect),
        ('opentrack_edit_native_corridor_areas',
         'Create, edit, duplicate or delete native running-diagram areas and set the Corridor legend option.',
         EditAreas, service.edit, False, False),
    ]

