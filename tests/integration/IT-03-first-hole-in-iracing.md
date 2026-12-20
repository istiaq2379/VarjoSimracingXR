# IT-03: the first hole in iRacing (milestone M3)

| | |
| --- | --- |
| Plan ID | IT-03 (IF-01, IF-02, IF-10): "Layer cuts one hard-coded box in iRacing. Pass when: real hands visible through the box while driving" |
| Milestone | M3 "First hole in iRacing": the layer cuts one hard-coded box into iRacing's frame and your real hands show through it |
| Also checks | SR-01 (alpha blend with source alpha, passthrough only inside the box), SR-11 (any error falls back to pass-through), SR-07 (the draw's CPU and GPU time, recorded), SR-14 (including the launcher's Test mask sliders moving the box live, Part F), ST-08 (no license notification, recorded) |
| Optional | IT-15, iRacing part (Part E): the Khronos core validation layer after SimRacingXR, this time with masking on. Plan step 3 asks for it once before the route is picked |
| Gate | **G1 "Route chosen"**: IT-03 passes (alpha in the game frame), or IT-10 passes as the approved Plan B. G1 also needs the chosen route set in the build (varjo-xr4-integration-dev) |
| Status | Not run |
| Checklist | integration-tester, written 2026-12-20 against branch `varjo-xr4-integration-dev/m3-first-hole` at e2f6f63; Part F (the launcher's sliders) added 2026-12-20 at 716c55b |
| Run by | The driver, on PC gunner2379 (Varjo XR-4, Legacy license) |
| Time | About 40 minutes, plus 10 for Part E and 20 for Part F |

## Before you start

- **IT-02 has passed**: the layer loads in `iRacingSim64DX11.exe` when started with srxr, and the image was unchanged. If IT-02 failed or hasn't run, stop here; IT-03 can't tell a masking fault from a launch fault.
- **Keep your IT-02 record at hand**: car, track, graphics settings and the fps at your two spots (straight and slow corner). Use the same ones here.
- **iRacing fully closed**, including its tray icon. Close the SimRacingXR bench, Varjo Lab Tools, OpenXR Toolkit's companion app, SimHub and Crew Chief.
- **Varjo Base running**, headset ready, Varjo Base the active OpenXR runtime. Don't update Varjo Base during the test.
- **Write down any foveated rendering or quad views setting** that is on (iRacing's VR options, Varjo Base, or a Quad-Views-Foveated API layer). Leave it as you normally drive; if masking doesn't work, step 21 asks for a run with it off.
- **Don't change a pass criterion during the run.** If one looks wrong, write why in the notes and keep the result as it is.

## What the layer does in M3

With `mode = mask`, the layer writes alpha 0 into one box in iRacing's own image and asks the Varjo compositor to blend with that alpha, so the passthrough cameras show inside the box and iRacing everywhere else. The box is fixed in your room, by default 35 cm below your eyes and 50 cm ahead at your last recentre: where your hands are on the rim. It is 60 cm wide, 35 cm high and 40 cm deep.

Without `mode = mask`, the M3 build behaves exactly like M2.

The layer log `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log` is **replaced every time the sim starts** (each test drive starts a new sim). Copy it before you join the next session.

## Turning masking on, and moving the box

Two ways; both are read once, when the sim starts, so a change needs a new session. The one exception: in mode mask, the box's size, tilt and position (`box_size_m`, `box_rotation_deg`, `box_center_m`) in the file also follow while the sim runs, checked every `live_reload_ms` (250 ms by default). That is what the launcher's Test mask sliders use (Part F). Everything else, `mode` included, still needs a new session.

- **The settings file (use this one).** Create `%LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg` in Notepad (create the `config` folder if it isn't there; save as "All files" so it doesn't become `.cfg.txt`):

  ```
  # SimRacingXR test mask (build step 3). '#' starts a comment.
  mode = mask
  box_center_m = 0, -0.35, -0.5
  box_size_m = 0.6, 0.35, 0.4
  ```

  The layer reads it in the sim itself, so it doesn't depend on how iRacing starts the sim.

- **Environment variables, for quick tries.** srxr passes its own environment to iRacing, and IT-02 showed the sim inherits it from the UI. So in the PowerShell window that runs srxr (the administrator one, if IT-02 needed it):

  ```powershell
  $env:SRXR_MASK_MODE = 'mask'
  $env:SRXR_MASK_BOX_CENTER_M = '0,-0.30,-0.45'
  ```

  They override the file, key by key. srxr's `# environment` line doesn't show them; the layer log's `Mask settings used:` line does. They stay set in that window until you close it or run `Remove-Item Env:SRXR_MASK_*`.

**Moving the box** (metres, in your driving position after a recentre): +X right, +Y up, -Z forward.

| You see | Change |
| --- | --- |
| Box too high or too low | `box_center_m` second number: more negative is lower |
| Box too close or too far | third number: more negative is further forward |
| Box off to one side | first number: positive moves it right |
| Box doesn't cover both hands on the rim, or too much of the dash | `box_size_m`: width, height, depth |
| Box tilted to match the wheel's rake | `box_rotation_deg = 0, <pitch>, 0` |
| Box near the floor or far from the rim, and it doesn't follow a recentre | add `box_anchor = first_head_pose` (iRacing uses a floor-level space); then be in your driving position when the session starts |

If the file has a bad line, the layer ignores the whole file and masking stays off; the log says `Mask settings: refused` and names the line and field.

## Part A: set up (once)

1. **Download** the artifact `simracingxr-rig` from the GitHub Actions run named in the M3 pull request. Write down the commit (7 characters, from the run page or `VERSION.txt`). It must be a build of `varjo-xr4-integration-dev/m3-first-hole`.
2. **Unzip** to `C:\SimRacingXR\rig` (replace the IT-02 copy) and unblock:

   ```powershell
   Get-ChildItem C:\SimRacingXR\rig -Recurse | Unblock-File
   ```

3. **Make a results folder** `C:\SimRacingXR\it03\` with subfolders `fit`, `mask`, `passthrough` and `sliders`.
4. **Register the layer** again with `SimRacingXR_Launcher.exe`, **Register layer** (the DLL path is the new rig folder). Lights green; close the launcher.
5. **Write `test-mask.cfg`** with the default box as above.
6. **PowerShell** in `C:\SimRacingXR\rig` (administrator only if IT-02 needed it):

   ```powershell
   cd C:\SimRacingXR\rig
   .\srxr.exe --version
   .\srxr.exe launch iracing --dry-run
   ```

   No `REFUSED:` line, the enable variable `=1`. Write down any `WARNING:`.

## Part B: fit the box (as many short sessions as you need)

7. **Start:** `.\srxr.exe launch iracing`. It ends with `started iRacingUI.exe, process id <n>, with layer`.
8. **Join a test drive** with your IT-02 car and track. Put the headset on, sit in your driving position, hands on the rim, and **recentre** (iRacing's VR recentre key, or Varjo Base's).
9. **Look down at your hands.** You should see a box of real world (your hands, the real wheel) inside the cockpit. Note where it sits against your hands.
10. **If the box is wrong** (place, size), exit the session, change `test-mask.cfg` as in the table above, save, and join a new session. Repeat until both hands and the rim are inside the box through a normal steering range. Write down the final values.
11. **If there is no box at all, or the box is black**, don't keep fitting: exit the session cleanly, copy the layer log to `it03\fit\` and go to step 21.

## Part C: the masked run

12. **Join a new session** (same car, track and settings), driving position, recentre, then drive about 5 minutes: normal laps, looking left, right and down into the box.
13. **Hands through the box.** While driving: are your real hands and the real wheel visible through the box, sharp enough to see your fingers move? Does the box stay fixed in the cockpit when you turn your head (it mustn't swim with your head or trail behind it)? Write down what you see.
14. **The rest of the image.** Outside the box, iRacing must look as in IT-02: no dimming, no colour shift, no passthrough showing outside the box, no flicker, no doubled or misaligned eyes, no black frames.
15. **Black box?** If the box is black (or dark grey) instead of the real world, the runtime is ignoring alpha. Record it; that is an IT-03 fail for this route. Finish the run anyway for the log.
16. **Recentre while seated** in the driving position, mid-session (on a straight or in the pits). In `reference_space` the box should move back to your hands with the recentre. Write down what it does.
17. **fps** at your two IT-02 spots (Ctrl+F readout), and Varjo Base's numbers if shown.
18. **Headset view capture**, once, looking at your hands: Varjo Base mirror view and Win+Shift+S, or a phone photo through one lens. Also a short phone clip (10 s) through one lens while you steer, if you can.
19. **License notification:** did Varjo Base show any license or mixed reality notification? Write it down (ST-08 is recorded here, not judged).
20. **Quit cleanly** (exit the session normally, not Alt+F4), then close the iRacing UI fully. Copy to `C:\SimRacingXR\it03\mask\`, from `%LOCALAPPDATA%\SimRacingXR\logs\`: `SimRacingXR_Layer.log` and `srxr-launch.log`, and your `test-mask.cfg`.

## Checking the layer log, and when it fails

21. **Open the copied layer log** in Notepad and check, in order:
    - `Mask settings used: mode=mask ...` with your box values. If you see `Mask settings: refused`, write down the line; the file wasn't used.
    - `Masking armed: D3D11 session, ALPHA_BLEND offered, ...`
    - `Swapchain ready for masking: format <n>, <w>x<h>, ...` (one or more). Write down the format and size.
    - `Masking on: first masked frame submitted with ALPHA_BLEND and source alpha (box anchor reference_space)`
    - About one line a second while driving: `mask on | masked N of M frames | unmasked because - | draw cpu ms ... | gpu ms ... | pose mismatch 0 | lock misses 0`. Write down a typical line from a straight. N should equal M (or nearly: a few unmasked frames when the session starts or the layout changes are expected).
    - **No `Masking off for this session:` line** and no `| cause:` on the mask lines.
    - At the end: `Masking session ended (...)` with its masked and passed-through counts, and `OpenXR instance destroyed (ok)`.
    - No `Caught an exception`.

    **If masking fell back** (`Masking off for this session: <cause>`, mask lines say `mask off (fell back) ... | cause: ...`): copy the cause exactly. Examples: `the runtime does not offer XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND`, `the game's graphics API is not D3D11`, `the mask renderer did not start: ...`, `the runtime refused the masked frame (XrResult ...)`, `Swapchain not maskable: ...`.

    **If frames go unmasked** (`masked N of M` with N well below M, or `Frame not masked: <reason>` lines): copy the `unmasked because` reasons. `view_count_not_2` or `locate_not_stereo` mean iRacing submits quad views or foveated views; then do one more short session with every foveated rendering or quad views option off (from "Before you start"), copy that log to `it03\fit\` as `layer-no-foveation.log`, and say whether the box then works. `pose mismatch` above 0 on most lines means the box lags your head by a frame: note it.

    **If the box was black** but the log says `Masking on` with no cause: the runtime accepted the frame and ignored alpha. Note that exactly; it is the key result for the route decision.

22. **Run log** for the pull request (commit from step 1), right after step 20, before any other session:

    ```powershell
    .\srxr_runlog.exe --console "$env:LOCALAPPDATA\SimRacingXR\logs\srxr-launch.log" --target iRacing --branch varjo-xr4-integration-dev/m3-first-hole --commit <commit from step 1> --out C:\SimRacingXR\it03\varjo-xr4-integration-dev-m3-first-hole.log
    ```

    Screenshot the summary. Write down `result`, `hook_cpu_ms_p99` and `state`. The run log doesn't read the mask lines yet (`state` shows `passthrough` and `mask_gpu_ms_p99=n/a` even when masking worked); it copies the whole layer log in, so I check the mask lines from it.

## Part D: the same build without masking (comparison)

23. Rename `test-mask.cfg` to `test-mask.cfg.off` (and `Remove-Item Env:SRXR_MASK_*` if you used variables). Start `.\srxr.exe launch iracing`, same car and track, drive 2 minutes, fps at the same two spots.
24. Quit cleanly. The layer log must say `Mode passthrough: frames are timed and pass through unchanged` and have no `mask` lines. Copy it and `srxr-launch.log` to `it03\passthrough\`. No run log for this run.

## Part E (optional): IT-15 iRacing part, with masking on

Only if the Khronos core validation layer (`XrApiLayer_core_validation.dll` and its `.json`) is on the PC. If you already ran IT-02's Part E, this run still counts: it is the first with the masked frame (alpha blend, swapchain hooks) under validation.

25. Rename `test-mask.cfg.off` back to `test-mask.cfg`. In a **new** PowerShell in `C:\SimRacingXR\rig`:

    ```powershell
    $env:XR_API_LAYER_PATH = "<folder that holds XrApiLayer_core_validation.json>"
    $env:XR_ENABLE_API_LAYERS = "XR_APILAYER_LUNARG_core_validation"
    $env:XR_CORE_VALIDATION_EXPORT_TYPE = "text"
    $env:XR_CORE_VALIDATION_FILE_NAME = "C:\SimRacingXR\it03\core-validation.txt"
    .\srxr.exe launch iracing --loader-debug info
    ```

26. Drive one lap with the box visible, quit cleanly. Copy the layer log to `C:\SimRacingXR\it03\validation\` (it must still show `Masking on`). If you have DebugView running (Capture Global Win32), save its output for the layer order; otherwise write "order not seen". Close that PowerShell window.

IT-15's iRacing part passes when `core-validation.txt` has no error that comes from SimRacingXR and the order is recorded. Send the file either way; I sort out with openxr-integration-dev which errors are iRacing's own. IT-15 stays open for LMU and ACE.

## Part F: the launcher's sliders, hole size, tilt and position (SR-14)

The **Test mask (M3)** panel in `SimRacingXR_Launcher.exe` writes `test-mask.cfg` while you drive. In mode mask the layer checks the file every `live_reload_ms` (250 ms by default; the panel writes at most every 100 ms while you drag), and the box's size, tilt and position follow with no restart. `mode` (and every other key) still needs a new sim start.

Do Part F only once the hole has shown in iRacing (Part C), after Part D (or Part E), in its own sessions, so the logs from Parts C and D are already copied.

To see the panel from the car: Varjo Base's desktop view in the headset, lift the headset between moves, or have a helper drag the sliders while you watch. Put the launcher window where you can reach it before you join.

27. **Set up.** Use a **new** PowerShell in `C:\SimRacingXR\rig` with no `SRXR_MASK_*` variables (a box variable wins over the file, and its slider would then do nothing). If the file is still named `test-mask.cfg.off`, rename it back to `test-mask.cfg`. Open it in Notepad: it must say `mode = mask` and hold your box from step 10. Add two comments of your own so step 36 can check they survive: a line `# IT-03 hand comment` on its own, and ` # keep me` at the end of the `mode = mask` line. Save.
28. **Start and join:** `.\srxr.exe launch iracing`, a test drive with the same car and track, driving position, recentre. The hole shows as in Part C. Stay in the pits or roll slowly down a straight for steps 29 to 34.
29. **Open the panel:** start `C:\SimRacingXR\rig\SimRacingXR_Launcher.exe` and open **Test mask (M3)**. It shows Mode `mask`, your box sizes in Width, Height and Depth, and Hole size 100 %. Screenshot it. If the panel shows an error instead of sliders, screenshot the error and stop Part F (the error names the field).
30. **Hole size:** drag **Hole size** slowly from 100 % to about 200 %, then back to 100 %. The hole grows and shrinks with the slider, within about a quarter of a second; a lag you can count (a second or more) is a fail. No stutter, hitch, flicker or black frame in the game while you drag; the image outside the box unchanged. **Capture this one:** a short phone clip through one lens (about 10 s, slider moving), or two headset view screenshots (Varjo Base mirror view, Win+Shift+S), one at 100 % and one at 200 %.
31. **Tilt:** **Pitch** to +30: the box tilts about the left-right axis with its far edge (away from you) up and its near edge down. Back to 0, then **Roll** to -20: the box tilts sideways with its right side down. Write down what you saw; if either tilts the other way, say which. Put Pitch and Roll back to 0.
32. **Position:** open **Position (box centre)** and raise **y** by 10 cm (Ctrl+click to type: your value plus 10). The box moves up by 10 cm, about a hand's width, and doesn't move sideways or forward. Put it back.
33. **Size limit:** the shipped ranges can't reach the layer's 5 m limit (150 cm x 300 % = 4.5 m), so make a big base first. In Notepad set `box_size_m = 2.0, 0.35, 0.4` and save (the box in the game gets 2 m wide within a quarter of a second), then click **Reload from file** in the panel (Width 200 cm, Hole size 100 %). Drag **Hole size** to its maximum (300 %). An amber note says the size was clamped; the grey `box_size_m = ...` line shows a width of `5` and no number above 5; the box in the game stays (it doesn't vanish or jump back to an older size). Screenshot the panel with the amber note.
34. **Reset to defaults:** click **Reset to defaults**. Within a quarter of a second the box is back to the default: 60 cm wide, 35 cm high, 40 cm deep, 35 cm below and 50 cm ahead of your eyes, not tilted (not your step 10 box; that is expected). Mode stays `mask`. The grey lines show `box_size_m = 0.6, 0.35, 0.4 (100 % of the base)`, `box_rotation_deg = 0, 0, 0` and `box_center_m = 0, -0.35, -0.5`.
35. **Mode to passthrough:** set **Mode** to `passthrough`. **Nothing changes in the headset**: the hole stays, and Hole size still moves it (try it once, then back to 100 %). Quit cleanly, close the iRacing UI fully and copy `SimRacingXR_Layer.log` to `C:\SimRacingXR\it03\sliders\` before the next start replaces it. Then `.\srxr.exe launch iracing` again, join a test drive: **the hole is gone**, iRacing looks as in IT-02. Quit cleanly and copy that layer log to `it03\sliders\` as `SimRacingXR_Layer-passthrough.log`; it must say `Mode passthrough: frames are timed and pass through unchanged` and have no `mask` lines.
36. **The file:** open `test-mask.cfg` in Notepad next to the panel and screenshot both. It has `mode = passthrough` and `box_center_m`, `box_size_m`, `box_rotation_deg` with exactly the values in the panel's grey lines; the first `# SimRacingXR test mask ...` line, your `# IT-03 hand comment` line and the ` # keep me` comment on the `mode` line are all still there; no key appears twice. In `%LOCALAPPDATA%\SimRacingXR\config\` there is **no `test-mask.cfg.tmp`** (and no `test-mask.cfg.bak`: the file was never unreadable); screenshot the folder. Copy `test-mask.cfg` to `it03\sliders\`.
37. **Check the sliders log** (the first one copied in step 35), lines start with the seconds since the sim started in brackets:
    - `Live box on: box_center_m, box_size_m and box_rotation_deg follow the settings file, checked every <n> ms; ...`. Write down `<n>` (250 unless the file sets `live_reload_ms`).
    - `Mask box now (live): size ... rotation ... centre ...` lines during steps 30 to 34: **at most one a second** (no two with the same whole second in brackets), and after step 34 the last one shows the defaults (size 0.600 x 0.350 x 0.400 m, rotation 0.0, centre 0.000, -0.350, -0.500).
    - The `mask on | masked N of M frames` lines through the slider steps still have N equal or nearly equal to M, `lock misses` 0 or near, and no `Masking off for this session:` line and no `| cause:`.
    - Once, after step 35: `Mask settings: mode changed in ...; only the box's centre, size and rotation are live, the rest needs a game restart and is ignored until then`.
    - No `Mask settings: refused` line (step 33's clamp must keep the file valid) and no `Caught an exception`.

If a slider does nothing at all: check for `SRXR_MASK_*` variables (`Get-ChildItem Env:SRXR_MASK_*` in the PowerShell that ran srxr) and for a `Live box off` line in the log (`live_reload_ms = 0`); note what you found.

## Pass criteria

**IT-03 passes when all of these hold:**

1. Real hands visible through the box while driving (step 13): your hands and the rim show as the real world inside the box, the box stays fixed in the cockpit when you turn your head.
2. The rest of the image is iRacing, unchanged (step 14): no passthrough outside the box, no dimming or colour shift.
3. The box is not black (step 15).
4. The layer log (step 21) has `Masking on`, `mask on | masked N of M` lines through the drive with N equal or nearly equal to M, and no fallback cause.
5. About 5 minutes of driving with no crash, freeze or black frame.

**M3 passes when IT-03 passes and also:**

6. The run log (step 22) says `result=PASS`.
7. fps with masking (step 17) is the same as the passthrough run (step 23) and as IT-02, within what the readout normally wanders. If not, write down all three; I raise it with varjo-xr4-integration-dev.
8. The launcher's sliders move the box live (Part F, SR-14), all of these:
   - Hole size grows and shrinks the hole within about a quarter of a second, with no stutter, flicker or black frame (step 30).
   - Pitch +30 and Roll -20 tilt the box the way step 31 says; Position y +10 cm moves it up (step 32).
   - Hole size at its maximum on a 2 m base shows the amber clamped note, and the written size is no bigger than 5 m with no `Mask settings: refused` (step 33).
   - Reset to defaults puts the default box back (step 34).
   - Mode passthrough changes nothing until the restart; after it the hole is gone and the log says `Mode passthrough` (step 35).
   - `test-mask.cfg` holds the grey-line values, the hand comments are kept, no `.tmp` is left (step 36).
   - The log has `Mask box now (live)` lines at most one a second and the `mode changed` line once, masking stays on with no cause (step 37).

**Recorded, not pass or fail for IT-03:** the final box values, the recentre behaviour (step 16; it must work for ST-01 later), `draw cpu ms` and `gpu ms` (SR-07: `hook_cpu_ms_p99` plus `draw cpu ms` max against 0.3 ms, `gpu ms` max against 0.5 ms; ST-05 judges them), `pose mismatch`, the license notification (ST-08), the swapchain format and size, the foveation setting. Part E is its own IT-15 row.

**When IT-03 fails, what happens next:**

- **Black box, or the runtime refuses the masked frame, or `ALPHA_BLEND` not offered:** the alpha-in-the-game-frame route doesn't work on this runtime. Per plan step 3, varjo-xr4-integration-dev tries the passthrough mesh layer (`XR_ANDROID_composition_layer_passthrough_mesh`) next and I write a new IT-03 run for it. If that fails too, the route is Plan B, a native Varjo overlay with blend control masks, tested as IT-10. G1 then closes on IT-10.
- **`view_count_not_2` or `locate_not_stereo`, and it works with foveation off:** IT-03 is recorded as `fail` with the reason; the route works, quad views support goes to varjo-xr4-integration-dev before G1 (foveation off is not how you race).
- **`Mask settings: refused` or the box is in the wrong place:** fix the file and rerun; not a route failure.
- **Masking on but the box swims or lags (`pose mismatch` high), or the image outside the box changed:** a layer fault, to varjo-xr4-integration-dev, with the log and clip.
- **Layer didn't load at all:** go back to IT-02.
- **Part F fails** (a slider doesn't move the box, lags by a second or more, stutters, tilts the wrong way, the clamp lets the layer refuse the file, the file loses a comment or keeps a `.tmp`): IT-03 itself still stands on criteria 1 to 5; M3 doesn't pass. The box, tilt sign and log faults go to varjo-xr4-integration-dev, the panel and file faults to frontend-dev, with the clip, screenshots, log and file.

## What to send back

1. **Screenshots and captures:** the headset view or photo with your hands in the box (step 18), the phone clip if you made one, the srxr_runlog summary (step 22). Part F: **the clip or the before and after screenshots of the Hole size change (step 30)**, the panel at start (step 29) and with the amber note (step 33), the file next to the panel and the config folder listing (step 36).
2. **Files**, as attachments or the folder name:
   - `C:\SimRacingXR\it03\varjo-xr4-integration-dev-m3-first-hole.log` (I commit it to `tests/results/runs/varjo-xr4-integration-dev-m3-first-hole.log`)
   - `mask\SimRacingXR_Layer.log`, `mask\srxr-launch.log`, `mask\test-mask.cfg`
   - `passthrough\SimRacingXR_Layer.log`
   - Anything in `fit\` if masking didn't work
   - Part F: `sliders\SimRacingXR_Layer.log`, `sliders\SimRacingXR_Layer-passthrough.log`, `sliders\test-mask.cfg`
   - Part E only: `core-validation.txt`, `validation\SimRacingXR_Layer.log`, the DebugView output if any
3. **The record table below**, filled in (plain text in a message is fine).

## Record (fill in)

| Item | Value |
| --- | --- |
| Date | |
| Commit of the CI run (step 1) | |
| IT-02 result and commit it builds on | |
| Varjo Base version | |
| Car, track, graphics preset; foveation or quad views on? | |
| Masking turned on by file or variables | |
| Final box values (step 10) | |
| Hands and rim visible through the box? Box fixed when turning the head? (step 13) | |
| Outside the box: unchanged? Anything seen (step 14) | |
| Box black? (step 15) | |
| Recentre in the driving position: what the box did (step 16) | |
| fps with masking: straight / slow corner; Varjo Base numbers (step 17) | |
| License notification from Varjo Base? (step 19) | |
| Log: Mask settings used / Masking armed / Swapchain ready (format, size) / Masking on (step 21) | |
| A typical `mask on` line from a straight | |
| `unmasked because` reasons seen; fallback cause, if any | |
| `Masking session ended` line | |
| Run log: result, hook_cpu_ms_p99 (step 22) | |
| fps passthrough run: straight / slow corner (step 23); IT-02's numbers | |
| Passthrough run log says `Mode passthrough`, no mask lines (step 24) | |
| Foveation-off rerun, if done: box works? | |
| Part E: run or skipped; validation errors (count, any naming SimRacingXR); layer order | |
| Part F: panel opened with Mode mask and your values? (step 29) | |
| Hole size 100 % to 200 % and back: how fast it followed; stutter or flicker? Clip or screenshots sent? (step 30) | |
| Pitch +30 / Roll -20: which way it tilted (step 31) | |
| Position y +10 cm: moved up? (step 32) | |
| Clamp: amber note shown? grey `box_size_m` line; box stayed? (step 33) | |
| Reset to defaults: box back to the default? (step 34) | |
| Mode passthrough: no change before the restart? Hole gone after it? (step 35) | |
| test-mask.cfg: grey-line values, comments kept, no `.tmp`, no `.bak`? (step 36) | |
| Log: `Live box on` ms; `Mask box now (live)` at most one a second; `mode changed` line; any `refused` (step 37) | |
| Anything unexpected | |

## Results summary (fill in)

| Item | Result (pass / fail / not run) | Notes |
| --- | --- | --- |
| IT-03: hands visible through the box while driving | not run | |
| IT-03: rest of the image unchanged | not run | |
| IT-03: box not black | not run | |
| IT-03: log Masking on, masked N of M, no fallback | not run | |
| M3: run log `result=PASS` | not run | p99: ms |
| M3: fps same as passthrough and IT-02 | not run | mask / passthrough / IT-02: |
| M3: launcher sliders move the box live (Part F) | not run | |
| IT-15 (iRacing part, optional) | not run | |

## How I record it

One row per run in `tests/results/integration.csv` (`test_id,commit,date,status,notes`), status `pass` or `fail`, notes in double quotes:

```
IT-03,<commit>,<YYYY-MM-DD>,pass,"M3 iRacing, route alpha in game frame; Varjo Base <ver>; box <center>/<size> <anchor>; hands visible, outside unchanged; masked <N> of <M> typical, reasons -; draw cpu max <x> ms, gpu max <y> ms; run log PASS p99 <z> ms; fps mask/passthrough/IT-02 <a>/<b>/<c>; recentre <ok|note>; license notification <none|text>"
IT-03,<commit>,<YYYY-MM-DD>,fail,"M3 iRacing, route alpha in game frame; box black, log Masking on with no cause: runtime ignores alpha; next: passthrough mesh, then Plan B (IT-10)"
IT-03,<commit>,<YYYY-MM-DD>,fail,"M3 iRacing; unmasked because view_count_not_2 (quad views on); works with foveation off: <yes|no>; to varjo-xr4-integration-dev"
IT-03,<commit>,<YYYY-MM-DD>,pass,"M3 Part F, launcher sliders (SR-14): hole size 100-200 % followed in <~0.25 s>, no stutter; pitch +30 far edge up, roll -20 right side down; y +10 cm up; clamp note, written width 5 m, no refused; reset ok; mode passthrough only after restart; cfg grey-line values, comments kept, no .tmp; Mask box now lines <= 1/s; clip <file>"
IT-15,<commit>,<YYYY-MM-DD>,<pass|fail>,"iRacing only, masking on; <n> validation errors, <n> from SimRacingXR; order <order | not seen>"
```

The run log is committed to `tests/results/runs/varjo-xr4-integration-dev-m3-first-hole.log` with the pull request. G1 is reported as pass only when an IT-03 row (or an IT-10 row for Plan B) says `pass` and the route is set in the build. Nothing is marked pass without your results.
