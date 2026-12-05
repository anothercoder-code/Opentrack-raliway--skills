"""Native StationModel type, interlock symbol, visibility and quarter-turns."""
from typing import Literal

from pydantic import StrictBool, model_validator

from ..errors import APIError
from . import catalogs, writer
from .bundle_tools import Source
from .multi_document.core import layout, need
from .next_tools import Ordinal, Save
from .saved_plot_tools import load_worksheet
from .tools import ArchiveTools, Input, sha
from .zero_generation.topology import flt


STATION_TYPES = {'manned': 2, 'unmanned': 3, 'halt': 4, 'service': 5, 'depot': 6, 'junction': 7}
INTERLOCK_TYPES = {'none': 1, 'mechanical': 2, 'electromechanical': 3, 'electric': 4, 'electronic': 5}


class InspectStationGraphic(Input):
    worksheet: Source
    graphic_id: Ordinal


class StationGraphicChanges(Input):
    station_type: Literal['manned', 'unmanned', 'halt', 'service', 'depot', 'junction'] | None = None
    signal_box: Literal['none', 'mechanical', 'electromechanical', 'electric', 'electronic'] | None = None
    show_icon: StrictBool | None = None
    delta_degrees: Literal[-90, 90] | None = None

    @model_validator(mode='after')
    def explicit_changes(self):
        if not self.model_fields_set or any(getattr(self, key) is None for key in self.model_fields_set):
            raise ValueError('Provide explicit non-null station graphic changes')
        return self


class EditStationGraphic(Save):
    worksheet: Source
    graphic_id: Ordinal
    changes: StationGraphicChanges


def select(raw, graphic_id):
    root, stream, _ = load_worksheet(raw)
    matches = [model for model in catalogs.array(root.contents[2].value)
               if model.contents[0].value == graphic_id and writer.kind(model) == 'OTStationModel']
    need(len(matches) == 1, 'Choose one exact native StationModel graphic ID')
    model = matches[0]
    version = model.clazz.version
    graphic = model.clazz.superclass.version
    need(version in (0, 1) and graphic in (0, 1), 'Unsupported native StationModel layout')
    fields = ['i', 'f', 'f', 'f', 'i', 'i'] + (['@'] if graphic else [])
    start = len(fields)
    fields += ['@', 'ii'] + (['ii'] if version else [])
    layout(model, [('OTStationModel', version), ('OTGraphicModel', graphic), ('NSObject', 0)], fields)
    return root, stream, model, start


def describe(model, start):
    station_type, interlock = model.contents[start + 1].values
    icon = model.contents[start + 2].values[0] if model.clazz.version == 1 else 1
    return {
        'graphic_id': model.contents[0].value, 'station_sign': catalogs.text(model.contents[start].value),
        'station_type': next((key for key, code in STATION_TYPES.items() if code == station_type), None),
        'signal_box': next((key for key, code in INTERLOCK_TYPES.items() if code == interlock), None),
        'station_type_code': station_type, 'signal_box_code': interlock, 'show_icon_code': icon,
        'show_icon': icon != 0, 'angle_degrees': model.contents[1].value,
        'center_xy': [model.contents[2].value, model.contents[3].value],
    }


def edit_archive(raw, graphic_id, changes):
    root, stream, model, start = select(raw, graphic_id)
    signature = writer.fingerprint(root)
    before = describe(model, start)
    updates = {}
    if changes.station_type is not None:
        updates[start + 1, 0] = STATION_TYPES[changes.station_type]
    if changes.signal_box is not None:
        updates[start + 1, 1] = INTERLOCK_TYPES[changes.signal_box]
    if changes.show_icon is not None:
        need(model.clazz.version == 1, 'Native StationModel0 defaults to a shown icon and does not store this field')
        updates[start + 2, 0] = int(changes.show_icon)
    if changes.delta_degrees is not None:
        angle = before['angle_degrees'] + changes.delta_degrees
        if angle > 360:
            angle -= 360
        elif angle < 0:
            angle += 360
        updates[1, 0] = flt(angle, 'Native station graphic angle')
    prior = {(group, slot): model.contents[group].values[slot] for group, slot in updates}
    for (group, slot), value in updates.items():
        model.contents[group].values[slot] = value
    after = describe(model, start)
    output = writer.dump_verified(root, stream)
    reloaded, _, saved, saved_start = select(output, graphic_id)
    need(describe(saved, saved_start) == after, 'Station graphic settings differ on readback')
    for (group, slot), value in prior.items():
        saved.contents[group].values[slot] = value
    need(writer.fingerprint(reloaded) == signature, 'Unselected native worksheet content changed')
    return output, before, after


class StationGraphics(ArchiveTools):
    def read_worksheet(self, source):
        path = self.path(source.path)
        if path.suffix.casefold() != '.opentrack':
            raise APIError('NATIVE_STATION_GRAPHIC_SOURCE', 'Use an ordinary .opentrack worksheet')
        raw = self.secure_bytes(path)
        if sha(raw) != source.sha256:
            raise APIError('SOURCE_CHANGED', 'Worksheet differs from the requested SHA-256')
        return path, raw

    @staticmethod
    def inspect_archive(raw, graphic_id):
        try:
            _, _, model, start = select(raw, graphic_id)
            return describe(model, start)
        except (ValueError, TypeError, AttributeError, IndexError) as exc:
            raise APIError('NATIVE_STATION_GRAPHIC_INVALID', str(exc)[:500]) from exc

    def inspect(self, args):
        _, raw = self.read_worksheet(args.worksheet)
        return {'source_sha256': sha(raw), **self.inspect_archive(raw, args.graphic_id)}

    def edit(self, args):
        source, raw = self.read_worksheet(args.worksheet)
        try:
            output, before, after = edit_archive(raw, args.graphic_id, args.changes)
        except (ValueError, TypeError, AttributeError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_STATION_GRAPHIC_INVALID', str(exc)[:500]) from exc
        result = {'saved': False, 'preview_only': args.preview_only, 'source_sha256': sha(raw),
                  'output_sha256': sha(output), 'before': before, 'after': after,
                  'unselected_graph_preserved': True, 'fresh_archive_reload_verified': True}
        if args.preview_only:
            if self.secure_bytes(source) != raw:
                raise APIError('SOURCE_CHANGED', 'Worksheet changed during preview')
            return result
        if self.path(args.target_path).suffix.casefold() != '.opentrack':
            raise APIError('NATIVE_STATION_GRAPHIC_TARGET', 'Use a fresh .opentrack worksheet target')
        if len(output) > 20 * 1024 * 1024:
            raise APIError('ARCHIVE_SIZE', 'Generated worksheet exceeds 20 MiB')
        return self.save_copy(source, raw, output, result, args.target_path,
                              validate_output=lambda blob: self.inspect_archive(blob, args.graphic_id))


def tool_definitions(root):
    service = StationGraphics(root)
    return [
        ('opentrack_inspect_saved_station_graphic', 'Read the native StationModel icon, position and station sign.',
         InspectStationGraphic, service.inspect),
        ('opentrack_edit_saved_station_graphic',
         'Save original StationModel type, signal box, visibility and quarter-turn without replacing its identity.',
         EditStationGraphic, service.edit, False, False),
    ]
