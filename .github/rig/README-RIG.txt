SimRacingXR rig bundle, commit @COMMIT@, branch @BRANCH@ (milestones M1 to M4, tests IT-01 to IT-03 and IT-14 part 1)


SimRacingXR_Launcher.exe  status lights, layer registration, bench start, run log
srxr.exe                  command-line launcher: srxr list, srxr launch iracing (M2)
config\launcher.json      srxr's game list (schema in schemas\launcher.schema.json) (copy to %LOCALAPPDATA%\SimRacingXR\config to change a path)
config\rig.json           the rig profile: mask volumes, on/off per mask, soft edges, real-world blend (schema in schemas\rig.schema.json) (M4: copy to %LOCALAPPDATA%\SimRacingXR\config and edit it, or use the launcher's Masks panel; the layer applies a change while the game runs, within live_reload_ms; the layer has this default built in)
srxr_runlog.exe           writes a run log from the console, if the launcher fails
bench\SimRacingXR.exe     the bench app (draws the rig, mask mode with m, quit with Esc)
layer\                    the API layer: SimRacingXR_Layer.dll, its manifest .json, its .pdb
scripts\                  fallback PowerShell scripts; keep them together (they load LayerRegistration.ps1)
VERSION.txt               commit, branch, CI run and build date

IT-01 in brief (close every game and Varjo Lab Tools first; one OpenXR app at a time):
0. Install or update the Microsoft Visual C++ 2015-2022 x64 Redistributable (the latest, from Microsoft's site:
   https://aka.ms/vs/17/release/vc_redist.x64.exe). The bench uses the DLL runtime (its vendored OpenXR loader
   is /MD) and an older one can crash a newer build. The launcher and srxr_runlog use the static runtime.
1. Unzip to C:\SimRacingXR\rig, then in PowerShell: Get-ChildItem C:\SimRacingXR\rig -Recurse | Unblock-File
2. Start Varjo Base, connect the XR-4, write down the Varjo Base version.
3. Start SimRacingXR_Launcher.exe, note the lights, click Register layer.
4. Tick Loader debug log, click Start with layer; check the lights and console lines.
5. In the headset: rig shapes drawn; press m in the bench console for cutouts; 2 minutes; quit with Esc.
6. Click Write run log, screenshot the launcher, copy the logs; then the run without the layer.

Full checklist and what to send back:
@REPO_URL@/blob/@COMMIT_FULL@/tests/integration/IT-01-bench-with-layer.md

IT-02 in brief (M2, after IT-01 passes; close iRacing fully, including its tray icon):
1. Layer registered as in IT-01 step 3. In PowerShell in C:\SimRacingXR\rig:
   .\srxr.exe launch iracing --dry-run        (check the exe it found and that nothing is REFUSED)
   .\srxr.exe launch iracing --loader-debug info
2. In the iRacing UI pick OpenXR, join a test drive, drive 2 minutes: the image must look unchanged.
   While it runs, in Process Explorer: the parent of iRacingSim64DX11.exe is the iRacingUI.exe srxr started,
   and its Environment tab shows the layer's enable variable = 1. If not, note who started the sim instead.
3. Quit iRacing, then check %LOCALAPPDATA%\SimRacingXR\logs: SimRacingXR_Layer.log shows the layer loaded in
   iRacingSim64DX11.exe with frame timing lines; srxr-launch.log shows how it was started.
4. Run log of the layer run (before the comparison run, which writes no layer log lines):
   .\srxr_runlog.exe --out it02-run.log --target iRacing --branch @BRANCH@ --commit @COMMIT@
5. Same run with .\srxr.exe launch iracing --no-layer for comparison: the layer log gets no new lines.
Details: @REPO_URL@/blob/@COMMIT_FULL@/src/frontend/Cli/README.md

IT-03 in brief (M3, after IT-02 passes; close iRacing fully, including its tray icon):
1. Register the layer again from this folder (launcher, Register layer). Turn masking on with the file
   %LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg containing:  mode = mask
   (or $env:SRXR_MASK_MODE = 'mask' in the PowerShell that runs srxr; srxr passes it on to iRacing).
2. .\srxr.exe launch iracing, join a test drive, sit in your driving position and recentre.
   Your real hands and wheel must show through a box below and ahead of your eyes; the rest is iRacing, unchanged.
   Move or resize it with box_center_m and box_size_m in the file (x right, y up, -z forward), then a new session
   (or live with the launcher's sliders, step 7).
   A black box means the runtime ignores alpha: record it.
3. Drive 5 minutes, note fps at the IT-02 spots, recentre once while seated, quit cleanly.
4. SimRacingXR_Layer.log: Masking on, then "mask on | masked N of M frames | unmasked because -" each second,
   no "Masking off for this session" cause. If frames go unmasked, copy the reasons (view_count_not_2 = quad views).
5. Run log of the masked run, before any other session:
   .\srxr_runlog.exe --out it03-run.log --target iRacing --branch @BRANCH@ --commit @COMMIT@
6. Same run with test-mask.cfg renamed away for comparison: the log says Mode passthrough.
7. M3 builds only: an M4 build has no box sliders and ignores test-mask.cfg's box_* keys, so skip Part F
   (IT-14 part 1 covers it). Sliders (Part F; no SRXR_MASK_* variables, test-mask.cfg back with mode = mask): with the hole showing in
   iRacing, open SimRacingXR_Launcher.exe, Test mask (M3). Drag Hole size 100 % -> ~200 % -> 100 %: the hole
   follows within about 0.25 s (the layer's live_reload_ms), no stutter or flicker, and the layer log gets
   "Mask box now (live)" lines, at most one a second. Pitch +30 and Roll -20 tilt it, Position y +10 cm moves it
   up. Hole size at max on a 2 m base (edit the file, Reload from file): amber "clamped" note, no size above 5 m.
   Reset to defaults puts the box back. Mode -> passthrough changes nothing until iRacing restarts, then the
   hole is gone. test-mask.cfg then holds the panel's grey-line values, your comments kept, no .tmp left.
   Send a short clip or before/after screenshots of the Hole size change.
Full checklist and what to send back:
@REPO_URL@/blob/@COMMIT_FULL@/tests/integration/IT-03-first-hole-in-iracing.md

IT-14 part 1 in brief (M4: launcher Masks panel and rig.json; after IT-03 passes; close iRacing fully):
1. Register the layer again from this folder. In %LOCALAPPDATA%\SimRacingXR\config rename any rig.json to
   rig.json.old (the layer then starts on its built-in default); test-mask.cfg says mode = mask (the launcher's
   Layer mode panel sets it). No SRXR_MASK_* variables. Launcher, Masks (rig.json): "No rig.json yet", test_box
   ticked, rim and buttons not, Soft edge 0.0 cm, "The layer draws 1 mask". Screenshot it.
2. .\srxr.exe launch iracing, test drive, driving position, recentre. The box is IT-03's: same place, same size,
   hard edge. fps at the two spots.
3. Live, no restart (pits or a slow straight): Hole size 100 % -> ~200 % -> 100 % follows within ~0.25 s
   (clip or two screenshots); Pitch +30 far edge up, Roll -20 right side down; Position y +10 cm moves it up.
   30 s of dragging Hole size on a straight at speed: no stutter (note the time for the log).
4. Whole rig Soft edge 3 cm, 4 steps: a fade instead of a hard cut (screenshot). Real world blend 50 %: half
   real, half game inside the box (screenshot), then back to 100 %.
5. Untick test_box: game unchanged, amber "no_masks" line in the panel (screenshots). Tick rim (Wheel fitted
   Wheel 1) and place it on your rim; Wheel fitted (none) removes it. Tick buttons (Button box fitted
   Button box 1) and place it. Tick test_box again.
6. Notepad: test_box "size_m" first number -1, save. The game doesn't change; the panel won't write ("changed
   outside") and, after Reload from file, names /rigs/0/masks/0/size_m/0 in red. Put the number back, save, Reload.
7. Screenshot the panel, copy rig.json, quit cleanly, copy SimRacingXR_Layer.log and srxr-launch.log, then:
   .\srxr_runlog.exe --console "$env:LOCALAPPDATA\SimRacingXR\logs\srxr-launch.log" --target iRacing --branch @BRANCH@ --commit @COMMIT@ --out it14-run.log
8. Start iRacing again: the masks and the panel are as you left them (log: "config: loaded", "Masks from
   rig.json (file)"). One lap, quit cleanly, copy the layer log.
Full checklist and what to send back:
@REPO_URL@/blob/@COMMIT_FULL@/tests/integration/IT-14-m4-masks-from-rig-json.md
