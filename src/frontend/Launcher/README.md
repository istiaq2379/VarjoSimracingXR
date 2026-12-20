# SimRacingXR_Launcher

Owner: frontend-dev. Milestone M1: the bench runs on the Varjo XR-4 with our OpenXR API layer loaded. Plan IDs: IF-09 (status and run log from diagnostics), IF-10 (layer registration and the per-process enable variable), IT-01 (bench with the layer), and groundwork for the ConfigEditor (same Dear ImGui Win32 + D3D11 setup). Milestone M3 adds the Test mask panel (SR-14, IT-03).

A small window that shows at a glance whether the **Varjo XR-4** is running and whether **SimRacingXR** is running, registers the layer, starts the bench with or without it, sizes, tilts and moves the layer's test mask box while the game runs, and writes the run log a pull request carries.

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
| `config\test-mask.cfg` | The layer's test mask box, written by the Test mask panel (`.bak`: an unreadable one it replaced; `.tmp`: a write in progress) |

It reads the Test mask panel's ranges and defaults from `launcher.json`, looked for where srxr looks: `%LOCALAPPDATA%\SimRacingXR\config\launcher.json`, then `config\launcher.json` beside the exe (the build puts srxr's copy there). A copy without a `testMaskPanel` section is skipped for the next, so an older personal copy doesn't hide the bundled one; a broken copy is refused, not skipped.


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

### 4. Test mask (M3; SR-14, IT-03)

Writes `%LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg`, the file the layer reads its test box from (format and keys: `src/varjo/FrameHook/MaskSettings.h`). The layer picks up the box's size, tilt and position while the game runs, at its next check of the file (every `live_reload_ms`, see `MaskSettings.h`); **mode needs a game restart**.

| Control | File key | What it does |
| --- | --- | --- |
| Mode (off / passthrough / mask) | `mode` | What the layer does with the game's frames. Takes effect at the next game start. |
| **Hole size** | `box_size_m` | Grows or shrinks the whole box uniformly, as a percent of the base size (25 % to 300 % by default). |
| Width, Height, Depth | `box_size_m` | The base size per axis, in cm. |
| **Pitch** (tilt forward/back), **Roll** (tilt sideways), **Yaw** (turn) | `box_rotation_deg` | Degrees; pitch and roll -90 to 90, yaw -180 to 180 by default. The file holds yaw, pitch, roll. |
| Position (box centre), collapsed: x (right), y (up), z (back) | `box_center_m` | cm, in the game's reference space (-z is forward). |
| **Reset to defaults** | all box keys | Size, hole size, tilt and position back to the defaults. Mode is kept: it needs a restart and is a choice of its own. |
| Reload from file | | Reads the file again (e.g. after editing it by hand), dropping changes not yet written. |

Below the sliders, grey lines show the exact values written (`box_size_m = ...`). **Size limit:** the layer refuses a whole file with a size above its limit (`kMaxMaskBoxSizeM`, 5 m), so each written size is clamped to `maxBoxSizeM` (5.0) and the panel says so in amber. The shipped ranges can't reach it (150 cm x 300 % = 4.5 m), and the launcher refuses ranges that could; a larger base read from the file can, and is clamped. A file with a size above the limit counts as unreadable, as it does for the layer.

**The size model.** The file holds only the resulting size: `box_size_m = base size x hole size %`. The panel keeps the base size per axis and the factor; when it reads the file, the base is the size found there and the factor starts at 100 %. So the layer needs no new key, nothing is hidden in the launcher, and a size typed into the file by hand shows up as it is.

**Writing.** While a slider is dragged, the file is written at most once per `writeIntervalMs` (100 ms), and once more when it is released (a write that fails stays pending and is tried again every `writeIntervalMs`, with the error shown in red until it succeeds); a mode change, Reset and a typed value (Ctrl+click) are written at once. Each write reads the file as it is now, rewrites only the four lines it manages (`mode`, `box_center_m`, `box_size_m`, `box_rotation_deg`; a comment on such a line is kept, a key given twice gets the value on every line), appends the ones missing and keeps every other line byte for byte. It writes `test-mask.cfg.tmp` in the same folder and replaces the file with it in one step (`MoveFileExW` with `MOVEFILE_REPLACE_EXISTING`), creating the folder if needed, so the layer never reads half a file; the file is never truncated and rewritten in place. The layer opens the file briefly when it sees a change, so a replace that fails with a sharing violation or access denied is tried again (3 tries, 10 ms apart) before the error is shown; the temp file is removed when it still fails. Numbers are written with a `.` whatever the Windows locale, metres to 0.1 mm and degrees to 0.01.

**At start** the panel reads the file to set the sliders. No file: the defaults are shown and the file is created at the first change. A file that doesn't parse (a line without `=`, a bad value for a managed key): the error is shown in amber with the defaults, and the file is left alone until a value is changed; then it is copied to `test-mask.cfg.bak` and replaced by a new one, and the panel says so. A key the launcher doesn't know is kept and shown as a warning (the layer refuses the whole file for a key it doesn't know either). Values outside a slider's range are shown as they are, and clamped only when that slider is moved.

`SRXR_MASK_*` environment variables in the game's environment win over the file (see `MaskSettings.h`); the panel doesn't see them.

**Ranges and defaults** are in `launcher.json`, section `testMaskPanel` (schema: `schemas/launcher.schema.json`), not in the code: `writeIntervalMs`, `maxBoxSizeM` (5.0, the layer's limit), the `defaults` (mode passthrough; centre 0, -0.35, -0.5 m; size 0.6, 0.35, 0.4 m; rotation 0, 0, 0, which must match the layer's defaults in `MaskSettings.cpp`) and the `ranges` (`holeScalePercent`, `boxSizeCm`, `boxCenterCm`, `pitchRollDeg`, `yawDeg`, each `min` and `max`). The launcher refuses a bad section with the field named (each range min < max, the defaults inside their ranges and at most `maxBoxSizeM`, `holeScalePercent` including 100, `boxSizeCm.max` x `holeScalePercent.max` at most `maxBoxSizeM`), and the panel then shows the error instead of the sliders.

### 5. Run log (IF-09, "Proof of a working change")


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
