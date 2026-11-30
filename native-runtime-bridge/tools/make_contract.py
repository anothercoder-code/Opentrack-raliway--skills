"""Read the stock OpenTrack.exe PE bytes and OTReverse metadata; never load or execute the PE."""
import argparse
import hashlib
import json
import os
import pathlib
import struct

ROOT = pathlib.Path(__file__).resolve().parents[1]
STOCK_SHA256 = "f1274d5c03ac7fe07196c999eb088e6de7414a1da55b0276d3956513c866f104"
OPENSTEP_DLL_SHA256 = {
    "nextpdo.dll": "85afaa0c35ee8eab59bf68f9ea9cef0ab8324619245bc87507e382cce233e1e7",
    "Foundation.dll": "3f33e3e33d144ef265a0e0d7b87b54ec147cdd6aae2838d3977a5763541b1b89",
    "AppKit.dll": "ccf61f59340d7f4b31664d1f26ef9ee6aa4930439b46c38c26771c5c2af53323",
}

CLASSES = [
    "OTController",
    "OTDocument",
    "OTDocView",
    "OTGraphicModel",
    "OTGraphicView",
    "OTEndModel",
    "OTEdgeModel",
    "OTElement",
    "OTRoute",
    "OTSecurityArray",
    "OTOrgArray",
    "OTMutableArray",
    "OTSim",
    "OTSimCourse",
    "OTSimProcess",
    "OTSimProcessList",
    "OTSimProcessReserveTry",
    "OTDestGroup",
]

IVARS = {
    "OTDocument": ["graphicArray", "docFileName", "docWindow"],
    "OTDocView": ["document", "gList"],
    "OTGraphicModel": ["identification", "graphicView", "loc"],
    "OTGraphicView": ["graphicModel"],
    "OTEndModel": ["related", "firstEdge", "secondEdge", "element", "routeList", "stationEndType"],
    "OTEdgeModel": ["end1", "end2", "xLinkTo", "xLinkFrom"],
    "OTElement": ["ends", "doc"],
    "OTSim": ["simulationState"],
    "OTSimCourse": ["courseState"],
    "OTSimProcessReserveTry": ["destGroup"],
}

CLASS_METHOD_SPECS = [
    ("OTDocument", "documentList"),
]

INSTANCE_METHOD_SPECS = [
    # OTController
    ("OTController", "doOpen:asGModel:openWithoutImages:"),
    ("OTController", "docClose:ask:"),
    ("OTController", "currentDocument"),
    ("OTController", "simulation"),
    # OTDocument
    ("OTDocument", "documentView"),
    ("OTDocument", "graphicArray"),
    ("OTDocument", "fileNameWithPathAndExtension"),
    ("OTDocument", "docFileName"),
    ("OTDocument", "setFileName:"),
    ("OTDocument", "setDirty:"),
    ("OTDocument", "save:asGModel:"),
    ("OTDocument", "resetElementsOfArray:andCreateElementsForArray:askToReset:"),
    ("OTDocument", "cutVerticesOfArray:"),
    # OTGraphicModel
    ("OTGraphicModel", "identification"),
    ("OTGraphicModel", "loc:"),
    ("OTGraphicModel", "angle"),
    ("OTGraphicModel", "document"),
    ("OTGraphicModel", "graphicView"),
    ("OTGraphicModel", "isEndModel"),
    ("OTGraphicModel", "isEdgeModel"),
    ("OTGraphicModel", "isElement"),
    # OTEndModel
    ("OTEndModel", "init::"),
    ("OTEndModel", "setStationEndType:"),
    ("OTEndModel", "stationEndType"),
    ("OTEndModel", "setRelated:"),
    ("OTEndModel", "related"),
    ("OTEndModel", "getFirstEdge"),
    ("OTEndModel", "getSecondEdge"),
    ("OTEndModel", "element"),
    ("OTEndModel", "routeList"),
    ("OTEndModel", "vertexName"),
    ("OTEndModel", "setVertexName:"),
    ("OTEndModel", "switchTime_s"),
    ("OTEndModel", "setSwitchTime_s:"),
    ("OTEndModel", "switchDefaultPosition"),
    ("OTEndModel", "setSwitchDefaultPosition:"),
    ("OTEndModel", "hasInsulatedJoint"),
    ("OTEndModel", "setHasInsulatedJoint:"),
    ("OTEndModel", "hasAxleCounter"),
    ("OTEndModel", "setHasAxleCounter:"),
    ("OTEndModel", "isSwitch"),
    ("OTEndModel", "searchRoutes"),
    ("OTEndModel", "fetchRoutes"),
    ("OTEndModel", "delete"),
    # OTEdgeModel
    ("OTEdgeModel", "initFromEnds:::"),
    ("OTEdgeModel", "end1"),
    ("OTEdgeModel", "end2"),
    ("OTEdgeModel", "element"),
    ("OTEdgeModel", "length"),
    ("OTEdgeModel", "setLength:"),
    ("OTEdgeModel", "gradient"),
    ("OTEdgeModel", "setGradient:"),
    ("OTEdgeModel", "radius"),
    ("OTEdgeModel", "setRadius:"),
    ("OTEdgeModel", "trackName"),
    ("OTEdgeModel", "setTrackName:"),
    ("OTEdgeModel", "lineName"),
    ("OTEdgeModel", "setLineName:"),
    ("OTEdgeModel", "equalSpeed"),
    ("OTEdgeModel", "setEqualSpeed:"),
    ("OTEdgeModel", "setSpeed12:atIndex:"),
    ("OTEdgeModel", "setSpeed21:atIndex:"),
    ("OTEdgeModel", "speed12AtIndex:"),
    ("OTEdgeModel", "speed21AtIndex:"),
    ("OTEdgeModel", "speedKeys"),
    ("OTEdgeModel", "xLinkTo"),
    ("OTEdgeModel", "xLinkFrom"),
    ("OTEdgeModel", "setXLinkTo:"),
    ("OTEdgeModel", "setXLinkFrom:"),
    ("OTEdgeModel", "removeXLinkTo"),
    ("OTEdgeModel", "removeXLinkFrom"),
    ("OTEdgeModel", "deleteXLink"),
    ("OTEdgeModel", "delete"),
    # OTElement
    ("OTElement", "initWithEnd:"),
    ("OTElement", "unionEdgeElements::"),
    ("OTElement", "ends"),
    ("OTElement", "document"),
    ("OTElement", "reservedForSimCourse"),
    ("OTElement", "occState"),
    ("OTSim", "simulationTime"),
    ("OTSim", "simulationStep_s"),
    ("OTSim", "step"),
    ("OTSim", "simCourseWithCourseID:"),
    ("OTSim", "sequence"),
    ("OTSimCourse", "courseID"),
    ("OTSimCourse", "numberOfBrakingForRoutes"),
    ("OTSimCourse", "numberOfStopAtSignals"),
    ("OTSimCourse", "lastStopAtSignalTime_s"),
    ("OTSimCourse", "dispatchingPriority"),
    ("OTSimCourse", "destGroup"),
    ("OTSimCourse", "headSimPosition"),
    ("OTSimProcess", "time"),
    ("OTSimProcess", "processState"),
    ("OTSimProcessReserveTry", "simCourse"),
    ("OTSimProcessReserveTry", "simPosition"),
    ("OTSimProcessReserveTry", "triesToReserveEdge:"),
    ("OTDestGroup", "routeForSimPos:"),
    # Route inspection hierarchy
    ("OTSecurityArray", "routeName"),
    ("OTSecurityArray", "indexOfEdge:"),
    ("OTOrgArray", "arrayName"),
    ("OTOrgArray", "firstEnd"),
    ("OTOrgArray", "lastEnd"),
    ("OTMutableArray", "count"),
    ("OTMutableArray", "objectAtIndex:"),
]


def _c_escape(text):
    return text.replace("\\", "\\\\").replace('"', '\\"')


def _find_iat_rva(raw, sections, imp_rva, target_dll, target_func):
    def rva_to_off(rva):
        for begin, length, disk in sections:
            if begin <= rva < begin + length:
                return disk + (rva - begin)
        raise ValueError(f"Unmapped RVA {hex(rva)}")

    def read_cstr(rva):
        off = rva_to_off(rva)
        end = raw.index(b"\0", off)
        return raw[off:end].decode("ascii", errors="replace")

    off = rva_to_off(imp_rva)
    while True:
        oft, _ts, _fwd, name_rva, ft = struct.unpack_from("<IIIII", raw, off)
        if not (oft or name_rva or ft):
            break
        dll = read_cstr(name_rva)
        if dll.lower() == target_dll.lower():
            thunk_rva = oft if oft else ft
            t_off = rva_to_off(thunk_rva)
            idx = 0
            while True:
                val = struct.unpack_from("<I", raw, t_off + idx * 4)[0]
                if val == 0:
                    break
                if not (val & 0x80000000):
                    fn = read_cstr(val + 2)
                    if fn == target_func:
                        return ft + idx * 4
                idx += 1
        off += 20
    raise RuntimeError(f"IAT import {target_dll}!{target_func} not found")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--app",
        type=pathlib.Path,
        default=os.environ.get("OT_RUNTIME_STOCK_EXE") or r"D:\opentrack\OpenTrack.app\OpenTrack.exe",
        help="Stock OpenTrack.exe path (read as bytes only).",
    )
    parser.add_argument(
        "--metadata-bank",
        type=pathlib.Path,
        default=os.environ.get("OT_RUNTIME_METADATA_BANK") or r"D:\opentrack\OTReverse\20261027-bank-v027-timetable-export",
        help="OTReverse recovered metadata bank directory.",
    )
    args = parser.parse_args()
    app_path = args.app.expanduser().resolve(strict=True)
    bank_path = args.metadata_bank.expanduser().resolve(strict=True)

    raw = app_path.read_bytes()
    actual_sha = hashlib.sha256(raw).hexdigest()
    assert actual_sha == STOCK_SHA256, f"Unexpected OpenTrack.exe SHA-256: {actual_sha}"

    pe = struct.unpack_from("<I", raw, 0x3C)[0]
    assert raw[pe : pe + 4] == b"PE\0\0"
    machine, sec_count, timestamp = struct.unpack_from("<HHI", raw, pe + 4)
    opt_size = struct.unpack_from("<H", raw, pe + 20)[0]
    opt = pe + 24
    assert machine == 0x14C and struct.unpack_from("<H", raw, opt)[0] == 0x10B
    image_base = struct.unpack_from("<I", raw, opt + 28)[0]
    image_size = struct.unpack_from("<I", raw, opt + 56)[0]
    imp_rva, _imp_size = struct.unpack_from("<II", raw, opt + 96 + 8)

    sections = []
    for i in range(sec_count):
        p = opt + opt_size + i * 40
        vsize, vrva, disk_size, disk_off = struct.unpack_from("<IIII", raw, p + 8)
        sections.append((vrva, max(vsize, disk_size), disk_off))

    def read_va(va, size):
        rva = va - image_base
        for begin, length, disk in sections:
            if begin <= rva and rva + size <= begin + length:
                return raw[disk + rva - begin : disk + rva - begin + size]
        raise ValueError(f"Unmapped VA {hex(va)}")

    alert_iat_rva = _find_iat_rva(raw, sections, imp_rva, "AppKit.dll", "NSRunAlertPanel")

    all_metas = {}
    for meta_path in bank_path.glob("modules/*/classes/*/metadata.json"):
        meta = json.loads(meta_path.read_text(encoding="utf-8"))
        nc = meta.get("native_class")
        if nc:
            all_metas[nc["class"]] = meta

    classes = []
    ivars = []
    for cls_name in CLASSES:
        assert cls_name in all_metas, f"Missing class metadata: {cls_name}"
        nc = all_metas[cls_name]["native_class"]
        classes.append(
            {
                "name": cls_name,
                "rva": int(nc["address"], 16) - image_base,
                "size": nc["size"],
            }
        )
        for ivar_name in IVARS.get(cls_name, []):
            iv = next(v for v in nc["ivars"] if v["name"] == ivar_name)
            ivars.append(
                {
                    "class": cls_name,
                    "name": iv["name"],
                    "types": iv["types"],
                    "offset": iv["offset"],
                }
            )

    def resolve_methods(specs, kind):
        out = []
        for cls_name, sel in specs:
            meta = all_metas[cls_name]
            nc = meta["native_class"]
            pool = list(nc.get("class_methods" if kind == "class" else "methods", []))
            if kind == "instance":
                for cat in meta.get("categories", []):
                    pool.extend(cat.get("methods", []))
            found = [m for m in pool if m["name"] == sel]
            assert len(found) == 1, f"Expected 1 {kind} method for {cls_name}.{sel}, got {len(found)}"
            m = found[0]
            va = int(m["imp"], 16)
            out.append(
                {
                    "class": cls_name,
                    "selector": sel,
                    "types": m["types"],
                    "rva": va - image_base,
                    "prefix": read_va(va, 16).hex(),
                    "is_class": kind == "class",
                }
            )
        return out

    class_methods = resolve_methods(CLASS_METHOD_SPECS, "class")
    instance_methods = resolve_methods(INSTANCE_METHOD_SPECS, "instance")
    methods = class_methods + instance_methods

    contract = {
        "schema": 1,
        "sha256": STOCK_SHA256,
        "image_base": image_base,
        "image_size": image_size,
        "timestamp": timestamp,
        "iat_nsrunalertpanel_rva": alert_iat_rva,
        "openstep_dll_sha256": OPENSTEP_DLL_SHA256,
        "classes": classes,
        "ivars": ivars,
        "methods": methods,
    }
    (ROOT / "contract.json").write_text(json.dumps(contract, indent=2) + "\n", encoding="ascii")

    lines = [
        "/* Generated by tools/make_contract.py from stock PE bytes and OTReverse metadata. */",
        f'#define RB_SHA256 "{STOCK_SHA256}"',
        f"#define RB_IMAGE_BASE 0x{image_base:08x}u",
        f"#define RB_IMAGE_SIZE 0x{image_size:08x}u",
        f"#define RB_TIMESTAMP 0x{timestamp:08x}u",
        f"#define RB_IAT_NSRUNALERTPANEL_RVA 0x{alert_iat_rva:08x}u",
        f'#define RB_NEXTPDO_SHA256 "{OPENSTEP_DLL_SHA256["nextpdo.dll"]}"',
        f'#define RB_FOUNDATION_SHA256 "{OPENSTEP_DLL_SHA256["Foundation.dll"]}"',
        f'#define RB_APPKIT_SHA256 "{OPENSTEP_DLL_SHA256["AppKit.dll"]}"',
        f"#define RB_CLASS_COUNT {len(classes)}u",
        f"#define RB_IVAR_COUNT {len(ivars)}u",
        f"#define RB_METHOD_COUNT {len(methods)}u",
        "static const RbClassContract rb_classes[RB_CLASS_COUNT] = {",
    ]
    for c in classes:
        lines.append(f'    {{"{c["name"]}", 0x{c["rva"]:x}u, {c["size"]}u}},')
    lines.append("};")
    lines.append("static const RbIvarContract rb_ivars[RB_IVAR_COUNT] = {")
    for iv in ivars:
        lines.append(
            f'    {{"{iv["class"]}", "{iv["name"]}", "{_c_escape(iv["types"])}", {iv["offset"]}}},'
        )
    lines.append("};")
    lines.append("static const RbMethodContract rb_methods[RB_METHOD_COUNT] = {")
    for m in methods:
        raw_bytes = bytes.fromhex(m["prefix"])
        hex_list = ",".join(f"0x{b:02x}" for b in raw_bytes)
        is_cls = 1 if m["is_class"] else 0
        lines.append(
            f'    {{"{m["class"]}", "{m["selector"]}", "{_c_escape(m["types"])}", 0x{m["rva"]:x}u, {is_cls}, {{{hex_list}}}}},'
        )
    lines.append("};")

    src_dir = ROOT / "src"
    src_dir.mkdir(parents=True, exist_ok=True)
    (src_dir / "contract.inc").write_text("\n".join(lines) + "\n", encoding="ascii")
    print(
        json.dumps(
            {
                "status": "ok",
                "classes": len(classes),
                "ivars": len(ivars),
                "class_methods": len(class_methods),
                "instance_methods": len(instance_methods),
                "iat_nsrunalertpanel_rva": hex(alert_iat_rva),
            }
        )
    )


if __name__ == "__main__":
    main()
