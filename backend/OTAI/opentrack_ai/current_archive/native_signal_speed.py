"""Read measured speeds near an exact frozen directional Signal11."""

from bisect import bisect_left, bisect_right
from typing import Annotated

from pydantic import Field, StrictInt, model_validator

from ..errors import APIError
from . import catalogs, native_evaluation_formats as fmt, writer
from .catalog_batch_reuse.course_batch import course_record
from .native_interlocking import FrozenRailwayRun, event_samples, metres_trace
from .native_result_tools import CourseOutcome, EvaluateNativeRunTools, Name
from .native_run_evaluation import basename, read_receipts
from .signal_type_workflow.core import MAIN, TYPES
from .tools import Input, PathText


Offset = Annotated[float, Field(ge=-10000, le=10000, allow_inf_nan=False)]


class SignalSpeedWindow(Input):
    label: Name
    from_signal_m: Offset
    to_signal_m: Offset
    maximum_observed_kmh: float = Field(ge=0, le=1200, allow_inf_nan=False)
    minimum_samples: int = Field(default=3, ge=1, le=10000)

    @model_validator(mode='after')
    def extent(self):
        if self.from_signal_m >= self.to_signal_m:
            raise ValueError('A speed window must have positive length along the Course')
        return self


class ReadNativeSignalSpeed(Input):
    output_directory: PathText
    evidence_directory: PathText
    course_outcomes: list[CourseOutcome] = Field(min_length=1, max_length=50)
    course_id: Name
    document: Name
    model_id: Annotated[StrictInt, Field(ge=0, le=2147483647)]
    windows: list[SignalSpeedWindow] = Field(min_length=1, max_length=12)

    @model_validator(mode='after')
    def explicit_course(self):
        ids = {item.course_id for item in self.course_outcomes}
        if self.course_id not in ids or len(ids) != len(self.course_outcomes):
            raise ValueError('Supply the exact selected Course and the complete distinct outcome roster')
        if len({window.label for window in self.windows}) != len(self.windows):
            raise ValueError('Use distinct speed window labels')
        return self


def signal_axis(run, args):
    root, _ = writer.load_next_compatible(run.dependency(run.settings['paths']['CourseFile']))
    (course,) = [item for item in map(course_record, catalogs.course_items(root))
                 if item['course_id'] == args.course_id]
    fmt.require(len(course['itineraries']) == 1, 'Select a Course with one saved Itinerary')
    itinerary, = course['itineraries']
    project = run.project
    signal = project.model((args.document, args.model_id))
    fmt.require(writer.kind(signal) == 'OTSignalModel' and signal.clazz.version == 11,
                'The selected model is not a supported saved Signal11')
    signal_type = signal.contents[8].values[0]
    fmt.require(signal_type in MAIN | {TYPES['distant'], TYPES['distant_two_aspect']},
                'The saved speed observation profile covers main and distant signals')
    owner = signal.contents[7].value
    fmt.require(owner is not None and owner.contents[11].value is signal, 'Saved signal owner is not reciprocal')
    key = project.key(owner)
    nodes, _ = project.dest_view(run.itineraries[itinerary])
    fmt.require(key[0] == args.document and nodes.count(key) == 1,
                'The signal is not on the exact Course direction')
    axis = course['output_offset_m']
    for first, second in zip(nodes, nodes[1:]):
        if first == key:
            break
        axis += project.model(project.edge_between(first, second)).contents[9].values[1]
    return itinerary, axis, {'document': args.document, 'model_id': args.model_id,
                             'end_id': key[1], 'name': catalogs.text(signal.contents[13].value),
                             'type_code': signal_type}


class NativeSignalSpeedTools(EvaluateNativeRunTools):
    def read(self, args):
        try:
            evidence = read_receipts(self.directory(args.evidence_directory), secure_bytes=self.secure_bytes)
            run = FrozenRailwayRun(self.directory(args.output_directory), evidence,
                [item.model_dump(exclude_none=True) for item in args.course_outcomes], self.secure_bytes)
            itinerary, position, signal = signal_axis(run, args)
            course = basename(args.course_id)
            motion_file, speed_file = f'OT_{course}.st1', f'OT_{course}.vt'
            motion = metres_trace(run.original_text(motion_file), 'st1', course, itinerary)
            speed = fmt.series(run.original_text(speed_file), 'vt', course)
            factor = 1.0 if speed['units'][1] == 'km/h' else 1.609344
            distances = [value for _, value in motion]
            fmt.require(distances == sorted(distances), 'A signal-speed witness needs a nondecreasing distance trace')
            results = []
            for window in args.windows:
                start, end = position + window.from_signal_m, position + window.to_signal_m
                left = bisect_left(distances, start)
                right = bisect_right(distances, end)
                matched = {}
                for instant, distance in motion[left:right]:
                    samples = [value for stamp, value in event_samples(speed['points'], instant)
                               if abs(instant - stamp) <= .010001]
                    if len(set(samples)) == 1:
                        matched[instant] = (distance, samples[0] * factor)
                row = {**window.model_dump(), 'status': 'not_observed', 'matched_sample_count': len(matched)}
                if distances[0] <= start < end <= distances[-1] and len(matched) >= window.minimum_samples:
                    maximum = max(value for _, value in matched.values())
                    row.update(status='verified' if maximum <= window.maximum_observed_kmh else 'failed',
                               maximum_observed_speed_kmh=maximum,
                               sampled_span_m=[min(point[0] for point in matched.values()),
                                               max(point[0] for point in matched.values())])
                results.append(row)
            return {'course_id': args.course_id, 'itinerary': itinerary, 'signal': signal, 'signal_axis_m': position,
                    'windows': results, 'provenance': run.provenance,
                    'original_output_sha256': {name: run.hashes[name] for name in (motion_file, speed_file)},
                    'visible_lamp_observation': 'not_run', 'signal_caused_observed_speed': 'not_established'}
        except (OSError, ValueError, TypeError, KeyError, IndexError) as exc:
            raise APIError('NATIVE_SIGNAL_SPEED_REJECTED', 'Could not read the bound original signal-speed samples',
                           str(exc)[:500]) from exc


def tool_definitions(root):
    return [
        ('opentrack_read_native_signal_speed', 'Read sealed original distance and speed at matched sample clocks '
         'in exact windows around a reviewed main or distant Signal11 on a saved Course direction. '
         'Compares observed samples with explicit thresholds.', ReadNativeSignalSpeed, NativeSignalSpeedTools(root).read),
    ]
