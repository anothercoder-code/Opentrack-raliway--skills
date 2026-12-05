"""Original Timetable Sync on an exact saved Course and Timetable catalog pair."""

from collections import defaultdict
from typing import Annotated

from pydantic import Field, StrictStr, model_validator

from ..errors import APIError
from . import catalogs, course_factories, writer
from .bundle_tools import Source
from .native_connections import text
from .next_tools import Save
from .operating_candidate_publication import save_candidate
from .operating_plan_edit import UNBOUND, dictionary_replace, need
from .tools import ArchiveTools, sha


TimetableKey = Annotated[StrictStr, Field(min_length=3, max_length=512)]


class SyncSavedTimetable(Save):
    courses: Source
    timetable: Source
    expected_removed_keys: Annotated[list[TimetableKey], Field(max_length=100000)] | None = None

    @model_validator(mode='after')
    def require_reviewed_selection(self):
        if not self.preview_only and self.expected_removed_keys is None:
            raise ValueError('Saving requires the exact removed_keys from the preview')
        if self.expected_removed_keys is not None and len(set(self.expected_removed_keys)) != len(self.expected_removed_keys):
            raise ValueError('Reviewed Timetable keys must be unique')
        return self


def sync_timetable(course_root, timetable_root, expected_removed_keys):
    course_ids = {text(row, 0) for row in catalogs.course_items(course_root)}
    rows = course_factories.timetable(timetable_root)
    orphans = defaultdict(list)
    for key, row in rows.items():
        cid = text(row, 1)
        if cid not in course_ids:
            orphans[cid].append((key, row.contents[3].value))

    removed, retained_unmatched = set(), []
    for cid, members in orphans.items():
        # Stock deleteCourseID: gets maxIndex from the #0 row. It does not
        # reconstruct malformed indexes or traverse inbound references.
        first = rows.get(f'{cid}#0')
        maximum = first.contents[4].value if first is not None else -1
        removed.update(key for key, index in members if 0 <= index <= maximum)
        retained_unmatched.extend(key for key, index in members if not 0 <= index <= maximum)

    removed_keys = sorted(removed)
    need(expected_removed_keys is None or sorted(expected_removed_keys) == removed_keys,
         'Reviewed removal keys differ from the original Sync selection')
    remaining = [(key, row) for key, row in rows.items() if key not in removed]
    removed_visits = {(text(rows[key], 1), text(rows[key], 5)) for key in removed}
    remaining_visits = {(text(row, 1), text(row, 5)) for _, row in remaining}
    removed_visits -= remaining_visits
    dangling_intervals, dangling_connections, unclassified_connections = [], [], []
    if removed_visits:
        for key, row in remaining:
            station, reference = text(row, 5), text(row, 2)
            if reference not in UNBOUND and (reference, station) in removed_visits:
                dangling_intervals.append({'key': key, 'reference_course_id': reference, 'station_sign': station})
            for index, item in enumerate(catalogs.array(row.contents[9].value)):
                # Connection versions 0–3 use the recorded source Station
                # for both ends. Versions 4–6 encode the target separately.
                target_slot = 6 if writer.kind(item) == 'OTConnection' and item.clazz.version >= 4 else 2
                if (writer.kind(item) != 'OTConnection' or item.clazz.version not in range(7)
                        or len(item.contents) <= target_slot
                        or any(item.contents[slot].encodings != [b'@'] for slot in (1, target_slot))):
                    unclassified_connections.append({'key': key, 'connection_index': index})
                    continue
                target_course, target_station = text(item, 1), text(item, target_slot) or station
                if (target_course, target_station) in removed_visits:
                    dangling_connections.append({'key': key, 'connection_index': index,
                                                 'target_course_id': target_course, 'target_station_sign': target_station})
    dictionary_replace(timetable_root, remaining)
    return {
        'before_row_count': len(rows),
        'after_row_count': len(remaining),
        'expired_course_ids': sorted(orphans),
        'removed_keys': removed_keys,
        'unmatched_keys_retained_by_original_index_rule': sorted(retained_unmatched),
        'remaining_interval_references_to_removed_visits': dangling_intervals,
        'remaining_connections_to_removed_visits': dangling_connections,
        'unclassified_retained_connections': unclassified_connections,
    }


class TimetableSyncTools(ArchiveTools):
    def sync(self, args):
        courses = self.path(args.courses.path)
        timetable = self.path(args.timetable.path)
        if courses.suffix.casefold() != '.courses' or timetable.suffix.casefold() != '.timetable':
            raise APIError('TIMETABLE_SYNC_SOURCE', 'Use the exact original .courses and .timetable pair')
        course_bytes = self.secure_bytes(courses)
        timetable_bytes = self.secure_bytes(timetable)
        if sha(course_bytes) != args.courses.sha256 or sha(timetable_bytes) != args.timetable.sha256:
            raise APIError('SOURCE_CHANGED', 'Course or Timetable catalog differs from its supplied SHA')
        try:
            course_root, _ = writer.load_next_compatible(course_bytes)
            table, stream = writer.load_next_compatible(timetable_bytes)
            before_keys = tuple(course_factories.timetable(table))
            receipt = sync_timetable(course_root, table, args.expected_removed_keys)
            removed = set(receipt['removed_keys'])
            output = writer.dump_verified(table, stream) if removed else timetable_bytes
            fresh, _ = writer.load_next_compatible(output)
            need(tuple(course_factories.timetable(fresh)) == tuple(key for key in before_keys if key not in removed)
                 and writer.fingerprint(fresh) == writer.fingerprint(table),
                 'Original Sync candidate table members or surviving object graph differ on cold reload')
        except (ValueError, TypeError, IndexError, AttributeError, OverflowError) as exc:
            raise APIError('TIMETABLE_SYNC_INVALID', str(exc)[:700]) from exc
        for path, raw in ((courses, course_bytes), (timetable, timetable_bytes)):
            if self.secure_bytes(path) != raw:
                raise APIError('SOURCE_CHANGED', 'Course or Timetable changed during Sync preview')
        result = {
            'preview_only': args.preview_only, 'saved': False, 'no_changes': not removed,
            'course_sha256': args.courses.sha256, 'source_sha256': args.timetable.sha256,
            'output_sha256': sha(output), 'output_bytes': len(output),
            'fresh_archive_reload_verified': True, 'native_execution': False, **receipt,
        }
        if not removed:
            return result
        return save_candidate(self, args, timetable, timetable_bytes, output, result,
                              extension='.timetable', dependencies={courses: course_bytes})


def tool_definitions(root):
    service = TimetableSyncTools(root)
    return [('opentrack_sync_saved_timetable',
             'Preview or apply the original Timetable Sync selector to two exact native catalogs. '
             'Delete only saved rows for missing Course IDs within their original row-zero bounds. '
             'Preserve remaining objects and publish a fresh .timetable candidate.',
             SyncSavedTimetable, service.sync, False, False)]
