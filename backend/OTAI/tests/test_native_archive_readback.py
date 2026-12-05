from opentrack_ai.current_archive import writer
from opentrack_ai.current_archive.native_archive_readback import native_graph_fingerprint
from opentrack_ai.current_archive.saved_subgraph_copy_tools import _native_station_label_rtf_matches


def archive_graph(*, intern, break_graph_alias=False, displacement=0.0):
    base = writer.Class(b'NSObject', 0)
    graph_class = writer.Class(b'OTGraphicModel', 1, base)
    empty = writer.GenericArchivedObject(
        writer.Class(b'NSString', 1, base), contents=[writer.TypedValue(b'+', b'')],
    )
    color = writer.GenericArchivedObject(writer.Class(b'NSColor', 0, base), contents=[
        writer.TypedValue(b'c', 3), writer.TypedGroup([b'f', b'f'], [0.0, 1.0]),
    ])
    point = writer.GenericArchivedObject(graph_class, contents=[writer.TypedValue(b'f', displacement)])
    second_point = writer.GenericArchivedObject(graph_class, contents=[writer.TypedValue(b'f', displacement)])
    references = [empty, empty, color, color, point, second_point if break_graph_alias else point]
    if not intern:
        references[1] = writer.GenericArchivedObject(
            writer.Class(b'NSString', 1, writer.Class(b'NSObject', 0)), contents=empty.contents,
        )
        references[3] = writer.GenericArchivedObject(
            writer.Class(b'NSColor', 0, writer.Class(b'NSObject', 0)), contents=color.contents,
        )
    shared = writer.SharedString(b'@') if intern else None
    return writer.GenericArchivedObject(graph_class, contents=[
        writer.TypedGroup([b'@'], [value], shared) for value in references
    ])


def test_native_archive_normalizes_only_reviewed_sharing():
    candidate = archive_graph(intern=False)
    stock = archive_graph(intern=True)
    assert writer.fingerprint(candidate) != writer.fingerprint(stock)
    expected = native_graph_fingerprint(candidate)
    assert native_graph_fingerprint(stock) == expected
    assert native_graph_fingerprint(archive_graph(intern=True, break_graph_alias=True)) != expected
    assert native_graph_fingerprint(archive_graph(intern=True, displacement=-0.0)) != expected


def test_native_attached_station_label_allows_only_default_paragraph_alignment():
    before = b'{\\rtf0\\ansi\n\\pard\\tx560\\tx1120\n\n\\f0\\b\\fs28 \\cf1 J11}\n'
    saved = before.replace(b'\\tx1120\n', b'\\tx1120\\ql\\qnatural\n')
    assert _native_station_label_rtf_matches(before, before)
    assert _native_station_label_rtf_matches(before, saved)
    assert not _native_station_label_rtf_matches(before, saved.replace(b'\\ql', b'\\qr'))
    assert not _native_station_label_rtf_matches(before, saved.replace(b'\\tx560', b'\\tx570'))
    assert not _native_station_label_rtf_matches(before, saved.replace(b'J11', b'J12'))
