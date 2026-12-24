// RigMaskPanelConfig: the limits and slider ranges of the launcher's "Masks (rig.json)"
// panel (milestone M4; SR-14, IF-06, IF-08). Owner: frontend-dev.
//
// Portable C++17 with no ImGui or platform headers, so unit-tester can test it on any
// compiler.
//
// Two sources, so no limit is written twice (SR-14):
//  - RigLimits: the hard limits of every value the panel edits, read from
//    schemas/rig.schema.json (the copy built into srxr_config, embeddedSchema("rig.json")).
//    The panel clamps what it writes to them, so the layer never refuses its file.
//    Soft edge (0 to soft_m's maximum), edge steps and real-world blend (0 to 100 %)
//    take their slider ranges straight from here.
//  - RigPanelConfig: launcher.json's "rigMaskPanel" section (schemas/launcher.schema.json):
//    the write interval and the practical slider ranges (position, tilt, sizes, margin,
//    hole size), which must lie inside the schema's limits.
#pragma once

#include "TestMaskPanelConfig.h"  // Range, IsFileFn, ReadTextFn

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::frontend::rigmask {

using testmask::Range;

// One number's limits from the schema, in the file's unit (metres, degrees, 0..1).
struct Limit {
    double min = 0.0;
    double max = 0.0;
    bool exclusiveMin = false;  // the schema says exclusiveMinimum: min itself is not allowed
};

struct IntLimit {
    int min = 0;
    int max = 0;
};

// The schema's limits for the values the panel edits.
struct RigLimits {
    Limit positionM;    // $defs/position_m items: -10 to 10
    Limit rotationDeg;  // $defs/rotation_deg items: -360 to 360
    Limit sizeM;        // $defs/size_m: > 0 to 5 (box sizes, cylinder radius and length, torus radii)
    Limit marginM;      // $defs/mask/properties/margin_m: 0 to 0.5
    Limit softM;        // $defs/soft_m: 0 to 0.5
    Limit realWorld;    // $defs/real_world: 0 to 1
    IntLimit steps;     // $defs/edges/properties/steps: 1 to 8
    IntLimit segments;  // $defs/segments: 3 to 256
};

struct RigLimitsResult {
    bool ok = false;
    RigLimits limits;
    std::string error;  // names the schema path that is missing or not a number
};

// Reads the limits from rig.schema.json text. Fails, naming the path, when one of them
// is missing (a schema change the panel must follow).
RigLimitsResult rigLimitsFromSchema(std::string_view schemaText);

// rigLimitsFromSchema(embeddedSchema("rig.json")).
RigLimitsResult embeddedRigLimits();

// launcher.json's rigMaskPanel section.
struct RigPanelConfig {
    std::int64_t writeIntervalMs = 0;  // at most one rig.json write per interval while a slider is dragged (and between retries)
    Range holeScalePercent;            // the uniform hole size factor, percent of the base size
    Range positionCm;                  // each of x, y, z
    Range pitchRollDeg;                // pitch and roll
    Range yawDeg;                      // yaw
    Range sizeCm;                      // box width, height, depth and cylinder length (base sizes)
    Range radiusCm;                    // cylinder radius, torus major and minor radius (base sizes)
    Range marginCm;                    // margin_m, shown in cm
};

struct RigPanelConfigResult {
    bool ok = false;
    bool sectionMissing = false;  // valid JSON without "rigMaskPanel" (ok false)
    RigPanelConfig config;
    std::string error;  // names the field, e.g. "rigMaskPanel.ranges.sizeCm.max (line 40 column 30): must be at most 500 (rig.schema.json)"
};

// Reads and checks the "rigMaskPanel" section of launcher.json text: every field
// required, no unknown fields, writeIntervalMs an integer from 10 to 2000, each range
// min < max and inside the schema's limit for its value (positionCm within
// positionM x 100, pitchRollDeg and yawDeg within rotationDeg, sizeCm and radiusCm
// min > 0 and max within sizeM x 100, marginCm within marginM x 100),
// holeScalePercent min > 0 and including 100, and sizeCm.max and radiusCm.max times
// holeScalePercent.max within sizeM's maximum (so the sliders alone can't pass the
// schema; a bigger size read from the file is clamped when written).
RigPanelConfigResult parseRigPanelConfig(std::string_view launcherJsonText, const RigLimits& limits);

struct RigPanelConfigLoad {
    bool ok = false;
    RigPanelConfig config;
    std::filesystem::path source;    // the file the section came from
    std::string error;               // why there is no config; names the file and the field
    std::vector<std::string> notes;  // e.g. a file skipped because it has no section
};

// Looks for launcher.json where srxr does (as testmask::loadPanelConfig): the person's
// copy in <dataRoot>\SimRacingXR\config, then <exeDir>\config. A file without a
// rigMaskPanel section is skipped with a note; a file that can't be read, is broken or
// whose section is broken is refused, naming the file and the field.
RigPanelConfigLoad loadRigPanelConfig(const std::filesystem::path& dataRoot, const std::filesystem::path& exeDir,
                                      const testmask::IsFileFn& isFile, const testmask::ReadTextFn& readText,
                                      const RigLimits& limits);

}  // namespace srxr::frontend::rigmask
