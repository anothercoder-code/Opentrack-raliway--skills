"""Review and remove an attached current original signal and audited Route records."""

import json
from pathlib import PureWindowsPath

from . import catalogs, path_functions, route_factory, writer
from .graph_references import reference_inventory
from .incident_operations import SCHEMA as INCIDENT_LAYOUT
from .infrastructure_incidents.core import number_value
from .multi_document.core import need, ref
from .path_lifecycle_tools import edit_path_lifecycle
from .route_lifecycle_tools import edit_route_lifecycle
from .saved_geometry import _movement_manifest, model_id, project_from, selected
from .saved_halt_location import MOVABLE_STOPS
from .saved_track_replacement import _protection_manifest
from .station_operations import _snapshot
from .tools import sha


_MAIN_TYPES = {1, 2, 24, 25, 26}


def _identity(record):
    return tuple(record[key] for key in ('document', 'name', 'array_id', 'start_id'))


def _select(project, document, selection):
    end = selected(project, document, selection['end_id'], 'OTEndModel')
    signal = selected(project, document, selection['signal_id'], 'OTSignalModel')
    route_factory.layout(signal, 'OTSignalModel', 11, route_factory.SIGNAL, graphic=True)
    need(end.contents[11].value is signal and signal.contents[7].value is end,
         'Select the saved signal and its exact owning directional End')
    return end, signal


def _signal_label(project, document, signal):
    label = signal.contents[6].value
    if label is None:
        return None
    need(writer.kind(label) == 'OTLabelModel' and project.byid[document].get(model_id(label)) is label,
         'The signal has an unsupported attached graphic')
    route_factory.layout(label, 'OTLabelModel', 1,
                         ['i', 'f', 'f', 'f', 'i', 'i', '@', '@', 'ffff', '@', 'iii', '@', '@'], graphic=True)
    need(label.contents[9].value is signal and label.contents[10].values[1:] in ([0, 0], [0, 1]),
         'A nonreciprocal, generated or simulation signal label needs its owning editor')
    return label


def _incident_impacts(courses, document, signal_id, routes, paths):
    root, _ = writer.load_next_compatible(courses)
    catalogs.course_items(root)
    course_list = catalogs.array(root.contents[1].value)
    need({id(obj) for obj in writer.objects(root) if writer.kind(obj) == 'OTIncident'} == {id(row) for row in course_list},
         'An unaudited Incident owner is present in the run-bound CourseFile')
    by_key = {(row['document'].casefold(), row['start_id'], row['array_id']): row for row in routes}
    path_keys = {(row['document'].casefold(), row['start_id'], row['array_id']): row for row in paths}
    by_name = {}
    for row in routes:
        by_name.setdefault(row['name'], []).append(row)

    result = []
    for row in course_list:
        catalogs.shape(row, 'OTIncident', 12, INCIDENT_LAYOUT)
        name = catalogs.text(row.contents[0].value)
        array_id, target, kind = row.contents[5].values
        need(kind in range(1, 15), f'Unknown Incident target kind for {name!r}')
        if kind not in (2, 4, 5, 10, 11, 13):
            continue
        target_document = (PureWindowsPath(catalogs.text(row.contents[2].value)).name.casefold().removesuffix('.opentrack')
                           if kind != 13 else None)
        signal_ids = [number_value(item) for item in catalogs.array(row.contents[20].value)] if kind == 10 else [target]
        if kind in (2, 10, 11) and target_document == document.casefold() and signal_id in signal_ids:
            result.append({'name': name, 'kind': kind, 'target': 'signal', 'signal_id': signal_id})
        if kind == 5 and (affected := path_keys.get((target_document, target, array_id))) is not None:
            result.append({'name': name, 'kind': kind, 'target': 'path',
                           'path': {key: affected[key] for key in ('document', 'name', 'array_id', 'start_id')}})
        route_rows = []
        if kind == 4:
            affected = by_key.get((target_document, target, array_id))
            if affected is not None:
                route_rows = [affected]
        if kind == 13:
            names = {catalogs.text(row.contents[i].value) for i in (10, 11) if row.contents[i].value is not None}
            route_rows = [affected for name in sorted(names) for affected in by_name.get(name, ())]
        for affected in route_rows:
            result.append({'name': name, 'kind': kind, 'target': 'route',
                           'route': {key: affected[key] for key in ('document', 'name', 'array_id', 'start_id')}})
    return result


def _movement_impacts(project, before, owner, station, review_station_uses):
    affected = []
    station_uses = []
    for (kind, movement_owner, identity), (sequence, _, _) in before.items():
        if kind == 'route':
            continue
        row = {'kind': kind, 'document': movement_owner[0], 'name': identity if kind == 'shunting' else identity[0]}
        if kind != 'shunting':
            row['array_id'], row['start_id'] = identity[1:]
        if owner in sequence:
            row['relation'] = 'start' if owner == sequence[0] else 'terminal' if owner == sequence[-1] else 'interior'
            affected.append(row)
        if not review_station_uses or kind not in ('path', 'itinerary'):
            continue
        if (station is None and owner in sequence) or (station is not None and any(
                project.model(key).contents[12].value is station for key in sequence)):
            station_uses.append({key: value for key, value in row.items() if key != 'relation'})
    return affected, station_uses


def inspect_removal(documents, paths, catalog, document, selection, courses, run_bytes):
    project = project_from(documents, paths, catalog)
    end, signal = _select(project, document, selection)
    owner = project.key(end)
    signal_type, role, _ = signal.contents[8].values
    is_main = signal_type in _MAIN_TYPES
    is_buffer = route_factory.physical_buffer(end, project.model(project.related(owner)))
    before = _movement_manifest(project)
    routes = []
    for route in project.routes:
        route_owner = project.owners[id(route)]
        if writer.kind(project.model(route_owner)) != 'OTEndModel':
            continue
        sequence = project.route_view(route)
        if owner not in sequence:
            continue
        relation = 'start' if owner == sequence[0] else 'terminal' if owner == sequence[-1] else 'interior'
        disposition = 'retain_buffer_terminal' if relation == 'terminal' and is_buffer else (
            'delete' if relation in ('start', 'terminal') else 'retain_traversal')
        routes.append({'document': route_owner[0], **ref(route), 'relation': relation,
                       'disposition': disposition, 'dependent_paths': []})

    affected_routes = {_identity(row): row for row in routes}
    for path in project.paths_objects:
        _, refs = project.path_view(path)
        path_ref = {'document': project.owners[id(path)][0], **ref(path)}
        for route_doc, route_ref in refs:
            row = affected_routes.get(_identity({'document': route_doc, **route_ref}))
            if row is not None:
                row['dependent_paths'].append(path_ref)
    for row in routes:
        row['dependent_paths'].sort(key=_identity)
    routes.sort(key=_identity)

    station = end.contents[12].value
    movements, station_uses = _movement_impacts(
        project, before, owner, station, signal_type in MOVABLE_STOPS or is_main and end.contents[20].value == 2)
    route_retirements = [row for row in routes if row['disposition'] == 'delete']
    paths_for_retirement = {_identity(path): {**path, 'disposition': 'delete', 'dependent_itineraries': []}
                            for row in route_retirements for path in row['dependent_paths']}
    for itinerary in project.dests:
        _, refs = project.dest_view(itinerary)
        for path_document, path_ref in refs:
            row = paths_for_retirement.get(_identity({'document': path_document, **path_ref}))
            if row is not None:
                row['dependent_itineraries'].append(path_functions.string(itinerary.contents[1].value))
    path_retirements = sorted(paths_for_retirement.values(), key=_identity)
    for row in path_retirements:
        row['dependent_itineraries'] = sorted(set(row['dependent_itineraries']))
    incidents = _incident_impacts(courses, document, model_id(signal), route_retirements, path_retirements)
    blockers = [
        {'reason': 'dependent_itineraries_need_repair', 'path': list(_identity(row)),
         'dependent_itineraries': row['dependent_itineraries']}
        for row in path_retirements if row['dependent_itineraries']
    ]
    if route_retirements:
        rule_documents = [name for name, root in project.roots.items() if any(
            writer.kind(obj) in ('OTRouteExclusionCondition', 'OTRouteRuleSet') for obj in writer.objects(root))]
        if rule_documents:
            blockers.append({'reason': 'saved_route_rules_need_review', 'documents': sorted(rule_documents)})
    station_uses = [row for row in station_uses
                    if row['kind'] != 'path' or _identity(row) not in paths_for_retirement]
    if station_uses:
        blockers.append({'reason': 'review_station_stop_or_exit_replacement', 'movements': station_uses})
    if incidents:
        blockers.append({'reason': 'rebind_signal_or_route_incidents', 'incidents': incidents})

    root = project.roots[document]
    counts = reference_inventory(root)[1]
    label = None
    try:
        label = _signal_label(project, document, signal)
        need(counts[id(signal)] == 2 + int(label is not None), 'Signal has an unreviewed incoming object reference')
        need(counts[id(root.contents[2].value)] == 1, 'Native graphic array has an unexpected observer')
        indications = signal.contents[10].value
        need(all(field.value is None or counts[id(field.value)] == 1 for field in signal.contents[13:15])
             and (indications is None or counts[id(indications)] == counts[id(indications.contents[0].value)] == 1),
             'Signal indication, performance or coasting arrays have shared owners')
    except ValueError as error:
        blockers.append({'reason': 'unsupported_graph_observer', 'detail': str(error)})
    report = {
        'document': document, 'signal_id': model_id(signal), 'end_id': model_id(end),
        'signal_type': signal_type, 'main_role': role, 'physical_buffer': is_buffer,
        'station_id': None if station is None else model_id(station),
        'attached_label_to_detach': None if label is None else model_id(label),
        'stock_open_document_route_warning': is_main and any(row['relation'] == 'start' for row in routes),
        'routes': routes, 'dependent_path_dispositions': path_retirements,
        'other_movements': movements, 'incident_impacts': incidents,
        'blockers': blockers,
        'ready_for_audited_removal': not blockers,
    }
    hashes = {'worksheets': {name: sha(data) for name, data in documents.items()},
              'dest': sha(catalog), 'courses': sha(courses), 'run': sha(run_bytes)}
    review = json.dumps({'inputs': hashes, 'impact': report}, sort_keys=True, separators=(',', ':'),
                        ensure_ascii=False, allow_nan=False).encode('utf-8')
    return {**report, 'source_sha256': hashes, 'review_sha256': sha(review)}


def _remove_drawing(project, document, selection):
    end, signal = _select(project, document, selection)
    label = _signal_label(project, document, signal)
    root = project.roots[document]
    array = root.contents[2].value
    allowed = {(id(end), 11, 0)}
    if label is not None:
        allowed.add((id(label), 9, 0))
    baseline = _snapshot(root)
    end.contents[11].value = None
    if label is not None:
        label.contents[9].value = None
    writer.set_elements(array, [obj for obj in project.models[document] if obj is not signal])
    revised = _snapshot(root)
    need(all(baseline.get(key) == value for key, value in revised.items()
             if key[0] != id(array) and key not in allowed),
         'An unaffected native object field changed during signal removal')
    need(all(obj is not signal for obj in writer.objects(root)), 'Removed signal remains reachable in archive')
    return writer.dump_verified(root, project.versions[document])


def delete_saved_signal(documents, paths, catalog, document, operation, courses, run_bytes):
    audit = inspect_removal(documents, paths, catalog, document, operation, courses, run_bytes)
    need(audit['review_sha256'] == operation['review_sha256'], 'Signal removal impact review is stale or does not match the bound inputs')
    need(not audit['blockers'], f"Resolve the impact blockers before deleting the signal: {audit['blockers']}")
    decisions = {_identity(row): row['disposition'] for row in operation['route_dispositions']}
    need(len(decisions) == len(operation['route_dispositions'])
         and decisions == {_identity(row): row['disposition'] for row in audit['routes']},
         'Provide each exact affected Route and its reviewed disposition once')

    path_decisions = {_identity(row) for row in operation['retire_paths']}
    need(len(path_decisions) == len(operation['retire_paths'])
         and path_decisions == {_identity(row) for row in audit['dependent_path_dispositions']},
         'Provide each exact reviewed dependent Path to retire once')

    original = project_from(documents, paths, catalog)
    expected = _movement_manifest(original)
    changed = {}
    retired_paths = []
    for row in audit['dependent_path_dispositions']:
        path_doc, name, path_id, start_id = _identity(row)
        reference = {'document': path_doc, 'name': name, 'array_id': path_id, 'start_id': start_id}
        outputs, catalog_after, receipt = edit_path_lifecycle(
            {**documents, **changed}, paths, catalog, {'action': 'delete', 'path': reference, 'repairs': []}, courses)
        need(catalog_after == catalog, 'Retiring an independent Path must preserve the destination catalog')
        changed.update({name: data for name, data in outputs.items() if data != documents[name]})
        expected.pop(('path', (path_doc, start_id), (name, path_id, start_id)))
        retired_paths.append(receipt['path'])
    retired = []
    for row in audit['routes']:
        if row['disposition'] != 'delete':
            continue
        route_doc, name, route_id, start_id = _identity(row)
        reference = {'name': name, 'array_id': route_id, 'start_id': start_id}
        outputs, receipt = edit_route_lifecycle({**documents, **changed}, paths, catalog, route_doc,
                                                 reference, {'action': 'delete'}, courses)
        changed.update(outputs)
        expected.pop(('route', (route_doc, start_id), (name, route_id, start_id)))
        retired.append(receipt['before'])
    checked_routes = project_from({**documents, **changed}, paths, catalog)
    board = {name: _protection_manifest(checked_routes, name) for name in paths}
    model_ids = set(checked_routes.byid[document])
    model_ids.remove(operation['signal_id'])
    changed[document] = _remove_drawing(checked_routes, document, operation)
    checked = project_from({**documents, **changed}, paths, catalog)
    need(checked.model((document, operation['end_id'])).contents[11].value is None
         and set(checked.byid[document]) == model_ids,
         'The selected native signal and reciprocal End did not survive removal readback as expected')
    label_id = audit['attached_label_to_detach']
    if label_id is not None:
        need(checked.model((document, label_id)).contents[9].value is None, 'The retained label still has an owner')
    need(_movement_manifest(checked) == expected
         and all(_protection_manifest(checked, name) == before for name, before in board.items()),
         'A remaining movement, physical profile or interlocking reference changed')
    return changed, {
        'action': 'delete_saved_signal', 'document': document, 'signal_id': operation['signal_id'],
        'end_id': operation['end_id'], 'review_sha256': audit['review_sha256'], 'retired_routes': retired,
        'retired_paths': retired_paths,
        'retained_routes': [row for row in audit['routes'] if row['disposition'] != 'delete'],
        'detached_label_id': label_id, 'changed_documents': sorted(changed),
        'remaining_movement_count_checked': len(expected), 'destination_catalog_unchanged': True,
        'attached_signal_removed': True, 'native_execution_tested': False,
    }

