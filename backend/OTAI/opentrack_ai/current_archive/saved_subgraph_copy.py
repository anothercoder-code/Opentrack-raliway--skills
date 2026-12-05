"""Copy a portable selected native track graph into an existing worksheet."""

from collections import Counter, defaultdict
import math

from . import path_functions, route_factory, writer
from .graph_references import incoming, incoming_counts
from .multi_document.core import Project, layout, need, sha
from .project_workflow.relocation import connector_layout
from .zero_generation import topology
from .zero_operations.station_binding import MODEL


END_TYPES = ('OTEndModel', 'OTConnModel')
ELEMENT_LAYOUT = ['i', 'f', 'f', 'f', 'i', 'i', '@', '@']
MOVEMENTS = ((15, 'OTRouteList'), (16, 'OTShuntingList'), (17, 'OTPathList'))
GRAPHIC = ['i', 'f', 'f', 'f', 'i', 'i', '@']
LABEL = GRAPHIC + ['@', 'ffff', '@', 'iii', '@', '@']
LOGO = GRAPHIC + ['@', 'ff', 'ffff', 'i']


def model_id(model):
    return model.contents[0].value


def select(by_id, model_id, kinds):
    model = by_id.get(model_id)
    need(writer.kind(model) in kinds, f'Donor model {model_id} is missing or has the wrong type')
    return model


def clear_reference(model, slot, category, detached):
    if model.contents[slot].value is not None:
        model.contents[slot].value = None
        detached[category] += 1


def empty_wrapper(wrapper, cls):
    count = len(route_factory.wrapper(wrapper, cls))
    replacement = path_functions.clone(wrapper)
    replacement.contents[0].value = path_functions.array_like(wrapper.contents[0].value, [])
    return replacement, count


def select_ports(by_id, edges, end_ids):
    ends = {model_id(end): end for end in (select(by_id, ident, END_TYPES) for ident in end_ids)}
    for edge in edges.values():
        route_factory.layout(edge, 'OTEdgeModel', 3, route_factory.EDGE, graphic=True)
        for slot in (7, 8):
            end = edge.contents[slot].value
            need(writer.kind(end) in END_TYPES and by_id.get(model_id(end)) is end and
                 any(edge is end.contents[index].value for index in (9, 10)),
                 'Donor Edge does not have a reciprocal local End')
            ends[model_id(end)] = end
    for end in list(ends.values()):
        related = select(by_id, end.contents[8].value, END_TYPES)
        need(related is not end and related.contents[8].value == model_id(end), 'Nonreciprocal donor double vertex')
        ends[model_id(related)] = related
    for end in ends.values():
        if writer.kind(end) == 'OTConnModel':
            connector_layout(end)
        else:
            route_factory.layout(end, 'OTEndModel', 7, route_factory.END, graphic=True)
    return ends


def select_stations(donor_models, ends, target_models, target_signs):
    selected = {}
    source_end_ids = defaultdict(set)
    for model in donor_models:
        if writer.kind(model) in END_TYPES and model.contents[12].value is not None:
            source_end_ids[id(model.contents[12].value)].add(model_id(model))
    existing_signs = {writer.string(model.contents[7].value) for model in target_models
                      if writer.kind(model) == 'OTStationModel'}
    for end in ends.values():
        station = end.contents[12].value
        if station is None or id(station) in selected:
            continue
        route_factory.layout(station, 'OTStationModel', 1, MODEL, graphic=True)
        need(any(model is station for model in donor_models), 'Station graphic is outside donor worksheet membership')
        sign = writer.string(station.contents[7].value)
        need(sign in target_signs, f'Copied Station sign {sign!r} is absent from the target run-bound catalog')
        need(sign not in existing_signs, f'Target worksheet already contains Station sign {sign!r}')
        need(source_end_ids[id(station)] <= ends.keys(), f'Selection omits End(s) of Station {sign!r}')
        existing_signs.add(sign)
        selected[id(station)] = station
    return list(selected.values())


def prepare_ports(by_id, ends, edges, include_signals, target_signs, detached):
    signals = {}
    elements = {}
    selection = {id(edge) for edge in edges.values()}
    for ident, end in ends.items():
        if writer.kind(end) == 'OTConnModel':
            need(end.contents[27].value == 0, 'Internal connector has no portable ordinary End interpretation')
            end.clazz = end.clazz.superclass
            end.contents = end.contents[:24]
            detached['external_connectors_to_ordinary_ends'] += 1

        old_edges = [end.contents[index].value for index in (9, 10)]
        retained = [edge for edge in old_edges if id(edge) in selection]
        detached['boundary_incident_edges'] += sum(edge is not None for edge in old_edges) - len(retained)
        end.contents[9].value, end.contents[10].value = (retained + [None, None])[:2]
        if len(retained) < 2:
            end.contents[22].value = 0

        signal = end.contents[11].value
        if include_signals and signal is not None:
            route_factory.layout(signal, 'OTSignalModel', 11, route_factory.SIGNAL, graphic=True)
            need(by_id.get(model_id(signal)) is signal and signal.contents[7].value is end,
                 f'Selected End {ident} has a nonreciprocal Signal')
            for indication in route_factory.wrapper(signal.contents[10].value, 'OTSigIndList'):
                route_factory.layout(indication, 'OTSigInd', 0, ['i', '@'])
                indicated_end = indication.contents[1].value
                need(writer.kind(indicated_end) in END_TYPES and ends.get(model_id(indicated_end)) is indicated_end,
                     f'Signal {model_id(signal)} indication leaves the selection. Include that End or omit signals.')
            signals[model_id(signal)] = signal
        else:
            clear_reference(end, 11, 'omitted_signals', detached)

        element = end.contents[7].value
        route_factory.layout(element, 'OTElement', 0, ELEMENT_LAYOUT, graphic=True)
        need(by_id.get(model_id(element)) is element, 'Safety Element is outside donor worksheet membership')
        elements[model_id(element)] = element

        if target_signs is None:
            clear_reference(end, 12, 'station_bindings', detached)
            end.contents[20].value = 1
        clear_reference(end, 13, 'measuring_instruments', detached)
        for index, cls in MOVEMENTS:
            end.contents[index].value, count = empty_wrapper(end.contents[index].value, cls)
            detached['movement_definitions'] += count
        end.contents[19].value = -1

    for end in ends.values():
        paired = ends[end.contents[8].value]
        if paired.contents[10].value is None:
            end.contents[21].value = topology.flt(0., 'non-turnout switch time')

    for element in elements.values():
        old = path_functions.mutable_array(element.contents[7].value)
        retained = [end for end in old if writer.kind(end) in END_TYPES and ends.get(model_id(end)) is end]
        need(retained and all(end.contents[7].value is element for end in retained),
             'Safety Element membership is not reciprocal')
        element.contents[7].value = path_functions.array_like(element.contents[7].value, retained)
        detached['safety_members_outside_selection'] += len(old) - len(retained)
    return signals, elements


def prepare_track_edges(edges, detached):
    for edge in edges.values():
        for slot in (13, 14):
            other = edge.contents[slot].value
            if other is not None and (writer.kind(other) != 'OTEdgeModel' or edges.get(model_id(other)) is not other):
                clear_reference(edge, slot, 'external_exclusion_links', detached)
            elif other is not None:
                peer_slot = 14 if slot == 13 else 13
                need(other.contents[peer_slot].value is edge, 'Selected Edge exclusion link is not reciprocal')
        clear_reference(edge, 17, 'power_supply_bindings', detached)
        clear_reference(edge, 18, 'propulsion_segment_bindings', detached)


def decoration_frame(model):
    kind = writer.kind(model)
    if kind == 'OTLabelModel':
        return 8
    if kind == 'OTLogoModel':
        return 9
    return None


def select_decorations(root, by_id, graphic_ids, owners, include_attached_labels):
    if not graphic_ids and not include_attached_labels:
        return {}, set()
    counts = incoming_counts(root)
    decorations = {}
    attached = set()

    def add(model, owner):
        mid = model_id(model)
        need(by_id.get(mid) is model and mid not in decorations, 'Ambiguous copied decoration membership')
        need(model.contents[6].value is None and counts[id(model)] == (1 if owner is None else 2),
             'Copied decoration has an unsupported owner, child or archive observer')
        kind = writer.kind(model)
        if kind == 'OTLabelModel':
            route_factory.layout(model, kind, 1, LABEL, graphic=True)
            _, label_type, flags = model.contents[10].values
            need(model.contents[9].value is owner and flags in (0, 1)
                 and (label_type == 0 if owner is None else label_type != 1),
                 'Use persistent labels with a reciprocal selected owner or standalone free text')
            data = model.contents[7].value
            need(writer.kind(data) in ('NSData', 'NSMutableData'),
                 'Expected a native saved text data record')
            size, payload = [group.value for group in data.contents]
            need(type(size) is int and 0 < size <= 1024 * 1024 and
                 data.contents[0].encodings == [b'i'] and data.contents[1].encodings == [f'[{size}c]'.encode('ascii')]
                 and isinstance(payload, writer.Array) and type(payload.elements) is bytes
                 and len(payload.elements) == size, 'Unsupported saved label payload')
        else:
            need(kind == 'OTLogoModel' and owner is None, 'Expected a standalone image')
            route_factory.layout(model, kind, 1, LOGO, graphic=True)
            need(writer.kind(model.contents[7].value) in ('NSBitmapImageRep', 'NSEPSImageRep'),
                 'Select a native embedded bitmap or EPS image')
        frame = model.contents[decoration_frame(model)].values
        need(all(map(math.isfinite, frame)) and all(0 < dimension <= 100000 for dimension in frame[2:]),
             'Copied native decoration must have a finite frame and positive dimensions')
        decorations[mid] = model
        if owner is not None:
            attached.add(id(owner))

    for mid in graphic_ids:
        add(select(by_id, mid, ('OTLabelModel', 'OTLogoModel')), None)
    if include_attached_labels:
        for owner in owners:
            label = owner.contents[6].value
            if label is not None:
                need(writer.kind(label) == 'OTLabelModel', 'Unsupported attachment on a copied model')
                add(label, owner)
    return decorations, attached


def translate(models, dx, dy):
    for model in models:
        if writer.kind(model) == 'OTElement':
            continue
        frame_slot = decoration_frame(model)
        for axis, delta in enumerate((dx, dy)):
            if delta:
                point = model.contents[2 + axis]
                point.value = topology.flt(float(point.value) + delta, 'copy offset')
                if frame_slot is not None:
                    frame = model.contents[frame_slot].values
                    frame[axis] = topology.flt(float(frame[axis]) + delta, 'copy frame offset')


def validate_graph_selection(field, models, target_root):
    signatures = defaultdict(set)
    for obj in writer.objects(target_root):
        signatures[obj.clazz.name].add(topology.signature(obj.clazz))
    selected_ids = {id(model) for model in models}
    envelope = path_functions.array_like(field, models)
    for obj in writer.objects(envelope):
        signature = topology.signature(obj.clazz)
        need(not signatures[obj.clazz.name] or signatures[obj.clazz.name] == {signature},
             f'Copied class version conflicts with target archive: {writer.kind(obj)}')
        signatures[obj.clazz.name].add(signature)
        if (b'OTGraphicModel', 1) in signature:
            need(id(obj) in selected_ids, f'Copied graph still owns an unselected {writer.kind(obj)}')
    return envelope


def independent_models(target_root, version, envelope):
    probe = path_functions.clone(target_root)
    probe.contents[2].value = envelope
    # The probe needs the current worksheet layout, but none of the existing
    # itinerary definitions or occupancy groups may follow the copied selection.
    for index in (5, 12):
        wrapper = path_functions.clone(target_root.contents[index].value)
        wrapper.contents[0].value = path_functions.array_like(wrapper.contents[0].value, [])
        probe.contents[index].value = wrapper
    raw = writer.dump_verified(probe, version)
    project = Project({'Copied': raw}, document_paths={'Copied': 'Copied.opentrack'},
                      expected_hashes={'Copied': sha(raw)}, complete_document_set=True)
    return project.models['Copied']


def copy_saved_track_subgraph(donor_blob, target_blob, *, edge_ids, end_ids, dx, dy, include_signals, target_signs,
                              graphic_ids=(), include_attached_labels=False):
    donor_root, donor_version = writer.load_next_compatible(donor_blob)
    target_root, version = writer.load_next_compatible(target_blob)
    need(donor_version == version, 'Donor and target use different native archive stream versions')
    donor_models, source_ids = route_factory.document(donor_root)
    target_models, target_ids = route_factory.document(target_root)
    field = target_root.contents[2]
    need(incoming(target_root, field.value) == 1, 'Target worksheet graphic array has other archive owners')
    edges = {ident: select(source_ids, ident, ('OTEdgeModel',)) for ident in edge_ids}
    ends = select_ports(source_ids, edges, end_ids)
    stations = [] if target_signs is None else select_stations(donor_models, ends, target_models, target_signs)
    detached = Counter()
    signals, elements = prepare_ports(source_ids, ends, edges, include_signals, target_signs, detached)
    prepare_track_edges(edges, detached)
    owners = (*ends.values(), *edges.values(), *signals.values(), *stations)
    decorations, attached = select_decorations(donor_root, source_ids, graphic_ids, owners, include_attached_labels)
    wanted = {id(obj) for obj in (*owners, *elements.values(), *decorations.values())}
    selected = [obj for obj in donor_models if id(obj) in wanted]
    need(selected and len(selected) == len(wanted), 'Selected model membership is not closed in the donor worksheet')
    need(len(selected) <= 10000, 'Selected track graph exceeds 10000 native graphic objects')

    first_id = max(target_ids, default=-1) + 1
    need(0 <= first_id and first_id + len(selected) - 1 <= 2147483647, 'Target model IDs exhausted')
    mapping = {model_id(model): first_id + index for index, model in enumerate(selected)}
    translate(selected, dx, dy)
    for model in selected:
        model.contents[0].value = mapping[model_id(model)]
        if id(model) not in attached:
            clear_reference(model, 6, 'graphic_labels', detached)
        if writer.kind(model) == 'OTEndModel':
            model.contents[8].value = mapping[model.contents[8].value]

    envelope = validate_graph_selection(field.value, selected, target_root)
    additions = independent_models(target_root, version, envelope)
    field.value = path_functions.array_like(field.value, target_models)
    before = writer.fingerprint(target_root)
    field.value = path_functions.array_like(field.value, [*target_models, *additions])
    output = writer.dump_verified(target_root, version)
    fresh, _ = writer.load_next_compatible(output)
    fresh_models, fresh_ids = route_factory.document(fresh)
    need(list(fresh_ids) == [*target_ids, *mapping.values()], 'Copied identities failed cold readback')
    fresh_array = fresh.contents[2]
    selected_array = path_functions.array_like(fresh_array.value, fresh_models[len(target_models):])
    need(writer.fingerprint(selected_array) == writer.fingerprint(envelope), 'Copied subgraph failed cold graph readback')
    fresh_array.value = path_functions.array_like(fresh_array.value, fresh_models[:len(target_models)])
    need(writer.fingerprint(fresh) == before, 'Current target graph changed outside the appended selection')
    return output, {
        'model_id_map': [{'donor_id': old, 'target_id': new, 'kind': writer.kind(fresh_ids[new])}
                         for old, new in mapping.items()],
        'detached_boundaries': {key: amount for key, amount in detached.items() if amount},
        'offset': {'x': dx, 'y': dy},
        'target_before_graph_preserved': True,
        'native_application_started': False,
        **({'copied_decorations': {'standalone': len(graphic_ids), 'attached_labels': len(attached),
                                    'payload_and_owner_links_cold_verified': True}} if decorations else {}),
    }
