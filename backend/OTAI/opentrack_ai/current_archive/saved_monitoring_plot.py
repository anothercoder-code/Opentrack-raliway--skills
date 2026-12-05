"""Publish editable Plot data bound to a single original run and worksheet monitor."""

from pathlib import Path, PurePosixPath
from typing import Literal

from pydantic import model_validator

from ..errors import APIError
from . import catalogs, native_monitoring, native_monitoring_formats, writer
from .bundle_tools import Source
from .graph_references import incoming_counts
from .multi_document.core import need
from .native_run_evaluation import bound_run, decode, read_member, read_receipts
from .next_tools import Ordinal, Save
from .occupation_plot_files import make_occupation_series, saved_points
from .plot_point_files import PointData, read_point_data
from .runfile_parameters import time_seconds
from .saved_plot_tools import (
    CreatePlot, PlotFrame, create_plot_archive, describe, edit_series_archive, load_worksheet, plot_fields,
)
from .tools import PathText, sha
from .zero_generation.native_signal_routes import arr
from .zero_generation.topology import flt


class MonitoringPlot(Save):
    source: Source
    frame: PlotFrame | None = None
    plot_id: Ordinal | None = None
    evidence_directory: PathText
    output: Source
    document_member: PathText
    monitor_id: Ordinal
    measure: Literal['instrument_events', 'passage_speed', 'train_count', 'switch_operations',
                     'signal_stop_count', 'signal_stop_time', 'power']
    run_number: Ordinal | None = None
    scenario_number: int | None = None

    @model_validator(mode='after')
    def exact_target_and_scope(self):
        if (self.frame is None) == (self.plot_id is None):
            raise ValueError('Choose a new Plot frame or one existing Plot ID')
        if (self.run_number is None) != (self.scenario_number is None):
            raise ValueError('Specify both the instrument run and scenario')
        if self.measure == 'power' and self.run_number is not None:
            raise ValueError('The native power output is one run series')
        return self


def secured_native_context(api, args, output_path, dependencies):
    evidence_path = api.path(args.evidence_directory)
    need(evidence_path.resolve(strict=True) == evidence_path and evidence_path.is_dir(),
         'Use the non-redirected original run evidence directory')

    def capture(path):
        data = api.secure_bytes(path)
        need(path not in dependencies or dependencies[path] == data, 'A bound run member changed')
        dependencies[path] = data
        return data

    evidence = read_receipts(evidence_path, secure_bytes=capture)
    need(evidence.get('outcome') == 'exited' and evidence.get('exit_code') == 0,
         'Use the receipts for a completed original process')
    output_directory = output_path.parent
    started, names, output_hashes, proof, frozen = bound_run(evidence, output_directory, api.secure_bytes)
    need(proof and proof['archive_hashes_verified'] and proof['executable_matches'] and frozen,
         'Require the frozen original executable and worksheet bindings')
    need(Path(frozen['paths']['OutputPath']).resolve(strict=True) == output_directory,
         'Output directory differs from the frozen run')
    need(output_path.name in names and output_hashes.get(output_path.name, args.output.sha256) == args.output.sha256,
         'Selected output is not part of this run or its SHA differs')
    output = read_member(output_directory, output_path.name, started=started, secure_bytes=capture)
    need(sha(output) == args.output.sha256, 'Original monitoring output SHA differs')
    members = [Path(doc).relative_to(frozen['project_root']).as_posix() for doc in frozen['topology_documents']]
    need(args.document_member in members, 'Select a worksheet actually loaded by this run')
    members = members if args.measure == 'power' else [args.document_member]
    hashes = evidence['input_sha256']
    run_path = evidence.get('run_file') or next(name for name in hashes if name.lower().endswith('.run'))
    documents = {}
    for name in dict.fromkeys([run_path, *members]):
        blob = read_member(evidence_path / 'inputs', name, nested=True, secure_bytes=capture)
        need(sha(blob) == hashes[name], 'Frozen monitor or run bytes changed')
        if name != run_path:
            documents[name] = native_monitoring.models(writer.load_next_compatible(blob)[0])[1]
    return output, documents, frozen


def output_binding(args, documents, filename):
    models = documents[args.document_member]
    if args.measure == 'power':
        supply = native_monitoring.model(models, args.monitor_id, 'OTPowerSupplyModel')
        native_monitoring.supply_shape(supply)
        label = writer.string(supply.contents[7].value)
        owners = set()
        for member, items in documents.items():
            for ident, item in items.items():
                if writer.kind(item) != 'OTPowerSupplyModel':
                    continue
                native_monitoring.supply_shape(item)
                title = writer.string(item.contents[7].value)
                if (native_monitoring.supply_code(item) in native_monitoring.POWER_SYSTEM_CODES
                        and title and f"OT_{title.replace(' ', '_')}.Pt" == filename):
                    owners.add((member, ident))
        need(label and owners == {(args.document_member, args.monitor_id)},
             'Power output filename must identify exactly the selected original district')
        return label
    instrument = native_monitoring.model(models, args.monitor_id, 'OTMeasuringModel')
    native_monitoring.instrument_shape(instrument)
    label = writer.string(instrument.contents[11].value)
    owner = f'{PurePosixPath(args.document_member).stem}_{args.monitor_id}'
    full_name = f'{label}_{owner}' if label else owner
    need(filename == f"OT_Ins_{full_name.replace(' ', '_')}.ins",
         'Instrument output filename does not match the original worksheet, ID and instrument name')
    return label or full_name


def numeric_series(name, points, units):
    need(0 < len(points) <= 100000, 'The selected measure requires 1–100,000 points')
    data = tuple((flt(x, 'Original time'), flt(y, 'Monitoring value')) for x, y in points)
    need(all(left[0] <= right[0] for left, right in zip(data, data[1:])), 'Monitoring rows must be chronological')
    return PointData(name, (1, 0), ('Time', units), None, None, (data,))


def instrument_events(filename, rows):
    points = []
    for row in rows:
        if row['kind'] == 'switch_operations':
            code, course = 8, 'SW'
        else:
            code = {1: 5, 2: 6}.get(row['direction_code'])
            need(code is not None, 'Unknown stock instrument direction code')
            course = row['course_id']
        points.append((flt(row['time_s'], 'Original instrument clock'), code, course))
    need(0 < len(points) <= 100000, 'The original instrument plot requires 1–100,000 timed events')
    series = make_occupation_series(PurePosixPath(filename).stem, points, 42, 1)
    receipt = {'resource': filename, 'point_count': len(points), 'native_plot_type': 42,
               'time_bounds_s': list(series.contents[2].values)}
    return series, tuple(points), receipt


def monitoring_series(args, text, filename, label, frozen):
    if args.measure == 'power':
        power = native_monitoring_formats.power_supply(text)
        need(power['name'] == label, 'Original power header does not match the selected district')
        data = read_point_data(text.encode('utf-8'), filename)
        need(len(data.columns) == 1 and data.axes == (1, 0) and data.captions == ('Time', '[kW]')
             and 0 < len(data.columns[0]) <= 100000, 'Expected one original time versus power series in kW')
        return data, None
    observed = native_monitoring_formats.instruments(text)
    rows = observed['records']
    run_keys = {(row['run'], row['scenario']) for row in rows}
    if args.run_number is None:
        need(len(run_keys) <= 1, 'Choose one instrument run and scenario from this native output')
    else:
        chosen = (args.run_number, args.scenario_number)
        need(chosen in run_keys, 'The requested run and scenario have no instrument records')
        rows = [row for row in rows if (row['run'], row['scenario']) == chosen]
    if args.measure == 'instrument_events':
        return None, instrument_events(filename, rows)
    passages = [row for row in rows if row['kind'] == 'train_record']
    if args.measure == 'passage_speed':
        points, units = [(row['time_s'], row['speed_kmh']) for row in passages], '[km/h]'
    elif args.measure == 'train_count':
        points, units = [(row['time_s'], index) for index, row in enumerate(passages, 1)], '[Tr.]'
    elif args.measure == 'switch_operations':
        points = [(row['time_s'], row['switch_operations']) for row in rows if row['kind'] == 'switch_operations']
        units = '[1]'
    else:
        summaries = observed['signal_stop_summaries']
        need(len(summaries) == 1 and len(run_keys) <= 1, 'Require one run and one native signal-stop summary')
        clock, day = frozen['stop_clock'], frozen['stop_day_offset'] or '0'
        need(isinstance(clock, str), 'Native signal-stop summary requires the frozen run end clock')
        end = time_seconds(clock.encode('ascii'), day.encode('ascii'))
        attribute = 'signal_stops' if args.measure == 'signal_stop_count' else 'signal_stop_time_s'
        points = [(end, summaries[0][attribute])]
        units = '[1]' if args.measure == 'signal_stop_count' else '[s]'
    return numeric_series(f'{PurePosixPath(filename).stem} {args.measure}', points, units), None


def append_events(raw, plot_id, record):
    root, stream, models = load_worksheet(raw)
    model = models.get(plot_id)
    need(model is not None, 'No matching Plot graphic ID')
    fields = plot_fields(model)
    need(fields['axis_types'].values == [1, 0], 'Instrument events require a time X axis')
    slot = fields['occupation_series']
    previous = slot.value
    counts = incoming_counts(root)
    need(counts[id(model)] == 1 and (previous is None or counts[id(previous)] == 1
         and writer.kind(previous) == 'NSMutableArray'), 'Instrument events require an owned Plot and occupation list')
    series, points, receipt = record
    available = [] if previous is None else catalogs.array(previous)
    name = writer.string(series.contents[1].value)
    need(all(writer.string(row.contents[1].value) != name for row in available),
         'This instrument already exists in the selected Plot')
    before = writer.fingerprint(root)
    slot.value = arr([*available, series])
    result = writer.dump_verified(root, stream)
    cold, _, plots = load_worksheet(result)
    saved = plots[plot_id]
    saved_slot = plot_fields(saved)['occupation_series']
    saved_rows = list(catalogs.array(saved_slot.value))
    need(saved_points(saved_rows.pop()) == points, 'Instrument events differ after fresh reload')
    after = describe(saved)
    if previous is None:
        saved_slot.value = None
    else:
        writer.set_elements(saved_slot.value, saved_rows)
    need(writer.fingerprint(cold) == before, 'A worksheet field outside the new instrument series changed')
    return result, {'plot': after, 'operations': [receipt], 'fresh_archive_reload_verified': True,
                    'original_object_graph_preserved_outside_edits': True}


def publish_monitoring_plot(api, args):
    source, raw = api.source(args.source)
    output_path = api.path(args.output.path)
    dependencies = {source: raw}
    try:
        output, documents, frozen = secured_native_context(api, args, output_path, dependencies)
        label = output_binding(args, documents, output_path.name)
        lines, events = monitoring_series(args, decode(output), output_path.name, label, frozen)
        if args.frame is not None:
            creation = CreatePlot(source=args.source, frame=args.frame, preview_only=args.preview_only,
                                  target_path=args.target_path)
            contents, receipt = create_plot_archive(
                raw, creation, {}, datasets=(lines,) if lines else (), occupation_records=(events,) if events else (),
            )
        elif events:
            contents, receipt = append_events(raw, args.plot_id, events)
        else:
            _, _, models = load_worksheet(raw)
            target = models.get(args.plot_id)
            need(target is not None, 'No matching Plot graphic ID')
            index = len(catalogs.array(plot_fields(target)['series'].value))
            operation = {'action': 'insert_external_series', 'index': index, 'source': args.output.model_dump()}
            contents, receipt = edit_series_archive(
                raw, args.plot_id, [operation], 'preserve', {}, {args.output.path: lines}, fit_empty=True,
            )
    except (ValueError, TypeError, KeyError, IndexError, AttributeError, OSError, OverflowError) as exc:
        raise APIError('NATIVE_MONITORING_PLOT_INVALID', str(exc)[:500]) from exc
    receipt.update(monitor={'worksheet_member': args.document_member, 'graphic_id': args.monitor_id,
                            'name': label, 'measure': args.measure, 'output_file': output_path.name,
                            'output_sha256': args.output.sha256, 'run_evidence': args.evidence_directory})
    del dependencies[source]
    return api.publish(args, source, raw, contents, receipt, dependencies)

