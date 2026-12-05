
"""Original Calculate Kilometre Points over a reviewed worksheet selection."""

from . import writer
from .multi_document.core import need
from .saved_geometry import UNSET_KILOMETRE, _locality
from .saved_kilometration_lengths import _endpoint_mark
from .worksheet_finder_tools import edge_conflict
from .zero_generation.topology import flt


def _marks(project, edge):
    return [_endpoint_mark(project, edge.contents[slot].value) for slot in (7, 8)]


def _edge_diagnostics(project, document, edges):
    matched = {}
    for edge_id, edge in edges.items():
        a, b = _marks(project, edge)
        if a['kilometres'] is not None and b['kilometres'] is not None:
            conflict = edge_conflict(project.byid, document, edge)
            if conflict['discrepancy_m']:
                matched[edge_id] = conflict
    return matched


def _paired_localities(project, end_keys):
    pairs = {tuple(sorted((key, project.related(key)))) for key in end_keys}
    pairs.update(tuple(sorted((key, project.actual_related(key)))) for key in end_keys)
    conflicts = []
    for pair in sorted(pairs):
        a, b = [_locality(project.model(key)) for key in pair]
        if a is not None and b is not None and a != b:
            conflicts.append({'ends': list(pair), 'localities_km': [a, b]})
    return conflicts


def _fill_edge(project, edge_id, edge, marks, provenance):
    known_side = 0 if marks[0]['kilometres'] is not None else 1
    start, target = marks[known_side], marks[1 - known_side]
    if target['kilometres'] is not None:
        return None, 'both_endpoints_have_kilometration'
    # Native floatLength_m returns binary32 from the signed archived metres,
    # then calculateKilometrePoints does the division/addition before the
    # binary32 setLocality: call. End1→End2 adds and End2→End1 subtracts.
    length = float(flt(edge.contents[9].values[1], 'Physical Edge length'))
    distance_km = length / 1000.0
    proposed = flt(start['kilometres'] + (distance_km if known_side == 0 else -distance_km),
                   'Calculated kilometre point')
    if float(proposed) == UNSET_KILOMETRE:
        return None, 'calculated_native_unset_sentinel'
    key = target['end']
    end = project.model(key)
    need(_locality(end) is None, 'A propagation candidate would replace an existing locality')
    source = start['kilometre_source']
    origin = provenance.get(source, source)
    end.contents[14].value = proposed
    provenance[key] = origin
    return {
        'document': key[0], 'end_id': key[1], 'before_km': None, 'after_km': float(proposed),
        'edge_id': edge_id, 'source_end': source, 'source_km': start['kilometres'], 'initial_anchor_end': origin,
    }, 'filled_physical_end'


def propagate_selected_kilometration(project, document, selection):
    edges, ignored = {}, []
    end_keys = set()
    for graphic_id in selection:
        model = project.model((document, graphic_id))
        kind = writer.kind(model)
        if kind == 'OTEdgeModel':
            edges[graphic_id] = model
            end_keys.update(project.key(model.contents[slot].value) for slot in (7, 8))
        else:
            ignored.append({'graphic_id': graphic_id, 'class': kind})
            if kind in ('OTEndModel', 'OTConnModel'):
                end_keys.add((document, graphic_id))

    before_edges = _edge_diagnostics(project, document, edges)
    before_pairs = _paired_localities(project, end_keys)
    remaining = list(edges)
    changes, visited, provenance = [], [], {}
    sweep = 0
    if len(remaining) > 1:
        while remaining:
            deferred = []
            for edge_id in reversed(remaining):
                edge = edges[edge_id]
                marks = _marks(project, edge)
                if all(mark['kilometres'] is None for mark in marks):
                    deferred.append(edge_id)
                    continue
                change, status = _fill_edge(project, edge_id, edge, marks, provenance)
                visited.append({'edge_id': edge_id, 'sweep': sweep + 1, 'status': status})
                if change is not None:
                    changes.append(change)
            if len(deferred) == len(remaining):
                break
            sweep += 1
            remaining = list(reversed(deferred))

    affected = {document} if changes else set()
    report = {
        'selected_graphic_ids': selection, 'selected_edge_ids': list(edges), 'ignored_graphics': ignored,
        'processed_edges': visited, 'unprocessed_edge_ids': remaining, 'sweeps_with_progress': sweep,
        'unprocessed_reason': ('fewer_than_two_selected_edges' if len(edges) < 2 else
                               'no_reachable_valid_anchor' if remaining else None),
        'changes': changes, 'unchanged_selection': not changes,
        'edge_conflicts_before': list(before_edges.values()),
        'edge_conflicts_after': list(_edge_diagnostics(project, document, edges).values()),
        'paired_locality_discrepancies_before': before_pairs,
        'paired_locality_discrepancies_after': _paired_localities(project, end_keys),
    }
    return affected, report


def verify_selected_kilometration(project, document, report, source_fingerprint):
    original_fields = []
    for change in report['changes']:
        value = project.model((document, change['end_id'])).contents[14]
        need(change['document'] == document and value.value == change['after_km'],
             'Calculated native locality differs after archive readback')
        original_fields.append((value, value.value))
    try:
        for field, _ in original_fields:
            field.value = flt(UNSET_KILOMETRE, 'Native unset locality')
        need(writer.fingerprint(project.roots[document]) == source_fingerprint,
             'A saved field outside planned native locality changes differs on readback')
    finally:
        for field, revised in original_fields:
            field.value = revised
    report['nonselected_graph_verified'] = True

