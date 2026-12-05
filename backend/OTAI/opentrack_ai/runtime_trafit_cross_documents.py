"""Stock trafIT two-pass import of Paths and Itineraries across exact worksheets."""

from collections import Counter, defaultdict
from copy import copy
from functools import partial
from xml.etree import ElementTree

from .current_archive import route_factory, writer
from .current_archive.itinerary_document_open_plan import local_shunting_open_row
from .current_archive.itinerary_edit_tools import EditableItineraryProject, _margin_members
from .current_archive.multi_document.core import f, need, ref
from .current_archive.native_archive_readback import native_graph_fingerprint
from .current_archive.trafit_network_import import (
    ItineraryConflictPolicy, parse_trafit_import, verify_exported_shunting_declaration,
)
from .runtime_treno_cross_documents import (
    NativeTrenoCrossDocumentImport, PreflightNativeTrenoCrossDocumentImport,
    TrenoCrossDocumentReadback, VerifyNativeTrenoCrossDocumentImport,
    _definitions, _import, _verify,
)


class PreflightNativeTrafitCrossDocumentImport(PreflightNativeTrenoCrossDocumentImport):
    itinerary_conflict_policy: ItineraryConflictPolicy | None = None


class VerifyNativeTrafitCrossDocumentImport(VerifyNativeTrenoCrossDocumentImport):
    itinerary_conflict_policy: ItineraryConflictPolicy | None = None


class NativeTrafitCrossDocumentImport(NativeTrenoCrossDocumentImport):
    itinerary_conflict_policy: ItineraryConflictPolicy | None = None


def _paths_by_reference(project):
    indexed, folded = {}, set()
    for path in project.paths_objects:
        document, start = project.owners[id(path)]
        identity = ref(path)
        key = document, start, identity['name']
        identity_key = document, start, identity['name'].casefold()
        need(identity_key not in folded, 'Ambiguous saved ordinary Path')
        folded.add(identity_key)
        indexed[key] = path, identity
    return indexed


def _resolve_path(project, indexed, row):
    document = row['documentname']
    start = row['first_end_id']
    name = row['name']
    match = indexed.get((document, start, name))
    need(match is not None, f'No existing ordinary Path {name!r} in {document!r} at End {start}')
    path, identity = match
    native = project.owned((document, start), 'OTPath', (name, identity['array_id'], start))
    need(native is path, 'Native Path reference does not resolve uniquely')
    nodes, routes = project.path_view(native)
    need(nodes[0] == (document, start), 'Saved ordinary Path starts at an unexpected End')
    return path, identity, nodes, routes


def _named_shunting_paths(end, name):
    return [path for path in route_factory.wrapper(end.contents[16].value, 'OTShuntingList')
            if ref(path)['name'].casefold() == name.casefold()]


def _resolve_itinerary_member(project, indexed, row):
    document, start, name = row['documentname'], row['first_end_id'], row['name']
    owner = document, start
    end = project.model(owner)
    need(writer.kind(end) in ('OTEndModel', 'OTConnModel'), 'An Itinerary Path must start at a direction End')
    shuntings = _named_shunting_paths(end, name)
    if not shuntings:
        _, identity, nodes, _ = _resolve_path(project, indexed, row)
        return identity, nodes, None

    need(len(shuntings) == 1 and not any(
        ref(path)['name'].casefold() == name.casefold()
        for path in route_factory.wrapper(end.contents[17].value, 'OTPathList')
    ), f'Ambiguous ordinary or automatic Shunting Path {name!r} in {document!r} at End {start}')
    path, = shuntings
    identity = ref(path)
    need(identity['name'] == name and project.itinerary_path(
        owner, (name, identity['array_id'], start)) is path,
        f'Automatic Shunting Path {name!r} does not match the saved owner and identity')
    nodes, _ = project.path_view(path)
    need(nodes[0] == owner, 'Automatic Shunting Path starts at an unexpected End')
    body = local_shunting_open_row(document, path, nodes)
    need(body['array_id'] >= -1 and body['start_id'] in (-1, start),
         'Unexpected saved Shunting body or reference identifiers')
    return identity, nodes, body


def _route_sequence(project, routes_by_name, references, owner):
    ends, ordered = [], []
    at = owner
    for row in references:
        doc, start, name = row['documentname'], row['first_end_id'], row['name']
        need((doc, start) == at, 'A trafIT Path Route must start at the preceding Route last direction End')
        matches = routes_by_name.get((doc, start, name.casefold()), ())
        need(len(matches) == 1, f'Absent or ambiguous ordinary Route {name!r} in {doc!r} at End {start}')
        route = matches[0]
        identity = ref(route)
        need(identity['name'] == name and project.owned(at, 'OTRoute', (name, identity['array_id'], start)) is route,
             'Ordinary Route source identity differs from the original owner list')
        segment = project.route_view(route)
        need(segment and segment[0] == at, 'Original Route expansion starts at a different direction End')
        ends.extend(segment[1:] if ends else segment)
        need(len(ends) <= 10000, 'Path exceeds the reviewed 10000-End expansion')
        ordered.append((doc, identity))
        at = segment[-1]
    need(len(ends) >= 2 and len(set(ends)) == len(ends), 'A new ordinary Path must be continuous and noncyclic')
    return ends, ordered


def _path_declarations(project, indexed, declarations):
    routes_by_name = defaultdict(list)
    for route in project.routes:
        doc, start = project.owners[id(route)]
        if writer.kind(project.model((doc, start))) == 'OTEndModel':
            routes_by_name[doc, start, ref(route)['name'].casefold()].append(route)
    existing_by_owner = defaultdict(set)
    for doc, start, name in indexed:
        existing_by_owner[doc, start].add(name.casefold())
    retained, added, seen = [], {}, set()
    retained_shuntings = 0
    allocations = Counter()
    for row in declarations:
        doc, start, name = row['documentname'], row['first_end_id'], row['name']
        folded = doc, start, name.casefold()
        need(folded not in seen, 'A trafIT Path repeats in the input')
        seen.add(folded)
        key = doc, start, name
        owner = project.model((doc, start))
        need(writer.kind(owner) == 'OTEndModel', 'A trafIT Path must start at an existing ordinary direction End')
        if 'shunting_end_chain_sha256' in row:
            identity, _, body = _resolve_itinerary_member(project, indexed, row)
            verify_exported_shunting_declaration(row, body)
            retained.append({'documentname': doc, 'name': name, 'start_end_id': start, 'array_id': identity['array_id']})
            retained_shuntings += 1
            continue
        need(not _named_shunting_paths(owner, name),
             f'Ordinary Path {name!r} collides with an automatic Shunting Path at End {start}')
        if key in indexed:
            path, identity, _, routes = _resolve_path(project, indexed, row)
            actual = [(document, route['start_id'], route['name']) for document, route in routes]
            declared = [(item['documentname'], item['first_end_id'], item['name']) for item in row['routes']]
            need(actual == declared and row['description'] == f.info(path)['description'],
                 f'Existing trafIT Path {name!r} differs from its ordered saved Routes or description')
            retained.append({'documentname': doc, 'name': name, 'start_end_id': start, 'array_id': identity['array_id']})
            continue
        need(name.casefold() not in existing_by_owner[doc, start],
             f'New Path {name!r} collides with an original owner-local name')
        ends, routes = _route_sequence(project, routes_by_name, row['routes'], (doc, start))
        allocations[doc, start] += 1
        highwater = owner.contents[19].value
        need(type(highwater) is int and highwater >= -1 and highwater + allocations[doc, start] <= 2147483647,
             'The original direction End has no available Path ID')
        added[key] = {'documentname': doc, 'name': name, 'first_end_id': start,
                      'array_id': highwater + allocations[doc, start], 'description': row['description'],
                      'runtime_end_keys': ends, 'ordered_routes': routes}
    return retained, added, retained_shuntings


def _plan(xml, project, names, *, itinerary_conflict_policy=None):
    need(itinerary_conflict_policy in (None, 'keep', 'replace', 'replace_all'),
         'Use an explicit keep, replace or replace_all Itinerary decision')
    try:
        paths, itineraries, ignored = parse_trafit_import(xml, allow_empty_paths=True)
    except ElementTree.ParseError as exc:
        raise ValueError(f'Could not parse stock trafIT XML: {exc}') from exc
    owner = names[0]
    itinerary_only = not paths and not ignored
    path_only = bool(paths) and not itineraries
    document_indices = {name: index for index, name in enumerate(names)}
    indexed_paths = _paths_by_reference(project)
    retained_paths, new_paths, retained_shuntings = _path_declarations(project, indexed_paths, paths)

    old_definitions = _definitions(project)
    casefolded = {name.casefold(): definition for name, definition in old_definitions.items()}
    need(len(casefolded) == len(old_definitions), 'Ambiguous case-insensitive existing Itinerary names')
    expected_spans = []
    retained, written, conflicts = [], [], []
    seen, itinerary_owners = set(), []
    handoffs = 0
    for incoming in itineraries:
        label = incoming['name'].casefold()
        need(label not in seen, 'Repeated Itinerary name in the raw trafIT file')
        seen.add(label)
        original = casefolded.get(label)
        first_document = incoming['paths'][0]['documentname']
        need(first_document in document_indices, 'The first Path must belong to a bound worksheet')
        incoming_paths, ordered, runtime_ends = [], [], []
        previous_document = None
        for row in incoming['paths']:
            document = row['documentname']
            start = row['first_end_id']
            planned = new_paths.get((document, start, row['name']))
            body = None
            if planned is None:
                identity, nodes, body = _resolve_itinerary_member(project, indexed_paths, row)
                need(not itinerary_only or body is None,
                     'An Itinerary-only cross-worksheet import requires existing ordinary Paths')
            else:
                identity = {'name': planned['name'], 'array_id': planned['array_id'], 'start_id': start}
                nodes = planned['runtime_end_keys']
            need(nodes[0] == (runtime_ends[-1] if runtime_ends else (first_document, start)),
                 'The next Path must share the exact direction End of the preceding cross-document Path')
            runtime_ends.extend(nodes[1:] if runtime_ends else nodes)
            need(len(runtime_ends) <= 10000, 'Itinerary exceeds the reviewed 10000-End expansion')
            last_document, last_end = nodes[-1]
            span = [identity['array_id'], last_end, document_indices[last_document]]
            if body is not None:
                span.append([body['array_id'], body['start_id'], body['end_chain_sha256']])
            expected_spans.append(span)
            handoffs += int(previous_document is not None and previous_document != document)
            previous_document = document
            ordered.append((document, identity))
            incoming_paths.append({**row, 'path_array_id': identity['array_id'],
                                   'last_documentname': last_document, 'last_end_id': last_end,
                                   **({'shunting_body': body} if body is not None else {})})
        proposed = {**incoming, 'paths': incoming_paths, 'runtime_end_keys': runtime_ends,
                    'owner_document': first_document, 'initial_end_id': incoming_paths[0]['first_end_id']}
        if original is not None:
            current_ends, current_paths = project.dest_views[id(original)]
            existing = f.info(original)
            old_owner = project.owners[id(original)][0]
            need(existing['name'] == incoming['name'], 'Existing Itinerary name casing differs')
            if (old_owner == first_document and existing['description'] == incoming['description']
                    and current_paths == ordered and current_ends == runtime_ends):
                retained.append(incoming['name'])
                continue
            need(itinerary_conflict_policy is not None,
                 f"Existing Itinerary {incoming['name']!r} differs and requires an original replacement decision")
            margin_count = len(_margin_members(original)[2])
            conflicts.append({
                'name': incoming['name'], 'decision': itinerary_conflict_policy,
                'old_owner_document': old_owner, 'new_owner_document': first_document,
                'old_description': existing['description'], 'new_description': incoming['description'],
                'old_start_end_id': current_ends[0][1], 'new_start_end_id': proposed['initial_end_id'],
                'old_paths': existing['saved_references'],
                'new_paths': [{'document': doc, **identity} for doc, identity in ordered],
                'old_safety_margin_count': margin_count,
                'saved_safety_margin_count': margin_count if itinerary_conflict_policy == 'keep' else 0,
            })
        itinerary_owners.append(document_indices[first_document])
        if original is None or itinerary_conflict_policy != 'keep':
            written.append(proposed)
    replacements = [row for row in conflicts if row['decision'] != 'keep']
    need(not itinerary_only or handoffs, 'An Itinerary-only cross-worksheet import requires an exact connector handoff')
    explicit_owners = itinerary_only or bool(conflicts) or any(itinerary_owners)
    need(handoffs or new_paths or explicit_owners or path_only,
         'A multi-worksheet request needs a native Path addition, a connector handoff or a companion Itinerary owner')
    path_writes = [[document_indices[row['documentname']], row['first_end_id'], row['array_id']]
                   for row in new_paths.values()]
    write_documents = {row['documentname'] for row in new_paths.values()}
    write_documents.update(row['owner_document'] for row in written)
    write_documents.update(row['old_owner_document'] for row in replacements)
    if not new_paths and not explicit_owners and not path_only:
        write_documents.add(owner)
    format_evidence = {
        'full_stock_export_layout': bool(ignored), 'ignored_collection_counts': ignored,
        'retained_identical_paths': retained_paths, 'retained_identical_itineraries': retained,
        'retained_identical_path_count': len(retained_paths), 'retained_identical_itinerary_count': len(retained),
        'retained_shunting_path_declarations': retained_shuntings,
    }
    if itinerary_conflict_policy is not None:
        format_evidence.update({
            'itinerary_conflict_policy': itinerary_conflict_policy, 'itinerary_conflicts': conflicts,
            'replaced_itineraries': [row['name'] for row in replacements],
            'itinerary_addition_count': len(written) - len(replacements),
            'itinerary_replacement_count': len(replacements),
            'itinerary_kept_conflict_count': len(conflicts) - len(replacements),
        })
    legacy = {'companion_document': names[1]} if len(names) == 2 else {}
    return {
        'owner_document': owner, 'companion_documents': names[1:], **legacy,
        'itinerary_count': len(written), 'path_count': len(new_paths), 'path_references': len(expected_spans),
        'cross_document_handoffs': handoffs, 'expected_path_spans': expected_spans,
        'automatic_shunting_path_references': sum('shunting_body' in row for item in written for row in item['paths']),
        'new_paths': list(new_paths.values()), 'path_writes': path_writes,
        **({'standalone_path_batch': True} if path_only else {}),
        **({'itinerary_owners': itinerary_owners} if explicit_owners else {}),
        'worksheet_write_documents': [name for name in names if name in write_documents],
        'itineraries': written, 'native_application_started': False,
        'format_evidence': format_evidence, **format_evidence,
    }


def _confirm_path_additions(plan, before, after):
    by_owner = defaultdict(list)
    indexed = _paths_by_reference(after)
    imported_paths = []
    for row, (document_index, _, _) in zip(plan['new_paths'], plan['path_writes'], strict=True):
        doc, start = row['documentname'], row['first_end_id']
        path, identity, nodes, routes = _resolve_path(after, indexed, row)
        need(identity['array_id'] == row['array_id'] and f.info(path)['description'] == row['description']
             and routes == row['ordered_routes'] and nodes == row['runtime_end_keys'],
             f"The original saved Path differs from the exact intent: {row['name']!r} in {doc!r}")
        by_owner[doc, start].append(path)
        imported_paths.append({'document_index': document_index, 'name': row['name'],
                               'start_end_id': start, 'array_id': identity['array_id']})

    # Normalize only reviewed owner slots on the parsed candidate. Any extra
    # Path, changed reference, reordered original row or changed ID survives
    # normalization and therefore differs from the source graphic array.
    for key, additions in by_owner.items():
        previous, current = before.model(key), after.model(key)
        previous_paths = previous.contents[17].value
        current_paths = current.contents[17].value
        members = route_factory.wrapper(current_paths, 'OTPathList')
        count = len(additions)
        need(len(members) >= count and all(x is y for x, y in zip(members[-count:], additions, strict=True))
             and current.contents[19].value == previous.contents[19].value + count,
             'Original Path append order or owner ID counter differs')
        if previous_paths is None:
            need(len(members) == count, 'Unreviewed owner Path membership')
            current.contents[17].value = None
        else:
            writer.set_elements(current_paths.contents[0].value, members[:-count])
        current.contents[19].value = previous.contents[19].value
    for doc, original in before.roots.items():
        saved = after.roots[doc]
        need(native_graph_fingerprint(original.contents[2].value) == native_graph_fingerprint(saved.contents[2].value),
             f'Unreviewed changes to native graph, Routes or Path membership in {doc!r}')
    return imported_paths


def _verify_trafit(plan, before, after):
    # Original Itineraries embed a first Path whose Route can reach one of
    # the modified owner Ends. Normalize the reviewed Path lists before
    # comparing their transitive archived object fingerprints.
    imported_paths = _confirm_path_additions(plan, before, after)
    replacements = set(plan.get('replaced_itineraries', ()))
    source = _definitions(before)
    definitions = _definitions(after)
    names_written = {row['name'] for row in plan['itineraries']}
    need(source.keys() & names_written == replacements, 'Itinerary writes do not match the reviewed replacements')
    need(definitions.keys() == source.keys() | names_written,
         'The resulting Itinerary bank has unexpected additions or removals')
    preserved = before
    if replacements:
        # Check the new bodies with the shared verifier against the bank that survives the stock deletions.
        preserved = copy(before)
        preserved.dests = [item for name, item in source.items() if name not in replacements]
        for name in replacements:
            need(not _margin_members(definitions[name])[2],
                 f'Stock replacement did not recreate empty safety margins for {name!r}')
    rebuilt = _verify(plan, preserved, after, check_graphics=False)
    indices = {document: index for index, document in enumerate(after.roots)}
    actual_owners = [indices[after.owners[id(definitions[row['name']])][0]] for row in plan['itineraries']]
    if 'itinerary_owners' in plan:
        expected = [indices[row['owner_document']] for row in plan['itineraries']]
        need(actual_owners == expected, 'Cold-read Itinerary owners differ from the written worksheet plan')
    counts = Counter(actual_owners)
    removed = Counter(indices[before.owners[id(source[name])][0]] for name in replacements)
    source_counts = Counter(indices[before.owners[id(item)][0]] for item in source.values())
    saved_counts = Counter(indices[after.owners[id(item)][0]] for item in definitions.values())
    need(all(saved_counts[index] == source_counts[index] + counts[index] - removed[index]
             for index in indices.values()), 'Net Itinerary count differs from the reviewed worksheet changes')
    return {
        **rebuilt, 'imported_paths': imported_paths,
        'verified_itinerary_owners': actual_owners,
        'itinerary_additions_by_document': [counts[index] for index in range(len(after.roots))],
        **({'itinerary_removals_by_document': [removed[index] for index in range(len(after.roots))]}
           if plan.get('itinerary_conflicts') else {}),
    }


class TrafitCrossDocumentReadback(TrenoCrossDocumentReadback):
    plan = staticmethod(_plan)
    verify_plan = staticmethod(_verify_trafit)
    project_type = EditableItineraryProject
    error_prefix = 'TRAFIT_CROSS_DOCUMENT'

    def _for_request(self, args):
        policy = getattr(args, 'itinerary_conflict_policy', None)
        if policy is None:
            return self
        reviewer = copy(self)
        reviewer.plan = partial(_plan, itinerary_conflict_policy=policy)
        return reviewer

    def preflight(self, args):
        return TrenoCrossDocumentReadback.preflight(self._for_request(args), args)

    def verify(self, args):
        return TrenoCrossDocumentReadback.verify(self._for_request(args), args)


def tool_definitions(root):
    reader = TrafitCrossDocumentReadback(root)
    return [
        ('opentrack_preflight_native_trafit_cross_document_import',
         'Plan exact Path owners and IDs, ordered Routes, and original Itinerary owners and handoffs.',
         PreflightNativeTrafitCrossDocumentImport, reader.preflight, True, False),
        ('opentrack_verify_native_trafit_cross_document_import',
         'Verify only approved worksheet Path additions, Itineraries and the Dest index against bound source bytes.',
         VerifyNativeTrafitCrossDocumentImport, reader.verify, True, False),
        ('opentrack_import_native_trafit_cross_document',
         'Run the original two-pass trafIT import, saving only the planned Path or Itinerary owners and associated Dest index.',
         NativeTrafitCrossDocumentImport,
         lambda args: _import(root, args, reader, trafit=True, verify_model=VerifyNativeTrafitCrossDocumentImport),
         False, False),
    ]
