"""Read-only preflight for the stock single-worksheet Treno itinerary import."""

from pathlib import PureWindowsPath
from typing import Literal
from xml.etree import ElementTree

from ..errors import APIError
from . import path_functions as movement, route_factory, writer
from .bundle_tools import Source
from .native_archive_readback import native_graph_fingerprint
from .tools import ArchiveTools, Input, sha
from .treno_course_exchange import MAX_XML_BYTES, STOCK_DOCTYPE, require_blank
from .treno_network_exchange import read_path


MAX_IMPORT_ITINERARIES = 256
MAX_IMPORT_REFERENCES = 1000
MAX_IMPORT_TOTAL_REFERENCES = 4096
ItineraryConflictPolicy = Literal['keep', 'replace', 'replace_all']


class TrenoNetworkSources(Input):
    xml: Source
    worksheet: Source
    dest_catalog: Source


class PreflightTrenoNetworkImport(TrenoNetworkSources):
    itinerary_conflict_policy: ItineraryConflictPolicy | None = None


def read_import_itinerary(element):
    if (element.tag != 'itinerary' or 'name' not in element.attrib or not element.attrib['name'].strip()
            or set(element.attrib) - {'name', 'description'} or not 0 < len(element) <= MAX_IMPORT_REFERENCES):
        raise ValueError('Expected a named, nonempty stock Treno Itinerary')
    require_blank(element.text)
    require_blank(element.tail)
    return {
        'name': element.attrib['name'],
        'description': element.get('description', ''),
        'paths': [read_path(path) for path in element],
    }


def parse_treno_network_import(raw: bytes):
    if not 0 < len(raw) <= MAX_XML_BYTES or b'\0' in raw:
        raise ValueError('Expected a bounded Treno infrastructure XML file')
    canonical = raw.replace(STOCK_DOCTYPE, b'', 1)
    declarations = canonical.upper()
    if b'<!ENTITY' in declarations or b'<!DOCTYPE' in declarations:
        raise ValueError('Only the stock Treno DTD declaration is supported')
    try:
        root = ElementTree.fromstring(canonical.decode('utf-8-sig'))
    except (UnicodeError, ElementTree.ParseError) as exc:
        raise ValueError(f'Invalid Treno infrastructure XML: {exc}') from exc
    if (root.tag != 'treno' or root.attrib or
            tuple(item.tag for item in root) not in {('itineraries',), ('itineraries', 'paths')}):
        raise ValueError('Expected Treno Itineraries and an optional reference-only Path section')
    require_blank(root.text)
    for section in root:
        if section.attrib:
            raise ValueError('Unexpected attributes on a Treno section')
        require_blank(section.text)
        require_blank(section.tail)
    if not 0 < len(root[0]) <= MAX_IMPORT_ITINERARIES:
        raise ValueError('Expected 1 to 256 new Treno Itineraries')
    if sum(len(element) for element in root[0]) > MAX_IMPORT_TOTAL_REFERENCES:
        raise ValueError('The Treno Itinerary batch exceeds 4096 Path references')
    itineraries = [read_import_itinerary(element) for element in root[0]]
    ignored_paths = [read_path(path) for path in root[1]] if len(root) == 2 else []
    return itineraries, len(ignored_paths)


def existing_itinerary_names(root, catalog):
    wrapper = route_factory.layout(root.contents[5].value, 'OTMutableArray', 0, ['@'])
    local = movement.mutable_array(wrapper.contents[0].value)
    names = {movement.string(movement.shape(item, 'OTDest').contents[1].value).casefold() for item in local}
    for row in route_factory.wrapper(catalog, 'OTDestInfoList'):
        route_factory.layout(row, 'OTDestInfo', 1, ['i', '@', '@', 'i', '@'])
        names.add(movement.string(row.contents[1].value).casefold())
    return names


def resolve_local_path(end_index, reference, worksheet_stem):
    if reference['documentname'] != worksheet_stem:
        raise ValueError(f"Treno documentname {reference['documentname']!r} differs from {worksheet_stem!r}")
    end_id = reference['first_end_id']
    end = end_index.get(end_id)
    if end is None or writer.kind(end) != 'OTEndModel':
        raise ValueError(f'Treno Path refers to missing native End {end_id}')
    route_factory.layout(end, 'OTEndModel', 7, route_factory.END, graphic=True)
    path_list = end.contents[17].value
    paths = route_factory.wrapper(path_list, 'OTPathList') if path_list is not None else ()
    matches = [
        path for path in paths
        if movement.string(movement.shape(path, 'OTPath').contents[1].value) == reference['name']
    ]
    if len(matches) != 1:
        raise ValueError(f"Path {reference['name']!r} must resolve uniquely at original End {end_id}")
    exact = movement.info(matches[0])
    if exact['start_id'] != end_id or exact['array_id'] < 0 or not exact['saved_references']:
        raise ValueError(f"Path {reference['name']!r} has inconsistent saved native identity or members")
    return {**reference, 'path_array_id': exact['array_id']}


def _bound_source_itinerary(name, definitions, index, end_index, worksheet_stem, worksheet_path):
    folded = name.casefold()
    matches = ([key for key in definitions if key.casefold() == folded],
               [key for key in index if key.casefold() == folded])
    if worksheet_path is None or any(keys != [name] for keys in matches):
        raise ValueError(f'Itinerary {name!r} conflicts with an input or existing archive name without an exact local binding')
    worksheet = PureWindowsPath(worksheet_path)
    indexed = index[name]
    if not worksheet.is_absolute() or PureWindowsPath(movement.string(indexed.contents[2].value)) != worksheet:
        raise ValueError(f'Existing Itinerary {name!r} has an unbound DestInfo worksheet owner')
    definition = definitions[name]
    recorded = movement.info(definition)
    refs = recorded['saved_references']
    persisted = movement.mutable_array(definition.contents[0].value)
    first_path = movement.info(persisted[0]) if len(persisted) == 1 else {}
    if (not refs or refs != _index_references(indexed) or indexed.contents[0].value != 17
            or indexed.contents[3].value != refs[0]['start_id'] or first_path.get('class') != 'OTPath'
            or any(first_path.get(field) != refs[0][field] for field in ('name', 'array_id', 'start_id'))):
        raise ValueError(f'Existing Itinerary {name!r} has inconsistent archived Path identity or DestInfo')
    paths = []
    for ref in refs:
        resolved = resolve_local_path(end_index, {'name': ref['name'], 'documentname': ref['document'],
                                                  'first_end_id': ref['start_id']}, worksheet_stem)
        if resolved['path_array_id'] != ref['array_id']:
            raise ValueError(f'Existing Itinerary {name!r} has a stale Path identity')
        paths.append(resolved)
    margins = route_factory.wrapper(definition.contents[5].value, 'OTSafetyMarginArray')
    return {'name': name, 'description': recorded['description'], 'paths': paths, 'safety_margin_count': len(margins)}


def plan_single_worksheet_import(xml: bytes, worksheet: bytes, dest_catalog: bytes, worksheet_stem: str, *,
                                 itinerary_conflict_policy: ItineraryConflictPolicy | None = None,
                                 worksheet_path: str | None = None, reuse_existing=False):
    if reuse_existing:
        itinerary_conflict_policy = 'keep'
    if itinerary_conflict_policy not in (None, 'keep', 'replace', 'replace_all'):
        raise ValueError('Choose an original Treno Itinerary conflict decision')
    itineraries, ignored_path_count = parse_treno_network_import(xml)
    root, _ = writer.load_next_compatible(worksheet)
    catalog, _ = writer.load_next_compatible(dest_catalog)
    _, end_index = route_factory.document(root)
    existing_names = existing_itinerary_names(root, catalog)
    checked_paths = {}
    accepted = {}
    original_conflicts = {}
    replaced_existing = []
    source_rows = None
    conflicts = []
    incoming_names = set()
    for ordinal, itinerary in enumerate(itineraries, start=1):
        name = itinerary['name'].casefold()
        if reuse_existing and name in incoming_names:
            raise ValueError(f"Itinerary {itinerary['name']!r} repeats in the Treno bundle")
        incoming_names.add(name)
        earlier = accepted.get(name)
        if (name in existing_names or earlier is not None) and itinerary_conflict_policy is None:
            raise ValueError(f"Itinerary {itinerary['name']!r} conflicts with an input or existing archive name")
        if earlier is not None and itinerary['name'] != earlier[1]['name']:
            raise ValueError(f"Itinerary {itinerary['name']!r} conflicts with an input or existing archive name")
        if earlier is None and name in existing_names:
            if source_rows is None:
                source_rows = (_definition_rows(root), _index_rows(catalog))
            original = _bound_source_itinerary(itinerary['name'], *source_rows, end_index, worksheet_stem, worksheet_path)
            original_conflicts[name] = original
            earlier = accepted[name] = (0, original)
        resolved = []
        for reference in itinerary['paths']:
            identity = reference['documentname'], reference['first_end_id'], reference['name']
            if identity not in checked_paths:
                checked_paths[identity] = resolve_local_path(end_index, reference, worksheet_stem)
            resolved.append(checked_paths[identity])
        itinerary['paths'] = resolved
        itinerary['owner_documentname'] = resolved[0]['documentname']
        itinerary['initial_end_id'] = resolved[0]['first_end_id']
        if earlier is not None:
            previous_ordinal, previous = earlier
            if reuse_existing and previous['paths'] != itinerary['paths']:
                raise ValueError(f"Existing Itinerary {itinerary['name']!r} has a different ordered Path sequence")
            conflicts.append({
                'name': itinerary['name'], 'decision': itinerary_conflict_policy,
                'incoming_ordinal': ordinal, 'previous_ordinal': previous_ordinal,
                'incoming_description': itinerary['description'], 'previous_description': previous['description'],
            })
            if itinerary_conflict_policy == 'keep':
                continue
            if previous_ordinal == 0:
                replaced_existing.append(itinerary['name'])
            del accepted[name]
        accepted[name] = (ordinal, itinerary)
    final = [itinerary for ordinal, itinerary in accepted.values() if ordinal != 0]
    additions = len(final) - len(replaced_existing)
    conflict_details = {}
    if conflicts:
        kept = len(conflicts) if itinerary_conflict_policy == 'keep' else 0
        operation_changes = []
        for itinerary in final:
            original = original_conflicts.get(itinerary['name'].casefold())
            if original and (original['paths'] != itinerary['paths'] or original['safety_margin_count']):
                operation_changes.append(itinerary['name'])
        conflict_details = {
            'itinerary_conflict_policy': itinerary_conflict_policy, 'itinerary_conflicts': conflicts,
            'itinerary_input_count': len(itineraries), 'itinerary_addition_count': additions,
            'itinerary_write_count': len(final), 'replaced_existing_itineraries': replaced_existing,
            'existing_itinerary_conflict_count': sum(row['previous_ordinal'] == 0 for row in conflicts),
            'existing_itineraries_with_operation_changes': operation_changes,
            'itinerary_replacement_count': len(conflicts) - kept, 'itinerary_kept_conflict_count': kept,
            'path_references': sum(len(row['paths']) for row in itineraries),
            **({'retained_identical_itineraries': [row['name'] for row in conflicts]} if reuse_existing else {}),
        }
    return {
        'additive_references_bound': not replaced_existing,
        'worksheet_documentname': worksheet_stem,
        'itinerary_count': additions,
        'ignored_reference_only_path_rows': ignored_path_count,
        'itineraries': final,
        **({'reviewed_itineraries': itineraries} if reuse_existing else {}),
        'route_continuity_verified': False,
        'native_application_started': False,
        'published': False,
        **conflict_details,
    }


class TrenoNetworkImportPreflightTools(ArchiveTools):
    def bound_bytes(self, source, extension):
        path = self.path(source.path)
        if path.suffix.casefold() != extension:
            raise APIError('TRENO_NETWORK_IMPORT_EXTENSION', f'Expected file extension {extension}')
        data = self.secure_bytes(path)
        if sha(data) != source.sha256:
            raise APIError('SOURCE_CHANGED', 'A Treno network import input differs from its SHA-256')
        return path, data

    def preflight(self, args):
        _, xml = self.bound_bytes(args.xml, '.xml')
        worksheet_path, worksheet = self.bound_bytes(args.worksheet, '.opentrack')
        _, dest_catalog = self.bound_bytes(args.dest_catalog, '.dest')
        try:
            result = plan_single_worksheet_import(xml, worksheet, dest_catalog, worksheet_path.stem,
                                                  itinerary_conflict_policy=args.itinerary_conflict_policy,
                                                  worksheet_path=str(worksheet_path))
        except (ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError) as exc:
            raise APIError('TRENO_NETWORK_IMPORT_UNVERIFIED', str(exc)[:600]) from exc
        return {
            **result,
            'source_hashes': {
                'xml': args.xml.sha256,
                'worksheet': args.worksheet.sha256,
                'dest_catalog': args.dest_catalog.sha256,
            },
        }


class TrenoNetworkCandidates(TrenoNetworkSources):
    candidate_worksheet: Source
    candidate_dest_catalog: Source


class VerifyTrenoNetworkImport(TrenoNetworkCandidates, PreflightTrenoNetworkImport):
    pass


def _definition_rows(root):
    wrapper = route_factory.layout(root.contents[5].value, 'OTMutableArray', 0, ['@'])
    rows = movement.mutable_array(wrapper.contents[0].value)
    result = {movement.string(movement.shape(item, 'OTDest').contents[1].value): item for item in rows}
    if len(result) != len(rows):
        raise ValueError('An archive contains duplicate Itinerary definition names')
    return result


def _index_rows(root):
    rows = route_factory.wrapper(root, 'OTDestInfoList')
    result = {}
    for row in rows:
        route_factory.layout(row, 'OTDestInfo', 1, ['i', '@', '@', 'i', '@'])
        name = movement.string(row.contents[1].value)
        if not name or name in result:
            raise ValueError('An archive contains an empty or duplicate DestInfo name')
        result[name] = row
    return result


def _index_references(row):
    references = []
    for ref in movement.mutable_array(row.contents[4].value):
        movement.hierarchy(ref, [('OTArrayExtInfo', 0), ('OTArrayInfo', 0), ('NSObject', 0)])
        if [b''.join(group.encodings) for group in ref.contents] != [b'@', b'ii', b'@']:
            raise ValueError('Unexpected original DestInfo Path reference layout')
        array_id, start_id = ref.contents[1].values
        references.append({
            'name': movement.string(ref.contents[0].value),
            'array_id': array_id,
            'start_id': start_id,
            'document': movement.string(ref.contents[2].value),
        })
    return references


def verify_import_pair(plan, source_worksheet, source_catalog, candidate_worksheet, candidate_catalog,
                       source_path, candidate_path, *, replaced_itineraries=()):
    before, _ = writer.load_next_compatible(source_worksheet)
    after, _ = writer.load_next_compatible(candidate_worksheet)
    index_before, _ = writer.load_next_compatible(source_catalog)
    index_after, _ = writer.load_next_compatible(candidate_catalog)
    route_factory.document(after)
    old_defs, new_defs = _definition_rows(before), _definition_rows(after)
    old_index, new_index = _index_rows(index_before), _index_rows(index_after)
    imported = {row['name']: row for row in plan['itineraries']}
    replacements = set(replaced_itineraries)
    if not old_defs.keys() <= old_index.keys():
        raise ValueError('The original DestInfo index omits a local worksheet Itinerary')
    if not replacements <= imported.keys() & old_defs.keys() or imported.keys() & old_index.keys() != replacements:
        raise ValueError('Itinerary writes do not match the reviewed replacements')
    if new_defs.keys() != old_defs.keys() | imported.keys() or new_index.keys() != old_index.keys() | imported.keys():
        raise ValueError('Saved worksheet and index inventories differ from the reviewed plan')
    if 'itinerary_input_count' in plan:
        if list(new_defs) != [*(name for name in old_defs if name not in replacements), *imported]:
            raise ValueError('Saved worksheet Itinerary order differs from the original append and replace sequence')
        if not imported and source_worksheet != candidate_worksheet:
            raise ValueError('Keeping all original Itineraries must preserve worksheet bytes')
    original_reference = PureWindowsPath(source_path)
    candidate_reference = PureWindowsPath(candidate_path)
    rebound = []
    for name, prior in old_index.items():
        saved = new_index[name]
        if name in old_defs:
            previous_path = PureWindowsPath(movement.string(prior.contents[2].value))
            saved_path = PureWindowsPath(movement.string(saved.contents[2].value))
            if (previous_path not in (original_reference, candidate_reference) or saved_path != candidate_reference
                    or (name not in replacements and (prior.contents[0].value != saved.contents[0].value
                        or prior.contents[3].value != saved.contents[3].value
                        or _index_references(prior) != _index_references(saved)))):
                raise ValueError(f'Existing local index row {name!r} changed outside its worksheet path')
            if previous_path == original_reference:
                rebound.append(name)
        elif writer.fingerprint(prior) != writer.fingerprint(saved):
            raise ValueError(f'Unrelated DestInfo index row {name!r} changed')

    for name, expected in imported.items():
        definition = movement.info(new_defs[name])
        saved = new_index[name]
        ordered = [{
            'name': ref['name'], 'array_id': ref['path_array_id'],
            'start_id': ref['first_end_id'], 'document': ref['documentname'],
        } for ref in expected['paths']]
        persisted = movement.mutable_array(new_defs[name].contents[0].value)
        first_path = movement.info(persisted[0]) if len(persisted) == 1 else {}
        if (definition['description'] != expected['description'] or definition['saved_references'] != ordered
                or first_path.get('class') != 'OTPath'
                or any(first_path.get(key) != ordered[0][key] for key in ('name', 'array_id', 'start_id'))
                or saved.contents[0].value != 17
                or saved.contents[3].value != expected['initial_end_id']
                or _index_references(saved) != ordered
                or PureWindowsPath(movement.string(saved.contents[2].value)) != candidate_reference):
            raise ValueError(f'Imported Itinerary {name!r} differs across the saved definition and index')
    # Normalize only archiver representation after verifying references on the decoded originals.
    if any(native_graph_fingerprint(item) != native_graph_fingerprint(new_defs[name])
           for name, item in old_defs.items() if name not in replacements):
        raise ValueError('An existing worksheet Itinerary changed')
    if native_graph_fingerprint(before.contents[2].value) != native_graph_fingerprint(after.contents[2].value):
        raise ValueError('The stock candidate changed the saved graphic array')
    return {
        'cold_readback_verified': True,
        'associated_candidate_path_verified': True,
        'imported_itineraries': list(imported),
        'rebound_existing_dest_rows': rebound,
        'native_application_started': False,
    }


class TrenoNetworkImportReadbackTools(TrenoNetworkImportPreflightTools):
    def verify(self, args):
        _, xml = self.bound_bytes(args.xml, '.xml')
        source_path, worksheet = self.bound_bytes(args.worksheet, '.opentrack')
        source_dest_path, catalog = self.bound_bytes(args.dest_catalog, '.dest')
        candidate_path, candidate = self.bound_bytes(args.candidate_worksheet, '.opentrack')
        candidate_dest_path, candidate_dest = self.bound_bytes(args.candidate_dest_catalog, '.dest')
        if (source_path == candidate_path or source_dest_path == candidate_dest_path
                or candidate_path.parent != candidate_dest_path.parent
                or source_path.name != candidate_path.name or source_dest_path.name != candidate_dest_path.name):
            raise APIError('TRENO_NETWORK_CANDIDATE_IDENTITY', 'Expected a distinct candidate pair with the original filenames')
        try:
            plan = plan_single_worksheet_import(xml, worksheet, catalog, source_path.stem,
                                                itinerary_conflict_policy=args.itinerary_conflict_policy,
                                                worksheet_path=str(source_path))
            detail = verify_import_pair(plan, worksheet, catalog, candidate, candidate_dest,
                                        str(source_path), str(candidate_path),
                                        replaced_itineraries=plan.get('replaced_existing_itineraries', ()))
        except (ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError) as exc:
            raise APIError('TRENO_NETWORK_IMPORT_UNVERIFIED', str(exc)[:600]) from exc
        return {
            **detail,
            **{name: plan[name] for name in ('itinerary_conflict_policy', 'itinerary_conflicts',
                                            'replaced_existing_itineraries') if name in plan},
            'candidate_worksheet_sha256': args.candidate_worksheet.sha256,
            'candidate_dest_sha256': args.candidate_dest_catalog.sha256,
        }


def tool_definitions(root):
    return [
        (
            'opentrack_preflight_treno_network_import',
            'Bind stock Treno XML to exact saved Path identities and optionally settle local Itinerary conflicts in order.',
            PreflightTrenoNetworkImport,
            TrenoNetworkImportPreflightTools(root).preflight,
            True,
            False,
        ),
        (
            'opentrack_verify_treno_network_import',
            'Independently read back stock Treno import into a coordinated candidate worksheet and Dest index.',
            VerifyTrenoNetworkImport,
            TrenoNetworkImportReadbackTools(root).verify,
            True,
            False,
        ),
    ]
