# Advanced AI toolbox coverage and remaining gaps

## Purpose and acceptance model

OpenTrack remains the simulation solver. This Skill is the AI-facing toolbox
and orchestration contract. Its current acceptance model is:

1. **AI toolbox coverage** asks whether each required task family has real
   registered tools, semantic capabilities and prerequisites.
2. **AI orchestration reachability** asks whether the agent can select and
   compose those tools in dependency order, stop on failure, publish only
   reviewed boundaries and preserve evidence levels.

The historical 176-item inventory and 89 bounded archive-function records are
source evidence for finding omissions. They are not the current release
denominator and do not require one dedicated solver per original method.

## Current profile and capability snapshot

| Item | Current count |
|---|---:|
| `ai` profile entrypoints | 119 |
| `generation` profile tools | 256 |
| `all` profile tools | 383 |
| `simulation-evidence` profile tools | 5 |
| semantic capabilities | 27 |
| reviewed publication writers | 148 |
| reviewed publication readers | 82 |
| blocked legacy geometry/editor tools | 8 |
| historical requirement inventory | 176 |
| bounded archive-function records | 89 (65 write, 24 read) |
| capability implementation tools | 323 |
| direct AI capability tools | 99 |
| bridge-reachable reviewed writers | 148 |
| low-level writers hidden from `ai` | 147 |
| runtime-bridge allowlisted ops covered by `ai` tools | 120 / 120 (+ lamp capture) |

The `ai` profile exposes planning, inspection, reality-station and bound-run
validation, operation/route preparation, outcome aggregation, multi-step
preview/execution orchestration (`opentrack_preview_railway_plan` and
`opentrack_execute_railway_plan` with `step_inputs`) and
`opentrack_publish_railway_plan`. Detail-level writers stay hidden behind the
reviewed writer allowlist, while `opentrack_get_railway_capabilities` exposes their
live Pydantic input schemas on demand via `include_tool_schemas=true`. The
single-action bridge executes one action from a hash-bound compiled plan with
one writer named by that action, and the orchestrator composes those reviewed
boundaries in dependency order with fresh-target rollback metadata on failure.
The live machine-readable snapshot is
[ai-toolbox-status.json](coverage/ai-toolbox-status.json).

## Original-operation acceptance

The [Original-operation ledger](coverage/gui-operation-parity-20261130.md) tracks the current development branch, each candidate and its required original evidence.

## Task-family coverage

| Task family | Status | Capabilities and registered tools | Boundary |
|---|---|---|---|
| Project/archive inspection | `supported` | `railway.inspect_project`: `opentrack_inspect_project`, `opentrack_validate_project`, `opentrack_get_worksheet`, `opentrack_inspect_topology`, `opentrack_inspect_multi_document_project`, `opentrack_inspect_current_archive`, `opentrack_list_current_route_objects`, `opentrack_query_native_worksheet` | Saved-data and static evidence only; the four rebuilt current-archive/worksheet inspectors work standalone without legacy `typedstream_writer` |
| Plan information | `supported` | `railway.plan_information_only`: `opentrack_prepare_operations`, `opentrack_compile_route_bundle` | Caller-supplied identities remain assertions |
| Reality-station validation | `supported` | `railway.reality_station_plan`: `opentrack_validate_reality_station_plan`, `opentrack_inspect_railway` | Valid planning does not set `ready_for_native_write` |
| Single through platform | `composed` | Reference validator, corridor builder, operating archives and station-run candidate | One bounded face and direction; three Reading P9 frozen runs verified `native_run_verified: true` with recorded input hashes |
| Multi-track/isolated island example | `composed` | RailML rebuild, facilities apply and Route/Path/Itinerary composition | Reviewed RailML domains only, no general station compiler |
| Project and corridor scaffolding | `composed` | `railway.project_scaffold` (empty, station-documents, multistation line and three-station branch initializers) | Requires authorized donor templates and writes to a fresh target directory |
| RailML data exchange | `composed` | `railway.railml_data_exchange` (RailML 2.2 timetable import/export and infrastructure/facility conversion) | Bounded reviewed RailML domains only |
| Saved station geometry and power editing | `composed` | `railway.station_geometry_edit` (saved geometry edits, cross-document platforms, corridor rebuilds, station catalog/relocation, edges and power/measurement monitors) | Requires exact source SHAs and saved IDs on audited graphs |
| Signal authoring and configuration | `composed` | `railway.signal_authoring` (32 named Signal11 types, route signal aspects, Performance/Coasting signals and saved signal flags) | Visual GUI lamp presentation and safety certification remain outside offline writes |
| Explicit network archives | `composed` | `opentrack_generate_current_network_archives` | Exact Ends, directed links and no inferred crossing |
| Route/Path/Itinerary, protection and occupation groups | `composed` | Current route, path, itinerary, lifecycle, movement replacement, protection and occupation-group tools | Static resources do not prove deadlock freedom |
| Train/Course/timetable/connection/formation | `supported` / `composed` | Operating archives, Course, timetable, dwell, join, rebind, connection tools and `railway.formation_write` (mixed-consist workflow, formation, engine physics and curves) | Static mixed-consist and engine edits supported while physical coupling and native run remain `not_run` |
| Shunting, route overlaps and OTD dispatching | `composed` | `railway.shunting_and_dispatching` (local shunting, structure, single-hop overlaps, segmented shunting itineraries, shunting connections and OTD rules) | Cross-document shunting synthesis, recursive overlaps and physical coupling proofs remain outside offline writes |
| Simulation configuration, preferences and disturbances | `composed` | `railway.simulation_config_and_disturbances` (runfile parameters, native preferences, named delay distributions, disturbance scenarios, incident sets and train/infrastructure incidents) | Offline archive writes only, no native simulation calibration |
| Station-run candidate preparation | `composed` | `opentrack_prepare_station_run_candidate` | Candidate creation is offline and does not open OpenTrack |
| Native evidence analysis | `requires_native_app` | Bound run and verification readers | Only supplied original-run outputs count as native simulation |
| End-to-end station replication and normal train run | `composed` (offline candidate) / `requires_native_app` (runtime acceptance) | Inspection, topology, facilities, Route, timetable, formation and candidate tools plus original OpenTrack | Offline composition reaches run-candidate preparation; three Reading P9 frozen runs verified `native_run_verified: true` with recorded input hashes, stop, departure and downstream arrival |
| General real-station compiler | `partial` | Validator plus bounded network and RailML writers | No universal source-to-native geometry compiler; see the verified sub-item ledger below |
| Compound throat geometry | `supported` (five native templates) | `railway.native_throat_build` discovers `opentrack_build_native_throat` for diamond, single slip, double slip, scissors and four-track ladder | Explicit native action on a SHA-bound non-empty seed and fresh target. Arbitrary compound topology remains outside the reviewed templates. |
| Live simulation dispatch and control | `supported` (authorized Windows native bridge) | `railway.live_simulation_dispatch` (`opentrack_simulation_control`, `opentrack_run_native_live_simulation_session`, `opentrack_manage_native_occupation_table`, `opentrack_apply_native_switch_defaults`) | Requires `allow_native_launch=true`; stages isolated copies and preserves bound sources; lamp capture requires visible unobscured windows |
| Live document session and preferences | `supported` (authorized Windows native bridge) | `railway.live_session_and_documents` (`opentrack_manage_native_live_documents`, `opentrack_export_native_all_databases`, `opentrack_export_native_depot_diagram`, `opentrack_manage_native_document_sets`, `opentrack_open_native_document_batch`, `opentrack_print_native_document`, `opentrack_manage_native_preferences`) | Requires `allow_native_launch=true`; in-place edits run in a fresh `staging_directory`; preferences session preserves daily user defaults |
| Live worksheet interactive operations | `supported` (authorized Windows native bridge) | `railway.live_worksheet_operations` (`opentrack_edit_native_worksheet_session`, `opentrack_export_native_worksheet_graphics`, `opentrack_edit_native_movement_table`, `opentrack_operate_native_worksheet_clipboard`, `opentrack_edit_native_worksheet_font_style`) | Requires `allow_native_launch=true`; writes only to fresh targets and verifies source SHA-256 unchanged |
| Live corridor, timetable and retirement | `supported` (authorized Windows native bridge) | `railway.live_corridor_and_timetable` (`opentrack_manage_native_corridor`, `opentrack_operate_native_timetable`, `opentrack_retire_native_movements`, `opentrack_manage_native_plot_and_delays`) | Requires `allow_native_launch=true`; OTT delay panels run in an isolated defaults domain |
| Live partner and OPN diagnostics | `supported` (authorized Windows native bridge) | `railway.live_partner_diagnostics` (`opentrack_export_native_opn_attachments`, `opentrack_inspect_native_partner_modes`) | Requires `allow_native_launch=true`; external partner/vendor integration acceptance requires licensed partner systems |

### General real-station compiler: verified sub-item ledger

These sub-items were re-verified against the live source on 2026-11-26 so the
AI does not plan against stale gap claims. Each row names the authoritative
file and whether the item is supported, a deliberate fail-closed boundary, or
a real capability-extension gap.

| Sub-item | Status | Authoritative evidence | Note |
|---|---|---|---|
| Platform width native drawing | `supported` | `reference_platform_geometry.py:add_platform_rectangle` writes a native `OTRectModel` with `width_m` (scale `relative_to_platform_edge`) and readback proof; wired into the corridor builder at `multistation_timetable/topology.py` (`drawing_side`/`width_m`); covered by `test_reference_platform_width_drawing_reaches_receipt_and_document` | Width is a drawing attribute, not a RailML `platformEdge` field |
| Platform height passthrough | `supported` | `infrastructure_railml_facilities.py` maps platformEdge `height` to `railml_height_mm` | Height is carried, not synthesized |
| Multi-track / island two-face semantics | `supported` (validation) | `reality_station_semantics.py` `platforms.island_two_face` | Validation layer only |
| Multi-direction up/down | `supported` | `reality_station_semantics.py` direction binding; `test_railml_station_rebuild.py` [up]/[down] | — |
| Simple-throat directed routes | `supported` | `SUPPORTED_LINK_KINDS` plus Route/Path/Itinerary writers | — |
| Platform usable-span consistency | `supported` (validation, caller-declared) | `reality_station_semantics.py` `PLATFORM_USABLE_EXCEEDS_SPAN`, span-length checks | `usable_length` stays caller-declared from evidence |
| Usable-span auto-synthesis from geometry | deliberate boundary | no reverse-synthesis path by design | Avoids inventing a stopping boundary from partial evidence |
| Bounded signal creation and configuration | `supported` (offline archive write) | `railway.signal_authoring` wires `opentrack_preview_signal_type_configuration` (32 named Signal11 types with `action="create"`, `configure`, `configure_local`), `opentrack_append_all_route_signal_aspects`, `opentrack_edit_train_category_signals` and `opentrack_preview_signal_saved_parameters` into `REVIEWED_WRITERS`; end-to-end `ai`-profile creation and readback verified by `test_real_ai_registry_publishes_created_signal_and_reads_back_natively` | Visual GUI lamp rendering and native interlocking certification remain outside offline writes |
| Platform area/capacity semantics | real gap (needs a defined model) | RailML platformEdge carries no width/capacity; capacity has no defined semantics | Do not invent a capacity field outside the object model |

## Native write scope

The publication gateway and orchestrator use reviewed writers for these native domains:

- Bounded network archives with explicit Vertex, Edge, signal, Route, Path and
  Itinerary identities.
- Fresh project and corridor scaffolds (empty, station-documents, multistation
  line and three-station branch templates) from authorized donor archives.
- Bounded RailML multi-track station rebuilds, facility applications and RailML
  2.2 timetable/geometry/facility data exchange.
- Saved station and track geometry edits, cross-document platforms, corridor
  rebuilds, station catalog/relocation edits, Edge attributes and traction
  power/measurement monitor definitions.
- Bounded native signal creation and configuration (32 named Signal11 types),
  route/metric signal aspects, Performance/Coasting category signals and saved
  signal boolean parameters.
- Route, Path, Itinerary, lifecycle, movement-replacement, route-protection and
  occupation-group records for supported saved-data domains.
- Operating archives, Course, timetable, dwell, join-mode, platform-rebind and
  connection records.
- Bounded local shunting parameters/structure, single-hop route overlaps,
  segmented shunting itineraries, shunting connections and OTD dispatching rule
  XML.
- Runfile parameters, native Preferences imports, named delay distributions,
  disturbance scenarios, incident sets and train/infrastructure incidents.
- Fresh station-run candidate projects and launch inputs from a reviewed
  movement bundle.
- Bounded mixed Engine/Trailer consist generation, formation edits, engine
  physics and traction/braking curve edits; physical coupling and native
  dynamics remain outside the archive write.

The following are not generally native-writable through one arbitrary request:

- A universal source-to-native real-station compiler.
- Arbitrary compound turnout, slip, diamond-crossing and ladder-throat geometry
  (validation accepts the seven named compound kinds with turnout metadata;
  native write requires reviewed geometry builders per kind).
- General island area and capacity synthesis (platform width drawing and RailML
  height passthrough are covered in the sub-item ledger above).
- Native visual GUI lamp presentation and complete proprietary signal-system
  certification beyond the 32 audited Signal11 types.
- Physical fleet circulation, coupling and split/join behavior.
- Dynamic deadlock and complete interlocking proof.
- Actual original-application Save, reload, stop, departure and downstream
  arrival evidence.

An unsupported request must return a structured limitation before a writer
executes. Current validator codes include `UNSUPPORTED_COMPOUND_TURNOUT` and
`UNSUPPORTED_NONCONTIGUOUS_PLATFORM`. Adjacent drawing lines and invented
connectors are not substitutes for missing source evidence.

## Reachable composition paths

### Single through-platform station

1. Inspect the project and bind source facts.
2. Validate the one-face, one-direction station request.
3. Publish the bounded corridor to a fresh target.
4. Add or inspect operating data and prepare a fresh station-run candidate.
5. Read back archive members as a separate process.

The archived [Reading P9 request](../assets/reference-platform/reading-p9.request.example.json)
is an executable-shaped input after replacing its real hashed resources. Its
historical run does not establish a current GUI Save or current project run.

### Multi-track island station

1. Use a sourced semantic plan with two explicit faces, directions, exact
   Edge-End spans, stop posts, exit signals and directed throat resources.
2. Validate it with `opentrack_validate_reality_station_plan`.
3. Compose reviewed RailML or network writers to create the bounded geometry.
4. Apply facilities, then Routes, Paths and Itineraries.
5. Add operating data and prepare the run candidate.

The [semantic example](../assets/reference-platform/reality-station.semantic.example.json)
passes offline planning. The
[publication composition example](../assets/reference-platform/reality-station.publication-plan.example.json)
is explicitly `documentation_only_symbolic` and cannot be passed directly to
the bridge. The
[multi-track template](../assets/reference-platform/reality-station.multi-track.request.template.json)
is documentation and contract material, not a final native plan.

### Unsupported compound geometry

The [unsupported example](../assets/reference-platform/reality-station.unsupported.example.json)
must return a structured limitation before any writer executes. This is the
preferred result over inventing a connector or selecting an unrelated fixed
template.

## Template gap inventory

The reusable template set is under
[`assets/reference-platform/templates/`](../assets/reference-platform/templates/).
Each file is a shape to copy and resolve from actual evidence.

| Needed input | Supplied template |
|---|---|
| Source and provenance normalization | [source-register.template.json](../assets/reference-platform/templates/source-register.template.json) |
| General multi-track directed topology and supported simple turnout links | [topology.template.json](../assets/reference-platform/templates/topology.template.json) |
| Native document, track, Edge, End, signal and stop-post mapping | [native-id-map.template.json](../assets/reference-platform/templates/native-id-map.template.json) |
| Platform dimensions, faces, usable lengths and contiguous Edge spans | [platform-dimensions.template.json](../assets/reference-platform/templates/platform-dimensions.template.json) |
| Throat resources, Routes, Paths and Itineraries | [throat-routes.template.json](../assets/reference-platform/templates/throat-routes.template.json) |
| Formation, planned station call, dwell, service and run window | [rolling-stock-service.template.json](../assets/reference-platform/templates/rolling-stock-service.template.json) |
| One bound publication and member-hash receipt | [publication-receipt.template.json](../assets/reference-platform/templates/publication-receipt.template.json) |
| Final native Save, reload, Inspector, stop and arrival evidence | [native-acceptance.template.json](../assets/reference-platform/templates/native-acceptance.template.json) |
| Structured unsupported/failure output | [structured-unsupported.template.json](../assets/reference-platform/templates/structured-unsupported.template.json) |

The original six reference-platform assets remain useful. The single-corridor
request is directly shaped for its bounded builder. The semantic example is
validated by the reality-station planner. The multi-track request remains a
documentation and contract example. The publication example is symbolic and
cannot be passed directly to the bridge. The unsupported example asserts the
expected fail-closed diagnostics.

Representative implementation tests are
`backend/OTAI/tests/test_semantic_planning.py`,
`backend/OTAI/tests/test_reality_station_semantics.py`,
`backend/OTAI/tests/test_semantic_publication.py`,
`backend/OTAI/tests/test_railml_multiedge_platform.py`,
`backend/OTAI/tests/test_railml_station_rebuild.py` and
`backend/OTAI/tests/test_railml_cross_document_platform.py`.

## Partial or unreachable task families

- A universal request-to-native real-station topology compiler.
- General island area and capacity synthesis. Platform width has a
  test-covered native drawing path and height is carried from RailML (see the
  sub-item ledger); only the undefined area/capacity model remains open.
- Geometry beyond the five reviewed runtime templates or their automatic graft
  into arbitrary sourced station throats.
- Native visual GUI lamp rendering and proprietary signal-system behavior
  beyond the 32 audited Signal11 types and bounded saved-parameter/aspect tools.
- General deadlock prevention and static proof of fail-safe behavior.
- General turnround, join/split activation and physical vehicle circulation.
- Complete native timetable preferences and connection-controller parity.
- Current GUI Save, true unload/reload and Inspector observation.

These are capability gaps, not a demand for one solver per historical function.
A future implementation should fill a reusable boundary with source evidence,
typed input and focused rejection tests.

## Native-app-required paths

The following remain outside the current offline acceptance and are `not_run`
for new candidates. Three historical Reading P9 frozen runs verified
`native_run_verified: true` with recorded input hashes, stop, departure and
downstream arrival; those results are bounded to their recorded case and do
not promote a new candidate to native acceptance.

1. Open the original OpenTrack application.
2. Load the current candidate project.
3. Perform GUI Save.
4. Unload and perform a true reload.
5. Inspect platform, track, stopping area, signals, Routes and Paths.
6. Observe expected signal and lamp presentation.
7. Observe route reservation and release.
8. Observe a zero-speed platform stop.
9. Observe planned departure.
10. Observe downstream arrival.

Historical Reading P9 evidence may be cited only with its recorded version,
case, input hashes and limitations. It cannot promote a current project to
native acceptance.

## Historical 176 inventory relationship

`references/coverage/requirements.json` preserves all 176 source rows. The
historical audit records 89 `not_verified`, 80 `partial` and 7 qualified
subset/command/targeted-check states, with no parent marked complete native
parity. Those counts remain useful for source discovery and gap review.

`references/coverage/完整复刻验收表.md` is a historical evidence timeline.
Its Wave11/Wave12 totals, test counts and release snapshots belong to their
recorded stages and do not define the current AI toolbox release.

## Workload model

Estimates are planning judgments after inspecting the current code and tests.

| Work scope | Estimate |
|---|---:|
| Truth-sync, evaluator strengthening and release closure for the current AI toolbox | 16–40 person-hours |
| One integrated realistic station using existing tools plus final native acceptance | 80–200 person-hours |
| General real-station topology compiler as a capability expansion | 400–800 person-hours |
| Final native acceptance cycle for the already supported toolchain | separately bounded after candidate scope is frozen |
| Historical full equivalence across all 176 parent requirements | approximately 3,300–7,100 person-hours, if that superseded objective were pursued |

The final row is historical and is not the current release KPI.

## Current evidence and next gate

Offline tests establish schema behavior, plan binding, registry reachability,
failure closure and fresh archive readback where their fixtures provide it.
The release gate additionally checks the exact ZIP, extracted manifest,
profile counts and package smoke.

All native observations remain `not_run` for new candidates until one
consolidated authorized phase opens original OpenTrack, saves and reloads the
selected candidate, inspects the required objects, and runs the bounded
station scenario. Three historical Reading P9 frozen runs verified
`native_run_verified: true` with recorded input hashes, stop, departure and
downstream arrival; those results are bounded to their recorded case and do
not promote a new candidate to native acceptance.
