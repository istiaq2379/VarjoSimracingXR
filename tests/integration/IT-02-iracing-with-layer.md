# IT-02: iRacing on the XR-4 with the SimRacingXR layer loaded (milestone M2)

| | |
| --- | --- |
| Plan ID | IT-02 (IF-01, IF-10): "Layer registered, iRacing started, empty mask. Pass when: layer loads; game image unchanged" |
| Milestone | M2 "Layer in iRacing": iRacing starts with the layer loaded and the game looks unchanged |
| Also checks | SR-09 (load as an OpenXR API layer in iRacing), SR-12 (on for one game only), IF-09 (layer log and run log), the srxr launch approach (the sim inherits the enable variable from the iRacing UI) |
| Optional | The first IT-15 run (Part E): iRacing with the Khronos core validation layer after SimRacingXR in the chain. Only if the validation layer is already installed |
| Gate | None directly. Needed before IT-03 (G1), which cuts the first box in iRacing |
| Status | Not run |
| Checklist | integration-tester, written 2026-12-20 against branch `frontend-dev/m2-iracing-launch` at 1c75236 |
| Run by | The driver, on PC gunner2379 (Varjo XR-4, Legacy license) |
| Time | About 30 minutes, plus 10 for Part E |

## Before you start

- **IT-01 has passed** (or at least its Part B: the layer registers and loads in the bench). If IT-01 failed, stop here; IT-02 can't tell a layer fault from a game fault.
- **iRacing fully closed**, including its tray icon (right-click it, Exit). In Task Manager, Details tab, no `iRacingUI.exe` and no `iRacingSim64DX11.exe`. srxr refuses to start while either runs, because an iRacing that srxr didn't start doesn't get the layer's variable.
- **Close the other OpenXR apps:** the SimRacingXR bench, Varjo Lab Tools, OpenXR Toolkit's companion app. Leave SimHub and Crew Chief closed too (they are IT-08, not this test).
- **Varjo Base running**, headset connected and ready, and Varjo Base set as the active OpenXR runtime (the launcher's "OpenXR runtime" light is green). Don't update Varjo Base during the test.
- **OpenXR picked in iRacing.** In the iRacing UI's VR or display settings, the VR mode is OpenXR (not OpenVR or Oculus). Check this once before Part B and close iRacing fully again. srxr doesn't check or change it.
- **Process Explorer** (Sysinternals, free from Microsoft) downloaded. Start it with **Run as administrator**, so it can show the Environment tab of a game process.
- **Same car, track and graphics settings for both runs** (Parts B and D). A test drive on a track you know, in a car you know. Write them down.
- **Don't change a pass criterion during the run.** If one looks wrong, write why in the notes and keep the result as it is.

## What the layer does in M2

Nothing you can see. The mask is empty: the layer sits in iRacing's OpenXR chain, passes every frame through unchanged and writes one timing line a second to its log. So the test is: did it load into the sim (log), did it change nothing (your eyes), and did it cost nothing noticeable (frame timing).

The layer log `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log` is **replaced every time the layer loads**. Copy it before the next start (step 15).

## Part A: set up (once)

1. **Download** the artifact `simracingxr-rig` from the GitHub Actions run named in the M2 pull request. Write down the commit from that run page, or from `VERSION.txt` in the zip (7 characters). It must be a build of `frontend-dev/m2-iracing-launch`.
2. **Unzip** to `C:\SimRacingXR\rig` (replace the IT-01 copy) and unblock:

   ```powershell
   Get-ChildItem C:\SimRacingXR\rig -Recurse | Unblock-File
   ```

3. **Make a results folder** `C:\SimRacingXR\it02\` with subfolders `with-layer` and `without-layer`.
4. **Register the layer.** Start `SimRacingXR_Launcher.exe`, click **Register layer**, write down the message, and check the lights: Varjo Base, OpenXR runtime (Varjo) and Headset green. Close the launcher. (Fallback: `powershell -ExecutionPolicy Bypass -File scripts\Register-Layer.ps1`.)
5. **Open PowerShell** in the rig folder. Use a normal (not administrator) PowerShell unless step 8 says otherwise:

   ```powershell
   cd C:\SimRacingXR\rig
   .\srxr.exe --version
   .\srxr.exe list
   ```

   `srxr list` must show iRacing with its exe **found**. If not, write down what it shows and use `--exe "<path to iRacingUI.exe>"` on every srxr command below.

## Part B: the run with the layer

6. **Dry run:**

   ```powershell
   .\srxr.exe launch iracing --dry-run --loader-debug info
   ```

   Screenshot the window. Check:
   - No line starts with `REFUSED:`. If one does, read it, fix it (usually iRacing still running) and repeat.
   - `# exe` is your `iRacingUI.exe`.
   - `# environment` shows `ENABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK=1`, `DISABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK not set`, `XR_LOADER_DEBUG=info`.
   - Write down every `WARNING:` line. "Not registered" means step 4 didn't work: go back.
7. **Start iRacing with the layer:**

   ```powershell
   .\srxr.exe launch iracing --loader-debug info
   ```

   It must end with `started iRacingUI.exe, process id <n>, with layer`. Write down the process id. srxr exits; that is expected.
8. **If it says error 740** (the UI wants administrator rights): close everything, open PowerShell **as administrator**, repeat steps 5 to 7 there, and write down that you had to.
9. **In the iRacing UI**, check the VR mode still says OpenXR, then start a test drive with your car and track. Put the headset on when the sim loads.
10. **Process Explorer check, while the sim runs** (headset off for a moment is fine). In Process Explorer, View, Show Process Tree. Find `iRacingSim64DX11.exe`:
    - **Parent:** it should sit under `iRacingUI.exe` in the tree, and that `iRacingUI.exe` should have the process id from step 7. Double-click the sim, Image tab, read **Parent**. Screenshot the tree and the Image tab.
    - **Environment:** in the same window, Environment tab. Find `ENABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK` (value `1`) and `XR_LOADER_DEBUG` (value `info`). Screenshot it.
    - **If the parent is something else** (a service, a launcher, `explorer.exe`, a second `iRacingUI.exe` with another id), or the variable isn't there: write down the parent's name, process id and command line (Image tab), and the parent of that parent. Keep going with steps 11 to 16 anyway; they show whether the layer loaded regardless.
11. **Look at the game** for about 2 minutes of driving: a normal lap, looking left, right and down. With an empty mask the image must look exactly as iRacing always does: no black frames, no tint or colour shift, no passthrough showing, no flicker, no doubled or misaligned eyes, and no stutter you don't normally get. Write down anything you see.
12. **Frame timing.** While driving, show iRacing's frame rate readout (Ctrl+F by default) and write down the fps you see on a straight and in a slow corner. If Varjo Base shows a frame rate or dropped frames, write those down too. Use the same spots in Part D.
13. **Headset view capture**, once, on a straight: Varjo Base mirror view and Win+Shift+S, or a phone photo through one lens.
14. **Quit cleanly.** In the sim, exit the session normally (not Alt+F4, not Task Manager), so the layer writes `OpenXR instance destroyed (ok)`. Then close the iRacing UI fully, including the tray icon.

## Part C: the logs of the layer run

Do this before Part D.

15. **Copy the logs** to `C:\SimRacingXR\it02\with-layer\`, from `%LOCALAPPDATA%\SimRacingXR\logs\`:
    - `SimRacingXR_Layer.log`
    - `srxr-launch.log`

    Also write down the Modified time of `SimRacingXR_Layer.log` (Explorer, Details view). Part D checks that it doesn't change.
16. **Check the layer log** (open the copy in Notepad). It must have:
    - Near the top: `SimRacingXR layer XR_APILAYER_SIMRACINGXR_framehook in "<application>" (engine "<engine>"), OpenXR 1.x requested`. Write down the application and engine names exactly; they are what iRacing reports to OpenXR, and M13's game profiles will key on them.
    - `Hooks: xrWaitFrame on, xrEndFrame on, xrDestroyInstance on; ...`
    - About one line a second while you drove, starting `frames ... | wait ms ... | end ms ... | layer ms per frame mean ... p99 ... | missed ...`.
    - At the end: `OpenXR instance destroyed (ok); layer idle`.
    - No line starting `Caught an exception` and no `Another OpenXR instance was created`. Write down any that are there.
17. **Write the run log** for the pull request (commit from step 1):

    ```powershell
    .\srxr_runlog.exe --console "$env:LOCALAPPDATA\SimRacingXR\logs\srxr-launch.log" --target iRacing --branch frontend-dev/m2-iracing-launch --commit <commit from step 1> --out C:\SimRacingXR\it02\frontend-dev-m2-iracing-launch.log
    ```

    It prints a summary ending in `result=PASS` or `result=FAIL`; a FAIL prints its reasons. Screenshot the window. Write down `hook_cpu_ms_p99` and the result.

## Part D: the run without the layer (comparison)

18. Same PowerShell:

    ```powershell
    .\srxr.exe launch iracing --no-layer
    ```

    It must end with `started iRacingUI.exe, process id <n>, without layer`, and `# environment` must show `ENABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK not set` and `DISABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK=1`.
19. Same car, track and settings. Drive about 2 minutes, looking around as in step 11. Read the fps at the same two spots as in step 12, and Varjo Base's numbers if any.
20. **Compare with Part B:** does the image look the same (colours, sharpness, no difference you can point to)? Any difference in smoothness or stutter? Write it down even if it's "none".
21. Quit cleanly as in step 14 and close iRacing fully.
22. **Layer log untouched:** `SimRacingXR_Layer.log` must have the same Modified time as in step 15 (the layer didn't load). Copy `srxr-launch.log` to `C:\SimRacingXR\it02\without-layer\`. Don't write a run log for this run.

## Part E (optional): first IT-15 run, core validation layer after SimRacingXR

Only if the Khronos core validation layer (`XrApiLayer_core_validation.dll` and its `.json`, from the OpenXR SDK) is already on the PC. Skip it otherwise; it isn't needed for M2, and step 3 of the plan asks for it before IT-03.

23. In a **new** PowerShell in `C:\SimRacingXR\rig` (so these variables don't leak into the other runs):

    ```powershell
    $env:XR_API_LAYER_PATH = "<folder that holds XrApiLayer_core_validation.json>"
    $env:XR_ENABLE_API_LAYERS = "XR_APILAYER_LUNARG_core_validation"
    $env:XR_CORE_VALIDATION_EXPORT_TYPE = "text"
    $env:XR_CORE_VALIDATION_FILE_NAME = "C:\SimRacingXR\it02\core-validation.txt"
    .\srxr.exe launch iracing --loader-debug info
    ```

    srxr passes these on to iRacing; its `# environment` line doesn't show them (it shows only its own variables). Check in Process Explorer (as in step 10) that the sim's Environment has them.
24. Drive one lap, quit cleanly as in step 14. Copy the new `SimRacingXR_Layer.log` to `C:\SimRacingXR\it02\validation\` (the layer must still have loaded).
25. **Layer order.** The loader prints the chain at `XR_LOADER_DEBUG=info`, but to the sim's stderr, which a game window doesn't show. If you have Sysinternals DebugView, run it (Capture Global Win32) during step 23 and save its output; it may or may not catch the loader's lines (unverified). Write down the order if you get it, or "order not seen".
26. Close that PowerShell window.

IT-15 for iRacing passes when `core-validation.txt` has no error that comes from SimRacingXR and the order is recorded. If the file has errors, send it; I sort out with openxr-integration-dev whether they come from iRacing itself (that may need one more run with `--no-layer` and the same variables). This is only the iRacing part of IT-15; the test stays open for LMU and ACE.

## Pass criteria

**IT-02 passes when all of these hold:**

1. The layer loaded into the sim: the layer log from step 16 has the `SimRacingXR layer ... in "..."` line and timing lines from the drive, and Process Explorer (step 10) shows that sim process with the enable variable.
2. The game image is unchanged: nothing in step 11, and no difference you can point to between Parts B and D (step 20).
3. iRacing runs the 2 minutes with the layer with no crash, black frame or freeze.
4. The comparison run didn't load the layer (step 22: layer log untouched).

**M2 passes when IT-02 passes and also:**

5. The run log from step 17 says `result=PASS`: layer loaded, at least one timing window after the 5 s warm-up, clean shutdown (`OpenXR instance destroyed (ok)`), no caught exceptions, and the layer's own time per frame (p99) within 0.30 ms.
6. The frame rate with the layer is the same as without it at the same spots (step 12 vs step 19), within what the readout normally wanders. If it isn't, write down both numbers; I raise it with varjo-xr4-integration-dev rather than calling it here.

**How a failure is sorted:**

- **The sim's parent isn't the `iRacingUI.exe` srxr started, or the enable variable isn't in the sim's Environment:** IT-02 fails because of the **launch approach**, not the layer. Record who started the sim (step 10). It goes to frontend-dev and openxr-integration-dev for another route (IF-10), never a user-wide variable.
- **The variable is in the sim's Environment but the layer log has no new session:** a registration or layer fault. It goes to openxr-integration-dev and varjo-xr4-integration-dev, with the `srxr-launch.log` warnings.
- **The layer loaded but the image changed, or the run log fails:** a layer fault, to varjo-xr4-integration-dev.
- **srxr refused, crashed or printed something wrong:** a launcher fault, to frontend-dev.

**Recorded, but not pass or fail for IT-02 or M2:**

- The application and engine names iRacing reports (step 16), the warnings from step 6, whether administrator rights were needed (step 8), the missed-frame count (the run log shows `n/a` until there is a baseline count).
- Part E, which is recorded as its own IT-15 row.

## What to send back

1. **Screenshots:** the dry run (step 6), Process Explorer's tree, Image tab and Environment tab (step 10), the headset view (step 13), and the srxr_runlog summary (step 17). Plus the Part E Process Explorer screenshot if you ran it.
2. **Files**, as attachments or the folder name:
   - `C:\SimRacingXR\it02\frontend-dev-m2-iracing-launch.log` (the run log; I commit it to `tests/results/runs/frontend-dev-m2-iracing-launch.log`)
   - `with-layer\SimRacingXR_Layer.log` and `with-layer\srxr-launch.log`
   - `without-layer\srxr-launch.log`
   - Part E only: `core-validation.txt`, `validation\SimRacingXR_Layer.log`, the DebugView output if any
3. **The record table below**, filled in (plain text in a message is fine).

## Record (fill in)

| Item | Value |
| --- | --- |
| Date | |
| Commit of the CI run (step 1) | |
| IT-01 result it builds on | |
| Varjo Base version | |
| Car, track, graphics preset | |
| Register layer message (step 4) | |
| `srxr --version`; `srxr list` shows the exe found (step 5) | |
| Dry run: REFUSED lines, WARNING lines, `# environment` line (step 6) | |
| srxr start line and process id (step 7) | |
| Administrator PowerShell needed? (step 8) | |
| Sim's parent: name and process id; same id as step 7? (step 10) | |
| If not: who started the sim (name, id, command line, its parent) | |
| Sim's Environment shows ENABLE_... = 1 and XR_LOADER_DEBUG = info (step 10) | |
| Image with the layer: black frames, tint, flicker, stutter, eye problems (step 11) | |
| fps with the layer: straight / slow corner; Varjo Base numbers (step 12) | |
| Layer log: application and engine names; Hooks line; timing lines seen; instance destroyed (ok); exceptions (step 16) | |
| Run log result and hook_cpu_ms_p99 (step 17) | |
| Without layer: start line and `# environment` line (step 18) | |
| fps without the layer: straight / slow corner; Varjo Base numbers (step 19) | |
| Difference between the runs, image and smoothness (step 20) | |
| Layer log Modified time: after Part B / after Part D (steps 15, 22) | |
| Part E: run or skipped; validation errors (count, any naming SimRacingXR); layer order | |
| Anything unexpected | |

## Results summary (fill in)

| Item | Result (pass / fail / not run) | Notes |
| --- | --- | --- |
| Launch approach: sim started by srxr's iRacingUI.exe, variable inherited | not run | |
| IT-02: layer loaded in the sim | not run | application name: |
| IT-02: image unchanged | not run | |
| IT-02: 2 min with no crash, black frame or freeze | not run | |
| IT-02: no layer in the comparison run | not run | |
| M2: run log `result=PASS` | not run | layer p99: ms |
| M2: frame rate same as without the layer | not run | with: fps, without: fps |
| IT-15 (iRacing part, optional) | not run | |

## How I record it

One row per run in `tests/results/integration.csv` (`test_id,commit,date,status,notes`), status `pass` or `fail`, notes in double quotes:

```
IT-02,<commit>,<YYYY-MM-DD>,<pass|fail>,"M2 iRacing; Varjo Base <ver>; sim parent <ok | name>; app ""<application>""; run log <PASS|FAIL> p99 <x> ms; fps with/without <a>/<b>; <findings>"
IT-15,<commit>,<YYYY-MM-DD>,<pass|fail>,"iRacing only (first part); <n> validation errors, <n> from SimRacingXR; order <order | not seen>"
```

A launch-approach failure is recorded as `fail` with "launch approach: sim started by <who>" in the notes, so it isn't read as a layer failure. The run log is committed to `tests/results/runs/frontend-dev-m2-iracing-launch.log` with the pull request. Nothing is marked pass without your results.
