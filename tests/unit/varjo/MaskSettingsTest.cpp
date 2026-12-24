// UT-35 (proposed; not yet in the plan), part 1: MaskSettings, the bootstrap mask
// settings of build step 3 (src/varjo/FrameHook/MaskSettings.h, M3).
//
// Proposed row:
//   UT-35 | MaskSettings, MaskMath, MaskFormats (the portable parts of the M3 mask) |
//   Load the test-mask settings from defaults, a file and environment variables, with
//   bad lines and bad variables; project points inside and outside an eye's view with
//   the clip matrix; pick render target formats for typed, TYPELESS, sRGB and
//   alpha-less swapchains |
//   Documented defaults; later sources win; a bad file line refuses the whole file and
//   names the line and field; a variable with a bad value is refused alone, the rest
//   are checked together and an inconsistent set is refused as a whole; clip coordinates match
//   an independent projection for the same pose and fov; the documented format for
//   each case and 0 where alpha can't be written
//
// Neither UT-14 (a WARP draw) nor UT-15 (the frame passed through) covers these, so
// they get their own row. Written from MaskSettings.h and src/varjo/README.md ("Turning
// masking on", "Settings"), 9ce8187; environment set checked together and the
// pose_match_mm / pose_match_deg keys from e2f6f63. No file system: loadMaskSettings takes the text and
// an environment lookup. Live box (0e7fb01): live_reload_ms, the 5 m size limit,
// resolveMaskSettings, restartKeysChanged, snapshotMaskEnvironment, and
// MaskSettingsWatcher::poll through a fake file (FrameHookTestSupport.hpp) and a time
// given by the test: a changed file publishes the box, an unchanged stamp reads nothing,
// a file still being written waits, a bad file keeps the box and names line and field
// once, sizes above 5 m are refused, restart-only keys are logged once and ignored,
// variables win after each reload and are read once, a missing, empty or unopenable file
// keeps the box, and the box log is rate-limited with the settled value last.

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "FrameHookTestSupport.hpp"
#include "MaskSettings.h"
#include "MaskSettingsWatcher.h"

namespace
{
using srxr::BoxAnchor;
using srxr::LayerMode;
using srxr::MaskSettings;

srxr::EnvironmentLookup envFrom(std::map<std::string, std::string> vars)
{
    return [vars](const char* name) -> std::optional<std::string> {
        const auto it = vars.find(name);
        if (it == vars.end()) return std::nullopt;
        return it->second;
    };
}

srxr::EnvironmentLookup noEnv() { return envFrom({}); }

bool sameSettings(const MaskSettings& a, const MaskSettings& b)
{
    for (int i = 0; i < 3; ++i) {
        if (a.boxCenterM[i] != b.boxCenterM[i] || a.boxSizeM[i] != b.boxSizeM[i] || a.boxRotationDeg[i] != b.boxRotationDeg[i]) return false;
    }
    return a.mode == b.mode && a.anchor == b.anchor && a.forceAlphaOne == b.forceAlphaOne && a.nearM == b.nearM && a.farM == b.farM &&
           a.poseMatchMm == b.poseMatchMm && a.poseMatchDeg == b.poseMatchDeg;
}

bool anyLineContains(const std::vector<std::string>& lines, const std::string& text)
{
    for (const std::string& line : lines) {
        if (line.find(text) != std::string::npos) return true;
    }
    return false;
}

void expectDefaults(const MaskSettings& s)
{
    EXPECT_EQ(LayerMode::PassThrough, s.mode);
    EXPECT_EQ(BoxAnchor::ReferenceSpace, s.anchor);
    EXPECT_FLOAT_EQ(0.0f, s.boxCenterM[0]);
    EXPECT_FLOAT_EQ(-0.35f, s.boxCenterM[1]);
    EXPECT_FLOAT_EQ(-0.5f, s.boxCenterM[2]);
    EXPECT_FLOAT_EQ(0.6f, s.boxSizeM[0]);
    EXPECT_FLOAT_EQ(0.35f, s.boxSizeM[1]);
    EXPECT_FLOAT_EQ(0.4f, s.boxSizeM[2]);
    for (int i = 0; i < 3; ++i) EXPECT_FLOAT_EQ(0.0f, s.boxRotationDeg[i]);
    EXPECT_TRUE(s.forceAlphaOne);
    EXPECT_FLOAT_EQ(0.05f, s.nearM);
    EXPECT_FLOAT_EQ(100.0f, s.farM);
    EXPECT_FLOAT_EQ(1.0f, s.poseMatchMm);
    EXPECT_FLOAT_EQ(0.1f, s.poseMatchDeg);
}
}  // namespace

TEST(MaskSettingsLoad, UT35_DefaultsAreTheDocumentedOnes)
{
    expectDefaults(srxr::defaultMaskSettings());
    // No file and no variables: the defaults, masking off (mode passthrough).
    const srxr::MaskSettingsLoad load = srxr::loadMaskSettings(std::nullopt, "test-mask.cfg", noEnv());
    expectDefaults(load.settings);
    // The log lists the values in use.
    EXPECT_TRUE(anyLineContains(load.logLines, srxr::describeMaskSettings(load.settings)));
}

TEST(MaskSettingsLoad, UT35_NamesOfModesAndAnchors)
{
    EXPECT_STREQ("off", srxr::toString(LayerMode::Off));
    EXPECT_STREQ("passthrough", srxr::toString(LayerMode::PassThrough));
    EXPECT_STREQ("mask", srxr::toString(LayerMode::Mask));
    EXPECT_STREQ("reference_space", srxr::toString(BoxAnchor::ReferenceSpace));
    EXPECT_STREQ("first_head_pose", srxr::toString(BoxAnchor::FirstHeadPose));
    const std::string described = srxr::describeMaskSettings(srxr::defaultMaskSettings());
    EXPECT_NE(std::string::npos, described.find("mode=passthrough")) << described;
    EXPECT_NE(std::string::npos, described.find("box_anchor=reference_space")) << described;
}

TEST(MaskSettingsLoad, UT35_FileSetsEveryKey)
{
    // The README's example plus every other key, with comments, blank lines and spacing.
    const std::string text =
        "# SimRacingXR test mask (build step 3). '#' starts a comment.\n"
        "\n"
        "mode = mask\n"
        "box_anchor=first_head_pose   # trailing comment\n"
        "  box_center_m = 0.1, -0.2 ,-0.7\n"
        "box_size_m = 0.5,0.25,0.3\n"
        "box_rotation_deg = 10, -5, 2.5\n"
        "force_alpha_one = false\n"
        "near_m = 0.1\n"
        "far_m = 50\n"
        "pose_match_mm = 2.5\n"
        "pose_match_deg = 0.25\n";
    MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    ASSERT_TRUE(srxr::parseMaskSettingsText(text, s, error)) << error;
    EXPECT_EQ(LayerMode::Mask, s.mode);
    EXPECT_EQ(BoxAnchor::FirstHeadPose, s.anchor);
    EXPECT_FLOAT_EQ(0.1f, s.boxCenterM[0]);
    EXPECT_FLOAT_EQ(-0.2f, s.boxCenterM[1]);
    EXPECT_FLOAT_EQ(-0.7f, s.boxCenterM[2]);
    EXPECT_FLOAT_EQ(0.5f, s.boxSizeM[0]);
    EXPECT_FLOAT_EQ(0.25f, s.boxSizeM[1]);
    EXPECT_FLOAT_EQ(0.3f, s.boxSizeM[2]);
    EXPECT_FLOAT_EQ(10.0f, s.boxRotationDeg[0]);
    EXPECT_FLOAT_EQ(-5.0f, s.boxRotationDeg[1]);
    EXPECT_FLOAT_EQ(2.5f, s.boxRotationDeg[2]);
    EXPECT_FALSE(s.forceAlphaOne);
    EXPECT_FLOAT_EQ(0.1f, s.nearM);
    EXPECT_FLOAT_EQ(50.0f, s.farM);
    EXPECT_FLOAT_EQ(2.5f, s.poseMatchMm);
    EXPECT_FLOAT_EQ(0.25f, s.poseMatchDeg);

    // Through loadMaskSettings the same file wins over the defaults.
    const srxr::MaskSettingsLoad load = srxr::loadMaskSettings(text, "C:\\cfg\\test-mask.cfg", noEnv());
    EXPECT_TRUE(sameSettings(s, load.settings));
}

TEST(MaskSettingsLoad, UT35_WindowsLineEndingsAndOtherModes)
{
    // A file saved by Notepad on the rig: CRLF line endings.
    MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    ASSERT_TRUE(srxr::parseMaskSettingsText("mode = off\r\nforce_alpha_one = true\r\n", s, error)) << error;
    EXPECT_EQ(LayerMode::Off, s.mode);
    EXPECT_TRUE(s.forceAlphaOne);
    ASSERT_TRUE(srxr::parseMaskSettingsText("mode = passthrough\r\nbox_anchor = reference_space\r\n", s, error)) << error;
    EXPECT_EQ(LayerMode::PassThrough, s.mode);
    EXPECT_EQ(BoxAnchor::ReferenceSpace, s.anchor);
    // Empty text and comments only change nothing.
    const MaskSettings before = s;
    ASSERT_TRUE(srxr::parseMaskSettingsText("", s, error)) << error;
    ASSERT_TRUE(srxr::parseMaskSettingsText("# nothing\n\n   \n", s, error)) << error;
    EXPECT_TRUE(sameSettings(before, s));
}

TEST(MaskSettingsLoad, UT35_BadLineRefusesTheFileNamingLineAndField)
{
    struct Case {
        const char* bad;    // the line put on line 3
        const char* field;  // the field the error must name
    };
    const Case cases[] = {
        {"mode = maybe", "mode"},
        {"box_anchor = floor", "box_anchor"},
        {"box_center_m = 1, 2", "box_center_m"},
        {"box_center_m = 1, 2, 3, 4", "box_center_m"},
        {"box_center_m = 1, x, 3", "box_center_m"},
        {"box_size_m = 0.6, 0, 0.4", "box_size_m"},
        {"box_size_m = 0.6, -0.1, 0.4", "box_size_m"},
        {"box_size_m = nan, 0.3, 0.4", "box_size_m"},
        {"box_rotation_deg = inf, 0, 0", "box_rotation_deg"},
        {"force_alpha_one = yes", "force_alpha_one"},
        {"near_m = 0", "near_m"},
        {"near_m = -1", "near_m"},
        {"far_m = abc", "far_m"},
        {"box_centre_m = 0, 0, 0", "box_centre_m"},  // an unknown key, misspelt
        {"pose_match_mm = 0", "pose_match_mm"},
        {"pose_match_mm = -1", "pose_match_mm"},
        {"pose_match_deg = 0", "pose_match_deg"},
        {"pose_match_deg = nan", "pose_match_deg"},
        {"pose_match_deg = 0.1, 0.2", "pose_match_deg"},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.bad);
        const std::string text = std::string("mode = mask\n# comment\n") + c.bad + "\nforce_alpha_one = false\n";
        MaskSettings s = srxr::defaultMaskSettings();
        std::string error;
        EXPECT_FALSE(srxr::parseMaskSettingsText(text, s, error));
        EXPECT_NE(std::string::npos, error.find("line 3")) << error;
        EXPECT_NE(std::string::npos, error.find(c.field)) << error;
        // Refused as a whole: not even line 1 is applied.
        EXPECT_TRUE(sameSettings(srxr::defaultMaskSettings(), s));

        // loadMaskSettings uses the defaults (masking stays off) and logs the line and field.
        const srxr::MaskSettingsLoad load = srxr::loadMaskSettings(text, "test-mask.cfg", noEnv());
        expectDefaults(load.settings);
        EXPECT_TRUE(anyLineContains(load.logLines, "line 3"));
        EXPECT_TRUE(anyLineContains(load.logLines, c.field));
    }
}

TEST(MaskSettingsLoad, UT35_LineWithoutEqualsIsRefused)
{
    MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    EXPECT_FALSE(srxr::parseMaskSettingsText("mode = mask\nmask\n", s, error));
    EXPECT_NE(std::string::npos, error.find("line 2")) << error;
    EXPECT_TRUE(sameSettings(srxr::defaultMaskSettings(), s));
}

TEST(MaskSettingsLoad, UT35_NearMustBeBelowFar)
{
    MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    EXPECT_FALSE(srxr::parseMaskSettingsText("near_m = 2\nfar_m = 1\n", s, error));
    EXPECT_TRUE(error.find("near_m") != std::string::npos || error.find("far_m") != std::string::npos) << error;
    EXPECT_TRUE(sameSettings(srxr::defaultMaskSettings(), s));

    MaskSettings equal = srxr::defaultMaskSettings();
    equal.nearM = 1.0f;
    equal.farM = 1.0f;
    EXPECT_FALSE(srxr::checkMaskSettings(equal, error));
    EXPECT_TRUE(srxr::checkMaskSettings(srxr::defaultMaskSettings(), error)) << error;
}

TEST(MaskSettingsLoad, UT35_ApplyOneSettingLeavesSettingsAloneOnError)
{
    MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    EXPECT_TRUE(srxr::applyMaskSetting("mode", "mask", s, error)) << error;
    EXPECT_EQ(LayerMode::Mask, s.mode);
    const MaskSettings before = s;
    EXPECT_FALSE(srxr::applyMaskSetting("box_size_m", "1, 1", s, error));
    EXPECT_NE(std::string::npos, error.find("box_size_m")) << error;
    EXPECT_FALSE(srxr::applyMaskSetting("no_such_key", "1", s, error));
    EXPECT_NE(std::string::npos, error.find("no_such_key")) << error;
    EXPECT_TRUE(sameSettings(before, s));
}

TEST(MaskSettingsLoad, UT35_EnvironmentOverridesTheFile)
{
    const std::string file = "mode = passthrough\nbox_center_m = 1, 2, 3\nforce_alpha_one = false\n";
    const srxr::MaskSettingsLoad load = srxr::loadMaskSettings(file, "test-mask.cfg",
        envFrom({{"SRXR_MASK_MODE", "mask"}, {"SRXR_MASK_BOX_CENTER_M", "0,-0.35,-0.5"}, {"SRXR_MASK_BOX_ANCHOR", "first_head_pose"}}));
    EXPECT_EQ(LayerMode::Mask, load.settings.mode);  // the variable wins
    EXPECT_EQ(BoxAnchor::FirstHeadPose, load.settings.anchor);
    EXPECT_FLOAT_EQ(0.0f, load.settings.boxCenterM[0]);
    EXPECT_FLOAT_EQ(-0.35f, load.settings.boxCenterM[1]);
    EXPECT_FLOAT_EQ(-0.5f, load.settings.boxCenterM[2]);
    EXPECT_FALSE(load.settings.forceAlphaOne);  // from the file, no variable
    EXPECT_TRUE(anyLineContains(load.logLines, srxr::describeMaskSettings(load.settings)));

    // Variables also apply with no file, and over a refused file.
    const srxr::MaskSettingsLoad noFile = srxr::loadMaskSettings(std::nullopt, "test-mask.cfg", envFrom({{"SRXR_MASK_MODE", "mask"}}));
    EXPECT_EQ(LayerMode::Mask, noFile.settings.mode);
    const srxr::MaskSettingsLoad badFile =
        srxr::loadMaskSettings(std::string("box_size_m = 1\n"), "test-mask.cfg", envFrom({{"SRXR_MASK_MODE", "mask"}}));
    EXPECT_EQ(LayerMode::Mask, badFile.settings.mode);
    EXPECT_FLOAT_EQ(0.6f, badFile.settings.boxSizeM[0]);
}

TEST(MaskSettingsLoad, UT35_BadVariableIsRefusedOnItsOwn)
{
    const srxr::MaskSettingsLoad load = srxr::loadMaskSettings(std::string("box_size_m = 0.5, 0.5, 0.5\n"), "test-mask.cfg",
        envFrom({{"SRXR_MASK_MODE", "mask"}, {"SRXR_MASK_BOX_CENTER_M", "zero"}, {"SRXR_MASK_FORCE_ALPHA_ONE", "false"}}));
    EXPECT_EQ(LayerMode::Mask, load.settings.mode);
    EXPECT_FALSE(load.settings.forceAlphaOne);
    EXPECT_FLOAT_EQ(-0.35f, load.settings.boxCenterM[1]);  // the bad variable is ignored, the default stands
    EXPECT_FLOAT_EQ(0.5f, load.settings.boxSizeM[0]);      // the file is still used
    EXPECT_TRUE(anyLineContains(load.logLines, "SRXR_MASK_BOX_CENTER_M"));
}

TEST(MaskSettingsLoad, UT35_EnvironmentPairIsCheckedTogether)
{
    // near_m 200 is past the default far_m 100 on its own, but the variables are applied
    // together and checked once: with far_m 300 the pair is accepted.
    const srxr::MaskSettingsLoad load = srxr::loadMaskSettings(std::nullopt, "test-mask.cfg",
        envFrom({{"SRXR_MASK_NEAR_M", "200"}, {"SRXR_MASK_FAR_M", "300"}, {"SRXR_MASK_MODE", "mask"}}));
    EXPECT_FLOAT_EQ(200.0f, load.settings.nearM);
    EXPECT_FLOAT_EQ(300.0f, load.settings.farM);
    EXPECT_EQ(LayerMode::Mask, load.settings.mode);
    EXPECT_TRUE(anyLineContains(load.logLines, srxr::describeMaskSettings(load.settings)));

    // The same over a file that sets far_m 50.
    const srxr::MaskSettingsLoad overFile = srxr::loadMaskSettings(std::string("far_m = 50\n"), "test-mask.cfg",
        envFrom({{"SRXR_MASK_NEAR_M", "200"}, {"SRXR_MASK_FAR_M", "300"}}));
    EXPECT_FLOAT_EQ(200.0f, overFile.settings.nearM);
    EXPECT_FLOAT_EQ(300.0f, overFile.settings.farM);
}

TEST(MaskSettingsLoad, UT35_InconsistentEnvironmentSetIsRefusedAsAWhole)
{
    // Each value is fine alone; together near_m >= far_m. Every variable is refused (mode
    // and the box too), the file's values stand, and the log names the field.
    const std::string file = "box_size_m = 0.5, 0.5, 0.5\n";
    for (const auto& pair : {std::make_pair("5", "1"), std::make_pair("300", "200"), std::make_pair("2", "2")}) {
        SCOPED_TRACE(testing::Message() << "near " << pair.first << " far " << pair.second);
        const srxr::MaskSettingsLoad load = srxr::loadMaskSettings(file, "test-mask.cfg",
            envFrom({{"SRXR_MASK_NEAR_M", pair.first}, {"SRXR_MASK_FAR_M", pair.second}, {"SRXR_MASK_MODE", "mask"},
                {"SRXR_MASK_BOX_CENTER_M", "1, 2, 3"}}));
        EXPECT_EQ(LayerMode::PassThrough, load.settings.mode);
        EXPECT_FLOAT_EQ(0.05f, load.settings.nearM);
        EXPECT_FLOAT_EQ(100.0f, load.settings.farM);
        EXPECT_FLOAT_EQ(-0.35f, load.settings.boxCenterM[1]);
        EXPECT_FLOAT_EQ(0.5f, load.settings.boxSizeM[0]);  // the file still applies
        EXPECT_TRUE(anyLineContains(load.logLines, "far_m") || anyLineContains(load.logLines, "near_m"));
        EXPECT_TRUE(anyLineContains(load.logLines, srxr::describeMaskSettings(load.settings)));
    }
}

TEST(MaskSettingsLoad, UT35_PoseMatchKeysFromFileAndEnvironment)
{
    MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    EXPECT_TRUE(srxr::applyMaskSetting("pose_match_mm", "3", s, error)) << error;
    EXPECT_TRUE(srxr::applyMaskSetting("pose_match_deg", "0.5", s, error)) << error;
    EXPECT_FLOAT_EQ(3.0f, s.poseMatchMm);
    EXPECT_FLOAT_EQ(0.5f, s.poseMatchDeg);
    const std::string described = srxr::describeMaskSettings(s);
    EXPECT_NE(std::string::npos, described.find("pose_match_mm")) << described;
    EXPECT_NE(std::string::npos, described.find("pose_match_deg")) << described;

    const srxr::MaskSettingsLoad load = srxr::loadMaskSettings(std::string("pose_match_mm = 2\n"), "test-mask.cfg",
        envFrom({{"SRXR_MASK_POSE_MATCH_MM", "4"}, {"SRXR_MASK_POSE_MATCH_DEG", "0.2"}}));
    EXPECT_FLOAT_EQ(4.0f, load.settings.poseMatchMm);
    EXPECT_FLOAT_EQ(0.2f, load.settings.poseMatchDeg);

    // A bad pose variable is refused on its own and named.
    const srxr::MaskSettingsLoad bad = srxr::loadMaskSettings(std::nullopt, "test-mask.cfg",
        envFrom({{"SRXR_MASK_POSE_MATCH_DEG", "0"}, {"SRXR_MASK_MODE", "mask"}}));
    EXPECT_FLOAT_EQ(0.1f, bad.settings.poseMatchDeg);
    EXPECT_EQ(LayerMode::Mask, bad.settings.mode);
    EXPECT_TRUE(anyLineContains(bad.logLines, "SRXR_MASK_POSE_MATCH_DEG"));
}

// --- UT-35, the live box (0e7fb01): live_reload_ms, the 5 m size limit, resolveMaskSettings,
// restartKeysChanged and snapshotMaskEnvironment (MaskSettings.h). Written from the header
// and src/varjo/README.md ("Live box").

TEST(MaskSettingsLoad, UT35_LiveReloadMsDefaultRangeAndWholeNumbers)
{
    EXPECT_EQ(250u, srxr::defaultMaskSettings().liveReloadMs);
    EXPECT_EQ(10000u, srxr::kMaxLiveReloadMs);
    for (const auto& ok : {std::make_pair("0", 0u), std::make_pair("1", 1u), std::make_pair("100", 100u), std::make_pair("10000", 10000u)}) {
        MaskSettings s = srxr::defaultMaskSettings();
        std::string error;
        EXPECT_TRUE(srxr::applyMaskSetting("live_reload_ms", ok.first, s, error)) << ok.first << ": " << error;
        EXPECT_EQ(ok.second, s.liveReloadMs) << ok.first;
    }
    for (const char* bad : {"10001", "-1", "1.5", "abc", "", "250 ms", "nan", "99999999999"}) {
        MaskSettings s = srxr::defaultMaskSettings();
        std::string error;
        EXPECT_FALSE(srxr::applyMaskSetting("live_reload_ms", bad, s, error)) << "'" << bad << "'";
        EXPECT_NE(std::string::npos, error.find("live_reload_ms")) << error;
        EXPECT_EQ(250u, s.liveReloadMs) << "'" << bad << "'";
    }
    // In a file: a bad value refuses the file naming the line and the field.
    MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    EXPECT_FALSE(srxr::parseMaskSettingsText("mode = mask\nlive_reload_ms = 20000\n", s, error));
    EXPECT_NE(std::string::npos, error.find("line 2")) << error;
    EXPECT_NE(std::string::npos, error.find("live_reload_ms")) << error;
    EXPECT_EQ(LayerMode::PassThrough, s.mode);
    // From a variable, and a bad variable refused on its own.
    EXPECT_EQ(40u, srxr::loadMaskSettings(std::nullopt, "test-mask.cfg", envFrom({{"SRXR_MASK_LIVE_RELOAD_MS", "40"}})).settings.liveReloadMs);
    const srxr::MaskSettingsLoad bad = srxr::loadMaskSettings(std::string("live_reload_ms = 60\n"), "test-mask.cfg",
        envFrom({{"SRXR_MASK_LIVE_RELOAD_MS", "-5"}, {"SRXR_MASK_MODE", "mask"}}));
    EXPECT_EQ(60u, bad.settings.liveReloadMs);
    EXPECT_EQ(LayerMode::Mask, bad.settings.mode);
    EXPECT_TRUE(anyLineContains(bad.logLines, "SRXR_MASK_LIVE_RELOAD_MS"));
}

TEST(MaskSettingsLoad, UT35_BoxSizeAboveZeroAndAtMost5m)
{
    EXPECT_FLOAT_EQ(5.0f, srxr::kMaxMaskBoxSizeM);
    {
        MaskSettings s = srxr::defaultMaskSettings();
        std::string error;
        EXPECT_TRUE(srxr::applyMaskSetting("box_size_m", "5, 5, 5", s, error)) << error;
        EXPECT_FLOAT_EQ(5.0f, s.boxSizeM[2]);
    }
    for (const char* bad : {"5.01, 1, 1", "1, 6, 1", "1, 1, 100", "0, 1, 1", "1, -1, 1", "nan, 1, 1", "inf, 1, 1", "1, 1"}) {
        MaskSettings s = srxr::defaultMaskSettings();
        std::string error;
        EXPECT_FALSE(srxr::applyMaskSetting("box_size_m", bad, s, error)) << bad;
        EXPECT_NE(std::string::npos, error.find("box_size_m")) << error;
        EXPECT_FLOAT_EQ(0.6f, s.boxSizeM[0]) << bad;
    }
    MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    EXPECT_FALSE(srxr::parseMaskSettingsText("mode = mask\n# big\nbox_size_m = 5.5, 0.3, 0.3\n", s, error));
    EXPECT_NE(std::string::npos, error.find("line 3")) << error;
    EXPECT_NE(std::string::npos, error.find("box_size_m")) << error;
    const srxr::MaskSettingsLoad env = srxr::loadMaskSettings(std::nullopt, "test-mask.cfg",
        envFrom({{"SRXR_MASK_BOX_SIZE_M", "5.5, 1, 1"}, {"SRXR_MASK_MODE", "mask"}}));
    EXPECT_FLOAT_EQ(0.6f, env.settings.boxSizeM[0]);
    EXPECT_EQ(LayerMode::Mask, env.settings.mode);
    EXPECT_TRUE(anyLineContains(env.logLines, "SRXR_MASK_BOX_SIZE_M"));
}

TEST(MaskSettingsLoad, UT35_RotationTakesAnyFiniteValue)
{
    MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    EXPECT_TRUE(srxr::applyMaskSetting("box_rotation_deg", "720, -400, 90", s, error)) << error;
    EXPECT_FLOAT_EQ(720.0f, s.boxRotationDeg[0]);
    EXPECT_FLOAT_EQ(-400.0f, s.boxRotationDeg[1]);
    for (const char* bad : {"nan, 0, 0", "0, inf, 0", "0, 0", "a, b, c"}) {
        EXPECT_FALSE(srxr::applyMaskSetting("box_rotation_deg", bad, s, error)) << bad;
        EXPECT_NE(std::string::npos, error.find("box_rotation_deg")) << error;
    }
}

TEST(MaskSettingsResolve, UT35_DefaultsThenFileThenEnvironment)
{
    const srxr::MaskEnvironment env = srxr::snapshotMaskEnvironment(envFrom({{"SRXR_MASK_BOX_SIZE_M", "0.2, 0.2, 0.2"}}));
    MaskSettings s;
    std::string error;
    ASSERT_TRUE(srxr::resolveMaskSettings("box_size_m = 0.9, 0.4, 0.4\nbox_rotation_deg = 0, 20, 0\n", env, s, error)) << error;
    EXPECT_FLOAT_EQ(0.2f, s.boxSizeM[0]);          // the variable wins
    EXPECT_FLOAT_EQ(20.0f, s.boxRotationDeg[1]);   // from the file
    EXPECT_FLOAT_EQ(-0.35f, s.boxCenterM[1]);      // the default
    EXPECT_EQ(LayerMode::PassThrough, s.mode);
    EXPECT_EQ(250u, s.liveReloadMs);

    // Empty text: the defaults and the variables.
    ASSERT_TRUE(srxr::resolveMaskSettings("", env, s, error)) << error;
    EXPECT_FLOAT_EQ(0.2f, s.boxSizeM[1]);
    EXPECT_FLOAT_EQ(0.0f, s.boxRotationDeg[1]);

    // A bad file: false naming line and field, settings untouched.
    MaskSettings before = srxr::defaultMaskSettings();
    before.boxSizeM[0] = 1.25f;
    MaskSettings bad = before;
    EXPECT_FALSE(srxr::resolveMaskSettings("box_center_m = 0, 0, 0\nbox_size_m = 0, 1, 1\n", env, bad, error));
    EXPECT_NE(std::string::npos, error.find("line 2")) << error;
    EXPECT_NE(std::string::npos, error.find("box_size_m")) << error;
    EXPECT_TRUE(sameSettings(before, bad));
}

TEST(MaskSettingsResolve, UT35_BadAndInconsistentVariablesAsAtInstanceCreation)
{
    // A bad variable is refused on its own.
    const srxr::MaskEnvironment one =
        srxr::snapshotMaskEnvironment(envFrom({{"SRXR_MASK_BOX_SIZE_M", "zero"}, {"SRXR_MASK_BOX_ROTATION_DEG", "0, 10, 0"}}));
    MaskSettings s;
    std::string error;
    ASSERT_TRUE(srxr::resolveMaskSettings("box_size_m = 0.9, 0.4, 0.4\n", one, s, error)) << error;
    EXPECT_FLOAT_EQ(0.9f, s.boxSizeM[0]);
    EXPECT_FLOAT_EQ(10.0f, s.boxRotationDeg[1]);
    // An inconsistent set is ignored as a whole.
    const srxr::MaskEnvironment set = srxr::snapshotMaskEnvironment(
        envFrom({{"SRXR_MASK_NEAR_M", "5"}, {"SRXR_MASK_FAR_M", "1"}, {"SRXR_MASK_BOX_SIZE_M", "0.1, 0.1, 0.1"}}));
    ASSERT_TRUE(srxr::resolveMaskSettings("box_size_m = 0.9, 0.4, 0.4\n", set, s, error)) << error;
    EXPECT_FLOAT_EQ(0.9f, s.boxSizeM[0]);
    EXPECT_FLOAT_EQ(0.05f, s.nearM);
    EXPECT_FLOAT_EQ(100.0f, s.farM);
}

TEST(MaskSettingsResolve, UT35_SnapshotHoldsTheSetVariables)
{
    const srxr::MaskEnvironment env = srxr::snapshotMaskEnvironment(
        envFrom({{"SRXR_MASK_BOX_SIZE_M", "0.2, 0.2, 0.2"}, {"SRXR_MASK_MODE", "mask"}, {"SRXR_OTHER", "x"}, {"PATH", "/bin"}}));
    ASSERT_EQ(2u, env.size());
    bool size = false, mode = false;
    for (const srxr::MaskEnvironmentValue& v : env) {
        if (v.key == "box_size_m") {
            size = true;
            EXPECT_EQ("SRXR_MASK_BOX_SIZE_M", v.name);
            EXPECT_EQ("0.2, 0.2, 0.2", v.value);
        }
        if (v.key == "mode") {
            mode = true;
            EXPECT_EQ("SRXR_MASK_MODE", v.name);
            EXPECT_EQ("mask", v.value);
        }
    }
    EXPECT_TRUE(size);
    EXPECT_TRUE(mode);
    EXPECT_TRUE(srxr::snapshotMaskEnvironment(noEnv()).empty());
}

TEST(MaskSettingsResolve, UT35_RestartKeysChangedNamesOnlyTheRestartKeys)
{
    const MaskSettings a = srxr::defaultMaskSettings();
    MaskSettings live = a;
    live.boxCenterM[0] = 1.0f;
    live.boxSizeM[1] = 2.0f;
    live.boxRotationDeg[2] = 30.0f;
    EXPECT_EQ("", srxr::restartKeysChanged(a, a));
    EXPECT_EQ("", srxr::restartKeysChanged(a, live));  // the live keys are not compared

    struct Case {
        const char* key;
        void (*change)(MaskSettings&);
    };
    const Case cases[] = {
        {"mode", [](MaskSettings& s) { s.mode = LayerMode::Mask; }},
        {"box_anchor", [](MaskSettings& s) { s.anchor = BoxAnchor::FirstHeadPose; }},
        {"force_alpha_one", [](MaskSettings& s) { s.forceAlphaOne = false; }},
        {"near_m", [](MaskSettings& s) { s.nearM = 0.1f; }},
        {"far_m", [](MaskSettings& s) { s.farM = 50.0f; }},
        {"pose_match_mm", [](MaskSettings& s) { s.poseMatchMm = 2.0f; }},
        {"pose_match_deg", [](MaskSettings& s) { s.poseMatchDeg = 0.5f; }},
        {"live_reload_ms", [](MaskSettings& s) { s.liveReloadMs = 100; }},
    };
    for (const Case& c : cases) {
        MaskSettings b = live;
        c.change(b);
        const std::string keys = srxr::restartKeysChanged(a, b);
        EXPECT_NE(std::string::npos, keys.find(c.key)) << c.key << ": " << keys;
        EXPECT_EQ(std::string::npos, keys.find("box_size_m")) << keys;
    }
    MaskSettings two = a;
    two.mode = LayerMode::Mask;
    two.nearM = 0.1f;
    const std::string keys = srxr::restartKeysChanged(a, two);
    EXPECT_NE(std::string::npos, keys.find("mode")) << keys;
    EXPECT_NE(std::string::npos, keys.find("near_m")) << keys;
    EXPECT_NE(std::string::npos, keys.find(", ")) << keys;
}

// --- UT-35, MaskSettingsWatcher (0e7fb01) ------------------------------------------

namespace
{
constexpr int64_t kNsPerMs = 1'000'000;

MaskSettings maskStart()
{
    MaskSettings s = srxr::defaultMaskSettings();
    s.mode = LayerMode::Mask;
    return s;
}

size_t countContaining(const std::vector<std::string>& lines, const std::string& text)
{
    size_t n = 0;
    for (const std::string& line : lines) n += line.find(text) != std::string::npos ? 1 : 0;
    return n;
}

const char* const kBoxLine = "Mask box now";

struct WatchRig {
    std::shared_ptr<srxr_test::FakeMaskFile> file = std::make_shared<srxr_test::FakeMaskFile>();
    srxr::LiveMaskBox box;
    MaskSettings start = maskStart();
    std::unique_ptr<srxr::MaskSettingsWatcher> watcher;
    std::vector<std::string> lines;
    int64_t now = 10'000 * kNsPerMs;

    void make(int64_t logIntervalNs = 0)
    {
        watcher = std::make_unique<srxr::MaskSettingsWatcher>(srxr_test::fakeMaskSettingsFile(file), start, box, logIntervalNs);
    }
    void poll(int64_t afterMs = 10)
    {
        now += afterMs * kNsPerMs;
        watcher->poll(now, lines);
    }
    srxr::MaskBoxValues read()
    {
        srxr::MaskBoxValues v;
        EXPECT_TRUE(box.tryRead(v));
        return v;
    }
};

void expectBox(const srxr::MaskBoxValues& v, const float (&c)[3], const float (&s)[3], const float (&r)[3])
{
    for (int i = 0; i < 3; ++i) {
        EXPECT_FLOAT_EQ(c[i], v.centerM[i]) << "centre " << i;
        EXPECT_FLOAT_EQ(s[i], v.sizeM[i]) << "size " << i;
        EXPECT_FLOAT_EQ(r[i], v.rotationDeg[i]) << "rotation " << i;
    }
}

}  // namespace

TEST(MaskSettingsWatch, UT35_ChangedFileIsPublishedWithTheBoxAndItsMatrix)
{
    WatchRig w;
    w.make();
    const uint32_t before = w.box.publishes();
    w.file->write("mode = mask\nbox_center_m = 0.1, -0.3, -0.6\nbox_size_m = 0.8, 0.5, 0.3\nbox_rotation_deg = 30, 15, -10\n", 1);
    w.poll();
    EXPECT_EQ(before + 1, w.box.publishes());
    EXPECT_EQ(1u, w.watcher->appliedChanges());
    EXPECT_EQ(1u, w.watcher->checks());
    const srxr::MaskBoxValues v = w.read();
    const float c[3] = {0.1f, -0.3f, -0.6f}, sz[3] = {0.8f, 0.5f, 0.3f}, r[3] = {30.0f, 15.0f, -10.0f};
    expectBox(v, c, sz, r);
    // The matrix is maskBoxValues(live, start)'s (its geometry is checked in MaskMathFormatsTest.cpp).
    MaskSettings live = w.start;
    for (int i = 0; i < 3; ++i) {
        live.boxCenterM[i] = c[i];
        live.boxSizeM[i] = sz[i];
        live.boxRotationDeg[i] = r[i];
    }
    const srxr::MaskBoxValues expected = srxr::maskBoxValues(live, w.start);
    for (int k = 0; k < 16; ++k) EXPECT_NEAR(expected.liveFromStart[k], v.liveFromStart[k], 1e-6f) << k;
}

TEST(MaskSettingsWatch, UT35_UnchangedStampIsNotReadAgainAndUnchangedValuesPublishNothing)
{
    WatchRig w;
    w.make();
    w.file->write("box_size_m = 0.9, 0.4, 0.4\n", 1);
    w.poll();
    const uint32_t publishes = w.box.publishes();
    const int reads = w.file->reads();
    // Different text with the same stamp (time and size): no read, no publish.
    w.file->write("box_size_m = 0.7, 0.4, 0.4\n", 1);
    for (int i = 0; i < 3; ++i) w.poll();
    EXPECT_EQ(reads, w.file->reads());
    EXPECT_EQ(publishes, w.box.publishes());
    EXPECT_FLOAT_EQ(0.9f, w.read().sizeM[0]);
    EXPECT_EQ(4u, w.watcher->checks());
    // A new stamp with the same box values (a comment added): read, nothing published.
    w.file->write("# a comment\nbox_size_m = 0.90, 0.4, 0.4\n", 2);
    w.poll();
    EXPECT_EQ(reads + 1, w.file->reads());
    EXPECT_EQ(publishes, w.box.publishes());
    EXPECT_EQ(1u, w.watcher->appliedChanges());
}

TEST(MaskSettingsWatch, UT35_FileChangingWhileReadIsLeftForTheNextCheck)
{
    WatchRig w;
    w.make();
    const uint32_t before = w.box.publishes();
    w.file->write("box_size_m = 0.9, 0.4, 0.4\n", 2);
    {
        std::lock_guard<std::mutex> lock(w.file->mutex);
        w.file->statQueue = {srxr::MaskFileStamp{1, 27}, srxr::MaskFileStamp{2, 27}};  // stat before and after the read differ
    }
    w.poll();
    EXPECT_EQ(before, w.box.publishes());
    w.poll();  // steady now
    EXPECT_EQ(before + 1, w.box.publishes());
    EXPECT_FLOAT_EQ(0.9f, w.read().sizeM[0]);
}

TEST(MaskSettingsWatch, UT35_BadFileKeepsTheLastGoodBoxAndNamesLineAndFieldOnce)
{
    WatchRig w;
    w.make();
    w.file->write("box_size_m = 0.9, 0.4, 0.4\n", 1);
    w.poll();
    const uint32_t good = w.box.publishes();
    w.lines.clear();

    w.file->write("mode = mask\nbox_size_m = 0, 1, 1\n", 2);
    w.poll();
    EXPECT_EQ(good, w.box.publishes());
    EXPECT_FLOAT_EQ(0.9f, w.read().sizeM[0]);
    ASSERT_EQ(1u, countContaining(w.lines, "box_size_m")) << testing::PrintToString(w.lines);
    EXPECT_EQ(1u, countContaining(w.lines, "line 2")) << testing::PrintToString(w.lines);
    w.poll();
    w.poll();
    EXPECT_EQ(1u, countContaining(w.lines, "line 2")) << "the same file is not reported again";

    // A different error is a new line, naming its own line and field.
    w.file->write("box_rotation_deg = x, 0, 0\n", 3);
    w.poll();
    EXPECT_EQ(1u, countContaining(w.lines, "box_rotation_deg")) << testing::PrintToString(w.lines);
    EXPECT_EQ(1u, countContaining(w.lines, "line 1")) << testing::PrintToString(w.lines);
    // The same error again (a new stamp): one line per distinct refusal.
    w.file->write("box_rotation_deg = x, 0, 0 \n", 4);
    w.poll();
    EXPECT_EQ(1u, countContaining(w.lines, "box_rotation_deg")) << testing::PrintToString(w.lines);
    EXPECT_FLOAT_EQ(0.9f, w.read().sizeM[0]);

    // Fixed: the new box applies.
    w.file->write("box_size_m = 0.5, 0.4, 0.4\n", 5);
    w.poll();
    EXPECT_EQ(good + 1, w.box.publishes());
    EXPECT_FLOAT_EQ(0.5f, w.read().sizeM[0]);
}

TEST(MaskSettingsWatch, UT35_SizeAbove5mIsRefusedAnd5mIsAccepted)
{
    WatchRig w;
    w.make();
    const uint32_t before = w.box.publishes();
    w.file->write("box_size_m = 5.5, 0.3, 0.3\n", 1);
    w.poll();
    EXPECT_EQ(before, w.box.publishes());
    EXPECT_EQ(1u, countContaining(w.lines, "box_size_m")) << testing::PrintToString(w.lines);
    w.file->write("box_size_m = 5, 0.3, 0.3\n", 2);
    w.poll();
    EXPECT_EQ(before + 1, w.box.publishes());
    EXPECT_FLOAT_EQ(5.0f, w.read().sizeM[0]);
}

TEST(MaskSettingsWatch, UT35_RestartKeyChangeIsLoggedOnceAndTheBoxStillApplies)
{
    WatchRig w;
    w.make();
    w.file->write("mode = passthrough\nnear_m = 0.1\nbox_size_m = 0.9, 0.4, 0.4\n", 1);
    w.poll();
    EXPECT_FLOAT_EQ(0.9f, w.read().sizeM[0]);  // the box keys of the same file apply
    ASSERT_EQ(1u, countContaining(w.lines, "restart")) << testing::PrintToString(w.lines);
    std::string restartLine;
    for (const std::string& l : w.lines) {
        if (l.find("restart") != std::string::npos) restartLine = l;
    }
    EXPECT_NE(std::string::npos, restartLine.find("mode")) << restartLine;
    EXPECT_NE(std::string::npos, restartLine.find("near_m")) << restartLine;
    EXPECT_EQ(std::string::npos, restartLine.find("box_size_m")) << restartLine;

    // The same restart keys with a new box: applied, not reported again.
    w.file->write("mode = passthrough\nnear_m = 0.1\nbox_size_m = 0.8, 0.4, 0.4\n", 2);
    w.poll();
    EXPECT_FLOAT_EQ(0.8f, w.read().sizeM[0]);
    EXPECT_EQ(1u, countContaining(w.lines, "restart")) << testing::PrintToString(w.lines);
    // A different set of restart keys is reported.
    w.file->write("mode = passthrough\nnear_m = 0.1\nfar_m = 50\nbox_size_m = 0.8, 0.4, 0.4\n", 3);
    w.poll();
    EXPECT_EQ(2u, countContaining(w.lines, "restart")) << testing::PrintToString(w.lines);
}

TEST(MaskSettingsWatch, UT35_EnvironmentWinsAfterEachReloadAndIsReadOnce)
{
    WatchRig w;
    w.file->env = {{"SRXR_MASK_BOX_SIZE_M", "0.2, 0.2, 0.2"}};
    for (int i = 0; i < 3; ++i) w.start.boxSizeM[i] = 0.2f;  // what instance creation got with the variable
    w.make();
    const int envCalls = w.file->envCalls;
    w.file->write("box_size_m = 0.9, 0.4, 0.4\nbox_rotation_deg = 0, 20, 0\n", 1);
    w.poll();
    srxr::MaskBoxValues v = w.read();
    EXPECT_FLOAT_EQ(0.2f, v.sizeM[0]);
    EXPECT_FLOAT_EQ(20.0f, v.rotationDeg[1]);
    // The variable changes after the watcher was made: not seen.
    {
        std::lock_guard<std::mutex> lock(w.file->mutex);
        w.file->env = {{"SRXR_MASK_BOX_SIZE_M", "0.3, 0.3, 0.3"}};
    }
    w.file->write("box_size_m = 0.9, 0.4, 0.4\nbox_rotation_deg = 0, 25, 0\n", 2);
    w.poll();
    v = w.read();
    EXPECT_FLOAT_EQ(0.2f, v.sizeM[0]);
    EXPECT_FLOAT_EQ(25.0f, v.rotationDeg[1]);
    EXPECT_EQ(envCalls, w.file->envCalls) << "the environment is read once, when the watcher is made";
}

TEST(MaskSettingsWatch, UT35_MissingEmptyOrUnopenableFileKeepsTheBox)
{
    WatchRig w;
    w.make();
    // No file at all from the start: nothing published, polls go on.
    w.poll();
    w.poll();
    const uint32_t none = w.box.publishes();
    w.file->write("box_size_m = 0.9, 0.4, 0.4\n", 1);
    w.poll();
    ASSERT_EQ(none + 1, w.box.publishes());
    const size_t linesBefore = w.lines.size();

    w.file->remove();
    for (int i = 0; i < 5; ++i) w.poll();
    EXPECT_EQ(none + 1, w.box.publishes());
    EXPECT_FLOAT_EQ(0.9f, w.read().sizeM[0]);
    EXPECT_LE(w.lines.size(), linesBefore + 1) << "a missing file is reported at most once";

    w.file->write("", 2);  // truncated by a writer that hasn't written yet
    for (int i = 0; i < 3; ++i) w.poll();
    EXPECT_EQ(none + 1, w.box.publishes());
    EXPECT_FLOAT_EQ(0.9f, w.read().sizeM[0]);

    // Can't be opened now: kept, and read again at the next check.
    w.file->write("box_size_m = 0.7, 0.4, 0.4\n", 3);
    {
        std::lock_guard<std::mutex> lock(w.file->mutex);
        w.file->failReads = 1;
    }
    w.poll();
    EXPECT_EQ(none + 1, w.box.publishes());
    EXPECT_FLOAT_EQ(0.9f, w.read().sizeM[0]);
    w.poll();
    EXPECT_EQ(none + 2, w.box.publishes());
    EXPECT_FLOAT_EQ(0.7f, w.read().sizeM[0]);
}

TEST(MaskSettingsWatch, UT35_BoxLogIsRateLimitedAndTheSettledValueComesLast)
{
    WatchRig w;
    w.make(1000 * kNsPerMs);
    const char* sizes[] = {"0.810", "0.820", "0.830", "0.910"};
    w.file->write("box_size_m = 0.81, 0.4, 0.4\n", 1);
    w.poll(0);
    EXPECT_EQ(1u, countContaining(w.lines, kBoxLine)) << testing::PrintToString(w.lines);
    EXPECT_EQ(1u, countContaining(w.lines, sizes[0])) << testing::PrintToString(w.lines);
    w.file->write("box_size_m = 0.82, 0.4, 0.4\n", 2);
    w.poll(100);
    w.file->write("box_size_m = 0.83, 0.4, 0.4\n", 3);
    w.poll(100);
    w.file->write("box_size_m = 0.91, 0.4, 0.4\n", 4);
    w.poll(100);  // t0 + 300 ms
    EXPECT_EQ(1u, countContaining(w.lines, kBoxLine)) << testing::PrintToString(w.lines);
    EXPECT_FLOAT_EQ(0.91f, w.read().sizeM[0]);  // the box itself follows at once
    w.poll(500);  // t0 + 800 ms: steady for 500 ms only
    EXPECT_EQ(1u, countContaining(w.lines, kBoxLine)) << testing::PrintToString(w.lines);
    w.poll(550);  // t0 + 1350 ms: steady for 1050 ms
    ASSERT_EQ(2u, countContaining(w.lines, kBoxLine)) << testing::PrintToString(w.lines);
    std::string last;
    for (const std::string& l : w.lines) {
        if (l.find(kBoxLine) != std::string::npos) last = l;
    }
    EXPECT_NE(std::string::npos, last.find(sizes[3])) << last;
    for (int i = 0; i < 5; ++i) w.poll(1000);
    EXPECT_EQ(2u, countContaining(w.lines, kBoxLine)) << "nothing more once logged";
    EXPECT_EQ(4u, w.watcher->appliedChanges());
}

TEST(MaskSettingsWatch, UT35_ZeroLogIntervalLogsEveryChange)
{
    WatchRig w;
    w.make(0);
    for (int i = 0; i < 3; ++i) {
        w.file->write("box_rotation_deg = 0, " + std::to_string(10 * (i + 1)) + ", 0\n", i + 1);
        w.poll(1);
    }
    EXPECT_EQ(3u, countContaining(w.lines, kBoxLine)) << testing::PrintToString(w.lines);
    EXPECT_EQ(1u, countContaining(w.lines, "pitch 30.0")) << testing::PrintToString(w.lines);
}

TEST(MaskSettingsWatch, UT35_ThreadPicksUpAChangeAndStopsCleanly)
{
    WatchRig w;
    w.make();
    std::mutex linesMutex;
    std::vector<std::string> sunk;
    std::string error;
    const auto clock = []() { return static_cast<int64_t>(std::chrono::steady_clock::now().time_since_epoch().count()); };
    ASSERT_TRUE(w.watcher->start(1, clock, [&](const std::string& l) { std::lock_guard<std::mutex> lock(linesMutex); sunk.push_back(l); }, error)) << error;
    w.file->write("box_size_m = 0.9, 0.4, 0.4\n", 1);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (w.watcher->appliedChanges() == 0 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(1u, w.watcher->appliedChanges());
    EXPECT_FLOAT_EQ(0.9f, w.read().sizeM[0]);
    w.watcher->stop();
    const uint64_t checks = w.watcher->checks();
    EXPECT_GT(checks, 0u);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(checks, w.watcher->checks()) << "no polls after stop";
    w.watcher->stop();  // safe twice
    {
        std::lock_guard<std::mutex> lock(linesMutex);
        EXPECT_GE(countContaining(sunk, kBoxLine), 1u) << testing::PrintToString(sunk);
    }
    // Never started: stop is safe.
    WatchRig idle;
    idle.make();
    idle.watcher->stop();
}
