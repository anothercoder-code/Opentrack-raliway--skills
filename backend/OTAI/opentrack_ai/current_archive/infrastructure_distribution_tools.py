"""Current named distribution/edge data operations; never execute simulations."""
from pathlib import Path
from typing import Annotated, Literal, Union
from pydantic import Field, StrictBool, StrictInt, StrictFloat, model_validator
from .tools import Input, PathText, sha
from .bundle_tools import Source
from .next_tools import NextFunctions, Save, Ordinal
from .operation_tools import Name, SignedI32
from ..errors import APIError
from ..json_safe import checked_json
from . import named_distributions as nd, edge_operations as edges, distribution_references as refs
from . import edge_speed_rows
Number=StrictInt|StrictFloat
Policy=Literal['native_setter','piecewise_linear_guard']
class InspectEdge(Input):
    source_path:PathText
    model_id:SignedI32
class EdgeChanges(Input):
    length_m: Number | None = None
    radius_m: Number | None = None
    gradient_per_mille: Number | None = None
    tunnel_type: Literal['none', 'single_smooth', 'double_smooth', 'single_rough', 'double_rough'] | None = None
    tunnel_factor: Number | None = None
    pilot_line: StrictBool | None = None
    rack_rail: StrictBool | None = None
    overlap_slip: StrictBool | None = None

    @model_validator(mode='after')
    def selected_changes(self):
        fields = self.model_fields_set
        if not fields or any(getattr(self, field) is None for field in fields):
            raise ValueError('Provide at least one explicit non-null Edge field')
        if {'tunnel_type', 'tunnel_factor'} <= fields:
            raise ValueError('Specify one tunnel preset or one factor')
        return self


class EditEdge(Save):
    source: Source
    model_id: SignedI32
    changes: EdgeChanges
class EdgeSpeedSelection(Input):
    edge_ids: Annotated[list[Ordinal], Field(min_length=1, max_length=10000)] | None = None
    whole_worksheet: StrictBool = False

    @model_validator(mode='after')
    def exactly_one_scope(self):
        if self.whole_worksheet == (self.edge_ids is not None):
            raise ValueError('Select edge_ids or whole_worksheet')
        return self


class InspectEdgeSpeedRows(EdgeSpeedSelection):
    source_path: PathText


class EditEdgeSpeedRows(Save, EdgeSpeedSelection):
    source: Source
    operation: Literal['copy', 'move']
    source_index: Ordinal
    destination_index: Ordinal


class InspectDistributions(Input):
    source_path:PathText
class Interval(Input):
    lower_s:Number
    upper_s:Number
    percentage:Number
Rows=Annotated[list[Interval],Field(max_length=10000)]
class Replace(Input):
    action:Literal['replace_intervals']
    name:Name
    rows:Rows
class Edit(Input):
    action:Literal['edit_interval']
    name:Name
    index:Ordinal
    changes:Annotated[dict[Literal['lower_s','upper_s','percentage'],Number],Field(min_length=1,max_length=3)]
class Insert(Input):
    action:Literal['insert_interval']
    name:Name
    index:Ordinal
    interval:Interval
class Delete(Input):
    action:Literal['delete_interval']
    name:Name
    index:Ordinal
class New(Input):
    action:Literal['new']
    template_name:Name|None=None
    new_name:Name
    current_class:Literal['OTDistribution:1']
    intervals:Rows|None=None
class Copy(Input):
    action:Literal['copy']
    template_name:Name
    new_name:Name
    current_class:Literal['OTDistribution:1']
class Rename(Input):
    action:Literal['rename']
    name:Name
    new_name:Name
class Remove(Input):
    action:Literal['delete']
    name:Name
class DistributionSave(Save):
    source:Source
    policy:Policy
Action=Annotated[Union[Replace,Edit,Insert,Delete,New,Copy],Field(discriminator='action')]
class EditDistributions(Save):
    source:Source
    policy:Policy
    operation:Action
class AuditReferences(Input):
    project_run:Source
    catalogs:Annotated[dict[Literal['courses','timetable'],Source],Field(min_length=1,max_length=2)]
    name:Name|None=None
class LifecycleDistributions(DistributionSave):
    audit:AuditReferences
    operation:Annotated[Union[Rename,Remove],Field(discriminator='action')]

class InfrastructureDistributionFunctions(NextFunctions):
    @staticmethod
    def invoke(fn,*args,**kw):
        try:return fn(*args,**kw)
        except (ValueError,TypeError,IndexError,OverflowError) as exc:raise APIError('CURRENT_INFRASTRUCTURE_DISTRIBUTION',str(exc)[:500]) from exc
    def inspect_edge(self,args):
        _,blob,_,_=self.read(args.source_path)
        _, _, edge = self.invoke(edges.state, blob, args.model_id)
        values = edge.contents[9].values
        return checked_json({
            'source_path': args.source_path, 'source_sha256': sha(blob), 'model_id': args.model_id,
            'length_m': values[1], 'radius_m': edges.float_report(values[2]),
            'gradient_per_mille': edges.float_report(values[3]),
            **edges.track_attributes(edge),
            'native_application_started': False, 'physical_validity_checked': False,
        })
    def edit_edge(self,args):
        path,blob,_,_=self.checked(args.source)
        aliases = {'radius_m': 'radius_raw', 'gradient_per_mille': 'gradient_raw'}
        changes = {aliases.get(field, field): value
                   for field, value in args.changes.model_dump(exclude_unset=True).items()}
        output, report = self.invoke(edges.patch_edge_archive, blob, args.model_id, changes)
        report['typed_api_units']={'length_m':'metres','radius_m':'metres','gradient_per_mille':'per_mille'}
        report['unit_evidence']='current C getter/call chain and manual; nonzero gradient readonly corroboration'
        return self.finish(args,path,blob,output,report)
    def inspect_edge_speed_rows(self, args):
        _, blob, root, _ = self.read(args.source_path)
        return checked_json({
            'source_path': args.source_path, 'source_sha256': sha(blob),
            'edges': self.invoke(edge_speed_rows.inspect, root, args.edge_ids),
        })

    def edit_edge_speed_rows(self, args):
        path, blob, root, version = self.checked(args.source)
        output, report = self.invoke(edge_speed_rows.edit, blob, version, root, args.edge_ids,
                                     args.operation, args.source_index, args.destination_index)
        return self.finish(args, path, blob, output, report)

    def inspect_distributions(self,args):
        _,blob,root,_=self.read(args.source_path)
        return checked_json({'source_path':args.source_path,'source_sha256':sha(blob),'distributions':self.invoke(nd.details,root),'scope':'OTCourseList3 group3 OTDistribution1 only; unrelated records opaque, not whole-file current certification','named_business_function':'piecewise linear code1 only; names are not enum values','native_application_started':False})
    def edit_distributions(self,args):
        path,blob,_,_=self.checked(args.source)
        kw=args.operation.model_dump();action=kw.pop('action');kw['policy']=args.policy
        if action in ('insert_interval','delete_interval'):
            kw['action']='insert' if action=='insert_interval' else 'delete';action='change_interval_count'
        elif action in ('new','copy'):
            kw['mode']=action;action='create'
        if action=='create' and kw.get('intervals') is None:
            kw['policy']='piecewise_linear_guard'
        output,report=self.invoke(nd.transform,blob,action,**kw)
        report['scope']='current named distribution schema only; unrelated CourseList records preserved opaque'
        return self.finish(args,path,blob,output,report)
    def audit_references(self,args):
        rp=self.path(args.project_run.path);rb=self.secure_bytes(rp)
        if sha(rb)!=args.project_run.sha256:raise APIError('SOURCE_CHANGED','Run differs from inspected SHA')
        project=self.root.joinpath(*self.project_scope(rp))
        if rp.parent!=project or rp.suffix!='.run':raise APIError('DISTRIBUTION_SCOPE','Run must be directly inside selected project')
        try:lines=rb.decode('ascii').splitlines()
        except UnicodeError as exc:raise APIError('DISTRIBUTION_SCOPE','ASCII run bindings required') from exc
        inputs={rp:rb};descriptors={}
        for role,spec in args.catalogs.items():
            path,blob,_,_=self.checked(spec);self.same_project([rp,path])
            key=refs.CATALOG_KEYS[role];matches=[line.split('#') for line in lines if line.split('#')[0]==key]
            if len(matches)!=1 or len(matches[0])!=3 or matches[0][2] or not matches[0][1]:raise APIError('DISTRIBUTION_SCOPE','Unique exact run binding required: '+key)
            raw=matches[0][1]
            if '%' in raw or '\\' in raw or '..' in Path(raw).parts:raise APIError('DISTRIBUTION_SCOPE','Ambiguous catalog path')
            candidate=Path(raw) if Path(raw).is_absolute() else project/raw
            try:relative=candidate.relative_to(self.root).as_posix()
            except ValueError as exc:raise APIError('DISTRIBUTION_SCOPE','Catalog outside root') from exc
            if self.path(relative)!=path:raise APIError('DISTRIBUTION_SCOPE','Supplied catalog differs from run binding')
            inputs[path]=blob;descriptors[role]={'run_path':raw,'bytes':blob,'sha256':spec.sha256}
        result=self.invoke(refs.inspect_references,run_bytes=rb,catalogs=descriptors,name=args.name)
        result['input_sources']=[{'path':str(p.relative_to(self.root)),'sha256':sha(b)} for p,b in inputs.items()]
        result['native_application_started']=False
        for p,b in inputs.items():
            if self.secure_bytes(p)!=b:raise APIError('SOURCE_CHANGED','Input changed during reference audit')
        return checked_json(result)
    def _audit_lifecycle(self, request):
        rp=self.path(request.project_run.path);rb=self.secure_bytes(rp)
        if sha(rb)!=request.project_run.sha256:
            raise APIError('SOURCE_CHANGED','Run differs from inspected SHA')
        project=self.root.joinpath(*self.project_scope(rp))
        if rp.parent!=project or rp.suffix!='.run':
            raise APIError('DISTRIBUTION_SCOPE','Run must be directly inside selected project')
        inputs={rp:rb};descriptors={}
        for role,spec in request.catalogs.items():
            path,blob,_,_=self.checked(spec)
            self.same_project([rp,path])
            key=refs.CATALOG_KEYS[role]
            matches=[
                line.split('#') for line in rb.decode('ascii').splitlines()
                if line.split('#')[0]==key
            ]
            if len(matches)!=1 or len(matches[0])!=3 or matches[0][2] or not matches[0][1]:
                raise APIError('DISTRIBUTION_SCOPE','Unique exact run binding required: '+key)
            raw=matches[0][1]
            if '%' in raw or '\\' in raw or '..' in Path(raw).parts:
                raise APIError('DISTRIBUTION_SCOPE','Ambiguous catalog path')
            candidate=Path(raw) if Path(raw).is_absolute() else project/raw
            try:
                relative=candidate.relative_to(self.root).as_posix()
            except ValueError as exc:
                raise APIError('DISTRIBUTION_SCOPE','Catalog outside root') from exc
            if self.path(relative)!=path:
                raise APIError('DISTRIBUTION_SCOPE','Supplied catalog differs from run binding')
            inputs[path]=blob
            descriptors[role]={'run_path':raw,'bytes':blob,'sha256':spec.sha256}
        result=self.invoke(
            refs.inspect_references,
            run_bytes=rb,catalogs=descriptors,name=request.name,
        )
        return result,inputs
    def lifecycle_distributions(self,args):
        path,blob,_,_=self.checked(args.source)
        audit,inputs=self._audit_lifecycle(args.audit)
        operation=args.operation.action
        if path not in inputs:
            raise APIError('DISTRIBUTION_SCOPE','The Distribution source must be the run-bound CourseFile')
        name=args.operation.name
        if operation=='rename':
            policy=self.invoke(refs.authorize_rename,audit,name=name)
            kwargs={'new_name':args.operation.new_name}
        else:
            policy=self.invoke(refs.authorize_delete,audit,name=name)
            kwargs={}
        output,report=self.invoke(
            nd.transform,blob,operation,external_consumer_policy=policy,
            audit_run_blob=next(b for p,b in inputs.items() if p.suffix=='.run'),
            policy=args.policy,name=name,**kwargs,
        )
        report['lifecycle_audit']={
            'known_consumer_scope_complete':audit['complete'],
            'library_complete':audit['library_complete'],
            'parsed_catalogs':audit['parsed_catalogs'],
            'known_reference_count':len(audit['references']),
            'known_references':audit['references'],
            'boundaries':audit['boundaries'],
            'scope_boundary':audit['scope_boundary'],
            'dependency_receipt':audit['dependency_receipt'],
        }
        report['scope']='selected current Distribution lifecycle; bound Timetable9/Incident12 consumers audited, unrelated records opaque'
        report['declared_reference_scope']='known consumer closure is false; this write only certifies the validated run-bound catalogs'
        additional={p:b for p,b in inputs.items() if p!=path}
        return self.finish(args,path,blob,output,report,additional)

def tool_definitions(root):
    s=InfrastructureDistributionFunctions(root)
    return [
      ('opentrack_inspect_current_edge','Read selected current Edge3 length, radius, gradient, tunnel profile, pilot line, rack rail and Overlap/Slip.',InspectEdge,s.inspect_edge),
      ('opentrack_edit_current_edge','Edit existing Edge3 geometry values, tunnel profile, pilot line, rack rail or Overlap/Slip by modelID. Retains End/Route references and publishes a fresh archive copy.',EditEdge,s.edit_edge,False,False),
      ('opentrack_inspect_current_edge_speed_rows', 'Read ordered Inspector speed rows and raw type aliases on specific Edges or the entire worksheet.', InspectEdgeSpeedRows, s.inspect_edge_speed_rows),
      ('opentrack_edit_current_edge_speed_rows', 'Perform original Inspector row Copy or Move on the requested Edges. Preview or save an exact SHA-bound worksheet to a fresh archive.', EditEdgeSpeedRows, s.edit_edge_speed_rows, False, False),
      ('opentrack_inspect_named_distributions','Read current named OTDistribution1 records in CourseList3 group3. Piecewise linear code1 business domain; names are not enum values; other records opaque.',InspectDistributions,s.inspect_distributions),
      ('opentrack_edit_named_distributions','Edit/replace/insert/delete interval rows, create a native-default Distribution without a template, or copy an explicit template. Explicit validation policy and code1 only. Preview/fresh copy.',EditDistributions,s.edit_distributions,False,False),
      ('opentrack_audit_distribution_references','Read-only run/SHA-bound named Distribution reference audit for validated Timetable9 and Incident12 consumers. Missing catalogs/unknown versions remain explicit boundaries.',AuditReferences,s.audit_references),
      ('opentrack_edit_named_distribution_lifecycle','Rename one exact Distribution without cascading consumers, or delete it only when bound Timetable9/Incident12 audit proves no known references. Preview or fresh atomic save with all inputs SHA-bound.',LifecycleDistributions,s.lifecycle_distributions,False,False),
    ]
