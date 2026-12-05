"""Finite project relocation, worksheet rename, and line-chain generation."""
from typing import Any
from .tools import PathText,sha
from .bundle_tools import Source
from .multi_document_tools import Inventory,MultiDocumentTools,Name
from .project_candidate_publication import ProjectSave, project_target, publish_candidate, require_external_target
from ..errors import APIError

class RelocateProjectPreview(ProjectSave):
    source_project:Inventory
    target_execution_root:PathText

class RenameWorksheet(ProjectSave):
    source_project: Inventory
    old_document: Name
    new_document: Name


class GenerateLineProjectPreview(ProjectSave):
    source_project:Inventory
    header_document:Name
    shape_archive:Source
    spec:dict[str,Any]

class ProjectWorkflowTools(MultiDocumentTools):
    @staticmethod
    def output_manifest(members):
        if type(members) is not dict or not members:raise APIError('PREVIEW_MANIFEST','Nonempty output member map required')
        result={}
        for name,blob in members.items():
            MultiDocumentTools.member(name)
            if type(blob) is not bytes:raise APIError('PREVIEW_MANIFEST','Output member must be bytes')
            result[name]={'sha256':sha(blob),'bytes':len(blob)}
        return result
    def relocate(self,args):
        target=project_target(self,args,args.target_execution_root)
        require_external_target(target,self.path(args.source_project.project_directory))
        from .project_workflow.relocation import relocate_project
        state=self.load_project(args.source_project);self.project(state)
        selected={n:state['files'][n]for n in state['selected']}
        try:
            members,receipt=relocate_project(selected,source_root=state['root'],target_root=args.target_execution_root,run_file=args.source_project.run_file,expected_hashes={n:sha(b)for n,b in selected.items()})
        except (ValueError,TypeError,KeyError,IndexError,OverflowError)as exc:
            raise APIError('RELOCATION_INVALID','Outside the verified selected-run relocation domain',str(exc)[:500])from exc
        manifest=self.output_manifest(members)
        if type(receipt) is not dict or receipt.get('source_sha256')!={n:sha(b)for n,b in selected.items()} or receipt.get('output_sha256')!={n:row['sha256']for n,row in manifest.items()}:
            raise APIError('PREVIEW_MANIFEST','Relocation receipt does not match actual source and output bytes')
        self.recheck(state)
        result={'tool':'opentrack_preview_relocated_project','preview_only':args.preview_only,'saved':False,'native_runtime_ready':False,'publication_review_pending':True,'source_bindings':args.source_project.model_dump(),'selected_source_members':sorted(selected),'unselected_source_members_not_migrated':sorted(set(state['files'])-set(selected)),'output_files':manifest,'receipt':receipt,'scope':'Selected run and its explicit dependency closure only, not every run or unrelated source-directory file. No native execution.'}
        if args.preview_only:
            return result
        return publish_candidate(self,target,members,result,lambda: self.recheck(state))
    def rename_worksheet(self, args):
        from .itinerary_edit_tools import EditableItineraryProject
        from .project_workflow.relocation import relocate_project
        from .project_workflow.worksheet_rename import rename_worksheet

        target = project_target(self, args)
        require_external_target(target, self.path(args.source_project.project_directory))
        state = self.load_project(args.source_project, minimum_documents=1)
        run_member = args.source_project.run_file
        try:
            self.project(state, EditableItineraryProject)
            candidate, receipt = rename_worksheet(state, run_member=run_member, old_document=args.old_document,
                                                  new_document=args.new_document)
            self.project(candidate, EditableItineraryProject)
            members = candidate['files']
            if target is not None:
                members, relocation = relocate_project(
                    members, source_root=state['root'], target_root=target.as_posix(), run_file=run_member,
                    expected_hashes={name: sha(blob) for name, blob in members.items()},
                    project_type=EditableItineraryProject,
                )
                receipt['relocation'] = relocation
        except (ValueError, TypeError, IndexError, KeyError, OverflowError) as exc:
            raise APIError('WORKSHEET_RENAME', str(exc)[:700]) from exc

        self.recheck(state)
        result = {'tool': 'opentrack_rename_native_worksheet', 'preview_only': args.preview_only, 'saved': False,
                  'source': self.source_receipt(args, state), 'output_files': self.output_manifest(members),
                  'reference_closure_verified': True, 'receipt': receipt}
        if args.preview_only:
            return result
        return publish_candidate(self, target, members, result, lambda: self.recheck(state))

    def generate_line(self,args):
        target=project_target(self,args,args.spec.get('execution_root'))
        require_external_target(target,self.path(args.source_project.project_directory))
        from .project_workflow.network import generate_network
        state=self.load_project(args.source_project);self.project(state)
        if args.header_document not in state['documents']:raise APIError('HEADER_DOCUMENT','Selected header document absent')
        path=self.path(args.shape_archive.path);shapes=self.secure_bytes(path)
        if sha(shapes)!=args.shape_archive.sha256:raise APIError('SOURCE_CHANGED','Shape source differs from binding')
        templates={k:state['files'][state['roles'][k]]for k in ('depot','trains','courses','timetable')}
        try:members,receipt=generate_network(state['documents'][args.header_document],shapes,templates,args.spec)
        except (ValueError,TypeError,KeyError,IndexError,OverflowError)as exc:
            raise APIError('NETWORK_INVALID','Outside the verified one-station-per-document line-chain domain',str(exc)[:500])from exc
        manifest=self.output_manifest(members)
        expected_sources={'header':sha(state['documents'][args.header_document]),'shapes':sha(shapes),**{k:sha(b)for k,b in templates.items()}}
        if type(receipt) is not dict or receipt.get('sources_sha256')!=expected_sources or receipt.get('members')!=manifest:
            raise APIError('PREVIEW_MANIFEST','Network receipt does not match actual source and output bytes')
        def recheck():
            self.recheck(state)
            if self.secure_bytes(path)!=shapes:
                raise APIError('SOURCE_CHANGED','Shape source changed during preparation or publication')
        recheck()
        result={'tool':'opentrack_preview_multistation_line_project','preview_only':args.preview_only,'saved':False,'native_runtime_ready':False,'publication_review_pending':True,'source_bindings':args.source_project.model_dump(),'shape_binding':args.shape_archive.model_dump(),'output_files':manifest,'receipt':receipt,'scope':'Line chain only; not a three-by-three grid, branching junction, stopping-area or operating-service implementation.'}
        if args.preview_only:
            return result
        return publish_candidate(self,target,members,result,recheck)

def tool_definitions(root):
    service=ProjectWorkflowTools(root)
    return [
        ('opentrack_rename_native_worksheet',
         'Rename one selected native worksheet basename and rebind run, connector, movement, destination and Incident '
         'references. Complete SHA-bound project inventory with before and after closure checks. '
         'Preview or publish a fresh selected-run project.',
         RenameWorksheet, service.rename_worksheet, False, False),
        ('opentrack_preview_relocated_project','Preview or publish a fresh selected-run project relocation on Windows. Explicit source tree hashes and final execution root required; only known run, diagram and archive path fields are rebound. Never starts OpenTrack.',RelocateProjectPreview,service.relocate,False,False),
        ('opentrack_preview_multistation_line_project','Preview or publish a fresh one-station-per-document line chain on Windows using SHA-bound donors. Empty traffic catalogs; no stopping-region or native running claim.',GenerateLineProjectPreview,service.generate_line,False,False),
    ]
