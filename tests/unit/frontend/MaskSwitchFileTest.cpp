// UT-31: the launcher's side of mask-switches.cfg: toggling a group, writing and reading the file.
#include <gtest/gtest.h>
#include "MaskSwitchFile.h"

#include <filesystem>
#include <string>

using namespace srxr::frontend::maskswitch;

namespace {

// empty text: all three on, no messages
TEST(MaskSwitchFile, UT31_EmptyTextAllOn) {
    auto result = parseSwitches("");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_TRUE(result.switches->wheel);
    EXPECT_TRUE(result.switches->buttonBox);
    EXPECT_EQ(result.problems.size(), 0u);
}

// all keys off
TEST(MaskSwitchFile, UT31_AllKeysOff) {
    auto result = parseSwitches("cabin = off\nwheel = off\nbutton_box = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_FALSE(result.switches->wheel);
    EXPECT_FALSE(result.switches->buttonBox);
    EXPECT_EQ(result.problems.size(), 0u);
}

// one key off leaves the others on (cabin)
TEST(MaskSwitchFile, UT31_OneKeyOffCabin) {
    auto result = parseSwitches("cabin = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_TRUE(result.switches->wheel);
    EXPECT_TRUE(result.switches->buttonBox);
    EXPECT_EQ(result.problems.size(), 0u);
}

// one key off leaves the others on (wheel)
TEST(MaskSwitchFile, UT31_OneKeyOffWheel) {
    auto result = parseSwitches("wheel = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_FALSE(result.switches->wheel);
    EXPECT_TRUE(result.switches->buttonBox);
    EXPECT_EQ(result.problems.size(), 0u);
}

// one key off leaves the others on (button_box)
TEST(MaskSwitchFile, UT31_OneKeyOffButtonBox) {
    auto result = parseSwitches("button_box = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_TRUE(result.switches->wheel);
    EXPECT_FALSE(result.switches->buttonBox);
    EXPECT_EQ(result.problems.size(), 0u);
}

// comments, blank lines, CRLF, tabs/spaces, last line without newline accepted
TEST(MaskSwitchFile, UT31_WhitespaceAndCommentsAccepted) {
    std::string text = "# comment\r\n"
                       "\r\n"
                       "  cabin  =  off  # trailing comment\r\n"
                       "\twheel\t=\toff\r\n"
                       "button_box = off";
    auto result = parseSwitches(text);
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_FALSE(result.switches->wheel);
    EXPECT_FALSE(result.switches->buttonBox);
    EXPECT_EQ(result.problems.size(), 0u);
}

// a byte order mark at the start is accepted
TEST(MaskSwitchFile, UT31_BOMAccepted) {
    std::string text = "\xEF\xBB\xBF" "cabin = off\n";
    auto result = parseSwitches(text);
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_EQ(result.problems.size(), 0u);
}

// an unknown key is ignored with one message, other lines still count
TEST(MaskSwitchFile, UT31_UnknownKeyIgnored) {
    auto result = parseSwitches("unknown_key = off\ncabin = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_EQ(result.problems.size(), 1u);
}

// a bad value is ignored with one message, mask stays on
TEST(MaskSwitchFile, UT31_BadValueIgnored) {
    auto result = parseSwitches("cabin = maybe\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_EQ(result.problems.size(), 1u);
}

// an upper-case value is ignored with one message, mask stays on
TEST(MaskSwitchFile, UT31_UpperCaseValueIgnored) {
    auto result = parseSwitches("cabin = OFF\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_EQ(result.problems.size(), 1u);
}

// an upper-case key is ignored with one message, mask stays on
TEST(MaskSwitchFile, UT31_UpperCaseKeyIgnored) {
    auto result = parseSwitches("Cabin = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_EQ(result.problems.size(), 1u);
}

// a line without "=" is ignored with one message
TEST(MaskSwitchFile, UT31_LineWithoutEqualsIgnored) {
    auto result = parseSwitches("cabin off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_EQ(result.problems.size(), 1u);
}

// a repeated key: first line counts, second gives one message
TEST(MaskSwitchFile, UT31_RepeatedKeyFirstCounts) {
    auto result = parseSwitches("cabin = off\ncabin = on\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_EQ(result.problems.size(), 1u);
}

// when the first line had a bad value the second good one counts (one message)
TEST(MaskSwitchFile, UT31_RepeatedKeyFirstBadSecondGood) {
    auto result = parseSwitches("cabin = maybe\ncabin = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_EQ(result.problems.size(), 1u);
}

// text of exactly the maximum size is accepted; one byte more is refused
TEST(MaskSwitchFile, UT31_MaxSizeAcceptedOneMoreRefused) {
    // Build a comment line that fills exactly kMaxBytes
    // "# " + padding + "\n" = kMaxBytes
    std::string comment = "# ";
    comment += std::string(kMaxBytes - 3, 'x');
    comment += "\n";
    ASSERT_EQ(comment.size(), kMaxBytes);
    auto result = parseSwitches(comment);
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_EQ(result.problems.size(), 0u);

    // One byte more is refused
    std::string tooBig = comment + "x";
    ASSERT_EQ(tooBig.size(), kMaxBytes + 1);
    auto result2 = parseSwitches(tooBig);
    EXPECT_FALSE(result2.switches.has_value());
    EXPECT_EQ(result2.problems.size(), 1u);
}

// toggle changes only its own group and returns the new state; toggling twice gives start
TEST(MaskSwitchFile, UT31_ToggleEachGroup) {
    for (auto group : kMaskGroups) {
        MaskSwitches s;
        bool newState = toggle(s, group);
        EXPECT_FALSE(newState);
        for (auto other : kMaskGroups) {
            EXPECT_EQ(isOn(s, other), other != group);  // only its own group changed
        }
        // toggling again returns to original
        bool backState = toggle(s, group);
        EXPECT_TRUE(isOn(s, group));
        EXPECT_TRUE(backState);
    }
}

// parseSwitches(switchesText(s)) gives s back with no messages for all 8 combinations
TEST(MaskSwitchFile, UT31_RoundTripAll8Combinations) {
    for (int bits = 0; bits < 8; ++bits) {
        MaskSwitches s;
        s.cabin = (bits & 1) != 0;
        s.wheel = (bits & 2) != 0;
        s.buttonBox = (bits & 4) != 0;
        std::string text = switchesText(s);
        auto result = parseSwitches(text);
        ASSERT_TRUE(result.switches.has_value());
        EXPECT_EQ(*result.switches, s);
        EXPECT_EQ(result.problems.size(), 0u);
    }
}

// switchesFilePath of an empty path is empty; of "root" equals root/"SimRacingXR"/"config"/"mask-switches.cfg"
TEST(MaskSwitchFile, UT31_SwitchesFilePath) {
    EXPECT_TRUE(switchesFilePath("").empty());
    auto p = switchesFilePath(std::filesystem::path("root"));
    EXPECT_EQ(p, std::filesystem::path("root") / "SimRacingXR" / "config" / "mask-switches.cfg");
}

}  // namespace
