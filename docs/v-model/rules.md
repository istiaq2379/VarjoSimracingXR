# Rules and workflow

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

## Workflow for a change

1. The owning developer agent makes the change in its own folders, with Qwen typing the code (see "Code typed by Qwen"), and lists the requirement and test IDs it serves.
2. unit-tester writes or updates the unit tests and runs them all.
3. For a change in behaviour, the change is run (on the rig for rig work), and the PR gets its proof: screenshots in the description and the run log committed (see [proof.md](proof.md)).
4. reviewer reviews the diff and the proof. Findings, including missing proof, go back to the owner as a PR comment, and you decide whether to merge. reviewer never approves; when the proof check passes, the final review is yours.
5. For rig work, integration-tester updates the test checklist and records the result.
6. At each gate, performance-report-generator builds the report from the run's CSVs.

A change that crosses two owners' folders starts with the interface (IF-xx) agreed between them. A developer that needs something in another owner's folder describes it and stops.

## Code typed by Qwen

The developer agents plan and review; a local Qwen model, run through Ollama, types the code. Nothing in a Qwen run goes to Anthropic or any cloud service: requests go to `OLLAMA_URL` (by default `http://localhost:11434`) and the model `QWEN_MODEL` (by default `qwen-cc`).

1. The owning developer agent writes the step: the plan file and step number (plans go in `docs/plan/`), the files to touch inside its own folders, the signatures, the requirement and test IDs, and the tests that must pass.
2. It runs `bash scripts/qwen-do.sh <role> "<task>"` (`pwsh scripts/qwen-do.ps1 <role> "<task>"` on Windows) with a Bash timeout of 1800000 ms, one step per call. Qwen reads .claude/CLAUDE.md and the agent's file, types the change, builds and tests with CMake and CTest where the machine can (the Mac cannot build the D3D11 code; the Windows CI does), and commits on the current branch as `<role>: <message> (<IDs>)`.
3. The agent reads `git diff HEAD~1`, not whole files, and checks it against the step, its folders and the rules below. If something is wrong it runs qwen-do again with exact fix instructions (file, line, what is wrong, what it should be), at most three rounds, then stops and asks you. It fixes only tiny things (three lines or fewer) itself. It reads `.qwen/last-run.log` (not committed) only when the summary shows an error.
4. Fallback to Claude: qwen-do first checks that Ollama answers and has the model. If not, it changes nothing, prints `qwen-do: FALLBACK` and exits with code 3, and the agent writes the step itself with Claude, as before Qwen, with the same commits, and says in its summary that Claude typed it. Qwen is never required: you can also tell an agent to write a step itself at any time. In a sandboxed session localhost may be blocked, which also shows as FALLBACK; run qwen-do outside the sandbox to use Qwen.
5. The rest of the workflow is unchanged: unit-tester writes and runs the unit tests from the module design, reviewer reviews, and a change in behaviour carries its proof.

`/build <feature>` (.claude/commands/build.md) runs steps 1 to 3 for a whole feature, after you approve the plan.

## Rules for all code

The system requirements already set most of the rules: nothing tunable in the source and all wiring in pipeline.json (SR-14 and Configuration), only features free on the XR-4 (SR-06), the CPU, GPU and memory budgets (SR-07, SR-08), and pass-through on any error (SR-11). On top of those:

- A new setting needs a schema change too.
- A feature that needs a Varjo Base Pro license gets a note in the plan before it is used.
- No allocation on the per-frame path after warm-up, on the CPU or the GPU.
- Commit messages and change summaries name the requirement and test IDs they serve, for example `SR-03, UT-06`. Branch, commit and pull request names carry the agent's role (see .claude/CLAUDE.md).
- Check a library's license before adding it, and add it to the reuse table in [modules.md](modules.md).
- Diagnostics never take the game down: a diagnostics failure drops its sample and carries on, and nothing in diagnostics throws out of a layer entry point (SR-11, SR-16).
- A PR that changes behaviour carries proof that it works: screenshots and a committed run log. The `proof` check on GitHub comments on the pull request when either is missing. A PR that changes only documentation (`.md` and `.txt` files) or test scripts (`tests/`) needs neither.

## Target folder layout

```
src/frontend/            ConfigEditor, HeadsetMenu, Calibration  [frontend-dev]
src/config/              ConfigLoader, ConfigStore, RigConfig, Pipeline  [frontend-dev]
src/detection/           WheelInput, WheelCalibration, RigKinematics, Anchoring, HandMask, PoseFilter, MaskGeometry  [model-algorithm-dev]
src/diagnostics/         Logger, Profiler, FrameSampler, Counters, CrashReporter  [diagnostics-dev]
src/diagnostics/memory/  MemorySampler, AllocationTracker, GpuResourcePool  [memory-management-dev]
src/varjo/               LayerDispatch, FrameHook, MaskRenderer, BenchHost  [varjo-xr4-integration-dev]
src/openxr/              GameProfiles, GameQuirks  [openxr-integration-dev]
installer/               Layer registration and install  [openxr-integration-dev]
config/                  Default JSON files  [frontend-dev]
schemas/                 JSON Schemas  [frontend-dev]
tests/unit/              Unit tests; results in tests/results/unit.csv  [unit-tester]
tests/integration/  tests/system/  Rig tests; results in tests/results/integration.csv  [integration-tester]
tests/results/runs/      Run logs  [every developer]
tools/perf/  reports/perf/  Performance report  [performance-report-generator]
tools/openxr/            OpenXR checks  [openxr-integration-dev]
```

Today's code (the helloxr sample with RigConfig, D3D11RigScene, RigCalibration and HandGestures) moves into this layout as each part is worked on. Until a part moves, the legacy bench in `varjo-openxr/` belongs to varjo-xr4-integration-dev; a part that moves goes to the owner of its new folder. Repo-level files (`README.md`, `.gitattributes`, `.github/`, `docs/`, `.claude/CLAUDE.md`) belong to no agent: an agent changes one in its own commit when its work needs it (a status in the plan, a build step in CI), and the person driving the agents approves the change in review. The Windows build workflow (`.github/workflows/build.yml` and `.github/scripts/`) is kept in step with the CMake projects by varjo-xr4-integration-dev, which owns the code it builds, and the unit test steps by unit-tester.
