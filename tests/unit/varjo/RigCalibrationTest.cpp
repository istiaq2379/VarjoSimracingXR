// UT-10 (Calibration keys): the bench's calibration, varjo-openxr/simracingxr/RigCalibration.
// Keys 1, 2 and 3 switch the cabin, wheel and button box masks separately, and every key
// that changes the configuration marks it dirty, since the renderer draws from its own copy.
#include "RigCalibration.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <random>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace
{
using Names = std::vector<std::string>;

struct KeyGroup
{
    char key;
    Names members;
};

const std::vector<KeyGroup>& keyGroups()
{
    static const std::vector<KeyGroup> groups = {{'1', {"seat"}}, {'2', {"wheel_rim", "wheel_hub"}}, {'3', {"button_box"}}};
    return groups;
}

bool contains(const Names& names, const std::string& name)
{
    for (const std::string& n : names) {
        if (n == name) return true;
    }
    return false;
}

const MaskPrimitive& mask(const RigConfig& config, const std::string& name)
{
    for (const MaskPrimitive& p : config.primitives) {
        if (p.name == name) return p;
    }
    ADD_FAILURE() << "no primitive named " << name;
    static const MaskPrimitive none;
    return none;
}

// Every field of the configuration as text, so two configurations can be compared whole.
std::string describe(const RigConfig& config)
{
    std::ostringstream out;
    out.precision(9);
    const auto vec = [&out](const XrVector3f& v) { out << ' ' << v.x << ' ' << v.y << ' ' << v.z; };
    vec(config.rigPose.position);
    out << ' ' << config.rigPose.orientation.x << ' ' << config.rigPose.orientation.y << ' ' << config.rigPose.orientation.z << ' '
        << config.rigPose.orientation.w;
    vec(config.hubAxis);
    vec(config.hubCenter);
    out << ' ' << config.wheelLockDegrees << ' ' << config.steeringSign << ' ' << config.dilation << '\n';
    for (const MaskPrimitive& p : config.primitives) {
        out << p.name << ' ' << static_cast<int>(p.shape);
        vec(p.center);
        vec(p.eulerRadians);
        vec(p.size);
        out << " rotates " << p.rotatesWithSteering << " enabled " << p.enabled << '\n';
    }
    return out.str();
}

RigConfig withEnabled(RigConfig config, const Names& names, bool enabled)
{
    for (MaskPrimitive& p : config.primitives) {
        if (contains(names, p.name)) p.enabled = enabled;
    }
    return config;
}

RigConfig without(RigConfig config, const Names& names)
{
    std::vector<MaskPrimitive> kept;
    for (const MaskPrimitive& p : config.primitives) {
        if (!contains(names, p.name)) kept.push_back(p);
    }
    config.primitives = kept;
    return config;
}

GestureState rightPinch(const XrVector3f& position, bool started)
{
    GestureState g;
    g.hands[1].tracked = true;
    g.hands[1].pinching = true;
    g.hands[1].pinchStarted = started;
    g.hands[1].pinchPose.position = position;
    return g;
}

GestureState bothPinch(const XrVector3f& left, const XrVector3f& right)
{
    GestureState g = rightPinch(right, false);
    g.hands[0].tracked = true;
    g.hands[0].pinching = true;
    g.hands[0].pinchPose.position = left;
    return g;
}

XrVector3f offset(const XrVector3f& v, float x) { return {v.x + x, v.y, v.z}; }

class RigCalibrationKeys : public ::testing::Test
{
protected:
    void SetUp() override
    {
        std::random_device random;
        m_dir = std::filesystem::temp_directory_path() / ("srxr_ut10_" + std::to_string(random()) + "_" + std::to_string(random()));
        ASSERT_TRUE(std::filesystem::create_directory(m_dir));
    }

    void TearDown() override
    {
        std::error_code ignored;
        std::filesystem::remove_all(m_dir, ignored);
    }

    std::string path() const { return (m_dir / "rig.cfg").string(); }

    // The defaults: no file at path() yet. Starts clean, as after the renderer's first copy.
    RigCalibration makeDefault() const
    {
        RigCalibration calibration(path());
        calibration.clearConfigDirty();
        return calibration;
    }

    RigCalibration makeFrom(const RigConfig& config) const
    {
        EXPECT_TRUE(config.save(path()));
        return makeDefault();
    }

    // Grabs the mask at its centre and moves it 5 cm, to show the drag is live.
    void startDrag(RigCalibration& calibration, const std::string& name)
    {
        const XrVector3f start = mask(calibration.config(), name).center;
        calibration.updateGestures(rightPinch(start, true));
        calibration.updateGestures(rightPinch(offset(start, 0.05f), false));
        ASSERT_NEAR(mask(calibration.config(), name).center.x, start.x + 0.05f, 1e-5f) << "the drag never started";
    }

private:
    std::filesystem::path m_dir;
};
}  // namespace

TEST_F(RigCalibrationKeys, UT10_MaskKeySwitchesOnlyItsOwnGroupOffAndOn)
{
    for (const KeyGroup& group : keyGroups()) {
        SCOPED_TRACE(group.key);
        RigCalibration calibration = makeDefault();
        const RigConfig before = calibration.config();
        for (const std::string& name : group.members) ASSERT_TRUE(mask(before, name).enabled);

        EXPECT_TRUE(calibration.handleKey(group.key));
        EXPECT_EQ(describe(calibration.config()), describe(withEnabled(before, group.members, false)));

        EXPECT_TRUE(calibration.handleKey(group.key));
        EXPECT_EQ(describe(calibration.config()), describe(before));
    }
}

TEST_F(RigCalibrationKeys, UT10_MaskKeysAreIndependentOfEachOther)
{
    RigCalibration calibration = makeDefault();
    const RigConfig before = calibration.config();

    EXPECT_TRUE(calibration.handleKey('1'));
    EXPECT_TRUE(calibration.handleKey('3'));
    EXPECT_EQ(describe(calibration.config()), describe(withEnabled(before, {"seat", "button_box"}, false)));

    EXPECT_TRUE(calibration.handleKey('2'));
    EXPECT_TRUE(calibration.handleKey('1'));
    EXPECT_EQ(describe(calibration.config()), describe(withEnabled(before, {"wheel_rim", "wheel_hub", "button_box"}, false)));
}

TEST_F(RigCalibrationKeys, UT10_MaskKeyIgnoresWhichMaskIsSelected)
{
    RigCalibration calibration = makeDefault();
    const RigConfig before = calibration.config();
    for (size_t i = 0; i < before.primitives.size(); i++) {
        SCOPED_TRACE(calibration.makeState(0.0f).selectedPrimitive);
        EXPECT_TRUE(calibration.handleKey('3'));
        EXPECT_EQ(describe(calibration.config()), describe(withEnabled(before, {"button_box"}, false)));
        EXPECT_TRUE(calibration.handleKey('3'));
        EXPECT_TRUE(calibration.handleKey('\t'));
    }
}

TEST_F(RigCalibrationKeys, UT10_HalfEnabledWheelGoesAllOffThenAllOn)
{
    const Names wheel = {"wheel_rim", "wheel_hub"};
    for (const std::string& disabled : wheel) {
        SCOPED_TRACE(disabled + " starts disabled");
        RigCalibration calibration = makeFrom(withEnabled(RigConfig::makeDefault(), {disabled}, false));
        const RigConfig half = calibration.config();  // as loaded: the file rounds to six digits
        ASSERT_NE(mask(half, "wheel_rim").enabled, mask(half, "wheel_hub").enabled);
        ASSERT_FALSE(mask(half, disabled).enabled);

        EXPECT_TRUE(calibration.handleKey('2'));
        EXPECT_EQ(describe(calibration.config()), describe(withEnabled(half, wheel, false)));

        EXPECT_TRUE(calibration.handleKey('2'));
        EXPECT_EQ(describe(calibration.config()), describe(withEnabled(half, wheel, true)));
    }
}

TEST_F(RigCalibrationKeys, UT10_MaskKeyMarksConfigDirtyBothWays)
{
    for (const KeyGroup& group : keyGroups()) {
        SCOPED_TRACE(group.key);
        RigCalibration calibration = makeDefault();
        ASSERT_FALSE(calibration.configDirty());

        calibration.handleKey(group.key);
        EXPECT_TRUE(calibration.configDirty()) << "switching off";

        calibration.clearConfigDirty();
        calibration.handleKey(group.key);
        EXPECT_TRUE(calibration.configDirty()) << "switching on";
    }
}

// Regression: n changed the mask but never reached the renderer's copy.
TEST_F(RigCalibrationKeys, UT10_EnableKeyMarksConfigDirty)
{
    RigCalibration calibration = makeDefault();
    const RigConfig before = calibration.config();
    const std::string selected = before.primitives[calibration.makeState(0.0f).selectedPrimitive].name;

    EXPECT_TRUE(calibration.handleKey('n'));
    EXPECT_TRUE(calibration.configDirty());
    EXPECT_EQ(describe(calibration.config()), describe(withEnabled(before, {selected}, false)));

    calibration.clearConfigDirty();
    EXPECT_TRUE(calibration.handleKey('n'));
    EXPECT_TRUE(calibration.configDirty());
    EXPECT_EQ(describe(calibration.config()), describe(before));
}

// Regression: so did k.
TEST_F(RigCalibrationKeys, UT10_FollowSteeringKeyMarksConfigDirty)
{
    RigCalibration calibration = makeDefault();
    const int selected = calibration.makeState(0.0f).selectedPrimitive;
    const bool before = calibration.config().primitives[selected].rotatesWithSteering;

    EXPECT_TRUE(calibration.handleKey('k'));
    EXPECT_TRUE(calibration.configDirty());
    EXPECT_EQ(calibration.config().primitives[selected].rotatesWithSteering, !before);

    calibration.clearConfigDirty();
    EXPECT_TRUE(calibration.handleKey('k'));
    EXPECT_TRUE(calibration.configDirty());
    EXPECT_EQ(calibration.config().primitives[selected].rotatesWithSteering, before);
}

TEST_F(RigCalibrationKeys, UT10_MaskKeysLeaveModeEnvironmentAndSelectionAlone)
{
    // Keys that reach each combination of mask mode and virtual environment.
    for (const std::string setup : {"", "v", "m", "mv"}) {
        SCOPED_TRACE("after keys '" + setup + "'");
        RigCalibration calibration = makeDefault();
        calibration.handleKey('\t');
        calibration.handleKey('\t');
        const int selected = calibration.makeState(0.0f).selectedPrimitive;
        ASSERT_EQ(selected, 2);
        for (const char key : setup) calibration.handleKey(key);
        const RigState before = calibration.makeState(0.0f);

        for (const char key : {'1', '2', '3', '1', '2', '3'}) {
            SCOPED_TRACE(key);
            calibration.handleKey(key);
            const RigState after = calibration.makeState(0.0f);
            EXPECT_EQ(after.maskMode, before.maskMode);
            EXPECT_EQ(after.virtualEnvironment, before.virtualEnvironment);
            EXPECT_EQ(after.selectedPrimitive, before.selectedPrimitive);
        }

        // Mask mode hides the selection, so look at it again outside mask mode.
        if (before.maskMode) calibration.handleKey('m');
        EXPECT_EQ(calibration.makeState(0.0f).selectedPrimitive, selected);
    }
}

TEST_F(RigCalibrationKeys, UT10_MissingGroupIsConsumedAndChangesNothing)
{
    for (const KeyGroup& group : keyGroups()) {
        SCOPED_TRACE(group.key);
        RigCalibration calibration = makeFrom(without(RigConfig::makeDefault(), group.members));
        const std::string before = describe(calibration.config());

        EXPECT_TRUE(calibration.handleKey(group.key));
        EXPECT_EQ(describe(calibration.config()), before);
        EXPECT_FALSE(calibration.configDirty());
    }
}

TEST_F(RigCalibrationKeys, UT10_SavedMaskStatesSurviveReload)
{
    RigCalibration calibration = makeDefault();
    calibration.handleKey('2');
    calibration.handleKey('3');
    EXPECT_TRUE(calibration.handleKey('w'));
    ASSERT_TRUE(std::filesystem::exists(path()));

    RigCalibration reloaded(path());
    ASSERT_EQ(reloaded.config().primitives.size(), calibration.config().primitives.size());
    EXPECT_TRUE(mask(reloaded.config(), "seat").enabled);
    EXPECT_FALSE(mask(reloaded.config(), "wheel_rim").enabled);
    EXPECT_FALSE(mask(reloaded.config(), "wheel_hub").enabled);
    EXPECT_FALSE(mask(reloaded.config(), "button_box").enabled);

    // And back on again.
    reloaded.handleKey('2');
    EXPECT_TRUE(reloaded.handleKey('w'));
    const RigCalibration again(path());
    EXPECT_TRUE(mask(again.config(), "wheel_rim").enabled);
    EXPECT_TRUE(mask(again.config(), "wheel_hub").enabled);
    EXPECT_FALSE(mask(again.config(), "button_box").enabled);
}

TEST_F(RigCalibrationKeys, UT10_HidingAMaskCancelsItsDrag)
{
    for (const KeyGroup& group : keyGroups()) {
        SCOPED_TRACE(group.key);
        const std::string& name = group.members.front();
        RigCalibration calibration = makeDefault();
        ASSERT_NO_FATAL_FAILURE(startDrag(calibration, name));

        calibration.handleKey(group.key);
        const std::string hidden = describe(calibration.config());
        calibration.clearConfigDirty();
        const XrVector3f center = mask(calibration.config(), name).center;
        calibration.updateGestures(rightPinch(offset(center, 0.10f), false));
        calibration.updateGestures(bothPinch(offset(center, -0.10f), offset(center, 0.10f)));
        calibration.updateGestures(bothPinch(offset(center, -0.20f), offset(center, 0.20f)));
        EXPECT_EQ(describe(calibration.config()), hidden);
        EXPECT_FALSE(calibration.configDirty());

        // Shown again with the hand still pinching: the old drag doesn't resume.
        calibration.handleKey(group.key);
        const std::string shown = describe(calibration.config());
        calibration.updateGestures(rightPinch(offset(center, 0.15f), false));
        EXPECT_EQ(describe(calibration.config()), shown);
    }
}

TEST_F(RigCalibrationKeys, UT10_HidingTheSelectedMaskCancelsItsDrag)
{
    RigCalibration calibration = makeDefault();
    ASSERT_NO_FATAL_FAILURE(startDrag(calibration, "button_box"));  // grabbing selects it

    calibration.handleKey('n');
    ASSERT_FALSE(mask(calibration.config(), "button_box").enabled);
    const std::string hidden = describe(calibration.config());
    calibration.updateGestures(rightPinch(offset(mask(calibration.config(), "button_box").center, 0.10f), false));
    EXPECT_EQ(describe(calibration.config()), hidden);
}

TEST_F(RigCalibrationKeys, UT10_HidingAnotherMaskKeepsTheDrag)
{
    RigCalibration calibration = makeDefault();
    const float startX = mask(calibration.config(), "button_box").center.x;
    ASSERT_NO_FATAL_FAILURE(startDrag(calibration, "button_box"));

    calibration.handleKey('1');
    calibration.updateGestures(rightPinch(offset(RigConfig::makeDefault().primitives[3].center, 0.10f), false));
    EXPECT_NEAR(mask(calibration.config(), "button_box").center.x, startX + 0.10f, 1e-5f);
}
