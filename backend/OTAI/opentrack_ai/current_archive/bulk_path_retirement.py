"""Review and remove ordinary Paths at confirmed starts in a saved project."""

import json
from collections import Counter
from pathlib import PureWindowsPath

from . import catalogs, path_functions, route_factory, writer
from .graph_references import reference_inventory
from .itinerary_lifecycle_tools import _check_course_references, _course_bindings
from .movement_edits import _movement_project
from .multi_document.core import layout, ref
from .multi_document.operations import exclusive
from .path_lifecycle_tools import Changes, _repair_references, _saved_movements, _saved_references
from .prepare_contract.auxiliary import records
from .tools import sha


ROUTE_SIGNALS = {1, 2, 24, 25, 26}
EXT_INFO = [('OTArrayExtInfo', 0), ('OTArrayInfo', 0), ('NSObject', 0)]
require = route_factory.require


def _identity(reference):
    return tuple(reference[field] for field in ('document', 'name', 'array_id', 'start_id'))


def _path_identity(project, path):
    return {'document': project.owners[id(path)][0], **ref(path)}


def _source_paths(project, document, selected, whole_document):
    require(document in project.roots, 'Select one supplied source worksheet')
    ids = set(selected)
    require(bool(ids) != whole_document and len(ids) == len(selected),
            'Provide distinct selected Ends or explicitly confirm all starts in the worksheet')
    ends = {project.key(end)[1]: end for end in project.ends(document)}
    require(ids <= ends.keys(), 'A selected ID is not a directional End in the source worksheet')
    starts, targets = [], []
    for end_id, end in ends.items():
        if (ids and end_id not in ids) or writer.kind(end) != 'OTEndModel':
            continue
        signal = end.contents[11].value
        if signal is None or signal.contents[8].values[0] not in ROUTE_SIGNALS:
            continue
        items = route_factory.wrapper(end.contents[17].value, 'OTPathList')
        if items:
            starts.append(end_id)
            targets.extend(items)
    return starts, targets


def _reference_hits(objects, by_number, by_name, documents):
    hits = {}
    for item in objects:
        if writer.kind(item) != 'OTArrayExtInfo':
            continue
        layout(item, EXT_INFO, ['@', 'ii', '@'])
        name = path_functions.string(item.contents[0].value)
        document = path_functions.string(item.contents[2].value)
        require(document.casefold() in documents, 'An external Path reference has an unknown worksheet label')
        array_id, start_id = item.contents[1].values
        by_id = by_number.get((document.casefold(), start_id, array_id))
        by_label = by_name.get((document.casefold(), start_id, name))
        if by_id is not None or by_label is not None:
            require(by_id == by_label == (document, name, array_id, start_id),
                    'An external Path reference has conflicting number, name or worksheet identity')
            hits[id(item)] = by_id
    return hits


def _lookup_indexes(identities):
    by_number, by_name = {}, {}
    for key in identities:
        document, name, array_id, start_id = key
        by_number[document.casefold(), start_id, array_id] = key
        by_name[document.casefold(), start_id, name] = key
    return by_number, by_name


def _dependent_itineraries(project, catalog, targets):
    identities = {_identity(_path_identity(project, path)): path for path in targets}
    by_number, by_name = _lookup_indexes(identities)
    documents = {name.casefold() for name in project.roots}
    graphs = {name: reference_inventory(root) for name, root in project.roots.items()}
    hits = {name: _reference_hits(objects, by_number, by_name, documents)
            for name, (objects, _) in graphs.items()}
    allowed = {name: set() for name in project.roots}
    incoming = Counter({id(path): 1 for path in targets})
    definitions, definition_identities = {}, {}
    for dest in project.dests:
        name = path_functions.string(dest.contents[1].value)
        document = project.owners[id(dest)][0]
        first, references = dest.contents[0].value, dest.contents[4].value
        ext = [item for item in path_functions.mutable_array(references) if id(item) in hits[document]]
        if not ext:
            continue
        counts = graphs[document][1]
        require(all(counts[id(item)] == 1 for item in (dest, first, references, *ext)),
                f'Shared Itinerary definition or Path references for {name}')
        first_path = path_functions.mutable_array(first)[0]
        if id(first_path) in incoming:
            incoming[id(first_path)] += 1
        allowed[document].update(id(item) for item in ext)
        definition_identities[name] = [hits[document][id(item)] for item in ext]
        definitions[name] = {
            'name': name, 'document': document,
            'removed_paths': [_path_identity(project, identities[key]) for key in definition_identities[name]],
        }

    require(all(set(hits[name]) == allowed[name] for name in hits),
            'Unrecognised saved external Path reference outside an Itinerary')
    for key, path in identities.items():
        require(graphs[key[0]][1][id(path)] == incoming[id(path)],
                f'Unrecognised incoming Path references for {key}')

    objects, counts = reference_inventory(catalog)
    catalog_hits = _reference_hits(objects, by_number, by_name, documents)
    known = set()
    for row in route_factory.wrapper(catalog, 'OTDestInfoList'):
        name = path_functions.string(row.contents[1].value)
        if name not in definitions:
            continue
        references = row.contents[4].value
        ext = [item for item in path_functions.mutable_array(references) if id(item) in catalog_hits]
        require(all(counts[id(item)] == 1 for item in (row, references, *ext)),
                f'Shared DestInfo definition or Path references for {name}')
        require([catalog_hits[id(item)] for item in ext] == definition_identities[name],
                f'DestInfo Path references differ from the Itinerary for {name}')
        known.update(id(item) for item in ext)
    require(known == set(catalog_hits), 'Unrecognised saved external Path reference in DestInfo')
    return definitions


def _course_impact(project, courses, run, dependencies, targets):
    root, _ = writer.load_next_compatible(courses)
    course_rows = _course_bindings(root)
    require(root.contents[0].value == 17, 'Unsupported native CourseList marker')
    _check_course_references(course_rows, set(_saved_references(project)))
    uses = []
    for course_id, (_, _, values) in sorted(course_rows.items()):
        matched = sorted(dependencies.keys() & {catalogs.text(value) for value in values})
        if matched:
            uses.append({'course_id': course_id, 'itineraries': matched})

    objects = writer.objects(root)
    known_documents = {name.casefold() for name in project.roots}
    if targets:
        by_number, by_name = _lookup_indexes(_identity(row) for row in targets)
        require(not any(writer.kind(item) == 'OTPath' for item in objects)
                and not _reference_hits(objects, by_number, by_name, known_documents),
                'A run-bound CourseFile contains an unreviewed direct or external Path reference')

    events = catalogs.array(root.contents[1].value)
    stored = {id(item) for item in events}
    require(len(stored) == len(events) and stored == {
        id(item) for item in objects if writer.kind(item) == 'OTIncident'
    }, 'Run-bound Incident ownership is ambiguous or unreviewed')
    configured = [value for key, value, _ in records(run) if key == 'Incident']
    require(len(set(configured)) == len(configured), 'Duplicate run Incident binding')
    selected_events = set(configured)
    by_target = {(row['document'].casefold(), row['start_id'], row['array_id']): row for row in targets}
    affected_ids = {(start_id, array_id) for _, start_id, array_id in by_target}
    events_by_name, blockers = set(), []
    for event in events:
        path_functions.hierarchy(event, [('OTIncident', event.clazz.version), ('NSObject', 0)])
        fields = event.contents
        require(event.clazz.version in (9, 10, 11, 12) and len(fields) > 7
                and all(group.encodings == [b'@'] for group in fields[:5])
                and fields[5].encodings == [b'i'] * 3 and fields[7].encodings == [b'i'],
                'Cannot verify Path references in this native Incident layout')
        name = catalogs.text(fields[0].value)
        array_id, start_id, kind = fields[5].values
        require(name and name not in events_by_name and kind in range(1, 15),
                'An Incident has ambiguous identity or an unreviewed target kind')
        events_by_name.add(name)
        if kind != 5 or (start_id, array_id) not in affected_ids:
            continue
        document = PureWindowsPath(catalogs.text(fields[2].value)).name.casefold().removesuffix('.opentrack')
        target = by_target.get((document, start_id, array_id))
        if target is not None or document not in known_documents:
            blockers.append({
                'reason': 'path_speed_incident_rebind_required' if target else 'unresolved_path_speed_incident_worksheet',
                'name': name, 'document': document, 'start_id': start_id, 'array_id': array_id, 'path': target,
                'selected_in_run': name in selected_events, 'enabled_in_catalog': bool(fields[7].value & 1),
            })
    require(selected_events <= events_by_name, 'A run Incident binding is absent from the CourseFile')
    return uses, blockers


def _ordinary_inventory(project):
    return [(_identity(_path_identity(project, path)), project.path_view(path)) for path in project.paths_objects]


def _remove_lists(project, targets, changes):
    removed = {id(path) for path in targets}
    owners = dict.fromkeys(project.owners[id(path)] for path in targets)
    found = set()
    for document, end_id in owners:
        root = project.roots[document]
        holder = project.model((document, end_id)).contents[17].value
        exclusive(root, holder)
        array = holder.contents[0].value
        original = path_functions.mutable_array(array)
        kept = [path for path in original if id(path) not in removed]
        removed_here = {id(path) for path in original if id(path) in removed}
        require(removed_here and not (found & removed_here) and len(kept) + len(removed_here) == len(original),
                'Selected PathList does not own its reviewed Paths exactly once')
        changes.contents(root, array, kept)
        found.update(removed_here)
    require(found == removed, 'Unable to remove the complete reviewed Path set')


def retire_paths_at_starts(documents, native_paths, catalog_blob, courses, run, request, *, preview):
    project = _movement_project(documents, native_paths, catalog_blob)
    catalog, catalog_version = writer.load_next_compatible(catalog_blob)
    document = request['target_document']
    selected = request['selected_end_ids']
    whole = request['confirm_all_in_document']
    starts, targets = _source_paths(project, document, selected, whole)
    removed = [_path_identity(project, path) for path in targets]
    identities = {_identity(row) for row in removed}
    impact = _dependent_itineraries(project, catalog, targets) if targets else {}
    uses, blockers = _course_impact(project, courses, run, impact, removed)
    repairs = {item['name']: item['paths'] for item in request['repairs']}
    require(len(repairs) == len(request['repairs']), 'Supply each Itinerary repair at most once')
    require(all(_identity(reference) not in identities for refs in repairs.values() for reference in refs),
            'A replacement sequence uses a Path being removed')
    if missing := impact.keys() - repairs.keys():
        blockers.append({'reason': 'itinerary_repair_required', 'names': sorted(missing)})
    if extra := repairs.keys() - impact.keys():
        blockers.append({'reason': 'unrelated_itinerary_repair', 'names': sorted(extra)})

    source_hashes = {'run': sha(run), 'dest': sha(catalog_blob), 'courses': sha(courses),
                     'worksheets': {name: sha(raw) for name, raw in documents.items()}}
    report = {
        'operation': 'delete_at_starts', 'target_document': document, 'requested_end_ids': selected,
        'scope': 'all_path_starts_in_source_worksheet' if whole else 'selected_ends',
        'eligible_start_end_ids': starts, 'removed_paths': removed, 'removed_count': len(removed),
        'dependent_itineraries_and_dest_info': [impact[name] for name in sorted(impact)],
        'course_itinerary_references': uses, 'requested_repairs': repairs, 'blockers': blockers,
        'courses_modified': False, 'native_runtime_verified': False,
        'native_simulation_executed': False,
        'running_time_revalidation_required': bool(impact),
        'source_sha256': source_hashes, 'fresh_archive_reload_verified': False,
    }
    review = sha(json.dumps(report, ensure_ascii=False, sort_keys=True, separators=(',', ':'),
                           allow_nan=False).encode('utf-8'))
    report['review_sha256'] = review
    if not preview:
        require(review == request['review_sha256'], 'Path deletion impact review is missing or stale')
        require(not blockers, f'Resolve reviewed Path deletion blockers: {blockers}')
    if not targets or blockers:
        return {}, catalog_blob, report

    roots = (*project.roots.values(), catalog)
    baselines = [writer.fingerprint(root) for root in roots]
    expected_paths = [record for record in _ordinary_inventory(project) if record[0] not in identities]
    expected_refs = _saved_references(project)
    expected_movements = _saved_movements(project)
    changes = Changes()
    try:
        _repair_references(project, catalog, None, repairs, changes, expected_movements)
        expected_refs.update(repairs)
        _remove_lists(project, targets, changes)
        outputs = {name: writer.dump_verified(root, project.versions[name])
                   for name, root in project.roots.items() if id(root) in changes.touched}
        new_catalog = writer.dump_verified(catalog, catalog_version) if id(catalog) in changes.touched else catalog_blob
        checked = _movement_project({**documents, **outputs}, native_paths, new_catalog)
        require(_ordinary_inventory(checked) == expected_paths and checked.shunting_movements == project.shunting_movements,
                'Reload changed a preserved Path or automatic Shunting Path')
        require(_saved_references(checked) == expected_refs and _saved_movements(checked) == expected_movements,
                'Reloaded Itinerary and DestInfo differ from the reviewed repair sequences')
        require(all(checked.model((document, end_id)).contents[19].value
                    == project.model((document, end_id)).contents[19].value for end_id in starts),
                'A removed Path ID must not reset its directional End high-water counter')
    finally:
        changes.restore()
    require([writer.fingerprint(root) for root in roots] == baselines,
            'Path retirement affected an object outside the reviewed transaction')
    report['fresh_archive_reload_verified'] = True
    report['dest_catalog_changed'] = new_catalog != catalog_blob
    return outputs, new_catalog, report
