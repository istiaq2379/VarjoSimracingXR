# Varjo integration (src/varjo)

Owner: varjo-xr4-integration-dev. Design, IDs and rules are in the [V-model plan](../../docs/SimRacingXR%20V-model%20development%20plan.md).

## FrameHook: the OpenXR API layer skeleton

`FrameHook/` builds `SimRacingXR_Layer.dll` and its manifest `SimRacingXR_Layer.json`, side by side in the build output. The layer passes every OpenXR call through unchanged. It times the game's `xrWaitFrame` and `xrEndFrame` and writes one summary line a second to `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log`.

Build on Windows (Visual Studio 2022, x64):

```
cmake -S src/varjo -B build/varjo -A x64
cmake --build build/varjo --config Release
```

Registration is openxr-integration-dev's (IF-10). For build step 3 the manifest carries `"enable_environment": "ENABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK"`, so even when registered the layer loads only in a process started with that variable set, and `DISABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK` skips it. Configure with `-DSRXR_LAYER_REQUIRE_ENABLE_ENV=OFF` for a manifest without the enable variable.

If the layer's setup fails, it hooks nothing for that run and every call goes straight through. It does this when it can't open its log (normally `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log`), when the next layer or runtime has no `xrDestroyInstance`, or when its setup throws. The cause and the log path go to the debugger output, which DebugView shows. An exception caught in any call is reported once in the log (and in the debugger output, except from xrWaitFrame and xrEndFrame, where that could stall a frame), then counted in the log's summary line; the game always gets the downstream result.

Once a watcher thread (recenter or mask switches, below) is about to start, the DLL stays loaded until the game's process ends, even if the OpenXR loader unloads it. This keeps a thread from waking in unloaded code, which would crash the game, when OpenXR is dropped without `xrDestroyInstance`. If the DLL can't be kept loaded, neither thread starts and the log says so: recenter is off, and the mask switches are read only when the game creates its OpenXR instance.

### Recenter requests (the launcher's hotkey)

The layer receives the launcher's recenter requests, but **it doesn't move anything yet**: it draws no mask today. Moving a mask in front of the driver comes with M3. For now the layer counts each request and logs it, so you can check that the launcher's hotkey reaches the game.

- **The signal is a file.** On each press the launcher replaces `%LOCALAPPDATA%\SimRacingXR\config\recenter.request` in one step. The layer reads no keyboard, and it doesn't depend on the game's own recenter key.
- **What counts as a request.** The layer checks the file's write time and size every 250 ms, and takes any change as one request. It never reads the content. A file that is already there when the game creates its OpenXR instance isn't a request. Neither is a missing or deleted file, or one that comes back unchanged. A file that appears for the first time is one. Several presses between two checks count as one. The number in the log counts since the game started, also when the game makes a new OpenXR instance and the log starts again.
- **How it runs.** A small thread does the checks. It starts when the game creates its OpenXR instance and is joined when the instance is destroyed. It adds nothing to the per-frame calls. If it can't start, the log says so and the rest of the layer works as before.
- **Settings.** The period is `recenterPollMs` in `bootstrapFrameHookSettings` (0 turns recenter off). It is a bootstrap value like the others there, and moves to a config file with them.

The log then shows:

```
Recenter requests on: a change of C:\Users\...\config\recenter.request is one request, checked every 250 ms
Recenter request 1 received; this layer has no mask to move yet
```

### Mask switches (the launcher's on/off switches)

The layer reads which masks the person has switched on, but **it only logs them today**: it draws no mask yet.

- **The file.** The launcher writes `%LOCALAPPDATA%\SimRacingXR\config\mask-switches.cfg`, one `key = value` per line. The keys are `cabin`, `wheel` and `button_box`, and the values are `on` and `off`. `#` starts a comment. A missing file or key means on.
- **When it is read.** Once when the game creates its OpenXR instance, and again when the file's write time or size changes, checked every 250 ms. If the file is being replaced or can't be read, the last state stays and the next check tries again. If the file is missing at two checks in a row, every mask is on.
- **What is ignored.** An unknown key, a bad value or a repeated key loses only its own line, with a warning in the log. A file over 4 KiB is refused and the last state stays.
- **How it runs.** On its own small thread, like recenter, and joined when the instance is destroyed. It adds nothing to the per-frame calls. If it can't start, the log says so and the rest of the layer works as before.
- **Settings.** The period is `maskSwitchPollMs` in `bootstrapFrameHookSettings` (0: the file is never read and every mask is on).

The log then shows the state at the start, and one line for each change:

```
Mask switches: cabin on, wheel on, button box on (no file at C:\Users\...\config\mask-switches.cfg)
Mask switches: cabin off, wheel on, button box on (from C:\Users\...\config\mask-switches.cfg)
```

#### What M3 and M4 do with this

The frame path calls `FrameHookLayer::maskSwitches()` once per frame. It is one lock-free read.

- **M3:** its single test box belongs to no group, so the switches don't touch it. Recenter moves the box whatever the switches say.
- **M4:** a mask is drawn only when it is enabled in `rig.json` **and** its group's switch is on. The masks the rig owns are the cabin, the active wheel's masks are the wheel, and the active button box's masks are the button box.
