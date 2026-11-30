> Software-authorization notice: this optional native runtime bridge does not
> replace OpenTrack, modify `OpenTrack.exe`, or include any commercial binary.
> Do not build or launch it to bypass the required explicit user confirmation
> of a valid FULL original OpenTrack licence (`OTAI/software-authorization.json`).
> Offline compilation, C/Python mock regressions, and typedstream cold-read
> checks do **not** establish native GUI or simulation acceptance.

# OpenTrack 1.7 Allowlisted Runtime Bridge (`native-runtime-bridge`)

An independent, optional x86 DLL, console launcher, and zero-dependency Python
client/macro package for executing a fixed 16-operation allowlist against the
stock OpenTrack 1.7 (x86 OpenStep) runtime on its native UI thread.

It sits alongside `native-inspector-guard/` without modifying it. Its primary
purpose is deterministic construction and native archival of complex railway
throat topologies (diamond crossings, single/double slip switches, scissors
crossovers, and yard ladders) via OpenTrack's own native `OTDocument` /
`OTEndModel` / `OTEdgeModel` / `OTElement` / `OTRoute` methods and
`NSArchiver`.

## Verification Boundary (Current Status)

- **Verified offline (`original_pe_executed=false`, `opentrack_launched=false`, `gui_acceptance=false`)**:
  - Contract generation (`contract.json`, `src/contract.inc`) from stock PE bytes and recovered `OTReverse` metadata.
  - MSVC x86 `/O2 /MT /W4 /WX /utf-8` compilation of `out/ot-runtime-bridge.dll`, `out/ot-runtime-bridge.exe`, `out/bridge-policy-tests.exe`, and `out/bridge-adapter-tests.exe`.
  - C offline regression (`test.cmd`): 5 policy tests, 17 synthetic x86 ObjC + real local Win32 Named Pipe + `HWND_MESSAGE` UI-thread adapter tests, 1 non-UI fail-stop mock test (exit code 92), and 10 offline launcher `--check`/rejection cases.
  - Python offline pytest suite (`python/tests/test_runtime_bridge_python.py`) checks the published allowlist, all 5 compound-throat macros, snapshot invariants, local Win32 Named Pipe framing, `writer.dump_verified` v4 typedstream cold reads, and `software-authorization.json` gating.
- **Verified against the stock application**:
  - The 2026-11-28 live bridge suite passed all 20 checks, including startup, native Save As and fresh-process reload.
  - The 2026-11-29 integrated diamond case passed a bound original simulation. A subsequent case used a natively discovered Route, a new Path, and a rebound existing Itinerary; both scheduled Courses completed.
  - Four further two-course original simulations verified one selected branch movement each for single slip, double slip, scissors crossover and four-track ladder. The ladder run traversed all three diverging legs to the far track. The simulation evidence is scoped to those movements.
  - Original GUI rendering was observed for all five templates. A modified worksheet view was saved from the original GUI and reopened in a new original process with unchanged graph. Inspector values and edited track-property persistence remain unverified.
  - In two independent split replays, paused native reads identified the rear Safety Element owner before and after the transfer. Each transfer appeared within one 0.2 s step. The front element stayed with the parent Course.

## Fixed 16-Operation Allowlist

The bridge rejects any operation outside this fixed set (`OP_NOT_ALLOWED`); there
is no arbitrary selector invocation, memory read/write, or dynamic eval API:

| Phase | Operations |
| --- | --- |
| Lifecycle & inspection | `health`, `open_document`, `close_document`, `save_as`, `snapshot_graph` |
| Infrastructure & throat editing | `create_double_vertex`, `create_edge`, `set_edge_attrs`, `set_end_attrs`, `merge_elements`, `reset_elements`, `set_exclusion_link`, `delete_graphic` |
| Route search | `search_and_fetch_routes` |
| Paused simulation observation | `read_simulation_elements`, `step_simulation` |

Use `RuntimeBridgeSession(..., observe_runfile=...)` with the absolute `.run`
path in an isolated `prepare_scenario` project with frozen inputs, an interactive
breakpoint and an empty output directory. This mode admits health, paused reads
and one stock simulation step per request. A read takes `document_path` and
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

## Security & Isolation Model

1. **Fresh-child-only launcher (`src/launcher.c`)**:
   - `--check <path-to-OpenTrack.exe>` verifies PE32/x86 headers and exact SHA-256 (`f1274d5c03ac7fe07196c999eb088e6de7414a1da55b0276d3956513c866f104`) on file bytes only.
   - `--launch <path-to-OpenTrack.exe> [--info-file <json>] [--wait-eof]` refuses if any `OpenTrack.exe` is already running (exit code 4), rejects `--attach`/`--pid` (exit code 2), creates one fresh suspended child, installs `WH_GETMESSAGE` (`BridgeMessageHook`) on that child's UI thread only, and waits for a 32-hex nonce-scoped `Ready`/`Failed` event within 30 seconds. There is zero `OpenProcess` or `CreateRemoteThread` usage.
2. **Binary & runtime contract gates (`src/fingerprint.c`, `src/contract.inc`, `src/bridge.c`)**:
   - Before activating the pipe server, `ot-runtime-bridge.dll` verifies the PE/SHA-256 of stock `OpenTrack.exe` and the three stock OpenStep DLLs (`nextpdo.dll`, `Foundation.dll`, `AppKit.dll`), plus **18 classes**, **24 ivars**, and **105 method contracts** (RVA, ObjC type encoding, and 16-byte machine-code prefix). Any mismatch fails closed.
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
