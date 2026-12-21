# Plan: seated recenter, passthrough blend mode and bench keys

Branch: `varjo-xr4-integration-dev/seated-recenter` (from main at fadf1d2).
Owner: varjo-xr4-integration-dev (the legacy bench in `varjo-openxr/simracingxr`).
Serves SR-01 (alpha blend), SR-04 (one centre key), tests IT-05 and ST-04 on the rig.

Rig test findings this fixes:

1. The mask shapes sit far below eye level. The rig primitives are placed around a seated
   head origin (seat at y -0.55 m, wheel hub at y -0.15 m), but they are drawn in the
   runtime's LOCAL space as is, with `rigPose` identity. On the rig the LOCAL origin is
   not at the seated head, so everything lands near the floor.
2. There is no recenter.
3. "Environment blend mode: not ALPHA_BLEND": the runtime (or a layer in front of it,
   VectorXR and SteadyXR are in the chain) did not list ALPHA_BLEND, so the bench submits
   OPAQUE and the cutout draws as solid colour.
4. TAB and g/r/s seem to do nothing: keys are read only from the console, so they are lost
   while the mirror window (or the headset view) has focus; and g/r/s only choose the edit
   mode, the shape moves with + and -, which the help doesn't make obvious.

Keep compatible with the coming implicit layer (iRacing only) and the D3D11/D3D12/Vulkan
renderers: the recenter logic and the key polling live in small files with no D3D or bench
dependencies, so the layer can reuse them.

## Step 1: seated anchor and recenter (SR-04)

Files: new `varjo-openxr/simracingxr/SeatedAnchor.hpp/.cpp`, `main.cpp`, `RigCalibration.cpp`
(help text only).

- `XrPosef SeatedAnchor::fromHeadPose(const XrPosef& head)`: keeps the head position and
  only the yaw of its orientation (pitch and roll dropped), so leaning or looking down at
  the moment of recenter doesn't tilt the rig.
- In main: create a VIEW reference space. Each frame, locate VIEW in appSpace. On the first
  frame where position and orientation are both valid, and whenever the recenter key is
  pressed, set `anchor = fromHeadPose(viewPose)` and print `Recentred at (x y z) yaw N deg`.
- Rig state passed to the renderer uses `rigPose = anchor * config.rigPose` (pose compose).
- Key: `c` = recenter (not used yet). Help text lists it.
- Acceptance: on the rig, shapes appear around the seated head at start; looking straight
  ahead and pressing c puts the wheel in front of the hands.

## Step 2: keys work from the mirror window and the console (fix 4)

Files: new `varjo-openxr/simracingxr/KeyPoller.hpp/.cpp`, `main.cpp`, `RigCalibration.cpp`.

- `KeyPoller` reads key presses with `GetAsyncKeyState` (edge detected, one press per key
  down) only while the foreground window belongs to this process (console or mirror), and
  returns the same chars the console path gives ('\t', 'g', '+', ...). The console path
  stays for when stdin is a console; presses are not counted twice.
- Prints once which input is used, as today.
- Help and selection lines say "g/r/s choose what + and - change"; printing the selection
  after TAB stays.
- Acceptance: with the mirror window focused, TAB selects, g then x then + moves the shape.

## Step 3: blend mode diagnostics (SR-01, fix 3)

Files: `main.cpp`.

- Print every blend mode the runtime lists (names, in order) and the runtime path.
- When ALPHA_BLEND is missing, print the likely causes: another API layer in the chain
  (list them, VectorXR and SteadyXR were present), the active runtime not Varjo, or mixed
  reality off in Varjo Base; and how to test with only our layer
  (`DISABLE_...` variables for the other layers).
- No forced ALPHA_BLEND: the runtime rejects a mode it didn't list (xrEndFrame fails).
- Acceptance: the console line says which modes were listed; the person reruns with the
  other layers disabled to tell whether a layer hides ALPHA_BLEND.

## Step 4: tests and proof

- unit-tester: unit tests for `SeatedAnchor::fromHeadPose` (yaw-only, position kept) and
  `KeyPoller` edge detection with a fake key-state function.
- Windows CI build, run log at `tests/results/runs/varjo-xr4-integration-dev-seated-recenter.log`,
  rig screenshots from the person.

## Not in this plan

- srxr.exe not launching iRacing with the layer (frontend-dev / openxr-integration-dev; the
  implicit layer that activates only in iRacing replaces it).
- Wheel button for recenter (needs DirectInput; follows once the key works on the rig).
