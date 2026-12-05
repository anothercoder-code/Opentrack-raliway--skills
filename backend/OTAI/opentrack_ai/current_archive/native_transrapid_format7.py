"""Read the reviewed 13-column Transrapid infrastructure exchange format."""

from dataclasses import asdict, dataclass
from hashlib import sha256
import re
import struct
from typing import Sequence

from .infrastructure_ivt import NUMBER, TUNNELS, native_numeric_tunnel


MAX_SOURCE_BYTES = 2 * 1024 * 1024
MAX_ROWS = 1000
MAX_LINE_BYTES = 1022
MAX_POSITION_M = 10_000_000
_DECIMAL = re.compile(r'-?[0-9]{1,8}(?:[.,][0-9]{1,9})?')
_SPEED = re.compile(r'[0-9]{1,4}(?:[.,][0-9]{1,9})?')
_ITINERARY_HEADER = '// Export of Itinerary '


@dataclass(frozen=True)
class TransrapidSourceRow:
    line: int
    position_m: float
    vertex_name_up: str
    vertex_name_down: str
    kilometre_up: float | None
    kilometre_down: float | None
    speed_up_kmh: int | float | None
    speed_down_kmh: int | float | None
    gradient_per_mille: float | None
    radius_m: float | None
    tunnel_type_text: str
    signal_up_text: str
    signal_down_text: str
    station_name_text: str
    radius_text: str = ''
    speed_up_text: str = ''
    speed_down_text: str = ''


@dataclass(frozen=True)
class TransrapidFormat7:
    rows: tuple[TransrapidSourceRow, ...]
    comment_count: int
    stock_format_header_present: bool
    itinerary_label: str | None


def _number(value: str, column: str, limit: float) -> float:
    number = float(value.replace(',', '.')) if _DECIMAL.fullmatch(value) else None
    if number is None or abs(number) > limit:
        raise ValueError(f'{column} requires a decimal within ±{limit:g}')
    return number


def _optional_number(value: str, column: str, limit: float) -> float | None:
    return _number(value, column, limit) if value else None


def _speed(value: str, column: str) -> int | float | None:
    if not value:
        return None
    if _SPEED.fullmatch(value):
        number = int(value) if value.isdigit() else float(value.replace(',', '.'))
        if 1 <= number <= 1000:
            return number
    raise ValueError(f'{column} requires a decimal or whole value in 1–1000 km/h or an empty field')


def _float32(value: float) -> float:
    return struct.unpack('<f', struct.pack('<f', value))[0]


def _native_speed(text: str) -> int | None:
    # Stock NSString.floatValue reads the numeric prefix without replacing a comma.
    # Both intSpeed accessors then truncate the single-precision value toward zero.
    return int(_float32(float(text.split(',', 1)[0]))) if text else None


def _tunnel_type(value: str) -> int | None:
    label = ' '.join(value.lower().replace(',', ' ').split())
    if label in TUNNELS:
        return TUNNELS[label]
    value = value.strip()
    if not NUMBER.fullmatch(value):
        return None
    # Stock normalizes the decimal comma, stores the scaled value as binary32,
    # then converts with the x87 control word set to truncate toward zero.
    return native_numeric_tunnel(float(value.replace(',', '.')))


def _row(text: str, line: int) -> TransrapidSourceRow:
    columns = text.split('\t')
    if len(columns) != 13:
        raise ValueError(f'Transrapid line {line}: expected exactly 13 tab-separated fields')
    try:
        position = _number(columns[0], 'position [m]', MAX_POSITION_M)
        km_up = _optional_number(columns[3], 'kilometre up', MAX_POSITION_M)
        km_down = _optional_number(columns[4], 'kilometre down', MAX_POSITION_M)
        speed_up = _speed(columns[5], 'speed up')
        speed_down = _speed(columns[6], 'speed down')
        gradient = _optional_number(columns[7], 'gradient [‰]', 1000)
        radius = _optional_number(columns[8], 'radius [m]', MAX_POSITION_M)
    except ValueError as exc:
        raise ValueError(f'Transrapid line {line}: {exc}') from exc
    return TransrapidSourceRow(line, position, columns[1], columns[2], km_up, km_down, speed_up, speed_down,
                               gradient, radius, *columns[9:], radius_text=columns[8],
                               speed_up_text=columns[5], speed_down_text=columns[6])


def parse_transrapid_format7(raw: bytes) -> TransrapidFormat7:
    """Parse strict Windows-1252 TSV without interpreting signal or station labels."""
    if not 0 < len(raw) <= MAX_SOURCE_BYTES:
        raise ValueError('Expected bounded nonempty Transrapid text')
    try:
        text = raw.decode('cp1252')
    except UnicodeDecodeError as exc:
        raise ValueError('Transrapid format 7 requires Windows-1252 text') from exc

    comments = []
    rows = []
    for line, text_line in enumerate(text.split('\n'), start=1):
        text_line = text_line.removesuffix('\r')
        if len(text_line) > MAX_LINE_BYTES or any(char != '\t' and not char.isprintable() for char in text_line):
            raise ValueError(f'Transrapid line {line}: exceeds the native text or printable character range')
        if not text_line:
            continue
        if text_line.startswith('//'):
            comments.append(text_line)
            continue
        rows.append(_row(text_line, line))
        if len(rows) > MAX_ROWS:
            raise ValueError(f'Transrapid format 7 accepts at most {MAX_ROWS} data rows')

    if len(rows) < 2:
        raise ValueError('Transrapid format 7 requires at least two data rows')
    labels = [comment.removeprefix(_ITINERARY_HEADER) for comment in comments if comment.startswith(_ITINERARY_HEADER)]
    if len(labels) > 1 or labels == ['']:
        raise ValueError('Expected at most one nonempty Transrapid itinerary header')
    format_header = any(comment.startswith('// Desc.') and comment.partition(':')[2].strip() == 'OT_topo_Transrapid'
                        for comment in comments)
    return TransrapidFormat7(tuple(rows), len(comments), format_header, labels[0] if labels else None)


def _select(
    rows: tuple[TransrapidSourceRow, ...], selected_source_lines: Sequence[int] | None,
) -> tuple[TransrapidSourceRow, ...]:
    if selected_source_lines is None:
        return rows
    if any(type(line) is not int for line in selected_source_lines):
        raise ValueError('Transrapid selections require integer source line numbers')
    selected = set(selected_source_lines)
    if len(selected) != len(selected_source_lines):
        raise ValueError('Each Transrapid source line may be selected only once')
    retained = tuple(row for row in rows if row.line in selected)
    if len(retained) != len(selected) or len(retained) < 2:
        raise ValueError('Select at least two valid Transrapid data lines')
    return retained


def _edge(start: TransrapidSourceRow, stop: TransrapidSourceRow) -> dict:
    # Stock preserves preview order and uses the absolute difference of each selected pair.
    delta = stop.position_m - start.position_m
    magnitude = _float32(abs(delta))
    length = int(magnitude + 0.5)
    if length <= 0:
        raise ValueError(f'Transrapid lines {start.line} and {stop.line}: selected span rounds to zero metres')
    # Native Create takes the down vertex on the start row and the up
    # vertex on the next selected row. The profile uses both source rows.
    return {
        'start_source_line': start.line, 'end_source_line': stop.line,
        'start_position_m': start.position_m, 'end_position_m': stop.position_m,
        'signed_position_delta_m': delta, 'length_m': length,
        'start_vertex_name': start.vertex_name_down, 'end_vertex_name': stop.vertex_name_up,
        'speed_up_kmh': start.speed_up_kmh, 'speed_down_kmh': stop.speed_down_kmh,
        'gradient_per_mille': start.gradient_per_mille, 'radius_m': start.radius_m,
        'tunnel_type_text': start.tunnel_type_text,
    }


def _create_edges(selected, source_edges):
    forward_speed = reverse_speed = None
    gradient = 0.0
    create_edges = []
    for index, (edge, start, stop) in enumerate(zip(source_edges, selected[:-1], selected[1:], strict=True)):
        # Stock reuses the nonterminal record, but creates the terminal record fresh.
        if start.speed_up_text:
            forward_speed = _native_speed(start.speed_up_text)
        if start.speed_down_text:
            reverse_speed = _native_speed(start.speed_down_text)
        if start.gradient_per_mille is not None:
            gradient = start.gradient_per_mille
        end_speed = _native_speed(stop.speed_down_text)
        if end_speed is None and index < len(source_edges) - 1:
            end_speed = reverse_speed
        # Unlike the position, kilometre and grade readers, stock radius reads the numeric prefix directly.
        radius = float(start.radius_text.split(',', 1)[0]) if ',' in start.radius_text else start.radius_m
        create_edges.append({
            **edge, 'speed_up_kmh': forward_speed, 'speed_down_kmh': end_speed,
            'gradient_per_mille': gradient, 'radius_m': 0.0 if radius is None else radius,
            'tunnel_type_raw': _tunnel_type(start.tunnel_type_text),
        })
    return create_edges


def inspect_transrapid_format7(raw: bytes, *, selected_source_lines: Sequence[int] | None = None) -> dict:
    """Report the original fields and the effective spans used by stock Create."""
    parsed = parse_transrapid_format7(raw)
    selected = _select(parsed.rows, selected_source_lines)
    source_edges = [_edge(start, stop) for start, stop in zip(selected, selected[1:])]
    return {
        'native_format': 7, 'source_sha256': sha256(raw).hexdigest(),
        'source_encoding': 'cp1252', 'comment_count': parsed.comment_count,
        'stock_format_header_present': parsed.stock_format_header_present,
        'itinerary_label': parsed.itinerary_label,
        'rows': [asdict(row) for row in parsed.rows],
        'selected_source_lines': [row.line for row in selected],
        'edges': source_edges,
        'native_create_edges': _create_edges(selected, source_edges),
    }
