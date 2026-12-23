# Proof of a working change

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

Every pull request that changes behaviour (code, config, schemas, installer) carries proof that it works. A documentation change never needs proof: a pull request that changes only documentation (any `.md`, `.txt`, `.doc` or `.docx` file, wherever it lives, and anything under `docs/`), developer scripts (anything under `scripts/`, such as qwen-do), test scripts (anything under `tests/`), `.claude/`, `.github/` or recorded results needs no screenshots and no run log.

1. **Screenshots** in the pull request's Proof section: the change working, in the headset view, the game or the bench, as fits the change. A short clip counts.
2. **A run log**, committed in the pull request at `tests/results/runs/<branch>.log`, with every `/` in the branch name replaced by `-`. It is the log of a run of the pull request's code, and it ends with the run health summary below. A rerun replaces the file. The owning developer commits the log for its own pull request, so `tests/results/runs/` is the one folder every developer may write to.

The `proof` check (`.github/workflows/pr-proof.yml`) runs on every pull request. It fails, and comments on the pull request with what is missing, when there's no image or clip in the description, no run log at that path, or a log without the summary or with `result=FAIL`. reviewer checks the same, plus that the log's commit is the pull request's code and that the numbers are real. Neither blocks the merge: the comment tells you what is missing, and the final review and the merge are yours.

The Logger writes the summary at session end from the run's own samples (IF-09), in both diagnostics tiers. Values come from the same samples the diagnostics CSV holds; in production mode no CSV is written and `csv_rows` reads `n/a`. The budgets are the ones in [diagnostics.md](diagnostics.md):

```text
=== SimRacingXR run health ===
commit=3698513 branch=varjo-xr4-integration-dev/example date=2026-12-17T08:30:00Z
target=iRacing varjo_base=4.10 duration_s=1500 warmup_s=300
layer_loaded=yes state=masking
mode=development frames_seen=135000
errors=0 passthrough_fallbacks=0 crash=no clean_shutdown=yes
hook_cpu_ms_p99=0.21 budget=0.30 PASS
mask_gpu_ms_p99=0.34 budget=0.50 PASS
missed_frames=3 baseline=3 PASS
cpu_private_growth_mb_per_h=0.4 budget=2 PASS
gpu_dedicated_growth_mb=0 budget=0 PASS
csv_rows=1500 expected=1500 gaps=0 PASS
openxr_validation_errors=n/a
result=PASS
```

| Indicator | Shows | From |
| --- | --- | --- |
| layer_loaded, state | The layer (or the bench) started and reached its working state | FrameHook state (SR-09) |
| mode, frames_seen | Which diagnostics tier ran; the layer saw the game's frames (about duration_s × 90) | Counters (SR-15) |
| errors, passthrough_fallbacks, crash, clean_shutdown | Nothing broke; any fallback to pass-through has its cause in the log above; a crash names its dump and record | Logger, CrashReporter (SR-11, SR-16) |
| hook_cpu_ms_p99, mask_gpu_ms_p99 | Time per frame within budget | FrameSampler (SR-07) |
| missed_frames | No more missed 90 Hz frames than the baseline run with the layer off | FrameSampler (SR-07) |
| cpu_private_growth_mb_per_h, gpu_dedicated_growth_mb | Memory stays flat after warm-up | Memory sampling (SR-08) |
| csv_rows | The diagnostics CSV has a row every second, or `n/a` in production mode | Sampler (IT-09) |
| openxr_validation_errors | Errors the core validation layer reports for SimRacingXR, or `n/a` when the run didn't have it in the chain | tools/openxr (IT-15) |
| result | PASS only when every line above passes | Logger |

Until the Logger exists (step 9), the run log is the app's console output from the run, followed by the summary with every indicator the code can't measure yet written as `n/a`. `result=PASS` then means that the indicators it does show all pass and that the screenshots show the change working.
