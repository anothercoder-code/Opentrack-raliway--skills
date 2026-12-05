"""Windows-visible handoff from an independently opened original OpenTrack window."""

import ctypes
from ctypes import wintypes
from dataclasses import asdict, dataclass, replace
from hashlib import file_digest
import os
from pathlib import Path
import re
from struct import pack, unpack
from threading import Lock
from time import monotonic
from typing import Annotated, Literal
from uuid import uuid4

from pydantic import Field, StrictBool, StrictFloat, StrictInt, StrictStr, model_validator

from .catalog import EXPECTED_EXE_SHA256
from .current_archive import catalogs, course_factories, route_factory, saved_rich_labels, writer
from .current_archive.bundle_tools import Source
from .current_archive.tools import ArchiveTools, Input, PathText, sha
from .errors import APIError
from .license_authorization import plain_path, require_authorization


TICKET_SECONDS = 1800.0
PID = Annotated[StrictInt, Field(ge=1, le=0xffffffff)]
HWND = Annotated[StrictInt, Field(ge=1, le=0x7fffffffffffffff)]
GRAPHIC = Annotated[StrictInt, Field(ge=0, le=0x7fffffff)]
COORDINATE = Annotated[StrictFloat | StrictInt, Field(ge=-10000000, le=10000000, allow_inf_nan=False)]
EDGE_LENGTH = Annotated[StrictInt, Field(ge=0, le=0x7fffffff)]
FLOAT32_MAX = 3.4028234663852886e38
EDGE_SCALAR = Annotated[StrictFloat | StrictInt, Field(ge=-FLOAT32_MAX, le=FLOAT32_MAX, allow_inf_nan=False)]
EDGE_TRACK_TAG = Annotated[StrictInt, Field(ge=-0x80000000, le=0x7fffffff)]
EDGE_TUNNEL_FIELD = "tunnel_type_raw"
EDGE_LOOP_FIELDS = ("loop_type_raw", "dlink_type_raw")
EDGE_PROFILE_SLOTS = {
    "length_m": 1, "radius_m": 2, "gradient_per_mille": 3,
    EDGE_TUNNEL_FIELD: 0, "loop_type_raw": 4, "dlink_type_raw": 5,
}
EDGE_EQUAL_SPEED_FIELD = "equal_directional_speed_flag"
EDGE_FLAGS_SLOT = 11
EDGE_FLAG_MASKS = {EDGE_EQUAL_SPEED_FIELD: 1, "rack_rail": 2}
EDGE_NAME_SLOTS = {"track_name": 19, "line_name": 20}
EDGE_NAME = Annotated[StrictStr, Field(max_length=256, pattern=r"^[^\x00-\x1f\x7f]*$")]
EDGE_PROFILE_FIELDS = (*EDGE_PROFILE_SLOTS, *EDGE_FLAG_MASKS, *EDGE_NAME_SLOTS)


def _has_edge_witness(witness, field):
    key = f"edge_{field}"
    return getattr(witness, key) is not None or (field in EDGE_NAME_SLOTS and key in witness.model_fields_set)


def _float32(value):
    return unpack("<f", pack("<f", value))[0]


def _edge_value(field, value):
    return _float32(value) if field in ("radius_m", "gradient_per_mille") else value


class InspectExternalWorksheetWindows(Input):
    pid: PID


class GraphicWitness(Input):
    graphic_id: GRAPHIC
    class_name: Annotated[StrictStr, Field(pattern=r"^OT[A-Za-z0-9]{1,80}$")]
    position_xy: Annotated[list[COORDINATE], Field(min_length=2, max_length=2)] | None = None
    edge_length_m: EDGE_LENGTH | None = None
    edge_radius_m: EDGE_SCALAR | None = None
    edge_gradient_per_mille: EDGE_SCALAR | None = None
    edge_tunnel_type_raw: EDGE_TRACK_TAG | None = None
    edge_loop_type_raw: EDGE_TRACK_TAG | None = None
    edge_dlink_type_raw: EDGE_TRACK_TAG | None = None
    edge_rack_rail: StrictBool | None = None
    edge_equal_directional_speed_flag: StrictBool | None = None
    edge_track_name: EDGE_NAME | None = None
    edge_line_name: EDGE_NAME | None = None
    standalone_label_text: Annotated[StrictStr, Field(min_length=1, max_length=1000, pattern=r"^[^\r\n]+$")] | None = None

    @model_validator(mode="after")
    def field_types(self):
        if (self.class_name != "OTEdgeModel"
                and any(_has_edge_witness(self, field) for field in EDGE_PROFILE_FIELDS)):
            raise ValueError("Track profile fields require an OTEdgeModel witness")
        if self.standalone_label_text is not None and self.class_name != "OTLabelModel":
            raise ValueError("Text requires a reviewed standalone OTLabelModel")
        return self


class ExternalEdgeLengthEdit(Input):
    graphic_id: GRAPHIC
    before_length_m: EDGE_LENGTH
    after_length_m: Annotated[StrictInt, Field(gt=0, le=0x7fffffff)]
    target_path: PathText

    @model_validator(mode="after")
    def changed_length(self):
        if self.before_length_m == self.after_length_m:
            raise ValueError("Approve a different positive Edge length in metres")
        return self


class ExternalEdgeProfile(Input):
    length_m: EDGE_LENGTH | None = None
    radius_m: EDGE_SCALAR | None = None
    gradient_per_mille: EDGE_SCALAR | None = None
    tunnel_type_raw: EDGE_TRACK_TAG | None = None
    loop_type_raw: EDGE_TRACK_TAG | None = None
    dlink_type_raw: EDGE_TRACK_TAG | None = None
    rack_rail: StrictBool | None = None
    equal_directional_speed_flag: StrictBool | None = None
    track_name: EDGE_NAME | None = None
    line_name: EDGE_NAME | None = None

    def saved_values(self):
        return {
            key: _edge_value(key, value)
            for key, value in self.model_dump(exclude_unset=True).items()
            if value is not None or key in EDGE_NAME_SLOTS
        }


class ExternalEdgeProfileEdit(Input):
    graphic_id: GRAPHIC
    before: ExternalEdgeProfile
    after: ExternalEdgeProfile
    target_path: PathText

    @model_validator(mode="after")
    def changed_profile(self):
        before, after = self.before.saved_values(), self.after.saved_values()
        if not before or before.keys() != after.keys():
            raise ValueError("Approve the same track profile fields before and after the edit")
        if any(after[field] is None for field in EDGE_NAME_SLOTS if field in after):
            raise ValueError("The original Inspector uses an empty string to clear a track or line name")
        if any(before[key] == after[key] for key in before):
            raise ValueError("Every approved Edge field must change in the original archive representation")
        tunnel = after.get(EDGE_TUNNEL_FIELD)
        if tunnel is not None and not (
            1 <= tunnel <= 5 or 10005 <= tunnel <= 10060 or 10070 <= tunnel <= 10500 and tunnel % 10 == 0
        ):
            raise ValueError("Use a native Tunnel menu tag from the current original Inspector")
        if any(after[field] not in (1, 2) for field in EDGE_LOOP_FIELDS if field in after):
            raise ValueError("Original Loop and Overlap/Slip switches save 1 for off or 2 for on")
        return self


def _edge_edit_values(edit):
    if isinstance(edit, ExternalEdgeLengthEdit):
        return {"length_m": edit.before_length_m}, {"length_m": edit.after_length_m}
    return edit.before.saved_values(), edit.after.saved_values()


class PrepareExternalWorksheetHandoff(Input):
    pid: PID
    window_handle: HWND
    expected_title: Annotated[StrictStr, Field(min_length=1, max_length=512)]
    target_path: PathText
    source: Source | None = None
    expected_graphics: Annotated[list[GraphicWitness], Field(min_length=1, max_length=32)]
    edge_length_edit: ExternalEdgeLengthEdit | None = None
    edge_profile_edit: ExternalEdgeProfileEdit | None = None

    @model_validator(mode="after")
    def unique_ids(self):
        ids = [item.graphic_id for item in self.expected_graphics]
        if len(set(ids)) != len(ids):
            raise ValueError("Supply one witness per graphic ID")
        if self.edge_length_edit is not None and self.edge_profile_edit is not None:
            raise ValueError("Supply one reviewed Edge edit")
        edit = self.edge_profile_edit or self.edge_length_edit
        if edit is not None:
            before, _ = _edge_edit_values(edit)
            for witness in self.expected_graphics:
                if witness.graphic_id != edit.graphic_id:
                    continue
                if witness.class_name != "OTEdgeModel":
                    raise ValueError("The edited graphic witness must be an OTEdgeModel")
                for field, value in before.items():
                    witnessed = getattr(witness, f"edge_{field}")
                    if _has_edge_witness(witness, field) and _edge_value(field, witnessed) != value:
                        raise ValueError("The edited Edge witness must match the approved checkpoint profile")
        return self


class VerifyExternalWorksheetHandoff(Input):
    handoff_id: Annotated[StrictStr, Field(pattern=r"^[0-9a-f]{32}$")]


class ExecuteExternalWorksheetHandoff(VerifyExternalWorksheetHandoff):
    action: Literal["open_save_as", "submit_save_as"]
    allow_native_gui: StrictBool
    dialog_handle: HWND | None = None
    expected_dialog_title: Annotated[StrictStr, Field(min_length=1, max_length=512)] | None = None

    @model_validator(mode="after")
    def dialog_binding(self):
        if self.allow_native_gui is not True:
            raise ValueError("Approve the exact original GUI operation with allow_native_gui=true")
        if self.action == "submit_save_as":
            if self.dialog_handle is None or self.expected_dialog_title is None:
                raise ValueError("Bind the exact visible Save As dialog and its title")
        elif self.dialog_handle is not None or self.expected_dialog_title is not None:
            raise ValueError("Open Save As from the already bound worksheet window")
        return self


@dataclass(frozen=True)
class ObservedWindow:
    window_handle: int
    thread_id: int
    window_class: str
    title: str


@dataclass(frozen=True)
class ObservedProcess:
    process_id: int
    creation_filetime: str
    executable_path: str
    executable_sha256: str


@dataclass(frozen=True)
class EdgeEditContinuation:
    edit: ExternalEdgeLengthEdit | ExternalEdgeProfileEdit
    final_target: Path
    final_parent_identity: tuple[int, int]
    original_source: Path | None
    original_sha: str | None
    checkpoint_sha: str | None = None


@dataclass(frozen=True)
class PendingHandoff:
    process: ObservedProcess
    window: ObservedWindow
    target: Path
    parent_identity: tuple[int, int]
    source: Path | None
    source_sha: str | None
    witnesses: tuple[GraphicWitness, ...]
    before: tuple[dict, ...]
    expires: float
    menu_dispatched: bool = False
    save_dispatched: bool = False
    edge_edit: EdgeEditContinuation | None = None

    def reserved_targets(self):
        return {self.target, self.edge_edit.final_target} if self.edge_edit else {self.target}


def _signature(dll, name, result, *arguments):
    function = getattr(dll, name)
    function.restype = result
    function.argtypes = list(arguments)
    return function


class StockWindows:
    def __init__(self, executable):
        if os.name != "nt":
            raise APIError("WINDOWS_REQUIRED", "External original worksheet handoff uses Windows window metadata.")
        self.executable = executable
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        user = ctypes.WinDLL("user32", use_last_error=True)
        filetime = ctypes.POINTER(wintypes.FILETIME)
        self.open = _signature(kernel, "OpenProcess", wintypes.HANDLE, wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
        self.close = _signature(kernel, "CloseHandle", wintypes.BOOL, wintypes.HANDLE)
        self.process_image = _signature(kernel, "QueryFullProcessImageNameW", wintypes.BOOL, wintypes.HANDLE,
                                        wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD))
        self.process_times = _signature(kernel, "GetProcessTimes", wintypes.BOOL, wintypes.HANDLE,
                                        filetime, filetime, filetime, filetime)
        self.owner = _signature(user, "GetWindowThreadProcessId", wintypes.DWORD, wintypes.HWND,
                                ctypes.POINTER(wintypes.DWORD))
        self.visible = _signature(user, "IsWindowVisible", wintypes.BOOL, wintypes.HWND)
        self.window_class = _signature(user, "GetClassNameW", ctypes.c_int, wintypes.HWND, wintypes.LPWSTR, ctypes.c_int)
        self.window_title = _signature(user, "GetWindowTextW", ctypes.c_int, wintypes.HWND, wintypes.LPWSTR, ctypes.c_int)
        self.callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        self.enumerate = _signature(user, "EnumWindows", wintypes.BOOL, self.callback, wintypes.LPARAM)
        self.visible_foreground = _signature(user, "GetForegroundWindow", wintypes.HWND)
        self.enabled = _signature(user, "IsWindowEnabled", wintypes.BOOL, wintypes.HWND)
        self.related_window = _signature(user, "GetWindow", wintypes.HWND, wintypes.HWND, wintypes.UINT)
        self.menu = _signature(user, "GetMenu", wintypes.HMENU, wintypes.HWND)
        self.menu_count = _signature(user, "GetMenuItemCount", ctypes.c_int, wintypes.HMENU)
        self.menu_text = _signature(user, "GetMenuStringW", ctypes.c_int, wintypes.HMENU, wintypes.UINT,
                                    wintypes.LPWSTR, ctypes.c_int, wintypes.UINT)
        self.submenu = _signature(user, "GetSubMenu", wintypes.HMENU, wintypes.HMENU, ctypes.c_int)
        self.menu_item_id = _signature(user, "GetMenuItemID", wintypes.UINT, wintypes.HMENU, ctypes.c_int)
        self.menu_state = _signature(user, "GetMenuState", wintypes.UINT, wintypes.HMENU, wintypes.UINT, wintypes.UINT)
        self.child_item = _signature(user, "GetDlgItem", wintypes.HWND, wintypes.HWND, ctypes.c_int)
        self.enum_children = _signature(user, "EnumChildWindows", wintypes.BOOL, wintypes.HWND,
                                        self.callback, wintypes.LPARAM)
        self.is_child = _signature(user, "IsChild", wintypes.BOOL, wintypes.HWND, wintypes.HWND)
        self.post = _signature(user, "PostMessageW", wintypes.BOOL, wintypes.HWND, wintypes.UINT,
                               wintypes.WPARAM, wintypes.LPARAM)
        self.send = _signature(user, "SendMessageTimeoutW", wintypes.LPARAM, wintypes.HWND, wintypes.UINT,
                               wintypes.WPARAM, wintypes.LPARAM, wintypes.UINT, wintypes.UINT,
                               ctypes.POINTER(ctypes.c_size_t))

    def process(self, pid):
        handle = self.open(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not handle:
            raise ValueError("The named process cannot be queried")
        try:
            name = ctypes.create_unicode_buffer(32768)
            size = wintypes.DWORD(len(name))
            created, exited, kernel, user = (wintypes.FILETIME() for _ in range(4))
            if not self.process_image(handle, 0, name, ctypes.byref(size)) or not self.process_times(
                    handle, ctypes.byref(created), ctypes.byref(exited), ctypes.byref(kernel), ctypes.byref(user)):
                raise ValueError("The executable path or process generation is unavailable")
        finally:
            self.close(handle)
        image = Path(name.value)
        if (os.path.normcase(str(image)) != os.path.normcase(str(self.executable)) or not plain_path(image)
                or not image.is_file()):
            raise ValueError("Select the configured stock OpenTrack.exe process")
        with image.open("rb") as file:
            checksum = file_digest(file, "sha256").hexdigest()
        if checksum != EXPECTED_EXE_SHA256:
            raise ValueError("The running image's on-disk file does not match the reviewed stock fingerprint")
        generation = (created.dwHighDateTime << 32) | created.dwLowDateTime
        return ObservedProcess(pid, str(generation), str(image), checksum)

    def windows(self, pid):
        found = []

        @self.callback
        def visit(hwnd, _):
            owner = wintypes.DWORD()
            thread = self.owner(hwnd, ctypes.byref(owner))
            if owner.value != pid or not thread or not self.visible(hwnd):
                return True
            title, kind = ctypes.create_unicode_buffer(513), ctypes.create_unicode_buffer(257)
            title_length = self.window_title(hwnd, title, len(title))
            class_length = self.window_class(hwnd, kind, len(kind))
            if (0 < title_length < len(title) - 1 and 0 < class_length < len(kind) - 1
                    and self.owner(hwnd, ctypes.byref(owner)) == thread and owner.value == pid):
                found.append(ObservedWindow(int(hwnd), thread, kind.value, title.value))
            return True

        if not self.enumerate(visit, 0):
            raise ValueError("The OS could not enumerate visible original windows in this desktop session")
        return found


    def _menu_item(self, menu, labels):
        if not menu or not 0 < self.menu_count(menu) <= 128:
            return None
        matched = []
        value = ctypes.create_unicode_buffer(257)
        for index in range(self.menu_count(menu)):
            length = self.menu_text(menu, index, value, len(value), 0x0400)  # MF_BYPOSITION
            if not 0 < length < len(value) - 1:
                continue
            if _menu_label(value.value) in labels:
                matched.append(index)
        return matched[0] if len(matched) == 1 else None

    def open_save_as(self, window):
        hwnd = window.window_handle
        _assert(self.visible_foreground() == hwnd and self.enabled(hwnd),
                "The reviewed worksheet must be the active original window")
        menu = self.menu(hwnd)
        document_index = self._menu_item(menu, {"document", "file", "文档", "文件", "檔案"})
        _assert(document_index is not None, "The worksheet does not expose an unambiguous Win32 Document or File menu")
        document_menu = self.submenu(menu, document_index)
        item = self._menu_item(document_menu, SAVE_AS_LABELS)
        _assert(item is not None and not self.submenu(document_menu, item),
                "The native menu does not expose a single Save As command")
        ident = self.menu_item_id(document_menu, item)
        state = self.menu_state(document_menu, item, 0x0400)
        _assert(0 < ident <= 0xffff and not state & 3 and self.visible_foreground() == hwnd
                and self.enabled(hwnd), "The original Save As menu command is unavailable")
        _assert(self.post(hwnd, 0x0111, ident, 0), "Windows did not queue the original Save As menu command")

    def _class(self, handle):
        value = ctypes.create_unicode_buffer(64)
        return value.value.casefold() if handle and self.window_class(handle, value, len(value)) else ""

    def _owned_by(self, child, window):
        current = child
        for _ in range(8):
            current = self.related_window(current, 4)  # GW_OWNER
            if current == window:
                return True
            if not current:
                return False
        return False

    def save_controls(self, process, window, dialog_handle, expected_title):
        matches = [item for item in self.windows(process.process_id) if item.window_handle == dialog_handle]
        matches = [item for item in matches if item.thread_id == window.thread_id
                   and item.window_class == "#32770" and item.title == expected_title
                   and _menu_label(item.title) in SAVE_AS_LABELS]
        _assert(len(matches) == 1 and self.visible_foreground() == dialog_handle
                and self._owned_by(dialog_handle, window.window_handle) and not self.enabled(window.window_handle),
                "The foreground Save As dialog must belong to the exact reviewed worksheet")
        edits = set()

        @self.callback
        def find_edit(hwnd, _):
            if self._class(hwnd) == "edit" and self.visible(hwnd) and self.enabled(hwnd):
                edits.add(int(hwnd))
            return True

        direct = self.child_item(dialog_handle, 0x0480)  # edt1, common file dialog filename edit
        if direct:
            find_edit(direct, 0)
        combo = self.child_item(dialog_handle, 0x047c)  # cmb13, common file dialog filename combo
        if self._class(combo) in {"combobox", "comboboxex32"}:
            self.enum_children(combo, find_edit, 0)
        button = self.child_item(dialog_handle, 1)  # IDOK
        _assert(len(edits) == 1 and self._class(button) == "button" and self.visible(button) and self.enabled(button),
                "The original filename edit and dialog Save button could not be bound")
        edit = next(iter(edits))
        _assert(self.is_child(dialog_handle, edit) and self.is_child(dialog_handle, button),
                "The approved Save As controls have changed")
        return edit, button

    def set_save_filename(self, edit, target):
        text = str(target)
        try:
            ansi = text.encode("mbcs", errors="strict")
            fits = len(ansi) < 260 and ansi.decode("mbcs", errors="strict") == text
        except UnicodeError:
            fits = False
        _assert(fits, "The approved filename must fit the original Windows ANSI Save As dialog")
        value = ctypes.create_unicode_buffer(text)
        result = ctypes.c_size_t()
        _assert(self.send(edit, 0x000c, 0, ctypes.addressof(value), 0x0023, 2000, ctypes.byref(result))
                and result.value, "The original filename control did not take the approved path")
        self.check_save_filename(edit, target)

    def check_save_filename(self, edit, target):
        observed = ctypes.create_unicode_buffer(260)
        result = ctypes.c_size_t()
        _assert(self.send(edit, 0x000d, len(observed), ctypes.addressof(observed), 0x0023, 2000, ctypes.byref(result))
                and observed.value == str(target), "The filename control did not read back the exact approved path")

    def click_save(self, dialog, button):
        _assert(self.visible_foreground() == dialog and self.is_child(dialog, button) and self.enabled(button)
                and self.post(dialog, 0x0111, 1, button),
                "Windows did not queue Save in the bound original dialog")


SAVE_AS_LABELS = {"save as", "另存为", "另存新档", "另存新檔"}


def _menu_label(title):
    return title.split("\t", 1)[0].replace("&", "").strip().casefold().rstrip(".…").strip()


def _assert(condition, text):
    if not condition:
        raise ValueError(text)


def _title_has_stem(title, stem):
    return re.search(r"(?<![\w-])" + re.escape(stem) + r"(?![\w-])", title, re.IGNORECASE) is not None


def _position(model):
    chain = model.clazz
    for _ in range(12):
        if chain is None or chain.name == b"OTGraphicModel":
            break
        chain = chain.superclass
    _assert(chain is not None and chain.name == b"OTGraphicModel" and chain.version in (0, 1) and model.contents[2].encodings == [b"f"]
            and model.contents[3].encodings == [b"f"], "The witnessed native position does not have the reviewed layout")
    return [model.contents[2].value, model.contents[3].value]


def _label_text(raw, graphic_id):
    _, _, _, _, rtf = saved_rich_labels.label_record(raw, graphic_id)
    runs = saved_rich_labels.parse_rtf(rtf)[3]
    _assert(not any(run.paragraph for run in runs), "Use a single-paragraph standalone label for a text witness")
    return "".join(run.text for run in runs)


def _edge_profile_value(edge, field):
    if field in EDGE_NAME_SLOTS:
        return writer.string(edge.contents[EDGE_NAME_SLOTS[field]].value)
    if field in EDGE_FLAG_MASKS:
        flags = edge.contents[EDGE_FLAGS_SLOT].value
        _assert(type(flags) is int and 0 <= flags <= 3,
                "The saved Edge flags must use the reviewed same-speed and rack-rail layout")
        return bool(flags & EDGE_FLAG_MASKS[field])
    return edge.contents[9].values[EDGE_PROFILE_SLOTS[field]]


def _review_equal_speed_rows(edge):
    keys = [catalogs.text(key) for key in catalogs.array(edge.contents[15].value)]
    table = course_factories.dictionary(edge.contents[16].value)
    _assert(len(keys) == len(set(keys)) and set(keys) == set(table),
            "The original directional speed keys and dictionary differ")
    for key in keys:
        speed = route_factory.layout(table[key], "OTSpeed", 0, ["@", "i", "i", "i"])
        first, reverse = (speed.contents[slot].value for slot in (1, 2))
        _assert(catalogs.text(speed.contents[0].value) == key and type(first) is int and type(reverse) is int,
                "The original speed row does not match the reviewed train and directional integer layout")
        _assert(first == reverse,
                "Enabling the original same-speed checkbox requires already equal limits in both directions for every train type")


def _file_facts(raw, witnesses):
    root, _ = writer.load_next_compatible(raw)
    models, by_id = route_factory.document(root)
    facts = []
    for witness in witnesses:
        model = by_id.get(witness.graphic_id)
        kind = writer.kind(model)
        fact = {"graphic_id": witness.graphic_id, "class_name": kind}
        if kind == witness.class_name:
            if witness.position_xy is not None:
                fact["position_xy"] = _position(model)
            edge_fields = [field for field in EDGE_PROFILE_FIELDS if _has_edge_witness(witness, field)]
            if edge_fields:
                route_factory.layout(model, kind, 3, route_factory.EDGE, graphic=True)
                fact.update({f"edge_{field}": _edge_profile_value(model, field) for field in edge_fields})
            if witness.standalone_label_text is not None:
                fact["standalone_label_text"] = _label_text(raw, witness.graphic_id)
        facts.append(fact)
    return len(models), tuple(facts)


def _expected(witness):
    record = witness.model_dump(exclude_none=True)
    if witness.position_xy is not None:
        record["position_xy"] = [_float32(value) for value in witness.position_xy]
    for field in EDGE_PROFILE_FIELDS:
        key = f"edge_{field}"
        if _has_edge_witness(witness, field):
            record[key] = _edge_value(field, getattr(witness, key))
    return record


def _retained_witness(fact, graphic_id, approved_fields):
    if fact["graphic_id"] != graphic_id:
        return fact
    return {key: value for key, value in fact.items() if key not in approved_fields}


def _edge_profile_state(blob, graphic_id, expected):
    root, _ = writer.load_next_compatible(blob)
    _, by_id = route_factory.document(root)
    edge = by_id.get(graphic_id)
    _assert(writer.kind(edge) == "OTEdgeModel", "The reviewed Edge is absent from the original archive")
    route_factory.layout(edge, "OTEdgeModel", 3, route_factory.EDGE, graphic=True)
    endpoints = [edge.contents[slot].value for slot in (7, 8)]
    end_ids = [end.contents[0].value for end in endpoints if writer.kind(end) == "OTEndModel"]
    _assert(len(end_ids) == 2 and end_ids[0] != end_ids[1]
            and all(by_id.get(ident) is end for ident, end in zip(end_ids, endpoints, strict=True)),
            "The reviewed Edge must have two distinct, document-owned Ends")
    for field, value in expected.items():
        actual = _edge_profile_value(edge, field)
        if field in ("radius_m", "gradient_per_mille"):
            matches = pack("<f", actual) == pack("<f", value)
        else:
            matches = actual == value
        _assert(matches, f"The original archive {field} differs for the reviewed Edge")
    return root, edge, end_ids


def _dir_identity(path):
    _assert(path.is_dir() and plain_path(path), "The Save As parent must be a regular local directory")
    info = path.stat()
    return info.st_dev, info.st_ino


class ExternalWorksheetHandoffTools(ArchiveTools):
    def __init__(self, root):
        super().__init__(root)
        self.pending = {}
        self.lock = Lock()

    def _windows(self):
        return StockWindows(self.root / "OpenTrack.app/OpenTrack.exe")

    def _path(self, value):
        path = self.path(value)
        _assert(path.suffix.lower() == ".opentrack" and ":" not in str(path)[2:] and plain_path(path),
                "Use a regular local .opentrack file, without alternate streams or redirects")
        return path

    def inspect(self, args):
        require_authorization(self.root)
        try:
            desktop = self._windows()
            process = desktop.process(args.pid)
            windows = desktop.windows(args.pid)
            _assert(desktop.process(args.pid) == process, "The verified original process changed")
        except (OSError, ValueError) as exc:
            raise APIError("EXTERNAL_WORKSHEET_WINDOW_UNAVAILABLE", str(exc)[:350]) from exc
        return {"process": asdict(process), "windows": [asdict(window) for window in windows],
                "worksheet_object_identified": False, "external_runtime_modified": False}

    def prepare(self, args):
        require_authorization(self.root)
        try:
            desktop = self._windows()
            process = desktop.process(args.pid)
            windows = desktop.windows(args.pid)
            matches = [window for window in windows if window.window_handle == args.window_handle]
            _assert(len(matches) == 1 and matches[0].title == args.expected_title,
                    "The reviewed visible original window title no longer matches")
            window = matches[0]
            target = self._path(args.target_path)
            parent = _dir_identity(target.parent)
            _assert(not target.exists() and not any(_title_has_stem(row.title, target.stem) for row in windows),
                    "Choose a new Save As path whose basename is absent from the original window titles")
            witnesses = tuple(args.expected_graphics)
            source, source_sha, before, edge_edit = None, None, (), None
            if args.source is not None:
                source = self._path(args.source.path)
                source_raw = self.secure_bytes(source)
                source_sha = sha(source_raw)
                _assert(source_sha == args.source.sha256 and _title_has_stem(window.title, source.stem),
                        "The named baseline SHA or its corresponding title does not match")
                _assert(sum(_title_has_stem(row.title, source.stem) for row in windows) == 1,
                        "The original process contains ambiguous windows with the same basename")
                _, before = _file_facts(source_raw, witnesses)
                _assert(any(fact != _expected(witness) for fact, witness in zip(before, witnesses, strict=True)),
                        "Include at least one expected pending change absent from the named disk baseline")
            else:
                _assert(window.title.casefold().startswith("untitled"),
                        "A no-baseline handoff requires the stock English Untitled worksheet title")
            edit = args.edge_profile_edit or args.edge_length_edit
            if edit is not None:
                final_target = self._path(edit.target_path)
                final_parent = _dir_identity(final_target.parent)
                _assert(final_target.stem.casefold() != target.stem.casefold() and not final_target.exists()
                        and not any(_title_has_stem(row.title, final_target.stem) for row in windows),
                        "Choose a fresh final Save As path with a different unused worksheet basename")
                if source is not None:
                    before_profile, _ = _edge_edit_values(edit)
                    approved = {f"edge_{field}" for field in before_profile}
                    _assert(any(_retained_witness(fact, edit.graphic_id, approved)
                                != _retained_witness(_expected(witness), edit.graphic_id, approved)
                                for fact, witness in zip(before, witnesses, strict=True)),
                            "Witness a prior unsaved graphic change independently of the approved Edge fields")
                edge_edit = EdgeEditContinuation(edit, final_target, final_parent, source, source_sha)
            _assert(desktop.process(args.pid) == process, "The original process changed during binding")
        except (OSError, ValueError, TypeError, IndexError, KeyError, AttributeError, OverflowError) as exc:
            raise APIError("EXTERNAL_WORKSHEET_HANDOFF_REJECTED", str(exc)[:450]) from exc
        ticket = uuid4().hex
        expiry = monotonic() + TICKET_SECONDS
        pending = PendingHandoff(process, window, target, parent, source, source_sha, witnesses, before, expiry,
                                 edge_edit=edge_edit)
        with self.lock:
            self.pending = {key: value for key, value in self.pending.items() if value.expires > monotonic()}
            if len(self.pending) >= 32:
                raise APIError("EXTERNAL_WORKSHEET_HANDOFF_LIMIT", "Finish existing worksheet handoffs first.")
            if any(row.reserved_targets() & pending.reserved_targets()
                   or (row.process == process and row.window.window_handle == window.window_handle)
                   for row in self.pending.values()):
                raise APIError("EXTERNAL_WORKSHEET_HANDOFF_CONFLICT", "The source window or destination already has an active handoff.")
            self.pending[ticket] = pending
        result = {
            "handoff_id": ticket, "process": asdict(process), "window": asdict(window),
            "gui_action": "Document > Save As", "target_absolute_path": str(target),
            "target_path": target.relative_to(self.root).as_posix(),
            "named_source_sha256": source_sha, "dirty_state_observed": False,
            "same_server_session_required": True, "expires_in_seconds": int(TICKET_SECONDS),
        }
        if edge_edit:
            result["phase"] = "save_unedited_checkpoint"
            result["final_target_absolute_path"] = str(edge_edit.final_target)
        return result

    def execute(self, args):
        require_authorization(self.root)
        with self.lock:
            ticket = self.pending.get(args.handoff_id)
            if ticket is None or ticket.expires <= monotonic():
                raise APIError("EXTERNAL_WORKSHEET_HANDOFF_UNAVAILABLE", "Prepare a new handoff in this same server session.")
            try:
                desktop = self._windows()
                pid = ticket.process.process_id
                _assert(desktop.process(pid) == ticket.process and ticket.window in desktop.windows(pid),
                        "The bound original process or worksheet window has changed")
                _assert(_dir_identity(ticket.target.parent) == ticket.parent_identity
                        and plain_path(ticket.target) and not ticket.target.exists(),
                        "The approved Save As target must still be absent in the same directory")
                if ticket.source is not None:
                    _assert(sha(self.secure_bytes(ticket.source)) == ticket.source_sha,
                            "The original named baseline has changed")
                if args.action == "open_save_as":
                    _assert(not ticket.menu_dispatched and not ticket.save_dispatched,
                            "This handoff has already queued an original command")
                    desktop.open_save_as(ticket.window)
                    self.pending[args.handoff_id] = replace(ticket, menu_dispatched=True)
                    status = "save_as_requested"
                else:
                    _assert(not ticket.save_dispatched, "Use the verifier after a queued Save, or prepare a new handoff")
                    dialog, title = args.dialog_handle, args.expected_dialog_title
                    control, button = desktop.save_controls(ticket.process, ticket.window, dialog, title)
                    desktop.set_save_filename(control, ticket.target)
                    _assert(desktop.process(pid) == ticket.process and ticket.window in desktop.windows(pid)
                            and desktop.save_controls(ticket.process, ticket.window, dialog, title) == (control, button)
                            and _dir_identity(ticket.target.parent) == ticket.parent_identity
                            and plain_path(ticket.target) and not ticket.target.exists(),
                            "The dialog or approved file identity changed before native Save")
                    desktop.check_save_filename(control, ticket.target)
                    desktop.click_save(dialog, button)
                    self.pending[args.handoff_id] = replace(ticket, save_dispatched=True)
                    status = "save_queued"
            except (OSError, ValueError, TypeError) as exc:
                raise APIError("EXTERNAL_WORKSHEET_GUI_UNVERIFIED", str(exc)[:450]) from exc
        return {
            "handoff_id": args.handoff_id, "status": status, "window_handle": ticket.window.window_handle,
            "dialog_handle": args.dialog_handle, "target_absolute_path": str(ticket.target),
            "archive_cold_read_verified": False,
        }

    def _edge_edit_readback(self, ticket, window, data, facts, windows):
        continuation = ticket.edge_edit
        edit = continuation.edit
        before_profile, after_profile = _edge_edit_values(edit)
        original_length_request = isinstance(edit, ExternalEdgeLengthEdit)
        requires_equal_speed_rows = after_profile.get(EDGE_EQUAL_SPEED_FIELD) is True
        if original_length_request:
            profile_receipt = {"before_length_m": edit.before_length_m, "after_length_m": edit.after_length_m}
        else:
            profile_receipt = {
                "edge_profile_before": before_profile, "edge_profile_after": after_profile,
                "approved_edge_fields": list(before_profile),
                "gui_edge_profile_input": edit.after.model_dump(exclude_none=True),
            }
        if continuation.checkpoint_sha is None:
            _, checkpoint_edge, end_ids = _edge_profile_state(data, edit.graphic_id, before_profile)
            if requires_equal_speed_rows:
                _review_equal_speed_rows(checkpoint_edge)
            checkpoint_sha = sha(data)
            final_target = continuation.final_target
            _assert(_dir_identity(final_target.parent) == continuation.final_parent_identity
                    and plain_path(final_target) and not final_target.exists()
                    and not any(_title_has_stem(row.title, final_target.stem) for row in windows),
                    "The final Save As target must remain fresh before continuing in the original window")
            witnesses = tuple(
                witness.model_copy(update={f"edge_{field}": value for field, value in after_profile.items()
                                           if _has_edge_witness(witness, field)})
                if witness.graphic_id == edit.graphic_id else witness
                for witness in ticket.witnesses
            )
            next_ticket = replace(ticket, window=window, target=final_target,
                                  parent_identity=continuation.final_parent_identity, source=ticket.target,
                                  source_sha=checkpoint_sha, witnesses=witnesses, before=facts,
                                  menu_dispatched=False, save_dispatched=False,
                                  edge_edit=replace(continuation, checkpoint_sha=checkpoint_sha))
            if original_length_request:
                guidance = ("Select only the reviewed Edge, check its ID and Length [m] in the original Inspector, "
                            "enter the approved new length, commit the field, then use Document > Save As")
            else:
                guidance = ("Select only the reviewed Edge and check its ID, ordered Ends and approved fields "
                            "in the original Inspector")
                if EDGE_EQUAL_SPEED_FIELD in after_profile:
                    state = "on" if requires_equal_speed_rows else "off"
                    guidance += f", set the Same Speed checkbox {state}"
                for field, title in (("track_name", "Track Name"), ("line_name", "Line Name")):
                    if field in after_profile:
                        guidance += f", set {title} to the approved text"
                if EDGE_TUNNEL_FIELD in after_profile:
                    guidance += ", select the approved Tunnel preset or factor"
                for field, title in (("loop_type_raw", "Loop"), ("dlink_type_raw", "Overlap/Slip"), ("rack_rail", "Rack Rail")):
                    if field in after_profile:
                        state = after_profile[field] if field == "rack_rail" else after_profile[field] == 2
                        guidance += f", set {title} {'on' if state else 'off'}"
                guidance += ", commit the specified values, then use Document > Save As"
            return next_ticket, {
                "phase": "edit_edge_in_original_window",
                "edge_graphic_id": edit.graphic_id, "end_ids": end_ids,
                "checkpoint_sha256": checkpoint_sha, "final_target_absolute_path": str(final_target),
                "gui_action": guidance,
                **profile_receipt,
            }

        checkpoint = self.secure_bytes(ticket.source)
        _assert(sha(checkpoint) == continuation.checkpoint_sha, "The original GUI checkpoint was modified")
        before_root, before_edge, end_ids = _edge_profile_state(checkpoint, edit.graphic_id, before_profile)
        after_root, after_edge, after_ids = _edge_profile_state(data, edit.graphic_id, after_profile)
        if requires_equal_speed_rows:
            _review_equal_speed_rows(after_edge)
        for field, value in after_profile.items():
            if field in EDGE_NAME_SLOTS:
                # Compare the rest of each archive in its own object graph;
                # attaching a string from a different parse would lose aliases.
                slot = EDGE_NAME_SLOTS[field]
                before_edge.contents[slot].value = after_edge.contents[slot].value = None
            elif field in EDGE_FLAG_MASKS:
                flags = before_edge.contents[EDGE_FLAGS_SLOT]
                mask = EDGE_FLAG_MASKS[field]
                flags.value = (flags.value & ~mask) | (mask if value else 0)
            else:
                slot = EDGE_PROFILE_SLOTS[field]
                before_edge.contents[9].values[slot] = after_edge.contents[9].values[slot]
        _assert(end_ids == after_ids and writer.fingerprint(before_root) == writer.fingerprint(after_root),
                "The original Save As changed the worksheet object graph beyond the approved Edge profile fields")
        if continuation.original_source is not None:
            _assert(sha(self.secure_bytes(continuation.original_source)) == continuation.original_sha,
                    "The pre-checkpoint named worksheet was changed")
        return None, {
            "phase": "edge_length_edit_verified" if original_length_request else "edge_profile_edit_verified",
            "edge_graphic_id": edit.graphic_id, "end_ids": end_ids,
            "checkpoint_path": ticket.source.relative_to(self.root).as_posix(),
            "checkpoint_sha256": continuation.checkpoint_sha,
            "original_named_source_preserved": True if continuation.original_source is not None else None,
            ("single_edge_length_delta_verified" if original_length_request
             else "single_edge_profile_delta_verified"): True,
            **({"directional_speed_table_preserved": True,
                "equal_directional_speed_rows_verified_for_enable": requires_equal_speed_rows}
               if EDGE_EQUAL_SPEED_FIELD in after_profile else {}),
            **profile_receipt,
        }

    def verify(self, args):
        require_authorization(self.root)
        with self.lock:
            ticket = self.pending.get(args.handoff_id)
        if ticket is None or ticket.expires <= monotonic():
            raise APIError("EXTERNAL_WORKSHEET_HANDOFF_UNAVAILABLE", "Prepare a new handoff in this same server session.")
        try:
            desktop = self._windows()
            pid = ticket.process.process_id
            _assert(desktop.process(pid) == ticket.process, "The original process generation has changed")
            windows = desktop.windows(pid)
            matches = [row for row in windows if _title_has_stem(row.title, ticket.target.stem)]
            _assert(len(matches) == 1 and matches[0].window_handle == ticket.window.window_handle
                    and matches[0].thread_id == ticket.window.thread_id and matches[0].window_class == ticket.window.window_class,
                    "The original window must remain open with the new Save As basename")
            _assert(_dir_identity(ticket.target.parent) == ticket.parent_identity and plain_path(ticket.target),
                    "The target parent or regular-path binding has changed")
            data = self.secure_bytes(ticket.target)
            count, after = _file_facts(data, ticket.witnesses)
            _assert(count > 0 and after == tuple(_expected(witness) for witness in ticket.witnesses),
                    "The new archive does not contain every reviewed graphic witness")
            next_ticket, edit_receipt = None, {}
            if ticket.edge_edit:
                next_ticket, edit_receipt = self._edge_edit_readback(ticket, matches[0], data, after, windows)
            if ticket.source is not None:
                _assert(sha(self.secure_bytes(ticket.source)) == ticket.source_sha,
                        "The previous named worksheet was overwritten or changed")
            _assert(self.secure_bytes(ticket.target) == data and desktop.process(pid) == ticket.process,
                    "The artifact or original process changed during readback")
            recent = [row for row in desktop.windows(pid) if _title_has_stem(row.title, ticket.target.stem)]
            _assert(recent == matches, "The named window changed during readback")
        except (OSError, ValueError, TypeError, IndexError, KeyError, AttributeError, OverflowError) as exc:
            raise APIError("EXTERNAL_WORKSHEET_HANDOFF_UNVERIFIED", str(exc)[:450]) from exc
        with self.lock:
            if self.pending.get(args.handoff_id) is not ticket:
                raise APIError("EXTERNAL_WORKSHEET_HANDOFF_UNAVAILABLE", "The handoff was already verified.")
            if next_ticket is None:
                del self.pending[args.handoff_id]
            else:
                self.pending[args.handoff_id] = next_ticket
        return {
            "handoff_id": args.handoff_id, "process": asdict(ticket.process), "window": asdict(matches[0]),
            "target_absolute_path": str(ticket.target), "target_path": ticket.target.relative_to(self.root).as_posix(),
            "target_sha256": sha(data), "graphic_count": count, "before_on_disk": list(ticket.before),
            "verified_graphics": list(after), "same_visible_window_observed": True,
            "named_source_preserved": True if ticket.source else None,
            "archive_cold_read_verified": True, "fresh_native_reopen_verified": False,
            "live_internal_state_observed": False, "external_runtime_modified": False,
            **edit_receipt,
        }


def tool_definitions(root):
    service = ExternalWorksheetHandoffTools(root)
    return [
        ("opentrack_inspect_external_worksheet_windows",
         "Read visible top-level window metadata for an independently opened, SHA-matched stock OpenTrack PID.",
         InspectExternalWorksheetWindows, service.inspect),
        ("opentrack_prepare_external_worksheet_handoff",
         "Bind a reviewed original window and Save As witnesses, with an optional same-window Edge length, gradient, radius or equal-directional-speed flag edit checkpoint.",
         PrepareExternalWorksheetHandoff, service.prepare),
        ("opentrack_execute_external_worksheet_handoff",
         "Queue the bound original Save As menu or submit its exact native Windows dialog to a reviewed fresh path.",
         ExecuteExternalWorksheetHandoff, service.execute, False, False),
        ("opentrack_verify_external_worksheet_handoff",
         "Reconcile GUI Save As with the same original window and graphic witnesses, or verify a checkpointed single Edge edit.",
         VerifyExternalWorksheetHandoff, service.verify),
    ]
