"""Build in-use branches at a retained or replaced native worksheet crossing."""

from . import path_functions, writer
from .multi_document.core import need
from .saved_compound_junction_patch import LocalPatch, _edge_snapshots, _end_snapshots
from .saved_cross_document_reroute import _edge_key, _end_key, _walk_crossing
from .saved_crossing_dependencies import retain_crossing_exclusions
from .saved_geometry import _movement_manifest, model_id, position, project_from, replace_connectors, selected
from .saved_junction_reroute import reroute_junction_track_spans
from .saved_junction_station_boundary import RetainedStationBoundaries
from .saved_local_junction_reroute import _continuations
from .saved_mixed_junction_reroute import reroute_mixed_junction_track_spans
from .saved_track_replacement import _protection_manifest


def _replacement_edges(original, patches, refs):
    replacement = []
    used = set()
    for row in refs:
        document, value = row['document'], row['edge_id']
        edge_id = _resolve_patch_edge(original, patches, document, value)
        if isinstance(value, str):
            used.add((document, value))
        replacement.append({'document': document, 'edge_id': edge_id})
    added = {(document, name) for document, patch in patches.items() for name in patch.edges}
    need(used and used == added, 'Every staged branch Edge must participate in the selected replacement crossing')
    return replacement


def _route_anchors(original, patches, rows):
    result = []
    for row in rows:
        document = row['fragment_owner']['document']
        result.append({**row, 'anchors': [
            {'old_end_id': anchor['old_end_id'],
             'new_end_id': _resolve_patch_end(original, patches, document, anchor['new_end'])}
            for anchor in row['anchors']
        ]})
    return result


def _walk_with_reverse(project, start, edges, exclusions):
    arrivals, length, pair, forward = _walk_crossing(project, start, edges, exclusions)
    reversed_arrivals, reverse_length, reverse_pair, reverse = _walk_crossing(
        project, arrivals[-1], edges[::-1], exclusions,
    )
    need(reversed_arrivals[-1] == start and reverse_length == length and reverse_pair == pair[::-1],
         'Crossing must traverse the same retained reciprocal connector in reverse')
    return arrivals[-1], pair, {'length_m': length, 'forward': forward, 'reverse': reverse}


def _checked_patch_members(project, patches, replacement_connectors=()):
    return {
        document: {
            'edges': _edge_snapshots(project, document, [model_id(edge) for edge in patch.edges.values()]),
            'ends': _end_snapshots(project, document, sorted(
                (set(patch.ports) | {model_id(end) for pair in patch.vertices.values() for end in pair})
                - {end_id for sheet, end_id in replacement_connectors if sheet == document},
            )),
        }
        for document, patch in patches.items()
    }


def _resolve_patch_edge(original, patches, document, value):
    if isinstance(value, int):
        selected(original, document, value, 'OTEdgeModel')
        return value
    patch = patches.get(document)
    need(patch is not None and value in patch.edges, 'Select a declared Edge key in its own patched worksheet')
    return model_id(patch.edges[value])


def _resolve_patch_end(original, patches, document, value):
    if isinstance(value, int):
        return model_id(selected(original, document, value, 'OTEndModel'))
    patch = patches.get(document)
    need(patch is not None, 'Select a new direction on its own patched worksheet')
    return model_id(patch.end(value))


def _transfer_plan(original, patches, spec):
    def rebindings(row):
        document = row['document']
        return [
            {'old_edge_id': item['old_edge_id'], 'new_edge_ids': [
                _resolve_patch_edge(original, patches, document, edge) for edge in item['new_edge_ids']
            ]}
            for item in row['edge_rebindings']
        ]

    links = [
        {**row, **{key: _resolve_patch_edge(original, patches, row['document'], row[key])
                   for key in ('new_source_edge_id', 'new_target_edge_id')}}
        for row in spec.get('exclusion_link_rebindings', ())
    ]
    groups = [{**row, 'edge_rebindings': rebindings(row)} for row in spec.get('occupation_group_rebindings', ())]
    blocks = [{**row, 'edge_rebindings': rebindings(row)} for row in spec.get('track_incident_rebindings', ())]
    instruments = []
    for row in spec.get('instrument_edge_rebindings', ()):
        target = row.get('replacement_end')
        instruments.append({
            **row, 'edge_rebindings': rebindings(row),
            'replacement_end_id': None if target is None else _resolve_patch_end(original, patches, row['document'], target),
        })
    return {
        'exclusion_link_rebindings': links, 'occupation_group_rebindings': groups,
        'track_incident_rebindings': blocks, 'instrument_edge_rebindings': instruments,
    }


def _connector_inventory(project):
    inventory = {}
    for document in project.roots:
        for end in project.ends(document):
            if writer.kind(end) != 'OTConnModel':
                continue
            key = project.key(end)
            inventory[key] = (
                project.related(key), project.block_end(key), tuple(position(end)),
                model_id(end.contents[7].value),
                path_functions.string(end.contents[24].value), end.contents[27].value,
            )
    return inventory


def _former_connector_pair(original, request, crossing, retired):
    if request is None:
        return ()
    old = tuple(_end_key(request['old'][side]) for side in ('a', 'b'))
    start = _end_key(crossing['start_end'])
    remote = {row['document'] for row in crossing['old_edges']} - {start[0]}
    need(len(remote) == 1 and (old[0][0], old[1][0]) == (start[0], next(iter(remote))),
         'Specify the old and new connector pairs in the exact crossing direction')
    for near, far in zip(old, reversed(old), strict=True):
        selected(original, *near, 'OTConnModel')
        need(original.block_end(near) == far, 'Original connector IDs must be the exact reciprocal pair')
        approach = original.model(original.related(near))
        tracks = {(near[0], model_id(approach.contents[slot].value)) for slot in (9, 10)
                  if approach.contents[slot].value is not None}
        need(tracks and tracks <= retired,
             'Explicitly retire every old approach leg on both sides of the replaced connector pair')
    return old


def _replacement_connector(original, working, patches, old, review):
    if not old:
        return (), None, []
    pair = []
    for side, (expected_document, _) in zip(('a', 'b'), old, strict=True):
        item = review['replacement'][side]
        document, value = item['document'], item['end']
        need(document == expected_document, 'The replacement connector must match the reviewed document order')
        if isinstance(value, int):
            end = selected(original, document, value, 'OTEndModel', 'OTConnModel')
            end_id = model_id(end)
        else:
            end_id = _resolve_patch_end(original, patches, document, value)
        pair.append((document, end_id))
    need(set(pair).isdisjoint(old), 'Replacement must use two different native connector Ends')
    models = [working.model(key) for key in pair]
    kinds = [writer.kind(end) for end in models]
    need(all(end.contents[6].value is None and end.contents[13].value is None for end in models),
         'Replacement connector halves cannot carry attached labels or instruments')
    if kinds == ['OTEndModel', 'OTEndModel']:
        a, b = ({'document': document, 'end_id': end_id} for document, end_id in pair)
        replace_connectors(working, {'unlink': [], 'link': [{'a': a, 'b': b}]})
        mode = 'linked_staged_ordinary_ends'
    else:
        need(kinds == ['OTConnModel', 'OTConnModel'] and working.block_end(pair[0]) == pair[1]
             and working.block_end(pair[1]) == pair[0],
             'Use two unused ordinary halves or one existing exact reciprocal replacement pair')
        mode = 'reused_existing_pair'

    boundaries = []
    for row in review.get('release_boundary_rebindings', ()):
        new = row['new']
        document = new['document']
        boundaries.append({
            'old': row['old'],
            'new': {'document': document, 'end_id': _resolve_patch_end(original, patches, document, new['end'])},
        })
    return tuple(pair), mode, boundaries


def _contiguous_slice(chain, selection):
    return any(chain[index:index + len(selection)] == selection
               for index in range(len(chain) - len(selection) + 1))


def _edge_safety_id(project, key):
    edge = project.model(key)
    left, right = (edge.contents[slot].value.contents[7].value for slot in (7, 8))
    need(left is not None and left is right, 'Replacement Edge endpoints must share their exact native Safety Element')
    return model_id(left)


def _local_alignment(original, working, patches, row, former, replacement, retired):
    document = row['document']
    receiving = row.get('receiving_routes', ())
    need(document in patches and (row['routes'] or row['shuntings'] or receiving),
         'Select exact local Routes, receiving Routes or automatic Shuntings in a patched worksheet')
    old = row['old_edge_ids']
    new = [_resolve_patch_edge(original, patches, document, value) for value in row['replacement_edges']]
    old_side = [edge['edge_id'] for edge in former if edge['document'] == document]
    new_side = [edge['edge_id'] for edge in replacement if edge['document'] == document]
    need((_contiguous_slice(old_side, old) and _contiguous_slice(new_side, new))
         or (_contiguous_slice(old_side[::-1], old) and _contiguous_slice(new_side[::-1], new)),
         'Use continuous old and replacement subspans of the same crossing side and driving direction')
    need(any((document, edge_id) in retired for edge_id in old),
         'The local movement must use at least one explicitly retiring crossing Edge')
    need(all(anchor['fragment_owner']['document'] == document for anchor in row['route_anchor_rebindings']),
         'Review local Route anchors only in the selected patched worksheet')
    return {
        'document': document, 'start_end_id': row['start_end_id'],
        'old_edge_ids': old, 'replacement_edge_ids': new,
        'expected_replacement_length_m': row['expected_replacement_length_m'],
        'expected_replacement_safety_element_ids': [_edge_safety_id(working, (document, edge)) for edge in new],
        'routes': row['routes'], 'shuntings': row['shuntings'], 'receiving_routes': receiving,
        'route_anchor_rebindings': _route_anchors(original, patches, row['route_anchor_rebindings']),
    }


def _local_alignments(original, working, patches, spec, former, replacement, retired):
    single = spec.get('local_alignment')
    rows = spec.get('local_alignments', ())
    need(single is None or not rows, 'Choose the single legacy local subspan or the reviewed list')
    if single is not None:
        rows = [single]
    need(len(rows) <= 11, 'Review at most eleven local subspans alongside the original crossing')
    result = []
    former_claims, replacement_claims = set(), set()
    for row in rows:
        alignment = _local_alignment(original, working, patches, row, former, replacement, retired)
        document = alignment['document']
        old = {(document, edge) for edge in alignment['old_edge_ids']}
        new = {(document, edge) for edge in alignment['replacement_edge_ids']}
        need(former_claims.isdisjoint(old) and replacement_claims.isdisjoint(new),
             'The reviewed local subspans must be disjoint in the original and revised tracks')
        former_claims.update(old)
        replacement_claims.update(new)
        result.append(alignment)
    return result


def _named_overlap_reviews(original, patches, rows):
    result = []
    for row in rows:
        document = row['shunting']['document']
        need(document in patches, 'Select a named Overlap on its own patched worksheet')
        result.append({
            **row,
            'expected_new_end_ids': [_resolve_patch_end(original, patches, document, end)
                                     for end in row['expected_new_ends']],
            'expected_new_edge_ids': [_resolve_patch_edge(original, patches, document, edge)
                                      for edge in row['expected_new_edges']],
            'expected_new_safety_representative_edge_ids': [
                _resolve_patch_edge(original, patches, document, edge)
                for edge in row['expected_new_safety_representative_edges']
            ],
        })
    return result


def _preparing_retirement(documents, paths, dest, document, spec, shapes, *, courses=None):
    original = project_from(documents, paths, dest)
    working = project_from(documents, paths, dest)
    continuations = _continuations(original)
    movements = _movement_manifest(original)
    crossing = spec['crossing']
    old = list(crossing['old_edges'])
    crossing_documents = {row['document'] for row in old}
    need(len(crossing_documents) == 2 and document in crossing_documents,
         'Select one original crossing between exactly two participating worksheets')
    patch_specs = {row['document']: row for row in spec['patches']}
    need(patch_specs and len(patch_specs) == len(spec['patches']) and patch_specs.keys() <= crossing_documents,
         'Select each patched crossing worksheet only once')
    retire = list(map(_edge_key, spec.get('retire_edges', ())))
    connector_review = crossing.get('connector_replacement')
    need(retire and len(retire) == len(set(retire)) and set(retire) <= set(map(_edge_key, old))
         and (connector_review is not None or {owner for owner, _ in retire} <= patch_specs.keys()),
         'Retire distinct original crossing Edges on the reviewed worksheets')
    former_pair = _former_connector_pair(original, connector_review, crossing, set(retire))
    station_boundaries = RetainedStationBoundaries(original, spec, patch_specs, retire)
    old_connectors = _connector_inventory(original) if former_pair else {}
    new_ports = ({row['document']: row['end'] for row in connector_review['replacement'].values()
                  if isinstance(row['end'], dict)} if connector_review is not None else {})
    need(new_ports.keys() <= patch_specs.keys(), 'Declare each new connector half in its own worksheet patch')
    for field in ('exclusion_link_rebindings', 'occupation_group_rebindings',
                  'instrument_edge_rebindings', 'track_incident_rebindings'):
        need(all(row['document'] in crossing_documents for row in spec.get(field, ())),
             'Review each transferred observer on one side of the selected crossing')

    patches, released = {}, set()
    for name, sheet in patch_specs.items():
        options = {
            **sheet,
            'retire_edge_ids': [edge_id for owner, edge_id in retire if owner == name],
            'moved_exclusions': [row for row in spec.get('exclusion_link_rebindings', ()) if row['document'] == name],
            'instrument_edge_rebindings': [row for row in spec.get('instrument_edge_rebindings', ()) if row['document'] == name],
        }
        patch = LocalPatch(working, name, options, shapes,
                           reviewed_station_ends=station_boundaries.attachment_ids(name))
        released.update(patch.release_occupied_legs(retiring_connectors=former_pair))
        patch.build(boundary_port=new_ports.get(name))
        patch.index_working_models()
        patches[name] = patch
    need(released, 'Select at least one original occupied leg to release before building the replacement')

    new_pair, connector_mode, release_anchors = _replacement_connector(
        original, working, patches, former_pair, connector_review)
    replacement = _replacement_edges(original, patches, crossing['replacement_edges'])
    need(set(retire).isdisjoint(map(_edge_key, replacement)), 'A replacement cannot use an Edge selected for retirement')
    if not former_pair:
        for name in crossing_documents.difference(patches):
            need([row for row in old if row['document'] == name] == [row for row in replacement if row['document'] == name],
                 'Preserve the exact original approach on a worksheet without a patch')
    connector_members = _connector_inventory(working) if former_pair else {}
    safety = [{'document': key[0], 'element_id': _edge_safety_id(working, key)}
              for key in map(_edge_key, replacement)]
    local_alignments = _local_alignments(original, working, patches, spec, old, replacement, set(retire))
    prepared_members = _checked_patch_members(working, patches, new_pair)
    expected_ids = {name: set(working.byid[name]) for name in crossing_documents}
    exact_request = {
        'start_end': crossing['start_end'], 'old_edges': old, 'replacement_edges': replacement,
        'routes': [crossing['route'], *crossing.get('additional_routes', ())],
        'connector_policy': 'replace_pair' if former_pair else 'retain_pair',
        'bound_connector_pairs': (former_pair, new_pair) if former_pair else None,
        'release_boundary_rebindings': release_anchors,
        'expected_replacement_length_m': crossing['expected_replacement_length_m'],
        'expected_replacement_safety_elements': safety,
        'route_anchor_rebindings': _route_anchors(original, patches, crossing.get('route_anchor_rebindings', ())),
    }
    changed, review = reroute_mixed_junction_track_spans(documents, paths, dest, document, {
        'action': spec['action'], 'crossings': [exact_request], 'local_alignments': local_alignments,
        'named_overlap_reviews': _named_overlap_reviews(original, patches, spec.get('named_overlap_reviews', ())),
        'reservation_course_alternatives': spec.get('reservation_course_alternatives', ()),
        'witness_itineraries': spec['witness_itineraries'],
        'retained_exclusion_links': spec.get('retained_exclusion_links', ()),
        'map_itinerary_safety_margins': spec.get('map_itinerary_safety_margins', False),
        'retire_edges': spec['retire_edges'], 'retire_isolated_ends': spec.get('retire_isolated_ends', ()),
        **_transfer_plan(original, patches, spec),
    }, working_project=working, already_detached=released, courses=courses)

    checked = project_from({**documents, **changed}, paths, dest)
    final_movements = _movement_manifest(checked)
    crossing_report, = review['crossing_edits']
    expected_continuations = continuations.copy()
    if former_pair:
        need(tuple(crossing_report['old_pair']) == former_pair and tuple(crossing_report['new_pair']) == new_pair
             and review['retired_connector_pairs'] == [tuple(sorted(former_pair))],
             'Replace and retire exactly the explicit original reciprocal crossing')
        for change in review['crossing_rewritten_routes']:
            key = ('route', change['route_owner'], change['identity'])
            need(expected_continuations.get(key) == tuple(change['old_pair']),
                 'An edited Route continuation does not belong to the reviewed original pair')
            expected_continuations[key] = tuple(change['new_pair'])
        remaining = {key: value for key, value in old_connectors.items() if key not in former_pair}
        remaining.update((key, connector_members[key]) for key in new_pair)
        need(_connector_inventory(checked) == remaining,
             'Cold read changed a connector outside the exact replacement and retirement')
    else:
        need(not review['retired_connector_pairs'], 'A retained crossing must preserve the original connector pair')
    need(movements.keys() == final_movements.keys()
         and all(value[1] == final_movements[key][1] for key, value in movements.items())
         and _continuations(checked) == expected_continuations,
         'Cold read changed a saved movement reference, identity or an unreviewed continuation owner')
    need(_checked_patch_members(checked, patches, new_pair) == prepared_members,
         'Retirement changed the staged new branch, ordered turnout or Safety Element')
    removed = {row['document']: {*row['removed_edge_ids'], *row['removed_end_ids'],
                               *row['removed_safety_element_ids']} for row in review['retirement']}
    need({(row['document'], edge) for row in review['retirement'] for edge in row['removed_edge_ids']} == set(retire),
         'The drained candidates must retire exactly the reviewed former Edge IDs')
    for name in crossing_documents:
        need(set(checked.byid[name]) == expected_ids[name] - removed.get(name, set()),
             'Cold read changed graphic membership outside the exact retirement')
        old_ids = [edge_id for owner, edge_id in map(_edge_key, old) if owner == name and (owner, edge_id) not in retire]
        need(_edge_snapshots(checked, name, old_ids) == _edge_snapshots(original, name, old_ids),
             'Retirement changed the surviving original track geometry, safety or directional speeds')

    station_receipt = station_boundaries.verify(checked, patches, crossing_report)
    connector_receipt = ({
        'connector_pair_replaced': {'old': list(former_pair), 'new': list(new_pair), 'mode': connector_mode,
                                    'release_boundary_rebindings': release_anchors},
        'connector_pair_retained': None,
    } if former_pair else {'connector_pair_retained': crossing_report['old_pair']})
    return changed, {
        **review,
        'patched_worksheets': _patch_receipt(patches, prepared_members),
        'historical_original_crossing': {
            'length_m': crossing_report['old_length_m'], 'forward': crossing_report['old_profile'],
            'reverse': crossing_report['old_reverse_profile'],
        },
        **connector_receipt,
        **({'retained_station_boundaries': station_receipt} if station_receipt else {}),
        'released_occupied_edges': [{'document': owner, 'edge_id': edge} for owner, edge in sorted(released)],
        'fresh_archive_reload_verified': True,
    }


def _patch_receipt(patches, members):
    return {
        name: {
            'vertices': {key: list(map(model_id, ends)) for key, ends in patch.vertices.items()},
            'edges': {key: model_id(edge) for key, edge in patch.edges.items()},
            'end_bindings': list({'end_id': end_id, **state} for end_id, state in members[name]['ends'].items()),
        }
        for name, patch in patches.items()
    }


def patch_in_use_cross_document_junction(documents, paths, dest, document, spec, shapes, *, courses=None):
    """Build and rebind exact native crossing Routes with optional reviewed retirement."""
    retirement = bool(spec.get('retire_edges')) or any(row.get('release_occupied_edge_ids') for row in spec['patches'])
    if retirement:
        return _preparing_retirement(documents, paths, dest, document, spec, shapes, courses=courses)
    need(not any(spec.get(field) for field in ('retire_isolated_ends', 'exclusion_link_rebindings',
             'occupation_group_rebindings', 'track_incident_rebindings', 'instrument_edge_rebindings',
             'station_boundary_reviews', 'local_alignment', 'local_alignments', 'named_overlap_reviews',
             'reservation_course_alternatives'))
         and not spec['crossing'].get('additional_routes') and not spec['crossing'].get('connector_replacement'),
         'An unused-leg patch retains the original network and edits one exact Route')
    original = project_from(documents, paths, dest)
    movements = _movement_manifest(original)
    continuations = _continuations(original)
    crossing = spec['crossing']
    start = _end_key(crossing['start_end'])
    old = list(crossing['old_edges'])
    requested_exclusions = spec.get('retained_exclusion_links', ())
    old_review = {}
    for row in requested_exclusions:
        old_review.setdefault(row['document'], set()).add((row['source_edge_id'], row['target_edge_id']))
    terminal, original_pair, historical = _walk_with_reverse(original, start, old, old_review)
    crossing_documents = {name for name, _ in original_pair}
    need(document in crossing_documents, 'The edited worksheet must be one side of the retained crossing')
    patch_specs = {row['document']: row for row in spec['patches']}
    need(len(patch_specs) == len(spec['patches']) and 1 <= len(patch_specs) <= 2
         and patch_specs.keys() <= crossing_documents, 'Select each patched crossing worksheet at most once')

    # The original graph remains available for exact historical checks. The new
    # branches are serializable without modifying old route references or removing a leg.
    working = project_from(documents, paths, dest)
    staged = dict(documents)
    patches = {}
    for name, row in patch_specs.items():
        patch = LocalPatch(working, name, row, shapes)
        patch.build()
        patches[name] = patch
        staged[name] = writer.dump_verified(working.roots[name], working.versions[name])
    prepared = project_from(staged, paths, dest)
    need(_movement_manifest(prepared) == movements and _continuations(prepared) == continuations,
         'Adding the unused branches changed an original movement or its continuation')
    for name in crossing_documents:
        need(_protection_manifest(prepared, name) == _protection_manifest(original, name),
             'Adding a branch changed a saved Route protection field')
    prepared_members = _checked_patch_members(prepared, patches)

    replacement = _replacement_edges(original, patches, crossing['replacement_edges'])
    reviewed = retain_crossing_exclusions(prepared, {
        'old_edges': old, 'replacement_edges': replacement,
        'retained_exclusion_links': requested_exclusions,
    }, {}, {})
    retained_terminal, retained_pair, retained_walk = _walk_with_reverse(prepared, start, old, reviewed)
    need(retained_terminal == terminal and retained_pair == original_pair,
         'Adding a branch changed the existing directed crossing')
    replacement_terminal, replacement_pair, replacement_walk = _walk_with_reverse(prepared, start, replacement, reviewed)
    need(replacement_terminal == terminal and replacement_pair == original_pair,
         'The new branch must preserve the original terminal End and reciprocal connector pair')
    need(replacement_walk['length_m'] == crossing['expected_replacement_length_m'],
         'The reviewed replacement distance differs from the staged native track')
    exact_request = {
        'start_end': crossing['start_end'],
        'old_edges': old,
        'replacement_edges': replacement,
        'routes': [crossing['route']],
        'connector_policy': 'retain_pair',
        'expected_replacement_length_m': crossing['expected_replacement_length_m'],
        'expected_replacement_safety_elements': [
            {'document': row['document'], 'element_id': row['safety_element_id']}
            for row in replacement_walk['forward']
        ],
        'route_anchor_rebindings': _route_anchors(original, patches, crossing.get('route_anchor_rebindings', ())),
    }
    changed, review = reroute_junction_track_spans(staged, paths, dest, document, {
        'action': spec['action'], 'crossings': [exact_request],
        'witness_itineraries': spec['witness_itineraries'],
        'retained_exclusion_links': requested_exclusions,
        'map_itinerary_safety_margins': spec.get('map_itinerary_safety_margins', False),
    })

    candidate = {**staged, **changed}
    checked = project_from(candidate, paths, dest)
    final_movements = _movement_manifest(checked)
    need(movements.keys() == final_movements.keys()
         and all(value[1] == final_movements[key][1] for key, value in movements.items())
         and _continuations(checked) == continuations,
         'Cold read changed a retained movement identity, reference or continuation owner')
    need(_checked_patch_members(checked, patches) == prepared_members,
         'Cold read changed a new branch, end orientation, ordered turnout or Safety Element')
    for name in crossing_documents:
        need(set(prepared.byid[name]) == set(checked.byid[name]) and set(original.byid[name]) <= set(checked.byid[name]),
             'A retained graphic disappeared or an unexpected graphic was added during Route rebinding')
        old_ids = [edge_id for owner, edge_id in map(_edge_key, old) if owner == name]
        need(_edge_snapshots(checked, name, old_ids) == _edge_snapshots(original, name, old_ids),
             'The original crossing track geometry, safety or directional speeds changed')
    need(_walk_with_reverse(checked, start, old, reviewed) == (terminal, original_pair, retained_walk),
         'Cold read changed the retained track or its reviewed turnout settings')
    cold_terminal, cold_pair, cold_walk = _walk_with_reverse(checked, start, replacement, reviewed)
    need(cold_terminal == terminal and cold_pair == original_pair and cold_walk == replacement_walk,
         'Cold read changed the reciprocal connection or replacement track profile')
    outputs = {name: data for name, data in candidate.items() if data != documents[name]}
    return outputs, {
        **review,
        'changed_documents': sorted(outputs),
        'patched_worksheets': _patch_receipt(patches, prepared_members),
        'historical_original_crossing': historical,
        'retained_original_crossing': retained_walk,
        'connector_pair_retained': list(original_pair),
        'original_track_chains_retained': True,
        'fresh_archive_reload_verified': True,
    }
