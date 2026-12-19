---
description: Plan a change with the owning dev agent, have Qwen type it step by step, review every step
argument-hint: <feature description>
---
Feature: $ARGUMENTS

Follow "Workflow for a change" and "Code typed by Qwen" in the V-model plan (linked from .claude/CLAUDE.md).

1. Find the owning dev agent for each part from "Development agents" in the plan. Read only the code you need.
   Write a plan to `docs/plan/<short-name>.md`: small numbered steps; for each step the owning role, the files
   to touch (inside that role's folders), signatures, requirement and test IDs, and acceptance criteria.
   Show me the plan and wait for my OK.
2. After my OK, on the owner's branch (`<role>/<short-topic>`), for each step in order:
   a. Run `bash scripts/qwen-do.sh <role> "Implement step N of docs/plan/<short-name>.md"` with a 1800000 ms timeout
      (`pwsh scripts/qwen-do.ps1 <role> "..."` on Windows). If it prints `FALLBACK` (exit code 3: Ollama isn't
      reachable or has no model), write the step yourself with Claude, with the role's commit prefix, note in the
      report that Claude typed it, and try qwen-do again for the next step.
   b. Review `git diff HEAD~1` against the step and the "Rules for all code". If anything is wrong, run qwen-do again
      with exact fix instructions (file, line, what is wrong, what it should be). At most 3 fix rounds per step,
      then stop and ask me. Fix only tiny things (3 lines or fewer) yourself, in a commit with the role's prefix.
3. Hand over to unit-tester for the unit tests, then reviewer, as the workflow says.
4. At the end, give me a short report: steps done, review findings, anything left open.
