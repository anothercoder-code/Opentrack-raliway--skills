"""Check stock OTML text validation and strict consumer declarations."""

from xml.etree import ElementTree

import pytest
from pydantic import ValidationError

from opentrack_ai.errors import APIError
from opentrack_ai.runtime_otml_tools import (
    DOCTYPE, DTD, STRICT_CONSUMER_DTD, XML_DECL, PrepareNativeOtMlStrictConsumer, _compare_xml,
    _strict_consumer_xml, _validate_strict_consumer,
)


pytest.importorskip('lxml.etree')

SOURCE = XML_DECL + DOCTYPE + b'''<otml>
<element><station id="EA_26" label="EA"><position x="130.000000" y="50.000000"/>
<geoposition x="0" y="-50" z="8"/></station></element>
<element><node station="EA_26" profile="true"><position x="30.000000" y="30.000000"/>
<leaf id="EA_0" align="left" connector="true"/><leaf id="EA_1" align="right"/></node></element>
<element><signal element="EA_1" type="1" side="left"/></element>
</otml>'''


def source_geometry(label):
    return (
        [({'id': 'EA_26', 'label': label}, (130, 50))],
        [({'station': 'EA_26', 'profile': 'true'}, (30, 30), [
            {'id': 'EA_0', 'align': 'left', 'connector': 'true'}, {'id': 'EA_1', 'align': 'right'},
        ])],
        [], [{'element': 'EA_1', 'type': '1', 'side': 'left'}],
    )


@pytest.mark.parametrize(('label', 'encoding'), [
    ('EA', 'utf-8'), ('HJ\u00c4L', 'utf-8'), ('HJ\u00c4L', 'cp1252'), ('\u00c3\u00a5', 'cp1252'),
])
def test_text_encoding_is_selected_by_exact_source_geometry(label, encoding):
    xml = SOURCE.replace(b'label="EA"', f'label="{label}"'.encode(encoding))
    catalog = {label: {'coord_x_m': 0, 'coord_y_m': -50, 'altitude_m': 8}}
    counts, matched_encoding = _compare_xml(xml, source_geometry(label), catalog)
    assert matched_encoding == encoding
    assert counts == {'station': 1, 'node': 1, 'edge': 0, 'signal': 1, 'station_geopositions': 1}
    consumer_xml, renamed = _strict_consumer_xml(xml, matched_encoding)
    assert not renamed and consumer_xml == xml.decode(matched_encoding).encode('utf-8')
    _validate_strict_consumer(consumer_xml, STRICT_CONSUMER_DTD)


def test_strict_consumer_renames_invalid_ids_and_refs_without_collisions():
    xml = (SOURCE.replace(b'EA_26', b'01_Plan_26').replace(b'EA_0', b'01_Plan_0')
           .replace(b'id="EA_1"', b'id="_01_Plan_0"').replace(b'element="EA_1"', b'element="01_Plan_0"')
           .replace(b'label="EA"', b'label="01_Plan_26"')
           .replace(b'</otml>', b'<element><edge from="01_Plan_0" to="_01_Plan_0" length="0"/></element>\n</otml>'))
    with pytest.raises(APIError) as original:
        _validate_strict_consumer(xml, STRICT_CONSUMER_DTD)
    assert original.value.code == 'NATIVE_OTML_STRICT_DTD_REJECTED'
    consumer_xml, renamed = _strict_consumer_xml(xml, 'utf-8')
    assert renamed == {'01_Plan_0': '_01_Plan_0_1', '01_Plan_26': '_01_Plan_26'}
    _validate_strict_consumer(consumer_xml, STRICT_CONSUMER_DTD)
    root = ElementTree.fromstring(consumer_xml)
    station = root.find('element/station')
    assert station.attrib == {'id': '_01_Plan_26', 'label': '01_Plan_26'}
    assert root.find('element/node').attrib['station'] == '_01_Plan_26'
    assert root.find('element/signal').attrib['element'] == '_01_Plan_0_1'
    assert root.find('element/edge').attrib == {'from': '_01_Plan_0_1', 'to': '_01_Plan_0', 'length': '0'}


def test_legacy_bytes_do_not_bypass_bound_station_or_markup_checks():
    xml = SOURCE.replace(b'label="EA"', b'label="HJ\xc4L"')
    with pytest.raises(ValueError, match='Windows-1252: Native OTML station structure or attributes differ'):
        _compare_xml(xml, source_geometry('EA'))
    with pytest.raises(ValueError, match='Unexpected markup declaration'):
        _compare_xml(xml + b'<!--extra-->', source_geometry('HJ\u00c4L'))


def test_strict_consumer_accepts_original_extensions_after_dtd_declarations_are_added():
    with pytest.raises(APIError) as original:
        _validate_strict_consumer(SOURCE, DTD)
    assert original.value.code == 'NATIVE_OTML_STRICT_DTD_REJECTED'
    _validate_strict_consumer(SOURCE, STRICT_CONSUMER_DTD)
    _validate_strict_consumer(SOURCE.replace(b' z="8"', b''), STRICT_CONSUMER_DTD)
    _validate_strict_consumer(SOURCE.replace(b'<geoposition x="0" y="-50" z="8"/>', b''), STRICT_CONSUMER_DTD)


@pytest.mark.parametrize(('old', 'new'), [
    (b'connector="true"', b'connector="false"'),
    (b' side="left"', b''),
    (b'side="left"', b'side="center"'),
    (b'side="left"', b'side="left" unknown="true"'),
    (b'geoposition', b'extraposition'),
    (b' y="-50"', b''),
    (b'element="EA_1"', b'element="missing"'),
])
def test_consumer_dtd_still_rejects_unknown_attributes_tags_and_references(old, new):
    with pytest.raises(APIError) as error:
        _validate_strict_consumer(SOURCE.replace(old, new), STRICT_CONSUMER_DTD)
    assert error.value.code == 'NATIVE_OTML_STRICT_DTD_REJECTED'


def test_strict_consumer_publication_requires_a_fresh_target_argument():
    args = {'source_path': 'D:/example.opentrack', 'source_sha256': '0' * 64,
            'target_path': 'D:/output/otml.xml', 'xml_sha256': '1' * 64, 'dtd_sha256': '2' * 64,
            'preview_only': False}
    with pytest.raises(ValidationError, match='explicit fresh target_directory'):
        PrepareNativeOtMlStrictConsumer(**args)
