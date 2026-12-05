"""Cold readback for the original Treno Course XML written by OpenTrack 1.7."""

from copy import deepcopy
import math
import re
from typing import Annotated, Literal
from xml.etree import ElementTree

from pydantic import Field, StrictInt

from ..errors import APIError
from . import catalogs, writer
from .catalog_batch_reuse.course_batch import course_record
from .bundle_tools import Source
from .native_archive_readback import native_graph_fingerprint
from .tools import ArchiveTools, Input, sha


COURSE_ATTRS = frozenset({
    'courseID', 'description', 'comment', 'kind', 'train', 'speedType',
    'entrySpeed', 'onTimePerf', 'delayedPerf', 'routeReservation',
})
ITINERARY_ATTRS = frozenset({'name', 'priority'})
STOCK_DOCTYPE = b'<!DOCTYPE treno SYSTEM "treno.dtd">'
TRAFIT_DOCTYPE = b'<!DOCTYPE trafit SYSTEM "trafit.dtd">'
MAX_XML_BYTES = 64 * 1024 * 1024
MAX_COURSES = 16000
MAX_ITINERARIES = 128


class InspectTrenoCourses(Input):
    xml: Source
    exchange_format: Literal['treno', 'trafit'] = 'treno'
    offset: Annotated[StrictInt, Field(ge=0)] = 0
    limit: Annotated[StrictInt, Field(ge=1, le=200)] = 50


def finite_number(text: str) -> float:
    if not re.fullmatch(r'[+-]?[0-9]+(?:\.[0-9]+)?', text):
        raise ValueError('Expected the original decimal notation for Treno course performance')
    value = float(text)
    if not math.isfinite(value):
        raise ValueError('Treno course performance values must be finite')
    return value


def require_blank(text: str | None):
    if text and text.strip():
        raise ValueError('Unexpected text inside the Treno Course section')


def read_course(course):
    if course.tag != 'course' or not COURSE_ATTRS <= course.attrib.keys() or (
        set(course.attrib) - COURSE_ATTRS - {'startDistribution'}
    ):
        raise ValueError('Expected the original Treno course attributes')
    require_blank(course.text)
    require_blank(course.tail)
    data = course.attrib
    course_id = data['courseID']
    if not course_id.strip() or len(course) > MAX_ITINERARIES:
        raise ValueError('Treno Course records require an ID and bounded itinerary lists')

    itineraries = []
    for priority, item in enumerate(course, start=1):
        if (item.tag != 'itinerary' or item.attrib.keys() != ITINERARY_ATTRS or
                len(item) or item.get('priority') != str(priority) or not item.get('name', '').strip()):
            raise ValueError(f'Course {course_id!r} has an invalid or unordered Treno itinerary')
        require_blank(item.text)
        require_blank(item.tail)
        itineraries.append({'name': item.attrib['name'], 'priority': priority})

    distribution = data.get('startDistribution')
    if distribution is not None and not distribution.strip():
        raise ValueError(f'Course {course_id!r} has an empty start distribution')
    return {
        'course_id': course_id,
        'description': data['description'],
        'comment': data['comment'],
        'kind': data['kind'],
        'train': data['train'],
        'speed_type': data['speedType'],
        'entry_speed_kmh': finite_number(data['entrySpeed']),
        'on_time_performance_percent': finite_number(data['onTimePerf']),
        'delayed_performance_percent': finite_number(data['delayedPerf']),
        'route_reservation': data['routeReservation'],
        'start_distribution': distribution,
        'itineraries': itineraries,
    }


def parse_course_xml(raw: bytes, *, allow_trafit: bool):
    if not 0 < len(raw) <= MAX_XML_BYTES or b'\0' in raw:
        raise ValueError('Expected a nonempty Course UTF-8 XML file up to 64 MiB')
    allowed_doctypes = {STOCK_DOCTYPE: 'treno'}
    if allow_trafit:
        allowed_doctypes[TRAFIT_DOCTYPE] = 'trafIT'
    headers = [declaration for declaration in allowed_doctypes if declaration in raw]
    if len(headers) > 1:
        raise ValueError('Expected one exchange format and DTD')
    canonical = raw.replace(headers[0], b'', 1) if headers else raw
    if b'<!ENTITY' in canonical.upper() or b'<!DOCTYPE' in canonical.upper():
        raise ValueError('Only a known stock Course DTD declaration is supported')
    try:
        root = ElementTree.fromstring(canonical.decode('utf-8-sig'))
    except (UnicodeError, ElementTree.ParseError) as exc:
        raise ValueError(f'Invalid Course UTF-8 XML: {exc}') from exc
    banks = root.findall('courses')
    if (root.tag not in allowed_doctypes.values() or len(banks) != 1 or root.attrib or
            (headers and allowed_doctypes[headers[0]] != root.tag)):
        raise ValueError('Expected one Course section below a matching stock document root')
    bank = banks[0]
    if bank.attrib or len(bank) > MAX_COURSES:
        raise ValueError('Treno Course section attributes or count are outside the original reader scope')
    require_blank(root.text)
    require_blank(bank.text)
    require_blank(bank.tail)
    courses = []
    seen = set()
    for item in bank:
        course = read_course(item)
        course_id = course['course_id']
        if course_id in seen:
            raise ValueError(f'Duplicate Treno Course ID {course_id!r}')
        seen.add(course_id)
        courses.append(course)
    return courses, [child.tag for child in root if child is not bank], root.tag.casefold()


def parse_treno_courses(raw: bytes):
    courses, other_sections, _ = parse_course_xml(raw, allow_trafit=False)
    return courses, other_sections


class TrenoCourseTools(ArchiveTools):
    def inspect(self, args):
        path = self.path(args.xml.path)
        if path.suffix.casefold() != '.xml':
            raise APIError('TRENO_COURSES_EXTENSION', 'Expected a Treno .xml input file')
        raw = self.secure_bytes(path)
        digest = sha(raw)
        if digest != args.xml.sha256:
            raise APIError('SOURCE_CHANGED', 'Treno Course XML does not match its requested SHA-256')
        try:
            courses, other_sections, input_format = parse_course_xml(raw, allow_trafit=args.exchange_format == 'trafit')
            if input_format != args.exchange_format:
                raise ValueError('The document root differs from the requested original exchange format')
        except ValueError as exc:
            raise APIError('TRENO_COURSES_INVALID', str(exc)[:500]) from exc
        return {
            'source_path': args.xml.path,
            'exchange_format': input_format,
            'source_sha256': digest,
            'course_count': len(courses),
            'itinerary_count': sum(len(course['itineraries']) for course in courses),
            'start_distribution_count': sum(course['start_distribution'] is not None for course in courses),
            'courses': courses[args.offset:args.offset + args.limit],
            'offset': args.offset,
            'limit': args.limit,
            'has_more': args.offset + args.limit < len(courses),
            'other_sections': other_sections,
            'native_application_started': False,
        }


RESERVATION_CODES = {'discrete': 0, 'discrete / moving': 1, 'moving': 2, 'moving (cbtc)': 3}
IMPORT_MAX_COURSES = 256


class VerifyTrenoCourseImport(Input):
    xml: Source
    baseline_courses: Source
    candidate_courses: Source


def course_import_readback(xml_raw: bytes, baseline_raw: bytes, candidate_raw: bytes):
    courses, other_sections, input_format = parse_course_xml(xml_raw, allow_trafit=True)
    if (not 0 < len(courses) <= IMPORT_MAX_COURSES or other_sections or
            any(course['start_distribution'] is not None for course in courses)):
        raise ValueError('Expected bounded additive Course XML without start distributions')
    return course_candidate_readback(courses, baseline_raw, candidate_raw, input_format, protected_slots=(1, 2, 3))


def _same_existing_course(before, after):
    if writer.fingerprint(before) == writer.fingerprint(after):
        return True
    # Stock re-archives the original destNameArray with its own typedstream
    # token sharing. Compare full Course graphs while preserving the catalogs.
    return native_graph_fingerprint(deepcopy(before)) == native_graph_fingerprint(deepcopy(after))


def course_candidate_readback(courses, baseline_raw, candidate_raw, input_format, *, protected_slots):
    baseline, _ = writer.load_next_compatible(baseline_raw)
    candidate, _ = writer.load_next_compatible(candidate_raw)
    before = {writer.string(item.contents[0].value): item for item in catalogs.course_items(baseline)}
    after = {writer.string(item.contents[0].value): item for item in catalogs.course_items(candidate)}
    imports = {course['course_id']: course for course in courses}
    if before.keys() & imports.keys() or after.keys() != before.keys() | imports.keys():
        raise ValueError('Saved Course identities differ from the additive import plan')
    if any(not _same_existing_course(record, after[key]) for key, record in before.items()):
        raise ValueError('An existing Course changed in the candidate')
    if any(writer.fingerprint(baseline.contents[index].value) != writer.fingerprint(candidate.contents[index].value)
           for index in protected_slots):
        raise ValueError('An ancillary Course catalog member changed in the candidate')

    for key, expected in imports.items():
        actual = course_record(after[key])
        desired = {
            'course_id': key,
            'train': expected['train'],
            'itineraries': [item['name'] for item in expected['itineraries']],
            'speed_type': expected['speed_type'],
            'description': expected['description'],
            'comment': expected['comment'],
            'course_type': expected['kind'],
            'acceleration_percent': max(50, min(100, int(expected['on_time_performance_percent']))),
            'delayed_acceleration_percent': max(50, min(100, int(expected['delayed_performance_percent']))),
            'spacing_mode_code': RESERVATION_CODES[expected['route_reservation'].lower()],
        }
        mismatches = [name for name, value in desired.items() if actual[name] != value]
        if not math.isclose(actual['entering_speed_kmh'], expected['entry_speed_kmh'], rel_tol=1e-6, abs_tol=1e-4):
            mismatches.append('entering_speed_kmh')
        if mismatches:
            raise ValueError(f"Imported Course {key!r} differs in {', '.join(mismatches)}")
    return {
        'input_format': input_format,
        'baseline_courses': len(before),
        'candidate_courses': len(after),
        'imported_course_ids': list(imports),
        'imported_itinerary_count': sum(len(course['itineraries']) for course in courses),
        'cold_readback_verified': True,
        'native_application_started': False,
    }


class TrenoCourseImportTools(ArchiveTools):
    def bound_source(self, source, suffix):
        path = self.path(source.path)
        if path.suffix.casefold() != suffix:
            raise APIError('TRENO_COURSE_IMPORT_EXTENSION', f'Expected extension {suffix}')
        raw = self.secure_bytes(path)
        if sha(raw) != source.sha256:
            raise APIError('SOURCE_CHANGED', 'A Treno Course import readback file differs from its SHA-256')
        return raw

    def verify(self, args):
        raw = self.bound_source(args.xml, '.xml')
        baseline = self.bound_source(args.baseline_courses, '.courses')
        candidate = self.bound_source(args.candidate_courses, '.courses')
        try:
            detail = course_import_readback(raw, baseline, candidate)
        except (ValueError, IndexError, AttributeError, TypeError, KeyError, OverflowError) as exc:
            raise APIError('TRENO_COURSE_IMPORT_UNVERIFIED', str(exc)[:500]) from exc
        return {
            **detail,
            'xml_sha256': args.xml.sha256,
            'baseline_sha256': args.baseline_courses.sha256,
            'candidate_sha256': args.candidate_courses.sha256,
        }


def combined_tool_definition(root):
    from .treno_course_distribution_import import VerifyTrenoCourseDistributionImport, TrenoCombinedReadbackTools

    return (
        'opentrack_verify_treno_course_distribution_import',
        'Cold read both original Treno candidate catalogs and reconcile additive Courses, named Distributions, '
        'and the existing first Timetable visits linked by their stock startDistribution fields.',
        VerifyTrenoCourseDistributionImport,
        TrenoCombinedReadbackTools(root).verify_combination,
        True,
        False,
    )


def tool_definitions(root):
    return [
        (
            'opentrack_inspect_treno_courses',
            'Read back original Treno or trafIT Course XML fields and ordered itineraries from a SHA-bound file.',
            InspectTrenoCourses,
            TrenoCourseTools(root).inspect,
            True,
            False,
        ),
        (
            'opentrack_verify_treno_course_import',
            'Cold read a native Treno or trafIT import against its SHA-bound XML and pre/post Course catalogs.',
            VerifyTrenoCourseImport,
            TrenoCourseImportTools(root).verify,
            True,
            False,
        ),
        combined_tool_definition(root),
    ]
