"""Discover and control owned native jobs, or inspect existing protocol text."""
from collections import Counter
import hashlib
import math
from pathlib import Path
import re
import struct
from typing import Literal

from pydantic import BaseModel, ConfigDict, Field, ValidationError, field_validator, model_validator

from .current_archive.bundle_tools import Source

CATALOG_KEYS = ('DestInfoFile', 'DepotFile', 'TrainFile', 'CourseFile', 'StationFile', 'TimetableFile')
LIMIT = 10 * 1024 * 1024


class EvidenceError(ValueError):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


class Empty(BaseModel):
    model_config = ConfigDict(extra='forbid', strict=True)


class HeadwaySweep(Empty):
    leading_course_id: str = Field(min_length=1, max_length=200)
    following_course_id: str = Field(min_length=1, max_length=200)
    comparison_mode: Literal['same_itinerary', 'shared_fixed_block'] = 'same_itinerary'
    minimum_s: int = Field(default=1, ge=1, le=3600)
    maximum_s: int = Field(ge=1, le=3600)

    @model_validator(mode='after')
    def bounded_interval(self):
        if not self.minimum_s <= self.maximum_s < self.minimum_s + 600:
            raise ValueError('Choose a positive integer interval with at most 600 candidates')
        if self.leading_course_id == self.following_course_id:
            raise ValueError('Select two different Courses')
        return self


class InteractiveBreakpoint(Empty):
    clock: str = Field(pattern=r'^(?:[01][0-9]|2[0-3]):[0-5][0-9]:[0-5][0-9]$')
    day_offset: int = Field(default=0, ge=0, le=24854)


class OccupationClock(Empty):
    clock: str = Field(pattern=r'^(?:[01][0-9]|2[0-3]):[0-5][0-9]$')
    day_offset: int = Field(default=0, ge=0, le=24854)

    def native_seconds(self) -> float:
        hours, minutes = map(int, self.clock.split(':'))
        seconds = self.day_offset * 86400 + hours * 3600 + minutes * 60
        return struct.unpack('<f', struct.pack('<f', seconds))[0]


class OccupationSlot(Empty):
    start: OccupationClock
    end: OccupationClock

    @model_validator(mode='after')
    def increasing(self):
        if self.start.native_seconds() >= self.end.native_seconds():
            raise ValueError('Occupation slot end must be later than start at original clock precision')
        return self


class OccupationThresholds(Empty):
    low: float = Field(ge=0, le=3.4028234663852886e38, allow_inf_nan=False)
    medium: float = Field(ge=0, le=3.4028234663852886e38, allow_inf_nan=False)
    high: float = Field(ge=0, le=3.4028234663852886e38, allow_inf_nan=False)

    @model_validator(mode='after')
    def ordered(self):
        if not self.low <= self.medium <= self.high:
            raise ValueError('Occupation thresholds must satisfy low <= medium <= high')
        return self


class NativeOccupationSettings(Empty):
    slot: OccupationSlot | None = None
    thresholds: OccupationThresholds | None = None
    display: Literal[
        'none', 'average_train_count', 'maximum_train_count', 'average_occupation_percent',
        'maximum_occupation_percent', 'train_count_in_slot', 'occupation_percent_in_slot',
    ] | None = None

    @model_validator(mode='after')
    def has_settings(self):
        if all(value is None for value in (self.slot, self.thresholds, self.display)):
            raise ValueError('Select at least one original occupation setting')
        if self.display in ('train_count_in_slot', 'occupation_percent_in_slot') and self.slot is None:
            raise ValueError('A slot-based display requires explicit start and end clocks')
        return self


class NativeOutputSettings(Empty):
    sampling: Literal['continuous', 'changes_only'] | None = None
    units: Literal['metric', 'uk_imperial', 'us'] | None = None
    occupation: NativeOccupationSettings | None = None

    @model_validator(mode='after')
    def has_settings(self):
        if all(value is None for value in (self.sampling, self.units, self.occupation)):
            raise ValueError('Select at least one original output setting')
        return self


class NativeTimetableAdjustment(Empty):
    course_id: str | None = Field(default=None, min_length=1, max_length=127, pattern=r'^[ -~]+$')
    all_courses: bool = False

    @model_validator(mode='after')
    def one_selection(self):
        if (self.course_id is not None) == self.all_courses:
            raise ValueError('Specify exactly one Course ID or explicitly select all_courses')
        if self.course_id is not None and self.course_id.strip() != self.course_id:
            raise ValueError('Use the exact native Course ID without leading or trailing whitespace')
        return self


class Control(Empty):
    action: Literal['start', 'status', 'stop']
    mode: Literal['batch', 'interactive'] = 'batch'
    job_directory: str | None = None
    project_directory: str | None = None
    run_file: str | None = None
    executable: str = 'OpenTrack.app/OpenTrack.exe'
    source_sha256: dict[str, str] | None = None
    dispatching_rules: Source | None = None
    scenarios: list[int] | None = Field(default=None, min_length=1, max_length=1000)
    headway_sweep: HeadwaySweep | None = None
    breakpoint: InteractiveBreakpoint | None = None
    pause_if_signal_stop_s: float | None = Field(default=None, ge=0, le=16777216, allow_inf_nan=False)
    native_output: NativeOutputSettings | None = None
    adjust_planned_from_actual: NativeTimetableAdjustment | None = None
    timeout_s: int = Field(default=180, ge=1, le=86400)
    expectations: dict | None = None

    @model_validator(mode='after')
    def action_arguments(self):
        if self.job_directory is None:
            if self.model_fields_set - {'action'}:
                raise ValueError('A native job directory is required')
        elif self.action == 'start':
            if not self.project_directory or not self.run_file:
                raise ValueError('Starting a native job requires the source project and run file')
            if self.mode == 'interactive' and self.scenarios is not None and len(self.scenarios) != 1:
                raise ValueError('Interactive mode requires exactly one scenario')
            if self.breakpoint is not None and self.mode != 'interactive':
                raise ValueError('A breakpoint override requires interactive mode')
            if any(value is not None for value in (
                self.pause_if_signal_stop_s, self.native_output, self.adjust_planned_from_actual,
            )):
                if self.mode != 'interactive' or self.dispatching_rules is not None:
                    raise ValueError('Native GUI settings require interactive mode without script-only dispatching rules')
            if self.headway_sweep is not None and (self.mode != 'batch' or self.scenarios not in (None, [0])):
                raise ValueError('Headway sweeps require batch mode and Delay Scenario 0')
        elif self.model_fields_set - {'action', 'job_directory'}:
            raise ValueError('Status and stop accept only the job directory')
        return self


class InspectEvidence(Empty):
    run_file: str = Field(min_length=1)
    protocol_file: str = Field(min_length=1)
    expected_course_ids: list[str] = Field(min_length=1, max_length=10000)

    @field_validator('expected_course_ids')
    @classmethod
    def unique_ids(cls, values):
        if any(not x or x != x.strip() or '\n' in x or '\r' in x for x in values):
            raise ValueError('Course IDs must be nonempty single-line exact identifiers')
        if len(values) != len(set(values)):
            raise ValueError('Expected course IDs must be unique')
        return values


class SimulationEvidence:
    def __init__(self, root):
        self.root = Path(root).resolve()

    def _path(self, path):
        path = Path(path)
        path = (path if path.is_absolute() else self.root / path).resolve()
        if not path.is_relative_to(self.root):
            raise EvidenceError('PATH_OUTSIDE_SCOPE', 'Evidence must remain inside the configured root')
        return path

    def _read(self, path):
        path = self._path(path)
        if not path.is_file():
            raise EvidenceError('EVIDENCE_NOT_REGULAR_FILE', 'Evidence must be an existing regular file')
        with path.open('rb') as stream:
            data = stream.read(LIMIT + 1)
        if len(data) > LIMIT:
            raise EvidenceError('EVIDENCE_TOO_LARGE', 'Evidence exceeds 10 MiB')
        try:
            text = data.decode('utf-8-sig')
        except UnicodeDecodeError as exc:
            raise EvidenceError('EVIDENCE_ENCODING', 'Only verified UTF-8/ASCII text is supported') from exc
        return text, {'path': str(path), 'sha256': hashlib.sha256(data).hexdigest(), 'size_bytes': len(data)}

    def capabilities(self, args):
        import sys

        return {
            'state': 'available' if sys.platform == 'win32' else 'unsupported_host',
            'native_simulation_verified': False,
            'native_start': 'owned_original_script_job',
            'native_status': 'owned_job_state_and_current_worker_identity',
            'native_stop': 'request_cancellation_via_owned_child_handle',
            'available': ['inspect_existing_protocol_evidence', 'run_isolated_project',
                          'run_explicit_delay_scenarios', 'run_integer_headway_sweep', 'launch_owned_interactive_window',
                          'attach_reviewed_dispatching_rules', 'pause_at_native_signal_stop_threshold',
                          'configure_original_output_sampling_units_and_occupation_slot'],
            'engine': 'Stock English OpenTrack 1.7 on Windows',
            'source_contract': 'Explicit .run and its selected, relocatable native archive closure',
            'interactive_controls': 'stock_simulation_window_after_owned_interactive_launch',
            'per_train_verification': 'requires explicit expected terminal events and bound new outputs',
        }

    def control(self, args):
        from . import native_execution

        if args.job_directory is None:
            return {'state': 'blocked', 'requested_action': args.action, 'executed': False,
                    'job_id': None, 'native_simulation_verified': False,
                    'reason_code': 'NATIVE_JOB_REQUIRED',
                    'reason': 'Select a job directory to start, inspect or stop an owned native job.'}
        try:
            if args.action == 'start':
                return native_execution.start(self.root, args)
            return native_execution.job_control(self.root, args)
        except (OSError, ValueError) as exc:
            raise EvidenceError('NATIVE_JOB_REJECTED', str(exc)) from exc

    def inspect(self, args):
        run_path = self._path(args.run_file)
        run_text, run_meta = self._read(run_path)
        parameters = {}
        for line in run_text.splitlines():
            if not line.strip() or line.startswith('//'):
                continue
            fields = line.split('#')
            if len(fields) != 3 or fields[2] != '' or (fields[0] in parameters and fields[0] in (*CATALOG_KEYS, 'OutputPath', 'Start Time', 'Stop Time', 'Step', 'Start Day Offset', 'Stop Day Offset')):
                raise EvidenceError('RUN_FORMAT', 'Expected key#value# records with unique simulation/catalog parameters')
            parameters[fields[0]] = fields[1]
        if not parameters.get('OutputPath'):
            raise EvidenceError('OUTPUT_NOT_CONFIGURED', 'Selected run has no OutputPath')
        output = Path(parameters['OutputPath'])
        output = self._path(output if output.is_absolute() else run_path.parent / output)
        protocol_path = self._path(args.protocol_file)
        if protocol_path.parent != output or not re.fullmatch(r'OT_Protocol\..+\.txt', protocol_path.name):
            raise EvidenceError('PROTOCOL_NOT_SELECTED_OUTPUT', 'Select an OT_Protocol.*.txt directly in the run OutputPath')
        text, protocol_meta = self._read(protocol_path)
        messages_path = self._path(output / 'OT_Messages.txt')
        message_text, message_meta = self._read(messages_path) if messages_path.is_file() else ('', None)
        # Duplicated headers are ambiguous rather than silently selecting the first.
        def one(pattern):
            matches = re.findall(pattern, text, re.M)
            return matches[0] if len(matches) == 1 else None
        catalog_matches = {}
        for key in CATALOG_KEYS:
            value = one(r'^' + key + r':([^\r\n]+)\r?$')
            expected = parameters.get(key)
            # No cross-platform path remapping is invented. Comparison is lexical,
            # not proof of matching catalog bytes at simulation time.
            catalog_matches[key] = bool(value and expected and value.strip().replace('\\', '/') == expected.replace('\\', '/'))
        window = one(r'^Simulation Time\s*:\s*(\d\d:\d\d:\d\d) - (\d\d:\d\d:\d\d)\s*$')
        step = one(r'^Simulation Step\s*:\s*([\d.]+)\s*$')
        try:
            actual_step = float(step) if step else None
            configured_step = float(parameters.get('Step', 'nan'))
            step_matches = bool(actual_step and math.isfinite(actual_step) and math.isfinite(configured_step) and math.isclose(actual_step, configured_step, rel_tol=1e-6, abs_tol=1e-6))
            days = [int(parameters.get(key, '0')) for key in ('Start Day Offset', 'Stop Day Offset')]
        except ValueError as exc:
            raise EvidenceError('RUN_OR_PROTOCOL_NUMERIC_FORMAT', 'Invalid Step or day offset') from exc
        used = None
        if text.count('Used Courses:') == 1 and text.count('Occupations:') == 1:
            before, after = text.split('Used Courses:', 1)
            if 'Occupations:' in after:
                used = [line.strip() for line in after.split('Occupations:', 1)[0].splitlines() if line.strip()]
        counts = Counter(used or [])
        expected = set(args.expected_course_ids)
        ids_match = used is not None and set(used) == expected and len(used) == len(expected)
        message_lines = [x.strip() for x in message_text.splitlines()]
        ended = 'End of Simulation' in message_lines
        canceled = 'Cancel Simulation' in message_lines
        window_matches = bool(window and tuple(window) == (parameters.get('Start Time'), parameters.get('Stop Time')))
        protocol_consistent = all(catalog_matches.values()) and window_matches and step_matches and not any(days) and ids_match and ended and not canceled
        rows = [{'course_id': course, 'listed_in_used_courses': None if used is None else course in counts,
                 'departure_observed': None, 'terminal_arrival_time': None, 'terminal_reached': None,
                 'canceled': None, 'interrupted': None} for course in args.expected_course_ids]
        return {'state': 'incomplete_evidence', 'goal_complete': False, 'native_simulation_verified': False,
                'evidence_level': 'existing_native_protocol_text_only',
                'files': {'run': run_meta, 'protocol': protocol_meta, 'messages': message_meta},
                'catalog_path_matches': catalog_matches, 'catalog_content_binding': 'unknown',
                'same_execution_binding': 'unknown', 'protocol_consistent_with_selected_run': protocol_consistent,
                'actual_clock_window': list(window) if window else None, 'window_matches': window_matches,
                'actual_step_s': actual_step, 'step_matches': step_matches, 'configured_day_offsets': days,
                'protocol_day_offset_evidence': 'unknown', 'full_24h_simulated': None,
                'expected_courses': len(expected), 'used_course_lines': used,
                'used_ids_match': ids_match,
                'missing_used_ids': sorted(expected - set(used)) if used is not None else None,
                'unexpected_used_ids': sorted(set(used) - expected) if used is not None else None,
                'duplicate_used_ids': sorted(k for k, count in counts.items() if count > 1),
                'end_marker_observed': ended, 'cancel_marker_observed': canceled,
                'per_train': rows, 'all_courses_completed': None,
                'conflicts': None, 'deadlocks': None, 'not_departed': None,
                'cancellations': True if canceled else None, 'interruptions': None,
                'blockers': ['NO_VERIFIED_PER_TRAIN_RESULT_FORMAT', 'NO_24H_ELAPSED_TIME_EVIDENCE',
                             'NO_CONFLICT_DEADLOCK_COVERAGE', 'NO_RUN_CONTENT_OR_EXECUTION_BINDING'],
                'limitation': 'Used Courses is a list, not arrival/departure evidence. Marker absence does not prove zero incidents. No verified arrival/occupation result fixture is supplied. Caller expected IDs are requirements, not observed native trains.'}


def tool_definitions(root):
    """Rows directly compatible with Registry.Tool(*row); append before filtering."""
    service = SimulationEvidence(root)
    from .native_experiments import NativeExperiment, NativeExperimentTools
    from .native_experiment_progress import tool_definitions as experiment_progress

    return [
        ('opentrack_simulation_capabilities', 'Report supported original script-job controls and evidence contracts.', Empty, service.capabilities),
        ('opentrack_simulation_control', 'Start a fresh isolated OpenTrack 1.7 job, query state, or request cancellation. Batch mode runs explicit delay scenarios. Interactive mode accepts a clock breakpoint, stock signal-stop threshold, or original Output settings. A source-bound OTD manifest attaches dispatching rules to compatible scripted runs.', Control, service.control, False, False),
        ('opentrack_prepare_native_experiment', 'Prepare SHA-bound launch requests and evidence checks for a Defined-delay pair, OTD toggle or graphical signal observation. Does not publish files or launch OpenTrack.', NativeExperiment, NativeExperimentTools(root).prepare),
        *experiment_progress(root),
        ('opentrack_inspect_simulation_evidence', 'Read selected existing native protocol/messages, compare exact required Course IDs, and report unknown train arrival/24h/incident evidence. Cannot certify successful simulation.', InspectEvidence, service.inspect),
    ]


class EvidenceRegistry:
    """Small standalone profile, preserving the main registry envelope contract."""
    def __init__(self, root, profile='simulation-evidence'):
        if profile not in ('simulation-evidence', 'all'):
            raise EvidenceError('PROFILE_UNKNOWN', 'Supported profiles: simulation-evidence, all')
        self.profile = profile
        self.tools = {row[0]: row for row in tool_definitions(root)}

    def list(self):
        return [{'name': n, 'description': d, 'inputSchema': m.model_json_schema(),
                 'annotations': {'readOnlyHint': not flags or flags[0], 'destructiveHint': False,
                                 'idempotentHint': not flags or flags[0], 'openWorldHint': False}}
                for n, d, m, _, *flags in self.tools.values()]

    def envelope(self, name, arguments):
        try:
            if name not in self.tools:
                raise EvidenceError('UNKNOWN_TOOL', 'Discover supported tools with tools/list')
            _, _, model, handler, *_ = self.tools[name]
            return {'ok': True, 'result': handler(model.model_validate(arguments))}
        except (EvidenceError, ValidationError, OSError) as exc:
            return {'ok': False, 'error': {'code': getattr(exc, 'code', 'INVALID_ARGUMENTS' if isinstance(exc, ValidationError) else 'EVIDENCE_IO_ERROR'), 'message': str(exc)}}
