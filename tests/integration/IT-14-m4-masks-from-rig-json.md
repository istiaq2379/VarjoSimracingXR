# IT-14 part 1 (M4: launcher Masks panel and rig.json)

| | |
| --- | --- |
| Plan ID | IT-14 (IF-08): "Change a mask size in the desktop editor, then in the headset menu. Pass when: JSON saved; change visible in the game". Part 1 is the desktop editor (the launcher's **Masks (rig.json)** panel); part 2, the headset menu, comes with HeadsetMenu |
| Milestone | M4 "Masks from a rig profile": the layer takes its masks from `rig.json` instead of the hard-coded M3 test box, at game start and live while the game runs |
| Also checks | SR-14 (every mask value in a JSON file checked against `rig.schema.json`; a bad file refused with the field named), SR-01 (soft edges and the real-world blend), IF-06 (the config reaches the layer), SR-11 (a refused file keeps the masks in use), SR-07 (draw time while the mesh changes, recorded) |
| Gate | None before G4. G4 "Release" needs IT-14 to pass in full (part 1 and part 2) |
| Status | Not run |
| Checklist | integration-tester, written 2026-12-20 against branch `frontend-dev/m4-rig-profile-masks` at c4258e7 |
| Run by | The driver, on PC gunner2379 (Varjo XR-4) |
| Time | About 60 minutes |

## Before you start

- **IT-03 has passed** (or at least its Parts A to C: the hole shows in iRacing with `Masking on`). If masking itself doesn't work, IT-14 can't tell a rig.json fault from a route fault.
- **IT-03 Part F does not apply on M4 builds.** The launcher's M3 box sliders (Hole size, Width, Height, Depth, Pitch, Roll, Yaw, Position in **Test mask (M3)**) are gone: that panel is now **Layer mode (test-mask.cfg)** and only sets the mode. The layer ignores `box_center_m`, `box_size_m` and `box_rotation_deg` in `test-mask.cfg` while rig.json holds the masks. Don't run Part F on this build; the same checks (size, tilt, position, live) are in Part C below, on rig.json.
- **Same car, track and graphics settings as IT-03**, and the same foveation or quad views setting. Keep your IT-03 record at hand (fps at the two spots, the box you saw).
- **iRacing fully closed**, including its tray icon. Close the bench, Varjo Lab Tools, OpenXR Toolkit's companion app, SimHub and Crew Chief.
- **Varjo Base running**, headset ready, Varjo Base the active OpenXR runtime.
- **No `SRXR_MASK_*` variables.** Use a new PowerShell window; `Get-ChildItem Env:SRXR_MASK_*` must list nothing.
- **Seeing the panel from the car:** Varjo Base's desktop view in the headset, lifting the headset between moves, or a helper at the mouse while you watch. Put the launcher window where you can reach it before you join.
- **Don't change a pass criterion during the run.** If one looks wrong, write why in the notes and keep the result as it is.

## What M4 changes

- The masks live in `%LOCALAPPDATA%\SimRacingXR\config\rig.json` (format: `src/config/README.md`). The shipped default has one mask switched on, `test_box`: the M3 box (centre 0, -0.35, -0.5 m; 60 x 35 x 40 cm), plus two masks switched off: a torus `rim` on wheel `wheel_1` and a box `buttons` on button box `box_1` (with its own real-world blend 50 %).
- **The default is the M3 box, hard edge and all**: the whole rig's `edges.soft_m` is 0 (soft edges are opt-in; `edges.steps` 4 is unused until a soft edge is set). Builds from before frontend-dev made the default hard shipped a 2 cm soft edge: if step 6 shows Soft edge 2.0 cm, you have such a build; write it down, set Soft edge to 0 in the panel once you are in the car (step 9) and go on; I record it against the build.
- `test-mask.cfg` still sets `mode` (and `box_anchor`, `live_reload_ms` and the other bootstrap keys). `mode` still needs a game restart.
- The layer reads rig.json when the game starts and checks it every `live_reload_ms` (250 ms) while the game runs; an accepted change shows from the next frame. The panel writes the file at most every 100 ms while you drag, so a change should show within about a quarter of a second.
- A rig.json the layer refuses (bad JSON, a value outside the schema) is named in the log with its field, and the masks in use stay. At game start a refused file means the built-in default.
- Wheel and button box masks sit in rig space for now: they don't turn with the wheel (that is RigKinematics, later).

The layer log `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log` is **replaced every time the sim starts**. Copy it before you join the next session.

## Part A: set up (once)

1. **Download** the artifact `simracingxr-rig` from the GitHub Actions run named in the M4 pull request. Write down the commit (7 characters, from the run page or `VERSION.txt`). It must be a build of `frontend-dev/m4-rig-profile-masks`.
2. **Unzip** to `C:\SimRacingXR\rig` (replace the IT-03 copy) and unblock:

   ```powershell
   Get-ChildItem C:\SimRacingXR\rig -Recurse | Unblock-File
   ```

3. **Make a results folder** `C:\SimRacingXR\it14\` with subfolders `session1`, `session2` and `shots`.
4. **Register the layer** again with `SimRacingXR_Launcher.exe`, **Register layer** (the DLL path is the new rig folder). Lights green.
5. **Start from the default.** In `%LOCALAPPDATA%\SimRacingXR\config\`: if a `rig.json` is there, rename it to `rig.json.old` (and any `rig.json.bak` to `rig.json.bak.old`), so the layer starts on its built-in default. `test-mask.cfg` must say `mode = mask`; set it in the launcher's **Layer mode (test-mask.cfg)** panel (Mode `mask`) or keep your IT-03 file. Its `box_*` lines may stay: they are ignored now.
6. **The Masks panel before the game.** In the launcher, open **Masks (rig.json)**. It must show, in grey, "No rig.json yet: the layer uses the built-in default (shown). Changing a value creates the file", Rig `Rig A (rig_a)`, Wheel fitted `Wheel 1 (wheel_1)`, Button box fitted `Button box 1 (box_1)`, three masks with `test_box` ticked and `rim`, `buttons` unticked, Whole rig Soft edge 0.0 cm, Soft edge steps 4, Real world blend 100 %, and "The layer draws 1 mask." Screenshot it to `it14\shots\01-panel-default.png`. **Don't change anything yet.** If the panel shows a red "Masks panel unavailable" line instead, screenshot it and stop: that is a fail for frontend-dev.
7. **PowerShell** in `C:\SimRacingXR\rig`:

   ```powershell
   cd C:\SimRacingXR\rig
   .\srxr.exe --version
   .\srxr.exe launch iracing --dry-run
   ```

   No `REFUSED:` line. Write down any `WARNING:`.

## Part B: session 1, the default box (game start from the built-in default)

8. **Start:** `.\srxr.exe launch iracing`. Join a test drive with your IT-03 car and track, sit in your driving position, hands on the rim, and **recentre**.
9. **The default box.** Look down at your hands. The box of real world must sit where the M3 box sat in IT-03 (your hands and the rim inside it, same size), with a hard edge, no fade. Outside it, iRacing unchanged. Screenshot the headset view (Varjo Base mirror view and Win+Shift+S) to `it14\shots\02-default-box.png`; put it next to your IT-03 capture.
10. **fps** at your two IT-03 spots (Ctrl+F readout), once, before you touch the panel.
11. **Same as M3.** Compare with IT-03: same place, same size, same hard edge, nothing else different in the image. Write down any difference. Nothing has been written yet: `%LOCALAPPDATA%\SimRacingXR\config\` still has no `rig.json`.

## Part C: change the box live (stay in the pits or roll slowly down a straight)

12. **Select** `test_box` by clicking its name in the mask list. The panel shows "Selected: Hands and wheel (the M3 test box)", Hole size 100 %, Width 60.0 cm, Height 35.0 cm, Depth 40.0 cm.
13. **Size** (this first change creates `rig.json`: the grey "No rig.json yet" note goes and the file appears in the config folder). Drag **Hole size** slowly from 100 % to about 200 %, then back to 100 %. The box grows and shrinks with the slider within about a quarter of a second, with no restart; a lag you can count (a second or more) is a fail. No stutter, hitch, flicker or black frame while you drag; the image outside the box unchanged. **Capture this one:** a short phone clip through one lens (about 10 s, slider moving), or two headset view screenshots, one at 100 % (`03-size-100.png`) and one at 200 % (`04-size-200.png`).
14. **Tilt.** **Pitch (tilt forward/back)** to +30: the box tilts about the left-right axis, far edge up and near edge down. Back to 0, then **Roll (tilt sideways)** to -20: the box tilts sideways, right side down. Write down what you saw; if either tilts the other way, say which. Put both back to 0.
15. **Move.** Open **Position (centre)** and raise **y (up)** by 10 cm (Ctrl+click to type: the value shown plus 10). The box moves up about a hand's width, not sideways or forward. Put it back.
16. **Frame time while dragging.** On a straight at your normal speed, write down the time on your watch, then drag **Hole size** back and forth between about 80 % and 150 % continuously for 30 seconds. Watch for any stutter, judder or dropped frame in the game, and note fps on the readout. Write down the start time and what you saw. Leave Hole size at 100 %.

## Part D: soft edge and blend

17. **Soft edge on.** Whole rig: **Soft edge** to 3.0 cm, **Soft edge steps** to 4. The box's edge now fades from real world to game over about 3 cm outside the box, in 4 visible steps at most, instead of a hard cut. Screenshot to `05-soft-edge.png` (look at an edge against a bright part of the cockpit).
18. **Half and half.** Whole rig: **Real world blend** to 50 %. Inside the box you now see the real world and the game mixed about half and half (your hands faint over the game's cockpit). Screenshot to `06-blend-50.png`. Put it back to 100 %.

## Part E: masks on and off, wheel and button box

19. **Box off.** Untick `test_box`. The box is gone: the game looks exactly as without masking. The panel shows the amber line "No mask is on: the layer draws none and leaves the frames unmasked (no_masks)." Screenshot the headset view (`07-mask-off.png`) and the panel (`08-panel-no-masks.png`). Write down the time.
20. **Wheel rim.** Check Wheel fitted is `Wheel 1 (wheel_1)`. Tick `rim` and select it. A ring of real world appears near the wheel (by default 15 cm radius to the middle of the grip, 35 cm below and 45 cm ahead, tilted back 70°). Place it roughly over your real rim: **Major radius** to your rim (measure the rim's diameter to the middle of the grip and halve it), **Pitch** to match the wheel's rake, **Position** y and z to sit on it. Your hands on the rim should show while the hub and dash stay game. Write down the values you end on. (It won't turn with the wheel in M4.)
21. **Wheel fitted (none).** Set Wheel fitted to `(none)`: the ring disappears, `rim` leaves the list. Back to `Wheel 1 (wheel_1)`: the ring is back where you left it.
22. **Button box.** Check Button box fitted is `Button box 1 (box_1)`. Tick `buttons` and select it; it starts with its own real world blend 50 % (Own real world blend ticked), so it shows half and half. Move it roughly over your real button box (Position x, y, z, Width, Height). Then untick **Own real world blend**: it shows fully real like the other masks. Write down the values. Screenshot the headset view with rim and button box on (`09-rim-buttons.png`) and the panel (`10-panel-rim-buttons.png`).
23. **Box back on.** Tick `test_box` again. The panel says "The layer draws 3 masks."

## Part F: a bad hand edit is refused

24. **Break the file.** Leave the game running and the launcher open. Open `%LOCALAPPDATA%\SimRacingXR\config\rig.json` in Notepad. In the `test_box` mask change the first `size_m` number to `-1` (so `"size_m": [-1, 0.35, 0.4]`), save. Write down the time and the line number of that line (Notepad's status bar).
25. **In the game nothing changes**: all three masks stay as they were. No black frames, no crash.
26. **In the panel**, change any value (Hole size by a few percent): it must refuse to write ("rig.json was changed outside the launcher; not written"), and offer **Overwrite with the panel's values**. Don't press it. Press **Reload from file**: the panel shows in red "rig.json is refused: ..." naming `/rigs/0/masks/0/size_m/0`, the line and column, and `must be > 0`, with nothing editable and a **Replace with defaults** button. Screenshot (`11-panel-refused.png`). Don't press Replace with defaults.
27. **Fix it.** In Notepad set the number back to what it was, save. Within about a quarter of a second the game shows the masks as before (it already did; nothing should jump). In the panel press **Reload from file**: the controls are back with your values.

## Part G: the frame log, the run log, and the restart

28. **Last values.** Screenshot the panel (`12-panel-last.png`); this is what the restart must bring back. Copy `rig.json` to `it14\session1\rig.json`.
29. **Quit cleanly** (exit the session normally), close the iRacing UI fully. Copy `SimRacingXR_Layer.log` and `srxr-launch.log` from `%LOCALAPPDATA%\SimRacingXR\logs\` to `it14\session1\`.
30. **Run log**, right after step 29, before any other session:

    ```powershell
    .\srxr_runlog.exe --console "$env:LOCALAPPDATA\SimRacingXR\logs\srxr-launch.log" --target iRacing --branch frontend-dev/m4-rig-profile-masks --commit <commit from step 1> --out C:\SimRacingXR\it14\frontend-dev-m4-rig-profile-masks.log
    ```

    Screenshot the summary. Write down `result` and `hook_cpu_ms_p99`.
31. **Restart.** Close the launcher. `.\srxr.exe launch iracing`, join a test drive, driving position, recentre. The masks are the ones from step 28 (box, rim and button box where you left them, soft edge 3 cm, blend 100 %), not the default. Open the launcher: the panel shows the step 28 values. Drive one lap, quit cleanly, copy the layer log to `it14\session2\SimRacingXR_Layer.log`.

## Checking the layer logs

32. **Session 1** (`it14\session1\SimRacingXR_Layer.log`), in order:
    - `Masks from rig.json: config folder C:\Users\...\AppData\Local\SimRacingXR\config`
    - `config: rig.json not found at ...; using the built-in default (copy config\rig.json into the config folder to change it)`
    - `Masks from rig.json (built-in default): test-mask.cfg's box_center_m, box_size_m and box_rotation_deg are ignored, ...`
    - `Mask 1 '...': box half extents 0.300, 0.175, 0.200 m at 0.000, -0.350, -0.500 m, margin 0.0000 m, soft 0.0000 m in 0 rings, real_world 1.00 (alpha 0.00), 8 vertices 36 indices`, then `Rig masks: 1 masks drawn (0 refused), 1 shells, mesh 8 vertices 36 indices ...` (a build with the old 2 cm default shows `soft 0.0200 m in 4 rings`, 40 vertices 180 indices, 5 shells)
    - `Live rig.json on: ...rig.json is checked every 250 ms; a change is applied without a game restart`
    - `Masking armed: D3D11 session, ALPHA_BLEND offered, masks from rig.json, 1 masks drawn ...`, then `Masking on: ...`
    - From step 13 on: `config: loaded ...rig.json`, `Mask ...` lines and `Rig masks now (live): ...` lines, **at most one group a second**. During step 13 the half extents grow to about 0.600, 0.350, 0.400; after step 17 `soft 0.0300 m in 4 rings`; after step 18 `real_world 0.50 (alpha 0.50)`; after step 19 `Rig masks now (live): 0 masks drawn (0 refused), 0 shells, mesh 0 vertices 0 indices ...`; after step 20 a `torus major radius ...` line.
    - After step 19, the `mask on | masked N of M frames | unmasked because no_masks | ...` lines (N 0 or near), until step 20 makes N equal or nearly equal to M again. A `Frame not masked: no_masks (first time this session; ...)` line once.
    - After step 24: `config: refused C:\...\rig.json: /rigs/0/masks/0/size_m/0 (line <n> column <c>): must be > 0; keeping the last good rig.json` and `rig.json: change not applied (...); the masks in use stay`, **once** (not once per check). The line number matches step 24's. After step 27, `config: loaded ...` and `Rig masks now (live): 3 masks drawn (0 refused) ...`.
    - All through: `mask on | masked N of M frames` with N equal or nearly equal to M (except the no_masks seconds), `lock misses` 0 or near, **no `Masking off for this session:` line, no `| cause:`**, no `Caught an exception`.
    - **Frame time during step 16** (the 30 s of dragging; the lines start with the seconds since the sim started in brackets): write down for those seconds and for 30 s of steady driving before them the timing line's `missed` count and `layer ms per frame ... max`, and the mask line's `draw cpu ms ... max` and `gpu ms ... max`. Copy one typical line of each from the drag and from the steady seconds.
    - At the end: `Masking session ended (...)` and `OpenXR instance destroyed (ok)`.
33. **Session 2** (`it14\session2\SimRacingXR_Layer.log`): `config: loaded C:\...\rig.json`, `Masks from rig.json (file): ...`, three `Mask ...` lines with your step 28 values (box with `soft 0.0300 m in 4 rings`, the torus with your major radius, the button box), `Rig masks: 3 masks drawn (0 refused) ...`, `Masking on`, no `refused`, no cause.

## Pass criteria

**IT-14 part 1 passes when all of these hold:**

1. **Default.** With no rig.json, the layer uses the built-in default (step 32's lines) and the box looks like IT-03's: same place, same size, hard edge (steps 9, 11). The first change creates `rig.json` (step 13).
2. **Live size, tilt and position.** Hole size, Pitch, Roll and Position y move the box in the game within about a quarter of a second, without a restart, the way steps 13 to 15 say, with no stutter, flicker or black frame.
3. **Soft edge and blend.** Soft edge 3 cm in 4 steps gives a fade at the edge instead of a hard cut (step 17); Real world blend 50 % gives a half-and-half mix inside the box (step 18).
4. **Off and on.** With the box off the game is unchanged, the panel shows the amber no_masks line and the log says `unmasked because no_masks` with no fallback cause (step 19); turning a mask on masks again (step 20).
5. **Wheel and button box.** The rim torus and the button box mask show when ticked and their device fitted, can be placed with the panel, and Wheel fitted `(none)` removes the rim (steps 20 to 22).
6. **Bad file refused.** The hand edit `size_m` -1 is refused: the log names `/rigs/0/masks/0/size_m/0` with its line, once; the masks in the game stay; the panel won't overwrite it unasked and shows the same field on reload (steps 24 to 27).
7. **Saved and reloaded.** After a restart the layer loads the last saved rig.json (`config: loaded`, `Masks from rig.json (file)`, the step 28 values) and the masks look as at step 28 (steps 31, 33).
8. **No stutter while dragging.** During step 16 no visible stutter or judder, `missed` no higher than in the steady seconds, and no `lock misses` growing; through the whole session masking stays on with no cause.

**M4 passes when IT-14 part 1 passes and also:**

9. The run log (step 30) says `result=PASS`.
10. fps at the two spots with the default box (step 10) is the same as IT-03's masked run, within what the readout normally wanders.

**Recorded, not pass or fail:** `draw cpu ms` and `gpu ms` max during the drag and steady (SR-07: draw cpu plus `layer ms per frame` against 0.3 ms, gpu against 0.5 ms; ST-05 judges), the rim and button box values you placed, how many soft edge steps were visible, the foveation setting.

**When IT-14 part 1 fails, what happens next:**

- **The game doesn't follow a change, lags a second or more, stutters, flickers or goes black while the mesh changes; the soft edge or blend looks wrong in the game; the log lacks a line it should have, logs a refusal more than once, or masking falls back; the restart doesn't load the saved file while the file itself is right:** the layer, to **varjo-xr4-integration-dev**, with the clip or screenshots, the layer log and the rig.json used.
- **The panel shows wrong values, writes a file the layer refuses, overwrites a hand-edited file without asking, doesn't show the refused field, the amber no_masks line or the clamp notes, or the saved rig.json doesn't hold what the panel showed; a slider moves the wrong field:** the panel or the file, to **frontend-dev**, with the panel screenshots, the rig.json and the log.
- **The box tilts the wrong way:** check whether the file has the panel's sign (panel to frontend-dev) or the layer turns it the other way (layer to varjo-xr4-integration-dev); send both.
- **Masking doesn't start at all** (`Masking off for this session`, no `Masking on`): go back to IT-03 with this build before anything else.

## What to send back

1. **Captures** in `it14\shots\`: the panel at start (step 6), the default box (9), **the size change clip or the 100 % and 200 % screenshots (13)**, **soft edge (17)**, **50 % blend (18)**, **mask off in the headset and the panel (19)**, rim and button box (22), the refused panel (26), the panel's last values (28), the srxr_runlog summary (30).
2. **Files:**
   - `C:\SimRacingXR\it14\frontend-dev-m4-rig-profile-masks.log` (I commit it to `tests/results/runs/frontend-dev-m4-rig-profile-masks.log`)
   - `session1\SimRacingXR_Layer.log`, `session1\srxr-launch.log`, `session1\rig.json`
   - `session2\SimRacingXR_Layer.log`
   - your `test-mask.cfg`
3. **The record table below**, filled in (plain text in a message is fine).

## Record (fill in)

| Item | Value |
| --- | --- |
| Date | |
| Commit of the CI run (step 1) | |
| IT-03 result and commit it builds on | |
| Varjo Base version | |
| Car, track, graphics preset; foveation or quad views on? | |
| Panel at start as step 6 says? | |
| Default box where IT-03's sat? Fade visible at its edge? (step 9) | |
| fps with the default box: straight / slow corner; IT-03's masked numbers (step 10) | |
| Default box: same place, size and hard edge as IT-03? Panel Soft edge 0.0 cm at start? (steps 6, 9, 11) | |
| Hole size 100 % to 200 % and back: how fast it followed; stutter or flicker? (step 13) | |
| Pitch +30 / Roll -20: which way it tilted (step 14) | |
| Position y +10 cm: moved up only? (step 15) | |
| 30 s of dragging: start time, stutter seen?, fps (step 16) | |
| Soft edge 3 cm, 4 steps: fade seen? Steps visible? (step 17) | |
| Blend 50 %: half and half? (step 18) | |
| Box off: game unchanged? Amber no_masks line? Time (step 19) | |
| Rim: shown? Values placed (major radius, pitch, position) (step 20) | |
| Wheel fitted (none): rim gone, back when refitted? (step 21) | |
| Button box: shown half then full? Values placed (step 22) | |
| Bad edit: time and line; game unchanged? Panel refused to write? Red error with the field? (steps 24 to 26) | |
| Fixed and reloaded fine? (step 27) | |
| Run log: result, hook_cpu_ms_p99 (step 30) | |
| Restart: masks and panel as step 28? (step 31) | |
| Log session 1: built-in default lines; live lines at most one group a second; no_masks lines; refused line once with field and line; no cause (step 32) | |
| Drag vs steady: missed, layer ms max, draw cpu ms max, gpu ms max (step 32) | |
| Log session 2: loaded, (file), 3 masks (step 33) | |
| Anything unexpected | |

## Results summary (fill in)

| Item | Result (pass / fail / not run) | Notes |
| --- | --- | --- |
| 1. Default from built-in, same box as M3 | not run | |
| 2. Live size, tilt, position | not run | |
| 3. Soft edge and 50 % blend | not run | |
| 4. Box off: unchanged, no_masks | not run | |
| 5. Rim and button box | not run | |
| 6. Bad hand edit refused, field named, masks stay | not run | |
| 7. Saved rig.json loads after restart | not run | |
| 8. No stutter while dragging | not run | drag / steady: |
| M4: run log `result=PASS` | not run | p99: ms |
| M4: fps same as IT-03 | not run | M4 / IT-03: |

## How I record it

One row per run in `tests/results/integration.csv` (`test_id,commit,date,status,notes`), status `pass` or `fail`, notes in double quotes. IT-14 stays open after part 1 until part 2 (headset menu) passes; the notes say which part.

```
IT-14,<commit>,<YYYY-MM-DD>,pass,"part 1 (M4: launcher Masks panel and rig.json), iRacing, mode mask; Varjo Base <ver>; built-in default = M3 box, hard edge as M3; size 100-200 % followed in <~0.25 s>, pitch +30 far edge up, roll -20 right side down, y +10 cm up; soft 3 cm/4 fade; blend 50 % half-half; box off no_masks; rim and buttons placed; size_m -1 refused at /rigs/0/masks/0/size_m/0 line <n>, masks stayed; restart loaded file; drag missed <a> vs steady <b>, draw cpu max <x> ms, gpu max <y> ms; run log PASS p99 <z> ms; clip <file>"
IT-14,<commit>,<YYYY-MM-DD>,fail,"part 1 (M4); <criterion> failed: <what was seen>; to <varjo-xr4-integration-dev|frontend-dev> with <log, rig.json, screenshots>"
```

The run log goes to `tests/results/runs/frontend-dev-m4-rig-profile-masks.log` with the pull request. Nothing is marked pass without your results.
