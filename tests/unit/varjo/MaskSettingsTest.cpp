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
//   names the line and field, a bad variable is refused alone; clip coordinates match
//   an independent projection for the same pose and fov; the documented format for
//   each case and 0 where alpha can't be written
//
// Neither UT-14 (a WARP draw) nor UT-15 (the frame passed through) covers these, so
// they get their own row. Written from MaskSettings.h and src/varjo/README.md ("Turning
// masking on", "Settings"), 9ce8187. No file system: loadMaskSettings takes the text and
// an environment lookup.

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <optional>
#include <string>

#include "MaskSettings.h"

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
    return a.mode == b.mode && a.anchor == b.anchor && a.forceAlphaOne == b.forceAlphaOne && a.nearM == b.nearM && a.farM == b.farM;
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
        "far_m = 50\n";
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
