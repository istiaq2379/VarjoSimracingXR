# SimRacingXR

Mixed reality for sim racing on a Varjo XR-4: the real hands, wheel, button box and legs show through inside iRacing, Le Mans Ultimate, Assetto Corsa EVO, Assetto Corsa and RaceRoom. Development follows a V-model: every requirement (UR/SR), interface (IF) and module has a test (UT/IT/ST/AT) that proves it. The plan, with all IDs, is the "SimRacingXR V-model development plan" doc.

## Agents

Six developers build, three agents verify, one reviews. Each developer edits only its own folders.

| Agent | Job | Owns |
| --- | --- | --- |
| `frontend-dev` | Desktop config editor, headset menu, calibration UI, and the shared JSON configuration | `src/frontend/`, `src/config/`, `config/`, `schemas/` |
| `model-algorithm-dev` | Algorithms and models for the wheel, button box, hands, legs and rig anchor | `src/detection/` |
| `diagnostics-dev` | Logs, Tracy profiling, frame-time sampling, crash dumps | `src/diagnostics/` (except `memory/`) |
| `memory-management-dev` | CPU and GPU memory: budgets, allocation tracking, resource pools, memory sampling, leaks | `src/diagnostics/memory/`, memory rules in every module |
| `varjo-xr4-integration-dev` | OpenXR API layer core, mask rendering, Varjo extensions, bench app, Plan B overlay | `src/varjo/` (except `games/`) |
| `game-integration-dev` | Per-game behaviour: game profiles, OpenComposite, installer, SimHub and Crew Chief coexistence | `src/varjo/games/`, `installer/` |
| `unit-tester` | Writes and runs every unit test from the module design | `tests/unit/` |
| `integration-tester` | Integration and system test checklists and harnesses; records rig results | `tests/integration/`, `tests/system/`, `tests/results/` |
| `performance-report-generator` | Turns diagnostics CSVs into the CPU, GPU and memory report against the budgets | `tools/perf/`, `reports/perf/` |
| `reviewer` | Reviews every change against the rules, interfaces, budgets and traceability; read-only | nothing |

## Workflow for a change

1. The owning developer agent implements it in its own folder and lists the requirement and test IDs it serves.
2. `unit-tester` writes or updates the unit tests from the module design, not from the code, and runs them all.
3. `reviewer` reviews the diff. Findings go back to the owner; nothing merges with open findings.
4. For rig work, `integration-tester` updates the checklist; you run it on the rig and the result is recorded.
5. At each gate (G1 to G4), `performance-report-generator` builds the report from the run's CSVs.

A change that crosses two owners' folders starts with the interface (IF-xx) agreed between them. A developer that needs something in another folder describes it and stops.

## Target layout

```
src/frontend/         ConfigEditor, HeadsetMenu, Calibration
src/config/           ConfigLoader, ConfigStore, RigConfig, Pipeline
src/detection/        WheelInput, WheelCalibration, RigKinematics, Anchoring, HandMask, PoseFilter, MaskGeometry
src/diagnostics/      Logger, Profiler, FrameSampler
src/diagnostics/memory/  MemorySampler, AllocationTracker, GpuResourcePool
src/varjo/            FrameHook, MaskRenderer, BenchHost
src/varjo/games/      GameProfiles, per-game quirks
installer/            Layer registration and install
config/               default JSON files
schemas/              JSON Schemas
tests/unit/ tests/integration/ tests/system/ tests/results/
tools/perf/ reports/perf/
```

The current code is the Varjo helloxr sample plus RigConfig, D3D11RigScene, RigCalibration and HandGestures; move it into this layout as each part is worked on.

## Rules for all code

- No tunable values in source. Sizes, offsets, keys, thresholds, device names, filter settings and routes live in the JSON files in `config/`, each checked against its schema in `schemas/`. A new setting means a schema change too.
- `pipeline.json` decides which components run and how they connect. Components register by name; the Pipeline builds them at session start.
- Varjo runs one OpenXR app at a time: during a race only the API layer runs inside the game. The bench app is for calibration only.
- Use only features that run without a Varjo Base Pro license. Anything else needs a note in the plan first.
- The layer must never black out or freeze the game: on any error, pass the frame through unchanged and log the cause.
- Budgets at 90 Hz: layer CPU ≤ 0.3 ms and mask GPU ≤ 0.5 ms per frame; memory added to the game CPU ≤ 100 MB and VRAM ≤ 256 MB, with no growth over a 60-minute race. These are proposals until measured.
- No allocation on the per-frame path after warm-up, CPU or GPU.
- Commit messages and summaries name the requirement and test IDs (for example `SR-03, UT-06`).

## Config files (`%LOCALAPPDATA%\SimRacingXR\config`)

`rig.json`, `calibration.json`, `pipeline.json`, `input.json`, `games.json`, `diagnostics.json`. JSON with comments allowed; no XML.

## Reused open-source code

OpenXR-Layer-Template (layer skeleton), Dear ImGui and ImGuizmo (front end), nlohmann/json, json-schema-validator and quicktype (config), Eigen (fits), spdlog and Tracy (diagnostics), GoogleTest (unit tests). Check each license before adding it.
