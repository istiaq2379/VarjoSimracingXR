# SimRacingXR

Mixed reality for sim racing on the Varjo XR-4. SimRacingXR lets you see your real hands, steering wheel, button box, legs and pedals inside the game, while the rest of the view stays the virtual car and track.

## Goal

When you sit in a VR sim rig, you lose sight of your own hands and controls. The goal of SimRacingXR is to bring them back, without giving up anything the driver cares about:

- Your hands on the wheel and the real wheel rim, turning with your steering, are visible throughout a race.
- The masks stay locked to the rig. You set the centre once with one key, and they don't drift when you move your head or recentre.
- iRacing keeps running at 90 FPS with the best image quality, and the game image is never blacked out or frozen, even if tracking fails.
- It runs on an XR-4 without a Varjo Base Pro license.
- It works in iRacing first, then Le Mans Ultimate and Assetto Corsa EVO, and later Assetto Corsa and RaceRoom.
- You calibrate once on the bench and reuse that calibration in every game.
- It installs once, switches on or off per game, and runs alongside SimHub and Crew Chief.
- Every setting lives in JSON files, so changes need no rebuild.

## How it works

The XR-4's cameras show the real world (passthrough), and SimRacingXR lets that passthrough into the game image only where the rig is. The planned main route is an OpenXR API layer inside each game that makes the game image transparent inside mask volumes for the wheel, hands, button box and footwell. If that route fails its first test, the fallback is a native Varjo overlay with blend control masks. The route is decided at the first gate.

The wheel mask comes from a one-time calibration and the steering angle read from the wheel, so no camera vision is needed. Hand masks come from Varjo's hand tracking, and the rig pose is stored against a Varjo marker, a spatial anchor or stage space. A separate bench app is used for calibration only, because Varjo runs one OpenXR app at a time.

## Status

Early development. The repo holds a calibration bench built on Varjo's OpenXR helloxr sample (in `varjo-openxr/`), with rig mask primitives, calibration editing and hand gestures, and the skeleton of the OpenXR API layer (in `src/varjo/`), which passes every call through and logs frame timing. The layer's unit tests run on Windows in CI on every push; nothing has run on the rig yet.

The work follows a V-model: every requirement has a test that proves it, and each phase closes only when its tests pass.

## Build and test

Windows 64-bit, Visual Studio 2022 or later with the C++ workload, and CMake 3.20 or later. From the repository root:

```
cmake -S varjo-openxr -B build/bench -A x64
cmake --build build/bench --config Release

cmake -S src/varjo -B build/varjo -A x64
cmake --build build/varjo --config Release

cmake -S tests/unit -B build/unit -A x64
cmake --build build/unit --config Debug
ctest --test-dir build/unit -C Debug --output-on-failure
```

The first builds the bench app, the second the layer DLL with its manifest beside it, and the third the unit tests (the first configure fetches GoogleTest). Every push runs the same steps on GitHub's Windows runner ([Build workflow](.github/workflows/build.yml)), checks the layer's export, manifest and static C++ runtime, and writes a run log with the run health summary. Each run keeps the Release bench app, the Release layer and the run log as downloadable artifacts.

## Where to look

- [SimRacingXR V-model development plan](docs/SimRacingXR%20V-model%20development%20plan.md): requirements, architecture, modules, the build steps and gates, every test, and the performance budgets. It is a short index; the content is in `docs/v-model/`, one file per phase and topic.
- [Development path](docs/development-path.md): the review of the starting code and the licensing notes.
- `.claude/agents/`: the ten Claude Code agents that build, test and review the work.
