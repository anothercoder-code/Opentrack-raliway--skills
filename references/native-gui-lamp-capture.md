# Record original signal-lamp pixels

Use an authorized prepared GUI run with `RuntimeBridgeSession(..., gui_run=True)`.
OpenTrack must be paused on the requested worksheet at the clock to be recorded.
The capture uses the original Windows client pixels. Keep the signal ROI and the
native clock ROI visible and unobscured. Match the worksheet title to its saved
basename and use exact visible window titles and physical client size.

Pin a viewport rectangle and each main signal's crop from the same native window
layout, DPI, scroll and zoom. The crop rectangles are relative to the captured
worksheet viewport, in pixels from its upper left. They are explicit visual
layout inputs. The capture rechecks signal and owner IDs against the same loaded
worksheet, but does not infer which object a manually specified pixel depicts.
If the worksheet view moves, review the crop positions again. Clock pixels are
retained for reading alongside the original bridge clock.

```python
from opentrack_runtime_bridge.client import RuntimeBridgeSession
from opentrack_runtime_bridge.gui_capture import (
    MainSignalPixels, NativeWindow, PixelRect, capture_paused_signal_lamps,
)

# Construct the existing owned GUI session with the authorized prepared run.
with session as client:
    # Use the existing native pause/step workflow to reach the expected clock.
    receipt = capture_paused_signal_lamps(
        session,
        document_path=worksheet_path,
        document_sha256=worksheet_sha256,
        worksheet=NativeWindow(worksheet_title, client_width, client_height, worksheet_viewport),
        clock=NativeWindow(clock_title, clock_client_width, clock_client_height, clock_viewport),
        signals=[MainSignalPixels(main_signal_id, end_id, PixelRect(x, y, width, height))],
        expected_simulation_time_s=paused_native_clock_s,
        output_directory=fresh_owned_evidence_directory,
        element_ids=(reviewed_safety_element_id,),
    )
```

The helper records the sealed original input hashes, process, window identities,
physical rectangles, paused binary32 clock and before/after observations. It
publishes lossless worksheet and clock images and signal crops with SHA-256.
Color-pixel counts describe only the recorded crop. Inspect the image when
deciding the displayed aspect. Permission, route and Safety Element readings
remain separate evidence. The helper uses the visible Windows desktop and fails
if the requested viewport is covered, minimized, off-screen or ambiguous. It
does not launch, activate or operate another application.
