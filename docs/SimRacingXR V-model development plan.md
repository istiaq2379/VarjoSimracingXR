# SimRacingXR V-model development plan

Dec 17, 2026 · @mahmud istiak

## Overview

SimRacingXR makes your real hands, wheel, button box and legs visible inside iRacing, Le Mans Ultimate, Assetto Corsa EVO, Assetto Corsa and RaceRoom on the Varjo XR-4. This plan builds it as a V-model. Each level on the left side (requirements, architecture, module design) has a test level on the right side that proves it, and a phase closes only when its tests pass.

The starting point is commit 9a48d16. It is a calibration bench built on helloxr, with RigConfig, D3D11RigScene, RigCalibration and HandGestures, and no automated tests. So every test below starts as **Not run**, and the result tables fill in as the work goes.

*Diagram: Each design level on the left is proven by the test level across from it (V-model · 4 design levels, 4 test levels)*

The bottom of the V is the 11-step build. Each test level checks only what the level across from it defined.

## Stakeholder requirements

Thirteen requirements, written from the driver’s seat, define what done means. Each one has an acceptance test with the same number (UR-03 is accepted by AT-03).

| ID | Requirement | Priority |
| --- | --- | --- |
| UR-01 | See my real hands on the wheel inside the game | Must |
| UR-02 | See the real wheel rim turning with my steering | Must |
| UR-03 | Set the centre once with one key; the masks then stay fixed to the rig when I move my head or recentre | Must |
| UR-04 | Run on my XR-4 without a Varjo Base Pro license | Must |
| UR-05 | Keep iRacing at 90 FPS with best image quality | Must |
| UR-06 | Work in iRacing first, then Le Mans Ultimate and Assetto Corsa EVO | Must |
| UR-07 | Calibrate once on the bench and reuse it in every game | Should |
| UR-08 | See the button box when I look at it | Should |
| UR-09 | Run alongside SimHub and Crew Chief with no extra steps before a race | Should |
| UR-10 | Install once and switch it on or off per game | Should |
| UR-11 | See my legs and pedals in the footwell | Should |
| UR-12 | Work in Assetto Corsa and RaceRoom | Should |
| UR-13 | Change settings, and which parts run, in JSON files without rebuilding | Must |

## System requirements

Sixteen system requirements turn the driver’s wishes into things that can be measured; the system tests check each one. The numbers in Target are proposals to confirm after the first measurements.

| ID | Requirement | Target | From | Verified by |
| --- | --- | --- | --- | --- |
| SR-01 | Submit the game frame with alpha blend and source alpha; alpha 0 inside every mask volume | Passthrough shows only inside masks | UR-01, UR-02, UR-08, UR-11 | IT-03, ST-01 |
| SR-02 | Draw the wheel mask at the real rim position | Edge error ≤ 10 mm at the rim | UR-02 | ST-02 |
| SR-03 | Rotate the wheel mask by the DirectInput steering angle × rotation range | Angle error ≤ 2°, lag ≤ 1 frame (11.1 ms at 90 Hz) | UR-02 | IT-04, ST-03 |
| SR-04 | Store the rig pose against a Varjo marker, spatial anchor or stage space; set it with one centre key | Shift ≤ 5 mm after recentre, head motion, or headset off and on | UR-03 | IT-05, ST-04 |
| SR-05 | Build hand masks from XR\_EXT\_hand\_tracking joints, with a wheel volume when tracking drops | Hands visible on the wheel at all times | UR-01 | IT-06, ST-01 |
| SR-06 | Use only features free on the XR-4 or covered by the Legacy license | No Varjo Base license notification | UR-04 | ST-08 |
| SR-07 | Keep the layer’s cost per frame small | CPU ≤ 0.3 ms, GPU ≤ 0.5 ms, 90 FPS held | UR-05 | ST-05 |
| SR-08 | Keep the layer’s memory small and flat | CPU ≤ 100 MB and VRAM ≤ 256 MB added; growth ≤ 2 MB per hour | UR-05 | ST-06 |
| SR-09 | Load as an OpenXR API layer in iRacing, LMU and ACE; in AC and RaceRoom through OpenComposite | Mask works in each game | UR-06, UR-12 | IT-02, IT-11, IT-15, ST-09 |
| SR-10 | Read and write calibration.json in one fixed config folder, shared by bench and layer | Same mask placement in both | UR-07 | IT-07 |
| SR-11 | Pass the game frame through unchanged when disabled or on any error, and log the cause | Never a black or frozen frame | UR-05, UR-09 | ST-07 |
| SR-12 | Enable per game by executable name; install with one installer | No manual file copying | UR-10 | IT-02, AT-10 |
| SR-13 | Run beside SimHub and Crew Chief | No conflicts over a full race | UR-09 | IT-08 |
| SR-14 | Keep every tunable value and the component wiring in JSON files, each checked against a JSON Schema; nothing tunable hard-coded | A value or a component changes without a rebuild; a bad file is refused with the field named | UR-13 | UT-18, UT-19, IT-13 |
| SR-15 | Offer development diagnostics, switched on in diagnostics.json and off in the shipped defaults: counters (frames seen by xrEndFrame, calls per hooked OpenXR function, masks drawn, pass-through fallbacks, errors), a QPC timestamp per frame and event, trace-level log, Tracy zones and the diagnostics CSV | Off: no measurable cost; on at the default rate: ≤ 0.05 ms CPU per frame and the SR-07 budget still held | UR-05, UR-13 | UT-32, IT-16, ST-05 |
| SR-16 | Ship production crash diagnostics, always on: a minidump and a crash record on any crash in the layer or the bench, a size-capped info log and the run health summary; kept on the PC only | Every crash leaves one dump and one record that symbolise against the release PDBs; nothing sent over the network; at most the configured number of dumps kept; diagnostics never crash the game themselves | UR-05, UR-09 | UT-33, IT-16, ST-10 |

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
| IF-08 | Front end and configuration | Desktop editor and headset menu write JSON; the layer picks up changes | IT-14 |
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

### Diagnostics tiers

Diagnostics come in two tiers. Production diagnostics ship in the final product and are always on; they exist to leave crash data for later analysis. Development diagnostics are for development and rig tests; they show that each part runs as it should, and are off in the shipped defaults. The `mode` field in diagnostics.json picks the tier, so a Release build can be diagnosed on the rig without a rebuild.

| Tier | On when | What it gives | Cost |
| --- | --- | --- | --- |
| Production (SR-16) | Always, in every build | Minidump and crash record on a crash in the layer or the bench; info, warn and error log with rotation and a size cap; core counters (frames seen, errors, pass-through fallbacks); the run health summary | Nothing on the per-frame path beyond the core counters |
| Development (SR-15) | `mode` is `development` in diagnostics.json | Everything above, plus all counters, a timestamp per frame and event, trace-level log, the one-second diagnostics CSV and, in a profiling build, Tracy zones | ≤ 0.05 ms CPU per frame at the default rate; one check of the mode when off |

Timestamps use the QueryPerformanceCounter clock, which is monotonic, and each log line also carries the wall-clock time, so a log lines up with a clip or a CSV. Tracy is built only into profiling builds, since its client listens on a network port; the shipped build has no Tracy code.

Production crash data follows these rules:

- The handler is a chained unhandled-exception filter, plus a guard (`__try`/`__except`) around each layer entry point. A fault inside the layer writes the dump and record, turns the layer off, and lets the call pass through to the next layer (SR-11). A crash elsewhere in the game gets a crash record only, and the previous filter runs as if the layer weren't there. No dump is taken from a vectored handler, because games raise and catch first-chance exceptions in normal play.
- Everything the handler needs is set up at load: the dump folder and file name buffer, the record buffer and a writer thread that waits for the signal. The handler allocates nothing. A second fault while writing goes straight to the previous filter, so the game never crashes twice because of the layer.
- The dump is small by default (threads, stacks, module list). Dumps with data are only written when the user sets that in diagnostics.json.
- The crash record is a text file beside the dump: product version and commit, game executable, OpenXR runtime name and version, Varjo Base version, layer state, exception code and faulting module with offset, the last log lines from a fixed in-memory ring, and the last counter values.
- Each release keeps its PDBs with its commit, so every dump can be symbolised.
- Crash data stays on the PC, in the output folder from diagnostics.json. Nothing is uploaded; the user sends files by hand if they choose. Old dumps beyond the configured count are deleted at the next start, never in the handler.

## Module design

Twenty-five modules, grouped by subsystem; the integration layer's modules are split by owner into OpenXR integration and Varjo integration. Everything outside the integration layer is plain C++ with no headset dependency, so CI can unit-test it; only LayerDispatch, FrameHook, MaskRenderer and BenchHost touch OpenXR and Varjo. Unit tests use GoogleTest through CTest. Render tests use the WARP software D3D11 device, so they run without a GPU or headset.

| Subsystem | Module | Responsibility | Design rule | Tests |
| --- | --- | --- | --- | --- |
| Front end | ConfigEditor | Desktop app that edits every JSON file | Forms built from the JSON Schemas | UT-22 |
| Front end | HeadsetMenu | Menu inside the headset for calibration and races | Drawn by the layer on a quad layer; same forms as ConfigEditor | IT-14 |
| Front end | Calibration | Keyboard, pinch and gizmo editing of masks | Hit tests in rig space with steering applied; one action per key | UT-09, UT-10 |
| Detection | WheelInput | Steering angle from the G Pro through DirectInput | Raw axis normalised to −1 to 1 and clamped; device and axis from input.json | UT-07 |
| Detection | WheelCalibration | Hub centre, axis and rim radius from rim points | Plane fit, circle fit, then least-squares refinement | UT-20 |
| Detection | RigKinematics | Wheel pose from calibration and steering angle | Hub follows the rim, so the \~20° tilt carries over; angle × rotation range | UT-04, UT-05, UT-06 |
| Detection | Anchoring | Rig pose and the centre key | Stored against a marker, anchor or stage space, never local space | UT-11, UT-12 |
| Detection | HandMask | Capsules from hand joints | Fallback volume when joints are invalid | UT-13 |
| Detection | PoseFilter | Smooths marker and hand poses | One Euro filter, settings in pipeline.json | UT-21 |
| Detection | MaskGeometry | Meshes for mask volumes | Grow masks by inflating sizes and radii, never by pushing faces out | UT-08 |
| Varjo integration | LayerDispatch | Loader negotiation and the dispatch chain; hands the hooked calls to FrameHook; enables the extensions the layer needs | Written from the OpenXR loader spec, with OpenXR-Layer-Template as a reference; calls the layer doesn't hook go straight to the next layer; if its own setup fails, it steps aside | UT-24 |
| Varjo integration | FrameHook | What the layer does in the hooked calls: off, pass-through, masking | Any error falls back to pass-through | UT-15 |
| Varjo integration | MaskRenderer | Draws the masks for the chosen route | Alpha in the game frame or a passthrough mesh, picked in pipeline.json | UT-14 |
| OpenXR integration | GameProfiles | Per-game enable list and route | From games.json, matched by executable name; asked once per game start, never per frame | UT-17 |
| OpenXR integration | GameQuirks | What differs per game: swapchain format and sRGB, depth submitted, view configuration, OpenComposite | From games.json, behind GameProfiles; no game-specific code anywhere else | UT-17 |
| Varjo integration | BenchHost | The bench app’s own OpenXR session | Same subsystems and config as the layer | UT-23, IT-01 |
| Diagnostics | Logger | Text log, and the run health summary at session end | spdlog, async, rotating files with a size cap; info and up in production, down to trace in development; the last lines kept in a fixed ring for the crash record; summary computed from the run's samples | UT-16 |
| Diagnostics | Sampler | Memory and frame-time samples, CSV writer | Sampling costs under 0.05 ms | UT-16 |
| Diagnostics | Profiler | CPU and GPU timing zones | Tracy zones, built only into profiling builds and off unless diagnostics.json turns them on | IT-09, IT-16 |
| Diagnostics | Counters | Counters and timestamps that show each part runs: frames seen, calls per hooked function, masks drawn, pass-through fallbacks, errors | Fixed table of atomic counters with relaxed increments; QPC timestamps in a fixed ring; core counters always on, the rest behind one mode check; no allocation after load | UT-32 |
| Diagnostics | CrashReporter | Minidump and crash record on a crash in the layer or the bench, and the dump retention cap | DbgHelp MiniDumpWriteDump from a writer thread set up at load; chained unhandled-exception filter and a guard around each layer entry point; one dump per process; local only | UT-33 |
| Configuration | ConfigLoader | Loads and checks every JSON file | A file that breaks its schema is refused with the field named; last good config kept | UT-02, UT-18 |
| Configuration | ConfigStore | Where the config folder lives | %LOCALAPPDATA%\\SimRacingXR\\config, never the working directory | UT-03 |
| Configuration | RigConfig | Mask primitives (box, cylinder, torus) from rig.json | Saved and loaded without loss | UT-01 |
| Configuration | Pipeline | Builds the components pipeline.json lists | Registry by name; an unknown name fails at load with a clear error | UT-19 |

## Reused algorithms and open-source code

Most of the hard parts already exist as proven algorithms or permissive open-source code, so SimRacingXR writes the glue, not the foundations. Wheel detection needs no camera vision: the rig doesn’t move, DirectInput gives the exact steering angle, and a one-time calibration fixes the geometry.

| Subsystem | Need | Reuse | License |
| --- | --- | --- | --- |
| Varjo integration | API layer skeleton: loader negotiation, call dispatch | Written from the OpenXR loader spec; [OpenXR-Layer-Template](https://github.com/mbucchia/OpenXR-Layer-Template) is a reference only | MIT (reference only) |
| OpenXR integration | Check the layer against the OpenXR spec in every game (test only, not shipped) | Core validation and api_dump API layers from [OpenXR-SDK-Source](https://github.com/KhronosGroup/OpenXR-SDK-Source) | Apache 2.0 |
| Varjo integration | Passthrough only inside the rig | Alpha in the game frame, or a passthrough mesh layer (XR\_ANDROID\_composition\_layer\_passthrough\_mesh), which [Varjo’s mixed reality docs](https://developer.varjo.com/docs/openxr/mixed-reality) name for cockpits; try both at step 3 | Varjo runtime |
| Detection | Rig anchor | XR\_VARJO\_marker\_tracking, averaged over several frames, then frozen by the centre key | Varjo runtime |
| Detection | Hands over the game | XR\_EXT\_hand\_tracking joints as capsules; or Varjo’s depth test in a 0 to 1 m range, which needs the game’s depth buffer | Varjo runtime |
| Detection | Wheel hub, axis and radius | Plane fit by SVD, Taubin circle fit, then Levenberg–Marquardt refinement, with Eigen | MPL 2.0 |
| Detection | Rig registration from touched points | Kabsch / Umeyama rigid fit, with Eigen | MPL 2.0 |
| Detection | Smooth, low-lag poses | One Euro filter (Casiez, Roussel and Vogel, 2012) | Published algorithm |
| Detection | Visual markers, only if camera images are used | AprilTag 3 or OpenCV ArUco | BSD-2, Apache 2.0 |
| Front end | Desktop editor and headset menu | Dear ImGui | MIT |
| Front end | Move and rotate masks in 3D | ImGuizmo | MIT |
| Configuration | JSON with comments | nlohmann/json | MIT |
| Configuration | Schema checks | json-schema-validator (pboettch) | MIT |
| Configuration | C++ structs from schemas | quicktype | Apache 2.0 |
| Diagnostics | Logs | spdlog | MIT |
| Diagnostics | CPU and D3D11 GPU zones, memory (profiling builds only) | [Tracy](https://github.com/wolfpld/tracy) | BSD-3 |
| Diagnostics | Crash dumps | MiniDumpWriteDump from DbgHelp, part of Windows; no new dependency | Windows SDK |
| Tests | Unit tests | GoogleTest | BSD-3 |

Camera images would need the video pass-through data stream, a [Pro feature](https://developer.varjo.com/docs/get-started/pro-features) that OpenXR doesn’t offer; the Legacy license may cover it through the native SDK. Crashpad (Apache 2.0) and Sentry Native (MIT) are deferred for crash capture: both are built around uploading to a server and add a handler process and size, and SimRacingXR keeps crash data on the PC. Licenses without a link are from memory, so confirm each before shipping.

## Implementation phases and gates

The 11 build steps fall into four phases, and each phase ends at a gate that only opens when its tests pass. G1 and G2 are the two checkpoints from the step plan: the route decision at step 3 and the trusted bench at step 7.

*Diagram: Four phases, each closed by a gate its tests must pass (roadmap · 4 phases, 4 gates)*

### Build steps and gate checklist

Tick items as the work goes: `[ ]` not started, `[~]` in progress, `[x]` done and verified. Unit tests are written alongside each module in the step that builds it. The tests named here keep their status in the test tables below. A gate closes only when the tests it lists, and every test named in the steps before it, have passed and been recorded.

#### Phase 1: Prove the route

**Step 1: Testable baseline**

- [ ] Record the baseline commit and the Varjo Base version used for testing
- [x] Windows 64-bit CMake build with CTest and GoogleTest, runnable in CI
- [~] Keep the current bench app working as BenchHost (builds in CI; IT-01 on the rig still to run)
- [x] Repository rules and reviewer checklist (.claude/CLAUDE.md and .claude/agents/)
- [x] Shared build workflow (`.github/workflows/build.yml`)
- [ ] WARP D3D11 device for render tests

**Step 2: Bench and shared interfaces**

- [ ] Static library boundaries for the front end, detection, Varjo integration and diagnostics
- [ ] ConfigLoader and ConfigStore with the fixed config folder, and the JSON Schemas beside the JSON files
- [ ] RigConfig load and save for every primitive
- [ ] BenchHost with its own OpenXR session
- [ ] Tests: UT-23
- [ ] Record IT-01 before changing the route

**Step 3: Decide the masking route**

- [ ] LayerDispatch written from the OpenXR loader spec (OpenXR-Layer-Template as a reference), with its manifest
- [~] Development registration with the manifest's `enable_environment` variable, so the layer loads only where that variable is set until GameProfiles exists. The loader reads it from the game's own environment, so iRacing gets a launch script that sets it; never set it user-wide, which would load the layer into every OpenXR app, the bench included
- [ ] xrEndFrame hook that passes the game frame through, then cuts a hard-coded test mask
- [ ] Try alpha blend with source alpha in the game frame
- [ ] If that fails, try XR\_ANDROID\_composition\_layer\_passthrough\_mesh
- [ ] Tests: UT-14, UT-15, UT-24
- [ ] Run iRacing once with the core validation layer (the first part of IT-15)
- [ ] Run IT-03 in iRacing, then pick the route or start Plan B (IT-10)

**G1 gate**

- [ ] IT-03 passes, or IT-10 passes as the approved Plan B route
- [ ] The chosen route is set in pipeline.json and the build

#### Phase 2: Build the trusted bench

**Step 4: Configuration and pipeline wiring**

- [ ] ConfigStore and ConfigLoader finished, with schema checks
- [ ] All six JSON files and their schemas
- [ ] C++ config structs generated from the schemas
- [ ] Pipeline registry that builds only the components pipeline.json names

**Step 5: Wheel calibration and kinematics**

- [ ] WheelInput, WheelCalibration and RigKinematics, with the calibrated rotation range applied to the steering angle
- [ ] MaskGeometry inflation in rig space
- [ ] Calibration editing by keyboard, pinch and gizmo
- [ ] Tests: UT-04 to UT-10, UT-20

**Step 6: Anchoring and hand masks**

- [ ] Anchoring against a Varjo marker, spatial anchor or stage space, with one-key recentring saved
- [ ] HandMask capsules from the hand joints, with the fallback wheel and hand volume
- [ ] PoseFilter on marker and hand poses
- [ ] Tests: UT-11 to UT-13, UT-21

**Step 7: Bench vertical slice**

- [ ] BenchHost runs the wheel, masks, anchoring and hands with the same subsystems and config as the layer
- [ ] Run IT-04 to IT-07 on the XR-4 rig, saving diagnostics for every run
- [ ] Run UT-01 to UT-12 and UT-18 to UT-21

**G2 gate**

- [ ] UT-01 to UT-12, UT-18 to UT-21 and IT-04 to IT-07 pass
- [ ] The bench produces the trusted rig pose and calibration.json

#### Phase 3: Integrate the games

**Step 8: Game profiles and coexistence**

- [ ] GameProfiles entries for iRacing, LMU, ACE, AC and RaceRoom, with the per-game switch
- [ ] iRacing first, then LMU and ACE, then AC and RaceRoom through OpenComposite
- [ ] One installer
- [ ] Tests: UT-17
- [ ] Run IT-02, IT-08, IT-11, IT-13 and IT-15

**Step 9: Diagnostics and performance**

- [ ] The `mode` field in diagnostics.json and its schema, shipped set to `production`
- [ ] Logger, one-second CSV Sampler and optional Tracy CPU and GPU zones in profiling builds
- [ ] Counters: core counters always on; all counters and per-frame and per-event timestamps in development mode
- [ ] Run health summary at session end, in the format under "Proof of a working change"
- [ ] CrashReporter: writer thread, buffers and dump path set up at load; chained unhandled-exception filter; one dump per process
- [ ] CrashReporter guard around each layer entry point in LayerDispatch (with varjo-xr4-integration-dev, IF-09), and CrashReporter in the bench
- [ ] Crash record beside each dump: versions, game, runtime, layer state, faulting module, last log lines and counters
- [ ] Dump retention cap applied at start; small dumps by default
- [ ] Release builds produce PDBs, and the build keeps them with the commit
- [ ] CPU and GPU memory sampling, frame timing and missed-frame counting, as in "How it is measured"
- [ ] Tests: UT-16, UT-32, UT-33
- [ ] Run IT-09 and IT-16, and record the ST-05 and ST-06 data

**G3 gate**

- [ ] IT-02, IT-08, IT-11, IT-13 and IT-15 pass
- [ ] ST-09 passes in all five games
- [ ] Diagnostics are complete, with no missing CSV rows
- [ ] The layer is within the performance budget

#### Phase 4: Advanced tracking and release

**Step 10: Button box, footwell and front end**

- [ ] Button box detection over HID, with its mask lit on a press
- [ ] Legs and pedals mask geometry
- [ ] ConfigEditor forms from the schemas, and HeadsetMenu on a quad layer with the same forms
- [ ] Desktop and headset save paths; changes take effect as the Configuration table says
- [ ] Tests: UT-22
- [ ] Run IT-12 and IT-14

**Step 11: Release and acceptance**

- [ ] Run the remaining system tests, then the acceptance tests after full races
- [ ] Check every stakeholder requirement against its traceability row
- [ ] Produce the CPU, GPU, memory and frame-timing report
- [ ] Confirm licenses and reuse rights, the installer, signing and uninstall
- [ ] Archive the commit, Varjo Base version, CSV and evidence clips for every gate, and the PDBs for every release

**G4 gate**

- [ ] ST-01 to ST-10 and AT-01 to AT-13 pass
- [ ] Every release blocker and open issue is resolved
- [ ] The performance report is within budget, or a budget change is approved

## Development agents

Ten Claude Code agents split the work: six developers build, three agents verify, and a read-only reviewer checks every change. Each developer edits only its own folders; unit tests are written by the unit tester from the module design, not by the developer who wrote the code. When an interface changes, the owners on both sides agree it first. The agent files live in the repo under .claude/agents/ and follow the workflow and rules below.

| Agent | Job | Owns | Tests covering its work |
| --- | --- | --- | --- |
| frontend-dev | Config editor, headset menu, calibration UI, and the shared JSON configuration | src/frontend, src/config, config/, schemas/ | UT-01 to UT-03, UT-09, UT-10, UT-18, UT-19, UT-22, IT-07, IT-13, IT-14 |
| model-algorithm-dev | Wheel, button box, hand, leg and anchor models and their algorithms | src/detection | UT-04 to UT-08, UT-11 to UT-13, UT-20, UT-21, IT-04 to IT-06, IT-12 |
| diagnostics-dev | Production diagnostics (crash dumps and crash records, the capped log, the run health summary) and development diagnostics (counters, timestamps, Tracy profiling, frame-time sampling, the diagnostics CSV) | src/diagnostics (except memory/) | UT-16, UT-32, UT-33, IT-09, IT-16, ST-10 |
| memory-management-dev | CPU and GPU memory budgets, allocation tracking, GPU resource pool, leak hunting | src/diagnostics/memory, and the memory rules in every module | UT-16, IT-09, ST-06 |
| varjo-xr4-integration-dev | The layer itself (LayerDispatch, FrameHook), mask rendering, Varjo extensions, bench app, Plan B overlay | src/varjo, and varjo-openxr/ until today's bench code moves into src/ | UT-14, UT-15, UT-23, UT-24, IT-01, IT-02, IT-03, IT-06, IT-10, ST-01, ST-07, ST-08 |
| openxr-integration-dev | Gets the layer into each game's OpenXR chain and proves it correct there: registration and the installer, per-game profiles and quirks (native OpenXR and OpenComposite), layer order and coexistence, and OpenXR validation runs in every game | src/openxr, installer/, tools/openxr | UT-17, IT-02, IT-03, IT-08, IT-11, IT-15, ST-09 |
| unit-tester | Writes and runs every unit test from the module design | tests/unit, tests/results/unit.csv | UT-01 to UT-24, UT-32, UT-33 |
| integration-tester | Rig checklists and harnesses for integration and system tests; records results | tests/integration, tests/system, tests/results/integration.csv | IT-01 to IT-16, ST-01 to ST-10 |
| performance-report-generator | Turns diagnostics CSVs into the CPU, GPU and memory report against the budgets | tools/perf, reports/perf | ST-05, ST-06 |
| reviewer | Reviews every change against the rules, interfaces, budgets and traceability; read-only | nothing | All changes |

### Agent dependencies

An arrow points from an agent to the agent whose work it needs, labelled with the interface it goes through. Every developer also reads its settings through IF-06 and logs through IF-09; the diagram draws those two only where they are the main link.

```mermaid
flowchart TB
  subgraph DEV[Developers]
    OX[openxr-integration-dev]
    VX[varjo-xr4-integration-dev]
    MA[model-algorithm-dev]
    MM[memory-management-dev]
    FE[frontend-dev]
    DG[diagnostics-dev]
  end
  VX -->|IF-10 profiles, quirks| OX
  OX -->|IF-10 layer DLL| VX
  VX -->|IF-02, IF-04| MA
  VX -->|GpuResourcePool| MM
  VX -->|IF-07, IF-08| FE
  OX -->|IF-06| FE
  MA -->|IF-06| FE
  MA -->|IF-09| DG
  MM -->|IF-09| DG
  FE -->|IF-09| DG
  DG -->|IF-06| FE
  UT[unit-tester] -.->|module design| DEV
  IT[integration-tester] -.->|IT and ST runs| DEV
  PR[performance-report-generator] -.->|CSV| DG
  PR -.->|CSV| MM
  PR -.->|recorded runs| IT
  RV[reviewer] -.->|every change| DEV
```

| Layer | Agent | Needs work from | Through |
| --- | --- | --- | --- |
| 1 | frontend-dev | diagnostics-dev | IF-09: ConfigLoader logs a refused file |
| 1 | diagnostics-dev | frontend-dev | IF-06: diagnostics.json |
| 2 | memory-management-dev | diagnostics-dev, frontend-dev | IF-09: memory samples go into the diagnostics CSV; IF-06 |
| 2 | model-algorithm-dev | frontend-dev, diagnostics-dev | IF-06: rig.json, calibration.json, input.json, pipeline.json; IF-09 |
| 3 | openxr-integration-dev | varjo-xr4-integration-dev, frontend-dev, diagnostics-dev | IF-10: the layer DLL and manifest it registers and validates in each game; IF-06: games.json; IF-09 |
| 3 | varjo-xr4-integration-dev | openxr-integration-dev, model-algorithm-dev, memory-management-dev, frontend-dev, diagnostics-dev | IF-10: GameProfiles and GameQuirks say whether the layer is on and what the game submits; IF-02 and IF-04: hand joints and marker poses go into detection, mask volumes come back; GpuResourcePool for its GPU textures and buffers; IF-07: components built by the Pipeline; IF-08: the layer draws HeadsetMenu and picks up config changes; IF-09: CrashReporter's guard around each layer entry point |
| Verify | unit-tester | every developer's module design | Module design table |
| Verify | integration-tester | all six developers, once the bench (IT-01) or the layer (IT-02) runs | IF-01 to IF-10 |
| Verify | performance-report-generator | diagnostics-dev and memory-management-dev for the CSV, integration-tester for the recorded runs | The CSV in "How it is measured" |
| Verify | reviewer | every change | Rules for all code |

The layers say what a module needs before it can be finished, not the order of work. The build steps still start with the Varjo route spike on a hard-coded mask (step 3), and diagnostics is finished at step 9. frontend-dev and diagnostics-dev need each other only through IF-06 and IF-09, and openxr-integration-dev and varjo-xr4-integration-dev only through IF-10, so once those interfaces are agreed each pair builds in parallel. Before a module in a higher layer is finished, the interfaces it uses are agreed with the owners below it.

### Workflow for a change

1. The owning developer agent makes the change in its own folders, with Qwen typing the code (see "Code typed by Qwen"), and lists the requirement and test IDs it serves.
2. unit-tester writes or updates the unit tests and runs them all.
3. For a change in behaviour, the change is run (on the rig for rig work), and the PR gets its proof: screenshots in the description and the run log committed (see "Proof of a working change").
4. reviewer reviews the diff and the proof. Findings, including missing proof, go back to the owner as a PR comment, and you decide whether to merge. reviewer never approves; when the proof check passes, the final review is yours.
5. For rig work, integration-tester updates the test checklist and records the result.
6. At each gate, performance-report-generator builds the report from the run's CSVs.

A change that crosses two owners' folders starts with the interface (IF-xx) agreed between them. A developer that needs something in another owner's folder describes it and stops.

### Code typed by Qwen

The developer agents plan and review; a local Qwen model, run through Ollama, types the code. Nothing in a Qwen run goes to Anthropic or any cloud service: requests go to `OLLAMA_URL` (by default `http://localhost:11434`) and the model `QWEN_MODEL` (by default `qwen-cc`).

1. The owning developer agent writes the step: the plan file and step number (plans go in `docs/plan/`), the files to touch inside its own folders, the signatures, the requirement and test IDs, and the tests that must pass.
2. It runs `bash scripts/qwen-do.sh <role> "<task>"` (`pwsh scripts/qwen-do.ps1 <role> "<task>"` on Windows) with a Bash timeout of 1800000 ms, one step per call. Qwen reads .claude/CLAUDE.md and the agent's file, types the change, builds and tests with CMake and CTest where the machine can (the Mac cannot build the D3D11 code; the Windows CI does), and commits on the current branch as `<role>: <message> (<IDs>)`.
3. The agent reads `git diff HEAD~1`, not whole files, and checks it against the step, its folders and the rules below. If something is wrong it runs qwen-do again with exact fix instructions (file, line, what is wrong, what it should be), at most three rounds, then stops and asks you. It fixes only tiny things (three lines or fewer) itself. It reads `.qwen/last-run.log` (not committed) only when the summary shows an error.
4. Fallback to Claude: qwen-do first checks that Ollama answers and has the model. If not, it changes nothing, prints `qwen-do: FALLBACK` and exits with code 3, and the agent writes the step itself with Claude, as before Qwen, with the same commits, and says in its summary that Claude typed it. Qwen is never required: you can also tell an agent to write a step itself at any time. In a sandboxed session localhost may be blocked, which also shows as FALLBACK; run qwen-do outside the sandbox to use Qwen.
5. The rest of the workflow is unchanged: unit-tester writes and runs the unit tests from the module design, reviewer reviews, and a change in behaviour carries its proof.

`/build <feature>` (.claude/commands/build.md) runs steps 1 to 3 for a whole feature, after you approve the plan.

### Rules for all code

The system requirements already set most of the rules: nothing tunable in the source and all wiring in pipeline.json (SR-14 and Configuration), only features free on the XR-4 (SR-06), the CPU, GPU and memory budgets (SR-07, SR-08), and pass-through on any error (SR-11). On top of those:

- A new setting needs a schema change too.
- A feature that needs a Varjo Base Pro license gets a note in this plan before it is used.
- No allocation on the per-frame path after warm-up, on the CPU or the GPU.
- Commit messages and change summaries name the requirement and test IDs they serve, for example `SR-03, UT-06`. Branch, commit and pull request names carry the agent's role (see .claude/CLAUDE.md).
- Check a library's license before adding it, and add it to the reuse table.
- Diagnostics never take the game down: a diagnostics failure drops its sample and carries on, and nothing in diagnostics throws out of a layer entry point (SR-11, SR-16).
- A PR that changes behaviour carries proof that it works: screenshots and a committed run log. The `proof` check on GitHub comments on the pull request when either is missing. A PR that changes only documentation (`.md` and `.txt` files) or test scripts (`tests/`) needs neither.


### Target folder layout

```
src/frontend/            ConfigEditor, HeadsetMenu, Calibration
src/config/              ConfigLoader, ConfigStore, RigConfig, Pipeline
src/detection/           WheelInput, WheelCalibration, RigKinematics, Anchoring, HandMask, PoseFilter, MaskGeometry
src/diagnostics/         Logger, Profiler, FrameSampler, Counters, CrashReporter
src/diagnostics/memory/  MemorySampler, AllocationTracker, GpuResourcePool
src/varjo/               LayerDispatch, FrameHook, MaskRenderer, BenchHost
src/openxr/              GameProfiles, GameQuirks
installer/               Layer registration and install
config/                  Default JSON files
schemas/                 JSON Schemas
tests/unit/  tests/integration/  tests/system/  tests/results/
tools/perf/  tools/openxr/  reports/perf/
```

Today's code (the helloxr sample with RigConfig, D3D11RigScene, RigCalibration and HandGestures) moves into this layout as each part is worked on. Until a part moves, the legacy bench in `varjo-openxr/` belongs to varjo-xr4-integration-dev; a part that moves goes to the owner of its new folder. Repo-level files (`README.md`, `.gitattributes`, `.github/`, `docs/`, `.claude/CLAUDE.md`) belong to no agent: an agent changes one in its own commit when its work needs it (a status in the plan, a build step in CI), and the person driving the agents approves the change in review. The Windows build workflow (`.github/workflows/build.yml` and `.github/scripts/`) is kept in step with the CMake projects by varjo-xr4-integration-dev, which owns the code it builds, and the unit test steps by unit-tester.

## Unit tests

Twenty-six unit tests cover the modules and run in CI on every commit, with no headset. The first run, in Windows CI on a5b9dfc, covered UT-15 and UT-24: both are Blocked, since what exists passed but one part of each waits on code that isn't written yet (tests/results/unit.csv has the detail). 0 of 26 passed. UT-25 to UT-31 are held for rows proposed on other branches. Record the commit and set Status after each run.

| ID | Module | Check | Pass when | Status |
| --- | --- | --- | --- | --- |
| UT-01 | RigConfig | Save, then load every primitive type in rig.json | Config identical | Not run |
| UT-02 | ConfigLoader | Load a file that isn’t valid JSON | Error logged, last good config kept | Not run |
| UT-03 | ConfigStore | Resolve the config folder from two working directories | Same absolute path | Not run |
| UT-04 | RigKinematics | Derive the hub axis from a rim tilted −0.35 rad | Axis within 0.1° of the rim normal | Not run |
| UT-05 | RigKinematics | Move the rim 50 mm | Hub centre moves 50 mm with it | Not run |
| UT-06 | RigKinematics | Steering −1, 0, 1 with a 900° range | −450°, 0°, 450° about the hub axis | Not run |
| UT-07 | WheelInput | Raw axis at min, centre, max and out of range | −1, 0, 1, clamped | Not run |
| UT-08 | MaskGeometry | Inflate a box and a cylinder by 10 mm | Closed mesh, sizes grow 20 mm, no gaps at edges | Not run |
| UT-09 | Calibration | Pinch a rim point with the wheel turned 90° | Rim is grabbed | Not run |
| UT-10 | Calibration | Check the key map in input.json | No key bound to two actions | Not run |
| UT-11 | Anchoring | Shift local space the way a recentre does | Rig world pose unchanged | Not run |
| UT-12 | Anchoring | Press the centre key, save, reload | Same rig pose within 0.1 mm | Not run |
| UT-13 | HandMask | 26 valid joints, then all joints invalid | Capsules, then the fallback volume | Not run |
| UT-14 | MaskRenderer (WARP) | Draw a box mask into a test image | Alpha 0 inside, unchanged outside | Not run |
| UT-15 | FrameHook | Disable the layer, then inject a renderer error | Frame passed through unchanged both times | Blocked (a5b9dfc) |
| UT-16 | Sampler, Logger | Write 10 samples and 10 log lines, then end the session | Fixed CSV header and columns; all lines in the log; a health summary whose values match the samples | Not run |
| UT-17 | GameProfiles, GameQuirks | iRacingSim64DX11.exe listed in games.json with its quirks, unknown.exe not | Only listed games enabled; the listed game's quirks come back as written | Not run |
| UT-18 | ConfigLoader | Load a file that breaks its schema | Refused; the error names the field | Not run |
| UT-19 | Pipeline | pipeline.json with one known and one unknown component | Known one built; load fails naming the unknown one | Not run |
| UT-20 | WheelCalibration | Fit 12 rim points with 1 mm noise | Centre within 1 mm, axis within 0.2° | Not run |
| UT-21 | PoseFilter | Still pose with jitter, then a fast move | Jitter cut at rest; lag under 1 frame at speed | Not run |
| UT-22 | ConfigEditor | Build forms from every schema | Every schema field gets a control | Not run |
| UT-23 | BenchHost | Create the bench reference spaces with foveated rendering off, then on, then with each creation failing | VIEW space valid both times; combined-eye gaze space only when on; a failure returns its error with every handle null and nothing leaked | Not run |
| UT-24 | LayerDispatch | Negotiate with a mock loader, call a function the layer doesn't hook, ask for an extension the mock runtime lacks, then make the layer's own setup fail | Negotiation succeeds; the call reaches the next layer unchanged; the missing extension isn't enabled and is logged; after the failure every call passes straight through | Blocked (a5b9dfc) |
| UT-29 | LayerRegistration | Parse good and broken layer manifests, then query, register and unregister against a fake registry: empty, this manifest on or off, another copy, a case-only difference, an unreadable key | Right state each time; a bad manifest, a missing DLL or a missing enable variable changes nothing; after registering exactly one SimRacingXR entry is left, set to 0; other layers untouched | Not run |
| UT-30 | SystemStatus | Through a fake system probe: a working rig, then each of Varjo processes, active runtime, VarjoLib, Varjo Base version and the layer log missing or unreadable | Each of the five status lines gives the state and colour its README names; no probe failure throws | Not run |
| UT-31 | LauncherLogic | Build the bench's environment with and without the layer, quote its command line, pick the headlines from status states, and check a run log before writing it | Layer variables set only in the child's sorted block; arguments read back unchanged; headlines match the states; a stale or no-layer log asks first | Not run |


## Integration tests

Sixteen integration tests join the subsystems one interface at a time on the real rig. IT-03 is the step 3 checkpoint that decides the route. None has run yet: 0 of 16 passed.

| ID | Interface | Setup | Pass when | Status |
| --- | --- | --- | --- | --- |
| IT-01 | IF-02 | Bench on the XR-4 with the rig loaded | Rig drawn; cutouts show passthrough | Not run |
| IT-02 | IF-01, IF-10 | Layer registered, iRacing started, empty mask | Layer loads; game image unchanged | Not run |
| IT-03 | IF-01, IF-02, IF-10 | Layer cuts one hard-coded box in iRacing | Real hands visible through the box while driving | Not run |
| IT-04 | IF-03 | Bench, wheel turned lock to lock | Mask rim stays on the real rim | Not run |
| IT-05 | IF-04 | Marker on the rig, centre key pressed, then recentre in Varjo Base | Mask doesn’t move | Not run |
| IT-06 | IF-02 | Hands on and off the wheel, on the bench and in iRacing | Capsules follow the hands; fallback volume when tracking drops | Not run |
| IT-07 | IF-06 | Calibrate on the bench, then start iRacing | Same mask placement in the game | Not run |
| IT-08 | IF-01 | iRacing with SimHub and Crew Chief running | No crash or lost input over 30 min | Not run |
| IT-09 | IF-09 | iRacing session with diagnostics on | CSV row every second, no gaps; Tracy connects | Not run |
| IT-10 | Plan B | Native overlay with blend control masks over iRacing, only if IT-03 fails | Hands visible; no license notification | Not run |
| IT-11 | IF-01 | Assetto Corsa and RaceRoom through OpenComposite | Layer loads; mask works | Not run |
| IT-12 | IF-05 | Press each button on the button box | Its mask lights up | Not run |
| IT-13 | IF-06, IF-07 | Switch the angle source or render route in pipeline.json, restart iRacing | The new pipeline runs, no rebuild | Not run |
| IT-14 | IF-08 | Change a mask size in the desktop editor, then in the headset menu | JSON saved; change visible in the game | Not run |
| IT-15 | IF-01, IF-10 | Each game with the Khronos core validation layer after SimRacingXR in the chain | No validation error from SimRacingXR; the API layer order is recorded | Not run |
| IT-16 | IF-06, IF-09 | Fixed iRacing run in production mode, then development mode, then production again, switched in diagnostics.json | Production: info log, core counters and summary only, no CSV, hook time within noise of the plain layer; development: counters and timestamps in the log and summary, a CSV row every second, added cost ≤ 0.05 ms per frame; each switch takes effect on save | Not run |

## System and acceptance tests

System tests measure the whole tool in a game against the system requirements; acceptance tests are you, in the car, signing off each stakeholder requirement after a race. None has run yet.

### System tests

| ID | Proves | Scenario | Pass when | Status |
| --- | --- | --- | --- | --- |
| ST-01 | SR-01, SR-05 | 30-min iRacing race with wheel, hand and button box masks | Passthrough only inside masks for the whole race | Not run |
| ST-02 | SR-02 | Touch marked points on the rim and compare with the mask edge | Error ≤ 10 mm | Not run |
| ST-03 | SR-03 | Slow and fast lock-to-lock sweeps | Angle error ≤ 2°, no visible lag | Not run |
| ST-04 | SR-04 | Lean, turn your head, recentre, take the headset off and on | Mask shift ≤ 5 mm | Not run |
| ST-05 | SR-07 | Fixed iRacing run, layer off, then on | Overhead within budget; 90 FPS held | Not run |
| ST-06 | SR-08 | 60-min soak in iRacing | Memory within budget and flat | Not run |
| ST-07 | SR-11 | Cover the cameras, hide the marker, stop hand tracking mid-race | Game image never black or frozen | Not run |
| ST-08 | SR-06 | Full session with every feature in use | No Varjo Base license notification | Not run |
| ST-09 | SR-09 | Start iRacing, LMU, ACE, AC and RaceRoom | Mask works in each game | Not run |
| ST-10 | SR-16 | Test build of the layer with a fault trigger: fault inside a hook in iRacing, then crash the bench, then repeat past the dump cap | One dump and record per crash; each dump symbolises against the release PDBs to the faulting function; after the hook fault the game keeps running with its frame passed through; the game's own crash handling is unchanged; dumps stay at the cap; nothing sent over the network | Not run |

### Acceptance tests

| ID | You confirm after a race | Status |
| --- | --- | --- |
| AT-01 | Hands visible on the wheel all race | Not run |
| AT-02 | Wheel rim visible and turning with you | Not run |
| AT-03 | One press of the centre key holds for the whole session | Not run |
| AT-04 | No license notification in normal use | Not run |
| AT-05 | iRacing feels as smooth as without the tool | Not run |
| AT-06 | Works in iRacing, LMU and ACE | Not run |
| AT-07 | One bench calibration serves every game | Not run |
| AT-08 | Button box visible when you look at it | Not run |
| AT-09 | SimHub and Crew Chief run as usual, no extra steps | Not run |
| AT-10 | Installer and per-game switch work | Not run |
| AT-11 | Legs and pedals visible in the footwell | Not run |
| AT-12 | Works in AC and RaceRoom | Not run |
| AT-13 | A change in a JSON file took effect without a rebuild | Not run |

## CPU and GPU memory and performance

No memory or timing data exists yet. The layer logs its own numbers, and the table below holds the budget and the measured result for each metric. The budgets are proposals: 256 MB of VRAM is under 1% of the RTX 5090’s 32 GB and leaves room for a full-resolution mask target per eye.

| Metric | Budget | Measured | Run (commit, date) | Status |
| --- | --- | --- | --- | --- |
| CPU: private bytes added to the game | ≤ 100 MB |  |  | Not run |
| CPU: growth over 60 min after warm-up | ≤ 2 MB |  |  | Not run |
| CPU: hook time per frame, 99th percentile | ≤ 0.3 ms |  |  | Not run |
| GPU: dedicated VRAM added | ≤ 256 MB |  |  | Not run |
| GPU: VRAM growth over 60 min | 0 MB |  |  | Not run |
| GPU: mask draw per frame, both eyes, 99th percentile | ≤ 0.5 ms |  |  | Not run |
| Missed frames at 90 Hz | No more than with the layer off |  |  | Not run |

### How it is measured

1. CPU memory: the layer samples the game process’s private bytes and working set once a second with GetProcessMemoryInfo. Added memory = the run with the layer on minus the same run with it off.
2. GPU memory: the layer reads the process’s dedicated VRAM once a second with IDXGIAdapter3::QueryVideoMemoryInfo. It also adds up every texture and buffer it creates itself. Task Manager’s dedicated GPU memory per process is the cross-check.
3. Time per frame: QueryPerformanceCounter around the xrEndFrame hook for CPU; D3D11 timestamp queries around the mask draw for GPU.
4. Missed frames: the layer counts frames whose display time skips a 90 Hz interval.
5. Each run uses the same car, track and graphics settings: 5 min warm-up, then 20 min of samples. The soak test (ST-06) runs 60 min.

Every run writes one row a second in this format, and each soak run’s memory over time gets charted from it:

```csv
time_s,commit,game,layer_on,cpu_private_mb,cpu_working_set_mb,gpu_dedicated_mb,gpu_layer_alloc_mb,hook_cpu_ms,mask_gpu_ms,missed_frames
```

## Traceability and test management

Every stakeholder requirement traces through a system requirement to the tests that prove it. Unit tests trace to modules (see Module design), not to these rows.

| Stakeholder | System | Integration | System test | Acceptance |
| --- | --- | --- | --- | --- |
| UR-01 Hands | SR-01, SR-05 | IT-03, IT-06 | ST-01 | AT-01 |
| UR-02 Wheel | SR-01, SR-02, SR-03 | IT-04 | ST-02, ST-03 | AT-02 |
| UR-03 Centre key | SR-04 | IT-05 | ST-04 | AT-03 |
| UR-04 No Pro license | SR-06 | IT-10 | ST-08 | AT-04 |
| UR-05 90 FPS | SR-07, SR-08, SR-11, SR-15, SR-16 | IT-09, IT-16 | ST-05, ST-06, ST-07, ST-10 | AT-05 |
| UR-06 iRacing, LMU, ACE | SR-09 | IT-02, IT-15 | ST-09 | AT-06 |
| UR-07 Calibrate once | SR-10 | IT-07 |  | AT-07 |
| UR-08 Button box | SR-01 | IT-12 | ST-01 | AT-08 |
| UR-09 SimHub, Crew Chief | SR-11, SR-13, SR-16 | IT-08, IT-16 | ST-07, ST-10 | AT-09 |
| UR-10 Install, per game | SR-12 | IT-02 |  | AT-10 |
| UR-11 Footwell | SR-01 |  | ST-01 | AT-11 |
| UR-12 AC, RaceRoom | SR-09 | IT-11 | ST-09 | AT-12 |
| UR-13 JSON config | SR-14, SR-15 | IT-13, IT-14, IT-16 |  | AT-13 |

### When each level runs

- Unit tests: every commit, on a Windows CI runner.
- Integration tests: on the rig before each gate.
- System tests: at each gate, with the diagnostics CSV saved.
- Acceptance tests: at release, after a full race.
- A failed test blocks its gate. Each failure gets an issue with the test ID, commit, CSV and a short clip; a fix reruns that test and its whole level.

### Proof of a working change

Every pull request that changes behaviour (code, config, schemas, installer) carries proof that it works. A documentation change never needs proof: a pull request that changes only documentation (any `.md`, `.txt`, `.doc` or `.docx` file, wherever it lives, and anything under `docs/`), developer scripts (anything under `scripts/`, such as qwen-do), test scripts (anything under `tests/`), `.claude/`, `.github/` or recorded results needs no screenshots and no run log.

1. **Screenshots** in the pull request's Proof section: the change working, in the headset view, the game or the bench, as fits the change. A short clip counts.
2. **A run log**, committed in the pull request at `tests/results/runs/<branch>.log`, with every `/` in the branch name replaced by `-`. It is the log of a run of the pull request's code, and it ends with the run health summary below. A rerun replaces the file. The owning developer commits the log for its own pull request, so `tests/results/runs/` is the one folder every developer may write to.

The `proof` check (`.github/workflows/pr-proof.yml`) runs on every pull request. It fails, and comments on the pull request with what is missing, when there's no image or clip in the description, no run log at that path, or a log without the summary or with `result=FAIL`. reviewer checks the same, plus that the log's commit is the pull request's code and that the numbers are real. Neither blocks the merge: the comment tells you what is missing, and the final review and the merge are yours.

The Logger writes the summary at session end from the run's own samples (IF-09), in both diagnostics tiers. Values come from the same samples the diagnostics CSV holds; in production mode no CSV is written and `csv_rows` reads `n/a`. The budgets are the ones under "CPU and GPU memory and performance":

```text
=== SimRacingXR run health ===
commit=3698513 branch=varjo-xr4-integration-dev/example date=2026-12-17T08:30:00Z
target=iRacing varjo_base=4.10 duration_s=1500 warmup_s=300
layer_loaded=yes state=masking
mode=development frames_seen=135000
errors=0 passthrough_fallbacks=0 crash=no clean_shutdown=yes
hook_cpu_ms_p99=0.21 budget=0.30 PASS
mask_gpu_ms_p99=0.34 budget=0.50 PASS
missed_frames=3 baseline=3 PASS
cpu_private_growth_mb_per_h=0.4 budget=2 PASS
gpu_dedicated_growth_mb=0 budget=0 PASS
csv_rows=1500 expected=1500 gaps=0 PASS
openxr_validation_errors=n/a
result=PASS
```

| Indicator | Shows | From |
| --- | --- | --- |
| layer_loaded, state | The layer (or the bench) started and reached its working state | FrameHook state (SR-09) |
| mode, frames_seen | Which diagnostics tier ran; the layer saw the game's frames (about duration_s × 90) | Counters (SR-15) |
| errors, passthrough_fallbacks, crash, clean_shutdown | Nothing broke; any fallback to pass-through has its cause in the log above; a crash names its dump and record | Logger, CrashReporter (SR-11, SR-16) |
| hook_cpu_ms_p99, mask_gpu_ms_p99 | Time per frame within budget | FrameSampler (SR-07) |
| missed_frames | No more missed 90 Hz frames than the baseline run with the layer off | FrameSampler (SR-07) |
| cpu_private_growth_mb_per_h, gpu_dedicated_growth_mb | Memory stays flat after warm-up | Memory sampling (SR-08) |
| csv_rows | The diagnostics CSV has a row every second, or `n/a` in production mode | Sampler (IT-09) |
| openxr_validation_errors | Errors the core validation layer reports for SimRacingXR, or `n/a` when the run didn't have it in the chain | tools/openxr (IT-15) |
| result | PASS only when every line above passes | Logger |

Until the Logger exists (step 9), the run log is the app's console output from the run, followed by the summary with every indicator the code can't measure yet written as `n/a`. `result=PASS` then means that the indicators it does show all pass and that the screenshots show the change working.

### Test environment

- PC gunner2379: RTX 5090, Ryzen 7 7800X3D.
- Varjo XR-4 on the Legacy license; the Varjo Base version is recorded with every run, since features added after 4.10 aren’t covered.
- Logitech G Pro wheel, Reaperware button box, Simagic P-HPR, SimHub, Crew Chief.
- Games: iRacing, Le Mans Ultimate, Assetto Corsa EVO, Assetto Corsa through Content Manager and OpenComposite, RaceRoom.
- CI: GitHub Actions on the `windows-latest` runner (Visual Studio, x64). Every push builds the bench and the layer and runs the unit tests in Debug and Release (`.github/workflows/build.yml`); integration and system tests run on gunner2379.

### Open questions

- Do the proposed targets hold: 10 mm rim error, 2° angle, 5 mm shift, 100 MB CPU, 256 MB VRAM?
- Which Varjo Base version gets pinned for testing?
- Does hand tracking work outside OpenXR, for Plan B?
- Does iRacing submit a depth buffer, so Varjo’s depth test could stand in for hand capsules?
- Does the passthrough mesh layer work when added by an API layer inside the game’s session?
- Does GpuResourcePool, between the Varjo integration and memory management, need its own IF-xx and integration test? The interface table has none yet.
- Does BenchHost's own session with the Varjo OpenXR runtime (reference spaces, swapchains) need its own IF row? IF-01 covers only the game and the layer.
