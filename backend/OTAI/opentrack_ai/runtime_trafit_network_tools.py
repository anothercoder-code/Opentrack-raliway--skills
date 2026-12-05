"""Independent readback for the original trafIT Network XML export."""

from collections import Counter
from pathlib import Path
from xml.etree import ElementTree as ET

from pydantic import BaseModel, ConfigDict

from .current_archive import path_functions, route_factory, writer
from .current_archive.current_shunting_workflow import core as shunt_core, inventory
from .current_archive.zero_operations.station_binding import MODEL
from .errors import APIError
from .runtime_otml_tools import FILE_PATH, SHA, _bound_bytes, _require
from .runtime_rtse_otd_tools import _attrs, _clean, _integer, _leaf, _members
from .runtime_throat_tools import _archive_path


SECTIONS = ("itineraries", "paths", "routes", "shuntings", "vertices", "edges")
END_KINDS = ("OTEndModel", "OTStationEndModel")
VERTEX_TAGS = ("vertex", "stationvertex")
MOVEMENT_ATTRS = ("name", "documentname", "id")
DECLARATION = b'<?xml version="1.0" encoding="UTF-8"?>\n'
DOCTYPE = b'<!DOCTYPE trafit SYSTEM "trafit.dtd">\n'
FIXED_ASPECTS = {1: "TS", 2: "40", 3: "60", 5: "90", 6: "40"}
SWISS_ASPECTS = {
    0: "GR", 2003: "G", 2005: "GRK4", 2006: "GL4", 2007: "GL4K",
    2011: "GRK6", 2012: "GL6", 2013: "GL6K", 2017: "GRK8",
    2018: "GL8", 2019: "GL8K", 2032: "GRK13", 2033: "GL13", 2034: "GL13K",
}


class VerifyNativeTrafitNetwork(BaseModel):
    model_config = ConfigDict(extra="forbid")
    source_path: FILE_PATH
    source_sha256: SHA
    target_path: FILE_PATH
    xml_sha256: SHA


def _xml_path(value):
    path = Path(value)
    _require(path.is_absolute() and len(path.drive) == 2 and path.drive[1] == ":" and ".." not in path.parts
             and ":" not in value[2:] and path.suffix.casefold() == ".xml", "Use an absolute local .xml target")
    return path


def _xml_root(data):
    data = data.replace(b"\r\n", b"\n")
    prefix = DECLARATION + DOCTYPE
    _require(data.startswith(prefix), "Expected the original trafIT UTF-8 declaration and external DTD reference")
    body = data[len(prefix):]
    _require(b"<!" not in body and b"<?" not in body, "Unexpected XML declarations or entities")
    root = ET.fromstring(body.decode("utf-8", errors="strict"))
    _require(root.tag == "trafIT" and [item.tag for item in root] == list(SECTIONS), "Unexpected trafIT Network sections")
    _attrs(root, ())
    _clean(root)
    return dict(zip(SECTIONS, root, strict=True))


def _id(obj):
    ident = obj.contents[0].value
    _require(type(ident) is int and 0 <= ident <= 2147483647, "Unsupported saved graphic ID")
    return ident


def _text(obj):
    return "" if obj is None else writer.string(obj)


def _topology(root, document):
    models, lookup = route_factory.document(root)
    _require(not any(writer.kind(obj) == "OTConnModel" for obj in models),
             "The trafIT Network verifier requires a local worksheet without connector Ends")
    ends = {ident: obj for ident, obj in lookup.items() if writer.kind(obj) in END_KINDS}
    edges = {}
    vertices = {}
    for model in ends.values():
        inventory.end_layout(model)
    for ident, model in lookup.items():
        if writer.kind(model) != "OTEdgeModel":
            continue
        route_factory.layout(model, "OTEdgeModel", 3, route_factory.EDGE, graphic=True)
        a, b = (model.contents[index].value for index in (7, 8))
        first, second = _id(a), _id(b)
        length = model.contents[9].values[1]
        _require(first != second and ends.get(first) is a and ends.get(second) is b
                 and all(any(half.contents[slot].value is model for slot in (9, 10)) for half in (a, b))
                 and type(length) is int and 0 < length <= 2147483647,
                 "Source Edge must have reciprocal ordered End slots and positive length")
        edges[ident] = {"id": str(ident), "documentname": document, "vertex1": str(first),
                        "vertex2": str(second), "length": str(length)}
    for ident, model in ends.items():
        neighbor = model.contents[8].value
        paired = ends.get(neighbor)
        _require(paired is not None and paired is not model and paired.contents[8].value == ident,
                 "Expected a reciprocal local directional vertex partner")
        station = model.contents[12].value
        if station is not None:
            route_factory.layout(station, "OTStationModel", 1, MODEL, graphic=True)
            _require(lookup.get(_id(station)) is station, "Source station is outside the bound graph")
        label = _text(model.contents[18].value) or _text(paired.contents[18].value)
        movement = {"id": str(ident), "documentname": document, "name": label,
                    "station": "" if station is None else _text(station.contents[7].value)}
        topology = {**movement, "neighbourid": str(neighbor)}
        station_end = writer.kind(model) == "OTStationEndModel" or model.contents[20].value != 1
        for slot in (9, 10):
            edge = model.contents[slot].value
            if edge is None:
                continue
            edge_id = _id(edge)
            _require(lookup.get(edge_id) is edge and edge_id in edges and
                     str(ident) in (edges[edge_id]["vertex1"], edges[edge_id]["vertex2"]),
                     "Source End points outside its physical Edge pair")
            topology["edge" + str(slot - 8)] = str(edge_id)
        vertices[ident] = ("stationvertex" if station_end else "vertex", movement, topology)
    _require(vertices and edges, "Source needs at least one local physical Edge")
    return ends, vertices, edges


def _aspect_code(style, indication):
    if style not in (1, 2, 4, 5, 6):
        return ""
    if indication == -1000:
        return "0"
    if style == 1:
        return FIXED_ASPECTS.get(indication, "")
    if style == 4:
        return SWISS_ASPECTS.get(indication, "")
    if indication == 0:
        return "TS"
    _require(style == 2, "Additional signal display styles require a reviewed nonzero aspect code mapping")
    if 1 <= indication <= 36:
        return str(indication * 10)
    if 1000 <= indication <= 1500:
        return str(indication - 1000)
    return ""


def _aspects(route, owner):
    wrapper = route.contents[4].value
    indications = route_factory.wrapper(wrapper, "OTSigIndList") if wrapper is not None else []
    if not indications:
        return ()
    signal = owner.contents[11].value
    route_factory.layout(signal, "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
    _require(signal.contents[7].value is owner, "Source Route start signal reference is not reciprocal")
    style = signal.contents[9].values[0]
    codes = []
    for row in indications:
        route_factory.layout(row, "OTSigInd", 0, ["i", "@"])
        code = row.contents[0].value
        _require(type(code) is int and row.contents[1].value is route, "Invalid saved Route aspect owner")
        codes.append(_aspect_code(style, code))
    return tuple(codes)


def _key(info):
    return info["name"], info["array_id"], info["start_id"]


def _export_key(name, start, document):
    _require(name and type(start) is int and 0 <= start <= 2147483647, "Unsupported native movement identity")
    return name, document, start


def _insert(rows, key, value, family):
    _require(key not in rows, f"Ambiguous {family} identity {key!r}")
    rows[key] = value


def _movements(root, ends, vertices, edges, document):
    end_by_pointer = {id(end): ident for ident, end in ends.items()}
    edge_pairs = Counter(frozenset((item["vertex1"], item["vertex2"])) for item in edges.values())
    routes, shuntings, paths, itineraries = {}, {}, {}, {}
    saved_routes, saved_paths = {}, {}

    def member_nodes(movement, owner_id):
        nodes = tuple(end_by_pointer[id(item)] for item in path_functions.mutable_array(movement.contents[0].value))
        _require(len(nodes) >= 2 and nodes[0] == owner_id, "Movement start is absent or not its native owner")
        _require(all(edge_pairs[frozenset((vertices[a][2]["neighbourid"], str(b)))] == 1
                     for a, b in zip(nodes, nodes[1:])), "Saved movement contains an unresolved or ambiguous physical hop")
        return nodes

    def wrappers(owner, slot, kind):
        wrap = owner.contents[slot].value
        return route_factory.wrapper(wrap, kind) if wrap is not None else []

    for owner_id, owner in ends.items():
        for route in wrappers(owner, 15, "OTRouteList"):
            info = path_functions.info(route)
            _require(info["class"] == "OTRoute" and info["start_id"] == owner_id, "Wrong saved Route owner")
            nodes = member_nodes(route, owner_id)
            key = _export_key(info["name"], owner_id, document)
            _insert(routes, key, (info["description"], nodes, _aspects(route, owner), info["array_id"]), "Route")
            _insert(saved_routes, _key(info), (key, route), "saved Route")
        for path in wrappers(owner, 16, "OTShuntingList"):
            info = path_functions.info(path)
            body_items = path_functions.mutable_array(path.contents[0].value)
            _require(info["class"] == "OTPath" and info["start_id"] == owner_id and len(body_items) == 1
                     and len(info["saved_references"]) == 1, "Only stock local single-body Shunting Paths supported")
            body = body_items[0]
            inventory.layout(body, shunt_core.CHAIN, shunt_core.ENC)
            body_ref = shunt_core.identity(body)
            _require(info["saved_references"][0] == body_ref and body_ref["start_id"] in (-1, owner_id),
                     "Missing exact saved Shunting body reference")
            nodes = member_nodes(body, owner_id)
            body_key = _export_key(body_ref["name"], owner_id, document)
            path_key = _export_key(info["name"], owner_id, document)
            _insert(shuntings, body_key, nodes, "Shunting")
            # Stock omits descriptions on Path wrappers around shunting moves.
            _insert(paths, path_key, ("", (("shunting", body_key),)), "Path")
            _insert(saved_paths, _key(info), (path_key, path, owner_id, nodes[-1]), "saved Path")

    for owner_id, owner in ends.items():
        for path in wrappers(owner, 17, "OTPathList"):
            info = path_functions.info(path)
            _require(info["class"] == "OTPath" and info["start_id"] == owner_id, "Wrong saved ordinary Path owner")
            refs = tuple(saved_routes[_key(item)] for item in info["saved_references"])
            held = path_functions.mutable_array(path.contents[0].value)
            _require(refs and refs[0][0][2] == owner_id and len(held) == 1 and held[0] is refs[0][1]
                     and all(routes[a[0]][1][-1] == b[0][2] for a, b in zip(refs, refs[1:])),
                     "Expected an exact chained local ordinary Path")
            path_key = _export_key(info["name"], owner_id, document)
            _insert(paths, path_key, (info["description"], tuple(("route", key) for key, _ in refs)), "Path")
            _insert(saved_paths, _key(info), (path_key, path, owner_id, routes[refs[-1][0]][1][-1]), "saved Path")

    destinations = route_factory.layout(root.contents[5].value, "OTMutableArray", 0, ["@"])
    for dest in path_functions.mutable_array(destinations.contents[0].value):
        info = path_functions.info(dest)
        _require(info["class"] == "OTDest" and info["name"] and
                 all(item["document"] == document for item in info["saved_references"]),
                 "Only exact local Itinerary Path references supported")
        refs = tuple(saved_paths[_key(item)] for item in info["saved_references"])
        kept = path_functions.mutable_array(dest.contents[0].value)
        _require(refs and len(kept) == 1 and kept[0] is refs[0][1]
                 and all(a[3] == b[2] for a, b in zip(refs, refs[1:])),
                 "Expected an exact chained local Itinerary")
        _insert(itineraries, info["name"], (info["description"], tuple(item[0] for item in refs)), "Itinerary")
    return itineraries, paths, routes, shuntings


def _named_row(item, names, description=""):
    attrs = _attrs(item, (*names, "description") if description else names)
    _require(not description or attrs["description"] == description, f"Description changed on {item.tag}")
    return attrs


def _movement_key(item):
    return _export_key(item.attrib["name"], _integer(item.attrib["id"]), item.attrib["documentname"])


def _collection(parent, tags, identity):
    _attrs(parent, ())
    result = {}
    for item in _members(parent, tags):
        _insert(result, identity(item), item, parent.tag)
    return result


def _ref(item):
    _leaf(item, MOVEMENT_ATTRS)
    return _movement_key(item)


def _compare_xml(banks, topology, movements):
    vertices, edges = topology
    itineraries, paths, routes, shuntings = movements
    native_vertices = _collection(banks["vertices"], VERTEX_TAGS, lambda node: _integer(node.attrib["id"]))
    native_edges = _collection(banks["edges"], ("edge",), lambda node: _integer(node.attrib["id"]))
    _require(native_vertices.keys() == vertices.keys() and native_edges.keys() == edges.keys(),
             "Native vertex and Edge IDs do not exactly match the source graphic inventory")
    for ident, (tag, _, attrs) in vertices.items():
        item = native_vertices[ident]
        _require(item.tag == tag and _leaf(item, attrs) == attrs, "Native vertex label, station, incidents or partner differs")
    for ident, attrs in edges.items():
        _require(_leaf(native_edges[ident], attrs) == attrs, "Native Edge endpoint, orientation or length differs")

    native_paths = _collection(banks["paths"], ("path",), _movement_key)
    native_routes = _collection(banks["routes"], ("route",), _movement_key)
    native_shuntings = _collection(banks["shuntings"], ("shunting",), _movement_key)
    native_itineraries = _collection(banks["itineraries"], ("itinerary",), lambda node: node.attrib["name"])
    _require(native_paths.keys() == paths.keys() and native_routes.keys() == routes.keys()
             and native_shuntings.keys() == shuntings.keys() and native_itineraries.keys() == itineraries.keys(),
             "Native Path, Route, Shunting or Itinerary identities differ from the source")

    def visited(items):
        ids = []
        for item in items:
            ident = _integer(item.attrib["id"])
            tag, attrs, _ = vertices[ident]
            _require(item.tag == tag and _leaf(item, attrs) == attrs, "Referenced vertex differs from its source graphic")
            ids.append(ident)
        return tuple(ids)

    for key, (description, nodes, aspect_codes, _) in routes.items():
        item = native_routes[key]
        _named_row(item, MOVEMENT_ATTRS, description)
        aspects, *targets = _members(item, ("aspects", *VERTEX_TAGS))
        _require(aspects.tag == "aspects" and all(target.tag in VERTEX_TAGS for target in targets),
                 "Route must begin with the native aspects bank")
        _attrs(aspects, ())
        exported = tuple(_leaf(row, ("code",))["code"] for row in _members(aspects, ("aspect",)))
        _require(exported == aspect_codes and visited(targets) == nodes, "Native Route aspects or ordered vertices differ")
    for key, nodes in shuntings.items():
        item = native_shuntings[key]
        _attrs(item, MOVEMENT_ATTRS)
        _require(visited(_members(item, VERTEX_TAGS)) == nodes, "Native Shunting ordered vertices differ")
    for key, (description, refs) in paths.items():
        item = native_paths[key]
        _named_row(item, MOVEMENT_ATTRS, description)
        exported = tuple((child.tag, _ref(child)) for child in _members(item, ("route", "shunting")))
        _require(exported == refs, "Native Path ordered Route or Shunting references differ")
    for name, (description, refs) in itineraries.items():
        item = native_itineraries[name]
        _named_row(item, ("name",), description)
        _require(tuple(_ref(child) for child in _members(item, ("path",))) == refs,
                 "Native Itinerary ordered Path references differ")


def verify_native_trafit_network_export(args):
    try:
        source = _archive_path(args.source_path)
        target = _xml_path(args.target_path)
        root, _ = writer.load_next_compatible(_bound_bytes(source, args.source_sha256))
        ends, vertices, edges = _topology(root, source.stem)
        movements = _movements(root, ends, vertices, edges, source.stem)
        banks = _xml_root(_bound_bytes(target, args.xml_sha256))
        _compare_xml(banks, (vertices, edges), movements)
    except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError, ET.ParseError) as exc:
        raise APIError("NATIVE_TRAFIT_NETWORK_READBACK_REJECTED", "Could not reconcile the stock trafIT XML with its source worksheet.",
                       str(exc)[:540]) from exc
    return {
        **args.model_dump(), "cold_read_matches_source": True,
        "collection_counts": {family: len(nodes) for family, nodes in banks.items()},
        "route_id_bindings": [
            {"name": key[0], "documentname": key[1], "start_end_id": key[2], "array_id": value[3]}
            for key, value in movements[2].items()
        ],
        "external_dtd_loaded": False, "native_application_started_by_readback": False,
        "scope": "single closed local worksheet, saved exact references and finite stock signal aspect labels",
    }


def tool_definitions():
    return [(
        "opentrack_verify_native_trafit_network_export",
        "Cold-read a SHA-bound static trafIT Network XML export against its exact worksheet, local topology, and movement references.",
        VerifyNativeTrafitNetwork, verify_native_trafit_network_export,
    )]
