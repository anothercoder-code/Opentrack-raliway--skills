"""Offline fresh-archive readback verifier for turnround, split, join and occupied entry.

Reloads saved candidate archives from disk and checks OTConnection closure,
reciprocity, wait-time chronology, route occupied-entry flags/speed/wait values,
and entrance signal allow_occupied_entry bit parity (0x01). Never launches
OpenTrack or claims native dynamic simulation verification.
"""

from __future__ import annotations

from collections import defaultdict
from typing import Annotated

from pydantic import Field

from ..errors import APIError
from . import catalogs, course_factories as cf, native_connections as nc, path_functions as path, route_factory, writer
from .multi_document_tools import MultiDocumentTools, Name, ProjectInput
from .operating_plan_edit import text as obj_text, timetable_time
from .route_edit_tools import OCCUPIED_FLAGS


def _parse_hhmmss(value: str | None) -> int | None:
    if value in (None, "", "HH:MM:SS"):
        return None
    try:
        return cf.clock(value)
    except Exception:
        return None


def _issue(code: str, severity: str, message: str, details: dict) -> dict:
    return {
        "code": code,
        "severity": severity,
        "message": message,
        "details": details,
    }


class VerifyCirculationPreflight(ProjectInput):
    expected_occupied_routes: Annotated[list[Name], Field(max_length=200)] = Field(
        default_factory=list
    )
    require_reciprocal_connections: bool = True


def verify_circulation_state(
    state: dict,
    project,
    *,
    expected_occupied_routes: list[str] | None = None,
    require_reciprocal_connections: bool = True,
) -> dict:
    """Inspect freshly reloaded project catalogs and infrastructure documents."""
    issues: list[dict] = []
    expected_routes = set(expected_occupied_routes or ())

    roles = state.get("roles") or {}
    files = state.get("files") or {}
    missing_roles = [role for role in ("timetable", "courses", "stations") if role not in roles or roles[role] not in files]
    if missing_roles:
        raise APIError(
            "CIRCULATION_CATALOG_MISSING",
            "Project inventory lacks required timetable/courses/stations catalogs",
            {"missing_roles": missing_roles},
        )

    tt_root, _ = writer.load_next_compatible(files[roles["timetable"]])
    course_root, _ = writer.load_next_compatible(files[roles["courses"]])
    station_root, _ = writer.load_next_compatible(files[roles["stations"]])

    courses = {nc.text(o, 0): o for o in catalogs.course_items(course_root)}
    stations = set(catalogs.station_items(station_root))
    rows = cf.timetable(tt_root)

    course_visits: dict[str, dict[str, list[dict]]] = defaultdict(lambda: defaultdict(list))
    all_connections: list[dict] = []
    conn_lookup: dict[tuple[str, str, str], list[dict]] = defaultdict(list)

    for row_id, row in rows.items():
        cid = obj_text(row, 1)
        sign = obj_text(row, 5)
        visit_idx = row.contents[3].value
        arr_s = timetable_time(row, "arrival")
        dep_s = timetable_time(row, "departure")
        if cid not in courses or cid in ("0", "-1"):
            issues.append(
                _issue(
                    "CIRCULATION_COURSE_UNKNOWN",
                    "error",
                    "Timetable row references an unknown or reserved Course ID.",
                    {"row": row_id, "course_id": cid},
                )
            )
        if sign not in stations:
            issues.append(
                _issue(
                    "CIRCULATION_STATION_UNKNOWN",
                    "error",
                    "Timetable row references an unknown station sign.",
                    {"row": row_id, "station_sign": sign},
                )
            )
        course_visits[cid][sign].append(
            {
                "row": row_id,
                "visit_index": visit_idx,
                "arrival_s": arr_s,
                "departure_s": dep_s,
            }
        )
        for conn_idx, conn in enumerate(catalogs.array(row.contents[9].value)):
            nc.connection(conn)
            rec = nc.record(conn)
            flags = rec["flags"]
            kind = (
                "join_split_combo"
                if (flags & 3) == 3
                else "join"
                if (flags & 1)
                else "split_or_turnround_from"
                if (flags & 2)
                else "turnround_or_transfer"
            )
            entry = {
                "row": row_id,
                "visit_index": visit_idx,
                "connection_index": conn_idx,
                "course_id": rec["course_id"],
                "target_course_id": rec["target_course_id"],
                "station_sign": rec["station_sign"],
                "target_station_sign": rec["target_station_sign"],
                "flags": flags,
                "kind": kind,
                "minimum_wait": rec["minimum_wait"],
                "minimum_wait_s": _parse_hhmmss(rec["minimum_wait"]),
                "maximum_wait": rec["maximum_wait"],
                "arrival_s": arr_s,
                "departure_s": dep_s,
            }
            all_connections.append(entry)
            conn_lookup[(rec["course_id"], rec["target_course_id"], rec["station_sign"])].append(entry)
            if rec["course_id"] != cid or rec["station_sign"] != sign:
                issues.append(
                    _issue(
                        "CIRCULATION_CONNECTION_OWNER_MISMATCH",
                        "error",
                        "OTConnection owner or station sign disagrees with its Timetable row.",
                        {"row": row_id, "connection": entry},
                    )
                )
            if rec["target_course_id"] not in courses or rec["target_course_id"] in ("0", "-1"):
                issues.append(
                    _issue(
                        "CIRCULATION_TARGET_COURSE_UNKNOWN",
                        "error",
                        "OTConnection references an unknown or reserved target Course ID.",
                        {"row": row_id, "target_course_id": rec["target_course_id"]},
                    )
                )
            if rec["target_station_sign"] not in stations:
                issues.append(
                    _issue(
                        "CIRCULATION_TARGET_STATION_UNKNOWN",
                        "error",
                        "OTConnection references an unknown target station sign.",
                        {"row": row_id, "target_station_sign": rec["target_station_sign"]},
                    )
                )

    for entry in all_connections:
        target_cid = entry["target_course_id"]
        target_sign = entry["target_station_sign"]
        target_visits = course_visits.get(target_cid, {}).get(target_sign, [])
        if not target_visits:
            issues.append(
                _issue(
                    "CIRCULATION_TARGET_VISIT_MISSING",
                    "error",
                    "Target Course has no timetable visit at the declared connection station.",
                    {
                        "course_id": entry["course_id"],
                        "target_course_id": target_cid,
                        "target_station_sign": target_sign,
                    },
                )
            )
            continue
        if require_reciprocal_connections:
            counterparts = conn_lookup.get((target_cid, entry["course_id"], target_sign), [])
            if not counterparts:
                issues.append(
                    _issue(
                        "CIRCULATION_UNRECIPROCATED_CONNECTION",
                        "warning",
                        "OTConnection has no reciprocal entry on the counterpart Course at the same station.",
                        {
                            "course_id": entry["course_id"],
                            "target_course_id": target_cid,
                            "station_sign": target_sign,
                        },
                    )
                )
        min_wait_s = entry["minimum_wait_s"]
        if entry["arrival_s"] is not None and min_wait_s is not None:
            # Check against the earliest target departure at the same station when target departs after owner arrives.
            candidate_deps = [v["departure_s"] for v in target_visits if v["departure_s"] is not None]
            if candidate_deps and (entry["flags"] & 2):
                best_gap = max(dep - entry["arrival_s"] for dep in candidate_deps)
                if best_gap < 0:
                    issues.append(
                        _issue(
                            "CIRCULATION_NEGATIVE_INTERVAL",
                            "error",
                            "Successor Course departs before predecessor Course arrives at the turnround/split station.",
                            {
                                "course_id": entry["course_id"],
                                "target_course_id": target_cid,
                                "station_sign": target_sign,
                                "arrival_s": entry["arrival_s"],
                                "target_departures_s": candidate_deps,
                            },
                        )
                    )
                elif best_gap < min_wait_s:
                    issues.append(
                        _issue(
                            "CIRCULATION_MIN_WAIT_VIOLATION",
                            "warning",
                            "Planned interval is shorter than OTConnection minimum_wait.",
                            {
                                "course_id": entry["course_id"],
                                "target_course_id": target_cid,
                                "station_sign": target_sign,
                                "planned_gap_s": best_gap,
                                "minimum_wait_s": min_wait_s,
                            },
                        )
                    )

    occupied_routes: list[dict] = []
    seen_route_names: set[str] = set()
    for doc_name, root in project.roots.items():
        models, by_id = route_factory.document(root)
        for obj in writer.objects(root):
            if writer.kind(obj) != "OTRoute":
                continue
            rname = writer.string(obj.contents[1].value)
            seen_route_names.add(rname)
            occ_flags, occ_speed, occ_wait = obj.contents[6].values
            allow_occ = bool(occ_flags & OCCUPIED_FLAGS["allow_occupied_entry"])
            if not allow_occ and rname not in expected_routes:
                continue
            nodes = path.mutable_array(obj.contents[0].value)
            entrance = nodes[0] if nodes else None
            signal = entrance.contents[11].value if entrance is not None else None
            sig_id = signal.contents[0].value if signal is not None else None
            sig_allow_occ = (
                bool(signal.contents[9].values[2] & 1)
                if signal is not None and writer.kind(signal) == "OTSignalModel"
                else False
            )
            use_speed = bool(occ_flags & OCCUPIED_FLAGS["occupied_entry_use_speed"])
            use_time = bool(occ_flags & OCCUPIED_FLAGS["occupied_entry_use_time"])
            route_row = {
                "document": doc_name,
                "route_name": rname,
                "allow_occupied_entry": allow_occ,
                "occupied_entry_use_speed": use_speed,
                "occupied_entry_use_time": use_time,
                "discrete_for_moving_block": bool(occ_flags & OCCUPIED_FLAGS["discrete_for_moving_block"]),
                "occupied_entry_speed_kmh": occ_speed,
                "occupied_entry_wait_s": occ_wait,
                "entrance_signal_id": sig_id,
                "entrance_signal_allow_occupied_entry": sig_allow_occ,
            }
            occupied_routes.append(route_row)
            if rname in expected_routes and not allow_occ:
                issues.append(
                    _issue(
                        "OCCUPIED_ENTRY_ROUTE_FLAG_DISABLED",
                        "error",
                        "Expected occupied-entry Route does not enable allow_occupied_entry bit 0x01.",
                        {"document": doc_name, "route_name": rname},
                    )
                )
            if allow_occ and not sig_allow_occ:
                issues.append(
                    _issue(
                        "OCCUPIED_ENTRY_SIGNAL_BIT_MISSING",
                        "error",
                        "Route enables allow_occupied_entry but its entrance OTSignalModel bit 0x01 is unset.",
                        {"document": doc_name, "route_name": rname, "entrance_signal_id": sig_id},
                    )
                )
            if allow_occ and use_speed and (occ_speed is None or occ_speed <= 0):
                issues.append(
                    _issue(
                        "OCCUPIED_ENTRY_SPEED_NONPOSITIVE",
                        "error",
                        "Route enables speed-based occupied entry with nonpositive speed.",
                        {"document": doc_name, "route_name": rname, "occupied_entry_speed_kmh": occ_speed},
                    )
                )
            if allow_occ and use_time and (occ_wait is None or occ_wait < 0):
                issues.append(
                    _issue(
                        "OCCUPIED_ENTRY_WAIT_NEGATIVE",
                        "error",
                        "Route enables time-based occupied entry with negative wait time.",
                        {"document": doc_name, "route_name": rname, "occupied_entry_wait_s": occ_wait},
                    )
                )
            if allow_occ and not (use_speed or use_time):
                issues.append(
                    _issue(
                        "OCCUPIED_ENTRY_MODE_UNSPECIFIED",
                        "warning",
                        "Route enables allow_occupied_entry without speed (0x02) or time (0x04) mode.",
                        {"document": doc_name, "route_name": rname},
                    )
                )

    missing_expected_routes = sorted(expected_routes - seen_route_names)
    for rname in missing_expected_routes:
        issues.append(
            _issue(
                "OCCUPIED_ENTRY_ROUTE_NOT_FOUND",
                "error",
                "Expected occupied-entry Route was not found in any loaded document.",
                {"route_name": rname},
            )
        )

    error_count = sum(1 for row in issues if row["severity"] == "error")
    warning_count = sum(1 for row in issues if row["severity"] == "warning")
    return {
        "format": "opentrack-circulation-preflight-v1",
        "ok": error_count == 0,
        "evidence_level": "fresh_archive_reload",
        "connection_count": len(all_connections),
        "connections": all_connections,
        "occupied_entry_route_count": len(occupied_routes),
        "occupied_entry_routes": occupied_routes,
        "issues": issues,
        "counts": {
            "errors": error_count,
            "warnings": warning_count,
            "courses": len(courses),
            "timetable_rows": len(rows),
            "connections": len(all_connections),
            "occupied_entry_routes": len(occupied_routes),
        },
        "native_application_started": False,
        "native_simulation_verified": False,
        "physical_coupling_observed": "not_run",
        "physical_split_observed": "not_run",
    }


class CirculationPreflightTools(MultiDocumentTools):
    def verify(self, args: VerifyCirculationPreflight) -> dict:
        state = self.load_project(args.source_project)
        project = self.project(state)
        return verify_circulation_state(
            state,
            project,
            expected_occupied_routes=list(args.expected_occupied_routes),
            require_reciprocal_connections=args.require_reciprocal_connections,
        )


def tool_definitions(root):
    service = CirculationPreflightTools(root)
    return [
        (
            "opentrack_verify_circulation_preflight",
            "Reload saved multi-document candidate archives and verify OTConnection turnround/split/join closure, reciprocity, interval chronology, Route occupied-entry flags/speed/wait values, and entrance signal allow_occupied_entry bit 0x01 parity. Pure fresh-archive readback; never starts OpenTrack or verifies dynamic physics.",
            VerifyCirculationPreflight,
            service.verify,
            True,
            False,
        )
    ]
