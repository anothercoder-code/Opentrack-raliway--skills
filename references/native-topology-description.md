# Original topology descriptions

Use the local tool schema to select sources by path and SHA-256. Both commands
preview the file name, digest and count by default. On Windows x64 with NTFS,
set `preview_only: false` and provide a fresh `target_directory` to save and
read the file back. The exported UTF-8 text follows the original
`OT_topo_text` record layout and identifies OpenTrack Skill as its producer.

## Worksheet

Use `opentrack_export_native_worksheet_description` with one current
`.opentrack` in `worksheet`. The `.desc` lists model IDs and types in
worksheet archive order, Safety Element members, Edge endpoints, paired
vertices and external connectors. The export receipt lists any unfamiliar
graphic classes separately.

## Routes, Paths and Itineraries

Use `opentrack_export_native_movement_descriptions` with the source
`project_run` and all its `documents` keyed by exact filename stem. Use
`dest_catalog` to check the bound `.dest` against the saved worksheet
Itineraries. Select `itineraries`, `paths` and/or `routes` in `sections`.
The file suffix follows the original section order, for example
`.IR.desc` and `.IPR.desc`.

The export uses the existing saved movement graph, including continued
Routes and finite ordered Itineraries. `detailed_routes` includes reservation
and release values. `detailed_itinerary_profiles` adds kilometre positions,
directional grades, radii, speeds and signal labels. Speed columns follow
the run's TrainType order. Supply the bound `station_catalog` to show
station names alongside codes in the track profile.

These commands export descriptions for inspection and comparison. To move
editable objects between projects, use the applicable native archive
import or infrastructure exchange commands. Format coverage was validated
against the installed exporter logic and saved projects. The original
application's text export dialog remains to be compared.

## Transrapid format 7

Use `opentrack_export_native_transrapid_format7` with the saved worksheet that
owns the Itinerary, its SHA-256, the exact `itinerary` name and a fresh `.txt`
`target_path`. The command runs authorized OpenTrack with
`allow_native_launch=true` and independently reads the 13-column file to check
positions, directional vertices, track profiles and the presence of signal fields.

For a continued Itinerary, specify the additional worksheets in
`companion_worksheets` as `{path, sha256}` entries. Use local absolute worksheet
paths from the owner's directory and supply the six SHA-bound `catalogs`
for `courses`, `depot`, `dest`, `stations`, `timetable` and `trains`. The original
opens isolated copies, resolves the saved Route continuations, and checks each
directional End and physical Edge against the archived Itinerary before export.
The receipt reports the worksheets, verified movement and resulting text hash.

In Reading, the original exported `I:chain:forward` through EA, RDG and WB.
Both fresh sessions produced the same nine positions along eight Edges, with
two Connector transitions and a final position of 4,225 m. [Cross-worksheet receipt](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/transrapid-cross-worksheets-110-ogcyzcwi/receipt.json)

Reimporting all nine positions from the same unmodified export created one
continuous line on an isolated worksheet. Original save and reopen retained
eight track segments, the directional names and the EA, RDG and WB station
bindings. [Round-trip receipt](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/transrapid-cross-round-trip-110-w7pyzest/receipt.json)
