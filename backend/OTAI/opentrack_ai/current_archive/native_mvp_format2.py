"""Strict MVP format 2 input and stock preview selection semantics."""

from dataclasses import dataclass, replace
from itertools import groupby
import re
import struct
from typing import Sequence


MAX_ROWS = 256
MAX_POSITION_M = 10_000_000
MAX_TEXT_LENGTH = 64
MAX_LINE_LENGTH = 1022
MAX_SOURCE_BYTES = 2 * 1024 * 1024
_DECIMAL = re.compile(r'-?[0-9]{1,8}(?:[.,][0-9]{1,9})?')
_SPEED = re.compile(r'[0-9]{1,4}(?:[.,][0-9]{1,9})?')


@dataclass(frozen=True)
class MvpSourceRow:
    line: int
    position_m: float
    position_text: str
    station_text: str
    ignored_text: str
    speed_text: str
    gradient_text: str
    source_lines: tuple[int, ...] = ()

    @property
    def is_station(self) -> bool:
        return bool(self.station_text)

    @property
    def speed_kmh(self) -> int | None:
        speed = _parsed_speed(self.speed_text)
        return int(speed) if speed is not None else None

    @property
    def gradient_per_mille(self) -> float | None:
        return _parsed_gradient(self.gradient_text)

    @property
    def aliases(self) -> tuple[int, ...]:
        return self.source_lines or (self.line,)


@dataclass(frozen=True)
class MvpPreviewRow:
    source: MvpSourceRow
    speed_text: str
    gradient_text: str

    @property
    def preview_speed_kmh(self) -> float | None:
        return _parsed_speed(self.speed_text)

    @property
    def preview_gradient_per_mille(self) -> float | None:
        return _parsed_gradient(self.gradient_text)


@dataclass(frozen=True)
class MvpFormat2Preview:
    source_rows: tuple[MvpSourceRow, ...]
    preview_rows: tuple[MvpPreviewRow, ...]
    omitted_source_lines: tuple[int, ...]
    canonical_tsv: bytes


@dataclass(frozen=True)
class MvpFormat2Selection:
    rows: tuple[MvpSourceRow, ...]
    edge_lengths_m: tuple[int, ...]
    preview_indices: tuple[int, ...]


def _float32(value: float) -> float:
    return struct.unpack('<f', struct.pack('<f', value))[0]


def _parsed_speed(text: str) -> float | None:
    # Stock preserves the speed string and NSString.floatValue stops at a comma.
    return _float32(float(text.split(',', 1)[0])) if text else None


def _parsed_gradient(text: str) -> float | None:
    return _float32(float(text.replace(',', '.'))) if text else None


def _parse_row(text: str, line: int) -> MvpSourceRow:
    columns = text.split('\t')
    if len(columns) != 5:
        raise ValueError(f'MVP line {line}: expected exactly five tab-separated fields')
    point, station, ignored, speed, gradient = columns
    position = float(point.replace(',', '.')) if _DECIMAL.fullmatch(point) else None
    if position is None or abs(position) > MAX_POSITION_M:
        raise ValueError(f'MVP line {line}: position requires a decimal within ±{MAX_POSITION_M} m')
    if len(station) > MAX_TEXT_LENGTH or (station and not station.strip()):
        raise ValueError(f'MVP line {line}: station marker must be empty or printable text up to {MAX_TEXT_LENGTH} bytes')
    if len(ignored) > MAX_TEXT_LENGTH:
        raise ValueError(f'MVP line {line}: ignored field exceeds {MAX_TEXT_LENGTH} bytes')
    if speed and (_SPEED.fullmatch(speed) is None or not 1 <= float(speed.replace(',', '.')) <= 1000):
        raise ValueError(f'MVP line {line}: speed requires a decimal in 1–1000 km/h or an empty field')
    if gradient and (_DECIMAL.fullmatch(gradient) is None or abs(float(gradient.replace(',', '.'))) > 1000):
        raise ValueError(f'MVP line {line}: gradient requires a decimal within ±1000‰ or an empty field')
    return MvpSourceRow(line, position, point, station, ignored, speed, gradient)


def _merge_positions(rows):
    deltas = [stop.position_m - start.position_m for start, stop in zip(rows, rows[1:])
              if start.position_m != stop.position_m]
    if not deltas or not (all(delta > 0 for delta in deltas) or all(delta < 0 for delta in deltas)):
        raise ValueError('MVP positions must be strictly monotonic between distinct locations')
    for position, group in groupby(rows, key=lambda row: row.position_m):
        records = list(group)
        if len(records) == 1:
            yield records[0]
            continue
        lines = ', '.join(str(row.line) for row in records)
        if len(records) != 2 or position == rows[0].position_m:
            raise ValueError(f'MVP lines {lines}: positions must be strictly monotonic except for two equal noninitial rows')
        first, second = records
        if any(left and right for left, right in ((first.speed_text, second.speed_text),
                                                   (first.gradient_text, second.gradient_text),
                                                   (first.station_text, second.station_text))):
            raise ValueError(f'MVP lines {lines}: duplicate effective position {position:g} m has overlapping fields')
        if not any((first.speed_text, first.gradient_text, first.station_text)) or not any((
            second.speed_text, second.gradient_text, second.station_text,
        )):
            raise ValueError(f'MVP lines {lines}: each equal-position row must contribute an attribute')
        # Stock fills the earlier row and removes the cleared duplicate, including at the terminal.
        yield replace(first, speed_text=first.speed_text or second.speed_text,
                      gradient_text=first.gradient_text or second.gradient_text,
                      station_text=first.station_text or second.station_text, source_lines=(first.line, second.line))


def parse_mvp_format2(raw: bytes) -> MvpFormat2Preview:
    """Project native MVP merging and omission while retaining source line identities."""
    if not 0 < len(raw) <= MAX_SOURCE_BYTES:
        raise ValueError('Expected bounded nonempty MVP text')
    try:
        text = raw.decode('ascii')
    except UnicodeDecodeError as exc:
        raise ValueError('MVP format 2 requires ASCII tab-separated text') from exc

    sources = []
    canonical_rows = []
    for line, text_line in enumerate(text.split('\n'), start=1):
        text_line = text_line.removesuffix('\r')
        if len(text_line) > MAX_LINE_LENGTH or any(char != '\t' and not ' ' <= char <= '~' for char in text_line):
            raise ValueError(f'MVP line {line}: exceeds the native text or printable ASCII range')
        if not text_line or text_line.startswith('//'):
            continue
        sources.append(_parse_row(text_line, line))
        canonical_rows.append(text_line)
        if len(sources) > MAX_ROWS:
            raise ValueError(f'MVP import accepts at most {MAX_ROWS} data rows')

    if len(sources) < 2:
        raise ValueError('MVP import requires at least two data rows')
    merged = list(_merge_positions(sources))
    preview = []
    omitted = []
    # Stock compares raw NSString floatValue in the preview, stopping at a
    # decimal comma. Create instead converts a comma before reading the grade.
    previous_speed = _parsed_speed(sources[0].speed_text) or 0.0
    previous_gradient = _float32(float(sources[0].gradient_text.split(',', 1)[0] or '0'))
    for index, row in enumerate(merged):
        speed_text, gradient_text = row.speed_text, row.gradient_text
        comparison_speed = _parsed_speed(speed_text)
        comparison_gradient = _float32(float(gradient_text.split(',', 1)[0])) if gradient_text else None
        if index:
            if comparison_speed == previous_speed:
                speed_text = ''
            if comparison_gradient == previous_gradient:
                gradient_text = ''
        if speed_text:
            previous_speed = comparison_speed
        if gradient_text:
            previous_gradient = comparison_gradient
        if not (speed_text or gradient_text or row.is_station) and index < len(merged) - 1:
            omitted.extend(row.aliases)
        else:
            preview.append(MvpPreviewRow(row, speed_text, gradient_text))
    if len(preview) < 2:
        raise ValueError('The MVP import needs at least two rows retained by the native preview')
    canonical = ('\r\n'.join(canonical_rows) + '\r\n').encode('ascii')
    return MvpFormat2Preview(tuple(sources), tuple(preview), tuple(omitted), canonical)


def select_mvp_format2_rows(
    preview: MvpFormat2Preview, selected_source_lines: Sequence[int] | None = None,
) -> MvpFormat2Selection:
    """Select retained source rows in preview order, using the full preview's field values."""
    if selected_source_lines is None:
        selected = {index: row.source.line for index, row in enumerate(preview.preview_rows)}
    else:
        if any(type(line) is not int for line in selected_source_lines):
            raise ValueError('MVP selections require integer source line numbers')
        by_line = {line: index for index, row in enumerate(preview.preview_rows) for line in row.source.aliases}
        selected = {}
        for line in selected_source_lines:
            if line not in by_line:
                raise ValueError('Select at least two source lines retained by the MVP preview')
            index = by_line[line]
            if index in selected:
                if selected[index] == line:
                    raise ValueError('Each MVP source line may be selected only once')
                raise ValueError(f'MVP source lines {selected[index]} and {line} select the same preview row')
            selected[index] = line
        if len(selected) < 2:
            raise ValueError('Select at least two source lines retained by the MVP preview')

    rows = []
    speed_text = gradient_text = ''
    for index, row in enumerate(preview.preview_rows):
        speed_text = row.speed_text or speed_text
        gradient_text = row.gradient_text or gradient_text
        if index in selected:
            rows.append(replace(row.source, line=selected[index], speed_text=speed_text, gradient_text=gradient_text))

    # Original Create computes the absolute difference in double precision,
    # passes it as float32 and adds 0.5 before truncating to whole metres.
    lengths = tuple(int(_float32(abs(stop.position_m - start.position_m)) + 0.5)
                    for start, stop in zip(rows, rows[1:]))
    if 0 in lengths:
        raise ValueError('An MVP selected span rounds to zero metres')
    return MvpFormat2Selection(tuple(rows), lengths, tuple(sorted(selected)))
