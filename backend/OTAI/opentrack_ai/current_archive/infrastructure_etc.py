"""Read-only diagnostics for the statically identified stock ETC format 4 table."""

from collections import Counter
from decimal import Decimal, localcontext
import re

from pydantic import Field, StrictInt

from ..errors import APIError
from .bundle_tools import Source
from .tools import ArchiveTools, Input, sha


MAX_TABLE_BYTES = 8 * 1024 * 1024
MAX_ROWS = 10000
DECIMAL = re.compile(r"-?[0-9]+(?:[.,][0-9]+)?")
FIELDS = (
    "kilometre", "distance_km", "gradient", "radius", "tunnel_type",
    "speed_1_up_kmh", "speed_2_up_kmh", "speed_1_down_kmh", "speed_2_down_kmh",
    "vertex_attribute", "signal_name", "vertex_name", "station_name", "line_name", "track_name",
)


class InspectEtcFormat4(Input):
    source: Source
    offset: StrictInt = Field(default=0, ge=0, le=MAX_ROWS)
    limit: StrictInt = Field(default=30, ge=1, le=100)


def _number(token):
    if len(token) > 31 or DECIMAL.fullmatch(token) is None:
        return None
    return Decimal(token.replace(",", "."))


def scan_etc_table(data):
    if not data or len(data) > MAX_TABLE_BYTES:
        raise ValueError("Select an ETC text candidate within the 8 MiB read scope")
    text = data.decode("cp1252")
    # Preserve exactly one tab per source field before showing aligned rows.
    source_lines = text.replace("\r\n", "\n").split("\n")
    if len(source_lines) > MAX_ROWS + 1:
        raise ValueError("The reviewed inspector accepts at most 10,000 physical lines")
    candidates = []
    ignored = Counter()
    issues = Counter()
    for line_number, raw_line in enumerate(source_lines, 1):
        if len(raw_line) > 1022 or any(ord(ch) < 32 and ch != "\t" or ch == "\x7f" for ch in raw_line):
            raise ValueError(f"Line {line_number} is outside the reviewed printable native text limits")
        line = raw_line.lstrip(" \t")
        if not line:
            if line_number < len(source_lines):
                ignored["blank"] += 1
            continue
        if raw_line.startswith("//"):
            ignored["comment"] += 1
            continue
        cells = line.split("\t")
        if cells[0][0] not in "-0123456789":
            ignored["non_record_first_cell"] += 1
            continue
        if len(cells) > len(FIELDS):
            issues["extra_fields"] += 1
        position = _number(cells[0])
        distance = _number(cells[1]) if len(cells) > 1 else None
        if position is None:
            issues["unrecognized_kilometre"] += 1
        if distance is None:
            issues["missing_or_unrecognized_distance"] += 1
        if "\t" in raw_line[:len(raw_line) - len(line)]:
            issues["leading_tab_trimmed_by_stock_reader"] += 1
        cells += [""] * max(0, len(FIELDS) - len(cells))
        candidates.append((distance, {
            "source_line": line_number,
            "fields": dict(zip(FIELDS, cells)),
            "kilometre_in_reviewed_decimal_subset": str(position) if position is not None else None,
            "distance_km_in_reviewed_decimal_subset": str(distance) if distance is not None else None,
        }))

    if not candidates:
        raise ValueError("No row met the original format-4 leading-position heuristic")

    return candidates, ignored, issues


def inspect_etc_table(data, *, offset=0, limit=30):
    candidates, ignored, issues = scan_etc_table(data)
    ranked = None
    complete_distances = all(distance is not None for distance, _ in candidates)
    if complete_distances and len(candidates) > 1:
        ordered = sorted(candidates, key=lambda item: float(item[0]))
        if len({float(distance) for distance, _ in ordered}) != len(ordered):
            issues["duplicate_distance_at_binary64_precision"] += 1
        elif not issues:
            ranked = ordered
    if ranked is not None:
        for rank, (distance, row) in enumerate(ranked):
            row["distance_order"] = rank + 1
            if rank > 0:
                with localcontext() as decimal_context:
                    decimal_context.prec = 64
                    row["nominal_length_from_previous_m"] = str((distance - ranked[rank - 1][0]) * 1000)
    return {
        "source_format": "stock_format_4_shape_inspection",
        "columns": list(FIELDS),
        "candidate_rows": len(candidates),
        "ignored_lines": dict(ignored),
        "review_issues": dict(issues),
        "nominal_distance_order_available": ranked is not None,
        "vendor_sample_provenance_verified": False,
        "original_import_executed": False,
        "rows": [row for _, row in candidates[offset:offset + limit]],
    }


class EtcFormat4Tools(ArchiveTools):
    def inspect(self, args):
        path = self.path(args.source.path)
        raw = self.secure_bytes(path)
        digest = sha(raw)
        if digest != args.source.sha256:
            raise APIError("SOURCE_CHANGED", "ETC candidate differs from its expected SHA-256.")
        try:
            inspected = inspect_etc_table(raw, offset=args.offset, limit=args.limit)
        except (ValueError, OverflowError) as exc:
            raise APIError("ETC_FORMAT4_INSPECTION_REJECTED",
                           "Could not inspect this file within the reviewed ETC text scope.", str(exc)[:500]) from exc
        return {**inspected, "source_sha256": digest, "source_modified": False}


def tool_definitions(root):
    service = EtcFormat4Tools(root)
    return [(
        "opentrack_inspect_native_etc_format4",
        "Inspect the static stock ETC format-4 row shape and distance order in a SHA-bound text candidate. Does not import a worksheet.",
        InspectEtcFormat4, service.inspect,
    )]
