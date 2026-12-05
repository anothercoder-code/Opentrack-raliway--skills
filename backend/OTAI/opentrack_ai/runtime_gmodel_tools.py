"""Open and export original worksheet GModel with independent archive checks."""

from collections import Counter
from hashlib import sha256
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from typing import Literal

from pydantic import BaseModel, ConfigDict, Field

from .current_archive import catalogs, route_factory, writer
from .current_archive.infrastructure_railml import archive_list, finite, gmodel_graph
from .current_archive.native_archive_readback import native_graph_fingerprint
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .native_execution import read_bounded
from .runtime_throat_tools import _archive_path, _digest, _load_bridge


class NativeGModelExport(BaseModel):
    model_config = ConfigDict(extra='forbid', allow_inf_nan=False)

    source_archive: str = Field(min_length=1, max_length=240)
    source_sha256: str = Field(pattern=r'^[a-f0-9]{64}$')
    output_plist: str = Field(min_length=1, max_length=240)
    allow_native_launch: Literal[True]


class NativeGModelImport(BaseModel):
    model_config = ConfigDict(extra='forbid', allow_inf_nan=False)

    source_gmodel: str = Field(min_length=1, max_length=240)
    source_sha256: str = Field(pattern=r'^[a-f0-9]{64}$')
    output_archive: str = Field(min_length=1, max_length=240)
    allow_native_launch: Literal[True]


def _output_path(value):
    path = Path(value)
    if (not path.is_absolute() or len(path.drive) != 2 or path.drive[1] != ':' or
            '..' in path.parts or ':' in value[2:] or path.suffix.casefold() != '.plist' or
            any(not 32 <= ord(char) <= 126 for char in value) or not plain_path(path) or
            not path.parent.is_dir() or path.exists()):
        raise APIError('NATIVE_GMODEL_TARGET', 'Select a fresh local absolute ASCII .plist output')
    return path


def _readback(raw, snapshot):
    model, _, graphics = gmodel_graph(raw)
    categories = Counter(item['isa'] for item in graphics.values())
    aliases = {name: {} for name in ('ends', 'edges', 'elements')}
    for key, row in graphics.items():
        collection = {'OTEndModel': 'ends', 'OTConnModel': 'ends', 'OTEdgeModel': 'edges',
                      'OTElement': 'elements'}.get(row['isa'])
        if collection is None:
            continue
        index = int(row['identification'])
        if index < 0 or index in aliases[collection]:
            raise ValueError('Duplicate or invalid primary GModel graphic ID')
        aliases[collection][index] = key
    for name, index in aliases.items():
        if index.keys() != {row['id'] for row in snapshot[name]}:
            raise ValueError(f'Original GModel {name} do not match live graphic IDs')
    end_ids = {key: end for end, key in aliases['ends'].items()}
    for live in snapshot['edges']:
        edge = graphics[aliases['edges'][live['id']]]
        ends = (end_ids.get(edge.get('end1')), end_ids.get(edge.get('end2')))
        if ends != (live['end1_id'], live['end2_id']) or finite(edge.get('length'), 'GModel length') != live['length']:
            raise ValueError('Original GModel edge endpoints or length differ from the selected native graph')
    for live in snapshot['elements']:
        element = graphics[aliases['elements'][live['id']]]
        saved_ends = [end_ids.get(key) for key in archive_list(model, element.get('ends'))]
        if None in saved_ends or sorted(saved_ends) != sorted(live['end_ids']):
            raise ValueError('Original GModel safety-element membership differs from live data')
    return {'object_counts': dict(sorted(categories.items())),
            'ends': len(end_ids), 'edges': len(aliases['edges']), 'elements': len(aliases['elements'])}


def _export(root, args):
    if sys.platform != 'win32':
        raise APIError('NATIVE_GMODEL_UNAVAILABLE', 'Original GModel export requires Windows')
    source = _archive_path(args.source_archive)
    output = _output_path(args.output_plist)
    if not source.is_file() or _digest(source) != args.source_sha256:
        raise APIError('SOURCE_HASH_MISMATCH', 'The original worksheet differs from its bound SHA-256')
    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher = bridge_root / 'out/ot-runtime-bridge.exe'
    stock = root / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('NATIVE_GMODEL_UNAVAILABLE', 'Build the local bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')
    try:
        with TemporaryDirectory(prefix='gmodel-', dir=output.parent) as temporary:
            staged = Path(temporary) / output.name
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                client.open_document(source, open_without_images=False)
                binding = client.adopt_open_worksheet(source, args.source_sha256, require_dirty=False)
                snapshot = client.snapshot_graph(binding['doc_handle'])
                receipt = client.checkpoint_open_worksheet(
                    binding['doc_handle'], staged, args.source_sha256, archive_format='gmodel')
                if receipt['archive_format'] != 'gmodel' or receipt['dirty'] != binding['dirty']:
                    raise ValueError('The original exporter returned an unexpected archive format or dirty state')
            proof = _readback(staged.read_bytes(), snapshot)
            if _digest(staged) != receipt['live_sha256'] or _digest(source) != args.source_sha256:
                raise ValueError('An original export or input changed during cold verification')
            staged.rename(output)
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc)) from exc
    except (OSError, ValueError, TypeError, LookupError) as exc:
        # Original GModel may embed original registration data. Don't return raw values or parser snippets.
        raise APIError('NATIVE_GMODEL_EXPORT', 'Original GModel save, graph readback or publication did not complete') from exc
    return {**proof, 'original_gmodel_export': True, 'cold_gmodel_verified': True,
            'source_sha256': args.source_sha256, 'output_sha256': receipt['live_sha256'],
            'output_plist': str(output)}


def _source_gmodel(value):
    path = Path(value)
    if (not path.is_absolute() or len(path.drive) != 2 or path.drive[1] != ':' or
            '..' in path.parts or ':' in value[2:] or
            path.suffix.casefold() not in {'.plist', '.opentrackgmodel'} or
            any(not 32 <= ord(char) <= 126 for char in value) or
            not plain_path(path) or not path.is_file()):
        raise APIError('NATIVE_GMODEL_SOURCE', 'Use an existing local absolute ASCII original GModel file')
    return path


def _snapshot_by_id(snapshot):
    return {name: {row['id']: row for row in snapshot[name]}
            for name in ('ends', 'edges', 'elements')}


def _matches_gmodel_reopen(saved_root, reopened_root, gmodel_document, gmodel_graphics):
    """Verify disposable decoded checkpoints, allowing stock defaults for omitted GModel fields."""
    if writer.fingerprint(saved_root) == writer.fingerprint(reopened_root):
        return True
    _, saved_models = route_factory.document(saved_root)
    _, reopened_models = route_factory.document(reopened_root)
    defaulted = False
    # OTDocument v4 writes its NSPrintInfo paper width/height in the float pair at slot 16.
    saved_paper, reopened_paper = saved_root.contents[16], reopened_root.contents[16]
    if (not {'aPaperSizeWidth', 'aPaperSizeHeight'} & gmodel_document.keys()
            and saved_paper.encodings == reopened_paper.encodings == [b'f', b'f']
            and saved_paper.values == [0.0, 0.0] and reopened_paper.values == [595.0, 842.0]):
        saved_paper.values[:] = reopened_paper.values
        defaulted = True
    for row in gmodel_graphics.values():
        if row['isa'] != 'OTEdgeModel' or 'crossSectionTunnel_m2' in row:
            continue
        ident = int(row['identification'])
        saved_edge = route_factory.layout(saved_models[ident], 'OTEdgeModel', 3, route_factory.EDGE, graphic=True)
        reopened_edge = route_factory.layout(reopened_models[ident], 'OTEdgeModel', 3, route_factory.EDGE, graphic=True)
        # Stock initWithCoder: at 0x4bd360 sets tunnel cross-section to 40 m².
        saved_section = saved_edge.contents[10].values
        reopened_section = reopened_edge.contents[10].values
        if saved_section[1] == 0.0 and reopened_section[1] == 40.0:
            saved_section[1] = reopened_section[1]
            defaulted = True
    return defaulted and native_graph_fingerprint(saved_root) == native_graph_fingerprint(reopened_root)


def _import(root, args):
    if sys.platform != 'win32':
        raise APIError('NATIVE_GMODEL_UNAVAILABLE', 'Original GModel import requires Windows')
    require_authorization(root)
    source = _source_gmodel(args.source_gmodel)
    output = _archive_path(args.output_archive)
    if (output.exists() or not output.parent.is_dir() or
            output.stem.casefold() != source.stem.casefold()):
        raise APIError('NATIVE_GMODEL_TARGET', 'Use a fresh .opentrack with the same name stem as the reviewed GModel')
    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher, stock = bridge_root / 'out/ot-runtime-bridge.exe', root / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('NATIVE_GMODEL_UNAVAILABLE', 'Build the local bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')
    max_size = 64 * 1024 * 1024
    try:
        raw = read_bounded(source, max_size)
        if sha256(raw).hexdigest() != args.source_sha256:
            raise APIError('SOURCE_HASH_MISMATCH', 'The original GModel differs from the reviewed SHA-256')
        _, gmodel_document, gmodel_graphics = gmodel_graph(raw)
        with TemporaryDirectory(prefix='gmodel-import-', dir=output.parent) as temporary:
            stage = Path(temporary)
            staged_source = stage / source.name
            staged_archive = stage / output.name
            reopened_archive = stage / ('reopened-' + output.name)
            with staged_source.open('xb') as stream:
                stream.write(raw)

            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                document = client.open_gmodel_document(staged_source, args.source_sha256)
                if document['dirty']:
                    raise ValueError('The original loader reported a repaired or modified worksheet')
                handle = document['doc_handle']
                original = client.snapshot_graph(handle)
                proof = _readback(raw, original)
                if bridge.verify_snapshot_invariants(original):
                    raise ValueError('The original GModel produced an inconsistent graph')
                initial = client.checkpoint_open_worksheet(handle, staged_archive, args.source_sha256)

            saved_digest = _digest(staged_archive)
            if saved_digest != initial['live_sha256'] or initial['archive_format'] != 'typedstream' or initial['dirty']:
                raise ValueError('The original typedstream checkpoint differs from its receipt')
            saved_root, _ = writer.load_next_compatible(read_bounded(staged_archive, max_size))
            types = Counter(writer.kind(graphic) for graphic in catalogs.array(saved_root.contents[2].value))
            if dict(types) != proof['object_counts']:
                raise ValueError('The original GModel and typedstream graphic class inventories differ')
            cold = bridge.verify_saved_archive_against_snapshot(staged_archive, original)
            if not cold.passed:
                raise ValueError('The saved typedstream topology differs from the loaded original')

            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                client.open_document(staged_archive, open_without_images=False)
                binding = client.adopt_open_worksheet(staged_archive, saved_digest, require_dirty=False)
                if binding['dirty']:
                    raise ValueError('The original reported repairs during typedstream reopen')
                handle = binding['doc_handle']
                if _snapshot_by_id(client.snapshot_graph(handle)) != _snapshot_by_id(original):
                    raise ValueError('The second original process loaded a different topology')
                reopened = client.checkpoint_open_worksheet(handle, reopened_archive, saved_digest)

            reopened_root, _ = writer.load_next_compatible(read_bounded(reopened_archive, max_size))
            if (reopened['live_sha256'] != _digest(reopened_archive) or reopened['archive_format'] != 'typedstream' or
                    reopened['dirty'] or not _matches_gmodel_reopen(saved_root, reopened_root, gmodel_document, gmodel_graphics)):
                raise ValueError('The reopened original changed the worksheet contents or references')
            if (_digest(source) != args.source_sha256 or _digest(staged_archive) != saved_digest or
                    not plain_path(output) or output.exists()):
                raise ValueError('An original input or the publication destination changed')
            staged_archive.rename(output)
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc)) from exc
    except (OSError, ValueError, TypeError, LookupError) as exc:
        # GModel can carry registration metadata. Keep parse and readback errors local.
        raise APIError('NATIVE_GMODEL_IMPORT', 'The original GModel did not complete native open, preservation checks and publication') from exc

    return {**proof, 'original_gmodel_opened': True, 'cold_archive_verified': True,
            'fresh_native_reopen_verified': True, 'source_sha256': args.source_sha256,
            'output_sha256': saved_digest, 'output_archive': str(output)}


def tool_definitions(root):
    return [
        ('opentrack_export_native_gmodel_worksheet',
         'Use stock GMArchiver to export one exact worksheet to a fresh local GModel .plist, then verify primary IDs and relationships.',
         NativeGModelExport, lambda args: _export(root, args), False, False),
        ('opentrack_import_native_gmodel_worksheet',
         'Open one reviewed native GModel, save a fresh typedstream worksheet and verify a second original process reloads it.',
         NativeGModelImport, lambda args: _import(root, args), False, False),
    ]
