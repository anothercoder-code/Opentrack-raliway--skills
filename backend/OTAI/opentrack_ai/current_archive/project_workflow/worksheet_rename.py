"""Rename an existing native worksheet across one exact run dependency closure."""

from collections import Counter
from pathlib import PurePosixPath

from .. import catalogs, incident_operations, path_functions, route_factory, writer
from ..multi_document.core import layout
from ..prepare_contract.auxiliary import records
from ..zero_operations import run_bundle
from .relocation import connector_layout, norm


EXT_INFO = [('OTArrayExtInfo', 0), ('OTArrayInfo', 0), ('NSObject', 0)]
DEST_INFO = [('OTDestInfo', 1), ('NSObject', 0)]


def need(condition, message):
    if not condition:
        raise ValueError(message)


def document_fields(root):
    """Enumerate the saved document-name fields from the original coders."""
    for obj in writer.objects(root):
        kind = writer.kind(obj)
        if kind == 'OTConnModel':
            connector_layout(obj)
            yield 'connector_targets', obj.contents[25]
            yield 'connector_drag_paths', obj.contents[24]
        elif kind == 'OTArrayExtInfo':
            layout(obj, EXT_INFO, ['@', 'ii', '@'])
            yield 'external_movement_documents', obj.contents[2]
        elif kind == 'OTDestInfo':
            layout(obj, DEST_INFO, ['i', '@', '@', 'i', '@'])
            yield 'destination_owner_paths', obj.contents[2]
        elif kind == 'OTIncident':
            catalogs.shape(obj, kind, 12, incident_operations.SCHEMA)
            yield 'incident_documents', obj.contents[2]
        elif kind == 'OTSimDocument':
            raise ValueError('Run-bound native simulation collector document-name references require separate review')


def rewrite_archive(blob, references):
    root, version = writer.load_next_compatible(blob)
    changes = []
    count = Counter()
    for kind, group in document_fields(root):
        prior = group.value
        if prior is None:
            continue
        label = norm(path_functions.string(prior))
        names = references[kind]
        destination = names.get(label)
        if destination is not None:
            changes.append((group, prior, destination))
            count[kind] += 1
        else:
            need(label not in names.values(), f'Existing {kind} reference would acquire the new worksheet identity: {label}')
    if not changes:
        return blob, {}
    before = writer.fingerprint(root)
    replacements = {}
    for group, prior, destination in changes:
        key = (id(prior), destination)
        if key not in replacements:
            replacements[key] = path_functions.fresh_string(prior, destination)
        group.value = replacements[key]
    output = writer.dump_verified(root, version)
    for group, prior, _ in changes:
        group.value = prior
    need(writer.fingerprint(root) == before, 'Worksheet rename affected data outside the documented reference slots')
    fresh, _ = writer.load_next_compatible(output)
    confirmed = Counter()
    for kind, group in document_fields(fresh):
        if group.value is None:
            continue
        label = norm(path_functions.string(group.value))
        names = references[kind]
        need(label not in names, f'Renamed archive still references the original worksheet through {kind}')
        if label in names.values():
            confirmed[kind] += 1
    need(confirmed == count, 'Worksheet rename reference count changed after fresh archive reload')
    return output, dict(count)


def rewrite_run(raw, old_path, new_path):
    count = Counter()
    output = []
    for key, value, line in records(raw):
        if key in ('Infrastructure Document', 'Document Set Document') and norm(value) == old_path:
            eol = b'\r\n' if line.endswith(b'\r\n') else b'\n'
            output.append(f'{key}#{new_path}#'.encode('ascii') + eol)
            count[key] += 1
        else:
            output.append(line)
    result = b''.join(output)
    records(result)
    need(count['Infrastructure Document'] == 1, 'Rename must update exactly one run-bound Infrastructure Document')
    return result, dict(count)


def rename_worksheet(state, *, run_member, old_document, new_document):
    need(old_document in state['document_members'], 'Select a worksheet by its exact native basename')
    need(new_document != old_document and '/' not in new_document and '\\' not in new_document and
         not new_document.lower().endswith('.opentrack') and not new_document.endswith(('.', ' ')),
         'Choose a distinct native worksheet basename without a path or .opentrack extension')
    run_bundle.ascii_text(new_document)
    need(new_document.casefold() not in {name.casefold() for name in state['documents'] if name != old_document},
         'New worksheet basename collides with another run-bound worksheet')
    old_member = state['document_members'][old_document]
    old_relative = PurePosixPath(old_member)
    new_relative = old_relative.with_name(new_document + '.opentrack')
    new_member = run_bundle.relative(new_relative.as_posix())
    need(new_member.casefold() not in {member.casefold() for member in state['files'] if member != old_member},
         'Renamed worksheet could collide with another project member')
    old_path, new_path = state['root'] + '/' + old_member, state['root'] + '/' + new_member
    references = {
        'connector_targets': {old_document: new_document},
        'connector_drag_paths': {old_document: new_document, old_relative.name: new_relative.name,
                                 old_member: new_member, old_path: new_path},
        'external_movement_documents': {old_document: new_document},
        'destination_owner_paths': {old_path: new_path},
        'incident_documents': {old_document: new_document},
    }

    before = {name: state['files'][name] for name in state['selected']}
    members = {}
    changed = {}
    for name, blob in before.items():
        target = new_member if name == old_member else name
        if name == run_member:
            output, count = rewrite_run(blob, old_path, new_path)
        else:
            output, count = rewrite_archive(blob, references)
        members[target] = output
        if count:
            changed[target] = count
    document_members = {
        new_document if name == old_document else name: new_member if member == old_member else member
        for name, member in state['document_members'].items()
    }
    documents = {name: members[member] for name, member in document_members.items()}
    document_paths = {name: state['root'] + '/' + member for name, member in document_members.items()}
    candidate = {**state, 'documents': documents, 'document_paths': document_paths, 'document_members': document_members,
                 'files': members, 'run': members[run_member], 'selected': sorted(members)}
    receipt = {'old_document': old_document, 'new_document': new_document, 'old_member': old_member,
               'new_member': new_member, 'changed_references': changed,
               'unchanged_members': [name for name, blob in members.items() if before.get(name) == blob],
               'numeric_ids_and_direction_preserved': True, 'native_application_started': False}
    return candidate, receipt
