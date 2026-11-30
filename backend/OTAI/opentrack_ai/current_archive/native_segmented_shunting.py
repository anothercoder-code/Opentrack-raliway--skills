"""Bind a reviewed mixed Itinerary to original passage and local Shunting release output."""

from pydantic import Field, StrictBool, model_validator

from ..errors import APIError
from . import catalogs, native_evaluation_formats as fmt, path_functions, route_factory, writer
from .catalog_batch_reuse.course_batch import course_record
from .multi_document_tools import Ref
from .native_headway_tools import SpacingCourse
from .native_interlocking import CLOCK_TOLERANCE, STEP_POSITION_TOLERANCE_M, FrozenRailwayRun, metres_trace
from .native_platform_join import planned_itineraries
from .native_result_tools import EvaluateNativeRunTools, Name
from .native_route_protection import SPEED_ROUNDING_KMH, joined_motion, speed_window
from .native_run_evaluation import basename, read_receipts
from .native_throat_passage import ThroatPassage, VerifyNativeThroatPassage, verify_run


TOOL = 'opentrack_verify_native_segmented_shunting'


def reference_key(ref):
    return ref.document, ref.name, ref.array_id, ref.start_id


class MultiBoundaryShuntingPassage(ThroatPassage):
    @model_validator(mode='after')
    def multi_boundary(self):
        if len(self.boundaries) < 2:
            raise ValueError('Review at least two worksheet boundaries in their travel order')
        return self


class VerifyNativeSegmentedShunting(VerifyNativeThroatPassage):
    course_outcome: SpacingCourse
    passage: MultiBoundaryShuntingPassage
    itinerary_name: Name
    ordered_paths: list[Ref] = Field(min_length=3, max_length=100)
    shunting_paths: list[Ref] = Field(min_length=1, max_length=16)
    require_speed_limit_observation: StrictBool = False

    @model_validator(mode='after')
    def exact_paths(self):
        ordered = list(map(reference_key, self.ordered_paths))
        shunting = list(map(reference_key, self.shunting_paths))
        if len(set(ordered)) != len(ordered) or shunting != [ref for ref in ordered if ref in shunting]:
            raise ValueError('Select distinct Shunting Path references from the complete reviewed Path sequence')
        if self.course_outcome.course_id != self.passage.course_id:
            raise ValueError('Course outcome and passage must bind the same exact Course')
        return self


def frozen_segments(run, course, args):
    project = run.project
    fmt.require(course['itineraries'] == [args.itinerary_name],
                'The enabled Course must have exactly the reviewed frozen Itinerary')
    route = run.itineraries[args.itinerary_name]
    nodes, saved = project.dest_view(route)
    refs = [Ref(document=document, **row) for document, row in saved]
    fmt.require(refs == args.ordered_paths and len(set(nodes)) == len(nodes),
                'Frozen directed Itinerary differs from the complete exact Path sequence')
    axis = course['output_offset_m']
    segments, crossings = [], []
    for index, reference in enumerate(refs):
        owner = reference.document, reference.start_id
        movement = project.itinerary_path(owner, (reference.name, reference.array_id, reference.start_id))
        chain, _ = project.path_view(movement)
        edges = [project.edge_between(a, b) for a, b in zip(chain, chain[1:])]
        end = axis + sum(project.model(edge).contents[9].values[1] for edge in edges)
        automatic = route_factory.wrapper(project.model(owner).contents[16].value, 'OTShuntingList')
        if any(row is movement for row in automatic):
            body, = path_functions.mutable_array(movement.contents[0].value)
            security = body.contents[5].values
            fmt.require(writer.kind(body) == 'OTShunting' and all(doc == owner[0] for doc, _ in edges),
                        'Reviewed automatic Path must have one original local Shunting body')
            segments.append({
                'index': index, 'path': reference.model_dump(), 'from_m': axis, 'to_m': end,
                'edge_ids': [edge_id for _, edge_id in edges], 'saved_speed_limit_kmh': body.contents[-1].value,
                'saved_release_time_s': security[2], 'saved_reservation_time_s': security[3],
            })
        else:
            crossings.extend(index for a, b in zip(chain, chain[1:]) if a[0] != b[0])
        axis = end
    fmt.require([row['path'] for row in segments] == [row.model_dump() for row in args.shunting_paths],
                'Frozen automatic Shunting Paths differ from the reviewed local movements')
    fmt.require(len(crossings) >= 2 and any(crossings[0] < row['index'] < crossings[-1] for row in segments),
                'Require a local Shunting Path between two ordinary worksheet crossings')
    return segments


def release_groups(segment, groups, terminal_s):
    reviewed_ids = set(segment['edge_ids'])
    matches = []
    for group in groups:
        if group['document'] != segment['path']['document']:
            continue
        for cycle in group['cycles']:
            spans = [group['spans'][index] for index in cycle['monitored_span_indices']]
            if not all(set(span['edge_ids']) <= reviewed_ids for span in spans):
                continue
            release = cycle['native_release_advances']
            fmt.require(release and not cycle['simulation_end_release_clock_only']
                        and cycle['reservation_s'][1] < terminal_s - CLOCK_TOLERANCE
                        and any(step['to_m'] > segment['from_m'] + STEP_POSITION_TOLERANCE_M
                                and step['from_m'] < segment['to_m'] - STEP_POSITION_TOLERANCE_M for step in release),
                        'Original local Shunting release needs an in-motion authority advance')
            matches.append({'document': group['document'], 'group': group['group'], 'spans': spans, 'cycle': cycle})
    fmt.require(matches, 'Supply an exact occupation group with a released monitored span inside each reviewed Shunting Path')
    return matches


def add_speed_evidence(run, segments, course_id, label):
    raw = {kind: run.original_text(f'OT_{course_id}.{kind}') for kind in ('st1', 'vt')}
    front = metres_trace(raw['st1'], 'st1', course_id, label)
    speeds = fmt.series(planned_itineraries(raw['vt'], [label], 'vt'), 'vt', course_id)
    motion = joined_motion(speeds, front)
    for segment in segments:
        limit = segment['saved_speed_limit_kmh']
        result = speed_window(motion, segment['from_m'], segment['to_m'], None)
        fmt.require(limit > 0 and result['peak_kmh'] <= limit + SPEED_ROUNDING_KMH,
                    'Original moving samples exceed the reviewed local Shunting speed limit')
        segment['speed_observation'] = {**result, 'matches_saved_upper_bound': True,
                                        'rounding_tolerance_kmh': SPEED_ROUNDING_KMH}


class NativeSegmentedShuntingTools(EvaluateNativeRunTools):
    def verify(self, args):
        try:
            output = self.directory(args.output_directory)
            evidence = read_receipts(self.directory(args.evidence_directory), secure_bytes=self.secure_bytes)
            run = FrozenRailwayRun(output, evidence, [args.course_outcome.model_dump(exclude_none=True)], self.secure_bytes)
            catalog, _ = writer.load_next_compatible(run.dependency(run.settings['paths']['CourseFile']))
            course, = [row for row in map(course_record, catalogs.course_items(catalog))
                       if row['course_id'] == args.passage.course_id]
            segments = frozen_segments(run, course, args)
            passage = verify_run(run, course, args.passage)
            terminal_s = run.receipt['courses'][0]['last_observed_event']['time_s']
            for segment in segments:
                segment['release_evidence'] = release_groups(segment, passage['groups'], terminal_s)
            if args.require_speed_limit_observation:
                add_speed_evidence(run, segments, basename(args.passage.course_id), args.itinerary_name)
            return {
                **passage, 'native_segmented_shunting_passage_verified': True,
                'ordered_paths': [ref.model_dump() for ref in args.ordered_paths], 'shunting_segments': segments,
                'scope': 'Original movement, occupation and release on the exact saved mixed ordinary/local Shunting Itinerary',
                'native_local_speed_samples_checked': args.require_speed_limit_observation,
                'internal_shunting_dispatch_selector_observed': False,
                'physical_turnround_verified': False, 'recursive_or_cross_document_shunting_body_verified': False,
                'original_output_sha256': {**run.receipt['output_sha256'], **run.files.hashes},
            }
        except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_SEGMENTED_SHUNTING_INVALID',
                           'Could not corroborate the bound original segmented Shunting Itinerary', str(exc)[:500]) from exc


def tool_definitions(root):
    return [(TOOL, 'Verify a frozen ordinary/local Shunting Itinerary across at least two reviewed worksheet '
             'boundaries. Bind exact automatic Shunting Paths to original movement, occupation and pre-terminal '
             'release, with optional speed samples. Read only.', VerifyNativeSegmentedShunting,
             NativeSegmentedShuntingTools(root).verify)]
