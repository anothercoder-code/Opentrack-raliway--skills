from hashlib import sha256
from pathlib import Path
from types import SimpleNamespace

import pytest

from opentrack_ai.current_archive import infraatlas_exchange, route_factory, writer
from opentrack_ai.current_archive.infraatlas_cross_documents import _plan, _project
from opentrack_ai.current_archive.infraatlas_exchange import (
    _bind_records, _read_worksheet, _route_inventory, _saved_aspects, _signal_fields, _signal_name, _verify_route,
    _verify_protected_worksheet, _verify_signal, inspect_exchange,
)
from opentrack_ai.current_archive.multi_document import generate
from opentrack_ai.current_archive.signal_operating_fields import _append_indications
from opentrack_ai.current_archive.zero_generation import native_signal_routes as native

from test_cross_document_route_native_edit import fixture
from test_itinerary_native_edit import schematic_document


def test_infraatlas_priority_is_retained_within_a_group_and_reset_between_groups():
    xml = (b'<railmlplus><routeGroup id="Local" fromSignalRef="S0" endPointRef="S1">'
           b'<route/><route priority="07"/><route/><route priority=""/><route/>'
           b'</routeGroup><routeGroup id="Another" fromSignalRef="S0" endPointRef="S1">'
           b'<route/></routeGroup></railmlplus>')
    rows = inspect_exchange(xml)['routes']
    assert [(row['priority'], row['native_route_name']) for row in rows] == [
        ('', 'Local '), ('07', 'Local 07'), ('07', 'Local 07'), ('', 'Local '), ('', 'Local '), ('', 'Another '),
    ]
    documents, _ = fixture()
    models, signals, buffers = _read_worksheet(documents['A'])
    existing = _route_inventory(models)
    exchange = {'routes': [rows[0], rows[1], rows[-1]], 'signals': []}
    _, routes, _, _ = _bind_records(exchange, signals, buffers, existing)
    assert [name for _, name in routes] == ['Local ', 'Local 07', 'Another ']

    with pytest.raises(ValueError, match='Route name already exists'):
        _bind_records({'routes': rows, 'signals': []}, signals, buffers, existing)
    with pytest.raises(ValueError, match="'Local '"):
        _bind_records(exchange, signals, buffers, {**existing, next(iter(routes)): []})


def test_infraatlas_reads_end_owned_signal_and_route_owned_aspects():
    documents, _ = fixture()
    _, models = route_factory.document(writer.load_next_compatible(documents['A'])[0])
    start = models[0]
    signal = start.contents[11].value
    fields = _signal_fields(signal)
    assert fields['aspect_codes'] == [0]
    assert fields['show_type'] == signal.contents[9].values[0]
    route, = route_factory.wrapper(start.contents[15].value, 'OTRouteList')
    assert _saved_aspects(route.contents[4].value, route) == [0]

    indication, = route_factory.wrapper(signal.contents[10].value, 'OTSigIndList')
    indication.contents[1].value = signal
    with pytest.raises(ValueError, match='Unknown native aspect value or owner'):
        _signal_fields(signal)


def test_infraatlas_verifies_aspect_membership_and_reports_original_order():
    documents, _ = fixture()
    _, models = route_factory.document(writer.load_next_compatible(documents['A'])[0])
    start = models[0]
    signal = start.contents[11].value
    before = _signal_fields(signal)
    signal.contents[8].values[0] = 25
    signal.contents[9].values[0] = 6
    holder = signal.contents[10].value
    signal.contents[10].value = _append_indications(holder, [], [4042, -1000], start)
    row = {'name': _signal_name(signal), 'aspect_codes': ['H', 'GL', 'H', 'UNKNOWN']}
    native_codes = {'H': -1000, 'GL': 4042, 'UNKNOWN': -2000}

    assert _verify_signal(signal, row, before, native_codes)['aspect_codes'] == [4042, -1000]

    row['aspect_codes'] = ['H']
    with pytest.raises(ValueError, match='Saved Signal indications disagree'):
        _verify_signal(signal, row, before, native_codes)


def test_infraatlas_matches_the_first_route_end_or_paired_name_and_checks_saved_release_order():
    spec = generate.spec()
    spec['vertices'] = [generate.vertex(name, index * 100) for index, name in enumerate('ABCD')]
    edge = spec['edges'][0]
    spec['edges'] = [{**edge, 'key': left + right, 'from': [left, 1], 'to': [right, 0]}
                     for left, right in ('AB', 'BC', 'CD')]
    spec['vertices'][1]['names'][1] = 'shared'
    spec['vertices'][2]['names'][0] = 'shared'
    worksheet, vertices = schematic_document(spec, [('A', 0), ('D', 0)])
    end_ids = [vertices[name][0] for name in 'ABCD']
    worksheet, _ = native.build_route(worksheet, name='Local ', end_ids=end_ids, description='',
                                      release_groups='each_end', reserve_previous=False)
    models, _, _ = _read_worksheet(worksheet)
    (route, identity, ends), = _route_inventory(models)[end_ids[0], 'Local ']
    assert identity['name'] == 'Local '
    row = {'switch_names': [], 'train_detector_names': ['shared', 'B-left', 'C-right'], 'aspect_codes': []}

    assert _verify_route(models, route, ends, row, {})['release_group_end_ids'] == end_ids

    row['train_detector_names'] = ['C-right', 'shared']
    with pytest.raises(ValueError, match='Saved release boundaries disagree'):
        _verify_route(models, route, ends, row, {})

    row['train_detector_names'] = ['absent']
    with pytest.raises(ValueError, match="Expected one train detector 'absent'"):
        _verify_route(models, route, ends, row, {})


def test_infraatlas_single_worksheet_accepts_first_route_id_zero_to_a_buffer(tmp_path, monkeypatch):
    seed, vertices = schematic_document(generate.spec(), [('left', 0), ('right', 0)])
    root, stream = writer.load_next_compatible(seed)
    root.contents[8].values[:] = [40.0, 40.0, 660.0, 480.0]
    root.contents[10].values[:] = [0.0, 0.0, 600.0, 420.0]
    seed = writer.dump_verified(root, stream)
    start, terminal = [vertices[name][0] for name in ('left', 'right')]
    models, _, _ = _read_worksheet(seed)
    assert models[start].contents[19].value == -1
    assert route_factory.physical_buffer(models[terminal], models[vertices['right'][1]])
    name = 'First Bumper 1'
    xml = (b'<railmlplus><routeGroup id="First Bumper" fromSignalRef="S0" endPointRef="right-lef">'
           b'<route priority="1"/></routeGroup></railmlplus>')
    candidate, identity = native.build_route(seed, name=name, end_ids=[start, terminal], description='',
                                             release_groups='global', reserve_previous=False)
    assert identity['array_id'] == 0
    project = tmp_path / 'OTProjects'
    project.mkdir()
    source = project / 'InfraAtlas.xml'
    worksheet = project / 'Line.opentrack'
    saved = project / 'Saved.opentrack'
    source.write_bytes(xml)
    worksheet.write_bytes(seed)
    saved.write_bytes(candidate)

    def original_rpc(handle, digest, routes, mapping_signal, codes):
        assert handle == 1 and digest == sha256(xml).hexdigest() and codes == []
        assert mapping_signal == models[start].contents[11].value.contents[0].value
        assert routes == [{'start_end_id': start, 'route_name': name, 'last_end_id': terminal}]
        return {'source_sha256': digest, 'routes': [{**routes[0], 'array_id': 0}], 'aspect_codes': {}}

    def publish_offline(root, args, mutate, readback, *, stage_sidecars, open_without_images):
        assert root == tmp_path and args.seed_sha256 == sha256(seed).hexdigest() and not open_without_images
        stage_sidecars(tmp_path)
        assert (tmp_path / 'infraatlas-import.xml').read_bytes() == xml
        return readback(saved, mutate(None, SimpleNamespace(import_infraatlas_routes=original_rpc), 1))

    monkeypatch.setattr(infraatlas_exchange, '_publish_native_archive', publish_offline)
    request = infraatlas_exchange.ImportInfraAtlas(
        source={'path': 'OTProjects/InfraAtlas.xml', 'sha256': sha256(xml).hexdigest()},
        worksheet={'path': 'OTProjects/Line.opentrack', 'sha256': sha256(seed).hexdigest()},
        target_path='OTProjects/Published/Line.opentrack', allow_native_launch=True,
    )
    result = infraatlas_exchange.InfraAtlasTools(tmp_path).import_routes(request)
    route, = result['routes']
    assert route['selector'] == {'name': name, 'array_id': 0, 'start_id': start}
    assert route['end_ids'] == route['release_group_end_ids'] == [start, terminal]
    assert result['existing_worksheet_verified'] and worksheet.read_bytes() == seed


@pytest.mark.parametrize('changed', [None, 'edge', 'existing_route'])
def test_infraatlas_worksheet_proof_masks_only_the_added_route_and_native_window_origin(changed):
    seed, vertices = schematic_document(generate.spec(), [('left', 0), ('right', 0)])
    end_ids = [vertices[name][0] for name in ('left', 'right')]
    options = dict(end_ids=end_ids, description='', release_groups='each_end', reserve_previous=False)
    seed, _ = native.build_route(seed, name='Existing', **options)
    candidate, _ = native.build_route(seed, name='Imported', **options)
    before, _ = writer.load_next_compatible(seed)
    after, _ = writer.load_next_compatible(candidate)
    _, before_models = route_factory.document(before)
    _, after_models = route_factory.document(after)
    before.contents[8].values[:] = [40.0, 48.0, 660.0, 480.0]
    after.contents[8].values[:] = [40.0, 40.0, 660.0, 480.0]
    after.contents[10].values[:] = [0.0, 0.0, 600.0, 420.0]
    routes = _route_inventory(after_models)
    incoming, existing = (routes[end_ids[0], name][0][0] for name in ('Imported', 'Existing'))
    report = dict(added={end_ids[0]: {id(incoming)}}, increments={end_ids[0]: 1}, signals=())
    if changed == 'edge':
        edge, = [model for model in after_models.values() if writer.kind(model) == 'OTEdgeModel']
        edge.contents[9].values[1] += 1
    if changed == 'existing_route':
        existing.contents[3].value = native.string('Unreviewed change')
    if changed:
        with pytest.raises(ValueError, match='Unreviewed change to the worksheet'):
            _verify_protected_worksheet(before, after, before_models, after_models, **report)
    else:
        _verify_protected_worksheet(before, after, before_models, after_models, **report)


def test_infraatlas_plans_connector_and_worksheet_qualified_ends():
    paths = {name: Path(f'{name}.opentrack') for name in ('A', 'B')}
    documents = {
        name: schematic_document(generate.spec(), [(side, 0), (side, 1)])[0]
        for name, side in (('A', 'left'), ('B', 'right'))
    }
    documents, _, _ = generate.make_pair(documents, {name: path.as_posix() for name, path in paths.items()})
    root, stream = writer.load_next_compatible(documents['B'])
    models, by_id = route_factory.document(root)
    by_id[1].contents[18].value = native.string('receiving side of connector')
    for model in models:
        if writer.kind(model) == 'OTSignalModel':
            model.contents[13].value = native.string('B' + _signal_name(model))
    documents['B'] = writer.dump_verified(root, stream)

    xml = (b'<railmlplus><routeGroup id="Cross" fromSignalRef="S0" endPointRef="BS0">'
           b'<route><trainDetector refID="receiving side of connector"/>'
           b'<signalAspect code="GL"/></route></routeGroup></railmlplus>')
    records = inspect_exchange(xml)
    project = _project(paths, documents)
    plans, _, _, codes = _plan(project, 'A', records)
    plan, = plans.values()
    assert plan.request({'A': 0, 'B': 1}) == {
        'start_end_id': 0, 'last_end_id': 4, 'route_name': 'Cross ',
        'source_connector_id': 5, 'receiving_connector_id': 0,
        'end_keys': [[0, 0], [0, 4], [1, 4]],
    }
    assert plan.release == (('A', 0), ('A', 4), ('B', 4))
    assert codes == ['GL']
    duplicate = inspect_exchange(xml.replace(b'<route>', b'<route priority="7">', 1)
                                 .replace(b'</routeGroup>', b'<route/></routeGroup>', 1))
    with pytest.raises(ValueError, match="'Cross 7'"):
        _plan(project, 'A', duplicate)
    records['routes'][0]['end_signal_or_buffer_stop_name'] = 'SAME_ID_WRONG_SIGNAL'
    with pytest.raises(ValueError, match='Expected one exact signal'):
        _plan(project, 'A', records)


def test_infraatlas_uses_a_unique_local_signal_before_remote_names():
    paths = {name: Path(f'{name}.opentrack') for name in ('A', 'B')}
    line = generate.spec()
    line['vertices'] += [generate.vertex('local-start', 310), generate.vertex('local-stop', 460)]
    line['edges'].append({**line['edges'][0], 'key': 'local', 'from': ['local-start', 1], 'to': ['local-stop', 0]})
    source, source_ends = schematic_document(line, [('left', 0), ('local-start', 0), ('local-stop', 0)])
    remote, remote_ends = schematic_document(generate.spec(), [('right', 0), ('right', 1)])
    documents, _, _ = generate.make_pair({'A': source, 'B': remote}, {key: path.as_posix() for key, path in paths.items()})

    def renamed(blob, end_id, name):
        root, stream = writer.load_next_compatible(blob)
        _, models = route_factory.document(root)
        models[end_id].contents[11].value.contents[13].value = native.string(name)
        return writer.dump_verified(root, stream)

    remote_target, remote_mate = remote_ends['right']
    documents['B'] = renamed(renamed(documents['B'], remote_target, 'Remote'), remote_mate, 'S2')
    records = inspect_exchange(
        b'<railmlplus><routeGroup id="Local" fromSignalRef="S1" endPointRef="S2"><route/></routeGroup>'
        b'<routeGroup id="Cross" fromSignalRef="S0" endPointRef="Remote"><route/></routeGroup></railmlplus>'
    )
    plans, _, _, _ = _plan(_project(paths, documents), 'A', records)
    local, cross = plans.values()
    assert local.ends == (('A', source_ends['local-start'][0]), ('A', source_ends['local-stop'][0]))
    assert cross.ends[-1] == ('B', remote_target) and cross.receiving == ('B', 0)

    ambiguous = {**documents, 'B': renamed(documents['B'], remote_mate, 'Remote')}
    with pytest.raises(ValueError, match="Expected one exact target signal named 'Remote'"):
        _plan(_project(paths, ambiguous), 'A', records)

    unreachable_local = {**documents, 'A': renamed(documents['A'], source_ends['local-stop'][0], 'Remote')}
    with pytest.raises(ValueError, match='No exact InfraAtlas Route'):
        _plan(_project(paths, unreachable_local), 'A', {**records, 'routes': records['routes'][1:]})


def test_infraatlas_uses_a_unique_local_buffer_before_remote_name_fragments():
    paths = {name: Path(f'{name}.opentrack') for name in ('A', 'B')}
    line = generate.spec()
    for start, stop, x in (('Local-start', 'Local-Bumper', 310), ('Other-start', 'Other-stop', 660)):
        line['vertices'] += [generate.vertex(start, x), generate.vertex(stop, x + 150)]
        line['edges'].append({**line['edges'][0], 'key': start, 'from': [start, 1], 'to': [stop, 0]})
    source, source_ends = schematic_document(line, [('left', 0), ('Local-start', 0)])
    remote_line = generate.spec()
    remote_line['vertices'][1]['names'][0] = 'Remote-Bumper-left'
    remote, remote_ends = schematic_document(remote_line, [('right', 0), ('right', 1)])
    documents, _, _ = generate.make_pair({'A': source, 'B': remote}, {key: path.as_posix() for key, path in paths.items()})
    records = inspect_exchange(
        b'<railmlplus><routeGroup id="Local" fromSignalRef="S1" endPointRef="Bumper"><route/></routeGroup>'
        b'<routeGroup id="Through" fromSignalRef="S0" endPointRef="Remote-Bumper"><route/></routeGroup></railmlplus>'
    )
    plans, _, _, _ = _plan(_project(paths, documents), 'A', records)
    local, remote_buffer = plans.values()
    assert local.ends == (('A', source_ends['Local-start'][0]), ('A', source_ends['Local-Bumper'][0]))
    assert remote_buffer.ends[-1] == ('B', remote_ends['right'][0]) and remote_buffer.receiving == ('B', 0)

    root, stream = writer.load_next_compatible(documents['B'])
    _, models = route_factory.document(root)
    models[remote_ends['right'][0]].contents[11].value.contents[13].value = native.string('Bumper')
    with_remote_signal = {**documents, 'B': writer.dump_verified(root, stream)}
    via_signal = {**records['routes'][1], 'end_signal_or_buffer_stop_name': 'Bumper'}
    plans, _, _, _ = _plan(_project(paths, with_remote_signal), 'A', {**records, 'routes': [via_signal]})
    assert next(iter(plans.values())).ends == remote_buffer.ends

    root, stream = writer.load_next_compatible(documents['A'])
    _, models = route_factory.document(root)
    models[source_ends['Other-stop'][0]].contents[18].value = native.string('Other-Bumper-left')
    ambiguous_local = {**documents, 'A': writer.dump_verified(root, stream)}
    with pytest.raises(ValueError, match="Expected one exact signal or named buffer stop for 'Bumper'"):
        _plan(_project(paths, ambiguous_local), 'A', records)
