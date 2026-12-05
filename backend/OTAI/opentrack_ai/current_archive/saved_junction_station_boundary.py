"""Review a retained StationModel boundary in a full-leg crossing patch."""

from . import saved_station_areas, writer
from .multi_document.core import ident, need
from .saved_compound_junction_patch import _edge_snapshots
from .saved_geometry import model_id, position, selected
from .saved_junction_reroute import _selected_berths, _verify_berths
from .saved_station_track_set import _station_membership


def _snapshot(project, document, station_id):
    station = saved_station_areas.station_model(project, document, station_id)
    members = {}
    for end in project.ends(document):
        if end.contents[12].value is not station:
            continue
        _, pair = saved_station_areas.end_pair(project, document, end)
        end_id = model_id(end)
        kind = end.contents[20].value
        need(kind in (1, 2), 'A retained station must have only reviewed ordinary area and reference Ends')
        attached = {slot: model_id(end.contents[slot].value) if end.contents[slot].value else None
                    for slot in (6, 11, 13)}
        members[end_id] = (kind, model_id(pair), tuple(position(end)), attached)

    platform_ids, exclusions = [], {}
    for edge in project.models[document]:
        if writer.kind(edge) != 'OTEdgeModel':
            continue
        a, b = (edge.contents[slot].value for slot in (7, 8))
        if a.contents[12].value is station and b.contents[12].value is station:
            edge_id = model_id(edge)
            platform_ids.append(edge_id)
            exclusions[edge_id] = tuple(model_id(edge.contents[slot].value) if edge.contents[slot].value else None
                                        for slot in (13, 14))
    return {'station_model_sha256': writer.fingerprint(station), 'members': members,
            'platform_edges': _edge_snapshots(project, document, sorted(platform_ids)),
            'platform_edge_exclusions': exclusions}


def _stop_profiles(project, document, station_id):
    station = saved_station_areas.station_model(project, document, station_id)
    # The existing berth verifier selects by exact Itinerary name, regardless of
    # whether the reading is for a modified or a retained movement.
    reference_keys = {project.key(end) for end in project.ends(document)
                      if end.contents[12].value is station and end.contents[20].value == 2}
    choices = [('itinerary', project.owners[id(row)], ident(row)) for row in project.dests
               if not reference_keys.isdisjoint(project.dest_view(row)[0])]
    profiles = _selected_berths(project, choices)
    result = {}
    for name, visits in profiles.items():
        local = [visit for visit in visits if visit['profile']['end_key'][0] == document
                 and project.model(visit['profile']['end_key']).contents[12].value is station]
        if local:
            result[name] = local
    return result


def _boundary_track(project, document, station_id, edge, end_id):
    ends = tuple(edge.contents[slot].value for slot in (7, 8))
    need(end_id in {model_id(end) for end in ends}, 'The approved station boundary Edge does not touch the retained End')
    station = saved_station_areas.station_model(project, document, station_id)
    need(project.model((document, end_id)).contents[12].value is station,
         'The reviewed boundary attachment must remain on the station side')
    _station_membership(project, document, ends, station, {'station_scope': 'boundary_approach'})


class RetainedStationBoundaries:
    def __init__(self, original, spec, patch_specs, retired):
        self.reviews = {}
        for row in spec.get('station_boundary_reviews', ()):
            document, end_id, station_id = row['document'], row['attachment_end_id'], row['station_id']
            need(document in patch_specs and document not in self.reviews,
                 'Review at most one retained station boundary for each patched worksheet')
            sheet = patch_specs[document]
            need(end_id in {item['end_id'] for item in sheet['attachments']},
                 'The retained station direction must be a reviewed patch attachment')
            station = saved_station_areas.station_model(original, document, station_id)
            end = selected(original, document, end_id, 'OTEndModel')
            saved_station_areas.end_pair(original, document, end)
            need(end.contents[12].value is station and end.contents[20].value == 1,
                 'Select the original ordinary station area End while retaining the type-2 reference')
            old_ids = set(row['released_boundary_edge_ids'])
            current_legs = {model_id(end.contents[slot].value) for slot in (9, 10)
                            if end.contents[slot].value is not None}
            need(old_ids and len(old_ids) == len(row['released_boundary_edge_ids'])
                 and old_ids == current_legs.intersection(sheet.get('release_occupied_edge_ids', ()))
                 and all((document, edge_id) in retired for edge_id in old_ids),
                 'Review each released, retiring approach track at this station attachment')
            for edge_id in old_ids:
                edge = selected(original, document, edge_id, 'OTEdgeModel')
                _boundary_track(original, document, station_id, edge, end_id)

            snapshot = _snapshot(original, document, station_id)
            references = sorted(number for number, item in snapshot['members'].items() if item[0] == 2)
            inside = sorted(number for number, item in snapshot['members'].items() if item[0] == 1)
            need(references == sorted(row['expected_reference_end_ids'])
                 and inside == sorted(row['expected_area_end_ids'])
                 and snapshot['platform_edges']
                 and sorted(snapshot['platform_edges']) == sorted(row['expected_platform_edge_ids']),
                 'The exact original station references, membership or retained platform track changed')
            stops = _stop_profiles(original, document, station_id)
            names = row['expected_stopping_itineraries']
            need(sorted(stops) == sorted(names),
                 'Review the complete saved Itinerary stop-reference set at this station')
            need(any(visit['profile']['stop_edge_key'] is not None
                     and visit['profile']['stopping_area_length_m'] is not None
                     and visit['profile']['stopping_area_length_m'] > 0
                     and visit['profile']['halt_stop_issue'] is None
                     for name in stops.keys() & spec['witness_itineraries'].keys() for visit in stops[name]),
                 'At least one selected crossing witness must have a reviewed native stopping area at this station')
            self.reviews[document] = row, snapshot, stops

        if not self.reviews:
            return
        for document, edge_id in retired:
            edge = selected(original, document, edge_id, 'OTEdgeModel')
            if not any(edge.contents[slot].value.contents[12].value is not None for slot in (7, 8)):
                continue
            review = self.reviews.get(document)
            need(review is not None and edge_id in review[0]['released_boundary_edge_ids'],
                 'A station-area Edge can be retired only as an explicitly released boundary approach')

    def attachment_ids(self, document):
        row = self.reviews.get(document)
        return () if row is None else (row[0]['attachment_end_id'],)

    def verify(self, project, patches, report):
        result = []
        for document, (row, snapshot, stops) in self.reviews.items():
            station_id, end_id = row['station_id'], row['attachment_end_id']
            need((document, end_id) in (report['start_end'], report['terminal_end']),
                 'The preserved station area must be at an outer direction End of the reviewed crossing')
            edges = []
            for name, added in patches[document].edges.items():
                edge = selected(project, document, model_id(added), 'OTEdgeModel')
                ends = tuple(edge.contents[slot].value for slot in (7, 8))
                if any(end.contents[12].value is not None for end in ends):
                    _boundary_track(project, document, station_id, edge, end_id)
                    edges.append({'patch_key': name, 'edge_id': model_id(edge)})
            need(edges, 'The replacement must keep the station attachment by at least one new boundary Edge')
            need(_snapshot(project, document, station_id) == snapshot,
                 'Cold read changed a preserved station, track area, platform edge or stop signal identity')
            berths = _verify_berths(stops, _stop_profiles(project, document, station_id))
            result.append({
                'document': document, 'station_id': station_id, 'attachment_end_id': end_id,
                'reference_end_ids': sorted(row['expected_reference_end_ids']),
                'retained_station_area_end_ids': sorted(row['expected_area_end_ids']),
                'retained_platform_edge_ids': sorted(row['expected_platform_edge_ids']),
                'retired_boundary_edge_ids': sorted(row['released_boundary_edge_ids']),
                'replacement_boundary_edges': edges, 'preserved_stop_profiles': berths,
            })
        return result
