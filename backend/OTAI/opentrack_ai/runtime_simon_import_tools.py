"""Append one reviewed SIMON format 3 Gren in an owned stock session."""

from collections import defaultdict
from contextlib import ExitStack, contextmanager
from hashlib import sha256
import json
from pathlib import Path
from shutil import copyfile
import sys
from tempfile import TemporaryDirectory
from typing import Annotated, Literal

from pydantic import Field, StrictBool, StrictInt, StrictStr, model_validator

from . import native_execution
from .current_archive import edge_speed_rows, route_factory, station_exchange, writer
from .current_archive.bundle_tools import Source
from .current_archive.infrastructure_ivt import MAX_SOURCE_BYTES
from .current_archive.infrastructure_railml import MAX_MEMBER_BYTES
from .current_archive.native_archive_readback import f32_bits, native_graph_fingerprint
from .current_archive.native_simon_format3 import _parse_gren, _read_grens, _segment_overrides
from .current_archive.zero_operations.speed_preferences import replace_train_types
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .runtime_mvp_tools import _bound_bytes, _graph, _need, _worksheet
from .runtime_throat_tools import NativeArchiveRequest, _archive_path, _digest, _load_bridge
from .runtime_transrapid_import_tools import _bind_catalogs, _catalog_files, _plain_local


_IMPORT_OP = 'native_simon_stock_import'
_MAX_GRENS = 1000
_MAX_ROWS = 1000
_MAX_REQUEST_BYTES = 256 * 1024
_PRE_READY_EXIT = 'Child OpenTrack.exe exited before Ready (exit_code=0x0000dead).'
_CATALOG_FAMILY = Literal['dest', 'depot', 'trains', 'courses', 'stations', 'timetable']
_PREFERENCE_CATALOGS = {
    'depot': 'DepotFile', 'trains': 'TrainFile', 'courses': 'CourseFile', 'timetable': 'TimetableFile',
    'stations': 'StationFile', 'dest': 'DestInfoFile',
}
_PREVIEW_FIELDS = (
    'position', 'gradient', 'speed1', 'speed2', 'reverse_speed1', 'reverse_speed2', 'station_sign', 'is_station',
)
_DIRECTIONAL_SPEED_FIELDS = (('forward_speed_kmh', 'speed12'), ('reverse_speed_kmh', 'speed21'))


class NativeSimonImport(NativeArchiveRequest):
    table_path: str = Field(min_length=1, max_length=240)
    table_sha256: str = Field(pattern=r'^[a-f0-9]{64}$')
    gren: Annotated[
        StrictStr, Field(min_length=1, max_length=1017, description='Exact Gren name, required for multiple Gren blocks.'),
    ] | None = None
    selected_source_lines: list[Annotated[StrictInt, Field(ge=1)]] | None = Field(
        default=None, min_length=2, max_length=_MAX_ROWS,
        description='Original 1-based data line numbers. Either constituent line may select a merged preview row.',
    )
    catalogs: dict[_CATALOG_FAMILY, Source] | None = Field(
        default=None, min_length=6, max_length=6,
        description='SHA-bound catalogs under the data root. Supply all six for station rows or explicit TrainType bindings.',
    )
    train_types: list[StrictStr] | None = Field(
        default=None, min_length=2, max_length=100,
        description='Optional ordered TrainType names from the intended project. SIMON A/S and B/N use indexes 0 and 1.',
    )
    preview_only: StrictBool = True
    output_archive: str | None = Field(default=None, min_length=1, max_length=240)
    allow_native_launch: Literal[True] | None = None

    @model_validator(mode='before')
    @classmethod
    def authorize_apply(cls, values):
        if (isinstance(values, dict) and values.get('preview_only') is False
                and (values.get('allow_native_launch') is not True or values.get('output_archive') is None)):
            raise ValueError('Specify a fresh output_archive and allow_native_launch=true to import in the original')
        return values


def _resolve_selection(rows, source_lines):
    if source_lines is None:
        return list(range(len(rows))), [row.source_line for row in rows]
    _need(len(source_lines) >= 2, 'Select at least two SIMON data lines')
    index_by_line = {line: index for index, row in enumerate(rows)
                     for line in (row.source_lines or (row.source_line,))}
    requested = {}
    for line in source_lines:
        _need(type(line) is int and line in index_by_line, f'SIMON source line {line!r} is outside the selected Gren data')
        index = index_by_line[line]
        _need(index not in requested, f'SIMON source lines {requested.get(index)} and {line} select the same preview row')
        requested[index] = line
    selected = sorted(requested)
    return selected, [requested[index] for index in selected]


def _selected_edges(rows, selected, source_lines):
    return [
        {**span, 'from_source_line': first_line, 'to_source_line': last_line}
        for span, first_line, last_line in zip(
            _segment_overrides(rows, selected), source_lines[:-1], source_lines[1:], strict=True,
        )
    ]


def _build_plan(raw, gren, selected_source_lines=None):
    branches = _read_grens(raw)
    _need(len(branches) <= _MAX_GRENS, 'SIMON exceeds the native Gren count bound')
    for line, text in enumerate(raw.split(b'\n'), 1):
        if text.lstrip(b' \t').startswith(b'!') and not text.startswith(b'!'):
            raise ValueError(f'SIMON line {line}: a native comment must begin with ! in the first column')
    if gren is None and len(branches) == 1:
        gren = next(iter(branches))
    _need(isinstance(gren, str) and gren in branches,
          f'Select an exact SIMON Gren name from: {", ".join(repr(name) for name in branches)}')
    chosen = None
    verify_radius = False
    for name, records in branches.items():
        # Stock reads all records, and section transitions can be global.
        # Check each partition even when only one can produce geometry.
        rows = _parse_gren(records)
        count = sum(len(row.source_lines) or 1 for row in rows)
        _need(count <= _MAX_ROWS, f'SIMON Gren {name!r} exceeds the native source row bound')
        verify_radius |= any(row.radius for row in rows)
        if name == gren:
            chosen = rows
    canonical = raw.replace(b'\r\n', b'\n').replace(b'\n', b'\r\n')
    if not canonical.endswith(b'\r\n'):
        canonical += b'\r\n'
    _need(len(canonical) <= MAX_SOURCE_BYTES, 'SIMON exceeds the native file size after restoring canonical CRLF')
    preview = [row.preview(include_radius=verify_radius) for row in chosen]
    preview_fields = (*_PREVIEW_FIELDS, 'radius') if verify_radius else _PREVIEW_FIELDS
    selected, selected_lines = _resolve_selection(chosen, selected_source_lines)
    return canonical, {
        'native_format': 3,
        'table_sha256': sha256(raw).hexdigest(),
        'canonical_table_sha256': sha256(canonical).hexdigest(),
        'gren_names': list(branches),
        'selected_gren': gren,
        'rows': preview,
        'expected_preview': [{key: row[key] for key in preview_fields} for row in preview],
        'selected_rows': selected,
        'selected_source_lines': selected_lines,
        'expected_edges': _selected_edges(chosen, selected, selected_lines),
    }


def _selected_preview(plan):
    return [{**plan['rows'][index], 'source_line': line}
            for index, line in zip(plan['selected_rows'], plan['selected_source_lines'], strict=True)]


def _specified_speeds(profile):
    for field, direction in _DIRECTIONAL_SPEED_FIELDS:
        for index, speed in enumerate(profile[field] or ()):
            if speed is not None:
                yield direction, index, speed


def _station_plans(models, catalog_data, rows):
    catalog = station_exchange.read_catalog(catalog_data)[3] if catalog_data else {}
    existing = defaultdict(list)
    for ident, model in models.items():
        if writer.kind(model) == 'OTStationModel':
            existing[writer.string(model.contents[7].value)].append(ident)
    stations = []
    for row in rows:
        sign = row['station_sign']
        binding = sign if sign in catalog else None
        ids = existing[binding] if binding is not None else []
        _need(len(ids) <= 1, f"SIMON line {row['source_line']}: station sign has multiple graphics in the seed")
        stations.append({'source_line': row['source_line'], 'station_sign': sign, 'catalog_station_sign': binding,
                         'existing_station_id': ids[0] if ids else None})
    return stations


def _review(root, args):
    source, table = _archive_path(args.seed_archive), Path(args.table_path)
    _need(_plain_local(table) and table.is_file(), 'Select an existing local absolute ASCII SIMON source file')
    seed = _bound_bytes(source, args.seed_sha256, MAX_MEMBER_BYTES)
    _, models, indexed = _worksheet(seed)
    for model in models:
        if writer.kind(model) == 'OTConnModel':
            name, peer, internal = writer.string(model.contents[-3].value), model.contents[-2].value, model.contents[-1].value
            _need((not name and peer == -1 and internal == 0) or (name == source.stem and internal == 1),
                  'SIMON requires an independently reopenable seed with no external Connector')
            if args.output_archive and internal:
                _need(Path(args.output_archive).stem == source.stem,
                      'Keep the seed worksheet basename at the fresh destination to retain internal Connectors')

    raw = _bound_bytes(table, args.table_sha256, MAX_SOURCE_BYTES)
    canonical, plan = _build_plan(raw, args.gren, args.selected_source_lines)
    selected = _selected_preview(plan)
    files = _catalog_files(root, args.catalogs)
    if args.train_types:
        # Dry-run the existing native .run name validation before any launch.
        replace_train_types(b'', args.train_types)
    if not args.preview_only and (args.train_types or any(row['is_station'] for row in selected)):
        _need(bool(files), 'Provide the six SHA-bound catalogs for selected station rows or explicit TrainType bindings')
    plan['seed_sha256'] = args.seed_sha256
    plan['catalog_sha256'] = {family: sha256(value[1]).hexdigest() for family, value in files.items()}
    plan['station_catalog_bound'] = bool(files)
    plan['train_types'] = args.train_types
    plan['expected_stations'] = _station_plans(indexed, files['stations'][1] if files else None, selected)
    return source, table, seed, canonical, files, plan


def _append_delta(before, after, plan):
    for family, old in before.items():
        _need(all(after[family].get(key) == value for key, value in old.items()), f'SIMON changed existing {family}')
    ends, edges, elements = ({key: value for key, value in after[family].items() if key not in before[family]}
                             for family in ('ends', 'edges', 'elements'))
    selected = _selected_preview(plan)
    rows = len(selected)
    _need((len(ends), len(edges), len(elements)) == (2 * rows, rows - 1, rows + 1),
          'Original SIMON Create returned unexpected graphic counts')
    _need(all(edge['end1_id'] in ends and edge['end2_id'] in ends for edge in edges.values()),
          'SIMON append must create a graph separate from the seed')
    by_origin = {edge['end1_id']: edge for edge in edges.values()}
    arrivals = {edge['end2_id'] for edge in edges.values()}
    ordered = [edge for edge in edges.values() if ends[edge['end1_id']]['related_id'] not in arrivals]
    _need(len(ordered) == 1 and len(by_origin) == len(arrivals) == len(edges), 'SIMON must create one ordered line')
    while len(ordered) < len(edges):
        next_edge = by_origin.get(ends[ordered[-1]['end2_id']]['related_id'])
        _need(next_edge is not None and next_edge not in ordered, 'SIMON line has a missing or repeated segment')
        ordered.append(next_edge)
    pairs = [(ends[ordered[0]['end1_id']]['related_id'], ordered[0]['end1_id'])]
    pairs.extend((edge['end2_id'], ends[edge['end2_id']]['related_id']) for edge in ordered)
    _need({end for pair in pairs for end in pair} == set(ends), 'SIMON directional End pairs differ')
    for (first, second), row in zip(pairs, selected, strict=True):
        expected_type = 2 if row['is_station'] else 1
        _need(ends[first]['related_id'] == second and ends[second]['related_id'] == first
              and ends[first]['station_end_type'] == ends[second]['station_end_type'] == expected_type,
              f"SIMON directional End pairing or station marker differs at line {row['source_line']}")
    expected_members = {frozenset((edge['end1_id'], edge['end2_id'])) for edge in ordered}
    expected_members.update((frozenset((pairs[0][0],)), frozenset((pairs[-1][1],))))
    _need({frozenset(item['end_ids']) for item in elements.values()} == expected_members
          and all(ends[key]['element_id'] == item['id'] for item in elements.values()
                  for key in item['end_ids']), 'SIMON safety Element membership differs')
    for edge, profile in zip(ordered, plan['expected_edges'], strict=True):
        gradient_bits = int.from_bytes(f32_bits(_edge_scalar(profile, 'gradient_per_mille')), 'little')
        radius_bits = int.from_bytes(f32_bits(_edge_scalar(profile, 'radius_m')), 'little')
        _need(edge['length'] == profile['length_m'] and edge['gradient_f32_bits'] == gradient_bits
              and edge['radius_f32_bits'] == radius_bits and edge['tunnel_type_raw'] == 1,
              f"SIMON Edge {edge['id']} length, slope, radius or standard track attributes differ")
        for direction, index, speed in _specified_speeds(profile):
            # The live graph snapshot exposes only category zero. The saved
            # speed table below verifies values for every specified category.
            _need(edge['speed_key_count'] > index and (index != 0 or edge[f'{direction}_0'] == speed),
                  f"SIMON Edge {edge['id']} differs at native {direction} category {index}")
    return {'native_edges': ordered, 'direction_end_pairs': pairs,
            'new_graphic_ids': sorted(ends.keys() | edges.keys() | elements.keys())}


def _edge_scalar(profile, key):
    value = profile.get(key)
    return 0.0 if value is None else value


def _verify_saved(seed, candidate, delta, plan):
    before, _, old = _worksheet(seed)
    root, _ = writer.load_next_compatible(candidate)
    models, new = route_factory.document(root)
    _need(set(old) <= set(new), 'Saved SIMON worksheet lost preexisting graphics')
    added = set(delta['new_graphic_ids'])
    station_ids = set()
    bound_ids = {}
    sites = []
    for pair, station_spec in zip(delta['direction_end_pairs'], plan['expected_stations'], strict=True):
        ends = [new[key] for key in pair]
        _need(all(writer.kind(end) == 'OTEndModel' and end.contents[11].value is None for end in ends),
              'SIMON saved an unexpected signal or directional End type')
        station = ends[0].contents[12].value
        sign = station_spec['catalog_station_sign']
        _need(station is ends[1].contents[12].value,
              f"SIMON line {station_spec['source_line']}: directional station references differ")
        station_id = None
        if sign is None:
            _need(station is None, 'SIMON saved an unexpected station binding')
        else:
            _need(writer.kind(station) == 'OTStationModel' and writer.string(station.contents[7].value) == sign,
                  f"SIMON line {station_spec['source_line']}: expected station sign {sign!r}")
            station_id = station.contents[0].value
            _need(new.get(station_id) is station, 'SIMON station is not a worksheet-owned model')
            _need(bound_ids.setdefault(sign, station_id) == station_id, 'SIMON duplicated a station sign in the worksheet')
            existing = station_spec['existing_station_id']
            if existing is None:
                _need(station_id not in old, 'SIMON incorrectly reused an unrelated station')
                station_ids.add(station_id)
            else:
                _need(station_id == existing, 'SIMON did not reuse the existing station ID')
        expected_type = 2 if station_spec['station_sign'] else 1
        _need(all(end.contents[20].value == expected_type for end in ends), 'Saved SIMON station-end marker differs')
        sites.append({'source_line': station_spec['source_line'], 'end_ids': list(pair),
                      'station_end_type': expected_type, 'station_id': station_id, 'station_sign': sign})

    _need(set(new) - set(old) == added | station_ids, 'Saved SIMON worksheet contains unexpected added graphics')
    edge_ids = [edge['id'] for edge in delta['native_edges']]
    limits = {table['edge_id']: table['rows'] for table in edge_speed_rows.inspect(root, edge_ids)}
    for edge_id, projection in zip(edge_ids, plan['expected_edges'], strict=True):
        _need(f32_bits(new[edge_id].contents[9].values[2]) == f32_bits(_edge_scalar(projection, 'radius_m')),
              f'Saved SIMON Edge {edge_id} radius differs')
        table = limits[edge_id]
        keys = [(row['dictionary_key'], row['stored_train_type']) for row in table]
        if plan['train_types']:
            expected_keys = [(str(index), str(index)) for index in range(len(plan['train_types']))]
            _need(keys == expected_keys, f'Saved SIMON Edge {edge_id} TrainType keys differ')
        for direction, index, speed in _specified_speeds(projection):
            train_type = str(index)
            _need(index < len(keys) and keys[index] == (train_type, train_type),
                  f'Saved SIMON Edge {edge_id} lacks the reviewed speed-category key {train_type}')
            _need(table[index][f'{direction}_kmh'] == speed,
                  f'Saved SIMON Edge {edge_id} {direction} category {index} differs')
    writer.set_elements(root.contents[2].value, [model for model in models if model.contents[0].value in old])
    _need(native_graph_fingerprint(before) == native_graph_fingerprint(root.contents[2].value),
          'Original Save changed the preexisting saved graphic graph, including signals')
    return {'saved_vertices': sites, 'saved_speed_tables': limits,
            'new_station_ids': sorted(station_ids), 'signals_unchanged': True}


def _checked_import_params(staged_table, plan):
    params = {
        'doc_handle': 2147483647, 'source_sha256': plan['seed_sha256'], 'source_path': str(staged_table),
        'table_sha256': plan['canonical_table_sha256'], 'gren_names': plan['gren_names'],
        'gren': plan['selected_gren'], 'expected_preview': plan['expected_preview'],
    }
    if len(plan['selected_rows']) != len(plan['rows']):
        params['selected_rows'] = plan['selected_rows']
    size = len(json.dumps(params, separators=(',', ':'), ensure_ascii=True).encode('ascii'))
    _need(size + 1024 < _MAX_REQUEST_BYTES, 'SIMON preview exceeds the 256 KiB native bridge request budget')
    return params


def _check_create_receipt(native, plan):
    flags = ('preview_verified', 'worksheet_disk_unchanged', 'native_panel_response_verified',
             'panel_hook_restored', 'modal_dispatch_restored', 'gren_modal_closed', 'gren_verified',
             'import_panel_closed', 'import_directory_preserved', 'process_directory_preserved',
             'create_invoked', 'create_returned')
    multiple = len(plan['gren_names']) > 1
    if (native.get('status') != 'created' or native.get('native_format') != 3
            or native.get('input_sha256') != plan['canonical_table_sha256']
            or native.get('gren_name') != plan['selected_gren']
            or native.get('gren_index') != plan['gren_names'].index(plan['selected_gren'])
            or native.get('native_preview') != plan['expected_preview']
            or native.get('preview_rows') != len(plan['rows'])
            or native.get('selected_count') != len(plan['selected_rows'])
            or native.get('selected_rows') != plan['selected_rows']
            or native.get('gren_modal_seen') is not multiple or native.get('gren_menu_verified') is not multiple
            or native.get('gren_modal_callback') != (2 if multiple else 0)
            or not all(native.get(key) is True for key in flags)):
        raise APIError('NATIVE_SIMON_CREATE_UNVERIFIED', 'The original SIMON Gren, preview or Create did not verify', native)


def _preference_bytes(directory, files, names):
    paths = {family: str(directory / path.name) for family, (path, _) in files.items()}
    _need(all('#' not in path for path in paths.values()), 'Use staged catalog paths without a native preference separator')
    records = ''.join(f'{record}#{paths[family]}#\n' for family, record in _PREFERENCE_CATALOGS.items())
    raw = ('// OpenTrack Preferences Export / Run-File\n\n' + records).encode('ascii')
    return replace_train_types(raw, names)[0]


def _bind_session(client, directory, files, preferences):
    catalog_receipt = _bind_catalogs(client, directory, files)
    if preferences is None:
        return {'catalogs': catalog_receipt}
    path, checksum = preferences
    receipt = client.native_preferences_session('import', source_path=path, source_sha256=checksum)
    if receipt.get('status') != 'imported' or receipt.get('complete') is not True or receipt.get('source_sha256') != checksum:
        raise APIError('SIMON_SPEED_PREFERENCES', 'The original did not import the bound TrainType preferences', receipt)
    return {'catalogs': catalog_receipt, 'speed_preferences': receipt}


@contextmanager
def _stock_session(bridge, launcher, stock, root):
    with ExitStack() as stack:
        session = bridge.RuntimeBridgeSession(launcher, stock, data_root=root)
        try:
            client = stack.enter_context(session)
        except bridge.BridgeError as exc:
            if (exc.code != 'LAUNCH_FAILED' or exc.message != _PRE_READY_EXIT
                    or native_execution.process_is_open()):
                raise
            client = stack.enter_context(bridge.RuntimeBridgeSession(launcher, stock, data_root=root))
        yield client


def _apply(root, args, source, table, seed, canonical, files, plan):
    if sys.platform != 'win32':
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Original SIMON import requires Windows')
    output = _archive_path(args.output_archive)
    _need(output.parent.is_dir() and not output.exists() and output != source,
          'Use an existing parent directory and a fresh output worksheet')
    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher, stock = bridge_root / 'out/ot-runtime-bridge.exe', Path(root) / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Build the local bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')
    with native_execution.native_lock(), TemporaryDirectory(prefix='ot-simon-', dir=output.parent) as stage:
        work, reopen, bank = (Path(stage) / name for name in ('Work', 'Reopen', 'Catalogs'))
        staged, staged_table = work / source.name, work / 'SIMON.txt'
        candidate, fresh_save = reopen / output.name, reopen / 'Confirmed' / output.name
        preferences_path = bank / 'SIMONPreferences.txt'
        _need(all(_plain_local(path) for path in (staged, staged_table, candidate, fresh_save, preferences_path,
                                                 *(bank / p.name for p, _ in files.values()))),
              'Use a shorter, nonredirected destination for the original SIMON staging')
        import_params = _checked_import_params(staged_table, plan)
        work.mkdir()
        fresh_save.parent.mkdir(parents=True)
        bank.mkdir()
        staged.write_bytes(seed)
        staged_table.write_bytes(canonical)
        for path, raw in files.values():
            (bank / path.name).write_bytes(raw)
        preferences = None
        if args.train_types:
            config = _preference_bytes(bank, files, args.train_types)
            preferences_path.write_bytes(config)
            preferences = preferences_path, sha256(config).hexdigest()
        try:
            with _stock_session(bridge, launcher, stock, root) as client:
                bound = _bind_session(client, bank, files, preferences)
                handle = client.open_document(staged, open_without_images=False)['doc_handle']
                adopted = client.adopt_open_worksheet(staged, args.seed_sha256, require_dirty=False)
                _need(adopted.get('doc_handle') == handle and adopted.get('dirty') is False,
                      'The original did not adopt the clean isolated worksheet')
                _, before = _graph(client, handle)
                native = client.call(_IMPORT_OP, {**import_params, 'doc_handle': handle})
                _check_create_receipt(native, plan)
                snapshot, after = _graph(client, handle)
                delta = _append_delta(before, after, plan)
                _need(not bridge.verify_snapshot_invariants(snapshot), 'The appended native graph failed invariant checks')
                state = client.live_worksheet_session('inspect', doc_handle=handle)
                _need(state.get('dirty') is True, 'The original worksheet must be dirty before Save')
                saved = client.live_worksheet_session('save', doc_handle=handle, expected_dirty=True,
                                                      expected_live_sha256=state['live_sha256'], source_sha256=args.seed_sha256)
                if (saved.get('status') != 'saved' or saved.get('native_save_completed') is not True
                        or saved.get('dirty') is not False):
                    raise APIError('NATIVE_SIMON_SAVE_UNVERIFIED', 'The original did not save its isolated worksheet', saved)

            output_sha = saved['saved_sha256']
            saved_details = _verify_saved(seed, _bound_bytes(staged, output_sha, MAX_MEMBER_BYTES), delta, plan)
            copyfile(staged, candidate)
            _need(_digest(candidate) == output_sha, 'SIMON candidate changed during reopen staging')
            _need(bridge.verify_saved_archive_against_snapshot(candidate, snapshot).passed,
                  'SIMON saved archive does not match the live native graph IDs')
            with _stock_session(bridge, launcher, stock, root) as client:
                cold_bound = _bind_session(client, bank, files, preferences)
                handle = client.open_document(candidate, open_without_images=False)['doc_handle']
                adopted = client.adopt_open_worksheet(candidate, output_sha, require_dirty=False)
                _need(adopted.get('doc_handle') == handle and adopted.get('dirty') is False,
                      'A fresh original could not adopt the saved worksheet')
                _, cold = _graph(client, handle)
                _need(cold == after, 'The fresh original read back a different graph or edge profile')
                client.save_as(handle, fresh_save)
            confirmed = _verify_saved(seed, _bound_bytes(fresh_save, _digest(fresh_save), MAX_MEMBER_BYTES), delta, plan)
            _need(confirmed == saved_details, 'SIMON saved station or speed details changed upon original reopen')
        except bridge.BridgeError as exc:
            raise APIError(exc.code, str(exc)) from exc

        _need(not native_execution.process_is_open(), 'An original process is still open after SIMON verification')
        _need(plain_path(source) and plain_path(table) and _digest(source) == args.seed_sha256
              and _digest(table) == args.table_sha256 and _digest(staged_table) == plan['canonical_table_sha256']
              and _digest(candidate) == output_sha and plain_path(output), 'SIMON inputs or reviewed candidate changed')
        for path, raw in files.values():
            checksum = sha256(raw).hexdigest()
            _need(plain_path(path) and _digest(path) == checksum and _digest(bank / path.name) == checksum,
                  f'SIMON source or staged catalog changed: {path.name}')
        if preferences is not None:
            _need(_digest(preferences_path) == preferences[1], 'SIMON TrainType preferences changed during verification')
        candidate.rename(output)
    return {**plan, **delta, **saved_details, 'published': True, 'native_application_started': True,
            'original_sources_unchanged': True, 'output_archive': str(output), 'output_sha256': output_sha,
            'original_save_verified': True, 'saved_graph_preserved': True, 'fresh_native_reopen_verified': True,
            'native_create_receipt': native, 'native_save_receipt': saved,
            'catalog_binding_receipt': bound, 'cold_catalog_binding_receipt': cold_bound}


def import_native_simon(root, args):
    require_authorization(root)
    try:
        source, table, seed, canonical, files, plan = _review(root, args)
        if args.preview_only:
            return {**plan, 'published': False, 'native_application_started': False}
        return _apply(root, args, source, table, seed, canonical, files, plan)
    except (OSError, ValueError, TypeError, LookupError) as exc:
        raise APIError('NATIVE_SIMON_IMPORT_UNVERIFIED', str(exc)[:650], {'published': False}) from exc


def tool_definitions(root):
    return [('opentrack_import_native_simon_infrastructure',
             'Review all Windows-1252 format 3 Gren records and optionally append selected source rows from one exact Gren '
             'through the original importer. '
             'Publishes a fresh worksheet after stock Save and independent original reopen, with ordered directional '
             'speeds, station bindings and unchanged signals checked.',
             NativeSimonImport, lambda args: import_native_simon(root, args), False, False)]
