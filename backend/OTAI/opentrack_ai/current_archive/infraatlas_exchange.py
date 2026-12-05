"""Decode the route/signal records recognized by the original InfraAtlas importer."""
from collections import Counter, defaultdict
from copy import deepcopy
from math import isfinite
from typing import Literal
from xml.etree import ElementTree

from pydantic import Field, field_validator

from ..errors import APIError
from ..runtime_throat_tools import NativeArchiveRequest, _publish_native_archive
from . import path_functions, route_factory, writer
from .bundle_tools import Source
from .saved_subgraph_copy_tools import _native_copy_matches_candidate
from .signal_operating_fields import _indication_records
from .tools import ArchiveTools, Input, PathText, sha


MAIN_SIGNALS = {1, 2, 24, 25, 26}


class InspectInfraAtlas(Input):
    source: Source


class ImportInfraAtlas(InspectInfraAtlas):
    worksheet: Source
    companion_worksheets: list[Source] = Field(default_factory=list, max_length=63)
    target_path: PathText
    allow_native_launch: Literal[True]

    @field_validator('allow_native_launch', mode='before')
    @classmethod
    def explicitly_allow_native_launch(cls, value):
        if value is not True:
            raise ValueError('Explicitly set allow_native_launch=true')
        return value


def code(element, attribute):
    value = element.get(attribute, '')
    if not value.strip():
        raise ValueError(f'InfraAtlas {element.tag} requires {attribute}')
    return value


def attributes(element, tag, attribute):
    return [code(item, attribute) for item in element.iter(tag)]


def inspect_exchange(raw):
    if not raw or len(raw) > 20 * 1024 * 1024 or b'\0' in raw or b'<!ENTITY' in raw.upper():
        raise ValueError('Expected an InfraAtlas XML file within the archive size limit, with no entity declarations')
    try:
        document = ElementTree.fromstring(raw)
    except ElementTree.ParseError as exc:
        raise ValueError(f'Invalid InfraAtlas XML: {exc}') from exc
    domains = list(document.iter('railmlplus'))
    if len(domains) != 1:
        raise ValueError('Expected one original railmlplus section')
    domain = domains[0]

    signals = [{'name': code(item, 'refID'), 'aspect_codes': attributes(item, 'aspect', 'code')}
               for item in domain.iter('signal')]
    routes = []
    used_routes = set()
    for group in domain.iter('routeGroup'):
        if any(item is not group for item in group.iter('routeGroup')):
            raise ValueError('Nested InfraAtlas route groups have ambiguous native ownership')
        group_id = code(group, 'id')
        start = code(group, 'fromSignalRef')
        end = code(group, 'endPointRef')
        # Stock resets priorityString to the empty NSString on routeGroup.
        # Opening a route resets only its arrays; an absent attribute keeps the last value.
        priority = ''
        for item in group.iter('route'):
            if any(nested is not item for nested in item.iter('route')):
                raise ValueError('Nested InfraAtlas route records have ambiguous native ownership')
            priority = item.get('priority', priority)
            routes.append({
                'group_id': group_id, 'priority': priority, 'native_route_name': f'{group_id} {priority}',
                'start_signal_name': start, 'end_signal_or_buffer_stop_name': end,
                'switch_names': attributes(item, 'switch', 'refID'),
                'train_detector_names': attributes(item, 'trainDetector', 'refID'),
                'aspect_codes': attributes(item, 'signalAspect', 'code'),
            })
            used_routes.add(item)
    if used_routes != set(domain.iter('route')):
        raise ValueError('Every InfraAtlas route must belong to its original routeGroup')
    if not signals and not routes:
        raise ValueError('The railmlplus section has no signal or route records')
    return {'signal_count': len(signals), 'route_count': len(routes), 'signals': signals, 'routes': routes}


def _require(condition, message):
    if not condition:
        raise ValueError(message)


def _end_id(end):
    return end.contents[0].value


def _vertex_name(end):
    return writer.string(end.contents[18].value) or ''


def _signal_name(signal):
    return writer.string(signal.contents[13].value) or ''


def _signal_fields(signal):
    return {
        'signal_type': signal.contents[8].values[0],
        'show_type': signal.contents[9].values[0],
        'aspect_codes': _saved_aspects(signal.contents[10].value, signal.contents[7].value),
    }


def _saved_aspects(holder, owner):
    return [] if holder is None else _indication_records(holder, owner)[1]


def _worksheet_records(doc):
    _, models = route_factory.document(doc)
    signals = defaultdict(list)
    buffers = []
    for model in models.values():
        if writer.kind(model) == 'OTSignalModel':
            route_factory.layout(model, 'OTSignalModel', 11, route_factory.SIGNAL, graphic=True)
            end = model.contents[7].value
            _require(writer.kind(end) == 'OTEndModel' and models.get(_end_id(end)) is end
                     and end.contents[11].value is model, 'A signal does not bind exactly to a local End')
            signals[_signal_name(model)].append(model)
        elif writer.kind(model) == 'OTEndModel':
            route_factory.layout(model, 'OTEndModel', 7, route_factory.END, graphic=True)
            paired = models.get(model.contents[8].value)
            if paired is not None and route_factory.physical_buffer(model, paired):
                buffers.append(model)
    return models, signals, buffers


def _read_worksheet(raw):
    doc, _ = writer.load_next_compatible(raw)
    return _worksheet_records(doc)


def _route_inventory(models):
    inventory = defaultdict(list)
    for owner_id, owner in models.items():
        if writer.kind(owner) != 'OTEndModel' or owner.contents[15].value is None:
            continue
        for route in route_factory.wrapper(owner.contents[15].value, 'OTRouteList'):
            info = path_functions.info(route)
            ends = writer.elements(route.contents[0].value)
            _require(info['start_id'] == owner_id and ends and ends[0] is owner,
                     f"Saved Route {info['name']!r} has archive start {info['start_id']} and owner {owner_id}, "
                     f"with first End {_end_id(ends[0]) if ends else None}")
            inventory[owner_id, info['name']].append((route, info, ends))
    return inventory


def _select_signal(signals, name):
    matches = signals.get(name, ())
    _require(len(matches) == 1, f'Expected one exact local signal named {name!r}')
    return matches[0]


def _bind_records(exchange, signals, buffers, existing):
    signal_records = {}
    routes = {}
    for row in exchange['signals']:
        signal = _select_signal(signals, row['name'])
        signal_id = _end_id(signal)
        _require(signal_id not in signal_records, f"Duplicate signal entry {row['name']!r}")
        signal_records[signal_id] = row, _signal_fields(signal)

    mapping_signal = next(iter(signal_records), None)
    for row in exchange['routes']:
        start_signal = _select_signal(signals, row['start_signal_name'])
        start = start_signal.contents[7].value
        destination = row['end_signal_or_buffer_stop_name']
        if destination in signals:
            last = _select_signal(signals, destination).contents[7].value
        else:
            matches = [end for end in buffers if destination in _vertex_name(end)]
            _require(len(matches) == 1, f'Expected one local signal or named buffer stop for {destination!r}')
            last = matches[0]
        key = (_end_id(start), row['native_route_name'])
        _require(key not in existing and key not in routes, f'Route name already exists for this End {key!r}')
        routes[key] = row, _end_id(last)
        if mapping_signal is None:
            mapping_signal = _end_id(start_signal)

    codes = sorted({code for row in (*exchange['signals'], *exchange['routes']) for code in row['aspect_codes']})
    _require(len(routes) <= 512 and len(signal_records) <= 512 and len(codes) <= 512,
             'Use at most 512 Routes, 512 Signals and 512 distinct aspect strings per native import')
    _require(all(0 < len(value.encode('utf-8')) <= 256 for value in (*codes, *(name for _, name in routes))),
             'Use native Route names and aspect strings within 256 UTF-8 bytes')
    return signal_records, routes, mapping_signal, codes


def _mapped_aspects(codes, native_codes):
    # OTSigIndList.fitIn: orders native indications by priority, independently of XML order.
    return {native_codes[code] for code in codes if native_codes[code] != -2000} or {0}


def _verify_signal(signal, row, before, native_codes):
    after = _signal_fields(signal)
    _require(_signal_name(signal) == row['name'], 'Imported signal name changed')
    if before['signal_type'] in MAIN_SIGNALS:
        _require(after['signal_type'] == 25 and after['show_type'] == 6,
                 'Main Signal lacks the original importer type and display')
    else:
        _require(all(after[key] == before[key] for key in ('signal_type', 'show_type')),
                 'InfraAtlas changed a non-main Signal type or display')
    if row['aspect_codes']:
        matches = set(after['aspect_codes']) == _mapped_aspects(row['aspect_codes'], native_codes)
    else:
        matches = after['aspect_codes'] == before['aspect_codes']
    _require(matches, 'Saved Signal indications disagree with the original aspect conversion')
    return after


def _release_boundaries(route_ends, detector_names):
    # OTSecurityArray.endWithVertexName: returns the first matching Route End,
    # including when the name belongs to its actualRelated End.
    matches = {}
    for key, end, related in route_ends:
        matches.setdefault(_vertex_name(end), key)
        if related is not None:
            matches.setdefault(_vertex_name(related), key)
    detectors = [route_ends[0][0]]
    for name in detector_names:
        _require(name in matches, f'Expected one train detector {name!r} on the imported movement')
        detectors.append(matches[name])
    detectors.append(route_ends[-1][0])
    return list(dict.fromkeys(detectors))


def _verify_route(models, route, ends, row, native_codes):
    names_at_switches = []
    route_ends = []
    for end in ends:
        end_id = _end_id(end)
        paired = models.get(end.contents[8].value)
        _require(models.get(end_id) is end and writer.kind(paired) == 'OTEndModel',
                 'Imported Route includes an unsupported nonlocal movement')
        route_ends.append((end_id, end, paired))
        if all(end.contents[i].value is not None for i in (9, 10)) or all(
            paired.contents[i].value is not None for i in (9, 10)
        ):
            names_at_switches.append((_vertex_name(end), _vertex_name(paired)))
    _require(len(names_at_switches) == len(row['switch_names']) and all(
        any(name in vertex for vertex in pair)
        for name, pair in zip(row['switch_names'], names_at_switches, strict=True)
    ), 'Saved Route does not match the ordered native switch selectors')

    release = [_end_id(end) for end in path_functions.mutable_array(route.contents[12].values[0])]
    if row['train_detector_names']:
        expected = _release_boundaries(route_ends, row['train_detector_names'])
        _require(release == expected, 'Saved release boundaries disagree with the XML detectors')
    aspects = _saved_aspects(route.contents[4].value, route)
    if row['aspect_codes']:
        _require(set(aspects) == _mapped_aspects(row['aspect_codes'], native_codes),
                 'Saved Route indications disagree with the original aspect conversion')
    return {'release_group_end_ids': release, 'native_aspect_codes': aspects}


def _verify_protected_worksheet(before, after, before_models, after_models, *, added, increments, signals):
    """Undo just the verified import effects in memory before comparing the rest of the archive."""
    _require(before_models.keys() == after_models.keys(), 'InfraAtlas changed the set of worksheet graphics')
    for owner_id, created in added.items():
        old_end, new_end = before_models[owner_id], after_models[owner_id]
        holder = new_end.contents[15].value
        members = route_factory.wrapper(holder, 'OTRouteList')
        surviving = [route for route in members if id(route) not in created]
        _require(len(members) - len(surviving) == len(created), 'Missing owned InfraAtlas Route on readback')
        original_counter = old_end.contents[19].value
        _require(new_end.contents[19].value == original_counter + increments.get(owner_id, 0),
                 'Original InfraAtlas Route allocation changed unexpected End counters')
        new_end.contents[19].value = original_counter
        if old_end.contents[15].value is None:
            _require(not surviving, 'Unexpected Route added to an empty owner list')
            new_end.contents[15].value = None
        else:
            writer.set_elements(holder.contents[0].value, surviving)

    memo = {id(old): after_models[model_id] for model_id, old in before_models.items()}
    for signal_id in signals:
        old, new = before_models[signal_id], after_models[signal_id]
        if old.contents[8].values[2] == 0:
            end = new.contents[7].value
            _require(new.contents[8].values[2] == 1 and
                     [new.contents[i].value for i in (2, 3, 4, 5)] == [end.contents[i].value for i in (2, 3, 4, 5)],
                     'InfraAtlas signal side flip differs from the original End placement')
            for i in (2, 3, 4, 5):
                new.contents[i].value = old.contents[i].value
            new.contents[8].values[2] = 0
        new.contents[8].values[0] = old.contents[8].values[0]
        new.contents[9].values[0] = old.contents[9].values[0]
        new.contents[10].value = deepcopy(old.contents[10].value, memo)

    # Stock may position the window or assign an extent if the archive has none.
    original_frame, saved_frame = (root.contents[8].values for root in (before, after))
    _require(all(isfinite(value) for value in (*original_frame, *saved_frame))
             and all(value > 0 for value in saved_frame[2:])
             and (original_frame[2:] == saved_frame[2:] or original_frame[2:] == [0.0, 0.0]),
             'Original worksheet window dimensions changed or were invalid')
    saved_frame[:] = original_frame
    _require(_native_copy_matches_candidate(before, after),
             'Unreviewed change to the worksheet, graphic graph or saved references')


class InfraAtlasTools(ArchiveTools):

    def _load_source(self, args):
        path = self.path(args.source.path)
        if path.suffix.casefold() != '.xml':
            raise APIError('INFRAATLAS_SOURCE', 'Use the original InfraAtlas XML format')
        raw = self.secure_bytes(path)
        if sha(raw) != args.source.sha256:
            raise APIError('SOURCE_CHANGED', 'InfraAtlas XML differs from the inspected SHA-256')
        return path, raw

    def inspect(self, args):
        _, raw = self._load_source(args)
        try:
            return {'source_sha256': args.source.sha256, **inspect_exchange(raw)}
        except ValueError as exc:
            raise APIError('INFRAATLAS_XML', str(exc)[:500]) from exc

    def import_routes(self, args):
        xml, raw = self._load_source(args)
        seed, target = self.path(args.worksheet.path), self.path(args.target_path)
        seed_bytes = self.secure_bytes(seed)
        if sha(seed_bytes) != args.worksheet.sha256:
            raise APIError('SOURCE_CHANGED', 'The worksheet differs from the inspected SHA-256')
        if target.name != seed.name or target == seed:
            raise APIError('INFRAATLAS_TARGET', 'Use the same worksheet basename in a separate fresh destination')
        if args.companion_worksheets:
            from .infraatlas_cross_documents import import_cross_documents

            return import_cross_documents(self, args, xml, raw, seed, seed_bytes, target)
        try:
            _require(b'<!DOCTYPE' not in raw.upper(), 'Original XML import requires a standalone file without a DOCTYPE')
            exchange = inspect_exchange(raw)
            original_root, _ = writer.load_next_compatible(seed_bytes)
            models, signals, buffers = _worksheet_records(original_root)
            existing = _route_inventory(models)
            old_counts = Counter({key: len(rows) for key, rows in existing.items()})
            signal_records, routes, mapping_signal, codes = _bind_records(exchange, signals, buffers, existing)
            increments = Counter(start for start, _ in routes)
            for start, count in increments.items():
                _require(-1 <= models[start].contents[19].value <= 2147483647 - count,
                         'InfraAtlas source End has no supported fresh Route IDs')
        except (ValueError, TypeError, LookupError, AttributeError) as exc:
            raise APIError('INFRAATLAS_BINDING', str(exc)[:500]) from exc

        requests = [{'start_end_id': start, 'route_name': name, 'last_end_id': last}
                    for (start, name), (_, last) in routes.items()]

        def stage(folder):
            with (folder / 'infraatlas-import.xml').open('xb') as stream:
                stream.write(raw)

        def mutate(_, client, handle):
            return client.import_infraatlas_routes(handle, args.source.sha256, requests, mapping_signal, codes)

        def readback(path, live):
            if self.secure_bytes(xml) != raw or self.secure_bytes(seed) != seed_bytes:
                raise APIError('SOURCE_CHANGED', 'An InfraAtlas input changed during the import')
            try:
                saved_root, _ = writer.load_next_compatible(path.read_bytes())
                new_models, _, _ = _worksheet_records(saved_root)
                saved = _route_inventory(new_models)
                _require(live['source_sha256'] == args.source.sha256 and set(live['aspect_codes']) == set(codes),
                         'Native InfraAtlas receipt source or aspect mapping differs')
                actual_counts = Counter({key: len(rows) for key, rows in saved.items()})
                _require(actual_counts == old_counts + Counter(routes.keys()),
                         'Saved Route inventory differs from the original plus the requested imports')
                _require([(row['start_end_id'], row['route_name']) for row in live['routes']] == list(routes),
                         'Original import receipt does not match the ordered requested Routes')
                verified_routes = []
                added = defaultdict(set)
                offsets = Counter()
                for result in live['routes']:
                    key = result['start_end_id'], result['route_name']
                    row, last = routes[key]
                    route, identity, ends = saved[key][0]
                    end_ids = [_end_id(end) for end in ends]
                    _require(last == end_ids[-1] == result['last_end_id'],
                             'Saved Route terminal differs from the native import receipt')
                    offsets[key[0]] += 1
                    _require(identity['array_id'] == result['array_id'] == models[key[0]].contents[19].value + offsets[key[0]],
                             'Saved Route ID differs from the native import receipt')
                    _require(route.contents[5].values[4] == -1, 'Local InfraAtlas Route unexpectedly acquired a continuation')
                    added[key[0]].add(id(route))
                    verified_routes.append({
                        'selector': {key: identity[key] for key in ('name', 'array_id', 'start_id')},
                        'end_ids': end_ids,
                        **_verify_route(new_models, route, ends, row, live['aspect_codes']),
                    })
                verified_signals = []
                for signal_id, (row, before) in signal_records.items():
                    signal = new_models[signal_id]
                    after = _verify_signal(signal, row, before, live['aspect_codes'])
                    verified_signals.append({'id': signal_id, 'name': row['name'], **after})
                _verify_protected_worksheet(original_root, saved_root, models, new_models,
                                            added=added, increments=increments, signals=signal_records)
            except (ValueError, TypeError, LookupError, AttributeError) as exc:
                raise APIError('INFRAATLAS_READBACK', str(exc)[:500]) from exc
            return {'source_sha256': args.source.sha256, 'native_import': live,
                    'routes': verified_routes, 'signals': verified_signals, 'existing_worksheet_verified': True}

        request = NativeArchiveRequest(seed_archive=str(seed), seed_sha256=args.worksheet.sha256,
                                       output_archive=str(target), allow_native_launch=True)
        return _publish_native_archive(self.root, request, mutate, readback, stage_sidecars=stage, open_without_images=False)


def tool_definitions(root):
    service = InfraAtlasTools(root)
    return [
        ('opentrack_inspect_infraatlas_exchange',
         'Read exact InfraAtlas signal, route endpoint, turnout, detector and aspect selectors from bound railmlplus XML.',
         InspectInfraAtlas, service.inspect),
        ('opentrack_import_infraatlas_routes',
         'Call the original InfraAtlas search and XML importer on a SHA-bound worksheet and optional connected '
         'companions. Verify saved Route and Signal identities and publish a fresh candidate with the same basenames. '
         'Explicit native launch authorization is required.',
         ImportInfraAtlas, service.import_routes, False, False),
    ]
