"""Publish the original format 7 export of one reviewed saved Itinerary."""

from hashlib import sha256
from math import isfinite
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from typing import Literal

from pydantic import Field, StrictStr, model_validator

from . import native_execution
from .current_archive import course_factories, writer
from .current_archive.bundle_tools import Source
from .current_archive.infrastructure_ivt import tunnel
from .current_archive.infrastructure_railml import MAX_MEMBER_BYTES
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.native_topology_description import station_sign
from .current_archive.native_transrapid_format7 import MAX_SOURCE_BYTES, inspect_transrapid_format7
from .current_archive.project_workflow.relocation import relocate_destination_catalog
from .current_archive.station_exchange import read_catalog
from .current_archive.tools import Input
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .runtime_throat_tools import _archive_path, _digest, _load_bridge
from .runtime_treno_network_tools import CATALOG_SUFFIXES, _catalog_manifest, _rebind


CatalogFamily = Literal['dest', 'depot', 'trains', 'courses', 'stations', 'timetable']


class NativeTransrapidExport(Input):
    source_archive: str = Field(min_length=1, max_length=240)
    source_sha256: str = Field(pattern=r'^[a-f0-9]{64}$')
    itinerary: StrictStr = Field(min_length=1, max_length=120, pattern=r'^[ -~]+$')
    target_path: str = Field(min_length=1, max_length=240)
    allow_native_launch: Literal[True]
    catalogs: dict[CatalogFamily, Source] | None = Field(default=None, min_length=6, max_length=6)
    companion_worksheets: list[Source] = Field(default_factory=list, max_length=63)

    @model_validator(mode='before')
    @classmethod
    def authorize_launch(cls, values):
        if isinstance(values, dict) and values.get('allow_native_launch') is not True:
            raise ValueError('Explicitly set allow_native_launch=true')
        return values


def _need(condition, message):
    if not condition:
        raise ValueError(message)


def _local_file(value, suffix):
    path = Path(value)
    _need(path.is_absolute() and len(path.drive) == 2 and path.drive[1] == ':' and ':' not in value[2:]
          and '..' not in path.parts and all(32 <= ord(char) <= 126 for char in value)
          and path.suffix.casefold() == suffix and plain_path(path), f'Use a local absolute ASCII {suffix} path')
    return path


def _bound_read(path, digest, limit):
    _need(path.is_file() and plain_path(path), f'Missing or redirected source: {path.name}')
    with path.open('rb') as stream:
        raw = stream.read(limit + 1)
    _need(0 < len(raw) <= limit and sha256(raw).hexdigest() == digest,
          f'Unexpected file size or SHA-256: {path.name}')
    return raw


def _catalogs(bindings):
    if bindings is None:
        return {}
    banks = {}
    for family, suffix in CATALOG_SUFFIXES.items():
        binding = bindings[family]
        path = _local_file(binding.path, suffix)
        banks[family] = (path, _bound_read(path, binding.sha256, MAX_MEMBER_BYTES))
    return banks


def _kilometre(end):
    value = end.contents[14].value
    _need(isfinite(value), 'Exported End requires finite saved kilometration')
    return None if value == -99999.0 else value


def _speeds(edge, forward):
    slots = course_factories.dictionary(edge.contents[16].value)
    first = slots.get('0')
    _need(first is not None, 'Selected Itinerary Edge needs an explicitly saved first speed class')
    up, down = first.contents[1].value, first.contents[2].value
    return (up, down) if forward else (down, up)


def _read_companions(source, args):
    companions = []
    names = {source.stem.casefold()}
    for binding in args.companion_worksheets:
        path = _archive_path(binding.path)
        _need(path.parent == source.parent and path.stem.casefold() not in names,
              'Use distinct worksheet basenames in the owner worksheet directory')
        companions.append((path, _bound_read(path, binding.sha256, MAX_MEMBER_BYTES)))
        names.add(path.stem.casefold())
    return companions


def _itinerary_profile(source, blob, args, banks, companions=()):
    worksheets = [*companions, (source, blob)]
    project = EditableItineraryProject(
        {path.stem: raw for path, raw in worksheets},
        document_paths={path.stem: path.as_posix() for path, _ in worksheets},
        expected_hashes={source.stem: args.source_sha256,
                         **{path.stem: sha256(raw).hexdigest() for path, raw in companions}},
        complete_document_set=True,
        allow_stock_unbound_connectors=True,
    )
    if companions:
        _need(bool(banks), 'Multi-worksheet Transrapid export requires all six bound catalog copies')
        project.check_dest_catalog(banks['dest'][1])
    matches = [itinerary for itinerary in project.dests if writer.string(itinerary.contents[1].value) == args.itinerary]
    _need(len(matches) == 1, 'Select one exact saved Itinerary from the bound worksheet')
    nodes, refs = project.dest_view(matches[0])
    _need(2 <= len(nodes) <= 1000 and nodes[0][0] == source.stem,
          'Transrapid export requires a physical Itinerary owned by the source worksheet with at most 999 edges')
    station_names = ({sign: record['name'] for sign, record in read_catalog(banks['stations'][1])[3].items()}
                     if banks else None)
    spans = []
    edge_ids = []
    for start, stop in zip(nodes, nodes[1:]):
        _, edge_id = edge_key = project.edge_between(start, stop)
        edge = project.model(edge_key)
        forward = edge.contents[7].value is project.model(project.actual_related(start))
        direction = 1 if forward else -1
        track, length, radius, grade, _, _ = edge.contents[9].values
        _need(length > 0 and isfinite(radius) and isfinite(grade), 'Export requires positive lengths and finite edge profiles')
        up, down = _speeds(edge, forward)
        spans.append((length, up, down, direction * grade, direction * radius, track))
        edge_ids.append(edge_id)

    rows = []
    movement = []
    indices = {path.stem: index for index, (path, _) in enumerate(worksheets)}
    position = 0
    for index, key in enumerate(nodes):
        terminal = index == len(spans)
        current = spans[index - 1 if terminal else index]
        previous = spans[max(0, index - 1)]
        edge_length, up, down, grade, radius, track = current
        related_key = project.actual_related(key)
        _need(related_key is not None, 'Itinerary ends require an actual related End')
        end, related = project.model(key), project.model(related_key)
        sign = station_sign(end) if end.contents[20].value == 2 else ''
        rows.append({
            'position_m': position, 'vertex_name_up': writer.string(end.contents[18].value),
            'vertex_name_down': writer.string(related.contents[18].value),
            'kilometre_up': _kilometre(end), 'kilometre_down': _kilometre(related),
            'speed_up_kmh': down if terminal else up, 'speed_down_kmh': previous[2],
            'gradient_per_mille': -grade if terminal else grade,
            'radius_m': (-radius if terminal else radius) if radius else None, 'track_type': track,
            'signal_up': end.contents[11].value is not None, 'signal_down': related.contents[11].value is not None,
            'station_sign': sign, 'station_name': (station_names.get(sign) or sign) if station_names is not None else None,
        })
        movement.append([indices[key[0]], key[1], indices[related_key[0]], related_key[1],
                         -1 if terminal else edge_ids[index]])
        if not terminal:
            position += edge_length
    _need(position <= 10_000_000, 'Transrapid export distance exceeds the native reviewed limit')
    return rows, [{'document': name, **path} for name, path in refs], movement


def _same_numeric(actual, expected, tolerance):
    return (actual is None if expected is None else actual is not None and abs(actual - expected) <= tolerance)


def _readback(raw, name, expected):
    report = inspect_transrapid_format7(raw)
    _need(report['stock_format_header_present'] and report['itinerary_label'] == name
          and len(report['rows']) == len(expected), 'Original format or Itinerary identity/row count differs')
    exact = ('position_m', 'vertex_name_up', 'vertex_name_down', 'speed_up_kmh', 'speed_down_kmh')
    physical = {'kilometre_up': 0.0005001, 'kilometre_down': 0.0005001,
                'gradient_per_mille': 0.0050001, 'radius_m': 0.5000001}
    for row, wanted in zip(report['rows'], expected, strict=True):
        _need(all(row[key] == wanted[key] for key in exact)
              and all(_same_numeric(row[key], wanted[key], tol) for key, tol in physical.items()),
              f"Original Transrapid position, name or edge profile differs at line {row['line']}")
        _need(bool(row['signal_up_text']) == wanted['signal_up'] and bool(row['signal_down_text']) == wanted['signal_down'],
              f"Original Transrapid directional signal fields differ at line {row['line']}")
        _need(bool(row['station_name_text']) == bool(wanted['station_sign'])
              and (wanted['station_name'] is None or row['station_name_text'] == wanted['station_name']),
              f"Original Transrapid station field differs at line {row['line']}")
        track = wanted['track_type']
        if track in (1, 2, 3, 4, 5) or track >= 10000:
            _need(tunnel(row['tunnel_type_text']) == track,
                  f"Original Transrapid tunnel field differs at line {row['line']}")
    return report


def _export(root, args, source, target, blob, banks, expected, companions, movement):
    if sys.platform != 'win32':
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Original Transrapid export requires Windows')
    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher, stock = bridge_root / 'out/ot-runtime-bridge.exe', root / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Build the local bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')
    with native_execution.native_lock(), TemporaryDirectory(prefix='ot-transrapid-', dir=target.parent) as temp:
        stage = Path(temp)
        worksheet, generated = stage / source.name, stage / 'Transrapid.txt'
        worksheets = [*companions, (source, blob)]
        staged_banks = dict(banks)
        if companions:
            path, raw = staged_banks['dest']
            relocated, _ = relocate_destination_catalog(
                raw, source=source.parent.as_posix(), target=stage.as_posix(),
                documents=[item.name for item, _ in worksheets],
            )
            staged_banks['dest'] = path, relocated
        files = {stage / path.name: data for path, data in [*worksheets, *staged_banks.values()]}
        _need(all(len(str(path)) <= 240 and plain_path(path) for path in (*files, generated)),
              'Use a shorter, nonredirected destination for original Transrapid staging')
        for path, data in files.items():
            with path.open('xb') as stream:
                stream.write(data)
        try:
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                if banks:
                    _rebind(client, stage, _catalog_manifest(stage, staged_banks))
                bindings = [{'doc_handle': client.open_document(stage / path.name, open_without_images=False)['doc_handle'],
                             'source_sha256': sha256(data).hexdigest()} for path, data in worksheets]
                handle = bindings[-1]['doc_handle']
                adopted = client.adopt_open_worksheet(worksheet, args.source_sha256, require_dirty=False)
                _need(adopted.get('doc_handle') == handle and adopted.get('dirty') is False,
                      'The original did not adopt the clean isolated worksheet')
                parameters = {
                    'doc_handle': handle, 'source_sha256': args.source_sha256, 'target_path': str(generated),
                    'itinerary': args.itinerary, 'reviewed': True,
                }
                if companions:
                    parameters['worksheet_dependencies'] = {'documents': bindings, 'movement': movement}
                native = client.call('native_transrapid_stock_export', parameters)
                if (native.get('status') != 'saved' or native.get('itinerary') != args.itinerary or
                        native.get('native_panel_response_verified') is not True or native.get('panel_hook_restored') is not True):
                    raise APIError('NATIVE_TRANSRAPID_EXPORT_UNVERIFIED', 'The original itinerary or export dialog did not verify', native)
                if companions and (native.get('document_count') != len(worksheets) or
                                   native.get('itinerary_edge_count') != len(movement) - 1 or
                                   native.get('documents_preserved') is not True or
                                   native.get('movement_verified') is not True):
                    raise APIError('NATIVE_TRANSRAPID_EXPORT_UNVERIFIED', 'The original worksheet set or movement differs from preflight', native)
        except bridge.BridgeError as exc:
            raise APIError(exc.code, str(exc)) from exc

        _need(not native_execution.process_is_open(), 'An original process is still open after Transrapid export')
        output = _bound_read(generated, native.get('output_sha256'), MAX_SOURCE_BYTES)
        report = _readback(output, args.itinerary, expected)
        _need(plain_path(source) and _digest(source) == args.source_sha256
              and all(plain_path(path) and _digest(path) == binding.sha256
                      for (path, _), binding in zip(companions, args.companion_worksheets, strict=True))
              and all(plain_path(path) and _digest(path) == args.catalogs[family].sha256
                      for family, (path, _) in banks.items())
              and all(plain_path(path) and _digest(path) == sha256(data).hexdigest() for path, data in files.items())
              and plain_path(target) and _digest(generated) == native['output_sha256'],
              'Transrapid source, staged dependencies or export changed during verification')
        # On Windows, renaming within the target directory publishes the complete file without replacing a concurrent output.
        generated.rename(target)
    return report, native


def export_native_transrapid(root, args):
    require_authorization(root)
    try:
        source, target = _archive_path(args.source_archive), _local_file(args.target_path, '.txt')
        _need(target.parent.is_dir() and not target.exists(), 'Choose a new .txt file in an existing output directory')
        blob = _bound_read(source, args.source_sha256, MAX_MEMBER_BYTES)
        banks = _catalogs(args.catalogs)
        companions = _read_companions(source, args)
        expected, paths, movement = _itinerary_profile(source, blob, args, banks, companions)
        report, native = _export(root, args, source, target, blob, banks, expected, companions, movement)
    except (OSError, ValueError, TypeError, LookupError) as exc:
        raise APIError('NATIVE_TRANSRAPID_EXPORT_UNVERIFIED', str(exc)[:650], {'published': False}) from exc
    return {**report, 'source_archive': str(source), 'source_sha256': args.source_sha256,
            'bound_catalog_sha256': {family: binding.sha256 for family, binding in (args.catalogs or {}).items()},
            'target_path': str(target), 'output_sha256': native['output_sha256'], 'itinerary': args.itinerary,
            'bound_companion_worksheets': [binding.model_dump() for binding in args.companion_worksheets],
            'saved_path_references': paths, 'published': True, 'native_application_started': True,
            'original_sources_unchanged': True, 'native_export_receipt': native,
            'format7_readback_verified': True}


def tool_definitions(root):
    return [('opentrack_export_native_transrapid_format7',
             'Export the exact Itinerary of a SHA-bound saved worksheet through original Transrapid format 7, '
             'then publish a fresh 13-column .txt file after cold format and profile verification.',
             NativeTransrapidExport, lambda args: export_native_transrapid(root, args), False, False)]
