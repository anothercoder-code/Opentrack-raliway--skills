"""Shared native timetable station selection for the current and legacy archive codecs."""

from ..errors import APIError
from . import writer as w
from .signal_type_workflow.core import MAIN as MAIN_SIGNAL_TYPES


HALT_SIGNAL_TYPES = {6, 8, 9, 10, 11, 16, 17, 18, 19, 20, 21, *range(28, 39), 51, 52}
MAX_SCANNED_ENDS = 100000


def station_sign(end, *, codec=w):
    model = end.contents[12].value
    return codec.string(model.contents[7].value) if model is not None else ''


def is_station_vertex(end, *, codec=w):
    return codec.kind(end) == 'OTStationEndModel'


def halt_or_exit(end):
    signal = end.contents[11].value
    if signal is None:
        return False
    signal_type, main_type = signal.contents[8].values[:2]
    return signal_type in HALT_SIGNAL_TYPES or signal_type in MAIN_SIGNAL_TYPES and main_type == 4


def select_station_ends(sequences, ends, *, codec=w, station_vertex=None):
    """Apply the original backwards duplicate cleanup while retaining separate revisits."""
    if station_vertex is None:
        def station_vertex(end):
            return is_station_vertex(end, codec=codec)

    candidates, missing = [], []
    raw_count = 0
    if sequences and sequences[0]:
        first = sequences[0][0]
        if ends[first].contents[12].value is not None:
            candidates.append(first)
    for sequence in sequences:
        raw_count += len(sequence)
        if raw_count > MAX_SCANNED_ENDS:
            raise APIError('GENERATION_SIZE', 'A timetable station walk supports at most 100000 referenced Ends.')
        for node in sequence:
            end = ends[node]
            if station_vertex(end) or station_sign(end, codec=codec) and halt_or_exit(end):
                candidates.append(node)

    selected = list(candidates)
    index, last = len(selected) - 1, None
    while index >= 0:
        node = selected[index]
        end = ends[node]
        sign = station_sign(end, codec=codec)
        if not sign:
            if station_vertex(end):
                missing.append(list(node))
            selected.pop(index)
        elif last is not None and sign == station_sign(ends[last], codec=codec):
            if station_vertex(end):
                same = [at for at, value in enumerate(selected) if ends[value] is ends[last]]
                if same:
                    selected.pop(same[-1])
                last = node
            else:
                selected.pop(index)
        else:
            last = node
        index -= 1

    warnings = []
    if missing:
        warnings.append({'code': 'STATION_VERTEX_WITHOUT_SIGN', 'count': len(missing), 'nodes_preview': missing[:20]})
    if not selected:
        warnings.append({'code': 'TIMETABLE_NO_STATIONS', 'details': 'The original station selection produced no rows.'})
    return selected, {'scanned_ends': raw_count, 'candidate_count': len(candidates),
                      'selected_rows': len(selected), 'warnings': warnings}


def track_id(node, ends, policy, *, codec=w):
    end = ends[node]
    related = ends[(node[0], end.contents[8].value)]
    if policy == 1:
        labels = (half.contents[18].value for half in (end, related))
    elif policy == 2:
        labels = (edge.contents[19].value for half in (end, related) for slot in (9, 10)
                  if (edge := half.contents[slot].value) is not None)
    else:
        return ''
    return next((name for label in labels if label and (name := codec.string(label))), '')
