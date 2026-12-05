"""SHA-bound offline preview of Transrapid format 7 infrastructure."""

from typing import Annotated

from pydantic import Field, StrictInt

from ..errors import APIError
from .bundle_tools import Source
from .native_transrapid_format7 import MAX_ROWS, MAX_SOURCE_BYTES, inspect_transrapid_format7
from .tools import ArchiveTools, Input, sha


SourceLine = Annotated[StrictInt, Field(ge=1, le=MAX_SOURCE_BYTES)]


class PreviewTransrapidFormat7(Input):
    source: Source
    selected_source_lines: Annotated[
        list[SourceLine],
        Field(min_length=2, max_length=MAX_ROWS, description='Original file line numbers, including comments and blanks.'),
    ] | None = None


class NativeTransrapidFormat7Tools(ArchiveTools):
    def preview(self, args):
        source = self.path(args.source.path)
        raw = self.secure_bytes(source)
        if not 0 < len(raw) <= MAX_SOURCE_BYTES:
            raise APIError('TRANSRAPID_FORMAT7_SIZE', 'Transrapid source must be nonempty and at most 2 MiB')
        if sha(raw) != args.source.sha256:
            raise APIError('SOURCE_CHANGED', 'Transrapid source differs from its requested checksum')
        try:
            result = inspect_transrapid_format7(raw, selected_source_lines=args.selected_source_lines)
        except ValueError as exc:
            raise APIError('TRANSRAPID_FORMAT7_PREVIEW', str(exc)[:500]) from exc
        if self.secure_bytes(source) != raw:
            raise APIError('SOURCE_CHANGED', 'Transrapid source changed during preview')
        return {
            **result,
            'source_path': source.relative_to(self.root).as_posix(),
            'source_bytes': len(raw),
            'source_readback_verified': True,
            'scope': 'Offline Transrapid format 7 source fields and projected native Create spans',
            'preview_only': True,
            'saved': False,
            'native_application_started': False,
            'native_readback_verified': False,
        }


def tool_definitions(root):
    service = NativeTransrapidFormat7Tools(root)
    return [
        (
            'opentrack_preview_native_transrapid_format7',
            'Preview a SHA-bound 13-column Transrapid format 7 TSV in the reviewed Windows-1252 encoding. '
            'Returns original line identities, source span fields and the projected native Create span values. '
            'Optional source line selection retains file order. Offline inspection only.',
            PreviewTransrapidFormat7,
            service.preview,
            True,
            False,
        ),
    ]
