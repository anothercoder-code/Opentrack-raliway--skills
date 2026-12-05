"""Public original-train calculation and formation-curve exports."""
from math import isfinite
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory
from threading import Event, Timer
from typing import Annotated

from pydantic import Field, StrictBool, field_validator

from .current_archive import catalogs, train_factory
from .current_archive.bundle_tools import Source
from .current_archive.formation_operations import trailer
from .current_archive.next_tools import NextFunctions
from .current_archive.plot_point_files import read_point_data
from .current_archive.tools import Input, PathText
from .current_archive.zero_generation.topology import flt
from .errors import APIError
from .license_authorization import plain_path, require_authorization
from .runtime_throat_tools import _load_bridge


Speed = Annotated[float, Field(ge=0, le=1000, allow_inf_nan=False)]
_CALCULATOR_TIMEOUT_S = 20.0
_FORCE_ROW = re.compile(r"-?[0-9]{1,39}\.[0-9]{3}\t-?[0-9]{1,39}\.[0-9]{3}")
_CURVE_EXPORTS = (
    ("OT_Zv", "Tractive Effort/Speed"),
    ("OT_Rv", "Rolling Resistance/Speed"),
)


class NativeTrainCatalogRequest(Input):
    train_catalog: Source
    depot_catalog: Source
    train_name: Annotated[str, Field(min_length=1, max_length=200)]
    allow_native_launch: StrictBool

    @field_validator("train_name")
    @classmethod
    def exact_native_name(cls, value):
        return train_factory.name(value)

    @field_validator("allow_native_launch")
    @classmethod
    def explicit_launch(cls, value):
        if not value:
            raise ValueError("allow_native_launch must be true to invoke the original calculator")
        return value


class NativeTrainBrakingRequest(NativeTrainCatalogRequest):
    start_speed_kmh: Speed
    target_speed_kmh: Speed


class NativeFormationCurveRequest(NativeTrainCatalogRequest):
    target_directory: PathText


def _frozen_catalog_pair(archive: NextFunctions, args: NativeTrainCatalogRequest):
    train_path, train_bytes, train_root, _ = archive.checked(args.train_catalog)
    depot_path, depot_bytes, depot_root, _ = archive.checked(args.depot_catalog)
    if train_path.suffix.lower() != ".trains" or depot_path.suffix.lower() != ".depot":
        raise APIError("NATIVE_BRAKING_CATALOGS", "Use an original .trains file and its matching .depot.")
    try:
        trains = {catalogs.text(row.contents[0].value): row for row in catalogs.train_items(train_root)}
        depot = {catalogs.text(row.contents[1].value) for row in catalogs.engine_items(depot_root)}
        if args.train_name not in trains:
            raise ValueError("The requested exact train name is absent from the TrainList")
        train = trains[args.train_name]
        engines = catalogs.bound_engine_names(train)
        missing = sorted(set(engines) - depot)
        if missing:
            raise ValueError("The Depot is missing bound engines: " + ", ".join(missing))
        trailers = catalogs.array(train.contents[2].values[2])
        if not 1 <= len(engines) + len(trailers) <= 1024:
            raise ValueError("The original train must have one to 1024 formation vehicles")
        for vehicle in trailers:
            trailer(vehicle)
        train_factory.wrapper(train.contents[2].values[0])
    except (ValueError, TypeError, IndexError) as exc:
        raise APIError("NATIVE_BRAKING_CATALOGS", "The catalog pair does not bind the requested train and vehicles.",
                       str(exc)[:400]) from exc
    return {train_path: train_bytes, depot_path: depot_bytes}


def _read_native_train_action(session, action):
    timed_out = Event()

    def interrupt_calculator():
        timed_out.set()
        session.interrupt_owned_child()

    def timeout_error():
        return APIError("NATIVE_CALCULATOR_TIMEOUT", "The owned original calculator exceeded 20 seconds.")

    with session as client:
        timer = Timer(_CALCULATOR_TIMEOUT_S, interrupt_calculator)
        timer.daemon = True
        timer.start()
        try:
            result = action(client)
        except (OSError, RuntimeError) as exc:
            if timed_out.is_set():
                raise timeout_error() from exc
            raise
        finally:
            timer.cancel()
            timer.join()

    if timed_out.is_set():
        raise timeout_error()
    return result


def _invoke_native_train_action(root, args, inputs, action):
    train_bytes, depot_bytes = inputs.values()
    bridge_root = Path(__file__).resolve().parents[3] / "native-runtime-bridge"
    launcher = bridge_root / "out" / "ot-runtime-bridge.exe"
    stock = root / "OpenTrack.app" / "OpenTrack.exe"
    if not all(path.is_file() and plain_path(path) for path in (launcher, launcher.with_suffix(".dll"), stock)):
        raise APIError("NATIVE_BRIDGE_UNAVAILABLE", "Build the local bridge and configure the stock OpenTrack installation.")
    workspace = root / "OTAI" / "workspaces"
    if not workspace.is_dir() or not plain_path(workspace):
        raise APIError("PATH_POLICY_REJECTED", "Use a local non-redirected OTAI/workspaces directory.")

    bridge = _load_bridge(bridge_root / "python")
    try:
        with TemporaryDirectory(prefix="ot-braking-", dir=workspace) as temporary:
            staged_train = Path(temporary) / "calculator.trains"
            staged_depot = Path(temporary) / "calculator.depot"
            for path, data in ((staged_train, train_bytes), (staged_depot, depot_bytes)):
                with path.open("xb") as stream:
                    stream.write(data)
            return _read_native_train_action(
                bridge.RuntimeBridgeSession(launcher, stock, data_root=root),
                lambda client: action(
                    client, staged_train, staged_depot, train_sha256=args.train_catalog.sha256,
                    depot_sha256=args.depot_catalog.sha256, train_name=args.train_name,
                ),
            )
    except bridge.BridgeError as exc:
        raise APIError(exc.code, str(exc)) from exc
    except OSError as exc:
        raise APIError("NATIVE_CALCULATOR_IO", "Could not stage or invoke the original Trains controller.",
                       str(exc)[:400]) from exc


def _authorized_archive(root):
    if sys.platform != "win32":
        raise APIError("NATIVE_BRIDGE_UNAVAILABLE", "Original Trains operations require the stock Windows build.")
    require_authorization(root)
    return NextFunctions(root)


def _train_identity(args):
    return {
        "train_name": args.train_name,
        "train_sha256": args.train_catalog.sha256,
        "depot_sha256": args.depot_catalog.sha256,
    }


def calculate_native_train_braking(root: Path, args: NativeTrainBrakingRequest):
    archive = _authorized_archive(root)

    def calculate(client, train, depot, **identity):
        return client.calculate_train_braking(
            train, depot, **identity,
            start_speed_kmh=args.start_speed_kmh, target_speed_kmh=args.target_speed_kmh,
        )

    result = _invoke_native_train_action(root, args, _frozen_catalog_pair(archive, args), calculate)
    expected = {**_train_identity(args), "native_calculator": "OTTrainController.goPressed:"}
    numeric = ("max_speed_kmh", "effective_start_speed_kmh", "effective_target_speed_kmh", "distance_m", "time_s")
    cells = ("distance_cell_text", "time_cell_text")
    if (
        any(result.get(key) != value for key, value in expected.items())
        or any(type(result.get(key)) not in (float, int) or not isfinite(result[key]) or result[key] < 0
               for key in numeric)
        or any(not isinstance(result.get(key), str) or not result[key] for key in cells)
    ):
        raise APIError("NATIVE_CALCULATOR_OUTPUT_INVALID", "The bridge did not return both original result cells for the exact catalog pair.")
    return {
        **result,
        "requested_start_speed_kmh": args.start_speed_kmh,
        "requested_target_speed_kmh": args.target_speed_kmh,
        "native_calculator_executed": True,
        "simulation_started": False,
    }


def _curve_plot_members(result, args):
    maximum = result.get("max_speed_kmh")
    rows = result.get("points")
    formula = result.get("resistance_formula")
    if (
        any(result.get(key) != value for key, value in _train_identity(args).items())
        or type(maximum) not in (float, int) or not isfinite(maximum) or not 0 <= maximum <= 2000
        or not isinstance(rows, list) or len(rows) != int(maximum) + 1
        or any(not isinstance(row, str) or _FORCE_ROW.fullmatch(row) is None for row in rows)
        or not isinstance(formula, str) or len(formula) > 600
    ):
        raise APIError("NATIVE_TRAIN_CURVES_INVALID", "The original callback did not supply both exact force curves.")

    def comment(value):
        return " ".join(value.splitlines()).encode("ascii", "backslashreplace").decode("ascii")

    force_columns = tuple(zip(*(row.split("\t") for row in rows), strict=True))
    members = {}
    expected_points = {}
    for (descriptor, title), column in zip(_CURVE_EXPORTS, force_columns, strict=True):
        name = f"{descriptor}.txt"
        lines = [
            "//",
            f"// File: {name}",
            "// Point values calculated by stock OpenTrack; files published by OpenTrack Skill.",
            f"// {title} of Train: {comment(args.train_name)}",
            f"// Resistance Formula: {comment(formula)}",
            "//",
            "// Type    : OT_Plot",
            f"// Desc.   : {descriptor}",
            "// x-Legend: [km/h]",
            "// y-Legend: [kN]",
            "//",
        ]
        lines.extend(f"{index}.0\t{force}" for index, force in enumerate(column))
        members[name] = ("\r\n".join(lines) + "\r\n").encode("ascii")
        try:
            expected_points[name] = tuple(
                (float(index), flt(float(force), "Original force at this speed"))
                for index, force in enumerate(column)
            )
        except ValueError as exc:
            raise APIError("NATIVE_TRAIN_CURVES_INVALID", "A native force exceeds the Plot numeric range.") from exc
    return members, expected_points


def export_native_train_curves(root: Path, args: NativeFormationCurveRequest):
    from .current_archive.windows_publish import publish_project

    archive = _authorized_archive(root)
    target = archive.path(args.target_directory)
    if not plain_path(target) or not target.parent.is_dir():
        raise APIError("PATH_POLICY_REJECTED", "Use a fresh target in an existing non-redirected directory.")
    if target.exists():
        raise APIError("TARGET_EXISTS", "The target directory already exists; nothing was overwritten.")
    inputs = _frozen_catalog_pair(archive, args)

    def extract(client, train, depot, **identity):
        return client.export_train_curves(train, depot, **identity)

    result = _invoke_native_train_action(root, args, inputs, extract)
    members, expected_points = _curve_plot_members(result, args)

    def recheck():
        for path, before in inputs.items():
            if archive.secure_bytes(path) != before:
                raise APIError("SOURCE_CHANGED", "A source catalog changed during formation-curve export.")

    def validate_bundle(actual):
        if actual != members:
            raise APIError("NATIVE_TRAIN_CURVES_INVALID", "Staged or committed Plot files differ from their bound outputs.")
        for name, blob in actual.items():
            parsed = read_point_data(blob, name)
            if (
                parsed.description != Path(name).stem
                or parsed.axes != (0, 0) or parsed.captions != ("[km/h]", "[kN]")
                or parsed.columns != (expected_points[name],)
            ):
                raise APIError("NATIVE_TRAIN_CURVES_INVALID", "The original-format Plot readback differs.", name)

    publication = publish_project(
        archive.root, target, members, recheck=recheck, validate_bundle=validate_bundle,
        empty_directories=(),
    )
    return {
        **publication,
        **_train_identity(args),
        "max_speed_kmh": result["max_speed_kmh"],
        "point_count_per_curve": len(result["points"]),
        "sample_interval_kmh": 1,
        "resistance_formula": result["resistance_formula"],
        "native_point_methods": ["tractiveEffort_kN_forSpeed_kmh:", "rollingResistanceForSpeed_N:"],
        "plot_files": {name: str((target / name).relative_to(archive.root)) for name in members},
        "simulation_started": False,
    }


def tool_definitions(root: Path):
    return [(
        "opentrack_calculate_native_train_braking",
        "Run stock Trains > Calculate for one exact named train and SHA-bound .trains/.depot pair. "
        "Return original braking distance/time cells and effective speeds. Starts one owned OpenTrack "
        "process with allow_native_launch=true. Does not start a simulation or publish an archive.",
        NativeTrainBrakingRequest,
        lambda args: calculate_native_train_braking(root, args),
        False,
        False,
    ), (
        "opentrack_export_native_train_curves",
        "Export the exact named formation's original tractive-effort and rolling-resistance curves as two "
        "OT_Plot files in a fresh directory. Starts one owned OpenTrack process with allow_native_launch=true.",
        NativeFormationCurveRequest,
        lambda args: export_native_train_curves(root, args),
        False,
        False,
    )]
