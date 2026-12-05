"""Read OpenTrack's BVConsulting/Banverket format 6 into a native worksheet."""

from dataclasses import dataclass
from decimal import Decimal
from hashlib import sha256
from math import isfinite
import re

from . import writer
from .graph_references import incoming_counts
from .infrastructure_ivt import (
    MAX_SOURCE_BYTES, Row, decimal_value, materialize_line, native_exchange_drawing, native_numeric_tunnel,
    require, tunnel,
)
from .infrastructure_signal_profile import attach_template_signals, inspect_signal_template, native_exchange_signal_profile
from .multi_document.core import layout
from .saved_rich_labels import RTF_LIMIT, make_label_model, quote_text
from .zero_generation import native_signal_routes as native, topology


# Helvetica-Bold AFM advances, indexed by Windows-1252 byte minus 0x20.
# The legacy font has no Euro glyph. Use a standard fallback advance for it.
_STATION_LABEL_ADVANCES = (
    278, 333, 474, 556, 556, 889, 722, 238, 333, 333, 389, 584, 278, 333, 278, 278,  # 20
    556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 333, 333, 584, 584, 584, 611,  # 30
    975, 722, 722, 722, 722, 667, 611, 778, 722, 278, 556, 722, 611, 833, 722, 778,  # 40
    667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 333, 278, 333, 584, 556,  # 50
    333, 556, 611, 556, 611, 556, 333, 611, 611, 278, 278, 556, 278, 889, 611, 611,  # 60
    611, 611, 389, 556, 333, 611, 556, 778, 556, 556, 500, 389, 280, 389, 584, 0,    # 70
    556, 0,   278, 556, 500, 1000, 556, 556, 333, 1000, 667, 333, 1000, 0, 611, 0,  # 80
    0,   278, 278, 500, 500, 350, 556, 1000, 333, 1000, 556, 333, 944, 0, 500, 667,  # 90
    278, 333, 556, 556, 556, 556, 280, 556, 333, 737, 370, 556, 584, 333, 737, 333,  # A0
    400, 584, 333, 333, 333, 611, 556, 278, 333, 333, 365, 556, 834, 834, 834, 611,  # B0
    722, 722, 722, 722, 722, 722, 1000, 722, 667, 667, 667, 667, 278, 278, 278, 278, # C0
    722, 722, 778, 778, 778, 778, 778, 584, 778, 722, 722, 722, 722, 667, 667, 611,  # D0
    556, 556, 556, 556, 556, 556, 889, 556, 556, 556, 556, 556, 278, 278, 278, 278,  # E0
    611, 611, 611, 611, 611, 611, 611, 584, 611, 611, 611, 611, 611, 556, 611, 556,  # F0
)
_STATION_LABEL_RTF = (
    b'{\\rtf0\\ansi{\\fonttbl\\f0\\fswiss Helvetica;}\n\\pard'
    + b''.join(b'\\tx%d' % stop for stop in range(560, 6721, 560))
    + b'\\ql\\qnatural\n\n\\f0\\b\\fs28 \\cf0 '
)
_STATION_INSPECTOR_TYPE = 7
_NATIVE_DECIMAL = re.compile(r'-?[0-9]+(?:[.,][0-9]+)?')
_NATIVE_TUNNEL_NAME = re.compile(r'no tunnel|tunnel (?:single|double),? (?:smooth|rough)', re.IGNORECASE | re.ASCII)
_NATIVE_NUMERIC_COLUMNS = {
    0: ('position', 10_000_000),
    2: ('kilometre post', 10_000_000),
    3: ('X coordinate', 16_777_216),
    4: ('Y coordinate', 16_777_216),
    **{column: ('speed', 1000) for column in range(5, 11)},
    11: ('gradient', 1000),
    12: ('radius', 10_000_000),
    13: ('tunnel factor', 1000),
}


@dataclass(frozen=True)
class SourceRow:
    line: int
    position: Decimal
    name: str
    kilometre: float
    coordinate: tuple[int | None, int | None]
    forward: tuple
    reverse: tuple
    gradient: float | None
    radius: float | None
    track_type: int | None
    signals: tuple[str, str]
    station: str


def _float32(value):
    return float(topology.flt(float(value), 'Banverket numeric field'))


def _direct_float(value, label):
    # Speed, radius and tunnel-factor getters call NSString.floatValue
    # directly. Position, kilometration and gradient replace decimal commas.
    decimal_value(value, label)
    return _float32(value.split(',', 1)[0])


def _speed(value):
    if not value:
        return None
    result = _direct_float(value, 'speed')
    require(result <= 1000, 'speed is outside the reviewed native 0–1000 km/h range')
    return int(result) if result > 0 else None


def _axis(value):
    if not value:
        return None
    decimal_value(value, 'drawing coordinate')
    integer_prefix = re.match(r'[+-]?\d+', value)
    require(integer_prefix is not None, 'drawing coordinate requires an integer part')
    result = int(integer_prefix[0])
    require(abs(result) <= 16777216, 'drawing coordinate exceeds the exact binary32 integer range')
    return result


def _tunnel(value):
    if not value:
        return None
    if re.match(r'[0-9]', value):
        return native_numeric_tunnel(_direct_float(value, 'tunnel factor'))
    return tunnel(value)


def _banverket_fields(raw, encoding):
    require(0 < len(raw) <= MAX_SOURCE_BYTES, 'Expected bounded nonempty Banverket text')
    data_count = 0
    for line_no, line in enumerate(raw.split(b'\n'), 1):
        line = line.removesuffix(b'\r')
        require(len(line) <= 1022, f'Banverket line {line_no} exceeds the native row size')
        try:
            text = line.decode(encoding).lstrip(' \t')
        except UnicodeError as exc:
            raise ValueError(f'Banverket line {line_no} is invalid {encoding} text') from exc
        if not text or text.startswith('//'):
            continue
        require(all(ch == '\t' or ch.isprintable() for ch in text),
                f'Banverket line {line_no} contains unsupported control characters')
        columns = text.split('\t')
        require(len(columns) <= 17, f'Banverket line {line_no}: format 6 has at most 17 columns')
        columns += [''] * (17 - len(columns))
        data_count += 1
        require(data_count <= 1000, 'Banverket supports at most 1000 source rows per worksheet')
        yield line_no, columns


def _banverket_records(raw, encoding):
    rows = []
    last_position = last_km = 0.0
    for line_no, columns in _banverket_fields(raw, encoding):
        try:
            position = decimal_value(columns[0], 'position [m]')
            native_position = float(position)
            km_text = columns[2].strip()
            if km_text:
                km = _float32(decimal_value(km_text, 'kilometre post [km]'))
            else:
                inherited_km = last_km + (native_position - last_position) / 1000.0
                km = _float32(f'{_float32(inherited_km):.3f}')
            row = SourceRow(
                line_no, position, columns[1], km,
                (_axis(columns[3].strip()), _axis(columns[4].strip())),
                tuple(_speed(value.strip()) for value in columns[5:8]),
                tuple(_speed(value.strip()) for value in columns[8:11]),
                _float32(decimal_value(columns[11], 'gradient [per mille]')) if columns[11].strip() else None,
                _direct_float(columns[12].strip(), 'radius [m]') if columns[12].strip() else None,
                _tunnel(columns[13].strip()), (columns[14], columns[15]), columns[16],
            )
            last_position, last_km = _float32(native_position), km
        except (ValueError, OverflowError) as exc:
            raise ValueError(f'Banverket line {line_no}: {exc}') from exc
        rows.append((row, columns))
    require(len(rows) >= 2, 'Banverket needs at least two source rows')
    return rows


def parse_banverket(raw, encoding='cp1252'):
    return [row for row, _ in _banverket_records(raw, encoding)]


def _selected_rows(rows, selected_source_lines):
    if selected_source_lines is None:
        return rows
    selected = set(selected_source_lines)
    require(len(selected) == len(selected_source_lines), 'Each source line may be selected only once')
    result = [row for row in rows if row.line in selected]
    require(len(result) == len(selected) >= 2, 'Select at least two exact Banverket source data lines')
    return result


def _span_length(start, stop):
    return int(_float32(abs(float(stop.position) - float(start.position))) + 0.5)


def _validate_native_fields(fields):
    for column, (name, limit) in _NATIVE_NUMERIC_COLUMNS.items():
        value = fields[column]
        if not value or (column == 13 and _NATIVE_TUNNEL_NAME.fullmatch(value)):
            continue
        require(len(value) <= 24 and _NATIVE_DECIMAL.fullmatch(value) is not None,
                f'{name} requires a plain decimal with no surrounding whitespace')
        amount = Decimal(value.replace(',', '.'))
        require(abs(amount) <= limit, f'{name} exceeds the reviewed native limit of {limit}')
        if 5 <= column <= 10 or column == 13:
            require(amount >= 0, f'{name} cannot be negative')
    for column in (1, 14, 15, 16):
        require(len(fields[column]) <= 128, 'vertex, signal and station labels are limited to 128 bytes')
    require(len(fields[13]) <= 32, 'tunnel description is limited to 32 bytes')
    require(all(fields[column].isascii() for column in (13, 14, 15)), 'signal and tunnel descriptions require ASCII')


def make_banverket_native_import_plan(raw, selected_source_lines=None, *, source_encoding='cp1252'):
    """Stage an exact Windows-1252 table and bind its stock preview in file order."""
    parsed = _banverket_records(raw, source_encoding)
    rows = [row for row, _ in parsed]
    if selected_source_lines is not None:
        require(all(type(line) is int for line in selected_source_lines), 'Banverket selections require integer source lines')
    selected = _selected_rows(rows, selected_source_lines)
    selected_lines = [row.line for row in selected]
    selected_set = set(selected_lines)
    records, preview = [], []
    for row, fields in parsed:
        try:
            _validate_native_fields(fields)
            record = '\t'.join(fields).encode('cp1252')
        except UnicodeEncodeError as exc:
            raise ValueError(f'Banverket line {row.line}: the stock table requires Windows-1252 text') from exc
        except ValueError as exc:
            raise ValueError(f'Banverket line {row.line}: {exc}') from exc
        require(len(record) <= 1022, f'Banverket line {row.line}: padded stock row exceeds 1022 bytes')
        records.append(record + b'\r\n')
        preview.append({'position': fields[0], 'forward': fields[1], 'signal_forward': fields[14],
                        'signal_reverse': fields[15], 'station': fields[16]})
    lengths = [_span_length(start, stop) for start, stop in zip(selected, selected[1:])]
    require(any(lengths) and max(lengths) <= 2147483647, 'Banverket requires nonzero track and signed 32-bit segment lengths')
    canonical = b''.join(records)
    return {
        'canonical_table': canonical, 'canonical_table_sha256': sha256(canonical).hexdigest(),
        'expected_preview': preview, 'preview_source_lines': [row.line for row in rows],
        'selected_rows': [index for index, row in enumerate(rows) if row.line in selected_set],
        'selected_source_lines': selected_lines, 'lengths_m': lengths,
    }


def _defaults_with(default, overrides):
    return tuple(overrides[index] if index < len(overrides) and overrides[index] is not None else value
                 for index, value in enumerate(default))


def _layout(header, rows, y_offset_pt):
    all_lengths = [_span_length(start, stop) for start, stop in zip(rows, rows[1:])]
    for start, length in zip(rows, all_lengths):
        require(length <= 2147483647, f'Banverket line {start.line}: native segment length overflows int32')
    lines = [row.line for row in rows]
    coordinates, reversed_drawings = native_exchange_drawing(
        header, lines, [row.coordinate for row in rows], all_lengths, y_offset_pt, 'Banverket',
    )
    used_indices = [index for index, length in enumerate(all_lengths) if length]
    lengths = [all_lengths[index] for index in used_indices]
    skipped = [lines[index] for index, length in enumerate(all_lengths) if not length]
    return coordinates, lengths, used_indices, skipped, reversed_drawings


def _materialization_rows(rows, default_limits, physical_starts):
    forward, default_reverse = zip(*default_limits, strict=True)
    reverse = incoming_reverse = default_reverse
    grade = radius = 0.0
    track_type = 1
    used = set(physical_starts)
    points = []
    last_index = len(rows) - 1
    for index, row in enumerate(rows):
        # Stock carries speeds across selected rows before dropping zero spans and builds the terminal fresh.
        forward = _defaults_with(forward, row.forward)
        reverse = _defaults_with(default_reverse if index == last_index else reverse, row.reverse)
        if index - 1 in used:
            incoming_reverse = reverse
        if row.gradient is not None:
            grade = row.gradient
        if row.radius is not None:
            radius = row.radius
        if row.track_type is not None:
            track_type = row.track_type
        if index not in used and index != last_index:
            continue
        points.append((Row(row.line, row.position, (row.name, row.name), (row.kilometre, row.kilometre),
                           forward, incoming_reverse, grade, radius, track_type, (None, None), row.station), row))
    return points


def _mapped_signal(label, template):
    profile = native_exchange_signal_profile(label, case_sensitive=False)
    if profile is not None:
        type_raw, main_role, virtual = profile
        return {'type_raw': type_raw, 'main_role': template['main_role'] if main_role is None else main_role,
                'virtual': virtual}
    # Existing format 6 files also use abbreviated main and distant descriptors.
    # Original substring priority matters for compound main aspects.
    text = label.lower()
    role = template['main_role']
    if 'main' in text:
        type_raw = next((code for aspect, code in (('2 asp', 24), ('3 asp', 25), ('4 asp', 26)) if aspect in text),
                        2 if 'distant' in text else 1)
        role = 4 if 'exit' in text else 2 if 'home' in text else 3
    elif 'distant' in text:
        type_raw = 27 if '2 asp' in text else 3
    elif 'shunt' in text:
        type_raw = 4
    else:
        raise ValueError(f'Unsupported Banverket signal label {label!r}')
    return {'type_raw': type_raw, 'main_role': role, 'virtual': 'virt' in text}


def _station_label_placements(raw, signs):
    root, _, models, records = native.document(raw)
    references = incoming_counts(root)
    placements = {}
    for station in models:
        if writer.kind(station) != 'OTStationModel':
            continue
        version = station.clazz.version
        graphic = getattr(station.clazz.superclass, 'version', None)
        require(version in (0, 1) and graphic in (0, 1), 'Unsupported template StationModel layout')
        layout(station, [('OTStationModel', version), ('OTGraphicModel', graphic), ('NSObject', 0)],
               ['i', 'f', 'f', 'f', 'i', 'i', *(['@'] if graphic else []), '@', 'ii', *(['ii'] if version else [])])
        sign = writer.string(station.contents[6 + graphic].value)
        if sign not in signs:
            continue
        require(sign not in placements, f'Duplicate template station sign {sign!r}')
        label = station.contents[6].value if graphic else None
        if label is None:
            placements[sign] = None
            continue
        require(writer.kind(label) == 'OTLabelModel', f'Template station {sign!r} has an unsupported label')
        graphic = getattr(label.clazz.superclass, 'version', None)
        require(graphic in (0, 1), 'Unsupported template LabelModel layout')
        layout(label, [('OTLabelModel', 1), ('OTGraphicModel', graphic), ('NSObject', 0)],
               ['i', 'f', 'f', 'f', 'i', 'i', *(['@'] if graphic else []), '@', 'ffff', '@', 'iii', '@', '@'])
        index = 6 + graphic
        label_id = label.contents[0].value
        require(records.get(label_id) is label and references[id(label)] == 2
                and label.contents[index + 2].value is station,
                f'Template station {sign!r} requires a uniquely owned worksheet label')
        left, bottom, width, height = label.contents[index + 1].values
        station_y = station.contents[3].value
        require(label.contents[1].value == 0 and label.contents[index + 3].values[1] == 0
                and all(isfinite(value) for value in (left, bottom, width, height, station_y))
                and width > 0 and height > 0,
                f'Template station {sign!r} requires an unrotated label with a finite frame')
        placements[sign] = {'source_station_id': station.contents[0].value, 'source_label_id': label_id,
                            'bottom_offset_pt': bottom - station_y}
    return placements


def _apply_station_graphics(document, stations, station_label_template):
    if not stations:
        return document
    placements = (_station_label_placements(station_label_template, {row['sign'] for row in stations})
                  if station_label_template is not None else {})
    root, stream, models, records = native.document(document)
    by_sign = {writer.string(model.contents[7].value): model
               for model in models if writer.kind(model) == 'OTStationModel'}
    color_classes = [('NSColor', 0), ('NSObject', 0)]
    black = native.obj(color_classes, [('c', [3]), ('ff', [0.0, 1.0])])
    white = native.obj(color_classes, [('c', [3]), ('ff', [1.0, 1.0])])
    labels = []
    first_id = max(records) + 1
    for row in stations:
        station = by_sign[row['sign']]
        # Match the observed Station Inspector defaults in an isolated stock session.
        station.contents[8].values[0] = _STATION_INSPECTOR_TYPE
        row['station_type_raw'] = _STATION_INSPECTOR_TYPE
        if not row['name']:
            continue
        try:
            name_bytes = row['name'].encode('cp1252')
        except UnicodeEncodeError:
            row['label_omission'] = 'station_name_outside_windows_1252'
            continue
        if any(byte < 32 or byte == 127 for byte in name_bytes):
            row['label_omission'] = 'station_name_contains_control_characters'
            continue
        rtf = _STATION_LABEL_RTF + quote_text(row['name'], encoding='cp1252') + b'}\n'
        if len(rtf) > RTF_LIMIT:
            row['label_omission'] = 'station_name_exceeds_native_label_size'
            continue
        label_id = first_id + len(labels)
        require(label_id < 2147483647, 'Banverket station label graphic ID exhausted')
        x, y = station.contents[2].value, station.contents[3].value
        width = 22 + sum(_STATION_LABEL_ADVANCES[byte - 32] for byte in name_bytes) * 14 / 1000
        # The native insertion point is (x+30,y) with a 9 pt left inset before resizing.
        # The saved vertical origin can vary with the preexisting native Inspector font.
        placement = placements.get(row['sign'])
        if station_label_template is not None:
            require(placement is not None, f'Template worksheet has no eligible label for station {row["sign"]!r}')
            row['label_placement_template'] = placement
        offset = placement['bottom_offset_pt'] if placement is not None else -15
        frame = tuple(_float32(value) for value in (x + 21, y + offset, width, 30))
        label = make_label_model(label_id, 1, rtf, frame, 1, black, white, 1, owner=station, mutable_rtf=True)
        station.contents[6].value = label
        labels.append(label)
        row['label_id'] = label_id
        row['label_frame_xywh'] = list(frame)
    writer.set_elements(root.contents[2].value, models + labels)
    return writer.dump_verified(root, stream)


def import_banverket(raw, header, shapes, station_catalog, default_limits, y_offset_pt, encoding,
                      selected_source_lines, signal_id=None, signal_template=None, *, station_label_template=None):
    require((signal_template is None) == (signal_id is None), 'Bind both the signal template and model ID')
    template = inspect_signal_template(signal_template, signal_id) if signal_template is not None else None
    selected = _selected_rows(parse_banverket(raw, encoding), selected_source_lines)
    coordinates, lengths, used_indices, skipped, rotations = _layout(header, selected, y_offset_pt)
    points = _materialization_rows(selected, default_limits, used_indices)
    rows = [row for row, _ in points]
    document, report = materialize_line(rows, header, shapes, station_catalog, (), 500, station_match='banverket',
                                       drawing_coordinates=coordinates, edge_lengths_m=lengths,
                                       reversed_drawings=rotations, station_y_offset_pt=15,
                                       require_inside_view=False)
    signals = []
    for (row, source), vertex in zip(points, report['vertices'], strict=True):
        vertex['forward_end_id'] = vertex.pop('ascending_end_id')
        vertex['reverse_end_id'] = vertex.pop('descending_end_id')
        vertex['kilometre_post_km'] = row.km[0]
        for direction, label in zip(('forward', 'reverse'), source.signals, strict=True):
            if not label:
                continue
            require(template is not None, f'Banverket line {row.line}: a native signal template is required')
            signals.append({**_mapped_signal(label, template), 'source_label': label, 'source_line': row.line,
                            'direction': direction, 'end_id': vertex[f'{direction}_end_id'],
                            'position_m': vertex['position_m']})
    document, signals = attach_template_signals(document, signals, template)
    document = _apply_station_graphics(document, report['stations'], station_label_template)
    terminal = report['unapplied_terminal_values']
    terminal['first_row_descending'] = _defaults_with(tuple(pair[1] for pair in default_limits), selected[0].reverse)
    return document, {**report, 'source_format': 'BVConsulting/Banverket', 'original_import_format': 6,
                      'source_encoding': encoding, 'selected_source_lines': [row.line for row in selected],
                      'skipped_zero_length_source_lines': skipped, 'drawing_coordinates': coordinates,
                      'reversed_drawing_vertex_indexes': sorted(rotations), 'signals': signals,
                      'signal_template': template, 'default_directional_limits_kmh': default_limits}
