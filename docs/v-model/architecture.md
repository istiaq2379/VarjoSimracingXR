# Architecture and configuration

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

## Architecture

The tool splits into four subsystems around one shared configuration: the front end, detection and tracking, the Varjo XR-4 integration layer, and diagnostics. Each subsystem is its own static library with its own tests, and all four read their settings from JSON files. The integration layer has two hosts: the OpenXR API layer inside each game, and the bench app, which opens its own OpenXR session for calibration. The integration layer has two owners. The Varjo integration builds the layer itself: LayerDispatch, FrameHook, masking and the Varjo extensions. The OpenXR integration gets it into each game and proves it there: registration, per-game profiles and quirks, layer order, and OpenXR validation runs. They meet at IF-10. Varjo runs only one OpenXR app at a time, so during a race only the layer runs. If the layer route fails at step 3, Plan B uses the same subsystems in a native Varjo overlay with blend control masks.

*Diagram: Four subsystems around one JSON configuration (architecture · 4 subsystems, 1 configuration)*

Each interface below gets its own integration test.

| ID | Between | What crosses it | Tested by |
| --- | --- | --- | --- |
| IF-01 | Game and the integration layer (OpenXR loader, LayerDispatch) | xrCreateSession, xrCreateSwapchain and xrEndFrame calls; blend mode and layer flags | IT-02, IT-03 |
| IF-02 | Detection and Varjo integration | Mask volumes go in; hand joints and marker poses come out | IT-01, IT-03, IT-06 |
| IF-03 | Wheel (DirectInput) and detection | Steering axis value becomes the wheel angle | IT-04 |
| IF-04 | Varjo marker or spatial anchor and detection | Marker pose becomes the rig pose; centre key event | IT-05 |
| IF-05 | Button box (HID) and detection | Button press lights its mask | IT-12 |
| IF-06 | Configuration and all four subsystems | JSON files checked against their schemas at load | IT-07, IT-13 |
| IF-07 | pipeline.json and the Pipeline module | Which components run and how they connect | IT-13 |
| IF-08 | Front end and configuration | Desktop editor and headset menu write JSON; the layer picks up changes. The launcher asks for a recenter by replacing `recenter.request` in the config folder; any change of its write time or size is one request. It switches the cabin, wheel and button box masks by replacing `mask-switches.cfg` in the same folder; `cabin`, `wheel` and `button_box` are each `on` or `off`, a missing file or key means on, and a file over 4096 bytes is refused | IT-14 |
| IF-09 | Diagnostics and every subsystem | Log lines, counters and timestamps, memory and frame-time samples, Tracy zones, crash records, the run health summary. LayerDispatch runs each layer entry point inside CrashReporter's guard, and the bench installs CrashReporter at start | IT-09, IT-16 |
| IF-10 | OpenXR integration and Varjo integration | The layer links the src/openxr library and asks GameProfiles once, in xrCreateApiLayerInstance, with the executable name: on or off, and the route. If the answer is off or the call fails, the layer steps aside; there are no per-frame calls. GameQuirks gives the game's swapchain format, sRGB, depth and view configuration. The installer registers the DLL and the manifest the src/varjo build generates, which is the single source of the layer name and its enable and disable variables; registration reads it and never repeats them | IT-02, IT-11, IT-15 |

### Configuration

Everything tunable lives in JSON files in %LOCALAPPDATA%\\SimRacingXR\\config, each with a JSON Schema beside it. The code holds no tunable numbers. It reads the files at start, checks them against their schemas, and refuses a bad file with the field named, keeping the last good one. Comments are allowed in the files; XML isn’t needed.

| File | What it holds | Read by | Takes effect |
| --- | --- | --- | --- |
| rig.json | Mask primitives (wheel rim, hub, button box, footwell), sizes and margins | Detection | On save |
| calibration.json | Anchor pose, hub centre and axis, rim radius, rotation range | Detection | On save |
| pipeline.json | Which components run and how they connect: angle source, anchor source, mask sources, filters, render route | All four | Next session start |
| input.json | Wheel device and axis, centre key and other bindings, button box mapping | Detection, front end | On save |
| games.json | Each game on or off by executable name, its quirks, and a route that overrides the render route in pipeline.json for that game | OpenXR integration | Next game start |
| diagnostics.json | Mode (production or development), log level, log size cap, counters and timestamps on or off, CSV rate, Tracy on or off, crash dump type (small or with data), how many dumps to keep, output folder | Diagnostics | On save; crash settings at next start |

pipeline.json is the switch that changes the architecture. At session start the Pipeline module reads it and builds the listed components by name from a registry. Swapping the angle source to SimHub telemetry, or the render route to a passthrough mesh, is a one-line change. A new kind of component still needs code, written once and registered by name.

```json
{
  "angleSource": "directinput",
  "anchor": { "source": "varjo_marker" },
  "maskSources": ["wheel", "hands", "buttonbox"],
  "filters": { "hands": { "type": "one_euro" } },
  "render": { "route": "alpha_in_game_frame" }
}
```

Code generation stays narrow. The JSON Schemas generate the C++ config structs, and the front end builds its forms from the same schemas, so one schema change updates the loader, the structs and the editor together. Generating the rest of the code would make a hot path inside the game harder to debug, so the logic is written by hand.
