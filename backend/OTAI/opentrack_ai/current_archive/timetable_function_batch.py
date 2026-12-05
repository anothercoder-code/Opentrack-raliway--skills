"""Apply the stock Timetable Function selection and interval rules to saved data."""

from collections import defaultdict
from math import isfinite

from . import catalogs as c, course_factories as cf, native_connections, writer
from .graph_references import incoming_counts
from .operating_plan_edit import UNBOUND, f32, need, row_key, text
from .zero_generation.native_signal_routes import obj, string


def _field_value(row, slot):
    return bool(row.contents[10].value & 1) if slot == 10 else text(row, slot)


def _set_field(row, slot, value):
    if slot == 10:
        flags = row.contents[10].value
        cf.put(row, 10, (flags | 1) if value else (flags & ~1))
    else:
        cf.settext(row, slot, str(value))


def _changes(source, operation, value):
    if operation == 'remove_stops':
        return [(10, False)] if _field_value(source, 10) else []
    if operation == 'set_distribution_name':
        return [(16, value)] if text(source, 16) != value else []
    slot = 8 if operation == 'add_stops' else 12
    raw = text(source, slot)
    saved = float(raw) if raw else 0
    need(isfinite(saved), f'Unsupported nonfinite seconds on {row_key(source)}')
    result = [] if f32(saved) == value else [(slot, value)]
    if operation == 'add_stops' and not _field_value(source, 10):
        result.append((10, True))
    return result


def _visible_stop_row(row):
    return row.contents[3].value in (0, row.contents[4].value) or _field_value(row, 10)


def _scoped_rows(plan, op):
    selected, seen = [], set()
    for ref in op['selection']:
        identity = ref['course_id'], ref['index']
        need(identity not in seen, 'Select each original timetable row once')
        seen.add(identity)
        row = plan.row(*identity)
        need(text(row, 5) == ref['station_sign'], 'The selected timetable Station differs from review')
        if op.get('show_stops_only') and op['view'] == 'all_courses':
            need(_visible_stop_row(row),
                 'On Show Stops Only, only a stop or a first/last row can be selected')
        selected.append(row)
    if op['view'] == 'all_courses':
        return selected, 'all_courses_selected_rows'

    owner = op['course_id']
    need(all(text(row, 1) == owner for row in selected), 'The one-Course view contains a different selected owner')
    rows = plan.course_rows(owner)
    need(rows, 'Selected Course has no current timetable rows')
    if op['function'] in ('insert_connection', 'turnround_to', 'turnround_from'):
        return selected, 'single_selected_row'
    if len(selected) < 2:
        return rows, 'all_rows_of_one_course'
    return sorted(selected, key=lambda row: row.contents[3].value), 'selected_rows_of_one_course'


def _stock_peer(row, course_id, reference):
    owner, family = text(row, 1), text(row, 2)
    if owner == course_id:
        return False
    if family == course_id:
        return True
    if reference in UNBOUND:
        return False
    # Stock hasIntervalReference compares with three strings, and nil matches none.
    return family == reference or (owner == reference and family is not None and family in UNBOUND)


def _apply_connection(plan, op, row):
    action = 'insert' if op['function'] == 'insert_connection' else op['function']
    command = native_connections.Command(action=action, course_id=text(row, 1),
                                         index=row.contents[3].value, target_course_id=op['target_course_id'])
    members = {role: plan.roots[plan.roles[role]] for role in ('timetable', 'courses', 'trains', 'stations')}
    # Exact current Connection6 shell. The reviewed connection operation sets the
    # native owner, target, station, Category wait and all flags in the clone.
    initial = [[string('0')], [None], [None], [None], [0], [None], [None], [0], [0.0]]
    template = obj([('OTConnection', 6), ('NSObject', 0)], list(zip(native_connections.LAYOUT, initial)))
    blobs = {role: writer.dump(root, root._archive_header[0]) for role, root in members.items()}
    blobs['connection_template'] = writer.dump(template)
    output, receipt = native_connections.apply(blobs, [command])
    reread = cf.timetable(writer.load_next_compatible(output)[0])
    table = plan.rows()
    for key in receipt['rows']:
        old, revised = table[key].contents[9].value, reread[key].contents[9].value
        if writer.fingerprint(old) != writer.fingerprint(revised):
            cf.put(table[key], 9, revised)
    return {'connections': receipt['commands'], 'connections_created': receipt['created'],
            'connection_rows': receipt['rows']}


def _ordered_stop_view(plan, selection, view_order):
    if view_order is None:
        yield from selection
        return
    rows = plan.rows()
    keys = [f'{ref["course_id"]}#{ref["index"]}' for ref in view_order]
    need(len(keys) == len(set(keys)) and set(keys) == rows.keys(),
         'Stops-only reindexing needs every original row once in the unfiltered original table order')
    order = [rows[key] for key in keys]
    need(all(text(row, 5) == ref['station_sign'] for row, ref in zip(order, view_order, strict=True)),
         'The unfiltered order contains a different Station than reviewed')
    initial = [row for row in order if _visible_stop_row(row)]
    positions = {id(row): index for index, row in enumerate(initial)}
    requested = sorted(positions[id(row)] for row in selection)
    for position in requested:
        # Stock uses the same selected display row number in the now-filtered table.
        visible = [row for row in order if _visible_stop_row(row)]
        yield visible[position] if position < len(visible) else None


def apply_timetable_function(plan, op):
    """Apply one complete Function choice using the supplied view and selected row identities."""
    selected, scope = _scoped_rows(plan, op)
    function = op['function']
    report = {'function': function, 'view': op['view'], 'scope': scope,
              'effective_rows': [row_key(row) for row in selected],
              'interval_propagation_enabled': op.get('propagate_interval', False)}
    if function in ('insert_connection', 'turnround_to', 'turnround_from'):
        row, = selected
        return {**report, **_apply_connection(plan, op, row)}

    value = op.get('distribution_name')
    if function == 'set_distribution_name' and value:
        library = [text(c.shape(entry, 'OTDistribution', 1, ['@', 'i', '@']), 0)
                   for entry in c.array(plan.catalog.contents[3].value)]
        need(library.count(value) == 1, 'Select an exact unique Distribution in the bound CourseFile, or clear the name')
    if function in ('add_stops', 'set_mean_delay'):
        value = max(0, op['seconds'])

    counts = incoming_counts(plan.table)
    peers = defaultdict(list)
    if op.get('propagate_interval'):
        for row in plan.rows().values():
            peers[(text(row, 5), row.contents[3].value)].append(row)
    changed = {}
    fields = {8: 'dwell_s', 10: 'stop_at_station', 12: 'mean_delay_s', 16: 'distribution_name'}

    applied_rows = []
    for source in _ordered_stop_view(plan, selected, op.get('unfiltered_view_order')):
        applied_rows.append(None if source is None else row_key(source))
        if source is None:
            continue
        station, index = text(source, 5), source.contents[3].value
        course_id, reference = text(source, 1), text(source, 2)
        related = [row for row in peers[station, index] if _stock_peer(row, course_id, reference)]
        for slot, effective_value in _changes(source, function, value):
            for row in (source, *related):
                need(counts[id(row)] == 1, 'A selected or interval-related timetable row is shared')
                old = _field_value(row, slot)
                written = effective_value if slot == 10 else str(effective_value)
                if old == written:
                    continue
                key = row_key(row)
                row_delta = changed.setdefault(key, {'row': key, 'station_sign': station, 'fields': {}})
                entry = row_delta['fields'].setdefault(fields[slot], {'before': old})
                entry.update(after=written, set_from=row_key(source))
                _set_field(row, slot, effective_value)
    return {**report, 'effective_value': value, 'applied_rows_in_order': applied_rows,
            'changed_rows': list(changed.values())}
