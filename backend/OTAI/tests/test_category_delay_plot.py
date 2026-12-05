import pytest

from opentrack_ai.current_archive import category_dwell, named_distributions, writer
from opentrack_ai.current_archive.category_delay_plot_tools import CategoryDelayPlotTools, ExportCategoryInitialDelay
from opentrack_ai.current_archive.tools import sha
from opentrack_ai.current_archive.zero_generation.native_signal_routes import obj

from test_native_rolling_stock_import import stock


@pytest.mark.parametrize(('axes', 'legends', 'points'), [
    ('time_by_cumulative_percent', ('[%]', '[s]'), [
        '0.000000\t7.250000', '12.300000\t7.250000',
        '12.300000\t24.500000', '50.000000\t24.500000',
        '50.000000\t28.250000', '50.000000\t28.250000',
        '50.000000\t66.875000', '100.000000\t66.875000',
    ]),
    ('percent_by_time', ('[s]', '[%]'), [
        '2.500000\t12.300000', '7.250000\t12.300000',
        '9.125000\t37.700001', '24.500000\t37.700001',
        '24.500000\t0.000000', '28.250000\t0.000000',
        '35.000000\t50.000000', '66.875000\t50.000000',
    ]),
])
def test_export_category_initial_delay_matches_native_float32_points(tmp_path, axes, legends, points):
    _, catalog = stock(120)
    category = category_dwell.select(catalog, 'Category')
    table, _ = named_distributions.interval_array(category.contents[10].value)
    intervals = [(2.5, 7.25, 12.3), (9.125, 24.5, 37.7), (24.5, 28.25, 0), (35, 66.875, 50)]
    writer.set_elements(table, [obj([('OTDelayInterval', 0), ('NSObject', 0)], [('fff', values)])
                                for values in intervals])
    raw = writer.dump_verified(catalog)
    source = tmp_path / 'OTAI/workspaces/curves/input.trains'
    source.parent.mkdir(parents=True)
    source.write_bytes(raw)
    output = source.with_suffix('.txt')
    result = CategoryDelayPlotTools(tmp_path).export(ExportCategoryInitialDelay(
        source={'path': source.relative_to(tmp_path).as_posix(), 'sha256': sha(raw)},
        category='Category',
        axes=axes,
        preview_only=False,
        target_path=output.relative_to(tmp_path).as_posix(),
    ))
    lines = output.read_text(encoding='ascii').splitlines()
    assert f'// x-Legend: {legends[0]}' in lines
    assert f'// y-Legend: {legends[1]}' in lines
    assert [line for line in lines if not line.startswith('//')] == points
    assert result['intervals'] == 4 and result['points'] == 8
    assert source.read_bytes() == raw
