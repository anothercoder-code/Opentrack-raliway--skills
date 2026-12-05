"""Bind affected stored route-rule references before a reviewed vertex cut."""

from collections import defaultdict

from . import catalogs, path_functions, writer
from .bulk_route_retirement import _key, _movement_key
from .graph_references import incoming_counts
from .multi_document.core import layout, need


_RULE_ENCODINGS = {
    'OTRouteRuleSet': ('OTMutableArray', ['@', '@', '@']),
    'OTRouteExclusionRule': ('OTMutableArray', ['@', 'i']),
    'OTRouteExclusionCondition': (None, ['@', 'iiii', 'f']),
}


def _saved_rule_state(project):
    return {
        name: [obj for obj in writer.objects(root) if writer.kind(obj) in _RULE_ENCODINGS]
        for name, root in project.roots.items()
    }


def _saved_rule_fingerprints(state):
    return {name: sorted(writer.fingerprint(obj) for obj in objects)
            for name, objects in state.items() if objects}


def _rule_references(obj):
    kind = writer.kind(obj)
    parent, fields = _RULE_ENCODINGS[kind]
    chain = [(kind, 0), *([(parent, 0)] if parent else []), ('NSObject', 0)]
    layout(obj, chain, fields)
    if kind == 'OTRouteRuleSet':
        children = path_functions.mutable_array(obj.contents[0].value)
        need(all(writer.kind(row) == 'OTRouteExclusionRule' for row in children),
             'An unclassified object is inside a Route rule set')
        route_ids = obj.contents[1].value
        return path_functions.mutable_array(route_ids) if route_ids is not None else []
    if kind == 'OTRouteExclusionRule':
        children = path_functions.mutable_array(obj.contents[0].value)
        need(all(writer.kind(row) == 'OTRouteExclusionCondition' for row in children),
             'An unclassified object is inside a Route exclusion rule')
        return []
    value = obj.contents[0].value
    return [value] if value is not None else []



def _alias(key, mode):
    document, name, _, start = key
    return name if mode == 'route_name' else f'{document}-{start}-{name}'


def _primary_aliases(project):
    routes, aliases = {}, defaultdict(list)
    for route in project.routes:
        owner = project.owners[id(route)]
        if writer.kind(project.model(owner)) != 'OTEndModel':
            continue
        key = _movement_key(project, route)
        need(key not in routes, 'A saved main Route identity is ambiguous')
        routes[key] = route
        for mode in ('route_name', 'compound'):
            aliases[_alias(key, mode)].append((key, mode))
    return routes, aliases


def _rule_objects(objects):
    rows = []
    for index, obj in enumerate(objects):
        kind = writer.kind(obj)
        try:
            strings = _rule_references(obj)
            values = [catalogs.text(value) for value in strings]
        except (ValueError, TypeError, IndexError, AttributeError):
            rows.append((index, obj, kind, None, None))
        else:
            rows.append((index, obj, kind, strings, values))
    return rows


def _matching_aliases(aliases, identifier, mode):
    candidates = aliases.get(identifier, ())
    if mode is None:
        return candidates
    return [binding for binding in candidates if binding[1] == mode]


def _rule_id_mode(aliases, parsed, requested_mode):
    identifiers = {value for rows in parsed.values() for _, _, _, _, values in rows for value in values or ()}
    unclassified = any(values is None for rows in parsed.values() for _, _, _, _, values in rows)
    consistent = [mode for mode in ('route_name', 'compound')
                  if identifiers and not unclassified and
                  all(len(_matching_aliases(aliases, key, mode)) == 1 for key in identifiers)]
    if requested_mode is not None:
        need(requested_mode in ('route_name', 'compound'), 'Use an exact original OTD Route ID mode')
        need(requested_mode in consistent,
             'The selected original OTD Route ID mode cannot uniquely resolve every saved assignment and condition')
        selected, basis = requested_mode, 'explicit_mode_with_complete_saved_reference_closure'
    elif len(consistent) == 1:
        selected, basis = consistent[0], 'only_mode_with_complete_saved_reference_closure'
    else:
        selected, basis = None, 'per_reference_unambiguous_identity'
    return selected, {'route_id_mode': selected, 'mode_basis': basis, 'consistent_global_modes': consistent,
                      'distinct_saved_ids': len(identifiers)}


def _resolved_replacements(project, routes, retired, requests):
    selected, targets = {}, set()
    for request in requests:
        source, replacement = request['retired_route'], request['replacement_route']
        old, new = _key(source['document'], source), _key(replacement['document'], replacement)
        need(old in retired and old not in selected and new in routes and new not in retired and new not in targets,
             'Bind each affected retiring main Route once to a distinct retained main Route')
        old_walk, new_walk = project.route_view(routes[old]), project.route_view(routes[new])
        need((old_walk[0], old_walk[-1]) == (new_walk[0], new_walk[-1]),
             'A replacement rule target must retain both exact directed endpoints')
        selected[old] = new, replacement
        targets.add(new)
    return selected


def review_saved_rule_bindings(project, retired_refs, requests, *, shuntings_retired, requested_mode=None):
    state = _saved_rule_state(project)
    if not retired_refs and not shuntings_retired:
        need(not requests, 'There are no retiring movements for a stored rule review')
        return state, [], [], []
    if not any(state.values()):
        need(not requests, 'There are no stored Route rule references in this worksheet set')
        return state, [], [], []
    retired = {_key(row['document'], row) for row in retired_refs}
    routes, aliases = _primary_aliases(project)
    selected = _resolved_replacements(project, routes, retired, requests)
    parsed = {name: _rule_objects(objects) for name, objects in state.items() if objects}
    project_mode, mode_evidence = _rule_id_mode(aliases, parsed, requested_mode)
    blockers, summary, edits, used = [], [], [], set()
    for name, rows in parsed.items():
        root = project.roots[name]
        owners = incoming_counts(root) if selected else {}
        direct, unknown, reviewed, references = set(), [], 0, []
        for index, obj, kind, strings, values in rows:
            if values is None:
                unknown.append({'object_index': index, 'class': kind})
                continue
            reviewed += len(strings)
            replacements = list(strings)
            revised = list(values)
            for position, identifier in enumerate(values):
                matches = _matching_aliases(aliases, identifier, project_mode)
                retiring = [(key, mode) for key, mode in matches if key in retired]
                if not retiring:
                    continue
                row = {'object_index': index, 'class': kind, 'reference_index': position, 'route_id': identifier}
                references.append(row)
                if len(matches) != 1:
                    row['status'] = 'ambiguous_route_id'
                    row['candidate_main_routes'] = [
                        {'document': key[0], 'name': key[1], 'array_id': key[2], 'start_id': key[3], 'id_mode': mode}
                        for key, mode in matches
                    ]
                    direct.add(identifier)
                    continue
                (old, mode), = retiring
                if old not in selected:
                    row['status'] = 'requires_rebinding'
                    direct.add(identifier)
                    continue
                new, replacement = selected[old]
                replacement_id = _alias(new, mode)
                need(_matching_aliases(aliases, replacement_id, project_mode) == [(new, mode)],
                     'The replacement native rule Route ID is ambiguous')
                saved_reference = obj.contents[1].value if kind == 'OTRouteRuleSet' else obj
                need(owners[id(obj)] == 1 and owners[id(saved_reference)] == 1,
                     'A shared native rule object or assignment list cannot be rebound')
                revised[position] = replacement_id
                replacements[position] = path_functions.fresh_string(strings[position], replacement_id)
                row.update(status='rebound', route_id_mode=mode, replacement_route=replacement,
                           replacement_route_id=replacement_id)
                used.add(old)
            if revised != values:
                if kind == 'OTRouteRuleSet':
                    need(len(set(revised)) == len(revised),
                         'A rule set replacement would duplicate a native Route assignment')
                edits.append((root, obj, replacements))
        summary.append({'document': name, 'rule_objects': len(rows), 'route_ids_reviewed': reviewed,
                        'unchanged_route_rule_ids': not references and not unknown,
                        'affected_references': references, **mode_evidence})
        if direct or unknown:
            blockers.append({'reason': 'route_rules_need_review', 'document': name,
                             'retired_route_ids': sorted(direct), 'unclassified_objects': unknown})
    need(set(selected) == used, 'Each approved rule Route rebinding must resolve an affected stored reference')
    return state, summary, blockers, edits


def apply_saved_rule_rebindings(changes, original_rule_state, edits):
    for root, obj, replacements in edits:
        if writer.kind(obj) == 'OTRouteRuleSet':
            changes.contents(root, obj.contents[1].value, replacements)
        else:
            changes.group(root, obj.contents[0], replacements)
    return _saved_rule_fingerprints(original_rule_state)


def verify_saved_rule_rebindings(project, fingerprints):
    need(_saved_rule_fingerprints(_saved_rule_state(project)) == fingerprints,
         'Cold read changed a saved Route rule graph outside its exact reviewed references')
