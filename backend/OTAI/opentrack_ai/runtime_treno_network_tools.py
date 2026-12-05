"""Coordinate the original additive Treno and trafIT imports and verify both artifacts."""

from pathlib import Path
import sys
from typing import Literal

from pydantic import Field

from .current_archive import catalogs, writer
from .current_archive.bundle_tools import Source
from .current_archive.catalog_batch_reuse.course_batch import course_record
from .current_archive.treno_network_import_preflight import (
    PreflightTrenoNetworkImport,
    TrenoNetworkImportReadbackTools,
    TrenoNetworkSources,
    VerifyTrenoNetworkImport,
)
from .current_archive.trafit_network_import import (
    PreflightNativeTrafitNetworkImport, TrafitNetworkImportReadbackTools, VerifyNativeTrafitNetworkImport,
)
from .current_archive.tools import sha
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .native_execution import store_members
from .runtime_throat_tools import _load_bridge


CATALOG_SUFFIXES = {
    'dest': '.dest',
    'depot': '.depot',
    'trains': '.trains',
    'courses': '.courses',
    'stations': '.stations',
    'timetable': '.timetable',
}
AUXILIARY_FAMILY = Literal['depot', 'trains', 'courses', 'stations', 'timetable']


class NativeTrenoNetworkSources(TrenoNetworkSources):
    auxiliary_catalogs: dict[AUXILIARY_FAMILY, Source] = Field(min_length=5, max_length=5)
    target_directory: str
    allow_native_launch: Literal[True]


class NativeTrenoNetworkImport(PreflightTrenoNetworkImport, NativeTrenoNetworkSources):
    pass


class NativeTrafitNetworkImport(NativeTrenoNetworkImport, PreflightNativeTrafitNetworkImport):
    pass


def _plain_original_path(path):
    value = str(path)
    return (len(value) <= 228 and all(32 <= ord(char) <= 126 for char in value)
            and plain_path(path))


def _catalog_manifest(target, files, dest_sha256=None):
    return [
        {'family': family, 'path': str(target / source.name),
         'sha256': dest_sha256 if family == 'dest' and dest_sha256 is not None else sha(data)}
        for family, (source, data) in files.items()
    ]


def _rebind(client, target, manifest):
    reply = client.native_preferences_session('rebind', directory=target, catalogs=manifest)
    if reply.get('status') != 'rebound' or not reply.get('complete'):
        raise APIError('TRENO_NETWORK_REBIND_UNVERIFIED', 'The original editor did not bind the requested catalogs', reply)


def _itinerary_conflict_binding(plan):
    conflicts = plan.get('itinerary_conflicts', ())
    if not conflicts:
        return {}
    return {'itinerary_conflicts': {'policy': plan['itinerary_conflict_policy'],
                                   'names': [row['name'] for row in conflicts]}}


def _single_trafit_import_options(plan):
    options = _itinerary_conflict_binding(plan)
    if 'expected_path_spans' in plan:
        options['worksheet_dependencies'] = {
            'worksheets': [], 'expected_path_spans': plan['expected_path_spans'],
            **({'path_writes': plan['path_writes']} if 'path_writes' in plan else {}),
        }
    return options


def _verify_single_trafit_dependency_receipt(plan, receipt, source_sha):
    worksheet_unchanged = not plan['path_count'] and not plan['itinerary_count']
    same_worksheet_bytes = receipt.get('candidate_worksheet_sha256') == source_sha
    if (receipt.get('native_shunting_path_references') != plan['reviewed_automatic_shunting_path_references']
            or receipt.get('reviewed_path_references') != len(plan['expected_path_spans'])
            or receipt.get('itinerary_count') != plan['itinerary_count']
            or receipt.get('worksheet_saved') is not (not worksheet_unchanged)
            or receipt.get('owner_worksheet_unchanged') is not worksheet_unchanged
            or same_worksheet_bytes != worksheet_unchanged):
        raise APIError('TRAFIT_NETWORK_NATIVE_IMPORT_UNVERIFIED',
                       'Original Path references or worksheet writes differ from preflight', receipt)


def _verify_trafit_conflict_receipt(plan, receipt, code):
    if not plan.get('itinerary_conflicts'):
        return
    binding = _itinerary_conflict_binding(plan)['itinerary_conflicts']
    policy, names = binding['policy'], binding['names']
    expected = {
        'itinerary_conflict_policy': policy, 'itinerary_conflict_names': names,
        'native_conflict_prompt_count': 1 if policy == 'replace_all' else len(names),
        'itinerary_count': plan['itinerary_count'], 'itinerary_addition_count': plan['itinerary_addition_count'],
        'itinerary_replaced_count': plan['itinerary_replacement_count'],
        'itinerary_kept_conflict_count': len(names) if policy == 'keep' else 0,
    }
    if any(receipt.get(key) != value for key, value in expected.items()):
        raise APIError(f'{code}_NATIVE_CONFLICT_CHANGED',
                       'Original itinerary conflict outcomes differ from the independently read candidate', receipt)


def _verify_treno_conflict_receipt(plan, receipt, xml_sha256):
    binding = _itinerary_conflict_binding(plan)['itinerary_conflicts']
    policy, names = binding['policy'], binding['names']
    expected = {
        'source_xml_sha256': xml_sha256,
        'itinerary_conflict_policy': policy, 'itinerary_conflict_names': names,
        'native_conflict_prompt_count': 1 if policy == 'replace_all' else len(names),
        'itinerary_input_count': plan['itinerary_input_count'],
        'itinerary_count': plan['itinerary_count'], 'itinerary_addition_count': plan['itinerary_addition_count'],
        'itinerary_replaced_count': plan['itinerary_replacement_count'],
        'itinerary_kept_conflict_count': plan['itinerary_kept_conflict_count'],
        'path_references': plan['path_references'],
    }
    if plan['existing_itinerary_conflict_count']:
        expected.update(existing_itinerary_conflict_count=plan['existing_itinerary_conflict_count'],
                        itinerary_write_count=plan['itinerary_write_count'], native_course_memberships_unchanged=True)
    elif 'itinerary_write_count' in receipt:
        expected.update(existing_itinerary_conflict_count=0, itinerary_write_count=plan['itinerary_write_count'])
    if receipt.get('original_import_called') is not True or any(
        receipt.get(key) != value for key, value in expected.items()
    ):
        raise APIError('TRENO_NETWORK_NATIVE_CONFLICT_CHANGED',
                       'Original Treno duplicate decisions differ from the reviewed XML event order', receipt)


def _treno_course_references(plan, courses):
    names = {row['name'].casefold(): row['name'] for row in plan.get('itinerary_conflicts', ())
             if row['previous_ordinal'] == 0}
    if not names:
        return {}
    references = {name: [] for name in names.values()}
    try:
        root, _ = writer.load_next_compatible(courses)
        for item in catalogs.course_items(root):
            course = course_record(item)
            for name in {name.casefold() for name in course['itineraries']} & names.keys():
                references[names[name]].append(course['course_id'])
    except (ValueError, TypeError, LookupError) as exc:
        raise APIError('TRENO_NETWORK_COURSE_REFERENCES_UNVERIFIED', str(exc)[:600]) from exc
    return references


def _import(root, args, *, trafit=False):
    label = 'trafIT' if trafit else 'Treno'
    code = 'TRAFIT_NETWORK' if trafit else 'TRENO_NETWORK'
    if sys.platform != 'win32':
        raise APIError(f'NATIVE_{code}_UNAVAILABLE', f'Original {label} Network import requires Windows')
    require_authorization(root)
    review = TrafitNetworkImportReadbackTools(root) if trafit else TrenoNetworkImportReadbackTools(root)
    xml, _ = review.bound_bytes(args.xml, '.xml')
    worksheet, worksheet_bytes = review.bound_bytes(args.worksheet, '.opentrack')
    catalog_sources = {'dest': args.dest_catalog, **args.auxiliary_catalogs}
    files = {family: review.bound_bytes(catalog_sources[family], suffix) for family, suffix in CATALOG_SUFFIXES.items()}
    plan = review.preflight(args)
    native_options = _single_trafit_import_options(plan) if trafit else _itinerary_conflict_binding(plan)
    policy = plan.get('itinerary_conflict_policy')
    course_references = {} if trafit else _treno_course_references(plan, files['courses'][1])
    dest, _ = files['dest']
    target = review.path(args.target_directory)
    remaining_paths = [xml, worksheet, *(path for path, _ in files.values())]
    members = {worksheet.name: worksheet_bytes, **{path.name: data for path, data in files.values()}}
    if (len(members) != 7 or not target.parent.is_dir() or target.exists() or
            not all(_plain_original_path(path) for path in [*remaining_paths, target, *(target / name for name in members)])):
        raise APIError(f'{code}_TARGET', 'Use reviewed local ASCII sources and a new plain candidate directory')

    bridge_root = Path(__file__).resolve().parents[3] / 'native-runtime-bridge'
    launcher, stock = bridge_root / 'out/ot-runtime-bridge.exe', Path(root) / 'OpenTrack.app/OpenTrack.exe'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError(f'NATIVE_{code}_UNAVAILABLE', 'Build the local bridge and configure the original installation')
    bridge = _load_bridge(bridge_root / 'python')
    candidate_worksheet, candidate_dest = target / worksheet.name, target / dest.name
    pending = target / f'{label.lower()}-import-incomplete.marker'
    target_created = False
    try:
        target.mkdir()
        target_created = True
        with pending.open('xb') as marker:
            marker.write(f'{label} Network import pair has not been verified.'.encode('ascii'))
        store_members(target, members)

        with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
            live = client.open_document(candidate_worksheet, open_without_images=False)
            _rebind(client, target, _catalog_manifest(target, files))
            native_import = client.native_trafit_network_import if trafit else client.native_treno_network_import
            receipt = native_import(
                live['doc_handle'], xml_path=xml, xml_sha256=args.xml.sha256,
                source_worksheet_path=worksheet, source_worksheet_sha256=args.worksheet.sha256,
                source_dest_path=dest, source_dest_sha256=args.dest_catalog.sha256,
                candidate_dest_path=candidate_dest, **native_options,
            )
        required = ('dest_saved', 'native_itineraries_verified', 'original_sources_unchanged')
        unchanged_worksheet = bool(native_options) and (
            not plan['path_count'] and not plan['itinerary_count'] if trafit else not plan['itinerary_write_count']
        )
        required += ('owner_worksheet_unchanged',) if unchanged_worksheet else ('worksheet_saved',)
        if trafit:
            required += ('native_paths_verified', 'native_parser_called', 'native_invocation_returned', 'parser_input_sha256')
        if (receipt.get('status') != 'imported_and_saved_pair' or
                not all(receipt.get(key) for key in required) or
                Path(receipt['candidate_worksheet_path']) != candidate_worksheet or
                Path(receipt['candidate_dest_path']) != candidate_dest):
            raise APIError(f'{code}_NATIVE_IMPORT_UNVERIFIED', 'The original editor did not verify both saved artifacts', receipt)
        if 'worksheet_dependencies' in native_options:
            _verify_single_trafit_dependency_receipt(plan, receipt, args.worksheet.sha256)

        worksheet_binding = Source(path=candidate_worksheet.relative_to(review.root).as_posix(),
                                   sha256=receipt['candidate_worksheet_sha256'])
        dest_binding = Source(path=candidate_dest.relative_to(review.root).as_posix(),
                              sha256=receipt['candidate_dest_sha256'])
        verify_model = VerifyNativeTrafitNetworkImport if trafit else VerifyTrenoNetworkImport
        verification = review.verify(verify_model(
            xml=args.xml, worksheet=args.worksheet, dest_catalog=args.dest_catalog,
            candidate_worksheet=worksheet_binding, candidate_dest_catalog=dest_binding, itinerary_conflict_policy=policy,
        ))
        if trafit and (receipt.get('native_paths') != verification['imported_paths']
                       or receipt.get('path_count') != len(verification['imported_paths'])):
            raise APIError('TRAFIT_NETWORK_NATIVE_PATHS_CHANGED',
                           'The original Path IDs differ from the independently read candidate', receipt)
        if trafit:
            fields = ('full_stock_export_layout', 'ignored_collection_counts',
                      'retained_identical_path_count', 'retained_identical_itinerary_count')
            if receipt.get('source_xml_sha256') != args.xml.sha256 or any(
                key not in receipt or key not in verification or receipt[key] != verification[key] for key in fields
            ) or receipt.get('retained_shunting_path_declarations', 0) != verification['retained_shunting_path_declarations']:
                raise APIError('TRAFIT_NETWORK_NATIVE_INPUT_CHANGED',
                               'Native receipt and cold verification disagree on the exact XML or retained records', receipt)
            _verify_trafit_conflict_receipt(plan, receipt, code)
        elif native_options:
            _verify_treno_conflict_receipt(plan, receipt, args.xml.sha256)
            if (receipt.get('worksheet_saved') is not (not unchanged_worksheet) or
                    (receipt.get('candidate_worksheet_sha256') == args.worksheet.sha256) != unchanged_worksheet):
                raise APIError(f'{code}_NATIVE_IMPORT_UNVERIFIED',
                               'Original Treno worksheet writes differ from the conflict plan', receipt)
        with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
            client.open_document(candidate_worksheet, open_without_images=False)
            reopened = client.adopt_open_worksheet(candidate_worksheet, worksheet_binding.sha256, require_dirty=False)
            if reopened['dirty']:
                raise APIError(f'{code}_REOPEN_CHANGED', 'The imported worksheet was repaired or modified during native reopen')
            _rebind(client, target, _catalog_manifest(target, files, dest_binding.sha256))
        output = {family: Source(path=(target / source.name).relative_to(review.root).as_posix(), sha256=sha(data))
                  for family, (source, data) in files.items() if family != 'dest'}
        for family, binding in output.items():
            review.bound_bytes(binding, CATALOG_SUFFIXES[family])
            review.bound_bytes(catalog_sources[family], CATALOG_SUFFIXES[family])
        review.bound_bytes(worksheet_binding, '.opentrack')
        review.bound_bytes(dest_binding, '.dest')
        review.bound_bytes(args.xml, '.xml')
        review.bound_bytes(args.worksheet, '.opentrack')
        review.bound_bytes(args.dest_catalog, '.dest')
        pending.unlink()
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc), {'incomplete_candidate': str(target)} if target_created else None) from exc
    except APIError as exc:
        if not target_created:
            raise
        raise APIError(exc.code, str(exc), {'incomplete_candidate': str(target), 'evidence': exc.details}) from exc
    except (OSError, ValueError, TypeError, LookupError) as exc:
        raise APIError(f'NATIVE_{code}_IMPORT', str(exc)[:600],
                       {'incomplete_candidate': str(target)} if target_created else None) from exc

    return {**receipt, 'cold_readback': verification, 'fresh_native_reopen_verified': True,
            **({'existing_itinerary_course_references': course_references,
                'existing_itineraries_with_operation_changes': plan['existing_itineraries_with_operation_changes']}
               if course_references else {}),
            'target_directory': str(target), 'native_application_started': True,
            'auxiliary_candidate_catalogs': {family: binding.model_dump() for family, binding in output.items()}}


def tool_definitions(root):
    return [
        ('opentrack_import_native_treno_network',
         'Run the original additive Treno Itinerary import against an isolated worksheet and Dest catalog pair.',
         NativeTrenoNetworkImport, lambda args: _import(root, args), False, False),
        ('opentrack_import_native_trafit_network',
         'Run the original two-pass trafIT import and verify exact Paths and optional itinerary conflict decisions.',
         NativeTrafitNetworkImport, lambda args: _import(root, args, trafit=True), False, False),
    ]
