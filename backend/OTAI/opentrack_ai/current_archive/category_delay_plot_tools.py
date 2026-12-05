"""Export a selected TrainCategory's original two-axis OT distribution plot."""
import math
from typing import Annotated, Literal

from pydantic import Field, StrictStr

from ..errors import APIError
from . import category_dwell, named_distributions, writer
from .bundle_tools import Source
from .next_tools import Save
from .tools import ArchiveTools, sha


class ExportCategoryInitialDelay(Save):
    source: Source
    category: Annotated[StrictStr, Field(min_length=1, max_length=200, pattern=r"^[ -~]+$")]
    axes: Literal['time_by_cumulative_percent', 'percent_by_time']


def _plot_rows(intervals, axes):
    points = []
    cumulative = 0.0
    for row in intervals:
        lower, upper, percent = row.contents[0].values
        if not all(math.isfinite(value) for value in (lower, upper, percent)):
            raise ValueError('An interval includes a non-finite value')
        if axes == 'time_by_cumulative_percent':
            # Stock rounds the sum to float32 before printing the right point.
            right = named_distributions.float32(cumulative + percent)
            points.extend(((cumulative, upper), (right, upper)))
            cumulative = right
        else:
            points.extend(((lower, percent), (upper, percent)))
    return points


def _plot_text(category, axes, points):
    legends = ('[%]', '[s]') if axes == 'time_by_cumulative_percent' else ('[s]', '[%]')
    lines = [
        '//',
        '// Exported by OpenTrack Skill from saved TrainCategory data',
        f'// Initial Delay ofTrain Category: {category}',
        '//',
        '// Type    : OT_Plot',
        '// Desc.   : OT_distributioninterval',
        f'// x-Legend: {legends[0]}',
        f'// y-Legend: {legends[1]}',
        '//',
    ]
    lines.extend(f'{x:.6f}\t{y:.6f}' for x, y in points)
    return ('\r\n'.join(lines) + '\r\n').encode('ascii')


class CategoryDelayPlotTools(ArchiveTools):
    def export(self, args):
        source = self.path(args.source.path)
        if source.suffix.casefold() != '.trains':
            raise APIError('TRAIN_CATEGORY_SOURCE', 'Use the bound native .trains archive')
        raw = self.secure_bytes(source)
        if sha(raw) != args.source.sha256:
            raise APIError('SOURCE_CHANGED', 'Train catalog differs from its bound SHA-256')
        try:
            catalog, _ = writer.load_next_compatible(raw)
            category = category_dwell.select(catalog, args.category)
            _, intervals = named_distributions.interval_array(category.contents[10].value)
            if len(intervals) > 10000:
                raise ValueError('At most 10000 original delay intervals per plot')
            points = _plot_rows(intervals, args.axes)
            output = _plot_text(args.category, args.axes, points)
        except (ValueError, LookupError, AttributeError, TypeError, OverflowError) as exc:
            raise APIError('TRAIN_CATEGORY_DELAY_PLOT', str(exc)[:400]) from exc
        if self.secure_bytes(source) != raw:
            raise APIError('SOURCE_CHANGED', 'Train catalog changed while producing the plot')
        result = {
            'source_sha256': args.source.sha256, 'category': args.category, 'axes': args.axes,
            'intervals': len(intervals), 'points': len(points), 'output_sha256': sha(output),
            'preview_only': args.preview_only, 'saved': False, 'native_application_started': False,
        }
        if args.preview_only:
            return {**result, 'first_points': points[:10]}
        return self.save_copy(source, raw, output, result, args.target_path,
                              validate_output=lambda saved: named_distributions.require(
                                  saved == output, 'Saved delay plot differs from the intended bytes'))


def tool_definitions(root):
    return [
        ('opentrack_export_category_initial_delay_plot',
         'Publish original-format OT_distributioninterval series from the selected native TrainCategory bank.',
         ExportCategoryInitialDelay, CategoryDelayPlotTools(root).export, False, False),
    ]
