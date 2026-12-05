"""Publish an additive Treno import as one candidate set."""

from html import escape
import json
from pathlib import Path, PureWindowsPath
import sys
from tempfile import mkdtemp
from time import monotonic, sleep
from typing import Annotated, Literal
from xml.etree import ElementTree

from pydantic import Field, StrictInt, model_validator

from .current_archive import catalogs, named_distributions, route_factory, station_exchange, writer
from .current_archive.bundle_tools import Source
from .current_archive.course_factories import timetable
from .current_archive.itinerary_document_open_plan import MAX_BRIDGE_REQUEST
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.project_workflow.relocation import _absolute, relocate_destination_catalog
from .current_archive.tools import Input, sha
from .current_archive.treno_bundle_exchange import parse_treno_bundle
from .current_archive.treno_course_distribution_import import (
    combined_import_readback, parse_combined_source, require_empty_unlinked_first_visit,
)
from .current_archive.treno_course_exchange import STOCK_DOCTYPE
from .current_archive.treno_network_exchange import path_key
from .current_archive.treno_network_import_preflight import (
    TrenoNetworkImportReadbackTools,
    _definition_rows,
    _index_rows,
    plan_single_worksheet_import,
    resolve_local_path,
    verify_import_pair,
)
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .native_execution import store_members
from .runtime_throat_tools import _load_bridge
from .runtime_treno_cross_documents import (
    MAX_WORKSHEETS,
    _candidate_dependency_bindings,
    _definitions as _cross_definitions,
    _plan as _cross_plan,
    _project as _cross_project,
    _verify as _cross_verify,
)
from .runtime_treno_network_tools import (
    CATALOG_SUFFIXES, _catalog_manifest, _itinerary_conflict_binding, _plain_original_path, _rebind,
    _verify_treno_conflict_receipt,
)


CatalogFamily = Literal['dest', 'depot', 'trains', 'courses', 'stations', 'timetable']
XML_HEADER = b'<?xml version="1.0" encoding="UTF-8"?>\n' + STOCK_DOCTYPE + b'\n<treno>\n'
XML_CLOSE = b'</treno>\n'
ATTRIBUTE_ORDER = {
    'course': ('courseID', 'description', 'comment', 'kind', 'train', 'speedType', 'entrySpeed',
               'onTimePerf', 'delayedPerf', 'routeReservation', 'startDistribution'),
    'distribution': ('name', 'type'),
    'step': ('from', 'to', 'percentage'),
    'itinerary': ('name', 'priority', 'description'),
    'path': ('name', 'documentname', 'id'),
}


class PreflightNativeTrenoBundleImport(Input):
    xml: Source
    worksheet: Source
    companion_worksheets: list[Source] | None = Field(default=None, min_length=1, max_length=MAX_WORKSHEETS - 1)
    catalogs: dict[CatalogFamily, Source] = Field(min_length=6, max_length=6)


class NativeTrenoBundleImport(PreflightNativeTrenoBundleImport):
    target_directory: str
    allow_native_launch: Literal[True]
    confirmation: Literal['keep_existing'] | None = None
    confirmation_timeout_s: Annotated[StrictInt, Field(ge=15, le=900)] = 180

    @model_validator(mode='before')
    @classmethod
    def allow_original_process(cls, values):
        if isinstance(values, dict) and values.get('allow_native_launch') is not True:
            raise ValueError('Explicitly set allow_native_launch=true')
        return values


def _need(condition, message):
    if not condition:
        raise ValueError(message)


def _line_escape(value):
    return escape(value, quote=True).replace('\t', '&#9;').replace('\r', '&#13;').replace('\n', '&#10;')


def _lines(element, depth=0):
    attrs = ''.join(f' {key}="{_line_escape(element.attrib[key])}"'
                    for key in ATTRIBUTE_ORDER.get(element.tag, ()) if key in element.attrib)
    _need(set(element.attrib) <= set(ATTRIBUTE_ORDER.get(element.tag, ())),
          f'Unreviewed attributes on Treno {element.tag}')
    indent = '\t' * depth
    if element.tag in ('path', 'step') or element.tag == 'itinerary' and 'priority' in element.attrib:
        return [f'{indent}<{element.tag}{attrs}/>']
    body = [f'{indent}<{element.tag}{attrs}>']
    for child in element:
        body.extend(_lines(child, depth + 1))
    body.append(f'{indent}</{element.tag}>')
    return body


def _projections(raw):
    records = parse_treno_bundle(raw)
    root = ElementTree.fromstring(raw.replace(STOCK_DOCTYPE, b'', 1).decode('utf-8-sig'))

    def write(sections):
        rows = [line.encode('utf-8') + b'\n' for section in sections for line in _lines(section, 1)]
        _need(all(len(line) < 8192 for line in rows), 'A projected Treno XML record exceeds the original bridge line bound')
        return XML_HEADER + b''.join(rows) + XML_CLOSE

    return records, write(root[:2]), write(root[2:])


def _input_data(review, args):
    xml = review.bound_bytes(args.xml, '.xml')
    worksheets = [review.bound_bytes(source, '.opentrack') for source in [args.worksheet, *(args.companion_worksheets or [])]]
    catalog_data = {
        family: review.bound_bytes(args.catalogs[family], suffix) for family, suffix in CATALOG_SUFFIXES.items()
    }
    return xml, worksheets, catalog_data


def _read_archive(data):
    return writer.load_next_compatible(data)[0]


def _portable_members(members):
    for name, blob in members.items():
        if Path(name).suffix.casefold() != '.dest':
            _need(not any(_absolute(writer.string(obj)) for obj in catalogs.native_strings(_read_archive(blob))),
                  f'Unbound absolute archive reference in {name}')


def _references_saved_shunting(stem, ends, itineraries):
    shunting_names = {}
    for item in itineraries:
        for reference in item['paths']:
            start = reference['first_end_id']
            if reference['documentname'] != stem:
                continue
            if start not in shunting_names:
                end = ends.get(start)
                paths = ()
                if writer.kind(end) == 'OTEndModel' and len(end.contents) > 16:
                    wrapper = end.contents[16].value
                    if wrapper is not None:
                        paths = route_factory.wrapper(wrapper, 'OTShuntingList')
                shunting_names[start] = {writer.string(path.contents[1].value) for path in paths}
            if reference['name'] in shunting_names[start]:
                return True
    return False


def _plan_network(network_xml, worksheets, catalog, printed):
    source, blob = worksheets[0]
    if len(worksheets) == 1:
        worksheet_root = _read_archive(blob)
        _, ends = route_factory.document(worksheet_root)
        if not _references_saved_shunting(source.stem, ends, printed['itineraries']):
            plan = plan_single_worksheet_import(network_xml, blob, catalog, source.stem,
                                               worksheet_path=str(source), reuse_existing=True)
            definitions = _definition_rows(worksheet_root)
            index = _index_rows(_read_archive(catalog))
            _need(definitions.keys() == index.keys() and all(
                PureWindowsPath(writer.string(row.contents[2].value)) == PureWindowsPath(source)
                for row in index.values()
            ), 'This transaction requires a complete single-worksheet Dest index')
            for row in printed['paths']:
                resolve_local_path(ends, row, source.stem)
            return plan, set(definitions)

    project = _cross_project(worksheets, catalog, project_type=EditableItineraryProject)
    plan = _cross_plan(network_xml, project, [path.stem for path, _ in worksheets],
                       allow_multiple_owners=True, include_shunting=True, reuse_existing=True)
    for row in printed['paths']:
        document = row['documentname']
        _need(document in project.roots, f'Treno Path refers to an unbound worksheet {document!r}')
        exact = resolve_local_path(project.byid[document], row, document)
        begin, name = exact['first_end_id'], exact['name']
        selected = project.owned((document, begin), 'OTPath', (name, exact['path_array_id'], begin))
        project.path_view(selected)
    return plan, set(_cross_definitions(project))


def _preflight(args, xml, worksheets, banks):
    printed, course_xml, network_xml = _projections(xml[1])
    selected_courses, distributions, start_links = parse_combined_source(course_xml)
    plan, existing_itineraries = _plan_network(network_xml, worksheets, banks['dest'][1], printed)

    paths = {path_key(row) for row in printed['paths']}
    _need(len(paths) == len(printed['paths']), 'The package repeats a reference-only Path identity')
    reviewed_itineraries = plan['reviewed_itineraries']
    _need(all(path_key(path) in paths for row in reviewed_itineraries for path in row['paths']
              if 'shunting_body' not in path),
          'An imported Itinerary refers to an ordinary Path missing from the package reference list')
    if 'expected_path_spans' in plan:
        wire_scope = {
            'worksheets': [{'doc_handle': 2147483647, 'source_path': str(path), 'source_sha256': '0' * 64}
                           for path, _ in worksheets[1:]],
            'expected_path_spans': plan['expected_path_spans'],
            'itinerary_owner_indices': plan['itinerary_owner_indices'],
        }
        _need(len(json.dumps(wire_scope, separators=(',', ':'), ensure_ascii=True)) <= MAX_BRIDGE_REQUEST,
              'The ordered Path and Shunting evidence exceeds the native request limit')
    available_itineraries = existing_itineraries | {row['name'] for row in plan['itineraries']}

    course_root = _read_archive(banks['courses'][1])
    timetable_rows = timetable(_read_archive(banks['timetable'][1]))
    retained_courses = {catalogs.text(row.contents[0].value).casefold() for row in catalogs.course_items(course_root)}
    retained_distributions = named_distributions.catalog(course_root)
    _need(not ({name.casefold() for name in retained_distributions} & {name.casefold() for name in distributions}),
          'A package Distribution already exists in the bound Courses archive')
    trains = catalogs.train_items(_read_archive(banks['trains'][1]))
    train_names = {catalogs.text(row.contents[0].value) for row in trains}
    station_exchange.read_catalog(banks['stations'][1])
    catalogs.engine_items(_read_archive(banks['depot'][1]))

    for course in selected_courses:
        course_id = course['course_id']
        folded = course_id.casefold()
        _need(folded not in retained_courses and course_id not in ('0', '-1'), f'Course {course_id!r} is not additive')
        retained_courses.add(folded)
        _need(course['train'] in train_names, f"Course {course_id!r} has no bound Train {course['train']!r}")
        _need(all(row['name'] in available_itineraries for row in course['itineraries']),
              f'Course {course_id!r} refers to an unavailable Itinerary')
        first_key = course_id + '#0'
        first_row = timetable_rows.get(first_key)
        if course_id in start_links:
            _need(first_row is not None and not writer.string(first_row.contents[16].value),
                  f'Course {course_id!r} needs exactly the reviewed first-visit Timetable placeholder')
        else:
            require_empty_unlinked_first_visit(first_row, first_key)

    members = {path.name: data for path, data in [*worksheets, *banks.values()]}
    _need(len({name.casefold() for name in members}) == len(worksheets) + len(banks), 'Duplicate candidate filenames')
    _portable_members(members)
    units = {'courses_and_distributions': course_xml, 'network': network_xml}
    return {
        'source_xml_sha256': args.xml.sha256,
        'source_worksheet_sha256': args.worksheet.sha256,
        'owner_worksheet': worksheets[0][0].stem,
        'worksheet_count': len(worksheets),
        'worksheet_order': [source.stem for source, _ in worksheets],
        'worksheet_source_hashes': {source.stem: sha(data) for source, data in worksheets},
        'cross_document_handoffs': plan.get('cross_document_handoffs', 0),
        'expected_path_spans': plan.get('expected_path_spans', []),
        'itinerary_owner_indices': plan.get('itinerary_owner_indices', [0] * plan['itinerary_count']),
        'itinerary_additions_by_document': plan.get('itinerary_additions_by_document', [plan['itinerary_count']]),
        'source_catalog_sha256': {family: binding.sha256 for family, binding in args.catalogs.items()},
        'projected_xml_sha256': {key: sha(data) for key, data in units.items()},
        'course_count': len(selected_courses),
        'distribution_count': len(distributions),
        'start_distribution_links': start_links,
        'itinerary_count': plan['itinerary_count'],
        'retained_identical_itineraries': plan.get('retained_identical_itineraries', []),
        'path_reference_count': sum(len(row['paths']) for row in reviewed_itineraries),
        'reference_only_path_count': len(paths),
        'automatic_shunting_path_references': plan.get('automatic_shunting_path_references', 0),
        'published': False,
        'native_application_started': False,
    }, plan, units, members


def _preflight_inputs(review, args):
    xml, worksheets, banks = _input_data(review, args)
    try:
        prepared = _preflight(args, xml, worksheets, banks)
    except (ValueError, KeyError, TypeError, IndexError, AttributeError, OverflowError, ElementTree.ParseError) as exc:
        raise APIError('TRENO_BUNDLE_IMPORT_INPUT', str(exc)[:650]) from exc
    return xml, worksheets, banks, prepared


def _binding(review, path, digest):
    return Source(path=path.relative_to(review.root).as_posix(), sha256=digest)


def _candidate_bytes(review, path, digest):
    return review.bound_bytes(_binding(review, path, digest), path.suffix.casefold())[1]


def _configured_banks(client, directory, source_courses, source_timetable):
    inspection = client.native_treno_courses('inspect')
    wanted = {'courses': source_courses, 'timetable': source_timetable}
    values = {}
    if inspection.get('status') != 'inspected':
        raise APIError('TRENO_BUNDLE_CATALOG_INSPECTION', 'Could not inspect both original catalog controllers', inspection)
    for family, (source, data) in wanted.items():
        catalog = inspection[family]
        if Path(catalog['path']) != directory / source.name or catalog['sha256'] != sha(data):
            raise APIError('TRENO_BUNDLE_CATALOG_CHANGED', f'Original {family} catalog differs from the frozen candidate')
        values[f'{family}_sha256'] = catalog['sha256']
        values[f'{family}_live_archive_sha256'] = catalog['live_archive_sha256']
    return inspection, values


def _await_keep_confirmation(client, start, timeout_s):
    if start.get('status') != 'queued' or type(start.get('job_id')) is not int:
        raise APIError('TRENO_BUNDLE_COURSES_START', 'The original Course and Distribution import could not be queued', start)
    deadline = monotonic() + timeout_s
    while monotonic() < deadline:
        reply = client.native_treno_course_import('status', job_id=start['job_id'])
        if reply.get('status') not in ('queued', 'waiting_for_native_keep_existing_confirmation'):
            return reply
        sleep(0.25)
    raise APIError('TRENO_BUNDLE_COURSES_TIMEOUT',
                   'The original Course confirmation did not complete before the cutoff', start)


def _native_pair(client, review, native, stage, sources, projections, preflight, plan, timeout_s, *, confirmation=None):
    _, worksheets, banks = sources
    course_xml, network_xml = projections
    owner = worksheets[0][0]
    candidates = [native / source.name for source, _ in worksheets]
    selected_worksheet, selected_dest = candidates[0], native / banks['dest'][0].name
    live = [client.open_document(path, open_without_images=False) for path in candidates]
    _rebind(client, native, _catalog_manifest(native, banks))
    before_banks, bindings = _configured_banks(client, native, banks['courses'], banks['timetable'])
    output_banks = stage / 'Banks'
    course = client.native_treno_course_import(
        'start_combined', source_path=course_xml, source_sha256=preflight['projected_xml_sha256']['courses_and_distributions'],
        target_directory=output_banks, confirmation=confirmation, **bindings,
    )
    if confirmation is None:
        course = _await_keep_confirmation(client, course, timeout_s)
    elif course.get('confirmation') != confirmation or course.get('original_confirmation_verified') is not True:
        raise APIError('TRENO_BUNDLE_COURSES_CONFIRMATION', 'The original keep-existing prompt was not verified', course)
    course_path, timetable_path = output_banks / 'Candidate.courses', output_banks / 'Candidate.timetable'
    if (course.get('status') != 'imported_and_saved_pair' or course.get('original_import_called') is not True or
            course.get('source_sha256') != preflight['projected_xml_sha256']['courses_and_distributions'] or
            course.get('input_courses') != preflight['course_count'] or
            course.get('input_distributions') != preflight['distribution_count'] or
            course.get('linked_course_start_distributions') != len(preflight['start_distribution_links']) or
            Path(course.get('courses_output_path') or '') != course_path or
            Path(course.get('timetable_output_path') or '') != timetable_path):
        raise APIError('TRENO_BUNDLE_COURSES_UNVERIFIED', 'The original Course and Distribution pair is incomplete', course)
    course_bytes = _candidate_bytes(review, course_path, course['courses_output_sha256'])
    timetable_bytes = _candidate_bytes(review, timetable_path, course['timetable_output_sha256'])

    dependencies = None
    if 'expected_path_spans' in plan:
        dependencies = {
            'worksheets': [
                {'doc_handle': opened['doc_handle'], 'source_path': str(source), 'source_sha256': sha(data)}
                for opened, (source, data) in zip(live[1:], worksheets[1:], strict=True)
            ],
            'expected_path_spans': plan['expected_path_spans'],
            'itinerary_owner_indices': plan['itinerary_owner_indices'],
        }
    network = client.native_treno_network_import(
        live[0]['doc_handle'], xml_path=network_xml, xml_sha256=preflight['projected_xml_sha256']['network'],
        source_worksheet_path=owner, source_worksheet_sha256=preflight['source_worksheet_sha256'],
        source_dest_path=banks['dest'][0], source_dest_sha256=preflight['source_catalog_sha256']['dest'],
        candidate_dest_path=selected_dest, worksheet_dependencies=dependencies, **_itinerary_conflict_binding(plan),
    )
    planned = set(plan.get('worksheet_write_documents', (owner.stem,) if plan['itineraries'] else ()))
    owner_written = owner.stem in planned
    required = ('original_import_called', 'dest_saved', 'native_itineraries_verified', 'original_sources_unchanged',
                'worksheet_saved' if owner_written else 'owner_worksheet_unchanged')
    if (network.get('status') != 'imported_and_saved_pair' or not all(network.get(key) is True for key in required) or
            network.get('worksheet_saved') is not owner_written or
            network.get('itinerary_count') != preflight['itinerary_count'] or
            network.get('path_references') != preflight['path_reference_count'] or
            Path(network.get('candidate_worksheet_path') or '') != selected_worksheet or
            Path(network.get('candidate_dest_path') or '') != selected_dest):
        raise APIError('TRENO_BUNDLE_NETWORK_UNVERIFIED', 'The original Itinerary and Dest write set is incomplete', network)
    if plan.get('itinerary_conflicts'):
        _verify_treno_conflict_receipt(plan, network, preflight['projected_xml_sha256']['network'])
    candidate_worksheets = [(selected_worksheet, _candidate_bytes(review, selected_worksheet, network['candidate_worksheet_sha256']))]
    if dependencies is not None:
        deps_unchanged = all(source.stem not in planned for source, _ in worksheets[1:])
        if (network.get('worksheet_dependencies_unchanged') is not deps_unchanged or
                network.get('worksheet_dependencies_verified') is not True or
                network.get('native_cross_document_handoffs') != plan['cross_document_handoffs'] or
                network.get('native_shunting_path_references') != plan['reviewed_automatic_shunting_path_references'] or
                network.get('itinerary_additions_by_document') != plan['itinerary_additions_by_document']):
            raise APIError('TRENO_BUNDLE_NETWORK_UNVERIFIED',
                           'The original runtime did not verify the exact Itinerary owners and Path handoffs', network)
        companions = [_binding(review, source, sha(data)) for source, data in worksheets[1:]]
        bound = _candidate_dependency_bindings(network, review.root, candidates[1:], companions, planned, True)
        for path, binding in zip(candidates[1:], bound, strict=True):
            candidate_worksheets.append((path, _candidate_bytes(review, path, binding.sha256)))
    dest_bytes = _candidate_bytes(review, selected_dest, network['candidate_dest_sha256'])
    return course, network, before_banks, (course_bytes, timetable_bytes, candidate_worksheets, dest_bytes)


def _verify_network(plan, worksheets, catalog, candidate_worksheets, candidate_dest):
    if 'expected_path_spans' not in plan:
        origin, before = worksheets[0]
        candidate, after = candidate_worksheets[0]
        if not plan['itineraries']:
            _need(before == after, 'Reusing all Treno Itineraries must preserve worksheet bytes')
        return verify_import_pair(plan, before, catalog, after, candidate_dest, str(origin), str(candidate))

    planned = set(plan['worksheet_write_documents'])
    for (original, before), (candidate, after) in zip(worksheets, candidate_worksheets, strict=True):
        _need(original.name == candidate.name and (before != after) == (original.stem in planned),
              f'Original worksheet bytes do not match the reviewed write set: {original.name}')
    return _cross_verify(plan, _cross_project(worksheets, catalog, project_type=EditableItineraryProject),
                         _cross_project(candidate_worksheets, candidate_dest, project_type=EditableItineraryProject))


def _verified_reopen(client, directory, worksheets, all_banks, expected_course_count):
    for worksheet, _ in worksheets:
        client.open_document(directory / worksheet.name, open_without_images=False)
    for worksheet, data in worksheets:
        adopted = client.adopt_open_worksheet(directory / worksheet.name, sha(data), require_dirty=False)
        if adopted.get('dirty') is not False:
            raise APIError('TRENO_BUNDLE_REOPEN', 'A fresh original session reported a modified candidate worksheet', adopted)
    _rebind(client, directory, _catalog_manifest(directory, all_banks))
    inspected, _ = _configured_banks(client, directory, all_banks['courses'], all_banks['timetable'])
    if inspected.get('course_count') != expected_course_count:
        raise APIError('TRENO_BUNDLE_REOPEN', 'A fresh original session loaded a conflicting Course count', inspected)


def _publish(root, args, review, sources, prepared):
    if sys.platform != 'win32':
        raise APIError('TRENO_BUNDLE_PLATFORM', 'Original Treno import requires Windows')
    source_xml, worksheets, banks = sources
    preflight, plan, units, members = prepared
    target = review.path(args.target_directory)
    if (not target.parent.is_dir() or target.exists() or
            not all(_plain_original_path(path) for path in [source_xml[0], *(path for path, _ in worksheets),
                    *(path for path, _ in banks.values()), target, *(target / name for name in members)])):
        raise APIError('TRENO_BUNDLE_TARGET', 'Use bound local ASCII files and a new plain candidate directory')
    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher, stock = bridge_root / 'out/ot-runtime-bridge.exe', Path(root) / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('TRENO_BUNDLE_RUNTIME', 'Build the bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')

    stage = None
    try:
        stage = Path(mkdtemp(prefix='.treno-bundle-', dir=target.parent))
        native, reopen = stage / 'Native', stage / 'Reopen'
        course_xml, network_xml = stage / 'Course.xml', stage / 'Network.xml'
        expected = [stage, native, reopen, course_xml, network_xml, stage / 'Banks/Candidate.timetable',
                    *(folder / name for folder in (native, reopen) for name in members)]
        _need(all(_plain_original_path(path) for path in expected), 'The isolated candidate would exceed original path limits')
        store_members(stage, {course_xml.name: units['courses_and_distributions'], network_xml.name: units['network']})
        store_members(native, members)
        with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
            course, network, original_banks, results = _native_pair(
                client, review, native, stage, sources, (course_xml, network_xml), preflight, plan,
                args.confirmation_timeout_s, confirmation=args.confirmation,
            )
        course_raw, timetable_raw, candidate_worksheets, native_dest = results
        course_report = combined_import_readback(
            units['courses_and_distributions'], banks['courses'][1], banks['timetable'][1], course_raw, timetable_raw
        )
        has_start_links = bool(preflight['start_distribution_links'])
        worksheet_names = [path.name for path, _ in candidate_worksheets]
        dest_name = banks['dest'][0].name
        worksheet_members = {path.name: data for path, data in candidate_worksheets}
        network_report = _verify_network(plan, worksheets, banks['dest'][1], candidate_worksheets, native_dest)
        baseline_outputs = {
            **banks,
            'courses': (banks['courses'][0], course_raw),
            'timetable': (banks['timetable'][0], timetable_raw) if has_start_links else banks['timetable'],
        }

        def relocated_dest(directory):
            result, count = relocate_destination_catalog(
                native_dest, source=native.as_posix(), target=directory.as_posix(), documents=worksheet_names
            )
            relocated = [(directory / source.name, data) for source, data in candidate_worksheets]
            _verify_network(plan, worksheets, banks['dest'][1], relocated, result)
            return result, count

        reopen_dest, _ = relocated_dest(reopen)
        reopen_banks = {**baseline_outputs, 'dest': (banks['dest'][0], reopen_dest)}
        store_members(reopen, {**worksheet_members, **{path.name: data for path, data in reopen_banks.values()}})
        with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
            _verified_reopen(client, reopen, candidate_worksheets, reopen_banks,
                             original_banks['course_count'] + preflight['course_count'])

        final_dest, relocated_count = relocated_dest(target)
        store_members(stage, {'Final.dest': final_dest})
        (stage / 'Final.dest').replace(reopen / dest_name)
        final_banks = {**baseline_outputs, 'dest': (banks['dest'][0], final_dest)}
        final_members = {**worksheet_members, **{path.name: data for path, data in final_banks.values()}}
        _portable_members(final_members)
        _need({path.name for path in reopen.iterdir()} == set(final_members), 'Unexpected output in the promotion directory')
        for name, data in final_members.items():
            _candidate_bytes(review, reopen / name, sha(data))
        _input_data(review, args)
        _need(plain_path(target.parent) and plain_path(reopen) and not target.exists(), 'The publication path is no longer fresh')
        receipt = {
            **preflight,
            'published': True,
            'native_application_started': True,
            'native_menu_selected': False,
            'original_parser_order': ['CourseAndDistribution', 'Network'],
            'original_course_and_distribution_receipt': course,
            'original_network_receipt': network,
            'course_and_timetable_cold_readback': course_report,
            'timetable_published_unchanged': not has_start_links,
            'worksheet_and_dest_cold_readback': network_report,
            'fresh_native_reopen_verified_before_final_path_relocation': True,
            'final_dest_owner_paths_relocated': relocated_count,
            'final_dest_cold_verified': True,
            'written_worksheets': plan.get('worksheet_write_documents',
                                          [candidate_worksheets[0][0].stem] if plan['itineraries'] else []),
            'unchanged_companion_worksheets': [
                path.stem for path, _ in candidate_worksheets[1:] if path.stem not in plan.get('worksheet_write_documents', [])
            ],
            'target_directory': str(target),
            'retained_native_evidence_directory': str(stage),
            'published_sha256': {name: sha(data) for name, data in final_members.items()},
        }
        reopen.rename(target)
        return receipt
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc), {'retained_stage': str(stage) if stage else None, 'published': False}) from exc
    except APIError as exc:
        raise APIError(exc.code, str(exc), {'retained_stage': str(stage) if stage else None,
                                            'published': False, 'evidence': exc.details}) from exc
    except (OSError, ValueError, TypeError, LookupError, AttributeError, OverflowError, ElementTree.ParseError) as exc:
        raise APIError('TRENO_BUNDLE_IMPORT_UNVERIFIED', str(exc)[:650],
                       {'retained_stage': str(stage) if stage else None, 'published': False}) from exc


class TrenoBundleImportTools(TrenoNetworkImportReadbackTools):
    def inspect_bundle_import(self, args):
        require_authorization(self.root)
        return _preflight_inputs(self, args)[3][0]

    def import_bundle(self, args):
        require_authorization(self.root)
        xml, worksheets, banks, prepared = _preflight_inputs(self, args)
        return _publish(self.root, args, self, (xml, worksheets, banks), prepared)


def tool_definitions(root):
    tools = TrenoBundleImportTools(root)
    return [
        ('opentrack_preflight_native_treno_bundle_import',
         'Bind a four-section Treno XML to one ordered saved worksheet set, six catalog baselines and retained native references.',
         PreflightNativeTrenoBundleImport, tools.inspect_bundle_import, True, False),
        ('opentrack_import_native_treno_bundle',
         'Use the authorized original Treno parsers in menu order and publish the full candidate worksheet and catalog set together.',
         NativeTrenoBundleImport, tools.import_bundle, False, False),
    ]
