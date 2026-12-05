"""Freeze ordinary stock reserve-with-previous chains around receiving-only edits."""

from itertools import combinations

from . import path_functions
from .multi_document.core import need
from .route_edit_tools import _route_shape
from .saved_junction_reservation_courses import itinerary_route_sequences, review_reservation_courses
from .saved_junction_overlap_rebind import (
    _review_no_reentry, prepare_retained_terminal_overlap, verify_retained_terminal_overlap,
)
from .saved_junction_reroute import _identity, _route_edge_keys
from .saved_junction_safety_merge import _synchronized_routes
from .saved_local_junction_reroute import _continuations
from .saved_terminal_overlap import _edge_locking_resources
from .saved_track_replacement import _protection_manifest
from .tools import sha


def _route_ref(key):
    _, owner, (name, array_id, start_id) = key
    return {'document': owner[0], 'name': name, 'array_id': array_id, 'start_id': start_id}


def _itinerary_key(key):
    return key[1][0], key[2][0]


def _itinerary_ref(key):
    return dict(zip(('document', 'name'), _itinerary_key(key), strict=True))


def _ordinary_chains(project, movements, selected):
    paths, itineraries = itinerary_route_sequences(project, movements)
    flags, chains, affected_names = {}, set(), set()
    for key in movements:
        if key[0] == 'route':
            _, owner, identity = key
            primary = project.owned(owner, 'OTRoute', identity)
            flags[key] = primary.contents[_route_shape(primary)].value

    for itinerary, ordered in itineraries.items():
        if not selected.intersection(ordered):
            continue
        affected_names.add(_itinerary_key(itinerary)[1])
        groups = []
        for key in ordered:
            if not (flags.get(key, 0) & 1) or not groups:
                groups.append([])
            groups[-1].append(key)
        for group in groups:
            if not selected.intersection(group):
                continue
            head = group[0]
            need(not (flags.get(head, 0) & 1),
                 'An affected reserve-with-previous Route lacks its ordinary head in an exact saved Itinerary')
            if len(group) < 2:
                continue
            need(all(key[0] == 'route' for key in group) and len(group) == len(set(group)),
                 'Shunting heads or repeated Routes require a separate native reservation-chain review')
            chain = itinerary, tuple(group)
            need(chain not in chains, 'Repeated identical reservation-chain occurrences require a separate review')
            chains.add(chain)

    path_links = {
        (first, following) for ordered in paths.values() for first, following in zip(ordered, ordered[1:])
        if (first in selected or following in selected) and flags[following] & 1
    }
    return chains, path_links, affected_names


def _fragment_state(project, owner, identity, by_document):
    if owner[0] not in by_document:
        by_document[owner[0]] = _protection_manifest(project, owner[0])
    protection = by_document[owner[0]][owner, 'OTRoute', identity]
    route = project.owned(owner, 'OTRoute', identity)
    ends = [project.key(end) for end in path_functions.mutable_array(route.contents[0].value)]
    return {'owner': owner, 'ends': ends, 'protection': protection,
            'route_info': path_functions.info(route), 'continuation_index': route.contents[5].values[4]}


def _release_groups(fragments, walk):
    positions = {end: index for index, end in enumerate(walk)}
    groups = []
    for fragment in fragments:
        owner_document = fragment['owner'][0]
        ends = set(fragment['ends'])
        keys = [(owner_document, number) for number in fragment['protection']['release_group_end_ids']]
        need(all(key in ends for key in keys), 'A release group must anchor to its exact saved Route fragment')
        groups.extend(keys)
    order = [positions[key] for key in groups]
    need(len(positions) == len(walk) and order == sorted(set(order)),
         'Review release-group order along each simple expanded Route; repeated or reversed anchors are outside this scope')
    return groups


def _chain_state(project, movements, chains):
    states, members, protection = {}, {}, {}
    continuations = _continuations(project)
    for chain in chains:
        itinerary, routes = chain
        for key in routes:
            if key in members:
                continue
            _, owner, identity = key
            walk = movements[key][0]
            departure = project.model(project.actual_related(walk[-1]))
            need(all(edge is None or edge.contents[9].values[5] == 1
                     for edge in (departure.contents[9].value, departure.contents[10].value)),
                 'An implicit terminal Slip requires its own reservation protection review')
            pair = continuations.get(key)
            fragments = [_fragment_state(project, owner, identity, protection)]
            if pair is not None:
                fragments.append(_fragment_state(project, pair[1], identity, protection))
            need(walk == [end for row in fragments for end in row['ends']],
                 'A synchronized Route must compose exactly its saved primary and optional receiving End sequences')
            edges = _route_edge_keys(project, movements[key])
            resources, exclusions = _edge_locking_resources(project, edges)
            members[key] = {
                'route': _route_ref(key), 'connector_pair': pair, 'fragments': fragments,
                'entry_exit_ends': (walk[0], walk[-1]), 'release_group_end_keys': _release_groups(fragments, walk),
                'edges': edges, 'safety_elements': sorted(resources), 'excluded_safety_elements': sorted(exclusions),
            }
        rows = [members[key] for key in routes]
        need(all(first['entry_exit_ends'][1] == following['entry_exit_ends'][0]
                 for first, following in zip(rows, rows[1:])),
             'The ordinary native reservation chain must keep exact consecutive Route boundaries')
        relations = [
            (sorted(set(first['edges']).intersection(second['edges'])),
             sorted(set(first['safety_elements']).intersection(second['safety_elements'])),
             sorted(set(first['safety_elements']).intersection(second['excluded_safety_elements'])),
             sorted(set(first['excluded_safety_elements']).intersection(second['safety_elements'])))
            for first, second in combinations(rows, 2)
        ]
        states[chain] = {'itinerary': _itinerary_ref(itinerary), 'members': rows, 'shared_resources': relations}
    return states


def _review_chain_overlap_slots(routes, state, approved):
    for key, member in zip(routes, state['members'], strict=True):
        primary, *receiver = member['fragments']
        stored = primary['protection']['overlap']
        need((bool(stored[0]) if key in approved else stored == ('', -1))
             and all(row['protection']['overlap'] == ('', -1) for row in receiver),
             'Review each exact original primary Overlap on its approved chain member; receiving archive or other slots are separate')


def _review_chain_overlap_footprint(project, movements, routes, state, carrier, protection):
    shunting = protection['shunting']
    overlap_nodes = movements[shunting][0]
    walk = [movements[routes[0]][0][0], *(end for key in routes for end in movements[key][0][1:])]
    _review_no_reentry(project, walk, overlap_nodes)
    edges = _route_edge_keys(project, movements[shunting])
    reserved, excluded = _edge_locking_resources(project, edges)
    footprint = {'protected_edge_keys': edges, 'safety_elements': sorted(reserved),
                 'excluded_safety_elements': sorted(excluded)}
    next_index = routes.index(carrier) + 1
    for index, member in enumerate(state['members']):
        shared = reserved.intersection(member['safety_elements'])
        allowed = set()
        if index == next_index:
            departure = project.model(project.actual_related(overlap_nodes[0]))
            boundary = project.key(departure.contents[7].value)
            first_protection, _ = _edge_locking_resources(project, edges[:1])
            first_following, _ = _edge_locking_resources(project, member['edges'][:1])
            allowed = {boundary}.intersection(first_protection, first_following)
            footprint['shared_following_departure_safety_elements'] = sorted(shared)
        need(shared <= allowed and set(edges).isdisjoint(member['edges'])
             and excluded.isdisjoint(member['safety_elements'])
             and (reserved | excluded).isdisjoint(member['excluded_safety_elements']),
             'An Overlap shares unreviewed Edges, Safety Elements or exclusion resources with its reservation chain')
    return footprint


def _review_distinct_overlap_resources(values):
    for first, second in combinations(values, 2):
        first_elements = set(first['safety_elements']) | set(first['excluded_safety_elements'])
        second_elements = set(second['safety_elements']) | set(second['excluded_safety_elements'])
        need(first_elements.isdisjoint(second_elements)
             and set(first['protected_edge_keys']).isdisjoint(second['protected_edge_keys']),
             'Separate named Overlaps on one reservation chain must keep distinct Edges and Safety and exclusion resources')


def _chain_overlap_reviews(chain, request, approved):
    routes = chain[1]
    declared = {}
    tail = request.get('retained_tail_overlap')
    if tail is not None:
        declared[routes[-1]] = tail
    for review in request.get('retained_precheck_overlaps', ()):
        bindings = review['route_bindings']
        need(len(bindings) == 1, 'Select one exact primary Route owner for a middle Overlap')
        ref = bindings[0]['route']
        key = _identity('route', ref['document'], ref)
        need(key in routes[1:-1] and key not in declared,
             'Review each middle Overlap once on an exact interior member of this chain')
        declared[key] = review
    if declared:
        records = approved.setdefault(chain, {})
        for key, review in declared.items():
            need(records.setdefault(key, review) == review,
                 'Use the same original Overlap review wherever the reservation chain is selected')


def _prepare_chain_overlaps(project, before, planned, states, approved):
    carrier_roles = {}
    for (_, routes), records in approved.items():
        for key in records:
            is_tail = key == routes[-1]
            need(carrier_roles.setdefault(key, is_tail) == is_tail,
                 'A named Overlap that changes role between saved chains needs a separate review')
    if carrier_roles:
        carriers = set(carrier_roles)
        carrier_chains, carrier_links, _ = _ordinary_chains(project, before, carriers)
        links = {(first, following) for _, routes in approved for first, following in zip(routes, routes[1:])}
        need(carrier_links <= links
             and all(carriers.intersection(chain[1]) <= approved.get(chain, {}).keys() for chain in carrier_chains),
             'Review every synchronized occurrence and saved Path neighbor of each fixed Overlap carrier')

    result = {}
    for chain, state in states.items():
        routes = chain[1]
        reviews = approved.get(chain, {})
        _review_chain_overlap_slots(routes, state, reviews)
        audited = {}
        for carrier, review in reviews.items():
            protection = prepare_retained_terminal_overlap(
                project, before, carrier, review, synchronized_carrier=carrier,
            )
            need(protection['before']['saved_shunting_state']['protection']['overlap'] == ('', -1)
                 and planned[protection['shunting']] == protection['movement'],
                 'Keep the original one-hop Overlap walk unchanged in the synchronized reservation chain')
            footprint = _review_chain_overlap_footprint(project, before, routes, state, carrier, protection)
            audited[carrier] = protection, footprint
        _review_distinct_overlap_resources(footprint for _, footprint in audited.values())
        if audited:
            result[chain] = audited
    return result


def _verify_chain_overlaps(project, movements, routes, state, reviewed):
    _review_chain_overlap_slots(routes, state, reviewed)
    result, footprints = {}, []
    tail = routes[-1]
    for carrier, (protection, before_footprint) in reviewed.items():
        footprint = _review_chain_overlap_footprint(project, movements, routes, state, carrier, protection)
        need(footprint == before_footprint, 'Cold read changed the synchronized Overlap resource footprint')
        footprints.append(footprint)
        role, footprint_field = (('synchronized_primary_tail_overlap', 'chain_locking_footprint') if carrier == tail
                                 else ('synchronized_primary_reservation_precheck_overlap', 'chain_precheck_footprint'))
        result[carrier] = {**verify_retained_terminal_overlap(project, movements, protection),
                           footprint_field: footprint, 'stock_reference_role': role}
    _review_distinct_overlap_resources(footprints)
    receipt = {'retained_tail_overlap': result[tail]} if tail in result else {}
    middle = [
        {'carrier_route': _route_ref(carrier), 'chain_member_index': index, **result[carrier]}
        for index, carrier in enumerate(routes[1:-1], start=1) if carrier in result
    ]
    if middle:
        receipt['retained_precheck_overlaps'] = middle
    return receipt


def prepare_reservation_chains(project, before, planned, receiving, courses, course_reviews=()):
    synchronized = _synchronized_routes(project, before)
    requests = {key: row['synchronized_chains'] for key, row in receiving.items()}
    active = {key for key, reviews in requests.items() if reviews}
    for key, row in receiving.items():
        flag = any(part['protection']['route_flags'] & 1 for part in (row['primary'], row['receiving']))
        need(key in active or (not flag and not synchronized.get(key)),
             'Review every exact synchronized reservation-chain occurrence before editing its receiving fragment')
    if not active:
        need(not course_reviews, 'Course alternatives require an exact synchronized receiving Route review')
        return None

    actual, path_links, affected_names = _ordinary_chains(project, before, active)
    itinerary_keys = {_itinerary_key(key): key for key in before if key[0] == 'itinerary'}
    approved_overlaps = {}
    for key in active:
        approved = set()
        for request in requests[key]:
            reference = request['itinerary']
            itinerary = itinerary_keys.get((reference['document'], reference['name']))
            ordered = tuple(_identity('route', row['document'], row) for row in request['routes'])
            chain = itinerary, ordered
            need(chain in actual and key in ordered and chain not in approved,
                 'Pick each full existing ordered reservation chain through this exact receiving Route once')
            approved.add(chain)
            _chain_overlap_reviews(chain, request, approved_overlaps)
        need(approved == {chain for chain in actual if key in chain[1]},
             'Review the complete chain in every affected saved Itinerary before editing the receiving Route')
    ordered_links = {
        (first, following) for _, ordered in actual for first, following in zip(ordered, ordered[1:])
    }
    need(path_links <= ordered_links, 'A saved Path exposes an additional unreviewed ordered reservation link')

    selected_courses = review_reservation_courses(project, before, courses, affected_names, actual, active,
                                                  course_reviews, planned=planned)
    for _, routes in actual:
        need(all(key in active or planned[key] == before[key] for key in routes),
             'Other members must stay unchanged, or be independently reviewed as edited receiving fragments in the same chain')

    states = _chain_state(project, before, sorted(actual))
    overlaps = _prepare_chain_overlaps(project, before, planned, states, approved_overlaps)
    return {'active': active, 'states': states, 'overlaps': overlaps,
            'path_links': path_links, 'courses': selected_courses, 'course_sha256': sha(courses),
            'course_reviews': course_reviews}


def verify_reservation_chains(project, movements, plan, courses):
    if plan is None:
        return []
    source = plan['states']
    found, path_links, affected_names = _ordinary_chains(project, movements, plan['active'])
    need(found == source.keys() and path_links == plan['path_links'] and sha(courses) == plan['course_sha256']
         and review_reservation_courses(project, movements, courses, affected_names, found, plan['active'],
                                        plan['course_reviews']) == plan['courses'],
         'Cold read changed the approved native reservation-chain inventory or saved Course selection')
    checked = _chain_state(project, movements, found)
    verified = []
    for chain, previous in source.items():
        final = checked[chain]
        need(final['shared_resources'] == previous['shared_resources'],
             'The edit changes shared Edges, Safety Elements or mutual exclusion links inside the reservation chain')
        for key, left, right in zip(chain[1], previous['members'], final['members'], strict=True):
            if key not in plan['active']:
                need(left == right, 'An unedited reservation-chain member changed its walk, protection or lock footprint')
                continue
            need(left['connector_pair'] == right['connector_pair']
                 and left['entry_exit_ends'] == right['entry_exit_ends']
                 and len(left['release_group_end_keys']) == len(right['release_group_end_keys']),
                 'An edited receiving Route changes its exact joined boundary or the ordered release-group count')
        overlap_receipt = _verify_chain_overlaps(project, movements, chain[1], final, plan['overlaps'].get(chain, {}))
        verified.append({
            'itinerary': final['itinerary'], 'course_ids': plan['courses']['by_itinerary'][chain[0][2][0]],
            'course_catalog_sha256': plan['course_sha256'],
            'ordered_members': [
                {'role': 'head' if index == 0 else 'reserve_with_previous', 'receiving_rewritten': key in plan['active'],
                 'before': old, 'after': new}
                for index, (key, old, new) in enumerate(zip(chain[1], previous['members'], final['members'], strict=True))
            ],
            'shared_resource_footprint': final['shared_resources'], 'native_dispatch_verified': False,
            **overlap_receipt,
        })
    return verified
