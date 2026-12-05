"""Stock OTInspector Copy and Move for ordered OTEdgeModel speed rows.

Semantics are based on the original document traversal and OTEdgeModel
0x4ba9a4/0x4bab3c. Archive values are kept in their stored orientations.
"""

from dataclasses import dataclass

from . import catalogs, course_factories, route_factory, writer
from .edge_operations import integer, require
from .graph_references import incoming_counts
from .station_operations import _snapshot


@dataclass
class SpeedTable:
    keys: list[str]
    dictionary: writer.GenericArchivedObject
    slots: dict[str, int]

    def ordered_rows(self):
        return [self.dictionary.contents[self.slots[key]].value for key in self.keys]


def _speed_table(edge):
    version = edge.clazz.version
    require(version in (0, 1, 2, 3), 'Unsupported original Edge version')
    group_count = {0: 17, 1: 18, 2: 19, 3: 21}[version]
    route_factory.layout(edge, 'OTEdgeModel', version, route_factory.EDGE[:group_count], graphic=True)
    keys, table = (edge.contents[i].value for i in (15, 16))
    ordered = [] if keys is None else [catalogs.text(item) for item in catalogs.array(keys)]
    by_key = {} if table is None else course_factories.dictionary(table)
    require(len(set(ordered)) == len(ordered) and set(ordered) <= by_key.keys(),
            'Ordered speed rows have ambiguous or missing dictionary keys')
    for row in by_key.values():
        catalogs.shape(row, 'OTSpeed', 0, ['@', 'i', 'i', 'i'])
        catalogs.text(row.contents[0].value)
        for slot in (1, 2, 3):
            integer(row.contents[slot].value)
    return SpeedTable(ordered, table, {key: 2 * idx + 2 for idx, key in enumerate(by_key)})


def _selected_edges(root, selected_edge_ids):
    _, graphics = route_factory.document(root)
    if selected_edge_ids is None:
        return {ident: item for ident, item in graphics.items() if writer.kind(item) == 'OTEdgeModel'}
    require(bool(selected_edge_ids) and len(set(selected_edge_ids)) == len(selected_edge_ids),
            'Use one or more distinct Edge IDs')
    ids = set(selected_edge_ids)
    require(all(ident in graphics and writer.kind(graphics[ident]) == 'OTEdgeModel' for ident in ids),
            'A selected ID does not identify an original Edge in this worksheet')
    # The original Document iterates graphicArray, independent of the order in
    # which the Edge views were selected.
    return {ident: item for ident, item in graphics.items() if ident in ids}


def _describe(table, counts):
    return [{'index': index, 'dictionary_key': key,
             'stored_train_type': catalogs.text(row.contents[0].value),
             'speed12_kmh': row.contents[1].value, 'speed21_kmh': row.contents[2].value,
             'reserved': row.contents[3].value, 'incoming_references': counts[id(row)]}
            for index, (key, row) in enumerate(zip(table.keys, table.ordered_rows(), strict=True))]


def inspect(root, selected_edge_ids):
    tables = {ident: _speed_table(edge) for ident, edge in _selected_edges(root, selected_edge_ids).items()}
    counts = incoming_counts(root)
    return [{'edge_id': ident, 'table_reference_count': counts[id(table.dictionary)],
             'rows': _describe(table, counts)} for ident, table in tables.items()]


def _update(table, operation, source_index, destination_index, allowed):
    rows = table.ordered_rows()
    if operation == 'copy':
        source, destination = rows[source_index], rows[destination_index]
        speeds = (source.contents[1].value, source.contents[2].value)
        for slot, speed in zip((1, 2), speeds, strict=True):
            if destination.contents[slot].value != speed:
                destination.contents[slot].value = speed
                allowed.add((id(destination), slot, 0))
        return
    require(writer.kind(table.dictionary) == 'NSMutableDictionary',
            'Original Move requires a mutable speed dictionary')
    rows.insert(destination_index, rows.pop(source_index))
    for key, row in zip(table.keys, rows, strict=True):
        slot = table.slots[key]
        cell = table.dictionary.contents[slot]
        if cell.value is not row:
            cell.value = row
            allowed.add((id(table.dictionary), slot, 0))


def edit(blob, version, root, selected_edge_ids, operation, source_index, destination_index):
    require(operation in ('copy', 'move'), 'Unsupported speed-row operation')
    require(min(integer(source_index), integer(destination_index)) >= 0,
            'Nonnegative original row indices required')
    tables = {ident: _speed_table(edge) for ident, edge in _selected_edges(root, selected_edge_ids).items()}
    counts = incoming_counts(root)
    before = _snapshot(root)
    before_rows = {ident: _describe(table, counts) for ident, table in tables.items()}
    allowed = set()
    skipped = []
    for ident, table in tables.items():
        if max(source_index, destination_index) >= len(table.keys):
            skipped.append(ident)
        else:
            _update(table, operation, source_index, destination_index, allowed)
    after = _snapshot(root)
    require(after.keys() == before.keys() and all(after[key] == before[key] for key in before.keys() - allowed),
            'Speed-row operation changed an unrelated archive field')
    after_counts = incoming_counts(root)
    after_rows = {ident: _describe(table, after_counts) for ident, table in tables.items()}
    changed = [ident for ident in tables if before_rows[ident] != after_rows[ident]]
    report = {
        'operation': operation,
        'source_index': source_index,
        'destination_index': destination_index,
        'selected_edge_ids': list(tables),
        'skipped_short_table_edge_ids': skipped,
        'changed_edges': [{'edge_id': ident, 'before': before_rows[ident], 'after': after_rows[ident]}
                          for ident in changed],
        'shared_objects_mutated': sum(counts[ident] > 1 for ident in {key[0] for key in allowed}),
        'native_edge_traversal_order': 'graphicArray',
        'whole_graph_expected_fields_only': True,
    }
    if before == after:
        return blob, report
    output = writer.dump_verified(root, version)
    reloaded, _ = writer.load_next_compatible(output)
    require(writer.fingerprint(reloaded) == writer.fingerprint(root), 'Speed-row archive readback differs')
    return output, report
