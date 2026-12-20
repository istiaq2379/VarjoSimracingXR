# Varjo integration (src/varjo)

Owner: varjo-xr4-integration-dev. Design, IDs and rules are in the [V-model plan](../../docs/SimRacingXR%20V-model%20development%20plan.md).

## FrameHook: the OpenXR API layer

`FrameHook/` and `MaskRenderer/` build `SimRacingXR_Layer.dll` and its manifest `SimRacingXR_Layer.json`, side by side in the build output. By default (mode passthrough) the layer passes every OpenXR call through unchanged. Mode mask cuts the masks from rig.json, live (see M4 below), or the M3 test box when there is no config folder (see M3). It times the game's `xrWaitFrame` and `xrEndFrame` and writes one summary line a second to `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log`.

Build on Windows (Visual Studio 2022, x64):

```
cmake -S src/varjo -B build/varjo -A x64
cmake --build build/varjo --config Release
```

Registration is openxr-integration-dev's (IF-10). For build step 3 the manifest carries `"enable_environment": "ENABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK"`, so even when registered the layer loads only in a process started with that variable set, and `DISABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK` skips it. Configure with `-DSRXR_LAYER_REQUIRE_ENABLE_ENV=OFF` for a manifest without the enable variable.

If the layer's setup fails, it hooks nothing for that run and every call goes straight through. It does this when it can't open its log (normally `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log`), when the next layer or runtime has no `xrDestroyInstance`, or when its setup throws. The cause and the log path go to the debugger output, which DebugView shows. An exception caught in any call is reported once in the log (and in the debugger output, except from xrWaitFrame and xrEndFrame, where that could stall a frame), then counted in the log's summary line; the game always gets the downstream result.

## M4: masks from rig.json, live

In mode mask the masks come from `%LOCALAPPDATA%\SimRacingXR\config\rig.json` (SR-01, SR-14; IF-06, IF-08; UT-14, UT-15). Its format, defaults and checks are frontend-dev's ([src/config/README.md](../config/README.md)); the layer reads it through srxr_config (`FrameHook/RigMasks.h`):

- **At game start** (when the game creates its OpenXR instance) the layer resolves the config folder, loads rig.json through ConfigLoader (schema and extra checks; a bad file is refused with the field named, a missing file means the built-in default, which is the M3 test box with a hard edge (`soft_m` 0), as in M3), and turns the active rig's enabled masks, then the active wheel's and button box's, into the mask list. activeMasks has already inflated each primitive by its `margin_m`, so the layer sets `marginM` to 0 and nothing is inflated twice. The log names the folder, ConfigLoader's lines, each mask (or why it was refused) and the mesh totals.
- **test-mask.cfg** still sets `mode`, `box_anchor` (the space rig space is in, until Anchoring), `near_m`, `far_m`, `force_alpha_one`, `pose_match_*` and `live_reload_ms`. Its `box_center_m`, `box_size_m` and `box_rotation_deg` are ignored while rig.json holds the masks, and one log line says so: the launcher's Test mask sliders don't move rig.json's masks.
- **No config folder** (no usable LOCALAPPDATA): the log says so and the layer uses the M3 test box and its live box, as in M3.

**Live.** Every `live_reload_ms` (default 250 ms; 0 turns it off) a watcher thread stats rig.json. When it changed and its stamp holds still across the read, the watcher loads it through the same ConfigLoader. An accepted file becomes the new mask list: the watcher builds the mesh and its alphas in its own storage and hands it over through a `MaskMeshStore` (`LayerMasks.h`): one copy behind a mutex, sized once at the cap. `publish` checks the whole mesh there, on the watcher thread (every alpha in 0..1, every index below the vertex count), so the render thread never loops over it. The release hook, at the first draw of each frame, tries that lock; when a newer mesh is there it uploads it in steps into the renderer's second set of GPU buffers (both sets made at session start at the cap), at most `maskUploadBytesPerFrame` bytes a frame (256 KiB by default, `FrameHookSettings.cpp`), one step per frame under the lock. The draws keep the mesh in use until the last step is in, then switch at the first draw of that frame. So a change shows within a few frames (the largest mesh the cap allows, about 2.6 MB, in about ten), both eyes of a frame always use the same mesh, no frame pays for more than one step, and nothing is allocated or waited for on the frame path. When the watcher holds the lock, that frame does no step and the next frame tries again; a mesh published while an upload is under way starts the upload again with the newer one. A file that can't be read (locked by the editor, say) is read again at the next check, and the cause is logged once. A refused file (bad JSON, a schema error, a duplicate id) is logged once per distinct error with the field named, and the masks in use stay; so they do when the file is empty or goes away. Applied changes are logged at most once a second (ConfigLoader's line, a line per mask, then `Rig masks now (live): ...`), plus the settled state once it holds still for that long.

**No masks.** A rig.json whose masks are all off (or all refused) is allowed: the mesh is empty, nothing is drawn, and frames go down as the game sent them, with `no_masks` in the summary's `unmasked because`. Turning a mask back on masks again from the next frame. At session start with the test box (no config folder) an empty mesh still falls back to pass-through for the session.

### The mask list

M4 draws a list of masks instead of one box (SR-01, SR-07, SR-11, SR-14; IF-02; UT-14, UT-15). Each mask is a `LayerMask` (`FrameHook/LayerMasks.h`): a MaskGeometry box, cylinder or torus with its pose, in the mask anchor's space, plus:

| Field | Meaning |
| --- | --- |
| `marginM` | Grows the mask on every side, metres (negative shrinks). MaskGeometry inflates sizes and radii; faces are never pushed out |
| `realWorld` | 0..1, how much of the real world shows inside: the layer writes alpha `1 - realWorld` there. 1 is M3's hole (alpha 0), 0 draws nothing |
| `softM`, `softSteps` | A soft edge: alpha rises from `1 - realWorld` at the surface towards 1 over `softM` metres outward, in `softSteps` rings |
| `radialSegments`; `majorSegments`, `minorSegments` | Mesh segments for a cylinder; for a torus |

From rig.json, `softM` is the mask's `soft_m` (else the rig's `edges.soft_m`), `softSteps` the rig's `edges.steps`, `realWorld` the mask's `real_world` (else the rig's). Without a config folder the list is the M3 test box from the settings above (`layerMasksFromSettings`: margin 0, no soft edge, `realWorld` 1), so the layer behaves exactly as M3.

**How a soft edge is drawn.** `buildMaskMesh` (at instance creation and on each rig.json change) turns the list into one mesh with one alpha per vertex. For each mask it appends the core shell (the primitive inflated by `marginM`) with alpha `a0 = 1 - realWorld`, then for ring i = 1 .. `softSteps` the same primitive inflated by `marginM + softM * i / softSteps` with alpha `a0 + (1 - a0) * i / (softSteps + 1)`. The renderer writes alpha with blend op MIN (source and destination factor ONE, colour not written), with no depth test. At each pixel the smallest alpha of every shell in front of or behind it wins, so overlapping shells and overlapping masks combine without any draw order, and beyond the last ring the game's alpha (1 after the force-alpha-one pass) stands. The mesh's indices hold every core shell first, then every ring (`coreIndexCount`), and the renderer draws them as two ranges. Core shells: no culling, so if you sit inside a mask's core it covers your whole view, as the M3 box did. Rings: back faces culled. From outside a closed shell its front faces cover exactly its silhouette, so for an eye outside the mask culling changes nothing (it would not either if the winding were the other way round: the back faces cover the same silhouette). From inside a ring, the faces around you are back faces and drop out, so a head within `softM` of a mask no longer tints the whole view with that ring's alpha; the inner rings and the core are drawn as usual.

**`force_alpha_one` and MIN.** The force-alpha-one pass still runs first and writes alpha 1 in the eye's rectangle with no blending, so MIN starts from 1. With `force_alpha_one = false` the mask still only lowers alpha: a game pixel whose alpha is already below the mask's keeps the game's value, and outside the masks the game's own alpha stands.

**Skipped.** A mask with `real_world` 0 would write alpha 1 everywhere it covers, which the MIN blend ignores, so it is left out with a log line (`skipped: real_world is 0`) and counted in the totals line as skipped, not refused.

**Refusals.** A mask is refused on its own, with a log line saying why, when a value is bad (`realWorld` outside 0..1, `softM` below 0, a soft edge with 0 steps, a segment count below 3, an invalid primitive), when MaskGeometry refuses to inflate its core or a ring (a size would reach 0, or a torus tube its axis), or when it would take the mesh past the cap. The other masks are still drawn. If none is left, frames go unmasked with `no_masks` (rig.json; see above), or, with the test box, masking falls back to pass-through for the session with `no mask could be drawn` as the cause in every summary line.

**Mesh cap.** The combined mesh holds at most 65536 vertices and 393216 indices (`kMaxMaskVertices`, `kMaxMaskIndices` in `LayerMasks.h`). `kMaxMaskVertices` is rig.json's own cap, `config::kMaxMaskMeshVertices` (`RigConfig.h`), which checkRigDocument and the launcher hold to, so the two can't drift apart. It is a fixed safety limit on the GPU buffers and the draw (SR-07's 0.5 ms), not a tuning value. Masks are taken in list order, and one that would pass the cap is refused. Sizes per shell: a box 8 vertices and 36 indices, a cylinder `2N + 2` and `12N`, a torus `M * N` and `6 * M * N`; a mask with k rings needs k + 1 shells.

**Renderer.** `MaskSessionDesc::alphas` carries one float per vertex (0..1). `nullptr` means alpha 0 everywhere, which is M3's call. D3D11MaskRenderer puts the alphas in a second vertex buffer (input slot 1, `MASKALPHA`), passes them through the vertex shader, and its pixel shader writes `float4(0, 0, 0, alpha)` through the MIN blend state. A mesh that fails `checkMaskMesh` (an alpha outside 0..1 or NaN, an index not below the vertex count, a missing array, an index count not a multiple of 3) fails `startSession`. It still targets feature level 10_0 with vs_4_0 and ps_4_0, so UT-14 runs on WARP.

`MaskSessionDesc::vertexCapacity` and `indexCapacity` give room for later meshes: two sets of the three mesh buffers (positions, alphas, indices) are made `D3D11_USAGE_DEFAULT` at that size at session start, the first with the initial mesh at the front and zeros after it (0, the default, means exactly the initial mesh, as M3 called it). A capacity need not be a multiple of 3. With capacities the initial mesh may be empty. A new mesh goes in with `beginMeshUpload` (counts and arrays checked against the capacities only: the contents were checked when the mesh was published), `stepMeshUpload(byteBudget)` (copies up to the budget into the set the draws don't use with `UpdateSubresource`, inside its own GPU timestamp queries, reported apart as the upload's GPU time) and, once a step returns Ready, `finishMeshUpload` (the draws switch sets). `updateMesh(MaskMeshData)` does all three at once after the full check (UT-14 calls it directly). None allocates or waits. With rig.json the layer passes the cap as the capacities (twice about 2.6 MB of GPU buffers); with the test box it passes none. A failed upload turns masking off for the session (SR-11).

**Log.** At instance creation, one line per mask (shape, sizes and position, margin, soft width and rings, `real_world` and its alpha, vertex and index counts, or why it was refused or skipped) and a totals line (`Rig masks: ...` or `Test box mask: ...`); at session start `Masking armed` with where the masks come from, the masks drawn and refused, the shells, the mesh's vertex and index totals and the room for later meshes. On each applied rig.json change the same per-mask lines and `Rig masks now (live): ...`. In a summary window where a mesh was uploading, the mask line adds `| mesh upload steps N restarts R cpu ms mean ... max ... gpu ms mean ... max ... (n)`: the steps' CPU time comes on top of `draw cpu ms` in those frames (SR-07 counts both), and the GPU time is the copies' own.

## M3: the first hole (mode mask)

Since M4 the test box below is used only when the layer has no config folder for rig.json (see M4); its `box_*` keys are ignored otherwise. M3 cuts one hard-coded box into iRacing's frame so your real hands show through it while you drive (build step 3, IT-03; SR-01, SR-07, SR-11, SR-14). The route is the plan's first: alpha in the game frame. The layer writes alpha 0 inside the box into the game's own swapchain image and leaves the colour alone. It then submits the frame with `XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND`, with `BLEND_TEXTURE_SOURCE_ALPHA` and `UNPREMULTIPLIED_ALPHA` set on the projection layer, so the Varjo compositor shows the passthrough camera where alpha is 0. The passthrough mesh route and Plan B come later, and only if this one fails IT-03.

Masking is off by default: an M3 build behaves like M2 (frames timed, passed through unchanged) until you turn masking on.

### Turning masking on

Either one works. Both are read when the game creates its OpenXR instance. After that only the box's centre, size and rotation follow the file while the game runs (see "Live box" below); for any other test-mask.cfg key, restart the game. The masks themselves, with a config folder, come from rig.json and follow it live (see M4): no restart for them.

- A settings file, `%LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg`:

  ```
  # SimRacingXR test mask (build step 3). '#' starts a comment.
  mode = mask
  box_center_m = 0, -0.35, -0.5
  box_size_m = 0.6, 0.35, 0.4
  ```

- Environment variables, which override the file: `SRXR_MASK_MODE=mask`, and so on for each key (`SRXR_MASK_BOX_CENTER_M=0,-0.35,-0.5`). srxr passes its own environment on to iRacing, so set them in the PowerShell window that runs srxr: `$env:SRXR_MASK_MODE = 'mask'`.

If the file has a bad line, the layer refuses the whole file and uses the defaults (so masking stays off). The log names the line and the field. A variable with a bad value is refused on its own. The rest are applied together and checked once, so a pair like `near_m` and `far_m` can be changed together. If that check fails, all the variables are refused. The log always lists the values in use.

### Settings

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `mode` | `off`, `passthrough`, `mask` | `passthrough` | `off`: the layer hooks nothing for this instance, not even the timing. `passthrough`: M2's behaviour. `mask`: cut the box |
| `box_anchor` | `reference_space`, `first_head_pose` | `reference_space` | The space the box pose is in (see below) |
| `box_center_m` | x, y, z (metres) | 0, -0.35, -0.5 | Box centre: +X right, +Y up, -Z forward. Live |
| `box_size_m` | width, height, depth (metres, > 0, at most 5) | 0.6, 0.35, 0.4 | Full box sizes. Live. Sizes above 5 m are refused, so a bad file can't cover the whole view |
| `box_rotation_deg` | yaw, pitch, roll (degrees, any finite value) | 0, 0, 0 | About +Y, +X and +Z, applied in that order. Live |
| `force_alpha_one` | `true`, `false` | `true` | First write alpha 1 over the whole eye image. Without it, a game that writes alpha < 1 would show passthrough everywhere |
| `near_m`, `far_m` | metres, 0 < near < far | 0.05, 100 | Projection planes for the mask draw (depth clip is off, so they barely matter) |
| `pose_match_mm`, `pose_match_deg` | > 0 | 1, 0.1 | Views the mask was drawn with and views the game submits count as the same within these. Beyond them a frame counts as `pose mismatch` |
| `live_reload_ms` | whole milliseconds, 0 to 10000 | 250 | How often the layer checks the file for a new box while the game runs. `0` turns the live box off |

Keys marked Live follow the file while the game runs. All the others are read once, at instance creation.

These are bootstrap settings: `test-mask.cfg` (`live_reload_ms` included), the `SRXR_MASK_*` variables, the live box's and rig.json's log rate limit (one line a second, `maskReloadLogIntervalNs` in `FrameHookSettings.cpp`), the mesh upload's byte budget per frame (256 KiB, `maskUploadBytesPerFrame` in `FrameHookSettings.cpp`), and the renderer's fixed count of four GPU timing queries in flight (`kTimingSlots` in `D3D11MaskRenderer.cpp`). They have no JSON Schema yet. ConfigLoader exists since M4 and the masks already come from rig.json through it; these settings move into pipeline.json (`render.route`), games.json and diagnostics.json, with their schemas, when frontend-dev adds those files (IF-06). The plan's rule, a new setting needs a schema change, is met then.

### Live box (the launcher's sliders)

In mode mask, `box_center_m`, `box_size_m` and `box_rotation_deg` follow `test-mask.cfg` while iRacing runs. The launcher's hole-size and tilt sliders write those keys, and the hole grows, shrinks and tilts within about `live_reload_ms` (250 ms by default), with no game restart.

- **What needs a restart:** `mode`, `box_anchor`, `force_alpha_one`, `near_m`, `far_m`, `pose_match_mm`, `pose_match_deg` and `live_reload_ms`. If one of them changes in the file, the log says once which ones and that they need a game restart. The layer keeps the values it started with, and still applies the box keys from the same file.
- **Environment variables still win.** The `SRXR_MASK_*` variables are read once, at instance creation, and applied again after every reload. So with `SRXR_MASK_BOX_SIZE_M` set, the size slider does nothing until the variable is removed and the game restarted.
- **A bad file keeps the last good box.** If the file has a bad line (a size of 0, above 5 m or not a number, say), the log names the line and the field once, and the box in use stays. An empty file is ignored, in case the launcher has truncated it and not written it yet. If the file is deleted, the box in use stays.
- **The log stays short.** A change logs one line, `Mask box now (live): size ... rotation ... centre ...`, at most once a second while a slider moves, and the value it settles on always comes last.
- **How it works:** a small thread in the layer stats the file every `live_reload_ms`. It re-reads the file only when the write time or size changes, and skips a file that changes while it is being read. It publishes the new box through a lock-free sequence lock. The draw in xrReleaseSwapchainImage reads it once per frame without waiting, and multiplies a matrix into the mask transform. The mesh uploaded at session start never changes, so a new box costs no GPU resource and no allocation. The thread never calls OpenXR or D3D11. It starts with masking when the game creates its instance and is joined when the instance is destroyed. A writer should replace the file in one step (write a temporary file, then rename it over `test-mask.cfg`). A writer that truncates and then writes can leave a partial file for a moment. The layer refuses that file if it's bad, but a partial file that is still valid would apply the defaults for the keys it lacks until the next write.

**The box's space.** With `reference_space` the box pose is in the space iRacing locates its views in and submits its frame in. For iRacing that is expected to be LOCAL, whose origin is your head at the last recentre, with -Z forward. So sit in your driving position, recentre (iRacing's or Varjo Base's recentre), and the default box sits 35 cm below your eyes and 50 cm ahead: where your hands are on the rim. Move it with `box_center_m` and resize it with `box_size_m` without a rebuild. If the game uses a floor-level STAGE space instead (the box then shows up near the floor), use `first_head_pose`. The box then sits relative to your head pose at the first frame of the session, kept level, so be in the driving position when the session starts.

### How it works

- **xrCreateSession:** the layer takes the game's `ID3D11Device` from `XrGraphicsBindingD3D11KHR`. It checks with `xrEnumerateEnvironmentBlendModes` that the system offers `ALPHA_BLEND`, builds one mesh from the session's mask list with srxr_detection's MaskGeometry (core shells and soft rings, one alpha per vertex; see M4 below), and creates every GPU resource once: shaders, states, the mesh and alpha buffers and the timing queries.
- **xrCreateSwapchain:** the layer enumerates the images itself and creates one render target view per image and array slice. TYPELESS textures get a typed view of the game's format (sRGB included: alpha is never gamma-converted). A colour swapchain without an alpha channel (for example R11G11B10), with MSAA, or whose view format the device can't blend (the mask blends alpha with MIN) can't be masked. That only matters if the game submits it as an eye.
- **xrAcquireSwapchainImage** and **xrWaitSwapchainImage** track which image the game holds. The mask only goes into the oldest acquired image, and only once the game has waited on it. **xrLocateViews** keeps the eye poses and fields of view the game renders with. It keeps only locates in the space of the previous frame's projection layer and ignores the others (a culling locate in another space, say).
- **xrReleaseSwapchainImage** is where the mask is drawn, just before the call goes down, while the game still owns the image. The image leaves the layer's record only once the release succeeds. If the release fails, the layer no longer knows which image the game holds, so it stops drawing into that swapchain and masking falls back. The OpenXR spec gives the application the image only until it releases it, so xrEndFrame is too late. The draw goes on the game's immediate context inside the layer's own `ID3DDeviceContextState`, so none of the game's D3D11 state changes. Which eye sits where (swapchain, array slice, rectangle) is only known from the projection layer at xrEndFrame. The layer therefore uses the layout from the previous frame.
- **xrEndFrame:** a frame is submitted masked only when both eyes were drawn this frame with exactly the layout the game submits. The layer copies the game's frame info and projection layer into storage it owns, so the game's structs are never changed and nothing is allocated per frame. Every other frame goes down exactly as the game sent it.

### Errors fall back to pass-through (SR-11)

Each of these turns masking off for the rest of the session: no D3D11 binding (D3D12 or Vulkan), `ALPHA_BLEND` not offered, no mask left to draw (every mask refused, see M4), the renderer failing to start (no D3D11.1, no `d3dcompiler_47.dll`, a D3D11 call failing), an eye swapchain the renderer can't draw into, a failed draw (device removed, say), a failed `xrReleaseSwapchainImage`, or the runtime refusing a masked frame. The cause is logged once and repeated in every mask summary line. The game always gets the downstream result.

The runtime counts as refusing the mask only when the masked xrEndFrame fails with `XR_ERROR_VALIDATION_FAILURE`, `XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED` or `XR_ERROR_LAYER_INVALID`. The layer then sends the game's own frame. Masking falls back only if that frame succeeds. If the game's frame fails too, the game gets that result and masking stays on. Any other error from the masked frame goes back to the game as it is, and masking stays on.

Some frames simply can't be masked. These go down unchanged without ending masking, and the summary line names the reason (`unmasked because`; each reason's first time in a session is also logged):

| Reason | Meaning |
| --- | --- |
| `not_drawn` | No other reason: the first frame, or the swapchain layout changed |
| `no_projection_layer` | The frame has no projection layer |
| `view_count_not_2` | The projection layer doesn't have two views (quad views or foveation) |
| `too_many_layers` | More than 16 composition layers |
| `views_invalid` | xrLocateViews reported tracking without a valid position or orientation |
| `locate_not_stereo` | A locate for another view configuration (Varjo quad views) or not two views |
| `locate_space` | Views located in another space than the projection layer's, or the frame drawn with views in another space than it is submitted in |
| `views_stale` | No usable stereo locate in this frame before the release |
| `lock_busy` | The mask lock was busy (see below) |
| `image_not_waited` | The game released an image the layer didn't see it wait on |
| `swapchain_untracked` | The layer lost track of which image is released (too many acquired, or a failed release) |
| `no_masks` | The mesh in use is empty: every rig.json mask is off or refused (M4) |

The mask lock is held while the mask is drawn. Acquire, wait and release take it normally: they run on the game's render thread, which is also where the draw runs. xrLocateViews, xrEndFrame and the summary line only try it. A miss leaves that frame unmasked (or puts off the summary to the next second) and counts in `lock misses`.

### The log

Besides M2's timing line, mode mask writes these lines:

```
Mask settings used: mode=mask box_anchor=reference_space box_center_m=0.000,-0.350,-0.500 ...
Live box on: box_center_m, box_size_m and box_rotation_deg follow the settings file, checked every 250 ms; the other keys need a game restart
Mask 1 'test_box': box half extents 0.300, 0.175, 0.200 m at 0.000, -0.350, -0.500 m, margin 0.0000 m, soft 0.0000 m in 0 rings, real_world 1.00 (alpha 0.00), 8 vertices 36 indices
Masking armed: D3D11 session, ALPHA_BLEND offered, 1 masks drawn (0 refused), 1 shells, mesh 8 vertices 36 indices (cap 65536, 393216), anchor reference_space, force_alpha_one true
Swapchain ready for masking: format 29, 2208x2112, array 1, 3 images
Masking on: first masked frame submitted with ALPHA_BLEND and source alpha (box anchor reference_space)
mask on | masked 90 of 90 frames | unmasked because - | draw cpu ms mean 0.0400 max 0.0900 | gpu ms mean 0.0300 max 0.0500 (88) | pose mismatch 0 | lock misses 0
Mask box now (live): size 0.800 x 0.350 x 0.400 m, rotation yaw 0.0 pitch 15.0 roll 0.0 deg, centre 0.000, -0.350, -0.500 m
```

The `mask` line comes once a second. `draw cpu ms` is the layer's CPU time in the draw inside xrReleaseSwapchainImage. That time is not part of the `layer ms per frame` figure on the timing line, so add the two to check SR-07's 0.3 ms. `gpu ms` comes from D3D11 timestamp queries around the draw (SR-07: 0.5 ms). `pose mismatch` counts frames where the views the mask was drawn with differ from the submitted views by more than `pose_match_mm` or `pose_match_deg` (1 mm or 0.1 degrees by default). A game that locates the next frame's views before it releases this frame's image would show it, and the box would then lag your head by a frame.

### What to check on the rig (IT-03)

1. Without `mode = mask`, iRacing looks exactly as in M2, and the log says `Mode passthrough`.
2. With `mode = mask`, the log shows `Masking armed`, `Swapchain ready for masking` and `Masking on`, then `mask on | masked N of N frames` every second. If frames go unmasked, `unmasked because` says why (on an XR-4 with quad views or foveation, look for `view_count_not_2` or `locate_not_stereo`).
3. While you drive, your real hands and the real wheel show through the box, and the rest of the image is iRacing, unchanged: no dimming, no colour shift, no passthrough outside the box.
4. Turning your head keeps the box fixed in the cockpit (it doesn't swim with your head). A small lag would show as `pose mismatch` counts.
5. No license notification from Varjo Base (ST-08).
6. Note `draw cpu ms` and `gpu ms` from the mask lines for SR-07.
7. Move the launcher's hole-size and tilt sliders while driving. The hole follows within about a quarter of a second, with no stutter, and the log shows `Mask box now (live)` lines, at most one a second.

If the box shows black instead of passthrough, the runtime is ignoring alpha: check the log for `Masking on` and for any `cause:`.

### Known limits

- The first frame of a session (and the first after the game changes its swapchain layout) is not masked. The layout is learned from each xrEndFrame, and the image may not be written after its release.
- D3D11 only. D3D12 and DXVK (Vulkan) games log the cause and pass through. They come in M14 and M15.
- One session and one stereo projection layer (the game's first). More than 16 swapchains, or more than 16 composition layers in a frame, are passed through unmasked.
- rig.json's masks sit in rig space, which is the game's reference space (or the first head pose with `box_anchor = first_head_pose`) until Anchoring; wheel masks don't turn with the wheel until RigKinematics. With the test box (no config folder) only its centre, size and rotation are live.
- A rig.json mask whose soft edge would make a torus tube reach its axis is refused (rig.json's own check covers only `minor_radius_m + margin_m`).
- Edges are hard unless a mask has a soft edge, and then they step in rings (no anti-aliasing within a ring).
