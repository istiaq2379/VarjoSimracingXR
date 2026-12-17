# Phase 0 baseline (Lab Tools): Varjo Lab Tools masking in iRacing on the XR-4

| | |
| --- | --- |
| Plan ID | None. This baseline has no IT or ST ID in the plan. A proposed row is at the end of this file. |
| Comes from | `docs/development-path.md`, Phase 0: try Lab Tools masking in iRacing (marker on the rig, marker on the wheel hub, depth test for hands) and confirm that no license notification appears |
| Gate | None (not part of G1 to G4) |
| Status | Not run |
| Checklist | integration-tester, written 2026-12-17 against repo commit 4095bb6 |
| Run by | The driver, on the rig |

## Purpose

Before we build our own masking, we need to know what Varjo's own tool can do on this rig. Later results get compared against it. There are three runs:

- **Run A:** a cockpit mask anchored to a static Varjo marker on the rig.
- **Run B:** a wheel-rim mask anchored to a Varjo marker on the wheel hub, with prediction on, turned from lock to lock.
- **Run C:** Varjo's video depth test showing your real hands, with no hand mask.

Through all three runs, also check whether Varjo Base shows a license notification. Lab Tools masks other apps with blend control masks. Varjo lists those as a Pro feature for XR-4s bought after 25 March 2025. Our headset has a Legacy license, which very likely covers them. A notification over the headset view means it doesn't.

Where the results get used:

- **License check:** early evidence for Plan B (IT-10) and SR-06 (no Pro license needed). It does not replace IT-10, ST-08 or AT-04.
- **Run A:** how steady a rig pose anchored to a marker really is (IF-04, IT-05, and Phase 1 "anchor the rig with a Varjo marker").
- **Run B:** whether a marker on a turning hub is good enough, or whether the wheel angle has to come from DirectInput as planned (SR-03).
- **Run C:** the plan's open question "Does iRacing submit a depth buffer, so Varjo's depth test could stand in for hand capsules?"
- **All runs:** the edge quality and feel that IT-03 (our layer in iRacing) should at least match.

## What this is not

- **No SimRacingXR code runs.** Close the SimRacingXR bench app, because Varjo runs only one OpenXR app at a time. Lab Tools is a separate native Varjo app, so it runs alongside iRacing.
- **Do not save masks into Varjo Base.** That needs Varjo Base Pro and Base 4.11 or later, and the Legacy license doesn't cover it. If Lab Tools has some other way to keep a mask, write down what you used.
- **Don't change a pass criterion during the run.** If a criterion looks wrong, write down why in the notes and keep the result as it is.

## Rating scale (used for edges, steadiness and lag)

1 = unusable, 2 = distracting, 3 = fine for racing, 4 = good, 5 = you can't tell it's a mask.

## Equipment

| Item | Notes |
| --- | --- |
| PC gunner2379 | RTX 5090, Ryzen 7 7800X3D |
| Varjo XR-4 | Legacy license |
| Varjo Base | Record the version. Don't update it during the test. |
| Varjo Lab Tools | Record the version (developer.varjo.com/lab-tools) |
| iRacing in VR | Same car, track and graphics settings for every run |
| Logitech G Pro wheel | Record the rotation range set in G HUB and in iRacing |
| Reaperware button box, Simagic P-HPR | Use them as normal |
| Two printed Varjo markers with different IDs | One for the rig, one for the wheel hub. Matte paper, flat. |
| Coloured tape | One short strip at 12 o'clock on the rim, for Run B. Skip it if the rim already has a mark there. |
| Controllers that work with Lab Tools | For building masks in VR with the Menu button, touchpad and trigger. Record the model. If you have no controllers, see the Appendix (OBJ import). |
| A way to record the headset view | See setup step 9 |

## Setup (once, before Run 0)

1. Print both markers at 100% scale. Measure the printed marker edge in mm and write it in the record below, because printers often scale.
2. **Rig marker (Run A).**
   - **Where:** stick it flat on a rigid part of the rig that never moves relative to the wheel base, for example a flat face on the wheel-base mount or the dash panel, 40 to 80 cm from your eyes.
   - **Visibility:** you must see it from your seat when you look at the wheel, and the rim and your hands must not cover it.
   - **Avoid:** the seat if it slides, and anything that shakes more under FFB than the wheel base itself.
   - **Record:** where it is, for example "dash panel, 15 cm left of the wheel centre, 10 cm above the top of the rim".
3. **Hub marker (Run B).**
   - **Where:** stick it flat on the centre of the wheel hub, facing you.
   - **Fixing:** tape it so it can't come off at full lock, and keep it off any buttons or paddles you need.
   - **Rim mark:** with the wheel straight, put the tape strip at the top centre of the rim.
4. **Close other apps.**
   - Close the SimRacingXR bench app, SimHub and Crew Chief, so the baseline has fewer variables.
   - Close anything else that uses Varjo masking. Only one app can use blend control masks at a time.
5. **Record the OpenXR API layers.** These are installed on the PC and run inside iRacing. Run this in PowerShell and copy the output (a value of 0 means enabled):

   ```powershell
   Get-ItemProperty 'HKLM:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit','HKCU:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit' -ErrorAction SilentlyContinue
   ```

   Don't change any layer for this test.
6. **Start Varjo Base and record:**
   - its version and the license it shows
   - whether the headset ever got a license key reissued after a repair or replacement (Legacy licenses issued that way may not cover everything)
   - a screenshot of its mixed reality or video pass-through settings and its display settings (refresh rate, resolution, foveated rendering)
7. **License checkpoint L1.** Put the headset on with nothing else running. Note any notification over the view (see "License notification check").
8. **Start iRacing in Test Drive** (offline, no other cars).
   - **Car and track:** pick the ones you want for all later iRacing tests and record them. ST-05 needs the same combination every time.
   - **VR mode:** record whether iRacing runs through OpenXR or OpenVR.
   - **Graphics:** take a screenshot of the graphics options, or copy the renderer `.ini` files from `Documents\iRacing`.
9. **Test the clip recording** with a 5 s clip.
   - **Method:** record a desktop mirror of the headset view (for example from Varjo Base), captured with OBS or Windows Game Bar.
   - **Check:** the clip must show the real-world video and not only the game.
   - **If it doesn't:** film through a lens with a phone, or say so and rely on notes.
   - **Record:** the method you used.

## Run 0: reference without Lab Tools (about 5 min)

Don't start Lab Tools yet.

1. Sit in the pit box and look straight ahead. Turn on iRacing's frame-rate display (Ctrl+F by default, but check your bindings). Record the FPS as **spot P**.
2. Drive 3 laps. Pick one corner to use in every run, write down its name, and glance at the FPS there as **spot T**.
3. Note how smooth it feels. Runs A, B and C are compared with this.
4. Go back to the pit box.

| Run 0 record | Value |
| --- | --- |
| FPS at P / at T | |
| Smoothness, anything odd | |

## Start Lab Tools

1. With iRacing still in the pit box, start Lab Tools and record its version.
2. **License checkpoint L2.** Watch the headset view for 30 s.
3. Keep the Lab Tools window focused and on top in Windows, as Varjo recommends. Click its window again any time you've clicked somewhere else.
4. If the Lab Tools menu in the headset doesn't appear or doesn't work while iRacing runs, do one of these, then go back to the pit box once the mask is built, and write down which one you did:
   - exit iRacing to its menu, or
   - close iRacing, build the mask, then restart iRacing.

## Run A: cockpit mask on a static rig marker

**Goal:** see the real wheel area and the button box inside iRacing, through a mask that stays fixed to the rig.

### Steps

1. Sit in your normal driving position. Look at the rig marker for a few seconds.
2. With the controller, press Menu to go to Page 1, select **Add mask**, then choose **Varjo Marker** as the anchor.
3. In the Lab Tools 2D window on the desktop, set:
   - the marker ID to the rig marker's ID
   - the behaviour to **static** (the default)

   Take a screenshot of these settings.
4. Press Menu to go to Page 2. Use the touchpad to pick **Add vertex**, then pull the trigger to place 6 to 10 vertices, in order, around the area you want to see:
   - Go around the wheel rim with about 5 cm of margin, and include the button box.
   - Place the vertices at about the depth of the rim or just behind it.
5. Use the touchpad to pick **Fill polygon**, then pull the trigger. The area should now show the real world. **License checkpoint L3.**
6. Fix any corner with **Move vertex**, or delete a wrong one with **Remove vertex**.
7. Put the controllers down and your hands on the wheel. Click the Lab Tools window so it has focus. **Start the clip.**
8. Sit still for 10 s.
9. Lean forward, back, left and right by about 20 cm. Turn your head to both mirrors, then look down at the button box.
10. Look away so the rig marker is out of view for 10 s, then look back.
11. Recentre the view in Varjo Base. Then use iRacing's own recentre. The game view may move; the mask must not.
12. Take the headset off for 10 s, then put it back on.
13. **Input check with Lab Tools focused.** Check each of these and record what works:
    - steering
    - throttle and brake
    - FFB
    - one button-box button
    - one iRacing keyboard key
14. Click the iRacing window to give it focus. Do the masks still show? Record, then click Lab Tools again.
15. Drive 3 laps. Record the FPS at P and T. **License checkpoint L4.** **Stop the clip.**

### What to look for

- **Steadiness:** does the mask edge stay on the same real features (rim, dash, button box), or does it jitter, drift or jump? If it moves, estimate by how much, in cm.
- **Marker out of view:** what happens while you look away, and when you look back (holds, vanishes, jumps)?
- **Recentre and headset off:** after each one, is the mask in the same place?
- **Edges:** are they sharp, shimmering, offset from where they should be, or ringed with a halo?
- **Hands:** are they visible on the rim and when you reach for the button box?

### Pass when (all must hold)

- **What shows:** the real wheel area and button box show inside the mask, and the game shows outside it.
- **Stays fixed:** the mask stays on the same real features through steps 8 to 12, with no drift or jump you can see.
- **Input:** the wheel, pedals, FFB and button box all work in iRacing while Lab Tools has focus. Record the keyboard result either way, but it doesn't decide pass or fail.
- **Frame rate:** FPS at P and T is the same as Run 0, with no frame drops you can feel.
- **License:** no notification at L3 or L4.

### Record

| Run A record | Value |
| --- | --- |
| Marker ID, printed size (mm), behaviour as set in Lab Tools | |
| Vertices used, what the mask covers | |
| Steady at rest (1 to 5) | |
| Stays on the rig with head moves (1 to 5); largest shift seen (cm) | |
| Marker out of view, then back | |
| Varjo Base recentre / iRacing recentre | |
| Headset off and on | |
| Edge quality (1 to 5) | |
| Lab Tools focused: steering / pedals / FFB / button box / keyboard | |
| iRacing focused: masks still shown? | |
| FPS at P / at T | |
| Frame drops felt | |
| Notification at L3, L4 (none, or exact text) | |
| Clip file | |
| Result (pass / fail) | |

## Run B: wheel-rim mask on a hub marker, prediction on

**Goal:** a mask that turns with the real rim, tracked from the marker on the hub.

The rim is round, so a round mask looks the same at any angle. The tab at 12 o'clock is what shows whether the mask really turns with the wheel, and how far it trails.

**Safety:** do the sweeps in the pit box with the car stopped. Keep your thumbs off the spokes on fast sweeps, because FFB pulls the wheel back.

### Steps

1. Hide or remove the Run A mask, so only the rim mask shows. Record which you did.
2. Keep the wheel straight and look at the hub marker for a few seconds.
3. Press Menu to go to Page 1, select **Add mask**, then choose **Varjo Marker** as the anchor.
4. In the 2D window, set:
   - the marker ID to the hub marker's ID
   - the behaviour to **moving**, with **prediction on**

   Record the setting names and values exactly as Lab Tools shows them, and take a screenshot.
5. On Page 2, use **Add vertex** to place 10 to 12 vertices in order around the outside of the rim:
   - Keep them about 3 cm outside the rim, in the plane of the rim.
   - At 12 o'clock, add two vertices about 5 cm out beside the tape strip, so the outline has a tab there.
6. Use **Fill polygon**, then adjust with **Move vertex**. **License checkpoint L5.**
7. Put your hands on the wheel and click the Lab Tools window. **Start the clip.**
8. Hold the wheel straight and still for 10 s.
9. **Slow sweep:** turn from the centre to full left lock, then to full right lock, then back to the centre, taking about 10 s for each leg. Watch the tab against the tape and the mask edge against the rim.
10. **Fast sweeps:**
    1. Make 3 quick flicks to about 90° left and right.
    2. Make one quick turn from full lock to full lock.
    3. Stop dead and watch whether the mask catches up.
11. While turning slowly, cover the hub marker with one hand for 3 s.
12. Drive 3 laps and record the FPS at P and T. **Stop the clip.**
13. **Optional B2:** turn prediction off and repeat steps 9 and 10, with a separate clip. Note the difference, then turn prediction back on.

### What to look for

- **Tab and rim:** does the tab stay on the tape, and does the rim stay inside the mask, all the way from lock to lock?
- **Lost tracking:** at which angles is the mask lost, does it jump or flip, or does it freeze? For example: when the marker is upside down, or when a hand covers it. Does it recover?
- **Lag:** on fast sweeps, how far does the tab trail the tape (cm at the rim, or "none seen")? Is the lag bad enough to bother you while driving?
- **Covered marker:** with the marker covered (step 11), does the mask freeze, vanish or drift?

### Pass when (all must hold)

- **Slow sweep:** the tab stays on the tape and the rim stays inside the mask from lock to lock.
- **Driving:** on the 3 laps, the rim stays visible and turns with you, and the mask is never lost. Losses while you deliberately cover the marker in step 11 don't count.
- **Input and frame rate:** both are as in Run A, and FPS matches Run 0.
- **License:** no notification at L5.

Lag on fast sweeps is recorded as a rating, not as pass or fail: Lab Tools is the reference here. Our own target (SR-03: 1 frame or less) applies to our tool.

### Record

| Run B record | Value |
| --- | --- |
| Marker ID, printed size (mm), behaviour and prediction settings as named in Lab Tools | |
| Wheel rotation range (G HUB / iRacing car) | |
| Slow sweep: tab stays on tape? Angles where lost, jumped or flipped | |
| Fast sweep lag (1 to 5); how far the tab trails (cm) | |
| Marker covered: what the mask did | |
| Edge quality (1 to 5) | |
| Laps: rim visible and turning? Any losses? | |
| FPS at P / at T | |
| Frame drops felt | |
| B2 (prediction off): difference, or "not done" | |
| Notification at L5 (none, or exact text) | |
| Clip file(s) | |
| Result (pass / fail) | |

## Run C: video depth test for hands, no hand mask

**Goal:** real hands show over the game through Varjo's depth test alone.

### Steps

1. Hide or remove every Lab Tools mask. Check that the game fills the view with no passthrough anywhere.
2. In the Lab Tools 2D window, open the **video depth testing** section.
3. Turn on the depth test or its override, and record the names and values exactly as Lab Tools shows them.
   - If there is a range setting, start near 0 to 1 m (the range the plan uses for hands).
   - Take a screenshot. **License checkpoint L6.**
4. Put your hands on the wheel. If your hands don't show, try each option in turn and write down each one you tried and what it did. Stop when the hands show or you've tried them all.
5. **Start the clip**, then:
   1. Hold the wheel still.
   2. Steer, moving your hands around the rim.
   3. Reach to the button box.
   4. Raise one hand in front of your face.
   5. Move one hand off the wheel to the side.
6. Drive 3 laps and record the FPS at P and T. **Stop the clip.** **License checkpoint L7.**

### What to look for

- **Hands:** do they appear at all? Are they whole, or with holes or missing fingers?
- **Edges:** are they ragged, ringed with a halo, or flickering?
- **In-game wheel and arms:** do iRacing's wheel or the driver's arms draw over your real hands, or mix with them?
- **Unwanted real world:** does it show where you don't want it, such as the real rim, dash, monitor, legs or walls?
- **Game replaced:** is part of the game replaced where nothing real is close?

If the hands never appear with any setting, that may mean iRacing doesn't submit a depth buffer (an open question in the plan). Write down what you saw.

### Pass when (all must hold)

- **Hands:** your real hands show over the game on the wheel and at the button box through the 3 laps.
- **Nothing beyond reach:** no real-world video replaces the game beyond arm's reach.
- **Frame rate:** FPS matches Run 0, with no frame drops you can feel.
- **License:** no notification at L6 or L7.

### Record

| Run C record | Value |
| --- | --- |
| Depth test settings used (names and values) | |
| Settings tried that didn't work | |
| Hands visible? Whole / holes / missing fingers | |
| Edge quality (1 to 5) | |
| In-game wheel or arms over the real hands? | |
| Real world showing where unwanted | |
| FPS at P / at T | |
| Frame drops felt | |
| Notification at L6, L7 (none, or exact text) | |
| Clip file | |
| Result (pass / fail) | |

## Finish

1. Close Lab Tools while iRacing is still running. Check that iRacing goes back to the full game view with no passthrough left behind, and record it.
2. Close iRacing.

## License notification check

Varjo doesn't block a feature the license doesn't cover. Instead, Varjo Base shows a notification over the headset view, and that notification is the signal.

At each point, watch the headset view for 30 s after the action, then glance at the Varjo Base window on the desktop.

| Point | When | Notification? (none, or exact text) |
| --- | --- | --- |
| L1 | Setup step 7: Varjo Base only, headset on | |
| L2 | Lab Tools started | |
| L3 | First mask filled (Run A, step 5) | |
| L4 | Driving with the rig mask (Run A, step 15) | |
| L5 | Rim mask with prediction on (Run B, step 6) | |
| L6 | Video depth test on (Run C, step 3) | |
| L7 | After the last lap of Run C | |

- **If a notification appears:** photograph it or keep it in the clip, and write down the exact text and the point. Then carry on, because the feature still runs.
- **If it was already there at L1:** Lab Tools didn't cause it. Stop and send me the text, because the later points can't be judged while it shows.

**Pass when** there's no notification at L1 to L7, or at any other time in the session.

## What to send back

1. **Run record:** the table below, plus the Run 0, A, B and C record tables. Fill in this file, a copy of it, or plain text, whichever is easiest.

   | Run record | Value |
   | --- | --- |
   | Date | |
   | Repo commit this checklist came from (`git rev-parse --short HEAD`) | |
   | Varjo Base version; license shown; key ever reissued after repair or replacement? | |
   | Varjo Lab Tools version | |
   | NVIDIA driver version | |
   | iRacing version or build; OpenXR or OpenVR | |
   | Car, track, session type (Test Drive) | |
   | iRacing graphics settings (screenshot or `.ini` file names) | |
   | Varjo Base settings: refresh rate, resolution, foveated rendering, mixed reality / video pass-through | |
   | OpenXR API layers (output of setup step 5) | |
   | Rig marker: ID, printed size (mm), where | |
   | Hub marker: ID, printed size (mm) | |
   | Controllers used, or "OBJ import" | |
   | Clip method | |
   | Lighting in the room (for marker tracking) | |
   | Anything unexpected (Lab Tools crash, input lost, passthrough left on) | |

2. **Clips:** one per run, 20 to 60 s each, named `runA`, `runB`, `runB2` (if you did it) and `runC`.
   - Keep them out of the git repo and tell me the folder path.
   - What each clip should show:
     - **A:** head moves, looking away, recentre
     - **B:** slow and fast sweeps
     - **C:** hands on the wheel, at the button box, and through one corner
3. **Screenshots:**
   - Varjo Base version and license
   - Varjo Base settings
   - Lab Tools version
   - Lab Tools 2D settings for each run
   - iRacing graphics
4. **Notifications:** the exact text and the point for each one, or "none seen at L1 to L7".
5. **Notes:**
   - edge quality
   - lag of the wheel mask
   - frame drops felt
   - anything that surprised you

### How I record it

I add one row per item to `tests/results/integration.csv`, with these fields:

- `test_id`: `Phase 0 baseline (Lab Tools)`
- `commit`: the repo commit above
- `date`: the run date
- `status`: pass, fail or not run
- `notes`: starts with `Run A:`, `Run B:`, `Run C:` or `License:`, followed by the versions and your notes

Nothing is marked pass without your result.

## Results summary (fill in)

| Item | Result (pass / fail / not run) | Key numbers | Notes |
| --- | --- | --- | --- |
| Run 0: reference without Lab Tools | reference only | FPS P: / T: | |
| Run A: cockpit mask, static rig marker | not run | edge /5, steady /5, FPS P: / T: | |
| Run B: rim mask, hub marker, prediction on | not run | lag /5, edge /5, lost at angles: | |
| Run B2: prediction off (optional) | not run | lag /5 | |
| Run C: video depth test, hands | not run | edge /5, FPS P: / T: | |
| Input with Lab Tools focused | not run | wheel / pedals / FFB / button box / keyboard | |
| License notification, L1 to L7 | not run | none, or text and point | |

## Appendix: no controllers (OBJ import)

Lab Tools can import a mask as an OBJ mesh instead of building it with controllers. The mesh is placed relative to its anchor, so its coordinates have to be in the marker's own frame. We don't know Lab Tools' axis directions or units yet, so check them first.

1. **Import the probe.** Import `tests/integration/baseline-labtools/axis-probe.obj`, anchored to the rig marker (static). The probe is three thin strips from the marker centre, written in metres:
   - 15 cm along +X
   - 10 cm along +Y
   - 5 cm along +Z
2. **Check the axes.** In the headset, note where each strip points relative to the printed marker. For example: "long strip to the right along the marker, medium strip up along the marker, short one straight out towards me".
   - If nothing shows, or a huge area shows, the units are different. Write that down.
3. **Measure, in mm from the marker centre:**
   - **Run A:** the corners of the area to show (around the wheel with about 5 cm of margin, plus the button box). Give each as right, up, and out of the marker face.
   - **Run B:** the rim's outer diameter, the distance from the hub marker face back to the rim's front plane, and where the tape strip is.
4. **Send the probe result and the measurements.** I'll write `rig-mask.obj` and `rim-mask.obj` into `tests/integration/baseline-labtools/`.
5. **Import and continue.** Import each file with the same anchor and settings as Run A and Run B, then continue from Run A step 7 and Run B step 7.

## Proposed plan row

This baseline has no ID in the plan. If you want it tracked, add a row like the one below to the "Integration tests" table in `docs/SimRacingXR V-model development plan.md`.

The ID is only a suggestion. IT-15 is the next free number. A separate prefix such as BL-01 may fit better, because the baseline crosses none of our interfaces. If you add it, you could also list it next to IT-10 in the UR-04 row of the traceability table.

| ID | Interface | Setup | Pass when | Status |
| --- | --- | --- | --- | --- |
| IT-15 (proposed) | None of ours: Varjo Lab Tools baseline. Informs SR-06, IT-10 and the open question on iRacing's depth buffer. | Lab Tools over iRacing on the XR-4 (Legacy license): cockpit mask on a static rig marker; rim mask on a hub marker with prediction, turned lock to lock; video depth test for hands | Each run shows its target in iRacing (cockpit, turning rim, hands), with input and FPS as without Lab Tools; no Varjo Base license notification | Not run |

Until a row like this is added, results are recorded under the name `Phase 0 baseline (Lab Tools)`.
