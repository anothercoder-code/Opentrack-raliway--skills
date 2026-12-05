"""Offline inspection for the reviewed Windows-1252 SIMON importer.

OpenTrack 1.7 discovers Gren names in a separate pass (0x54a1cc), parses the
selected branch, then sorts the table by effective position. Creation consumes
forward values from an edge's low end and reverse values from its high end
(0x549bf8 and 0x4a7d84). This module projects those source values without opening
a worksheet or supplying its station catalog and speed defaults.
"""

from dataclasses import dataclass, replace
from hashlib import sha256
from itertools import groupby
import re
import struct

from .infrastructure_ivt import MAX_SOURCE_BYTES


_INTEGER = re.compile(r'-?[0-9]{1,9}')
_PROFILE_DECIMAL = re.compile(r'-?[0-9]{1,9}(?:[.,][0-9]{1,9})?')
_COLUMNS = re.compile(r' +|\t')
_EXACT_BINARY32_INTEGER = 2 ** 24
_PAIR_SPEED_CLASSES = ('A,B', 'S,N')
_SCALAR_SPEED_SLOTS = {
    '0': (True, True),
    'A': (True, False), 'S': (True, False),
    'B': (False, True), 'N': (False, True),
}


@dataclass(frozen=True)
class _Row:
    source_line: int
    position: str
    position_m: int
    gradient: str = ''
    radius: str = ''
    forward: tuple[str, str] = ('', '')
    reverse: tuple[str, str] = ('', '')
    station_sign: str = ''
    source_lines: tuple[int, ...] = ()

    def preview(self, *, include_radius=False):
        row = {
            'source_line': self.source_line,
            'position': self.position,
            'position_m': self.position_m,
            'gradient': self.gradient,
            'speed1': self.forward[0],
            'speed2': self.forward[1],
            'reverse_speed1': self.reverse[0],
            'reverse_speed2': self.reverse[1],
            'station_sign': self.station_sign,
            'is_station': bool(self.station_sign),
        }
        if self.source_lines:
            row['source_lines'] = list(self.source_lines)
        if include_radius:
            row['radius'] = self.radius
        return row


def _read_grens(raw):
    if not isinstance(raw, bytes) or not 0 < len(raw) <= MAX_SOURCE_BYTES:
        raise ValueError('Expected bounded nonempty SIMON source bytes')
    branches = {}
    active = None
    for line, raw_line in enumerate(raw.replace(b'\r\n', b'\n').split(b'\n'), 1):
        if len(raw_line) > 1022:
            raise ValueError(f'SIMON line {line}: exceeds the native line size')
        if any(byte != 9 and (byte < 32 or byte == 127) for byte in raw_line):
            raise ValueError(f'SIMON line {line}: expected printable Windows-1252 or tab')
        try:
            text = raw_line.decode('cp1252').lstrip(' \t').rstrip(' ')
        except UnicodeDecodeError as exc:
            raise ValueError(f'SIMON line {line}: expected printable Windows-1252 or tab') from exc
        if not text or text.startswith('!'):
            continue
        head = _COLUMNS.split(text, maxsplit=1)[0]
        if head == 'gren':
            # The discovery pass splits on single spaces. An empty second
            # field or a tab after 'gren' changes the native menu name.
            if not text.startswith('gren ') or len(text.split(' ')) != 2 or '\t' in text:
                raise ValueError(f'SIMON line {line}: expected gren followed by one space and one name')
            name = text[5:]
            if active is not None:
                raise ValueError(f'SIMON line {line}: Gren {active!r} is missing slut')
            if name in branches:
                raise ValueError(f'SIMON line {line}: duplicate Gren {name!r}')
            active = name
            branches[name] = []
        elif head == 'slut':
            if active is None or text != 'slut':
                raise ValueError(f'SIMON line {line}: expected standalone slut in a Gren')
            active = None
        elif active is not None:
            branches[active].append((line, text))
        else:
            raise ValueError(f'SIMON line {line}: record outside a Gren block')
    if active is not None:
        raise ValueError(f'SIMON Gren {active!r} is missing slut')
    if not branches:
        raise ValueError('SIMON source has no Gren blocks')
    return branches


def _meters(text):
    if _INTEGER.fullmatch(text):
        value = int(text)
        if abs(value) <= _EXACT_BINARY32_INTEGER:
            return value
    raise ValueError('position or offset requires a meter integer in the exact binary32 range')


def _valid_speed(text):
    return _INTEGER.fullmatch(text) is not None and 0 < int(text) <= 1000


def _speeds(speed_class, text):
    if speed_class in _PAIR_SPEED_CLASSES:
        fields = text.split(',')
        if len(fields) != 2 or not any(fields) or any(speed and not _valid_speed(speed) for speed in fields):
            raise ValueError(f'{speed_class} requires two comma-separated slots with at least one positive integer speed through 1000 km/h')
        return fields[0], fields[1]
    if not _valid_speed(text):
        raise ValueError(f'{speed_class} requires one positive integer speed through 1000 km/h')
    first, second = _SCALAR_SPEED_SLOTS[speed_class]
    return (text if first else '', text if second else '')


def _merge_positions(rows):
    rows.sort(key=lambda row: row.position_m)
    merged = []
    for position, group in groupby(rows, key=lambda row: row.position_m):
        records = list(group)
        if len(records) == 1:
            merged.append(records[0])
            continue

        lines = [row.source_line for row in records]
        locations = ' and '.join(map(str, lines)) if len(lines) == 2 else ', '.join(map(str, lines))
        message = f'SIMON lines {locations}: duplicate effective position {position} m'
        if len(records) != 2:
            raise ValueError(f'{message} must have exactly two records')
        if not rows[0].position_m < position < rows[-1].position_m:
            raise ValueError(f'{message} must be strictly internal')

        first, second = records
        if first.position != second.position:
            raise ValueError(f'{message} requires identical position text after offsets')
        overlaps = [name for name, left, right in (
            ('gradient', first.gradient, second.gradient),
            ('radius', first.radius, second.radius),
            ('forward speed slot 1', first.forward[0], second.forward[0]),
            ('forward speed slot 2', first.forward[1], second.forward[1]),
            ('reverse speed slot 1', first.reverse[0], second.reverse[0]),
            ('reverse speed slot 2', first.reverse[1], second.reverse[1]),
            ('station sign', first.station_sign, second.station_sign),
        ) if left and right]
        if overlaps:
            raise ValueError(f"{message} has overlapping fields: {', '.join(overlaps)}")

        # Native compares equal positions without a tiebreaker. Complementary
        # fields and identical position text give the same row either way.
        merged.append(replace(
            first, gradient=first.gradient or second.gradient,
            radius=first.radius or second.radius,
            forward=tuple(left or right for left, right in zip(first.forward, second.forward, strict=True)),
            reverse=tuple(left or right for left, right in zip(first.reverse, second.reverse, strict=True)),
            station_sign=first.station_sign or second.station_sign, source_lines=tuple(lines),
        ))
    return merged


def _parse_gren(records):
    rows = []
    section = None
    first_gradient = first_radius = False
    stations_suppressed = False
    for line, text in records:
        fields = _COLUMNS.split(text)
        kind = fields[0]
        try:
            if '' in fields:
                raise ValueError('empty field between separators')
            if fields == ['bpl']:
                section = 'bpl'
                first_gradient = first_radius = True
            elif fields in (['spl', 'h'], ['spl', 'v']):
                section = fields[1]
            elif fields == ['vxl']:
                # Stock closes the profile and speed sections, keeping the station suppression flag.
                section = 'vxl'
            elif fields == ['p_tspr']:
                # The stock flag lasts until slut and leaves the active section intact.
                stations_suppressed = True
            elif kind == 'stn' and len(fields) in (8, 9):
                section = None
                position = fields[8] if len(fields) == 9 else fields[4]
                position_m = _meters(position)
                if not stations_suppressed:
                    rows.append(_Row(line, position, position_m, station_sign=fields[1]))
            elif section in ('bpl', 'vxl') and len(fields) == 4 and fields[1] == 'lut':
                position, _, old, new = fields
                if not _PROFILE_DECIMAL.fullmatch(old) or not _PROFILE_DECIMAL.fullmatch(new):
                    raise ValueError('lut requires numeric old and new gradients')
                position_m = _meters(position)
                if section == 'vxl':
                    continue
                if first_gradient:
                    # The stock first lut after bpl fills already-collected
                    # rows before sorting, using the old gradient.
                    rows = [replace(row, gradient=old) for row in rows]
                    first_gradient = False
                rows.append(_Row(line, position, position_m, gradient=new))
            elif section == 'bpl' and len(fields) == 4 and fields[1] == 'kur':
                position, _, old, new = fields
                if not _PROFILE_DECIMAL.fullmatch(old) or not _PROFILE_DECIMAL.fullmatch(new):
                    raise ValueError('kur requires signed old and new radius in metres')
                if first_radius:
                    # The stock first kur updates all rows collected in file
                    # order, including ones whose positions sort after it.
                    rows = [replace(row, radius=old) for row in rows]
                    first_radius = False
                rows.append(_Row(line, position, _meters(position), radius=new))
            elif (section in ('h', 'v') and len(fields) in (4, 5)
                  and fields[1] in ('lh_h', 'lh_s')
                  and (fields[2] in _PAIR_SPEED_CLASSES or fields[2] in _SCALAR_SPEED_SLOTS)):
                position = fields[0]
                if len(fields) == 5:
                    offset = _meters(fields[4])
                    adjustment = offset if section == 'h' else -offset
                    position = str(_meters(position) + adjustment)
                limits = _speeds(fields[2], fields[3])
                direction = {'forward': limits} if section == 'h' else {'reverse': limits}
                rows.append(_Row(line, position, _meters(position), **direction))
            else:
                raise ValueError(f'unsupported active record: {text}')
        except ValueError as exc:
            raise ValueError(f'SIMON line {line}: {exc}') from exc
    if len(rows) < 2:
        raise ValueError('Selected SIMON Gren needs at least two infrastructure rows')
    return _merge_positions(rows)


def _float32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def _carry_speed_slots(previous, values):
    return tuple(int(speed) if speed else saved for saved, speed in zip(previous, values, strict=True))


def _segment_overrides(rows, selected=None):
    selected = list(range(len(rows))) if selected is None else selected
    reverse_by_position = {}
    reverse = (None, None)
    for row in reversed(rows):
        reverse = _carry_speed_slots(reverse, row.reverse)
        reverse_by_position[row.position_m] = reverse

    # Create copies each selected start from a reusable exchange element.
    # Empty slots retain its previous values. The last row is copied fresh.
    selected_reverses = []
    reverse = (None, None)
    for index in selected[:-1]:
        reverse = _carry_speed_slots(reverse, reverse_by_position[rows[index].position_m])
        selected_reverses.append(reverse)
    selected_reverses.append(reverse_by_position[rows[selected[-1]].position_m])

    include_radius = any(row.radius for row in rows)
    forward = (None, None)
    gradient = radius = None
    forward_profiles = []
    for row in rows:
        forward = _carry_speed_slots(forward, row.forward)
        if row.gradient:
            gradient = _float32(float(row.gradient.replace(',', '.')))
        if row.radius:
            # Unlike the grade reader, the original radius getter reads the numeric prefix directly.
            radius = _float32(float(row.radius.split(',', 1)[0]))
        forward_profiles.append((forward, gradient, radius))

    segments = []
    for start_index, stop_index, reverse in zip(selected[:-1], selected[1:], selected_reverses[1:], strict=True):
        start, stop = rows[start_index], rows[stop_index]
        forward, gradient, radius = forward_profiles[start_index]
        segment = {
            'from_source_line': start.source_line,
            'to_source_line': stop.source_line,
            'length_m': int(_float32(stop.position_m - start.position_m)),
            'gradient_per_mille': gradient,
            'forward_speed_kmh': list(forward) if any(speed is not None for speed in forward) else None,
            'reverse_speed_kmh': list(reverse) if any(speed is not None for speed in reverse) else None,
        }
        if include_radius:
            segment['radius_m'] = radius
        segments.append(segment)
    return segments


def preview_simon_format3(raw: bytes, gren: str | None = None) -> dict:
    """Return file identity, Gren order, native preview fields and source overrides.

    With one Gren its name can be omitted. For multiple Grens the caller names
    one explicitly. Unselected records inside other fenced Gren blocks remain
    opaque. Missing segment overrides are None and depend on the target worksheet.
    """
    branches = _read_grens(raw)
    if gren is None and len(branches) == 1:
        gren = next(iter(branches))
    if not isinstance(gren, str) or gren not in branches:
        names = ', '.join(repr(name) for name in branches)
        raise ValueError(f'Select an exact SIMON Gren name from: {names}')
    rows = _parse_gren(branches[gren])
    include_radius = any(row.radius for row in rows)
    return {
        'source_sha256': sha256(raw).hexdigest(),
        'gren_names': list(branches),
        'selected_gren': gren,
        'rows': [row.preview(include_radius=include_radius) for row in rows],
        'segment_overrides': _segment_overrides(rows),
    }
