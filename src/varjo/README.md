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

### Recenter requests (the launcher's hotkey)

The layer receives the launcher's recenter requests, but **it doesn't move anything yet**: it draws no mask today. Moving a mask in front of the driver comes with M3. For now the layer counts each request and logs it, so you can check that the launcher's hotkey reaches the game.

- **The signal is a file.** On each press the launcher replaces `%LOCALAPPDATA%\SimRacingXR\config\recenter.request` in one step. The layer reads no keyboard, and it doesn't depend on the game's own recenter key.
- **What counts as a request.** The layer checks the file's write time and size every 250 ms, and takes any change as one request. It never reads the content. A file that is already there when the game creates its OpenXR instance isn't a request. Neither is a missing or deleted file, or one that comes back unchanged. A file that appears for the first time is one. Several presses between two checks count as one.
- **How it runs.** A small thread does the checks. It starts when the game creates its OpenXR instance and is joined when the instance is destroyed. It adds nothing to the per-frame calls. If it can't start, the log says so and the rest of the layer works as before.
- **Settings.** The period is `recenterPollMs` in `bootstrapFrameHookSettings` (0 turns recenter off). It is a bootstrap value like the others there, and moves to a config file with them.

The log then shows:

```
Recenter requests on: a change of C:\Users\...\config\recenter.request is one request, checked every 250 ms
Recenter request 1 received; this layer has no mask to move yet
```
