# SimRacingXR_Launcher

Owner: frontend-dev. Milestone M1: the bench runs on the Varjo XR-4 with our OpenXR API layer loaded. Plan IDs: IF-09 (status and run log from diagnostics), IF-10 (layer registration and the per-process enable variable), IT-01 (bench with the layer), and groundwork for the ConfigEditor (same Dear ImGui Win32 + D3D11 setup). Milestone M3 adds the Test mask panel (SR-14, IT-03); M4 turns it into the Layer mode panel and adds the Masks (rig.json) panel (SR-14, IF-06, IF-08).

A small window that shows at a glance whether the **Varjo XR-4** is running and whether **SimRacingXR** is running, registers the layer, starts the bench with or without it, sets the layer's mode, edits the masks in rig.json (which wheel and button box are fitted, each mask on or off, its size, tilt, position, margin, soft edge and blend) while the game runs, and writes the run log a pull request carries.

## Where it looks

It finds everything relative to its own exe, in the release bundle layout. The bench and manifest paths are shown and can be edited in the window.

```
SimRacingXR_Launcher.exe, srxr_runlog.exe
bench\SimRacingXR.exe
layer\SimRacingXR_Layer.dll, SimRacingXR_Layer.json, .pdb
scripts\*.ps1
```

Per-user data goes under `%LOCALAPPDATA%\SimRacingXR` (the temp folder when LOCALAPPDATA is unset, as the layer does), never the working directory:

| File | What |
| --- | --- |
| `bench\` | The bench's working directory (it writes `rig_calibration.txt` there) |
| `logs\bench-console.log` | The bench's stdout and stderr, truncated at each start; the run before is kept as `bench-console.prev.log` (if that move fails twice, 250 ms apart, a warning says the previous log is overwritten) |
| `logs\SimRacingXR_Layer.log` | The layer's own log (written by the layer, read here) |
| `logs\run-YYYYMMDD-HHMMSS.log` | Run logs written by the launcher (UTC time stamp) |
| `config\test-mask.cfg` | The layer's mode and bootstrap settings; the Layer mode panel writes its `mode` key (`.bak`: an unreadable one it replaced; `.tmp`: a write in progress) |
| `config\rig.json` | The masks, written by the Masks panel (`.bak`: the file Replace with defaults replaced; `.tmp`: a write in progress). Always under `%LOCALAPPDATA%`, as the layer reads it (ConfigStore): no temp folder fallback |

It reads the Layer mode panel's defaults (`testMaskPanel`) and the Masks panel's slider ranges (`rigMaskPanel`) from `launcher.json`, looked for where srxr looks: `%LOCALAPPDATA%\SimRacingXR\config\launcher.json`, then `config\launcher.json` beside the exe (the build puts srxr's copy there). A copy without the section is skipped for the next (each section on its own), so an older personal copy doesn't hide the bundled one; a broken copy is refused, not skipped.


## The window, top to bottom

### 1. Status

Refreshed every second on a worker thread; the UI never waits for it. It **never opens an OpenXR session**: Varjo runs one OpenXR app at a time, and a status check must not take that slot.

- **Headlines.** "Varjo XR-4: running" is green only when Varjo Base runs and the headset is Connected; "Varjo XR-4: not running" is red when Varjo Base doesn't run or Varjo reports no headset; anything partly known is amber "Varjo XR-4: can't confirm". "SimRacingXR: bench running with layer active" (green), "SimRacingXR: bench running, layer not seen" (amber), "SimRacingXR: not running" (red); also amber "SimRacingXR: bench not running, layer active in another app" and "SimRacingXR: can't tell".
- **Five lines** from diagnostics' SystemStatus, each with a green, amber or red dot: Varjo Base, OpenXR runtime, Headset, Bench app, SimRacingXR layer. See `src/diagnostics/README.md` for what each state means.
- **Varjo Base version** and where it came from (uninstall entry or a file version).
- **Layer timing** when the layer is active: fps, wait p99, layer p99, missed frames.

### 2. Layer registration (IF-10)

Shows the manifest path, the registration state (`NotRegistered`, `RegisteredHere`, `RegisteredDisabled`, `RegisteredElsewhere`, `QueryFailed`), the registered path, and any other SimRacingXR entries. Warns in amber when the manifest has no `enable_environment` (the layer would load into every OpenXR app), when its `library_path` finds no DLL, or when the enable or disable variable is set user-wide or machine-wide.

| Button | What it does |
| --- | --- |
| **Register layer** | Registers this manifest under `HKCU\Software\Khronos\OpenXR\1\ApiLayers\Implicit` (DWORD 0) and removes every other `SimRacingXR_Layer.json` entry. Refuses an invalid manifest, a missing DLL, or a manifest without `enable_environment`. No admin rights needed. |
| **Unregister** | Removes this manifest's entry. |
| Unregister all copies | Shown only when other copies are registered: removes every `SimRacingXR_Layer.json` entry. |

Errors show in red under the buttons.

### 3. Bench (IT-01)

| Control | What it does |
| --- | --- |
| **Start with layer** | Starts the bench with the manifest's enable variable set to 1 and its disable variable removed, **in the bench's own environment only** (never the launcher's, never user-wide). Refuses when the manifest can't be read. Warns when the layer isn't registered here. |
| **Start without layer** | The comparison run: the enable variable removed and the disable variable set to 1, for the bench only. |
| **Loader debug log** | Also sets `XR_LOADER_DEBUG=info` for the bench, so the OpenXR loader writes which API layers it loads, in order, into the bench console log. |
| Bench arguments | Passed to the bench as typed, e.g. `--use-hands`. |
| Quit bench (send Esc) | Sends Esc to the bench's console, as if pressed there: the bench quits cleanly and the layer logs "OpenXR instance destroyed (ok)". |
| **Force stop (no clean shutdown)** | `TerminateProcess` on the bench this launcher started, never any other process. The layer can't write its shutdown line, so the run log's clean shutdown fails. |

**Quit the bench with Esc in its console window for a clean run.** The bench reads its keys (Esc quits; V, P, A, D) from a console, so the launcher gives it a console window that passes keys to it and says where its output goes. Closing that window ends the bench without a clean shutdown; the launcher itself is not attached to it. If Windows can't give the launcher that console, the bench is started with a console window of its own and no redirection, so its keys still work; its output then stays in that window, and the launcher warns that `bench-console.log` holds only the header and the exit code that time. (It is never started with redirected output and no console input: it could not get Esc and could not quit cleanly.)

The bench runs in `%LOCALAPPDATA%\SimRacingXR\bench`. Its stdout and stderr go to `bench-console.log` through one inherited file handle; the bench inherits nothing else from the launcher except its console input. The log starts with the same `# ...` header as `installer/dev/Start-BenchWithLayer.ps1` and ends with `# exit code N` when the bench exits.

Two read-only boxes show the last 30 lines of the bench console log and of the layer log.

### 4. Layer mode (test-mask.cfg; M3, SR-14, IT-03)

Writes the `mode` key of `%LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg` (format and keys: `src/varjo/FrameHook/MaskSettings.h`): **off**, **passthrough** or **mask** (mask cuts rig.json's masks into the game's frames). **Mode needs a game restart.** Reload from file reads the file again.

Since M4 the M3 box sliders (hole size, width, height, depth, pitch, roll, yaw, position) are **removed**: the layer ignores `box_center_m`, `box_size_m` and `box_rotation_deg` while rig.json holds the masks, so sliders for them would move nothing. They were removed rather than kept under a collapsed "legacy" node because the only case the layer still uses them, no config folder at all (LOCALAPPDATA unset), is one the launcher can't fix either, and a dead control on the rig invites a wrong test. The box keys already in the file are kept and written back unchanged, so a person can still edit them by hand for that case. launcher.json's `testMaskPanel.ranges` are still read and checked (UT-36) but no longer drawn; they go when the section is next reworked.

The write works as in M3: the file is read as it is now, only the four managed lines are rewritten (the box values as read), every other line is kept byte for byte, and the file is replaced atomically (`test-mask.cfg.tmp`, `MoveFileExW`, retried on a sharing violation). An unreadable file is shown in amber and, at the first mode change, kept as `test-mask.cfg.bak` and replaced by a new one. A key the launcher doesn't know is kept and shown as a warning. `SRXR_MASK_*` environment variables in the game's environment win over the file.

### 5. Masks (rig.json; M4, SR-14, IF-06, IF-08)

Edits `%LOCALAPPDATA%\SimRacingXR\config\rig.json`, the file the layer takes its masks from (format: [src/config/README.md](../../config/README.md)). The layer watches it and applies a change while the game runs, at its next check (`live_reload_ms` in test-mask.cfg, 250 ms by default), when Mode is mask.

| Control | rig.json field | What it does |
| --- | --- | --- |
| Rig | `active_rig` | Shown, not editable; other rigs in the file are kept as they are. |
| **Wheel fitted**, **Button box fitted** | `active_wheel`, `active_button_box` | The active rig's wheels (button boxes) and "(none)". Only the fitted one's masks are listed and drawn. |
| Mask list: checkbox | `enabled` | On: the layer draws it. Off: kept in the file, not drawn. Every mask of the rig, the fitted wheel and the fitted button box, in the order the layer draws them. Click a name to select it. |
| **Hole size** | the shape's sizes | Grows or shrinks the selected mask uniformly, percent of its base sizes (25 % to 300 % by default); as M3, the file holds only base x factor, and selecting a mask starts it at 100 %. |
| Width, Height, Depth (box); Radius, Length (cylinder); Major radius, Minor radius (torus) | `size_m`; `radius_m`, `length_m`; `major_radius_m`, `minor_radius_m` | Base sizes, cm. |
| Facets (cylinder, torus) | `segments`; `major_segments`, `minor_segments` | Facets of the mesh, within the schema's 3 to 256. |
| Margin | `margin_m` | cm; grows the mask on every side. |
| **Pitch**, **Roll**, **Yaw** | `rotation_deg` (yaw, pitch, roll) | Degrees. |
| Position (centre), collapsed: x, y, z | `position_m` | cm, rig space (-z is forward). |
| Own soft edge, Own real world blend | the mask's `soft_m`, `real_world` | Off: the key is left out and the rig's value applies. On: starts at the rig's value. |
| Whole rig: **Soft edge**, Soft edge steps, **Real world blend** | `edges.soft_m`, `edges.steps`, `real_world` | Soft edge 0 to the schema's maximum (50 cm), steps 1 to 8, blend 0 to 100 %. |
| Reload from file | | Reads the file again, dropping changes not yet written. |

Below the controls: how many masks the layer draws (amber when none: frames go unmasked with `no_masks`), warnings for masks the layer will leave out (a mask invalid after its margin), and amber notices for values clamped or edits undone.

**Limits and ranges.** The hard limits come from `schemas/rig.schema.json` (the copy built into srxr_config): position ±10 m, rotation ±360°, sizes above 0 up to 5 m, margin and soft edge 0 to 0.5 m, blend 0 to 1, steps 1 to 8, facets 3 to 256. Every edit is rounded to the file's precision (0.1 mm, 0.01°, 0.01 % blend) and clamped to those limits, with a notice naming the field (`/rigs/0/masks/0/size_m/0: 6 is above rig.schema.json's maximum 5; written as 5`). A torus that would stop being a ring (`minor_radius_m + margin_m`, plus its soft edge when above 0, not below `major_radius_m`, which rig.json's check refuses) gets its margin lowered first, then its minor radius, then its major radius raised, one notice per field. The soft edge sliders stop at the widest soft edge every torus using it allows. An edit after which the rig's enabled masks would pass the layer's mesh cap (65536 vertices with their soft rings; rig.json's check refuses such a file) is undone with a notice: turn a mask off, or lower its facets or the soft edge steps. The default rig.json has a hard edge (soft edge 0, as M3); a soft edge is opt-in here. The practical slider ranges are in `launcher.json`, section `rigMaskPanel` (schema: `schemas/launcher.schema.json`): `writeIntervalMs` and `ranges` `holeScalePercent`, `positionCm`, `pitchRollDeg`, `yawDeg`, `sizeCm`, `radiusCm`, `marginCm`. The launcher refuses a section whose ranges leave the schema's limits (or whose largest size times the largest hole size would), naming the field, and the panel then shows the error. Values outside a slider's range are shown as they are, and clamped only when that slider is moved.

**Writing.** As M3: at most once per `writeIntervalMs` (100 ms) while a slider is dragged, once more on release, at once for a click; a failed write stays pending and is tried again every interval. Each write serialises the whole config (`rigToJson`), checks it with the layer's own checks (the embedded schema and `checkRigDocument`, through ConfigLoader) and writes only when it passes, so the launcher never writes a file the layer refuses; then `rig.json.tmp` and an atomic replace, retried on a sharing violation. **Comments in rig.json are lost** when the panel writes it (the JSON writer writes none); the panel says so when the file has any. Before each write the panel checks the file is still what it last read or wrote; if it was changed, created or deleted outside the launcher, nothing is written and the panel offers Reload from file or **Overwrite with the panel's values**.

**At start** the panel reads rig.json. No file: the built-in default is shown (the layer uses it too) and the first change creates the file from it. A file that fails to load (not JSON, breaks the schema, a duplicate or unknown id): the error is shown with the field, nothing is editable, and **Replace with defaults** keeps the file as `rig.json.bak` and writes the shipped default; or fix it in an editor and press Reload from file. No `%LOCALAPPDATA%`: the panel says so (the layer then uses the M3 test box).

### 6. Run log (IF-09, "Proof of a working change")


| Control | What it does |
| --- | --- |
| Varjo Base version | Prefilled from the status (`n/a` when unknown); edit it if needed ("Use detected" puts the detected one back). |
| Warm-up s | Summary windows earlier than this are skipped (default 5). |
| **Write run log** | Parses the layer log, judges the run with diagnostics' RunHealth (commit and branch from the build, target `bench`, date UTC now), and writes `logs\run-YYYYMMDD-HHMMSS.log` with the bench console and layer log and the summary last. Shows PASS or FAIL with the reasons. |
| **Open logs folder** | Opens `%LOCALAPPDATA%\SimRacingXR\logs` in Explorer. |
| Copy path | Copies the run log's path. |

Before writing, it checks for a stale or partial run and asks for a second click ("Write run log anyway") when: the bench was last started without the layer, the launcher didn't start the bench, the layer log is missing or was last written before the bench started, or the bench still runs. Confirmed warnings are written into the run log header.

For a pull request, copy the run log to `tests/results/runs/<branch with / as ->.log`.

## Code

| File | What | Platform |
| --- | --- | --- |
| `LauncherLogic.{h,cpp}` | Bundle paths, the bench's environment block, command line and console header, headlines, run log checks and header | Portable C++17, unit-testable (`srxr_launcher_logic`) |
| `TestMaskFile.{h,cpp}` | test-mask.cfg: parse, merge, serialise, atomic write (replace behind a seam), the write throttle, the hole size model | Portable C++17, unit-testable (`srxr_test_mask_logic`) |
| `TestMaskPanelConfig.{h,cpp}` | The `testMaskPanel` section of launcher.json: checks and the lookup | Portable C++17, unit-testable (`srxr_test_mask_logic`, uses `JsonValue` from `srxr_config` through `srxr_cli_logic`) |
| `RigMaskEditor.{h,cpp}` | rig.json: read with the layer's checks, the editor (selection, hole size model, rounding, clamping to the schema), layer warnings, checked write with the changed-outside check, Replace with defaults | Portable C++17, unit-testable (`srxr_test_mask_logic`, uses `srxr_config`) |
| `RigMaskPanelConfig.{h,cpp}` | Limits from rig.schema.json and the `rigMaskPanel` section of launcher.json: checks and the lookup | Portable C++17, unit-testable (`srxr_test_mask_logic`) |
| `StatusWorker.{h,cpp}` | The once-a-second status query on its own thread | Windows |
| `BenchProcess.{h,cpp}` | Starting, quitting and force-stopping the bench | Windows |
| `WinUtil.{h,cpp}` | UTF-8/UTF-16, environment, file times, atomic file replace, Explorer, clipboard | Windows |

| `LauncherApp.{h,cpp}` | The ImGui window | Windows |
| `main.cpp` | Win32 window, D3D11 device, ImGui loop | Windows |

## Build

Windows, x64 MSVC, CMake 3.20 or later. Dear ImGui v1.91.8 (MIT) is fetched at configure time; offline, add `-DFETCHCONTENT_SOURCE_DIR_IMGUI=<checkout>`.

```
cmake -S src/frontend -B build/frontend -A x64 -DSRXR_BUILD_COMMIT=<short sha> -DSRXR_BUILD_BRANCH=<branch>
cmake --build build/frontend --config Release --target SimRacingXR_Launcher srxr_runlog
```

The exe is `build/frontend/Release/SimRacingXR_Launcher.exe`, with `config\launcher.json` beside it (copied by srxr's build, which the launcher's build runs first); `srxr_runlog.exe` is in `build/frontend/diagnostics/Release/`. On other platforms the project builds only the portable libraries (`srxr_launcher_logic`, `srxr_cli_logic`, `srxr_test_mask_logic`).


Built this way (src/frontend as the top-level project), every target uses the static C++ runtime (`/MT`, `/MTd` in Debug), so both exes run on a rig whatever `msvcp140.dll` it has: a VS 17.10 or later build against the DLL runtime crashes in `std::mutex` with an older one. When tests/unit adds this folder, the runtime is left to it (`/MD`, matching GoogleTest).
