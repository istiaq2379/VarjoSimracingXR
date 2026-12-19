#!/usr/bin/env bash
# qwen-do: one coding step typed by Qwen (local, through Ollama) for a SimRacingXR dev agent.
# The dev agent plans the step and reviews the diff; Qwen types it, builds where it can, and commits.
# Usage:  bash scripts/qwen-do.sh <role> "<task>"
#   role: frontend-dev | model-algorithm-dev | diagnostics-dev | memory-management-dev |
#         varjo-xr4-integration-dev | openxr-integration-dev
#   task: plan file and step, files to touch, signatures, requirement and test IDs, tests that must pass.
set -euo pipefail

ROLES="frontend-dev model-algorithm-dev diagnostics-dev memory-management-dev varjo-xr4-integration-dev openxr-integration-dev"
ROLE="${1:-}"
TASK="${2:-}"
if [[ -z "$ROLE" || -z "$TASK" || " $ROLES " != *" $ROLE "* ]]; then
  echo "usage: bash scripts/qwen-do.sh <role> \"<task>\"   (role is one of: $ROLES)" >&2
  exit 2
fi

OLLAMA_URL="${OLLAMA_URL:-http://192.168.178.35:11434}"   # Ollama on the Windows PC (5090)
MODEL="${QWEN_MODEL:-qwen-cc}"
LOG_DIR=".qwen"

# Fallback check: if Ollama doesn't answer or doesn't have the model, stop with exit code 3
# and tell the calling agent to type this step itself with Claude.
TAGS="$(curl -sS -m 5 "$OLLAMA_URL/api/tags" 2>&1)" || {
  echo "qwen-do: FALLBACK - Ollama not reachable at $OLLAMA_URL ($TAGS)."
  echo "qwen-do: Write this step yourself with Claude. (Check the PC is on and Ollama listens on the LAN; inside a sandbox the network may be blocked: run qwen-do outside it.)"
  exit 3
}
if ! grep -Eq "\"name\":\"$MODEL(:[^\"]*)?\"" <<<"$TAGS"; then
  echo "qwen-do: FALLBACK - Ollama at $OLLAMA_URL has no model '$MODEL' (pull or create it first)."
  echo "qwen-do: Write this step yourself with Claude."
  exit 3
fi

mkdir -p "$LOG_DIR"
LOG="$LOG_DIR/last-run.log"

PROMPT="You are typing code for the SimRacingXR agent $ROLE.
Read .claude/CLAUDE.md and .claude/agents/$ROLE.md first, then the plan sections they name.

Task:
$TASK

Rules:
- Touch only the files this task lists, and only inside the folders $ROLE owns (see .claude/agents/$ROLE.md).
  If the task needs anything else, change nothing and say what is needed.
- Follow 'Rules for all code' in the plan: nothing tunable in the source, no per-frame allocation after warm-up,
  pass the game frame through on any error, no new library unless the task names it.
- Build and test with CMake and CTest where this machine can (the code is Windows, MSVC and D3D11).
  If it cannot build here, say so in the summary; the Windows CI builds and runs the unit tests.
- Commit on the current branch with the message '$ROLE: <what changed> (<requirement and test IDs>)'.
- Finish with a 5-line summary: files changed, IDs served, build and tests run, result, anything left open."

# Unset CLAUDECODE so the nested instance starts cleanly; every request goes to Ollama, none to Anthropic.
env -u CLAUDECODE \
  ANTHROPIC_BASE_URL="$OLLAMA_URL" \
  ANTHROPIC_AUTH_TOKEN="ollama" \
  ANTHROPIC_API_KEY="" \
  ANTHROPIC_DEFAULT_OPUS_MODEL="$MODEL" \
  ANTHROPIC_DEFAULT_SONNET_MODEL="$MODEL" \
  ANTHROPIC_DEFAULT_HAIKU_MODEL="$MODEL" \
  CLAUDE_CODE_SUBAGENT_MODEL="$MODEL" \
  CLAUDE_CODE_MAX_CONTEXT_TOKENS="65536" \
  claude -p "$PROMPT" \
    --model "$MODEL" \
    --permission-mode acceptEdits \
    --allowedTools "Read,Edit,Write,Glob,Grep,Bash(git add:*),Bash(git commit:*),Bash(git status:*),Bash(git diff:*),Bash(cmake:*),Bash(ctest:*)" \
    --max-turns 80 \
  > "$LOG" 2>&1 || echo "qwen-do: Qwen run exited with an error (see $LOG)"

# Only the tail goes back to the calling agent; the full log stays in .qwen/last-run.log
tail -n 25 "$LOG"
