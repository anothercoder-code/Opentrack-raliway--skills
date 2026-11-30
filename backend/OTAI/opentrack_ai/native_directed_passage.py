"""Prepare and read evidence for explicitly selected directed throat legs."""

from pathlib import Path
from typing import Annotated

from pydantic import Field, StrictInt, model_validator

from . import native_execution as native
from .current_archive import catalogs, native_evaluation_formats as fmt, writer
from .current_archive.catalog_batch_reuse.course_batch import course_record
from .current_archive.itinerary_edit_tools import EditableItineraryProject
from .current_archive.native_interlocking import FrozenRailwayRun, metres_trace
from .current_archive.native_result_tools import CourseOutcome, EvaluateNativeRunTools, Name
from .current_archive.native_run_evaluation import basename, read_receipts
from .current_archive.native_throat_passage import crossing_samples
from .current_archive.tools import Input, PathText
from .errors import APIError
from .simulation_evidence import Control


LocalID = Annotated[StrictInt, Field(ge=0, le=2147483647)]
Hash = Annotated[str, Field(pattern=r'^[0-9a-f]{64}$')]


class DirectedLeg(Input):
    label: Name
    course_id: Name
    document: Name
    edge_id: LocalID
    entry_end_id: LocalID
    exit_end_id: LocalID


class DirectedCoverage(Input):
    course_outcomes: list[CourseOutcome] = Field(min_length=1, max_length=50)
    legs: list[DirectedLeg] = Field(min_length=1, max_length=100)

    @model_validator(mode='after')
    def explicit_legs(self):
        courses = {item.course_id for item in self.course_outcomes}
        if len(courses) != len(self.course_outcomes) or any(not item.terminal_station for item in self.course_outcomes):
            raise ValueError('Provide distinct Course outcomes with exact expected terminal stations')
        if len({leg.label for leg in self.legs}) != len(self.legs) or any(
                leg.course_id not in courses or leg.entry_end_id == leg.exit_end_id for leg in self.legs):
            raise ValueError('Leg labels, Course identities and directed End pairs must be explicit')
        return self


class PrepareDirectedPassage(DirectedCoverage):
    project_directory: PathText
    run_file: str = Field(min_length=1, max_length=100)
    job_directory: PathText
    executable: PathText = 'OpenTrack.app/OpenTrack.exe'
    source_sha256: dict[str, Hash] | None = None
    timeout_s: int = Field(default=180, ge=1, le=86400)


class VerifyDirectedPassage(DirectedCoverage):
    output_directory: PathText
    evidence_directory: PathText
    effective_input_sha256: dict[str, Hash] = Field(min_length=1, max_length=2048)


def planned_legs(project, course_bytes, legs):
    root, _ = writer.load_next_compatible(course_bytes)
    courses = {row['course_id']: row for row in map(course_record, catalogs.course_items(root))}
    itineraries = {catalogs.text(item.contents[1].value): item for item in project.dests}
    travel = {}
    for course_id in dict.fromkeys(leg.course_id for leg in legs):
        course = courses[course_id]
        fmt.require(course['enabled'] and len(course['itineraries']) == 1,
                    f'{course_id} needs exactly one enabled saved Itinerary')
        itinerary, = course['itineraries']
        nodes, _ = project.dest_view(itineraries[itinerary])
        origin = axis = course['output_offset_m']
        steps = []
        for first, second in zip(nodes, nodes[1:]):
            edge = project.edge_between(first, second)
            entry = project.actual_related(first)
            end = axis + project.model(edge).contents[9].values[1]
            steps.append((edge, entry, second, axis, end))
            axis = end
        travel[course_id] = itinerary, origin, axis, steps
    result = []
    for leg in legs:
        itinerary, origin, terminal, steps = travel[leg.course_id]
        identity = (leg.document, leg.edge_id), (leg.document, leg.entry_end_id), (leg.document, leg.exit_end_id)
        matches = [(start, end) for *entities, start, end in steps if tuple(entities) == identity]
        fmt.require(len(matches) == 1, f'{leg.label} does not resolve to one exact directed saved traversal')
        start, end = matches[0]
        result.append({**leg.model_dump(), 'itinerary': itinerary, 'origin_m': origin, 'terminal_m': terminal,
                       'entry_m': start, 'exit_m': end})
    return result


class NativeDirectedPassageTools(EvaluateNativeRunTools):
    def prepare(self, args):
        try:
            outcomes = [item.model_dump(mode='json', exclude_none=True) for item in args.course_outcomes]
            control = Control(action='start', project_directory=args.project_directory, run_file=args.run_file,
                              executable=args.executable, job_directory=args.job_directory, scenarios=[0],
                              source_sha256=args.source_sha256, timeout_s=args.timeout_s,
                              expectations={'courses': outcomes})
            plan = native.plan_start(self.root, control)
            project, evidence, members, relocation, _, _ = native.preview_scenario(
                plan.job, plan.project, plan.inputs, plan.request, 0)
            documents = {Path(member).stem: members[member] for member in relocation['documents']}
            paths = {Path(member).stem: (project / member).as_posix() for member in relocation['documents']}
            railway = EditableItineraryProject(documents, document_paths=paths,
                expected_hashes={name: native.digest(raw) for name, raw in documents.items()},
                complete_document_set=True)
            catalogs_bound = relocation['catalog_paths']
            railway.check_dest_catalog(members[catalogs_bound['dest']])
            legs = planned_legs(railway, members[catalogs_bound['courses']], args.legs)
            return {'state': 'prepared', 'legs': legs, 'native_application_started': False,
                    'start_tool': 'opentrack_simulation_control',
                    'start_arguments': control.model_copy(update={'source_sha256': plan.request['source_sha256']})
                                              .model_dump(mode='json', exclude_none=True),
                    'verify_tool': 'opentrack_verify_native_directed_passage',
                    'verify_arguments': {'output_directory': (project / 'output').relative_to(self.root).as_posix(),
                        'evidence_directory': evidence.relative_to(self.root).as_posix(), 'course_outcomes': outcomes,
                        'legs': [leg.model_dump(mode='json') for leg in args.legs],
                        'effective_input_sha256': {name: native.digest(raw) for name, raw in members.items()}}}
        except (OSError, ValueError, TypeError, KeyError, IndexError) as exc:
            raise APIError('DIRECTED_PASSAGE_PREPARE_REJECTED', 'Could not prepare the exact directed legs', str(exc)) from exc

    def verify(self, args):
        try:
            evidence = read_receipts(self.directory(args.evidence_directory), secure_bytes=self.secure_bytes)
            fmt.require(evidence['input_sha256'] == args.effective_input_sha256, 'Run inputs differ from the prepared hashes')
            run = FrozenRailwayRun(self.directory(args.output_directory), evidence,
                [item.model_dump(exclude_none=True) for item in args.course_outcomes], self.secure_bytes)
            legs = planned_legs(run.project, run.dependency(run.settings['paths']['CourseFile']), args.legs)
            traces = {}
            for leg in legs:
                course, itinerary = leg['course_id'], leg['itinerary']
                if course not in traces:
                    filename = f'OT_{basename(course)}.st1'
                    samples = metres_trace(run.original_text(filename), 'st1', course, itinerary)
                    positions = [position for _, position in samples]
                    fmt.require(len(positions) > 1 and positions == sorted(positions),
                                f'{course}: original movement trace is incomplete or non-monotonic')
                    traces[course] = filename, samples, positions
                filename, samples, positions = traces[course]
                leg['status'] = 'not_observed'
                leg['output_sha256'] = run.hashes[filename]
                try:
                    if leg['entry_m'] == leg['origin_m'] and abs(positions[0] - leg['entry_m']) <= .05:
                        leg['entry_trace_endpoint_s_m'] = list(samples[0])
                    else:
                        leg['entry_bracket_s_m'] = crossing_samples(samples, positions, leg['entry_m'])
                    if leg['exit_m'] == leg['terminal_m'] and abs(positions[-1] - leg['exit_m']) <= .05:
                        leg['exit_trace_endpoint_s_m'] = list(samples[-1])
                    else:
                        leg['exit_bracket_s_m'] = crossing_samples(samples, positions, leg['exit_m'])
                except ValueError as exc:
                    leg['reason'] = str(exc)
                    continue
                leg['status'] = 'verified'
            return {'legs': legs, 'all_directed_legs_verified': all(leg['status'] == 'verified' for leg in legs),
                    'provenance': run.provenance, 'scope': 'Motion on explicit saved directed legs only'}
        except (OSError, ValueError, TypeError, KeyError, IndexError) as exc:
            raise APIError('DIRECTED_PASSAGE_EVIDENCE_REJECTED', 'Could not read bound original movement evidence', str(exc)) from exc


def tool_definitions(root):
    tools = NativeDirectedPassageTools(root)
    return [
        ('opentrack_prepare_native_directed_passage', 'Prepare a SHA-bound run for explicit directional Edge and '
         'End pairs selected in existing Course Itineraries. Does not publish or launch.', PrepareDirectedPassage, tools.prepare),
        ('opentrack_verify_native_directed_passage', 'Read sealed original distance traces and check sampled crossings '
         'of explicitly selected directed legs. Supports local and cross-worksheet Itineraries.', VerifyDirectedPassage, tools.verify),
    ]
