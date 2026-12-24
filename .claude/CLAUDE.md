# SimRacingXR

Mixed reality for sim racing on a Varjo XR-4. Before any change, read [rules.md](../docs/v-model/rules.md) (workflow, rules for all code, which agent owns which folder) and the file of the phase you work in: [phase-1](../docs/v-model/phase-1.md) (steps 1 to 3), [phase-2](../docs/v-model/phase-2.md) (4 to 7), [phase-3](../docs/v-model/phase-3.md) (8 and 9) or [phase-4](../docs/v-model/phase-4.md) (10 and 11).

Everything else (requirements, architecture, modules, budgets, tests, proof) is listed in the [plan index](../docs/SimRacingXR%20V-model%20development%20plan.md). Open a file only when the work needs it, and search `docs/v-model/` by ID (such as `SR-03`) instead of reading it all.

## Branches, commits and pull requests

Each agent puts its role (its name in `.claude/agents/`) in all three. The role is the agent that owns the work; for a planning change, it is the agent whose work the change is about.

- Branch: `<role>/<short-topic>`, for example `openxr-integration-dev/openxr-role`.
- Commit: `<role>: <message>`. A commit that only changes planning material (docs, the plan, CLAUDE.md, agent files, templates) and no source code, test scripts, integration or diagnostics files starts `plan(<role>): <message>` instead.
- Pull request title: `[<role>] <title>`, with the agents involved listed at the top of the description.

## Code typed by Qwen

The six developer agents don't type source code themselves: they plan each step, hand it to a local Qwen model with `scripts/qwen-do.sh` (`qwen-do.ps1` on Windows), and review the diff. If it prints `FALLBACK`, the agent writes the step itself. Commands and limits are in [rules.md](../docs/v-model/rules.md); `/build <feature>` runs the whole loop.
