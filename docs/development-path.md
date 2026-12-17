# SimRacingXR – review of commit 9a48d16 and development path (Nov 2026)

## Where the repo stands
- One commit (2026-09-15, "passthrough object masking for Varjo XR-4"): Varjo OpenXR helloxr sample renamed to simracingxr, plus RigConfig (box/cylinder/torus mask primitives, text persistence), D3D11RigScene (solid calibration shapes / alpha-0 cutout), RigCalibration (keyboard + pinch/fist editing), HandGestures (XR_EXT_hand_tracking), opaque virtual environment, ALPHA_BLEND selection.
- Only uncommitted change: vendor/OpenXRLoader/licenses/LICENSE — line endings only.

## Licensing
- The dev headset is an XR-4 bought before 25 March 2025 -> Varjo Base Legacy license: all features included up to Varjo Base 4.10 without Pro. Pro features added after 4.10 (e.g. saving/loading masks in Varjo Base, 4.11+) are not included. Exception: Legacy licenses issued with a key after a repair/replacement may be affected.
- Free for every XR-4 (not on the Pro list): OpenXR ALPHA_BLEND with alpha masks, hand tracking, marker tracking, spatial anchors, depth test / environment depth estimation.
- Pro for XR-4s bought after the cutoff: blend control masks, multi-app priority, chroma key, eye tracking analytics, camera data stream, video post-process shaders. Legacy very likely covers the first three (they predate 4.10) — confirm by checking for the license notification.
- Using a Pro feature without a license is not blocked; Varjo Base shows a notification over the headset view -> use it as a test signal.
- The sample's eye-tracking analytics code is behind USE_EYE_TRACKING_ANALYTICS_API_PREVIEW (not defined).

## Architecture
- Varjo runs only one OpenXR app at a time; OpenXR apps can't set compositor priority. SimRacingXR opens its own session, so it cannot run alongside iRacing / LMU / ACE. Today it is a calibration/test bench.
- Main route: OpenXR API layer inside the game (iRacing, LMU since v1.4, ACE native OpenXR; AC / RaceRoom via OpenComposite). Hook xrEndFrame -> ALPHA_BLEND + SOURCE_ALPHA, write alpha 0 into the game image where the mask is; hand trackers in the game's session; game frame timing. Works on any XR-4, no Pro.
- Second route (available on the Legacy headset): native Varjo SDK overlay with blend control masks, like Lab Tools. Separate process, works over OpenVR games too, no game swapchain handling. Limits: only one app can use blend control masks (not together with Lab Tools), only usable by Legacy/Pro owners, hand tracking may not be available outside OpenXR (to verify).
- Baseline to compare against: Varjo Lab Tools masking (mesh masks anchored to world, Varjo marker, controller/tracker; video depth test for hands).

## Code issues found
1. Steering angle hard-coded: main.cpp calls rigCalibration.makeState(0.0f).
2. Default hubAxis (0,0,1) doesn't match the -0.35 rad (~20°) tilt of rim/hub. hubCenter/hubAxis aren't editable and don't follow a moved rim -> derive from the rim primitive.
3. 'v' collision: calibration toggles virtual environment AND gotKey() toggles Varjo view offset.
4. rigPose lives in LOCAL space and isn't editable -> any recenter shifts the mask. Use a Varjo marker or spatial anchor.
5. Pinch grab compares LOCAL-space hand positions with rig-local centers, ignores steering rotation.
6. Dilation along per-face normals cracks box edges and cylinder cap rims in mask mode -> inflate extents/radii.
7. Only the D3D11 renderer draws the rig.
8. rig_calibration.txt is relative to the working directory.

## Development path
- Phase 0 – Cleanup + baseline: .gitattributes, README, strip unused helloxr features; try Lab Tools masking in iRacing (marker on rig, marker on wheel hub, depth test for hands) and confirm no license notification.
- Phase 1 – Correct bench: fix issues 2–6; steering via DirectInput (Logitech G Pro) x rotation range (telemetry/SimHub fallback); anchor rig with a Varjo marker; auto-calibrate wheel axis by spinning lock-to-lock and fitting a circle.
- Phase 2 – Route spike: minimal API layer in iRacing cutting a hard-coded box; then LMU, ACE. Optionally a minimal native blend-control-mask overlay for comparison. Pick the route.
- Phase 3 – Shared core + chosen route: static lib (RigConfig, RigScene, gestures, calibration) used by bench and runtime, same calibration file; installer; per-game enable list.
- Phase 4 – Hands: hand-tight capsule masks from joints; fallback volume around the wheel.
- Phase 5 – Legs, button box, in-game: footwell mask; depth-gated cockpit volume (R&D); button box highlight from HID input; optional virtual hands in game.
