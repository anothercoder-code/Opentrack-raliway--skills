"""Independent saved worksheet readback for a privately pasted native Route group."""
from __future__ import annotations

from collections import Counter
import hashlib
from pathlib import Path
from struct import pack
from typing import Any

from .cold_verify import _import_writer


def _check(condition: bool, message: str) -> None:
    if not condition:
        raise ValueError(message)


def _graphic_id(graphic: Any) -> int:
    return graphic.contents[0].value


def _register_bank(holder: Any, owner: Any, banks: dict[int, Any], entries: dict[int, Any], reader) -> list[int]:
    if holder is None:
        return []
    _check(banks.setdefault(id(holder), owner) is owner, "A native aspect bank has two owners")
    rows, codes = reader(holder, owner)
    for row in rows:
        _check(entries.setdefault(id(row), owner) is owner, "A native aspect record has two owners")
    return codes


def _read_edges(nodes, by_id, factory) -> list[int]:
    edges = []
    for left, right in zip(nodes, nodes[1:]):
        mate = by_id.get(left.contents[8].value)
        factory.layout(mate, "OTEndModel", 7, factory.END, graphic=True)
        _check(mate.contents[8].value == _graphic_id(left), "A pasted directional End is no longer paired")
        choices = []
        for slot in (9, 10):
            edge = mate.contents[slot].value
            if edge is None:
                continue
            factory.layout(edge, "OTEdgeModel", 3, factory.EDGE, graphic=True)
            a, b = [edge.contents[index].value for index in (7, 8)]
            _check(by_id.get(_graphic_id(edge)) is edge, "A pasted physical Edge is outside the saved worksheet")
            if (a is mate and b is right) or (a is right and b is mate):
                _check(any(right.contents[index].value is edge for index in (9, 10)),
                       "A pasted physical Edge has no reciprocal incident End")
                if all(prior is not edge for prior in choices):
                    choices.append(edge)
        _check(len(choices) == 1, "A pasted Route has a disconnected or ambiguous Edge")
        edges.append(_graphic_id(choices[0]))
    return edges


def _coasting_value(record, writer) -> int:
    encodings = [group.encodings for group in record.contents]
    _check(encodings and encodings[0] == [b"*"] and len(encodings) == 2,
           "A saved Coasting flag is not an NSNumber archive")
    token = record.contents[0].value
    _check(isinstance(token, writer.CString) and token.token.data in
           tuple(bytes([code]) for code in b"cCsSiIlLB"), "A saved Coasting flag has a non-integer type")
    from opentrack_ai.current_archive.path_functions import hierarchy
    hierarchy(record, [("NSNumber", 0), ("NSValue", 0), ("NSObject", 0)])
    _check(encodings[1] == [token.token.data] and all(len(group.values) == 1 for group in record.contents),
           "A saved Coasting flag's declared encoding differs from its stored value")
    value = record.contents[1].value
    _check(value in (0, 1), "A saved Coasting flag is outside its original Boolean values")
    return int(value)


def _verify_categories(profiles, by_id, writer, factory, paths, indication_reader, banks, entries) -> list[int]:
    signals = []
    for profile in profiles:
        signal_id = profile["target_signal_id"]
        _check(signal_id not in signals, "A pasted category signal occurs twice in the receipt")
        signals.append(signal_id)
        signal = factory.layout(by_id[signal_id], "OTSignalModel", 11, factory.SIGNAL, graphic=True)
        end = factory.layout(signal.contents[7].value, "OTEndModel", 7, factory.END, graphic=True)
        _check(by_id.get(_graphic_id(end)) is end and end.contents[11].value is signal,
               "The pasted category signal has a different stored End owner")
        kind = {"performance_category": 50, "coasting": 49}[profile["type"]]
        _check(signal.contents[8].values[0] == kind, "The pasted category signal type differs")
        selected, other = (14, 15) if kind == 50 else (15, 14)
        holder = signal.contents[selected].value
        other_holder = signal.contents[other].value
        rows = paths.mutable_array(holder)
        _check(len(rows) == profile["stored_rows"] and rows and (other_holder is None or not paths.mutable_array(other_holder)),
               "The pasted auxiliary arrays differ in kind or count")
        for array in (holder, other_holder):
            if array is not None:
                _check(banks.setdefault(id(array), signal) is signal, "A pasted auxiliary array has a second owner")
        indication_holder = signal.contents[10].value
        codes = _register_bank(indication_holder, end, banks, entries, indication_reader)
        _check(codes in ([], [0]), "The pasted auxiliary signal indication changed")
        lower = signal.contents[9].values[3] if kind == 49 else 0
        upper = signal.contents[11].value if kind == 49 else 0
        if kind == 49:
            _check((lower, upper) == (profile["lower_speed_kmh"], profile["upper_speed_kmh"]),
                   "The pasted Coasting speed thresholds differ")
        show = signal.contents[9].values[0]
        fingerprint = hashlib.sha256()
        fingerprint.update(pack("<5I", *(word & 0xFFFFFFFF for word in (kind, len(rows), lower, upper, show))))
        fingerprint.update(pack("<fII", signal.contents[16].value, indication_holder is not None, len(codes)))
        for row in rows:
            if kind == 50:
                factory.layout(row, "OTDelayPerformance", 0, ["ff"])
                _check(id(row) not in entries, "A pasted Performance row is shared or repeated")
                entries[id(row)] = signal
                fingerprint.update(pack("<ff", *row.contents[0].values))
            else:
                fingerprint.update(pack("<I", _coasting_value(row, writer)))
        _check(fingerprint.hexdigest() == profile["profile_sha256"], "A pasted auxiliary signal profile differs")
    return signals


def _verify_overlap(route, route_nodes, review, by_id, writer, factory, paths, banks, entries, owned, *,
                    phase="target"):
    from opentrack_ai.current_archive.current_shunting_workflow import core
    from opentrack_ai.current_archive.signal_operating_fields import _indication_records

    _check((phase == "source" or review.get("original_lookup_verified") is True)
           and writer.string(route.contents[7].value) == review["name"]
           and route.contents[9].value == review[f"{phase}_anchor_end_id"],
           "The saved Route has a different Overlap name or direction anchor")
    owner = route_nodes[-1]
    start_id = _graphic_id(owner)
    _check(start_id == review[f"{phase}_start_id"] and route.contents[9].value in (-1, start_id),
           "The Overlap owner is not the Route's audited terminal")
    wrappers = factory.wrapper(owner.contents[16].value, "OTShuntingList")
    _check(len(wrappers) == 1, "The Overlap name has an ambiguous or missing automatic Shunting Path")
    path = paths.shape(wrappers[0], "OTPath")
    route_list = owner.contents[15].value
    route_count = len(factory.wrapper(route_list, "OTRouteList")) if route_list is not None else 0
    regular_paths = owner.contents[17].value
    _check(regular_paths is None or not factory.wrapper(regular_paths, "OTPathList"),
           "The Overlap owner has an unreviewed ordinary Path")
    array_id = review[f"{phase}_array_id"]
    _check(path.contents[2].values == [array_id, start_id]
           and (phase == "source" or array_id == route_count)
           and writer.string(path.contents[1].value) == review["name"],
           "Saved automatic Shunting Path identity differs")
    bodies, infos = paths.mutable_array(path.contents[0].value), paths.mutable_array(path.contents[4].value)
    _check(len(bodies) == len(infos) == 1, "Expected one Shunting body and its automatic saved reference")
    info = factory.layout(infos[0], "OTArrayInfo", 0, ["@", "ii"])
    body = bodies[0]
    paths.hierarchy(body, core.CHAIN)
    _check(["".join(encoding.decode("ascii") for encoding in group.encodings)
            for group in body.contents] == core.ENC, "Unknown saved native Shunting layout")
    _check(writer.string(body.contents[1].value) == writer.string(info.contents[0].value) == review["name"]
           and body.contents[2].values == info.contents[1].values == [-1, -1],
           "A saved Overlap body's identity or automatic reference was changed")
    values = body.contents[5].values
    _check(values[2:4] == [review["release_time_s"], review["reservation_time_s"]]
           and values[4:] == [-1, 0] and body.contents[6].values[0] == 0
           and not writer.string(body.contents[7].value) and body.contents[9].value == -1
           and body.contents[11].value == review["speed_kmh"],
           "Saved Overlap timing, speed, local status or recursive binding differs")
    nodes = paths.mutable_array(body.contents[0].value)
    _check(len(nodes) >= 2 and nodes[0] is owner, "Overlap geometry has a different starting End")
    preceding = {id(end) for end in route_nodes[:-1]}
    for end in nodes:
        factory.layout(end, "OTEndModel", 7, factory.END, graphic=True)
        _check(by_id.get(_graphic_id(end)) is end and id(end) not in preceding,
               "Overlap re-enters the Route or uses a nonlocal End")
    _check([_graphic_id(end) for end in nodes] == review[f"{phase}_end_ids"]
           and _read_edges(nodes, by_id, factory) == review[f"{phase}_edge_ids"],
           "Saved Overlap direction or physical track differs")
    _check(_register_bank(body.contents[4].value, body, banks, entries, _indication_records) == [0],
           "The original basic Overlap indication or its owner changed")
    owned.update({id(path): 1, id(body): 2, id(info): 1})
    return {"name": review["name"], "start_id": start_id, "array_id": path.contents[2].values[0]}


def _route_transfer_rows(receipt):
    grouped = "local_routes" in receipt
    rows = receipt["local_routes"] if grouped else [receipt["local_route"]]
    minimum = 1 if receipt.get("local_paths") else 2
    _check(isinstance(rows, list) and (minimum <= len(rows) <= 8 if grouped else len(rows) == 1),
           "Invalid closed Route transfer receipt")
    return rows


def _verify_ordinary_paths(reviews, movements, by_id, writer, factory, paths, incoming, *,
                           phase="target", owned=None, prior=()):
    _check(1 <= len(reviews) <= 8, "Unexpected number of pasted ordinary Paths")
    by_start = Counter(row[f"{phase}_start_id"] for row in reviews)
    seen, verified = set(), []
    route_counts = Counter(_graphic_id(nodes[0]) for _, nodes in movements)
    for row in reviews:
        start, array_id, ordinal = row[f"{phase}_start_id"], row[f"{phase}_array_id"], row["native_list_ordinal"]
        identity = (start, ordinal)
        _check((phase == "source" or row.get("original_expansion_verified") is True) and identity not in seen,
               "An ordinary Path has a duplicate identity or no native expansion proof")
        seen.add(identity)
        owner = factory.layout(by_id[start], "OTEndModel", 7, factory.END, graphic=True)
        wrappers = factory.wrapper(owner.contents[17].value, "OTPathList")
        _check(len(wrappers) == by_start[start] and 0 <= ordinal < len(wrappers),
               "The saved ordinary Path roster differs")
        path = paths.shape(wrappers[ordinal], "OTPath")
        _check(path.contents[2].values == [array_id, start]
               and (phase == "source" or array_id == route_counts[start] + ordinal)
               and writer.string(path.contents[1].value) == row["name"] and incoming[id(path)] == 1,
               "The saved ordinary Path name or allocated identity differs")
        first = paths.mutable_array(path.contents[0].value)
        infos = paths.mutable_array(path.contents[4].value)
        indices = row["route_indices"]
        _check(len(first) == 1 and len(infos) == len(indices) and 1 <= len(indices) <= len(movements)
               and len(set(indices)) == len(indices)
               and all(type(index) is int and 0 <= index < len(movements) for index in indices)
               and incoming[id(path.contents[4].value)] == 1,
               "The stock serialized Route pointer or ordered info roster differs")
        terminal = owner
        for position, (info, index) in enumerate(zip(infos, indices, strict=True)):
            route, nodes = movements[index]
            info = factory.layout(info, "OTArrayInfo", 0, ["@", "ii"])
            _check(nodes[0] is terminal and (position > 0 or first[0] is route)
                   and info.contents[1].values == route.contents[2].values
                   and writer.string(info.contents[0].value) == writer.string(route.contents[1].value)
                   and incoming[id(info)] == 1,
                   "The saved ordinary Path contains a foreign, aliased or broken Route reference")
            terminal = nodes[-1]
        if owned is not None:
            owned.add(id(path))
        verified.append({"name": row["name"], "start_id": start, "array_id": array_id, "route_indices": indices})
    roster = by_start + Counter(row["start_id"] for row in prior)
    observed = 0
    for model in by_id.values():
        if writer.kind(model) != "OTEndModel":
            continue
        factory.layout(model, "OTEndModel", 7, factory.END, graphic=True)
        container = model.contents[17].value
        if container is not None:
            count = len(factory.wrapper(container, "OTPathList"))
            _check(count == roster[_graphic_id(model)], "A saved ordinary Path has an unreviewed owner")
            observed += count
    _check(observed == len(reviews) + len(prior), "The saved ordinary Path roster is incomplete")
    return verified


def _verify_prior_target_paths(receipt, by_id, writer, factory, paths, incoming):
    if "prior_target_paths" not in receipt:
        return []
    prior = receipt["prior_target_paths"]
    _check(receipt.get("prior_target_path_objects_unchanged") is True
           and isinstance(prior, list) and len(prior) <= 32,
           "The old target Path roster lacks its native pointer stability proof")
    inserted = {graphic["target_graphic_id"] for graphic in receipt["graphics"]}
    identities = set()
    for row in prior:
        start, array_id, ordinal = row["start_id"], row["array_id"], row["native_list_ordinal"]
        identity = (start, ordinal)
        _check(start not in inserted and identity not in identities,
               "An old Path owner overlaps the pasted selection or another old Path")
        identities.add(identity)
        owner = factory.layout(by_id[start], "OTEndModel", 7, factory.END, graphic=True)
        old_paths = factory.wrapper(owner.contents[17].value, "OTPathList")
        _check(0 <= ordinal < len(old_paths), "An old target Path changed its native list order")
        path = paths.shape(old_paths[ordinal], "OTPath")
        _check(path.contents[2].values == [array_id, start]
               and writer.string(path.contents[1].value) == row["name"] and incoming[id(path)] == 1,
               "An old target Path changed its original name or identity")
        first = paths.mutable_array(path.contents[0].value)
        infos = paths.mutable_array(path.contents[4].value)
        route_rows = row["routes"]
        _check(len(first) == 1 and len(infos) == len(route_rows) and 1 <= len(route_rows) <= 8
               and incoming[id(path.contents[4].value)] == 1,
               "An old target Path changed its saved first Route or reference bank")
        next_end = owner
        for position, (route_row, info) in enumerate(zip(route_rows, infos, strict=True)):
            real_start = _graphic_id(next_end)
            route_id, route_order = route_row["array_id"], route_row["native_list_ordinal"]
            routes = factory.wrapper(next_end.contents[15].value, "OTRouteList")
            _check(real_start == route_row["start_id"] and real_start not in inserted
                   and 0 <= route_order < len(routes) <= 64,
                   "An old Path now starts at another End, Route slot or pasted object")
            ordered_ids = [paths.shape(route, "OTRoute").contents[2].values for route in routes]
            order_sha = hashlib.sha256(b"".join(pack("<ii", *identity) for identity in ordered_ids)).hexdigest()
            _check(order_sha == route_row["owner_route_order_sha256"],
                   "An old target Path's owner has a different Route ID roster or order")
            route = routes[route_order]
            info = factory.layout(info, "OTArrayInfo", 0, ["@", "ii"])
            _check(route.contents[2].values == info.contents[1].values == [route_id, real_start]
                   and writer.string(route.contents[1].value) == writer.string(info.contents[0].value) == route_row["name"]
                   and incoming[id(info)] == 1 and (position > 0 or first[0] is route)
                   and route.contents[5].values[4] == -1,
                   "An old Path changed its exact Route, saved reference, display name or local scope")
            ends = paths.mutable_array(route.contents[0].value)
            _check(len(ends) >= 2 and ends[0] is next_end, "An old Route no longer starts at its Path's expected End")
            for end in ends:
                factory.layout(end, "OTEndModel", 7, factory.END, graphic=True)
                ident = _graphic_id(end)
                _check(ident not in inserted and by_id.get(ident) is end,
                       "An old target Path now references a pasted or foreign End")
            _read_edges(ends, by_id, factory)
            next_end = ends[-1]
            _check(_graphic_id(next_end) == route_row["terminal_id"],
                   "An old target Path changed its ordered Route termini")
    return prior


def _verify_prior_target_itineraries(receipt, root, prior, by_id, writer, factory, paths, incoming):
    reviews = receipt["prior_target_itineraries"]
    _check(receipt.get("prior_target_catalog_objects_unchanged") is True
           and isinstance(reviews, list) and len(reviews) <= 32,
           "The old target Itinerary roster lacks its native pointer stability proof")
    for field in ("prior_target_inspector_dests", "prior_target_inspector_dest_infos"):
        roster = receipt[field]
        _check(len(set(roster)) == len(roster) and
               all(type(index) is int and 0 <= index < len(reviews) for index in roster),
               "The original Inspector cache includes a foreign or duplicate Itinerary")
    wrapper = root.contents[5].value
    if writer.kind(wrapper) == "OTMutableArray":
        factory.layout(wrapper, "OTMutableArray", 0, ["@"])
        rows = paths.mutable_array(wrapper.contents[0].value)
    else:
        rows = factory.wrapper(wrapper, "OTDestList")
    _check(len(rows) == len(reviews) and incoming[id(wrapper)] == incoming[id(wrapper.contents[0].value)] == 1,
           "The saved target Itinerary roster or document ownership differs")
    native_stem = receipt["prior_target_document_stem"]
    _check(not reviews or bool(native_stem), "The original saved target document stem is missing")
    for dest, review in zip(rows, reviews, strict=True):
        dest = paths.shape(dest, "OTDest")
        _check(dest.contents[2].values == [review["array_id"], review["array_start_id"]]
               and writer.string(dest.contents[1].value) == review["name"] and incoming[id(dest)] == 1,
               "An old target Itinerary name, allocated identity or list order changed")
        first = paths.mutable_array(dest.contents[0].value)
        refs = paths.mutable_array(dest.contents[4].value)
        indices = review["prior_path_indices"]
        _check(len(first) == 1 and len(refs) == len(indices) and 1 <= len(indices) <= 8
               and all(type(index) is int and 0 <= index < len(prior) for index in indices)
               and incoming[id(dest.contents[4].value)] == 1,
               "An old target Itinerary has a missing stock first Path or extended reference")
        next_id = review["first_end_id"]
        for position, (ref, index) in enumerate(zip(refs, indices, strict=True)):
            expected = prior[index]
            that_owner = factory.layout(by_id[next_id], "OTEndModel", 7, factory.END, graphic=True)
            bank = factory.wrapper(that_owner.contents[17].value, "OTPathList")
            saved_path = paths.shape(bank[expected["native_list_ordinal"]], "OTPath")
            paths.hierarchy(ref, [("OTArrayExtInfo", 0), ("OTArrayInfo", 0), ("NSObject", 0)])
            _check([b"".join(group.encodings) for group in ref.contents] == [b"@", b"ii", b"@"]
                   and all(len(group.encodings) == len(group.values) for group in ref.contents)
                   and incoming[id(ref)] == 1,
                   "An old target Itinerary's extended Path reference shape or owner changed")
            _check(expected["start_id"] == next_id
                   and ref.contents[1].values == saved_path.contents[2].values == [expected["array_id"], next_id]
                   and writer.string(ref.contents[0].value) == writer.string(saved_path.contents[1].value)
                   == expected["name"] and writer.string(ref.contents[2].value) == native_stem
                   and (position > 0 or first[0] is saved_path),
                   "An old target Itinerary's exact saved Path, document or resolution order changed")
            next_id = expected["routes"][-1]["terminal_id"]
        _check(next_id == review["last_end_id"], "An old target Itinerary has a different terminal direction End")
    return len(rows)


def verify_closed_route_paste_archive(archive_path: str | Path, paste_receipt: dict[str, Any]) -> dict[str, Any]:
    """Cold-read native Save As and compare exact pasted route/owner identities, graph and aspects."""
    writer = _import_writer()
    from opentrack_ai.current_archive import path_functions as paths, route_factory as factory
    from opentrack_ai.current_archive.graph_references import incoming_counts
    from opentrack_ai.current_archive.signal_operating_fields import _indication_records

    _check(paste_receipt.get("action") == "paste_closed" and paste_receipt.get("private_archive_consumed") is True,
           "Use the receipt from a successful private native Route paste")
    grouped = "local_routes" in paste_receipt
    receipts = _route_transfer_rows(paste_receipt)
    by_start = Counter(row["target_start_id"] for row in receipts)
    category_profiles = (paste_receipt if grouped else receipts[0]).get("category_signals", [])
    reviewed_signals = {profile["target_signal_id"] for profile in category_profiles}
    reviewed_signals.update(row["display"][f"target_{side}_signal_id"]
                            for row in receipts if "display" in row for side in ("start", "end"))
    identity = {(row["target_start_id"], row["target_array_id"]) for row in receipts}
    _check(len(identity) == len(receipts), "A pasted Route identity occurs twice in the receipt")
    path = Path(archive_path)
    raw = path.read_bytes()
    root, _ = writer.load_next_compatible(raw)
    _, by_id = factory.document(root)
    banks: dict[int, Any] = {}
    entries: dict[int, Any] = {}
    overlap_owners: dict[int, int] = {}
    results, movements = [], []
    for row in receipts:
        start_id, array_id = row["target_start_id"], row["target_array_id"]
        ordinal = row["native_list_ordinal"] if grouped else 0
        owner = factory.layout(by_id[start_id], "OTEndModel", 7, factory.END, graphic=True)
        routes = factory.wrapper(owner.contents[15].value, "OTRouteList")
        _check(len(routes) == by_start[start_id] and 0 <= ordinal < len(routes),
               "The saved starting End does not contain the exact pasted Route list")
        route = paths.shape(routes[ordinal], "OTRoute")
        _check(route.contents[2].values == [array_id, start_id] and array_id == ordinal
               and writer.string(route.contents[1].value) == row["name"], "Saved Route name, order or identity differs")
        _check(route.contents[5].values[4] == -1, "A pasted Route unexpectedly continues into another worksheet")
        if "overlap" not in row:
            _check(route.contents[9].value == -1 and not writer.string(route.contents[7].value),
                   "A pasted Route unexpectedly owns an Overlap")
        nodes = paths.mutable_array(route.contents[0].value)
        _check(len(nodes) >= 2 and nodes[0] is owner, "The native Route has a different origin")
        for node in nodes:
            factory.layout(node, "OTEndModel", 7, factory.END, graphic=True)
            _check(by_id.get(_graphic_id(node)) is node, "The Route contains an End outside the saved worksheet")
        groups_holder = route.contents[12].values[0]
        groups = [] if groups_holder is None else paths.mutable_array(groups_holder)
        _check(all(any(point is end for end in nodes) for point in groups), "A release group has a foreign End")
        _check([_graphic_id(node) for node in nodes] == row["target_end_ids"]
               and _read_edges(nodes, by_id, factory) == row["target_edge_ids"]
               and [_graphic_id(end) for end in groups] == row["target_release_end_ids"],
               "Saved Route Ends, physical Edges or ordered release groups differ")
        codes = _register_bank(route.contents[4].value, route, banks, entries, _indication_records)
        if grouped:
            for endpoint, signal_id in zip((nodes[0], nodes[-1]), row["target_terminal_signal_ids"], strict=True):
                attached = endpoint.contents[11].value
                if signal_id is None:
                    _check(attached is None, "A pasted Route terminal gained an unreviewed signal")
                    continue
                signal = factory.layout(by_id[signal_id], "OTSignalModel", 11, factory.SIGNAL, graphic=True)
                _check(attached is signal and signal.contents[7].value is endpoint,
                       "A pasted Route terminal no longer has the recorded shared or individual signal")
                if signal_id not in reviewed_signals:
                    _check(not _register_bank(signal.contents[10].value, endpoint, banks, entries, _indication_records),
                           "A pasted terminal signal has unreviewed display codes")
        display = row.get("display")
        if display is None:
            _check(not codes, "The saved Route has unreviewed indications")
        else:
            _check(codes == display["route_aspects"], "The saved Route indication order differs")
            for side, endpoint in (("start", nodes[0]), ("end", nodes[-1])):
                signal = factory.layout(by_id[display[f"target_{side}_signal_id"]],
                                        "OTSignalModel", 11, factory.SIGNAL, graphic=True)
                _check(endpoint.contents[11].value is signal and signal.contents[7].value is endpoint
                       and signal.contents[9].values[0] == display[f"{side}_show_type"],
                       "Saved terminal Signal or reciprocal End display binding differs")
                codes = _register_bank(signal.contents[10].value, endpoint, banks, entries, _indication_records)
                _check(codes == display[f"{side}_aspects"], "The saved terminal signal indication order differs")
        result = {"name": row["name"], "start_id": start_id, "array_id": array_id, "list_ordinal": ordinal}
        if "overlap" in row:
            result["overlap"] = _verify_overlap(route, nodes, row["overlap"], by_id, writer, factory, paths,
                                                banks, entries, overlap_owners)
        results.append(result)
        movements.append((route, nodes))
    category_signals = _verify_categories(category_profiles, by_id, writer, factory, paths,
                                          _indication_records, banks, entries)
    incoming = incoming_counts(root)
    _check(all(incoming[ident] == 1 for ident in banks.keys() | entries.keys()),
           "A saved pasted indication, auxiliary bank or mutable row has further owners")
    _check(all(incoming[ident] == count for ident, count in overlap_owners.items()),
           "A saved automatic Overlap Path, body or reference has further owners")
    result = {
        "archive_path": str(path),
        "archive_sha256": hashlib.sha256(raw).hexdigest(),
        "archive_cold_read_verified": True,
        "routes": results,
        "category_signal_ids": category_signals,
    }
    if "local_paths" in paste_receipt:
        prior = _verify_prior_target_paths(paste_receipt, by_id, writer, factory, paths, incoming)
        result["paths"] = _verify_ordinary_paths(paste_receipt["local_paths"], movements, by_id, writer,
                                                 factory, paths, incoming, prior=prior)
        if "prior_target_paths" in paste_receipt:
            result["prior_target_paths_cold_verified"] = len(prior)
        if "prior_target_itineraries" in paste_receipt:
            result["prior_target_itineraries_cold_verified"] = _verify_prior_target_itineraries(
                paste_receipt, root, prior, by_id, writer, factory, paths, incoming,
            )
    _check(path.read_bytes() == raw, "The original saved archive changed during independent readback")
    return result


def verify_closed_route_cut_archives(
    original_source: str | Path, cut_receipt: dict[str, Any], *,
    source_after: str | Path | None = None, paste_target: str | Path | None = None,
    paste_receipt: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Read the frozen source plus both new archives, or verify the stock no-removal branch."""
    writer = _import_writer()
    from opentrack_ai.current_archive import path_functions as paths, route_factory as factory
    from opentrack_ai.current_archive.graph_references import reference_inventory

    status = cut_receipt.get("status")
    _check(status in ("cut_verified", "no_removals_verified")
           and all(cut_receipt.get(key) is True for key in
                   ("original_cut_called", "clipboard_verified", "source_disk_unchanged",
                    "destination_and_course_catalogs_unchanged")),
           "Use a completed, verified native Cut receipt")
    cut = status == "cut_verified"
    outcome = "retired" if cut else "unchanged"
    rows = _route_transfer_rows(cut_receipt)
    ordinary_paths = cut_receipt.get("local_paths", [])
    reviewed_overlaps = {row["overlap"]["source_start_id"] for row in rows if "overlap" in row}
    _check(bool(ordinary_paths) != bool(reviewed_overlaps),
           "Use one verified ordinary Path or named Overlap Cut profile")
    if ordinary_paths:
        _check(cut_receipt.get(f"source_ordinary_paths_{outcome}") is True
               and len(ordinary_paths) == cut_receipt.get("source_ordinary_path_count"),
               "The native receipt has no verified ordinary Path roster")
    else:
        _check(cut_receipt.get(f"source_named_overlaps_{outcome}") is True
               and len(reviewed_overlaps) == cut_receipt.get("source_named_overlap_count"),
               "The native receipt has no verified set of named Overlap owners")

    original = Path(original_source).resolve(strict=True)
    raw = original.read_bytes()
    source_sha = hashlib.sha256(raw).hexdigest()
    _check(source_sha == cut_receipt.get("source_sha256"), "The original source differs from the Cut preflight")
    root, _ = writer.load_next_compatible(raw)
    baseline_models, baseline = factory.document(root)
    banks, entries, owned, routes, required_graphics = {}, {}, {}, set(), set()
    movements = []
    for row in rows:
        start_id, array_id = row["source_start_id"], row["source_array_id"]
        owner = factory.layout(baseline[start_id], "OTEndModel", 7, factory.END, graphic=True)
        choices = [paths.shape(item, "OTRoute") for item in factory.wrapper(owner.contents[15].value, "OTRouteList")]
        matches = [route for route in choices if route.contents[2].values == [array_id, start_id]]
        _check(len(matches) == 1 and writer.string(matches[0].contents[1].value) == row["name"]
               and id(matches[0]) not in routes,
               "An explicitly reviewed Route no longer exists uniquely in the frozen source")
        route = matches[0]
        routes.add(id(route))
        nodes = paths.mutable_array(route.contents[0].value)
        _check(len(nodes) >= 2 and nodes[0] is owner, "The original Route has a different start End")
        for end in nodes:
            factory.layout(end, "OTEndModel", 7, factory.END, graphic=True)
            _check(baseline.get(_graphic_id(end)) is end, "A reviewed Route has a foreign End")
        _check([_graphic_id(end) for end in nodes] == row["source_end_ids"]
               and _read_edges(nodes, baseline, factory) == row["source_edge_ids"],
               "The original Route's directed Ends and Edges differ from the native receipt")
        required_graphics.update(row["source_end_ids"] + row["source_edge_ids"])
        movements.append((route, nodes))
        if "overlap" in row:
            overlap = row["overlap"]
            _verify_overlap(route, nodes, overlap, baseline, writer, factory, paths, banks, entries, owned,
                            phase="source")
            required_graphics.update(overlap["source_end_ids"] + overlap["source_edge_ids"])
        else:
            _check(route.contents[9].value == -1 and not writer.string(route.contents[7].value),
                   "The original Route has a further Overlap")

    objects, incoming = reference_inventory(root)
    movement_classes = {"OTRoute", "OTShunting", "OTPath"}
    source_paths, ordinary_objects = [], set()
    if ordinary_paths:
        source_paths = _verify_ordinary_paths(ordinary_paths, movements, baseline, writer, factory, paths,
                                             incoming, phase="source", owned=ordinary_objects)
    expected_movements = routes | owned.keys() | ordinary_objects
    _check(all(id(item) in expected_movements for item in objects if writer.kind(item) in movement_classes)
           and all(incoming[ident] == count for ident, count in owned.items())
           and all(incoming[ident] == 1 for ident in banks.keys() | entries.keys()),
           "The frozen source has another movement or a shared automatic Overlap object")
    result = {"status": status, "original_source_sha256": source_sha}
    if ordinary_paths:
        result["original_paths"] = source_paths
    else:
        result["source_named_overlap_owner_ids"] = sorted(reviewed_overlaps)
    if not cut:
        _check(source_after is None and paste_target is None and paste_receipt is None
               and cut_receipt.get("source_selection_unchanged") is True,
               "The stock no-removal branch verifies only the preserved original source")
        _check(original.read_bytes() == raw, "The original source changed during independent readback")
        return {**result, "source_no_removals_verified": True}

    _check(source_after is not None and paste_target is not None and paste_receipt is not None,
           "Provide the two fresh original Save As archives and the native Paste receipt")
    after = Path(source_after).resolve(strict=True)
    target = Path(paste_target).resolve(strict=True)
    _check(len({original, after, target}) == 3, "Use three separate worksheet files")
    _check(paste_receipt.get("action") == "paste_closed"
           and paste_receipt.get("clipboard_sha256") == cut_receipt["clipboard_sha256"],
           "The target Paste did not use this Cut's private archive")

    removed = cut_receipt["removed_graphic_ids"]
    safety = cut_receipt["removed_safety_element_ids"]
    deleted = set(removed) | set(safety)
    _check(len(deleted) == len(removed) + len(safety) and required_graphics <= set(removed)
           and deleted <= baseline.keys()
           and all(writer.kind(baseline[ident]) == "OTElement" for ident in safety)
           and all(writer.kind(baseline[ident]) != "OTElement" for ident in removed),
           "The native removal roster does not account for the original Route, Overlap or Safety Elements")

    after_raw = after.read_bytes()
    after_root, _ = writer.load_next_compatible(after_raw)
    kept, _ = factory.document(after_root)
    expected_kept = [(_graphic_id(item), writer.kind(item)) for item in baseline_models if _graphic_id(item) not in deleted]
    _check([(_graphic_id(item), writer.kind(item)) for item in kept] == expected_kept,
           "The saved source has a different ordered survivor roster")
    graphic_classes = {writer.kind(item) for item in baseline_models}
    after_objects, _ = reference_inventory(after_root)
    _check(all(writer.kind(item) not in movement_classes and
               (writer.kind(item) not in graphic_classes or _graphic_id(item) not in deleted)
               for item in after_objects),
           "The saved source still reaches a retired movement or graphic")

    pasted_graphics = paste_receipt["graphics"]
    moved = {row["source_graphic_id"]: row["target_graphic_id"] for row in pasted_graphics}
    _check(len(moved) == len(pasted_graphics) == len(removed)
           and len(set(moved.values())) == len(moved) and set(moved) == set(removed),
           "The private paste does not account for the complete original Cut selection")
    for source_row, target_row in zip(rows, _route_transfer_rows(paste_receipt), strict=True):
        _check(all(source_row[key] == target_row[key] for key in ("name", "source_start_id", "source_array_id"))
               and all(source_row[f"source_{field}"] == target_row[f"source_{field}"]
                       and [moved[graphic] for graphic in source_row[f"source_{field}"]]
                       == target_row[f"target_{field}"] for field in ("end_ids", "edge_ids", "release_end_ids")),
               "The pasted Route's source identity or graphic mapping differs from the Cut")
        source_overlap, target_overlap = source_row.get("overlap"), target_row.get("overlap")
        _check((source_overlap is None) == (target_overlap is None), "The pasted Route has a different Overlap closure")
        if source_overlap is None:
            continue
        _check(all(target_overlap[key] == value for key, value in source_overlap.items())
               and all([moved[graphic] for graphic in source_overlap[f"source_{field}"]]
                       == target_overlap[f"target_{field}"] for field in ("end_ids", "edge_ids"))
               and target_overlap["target_anchor_end_id"] == (
                   -1 if source_overlap["source_anchor_end_id"] == -1
                   else moved[source_overlap["source_anchor_end_id"]]),
               "The pasted Overlap's source identity, graphic mapping or anchor mode differs from the Cut")
    if ordinary_paths:
        for original_path, pasted_path in zip(ordinary_paths, paste_receipt["local_paths"], strict=True):
            _check(all(pasted_path[key] == value for key, value in original_path.items())
                   and pasted_path["target_start_id"] == moved[original_path["source_start_id"]],
                   "The pasted ordinary Path does not match the Cut's source identity or Route order")
    target_result = verify_closed_route_paste_archive(target, paste_receipt)
    _check(original.read_bytes() == raw and after.read_bytes() == after_raw,
           "A source file changed during independent readback")
    return {
        **result,
        "source_retirement_cold_verified": True,
        "source_after_sha256": hashlib.sha256(after_raw).hexdigest(),
        "target": target_result,
    }


def verify_closed_overlap_cut_archives(
    original_source: str | Path, cut_receipt: dict[str, Any], *,
    source_after: str | Path | None = None, paste_target: str | Path | None = None,
    paste_receipt: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Independently verify the existing named Overlap Cut profile."""
    _check(not cut_receipt.get("local_paths"), "Use verify_closed_route_cut_archives for ordinary Paths")
    return verify_closed_route_cut_archives(
        original_source, cut_receipt, source_after=source_after, paste_target=paste_target,
        paste_receipt=paste_receipt,
    )
