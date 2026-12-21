# qwen-do: one coding step typed by Qwen (local, through Ollama) for a SimRacingXR dev agent.
# The dev agent plans the step and reviews the diff; Qwen types it, builds and tests, and commits.
# Usage:  pwsh scripts/qwen-do.ps1 <role> "<task>"
param(
  [Parameter(Mandatory = $true, Position = 0)]
  [ValidateSet("frontend-dev", "model-algorithm-dev", "diagnostics-dev", "memory-management-dev",
               "varjo-xr4-integration-dev", "openxr-integration-dev")]
  [string]$Role,
  [Parameter(Mandatory = $true, Position = 1)][string]$Task
)

$OllamaUrl = if ($env:OLLAMA_URL) { $env:OLLAMA_URL } else { "http://localhost:11434" }  # or http://<PC-IP>:11434
$Model     = if ($env:QWEN_MODEL) { $env:QWEN_MODEL } else { "qwen-cc" }
# Fallback check: if Ollama doesn't answer or doesn't have the model, stop with exit code 3
# and tell the calling agent to type this step itself with Claude.
try {
  $tags = Invoke-RestMethod -Uri "$OllamaUrl/api/tags" -TimeoutSec 5
} catch {
  "qwen-do: FALLBACK - Ollama not reachable at $OllamaUrl ($($_.Exception.Message))."
  "qwen-do: Write this step yourself with Claude."
  exit 3
}
if (-not ($tags.models | Where-Object { $_.name -eq $Model -or $_.name -like "${Model}:*" })) {
  "qwen-do: FALLBACK - Ollama at $OllamaUrl has no model '$Model' (pull or create it first)."
  "qwen-do: Write this step yourself with Claude."
  exit 3
}

New-Item -ItemType Directory -Force -Path ".qwen" | Out-Null
$Log = ".qwen/last-run.log"

$Prompt = @"
You are typing code for the SimRacingXR agent $Role.
Read .claude/CLAUDE.md and .claude/agents/$Role.md first, then the plan sections they name.

Task:
$Task

Rules:
- Touch only the files this task lists, and only inside the folders $Role owns (see .claude/agents/$Role.md).
  If the task needs anything else, change nothing and say what is needed.
- Follow 'Rules for all code' in the plan: nothing tunable in the source, no per-frame allocation after warm-up,
  pass the game frame through on any error, no new library unless the task names it.
- Build and test with CMake and CTest as the Windows CI does (.github/workflows/build.yml).
- Commit on the current branch with the message '${Role}: <what changed> (<requirement and test IDs>)'.
- Finish with a 5-line summary: files changed, IDs served, build and tests run, result, anything left open.
"@

$vars = @{
  ANTHROPIC_BASE_URL             = $OllamaUrl
  ANTHROPIC_AUTH_TOKEN           = "ollama"
  ANTHROPIC_API_KEY              = ""
  ANTHROPIC_DEFAULT_OPUS_MODEL   = $Model
  ANTHROPIC_DEFAULT_SONNET_MODEL = $Model
  ANTHROPIC_DEFAULT_HAIKU_MODEL  = $Model
  CLAUDE_CODE_SUBAGENT_MODEL     = $Model
}
$saved = @{}
foreach ($k in $vars.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k); Set-Item "env:$k" $vars[$k] }
$savedCC = $env:CLAUDECODE; Remove-Item env:CLAUDECODE -ErrorAction SilentlyContinue

try {
  $tools = "Read,Edit,Write,Glob,Grep,Bash(git add:*),Bash(git commit:*),Bash(git status:*),Bash(git diff:*),Bash(cmake:*),Bash(ctest:*)"
  claude -p $Prompt --model $Model --permission-mode acceptEdits --allowedTools $tools --max-turns 80 *> $Log
  if ($LASTEXITCODE -ne 0) { "qwen-do: Qwen run exited with an error (see $Log)" }
}
finally {
  foreach ($k in $saved.Keys) { if ($null -eq $saved[$k]) { Remove-Item "env:$k" -ErrorAction SilentlyContinue } else { Set-Item "env:$k" $saved[$k] } }
  if ($savedCC) { $env:CLAUDECODE = $savedCC }
}

# Only the tail goes back to the calling agent; the full log stays in .qwen/last-run.log
Get-Content $Log -Tail 25
