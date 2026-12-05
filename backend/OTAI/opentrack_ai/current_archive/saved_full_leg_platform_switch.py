"""Bind a full-leg candidate to an existing alternate platform on the selected station."""

from typing import Annotated

from pydantic import Field, StrictInt, StrictStr, model_validator

from . import catalogs, course_factories, native_connections, writer
from .consist_workflow.core import summary
from .multi_document.core import ident, need
from .multi_document_tools import Name
from .native_course_platform_rebind import CoursePlatforms, ReviewedPlatformVisit, _transaction, itinerary_choice
from .native_station_rebind import grouped_rows
from .network_operating_plan import DirectedStationEnd, resolve_visit_stop, route_trace
from .operating_plan_edit import text
from .operating_plan_edit_tools import Id, Index, operating_candidate
from .saved_station_track_set import _station_membership
from .tools import Input


GraphicID = Annotated[StrictInt, Field(ge=0, le=2**31 - 1)]


class PlatformBerth(Input):
    reference_end: DirectedStationEnd
    track_id: Id
    stop_edge_id: GraphicID
    stop_signal_id: GraphicID


class PlatformSwitchCourse(Input):
    course_id: Id
    visit_index: Index
    expected_timetable_track_id: Annotated[StrictStr, Field(max_length=200)]


class FullLegPlatformSwitch(Input):
    station_document: Name
    station_id: GraphicID
    station_sign: Id
    source_itinerary: Id
    target_itinerary: Id
    source_berth: PlatformBerth
    target_berth: PlatformBerth
    courses: Annotated[list[PlatformSwitchCourse], Field(min_length=1, max_length=50)]
    retained_course_ids: Annotated[list[Id], Field(max_length=2000)]

    @model_validator(mode='after')
    def distinct_platforms(self):
        old, new = self.source_berth, self.target_berth
        if (self.source_itinerary == self.target_itinerary
                or old.reference_end == new.reference_end or old.track_id == new.track_id
                or old.stop_edge_id == new.stop_edge_id or old.stop_signal_id == new.stop_signal_id
                or old.reference_end[0] != self.station_document or new.reference_end[0] != self.station_document):
            raise ValueError('Select two distinct saved platform berths in the reviewed station worksheet')
        selected = [row.course_id for row in self.courses] + self.retained_course_ids
        if len(set(selected)) != len(selected):
            raise ValueError('Review each moved or retained Course once')
        return self


def _check_throat(source, candidate, spec, witnesses, operation):
    need(operation.get('action') == 'patch_in_use_cross_document_junction'
         and operation.get('released_occupied_edges') and operation.get('retirement')
         and len(operation.get('crossing_edits', ())) == 1,
         'A platform switch requires the single-crossing full-leg retirement bundle')
    crossing, = operation['crossing_edits']
    profiles = [
        tuple(tuple((row['document'], row['edge_id']) for row in crossing[field]) for field in pair)
        for pair in (('old_profile', 'new_profile'), ('old_reverse_profile', 'new_reverse_profile'))
    ]
    removed = {(row['document'], edge_id) for row in operation['retirement'] for edge_id in row['removed_edge_ids']}
    released = {(row['document'], row['edge_id']) for row in operation['released_occupied_edges']}
    need(released <= removed and released <= set(profiles[0][0])
         and all(writer.kind(source.model((doc, edge_id))) == 'OTEdgeModel'
                 and edge_id not in candidate.byid[doc] for doc, edge_id in removed),
         'The reviewed full legs must be actual original Edges retired from the candidate')
    by_course = {row.course_id: row for row in witnesses}
    for chosen in spec.courses:
        witness = by_course.get(chosen.course_id)
        need(witness is not None and witness.itinerary == spec.source_itinerary,
             f'Provide an original directed crossing witness for {chosen.course_id!r}')
        spans = tuple(tuple(item.key() for item in rows) for rows in (witness.before_edges, witness.after_edges))
        need(spans in profiles, 'The platform witness must cover the exact old and replacement crossing in one direction')


def _berth(project, trace, index, length_m, spec, expected):
    need(0 < index < len(trace['visits']), 'Review a booked platform arrival after the originating row')
    visit = trace['visits'][index]
    point = resolve_visit_stop(visit, length_m)
    document = spec.station_document
    need(visit['station_sign'] == spec.station_sign and visit['end_key'] == expected.reference_end
         and not visit.get('halt_stop_issue') and point is not None and visit.get('halt_platform') is not None,
         'The Itinerary does not use the exact ordinary station reference and eligible halt marker')
    stop = document, expected.stop_edge_id
    need(point['stop_edge_key'] == stop and point['signal_id'] == expected.stop_signal_id
         and point['track_id'] == expected.track_id and point['available_length_m'] >= length_m
         and any(mark['signal_id'] == expected.stop_signal_id for mark in visit['halt_platform']['markers']),
         'The saved halt marker, physical stopping Edge, track ID or train fit differs from review')
    reference = project.model(expected.reference_end)
    station = reference.contents[12].value
    need(writer.kind(station) == 'OTStationModel' and project.key(station) == (document, spec.station_id)
         and reference.contents[20].value == 2,
         'The two berths must reference the reviewed native StationModel')
    membership = {'station_scope': 'platform', 'station_id': spec.station_id}
    footprint = tuple(visit['stopping_area_edge_keys'])
    need(stop in footprint and all(key[0] == document for key in footprint),
         'The full stopping area must lie in the reviewed station worksheet')
    for key in footprint:
        edge = project.model(key)
        endpoints = [edge.contents[slot].value for slot in (7, 8)]
        need(_station_membership(project, document, endpoints, station, membership) is station
             and text(edge, 19) == expected.track_id,
             'The full native stopping area must be a single station track')
    return {
        'reference_end': expected.reference_end, 'track_id': expected.track_id,
        'stop_edge': stop, 'stop_signal_id': point['signal_id'], 'stop_marker_end': point['end_key'],
        'stop_edge_head_offset_m': point['head_edge_offset_m'], 'stopping_area_edges': footprint,
        'stopping_area_length_m': visit['stopping_area_length_m'],
        'available_length_m': point['available_length_m'],
    }


def _check_preserved_stops(rows, original, revised, switched_index, length_m):
    def signature(visit):
        point = resolve_visit_stop(visit, length_m)
        fields = ('signal_id', 'end_key', 'stop_edge_key', 'head_edge_offset_m', 'available_length_m', 'track_id')
        return (visit['end_key'], tuple(visit['stopping_area_edge_keys']),
                tuple(point[field] for field in fields) if point is not None else ())

    need(len(original['visits']) == len(rows) == len(revised['visits']),
         'Both Itineraries must follow the same timetable row count')
    for index, row in enumerate(rows):
        if index > 0 and index != switched_index and row.contents[10].value & 1:
            need(signature(original['visits'][index]) == signature(revised['visits'][index]),
                 f'The alternate Itinerary changes another actual booked berth at timetable row {index}')


def _check_static_consist(groups, switched):
    for cid, rows in groups.items():
        for index, row in enumerate(rows):
            for item in catalogs.array(row.contents[9].value):
                connection = native_connections.record(item)
                flags = connection['flags']
                formation_change = flags & 1 or flags & 2 and 0 < index < len(rows) - 1
                need(not formation_change or not ({cid, connection['target_course_id']} & switched),
                     'A moved Course with a physical join or split needs a separate formation review')


def _switch(plan, state, source, candidate, spec):
    courses = plan.courses()
    switch_ids = {row.course_id for row in spec.courses}
    related = {cid for cid, row in courses.items() if spec.source_itinerary in itinerary_choice(row)}
    need(related == switch_ids | set(spec.retained_course_ids),
         'Explicitly account for every Course that references the original Itinerary')
    groups = grouped_rows(plan.rows())
    _check_static_consist(groups, switch_ids)
    trains = {text(train, 0): train for train in catalogs.train_items(plan.roots[state['roles']['trains']])}
    depot = {text(engine, 1): engine for engine in catalogs.engine_items(plan.roots[state['roles']['depot']])}
    names = (spec.source_itinerary, spec.target_itinerary)
    graphs = source, candidate
    traces = []
    for project in graphs:
        definitions = {ident(item)[0]: item for item in project.dests}
        need(set(names) <= definitions.keys(), 'Both platform Itineraries must already exist and survive the full-leg edit')
        traces.append([route_trace(project, definitions[name]) for name in names])
    requests, berths = [], []
    for chosen in spec.courses:
        cid, index = chosen.course_id, chosen.visit_index
        course = courses[cid]
        rows = groups[cid]
        need(course.contents[5].value == 1 and itinerary_choice(course) == (spec.source_itinerary,),
             f'{cid!r} must be enabled and use only the original Itinerary')
        need(0 < index < len(rows) - 1, f'{cid!r} needs one reviewed intermediate booked stop')
        row = rows[index]
        need(row.contents[3].value == index and row.contents[10].value & 1 and text(row, 5) == spec.station_sign
             and (text(row, 18) or '') == chosen.expected_timetable_track_id
             and chosen.expected_timetable_track_id in ('', spec.source_berth.track_id),
             f'{cid!r} timetable row does not match the reviewed original booked platform')
        length_m = summary(trains[text(course, 3)], depot)['length_m']
        _check_preserved_stops(rows, traces[0][0], traces[1][1], index, length_m)
        old, new = [_berth(source, trace, index, length_m, spec, berth) for trace, berth in
                    zip(traces[0], (spec.source_berth, spec.target_berth), strict=True)]
        retained_old, staged_new = [_berth(candidate, trace, index, length_m, spec, berth) for trace, berth in
                                    zip(traces[1], (spec.source_berth, spec.target_berth), strict=True)]
        need(old == retained_old and new == staged_new
             and set(old['stopping_area_edges']).isdisjoint(new['stopping_area_edges']),
             'The full-leg geometry must preserve both distinct existing station berths')
        requests.append(CoursePlatforms(
            course_id=cid, expected_itineraries=[spec.source_itinerary], itineraries=[spec.target_itinerary],
            visits=[ReviewedPlatformVisit(index=index, station_sign=spec.station_sign,
                                          from_reference=spec.source_berth.reference_end,
                                          to_reference=spec.target_berth.reference_end, track='pin')],
        ))
        berths.append({'course_id': cid, 'visit_index': index, 'before': old, 'after': new})
    receipt = _transaction(plan, state, source, candidate, requests, [])
    return {**receipt, 'verified_berths': berths, 'retained_course_ids': spec.retained_course_ids}


def _verify_bindings(files, changed, state, spec):
    courses, timetable = (state['roles'][role] for role in ('courses', 'timetable'))
    need(set(changed) == {courses, timetable},
         'The reviewed platform switch must change exactly Course and Timetable archives')
    current_courses = {
        text(row, 0): row for row in catalogs.course_items(writer.load_next_compatible(changed[courses])[0])
    }
    previous_courses = {
        text(row, 0): row for row in catalogs.course_items(writer.load_next_compatible(files[courses])[0])
    }
    moved = {row.course_id: row.visit_index for row in spec.courses}
    need(current_courses.keys() == previous_courses.keys()
         and all(itinerary_choice(row) == ((spec.target_itinerary,) if cid in moved
                                          else itinerary_choice(previous_courses[cid]))
                 for cid, row in current_courses.items()),
         'Cold read changed a saved Course preference outside the exact platform switch')
    for cid, new in current_courses.items():
        old = previous_courses[cid]
        if cid in moved:
            old.contents[2].value = new.contents[2].value = None
        need(writer.fingerprint(old) == writer.fingerprint(new),
             'Cold read changed a Course record beyond the reviewed Itinerary preference')
    previous_rows, fresh_rows = [
        grouped_rows(course_factories.timetable(writer.load_next_compatible(blob)[0]))
        for blob in (files[timetable], changed[timetable])
    ]
    need(previous_rows.keys() == fresh_rows.keys(), 'Cold read changed the set of timetable Courses')
    for cid, rows in fresh_rows.items():
        before = previous_rows[cid]
        need(len(rows) == len(before), 'Cold read changed the set of timetable occurrences')
        for index, (old, new) in enumerate(zip(before, rows, strict=True)):
            if moved.get(cid) == index:
                need(text(new, 18) == spec.target_berth.track_id, 'Cold read did not pin the revised platform track')
                old.contents[18].value = new.contents[18].value = None
            need(writer.fingerprint(old) == writer.fingerprint(new),
                 'Cold read changed a timetable record beyond the reviewed platform constraint')


def apply_full_leg_platform_switch(state, run, files, source, candidate, spec, witnesses, operation):
    """Apply the Course and Timetable reassignment only to the same in-memory candidate."""
    _check_throat(source, candidate, spec, witnesses, operation)
    staged = {**state, 'files': files, 'run': files[run],
              'documents': {name: files[member] for name, member in state['document_members'].items()}}
    changed, receipt = operating_candidate(staged, run, lambda plan: _switch(plan, staged, source, candidate, spec))
    _verify_bindings(files, changed, state, spec)
    return changed, {
        **receipt, 'source_itinerary': spec.source_itinerary, 'target_itinerary': spec.target_itinerary,
        'station': {'document': spec.station_document, 'station_id': spec.station_id, 'station_sign': spec.station_sign},
        'changed_operating_members': sorted(changed), 'exact_cold_course_and_timetable_bindings_verified': True,
    }

