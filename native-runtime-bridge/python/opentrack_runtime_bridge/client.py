"""Zero-dependency Windows Named Pipe JSON-RPC client for the OpenTrack 1.7 allowlisted runtime bridge."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import subprocess
import sys
import time
from typing import Any, Protocol

ALLOWLISTED_OPS = frozenset(
    {
        "health",
        "open_document",
        "close_document",
        "save_as",
        "snapshot_graph",
        "create_double_vertex",
        "create_edge",
        "set_edge_attrs",
        "set_end_attrs",
        "merge_elements",
        "reset_elements",
        "set_exclusion_link",
        "delete_graphic",
        "search_and_fetch_routes",
        "read_simulation_elements",
        "step_simulation",
    }
)


class BridgeError(RuntimeError):
    """Structured error returned by the allowlisted runtime bridge."""

    def __init__(self, code: str, message: str, request_id: Any = None):
        super().__init__(f"{code}: {message}")
        self.code = code
        self.message = message
        self.request_id = request_id


class Transport(Protocol):
    def send_request(self, payload: dict[str, Any]) -> dict[str, Any]:
        ...

    def close(self) -> None:
        ...


GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
OPEN_EXISTING = 3
INVALID_HANDLE_VALUE = wintypes.HANDLE(-1).value
ERROR_PIPE_BUSY = 231

_kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
_kernel32.CreateFileW.argtypes = [
    wintypes.LPCWSTR,
    wintypes.DWORD,
    wintypes.DWORD,
    wintypes.LPVOID,
    wintypes.DWORD,
    wintypes.DWORD,
    wintypes.HANDLE,
]
_kernel32.CreateFileW.restype = wintypes.HANDLE
_kernel32.WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]
_kernel32.WaitNamedPipeW.restype = wintypes.BOOL
_kernel32.WriteFile.argtypes = [
    wintypes.HANDLE,
    wintypes.LPCVOID,
    wintypes.DWORD,
    ctypes.POINTER(wintypes.DWORD),
    wintypes.LPVOID,
]
_kernel32.WriteFile.restype = wintypes.BOOL
_kernel32.ReadFile.argtypes = [
    wintypes.HANDLE,
    wintypes.LPVOID,
    wintypes.DWORD,
    ctypes.POINTER(wintypes.DWORD),
    wintypes.LPVOID,
]
_kernel32.ReadFile.restype = wintypes.BOOL
_kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
_kernel32.CloseHandle.restype = wintypes.BOOL


class Win32NamedPipeTransport:
    """Direct Win32 Named Pipe client using stdlib ctypes (no pywin32 required)."""

    def __init__(self, pipe_name: str, connect_timeout_s: float = 10.0, max_response_bytes: int = 4 * 1024 * 1024):
        self.pipe_name = pipe_name
        self._max_response_bytes = max_response_bytes
        self._handle: int | None = None
        self._connect(connect_timeout_s)

    def _connect(self, timeout_s: float) -> None:
        deadline = time.monotonic() + timeout_s
        while True:
            handle = _kernel32.CreateFileW(
                self.pipe_name,
                GENERIC_READ | GENERIC_WRITE,
                0,
                None,
                OPEN_EXISTING,
                0,
                None,
            )
            if handle != INVALID_HANDLE_VALUE:
                self._handle = handle
                return
            err = ctypes.get_last_error()
            if time.monotonic() >= deadline:
                raise OSError(err, f"Failed to open named pipe {self.pipe_name} (Win32={err})")
            if err == ERROR_PIPE_BUSY:
                _kernel32.WaitNamedPipeW(self.pipe_name, 200)
            else:
                time.sleep(0.05)

    def send_request(self, payload: dict[str, Any]) -> dict[str, Any]:
        if self._handle is None:
            raise RuntimeError("Named pipe transport is closed")
        wire = (json.dumps(payload, separators=(",", ":"), ensure_ascii=True) + "\n").encode("utf-8")
        sent = 0
        wrote = wintypes.DWORD(0)
        while sent < len(wire):
            chunk = wire[sent:]
            ok = _kernel32.WriteFile(self._handle, chunk, len(chunk), ctypes.byref(wrote), None)
            if not ok or wrote.value == 0:
                err = ctypes.get_last_error()
                raise OSError(err, f"Named pipe WriteFile failed (Win32={err})")
            sent += wrote.value

        chunks = bytearray()
        byte_buf = (ctypes.c_char * 1)()
        got = wintypes.DWORD(0)
        while len(chunks) < self._max_response_bytes:
            ok = _kernel32.ReadFile(self._handle, byte_buf, 1, ctypes.byref(got), None)
            if not ok or got.value == 0:
                err = ctypes.get_last_error()
                raise OSError(err, f"Named pipe ReadFile failed (Win32={err})")
            ch = byte_buf[0]
            if ch == b"\n":
                break
            if ch != b"\r":
                chunks.extend(ch)
        else:
            raise BridgeError("RESPONSE_TOO_LARGE", "Response exceeded max_response_bytes")
        return json.loads(chunks.decode("utf-8"))

    def close(self) -> None:
        if self._handle is not None:
            _kernel32.CloseHandle(self._handle)
            self._handle = None


class RuntimeBridgeClient:
    """Typed client for the 14 fixed allowlisted operations on OpenTrack 1.7."""

    def __init__(self, transport: Transport, nonce: str):
        self._transport = transport
        self._nonce = nonce
        self._next_id = 1

    def call(self, op: str, params: dict[str, Any] | None = None) -> dict[str, Any]:
        if op not in ALLOWLISTED_OPS:
            raise BridgeError("OP_NOT_ALLOWED", f"Operation {op!r} is not in the fixed runtime allowlist")
        req_id = self._next_id
        self._next_id += 1
        request = {
            "id": req_id,
            "nonce": self._nonce,
            "op": op,
            "params": params if params is not None else {},
        }
        reply = self._transport.send_request(request)
        if not isinstance(reply, dict):
            raise BridgeError("PROTOCOL_ERROR", "Bridge response was not a JSON object", req_id)
        if not reply.get("ok"):
            err = reply.get("error") or {}
            raise BridgeError(
                str(err.get("code", "UNKNOWN_ERROR")),
                str(err.get("message", "unknown bridge error")),
                reply.get("id", req_id),
            )
        result = reply.get("result")
        if not isinstance(result, dict):
            raise BridgeError("PROTOCOL_ERROR", "Bridge result payload was not a JSON object", req_id)
        return result

    def close(self) -> None:
        self._transport.close()

    # --- Phase 1: Lifecycle & Inspection ---

    def health(self) -> dict[str, Any]:
        return self.call("health", {})

    def open_document(self, file_path: str | Path, *, open_without_images: bool = True) -> dict[str, Any]:
        return self.call(
            "open_document",
            {"file_path": str(Path(file_path)), "open_without_images": bool(open_without_images)},
        )

    def close_document(self, doc_handle: int) -> dict[str, Any]:
        return self.call("close_document", {"doc_handle": int(doc_handle)})

    def save_as(self, doc_handle: int, target_path: str | Path) -> dict[str, Any]:
        target = Path(target_path)
        if target.exists():
            raise BridgeError(
                "PATH_POLICY_REJECTED",
                f"save_as refuses to overwrite existing file: {target}",
            )
        return self.call("save_as", {"doc_handle": int(doc_handle), "target_path": str(target)})

    def snapshot_graph(self, doc_handle: int) -> dict[str, Any]:
        return self.call("snapshot_graph", {"doc_handle": int(doc_handle)})

    # --- Phase 2: Native Infrastructure & Throat Editing ---

    def create_double_vertex(
        self,
        doc_handle: int,
        x: float,
        y: float,
        *,
        orientation: str = "horizontal",
        station_end_type: int = 1,
        vertex_name: str | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {
            "doc_handle": int(doc_handle),
            "x": float(x),
            "y": float(y),
            "orientation": orientation,
            "station_end_type": int(station_end_type),
        }
        if vertex_name is not None:
            params["vertex_name"] = vertex_name
        return self.call("create_double_vertex", params)

    def create_edge(
        self,
        doc_handle: int,
        end1_id: int,
        end2_id: int,
        *,
        length: int | None = None,
        gradient: float | None = None,
        radius: float | None = None,
        track_name: str | None = None,
        line_name: str | None = None,
        equal_speed: bool | None = None,
        speeds: list[dict[str, int]] | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {
            "doc_handle": int(doc_handle),
            "end1_id": int(end1_id),
            "end2_id": int(end2_id),
        }
        if length is not None:
            params["length"] = int(length)
        if gradient is not None:
            params["gradient"] = float(gradient)
        if radius is not None:
            params["radius"] = float(radius)
        if track_name is not None:
            params["track_name"] = track_name
        if line_name is not None:
            params["line_name"] = line_name
        if equal_speed is not None:
            params["equal_speed"] = bool(equal_speed)
        if speeds is not None:
            params["speeds"] = speeds
        return self.call("create_edge", params)

    def set_edge_attrs(
        self,
        doc_handle: int,
        edge_id: int,
        *,
        length: int | None = None,
        gradient: float | None = None,
        radius: float | None = None,
        track_name: str | None = None,
        line_name: str | None = None,
        equal_speed: bool | None = None,
        speeds: list[dict[str, int]] | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle), "edge_id": int(edge_id)}
        if length is not None:
            params["length"] = int(length)
        if gradient is not None:
            params["gradient"] = float(gradient)
        if radius is not None:
            params["radius"] = float(radius)
        if track_name is not None:
            params["track_name"] = track_name
        if line_name is not None:
            params["line_name"] = line_name
        if equal_speed is not None:
            params["equal_speed"] = bool(equal_speed)
        if speeds is not None:
            params["speeds"] = speeds
        return self.call("set_edge_attrs", params)

    def set_end_attrs(
        self,
        doc_handle: int,
        end_id: int,
        *,
        vertex_name: str | None = None,
        station_end_type: int | None = None,
        switch_time_s: float | None = None,
        switch_default_position: int | None = None,
        has_insulated_joint: bool | None = None,
        has_axle_counter: bool | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle), "end_id": int(end_id)}
        if vertex_name is not None:
            params["vertex_name"] = vertex_name
        if station_end_type is not None:
            params["station_end_type"] = int(station_end_type)
        if switch_time_s is not None:
            params["switch_time_s"] = float(switch_time_s)
        if switch_default_position is not None:
            params["switch_default_position"] = int(switch_default_position)
        if has_insulated_joint is not None:
            params["has_insulated_joint"] = bool(has_insulated_joint)
        if has_axle_counter is not None:
            params["has_axle_counter"] = bool(has_axle_counter)
        return self.call("set_end_attrs", params)

    def merge_elements(self, doc_handle: int, edge_ids: list[int]) -> dict[str, Any]:
        return self.call("merge_elements", {"doc_handle": int(doc_handle), "edge_ids": [int(e) for e in edge_ids]})

    def reset_elements(
        self,
        doc_handle: int,
        *,
        element_ids: list[int] | None = None,
        edge_ids: list[int] | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle)}
        if element_ids is not None:
            params["element_ids"] = [int(x) for x in element_ids]
        if edge_ids is not None:
            params["edge_ids"] = [int(x) for x in edge_ids]
        return self.call("reset_elements", params)

    def set_exclusion_link(
        self,
        doc_handle: int,
        source_edge_id: int,
        target_edge_id: int | None = None,
        *,
        clear_incoming: bool = False,
    ) -> dict[str, Any]:
        return self.call(
            "set_exclusion_link",
            {
                "doc_handle": int(doc_handle),
                "source_edge_id": int(source_edge_id),
                "target_edge_id": None if target_edge_id is None else int(target_edge_id),
                "clear_incoming": bool(clear_incoming),
            },
        )

    def delete_graphic(
        self,
        doc_handle: int,
        *,
        graphic_id: int | None = None,
        graphic_ids: list[int] | None = None,
    ) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle)}
        if graphic_id is not None:
            params["graphic_id"] = int(graphic_id)
        elif graphic_ids is not None:
            params["graphic_ids"] = [int(x) for x in graphic_ids]
        return self.call("delete_graphic", params)

    # --- Phase 3: Native Route Search ---

    def search_and_fetch_routes(self, doc_handle: int, end_ids: list[int] | None = None) -> dict[str, Any]:
        params: dict[str, Any] = {"doc_handle": int(doc_handle)}
        if end_ids is not None:
            params["end_ids"] = [int(x) for x in end_ids]
        return self.call("search_and_fetch_routes", params)


def _import_license_authorization():
    try:
        from opentrack_ai import license_authorization  # type: ignore
        return license_authorization
    except ImportError:
        backend_root = Path(__file__).resolve().parents[3] / "backend" / "OTAI"
        if backend_root.is_dir() and str(backend_root) not in sys.path:
            sys.path.insert(0, str(backend_root))
        from opentrack_ai import license_authorization  # type: ignore
        return license_authorization


class RuntimeBridgeSession:
    """Context manager for an explicitly authorized fresh child OpenTrack.exe bridge session."""

    def __init__(
        self,
        launcher_exe: str | Path,
        stock_opentrack_exe: str | Path,
        *,
        data_root: str | Path | None = None,
        authorization_file: str | Path | None = None,
        connect_timeout_s: float = 15.0,
        observe_runfile: str | Path | None = None,
        observe_otd: tuple[int, int] | None = None,
    ):
        self.launcher_exe = Path(launcher_exe)
        self.stock_opentrack_exe = Path(stock_opentrack_exe)
        self.data_root = Path(data_root) if data_root is not None else None
        self.authorization_file = Path(authorization_file) if authorization_file is not None else None
        self.connect_timeout_s = connect_timeout_s
        self.observe_runfile = Path(observe_runfile) if observe_runfile is not None else None
        if observe_otd is not None and (
            self.observe_runfile is None
            or not isinstance(observe_otd, tuple)
            or len(observe_otd) != 2
            or any(type(port) is not int or not 1 <= port <= 65535 for port in observe_otd)
            or observe_otd[0] == observe_otd[1]
        ):
            raise ValueError("OTD observation needs one owned run and two distinct loopback ports")
        self.observe_otd = observe_otd
        self._proc: subprocess.Popen[str] | None = None
        self._client: RuntimeBridgeClient | None = None
        self.session_info: dict[str, Any] | None = None

    def _validate_custom_authorization_file(self, auth_mod: Any, auth_path: Path) -> None:
        if not auth_mod.plain_path(auth_path):
            raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", f"Authorization path is symlink/reparse: {auth_path}")
        if not auth_path.is_file() or auth_path.stat().st_size > auth_mod.MAX_RECORD_BYTES:
            raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", f"Authorization attestation missing or invalid: {auth_path}")
        try:
            raw = auth_path.read_bytes()
            if len(raw) > auth_mod.MAX_RECORD_BYTES:
                raise ValueError("record_too_large")
            data = json.loads(raw.decode("utf-8"))
        except (OSError, ValueError, UnicodeError) as exc:
            raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", f"Authorization attestation unreadable: {auth_path}") from exc
        expected = {
            "schema": auth_mod.SCHEMA,
            "software": "OpenTrack",
            "entitlement": "full",
            "confirmed_full_license": True,
            "declared_by": "user",
            "status": "active",
        }
        if (
            not isinstance(data, dict)
            or not auth_mod.FIELDS <= set(data)
            or (set(data) - auth_mod.FIELDS - {"expires_at"})
            or any(
                data.get(key) != val or (key == "confirmed_full_license" and type(data.get(key)) is not bool)
                for key, val in expected.items()
            )
        ):
            raise BridgeError(
                "SOFTWARE_AUTHORIZATION_REQUIRED",
                "Authorization file does not attest an active confirmed full OpenTrack license.",
            )
        for key, limit in (("user_statement", 4000), ("user_scope", 500), ("purpose", 1000)):
            val = data.get(key)
            if not isinstance(val, str) or not val.strip() or len(val) > limit:
                raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", f"Authorization field invalid: {key}")
        try:
            confirmed_at = datetime.fromisoformat(data["confirmed_at"])
            if confirmed_at.tzinfo is None:
                raise ValueError("timezone required")
        except (ValueError, TypeError) as exc:
            raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", "Authorization confirmed_at invalid") from exc
        if "expires_at" in data:
            try:
                expires = datetime.fromisoformat(data["expires_at"])
                if expires.tzinfo is None:
                    raise ValueError("timezone required")
                expires = expires.astimezone(timezone.utc)
            except (ValueError, TypeError) as exc:
                raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", "Authorization expires_at invalid") from exc
            if expires <= datetime.now(timezone.utc):
                raise BridgeError("SOFTWARE_AUTHORIZATION_REQUIRED", "Authorization attestation expired")

    def _require_software_authorization(self) -> None:
        auth_mod = _import_license_authorization()
        if self.data_root is not None:
            root = self.data_root
        elif self.authorization_file is not None:
            if (
                self.authorization_file.name == "software-authorization.json"
                and self.authorization_file.parent.name.upper() == "OTAI"
            ):
                root = self.authorization_file.parent.parent
            else:
                self._validate_custom_authorization_file(auth_mod, self.authorization_file)
                return
        else:
            env_root = os.environ.get("OTAI_DATA_ROOT", "").strip()
            if not env_root:
                raise BridgeError(
                    "SOFTWARE_AUTHORIZATION_REQUIRED",
                    "Provide data_root, authorization_file, or OTAI_DATA_ROOT pointing to a confirmed software-authorization.json.",
                )
            root = Path(env_root)
        try:
            auth_mod.require_authorization(root)
        except auth_mod.SoftwareAuthorizationError as exc:
            raise BridgeError(
                "SOFTWARE_AUTHORIZATION_REQUIRED",
                f"{exc} ({exc.details.get('reason', 'invalid')})",
            ) from exc

    def _validated_observe_runfile(self) -> str:
        from opentrack_ai import native_execution as native

        auth_mod = _import_license_authorization()
        runfile = self.observe_runfile
        try:
            native.require(self.data_root is not None and runfile is not None,
                           'Observation requires an explicit data_root and prepared .run path')
            root = self.data_root.resolve(strict=True)
            workspace = native.child_path(root, 'OTAI/workspaces')
            absolute = runfile.as_posix()
            native.require(runfile.is_absolute() and runfile.resolve(strict=True) == runfile
                           and runfile.is_relative_to(workspace) and auth_mod.plain_path(runfile)
                           and runfile.suffix == '.run' and len(absolute) <= 1000 and '=' not in absolute,
                           'Use a canonical local ASCII .run path in an isolated native job')
            native.require(native.run_bundle.root_path(absolute, 'windows') == absolute,
                           'Observation paths must use the canonical native run-file format')
            project, = [parent for parent in runfile.parents if parent.is_relative_to(workspace)
                        and parent.name == 'project' and parent.parent.parent.name == 'runs']
            native.require(project.parent.parent.parent != workspace,
                           'The prepared run must be in a specific owned job below the workspace')
            run_name = runfile.relative_to(project).as_posix()
            evidence = native.child_path(project.parent, 'evidence')
            relocated = json.loads(native.read_bounded(native.child_path(evidence, 'relocation.json'), 4 * 1024 * 1024))
            native.require(relocated['execution_root'] == project.as_posix() and relocated['run_file'] == run_name
                           and 'dispatching_rules' not in relocated,
                           'The prepared observing job requires the exact relocated run without extra launch options')
            members = native.capture_source(project, run_name)
            native.require({name: native.digest(raw) for name, raw in members.items()} == relocated['effective_input_sha256'],
                           'The prepared observing job input hashes have changed')
            inputs = native.child_path(evidence, 'inputs')
            native.require(all(native.read_bounded(native.child_path(inputs, name), len(raw)) == raw
                               for name, raw in members.items()), 'The prepared run differs from its isolated input copy')
            output = native.child_path(project, 'output')
            settings = {name: value for name, value, _ in native.auxiliary.records(members[run_name]) if name}
            native.require(settings['OutputPath'] == output.as_posix() and output.is_dir() and not any(output.iterdir()),
                           'Use a fresh empty output folder inside the observing project')
            native.interactive_break(members[run_name])
            return absolute
        except (KeyError, OSError, TypeError, ValueError) as exc:
            raise BridgeError('OBSERVATION_RUNFILE_REJECTED', str(exc)[:300]) from exc

    def __enter__(self) -> RuntimeBridgeClient:
        self._require_software_authorization()
        arguments = [str(self.launcher_exe), "--launch", str(self.stock_opentrack_exe), "--wait-eof"]
        if self.observe_runfile is not None:
            arguments.extend(("--observe-runfile", self._validated_observe_runfile()))
        if self.observe_otd is not None:
            arguments.extend(("--observe-otd", *(str(port) for port in self.observe_otd)))
        self._proc = subprocess.Popen(
            arguments,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        assert self._proc.stdout is not None
        line = self._proc.stdout.readline().strip()
        if not line:
            stderr_text = self._proc.stderr.read().strip() if self._proc.stderr else ""
            self._cleanup_proc()
            raise BridgeError("LAUNCH_FAILED", stderr_text or "Bridge launcher exited before Ready")
        try:
            info = json.loads(line)
            if info.get("status") != "ready":
                raise BridgeError("LAUNCH_FAILED", f"Unexpected bridge status: {info}")
            if self.observe_runfile is not None and info.get("observation_only") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest an observation-only original child")
            if self.observe_otd is not None and info.get("otd_loopback_only") is not True:
                raise BridgeError("LAUNCH_FAILED", "Launcher did not attest an isolated OTD child")
            transport = Win32NamedPipeTransport(info["pipe"], connect_timeout_s=self.connect_timeout_s)
            self._client = RuntimeBridgeClient(transport, info["nonce"])
            if self.observe_runfile is not None:
                health = self._client.health()
                if health.get("observation_only") is not True:
                    raise BridgeError("LAUNCH_FAILED", "Bridge did not attest observation-only dispatch")
                if self.observe_otd is not None and health.get("otd_loopback_only") is not True:
                    raise BridgeError("LAUNCH_FAILED", "Bridge did not attest the stock OTD loopback guard")
        except (AttributeError, KeyError, OSError, RuntimeError, TypeError, ValueError):
            self._cleanup_proc()
            raise
        self.session_info = info
        return self._client

    def _cleanup_proc(self) -> None:
        if self._client is not None:
            self._client.close()
            self._client = None
        if self._proc is not None:
            if self._proc.stdin:
                try:
                    self._proc.stdin.close()
                except OSError:
                    pass
            try:
                self._proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self._proc.terminate()
                self._proc.wait(timeout=5)
            self._proc = None

    def __exit__(self, exc_type, exc, tb) -> None:
        self._cleanup_proc()
