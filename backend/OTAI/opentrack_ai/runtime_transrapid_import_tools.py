"""Append a reviewed Transrapid format 7 table in an owned stock session."""

from collections import defaultdict
from hashlib import sha256
import json
from pathlib import Path
from shutil import copyfile
import sys
from tempfile import TemporaryDirectory
from typing import Annotated, Literal

from pydantic import Field, StrictBool, StrictInt, model_validator

from . import native_execution
from .current_archive import station_exchange, writer
from .current_archive.bundle_tools import Source
from .current_archive.infrastructure_railml import MAX_MEMBER_BYTES
from .current_archive.infrastructure_signal_profile import (
    NUMBERED_STOP_LABELS, VIRTUAL_SIGNAL_SUFFIX, native_exchange_signal_profile,
)
from .current_archive.native_archive_readback import f32_bits, native_graph_fingerprint
from .current_archive.native_transrapid_format7 import MAX_ROWS, MAX_SOURCE_BYTES, inspect_transrapid_format7
from .current_archive.saved_rich_labels import parse_rtf
from .current_archive.tools import ArchiveTools
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .runtime_mvp_tools import _bound_bytes, _graph, _need, _worksheet
from .runtime_throat_tools import NativeArchiveRequest, _archive_path, _digest, _load_bridge
from .runtime_treno_network_tools import CATALOG_SUFFIXES, _catalog_manifest


_IMPORT_OP = 'native_transrapid_stock_import'
_MAX_REQUEST_BYTES = 256 * 1024
_CATALOG_FAMILY = Literal['dest', 'depot', 'trains', 'courses', 'stations', 'timetable']


class NativeTransrapidImport(NativeArchiveRequest):
    table_path: str = Field(min_length=1, max_length=240)
    table_sha256: str = Field(pattern=r'^[a-f0-9]{64}$')
    selected_source_lines: list[Annotated[StrictInt, Field(ge=1)]] | None = Field(
        default=None, min_length=2, max_length=MAX_ROWS,
    )
    catalogs: dict[_CATALOG_FAMILY, Source] | None = Field(
        default=None, min_length=6, max_length=6,
        description='SHA-bound catalogs under the data root. Required for native import of selected station rows.',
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


def _plain_local(path):
    value = str(path)
    return (path.is_absolute() and len(path.drive) == 2 and path.drive[1] == ':' and ':' not in value[2:]
            and '..' not in path.parts and len(value) <= 240
            and all(32 <= ord(char) <= 126 for char in value) and plain_path(path))


def _signal_profile(label, line):
    if not label:
        return None
    profile = native_exchange_signal_profile(label)
    _need(profile is not None, f'Transrapid line {line}: unsupported native signal label {label!r}')
    return profile


def _build_plan(raw, selected_source_lines):
    plan = inspect_transrapid_format7(raw, selected_source_lines=selected_source_lines)
    # Strip only empty lines and comments from the staged table. Every data
    # field and its source-line identity survives; stock sees a canonical CRLF
    # table and the bridge verifies the exact staged bytes independently.
    lines = raw.replace(b'\r\n', b'\n').split(b'\n')
    native_preview = []
    staged_lines = []
    selected = set(plan['selected_source_lines'])
    selected_indices = []
    for index, row in enumerate(plan['rows']):
        original = lines[row['line'] - 1]
        _need(b'\r' not in original, f"Transrapid line {row['line']}: expected LF or CRLF line separation")
        columns = original.decode('cp1252').split('\t')
        staged_lines.append(original)
        native_preview.append({'position': columns[0], 'forward': columns[1], 'reverse': columns[2]})
        if row['line'] in selected:
            selected_indices.append(index)
    plan['edges'] = plan.pop('native_create_edges')
    for edge in plan['edges']:
        _need(edge['tunnel_type_raw'] is not None,
              f"Transrapid line {edge['start_source_line']}: tunnel factor requires a bounded decimal or reviewed native name")
    canonical = b'\r\n'.join(staged_lines) + b'\r\n'
    return canonical, {
        **plan,
        'table_sha256': plan['source_sha256'],
        'canonical_table_sha256': sha256(canonical).hexdigest(),
        'expected_preview': native_preview,
        'selected_rows': selected_indices,
    }


def _catalog_files(root, sources):
    if sources is None:
        return {}
    tool = ArchiveTools(root)
    files = {}
    for family, suffix in CATALOG_SUFFIXES.items():
        spec = sources[family]
        source = tool.path(spec.path)
        _need(source.suffix.lower() == suffix and _plain_local(source) and source.is_file(),
              f'Select a local ASCII {suffix} catalog for {family}')
        raw = tool.secure_bytes(source)
        _need(raw and sha256(raw).hexdigest() == spec.sha256, f'Catalog SHA-256 differs: {family}')
        files[family] = source, raw
    return files


def _station_plans(models, catalog_data, selected):
    names = defaultdict(list)
    existing = defaultdict(list)
    catalog = station_exchange.read_catalog(catalog_data)[3] if catalog_data else {}
    for sign, station in catalog.items():
        if station['name']:
            names[station['name'].upper()].append(sign)
    for ident, model in models.items():
        if writer.kind(model) == 'OTStationModel':
            existing[writer.string(model.contents[7].value)].append(ident)
    plans = []
    for row in selected:
        label = row['station_name_text']
        matches = names[label.upper()]
        _need(len(matches) <= 1, f"Transrapid line {row['line']}: station name is ambiguous in the catalog")
        sign = matches[0] if matches else label if label in catalog and catalog[label]['name'] else None
        ids = existing[sign] if sign is not None else []
        _need(len(ids) <= 1, f"Transrapid line {row['line']}: station sign has multiple worksheet graphics")
        plans.append({
            'source_line': row['line'], 'station_name_text': label, 'catalog_station_sign': sign,
            'catalog_station_name': catalog[sign]['name'] if sign is not None else None,
            'existing_station_id': ids[0] if ids else None,
        })
    return plans


def _review(root, args):
    source, table = _archive_path(args.seed_archive), Path(args.table_path)
    _need(_plain_local(table) and table.suffix.lower() in ('.txt', '.tsv') and table.is_file(),
          'Select a local absolute ASCII Transrapid .txt or .tsv file')
    seed = _bound_bytes(source, args.seed_sha256, MAX_MEMBER_BYTES)
    _, models, indexed = _worksheet(seed)
    for model in models:
        if writer.kind(model) == 'OTConnModel':
            name, peer, internal = writer.string(model.contents[-3].value), model.contents[-2].value, model.contents[-1].value
            _need((not name and peer == -1 and internal == 0) or (name == source.stem and internal == 1),
                  'Transrapid append requires an independently reopenable worksheet with no external Connector')
            if args.output_archive and internal:
                _need(Path(args.output_archive).stem == source.stem,
                      'Keep the seed worksheet basename at the fresh destination to retain internal Connectors')

    table_data = _bound_bytes(table, args.table_sha256, MAX_SOURCE_BYTES)
    canonical, plan = _build_plan(table_data, args.selected_source_lines)
    selected = [plan['rows'][index] for index in plan['selected_rows']]
    files = _catalog_files(root, args.catalogs)
    projections = []
    for row in selected:
        for side in ('up', 'down'):
            label = row[f'signal_{side}_text']
            _signal_profile(label, row['line'])
            distance = NUMBERED_STOP_LABELS.get(label.removesuffix(VIRTUAL_SIGNAL_SUFFIX))
            if distance is not None:
                projections.append({'source_line': row['line'], 'direction': side, 'source_label': label,
                                    'source_distance_m': distance, 'imported_type': 6})
    if projections:
        plan['signal_projections'] = projections
    if not args.preview_only and any(row['station_name_text'] for row in selected):
        _need(bool(files), 'Provide the six SHA-bound catalogs for native import of selected station rows')
    plan['seed_sha256'] = args.seed_sha256
    plan['catalog_sha256'] = {family: sha256(value[1]).hexdigest() for family, value in files.items()}
    plan['station_catalog_bound'] = bool(files)
    plan['expected_stations'] = _station_plans(indexed, files['stations'][1] if files else None, selected)
    return source, table, seed, canonical, files, plan


def _append_delta(before, after, plan):
    for family, old in before.items():
        _need(all(after[family].get(key) == value for key, value in old.items()),
              f'Transrapid changed existing {family}')
    ends, edges, elements = ({key: value for key, value in after[family].items() if key not in before[family]}
                             for family in ('ends', 'edges', 'elements'))
    selected = [plan['rows'][index] for index in plan['selected_rows']]
    rows = len(selected)
    _need((len(ends), len(edges), len(elements)) == (2 * rows, rows - 1, rows + 1),
          'Original Transrapid Create returned unexpected graphic counts')
    _need(all(edge['end1_id'] in ends and edge['end2_id'] in ends for edge in edges.values()),
          'Transrapid append must form a graph separate from the seed')
    by_origin = {edge['end1_id']: edge for edge in edges.values()}
    arrivals = {edge['end2_id'] for edge in edges.values()}
    starts = [edge for edge in edges.values() if ends[edge['end1_id']]['related_id'] not in arrivals]
    _need(len(starts) == 1 and len(by_origin) == len(arrivals) == len(edges),
          'Transrapid must create one ordered line')
    ordered = starts
    while len(ordered) < len(edges):
        next_edge = by_origin.get(ends[ordered[-1]['end2_id']]['related_id'])
        _need(next_edge is not None and next_edge not in ordered, 'Transrapid line has a missing or repeated segment')
        ordered.append(next_edge)
    pairs = [(ends[ordered[0]['end1_id']]['related_id'], ordered[0]['end1_id'])]
    pairs.extend((edge['end2_id'], ends[edge['end2_id']]['related_id']) for edge in ordered)
    _need({end for pair in pairs for end in pair} == set(ends), 'Transrapid directional End pairs differ')
    for (up, down), row in zip(pairs, selected, strict=True):
        expected_type = 2 if row['station_name_text'] else 1
        _need(ends[up]['related_id'] == down and ends[down]['related_id'] == up
              and ends[up]['station_end_type'] == ends[down]['station_end_type'] == expected_type,
              f"Transrapid directional End pairing or station marker differs at line {row['line']}")
    expected_members = {frozenset((edge['end1_id'], edge['end2_id'])) for edge in ordered}
    expected_members.update((frozenset((pairs[0][0],)), frozenset((pairs[-1][1],))))
    _need({frozenset(element['end_ids']) for element in elements.values()} == expected_members
          and all(ends[key]['element_id'] == element['id'] for element in elements.values()
                  for key in element['end_ids']), 'Transrapid safety Element membership differs')
    for edge, profile in zip(ordered, plan['edges'], strict=True):
        _need(edge['length'] == profile['length_m'], f"Transrapid Edge {edge['id']} length differs")
        for field, attr in (('gradient_per_mille', 'gradient_f32_bits'), ('radius_m', 'radius_f32_bits')):
            value = profile[field]
            expected = int.from_bytes(f32_bits(value if value is not None else 0.0), 'little')
            _need(edge[attr] == expected, f"Transrapid Edge {edge['id']} {field} differs")
        for field, attr in (('speed_up_kmh', 'speed12_0'), ('speed_down_kmh', 'speed21_0')):
            value = profile[field]
            _need(value is None or edge['speed_key_count'] > 0 and edge[attr] == value,
                  f"Transrapid Edge {edge['id']} {field} differs")
    return {'native_edges': ordered, 'direction_end_pairs': pairs,
            'new_graphic_ids': sorted(ends.keys() | edges.keys() | elements.keys())}


def _verify_saved(seed, candidate, delta, plan):
    before, _, old = _worksheet(seed)
    after, models, new = _worksheet(candidate)
    _need(set(old) <= set(new), 'Saved Transrapid worksheet lost preexisting graphics')
    added = set(delta['new_graphic_ids'])
    station_ids, signal_ids, label_ids = set(), set(), set()
    vertex_rows = []
    for index, pair, station_spec in zip(plan['selected_rows'], delta['direction_end_pairs'],
                                         plan['expected_stations'], strict=True):
        row = plan['rows'][index]
        up, down = (new[key] for key in pair)
        station = up.contents[12].value
        _need(station is down.contents[12].value, 'Transrapid End pair has different station objects')
        sign = station_spec['catalog_station_sign']
        actual_sign = writer.string(station.contents[7].value) if writer.kind(station) == 'OTStationModel' else None
        _need(actual_sign == sign and (sign is not None or station is None),
              f"Transrapid station binding differs at line {row['line']}")
        station_id = station.contents[0].value if station is not None else None
        if station is not None:
            _need(new.get(station_id) is station, 'Transrapid station is not a worksheet-owned model')
            existing = station_spec['existing_station_id']
            if existing is not None:
                _need(station_id == existing, 'Transrapid did not reuse the existing station ID')
            else:
                _need(station_id not in old, 'Transrapid incorrectly reused an unrelated station')
                station_ids.add(station_id)
                label = station.contents[6].value
                _need(writer.kind(label) == 'OTLabelModel', 'Transrapid new station is missing its native label')
                label_id = label.contents[0].value
                _need(new.get(label_id) is label and label_id not in old, 'Transrapid station label is not a new owned model')
                data = label.contents[6 + label.clazz.superclass.version].value
                runs = parse_rtf(data.contents[1].value.elements)[3]
                _need(''.join(run.text for run in runs) == station_spec['catalog_station_name'],
                      'Transrapid station label text differs from the bound catalog')
                label_ids.add(label_id)
        sites = []
        for side, end in (('up', up), ('down', down)):
            key = end.contents[0].value
            expected_name = row[f'vertex_name_{side}']
            actual_name = writer.string(end.contents[18].value)
            _need(not expected_name or actual_name == expected_name,
                  f"Transrapid directional vertex name differs at line {row['line']} ({side})")
            signal = end.contents[11].value
            expected_signal = _signal_profile(row[f'signal_{side}_text'], row['line'])
            signal_readback = None
            if expected_signal is not None:
                _need(writer.kind(signal) == 'OTSignalModel' and signal.contents[7].value is end,
                      f"Transrapid Signal ownership differs at line {row['line']} ({side})")
                expected_type, expected_role, expected_virtual = expected_signal
                actual_type, actual_role = signal.contents[8].values[:2]
                actual_virtual = bool(signal.contents[9].values[2] & 2)
                _need(actual_type == expected_type and (expected_role is None or actual_role == expected_role)
                      and actual_virtual == expected_virtual,
                      f"Transrapid Signal type, main role or virtual flag differs at line {row['line']} ({side})")
                signal_id = signal.contents[0].value
                _need(new.get(signal_id) is signal and signal_id not in old, 'Transrapid signal is not a new owned model')
                signal_ids.add(signal_id)
                signal_readback = {'type': actual_type, 'main_role': actual_role if expected_role is not None else None,
                                   'virtual': actual_virtual}
            else:
                _need(signal is None, f"Transrapid created an unspecified Signal at line {row['line']} ({side})")
                signal_id = None
            kilometre = row[f'kilometre_{side}']
            actual_km = end.contents[14].value
            _need(kilometre is None or f32_bits(actual_km) == f32_bits(kilometre),
                  f"Transrapid kilometre differs at line {row['line']} ({side})")
            sites.append({'end_id': key, 'vertex_name': actual_name,
                          'kilometre': None if actual_km == -99999.0 else float(actual_km),
                          'signal_id': signal_id, 'signal': signal_readback})
        vertex_rows.append({'source_line': row['line'], 'station_id': station_id, 'station_sign': sign,
                            'up': sites[0], 'down': sites[1]})

    for edge, profile in zip(delta['native_edges'], plan['edges'], strict=True):
        _need(new[edge['id']].contents[9].values[0] == profile['tunnel_type_raw'],
              f"Transrapid Edge {edge['id']} track type differs")
    _need(set(new) - set(old) == added | station_ids | signal_ids | label_ids,
          'Saved Transrapid worksheet contains unexpected added graphics')
    writer.set_elements(after, [model for model in models if model.contents[0].value in old])
    _need(native_graph_fingerprint(before) == native_graph_fingerprint(after),
          'Original Save changed the preexisting saved graphic graph')
    return {'saved_vertices': vertex_rows, 'new_station_ids': sorted(station_ids),
            'new_station_label_ids': sorted(label_ids), 'new_signal_ids': sorted(signal_ids)}


def _bind_catalogs(client, directory, files):
    if not files:
        return None
    manifest = _catalog_manifest(directory, files)
    result = client.native_preferences_session('rebind', directory=directory, catalogs=manifest)
    actual = {row['family']: (Path(row['path']), row['sha256']) for row in result.get('catalogs', ())}
    expected = {row['family']: (Path(row['path']), row['sha256']) for row in manifest}
    if result.get('status') != 'rebound' or result.get('complete') is not True or actual != expected:
        raise APIError('TRANSRAPID_CATALOG_BINDING', 'The original did not bind the reviewed catalog copies', result)
    return result


def _checked_import_params(staged_table, plan):
    params = {
        'doc_handle': 2147483647, 'source_sha256': plan['seed_sha256'], 'source_path': str(staged_table),
        'table_sha256': plan['canonical_table_sha256'], 'expected_preview': plan['expected_preview'],
        'selected_rows': plan['selected_rows'],
    }
    # The real wire envelope adds the request ID, nonce and newline.
    size = len(json.dumps(params, separators=(',', ':'), ensure_ascii=True).encode('ascii'))
    _need(size + 1024 < _MAX_REQUEST_BYTES,
          'Transrapid preview exceeds the 256 KiB native bridge request budget')
    return params


def _apply(root, args, source, table, seed, canonical, files, plan):
    if sys.platform != 'win32':
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Original Transrapid import requires Windows')
    output = _archive_path(args.output_archive)
    _need(output.parent.is_dir() and not output.exists() and output != source,
          'Use an existing parent directory and a fresh output worksheet')
    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher, stock = bridge_root / 'out/ot-runtime-bridge.exe', Path(root) / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Build the local bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')
    with native_execution.native_lock(), TemporaryDirectory(prefix='ot-transrapid-', dir=output.parent) as stage:
        work, reopen, bank = (Path(stage) / name for name in ('Work', 'Reopen', 'Catalogs'))
        staged, staged_table = work / source.name, work / 'Transrapid.txt'
        candidate, fresh_save = reopen / output.name, reopen / 'Confirmed' / output.name
        _need(all(_plain_local(path) for path in (staged, staged_table, candidate, fresh_save,
                                                 *(bank / p.name for p, _ in files.values()))),
              'Use a shorter, nonredirected destination for the original Transrapid staging')
        import_params = _checked_import_params(staged_table, plan)
        work.mkdir()
        fresh_save.parent.mkdir(parents=True)
        bank.mkdir()
        staged.write_bytes(seed)
        staged_table.write_bytes(canonical)
        for path, raw in files.values():
            (bank / path.name).write_bytes(raw)
        try:
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                catalog_receipt = _bind_catalogs(client, bank, files)
                handle = client.open_document(staged, open_without_images=False)['doc_handle']
                adopted = client.adopt_open_worksheet(staged, args.seed_sha256, require_dirty=False)
                _need(adopted.get('doc_handle') == handle and adopted.get('dirty') is False,
                      'The original did not adopt the clean isolated worksheet')
                _, before = _graph(client, handle)
                native = client.call(_IMPORT_OP, {**import_params, 'doc_handle': handle})
                required = ('preview_verified', 'worksheet_disk_unchanged', 'native_panel_response_verified',
                            'panel_hook_restored', 'import_panel_closed', 'import_directory_preserved',
                            'process_directory_preserved', 'create_invoked', 'create_returned')
                if (native.get('status') != 'created' or native.get('native_format') != 7
                        or native.get('input_sha256') != plan['canonical_table_sha256']
                        or native.get('native_preview') != plan['expected_preview']
                        or native.get('selected_rows') != plan['selected_rows']
                        or not all(native.get(key) is True for key in required)):
                    raise APIError('NATIVE_TRANSRAPID_CREATE_UNVERIFIED',
                                   'The original Transrapid preview or Create did not verify', native)
                snapshot, after = _graph(client, handle)
                delta = _append_delta(before, after, plan)
                _need(not bridge.verify_snapshot_invariants(snapshot), 'The appended native graph failed invariant checks')
                state = client.live_worksheet_session('inspect', doc_handle=handle)
                _need(state.get('dirty') is True, 'The original worksheet must be dirty before Save')
                saved = client.live_worksheet_session('save', doc_handle=handle, expected_dirty=True,
                                                      expected_live_sha256=state['live_sha256'], source_sha256=args.seed_sha256)
                if (saved.get('status') != 'saved' or saved.get('native_save_completed') is not True
                        or saved.get('dirty') is not False):
                    raise APIError('NATIVE_TRANSRAPID_SAVE_UNVERIFIED',
                                   'The original did not save its isolated worksheet', saved)

            output_sha = saved['saved_sha256']
            saved_details = _verify_saved(seed, _bound_bytes(staged, output_sha, MAX_MEMBER_BYTES), delta, plan)
            copyfile(staged, candidate)
            _need(_digest(candidate) == output_sha, 'Transrapid candidate changed during reopen staging')
            _need(bridge.verify_saved_archive_against_snapshot(candidate, snapshot).passed,
                  'Transrapid saved archive does not match the live native graph IDs')
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                _bind_catalogs(client, bank, files)
                handle = client.open_document(candidate, open_without_images=False)['doc_handle']
                adopted = client.adopt_open_worksheet(candidate, output_sha, require_dirty=False)
                _need(adopted.get('doc_handle') == handle and adopted.get('dirty') is False,
                      'A fresh original could not adopt the saved worksheet')
                _, cold = _graph(client, handle)
                _need(cold == after, 'The fresh original read back a different graph or edge profile')
                client.save_as(handle, fresh_save)
            confirmed = _verify_saved(seed, _bound_bytes(fresh_save, _digest(fresh_save), MAX_MEMBER_BYTES), delta, plan)
            _need(confirmed == saved_details, 'Transrapid saved boundary details changed upon original reopen')
        except bridge.BridgeError as exc:
            raise APIError(exc.code, str(exc)) from exc

        _need(not native_execution.process_is_open(), 'An original process is still open after Transrapid verification')
        _need(plain_path(source) and plain_path(table) and _digest(source) == args.seed_sha256
              and _digest(table) == args.table_sha256 and _digest(staged_table) == plan['canonical_table_sha256']
              and _digest(candidate) == output_sha and plain_path(output), 'Transrapid inputs or reviewed candidate changed')
        for path, raw in files.values():
            expected = sha256(raw).hexdigest()
            _need(plain_path(path) and _digest(path) == expected and _digest(bank / path.name) == expected,
                  f'Transrapid source or staged catalog changed: {path.name}')
        candidate.rename(output)
    return {**plan, **delta, **saved_details, 'published': True, 'native_application_started': True,
            'original_sources_unchanged': True, 'output_archive': str(output), 'output_sha256': output_sha,
            'original_save_verified': True, 'saved_graph_preserved': True, 'fresh_native_reopen_verified': True,
            'native_create_receipt': native, 'native_save_receipt': saved, 'catalog_binding_receipt': catalog_receipt}


def import_native_transrapid(root, args):
    require_authorization(root)
    try:
        source, table, seed, canonical, files, plan = _review(root, args)
        if args.preview_only:
            return {**plan, 'published': False, 'native_application_started': False}
        return _apply(root, args, source, table, seed, canonical, files, plan)
    except (OSError, ValueError, TypeError, LookupError) as exc:
        raise APIError('NATIVE_TRANSRAPID_IMPORT_UNVERIFIED', str(exc)[:650], {'published': False}) from exc


def tool_definitions(root):
    return [('opentrack_import_native_transrapid_infrastructure',
             'Review a SHA-bound Transrapid format 7 table and optionally append selected source rows in an '
             'owned stock session. Publish a fresh worksheet after original Save and independent original reopen. '
             'Review exact native signal labels and optional virtual flags. The original creates general Stop Head '
             'signals for numbered stop labels. Format 7 labels carry no specialty parameters.',
             NativeTransrapidImport, lambda args: import_native_transrapid(root, args), False, False)]
