"""Normal archive entry point for a native track-subgraph copy."""

import math
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory
from typing import Annotated, Literal

from pydantic import Field, StrictBool, StrictFloat, StrictInt, model_validator

from ..errors import APIError
from . import route_factory, writer
from .bundle_tools import Source
from .native_archive_readback import f32_bits, native_graph_fingerprint
from .next_tools import NextFunctions, Ordinal, Save
from .prepare_contract.auxiliary import records
from .saved_subgraph_copy import copy_saved_track_subgraph
from .station_exchange import read_catalog
from .tools import sha


GraphIDs = Annotated[list[Ordinal], Field(max_length=1000)]
Offset = Annotated[StrictInt | StrictFloat, Field(allow_inf_nan=False)]


class CopySavedTrackSubgraph(Save):
    donor: Source
    target: Source
    edge_ids: GraphIDs = Field(default_factory=list)
    end_ids: GraphIDs = Field(default_factory=list)
    graphic_ids: GraphIDs = Field(default_factory=list)
    attached_labels: Literal['copy_closed', 'omit'] = 'omit'
    delta_x: Offset = 0
    delta_y: Offset = 0
    signals: Literal['copy_closed', 'omit'] = 'copy_closed'
    stations: Literal['copy_closed', 'detach'] = 'detach'
    target_run: Source | None = None
    target_station_catalog: Source | None = None
    verify_in_original: StrictBool = False
    allow_native_launch: StrictBool = False

    @model_validator(mode='after')
    def selection(self):
        selected = [*self.edge_ids, *self.end_ids, *self.graphic_ids]
        if not selected or len(selected) != len(set(selected)):
            raise ValueError('Select unique donor Edge, End or standalone drawing IDs')
        if self.verify_in_original and (self.preview_only or not self.allow_native_launch):
            raise ValueError('Original verification requires a save request with allow_native_launch=true')
        if self.allow_native_launch and not self.verify_in_original:
            raise ValueError('Specify verify_in_original to request the original session')
        if self.stations == 'copy_closed' and (self.target_run is None or self.target_station_catalog is None):
            raise ValueError('Closed Station copying requires the SHA-bound target run and Station catalog')
        if self.stations == 'detach' and (self.target_run is not None or self.target_station_catalog is not None):
            raise ValueError('Provide a run and Station catalog only for closed Station copying')
        return self


def _verify_native_copy(root, target, filename, candidate):
    from ..license_authorization import plain_path
    from ..runtime_throat_tools import NativeArchiveRequest, _archive_path, _publish_native_archive

    if sys.platform != 'win32':
        raise APIError('NATIVE_BRIDGE_UNAVAILABLE', 'Original worksheet opening requires Windows')
    if target.exists() or not target.parent.is_dir() or not plain_path(target):
        raise APIError('PATH_POLICY_REJECTED', 'Use a fresh worksheet path in an existing plain directory')

    def verify(path, _):
        try:
            expected, _ = writer.load_next_compatible(candidate)
            saved, _ = writer.load_next_compatible(path.read_bytes())
            if not _native_copy_matches_candidate(expected, saved):
                raise ValueError('Original save changed the prepared worksheet graph or decoration payload')
        except (ValueError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('SUBGRAPH_NATIVE_READBACK_MISMATCH', str(exc)[:700]) from exc
        return {'native_archive_graph_matches_candidate': True}

    try:
        with TemporaryDirectory(prefix='cp-', dir=target.parent) as temporary:
            folder = Path(temporary)
            seed = _archive_path(str(folder / filename))
            saved = _archive_path(str(folder / 'out' / filename))
            if len(str(saved)) > 240:
                raise APIError('PATH_POLICY_REJECTED', 'The staged original worksheet path exceeds 240 characters')
            saved.parent.mkdir()
            with seed.open('xb') as archive:
                archive.write(candidate)
            request = NativeArchiveRequest(
                seed_archive=str(seed), seed_sha256=sha(candidate), output_archive=str(saved),
                allow_native_launch=True,
            )
            native = _publish_native_archive(
                root, request, lambda bridge, client, handle: None, verify, open_without_images=False,
            )
            output = saved.read_bytes()
            if sha(output) != native['output_sha256']:
                raise APIError('SUBGRAPH_NATIVE_READBACK_MISMATCH', 'Saved bytes changed after original verification')
    except OSError as exc:
        raise APIError('SUBGRAPH_NATIVE_STAGE_FAILED', str(exc)[:700]) from exc
    native.pop('output_archive')
    return output, native


def _native_station_label_rtf_matches(expected, saved):
    if saved == expected:
        return True
    # Stock re-emits the default paragraph alignment when reopening an attached station label.
    paragraph = re.search(rb'^\\pard(?:\\tx[0-9]+)+(?=\r?$)', expected, re.MULTILINE)
    if paragraph is None:
        return False
    end = paragraph.end()
    return saved == expected[:end] + rb'\ql\qnatural' + expected[end:]


def _normalize_native_station_label_rtf(expected, saved):
    for label in (expected, saved):
        owner = label.contents[9].value
        if writer.kind(owner) != 'OTStationModel' or owner.contents[6].value is not label:
            return
    expected_data, saved_data = (label.contents[7].value for label in (expected, saved))
    for data in (expected_data, saved_data):
        if writer.kind(data) not in ('NSData', 'NSMutableData') or len(data.contents) != 2:
            return
        length, contents = data.contents
        if length.encodings != [b'i'] or type(length.value) is not int:
            return
        if contents.encodings != [f'[{length.value}c]'.encode('ascii')]:
            return
        payload = contents.value
        if not isinstance(payload, writer.Array) or type(payload.elements) is not bytes or len(payload.elements) != length.value:
            return
    expected_bytes = expected_data.contents[1].value.elements
    saved_bytes = saved_data.contents[1].value.elements
    if saved_bytes != expected_bytes and _native_station_label_rtf_matches(expected_bytes, saved_bytes):
        saved_data.contents[0].value = len(expected_bytes)
        saved_data.contents[1].encodings = list(expected_data.contents[1].encodings)
        saved_data.contents[1].value.elements = expected_bytes


def _native_copy_matches_candidate(expected, saved):
    """Check that stock OpenTrack open+save preserved the prepared graph and decorations.

    Stock OpenTrack 1.7 updates display-managed fields on save:
    1. OTDocument visible rectangle (slot 10) is recomputed from the host view.
    2. OTLabelModel text boxes re-measure (width, height) and derived center (x, y)
       from host font metrics while preserving origin (box[0], box[1]) and owner.
    3. The native attached Station label may acquire explicit default alignment in its RTF.
    """
    exp_models, _ = route_factory.document(expected)
    act_models, _ = route_factory.document(saved)
    if len(exp_models) != len(act_models):
        return False
    if expected.contents[10].encodings != [b'f', b'f', b'f', b'f'] or saved.contents[10].encodings != [b'f', b'f', b'f', b'f']:
        return False
    win = [float(value) for value in saved.contents[10].values]
    if not all(math.isfinite(value) for value in win) or win[2] <= 0 or win[3] <= 0:
        return False
    saved.contents[10].values = list(expected.contents[10].values)

    for exp_obj, act_obj in zip(exp_models, act_models):
        if writer.kind(exp_obj) != writer.kind(act_obj):
            return False
        if writer.kind(exp_obj) != 'OTLabelModel':
            continue
        if (len(exp_obj.contents) < 9 or len(act_obj.contents) < 9
                or exp_obj.contents[2].encodings != [b'f'] or act_obj.contents[2].encodings != [b'f']
                or exp_obj.contents[3].encodings != [b'f'] or act_obj.contents[3].encodings != [b'f']
                or exp_obj.contents[8].encodings != [b'f', b'f', b'f', b'f']
                or act_obj.contents[8].encodings != [b'f', b'f', b'f', b'f']):
            return False
        exp_box = [float(value) for value in exp_obj.contents[8].values]
        act_box = [float(value) for value in act_obj.contents[8].values]
        act_cx = float(act_obj.contents[2].value)
        act_cy = float(act_obj.contents[3].value)
        if not all(math.isfinite(value) for value in (*act_box, act_cx, act_cy)):
            return False
        if act_box[2] <= 0 or act_box[3] <= 0:
            return False
        if (f32_bits(act_box[0]) != f32_bits(exp_box[0])
                or f32_bits(act_box[1]) != f32_bits(exp_box[1])):
            return False
        if (abs(act_cx - (act_box[0] + act_box[2] / 2.0)) > 1e-2
                or abs(act_cy - (act_box[1] + act_box[3] / 2.0)) > 1e-2):
            return False
        act_obj.contents[2].value = exp_obj.contents[2].value
        act_obj.contents[3].value = exp_obj.contents[3].value
        act_obj.contents[8].values[2] = exp_obj.contents[8].values[2]
        act_obj.contents[8].values[3] = exp_obj.contents[8].values[3]
        if len(exp_obj.contents) > 9 and len(act_obj.contents) > 9:
            _normalize_native_station_label_rtf(exp_obj, act_obj)

    return native_graph_fingerprint(expected) == native_graph_fingerprint(saved)


class SavedSubgraphCopyTools(NextFunctions):
    def copy(self, args):
        donor, donor_bytes, _, _ = self.checked(args.donor)
        target, target_bytes, _, _ = self.checked(args.target)
        same = donor.as_posix().casefold() == target.as_posix().casefold()
        if same or any(path.suffix.casefold() != '.opentrack' for path in (donor, target)):
            raise APIError('SUBGRAPH_SOURCE', 'Select two distinct existing .opentrack worksheets')
        if args.target_path is not None and self.path(args.target_path).suffix.casefold() != '.opentrack':
            raise APIError('SUBGRAPH_TARGET', 'Use a fresh .opentrack output path')

        sources = {donor: donor_bytes}
        target_signs = None
        try:
            if args.stations == 'copy_closed':
                station_path, station_bytes, _, _ = self.checked(args.target_station_catalog)
                run = self.path(args.target_run.path)
                self.same_project([target, station_path, run])
                run_bytes = self.secure_bytes(run)
                if sha(run_bytes) != args.target_run.sha256:
                    raise APIError('SOURCE_CHANGED', 'Target run differs from its inspected SHA')
                bindings = {}
                for key, value, _ in records(run_bytes):
                    if key in ('StationFile', 'Infrastructure Document'):
                        bindings.setdefault(key, []).append(value.replace('\\', '/').casefold())
                if (run.suffix.casefold() != '.run' or station_path.suffix.casefold() != '.stations' or
                        bindings.get('StationFile') != [station_path.as_posix().casefold()] or
                        target.as_posix().casefold() not in bindings.get('Infrastructure Document', [])):
                    raise ValueError('The supplied target run must bind the exact worksheet and Station catalog')
                sources.update({station_path: station_bytes, run: run_bytes})
                target_signs = set(read_catalog(station_bytes)[2])
            output, report = copy_saved_track_subgraph(
                donor_bytes, target_bytes, edge_ids=args.edge_ids, end_ids=args.end_ids,
                dx=args.delta_x, dy=args.delta_y, include_signals=args.signals == 'copy_closed', target_signs=target_signs,
                graphic_ids=args.graphic_ids, include_attached_labels=args.attached_labels == 'copy_closed',
            )
        except (ValueError, TypeError, IndexError, KeyError, OverflowError) as exc:
            raise APIError('SUBGRAPH_COPY_INVALID', str(exc)[:700]) from exc
        if args.verify_in_original:
            for path, blob in {target: target_bytes, **sources}.items():
                if self.secure_bytes(path) != blob:
                    raise APIError('SOURCE_CHANGED', 'An input changed before original verification', str(path))
            if len(output) > 20 * 1024 * 1024:
                raise APIError('ARCHIVE_SIZE', 'Generated archive exceeds 20 MiB')
            output, native = _verify_native_copy(self.root, self.path(args.target_path), target.name, output)
            report.update(native_verification=native, native_application_started=True)
        result = self.finish(args, target, target_bytes, output, report, additional_inputs=sources)
        return {**result, 'native_application_started': report['native_application_started']}


def tool_definitions(root):
    service = SavedSubgraphCopyTools(root)
    return [
        ('opentrack_copy_saved_track_subgraph',
         'Copy selected Edge/End topology, enclosed Signals and editable labels or embedded pictures between SHA-bound worksheets. '
         'Preview or save to a fresh worksheet, with optional authorised original save and independent reopen verification.',
         CopySavedTrackSubgraph, service.copy, False, False),
    ]
