"""Review complete saved dependencies before coalescing existing junction resources."""

from collections import defaultdict
from pathlib import PureWindowsPath

from . import native_monitoring, native_occupation_groups, path_functions, route_factory, writer
from .graph_references import incoming_counts
from .multi_document.core import ident, need
from .route_edit_tools import _route_shape
from .saved_crossing_dependencies import _edges
from .saved_edge_exclusion import _check_cycle, _check_movements, _links, _safety_id, _write_links
from .saved_geometry import _selected_elements, _set_element_members, model_id
from .saved_junction_reroute import _identity, _route_edge_keys
from .saved_local_junction_reroute import _compose_leaf, _continuations, _verify_occupation
from .saved_terminal_overlap import _edge_locking_resources, overlap_reference
from .saved_track_topology import _replace_models


def _distinct(rows, label):
    values = set(rows)
    need(len(values) == len(rows), f'Review each {label} once')
    return values


def _pair(row):
    return row['source_edge_id'], row['target_edge_id']


def _sheet_name(path):
    return PureWindowsPath(path).name.casefold().removesuffix('.opentrack')


def _footprint(edges, links, resources):
    edge_resources = {number: _safety_id(edge) for number, edge in edges.items()}
    neighbors = defaultdict(set)
    for source, target in links.items():
        a, b = edge_resources[source], edge_resources[target]
        neighbors[a].add(b)
        neighbors[b].add(a)
    visited = set(resources)
    queue = list(visited)
    for resource in queue:
        for other in neighbors[resource] - visited:
            visited.add(other)
            queue.append(other)
    edge_ids = {number for number, resource in edge_resources.items() if resource in visited}
    return edge_ids, {(source, target) for source, target in links.items()
                      if source in edge_ids or target in edge_ids}


def _selected_movements(project, before, review):
    selections = []
    for kind in ('route', 'path'):
        selections.extend(_identity(kind, row['document'], row) for row in review[f'expected_{kind}s'])
    for row in review['expected_shuntings']:
        key = _compose_leaf(project, before, 'path', row['document'], row)
        need(key[0] == 'shunting', 'Review the exact automatic Shunting Path for the merge')
        selections.append(key)
    itineraries = {(owner[0], identity[0]): key for key in before
                   for kind, owner, identity in (key,) if kind == 'itinerary'}
    for row in review['expected_itineraries']:
        key = itineraries.get((row['document'], row['name']))
        need(key is not None, 'Review an exact saved Itinerary in its owning worksheet')
        selections.append(key)
    keys = _distinct(selections, 'affected saved movement')
    need(keys <= before.keys(), 'Review only exact existing Routes, Paths, Shuntings and Itineraries')
    return keys


def _route_overlaps(project, movements):
    continuations = _continuations(project)
    overlaps = {}
    for key, (nodes, _, _) in movements.items():
        kind, owner, identity = key
        if kind != 'route':
            continue
        fragments = [project.owned(owner, 'OTRoute', identity)]
        if key in continuations:
            _, receiver = continuations[key]
            fragments.append(project.owned(receiver, 'OTRoute', identity))
        for fragment in fragments:
            name, start_id = overlap_reference(fragment)
            if not name:
                continue
            terminal = nodes[-1]
            anchor = terminal if start_id == -1 else (terminal[0], start_id)
            reference = 'shunting', anchor, name
            need(reference in movements and key not in overlaps,
                 'A saved Route Overlap must resolve to its exact Shunting before merging resources')
            overlaps[key] = reference
    return overlaps


def _synchronized_routes(project, movements):
    """Include saved adjacent Routes that ask the engine to reserve together."""
    route_flags = {}
    path_steps = {}
    neighbors = defaultdict(set)

    def link_steps(steps):
        for previous, following in zip(steps, steps[1:]):
            if previous[0] != 'route' or following[0] != 'route':
                continue
            if following not in route_flags:
                _, owner, identity = following
                route = project.owned(owner, 'OTRoute', identity)
                route_flags[following] = route.contents[_route_shape(route)].value
            if route_flags[following] & 1:
                neighbors[previous].add(following)
                neighbors[following].add(previous)

    for key, (_, references, _) in movements.items():
        if key[0] == 'path':
            steps = [_compose_leaf(project, movements, 'route', doc, row) for doc, row in references]
            path_steps[key] = steps
            link_steps(steps)
    for key, (_, references, _) in movements.items():
        if key[0] != 'itinerary':
            continue
        steps = []
        for doc, row in references:
            leaf = _compose_leaf(project, movements, 'path', doc, row)
            steps.extend(path_steps.get(leaf, (leaf,)))
        link_steps(steps)
    return neighbors

def _affected_movements(project, movements, document, footprint):
    affected = {key for key, movement in movements.items()
                if any(doc == document and edge in footprint for doc, edge in _route_edge_keys(project, movement))}
    for route, overlap in _route_overlaps(project, movements).items():
        if overlap in affected:
            affected.add(route)
    synchronized = _synchronized_routes(project, movements)
    pending = [key for key in affected if key[0] == 'route']
    for route in pending:
        related = synchronized[route] - affected
        affected.update(related)
        pending.extend(related)
    for kind, leaf in (('path', 'route'), ('itinerary', 'path')):
        for key, (_, references, _) in movements.items():
            if key[0] == kind and any(_compose_leaf(project, movements, leaf, doc, row) in affected
                                      for doc, row in references):
                affected.add(key)
    return affected


def _overlap_conflicts(project, movements):
    conflicts = {}
    for route, overlap in _route_overlaps(project, movements).items():
        route_edges = _route_edge_keys(project, movements[route])
        overlap_edges = _route_edge_keys(project, movements[overlap])
        need(route_edges and overlap_edges, 'A reviewed Route and its Overlap must each traverse physical Edges')
        used, blocked = _edge_locking_resources(project, route_edges)
        protected, excluded = _edge_locking_resources(project, overlap_edges)
        conflicts[route] = (used | blocked) & (protected | excluded)
    return conflicts


def _occupation(project):
    return {document: native_occupation_groups.records(root, document) for document, root in project.roots.items()}


def _occupation_scope(records, document, edges, footprint):
    target = _sheet_name(document)
    matches = set()
    for sheet, rows in records.items():
        for row in rows:
            selected = _sheet_name(row['saved_document']) == target
            if (sheet == document or selected) and footprint.intersection(row['edge_ids']):
                key = sheet, row['name']
                need(selected and set(row['edge_ids']) <= edges.keys() and key not in matches,
                     'An affected occupation monitor has ambiguous worksheet, name or Edge identities')
                matches.add(key)
    return matches


def _guard_measuring_instruments(project, document, member_ends, edge_ids):
    for model in project.models[document]:
        if writer.kind(model) != 'OTMeasuringModel':
            continue
        native_monitoring.instrument_shape(model)
        end = model.contents[7].value
        edges = path_functions.mutable_array(model.contents[12].value)
        need((end is None or model_id(end) not in member_ends)
             and edge_ids.isdisjoint(map(model_id, edges)),
             'A merged resource is observed by an instrument that needs a separate attachment review')


def _movement_label(project, key):
    kind, owner, identity = key
    document, start = owner
    if kind == 'shunting':
        container = project.model(owner).contents[16].value
        models = route_factory.wrapper(container, 'OTShuntingList')
        identity, = [ident(model) for model in models if ident(model)[0] == identity]
    name, array_id, _ = identity
    return {'kind': kind, 'document': document, 'start_id': start, 'name': name, 'array_id': array_id}


class JunctionSafetyMerge:
    def __init__(self, project, document, spec, original_movements):
        review = spec['existing_safety_merge']
        self.document = document
        self.edges_before = _edges(project, document)
        self.links_before = _links(self.edges_before)
        self.original_graphic_ids = set(project.byid[document])
        self.group_members = {}
        self.original_groups = {}
        self.group_edges = {}
        self.remap = {}
        self.parts = {}
        self._review_groups(project, review['groups'], {row['end_id'] for row in spec['attachments']})

        before_edges, before_links = _footprint(self.edges_before, self.links_before, self.remap)
        expected_links = _distinct([_pair(row) for row in review['expected_exclusion_links']], 'original exclusion link')
        need(expected_links == before_links, 'Provide the complete original reciprocal Exclusion Link closure')
        for source, target in before_links:
            need(_safety_id(self.edges_before[source]) != _safety_id(self.edges_before[target]),
                 'An original reviewed Exclusion Link already points into the same Safety Element')
            _check_cycle(self.links_before, source)
        self.before_exclusion_links = sorted(before_links)
        self.footprint_before = before_edges
        self.retired_links = _distinct([_pair(row) for row in review.get('retire_internal_exclusion_links', ())],
                                        'retired internal exclusion link')
        moved = _distinct([(row['old_source_edge_id'], row['old_target_edge_id'])
                           for row in spec['moved_exclusions']], 'moved exclusion link')
        internal = {(source, target) for source, target in before_links if self.element_id(source) == self.element_id(target)}
        need(self.retired_links <= internal and self.retired_links.isdisjoint(moved) and
             internal <= self.retired_links | moved,
             'Every now-internal exclusion needs an explicit retirement or a reviewed movement of its Edge Link')
        self.links_after_retirement = {source: target for source, target in self.links_before.items()
                                       if (source, target) not in self.retired_links}

        self.movements_expected = _selected_movements(project, original_movements, review)
        self.movements_before = _affected_movements(project, original_movements, document, before_edges)
        need(self.movements_before <= self.movements_expected,
             'The Safety Element merge review omits an affected existing movement or Overlap dependency')
        self.overlaps_before = _overlap_conflicts(project, original_movements)

        self.occupation_before = _occupation(project)
        self.occupation_expected = _distinct([(row['document'], row['name']) for row in review['expected_occupation_groups']],
                                              'affected occupation group')
        for row in review['expected_occupation_groups']:
            matches = [record for record in self.occupation_before.get(row['document'], ())
                       if record['name'] == row['name']]
            need(len(matches) == 1 and matches[0]['edge_ids'] == row['expected_edge_ids'],
                 'The exact ordered Edge IDs of a reviewed occupation group differ')
        self.occupation_groups_before = _occupation_scope(self.occupation_before, document, self.edges_before, before_edges)
        need(self.occupation_groups_before <= self.occupation_expected,
             'Review all original occupation groups observing the resource and exclusion closure')

    def _review_groups(self, project, groups, attachment_ids):
        need(groups, 'Review at least one existing Safety Element merge group')
        document = self.document
        original_member_ids = set()
        edge_groups = defaultdict(list)
        for edge_id, edge in self.edges_before.items():
            edge_groups[_safety_id(edge)].append(edge_id)
        counts = incoming_counts(project.roots[document])
        merged_edges = set()
        for group in groups:
            retained = group['retained_element_id']
            rows = group['elements']
            identifiers = [row['element_id'] for row in rows]
            need(len(identifiers) >= 2 and identifiers[0] == retained and set(identifiers).isdisjoint(self.remap),
                 'List the retained Safety Element first, with distinct original groups selected once')
            elements = _selected_elements(project, document, identifiers)
            self.parts[retained] = elements
            self.original_groups[retained] = []
            self.group_members[retained] = []
            self.group_edges[retained] = set()
            for row, (element, members) in zip(rows, elements, strict=True):
                element_id = row['element_id']
                ends = [model_id(end) for end in members]
                edge_ids = sorted(edge_groups[element_id])
                need(counts[id(element.contents[7].value)] == 1
                     and ends == row['expected_end_ids'] and edge_ids == row['expected_edge_ids']
                     and attachment_ids.intersection(ends),
                     'Review all original member Ends and Edges of every selected resource, with one attachment at least')
                for end in members:
                    peer = project.model(project.related(project.key(end)))
                    need(writer.kind(end) == writer.kind(peer) == 'OTEndModel',
                         'An existing Safety Element merge cannot include a connector boundary')
                need(original_member_ids.isdisjoint(ends), 'An original member End is observed in more than one merge group')
                original_member_ids.update(ends)
                self.original_groups[retained].append({'element_id': element_id,
                                                       'end_ids': ends, 'edge_ids': edge_ids})
                merged_edges.update(edge_ids)
                self.remap[element_id] = retained
                self.group_members[retained].extend(ends)
                self.group_edges[retained].update(edge_ids)
        _guard_measuring_instruments(project, document, original_member_ids, merged_edges)

    def element_id(self, edge_id):
        original = _safety_id(self.edges_before[edge_id])
        return self.remap.get(original, original)

    def stage(self, project):
        if self.retired_links:
            touched = {number for pair in self.retired_links for number in pair}
            _write_links(self.edges_before, self.links_after_retirement, touched)
        retired = []
        for groups in self.parts.values():
            target = groups[0][0]
            _set_element_members(target, [member for _, members in groups for member in members])
            retired.extend(element for element, _ in groups[1:])
        _replace_models(project, self.document, [obj for obj in project.models[self.document] if obj not in retired])

    def remapped_movement_manifest(self, original):
        result = {}
        for key, (nodes, references, profiles) in original.items():
            geometry = []
            for profile, length in profiles:
                revised = (*profile[:-1], self._remap_key(profile[-1]))
                if geometry and revised == geometry[-1][0]:
                    _, prior = geometry.pop()
                    length += prior
                geometry.append((revised, length))
            result[key] = nodes, references, geometry
        return result

    def _remap_key(self, key):
        document, number = key
        return document, self.remap.get(number, number) if document == self.document else number

    def _membership(self, project):
        by_id = project.byid[self.document]
        policies = {}
        for survivor in self.group_members:
            element = by_id.get(survivor)
            need(writer.kind(element) == 'OTElement', 'An approved retained Safety Element is absent')
            policies[survivor] = [model_id(end) for end in path_functions.mutable_array(element.contents[7].value)]
        obsolete = {old for old, retained in self.remap.items() if old != retained}
        need(obsolete.isdisjoint(by_id), 'A retired original Safety Element survived')
        return policies

    def verify_staged(self, loaded, new_ends, new_edges):
        memberships = self._membership(loaded)
        edges = _edges(loaded, self.document)
        staged_members = {}
        for survivor, members in memberships.items():
            previous = [end for end in members if end in self.original_graphic_ids]
            additions = set(members) - self.original_graphic_ids
            actual_edges = {number for number, edge in edges.items() if _safety_id(edge) == survivor}
            need(previous == self.group_members[survivor] and additions <= new_ends and
                 actual_edges - new_edges == self.group_edges[survivor],
                 'The staged merge changed an original Safety Element member, original Edge or unrelated End')
            staged_members[survivor] = (members, actual_edges)
        need(_links(edges) == self.links_after_retirement,
             'An unselected reciprocal link changed during the resource merge')
        return staged_members

    def verify_final(self, final, movements, staged_members, new_links, moved_links, retirement, occupation_rebindings):
        document = self.document
        edges = _edges(final, document)
        expected_links = {**self.links_after_retirement, **new_links}
        for row in moved_links:
            source, target = row['old_source_edge_id'], row['old_target_edge_id']
            need(expected_links.get(source) == target, 'An original moved exclusion no longer matches the review')
            del expected_links[source]
        for row in moved_links:
            expected_links[row['new_source_edge_id']] = row['new_target_edge_id']
        final_links = _links(edges)
        need(final_links == expected_links, 'A reciprocal exclusion outside the reviewed move or retirement changed')

        retired_ends = {number for row in retirement if row['document'] == document for number in row['removed_end_ids']}
        retired_edges = {number for row in retirement if row['document'] == document for number in row['removed_edge_ids']}
        expected = {resource: [end for end in members if end not in retired_ends]
                    for resource, (members, _) in staged_members.items()}
        final_groups = defaultdict(set)
        for number, edge in edges.items():
            final_groups[_safety_id(edge)].add(number)
        need(self._membership(final) == expected and all(final_groups[resource] == prior - retired_edges
             for resource, (_, prior) in staged_members.items()),
             'Final cold read changed a retained Safety Element outside explicit original-End and Edge retirements')

        final_edges, closure_links = _footprint(edges, final_links, self.group_members)
        for source, target in closure_links:
            _check_cycle(final_links, source)
            target_resource = _safety_id(edges[target])
            need(_safety_id(edges[source]) != target_resource, 'A final Exclusion Link reserves its own Safety Element')
            _check_movements(final, document, movements, source, target_resource)
        overlaps = _overlap_conflicts(final, movements)
        need(overlaps.keys() == self.overlaps_before.keys(),
             'The resource merge changed which native Routes have an Overlap')
        for key, collisions in overlaps.items():
            known = {self._remap_key(old) for old in self.overlaps_before[key]}
            need(collisions <= known, 'The merge introduces a new shared Route/Overlap locking resource')

        final_movements = _affected_movements(final, movements, document, final_edges)
        need(self.movements_before | final_movements == self.movements_expected,
             'Review the exact union of original and final affected movement dependencies')
        _verify_occupation(final, self.occupation_before, occupation_rebindings)
        saved_occupation = _occupation(final)
        final_occupation = _occupation_scope(saved_occupation, document, edges, final_edges)
        need(self.occupation_groups_before | final_occupation == self.occupation_expected,
             'Review the exact union of original and final occupation group dependencies')
        occupation_receipts = []
        for sheet, name in sorted(self.occupation_expected):
            before, = [row for row in self.occupation_before[sheet] if row['name'] == name]
            after, = [row for row in saved_occupation[sheet] if row['name'] == name]
            occupation_receipts.append({'document': sheet, 'name': name, 'before_edge_ids': before['edge_ids'],
                                        'after_edge_ids': after['edge_ids']})
        return {
            'merged_groups': [{'retained_element_id': number,
                               'original_resources': self.original_groups[number],
                               'before_end_ids': self.group_members[number], 'after_end_ids': members,
                               'before_edge_ids': sorted(self.group_edges[number]),
                               'after_edge_ids': sorted(final_groups[number])}
                              for number, members in expected.items()],
            'affected_edge_ids_before': sorted(self.footprint_before),
            'affected_edge_ids_after': sorted(final_edges),
            'original_exclusion_links': self.before_exclusion_links,
            'retired_internal_exclusion_links': sorted(self.retired_links),
            'final_exclusion_links': sorted(closure_links),
            'affected_movements': [_movement_label(final, key) for key in sorted(self.movements_expected)],
            'affected_occupation_groups': occupation_receipts,
        }

