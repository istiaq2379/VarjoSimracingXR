# Requirements and traceability

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

## Stakeholder requirements

Thirteen requirements, written from the driver’s seat, define what done means. Each one has an acceptance test with the same number (UR-03 is accepted by AT-03).

| ID | Requirement | Priority |
| --- | --- | --- |
| UR-01 | See my real hands on the wheel inside the game | Must |
| UR-02 | See the real wheel rim turning with my steering | Must |
| UR-03 | Set the centre once with one key; the masks then stay fixed to the rig when I move my head or recentre | Must |
| UR-04 | Run on my XR-4 without a Varjo Base Pro license | Must |
| UR-05 | Keep iRacing at 90 FPS with best image quality | Must |
| UR-06 | Work in iRacing first, then Le Mans Ultimate and Assetto Corsa EVO | Must |
| UR-07 | Calibrate once on the bench and reuse it in every game | Should |
| UR-08 | See the button box when I look at it | Should |
| UR-09 | Run alongside SimHub and Crew Chief with no extra steps before a race | Should |
| UR-10 | Install once and switch it on or off per game | Should |
| UR-11 | See my legs and pedals in the footwell | Should |
| UR-12 | Work in Assetto Corsa and RaceRoom | Should |
| UR-13 | Change settings, and which parts run, in JSON files without rebuilding | Must |

## System requirements

Sixteen system requirements turn the driver’s wishes into things that can be measured; the system tests check each one. The numbers in Target are proposals to confirm after the first measurements.

| ID | Requirement | Target | From | Verified by |
| --- | --- | --- | --- | --- |
| SR-01 | Submit the game frame with alpha blend and source alpha; alpha 0 inside every mask volume | Passthrough shows only inside masks | UR-01, UR-02, UR-08, UR-11 | IT-03, ST-01 |
| SR-02 | Draw the wheel mask at the real rim position | Edge error ≤ 10 mm at the rim | UR-02 | ST-02 |
| SR-03 | Rotate the wheel mask by the DirectInput steering angle × rotation range | Angle error ≤ 2°, lag ≤ 1 frame (11.1 ms at 90 Hz) | UR-02 | IT-04, ST-03 |
| SR-04 | Store the rig pose against a Varjo marker, spatial anchor or stage space; set it with one centre key | Shift ≤ 5 mm after recentre, head motion, or headset off and on | UR-03 | IT-05, ST-04 |
| SR-05 | Build hand masks from XR\_EXT\_hand\_tracking joints, with a wheel volume when tracking drops | Hands visible on the wheel at all times | UR-01 | IT-06, ST-01 |
| SR-06 | Use only features free on the XR-4 or covered by the Legacy license | No Varjo Base license notification | UR-04 | ST-08 |
| SR-07 | Keep the layer’s cost per frame small | CPU ≤ 0.3 ms, GPU ≤ 0.5 ms, 90 FPS held | UR-05 | ST-05 |
| SR-08 | Keep the layer’s memory small and flat | CPU ≤ 100 MB and VRAM ≤ 256 MB added; growth ≤ 2 MB per hour | UR-05 | ST-06 |
| SR-09 | Load as an OpenXR API layer in iRacing, LMU and ACE; in AC and RaceRoom through OpenComposite | Mask works in each game | UR-06, UR-12 | IT-02, IT-11, IT-15, ST-09 |
| SR-10 | Read and write calibration.json in one fixed config folder, shared by bench and layer | Same mask placement in both | UR-07 | IT-07 |
| SR-11 | Pass the game frame through unchanged when disabled or on any error, and log the cause | Never a black or frozen frame | UR-05, UR-09 | ST-07 |
| SR-12 | Enable per game by executable name; install with one installer | No manual file copying | UR-10 | IT-02, AT-10 |
| SR-13 | Run beside SimHub and Crew Chief | No conflicts over a full race | UR-09 | IT-08 |
| SR-14 | Keep every tunable value and the component wiring in JSON files, each checked against a JSON Schema; nothing tunable hard-coded | A value or a component changes without a rebuild; a bad file is refused with the field named | UR-13 | UT-18, UT-19, IT-13 |
| SR-15 | Offer development diagnostics, switched on in diagnostics.json and off in the shipped defaults: counters (frames seen by xrEndFrame, calls per hooked OpenXR function, masks drawn, pass-through fallbacks, errors), a QPC timestamp per frame and event, trace-level log, Tracy zones and the diagnostics CSV | Off: no measurable cost; on at the default rate: ≤ 0.05 ms CPU per frame and the SR-07 budget still held | UR-05, UR-13 | UT-32, IT-16, ST-05 |
| SR-16 | Ship production crash diagnostics, always on: a minidump and a crash record on any crash in the layer or the bench, a size-capped info log and the run health summary; kept on the PC only | Every crash leaves one dump and one record that symbolise against the release PDBs; nothing sent over the network; at most the configured number of dumps kept; diagnostics never crash the game themselves | UR-05, UR-09 | UT-33, IT-16, ST-10 |

## Traceability

Every stakeholder requirement traces through a system requirement to the tests that prove it. Unit tests trace to modules (see Module design), not to these rows.

| Stakeholder | System | Integration | System test | Acceptance |
| --- | --- | --- | --- | --- |
| UR-01 Hands | SR-01, SR-05 | IT-03, IT-06 | ST-01 | AT-01 |
| UR-02 Wheel | SR-01, SR-02, SR-03 | IT-04 | ST-02, ST-03 | AT-02 |
| UR-03 Centre key | SR-04 | IT-05 | ST-04 | AT-03 |
| UR-04 No Pro license | SR-06 | IT-10 | ST-08 | AT-04 |
| UR-05 90 FPS | SR-07, SR-08, SR-11, SR-15, SR-16 | IT-09, IT-16 | ST-05, ST-06, ST-07, ST-10 | AT-05 |
| UR-06 iRacing, LMU, ACE | SR-09 | IT-02, IT-15 | ST-09 | AT-06 |
| UR-07 Calibrate once | SR-10 | IT-07 |  | AT-07 |
| UR-08 Button box | SR-01 | IT-12 | ST-01 | AT-08 |
| UR-09 SimHub, Crew Chief | SR-11, SR-13, SR-16 | IT-08, IT-16 | ST-07, ST-10 | AT-09 |
| UR-10 Install, per game | SR-12 | IT-02 |  | AT-10 |
| UR-11 Footwell | SR-01 |  | ST-01 | AT-11 |
| UR-12 AC, RaceRoom | SR-09 | IT-11 | ST-09 | AT-12 |
| UR-13 JSON config | SR-14, SR-15 | IT-13, IT-14, IT-16 |  | AT-13 |
