"""Review station signal reachability on exact saved directional movements."""

import json

from . import writer
from .multi_document.core import ident
from .signal_type_workflow.core import ROLES
from .tools import sha


def _itineraries(project):
    return {('itinerary', project.owners[id(item)], ident(item)): item for item in project.dests}


def _stop_signature(project, itinerary):
    from .network_operating_plan import route_trace

    visits = route_trace(project, itinerary)['visits']
    payload = json.dumps(visits, ensure_ascii=False, sort_keys=True, separators=(',', ':'), allow_nan=False)
    return visits, sha(payload.encode('utf-8'))


def _uses_station_signal(visit, owner, signal_id):
    profile = visit.get('halt_platform')
    stops = [visit.get('default_stop'), visit.get('head_stop')]
    if profile is not None:
        stops.extend([profile['exit'], *profile['markers']])
    return any(stop and stop['end_key'] == owner and stop['signal_id'] == signal_id for stop in stops)


def verify_station_stop_profiles(project, expected):
    if not expected:
        return
    definitions = _itineraries(project)
    for key, digest in expected.items():
        _, current = _stop_signature(project, definitions[key])
        if current != digest:
            raise ValueError(f'The saved station stop profile changed for Itinerary {key[2][0]!r}')


def review_retained_station_signals(project, movements, owner, signal_id, target_type):
    """Return blockers and saved stop signatures for the Route-retirement workflow."""
    end = project.model(owner)
    mate_key = project.related(owner)
    mate = project.model(mate_key)
    signal = end.contents[11].value
    if signal is None or project.key(signal) != (owner[0], signal_id):
        raise ValueError('The station review requires the exact selected attached Signal')

    stations = {project.key(item) for half in (end, mate)
                if (item := half.contents[12].value) is not None and writer.kind(item) == 'OTStationModel'}
    if any(half.contents[12].value is not None and writer.kind(half.contents[12].value) != 'OTStationModel'
           for half in (end, mate)):
        raise ValueError('The station review requires recognized native station membership')
    applicable = (bool(stations) or end.contents[20].value == 2 or mate.contents[20].value == 2
                  or signal.contents[8].values[1] == ROLES['exit'])
    report = {
        'applicable': applicable, 'signal_end': owner, 'opposite_end': mate_key,
        'station_models': sorted(stations), 'retained_station_movements': [],
        'native_station_stop_simulation_observed': False,
    }
    signatures, blockers = {}, []
    if not applicable:
        return report, signatures, blockers

    definitions = _itineraries(project)
    original_type = signal.contents[8].values[0]
    for key, (nodes, _, _) in sorted(movements.items()):
        kind, movement_owner, identity = key
        if kind not in ('path', 'itinerary', 'shunting'):
            continue
        direct = owner in nodes
        departures = [project.actual_related(node) for node in nodes[:-1]]
        paired = mate_key in nodes or owner in departures
        station_ends = sorted({
            node for node in {*nodes, *departures}
            if (station := project.model(node).contents[12].value) is not None
            and writer.kind(station) == 'OTStationModel' and project.key(station) in stations
        }) if stations else []
        if not (direct or paired or station_ends):
            continue
        row = {'kind': kind, 'document': movement_owner[0], 'name': identity if kind == 'shunting' else identity[0],
               'station_ends': station_ends, 'directed_end_count': len(nodes)}
        if kind != 'shunting':
            row.update(array_id=identity[1], start_id=identity[2])
        if direct:
            blockers.append({**row, 'reason': 'target_is_a_directed_end_in_retained_movement'})
            continue
        if not paired:
            row['proof'] = 'target_and_opposite_half_absent_from_walk'
        elif kind != 'itinerary':
            # Stock collects station/exit markers by asking each Route/Shunting
            # array End for its own signal. A Path's full stopping profile is
            # reviewed in each retained Itinerary that actually includes it.
            row['proof'] = 'target_not_a_directed_station_signal'
        else:
            itinerary = definitions[key]
            try:
                visits, before = _stop_signature(project, itinerary)
                signal.contents[8].values[0] = target_type
                try:
                    _, after = _stop_signature(project, itinerary)
                finally:
                    signal.contents[8].values[0] = original_type
            except ValueError as exc:
                blockers.append({**row, 'reason': 'saved_station_stop_profile_unresolved', 'detail': str(exc)[:240]})
                continue
            if any(_uses_station_signal(visit, owner, signal_id) for visit in visits):
                blockers.append({**row, 'reason': 'retained_stop_profile_references_target_signal'})
                continue
            if any(visit['halt_stop_issue'] for visit in visits
                   if not stations or visit['end_key'] in station_ends
                   or owner in (visit['end_key'], visit['previous_end_key'])):
                blockers.append({**row, 'reason': 'retained_station_stop_geometry_requires_review'})
                continue
            if before != after:
                blockers.append({**row, 'reason': 'opposite_half_changes_saved_stop_profile',
                                 'before_stop_profile_sha256': before, 'projected_stop_profile_sha256': after})
                continue
            row.update(proof='unchanged_opposite_direction_stop_profile', stop_profile_sha256=before)
            signatures[key] = before
        report['retained_station_movements'].append(row)
    return report, signatures, blockers
