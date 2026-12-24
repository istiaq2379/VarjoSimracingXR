// TestMaskPanelConfig: the tunable values of the launcher's "Test mask (M3)" panel, from
// the "testMaskPanel" section of launcher.json (schemas/launcher.schema.json; milestone
// M3; SR-14). Owner: frontend-dev.
//
// Portable C++17 with no ImGui or platform headers. The slider ranges, the throttle
// interval and the defaults shown when test-mask.cfg lacks a key live in the file, not
// in the code (SR-14). The defaults must match the layer's (MaskSettings.cpp):
// centre 0, -0.35, -0.5 m; size 0.6, 0.35, 0.4 m; rotation 0, 0, 0; mode passthrough.
#pragma once

#include "TestMaskFile.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::frontend::testmask {

struct Range {
    float min = 0.0f;
    float max = 0.0f;
};

struct PanelConfig {
    std::int64_t writeIntervalMs = 0;  // at most one write per interval while a slider is dragged (and between retries)
    float maxBoxSizeM = 0.0f;          // the layer's limit on each box size (MaskSettings.h kMaxMaskBoxSizeM); written sizes are clamped to it
    BoxValues defaults;                // shown for keys test-mask.cfg lacks, and by "Reset to defaults"
    Range holeScalePercent;            // the uniform hole size factor, percent of the base size
    Range boxSizeCm;                   // each of width, height, depth (base size), centimetres
    Range boxCenterCm;                 // each of x, y, z, centimetres
    Range pitchRollDeg;                // pitch (tilt forward/back) and roll (tilt sideways), degrees
    Range yawDeg;                      // yaw (turn), degrees
};

struct PanelConfigResult {
    bool ok = false;
    bool sectionMissing = false;  // valid JSON without "testMaskPanel" (ok false)
    PanelConfig config;
    std::string error;  // names the field, e.g. "testMaskPanel.ranges.yawDeg.max (line 30 column 20): must be greater than min"
};

// Reads and checks the "testMaskPanel" section of launcher.json text, with the rules
// of schemas/launcher.schema.json: every field required, no unknown fields, each range
// min < max, writeIntervalMs an integer from 10 to 2000, maxBoxSizeM > 0,
// holeScalePercent.min and boxSizeCm.min > 0, defaults.boxSizeM > 0 and at most
// maxBoxSizeM, each default inside its slider range, and boxSizeCm.max x
// holeScalePercent.max at most maxBoxSizeM (so the sliders alone can't pass the
// layer's limit; a bigger size read from the file is clamped when written).
// The rest of the file (the game list) is srxr's and isn't checked here.
PanelConfigResult parsePanelConfig(std::string_view launcherJsonText);

struct PanelConfigLoad {
    bool ok = false;
    PanelConfig config;
    std::filesystem::path source;     // the file the section came from
    std::string error;                // why there is no config; names the file and the field
    std::vector<std::string> notes;   // e.g. a file skipped because it has no section
};

using IsFileFn = std::function<bool(const std::filesystem::path& file)>;
using ReadTextFn = std::function<std::optional<std::string>(const std::filesystem::path& file)>;  // nullopt: can't read

// Looks in srxr's places for launcher.json (gameListSearchPaths: the person's copy in
// <dataRoot>\SimRacingXR\config, then <exeDir>\config). A file that doesn't exist is
// skipped; so is one without a "testMaskPanel" section (with a note), so an older copy
// in the config folder doesn't hide the bundled default. A file that can't be read or
// is broken, or whose section is broken, is refused and not skipped (as srxr does), and
// the error names it.
PanelConfigLoad loadPanelConfig(const std::filesystem::path& dataRoot, const std::filesystem::path& exeDir, const IsFileFn& isFile,
                                const ReadTextFn& readText);

// The std::filesystem versions, for the launcher and the tests.
bool isFileStd(const std::filesystem::path& file);
std::optional<std::string> readTextFileStd(const std::filesystem::path& file);

}  // namespace srxr::frontend::testmask
