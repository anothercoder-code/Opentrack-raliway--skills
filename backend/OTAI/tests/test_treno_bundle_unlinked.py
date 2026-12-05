"""Treno bundle import must accept stock exports without departure delay links."""

import pytest

from opentrack_ai.current_archive import course_factories, writer
from opentrack_ai.current_archive.treno_course_distribution_import import _read_timetable, parse_combined_source
from opentrack_ai.runtime_treno_bundle_import import XML_CLOSE, XML_HEADER, _projections

from test_named_distribution_lifecycle import timetable


DISTRIBUTION = b'''
    <distribution name="Example" type="piecewise linear">
      <step from="0.0" to="8.0" percentage="100.0"/>
    </distribution>
'''


def bundle(distribution, start_link):
    return XML_HEADER + b'''
  <courses>
    <course courseID="C01" description="" comment="" kind="" train="T" speedType="V"
            entrySpeed="0.0" onTimePerf="100.0" delayedPerf="100.0" routeReservation="Discrete"''' + start_link + b'''>
      <itinerary name="IT01" priority="1"/>
    </course>
  </courses>
  <distributions>''' + distribution + b'''</distributions>
  <itineraries>
    <itinerary name="IT01"><path name="PATH1" documentname="Diamond" id="0"/></itinerary>
  </itineraries>
  <paths><path name="PATH1" documentname="Diamond" id="0"/></paths>
''' + XML_CLOSE


@pytest.mark.parametrize(('bank', 'link', 'expected_links'), [
    (b'', b'', {}),
    (DISTRIBUTION, b'', {}),
    (DISTRIBUTION, b' startDistribution="Example"', {'C01': 'Example'}),
])
def test_original_bundle_projects_empty_unlinked_and_linked_distributions(bank, link, expected_links):
    parsed, courses_xml, _ = _projections(bundle(bank, link))
    courses, distributions, links = parse_combined_source(courses_xml)
    assert courses == parsed['courses'] and links == expected_links
    assert distributions == ({'Example': (1, [[0.0, 8.0, 100.0]])} if bank else {})
    if not bank:
        assert b'<distributions>\n\t</distributions>' in courses_xml


def test_missing_start_distribution_still_rejected():
    _, projected, _ = _projections(bundle(b'', b' startDistribution="Example"'))
    with pytest.raises(ValueError, match='Distribution from the same XML'):
        parse_combined_source(projected)


def test_unlinked_course_keeps_an_existing_empty_first_visit():
    _, projected, _ = _projections(bundle(b'', b''))
    courses, _, links = parse_combined_source(projected)
    schedule = timetable('')
    _read_timetable(schedule, schedule, links, courses)

    root, stream = writer.load_next_compatible(schedule)
    row = course_factories.timetable(root)['C01#0']
    course_factories.settext(row, 7, '10:03:00')
    with pytest.raises(ValueError, match='A field outside the selected first-visit Distribution'):
        _read_timetable(schedule, writer.dump_verified(root, stream), links, courses)


def test_unlinked_course_cannot_clear_a_saved_first_visit_distribution():
    _, projected, _ = _projections(bundle(b'', b''))
    courses, _, links = parse_combined_source(projected)
    schedule = timetable('Existing Distribution')
    with pytest.raises(ValueError, match='would overwrite a nonempty or unset Distribution at C01#0'):
        _read_timetable(schedule, timetable(''), links, courses)
