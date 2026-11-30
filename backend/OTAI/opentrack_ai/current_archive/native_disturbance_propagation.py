"""Compare time and throughput changes across an exact original incident pair."""

from collections import defaultdict
from pathlib import Path
import re
from statistics import mean, median

from pydantic import Field, model_validator

from ..errors import APIError
from ..native_execution import OTD_RULE_MEMBER, scenario_command
from . import catalogs, native_evaluation_formats as fmt, native_incident_effects, writer
from .native_headway_tools import Run
from .native_interlocking import FrozenRailwayRun
from .native_result_tools import EvaluateNativeRunTools, Name
from .native_run_evaluation import read_receipts
from .native_station_throughput import (
    ObservationWindow, ThroughputCourse, configured_window, measure as measure_throughput,
)
from .operating_plan_edit import text
from .tools import Input


TOOL = 'opentrack_compare_native_disturbance_propagation'


class DisturbanceStudy(Input):
    control: Run
    incident: Run
    name: Name
    witness_course_id: Name
    course_outcomes: list[ThroughputCourse] = Field(min_length=1, max_length=128)
    station_signs: list[Name] = Field(min_length=1, max_length=128)
    windows: list[ObservationWindow] = Field(default_factory=list, max_length=24)
    recovery_tolerance_s: float = Field(default=1.0, ge=1, le=3600, allow_inf_nan=False)
    event_offset: int = Field(default=0, ge=0, le=10000)
    event_limit: int = Field(default=100, ge=1, le=1000)

    @model_validator(mode='after')
    def witness(self):
        ids = [row.course_id.casefold() for row in self.course_outcomes]
        if len(set(ids)) != len(ids) or self.witness_course_id not in {row.course_id for row in self.course_outcomes}:
            raise ValueError('Declare distinct Course outcomes including the exact incident witness')
        return self


def launch_preferences(railway, evidence):
    root = railway.settings['project_root']
    manifest = evidence['input_sha256']
    candidates = [name for name in manifest if name.lower().endswith('.run')]
    fmt.require(len(candidates) == 1 and OTD_RULE_MEMBER not in manifest
                and evidence.get('dispatching_rules') is None, 'Use one ordinary original batch run without OTD')
    command = evidence['command']
    fmt.require(type(command) is list and command and isinstance(command[0], str)
                and Path(command[0]).name.casefold() == 'opentrack.exe'
                and command == scenario_command(Path(command[0]), root, {'run_file': candidates[0]}, {}),
                'Require the stock batch launcher arguments')
    course_timetable = Path(railway.settings['paths']['TimetableFile']).relative_to(root).as_posix()
    writebacks = evidence.get('input_writebacks')
    fmt.require(evidence.get('outcome') == 'exited'
                and isinstance(writebacks, dict) and set(writebacks) <= {course_timetable}
                and all(isinstance(sha, str) and re.fullmatch(r'[0-9a-f]{64}', sha) for sha in writebacks.values()),
                'Original run did not report a normal exit with permitted input writebacks')
    fmt.require({'prefs_sha256_before', 'prefs_sha256_after'} <= evidence.keys(),
                'Original Preferences digest evidence is missing')
    before, after = (evidence[key] for key in ('prefs_sha256_before', 'prefs_sha256_after'))
    fmt.require(before == after and evidence.get('prefs_file_changed') is False
                and (before is None or isinstance(before, str) and re.fullmatch(r'[0-9a-f]{64}', before)),
                'Original Preferences changed or lacked a valid digest')
    return {'launcher_executable': command[0], 'preferences_sha256': before}


def station_signs_by_label(railway):
    blob = railway.dependency(railway.settings['paths']['StationFile'])
    stations = catalogs.station_items(writer.load_next_compatible(blob)[0])
    labels = defaultdict(list)
    for sign, station in stations.items():
        labels[(text(station, 2) or '').strip()].append(sign)
    return labels


def event_index(courses, labels):
    scheduled = defaultdict(list)
    unplanned = 0
    for course in courses:
        cid = course['course_id']
        for event in course['events']:
            station, kind, planned = event['station'], event['kind'], event.get('planned_s')
            if planned is None:
                unplanned += 1
                continue
            sign, = labels[station]
            scheduled[cid, sign, kind, planned].append(event['time_s'])
    fmt.require(sum(map(len, scheduled.values())) + unplanned <= 10000,
                'Disturbance analysis supports up to 10,000 timetable events per run')
    return scheduled, unplanned


def align_events(control, incident, labels):
    (baseline, baseline_unplanned), (treatment, treatment_unplanned) = (
        event_index(courses, labels) for courses in (control, incident))
    paired, unpaired = [], []
    for identity in sorted(baseline.keys() | treatment.keys()):
        cid, sign, kind, planned = identity
        first, second = baseline.get(identity, []), treatment.get(identity, [])
        common = {'course_id': cid, 'station_sign': sign, 'kind': kind, 'planned_s': planned}
        if len(first) != 1 or len(second) != 1:
            unpaired.append({**common, 'control_times_s': first, 'incident_times_s': second})
            continue
        a, b = first[0], second[0]
        paired.append({**common, 'control_actual_s': a, 'incident_actual_s': b,
                       'observation_s': max(a, b), 'delay_change_s': round(b - a, 6)})
    paired.sort(key=lambda row: (row['observation_s'], row['course_id'], row['station_sign'],
                                 row['planned_s'], row['kind']))
    return paired, unpaired, {'control': baseline_unplanned, 'incident': treatment_unplanned}


def delay_summary(rows, tolerance):
    values = [row['delay_change_s'] for row in rows]
    changed = [row for row in rows if abs(row['delay_change_s']) > tolerance]
    return {
        'matched_events': len(rows), 'changed_events_above_tolerance': len(changed),
        'maximum_delay_change_s': max(values, default=None),
        'minimum_delay_change_s': min(values, default=None),
        'mean_delay_change_s': round(mean(values), 6) if values else None,
        'median_delay_change_s': median(values) if values else None,
        'first_change_observed_s': changed[0]['observation_s'] if changed else None,
        'last_change_observed_s': changed[-1]['observation_s'] if changed else None,
    }


def measure_recovery(rows, unpaired, incident_interval, tolerance, verified_effect):
    begin, end = incident_interval
    before = [row for row in rows if row['observation_s'] < begin]
    changed = [row for row in rows if row['observation_s'] >= begin and abs(row['delay_change_s']) > tolerance]
    last_change = changed[-1]['observation_s'] if changed else None
    result = {
        'status': 'not_observed_in_window', 'tolerance_s': tolerance, 'incident_stop_s': end,
        'pre_incident_observation_count': len(before), 'last_change_observed_s': last_change,
        'recovery_observed_s': None, 'seconds_after_incident_stop': None,
        'scope': 'Matched scheduled timetable events only, using the later observation of each pair',
    }
    if unpaired or not rows:
        return {**result, 'status': 'incomplete_scheduled_event_alignment'}
    if not verified_effect:
        return {**result, 'status': 'native_effect_unconfirmed'}
    if any(abs(row['delay_change_s']) > tolerance for row in before):
        return {**result, 'status': 'pre_incident_difference'}
    if not changed:
        return {**result, 'status': 'no_schedule_shift_above_tolerance'}
    first_stable = next((row for row in rows
                         if row['observation_s'] >= end and row['observation_s'] > last_change), None)
    if first_stable is None:
        return result
    recovered = first_stable['observation_s']
    return {**result, 'status': 'observed', 'recovery_observed_s': recovered,
            'seconds_after_incident_stop': round(recovered - end, 6),
            'first_stable_event': first_stable}


def windows_for(args, run_window, incident_interval):
    if args.windows:
        return [row.model_dump() for row in args.windows]
    a, b = run_window
    start, stop = incident_interval
    return [{'start_s': begin, 'stop_s': end}
            for begin, end in ((a, start), (start, stop), (stop, b)) if begin < end]


def throughput_deltas(control, incident):
    results = []
    for before, after in zip(control['station_results'], incident['station_results'], strict=True):
        fmt.require(before['station_sign'] == after['station_sign'], 'Original station bindings differ')
        rows = []
        for a, b in zip(before['windows'], after['windows'], strict=True):
            counts, changed = a['event_counts'], b['event_counts']
            rates, changed_rates = a['observed_events_per_hour'], b['observed_events_per_hour']
            rows.append({
                'start_s': a['start_s'], 'stop_s': a['stop_s'],
                'control_counts': counts, 'incident_counts': changed,
                'count_change': {name: changed[name] - count for name, count in counts.items()},
                'observed_rate_change_per_hour': {
                    name: round(changed_rates[name] - rate, 6) for name, rate in rates.items()},
                'distinct_course_count_change': b['distinct_course_count'] - a['distinct_course_count'],
            })
        results.append({'station_sign': before['station_sign'], 'display_name': before['display_name'], 'windows': rows})
    return results


class DisturbanceTools(EvaluateNativeRunTools):
    def compare(self, args):
        try:
            return self.compare_pair(args)
        except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_DISTURBANCE_PROPAGATION_INVALID',
                           'Could not compare matched original disturbance runs', str(exc)[:500]) from exc

    def compare_pair(self, args):
        outcomes = [row.model_dump(exclude_none=True) for row in args.course_outcomes]
        # The existing physical-effect receipt reports the witness Course as the first outcome.
        outcomes.sort(key=lambda row: row['course_id'] != args.witness_course_id)
        cases = (args.control, args.incident)
        outputs = [self.directory(case.output_directory) for case in cases]
        receipt_paths = [self.directory(case.evidence_directory) for case in cases]
        fmt.require(len(set(outputs + receipt_paths)) == 4, 'Use four separate original output and evidence directories')
        receipts = [read_receipts(path, secure_bytes=self.secure_bytes) for path in receipt_paths]
        fmt.require(len({(row['pid'], row['started_utc']) for row in receipts}) == 2,
                    'Provide two independent original launches')
        paired = [
            FrozenRailwayRun(output, receipt, outcomes, self.secure_bytes)
            for output, receipt in zip(outputs, receipts, strict=True)]
        control, incident = paired
        before, after = [launch_preferences(run, receipt) for run, receipt in zip(paired, receipts, strict=True)]
        fmt.require(before == after, 'Original executable path or stable Preferences differs between runs')
        effect = native_incident_effects.measure(control, incident, *receipts, args.name, args.witness_course_id)
        run_window = configured_window(control, receipts[0])
        fmt.require(run_window == configured_window(incident, receipts[1]), 'Original simulation windows differ')
        declared, observed = (effect[key] for key in ('declared_incident_window_s', 'original_activation_log_s'))
        incident_interval = min(declared[0], observed[0]), max(declared[1], observed[1])
        fmt.require(run_window[0] <= incident_interval[0] < incident_interval[1] <= run_window[1],
                    'The original incident transitions must lie in the completed run window')
        request = {'station_signs': args.station_signs, 'windows': windows_for(args, run_window, incident_interval),
                   'peak_window_s': None}
        throughput = [measure_throughput(run, receipt, request)
                      for run, receipt in zip(paired, receipts, strict=True)]
        rows, unpaired, untimed = align_events(control.receipt['courses'], incident.receipt['courses'],
                                               station_signs_by_label(control))
        tolerance = args.recovery_tolerance_s
        by_course, by_station = defaultdict(list), defaultdict(list)
        for row in rows:
            by_course[row['course_id']].append(row)
            by_station[row['station_sign']].append(row)
        page = rows[args.event_offset:args.event_offset + args.event_limit]
        return {
            'paired_original_inputs_verified': True, 'physical_incident_effect_verified': effect['verified_effect'],
            'incident': effect, 'observed_incident_bounds_s': incident_interval, 'configured_window_s': run_window,
            'preferences_sha256': before['preferences_sha256'], 'delay_change_definition': 'Incident minus control seconds',
            'course_delays': [
                {'course_id': cid, **delay_summary(by_course[cid], tolerance)}
                for cid in (row['course_id'] for row in outcomes)
            ],
            'station_delays': [
                {'station_sign': sign, **delay_summary(by_station[sign], tolerance)} for sign in args.station_signs
            ],
            'matched_event_count': len(rows), 'matched_event_offset': args.event_offset, 'matched_events': page,
            'matched_events_have_more': args.event_offset + len(page) < len(rows),
            'unmatched_scheduled_identity_count': len(unpaired), 'unmatched_scheduled_examples': unpaired[:20],
            'events_without_planned_time': untimed,
            'recovery': measure_recovery(rows, unpaired, incident_interval, tolerance, effect['verified_effect']),
            'station_window_throughput': throughput_deltas(*throughput),
            'throughput_scope': 'Observed counts in the same half-open windows for two completed original simulations',
            'original_output_sha256': {side: result['original_output_sha256']
                                       for side, result in zip(('control', 'incident'), throughput, strict=True)},
        }


def tool_definitions(root):
    return [(TOOL, 'Compare two completed original runs with a sole verified deterministic Incident input. '
             'Match the complete Course roster, quantify per-Course and station timetable shifts, compare '
             'station throughput in common absolute windows, and bound observed timetable recovery. Read only.',
             DisturbanceStudy, DisturbanceTools(root).compare)]
