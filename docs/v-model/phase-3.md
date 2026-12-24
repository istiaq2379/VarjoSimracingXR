# Phase 3: Integrate the games

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

**Step 8: Game profiles and coexistence**

- [ ] GameProfiles entries for iRacing, LMU, ACE, AC and RaceRoom, with the per-game switch
- [ ] iRacing first, then LMU and ACE, then AC and RaceRoom through OpenComposite
- [ ] One installer
- [ ] Tests: UT-17
- [ ] Run IT-02, IT-08, IT-11, IT-13 and IT-15

**Step 9: Diagnostics and performance**

- [ ] The `mode` field in diagnostics.json and its schema, shipped set to `production`
- [ ] Logger, one-second CSV Sampler and optional Tracy CPU and GPU zones in profiling builds
- [ ] Counters: core counters always on; all counters and per-frame and per-event timestamps in development mode
- [ ] Run health summary at session end, in the format in [proof.md](proof.md)
- [ ] CrashReporter: writer thread, buffers and dump path set up at load; chained unhandled-exception filter; one dump per process
- [ ] CrashReporter guard around each layer entry point in LayerDispatch (with varjo-xr4-integration-dev, IF-09), and CrashReporter in the bench
- [ ] Crash record beside each dump: versions, game, runtime, layer state, faulting module, last log lines and counters
- [ ] Dump retention cap applied at start; small dumps by default
- [ ] Release builds produce PDBs, and the build keeps them with the commit
- [ ] CPU and GPU memory sampling, frame timing and missed-frame counting, as in "How it is measured" in [diagnostics.md](diagnostics.md)
- [ ] Tests: UT-16, UT-32, UT-33
- [ ] Run IT-09 and IT-16, and record the ST-05 and ST-06 data

**G3 gate**

- [ ] IT-02, IT-08, IT-11, IT-13 and IT-15 pass
- [ ] ST-09 passes in all five games
- [ ] Diagnostics are complete, with no missing CSV rows
- [ ] The layer is within the performance budget

## Tests for this phase

### Unit tests

| ID | Module | Check | Pass when | Status |
| --- | --- | --- | --- | --- |
| UT-16 | Sampler, Logger | Write 10 samples and 10 log lines, then end the session | Fixed CSV header and columns; all lines in the log; a health summary whose values match the samples | Not run |
| UT-17 | GameProfiles, GameQuirks | iRacingSim64DX11.exe listed in games.json with its quirks, unknown.exe not | Only listed games enabled; the listed game's quirks come back as written | Not run |

### Integration tests

| ID | Interface | Setup | Pass when | Status |
| --- | --- | --- | --- | --- |
| IT-02 | IF-01, IF-10 | Layer registered, iRacing started, empty mask | Layer loads; game image unchanged | Not run |
| IT-08 | IF-01 | iRacing with SimHub and Crew Chief running | No crash or lost input over 30 min | Not run |
| IT-09 | IF-09 | iRacing session with diagnostics on | CSV row every second, no gaps; Tracy connects | Not run |
| IT-11 | IF-01 | Assetto Corsa and RaceRoom through OpenComposite | Layer loads; mask works | Not run |
| IT-13 | IF-06, IF-07 | Switch the angle source or render route in pipeline.json, restart iRacing | The new pipeline runs, no rebuild | Not run |
| IT-15 | IF-01, IF-10 | Each game with the Khronos core validation layer after SimRacingXR in the chain | No validation error from SimRacingXR; the API layer order is recorded | Not run |
| IT-16 | IF-06, IF-09 | Fixed iRacing run in production mode, then development mode, then production again, switched in diagnostics.json | Production: info log, core counters and summary only, no CSV, hook time within noise of the plain layer; development: counters and timestamps in the log and summary, a CSV row every second, added cost ≤ 0.05 ms per frame; each switch takes effect on save | Not run |

### System tests

| ID | Proves | Scenario | Pass when | Status |
| --- | --- | --- | --- | --- |
| ST-05 | SR-07 | Fixed iRacing run, layer off, then on | Overhead within budget; 90 FPS held | Not run |
| ST-06 | SR-08 | 60-min soak in iRacing | Memory within budget and flat | Not run |
| ST-09 | SR-09 | Start iRacing, LMU, ACE, AC and RaceRoom | Mask works in each game | Not run |
