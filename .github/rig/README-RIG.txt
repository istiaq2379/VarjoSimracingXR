SimRacingXR rig bundle, commit @COMMIT@, branch @BRANCH@ (milestone M1, test IT-01)

SimRacingXR_Launcher.exe  status lights, layer registration, bench start, run log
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
