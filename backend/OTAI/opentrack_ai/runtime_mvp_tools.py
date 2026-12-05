"""Append a reviewed MVP format 2 table through an owned original worksheet."""

from hashlib import sha256
from pathlib import Path
from shutil import copyfile
import struct
import sys
from tempfile import TemporaryDirectory
from typing import Annotated, Literal

from pydantic import Field, StrictBool, StrictInt, model_validator

from . import native_execution
from .current_archive import route_factory, writer
from .current_archive.infrastructure_railml import MAX_MEMBER_BYTES
from .current_archive.native_archive_readback import native_graph_fingerprint
from .current_archive.native_mvp_format2 import (
    MAX_ROWS, MAX_SOURCE_BYTES, parse_mvp_format2, select_mvp_format2_rows,
)
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .runtime_throat_tools import NativeArchiveRequest, _archive_path, _digest, _load_bridge


class NativeMvpImport(NativeArchiveRequest):
    table_path: str = Field(min_length=1, max_length=240)
    table_sha256: str = Field(pattern=r'^[a-f0-9]{64}$')
    selected_source_lines: list[Annotated[StrictInt, Field(ge=1)]] | None = Field(
        default=None, min_length=2, max_length=MAX_ROWS,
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


def _need(condition, message):
    if not condition:
        raise ValueError(message)


def _table_path(value):
    path = Path(value)
    _need(path.is_absolute() and len(path.drive) == 2 and path.drive[1] == ':' and ':' not in value[2:]
          and '..' not in path.parts and all(32 <= ord(char) <= 126 for char in value)
          and path.suffix.lower() in ('.txt', '.tsv'), 'Select a local absolute ASCII MVP .txt or .tsv file')
    _need(plain_path(path) and path.is_file(), 'Select an existing MVP table without redirected path components')
    return path


def _bound_bytes(path, expected, limit):
    _need(plain_path(path) and path.is_file(), f'Expected an existing local file: {path.name}')
    with path.open('rb') as stream:
        data = stream.read(limit + 1)
    _need(0 < len(data) <= limit and sha256(data).hexdigest() == expected,
          f'File size or reviewed SHA-256 differs: {path.name}')
    return data


def _worksheet(data):
    root, _ = writer.load_next_compatible(data)
    models, by_id = route_factory.document(root)
    return root.contents[2].value, models, by_id


def _review(args):
    source, table = _archive_path(args.seed_archive), _table_path(args.table_path)
    worksheet = _bound_bytes(source, args.seed_sha256, MAX_MEMBER_BYTES)
    _, models, _ = _worksheet(worksheet)
    for model in models:
        if writer.kind(model) != 'OTConnModel':
            continue
        name, peer, internal = writer.string(model.contents[-3].value), model.contents[-2].value, model.contents[-1].value
        _need((not name and peer == -1 and internal == 0) or (name == source.stem and internal == 1),
              'MVP append requires an independently reopenable worksheet with no external Connector')
        if args.output_archive and internal:
            _need(Path(args.output_archive).stem == source.stem,
                  'Use the same worksheet basename at the fresh destination to retain internal Connectors')

    preview = parse_mvp_format2(_bound_bytes(table, args.table_sha256, MAX_SOURCE_BYTES))
    selected = select_mvp_format2_rows(preview, args.selected_source_lines)
    selected_lines = [row.line for row in selected.rows]
    native_preview = [
        {'position': row.source.position_text, 'station': row.source.is_station,
         'speed_kmh': row.speed_text, 'gradient': row.gradient_text}
        for row in preview.preview_rows
    ]
    # The original fills suppressed values across every preview row before
    # creating selected spans. A missing grade retains zero and a missing speed retains the Inspector default.
    profiles = [
        {'length_m': length, 'speed_kmh': row.speed_kmh, 'gradient_per_mille': row.gradient_per_mille}
        for row, length in zip(selected.rows[:-1], selected.edge_lengths_m, strict=True)
    ]

    plan = {'seed_sha256': args.seed_sha256, 'table_sha256': args.table_sha256,
            'canonical_table_sha256': sha256(preview.canonical_tsv).hexdigest(),
            'native_format': 2, 'preview_source_lines': [row.source.line for row in preview.preview_rows],
            'omitted_source_lines': list(preview.omitted_source_lines), 'expected_preview': native_preview,
            'merged_source_lines': [list(row.source.source_lines) for row in preview.preview_rows if row.source.source_lines],
            'selected_source_lines': selected_lines, 'selected_rows': list(selected.preview_indices),
            'expected_edges': profiles,
            'expected_station_end_types': [2 if row.is_station else 1 for row in selected.rows]}
    return source, table, worksheet, preview.canonical_tsv, plan


def _graph(client, handle):
    snapshot = client.snapshot_graph(handle, include_edge_attributes=True)
    return snapshot, {family: {row['id']: row for row in snapshot[family]} for family in ('ends', 'edges', 'elements')}


def _append_delta(before, after, plan):
    for family, old in before.items():
        _need(all(after[family].get(key) == value for key, value in old.items()), f'MVP changed existing {family}')
    ends, edges, elements = ({key: value for key, value in after[family].items() if key not in before[family]}
                             for family in ('ends', 'edges', 'elements'))
    rows = len(plan['selected_rows'])
    _need((len(ends), len(edges), len(elements)) == (2 * rows, rows - 1, rows + 1),
          'Original MVP Create returned unexpected graphic counts')
    _need(all(edge['end1_id'] in ends and edge['end2_id'] in ends for edge in edges.values()),
          'MVP append does not form a graph separate from the seed')
    by_origin = {edge['end1_id']: edge for edge in edges.values()}
    arrivals = {edge['end2_id'] for edge in edges.values()}
    starts = [edge for edge in edges.values() if ends[edge['end1_id']]['related_id'] not in arrivals]
    _need(len(starts) == 1 and len(by_origin) == len(arrivals) == len(edges), 'MVP must create one ordered line')
    ordered = starts
    while len(ordered) < len(edges):
        next_edge = by_origin.get(ends[ordered[-1]['end2_id']]['related_id'])
        _need(next_edge is not None and next_edge not in ordered, 'MVP line contains a missing or repeated segment')
        ordered.append(next_edge)
    pairs = [(ends[ordered[0]['end1_id']]['related_id'], ordered[0]['end1_id'])]
    pairs.extend((edge['end2_id'], ends[edge['end2_id']]['related_id']) for edge in ordered)
    _need({end for pair in pairs for end in pair} == set(ends), 'MVP directional End pairs differ')
    for (left, right), station_type in zip(pairs, plan['expected_station_end_types'], strict=True):
        _need(ends[left]['related_id'] == right and ends[right]['related_id'] == left
              and ends[left]['station_end_type'] == ends[right]['station_end_type'] == station_type,
              'MVP did not preserve the reviewed station markers at the corresponding directional Ends')
    expected_members = {frozenset((edge['end1_id'], edge['end2_id'])) for edge in ordered}
    expected_members.update((frozenset((pairs[0][0],)), frozenset((pairs[-1][1],))))
    _need({frozenset(element['end_ids']) for element in elements.values()} == expected_members
          and all(ends[key]['element_id'] == element['id'] for element in elements.values()
                  for key in element['end_ids']), 'MVP safety Element membership differs')

    for edge, profile in zip(ordered, plan['expected_edges'], strict=True):
        gradient, speed = profile['gradient_per_mille'], profile['speed_kmh']
        grade_bits = 0 if gradient is None else struct.unpack('<I', struct.pack('<f', gradient))[0]
        _need(edge['length'] == profile['length_m'] and edge['radius_f32_bits'] == 0
              and edge['gradient_f32_bits'] == grade_bits
              and (speed is None or edge['speed_key_count'] > 0 and edge['speed12_0'] == edge['speed21_0'] == speed),
              f"MVP Edge {edge['id']} differs from the reviewed length, speed or gradient")
    return {'native_edges': ordered, 'direction_end_pairs': pairs, 'new_graphic_ids': sorted(ends.keys() | edges.keys() | elements.keys())}


def _verify_saved(seed, candidate, delta):
    before, _, old = _worksheet(seed)
    after, models, new = _worksheet(candidate)
    added = set(delta['new_graphic_ids'])
    _need(set(new) == set(old) | added and not (set(old) & added),
          'Saved MVP worksheet contains unexpected missing or added graphics')
    for key in (end for pair in delta['direction_end_pairs'] for end in pair):
        model = new[key]
        _need(writer.kind(model) == 'OTEndModel' and all(model.contents[slot].value is None for slot in (11, 12)),
              'MVP unexpectedly bound a station or signal object to an imported End')
    writer.set_elements(after, [model for model in models if model.contents[0].value in old])
    _need(native_graph_fingerprint(before) == native_graph_fingerprint(after),
          'Original Save changed the preexisting saved graphic graph')


def _apply(root, args, source, table, seed, canonical, plan):
    if sys.platform != 'win32':
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Original MVP import requires Windows')
    output = _archive_path(args.output_archive)
    _need(output.parent.is_dir() and not output.exists() and output != source,
          'Use an existing parent directory and a fresh output worksheet')
    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher, stock = bridge_root / 'out/ot-runtime-bridge.exe', root / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Build the local bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')
    with native_execution.native_lock(), TemporaryDirectory(prefix='ot-mvp-', dir=output.parent) as stage:
        work, reopen = Path(stage) / 'Work', Path(stage) / 'Reopen'
        staged, staged_table, candidate = work / source.name, work / 'MVP.txt', reopen / output.name
        _need(all(len(str(path)) <= 240 and plain_path(path) for path in (staged, staged_table, candidate)),
              'Use a shorter, nonredirected destination for the original MVP staging')
        work.mkdir()
        reopen.mkdir()
        staged.write_bytes(seed)
        staged_table.write_bytes(canonical)
        try:
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                handle = client.open_document(staged, open_without_images=False)['doc_handle']
                adopted = client.adopt_open_worksheet(staged, args.seed_sha256, require_dirty=False)
                _need(adopted.get('doc_handle') == handle and adopted.get('dirty') is False,
                      'The original did not adopt the clean isolated worksheet')
                _, before = _graph(client, handle)
                native = client.call('native_mvp_stock_import', {
                    'doc_handle': handle, 'source_sha256': args.seed_sha256, 'source_path': str(staged_table),
                    'table_sha256': plan['canonical_table_sha256'], 'expected_preview': plan['expected_preview'],
                    'selected_rows': plan['selected_rows'],
                })
                required = ('preview_verified', 'worksheet_disk_unchanged', 'native_panel_response_verified',
                            'panel_hook_restored', 'import_panel_closed', 'import_directory_preserved',
                            'process_directory_preserved')
                if (native.get('status') != 'created' or native.get('native_format') != 2 or
                        native.get('input_sha256') != plan['canonical_table_sha256'] or
                        native.get('native_preview') != plan['expected_preview'] or
                        native.get('selected_rows') != plan['selected_rows'] or
                        not all(native.get(key) is True for key in required)):
                    raise APIError('NATIVE_MVP_CREATE_UNVERIFIED', 'The original MVP preview or Create did not verify', native)
                snapshot, after = _graph(client, handle)
                delta = _append_delta(before, after, plan)
                _need(not bridge.verify_snapshot_invariants(snapshot), 'The appended native graph failed invariant checks')
                state = client.live_worksheet_session('inspect', doc_handle=handle)
                _need(state.get('dirty') is True, 'The original worksheet must be dirty before Save')
                saved = client.live_worksheet_session('save', doc_handle=handle, expected_dirty=True,
                                                      expected_live_sha256=state['live_sha256'], source_sha256=args.seed_sha256)
                if saved.get('status') != 'saved' or saved.get('native_save_completed') is not True or saved.get('dirty') is not False:
                    raise APIError('NATIVE_MVP_SAVE_UNVERIFIED', 'The authorized original did not save its isolated worksheet', saved)

            output_sha = saved['saved_sha256']
            _verify_saved(seed, _bound_bytes(staged, output_sha, MAX_MEMBER_BYTES), delta)
            copyfile(staged, candidate)
            _need(_digest(candidate) == output_sha, 'MVP candidate changed during reopen staging')
            _need(bridge.verify_saved_archive_against_snapshot(candidate, snapshot).passed,
                  'MVP saved archive does not match the live native graph IDs')
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                handle = client.open_document(candidate, open_without_images=False)['doc_handle']
                adopted = client.adopt_open_worksheet(candidate, output_sha, require_dirty=False)
                _need(adopted.get('doc_handle') == handle and adopted.get('dirty') is False,
                      'A fresh original could not adopt the saved worksheet')
                _, cold = _graph(client, handle)
                _need(cold == after, 'The fresh original read back a different graph or edge profile')
        except bridge.BridgeError as exc:
            raise APIError(exc.code, str(exc)) from exc

        _need(not native_execution.process_is_open(), 'An original process is still open after MVP verification')
        _need(plain_path(source) and plain_path(table) and _digest(source) == args.seed_sha256
              and _digest(table) == args.table_sha256 and _digest(staged_table) == plan['canonical_table_sha256']
              and _digest(candidate) == output_sha and plain_path(output), 'MVP inputs or reviewed candidate changed')
        # Windows rename on this volume publishes a complete file and fails if the destination now exists.
        candidate.rename(output)
    return {**plan, **delta, 'published': True, 'native_application_started': True, 'original_sources_unchanged': True,
            'output_archive': str(output), 'output_sha256': output_sha, 'original_save_verified': True,
            'saved_graph_preserved': True, 'fresh_native_reopen_verified': True,
            'native_create_receipt': native, 'native_save_receipt': saved}


def import_native_mvp(root, args):
    require_authorization(root)
    try:
        source, table, worksheet, canonical, plan = _review(args)
        if args.preview_only:
            return {**plan, 'published': False, 'native_application_started': False}
        return _apply(root, args, source, table, worksheet, canonical, plan)
    except (OSError, ValueError, TypeError, LookupError) as exc:
        raise APIError('NATIVE_MVP_IMPORT_UNVERIFIED', str(exc)[:650], {'published': False}) from exc


def tool_definitions(root):
    return [('opentrack_import_native_mvp_infrastructure',
             'Review a SHA-bound MVP format 2 table and optionally append it in an owned stock session, '
             'then publish a fresh worksheet after original Save and independent original reopen.',
             NativeMvpImport, lambda args: import_native_mvp(root, args), False, False)]
