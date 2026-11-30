"""Prepare two independent physical joins and read both from one original run."""

from pathlib import Path

from pydantic import Field, model_validator

from . import native_execution as native
from .current_archive import native_evaluation_formats as fmt, route_factory, writer
from .current_archive.native_headway_tools import Run, SpacingCourse
from .current_archive.native_platform_join import DirectedPlatform, PlatformJoinTools, VerifyNativePlatformJoin
from .current_archive.native_result_tools import Name
from .current_archive.native_run_evaluation import OutputFiles, basename, bound_run, read_receipts
from .current_archive.tools import Input, PathText
from .errors import APIError
from .license_authorization import SoftwareAuthorizationError, require_authorization
from .native_platform_join_trial import PlatformJoinTrialTools, PreparePlatformJoinTrial
from .native_validation_queue import Sha256


class JoinPair(Input):
    receiver: SpacingCourse
    donor: SpacingCourse
    expected_platform: DirectedPlatform
    main_visit_index: int | None = Field(default=None, gt=0)
    contact_tolerance_m: float = Field(default=.3, ge=.17, le=2, allow_inf_nan=False)


class BoundJoinPair(JoinPair):
    track_id: Name
    stop_edge_document: Name
    stop_edge_id: int = Field(ge=0)


def check_pairs(pairs):
    courses = {basename(item.course_id).casefold() for pair in pairs for item in (pair.receiver, pair.donor)}
    platforms = {(pair.expected_platform.document.casefold(), pair.expected_platform.end_id) for pair in pairs}
    if len(courses) != 4 or len(platforms) != 2:
        raise ValueError('Select four distinct Courses and two different directed station reference Ends')
    if any(item.terminal_event != 'Arr.' or item.terminal_stop is False
           for pair in pairs for item in (pair.receiver, pair.donor)):
        raise ValueError('Both pairs require terminal arrival and zero-speed outcome expectations')


class PrepareDoubleTrackJoin(Input):
    project_directory: PathText
    run_file: str = Field(min_length=1, max_length=100)
    job_directory: PathText
    executable: PathText = 'OpenTrack.app/OpenTrack.exe'
    source_sha256: dict[str, Sha256] | None = Field(default=None, min_length=1, max_length=2048)
    station_sign: Name
    pairs: list[JoinPair] = Field(min_length=2, max_length=2)
    timeout_s: int = Field(default=180, ge=1, le=86400)

    @model_validator(mode='after')
    def independent_pairs(self):
        check_pairs(self.pairs)
        return self


class VerifyDoubleTrackJoin(Input):
    run: Run
    station_sign: Name
    pairs: list[BoundJoinPair] = Field(min_length=2, max_length=2)
    effective_input_sha256: dict[str, Sha256] = Field(min_length=1, max_length=2048)
    expected_command: list[str] = Field(min_length=3, max_length=3)

    @model_validator(mode='after')
    def independent_pairs(self):
        check_pairs(self.pairs)
        edges = {(pair.stop_edge_document.casefold(), pair.stop_edge_id) for pair in self.pairs}
        if len(edges) != 2 or len({pair.track_id.casefold() for pair in self.pairs}) != 2:
            raise ValueError('Bind both physically distinct stopping Edges and their distinct saved track identities')
        return self


def source_tracks(source, inventory, preparations, secure_bytes):
    """Resolve saved track names from the sealed source worksheets."""
    worksheets = {}
    tracks = []
    for preparation in preparations:
        document, edge_id = preparation['frozen_platform']['stopping_edge']
        if document not in worksheets:
            member, = (name for name in inventory
                       if Path(name).suffix.lower() == '.opentrack' and Path(name).stem == document)
            blob = secure_bytes(source / member)
            native.require(native.digest(blob) == inventory[member],
                           'The reviewed source worksheet changed during preparation')
            _, worksheets[document] = route_factory.document(writer.load_next_compatible(blob)[0])
        edge = worksheets[document][edge_id]
        native.require(writer.kind(edge) == 'OTEdgeModel', 'The reviewed stopping identity is not a native Edge')
        track = writer.string(edge.contents[19].value)
        native.require(track and track == track.strip(), 'Both stopping Edges require exact nonempty native track names')
        tracks.append({'track_id': track, 'stop_edge_document': document, 'stop_edge_id': edge_id})
    return tracks


def required_course_files(pair):
    return {'OT_Messages.txt', 'OT_CourseStatistics.txt'} | {
        f'OT_{basename(item.course_id)}.{kind}'
        for item in (pair.receiver, pair.donor) for kind in ('tt', 'vt', 'st1', 'sigpos')
    }


def downstream_arrival(files, pair, observed):
    """Match the continuation sample to the receiver's own original terminal."""
    course = pair.receiver.course_id
    events = fmt.timetable(files.read(f'OT_{basename(course)}.tt'), course)
    departure = observed['original_timetable_events']['receiver_departure']
    onward = observed['receiver_onward_sample']
    contact = observed['contact_time_s']
    fmt.require(bool(events), 'The receiver has no original timetable events')
    terminal = events[-1]
    fmt.require(terminal['kind'] == 'Arr.' and terminal['station'] == pair.receiver.terminal_station
                and terminal['time_s'] > departure['time_s']
                and onward['time_s'] > contact
                and onward['time_s'] <= terminal['time_s'] + pair.receiver.event_tolerance_s,
                'The paired receiver does not have a bound downstream arrival after its original post-join movement')
    return terminal


class DoubleTrackJoinTools(PlatformJoinTools):
    def prepare_double(self, args):
        try:
            require_authorization(self.root)
            source = self.path(args.project_directory)
            prep = PlatformJoinTrialTools(self.root)
            common = args.model_dump(exclude={'pairs'}, exclude_none=True)
            prepared = []
            for pair in args.pairs:
                result = prep.prepare(PreparePlatformJoinTrial(**common, **pair.model_dump(exclude_none=True)))
                prepared.append(result)
                common['source_sha256'] = result['start_arguments']['source_sha256']
            first, second = prepared
            native.require(first['expected_command'] == second['expected_command']
                           and first['effective_input_sha256'] == second['effective_input_sha256'],
                           'Both pairs must share the same exact frozen original scenario')
            tracks = source_tracks(source, common['source_sha256'], prepared, self.secure_bytes)
            contract = VerifyDoubleTrackJoin(
                run=Run.model_validate(first['evidence_arguments']['run']), station_sign=args.station_sign,
                pairs=[BoundJoinPair(**pair.model_dump(exclude_none=True), **track)
                       for pair, track in zip(args.pairs, tracks, strict=True)],
                effective_input_sha256=first['effective_input_sha256'], expected_command=first['expected_command'],
            )
            start = {**first['start_arguments'], 'expectations': {'courses': [
                item.model_dump(exclude_none=True) for pair in args.pairs for item in (pair.receiver, pair.donor)
            ]}}
            return {
                'state': 'prepared', 'start_tool': 'opentrack_simulation_control', 'start_profile': 'simulation-evidence',
                'start_arguments': start, 'evidence_tool': 'opentrack_verify_native_double_track_join',
                'evidence_arguments': contract.model_dump(mode='json', exclude_none=True),
                'required_original_outputs': sorted(set(first['required_original_outputs']) | set(second['required_original_outputs'])),
                'track_bindings': [{**track, **item['frozen_platform']} for track, item in zip(tracks, prepared, strict=True)],
                'native_double_track_join_verified': False,
            }
        except SoftwareAuthorizationError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_DOUBLE_TRACK_JOIN_PREPARE', 'Could not prepare the two directed platform joins',
                           str(exc)[:500]) from exc

    def verify_double(self, args):
        try:
            require_authorization(self.root)
            directory = self.path(args.run.evidence_directory)
            if not directory.exists() or not (directory / 'process.json').exists():
                return {'state': 'not_observed' if directory.exists() else 'not_run',
                        'native_double_track_join_verified': False}
            evidence = read_receipts(self.directory(args.run.evidence_directory), secure_bytes=self.secure_bytes)
            if evidence.get('outcome') != 'exited' or evidence['exit_code'] != 0:
                return {'state': 'failed', 'native_double_track_join_verified': False,
                        'process_outcome': evidence.get('outcome'), 'process_exit_code': evidence['exit_code']}
            native.require(evidence['command'] == args.expected_command
                           and evidence['input_sha256'] == args.effective_input_sha256,
                           'Original execution does not match the prepared command and effective input seals')
            output = self.directory(args.run.output_directory)
            started, names, hashes, provenance, frozen = bound_run(evidence, output, self.secure_bytes)
            native.require(frozen and frozen['delay_scenario'] == '0' and provenance['executable_matches']
                           and provenance['archive_hashes_verified'], 'Expected one sealed stock scenario 0')
            files = OutputFiles(output, started, names, hashes, self.secure_bytes)
            reports = []
            for pair in args.pairs:
                identity = {'track_id': pair.track_id, 'directed_platform_end': pair.expected_platform.model_dump(),
                            'stopping_edge': [pair.stop_edge_document, pair.stop_edge_id],
                            'receiver_course': pair.receiver.course_id, 'donor_course': pair.donor.course_id}
                missing = sorted(required_course_files(pair) - hashes.keys())
                if missing:
                    reports.append({**identity, 'status': 'not_observed', 'missing_sealed_outputs': missing})
                    continue
                try:
                    request = VerifyNativePlatformJoin(
                        run=args.run, station_sign=args.station_sign, receiver=pair.receiver, donor=pair.donor,
                        expected_platform=pair.expected_platform, main_visit_index=pair.main_visit_index,
                        contact_tolerance_m=pair.contact_tolerance_m,
                    )
                    result = self.verify_join(request)
                    native.require(result['native_same_platform_join_verified']
                                   and result['input_sha256'] == args.effective_input_sha256
                                   and result['output_sha256'].items() <= hashes.items()
                                   and result['track_id'] == pair.track_id
                                   and result['stopping_edge'] == identity['stopping_edge'],
                                   'Original physical contact does not match this sealed track and stopping Edge')
                    terminal = downstream_arrival(files, pair, result)
                    reports.append({**identity, 'status': 'verified', 'join': result, 'receiver_downstream_arrival': terminal})
                except (APIError, OSError, ValueError, KeyError, TypeError, IndexError, OverflowError) as exc:
                    reason = exc.details if isinstance(exc, APIError) and exc.details else str(exc)
                    reports.append({**identity, 'status': 'failed', 'reason': str(reason)[:550]})
            return {
                'state': 'read_back', 'native_double_track_join_verified': all(row['status'] == 'verified' for row in reports),
                'station_sign': args.station_sign, 'tracks': reports, 'input_sha256': args.effective_input_sha256,
                'original_output_sha256': {**files.hashes, **{
                    name: digest for row in reports if row['status'] == 'verified'
                    for name, digest in row['join']['output_sha256'].items()
                }},
            }
        except SoftwareAuthorizationError as exc:
            raise APIError(exc.code, str(exc)) from exc
        except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('NATIVE_DOUBLE_TRACK_JOIN_READBACK', 'Could not read the prepared two-track original join trial',
                           str(exc)[:500]) from exc


def tool_definitions(root):
    service = DoubleTrackJoinTools(root)
    return [
        ('opentrack_prepare_native_double_track_join',
         'Build one frozen stock scenario request for four Courses with two separate same-rail joins at one station. '
         'Bind exact directed station Ends, stopping Edges and named tracks. Read only.',
         PrepareDoubleTrackJoin, service.prepare_double),
        ('opentrack_verify_native_double_track_join',
         'Verify both physical joins independently from one prepared original execution. Check both stopping tracks, '
         'paired join messages, contact and receiver continuation through downstream arrival. Read only.',
         VerifyDoubleTrackJoin, service.verify_double),
    ]
