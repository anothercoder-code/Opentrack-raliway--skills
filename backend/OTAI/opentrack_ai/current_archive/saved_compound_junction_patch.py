"""Build an explicit DVG addition and rebind selected in-use movements atomically."""

from collections import Counter, defaultdict

from . import path_functions, writer
from .graph_references import incoming_counts
from .multi_document.core import need
from .saved_cross_document_reroute import _retire_crossing_network
from .saved_crossing_dependencies import _edges
from .saved_crossing_instruments import _read_instrument
from .saved_edge_exclusion import _check_cycle, _check_movements, _links, _safety_id, _write_links
from .saved_geometry import (
    _edge, _end_shape, _movement_manifest, _selected_elements, model_id, position, project_from, selected,
)
from .saved_junction_safety_merge import JunctionSafetyMerge
from .saved_local_junction_reroute import reroute_local_junction_track_spans
from .saved_track_topology import _builder, _detach_edge_endpoints, _replace_models
from .zero_generation.topology import flt


def _legs(end):
    return [edge for edge in (end.contents[9].value, end.contents[10].value) if edge is not None]


def _attachments(project, document, rows, reviewed_instrument_ends, reviewed_station_ends=()):
    checked = {}
    for row in rows:
        end_id = row['end_id']
        end = selected(project, document, end_id, 'OTEndModel')
        partner = selected(project, document, row['expected_related_end_id'], 'OTEndModel')
        _end_shape(end)
        _end_shape(partner)
        need(end_id not in checked and end.contents[8].value == model_id(partner) and
             partner.contents[8].value == end_id and [model_id(leg) for leg in _legs(end)] == row['expected_edge_ids'],
             'An attachment must match its distinct original paired End and ordered occupied track slots')
        need(end.contents[20].value == 1
             and (end.contents[12].value is None or end_id in reviewed_station_ends)
             and (end.contents[13].value is None or end_id in reviewed_instrument_ends),
             'Use an ordinary attachment End and review any station boundary or attached instrument')
        checked[end_id] = end
    return checked


class LocalPatch:
    def __init__(self, project, document, spec, shapes, *, reviewed_station_ends=()):
        self.project = project
        self.document = document
        self.spec = spec
        self.instrument_reviews = spec.get('instrument_edge_rebindings', ())
        self.instrument_ends, self.instrument_observers = self.original_instruments()
        self.station_boundary_ends = frozenset(reviewed_station_ends)
        self.ports = _attachments(project, document, spec['attachments'], self.instrument_ends,
                                  self.station_boundary_ends)
        self.vertices = {}
        self.edges = {}
        self.builder = _builder(project, document, shapes)
        self.builder.models = list(project.models[document])
        self.original_element_ids = {model_id(row) for row in project.models[document] if writer.kind(row) == 'OTElement'}
        _selected_elements(project, document, sorted({model_id(end.contents[7].value) for end in self.ports.values()}))

    def original_instruments(self):
        ends, observers = set(), Counter()
        if self.instrument_reviews:
            counts = incoming_counts(self.project.roots[self.document])
            for row in self.instrument_reviews:
                end_id = row['expected_end_id']
                need(end_id not in ends, 'Review each original measuring-instrument End once')
                _, _, before, _ = _read_instrument(self.project, self.document, row['instrument_id'], end_id, counts)
                need(before == tuple(row['expected_edge_ids']), 'The original instrument Edge order differs from the review')
                ends.add(end_id)
                observers.update(before)
        return ends, observers

    def release_occupied_legs(self, *, retiring_connectors=()):
        released = self.spec.get('release_occupied_edge_ids', ())
        if not released:
            return set()
        original_ids = set(released)
        need(len(original_ids) == len(released) and original_ids <= set(self.spec['retire_edge_ids']),
             'Every released leg must be selected once for explicit final retirement')
        full_ports = {end for end in self.ports.values() if len(_legs(end)) == 2}
        moved_links = {(row['old_source_edge_id'], row['old_target_edge_id']) for row in self.spec['moved_exclusions']}
        edges = [_edge(self.project, self.document, {'edge_id': edge_id}, reviewed_exclusions=moved_links,
                       reviewed_instrument_observers=self.instrument_observers[edge_id]) for edge_id in released]
        staged_instruments = set()
        for edge in edges:
            ends = [edge.contents[slot].value for slot in (7, 8)]
            need(not full_ports.isdisjoint(ends),
                 'A released track must free an original full double-vertex attachment')
            for end in ends:
                peer_key = self.project.related(self.project.key(end))
                peer = self.project.model(peer_key)
                peer_kind = writer.kind(peer)
                need(writer.kind(end) == 'OTEndModel'
                     and (peer_kind == 'OTEndModel' or peer_kind == 'OTConnModel' and peer_key in retiring_connectors)
                     and end.contents[20].value == 1
                     and end.contents[6].value is None
                     and (end.contents[12].value is None or model_id(end) in self.station_boundary_ends)
                     and (end.contents[13].value is None or model_id(end) in self.instrument_ends),
                     'Release only ordinary local legs with explicit station boundary and instrument review')
                if end.contents[13].value is not None:
                    staged_instruments.add(end)
        for edge in edges:
            # Keeps the old Edge identity in the model collection until exclusion
            # and occupation decisions have consumed it. No intermediate archive.
            _detach_edge_endpoints(edge, staged_instrument_ends=staged_instruments)
        return {(self.document, edge_id) for edge_id in released}

    def index_working_models(self):
        project, document = self.project, self.document
        for obj in project.models[document]:
            del project.where[id(obj)]
        models = self.builder.models
        byid = {model_id(obj): obj for obj in models}
        need(len(byid) == len(models), 'The patch introduced a duplicate native model identity')
        project.models[document] = models
        project.byid[document] = byid
        project.where.update((id(obj), (document, number)) for number, obj in byid.items())

    def end(self, ref):
        if isinstance(ref, int):
            end = self.ports.get(ref)
        else:
            pair = self.vertices.get(ref['vertex'])
            end = None if pair is None else pair[ref['half']]
        need(end is not None, 'Select a declared original attachment End or a new patch vertex half')
        return end

    def edge_id(self, ref):
        if isinstance(ref, int):
            return model_id(selected(self.project, self.document, ref, 'OTEdgeModel'))
        need(ref in self.edges, f'Unknown patch Edge {ref!r}')
        return model_id(self.edges[ref])

    def unite(self, first, second):
        left, right = first.contents[7].value, second.contents[7].value
        if left is right:
            return
        first_original = model_id(left) in self.original_element_ids
        second_original = model_id(right) in self.original_element_ids
        need(not (first_original and second_original),
             'A patch cannot merge distinct original Safety Elements used outside its new graph')
        if second_original:
            first, second = second, first
        self.builder.union(first, second)

    def build(self, *, boundary_port=None):
        adjacency = defaultdict(set)
        for row in self.spec['vertices']:
            key = row['key']
            need(key not in self.vertices, 'Patch vertex names must be unique')
            first, second = self.builder.vertex({
                **row, 'insulated_joint': [False, False], 'axle_counter': [False, False],
            })
            self.vertices[key] = first, second
            adjacency[model_id(first)].add(model_id(second))
            adjacency[model_id(second)].add(model_id(first))
        used_ends, edge_pairs = {}, set()
        for row in self.spec['edges']:
            key = row['key']
            first, second = self.end(row['end1']), self.end(row['end2'])
            first_id, second_id = model_id(first), model_id(second)
            pair = frozenset((first_id, second_id))
            need(key not in self.edges and pair not in edge_pairs and first is not second and
                 first.contents[8].value != second_id and position(first) != position(second),
                 'Patch Edges need unique keys and distinct native vertex pairs and coordinates')
            need(len(_legs(first)) < 2 and len(_legs(second)) < 2 and
                 all(second not in (edge.contents[7].value, edge.contents[8].value) for edge in _legs(first)),
                 'An endpoint has no free DVG leg or already connects to the same End')
            speeds = row['speeds']
            need(len({item['train_type'] for item in speeds}) == len(speeds),
                 'Patch directional speed keys must be unique')
            self.unite(first, second)
            self.edges[key] = self.builder.edge({
                **row, 'track_type': 1, 'loop_type': 1, 'dlink_type': 1,
                'equal_speed': all(item['speed12_kmh'] == item['speed21_kmh'] for item in speeds),
            }, first, second)
            used_ends.update({first_id: first, second_id: second})
            edge_pairs.add(pair)
            adjacency[first_id].add(second_id)
            adjacency[second_id].add(first_id)
        self._check_components(adjacency, set(used_ends), boundary_port=boundary_port)
        grouped = set()
        for group in self.spec['safety_groups']:
            ends = [self.end(ref) for ref in group['ends']]
            identifiers = {model_id(end) for end in ends}
            need(len(identifiers) == len(ends) and identifiers <= used_ends.keys() and identifiers.isdisjoint(grouped),
                 'Explicit Safety groups require distinct patch Ends reviewed once across all groups')
            grouped.update(identifiers)
            first, *members = ends
            for second in members:
                self.unite(first, second)
        self._turnouts(used_ends)
        _replace_models(self.project, self.document, self.builder.models)

    def _check_components(self, adjacency, used_ends, *, boundary_port=None):
        ports = set(self.ports)
        need(ports <= used_ends, 'Every reviewed attachment must be used by a new Edge')
        if boundary_port is not None:
            need(isinstance(boundary_port, dict), 'A staged boundary port must be one new patch vertex half')
            end = self.end(boundary_port)
            end_id, partner = model_id(end), end.contents[8].value
            need(not _legs(end) and end_id not in used_ends and partner in used_ends,
                 'The replacement connector must have no track and its paired half must use a new Edge')
            ports.add(end_id)
        pending = set(adjacency)
        while pending:
            start = pending.pop()
            queue = [start]
            for node in queue:
                for neighbor in adjacency[node] & pending:
                    pending.remove(neighbor)
                    queue.append(neighbor)
            component = set(queue)
            need(len(component & ports) >= 2 and component & used_ends,
                 'Every patch component must reach two reviewed attachment or connector Ends')

    def _turnouts(self, used_ends):
        expected = {end_id for end_id, end in used_ends.items() if len(_legs(end)) == 2}
        reviewed = set()
        ends_by_id = {model_id(end): end for end in self.builder.models if writer.kind(end) == 'OTEndModel'}
        for row in self.spec['turnouts']:
            end = self.end(row['end'])
            end_id = model_id(end)
            order = [self.edge_id(ref) for ref in row['edge_order']]
            default = self.edge_id(row['default_edge'])
            legs = {model_id(leg): leg for leg in _legs(end)}
            need(end_id in expected and end_id not in reviewed and len(set(order)) == 2 and
                 set(order) == set(legs) and default in legs,
                 'Review the exact two ordered legs and default branch of each changed turnout')
            end.contents[9].value, end.contents[10].value = [legs[edge_id] for edge_id in order]
            duration = flt(row['switch_time_s'], 'switch time')
            need(duration > 0, 'The original binary32 switch time must remain positive')
            facing = ends_by_id.get(end.contents[8].value)
            need(facing is not None and facing.contents[8].value == end_id,
                 'The reviewed turnout must have an ordinary reciprocal facing End')
            # Stock setSwitchTime_s: tests isSwitch on the facing End.
            facing.contents[21].value = duration
            end.contents[22].value = int(default == order[1])
            reviewed.add(end_id)
        need(reviewed == expected, 'Every changed two-leg End requires exact switch time, order and default branch')

    def added_links(self, project):
        edges = _edges(project, self.document)
        original = _links(edges)
        result, additions = original.copy(), {}
        new_ids = {model_id(edge) for edge in self.edges.values()}
        for row in self.spec['new_exclusions']:
            source, target = self.edge_id(row['source']), self.edge_id(row['target'])
            need(new_ids.intersection((source, target)) and source != target and
                 source not in result and target not in result.values() and
                 _safety_id(edges[source]) != _safety_id(edges[target]),
                 'A new exclusion needs a patch Edge and two distinct Safety Elements with available directional slots')
            additions[source] = result[source] = target
            _check_cycle(result, source)
        if additions:
            _write_links(edges, result, set(additions) | set(additions.values()))
        return additions

    def instrument_rebindings(self, project):
        for row in self.instrument_reviews:
            selected_end = row.get('replacement_end')
            target = None
            if isinstance(selected_end, int):
                target = model_id(selected(project, self.document, selected_end, 'OTEndModel'))
            elif selected_end is not None:
                target = model_id(self.end(selected_end))
            yield {
                'document': self.document, 'instrument_id': row['instrument_id'],
                'expected_end_id': row['expected_end_id'], 'replacement_end_id': target,
                'expected_edge_ids': row['expected_edge_ids'],
                'edge_rebindings': [
                    {'old_edge_id': binding['old_edge_id'],
                     'new_edge_ids': [self.edge_id(ref) for ref in binding['new_edge_ids']]}
                    for binding in row['edge_rebindings']
                ],
            }

    def route_plan(self, project):
        edges = _edges(project, self.document)
        existing_links = _links(edges)
        moved = []
        for row in self.spec['moved_exclusions']:
            moved.append({**row, 'document': self.document,
                          'new_source_edge_id': self.edge_id(row['new_source_edge_id']),
                          'new_target_edge_id': self.edge_id(row['new_target_edge_id'])})
        prior_moved = {(row['old_source_edge_id'], row['old_target_edge_id']) for row in moved}
        alignments, span_edges = [], set()
        new_ids = {model_id(edge) for edge in self.edges.values()}
        for row in self.spec['alignments']:
            replacement = [self.edge_id(ref) for ref in row['replacement_edges']]
            need(new_ids.intersection(replacement), 'Each modified movement must use at least one Edge from the patch')
            span_edges.update((*row['old_edge_ids'], *replacement))
            anchors = [{**review, 'anchors': [{'old_end_id': pair['old_end_id'],
                       'new_end_id': model_id(self.end(pair['new_end']))} for pair in review['anchors']]}
                       for review in row['route_anchor_rebindings']]
            alignments.append({**row, 'replacement_edge_ids': replacement, 'route_anchor_rebindings': anchors,
                               'expected_replacement_safety_element_ids': [_safety_id(edges[edge]) for edge in replacement]})
        retained = [{'document': self.document, 'source_edge_id': source, 'target_edge_id': target}
                    for source, target in existing_links.items()
                    if span_edges.intersection((source, target)) and (source, target) not in prior_moved]
        occupation = [{**row, 'document': self.document, 'edge_rebindings': [
            {**binding, 'new_edge_ids': [self.edge_id(ref) for ref in binding['new_edge_ids']]}
            for binding in row['edge_rebindings']]} for row in self.spec['occupation_group_rebindings']]
        return {
            'action': 'reroute_local_junction_track_spans',
            'alignments': alignments,
            'witness_itineraries': self.spec['witness_itineraries'],
            'exclusion_link_rebindings': moved,
            'retained_exclusion_links': retained,
            'occupation_group_rebindings': occupation,
            'instrument_edge_rebindings': list(self.instrument_rebindings(project)),
            'map_itinerary_safety_margins': self.spec['map_itinerary_safety_margins'],
        }


def _edge_snapshots(project, document, identifiers):
    snapshots = {}
    for ident in identifiers:
        edge = selected(project, document, ident, 'OTEdgeModel')
        snapshots[ident] = (
            [model_id(edge.contents[slot].value) for slot in (7, 8)],
            tuple(edge.contents[9].values),
            _safety_id(edge),
            writer.fingerprint(edge.contents[16].value),
        )
    return snapshots


def _end_snapshots(project, document, identifiers):
    snapshots = {}
    for ident in identifiers:
        end = selected(project, document, ident, 'OTEndModel')
        legs = list(map(model_id, _legs(end)))
        default = legs[1 if end.contents[22].value else 0] if legs else None
        facing = project.model(project.related((document, ident)))
        snapshots[ident] = {'related_end_id': model_id(facing), 'coordinates': list(position(end)),
                            'safety_element_id': model_id(end.contents[7].value), 'edge_ids': legs,
                            'switch_time_end_id': model_id(facing), 'switch_time_s': float(facing.contents[21].value),
                            'stored_switch_time_s': float(end.contents[21].value), 'default_edge_id': default}
    return snapshots


def _retirement_inputs(loaded, document, spec, route_plan):
    retired = spec['retire_edge_ids']
    retired_ends = spec['retire_isolated_end_ids']
    if not retired:
        need(not retired_ends, 'Select explicit former-only Edges before retiring isolated old vertices')
        return [], []
    old = {edge for row in route_plan['alignments'] for edge in row['old_edge_ids']}
    new = {edge for row in route_plan['alignments'] for edge in row['replacement_edge_ids']}
    need(len(retired) == len(set(retired)) and set(retired) <= old - new,
         'Retire only distinct reviewed former-only Edges')
    allowed_ends = set()
    for row in route_plan['alignments']:
        for edge_id in set(row['old_edge_ids']).intersection(retired):
            edge = selected(loaded, document, edge_id, 'OTEdgeModel')
            for first in (edge.contents[7].value, edge.contents[8].value):
                end = loaded.related(loaded.key(first))
                allowed_ends.update((end[1], model_id(first)))
    protected = {row['end_id'] for row in spec['attachments']}
    protected.update(loaded.related((document, end))[1] for end in list(protected))
    need(set(retired_ends) <= allowed_ends - protected and len(retired_ends) == len(set(retired_ends)),
         'Retire only explicitly chosen isolated pairs of the former track away from attachment Ends')
    return [(document, edge) for edge in retired], [(document, end) for end in retired_ends]


def patch_in_use_junction(documents, paths, dest, document, spec, shapes):
    project = project_from(documents, paths, dest)
    original_movements = _movement_manifest(project)
    stage = dict(documents)
    safety_merge = None
    initial_movements = original_movements
    if spec.get('existing_safety_merge') is not None:
        safety_merge = JunctionSafetyMerge(project, document, spec, original_movements)
        initial_movements = safety_merge.remapped_movement_manifest(original_movements)
        safety_merge.stage(project)
        stage[document] = writer.dump_verified(project.roots[document], project.versions[document])
        project = project_from(stage, paths, dest)

    patch = LocalPatch(project, document, spec, shapes)
    if safety_merge:
        patch.builder.high = max(patch.builder.high, max(safety_merge.original_graphic_ids))
    released_edges = patch.release_occupied_legs()
    patch.build()
    staged_in_memory = bool(released_edges or patch.instrument_reviews)
    if staged_in_memory:
        patch.index_working_models()
        loaded = project
    else:
        stage[document] = writer.dump_verified(project.roots[document], project.versions[document])
        loaded = project_from(stage, paths, dest)
        need(_movement_manifest(loaded) == initial_movements,
             'Constructing the patch changed a saved movement beyond the approved original Safety Element mapping')
    new_edges = {name: model_id(edge) for name, edge in patch.edges.items()}
    new_ends = {model_id(end) for pair in patch.vertices.values() for end in pair}
    staged_safety_members = (
        safety_merge.verify_staged(loaded, new_ends, set(new_edges.values())) if safety_merge else None
    )
    links = patch.added_links(loaded)
    if links and not staged_in_memory:
        stage[document] = writer.dump_verified(loaded.roots[document], loaded.versions[document])
        loaded = project_from(stage, paths, dest)

    route_plan = patch.route_plan(loaded)
    retired_edges, isolated = _retirement_inputs(loaded, document, spec, route_plan)
    staged_profiles = _edge_snapshots(loaded, document, new_edges.values())
    patch_ends = set(patch.ports) | new_ends
    original_patch_bindings = _end_snapshots(loaded, document, sorted(patch_ends))
    working = {'working_project': loaded, 'retirement': (retired_edges, isolated, released_edges)} if staged_in_memory else {}
    changed, review = reroute_local_junction_track_spans(stage, paths, dest, document, route_plan, **working)
    candidate = {**stage, **changed}
    updated = project_from(candidate, paths, dest)
    expected = _movement_manifest(updated)
    need(expected != initial_movements, 'The patch must rebind at least one saved movement')
    final_links = _links(_edges(updated, document))
    if staged_in_memory:
        retired_ids = {number for _, number in retired_edges}
        for binding in original_patch_bindings.values():
            legs = binding['edge_ids']
            if not retired_ids.isdisjoint(legs):
                binding['edge_ids'] = [edge_id for edge_id in legs if edge_id not in retired_ids]
                binding['default_edge_id'] = next(iter(binding['edge_ids']), None)
    need(_end_snapshots(updated, document, sorted(patch_ends)) == original_patch_bindings,
         'Rewriting a saved movement changed an unreviewed DVG position, ordered turnout or Safety resource')
    for source, target in links.items():
        need(final_links.get(source) == target, 'An approved new exclusion changed during movement rebind')
        _check_movements(updated, document, expected, source, _safety_id(updated.model((document, target))))
    retirement = review.get('retired_original_track', [])
    if retired_edges and not staged_in_memory:
        retirement = _retire_crossing_network(updated, retired_edges, isolated, (), expected)
        candidate[document] = writer.dump_verified(updated.roots[document], updated.versions[document])
    final_bindings = _end_snapshots(updated, document, sorted(patch_ends))
    final = project_from(candidate, paths, dest)
    need(_movement_manifest(final) == expected and _links(_edges(final, document)) == final_links and
         _edge_snapshots(final, document, new_edges.values()) == staged_profiles and
         _end_snapshots(final, document, sorted(patch_ends)) == final_bindings,
         'Cold read changed a reviewed movement, its new DVG tracks, Safety Elements or exclusion links')
    need(set(spec['retire_edge_ids']).isdisjoint(final.byid[document]) and
         set(spec['retire_isolated_end_ids']).isdisjoint(final.byid[document]),
         'Cold read retained former objects selected for retirement')
    merge_receipt = {}
    if safety_merge:
        merge_receipt['existing_safety_merge'] = safety_merge.verify_final(
            final, expected, staged_safety_members, links, route_plan['exclusion_link_rebindings'],
            retirement, review['dependency_transfers']['occupation_group_rebindings'],
        )
    outputs = {name: blob for name, blob in candidate.items() if blob != documents[name]}
    return outputs, {**review, **merge_receipt, 'action': spec['action'], 'changed_documents': sorted(outputs),
                     'patch_vertex_ends': {key: [model_id(end) for end in pair] for key, pair in patch.vertices.items()},
                     'patch_edges': new_edges, 'patch_end_bindings': list(
                         {'end_id': end_id, **row} for end_id, row in final_bindings.items()),
                     'new_exclusion_links': sorted(links.items()),
                     'released_occupied_edge_ids': sorted(number for _, number in released_edges),
                     'retired_original_track': retirement, 'original_track_chains_retained': not retirement,
                     'cold_read_verified': True}
