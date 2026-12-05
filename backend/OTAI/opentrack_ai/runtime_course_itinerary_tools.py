"""Native Course timetable-based itinerary search in a disposable original session."""

from collections import defaultdict
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field

from .current_archive import catalogs, course_factories, writer
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.project_workflow.relocation import relocate_project
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .native_execution import capture_source, child_path, digest, read_bounded, require, store_members
from .runtime_throat_tools import _load_bridge

MAX_CATALOG_BYTES = 20 * 1024 * 1024
CourseID = Annotated[str, Field(min_length=1, max_length=127, pattern=r'^[ -~]+$')]
SHA = Annotated[str, Field(pattern=r'^[a-f0-9]{64}$')]


class SearchNativeCourseItineraries(BaseModel):
    model_config = ConfigDict(extra='forbid', allow_inf_nan=False)

    project_directory: str
    run_file: str
    source_sha256: dict[str, SHA] = Field(min_length=8, max_length=1000)
    course_ids: list[CourseID] = Field(min_length=1, max_length=16)
    output_courses: str
    allow_native_launch: Literal[True]


def _course_rows(raw):
    root, _ = writer.load_next_compatible(raw)
    return root, {catalogs.text(row.contents[0].value): row for row in catalogs.course_items(root)}


def _selected_visits(raw, ids):
    root, _ = writer.load_next_compatible(raw)
    groups = defaultdict(list)
    for row in course_factories.timetable(root).values():
        course_id = catalogs.text(row.contents[1].value)
        if course_id in ids:
            groups[course_id].append((row.contents[3].value, row.contents[4].value))
    for course_id in ids:
        rows = sorted(groups[course_id])
        require(rows and len(rows) <= 50_000 and rows == [(index, len(rows) - 1) for index in range(len(rows))],
                f'Course {course_id!r} has no complete indexed native timetable')
    return {course_id: len(groups[course_id]) for course_id in ids}


def _itinerary_names(row):
    return [catalogs.text(value) for value in catalogs.array(row.contents[2].value)]


def _float_bits(value, encoding):
    if isinstance(value, writer.WireFloat) and value.encoding == encoding:
        return value.bits if value.byte_order == 'little' else value.bits[::-1]
    if isinstance(value, (int, float)) and not isinstance(value, bool):
        return struct.pack('<' + encoding.decode('ascii'), float(value))
    return None


def _same_class(left, right):
    while left is not None or right is not None:
        if not isinstance(left, writer.Class) or not isinstance(right, writer.Class):
            return False
        if left.name != right.name or left.version != right.version:
            return False
        left, right = left.superclass, right.superclass
    return True


def _same_archive_value(left, right, encoding, active_left, active_right, verified):
    if encoding in (b'f', b'd'):
        left_bits = _float_bits(left, encoding)
        right_bits = _float_bits(right, encoding)
        return left_bits is not None and left_bits == right_bits
    if left is None or right is None:
        return left is right
    if isinstance(left, writer.GenericArchivedObject) and isinstance(right, writer.GenericArchivedObject):
        pair = (id(left), id(right))
        if pair in verified:
            return True
        if id(left) in active_left or id(right) in active_right:
            return active_left.get(id(left)) == active_right.get(id(right))
        if not _same_class(left.clazz, right.clazz) or len(left.contents) != len(right.contents):
            return False
        depth = len(active_left)
        active_left[id(left)] = depth
        active_right[id(right)] = depth
        try:
            for left_group, right_group in zip(left.contents, right.contents):
                if (not isinstance(left_group, writer.TypedGroup) or
                        not isinstance(right_group, writer.TypedGroup) or
                        left_group.encodings != right_group.encodings or
                        len(left_group.values) != len(right_group.values)):
                    return False
                for item_enc, left_item, right_item in zip(
                    left_group.encodings, left_group.values, right_group.values
                ):
                    if not _same_archive_value(
                        left_item, right_item, item_enc, active_left, active_right, verified
                    ):
                        return False
        finally:
            del active_left[id(left)]
            del active_right[id(right)]
        verified.add(pair)
        return True
    if isinstance(left, writer.CString) and isinstance(right, writer.CString):
        return left.token.data == right.token.data
    if isinstance(left, writer.SharedString) and isinstance(right, writer.SharedString):
        return left.data == right.data
    if isinstance(left, writer.Class) and isinstance(right, writer.Class):
        return _same_class(left, right)
    if isinstance(left, writer.Array) and isinstance(right, writer.Array):
        if isinstance(left.elements, bytes) or isinstance(right.elements, bytes):
            return type(left.elements) is type(right.elements) and left.elements == right.elements
        if len(left.elements) != len(right.elements):
            return False
        _, element_encoding = writer.array_type(encoding)
        return all(
            _same_archive_value(left_item, right_item, element_encoding, active_left, active_right, verified)
            for left_item, right_item in zip(left.elements, right.elements)
        )
    if isinstance(left, writer.GenericStruct) and isinstance(right, writer.GenericStruct):
        if left.name != right.name or len(left.fields) != len(right.fields):
            return False
        _, field_encodings = writer.struct_type(encoding)
        return all(
            _same_archive_value(left_item, right_item, field_enc, active_left, active_right, verified)
            for field_enc, left_item, right_item in zip(field_encodings, left.fields, right.fields)
        )
    return type(left) is type(right) and left == right


def _same_archive_graph(left, right):
    if getattr(left, '_archive_header', None) != getattr(right, '_archive_header', None):
        return False
    return _same_archive_value(left, right, b'@', {}, {}, set())


def _verify_result(before_raw, after_raw, proof, allowed, selected, visit_counts):
    before, before_rows = _course_rows(before_raw)
    after, after_rows = _course_rows(after_raw)
    require(before_rows.keys() == after_rows.keys(), 'The original search changed the Course list')
    require(proof['target_sha256'] == digest(after_raw), 'The saved result changed after the original search')
    require([item['course_id'] for item in proof['courses']] == selected,
            'The original search returned a different Course selection')
    require(proof['native_itineraries'] == len(allowed),
            'The original worker did not search the complete bound itinerary pool')
    for item in proof['courses']:
        course_id = item['course_id']
        original = before_rows[course_id]
        revised = after_rows[course_id]
        old = _itinerary_names(original)
        new = item['new_itineraries']
        require(item['old_itineraries'] == old and item['timetable_visit_count'] == visit_counts[course_id],
                f'The original search used different input fields for {course_id!r}')
        require(len(set(new)) == len(new) and not set(new).intersection(old) and set(new) <= allowed,
                f'The original search returned duplicate or unresolved additions for {course_id!r}')
        require(_itinerary_names(revised) == old + new,
                f'Candidate readback changed itinerary ordering or entries for {course_id!r}')
        revised.contents[2].value = original.contents[2].value
    require(_same_archive_graph(after, before),
            'The original save altered fields outside the selected Course itinerary arrays')


def _search(root, args):
    if sys.platform != 'win32':
        raise APIError('NATIVE_COURSE_SEARCH_UNAVAILABLE', 'Original Course itinerary search requires Windows')
    require_authorization(root)
    project = child_path(root, args.project_directory)
    output = child_path(root, args.output_courses)
    if (project == root or output.suffix.lower() != '.courses' or not output.parent.is_dir() or output.exists() or
            not plain_path(project) or not plain_path(output) or not project.as_posix().isascii() or
            not output.as_posix().isascii() or output.is_relative_to(project)):
        raise APIError('NATIVE_COURSE_SEARCH_TARGET', 'Use a fresh ASCII .courses path outside the bound source project')
    if len(set(args.course_ids)) != len(args.course_ids):
        raise APIError('NATIVE_COURSE_SEARCH_SELECTION', 'Select each exact Course ID once')
    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher = bridge_root / 'out/ot-runtime-bridge.exe'
    stock = root / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('NATIVE_COURSE_SEARCH_UNAVAILABLE', 'Build the local bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')
    try:
        bound = capture_source(project, args.run_file)
        require({name: digest(raw) for name, raw in bound.items()} == args.source_sha256,
                'The selected run dependency closure differs from its complete hash manifest')
        with TemporaryDirectory(prefix='course-search-', dir=output.parent) as temporary:
            temp = Path(temporary)
            staged_project = temp / 'project'
            staged_project.mkdir()
            inputs, binding = relocate_project(
                bound, source_root=project.as_posix(), target_root=staged_project.as_posix(),
                run_file=args.run_file, expected_hashes=args.source_sha256, project_type=EditableItineraryProject,
            )
            roles = binding['catalog_paths']
            courses_raw, timetable_raw = inputs[roles['courses']], inputs[roles['timetable']]
            dest, _ = writer.load_next_compatible(inputs[roles['dest']])
            allowed = course_factories.itinerary_names(dest)
            _, course_rows = _course_rows(courses_raw)
            require(set(args.course_ids) <= course_rows.keys(), 'A selected Course is missing')
            visits = _selected_visits(timetable_raw, args.course_ids)
            require(all(set(_itinerary_names(row)) <= allowed for row in course_rows.values()),
                    'An existing Course references an itinerary outside the bound run')
            store_members(staged_project, inputs)
            result_path = temp / output.name
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                documents = []
                for name in binding['documents']:
                    document = client.open_document(child_path(staged_project, name), open_without_images=False)
                    documents.append({'doc_handle': document['doc_handle'], 'sha256': digest(inputs[name])})
                proof = client.call('search_course_itineraries', {
                    'documents': documents,
                    'course_ids': args.course_ids,
                    'courses_path': str(child_path(staged_project, roles['courses'])),
                    'courses_sha256': digest(courses_raw),
                    'timetable_path': str(child_path(staged_project, roles['timetable'])),
                    'timetable_sha256': digest(timetable_raw),
                    'target_path': str(result_path),
                })
            after_raw = read_bounded(result_path, MAX_CATALOG_BYTES)
            _verify_result(courses_raw, after_raw, proof, allowed, args.course_ids, visits)
            require(capture_source(project, args.run_file) == bound, 'The source project changed during the search')
            require(plain_path(result_path) and plain_path(output) and not output.exists(),
                    'The publication path changed before completion')
            result_path.rename(output)
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc)) from exc
    except (OSError, TypeError, ValueError, LookupError) as exc:
        raise APIError('NATIVE_COURSE_SEARCH', str(exc)) from exc
    return {**proof, 'output_courses': str(output), 'selected_run': args.run_file, 'verified_archive': True}


def tool_definitions(root):
    return [
        ('opentrack_search_native_course_itineraries',
         'Call original Search Itineraries for exact Courses and publish a verified new .courses catalog.',
         SearchNativeCourseItineraries, lambda args: _search(root, args), False, False),
    ]

