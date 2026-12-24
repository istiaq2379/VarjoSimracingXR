# Testing

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

Each test's row (check, pass criterion, status) is in the file of the phase that needs it. Find one with `grep -rn "^| UT-06 " docs/v-model/`.

| Tests | File |
| --- | --- |
| UT-14, UT-15, UT-23, UT-24, UT-29 to UT-31, UT-36; IT-01, IT-03, IT-10 | [phase-1.md](phase-1.md) |
| UT-01 to UT-13, UT-18 to UT-21; IT-04 to IT-07 | [phase-2.md](phase-2.md) |
| UT-16, UT-17 (UT-32 and UT-33 are named in step 9 but have no row yet); IT-02, IT-08, IT-09, IT-11, IT-13, IT-15, IT-16; ST-05, ST-06, ST-09 | [phase-3.md](phase-3.md) |
| UT-22; IT-12, IT-14; ST-01 to ST-04, ST-07, ST-08, ST-10; AT-01 to AT-13 | [phase-4.md](phase-4.md) |

## Unit tests

Twenty-six unit tests cover the modules and run in CI on every commit, with no headset. The first run, in Windows CI on a5b9dfc, covered UT-15 and UT-24: both are Blocked, since what exists passed but one part of each waits on code that isn't written yet (tests/results/unit.csv has the detail). 0 of 26 passed. UT-25 to UT-31 are held for rows proposed on other branches. Record the commit and set Status after each run.

## Integration tests

Sixteen integration tests join the subsystems one interface at a time on the real rig. IT-03 is the step 3 checkpoint that decides the route. None has run yet: 0 of 16 passed.

## System and acceptance tests

System tests measure the whole tool in a game against the system requirements; acceptance tests are you, in the car, signing off each stakeholder requirement after a race. None has run yet.

## When each level runs

- Unit tests: every commit, on a Windows CI runner.
- Integration tests: on the rig before each gate.
- System tests: at each gate, with the diagnostics CSV saved.
- Acceptance tests: at release, after a full race.
- A failed test blocks its gate. Each failure gets an issue with the test ID, commit, CSV and a short clip; a fix reruns that test and its whole level.

## Test environment

- PC gunner2379: RTX 5090, Ryzen 7 7800X3D.
- Varjo XR-4 on the Legacy license; the Varjo Base version is recorded with every run, since features added after 4.10 aren’t covered.
- Logitech G Pro wheel, Reaperware button box, Simagic P-HPR, SimHub, Crew Chief.
- Games: iRacing, Le Mans Ultimate, Assetto Corsa EVO, Assetto Corsa through Content Manager and OpenComposite, RaceRoom.
- CI: GitHub Actions on the `windows-latest` runner (Visual Studio, x64). Every push builds the bench and the layer and runs the unit tests in Debug and Release (`.github/workflows/build.yml`); integration and system tests run on gunner2379.

## Open questions

- Do the proposed targets hold: 10 mm rim error, 2° angle, 5 mm shift, 100 MB CPU, 256 MB VRAM?
- Which Varjo Base version gets pinned for testing?
- Does hand tracking work outside OpenXR, for Plan B?
- Does iRacing submit a depth buffer, so Varjo’s depth test could stand in for hand capsules?
- Does the passthrough mesh layer work when added by an API layer inside the game’s session?
- Does GpuResourcePool, between the Varjo integration and memory management, need its own IF-xx and integration test? The interface table has none yet.
- Does BenchHost's own session with the Varjo OpenXR runtime (reference spaces, swapchains) need its own IF row? IF-01 covers only the game and the layer.
