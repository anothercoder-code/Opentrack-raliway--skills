"""Current-schema Edge attribute setters. Pure bytes; no GUI or engine.

Global modelID selection deliberately keeps legitimate End/Route observers.
No child mutable tables are changed, so shared speed tables remain untouched.
"""
import math
import struct
from opentrack_ai.current_archive import writer as w, route_factory as rf
from opentrack_ai.current_archive import graph_references as gr
from opentrack_ai.current_archive.station_operations import _snapshot

class EdgeError(ValueError): pass
FIELDS = {
    'length_m': (9, 1, '0x4baf1c'),
    'radius_raw': (9, 2, '0x4bb368'),
    'gradient_raw': (9, 3, '0x4bbbc4'),
    'tunnel_type': (9, 0, '0x4bc8d8'),
    'tunnel_factor': (9, 0, '0x4bc8d8'),
    'pilot_line': (9, 4, '0x4bc8d8'),
    'overlap_slip': (9, 5, '0x4bc8d8'),
    'rack_rail': (11, 0, '0x4bc8d8'),
}
TUNNEL_TYPES = {'none': 1, 'single_smooth': 2, 'double_smooth': 3,
                'single_rough': 4, 'double_rough': 5}
TUNNEL_NAMES = {code: name for name, code in TUNNEL_TYPES.items()}
SPECIAL_FIELDS = frozenset({'tunnel_type', 'tunnel_factor', 'pilot_line', 'overlap_slip', 'rack_rail'})

def require(ok, message):
    if not ok: raise EdgeError(message)

def integer(v):
    require(type(v) is int and -(2**31)<=v<2**31, 'Exact signed int32 required')
    return v

def native_float(v):
    require(type(v) in (int,float), 'Exact int or float required; bool/string refused')
    try:
        require(math.isfinite(v), 'Finite API float required')
        bits=struct.pack('<f',v)
    except (OverflowError,struct.error) as ex: raise EdgeError('Float32 overflow') from ex
    require(math.isfinite(struct.unpack('<f',bits)[0]), 'Finite float32 required')
    return w.WireFloat(bits,b'f','little')

def float_report(v):
    if isinstance(v,float):
        bits=v.bits.hex() if isinstance(v,w.WireFloat) else struct.pack('<f',v).hex()
        return {'value':v if math.isfinite(v) else None,'classification': 'finite' if math.isfinite(v) else ('nan' if math.isnan(v) else 'infinity'), 'float32_bits':bits, 'byte_order':getattr(v,'byte_order','little')}
    return v

def state(blob, model_id):
    require(type(blob) is bytes,'Immutable bytes required')
    integer(model_id)
    root,version=w.load_next_compatible(blob)
    objects,counts=gr.reference_inventory(root)
    require(counts[id(root)]==0,'Aliased document root unsupported')
    # A second document would make modelID a cross-document namespace ambiguity.
    require(sum(w.kind(o)=='OTDocument' for o in objects)==1,'Multiple document namespaces refused')
    signatures={}
    for o in objects:
        cls=o.clazz; chain=[]
        while cls is not None:
            chain.append((cls.name,cls.version)); cls=cls.superclass
        sig=tuple(chain)
        require(o.clazz.name not in signatures or signatures[o.clazz.name]==sig,'Class namespace collision')
        signatures[o.clazz.name]=sig
    models,by_id=rf.document(root)
    require(model_id in by_id,'modelID absent in this document; no cross-document remapping')
    edge=by_id[model_id]
    rf.layout(edge,'OTEdgeModel',3,rf.EDGE,graphic=True)
    for end in [edge.contents[7].value,edge.contents[8].value]:
        rf.layout(end,'OTEndModel',7,rf.END,graphic=True)
        require(by_id.get(end.contents[0].value) is end,'End mapping outside selected document')
        require(edge in [end.contents[9].value,end.contents[10].value],'End/Edge reciprocal mapping absent')
    for i in (0,1,4,5):integer(edge.contents[9].values[i])
    for i in (2,3): require(isinstance(edge.contents[9].values[i],float),'Source float storage required')
    integer(edge.contents[11].value)
    return root,version,edge


def track_attributes(edge):
    track_type, _, _, _, loop_type, slip_type = edge.contents[9].values
    flags = edge.contents[11].value
    uses_factor = track_type >= 10000
    return {
        'tunnel_type_raw': track_type,
        'tunnel_type': 'factor' if uses_factor else TUNNEL_NAMES.get(track_type),
        'tunnel_factor': (track_type - 10000) / 10 if uses_factor else None,
        'loop_type_raw': loop_type,
        'pilot_line': loop_type != 1,
        'dlink_type_raw': slip_type,
        'overlap_slip': slip_type != 1,
        'rack_rail': flags >= 2,
    }


def stored_field(field, value, previous):
    if field == 'length_m':
        return integer(value)
    if field in ('radius_raw', 'gradient_raw'):
        return native_float(value)
    if field == 'tunnel_type':
        require(type(value) is str and value in TUNNEL_TYPES, 'Select a named native tunnel preset')
        return TUNNEL_TYPES[value]
    if field == 'tunnel_factor':
        from .infrastructure_ivt import tunnel

        require(type(value) in (int, float), 'Tunnel factor must be a number')
        return tunnel(str(value))
    require(type(value) is bool, f'{field} must be a boolean')
    if field == 'rack_rail':
        require(0 <= previous <= 3, 'Rack Rail edit requires the standard Edge3 speed/rack flags')
        return (previous & 1) | (2 * int(value))
    return 1 + int(value)


def patch_edge_archive(blob, model_id, changes):
    """Return (new bytes, JSON-safe report). No construction or physical validity claim.

    length_m uses native signed int32 domain (including negative values); this is
    storage/setter equivalence, NOT validation of useful railway geometry.
    radius/gradient physical units are deliberately unclaimed. Finite float32 API
    is narrower than original C float domain; untouched NaN payloads are retained.
    """
    require(type(changes) is dict and changes and set(changes)<=set(FIELDS),'Nonempty supported field dictionary required')
    require(not {'tunnel_type', 'tunnel_factor'} <= changes.keys(), 'Specify one tunnel preset or one factor')
    root, version, edge = state(blob, model_id)
    before = _snapshot(root)
    allowed = set()
    report = []
    source_floats = {field: float_report(edge.contents[9].values[FIELDS[field][1]])
                     for field in ('radius_raw', 'gradient_raw')}
    for field, value in changes.items():
        group, slot, address = FIELDS[field]
        values = edge.contents[group].values
        previous = values[slot]
        stored = stored_field(field, value, previous)
        values[slot] = stored
        allowed.add((id(edge), group, slot))
        report.append({'field': field, 'setter': address,
                       'before': float_report(previous), 'stored': float_report(stored)})
    after=_snapshot(root)
    require(before.keys()==after.keys() and all(after[k]==v for k,v in before.items() if k not in allowed),'Unexpected graph field/reference change')
    out=w.dump_verified(root,version)
    fresh,_=w.load_next_compatible(out)
    require(w.fingerprint(fresh)==w.fingerprint(root),'Fresh writer graph mismatch')
    receipt = {'operation': 'patch_edge_archive', 'model_id': model_id, 'changes': report,
               'source_float_fields': source_floats, 'whole_graph_expected_fields_only': True,
               'native_application_tested': False, 'simulation_tested': False}
    if SPECIAL_FIELDS.intersection(changes):
        _, reloaded_by_id = rf.document(fresh)
        receipt['track_attributes'] = track_attributes(reloaded_by_id[model_id])
    return out, receipt
