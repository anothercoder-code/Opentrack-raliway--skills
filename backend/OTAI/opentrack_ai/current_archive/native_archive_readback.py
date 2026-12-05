"""Compare saved object graphs across stock OpenStep archiver round trips."""

import struct

from . import writer


def f32_bits(value):
    if isinstance(value, writer.WireFloat) and value.encoding == b'f':
        return value.bits if value.byte_order == 'little' else value.bits[::-1]
    return struct.pack('<f', float(value))


def _canonicalize_openstep_archive(root):
    """Normalize pure OpenStep NSArchiver token/Class/immutable-singleton sharing."""
    root._root_token = None
    classes = {}
    singletons = {}
    replaced = {}

    def canon_class(clazz):
        if clazz is None:
            return None
        superclass = canon_class(clazz.superclass)
        key = (clazz.name, clazz.version, id(superclass))
        if key not in classes:
            classes[key] = writer.Class(clazz.name, clazz.version, superclass)
        return classes[key]

    def color_atom(atom):
        if isinstance(atom, float):
            return ('f', f32_bits(atom))
        return (type(atom).__name__, atom)

    def visit(value):
        if isinstance(value, writer.GenericArchivedObject):
            if id(value) in replaced:
                return replaced[id(value)]
            value.clazz = canon_class(value.clazz)
            cls_name = value.clazz.name
            if (cls_name == b'NSString' and len(value.contents) == 1
                    and value.clazz.version == 1 and value.contents[0].encodings == [b'+']
                    and value.contents[0].value == b''):
                value.contents[0]._token = None
                canonical = singletons.setdefault(value.clazz, value)
                replaced[id(value)] = canonical
                return canonical
            replaced[id(value)] = value
            for group in value.contents:
                group._token = None
                for index, atom in enumerate(group.values):
                    if isinstance(atom, writer.SharedString):
                        group.values[index] = writer.SharedString(atom.data)
                    else:
                        group.values[index] = visit(atom)
            if (cls_name == b'NSColor' and value.clazz.version == 0
                    and [group.encodings for group in value.contents] == [[b'c'], [b'f', b'f']]):
                key = (
                    value.clazz,
                    tuple((tuple(g.encodings), tuple(color_atom(a) for a in g.values)) for g in value.contents),
                )
                canonical = singletons.setdefault(key, value)
                replaced[id(value)] = canonical
                return canonical
            return value
        if isinstance(value, writer.Array) and not isinstance(value.elements, bytes):
            value.elements = [visit(item) for item in value.elements]
            return value
        if isinstance(value, writer.GenericStruct):
            value.fields = [visit(item) for item in value.fields]
            return value
        return value

    return visit(root)


def native_graph_fingerprint(root):
    """Fingerprint a disposable decoded graph after normalizing archiver metadata."""
    return writer.fingerprint(_canonicalize_openstep_archive(root))
