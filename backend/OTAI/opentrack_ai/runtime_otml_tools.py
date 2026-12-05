"""Cold read the stock OTML output against the ordered worksheet and Stations sources."""

import re
from hashlib import sha256
from io import BytesIO
from math import isfinite
from pathlib import Path
from typing import Annotated
from xml.etree import ElementTree

from pydantic import BaseModel, ConfigDict, Field, StrictInt

from .current_archive import path_functions, route_factory, station_exchange, writer
from .current_archive.bundle_tools import Source
from .current_archive.current_shunting_workflow.inventory import end_layout
from .current_archive.multi_document_tools import Name
from .current_archive.project_candidate_publication import ProjectSave, project_target, publish_candidate
from .current_archive.tools import ArchiveTools, Input, sha
from .current_archive.zero_operations.station_binding import MODEL
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .runtime_throat_tools import _archive_path


MAX_BYTES = 64 * 1024 * 1024
END_KINDS = ("OTEndModel", "OTStationEndModel")
OTML_END_KINDS = (*END_KINDS, "OTConnModel")
SIGNAL_TYPES = (1, 2, 3, 24, 25, 26, 27)
SHA = Annotated[str, Field(pattern=r"^[a-f0-9]{64}$")]
FILE_PATH = Annotated[str, Field(min_length=1, max_length=240)]
DTD = """<?xml version="1.0" encoding="UTF-8"?>
<!ELEMENT otml (element*)>
<!ELEMENT element (station | node | edge| signal)>
<!ELEMENT station (position)>
<!ATTLIST station\x20
	id ID #REQUIRED
	label CDATA #REQUIRED
>
<!ELEMENT node (position, leaf, leaf)>
<!ATTLIST node\x20
	station IDREF #IMPLIED
	profile (true | false) "false"
>
<!ELEMENT leaf EMPTY>
<!ATTLIST leaf\x20
	id ID #REQUIRED
	align (left | right | top | bottom) "left"
>
<!ELEMENT edge EMPTY>
<!ATTLIST edge\x20
	from IDREF #REQUIRED
	to IDREF #REQUIRED
	length CDATA #REQUIRED
>
<!ELEMENT signal EMPTY>
<!ATTLIST signal\x20
	element IDREF #REQUIRED
	type CDATA "1"
>
<!ELEMENT position EMPTY>
<!ATTLIST position\x20
	x CDATA #REQUIRED
	y CDATA #REQUIRED
>
""".encode("ascii")
XML_DECL = b'<?xml version="1.0" encoding="UTF-8"?>\n'
DOCTYPE = b'<!DOCTYPE otml SYSTEM "otml.dtd">\n'
XML_NAME = re.compile(r"[A-Za-z_:][A-Za-z0-9_.:-]*")
IDENTIFIER_FIELDS = {"station": ("id",), "leaf": ("id",), "node": ("station",),
                     "edge": ("from", "to"), "signal": ("element",)}
STRICT_CONSUMER_DTD = (
    DTD.replace(
        b'<!ELEMENT station (position)>\n', b'<!ELEMENT station (position, geoposition?)>\n', 1,
    ).replace(
        b'<!ELEMENT node (position, leaf, leaf)>\n',
        b'<!ELEMENT geoposition EMPTY>\n<!ATTLIST geoposition\n'
        b'\tx CDATA #REQUIRED\n\ty CDATA #REQUIRED\n\tz CDATA #IMPLIED\n>\n'
        b'<!ELEMENT node (position, leaf, leaf)>\n', 1,
    ).replace(
        b'\talign (left | right | top | bottom) "left"\n',
        b'\talign (left | right | top | bottom) "left"\n\tconnector (true) #IMPLIED\n', 1,
    ).replace(
        b'\ttype CDATA "1"\n', b'\ttype CDATA "1"\n\tside (left | right) #REQUIRED\n', 1,
    )
)


class NativeOtMlWorksheet(BaseModel):
    model_config = ConfigDict(extra="forbid")
    source_path: FILE_PATH
    source_sha256: SHA
    doc_handle: Annotated[StrictInt, Field(gt=0)] | None = None


class VerifyNativeOtMl(BaseModel):
    model_config = ConfigDict(extra="forbid")
    source_path: FILE_PATH
    source_sha256: SHA
    target_path: FILE_PATH
    xml_sha256: SHA
    dtd_sha256: SHA
    documents: Annotated[list[NativeOtMlWorksheet], Field(min_length=1, max_length=64)] | None = None
    stations_path: FILE_PATH | None = None
    stations_sha256: SHA | None = None


class PrepareNativeOtMlStrictConsumer(VerifyNativeOtMl, ProjectSave):
    pass


class OtMlInternalConnectorRepair(Input):
    document: Name
    connector_end_ids: Annotated[list[Annotated[StrictInt, Field(ge=0, le=2147483647)]],
                                 Field(min_length=2, max_length=2)]
    stored_target_documents: Annotated[list[Name], Field(min_length=2, max_length=2)]


class PrepareNativeOtMlSourceSet(ProjectSave):
    documents: Annotated[list[Source], Field(min_length=1, max_length=64)]
    stations: Source
    internal_connector_target_repairs: Annotated[list[OtMlInternalConnectorRepair], Field(max_length=8192)] = Field(
        default_factory=list,
    )


def _require(condition, message):
    if not condition:
        raise ValueError(message)


def _bound_bytes(path, expected, *, allow_empty=False):
    _require(path.is_file() and plain_path(path), "A regular local file is required")
    with path.open("rb") as stream:
        data = stream.read(MAX_BYTES + 1)
    _require((bool(data) or allow_empty) and len(data) <= MAX_BYTES and sha256(data).hexdigest() == expected,
             f"File content differs from its SHA-256 or exceeds the file limit: {path.name}")
    return data


def _xml_path(value):
    path = Path(value)
    _require(path.is_absolute() and len(path.drive) == 2 and path.drive[1] == ":"
             and ".." not in path.parts and ":" not in value[2:] and path.name == "otml.xml",
             "Use a regular absolute local otml.xml path")
    return path


def _local_suffix_path(value, suffix):
    path = Path(value)
    _require(path.is_absolute() and len(path.drive) == 2 and path.drive[1] == ":"
             and ".." not in path.parts and ":" not in value[2:] and path.suffix.casefold() == suffix,
             f"Use a regular absolute local {suffix} path")
    return path

def _position(model):
    x, y = (float(model.contents[index].value) for index in (2, 3))
    _require(isfinite(x) and isfinite(y), "Native source position is not finite")
    return x, y


def _alignments(first, second):
    horizontal = tuple(model.contents[4].value for model in (first, second))
    vertical = tuple(model.contents[5].value for model in (first, second))
    if horizontal == (2, 1):
        return "right", "left"
    if horizontal == (1, 2):
        return "left", "right"
    if vertical == (4, 3):
        return "top", "bottom"
    if vertical == (3, 4):
        return "bottom", "top"
    raise ValueError("A native End pair lacks two stock OTML leaf orientations")


def _worksheet_geometry(models, by_id, prefix, *, allow_connectors):
    def identity(model):
        key = model.contents[0].value
        _require(by_id.get(key) is model, "A native OTML reference is outside the source graphic array")
        return f"{prefix}_{key}"

    _require(allow_connectors or not any(writer.kind(model) == "OTConnModel" for model in models),
             "This single-worksheet verifier requires closed local topology without connector Ends")
    stations, nodes, edges, signals = [], [], [], []
    station_by_identity = {}
    for model in models:
        if writer.kind(model) != "OTStationModel":
            continue
        route_factory.layout(model, "OTStationModel", 1, MODEL, graphic=True)
        sign = writer.string(model.contents[7].value)
        if sign:
            attributes = {"id": identity(model), "label": sign}
            station_by_identity[id(model)] = attributes["id"]
            stations.append((attributes, _position(model)))

    paired = set()
    for model in models:
        kind = writer.kind(model)
        if kind in OTML_END_KINDS:
            end_layout(model)
            if id(model) in paired:
                continue
            related = by_id.get(model.contents[8].value)
            if related is None and model.contents[8].value == -1:
                continue
            _require(related is not model and writer.kind(related) in OTML_END_KINDS,
                     "Invalid local End pair in the source")
            end_layout(related)
            _require(related.contents[8].value == model.contents[0].value and id(related) not in paired,
                     "A native related End pair is not reciprocal")
            station = model.contents[12].value
            attrs = {}
            if id(station) in station_by_identity:
                profile = kind == "OTStationEndModel" or (kind == "OTEndModel" and model.contents[20].value != 1)
                attrs = {"station": station_by_identity[id(station)], "profile": str(profile).lower()}
            elif station is not None:
                _require(writer.kind(station) == "OTStationModel" and by_id.get(station.contents[0].value) is station,
                         "Station reference is not in the source graphic array")
            first_alignment, second_alignment = _alignments(model, related)
            leaves = [{"id": identity(model), "align": first_alignment},
                      {"id": identity(related), "align": second_alignment}]
            for leaf, end in zip(leaves, (model, related), strict=True):
                if writer.kind(end) == "OTConnModel":
                    leaf["connector"] = "true"
            nodes.append((attrs, _position(model), leaves))
            paired.update((id(model), id(related)))
        elif kind == "OTEdgeModel":
            route_factory.layout(model, kind, 3, route_factory.EDGE, graphic=True)
            end1, end2 = (model.contents[index].value for index in (7, 8))
            length = model.contents[9].values[1]
            _require(length > 0 and end1 is not end2 and all(writer.kind(end) in OTML_END_KINDS for end in (end1, end2)),
                     "The original physical Edge endpoints or length are unsupported")
            edges.append({"from": identity(end1), "to": identity(end2), "length": str(length)})
        elif kind == "OTSignalModel":
            route_factory.layout(model, kind, 11, route_factory.SIGNAL, graphic=True)
            signal_type, _, side = model.contents[8].values
            if signal_type in SIGNAL_TYPES:
                end = model.contents[7].value
                _require(writer.kind(end) in OTML_END_KINDS and end.contents[11].value is model,
                         "The original Signal does not have a reciprocal local End attachment")
                signals.append({"element": identity(end), "type": str(signal_type),
                                "side": "right" if side == 1 else "left"})
    return stations, nodes, edges, signals


def _saved_connectors(models):
    result = {}
    for model in models:
        if writer.kind(model) != "OTConnModel":
            continue
        end_layout(model)
        mode = model.contents[-1].value
        _require(mode in (0, 1), "Expected a stock saved Connector mode")
        result[model.contents[0].value] = (writer.string(model.contents[-3].value), model.contents[-2].value, bool(mode))
    return result


def _connector_edges(worksheets):
    by_stem = {stem: (prefix, connectors) for stem, prefix, connectors in worksheets}
    paired, edges, local, empty = set(), [], 0, 0
    for stem, prefix, connectors in worksheets:
        for end_id, (other_stem, other_id, internal) in connectors.items():
            here = (stem, end_id)
            if not other_stem:
                _require(not internal, f"Internal Connector {here} needs its exact saved worksheet basename")
                empty += 1
                continue
            other = (other_stem, other_id)
            _require(end_id >= 0 and other_id >= 0 and other_stem in by_stem and other != here
                     and internal == (other_stem == stem),
                     f"Connector {here} has an unresolved or inconsistent target worksheet or mode")
            other_prefix, other_connectors = by_stem[other_stem]
            _require(other_connectors.get(other_id) == (stem, end_id, internal),
                     f"Connector {here} lacks a reciprocal saved peer")
            if here in paired:
                continue
            edges.append({"from": f"{prefix}_{end_id}", "to": f"{other_prefix}_{other_id}", "length": "0"})
            paired.update((here, other))
            local += int(internal)
    return edges, local, empty


def _source_geometry(documents, *, allow_connectors):
    worksheets = []
    stems, prefixes = set(), set()
    sections = ([], [], [], [])
    for source, raw in documents:
        root, _ = writer.load_next_compatible(raw)
        models, by_id = route_factory.document(root)
        prefix = source.stem.replace(" ", "_")
        _require(source.stem.casefold() not in stems and prefix.casefold() not in prefixes,
                 "Worksheet names must remain distinct after the original OTML identifier normalization")
        stems.add(source.stem.casefold())
        prefixes.add(prefix.casefold())
        current = _worksheet_geometry(models, by_id, prefix, allow_connectors=allow_connectors)
        for group, records in zip(sections, current, strict=True):
            group.extend(records)
        if allow_connectors:
            worksheets.append((source.stem, prefix, _saved_connectors(models)))
    stations, nodes, physical_edges, signals = sections
    links, internal_connectors, empty_connectors = _connector_edges(worksheets) if allow_connectors else ([], 0, 0)
    all_edges = [*physical_edges, *links]
    ids = {leaf["id"] for _, _, leaves in nodes for leaf in leaves}
    expected_id_count = sum(len(leaves) for _, _, leaves in nodes)
    refs = {row[key] for row in all_edges for key in ("from", "to")} | {row["element"] for row in signals}
    _require(bool(nodes) and len(ids) == expected_id_count and refs <= ids,
             "The stock OTML export would contain duplicate or missing leaf references")
    return (stations, nodes, all_edges, signals), len(physical_edges), len(links), internal_connectors, empty_connectors


def _blank_text(node):
    return not (node.text or "").strip() and not (node.tail or "").strip()


def _element(tag, node, expected=None, *, empty=False):
    _require(node.tag == tag and _blank_text(node) and (not empty or not len(node))
             and (expected is None or node.attrib == expected), f"Native OTML {tag} structure or attributes differ")


def _xml_coordinates(node, original):
    _element("position", node, empty=True)
    _require(set(node.attrib) == {"x", "y"}, "OTML coordinates have unknown attributes")
    for axis, value in zip(("x", "y"), original, strict=True):
        text = node.attrib[axis]
        _require(re.fullmatch(r"-?[0-9]+\.[0-9]{6}", text) is not None and abs(float(text) - value) <= 0.000000501,
                 "OTML coordinates differ from the stock six-decimal worksheet coordinates")


def _geo(node):
    _element("geoposition", node, empty=True)
    _require(set(node.attrib) in ({"x", "y"}, {"x", "y", "z"})
             and all(re.fullmatch(r"-?(?:0|[1-9][0-9]*)", value) is not None
                     for value in node.attrib.values()), "OTML geographic coordinates have unknown fields")
    values = {key: int(value) for key, value in node.attrib.items()}
    _require(all(-2147483648 <= value <= 2147483647 for value in values.values())
             and (values["x"] or values["y"]) and values.get("z", 1), "OTML geographic coordinates exceed the native format")


def _compare_xml(raw, expected, station_catalog=None):
    raw = raw.replace(b"\r\n", b"\n")
    prefix = XML_DECL + DOCTYPE
    _require(raw.startswith(prefix), "Expected the stock UTF-8 OTML declaration and relative DTD")
    body = raw[len(prefix):]
    _require(b"<!" not in body and b"<?" not in body, "Unexpected markup declaration in OTML")
    try:
        root = ElementTree.fromstring(body.decode("utf-8"))
        return _compare_xml_elements(root, expected, station_catalog), "utf-8"
    except (ValueError, ElementTree.ParseError) as utf8_error:
        # The stock writer declares UTF-8 but writes station labels with cString.
        # Compare with the bound graph even when those bytes are valid UTF-8.
        if body.isascii():
            raise
        try:
            root = ElementTree.fromstring(body.decode("cp1252"))
            return _compare_xml_elements(root, expected, station_catalog), "cp1252"
        except (ValueError, ElementTree.ParseError) as cp1252_error:
            raise ValueError(f"UTF-8: {utf8_error}; Windows-1252: {cp1252_error}") from cp1252_error


def _compare_xml_elements(root, expected, station_catalog):
    _element("otml", root, {})
    expected_stations, expected_nodes, expected_edges, expected_signals = expected
    sequence = (["station"] * len(expected_stations) + ["node"] * len(expected_nodes)
                + ["edge"] * len(expected_edges) + ["signal"] * len(expected_signals))
    _require(len(root) == len(sequence), "The native OTML record count differs from the source")

    families = {"station": [], "node": [], "edge": [], "signal": []}
    for record, name in zip(root, sequence, strict=True):
        _element("element", record, {})
        _require(len(record) == 1, "Each native OTML element needs one item")
        families[name].append(record[0])

    geo_count = 0
    for node, (attributes, position) in zip(families["station"], expected_stations, strict=True):
        _element("station", node, attributes)
        _require(len(node) in (1, 2), "Unknown optional station geometry")
        _xml_coordinates(node[0], position)
        if len(node) == 2:
            _geo(node[1])
            geo_count += 1
        if station_catalog is not None:
            row = station_catalog.get(attributes["label"], {})
            x, y, z = (row.get(key, 0) for key in ("coord_x_m", "coord_y_m", "altitude_m"))
            geoposition = {"x": str(x), "y": str(y)} if x or y else None
            if geoposition is not None and z:
                geoposition["z"] = str(z)
            actual = node[1].attrib if len(node) == 2 else None
            _require(actual == geoposition, "OTML station geographic coordinates differ from the bound Stations catalog")
    for node, (attributes, position, leaves) in zip(families["node"], expected_nodes, strict=True):
        _element("node", node, attributes)
        _require(len(node) == 3, "Each paired OTML node requires two leaves")
        _xml_coordinates(node[0], position)
        for actual, original in zip(node[1:], leaves, strict=True):
            _element("leaf", actual, original, empty=True)
    for tag, originals in (("edge", expected_edges), ("signal", expected_signals)):
        for actual, original in zip(families[tag], originals, strict=True):
            _element(tag, actual, original, empty=True)

    return {**{tag: len(items) for tag, items in families.items()}, "station_geopositions": geo_count}


def verify_native_otml_export(args):
    try:
        source = _archive_path(args.source_path)
        target = _xml_path(args.target_path)
        if args.documents is None:
            rows = [(source, args.source_sha256)]
        else:
            rows = [(_archive_path(row.source_path), row.source_sha256) for row in args.documents]
            _require(sum(path == source and digest == args.source_sha256 for path, digest in rows) == 1,
                     "The exact active worksheet must be present in the ordered session source set")
            handles = [row.doc_handle for row in args.documents if row.doc_handle is not None]
            _require(len(handles) == len(set(handles)), "The worksheet handles must be unique")
        _require((args.stations_path is None) == (args.stations_sha256 is None) and
                 (args.documents is None or args.stations_path is not None),
                 "Supply the reviewed Stations path and SHA-256 for the complete worksheet set")
        catalog = None
        if args.stations_path is not None:
            stations_path = _local_suffix_path(args.stations_path, ".stations")
            _, _, _, catalog = station_exchange.read_catalog(_bound_bytes(stations_path, args.stations_sha256))
        geometry, physical_edges, connector_pairs, internal_connector_pairs, empty_connectors = _source_geometry(
            ((path, _bound_bytes(path, digest)) for path, digest in rows), allow_connectors=args.documents is not None
        )
        xml = _bound_bytes(target, args.xml_sha256)
        dtd = _bound_bytes(target.with_suffix(".dtd"), args.dtd_sha256)
        _require(dtd.replace(b"\r\n", b"\n") == DTD, "The exported DTD differs from the stock OTML template")
        result, text_encoding = _compare_xml(xml, geometry, catalog)
    except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError, ElementTree.ParseError) as exc:
        raise APIError("NATIVE_OTML_READBACK_REJECTED",
                       "Could not reconcile the two OTML files with their SHA-bound source set.", str(exc)[:540]) from exc
    return {
        **args.model_dump(exclude_none=True),
        "cold_read_matches_source": True,
        "xml_text_encoding": text_encoding,
        "geometry_counts": result,
        "worksheets": len(rows),
        "physical_edges": physical_edges,
        "connector_pairs": connector_pairs,
        "internal_connector_pairs": internal_connector_pairs,
        "external_connector_pairs": connector_pairs - internal_connector_pairs,
        "unconnected_connectors": empty_connectors,
        "station_geopositions_bound_to_catalog": catalog is not None,
        "dtd_loaded": False,
        "scope": ("ordered saved worksheet set, reciprocal internal and external Connectors and compiled stock DTD template"
                  if args.documents is not None else "single closed local worksheet, compiled stock DTD template, no external DTD loads"),
    }


def _validate_strict_consumer(xml, dtd):
    try:
        from lxml import etree
    except ImportError as exc:
        raise APIError("NATIVE_OTML_STRICT_DTD_VALIDATOR_UNAVAILABLE",
                       "The opt-in strict OTML consumer requires lxml") from exc

    # Validate only the supplied local sidecar. The document's DOCTYPE stays
    # byte-for-byte intact, but this parse never resolves its URI.
    try:
        validator = etree.DTD(BytesIO(dtd))
        parser = etree.XMLParser(load_dtd=False, resolve_entities=False, no_network=True)
        document = etree.fromstring(xml, parser=parser)
        validator.assertValid(document)
    except (etree.DTDParseError, etree.DocumentInvalid, etree.XMLSyntaxError) as exc:
        raise APIError("NATIVE_OTML_STRICT_DTD_REJECTED",
                       "The stock OTML payload is invalid against the reviewed consumer DTD", str(exc)[:540]) from exc


def _strict_consumer_xml(original_xml, text_encoding):
    xml = original_xml if text_encoding == "utf-8" else original_xml.decode(text_encoding).encode("utf-8")
    root = ElementTree.fromstring(xml)
    identifiers = [node.attrib["id"] for node in root.iter() if node.tag in ("leaf", "station")]
    _require(len(identifiers) == len(set(identifiers)), "Duplicate original OTML identifiers")
    used = {identifier for identifier in identifiers if XML_NAME.fullmatch(identifier)}
    renamed = {}
    for identifier in identifiers:
        if identifier in used:
            continue
        base = "_" + re.sub(r"[^A-Za-z0-9_.:-]", "_", identifier)
        candidate, suffix = base, 1
        while candidate in used:
            candidate = f"{base}_{suffix}"
            suffix += 1
        used.add(candidate)
        renamed[identifier] = candidate
    if not renamed:
        return xml, renamed

    for node in root.iter():
        for field in IDENTIFIER_FIELDS.get(node.tag, ()):
            identifier = node.attrib.get(field)
            if identifier in renamed:
                node.set(field, renamed[identifier])
    xml_body = ElementTree.tostring(root, encoding="utf-8")
    serialized = XML_DECL + DOCTYPE + xml_body + (b"\n" if xml.endswith(b"\n") else b"")
    return (serialized.replace(b"\n", b"\r\n") if b"\r\n" in xml else serialized), renamed


def _normalized_connector_source(path, raw):
    root, version = writer.load_next_compatible(raw)
    models, by_id = route_factory.document(root)
    connectors = _saved_connectors(models)
    repairs = []
    for end_id, (old_name, peer_id, internal) in connectors.items():
        if not internal:
            continue
        peer = connectors.get(peer_id)
        _require(bool(old_name) and end_id >= 0 and peer_id >= 0 and peer_id != end_id and
                 peer is not None and bool(peer[0]) and peer[1:] == (end_id, True),
                 f"Internal Connector {path.stem}:{end_id} has no exact reciprocal named peer")
        if old_name != path.stem:
            group = by_id[end_id].contents[25]
            group.value = path_functions.fresh_string(group.value, path.stem)
        if end_id < peer_id and (old_name, peer[0]) != (path.stem, path.stem):
            repairs.append({"document": path.stem, "connector_end_ids": [end_id, peer_id],
                            "stored_target_documents": [old_name, peer[0]]})
    return (writer.dump_verified(root, version) if repairs else raw), repairs


class NativeOtMlSourceTools(ArchiveTools):
    def prepare_strict_consumer(self, args):
        target = project_target(self, args)
        # Use the stock verifier and its semantically exact graph comparison
        # first. The derived DTD never substitutes for the original-byte check.
        original_args = VerifyNativeOtMl(**{
            key: value for key, value in args.model_dump().items() if key in VerifyNativeOtMl.model_fields
        })

        def recheck():
            return verify_native_otml_export(original_args)

        original = recheck()
        source = _xml_path(args.target_path)
        try:
            original_xml = _bound_bytes(source, args.xml_sha256)
            original_dtd = _bound_bytes(source.with_suffix(".dtd"), args.dtd_sha256)
            xml, identifier_rewrites = _strict_consumer_xml(original_xml, original["xml_text_encoding"])
        except (OSError, ValueError, ElementTree.ParseError) as exc:
            raise APIError("NATIVE_OTML_STRICT_DTD_REJECTED", str(exc)[:540]) from exc
        dtd = STRICT_CONSUMER_DTD.replace(b"\n", b"\r\n") if b"\r\n" in original_dtd else STRICT_CONSUMER_DTD
        members = {"otml.xml": xml, "otml.dtd": dtd}

        def validate_bundle(files):
            _require(files == members, "The consumer pair differs from the reviewed XML and derived DTD")
            _validate_strict_consumer(files["otml.xml"], files["otml.dtd"])

        validate_bundle(members)
        result = {
            "preview_only": args.preview_only, "saved": False,
            "original_export": original, "original_dtd_path": str(source.with_suffix(".dtd")),
            "consumer_member_sha256": {name: sha(blob) for name, blob in members.items()},
            "xml_payload_preserved": xml == original_xml, "strict_dtd_validation_passed": True,
            "xml_identifier_rewrites": identifier_rewrites,
            "added_declarations": ["station.geoposition", "leaf.connector", "signal.side"],
            "external_resources_loaded": False,
        }
        if args.preview_only:
            return result

        from .current_archive.windows_publish import publish_project

        published = publish_project(self.root, target, members, recheck=recheck,
                                    validate_bundle=validate_bundle, empty_directories=())
        return {**result, "saved": True, "target_directory": published["target_directory"],
                "consumer_xml_path": str(target / "otml.xml"), "consumer_dtd_path": str(target / "otml.dtd"),
                "publication": published}

    def prepare(self, args):
        require_authorization(self.root)
        target = project_target(self, args)
        inputs = {}

        def bound(source, suffix):
            path = self.path(source.path)
            _require(path.suffix.casefold() == suffix and path not in inputs, "Select each exact typed source once")
            raw = self.secure_bytes(path)
            _require(sha(raw) == source.sha256, f"Source bytes changed: {path.name}")
            inputs[path] = raw
            return path, raw

        try:
            docs, required = [], []
            for source in args.documents:
                path, raw = bound(source, ".opentrack")
                candidate, repairs = _normalized_connector_source(path, raw)
                docs.append((path, candidate))
                required.extend(repairs)
            stations_path, stations = bound(args.stations, ".stations")
            station_exchange.read_catalog(stations)
            geometry, _, links, local, empty = _source_geometry(docs, allow_connectors=True)
            selected = [row.model_dump() for row in args.internal_connector_target_repairs]
            _require(len({(row["document"], *row["connector_end_ids"]) for row in selected}) == len(selected)
                     and all(row in required for row in selected), "Each approval must match one exact source Connector pair")
            missing = [row for row in required if row not in selected]
            plan = [{"source_path": str(path), "source_sha256": sha(inputs[path]),
                     "candidate_sha256": sha(blob)} for path, blob in docs]
            result = {"preview_only": args.preview_only, "saved": False,
                      "required_internal_connector_repairs": required, "unapproved_repairs": missing,
                      "worksheet_plan": plan, "stations_source_sha256": sha(stations),
                      "native_export_executed": False,
                      "node_count": len(geometry[1]), "internal_connector_pairs": local,
                      "external_connector_pairs": links - local, "unconnected_connectors": empty}
            if args.preview_only:
                return result
            _require(not missing, "Approve the exact stored names of every required Connector pair")
            members = {path.name: blob for path, blob in docs}
            members[stations_path.name] = stations
            result.update(
                prepared_documents=[{"source_path": str(target / path.name), "source_sha256": sha(blob)}
                                    for path, blob in docs],
                prepared_stations_path=str(target / stations_path.name), prepared_stations_sha256=sha(stations),
            )

            def recheck():
                for path, raw in inputs.items():
                    _require(self.secure_bytes(path) == raw, f"Source bytes changed before publication: {path.name}")

            return publish_candidate(self, target, members, result, recheck, require_run=False)
        except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError) as exc:
            raise APIError("NATIVE_OTML_SOURCE_SET_REJECTED", str(exc)[:540]) from exc


def tool_definitions(root=None):
    rows = [(
        "opentrack_verify_native_otml_export",
        "Cold-read SHA-bound original otml.xml and otml.dtd and compare stations, nodes, physical and connector edges, signals and station coordinates with the exact worksheet set.",
        VerifyNativeOtMl, verify_native_otml_export,
    )]
    if root is not None:
        tools = NativeOtMlSourceTools(root)
        rows.append((
            "opentrack_prepare_native_otml_source_set",
            "Review historical native internal Connector target names and publish a fresh ordered worksheet and Stations set for original OTML export.",
            PrepareNativeOtMlSourceSet, tools.prepare, False, False,
        ))
        rows.append((
            "opentrack_prepare_native_otml_strict_consumer",
            "Verify the SHA-bound original OTML export and optionally publish a UTF-8 XML copy with a strict consumer DTD. "
            "Adds the native geoposition, leaf connector and signal side DTD declarations and fixes invalid XML identifiers and their references. "
            "Preserves XML bytes when the encoding and identifiers already comply.",
            PrepareNativeOtMlStrictConsumer, tools.prepare_strict_consumer, False, False,
        ))
    return rows
