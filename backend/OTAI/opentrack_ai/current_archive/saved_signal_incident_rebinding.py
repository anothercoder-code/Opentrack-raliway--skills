"""Retarget reviewed saved Incident selections during an in-use Signal migration."""

from pathlib import PureWindowsPath

from . import catalogs, path_functions, route_factory, writer
from .graph_references import incoming_counts
from .incident_operations import SCHEMA
from .infrastructure_incidents.core import number_object, number_value, target


_SIGNAL_KINDS = {2, 10, 11}
_MAIN_SIGNAL_FAMILY = {1, 2, 24, 25, 26}
require = route_factory.require


def _records(root, document):
    catalogs.course_items(root)
    require(root.contents[0].value == 17, "Expected the original current CourseFile marker")
    items = catalogs.array(root.contents[1].value)
    require({id(item) for item in items} ==
            {id(item) for item in writer.objects(root) if writer.kind(item) == "OTIncident"},
            "An original Incident is outside the selected CourseFile incident list")
    result = {}
    names = set()
    for incident in items:
        catalogs.shape(incident, "OTIncident", 12, SCHEMA)
        name = catalogs.text(incident.contents[0].value)
        require(name and name not in names, "Expected unambiguous original Incident names")
        names.add(name)
        _, signal_id, kind = incident.contents[5].values
        if kind not in _SIGNAL_KINDS:
            continue
        worksheet = PureWindowsPath(catalogs.text(incident.contents[2].value)).name.casefold()
        if worksheet.removesuffix(".opentrack") != document.casefold():
            continue
        ids = [number_value(item) for item in catalogs.array(incident.contents[20].value)] if kind == 10 else [signal_id]
        require(ids and len(ids) == len(set(ids)) and all(signal >= 0 for signal in ids),
                f"Incident {name!r} has an ambiguous original Signal selection")
        result[name] = (incident, kind, ids)
    return result


def rebind_migration_signal_incidents(project, courses, document, previous_id, reviews):
    if not reviews:
        return courses, []
    root, version = writer.load_next_compatible(courses)
    source = _records(root, document)
    expected = {name: (kind, list(ids)) for name, (_, kind, ids) in source.items()}
    counts = incoming_counts(root)
    baseline = writer.fingerprint(root)
    undo, receipts = [], []
    try:
        for review in reviews:
            name = review["name"]
            require(name in source and all(row["name"] != name for row in receipts),
                    "Review each affected original Signal Incident once")
            incident, kind, ids = source[name]
            require(kind == review["expected_kind"] and ids == review["expected_signal_ids"] and previous_id in ids,
                    f"Incident {name!r} no longer has the reviewed original Signal targets")
            require(counts[id(incident)] == 1, f"Incident {name!r} has unexpected native owners")
            new_id = review["replacement_signal_id"]
            require(new_id not in ids, f"Incident {name!r} would have duplicate or unchanged Signal targets")
            signal = target(project, document, new_id, 2)
            route_factory.layout(signal, "OTSignalModel", 11, route_factory.SIGNAL, graphic=True)
            end = signal.contents[7].value
            require(project.key(end) == (document, review["replacement_end_id"])
                    and (writer.string(signal.contents[13].value) or "") == review["replacement_signal_name"]
                    and signal.contents[8].values[0] in _MAIN_SIGNAL_FAMILY,
                    "Bind an existing main/combined Signal's exact directional End and name")

            revised = [new_id if value == previous_id else value for value in ids]
            if kind == 10:
                cell = incident.contents[20]
                array = cell.value
                values = [number_object(new_id) if value == previous_id else item
                          for value, item in zip(ids, catalogs.array(array), strict=True)]
                replacement = path_functions.array_like(array, values)
                undo.append((cell, "value", array))
                cell.value = replacement
            else:
                cell = incident.contents[5]
                values = list(cell.values)
                undo.append((cell, "values", list(values)))
                values[1] = new_id
                cell.values = values
            expected[name] = kind, revised
            receipts.append({"name": name, "kind": kind, "before_signal_ids": ids,
                             "after_signal_ids": revised, "replacement_end_id": review["replacement_end_id"],
                             "replacement_signal_name": review["replacement_signal_name"]})
        candidate = writer.dump_verified(root, version)
    finally:
        for cell, field, original in reversed(undo):
            setattr(cell, field, original)
    require(writer.fingerprint(root) == baseline, "Signal Incident review affected another original object")
    fresh, _ = writer.load_next_compatible(candidate)
    actual = {name: (kind, ids) for name, (_, kind, ids) in _records(fresh, document).items()}
    require(actual == expected, "Saved Signal Incident targets differ from the approved ordered targets")
    return candidate, receipts
