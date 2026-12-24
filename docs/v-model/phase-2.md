# Phase 2: Build the trusted bench

[Plan index](../SimRacingXR%20V-model%20development%20plan.md)

**Step 4: Configuration and pipeline wiring**

- [ ] ConfigStore and ConfigLoader finished, with schema checks
- [ ] All six JSON files and their schemas
- [ ] C++ config structs generated from the schemas
- [ ] Pipeline registry that builds only the components pipeline.json names

**Step 5: Wheel calibration and kinematics**

- [ ] WheelInput, WheelCalibration and RigKinematics, with the calibrated rotation range applied to the steering angle
- [ ] MaskGeometry inflation in rig space
- [ ] Calibration editing by keyboard, pinch and gizmo
- [ ] Tests: UT-04 to UT-10, UT-20

**Step 6: Anchoring and hand masks**

- [ ] Anchoring against a Varjo marker, spatial anchor or stage space, with one-key recentring saved
- [ ] HandMask capsules from the hand joints, with the fallback wheel and hand volume
- [ ] PoseFilter on marker and hand poses
- [ ] Tests: UT-11 to UT-13, UT-21

**Step 7: Bench vertical slice**

- [ ] BenchHost runs the wheel, masks, anchoring and hands with the same subsystems and config as the layer
- [ ] Run IT-04 to IT-07 on the XR-4 rig, saving diagnostics for every run
- [ ] Run UT-01 to UT-12 and UT-18 to UT-21

**G2 gate**

- [ ] UT-01 to UT-12, UT-18 to UT-21 and IT-04 to IT-07 pass
- [ ] The bench produces the trusted rig pose and calibration.json

## Tests for this phase

### Unit tests

| ID | Module | Check | Pass when | Status |
| --- | --- | --- | --- | --- |
| UT-01 | RigConfig | Save, then load every primitive type in rig.json | Config identical | Not run |
| UT-02 | ConfigLoader | Load a file that isn’t valid JSON | Error logged, last good config kept | Not run |
| UT-03 | ConfigStore | Resolve the config folder from two working directories | Same absolute path | Not run |
| UT-04 | RigKinematics | Derive the hub axis from a rim tilted −0.35 rad | Axis within 0.1° of the rim normal | Not run |
| UT-05 | RigKinematics | Move the rim 50 mm | Hub centre moves 50 mm with it | Not run |
| UT-06 | RigKinematics | Steering −1, 0, 1 with a 900° range | −450°, 0°, 450° about the hub axis | Not run |
| UT-07 | WheelInput | Raw axis at min, centre, max and out of range | −1, 0, 1, clamped | Not run |
| UT-08 | MaskGeometry | Inflate a box and a cylinder by 10 mm | Closed mesh, sizes grow 20 mm, no gaps at edges | Not run |
| UT-09 | Calibration | Pinch a rim point with the wheel turned 90° | Rim is grabbed | Not run |
| UT-10 | Calibration | Check the key map in input.json | No key bound to two actions | Not run |
| UT-11 | Anchoring | Shift local space the way a recentre does | Rig world pose unchanged | Not run |
| UT-12 | Anchoring | Press the centre key, save, reload | Same rig pose within 0.1 mm | Not run |
| UT-13 | HandMask | 26 valid joints, then all joints invalid | Capsules, then the fallback volume | Not run |
| UT-18 | ConfigLoader | Load a file that breaks its schema | Refused; the error names the field | Not run |
| UT-19 | Pipeline | pipeline.json with one known and one unknown component | Known one built; load fails naming the unknown one | Not run |
| UT-20 | WheelCalibration | Fit 12 rim points with 1 mm noise | Centre within 1 mm, axis within 0.2° | Not run |
| UT-21 | PoseFilter | Still pose with jitter, then a fast move | Jitter cut at rest; lag under 1 frame at speed | Not run |

### Integration tests

| ID | Interface | Setup | Pass when | Status |
| --- | --- | --- | --- | --- |
| IT-04 | IF-03 | Bench, wheel turned lock to lock | Mask rim stays on the real rim | Not run |
| IT-05 | IF-04 | Marker on the rig, centre key pressed, then recentre in Varjo Base | Mask doesn’t move | Not run |
| IT-06 | IF-02 | Hands on and off the wheel, on the bench and in iRacing | Capsules follow the hands; fallback volume when tracking drops | Not run |
| IT-07 | IF-06 | Calibrate on the bench, then start iRacing | Same mask placement in the game | Not run |
