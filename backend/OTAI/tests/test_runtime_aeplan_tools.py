"""AePlan engineering readback against the bundled converter's GModel."""

from pathlib import Path

import pytest

from opentrack_ai.runtime_aeplan_tools import _checked_updates, _gmodel_exchange_profile


# Original a2p output of the authored 250 m line used in the stock Save acceptance.
GMODEL = (Path(__file__).parent / 'fixtures' / 'aeplan-250m-original.plist').read_bytes()
TRACK_TYPE = b'trackType = 1;'
SIGNAL_GMODEL = (
    GMODEL.replace(b'Object11, Object13);', b'Object11, Object13, ObjectSignal);', 1)
    .replace(b'signal = nil;', b'signal = ObjectSignal;', 1)
    .replace(b'  Object5 = {', b'  ObjectSignal = {isa = OTSignalModel; identification = 99; end = Object1; '
             b'signalName = "East signal"; signalType = 2; mainSignalType = 3;};\n  Object5 = {', 1)
)


def test_aeplan_readback_normalizes_stock_and_legacy_open_track_defaults():
    original = _gmodel_exchange_profile(GMODEL)
    without_track_type = _gmodel_exchange_profile(GMODEL.replace(TRACK_TYPE, b''))
    open_track_with_stored_area = _gmodel_exchange_profile(
        GMODEL.replace(TRACK_TYPE, TRACK_TYPE + b' crossSectionTunnel_m2 = 40;')
    )
    assert original == without_track_type == open_track_with_stored_area
    result = _checked_updates(original, without_track_type, open_track_with_stored_area)
    assert result['verified_edge_count'] == result['verified_tunnel_edge_count'] == 1
    assert result['tunnel_updated_edge_ids'] == []


@pytest.mark.parametrize(('baseline_fields', 'edited_fields'), [
    (TRACK_TYPE, b'trackType = 2;'),
    (b'trackType = 2; crossSectionTunnel_m2 = 40;', b'trackType = 2; crossSectionTunnel_m2 = 52.75;'),
], ids=['track-type-only', 'cross-section-only'])
def test_aeplan_readback_rejects_lost_tunnel_values(baseline_fields, edited_fields):
    original = _gmodel_exchange_profile(GMODEL.replace(TRACK_TYPE, baseline_fields))
    active = _gmodel_exchange_profile(GMODEL.replace(TRACK_TYPE, edited_fields))
    with pytest.raises(ValueError, match=r'p2a did not reproduce the active track type or tunnel cross-section on Edges \[5\]'):
        _checked_updates(original, active, original)
    result = _checked_updates(original, active, active)
    assert result['tunnel_updated_edge_ids'] == [5]
    assert result['same_mapped_track_topology']


@pytest.mark.parametrize(('fields', 'error'), [
    (b'trackType = 2.5;', 'Expected integer Edge track type'),
    (b'trackType = -1;', 'Invalid tunnel attributes on Edge 5'),
    (b'trackType = 2; crossSectionTunnel_m2 = NaN;', 'Non-finite Edge tunnel cross-section'),
    (b'trackType = 2; crossSectionTunnel_m2 = -1;', 'Invalid tunnel attributes on Edge 5'),
], ids=['fractional-track-type', 'negative-track-type', 'nonfinite-area', 'negative-area'])
def test_aeplan_readback_rejects_invalid_tunnel_values(fields, error):
    with pytest.raises(ValueError, match=error):
        _gmodel_exchange_profile(GMODEL.replace(TRACK_TYPE, fields))


def test_aeplan_readback_still_verifies_valid_kilometre_gradient_and_speed_updates():
    original = _gmodel_exchange_profile(GMODEL)
    active = _gmodel_exchange_profile(GMODEL.replace(b'locality = 0.25;', b'locality = 0.275;')
                                    .replace(b'gradient = 3.5;', b'gradient = 4.25;')
                                    .replace(b'speed12 = 88;', b'speed12 = 72;', 1))
    result = _checked_updates(original, active, active)
    assert result['kilometre_updated_end_ids'] == [3, 4]
    assert result['gradient_updated_edge_ids'] == result['speed_updated_edge_ids'] == [5]
    assert result['tunnel_updated_edge_ids'] == []


@pytest.mark.parametrize(('old', 'new'), [
    (b'East signal', b'Changed signal'),
    (b'signalType = 2;', b'signalType = 1;'),
    (b'mainSignalType = 3;', b'mainSignalType = 2;'),
    (b'mainSignalType = 3;', b'mainSignalType = 3; signalSight = 500;'),
    (b'mainSignalType = 3;', b'mainSignalType = 3; anInt = 2;'),
])
def test_aeplan_readback_rejects_lost_signal_fields(old, new):
    baseline = _gmodel_exchange_profile(SIGNAL_GMODEL)
    active = _gmodel_exchange_profile(SIGNAL_GMODEL.replace(old, new, 1))
    with pytest.raises(ValueError, match=r'p2a did not reproduce the active .* on Signals \[99\]'):
        _checked_updates(baseline, active, baseline)
    verified = _checked_updates(baseline, active, active)
    assert verified['verified_signal_count'] == 1 and verified['signal_updated_ids'] == [99]


def test_aeplan_readback_normalizes_the_original_signal_sight_and_flag_defaults():
    baseline = _gmodel_exchange_profile(SIGNAL_GMODEL)
    explicit = _gmodel_exchange_profile(SIGNAL_GMODEL.replace(
        b'mainSignalType = 3;', b'mainSignalType = 3; signalSight = 400; anInt = 0;', 1))
    assert _checked_updates(baseline, explicit, baseline)['signal_updated_ids'] == []


def test_aeplan_readback_preserves_a_quoted_signal_name_that_looks_like_an_object_reference():
    raw = SIGNAL_GMODEL.replace(b'"East signal"', b'"Object7"', 1)
    assert _gmodel_exchange_profile(raw)[-1][99][0] == 'Object7'
