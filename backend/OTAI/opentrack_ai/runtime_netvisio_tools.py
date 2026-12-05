"""Cold verification of the stock Netvisio station graph export."""

import re
from collections import Counter
from hashlib import sha256
from math import isfinite
from pathlib import Path
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field

from .current_archive import route_factory, station_exchange, writer
from .current_archive.current_shunting_workflow.inventory import end_layout
from .current_archive.zero_operations.station_binding import MODEL
from .errors import APIError
from .license_authorization import plain_path
from .runtime_otml_tools import END_KINDS, FILE_PATH, SHA, NativeOtMlWorksheet, _bound_bytes, _require
from .runtime_rtse_otd_tools import _source_connector_partners
from .runtime_throat_tools import _archive_path


FILES = (".node", ".edge", ".nodeattr", ".edgeattr")
DECIMAL = r"[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?"


class VerifyNativeNetvisio(BaseModel):
    model_config = ConfigDict(extra="forbid")
    source_path: FILE_PATH
    source_sha256: SHA
    station_path: FILE_PATH
    station_sha256: SHA
    target_path: FILE_PATH
    coordinate_mode: Literal["grid", "geographic"]
    node_sha256: SHA
    edge_sha256: SHA
    nodeattr_sha256: SHA
    edgeattr_sha256: SHA
    documents: Annotated[list[NativeOtMlWorksheet], Field(min_length=1, max_length=64)] | None = None


def _suffix_path(value, suffix):
    path = Path(value)
    _require(path.is_absolute() and len(path.drive) == 2 and path.drive[1] == ":"
             and ".." not in path.parts and ":" not in value[2:] and path.suffix.lower() == suffix,
             f"Use an absolute regular local {suffix} file")
    return path


def _station_adjacency(related, links, station_at):
    directed = set()
    for start, origin in station_at.items():
        pending = [(start, False)]
        active, complete = set(), set()
        while pending:
            incoming, leaving = pending.pop()
            if leaving:
                active.remove(incoming)
                complete.add(incoming)
                continue
            if incoming in complete:
                continue
            # The same directional End can be reached after two branches rejoin.
            _require(incoming not in active,
                     "A station approach revisits a directional End before reaching another station")
            active.add(incoming)
            pending.append((incoming, True))
            # Arriving at one End permits departure only from its paired End.
            # In particular, two branches on the same side of one turnout cannot connect directly.
            for arrival in links[related[incoming]]:
                target = station_at.get(arrival)
                if target is None:
                    pending.append((arrival, False))
                elif target != origin:
                    # The stock export writes one neighbour row per pair of signs,
                    # omitting self-neighbours even on a closed station loop.
                    directed.add((origin, target))
    _require(all((target, origin) in directed for origin, target in directed),
             "Expected reciprocal approaches for every saved station neighbour")
    return {frozenset(pair) for pair in directed}


def _saved_graph(raw):
    root, _ = writer.load_next_compatible(raw)
    return route_factory.document(root)


def _station_graph(graphs, *, allow_connectors):
    partners = _source_connector_partners(graphs, allow_connectors)

    def key(document, model):
        return document, model.contents[0].value

    def station_sign(document, end):
        # The original transform includes station ends by isStationEndModel.
        if writer.kind(end) != "OTStationEndModel" and end.contents[20].value == 1:
            return None
        station = end.contents[12].value
        _require(station is not None and graphs[document][1].get(key(document, station)[1]) is station,
                 "A station End lacks a local saved station owner")
        route_factory.layout(station, "OTStationModel", 1, MODEL, graphic=True)
        sign = writer.string(station.contents[7].value)
        _require(sign and "\t" not in sign and "\r" not in sign and "\n" not in sign,
                 "A station End lacks a valid stock Netvisio station sign")
        return sign

    end_kinds = (*END_KINDS, "OTConnModel") if allow_connectors else END_KINDS
    ends = {key(document, model): model for document, (models, _) in graphs.items() for model in models
            if writer.kind(model) in end_kinds}
    related = {}
    station_at = {}
    for identity, end in ends.items():
        end_layout(end)
        other_id = identity[0], end.contents[8].value
        _require(other_id in ends and other_id != identity, "Expected separate local native End halves")
        related[identity] = other_id
        sign = station_sign(identity[0], end)
        if sign is not None:
            station_at[identity] = sign
    for identity, other_id in related.items():
        _require(related[other_id] == identity, "A paired End is not reciprocal")
        _require(station_at.get(other_id) == station_at.get(identity),
                 "Both native halves of each station profile must agree")
        if identity in station_at:
            _require(ends[other_id].contents[12].value is ends[identity].contents[12].value,
                     "Both native halves of each station profile must share its saved StationModel")

    station_tracks = Counter()
    station_owners = {}
    for identity, sign in station_at.items():
        if identity > related[identity]:
            continue
        station = ends[identity].contents[12].value
        _require(station_owners.setdefault((identity[0], sign), station) is station,
                 "All track profiles of one station sign must share its saved StationModel")
        station_tracks[sign] += 1
    _require(station_tracks, "Expected at least one station with paired native Ends")

    edges = {key(document, model): model for document, (models, _) in graphs.items() for model in models
             if writer.kind(model) == "OTEdgeModel"}
    endpoints = {}
    directional_pairs = set()
    for identity, model in edges.items():
        document = identity[0]
        route_factory.layout(model, "OTEdgeModel", 3, route_factory.EDGE, graphic=True)
        a, b = (model.contents[slot].value for slot in (7, 8))
        _require(a is not None and b is not None and a is not b
                 and ends.get(key(document, a)) is a and ends.get(key(document, b)) is b
                 and all(any(end.contents[slot].value is model for slot in (9, 10)) for end in (a, b))
                 and model.contents[9].values[1] > 0, "A native physical Edge is unbound or has invalid length")
        first, second = key(document, a), key(document, b)
        pair = frozenset((first, second))
        _require(related[first] != second and pair not in directional_pairs,
                 "The local worksheet has a duplicate physical Edge or self-loop")
        directional_pairs.add(pair)
        endpoints[identity] = (first, second)

    links = {}
    for identity, end in ends.items():
        first, second = (end.contents[slot].value for slot in (9, 10))
        _require(first is not None or second is None, "A native End has a second Edge without its first Edge")
        incident = [model for model in (first, second) if model is not None]
        identifiers = [key(identity[0], model) for model in incident]
        _require(len(identifiers) == len(set(identifiers)) and all(
            edges.get(edge_id) is model and identity in endpoints[edge_id]
            for model, edge_id in zip(incident, identifiers, strict=True)),
            "A native End carries a duplicate or nonreciprocal physical Edge reference")
        links[identity] = [right if left == identity else left for left, right in
                           (endpoints[edge_id] for edge_id in identifiers)]

    _require(all(links[identity] or links[related[identity]] for identity in station_at),
             "A native station track profile has no physical Edge")
    _require(all(links[identity] for identity in partners),
             "A native Connector needs a physical Edge on each ordinary mate")
    # Stock omits the Connector stubs from a through traversal. Crossing the
    # joint gives the other worksheet's ordinary mate and its physical edges.
    related.update(partners)
    return dict(station_tracks), _station_adjacency(related, links, station_at), len(partners) // 2


def _saved_station_graph(raw):
    station_tracks, edges, _ = _station_graph({"": _saved_graph(raw)}, allow_connectors=False)
    return station_tracks, edges


def _saved_station_vertices(raw):
    station_tracks, edges = _saved_station_graph(raw)
    return set(station_tracks), edges


def _rows(raw, width, *, encoding="utf-8"):
    if not raw:
        return
    text = raw.decode(encoding).replace("\r\n", "\n")
    _require(text.endswith("\n"), "Original Netvisio rows must be newline terminated")
    for line in text[:-1].split("\n"):
        fields = line.split("\t")
        _require(len(fields) == width and not any(ord(c) < 32 and c != "\t" for c in line),
                 "Unexpected Netvisio TSV row")
        yield fields


def _coordinates(row, actual, mode):
    if mode == "grid":
        return tuple(actual) == (str(row["coord_x_m"]), str(row["coord_y_m"]))
    for field, supplied in zip(("longitude", "latitude"), actual, strict=True):
        saved = row[field].strip()
        if saved and re.fullmatch(DECIMAL, saved) is None:
            return False
        expected = float(saved) if saved else 0.0
        limit = 180 if field == "longitude" else 90
        if (not isfinite(expected) or abs(expected) > limit or not re.fullmatch(r"-?[0-9]+\.[0-9]{6}", supplied)
                or abs(expected - float(supplied)) > 0.000000501):
            return False
    return True


def _compare(nodes_blob, edges_blob, attributes_blob, station_catalog, station_signs, edges, mode,
             *, expected_track_counts=None, encoding="utf-8"):
    order = {}
    for key, name, x, y in _rows(nodes_blob, 4, encoding=encoding):
        _require(key in station_signs and key not in order and key in station_catalog,
                 "Netvisio node sign is duplicate, unbound or was excluded by the source catalog")
        station = station_catalog[key]
        _require(name == station["name"] and _coordinates(station, (x, y), mode),
                 "Node name or coordinates differ from the bound saved station catalog")
        order[key] = len(order)
    _require(set(order) == station_signs, "Native Netvisio nodes do not cover the reviewed local profiles")

    seen_edges = set()
    for source, target in _rows(edges_blob, 2, encoding=encoding):
        pair = frozenset((source, target))
        _require(source in order and target in order and order[source] < order[target]
                 and pair in edges and pair not in seen_edges, "Unexpected Netvisio station neighbour pair")
        seen_edges.add(pair)
    _require(seen_edges == edges, "Native Netvisio neighbour pairs differ from the local station graph")

    if expected_track_counts is None:
        expected_track_counts = dict.fromkeys(station_signs, 1)
    tracks = {}
    for key, attribute, value in _rows(attributes_blob, 3, encoding=encoding):
        _require(key in order and key not in tracks and attribute == "Number of Tracks"
                 and value == str(expected_track_counts[key]),
                 "Native track count does not match the reviewed saved station profiles")
        tracks[key] = expected_track_counts[key]
    _require(list(tracks) == list(order), "Native node attributes differ from the ordered node inventory")
    return {"stations": len(order), "station_neighbour_edges": len(seen_edges), "track_counts": tracks}


def _compare_stock_text(node, edge, nodeattr, catalog, station_tracks, edges, coordinate_mode):
    first_error = None
    # The classic Foundation exporter can use Windows Latin-1. Confirm the
    # encoding against every station name and sign rather than guessing from bytes.
    for encoding in ("utf-8", "cp1252"):
        try:
            verified = _compare(node, edge, nodeattr, catalog, set(station_tracks), edges, coordinate_mode,
                                expected_track_counts=station_tracks, encoding=encoding)
            return {**verified, "text_encoding": encoding}
        except ValueError as exc:
            if first_error is None or isinstance(first_error, UnicodeDecodeError):
                first_error = exc
    raise first_error


def verify_native_netvisio_export(args):
    try:
        worksheet = _archive_path(args.source_path)
        station_path = _suffix_path(args.station_path, ".stations")
        target = _suffix_path(args.target_path, ".node")
        if args.documents is None:
            rows = [(worksheet, args.source_sha256)]
        else:
            rows = [(_archive_path(row.source_path), row.source_sha256) for row in args.documents]
            _require(sum(path == worksheet and digest == args.source_sha256 for path, digest in rows) == 1,
                     "The exact active worksheet must be present in the ordered session source set")
            handles = [row.doc_handle for row in args.documents if row.doc_handle is not None]
            _require(len(handles) == len(set(handles)), "The worksheet handles must be unique")
        _require(len({path.stem.casefold() for path, _ in rows}) == len(rows),
                 "The worksheets must have distinct saved basenames")
        graphs = {path.stem: _saved_graph(_bound_bytes(path, digest)) for path, digest in rows}
        station_tracks, edges, connector_pairs = _station_graph(graphs, allow_connectors=args.documents is not None)
        _, _, _, catalog = station_exchange.read_catalog(_bound_bytes(station_path, args.station_sha256))
        paths = [target.with_suffix(suffix) for suffix in FILES]
        node = _bound_bytes(paths[0], args.node_sha256)
        edge = _bound_bytes(paths[1], args.edge_sha256, allow_empty=True)
        nodeattr = _bound_bytes(paths[2], args.nodeattr_sha256)
        _require(paths[3].is_file() and plain_path(paths[3]) and args.edgeattr_sha256 == sha256(b"").hexdigest(),
                 "The stock empty Netvisio edge-attribute file is missing or has an unexpected SHA")
        with paths[3].open("rb") as stream:
            _require(not stream.read(1), "The stock edge-attribute sidecar must be empty")
        verified = _compare_stock_text(node, edge, nodeattr, catalog, station_tracks, edges, args.coordinate_mode)
    except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError) as exc:
        raise APIError("NATIVE_NETVISIO_READBACK_REJECTED", "Could not reconcile the Netvisio bundle with its worksheet and station catalog.", str(exc)[:540]) from exc
    return {
        **args.model_dump(exclude_none=True), **verified, "cold_read_matches_source": True,
        "edge_attributes_empty": True,
        "worksheets": len(rows), "connector_pairs": connector_pairs,
        "scope": ("ordered saved worksheet set with reciprocal Connector mates and station track profiles"
                  if args.documents is not None else "one local worksheet with reciprocal saved station track profiles"),
    }


def tool_definitions():
    return [(
        "opentrack_verify_native_netvisio_export",
        "Cold-read the four SHA-bound Netvisio files against saved worksheet topology and its station catalog. "
        "Supply the complete ordered worksheet list for reciprocal Connector crossings.",
        VerifyNativeNetvisio, verify_native_netvisio_export,
    )]
