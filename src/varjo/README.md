# Varjo integration (src/varjo)

Owner: varjo-xr4-integration-dev. Design, IDs and rules are in the [V-model plan](../../docs/SimRacingXR%20V-model%20development%20plan.md).

## FrameHook: the OpenXR API layer

`FrameHook/` and `MaskRenderer/` build `SimRacingXR_Layer.dll` and its manifest `SimRacingXR_Layer.json`, side by side in the build output. By default (mode passthrough) the layer passes every OpenXR call through unchanged. Mode mask cuts the M3 test box (see M3 below). It times the game's `xrWaitFrame` and `xrEndFrame` and writes one summary line a second to `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log`.

Build on Windows (Visual Studio 2022, x64):

```
cmake -S src/varjo -B build/varjo -A x64
cmake --build build/varjo --config Release
```

Registration is openxr-integration-dev's (IF-10). For build step 3 the manifest carries `"enable_environment": "ENABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK"`, so even when registered the layer loads only in a process started with that variable set, and `DISABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK` skips it. Configure with `-DSRXR_LAYER_REQUIRE_ENABLE_ENV=OFF` for a manifest without the enable variable.

If the layer's setup fails, it hooks nothing for that run and every call goes straight through. It does this when it can't open its log (normally `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log`), when the next layer or runtime has no `xrDestroyInstance`, or when its setup throws. The cause and the log path go to the debugger output, which DebugView shows. An exception caught in any call is reported once in the log (and in the debugger output, except from xrWaitFrame and xrEndFrame, where that could stall a frame), then counted in the log's summary line; the game always gets the downstream result.

## M3: the first hole (mode mask)

M3 cuts one hard-coded box into iRacing's frame so your real hands show through it while you drive (build step 3, IT-03; SR-01, SR-07, SR-11, SR-14). The route is the plan's first: alpha in the game frame. The layer writes alpha 0 inside the box into the game's own swapchain image and leaves the colour alone. It then submits the frame with `XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND`, with `BLEND_TEXTURE_SOURCE_ALPHA` and `UNPREMULTIPLIED_ALPHA` set on the projection layer, so the Varjo compositor shows the passthrough camera where alpha is 0. The passthrough mesh route and Plan B come later, and only if this one fails IT-03.

Masking is off by default: an M3 build behaves like M2 (frames timed, passed through unchanged) until you turn masking on.

### Turning masking on

Either one works. Both are read once, when the game creates its OpenXR instance, so restart the game after a change.

- A settings file, `%LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg`:

  ```
  # SimRacingXR test mask (build step 3). '#' starts a comment.
  mode = mask
  box_center_m = 0, -0.35, -0.5
  box_size_m = 0.6, 0.35, 0.4
  ```

- Environment variables, which override the file: `SRXR_MASK_MODE=mask`, and so on for each key (`SRXR_MASK_BOX_CENTER_M=0,-0.35,-0.5`). srxr passes its own environment on to iRacing, so set them in the PowerShell window that runs srxr: `$env:SRXR_MASK_MODE = 'mask'`.

If the file has a bad line, the layer refuses the whole file and uses the defaults (so masking stays off). The log names the line and the field. A bad variable is refused on its own. The log always lists the values in use.

### Settings

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `mode` | `off`, `passthrough`, `mask` | `passthrough` | `off`: the layer hooks nothing for this instance, not even the timing. `passthrough`: M2's behaviour. `mask`: cut the box |
| `box_anchor` | `reference_space`, `first_head_pose` | `reference_space` | The space the box pose is in (see below) |
| `box_center_m` | x, y, z (metres) | 0, -0.35, -0.5 | Box centre: +X right, +Y up, -Z forward |
| `box_size_m` | width, height, depth (metres, > 0) | 0.6, 0.35, 0.4 | Full box sizes |
| `box_rotation_deg` | yaw, pitch, roll (degrees) | 0, 0, 0 | About +Y, +X and +Z, applied in that order |
| `force_alpha_one` | `true`, `false` | `true` | First write alpha 1 over the whole eye image. Without it, a game that writes alpha < 1 would show passthrough everywhere |
| `near_m`, `far_m` | metres, 0 < near < far | 0.05, 100 | Projection planes for the mask draw (depth clip is off, so they barely matter) |

These are bootstrap settings. They move into pipeline.json (`render.route`), games.json and rig.json, with their schemas, once ConfigLoader exists (frontend-dev, IF-06). That is when they get a JSON Schema too (plan rule: a new setting needs a schema change).

**The box's space.** With `reference_space` the box pose is in the space iRacing locates its views in and submits its frame in. For iRacing that is expected to be LOCAL, whose origin is your head at the last recentre, with -Z forward. So sit in your driving position, recentre (iRacing's or Varjo Base's recentre), and the default box sits 35 cm below your eyes and 50 cm ahead: where your hands are on the rim. Move it with `box_center_m` and resize it with `box_size_m` without a rebuild. If the game uses a floor-level STAGE space instead (the box then shows up near the floor), use `first_head_pose`. The box then sits relative to your head pose at the first frame of the session, kept level, so be in the driving position when the session starts.

### How it works

- **xrCreateSession:** the layer takes the game's `ID3D11Device` from `XrGraphicsBindingD3D11KHR`. It checks with `xrEnumerateEnvironmentBlendModes` that the system offers `ALPHA_BLEND`, builds the box mesh with srxr_detection's MaskGeometry, and creates every GPU resource once: shaders, states, the mesh buffers and the timing queries.
- **xrCreateSwapchain:** the layer enumerates the images itself and creates one render target view per image and array slice. TYPELESS textures get a typed view of the game's format (sRGB included: alpha is never gamma-converted). A colour swapchain without an alpha channel (for example R11G11B10) or with MSAA can't be masked. That only matters if the game submits it as an eye.
- **xrAcquireSwapchainImage** tracks which image the game holds. **xrLocateViews** keeps the eye poses and fields of view the game renders with.
- **xrReleaseSwapchainImage** is where the mask is drawn, just before the call goes down, while the game still owns the image. The OpenXR spec gives the application the image only until it releases it, so xrEndFrame is too late. The draw goes on the game's immediate context inside the layer's own `ID3DDeviceContextState`, so none of the game's D3D11 state changes. Which eye sits where (swapchain, array slice, rectangle) is only known from the projection layer at xrEndFrame. The layer therefore uses the layout from the previous frame.
- **xrEndFrame:** a frame is submitted masked only when both eyes were drawn this frame with exactly the layout the game submits. The layer copies the game's frame info and projection layer into storage it owns, so the game's structs are never changed and nothing is allocated per frame. Every other frame goes down exactly as the game sent it.

### Errors fall back to pass-through (SR-11)

Each of these turns masking off for the rest of the session: no D3D11 binding (D3D12 or Vulkan), `ALPHA_BLEND` not offered, the renderer failing to start (no D3D11.1, no `d3dcompiler_47.dll`, a D3D11 call failing), an eye swapchain the renderer can't draw into, a failed draw (device removed, say), views located in a different space from the one the frame is submitted in, or the runtime refusing a masked frame. In that last case the game's own frame goes down in its place. The cause is logged once and repeated in every mask summary line. The game always gets the downstream result.

### The log

Besides M2's timing line, mode mask writes these lines:

```
Mask settings used: mode=mask box_anchor=reference_space box_center_m=0.000,-0.350,-0.500 ...
Masking armed: D3D11 session, ALPHA_BLEND offered, box mesh 8 vertices 36 indices, ...
Swapchain ready for masking: format 29, 2208x2112, array 1, 3 images
Masking on: first masked frame submitted with ALPHA_BLEND and source alpha (box anchor reference_space)
mask on | masked 90 of 90 frames | draw cpu ms mean 0.0400 max 0.0900 | gpu ms mean 0.0300 max 0.0500 (88) | pose mismatch 0
```

The `mask` line comes once a second. `draw cpu ms` is the layer's CPU time in the draw inside xrReleaseSwapchainImage. That time is not part of the `layer ms per frame` figure on the timing line, so add the two to check SR-07's 0.3 ms. `gpu ms` comes from D3D11 timestamp queries around the draw (SR-07: 0.5 ms). `pose mismatch` counts frames where the views the mask was drawn with differ from the submitted views by more than 1 mm or 0.1 degrees. A game that locates the next frame's views before it releases this frame's image would show it, and the box would then lag your head by a frame.

### What to check on the rig (IT-03)

1. Without `mode = mask`, iRacing looks exactly as in M2, and the log says `Mode passthrough`.
2. With `mode = mask`, the log shows `Masking armed`, `Swapchain ready for masking` and `Masking on`, then `mask on | masked N of N frames` every second.
3. While you drive, your real hands and the real wheel show through the box, and the rest of the image is iRacing, unchanged: no dimming, no colour shift, no passthrough outside the box.
4. Turning your head keeps the box fixed in the cockpit (it doesn't swim with your head). A small lag would show as `pose mismatch` counts.
5. No license notification from Varjo Base (ST-08).
6. Note `draw cpu ms` and `gpu ms` from the mask lines for SR-07.

If the box shows black instead of passthrough, the runtime is ignoring alpha: check the log for `Masking on` and for any `cause:`.

### Known limits

- The first frame of a session (and the first after the game changes its swapchain layout) is not masked. The layout is learned from each xrEndFrame, and the image may not be written after its release.
- D3D11 only. D3D12 and DXVK (Vulkan) games log the cause and pass through. They come in M14 and M15.
- One session and one stereo projection layer (the game's first). More than 16 swapchains, or more than 16 composition layers in a frame, are passed through unmasked.
- The box is hard-coded (one box, from the settings above). rig.json's primitives replace it in M4.
- Hard mask edges, with no anti-aliasing.
