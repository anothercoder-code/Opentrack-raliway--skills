"""Verify native Treno and trafIT worksheet comparisons across archiver round trips."""

from pathlib import Path

import pytest

from opentrack_ai import runtime_treno_cross_documents
from opentrack_ai.current_archive import path_functions, route_factory, writer
from opentrack_ai.current_archive.finite_itinerary_workflow import create_finite_itinerary
from opentrack_ai.current_archive.multi_document import generate, operations
from opentrack_ai.current_archive.project_workflow.relocation import relocate_destination_catalog
from opentrack_ai.current_archive.tools import sha
from opentrack_ai.current_archive.trafit_network_import import _strip_reviewed_path_additions
from opentrack_ai.current_archive.treno_network_import_preflight import plan_single_worksheet_import, verify_import_pair
from opentrack_ai.current_archive.zero_generation import native_signal_routes as native
from opentrack_ai.errors import APIError
from opentrack_ai.runtime_treno_cross_documents import (
    PreflightNativeTrenoCrossDocumentImport, TrenoCrossDocumentReadback, VerifyNativeTrenoCrossDocumentImport,
)
from opentrack_ai.runtime_treno_network_tools import (
    _itinerary_conflict_binding, _treno_course_references, _verify_treno_conflict_receipt,
)

from test_itinerary_lifecycle import course_archive
from test_itinerary_native_edit import fixture as line_fixture, schematic_document


@pytest.mark.parametrize('change', ['archiver_only', 'edge_length', 'edge_reference'])
def test_native_imports_accept_archiver_sharing_and_reject_graph_changes(change):
    template, _ = schematic_document(generate.spec(), [])
    source, version = writer.load_next_compatible(template)
    candidate, _ = writer.load_next_compatible(template)
    source_edge, candidate_edge = [
        next(model for model in route_factory.document(root)[0] if writer.kind(model) == 'OTEdgeModel')
        for root in (source, candidate)
    ]
    source_edge.contents[12].value = native.string('')
    source_edge.contents[19].value = native.string('')
    candidate_edge.contents[12].value = candidate_edge.contents[19].value = native.string('')
    if change == 'edge_length':
        candidate_edge.contents[9].values[1] += 1
    elif change == 'edge_reference':
        candidate_edge.contents[7].value = candidate_edge.contents[8].value
    assert writer.fingerprint(source.contents[2].value) != writer.fingerprint(candidate.contents[2].value)
    source_bytes, candidate_bytes = [writer.dump_verified(root, version) for root in (source, candidate)]
    catalog = writer.dump_verified(generate.wrapped('OTDestInfoList', []))
    plan = {'itineraries': [], 'paths': []}
    pair = plan, source_bytes, catalog, candidate_bytes, catalog, 'D:/Source/Line.opentrack', 'D:/Candidate/Line.opentrack'

    if change == 'archiver_only':
        assert verify_import_pair(*pair)['cold_readback_verified']
        assert _strip_reviewed_path_additions(plan, source_bytes, candidate_bytes) == candidate_bytes
    else:
        with pytest.raises(ValueError, match='changed the saved graphic array'):
            verify_import_pair(*pair)
        with pytest.raises(ValueError, match='An original graphic'):
            _strip_reviewed_path_additions(plan, source_bytes, candidate_bytes)


@pytest.mark.parametrize(('policy', 'winner', 'previous_ordinals'), [
    ('keep', 'first', [1, 1]), ('replace', 'last', [1, 3]), ('replace_all', 'last', [1, 3]),
])
def test_treno_duplicate_new_itineraries_verify_native_winner(policy, winner, previous_ordinals):
    source_path = 'D:/Source/Line.opentrack'
    candidate_path = 'D:/Candidate/Line.opentrack'
    documents, catalog, _, choices = line_fixture(source_path)
    source = documents['Line']
    first, last = choices[0], choices[2]

    def row(name, description, choice):
        return (f'<itinerary name="{name}" description="{description}">\n'
                f'<path name="{choice["name"]}" documentname="Line" id="{choice["start_id"]}"/>\n'
                '</itinerary>\n')

    xml = ('<treno><itineraries>' + row('New', 'first', first) + row('Other', '', first)
           + row('New', 'middle', first) + row('New', 'last', last) + '</itineraries></treno>').encode('ascii')
    with pytest.raises(ValueError, match='conflicts with an input or existing archive name'):
        plan_single_worksheet_import(xml, source, catalog, 'Line')
    for substituted in (xml.replace(b'name="New"', b'name="Service"'),
                        xml.replace(b'name="New"', b'name="new"', 1)):
        with pytest.raises(ValueError, match='conflicts with an input or existing archive name'):
            plan_single_worksheet_import(substituted, source, catalog, 'Line', itinerary_conflict_policy=policy)
    bad_path = xml.replace(b'name="Through"', b'name="Missing"')
    with pytest.raises(ValueError, match='must resolve uniquely'):
        plan_single_worksheet_import(bad_path, source, catalog, 'Line', itinerary_conflict_policy=policy)

    plan = plan_single_worksheet_import(xml, source, catalog, 'Line', itinerary_conflict_policy=policy)
    assert plan['itinerary_input_count'] == 4 and plan['itinerary_count'] == plan['itinerary_addition_count'] == 2
    assert [row['previous_ordinal'] for row in plan['itinerary_conflicts']] == previous_ordinals
    assert [row['incoming_ordinal'] for row in plan['itinerary_conflicts']] == [3, 4]
    assert _itinerary_conflict_binding(plan) == {'itinerary_conflicts': {'policy': policy, 'names': ['New', 'New']}}
    expected_order = ['New', 'Other'] if policy == 'keep' else ['Other', 'New']
    assert [row['name'] for row in plan['itineraries']] == expected_order
    assert {row['name']: row['description'] for row in plan['itineraries']} == {'New': winner, 'Other': ''}

    def candidate(description, choice, order=expected_order):
        docs = documents
        index, _ = relocate_destination_catalog(catalog, source='D:/Source', target='D:/Candidate',
                                                documents=('Line.opentrack',))
        candidates = {'New': (description, choice), 'Other': ('', first)}
        for name in order:
            text, reference = candidates[name]
            output, _ = create_finite_itinerary(
                docs, index, document_paths={'Line': candidate_path},
                expected_hashes={'Line': sha(docs['Line']), '$dest_catalog': sha(index)},
                complete_document_set=True, name=name, paths=[reference], description=text,
            )
            docs, index = output['documents'], output['catalog']
        return docs['Line'], index

    verified = verify_import_pair(plan, source, catalog, *candidate(winner, first if winner == 'first' else last),
                                  source_path, candidate_path)
    assert verified['imported_itineraries'] == expected_order
    with pytest.raises(ValueError, match='Imported Itinerary .* differs'):
        verify_import_pair(plan, source, catalog, *candidate('middle', first), source_path, candidate_path)
    with pytest.raises(ValueError, match='Saved worksheet Itinerary order differs'):
        verify_import_pair(plan, source, catalog, *candidate(winner, first if winner == 'first' else last,
                                                            reversed(expected_order)), source_path, candidate_path)

    receipt = {'original_import_called': True, 'source_xml_sha256': sha(xml), 'itinerary_conflict_policy': policy,
               'itinerary_input_count': 4, 'itinerary_write_count': 2,
               'itinerary_conflict_names': ['New', 'New'], 'native_conflict_prompt_count': 1 if policy == 'replace_all' else 2,
               'itinerary_count': 2, 'itinerary_addition_count': 2, 'itinerary_replaced_count': 0 if policy == 'keep' else 2,
               'itinerary_kept_conflict_count': 2 if policy == 'keep' else 0,
               'existing_itinerary_conflict_count': 0, 'path_references': 4}
    _verify_treno_conflict_receipt(plan, receipt, sha(xml))
    with pytest.raises(APIError) as error:
        _verify_treno_conflict_receipt(plan, {**receipt, 'itinerary_conflict_names': ['New']}, sha(xml))
    assert error.value.code == 'TRENO_NETWORK_NATIVE_CONFLICT_CHANGED'


@pytest.mark.parametrize('policy', ['keep', 'replace', 'replace_all'])
def test_treno_existing_local_conflict_and_new_duplicate(policy):
    source_path = 'D:/Source/Line.opentrack'
    candidate_path = 'D:/Candidate/Line.opentrack'
    docs, source_index, _, choices = line_fixture(source_path)
    seed = docs['Line']

    def add(worksheet, index, path, name, description, references):
        result, _ = create_finite_itinerary(
            {'Line': worksheet}, index, document_paths={'Line': path},
            expected_hashes={'Line': sha(worksheet), '$dest_catalog': sha(index)},
            complete_document_set=True, name=name, paths=references, description=description,
        )
        return result['documents']['Line'], result['catalog']

    source, source_index = add(seed, source_index, source_path, 'Unrelated', '', choices[:1])
    target_index, _ = relocate_destination_catalog(source_index, source='D:/Source', target='D:/Candidate',
                                                   documents=['Line.opentrack'])

    def entry(name, description, paths):
        refs = ''.join(f'<path name="{path["name"]}" documentname="Line" id="{path["start_id"]}"/>\n'
                       for path in paths)
        return f'<itinerary name="{name}" description="{description}">\n{refs}</itinerary>\n'

    def xml(*entries):
        return ('<treno><itineraries>' + ''.join(entries) + '</itineraries></treno>').encode('ascii')

    original = entry('Service', 'first conflict', choices[2:])
    duplicate = entry('Service', 'latest', choices[:2])
    addition = entry('New service', 'new', choices[:1])
    options = {'worksheet_path': source_path, 'itinerary_conflict_policy': policy}
    if policy == 'keep':
        reuse = {'worksheet_path': source_path, 'reuse_existing': True}
        existing = entry('Unrelated', '', choices[:1])
        retained = plan_single_worksheet_import(xml(existing, addition), source, source_index, 'Line', **reuse)
        assert retained['retained_identical_itineraries'] == ['Unrelated']
        assert [row['name'] for row in retained['itineraries']] == ['New service']
        assert len(retained['reviewed_itineraries']) == 2
        with pytest.raises(ValueError, match='different ordered Path'):
            plan_single_worksheet_import(xml(entry('Unrelated', '', choices[:2])), source, source_index, 'Line', **reuse)
        with pytest.raises(ValueError, match='repeats in the Treno bundle'):
            plan_single_worksheet_import(xml(existing, existing), source, source_index, 'Line', **reuse)
    with pytest.raises(ValueError, match='unbound DestInfo worksheet owner'):
        plan_single_worksheet_import(xml(original), source, target_index, 'Line', **options)
    with pytest.raises(ValueError, match='without an exact local binding'):
        plan_single_worksheet_import(xml(original), seed, writer.dump_verified(generate.wrapped('OTDestInfoList', [])),
                                     'Line', **options)

    plan = plan_single_worksheet_import(xml(original, addition, duplicate), source, source_index, 'Line', **options)
    assert plan['itinerary_input_count'] == 3 and plan['itinerary_count'] == plan['itinerary_addition_count'] == 1
    assert plan['itinerary_write_count'] == (1 if policy == 'keep' else 2)
    assert plan['existing_itinerary_conflict_count'] == (2 if policy == 'keep' else 1)
    assert [row['previous_ordinal'] for row in plan['itinerary_conflicts']] == [0, 0 if policy == 'keep' else 1]
    assert _itinerary_conflict_binding(plan) == {'itinerary_conflicts': {'policy': policy, 'names': ['Service', 'Service']}}
    planned_xml = xml(original, addition, duplicate)
    receipt = {'original_import_called': True, 'source_xml_sha256': sha(planned_xml),
               'itinerary_conflict_policy': policy, 'itinerary_conflict_names': ['Service', 'Service'],
               'native_conflict_prompt_count': 1 if policy == 'replace_all' else 2,
               'itinerary_input_count': 3, 'itinerary_count': 1, 'itinerary_addition_count': 1,
               'itinerary_write_count': 1 if policy == 'keep' else 2,
               'itinerary_replaced_count': 0 if policy == 'keep' else 2,
               'itinerary_kept_conflict_count': 2 if policy == 'keep' else 0,
               'existing_itinerary_conflict_count': 2 if policy == 'keep' else 1,
               'native_course_memberships_unchanged': True, 'path_references': 4}
    _verify_treno_conflict_receipt(plan, receipt, sha(planned_xml))
    with pytest.raises(APIError) as error:
        _verify_treno_conflict_receipt(plan, {**receipt, 'native_course_memberships_unchanged': False}, sha(planned_xml))
    assert error.value.code == 'TRENO_NETWORK_NATIVE_CONFLICT_CHANGED'
    courses = course_archive(C01=['Service'], C02=['Unrelated'])
    assert _treno_course_references(plan, courses) == {'Service': ['C01']}
    if policy == 'keep':
        assert not plan['replaced_existing_itineraries']
        retained = plan_single_worksheet_import(xml(original), source, source_index, 'Line', **options)
        assert retained['itinerary_count'] == 0
        assert verify_import_pair(retained, source, source_index, source, target_index,
                                  source_path, candidate_path)['rebound_existing_dest_rows'] == ['Service', 'Unrelated']
        with pytest.raises(ValueError, match='Existing local index row'):
            verify_import_pair(retained, source, source_index, source, source_index, source_path, candidate_path)
        candidate, index = add(source, target_index, candidate_path, 'New service', 'new', choices[:1])
    else:
        assert plan['replaced_existing_itineraries'] == ['Service']
        assert plan['existing_itineraries_with_operation_changes'] == []
        assert _treno_course_references(plan, course_archive(C02=['Unrelated'])) == {'Service': []}
        changed = plan_single_worksheet_import(xml(original), source, source_index, 'Line', **options)
        assert changed['existing_itineraries_with_operation_changes'] == ['Service']
        document, version = writer.load_next_compatible(source)
        local = document.contents[5].value.contents[0].value
        writer.set_elements(local, [item for item in writer.elements(local)
                                    if path_functions.info(item)['name'] != 'Service'])
        dest, stream = writer.load_next_compatible(target_index)
        bank = dest.contents[0].value
        writer.set_elements(bank, [item for item in writer.elements(bank) if writer.string(item.contents[1].value) != 'Service'])
        candidate, index = add(writer.dump_verified(document, version), writer.dump_verified(dest, stream),
                               candidate_path, 'New service', 'new', choices[:1])
        candidate, index = add(candidate, index, candidate_path, 'Service', 'latest', choices[:2])
    verified = verify_import_pair(plan, source, source_index, candidate, index, source_path, candidate_path,
                                  replaced_itineraries=plan['replaced_existing_itineraries'])
    expected = ['New service'] if policy == 'keep' else ['New service', 'Service']
    assert verified['imported_itineraries'] == expected


@pytest.mark.parametrize('policy', ['keep', 'replace', 'replace_all'])
def test_treno_existing_cross_worksheet_conflict_preserves_owner_and_bank(tmp_path, monkeypatch, policy):
    project_dir = tmp_path / 'OTProjects'
    source, target = project_dir / 'Source', project_dir / 'Candidate'
    source.mkdir(parents=True)
    target.mkdir()
    # Keep authored archive paths independent of the test runner's Unicode Temp directory.
    stock_project = runtime_treno_cross_documents._project

    def relative_test_project(worksheets, catalog, **options):
        return stock_project([(Path(path.parent.name) / path.name, content) for path, content in worksheets],
                             catalog, **options)

    monkeypatch.setattr(runtime_treno_cross_documents, '_project', relative_test_project)
    names = {document: f'{source.name}/{document}.opentrack' for document in ('A', 'B')}
    layout = generate.spec()
    layout['vertices'].append(generate.vertex('terminal', 430))
    layout['edges'].append({**layout['edges'][0], 'key': 'outbound', 'from': ['right', 1], 'to': ['terminal', 0]})
    docs, catalog, _ = generate.make_pair({
        'A': schematic_document(generate.spec(), [('left', 0), ('left', 1)])[0],
        'B': schematic_document(layout, [('right', 0), ('right', 1), ('terminal', 0)])[0],
    }, names)
    east, version = writer.load_next_compatible(docs['B'])
    _, models = route_factory.document(east)
    begin, end = models[4], models[8]
    route = generate.route('Outbound', 0, 4, [begin, end], -1)
    writer.set_elements(begin.contents[15].value.contents[0].value, [route])
    begin.contents[19].value = 0
    docs['B'] = writer.dump_verified(east, version)

    def dependencies(documents, index, directory):
        return {'document_paths': {key: f'{directory.name}/{key}.opentrack' for key in documents},
                'expected_hashes': {**{key: sha(blob) for key, blob in documents.items()}, '$dest_catalog': sha(index)},
                'complete_document_set': True}

    docs, added = operations.create_path(docs, catalog, name='Outward', routes=[{
        'document': 'B', 'name': 'Outbound', 'start_id': 4, 'array_id': 0,
    }], **dependencies(docs, catalog, source))
    choices = [{'document': 'A', 'name': 'P:A-B', 'start_id': 0, 'array_id': 1}, added['created']]
    witness, _ = create_finite_itinerary(docs, catalog, **dependencies(docs, catalog, source),
                                         name='Witness', paths=choices[:1])
    docs, catalog = witness['documents'], witness['catalog']

    def store(directory, filename, content):
        path = directory / filename
        path.write_bytes(content)
        return {'path': path.relative_to(tmp_path).as_posix(), 'sha256': sha(content)}

    xml = b'''<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE treno SYSTEM "treno.dtd">
<treno>
<itineraries>
<itinerary name="I:A-B" description="Extend east">
<path name="P:A-B" documentname="A" id="0"/>
<path name="Outward" documentname="B" id="4"/>
</itinerary>
</itineraries>
</treno>
'''
    bound = {'xml': store(source, 'treno.xml', xml), 'worksheet': store(source, 'A.opentrack', docs['A']),
             'companion_worksheets': [store(source, 'B.opentrack', docs['B'])],
             'dest_catalog': store(source, 'bank.dest', catalog)}
    review = TrenoCrossDocumentReadback(tmp_path)
    if policy == 'keep':
        original_occurrence = b'<path name="Outward" documentname="B" id="4"/>\n'
        retained = xml.replace(original_occurrence, b'')
        retained = retained.replace(b'</itineraries>', b'<itinerary name="B new">\n' + original_occurrence +
                                    b'</itinerary>\n</itineraries>')
        project = relative_test_project([(source / f'{key}.opentrack', value) for key, value in docs.items()], catalog)
        reuse = {'allow_multiple_owners': True, 'reuse_existing': True}
        plan = runtime_treno_cross_documents._plan(retained, project, ['A', 'B'], **reuse)
        assert plan['retained_identical_itineraries'] == ['I:A-B']
        assert plan['itinerary_owner_indices'] == [0, 1]
        assert plan['itinerary_additions_by_document'] == [0, 1] and plan['worksheet_write_documents'] == ['B']
        with pytest.raises(ValueError, match='different ordered Path'):
            runtime_treno_cross_documents._plan(xml, project, ['A', 'B'], **reuse)
    with pytest.raises(APIError, match='already exists in the bound set'):
        review.preflight(PreflightNativeTrenoCrossDocumentImport(**bound))
    other_owner = xml.replace(b'name="I:A-B"', b'name="I:B-A"')
    with pytest.raises(APIError, match='must keep its original owner worksheet'):
        review.preflight(PreflightNativeTrenoCrossDocumentImport(
            **{**bound, 'xml': store(source, 'cross-owner.xml', other_owner)}, itinerary_conflict_policy=policy,
        ))
    added_xml = xml.replace(b'name="I:A-B"', b'name="New"')
    assert review.preflight(PreflightNativeTrenoCrossDocumentImport(
        **{**bound, 'xml': store(source, 'add.xml', added_xml)},
    ))['itinerary_count'] == 1

    args = PreflightNativeTrenoCrossDocumentImport(**bound, itinerary_conflict_policy=policy)
    plan = review.preflight(args)
    assert plan['expected_path_spans'] == [[1, 4, 1], [1, 8, 1]] and plan['cross_document_handoffs'] == 1
    assert plan['itinerary_count'] == plan['itinerary_addition_count'] == 0
    assert plan['itinerary_write_count'] == int(policy != 'keep')
    assert _itinerary_conflict_binding(plan) == {'itinerary_conflicts': {'policy': policy, 'names': ['I:A-B']}}
    index, _ = relocate_destination_catalog(catalog, source=source.name, target=target.name,
                                            documents=['A.opentrack', 'B.opentrack'])
    west = docs['A']
    if policy != 'keep':
        root, version = writer.load_next_compatible(west)
        definitions = root.contents[5].value.contents[0].value
        writer.set_elements(definitions, [row for row in writer.elements(definitions)
                                         if path_functions.info(row)['name'] != 'I:A-B'])
        dest, stream = writer.load_next_compatible(index)
        rows = dest.contents[0].value
        writer.set_elements(rows, [row for row in writer.elements(rows) if writer.string(row.contents[1].value) != 'I:A-B'])
        staged = {**docs, 'A': writer.dump_verified(root, version)}
        index = writer.dump_verified(dest, stream)
        saved, _ = create_finite_itinerary(staged, index, **dependencies(staged, index, target),
                                           name='I:A-B', paths=choices, description='Extend east')
        west, index = saved['documents']['A'], saved['catalog']
    candidates = {'candidate_worksheet': store(target, 'A.opentrack', west),
                  'candidate_companion_worksheets': [store(target, 'B.opentrack', docs['B'])],
                  'candidate_dest_catalog': store(target, 'bank.dest', index)}
    verified = review.verify(VerifyNativeTrenoCrossDocumentImport(**bound, **candidates, itinerary_conflict_policy=policy))
    assert verified['candidate_dest_index_matches_complete_worksheet_set']
    assert verified['written_worksheet_documents'] == ([] if policy == 'keep' else ['A'])
    assert verified['unchanged_worksheet_documents'] == (['A', 'B'] if policy == 'keep' else ['B'])
    assert verified['replaced_existing_itineraries'] == ([] if policy == 'keep' else ['I:A-B'])
