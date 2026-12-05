from pathlib import Path
from types import SimpleNamespace

import pytest

from opentrack_ai.current_archive import writer
from opentrack_ai.current_archive.multi_document import generate
from opentrack_ai.current_archive.multistation_timetable.topology import generate_network_project
from opentrack_ai.current_archive.tools import sha
from opentrack_ai.current_archive.zero_generation import native_signal_routes as native
from opentrack_ai.runtime_transrapid_export_tools import _itinerary_profile

from test_itinerary_lifecycle import course_archive
from test_itinerary_native_edit import fixture, schematic_document
from test_saved_geometry import shapes_for


def test_original_single_worksheet_projection_still_expands_both_paths():
    docs, _, _, _ = fixture('Line.opentrack')
    request = SimpleNamespace(itinerary='Service', source_sha256=sha(docs['Line']))
    rows, paths, movement = _itinerary_profile(Path('Line.opentrack'), docs['Line'], request, {})
    assert [row['position_m'] for row in rows] == [0, 1000, 2000]
    assert [path['name'] for path in paths] == ['First', 'Last']
    assert [(entry[0], entry[2]) for entry in movement] == [(0, 0)] * 3
    assert movement[-1][4] == -1


def test_original_transrapid_projection_binds_crossing_halves_to_receiving_worksheets():
    header, _ = schematic_document(generate.spec(), [('left', 0)])
    train_list = native.obj([('OTTrainList', 3), ('OTMutableArray', 0), ('NSObject', 0)], [
        ('i', [17]), *[('@', [native.arr()]) for _ in range(3)],
    ])
    timetable = native.obj([('NSMutableDictionary', 0), ('NSDictionary', 0), ('NSObject', 0)], [('i', [0])])
    sources = {'header': header, 'shapes': shapes_for(header), 'depot': writer.dump_verified(native.arr()),
               'trains': writer.dump_verified(train_list), 'courses': course_archive(),
               'timetable': writer.dump_verified(timetable)}
    files, metadata = generate_network_project(
        sources, expected_hashes={key: sha(blob) for key, blob in sources.items()}, spec={
            'topology': 'chain', 'execution_root': 'D:/ot-transrapid-test', 'half_link_length_m': 500,
            'stations': [{'id': name, 'name': 'Station ' + name} for name in ('A', 'B', 'C')],
        },
    )
    source = Path(metadata['document_paths']['A'])
    blob = files['OTDocuments/A.opentrack']
    companions = [(Path(metadata['document_paths'][name]), files[f'OTDocuments/{name}.opentrack'])
                  for name in ('B', 'C')]
    banks = {family: (Path(f'chain.{family}'), files[f'OTData/chain.{family}'])
             for family in ('dest', 'stations')}
    request = SimpleNamespace(itinerary='I:chain:forward', source_sha256=sha(blob))
    rows, paths, movement = _itinerary_profile(source, blob, request, banks, companions)
    assert [row['position_m'] for row in rows] == list(range(0, 4500, 500))
    assert [(row[0], row[2], row[4]) for row in movement if row[0] != row[2]] == [(2, 0, 20), (0, 1, 20)]
    assert [row['station_name'] for row in rows if row['station_name']] == ['Station A', 'Station B', 'Station C']
    assert paths == [{'document': 'A', 'name': 'P:chain:forward', 'array_id': 2, 'start_id': 8}]
    with pytest.raises(ValueError, match='Missing connector document: C'):
        _itinerary_profile(source, blob, request, banks, companions[:1])
    with pytest.raises(ValueError, match='all six bound catalog copies'):
        _itinerary_profile(source, blob, request, {}, companions)
