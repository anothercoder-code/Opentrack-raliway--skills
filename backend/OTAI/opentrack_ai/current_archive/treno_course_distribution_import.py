"""Independent readback for the two files written by the stock combined Treno import."""

from copy import deepcopy
from xml.etree import ElementTree

from ..errors import APIError
from . import named_distributions as nd, writer
from .bundle_tools import Source
from .course_factories import timetable
from .graph_references import reference_inventory
from .native_archive_readback import native_graph_fingerprint
from .tools import Input
from .treno_course_exchange import (
    IMPORT_MAX_COURSES, MAX_ITINERARIES, STOCK_DOCTYPE, TrenoCourseImportTools,
    course_candidate_readback, finite_number, parse_course_xml, require_blank,
)
from .treno_distribution_exchange import CODES, XML_FIELDS, record_values


class VerifyTrenoCourseDistributionImport(Input):
    xml: Source
    baseline_courses: Source
    baseline_timetable: Source
    candidate_courses: Source
    candidate_timetable: Source


def parse_combined_source(raw):
    courses, sections, exchange = parse_course_xml(raw, allow_trafit=False)
    nd.require(exchange == 'treno' and sections == ['distributions'] and 0 < len(courses) <= IMPORT_MAX_COURSES,
               'Expected exactly one nonempty Courses bank plus one Distributions bank in Treno XML')
    root = ElementTree.fromstring(raw.replace(STOCK_DOCTYPE, b'', 1).decode('utf-8-sig'))
    bank = root.find('distributions')
    nd.require(not bank.attrib and len(bank) <= IMPORT_MAX_COURSES,
               'Expected one bounded unadorned Distributions bank')
    require_blank(bank.text)
    require_blank(bank.tail)
    distributions = {}
    for item in bank:
        attrs = item.attrib
        name, function = attrs.get('name', ''), attrs.get('type', '')
        nd.require(item.tag == 'distribution' and set(attrs) == {'name', 'type'} and name.strip()
                   and name not in distributions and function in CODES and 0 < len(item) <= MAX_ITINERARIES,
                   'Expected a unique named native Distribution with a reviewed function and steps')
        require_blank(item.text)
        require_blank(item.tail)
        steps = []
        for step in item:
            nd.require(step.tag == 'step' and not len(step) and set(step.attrib) == set(XML_FIELDS),
                       'Expected one native Distribution step with from, to and percentage')
            require_blank(step.text)
            require_blank(step.tail)
            row = [nd.float32(finite_number(step.attrib[key])) for key in XML_FIELDS]
            nd.require(0 <= row[0] <= row[1] and 0 <= row[2] <= 100, 'Unsupported native Distribution step bounds')
            steps.append(row)
        distributions[name] = (CODES[function], steps)
    links = {}
    for course in courses:
        name = course['start_distribution']
        course_id = course['course_id']
        nd.require('#' not in course_id, 'Combined Treno Course ID cannot contain the Timetable key separator')
        if name is not None:
            nd.require(name in distributions, f'Course {course_id!r} must reference a Distribution from the same XML')
            links[course_id] = name
    return courses, distributions, links


def _same_archived_record(before, after):
    if writer.fingerprint(before) == writer.fingerprint(after):
        return True
    # Stock may rebuild typedstream tokens while preserving the record graph.
    return native_graph_fingerprint(deepcopy(before)) == native_graph_fingerprint(deepcopy(after))


def _read_distributions(before_blob, after_blob, expected):
    before, _ = writer.load_next_compatible(before_blob)
    after, _ = writer.load_next_compatible(after_blob)
    before_items = nd.catalog(before)
    after_items = nd.catalog(after)
    nd.require(not before_items.keys() & expected.keys() and after_items.keys() == before_items.keys() | expected.keys(),
               'The native Distribution identities differ from the additive plan')
    nd.require(all(_same_archived_record(row, after_items[name]) for name, row in before_items.items()),
               'A preexisting Distribution was modified')
    for name, (function, steps) in expected.items():
        record = after_items[name]
        nd.require(record.contents[1].value == function and record_values(record) == steps,
                   f'Native Distribution {name!r} differs in function or ordered steps')


def _distribution_name(row):
    value = row.contents[16].value
    return writer.string(value) if value is not None else ''


def require_empty_unlinked_first_visit(row, key):
    # Stock sets the field to an empty NSString on Course import even when the XML omits it.
    nd.require(row is None or writer.string(row.contents[16].value) == '',
               f'Course without startDistribution would overwrite a nonempty or unset Distribution at {key}')


def _read_timetable(before_blob, after_blob, expected_links, courses):
    before, _ = writer.load_next_compatible(before_blob)
    after, _ = writer.load_next_compatible(after_blob)
    old, candidate = timetable(before), timetable(after)
    nd.require(old.keys() == candidate.keys(), 'Native Timetable records were added or removed')
    _, counts_old = reference_inventory(before)
    _, counts_candidate = reference_inventory(after)
    linked_keys = {course + '#0': distribution for course, distribution in expected_links.items()}
    for course in courses:
        key = course['course_id'] + '#0'
        if key in linked_keys:
            nd.require(key in old, f'Imported Course with startDistribution requires a first visit: {key}')
        else:
            require_empty_unlinked_first_visit(old.get(key), key)
    for key, distribution in linked_keys.items():
        original, revised = old[key], candidate[key]
        nd.require(counts_old[id(original)] == 1 and counts_candidate[id(revised)] == 1
                   and not _distribution_name(original) and _distribution_name(revised) == distribution,
                   f'Original Timetable #0 Distribution cache does not match the reviewed change at {key}')
        # Compare the whole remaining typedstream graph with the exact field masked in both graphs.
        original.contents[16].value = None
        revised.contents[16].value = None
    nd.require(all(_same_archived_record(row, candidate[key]) for key, row in old.items()),
               'A field outside the selected first-visit Distribution values changed')


def combined_import_readback(xml_raw, baseline_courses, baseline_timetable, candidate_courses, candidate_timetable):
    courses, distributions, links = parse_combined_source(xml_raw)
    course_report = course_candidate_readback(
        courses, baseline_courses, candidate_courses, 'treno', protected_slots=(1, 2),
    )
    _read_distributions(baseline_courses, candidate_courses, distributions)
    _read_timetable(baseline_timetable, candidate_timetable, links, courses)
    return {
        **course_report,
        'imported_distribution_names': list(distributions),
        'linked_course_start_distributions': links,
        'courses_catalog_readback_verified': True,
        'timetable_catalog_readback_verified': True,
        'original_execution_proven_by_readback': False,
    }


class TrenoCombinedReadbackTools(TrenoCourseImportTools):
    def verify_combination(self, args):
        sources = {
            'xml': (args.xml, '.xml'),
            'baseline_courses': (args.baseline_courses, '.courses'),
            'baseline_timetable': (args.baseline_timetable, '.timetable'),
            'candidate_courses': (args.candidate_courses, '.courses'),
            'candidate_timetable': (args.candidate_timetable, '.timetable'),
        }
        try:
            report = combined_import_readback(*(self.bound_source(source, suffix) for source, suffix in sources.values()))
        except (ValueError, KeyError, TypeError, IndexError, AttributeError, OverflowError, ElementTree.ParseError) as exc:
            raise APIError('TRENO_COMBINED_READBACK_REJECTED', str(exc)[:500]) from exc
        return {**report, 'sha256': {name: source.sha256 for name, (source, _) in sources.items()}}
