# Hooking M3 and M4 up to the mask switches and recenter

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

The branch `varjo-xr4-integration-dev/bugfix-mask-switches` gives the layer `FrameHookLayer::recenterRequests()` (a count) and `FrameHookLayer::maskSwitches()` (cabin, wheel, button box). Both are lock-free. The layer only logs them until M3 and M4 are rebased onto it.

**M3 (`varjo-xr4-integration-dev/m3-first-hole`)**

- A new recenter count moves the test box in front of the driver, whichever mask switches are on or off. The test box belongs to no group, so don't read `maskSwitches()` for it.
- Store the count at session start, so older requests don't move the box. Compare it at the first draw of a frame, where the live box is read, and move the anchor there: both eyes then agree.
- `varjo-xr4-integration-dev/m3-recenter` already has this anchor code (`FrameHookMasking.cpp`). Take that part and keep this branch's watcher, which also runs outside mask mode.
- Change the texts that say there is no mask to move: the log line, the launcher and both READMEs.

**M4 (`frontend-dev/m4-rig-profile-masks`)**

- Draw a mask only when it is enabled in `rig.json` **and** its group's switch is on. `activeMasks()` already leaves out disabled masks.
- Groups come from `MaskOwner`: `Rig` is the cabin, `Wheel` (the active wheel) the wheel, `ButtonBox` (the active button box) the button box. `LayerMask` keeps the owner only inside its name, so give it a group field.
- Read `maskSwitches()` once per frame, at the first draw, and use that value for both eyes.
- M4 joins all masks into one mesh, cores first, then soft rings. Switching at draw time needs index ranges per group for both parts. The other way is to rebuild the mesh off the frame path when a switch changes; the new mesh already starts at a frame's first draw, so both eyes agree there too.
- All masks off is a normal state (`no_masks`), not a fallback.
- The default `rig.json` holds the old test box as a rig mask, so in M4 the cabin switch hides it. Only the fallback box, used without a config folder, stays in no group.

**Conflicts to expect** (from a trial merge of each branch)

- `config/launcher.json`, `schemas/launcher.schema.json` and `SrxrCli.cpp`: keep every section (`recenter`, `maskHotkeys`, `testMaskPanel`, and `rigMaskPanel` in M4), also in the list of names srxr accepts.
- `LauncherApp.{h,cpp}`, `WinUtil.{h,cpp}`, `FrameHookLayer.{h,cpp}`, `FrameHookSettings.{h,cpp}`, `src/frontend/CMakeLists.txt` and `src/varjo/CMakeLists.txt`: keep both sides.
- The READMEs, `tests/results/unit.csv` and the FrameHook and frontend unit test files.
- Not shown by git: M4 moves `JsonValue` to `src/config` (namespace `srxr::config::json`), so `RecenterHotkey.cpp` and `MaskHotkeys.cpp` must follow.

**Check in iRacing afterwards**

- M3, `mode = mask`: turn all three switches off. The test box stays, and the recenter hotkey still moves it.
- M4: enable a cabin, a wheel and a button box mask in `rig.json`. Each hotkey switches only its own masks, in both eyes at once. A mask disabled in `rig.json` stays hidden with its switch on.
- M4: turn all three off, then on. The game image is whole, then the masks come back, with no fallback in the log.
- Both: no stutter on a switch, and draw times within the SR-07 budget.
