# Phase 1: Prove the route

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

**Step 1: Testable baseline**

- [ ] Record the baseline commit and the Varjo Base version used for testing
- [x] Windows 64-bit CMake build with CTest and GoogleTest, runnable in CI
- [~] Keep the current bench app working as BenchHost (builds in CI; IT-01 on the rig still to run)
- [x] Repository rules and reviewer checklist (.claude/CLAUDE.md and .claude/agents/)
- [x] Shared build workflow (`.github/workflows/build.yml`)
- [ ] WARP D3D11 device for render tests

**Step 2: Bench and shared interfaces**

- [ ] Static library boundaries for the front end, detection, Varjo integration and diagnostics
- [ ] ConfigLoader and ConfigStore with the fixed config folder, and the JSON Schemas beside the JSON files
- [ ] RigConfig load and save for every primitive
- [ ] BenchHost with its own OpenXR session
- [ ] Tests: UT-23
- [ ] Record IT-01 before changing the route

**Step 3: Decide the masking route**

- [ ] LayerDispatch written from the OpenXR loader spec (OpenXR-Layer-Template as a reference), with its manifest
- [~] Development registration with the manifest's `enable_environment` variable, so the layer loads only where that variable is set until GameProfiles exists. The loader reads it from the game's own environment, so iRacing gets a launch script that sets it; never set it user-wide, which would load the layer into every OpenXR app, the bench included
- [ ] xrEndFrame hook that passes the game frame through, then cuts a hard-coded test mask
- [ ] Try alpha blend with source alpha in the game frame
- [ ] If that fails, try XR\_ANDROID\_composition\_layer\_passthrough\_mesh
- [ ] Tests: UT-14, UT-15, UT-24
- [ ] Run iRacing once with the core validation layer (the first part of IT-15)
- [ ] Run IT-03 in iRacing, then pick the route or start Plan B (IT-10)

**G1 gate**

- [ ] IT-03 passes, or IT-10 passes as the approved Plan B route
- [ ] The chosen route is set in pipeline.json and the build

## Tests for this phase

### Unit tests

| ID | Module | Check | Pass when | Status |
| --- | --- | --- | --- | --- |
| UT-14 | MaskRenderer (WARP) | Draw a box mask into a test image | Alpha 0 inside, unchanged outside | Not run |
| UT-15 | FrameHook | Disable the layer, then inject a renderer error; change the launcher's recenter request file and its mask switches file while an instance runs, and make each fail | Frame passed through unchanged both times; each recenter request counted once; the mask switches follow the file and keep the last state while it can't be read; a failing file costs only its own function | Blocked (a5b9dfc) |
| UT-23 | BenchHost | Create the bench reference spaces with foveated rendering off, then on, then with each creation failing | VIEW space valid both times; combined-eye gaze space only when on; a failure returns its error with every handle null and nothing leaked | Not run |
| UT-24 | LayerDispatch | Negotiate with a mock loader, call a function the layer doesn't hook, ask for an extension the mock runtime lacks, then make the layer's own setup fail | Negotiation succeeds; the call reaches the next layer unchanged; the missing extension isn't enabled and is logged; after the failure every call passes straight through | Blocked (a5b9dfc) |
| UT-29 | LayerRegistration | Parse good and broken layer manifests, then query, register and unregister against a fake registry: empty, this manifest on or off, another copy, a case-only difference, an unreadable key | Right state each time; a bad manifest, a missing DLL or a missing enable variable changes nothing; after registering exactly one SimRacingXR entry is left, set to 0; other layers untouched | Not run |
| UT-30 | SystemStatus | Through a fake system probe: a working rig, then each of Varjo processes, active runtime, VarjoLib, Varjo Base version and the layer log missing or unreadable | Each of the five status lines gives the state and colour its README names; no probe failure throws | Not run |
| UT-31 | LauncherLogic | Build the bench's environment with and without the layer, quote its command line, pick the headlines from status states, and check a run log before writing it; switch each mask group and read the `maskHotkeys` section of launcher.json | Layer variables set only in the child's sorted block; arguments read back unchanged; headlines match the states; a stale or no-layer log asks first; a switch changes only its own group in mask-switches.cfg, and a bad hotkey costs only itself | Not run |
| UT-36 | Launcher, recenter hotkey | Parse good and refused hotkey texts and the `recenter` section of launcher.json, then write request files the layer's watcher reads | Valid forms round-trip; every refusal names the field; the layer counts each written request once | Pass |

### Integration tests

| ID | Interface | Setup | Pass when | Status |
| --- | --- | --- | --- | --- |
| IT-01 | IF-02 | Bench on the XR-4 with the rig loaded | Rig drawn; cutouts show passthrough | Not run |
| IT-03 | IF-01, IF-02, IF-10 | Layer cuts one hard-coded box in iRacing | Real hands visible through the box while driving | Not run |
| IT-10 | Plan B | Native overlay with blend control masks over iRacing, only if IT-03 fails | Hands visible; no license notification | Not run |
