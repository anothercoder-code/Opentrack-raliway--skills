"""Preflight and independent pair readback for the original trafIT Network importer."""

from collections import Counter
from pathlib import PureWindowsPath
import re
from typing import Literal
from xml.etree import ElementTree

from ..errors import APIError
from . import path_functions as movement, route_factory, writer
from .graph_references import reference_inventory
from .itinerary_document_open_plan import local_shunting_open_row, movement_chain_sha
from .itinerary_edit_tools import _margin_members, saved_local_shunting_body
from .native_archive_readback import native_graph_fingerprint
from .treno_network_import_preflight import (
    PreflightTrenoNetworkImport, TrenoNetworkImportReadbackTools, VerifyTrenoNetworkImport,
    _definition_rows, _index_references, _index_rows, verify_import_pair,
)


MAX_XML_BYTES = 16 * 1024 * 1024
MAX_DEFINITIONS = 256
MAX_REFERENCES = 4096
MAX_NAME_BYTES = 1024
XML_HEAD = b'<?xml version="1.0" encoding="UTF-8"?>'
XML_DTD = b'<!DOCTYPE trafit SYSTEM "trafit.dtd">'
END_CLASSES = ('OTEndModel', 'OTStationEndModel')
STOCK_COLLECTIONS = ('itineraries', 'paths', 'routes', 'shuntings', 'vertices', 'edges')
STOCK_IGNORED = STOCK_COLLECTIONS[2:]
STOCK_VERTEX_TAGS = {'vertex', 'stationvertex'}
STOCK_VERTEX_FIELDS = {'id', 'documentname', 'name', 'station'}
STOCK_MOVEMENT_FIELDS = {'name', 'documentname', 'id'}
TAG_ATTRIBUTES = rb'(?: +[A-Za-z][A-Za-z0-9]*="[^"<\x00-\x1f]*")*'
TAG_LINE = re.compile(rb'</?[A-Za-z]+' + TAG_ATTRIBUTES + rb'/?>')
STOCK_TOPOLOGY_LINE = re.compile(rb'<(?:vertex|stationvertex|edge)' + TAG_ATTRIBUTES + rb' />')
ITINERARY_LINE = re.compile(rb'<itinerary name="[^"<\x00-\x1f]*"(?: description="[^"<\x00-\x1f]*")?>')

ItineraryConflictPolicy = Literal['keep', 'replace', 'replace_all']


class PreflightNativeTrafitNetworkImport(PreflightTrenoNetworkImport):
    itinerary_conflict_policy: ItineraryConflictPolicy | None = None


class VerifyNativeTrafitNetworkImport(VerifyTrenoNetworkImport):
    itinerary_conflict_policy: ItineraryConflictPolicy | None = None


def require(condition, message):
    if not condition:
        raise ValueError(message)


def _trim(text):
    require(not (text or '').strip(), 'Unexpected character data in the trafIT import projection')


def _nonempty(value, label):
    require(value.strip() and len(value.encode('utf-8')) <= MAX_NAME_BYTES
            and not any(char in value for char in '\r\n\t'), f'Expected a bounded nonempty {label}')
    return value


def _reference(node, tag, *, definition=False):
    attrs = node.attrib
    required = {'name', 'documentname', 'id'}
    require(node.tag == tag and required <= attrs.keys()
            and not attrs.keys() - required - ({'description'} if definition else set())
            and (definition or not len(node)), f'Invalid native trafIT {tag} reference shape')
    _trim(node.text)
    _trim(node.tail)
    ident = attrs['id']
    require(re.fullmatch(r'0|[1-9][0-9]{0,9}', ident) and int(ident) <= 2147483647,
            'Native trafIT id must be the first End graphic ID')
    return {
        'name': _nonempty(attrs['name'], 'name'),
        'documentname': _nonempty(attrs['documentname'], 'document name'),
        'first_end_id': int(ident),
    }


def _description(attrs):
    value = attrs.get('description', '')
    require(len(value.encode('utf-8')) <= MAX_NAME_BYTES and not any(char in value for char in '\r\n\t'),
            'Out-of-scope original Path or Itinerary description')
    return value


def _stock_ignored_node(node, tags, fields, optional=frozenset(), *, leaf=True):
    require(node.tag in tags and fields <= node.attrib.keys()
            and not node.attrib.keys() - fields - optional and (not leaf or not len(node)),
            f'Unexpected row in a non-imported stock trafIT collection: {node.tag!r}')
    _trim(node.text)
    _trim(node.tail)


def _stock_ignored_collections(root):
    counts = {}
    for family in STOCK_IGNORED:
        bank = root.find(family)
        _stock_ignored_node(bank, {family}, set(), leaf=False)
        counts[family] = len(bank)
        for row in bank:
            if family == 'vertices':
                _stock_ignored_node(row, STOCK_VERTEX_TAGS, STOCK_VERTEX_FIELDS | {'neighbourid'},
                                    {'edge1', 'edge2', 'neighbourdocumentname'})
            elif family == 'edges':
                _stock_ignored_node(row, {'edge'}, {'id', 'documentname', 'vertex1', 'vertex2', 'length'})
            else:
                is_route = family == 'routes'
                _stock_ignored_node(row, {'route' if is_route else 'shunting'}, STOCK_MOVEMENT_FIELDS,
                                    {'description'} if is_route else set(), leaf=False)
                vertices = row
                if is_route:
                    require(len(row), 'Expected the original Route aspects bank before visited vertices')
                    aspects = row[0]
                    _stock_ignored_node(aspects, {'aspects'}, set(), leaf=False)
                    for aspect in aspects:
                        _stock_ignored_node(aspect, {'aspect'}, {'code'})
                    vertices = row[1:]
                for vertex in vertices:
                    _stock_ignored_node(vertex, STOCK_VERTEX_TAGS, STOCK_VERTEX_FIELDS)
    return counts


def _exported_shunting_path(row, members, bank):
    require(bank is not None and len(members) == 1,
            'Only a full stock export may declare a single automatic Shunting Path member')
    member = _reference(members[0], 'shunting')
    require(member == row, 'Stock Shunting Path member differs from its wrapper name, worksheet or start End')
    name, document, start = row['name'], row['documentname'], row['first_end_id']
    body_rows = [body for body in bank if body.attrib['documentname'] == document
                 and body.attrib['name'].casefold() == name.casefold() and body.attrib['id'] == str(start)]
    require(len(body_rows) == 1 and body_rows[0].attrib['name'] == name,
            'Stock Shunting Path requires one matching body in the shuntings bank')
    require(all(re.fullmatch(r'0|[1-9][0-9]{0,9}', vertex.attrib['id']) for vertex in body_rows[0]),
            'Stock Shunting body End IDs must be canonical integers')
    nodes = [(vertex.attrib['documentname'], int(vertex.attrib['id'])) for vertex in body_rows[0]]
    require(2 <= len(nodes) <= 10000 and nodes[0] == (document, start) and len(set(nodes)) == len(nodes)
            and all(label == document and end <= 2147483647 for label, end in nodes),
            'Stock Shunting body must contain one local End chain')
    return movement_chain_sha(nodes)


def parse_trafit_import(raw, *, allow_empty_paths=False):
    require(0 < len(raw) <= MAX_XML_BYTES and b'\0' not in raw and raw.lstrip(b' \t\r\n').startswith(XML_HEAD),
            'Use a bounded UTF-8 trafIT import projection with the original XML declaration')
    lines = [line.removesuffix(b'\r').lstrip(b' \t') for line in raw.split(b'\n')]
    lines = [line for line in lines if line]
    require(lines and lines[0] == XML_HEAD, 'Expected one native XML declaration on its own row')
    elements = lines[2:] if len(lines) > 1 and lines[1] == XML_DTD else lines[1:]
    # The stock writer puts one space before the closing slash on topology rows.
    require(all(len(line) < 8192 and (TAG_LINE.fullmatch(line) or STOCK_TOPOLOGY_LINE.fullmatch(line))
                and (not line.startswith(b'<itinerary ') or ITINERARY_LINE.fullmatch(line)) for line in elements),
            'Use the native one-tag-per-line layout with double-quoted attributes')
    reviewed = raw.replace(XML_HEAD, b'', 1).replace(XML_DTD, b'', 1)
    require(b'<!' not in reviewed and b'<?' not in reviewed, 'Only the reviewed stock DTD declaration is admitted')
    root = ElementTree.fromstring(reviewed.decode('utf-8', errors='strict'))
    collections = tuple(child.tag for child in root)
    full_export = collections == STOCK_COLLECTIONS
    require(root.tag == 'trafIT' and not root.attrib
            and (full_export or collections == ('paths',) or
                 (len(collections) == 2 and set(collections) == {'paths', 'itineraries'})),
            'Use a stock six-collection export or a Path and/or Itinerary projection')
    _trim(root.text)
    _trim(root.tail)
    ignored = _stock_ignored_collections(root) if full_export else {}
    path_bank = root.find('paths')
    itinerary_bank = root.find('itineraries')
    for bank in (path_bank, itinerary_bank):
        if bank is None:
            continue
        require(not bank.attrib and len(bank) <= MAX_DEFINITIONS, f'Invalid native {bank.tag} bank')
        _trim(bank.text)
        _trim(bank.tail)
    require(full_export or len(path_bank) or (allow_empty_paths and itinerary_bank is not None and len(itinerary_bank)),
            'A movement projection must contain at least one Path or Itinerary')

    paths = []
    for item in path_bank:
        row = _reference(item, 'path', definition=True)
        require(0 < len(item) <= 1000, 'An additive Path requires existing ordinary Route references')
        if any(ref.tag == 'shunting' for ref in item):
            require('description' not in item.attrib, 'The stock automatic Shunting Path wrapper omits description')
            bank = root.find('shuntings') if full_export else None
            paths.append({**row, 'shunting_end_chain_sha256': _exported_shunting_path(row, item, bank)})
        else:
            paths.append({**row, 'description': _description(item.attrib),
                          'routes': [_reference(ref, 'route') for ref in item]})
    itineraries = []
    for item in itinerary_bank if itinerary_bank is not None else ():
        require(item.tag == 'itinerary' and 'name' in item.attrib
                and not item.attrib.keys() - {'name', 'description'} and 0 < len(item) <= 1000,
                'Invalid or empty native Itinerary record')
        _trim(item.text)
        _trim(item.tail)
        itineraries.append({'name': _nonempty(item.attrib['name'], 'Itinerary name'),
                            'description': _description(item.attrib),
                            'paths': [_reference(ref, 'path') for ref in item]})
    require(sum(len(row['routes']) if 'routes' in row else 1 for row in paths) <= MAX_REFERENCES
            and sum(len(row['paths']) for row in itineraries) <= MAX_REFERENCES, 'trafIT reference count exceeds its bound')
    return paths, itineraries, ignored


def _identity(doc, ref):
    require(ref['documentname'] == doc, f"Reference document {ref['documentname']!r} is outside the bound worksheet")
    return ref['first_end_id'], ref['name']


def _owner_array(end, slot, kind):
    container = end.contents[slot].value
    return route_factory.wrapper(container, kind) if container is not None else ()


def _object_matches(end, slot, wrapper, name):
    return [obj for obj in _owner_array(end, slot, wrapper)
            if movement.string(obj.contents[1].value).casefold() == name.casefold()]


def _movement_connectivity(end_index, nodes):
    require(len(nodes) >= 2 and all(end_index.get(node.contents[0].value) is node and writer.kind(node) in END_CLASSES
                                    for node in nodes), 'Route has an out-of-scope native End')
    for first, target in zip(nodes, nodes[1:]):
        partner = end_index[first.contents[8].value]
        require(partner.contents[8].value == first.contents[0].value, 'Missing reciprocal End partner')
        options = [edge for slot in (9, 10) if (edge := partner.contents[slot].value) is not None
                   and writer.kind(edge) == 'OTEdgeModel' and end_index.get(edge.contents[0].value) is edge
                   and any(edge.contents[side].value is target for side in (7, 8))]
        require(len(options) == 1, 'A saved Route hop is disconnected or physically ambiguous')


def _resolve_route(index, ref, doc, expected_array_id=None):
    start, name = _identity(doc, ref)
    end = index.get(start)
    require(writer.kind(end) in END_CLASSES, 'Missing local Route start End')
    matches = _object_matches(end, 15, 'OTRouteList', name)
    require(len(matches) == 1, f'Route {name!r} needs one unambiguous owner match')
    native = matches[0]
    info = movement.info(movement.shape(native, 'OTRoute'))
    require(info['name'] == name and info['start_id'] == start and info['array_id'] >= 0
            and (expected_array_id is None or info['array_id'] == expected_array_id),
            f'Route {name!r} native ID, name or owning End differs')
    nodes = movement.mutable_array(native.contents[0].value)
    _movement_connectivity(index, nodes)
    require(nodes[0] is end, 'Native Route starts outside its owner')
    return native, {'name': name, 'array_id': info['array_id'], 'start_id': start}, nodes[-1].contents[0].value


def _route_sequence(index, refs, doc, first):
    expected = first
    rows = []
    for ref in refs:
        require(ref['first_end_id'] == expected, 'Path does not concatenate its Route members')
        _, identity, expected = _resolve_route(index, ref, doc, ref.get('array_id'))
        rows.append(identity)
    return rows, expected


def _existing_path(index, ref, doc):
    start, name = _identity(doc, ref)
    end = index.get(start)
    require(writer.kind(end) in END_CLASSES, 'Missing existing Path owner')
    matches = _object_matches(end, 17, 'OTPathList', name)
    require(len(matches) == 1 and not _object_matches(end, 16, 'OTShuntingList', name),
            f'Itinerary may only reuse an unambiguous ordinary Path: {name!r}')
    native = matches[0]
    info = movement.info(movement.shape(native, 'OTPath'))
    refs = info['saved_references']
    require(info['name'] == name and info['start_id'] == start and info['array_id'] >= 0 and refs,
            'Saved existing Path does not match the reviewed identity')
    members = [{'name': row['name'], 'array_id': row['array_id'],
                'documentname': doc, 'first_end_id': row['start_id']} for row in refs]
    _, last = _route_sequence(index, members, doc, start)
    first, _, _ = _resolve_route(index, members[0], doc, members[0]['array_id'])
    persisted = movement.mutable_array(native.contents[0].value)
    require(len(persisted) == 1 and persisted[0] is first, 'Existing Path does not retain its first native Route')
    return {**ref, 'path_array_id': info['array_id'], 'last_end_id': last,
            'description': info['description'], 'saved_routes': refs, 'native': native}


def _existing_itinerary_path(index, ref, doc):
    start, name = _identity(doc, ref)
    end = index.get(start)
    require(writer.kind(end) in END_CLASSES, 'Missing existing Path owner')
    matches = _object_matches(end, 16, 'OTShuntingList', name)
    if not matches:
        return _existing_path(index, ref, doc)
    require(writer.kind(end) == 'OTEndModel' and len(matches) == 1
            and not _object_matches(end, 17, 'OTPathList', name),
            f'Itinerary may only reuse an unambiguous automatic Shunting Path: {name!r}')
    path, = matches
    info = movement.info(path)
    require(info['name'] == name and info['start_id'] == start and 0 <= info['array_id'] <= end.contents[19].value,
            'Saved automatic Shunting Path does not match the reviewed owner and identity')
    _, nodes = saved_local_shunting_body(path, end)
    chain = [(doc, node.contents[0].value) for node in nodes]
    require(len(chain) <= 10000 and len(set(chain)) == len(chain), 'Expected a bounded nonrepeating Shunting end chain')
    _movement_connectivity(index, nodes)
    body = local_shunting_open_row(doc, path, chain)
    require(body['array_id'] >= -1 and body['start_id'] in (-1, start),
            'Unexpected saved Shunting body or reference identifiers')
    return {**ref, 'path_array_id': info['array_id'], 'last_end_id': chain[-1][1],
            'shunting_body': body, 'native': path}


def verify_exported_shunting_declaration(row, body):
    require(body is not None and body['end_chain_sha256'] == row['shunting_end_chain_sha256'],
            'Stock Shunting Path declaration differs from the saved wrapper or body')


def _review_existing_itinerary(definition, row, lookup, doc):
    saved = movement.info(definition)
    references = saved['saved_references']
    first = None
    for ref in references:
        require(ref['document'] == doc, 'Existing Itinerary references a different worksheet')
        found = _existing_itinerary_path(lookup, {
            'name': ref['name'], 'documentname': doc, 'first_end_id': ref['start_id'],
        }, doc)
        require(ref['array_id'] == found['path_array_id'], 'Existing Itinerary has a stale Path array ID')
        if first is None:
            first = found
        else:
            require(last_end == ref['start_id'], 'Existing Itinerary has disconnected Path members')
        last_end = found['last_end_id']
    held = movement.mutable_array(definition.contents[0].value)
    require(first is not None and len(held) == 1 and held[0] is first['native']
            and row.contents[0].value == 17 and row.contents[3].value == references[0]['start_id']
            and _index_references(row) == references,
            f"Existing Itinerary {saved['name']!r} has a different worksheet definition and Dest index")
    return saved


def plan_trafit_import(xml, worksheet, catalog, doc, *, itinerary_conflict_policy=None, source_path=None):
    require(itinerary_conflict_policy in (None, 'keep', 'replace', 'replace_all'),
            'Use an explicit keep, replace or replace_all Itinerary decision')
    paths, itineraries, ignored = parse_trafit_import(xml, allow_empty_paths=True)
    root, _ = writer.load_next_compatible(worksheet)
    index_root, _ = writer.load_next_compatible(catalog)
    models, lookup = route_factory.document(root)
    require(not any(writer.kind(model) == 'OTConnModel' for model in models),
            'trafIT two-pass import currently requires one closed worksheet')
    planned, folded, allocations = {}, set(), Counter()
    retained_paths, added_paths = [], []
    retained_shuntings = 0
    for path in paths:
        start, name = _identity(doc, path)
        owner = lookup.get(start)
        identity = start, name.casefold()
        route_factory.layout(owner, 'OTEndModel', 7, route_factory.END, graphic=True)
        require(identity not in folded, f'Path {name!r} repeats at End {start}')
        folded.add(identity)
        if 'shunting_end_chain_sha256' in path:
            saved = _existing_itinerary_path(lookup, path, doc)
            verify_exported_shunting_declaration(path, saved.get('shunting_body'))
            path.update({field: saved[field] for field in ('path_array_id', 'last_end_id', 'shunting_body')})
            retained_paths.append({'name': name, 'start_end_id': start, 'array_id': path['path_array_id']})
            planned[start, name] = path
            retained_shuntings += 1
            continue
        require(not _object_matches(owner, 16, 'OTShuntingList', name),
                f'Path {name!r} conflicts with an existing Shunting wrapper at End {start}')
        path['saved_routes'], path['last_end_id'] = _route_sequence(lookup, path['routes'], doc, start)
        high = owner.contents[19].value
        if _object_matches(owner, 17, 'OTPathList', name):
            previous = _existing_path(lookup, path, doc)
            require(type(high) is int and 0 <= previous['path_array_id'] <= high
                    and previous['saved_routes'] == path['saved_routes'] and previous['description'] == path['description'],
                    f'Existing Path {name!r} would be skipped by stock but its saved definition differs')
            path['path_array_id'] = previous['path_array_id']
            retained_paths.append({'name': name, 'start_end_id': start, 'array_id': path['path_array_id']})
        else:
            allocations[start] += 1
            require(type(high) is int and high >= -1 and high + allocations[start] <= 2147483647,
                    'Cannot allocate the next native Path ID')
            path['path_array_id'] = high + allocations[start]
            added_paths.append(path)
        planned[start, name] = path

    definitions, index_rows = _definition_rows(root), _index_rows(index_root)
    names = {name.casefold() for name in (*definitions, *index_rows)}
    seen, existing = set(), {}
    retained_itineraries, written_itineraries, conflicts = [], [], []
    expected_spans = []
    reviewed_shuntings = 0
    for item in itineraries:
        label = item['name'].casefold()
        require(label not in seen, f'Itinerary {item["name"]!r} repeats in the input')
        seen.add(label)
        resolved = []
        for ref in item['paths']:
            key = _identity(doc, ref)
            if key in planned:
                found = planned[key]
            else:
                if key not in existing:
                    existing[key] = _existing_itinerary_path(lookup, ref, doc)
                found = existing[key]
            if resolved:
                require(resolved[-1]['last_end_id'] == found['first_end_id'],
                        'Itinerary does not concatenate its Path members')
            row = {**ref, 'path_array_id': found['path_array_id'], 'last_end_id': found['last_end_id']}
            span = [row['path_array_id'], row['last_end_id'], 0]
            if 'shunting_body' in found:
                body = row['shunting_body'] = found['shunting_body']
                span.append([body['array_id'], body['start_id'], body['end_chain_sha256']])
                reviewed_shuntings += 1
            expected_spans.append(span)
            resolved.append(row)
        item['initial_end_id'] = resolved[0]['first_end_id']
        item['paths'] = resolved
        name = item['name']
        if label not in names:
            written_itineraries.append(item)
            continue
        require(name in definitions and name in index_rows
                and all(previous == name or previous.casefold() != label for previous in (*definitions, *index_rows)),
                f'Existing Itinerary {name!r} does not have one exact local definition and index row')
        original = definitions[name]
        index_row = index_rows[name]
        native = _review_existing_itinerary(original, index_row, lookup, doc)
        ordered = [{'name': ref['name'], 'array_id': ref['path_array_id'], 'start_id': ref['first_end_id'],
                    'document': ref['documentname']} for ref in resolved]
        if item['description'] == native['description'] and native['saved_references'] == ordered:
            retained_itineraries.append(name)
            continue
        require(itinerary_conflict_policy is not None,
                f'Existing Itinerary {name!r} differs and would require an original replacement decision')
        if source_path is not None:
            require(PureWindowsPath(movement.string(index_row.contents[2].value)) == PureWindowsPath(source_path),
                    f'Existing Itinerary {name!r} is indexed to a different worksheet path')
        margin_count = len(_margin_members(original)[2])
        conflicts.append({
            'name': name, 'decision': itinerary_conflict_policy,
            'old_description': native['description'], 'new_description': item['description'],
            'old_start_end_id': native['saved_references'][0]['start_id'], 'new_start_end_id': item['initial_end_id'],
            'old_paths': native['saved_references'], 'new_paths': ordered,
            'old_safety_margin_count': margin_count,
            'saved_safety_margin_count': margin_count if itinerary_conflict_policy == 'keep' else 0,
        })
        if itinerary_conflict_policy != 'keep':
            written_itineraries.append(item)
    replaced_itineraries = [row['name'] for row in conflicts if row['decision'] != 'keep']
    itinerary_only = not paths and not ignored
    path_only = bool(paths) and not itineraries
    return {'paths': added_paths, 'itineraries': written_itineraries, 'worksheet_documentname': doc,
            'path_count': len(added_paths), 'itinerary_count': len(written_itineraries),
            'itinerary_conflict_policy': itinerary_conflict_policy, 'itinerary_conflicts': conflicts,
            'replaced_itineraries': replaced_itineraries,
            'itinerary_addition_count': len(written_itineraries) - len(replaced_itineraries),
            'itinerary_replacement_count': len(replaced_itineraries),
            'retained_identical_paths': retained_paths, 'retained_identical_itineraries': retained_itineraries,
            'retained_identical_path_count': len(retained_paths),
            'retained_shunting_path_declarations': retained_shuntings,
            'retained_identical_itinerary_count': len(retained_itineraries),
            **({'expected_path_spans': expected_spans,
                'reviewed_automatic_shunting_path_references': reviewed_shuntings,
                'automatic_shunting_path_references': sum('shunting_body' in row for item in written_itineraries
                                                         for row in item['paths'])}
               if reviewed_shuntings or itinerary_only or path_only else {}),
            **({'path_writes': [[0, row['first_end_id'], row['path_array_id']] for row in added_paths]}
               if path_only else {}),
            'full_stock_export_layout': bool(ignored), 'ignored_collection_counts': ignored,
            'exact_route_and_path_references_verified': True,
            'native_application_started': False, 'published': False}


def _strip_reviewed_path_additions(plan, source_worksheet, candidate_worksheet):
    before, _ = writer.load_next_compatible(source_worksheet)
    after, version = writer.load_next_compatible(candidate_worksheet)
    _, old_index = route_factory.document(before)
    _, new_index = route_factory.document(after)
    _, counts = reference_inventory(after)
    rows_by_owner = {}
    paths = {}
    for path in plan['paths']:
        rows_by_owner.setdefault(path['first_end_id'], []).append(path)
    for start, planned in rows_by_owner.items():
        owner = new_index[start]
        old = old_index[start]
        route_factory.layout(owner, 'OTEndModel', 7, route_factory.END, graphic=True)
        require(owner.contents[19].value == old.contents[19].value + len(planned),
                'Native owner Path allocation counter differs from the plan')
        container = owner.contents[17].value
        route_factory.wrapper(container, 'OTPathList')
        for row in planned:
            matches = _object_matches(owner, 17, 'OTPathList', row['name'])
            require(len(matches) == 1, 'Imported Path lacks a unique native owner')
            path = matches[0]
            info = movement.info(movement.shape(path, 'OTPath'))
            persisted = movement.mutable_array(path.contents[0].value)
            first, _, _ = _resolve_route(new_index, row['routes'][0], plan['worksheet_documentname'], row['saved_routes'][0]['array_id'])
            require(info['name'] == row['name'] and info['start_id'] == start and info['array_id'] == row['path_array_id']
                    and info['description'] == row['description'] and info['saved_references'] == row['saved_routes']
                    and len(persisted) == 1 and persisted[0] is first and counts[id(path)] >= 1,
                    'Imported Path readback differs in identity, description or ordered original Routes')
            paths[(start, row['name'])] = path
        imported_here = [paths[(start, row['name'])] for row in planned]
        members = _owner_array(owner, 17, 'OTPathList')
        require(len(members) >= len(imported_here) and
                all(actual is expected for actual, expected in zip(members[-len(imported_here):], imported_here)),
                'Native Path append order differs from the plan')
        remaining = members[:-len(imported_here)]
        if old.contents[17].value is None:
            require(not remaining, 'Native importer created an unrelated Path')
            owner.contents[17].value = None
        else:
            writer.set_elements(container.contents[0].value, remaining)
        owner.contents[19].value = old.contents[19].value

    defs = _definition_rows(after)
    replacements = set(plan.get('replaced_itineraries', ()))
    for item in plan['itineraries']:
        shuntings = {}
        for row in item['paths']:
            if 'shunting_body' not in row:
                continue
            found = _existing_itinerary_path(new_index, row, plan['worksheet_documentname'])
            require(found['path_array_id'] == row['path_array_id'] and found.get('shunting_body') == row['shunting_body'],
                    f"Saved automatic Shunting body differs in Itinerary {item['name']!r}")
            shuntings[row['first_end_id'], row['name']] = found['native']
        ref = item['paths'][0]
        key = (ref['first_end_id'], ref['name'])
        persisted = movement.mutable_array(defs[item['name']].contents[0].value)
        matched = paths.get(key, shuntings.get(key))
        if matched is None:
            (matched,) = _object_matches(new_index[key[0]], 17, 'OTPathList', key[1])
        require(len(persisted) == 1 and persisted[0] is matched,
                'Saved Itinerary does not retain exactly the native first Path it references')
        if item['name'] in replacements:
            require(not _margin_members(defs[item['name']])[2],
                    'Stock Itinerary replacement must recreate the empty safety-margin array')
    audited = writer.dump_verified(after, version)
    require(native_graph_fingerprint(after.contents[2].value) == native_graph_fingerprint(before.contents[2].value),
            'An original graphic, movement, or unrelated archive reference changed')
    return audited


class TrafitNetworkImportReadbackTools(TrenoNetworkImportReadbackTools):
    def preflight(self, args):
        _, xml = self.bound_bytes(args.xml, '.xml')
        worksheet, document = self.bound_bytes(args.worksheet, '.opentrack')
        _, index = self.bound_bytes(args.dest_catalog, '.dest')
        try:
            result = plan_trafit_import(xml, document, index, worksheet.stem,
                                       itinerary_conflict_policy=getattr(args, 'itinerary_conflict_policy', None),
                                       source_path=worksheet)
            return {**result, 'source_hashes': {name: getattr(args, name).sha256
                                               for name in ('xml', 'worksheet', 'dest_catalog')}}
        except (ValueError, KeyError, TypeError, IndexError, AttributeError, OverflowError, ElementTree.ParseError) as exc:
            raise APIError('TRAFIT_NETWORK_PREFLIGHT_REJECTED', str(exc)[:600]) from exc

    def verify(self, args):
        _, xml = self.bound_bytes(args.xml, '.xml')
        source_path, worksheet = self.bound_bytes(args.worksheet, '.opentrack')
        source_dest, catalog = self.bound_bytes(args.dest_catalog, '.dest')
        candidate_path, candidate = self.bound_bytes(args.candidate_worksheet, '.opentrack')
        candidate_dest_path, candidate_dest = self.bound_bytes(args.candidate_dest_catalog, '.dest')
        if (source_path == candidate_path or source_dest == candidate_dest_path
                or candidate_path.parent != candidate_dest_path.parent
                or source_path.name != candidate_path.name or source_dest.name != candidate_dest_path.name):
            raise APIError('TRAFIT_NETWORK_CANDIDATE_IDENTITY', 'Expected a separate candidate pair with the original filenames')
        try:
            plan = plan_trafit_import(xml, worksheet, catalog, source_path.stem,
                                     itinerary_conflict_policy=getattr(args, 'itinerary_conflict_policy', None),
                                     source_path=source_path)
            audited = _strip_reviewed_path_additions(plan, worksheet, candidate)
            result = verify_import_pair(plan, worksheet, catalog, audited, candidate_dest,
                                        str(source_path), str(candidate_path),
                                        replaced_itineraries=plan['replaced_itineraries'])
        except (ValueError, KeyError, TypeError, IndexError, AttributeError, OverflowError, ElementTree.ParseError) as exc:
            raise APIError('TRAFIT_NETWORK_READBACK_REJECTED', str(exc)[:600]) from exc
        evidence_fields = ('full_stock_export_layout', 'ignored_collection_counts',
                           'retained_identical_paths', 'retained_identical_itineraries',
                           'retained_shunting_path_declarations',
                           'retained_identical_path_count', 'retained_identical_itinerary_count',
                           'itinerary_conflict_policy', 'itinerary_conflicts', 'replaced_itineraries',
                           'itinerary_addition_count', 'itinerary_replacement_count')
        return {**result, **{key: plan[key] for key in evidence_fields},
                **({'verified_automatic_shunting_path_references': plan['automatic_shunting_path_references']}
                   if 'automatic_shunting_path_references' in plan else {}),
                'imported_paths': [{'name': row['name'], 'start_end_id': row['first_end_id'],
                                     'array_id': row['path_array_id']} for row in plan['paths']],
                'candidate_worksheet_sha256': args.candidate_worksheet.sha256,
                'candidate_dest_sha256': args.candidate_dest_catalog.sha256}


def tool_definitions(root):
    service = TrafitNetworkImportReadbackTools(root)
    return [
        ('opentrack_preflight_native_trafit_network_import',
         'Review stock trafIT XML, exact Path references and any explicit same-name Itinerary decisions.',
         PreflightNativeTrafitNetworkImport, service.preflight, True, False),
        ('opentrack_verify_native_trafit_network_import',
         'Cold read the saved worksheet and Dest catalog against exact stock two-pass trafIT import references.',
         VerifyNativeTrafitNetworkImport, service.verify, True, False),
    ]
