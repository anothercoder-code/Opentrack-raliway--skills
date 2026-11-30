"""Prepare isolated original-run comparisons and signal observation cases."""

import json
from math import floor
from pathlib import Path
from typing import Annotated, Literal

from pydantic import Field, model_validator

from . import native_execution as native
from .current_archive import writer
from .current_archive.bundle_tools import Source
from .current_archive.native_headway_tools import SpacingCourse
from .current_archive.native_otd_reservation_effect import ReservationWitness
from .current_archive.runfile_parameters import time_seconds
from .current_archive.signal_type_workflow.core import MAIN, TYPES
from .license_authorization import SoftwareAuthorizationError, require_authorization
from .simulation_evidence import Control, Empty, EvidenceError, InteractiveBreakpoint


CaseName = Annotated[str, Field(pattern=r'^[a-z][a-z0-9-]{0,31}$')]
Sha256 = Annotated[str, Field(pattern=r'^[0-9a-f]{64}$')]


def descriptor_sha256(value):
    return native.digest(json.dumps(value, ensure_ascii=False, sort_keys=True,
                                    separators=(',', ':'), allow_nan=False).encode('utf-8'))


class DefinedDelay(Empty):
    kind: Literal['defined_delay']


class OTDToggle(Empty):
    kind: Literal['otd_toggle']
    dispatching_rules: Source
    target: ReservationWitness
    holder: ReservationWitness
    minimum_delay_s: float = Field(default=1.0, ge=0.02, le=86400, allow_inf_nan=False)


class LampSignal(Empty):
    document: str = Field(min_length=1, max_length=80)
    model_id: int = Field(ge=0, le=2147483647)
    expected_family: Literal['main', 'distant'] = 'main'


class LampCheckpoint(Empty):
    label: CaseName
    event_s: float = Field(ge=0, lt=24855 * 86400, allow_inf_nan=False)
    lead_s: int = Field(default=0, ge=0, le=120)


class SignalObservation(Empty):
    kind: Literal['signal_observation']
    signals: list[LampSignal] = Field(min_length=1, max_length=8)
    checkpoints: list[LampCheckpoint] = Field(min_length=1, max_length=12)
    scenario: int = Field(default=0, ge=-1, le=2147483647)

    @model_validator(mode='after')
    def unique_observations(self):
        if len({(row.document.casefold(), row.model_id) for row in self.signals}) != len(self.signals):
            raise ValueError('Select distinct saved signal identities')
        if len({row.label for row in self.checkpoints}) != len(self.checkpoints):
            raise ValueError('Use distinct checkpoint labels')
        return self


class NativeExperiment(Empty):
    project_directory: str = Field(min_length=1, max_length=1000)
    run_file: str = Field(min_length=1, max_length=100)
    job_directory: str = Field(min_length=1, max_length=1000)
    executable: str = 'OpenTrack.app/OpenTrack.exe'
    source_sha256: dict[str, Sha256] | None = None
    timeout_s: int = Field(default=180, ge=1, le=86400)
    courses: list[SpacingCourse] = Field(min_length=1, max_length=10000)
    experiment: Annotated[DefinedDelay | OTDToggle | SignalObservation, Field(discriminator='kind')]

    @model_validator(mode='after')
    def course_selection(self):
        courses = {course.course_id for course in self.courses}
        if len(courses) != len(self.courses):
            raise ValueError('Select each expected Course exactly once')
        if isinstance(self.experiment, OTDToggle):
            witnesses = {self.experiment.target.course_id, self.experiment.holder.course_id}
            if len(witnesses) != 2 or not witnesses <= courses:
                raise ValueError('Select distinct target and holder from the expected Courses')
        return self


def breakpoint_for(checkpoint):
    whole = floor(checkpoint.event_s) - checkpoint.lead_s
    native.require(whole >= 0, 'Checkpoint lead moves the breakpoint before day zero')
    day, seconds = divmod(whole, 86400)
    hours, minutes = divmod(seconds, 3600)
    minutes, seconds = divmod(minutes, 60)
    return InteractiveBreakpoint(clock=f'{hours:02}:{minutes:02}:{seconds:02}', day_offset=day)


def signal_identities(inputs, signals):
    documents = {}
    for member in inputs:
        if Path(member).suffix.lower() == '.opentrack':
            name = Path(member).stem
            native.require(name not in documents, 'Ambiguous worksheet name in frozen source')
            documents[name] = member
    models = {}
    result = []
    for signal in signals:
        member = documents.get(signal.document)
        native.require(member is not None, f'Unknown worksheet: {signal.document}')
        if member not in models:
            document, _ = writer.load_next_compatible(inputs[member])
            models[member] = [
                row for row in writer.elements(document.contents[2].value)
                if writer.kind(row) == 'OTSignalModel' and row.clazz.version == 11
            ]
        found = [row for row in models[member] if row.contents[0].value == signal.model_id]
        native.require(len(found) == 1, f'Signal model identity does not resolve uniquely: {signal.model_id}')
        signal_model = found[0]
        signal_type = signal_model.contents[8].values[0]
        allowed = MAIN if signal.expected_family == 'main' else {TYPES['distant'], TYPES['distant_two_aspect']}
        native.require(signal_type in allowed, f'The saved signal has a different family: {signal.model_id}')
        owner = signal_model.contents[7].value
        native.require(writer.kind(owner) in ('OTEndModel', 'OTConnModel', 'OTStationEndModel'),
                       f'Signal is not bound to a native End: {signal.model_id}')
        result.append({
            **signal.model_dump(), 'name': writer.string(signal_model.contents[13].value),
            'end_id': owner.contents[0].value, 'saved_type_code': signal_type,
            'drawing_xy': [float(signal_model.contents[axis].value) for axis in (2, 3)],
            'document_sha256': native.digest(inputs[member]),
        })
    return result


class NativeExperimentTools:
    def __init__(self, root):
        self.root = Path(root).resolve()

    def prepare(self, args):
        try:
            require_authorization(self.root)
            return self._prepare(args)
        except SoftwareAuthorizationError as exc:
            raise EvidenceError(exc.code, str(exc)) from exc
        except (OSError, ValueError, KeyError, IndexError, TypeError) as exc:
            raise EvidenceError('NATIVE_EXPERIMENT_REJECTED', str(exc)[:650]) from exc

    def _prepare(self, args):
        destination = native.child_path(self.root, args.job_directory)
        native.require(not destination.exists(), 'Use a fresh experiment directory')
        source = native.child_path(self.root, args.project_directory)
        native.require(not destination.is_relative_to(source) and not source.is_relative_to(destination),
                       'Keep the experiment directory separate from the source project')
        outcomes = [row.model_dump(mode='json', exclude_none=True) for row in args.courses]
        experiment = args.experiment
        parameters = {
            'action': 'start', 'project_directory': args.project_directory, 'run_file': args.run_file,
            'executable': args.executable, 'timeout_s': args.timeout_s, 'expectations': {'courses': outcomes},
        }
        source_hashes = args.source_sha256

        def case(name, directory, scenarios, **features):
            nonlocal source_hashes
            control = Control(
                **parameters, job_directory=directory, scenarios=scenarios, source_sha256=source_hashes, **features,
            )
            launch = native.plan_start(self.root, control)
            source_hashes = launch.request['source_sha256']
            control = control.model_copy(update={'source_sha256': source_hashes})
            trials = []
            for scenario in scenarios:
                project, evidence, _, _, _, preflight = native.preview_scenario(
                    launch.job, launch.project, launch.inputs, launch.request, scenario,
                    dispatching_xml=launch.dispatching_files.get(native.otd.XML_FILE),
                )
                trial = {
                    'scenario': scenario,
                    'evidence_directory': evidence.relative_to(self.root).as_posix(),
                    'output_directory': (project / 'output').relative_to(self.root).as_posix(),
                }
                if scenario == -1:
                    trial['defined_delay_configuration'] = preflight['checks']['defined_delay']
                trials.append(trial)
            return launch, {
                'id': name, 'request': control.model_dump(mode='json', exclude_none=True),
                'owned_request_sha256': descriptor_sha256(launch.request), 'trials': trials,
            }

        if isinstance(experiment, DefinedDelay):
            _, pair = case('defined', args.job_directory, [0, -1])
            cases = [pair]
            checks = [{
                'tool': 'opentrack_compare_native_defined_delay',
                'profile': 'ai',
                'arguments': {'job_directory': args.job_directory},
            }]
        elif isinstance(experiment, OTDToggle):
            _, control = case('control', f'{args.job_directory}/control', [0])
            enabled, rules = case('enabled', f'{args.job_directory}/enabled', [0],
                                  dispatching_rules=experiment.dispatching_rules)
            cases = [control, rules]
            checks = [{
                'tool': 'opentrack_compare_native_otd_reservation_effect',
                'profile': 'all',
                'arguments': {
                    'control': {key: value for key, value in control['trials'][0].items() if key != 'scenario'},
                    'enabled': {key: value for key, value in rules['trials'][0].items() if key != 'scenario'},
                    'course_outcomes': outcomes, 'target': experiment.target.model_dump(mode='json'),
                    'holder': experiment.holder.model_dump(mode='json'),
                    'expected_xml_sha256': enabled.request['dispatching_rules']['xml_sha256'],
                    'minimum_delay_s': experiment.minimum_delay_s,
                },
            }]
        else:
            cases, checks = [], []
            observed_signals = None
            run_stop = None
            for checkpoint in experiment.checkpoints:
                breakpoint = breakpoint_for(checkpoint)
                launch, replay = case(
                    checkpoint.label, f'{args.job_directory}/{checkpoint.label}', [experiment.scenario],
                    mode='interactive', breakpoint=breakpoint,
                )
                if observed_signals is None:
                    observed_signals = signal_identities(launch.inputs, experiment.signals)
                    options = {key: value for key, value, _ in native.auxiliary.records(launch.inputs[args.run_file])}
                    run_stop = time_seconds(options['Stop Time'].encode('ascii'), options['Stop Day Offset'].encode('ascii'))
                native.require(checkpoint.event_s < run_stop,
                               f'Target observation is outside the run window: {checkpoint.label}')
                cases.append(replay)
                checks.append({
                    'case': checkpoint.label, 'kind': 'manual_lamp_observation', 'status': 'not_run',
                    'target_simulation_seconds': checkpoint.event_s, 'breakpoint': breakpoint.model_dump(),
                    'signals': observed_signals,
                    'required_observation': 'Capture the named signal lamps and the native simulation clock. '
                                            'Step in the original application when the event falls between displayed seconds.',
                })
        prepared = {
            'kind': experiment.kind, 'source_sha256': source_hashes, 'state': 'prepared',
            'start_tool': 'opentrack_simulation_control', 'start_profile': 'simulation-evidence', 'execute_serially': True,
            'cases': cases, 'evidence_checks': checks, 'native_application_started': False,
            'native_simulation_verified': False, 'gui_acceptance': False,
        }
        return {**prepared, 'plan_sha256': descriptor_sha256(prepared)}
