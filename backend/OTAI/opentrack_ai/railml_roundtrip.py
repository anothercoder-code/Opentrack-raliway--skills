"""Compare exact before and after RailML 2.2 exports without converting them."""

from collections import Counter, defaultdict
from decimal import Decimal
from hashlib import sha256
import json
from typing import Literal
from xml.etree import ElementTree
from xml.parsers import expat

from pydantic import Field, model_validator

from .current_archive.bundle_tools import Source
from .current_archive.infrastructure_railml import railml_path as tag, railml_tracks, railml_tree
from .current_archive.infrastructure_railml_facilities import KINDS, measurement
from .current_archive.railml_timetable_tools import CLOCKS, clock
from .current_archive.tools import ArchiveTools, Input, sha
from .errors import APIError
from .railml_timetable import RailMLTimetableInventory


Section = Literal['tracks', 'track_features', 'platform_edges', 'stations', 'routes', 'trains', 'visits']
SECTIONS = ('tracks', 'track_features', 'platform_edges', 'stations', 'routes', 'trains', 'visits')
FEATURES = ('connection', 'switch', 'crossSection', 'speedChange', 'gradientChange', 'radiusChange', 'stopPost')
MEASUREMENTS = {'pos', 'absPos', 'absPosOffset', 'length', 'height', 'vMax', 'slope', 'radius'}


class RailMLFiles(Input):
    combined: Source | None = None
    infrastructure: Source | None = None
    timetable: Source | None = None

    @model_validator(mode='after')
    def roles(self):
        combined_only = self.combined is not None and self.infrastructure is self.timetable is None
        separate_pair = self.combined is None and self.infrastructure is not None and self.timetable is not None
        if not (combined_only or separate_pair):
            raise ValueError('Supply one combined source or separate infrastructure and timetable sources')
        return self


class CompareRailMLRoundtrip(Input):
    before: RailMLFiles
    after: RailMLFiles
    after_id_to_before_id: dict[str, str] = Field(default_factory=dict, max_length=10000)
    section: Section = 'tracks'
    difference: Literal['all', 'removed', 'added', 'changed', 'unchanged'] = 'all'
    offset: int = Field(default=0, ge=0)
    limit: int = Field(default=20, ge=1, le=100)


def require(condition, message):
    if not condition:
        raise APIError('RAILML_ROUNDTRIP', message)


def exact_group(root, name):
    groups = root.findall(tag(name))
    require(len(groups) == 1, f'Expected one RailML {name} group in the selected input')
    return groups[0]


def xml_ids(roots):
    ids = defaultdict(set)
    for root in roots:
        for node in root.iter():
            if identifier := node.get('id'):
                ids[identifier].add(node.tag)
    return ids


def verify_id_map(mapping, before, after):
    require(all(0 < len(key) <= 200 and 0 < len(value) <= 200 for key, value in mapping.items()),
            'Mapped XML IDs must contain 1–200 characters')
    require(len(set(mapping.values())) == len(mapping), 'Explicit after-to-before IDs must map one-to-one')
    before_ids = xml_ids(before.values())
    after_ids = xml_ids(after.values())
    for current, original in mapping.items():
        require(after_ids[current] & before_ids[original], f'ID map {current!r} → {original!r} has no common XML element type')
        require(original == current or original not in after_ids or original in mapping,
                f'Explicit ID mapping collides with the retained after ID {original!r}')


def decimal_text(value: Decimal):
    return format(value.normalize(), 'f') if value else '0'


class NormalizedRailML:
    def __init__(self, mapping):
        self.mapping = mapping
        self.rows = {name: {} for name in SECTIONS}
        self.unmapped = Counter()
        self.seen_nodes = set()

    def lookup(self, value):
        return self.mapping.get(value, value)

    def insert(self, section, key, payload):
        require(key not in self.rows[section], f'Ambiguous normalized RailML {section} identity {key!r}')
        self.rows[section][key] = payload

    def fields(self, attributes, *, ignore=('id',), node=None):
        values = {}
        for key, value in sorted(attributes.items()):
            if key in ignore:
                continue
            if len(value) > 4096:
                self.unmapped['oversized_attribute'] += 1
                values[key] = {'utf8_sha256': sha256(value.encode('utf-8')).hexdigest(), 'characters': len(value)}
            elif key in ('ref', 'id') or key.endswith('Ref'):
                values[key] = self.lookup(value)
            elif node is not None and key in MEASUREMENTS:
                try:
                    values[key] = decimal_text(measurement(node, key))
                except ValueError:
                    self.unmapped[f'unparsed_measurement:{key}'] += 1
                    values[key] = {'raw': value}
            else:
                values[key] = value
        return values

    def element_fields(self, node, *, ignore=('id',)):
        self.seen_nodes.add(node)
        return self.fields(node.attrib, ignore=ignore, node=node)

    def identifier(self, raw, section):
        if raw and len(raw) <= 200:
            return self.lookup(raw)
        self.unmapped[f'missing_or_oversized_id:{section}'] += 1
        return None

    def infrastructure(self, root, other):
        infra, tracks = railml_tracks(root)
        for track in tracks:
            identity = self.identifier(track.get('id'), 'tracks')
            if identity is None:
                continue
            ends = [track.findall(tag('trackTopology', name)) for name in ('trackBegin', 'trackEnd')]
            require(all(len(group) == 1 for group in ends), f'Track {identity!r} needs exactly one begin and end')
            begin, end = (group[0] for group in ends)
            distance = measurement(end, 'pos') - measurement(begin, 'pos')
            require(distance > 0, f'Track {identity!r} needs a positive length')
            self.insert('tracks', (identity,), {
                'attributes': self.element_fields(track), 'begin': self.element_fields(begin, ignore=()),
                'end': self.element_fields(end, ignore=()), 'length_m': decimal_text(distance),
            })
            container, group = KINDS['platformEdge']
            for platform in track.findall(tag(container, group, 'platformEdge')):
                if platform_id := self.identifier(platform.get('id'), 'platform_edges'):
                    self.insert('platform_edges', (platform_id,), {
                        'track_id': identity, 'attributes': self.element_fields(platform),
                    })
            for kind in FEATURES:
                for feature in track.iter(tag(kind)):
                    if feature_id := self.identifier(feature.get('id'), kind):
                        references = [self.fields(link.attrib, ignore=(), node=link) for link in feature.findall(tag('connection'))]
                        self.insert('track_features', (kind, feature_id), {
                            'track_id': identity, 'attributes': self.element_fields(feature), 'connections': references,
                        })
        for station in infra.findall(tag('operationControlPoints', 'ocp')):
            if station_id := self.identifier(station.get('id'), 'stations'):
                self.insert('stations', (station_id,), self.element_fields(station))
        for parent in (infra, *root.findall(tag('interlocking'))):
            for route in parent.iter(tag('route')):
                if route_id := self.identifier(route.get('id'), 'routes'):
                    elements = sha256()
                    # Child order is retained for literal XML routes. These
                    # definitions do not establish native reservation semantics.
                    def feed(node):
                        payload = [node.tag, self.fields(node.attrib, ignore=(), node=node), (node.text or '').strip()]
                        elements.update(json.dumps(payload, ensure_ascii=False).encode('utf-8'))
                        for child in node:
                            feed(child)
                            elements.update(json.dumps((child.tail or '').strip(), ensure_ascii=False).encode('utf-8'))
                        elements.update(b'\x00')
                    feed(route)
                    self.insert('routes', (route_id,), {'attributes': self.element_fields(route),
                                                       'ordered_xml_sha256': elements.hexdigest()})
                    self.seen_nodes.update(route.iter())
        consumed_containers = {tag(name) for name in (
            'infrastructure', 'tracks', 'trackTopology', 'crossSections', 'trackElements', 'platformEdges',
            'ocsElements', 'switches', 'speedChanges', 'gradientChanges', 'radiusChanges', 'stopPosts',
            'operationControlPoints', 'interlocking', 'routes',
        )}
        inspected = (infra, *root.findall(tag('interlocking')))
        for group in inspected:
            for node in group.iter():
                if node not in self.seen_nodes and node.tag not in consumed_containers:
                    self.unmapped[f'infrastructure_element:{node.tag}'] += 1
                elif node.tag in consumed_containers and node.attrib:
                    self.unmapped[f'infrastructure_container_attributes:{node.tag}'] += len(node.attrib)
                elif node not in self.seen_nodes and (node.text or '').strip():
                    self.unmapped[f'infrastructure_container_text:{node.tag}'] += 1
        selected_root_tags = {tag('infrastructure'), tag('interlocking')}
        if root is other:
            selected_root_tags.update({tag('timetable'), tag('rollingstock')})
        for group in root:
            if group.tag not in selected_root_tags:
                self.unmapped[f'outside_selected_infrastructure:{group.tag}'] += 1

    def timetable(self, root, infrastructure):
        # Compare the timetable projection so the inventory parser's own limit
        # is independent of unrelated bytes in a combined infrastructure export.
        timetable = exact_group(root, 'timetable')
        view = ElementTree.Element(tag('railml'), {'version': '2.2'})
        view.extend([timetable, *root.findall(tag('rollingstock'))])
        inventory = RailMLTimetableInventory().parse(ElementTree.tostring(view, encoding='utf-8'), reject_doctype=True)
        for name, count in inventory.ignored.items():
            self.unmapped[f'timetable_element:{name}'] += count
        for row in inventory.data['diagnostics']:
            self.unmapped[f'timetable_scanner:{row["code"]}'] += 1
        duplicate_ids = sum(1 for values in inventory.ids.values() if len(values) > 1)
        if duplicate_ids:
            self.unmapped['timetable_duplicate_xml_id'] += duplicate_ids
        if root is not infrastructure:
            for group in root:
                if group.tag not in {tag('timetable'), tag('rollingstock')}:
                    self.unmapped[f'outside_selected_timetable:{group.tag}'] += 1
        by_train = defaultdict(list)
        known = {section: Counter(row['id'] for row in inventory.data[section] if row['id'])
                 for section in ('train_parts', 'trains', 'formations')}
        known['stations'] = Counter(identifier for (identifier,) in self.rows['stations'])
        for reference in inventory.data['references']:
            if 'train_order' in reference:
                by_train[reference['train_order']].append({
                    'part_id': self.lookup(reference['target_id']), 'sequence': reference['sequence'],
                })
            target = reference['target_id']
            kind = reference['target_kind']
            if kind == 'stations':
                target = self.lookup(target)
            if known[kind][target] == 0:
                self.unmapped[f'unresolved_reference:{kind}.{reference["attribute"]}'] += 1
            elif known[kind][target] > 1:
                self.unmapped[f'ambiguous_reference:{kind}.{reference["attribute"]}'] += 1
        for row in inventory.data['trains']:
            if train_id := self.identifier(row['id'], 'trains'):
                self.insert('trains', (train_id,), {
                    'attributes': self.fields(row['attributes']), 'ordered_part_refs': by_train[row['document_order']],
                })
        for section in ('formations', 'train_parts', 'train_groups'):
            omitted = sum(len(row['attributes'].keys() - {'id'}) for row in inventory.data[section])
            if omitted:
                self.unmapped[f'unmodeled_timetable_attributes:{section}'] += omitted
        times = defaultdict(list)
        for row in inventory.data['times']:
            attrs = row['attributes']
            values = self.fields(attrs, ignore=('scope', 'arrival', 'departure', 'arrivalDay', 'departureDay'))
            for event in CLOCKS:
                try:
                    values[event + '_s'] = clock(attrs, event)[2]
                except ValueError:
                    self.unmapped[f'unsupported_clock:{event}'] += 1
                    values[event + '_s'] = {'time': attrs.get(event), 'day': attrs.get(event + 'Day')}
            times[row['part_order'], row['row_index']].append({'scope': row['scope'], 'values': values})
        part_ids = Counter(row['id'] for row in inventory.data['train_parts'])
        for row in inventory.data['rows']:
            if part_ids[row['part_id']] != 1:
                self.unmapped['ambiguous_timetable_part_id'] += 1
                continue
            if part_id := self.identifier(row['part_id'], 'visits'):
                key = row['part_order'], row['index']
                self.insert('visits', (part_id, row['index']), {
                    'attributes': self.fields(row['attributes'], ignore=()),
                    'time_blocks': sorted(times[key], key=lambda block: json.dumps(block, sort_keys=True)),
                    'connections': [self.fields(item['attributes'], ignore=()) for item in inventory.connections.get(key, [])],
                })


def field_differences(before, after, prefix=()):
    for field in sorted(before.keys() | after.keys()):
        path = (*prefix, field)
        if field not in after:
            yield {'path': list(path), 'difference': 'removed', 'before': before[field]}
        elif field not in before:
            yield {'path': list(path), 'difference': 'added', 'after': after[field]}
        elif before[field] != after[field]:
            previous, current = before[field], after[field]
            if isinstance(previous, dict) and isinstance(current, dict):
                yield from field_differences(previous, current, path)
            else:
                yield {'path': list(path), 'difference': 'changed', 'before': previous, 'after': current}


def classify(before, after):
    result = {'removed': [], 'added': [], 'changed': [], 'unchanged': []}
    for key in sorted(before.keys() | after.keys()):
        if key not in after:
            kind, row = 'removed', {'before': before[key]}
        elif key not in before:
            kind, row = 'added', {'after': after[key]}
        elif before[key] == after[key]:
            kind, row = 'unchanged', {}
        else:
            kind, row = 'changed', {'fields': list(field_differences(before[key], after[key]))}
        result[kind].append({'key': list(key), 'difference': kind, **row})
    return result


def unmapped_summary(counts):
    return {
        'occurrences': counts.total(), 'distinct_keys': len(counts),
        'counts': dict(sorted(counts.items(), key=lambda row: (-row[1], row[0]))[:100]),
        'has_more_keys': len(counts) > 100,
    }


class RailMLRoundtripTools(ArchiveTools):
    def read_set(self, files):
        specs = {'combined': files.combined} if files.combined else {
            'infrastructure': files.infrastructure, 'timetable': files.timetable,
        }
        blobs, roots = {}, {}
        for name, source in specs.items():
            path = self.path(source.path)
            require(path not in blobs, 'Use the combined source field when both RailML roles use the same file')
            raw = self.secure_bytes(path)
            require(sha(raw) == source.sha256, f'Selected {name} RailML file differs from its expected SHA-256')
            try:
                roots[name] = railml_tree(raw)
            except expat.ExpatError as exc:
                raise APIError('RAILML_ROUNDTRIP', f'Malformed RailML input {source.path!r}', str(exc)) from exc
            blobs[path] = raw
        return blobs, roots

    def compare(self, args):
        original_bytes, original_xml = self.read_set(args.before)
        exported_bytes, exported_xml = self.read_set(args.after)
        verify_id_map(args.after_id_to_before_id, original_xml, exported_xml)
        compared = []
        for xml, mapping in ((original_xml, {}), (exported_xml, args.after_id_to_before_id)):
            infra = xml['infrastructure'] if 'combined' not in xml else xml['combined']
            timetable = xml['timetable'] if 'combined' not in xml else infra
            inventory = NormalizedRailML(mapping)
            inventory.infrastructure(infra, timetable)
            inventory.timetable(timetable, infra)
            compared.append(inventory)
        before, after = compared
        summary = {}
        for section in SECTIONS:
            differences = classify(before.rows[section], after.rows[section])
            summary[section] = {kind: len(rows) for kind, rows in differences.items()}
            if section == args.section:
                selected = [row for rows in differences.values() for row in rows] if args.difference == 'all' else differences[args.difference]
        for sources in (original_bytes, exported_bytes):
            require(all(self.secure_bytes(path) == raw for path, raw in sources.items()),
                    'A selected RailML XML changed during comparison')
        return {
            'scope': 'supplied RailML 2.2 export comparison',
            'before': args.before.model_dump(exclude_none=True), 'after': args.after.model_dump(exclude_none=True),
            'explicit_xml_id_mapping_count': len(args.after_id_to_before_id),
            'identity_basis': 'exact XML IDs, explicit aliases, and zero-based visit index within a trainPart',
            'summary': summary,
            'section': args.section, 'difference': args.difference,
            'offset': args.offset, 'limit': args.limit, 'total': len(selected),
            'items': selected[args.offset:args.offset + args.limit],
            'unmapped': {'before': unmapped_summary(before.unmapped), 'after': unmapped_summary(after.unmapped)},
            'routes_scope': 'literal XML route records where present, with native Route or interlocking parity outside scope',
            'native_acceptance': 'not_run',
        }


def tool_definitions(root):
    return [(
        'opentrack_compare_railml_roundtrip',
        'Compare normalized track, platform edge, literal route XML and timetable visit records across two SHA-bound '
        'RailML 2.2 exports. Reports paged differences and unmapped content, with no conversion or native execution.',
        CompareRailMLRoundtrip, RailMLRoundtripTools(root).compare, True, False,
    )]
