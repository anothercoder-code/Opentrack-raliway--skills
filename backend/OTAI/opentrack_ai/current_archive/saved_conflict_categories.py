"""Read and edit the stock conflict category array in a saved TrainList."""

from typing import Annotated, Literal

from pydantic import Field, StrictInt, StrictStr

from ..errors import APIError
from . import catalogs, route_factory, writer
from .bundle_tools import Source
from .graph_references import incoming_counts
from .next_tools import NextFunctions, Save
from .operation_tools import SignedI32
from .saved_rich_labels import encode_native_color, native_color
from .tools import Input, sha


class InspectSavedConflictCategories(Input):
    source: Source


class ConflictCategoryIdentity(Input):
    name: Annotated[StrictStr, Field(min_length=1)]
    category_type: SignedI32


class MoveConflictCategory(ConflictCategoryIdentity):
    action: Literal['move_up', 'move_down']


class SetConflictCategoryColor(ConflictCategoryIdentity):
    action: Literal['set_color']
    rgb: Annotated[list[Annotated[StrictInt, Field(ge=0, le=255)]], Field(min_length=3, max_length=3)]


ConflictCategoryEdit = Annotated[MoveConflictCategory | SetConflictCategoryColor, Field(discriminator='action')]


class EditSavedConflictCategories(Save, InspectSavedConflictCategories):
    operations: Annotated[list[ConflictCategoryEdit], Field(min_length=1, max_length=128)]


def _identity(row):
    return catalogs.text(row.contents[1].value), row.contents[0].values[2]


def _conflict_array(root):
    catalogs.shape(root, 'OTTrainList', 3, ['i', '@', '@', '@'])
    route_factory.require(root.contents[0].value == 17, 'Expected current OpenTrack TrainList version marker 17')
    catalogs.array(root.contents[1].value)
    catalogs.array(root.contents[3].value)
    array = root.contents[2].value
    rows = catalogs.array(array)
    keys = set()
    for row in rows:
        catalogs.shape(row, 'OTConflictCategory', 0, ['iii', '@', '@'])
        route_factory.require(row.contents[0].values[1] in (0, 1)
                              and writer.kind(row.contents[2].value) == 'NSColor',
                              'Expected the original conflict use flag and color')
        key = _identity(row)
        route_factory.require(key[0] and key not in keys, 'Empty or duplicate conflict category identity')
        keys.add(key)
    return array, rows


def _rows(rows):
    result = []
    for index, row in enumerate(rows):
        name, category_type = _identity(row)
        result.append({'index': index, 'name': name, 'category_type': category_type,
                       'enabled': bool(row.contents[0].values[1]), 'color': native_color(row.contents[2].value)})
    return result


def _verify_candidate(data, expected_sha, expected_rows):
    root, _ = writer.load_next_compatible(data)
    route_factory.require(writer.fingerprint(root) == expected_sha and _rows(_conflict_array(root)[1]) == expected_rows,
                          'Saved TrainList differs from the reviewed conflict categories or protected fields')


def edit_conflict_categories(data, operations):
    root, version = writer.load_next_compatible(data)
    array, original = _conflict_array(root)
    counts = incoming_counts(root)
    route_factory.require(writer.kind(array) == 'NSMutableArray' and counts[id(array)] == 1
                          and all(counts[id(row)] == 1 for row in original),
                          'Conflict categories must have one original mutable owner array')
    lookup = {_identity(row): row for row in original}
    before = _rows(original)
    baseline = writer.fingerprint(root)
    saved_contents = list(array.contents)
    edited = list(original)
    colors = {}
    results = []
    try:
        for operation in operations:
            key = operation.name, operation.category_type
            row = lookup.get(key)
            route_factory.require(row is not None, 'Select an exact saved conflict category name and type')
            index = target = edited.index(row)
            result = {'action': operation.action, 'name': operation.name, 'category_type': operation.category_type,
                      'before_index': index}
            if isinstance(operation, MoveConflictCategory):
                delta = -1 if operation.action == 'move_up' else 1
                target = min(max(index + delta, 0), len(edited) - 1)
                edited[index], edited[target] = edited[target], edited[index]
                result['changed'] = target != index
            else:
                previous = native_color(row.contents[2].value)
                wanted = {'rgb': operation.rgb, 'alpha': 1.0}
                if previous != wanted:
                    colors.setdefault(key, row.contents[2].value)
                    row.contents[2].value = encode_native_color(operation.rgb)
                result.update(before_color=previous, after_color=wanted, changed=previous != wanted)
            result['after_index'] = target
            results.append(result)
        if edited != original:
            writer.set_elements(array, edited)
        expected_rows = _rows(edited)
        expected_sha = writer.fingerprint(root)
        output = data if expected_sha == baseline else writer.dump_verified(root, version)
    finally:
        array.contents[:] = saved_contents
        for key, color in colors.items():
            lookup[key].contents[2].value = color
    route_factory.require(writer.fingerprint(root) == baseline, 'Edit affected the original TrainList outside the reviewed fields')
    _verify_candidate(output, expected_sha, expected_rows)
    return output, expected_sha, {
        'before': before, 'after': expected_rows, 'operations': results, 'entire_archive_readback_verified': True,
        'no_changes': output == data, 'original_reopen_resorts_by_category_rank': True,
    }


class SavedConflictCategoriesTools(NextFunctions):
    def _checked_source(self, spec):
        entry = self.checked(spec)
        if entry[0].suffix.casefold() != '.trains':
            raise APIError('CONFLICT_CATEGORY_SOURCE', 'Select a saved original .trains archive')
        return entry

    def _recheck(self, path, source):
        if self.secure_bytes(path) != source:
            raise APIError('SOURCE_CHANGED', 'The TrainList changed during conflict category review')

    def inspect(self, args):
        path, data, root, _ = self._checked_source(args.source)
        try:
            rows = _rows(_conflict_array(root)[1])
        except (ValueError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('CONFLICT_CATEGORY_ARCHIVE', str(exc)[:500]) from exc
        self._recheck(path, data)
        return {'source': args.source.model_dump(), 'categories': rows, 'original_reopen_resorts_by_category_rank': True,
                'saved': False, 'native_application_started': False}

    def edit(self, args):
        path, data, _, _ = self._checked_source(args.source)
        if args.target_path is not None and self.path(args.target_path).suffix.casefold() != '.trains':
            raise APIError('CONFLICT_CATEGORY_TARGET', 'Use a fresh .trains output')
        try:
            output, expected_sha, report = edit_conflict_categories(data, args.operations)
        except (ValueError, TypeError, IndexError, OverflowError) as exc:
            raise APIError('CONFLICT_CATEGORY_ARCHIVE', str(exc)[:500]) from exc
        self._recheck(path, data)
        result = {
            'source': args.source.model_dump(), 'preview_only': args.preview_only, 'saved': False,
            'output_sha256': sha(output), 'native_application_started': False, 'change_report': report,
        }
        if args.preview_only or report['no_changes']:
            return result
        if len(output) > 20 * 1024 * 1024:
            raise APIError('ARCHIVE_SIZE', 'Generated TrainList exceeds 20 MiB')

        def verify(blob):
            _verify_candidate(blob, expected_sha, report['after'])

        return self.save_copy(path, data, output, result, args.target_path, validate_output=verify)


def tool_definitions(root):
    service = SavedConflictCategoriesTools(root)
    return [
        ('opentrack_inspect_saved_conflict_categories',
         'Read original saved .trains Conflict Categories in their native order, including type, use and color.',
         InspectSavedConflictCategories, service.inspect),
        ('opentrack_edit_saved_conflict_categories',
         'Review adjacent stock Conflict Category moves and opaque calibrated RGB changes in .trains. '
         'Save a fresh archive with whole-graph cold readback. The original loader sorts records by fixed category rank.',
         EditSavedConflictCategories, service.edit, False, False),
    ]
