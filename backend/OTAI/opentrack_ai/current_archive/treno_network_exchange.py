"""Cold readback of the original Treno Itinerary and Path infrastructure export."""

import re
from typing import Annotated, Literal
from xml.etree import ElementTree

from pydantic import Field, StrictInt

from ..errors import APIError
from .bundle_tools import Source
from .tools import ArchiveTools, Input, sha
from .treno_course_exchange import MAX_XML_BYTES, STOCK_DOCTYPE, require_blank


PATH_FIELDS = frozenset({'name', 'documentname', 'id'})
NATIVE_ID = re.compile(r'0|[1-9][0-9]{0,9}')


class InspectTrenoNetwork(Input):
    xml: Source
    section: Literal['itineraries', 'paths'] = 'itineraries'
    offset: Annotated[StrictInt, Field(ge=0)] = 0
    limit: Annotated[StrictInt, Field(ge=1, le=200)] = 50


def read_path(element):
    if element.tag != 'path' or element.attrib.keys() != PATH_FIELDS or len(element):
        raise ValueError('Expected a stock Treno Path reference')
    require_blank(element.text)
    require_blank(element.tail)
    id_text = element.attrib['id']
    if not NATIVE_ID.fullmatch(id_text) or int(id_text) > 0x7fffffff:
        raise ValueError('Expected a nonnegative original first End ID')
    if not element.attrib['name'] or not element.attrib['documentname']:
        raise ValueError('Expected a named original Path and worksheet')
    return {
        'name': element.attrib['name'],
        'documentname': element.attrib['documentname'],
        'first_end_id': int(id_text),
    }


def read_itinerary(element):
    if element.tag != 'itinerary' or element.attrib.keys() != {'name'} or not element.attrib['name']:
        raise ValueError('Expected a named stock Treno Itinerary')
    require_blank(element.text)
    require_blank(element.tail)
    return {'name': element.attrib['name'], 'paths': [read_path(path) for path in element]}


def parse_treno_network(raw: bytes):
    if not 0 < len(raw) <= MAX_XML_BYTES or b'\0' in raw:
        raise ValueError('Expected a bounded UTF-8 Treno network XML file')
    canonical = raw.replace(STOCK_DOCTYPE, b'', 1)
    declarations = canonical.upper()
    if b'<!ENTITY' in declarations or b'<!DOCTYPE' in declarations:
        raise ValueError('Only the stock Treno DTD declaration is supported')
    try:
        root = ElementTree.fromstring(canonical.decode('utf-8-sig'))
    except (UnicodeError, ElementTree.ParseError) as exc:
        raise ValueError(f'Invalid Treno network XML: {exc}') from exc
    if (root.tag != 'treno' or root.attrib or
            [child.tag for child in root] != ['itineraries', 'paths']):
        raise ValueError('Expected only the original Treno itinerary and path sections in order')
    require_blank(root.text)
    for section in root:
        if section.attrib:
            raise ValueError('Unexpected attributes on a Treno network section')
        require_blank(section.text)
        require_blank(section.tail)
    return [read_itinerary(item) for item in root[0]], [read_path(item) for item in root[1]]


def path_key(row):
    return row['name'], row['documentname'], row['first_end_id']


class TrenoNetworkTools(ArchiveTools):
    def inspect(self, args):
        path = self.path(args.xml.path)
        if path.suffix.casefold() != '.xml':
            raise APIError('TRENO_NETWORK_EXTENSION', 'Expected an original Treno .xml file')
        raw = self.secure_bytes(path)
        digest = sha(raw)
        if digest != args.xml.sha256:
            raise APIError('SOURCE_CHANGED', 'Treno network XML differs from the requested SHA-256')
        try:
            itineraries, paths = parse_treno_network(raw)
        except ValueError as exc:
            raise APIError('TRENO_NETWORK_INVALID', str(exc)[:500]) from exc
        records = itineraries if args.section == 'itineraries' else paths
        registered = {path_key(row) for row in paths}
        reference_count = 0
        unlisted_count = 0
        documentnames = {row['documentname'] for row in paths}
        for itinerary in itineraries:
            for member in itinerary['paths']:
                reference_count += 1
                documentnames.add(member['documentname'])
                unlisted_count += path_key(member) not in registered
        return {
            'source_path': args.xml.path,
            'source_sha256': digest,
            'itinerary_count': len(itineraries),
            'path_count': len(paths),
            'itinerary_path_references': reference_count,
            'unlisted_path_references': unlisted_count,
            'documentnames': sorted(documentnames),
            'section': args.section,
            'records': records[args.offset:args.offset + args.limit],
            'offset': args.offset,
            'limit': args.limit,
            'has_more': args.offset + args.limit < len(records),
            'native_application_started': False,
        }


def tool_definitions(root):
    return [(
        'opentrack_inspect_treno_network',
        'Read a SHA-bound original Treno infrastructure export with ordered Itineraries and Path source End IDs.',
        InspectTrenoNetwork,
        TrenoNetworkTools(root).inspect,
        True,
        False,
    )]
