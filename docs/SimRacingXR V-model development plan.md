# SimRacingXR V-model development plan

Dec 17, 2026 · @mahmud istiak

## Overview

SimRacingXR makes your real hands, wheel, button box and legs visible inside iRacing, Le Mans Ultimate, Assetto Corsa EVO, Assetto Corsa and RaceRoom on the Varjo XR-4. This plan builds it as a V-model. Each level on the left side (requirements, architecture, module design) has a test level on the right side that proves it, and a phase closes only when its tests pass.

The starting point is commit 9a48d16. It is a calibration bench built on helloxr, with RigConfig, D3D11RigScene, RigCalibration and HandGestures, and no automated tests. So every test starts as **Not run**, and the result tables fill in as the work goes.

*Diagram: Each design level on the left is proven by the test level across from it (V-model · 4 design levels, 4 test levels)*

The bottom of the V is the 11-step build. Each test level checks only what the level across from it defined.

## Where everything is

Read [rules.md](v-model/rules.md) before any change, then the file of the phase you are working in. Open the others only when the work needs them, and search by ID (`grep -rn "SR-03" docs/v-model/`) rather than reading them all.

| File | Sections |
| --- | --- |
| [rules.md](v-model/rules.md) | Workflow for a change, Code typed by Qwen, Rules for all code, Target folder layout with owners |
| [phase-1.md](v-model/phase-1.md) | Steps 1 to 3 (prove the route), gate G1, and their tests |
| [phase-2.md](v-model/phase-2.md) | Steps 4 to 7 (trusted bench), gate G2, and their tests |
| [phase-3.md](v-model/phase-3.md) | Steps 8 and 9 (games, diagnostics), gate G3, and their tests |
| [phase-4.md](v-model/phase-4.md) | Steps 10 and 11 (advanced tracking, release), gate G4, their tests and the acceptance tests |
| [requirements.md](v-model/requirements.md) | Stakeholder requirements (UR), System requirements (SR), Traceability |
| [architecture.md](v-model/architecture.md) | Architecture, interfaces (IF), Configuration (the JSON files) |
| [modules.md](v-model/modules.md) | Module design, Reused algorithms and open-source code (licenses) |
| [diagnostics.md](v-model/diagnostics.md) | Diagnostics tiers, CPU and GPU memory and performance (budgets), How it is measured |
| [proof.md](v-model/proof.md) | Proof of a working change: screenshots, run log, run health summary |
| [testing.md](v-model/testing.md) | Which file holds each test, When each level runs, Test environment, Open questions |
| [m3-m4-mask-switch-hookup.md](v-model/m3-m4-mask-switch-hookup.md) | What the M3 and M4 branches need to use the mask switches and recenter after their rebase |
| [agents.md](v-model/agents.md) | Development agents (job, folders, tests), Agent dependencies |

## Implementation phases and gates

The 11 build steps fall into four phases, and each phase ends at a gate that only opens when its tests pass. G1 and G2 are the two checkpoints from the step plan: the route decision at step 3 and the trusted bench at step 7.

*Diagram: Four phases, each closed by a gate its tests must pass (roadmap · 4 phases, 4 gates)*

### Build steps and gate checklist

Tick items as the work goes: `[ ]` not started, `[~]` in progress, `[x]` done and verified. Unit tests are written alongside each module in the step that builds it. The tests named here keep their status in the test tables of the phase files. A gate closes only when the tests it lists, and every test named in the steps before it, have passed and been recorded.
