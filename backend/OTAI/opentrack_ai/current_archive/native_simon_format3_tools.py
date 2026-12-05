"""SHA-bound offline inspection of one SIMON format 3 infrastructure branch."""

from typing import Annotated

from pydantic import Field, StrictStr

from ..errors import APIError
from .bundle_tools import Source
from .infrastructure_ivt import MAX_SOURCE_BYTES
from .native_simon_format3 import preview_simon_format3
from .tools import ArchiveTools, Input, sha


class PreviewSimonFormat3(Input):
    source: Source
    gren: Annotated[
        StrictStr,
        Field(min_length=1, max_length=1017, description='Exact Gren name, required when the source has multiple Grens.'),
    ] | None = None


class NativeSimonFormat3Tools(ArchiveTools):
    def preview(self, args):
        source = self.path(args.source.path)
        raw = self.secure_bytes(source)
        if not 0 < len(raw) <= MAX_SOURCE_BYTES:
            raise APIError('SIMON_FORMAT3_SIZE', 'SIMON source must be nonempty and at most 2 MiB')
        if sha(raw) != args.source.sha256:
            raise APIError('SOURCE_CHANGED', 'SIMON source differs from its requested checksum')
        try:
            result = preview_simon_format3(raw, args.gren)
        except ValueError as exc:
            raise APIError('SIMON_FORMAT3_PREVIEW', str(exc)[:500]) from exc
        if self.secure_bytes(source) != raw:
            raise APIError('SOURCE_CHANGED', 'SIMON source changed during preview')
        return {
            **result,
            'source_path': source.relative_to(self.root).as_posix(),
            'source_bytes': len(raw),
            'source_readback_verified': True,
            'scope': 'SIMON format 3 Windows-1252 infrastructure for the selected Gren',
            'preview_only': True,
            'saved': False,
            'native_application_started': False,
            'native_readback_verified': False,
        }


def tool_definitions(root):
    service = NativeSimonFormat3Tools(root)
    return [
        (
            'opentrack_preview_native_simon_format3',
            'Preview one exact Gren in a SHA-bound SIMON format 3 Windows-1252 source. Returns the Gren names in file '
            'order, source lines, supported grade, curve and directional-speed records, station signs and projected '
            'segment overrides. Reads the source again to verify its bytes. Offline inspection only.',
            PreviewSimonFormat3,
            service.preview,
            True,
            False,
        ),
    ]
