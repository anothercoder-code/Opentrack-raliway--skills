"""Attach reviewed throat ports to exact unused plain End slots on one worksheet."""

from typing import Annotated, Literal

from pydantic import Field, StrictInt

from .current_archive import course_factories, writer
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.saved_geometry import _movement_manifest, model_id, position, selected
from .current_archive.saved_track_replacement import _protection_manifest
from .current_archive.tools import Input, sha
from .errors import APIError


GraphicID = Annotated[StrictInt, Field(ge=0, le=2147483647)]


class ThroatAttachment(Input):
    existing_free_end_id: GraphicID
    expected_related_end_id: GraphicID
    expected_approach_edge_id: GraphicID
    template_vertex: str = Field(pattern=r'^[A-Za-z][A-Za-z0-9_]{0,23}$')
    template_half: Literal[1, 2]
    length_m: Annotated[StrictInt, Field(ge=1, le=1000000)]
    speed_kmh: Annotated[StrictInt, Field(ge=1, le=1000)]
    track_name: str = Field(default='', pattern=r'^[ -~]{0,63}$')


def require(condition, message):
    if not condition:
        raise APIError('NATIVE_THROAT_ATTACHMENT_REJECTED', message)


def load_worksheet(path, expected_sha256=None):
    data = path.read_bytes()
    digest = sha(data)
    require(expected_sha256 is None or digest == expected_sha256, 'The seed differs from its reviewed input hash')
    return EditableItineraryProject({path.stem: data}, document_paths={path.stem: path.as_posix()},
                                    expected_hashes={path.stem: digest}, complete_document_set=True)


def retained_references(project, document, identities):
    stations, signals, end_memberships, edges = {}, {}, {}, {}
    for ident in identities:
        model = project.model((document, ident))
        kind = writer.kind(model)
        if kind == 'OTStationModel':
            stations[ident] = writer.string(model.contents[7].value)
        elif kind == 'OTSignalModel':
            signals[ident] = (
                model_id(model.contents[7].value), tuple(model.contents[8].values),
                tuple(model.contents[9].values), model.contents[11].value, writer.string(model.contents[13].value),
            )
        elif kind in ('OTEndModel', 'OTConnModel'):
            station = model.contents[12].value
            signal = model.contents[11].value
            end_memberships[ident] = (model.contents[8].value, None if station is None else model_id(station),
                                     None if signal is None else model_id(signal))
        elif kind == 'OTEdgeModel':
            ends = [model.contents[slot].value for slot in (7, 8)]
            edges[ident] = (tuple(map(model_id, ends)), tuple(model.contents[9].values),
                            model_id(ends[0].contents[7].value),
                            writer.fingerprint(model.contents[16].value),
                            writer.string(model.contents[19].value), writer.string(model.contents[20].value))
    return {'stations': stations, 'signals': signals, 'end_memberships': end_memberships,
            'existing_edges': edges, 'movements': _movement_manifest(project),
            'protection': _protection_manifest(project, document)}


class ThroatGraft:
    def __init__(self, source, expected_sha256, attachments):
        self.document = source.stem
        self.attachments = attachments
        before = load_worksheet(source, expected_sha256)
        self.identities = {ident: writer.kind(model) for ident, model in before.byid[self.document].items()}
        self.retained = retained_references(before, self.document, self.identities)
        movement_ends = {end for nodes, _, _ in self.retained['movements'].values() for end in nodes}
        used_ids, used_ports = set(), set()
        self.anchors = {}
        self.free_elements = set()
        for item in attachments:
            pair = {item.existing_free_end_id, item.expected_related_end_id}
            port = (item.template_vertex, item.template_half)
            require(len(pair) == 2 and not pair & used_ids and port not in used_ports,
                    'Use unique existing vertex pairs and distinct template ports')
            used_ids.update(pair)
            used_ports.add(port)
            free = selected(before, self.document, item.existing_free_end_id, 'OTEndModel')
            related = selected(before, self.document, item.expected_related_end_id, 'OTEndModel')
            approach = selected(before, self.document, item.expected_approach_edge_id, 'OTEdgeModel')
            require(free.contents[8].value == item.expected_related_end_id
                    and related.contents[8].value == item.existing_free_end_id,
                    'The reviewed free End no longer has the exact saved related End')
            require(related.contents[9].value is approach and related.contents[10].value is None
                    and all(free.contents[slot].value is None for slot in (9, 10)),
                    'Attachment requires a free outward End and one exact inward approach Edge')
            require(all(end.contents[20].value == 1
                        and all(end.contents[slot].value is None for slot in (11, 12, 13))
                        for end in (free, related)),
                    'Select an ordinary unused pair without a local signal, station assignment or instrument')
            require(not any((self.document, ident) in movement_ends for ident in pair),
                    'An existing saved movement uses the selected pair; a route-preserving extension is not available')
            require(set(course_factories.dictionary(approach.contents[16].value)) == {'0'},
                    'This attachment profile requires one native speed category at index zero')
            element = free.contents[7].value
            require(writer.elements(element.contents[7].value) == [free],
                    'The unused End must belong to its own singleton Safety Element')
            self.free_elements.add(model_id(element))
            self.anchors[item.existing_free_end_id] = position(free)

    def attach(self, client, handle, created):
        graph = client.snapshot_graph(handle)
        by_end = {row['id']: row for row in graph['ends']}
        by_incident = {end_id for row in graph['edges'] for end_id in (row['end1_id'], row['end2_id'])}
        ports = []
        for item in self.attachments:
            require(item.template_vertex in created.vertices, f'Unknown template vertex {item.template_vertex}')
            pair = created.vertices[item.template_vertex]
            port, inside = pair[item.template_half - 1], pair[2 - item.template_half]
            require(port not in by_incident and inside in by_incident and by_end[port]['related_id'] == inside,
                    'Choose a true outward template port with an empty track slot')
            require(item.existing_free_end_id not in by_incident and
                    by_end[item.existing_free_end_id]['related_id'] == item.expected_related_end_id,
                    'The original process does not have the reviewed free End')
            require((by_end[port]['x'], by_end[port]['y']) != tuple(self.anchors[item.existing_free_end_id]),
                    'The template port and existing End must have different drawing coordinates')
            ports.append((item, port))
        applied = []
        for item, port in ports:
            edge = client.create_edge(handle, item.existing_free_end_id, port, length=item.length_m,
                track_name=item.track_name or None, equal_speed=True,
                speeds=[{'index': 0, 'speed12': item.speed_kmh, 'speed21': item.speed_kmh}])
            applied.append({**item.model_dump(), 'template_end_id': port, 'created_edge_id': edge['edge_id']})
        return applied

    def verify_saved(self, path, applied):
        project = load_worksheet(path)
        identities = {ident: kind for ident, kind in self.identities.items() if ident not in self.free_elements}
        require(all(writer.kind(project.model((self.document, ident))) == kind for ident, kind in identities.items()),
                'A pre-existing worksheet model identity changed in the native save')
        require(retained_references(project, self.document, identities) == self.retained,
                'An existing Edge, movement, protection, signal or station reference changed during attachment')
        for record in applied:
            edge = selected(project, self.document, record['created_edge_id'], 'OTEdgeModel')
            expected = [record['existing_free_end_id'], record['template_end_id']]
            speed = course_factories.dictionary(edge.contents[16].value).get('0')
            require([model_id(edge.contents[slot].value) for slot in (7, 8)] == expected
                    and edge.contents[9].values[1] == record['length_m']
                    and speed is not None and
                    [speed.contents[slot].value for slot in (1, 2)] == [record['speed_kmh']] * 2,
                    'Saved connector Edge does not preserve the reviewed Ends, length or directional speeds')
        return {'existing_movement_and_facility_references_preserved': True, 'attachments': applied}
