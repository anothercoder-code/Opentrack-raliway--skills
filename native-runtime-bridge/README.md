> Software-authorization notice: this optional native runtime bridge does not
> replace OpenTrack, modify `OpenTrack.exe`, or include any commercial binary.
> Do not build or launch it to bypass the required explicit user confirmation
> of a valid FULL original OpenTrack licence (`OTAI/software-authorization.json`).
> Offline compilation, C/Python mock regressions, and typedstream cold-read
> checks do **not** establish native GUI or simulation acceptance.

# OpenTrack 1.7 Allowlisted Runtime Bridge (`native-runtime-bridge`)

An independent, optional x86 DLL, console launcher, and zero-dependency Python
client/macro package for executing a fixed 83-operation allowlist against the
stock OpenTrack 1.7 (x86 OpenStep) runtime on its native UI thread.

It sits alongside `native-inspector-guard/` without modifying it. Its primary
purpose is deterministic construction and native archival of complex railway
throat topologies (diamond crossings, single/double slip switches, scissors
crossovers, and yard ladders) via OpenTrack's own native `OTDocument` /
`OTEndModel` / `OTEdgeModel` / `OTElement` / `OTRoute` methods and
`NSArchiver`.

## Verification Boundary (Current Status)

- **Previous release verified offline (`original_pe_executed=false`, `opentrack_launched=false`, `gui_acceptance=false`)**:
  - Contract generation (`contract.json`, `src/contract.inc`) from stock PE bytes and recovered `OTReverse` metadata.
  - MSVC x86 `/O2 /MT /W4 /WX /utf-8` compilation of `out/ot-runtime-bridge.dll`, `out/ot-runtime-bridge.exe`, `out/bridge-policy-tests.exe`, and `out/bridge-adapter-tests.exe`.
  - C offline regression (`test.cmd`): 5 policy tests, 18 synthetic x86 ObjC + real local Win32 Named Pipe + `HWND_MESSAGE` UI-thread adapter tests, 1 non-UI fail-stop mock test (exit code 92), and 10 offline launcher `--check`/rejection cases.
  - Python offline pytest suite (`python/tests/test_runtime_bridge_python.py`) checks the published allowlist, all 5 compound-throat macros, snapshot invariants, local Win32 Named Pipe framing, `writer.dump_verified` v4 typedstream cold reads, and `software-authorization.json` gating.
- The new GUI-parity candidates on this branch have generated static contracts. Build, regression and original application acceptance are pending.
- **Previously verified against the stock application**:
  - The 2026-11-28 live bridge suite passed all 20 checks, including startup, native Save As and fresh-process reload.
  - The 2026-11-29 integrated diamond case passed a bound original simulation. A subsequent case used a natively discovered Route, a new Path, and a rebound existing Itinerary; both scheduled Courses completed.
  - Four further two-course original simulations verified one selected branch movement each for single slip, double slip, scissors crossover and four-track ladder. The ladder run traversed all three diverging legs to the far track. The simulation evidence is scoped to those movements.
  - Original GUI rendering was observed for all five templates. A modified worksheet view was saved from the original GUI and reopened in a new original process with unchanged graph. Inspector values and edited track-property persistence remain unverified.
  - In two independent split replays, paused native reads identified the rear Safety Element owner before and after the transfer. Each transfer appeared within one 0.2 s step. The front element stayed with the parent Course.

## Fixed Allowlist

The bridge rejects any operation outside this fixed set (`OP_NOT_ALLOWED`); there
is no arbitrary selector invocation, memory read/write, or dynamic eval API:

| Phase | Operations |
| --- | --- |
| Lifecycle & inspection | `health`, `open_document`, `close_document`, `save_as`, `snapshot_graph` |
| Existing editable worksheet | `adopt_open_worksheet`, `checkpoint_open_worksheet` for a currently open GUI worksheet in an owned editing process |
| Existing dirty and untitled worksheets | `live_worksheet_session` adopts an exact untitled window, invokes original Save, or stages an edge profile edit from the same owned dirty editor |
| Active worksheet Refresh and Revert | `worksheet_document_action` refreshes drawing or replaces the active handle after explicit Revert confirmation |
| Switch defaults | `switch_defaults_from_actual` invokes the original editable worksheet operation or reads a paused run |
| Worksheet display and region selection | `worksheet_display` and `worksheet_region_selection` bind the active worksheet and return original zoom and selection state |
| Original window layout | `native_window_layout` exposes fixed native centering, ordering and minimization commands |
| Native Delay Plot station filter | `native_plot_delay_station_filter` uses the stock Inspector's state and predicate |
| Original OTT delay groups | `native_ott_delay_groups` binds the reviewed input to an authorized OTT timetable and its selected groups |
| Original document printing | `native_document_print` reads native layout and prints an exact worksheet or corridor to PostScript |
| Original diagram layers | `native_corridor_display` uses stock running-diagram Inspector controls after binding the exact active corridor |
| Original Preferences session | `native_preferences_session` uses the original readers for settings and explicitly reviewed project effects, and the native export panel |
| Original movement tables | `native_movement_table` binds the original selected-route or shunting table and its accept or cancel workflow |
| Original worksheet clipboard | `native_worksheet_clipboard` invokes stock Copy/Cut and transfers privately retained labels or closed mixed track selections into the active worksheet |
| Original worksheet selection export | `export_native_worksheet_selection` renders the bounding rectangle of the exact ordered native selection as EPS or TIFF |
| Original bulk and recent documents | `native_document_batch` binds the native directory or recent order and opens reviewed exact files |
| Original RWS route merge | `merge_native_rws_route` uses the original RWS Controller with an audited worksheet and signed link order |
| Original named document sets | `native_document_sets` captures, manages and opens original document groups with explicit conflict handling |
| Original live document close | `close_live_document` binds an inspected native window to save, discard or cancel before the original close |
| Original Save All | `save_all_documents` saves the reviewed worksheet, depot and corridor plan, with an explicit original individual-save choice for each headless simulation document |
| Original OTML export | `native_otml_export` uses the licensed stock save dialog and binds XML/DTD outputs to the full ordered worksheet set and Stations on the explicit set path, with exact internal and external connector pairs |
| Original Netvisio export | `native_netvisio_export` binds the active worksheet, an optional manifest of every open worksheet, and the Stations catalog before the stock panels generate four files |
| Original Course XML import | `native_treno_course_import` uses the original parser and confirmation dialog before writing either a fresh Courses archive or a paired Courses and Timetable import |
| Original trafIT Course export | `native_trafit_courses_export` invokes the stock selector and verifies its staged XML before publication |
| Original Treno Network export | `native_treno_network_export` binds all open worksheets and cold-verifies the stock Itinerary and Path XML |
| Original Treno bundle export | `native_treno_bundle_export` invokes the stock one-file export and reviews the four sections against the bound original session |
| Original trafIT Network export | `native_trafit_network_export` uses the original save panel for a single local worksheet or every clean open worksheet in the original document order. Each worksheet is bound by handle and SHA-256. The bridge publishes the hashed XML after rechecking the bound documents. |
| Original Treno Network import | `native_treno_network_import` loads additive Itineraries that reference existing Paths, then saves an isolated original worksheet and Dest catalog pair |
| Original trafIT two-pass import | `native_trafit_network_import` calls the stock Path and Itinerary passes on the same sealed parser input, saves the candidate worksheet and Dest catalog, and reports original Path IDs |
| Original AePlan editing mode | `native_aeplan_mode` reads the stock AePlan and full-license flags and the owned process ID for a separately launched `--edit-aeplan` session |
| Original partner mode observation | `native_partner_mode_status` reads the local PSM, OpenPowerNet and PULS mode and enable flags. Peer communication has its own acceptance |
| Create a train diagram from an active original selection | `native_course_corridor` binds the active Course or Itinerary Inspector selection and reports the original station order and saved diagram status |
| Original GModel open | `open_gmodel_document` opens a hash-bound .plist or .opentrackgmodel in a fresh owned editor for native typedstream checkpoint and reopen |
| Original Itinerary worksheet navigation | `native_itinerary_documents` binds one live Inspector row to its original worksheet navigation targets |
| Original Preferences conflict categories | `native_conflict_categories` inspects, reorders or edits the color of a reviewed live category without saving the catalog |
| Original RTSE and OTD infrastructure export | `native_rtse_otd_export` reserves the original save panel in the matching licensed editing mode and reports the written XML hash |
| Original OpenPowerNet input attachment diagnostic | `native_opn_attachment_export` runs only on the isolated three-worksheet Reading acceptance fixture. It invokes the original railML 1.03 rolling-stock and 1.00 station writers in ordinary licensed mode. It leaves partner communication off. |
| Original Treno Course export | `native_treno_courses` binds the current course and timetable catalogs and uses the stock Treno writer |
| Original six-database export | `export_all_databases` binds four original in-memory catalogs and two disk sources to a fresh six-file directory |
| Original depot canvas export | `depot_diagram_export` reads the exact engine document view and publishes original EPS or TIFF bytes |
| Original Finder | `locate_worksheet_graphics` raises a live worksheet, locates and marks exact IDs or instrument Ends |
| Worksheet diagnostic labels | `worksheet_diagnostic_markers` inspects or invokes seven stock rules, and clears temporary labels in the exact editable worksheet |
| Original worksheet transforms | `worksheet_transform` inspects, mirrors, expands or compresses the exact ordered stock selection |
| Connect selected vertices | `worksheet_connect_selected_vertices` reviews ordered End pairs and consequential safety-element unions before applying the fixed stock menu action and verifying the live result |
| Worksheet selection | `worksheet_selection` applies fixed stock selection rules and reports the ordered before and after sets |
| Original specialty signal and Balise creation and editing | `create_native_balise` uses the stock Signal factory for new markers or edits an exact existing Balise with the reviewed release speed and three Inspector flags. The typed specialty action creates a reduction, requested-speed, performance, wind, resistance or coasting marker and verifies its original Inspector parameters. |
| Original Course route menus | `course_route_dispatch` binds a paused reservation front, checks both stock menus and reports the original action and resulting state |
| In-run district power | `native_power_plot` reads a uniquely bound paused power log and optionally updates an editable original Plot |
| Worksheet canvas sizes | `worksheet_canvas_metrics` reads the stock Document Setup results for the exact worksheet and source hash |
| Worksheet property labels | `worksheet_property_labels` invokes original temporary labels or persistent station captions and verifies native IDs and owners |
| Infrastructure & throat editing | `create_double_vertex`, `create_edge`, `set_edge_attrs`, `set_end_attrs`, `merge_elements`, `reset_elements`, `set_exclusion_link`, `delete_graphic` |
| Original ETC infrastructure import | `native_etc_stock_import` checks the adjacent ETC table digest and the original sorted preview before invoking Create on the owned worksheet. [Format 4 workflow](../references/native-etc-format4.md) |
| Route and Course itinerary search | `search_and_fetch_routes`, `search_course_itineraries`, `import_infraatlas_routes` |
| Signal Inspector | `configure_signal_display` calls the original setter for a reviewed signal and its Route aspect owners |
| Trains calculator and exports | `calculate_train_braking` and `formation_curves` in a dedicated owned process |
| Paused simulation observation | `read_simulation_elements`, `step_simulation`. With `course_ids` and `include_head_routes: true`, the sample includes the train route containing each course head when it starts in the selected worksheet. For a route ending in another worksheet in the same owned run, `last_document_path` identifies that worksheet alongside `last_end_id`. |
| Original GUI settings | `signal_stop_breakpoint`, `simulation_output_settings` in an owned non-script GUI run |
| Live original GUI playback | `simulation_time_ratio` reads or switches the original menu tag |
| Original timetable display | `native_timetable_display` reads and changes the paused or finished window for one exact Course |
| Original occupation table | `native_occupation_table` addresses exact local groups in the owned GUI run and respects the stock simulation lock |
| Original Messages | `native_messages` searches the stock filtered rows and locates an exact result in a paused or finished GUI run |
| Finished original GUI run | `adjust_actual_timetable` uses original row validity and interval notifications |
| Paused original controls | `manual_edge_state`, `manual_signal_state`, `manual_turnout_position`, `manual_course_control`, `drive_sim_course` |

See [original Trains calculations and curve exports](../references/native-train-braking.md)
for exact TrainList and Depot binding, braking-result cells, and the two whole-train Plot outputs.

The [worksheet diagnostics](../references/native-worksheet-diagnostic-markers.md),
[occupation table](../references/native-occupation-table.md) and
[Messages](../references/native-messages.md) references describe stock state and eligible session modes.

See [Original InfraAtlas route import](../references/native-infraatlas-import.md) for the SHA-bound
XML and fresh same-named candidate worksheet workflow. The import requires the stock document session.

Use `RuntimeBridgeSession(..., observe_runfile=...)` with the absolute `.run`
path in an isolated `prepare_scenario` project with frozen inputs, an interactive
breakpoint and an empty output directory. This mode admits health, paused reads,
reviewed manual controls and one stock simulation step per request. A read takes `document_path` and
one to sixteen exact `element_ids`. It returns the native time, configured
step size and each current reservation owner and occupation state. Changes
within a step are bounded by the two reads.

A read can also include up to eight exact ASCII `course_ids`. In the same
paused sample, it returns each Course's effective dispatch priority, route
braking count, signal stop count and latest stop time. A missing Course keeps
its requested ID and returns `present: false` with null values.

Set `pending_edge_id` with `course_ids` and include the physical Edge's Safety
Element in `element_ids` to inspect the selected Courses in the paused
native event queue. The reply identifies the loaded worksheet, Edge, Safety
Element and matching queue entries. For queued Course starts, it compares the
actual initial Route's Edge objects to the requested Edge. For native reserve
try processes, it reports the stock physical Edge match. The activation's
raw IEEE-754 binary32 bits let callers distinguish exact native queue ties
from events falling inside the same simulation step. A queued creation or
ready event is distinct from an initial route request.

## Manual controls in a paused original run

Use these client calls inside the authorized `RuntimeBridgeSession` that owns
the run. For graph objects, provide the exact absolute path of a loaded worksheet
in the isolated project. The bridge checks paused state and returns native
before and after values at the same simulation clock.

- `manual_edge_state(document_path, edge_id, element_id)` reads the physical Edge,
  its exact Safety Element, the native reservation owner, the pre-reservation
  flag and the Edge occupation flag. To perform one Inspector `State` step,
  pass `action="advance"` and the last observed `expected_state`. The native
  sequence is `free`, `user_prereserved`, `user_reserved`, `user_occupied`,
  then `free`. The context-menu actions `occupy` from `free` and `release` from
  a User-owned phase use the corresponding native methods. Group occupancy and
  exclusion-linked resources are checked before changing a free Edge. A
  release also checks that no other Edge in the group is occupied.
- `manual_signal_state(document_path, signal_id)` reads the original main
  signal permission. Pass `expected_allows_passing=True` to apply the original
  Signal Inspector manual restriction or `False` to lift it. This reads the
  original permission independently of its lamp aspect.
- `manual_turnout_position(document_path, end_id)` selects the facing End of a
  local three-leg turnout. Pass the observed `expected_position` to perform
  the native switch. The bridge checks reservations and physical occupation
  on the turnout and its exclusion links. The result includes the actual
  selected branch and verifies the configured default.
- `manual_course_control(course_id)` reads exact native Course dispatch and
  traction state. Pass one observed value as `expected_external_dispatch` or
  `expected_engine_on` to toggle that control. The ordinary original GUI mode
  can change the selected Course's dispatching responsibility. The original
  licensed OTD mode manages it through its global settings. Traction off and
  on follow the original train context menu for an active Course.

## Original signal-stop breakpoint

Use `RuntimeBridgeSession(..., observe_runfile=..., gui_run=True)` on an isolated
prepared run. The first `configure_signal_stop_breakpoint(30, start=True)`
checks the run, catalogs, worksheets and corridors against the job's frozen
inputs. It binds them in the owned process through the original RunFile
reader, configures the simulation, and applies the threshold before issuing
Start. Importing the job through this entry point avoids the original
Exported Preferences command's persistent catalog and document-set writes.
`signal_stop_breakpoint_status()`
reports the original clock, current state and threshold readback. While paused,
`configure_signal_stop_breakpoint(None, start=True)` disables the threshold and
resumes. Existing paused element and Course reads remain available in this mode.

The original fixed- and moving-block loops use a strict greater-than comparison
for time spent stopped at a signal. They request a pause in the GUI and a stop in
script mode. The new launcher mode opens the original without script mode so the
same stock threshold can pause the same session. It checks the original controller
and applies the native UI field, whose prepared value is copied by
`prepareForSimulationAfterBreak` on a paused run. A state of paused alone does not
identify its cause. See the [native job entry point](../references/native-simulation-jobs.md#原版信号停车断点).

## Original Output settings

In an owned GUI run, call `configure_simulation_output(settings)` before
the first Start. It imports the bound run if needed, applies the named original
Output menu controls, and returns the stock getters' readback. Start after
configuration with `configure_signal_stop_breakpoint(None, start=True)`, or
provide a signal-stop threshold with Start.

Use `sampling` `continuous` or `changes_only`, and `units` `metric`,
`uk_imperial` or `us`. An optional `occupation` configuration can supply
`slot`, `thresholds` and `display`. Each slot endpoint has an `HH:MM` `clock`
and optional `day_offset`. Thresholds `low`, `medium`, and `high` follow the
stock color thresholds. The seven display names match the original menu tags
0–6. The [native job interface](../references/native-simulation-jobs.md#原版输出采样单位与占用统计)
also binds the selected slot to the original occupation statistics file.

## Security & Isolation Model

1. **Fresh-child-only launcher (`src/launcher.c`)**:
   - `--check <path-to-OpenTrack.exe>` verifies PE32/x86 headers and exact SHA-256 (`f1274d5c03ac7fe07196c999eb088e6de7414a1da55b0276d3956513c866f104`) on file bytes only.
   - `--launch <path-to-OpenTrack.exe> [--info-file <json>] [--wait-eof]` refuses if any `OpenTrack.exe` is already running (exit code 4), rejects `--attach`/`--pid` (exit code 2), creates one fresh suspended child, installs `WH_GETMESSAGE` (`BridgeMessageHook`) on that child's UI thread only, and waits for a 32-hex nonce-scoped `Ready`/`Failed` event within 30 seconds. There is zero `OpenProcess` or `CreateRemoteThread` usage.
2. **Binary & runtime contract gates (`src/fingerprint.c`, `src/contract.inc`, `src/bridge.c`)**:
   - Before activating the pipe server, `ot-runtime-bridge.dll` verifies the PE/SHA-256 of stock `OpenTrack.exe` and the three stock OpenStep DLLs (`nextpdo.dll`, `Foundation.dll`, `AppKit.dll`), plus **105 classes**, **140 ivars**, and **933 method contracts** (RVA, ObjC type encoding, and 16-byte machine-code prefix). Any mismatch fails closed.
3. **Current-user Named Pipe & constant-time nonce**:
   - Pipe `\\.\pipe\OpenTrack.RuntimeBridge.<pid>.<nonce>` uses a current-user-only DACL and requires constant-time verification of the 32-hex session nonce on every line-delimited JSON request (`UNAUTHORIZED` on mismatch).
4. **Strict UI-thread dispatch & fail-stop**:
   - All Objective-C calls marshal to a hidden `HWND_MESSAGE` window (`WM_APP + 0x42`) on the captured OpenTrack UI thread; unexpected non-UI execution terminates with exit code `92`.
5. **Modal alert & OpenStep exception isolation**:
   - During an RPC call, the `AppKit.dll!NSRunAlertPanel` IAT slot (RVA `0x4d35d0`) is redirected through a naked stub that suppresses blocking modal dialogs and returns structured `MODAL_ALERT_BLOCKED`.
   - Each call runs inside an `NSAutoreleasePool`, Win32 SEH (`__try`/`__except`), and classic OpenStep `_NXAddHandler`/`_NXRemoveHandler` + `msvcrt.dll!_setjmp` exception frames (`src/ot_exception.c`), returning `OBJC_EXCEPTION` or `NATIVE_SEH_FAULT` instead of crashing the host.
6. **Fresh-target-only `save_as` & software authorization gate**:
   - `save_as` validates local drive paths and refuses overwriting existing files, missing parents, path traversal, UNC paths, alternate data streams, or the open source document (`PATH_POLICY_REJECTED`).
   - Python's `RuntimeBridgeSession` validates `OTAI/software-authorization.json` via `opentrack_ai.license_authorization.require_authorization()` before spawning `--launch` (`SOFTWARE_AUTHORIZATION_REQUIRED`).

## Build & Offline Verification

### 1. Regenerate contract (bytes-only, optional)

```powershell
py -3.13 -X utf8 tools\make_contract.py --app <path-to-OpenTrack.exe> --metadata-bank <path-to-OTReverse-bank>
```

### 2. Build x86 binaries & run C offline regression

```cmd
cd native-runtime-bridge
build.cmd
test.cmd
```

`build.cmd` compiles with MSVC x86 (`/O2 /MT /W4 /WX /utf-8`) without launching
OpenTrack. `test.cmd` runs `tools/run_regression.py` (all C policy/adapter/launcher
checks plus the 16-test offline Python pytest suite) and writes exact hashes and
results to `../evidence/native-runtime-bridge-summary.json`.

### 3. Run Python offline pytest suite

```powershell
py -3.13 -m pytest native-runtime-bridge\python\tests\test_runtime_bridge_python.py -v
```

## Python Client, Throat Macros & Cold-Read Verification

`python/opentrack_runtime_bridge/` exposes:

- **Client & session** (`client.py`): `Win32NamedPipeTransport`, `RuntimeBridgeClient`, `RuntimeBridgeSession`, `BridgeError`, `ALLOWLISTED_OPS`.
- **Compound-throat macros** (`throat_macros.py`):
  - `build_diamond_crossing(...)`
  - `build_single_slip_switch(..., slip_side="top" | "bottom")`
  - `build_double_slip_switch(...)`
  - `build_scissors_crossover(...)`
  - `build_ladder_track(..., track_count=4, direction="east" | "west", branch_side="south" | "north")`
  - `verify_snapshot_invariants(snapshot)` — validates paired `related_id`, degree `<= 2` per `OTEndModel`, `is_switch` consistency, non-self/non-related edges, valid `OTElement` references, and acyclic bidirectional `xLink` links.
- **Independent typedstream cold-read verifier** (`cold_verify.py`):
  - `cold_read_opentrack_archive(path)` — decodes saved `.opentrack` v4 NXTypedStream files purely in Python via `opentrack_ai.current_archive.writer.load()`, inspecting `OTDocument.graphicArray` (`OTEndModel` + subclasses `OTConnModel`/`OTStationEndModel`, `OTEdgeModel`, `OTElement`) and archived `OTRoute` count.
  - `verify_saved_archive_against_snapshot(archive_path, snapshot)` — reconciles persisted IDs against a `snapshot_graph` result (with `gui_acceptance=False`).

### Authorized Live Acceptance Workflow & Verified Runtime Behavior

The `ai` and `all` profiles expose `opentrack_build_native_throat`
under `railway.native_throat_build`. Supply a local ASCII `seed_archive`,
`seed_sha256`, a fresh `output_archive`, the template `kind`, drawing
coordinates `x` and `y`, and `allow_native_launch: true`. The tool adds
one template to a copy, verifies the native archive, then reopens it in a
fresh original process before publishing it. It reports the new object IDs
and archive SHA-256. Use the existing offline gateways for unrelated writers.

`opentrack_search_native_routes` takes the same source/output binding and a
non-empty, unique list of `start_end_ids`. It reconciles routes returned by
stock OpenTrack against the new archive and returns each exact
`selector` (name, array ID and start ID) and its ordered `end_ids`.
Select by the actual movement, then feed the selector and output SHA to
`opentrack_transform_current_archive` with `create_local_path`. After
binding the saved Path worksheet to a reviewed project and its DestInfo catalog,
use an existing Itinerary writer. Preserve the receipt's
`native_document_name` as the bound worksheet basename when integrating the
archive into a project. Native search does not alter the source project.

When explicitly authorized by the user with a confirmed `OTAI/software-authorization.json`
and all existing `OpenTrack.exe` processes closed:

```python
from opentrack_runtime_bridge import (
    RuntimeBridgeSession,
    build_double_slip_switch,
    verify_saved_archive_against_snapshot,
    verify_snapshot_invariants,
)

with RuntimeBridgeSession(
    launcher_exe=r"<skill-root>\native-runtime-bridge\out\ot-runtime-bridge.exe",
    stock_opentrack_exe=r"<install-root>\OpenTrack.app\OpenTrack.exe",
    data_root=r"<data-root>",
) as client:
    doc = client.open_document(r"<workspace>\seed.opentrack")
    handle = doc["doc_handle"]
    build_double_slip_switch(client, handle, x=400.0, y=240.0)
    snap = client.snapshot_graph(handle)
    assert verify_snapshot_invariants(snap) == []
    client.save_as(handle, r"<workspace>\double-slip-out.opentrack")
    client.close_document(handle)

report = verify_saved_archive_against_snapshot(r"<workspace>\double-slip-out.opentrack", snap)
assert report.passed
```

Verified stock OpenTrack 1.7 runtime notes (confirmed during authorized live acceptance on 2026-11-28):

- `-[OTEndModel isSwitch]` is true on the facing toe end whose `related` twin has two attached edges, and `-[OTEndModel setSwitchTime_s:]` gates on `[self isSwitch]` (zeroing non-switch ends); throat macros configure `switch_time_s` on the facing toe ends.
- The first graphic `identification` in stock OpenTrack 1.7 can be `0`, so graphic IDs `>= 0` are accepted and `delete_graphic` re-queries `graphicArray` before each `delete` to remain safe across double-vertex cascade deletion.
- Stock `-[OTController doOpen:asGModel:openWithoutImages:]` raises `NSRangeException` on 0-graphic `.opentrack` archives (caught without crash by the OpenStep `_NXAddHandler` guard); start clean edits from a non-empty minimal seed archive and remove seed ends via `delete_graphic`.
- Automated live runtime acceptance verified all 14 allowlisted operations, all 5 compound throat macros, negative auth/allowlist/overwrite/exception guards, native `NSArchiver` save, zero-mismatch typedstream cold-read, and clean cold re-open in a second fresh `OpenTrack.exe` process (`alert_block_count=0`, no residual process). Interactive GUI visual review (`gui_acceptance=false`) and train simulation acceptance (`simulation_acceptance=false`) remain separate manual checks.
