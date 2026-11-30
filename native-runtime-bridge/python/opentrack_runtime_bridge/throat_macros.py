"""Deterministic compound railway throat macros built strictly on allowlisted RuntimeBridgeClient calls.

Every macro enforces OpenTrack 1.7's native double-vertex topology invariants:
- Each double vertex owns two paired OTEndModels (related <-> related).
- Each OTEndModel connects to at most 2 edges (firstEdge / secondEdge => native turnout).
- Complex crossing/slip zones merge their internal edges into shared OTElements via native
  unionEdgeElements:: and install native bidirectional exclusion links where required.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

from .client import RuntimeBridgeClient


@dataclass
class ThroatBuildResult:
    kind: str
    vertices: dict[str, tuple[int, int]] = field(default_factory=dict)
    edges: dict[str, int] = field(default_factory=dict)
    merged_element_ids: list[int] = field(default_factory=list)
    exclusion_links: list[tuple[int, int]] = field(default_factory=list)
    switch_end_ids: list[int] = field(default_factory=list)
    notes: list[str] = field(default_factory=list)


def _speed_payload(speed_kmh: int | None) -> list[dict[str, int]] | None:
    if speed_kmh is None:
        return None
    return [{"index": 0, "speed12": int(speed_kmh), "speed21": int(speed_kmh)}]


def build_diamond_crossing(
    client: RuntimeBridgeClient,
    doc_handle: int,
    *,
    x: float,
    y: float,
    span_x: float = 160.0,
    span_y: float = 80.0,
    length: int = 45,
    speed_kmh: int | None = 80,
    track_names: tuple[str, str] = ("X1", "X2"),
    line_name: str = "",
    name_prefix: str = "DC",
    merge_safety_element: bool = True,
    add_exclusion_link: bool = True,
    station_end_type: int = 1,
) -> ThroatBuildResult:
    """Build a 4-vertex diamond crossing (X) with optional merged OTElement and exclusion link."""
    res = ThroatBuildResult(kind="diamond_crossing")
    coords = {
        "NW": (x, y),
        "SW": (x, y + span_y),
        "NE": (x + span_x, y),
        "SE": (x + span_x, y + span_y),
    }
    for label, (vx, vy) in coords.items():
        v = client.create_double_vertex(
            doc_handle,
            vx,
            vy,
            orientation="horizontal",
            station_end_type=station_end_type,
            vertex_name=f"{name_prefix}_{label}",
        )
        res.vertices[label] = (v["end1_id"], v["end2_id"])

    e1 = client.create_edge(
        doc_handle,
        res.vertices["NW"][1],
        res.vertices["SE"][0],
        length=length,
        track_name=track_names[0],
        line_name=line_name,
        equal_speed=True,
        speeds=_speed_payload(speed_kmh),
    )
    e2 = client.create_edge(
        doc_handle,
        res.vertices["SW"][1],
        res.vertices["NE"][0],
        length=length,
        track_name=track_names[1],
        line_name=line_name,
        equal_speed=True,
        speeds=_speed_payload(speed_kmh),
    )
    res.edges["diag_nw_se"] = e1["edge_id"]
    res.edges["diag_sw_ne"] = e2["edge_id"]

    if merge_safety_element:
        merged = client.merge_elements(doc_handle, [e1["edge_id"], e2["edge_id"]])
        res.merged_element_ids.append(merged["merged_element_id"])
    if add_exclusion_link:
        client.set_exclusion_link(doc_handle, e1["edge_id"], e2["edge_id"])
        res.exclusion_links.append((e1["edge_id"], e2["edge_id"]))
    return res


def build_single_slip_switch(
    client: RuntimeBridgeClient,
    doc_handle: int,
    *,
    x: float,
    y: float,
    span_x: float = 180.0,
    span_y: float = 80.0,
    slip_side: str = "top",
    straight_length: int = 48,
    slip_length: int = 46,
    slip_radius: float = 190.0,
    straight_speed_kmh: int | None = 80,
    slip_speed_kmh: int | None = 40,
    switch_time_s: float = 4.0,
    name_prefix: str = "SS",
    line_name: str = "",
    station_end_type: int = 1,
) -> ThroatBuildResult:
    """Build a single slip switch (2 crossing edges + 1 slip branch, merged into 1 OTElement)."""
    if slip_side not in ("top", "bottom"):
        raise ValueError("slip_side must be 'top' or 'bottom'")
    res = ThroatBuildResult(kind="single_slip_switch")
    coords = {
        "NW": (x, y),
        "SW": (x, y + span_y),
        "NE": (x + span_x, y),
        "SE": (x + span_x, y + span_y),
    }
    for label, (vx, vy) in coords.items():
        v = client.create_double_vertex(
            doc_handle,
            vx,
            vy,
            orientation="horizontal",
            station_end_type=station_end_type,
            vertex_name=f"{name_prefix}_{label}",
        )
        res.vertices[label] = (v["end1_id"], v["end2_id"])

    e_nw_se = client.create_edge(
        doc_handle,
        res.vertices["NW"][1],
        res.vertices["SE"][0],
        length=straight_length,
        track_name=f"{name_prefix}_X1",
        line_name=line_name,
        equal_speed=True,
        speeds=_speed_payload(straight_speed_kmh),
    )
    e_sw_ne = client.create_edge(
        doc_handle,
        res.vertices["SW"][1],
        res.vertices["NE"][0],
        length=straight_length,
        track_name=f"{name_prefix}_X2",
        line_name=line_name,
        equal_speed=True,
        speeds=_speed_payload(straight_speed_kmh),
    )
    if slip_side == "top":
        sw_a, sw_b = res.vertices["NW"][1], res.vertices["NE"][0]
        toe_a, toe_b = res.vertices["NW"][0], res.vertices["NE"][1]
        slip_key = "slip_nw_ne"
    else:
        sw_a, sw_b = res.vertices["SW"][1], res.vertices["SE"][0]
        toe_a, toe_b = res.vertices["SW"][0], res.vertices["SE"][1]
        slip_key = "slip_sw_se"
    e_slip = client.create_edge(
        doc_handle,
        sw_a,
        sw_b,
        length=slip_length,
        radius=slip_radius,
        track_name=f"{name_prefix}_SLIP",
        line_name=line_name,
        equal_speed=True,
        speeds=_speed_payload(slip_speed_kmh),
    )
    res.edges["diag_nw_se"] = e_nw_se["edge_id"]
    res.edges["diag_sw_ne"] = e_sw_ne["edge_id"]
    res.edges[slip_key] = e_slip["edge_id"]

    for sw_end in (toe_a, toe_b):
        client.set_end_attrs(
            doc_handle,
            sw_end,
            switch_time_s=switch_time_s,
            switch_default_position=1,
        )
        res.switch_end_ids.append(sw_end)

    merged = client.merge_elements(doc_handle, [e_nw_se["edge_id"], e_sw_ne["edge_id"], e_slip["edge_id"]])
    res.merged_element_ids.append(merged["merged_element_id"])
    return res


def build_double_slip_switch(
    client: RuntimeBridgeClient,
    doc_handle: int,
    *,
    x: float,
    y: float,
    span_x: float = 180.0,
    span_y: float = 80.0,
    straight_length: int = 48,
    slip_length: int = 46,
    slip_radius: float = 190.0,
    straight_speed_kmh: int | None = 80,
    slip_speed_kmh: int | None = 40,
    switch_time_s: float = 4.0,
    name_prefix: str = "DS",
    line_name: str = "",
    station_end_type: int = 1,
) -> ThroatBuildResult:
    """Build a 4-way double slip switch (2 crossing + 2 curved slip edges, 4 switch ends, 1 OTElement)."""
    res = ThroatBuildResult(kind="double_slip_switch")
    coords = {
        "NW": (x, y),
        "SW": (x, y + span_y),
        "NE": (x + span_x, y),
        "SE": (x + span_x, y + span_y),
    }
    for label, (vx, vy) in coords.items():
        v = client.create_double_vertex(
            doc_handle,
            vx,
            vy,
            orientation="horizontal",
            station_end_type=station_end_type,
            vertex_name=f"{name_prefix}_{label}",
        )
        res.vertices[label] = (v["end1_id"], v["end2_id"])

    edge_specs = [
        ("diag_nw_se", res.vertices["NW"][1], res.vertices["SE"][0], straight_length, 0.0, straight_speed_kmh, f"{name_prefix}_X1"),
        ("diag_sw_ne", res.vertices["SW"][1], res.vertices["NE"][0], straight_length, 0.0, straight_speed_kmh, f"{name_prefix}_X2"),
        ("slip_nw_ne", res.vertices["NW"][1], res.vertices["NE"][0], slip_length, slip_radius, slip_speed_kmh, f"{name_prefix}_S1"),
        ("slip_sw_se", res.vertices["SW"][1], res.vertices["SE"][0], slip_length, slip_radius, slip_speed_kmh, f"{name_prefix}_S2"),
    ]
    created_ids: list[int] = []
    for key, u, v_id, length, rad, spd, tname in edge_specs:
        created = client.create_edge(
            doc_handle,
            u,
            v_id,
            length=length,
            radius=rad if rad != 0.0 else None,
            track_name=tname,
            line_name=line_name,
            equal_speed=True,
            speeds=_speed_payload(spd),
        )
        res.edges[key] = created["edge_id"]
        created_ids.append(created["edge_id"])

    for sw_end in (
        res.vertices["NW"][0],
        res.vertices["SW"][0],
        res.vertices["NE"][1],
        res.vertices["SE"][1],
    ):
        client.set_end_attrs(
            doc_handle,
            sw_end,
            switch_time_s=switch_time_s,
            switch_default_position=1,
        )
        res.switch_end_ids.append(sw_end)

    merged = client.merge_elements(doc_handle, created_ids)
    res.merged_element_ids.append(merged["merged_element_id"])
    return res


def build_scissors_crossover(
    client: RuntimeBridgeClient,
    doc_handle: int,
    *,
    x: float,
    y: float,
    track_spacing: float = 80.0,
    crossover_span_x: float = 200.0,
    approach_span_x: float = 100.0,
    main_length: int = 60,
    crossover_length: int = 65,
    approach_length: int = 80,
    crossover_radius: float = 300.0,
    main_speed_kmh: int | None = 100,
    crossover_speed_kmh: int | None = 45,
    switch_time_s: float = 4.5,
    name_prefix: str = "SC",
    line_name: str = "",
    merge_center_diamond: bool = True,
    add_crossing_exclusion: bool = True,
    station_end_type: int = 1,
) -> ThroatBuildResult:
    """Build a 4-turnout scissors crossover between two parallel tracks."""
    res = ThroatBuildResult(kind="scissors_crossover")
    x_sw_w = x + approach_span_x
    x_sw_e = x_sw_w + crossover_span_x
    x_east = x_sw_e + approach_span_x
    y_top = y
    y_bot = y + track_spacing

    layout = {
        "W1": (x, y_top),
        "SW_NW": (x_sw_w, y_top),
        "SW_NE": (x_sw_e, y_top),
        "E1": (x_east, y_top),
        "W2": (x, y_bot),
        "SW_SW": (x_sw_w, y_bot),
        "SW_SE": (x_sw_e, y_bot),
        "E2": (x_east, y_bot),
    }
    for label, (vx, vy) in layout.items():
        v = client.create_double_vertex(
            doc_handle,
            vx,
            vy,
            orientation="horizontal",
            station_end_type=station_end_type,
            vertex_name=f"{name_prefix}_{label}",
        )
        res.vertices[label] = (v["end1_id"], v["end2_id"])

    edges_spec = [
        ("approach_w1", res.vertices["W1"][1], res.vertices["SW_NW"][0], approach_length, None, main_speed_kmh, f"{name_prefix}_T1W"),
        ("main_top", res.vertices["SW_NW"][1], res.vertices["SW_NE"][0], main_length, None, main_speed_kmh, f"{name_prefix}_T1M"),
        ("approach_e1", res.vertices["SW_NE"][1], res.vertices["E1"][0], approach_length, None, main_speed_kmh, f"{name_prefix}_T1E"),
        ("approach_w2", res.vertices["W2"][1], res.vertices["SW_SW"][0], approach_length, None, main_speed_kmh, f"{name_prefix}_T2W"),
        ("main_bot", res.vertices["SW_SW"][1], res.vertices["SW_SE"][0], main_length, None, main_speed_kmh, f"{name_prefix}_T2M"),
        ("approach_e2", res.vertices["SW_SE"][1], res.vertices["E2"][0], approach_length, None, main_speed_kmh, f"{name_prefix}_T2E"),
        ("cross_nw_se", res.vertices["SW_NW"][1], res.vertices["SW_SE"][0], crossover_length, crossover_radius, crossover_speed_kmh, f"{name_prefix}_X1"),
        ("cross_sw_ne", res.vertices["SW_SW"][1], res.vertices["SW_NE"][0], crossover_length, crossover_radius, crossover_speed_kmh, f"{name_prefix}_X2"),
    ]
    for key, u, v_id, length, rad, spd, tname in edges_spec:
        e = client.create_edge(
            doc_handle,
            u,
            v_id,
            length=length,
            radius=rad,
            track_name=tname,
            line_name=line_name,
            equal_speed=True,
            speeds=_speed_payload(spd),
        )
        res.edges[key] = e["edge_id"]

    for sw_end in (
        res.vertices["SW_NW"][0],
        res.vertices["SW_SW"][0],
        res.vertices["SW_NE"][1],
        res.vertices["SW_SE"][1],
    ):
        client.set_end_attrs(
            doc_handle,
            sw_end,
            switch_time_s=switch_time_s,
            switch_default_position=1,
        )
        res.switch_end_ids.append(sw_end)

    x1_id = res.edges["cross_nw_se"]
    x2_id = res.edges["cross_sw_ne"]
    if merge_center_diamond:
        merged = client.merge_elements(doc_handle, [x1_id, x2_id])
        res.merged_element_ids.append(merged["merged_element_id"])
    if add_crossing_exclusion:
        client.set_exclusion_link(doc_handle, x1_id, x2_id)
        res.exclusion_links.append((x1_id, x2_id))
    return res


def build_ladder_track(
    client: RuntimeBridgeClient,
    doc_handle: int,
    *,
    x: float,
    y: float,
    track_count: int = 4,
    track_spacing: float = 60.0,
    bay_dx: float = 100.0,
    stub_dx: float = 160.0,
    direction: str = "east",
    branch_side: str = "south",
    lead_length: int = 60,
    bay_length: int = 45,
    stub_length: int = 200,
    diverging_radius: float = 190.0,
    diverging_speed_kmh: int | None = 40,
    main_speed_kmh: int | None = 60,
    switch_time_s: float = 4.0,
    add_insulated_joints: bool = True,
    name_prefix: str = "LAD",
    line_name: str = "",
    station_end_type: int = 1,
) -> ThroatBuildResult:
    """Build an N-track yard ladder (N-1 turnouts fanning out into N parallel yard tracks)."""
    if track_count < 2:
        raise ValueError("track_count must be >= 2")
    if direction not in ("east", "west"):
        raise ValueError("direction must be 'east' or 'west'")
    if branch_side not in ("south", "north"):
        raise ValueError("branch_side must be 'south' or 'north'")

    dir_sign = 1.0 if direction == "east" else -1.0
    y_sign = 1.0 if branch_side == "south" else -1.0
    # For horizontal double vertices: end1 faces West (align 1,0), end2 faces East (align 2,0).
    out_idx = 1 if direction == "east" else 0
    in_idx = 0 if direction == "east" else 1

    res = ThroatBuildResult(kind="ladder_track")
    lead = client.create_double_vertex(
        doc_handle,
        x,
        y,
        orientation="horizontal",
        station_end_type=station_end_type,
        vertex_name=f"{name_prefix}_LEAD",
    )
    res.vertices["LEAD"] = (lead["end1_id"], lead["end2_id"])

    turnout_keys: list[str] = []
    for k in range(track_count - 1):
        tx = x + dir_sign * bay_dx * (k + 1)
        ty = y + y_sign * track_spacing * k
        key = f"T{k}"
        v = client.create_double_vertex(
            doc_handle,
            tx,
            ty,
            orientation="horizontal",
            station_end_type=station_end_type,
            vertex_name=f"{name_prefix}_{key}",
        )
        res.vertices[key] = (v["end1_id"], v["end2_id"])
        turnout_keys.append(key)

    # Final bend/alignment node for track N-1 plus parallel stub ends for all N tracks
    last_x = x + dir_sign * bay_dx * track_count
    bend_last = client.create_double_vertex(
        doc_handle,
        last_x,
        y + y_sign * track_spacing * (track_count - 1),
        orientation="horizontal",
        station_end_type=station_end_type,
        vertex_name=f"{name_prefix}_BEND{track_count - 1}",
    )
    res.vertices[f"BEND{track_count - 1}"] = (bend_last["end1_id"], bend_last["end2_id"])

    stub_x = last_x + dir_sign * stub_dx
    for k in range(track_count):
        sy = y + y_sign * track_spacing * k
        skey = f"STUB{k}"
        sv = client.create_double_vertex(
            doc_handle,
            stub_x,
            sy,
            orientation="horizontal",
            station_end_type=station_end_type,
            vertex_name=f"{name_prefix}_{skey}",
        )
        res.vertices[skey] = (sv["end1_id"], sv["end2_id"])

    # Lead -> T0
    e_lead = client.create_edge(
        doc_handle,
        res.vertices["LEAD"][out_idx],
        res.vertices["T0"][in_idx],
        length=lead_length,
        track_name=f"{name_prefix}_LEAD",
        line_name=line_name,
        equal_speed=True,
        speeds=_speed_payload(main_speed_kmh),
    )
    res.edges["lead"] = e_lead["edge_id"]

    # For each turnout T[k]: branch 1 goes straight to STUB[k]; branch 2 continues down ladder to T[k+1] (or BEND[N-1])
    for k, tkey in enumerate(turnout_keys):
        sw_end = res.vertices[tkey][out_idx]
        e_track = client.create_edge(
            doc_handle,
            sw_end,
            res.vertices[f"STUB{k}"][in_idx],
            length=stub_length + int((track_count - 1 - k) * bay_length),
            track_name=f"{name_prefix}_TRK{k + 1}",
            line_name=line_name,
            equal_speed=True,
            speeds=_speed_payload(main_speed_kmh),
        )
        res.edges[f"track_{k}"] = e_track["edge_id"]

        next_target = turnout_keys[k + 1] if k + 1 < len(turnout_keys) else f"BEND{track_count - 1}"
        e_div = client.create_edge(
            doc_handle,
            sw_end,
            res.vertices[next_target][in_idx],
            length=bay_length,
            radius=diverging_radius,
            track_name=f"{name_prefix}_LAD{k}",
            line_name=line_name,
            equal_speed=True,
            speeds=_speed_payload(diverging_speed_kmh),
        )
        res.edges[f"ladder_{k}"] = e_div["edge_id"]

        client.set_end_attrs(
            doc_handle,
            res.vertices[tkey][in_idx],
            switch_time_s=switch_time_s,
            switch_default_position=1,
            has_insulated_joint=add_insulated_joints,
        )
        res.switch_end_ids.append(res.vertices[tkey][in_idx])

    # Final parallel track: BEND[N-1] -> STUB[N-1]
    e_last = client.create_edge(
        doc_handle,
        res.vertices[f"BEND{track_count - 1}"][out_idx],
        res.vertices[f"STUB{track_count - 1}"][in_idx],
        length=stub_length,
        track_name=f"{name_prefix}_TRK{track_count}",
        line_name=line_name,
        equal_speed=True,
        speeds=_speed_payload(diverging_speed_kmh),
    )
    res.edges[f"track_{track_count - 1}"] = e_last["edge_id"]
    return res


def verify_snapshot_invariants(snapshot: dict[str, Any]) -> list[str]:
    """Validate core OpenTrack topology invariants on a snapshot_graph payload. Returns list of violations."""
    violations: list[str] = []
    ends = {int(e["id"]): e for e in snapshot.get("ends", [])}
    edges = {int(e["id"]): e for e in snapshot.get("edges", [])}
    elements = {int(el["id"]): el for el in snapshot.get("elements", [])}

    incident: dict[int, list[int]] = {eid: [] for eid in ends}
    for eid, end in ends.items():
        raw_rel = end.get("related_id", 0)
        rel = int(raw_rel) if raw_rel is not None else -1
        has_rel = rel > 0 or (rel == 0 and 0 in ends and eid != 0)
        if has_rel:
            if rel not in ends:
                violations.append(f"end {eid} references missing related end {rel}")
            elif int(ends[rel].get("related_id", 0)) != eid:
                violations.append(f"end {eid} related pairing with {rel} is asymmetric")
        e1 = int(end.get("first_edge_id", 0))
        e2 = int(end.get("second_edge_id", 0))
        if e1 and e1 not in edges:
            violations.append(f"end {eid} first_edge_id {e1} not found in edges")
        if e2 and e2 not in edges:
            violations.append(f"end {eid} second_edge_id {e2} not found in edges")
        if e1 and e2 and e1 == e2:
            violations.append(f"end {eid} duplicates edge {e1} in first/second slot")
        rel_end = ends.get(rel) if has_rel else None
        expected_switch = bool(
            rel_end
            and int(rel_end.get("first_edge_id", 0))
            and int(rel_end.get("second_edge_id", 0))
        )
        if bool(end.get("is_switch")) != expected_switch:
            rel_slots = (
                int(rel_end.get("first_edge_id", 0)) if rel_end else 0,
                int(rel_end.get("second_edge_id", 0)) if rel_end else 0,
            )
            violations.append(
                f"end {eid} is_switch={end.get('is_switch')} disagrees with related {rel} slots {rel_slots}"
            )
        el_id = int(end.get("element_id", 0))
        if el_id and el_id not in elements:
            violations.append(f"end {eid} references missing element {el_id}")

    for edge_id, edge in edges.items():
        u = int(edge.get("end1_id", 0))
        v = int(edge.get("end2_id", 0))
        if u not in ends or v not in ends:
            violations.append(f"edge {edge_id} references missing endpoints ({u}, {v})")
            continue
        if u == v:
            violations.append(f"edge {edge_id} is a self-loop on end {u}")
        if int(ends[u].get("related_id", 0)) == v:
            violations.append(f"edge {edge_id} connects related pair ({u}, {v})")
        incident[u].append(edge_id)
        incident[v].append(edge_id)
        xto = int(edge.get("xlink_to_id", 0))
        if xto:
            if xto not in edges:
                violations.append(f"edge {edge_id} xlink_to {xto} missing")
            elif xto == edge_id:
                violations.append(f"edge {edge_id} self-excludes via xlink")
            else:
                if int(edges[xto].get("xlink_from_id", 0)) != edge_id:
                    violations.append(f"edge {edge_id} -> {xto} xlink_from symmetry broken")
                if int(edges[xto].get("xlink_to_id", 0)) == edge_id:
                    violations.append(f"edge {edge_id} <-> {xto} forms disallowed xlink 2-cycle")

    for eid, attached in incident.items():
        if len(attached) > 2:
            violations.append(f"end {eid} has degree {len(attached)} > 2 ({attached})")

    return violations
