# IT-01: the bench on the XR-4 with the SimRacingXR layer loaded (milestone M1)

| | |
| --- | --- |
| Plan ID | IT-01 (IF-02): "Bench on the XR-4 with the rig loaded. Pass when: rig drawn; cutouts show passthrough" |
| Milestone | M1: the bench runs on the XR-4 with the layer loaded; the rig is drawn and the layer logs frame timing |
| Also checks | IF-10 (layer registration, HKCU), IF-09 (layer log and run log), the launcher's status lights |
| Gate | Needed before the route changes (plan step 1: "Record IT-01 before changing the route") |
| Status | Not run |
| Checklist | integration-tester, written 2026-12-19 against branch `varjo-xr4-integration-dev/m1-layer-in-bench` at f20051e |
| Run by | The driver, on PC gunner2379 (Varjo XR-4, Legacy license) |
| Time | About 20 minutes |

## Before you start

- **No game runs in this test.** Close iRacing, LMU, ACE, SimHub, Crew Chief and Varjo Lab Tools. Varjo runs one OpenXR app at a time.
- **Don't update Varjo Base during the test.** Write its version down (step 3).
- **Don't change a pass criterion during the run.** If one looks wrong, write why in the notes and keep the result as it is.
- **Keys go to the bench's console window.** The bench reads the keyboard from its black console window, not from the 3D window. Click the console window before pressing a key.

## Bench keys you need

| Key | What it does |
| --- | --- |
| `m` | Mask mode on and off: the rig shapes become cutouts that show the real world (passthrough) |
| `p` | Passthrough on and off for the whole frame (leave it on) |
| `1`, `2`, `3` | Part E: cabin, wheel or button box mask on and off |
| `n` | Part E: the selected shape on and off |
| `h` | Print the key list again |
| `Esc` | Quit the bench. Use this, not the launcher's Stop and not the window's X, so the layer writes its last line |

Don't press `w` (it saves the rig calibration) or the edit keys (Tab, g, r, s, x, y, z, +, -) in this test, except where Part E says so.

## Part A: set up (once)

1. **Download.** From the GitHub Actions run named in the pull request, download the artifact `simracingxr-rig`. Write down the commit shown on that run page (7 characters).
2. **Unzip** to a short folder with no spaces, for example `C:\SimRacingXR\rig`. Then unblock the files, so Windows doesn't stop them. In PowerShell:

   ```powershell
   Get-ChildItem C:\SimRacingXR\rig -Recurse | Unblock-File
   ```

   If SmartScreen still says "Windows protected your PC" when you start an exe, click **More info**, then **Run anyway**. Write down that it happened.
3. **Start Varjo Base** and connect the headset. Wait until Varjo Base shows the headset as ready. Write down the Varjo Base version (Varjo Base: Help or About).
4. **Task Manager.** Open Task Manager, Details tab, sort by name, and write down every process whose name starts with `Varjo`. The launcher looks for `VarjoCompositor.exe`, `VarjoBase.exe` and `VarjoHome.exe`; nobody has checked those names on a real PC yet.

## Part B: the run with the layer

5. **Open the launcher.** Double-click `SimRacingXR_Launcher.exe`. Look at the status lights before you click anything, and write down what each shows:
   - Headline 1 should say **Varjo XR-4: running**.
   - Headline 2 should say **SimRacingXR: not running** (no bench yet).
   - Varjo Base: green, with the version. OpenXR runtime: green (Varjo). Headset: green. Bench app: red or not running. SimRacingXR layer: not seen.
   - Does the Varjo Base version in the launcher match what you wrote in step 3?
6. **Register the layer.** Click **Register layer**. It should say registered (for this user, no admin prompt). Write down the message.
7. **Start the bench.** Tick **Loader debug log**, then click **Start with layer**. The bench's console and 3D windows open.
8. **Check the lights again** after about 10 s:
   - Headline 2 should say **SimRacingXR: bench running with layer active**.
   - Bench app: green. SimRacingXR layer: green, with live fps, wait p99, layer p99 and missed.
   - Write down the fps, layer p99 and missed numbers you see.
9. **Check the bench console tail** in the launcher (or the console window). These lines must be there:
   - `SimRacingXR layer ...: found by the loader`
   - `SimRacingXR layer: active`
   - `Rig calibration file: ...` (write down the path)
   - `Environment blend mode: ALPHA_BLEND (masking available)`
10. **Headset on, solid shapes.** Sit in the rig and put the headset on. You should see solid shaded shapes for the rig (seat, wheel rim, wheel hub, button box) in a dark virtual background. They may not line up with your real rig yet; that is calibration, a later test. Write down which shapes you see and roughly where.
11. **Cutouts.** Click the bench console window and press `m`. The shapes should now be holes that show the real world (passthrough), with the virtual background everywhere else. Press `m` again to go back to solid shapes, then once more so the cutouts are on.
12. **Capture the headset view** with the cutouts on. Use Varjo Base's mirror view and a Windows screenshot (Win+Shift+S), or take a phone photo through one lens.
13. **Run for about 2 minutes** with the cutouts on. Look around normally: left, right, down at the wheel. Note any stutter, black frames or flicker.
14. **Quit from the bench.** Click the bench console window and press `Esc`. Wait until the bench windows close. The layer status in the launcher should go to idle or not active.
15. **Write the run log.** In the launcher's Run log section, check the Varjo Base version field (type it if empty), leave warm-up at 5 s, and click **Write run log**. It writes `%LOCALAPPDATA%\SimRacingXR\logs\run-YYYYMMDD-HHMMSS.log` and shows PASS or FAIL. **Take a screenshot of the whole launcher window now**, with the lights and the PASS or FAIL visible.
16. **Copy the logs** before the next run overwrites them. Click **Open logs folder** and copy these three files to a folder outside the repo, for example `C:\SimRacingXR\it01\with-layer\`:
    - the `run-....log` from step 15
    - `SimRacingXR_Layer.log`
    - `bench-console.log`

## Part C: the run without the layer (baseline)

This run shows how the bench behaves on its own. With the layer off the layer writes no log, so the run log can't count missed frames for this run. Watch and write down instead.

17. Click **Start without layer**. Check the console tail says `SimRacingXR layer: not in the chain`. Headline 2 should say **bench running, layer not seen**.
18. Headset on, press `m` for the cutouts, and run for about 2 minutes, looking around as in step 13.
19. Compare with Part B: any difference in smoothness, stutter or flicker? If Varjo Base shows a frame rate or dropped frames anywhere, write those numbers down for both runs.
20. Quit with `Esc` in the bench console window.
21. Copy `bench-console.log` to `C:\SimRacingXR\it01\without-layer\`. Don't click Write run log for this run: it would read the layer log left over from Part B and give a misleading result.

## Part D: tidy up (if you want)

22. Click **Unregister** to remove the layer from the registry. Write down the message. Leaving it registered is harmless: it loads only in apps the launcher starts with the layer on.

## Part E: mask switches (bug fix)

This checks that the cabin, wheel and button box masks switch separately; it can be run alone.

23. Start the launcher, click **Start without layer**, put the headset on. Expect solid shapes.
24. Click **All masks (M)**. Expect see-through cutouts; the bench log shows `Masks: cabin ON, wheel ON, button box ON`. With the cabin on, nearly everything around you is see-through. If the log shows a mask as OFF, an earlier save turned it off: switch it on with its button first.
25. Click **Cabin (1)**. Expect the cabin closes and the dark background is back; the wheel and button box stay see-through; log `Masks: cabin OFF, wheel ON, button box ON`. Take the proof screenshot of the headset view here.
26. Click **Wheel (2)** off then on. Expect only the wheel (rim and hub together) changes.
27. Click **Button box (3)** off then on. Expect only the button box changes.
28. Click the bench console, press `Tab` until the log names `button_box`, press `n` twice. Expect the button box disappears and comes back at once in the headset.
29. With the cabin off press `w`, quit with `Esc`, start again, click **All masks (M)**. Expect the cabin is still off.
30. Do this even if step 29 failed, or the cabin may stay off in later runs: if the log shows the cabin as OFF, click **Cabin (1)**. Then press `w` in the bench console to save it as on. Quit with `Esc`.

**Pass when:** each switch changes only its own mask, at once, in the headset, and the saved choice survives a restart.

## Part F: the launcher's recenter hotkey (SR-04)

It can be run alone, once the layer is registered from this build (step 6). On this version it moves the rig only in the bench. In a game the layer counts the request, but it has no mask to move until M3.

31. Start the launcher. The **Recenter** section shows `Hotkey: Ctrl+Alt+Home` and no red text. Click **Start with layer** and put the headset on.
32. Sit in your driving position, look straight ahead and press the hotkey. Expect the rig to move to your head; the bench console shows `Recentred at ...`, and the layer log shows `Recenter request 1 received`.
33. Minimise the launcher, turn about 45 degrees and press again. Expect the rig to follow and stay level. Restore the launcher: **Last request at** shows the time of that press.
34. Click **Recenter now**. Expect the same result as the hotkey.
35. This step does need iRacing: quit the bench first (Esc), then start it with `.\srxr.exe launch iracing` and join a test drive. Click into the game and press the hotkey a few times, a second apart. Nothing moves in the game. Expect one new `Recenter request` line in the layer log for each press.
    - No line, and **Last request at** in the launcher didn't change: the hotkey never reached the launcher, so iRacing may block system hotkeys. Click **Recenter now** and write down whether that gives a line.
    - No line, but the time did change: look for `Recenter requests on` in the layer log. If it is missing, an older layer is loaded.

**Pass when:** the hotkey and the button move the rig in the bench, also with the launcher minimised, and each press in iRacing gives one line in the layer log.

## Part G: mask switches in a game (bug fix)

This checks the launcher hotkeys `Ctrl+Shift+1` (cabin), `Ctrl+Shift+2` (wheel) and `Ctrl+Shift+3` (button box). It can be run alone, once the layer is registered from this build (step 6).

**In iRacing nothing changes in the headset, and that is correct.** The layer reads and logs the switches, but it draws no masks until M3 and M4 are rebased onto this version. In the game you check only the layer log.

**The bench, with another window in front**

36. Start the launcher, but not the bench. Expect the **Masks in games** section to show three ticked boxes, their three hotkeys and no red text. If a box isn't ticked, tick it.
37. Click **Start without layer**.
38. Click **All masks (M)** and put the headset on. Expect see-through cutouts and `Masks: cabin ON, wheel ON, button box ON` in the bench log. If one is OFF, see step 24.
39. Open Notepad and click in it, so it has the focus.
40. Press `Ctrl+Shift+1`. Expect the cabin mask to close, and the bench log to show `Masks: cabin OFF, wheel ON, button box ON`.
41. Press `Ctrl+Shift+1` again. Expect the cabin mask to come back.
42. Press `Ctrl+Shift+2` twice, about two seconds apart. Expect only the wheel to go and come back.
43. Press `Ctrl+Shift+3` twice, about two seconds apart. Expect only the button box to go and come back.

**The bench, with the launcher minimised**

44. Minimise the launcher.
45. Click in Notepad again.
46. Press each of the three hotkeys once, about two seconds apart. Expect the three masks to go one by one.
47. Press each of them once more. Expect the three masks to come back.
48. Restore the launcher. Expect three ticked boxes, and `Button box switched on for games at ...` below them.
49. Quit the bench with `Esc` in its console window.

**iRacing, with the layer**

50. Start iRacing with `.\srxr.exe launch iracing`. Leave the launcher open.
51. Join a test drive and click into the game.
52. Press `Ctrl+Shift+1`, `Ctrl+Shift+2`, `Ctrl+Shift+3`, then `Ctrl+Shift+2` again, about two seconds apart. Expect no change in the headset.
53. In the launcher, click **Open logs folder** and open `SimRacingXR_Layer.log`. Search for `Mask switches:`. Expect one line from the game start, then one line for each press, in this order:

    ```
    Mask switches: cabin off, wheel on, button box on (from ...mask-switches.cfg)
    Mask switches: cabin off, wheel off, button box on (from ...mask-switches.cfg)
    Mask switches: cabin off, wheel off, button box off (from ...mask-switches.cfg)
    Mask switches: cabin off, wheel on, button box off (from ...mask-switches.cfg)
    ```

    - Lines are missing and the boxes in the launcher didn't change: the hotkey never reached the launcher. Click a box instead and write down whether that gives a line.
    - The boxes changed, but there is no `Mask switches:` line at all: an older layer is loaded.
54. Quit iRacing normally.
55. Copy `SimRacingXR_Layer.log` to `C:\SimRacingXR\it01\mask-switches\`.

**The launcher remembers**

56. Close the launcher.
57. Start the launcher again. Expect **Wheel** ticked, **Cabin** and **Button box** not ticked. Take a screenshot.

**Clean up**

58. Do this even if a step failed: tick every box that isn't ticked. Expect three ticked boxes. Otherwise those masks stay off in later runs.

**Pass when:** each hotkey switches only its own mask in the bench, also with the launcher minimised; each press in iRacing gives the right line in the layer log; and the launcher shows the same boxes after a restart.

## Fallback: the scripts, if the launcher fails

Use these if the launcher won't start, crashes, or a button does nothing. Write down what failed and the exact error text. Run them in PowerShell from the unzipped folder (`cd C:\SimRacingXR\rig`).

| Launcher step | Script |
| --- | --- |
| 6 Register layer | `powershell -ExecutionPolicy Bypass -File scripts\Register-Layer.ps1` (check with `-Status`) |
| 7 Start with layer | `powershell -ExecutionPolicy Bypass -File scripts\Start-BenchWithLayer.ps1 -LoaderDebug info` |
| 17 Start without layer | `powershell -ExecutionPolicy Bypass -File scripts\Start-BenchWithLayer.ps1 -NoLayer` |
| 22 Unregister | `powershell -ExecutionPolicy Bypass -File scripts\Register-Layer.ps1 -Unregister` |

The bench's console appears in the same PowerShell window; press the bench keys there. For step 15, after quitting the bench with `Esc`:

```powershell
.\srxr_runlog.exe --console "$env:LOCALAPPDATA\SimRacingXR\logs\bench-console.log" --out "$env:LOCALAPPDATA\SimRacingXR\logs\run-it01.log" --commit <commit from step 1> --branch varjo-xr4-integration-dev/m1-layer-in-bench --target bench --varjo-base <version from step 3>
```

It prints a summary ending in `result=PASS` or `result=FAIL`. Screenshot that window instead of the launcher.

## Pass criteria

**IT-01 passes when all of these hold:**

1. The rig shapes are drawn in the headset (step 10).
2. With mask mode on, the shapes show the real world through them, and the rest of the view doesn't (step 11).
3. The bench runs the 2 minutes with no crash, black frame or freeze.

**M1 passes when IT-01 passes and also:**

4. The console says `SimRacingXR layer: active` (step 9).
5. The run log from Part B says `result=PASS`. That needs: the layer loaded, at least one timing window after the warm-up, a clean shutdown (`OpenXR instance destroyed (ok)`), no caught exceptions, and the layer's own time per frame (p99) within 0.30 ms.

**Recorded, but not pass or fail for IT-01 or M1:**

- Whether the launcher's lights were right (steps 5, 8, 14, 17). A wrong light is a launcher or diagnostics bug and goes to frontend-dev and diagnostics-dev.
- The baseline run (Part C) and any smoothness difference. Missed frames get a verdict only once there is a baseline count (the run log shows `n/a` for now).
- Varjo process names, SmartScreen.

## What to send back

1. **Screenshot of the launcher** after step 15, with the lights and PASS or FAIL. Also the screenshot from step 5 if a light looked wrong.
2. **Headset view** from step 12: mirror-view screenshot or phone photo through the lens, cutouts on.
3. **Files** from steps 16 and 21: the run log, `SimRacingXR_Layer.log`, both `bench-console.log` files. Tell me the folder, or attach them.
4. **The record table below**, filled in (copy it into a message; plain text is fine).

## Record (fill in)

| Item | Value |
| --- | --- |
| Date | |
| Commit of the CI run (step 1) | |
| SmartScreen or Unblock-File needed? | |
| Varjo Base version (step 3); version shown in the launcher | |
| Varjo processes in Task Manager (step 4) | |
| Lights before the bench (step 5): headline 1 / headline 2 / Varjo Base / runtime / headset / bench / layer | |
| Register layer message (step 6) | |
| Lights with the bench and layer (step 8): headline 2 / bench / layer; fps / wait p99 / layer p99 / missed | |
| Console lines found (step 9): found by the loader / layer active / blend mode ALPHA_BLEND | |
| Rig calibration file path (step 9) | |
| Shapes seen, and where (step 10) | |
| Cutouts show the real world (step 11) | |
| Stutter, black frames, flicker in 2 min (step 13) | |
| Layer light after Esc (step 14) | |
| Run log file name and result (step 15) | |
| Without layer: console says not in the chain; headline 2 (step 17) | |
| Without layer: difference from Part B; Varjo Base frame numbers if any (step 19) | |
| Unregister message (step 22), or "left registered" | |
| Launcher problems, or "fallback scripts used" and why | |
| Anything unexpected | |

## Results summary (fill in)

| Item | Result (pass / fail / not run) | Notes |
| --- | --- | --- |
| IT-01: rig drawn | not run | |
| IT-01: cutouts show passthrough | not run | |
| IT-01: 2 min with no crash, black frame or freeze | not run | |
| M1: `SimRacingXR layer: active` in the console | not run | |
| M1: run log `result=PASS` | not run | layer p99: ms |
| Launcher lights correct (recorded only) | not run | |
| Baseline without layer (recorded only) | not run | |

## How I record it

One row in `tests/results/integration.csv` per run: `test_id` `IT-01`, `commit` from step 1, `date`, `status` pass or fail, and `notes` with the Varjo Base version, the run log result and layer p99, and the launcher light findings. The run log is committed to `tests/results/runs/` with the pull request. Nothing is marked pass without your results.
