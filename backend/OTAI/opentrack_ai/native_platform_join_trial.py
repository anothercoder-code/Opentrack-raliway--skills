"""Prepare a future original physical join at one directed platform."""

from pathlib import Path

from pydantic import Field, model_validator

from . import native_execution as native
from .current_archive import route_factory, writer
from .current_archive.native_headway_tools import Run, SpacingCourse
from .current_archive.native_platform_join import DirectedPlatform, VerifyNativePlatformJoin
from .current_archive.native_result_tools import EvaluateNativeRunTools, Name
from .current_archive.native_run_evaluation import basename
from .current_archive.tools import Input, PathText
from .errors import APIError
from .license_authorization import SoftwareAuthorizationError, require_authorization
from .native_validation_queue import (
    JOIN_TOOL, REQUIRED_OUTPUTS, Sha256, check_course_expectations, check_join, frozen_catalogs,
)
from .simulation_evidence import Control


class PreparePlatformJoinTrial(Input):
    receiver: SpacingCourse
    donor: SpacingCourse
    station_sign: Name
    main_visit_index: int | None = Field(default=None, gt=0)
    expected_platform: DirectedPlatform
    contact_tolerance_m: float = Field(default=.3, ge=.17, le=2, allow_inf_nan=False)
    project_directory: PathText
    run_file: str = Field(min_length=1, max_length=100)
    job_directory: PathText
    executable: PathText = 'OpenTrack.app/OpenTrack.exe'
    source_sha256: dict[str, Sha256] | None = Field(default=None, min_length=1, max_length=2048)
    timeout_s: int = Field(default=180, ge=1, le=86400)

    @model_validator(mode='after')
    def distinct_courses(self):
        if basename(self.receiver.course_id).casefold() == basename(self.donor.course_id).casefold():
            raise ValueError('Select two distinct exact Course identifiers')
        if any(role.terminal_event != 'Arr.' or role.terminal_stop is False for role in (self.receiver, self.donor)):
            raise ValueError('Both selected Courses must have a terminal arrival and zero-speed expectation')
        return self


class PlatformJoinTrialTools(EvaluateNativeRunTools):
    def prepare(self, args):
        try:
            require_authorization(self.root)
            self.path(args.project_directory)
            self.path(args.job_directory)
            expected = [course.model_dump(exclude_none=True) for course in (args.receiver, args.donor)]
            request = Control(
                action='start', mode='batch', project_directory=args.project_directory, run_file=args.run_file,
                job_directory=args.job_directory, executable=args.executable, source_sha256=args.source_sha256,
                scenarios=[0], timeout_s=args.timeout_s, expectations={'courses': expected},
            )
            plan = native.plan_start(self.root, request)
            project, evidence, members, relocation, _, _ = native.preview_scenario(
                plan.job, plan.project, plan.inputs, plan.request, 0)
            options = {key: value for key, value, _ in native.auxiliary.records(members[args.run_file])}
            native.require(options.get('Output Station- & Signalpositions') == '1',
                           'The saved run must enable original station and signal position output')
            _, courses, stations, timetable = frozen_catalogs(members, relocation)
            check_course_expectations(expected, courses, stations, timetable)
            native.require(args.station_sign in stations and args.donor.terminal_station == stations[args.station_sign],
                           'The donor terminal arrival must name the saved join station')

            verification = VerifyNativePlatformJoin(
                run=Run(output_directory=(project / 'output').relative_to(self.root).as_posix(),
                        evidence_directory=evidence.relative_to(self.root).as_posix()),
                receiver=args.receiver, donor=args.donor, station_sign=args.station_sign,
                main_visit_index=args.main_visit_index, expected_platform=args.expected_platform,
                contact_tolerance_m=args.contact_tolerance_m,
            )
            frozen_platform = check_join(verification, courses, members, relocation)
            doc, edge_id = frozen_platform['stopping_edge']
            member, = (name for name in relocation['documents'] if Path(name).stem == doc)
            _, models = route_factory.document(writer.load_next_compatible(members[member])[0])
            edge = models[edge_id]
            native.require(writer.kind(edge) == 'OTEdgeModel'
                           and edge.contents[9].values[1] >= frozen_platform['projected_formation_length_m'],
                           'The projected formation does not fit the reviewed physical stopping Edge')
            required = set(REQUIRED_OUTPUTS)
            for course in (args.receiver, args.donor):
                required.update(f'OT_{course.course_id}.{kind}' for kind in ('tt', 'vt', 'st1', 'sigpos'))
            request = request.model_copy(update={'source_sha256': plan.request['source_sha256']})
            return {
                'state': 'prepared',
                'start_tool': 'opentrack_simulation_control', 'start_profile': 'simulation-evidence',
                'start_arguments': request.model_dump(mode='json', exclude_none=True),
                'evidence_tool': JOIN_TOOL, 'evidence_arguments': verification.model_dump(mode='json', exclude_none=True),
                'effective_input_sha256': {name: native.digest(data) for name, data in members.items()},
                'expected_command': native.scenario_command(plan.executable, project, plan.request, members),
                'required_original_outputs': sorted(required), 'frozen_platform': frozen_platform,
                'native_same_platform_join_verified': False,
                'scope': 'Physical same-direction join on one directed platform in a published saved candidate.',
            }
        except SoftwareAuthorizationError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_PLATFORM_JOIN_PREPARE', 'Could not prepare the original same-platform join trial',
                           str(exc)[:500]) from exc


def tool_definitions(root):
    return [
        ('opentrack_prepare_native_platform_join_trial',
         'Bind one saved same-direction join to an exact directed platform, scenario-0 original start request '
         'and existing physical witness checker. Return source and relocated input hashes. Read only.',
         PreparePlatformJoinTrial, PlatformJoinTrialTools(root).prepare),
    ]
