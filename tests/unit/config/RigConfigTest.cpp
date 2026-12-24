// UT-01 RigConfig: "Save, then load every primitive type in rig.json" -> "Config
// identical". Also activeMasks, the masks RigConfig hands the layer (IF-06): it has no UT
// row of its own yet and is RigConfig's, so its cases carry UT-01's ID (see
// tests/results/unit.csv).
//
// Written from src/config/RigConfig/RigConfig.h, src/config/README.md (rig.json, For the
// layer), schemas/rig.schema.json and src/detection/MaskGeometry/MaskGeometry.h at
// 1bf6684; not from the .cpp files. Design points checked:
//   - rigToJson writes text that rigFromJson reads back into an identical RigConfig
//     (operator==, numbers with the fewest digits that read back as the same double),
//     for a box, a cylinder and a torus on the rig, on a wheel and on a button box, with
//     soft_m / real_world overrides present and absent, names present and absent, and
//     active ids null; saving the loaded config again gives the same text; the saved
//     text passes rig.json's schema and extra check; config/rig.json survives the trip.
//   - operator== compares only the sizes of a mask's own shape.
//   - activeMasks: enabled rig masks, then the active wheel's, then the active button
//     box's (disabled masks and inactive devices left out); each mask's soft_m and
//     real_world, else the rig's; the rig's edges.steps; primitives inflated by
//     margin_m (box full size + 2 * margin, cylinder radius and half length + margin,
//     torus tube + margin) with the pose from position_m and rotation_deg (yaw about +Y,
//     pitch about +X, roll about +Z, applied yaw * pitch * roll); a mask invalid after its
//     margin left out with a problem; no active rig -> ok false with a problem.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "ConfigLoader.h"
#include "ConfigTestSupport.hpp"
#include "EmbeddedConfig.h"
#include "JsonValue.h"
#include "MaskGeometry.h"
#include "RigConfig.h"

namespace cfg = srxr::config;
namespace det = srxr::detection;
using srxr_config_test::FakeDisk;

namespace
{
cfg::MaskConfig boxMask(const std::string& id, bool enabled)
{
    cfg::MaskConfig m;
    m.id = id;
    m.enabled = enabled;
    m.shape = cfg::MaskShape::Box;
    m.positionM = {0.1, -0.35, -0.5};
    m.rotationDeg = {10.0, -20.0, 30.0};
    m.sizeM = {0.6, 0.35, 0.4};
    m.marginM = 0.01;
    return m;
}

cfg::MaskConfig cylinderMask(const std::string& id, bool enabled)
{
    cfg::MaskConfig m;
    m.id = id;
    m.enabled = enabled;
    m.shape = cfg::MaskShape::Cylinder;
    m.positionM = {-0.2, -0.4, -0.45};
    m.rotationDeg = {0.0, 90.0, 0.0};
    m.radiusM = 0.035;
    m.lengthM = 0.12;
    m.segments = 24;
    m.marginM = 0.005;
    return m;
}

cfg::MaskConfig torusMask(const std::string& id, bool enabled)
{
    cfg::MaskConfig m;
    m.id = id;
    m.enabled = enabled;
    m.shape = cfg::MaskShape::Torus;
    m.positionM = {0.0, -0.3, -0.45};
    m.rotationDeg = {0.0, 70.0, 0.0};
    m.majorRadiusM = 0.15;
    m.minorRadiusM = 0.02;
    m.majorSegments = 48;
    m.minorSegments = 12;
    m.marginM = 0.01;
    return m;
}

// Every primitive on the rig, on a wheel and on a button box; overrides on some masks,
// names on some; a second rig with no wheel and no button box fitted (null ids) and
// no device lists.
cfg::RigConfig everyPrimitiveConfig()
{
    cfg::RigConfig c;
    c.schemaRef = "../schemas/rig.schema.json";
    c.version = 1;
    c.activeRig = "rig_a";

    cfg::RigProfile a;
    a.id = "rig_a";
    a.name = "Rig A";
    a.activeWheel = "wheel_2";
    a.activeButtonBox = "box_1";
    a.edges.softM = 0.02;
    a.edges.steps = 4;
    a.realWorld = 0.75;
    cfg::MaskConfig rigBox = boxMask("frame", true);
    rigBox.name = "Frame";
    rigBox.softM = 0.0;  // an override equal to 0 is still an override
    a.masks.push_back(rigBox);
    cfg::MaskConfig rigCyl = cylinderMask("shifter", false);
    rigCyl.realWorld = 0.3;
    a.masks.push_back(rigCyl);
    cfg::MaskConfig rigTorus = torusMask("ring", true);
    rigTorus.softM = 0.035;
    rigTorus.realWorld = 1.0;
    rigTorus.positionM = {0.1 + 0.2, 1e-7, -9.999999999};  // digits that need the shortest exact form
    a.masks.push_back(rigTorus);

    cfg::DeviceConfig w1;
    w1.id = "wheel_1";
    w1.name = "Wheel 1";
    w1.masks.push_back(torusMask("rim", false));
    cfg::DeviceConfig w2;
    w2.id = "wheel_2";  // no name
    cfg::MaskConfig hub = cylinderMask("hub", true);
    hub.softM = 0.01;
    w2.masks.push_back(hub);
    w2.masks.push_back(boxMask("paddles", true));
    w2.masks.push_back(torusMask("rim", true));
    a.wheels = {w1, w2};

    cfg::DeviceConfig b1;
    b1.id = "box_1";
    b1.name = "Button box 1";
    cfg::MaskConfig buttons = boxMask("buttons", true);
    buttons.realWorld = 0.5;
    b1.masks.push_back(buttons);
    b1.masks.push_back(cylinderMask("knob", true));
    b1.masks.push_back(torusMask("dial", false));
    a.buttonBoxes = {b1};

    cfg::RigProfile b;
    b.id = "rig_b";  // no name, nothing fitted
    b.edges.softM = 0.0;
    b.edges.steps = 1;
    b.realWorld = 0.0;
    b.masks.push_back(boxMask("seat", false));

    c.rigs = {a, b};
    return c;
}

// rigToJson, then parse and rigFromJson.
cfg::RigConfig roundTrip(const cfg::RigConfig& in, std::string* textOut = nullptr)
{
    const std::string text = cfg::rigToJson(in);
    if (textOut != nullptr) *textOut = text;
    const srxr::config::json::ParseResult parsed = srxr::config::json::parse(text);
    EXPECT_TRUE(parsed.ok) << parsed.error << "\n" << text;
    cfg::RigConfig out;
    std::string error;
    EXPECT_TRUE(cfg::rigFromJson(parsed.value, out, error)) << error << "\n" << text;
    return out;
}

const cfg::ActiveMask* findMask(const cfg::ActiveMasks& masks, const std::string& id)
{
    for (const cfg::ActiveMask& m : masks.masks) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

// R = Ry(yaw) * Rx(pitch) * Rz(roll) applied to v, written out by hand.
det::Vec3 rotateYawPitchRollByHand(const std::array<double, 3>& ypr, det::Vec3 v)
{
    const double k = 3.14159265358979323846 / 180.0;
    const double cy = std::cos(ypr[0] * k), sy = std::sin(ypr[0] * k);
    const double cp = std::cos(ypr[1] * k), sp = std::sin(ypr[1] * k);
    const double cr = std::cos(ypr[2] * k), sr = std::sin(ypr[2] * k);
    const double ax = cr * v.x - sr * v.y, ay = sr * v.x + cr * v.y, az = v.z;  // roll about +Z
    const double bx = ax, by = cp * ay - sp * az, bz = sp * ay + cp * az;     // pitch about +X
    return {static_cast<float>(cy * bx + sy * bz), static_cast<float>(by), static_cast<float>(-sy * bx + cy * bz)};  // yaw about +Y
}

void expectPose(const det::Pose& pose, const cfg::MaskConfig& m)
{
    EXPECT_NEAR(m.positionM[0], pose.position.x, 1e-6);
    EXPECT_NEAR(m.positionM[1], pose.position.y, 1e-6);
    EXPECT_NEAR(m.positionM[2], pose.position.z, 1e-6);
    const det::Vec3 axes[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.3f, -0.5f, 0.8f}};
    for (const det::Vec3& v : axes) {
        const det::Vec3 expected = rotateYawPitchRollByHand(m.rotationDeg, v);
        const det::Vec3 got = det::rotate(pose.orientation, v);
        EXPECT_NEAR(expected.x, got.x, 1e-5) << "rotating " << v.x << ", " << v.y << ", " << v.z;
        EXPECT_NEAR(expected.y, got.y, 1e-5) << "rotating " << v.x << ", " << v.y << ", " << v.z;
        EXPECT_NEAR(expected.z, got.z, 1e-5) << "rotating " << v.x << ", " << v.y << ", " << v.z;
    }
}
}  // namespace

// --- UT-01: saved and loaded without loss ---------------------------------------------------

TEST(RigConfigRoundTrip, UT01_EveryPrimitiveOnRigWheelAndButtonBoxLoadsBackIdentical)
{
    const cfg::RigConfig original = everyPrimitiveConfig();
    std::string text;
    const cfg::RigConfig loaded = roundTrip(original, &text);
    EXPECT_TRUE(loaded == original) << text;
    EXPECT_FALSE(loaded != original);

    // Field by field too, so a lenient operator== can't hide a loss.
    ASSERT_EQ(2u, loaded.rigs.size());
    EXPECT_EQ("../schemas/rig.schema.json", loaded.schemaRef);
    EXPECT_EQ(1, loaded.version);
    EXPECT_EQ("rig_a", loaded.activeRig);
    const cfg::RigProfile& a = loaded.rigs[0];
    EXPECT_EQ("Rig A", a.name);
    ASSERT_TRUE(a.activeWheel.has_value());
    EXPECT_EQ("wheel_2", *a.activeWheel);
    ASSERT_TRUE(a.activeButtonBox.has_value());
    EXPECT_EQ("box_1", *a.activeButtonBox);
    EXPECT_EQ(0.02, a.edges.softM);
    EXPECT_EQ(4, a.edges.steps);
    EXPECT_EQ(0.75, a.realWorld);
    ASSERT_EQ(3u, a.masks.size());
    EXPECT_EQ(cfg::MaskShape::Box, a.masks[0].shape);
    EXPECT_EQ("Frame", a.masks[0].name);
    ASSERT_TRUE(a.masks[0].softM.has_value());
    EXPECT_EQ(0.0, *a.masks[0].softM);
    EXPECT_FALSE(a.masks[0].realWorld.has_value());
    EXPECT_EQ(cfg::MaskShape::Cylinder, a.masks[1].shape);
    EXPECT_EQ("", a.masks[1].name);
    EXPECT_FALSE(a.masks[1].enabled);
    EXPECT_EQ(24, a.masks[1].segments);
    EXPECT_EQ(0.035, a.masks[1].radiusM);
    EXPECT_EQ(0.12, a.masks[1].lengthM);
    EXPECT_FALSE(a.masks[1].softM.has_value());
    ASSERT_TRUE(a.masks[1].realWorld.has_value());
    EXPECT_EQ(0.3, *a.masks[1].realWorld);
    EXPECT_EQ(cfg::MaskShape::Torus, a.masks[2].shape);
    EXPECT_EQ(0.1 + 0.2, a.masks[2].positionM[0]);  // bit for bit
    EXPECT_EQ(1e-7, a.masks[2].positionM[1]);
    EXPECT_EQ(-9.999999999, a.masks[2].positionM[2]);
    EXPECT_EQ(0.15, a.masks[2].majorRadiusM);
    EXPECT_EQ(0.02, a.masks[2].minorRadiusM);
    EXPECT_EQ(48, a.masks[2].majorSegments);
    EXPECT_EQ(12, a.masks[2].minorSegments);
    ASSERT_EQ(2u, a.wheels.size());
    EXPECT_EQ("", a.wheels[1].name);
    ASSERT_EQ(3u, a.wheels[1].masks.size());
    ASSERT_EQ(1u, a.buttonBoxes.size());
    ASSERT_EQ(3u, a.buttonBoxes[0].masks.size());
    const cfg::RigProfile& b = loaded.rigs[1];
    EXPECT_FALSE(b.activeWheel.has_value());
    EXPECT_FALSE(b.activeButtonBox.has_value());
    EXPECT_TRUE(b.wheels.empty());
    EXPECT_TRUE(b.buttonBoxes.empty());
    EXPECT_EQ("", b.name);
}

TEST(RigConfigRoundTrip, UT01_SavingTheLoadedConfigAgainGivesTheSameText)
{
    std::string first, second;
    const cfg::RigConfig once = roundTrip(everyPrimitiveConfig(), &first);
    const cfg::RigConfig twice = roundTrip(once, &second);
    EXPECT_EQ(first, second);
    EXPECT_TRUE(twice == once);
    // write(parse(text)) is the text again: rigToJsonValue and write agree with rigToJson.
    EXPECT_EQ(first, srxr::config::json::write(cfg::rigToJsonValue(once)));
}

TEST(RigConfigRoundTrip, UT01_SavedTextPassesTheSchemaAndTheExtraCheck)
{
    cfg::ConfigLoader loader(srxr_config_test::absoluteTestFolder(), FakeDisk().reader());
    std::string error;
    ASSERT_TRUE(cfg::registerRigFile(loader, error)) << error;
    const std::string text = cfg::rigToJson(everyPrimitiveConfig());
    const cfg::LoadResult checked = loader.check(cfg::kRigFileName, text);
    EXPECT_TRUE(checked.accepted) << checked.error << "\n" << text;
    EXPECT_EQ("", checked.error);
}

TEST(RigConfigRoundTrip, UT01_ShippedRigJsonSurvivesLoadSaveLoad)
{
    const std::string shipped = srxr_config_test::shippedRigJson();
    ASSERT_FALSE(shipped.empty());
    const srxr::config::json::ParseResult parsed = srxr::config::json::parse(shipped);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    cfg::RigConfig loaded;
    std::string error;
    ASSERT_TRUE(cfg::rigFromJson(parsed.value, loaded, error)) << error;
    std::string text;
    const cfg::RigConfig again = roundTrip(loaded, &text);
    EXPECT_TRUE(again == loaded) << text;

    // What the README says the default holds.
    ASSERT_EQ(1u, loaded.rigs.size());
    const cfg::RigProfile& r = loaded.rigs[0];
    EXPECT_EQ("rig_a", loaded.activeRig);
    ASSERT_EQ(1u, r.masks.size());
    EXPECT_EQ("test_box", r.masks[0].id);
    EXPECT_TRUE(r.masks[0].enabled);
    EXPECT_EQ(cfg::MaskShape::Box, r.masks[0].shape);
    EXPECT_EQ((std::array<double, 3>{0.0, -0.35, -0.5}), r.masks[0].positionM);
    EXPECT_EQ((std::array<double, 3>{0.6, 0.35, 0.4}), r.masks[0].sizeM);
    EXPECT_EQ(0.0, r.masks[0].marginM);
    ASSERT_EQ(1u, r.wheels.size());
    ASSERT_EQ(1u, r.wheels[0].masks.size());
    EXPECT_EQ(cfg::MaskShape::Torus, r.wheels[0].masks[0].shape);
    EXPECT_FALSE(r.wheels[0].masks[0].enabled);
    ASSERT_EQ(1u, r.buttonBoxes.size());
    ASSERT_EQ(1u, r.buttonBoxes[0].masks.size());
    EXPECT_FALSE(r.buttonBoxes[0].masks[0].enabled);
    ASSERT_TRUE(r.buttonBoxes[0].masks[0].realWorld.has_value());
    EXPECT_EQ(0.5, *r.buttonBoxes[0].masks[0].realWorld);
}

TEST(RigConfigRoundTrip, UT01_EqualityLooksAtEverySavedFieldAndOnlyTheShapesOwnSizes)
{
    const cfg::RigConfig base = everyPrimitiveConfig();
    // Sizes of another shape are not saved, so they don't count.
    {
        cfg::RigConfig c = base;
        c.rigs[0].masks[0].radiusM = 0.5;   // a box
        c.rigs[0].masks[0].segments = 17;
        c.rigs[0].masks[1].sizeM = {1, 2, 3};  // a cylinder
        c.rigs[0].masks[2].lengthM = 0.7;   // a torus
        EXPECT_TRUE(c == base);
    }
    // Every saved field does.
    struct Edit {
        const char* what;
        void (*apply)(cfg::RigConfig&);
    };
    const Edit edits[] = {
        {"version", [](cfg::RigConfig& c) { c.version = 2; }},
        {"active_rig", [](cfg::RigConfig& c) { c.activeRig = "rig_b"; }},
        {"$schema", [](cfg::RigConfig& c) { c.schemaRef = ""; }},
        {"rig name", [](cfg::RigConfig& c) { c.rigs[0].name = ""; }},
        {"active_wheel null", [](cfg::RigConfig& c) { c.rigs[0].activeWheel.reset(); }},
        {"active_button_box", [](cfg::RigConfig& c) { c.rigs[0].activeButtonBox = "box_2"; }},
        {"edges.soft_m", [](cfg::RigConfig& c) { c.rigs[0].edges.softM = 0.021; }},
        {"edges.steps", [](cfg::RigConfig& c) { c.rigs[0].edges.steps = 5; }},
        {"real_world", [](cfg::RigConfig& c) { c.rigs[0].realWorld = 0.7; }},
        {"mask id", [](cfg::RigConfig& c) { c.rigs[0].masks[0].id = "frame2"; }},
        {"mask enabled", [](cfg::RigConfig& c) { c.rigs[0].masks[0].enabled = false; }},
        {"mask shape", [](cfg::RigConfig& c) { c.rigs[0].masks[0].shape = cfg::MaskShape::Cylinder; }},
        {"position_m", [](cfg::RigConfig& c) { c.rigs[0].masks[0].positionM[2] = -0.51; }},
        {"rotation_deg", [](cfg::RigConfig& c) { c.rigs[0].masks[0].rotationDeg[0] = 11.0; }},
        {"size_m", [](cfg::RigConfig& c) { c.rigs[0].masks[0].sizeM[1] = 0.36; }},
        {"radius_m", [](cfg::RigConfig& c) { c.rigs[0].masks[1].radiusM = 0.036; }},
        {"segments", [](cfg::RigConfig& c) { c.rigs[0].masks[1].segments = 25; }},
        {"minor_radius_m", [](cfg::RigConfig& c) { c.rigs[0].masks[2].minorRadiusM = 0.021; }},
        {"minor_segments", [](cfg::RigConfig& c) { c.rigs[0].masks[2].minorSegments = 13; }},
        {"margin_m", [](cfg::RigConfig& c) { c.rigs[0].masks[2].marginM = 0.02; }},
        {"soft_m override removed", [](cfg::RigConfig& c) { c.rigs[0].masks[0].softM.reset(); }},
        {"real_world override added", [](cfg::RigConfig& c) { c.rigs[0].masks[0].realWorld = 0.75; }},
        {"wheel mask", [](cfg::RigConfig& c) { c.rigs[0].wheels[1].masks.pop_back(); }},
        {"button box id", [](cfg::RigConfig& c) { c.rigs[0].buttonBoxes[0].id = "box_9"; }},
        {"second rig", [](cfg::RigConfig& c) { c.rigs.pop_back(); }},
    };
    for (const Edit& e : edits) {
        SCOPED_TRACE(e.what);
        cfg::RigConfig c = base;
        e.apply(c);
        EXPECT_FALSE(c == base);
        EXPECT_TRUE(c != base);
    }
}

TEST(RigConfigRoundTrip, UT01_LoadRigConfigTakesTheFileOrTheBuiltInDefault)
{
    FakeDisk disk;
    cfg::ConfigLoader loader(srxr_config_test::absoluteTestFolder(), disk.reader());
    // No file: the built-in default, which is config/rig.json.
    cfg::RigLoad missing = cfg::loadRigConfig(loader);
    ASSERT_TRUE(missing.ok);
    EXPECT_EQ(cfg::Source::BuiltInDefault, missing.load.source);
    const srxr::config::json::ParseResult shipped = srxr::config::json::parse(srxr_config_test::shippedRigJson());
    ASSERT_TRUE(shipped.ok);
    cfg::RigConfig expected;
    std::string error;
    ASSERT_TRUE(cfg::rigFromJson(shipped.value, expected, error)) << error;
    EXPECT_TRUE(missing.config == expected);
    EXPECT_TRUE(loader.isRegistered(cfg::kRigFileName));  // registered on first use
    ASSERT_FALSE(disk.asked.empty());
    EXPECT_EQ(srxr_config_test::absoluteTestFolder() / "rig.json", disk.asked.back());

    // A saved file: exactly what was saved.
    const cfg::RigConfig saved = everyPrimitiveConfig();
    disk.files[srxr_config_test::absoluteTestFolder() / "rig.json"] = cfg::rigToJson(saved);
    cfg::RigLoad fromFile = cfg::loadRigConfig(loader);
    ASSERT_TRUE(fromFile.ok) << fromFile.load.error;
    EXPECT_TRUE(fromFile.load.accepted);
    EXPECT_EQ(cfg::Source::File, fromFile.load.source);
    EXPECT_TRUE(fromFile.config == saved);
}

// --- activeMasks: the masks the layer draws (IF-06) -------------------------------------------

TEST(RigConfigActiveMasks, UT01_OrderIsRigThenActiveWheelThenActiveButtonBoxSkippingDisabled)
{
    const cfg::RigConfig c = everyPrimitiveConfig();
    const cfg::ActiveMasks active = cfg::activeMasks(c);
    ASSERT_TRUE(active.ok) << srxr_config_test::joined(active.problems);
    EXPECT_EQ("rig_a", active.rigId);
    EXPECT_TRUE(active.problems.empty()) << srxr_config_test::joined(active.problems);
    struct Want {
        cfg::MaskOwner owner;
        const char* ownerId;
        const char* id;
        cfg::MaskShape shape;
    };
    // rig: frame (on), shifter (off), ring (on); wheel_2 (active): hub, paddles, rim;
    // wheel_1 (not fitted): left out; box_1: buttons, knob, dial (off).
    const Want want[] = {
        {cfg::MaskOwner::Rig, "rig_a", "frame", cfg::MaskShape::Box},
        {cfg::MaskOwner::Rig, "rig_a", "ring", cfg::MaskShape::Torus},
        {cfg::MaskOwner::Wheel, "wheel_2", "hub", cfg::MaskShape::Cylinder},
        {cfg::MaskOwner::Wheel, "wheel_2", "paddles", cfg::MaskShape::Box},
        {cfg::MaskOwner::Wheel, "wheel_2", "rim", cfg::MaskShape::Torus},
        {cfg::MaskOwner::ButtonBox, "box_1", "buttons", cfg::MaskShape::Box},
        {cfg::MaskOwner::ButtonBox, "box_1", "knob", cfg::MaskShape::Cylinder},
    };
    ASSERT_EQ(sizeof(want) / sizeof(want[0]), active.masks.size());
    for (size_t i = 0; i < active.masks.size(); ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(want[i].owner, active.masks[i].owner);
        EXPECT_EQ(want[i].ownerId, active.masks[i].ownerId);
        EXPECT_EQ(want[i].id, active.masks[i].id);
        EXPECT_EQ(want[i].shape, active.masks[i].shape);
        EXPECT_FALSE(cfg::describe(active.masks[i]).empty());
    }
    EXPECT_STREQ("rig", cfg::toString(cfg::MaskOwner::Rig));
    EXPECT_STREQ("wheel", cfg::toString(cfg::MaskOwner::Wheel));
    EXPECT_STREQ("button box", cfg::toString(cfg::MaskOwner::ButtonBox));
}

TEST(RigConfigActiveMasks, UT01_NoWheelOrButtonBoxFittedGivesOnlyRigMasks)
{
    cfg::RigConfig c = everyPrimitiveConfig();
    c.rigs[0].activeWheel.reset();
    c.rigs[0].activeButtonBox.reset();
    const cfg::ActiveMasks active = cfg::activeMasks(c);
    ASSERT_TRUE(active.ok);
    ASSERT_EQ(2u, active.masks.size());
    for (const cfg::ActiveMask& m : active.masks) EXPECT_EQ(cfg::MaskOwner::Rig, m.owner);

    // The other rig: its only mask is off, so nothing to draw, and that is fine.
    c.activeRig = "rig_b";
    const cfg::ActiveMasks b = cfg::activeMasks(c);
    EXPECT_TRUE(b.ok);
    EXPECT_EQ("rig_b", b.rigId);
    EXPECT_TRUE(b.masks.empty());
}

TEST(RigConfigActiveMasks, UT01_MaskOverridesWinOverTheRigsSoftEdgeAndRealWorld)
{
    const cfg::RigConfig c = everyPrimitiveConfig();
    const cfg::ActiveMasks active = cfg::activeMasks(c);
    ASSERT_TRUE(active.ok);
    struct Want {
        const char* id;
        float softM;
        float realWorld;
    };
    const Want want[] = {
        {"frame", 0.0f, 0.75f},     // soft_m 0 of its own, the rig's real_world
        {"ring", 0.035f, 1.0f},     // both its own
        {"hub", 0.01f, 0.75f},      // soft_m its own
        {"paddles", 0.02f, 0.75f},  // both the rig's
        {"buttons", 0.02f, 0.5f},   // real_world its own
    };
    for (const Want& w : want) {
        SCOPED_TRACE(w.id);
        const cfg::ActiveMask* m = findMask(active, w.id);
        ASSERT_NE(nullptr, m);
        EXPECT_FLOAT_EQ(w.softM, m->softM);
        EXPECT_FLOAT_EQ(w.realWorld, m->realWorld);
        EXPECT_EQ(4u, m->edgeSteps);  // always the rig's edges.steps
    }
}

TEST(RigConfigActiveMasks, UT01_PrimitivesAreInflatedByTheirMarginWithThePoseFromTheFile)
{
    const cfg::RigConfig c = everyPrimitiveConfig();
    const cfg::ActiveMasks active = cfg::activeMasks(c);
    ASSERT_TRUE(active.ok);
    {
        SCOPED_TRACE("box: each full size + 2 * margin");
        const cfg::ActiveMask* m = findMask(active, "frame");
        ASSERT_NE(nullptr, m);
        const cfg::MaskConfig& src = c.rigs[0].masks[0];
        EXPECT_NEAR(0.6 / 2 + 0.01, m->box.halfExtents.x, 1e-6);
        EXPECT_NEAR(0.35 / 2 + 0.01, m->box.halfExtents.y, 1e-6);
        EXPECT_NEAR(0.4 / 2 + 0.01, m->box.halfExtents.z, 1e-6);
        EXPECT_FLOAT_EQ(0.01f, m->marginM);
        expectPose(m->box.pose, src);
        EXPECT_TRUE(det::isValid(m->box));
    }
    {
        SCOPED_TRACE("cylinder: radius and half length + margin");
        const cfg::ActiveMask* m = findMask(active, "hub");
        ASSERT_NE(nullptr, m);
        const cfg::MaskConfig& src = c.rigs[0].wheels[1].masks[0];
        EXPECT_NEAR(0.035 + 0.005, m->cylinder.radius, 1e-6);
        EXPECT_NEAR(0.12 / 2 + 0.005, m->cylinder.halfHeight, 1e-6);
        EXPECT_EQ(24u, m->segments);
        EXPECT_FLOAT_EQ(0.005f, m->marginM);
        expectPose(m->cylinder.pose, src);
    }
    {
        SCOPED_TRACE("torus: tube + margin, major radius as written");
        const cfg::ActiveMask* m = findMask(active, "rim");
        ASSERT_NE(nullptr, m);
        const cfg::MaskConfig& src = c.rigs[0].wheels[1].masks[2];
        EXPECT_NEAR(0.15, m->torus.majorRadius, 1e-6);
        EXPECT_NEAR(0.02 + 0.01, m->torus.minorRadius, 1e-6);
        EXPECT_EQ(48u, m->majorSegments);
        EXPECT_EQ(12u, m->minorSegments);
        expectPose(m->torus.pose, src);
    }
}

TEST(RigConfigActiveMasks, UT01_ShippedDefaultGivesTheM3TestBoxHardEdged)
{
    const srxr::config::json::ParseResult parsed = srxr::config::json::parse(srxr_config_test::shippedRigJson());
    ASSERT_TRUE(parsed.ok);
    cfg::RigConfig c;
    std::string error;
    ASSERT_TRUE(cfg::rigFromJson(parsed.value, c, error)) << error;
    const cfg::ActiveMasks active = cfg::activeMasks(c);
    ASSERT_TRUE(active.ok);
    ASSERT_EQ(1u, active.masks.size());  // the rim and the button box are off
    const cfg::ActiveMask& m = active.masks[0];
    EXPECT_EQ("test_box", m.id);
    EXPECT_EQ(cfg::MaskOwner::Rig, m.owner);
    EXPECT_EQ(cfg::MaskShape::Box, m.shape);
    EXPECT_NEAR(0.0, m.box.pose.position.x, 1e-6);
    EXPECT_NEAR(-0.35, m.box.pose.position.y, 1e-6);
    EXPECT_NEAR(-0.5, m.box.pose.position.z, 1e-6);
    EXPECT_NEAR(0.3, m.box.halfExtents.x, 1e-6);
    EXPECT_NEAR(0.175, m.box.halfExtents.y, 1e-6);
    EXPECT_NEAR(0.2, m.box.halfExtents.z, 1e-6);
    EXPECT_FLOAT_EQ(0.0f, m.marginM);
    EXPECT_FLOAT_EQ(0.0f, m.softM) << "the default is hard-edged since 80b6a6b";
    EXPECT_EQ(4u, m.edgeSteps);
    EXPECT_FLOAT_EQ(1.0f, m.realWorld);
}

TEST(RigConfigActiveMasks, UT01_MaskInvalidAfterItsMarginIsLeftOutWithAProblem)
{
    // checkRigDocument refuses this in a file; a config built in code can still hold it.
    cfg::RigConfig c = everyPrimitiveConfig();
    cfg::MaskConfig& ring = c.rigs[0].masks[2];
    ring.minorRadiusM = 0.14;
    ring.marginM = 0.01;  // 0.14 + 0.01 reaches the major radius 0.15
    const cfg::ActiveMasks active = cfg::activeMasks(c);
    ASSERT_TRUE(active.ok);
    EXPECT_EQ(nullptr, findMask(active, "ring"));
    EXPECT_EQ(6u, active.masks.size());  // the others stay
    ASSERT_EQ(1u, active.problems.size()) << srxr_config_test::joined(active.problems);
    EXPECT_NE(std::string::npos, active.problems[0].find("ring")) << active.problems[0];
}

TEST(RigConfigActiveMasks, UT01_UnknownActiveRigIsNotOkAndSaysWhy)
{
    cfg::RigConfig c = everyPrimitiveConfig();
    c.activeRig = "rig_z";
    EXPECT_EQ(nullptr, c.activeRigProfile());
    const cfg::ActiveMasks active = cfg::activeMasks(c);
    EXPECT_FALSE(active.ok);
    EXPECT_TRUE(active.masks.empty());
    EXPECT_FALSE(active.problems.empty());  // why !ok

    c.activeRig = "rig_b";
    ASSERT_NE(nullptr, c.activeRigProfile());
    EXPECT_EQ("rig_b", c.activeRigProfile()->id);
}
