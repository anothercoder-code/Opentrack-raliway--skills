"""Inspect and compare selected saved reference inventories across project members."""

from types import SimpleNamespace
from typing import Annotated, Literal

from pydantic import Field, StrictInt

from . import catalogs, course_factories, edge_operations, route_factory, writer
from .itinerary_edit_tools import EditableItineraryProject
from .multi_document.core import ref
from .multi_document_tools import Inventory, MultiDocumentTools
from .prepare_contract import auxiliary, preflight
from .tools import Input, sha


Section = Literal['ends', 'edges', 'routes', 'paths', 'itineraries', 'stations', 'courses', 'timetable']
SECTIONS = ('ends', 'edges', 'routes', 'paths', 'itineraries', 'stations', 'courses', 'timetable')
READ_ERRORS = (ValueError, TypeError, KeyError, IndexError, OverflowError, UnicodeError)


class AuditProjectReferences(Input):
    source: Inventory
    candidate: Inventory | None = None
    section: Section | None = None
    offset: Annotated[StrictInt, Field(ge=0)] = 0
    limit: Annotated[StrictInt, Field(ge=1, le=200)] = 50


def model_id(model):
    return model.contents[0].value if model is not None else None


def stored_clock(row, field, day):
    clock = writer.string(row.contents[field].value)
    return None if clock in (None, '', 'HH:MM:SS') else day * 86400 + course_factories.clock(clock)


def geometry(state, result, issue):
    for document, blob in state['documents'].items():
        try:
            root, _ = writer.load_next_compatible(blob)
            _, by_id = route_factory.document(root)
            for key, obj in by_id.items():
                kind = writer.kind(obj)
                if kind in ('OTEndModel', 'OTConnModel'):
                    row = {
                        'class': kind, 'related_end_id': obj.contents[8].value,
                        'edge_ids': [model_id(obj.contents[slot].value) for slot in (9, 10)],
                        'signal_id': model_id(obj.contents[11].value),
                        'station_id': model_id(obj.contents[12].value),
                        'safety_element_id': model_id(obj.contents[7].value),
                    }
                    if kind == 'OTConnModel':
                        row['connector_target'] = [writer.string(obj.contents[25].value), obj.contents[26].value]
                    result['ends'][(document, key)] = row
                elif kind == 'OTEdgeModel':
                    route_factory.layout(obj, 'OTEdgeModel', 3, route_factory.EDGE, graphic=True)
                    scalars = obj.contents[9].values
                    result['edges'][(document, key)] = {
                        'end_ids': [model_id(obj.contents[slot].value) for slot in (7, 8)],
                        'length_m': scalars[1], 'radius_raw': edge_operations.float_report(scalars[2]),
                        'gradient_raw': edge_operations.float_report(scalars[3]),
                        'speed_table_sha256': writer.fingerprint(obj.contents[16].value),
                    }
                elif kind == 'OTStationModel':
                    result['stations'][(document, key)] = {
                        'station_sign': writer.string(obj.contents[7].value),
                    }
        except READ_ERRORS as exc:
            issue('worksheet', (document,), exc)

    for (document, key), end in result['ends'].items():
        paired = result['ends'].get((document, end['related_end_id']))
        if paired is None or paired['related_end_id'] != key or end['related_end_id'] == key:
            issue('related_end', (document, key), f"Missing or nonreciprocal End {end['related_end_id']}")
        for edge_id in end['edge_ids']:
            edge = result['edges'].get((document, edge_id))
            if edge_id is not None and (edge is None or key not in edge['end_ids']):
                issue('end_edge', (document, key), f'Missing or nonreciprocal Edge {edge_id}')
        if end['station_id'] is not None and (document, end['station_id']) not in result['stations']:
            issue('end_station', (document, key), f"Missing StationModel {end['station_id']}")
        if 'connector_target' in end:
            target = result['ends'].get(tuple(end['connector_target']))
            if target is None or target.get('connector_target') != [document, key]:
                issue('connector', (document, key), f"Missing or nonreciprocal connector {end['connector_target']}")
    for (document, key), edge in result['edges'].items():
        for end_id in edge['end_ids']:
            end = result['ends'].get((document, end_id))
            if end is None or key not in end['edge_ids']:
                issue('edge_end', (document, key), f'Missing or nonreciprocal End {end_id}')


def movement(state, result, issue):
    try:
        project = EditableItineraryProject(
            state['documents'], document_paths=state['document_paths'], complete_document_set=True,
            expected_hashes={name: sha(blob) for name, blob in state['documents'].items()},
        )
        for item in project.routes:
            document, _ = project.owners[id(item)]
            identity = ref(item)
            key = (document, identity['start_id'], identity['array_id'])
            result['routes'][key] = {'name': identity['name'], 'ends': project.route_view(item)}
        report = project.report()
        for row in report['paths']:
            key = (row['document'], row['start_id'], row['array_id'])
            result['paths'][key] = {name: row[name] for name in ('name', 'runtime_end_keys', 'routes')}
        for row in report['itineraries']:
            result['itineraries'][(row['name'],)] = {
                name: row[name] for name in ('document', 'runtime_end_keys', 'paths')
            }
    except READ_ERRORS as exc:
        issue('movement_closure', (), exc)
        return False
    try:
        project.check_dest_catalog(state['files'][state['roles']['dest']])
    except READ_ERRORS as exc:
        issue('destination_catalog', (state['roles']['dest'],), exc)
    return True


def catalog_references(state, result, issue, has_movements):
    def read(role, parse):
        member = state['roles'][role]
        try:
            return parse(writer.load_next_compatible(state['files'][member])[0])
        except READ_ERRORS as exc:
            issue('catalog', (member,), exc)
            return None

    stations = read('stations', catalogs.station_items)
    trains = read('trains', catalogs.train_items)
    courses = read('courses', catalogs.course_items)
    timetable = read('timetable', course_factories.timetable)
    if stations is not None:
        for key, station in result['stations'].items():
            if station['station_sign'] not in stations:
                issue('station_catalog_reference', key, f"Unknown station sign {station['station_sign']}")
    train_names = None if trains is None else {catalogs.text(train.contents[0].value) for train in trains}
    if courses is not None:
        for course in courses:
            course_id = catalogs.text(course.contents[0].value)
            try:
                train = catalogs.text(course.contents[3].value)
                itineraries = [catalogs.text(value) for value in catalogs.array(course.contents[2].value)]
                result['courses'][(course_id,)] = {'train': train, 'itineraries': itineraries,
                                                   'enabled': course.contents[5].value}
                if train_names is not None and train not in train_names:
                    issue('course_train', (course_id,), f'Unknown Train {train}')
                if has_movements:
                    for itinerary in itineraries:
                        if (itinerary,) not in result['itineraries']:
                            issue('course_itinerary', (course_id,), f'Unknown Itinerary {itinerary}')
            except READ_ERRORS as exc:
                issue('course_record', (course_id,), exc)
    if timetable is not None:
        for key, row in timetable.items():
            try:
                owner = catalogs.text(row.contents[1].value)
                index = row.contents[3].value
                sign = catalogs.text(row.contents[5].value)
                arrival_day, departure_day = row.contents[15].values[:2]
                interval = row.contents[2].value
                result['timetable'][(owner, index)] = {
                    'station_sign': sign, 'arrival_s': stored_clock(row, 6, arrival_day),
                    'departure_s': stored_clock(row, 7, departure_day), 'flags': row.contents[10].value,
                    'track_id': writer.string(row.contents[18].value),
                    'interval_course': None if interval is None else catalogs.text(interval),
                }
                if courses is not None and (owner,) not in result['courses']:
                    issue('timetable_course', (owner, index), 'Timetable owner does not resolve to a Course')
                if stations is not None and sign not in stations:
                    issue('timetable_station', (owner, index), f'Unknown station sign {sign}')
                if courses is not None and interval is not None:
                    referenced = result['timetable'][(owner, index)]['interval_course']
                    if referenced not in ('', '0', '-1') and (referenced,) not in result['courses']:
                        issue('timetable_interval', (owner, index), f'Unknown interval Course {referenced}')
            except READ_ERRORS as exc:
                issue('timetable_record', (key,), exc)


def inventory(state):
    result = {section: {} for section in SECTIONS}
    issues = []

    def issue(rule, identity, message):
        issues.append({'rule': rule, 'identity': list(identity), 'message': str(message)[:400]})

    geometry(state, result, issue)
    movement_loaded = movement(state, result, issue)
    catalog_references(state, result, issue, movement_loaded)
    references_complete = not issues
    prefix = state['root'] + '/'

    def read_bound(path):
        if not path.startswith(prefix):
            raise ValueError('Run dependency leaves its execution root')
        return state['files'][path[len(prefix):]]

    operating = preflight.check(state['run'], read_bound)
    bindings = [(key, value[len(prefix):] if value.startswith(prefix) else value)
                for key, value, _ in auxiliary.records(state['run']) if key is not None]
    return result, issues, operating['passed_static_subset'], operating['errors'], references_complete, bindings


def page(rows, args):
    return {'items': rows[args.offset:args.offset + args.limit], 'total': len(rows),
            'offset': args.offset, 'has_more': args.offset + args.limit < len(rows)}


def differences(before, after):
    return [
        {'identity': list(key), 'before': before.get(key), 'after': after.get(key)}
        for key in sorted(before.keys() | after.keys())
        if before.get(key) != after.get(key)
    ]


class ProjectReferenceAudit(MultiDocumentTools):
    def audit(self, args):
        def load(spec):
            state = self.load_project(spec, minimum_documents=1)
            rows, issues, startup, startup_issues, complete, bindings = inventory(state)
            self.recheck(state)
            summary = {
                'source': self.source_receipt(SimpleNamespace(source_project=spec), state),
                'counts': {section: len(records) for section, records in rows.items()},
                'reference_checks_passed': complete, 'issues': page(issues, args),
                'operating_preflight': {'passed': startup, 'issues': startup_issues},
            }
            return state, rows, bindings, summary

        source, before, source_bindings, report = load(args.source)
        result = {'baseline': report, 'section': args.section, 'native_application_started': False,
                  'native_simulation_verified': False}
        if args.candidate is None:
            if args.section is not None:
                result['records'] = page(
                    [{'identity': list(key), **value} for key, value in sorted(before[args.section].items())], args)
            return result
        _, after, candidate_bindings, candidate_report = load(args.candidate)
        self.recheck(source)
        changed = {section: differences(before[section], after[section]) for section in SECTIONS}
        result.update(
            candidate=candidate_report,
            comparison_complete=report['reference_checks_passed'] and candidate_report['reference_checks_passed'],
            changed_record_counts={section: len(rows) for section, rows in changed.items()},
            changed_files=page(differences({(path,): value for path, value in args.source.files.items()},
                                           {(path,): value for path, value in args.candidate.files.items()}), args),
            run_records_changed=source_bindings != candidate_bindings,
        )
        if args.section is not None:
            result['differences'] = page(changed[args.section], args)
        return result


def tool_definitions(root):
    return [
        ('opentrack_audit_project_references',
         'Compare exact-hash saved project references, worksheet Ends/Edges, Routes/Paths/Itineraries, '
         'stations, Courses and timetable rows. Reports dangling references, section changes and run preflight '
         'separately. Accepts a baseline alone or an explicitly selected second project. Reads only.',
         AuditProjectReferences, ProjectReferenceAudit(root).audit),
    ]
