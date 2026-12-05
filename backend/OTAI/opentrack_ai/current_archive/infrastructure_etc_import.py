"""Materialize a reviewed ETC Format 4 line in a new editable worksheet."""

from dataclasses import dataclass, replace
from decimal import Decimal, localcontext

from . import writer
from .infrastructure_etc import DECIMAL, FIELDS, scan_etc_table
from .infrastructure_ivt import (
    MAX_SIGNALS, Row, decimal_value, fields, native_exchange_drawing, prepare_spec, require, signal_graph, speed,
    station_graph,
)
from .signal_type_workflow.core import ROLES, TYPES
from .station_exchange import read_catalog
from .zero_generation import native_signal_routes as native, topology


TUNNEL_CODES = {'0': 1, '1': 2, '2': 3}
DETECTORS = {'': (0, 0), 'is': (1, 0), 'az': (0, 1), 'SG': (0, 0)}
SIGNALS = {'Hv': 'main_distant', 'Hs': 'main', 'Vs': 'distant', 'Ht': 'stop_head', 'Rs': 'shunting'}
BA_SIGNAL_TYPE = 44
ETC_SIGNAL_FLAGS = 0x80 | 0x200
ETC_UNSET_WARNING_SPEED = -1
SPEED_COLUMNS = (('speed_1_up_kmh', 'speed_2_up_kmh'), ('speed_1_down_kmh', 'speed_2_down_kmh'))
NATIVE_MAX_ROWS = 1000
NATIVE_MAX_ROW_BYTES = 1022
NATIVE_MAX_DECIMAL_BYTES = 24


@dataclass(frozen=True)
class EtcPoint:
    source_line: int
    position_m: Decimal
    kilometre: Decimal
    source_fields: dict
    forward: tuple
    reverse: tuple
    grade: float
    radius: float
    tunnel: int
    detectors: tuple
    signals: tuple


def _ordered_rows(blob):
    candidates, ignored, issues = scan_etc_table(blob)
    require(not issues and not ignored['non_record_first_cell'],
            'ETC write requires a table with unambiguous rows and only blank or // comment lines outside records')
    ordered = sorted(candidates, key=lambda entry: float(entry[0]))
    require(len({float(distance) for distance, _ in ordered}) == len(ordered),
            'ETC write requires unique cumulative distances in original numeric precision')
    return ordered


def _selected_rows(ordered, selected_lines):
    wanted = set(selected_lines)
    selected = [(distance, row) for distance, row in ordered if row['source_line'] in wanted]
    require(2 <= len(selected_lines) <= 1000 and [row['source_line'] for _, row in selected] == list(selected_lines),
            'Review two to 1,000 distinct existing source lines and submit them in cumulative distance order')
    return selected, [row['source_line'] for _, row in ordered if row['source_line'] not in wanted]


def _profile_number(token, label, *, normalize_comma=True):
    require(token == token.strip() and token[0] in '-0123456789', f'{label} requires a native leading digit or minus')
    reviewed = decimal_value(token, label)
    if not normalize_comma and ',' in token:
        # Stock radius uses NSString.floatValue without converting the decimal comma.
        return float(token.split(',', 1)[0])
    return float(reviewed)


def _points(selected):
    points = []
    forward = reverse = (None, None)
    grade, radius, tunnel = 0.0, 0.0, 1
    for index, (distance, source) in enumerate(selected):
        number = source['source_line']
        values = source['fields']
        attribute = values['vertex_attribute']
        label = values['signal_name']
        try:
            require(attribute in ('', 'SG') or attribute.lower() in ('is', 'az'),
                    f'unsupported vertex attribute {attribute!r}')
            is_ba = label.lower() == 'ba'
            require(not label or label in SIGNALS or is_ba, f'unsupported format-4 signal tag {label!r}')
            detectors = DETECTORS[attribute if attribute in ('', 'SG') else attribute.lower()]
            # Format 4 creates the standard signal before applying stored type 44.
            profile = ('main' if is_ba else SIGNALS[label], 'exit') if label else None
            signals = (None, profile) if attribute == 'SG' else (profile, None)
            speed_tokens = tuple(tuple(values[column] for column in columns) for columns in SPEED_COLUMNS)
            require(all(not token or token[0].isdigit() and token == token.strip()
                        for direction in speed_tokens for token in direction),
                    'native ETC speeds require a leading digit and no surrounding whitespace')
            up, down = (tuple(speed(token) for token in direction) for direction in speed_tokens)
            require(all(value is None or value > 0 for value in (*up, *down)), 'native ETC speeds must be positive')
            # Native Create copies the terminal row into a fresh exchange object.
            if index < len(selected) - 1:
                up = tuple(previous if value is None else value for previous, value in zip(forward, up, strict=True))
                down = tuple(previous if value is None else value for previous, value in zip(reverse, down, strict=True))
            forward, reverse = up, down
            if values['gradient']:
                grade = _profile_number(values['gradient'], 'gradient in per mille')
            if values['radius']:
                radius = _profile_number(values['radius'], 'radius in metres', normalize_comma=False)
            require(values['tunnel_type'] in ('', *TUNNEL_CODES), 'unreviewed tunnel code')
            tunnel = TUNNEL_CODES.get(values['tunnel_type'], tunnel)
            with localcontext() as context:
                context.prec = 64
                position = distance * 1000
            points.append(EtcPoint(number, position, Decimal(source['kilometre_in_reviewed_decimal_subset']),
                                   values, forward, reverse, grade, radius, tunnel, detectors, signals))
        except ValueError as exc:
            raise ValueError(f'ETC line {number}: {exc}') from exc
    require(sum(profile is not None for point in points for profile in point.signals) <= MAX_SIGNALS,
            f'ETC worksheet supports up to {MAX_SIGNALS} directional signals')
    return points


def _edge_length(start, stop):
    # The stock Create action subtracts returned double distances in x87,
    # passes float32 metres to its converter, then truncates after adding 0.5.
    low = float(start.source_fields['distance_km'].replace(',', '.'))
    high = float(stop.source_fields['distance_km'].replace(',', '.'))
    distance_km = high - low
    length = int(float(topology.flt(abs(distance_km) * 1000, 'ETC segment length')) + 0.5)
    require(0 < length <= 2147483647,
            f'ETC lines {start.source_line}/{stop.source_line} require a nonzero signed-int32 segment')
    return length


def _native_decimal(token, limit, label):
    require(len(token) <= NATIVE_MAX_DECIMAL_BYTES and DECIMAL.fullmatch(token) is not None,
            f'{label} requires a native decimal of at most {NATIVE_MAX_DECIMAL_BYTES} bytes')
    whole, _, fraction = token.removeprefix('-').replace(',', '.').partition('.')
    # Match the bridge's numeric review for distant near-equal positions as
    # well as the stock sort checked separately by _ordered_rows.
    value = 0.0
    for digit in whole:
        value = value * 10 + int(digit)
    place = 0.1
    for digit in fraction:
        value += int(digit) * place
        place *= 0.1
    require(value <= limit, f'{label} exceeds the native magnitude limit {limit}')
    return -value if token.startswith('-') else value


def _native_record(row):
    fields = row['fields']
    try:
        _native_decimal(fields['kilometre'], 10_000_000, 'kilometre')
        distance = _native_decimal(fields['distance_km'], 10_000_000, 'cumulative distance')
        for field, limit in (('gradient', 1000), ('radius', 10_000_000)):
            if fields[field]:
                _native_decimal(fields[field], limit, field)
        require(fields['tunnel_type'] in ('', *TUNNEL_CODES), 'native tunnel code must be empty or 0–2')
        for columns in SPEED_COLUMNS:
            for field in columns:
                token = fields[field]
                if token:
                    value = _native_decimal(token, 1000, field)
                    require(token[0].isdigit() and value >= 1 and value.is_integer(),
                            f'{field} requires an integer in 1–1000 km/h')
        # Scanner fields retain the literal tokens, excluding the leading
        # spaces the stock reader removes. Pad omitted optional trailing cells.
        require(all(fields[field].isascii() for field in FIELDS[:11]), 'numeric fields and format tags require ASCII')
        record = '\t'.join(fields[field] for field in FIELDS).encode('cp1252')
        require(len(record) <= NATIVE_MAX_ROW_BYTES, 'canonical record exceeds the 1022-byte native row limit')
    except ValueError as exc:
        raise ValueError(f'ETC line {row["source_line"]}: {exc}') from exc
    return record, distance


def make_etc_native_import_plan(blob, selected_source_lines):
    """Prepare stock preview bindings without changing the source column tokens."""
    ordered = _ordered_rows(blob)
    require(len(ordered) <= NATIVE_MAX_ROWS, 'ETC native preview accepts at most 1,000 data records')
    selected, excluded = _selected_rows(ordered, selected_source_lines)
    points = _points(selected)
    for start, stop in zip(points, points[1:]):
        _edge_length(start, stop)

    preview_source_lines = [row['source_line'] for _, row in ordered]
    records, native_distances = zip(*(_native_record(row) for _, row in ordered), strict=True)
    require(all(start < stop for start, stop in zip(native_distances, native_distances[1:])),
            'ETC bridge review requires the same strictly increasing preview distance order')
    selected_lines = set(selected_source_lines)
    selected_rows = [index for index, line in enumerate(preview_source_lines) if line in selected_lines]
    for first, last in zip(selected_rows, selected_rows[1:]):
        span = float(topology.flt((native_distances[last] - native_distances[first]) * 1000, 'ETC native span'))
        require(0.5 <= span and span + 0.5 < 2147483648,
                f'ETC lines {preview_source_lines[first]}/{preview_source_lines[last]} require a nonzero signed-int32 segment')
    # Keep physical row order in the staged table. Stock sorts its own preview
    # by cumulative distance, so selection is qualified by that sorted index.
    canonical_tsv = b''.join(record + b'\r\n' for _, record in sorted(zip(preview_source_lines, records, strict=True)))
    preview_fields = (row['fields'] for _, row in ordered)
    expected_preview = [
        {'position': fields['kilometre'], 'distance': fields['distance_km'],
         'forward': fields['vertex_name'], 'reverse': ''}
        for fields in preview_fields
    ]
    return {'canonical_tsv': canonical_tsv, 'expected_preview': expected_preview,
            'preview_source_lines': preview_source_lines, 'selected_source_lines': list(selected_source_lines),
            'selected_rows': selected_rows, 'excluded_source_lines': excluded}


def _resolve_speeds(values, defaults, line, direction):
    speeds = tuple(default if value is None else value for value, default in zip(values, defaults, strict=True))
    for category, value in enumerate(speeds, start=1):
        require(value is not None,
                f'ETC line {line}: missing {direction} speed for class {category}; '
                'provide the source speed or its default_directional_limits_kmh value')
    return speeds


def _prepare_geometry(points, header, default_limits):
    if default_limits is None:
        default_limits = ((None, None), (None, None))
    require(len(default_limits) == 2 and all(len(pair) == 2 for pair in default_limits),
            'ETC defaults require two positional speed classes with one value per direction')
    up_defaults, down_defaults = zip(*default_limits, strict=True)
    rows = []
    for index, point in enumerate(points):
        forward = point.forward
        reverse = point.reverse
        if index < len(points) - 1:
            forward = _resolve_speeds(forward, up_defaults, point.source_line, 'up')
        if index:
            reverse = _resolve_speeds(reverse, down_defaults, point.source_line, 'down')
        rows.append(Row(point.source_line, point.position_m, (point.source_fields['vertex_name'], ''),
                        (point.kilometre, None), forward, reverse, point.grade,
                        point.radius, point.tunnel, point.signals, point.source_fields['station_name']))
    lengths = [_edge_length(start, stop) for start, stop in zip(points, points[1:])]
    positions, reversed_ends = native_exchange_drawing(
        header, [row.line for row in rows], [(None, None)] * len(rows), lengths, 0.0, 'ETC',
    )
    spec, profile = prepare_spec(rows, header, drawing_coordinates=positions, edge_lengths_m=lengths)
    for edge, point in zip(spec['edges'], points[:-1], strict=True):
        edge['track_name'] = point.source_fields['track_name']
        edge['line_name'] = point.source_fields['line_name']
    return rows, spec, profile, positions, reversed_ends


def import_etc_format4(blob, header, shapes, station_catalog, selected_source_lines, sight,
                       default_directional_limits_kmh=None):
    selected, excluded = _selected_rows(_ordered_rows(blob), selected_source_lines)
    points = _points(selected)
    rows, spec, profile, positions, reversed_ends = _prepare_geometry(points, header, default_directional_limits_kmh)
    document, geometry = topology.generate_network(header, shapes, spec)
    root, version = writer.load_next_compatible(document)
    _, models = fields(root, rows, geometry, spec, profile, write=True, reversed_drawings=reversed_ends)
    for index, point in enumerate(points):
        for end_id in geometry['vertex_end_ids'][str(index)]:
            models[end_id].contents[23].values[:] = point.detectors
    document = writer.dump_verified(root, version)
    document, signals = signal_graph(document, rows, geometry, sight)
    unbound_signs = set()
    if station_catalog is not None and any(row.station for row in rows):
        _, _, _, catalog = read_catalog(station_catalog)
        unbound_signs = {row.station for row in rows if row.station and row.station not in catalog}
    bindable_rows = [replace(row, station='') if row.station in unbound_signs else row for row in rows]
    document, stations = station_graph(document, bindable_rows, geometry, station_catalog, (), station_match='sign',
                                       station_y_offset_pt=15)

    root, version, _, by_id = native.document(document)
    unbound_station_markers = []
    for index, row in enumerate(rows):
        if row.station in unbound_signs:
            end_ids = geometry['vertex_end_ids'][str(index)]
            # Stock assigns the station End type before looking up the exact station sign.
            for end_id in end_ids:
                by_id[end_id].contents[20].value = 2
            unbound_station_markers.append({'source_line': row.line, 'sign': row.station, 'end_ids': list(end_ids)})
    points_by_end = {end_id: point for index, point in enumerate(points)
                     for end_id in geometry['vertex_end_ids'][str(index)]}
    for signal in signals:
        point = points_by_end[signal['end_id']]
        signal['source_line'] = point.source_line
        signal['source_tag'] = point.source_fields['signal_name']
        signal['name'] = 'ETC_' + signal['name'].removeprefix('IVT_')
        signal['location_raw'] = 1
        model = by_id[signal['signal_id']]
        model.contents[13].value = native.string(signal['name'])
        model.contents[8].values[2] = signal['location_raw']
        model.contents[9].values[2] = ETC_SIGNAL_FLAGS
        model.contents[11].value = ETC_UNSET_WARNING_SPEED
        if signal['source_tag'].lower() == 'ba':
            signal['type'] = 'ba'
            model.contents[8].values[0] = BA_SIGNAL_TYPE
    document = writer.dump_verified(root, version)
    root, _ = writer.load_next_compatible(document)
    _, by_id = fields(root, rows, geometry, spec, profile, write=False, reversed_drawings=reversed_ends)
    signals_by_end = {row['end_id']: row for row in signals}
    vertices, edges = [], []
    for index, point in enumerate(points):
        primary, opposite = geometry['vertex_end_ids'][str(index)]
        position = positions[index]
        for ident, expected_signal in zip((primary, opposite), point.signals, strict=True):
            end = by_id[ident]
            require(tuple(end.contents[slot].value for slot in (2, 3)) == position,
                    'ETC directional vertex position differs after readback')
            require(tuple(end.contents[23].values) == point.detectors, 'ETC detector flags differ after readback')
            signal = signals_by_end.get(ident)
            model = end.contents[11].value
            if expected_signal is None:
                require(model is None, 'Unexpected ETC directional signal after readback')
            else:
                kind, role = expected_signal
                is_ba = point.source_fields['signal_name'].lower() == 'ba'
                type_raw = BA_SIGNAL_TYPE if is_ba else TYPES[kind]
                require(signal is not None and model is by_id[signal['signal_id']]
                        and model.contents[7].value is end
                        and model.contents[8].values == [type_raw, ROLES[role], signal['location_raw']]
                        and model.contents[9].values == [2, sight, ETC_SIGNAL_FLAGS, 0]
                        and model.contents[11].value == ETC_UNSET_WARNING_SPEED
                        and writer.string(model.contents[13].value) == signal['name'],
                        'ETC directional signal type, position, display or identity differs after readback')
            station = end.contents[12].value
            sign = point.source_fields['station_name']
            if sign and sign not in unbound_signs:
                require(writer.kind(station) == 'OTStationModel' and end.contents[20].value == 2
                        and writer.string(station.contents[7].value) == sign, 'ETC station binding differs after readback')
            else:
                require(station is None and end.contents[20].value == (2 if sign else 1),
                        'ETC unbound station End type or station reference differs after readback')
        vertices.append({'source_line': point.source_line, 'distance_m': str(point.position_m),
                         'primary_end_id': primary, 'opposite_end_id': opposite,
                         'drawing_xy': position, 'drawing_reversed': index in reversed_ends,
                         'primary_kilometre': str(point.kilometre), 'vertex_name': point.source_fields['vertex_name'],
                         'vertex_attribute': point.source_fields['vertex_attribute']})
        if index < len(spec['edges']):
            band = spec['edges'][index]
            edge_id = geometry['edge_ids'][str(index)]
            edge = by_id[edge_id]
            require(edge.contents[7].value is by_id[opposite]
                    and edge.contents[8].value is by_id[geometry['vertex_end_ids'][str(index + 1)][0]]
                    and writer.string(edge.contents[19].value) == band['track_name']
                    and writer.string(edge.contents[20].value) == band['line_name'],
                    'ETC physical segment endpoints or line/track labels differ after readback')
            edges.append({'edge_id': edge_id, 'start_source_line': point.source_line,
                          'end_source_line': points[index + 1].source_line, 'length_m': band['length_m'],
                          'gradient_per_mille': band['gradient_per_mille'], 'radius_m': band['radius_m'],
                          'line_name': band['line_name'], 'track_name': band['track_name'],
                          'tunnel_type_raw': point.tunnel, 'directional_limits_kmh': profile[index][0]})
    return document, {
        'source_format': 'ETC Format 4', 'original_import_format': 4,
        'selected_source_lines': list(selected_source_lines), 'excluded_source_lines': excluded,
        'vertices': vertices, 'edges': edges, 'signals': signals, 'stations': stations,
        'unbound_station_markers': unbound_station_markers,
        'total_length_m': sum(edge['length_m'] for edge in edges),
        'stored_speed_category_count': 2, 'worksheet_typedstream_readback_verified': True,
        'vendor_sample_provenance_verified': False, 'original_import_executed': False,
    }
