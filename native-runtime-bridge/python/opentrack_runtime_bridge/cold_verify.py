"""Cold-read verification of saved .opentrack NXTypedStream archives against a live bridge snapshot.

Uses the skill's independent pure-Python typedstream decoder (opentrack_ai.current_archive.writer)
with zero OpenTrack.exe execution. Structural archive round-trip verification does NOT establish
native GUI or simulation acceptance.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
import sys
from typing import Any


def _import_writer():
    try:
        from opentrack_ai.current_archive import writer  # type: ignore
        return writer
    except ImportError:
        backend_root = Path(__file__).resolve().parents[3] / "backend" / "OTAI"
        if backend_root.is_dir() and str(backend_root) not in sys.path:
            sys.path.insert(0, str(backend_root))
        from opentrack_ai.current_archive import writer  # type: ignore
        return writer


@dataclass
class ColdVerifyReport:
    passed: bool
    archive_path: str
    archive_end_ids: list[int] = field(default_factory=list)
    archive_edge_ids: list[int] = field(default_factory=list)
    archive_element_ids: list[int] = field(default_factory=list)
    archive_route_count: int = 0
    mismatches: list[str] = field(default_factory=list)
    gui_acceptance: bool = False
    note: str = "Cold typedstream read-back verifies persisted archive structure only; native GUI/simulation acceptance remains separate."


def _has_superclass(obj: Any, target_name: str) -> bool:
    clazz = getattr(obj, "clazz", None)
    while clazz is not None:
        raw_name = getattr(clazz, "name", b"")
        name = raw_name.decode("ascii", errors="replace") if isinstance(raw_name, (bytes, bytearray)) else str(raw_name)
        if name == target_name:
            return True
        clazz = getattr(clazz, "superclass", None)
    return False


def _extract_graphic_id(obj: Any) -> int | None:
    contents = getattr(obj, "contents", ())
    if not contents:
        return None
    vals = getattr(contents[0], "values", ())
    if len(vals) == 1 and isinstance(vals[0], int) and not isinstance(vals[0], bool):
        return int(vals[0])
    return None


def _document_graphics(writer: Any, root: Any, all_objs: list[Any]) -> list[Any]:
    if writer.kind(root) == "OTDocument":
        contents = getattr(root, "contents", ())
        if len(contents) > 2 and getattr(contents[2], "encodings", None) == [b"@"]:
            arr = contents[2].value
            if writer.kind(arr) in ("NSArray", "NSMutableArray", "OTMutableArray"):
                return list(writer.elements(arr))
    return all_objs


def cold_read_opentrack_archive(archive_path: str | Path) -> dict[str, Any]:
    """Decode an .opentrack typedstream file purely in Python and summarize its topology objects."""
    writer = _import_writer()
    path = Path(archive_path)
    raw = path.read_bytes()
    root, system_version = writer.load(raw)
    all_objs = writer.objects(root)
    graphic_objs = _document_graphics(writer, root, all_objs)

    end_ids: list[int] = []
    edge_ids: list[int] = []
    element_ids: list[int] = []
    route_count = 0
    class_counts: dict[str, int] = {}

    for obj in all_objs:
        cls_name = writer.kind(obj)
        class_counts[cls_name] = class_counts.get(cls_name, 0) + 1
        if _has_superclass(obj, "OTRoute"):
            route_count += 1

    for obj in graphic_objs:
        if _has_superclass(obj, "OTEndModel"):
            gid = _extract_graphic_id(obj)
            if gid is not None:
                end_ids.append(gid)
        elif _has_superclass(obj, "OTEdgeModel"):
            gid = _extract_graphic_id(obj)
            if gid is not None:
                edge_ids.append(gid)
        elif _has_superclass(obj, "OTElement"):
            gid = _extract_graphic_id(obj)
            if gid is not None:
                element_ids.append(gid)

    return {
        "archive_path": str(path),
        "bytes": len(raw),
        "system_version": int(system_version),
        "root_class": writer.kind(root),
        "end_ids": sorted(set(end_ids)),
        "edge_ids": sorted(set(edge_ids)),
        "element_ids": sorted(set(element_ids)),
        "route_count": route_count,
        "class_counts": class_counts,
    }


def verify_saved_archive_against_snapshot(
    archive_path: str | Path,
    snapshot: dict[str, Any],
) -> ColdVerifyReport:
    """Compare a cold-read .opentrack file against a bridge snapshot_graph result."""
    summary = cold_read_opentrack_archive(archive_path)
    mismatches: list[str] = []

    snap_ends = sorted(int(e["id"]) for e in snapshot.get("ends", []))
    snap_edges = sorted(int(e["id"]) for e in snapshot.get("edges", []))
    snap_elements = sorted(int(el["id"]) for el in snapshot.get("elements", []))

    if summary["end_ids"] != snap_ends:
        mismatches.append(f"end_ids mismatch: archive={summary['end_ids']} vs snapshot={snap_ends}")
    if summary["edge_ids"] != snap_edges:
        mismatches.append(f"edge_ids mismatch: archive={summary['edge_ids']} vs snapshot={snap_edges}")
    if summary["element_ids"] != snap_elements:
        mismatches.append(f"element_ids mismatch: archive={summary['element_ids']} vs snapshot={snap_elements}")

    return ColdVerifyReport(
        passed=len(mismatches) == 0,
        archive_path=str(archive_path),
        archive_end_ids=summary["end_ids"],
        archive_edge_ids=summary["edge_ids"],
        archive_element_ids=summary["element_ids"],
        archive_route_count=summary["route_count"],
        mismatches=mismatches,
    )
