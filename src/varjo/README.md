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
