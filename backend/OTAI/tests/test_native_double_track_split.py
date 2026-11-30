import pytest

from opentrack_ai.native_double_track_split import occupation_events


RECORD = {'monitors': {'rear': 'REAR', 'front': 'FRONT'}}
HEADER = ('// Produced by OpenTrack: occupation parser fixture\n'
          '// Desc.   : OT_occ\n// x-Legend: [s]\n')


def rows(group, course, clocks):
    return ''.join(f'{clock}\t{group}\t{state}\t{course}\n'
                   for clock, state in zip(clocks, ('SR', 'SO', 'EO', 'ER'), strict=True))


class FakeRun:
    def __init__(self, rear_end, *, child='CHILD', child_rows=True, front_end=180):
        self.raw = {
            'OT_Occ_REAR.occ': HEADER + (rows('REAR', child, (100, 100, 220, 220)) if child_rows else '')
                + rows('REAR', 'PARENT', (50, 80, rear_end, rear_end)),
            'OT_Occ_FRONT.occ': HEADER + rows('FRONT', 'PARENT', (60, 90, front_end, 190)),
        }

    def original_text(self, name):
        return self.raw[name]


@pytest.mark.parametrize(('end', 'mode', 'exclusive', 'overlap'), [
    (100, 'exclusive_handover_at_birth', True, 0),
    (170, 'shared_until_parent_departure', False, 70),
])
def test_split_distinguishes_exclusive_and_shared_rear_modes(end, mode, exclusive, overlap):
    result = occupation_events(FakeRun(end), RECORD, 'PARENT', 'CHILD', 100.2, 1.05, 170, 200)
    assert result['rear_monitor_mode'] == mode
    assert result['rear_exclusive_handover_verified'] is exclusive
    assert result['rear_occupation_monitor_overlap_s'] == result['rear_reservation_monitor_overlap_s'] == overlap
    assert result['front_parent']['occupation_s'] == [90, 180]


@pytest.mark.parametrize(('run', 'failure'), [
    (FakeRun(170, child='OTHER'), 'other face used'),
    (FakeRun(170, child_rows=False), 'one complete timed cycle'),
    (FakeRun(170, front_end=150), 'continued parent front occupation'),
    (FakeRun(140), 'neither birth-time exclusive handover nor overlap'),
])
def test_split_rejects_unbound_or_insufficient_monitors(run, failure):
    with pytest.raises(ValueError, match=failure):
        occupation_events(run, RECORD, 'PARENT', 'CHILD', 100.2, 1.05, 170, 200)
