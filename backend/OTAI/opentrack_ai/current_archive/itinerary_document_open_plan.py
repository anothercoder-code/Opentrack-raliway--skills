"""Freeze a live Inspector selection's worksheet closure from reviewed typedstreams."""

import json
from pathlib import PureWindowsPath
from typing import Annotated

from pydantic import Field, StrictBool, StrictStr

from ..errors import APIError
from . import path_functions, route_factory
from .bundle_tools import Source
from .itinerary_edit_tools import bound_dest_catalog, run_infrastructure_paths
from .movement_edits import _movement_project
from .multi_document.core import ref
from .multi_document.operations import exact_reference
from .multi_document_tools import Ref
from .next_tools import NextFunctions
from .operation_tools import I32, Name
from .tools import Input, PathText, sha


Hash = Annotated[StrictStr, Field(pattern=r'^[0-9a-f]{64}$')]
MAX_BRIDGE_PATHS = 1024
MAX_BRIDGE_DOCUMENTS = 64
MAX_BRIDGE_REQUEST = 240 * 1024
require = route_factory.require


class InspectorOwnerDocument(Input):
    path: PathText
    sha256: Hash
    already_open: StrictBool
    collision: StrictStr | None


class InspectorSelection(Input):
    selection_sha256: Hash
    itinerary_name: Name
    start_end_id: I32
    owner_document: InspectorOwnerDocument
    path_references: Annotated[list[Ref], Field(min_length=1, max_length=MAX_BRIDGE_PATHS)]


class PlanItineraryDocumentOpen(Input):
    project_run: Source
    documents: Annotated[dict[Name, Source], Field(min_length=1, max_length=100)]
    dest_catalog: Source
    selection: InspectorSelection


def movement_chain_sha(nodes):
    return sha(json.dumps(nodes, ensure_ascii=False, separators=(',', ':'), allow_nan=False).encode('utf-8'))


def local_shunting_open_row(document, path, nodes):
    bodies = path_functions.mutable_array(path.contents[0].value)
    require(len(bodies) == 1, 'Expected one native Shunting body in the automatic Path')
    body, = bodies
    require(2 <= len(nodes) <= 100000 and all(label == document for label, _ in nodes)
            and body.contents[5].values[4] == -1,
            'Automatic Shunting open plans cover one local body without a cross-document continuation')
    return {'document': document, **ref(body), 'kind': 'shunting', 'documents': [document],
            'end_chain_sha256': movement_chain_sha(nodes)}


def worksheet_open_plan(project, selected, members):
    name = selected['itinerary_name']
    matches = [dest for dest in project.dests if path_functions.string(dest.contents[1].value) == name]
    require(len(matches) == 1, 'The selected original row must match one saved Itinerary exactly')
    dest, = matches
    owner = project.owners[id(dest)][0]
    target = selected['owner_document']
    require(target['collision'] is None
            and PureWindowsPath(members[owner]['path']) == PureWindowsPath(target['path'])
            and members[owner]['sha256'] == target['sha256'],
            'The selected original row owner differs from the run-bound worksheet and SHA')
    saved = path_functions.info(dest)['saved_references']
    require(saved == selected['path_references'] and saved[0]['start_id'] == selected['start_end_id'],
            'The live Inspector Path identities differ from the saved Itinerary in this project')

    ordered_documents = dict.fromkeys([owner])
    path_rows = []
    ordinary_paths = {id(path) for path in project.paths_objects}
    for path_ref in saved:
        document, path_id = exact_reference(path_ref)
        path = project.itinerary_path((document, path_id[2]), path_id)
        ordered_documents[document] = None
        nodes, refs = project.path_view(path)
        if id(path) not in ordinary_paths:
            path_rows.append({**path_ref, 'routes': [local_shunting_open_row(document, path, nodes)]})
            continue
        require(0 < len(refs) <= MAX_BRIDGE_PATHS, 'The saved Path exceeds the bounded native Route count')
        routes = []
        for route_doc, route_ref in refs:
            route = project.owned((route_doc, route_ref['start_id']), 'OTRoute',
                                  (route_ref['name'], route_ref['array_id'], route_ref['start_id']))
            nodes = project.route_view(route)
            span = list(dict.fromkeys(label for label, _ in nodes))
            require(1 <= len(span) <= 2 and span[0] == route_doc and len(nodes) <= 100000,
                    'Expected one local Route or one exact cross-document Route continuation')
            ordered_documents.update(dict.fromkeys(span))
            routes.append({'document': route_doc, **route_ref, 'documents': span,
                           'end_chain_sha256': movement_chain_sha(nodes)})
        path_rows.append({**path_ref, 'routes': routes})

    require(len(ordered_documents) <= MAX_BRIDGE_DOCUMENTS, 'The worksheet closure exceeds the original bridge limit')
    return {'members': [members[label] for label in ordered_documents], 'paths': path_rows}


class ItineraryDocumentOpenPlanTools(NextFunctions):
    def plan(self, args):
        inputs = {name: self.checked(spec) for name, spec in args.documents.items()}
        catalog_path, catalog, _, _ = self.checked(args.dest_catalog)
        run, run_blob, check_scope, scope = self.checked_document_list(args, inputs)
        bound_dest_catalog(self, run, run_blob, catalog_path)
        documents = {name: item[1] for name, item in inputs.items()}
        members = {name: {'document': name, 'path': str(item[0]), 'sha256': sha(item[1])}
                   for name, item in inputs.items()}
        try:
            project = _movement_project(documents, run_infrastructure_paths(run_blob), catalog)
            plan = worksheet_open_plan(project, args.selection.model_dump(), members)
            params = {'action': 'open_all', 'selection_sha256': args.selection.selection_sha256, 'plan': plan}
            require(len(json.dumps(params, ensure_ascii=True).encode('utf-8')) <= MAX_BRIDGE_REQUEST,
                    'The closure exceeds the bounded native bridge request length')
        except (ValueError, KeyError, TypeError, IndexError, OverflowError) as error:
            raise APIError('ITINERARY_DOCUMENT_PLAN', str(error)[:450]) from error

        inputs_to_verify = {run: run_blob, catalog_path: catalog, **{row[0]: row[1] for row in inputs.values()}}
        for path, data in inputs_to_verify.items():
            if self.secure_bytes(path) != data:
                raise APIError('SOURCE_CHANGED', 'An Itinerary open-plan input changed during review')
        check_scope()
        return {'native_action_params': params, 'document_scope': scope,
                'route_count': sum('kind' not in row for path in plan['paths'] for row in path['routes']),
                'shunting_count': sum(row.get('kind') == 'shunting'
                                      for path in plan['paths'] for row in path['routes']),
                'archive_closure_verified': True, 'native_selection_recheck_required': True,
                'native_application_started': False}


def tool_definitions(root):
    return [('opentrack_plan_native_itinerary_document_open',
             'Freeze the ordered worksheet closure, ordinary Routes and local automatic Shunting Paths for one original Inspector selection. '
             'Re-read the live selection in the owned native bridge before opening any member.',
             PlanItineraryDocumentOpen, ItineraryDocumentOpenPlanTools(root).plan)]
