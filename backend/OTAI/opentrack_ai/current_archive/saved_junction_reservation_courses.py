"""Freeze the audited stock Course choices around synchronized Route edits."""

from collections import defaultdict

from . import catalogs, writer
from .catalog_batch_reuse.course_batch import course_record
from .itinerary_lifecycle_tools import _course_bindings
from .multi_document.core import need
from .route_edit_tools import _route_shape
from .saved_junction_reroute import _route_edge_keys
from .saved_local_junction_reroute import _compose_leaf, _continuations
from .saved_terminal_overlap import _edge_locking_resources, overlap_reference


def itinerary_route_sequences(project, movements):
    paths = {
        key: tuple(_compose_leaf(project, movements, 'route', document, ref) for document, ref in references)
        for key, (_, references, _) in movements.items() if key[0] == 'path'
    }
    itineraries = {}
    for itinerary, (_, references, _) in movements.items():
        if itinerary[0] != 'itinerary':
            continue
        ordered = []
        for document, reference in references:
            key = _compose_leaf(project, movements, 'path', document, reference)
            ordered.extend(paths.get(key, (key,)))
        itineraries[itinerary] = tuple(ordered)
    return paths, itineraries


def _route_ref(key):
    _, owner, (name, array_id, start_id) = key
    return {'document': owner[0], 'name': name, 'array_id': array_id, 'start_id': start_id}


def _course_state(course):
    record = course_record(course)
    fields = ('enabled', 'train', 'speed_type', 'course_type', 'spacing_mode_code', 'entering_speed_kmh',
              'acceleration_percent', 'delayed_acceleration_percent', 'additional_reservation_time_s',
              'additional_release_time_s')
    return {
        'course_record_sha256': writer.fingerprint(course),
        'saved_course_behavior': {field: record[field] for field in fields},
        'ordered_choice_names': record['itineraries'],
    }


def _shared_alternative_prefix(project, movements, itineraries, options, actual, active, planned):
    selections = [itineraries[key] for key in options]
    chains = defaultdict(set)
    for itinerary, keys in actual:
        chains[itinerary].add(keys)
    first, first_chains = selections[0], chains[options[0]]
    need(first_chains and all(chains[key] == first_chains for key in options),
         'Every saved Course choice must contain the same complete affected reservation chains')

    for selection in selections:
        need(all(key[0] == 'route' for key in selection) and len(selection) == len(set(selection)),
             'Shared-prefix Course alternatives require ordinary unrepeated Route occurrences')
    in_chains = {key for chain in first_chains for key in chain}
    need(all(active.intersection(selection) <= in_chains for selection in selections),
         'Every edited receiving Route in a Course alternative must lie in its approved shared reservation chain')
    offsets = {key: index for index, key in enumerate(first)}
    last = max(offsets[chain[-1]] for chain in first_chains)
    guard_index = last + 1
    need(len(first) > guard_index, 'Keep a common ordinary Route after the last affected synchronized chain')
    retained = first[:guard_index + 1]
    guard = retained[-1]
    _, owner, identity = guard
    route = project.owned(owner, 'OTRoute', identity)
    need(not (route.contents[_route_shape(route)].value & 1)
         and all(keys[:len(retained)] == retained for keys in selections),
         'Every saved Course choice must retain the identical Route prefix and its next unflagged Route')

    starts = [movements[key][0][0] for key in retained]
    need(len(starts) == len(set(starts)), 'The shared Course prefix has an ambiguous repeated Route beginning')
    guard_end = movements[guard][0][-1]
    need(guard_end not in starts, 'The first common Route beyond the edited chain must have a new ending End')
    prefix_ends = {end for key in retained for end in movements[key][0]} - {guard_end}
    for selection in selections:
        outside = selection[len(retained):]
        need(not any(prefix_ends.intersection(movements[key][0]) for key in outside)
             and all(guard_end not in movements[key][0][1:] for key in outside),
             'An alternative suffix returns to an End inside the approved shared Route prefix')
        if planned is not None:
            need(all(key in active or planned[key] == movements[key] for key in selection),
                 'Retain the other saved Routes of each reviewed Course alternative')

    return {
        'shared_route_prefix': [_route_ref(key) for key in retained],
        'first_common_route_after_chain': _route_ref(guard),
        'ordered_synchronized_chains': [[_route_ref(key) for key in chain]
                                        for chain in sorted(first_chains, key=lambda keys: offsets[keys[0]])],
        'alternative_suffixes': [[_route_ref(key) for key in selection[len(retained):]] for selection in selections],
    }


def _joined_ends(movements, routes):
    if not routes:
        return []
    return [movements[routes[0]][0][0], *(end for route in routes for end in movements[route][0][1:])]


def _endpoint(reference):
    return reference['document'], reference['end_id']


def _shared_chain_tail(first, second):
    length = 0
    for left, right in zip(reversed(first), reversed(second)):
        if left != right:
            break
        length += 1
    return first[len(first) - length:]


def _primary_flags(project, key):
    _, owner, identity = key
    route = project.owned(owner, 'OTRoute', identity)
    return route.contents[_route_shape(route)].value


def _branch_footprint(project, movements, routes, continuations):
    for key in routes:
        _, owner, identity = key
        pair = continuations.get(key)
        owners = (owner,) if pair is None else (owner, pair[1])
        need(all(overlap_reference(project.owned(fragment, 'OTRoute', identity)) == ('', -1) for fragment in owners),
             'An alternative-specific branch with a named Overlap needs separate review')
    edges = [edge for key in routes for edge in _route_edge_keys(project, movements[key])]
    reserved, excluded = _edge_locking_resources(project, edges)
    return edges, reserved, excluded


def _branch_at_chain_head(project, movements, itineraries, options, actual, active, planned, spec):
    need(len(options) == 2, 'The same-start reservation-branch review requires exactly two saved Course choices')
    fork, rejoin = _endpoint(spec['fork']), _endpoint(spec['rejoin'])
    need(fork != rejoin, 'The reservation fork and rejoin must be different native directional Ends')
    selections = [itineraries[itinerary] for itinerary in options]
    chains = []
    for option, selection in zip(options, selections, strict=True):
        candidates = [routes for itinerary, routes in actual if itinerary == option]
        need(len(candidates) == 1 and all(key[0] == 'route' for key in selection)
             and len(selection) == len(set(selection)),
             'Select two complete ordinary choices with one affected synchronized chain each')
        chains.append(candidates[0])
    first, second = chains
    tail = _shared_chain_tail(first, second)
    need(tail and len(tail) < min(len(first), len(second)) and active.intersection(tail),
         'Both distinct chain heads must reach the same edited receiving Route in their common tail')
    branches = [chain[:-len(tail)] for chain in chains]
    need(set(branches[0]).isdisjoint(branches[1]),
         'The two alternate heads may rejoin only at the exact shared chain tail')
    offsets = [selection.index(chain[0]) for selection, chain in zip(selections, chains, strict=True)]
    approach = selections[0][:offsets[0]]
    need(selections[1][:offsets[1]] == approach,
         'Keep the same ordered ordinary approach to both same-start reservation heads')
    guard_indices = [offset + len(chain) for offset, chain in zip(offsets, chains, strict=True)]
    need(all(len(selection) > index for selection, index in zip(selections, guard_indices, strict=True)),
         'Keep the same ordinary Route immediately after both synchronized chains')
    guard = selections[0][guard_indices[0]]
    need(selections[1][guard_indices[1]] == guard and not (_primary_flags(project, guard) & 1)
         and all(not (_primary_flags(project, chain[0]) & 1)
                 and all(_primary_flags(project, key) & 1 for key in chain[1:]) for chain in chains),
         'Both alternative heads must start distinct native reservation groups with a common unflagged next Route')
    need(movements[tail[0]][0][0] == rejoin,
         'Both paths must rejoin at the exact first End of the shared synchronized tail')

    common = set(_joined_ends(movements, approach)) | set(_joined_ends(movements, (*tail, guard)))
    walks = [_joined_ends(movements, routes) for routes in branches]
    for walk in walks:
        need(walk[0] == fork and walk[-1] == rejoin and len(walk) == len(set(walk))
             and common.isdisjoint(walk[1:-1]),
             'Each alternate walk must run from the exact fork to the rejoin without entering the common Routes early')
    need(set(walks[0][1:-1]).isdisjoint(walks[1][1:-1]),
         'The alternate walks expose an additional possible inter-branch change')
    guard_end = movements[guard][0][-1]
    protected = (common | set(walks[0]) | set(walks[1])) - {guard_end}
    suffixes = []
    for selection, guard_index in zip(selections, guard_indices, strict=True):
        bound_walk = _joined_ends(movements, selection[:guard_index + 1])
        suffix = selection[guard_index + 1:]
        need(len(bound_walk) == len(set(bound_walk))
             and not any(protected.intersection(movements[key][0]) or guard_end in movements[key][0][1:]
                         for key in suffix),
             'A saved Route repeats a native change boundary inside or after the approved fork')
        need(active.intersection(selection) <= set(tail),
             'For the same-start branch review, edits must stay within the common synchronized tail')
        if planned is not None:
            need(all(key in active or planned[key] == movements[key] for key in selection),
                 'Retain the separate alternate branches and all other saved Routes of these Course choices')
        suffixes.append(suffix)

    continuations = _continuations(project)
    footprints = [_branch_footprint(project, movements, routes, continuations) for routes in branches]
    first_edges, first_safety, first_excluded = footprints[0]
    second_edges, second_safety, second_excluded = footprints[1]
    common_safety = first_safety & second_safety
    boundary_safety = set()
    for left, right in ((first_edges[:1], second_edges[:1]), (first_edges[-1:], second_edges[-1:])):
        left_elements, _ = _edge_locking_resources(project, left)
        right_elements, _ = _edge_locking_resources(project, right)
        boundary_safety.update(left_elements & right_elements)
    need(set(first_edges).isdisjoint(second_edges) and common_safety <= boundary_safety,
         'The alternate branches may share original start or end Safety Elements, with independent physical Edges')

    chosen = []
    for index, (option, chain, routes, walk, footprint) in enumerate(
            zip(options, chains, branches, walks, footprints, strict=True)):
        edges, safety, excluded = footprint
        chosen.append({
            'itinerary': {'document': option[1][0], 'name': option[2][0]},
            'dest_index': index, 'chain_head_route_index': offsets[index],
            'ordered_synchronized_chain': [_route_ref(key) for key in chain],
            'retained_branch_routes': [_route_ref(key) for key in routes],
            'retained_branch_end_walk': walk, 'retained_branch_edge_walk': edges,
            'retained_branch_safety_elements': sorted(safety), 'retained_branch_exclusions': sorted(excluded),
        })
    return {
        'branch_at_chain_head': {
            'fork': spec['fork'], 'rejoin': spec['rejoin'],
            'ordered_choices': chosen,
            'nominal_head_changes': [{'from_dest_index': i, 'from_route_index': offsets[i],
                                      'to_dest_index': j, 'to_route_index': offsets[j]} for i, j in ((0, 1), (1, 0))],
            'retained_common_approach': [_route_ref(key) for key in approach],
            'shared_chain_tail': [_route_ref(key) for key in tail],
            'shared_branch_safety_elements': sorted(common_safety),
            'first_branch_with_second_exclusion': sorted(first_safety & second_excluded),
            'second_branch_with_first_exclusion': sorted(second_safety & first_excluded),
        },
        'first_common_route_after_chain': _route_ref(guard),
        'alternative_suffixes': [[_route_ref(key) for key in suffix] for suffix in suffixes],
    }


def review_reservation_courses(project, movements, data, affected_names, actual, active, reviews, *, planned=None):
    need(data is not None, 'Review the complete run-bound CourseFile for synchronized receiving Routes')
    names = {key[2][0]: key for key in movements if key[0] == 'itinerary'}
    approved = {row['course_id']: row for row in reviews}
    need(len(approved) == len(reviews), 'Review each affected multi-Itinerary Course once')
    itinerary_sequences = itinerary_route_sequences(project, movements)[1] if approved else {}
    bindings = _course_bindings(writer.load_next_compatible(data)[0])
    by_itinerary = defaultdict(list)
    alternatives = []
    for course_id, (course, _, choice_objects) in sorted(bindings.items()):
        choices = [catalogs.text(value) for value in choice_objects]
        need(set(choices) <= names.keys(), f'Course {course_id} references a missing native Itinerary')
        if not affected_names.intersection(choices):
            continue
        for name in set(choices).intersection(affected_names):
            by_itinerary[name].append(course_id)
        if len(choices) == 1:
            continue
        need(course_id in approved and len(choices) == len(set(choices)),
             f'Review the distinct ordered native Itinerary alternatives of Course {course_id}')
        options = [names[name] for name in choices]
        exact = [{'document': key[1][0], 'name': key[2][0]} for key in options]
        request = approved[course_id]
        need(request['ordered_itineraries'] == exact,
             f'The approved Course {course_id} Itinerary order or worksheet differs')
        branch = request.get('branch_at_chain_head')
        if branch is None:
            scope = _shared_alternative_prefix(project, movements, itinerary_sequences, options, actual, active, planned)
        else:
            scope = _branch_at_chain_head(project, movements, itinerary_sequences, options, actual, active, planned, branch)
        alternatives.append({
            'course_id': course_id,
            'stored_choice_order': [{'position': i, **row} for i, row in enumerate(exact, start=1)],
            **_course_state(course), **scope, 'native_switching_verified': False,
        })
    need({row['course_id'] for row in alternatives} == approved.keys(),
         'Review exactly the affected multi-Itinerary Courses and their complete approved shared prefixes')
    return {'by_itinerary': {name: by_itinerary[name] for name in sorted(affected_names)},
            'alternatives': alternatives}


def verify_published_course_alternatives(source, candidate, alternatives):
    original = _course_bindings(writer.load_next_compatible(source)[0])
    cold = _course_bindings(writer.load_next_compatible(candidate)[0])
    need(tuple(original) == tuple(cold)
         and all(writer.fingerprint(row[0]) == writer.fingerprint(cold[course_id][0])
                 for course_id, row in original.items()),
         'The final CourseFile changed its stored Courses while publishing the reviewed junction edit')
    for reviewed in alternatives:
        state = _course_state(cold[reviewed['course_id']][0])
        need(all(value == reviewed[field] for field, value in state.items()),
             'The final CourseFile changed a reviewed Course choice, stored priority or behavior')
