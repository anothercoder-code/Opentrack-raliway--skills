"""Review a scoped receiving-fragment edit on an otherwise unchanged Route continuation."""

from . import path_functions
from .multi_document.core import need
from .saved_junction_overlap_rebind import prepare_retained_terminal_overlap, verify_retained_terminal_overlap
from .saved_junction_reroute import _identity
from .saved_local_junction_reroute import _continuations
from .saved_track_replacement import _protection_manifest


def _end_key(row):
    return row['document'], row['end_id']


def _snapshot(project, owner, identity, by_document):
    if owner[0] not in by_document:
        by_document[owner[0]] = _protection_manifest(project, owner[0])
    route = project.owned(owner, 'OTRoute', identity)
    return {
        'owner': owner, 'saved_route': path_functions.info(route),
        'ends': [project.key(end) for end in path_functions.mutable_array(route.contents[0].value)],
        'continuation_index': route.contents[5].values[4],
        'protection': by_document[owner[0]][owner, 'OTRoute', identity],
    }


def _pair_retained(project, primary_ends, pair):
    sender, receiver = pair
    need(project.related(primary_ends[-1]) == sender and project.block_end(sender) == receiver
         and project.block_end(receiver) == sender,
         'The receiving-only edit must retain the exact reciprocal connector pair')


def prepare_receiving_route(original, working, before, continuations, document, spec, crossing_routes, protection):
    reference = spec['route']
    key = _identity('route', reference['document'], reference)
    _, owner, identity = key
    pair = _end_key(spec['source_connector']), _end_key(spec['fragment_owner'])
    need(key in before and key not in crossing_routes and continuations.get(key) == pair
         and pair[0][0] == owner[0] and pair[1][0] == document and owner[0] != document,
         'Select the original receiving fragment and connector pair of a different exact continued primary Route')
    primary = _snapshot(original, owner, identity, protection)
    receiving = _snapshot(original, pair[1], identity, protection)
    need(receiving['ends'] == [(document, number) for number in spec['expected_receiving_end_ids']]
         and primary['continuation_index'] == len(primary['ends']) and receiving['continuation_index'] == -1
         and before[key][0] == [*primary['ends'], *receiving['ends']],
         'The original receiving fragment, continuation index or composed walk differs from the review')
    chain_reviews = spec.get('synchronized_chains', ())
    primary_review = spec.get('retained_named_overlap')
    archive_review = spec.get('retained_receiving_archive_overlap')
    need(not chain_reviews or (primary_review is None and archive_review is None),
         'Supply a synchronized Overlap in the exact chain review')
    for fragment, reviewed_overlap in ((primary, primary_review), (receiving, archive_review)):
        stored_overlap = fragment['protection']['overlap']
        deferred_chain_review = fragment is primary and bool(chain_reviews)
        need((stored_overlap == ('', -1) and reviewed_overlap is None)
             or (bool(stored_overlap[0]) and (reviewed_overlap is not None or deferred_chain_review)),
             'Review the named Overlap in its actual original primary or receiving archive slot')
    need(primary_review is None or archive_review is None, 'Review only one stored Overlap on this Route')
    _pair_retained(working, primary['ends'], pair)
    overlap_review = primary_review if archive_review is None else archive_review
    retained_overlap = (prepare_retained_terminal_overlap(original, before, key, overlap_review,
                                                           receiving_archive=archive_review is not None)
                        if overlap_review is not None else None)
    return key, {
        'route': reference, 'pair': pair, 'primary': primary, 'receiving': receiving,
        'retained_overlap': retained_overlap, 'synchronized_chains': chain_reviews,
    }


def plan_receiving_routes(project, expected, choices, reviewed):
    for key, row in reviewed.items():
        first = row['primary']['ends']
        chain = expected[key][0]
        right = chain[len(first):]
        receiver = row['pair'][1]
        need(chain[:len(first)] == first and right and all(end[0] == receiver[0] for end in right)
             and right != row['receiving']['ends'] and right[-1] == row['receiving']['ends'][-1],
             'Rewrite only the reviewed receiving fragment and retain the complete primary End sequence')
        _pair_retained(project, first, row['pair'])
        overlap = row['retained_overlap']
        if overlap is not None:
            need(expected[overlap['shunting']] == overlap['movement'],
                 'This receiving-only edit must preserve the complete original Overlap movement')
        row.update(expected_receiving_ends=right, alignment_indices=sorted(choices[key]))


def verify_receiving_routes(project, expected, reviewed):
    if not reviewed:
        return []
    continuations = _continuations(project)
    protection = {}
    verified = []
    for key, row in reviewed.items():
        _, owner, identity = key
        pair = row['pair']
        need(continuations.get(key) == pair, 'The saved receiving connector owner changed after reload')
        primary = _snapshot(project, owner, identity, protection)
        receiving = _snapshot(project, pair[1], identity, protection)
        expected_info = {**row['receiving']['saved_route'], 'persisted_object_count': len(row['expected_receiving_ends'])}
        anchor_fields = {'release_group_end_ids', 'slow_speed_zone_end_ids', 'slow_speed_zone_fragment_end_ids'}
        previous_protection = row['receiving']['protection']
        need(all(receiving['protection'][field] == value for field, value in previous_protection.items()
                 if field not in anchor_fields),
             'Cold read changed a receiving Route protection field outside the approved anchor changes')
        need(primary == row['primary'] and receiving['saved_route'] == expected_info
             and receiving['continuation_index'] == row['receiving']['continuation_index'] == -1
             and receiving['ends'] == row['expected_receiving_ends']
             and expected[key][0] == [*primary['ends'], *receiving['ends']],
             'Cold read changed the original primary or did not compose exactly the reviewed receiving Route')
        _pair_retained(project, primary['ends'], pair)
        receipt = {
            'route': row['route'], 'connector_pair': pair, 'alignment_indices': row['alignment_indices'],
            'primary_preserved': primary, 'receiving_before': row['receiving'], 'receiving_after': receiving,
        }
        overlap = row['retained_overlap']
        if overlap is not None:
            field = 'retained_receiving_archive_overlap' if overlap['receiving_archive'] else 'retained_named_overlap'
            receipt[field] = verify_retained_terminal_overlap(project, expected, overlap)
        verified.append(receipt)
    return verified
