"""Unit tests for native Course itinerary search archive verification."""
from copy import deepcopy
import unittest

from opentrack_ai.current_archive import catalogs, writer
from opentrack_ai.current_archive.zero_generation import native_signal_routes as native
from opentrack_ai.native_execution import digest
from opentrack_ai.runtime_course_itinerary_tools import _verify_result


def build_course_archive(bindings, *, share_tokens=False, compact_floats=False):
    courses = []
    _, groups = catalogs.LAYOUTS['OTCourse']
    token_cache = {}
    for course_id, names in bindings.items():
        slots = [[{'@': None, 'f': 0.0, 'i': 0}[code] for code in group] for group in groups]
        slots[0] = [native.string(course_id)]
        slots[2] = [native.arr(native.string(name) for name in names)]
        course = native.obj([('OTCourse', 11), ('NSObject', 0)], list(zip(groups, slots)))
        if share_tokens:
            for group in course.contents:
                key = b''.join(group.encodings)
                group._token = token_cache.setdefault(key, writer.SharedString(key))
        courses.append(course)
    root = native.obj([('OTCourseList', 3), ('OTMutableArray', 0), ('NSObject', 0)], [
        ('i', [17]), ('@', [native.arr()]), ('@', [native.arr()]), ('@', [native.arr()]), ('@', [native.arr(courses)]),
    ])
    raw = writer.dump_verified(root)
    if compact_floats:
        raw = raw.replace(b'\x83\x00\x00\x00\x00', b'\x00')
    return raw


class RuntimeCourseItineraryVerificationTest(unittest.TestCase):
    def test_accepts_rearchived_shared_tokens_and_compact_floats(self):
        before_raw = build_course_archive({'C1': ['IT-OLD'], 'C2': ['IT-OTHER']}, share_tokens=False)
        after_raw = build_course_archive(
            {'C1': ['IT-OLD', 'IT-NEW-A', 'IT-NEW-B'], 'C2': ['IT-OTHER']},
            share_tokens=True, compact_floats=True,
        )
        proof = {
            'target_sha256': digest(after_raw),
            'native_itineraries': 4,
            'courses': [{
                'course_id': 'C1',
                'timetable_visit_count': 2,
                'old_itineraries': ['IT-OLD'],
                'new_itineraries': ['IT-NEW-A', 'IT-NEW-B'],
            }],
        }
        _verify_result(
            before_raw, after_raw, proof,
            allowed={'IT-OLD', 'IT-NEW-A', 'IT-NEW-B', 'IT-OTHER'},
            selected=['C1'], visit_counts={'C1': 2},
        )

    def test_rejects_mutation_outside_selected_itinerary_arrays(self):
        before_raw = build_course_archive({'C1': ['IT-OLD'], 'C2': ['IT-OTHER']})
        after_root, _ = writer.load_next_compatible(before_raw)
        rows = {catalogs.text(row.contents[0].value): row for row in catalogs.course_items(after_root)}
        rows['C2'].contents[1].values[0] = 1.5
        after_raw = writer.dump_verified(after_root)
        proof = {
            'target_sha256': digest(after_raw),
            'native_itineraries': 2,
            'courses': [{
                'course_id': 'C1',
                'timetable_visit_count': 2,
                'old_itineraries': ['IT-OLD'],
                'new_itineraries': [],
            }],
        }
        with self.assertRaisesRegex(ValueError, 'altered fields outside'):
            _verify_result(
                before_raw, after_raw, proof,
                allowed={'IT-OLD', 'IT-OTHER'},
                selected=['C1'], visit_counts={'C1': 2},
            )

    def test_rejects_reordered_itineraries(self):
        before_raw = build_course_archive({'C1': ['IT-OLD']})
        after_raw = build_course_archive({'C1': ['IT-NEW', 'IT-OLD']})
        proof = {
            'target_sha256': digest(after_raw),
            'native_itineraries': 2,
            'courses': [{
                'course_id': 'C1',
                'timetable_visit_count': 2,
                'old_itineraries': ['IT-OLD'],
                'new_itineraries': ['IT-NEW'],
            }],
        }
        with self.assertRaisesRegex(ValueError, 'ordering or entries'):
            _verify_result(
                before_raw, after_raw, proof,
                allowed={'IT-OLD', 'IT-NEW'},
                selected=['C1'], visit_counts={'C1': 2},
            )


if __name__ == '__main__':
    unittest.main()
