"""Lossless pixel evidence from a paused worksheet in an owned original GUI session."""

from __future__ import annotations

import ctypes
from ctypes import wintypes
from dataclasses import dataclass
from datetime import datetime, timezone
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import re
import struct
from tempfile import TemporaryDirectory
import zlib

from .client import RuntimeBridgeSession, _import_license_authorization


class LampCaptureError(RuntimeError):
    """The capture could not bind original visible pixels to the paused session."""


@dataclass(frozen=True)
class PixelRect:
    """Half-open rectangle in physical pixels. Origin is the upper left."""

    x: int
    y: int
    width: int
    height: int

    def validate(self, width: int, height: int) -> None:
        if (any(type(v) is not int for v in (self.x, self.y, self.width, self.height))
                or self.x < 0 or self.y < 0 or self.width < 1 or self.height < 1
                or self.x + self.width > width or self.y + self.height > height):
            raise LampCaptureError('Capture rectangle lies outside its reviewed viewport')


@dataclass(frozen=True)
class NativeWindow:
    """Pin the exact original title, client size and optional client-relative viewport."""

    title: str
    width: int
    height: int
    viewport: PixelRect | None = None

    def region(self) -> PixelRect:
        if (not isinstance(self.title, str) or not self.title.strip() or len(self.title) > 500
                or type(self.width) is not int or type(self.height) is not int
                or not 1 <= self.width <= 8192 or not 1 <= self.height <= 8192):
            raise LampCaptureError('Expected reviewed original window title and client dimensions')
        bounds = self.viewport or PixelRect(0, 0, self.width, self.height)
        bounds.validate(self.width, self.height)
        if bounds.width * bounds.height > 8192 * 2160:
            raise LampCaptureError('Capture exceeds the bounded original viewport size')
        return bounds


@dataclass(frozen=True)
class MainSignalPixels:
    """Pinned signal and owner IDs with a rectangle relative to the worksheet viewport."""

    signal_id: int
    end_id: int
    bounds: PixelRect


class _BitmapHeader(ctypes.Structure):
    _fields_ = [
        ('size', wintypes.DWORD), ('width', wintypes.LONG), ('height', wintypes.LONG),
        ('planes', wintypes.WORD), ('bits', wintypes.WORD), ('compression', wintypes.DWORD),
        ('image_size', wintypes.DWORD), ('x_ppm', wintypes.LONG), ('y_ppm', wintypes.LONG),
        ('color_count', wintypes.DWORD), ('important_count', wintypes.DWORD),
    ]


class _BitmapInfo(ctypes.Structure):
    _fields_ = [('header', _BitmapHeader), ('colors', wintypes.DWORD * 1)]


def _api(dll, name, result, *args):
    fn = getattr(dll, name)
    fn.restype = result
    fn.argtypes = args
    return fn


def _win_error(action):
    return LampCaptureError(f'{action} failed with Windows error {ctypes.get_last_error()}')


def _intersects(first, second):
    return first[0] < second[2] and second[0] < first[2] and first[1] < second[3] and second[1] < first[3]


class _DesktopPixels:
    """Only expose current visible client pixels from the selected owned windows."""

    def __init__(self):
        user = ctypes.WinDLL('user32', use_last_error=True)
        gdi = ctypes.WinDLL('gdi32', use_last_error=True)
        dwm = ctypes.WinDLL('dwmapi', use_last_error=True)
        h, i, u, flag = wintypes.HANDLE, ctypes.c_int, wintypes.UINT, wintypes.BOOL
        rect = ctypes.POINTER(wintypes.RECT)
        point = ctypes.POINTER(wintypes.POINT)
        pointer = ctypes.c_void_p
        self.top = _api(user, 'GetTopWindow', h, h)
        self.next = _api(user, 'GetWindow', h, h, u)
        self.is_visible = _api(user, 'IsWindowVisible', flag, h)
        self.is_iconic = _api(user, 'IsIconic', flag, h)
        self.owner = _api(user, 'GetWindowThreadProcessId', wintypes.DWORD, h, ctypes.POINTER(wintypes.DWORD))
        self.title = _api(user, 'GetWindowTextW', i, h, wintypes.LPWSTR, i)
        self.client = _api(user, 'GetClientRect', flag, h, rect)
        self.window = _api(user, 'GetWindowRect', flag, h, rect)
        self.origin = _api(user, 'ClientToScreen', flag, h, point)
        self.metric = _api(user, 'GetSystemMetrics', i, i)
        self.context = _api(user, 'SetThreadDpiAwarenessContext', h, h)
        self.dc = _api(user, 'GetDC', h, h)
        self.release = _api(user, 'ReleaseDC', i, h, h)
        self.attribute = _api(dwm, 'DwmGetWindowAttribute', wintypes.LONG, h, wintypes.DWORD, pointer, wintypes.DWORD)
        self.memory = _api(gdi, 'CreateCompatibleDC', h, h)
        self.bitmap = _api(gdi, 'CreateDIBSection', h, h, ctypes.POINTER(_BitmapInfo), u, ctypes.POINTER(pointer), h, u)
        self.select = _api(gdi, 'SelectObject', h, h, h)
        self.blit = _api(gdi, 'BitBlt', flag, h, i, i, i, i, h, i, i, wintypes.DWORD)
        self.flush = _api(gdi, 'GdiFlush', flag)
        self.delete_bitmap = _api(gdi, 'DeleteObject', flag, h)
        self.delete_memory = _api(gdi, 'DeleteDC', flag, h)
        self.previous_context = None

    def __enter__(self):
        self.previous_context = self.context(ctypes.c_void_p(-4))
        if not self.previous_context:
            raise _win_error('Physical per-monitor DPI context')
        return self

    def __exit__(self, *exc):
        if self.previous_context:
            self.context(self.previous_context)

    def stacking(self):
        windows, seen = [], set()
        handle = self.top(None)
        while handle:
            if handle in seen or len(seen) >= 10000:
                raise LampCaptureError('Original desktop Z order changed during sampling')
            seen.add(handle)
            cloaked = wintypes.DWORD()
            if self.is_visible(handle) and not self.is_iconic(handle) and not (
                    self.attribute(handle, 14, ctypes.byref(cloaked), ctypes.sizeof(cloaked)) == 0 and cloaked.value):
                windows.append(handle)
            handle = self.next(handle, 2)  # GW_HWNDNEXT
        return windows

    def locate(self, request: NativeWindow, pid: int):
        stacking = self.stacking()
        matches = []
        for handle in stacking:
            owner_pid = wintypes.DWORD()
            thread = self.owner(handle, ctypes.byref(owner_pid))
            if owner_pid.value != pid or not thread:
                continue
            title = ctypes.create_unicode_buffer(512)
            if self.title(handle, title, len(title)) and title.value == request.title:
                matches.append((handle, thread))
        if len(matches) != 1:
            raise LampCaptureError(f'Expected one visible window of the owned original process titled {request.title!r}')
        handle, thread = matches[0]
        client = wintypes.RECT()
        origin = wintypes.POINT()
        if not self.client(handle, ctypes.byref(client)) or not self.origin(handle, ctypes.byref(origin)):
            raise _win_error('Original window client bounds')
        if (client.right - client.left, client.bottom - client.top) != (request.width, request.height):
            raise LampCaptureError(f'Original viewport differs from pinned physical dimensions for {request.title!r}')
        viewport = request.region()
        left, top = origin.x + viewport.x, origin.y + viewport.y
        screen = (left, top, left + viewport.width, top + viewport.height)
        desktop_left, desktop_top = self.metric(76), self.metric(77)
        desktop_right, desktop_bottom = desktop_left + self.metric(78), desktop_top + self.metric(79)
        if not (desktop_left <= screen[0] < screen[2] <= desktop_right and
                desktop_top <= screen[1] < screen[3] <= desktop_bottom):
            raise LampCaptureError('The reviewed viewport is not fully on the visible Windows desktop')
        for above in stacking[:stacking.index(handle)]:
            bounds = wintypes.RECT()
            if not self.window(above, ctypes.byref(bounds)):
                raise LampCaptureError('Desktop stack changed before original screenshot')
            if _intersects(screen, (bounds.left, bounds.top, bounds.right, bounds.bottom)):
                raise LampCaptureError(f'Another window covers the requested viewport of {request.title!r}')
        return {'hwnd': handle, 'pid': pid, 'thread_id': thread, 'title': request.title,
                'client_size_px': [request.width, request.height],
                'client_viewport_px': [viewport.x, viewport.y, viewport.width, viewport.height],
                'screen_bounds_px': list(screen)}

    def capture(self, observation):
        left, top, right, bottom = observation['screen_bounds_px']
        width, height = right - left, bottom - top
        screen_dc = self.dc(None)
        if not screen_dc:
            raise _win_error('Original desktop device context')
        memory = bitmap = saved = None
        invalid = ctypes.c_void_p(-1).value
        try:
            memory = self.memory(screen_dc)
            if not memory:
                raise _win_error('Screenshot memory context')
            info = _BitmapInfo()
            info.header = _BitmapHeader(ctypes.sizeof(_BitmapHeader), width, -height, 1, 32, 0, 0, 0, 0, 0, 0)
            pixels = ctypes.c_void_p()
            bitmap = self.bitmap(screen_dc, ctypes.byref(info), 0, ctypes.byref(pixels), None, 0)
            if not bitmap or not pixels.value:
                raise _win_error('Screenshot pixel buffer')
            saved = self.select(memory, bitmap)
            if not saved or saved == invalid:
                raise _win_error('Screenshot bitmap selection')
            if not self.blit(memory, 0, 0, width, height, screen_dc, left, top, 0x40CC0020) or not self.flush():
                raise _win_error('Original viewport pixel capture')
            bgra = ctypes.string_at(pixels, width * height * 4)
        finally:
            if saved and saved != invalid:
                self.select(memory, saved)
            if bitmap:
                self.delete_bitmap(bitmap)
            if memory:
                self.delete_memory(memory)
            self.release(None, screen_dc)
        rgb = bytearray(width * height * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = bgra[2::4], bgra[1::4], bgra[0::4]
        if len(rgb) < 6 or rgb == rgb[:3] * (width * height):
            raise LampCaptureError('Original screenshot is blank or has no distinguishable pixels')
        return width, height, bytes(rgb)


def _chunk(tag, data):
    return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))


def _encode_png(frame):
    width, height, rgb = frame
    row = width * 3
    contents = b''.join(b'\0' + rgb[i:i + row] for i in range(0, len(rgb), row))
    return (b'\x89PNG\r\n\x1a\n'
            + _chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
            + _chunk(b'IDAT', zlib.compress(contents))
            + _chunk(b'IEND', b''))


def _crop(frame, bounds):
    width, height, rgb = frame
    bounds.validate(width, height)
    rows = [(width * y + bounds.x) * 3 for y in range(bounds.y, bounds.y + bounds.height)]
    return bounds.width, bounds.height, b''.join(rgb[i:i + bounds.width * 3] for i in rows)


def _color_pixels(frame):
    width, height, rgb = frame
    red = green = yellow = 0
    for r, g, b in zip(rgb[0::3], rgb[1::3], rgb[2::3], strict=True):
        red += r >= 125 and r - max(g, b) >= 48
        green += g >= 125 and g - max(r, b) >= 48
        yellow += min(r, g) >= 125 and min(r, g) - b >= 48 and abs(r - g) < 48
    return {'red': red, 'green': green, 'yellow': yellow, 'total_pixels': width * height}


def _clock_bits(value):
    if type(value) not in (float, int) or not math.isfinite(value) or not 0 <= value <= 24855 * 86400:
        raise LampCaptureError('An exact finite original clock sample is required')
    return struct.unpack('<I', struct.pack('<f', value))[0]


def _sample(client, worksheet, signals, expected_bits, elements):
    original_clock = client.signal_stop_breakpoint_status()
    if (original_clock.get('simulation_state') != 'paused'
            or _clock_bits(original_clock.get('simulation_time_s')) != expected_bits):
        raise LampCaptureError('The owned original is no longer paused at the requested native clock')
    inspected = []
    for signal in signals:
        result = client.manual_signal_state(worksheet, signal.signal_id)
        if (result.get('signal_id') != signal.signal_id or result.get('end_id') != signal.end_id
                or _clock_bits(result.get('simulation_time_s')) != expected_bits
                or type(result.get('allows_passing_before')) is not bool
                or result.get('allows_passing_before') != result.get('allows_passing_after')):
            raise LampCaptureError('Original main-signal identity or state changed during capture')
        inspected.append(result)
    worker = None
    if elements:
        worker = client.call('read_simulation_elements', {'document_path': str(worksheet), 'element_ids': list(elements)})
        if worker.get('state') != 2 or _clock_bits(worker.get('time_s')) != expected_bits:
            raise LampCaptureError('Worker Safety Element sample differs from the paused GUI clock')
    return {'native_clock': original_clock, 'main_signals': inspected, 'worker_elements': worker}


def _identity_values(values, label):
    if (not isinstance(values, (list, tuple)) or any(type(value) is not int or not 0 <= value <= 2147483647 for value in values)
            or len(set(values)) != len(values)):
        raise LampCaptureError(f'Use unique exact nonnegative original {label} IDs')


def _bound_capture_paths(session, document, expected_sha, target):
    from opentrack_ai import native_execution as native

    if (not isinstance(expected_sha, str) or not re.fullmatch(r'[0-9a-f]{64}', expected_sha)
            or session.observe_runfile is None or session.data_root is None):
        raise LampCaptureError('An owned prepared run and exact worksheet SHA-256 are required')
    authority = _import_license_authorization()
    run = session.observe_runfile
    workspace = session.data_root.resolve(strict=True) / 'OTAI' / 'workspaces'
    candidates = [path for path in run.parents if path.is_relative_to(workspace)
                  and path.name == 'project' and path.parent.parent.name == 'runs']
    if len(candidates) != 1:
        raise LampCaptureError('The connected original lacks a unique owned capture project')
    project = candidates[0]
    evidence = project.parent / 'evidence'
    if (not document.is_absolute() or document.resolve(strict=True) != document
            or not document.is_relative_to(project) or document.suffix.casefold() != '.opentrack'
            or not authority.plain_path(document)):
        raise LampCaptureError('Capture the specified original worksheet inside the owned run project')
    if (not target.is_absolute() or not target.is_relative_to(evidence) or target == evidence
            or not target.parent.is_dir() or target.parent.resolve(strict=True) != target.parent
            or not authority.plain_path(target) or target.exists()):
        raise LampCaptureError('Use a fresh capture directory under the owned job evidence directory')
    relocation = json.loads(native.read_bounded(evidence / 'relocation.json', 4 * 1024 * 1024))
    relative, run_name = document.relative_to(project).as_posix(), run.relative_to(project).as_posix()
    hashes = relocation['effective_input_sha256']
    run_bytes = native.read_bounded(run, 1024 * 1024)
    roles = [value for key, value, _ in native.auxiliary.records(run_bytes) if key == 'Infrastructure Document']
    if (relocation['execution_root'] != project.as_posix() or relocation['run_file'] != run_name
            or hashes.get(relative) != expected_sha or hashes.get(run_name) != sha256(run_bytes).hexdigest()
            or document.as_posix() not in roles
            or sha256(native.read_bounded(document, 20 * 1024 * 1024)).hexdigest() != expected_sha):
        raise LampCaptureError('Worksheet or run differs from the sealed original-job bindings')
    return hashes[run_name]


def capture_paused_signal_lamps(
    session: RuntimeBridgeSession, *, document_path: str | Path, document_sha256: str,
    worksheet: NativeWindow, clock: NativeWindow, signals: list[MainSignalPixels],
    expected_simulation_time_s: float, output_directory: str | Path, element_ids: tuple[int, ...] = (),
):
    """Record owned original GUI images without driving, stepping, or inferring lamp state."""
    if (os.name != 'nt' or not isinstance(session, RuntimeBridgeSession) or not session.gui_run
            or session._client is None or session._proc is None or session._proc.poll() is not None):
        raise LampCaptureError('Use an active authorized original GUI RuntimeBridgeSession on Windows')
    info = session.session_info or {}
    pid = info.get('pid')
    if type(pid) is not int or pid <= 0 or info.get('gui_runfile') is not True or info.get('observation_only') is not True:
        raise LampCaptureError('The runtime bridge did not identify an owned original GUI child')
    client = session._client
    health = client.health()
    if (health.get('gui_runfile') is not True or health.get('observation_only') is not True
            or health.get('mock_mode') is not False):
        raise LampCaptureError('Capture requires the live nonmock original GUI bridge')
    document, target = Path(document_path), Path(output_directory)
    run_sha = _bound_capture_paths(session, document, document_sha256, target)
    pattern = r'(?<!\w)' + re.escape(document.stem) + r'(?!\w)'
    if not re.search(pattern, worksheet.title, flags=re.IGNORECASE):
        raise LampCaptureError('The original worksheet window title does not identify the bound document')
    viewport = worksheet.region()
    clock.region()
    if not 1 <= len(signals) <= 8 or not all(isinstance(signal, MainSignalPixels) for signal in signals):
        raise LampCaptureError('Mark one to eight main-signal pixel regions')
    _identity_values([signal.signal_id for signal in signals], 'Signal')
    _identity_values([signal.end_id for signal in signals], 'End')
    _identity_values(element_ids, 'Safety Element')
    if len(element_ids) > 16:
        raise LampCaptureError('At most sixteen exact Safety Element IDs can be sampled')
    for signal in signals:
        signal.bounds.validate(viewport.width, viewport.height)
    expected_bits = _clock_bits(expected_simulation_time_s)

    before = _sample(client, document, signals, expected_bits, element_ids)
    try:
        with _DesktopPixels() as desktop:
            observed = {key: desktop.locate(window, pid) for key, window in (('worksheet', worksheet), ('clock', clock))}
            frames = {key: desktop.capture(record) for key, record in observed.items()}
            if observed != {key: desktop.locate(window, pid) for key, window in (('worksheet', worksheet), ('clock', clock))}:
                raise LampCaptureError('Original window identity or viewport moved during capture')
    except (AttributeError, OSError) as exc:
        raise LampCaptureError('Original Windows pixel capture could not be initialized') from exc

    after = _sample(client, document, signals, expected_bits, element_ids)
    if before != after or session._proc.poll() is not None:
        raise LampCaptureError('The owned original paused state changed between the two observations')
    if _bound_capture_paths(session, document, document_sha256, target) != run_sha:
        raise LampCaptureError('The frozen owned-run source changed during capture')

    crops = []
    for signal in signals:
        bounds, name = signal.bounds, f'signal-{signal.signal_id}'
        frame = _crop(frames['worksheet'], bounds)
        frames[name] = frame
        crops.append({'signal_id': signal.signal_id, 'end_id': signal.end_id, 'image': name + '.png',
                      'worksheet_viewport_bounds_px': [bounds.x, bounds.y, bounds.width, bounds.height],
                      'qualified_rgb_pixels': _color_pixels(frame)})
    receipt = {
        'schema': 'opentrack-owned-gui-main-signal-pixels/1',
        'captured_utc': datetime.now(timezone.utc).isoformat(),
        'native_pid': pid, 'bridge_ui_thread_id': health.get('ui_thread_id'),
        'original_run_sha256': run_sha, 'document_path': document.as_posix(), 'document_sha256': document_sha256,
        'original_gui_capture': True, 'logical_signal_permission_used_as_lamp_color': False,
        'sim_clock_f32_bits': expected_bits, 'samples': {'before': before, 'after': after},
        'window_identities': observed, 'signal_regions': crops, 'images': {},
    }
    with TemporaryDirectory(prefix='.lamp-pixels-', dir=target.parent) as staging:
        stage = Path(staging) / 'capture'
        stage.mkdir()
        for name, frame in frames.items():
            payload = _encode_png(frame)
            path = stage / (name + '.png')
            path.write_bytes(payload)
            receipt['images'][path.name] = {'sha256': sha256(payload).hexdigest(), 'width': frame[0], 'height': frame[1]}
        (stage / 'receipt.json').write_text(json.dumps(receipt, indent=2, allow_nan=False) + '\n', encoding='utf-8')
        stage.rename(target)
    return receipt
