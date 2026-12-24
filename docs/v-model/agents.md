# Development agents

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

Ten Claude Code agents split the work: six developers build, three agents verify, and a read-only reviewer checks every change. Each developer edits only its own folders; unit tests are written by the unit tester from the module design, not by the developer who wrote the code. When an interface changes, the owners on both sides agree it first. The agent files live in the repo under .claude/agents/ and follow the workflow and rules below.

| Agent | Job | Owns | Tests covering its work |
| --- | --- | --- | --- |
| frontend-dev | Config editor, headset menu, calibration UI, and the shared JSON configuration | src/frontend, src/config, config/, schemas/ | UT-01 to UT-03, UT-09, UT-10, UT-18, UT-19, UT-22, IT-07, IT-13, IT-14 |
| model-algorithm-dev | Wheel, button box, hand, leg and anchor models and their algorithms | src/detection | UT-04 to UT-08, UT-11 to UT-13, UT-20, UT-21, IT-04 to IT-06, IT-12 |
| diagnostics-dev | Production diagnostics (crash dumps and crash records, the capped log, the run health summary) and development diagnostics (counters, timestamps, Tracy profiling, frame-time sampling, the diagnostics CSV) | src/diagnostics (except memory/) | UT-16, UT-32, UT-33, IT-09, IT-16, ST-10 |
| memory-management-dev | CPU and GPU memory budgets, allocation tracking, GPU resource pool, leak hunting | src/diagnostics/memory, and the memory rules in every module | UT-16, IT-09, ST-06 |
| varjo-xr4-integration-dev | The layer itself (LayerDispatch, FrameHook), mask rendering, Varjo extensions, bench app, Plan B overlay | src/varjo, and varjo-openxr/ until today's bench code moves into src/ | UT-14, UT-15, UT-23, UT-24, IT-01, IT-02, IT-03, IT-06, IT-10, ST-01, ST-07, ST-08 |
| openxr-integration-dev | Gets the layer into each game's OpenXR chain and proves it correct there: registration and the installer, per-game profiles and quirks (native OpenXR and OpenComposite), layer order and coexistence, and OpenXR validation runs in every game | src/openxr, installer/, tools/openxr | UT-17, IT-02, IT-03, IT-08, IT-11, IT-15, ST-09 |
| unit-tester | Writes and runs every unit test from the module design | tests/unit, tests/results/unit.csv | UT-01 to UT-24, UT-32, UT-33 |
| integration-tester | Rig checklists and harnesses for integration and system tests; records results | tests/integration, tests/system, tests/results/integration.csv | IT-01 to IT-16, ST-01 to ST-10 |
| performance-report-generator | Turns diagnostics CSVs into the CPU, GPU and memory report against the budgets | tools/perf, reports/perf | ST-05, ST-06 |
| reviewer | Reviews every change against the rules, interfaces, budgets and traceability; read-only | nothing | All changes |

## Agent dependencies

An arrow points from an agent to the agent whose work it needs, labelled with the interface it goes through. Every developer also reads its settings through IF-06 and logs through IF-09; the diagram draws those two only where they are the main link.

```mermaid
flowchart TB
  subgraph DEV[Developers]
    OX[openxr-integration-dev]
    VX[varjo-xr4-integration-dev]
    MA[model-algorithm-dev]
    MM[memory-management-dev]
    FE[frontend-dev]
    DG[diagnostics-dev]
  end
  VX -->|IF-10 profiles, quirks| OX
  OX -->|IF-10 layer DLL| VX
  VX -->|IF-02, IF-04| MA
  VX -->|GpuResourcePool| MM
  VX -->|IF-07, IF-08| FE
  OX -->|IF-06| FE
  MA -->|IF-06| FE
  MA -->|IF-09| DG
  MM -->|IF-09| DG
  FE -->|IF-09| DG
  DG -->|IF-06| FE
  UT[unit-tester] -.->|module design| DEV
  IT[integration-tester] -.->|IT and ST runs| DEV
  PR[performance-report-generator] -.->|CSV| DG
  PR -.->|CSV| MM
  PR -.->|recorded runs| IT
  RV[reviewer] -.->|every change| DEV
```

| Layer | Agent | Needs work from | Through |
| --- | --- | --- | --- |
| 1 | frontend-dev | diagnostics-dev | IF-09: ConfigLoader logs a refused file |
| 1 | diagnostics-dev | frontend-dev | IF-06: diagnostics.json |
| 2 | memory-management-dev | diagnostics-dev, frontend-dev | IF-09: memory samples go into the diagnostics CSV; IF-06 |
| 2 | model-algorithm-dev | frontend-dev, diagnostics-dev | IF-06: rig.json, calibration.json, input.json, pipeline.json; IF-09 |
| 3 | openxr-integration-dev | varjo-xr4-integration-dev, frontend-dev, diagnostics-dev | IF-10: the layer DLL and manifest it registers and validates in each game; IF-06: games.json; IF-09 |
| 3 | varjo-xr4-integration-dev | openxr-integration-dev, model-algorithm-dev, memory-management-dev, frontend-dev, diagnostics-dev | IF-10: GameProfiles and GameQuirks say whether the layer is on and what the game submits; IF-02 and IF-04: hand joints and marker poses go into detection, mask volumes come back; GpuResourcePool for its GPU textures and buffers; IF-07: components built by the Pipeline; IF-08: the layer draws HeadsetMenu and picks up config changes; IF-09: CrashReporter's guard around each layer entry point |
| Verify | unit-tester | every developer's module design | Module design table |
| Verify | integration-tester | all six developers, once the bench (IT-01) or the layer (IT-02) runs | IF-01 to IF-10 |
| Verify | performance-report-generator | diagnostics-dev and memory-management-dev for the CSV, integration-tester for the recorded runs | The CSV in "How it is measured" |
| Verify | reviewer | every change | Rules for all code |

The layers say what a module needs before it can be finished, not the order of work. The build steps still start with the Varjo route spike on a hard-coded mask (step 3), and diagnostics is finished at step 9. frontend-dev and diagnostics-dev need each other only through IF-06 and IF-09, and openxr-integration-dev and varjo-xr4-integration-dev only through IF-10, so once those interfaces are agreed each pair builds in parallel. Before a module in a higher layer is finished, the interfaces it uses are agreed with the owners below it.
