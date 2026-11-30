"""Build and seal the compact diamond used for original SOAP/OTD acceptance."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory

from . import native_execution as native
from .current_archive import (
    catalogs, course_factories, native_occupation_groups, route_factory, saved_geometry, writer,
)
from .current_archive.dispatching_rules_otd import route_ids
from .current_archive.multi_document import generate, operations as archive_operations
from .current_archive.multi_document.core import ident
from .current_archive.windows_publish import publish_project
from .current_archive.zero_generation import native_signal_routes, topology
from .current_archive.zero_operations import operations, run_bundle, station_binding
from .license_authorization import plain_path, require_authorization
from .runtime_throat_tools import (
    NativeArchiveRequest, _publish_native_archive, _saved_route_selectors,
)


FORMAT = 'opentrack-native-otd-diamond-v1'
DOCUMENT = 'Diamond'
WORKSHEET = 'OTDocuments/Diamond.opentrack'
RUN_FILE = 'diamond.run'
MEMBERS = {role: f'OTData/infrastructure.{role}' for role in run_bundle.CATALOG_KEYS}
LINES = {
    'A': ('AW', 'AH', 'NW', 'SE', 'AE'),
    'B': ('BW', 'BH', 'SW', 'NE', 'BE'),
}
COORDINATES = {
    'AW': (40, 260), 'AH': (150, 260), 'NW': (238, 260), 'NE': (325, 260), 'BE': (460, 260),
    'BW': (40, 370), 'BH': (150, 370), 'SW': (238, 370), 'SE': (325, 370), 'AE': (460, 370),
}
LENGTHS = (650, 100, 155, 450)
DEPARTURE_S = 37260
STOCK_MEMBER = 'OpenTrack.app/OpenTrack.exe'
DONOR_REQUEST = 'OTAI/workspaces/ParNativeGModelDualTurnoutRun_20261123/request.json'
SHAPES_MEMBER = 'OTAI/resources/native-shapes.archive'
OCCUPATION_GROUP = 'DiamondShared'


def _hashes(files):
    return {member: sha256(data).hexdigest() for member, data in files.items()}


def _donor(root):
    reference = native.read_json(native.child_path(root, DONOR_REQUEST))
    directory = native.child_path(root, reference['project_directory'])
    files = native.capture_source(directory, reference['run_file'])
    native.require(_hashes(files) == reference['source_sha256'], 'The reviewed local turnout donor changed')
    return files, native.child_path(root, SHAPES_MEMBER).read_bytes()


def _skeleton(donor, shapes):
    """Create the unconnected approach infrastructure and audited signals."""
    edges = []
    for line, chain in LINES.items():
        for index in (0, 1, 3):
            left, right = chain[index:index + 2]
            edges.append({
                'key': f'{line}-{index}', 'from': [left, 1], 'to': [right, 0],
                'length_m': LENGTHS[index], 'radius_m': 0.0, 'gradient_per_mille': 0.0,
                'track_type': 1, 'loop_type': 1, 'dlink_type': 1, 'equal_speed': True,
                'rack_rail': False, 'speeds': [{'train_type': '0', 'speed12_kmh': 60, 'speed21_kmh': 60}],
                'remark': '', 'track_name': line, 'line_name': 'DIAMOND',
            })
    worksheet, seed = topology.generate_network(donor['OTDocuments/WorksheetTurnout.opentrack'], shapes, {
        'vertices': [dict(generate.vertex(key, x), y=y) for key, (x, y) in COORDINATES.items()],
        'edges': edges,
    })
    end_ids = seed['vertex_end_ids']
    station_specs = []
    for chain in LINES.values():
        for key in (chain[0], chain[1], chain[-1]):
            x, y = COORDINATES[key]
            _, _, _, models = native_signal_routes.document(worksheet)
            worksheet, _ = native_signal_routes.build_main_signal(
                worksheet, end_id=end_ids[key][0], name=f'SIG-{key}', model_id=max(models) + 1,
                placement={'x': x, 'y': y, 'angle': 0, 'alignment_x': 1, 'alignment_y': 0},
                sight_m=500, delay_s=0, show_symbol=True, show_icon=True,
            )
        for key in (chain[0], chain[-1]):
            x, y = COORDINATES[key]
            station_specs.append(dict(
                sign=key, name=f'Diamond {key}', end_ids=[end_ids[key][0]],
                placement=generate.placement(x, y + 16), timing_point=True,
                station_type_raw=2, interlock_type_raw=4, icon_show_type_raw=1,
            ))
    worksheet, stations, _ = station_binding.bind_stations(worksheet, station_specs)
    return worksheet, stations, seed


def _build_and_search(root, staging, worksheet, seed):
    """Join the two diagonals and persist the original's own Route search."""
    source = staging / WORKSHEET.split('/')[-1]
    source.write_bytes(worksheet)
    destination = staging / 'searched' / source.name
    destination.parent.mkdir()
    end_ids = seed['vertex_end_ids']
    starts = [end_ids[chain[index]][0] for chain in LINES.values() for index in (0, 1)]

    def mutate(_bridge, client, handle):
        crossing = {}
        for line, chain in LINES.items():
            edge = client.create_edge(
                handle, end_ids[chain[2]][1], end_ids[chain[3]][0], length=LENGTHS[2],
                track_name=line, line_name='DIAMOND', equal_speed=True,
                speeds=[{'index': 0, 'speed12': 60, 'speed21': 60}],
            )
            crossing[line] = edge['edge_id']
        pair = list(crossing.values())
        before = {edge['id']: edge for edge in client.snapshot_graph(handle)['edges']}
        native.require(before[pair[0]]['element_id'] != before[pair[1]]['element_id'],
                       'The physical diagonals were not independent before adding protection')
        client.merge_elements(handle, pair)
        client.set_exclusion_link(handle, *pair)
        after = {edge['id']: edge for edge in client.snapshot_graph(handle)['edges']}
        shared = after[pair[0]]['element_id']
        native.require(after[pair[1]]['element_id'] == shared and after[pair[0]]['xlink_to_id'] == pair[1]
                       and all(before[key] == after[key] for key in before.keys() - set(pair)),
                       'Native merging did not produce the expected two-edge exclusion')
        return client.search_and_fetch_routes(handle, starts), crossing, shared

    def readback(archive, result):
        search, crossing, shared = result
        routes = _saved_route_selectors(archive, search, starts)
        native.require(routes['processed_ends'] == len(starts), 'The original did not search every requested signal End')
        return {**routes, 'crossing_edge_ids': crossing, 'shared_element': shared}

    request = NativeArchiveRequest(
        seed_archive=source.as_posix(), seed_sha256=sha256(worksheet).hexdigest(),
        output_archive=destination.as_posix(), allow_native_launch=True,
    )
    with native.native_lock():
        report = _publish_native_archive(root, request, mutate, readback)
    # The native artifact remains part of the provenance after the staging directory is cleaned.
    report.pop('output_archive')
    return destination.read_bytes(), report


def _select_route(search, ends):
    matches = [row['selector'] for row in search['routes'] if row['end_ids'] == ends]
    native.require(len(matches) == 1, f'The native search did not return one exact movement {ends}')
    return matches[0]


def _service_bundle(project, seed, native_worksheet, search, stations, donor):
    end_ids = seed['vertex_end_ids']
    document_paths = {DOCUMENT: (project / WORKSHEET).as_posix()}
    documents = {DOCUMENT: native_worksheet}
    version = writer.load_next_compatible(native_worksheet)[1]
    catalog = writer.dump_verified(generate.wrapped('OTDestInfoList', []), version)
    plan, selected = [], {}

    def sources():
        return {'document_paths': document_paths, 'complete_document_set': True,
                'expected_hashes': _hashes({**documents, '$dest_catalog': catalog})}

    for line, chain in LINES.items():
        ends = [end_ids[key][0] for key in chain]
        approach, crossing = [_select_route(search, section) for section in (ends[:2], ends[1:])]
        full_edges = [seed['edge_ids'][f'{line}-{index}'] if index != 2 else search['crossing_edge_ids'][line]
                      for index in range(4)]
        course, path, itinerary = f'DIA-{line}', f'PATH-{line}', f'IT-{line}'
        documents, receipt = archive_operations.create_path(
            documents, catalog, **sources(), name=path,
            routes=[{'document': DOCUMENT, **route} for route in (approach, crossing)],
        )
        output, _ = archive_operations.create_itinerary(
            documents, catalog, **sources(), name=itinerary, paths=[receipt['created']],
        )
        documents, catalog = output['documents'], output['catalog']
        plan.append({'course_id': course, 'train': 'REF_TRAIN', 'itinerary': itinerary, 'visits': [
            {'station_sign': chain[0], 'absolute_seconds': DEPARTURE_S},
            {'station_sign': chain[-1], 'absolute_seconds': DEPARTURE_S + 210},
        ]})
        selected[line] = {'course_id': course, 'approach_selector': approach, 'selector': crossing,
                          'itinerary': itinerary, 'path': path, 'full_end_ids': ends, 'full_edge_ids': full_edges,
                          'crossing_edge_id': search['crossing_edge_ids'][line]}

    monitored, _ = native_occupation_groups.transform(documents[DOCUMENT], DOCUMENT, [{
        'action': 'create', 'name': OCCUPATION_GROUP, 'edge_ids': list(search['crossing_edge_ids'].values()),
        'selected': True,
    }])
    catalogs_out, _ = operations.generate_service_catalogs({
        'courses_template': donor['OTData/turnout.courses'], 'timetable_template': donor['OTData/turnout.timetable'],
        'trains': donor['OTData/turnout.trains'], 'depot': donor['OTData/turnout.depot'],
        'stations': stations, 'document': monitored, 'dest': catalog, 'run_template': donor['turnout.run'],
    }, course_template_id='TURNO01', timetable_template_key='TURNO01#0',
       document_name=DOCUMENT, plan=plan, speed_type='instructional')
    timetable, timetable_version = writer.load_next_compatible(catalogs_out['timetable'])
    donor_timetable, _ = writer.load_next_compatible(donor['OTData/turnout.timetable'])
    stop_type = course_factories.timetable(donor_timetable)['TURNO01#1'].contents[10].value
    for row in plan:
        course_factories.timetable(timetable)[f"{row['course_id']}#1"].contents[10].value = stop_type
    catalogs_out['timetable'] = writer.dump_verified(timetable, timetable_version)
    files = {
        WORKSHEET: monitored, MEMBERS['dest']: catalog, MEMBERS['stations']: stations,
        **{MEMBERS[role]: donor[f'OTData/turnout.{role}'] for role in ('trains', 'depot')},
        **{MEMBERS[role]: data for role, data in catalogs_out.items()},
    }
    run, _ = run_bundle.build_run(files, catalog_paths=MEMBERS, document_paths=[WORKSHEET],
                                  execution_root=project.as_posix(), path_style='windows',
                                  train_types=['instructional'], start_time='10:20:55', stop_time='10:28:00', stop_day=0)
    files[RUN_FILE] = run + b'Output Station- & Signalpositions#1#\n'
    return files, selected


def _signal(graph, end_id):
    end = graph.model((DOCUMENT, end_id))
    signal = end.contents[11].value
    native.require(signal is not None and writer.kind(signal) == 'OTSignalModel'
                   and signal.contents[7].value is end, 'The directional terminal signal identity changed')
    return saved_geometry.model_id(signal), writer.string(signal.contents[13].value)


def _bindings(project, files, selected, shared_element):
    """Independently recover exact SOAP identities from the runnable worksheet and catalogs."""
    graph = saved_geometry.project_from(
        {DOCUMENT: files[WORKSHEET]}, {DOCUMENT: (project / WORKSHEET).as_posix()}, files[MEMBERS['dest']],
    )
    ids = route_ids(graph, 'compound')
    course_root, _ = writer.load_next_compatible(files[MEMBERS['courses']])
    course_objects = {catalogs.text(course.contents[0].value): course for course in catalogs.course_items(course_root)}
    native.require(set(course_objects) == {row['course_id'] for row in selected.values()},
                   'The final Course catalog does not contain the exact two witness trains')
    native.require(set(selected) == set(LINES), 'The two expected physical crossing lines are required')
    found = {}
    elements_by_line = {}
    for line, details in selected.items():
        crossing = details['selector']
        ordered = details['full_end_ids']
        route = graph.owned((DOCUMENT, crossing['start_id']), 'OTRoute',
                            (crossing['name'], crossing['array_id'], crossing['start_id']))
        end_keys = graph.route_view(route)
        native.require(end_keys == [(DOCUMENT, value) for value in ordered[1:]],
                       'The saved original Route has a different directional End chain')
        edge_ids = [graph.edge_between(left, right)[1] for left, right in zip(end_keys, end_keys[1:])]
        native.require(edge_ids == details['full_edge_ids'][1:], 'The saved original Route uses different physical Edges')
        element_by_edge = {}
        for edge_id in edge_ids:
            edge = graph.model((DOCUMENT, edge_id))
            element_1 = edge.contents[7].value.contents[7].value
            element_2 = edge.contents[8].value.contents[7].value
            native.require(element_1 is element_2, 'The native Edge Ends disagree on Safety Element membership')
            element_by_edge[edge_id] = saved_geometry.model_id(element_1)
        native.require(element_by_edge[details['crossing_edge_id']] == shared_element,
                       'The saved crossing lost its shared Safety Element')
        elements_by_line[line] = set(element_by_edge.values())
        start_signal, start_name = _signal(graph, ordered[1])
        end_signal, end_name = _signal(graph, ordered[-1])
        native.require((start_name, end_name) == (f'SIG-{LINES[line][1]}', f'SIG-{LINES[line][-1]}'),
                       'The original Route no longer terminates at the reviewed signals')
        matching_itineraries = [item for item in graph.dests if ident(item)[0] == details['itinerary']]
        native.require(len(matching_itineraries) == 1, 'No unambiguous saved Itinerary for the selected Course')
        journey, paths = graph.dest_view(matching_itineraries[0])
        native.require(journey == [(DOCUMENT, end_id) for end_id in ordered] and len(paths) == 1,
                       'The exact searched movement is missing from the final Itinerary')
        native.require([graph.edge_between(left, right)[1] for left, right in zip(journey, journey[1:])]
                       == details['full_edge_ids'], 'The final Itinerary uses different approach Edges')
        path_document, path_reference = paths[0]
        path_obj = graph.owned((path_document, path_reference['start_id']), 'OTPath', ident_from_ref(path_reference))
        expected_routes = [(DOCUMENT, details['approach_selector']), (DOCUMENT, crossing)]
        native.require(path_reference['name'] == details['path'] and graph.path_view(path_obj)[1] == expected_routes,
                       'The final Path did not retain the two exact native Route references')
        course = course_objects[details['course_id']]
        native.require([catalogs.text(item) for item in catalogs.array(course.contents[2].value)]
                       == [details['itinerary']], 'The saved Course uses a different Itinerary')
        found[line] = {
            **details, 'end_ids': ordered[1:], 'edge_ids': edge_ids, 'element_ids': list(element_by_edge.values()),
            'start_end_id': ordered[1], 'end_end_id': ordered[-1],
            'route_name': crossing['name'],
            'start_signal_id': start_signal, 'end_signal_id': end_signal,
            'start_signal_name': start_name, 'end_signal_name': end_name,
            'otd_route_id': ids[(DOCUMENT, crossing['start_id'], crossing['name'])],
            'approach_otd_route_id': ids[(DOCUMENT, details['approach_selector']['start_id'],
                                         details['approach_selector']['name'])],
        }
    native.require(elements_by_line['A'] & elements_by_line['B'] == {shared_element}
                   and not set(found['A']['edge_ids']) & set(found['B']['edge_ids'])
                   and found['A']['otd_route_id'] != found['B']['otd_route_id'],
                   'The final Routes are not two distinct physical tracks with one shared Safety Element')
    crossing_edges = [found[line]['crossing_edge_id'] for line in LINES]
    first, second = (graph.model((DOCUMENT, edge_id)) for edge_id in crossing_edges)
    native.require(first.contents[13].value is second and second.contents[14].value is first,
                   'The archived native crossing lost its reviewed exclusion link')
    groups = native_occupation_groups.records(graph.roots[DOCUMENT], DOCUMENT)
    native.require(any(group['name'] == OCCUPATION_GROUP and group['edge_ids'] == crossing_edges
                       and group['selected'] for group in groups), 'The original-output occupation group changed')
    return found


def ident_from_ref(reference):
    return reference['name'], reference['array_id'], reference['start_id']


def _validate_run(project, files):
    expected_members = {WORKSHEET, RUN_FILE, *MEMBERS.values()}
    native.require(set(files) == expected_members, 'The sealed Diamond has an unexpected project member')
    run = files[RUN_FILE]
    archives = {member: files[member] for member in expected_members if member != RUN_FILE}
    run_bundle.verify_archive_bindings(run, archives, catalog_paths=MEMBERS, document_paths=[WORKSHEET])
    values = dict((key, value) for key, value, _ in run_bundle.records(run) if key)
    native.require(values['Infrastructure Document'] == (project / WORKSHEET).as_posix()
                   and values['Step'] == '0.2' and values['Start Time'] == '10:20:55'
                   and values['Stop Time'] == '10:28:00', 'The final .run no longer selects the bound Diamond scenario')
    table = course_factories.timetable(writer.load_next_compatible(files[MEMBERS['timetable']])[0])
    native.require(set(table) == {f'DIA-{line}#{index}' for line in LINES for index in (0, 1)},
                   'The expected two visits per Course are required')
    for line, chain in LINES.items():
        for index, sign, clock in ((0, chain[0], '10:21:00'), (1, chain[-1], '10:24:30')):
            row = table[f'DIA-{line}#{index}']
            native.require(catalogs.text(row.contents[5].value) == sign
                           and all(catalogs.text(row.contents[slot].value) == clock for slot in (6, 7))
                           and row.contents[15].values[:2] == [0, 0],
                           'The saved original Course has a different station or timetable clock')


def _candidate_path(root, path):
    path = Path(path)
    if path.is_absolute():
        path = path.relative_to(root)
    result = native.child_path(root, path.as_posix())
    native.require(result.is_relative_to(root / 'OTAI' / 'workspaces') and plain_path(result),
                   'Use a non-redirected Diamond candidate under OTAI/workspaces')
    return result


def _expectations():
    return {'courses': [{'course_id': f'DIA-{line}', 'origin_station': f'Diamond {chain[0]}',
                        'terminal_station': f'Diamond {chain[-1]}', 'distance_m': sum(LENGTHS)}
                       for line, chain in LINES.items()]}


def _save_runnable_worksheet(root, staging, worksheet):
    source = staging / 'composed' / Path(WORKSHEET).name
    destination = staging / 'final' / source.name
    source.parent.mkdir()
    destination.parent.mkdir()
    source.write_bytes(worksheet)
    request = NativeArchiveRequest(
        seed_archive=source.as_posix(), seed_sha256=sha256(worksheet).hexdigest(),
        output_archive=destination.as_posix(), allow_native_launch=True,
    )

    def retain(_bridge, _client, _handle):
        return None

    def retained(_archive, _result):
        return {}

    with native.native_lock():
        report = _publish_native_archive(root, request, retain, retained)
    report.pop('output_archive')
    return destination.read_bytes(), report


def build_diamond_candidate(data_root: Path, output_directory: Path):
    """Launch the authorized bridge, bind both Routes and publish a fresh candidate."""
    root = Path(data_root).resolve(strict=True)
    require_authorization(root)
    output = _candidate_path(root, output_directory)
    native.require(output.parent.is_dir() and not output.exists(), 'Use a fresh candidate directory with an existing parent')
    donor, shapes = _donor(root)
    project = output / 'project'
    worksheet, stations, seed = _skeleton(donor, shapes)
    with TemporaryDirectory(prefix='otd-diamond-', dir=output.parent) as temporary:
        staging = Path(temporary)
        original_save, search = _build_and_search(root, staging, worksheet, seed)
        files, selected = _service_bundle(project, seed, original_save, search, stations, donor)
        files[WORKSHEET], final_native_save = _save_runnable_worksheet(root, staging, files[WORKSHEET])
        _validate_run(project, files)
        routes = _bindings(project, files, selected, search['shared_element'])
        source_hashes = _hashes(files)
        native_source = 'bridge/Diamond.opentrack'
        result = {
            'format': FORMAT, 'project_directory': project.relative_to(root).as_posix(), 'run_file': RUN_FILE,
            'source_sha256': source_hashes, 'document': DOCUMENT, 'worksheet_member': WORKSHEET,
            'route_id_mode': 'compound', 'shared_element': search['shared_element'], 'routes': routes,
            'occupation_group': OCCUPATION_GROUP, 'departure_time_s': DEPARTURE_S,
            'expectations': _expectations(), 'executable': STOCK_MEMBER,
            'executable_sha256': native.STOCK_EXE_SHA, 'native_search': search, 'native_archive': native_source,
            'final_native_save': final_native_save,
            'native_application_executed': True, 'native_simulation_verified': False,
        }
        published = {f'project/{name}': data for name, data in files.items()}
        published[native_source] = original_save
        published['candidate.json'] = (json.dumps(result, indent=2) + '\n').encode('utf-8')

        def check_sources():
            native.require(_donor(root) == (donor, shapes), 'The source artifacts changed during candidate creation')

        def check_bundle(bundle):
            project_files = {name.removeprefix('project/'): data for name, data in bundle.items()
                             if name.startswith('project/')}
            native.require(_hashes(project_files) == source_hashes
                           and sha256(bundle[native_source]).hexdigest() == search['output_sha256']
                           and json.loads(bundle['candidate.json']) == result, 'The atomic candidate staging differs')
            _validate_run(project, project_files)
            native.require(_bindings(project, project_files, selected, search['shared_element']) == routes,
                           'The staged OTD Route binding differs')

        publish_project(root, output, published,
                        recheck=check_sources, validate_bundle=check_bundle, empty_directories=('project/output',))
    return result


def load_diamond_candidate(data_root: Path, receipt_path: Path):
    """Fail closed if the project or its exact original Route handoff has drifted."""
    root = Path(data_root).resolve(strict=True)
    require_authorization(root)
    receipt = _candidate_path(root, receipt_path)
    record = native.read_json(receipt)
    native.require(receipt.name == 'candidate.json' and record['format'] == FORMAT
                   and record['run_file'] == RUN_FILE and record['worksheet_member'] == WORKSHEET
                   and record['document'] == DOCUMENT and record['route_id_mode'] == 'compound'
                   and record['executable'] == STOCK_MEMBER and record['executable_sha256'] == native.STOCK_EXE_SHA
                   and record['expectations'] == _expectations()
                   and record['departure_time_s'] == DEPARTURE_S and record['occupation_group'] == OCCUPATION_GROUP,
                   'The supplied receipt is not the reviewed original Diamond scope')
    project = _candidate_path(root, record['project_directory'])
    native.require(project == receipt.parent / 'project', 'The receipt and its original project are not co-located')
    files = native.capture_source(project, RUN_FILE)
    native.require(_hashes(files) == record['source_sha256'], 'The original Diamond project differs from the receipt')
    saved = record['final_native_save']
    native.require(saved['output_sha256'] == record['source_sha256'][WORKSHEET]
                   and saved['cold_archive_verified'] is True and saved['fresh_native_reopen_verified'] is True,
                   'The runnable worksheet no longer matches the verified original Save As')
    _validate_run(project, files)
    search = record['native_search']
    archived = native.child_path(receipt.parent, record['native_archive'])
    native.require(archived == receipt.parent / 'bridge' / Path(WORKSHEET).name,
                   'The original search archive is outside its declared publication member')
    archived_bytes = archived.read_bytes()
    native.require(sha256(archived_bytes).hexdigest() == search['output_sha256']
                   and search['shared_element'] == record['shared_element']
                   and search['cold_archive_verified'] is True and search['fresh_native_reopen_verified'] is True,
                   'The separately preserved native-search worksheet does not match its original receipt')
    _, models = route_factory.document(writer.load_next_compatible(archived_bytes)[0])
    selected = {}
    for line, binding in record['routes'].items():
        source_keys = ('course_id', 'approach_selector', 'selector', 'itinerary', 'path',
                       'full_end_ids', 'full_edge_ids', 'crossing_edge_id')
        selected[line] = {key: binding[key] for key in source_keys}
        ends = binding['full_end_ids']
        native.require(binding['approach_selector'] == _select_route(search, ends[:2])
                       and binding['selector'] == _select_route(search, ends[1:])
                       and binding['crossing_edge_id'] == search['crossing_edge_ids'][line],
                       'The selected OTD Route is not the exact saved search movement')
        for selector, section in ((binding['approach_selector'], ends[:2]), (binding['selector'], ends[1:])):
            owner = models[selector['start_id']]
            owned = route_factory.wrapper(owner.contents[15].value, 'OTRouteList')
            movement = [route for route in owned if ident(route) == ident_from_ref(selector)]
            native.require(len(movement) == 1 and [saved_geometry.model_id(end) for end in
                           writer.elements(movement[0].contents[0].value)] == section,
                           'The selected Route did not survive in the archived native search artifact')
    native.require(_bindings(project, files, selected, record['shared_element']) == record['routes'],
                   'The final SOAP identities could not be recovered from the sealed original archives')
    return record


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--data-root', type=Path, required=True)
    command = parser.add_subparsers(dest='command', required=True)
    command.add_parser('build').add_argument('output_directory', type=Path)
    command.add_parser('inspect').add_argument('receipt', type=Path)
    args = parser.parse_args(argv)
    action = build_diamond_candidate if args.command == 'build' else load_diamond_candidate
    path = args.output_directory if args.command == 'build' else args.receipt
    print(json.dumps(action(args.data_root, path), indent=2))


if __name__ == '__main__':
    main()
