SimRacingXR rig bundle, commit @COMMIT@, branch @BRANCH@ (milestones M1 and M2, tests IT-01 and IT-02)

SimRacingXR_Launcher.exe  status lights, layer registration, bench start, run log
srxr.exe                  command-line launcher: srxr list, srxr launch iracing (M2)
config\launcher.json      srxr's game list (schema in schemas\launcher.schema.json) (copy to %LOCALAPPDATA%\SimRacingXR\config to change a path)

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
