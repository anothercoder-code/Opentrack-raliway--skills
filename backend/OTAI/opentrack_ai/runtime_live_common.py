"""Shared strict request models, authorization and session helpers for live native GUI tools."""

from __future__ import annotations

from contextlib import contextmanager
import ctypes
from ctypes import wintypes
from hashlib import sha256
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from tempfile import TemporaryDirectory
import time
from typing import Annotated, Any, Callable, Literal
import uuid

from pydantic import BaseModel, ConfigDict, Field

from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .native_execution import (
    capture_source,
    digest as native_digest,
    native_lock,
    prepare_scenario,
    process_is_open,
)
from .runtime_throat_tools import _load_bridge

SHA256Text = Annotated[str, Field(pattern=r"^[a-f0-9]{64}$")]
LocalPathText = Annotated[str, Field(min_length=1, max_length=500)]
GraphicID = Annotated[int, Field(ge=1, le=2_147_483_647)]


class LiveInput(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False)


class LiveBridgeRequest(LiveInput):
    allow_native_launch: Literal[True]
    timeout_s: float = Field(default=60.0, ge=5.0, le=600.0)


class BoundFile(LiveInput):
    path: LocalPathText
    sha256: SHA256Text | None = None


class CatalogBinding(LiveInput):
    family: Literal["depot", "trains", "courses", "timetable", "stations", "dest"]
    source_path: LocalPathText
    source_sha256: SHA256Text | None = None


class WorksheetBinding(LiveInput):
    source_path: LocalPathText
    source_sha256: SHA256Text
    open_without_images: bool = True


def sha256_file(path: Path) -> str:
    return sha256(path.read_bytes()).hexdigest()


def resolve_path(root: Path, raw: str, *, field_name: str = "path") -> Path:
    text = raw.strip()
    if not text or any(ord(ch) < 32 or ord(ch) == 127 for ch in text):
        raise APIError("INVALID_PATH", f"{field_name} must be a printable local path.")
    if text.startswith("\\\\"):
        raise APIError("INVALID_PATH", f"{field_name} cannot target a UNC or device path.")
    candidate = Path(text)
    if not candidate.is_absolute():
        candidate = root / candidate
    if not plain_path(candidate):
        raise APIError("INVALID_PATH", f"{field_name} cannot traverse a symlink or reparse point.")
    resolved = candidate.resolve(strict=False)
    if str(resolved).startswith("\\\\"):
        raise APIError("INVALID_PATH", f"{field_name} cannot target a UNC or device path.")
    return resolved


def resolve_existing_file(
    root: Path,
    raw: str,
    *,
    expected_sha256: str | None = None,
    suffix: str | tuple[str, ...] | None = None,
    field_name: str = "source_path",
) -> tuple[Path, str]:
    path = resolve_path(root, raw, field_name=field_name)
    if not path.is_file():
        raise APIError("SOURCE_NOT_FOUND", f"{field_name} does not exist as a regular file.", str(path))
    if suffix is not None:
        allowed = (suffix,) if isinstance(suffix, str) else suffix
        if path.suffix.lower() not in tuple(item.lower() for item in allowed):
            raise APIError(
                "UNEXPECTED_FILE_SUFFIX",
                f"{field_name} must end with one of {', '.join(allowed)}.",
                str(path),
            )
    actual = sha256_file(path)
    if expected_sha256 is not None and actual != expected_sha256:
        raise APIError(
            "SOURCE_HASH_MISMATCH",
            f"{field_name} SHA-256 did not match the caller-bound hash.",
            {"path": str(path), "expected": expected_sha256, "actual": actual},
        )
    return path, actual


def resolve_fresh_file(
    root: Path,
    raw: str,
    *,
    suffix: str | tuple[str, ...] | None = None,
    field_name: str = "target_path",
) -> Path:
    path = resolve_path(root, raw, field_name=field_name)
    if path.exists():
        raise APIError("TARGET_EXISTS", f"{field_name} must be a fresh path that does not already exist.", str(path))
    if suffix is not None:
        allowed = (suffix,) if isinstance(suffix, str) else suffix
        if path.suffix.lower() not in tuple(item.lower() for item in allowed):
            raise APIError(
                "UNEXPECTED_FILE_SUFFIX",
                f"{field_name} must end with one of {', '.join(allowed)}.",
                str(path),
            )
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def resolve_existing_dir(root: Path, raw: str, *, field_name: str = "directory") -> Path:
    path = resolve_path(root, raw, field_name=field_name)
    if not path.is_dir():
        raise APIError("DIRECTORY_NOT_FOUND", f"{field_name} does not exist as a directory.", str(path))
    return path


def resolve_fresh_dir(root: Path, raw: str, *, field_name: str = "target_directory") -> Path:
    path = resolve_path(root, raw, field_name=field_name)
    if path.exists():
        raise APIError("TARGET_EXISTS", f"{field_name} must be a fresh directory that does not exist.", str(path))
    path.mkdir(parents=True, exist_ok=False)
    return path


def authorized_bridge(root: Path):
    if sys.platform != "win32":
        raise APIError("NATIVE_BRIDGE_UNAVAILABLE", "Live native bridge tools require Windows with stock OpenTrack 1.7.")
    require_authorization(root)
    bridge_root = Path(__file__).resolve().parents[3] / "native-runtime-bridge"
    launcher = bridge_root / "out" / "ot-runtime-bridge.exe"
    stock = Path(root) / "OpenTrack.app" / "OpenTrack.exe"
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix(".dll"), stock)):
        raise APIError(
            "NATIVE_BRIDGE_UNAVAILABLE",
            "Build the local runtime bridge and configure the stock OpenTrack installation as the data root.",
        )
    bridge_mod = _load_bridge(bridge_root / "python")
    return bridge_mod, launcher, stock


@contextmanager
def ascii_temp_dir(root: Path, *, prefix: str = "otai-live-"):
    base = tempfile.gettempdir()
    parent: Path | None = None
    if not str(base).isascii() and str(root).isascii():
        parent = root / "OTAI" / "tmp"
        parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=prefix, dir=str(parent) if parent is not None else None) as temp_dir:
        yield Path(temp_dir)


@contextmanager
def workspace_job_dir(root: Path, *, prefix: str = "otai-live-job-"):
    """Create an auto-cleaned disposable job folder under `<root>/OTAI/workspaces`."""
    workspace = root.resolve(strict=False) / "OTAI" / "workspaces"
    workspace.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=prefix, dir=str(workspace)) as temp_dir:
        yield Path(temp_dir).resolve(strict=False)


def stage_gui_run_project(
    job_dir: Path,
    project_dir: Path,
    run_file: str,
    *,
    expected_source_sha256: dict[str, str] | str | None = None,
    breakpoint_payload: dict[str, Any] | None = None,
    pause_if_signal_stop_s: float | None = None,
    native_output: dict[str, Any] | None = None,
    scenario: int = 0,
) -> tuple[Path, Path, dict[Path, str], dict[str, str]]:
    """Capture and stage a pristine project copy for an owned OpenTrack GUI run."""
    inputs = capture_source(project_dir, run_file)
    member_hashes = {name: native_digest(raw) for name, raw in inputs.items()}
    if isinstance(expected_source_sha256, dict):
        if member_hashes != expected_source_sha256:
            raise APIError(
                "SOURCE_HASH_MISMATCH",
                "Project member SHA-256 map did not match the bound project snapshot.",
                {"expected": expected_source_sha256, "actual": member_hashes},
            )
    elif isinstance(expected_source_sha256, str):
        run_sha = member_hashes.get(run_file)
        if run_sha != expected_source_sha256:
            raise APIError(
                "SOURCE_HASH_MISMATCH",
                "Project run_file SHA-256 did not match the bound snapshot.",
                {"expected": expected_source_sha256, "actual": run_sha},
            )
    source_hashes = {project_dir / rel: sha for rel, sha in member_hashes.items()}
    request_meta: dict[str, Any] = {
        "run_file": run_file,
        "mode": "interactive",
        "source_sha256": member_hashes,
        # Ensure batch_runfile enables GUI settings without injecting an unwanted break.
        "pause_if_signal_stop_s": pause_if_signal_stop_s if pause_if_signal_stop_s is not None else 9999.0,
    }
    if breakpoint_payload is not None:
        request_meta["breakpoint"] = breakpoint_payload
    if native_output is not None:
        request_meta["native_output"] = native_output
    staged_project, _, _ = prepare_scenario(job_dir, project_dir, inputs, request_meta, scenario)
    return staged_project, staged_project / run_file, source_hashes, member_hashes


def _create_isolated_defaults_alias(stock_exe: Path, directory: Path) -> Path:
    bundle = directory / "OpenTrack.app"
    bundle.mkdir(parents=True, exist_ok=True)
    stock_resources = stock_exe.parent / "Resources"
    if stock_resources.is_dir() and plain_path(stock_resources):
        target_resources = bundle / "Resources"
        for src_path in sorted(stock_resources.rglob("*")):
            if not plain_path(src_path):
                raise APIError("INVALID_PATH", f"Unsupported link inside OpenTrack resources: {src_path}")
            rel = src_path.relative_to(stock_resources)
            dst = target_resources / rel
            if src_path.is_dir():
                dst.mkdir(parents=True, exist_ok=True)
            elif src_path.is_file():
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(src_path, dst)
    exe_copy = bundle / stock_exe.name
    alias_path = bundle / f"OTAI65-{uuid.uuid4().hex[:24]}.exe"
    shutil.copyfile(stock_exe, exe_copy)
    shutil.copyfile(stock_exe, alias_path)
    return alias_path


_OPENSTEP_PBS = Path(r"C:\NEXT\NextLibrary\Frameworks\AppKit.framework\Resources\pbs.exe")
_OPENSTEP_RUNTIME = Path(r"C:\NeXT\NextLibrary\Executables")
_OPENSTEP_PBS_MAPPING_PREFIX = "OPENSTEP_PboardServer_"


def _published_pbs_pid(session_name: str) -> int | None:
    if os.name != "nt":
        return None
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenFileMappingW.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR]
    kernel.OpenFileMappingW.restype = wintypes.HANDLE
    kernel.MapViewOfFile.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_size_t]
    kernel.MapViewOfFile.restype = ctypes.c_void_p
    kernel.UnmapViewOfFile.argtypes = [ctypes.c_void_p]
    kernel.UnmapViewOfFile.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.restype = wintypes.BOOL
    handle = kernel.OpenFileMappingW(4, False, _OPENSTEP_PBS_MAPPING_PREFIX + session_name)
    if not handle:
        if ctypes.get_last_error() == 2:
            return None
        return None
    try:
        view = kernel.MapViewOfFile(handle, 4, 0, 0, 4)
        if not view:
            return None
        try:
            return int(wintypes.DWORD.from_address(view).value)
        finally:
            kernel.UnmapViewOfFile(view)
    finally:
        kernel.CloseHandle(handle)


@contextmanager
def _owned_private_pbs(enabled: bool):
    if (
        not enabled
        or os.name != "nt"
        or os.environ.get("NSSESSIONNAME")
        or not (_OPENSTEP_PBS.is_file() and plain_path(_OPENSTEP_PBS))
        or not (_OPENSTEP_RUNTIME.is_dir() and plain_path(_OPENSTEP_RUNTIME))
    ):
        yield None
        return
    session_name = f"OTAI-LIVE-{uuid.uuid4().hex[:16]}"
    if _published_pbs_pid(session_name) is not None:
        raise APIError("NATIVE_BRIDGE_FAILED", "Private OpenStep pasteboard session name already occupied.")
    previous = os.environ.get("NSSESSIONNAME")
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 0
    os.environ["NSSESSIONNAME"] = session_name
    pbs_env = {**os.environ, "PATH": str(_OPENSTEP_RUNTIME) + ";" + os.environ.get("PATH", "")}
    child = subprocess.Popen(
        [str(_OPENSTEP_PBS)],
        cwd=str(_OPENSTEP_PBS.parent),
        startupinfo=startup,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        env=pbs_env,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    )
    try:
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            if child.poll() is not None:
                raise APIError(
                    "NATIVE_BRIDGE_FAILED",
                    f"Owned OpenStep pasteboard server exited early ({child.returncode}).",
                )
            if _published_pbs_pid(session_name) == child.pid:
                time.sleep(0.5)
                break
            time.sleep(0.05)
        else:
            raise APIError("NATIVE_BRIDGE_FAILED", "Owned OpenStep pasteboard server did not become ready.")
        yield child.pid
    finally:
        try:
            if child.poll() is None:
                child.terminate()
            child.wait(timeout=10.0)
        except Exception:
            if child.poll() is None:
                child.kill()
        if previous is None:
            os.environ.pop("NSSESSIONNAME", None)
        else:
            os.environ["NSSESSIONNAME"] = previous


def _is_transient_prehook_launch_error(exc: Exception) -> bool:
    if getattr(exc, "code", None) != "LAUNCH_FAILED":
        return False
    message = str(exc)
    return "exit_code=0x0000dead" in message or "exit_code=0xc000dead" in message


@contextmanager
def owned_bridge_session(
    root: Path,
    *,
    connect_timeout_s: float = 25.0,
    isolated_preferences: bool = False,
    session_kwargs: dict[str, Any] | None = None,
):
    bridge_mod, launcher, stock = authorized_bridge(root)
    kwargs = dict(session_kwargs or {})
    kwargs.setdefault("connect_timeout_s", connect_timeout_s)
    real_bridge = getattr(bridge_mod.RuntimeBridgeSession, "__module__", "").startswith(
        "opentrack_runtime_bridge"
    )
    with native_lock():
        with ascii_temp_dir(root, prefix="otai-live-prefs-") as temp_dir, _owned_private_pbs(real_bridge):
            if isolated_preferences and "isolated_defaults_path" not in kwargs:
                kwargs["isolated_defaults_path"] = _create_isolated_defaults_alias(Path(stock), temp_dir)
            try:
                session = None
                client = None
                for attempt in range(4):
                    session = bridge_mod.RuntimeBridgeSession(
                        launcher,
                        stock,
                        data_root=root,
                        **kwargs,
                    )
                    try:
                        client = session.__enter__()
                        break
                    except Exception as exc:
                        if attempt < 3 and _is_transient_prehook_launch_error(exc) and not process_is_open():
                            time.sleep(0.5)
                            continue
                        raise
                assert session is not None
                try:
                    yield bridge_mod, session, client
                finally:
                    session.__exit__(None, None, None)
                    if real_bridge:
                        time.sleep(0.3)
            except APIError:
                raise
            except Exception as exc:
                code = getattr(exc, "code", None)
                if isinstance(code, str) and code:
                    raise APIError(code, str(exc)) from exc
                if type(exc).__name__ == "LampCaptureError":
                    raise APIError("NATIVE_LAMP_CAPTURE_FAILED", str(exc)) from exc
                raise APIError("NATIVE_BRIDGE_FAILED", str(exc)[:600] or type(exc).__name__) from exc


def verify_sources_unchanged(expected_hashes: dict[Path, str]) -> bool:
    for path, expected in expected_hashes.items():
        if not path.is_file() or sha256_file(path) != expected:
            raise APIError(
                "SOURCE_MUTATED",
                "A bound source file changed unexpectedly during the native session.",
                str(path),
            )
    return True


def poll_async_status(
    fetch: Callable[[], dict[str, Any]],
    *,
    timeout_s: float = 30.0,
    interval_s: float = 0.1,
    terminal_states: tuple[str, ...] = ("completed", "done", "cancelled", "canceled", "failed", "error"),
) -> dict[str, Any]:
    deadline = time.monotonic() + timeout_s
    last: dict[str, Any] = {}
    while time.monotonic() < deadline:
        last = fetch()
        state = str(last.get("state") or last.get("status") or "").lower()
        if state in terminal_states or last.get("completed") is True or last.get("done") is True:
            return last
        if state not in ("", "running", "pending", "queued", "started", "in_progress"):
            return last
        time.sleep(interval_s)
    raise APIError(
        "NATIVE_JOB_TIMEOUT",
        f"Native async bridge job did not reach a terminal state within {timeout_s:.1f}s.",
        last,
    )


def bind_catalog_preferences(
    root: Path,
    client: Any,
    catalogs: list[CatalogBinding],
    *,
    directory: Path | None = None,
    source_hashes: dict[Path, str] | None = None,
) -> dict[str, Any] | None:
    if not catalogs and directory is None:
        return None
    bound_entries: list[dict[str, str]] = []
    for item in catalogs:
        path, digest = resolve_existing_file(
            root,
            item.source_path,
            expected_sha256=item.source_sha256,
            field_name=f"catalog[{item.family}]",
        )
        if source_hashes is not None:
            source_hashes[path] = digest
        bound_entries.append({"family": item.family, "path": str(path), "sha256": digest})
    return client.native_preferences_session(
        "rebind",
        directory=directory,
        catalogs=bound_entries or None,
    )
