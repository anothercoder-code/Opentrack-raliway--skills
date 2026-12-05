"""Cold read of the stock four-section Export All Treno Data document."""

import re
from typing import Annotated, Literal
from xml.etree import ElementTree

from pydantic import Field, StrictInt

from ..errors import APIError
from .bundle_tools import Source
from .tools import ArchiveTools, Input, sha
from .treno_course_exchange import (
    MAX_COURSES,
    MAX_XML_BYTES,
    STOCK_DOCTYPE,
    finite_number,
    read_course,
    require_blank,
)
from .treno_distribution_exchange import CODES, XML_FIELDS
from .treno_network_exchange import path_key, read_itinerary, read_path


SECTIONS = ('courses', 'distributions', 'itineraries', 'paths')
MAX_ITEMS = 4096
MAX_MEMBERS = 65536
STOCK_NUMBER = re.compile(r'-?[0-9]+\.[0-9]')


class InspectTrenoBundle(Input):
    xml: Source
    section: Literal['courses', 'distributions', 'itineraries', 'paths'] = 'courses'
    offset: Annotated[StrictInt, Field(ge=0)] = 0
    limit: Annotated[StrictInt, Field(ge=1, le=200)] = 50


def read_distribution(element):
    name = element.get('name', '')
    function = element.get('type', '')
    if element.tag != 'distribution' or element.attrib.keys() != {'name', 'type'} or not name or not function:
        raise ValueError('Expected an original Treno distribution name and type')
    require_blank(element.text)
    require_blank(element.tail)
    steps = []
    for step in element:
        if step.tag != 'step' or step.attrib.keys() != set(XML_FIELDS) or len(step):
            raise ValueError('Expected an original Treno distribution step')
        require_blank(step.text)
        require_blank(step.tail)
        values = [step.attrib[key] for key in XML_FIELDS]
        if any(not STOCK_NUMBER.fullmatch(value) for value in values):
            raise ValueError('Treno distribution steps require one decimal place')
        minimum, maximum, percentage = map(finite_number, values)
        steps.append({'lower_s': minimum, 'upper_s': maximum, 'percentage': percentage})
    return {'name': name, 'type': function, 'known_type': function in CODES, 'steps': steps}


def parse_treno_bundle(raw: bytes):
    if not 0 < len(raw) <= MAX_XML_BYTES or b'\0' in raw or raw.count(STOCK_DOCTYPE) != 1:
        raise ValueError('Expected a bounded UTF-8 Treno bundle with the stock DTD declaration')
    canonical = raw.replace(STOCK_DOCTYPE, b'', 1)
    declarations = canonical.upper()
    if b'<!ENTITY' in declarations or b'<!DOCTYPE' in declarations:
        raise ValueError('Only the original Treno DTD declaration is supported')
    try:
        root = ElementTree.fromstring(canonical.decode('utf-8-sig'))
    except (UnicodeError, ElementTree.ParseError) as exc:
        raise ValueError(f'Invalid Treno bundle XML: {exc}') from exc
    if root.tag != 'treno' or root.attrib or tuple(child.tag for child in root) != SECTIONS:
        raise ValueError('Expected one ordered Courses, Distributions, Itineraries and Paths section')
    require_blank(root.text)
    courses, distributions, itineraries, paths = root
    for bank, maximum in zip(root, (MAX_COURSES, MAX_ITEMS, MAX_ITEMS, MAX_ITEMS), strict=True):
        if bank.attrib or len(bank) > maximum:
            raise ValueError(f'Treno {bank.tag} section is outside the reviewed archive bounds')
        require_blank(bank.text)
        require_blank(bank.tail)
    if sum(map(len, distributions)) > MAX_MEMBERS or sum(map(len, itineraries)) > MAX_MEMBERS:
        raise ValueError('Treno bundle exceeds the reviewed Distribution or Itinerary member limit')
    readers = (read_course, read_distribution, read_itinerary, read_path)
    return {bank.tag: [reader(row) for row in bank] for bank, reader in zip(root, readers, strict=True)}


def closure(records):
    courses = records['courses']
    distributions = records['distributions']
    itineraries = records['itineraries']
    paths = records['paths']
    course_ids = {row['course_id'] for row in courses}
    distribution_names = {row['name'] for row in distributions}
    itinerary_names = {row['name'] for row in itineraries}
    path_keys = {path_key(row) for row in paths}
    distribution_refs = [row['start_distribution'] for row in courses if row['start_distribution'] is not None]
    course_itinerary_refs = [ref['name'] for row in courses for ref in row['itineraries']]
    itinerary_paths = [path for itinerary in itineraries for path in itinerary['paths']]
    missing_distributions = sum(name not in distribution_names for name in distribution_refs)
    missing_itineraries = sum(name not in itinerary_names for name in course_itinerary_refs)
    unlisted_paths = sum(path_key(row) not in path_keys for row in itinerary_paths)
    duplicates = {
        'courses': len(courses) - len(course_ids),
        'distributions': len(distributions) - len(distribution_names),
        'itineraries': len(itineraries) - len(itinerary_names),
        'paths': len(paths) - len(path_keys),
    }
    return {
        'start_distribution_references': len(distribution_refs),
        'course_itinerary_references': len(course_itinerary_refs),
        'network_itinerary_path_references': len(itinerary_paths),
        'unresolved_start_distribution_references': missing_distributions,
        'unresolved_course_itinerary_references': missing_itineraries,
        'unlisted_itinerary_path_references': unlisted_paths,
        'duplicate_identities': duplicates,
        'reference_closure_verified': not (
            missing_distributions or missing_itineraries or unlisted_paths or any(duplicates.values())
        ),
        'documentnames': sorted({row['documentname'] for row in (*paths, *itinerary_paths)}),
    }


class TrenoBundleTools(ArchiveTools):
    def inspect(self, args):
        path = self.path(args.xml.path)
        if path.suffix.casefold() != '.xml':
            raise APIError('TRENO_BUNDLE_EXTENSION', 'Expected an original Treno .xml file')
        raw = self.secure_bytes(path)
        digest = sha(raw)
        if digest != args.xml.sha256:
            raise APIError('SOURCE_CHANGED', 'Treno XML differs from the requested SHA-256')
        try:
            records = parse_treno_bundle(raw)
        except ValueError as exc:
            raise APIError('TRENO_BUNDLE_INVALID', str(exc)[:500]) from exc
        page = records[args.section]
        return {
            'source_path': args.xml.path,
            'source_sha256': digest,
            'sections': list(SECTIONS),
            'section_counts': {section: len(rows) for section, rows in records.items()},
            'distribution_steps': sum(len(row['steps']) for row in records['distributions']),
            **closure(records),
            'section': args.section,
            'records': page[args.offset:args.offset + args.limit],
            'offset': args.offset,
            'limit': args.limit,
            'has_more': args.offset + args.limit < len(page),
            'native_application_started': False,
        }


def tool_definitions(root):
    return [(
        'opentrack_inspect_treno_bundle',
        'Cold read all four sections of a SHA-bound original Treno XML and reconcile its internal references.',
        InspectTrenoBundle,
        TrenoBundleTools(root).inspect,
        True,
        False,
    )]
