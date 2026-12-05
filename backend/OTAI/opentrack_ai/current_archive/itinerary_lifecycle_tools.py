"""Lifecycle edits for native Itinerary definitions and their bound catalogs."""
import json
from pathlib import Path
from typing import Annotated, Literal

from pydantic import Field, StrictBool, StrictStr, model_validator

from ..errors import APIError
from . import catalogs, path_functions as paths, route_factory, writer
from .bundle_tools import CourseBundles, Source
from .finite_itinerary_workflow import MAX_PATH_REFERENCES
from .graph_references import incoming_counts
from .itinerary_edit_tools import (
    Description, EditableItineraryProject, SafetyMarginRow, _float32, _margin_members, _margin_values,
    _ordered_paths, _project, _run_rows, _station_references, bound_dest_catalog, run_infrastructure_paths,
)
from .multi_document.generate import inf
from .multi_document_tools import Ref
from .next_tools import NextFunctions
from .operation_tools import Name
from .tools import Input, PathText, sha
from .zero_generation import native_signal_routes as native


NewName = Annotated[StrictStr, Field(pattern=r'^[!-~](?:[ -~]{0,198}[!-~])?$')]


class ReviewedCourseItineraryReplacement(Input):
    course_id: Name
    expected_itineraries: list[Name] = Field(min_length=1, max_length=1024)
    itineraries: list[Name] = Field(min_length=1, max_length=1024)

    @model_validator(mode="after")
    def replacement_shape(self):
        if (len(self.itineraries) != len(self.expected_itineraries)
                or self.itineraries == self.expected_itineraries):
            raise ValueError("Replace one or more exact positions while preserving the number of itinerary choices")
        return self


class Rename(Input):
    action: Literal['rename']
    name: Name
    new_name: NewName


class Duplicate(Input):
    action: Literal['duplicate']
    name: Name
    new_name: NewName


class Delete(Input):
    action: Literal['delete']
    name: Name
    replacement_itinerary: Name | None = None


class ApprovedUnusedItinerary(Input):
    document: Name
    name: Annotated[StrictStr, Field(min_length=1)]


class DeleteUnused(Input):
    action: Literal['delete_unused']
    review_sha256: Annotated[StrictStr, Field(pattern=r'^[0-9a-f]{64}$')] | None = None
    approved_itineraries: Annotated[list[ApprovedUnusedItinerary], Field(max_length=10000)] | None = None

    @model_validator(mode='after')
    def unique_approvals(self):
        if self.approved_itineraries is not None:
            keys = {(item.document, item.name) for item in self.approved_itineraries}
            if len(keys) != len(self.approved_itineraries):
                raise ValueError('Approve each unused Itinerary identity once')
        return self


class RebuildCatalog(Input):
    action: Literal['rebuild_dest_catalog']


class Reconfigure(Input):
    action: Literal['reconfigure']
    name: Name
    paths: Annotated[list[Ref], Field(min_length=1, max_length=MAX_PATH_REFERENCES)]
    description: Description | None = None
    safety_margins: Annotated[list[SafetyMarginRow], Field(max_length=10000)] | None = None


class ItineraryLifecycle(Input):
    project_run: Source
    documents: Annotated[dict[Name, Source], Field(min_length=1, max_length=100)]
    catalog: Source
    courses: Source
    operation: Annotated[Rename | Duplicate | Delete | DeleteUnused | RebuildCatalog | Reconfigure,
                         Field(discriminator='action')]
    preview_only: StrictBool = True
    target_directory: PathText | None = None

    @model_validator(mode='after')
    def require_output(self):
        if not self.preview_only:
            if self.target_directory is None:
                raise ValueError('Saving requires a fresh target_directory')
            if isinstance(self.operation, DeleteUnused) and (
                self.operation.review_sha256 is None or self.operation.approved_itineraries is None
            ):
                raise ValueError('Saving requires the matching review hash and exact unused Itinerary approvals')
        return self


def _need(condition, message):
    if not condition:
        raise ValueError(message)


def _definitions(project):
    definitions = {paths.string(dest.contents[1].value): dest for dest in project.dests}
    _need(len(definitions) == len(project.dests) and all(definitions), 'Itinerary names must be unique and nonempty')
    return definitions


def _course_bindings(root):
    result = {}
    for course in catalogs.course_items(root):
        names = course.contents[2].value
        result[catalogs.text(course.contents[0].value)] = (
            course, names, catalogs.array(names) if names is not None else [],
        )
    return result


def _check_course_references(course_rows, names):
    for course_id, (_, _, values) in course_rows.items():
        absent = {catalogs.text(value) for value in values} - names
        _need(not absent, f'Course {course_id} references missing Itinerary names: {sorted(absent)}')


def rebind_retiring_itinerary_choices(project, source, retired, rebindings):
    if not rebindings:
        return None, []
    definitions = _definitions(project)
    root, version = writer.load_next_compatible(source)
    rows = _course_bindings(root)
    _check_course_references(rows, set(definitions))
    edits, review = {}, []
    for request in rebindings:
        _need(request["course_id"] not in edits, "A reviewed Course was repeated")
        binding = rows.get(request['course_id'])
        if binding is None:
            raise ValueError(f"Unknown affected Course {request['course_id']!r}")
        before = [catalogs.text(value) for value in binding[2]]
        if before != request['expected_itineraries']:
            raise ValueError(f"Course {request['course_id']!r} no longer has the reviewed itinerary order")
        replacements = {}
        for index, (old, new) in enumerate(zip(before, request['itineraries'], strict=True)):
            if old == new:
                continue
            if old not in retired or new in retired or new not in definitions:
                raise ValueError("Only a retiring choice can be replaced, using one retained exact Itinerary")
            if request['itineraries'].count(new) != 1:
                raise ValueError(f"Course {request['course_id']!r} would have duplicate copies of {new!r}")
            old_definition, new_definition = definitions[old], definitions[new]
            old_walk, _ = project.dest_view(old_definition)
            new_walk, _ = project.dest_view(new_definition)
            if (old_walk[0] != new_walk[0] or old_walk[-1] != new_walk[-1]
                    or _station_references(project, old_walk) != _station_references(project, new_walk)):
                raise ValueError(f"The replacement {new!r} changes a directional endpoint or ordered station reference")
            old_margins = _margin_values(_margin_members(old_definition)[2])
            new_margins = _margin_values(_margin_members(new_definition)[2])
            if old_margins != new_margins or (old_margins and old_walk != new_walk):
                raise ValueError(f"The replacement {new!r} changes the reviewed distance-based safety margins")
            replacements[index] = new
            review.append({
                "course_id": request['course_id'], "index": index,
                "retired_itinerary": old, "replacement_itinerary": new,
                "running_time_revalidation_required": old_walk != new_walk,
            })
        edits[request['course_id']] = replacements
    output, changes = _rewrite_course_sequences(root, version, rows, edits)
    if {row["course_id"]: row["indexes"] for row in changes} != {
            course_id: sorted(replacements) for course_id, replacements in edits.items()
    }:
        raise ValueError("The CourseFile rebind differs from the exact selected positions")
    return output, review


def _rewrite_course_sequences(root, version, rows, edits):
    expected = {course_id: [catalogs.text(value) for value in values]
                for course_id, (_, _, values) in rows.items()}
    _need(set(edits) <= rows.keys(), 'A reviewed Course is absent from the source CourseFile')
    if not edits:
        return None, []
    counts = incoming_counts(root)
    baseline = writer.fingerprint(root)
    changes, undo = [], []
    try:
        for course_id, replacements in edits.items():
            course, array, values = rows[course_id]
            indexes = sorted(replacements)
            _need(indexes and indexes[0] >= 0 and indexes[-1] < len(values) and counts[id(course)] == 1,
                  f'Course {course_id} itinerary indexes or native ownership are invalid')
            rewritten = list(values)
            for index in indexes:
                rewritten[index] = paths.fresh_string(values[index], replacements[index])
                expected[course_id][index] = replacements[index]
            replacement = paths.clone(array)
            writer.set_elements(replacement, rewritten)
            undo.append((course, array))
            course.contents[2].value = replacement
            changes.append({'course_id': course_id, 'indexes': indexes})
        output = writer.dump_verified(root, version)
    finally:
        for course, array in undo:
            course.contents[2].value = array
    _need(writer.fingerprint(root) == baseline, 'Unexpected mutation outside the selected Course Itinerary arrays')
    fresh, _ = writer.load_next_compatible(output)
    _need({course_id: [catalogs.text(value) for value in values]
           for course_id, (_, _, values) in _course_bindings(fresh).items()} == expected,
          'Saved Course bindings differ from the requested ordered replacements')
    return output, changes


def _rewrite_courses(root, version, rows, old, new):
    edits = {}
    for course_id, (_, _, values) in rows.items():
        replacements = {index: new for index, value in enumerate(values) if catalogs.text(value) == old}
        if replacements:
            edits[course_id] = replacements
    return _rewrite_course_sequences(root, version, rows, edits)


def _owner_array(root, dest=None):
    wrapper = route_factory.layout(root.contents[5].value, 'OTMutableArray', 0, ['@'])
    array = wrapper.contents[0].value
    items = paths.mutable_array(array)
    counts = incoming_counts(root)
    _need(counts[id(wrapper)] == counts[id(array)] == 1, 'Itinerary list is aliased')
    if dest is not None:
        _need(items.count(dest) == counts[id(dest)] == 1, 'Itinerary has unexpected owners')
    return array, items


def _catalog_array(root):
    rows = route_factory.wrapper(root, 'OTDestInfoList')
    array = root.contents[0].value
    counts = incoming_counts(root)
    _need(counts[id(root)] == 0 and counts[id(array)] == 1, 'Destination catalog list is aliased')
    return array, rows, counts


def _catalog_row(name, native_path, references):
    rows = [native.obj([('OTArrayExtInfo', 0), ('OTArrayInfo', 0), ('NSObject', 0)], [
        ('@', [native.string(item['name'])]), ('ii', [item['array_id'], item['start_id']]),
        ('@', [native.string(item['document'])])]) for item in references]
    return native.obj([('OTDestInfo', 1), ('NSObject', 0)], [('i', [17]), ('@', [native.string(name)]),
        ('@', [native.string(native_path)]), ('i', [references[0]['start_id']]), ('@', [native.arr(rows)])])


def _copy_margins(dest, rows=None):
    wrapper, array, members = _margin_members(dest)
    if rows is None:
        points = [paths.clone(member) for member in members]
    else:
        values = [(_float32(row['position_m']), _float32(row['safety_margin_m'])) for row in rows]
        _need(all(first[0] <= second[0] for first, second in zip(values, values[1:])),
              'Safety-margin positions must be in nondecreasing order')
        points = [native.obj([('OTSafetyMargin', 0), ('NSObject', 0)], [('ff', list(value))]) for value in values]
    target_array = paths.clone(array)
    writer.set_elements(target_array, points)
    replacement = paths.clone(wrapper)
    replacement.contents[0].value = target_array
    return replacement


def _snapshot(project, dest):
    return {
        'owner': project.owners[id(dest)][0],
        'definition': paths.info(dest),
        'movement': project.dest_view(dest)[0],
        'safety_margins': _margin_values(_margin_members(dest)[2]),
    }


def _retire_unused(documents, native_paths, catalog, course_blob, operation, *, run_blob, preview_only):
    from .path_lifecycle_tools import Changes

    _need(isinstance(run_blob, bytes) and run_blob, 'Bind the original RunFile for unused Itinerary retirement')
    project = _project(documents, native_paths, catalog)
    definitions = _definitions(project)
    courses = _course_bindings(writer.load_next_compatible(course_blob)[0])
    _check_course_references(courses, set(definitions))
    used = {catalogs.text(value) for _, _, values in courses.values() for value in values}
    cat_root, cat_version = writer.load_next_compatible(catalog)
    cat_array, cat_rows, counts = _catalog_array(cat_root)
    removals = {}
    selected_rows = set()
    approvals = []
    before_order = []
    for row in cat_rows:
        name = paths.string(row.contents[1].value)
        before_order.append(name)
        if name in used:
            continue
        dest = definitions[name]
        document, _ = project.owners[id(dest)]
        _need(counts[id(row)] == 1, 'Selected DestInfo row has an unexpected owner')
        removals.setdefault(document, set()).add(id(dest))
        selected_rows.add(id(row))
        approvals.append({'document': document, 'name': name})
    _need(len(approvals) <= 10000, 'Unused Itinerary review exceeds 10000 exact identities')

    source_sha = {
        'run': sha(run_blob), 'catalog': sha(catalog), 'courses': sha(course_blob),
        'documents': {name: sha(blob) for name, blob in documents.items()},
    }
    receipt = {
        'operation': operation['action'], 'approved_itineraries': approvals, 'source_sha256': source_sha,
        'course_count_checked': len(courses), 'course_filter': 'all_saved_courses_including_disabled',
        'referenced_itinerary_count': len(used), 'retired_itinerary_count': len(approvals),
        'course_reference_replacements': [], 'catalog_bindings_verified': True,
        'native_runtime_verified': False,
    }
    binding = {'version': 1, 'native_document_paths': native_paths, 'retirement': receipt}
    digest = sha(json.dumps(binding, sort_keys=True, ensure_ascii=False, separators=(',', ':')).encode('utf-8'))
    if not preview_only:
        _need(operation.get('review_sha256') == digest, 'Unused Itinerary review is missing or stale')
        approved = operation.get('approved_itineraries')
        _need(approved is not None and
              len(approved) == len(approvals) and
              {(row['document'], row['name']) for row in approved} == {(row['document'], row['name']) for row in approvals},
              'Approve exactly the reviewed unused Itineraries')
    receipt['review_sha256'] = digest
    if not approvals:
        return documents, catalog, None, {**receipt, 'no_changes': True}

    expected = {name: _snapshot(project, dest) for name, dest in definitions.items() if name in used}
    updates = {}
    expected_order = {}
    for document, selected in removals.items():
        root = project.roots[document]
        array, rows = _owner_array(root)
        incoming = incoming_counts(root)
        kept = [row for row in rows if id(row) not in selected]
        _need(len(rows) - len(kept) == len(selected) and all(incoming[identity] == 1 for identity in selected),
              f'A selected Itinerary in {document} is aliased or has an unexpected owner')
        updates[document] = (array, kept)
        expected_order[document] = [paths.string(row.contents[1].value) for row in kept]
    retained_rows = [row for row in cat_rows if id(row) not in selected_rows]
    retained_order = [name for name in before_order if name in used]
    roots = [project.roots[name] for name in updates] + [cat_root]
    graph_before = [writer.fingerprint(root) for root in roots]
    output_docs = dict(documents)
    changes = Changes()
    try:
        for name, (array, kept) in updates.items():
            root = project.roots[name]
            changes.contents(root, array, kept)
            output_docs[name] = writer.dump_verified(root, project.versions[name])
        changes.contents(cat_root, cat_array, retained_rows)
        output_catalog = writer.dump_verified(cat_root, cat_version)
        checked = _project(output_docs, native_paths, output_catalog)
        saved = _definitions(checked)
        _need({name: _snapshot(checked, dest) for name, dest in saved.items()} == expected,
              'A surviving Itinerary or its exact references changed on cold read')
        for name, order in expected_order.items():
            _, rows = _owner_array(checked.roots[name])
            _need([paths.string(row.contents[1].value) for row in rows] == order,
                  f'Cold read changed the original Itinerary order in {name}')
        _, checked_rows, _ = _catalog_array(writer.load_next_compatible(output_catalog)[0])
        _need([paths.string(row.contents[1].value) for row in checked_rows] == retained_order,
              'Cold read changed the order of the retained DestInfo rows')
        _check_course_references(_course_bindings(writer.load_next_compatible(course_blob)[0]), set(saved))
    finally:
        changes.restore()
    _need([writer.fingerprint(root) for root in roots] == graph_before,
          'Retirement changed an original worksheet or catalog outside the approved lists')
    return output_docs, output_catalog, None, receipt


def edit_lifecycle(documents, native_paths, catalog, course_blob, operation, *, run_blob=None, preview_only=False):
    action = operation['action']
    if action == 'delete_unused':
        return _retire_unused(documents, native_paths, catalog, course_blob, operation,
                              run_blob=run_blob, preview_only=preview_only)
    if action == 'rebuild_dest_catalog':
        project = EditableItineraryProject(documents, document_paths=native_paths,
            expected_hashes={name: sha(blob) for name, blob in documents.items()}, complete_document_set=True)
    else:
        project = _project(documents, native_paths, catalog)
    definitions = _definitions(project)
    expected = {name: _snapshot(project, dest) for name, dest in definitions.items()}
    course_root, course_version = writer.load_next_compatible(course_blob)
    courses = _course_bindings(course_root)
    _check_course_references(courses, set(definitions))
    cat_root, cat_version = writer.load_next_compatible(catalog)
    cat_array, cat_rows, cat_counts = _catalog_array(cat_root)
    output_docs = dict(documents)
    output_courses, replacements = None, []
    report = {'operation': action}
    if action == 'rebuild_dest_catalog':
        entries = [_catalog_row(name, native_paths[row['owner']], row['definition']['saved_references'])
                   for name, row in sorted(expected.items())]
        writer.set_elements(cat_array, entries)
        report.update(prior_entry_count=len(cat_rows), new_entry_count=len(entries))
    else:
        name = operation['name']
        _need(name in definitions, 'Select an exact saved Itinerary name')
        dest = definitions[name]
        owner, _ = project.owners[id(dest)]
        source = project.roots[owner]
        doc_array, doc_rows = _owner_array(source, dest)
        row, = [item for item in cat_rows if paths.string(item.contents[1].value) == name]
        _need(cat_counts[id(row)] == 1, 'Destination catalog row has an unexpected owner')
        bound = [course_id for course_id, (_, _, values) in courses.items()
                 if any(catalogs.text(value) == name for value in values)]
        report.update(name=name, owner_document=owner, before=expected[name]['definition'], bound_courses=bound)
        changed_docs = {owner}
        if action == 'rename' or action == 'duplicate':
            new = operation['new_name']
            _need(new and new not in definitions, 'Use a new exact Itinerary name')
            if action == 'rename':
                dest.contents[1].value = paths.fresh_string(dest.contents[1].value, new)
                row.contents[1].value = paths.fresh_string(row.contents[1].value, new)
                output_courses, replacements = _rewrite_courses(course_root, course_version, courses, name, new)
                expected[new] = expected.pop(name)
            else:
                fresh = paths.clone(dest)
                fresh.contents[1].value = paths.fresh_string(dest.contents[1].value, new)
                fresh.contents[2].values = [-1, -1]
                fresh.contents[3].value = paths.fresh_string(dest.contents[3].value, '')
                fresh.contents[0].value = paths.array_like(dest.contents[0].value, paths.mutable_array(dest.contents[0].value))
                fresh.contents[4].value = paths.array_like(dest.contents[4].value,
                    [paths.clone(item) for item in paths.mutable_array(dest.contents[4].value)])
                fresh.contents[5].value = _copy_margins(dest)
                writer.set_elements(doc_array, [*doc_rows, fresh])
                writer.set_elements(cat_array, [*cat_rows, _catalog_row(new, native_paths[owner], paths.info(fresh)['saved_references'])])
                expected[new] = {**expected[name], 'definition': {
                    **expected[name]['definition'], 'description': '', 'array_id': -1, 'start_id': -1,
                }}
            expected[new]['definition'] = {**expected[new]['definition'], 'name': new}
            report['new_name'] = new
        elif action == 'delete':
            replacement = operation.get('replacement_itinerary')
            if replacement is not None:
                _need(replacement != name and replacement in definitions, 'Choose a different existing replacement Itinerary')
                other = definitions[replacement]
                _need(project.dest_view(other)[0] == project.dest_view(dest)[0],
                      'Replacement Itinerary must use the same directional movement')
                _need(paths.info(other)['saved_references'] == paths.info(dest)['saved_references'] and
                      [item.contents[0].values for item in _margin_members(other)[2]] ==
                      [item.contents[0].values for item in _margin_members(dest)[2]],
                      'Replacement Itinerary must preserve the path choices and safety margins')
                for course_id in bound:
                    _need(not any(catalogs.text(value) == replacement for value in courses[course_id][2]),
                          f'Course {course_id} already references the replacement Itinerary')
                output_courses, replacements = _rewrite_courses(course_root, course_version, courses, name, replacement)
            else:
                _need(not bound, f'Itinerary is referenced by Courses {bound}; supply an equivalent replacement')
            writer.set_elements(doc_array, [item for item in doc_rows if item is not dest])
            writer.set_elements(cat_array, [item for item in cat_rows if item is not row])
            del expected[name]
            report['replacement_itinerary'] = replacement
        elif action == 'reconfigure':
            references = operation['paths']
            _need(bool(references), 'Supply a nonempty ordered Path sequence')
            first = references[0]
            start = (first['document'], first['start_id'])
            selected, movement = _ordered_paths(project, references, start)
            original, _ = project.dest_view(dest)
            if bound:
                _need(start == original[0] and movement[-1] == original[-1] and
                      _station_references(project, movement) == _station_references(project, original),
                      'Changing endpoints or station order requires an unused Itinerary')
            margins = operation.get('safety_margins')
            _need(margins is not None or movement == original or not _margin_members(dest)[2],
                  'Replace or explicitly clear existing distance-based safety margins when changing the movement')
            moved = paths.clone(dest)
            moved.contents[0].value = paths.array_like(dest.contents[0].value, [selected[0][1]])
            moved.contents[4].value = paths.array_like(dest.contents[4].value, [inf(path, doc) for doc, path in selected])
            new_owner = start[0]
            if margins is not None or new_owner != owner:
                moved.contents[5].value = _copy_margins(dest, margins)
            if operation.get('description') is not None:
                moved.contents[3].value = paths.fresh_string(dest.contents[3].value, operation['description'])
            if owner == new_owner:
                writer.set_elements(doc_array, [moved if item is dest else item for item in doc_rows])
            else:
                other_array, other_rows = _owner_array(project.roots[new_owner])
                writer.set_elements(doc_array, [item for item in doc_rows if item is not dest])
                writer.set_elements(other_array, [*other_rows, moved])
                changed_docs.add(new_owner)
            new_row = _catalog_row(name, native_paths[new_owner], references)
            writer.set_elements(cat_array, [new_row if item is row else item for item in cat_rows])
            expected[name] = {'owner': new_owner, 'definition': paths.info(moved), 'movement': movement,
                              'safety_margins': _margin_values(_margin_members(moved)[2])}
            report.update(new_owner_document=new_owner, before_end_keys=original, after_end_keys=movement,
                          running_time_revalidation_required=movement != original or references != report['before']['saved_references'])
        else:
            raise ValueError('Unsupported Itinerary lifecycle action')
        for doc in changed_docs:
            output_docs[doc] = writer.dump_verified(project.roots[doc], project.versions[doc])
    output_catalog = writer.dump_verified(cat_root, cat_version)
    checked = _project(output_docs, native_paths, output_catalog)
    saved = _definitions(checked)
    _need({name: _snapshot(checked, dest) for name, dest in saved.items()} == expected,
          'Itinerary definitions changed unexpectedly on archive reload')
    _check_course_references(_course_bindings(writer.load_next_compatible(output_courses or course_blob)[0]), set(expected))
    if action in ('rename', 'duplicate', 'reconfigure'):
        report['after'] = expected[operation.get('new_name', operation['name'])]['definition']
    if action == 'reconfigure':
        report['after_safety_margins'] = expected[operation['name']]['safety_margins']
    return output_docs, output_catalog, output_courses, {
        **report, 'course_reference_replacements': replacements, 'catalog_bindings_verified': True,
        'native_runtime_verified': False,
    }


class ItineraryLifecycleTools(NextFunctions, CourseBundles):
    def edit(self, args):
        inputs = {name: self.checked(source) for name, source in args.documents.items()}
        catalog_path, catalog, _, _ = self.checked(args.catalog)
        course_path, course_blob, _, _ = self.checked(args.courses)
        run, run_blob, check_scope, scope = self.checked_document_list(args, inputs)
        bound_dest_catalog(self, run, run_blob, catalog_path)
        self.same_project([run, course_path])
        entries = [fields for fields in _run_rows(run_blob) if fields[0] == 'CourseFile']
        if len(entries) != 1 or len(entries[0]) != 3 or entries[0][2]:
            raise APIError('ITINERARY_DOCUMENT_SCOPE', 'Run requires one explicit CourseFile binding')
        raw = entries[0][1]
        if not raw or any(char in raw for char in ('%', '$', '\\')):
            raise APIError('ITINERARY_DOCUMENT_SCOPE', 'Expected an explicit portable .courses path in the run file')
        specified = Path(raw)
        specified = specified if specified.is_absolute() else run.parent / specified
        if '..' in specified.parts or specified != course_path or course_path.suffix != '.courses':
            raise APIError('ITINERARY_DOCUMENT_SCOPE', 'Supplied .courses must match the run CourseFile inside the project')
        if args.target_directory is not None and self.path(args.target_directory).is_relative_to(run.parent):
            raise APIError('ITINERARY_DOCUMENT_SCOPE', 'Publish the fresh bundle outside the selected project')
        documents = {name: item[1] for name, item in inputs.items()}
        try:
            docs, dest, courses, report = edit_lifecycle(documents, run_infrastructure_paths(run_blob), catalog,
                course_blob, args.operation.model_dump(exclude_none=True), run_blob=run_blob, preview_only=args.preview_only)
        except (ValueError, KeyError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('CURRENT_ITINERARY_LIFECYCLE', str(exc)[:500]) from exc
        outputs = {inputs[name][0]: blob for name, blob in docs.items() if blob != documents[name]}
        if not report.get('no_changes'):
            outputs[catalog_path] = dest
        if courses is not None:
            outputs[course_path] = courses
        if len({file.name.casefold() for file in outputs}) != len(outputs):
            raise APIError('ITINERARY_DOCUMENT_SCOPE', 'Bundle output names must be distinct')
        dependencies = {run: run_blob, catalog_path: catalog, course_path: course_blob,
                        **{entry[0]: entry[1] for entry in inputs.values()}}
        manifest = {'format': 'opentrack-itinerary-lifecycle-v1',
                    'files': {file.name: {'sha256': sha(blob), 'bytes': len(blob)} for file, blob in outputs.items()},
                    'sources': {file.relative_to(self.root).as_posix(): {'sha256': sha(blob)} for file, blob in dependencies.items()},
                    'replacement_for': {file.name: file.relative_to(self.root).as_posix() for file in outputs},
                    'document_scope': scope, 'complete_relocated_project': False}
        result = {'preview_only': args.preview_only, 'saved': False, 'manifest': manifest,
                  'bundle_type': 'Itinerary lifecycle archive bundle', 'change_report': report,
                  'fresh_archive_reload_verified': True, 'native_application_started': False}
        if not outputs:
            for file, source in dependencies.items():
                if self.secure_bytes(file) != source:
                    raise APIError('SOURCE_CHANGED', 'An input changed during the unused Itinerary review')
            check_scope()
            return {**result, 'no_changes': True}
        return self.publish_bundle(inputs=dependencies, members={file.name: blob for file, blob in outputs.items()},
            manifest=manifest, result=result, target_directory=args.target_directory, scope_check=check_scope,
            windows_publication=True)


def tool_definitions(root):
    return [('opentrack_edit_current_itinerary_lifecycle',
             'Rename, duplicate, delete, reconfigure or rebuild the DestInfo catalog for the exact selected native '
             'project. Rename updates ordered Course references. Delete refuses existing bindings unless supplied '
             'an equivalent replacement. Batch retire all stock-selected unused Itineraries after an exact reviewed '
             'impact list. Endpoint/station changes require an unused Itinerary and explicit review '
             'of distance margins. Preview or publish the changed archives in a fresh verified bundle.',
             ItineraryLifecycle, ItineraryLifecycleTools(root).edit, False, False)]
