"""Exchange reviewed AePlan XML through the stock converter and licensed worksheet session."""

from collections import Counter
from hashlib import md5
import json
import math
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
from typing import Annotated, Literal
from xml.parsers import expat

from pydantic import Field, StrictStr, model_validator

from .current_archive import route_factory, writer
from .current_archive.bundle_tools import Source
from .current_archive.gmodel_materialization import absent, edge_speeds, integer, label
from .current_archive.infrastructure_railml import MAX_MEMBER_BYTES, archive_list, finite, gmodel_graph, gmodel_inventory
from .current_archive.infrastructure_railml_tools import BRIDGE, BRIDGE_SHA256, BRIDGE_VERSION, JVM_OPTION_ENV
from .current_archive.infrastructure_railml_tools import bridge_resource, java_executable
from .current_archive.movement_application_tools import unique_json_keys
from .current_archive.next_tools import Save
from .current_archive.project_candidate_publication import ProjectSave, project_target
from .current_archive.tools import ArchiveTools, Input, sha
from .current_archive.windows_publish import publish_project
from .errors import APIError
from .json_safe import checked_json
from .license_authorization import plain_path, require_authorization
from .native_execution import read_bounded
from .runtime_gmodel_tools import _readback, _snapshot_by_id
from .runtime_throat_tools import _load_bridge


class ImportNativeAePlan(ProjectSave):
    source: Source
    allow_native_launch: Literal[True]


class ExportNativeAePlan(Save):
    original_aeplan: Source
    mapping: Source
    worksheet: Source
    allow_native_launch: Literal[True]


class PrepareNativeAePlanSave(ProjectSave):
    original_aeplan: Source
    mapping: Source
    worksheet: Source
    replacement: Source
    allow_native_launch: Literal[True]
    review_sha256: Annotated[StrictStr, Field(pattern=r'^[a-f0-9]{64}$')] | None = None

    @model_validator(mode='after')
    def require_review_for_publication(self):
        if not self.preview_only and self.review_sha256 is None:
            raise ValueError('Publishing a replacement package requires its exact preview review SHA-256')
        return self


ApplyDigest = Annotated[StrictStr, Field(pattern=r'^[0-9a-f]{64}$')]


class ApplyNativeAePlanSave(Input):
    package_manifest: Source
    expected_review_sha256: ApplyDigest
    expected_source_sha256: ApplyDigest
    expected_replacement_sha256: ApplyDigest
    confirm_apply: Literal[True]


def _need(condition, message):
    if not condition:
        raise ValueError(message)


def _xml_inventory(raw):
    _need(0 < len(raw) <= MAX_MEMBER_BYTES, 'AePlan XML must be nonempty and bounded')
    parser = expat.ParserCreate(namespace_separator='}')
    stack, sections = [], []
    classes, header = Counter(), {}
    wanted = ('AePlanVersion', 'FileGenerationDate', 'FileGenerationTime')
    elements = 0

    def start(qualified, attributes):
        nonlocal elements
        tag = qualified.rsplit('}', 1)[-1]
        stack.append(tag)
        elements += 1
        depth = len(stack)
        _need(depth <= 64 and elements <= 250000 and len(attributes) <= 128,
              'AePlan XML exceeds the supported structure limits')
        if depth == 1:
            _need(tag == 'AePlan', 'Expected the original AePlan project XML root')
        elif depth == 2:
            _need(len(sections) < 2 and tag == ('Header', 'Data')[len(sections)],
                  'The AePlan Header and Data sections must occur once, in native order')
            sections.append(tag)
        elif stack[1] == 'Header':
            _need(depth == 3 and tag in wanted and tag not in header, 'Unexpected or repeated AePlan header field')
            header[tag] = ''
        elif tag == 'Instance':
            kind = attributes.get('ClassName')
            _need(kind and len(kind) <= 200, 'Every AePlan Instance requires its ClassName')
            classes[kind] += 1

    def characters(text):
        if len(stack) == 3 and stack[1] == 'Header':
            tag = stack[-1]
            _need(len(header[tag]) + len(text) <= 200, 'AePlan header field exceeds the reviewed length')
            header[tag] += text

    def blocked(*_):
        raise ValueError('AePlan input must omit DTDs, entity declarations and executable XML instructions')

    parser.StartElementHandler = start
    parser.EndElementHandler = lambda _: stack.pop()
    parser.CharacterDataHandler = characters
    parser.StartDoctypeDeclHandler = blocked
    parser.EntityDeclHandler = blocked
    parser.ExternalEntityRefHandler = blocked
    parser.ProcessingInstructionHandler = blocked
    parser.SetParamEntityParsing(expat.XML_PARAM_ENTITY_PARSING_NEVER)
    parser.Parse(raw, True)
    _need(sections == ['Header', 'Data'] and set(header) == set(wanted)
          and all(value.strip() for value in header.values())
          and classes['AePlan.ProjectDb.CProjectDb'] == 1
          and classes['AePlan.ProjectDb.TrackPlanModel.CTrackPlanModel'] >= 1
          and classes['AePlan.ProjectDb.TrackPlanModel.CTrackSegment'] >= 1,
          'Expected one source AePlan project and an actual track plan with track segments')
    return {'version': header['AePlanVersion'].strip(), 'xml_elements': elements,
            'instance_classes': dict(sorted(classes.items()))}


def _mapping_inventory(raw, source_name, absolute_names=()):
    _need(0 < len(raw) <= MAX_MEMBER_BYTES, 'The original AePlan map is empty or oversized')
    lines = raw.decode('utf-8').splitlines()
    # The original map header hashes the first CLI argument text. The actual
    # source file is separately bound with SHA-256 before and after the operation.
    _need(lines, 'The native AePlan map does not contain its original path key')
    arguments = dict.fromkeys((source_name, *absolute_names))
    matched = [name for name in arguments if name.isascii()
               and md5(name.encode('ascii'), usedforsecurity=False).hexdigest() == lines[0].lower()]
    _need(len(matched) == 1, 'The native AePlan map does not match the reviewed source identity')
    mapped = {}
    for row in lines[1:]:
        original, separator, target = row.partition(' -> ')
        _need(separator and original and target and ' -> ' not in target and '\0' not in row
              and original not in mapped, 'The native AePlan map has an invalid or repeated source identity')
        mapped[original] = target
    _need(mapped, 'The original AePlan converter produced no mapped identities')
    association_bytes = '\n'.join(f'{key} -> {value}' for key, value in sorted(mapped.items())).encode('utf-8')
    return {'mapped_source_identities': len(mapped), 'original_path_key': lines[0],
            'source_cli_argument': matched[0], 'mapping_associations_sha256': sha(association_bytes)}


def _same_map(first, second):
    return all(first[key] == second[key] for key in ('mapped_source_identities', 'mapping_associations_sha256'))


def _read_original_mode(client, session, handle=None):
    params = {} if handle is None else {'doc_handle': handle}
    status = client.call('native_aeplan_mode', params)
    pid = (session.session_info or {}).get('pid')
    if (type(pid) is not int or pid <= 0 or status.get('process_id') != pid
            or any(status.get(field) is not True for field in ('aeplan_mode', 'licensed', 'eligible'))
            or (handle is not None and status.get('doc_handle') != handle)):
        raise APIError('NATIVE_AEPLAN_MODE_REQUIRED', 'The same owned original process must report licensed AePlan mode')
    return status


def _stage_files(stage, files):
    for name, blob in files.items():
        with (stage / name).open('xb') as stream:
            stream.write(blob)


def _run_converter(stage, java, command, names):
    environment = {key: value for key, value in os.environ.items() if key.upper() not in JVM_OPTION_ENV}
    options = [
        '-Xmx512m', '-Djava.io.tmpdir=.', '-Djava.awt.headless=true', '-Dfile.encoding=UTF-8',
        '-Duser.language=en', '-Duser.country=US', '-Djavax.xml.accessExternalDTD=', '-Djavax.xml.accessExternalSchema=',
    ]
    try:
        with (stage / 'converter-out.log').open('x+b') as out, (stage / 'converter-err.log').open('x+b') as err:
            completed = subprocess.run(
                [str(java), *options, '-jar', BRIDGE.name, command, *names],
                cwd=stage, env=environment, stdin=subprocess.DEVNULL, stdout=out, stderr=err,
                timeout=90, creationflags=subprocess.CREATE_NO_WINDOW,
            )
            err.seek(max(0, err.tell() - 32768))
            lines = [line.strip() for line in err.read().decode('utf-8', errors='replace').splitlines() if line.strip()]
            out.seek(max(0, out.tell() - 32768))
            summary = out.read().decode('utf-8', errors='replace').splitlines()
    except subprocess.TimeoutExpired as exc:
        raise APIError('NATIVE_AEPLAN_TIMEOUT', 'The original AePlan converter exceeded 90 seconds') from exc
    if completed.returncode != 0 or not lines or lines[-1] != 'ok':
        raise APIError('NATIVE_AEPLAN_CONVERSION', 'The original converter did not report complete conversion',
                       {'command': command, 'exit_code': completed.returncode})
    receipt = {'exit_code': completed.returncode, 'original_ok_marker': True}
    if command == 'p2a':
        for native_label, field in (('Total changes', 'native_changes'), ('Total warnings', 'native_warnings')):
            values = [int(match[1]) for line in summary
                      if (match := re.fullmatch(rf'{native_label}: ([0-9]+)', line.strip()))]
            _need(len(values) == 1, 'The original p2a did not report a unique update summary')
            receipt[field] = values[0]
    return receipt


def _run_a2p(stage, java, source_name, target_name, raw, jar):
    _stage_files(stage, {BRIDGE.name: jar, source_name: raw})
    receipt = _run_converter(stage, java, 'a2p', (source_name, target_name))
    _need(read_bounded(stage / source_name, MAX_MEMBER_BYTES) == raw, 'Original AePlan input changed during conversion')
    return receipt


def _gmodel_profile(raw):
    return _gmodel_exchange_profile(raw)[:3]


def _gmodel_exchange_profile(raw):
    model, _, graphics = gmodel_graph(raw)
    kinds = {'OTEndModel', 'OTConnModel', 'OTEdgeModel', 'OTElement', 'OTSignalModel', 'OTStationModel'}
    ids = {key: integer(row.get('identification'), 'graphic ID') for key, row in graphics.items()
           if row['isa'] in kinds}
    _need(len(set(ids.values())) == len(ids) and all(ident >= 0 for ident in ids.values()),
          'Duplicate or invalid GModel graphic identities')
    topology, gradients, speeds, kilometres, tunnels, signals = {}, {}, {}, {}, {}, {}
    for key, ident in ids.items():
        row = graphics[key]
        kind = row['isa']
        links = ()
        if kind in ('OTEndModel', 'OTConnModel'):
            attached = tuple(None if absent(row.get(field)) else ids[row[field]]
                             for field in ('firstEdge', 'secondEdge', 'signal', 'station', 'element'))
            links = (integer(row.get('idOfRelated', '-1'), 'related End'), *attached)
            kilometres[ident] = finite(row.get('locality', '-99999'), 'End kilometre point')
        elif kind == 'OTElement':
            links = tuple(sorted(ids[ref] for ref in archive_list(model, row.get('ends'))))
        elif kind == 'OTSignalModel':
            owner = row.get('end')
            _need(isinstance(owner, str) and owner in ids and graphics[owner]['isa'] in ('OTEndModel', 'OTConnModel')
                  and graphics[owner].get('signal') == key, f'Signal {ident} lacks its reciprocal mapped End')
            links = (ids[owner],)
            name = row.get('signalName')
            name_ref = model.get(name) if type(name) is str else None
            if isinstance(name_ref, dict) and name_ref.get('isa') in ('NSString', 'NSMutableString'):
                name = name_ref.get('string')
            _need(absent(name) or isinstance(name, str), f'Expected a scalar name for Signal {ident}')
            signals[ident] = (
                '' if absent(name) else str(name),
                integer(row.get('signalType', '46'), 'Signal type'),
                integer(row.get('mainSignalType', '4'), 'Main signal role'),
                integer(row.get('signalSight', '400'), 'Signal sight'),
                bool(integer(row.get('anInt', '0'), 'Signal flags') & 2),
            )
        elif kind == 'OTEdgeModel':
            links = (ids[row['end1']], ids[row['end2']], finite(row.get('length'), 'Edge length'),
                     finite(row.get('radius', '0'), 'Edge radius'))
            gradients[ident] = finite(row.get('gradient', '0'), 'Edge gradient')
            limits, missing = edge_speeds(model, row, (None,))
            speeds[ident] = () if missing else tuple(sorted(
                (limit['train_type'], limit['speed12_kmh'], limit['speed21_kmh']) for limit in limits
            ))
            track_type = integer(row.get('trackType', '1'), 'Edge track type')
            tunnel_area = finite(row.get('crossSectionTunnel_m2', '0'), 'Edge tunnel cross-section')
            _need(track_type >= 0 and tunnel_area >= 0, f'Invalid tunnel attributes on Edge {ident}')
            # The bundled converter treats track types 0 and 1 as open track.
            tunnels[ident] = (track_type, tunnel_area if track_type > 1 else 0.0)
        topology[ident] = (kind, links)
    _need(gradients, 'The reviewed source does not contain physical Edges')
    return topology, gradients, speeds, kilometres, tunnels, signals


def _same_saved_float(first, second):
    return math.isclose(first, second, rel_tol=0.0, abs_tol=0.00001)


def _same_tunnel(first, second):
    return first[0] == second[0] and _same_saved_float(first[1], second[1])


def _checked_updates(original, active, readback):
    original_topology, old_gradients, old_speeds, old_kilometres, old_tunnels, old_signals = original
    active_topology, gradients, speeds, kilometres, tunnels, signals = active
    returned_topology, returned_gradients, returned_speeds, returned_kilometres, returned_tunnels, returned_signals = readback
    _need(original_topology == active_topology == returned_topology,
          'The original AePlan, active worksheet and reimport must retain the same graphic identities and track topology')
    missed_gradient = [ident for ident, value in gradients.items() if not _same_saved_float(value, returned_gradients[ident])]
    missed_speed = [ident for ident in speeds if speeds[ident] != returned_speeds[ident]]
    missed_kilometre = [ident for ident, value in kilometres.items()
                        if not _same_saved_float(value, returned_kilometres[ident])]
    missed_tunnel = sorted(ident for ident, value in tunnels.items()
                           if not _same_tunnel(value, returned_tunnels[ident]))
    missed_signal = sorted(ident for ident, value in signals.items() if value != returned_signals[ident])
    _need(not missed_gradient and not missed_speed,
          f'p2a did not reproduce the active gradient or directional speed on Edges '
          f'{sorted(set(missed_gradient + missed_speed))[:16]}')
    _need(not missed_kilometre, f'p2a did not reproduce the active kilometre point on Ends {missed_kilometre[:16]}')
    _need(not missed_tunnel,
          f'p2a did not reproduce the active track type or tunnel cross-section on Edges {missed_tunnel[:16]}')
    _need(not missed_signal, f'p2a did not reproduce the active name, type, role, sight or virtual flag on Signals '
          f'{missed_signal[:16]}')
    return {
        'verified_edge_count': len(gradients),
        'gradient_updated_edge_ids': sorted(ident for ident, value in gradients.items()
                                            if not _same_saved_float(value, old_gradients[ident])),
        'speed_updated_edge_ids': sorted(ident for ident in speeds if speeds[ident] != old_speeds[ident]),
        'verified_kilometre_end_count': len(kilometres),
        'kilometre_updated_end_ids': sorted(ident for ident, value in kilometres.items()
                                            if not _same_saved_float(value, old_kilometres[ident])),
        'verified_tunnel_edge_count': len(tunnels),
        'tunnel_updated_edge_ids': sorted(ident for ident, value in tunnels.items()
                                          if not _same_tunnel(value, old_tunnels[ident])),
        'verified_signal_count': len(signals),
        'signal_updated_ids': sorted(ident for ident, value in signals.items() if value != old_signals[ident]),
        'same_mapped_track_topology': True,
    }


def _capture_active_gmodel(bridge, client, session, path, workspace, raw):
    checksum = sha(raw)
    if path.suffix.casefold() == '.opentrack':
        client.open_document(path, open_without_images=False)
        binding = client.adopt_open_worksheet(path, checksum, require_dirty=False)
    else:
        binding = client.open_gmodel_document(path, checksum)
    _need(binding.get('source_sha256') == checksum and binding.get('dirty') is False,
          'The original did not open the exact unchanged worksheet')
    handle = binding['doc_handle']
    snapshot = client.snapshot_graph(handle)
    try:
        active = _read_original_mode(client, session, handle)
    except bridge.BridgeError as exc:
        if exc.code != 'NATIVE_AEPLAN_WORKSHEET_CHANGED':
            raise
        edges = snapshot['edges']
        _need(edges, 'The original AePlan worksheet must contain a physical Edge')
        located = client.locate_worksheet_graphics(handle, [edges[0]['id']])
        cleared = client.locate_worksheet_graphics(handle, clear=True)
        _need(not located['dirty'] and not cleared['dirty'], 'Activating the AePlan worksheet changed its saved state')
        active = _read_original_mode(client, session, handle)
    _need(active.get('dirty') is False, 'The original active worksheet differs from its clean reviewed state')
    _need(not bridge.verify_snapshot_invariants(snapshot), 'The native AePlan worksheet graph is inconsistent')
    staged = workspace / 'active-gmodel.plist'
    receipt = client.checkpoint_open_worksheet(handle, staged, checksum, archive_format='gmodel')
    exported = read_bounded(staged, MAX_MEMBER_BYTES)
    _need(receipt.get('live_sha256') == sha(exported) and receipt.get('archive_format') == 'gmodel'
          and receipt.get('doc_handle') == handle and receipt.get('doc_epoch') == active['doc_epoch']
          and receipt.get('source_sha256') == checksum and receipt.get('dirty') is False,
          'The native GMArchiver export or document identity differs from its receipt')
    return active, snapshot, exported, _readback(exported, snapshot)


def _reviewed_xml(raw):
    # Stock f/b writes these two transient values in the Header. All other
    # bytes, including data, formatting and ordering, remain in the comparison.
    _xml_inventory(raw)
    headers = list(re.finditer(rb'<Header>.*?</Header>', raw, re.DOTALL))
    _need(len(headers) == 1, 'Expected exactly one stock AePlan XML Header')
    header, = headers
    stable = header[0]
    for field, value in ((b'FileGenerationDate', rb'[0-9]{2}/[0-9]{2}/[0-9]{4}'),
                         (b'FileGenerationTime', rb'[0-9]{2}:[0-9]{2}:[0-9]{2}')):
        pattern = rb'(<' + field + rb'>)' + value + rb'(</' + field + rb'>)'
        stable, count = re.subn(pattern, rb'\1[original-generation-time]\2', stable)
        _need(count == 1, 'Expected a single original date and time field in the AePlan XML Header')
    return raw[:header.start()] + stable + raw[header.end():]


def _saved_import_origin(raw, worksheet, template):
    if worksheet.suffix.casefold() == '.opentrack':
        root, _ = writer.load_next_compatible(raw)
        route_factory.document(root)
        fields = root.contents[-2:]
        _need(all(field.encodings == [b'@'] for field in fields), 'Unexpected native worksheet import metadata layout')
        filename, origin = ('' if field.value is None else writer.string(field.value) for field in fields)
    else:
        model, doc, _ = gmodel_graph(raw)
        fields = []
        for key in ('importFileName', 'importSource'):
            value = doc.get(key)
            reference = model.get(value) if isinstance(value, str) else None
            if isinstance(reference, dict) and reference.get('isa') in ('NSString', 'NSMutableString'):
                value = reference.get('string')
            fields.append(label(value))
        filename, origin = fields
    if filename:
        recorded = Path(filename)
        _need(recorded.is_absolute() and '..' not in recorded.parts and recorded == template,
              'The worksheet recorded an original import path different from the selected AePlan file')
    _need(not origin or origin == 'AePlan', 'The worksheet records a different original import format')
    return {
        'method': 'stock_recorded_import_file' if filename else 'explicit_reviewed_aeplan_target',
        'recorded_import_file': filename or None, 'recorded_import_source': origin or None,
        'stock_in_place_save_target_correlated': bool(filename),
    }


def _next_stock_backup(template):
    names = {path.name.casefold() for path in template.parent.iterdir()}
    for ordinal in range(1, len(names) + 2):
        name = f'{template.name}.{ordinal}.backup'
        if name.casefold() not in names:
            return name
    raise AssertionError('The finite directory inventory did not yield a free stock backup name')


def _saved_signal_count(worksheet, raw):
    if worksheet.suffix.casefold() == '.opentrack':
        root, _ = writer.load_next_compatible(raw)
        models, _ = route_factory.document(root)
        return sum(writer.kind(model) == 'OTSignalModel' for model in models)
    _, _, graphics = gmodel_graph(raw)
    return sum(row['isa'] == 'OTSignalModel' for row in graphics.values())


def _json_bytes(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':'), allow_nan=False).encode('utf-8')


class AePlanTools(ArchiveTools):
    def __init__(self, root, *, allow_apply=False):
        super().__init__(root)
        self.allow_apply = allow_apply

    def _require_runtime(self):
        if os.name != 'nt':
            raise APIError('NATIVE_AEPLAN_UNAVAILABLE', 'The reviewed AePlan workflow requires Windows OpenTrack')
        authorization = require_authorization(self.root)
        if not plain_path(self.root / BRIDGE):
            raise APIError('NATIVE_AEPLAN_UNAVAILABLE', 'The original converter path must be local and non-reparse')
        bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
        launcher = bridge_root / 'out/ot-runtime-bridge.exe'
        stock = self.root / 'OpenTrack.app/OpenTrack.exe'
        if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
            raise APIError('NATIVE_AEPLAN_UNAVAILABLE', 'Use the built bridge and the installed original OpenTrack')
        bridge = _load_bridge(bridge_root / 'python')
        return bridge, launcher, stock, bridge_resource(self.root), java_executable(), authorization['record_sha256']

    def _recheck(self, inputs, jar, authorization_sha):
        if (require_authorization(self.root)['record_sha256'] != authorization_sha
                or any(self.secure_bytes(path) != raw for path, raw in inputs.items())
                or not plain_path(self.root / BRIDGE) or bridge_resource(self.root) != jar):
            raise APIError('SOURCE_CHANGED', 'An AePlan input, original converter or user authorization changed')

    def convert(self, args):
        bridge, launcher, stock, jar, java, authorization = self._require_runtime()
        source = self.path(args.source.path)
        target = project_target(self, args)
        if (source.suffix.casefold() not in ('.aeplan', '.xml')
                or not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_. -]{0,199}', source.name)):
            raise APIError('NATIVE_AEPLAN_SOURCE', 'Use a reviewed original .aeplan or .xml with a printable basename')
        if target is not None and (not target.parent.is_dir() or target.exists() or not plain_path(target)):
            raise APIError('NATIVE_AEPLAN_TARGET', 'Use a fresh local directory in an existing non-reparse parent')
        raw = self.secure_bytes(source)
        if sha(raw) != args.source.sha256:
            raise APIError('SOURCE_CHANGED', 'The selected AePlan file differs from its reviewed SHA-256')
        gmodel_name, map_name = source.stem + '.plist', source.name + '.map'

        def recheck():
            self._recheck({source: raw}, jar, authorization)

        try:
            input_xml = _xml_inventory(raw)
            with TemporaryDirectory(prefix='aeplan-import-', dir=source.parent) as temp:
                stage = Path(temp)
                session = bridge.RuntimeBridgeSession(launcher, stock, data_root=self.root, edit_aeplan=True)
                with session as client:
                    native_mode = _read_original_mode(client, session)
                    recheck()
                    result = _run_a2p(stage, java, source.name, gmodel_name, raw, jar)
                    output = read_bounded(stage / gmodel_name, MAX_MEMBER_BYTES)
                    map_raw = read_bounded(stage / map_name, MAX_MEMBER_BYTES)
                    file_graph = gmodel_inventory(output)
                    identity_map = _mapping_inventory(map_raw, source.name)
                    recheck()
                    opened = client.open_gmodel_document(stage / gmodel_name, sha(output))
                    _need(opened.get('source_sha256') == sha(output) and opened.get('dirty') is False,
                          'The original GModel reader did not open the exact unchanged candidate')
                    snapshot = client.snapshot_graph(opened['doc_handle'])
                    _need(not bridge.verify_snapshot_invariants(snapshot), 'The native AePlan graph is inconsistent')
                    live_graph = _readback(output, snapshot)
                    _need(_read_original_mode(client, session) == native_mode,
                          'The licensed AePlan mode changed during candidate conversion')
        except bridge.BridgeError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (expat.ExpatError, OSError, TypeError, ValueError, LookupError) as exc:
            raise APIError('NATIVE_AEPLAN_IMPORT', 'The AePlan XML, original converter or GModel readback failed') from exc

        members = {source.name: raw, gmodel_name: output, map_name: map_raw}

        def verify(files):
            _need(files == members, 'Published AePlan candidate membership or bytes changed')
            _need(_xml_inventory(files[source.name]) == input_xml
                  and gmodel_inventory(files[gmodel_name]) == file_graph
                  and _mapping_inventory(files[map_name], source.name) == identity_map,
                  'Published AePlan candidate no longer matches independent readback')
            return ()

        proof = checked_json({
            'saved': False, 'preview_only': args.preview_only, 'source': args.source.model_dump(),
            'target_directory': args.target_directory,
            'members': {name: {'sha256': sha(data), 'bytes': len(data)} for name, data in members.items()},
            'original_converter': {'command': 'a2p', 'version': BRIDGE_VERSION, 'sha256': BRIDGE_SHA256, **result},
            'native_aeplan_mode': native_mode, 'input_xml': input_xml, 'original_mapping': identity_map,
            'native_gmodel_opened': True, 'native_readback': live_graph, 'cold_gmodel_inventory': file_graph,
            'source_modified': False, 'simulation_executed': False,
        })
        recheck()
        if args.preview_only:
            return proof
        publication = publish_project(self.root, target, members, recheck=recheck,
                                      validate_bundle=verify, empty_directories=())
        return {**proof, 'saved': True, 'publication': publication}


    def _reviewed_export(self, args):
        bridge, launcher, stock, jar, java, authorization = self._require_runtime()
        template = self.path(args.original_aeplan.path)
        mapping = self.path(args.mapping.path)
        worksheet = self.path(args.worksheet.path)
        target = self.path(args.target_path) if args.target_path is not None else None
        aeplan_suffixes = ('.aeplan', '.xml')
        if (template.suffix.casefold() not in aeplan_suffixes
                or worksheet.suffix.casefold() not in ('.opentrack', '.plist', '.opentrackgmodel')
                or mapping.parent != template.parent or mapping.name != template.name + '.map'
                or not all(re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_. -]{0,199}', path.name)
                           for path in (template, worksheet))):
            raise APIError('NATIVE_AEPLAN_EXPORT_INPUT', 'Use original AePlan XML, its exact adjacent map and one native worksheet')
        if target is not None and (target.suffix.casefold() not in aeplan_suffixes or target.exists()
                                  or not target.parent.is_dir() or not plain_path(target)
                                  or target in (template, mapping, worksheet)):
            raise APIError('NATIVE_AEPLAN_TARGET', 'Use a distinct fresh .aeplan or .xml target outside the source identities')
        sources = {template: args.original_aeplan, mapping: args.mapping, worksheet: args.worksheet}
        inputs = {path: self.secure_bytes(path) for path in sources}
        if any(sha(raw) != sources[path].sha256 for path, raw in inputs.items()):
            raise APIError('SOURCE_CHANGED', 'An AePlan template, map or worksheet differs from its reviewed SHA-256')

        def recheck(_published=None):
            self._recheck(inputs, jar, authorization)

        try:
            original_xml = _xml_inventory(inputs[template])
            original_mapping = _mapping_inventory(inputs[mapping], template.name, (str(template), template.as_posix()))
            if worksheet.suffix.casefold() == '.opentrack':
                writer.load_next_compatible(inputs[worksheet])
            else:
                gmodel_inventory(inputs[worksheet])
            with TemporaryDirectory(prefix='aeplan-export-', dir=template.parent) as temp:
                workspace = Path(temp)
                baseline, native, conversion, roundtrip = (
                    workspace / name for name in ('baseline', 'native', 'p2a', 'roundtrip')
                )
                for directory in (baseline, native, conversion, roundtrip):
                    directory.mkdir()
                _stage_files(native, {worksheet.name: inputs[worksheet]})
                session = bridge.RuntimeBridgeSession(launcher, stock, data_root=self.root, edit_aeplan=True)
                with session as client:
                    active, live_snapshot, gmodel, native_graph = _capture_active_gmodel(
                        bridge, client, session, native / worksheet.name, workspace, inputs[worksheet],
                    )
                    recheck()
                    gmodel_name = template.stem + '.plist'
                    _run_a2p(baseline, java, template.name, gmodel_name, inputs[template], jar)
                    fresh_map = read_bounded(baseline / mapping.name, MAX_MEMBER_BYTES)
                    _need(_same_map(_mapping_inventory(fresh_map, template.name), original_mapping),
                          'The reviewed mapping differs from an original a2p of the exact template')
                    use_relative_map = original_mapping['source_cli_argument'] == template.name
                    staged_map = inputs[mapping] if use_relative_map else fresh_map
                    original_profile = _gmodel_exchange_profile(read_bounded(baseline / gmodel_name, MAX_MEMBER_BYTES))
                    active_profile = _gmodel_exchange_profile(gmodel)
                    _need(original_profile[0] == active_profile[0],
                          'The active GModel must retain the original AePlan track identities and topology')
                    _need(_read_original_mode(client, session, active['doc_handle']) == active,
                          'The original active worksheet changed before p2a')
                    recheck()
                    _stage_files(conversion, {BRIDGE.name: jar, template.name: inputs[template],
                                              mapping.name: staged_map, gmodel_name: gmodel})
                    result_name = 'aeplan-export-candidate.temp'
                    result = _run_converter(conversion, java, 'p2a', (template.name, gmodel_name, result_name))
                    output = read_bounded(conversion / result_name, MAX_MEMBER_BYTES)
                    output_xml = _xml_inventory(output)
                    _need(output_xml['version'] == original_xml['version']
                          and output_xml['instance_classes'] == original_xml['instance_classes'],
                          'The output changed the original AePlan version or object class inventory')
                    _need(all(read_bounded(conversion / name, MAX_MEMBER_BYTES) == raw for name, raw in (
                        (template.name, inputs[template]), (mapping.name, staged_map), (gmodel_name, gmodel),
                    )), 'An original p2a input changed during conversion')
                    _run_a2p(roundtrip, java, template.name, gmodel_name, output, jar)
                    roundtrip_mapping = read_bounded(roundtrip / mapping.name, MAX_MEMBER_BYTES)
                    _need(_same_map(_mapping_inventory(roundtrip_mapping, template.name), original_mapping),
                          'The exported XML no longer resolves the same original AePlan map')
                    recovered = _gmodel_exchange_profile(read_bounded(roundtrip / gmodel_name, MAX_MEMBER_BYTES))
                    profile = _checked_updates(original_profile, active_profile, recovered)
                    _need(_read_original_mode(client, session, active['doc_handle']) == active
                          and _snapshot_by_id(client.snapshot_graph(active['doc_handle'])) == _snapshot_by_id(live_snapshot)
                          and read_bounded(native / worksheet.name, MAX_MEMBER_BYTES) == inputs[worksheet],
                          'The licensed active worksheet changed during the AePlan export')
        except bridge.BridgeError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (expat.ExpatError, OSError, TypeError, ValueError, LookupError) as exc:
            raise APIError('NATIVE_AEPLAN_EXPORT', 'Original p2a export or engineering readback failed',
                           str(exc)[:400] if type(exc) is ValueError else None) from exc

        proof = checked_json({
            'saved': False, 'preview_only': args.preview_only, 'target_path': args.target_path,
            'template': args.original_aeplan.model_dump(), 'mapping': args.mapping.model_dump(),
            'worksheet': args.worksheet.model_dump(), 'output_sha256': sha(output), 'output_bytes': len(output),
            'original_converter': {'command': 'p2a', 'version': BRIDGE_VERSION, 'sha256': BRIDGE_SHA256, **result},
            'native_aeplan_mode': active, 'native_gmarchive_sha256': sha(gmodel), 'native_readback': native_graph,
            'same_original_map_recreated': True, 'original_mapping': original_mapping,
            'p2a_mapping_source': 'original_bytes' if use_relative_map else 'stock_a2p_with_same_associations',
            'p2a_mapping_sha256': sha(staged_map),
            'output_xml': output_xml, 'roundtrip_engineering': profile, 'source_modified': False,
            'converted_fields': ['mapped_edge_gradient', 'mapped_directional_speed', 'mapped_end_kilometre'],
            'simulation_executed': False,
        })
        recheck()
        return output, proof, inputs, recheck

    def export(self, args):
        output, proof, inputs, recheck = self._reviewed_export(args)
        if args.preview_only:
            return proof
        template = self.path(args.original_aeplan.path)
        return self.save_copy(template, inputs[template], output, proof, args.target_path,
                              additional_inputs={path: raw for path, raw in inputs.items() if path != template},
                              scope_check=recheck, validate_output=_xml_inventory)


    def prepare_save(self, args):
        require_authorization(self.root)
        template = self.path(args.original_aeplan.path)
        mapping = self.path(args.mapping.path)
        worksheet = self.path(args.worksheet.path)
        replacement_path = self.path(args.replacement.path)
        target = project_target(self, args)
        if (replacement_path in (template, mapping, worksheet)
                or replacement_path.suffix.casefold() not in ('.aeplan', '.xml')):
            raise APIError('NATIVE_AEPLAN_SAVE_INPUT', 'Use a distinct reviewed p2a XML output file')
        if target is not None and (not target.parent.is_dir() or target.exists() or not plain_path(target)):
            raise APIError('NATIVE_AEPLAN_SAVE_TARGET', 'Use a fresh replacement package directory')
        replacement = self.secure_bytes(replacement_path)
        worksheet_raw = self.secure_bytes(worksheet)
        if sha(replacement) != args.replacement.sha256 or sha(worksheet_raw) != args.worksheet.sha256:
            raise APIError('SOURCE_CHANGED', 'The edited worksheet or exported AePlan file differs from its reviewed SHA-256')

        try:
            origin = _saved_import_origin(worksheet_raw, worksheet, template)
            replacement_profile = _reviewed_xml(replacement)
        except (expat.ExpatError, ValueError, TypeError, LookupError) as exc:
            raise APIError('NATIVE_AEPLAN_SAVE_INPUT', 'Invalid recorded import origin or stock p2a XML', str(exc)[:400]) from exc

        export_request = ExportNativeAePlan(
            original_aeplan=args.original_aeplan, mapping=args.mapping, worksheet=args.worksheet,
            allow_native_launch=True,
        )
        regenerated, native, inputs, recheck_export = self._reviewed_export(export_request)
        try:
            _need(worksheet_raw == inputs[worksheet], 'The reviewed worksheet changed before the replacement comparison')
            _need(_reviewed_xml(regenerated) == replacement_profile,
                  'The requested replacement differs from stock p2a outside its generated date and time')
            backup = _next_stock_backup(template)
        except (expat.ExpatError, OSError, ValueError, TypeError, LookupError) as exc:
            raise APIError('NATIVE_AEPLAN_SAVE_MISMATCH', 'The original update or stock backup name could not be verified',
                           str(exc)[:400]) from exc

        backup_path = template.with_name(backup)
        if target == backup_path:
            raise APIError('NATIVE_AEPLAN_SAVE_TARGET', 'Keep the package directory distinct from the original backup slot')
        backup_member = f'backup/{backup}'
        map_backup_member = f'backup/{mapping.name}'
        replacement_member = f'replacement/{template.name}'
        payload = {
            backup_member: inputs[template], map_backup_member: inputs[mapping], replacement_member: replacement,
        }
        plan = {
            'format': 'opentrack-aeplan-reviewed-save-v1',
            'inputs': {
                'original_aeplan': args.original_aeplan.model_dump(), 'mapping': args.mapping.model_dump(),
                'worksheet': args.worksheet.model_dump(), 'replacement': args.replacement.model_dump(),
            },
            'source_binding': origin,
            'replace_one_file': {
                'target_path': template.relative_to(self.root).as_posix(), 'required_target_sha256': sha(inputs[template]),
                'candidate_member': replacement_member, 'candidate_sha256': sha(replacement),
                'backup_member': backup_member, 'backup_sha256': sha(inputs[template]),
                'next_stock_backup_path_at_review': backup_path.relative_to(self.root).as_posix(),
                'unchanged_map_path': mapping.relative_to(self.root).as_posix(),
                'unchanged_map_sha256': sha(inputs[mapping]), 'map_backup_member': map_backup_member,
            },
            'original_p2a_recheck': {
                'jar_sha256': BRIDGE_SHA256, 'stable_xml_sha256': sha(replacement_profile),
                'map_associations_sha256': native['original_mapping']['mapping_associations_sha256'],
                'engineering': native['roundtrip_engineering'],
            },
            'members': {name: {'sha256': sha(raw), 'bytes': len(raw)} for name, raw in payload.items()},
        }
        approval = sha(_json_bytes(plan))
        if args.review_sha256 != approval and (not args.preview_only or args.review_sha256 is not None):
            raise APIError('NATIVE_AEPLAN_SAVE_REVIEW', 'The replacement package review is stale or differs from the exact inputs')
        manifest = {**plan, 'review_sha256': approval}
        members = {**payload, 'save-manifest.json': _json_bytes(manifest)}

        def recheck():
            recheck_export()
            if self.secure_bytes(replacement_path) != replacement or _next_stock_backup(template) != backup:
                raise APIError('SOURCE_CHANGED', 'The reviewed candidate or next original backup slot changed')

        def verify(files):
            _need(files == members, 'Published AePlan replacement package membership or bytes changed')
            _need(_reviewed_xml(files[replacement_member]) == replacement_profile,
                  'The packaged replacement does not match the reviewed original p2a output')
            original_map = _mapping_inventory(files[map_backup_member], template.name, (str(template), template.as_posix()))
            _need(_same_map(original_map, native['original_mapping']),
                  'The original map backup no longer matches the reviewed p2a associations')
            return ()

        proof = checked_json({
            'manifest': manifest, 'review_sha256': approval, 'saved': False, 'preview_only': args.preview_only,
            'replacement_applied': False, 'source_modified': False, 'simulation_executed': False,
        })
        recheck()
        if args.preview_only:
            return proof
        publication = publish_project(self.root, target, members, recheck=recheck,
                                      validate_bundle=verify, empty_directories=())
        return {**proof, 'saved': True, 'publication': publication}



    def apply_save(self, args):
        from .current_archive.windows_aeplan_apply import apply_aeplan_images

        if not self.allow_apply:
            raise APIError('APPLY_DISABLED', 'In-place AePlan changes require explicit --allow-apply authorization')
        if os.name != 'nt':
            raise APIError('NATIVE_AEPLAN_TXF_UNAVAILABLE', 'AePlan apply requires local Windows NTFS with TxF')
        if args.confirm_apply is not True:
            raise APIError('NATIVE_AEPLAN_APPLY_REFUSED', 'Explicitly confirm applying the reviewed AePlan package')
        authorization = require_authorization(self.root)['record_sha256']
        manifest_path = self.path(args.package_manifest.path)
        if manifest_path.name != 'save-manifest.json':
            raise APIError('NATIVE_AEPLAN_APPLY_INPUT', 'Select the original reviewed AePlan save-manifest.json')
        manifest_raw = self.secure_bytes(manifest_path)
        if sha(manifest_raw) != args.package_manifest.sha256:
            raise APIError('SOURCE_CHANGED', 'The selected AePlan package manifest differs from its SHA-256')

        try:
            manifest = json.loads(manifest_raw, object_pairs_hook=unique_json_keys)
            _need(isinstance(manifest, dict) and set(manifest) == {
                'format', 'inputs', 'source_binding', 'replace_one_file', 'original_p2a_recheck', 'members', 'review_sha256',
            } and manifest['format'] == 'opentrack-aeplan-reviewed-save-v1',
                  'Expected one original versioned AePlan save package manifest')
            review = manifest['review_sha256']
            plan = {key: value for key, value in manifest.items() if key != 'review_sha256'}
            _need(review == args.expected_review_sha256 == sha(_json_bytes(plan)), 'The AePlan package review changed')
            _need(set(plan['inputs']) == {'original_aeplan', 'mapping', 'worksheet', 'replacement'},
                  'The AePlan package must bind all four original review inputs')
            sources = {key: Source.model_validate(value) for key, value in plan['inputs'].items()}
            bound = {key: self.path(source.path) for key, source in sources.items()}
            template, mapping, worksheet, previous_export = (
                bound[key] for key in ('original_aeplan', 'mapping', 'worksheet', 'replacement')
            )
            aeplan = {'.aeplan', '.xml'}
            _need(len(set(bound.values())) == 4 and template.suffix.casefold() in aeplan
                  and previous_export.suffix.casefold() in aeplan
                  and worksheet.suffix.casefold() in ('.opentrack', '.plist', '.opentrackgmodel')
                  and mapping == template.with_name(template.name + '.map'),
                  'The approved target, adjacent map, worksheet and export must remain distinct')
            action = plan['replace_one_file']
            _need(set(action) == {'target_path', 'required_target_sha256', 'candidate_member', 'candidate_sha256',
                                  'backup_member', 'backup_sha256', 'next_stock_backup_path_at_review',
                                  'unchanged_map_path', 'unchanged_map_sha256', 'map_backup_member'},
                  'Unexpected original AePlan file switch fields')
            _need(action['target_path'] == template.relative_to(self.root).as_posix()
                  and action['unchanged_map_path'] == mapping.relative_to(self.root).as_posix()
                  and args.expected_source_sha256 == action['required_target_sha256'] == action['backup_sha256']
                  == sources['original_aeplan'].sha256
                  and args.expected_replacement_sha256 == action['candidate_sha256'] == sources['replacement'].sha256
                  and action['unchanged_map_sha256'] == sources['mapping'].sha256,
                  'The explicit AePlan source, replacement and map digests do not match review')
            backup = self.path(action['next_stock_backup_path_at_review'])
            numbered = re.fullmatch(re.escape(template.name) + r'\.([1-9][0-9]{0,9})\.backup', backup.name)
            _need(backup.parent == template.parent and numbered is not None
                  and int(numbered[1]) <= 2147483647 and _next_stock_backup(template) == backup.name,
                  'The original AePlan numbered backup slot has changed')
            member_roles = {
                'original_aeplan': f'backup/{backup.name}', 'mapping': f'backup/{mapping.name}',
                'replacement': f'replacement/{template.name}',
            }
            _need((action['backup_member'], action['map_backup_member'], action['candidate_member'])
                  == tuple(member_roles.values()) and set(plan['members']) == set(member_roles.values()),
                  'The package must contain exactly the reviewed XML images and map backup')

            inputs, dependencies = {}, {manifest_path: manifest_raw}
            for role, path in bound.items():
                raw = self.secure_bytes(path)
                _need(sha(raw) == sources[role].sha256, f'The reviewed AePlan {role} has changed')
                inputs[role] = raw
                if role not in ('original_aeplan', 'mapping'):
                    dependencies[path] = raw
            for role, name in member_roles.items():
                member = manifest_path.parent / name
                raw = self.secure_bytes(member)
                _need(raw == inputs[role] and plan['members'][name] == {'sha256': sha(raw), 'bytes': len(raw)},
                      'A packaged AePlan image or its member receipt has changed')
                dependencies[member] = raw
            _need(len(dependencies) == 6 and template not in dependencies and mapping not in dependencies
                  and backup not in dependencies, 'The planned target, original map and package files must be separate')
            _need(_saved_import_origin(inputs['worksheet'], worksheet, template) == plan['source_binding'],
                  'The native worksheet import origin differs from the binding at review')
            before, after = inputs['original_aeplan'], inputs['replacement']
            original_xml, revised_xml = _xml_inventory(before), _xml_inventory(after)
            recheck = plan['original_p2a_recheck']
            engineering = recheck['engineering']
            _need(isinstance(engineering, dict), 'Expected the original AePlan engineering readback')
            tunnel_count = engineering.get('verified_tunnel_edge_count')
            _need(type(tunnel_count) is int and tunnel_count > 0 and tunnel_count == engineering.get('verified_edge_count'),
                  'Review the AePlan Save package again to verify track type and tunnel cross-section')
            signal_count = _saved_signal_count(worksheet, inputs['worksheet'])
            signal_verified = engineering.get('verified_signal_count')
            _need(not signal_count or type(signal_verified) is int and signal_verified == signal_count,
                  'Review the AePlan Save package again to verify the mapped signals')
            map_receipt = _mapping_inventory(inputs['mapping'], template.name, (str(template), template.as_posix()))
            _need(recheck['jar_sha256'] == BRIDGE_SHA256 and recheck['stable_xml_sha256'] == sha(_reviewed_xml(after))
                  and recheck['map_associations_sha256'] == map_receipt['mapping_associations_sha256']
                  and original_xml['version'] == revised_xml['version']
                  and original_xml['instance_classes'] == revised_xml['instance_classes'],
                  'The reviewed native AePlan XML or original mapping evidence has changed')
        except (expat.ExpatError, OSError, TypeError, ValueError, LookupError) as exc:
            raise APIError('NATIVE_AEPLAN_APPLY_INPUT', 'The reviewed AePlan application inputs do not match',
                           str(exc)[:400]) from exc

        def authorize():
            if require_authorization(self.root)['record_sha256'] != authorization:
                raise APIError('SOFTWARE_AUTHORIZATION_REQUIRED', 'The current OpenTrack authorization changed during apply')

        result = apply_aeplan_images(
            self.root, template, mapping, int(numbered[1]), before, after, inputs['mapping'], dependencies,
            authorize=authorize,
        )
        return {**result, 'review_sha256': review, 'package_manifest_sha256': args.package_manifest.sha256}


def tool_definitions(root, *, allow_apply=False):
    service = AePlanTools(root, allow_apply=allow_apply)
    return [(
        'opentrack_import_native_aeplan_worksheet',
        'Convert reviewed original AePlan XML with the pinned stock a2p in a licensed AePlan session. '
        'Open and check the resulting original GModel and optionally publish it with the original XML and map.',
        ImportNativeAePlan, service.convert, False, False,
    ), (
        'opentrack_export_native_aeplan_worksheet',
        'Export from an exact active licensed native worksheet through stock p2a and check mapped kilometre points, gradients and speeds. '
        'Verify the original AePlan template and map and independently reimport a fresh XML candidate.',
        ExportNativeAePlan, service.export, False, False,
    ), (
        'opentrack_prepare_native_aeplan_save',
        'Verify the original AePlan save target, map and exact p2a replacement. Preview and explicitly approve '
        'a replacement package with original XML and map backups, without changing the source files.',
        PrepareNativeAePlanSave, service.prepare_save, False, False,
    ), (
        'opentrack_apply_native_aeplan_save',
        'Explicitly apply one reviewed AePlan package to its original file using local Windows TxF. '
        'Verify the unchanged adjacent map and atomically commit both the exact replacement and its numbered backup.',
        ApplyNativeAePlanSave, service.apply_save, False, True,
    )]

