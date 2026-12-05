"""Bind original live timetable adjustment to a frozen job and cold-read its result."""

from .current_archive import catalogs, course_factories, writer
from .current_archive.native_archive_readback import native_graph_fingerprint
from .native_execution import STOCK_EXE_SHA, child_path, digest, read_bounded, read_json, require

ARCHIVE_LIMIT = 64 * 1024 * 1024
OUTPUT_NAME = 'output/AdjustedPlanned.timetable'


def _rows(raw):
    root, _ = writer.load_next_compatible(raw)
    return course_factories.timetable(root)


def _clocks(row, arrival, departure, arrival_day, departure_day):
    days = row.contents[15].values
    return {
        'arrival': catalogs.text(row.contents[arrival].value),
        'departure': catalogs.text(row.contents[departure].value),
        'arrival_day_offset': days[arrival_day],
        'departure_day_offset': days[departure_day],
    }


def _other_fields(row):
    # Ignore planned and actual clock/day slots. The original run populates
    # actuals in the live bank and the adjustment changes only planned clocks.
    normalized = course_factories.clone(row)
    normalized.contents[15].values[:] = [0, 0, 0, 0]
    for slot in (6, 7, 13, 14):
        normalized.contents[slot].values[0] = None
    return native_graph_fingerprint(normalized)


def adjust_after_gui_run(client, project, evidence, selection, pid):
    relocation = read_json(child_path(evidence, 'relocation.json'))
    member = relocation['catalog_paths']['timetable']
    source = child_path(project, member)
    raw = read_bounded(source, ARCHIVE_LIMIT)
    source_sha = relocation['effective_input_sha256'][member]
    require(digest(raw) == source_sha, 'The original input timetable changed before adjustment')
    before = _rows(raw)
    course = selection.get('course_id')
    requested_rows = [key for key, row in before.items()
                      if course is None or catalogs.text(row.contents[1].value) == course]
    require(requested_rows, 'No frozen timetable rows match the actual-to-planned request')
    target = child_path(project, OUTPUT_NAME)
    require(not target.exists(), 'The adjusted timetable target already exists')
    native = client.adjust_actual_timetable(target, source_sha, course_id=course)
    require(native['source_timetable_sha256'] == source_sha and native['course_id'] == course and
            native['rows'] == len(before) and native['selected_rows'] == len(requested_rows) and
            0 < native['valid_actual_rows'] <= len(requested_rows),
            'Original timetable adjustment receipt did not match the frozen selection')
    saved = read_bounded(target, ARCHIVE_LIMIT)
    require(digest(saved) == native['target_sha256'] and read_bounded(source, ARCHIVE_LIMIT) == raw,
            'The original output or untouched frozen input changed')
    after = _rows(saved)
    require(after.keys() == before.keys(), 'Original adjustment changed the set of timetable rows')
    changes = []
    for key, old in before.items():
        revised = after[key]
        require(_other_fields(old) == _other_fields(revised),
                f'Original adjustment altered an unrelated field at {key}')
        old_plan = _clocks(old, 6, 7, 0, 1)
        new_plan = _clocks(revised, 6, 7, 0, 1)
        if old_plan != new_plan:
            changes.append({'row_key': key, 'before': old_plan, 'after': new_plan,
                            'saved_native_actual': _clocks(revised, 13, 14, 2, 3)})
    return {
        'requested': selection, 'original_process_id': pid, 'executable_sha256': STOCK_EXE_SHA,
        'native': native, 'target_relative_to_project': OUTPUT_NAME,
        'changed_planned_row_count': len(changes), 'changed_planned_rows': changes,
        'independent_archive_readback': True,
    }
