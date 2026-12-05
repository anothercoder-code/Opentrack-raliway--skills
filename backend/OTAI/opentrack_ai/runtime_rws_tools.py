"""Publish the stock RWS merge of one verified local Route into a fresh worksheet."""

import re
from hashlib import sha256
from pathlib import Path
from struct import pack, unpack
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field, StrictInt

from .current_archive import path_functions, route_factory, writer
from .current_archive.native_archive_readback import native_graph_fingerprint
from .current_archive.route_edit_tools import _check_connections, _select_route, _zone_fragment_ids
from .current_archive.signal_operating_fields import _indication_records
from .errors import APIError
from .license_authorization import plain_path
from .runtime_throat_tools import NativeArchiveRequest, _archive_path, _publish_native_archive


SignedInt = Annotated[StrictInt, Field(ge=-2147483648, le=2147483647)]
GraphicID = Annotated[StrictInt, Field(ge=0, le=2147483647)]
RouteName = Annotated[str, Field(min_length=1, max_length=160, pattern=r"^[ -~]+$")]
SourcePath = Annotated[str, Field(min_length=1, max_length=240)]
Digest = Annotated[str, Field(pattern=r"^[a-f0-9]{64}$")]
MAX_LINKS = 512
MAX_SOURCE = 8 * 1024 * 1024
_RWS_ERRORS = (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError)


class InspectNativeRws(BaseModel):
    model_config = ConfigDict(extra="forbid")
    rws_source: SourcePath
    rws_sha256: Digest
    offset: Annotated[StrictInt, Field(ge=0)] = 0
    limit: Annotated[StrictInt, Field(ge=1, le=100)] = 20


class ReviewedRwsDependent(BaseModel):
    model_config = ConfigDict(extra="forbid")
    kind: Literal["route", "shunting"]
    name: RouteName
    array_id: GraphicID
    start_id: GraphicID


class MergeNativeRwsRoute(NativeArchiveRequest):
    rws_source: SourcePath
    rws_sha256: Digest
    rws_route_id: SignedInt
    route_name: RouteName
    array_id: GraphicID
    end_ids: Annotated[list[GraphicID], Field(min_length=2, max_length=MAX_LINKS + 1)]
    edge_ids: Annotated[list[GraphicID], Field(min_length=1, max_length=MAX_LINKS)]
    expected_rws_link_ids: Annotated[list[SignedInt], Field(min_length=1, max_length=MAX_LINKS)]
    expected_shared_movements: Annotated[list[ReviewedRwsDependent], Field(max_length=10000)] = Field(default_factory=list)


def _integer(token):
    if re.fullmatch(r"[+-]?(?:0[xX][0-9a-fA-F]+|0[0-7]*|[1-9][0-9]*)", token) is None:
        raise ValueError(f"Expected an original RWS integer token, found {token[:25]!r}")
    body = token.lstrip("+-")
    base = 16 if body.lower().startswith("0x") else 8 if body.startswith("0") else 10
    value = int(token, base)
    if not -2147483648 <= value <= 2147483647:
        raise ValueError("RWS integer is outside the signed 32-bit original field")
    return value


def _indication_codes(token):
    # The stock exporter prefixes metric aspects with "-". The merger skips
    # that character and reads pairs when NSString.intValue is nonpositive.
    if re.fullmatch(r"-(?:[0-9]{2}){1,48}", token):
        return 2, list(dict.fromkeys(int(token[i:i + 2]) for i in range(1, len(token), 2)))
    if re.fullmatch(r"[0-9]{1,10}", token) and 0 < int(token) <= 2147483647:
        return 1, list(dict.fromkeys(map(int, token)))
    raise ValueError("Use positive native single-digit aspects or '-' followed by complete metric pairs")


def _parse_routes(lines, index, links):
    routes = {}
    while index < len(lines) and lines[index] != "0":
        fields = lines[index].split()
        index += 1
        if not fields:
            raise ValueError("RWS route row is empty")
        route_id = _integer(fields[0])
        if not route_id or route_id in routes:
            raise ValueError("RWS route IDs must be distinct and nonzero")
        offset = 10 if route_id < 0 else 9
        if len(fields) <= offset:
            raise ValueError("RWS route row lacks its complete header or signed link order")
        settings = list(map(_integer, fields[2:offset]))
        spec = settings[0]
        release = settings[1] if route_id < 0 else -1
        sight, speed, d1, d2, x1, x2 = settings[-6:]
        show_type, codes = _indication_codes(fields[1])
        tokens = fields[offset:]
        route_links, markers = [], []
        while True:
            continuation = tokens[-1] == "0"
            for item in tokens[:-1] if continuation else tokens:
                if item == "@":
                    markers.append(len(route_links))
                    continue
                link_id = _integer(item)
                if not link_id or abs(link_id) not in links or len(route_links) == MAX_LINKS:
                    raise ValueError("RWS route has an unresolved, zero or excessive signed link sequence")
                route_links.append(link_id)
            if not continuation:
                break
            if index == len(lines) or not lines[index] or lines[index] == "0":
                raise ValueError("RWS link continuation is missing its next line")
            tokens = lines[index].split()
            index += 1
        if not route_links or len(markers) not in (0, 2):
            raise ValueError("RWS route needs physical links and an optional two-marker zone")
        zone = [markers[0], markers[1] - 1] if markers else [-1, -1]
        if markers and not 0 <= zone[0] <= zone[1] < len(route_links):
            raise ValueError("RWS slow-zone markers must enclose at least one original link")
        if sum(links[abs(link)]["length_m"] for link in route_links) > 2147483647:
            raise ValueError("RWS route length exceeds the signed original field")
        routes[route_id] = {
            "route_id": route_id, "signal_indications": fields[1], "route_spec": spec,
            "release_time_s": release, "sight_m": sight, "speed_kmh": speed,
            "dlink_ids": [d1, d2], "xlink_ids": [x1, x2],
            "slow_start_index": zone[0], "slow_stop_index": zone[1],
            "signed_link_ids": route_links, "show_type": show_type, "aspect_codes": codes,
        }
    # The stock worksheet reader stops interpreting records at the Route terminator.
    if index >= len(lines) or not routes:
        raise ValueError("RWS route section has no distinct terminating 0 or no Route")
    return routes


def _parse(raw):
    if not 1 <= len(raw) <= MAX_SOURCE or any(ch not in b"\r\n\t" and not 32 <= ch <= 126 for ch in raw):
        raise ValueError("Expected bounded ASCII RWS input")
    lines = [line.strip() for line in raw.decode("ascii").splitlines()]
    if len(lines) < 7 or not all(lines[:3]) or any(len(line) > 1000 for line in lines):
        raise ValueError("Expected three original RWS header lines and bounded link and route rows")
    links = {}
    index = 3
    while index < len(lines) and lines[index] != "0":
        fields = list(map(_integer, lines[index].split()))
        index += 1
        if len(fields) not in (4, 5):
            raise ValueError("RWS link needs four native integer columns and an optional info addition")
        number, length, gradient, info, *addition = fields
        if number <= 0 or number in links or length <= 0:
            raise ValueError("RWS link IDs and lengths must be positive, and each ID may occur once")
        links[number] = {"link_id": number, "length_m": length, "gradient": gradient, "info": info,
                         "info_addition": addition[0] if addition else 0}
    if not links or index + 2 >= len(lines) or not lines[index + 1]:
        raise ValueError("Expected the original link terminator and one Route section heading")
    return links, _parse_routes(lines, index + 2, links)


def _source(args):
    path = Path(args.rws_source)
    if (not path.is_absolute() or len(path.drive) != 2 or path.drive[1] != ":"
        or ":" in args.rws_source[2:] or ".." in path.parts or not plain_path(path) or not path.is_file()):
        raise ValueError("Use a regular local RWS file within the readable size limit")
    with path.open("rb") as stream:
        data = stream.read(MAX_SOURCE + 1)
    if len(data) > MAX_SOURCE or sha256(data).hexdigest() != args.rws_sha256:
        raise ValueError("The RWS source differs from its expected SHA-256")
    return data


def inspect_native_rws(args):
    try:
        data = _source(args)
        links, routes = _parse(data)
    except _RWS_ERRORS as exc:
        raise APIError("NATIVE_RWS_SOURCE_REJECTED", "The RWS file did not match the reviewed format.", str(exc)[:500]) from exc
    rows = list(routes.values())[args.offset:args.offset + args.limit]
    return {
        "rws_sha256": args.rws_sha256, "link_count": len(links), "route_count": len(routes),
        "routes": [{**row, "links": [links[abs(i)] for i in row["signed_link_ids"]]} for row in rows],
    }


def _id(obj):
    return obj.contents[0].value


def _route_edges(nodes, by_id):
    _check_connections(nodes, by_id)
    result = []
    for start, target in zip(nodes, nodes[1:]):
        pair = by_id[start.contents[8].value]
        result.append(next(item for slot in (9, 10) if (item := pair.contents[slot].value) is not None
                           and target in (item.contents[7].value, item.contents[8].value)))
    return result


def _movement_owners(by_id):
    owners = {}
    for owner in by_id.values():
        if writer.kind(owner) not in ("OTEndModel", "OTConnModel", "OTStationEndModel"):
            continue
        routes, shuntings = (owner.contents[slot].value for slot in (15, 16))
        movements = list(route_factory.wrapper(routes, "OTRouteList")) if routes is not None else []
        if shuntings is not None:
            for path in route_factory.wrapper(shuntings, "OTShuntingList"):
                bodies = path_functions.mutable_array(path.contents[0].value)
                if len(bodies) != 1 or writer.kind(bodies[0]) != "OTShunting":
                    raise ValueError("A saved Shunting owner could not be reviewed")
                movements.extend(bodies)
        for movement in movements:
            if id(movement) in owners:
                raise ValueError("A saved movement is attached to more than one owner list")
            owners[id(movement)] = owner
    return owners


def _row_identity(obj):
    return path_functions.string(obj.contents[1].value), *obj.contents[2].values


def _shared_movements(root, selected, by_id, nodes, edges, before, expected):
    found = set()
    owners = _movement_owners(by_id)
    target_ids = {_id(item) for item in edges}
    target_ends = {_id(end) for item in edges for end in (item.contents[7].value, item.contents[8].value)}
    terminals = {_id(nodes[0]), _id(nodes[-1])}
    signal_changed = any(before[key] != expected[key] for key in ("signal_type", "signal_role", "show_type"))
    for obj in writer.objects(root):
        kind = writer.kind(obj)
        if obj is selected or kind not in ("OTRoute", "OTShunting"):
            continue
        other = path_functions.mutable_array(obj.contents[0].value)
        if not other:
            raise ValueError("An empty native movement could not be reviewed")
        owner = owners.get(id(obj))
        overlap = bool(terminals.intersection((_id(other[0]), _id(other[-1]))))
        unresolved = (other[0] is not owner or obj.contents[5].values[4] != -1
                      or any(writer.kind(end) != "OTEndModel" or by_id.get(_id(end)) is not end for end in other))
        if unresolved:
            # A receiver connector owns an implicit first hop which is absent
            # from its persisted End list. Include that owner and paired half.
            stops = other + ([owner] if owner is not None else [])
            candidates = {_id(end) for end in stops}
            candidates.update(end.contents[8].value for end in stops
                              if by_id.get(_id(end)) is end
                              and writer.kind(end) in ("OTEndModel", "OTConnModel", "OTStationEndModel"))
            if overlap or candidates.intersection(target_ends | terminals):
                raise ValueError("A selected RWS resource touches an unresolved continued or nonlocal movement")
            continue
        if not overlap and target_ids.isdisjoint(_id(edge) for edge in _route_edges(other, by_id)):
            continue
        identity = ("route" if kind == "OTRoute" else "shunting", *_row_identity(obj))
        if identity in found:
            raise ValueError("A shared native movement identity is ambiguous")
        found.add(identity)
        if other[0] is nodes[0]:
            _, codes = _indication_records(obj.contents[4].value, obj)
            if signal_changed or not set(codes) <= set(expected["signal_aspects"]):
                raise ValueError("The RWS merge would change an unselected sibling movement's signal semantics")
    return found


def _worksheet(raw, args, vendor, links, *, review_shared):
    root, _ = writer.load_next_compatible(raw)
    route, flags, nodes, _owner_routes, counts, by_id = _select_route(root, {
        "name": args.route_name, "array_id": args.array_id, "start_id": args.end_ids[0],
    })
    if list(map(_id, nodes)) != args.end_ids:
        raise ValueError("The exact owner and local directed Route End sequence are required")
    edges = _route_edges(nodes, by_id)
    if list(map(_id, edges)) != args.edge_ids or len(set(args.edge_ids)) != len(args.edge_ids):
        raise ValueError("The selected physical Edge sequence differs from the reviewed Route")
    for edge in edges:
        route_factory.layout(edge, "OTEdgeModel", 3, route_factory.EDGE, graphic=True)
    first, last = (node.contents[11].value for node in (nodes[0], nodes[-1]))
    route_factory.layout(first, "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
    if first.contents[7].value is not nodes[0] or by_id.get(_id(first)) is not first:
        raise ValueError("The start Signal is not reciprocally owned by the Route start")
    if last is not None:
        route_factory.layout(last, "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
        if last.contents[7].value is not nodes[-1] or by_id.get(_id(last)) is not last or last is first:
            raise ValueError("The terminal Signal is not a distinct reciprocally attached object")

    route_bank = route.contents[4].value
    signal_bank = first.contents[10].value
    route_rows, aspects = _indication_records(route_bank, route)
    signal_rows, signal_aspects = _indication_records(signal_bank, nodes[0])
    release_group = route.contents[flags + 1].values[0]
    if any(counts[id(item)] != 1 for item in (route_bank, signal_bank, route_bank.contents[0].value,
           signal_bank.contents[0].value, release_group, *route_rows, *signal_rows)):
        raise ValueError("The Route or Signal shares a mutable aspect or release bank")

    before = {
        "route_name": args.route_name, "array_id": args.array_id, "end_ids": list(args.end_ids),
        "edge_ids": list(args.edge_ids), "start_signal_id": _id(first), "end_signal_id": None if last is None else _id(last),
        "signal_type": first.contents[8].values[0], "signal_role": first.contents[8].values[1],
        "show_type": first.contents[9].values[0], "route_aspects": aspects, "signal_aspects": signal_aspects,
        "end_signal_sight_m": None if last is None else last.contents[9].values[1],
        "release_time_s": route.contents[5].values[2],
        "release_group_end_ids": list(map(_id, path_functions.mutable_array(release_group))),
        "slow_zone_end_ids": _zone_fragment_ids(route, flags),
        "edges": [{"edge_id": _id(edge), "arrival_end_id": _id(arrival),
                   "arrival_at_end2": edge.contents[8].value is arrival, "length_m": edge.contents[9].values[1],
                   "gradient": float(edge.contents[9].values[3]), "track_type": edge.contents[9].values[0]}
                  for edge, arrival in zip(edges, nodes[1:], strict=True)],
    }
    if review_shared:
        expected = {(row.kind, row.name, row.array_id, row.start_id) for row in args.expected_shared_movements}
        actual = _shared_movements(root, route, by_id, nodes, edges, before, _expected(before, vendor, links))
        if len(expected) != len(args.expected_shared_movements) or actual != expected:
            raise ValueError(f"RWS shared movement identities differ from the review: {sorted(actual)[:12]!r}")

    route.contents[4].value = None
    route.contents[5].values[2] = 0
    route.contents[flags + 1].values[:] = [None, None, None]
    first.contents[8].values[:2] = [0, 0]
    first.contents[9].values[0] = 0
    first.contents[10].value = None
    if last is not None:
        last.contents[9].values[1] = 0
    for edge in edges:
        for slot in (0, 1, 3):
            edge.contents[9].values[slot] = 0
    return before, native_graph_fingerprint(root.contents[2].value)


def _track_type(info, fallback):
    for flag, track in ((32768, 5), (16384, 4), (8192, 3), (4096, 2)):
        if info >= flag:
            info -= flag
            fallback = track
    return fallback


def _ordered_native_aspects(show_type, codes):
    # OTSigIndList.fitIn: uses OTSigInd.bigger:, which compares speed first
    # and the code second for the two display families produced by RWS.
    if show_type == 2:
        speeds = {code: code * 10 if code else 1000 for code in codes}
    else:
        legacy_speeds = {1: 1000, 2: 40, 3: 60, 5: 90, 6: 40}
        speeds = {code: legacy_speeds.get(code, 0) for code in codes}
    return sorted(codes, key=lambda code: (speeds[code], code), reverse=True)


def _expected(before, vendor, links):
    state = {**before}
    aspects = _ordered_native_aspects(vendor["show_type"], vendor["aspect_codes"])
    state.update(signal_type=2 if before["signal_type"] in (2, 3) else 1,
                 signal_role=3 if vendor["route_spec"] == 0 else 2 if vendor["route_spec"] == 1 else 4,
                 show_type=vendor["show_type"], route_aspects=aspects, signal_aspects=aspects)
    if vendor["route_id"] >= 0:
        state.update(release_time_s=5, release_group_end_ids=state["end_ids"])
    else:
        state["release_group_end_ids"] = [state["end_ids"][0], state["end_ids"][-1]]
        if vendor["release_time_s"] >= 0:
            state["release_time_s"] = vendor["release_time_s"]
    # OTRWSRoute retains one-link marker indices but reports no zone to the merger.
    if 0 <= vendor["slow_start_index"] < vendor["slow_stop_index"]:
        state["slow_zone_end_ids"] = [state["end_ids"][vendor["slow_start_index"]],
                                      state["end_ids"][vendor["slow_stop_index"] + 1]]
    if state["end_signal_id"] is not None and vendor["sight_m"] > 0:
        state["end_signal_sight_m"] = vendor["sight_m"]
    state["edges"] = []
    for edge, link_id in zip(before["edges"], vendor["signed_link_ids"], strict=True):
        link = links[abs(link_id)]
        direction = 1 if (link_id > 0) == edge["arrival_at_end2"] else -1
        state["edges"].append({**edge, "length_m": link["length_m"],
                               "gradient": unpack("<f", pack("<f", link["gradient"] * direction))[0],
                               "track_type": _track_type(link["info"], edge["track_type"])})
    return state


def merge_native_rws_route(root, args):
    try:
        links, routes = _parse(_source(args))
        vendor = routes[args.rws_route_id]
        seed = _archive_path(args.seed_archive).read_bytes()
        if sha256(seed).hexdigest() != args.seed_sha256:
            raise ValueError("The worksheet differs from its expected SHA-256")
        vendor_ids = vendor["signed_link_ids"]
        if (len(args.edge_ids) + 1 != len(args.end_ids) or vendor_ids != args.expected_rws_link_ids
            or len(args.edge_ids) != len(vendor_ids) or len(set(map(abs, vendor_ids))) != len(vendor_ids)
            or vendor["route_spec"] < 0):
            raise ValueError("Review the native route role and one-to-one signed RWS Link to physical Edge order")
        before, protected = _worksheet(seed, args, vendor, links, review_shared=True)
        expected = _expected(before, vendor, links)
    except _RWS_ERRORS as exc:
        raise APIError("NATIVE_RWS_ROUTE_REJECTED", "Could not bind the RWS Route and its saved worksheet dependents.", str(exc)[:600]) from exc

    def mutate(_bridge, client, handle):
        clear = {key: value for key, value in vendor.items() if key not in ("show_type", "aspect_codes")}
        payload = [links[number] for number in dict.fromkeys(map(abs, vendor["signed_link_ids"]))]
        return client.call("merge_native_rws_route", {
            "doc_handle": handle, "route_name": args.route_name, "array_id": args.array_id,
            "end_ids": args.end_ids, "edge_ids": args.edge_ids, "rws_route": clear,
            "rws_links": payload, "source_sha256": args.rws_sha256,
        })

    def readback(archive, live):
        try:
            after, actual_protected = _worksheet(archive.read_bytes(), args, vendor, links, review_shared=False)
            if actual_protected != protected or after != expected or live.get("route") != expected:
                raise ValueError("Original execution, cold read or unaffected graph did not match the reviewed merge")
            _source(args)
            if (live.get("source_sha256") != args.rws_sha256 or live.get("rws_route_id") != args.rws_route_id
                or not live.get("native_merge_allowed") or not live.get("native_converted")):
                raise ValueError("RWS source or original selected merge receipt no longer matches")
        except _RWS_ERRORS as exc:
            raise APIError("NATIVE_RWS_READBACK_REJECTED", "The original RWS candidate did not match the planned result.", str(exc)[:600]) from exc
        return {
            "rws_sha256": args.rws_sha256, "rws_route_id": args.rws_route_id,
            "signed_rws_link_ids": args.expected_rws_link_ids, "before": before, "after": after,
            "expected_shared_movements": [row.model_dump() for row in args.expected_shared_movements],
            "original_rws_merge_verified": True, "other_graph_fields_preserved": True,
        }

    return _publish_native_archive(root, args, mutate, readback, open_without_images=False)


def tool_definitions(root):
    return [(
        "opentrack_inspect_native_rws", "Read and identify signed Route and Link rows in a SHA-bound RWS source.",
        InspectNativeRws, inspect_native_rws,
    ), (
        "opentrack_merge_native_rws_route", "Merge one precisely mapped RWS Route via the stock RWS controller in an authorized isolated original worksheet, then verify the archive and publish a fresh copy.",
        MergeNativeRwsRoute, lambda args: merge_native_rws_route(root, args), False, False,
    )]

