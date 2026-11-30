"""Attach a reviewed topology-only throat sheet by exact reciprocal ports."""

from collections import Counter
from pathlib import PurePosixPath

from pydantic import Field, StrictBool

from .current_archive import catalogs, route_factory, writer
from .current_archive.bundle_tools import Source
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.multi_document_tools import Inventory, Member, MultiDocumentTools, Name
from .current_archive.prepare_contract import preflight
from .current_archive.prepare_contract.auxiliary import records
from .current_archive.project_candidate_publication import project_target, publish_candidate
from .current_archive.project_workflow.relocation import relocate_project
from .current_archive.saved_geometry import _movement_manifest, project_from, replace_connectors, selected
from .current_archive.tools import Input, PathText, sha
from .errors import APIError
from .native_execution import reset_copied_actuals
from .native_throat_graft import GraphicID


class ThroatPort(Input):
    free_end_id: GraphicID
    related_end_id: GraphicID
    approach_edge_id: GraphicID


class ExistingThroatPort(ThroatPort):
    document: Name


class CrossWorksheetThroatPortPair(Input):
    existing: ExistingThroatPort
    throat: ThroatPort


class AttachCrossWorksheetThroat(Input):
    source_project: Inventory
    throat_archive: Source
    throat_member: Member
    attachments: list[CrossWorksheetThroatPortPair] = Field(min_length=1, max_length=8)
    target_directory: PathText
    preview_only: StrictBool = True


def require(condition, message):
    if not condition:
        raise APIError('CROSS_WORKSHEET_THROAT_REJECTED', message)


def append_infrastructure_declaration(raw, path):
    existing = records(raw)
    last = max(index for index, (key, _, _) in enumerate(existing) if key == 'Infrastructure Document')
    newline = '\r\n' if existing[last][2].endswith(b'\r\n') else '\n'
    parts = [line for _, _, line in existing]
    parts.insert(last + 1, f'Infrastructure Document#{path}#{newline}'.encode('ascii'))
    updated = b''.join(parts)
    records(updated)
    return updated


def verify_topology_only(project, document):
    models = project.models[document]
    counts = Counter(writer.kind(model) for model in models)
    require(counts['OTEdgeModel'] > 0 and set(counts) <= {'OTEndModel', 'OTEdgeModel', 'OTElement'},
            'The new throat must be a standalone topology-only sheet with saved track Edges')
    require(not route_factory.wrapper(project.roots[document].contents[12].value, 'OTOccInfoList'),
            'The throat sheet cannot carry occupation-group definitions')
    return dict(counts)


def checked_port(project, document, port, used_ends):
    outward = (document, port.free_end_id)
    inward = (document, port.related_end_id)
    free = selected(project, *outward, 'OTEndModel')
    related = selected(project, *inward, 'OTEndModel')
    approach = selected(project, document, port.approach_edge_id, 'OTEdgeModel')
    require(project.related(outward) == inward and project.related(inward) == outward
            and related.contents[9].value is approach and related.contents[10].value is None,
            f'Port {outward!r} no longer has the exact related End and single inward approach Edge')
    require(outward not in used_ends and inward not in used_ends,
            f'Port {outward!r} is used by a saved movement')
    require(related.contents[20].value == 1 and all(related.contents[slot].value is None for slot in (11, 12, 13))
            and writer.elements(free.contents[7].value.contents[7].value) == [free],
            f'Port {outward!r} needs a plain inward End and a singleton outward Safety Element')
    return outward, inward


def connector_selector(key):
    document, end_id = key
    return {'document': document, 'end_id': end_id}


def verify_saved_ports(project, pairs, original_fingerprints, original_movements):
    require(_movement_manifest(project) == original_movements,
            'Adding the throat changed existing movement identities, references, distance or physics')
    for (outward, inward), (remote_outward, remote_inward) in pairs:
        require(project.block_end(outward) == remote_outward and project.block_end(remote_outward) == outward
                and project.actual_related(inward) == remote_inward and project.actual_related(remote_inward) == inward,
                'Readback did not reconstruct the exact reciprocal cross-worksheet connection')
    # Remove the connector-specific tails from the decoded proof graph only.
    # A whole-document comparison then checks every previously stored object.
    for pair in pairs:
        for outward, _ in pair:
            model = project.model(outward)
            model.clazz = model.clazz.superclass
            model.contents = model.contents[:24]
    require({name: writer.fingerprint(root) for name, root in project.roots.items()} == original_fingerprints,
            'A stored worksheet object changed outside the reviewed connector fields')


class CrossWorksheetThroatTools(MultiDocumentTools):
    def attach(self, args):
        self.member(args.target_directory)
        target = project_target(self, args)
        source = self.load_project(args.source_project, minimum_documents=1)
        require(source['root'] == source['base'].as_posix(), 'Select the actual original project execution root')
        require(not (target.is_relative_to(source['base']) or source['base'].is_relative_to(target)),
                'Put the fresh target outside the complete source project inventory')
        require(not target.exists() and not target.is_symlink(), 'Choose a fresh target directory')

        self.member(args.throat_archive.path)
        throat = self.path(args.throat_archive.path)
        member = self.member(args.throat_member)
        require(throat.suffix == '.opentrack' and PurePosixPath(member).name == throat.name,
                'The added member must preserve the reviewed throat worksheet basename and extension')
        require(member.casefold() not in {name.casefold() for name in source['files']}
                and throat.stem.casefold() not in {name.casefold() for name in source['documents']},
                'The throat member or document basename collides with the source project')
        throat_bytes = self.secure_bytes(throat)
        require(sha(throat_bytes) == args.throat_archive.sha256, 'The selected throat archive SHA-256 differs')

        document = throat.stem
        documents = {**source['documents'], document: throat_bytes}
        paths = {**source['document_paths'], document: f'{source["root"]}/{member}'}
        dest = source['roles']['dest']
        existing = self.project(source, EditableItineraryProject)
        movements = _movement_manifest(existing)
        used = {end for nodes, _, _ in movements.values() for end in nodes}
        editable = project_from(documents, paths, source['files'][dest])
        throat_counts = verify_topology_only(editable, document)
        require(_movement_manifest(editable) == movements,
                'The added sheet must not carry Route, Path, Itinerary or Shunting definitions')
        require(not any(editable.owners[id(route)][0] == document for route in editable.routes),
                'The throat sheet cannot carry saved Route fragments')
        fingerprints = {name: writer.fingerprint(root) for name, root in editable.roots.items()}
        pairs = []
        for pair in args.attachments:
            require(pair.existing.document in source['documents'], 'An existing port must be in a run-bound worksheet')
            local = checked_port(editable, pair.existing.document, pair.existing, used)
            remote = checked_port(editable, document, pair.throat, used)
            pairs.append((local, remote))
        links = [{'a': connector_selector(local[0]), 'b': connector_selector(remote[0])}
                 for local, remote in pairs]
        affected, _ = replace_connectors(editable, {'unlink': [], 'link': links})
        changed_documents = {name: writer.dump_verified(editable.roots[name], editable.versions[name])
                             for name in sorted(affected)}

        run = args.source_project.run_file
        document_members = {**source['document_members'], document: member}
        original_members = {name: source['files'][name] for name in source['selected']}
        assembled = {**original_members, member: throat_bytes}
        assembled.update({document_members[name]: raw for name, raw in changed_documents.items()})
        assembled[run] = append_infrastructure_declaration(assembled[run], paths[document])
        members, relocation = relocate_project(
            assembled, source_root=source['root'], target_root=target.as_posix(), run_file=run,
            expected_hashes={name: sha(raw) for name, raw in assembled.items()}, project_type=EditableItineraryProject,
        )
        reread = project_from(
            {name: members[filename] for name, filename in document_members.items()},
            {name: (target / filename).as_posix() for name, filename in document_members.items()},
            members[dest],
        )
        verify_saved_ports(reread, pairs, fingerprints, movements)
        preserved_catalogs = {role: filename for role, filename in source['roles'].items() if role != 'dest'}
        require(all(members[filename] == original_members[filename] for filename in preserved_catalogs.values()),
                'A Course, Timetable, Train, Depot or Station catalog changed')

        scheduled_preflight = None
        courses = writer.load_next_compatible(members[source['roles']['courses']])[0]
        if catalogs.course_items(courses):
            timetable = source['roles']['timetable']
            transient, _ = reset_copied_actuals(members[timetable])
            prefix = target.as_posix() + '/'

            def read_bound(path):
                require(path.startswith(prefix), 'A run dependency is outside the attached candidate')
                name = path[len(prefix):]
                return transient if name == timetable else members[name]

            checked = preflight.check(members[run], read_bound)
            require(checked['passed_static_subset'], f'New throat is incompatible with selected-run inputs: {checked["errors"]}')
            scheduled_preflight = True

        def recheck_inputs():
            self.recheck(source)
            require(self.secure_bytes(throat) == throat_bytes, 'The reviewed throat archive changed during preparation')

        result = {
            'state': 'prepared', 'preview_only': args.preview_only, 'saved': False,
            'target_directory': target.as_posix(), 'run_file': run,
            'added_document': {'name': document, 'member': member, 'source_sha256': sha(throat_bytes),
                               'candidate_sha256': sha(members[member]), 'model_counts': throat_counts},
            'attachments': [row.model_dump(mode='json') for row in args.attachments],
            'reciprocal_connector_pairs': links,
            'changed_worksheet_members': sorted(document_members[name] for name in affected),
            'retained_movement_count': len(movements),
            'existing_saved_movements_and_references_preserved': True,
            'worksheet_objects_preserved_outside_connector_fields': True,
            'unchanged_catalogs': preserved_catalogs,
            'destination_catalog_owner_paths_relocated': relocation['path_changes']['dest_owner_paths'],
            'member_sha256': relocation['output_sha256'],
            'scheduled_saved_data_preflight_passed': scheduled_preflight,
            'native_gui_observation': 'not_run', 'native_simulation': 'not_run',
        }
        if args.preview_only:
            recheck_inputs()
            return result
        return publish_candidate(self, target, members, result, recheck_inputs)


def tool_definitions(root):
    return [(
        'opentrack_attach_cross_worksheet_throat',
        'Preview or publish one SHA-bound standalone topology-only throat worksheet into a fresh selected-run project '
        'through exact unused reciprocal ports. Existing movements and traffic catalogs remain preserved. No native launch.',
        AttachCrossWorksheetThroat, CrossWorksheetThroatTools(root).attach, False, False,
    )]
