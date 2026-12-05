"""Strict selected-run relocation; immutable bytes only, never a writer/launcher.

Document renaming is excluded. Relative native ExtInfo/Connector names remain
unchanged and cross-document Project validates their exact identity closure.
"""
import re
from opentrack_ai.current_archive import writer as w, path_functions as f, route_factory as rf, catalogs as c, course_factories as cf, runfile_parameters as rp
from opentrack_ai.current_archive.zero_operations import run_bundle as rb
from ..multi_document.core import Project, layout

class RelocationError(ValueError): pass
def need(ok,msg):
    if not ok: raise RelocationError(msg)
def sha(b):return rb.sha(b)
def norm(s):return s.replace('\\','/')
DIAGRAM=['@','@','@','@','@','@','i','ff','@','ffff','iii','ff','@','i','ffff','@','@','i','@','@','@','i','i','@','ii','@']
def _absolute(s):return bool(re.match(r'^[A-Za-z]:[/\\]',s)) or s.startswith(('/', '\\\\'))
def _layout(o,kind,version,groups):
    f.hierarchy(o,[(kind,version),('NSObject',0)])
    need(all(len(g.encodings)==len(g.values)for g in o.contents),'Malformed group cardinality')
    need([''.join(e.decode() for e in g.encodings)for g in o.contents]==groups,'Unsupported '+kind+' exact layout')
def _patch_archive(blob, fields):
    root,version=w.load(blob); allowed={}; changes=[]
    for owner,index,old,new in fields(root):
        obj=owner.contents[index].value
        need(w.kind(obj)=='NSString','Path field must use immutable NSString')
        current=w.string(obj);need(norm(current)==old,'Archive authoritative path mismatch')
        need(id(obj)not in allowed or allowed[id(obj)][1]==new,'Conflicting shared path string')
        allowed[id(obj)]=(obj,new);changes.append((owner,index,current,new))
    # Unknown absolute strings cannot silently survive relocation. Every reference
    # to a mutable target string must be one of our explicit typed slots.
    slots={(id(o),i)for o,i,_,_ in changes}
    for o in w.objects(root):
        if w.kind(o)in ('NSString','NSMutableString'):
            s=w.string(o)
            need(not _absolute(s) or id(o)in allowed,'Unrecognized absolute archive path')
        for i,g in enumerate(o.contents):
            for val in g.values:
                if id(val)in allowed:need((id(o),i)in slots and g.encodings==[b'@'],'Path string aliased outside typed allowlist')
    before=w.dump(root,version)
    originals={k:obj.contents[0].value for k,(obj,new)in allowed.items()}
    for obj,new in allowed.values():obj.contents[0].value=new.encode('utf-8')
    output=w.dump_verified(root,version)
    for k,(obj,new)in allowed.items():obj.contents[0].value=originals[k]
    need(w.dump(root,version)==before,'Non-target archive graph altered')
    return output,len(changes)


def connector_layout(model):
    layout(model, [('OTConnModel', 1), ('OTEndModel', 7), ('OTGraphicModel', 1), ('NSObject', 0)],
           rf.END + ['@', '@', 'i', 'i'])


def connector_drag_paths(root, paths):
    models, _ = rf.document(root)
    for model in models:
        if w.kind(model) != 'OTConnModel':
            continue
        connector_layout(model)
        drag = f.string(model.contents[24].value)
        if _absolute(drag):
            old = norm(drag)
            need(old in paths, 'Connector drag-file path is not a bound native worksheet: ' + old)
            yield model, 24, old, paths[old]


def relocate_destination_catalog(blob, *, source, target, documents):
    """Rewrite only the original OTDestInfo owner paths for the supplied worksheets."""
    paths = {source + '/' + member: target + '/' + member for member in documents}

    def fields(root):
        for row in rf.wrapper(root, 'OTDestInfoList'):
            _layout(row, 'OTDestInfo', 1, ['i', '@', '@', 'i', '@'])
            old = norm(f.string(row.contents[2].value))
            need(old in paths, 'Dest owner not infrastructure')
            yield row, 2, old, paths[old]

    return _patch_archive(blob, fields)


def relocate_project(files, *, source_root, target_root, run_file, expected_hashes, output_directory='output',
                     discard_unrelated_destinations=False, project_type=Project):
    """Return (selected closure bytes, receipt). No filename rename or extra files."""
    need(type(files)is dict and 8<=len(files)<=1000,'Bounded exact selected project files required')
    source=rb.root_path(source_root,'windows');target=rb.root_path(target_root,'windows')
    need(source==source_root and target==target_root and source.casefold()!=target.casefold(),'Distinct canonical roots required')
    rb.relative(run_file);rb.relative(output_directory)
    need(run_file.endswith('.run') and run_file in files,'Explicit selected run member required')
    for p,b in files.items():rb.relative(p);need(type(b)is bytes and 0<len(b)<=20*1024*1024,'Bounded immutable source bytes required')
    need({p:sha(b)for p,b in files.items()}==expected_hashes,'Exact complete source hash manifest mismatch')
    folded=[p.casefold()for p in files];need(len(set(folded))==len(folded),'Case-insensitive member alias')
    need(not any(q.startswith(p+'/')for p in folded for q in folded if p!=q),'File/directory member collision')
    from ..prepare_contract import auxiliary as aux
    rows=aux.records(files[run_file]); vals={k:v for k,v,_ in rows if k}
    clock=rp.inspect_runfile(aux.core_bytes(rows));need(clock['editable'],'Invalid explicit run time contract')
    types=[v for k,v,_ in rows if k=='TrainType'];need(types and len({v.casefold()for v in types})==len(types),'Unique explicit TrainType map required')
    for name in types:rb.ascii_text(name);need(len(name)<=200,'TrainType name too long')
    def member(value):
        value=norm(value);need(value.startswith(source+'/'),'Input path outside exact source root')
        rel=value[len(source)+1:];rb.relative(rel);need(rel in files,'Referenced member missing');return rel
    roles={role:member(vals.get(key,''))for role,key in rb.CATALOG_KEYS.items()}
    docs=[member(v)for k,v,_ in rows if k=='Infrastructure Document']
    diagrams=[member(v)for k,v,_ in rows if k=='Train Diagram Document']
    docsets=[member(v)for k,v,_ in rows if k=='Document Set Document']
    aux.set_bindings(rows,[v for k,v,_ in rows if k in ('Infrastructure Document','Train Diagram Document')])
    need(len({p.casefold() for p in docs})==len(docs),'Duplicate infrastructure declaration')
    roots={role:w.load(files[p])[0]for role,p in roles.items()}
    c.engine_items(roots['depot']);c.train_items(roots['trains']);c.course_items(roots['courses']);c.station_items(roots['stations']);cf.timetable(roots['timetable'])
    aux.incident_bindings(files[roles['courses']],[v for k,v,_ in rows if k=='Incident'])
    selected=list(roles.values())+docs+diagrams
    need(set(selected)|{run_file}==set(files),'Supplied files must be exact selected-run dependency closure')
    rb._layout({p:files[p]for p in selected},roles,docs,diagrams,output_directory)
    need(output_directory.casefold()!=run_file.casefold() and not run_file.casefold().startswith(output_directory.casefold()+'/') and not output_directory.casefold().startswith(run_file.casefold()+'/'),'Output overlaps run file')
    need('OutputPath'in vals and bool(vals['OutputPath']),'Explicit source OutputPath required')
    rb.root_path(norm(vals['OutputPath']),'windows') # source output may be outside project
    need('Document Set Name'not in vals or docsets,'Orphan Document Set Name')
    docbytes={p.rsplit('/',1)[-1][:-10]:files[p]for p in docs}
    need(len(docbytes)==len(docs),'Ambiguous document basenames')
    paths={p.rsplit('/',1)[-1][:-10]:source+'/'+p for p in docs}
    project=project_type(docbytes,document_paths=paths,expected_hashes={k:sha(v)for k,v in docbytes.items()},complete_document_set=True)
    dest_catalog=files[roles['dest']]
    project.check_dest_catalog(dest_catalog, allow_external=discard_unrelated_destinations)
    discarded=[]
    if discard_unrelated_destinations:
        selected_names={f.string(dest.contents[1].value) for dest in project.dests}
        used_names={f.string(name) for course in c.course_items(roots['courses'])
                    for name in c.array(course.contents[2].value)}
        need(used_names <= selected_names,'A selected Course uses an itinerary outside the selected documents')
        dest_root,dest_version=w.load(dest_catalog)
        kept=[]
        for row in rf.wrapper(dest_root,'OTDestInfoList'):
            name=f.string(row.contents[1].value)
            if name in selected_names:kept.append(row)
            else:discarded.append(name)
        if discarded:
            w.set_elements(dest_root.contents[0].value,kept)
            dest_catalog=w.dump_verified(dest_root,dest_version)
            project.check_dest_catalog(dest_catalog)
    out=dict(files); counts={}
    out[roles['dest']],counts['dest_owner_paths']=relocate_destination_catalog(
        dest_catalog, source=source, target=target, documents=docs)
    for p in diagrams:
        def diagram_fields(root,p=p):
            _layout(root,'OTCorridorDocument',13,DIAGRAM)
            yield root,2,source+'/'+p,target+'/'+p
        out[p],n=_patch_archive(files[p],diagram_fields);counts[p]=n
    worksheet_paths = {source + '/' + member: target + '/' + member for member in docs}
    for p in selected:
        if p == roles['dest'] or p in diagrams:
            continue
        root, _ = w.load(files[p])
        absolute = any(_absolute(w.string(obj)) for obj in w.objects(root)
                       if w.kind(obj) in ('NSString', 'NSMutableString'))
        if not absolute:
            continue
        if p in docs:
            out[p], counts[p] = _patch_archive(files[p], lambda root: connector_drag_paths(root, worksheet_paths))
        else:
            raise RelocationError('Unknown absolute reference in unchanged archive ' + p)
    emitted=[]
    for k,v,raw in rows:
        if k in rb.PATH_KEYS:
            new=target+'/'+output_directory if k=='OutputPath' else target+'/'+member(v)
            newline=b'\r\n'if raw.endswith(b'\r\n')else b'\n'
            emitted.append((k+'#'+new+'#').encode('ascii')+newline)
        else:emitted.append(raw)
    out[run_file]=b''.join(emitted);aux.records(out[run_file])
    newpaths={dn:target+p[len(source):]for dn,p in paths.items()}
    moved_docs = {name: out[path[len(source) + 1:]] for name, path in paths.items()}
    project_type(moved_docs, document_paths=newpaths, expected_hashes={k: sha(v) for k, v in moved_docs.items()},
                 complete_document_set=True).check_dest_catalog(out[roles['dest']])
    need(b''.join(raw for k,v,raw in rows if k not in rb.PATH_KEYS)==b''.join(raw for k,v,raw in aux.records(out[run_file])if k not in rb.PATH_KEYS),'Non-path run records changed')
    return out,{'operation':'relocate_selected_run_closure','source_root':source,'execution_root':target,'run_file':run_file,'output_directory':target+'/'+output_directory,'member_count':len(out),'documents':docs,'diagrams':diagrams,'catalog_paths':roles,'path_changes':counts,'source_sha256':expected_hashes,'output_sha256':{p:sha(b)for p,b in out.items()},'unchanged_members':[p for p in files if files[p]==out[p]],'discarded_unrelated_destinations':discarded,'document_names_and_extinfo_basenames_preserved':True,'selected_run_dependency_closure_only':True,'simulation_executed':False,'native_runtime_ready':False,'saved':False}
