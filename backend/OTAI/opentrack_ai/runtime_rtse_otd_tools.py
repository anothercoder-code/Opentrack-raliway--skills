"""Cold read stock static RTSE/OTD network XML against SHA-bound original worksheets."""

from collections import Counter
from math import copysign, isfinite
from pathlib import Path
import re
from typing import Annotated, Literal
from xml.etree import ElementTree as ET

from pydantic import BaseModel, ConfigDict, Field

from .current_archive import native_monitoring, path_functions, route_factory, writer
from .current_archive.course_factories import dictionary
from .current_archive.current_shunting_workflow.inventory import end_layout
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.zero_operations.station_binding import MODEL
from .errors import APIError
from .runtime_otml_tools import FILE_PATH, SHA, NativeOtMlWorksheet, _bound_bytes, _require, _saved_connectors
from .runtime_throat_tools import _archive_path


SECTIONS = ("vertices", "edges", "infraParts", "itineraries", "paths", "routes")
END_KINDS = ("OTEndModel", "OTStationEndModel")
DISTANT_TYPES = {2, 3, 25, 26, 27}
DECLARATION = b'<?xml version="1.0" encoding="ISO-8859-1"?>\n'
INT = re.compile(r"-?(?:0|[1-9][0-9]{0,9})")


class VerifyNativeRtseOtd(BaseModel):
    model_config = ConfigDict(extra="forbid")
    format: Literal["rtse", "otd"]
    source_path: FILE_PATH
    source_sha256: SHA
    target_path: FILE_PATH
    documents: Annotated[list[NativeOtMlWorksheet], Field(min_length=1, max_length=64)] | None = None
    xml_sha256: SHA
    train_categories: Annotated[
        list[Annotated[str, Field(min_length=1, max_length=95)]], Field(min_length=1, max_length=100)
    ]


def _xml_path(value, mode):
    path = Path(value)
    _require(path.is_absolute() and len(path.drive) == 2 and path.drive[1] == ":"
             and ".." not in path.parts and ":" not in value[2:] and path.name == mode + ".xml",
             "Use the reserved absolute local rtse.xml or otd.xml path")
    return path


def _attrs(item, keys):
    _require(set(item.attrib) == set(keys), f"Unexpected native {item.tag} attributes")
    return item.attrib


def _clean(item):
    _require(not (item.text or "").strip() and not (item.tail or "").strip(),
             f"Unexpected embedded text under {item.tag}")


def _members(parent, tags):
    _clean(parent)
    children = list(parent)
    _require(all(child.tag in tags for child in children), f"Unexpected native {parent.tag} child")
    return children


def _family(parent, tags):
    _attrs(parent, ())
    children = _members(parent, tags)
    result = {}
    for child in children:
        ident = child.get("id")
        _require(ident and ident not in result, f"Missing or duplicate ID in {parent.tag}")
        result[ident] = child
    return result


def _leaf(item, keys):
    _require(not len(item), f"Unexpected nested objects in {item.tag}")
    _clean(item)
    return _attrs(item, keys)


def _ordered_refs(parent, tag):
    _attrs(parent, ())
    return tuple(_leaf(child, ("refID",))["refID"] for child in _members(parent, (tag,)))


def _integer(value):
    _require(INT.fullmatch(value) is not None, "A stock integer attribute is required")
    result = int(value)
    _require(-2147483648 <= result <= 2147483647, "Integer attribute exceeds native signed range")
    return result


def _source_connector_partners(graphs, allow_connectors):
    worksheet_connectors = {name: _saved_connectors(models) for name, (models, _) in graphs.items()}
    partners = {}
    for name, rows in worksheet_connectors.items():
        _require(allow_connectors or not rows, "The compact single-worksheet form excludes Connector graphics")
        local = graphs[name][1]
        for ident, (remote_name, remote_id, internal) in rows.items():
            remote = worksheet_connectors.get(remote_name)
            _require(ident >= 0 and remote_id >= 0 and remote is not None
                     and (name, ident) != (remote_name, remote_id)
                     and internal == (name == remote_name)
                     and remote.get(remote_id) == (name, ident, internal),
                     f"Unresolved or nonreciprocal Connector {name}-{ident}")
            connector = local[ident]
            local_half = local.get(connector.contents[8].value)
            other = graphs[remote_name][1]
            remote_half_id = other[remote_id].contents[8].value
            _require(connector.contents[20].value == 1
                     and all(connector.contents[slot].value is None for slot in (9, 10, 11, 12))
                     and writer.kind(local_half) == "OTEndModel"
                     and local_half.contents[8].value == ident and local_half.contents[20].value == 1,
                     f"Connector {name}-{ident} needs a nonstation, untracked stub and reciprocal ordinary End")
            key = (name, local_half.contents[0].value)
            _require(key not in partners, f"Two Connector graphics share ordinary End {key}")
            partners[key] = (remote_name, remote_half_id)
    _require(all(partners.get(other) == here for here, other in partners.items()),
             "The original Connector bridge would not give reciprocal ordinary partner references")
    return partners


def _source_geometry(name, graphs, partners):
    models, by_id = graphs[name]

    def identity(obj, document=name):
        ident = obj.contents[0].value
        _require(obj is graphs[document][1].get(ident) and ident >= 0,
                 "Source object points outside the bound worksheet")
        return f"{document}-{ident}"

    def actual_related(obj):
        key = (name, obj.contents[0].value)
        if key in partners:
            document, ident = partners[key]
            return document, graphs[document][1][ident]
        return name, by_id.get(obj.contents[8].value)

    vertices, edges, instruments = {}, {}, {}
    ends = [obj for obj in models if writer.kind(obj) in END_KINDS]
    for obj in ends:
        end_layout(obj)
    for obj in ends:
        document, related = actual_related(obj)
        _require(related is not obj and writer.kind(related) in END_KINDS and
                 ((name, obj.contents[0].value) in partners or related.contents[8].value == obj.contents[0].value),
                 "Source End has no exact reciprocal partner")
        ident = identity(obj)
        props = {"id": ident, "partnerRef": identity(related, document)}
        station = obj.contents[12].value
        if writer.kind(obj) == "OTStationEndModel" or obj.contents[20].value != 1:
            if station is not None:
                route_factory.layout(station, "OTStationModel", 1, MODEL, graphic=True)
                identity(station)
            props["station"] = writer.string(station.contents[7].value) if station is not None else ""
            props["track"] = writer.string(obj.contents[18].value) or writer.string(related.contents[18].value)
            tag = "stationVertex"
        else:
            tag = "vertex"
        vertices[ident] = (tag, props)
    for obj in models:
        if writer.kind(obj) == "OTEdgeModel":
            route_factory.layout(obj, "OTEdgeModel", 3, route_factory.EDGE, graphic=True)
            ends_on_edge = tuple(obj.contents[slot].value for slot in (7, 8))
            distance, radius, grade = obj.contents[9].values[1:4]
            _require(0 < distance <= 2147483647 and isfinite(radius) and isfinite(grade),
                     "Source Edge has unsupported length, radius or gradient")
            ident = identity(obj)
            station_ends = tuple(map(identity, ends_on_edge))
            _require(station_ends[0] != station_ends[1] and all(key in vertices for key in station_ends),
                     "Source Edge endpoints need distinct local End IDs")
            speeds = {}
            for key, speed in dictionary(obj.contents[16].value).items():
                _require(writer.kind(speed) == "OTSpeed" and len(speed.contents) == 4,
                         "Unsupported saved Edge speed row")
                speeds[key] = (speed.contents[1].value, speed.contents[2].value)
            distant = []
            for index, end in enumerate(ends_on_edge):
                document, related = actual_related(end)
                signal = related.contents[11].value
                if signal is not None:
                    route_factory.layout(signal, "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
                    identity(signal, document)
                    _require(signal.contents[7].value is related, "Source distant signal owner mismatch")
                    if signal.contents[8].values[0] in DISTANT_TYPES:
                        distant.append((0 if index == 0 else distance, index == 0, signal.contents[9].values[1]))
            edges[ident] = (station_ends, distance, float(grade), float(radius), speeds, tuple(distant))
        elif writer.kind(obj) == "OTMeasuringModel":
            native_monitoring.instrument_shape(obj)
            refs = tuple(map(identity, path_functions.mutable_array(obj.contents[12].value)))
            if refs:
                label = writer.string(obj.contents[11].value)
                instruments[identity(obj)] = (label, refs)
    _require(vertices and edges, "Each worksheet must contain ordinary vertices and physical Edges")
    return ends, vertices, edges, instruments


def _saved_destinations(root):
    destinations = route_factory.layout(root.contents[5].value, "OTMutableArray", 0, ["@"])
    return path_functions.mutable_array(destinations.contents[0].value)


def _has_cross_movements(name, root, models):
    for end in models:
        kind = writer.kind(end)
        if kind not in (*END_KINDS, "OTConnModel"):
            continue
        route_list = end.contents[15].value
        if route_list is None and kind == "OTConnModel":
            continue
        routes = route_factory.wrapper(route_list, "OTRouteList")
        if kind == "OTConnModel" and routes:
            return True
        for route in routes:
            path_functions.shape(route, "OTRoute")
            if route.contents[5].values[4] != -1:
                return True
    return any(row["document"] != name for dest in _saved_destinations(root)
               for row in path_functions.info(dest)["saved_references"])


def _source_project_movements(rows, source_bytes, vertices, edges):
    project = EditableItineraryProject(
        source_bytes,
        document_paths={path.stem: path.as_posix() for path, _ in rows},
        expected_hashes={path.stem: digest for path, digest in rows},
        complete_document_set=True,
        allow_canonical_internal_connectors=True,
    )
    route_objects = {id(route): route for route in project.routes}
    continuation = {entry["fragment_object"]: entry for entry in project.continuations}

    def vertex_ref(key):
        document, ident = key
        return f"{document}-{ident}"

    def signature(document, row):
        return row["name"], vertex_ref((document, row["start_id"]))

    def path_ref(document, row):
        name, start = signature(document, row)
        return f"{start}-{name}"

    def edge_refs(nodes):
        return tuple(vertex_ref(project.edge_between(a, b)) for a, b in zip(nodes, nodes[1:]))

    fragments = {
        signature(entry["source_document"], entry["route"]): route_objects[marker]
        for marker, entry in continuation.items()
    }
    itineraries, paths, routes = {}, {}, {}
    protection = {}
    cross = {"routes": [], "paths": [], "itineraries": []}
    route_lengths = {}
    for route in project.routes:
        if id(route) in continuation:
            continue
        owner = project.owners[id(route)]
        info = path_functions.info(route)
        key = signature(owner[0], info)
        nodes = project.route_view(route)
        refs = tuple(map(vertex_ref, nodes))
        tracks = edge_refs(nodes)
        length = sum(edges[track][1] for track in tracks)
        _require(key not in routes and all(ref in vertices for ref in refs)
                 and 0 < length <= 2147483647, "Invalid continued Route ID, vertices or native integer length")
        routes[key] = (refs, info["array_id"])
        route_lengths[key] = length

        fragment = fragments.get(key)
        group_starts = path_functions.mutable_array(route.contents[12].values[0])
        if fragment is not None:
            _require(nodes[0][0] != nodes[-1][0], "A saved Route continuation must reach its other worksheet")
            group_starts = [*group_starts, *path_functions.mutable_array(fragment.contents[12].values[0])]
            cross["routes"].append({"name": info["name"], "start_ref": key[1], "array_id": info["array_id"],
                                    "end_ref": refs[-1], "vertex_refs": refs,
                                    "physical_edge_refs": tracks, "length_m": length})
        groups = tuple(vertex_ref(project.key(end)) for end in group_starts)
        # Native suppresses the complete parts section for one group at the first End.
        release = None if groups == (refs[0],) else groups
        name = path_functions.string(route.contents[7].value)
        overlap = None
        if name:
            anchor = route.contents[9].value
            terminal = nodes[-1]
            start = terminal if anchor == -1 else (terminal[0], anchor)
            overlap = edge_refs(project.shunting_movements[start, name])
        protection[key] = (release, overlap)

    for path in project.paths_objects:
        document, _ = project.owners[id(path)]
        info = path_functions.info(path)
        ident = path_ref(document, info)
        nodes, route_rows = project.path_view(path)
        ordered = tuple(signature(route_doc, row) for route_doc, row in route_rows)
        length = sum(route_lengths[key] for key in ordered)
        _require(ident not in paths and 0 < length <= 2147483647,
                 "Duplicate Path ID or a Path excluded by the native length check")
        paths[ident] = (info["name"], ordered)
        if any(name != document for name, _ in nodes):
            cross["paths"].append({"id": ident, "end_ref": vertex_ref(nodes[-1]), "length_m": length})

    for dest in project.dests:
        info = path_functions.info(dest)
        nodes, path_rows = project.dest_view(dest)
        document, start = nodes[0]
        ident = f"{vertex_ref((document, start))}-{info['name']}"
        _require(info["name"] and ident not in itineraries, "Duplicate or unnamed native Itinerary")
        _require(all(row.get("kind") != "shunting" for _, row in path_rows),
                 "An automatic Shunting Path is outside the stock Path collection")
        ordered = tuple(path_ref(path_doc, row) for path_doc, row in path_rows)
        _require(all(ref in paths for ref in ordered), "Itinerary refers to a Path outside the exported collection")
        itineraries[ident] = (info["name"], ordered)
        if any(name != document for name, _ in nodes):
            cross["itineraries"].append({"id": ident, "ordered_path_refs": ordered,
                                         "end_ref": vertex_ref(nodes[-1])})
    return (itineraries, paths, routes), protection, cross


def _source_movements(root, ends, name, vertices, edges):
    end_ids = {id(end): f"{name}-{end.contents[0].value}" for end in ends}
    physical = Counter(frozenset(spec[0]) for spec in edges.values())

    def source_key(info):
        return info["name"], info["array_id"], info["start_id"]

    def owner_items(slot, kind):
        result = {}
        for end in ends:
            for obj in route_factory.wrapper(end.contents[slot].value, kind):
                info = path_functions.info(obj)
                key = source_key(info)
                _require(key not in result and info["name"] and info["start_id"] == end.contents[0].value,
                         f"Duplicate or mismatched saved {kind} owner")
                result[key] = (obj, info)
        return result

    # An XML route can use the native name or its native worksheet-start-name ID.
    route_items = owner_items(15, "OTRouteList")
    routes_by_identity = {}
    routes = {}
    for key, (obj, info) in route_items.items():
        _require(obj.contents[5].values[4] == -1, "A continued Route requires the complete ordered worksheet manifest")
        nodes = tuple(end_ids[id(node)] for node in path_functions.mutable_array(obj.contents[0].value))
        signature = (info["name"], f"{name}-{info['start_id']}")
        _require(len(nodes) >= 2 and nodes[0] == signature[1] and signature not in routes
                 and all(physical[frozenset((vertices[first][1]["partnerRef"], second))] == 1
                         for first, second in zip(nodes, nodes[1:])),
                 "Ambiguous or disconnected saved Route sequence")
        routes_by_identity[key] = signature
        routes[signature] = (nodes, info["array_id"])

    path_items = owner_items(17, "OTPathList")
    paths_by_identity = {}
    paths = {}
    for key, (obj, info) in path_items.items():
        saved = tuple(map(source_key, info["saved_references"]))
        refs = tuple(routes_by_identity[route_key] for route_key in saved)
        ident = f"{name}-{info['start_id']}-{info['name']}"
        _require(refs and refs[0][1] == f"{name}-{info['start_id']}" and ident not in paths
                 and info["persisted_object_count"] == 1
                 and path_functions.mutable_array(obj.contents[0].value)[0] is route_items[saved[0]][0]
                 and all(routes[first][0][-1] == routes[second][0][0] for first, second in zip(refs, refs[1:])),
                 "Saved Path must be a nonempty local Route chain")
        paths_by_identity[key] = ident
        paths[ident] = (info["name"], refs)

    itineraries = {}
    for obj in _saved_destinations(root):
        info = path_functions.info(obj)
        rows = info["saved_references"]
        _require(rows and info["name"] and info["persisted_object_count"] == 1
                 and all(row["document"] == name for row in rows), "Saved Itinerary requires local Path references")
        refs = tuple(paths_by_identity[source_key(row)] for row in rows)
        ident = f"{name}-{rows[0]['start_id']}-{info['name']}"
        _require(ident not in itineraries
                 and path_functions.mutable_array(obj.contents[0].value)[0] is path_items[source_key(rows[0])][0]
                 and all(routes[paths[first][1][-1]][0][-1] == routes[paths[second][1][0]][0][0]
                         for first, second in zip(refs, refs[1:])), "Duplicate or disconnected local Itinerary")
        itineraries[ident] = (info["name"], refs)
    return itineraries, paths, routes


def _xml_root(data, mode):
    data = data.replace(b"\r\n", b"\n")
    prefix = DECLARATION + f'<!DOCTYPE {mode} SYSTEM "{mode}.dtd">\n'.encode("ascii")
    _require(data.startswith(prefix), "The native XML declaration, DOCTYPE or format changed")
    body = data[len(prefix):]
    _require(b"<!" not in body and b"<?" not in body, "Unexpected XML declarations or entities")
    root = ET.fromstring(DECLARATION + body)
    _require(root.tag == mode and [item.tag for item in root] == list(SECTIONS), "Unexpected native network sections")
    _attrs(root, ())
    _clean(root)
    return root


def _check_edge(item, spec):
    ends, length, grade, radius, speed_table, distant = spec
    attrs = _attrs(item, ("id", "startRef", "endRef", "length"))
    _require((attrs["startRef"], attrs["endRef"]) == ends and _integer(attrs["length"]) == length,
             "Native Edge endpoint, orientation or length does not match the source")
    children = list(item)
    _clean(item)
    _require([child.tag for child in children] in
             (["gradients", "curves", "maxSpeeds"], ["gradients", "curves", "maxSpeeds", "distantSignals"]),
             "Unexpected Edge export sections")
    gradients, curves, speeds = children[:3]
    for heading in children:
        _attrs(heading, ())
    (gradient,) = _members(gradients, ("gradient",))
    attrs = _leaf(gradient, ("pos", "value"))
    level = attrs["value"]
    _require(attrs["pos"] == "0" and re.fullmatch(r"-?[0-9]+\.[0-9]{3}", level)
             and abs(float(level) - grade) <= 0.000501, "Native Edge gradient differs from source")
    (curve,) = _members(curves, ("curve",))
    attrs = _leaf(curve, ("pos", "radius"))
    expected_radius = "INF" if not radius else str(int(copysign(abs(radius) + 0.5, radius)))
    _require(attrs == {"pos": "0", "radius": expected_radius}, "Native Edge radius differs from source")

    limits = [_leaf(row, ("pos", "dir", "trainCategory", "value")) for row in _members(speeds, ("maxSpeed",))]
    _require(0 < len(limits) <= 200 and len(limits) % 2 == 0, "Each native speed category needs two directions")
    names = []
    for index in range(len(limits) // 2):
        forward, reverse = limits[2 * index:2 * index + 2]
        category = forward["trainCategory"]
        _require(category and category == reverse["trainCategory"] and forward["dir"] == "true"
                 and reverse["dir"] == "false" and forward["pos"] == "0" and _integer(reverse["pos"]) == length
                 and (_integer(forward["value"]), _integer(reverse["value"])) == speed_table.get(str(index)),
                 "Native speed category, direction or value does not match the saved Edge")
        names.append(category)
    _require(len(set(names)) == len(names), "Repeated native train category")
    distances = []
    if len(children) == 4:
        for row in _members(children[3], ("distantSignal",)):
            attrs = _leaf(row, ("pos", "dir", "viewPoint"))
            _require(attrs["dir"] in ("true", "false"), "Unexpected distant signal direction")
            distances.append((_integer(attrs["pos"]), attrs["dir"] == "true", _integer(attrs["viewPoint"])))
    _require(tuple(distances) == distant, "Native distant signals differ from the source")
    return tuple(names)


def _check_operations(parts, exported, expected, vertices, edges, mode, protection):
    expected_itineraries, expected_paths, expected_routes = expected
    routes, paths, itineraries = (exported[key] for key in ("routes", "paths", "itineraries"))
    route_ids = {}
    matched, id_styles = set(), set()
    for ident, route in routes.items():
        attrs = _attrs(route, ("id", "name"))
        children = list(route)
        _clean(route)
        tags = [child.tag for child in children]
        _require(tags in (["vertices"], ["vertices", "parts"], ["vertices", "overlap"], ["vertices", "parts", "overlap"]),
                 "Unexpected native Route sections")
        refs = _ordered_refs(children[0], "vertex")
        key = (attrs["name"], refs[0] if refs else "")
        _require(key in expected_routes and key not in matched and refs == expected_routes[key][0]
                 and ident in (key[0], f"{key[1]}-{key[0]}"), "Native route ID, name or vertex sequence is mismatched")
        route_ids[ident] = key
        matched.add(key)
        id_styles.add(ident == key[0])
        release, overlap = None, None
        for section in children[1:]:
            if section.tag == "parts":
                refs = []
                for index, part in enumerate(_members(section, ("part",))):
                    payload = _leaf(part, ("id", "endRef"))
                    _require(payload["endRef"] in vertices and payload["id"] == f"{key[1]}-{key[0]}-{index}",
                             "Invalid native route part ID or End reference")
                    refs.append(payload["endRef"])
                release = tuple(refs)
                _attrs(section, ())
            else:
                overlap = _ordered_refs(section, "edge")
                _require(all(ref in edges for ref in overlap), "Unknown native overlap Edge")
        if key in protection:
            _require((release, overlap) == protection[key],
                     "Native release groups or ordered Overlap Edges differ from the bound Route")
    _require(matched == expected_routes.keys() and (not protection or len(id_styles) <= 1),
             "Native Route collection incomplete or route IDs use inconsistent original preferences")
    _require(paths.keys() == expected_paths.keys() and itineraries.keys() == expected_itineraries.keys(),
             "Native Path or Itinerary identities differ from the saved worksheet")
    for ident, (label, refs) in expected_paths.items():
        item = paths[ident]
        _require(_attrs(item, ("id", "name"))["name"] == label and tuple(
            route_ids[_leaf(row, ("refID",))["refID"]] for row in _members(item, ("route",))) == refs,
            "Native Path name or ordered Route references differ from the source")
    for ident, (label, refs) in expected_itineraries.items():
        item = itineraries[ident]
        _require(_attrs(item, ("id", "name"))["name"] == label and tuple(
            _leaf(row, ("refID",))["refID"] for row in _members(item, ("path",))) == refs,
            "Native Itinerary name or ordered Path references differ from the source")

    used_parts = set()
    for ident, item in exported["infraParts"].items():
        attrs = _attrs(item, ("id", "name"))
        refs = tuple(_leaf(row, ("refID",))["refID"] for row in _members(item, ("edge",)))
        hits = [key for key, value in parts.items() if value == (attrs["name"], refs)
                and (ident == key or mode == "rtse" and ident == value[0])]
        _require(len(hits) == 1 and hits[0] not in used_parts and all(ref in edges for ref in refs),
                 "Unexpected or ambiguous native InfraPart and Edge references")
        used_parts.add(hits[0])
    _require(used_parts == parts.keys(), "Native InfraPart collection is incomplete")
    return {ident: {"name": key[0], "start_ref": key[1], "array_id": expected_routes[key][1]}
            for ident, key in route_ids.items()}


def _source_network(args, source):
    rows = [(source, args.source_sha256)]
    if args.documents is not None:
        rows = [(_archive_path(row.source_path), row.source_sha256) for row in args.documents]
        handles = [row.doc_handle for row in args.documents if row.doc_handle is not None]
        _require(len(handles) == len(set(handles)), "The worksheet handles must be unique")
        _require(sum(row == (source, args.source_sha256) for row in rows) == 1,
                 "The exact active worksheet must occur once in the ordered source set")
    _require(len({path.stem.casefold() for path, _ in rows}) == len(rows),
             "Each bound worksheet must have a distinct native filename stem")
    source_bytes = {path.stem: _bound_bytes(path, digest) for path, digest in rows}
    roots = {name: writer.load_next_compatible(raw)[0] for name, raw in source_bytes.items()}
    graphs = {name: route_factory.document(root) for name, root in roots.items()}
    partners = _source_connector_partners(graphs, allow_connectors=args.documents is not None)
    all_vertices, all_edges, all_parts = {}, {}, {}
    movements = ({}, {}, {})
    protection = {}
    cross = None
    joined = args.documents is not None and any(_has_cross_movements(name, root, graphs[name][0])
                                                 for name, root in roots.items())
    for name, root in roots.items():
        ends, vertices, edges, parts = _source_geometry(name, graphs, partners)
        groups = (all_vertices, all_edges, all_parts)
        records = (vertices, edges, parts)
        if not joined:
            groups += movements
            records += _source_movements(root, ends, name, vertices, edges)
        for group, members in zip(groups, records, strict=True):
            _require(not group.keys() & members.keys(), "Duplicate original exported identity across worksheets")
            group.update(members)
    if joined:
        movements, protection, cross = _source_project_movements(rows, source_bytes, all_vertices, all_edges)

    _require(all(all_vertices[props["partnerRef"]][1]["partnerRef"] == ident
                 for ident, (_, props) in all_vertices.items()), "Exported vertex partners are not reciprocal")
    return all_vertices, all_edges, all_parts, movements, partners, len(rows), protection, cross


def verify_native_rtse_otd_export(args):
    try:
        source = _archive_path(args.source_path)
        target = _xml_path(args.target_path, args.format)
        vertices, edges, parts, movements, partners, worksheets, protection, cross = _source_network(args, source)
        network = _xml_root(_bound_bytes(target, args.xml_sha256), args.format)
        allowed = (("vertex", "stationVertex"), ("edge",), ("infraPart",), ("itinerary",), ("path",), ("route",))
        exported = {section.tag: _family(section, tags) for section, tags in zip(network, allowed, strict=True)}
        _require(exported["vertices"].keys() == vertices.keys() and exported["edges"].keys() == edges.keys(),
                 "Native vertex and Edge IDs differ from the bound worksheet set")
        if args.documents is not None:
            _require(tuple(exported["vertices"]) == tuple(vertices) and tuple(exported["edges"]) == tuple(edges),
                     "Original vertex and Edge order differs from the ordered worksheet manifest")
        for ident, (tag, attrs) in vertices.items():
            row = exported["vertices"][ident]
            _require(row.tag == tag and _leaf(row, attrs) == attrs,
                     "Native vertex, station or partner differs from the worksheet")
        train_categories = tuple(args.train_categories)
        _require({_check_edge(exported["edges"][ident], spec) for ident, spec in edges.items()} == {train_categories},
                 "Exported train category order differs from the original session receipt")
        route_ids = _check_operations(parts, exported, movements, vertices, edges, args.format, protection)
        if cross is not None:
            native_ids = {(entry["name"], entry["start_ref"]): ident for ident, entry in route_ids.items()}
            for route in cross["routes"]:
                route["id"] = native_ids[route["name"], route["start_ref"]]
            for path in cross["paths"]:
                path["ordered_route_refs"] = tuple(native_ids[key] for key in movements[1][path["id"]][1])
    except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError, ET.ParseError) as exc:
        raise APIError("NATIVE_RTSE_OTD_READBACK_REJECTED", "Could not reconcile original static network XML with its worksheets.",
                       str(exc)[:540]) from exc
    return {
        **args.model_dump(exclude_none=True), "cold_read_matches_source": True,
        "collection_counts": {family: len(objects) for family, objects in exported.items()},
        "route_id_bindings": route_ids, "train_categories_in_export_order": train_categories,
        "worksheets": worksheets, "connector_pair_count": len(partners) // 2,
        "connector_pairs": [
            {"first_ref": f"{first[0]}-{first[1]}", "second_ref": f"{second[0]}-{second[1]}",
             "internal": first[0] == second[0]}
            for first, second in partners.items() if first < second
        ],
        "cross_document_movements": cross or {"routes": [], "paths": [], "itineraries": []},
        "release_and_overlap_reference_closure_verified": True,
        "release_and_overlap_source_sequence_verified": cross is not None,
        "dynamic_release_and_reservation_verified": False, "external_dtd_loaded": False,
        "scope": ("ordered saved worksheets, reciprocal Connector partner references, saved ordinary movements, static XML export"
                  if args.documents is not None else "single closed local worksheet, saved source collections, static XML export"),
    }


def tool_definitions():
    return [(
        "opentrack_verify_native_rtse_otd_export",
        "Cold-read a SHA-bound static RTSE/OTD XML export against exact saved worksheets, Connector partners and ordinary local or cross-document movements.",
        VerifyNativeRtseOtd, verify_native_rtse_otd_export,
    )]
