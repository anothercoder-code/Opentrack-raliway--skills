"""Read and write the native worksheet and Corridor Page Layout fields."""

from copy import copy
import math
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from typing import Annotated, Literal

from pydantic import Field, StrictBool, StrictFloat, StrictInt, StrictStr, model_validator

from ..errors import APIError
from ..license_authorization import plain_path
from . import writer
from .bundle_tools import Source
from .multi_document.core import layout, need
from .next_tools import Save
from .project_workflow.relocation import DIAGRAM
from .tools import ArchiveTools, Input, sha
from .zero_generation.native_signal_routes import string
from .zero_generation.topology import DOC_ENC, flt


ORIENTATIONS = ('portrait', 'landscape')
PAGINATION = ('automatic', 'fit', 'clip')
MARGINS = ('left', 'right', 'bottom', 'top')
PRINT_FIELDS = slice(14, 18)
CORRIDOR_PRINT_FIELDS = slice(9, 13)
PAGE_DOCUMENTS = {'.opentrack': 'OTDocument', '.otsimcor': 'OTCorridorDocument'}
MarginValue = Annotated[StrictInt | StrictFloat, Field(ge=0, le=500000, allow_inf_nan=False)]
PaperDimension = Annotated[StrictInt | StrictFloat, Field(gt=0, le=500000, allow_inf_nan=False)]
PaperName = Annotated[StrictStr, Field(min_length=1, max_length=120, pattern=r'^[ -~]+$')]
CanvasMode = Literal['content', 'window', 'paper', 'automatic', 'manual']
CanvasValue = Annotated[StrictInt | StrictFloat, Field(allow_inf_nan=False)]
CANVAS_AUTO_FLAG = 8
CANVAS_FLAGS_FIELD = 1
CANVAS_FRAME_FIELD = 9
CANVAS_NATIVE_METHODS = {
    'content': 'documentSetupAutoscalePressed:',
    'window': 'documentSetupUseWindowSizePressed:',
    'paper': 'documentSetupUsePaperSizePressed:',
    'automatic': 'documentView.superview.frame',
}


class InspectPageLayout(Input):
    worksheet: Source


class PrintMargins(Input):
    left: MarginValue
    right: MarginValue
    bottom: MarginValue
    top: MarginValue


class Paper(Input):
    name: PaperName | None
    portrait_width_pt: PaperDimension
    portrait_height_pt: PaperDimension

    @model_validator(mode='after')
    def portrait_dimensions(self):
        if self.portrait_width_pt > self.portrait_height_pt:
            raise ValueError('Supply unrotated portrait paper dimensions')
        return self


class EditPageLayout(Save, InspectPageLayout):
    margins_pt: PrintMargins | None = None
    orientation: Literal['portrait', 'landscape'] | None = None
    horizontal_pagination: Literal['automatic', 'fit', 'clip'] | None = None
    vertical_pagination: Literal['automatic', 'fit', 'clip'] | None = None
    paper: Paper | None = None

    @model_validator(mode='after')
    def explicit_change(self):
        fields = {'margins_pt', 'orientation', 'horizontal_pagination', 'vertical_pagination', 'paper'}
        changes = fields & self.model_fields_set
        if not changes or any(getattr(self, field) is None for field in changes):
            raise ValueError('Supply one or more explicit non-null page settings')
        return self


class EditWorksheetCanvas(Save, InspectPageLayout):
    mode: CanvasMode
    size_pt: tuple[CanvasValue, CanvasValue] | None = None
    allow_native_launch: StrictBool = False

    @model_validator(mode='after')
    def explicit_size_source(self):
        if self.mode == 'manual':
            if self.size_pt is None:
                raise ValueError('Manual Document Setup needs width and height in points')
        elif self.size_pt is not None or not self.allow_native_launch:
            raise ValueError('Use allow_native_launch=true for original Document Setup measurement')
        return self


def page_document(raw, expected_class=None):
    root, stream = writer.load_next_compatible(raw)
    document_class = writer.kind(root)
    need(expected_class is None or document_class == expected_class,
         'Page Layout document class differs from the requested file type')
    version = root.clazz.version
    if document_class == 'OTCorridorDocument':
        need(version in (11, 12, 13), 'Corridor Page Layout uses reviewed OTCorridorDocument11–13')
        fields = DIAGRAM[:version + 13]
    else:
        need(document_class == 'OTDocument' and version in (3, 4),
             'Worksheet Page Layout uses the reviewed OTDocument3/4 print fields')
        fields = DOC_ENC[:19] if version == 3 else DOC_ENC
    layout(root, [(document_class, version), ('NSObject', 0)], fields)
    return root, stream


def worksheet_page(raw):
    return page_document(raw, expected_class='OTDocument')


def print_fields(root):
    return CORRIDOR_PRINT_FIELDS if writer.kind(root) == 'OTCorridorDocument' else PRINT_FIELDS


def non_print_fingerprint(root, fields):
    proof = copy(root)
    proof.contents = root.contents[:fields.start] + root.contents[fields.stop:]
    return writer.fingerprint(proof)


def describe_page(root):
    margin, setup, paper_size, name = root.contents[print_fields(root)]
    orientation, horizontal, vertical = setup.values
    need(0 <= orientation < len(ORIENTATIONS) and
         0 <= horizontal < len(PAGINATION) and 0 <= vertical < len(PAGINATION),
         'Unrecognized native orientation or pagination code')
    need(all(math.isfinite(value) for value in [*margin.values, *paper_size.values]),
         'Non-finite native Page Layout value')
    return {
        'document_version': root.clazz.version,
        'margins_pt': dict(zip(MARGINS, map(float, margin.values))),
        'orientation': ORIENTATIONS[orientation],
        'horizontal_pagination': PAGINATION[horizontal],
        'vertical_pagination': PAGINATION[vertical],
        'paper_name': None if name.value is None else writer.string(name.value),
        'paper_size_pt': [float(value) for value in paper_size.values],
    }


def edit_page(raw, args, expected_class=None):
    root, stream = page_document(raw, expected_class)
    before = describe_page(root)
    fields = print_fields(root)
    protected = non_print_fingerprint(root, fields)
    margin, setup, paper_size, name = root.contents[fields]

    if args.margins_pt is not None:
        margin.values[:] = [flt(getattr(args.margins_pt, key), 'Page margin') for key in MARGINS]
    if args.horizontal_pagination is not None:
        setup.values[1] = PAGINATION.index(args.horizontal_pagination)
    if args.vertical_pagination is not None:
        setup.values[2] = PAGINATION.index(args.vertical_pagination)

    orientation = ORIENTATIONS.index(args.orientation) if args.orientation is not None else setup.values[0]
    if args.paper is not None:
        portrait = [flt(args.paper.portrait_width_pt, 'Paper width'),
                    flt(args.paper.portrait_height_pt, 'Paper height')]
        paper_size.values[:] = portrait[::-1] if orientation else portrait
        if args.paper.name != before['paper_name']:
            name.value = string(args.paper.name) if args.paper.name is not None else None
    elif setup.values[0] != orientation:
        paper_size.values.reverse()
    setup.values[0] = orientation

    after = describe_page(root)
    if before == after:
        return raw, before, after
    if any(after[key] != before[key] for key in ('margins_pt', 'paper_size_pt')):
        left, right, bottom, top = margin.values
        width, height = paper_size.values
        need(min(left, right, bottom, top) >= 0 and width > left + right and height > bottom + top,
             'Page margins must leave a positive area within the stored paper size')

    output = writer.dump_verified(root, stream)
    cold, _ = page_document(output, writer.kind(root))
    need(describe_page(cold) == after, 'Saved Page Layout differs on readback')
    need(non_print_fingerprint(cold, fields) == protected,
         'A field outside the native Page Layout changed')
    return output, before, after


def describe_canvas(root):
    flags = root.contents[CANVAS_FLAGS_FIELD].value
    frame = root.contents[CANVAS_FRAME_FIELD].values
    need(type(flags) is int and 0 <= flags < 16 and all(map(math.isfinite, frame)),
         'Unrecognized original worksheet flags or document view frame')
    return {'view_frame_pt': list(map(float, frame)), 'automatic_resize': bool(flags & CANVAS_AUTO_FLAG)}


def canvas_protected_fields(root):
    # Retain the original relationships and frame origin in the proof. Canonicalize
    # only the two dimensions and the auto-resize bit that Document Setup writes.
    proof = copy(root)
    proof.contents = list(root.contents)
    flags = copy(proof.contents[CANVAS_FLAGS_FIELD])
    flags.values = [flags.value & ~CANVAS_AUTO_FLAG]
    frame = copy(proof.contents[CANVAS_FRAME_FIELD])
    frame.values = [*frame.values[:2], 0., 0.]
    proof.contents[CANVAS_FLAGS_FIELD] = flags
    proof.contents[CANVAS_FRAME_FIELD] = frame
    return writer.fingerprint(proof)


def verify_canvas(raw, after, protected):
    root, _ = worksheet_page(raw)
    need(describe_canvas(root) == after, 'Original worksheet canvas differs after readback')
    need(canvas_protected_fields(root) == protected, 'An unrelated worksheet field changed')


def edit_canvas(raw, mode, size):
    root, stream = worksheet_page(raw)
    before = describe_canvas(root)
    protected = canvas_protected_fields(root)
    if mode == 'manual':
        size = [max(10., min(500000., value)) for value in size]
    dimensions = [flt(value, 'Original worksheet canvas dimension') for value in size]
    minimum = 0. if mode == 'automatic' else 10.
    need(len(dimensions) == 2 and all(minimum <= value <= 500000 and value > 0 for value in dimensions),
         'Invalid original worksheet canvas size')
    flag = root.contents[CANVAS_FLAGS_FIELD].values
    flag[0] = (flag[0] & ~CANVAS_AUTO_FLAG) | (CANVAS_AUTO_FLAG if mode == 'automatic' else 0)
    root.contents[CANVAS_FRAME_FIELD].values[2:4] = dimensions
    after = describe_canvas(root)
    output = raw if before == after else writer.dump_verified(root, stream)
    verify_canvas(output, after, protected)
    return output, before, after, protected


def measure_canvas(root, source_name, raw, source_sha, mode):
    if sys.platform != 'win32':
        raise APIError('WORKSHEET_CANVAS_UNAVAILABLE', 'Original Document Setup measurement requires Windows.')
    from ..native_execution import native_lock
    from ..runtime_throat_tools import _load_bridge

    bridge_root = Path(__file__).resolve().parents[4] / 'native-runtime-bridge'
    launcher = bridge_root / 'out/ot-runtime-bridge.exe'
    stock = root / 'OpenTrack.app/OpenTrack.exe'
    workspace = root / 'OTAI/workspaces'
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix('.dll'), stock)):
        raise APIError('WORKSHEET_CANVAS_UNAVAILABLE', 'Configure the original installation and build its local bridge.')
    if not workspace.is_dir() or not plain_path(workspace):
        raise APIError('WORKSHEET_CANVAS_UNAVAILABLE', 'Use a local, non-redirected OTAI/workspaces directory.')
    bridge = _load_bridge(bridge_root / 'python')
    try:
        # A local copy binds the measurement by bytes. Keep its basename when
        # portable to the original OpenStep ANSI path parser.
        staged_name = source_name if source_name.isascii() else 'Worksheet.opentrack'
        with native_lock(), TemporaryDirectory(prefix='worksheet-canvas-', dir=workspace) as temporary:
            staged = Path(temporary) / staged_name
            with staged.open('xb') as stream:
                stream.write(raw)
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                handle = client.open_document(staged, open_without_images=False)['doc_handle']
                measured = client.call('worksheet_canvas_metrics', {
                    'doc_handle': handle, 'source_sha256': source_sha, 'mode': mode,
                })
            need(measured['doc_handle'] == handle and measured['source_sha256'] == source_sha
                 and measured['mode'] == mode and measured['native_method'] == CANVAS_NATIVE_METHODS[mode],
                 'Original Document Setup measurement identity differs')
            size = measured['size_pt']
            need(isinstance(size, list) and len(size) == 2
                 and all(type(value) in (int, float) and math.isfinite(value) for value in size),
                 'Invalid original Document Setup dimensions')
            return {'size_pt': size, 'native_method': measured['native_method']}
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc)) from exc
    except (OSError, ValueError, KeyError, TypeError) as exc:
        raise APIError('WORKSHEET_CANVAS_UNAVAILABLE', str(exc)[:500]) from exc


class PageLayoutTools(ArchiveTools):
    def source(self, spec):
        path = self.path(spec.path)
        document_class = PAGE_DOCUMENTS.get(path.suffix.casefold())
        if document_class is None:
            raise APIError('PAGE_LAYOUT_SOURCE', 'Select a native .opentrack worksheet or .otsimcor running diagram')
        raw = self.secure_bytes(path)
        if sha(raw) != spec.sha256:
            raise APIError('SOURCE_CHANGED', 'Document differs from its requested SHA-256')
        return path, raw, document_class

    @staticmethod
    def check_page(raw, expected_class=None):
        try:
            return describe_page(page_document(raw, expected_class)[0])
        except (ValueError, TypeError, AttributeError, IndexError) as exc:
            raise APIError('PAGE_LAYOUT_INVALID', str(exc)[:500]) from exc

    def inspect(self, args):
        _, raw, document_class = self.source(args.worksheet)
        return {'source_sha256': sha(raw), 'document_class': document_class,
                **self.check_page(raw, document_class)}

    def edit(self, args):
        source, raw, document_class = self.source(args.worksheet)
        try:
            output, before, after = edit_page(raw, args, document_class)
        except (ValueError, TypeError, AttributeError, IndexError) as exc:
            raise APIError('PAGE_LAYOUT_INVALID', str(exc)[:500]) from exc
        result = {'saved': False, 'preview_only': args.preview_only, 'source_sha256': sha(raw),
                  'output_sha256': sha(output), 'document_class': document_class,
                  'before': before, 'after': after, 'non_print_fields_preserved': True,
                  'fresh_archive_reload_verified': True, 'native_print_verified': False}
        if args.preview_only:
            if self.secure_bytes(source) != raw:
                raise APIError('SOURCE_CHANGED', 'Document changed during preview')
            return result
        if self.path(args.target_path).suffix.casefold() != source.suffix.casefold():
            raise APIError('PAGE_LAYOUT_TARGET', 'Use a fresh target with the same native document extension')
        if len(output) > 20 * 1024 * 1024:
            raise APIError('ARCHIVE_SIZE', 'Generated document exceeds 20 MiB')
        return self.save_copy(source, raw, output, result, args.target_path,
                              validate_output=lambda blob: self.check_page(blob, document_class))

    def edit_canvas(self, args):
        source, raw, document_class = self.source(args.worksheet)
        if document_class != 'OTDocument':
            raise APIError('WORKSHEET_CANVAS_SOURCE', 'Use an original .opentrack worksheet.')
        if not args.preview_only and self.path(args.target_path).suffix.casefold() != '.opentrack':
            raise APIError('WORKSHEET_CANVAS_TARGET', 'Use a fresh target with the .opentrack extension.')
        native_measurement = args.mode != 'manual'
        try:
            worksheet_page(raw)
            measurement = (measure_canvas(self.root, source.name, raw, args.worksheet.sha256, args.mode)
                           if native_measurement else {'size_pt': list(args.size_pt)})
            output, before, after, protected = edit_canvas(raw, args.mode, measurement['size_pt'])
        except (ValueError, TypeError, AttributeError, IndexError, OverflowError) as exc:
            raise APIError('WORKSHEET_CANVAS_INVALID', str(exc)[:500]) from exc
        result = {
            'saved': False, 'preview_only': args.preview_only, 'mode': args.mode,
            'source_sha256': args.worksheet.sha256, 'output_sha256': sha(output),
            'before': before, 'after': after, 'measurement': measurement,
            'native_application_started': native_measurement, 'fresh_archive_reload_verified': True,
            'non_canvas_fields_preserved': True,
        }
        if args.preview_only:
            if self.secure_bytes(source) != raw:
                raise APIError('SOURCE_CHANGED', 'Worksheet changed during preview.')
            return result
        if len(output) > 20 * 1024 * 1024:
            raise APIError('ARCHIVE_SIZE', 'Generated worksheet exceeds 20 MiB.')
        return self.save_copy(source, raw, output, result, args.target_path,
                              validate_output=lambda blob: verify_canvas(blob, after, protected))


def tool_definitions(root):
    tools = PageLayoutTools(root)
    return [
        ('opentrack_inspect_saved_page_layout',
         'Read native worksheet or Corridor paper size, orientation, margins and pagination.',
         InspectPageLayout, tools.inspect),
        ('opentrack_edit_saved_page_layout',
         'Save revised native worksheet or Corridor Page Layout while preserving drawing and simulation data.',
         EditPageLayout, tools.edit, False, False),
        ('opentrack_edit_saved_worksheet_canvas',
         'Size one original worksheet by its content, the original window or paper, or explicit points. '
         'The original Automatic Resize flag is supported. Saves a fresh candidate with all drawing '
         'objects, infrastructure and printer settings preserved.',
         EditWorksheetCanvas, tools.edit_canvas, False, False),
    ]
