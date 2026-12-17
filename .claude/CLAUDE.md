# SimRacingXR

Mixed reality for sim racing on a Varjo XR-4. Apart from the naming rule below, everything is in the [SimRacingXR V-model development plan](../docs/SimRacingXR%20V-model%20development%20plan.md): requirements, architecture, modules, build steps and gates, tests and budgets. Before any change, read these sections of it:

- [Development agents](../docs/SimRacingXR%20V-model%20development%20plan.md#development-agents): which folders each agent owns.
- [Workflow for a change](../docs/SimRacingXR%20V-model%20development%20plan.md#workflow-for-a-change)
- [Rules for all code](../docs/SimRacingXR%20V-model%20development%20plan.md#rules-for-all-code)
- [Target folder layout](../docs/SimRacingXR%20V-model%20development%20plan.md#target-folder-layout)

[README.md](../README.md) says what the project is and its goal.

## Branches, commits and pull requests

Each agent puts its role (its name in `.claude/agents/`, for example `frontend-dev`) in all three. The role is the agent that owns the work; for a planning change, it is the agent whose work the change is about.

- Branch: `<role>/<short-topic>`, for example `openxr-integration-dev/openxr-role`.
- Commit: `<role>: <message>`. A commit that only changes planning material (docs, the plan, CLAUDE.md, agent files, templates) and no source code, test scripts, integration or diagnostics files starts `plan(<role>): <message>` instead.
- Pull request title: `[<role>] <title>`, with the agents involved listed at the top of the description.
