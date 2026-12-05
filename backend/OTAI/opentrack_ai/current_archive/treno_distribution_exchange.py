"""Treno XML delay distribution exchange using the original native field mapping."""
from html import escape
from typing import Literal
from xml.etree import ElementTree

from pydantic import StrictBool, model_validator

from ..errors import APIError
from . import named_distributions as nd, writer
from .bundle_tools import Source
from .next_tools import Save
from .tools import ArchiveTools, sha


FUNCTIONS = {0: 'negative exponential', 1: 'piecewise linear'}
CODES = {name: code for code, name in FUNCTIONS.items()}
XML_FIELDS = ('from', 'to', 'percentage')


class ExchangeTrenoDistributions(Save):
    action: Literal['import', 'export']
    course_catalog: Source
    xml: Source | None = None
    replace_existing: StrictBool = False

    @model_validator(mode='after')
    def sources(self):
        if self.action == 'import' and self.xml is None:
            raise ValueError('Treno import requires the source XML')
        if self.action == 'export' and (self.xml is not None or self.replace_existing):
            raise ValueError('Treno export uses only the course catalog')
        return self


def parse_xml(raw):
    nd.require(0 < len(raw) <= 20 * 1024 * 1024 and b'\0' not in raw and b'<!ENTITY' not in raw.upper(),
               'Expected bounded Treno XML without entity declarations')
    try:
        root = ElementTree.fromstring(raw)
    except ElementTree.ParseError as exc:
        raise ValueError(f'Invalid Treno XML: {exc}') from exc
    banks = root.findall('distributions')
    nd.require(root.tag == 'treno' and len(banks) == 1, 'Expected one native Treno distributions section')
    records = {}
    for record in banks[0]:
        name, function = record.get('name'), record.get('type')
        nd.require(record.tag == 'distribution' and bool(name and name.strip())
                   and name not in records and function in CODES,
                   'Treno distributions need distinct names and known native function types')
        intervals = []
        for step in record:
            nd.require(step.tag == 'step' and set(step.attrib) == set(XML_FIELDS),
                       'Expected original Treno step with from, to and percentage')
            intervals.append({field: nd.float32(float(step.attrib[key]))
                              for field, key in zip(nd.FIELDS, XML_FIELDS, strict=True)})
        records[name] = (CODES[function], intervals)
    return records


def record_values(record):
    return [list(item.contents[0].values) for item in nd.interval_array(record.contents[2].value)[1]]


def render_xml(archive):
    root, _ = writer.load_next_compatible(archive)
    records = nd.catalog(root)
    rows = ['<?xml version="1.0" encoding="UTF-8"?>', '<!DOCTYPE treno SYSTEM "treno.dtd">',
            '<treno>', '\t<distributions>']
    for name, record in records.items():
        function = FUNCTIONS.get(record.contents[1].value, 'unknown')
        rows.append(f'\t\t<distribution name="{escape(name, quote=True)}" type="{function}">')
        for minimum, maximum, percentage in record_values(record):
            rows.append(f'\t\t\t<step from="{minimum:.1f}" to="{maximum:.1f}" percentage="{percentage:.1f}"/>')
        rows.append('\t\t</distribution>')
    rows.extend(('\t</distributions>', '</treno>', ''))
    return '\n'.join(rows).encode('utf-8'), {'distribution_names': list(records), 'distribution_count': len(records)}


def import_xml(archive, raw, replace_existing):
    records = parse_xml(raw)
    root, stream = writer.load_next_compatible(archive)
    before = nd.catalog(root)
    preserved = {name: writer.fingerprint(record) for name, record in before.items() if name not in records}
    collisions = set(before) & set(records)
    nd.require(not collisions or replace_existing, f'Existing Treno distribution names require replacement: {sorted(collisions)}')
    candidate = root
    for name, (function, intervals) in records.items():
        current = nd.catalog(candidate)
        if name in current:
            nd.exclusive(candidate, current[name])
            candidate = nd._replace_values(candidate, current[name], nd.parse_rows(intervals))
        else:
            candidate = nd.create(candidate, template_name=None, new_name=name, current_class='OTDistribution:1',
                                  mode='new', intervals=intervals, policy='native_setter')
        nd.catalog(candidate)[name].contents[1].value = function
    output = writer.dump_verified(candidate, stream) if records else archive
    saved, _ = writer.load_next_compatible(output)
    actual = nd.catalog(saved)
    nd.require(set(actual) == (set(before) | set(records)), 'Native Treno distribution identities differ on readback')
    for name, (function, intervals) in records.items():
        nd.require(actual[name].contents[1].value == function and record_values(actual[name]) == nd.parse_rows(intervals),
                   f'Native Treno distribution readback differs for {name}')
    nd.require(all(writer.fingerprint(actual[name]) == fingerprint for name, fingerprint in preserved.items()),
               'An unselected delay distribution changed')
    nd.require(all(writer.fingerprint(left.value) == writer.fingerprint(right.value)
                   for left, right in zip(root.contents[1:3], saved.contents[1:3], strict=True))
               and writer.fingerprint(root.contents[4].value) == writer.fingerprint(saved.contents[4].value),
               'A course or incident catalog member changed')
    return output, {'distribution_names': list(records), 'distribution_count': len(records),
                    'replaced_names': sorted(collisions), 'fresh_archive_reload_verified': True}


class TrenoDistributionTools(ArchiveTools):
    def checked_input(self, source, suffix):
        path = self.path(source.path)
        if path.suffix.casefold() != suffix:
            raise APIError('TRENO_DISTRIBUTIONS_EXTENSION', f'Expected an input with extension {suffix}')
        raw = self.secure_bytes(path)
        if sha(raw) != source.sha256:
            raise APIError('SOURCE_CHANGED', 'A Treno exchange input differs from its requested SHA-256')
        return path, raw

    def exchange(self, args):
        catalog_path, archive = self.checked_input(args.course_catalog, '.courses')
        inputs = {catalog_path: archive}
        try:
            if args.action == 'import':
                path, raw = self.checked_input(args.xml, '.xml')
                inputs[path] = raw
                output, detail = import_xml(archive, raw, args.replace_existing)
                suffix = '.courses'
            else:
                output, detail = render_xml(archive)
                suffix = '.xml'
        except (ValueError, IndexError, AttributeError, TypeError, OverflowError) as exc:
            raise APIError('TRENO_DISTRIBUTIONS_INVALID', str(exc)[:500]) from exc
        result = {'action': args.action, 'saved': False, 'preview_only': args.preview_only,
                  'output_sha256': sha(output), 'output_bytes': len(output), **detail}
        if any(self.secure_bytes(path) != raw for path, raw in inputs.items()):
            raise APIError('SOURCE_CHANGED', 'A Treno exchange input changed during preparation')
        if args.preview_only:
            return result
        if self.path(args.target_path).suffix.casefold() != suffix:
            raise APIError('TRENO_DISTRIBUTIONS_EXTENSION', f'Expected a fresh {suffix} target')
        if len(output) > 20 * 1024 * 1024:
            raise APIError('ARCHIVE_SIZE', 'Treno distribution output exceeds 20 MiB')
        return self.save_copy(catalog_path, archive, output, result, args.target_path,
                              additional_inputs={path: raw for path, raw in inputs.items() if path != catalog_path},
                              validate_output=lambda saved: nd.require(saved == output, 'Saved Treno output differs'))


def tool_definitions(root):
    return [('opentrack_exchange_treno_distributions',
             'Import or export original Treno delay distribution XML against a bound .courses catalog.',
             ExchangeTrenoDistributions, TrenoDistributionTools(root).exchange, False, False)]
