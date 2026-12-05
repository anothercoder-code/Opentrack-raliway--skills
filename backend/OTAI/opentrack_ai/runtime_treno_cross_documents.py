"""Original cross-worksheet Treno Itinerary import with independent archive readback."""

from pathlib import Path
import re
import sys

from pydantic import Field, model_validator

from .current_archive import route_factory
from .current_archive.bundle_tools import Source
from .current_archive.finite_itinerary_workflow import FiniteItineraryProject
from .current_archive.itinerary_document_open_plan import local_shunting_open_row
from .current_archive.multi_document.core import f, need, ref
from .current_archive.native_archive_readback import native_graph_fingerprint
from .current_archive.treno_network_import_preflight import (
    ItineraryConflictPolicy, TrenoNetworkCandidates, TrenoNetworkImportReadbackTools, TrenoNetworkSources,
    parse_treno_network_import,
)
from .current_archive.tools import sha
from .current_archive.treno_course_exchange import STOCK_DOCTYPE
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .native_execution import store_members
from .runtime_throat_tools import _load_bridge
from .runtime_treno_network_tools import (
    CATALOG_SUFFIXES, NativeTrenoNetworkSources, _catalog_manifest, _plain_original_path, _rebind,
    _itinerary_conflict_binding, _treno_course_references, _verify_trafit_conflict_receipt, _verify_treno_conflict_receipt,
)


MAX_WORKSHEETS = 64  # RB_MAX_DOCS in the original runtime bridge.


class PreflightNativeTrenoCrossDocumentImport(TrenoNetworkSources):
    companion_worksheet: Source | None = None
    companion_worksheets: list[Source] | None = Field(default=None, min_length=1, max_length=MAX_WORKSHEETS - 1)
    itinerary_conflict_policy: ItineraryConflictPolicy | None = None

    @model_validator(mode='after')
    def require_complete_binding(self):
        if (self.companion_worksheet is None) == (self.companion_worksheets is None):
            raise ValueError('Provide a single companion_worksheet or a complete companion_worksheets list')
        return self

    def sources(self):
        return [self.companion_worksheet] if self.companion_worksheet is not None else self.companion_worksheets or []


class VerifyNativeTrenoCrossDocumentImport(PreflightNativeTrenoCrossDocumentImport, TrenoNetworkCandidates):
    candidate_companion_worksheet: Source | None = None
    candidate_companion_worksheets: list[Source] | None = Field(
        default=None, min_length=1, max_length=MAX_WORKSHEETS - 1,
    )

    @model_validator(mode='after')
    def require_matching_candidates(self):
        if (self.candidate_companion_worksheet is None) == (self.candidate_companion_worksheets is None):
            raise ValueError('Provide a single candidate companion or a complete ordered candidate list')
        if len(self.sources()) != len(self.candidate_sources()):
            raise ValueError('Source and candidate worksheet inventories differ')
        return self

    def candidate_sources(self):
        if self.candidate_companion_worksheet is not None:
            return [self.candidate_companion_worksheet]
        return self.candidate_companion_worksheets or []


class NativeTrenoCrossDocumentImport(PreflightNativeTrenoCrossDocumentImport, NativeTrenoNetworkSources):
    pass


def _project(worksheets, catalog, *, project_type=FiniteItineraryProject):
    names = [path.stem for path, _ in worksheets]
    need(1 <= len(worksheets) <= MAX_WORKSHEETS and len({name.casefold() for name in names}) == len(worksheets),
         'Bind a complete set of 1 to 64 distinct native worksheet filenames')
    docs = {path.stem: data for path, data in worksheets}
    project = project_type(
        docs, document_paths={path.stem: path.as_posix() for path, _ in worksheets},
        expected_hashes={name: sha(data) for name, data in docs.items()},
        complete_document_set=True,
    )
    project.check_dest_catalog(catalog)
    return project


def _definitions(project):
    return {f.string(row.contents[1].value): row for row in project.dests}


TRENO_XML_HEADER = b'<?xml version="1.0" encoding="UTF-8"?>'
XML_ATTR = rb'"[^"\x00-\x1f]*"'
PATH_ROW = re.compile(rb'<path name=' + XML_ATTR + rb' documentname=' + XML_ATTR + rb' id="[0-9]+"/>')
ITINERARY_ROW = re.compile(rb'<itinerary name=' + XML_ATTR + rb'(?: description=' + XML_ATTR + rb')?>')
SECTION_ROW = re.compile(rb'</?(?:treno|itinerary|itineraries|paths)>')


def _require_native_layout(xml):
    lines = [line.removesuffix(b'\r').lstrip(b' \t') for line in xml.split(b'\n')]
    lines = [line for line in lines if line]
    need(lines and lines[0] == TRENO_XML_HEADER,
         'Use the ordinary stock UTF-8 declaration and a new line for each tag')
    body = lines[2:] if len(lines) > 1 and lines[1] == STOCK_DOCTYPE else lines[1:]
    need(all(len(line) < 8192 and (SECTION_ROW.fullmatch(line)
                                  or ITINERARY_ROW.fullmatch(line) or PATH_ROW.fullmatch(line)) for line in body),
         'Use the stock tag order and double-quoted Path attributes')


def _plan(xml, project, names, *, allow_multiple_owners=False, include_shunting=False, itinerary_conflict_policy=None,
          reuse_existing=False):
    owner = names[0]
    document_indices = {name: index for index, name in enumerate(names)}
    itineraries, ignored_paths = parse_treno_network_import(xml)
    _require_native_layout(xml)
    if reuse_existing:
        itinerary_conflict_policy = 'keep'
    need(itinerary_conflict_policy in (None, 'keep', 'replace', 'replace_all'), 'Choose an original Treno conflict decision')
    need(reuse_existing or itinerary_conflict_policy is None or not allow_multiple_owners,
         'Treno conflict decisions use one worksheet owner per import')
    existing = {}
    for name, row in _definitions(project).items():
        existing.setdefault(name.casefold(), []).append((name, row))
    seen = set()
    conflicts = []
    kept = set()
    paths_by_key = {}
    for path in project.paths_objects:
        marker = project.owners[id(path)], ref(path)['name']
        paths_by_key.setdefault(marker, []).append(path)
    ordinary = {id(path) for path in project.paths_objects}
    if include_shunting:
        for document in names:
            for end in project.ends(document):
                for path in route_factory.wrapper(end.contents[16].value, 'OTShuntingList'):
                    marker = project.owners[id(path)], ref(path)['name']
                    paths_by_key.setdefault(marker, []).append(path)
    handoffs = shunting_references = 0
    expected_spans = []
    owner_indices = []
    for ordinal, item in enumerate(itineraries, start=1):
        name = item['name'].casefold()
        need(name not in seen, f"Itinerary {item['name']!r} already exists in the bound set")
        seen.add(name)
        item_owner = item['paths'][0]['documentname']
        prior = None
        if name in existing:
            need(itinerary_conflict_policy is not None, f"Itinerary {item['name']!r} already exists in the bound set")
            matches = existing[name]
            need(len(matches) == 1 and matches[0][0] == item['name'],
                 f"Itinerary {item['name']!r} has no unambiguous exact existing name")
            prior = matches[0][1]
            prior_owner = project.owners[id(prior)][0]
            need(prior_owner == item_owner, f"Treno replacement of {item['name']!r} must keep its original owner worksheet")
            conflicts.append({'name': item['name'], 'decision': itinerary_conflict_policy,
                              'previous_ordinal': 0, 'incoming_ordinal': ordinal,
                              'previous_description': f.info(prior)['description'],
                              'incoming_description': item['description'], 'owner_document': prior_owner})
            if itinerary_conflict_policy == 'keep':
                kept.add(item['name'])
        need(item_owner in document_indices and (allow_multiple_owners or item_owner == owner),
             'The first Path must belong to its reviewed owner document')
        owner_indices.append(document_indices[item_owner])
        if allow_multiple_owners:
            item['owner_document'] = item_owner
        keys = []
        previous_doc = item_owner
        for position, row in enumerate(item['paths']):
            doc = row['documentname']
            start = doc, row['first_end_id']
            need(doc in document_indices, 'Path worksheet is outside the complete candidate set')
            need(not keys or start == keys[-1],
                 'Each next Path must share the exact preceding last End')
            choices = paths_by_key.get((start, row['name']), ())
            need(len(choices) == 1, 'Path does not resolve uniquely in its named worksheet and direction End')
            selected = choices[0]
            key = ref(selected)
            path = project.itinerary_path(start, (key['name'], key['array_id'], key['start_id']))
            need(path is selected, 'The reviewed Path differs from the name-bound original selection')
            nodes, _ = project.path_view(path)
            need(nodes[0] == start, 'The saved Path starts at a different End')
            keys.extend(nodes[1:] if keys else nodes)
            need(len(keys) <= 10000, 'Itinerary exceeds the reviewed 10000-End expansion')
            last_doc, last_id = nodes[-1]
            row.update(path_array_id=key['array_id'], last_documentname=last_doc, last_end_id=last_id)
            span = [key['array_id'], last_id, document_indices[last_doc]]
            if id(path) not in ordinary:
                need(include_shunting, 'Automatic Shunting Path outside the reviewed profile')
                body = local_shunting_open_row(doc, path, nodes)
                need(body['array_id'] >= -1 and body['start_id'] in (-1, start[1]),
                     'Unexpected saved Shunting body or reference identifiers')
                row['shunting_body'] = body
                span.append([body['array_id'], body['start_id'], body['end_chain_sha256']])
                shunting_references += 1
            expected_spans.append(span)
            handoffs += int(bool(position) and previous_doc != doc)
            previous_doc = doc
        item['initial_end_id'] = item['paths'][0]['first_end_id']
        item['runtime_end_keys'] = keys
        if reuse_existing and prior is not None:
            old_ends, old_paths = project.dest_views[id(prior)]
            proposed = [(row['documentname'], {'name': row['name'], 'array_id': row['path_array_id'],
                                               'start_id': row['first_end_id']}) for row in item['paths']]
            need(old_paths == proposed and old_ends == keys,
                 f"Existing Itinerary {item['name']!r} has a different ordered Path sequence")
    need(allow_multiple_owners or handoffs, 'At least one next Path must start across a native reciprocal connector continuation')
    single_companion = {'companion_document': names[1]} if len(names) == 2 else {}
    owner_plan = {}
    if allow_multiple_owners:
        addition_counts = [0] * len(names)
        for item, index in zip(itineraries, owner_indices, strict=True):
            if item['name'] not in kept:
                addition_counts[index] += 1
        owner_plan = {
            'itinerary_owner_indices': owner_indices,
            'itinerary_additions_by_document': addition_counts,
            'worksheet_write_documents': [name for name, count in zip(names, addition_counts, strict=True) if count],
            'automatic_shunting_path_references': sum('shunting_body' in row for item in itineraries
                                                      if item['name'] not in kept for row in item['paths']),
            'reviewed_automatic_shunting_path_references': shunting_references,
        }
    if conflicts:
        replaced = [row['name'] for row in conflicts if row['name'] not in kept]
        final = [row for row in itineraries if row['name'] not in kept]
        additions = len(final) - len(replaced)
        conflict_plan = {
            'itinerary_conflict_policy': itinerary_conflict_policy, 'itinerary_conflicts': conflicts,
            'itinerary_input_count': len(itineraries), 'itinerary_write_count': len(final),
            'itinerary_addition_count': additions, 'itinerary_replacement_count': len(replaced),
            'itinerary_kept_conflict_count': len(kept), 'existing_itinerary_conflict_count': len(conflicts),
            'replaced_existing_itineraries': replaced,
            **({'worksheet_write_documents': [owner] if final else []} if not allow_multiple_owners else {}),
            **({'retained_identical_itineraries': [row['name'] for row in conflicts]} if reuse_existing else {}),
        }
    else:
        final = itineraries
        additions = len(final)
        conflict_plan = {}
    return {
        'owner_document': owner, 'companion_documents': names[1:], **single_companion, **owner_plan,
        'itinerary_count': additions, 'path_references': len(expected_spans),
        'ignored_reference_only_path_rows': ignored_paths, 'expected_path_spans': expected_spans,
        'cross_document_handoffs': handoffs, 'itineraries': final, **conflict_plan,
        **({'reviewed_itineraries': itineraries} if reuse_existing else {}),
        'native_application_started': False,
    }


def _verify(plan, before, after, *, check_graphics=True):
    owner = plan['owner_document']
    original, candidate = _definitions(before), _definitions(after)
    imported = {row['name']: row for row in plan['itineraries']}
    replacements = set(plan.get('replaced_existing_itineraries', ()))
    need(imported.keys() & original.keys() == replacements, 'Unexpected existing native Itinerary replacement')
    need(candidate.keys() == original.keys() | imported.keys(), 'Unexpected original Itinerary additions or removals')
    for name, old in original.items():
        new = candidate[name]
        need(before.owners[id(old)][0] == after.owners[id(new)][0]
             and (name in replacements or native_graph_fingerprint(old) == native_graph_fingerprint(new)),
             f'An existing native Itinerary changed: {name}')
    if 'replaced_existing_itineraries' in plan:
        for document in before.roots:
            prior_order = [name for name, row in original.items() if before.owners[id(row)][0] == document
                           and name not in replacements]
            new_order = [name for name, item in imported.items() if item.get('owner_document', owner) == document]
            saved_order = [name for name, row in candidate.items() if after.owners[id(row)][0] == document]
            need(saved_order == [*prior_order, *new_order],
                 'Saved Treno Itinerary order differs from append and replace order')
    if check_graphics:
        for document in before.roots:
            need(native_graph_fingerprint(before.roots[document].contents[2].value)
                 == native_graph_fingerprint(after.roots[document].contents[2].value),
                 f'Physical graphics or saved Routes/Paths changed in {document!r}')
    shunting_references = 0
    for name, expected in imported.items():
        new = candidate[name]
        metadata = f.info(new)
        nodes, paths = after.dest_views[id(new)]
        wanted = [(row['documentname'], {
            'name': row['name'], 'array_id': row['path_array_id'], 'start_id': row['first_end_id'],
        }) for row in expected['paths']]
        need(after.owners[id(new)][0] == expected.get('owner_document', owner) and metadata['description'] == expected['description']
             and paths == wanted and nodes == expected['runtime_end_keys'],
             f'The original saved cross-worksheet Itinerary differs: {name}')
        for row in expected['paths']:
            if 'shunting_body' not in row:
                continue
            document, start, array_id = row['documentname'], row['first_end_id'], row['path_array_id']
            path = after.itinerary_path((document, start), (row['name'], array_id, start))
            local_nodes, _ = after.path_view(path)
            need(local_shunting_open_row(document, path, local_nodes) == row['shunting_body'],
                 f'The original saved automatic Shunting body differs in {name!r}')
            shunting_references += 1
    need(shunting_references == plan.get('automatic_shunting_path_references', 0),
         'Wrong number of readback Shunting Path references')
    written = set(plan.get('worksheet_write_documents', (owner,)))
    untouched = [doc for doc in plan['companion_documents'] if doc not in written]
    return {
        'cold_readback_verified': True, 'companion_byte_identical': len(untouched) == len(plan['companion_documents']),
        'companion_documents_byte_identical': untouched,
        'written_worksheet_documents': [doc for doc in before.roots if doc in written],
        'unchanged_worksheet_documents': [doc for doc in before.roots if doc not in written],
        'imported_itineraries': list(imported), 'path_references': plan['path_references'],
        'cross_document_handoffs': plan['cross_document_handoffs'],
        'candidate_dest_index_matches_complete_worksheet_set': True,
        **({key: plan[key] for key in ('itinerary_conflict_policy', 'itinerary_conflicts',
                                      'replaced_existing_itineraries')}
           if 'replaced_existing_itineraries' in plan else {}),
        **({'verified_automatic_shunting_path_references': shunting_references}
           if 'automatic_shunting_path_references' in plan else {}),
        'native_application_started': False,
    }


def _plan_options(args):
    policy = getattr(args, 'itinerary_conflict_policy', None)
    return {'itinerary_conflict_policy': policy} if policy is not None else {}


class TrenoCrossDocumentReadback(TrenoNetworkImportReadbackTools):
    project_type = FiniteItineraryProject
    plan = staticmethod(_plan)
    verify_plan = staticmethod(_verify)
    error_prefix = 'TRENO_CROSS_DOCUMENT'

    def source(self, args):
        _, xml = self.bound_bytes(args.xml, '.xml')
        worksheets = [self.bound_bytes(binding, '.opentrack')
                      for binding in [args.worksheet, *args.sources()]]
        dest = self.bound_bytes(args.dest_catalog, '.dest')
        return xml, worksheets, dest

    def preflight(self, args):
        xml, worksheets, (_, catalog) = self.source(args)
        try:
            names = [path.stem for path, _ in worksheets]
            plan = self.plan(xml, _project(worksheets, catalog, project_type=self.project_type), names, **_plan_options(args))
            source_hashes = {key: getattr(args, key).sha256 for key in ('xml', 'worksheet', 'dest_catalog')}
            if len(names) == 2:
                source_hashes['companion_worksheet'] = args.sources()[0].sha256
            return {**plan, 'source_hashes': source_hashes,
                    'worksheet_source_hashes': {path.stem: sha(data) for path, data in worksheets}}
        except (ValueError, KeyError, TypeError, IndexError, AttributeError, OverflowError) as exc:
            raise APIError(f'{self.error_prefix}_PREFLIGHT_REJECTED', str(exc)[:600]) from exc

    def verify(self, args):
        xml, worksheets, (source_index, catalog) = self.source(args)
        candidates = [self.bound_bytes(binding, '.opentrack')
                      for binding in [args.candidate_worksheet, *args.candidate_sources()]]
        candidate_index, index = self.bound_bytes(args.candidate_dest_catalog, '.dest')
        try:
            need(all(a.name == b.name and a != b and not a.samefile(b)
                     for (a, _), (b, _) in zip(worksheets, candidates, strict=True))
                 and source_index.name == candidate_index.name and source_index != candidate_index
                 and not source_index.samefile(candidate_index)
                 and all(path.parent == candidate_index.parent for path, _ in candidates),
                 'Candidate filenames or isolated output directory do not match')
            before = _project(worksheets, catalog, project_type=self.project_type)
            plan = self.plan(xml, before, [path.stem for path, _ in worksheets], **_plan_options(args))
            planned = set(plan.get('worksheet_write_documents', (worksheets[0][0].stem,)))
            for (source_path, original), (_, saved) in zip(worksheets, candidates, strict=True):
                if source_path.stem not in planned:
                    need(original == saved, f'An unmodified worksheet changed: {source_path.stem!r}')
                elif plan.get('path_writes') or plan.get('itinerary_owners') or 'replaced_existing_itineraries' in plan:
                    need(original != saved, f'Expected native writes did not change {source_path.stem!r}')
            after = _project(candidates, index, project_type=self.project_type)
            return {**self.verify_plan(plan, before, after), **plan.get('format_evidence', {})}
        except (ValueError, KeyError, TypeError, IndexError, AttributeError, OverflowError, OSError) as exc:
            raise APIError(f'{self.error_prefix}_READBACK_REJECTED', str(exc)[:600]) from exc


def _candidate_dependency_bindings(receipt, root, paths, source_bindings, planned, multi_write):
    rows = receipt.get('candidate_worksheet_dependencies')
    if not isinstance(rows, list) or len(rows) != len(paths):
        raise ValueError('The original worksheet dependency receipt is incomplete')
    bindings = []
    for index, (row, path, source) in enumerate(zip(rows, paths, source_bindings, strict=True), 1):
        changed = path.stem in planned
        digest = row.get('sha256')
        same_bytes = digest == source.sha256
        if (row.get('document_index') != index or Path(row.get('path') or '') != path
                or (multi_write and (row.get('source_sha256') != source.sha256 or row.get('saved') is not changed))
                or same_bytes == changed):
            raise ValueError(f'The original save receipt changed or omitted worksheet {path.stem!r}')
        bindings.append(Source(path=path.relative_to(root).as_posix(), sha256=digest))
    return bindings


def _import(root, args, review, *, trafit=False, verify_model=VerifyNativeTrenoCrossDocumentImport):
    code = review.error_prefix
    label = 'trafIT' if trafit else 'Treno'
    if sys.platform != 'win32':
        raise APIError(f'NATIVE_{code}_UNAVAILABLE', f'Original {label} import requires Windows')
    require_authorization(root)
    plan = review.preflight(args)
    xml, _ = review.bound_bytes(args.xml, '.xml')
    source_bindings = [args.worksheet, *args.sources()]
    worksheets = [review.bound_bytes(binding, '.opentrack') for binding in source_bindings]
    owner = worksheets[0][0]
    path_writes = plan.get('path_writes', [])
    itinerary_owners = plan.get('itinerary_owners') if trafit else None
    native_options = _itinerary_conflict_binding(plan)
    bind_path_writes = bool(path_writes or plan.get('standalone_path_batch'))
    explicit_writes = itinerary_owners is not None or bind_path_writes or bool(native_options)
    planned = set(plan.get('worksheet_write_documents', (owner.stem,)))
    owner_written = owner.stem in planned
    inputs = {'dest': args.dest_catalog, **args.auxiliary_catalogs}
    files = {family: review.bound_bytes(inputs[family], suffix) for family, suffix in CATALOG_SUFFIXES.items()}
    course_references = {} if trafit else _treno_course_references(plan, files['courses'][1])
    dest = files['dest'][0]
    target = review.path(args.target_directory)
    members = {path.name: data for path, data in [*worksheets, *files.values()]}
    paths = [xml, *(path for path, _ in worksheets), *(path for path, _ in files.values()),
             target, *(target / name for name in members)]
    if (len({name.casefold() for name in members}) != len(worksheets) + len(files)
            or not target.parent.is_dir() or target.exists()
            or not all(_plain_original_path(path) for path in paths)):
        raise APIError(f'{code}_TARGET', 'Use bound local ASCII sources and a new plain candidate directory')
    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher, stock = bridge_root / 'out/ot-runtime-bridge.exe', Path(root) / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError(f'NATIVE_{code}_UNAVAILABLE', 'Build the bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')
    candidates = [target / path.name for path, _ in worksheets]
    candidate_owner, candidate_dest = candidates[0], target / dest.name
    pending = target / f'{label.lower()}-cross-document-incomplete.marker'
    target_created = False
    try:
        target.mkdir()
        target_created = True
        with pending.open('xb') as marker:
            marker.write(f'{label} cross-document import and cold readback incomplete.'.encode('ascii'))
        store_members(target, members)

        with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
            live = [client.open_document(path, open_without_images=False) for path in candidates]
            _rebind(client, target, _catalog_manifest(target, files))
            native_import = client.native_trafit_network_import if trafit else client.native_treno_network_import
            receipt = native_import(
                live[0]['doc_handle'], xml_path=xml, xml_sha256=args.xml.sha256,
                source_worksheet_path=owner, source_worksheet_sha256=args.worksheet.sha256,
                source_dest_path=dest, source_dest_sha256=args.dest_catalog.sha256,
                candidate_dest_path=candidate_dest,
                worksheet_dependencies={
                    'worksheets': [
                        {'doc_handle': opened['doc_handle'], 'source_path': str(source), 'source_sha256': binding.sha256}
                        for opened, (source, _), binding in zip(live[1:], worksheets[1:], source_bindings[1:], strict=True)
                    ],
                    'expected_path_spans': plan['expected_path_spans'],
                    **({'path_writes': path_writes} if bind_path_writes else {}),
                    **({'itinerary_owners': itinerary_owners} if itinerary_owners is not None else {}),
                },
                **native_options,
            )
        flags = ('dest_saved', 'native_itineraries_verified', 'original_sources_unchanged',
                 'worksheet_dependencies_verified' if explicit_writes else 'worksheet_dependencies_unchanged',
                 'worksheet_saved' if owner_written else 'owner_worksheet_unchanged')
        reference_field = 'reviewed_path_references' if trafit else 'path_references'
        if trafit:
            flags += ('native_paths_verified', 'native_parser_called', 'native_invocation_returned', 'parser_input_sha256')
        owner_digest = receipt.get('candidate_worksheet_sha256')
        owner_bytes_unchanged = owner_digest == args.worksheet.sha256
        if (receipt.get('status') != 'imported_and_saved_pair' or not all(receipt.get(key) for key in flags)
                or receipt.get('native_cross_document_handoffs') != plan['cross_document_handoffs']
                or receipt.get(reference_field) != plan['path_references']
                or receipt.get('worksheet_saved') is not owner_written
                or (explicit_writes and owner_bytes_unchanged == owner_written)
                or Path(receipt.get('candidate_worksheet_path') or '') != candidate_owner
                or Path(receipt.get('candidate_dest_path') or '') != candidate_dest):
            raise APIError(f'{code}_NATIVE_IMPORT_UNVERIFIED',
                           'The original editor did not verify the reviewed worksheet and Dest writes', receipt)
        try:
            owner_binding = Source(path=candidate_owner.relative_to(review.root).as_posix(), sha256=owner_digest)
            companion_bindings = _candidate_dependency_bindings(
                receipt, review.root, candidates[1:], source_bindings[1:], planned, explicit_writes,
            )
        except (ValueError, KeyError, TypeError, AttributeError) as exc:
            raise APIError(f'{code}_NATIVE_IMPORT_UNVERIFIED', str(exc)[:600], receipt) from exc
        index_binding = Source(path=candidate_dest.relative_to(review.root).as_posix(),
                               sha256=receipt['candidate_dest_sha256'])
        verify_options = _plan_options(args) if native_options else {}
        verification = verify_model(
            xml=args.xml, worksheet=args.worksheet, companion_worksheets=args.sources(),
            dest_catalog=args.dest_catalog, candidate_worksheet=owner_binding,
            candidate_companion_worksheets=companion_bindings, candidate_dest_catalog=index_binding, **verify_options,
        )
        verified = review.verify(verification)
        if trafit:
            fields = ('full_stock_export_layout', 'ignored_collection_counts',
                      'retained_identical_path_count', 'retained_identical_itinerary_count')
            reviewed_shuntings = sum(len(span) == 4 for span in plan['expected_path_spans'])
            if (receipt.get('source_xml_sha256') != args.xml.sha256
                    or receipt.get('path_count') != plan['path_count']
                    or receipt.get('native_paths') != verified['imported_paths']
                    or receipt.get('itinerary_count') != plan['itinerary_count']
                    or receipt.get('native_shunting_path_references', 0) != reviewed_shuntings
                    or receipt.get('retained_shunting_path_declarations', 0) != verified['retained_shunting_path_declarations']
                    or (itinerary_owners is not None and (
                        receipt.get('native_itinerary_owners') != verified['verified_itinerary_owners']
                        or receipt.get('itinerary_additions_by_document') != verified['itinerary_additions_by_document']
                    ))
                    or any(receipt.get(field) != verified[field] for field in fields)):
                raise APIError(f'{code}_NATIVE_IMPORT_UNVERIFIED',
                               'Original trafIT counts or retained objects differ from independent readback', receipt)
            _verify_trafit_conflict_receipt(plan, receipt, code)
            if native_options and (
                receipt.get('native_reviewed_itinerary_owners') != itinerary_owners
                or receipt.get('itinerary_removals_by_document') != verified['itinerary_removals_by_document']
            ):
                raise APIError(f'{code}_NATIVE_CONFLICT_CHANGED',
                               'Original reviewed owners or removed itinerary counts differ from cold readback', receipt)
        elif native_options:
            _verify_treno_conflict_receipt(plan, receipt, args.xml.sha256)
        with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
            for path in candidates:
                client.open_document(path, open_without_images=False)
            _rebind(client, target, _catalog_manifest(target, files, index_binding.sha256))
            for path, binding in zip(candidates, [owner_binding, *companion_bindings], strict=True):
                reopened = client.adopt_open_worksheet(path, binding.sha256, require_dirty=False)
                if reopened['dirty']:
                    raise APIError(f'{code}_REOPEN_CHANGED',
                                   'An original reopened worksheet was modified or repaired')
        for family, (path, data) in files.items():
            suffix = CATALOG_SUFFIXES[family]
            review.bound_bytes(inputs[family], suffix)
            if family != 'dest':
                auxiliary = Source(path=(target / path.name).relative_to(review.root).as_posix(), sha256=sha(data))
                review.bound_bytes(auxiliary, suffix)
        review.verify(verification)
        pending.unlink()
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc), {'incomplete_candidate': str(target)} if target_created else None) from exc
    except APIError as exc:
        if not target_created:
            raise
        raise APIError(exc.code, str(exc), {'incomplete_candidate': str(target), 'evidence': exc.details}) from exc
    except (OSError, ValueError, TypeError, LookupError) as exc:
        raise APIError(f'NATIVE_{code}_IMPORT', str(exc)[:600],
                       {'incomplete_candidate': str(target)} if target_created else None) from exc
    return {**receipt, 'cold_readback': verified, 'fresh_native_reopen_verified': True,
            **({'existing_itinerary_course_references': course_references} if course_references else {}),
            'target_directory': str(target), 'native_application_started': True}


def tool_definitions(root):
    reader = TrenoCrossDocumentReadback(root)
    return [
        ('opentrack_preflight_native_treno_cross_document_import',
         'Resolve all Treno Paths and connector continuations and optionally settle same-owner Itinerary conflicts.',
         PreflightNativeTrenoCrossDocumentImport, reader.preflight, True, False),
        ('opentrack_verify_native_treno_cross_document_import',
         'Verify the original owner archive and Dest index against all unchanged dependencies and exact source Path chains.',
         VerifyNativeTrenoCrossDocumentImport, reader.verify, True, False),
        ('opentrack_import_native_treno_cross_document',
         'Run the original Treno cross-worksheet Itinerary import in an isolated candidate set and verify the outputs.',
         NativeTrenoCrossDocumentImport, lambda args: _import(root, args, reader), False, False),
    ]
