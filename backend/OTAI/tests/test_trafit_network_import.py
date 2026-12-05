from pathlib import Path

import pytest

from opentrack_ai.current_archive import path_functions, route_factory, writer
from opentrack_ai.current_archive.current_shunting_workflow import core as shunting
from opentrack_ai.current_archive.finite_itinerary_workflow import create_finite_itinerary
from opentrack_ai.current_archive.itinerary_document_open_plan import movement_chain_sha
from opentrack_ai.current_archive.itinerary_edit_tools import EditableItineraryProject
from opentrack_ai.current_archive.multi_document import generate, operations
from opentrack_ai.current_archive.project_workflow.relocation import relocate_destination_catalog
from opentrack_ai.current_archive.tools import sha
from opentrack_ai.current_archive.trafit_network_import import (
    _strip_reviewed_path_additions, parse_trafit_import, plan_trafit_import,
)
from opentrack_ai.current_archive.treno_network_import_preflight import verify_import_pair
from opentrack_ai.errors import APIError
from opentrack_ai.runtime_trafit_cross_documents import TrafitCrossDocumentReadback
from opentrack_ai.runtime_treno_cross_documents import _project
from opentrack_ai.runtime_treno_network_tools import _single_trafit_import_options, _verify_single_trafit_dependency_receipt

from test_itinerary_native_edit import fixture as line_fixture, schematic_document, with_overlap


STOCK_XML = b'''<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE trafit SYSTEM "trafit.dtd">
<trafIT>
<itineraries>
</itineraries>
<paths>
</paths>
<routes>
</routes>
<shuntings>
</shuntings>
<vertices>
    <stationvertex name="AW-left" station="AW" neighbourid="1" documentname="Diamond" id="0" />
    <vertex name="AH-left" station="" edge1="40" neighbourid="5" documentname="Diamond" id="4" />
</vertices>
<edges>
    <edge vertex1="1" vertex2="4" length="650" documentname="Diamond" id="40" />
</edges>
</trafIT>
'''


def test_original_trafit_topology_rows_with_space_before_close():
    paths, itineraries, ignored = parse_trafit_import(STOCK_XML)

    assert paths == itineraries == []
    assert ignored == {"routes": 0, "shuntings": 0, "vertices": 2, "edges": 1}


def test_original_trafit_vertex_allows_document_qualified_neighbour():
    cross = STOCK_XML.replace(b'neighbourid="5"', b'neighbourdocumentname="Receiving" neighbourid="5"')
    assert parse_trafit_import(cross) == parse_trafit_import(STOCK_XML)
    with pytest.raises(ValueError, match='Unexpected row'):
        parse_trafit_import(cross.replace(b'neighbourdocumentname', b'otherdocumentname'))


@pytest.mark.parametrize(('original', 'replacement', 'error'), [
    (b'length="650" ', b'', 'Unexpected row'),
    (b'id="40" />', b'id="40"  />', 'one-tag-per-line'),
])
def test_spaced_topology_rows_keep_field_and_line_validation(original, replacement, error):
    with pytest.raises(ValueError, match=error):
        parse_trafit_import(STOCK_XML.replace(original, replacement))


@pytest.fixture
def mixed_itinerary():
    docs = {}
    for name in ('A', 'B'):
        layout = generate.spec()
        if name == 'B':
            layout['vertices'].append(generate.vertex('terminal', 430))
            layout['edges'].append({**layout['edges'][0], 'key': 'outbound',
                                    'from': ['right', 1], 'to': ['terminal', 0]})
        signal_vertex = 'left' if name == 'A' else 'right'
        docs[name], vertex_ids = schematic_document(layout, [(signal_vertex, 0), (signal_vertex, 1)])
    paths = {name: f'{name}.opentrack' for name in docs}
    docs, catalog, _ = generate.make_pair(docs, paths)
    root, version = writer.load(docs['B'])
    _, models = route_factory.document(root)
    end = vertex_ids['terminal'][0]
    owner = models[4]
    path_id = owner.contents[19].value + 1
    path = shunting.build_shunting_path([owner, models[end]], path_id, {
        'name': 'Shunt onward', 'description': '', 'end_ids': [4, end], 'speed_kmh': 25.0,
        'release_time_s': 5, 'reservation_time_s': 0,
    })
    writer.set_elements(owner.contents[16].value.contents[0].value, [path])
    owner.contents[19].value = path_id
    docs['B'] = writer.dump_verified(root, version)
    xml = b'''<?xml version="1.0" encoding="UTF-8"?>
<trafIT>
<itineraries>
<itinerary name="Mixed operation">
<path name="P:A-B" documentname="A" id="0"/>
<path name="Shunt onward" documentname="B" id="4"/>
</itinerary>
</itineraries>
<paths>
<path name="P:A-B" documentname="A" id="0">
<route name="R:A-B" documentname="A" id="0"/>
</path>
</paths>
</trafIT>
'''
    return docs, catalog, xml, end, path_id


def read_project(docs, catalog):
    return _project([(Path(f'{name}.opentrack'), blob) for name, blob in docs.items()], catalog,
                    project_type=TrafitCrossDocumentReadback.project_type)


def test_cross_document_itinerary_only_reuses_reviewed_paths_and_preserves_receiving_worksheet(mixed_itinerary):
    docs, catalog, xml, end, _ = mixed_itinerary
    root, version = writer.load(docs['B'])
    _, models = route_factory.document(root)
    owner = models[4]
    route_id = owner.contents[19].value + 1
    route = generate.route('R:B onward', route_id, 4, [owner, models[end]], -1)
    writer.set_elements(owner.contents[15].value.contents[0].value, [route])
    owner.contents[19].value = route_id
    docs['B'] = writer.dump_verified(root, version)
    document_paths = {name: f'{name}.opentrack' for name in docs}

    def dependencies():
        return {'document_paths': document_paths, 'complete_document_set': True,
                'expected_hashes': {**{name: sha(blob) for name, blob in docs.items()}, '$dest_catalog': sha(catalog)},
                'project_type': EditableItineraryProject}

    docs, path = operations.create_path(docs, catalog, name='P:B onward', routes=[
        {'document': 'B', 'name': 'R:B onward', 'array_id': route_id, 'start_id': 4},
    ], **dependencies())
    xml = xml.replace(b'Mixed operation', b'Existing paths only').replace(b'Shunt onward', b'P:B onward')
    xml = xml[:xml.index(b'<paths>')] + b'<paths>\n</paths>\n</trafIT>\n'
    review = TrafitCrossDocumentReadback
    before = read_project(docs, catalog)
    plan = review.plan(xml, before, list(docs))
    assert plan['expected_path_spans'] == [[1, 4, 1], [path['created']['array_id'], end, 1]]
    assert plan['path_count'] == 0 and plan['path_writes'] == []
    assert plan['itinerary_owners'] == [0] and plan['worksheet_write_documents'] == ['A']
    assert plan['cross_document_handoffs'] == 1 and plan['automatic_shunting_path_references'] == 0
    references = [{'document': 'A', 'name': 'P:A-B', 'array_id': 1, 'start_id': 0}, path['created']]
    output, _ = create_finite_itinerary(docs, catalog, name='Existing paths only', paths=references, **dependencies())
    assert output['documents']['B'] == docs['B']
    after = read_project(output['documents'], output['catalog'])
    result = review.verify_plan(plan, before, after)
    assert result['imported_paths'] == [] and result['imported_itineraries'] == ['Existing paths only']
    assert result['verified_itinerary_owners'] == [0] and result['itinerary_additions_by_document'] == [1, 0]
    retained = review.plan(xml, after, list(docs))
    assert retained['itinerary_owners'] == retained['worksheet_write_documents'] == []
    assert retained['retained_identical_itineraries'] == ['Existing paths only']

    with pytest.raises(ValueError, match='No existing ordinary Path'):
        review.plan(xml.replace(b'P:B onward', b'P:absent'), before, list(docs))
    with pytest.raises(ValueError, match='requires existing ordinary Paths'):
        review.plan(xml.replace(b'P:B onward', b'Shunt onward'), before, list(docs))
    with pytest.raises(ValueError, match='requires an exact connector handoff'):
        review.plan(xml.replace(b'<path name="P:B onward" documentname="B" id="4"/>\n', b''), before, list(docs))


@pytest.mark.parametrize('drop_shunting', [False, True])
def test_cross_document_mixed_itinerary_preflight_and_archive_readback(mixed_itinerary, drop_shunting):
    docs, catalog, xml, end, path_id = mixed_itinerary
    review = TrafitCrossDocumentReadback
    before = read_project(docs, catalog)
    plan = review.plan(xml, before, list(docs))
    assert plan['expected_path_spans'] == [[1, 4, 1], [path_id, end, 1, [
        -1, -1, movement_chain_sha([('B', 4), ('B', end)]),
    ]]]
    assert plan['cross_document_handoffs'] == plan['automatic_shunting_path_references'] == 1
    assert plan['worksheet_write_documents'] == ['A']
    assert plan['itineraries'][0]['runtime_end_keys'] == [('A', 0), ('A', 4), ('B', 4), ('B', end)]

    references = [{'document': 'A', 'name': 'P:A-B', 'array_id': 1, 'start_id': 0}]
    if not drop_shunting:
        references.append({'document': 'B', 'name': 'Shunt onward', 'array_id': path_id, 'start_id': 4})
    output, _ = create_finite_itinerary(
        docs, catalog, document_paths={name: f'{name}.opentrack' for name in docs},
        expected_hashes={**{name: sha(blob) for name, blob in docs.items()}, '$dest_catalog': sha(catalog)},
        complete_document_set=True, name='Mixed operation', paths=references, project_type=EditableItineraryProject,
    )
    assert output['documents']['B'] == docs['B']
    after = read_project(output['documents'], output['catalog'])
    if drop_shunting:
        with pytest.raises(ValueError, match='saved cross-worksheet Itinerary differs'):
            review.verify_plan(plan, before, after)
        return
    result = review.verify_plan(plan, before, after)
    assert result['verified_automatic_shunting_path_references'] == 1
    assert result['imported_itineraries'] == ['Mixed operation']
    assert result['companion_documents_byte_identical'] == ['B']


@pytest.mark.parametrize(('original', 'changed', 'match'), [
    (b'<route name="R:A-B" documentname="A" id="0"/>',
     b'<shunting name="Shunt onward" documentname="B" id="4"/>', 'Only a full stock export'),
    (b'<path name="P:A-B" documentname="A" id="0">',
     b'<path name="SHUNT ONWARD" documentname="B" id="4">', 'collides with an automatic Shunting Path'),
    (b'<path name="Shunt onward" documentname="B" id="4"/>',
     b'<path name="Shunt onward" documentname="B" id="5"/>', 'No existing ordinary Path'),
])
def test_cross_document_shunting_remains_a_reference_only(mixed_itinerary, original, changed, match):
    docs, catalog, xml, _, _ = mixed_itinerary
    with pytest.raises(ValueError, match=match):
        TrafitCrossDocumentReadback.plan(xml.replace(original, changed), read_project(docs, catalog), list(docs))


@pytest.fixture(scope='module')
def local_shunting_line():
    docs, catalog, paths, references = line_fixture('D:/Source/Line.opentrack')
    docs['Line'] = with_overlap(docs['Line'])
    ordinary = references[-1]
    project = _project([(Path(paths['Line']), docs['Line'])], catalog, project_type=EditableItineraryProject)
    _, models = route_factory.document(project.roots['Line'])
    (owner, name), chain = next(iter(project.shunting_movements.items()))
    path, = route_factory.wrapper(models[owner[1]].contents[16].value, 'OTShuntingList')
    shunt = {'document': 'Line', 'name': name, 'array_id': path.contents[2].values[0], 'start_id': owner[1]}
    xml = f'''<?xml version="1.0" encoding="UTF-8"?>
<trafIT>
<itineraries>
<itinerary name="Local mixed service">
<path name="{ordinary['name']}" documentname="Line" id="{ordinary['start_id']}"/>
<path name="{shunt['name']}" documentname="Line" id="{shunt['start_id']}"/>
</itinerary>
</itineraries>
<paths>
</paths>
</trafIT>
'''.encode('ascii')
    return docs, catalog, paths, [ordinary, shunt], list(chain), xml


def create_local_candidate(docs, catalog, paths, references):
    return create_finite_itinerary(
        docs, catalog, document_paths=paths,
        expected_hashes={**{name: sha(blob) for name, blob in docs.items()}, '$dest_catalog': sha(catalog)},
        complete_document_set=True, name='Local mixed service', paths=references, project_type=EditableItineraryProject,
    )[0]


def test_single_worksheet_mixed_itinerary_cold_read(local_shunting_line):
    docs, catalog, source_paths, references, chain, xml = local_shunting_line
    source = docs['Line']
    plan = plan_trafit_import(xml, source, catalog, 'Line')
    assert plan['automatic_shunting_path_references'] == 1
    assert _single_trafit_import_options(plan) == {'worksheet_dependencies': {
        'worksheets': [], 'expected_path_spans': [
            [references[0]['array_id'], chain[0][1], 0],
            [references[1]['array_id'], chain[-1][1], 0, [-1, -1, movement_chain_sha(chain)]],
        ],
    }}
    candidate_paths = {'Line': 'D:/Candidate/Line.opentrack'}
    rebound, _ = relocate_destination_catalog(catalog, source='D:/Source', target='D:/Candidate',
                                               documents=['Line.opentrack'])
    candidate = create_local_candidate(docs, rebound, candidate_paths, references)
    audited = _strip_reviewed_path_additions(plan, source, candidate['documents']['Line'])
    detail = verify_import_pair(plan, source, catalog, audited, candidate['catalog'],
                                source_paths['Line'], candidate_paths['Line'])
    assert detail['imported_itineraries'] == ['Local mixed service']

    incomplete = create_local_candidate(docs, rebound, candidate_paths, references[:1])
    missing_shunt = _strip_reviewed_path_additions(plan, source, incomplete['documents']['Line'])
    with pytest.raises(ValueError, match='differs across the saved definition and index'):
        verify_import_pair(plan, source, catalog, missing_shunt, incomplete['catalog'],
                           source_paths['Line'], candidate_paths['Line'])


@pytest.mark.parametrize(('policy', 'changed_description', 'writes'), [
    (None, False, False), ('keep', True, False), ('replace', True, True), ('replace_all', True, True),
])
def test_single_worksheet_mixed_itinerary_retention_and_conflict_receipts(
        local_shunting_line, policy, changed_description, writes):
    docs, catalog, paths, references, _, xml = local_shunting_line
    prior = create_local_candidate(docs, catalog, paths, references)
    source = prior['documents']['Line']
    if changed_description:
        xml = xml.replace(b'<itinerary name="Local mixed service">',
                          b'<itinerary name="Local mixed service" description="Revised">')
    plan = plan_trafit_import(xml, source, prior['catalog'], 'Line', itinerary_conflict_policy=policy,
                             source_path=paths['Line'])
    assert plan['itinerary_count'] == plan['automatic_shunting_path_references'] == int(writes)
    assert plan['retained_identical_itinerary_count'] == int(not changed_description)
    assert plan['reviewed_automatic_shunting_path_references'] == 1
    assert 'worksheet_dependencies' in _single_trafit_import_options(plan)
    receipt = {'candidate_worksheet_sha256': 'changed' if writes else 'source', 'worksheet_saved': writes,
               'owner_worksheet_unchanged': not writes, 'itinerary_count': int(writes),
               'native_shunting_path_references': 1, 'reviewed_path_references': 2}
    _verify_single_trafit_dependency_receipt(plan, receipt, 'source')
    with pytest.raises(APIError, match='worksheet writes differ'):
        _verify_single_trafit_dependency_receipt(plan, {**receipt, 'worksheet_saved': not writes}, 'source')


def test_single_worksheet_itinerary_only_binds_an_existing_ordinary_path(local_shunting_line):
    docs, catalog, source_paths, references, chain, xml = local_shunting_line
    ordinary, shunt = references
    xml = xml.replace(f'<path name="{shunt["name"]}" documentname="Line" id="{shunt["start_id"]}"/>\n'.encode(), b'')
    source = docs['Line']
    plan = plan_trafit_import(xml, source, catalog, 'Line')
    assert plan['path_count'] == 0 and plan['itinerary_count'] == 1
    assert plan['reviewed_automatic_shunting_path_references'] == 0
    assert _single_trafit_import_options(plan) == {'worksheet_dependencies': {
        'worksheets': [], 'expected_path_spans': [[ordinary['array_id'], chain[0][1], 0]],
    }}

    candidate_paths = {'Line': 'D:/Candidate/Line.opentrack'}
    rebound, _ = relocate_destination_catalog(catalog, source='D:/Source', target='D:/Candidate',
                                               documents=['Line.opentrack'])
    candidate = create_local_candidate(docs, rebound, candidate_paths, [ordinary])
    audited = _strip_reviewed_path_additions(plan, source, candidate['documents']['Line'])
    detail = verify_import_pair(plan, source, catalog, audited, candidate['catalog'],
                                source_paths['Line'], candidate_paths['Line'])
    assert detail['imported_itineraries'] == ['Local mixed service']

    missing = xml.replace(f'<path name="{ordinary["name"]}"'.encode(), b'<path name="Unknown Path"')
    with pytest.raises(ValueError, match='unambiguous ordinary Path'):
        plan_trafit_import(missing, source, catalog, 'Line')
    receipt = {'candidate_worksheet_sha256': 'changed', 'worksheet_saved': True,
               'owner_worksheet_unchanged': False, 'itinerary_count': 1,
               'native_shunting_path_references': 0, 'reviewed_path_references': 1}
    _verify_single_trafit_dependency_receipt(plan, receipt, 'source')
    with pytest.raises(APIError, match='Path references or worksheet writes differ'):
        _verify_single_trafit_dependency_receipt(plan, {**receipt, 'reviewed_path_references': 0}, 'source')


def test_legacy_single_worksheet_ordinary_path_uses_original_native_options(local_shunting_line):
    docs, catalog, _, references, _, xml = local_shunting_line
    ordinary, shunt = references
    xml = xml.replace(f'<path name="{shunt["name"]}" documentname="Line" id="{shunt["start_id"]}"/>\n'.encode(), b'')
    xml = xml.replace(b'<paths>\n</paths>', f'''<paths>
<path name="{ordinary['name']}" documentname="Line" id="{ordinary['start_id']}">
<route name="R0" documentname="Line" id="0"/>
<route name="R1" documentname="Line" id="4"/>
</path>
</paths>'''.encode())
    plan = plan_trafit_import(xml, docs['Line'], catalog, 'Line')
    assert plan['itinerary_count'] == 1 and plan['retained_identical_path_count'] == 1
    assert _single_trafit_import_options(plan) == {}


def path_only_xml(name, document, routes, *, empty_itineraries=False):
    raw = ['<?xml version="1.0" encoding="UTF-8"?>', '<trafIT>']
    if empty_itineraries:
        raw.extend(['<itineraries>', '</itineraries>'])
    raw.extend(['<paths>', f'<path name="{name}" documentname="{document}" id="{routes[0][1]}">'])
    raw.extend(f'<route name="{route}" documentname="{document}" id="{start}"/>' for route, start in routes)
    return ('\n'.join([*raw, '</path>', '</paths>', '</trafIT>', ''])).encode()


@pytest.mark.parametrize('empty_itineraries', [False, True])
def test_standalone_path_preflight_and_retained_replay(local_shunting_line, empty_itineraries):
    docs, catalog, _, references, _, _ = local_shunting_line
    name = references[0]['name']
    source = docs['Line']
    xml = path_only_xml('Standalone path', 'Line', [('R0', 0), ('R1', 4)], empty_itineraries=empty_itineraries)
    paths, itineraries, ignored = parse_trafit_import(xml)
    plan = plan_trafit_import(xml, source, catalog, 'Line')
    path_id = plan['paths'][0]['path_array_id']
    assert len(paths) == plan['path_count'] == 1 and not itineraries and not ignored
    assert plan['itinerary_count'] == 0
    assert _single_trafit_import_options(plan) == {'worksheet_dependencies': {
        'worksheets': [], 'expected_path_spans': [], 'path_writes': [[0, 0, path_id]],
    }}
    retained = plan_trafit_import(xml.replace(b'Standalone path', name.encode()), source, catalog, 'Line')
    assert retained['retained_identical_path_count'] == 1
    assert retained['path_count'] == 0 and not retained['path_writes']
    assert _strip_reviewed_path_additions(retained, source, source) == source
    with pytest.raises(ValueError, match='unambiguous owner match'):
        plan_trafit_import(xml.replace(b'name="R1"', b'name="No such Route"'), source, catalog, 'Line')


def test_standalone_path_empty_projection_rejected():
    with pytest.raises(ValueError, match='at least one Path or Itinerary'):
        parse_trafit_import(b'<?xml version="1.0" encoding="UTF-8"?>\n<trafIT>\n<paths>\n</paths>\n</trafIT>\n')


def stock_shunting_export(xml, document, name, start, end):
    wrapper = f'''<path name="{name}" documentname="{document}" id="{start}">
<shunting name="{name}" documentname="{document}" id="{start}"/>
</path>
'''
    banks = f'''<routes>
</routes>
<shuntings>
<shunting name="{name}" documentname="{document}" id="{start}">
<vertex name="Start" station="" documentname="{document}" id="{start}"/>
<vertex name="End" station="" documentname="{document}" id="{end}"/>
</shunting>
</shuntings>
<vertices>
</vertices>
<edges>
</edges>
'''
    return xml.replace(b'</paths>', wrapper.encode() + b'</paths>').replace(b'</trafIT>', banks.encode() + b'</trafIT>')


def test_full_stock_shunting_declaration_retains_single_worksheet_wrapper(local_shunting_line):
    docs, catalog, paths, references, chain, xml = local_shunting_line
    shunt = references[1]
    xml = stock_shunting_export(xml, 'Line', shunt['name'], shunt['start_id'], chain[-1][1])
    plan = plan_trafit_import(xml, docs['Line'], catalog, 'Line')
    assert plan['retained_shunting_path_declarations'] == plan['retained_identical_path_count'] == 1
    assert plan['path_count'] == 0
    assert plan['ignored_collection_counts']['shuntings'] == 1
    assert plan['expected_path_spans'][1][3] == [-1, -1, movement_chain_sha(chain)]
    candidate = create_local_candidate(docs, catalog, paths, references)['documents']['Line']
    _strip_reviewed_path_additions(plan, docs['Line'], candidate)
    for level in ('wrapper', 'body'):
        root, version = writer.load_next_compatible(candidate)
        _, ends = route_factory.document(root)
        path, = route_factory.wrapper(ends[shunt['start_id']].contents[16].value, 'OTShuntingList')
        if level == 'body':
            path, = path_functions.mutable_array(path.contents[0].value)
        assert writer.string(path.contents[3].value) == 'Stored overlap'
        path.contents[3].value = path_functions.fresh_string(path.contents[3].value, 'Changed archive description')
        with pytest.raises(ValueError, match='An original graphic, movement'):
            _strip_reviewed_path_additions(plan, docs['Line'], writer.dump_verified(root, version))


def test_full_stock_shunting_declaration_retains_cross_worksheet_wrapper(mixed_itinerary):
    docs, catalog, xml, end, path_id = mixed_itinerary
    xml = stock_shunting_export(xml, 'B', 'Shunt onward', 4, end)
    plan = TrafitCrossDocumentReadback.plan(xml, read_project(docs, catalog), list(docs))
    assert plan['retained_shunting_path_declarations'] == 1 and plan['retained_identical_path_count'] == 2
    assert plan['path_count'] == 0 and plan['worksheet_write_documents'] == ['A']
    assert plan['expected_path_spans'][1] == [path_id, end, 1, [-1, -1, movement_chain_sha([('B', 4), ('B', end)])]]


@pytest.mark.parametrize(('change', 'match'), [
    ('mixed_members', 'single automatic Shunting Path member'),
    ('different_member', 'member differs from its wrapper'),
    ('different_chain', 'declaration differs from the saved wrapper or body'),
    ('new_shunting', 'unambiguous ordinary Path'),
    ('matching_description', 'automatic Shunting Path wrapper omits description'),
    ('empty_description', 'automatic Shunting Path wrapper omits description'),
])
def test_full_stock_shunting_declaration_requires_exact_existing_body(local_shunting_line, change, match):
    docs, catalog, _, references, chain, xml = local_shunting_line
    shunt = references[1]
    xml = stock_shunting_export(xml, 'Line', shunt['name'], shunt['start_id'], chain[-1][1])
    member = f'<shunting name="{shunt["name"]}" documentname="Line" id="{shunt["start_id"]}"/>'.encode()
    if change == 'mixed_members':
        xml = xml.replace(member, member + b'\n<route name="R1" documentname="Line" id="4"/>')
    elif change == 'different_member':
        xml = xml.replace(member, member.replace(b'documentname="Line"', b'documentname="Other"'))
    elif change == 'different_chain':
        xml = xml.replace(f'<vertex name="End" station="" documentname="Line" id="{chain[-1][1]}"/>'.encode(),
                          b'<vertex name="End" station="" documentname="Line" id="2"/>')
    elif change == 'new_shunting':
        xml = xml.replace(shunt['name'].encode(), b'Unknown shunt')
    else:
        wrapper = f'<path name="{shunt["name"]}" documentname="Line" id="{shunt["start_id"]}">'.encode()
        description = 'Stored overlap' if change == 'matching_description' else ''
        xml = xml.replace(wrapper, wrapper[:-1] + f' description="{description}">'.encode())
    with pytest.raises(ValueError, match=match):
        plan_trafit_import(xml, docs['Line'], catalog, 'Line')
