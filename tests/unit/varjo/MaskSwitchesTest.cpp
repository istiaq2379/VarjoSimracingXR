// UT-15: the layer's parser of mask-switches.cfg and the packed word the frame path reads.
#include <gtest/gtest.h>
#include "MaskSwitches.h"

#include <cstdint>
#include <string>

namespace {

using srxr::MaskSwitches;
using srxr::parseMaskSwitches;
using srxr::describeMaskSwitches;
using srxr::packMaskSwitches;
using srxr::unpackMaskSwitches;
using srxr::kMaskSwitchesMaxBytes;
using srxr::kMaskSwitchesMaxWarnings;

// Empty text: all three on, no messages
TEST(MaskSwitches, UT15_EmptyTextAllOn) {
    auto result = parseMaskSwitches("");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_TRUE(result.switches->wheel);
    EXPECT_TRUE(result.switches->buttonBox);
    EXPECT_EQ(result.warnings.size(), 0u);
}

// All keys off
TEST(MaskSwitches, UT15_AllKeysOff) {
    auto result = parseMaskSwitches("cabin = off\nwheel = off\nbutton_box = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_FALSE(result.switches->wheel);
    EXPECT_FALSE(result.switches->buttonBox);
    EXPECT_EQ(result.warnings.size(), 0u);
}

// One key off leaves the others on (cabin)
TEST(MaskSwitches, UT15_OneKeyOffCabin) {
    auto result = parseMaskSwitches("cabin = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_TRUE(result.switches->wheel);
    EXPECT_TRUE(result.switches->buttonBox);
}

// One key off leaves the others on (wheel)
TEST(MaskSwitches, UT15_OneKeyOffWheel) {
    auto result = parseMaskSwitches("wheel = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_FALSE(result.switches->wheel);
    EXPECT_TRUE(result.switches->buttonBox);
}

// One key off leaves the others on (button_box)
TEST(MaskSwitches, UT15_OneKeyOffButtonBox) {
    auto result = parseMaskSwitches("button_box = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_TRUE(result.switches->wheel);
    EXPECT_FALSE(result.switches->buttonBox);
}

// Comments, blank lines, CRLF, tabs/spaces, no trailing newline accepted
TEST(MaskSwitches, UT15_WhitespaceAndComments) {
    std::string text = "# comment\r\n"
                       "cabin = off  # inline comment\r\n"
                       "\r\n"
                       "\twheel\t=\toff\t\r\n"
                       "  button_box  =  off";
    auto result = parseMaskSwitches(text);
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_FALSE(result.switches->wheel);
    EXPECT_FALSE(result.switches->buttonBox);
    EXPECT_EQ(result.warnings.size(), 0u);
}

// A byte order mark at the start is accepted
TEST(MaskSwitches, UT15_ByteOrderMark) {
    std::string text = "\xEF\xBB\xBF" "cabin = off\nwheel = off\nbutton_box = off\n";
    auto result = parseMaskSwitches(text);
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_FALSE(result.switches->wheel);
    EXPECT_FALSE(result.switches->buttonBox);
    EXPECT_EQ(result.warnings.size(), 0u);
}

// An unknown key is ignored with one message and other lines still count
TEST(MaskSwitches, UT15_UnknownKeyIgnored) {
    auto result = parseMaskSwitches("unknown_key = off\ncabin = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_TRUE(result.switches->wheel);
    EXPECT_TRUE(result.switches->buttonBox);
    EXPECT_EQ(result.warnings.size(), 1u);
}

// Bad value "maybe" ignored with one message, mask stays on
TEST(MaskSwitches, UT15_BadValueMaybe) {
    auto result = parseMaskSwitches("cabin = maybe\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_EQ(result.warnings.size(), 1u);
}

// Upper-case value "OFF" ignored with one message, mask stays on
TEST(MaskSwitches, UT15_UpperCaseValue) {
    auto result = parseMaskSwitches("cabin = OFF\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_EQ(result.warnings.size(), 1u);
}

// Upper-case key "Cabin" ignored with one message, mask stays on
TEST(MaskSwitches, UT15_UpperCaseKey) {
    auto result = parseMaskSwitches("Cabin = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_EQ(result.warnings.size(), 1u);
}

// A line without "=" is ignored with one message
TEST(MaskSwitches, UT15_NoEqualsIgnored) {
    auto result = parseMaskSwitches("cabin off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_EQ(result.warnings.size(), 1u);
}

// Repeated key: first line counts, second gives one message
TEST(MaskSwitches, UT15_RepeatedKeyFirstCounts) {
    auto result = parseMaskSwitches("cabin = off\ncabin = on\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_EQ(result.warnings.size(), 1u);
}

// Repeated key where first had bad value: second good one counts, one message
TEST(MaskSwitches, UT15_RepeatedKeyFirstBad) {
    auto result = parseMaskSwitches("cabin = maybe\ncabin = off\n");
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_FALSE(result.switches->cabin);
    EXPECT_EQ(result.warnings.size(), 1u);
}

// Text of exactly the maximum size is accepted; one byte more is refused
TEST(MaskSwitches, UT15_MaxSizeAccepted) {
    // Build a string of exactly kMaskSwitchesMaxBytes bytes using a comment
    std::string text(kMaskSwitchesMaxBytes, '#');
    EXPECT_EQ(text.size(), kMaskSwitchesMaxBytes);
    auto result = parseMaskSwitches(text);
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_TRUE(result.switches->cabin);
    EXPECT_TRUE(result.switches->wheel);
    EXPECT_TRUE(result.switches->buttonBox);
}

// One byte more than maximum is refused
TEST(MaskSwitches, UT15_OverMaxSizeRefused) {
    std::string text(kMaskSwitchesMaxBytes + 1, '#');
    auto result = parseMaskSwitches(text);
    EXPECT_FALSE(result.switches.has_value());
    EXPECT_EQ(result.warnings.size(), 1u);
}

// 20 bad lines give kMaskSwitchesMaxWarnings messages plus one last message
TEST(MaskSwitches, UT15_ManyBadLines) {
    std::string text;
    for (int i = 0; i < 20; ++i) {
        text += "cabin = maybe\n";
    }
    auto result = parseMaskSwitches(text);
    ASSERT_TRUE(result.switches.has_value());
    EXPECT_EQ(result.warnings.size(), kMaskSwitchesMaxWarnings + 1u);
}

// describeMaskSwitches({false,true,true}) is "cabin off, wheel on, button box on"
TEST(MaskSwitches, UT15_DescribeSwitches) {
    MaskSwitches s{false, true, true};
    EXPECT_EQ(describeMaskSwitches(s), "cabin off, wheel on, button box on");
}

// packMaskSwitches of default is 0, and round-trip for all 8 combinations; unknown bits ignored
TEST(MaskSwitches, UT15_PackUnpackRoundTrip) {
    MaskSwitches def{true, true, true};
    EXPECT_EQ(packMaskSwitches(def), 0u);

    for (uint32_t bits = 0; bits < 8; ++bits) {
        MaskSwitches s;
        s.cabin = !(bits & 1u);
        s.wheel = !((bits >> 1) & 1u);
        s.buttonBox = !((bits >> 2) & 1u);
        uint32_t packed = packMaskSwitches(s);
        MaskSwitches unpacked = unpackMaskSwitches(packed);
        EXPECT_EQ(unpacked, s);
    }

    // Unknown bits are ignored
    MaskSwitches s{false, true, false};
    uint32_t packed = packMaskSwitches(s);
    uint32_t withUnknown = packed | 0xF0u;
    MaskSwitches unpacked = unpackMaskSwitches(withUnknown);
    EXPECT_EQ(unpacked, s);
}

}  // namespace
