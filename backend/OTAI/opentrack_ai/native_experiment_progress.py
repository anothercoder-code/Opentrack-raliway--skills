"""Read progress and evidence for an explicit previously prepared native experiment."""

from pathlib import Path

from . import native_execution as native
from .current_archive.native_delay_batch_tools import CompareDefinedDelay, NativeDelayBatch
from .current_archive.native_otd_reservation_effect import (
    CompareNativeOTDReservationEffect, NativeOTDReservationEffectTools,
)
from .errors import APIError
from .license_authorization import SoftwareAuthorizationError, require_authorization
from .native_experiments import descriptor_sha256
from .simulation_evidence import Control, Empty, EvidenceError


COMPARISONS = {
    'defined_delay': ('opentrack_compare_native_defined_delay', CompareDefinedDelay, NativeDelayBatch, 'compare_defined'),
    'otd_toggle': ('opentrack_compare_native_otd_reservation_effect', CompareNativeOTDReservationEffect,
                   NativeOTDReservationEffectTools, 'compare'),
}
KINDS = (*COMPARISONS, 'signal_observation')
READ_ERRORS = (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError)
COMPARISON_ERRORS = (APIError,) + READ_ERRORS


class NativeExperimentProgress(Empty):
    prepared: dict


class NativeExperimentProgressTools:
    def __init__(self, root):
        self.root = Path(root).resolve()

    def progress(self, args):
        try:
            require_authorization(self.root)
            return self._progress(args.prepared)
        except SoftwareAuthorizationError as exc:
            raise EvidenceError(exc.code, str(exc)) from exc
        except READ_ERRORS as exc:
            raise EvidenceError('NATIVE_EXPERIMENT_PLAN_REJECTED', str(exc)[:600]) from exc

    def _progress(self, plan):
        checksum = plan['plan_sha256']
        native.require(checksum == descriptor_sha256({key: value for key, value in plan.items()
                                                       if key != 'plan_sha256'}),
                       'Provide the unchanged descriptor from the preparation tool')
        kind = plan['kind']
        native.require(kind in KINDS and plan['state'] == 'prepared', 'Unknown experiment descriptor')
        cases = plan['cases']
        native.require(isinstance(cases, list) and 1 <= len(cases) <= 12, 'Invalid experiment case count')
        if kind in COMPARISONS:
            native.require(len(cases) == (1 if kind == 'defined_delay' else 2), 'Incomplete paired experiment')

        rows = []
        paths = set()
        controls = []
        for case in cases:
            control = Control.model_validate(case['request'])
            native.require(control.action == 'start' and control.job_directory
                           and control.source_sha256 == plan['source_sha256'],
                           'Case does not bind the prepared experiment source')
            job = native.child_path(self.root, control.job_directory)
            native.require(job not in paths, 'A job directory cannot be reused across cases')
            paths.add(job)
            controls.append(control)
            rows.append(self._case(case, control, job))

        ready = all(row['state'] == 'completed' and row['comparison_inputs_available'] for row in rows)
        if kind == 'signal_observation':
            evidence = {'state': 'manual_observation_required', 'checks': plan['evidence_checks']}
        elif ready:
            evidence = self._compare(kind, plan['evidence_checks'], rows, controls)
        else:
            evidence = {'state': 'waiting_for_runs', 'missing_cases': [
                row['id'] for row in rows
                if row['state'] != 'completed' or not row['comparison_inputs_available']
            ]}

        next_job = None
        active = any(row.get('worker_alive') or row['state'] in ('preparing', 'running', 'submission_incomplete')
                     for row in rows)
        if not active:
            completed_states = {'completed', 'stopped'} if kind == 'signal_observation' else {'completed'}
            for row, case, control in zip(rows, cases, controls, strict=True):
                if row['state'] in completed_states:
                    continue
                if row['state'] == 'not_submitted':
                    try:
                        current = native.plan_start(self.root, control).request
                        native.require(descriptor_sha256(current) == case['owned_request_sha256'],
                                       'The launch request has drifted since preparation')
                        next_job = {'tool': 'opentrack_simulation_control', 'profile': 'simulation-evidence',
                                    'arguments': case['request']}
                    except READ_ERRORS as exc:
                        row.update(state='source_or_configuration_changed', error=str(exc)[:600])
                break

        return {'plan_sha256': checksum, 'kind': kind, 'cases': rows, 'next_job': next_job,
                'evidence': evidence, 'native_application_started_by_this_call': False}

    def _case(self, case, control, job):
        row = {'id': case['id'], 'job_directory': control.job_directory,
               'comparison_inputs_available': False}
        if not job.exists():
            return {**row, 'state': 'not_submitted'}
        try:
            if not native.child_path(job, 'submission.json').is_file():
                state_path = native.child_path(job, 'state.json')
                if state_path.is_file():
                    state = native.read_json(state_path)
                    if state['state'] == 'failed':
                        return {**row, 'state': 'failed', 'error': state.get('error')}
                return {**row, 'state': 'submission_incomplete'}
            request = native.read_json(native.child_path(job, 'request.json'))
            native.require(descriptor_sha256(request) == case['owned_request_sha256'],
                           'Owned job request differs from the prepared request')
            status = native.job_control(self.root, Control(action='status', job_directory=control.job_directory))
            row.update(state=status['state'], worker_alive=status['worker_alive'], error=status.get('error'))
            if status['state'] != 'completed':
                row['active_scenario'] = status.get('active_scenario')
                return row
            trials = [(item['scenario'], item['evidence_directory']) for item in case['trials']]
            native.require(trials == [(item['scenario'], item['evidence_directory']) for item in status['runs']],
                           'Completed trial inventory differs from the prepared experiment')
            evidence = {}
            for scenario, directory in trials:
                folder = native.child_path(self.root, directory)
                native.require(folder == job / 'runs' / str(scenario) / 'evidence',
                               'Trial evidence is outside its exact job binding')
                missing = [name for name in ('before.json', 'process.json', 'preflight.json', 'relocation.json',
                                             'evaluation.json') if not native.child_path(folder, name).is_file()]
                evidence[str(scenario)] = {'evidence_directory': directory, 'missing': missing}
            row['trials'] = evidence
            row['comparison_inputs_available'] = all(not item['missing'] for item in evidence.values())
            return row
        except READ_ERRORS as exc:
            return {**row, 'state': 'binding_rejected', 'error': str(exc)[:600]}

    def _compare(self, kind, checks, rows, controls):
        tool, schema, reader, method = COMPARISONS[kind]
        try:
            native.require(isinstance(checks, list) and len(checks) == 1 and checks[0]['tool'] == tool,
                           'The evidence check does not match the prepared experiment')
            params = schema.model_validate(checks[0]['arguments'])
            if kind == 'defined_delay':
                native.require(params.job_directory == rows[0]['job_directory'], 'Defined evidence points to another job')
            else:
                for run, control in zip((params.control, params.enabled), controls, strict=True):
                    job = native.child_path(self.root, control.job_directory)
                    trial = job / 'runs' / '0'
                    native.require(native.child_path(self.root, run.evidence_directory) == trial / 'evidence'
                                   and native.child_path(self.root, run.output_directory) == trial / 'project' / 'output',
                                   'OTD evidence does not point to the two exact prepared jobs')
            result = getattr(reader(self.root), method)(params)
            return {'state': 'comparison_read', 'tool': tool, 'result': result}
        except COMPARISON_ERRORS as exc:
            return {'state': 'comparison_rejected', 'tool': tool, 'error': str(exc)[:600],
                    'code': getattr(exc, 'code', None)}


def tool_definitions(root):
    return [
        ('opentrack_read_native_experiment_progress',
         'Read a sealed prepared original-run experiment. Reports missing jobs and evidence, '
         'offers the next exact start request when ready, and reads eligible Defined or OTD comparisons. '
         'Does not start or stop OpenTrack.',
         NativeExperimentProgress, NativeExperimentProgressTools(root).progress),
    ]
