# IT-03: the first hole in iRacing (milestone M3)

| | |
| --- | --- |
| Plan ID | IT-03 (IF-01, IF-02, IF-10): "Layer cuts one hard-coded box in iRacing. Pass when: real hands visible through the box while driving" |
| Milestone | M3 "First hole in iRacing": the layer cuts one hard-coded box into iRacing's frame and your real hands show through it |
| Also checks | SR-01 (alpha blend with source alpha, passthrough only inside the box), SR-11 (any error falls back to pass-through), SR-07 (the draw's CPU and GPU time, recorded), SR-14, ST-08 (no license notification, recorded) |
| Optional | IT-15, iRacing part (Part E): the Khronos core validation layer after SimRacingXR, this time with masking on. Plan step 3 asks for it once before the route is picked |
| Gate | **G1 "Route chosen"**: IT-03 passes (alpha in the game frame), or IT-10 passes as the approved Plan B. G1 also needs the chosen route set in the build (varjo-xr4-integration-dev) |
| Status | Not run |
| Checklist | integration-tester, written 2026-12-20 against branch `varjo-xr4-integration-dev/m3-first-hole` at e2f6f63 |
| Run by | The driver, on PC gunner2379 (Varjo XR-4, Legacy license) |
| Time | About 40 minutes, plus 10 for Part E |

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

Two ways; both are read once, when the sim starts, so a change needs a new session.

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

3. **Make a results folder** `C:\SimRacingXR\it03\` with subfolders `fit`, `mask` and `passthrough`.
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

**Recorded, not pass or fail for IT-03:** the final box values, the recentre behaviour (step 16; it must work for ST-01 later), `draw cpu ms` and `gpu ms` (SR-07: `hook_cpu_ms_p99` plus `draw cpu ms` max against 0.3 ms, `gpu ms` max against 0.5 ms; ST-05 judges them), `pose mismatch`, the license notification (ST-08), the swapchain format and size, the foveation setting. Part E is its own IT-15 row.

**When IT-03 fails, what happens next:**

- **Black box, or the runtime refuses the masked frame, or `ALPHA_BLEND` not offered:** the alpha-in-the-game-frame route doesn't work on this runtime. Per plan step 3, varjo-xr4-integration-dev tries the passthrough mesh layer (`XR_ANDROID_composition_layer_passthrough_mesh`) next and I write a new IT-03 run for it. If that fails too, the route is Plan B, a native Varjo overlay with blend control masks, tested as IT-10. G1 then closes on IT-10.
- **`view_count_not_2` or `locate_not_stereo`, and it works with foveation off:** IT-03 is recorded as `fail` with the reason; the route works, quad views support goes to varjo-xr4-integration-dev before G1 (foveation off is not how you race).
- **`Mask settings: refused` or the box is in the wrong place:** fix the file and rerun; not a route failure.
- **Masking on but the box swims or lags (`pose mismatch` high), or the image outside the box changed:** a layer fault, to varjo-xr4-integration-dev, with the log and clip.
- **Layer didn't load at all:** go back to IT-02.

## What to send back

1. **Screenshots and captures:** the headset view or photo with your hands in the box (step 18), the phone clip if you made one, the srxr_runlog summary (step 22).
2. **Files**, as attachments or the folder name:
   - `C:\SimRacingXR\it03\varjo-xr4-integration-dev-m3-first-hole.log` (I commit it to `tests/results/runs/varjo-xr4-integration-dev-m3-first-hole.log`)
   - `mask\SimRacingXR_Layer.log`, `mask\srxr-launch.log`, `mask\test-mask.cfg`
   - `passthrough\SimRacingXR_Layer.log`
   - Anything in `fit\` if masking didn't work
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
| IT-15 (iRacing part, optional) | not run | |

## How I record it

One row per run in `tests/results/integration.csv` (`test_id,commit,date,status,notes`), status `pass` or `fail`, notes in double quotes:

```
IT-03,<commit>,<YYYY-MM-DD>,pass,"M3 iRacing, route alpha in game frame; Varjo Base <ver>; box <center>/<size> <anchor>; hands visible, outside unchanged; masked <N> of <M> typical, reasons -; draw cpu max <x> ms, gpu max <y> ms; run log PASS p99 <z> ms; fps mask/passthrough/IT-02 <a>/<b>/<c>; recentre <ok|note>; license notification <none|text>"
IT-03,<commit>,<YYYY-MM-DD>,fail,"M3 iRacing, route alpha in game frame; box black, log Masking on with no cause: runtime ignores alpha; next: passthrough mesh, then Plan B (IT-10)"
IT-03,<commit>,<YYYY-MM-DD>,fail,"M3 iRacing; unmasked because view_count_not_2 (quad views on); works with foveation off: <yes|no>; to varjo-xr4-integration-dev"
IT-15,<commit>,<YYYY-MM-DD>,<pass|fail>,"iRacing only, masking on; <n> validation errors, <n> from SimRacingXR; order <order | not seen>"
```

The run log is committed to `tests/results/runs/varjo-xr4-integration-dev-m3-first-hole.log` with the pull request. G1 is reported as pass only when an IT-03 row (or an IT-10 row for Plan B) says `pass` and the route is set in the build. Nothing is marked pass without your results.
