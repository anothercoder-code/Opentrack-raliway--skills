"""Bind, save and verify the original InfraAtlas one-hop worksheet operation."""

from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from ..errors import APIError
from ..license_authorization import plain_path
from ..native_execution import native_lock, process_is_open
from ..runtime_throat_tools import _archive_path, _load_bridge
from . import route_factory, writer
from .finite_itinerary_workflow import FiniteItineraryProject
from .infraatlas_exchange import (
    MAIN_SIGNALS, _bind_records, _end_id, _mapped_aspects, _release_boundaries, _require, _saved_aspects,
    _select_signal, _signal_name, _verify_protected_worksheet, _verify_signal, _vertex_name, inspect_exchange,
)
from .multi_document.core import ident, ref
from .project_candidate_publication import publish_candidate
from .tools import sha


_MAX_ROUTE_ENDS = 512
_MAX_CROSS_ENDS = 4096
_MAX_SEARCH_STATES = 32768


@dataclass(frozen=True)
class PlannedRoute:
    row: dict
    ends: tuple
    connector: tuple | None
    receiving: tuple | None
    split: int
    release: tuple | None

    @property
    def key(self):
        return self.ends[0], self.row['native_route_name']

    def request(self, indexes):
        start, name = self.key
        result = {'start_end_id': start[1], 'route_name': name, 'last_end_id': self.ends[-1][1]}
        if self.connector is not None:
            result.update(source_connector_id=self.connector[1], receiving_connector_id=self.receiving[1],
                          end_keys=[[indexes[doc], end_id] for doc, end_id in self.ends])
        return result


def _project(paths, blobs):
    return FiniteItineraryProject(
        blobs, document_paths={name: path.as_posix() for name, path in paths.items()},
        expected_hashes={name: sha(raw) for name, raw in blobs.items()}, complete_document_set=True,
        allow_stock_unbound_connectors=True, allow_canonical_internal_connectors=True,
    )


def _is_main(end):
    signal = end.contents[11].value
    return signal is not None and signal.contents[8].values[0] in MAIN_SIGNALS


def _switches_match(project, ends, names):
    switches = []
    for key in ends:
        pair = [project.model(part) for part in (key, project.related(key))]
        if any(end.contents[9].value is not None and end.contents[10].value is not None for end in pair):
            switches.append(pair)
    return len(switches) == len(names) and all(
        any(name in _vertex_name(end) for end in pair) for name, pair in zip(names, switches, strict=True))


def _ordered_ends(project, start, last, names):
    _require(start != last and _is_main(project.model(start)), 'An InfraAtlas Route needs a distinct main Signal start')
    stack = [(start,)]
    selected = None
    explored = 0
    while stack:
        chain = stack.pop()
        explored += 1
        _require(explored <= _MAX_SEARCH_STATES, 'InfraAtlas Route has too many possible directed movements')
        current = chain[-1]
        if current == last:
            if _switches_match(project, chain, names):
                _require(selected is None, 'InfraAtlas Route does not select a unique ordered movement')
                selected = chain
            continue
        if current != start and _is_main(project.model(current)):
            continue
        outgoing = project.actual_related(current)
        if outgoing is None or (outgoing[0] != current[0] and (current[0] != start[0] or outgoing[0] != last[0])):
            continue
        half = project.model(outgoing)
        for slot in (9, 10):
            edge = half.contents[slot].value
            if edge is None:
                continue
            left, right = (edge.contents[i].value for i in (7, 8))
            next_end = right if left is half else left
            following = project.key(next_end)
            if following in chain or writer.kind(next_end) != 'OTEndModel':
                continue
            _require(len(chain) < _MAX_ROUTE_ENDS, 'InfraAtlas Route exceeds the bounded native End sequence')
            project.edge_between(current, following)
            stack.append((*chain, following))
    _require(selected is not None, 'No exact InfraAtlas Route with the requested switches and at most one connector hop')
    return selected


def _owner_routes(end):
    value = end.contents[15].value
    return route_factory.wrapper(value, 'OTRouteList') if value is not None else []


def _plan(project, owner, exchange):
    local_signals, remote_signals = defaultdict(list), defaultdict(list)
    local_buffers, remote_buffers = [], []
    for doc, models in project.models.items():
        names = local_signals if doc == owner else remote_signals
        buffers = local_buffers if doc == owner else remote_buffers
        for model in models:
            if writer.kind(model) == 'OTSignalModel':
                names[_signal_name(model)].append(model)
            elif writer.kind(model) == 'OTEndModel':
                paired = project.model(project.related(project.key(model)))
                if route_factory.physical_buffer(model, paired):
                    buffers.append(model)
    signals, _, mapping, _ = _bind_records({'signals': exchange['signals'], 'routes': []}, local_signals, [], {})
    plans, used = {}, set()
    counts = Counter()
    for row in exchange['routes']:
        signal = _select_signal(local_signals, row['start_signal_name'])
        start = project.key(signal.contents[7].value)
        destination = row['end_signal_or_buffer_stop_name']
        # Stock tries the importing document before looking for a remote signal.
        target_signals = local_signals.get(destination) or remote_signals.get(destination)
        if target_signals:
            _require(len(target_signals) == 1, f'Expected one exact target signal named {destination!r}')
            terminal = target_signals[0].contents[7].value
            _require(_is_main(terminal), 'An InfraAtlas Route signal destination must be a main Signal')
        else:
            # Stock only looks for a remote buffer stop when the importing worksheet has no match.
            matches = [end for end in local_buffers if destination in _vertex_name(end)]
            if not matches:
                matches = [end for end in remote_buffers if destination in _vertex_name(end)]
            _require(len(matches) == 1, f'Expected one exact signal or named buffer stop for {destination!r}')
            terminal = matches[0]
        last = project.key(terminal)
        ends = _ordered_ends(project, start, last, row['switch_names'])
        split = next((index for index, key in enumerate(ends) if key[0] != owner), len(ends))
        connector = receiving = None
        if split < len(ends):
            _require(len(ends) >= 3, 'A saved cross-worksheet InfraAtlas Route needs at least three direction Ends')
            connector = project.related(ends[split - 1])
            receiving = project.block_end(connector)
            _require(receiving is not None and receiving[0] == last[0] and project.block_end(receiving) == connector,
                     'InfraAtlas Route requires reciprocal exact source and receiving Connectors')
        releases = None
        if row['train_detector_names']:
            route_ends = []
            for key in ends:
                related = project.actual_related(key)
                route_ends.append((key, project.model(key), project.model(related) if related is not None else None))
            releases = tuple(_release_boundaries(route_ends, row['train_detector_names']))
        plan = PlannedRoute(row, ends, connector, receiving, split, releases)
        name = row['native_route_name']
        for route_owner in (start,) if receiving is None else (start, receiving):
            key = route_owner, name
            _require(key not in used and all(ident(route)[0] != name for route in _owner_routes(project.model(route_owner))),
                     f'Route name already exists at a source or receiving End {key!r}')
            used.add(key)
        counts[start] += 1
        plans[plan.key] = plan
        if mapping is None:
            mapping = _end_id(signal)
    for start, count in counts.items():
        previous = project.model(start).contents[19].value
        _require(-1 <= previous <= 2147483647 - count, 'InfraAtlas source End has no supported fresh Route IDs')
    cross_ends = sum(len(plan.ends) for plan in plans.values() if plan.connector is not None)
    _require(0 < cross_ends <= _MAX_CROSS_ENDS,
             'A companion worksheet import needs at least one cross-worksheet Route and at most 4096 cross-worksheet Ends')
    codes = sorted({code for row in (*exchange['signals'], *exchange['routes']) for code in row['aspect_codes']})
    _require(len(plans) <= 512 and len(codes) <= 512, 'Use at most 512 Routes and distinct aspect strings')
    _require(all(0 < len(value.encode('utf-8')) <= 256 for value in (*codes, *(key[1] for key in plans))),
             'Use native Route names and aspect strings within 256 UTF-8 bytes')
    return plans, signals, mapping, codes


def _restore_protected_graph(before, after, added, signals, owner, plans):
    increments = Counter(plan.ends[0] for plan in plans.values())
    added_by_doc = defaultdict(dict)
    for (doc, owner_id), new_items in added.items():
        added_by_doc[doc][owner_id] = new_items
    for doc, original in before.roots.items():
        if before.blobs[doc] != after.blobs[doc]:
            doc_added = added_by_doc[doc]
            try:
                _verify_protected_worksheet(original, after.roots[doc], before.byid[doc], after.byid[doc],
                                            added=doc_added, signals=signals if doc == owner else (),
                                            increments={owner_id: increments[doc, owner_id] for owner_id in doc_added})
            except ValueError as exc:
                raise ValueError(f'{doc}: {exc}') from exc


def _verify_saved(before, after, owner, plans, signals, codes, live, source_sha):
    indexes = {doc: index for index, doc in enumerate(before.roots)}
    _require(live['source_sha256'] == source_sha and set(live['aspect_codes']) == set(codes),
             'Native InfraAtlas receipt source or aspect mapping differs')
    receipts = {((owner, row['start_end_id']), row['route_name']): row for row in live['routes']}
    _require(list(receipts) == list(plans) and len(receipts) == len(live['routes']),
             'Native InfraAtlas Route receipt does not match the ordered requested Routes')
    added, verified = defaultdict(set), []
    offsets = Counter()
    for key, plan in plans.items():
        start, name = key
        result = receipts[key]
        offsets[start] += 1
        expected_id = before.model(start).contents[19].value + offsets[start]
        _require(result['array_id'] == expected_id and result['last_end_id'] == plan.ends[-1][1],
                 'Native InfraAtlas Route ID or terminal differs from the exact intent')
        route = after.owned(start, 'OTRoute', (name, expected_id, start[1]))
        _require(tuple(after.route_view(route)) == plan.ends, 'Saved InfraAtlas Route differs from the ordered movement')
        main_ends = tuple(after.key(end) for end in writer.elements(route.contents[0].value))
        _require(main_ends == plan.ends[:plan.split], 'Saved InfraAtlas source fragment has foreign or missing Ends')
        added[start].add(id(route))
        aspects = _saved_aspects(route.contents[4].value, route)
        if plan.row['aspect_codes']:
            _require(set(aspects) == _mapped_aspects(plan.row['aspect_codes'], live['aspect_codes']),
                     'Saved InfraAtlas Route indications differ from the original aspect conversion')
        release_keys = tuple(after.key(end) for end in writer.elements(route.contents[12].values[0]))
        if plan.release is not None:
            _require(release_keys == tuple(key for key in plan.release if key[0] == owner),
                     'Saved InfraAtlas release boundaries differ from the local XML detector boundaries')
        details = {'selector': ref(route), 'end_ids': [key[1] for key in main_ends],
                   'end_keys': [list(key) for key in plan.ends],
                   'release_group_end_ids': [key[1] for key in release_keys], 'native_aspect_codes': aspects}
        if plan.receiving is not None:
            expected = plan.request(indexes)
            _require(all(result[field] == expected[field] for field in ('source_connector_id', 'receiving_connector_id', 'end_keys'))
                     and result['continuation_index'] == route.contents[5].values[4] == plan.split,
                     'Native InfraAtlas continuation receipt differs from the persisted split')
            fragment = after.owned(plan.receiving, 'OTRoute', (name, expected_id, start[1]))
            _require(tuple(after.route_view(fragment)) == plan.ends[plan.split:] and fragment.contents[5].values[4] == -1,
                     'Receiving InfraAtlas connector does not own the exact final Route fragment')
            _require(not writer.elements(fragment.contents[12].values[0]) and
                     not _saved_aspects(fragment.contents[4].value, fragment),
                     'Native receiving Route fragment has unexpected releases or signal aspects')
            added[plan.receiving].add(id(fragment))
            details.update(source_connector=list(plan.connector), receiving_connector=list(plan.receiving),
                           continuation_index=plan.split, receiving_selector=ref(fragment),
                           release_boundaries_outside_saved_source=[list(key) for key in plan.release or () if key[0] != owner])
        else:
            _require(route.contents[5].values[4] == -1, 'Local InfraAtlas Route unexpectedly acquired a continuation')
        verified.append(details)
    verified_signals = []
    for signal_id, (row, old) in signals.items():
        restored = after.model((owner, signal_id))
        fields = _verify_signal(restored, row, old, live['aspect_codes'])
        verified_signals.append({'id': signal_id, 'name': row['name'], **fields})
    _restore_protected_graph(before, after, added, signals, owner, plans)
    return {'routes': verified, 'signals': verified_signals}


def _open_project(client, paths, owner):
    handles = {}
    # Keep the owner current while every exact-basename companion is loaded.
    for doc in (*[doc for doc in paths if doc != owner], owner):
        handles[doc] = client.open_document(paths[doc], open_without_images=False)['doc_handle']
    return handles


def _snapshots(client, handles):
    return {doc: client.snapshot_graph(handle) for doc, handle in handles.items()}


def _record_reopened(before, after):
    for doc, snapshot in before.items():
        for collection in ('ends', 'edges', 'elements'):
            _require({row['id']: row for row in snapshot[collection]} ==
                     {row['id']: row for row in after[doc][collection]},
                     f'Fresh original reopen disagrees with InfraAtlas snapshot for {doc!r} ({collection})')


def import_cross_documents(tools, args, xml, raw, seed, seed_bytes, target):
    if sys.platform != 'win32':
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'The stock runtime bridge requires Windows.')
    target = _archive_path(str(target))
    directory = target.parent
    if directory.exists() or not directory.parent.is_dir():
        raise APIError('INFRAATLAS_TARGET', 'Use a fresh candidate directory under an existing directory.')
    owner = seed.stem
    paths = {owner: _archive_path(str(seed))}
    blobs = {owner: seed_bytes}
    for dependency in args.companion_worksheets:
        source = _archive_path(str(tools.path(dependency.path)))
        if source.stem.casefold() in {key.casefold() for key in paths}:
            raise APIError('INFRAATLAS_BINDING', 'All owner and companion worksheet basenames must be distinct.')
        captured = tools.secure_bytes(source)
        if sha(captured) != dependency.sha256:
            raise APIError('SOURCE_CHANGED', f'Companion worksheet differs from its inspected SHA-256: {source.name}')
        paths[source.stem] = source
        blobs[source.stem] = captured
    try:
        _require(b'<!DOCTYPE' not in raw.upper(), 'Original XML import requires a standalone file without a DOCTYPE')
        exchange = inspect_exchange(raw)
        before = _project(paths, blobs)
        plans, signals, mapping, codes = _plan(before, owner, exchange)
    except (ValueError, TypeError, LookupError, AttributeError) as exc:
        raise APIError('INFRAATLAS_BINDING', str(exc)[:500]) from exc

    def recheck():
        if tools.secure_bytes(xml) != raw or any(tools.secure_bytes(path) != blobs[doc] for doc, path in paths.items()):
            raise APIError('SOURCE_CHANGED', 'An InfraAtlas input changed during staging, verification or publication')

    indexes = {doc: index for index, doc in enumerate(paths)}
    requests = [plan.request(indexes) for plan in plans.values()]
    written = {owner, *(plan.receiving[0] for plan in plans.values() if plan.receiving is not None)}
    bridge_root = Path(__file__).resolve().parents[4] / 'native-runtime-bridge'
    launcher = bridge_root / 'out' / 'ot-runtime-bridge.exe'
    stock = tools.root / 'OpenTrack.app' / 'OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Build the local bridge and use the configured stock OpenTrack installation.')
    bridge = _load_bridge(bridge_root / 'python')
    try:
        with native_lock(), TemporaryDirectory(prefix='ot-ia-', dir=directory.parent) as temp:
            if process_is_open():
                raise APIError('NATIVE_PROCESS_ACTIVE', 'Close the existing OpenTrack process before the owned import.')
            work, output = Path(temp) / 'source', Path(temp) / 'result'
            work.mkdir()
            output.mkdir()
            staged = {doc: _archive_path(str(work / path.name)) for doc, path in paths.items()}
            saved = {doc: _archive_path(str(output / path.name)) for doc, path in paths.items()}
            for doc, path in staged.items():
                path.write_bytes(blobs[doc])
                if doc not in written:
                    saved[doc].write_bytes(blobs[doc])
            (work / 'infraatlas-import.xml').write_bytes(raw)
            recheck()
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=tools.root) as client:
                handles = _open_project(client, staged, owner)
                live = client.import_infraatlas_routes(
                    handles[owner], args.source.sha256, requests, mapping, codes,
                    cross_documents=[handles[doc] for doc in paths if doc != owner],
                )
                snapshots = _snapshots(client, handles)
                for doc, path in saved.items():
                    if doc in written:
                        client.save_as(handles[doc], path)
                for handle in reversed(tuple(handles.values())):
                    client.close_document(handle)
            if process_is_open():
                raise APIError('NATIVE_PROCESS_ACTIVE', 'The original import session did not close before readback.')
            if ((work / 'infraatlas-import.xml').read_bytes() != raw or
                    any(path.read_bytes() != blobs[doc] for doc, path in staged.items())):
                raise APIError('INFRAATLAS_NATIVE_INPUT_CHANGED', 'Original import changed a staged source input.')
            captured = {doc: path.read_bytes() for doc, path in saved.items()}
            verified = _verify_saved(before, _project(saved, captured), owner, plans, signals, codes, live,
                                     args.source.sha256)
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=tools.root) as client:
                handles = _open_project(client, saved, owner)
                _record_reopened(snapshots, _snapshots(client, handles))
                for handle in reversed(tuple(handles.values())):
                    client.close_document(handle)
            if process_is_open():
                raise APIError('NATIVE_PROCESS_ACTIVE', 'The original cold-read session did not close.')
            _require(all(path.read_bytes() == captured[doc] for doc, path in saved.items()),
                     'Fresh original reopen changed saved candidate bytes')
            candidates = {paths[doc].name: blob for doc, blob in captured.items()}
            result = {
                **verified, 'native_import': live, 'source_sha256': args.source.sha256,
                'seed_sha256': args.worksheet.sha256, 'native_document_name': owner,
                'output_archive': str(target), 'output_sha256': sha(captured[owner]),
                'cold_archive_verified': True, 'fresh_native_reopen_verified': True,
                'written_worksheet_documents': [doc for doc in paths if doc in written],
                'unchanged_worksheet_documents': [doc for doc in paths if doc not in written],
                'worksheet_sha256': {doc: sha(blob) for doc, blob in captured.items()},
                'gui_acceptance': False, 'simulation_acceptance': False,
            }
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc)) from exc
    except (ValueError, TypeError, LookupError, AttributeError, OSError) as exc:
        raise APIError('INFRAATLAS_READBACK', str(exc)[:500]) from exc
    return publish_candidate(tools, directory, candidates, result, recheck, require_run=False)
