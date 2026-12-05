"""Exact station identity changes across a selected native project closure."""

from collections import Counter

from . import catalogs, course_factories, route_factory, writer
from . import graph_references, native_connections, station_exchange
from .multi_document.core import layout
from .native_planned_corridor import corridor_shape
from .plot_annotations import BAR_POINT_CHAIN, BAR_POINT_FIELDS
from .zero_operations.station_binding import MODEL, string


def need(condition, message):
    if not condition:
        raise ValueError(message)


def worksheet_slots(root):
    models, _ = route_factory.document(root)
    members = {id(model) for model in models}
    station_models = {id(model) for model in models if writer.kind(model) == 'OTStationModel'}
    for model in writer.objects(root):
        kind = writer.kind(model)
        if kind == 'OTStationModel':
            route_factory.layout(model, kind, 1, MODEL, graphic=True)
            need(id(model) in station_models, 'Worksheet has a StationModel outside its graphic array')
            yield 'station_models', model.contents[7]
        elif kind in ('OTEndModel', 'OTConnModel'):
            if id(model) in members and model.contents[12].value is not None:
                need(id(model.contents[12].value) in station_models,
                     'Worksheet End has a missing StationModel owner')
        elif kind == 'OTBarPoint':
            layout(model, BAR_POINT_CHAIN, BAR_POINT_FIELDS)
            yield 'plot_station_points', model.contents[3]


def timetable_slots(root):
    rows = course_factories.timetable(root)
    for row in rows.values():
        yield 'timetable_rows', row.contents[5]
        for connection in catalogs.array(row.contents[9].value):
            native_connections.connection(connection)
            yield 'connection_station_signs', connection.contents[2]
            yield 'connection_target_station_signs', connection.contents[6]


def corridor_slots(root):
    corridor_shape(root)
    for record in writer.objects(root):
        kind = writer.kind(record)
        if kind == 'OTCorridorStation':
            catalogs.shape(record, kind, 0, ['@', 'iiii', 'iiii'])
            yield 'corridor_stations', record.contents[0]
        elif kind == 'OTCorridorStationSimEvent':
            expected = [[b'f'], [b'f'], [b'i'], [b'i'], [b'i'], [b'@'], [b'@']]
            need(record.clazz.version == 0 and [group.encodings for group in record.contents] == expected,
                 'Unknown Corridor Station event shape')
            yield 'corridor_station_events', record.contents[5]
        elif kind == 'OTSimEventArray':
            need(len(record.contents) == 2 and all(group.encodings == [b'@'] for group in record.contents),
                 'Unknown original simulation event array shape')
            signs = record.contents[1].value
            if signs is not None:
                items = catalogs.array(signs)
                need(len(items) + 1 == len(signs.contents), 'Unknown station-name array shape')
                for group in signs.contents[1:]:
                    yield 'corridor_event_station_labels', group
        elif kind in ('OTNetStation', 'OTTNetElement', 'OTTStationEndModel', 'OTTStationSignalEndModel'):
            # Stock coders put the station sign first for both topology records,
            # and immediately after the inherited fields for both station Ends.
            slot = {'OTNetStation': 0, 'OTTNetElement': 0, 'OTTStationEndModel': -1,
                    'OTTStationSignalEndModel': -3}[kind]
            group = record.contents[slot]
            need(group.encodings == [b'@'], 'Unknown Corridor topology Station reference shape')
            yield 'corridor_topology_stations', group


def selected_slots(root, slots, sign):
    for category, group in slots(root):
        if writer.string(group.value) == sign:
            yield category, group


def change_slots(root, version, groups, value):
    before = writer.fingerprint(root)
    assignments = {}
    replacements = {}
    for group in groups:
        prior = group.value
        if id(prior) not in replacements:
            replacements[id(prior)] = string(value)
        assignments[id(group)] = (group, prior, replacements[id(prior)])
    for group, _, replacement in assignments.values():
        group.value = replacement
    output = writer.dump_verified(root, version)
    for group, prior, _ in assignments.values():
        group.value = prior
    need(writer.fingerprint(root) == before, 'Station rewrite affected a field outside its typed slots')
    return output


def change_station_catalog(raw, old_sign, new_sign):
    root, version, stations, values = station_exchange.read_catalog(raw)
    need(old_sign in stations, f'Unknown Station catalog sign {old_sign!r}')
    need(new_sign not in stations, f'New Station sign {new_sign!r} is already in the catalog')
    index = next(i for i in range(1, len(root.contents), 2)
                 if catalogs.text(root.contents[i].value) == old_sign)
    station = stations[old_sign]
    need(graph_references.incoming(root, station) == 1, 'Selected Station object has other archive owners')
    new_values = {sign: fields for sign, fields in values.items() if sign != old_sign}
    if new_sign is None:
        del root.contents[index:index + 2]
        root.contents[0].value -= 1
        output = writer.dump_verified(root, version)
    else:
        new_values[new_sign] = {**values[old_sign], 'sign': new_sign}
        output = change_slots(root, version, [root.contents[index], station.contents[1]], new_sign)
    need(station_exchange.read_catalog(output)[3] == new_values, 'Station catalog identity/metadata readback differs')
    return output


def edit_project_stations(state, *, old_sign, new_sign=None):
    """Mutate only typed Station sign slots; never replace equal free text."""
    if new_sign is not None:
        course_factories.name(new_sign)
        need(new_sign.strip() and new_sign != old_sign, 'Choose a distinct, nonempty new Station sign')
    members = {name: state['files'][name] for name in state['selected']}
    station_member = state['roles']['stations']
    timetable_member = state['roles']['timetable']
    specs = {member: worksheet_slots for member in state['document_members'].values()}
    specs[timetable_member] = timetable_slots
    for name in members:
        if name.endswith('.otsimcor'):
            specs[name] = corridor_slots
        elif name not in state['roles'].values() and name not in specs:
            need(name.endswith('.run'), f'Unsupported run-bound Station reference carrier: {name}')
    station_output = change_station_catalog(members[station_member], old_sign, new_sign)
    matched = {}
    for name, slots in specs.items():
        root, version = writer.load_next_compatible(members[name])
        existing = list(selected_slots(root, slots, old_sign))
        if new_sign is not None:
            need(not any(selected_slots(root, slots, new_sign)),
                 f'New Station sign {new_sign!r} already has references in {name}')
        if not existing:
            continue
        matched[name] = dict(Counter(category for category, _ in existing))
        if new_sign is None:
            continue
        output = change_slots(root, version, [group for _, group in existing], new_sign)
        fresh, _ = writer.load_next_compatible(output)
        need(not any(selected_slots(fresh, slots, old_sign)) and
             Counter(category for category, _ in selected_slots(fresh, slots, new_sign)) == matched[name],
             f'Station references failed native archive readback in {name}')
        members[name] = output

    if new_sign is None:
        need(not matched, f'Station {old_sign!r} is still referenced: {matched}')
    members[station_member] = station_output
    documents = {name: members[member] for name, member in state['document_members'].items()}
    receipt = {'old_sign': old_sign, 'new_sign': new_sign, 'station_catalog': station_member,
               'changed_station_slots': matched, 'saved_object_ids_preserved': True,
               'native_run_performed': False}
    return members, documents, receipt
