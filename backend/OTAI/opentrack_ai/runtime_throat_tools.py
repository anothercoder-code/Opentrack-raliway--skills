"""Explicit native runtime entry point for reviewed compound-throat templates."""

from collections import Counter
from dataclasses import asdict
from hashlib import file_digest
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory
from typing import Literal

from pydantic import BaseModel, ConfigDict, Field, model_validator

from .current_archive import path_functions, route_factory, writer
from .current_archive.operation_tools import I32
from .errors import APIError
from .license_authorization import plain_path
from .native_throat_graft import ThroatAttachment, ThroatGraft


class NativeArchiveRequest(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False)

    seed_archive: str = Field(min_length=1, max_length=240)
    seed_sha256: str = Field(pattern=r"^[a-f0-9]{64}$")
    output_archive: str = Field(min_length=1, max_length=240)
    allow_native_launch: Literal[True]


class NativeThroatRequest(NativeArchiveRequest):
    kind: Literal[
        "diamond_crossing", "single_slip_switch", "double_slip_switch",
        "scissors_crossover", "ladder_track",
    ]
    x: float = Field(ge=-100000, le=100000)
    y: float = Field(ge=-100000, le=100000)
    name_prefix: str = Field(default="TH", pattern=r"^[A-Za-z][A-Za-z0-9_-]{0,11}$")
    attachments: list[ThroatAttachment] = Field(default_factory=list, max_length=8)


class NativeRouteSearchRequest(NativeArchiveRequest):
    start_end_ids: list[I32] = Field(min_length=1, max_length=32)

    @model_validator(mode="after")
    def unique_starts(self):
        if len(set(self.start_end_ids)) != len(self.start_end_ids):
            raise ValueError("Start End IDs must be unique.")
        return self


def _digest(path: Path) -> str:
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def _archive_path(value: str) -> Path:
    path = Path(value)
    if (
        not path.is_absolute()
        or len(path.drive) != 2
        or path.drive[1] != ":"
        or ".." in path.parts
        or path.suffix.lower() != ".opentrack"
        or any(not 32 <= ord(char) <= 126 for char in value)
        or ":" in value[2:]
        or not plain_path(path)
    ):
        raise APIError("PATH_POLICY_REJECTED", "Use a local absolute ASCII .opentrack path without redirections.", value)
    return path


def _load_bridge(python_root: Path):
    sys.path.insert(0, str(python_root))
    try:
        import opentrack_runtime_bridge
        return opentrack_runtime_bridge
    finally:
        sys.path.pop(0)


def _publish_native_archive(root, args, mutate, readback, *, stage_sidecars=None, open_without_images=True):
    if sys.platform != "win32":
        raise APIError("NATIVE_BRIDGE_UNAVAILABLE", "The stock runtime bridge requires Windows.")
    source = _archive_path(args.seed_archive)
    output = _archive_path(args.output_archive)
    if not source.is_file() or not output.parent.is_dir() or output.exists() or source == output:
        raise APIError("PATH_POLICY_REJECTED", "Use an existing seed, existing output directory and a fresh output archive.")
    if _digest(source) != args.seed_sha256:
        raise APIError("SOURCE_HASH_MISMATCH", "The seed archive differs from the supplied SHA-256.")
    bridge_root = Path(__file__).resolve().parents[3] / "native-runtime-bridge"
    launcher = bridge_root / "out" / "ot-runtime-bridge.exe"
    stock = root / "OpenTrack.app" / "OpenTrack.exe"
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix(".dll"), stock)):
        raise APIError("NATIVE_BRIDGE_UNAVAILABLE", "Build the local runtime bridge and configure the stock OpenTrack installation as the data root.")
    bridge = _load_bridge(bridge_root / "python")
    try:
        with TemporaryDirectory(prefix="ot-throat-", dir=output.parent) as temporary:
            staged_source = Path(temporary) / source.name
            staged_output = Path(temporary) / "result" / source.name
            staged_output.parent.mkdir()
            shutil.copyfile(source, staged_source)
            if _digest(staged_source) != args.seed_sha256:
                raise APIError("SOURCE_HASH_MISMATCH", "The seed changed during staging.")
            if stage_sidecars is not None:
                stage_sidecars(staged_source.parent)
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                handle = client.open_document(staged_source, open_without_images=open_without_images)["doc_handle"]
                result = mutate(bridge, client, handle)
                snapshot = client.snapshot_graph(handle)
                violations = bridge.verify_snapshot_invariants(snapshot)
                if violations:
                    raise APIError("NATIVE_GRAPH_INVALID", "The native graph failed invariant checks.", violations)
                client.save_as(handle, staged_output)
                client.close_document(handle)
            cold = bridge.verify_saved_archive_against_snapshot(staged_output, snapshot)
            if not cold.passed:
                raise APIError("NATIVE_ARCHIVE_MISMATCH", "Saved IDs differ from the native snapshot.", cold.mismatches)
            with bridge.RuntimeBridgeSession(launcher, stock, data_root=root) as client:
                handle = client.open_document(staged_output, open_without_images=open_without_images)["doc_handle"]
                reopened = client.snapshot_graph(handle)
                client.close_document(handle)
            for collection in ("ends", "edges", "elements"):
                if {row["id"]: row for row in reopened[collection]} != {row["id"]: row for row in snapshot[collection]}:
                    raise APIError("NATIVE_REOPEN_MISMATCH", "Reopened native graph differs from the saved snapshot.", collection)
            if _digest(source) != args.seed_sha256:
                raise APIError("SOURCE_HASH_MISMATCH", "The original seed changed during native verification.")
            verified = readback(staged_output, result)
            output_sha256 = _digest(staged_output)
            staged_output.rename(output)
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc)) from exc
    return {
        **verified,
        "seed_sha256": args.seed_sha256,
        "native_document_name": source.stem,
        "output_archive": str(output),
        "output_sha256": output_sha256,
        "cold_archive_verified": True,
        "fresh_native_reopen_verified": True,
        "gui_acceptance": False,
        "simulation_acceptance": False,
    }


def build_native_throat(root: Path, args: NativeThroatRequest):
    graft = None
    if args.attachments:
        try:
            graft = ThroatGraft(_archive_path(args.seed_archive), args.seed_sha256, args.attachments)
        except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError) as exc:
            raise APIError("NATIVE_THROAT_ATTACHMENT_REJECTED",
                           "Could not bind the reviewed unused Ends in the source worksheet.", str(exc)[:500]) from exc

    def mutate(bridge, client, handle):
        builder = {
            "diamond_crossing": bridge.build_diamond_crossing,
            "single_slip_switch": bridge.build_single_slip_switch,
            "double_slip_switch": bridge.build_double_slip_switch,
            "scissors_crossover": bridge.build_scissors_crossover,
            "ladder_track": bridge.build_ladder_track,
        }[args.kind]
        created = builder(client, handle, x=args.x, y=args.y, name_prefix=args.name_prefix)
        return created, graft.attach(client, handle, created) if graft is not None else []

    def readback(path, result):
        created, applied = result
        details = {"kind": args.kind, "created": asdict(created)}
        if graft is not None:
            details.update(graft.verify_saved(path, applied))
        return details

    return _publish_native_archive(root, args, mutate, readback)


def _saved_route_selectors(archive: Path, search: dict, starts: list[int]):
    root, _ = writer.load_next_compatible(archive.read_bytes())
    _, models = route_factory.document(root)
    live = Counter(
        (row["route_name"], row["start_end_id"], row["first_end_id"], row["last_end_id"], row["object_count"])
        for row in search["routes"]
    )
    selected = []
    saved = Counter()
    for start in starts:
        owner = models[start]
        route_list = owner.contents[15].value
        for obj in route_factory.wrapper(route_list, "OTRouteList") if route_list is not None else ():
            row = path_functions.info(obj)
            ends = [item.contents[0].value for item in writer.elements(obj.contents[0].value)]
            if row["start_id"] != start or not ends:
                raise APIError("NATIVE_ROUTE_HANDOFF_MISMATCH", "A persisted Route has an inconsistent owner or empty movement.")
            saved[row["name"], start, ends[0], ends[-1], len(ends)] += 1
            selected.append({
                "selector": {field: row[field] for field in ("name", "array_id", "start_id")},
                "end_ids": ends,
            })
    identities = {(row["selector"]["name"], row["selector"]["array_id"], row["selector"]["start_id"]) for row in selected}
    if saved != live or len(identities) != len(selected):
        raise APIError("NATIVE_ROUTE_HANDOFF_MISMATCH", "Native search results did not resolve to unique saved Route selectors.")
    if not selected:
        raise APIError("NATIVE_ROUTE_NOT_FOUND", "No saved Routes matched the selected native start Ends.")
    return {"processed_ends": search["processed_ends"], "routes": selected}


def search_native_routes(root: Path, args: NativeRouteSearchRequest):
    return _publish_native_archive(
        root, args,
        lambda _, client, handle: client.search_and_fetch_routes(handle, args.start_end_ids),
        lambda archive, search: _saved_route_selectors(archive, search, args.start_end_ids),
    )


def tool_definitions(root: Path):
    return [(
        "opentrack_build_native_throat",
        "Explicitly launch two fresh stock OpenTrack processes to add one reviewed throat template to a SHA-bound non-empty seed, save a fresh archive and verify the reopened native graph. Optional attachments connect exact unused plain End pairs on one worksheet to named free template ports. Requires allow_native_launch=true. GUI inspection and simulation are separate procedures.",
        NativeThroatRequest,
        lambda args: build_native_throat(root, args),
        False,
        False,
    ), (
        "opentrack_search_native_routes",
        "Explicitly run stock OpenTrack route search for selected start Ends, save a fresh SHA-bound worksheet and reconcile the native results with exact persisted Route selectors for Path and Itinerary composition. Requires allow_native_launch=true.",
        NativeRouteSearchRequest,
        lambda args: search_native_routes(root, args),
        False,
        False,
    )]
