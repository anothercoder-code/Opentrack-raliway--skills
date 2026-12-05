"""Publish the full exact turnout assignment read from an original session."""

from typing import Annotated, Literal

from pydantic import Field

from ..errors import APIError
from . import catalogs, writer
from .bundle_tools import Source
from .multi_document.core import need
from .next_tools import Ordinal, Save
from .saved_geometry import _end_shape, model_id
from .saved_plot_tools import load_worksheet
from .tools import ArchiveTools, Input, sha


class NativeSwitchPosition(Input):
    heel_end_id: Ordinal
    toe_end_id: Ordinal
    first_edge_id: Ordinal
    second_edge_id: Ordinal
    actual_position: Literal[1, 2]
    saved_default_before: Literal[1, 2]


class NativeSwitchInventory(Input):
    source_sha256: Annotated[str, Field(pattern=r'^[a-f0-9]{64}$')]
    applied_to_live_view: Literal[False]
    simulation_time_s: Annotated[float, Field(allow_inf_nan=False)] | None
    turnouts: Annotated[list[NativeSwitchPosition], Field(min_length=1, max_length=2048)]


class PublishCapturedDefaults(Save):
    worksheet: Source
    capture: NativeSwitchInventory


def _inventory(root):
    graphics = catalogs.array(root.contents[2].value)
    models = {model_id(item): item for item in graphics}
    need(len(models) == len(graphics), 'Duplicate worksheet graphic ID')
    turnouts = {}
    for graphic_id, model in models.items():
        kind = writer.kind(model)
        if kind not in ('OTEndModel', 'OTConnModel'):
            continue
        _end_shape(model)
        legs = [model.contents[index].value for index in (9, 10)]
        if None in legs:
            continue
        need(kind == 'OTEndModel' and legs[0] is not legs[1] and
             all(writer.kind(edge) == 'OTEdgeModel' and models.get(model_id(edge)) is edge for edge in legs),
             'Turnout branch legs must have two distinct local native Edge IDs')
        peer_id = model.contents[8].value
        peer = models.get(peer_id)
        need(peer is not None and peer is not model and writer.kind(peer) in ('OTEndModel', 'OTConnModel'),
             'Turnout lacks the reviewed paired End')
        _end_shape(peer)
        need(peer.contents[8].value == graphic_id, 'Turnout pairing is not reciprocal')
        default = model.contents[22].value
        need(default in (0, 1), 'Unexpected native default switch bit')
        turnouts[graphic_id] = model, peer_id, model_id(legs[0]), model_id(legs[1]), default + 1
    return turnouts


def apply_capture(raw, capture):
    root, stream, _ = load_worksheet(raw)
    before = _inventory(root)
    selected = {row.heel_end_id: row for row in capture.turnouts}
    need(len(selected) == len(capture.turnouts) and selected.keys() == before.keys(),
         'Capture must cover the exact turnout inventory of this worksheet')
    source_fingerprint = writer.fingerprint(root)
    for key, (model, peer, first, second, default) in before.items():
        row = selected[key]
        need((peer, first, second, default) ==
             (row.toe_end_id, row.first_edge_id, row.second_edge_id, row.saved_default_before),
             'Capture differs from original paired Ends, ordered legs or saved default')
        model.contents[22].value = row.actual_position - 1
    changed = [key for key, row in selected.items() if row.actual_position != row.saved_default_before]
    output = writer.dump_verified(root, stream) if changed else raw
    if changed:
        reloaded, _, _ = load_worksheet(output)
        saved = _inventory(reloaded)
        need(saved.keys() == selected.keys(), 'Turnout identities differ after cold reload')
        for key, (model, peer, first, second, default) in saved.items():
            row = selected[key]
            need((peer, first, second, default) ==
                 (row.toe_end_id, row.first_edge_id, row.second_edge_id, row.actual_position),
                 'Reloaded default or turnout geometry differs from capture')
            model.contents[22].value = row.saved_default_before - 1
        need(writer.fingerprint(reloaded) == source_fingerprint,
             'A field other than the requested default switch bits changed')
    return output, changed


class CapturedSwitchDefaultsTools(ArchiveTools):
    def publish(self, args):
        source = self.path(args.worksheet.path)
        if source.suffix.casefold() != '.opentrack':
            raise APIError('SWITCH_DEFAULTS_SOURCE', 'Bind the exact original .opentrack worksheet')
        raw = self.secure_bytes(source)
        if sha(raw) != args.worksheet.sha256 or args.capture.source_sha256 != args.worksheet.sha256:
            raise APIError('SOURCE_CHANGED', 'Worksheet, source SHA and capture SHA must all agree')
        try:
            output, changed = apply_capture(raw, args.capture)
        except (ValueError, LookupError, TypeError, AttributeError) as exc:
            raise APIError('SWITCH_DEFAULTS_CAPTURE', str(exc)[:400]) from exc
        if self.secure_bytes(source) != raw:
            raise APIError('SOURCE_CHANGED', 'Worksheet changed while preparing the default positions')
        report = {'output_sha256': sha(output), 'source_sha256': args.worksheet.sha256,
                  'simulation_time_s': args.capture.simulation_time_s, 'change_count': len(changed),
                  'changed_heel_end_ids': changed, 'preview_only': args.preview_only, 'saved': False}
        if args.preview_only or not changed:
            return report
        if self.path(args.target_path).suffix.casefold() != '.opentrack':
            raise APIError('SWITCH_DEFAULTS_TARGET', 'Use a fresh .opentrack target')
        return self.save_copy(source, raw, output, report, args.target_path,
                              validate_output=lambda saved: need(saved == output, 'Saved worksheet differs'))


def tool_definitions(root):
    return [
        ('opentrack_publish_captured_switch_defaults',
         'Publish stock turnout defaults from a complete original session capture with exact SHA, paired Ends, legs, and prior defaults.',
         PublishCapturedDefaults, CapturedSwitchDefaultsTools(root).publish, False, False),
    ]
