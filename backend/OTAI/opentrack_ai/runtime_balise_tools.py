"""Create a stock OpenTrack specialty Signal or edit an existing Balise."""

import hashlib
import struct
from pathlib import Path
from typing import Annotated, Literal

from pydantic import Field, StrictBool, StrictFloat, StrictInt, StrictStr, model_validator

from .current_archive import path_functions, route_factory, writer
from .current_archive.graph_references import incoming_counts
from .current_archive.native_archive_readback import native_graph_fingerprint
from .current_archive.signal_operating_fields import _indication_records
from .current_archive.signal_saved_parameters import (
    BITS, DEFAULT_BALISE_RELEASE_SPEED_KMH, SPECIALTY_FIELDS, normalized_specialty_value,
)
from .current_archive.tools import Input
from .errors import APIError
from .runtime_throat_tools import NativeArchiveRequest, _archive_path, _publish_native_archive


GraphicID = Annotated[StrictInt, Field(ge=0, le=2147483647)]
SignedInt = Annotated[StrictInt, Field(ge=-2147483648, le=2147483647)]


class CreateNativeSignalAtEnd(NativeArchiveRequest):
    end_id: GraphicID
    related_end_id: GraphicID
    signal_name: str = Field(min_length=1, max_length=120, pattern=r"^[!-~](?:[ -~]*[!-~])?$")


class CreateNativeBalise(CreateNativeSignalAtEnd):
    release_speed_kmh: SignedInt = 0
    release_at_balise_position: StrictBool = False
    distant_signal_balise: StrictBool = True
    control_all_braking_actions: StrictBool = True


class NativeSpecialtySignalParameters(Input):
    reduction_speed_kmh: SignedInt | None = None
    requested_speed_kmh: SignedInt | None = None
    performance_percent: SignedInt | None = None
    wind_speed_kmh: SignedInt | None = None
    resistance_kn: SignedInt | None = None
    coasting_lower_speed_kmh: SignedInt | None = None
    coasting_upper_speed_kmh: SignedInt | None = None
    coasting_delay_s: Annotated[
        StrictFloat, Field(ge=-3.4028234663852886e38, le=3.4028234663852886e38, allow_inf_nan=False)
    ] | None = None
    acceleration_forbidden: StrictBool | None = None


class CreateNativeSpecialtySignal(CreateNativeSignalAtEnd):
    signal_type: Literal[12, 13, 14, 41, 42, 43, 47, 48, 49]
    parameters: NativeSpecialtySignalParameters

    @model_validator(mode="after")
    def exact_type_parameters(self):
        required = {SPECIALTY_FIELDS[self.signal_type]}
        if self.signal_type == 43:
            required.add("acceleration_forbidden")
        if self.signal_type == 49:
            required.update(("coasting_upper_speed_kmh", "coasting_delay_s"))
        supplied = self.parameters.model_dump(exclude_unset=True)
        if supplied.keys() != required or any(value is None for value in supplied.values()):
            raise ValueError(f"Signal type {self.signal_type} requires exactly {', '.join(sorted(required))}")
        return self


class NativeBaliseChanges(Input):
    release_speed_kmh: SignedInt | None = None
    release_at_balise_position: StrictBool | None = None
    distant_signal_balise: StrictBool | None = None
    control_all_braking_actions: StrictBool | None = None

    @model_validator(mode="after")
    def explicit_changes(self):
        if not self.model_fields_set or any(getattr(self, name) is None for name in self.model_fields_set):
            raise ValueError("Supply at least one explicit non-null Balise parameter")
        return self


class EditNativeBalise(NativeArchiveRequest):
    signal_id: GraphicID
    end_id: GraphicID
    related_end_id: GraphicID
    signal_name: StrictStr = Field(max_length=120, pattern=r"^[^\x00-\x1f\x7f]*$")
    changes: NativeBaliseChanges


_BALISE_PARAMETER_BITS = {
    "release_at_balise_position": BITS["balise_release_at_balise_position"],
    "distant_signal_balise": BITS["balise_distant_signal_balise"],
    "control_all_braking_actions": BITS["balise_control_all_braking_actions"],
}
_BALISE_INSPECTOR_FLAG_MASK = sum(_BALISE_PARAMETER_BITS.values()) | BITS["acceleration_forbidden"]


_OPERATION_FIELDS = {
    "end_id", "related_end_id", "signal_name", "release_speed_kmh",
    "release_at_balise_position", "distant_signal_balise", "control_all_braking_actions",
}
_ARCHIVE_ERRORS = (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError)


def _worksheet(raw, args):
    root, _ = writer.load_next_compatible(raw)
    models, by_id = route_factory.document(root)
    end = route_factory.layout(by_id[args.end_id], "OTEndModel", 7, route_factory.END, graphic=True)
    peer = route_factory.layout(by_id[args.related_end_id], "OTEndModel", 7, route_factory.END, graphic=True)
    if (
        end is peer or end.contents[8].value != args.related_end_id or peer.contents[8].value != args.end_id
        or end.contents[13].value is not None or all(end.contents[i].value is None for i in (9, 10))
    ):
        raise ValueError("Expected exact reciprocal ordinary End IDs, connected track and no measuring instrument")
    if end.contents[15].value is not None and route_factory.wrapper(end.contents[15].value, "OTRouteList"):
        raise ValueError("The directional End already originates a saved Route")
    path_functions.guard_counter_references(root, end)
    return root, models, by_id, end


def _expected_payload(args):
    return {
        "end_id": args.end_id,
        "related_end_id": args.related_end_id,
        "signal_name": args.signal_name,
        "signal_type": 7,
        "show_type": 2,
        "release_speed_kmh": args.release_speed_kmh or DEFAULT_BALISE_RELEASE_SPEED_KMH,
        "release_at_balise_position": args.release_at_balise_position,
        "distant_signal_balise": args.distant_signal_balise,
        "control_all_braking_actions": args.control_all_braking_actions,
    }


def _float32_bits(value):
    return struct.unpack("<I", struct.pack("<f", float(value)))[0]


def _specialty_request_parameters(args):
    field = SPECIALTY_FIELDS[args.signal_type]
    parameters = args.parameters.model_dump(exclude_unset=True)
    release = parameters.pop(field)
    return {"release_speed_kmh": release, **parameters}


def _verify_archive(raw, args, live, before_graph, original_ids):
    root, models, by_id, end = _worksheet(raw, args)
    signal_id = live["signal_id"]
    if (
        type(signal_id) is not int or signal_id in original_ids
        or set(by_id) != original_ids | {signal_id}
        or live["graphic_count_before"] != len(original_ids)
        or not max(original_ids) <= live["highest_graphic_id_before"] < 2147483647
        or signal_id != live["highest_graphic_id_before"] + 1
    ):
        raise ValueError("The stock allocator did not add exactly one new graphic identity")
    signal = route_factory.layout(by_id[signal_id], "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
    if end.contents[11].value is not signal or signal.contents[7].value is not end or incoming_counts(root)[id(signal)] != 2:
        raise ValueError("The saved Signal and the End do not have exact reciprocal ownership")
    _, codes = _indication_records(signal.contents[10].value, end)
    flags = signal.contents[9].values[2]
    actual = {
        "end_id": end.contents[0].value,
        "related_end_id": end.contents[8].value,
        "signal_name": writer.string(signal.contents[13].value),
        "signal_type": signal.contents[8].values[0],
        "show_type": signal.contents[9].values[0],
        "release_speed_kmh": signal.contents[9].values[3],
    }
    location = [signal.contents[index].value for index in (2, 3, 4, 5)]
    specialty = isinstance(args, CreateNativeSpecialtySignal)
    if specialty:
        signal_type = args.signal_type
        value_field = SPECIALTY_FIELDS[signal_type]
        desired = args.parameters
        target = {
            "end_id": args.end_id, "related_end_id": args.related_end_id, "signal_name": args.signal_name,
            "signal_type": signal_type, "show_type": 2,
            "release_speed_kmh": normalized_specialty_value(signal_type, value_field, getattr(desired, value_field)),
            "acceleration_forbidden": bool(desired.acceleration_forbidden),
        }
        actual["acceleration_forbidden"] = bool(flags & BITS["acceleration_forbidden"])
        if signal_type == 49:
            target["coasting_upper_speed_kmh"] = normalized_specialty_value(
                signal_type, "coasting_upper_speed_kmh", desired.coasting_upper_speed_kmh,
            )
            requested_delay = _float32_bits(desired.coasting_delay_s)
            target["coasting_delay_f32_bits"] = 0 if requested_delay == 0x80000000 else requested_delay
            actual["coasting_upper_speed_kmh"] = signal.contents[11].value
            actual["coasting_delay_f32_bits"] = _float32_bits(signal.contents[16].value)
    else:
        target = _expected_payload(args)
        actual.update({key: bool(flags & bit) for key, bit in _BALISE_PARAMETER_BITS.items()})
    live_location = live.get("location")
    if not specialty and "location_f32_bits" not in live:
        # Older bridges reported Balise coordinates only as decimal numbers.
        matches_location = location == live_location
    else:
        matches_location = (
            isinstance(live_location, list) and len(live_location) == 4
            and location[2:] == live_location[2:]
            and [_float32_bits(value) for value in location[:2]] == live.get("location_f32_bits")
        )
    if (
        actual != target or any(live.get(key) != value for key, value in actual.items())
        or list(codes) != [0] or live.get("signal_aspect_codes") != [0]
        or not matches_location or location[:2] != [end.contents[index].value for index in (2, 3)]
    ):
        raise ValueError("Stock Signal parameters, placement or indication disagree with the saved archive")
    end.contents[11].value = None
    writer.set_elements(root.contents[2].value, [obj for obj in models if obj is not signal])
    if native_graph_fingerprint(root.contents[2].value) != before_graph:
        raise ValueError("A pre-existing graphic, alias or saved movement changed")
    return {
        ("created_specialty_signal" if specialty else "created_balise"): live,
        "preexisting_graphic_graph_preserved": True,
        ("native_specialty_parameters_verified_from_saved_archive" if specialty
         else "native_balise_parameters_verified_from_saved_archive"): True,
    }


def _create_native_signal(root: Path, args: CreateNativeBalise | CreateNativeSpecialtySignal):
    specialty = isinstance(args, CreateNativeSpecialtySignal)
    error_prefix = "NATIVE_SPECIALTY_SIGNAL" if specialty else "NATIVE_BALISE"
    try:
        source = _archive_path(args.seed_archive).read_bytes()
        if hashlib.sha256(source).hexdigest() != args.seed_sha256:
            raise ValueError("The source archive differs from the specified SHA-256")
        source_doc, models, by_id, end = _worksheet(source, args)
        if end.contents[11].value is not None:
            raise ValueError("The selected direction already has a Signal")
        for model in models:
            if writer.kind(model) == "OTSignalModel":
                route_factory.layout(model, "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
                existing_name = writer.string(model.contents[13].value) or ""
                if existing_name.casefold() == args.signal_name.casefold():
                    raise ValueError("An existing Signal already uses that name")
        original_ids = set(by_id)
        before_graph = native_graph_fingerprint(source_doc.contents[2].value)
    except _ARCHIVE_ERRORS as exc:
        raise APIError(f"{error_prefix}_SOURCE_REJECTED", "Could not bind the exact unused Signal slot.",
                       str(exc)[:500]) from exc

    def mutate(_bridge, client, handle):
        request = args.model_dump(include=_OPERATION_FIELDS)
        request["doc_handle"] = handle
        if specialty:
            request.update(action="create_specialty", signal_type=args.signal_type, **_specialty_request_parameters(args))
        return client.call("create_native_balise", request)

    def readback(path, live):
        try:
            return _verify_archive(path.read_bytes(), args, live, before_graph, original_ids)
        except _ARCHIVE_ERRORS as exc:
            raise APIError(f"{error_prefix}_READBACK_REJECTED",
                           "The original save did not match the audited Signal.", str(exc)[:500]) from exc

    return _publish_native_archive(root, args, mutate, readback, open_without_images=False)


def create_native_balise(root: Path, args: CreateNativeBalise):
    return _create_native_signal(root, args)


def _existing_balise(raw, args):
    root, _, by_id, end = _worksheet(raw, args)
    signal = route_factory.layout(by_id[args.signal_id], "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
    if (end.contents[11].value is not signal or signal.contents[7].value is not end
            or incoming_counts(root)[id(signal)] != 2 or signal.contents[8].values[0] != 7
            or (writer.string(signal.contents[13].value) or "") != args.signal_name):
        raise ValueError("Expected the exact existing type-7 Balise and reciprocal End association")
    flags, release = signal.contents[9].values[2:4]
    _, codes = _indication_records(signal.contents[10].value, end)
    state = {"release_speed_kmh": release, **{name: bool(flags & bit)
                                            for name, bit in _BALISE_PARAMETER_BITS.items()}}
    return root.contents[2].value, signal, state, list(codes)


def edit_native_balise(root: Path, args: EditNativeBalise):
    try:
        source = _archive_path(args.seed_archive).read_bytes()
        if hashlib.sha256(source).hexdigest() != args.seed_sha256:
            raise ValueError("The source archive differs from the specified SHA-256")
        graphics, signal, before, indications = _existing_balise(source, args)
        before_graph = native_graph_fingerprint(graphics)
        show_type = signal.contents[9].values[0]
        before_flags = signal.contents[9].values[2]
        acceleration_before = bool(before_flags & BITS["acceleration_forbidden"])
        requested = {**before, **args.changes.model_dump(exclude_unset=True)}
        expected = {**requested, "release_speed_kmh":
                    requested["release_speed_kmh"] or DEFAULT_BALISE_RELEASE_SPEED_KMH}
        if expected == before and not acceleration_before:
            raise ValueError("The original Inspector settings already match the requested effective values")
    except _ARCHIVE_ERRORS as exc:
        raise APIError("NATIVE_BALISE_EDIT_SOURCE_REJECTED", "Could not bind the exact existing Balise.",
                       str(exc)[:500]) from exc

    identity = {
        "signal_id": args.signal_id, "end_id": args.end_id, "related_end_id": args.related_end_id,
        "signal_name": args.signal_name, "signal_type": 7, "show_type": show_type,
    }

    def mutate(_bridge, client, handle):
        return client.call("create_native_balise", {
            "action": "edit_existing", "doc_handle": handle, "before": before, "after": requested,
            "expected_acceleration_forbidden": acceleration_before,
            **{name: value for name, value in identity.items() if name != "signal_type"},
        })

    def readback(path, live):
        try:
            after_graph, edited, actual, actual_indications = _existing_balise(path.read_bytes(), args)
            if (actual != expected or actual_indications != indications
                    or edited.contents[9].values[0] != show_type
                    or edited.contents[9].values[2] & BITS["acceleration_forbidden"]
                    or live != {**identity, "before": before, "after": actual,
                                "acceleration_forbidden_before": acceleration_before,
                                "acceleration_forbidden_after": False,
                                "signal_aspect_codes": actual_indications}):
                raise ValueError("Original model and independently decoded Balise settings differ")
            fields = edited.contents[9].values
            fields[2] = (fields[2] & ~_BALISE_INSPECTOR_FLAG_MASK) | (before_flags & _BALISE_INSPECTOR_FLAG_MASK)
            fields[3] = before["release_speed_kmh"]
            if native_graph_fingerprint(after_graph) != before_graph:
                raise ValueError("The original save changed graphic, movement or ownership data beyond the reviewed Balise fields")
        except _ARCHIVE_ERRORS as exc:
            raise APIError("NATIVE_BALISE_EDIT_READBACK_REJECTED", "The original edit failed independent archive comparison.",
                           str(exc)[:500]) from exc
        return {
            "edited_balise": live,
            "default_release_speed_applied": requested["release_speed_kmh"] == 0,
            "historical_acceleration_forbidden_cleared": acceleration_before,
            "other_graphic_and_movement_data_preserved": True,
            "native_balise_parameters_verified_from_saved_archive": True,
        }

    return _publish_native_archive(root, args, mutate, readback, open_without_images=False)


def tool_definitions(root: Path):
    return [(
        "opentrack_create_native_balise",
        "Explicitly launch authorized stock OpenTrack to create an original Balise at a SHA-bound vacant directional End. Save to a fresh archive and reconcile the native Balise record, reciprocal End, and preexisting graphics. Requires allow_native_launch=true.",
        CreateNativeBalise,
        lambda args: create_native_balise(root, args),
        False,
        False,
    ), (
        "opentrack_create_native_specialty_signal",
        "Create a reduction, requested-speed, performance, wind, resistance or coasting Signal "
        "in authorized original OpenTrack at a SHA-bound vacant End. Save and independently read its exact "
        "type-specific parameters, directional ownership and preserved graph.",
        CreateNativeSpecialtySignal,
        lambda args: _create_native_signal(root, args),
        False,
        False,
    ), (
        "opentrack_edit_native_balise",
        "Use authorized stock OpenTrack to edit an existing Balise's release speed or three Balise switches. "
        "Bind the exact directional End, signal ID and source SHA, then cold-verify the fresh candidate.",
        EditNativeBalise,
        lambda args: edit_native_balise(root, args),
        False,
        False,
    )]

