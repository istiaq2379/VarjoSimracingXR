// UT-36 (proposed; not yet in the plan), M4 additions: the launcher's "Masks (rig.json)"
// panel without its UI, srxr_test_mask_logic's RigMaskPanelConfig and RigMaskEditor
// (src/frontend/Launcher/RigMaskPanelConfig.h, RigMaskEditor.h; namespace
// srxr::frontend::rigmask; milestone M4; SR-14, IF-06, IF-08).
// Written from those headers, schemas/launcher.schema.json (rigMaskPanel),
// schemas/rig.schema.json and config/launcher.json at 5cc3781; not from the .cpp files.
//
// Design points checked:
//   - rigLimitsFromSchema / embeddedRigLimits: the limits as rig.schema.json writes them;
//     a missing limit fails naming the schema path.
//   - parseRigPanelConfig: the shipped section; no section -> sectionMissing; unknown or
//     missing fields, min >= max, ranges outside the schema's limits, a hole size range
//     that is not > 0 or doesn't include 100, sizeCm.max or radiusCm.max x hole max above
//     size_m's maximum, writeIntervalMs outside 10..2000 or not an integer: refused naming
//     the field.
//   - roundTo: the double nearest the multiple, never -0, not-finite values as they are.
//   - clampToLimits: one notice per changed value naming its JSON pointer; an exclusive
//     minimum becomes min + 0.1 mm; a torus that isn't a ring is fixed margin first, then
//     the minor radius, then the major radius.
//   - RigMaskEditor: load keeps the selection by owner and id, else the first listed mask;
//     changing the fitted wheel drops a wheel mask's selection; unknown ids refused;
//     select(unknown) false; the hole size factor applies to every size slot (clamped
//     with a notice), setBaseSizeCm to one; overrides set and removed; selected-mask
//     setters false without a selection; rounding of each setter.
//   - serialiseRig refuses what the layer refuses (duplicate ids); hasJsonComments
//     ignores // and /* inside strings; layerWarnings for an enabled torus of an active
//     owner whose soft edge reaches the axis only.
//   - readRigFile: missing, loaded (comments noted), refused, unreadable;
//     writeRigFile: round trip, a conflict when the file was changed, created or deleted
//     outside, nullptr expected overwrites, a refused config writes nothing, a failing
//     replace leaves no temporary file; replaceRigWithDefaults keeps <file>.bak.

#include <gtest/gtest.h>

#include "ConfigLoader.h"
#include "EmbeddedConfig.h"
#include "JsonValue.h"
#include "RigConfig.h"
#include "RigMaskEditor.h"
#include "RigMaskPanelConfig.h"
#include "TestMaskFile.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace cfg = srxr::config;
using namespace srxr::frontend::rigmask;
namespace testmask = srxr::frontend::testmask;

#ifndef SRXR_UT36_REPO_ROOT
#error "SRXR_UT36_REPO_ROOT must be defined (tests/unit/frontend/TestMask.cmake)"
#endif

namespace
{
// A repository file with LF line endings (a Windows checkout has CRLF), so the tests'
// multi-line edits apply on every platform.
std::string readRepo(const char* relative)
{
    std::ifstream in(fs::path(SRXR_UT36_REPO_ROOT) / relative, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    std::string text = out.str(), lf;
    lf.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
        lf += text[i];
    }
    return lf;
}

std::string replaceOnce(std::string text, const std::string& from, const std::string& to, std::size_t after = 0)
{
    const std::size_t at = text.find(from, after);
    EXPECT_NE(std::string::npos, at) << "the test's edit doesn't apply: " << from;
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

// An edit inside launcher.json's rigMaskPanel section.
std::string editPanel(const std::string& launcher, const std::string& from, const std::string& to)
{
    return replaceOnce(launcher, from, to, launcher.find("\"rigMaskPanel\""));
}

bool contains(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

std::string joined(const std::vector<std::string>& lines)
{
    std::string all;
    for (const std::string& l : lines) all += l + "\n";
    return all;
}

size_t noticesNaming(const std::vector<std::string>& notices, const std::string& pointer)
{
    size_t n = 0;
    for (const std::string& s : notices) n += contains(s, pointer + ":") || contains(s, pointer + " ") ? 1 : 0;
    return n;
}

RigLimits limits()
{
    const RigLimitsResult r = embeddedRigLimits();
    EXPECT_TRUE(r.ok) << r.error;
    return r.limits;
}

cfg::RigConfig shippedRig()
{
    const cfg::json::ParseResult p = cfg::json::parse(cfg::embeddedDefault("rig.json"));
    EXPECT_TRUE(p.ok) << p.error;
    cfg::RigConfig c;
    std::string error;
    EXPECT_TRUE(cfg::rigFromJson(p.value, c, error)) << error;
    return c;
}

cfg::MaskConfig torus(const char* id, double major, double minor, double margin, bool enabled = true)
{
    cfg::MaskConfig m;
    m.id = id;
    m.enabled = enabled;
    m.shape = cfg::MaskShape::Torus;
    m.majorRadiusM = major;
    m.minorRadiusM = minor;
    m.majorSegments = 32;
    m.minorSegments = 8;
    m.marginM = margin;
    return m;
}

class TempDir
{
public:
    TempDir()
    {
        std::random_device rd;
        path_ = fs::temp_directory_path() / ("srxr-ut36-rig-" + std::to_string(rd()) + "-" + std::to_string(rd()));
        fs::create_directories(path_);
    }
    ~TempDir()
    {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

std::string slurp(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

void spit(const fs::path& file, const std::string& text)
{
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

std::vector<std::string> folderEntries(const fs::path& dir)
{
    std::vector<std::string> names;
    for (const fs::directory_entry& e : fs::directory_iterator(dir)) names.push_back(e.path().filename().string());
    return names;
}
}  // namespace

// ---- RigLimits ----------------------------------------------------------------------------

TEST(RigMaskLimits, UT36_LimitsAreRigSchemasOwn)
{
    const RigLimits l = limits();
    EXPECT_EQ(-10.0, l.positionM.min);
    EXPECT_EQ(10.0, l.positionM.max);
    EXPECT_EQ(-360.0, l.rotationDeg.min);
    EXPECT_EQ(360.0, l.rotationDeg.max);
    EXPECT_EQ(0.0, l.sizeM.min);
    EXPECT_EQ(5.0, l.sizeM.max);
    EXPECT_TRUE(l.sizeM.exclusiveMin);
    EXPECT_FALSE(l.marginM.exclusiveMin);
    EXPECT_EQ(0.0, l.marginM.min);
    EXPECT_EQ(0.5, l.marginM.max);
    EXPECT_EQ(0.0, l.softM.min);
    EXPECT_EQ(0.5, l.softM.max);
    EXPECT_EQ(0.0, l.realWorld.min);
    EXPECT_EQ(1.0, l.realWorld.max);
    EXPECT_EQ(1, l.steps.min);
    EXPECT_EQ(8, l.steps.max);
    EXPECT_EQ(3, l.segments.min);
    EXPECT_EQ(256, l.segments.max);
    // The same from the schema in the repository.
    const RigLimitsResult fromFile = rigLimitsFromSchema(readRepo("schemas/rig.schema.json"));
    ASSERT_TRUE(fromFile.ok) << fromFile.error;
    EXPECT_EQ(l.sizeM.max, fromFile.limits.sizeM.max);
}

TEST(RigMaskLimits, UT36_MissingLimitFailsNamingThePath)
{
    const std::string schema = readRepo("schemas/rig.schema.json");
    ASSERT_FALSE(schema.empty());
    struct Case {
        const char* what;
        std::string text;
        const char* named;
    };
    const std::size_t sizeDef = schema.find("\"size_m\": {\n      \"type\": \"number\"");
    const std::size_t segDef = schema.find("\"segments\": {\n      \"type\": \"integer\"");
    const std::size_t stepsDef = schema.find("\"steps\": {");
    ASSERT_NE(std::string::npos, sizeDef);
    ASSERT_NE(std::string::npos, segDef);
    ASSERT_NE(std::string::npos, stepsDef);
    const Case cases[] = {
        {"size_m maximum", replaceOnce(schema, "\"maximum\": 5,", "", sizeDef), "size_m"},
        {"segments minimum", replaceOnce(schema, "\"minimum\": 3,", "", segDef), "segments"},
        {"steps maximum as text", replaceOnce(schema, "\"maximum\": 8,", "\"maximum\": \"8\",", stepsDef), "steps"},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        const RigLimitsResult r = rigLimitsFromSchema(c.text);
        EXPECT_FALSE(r.ok);
        EXPECT_TRUE(contains(r.error, c.named)) << r.error;
    }
    EXPECT_FALSE(rigLimitsFromSchema("{ not json").ok);
    EXPECT_FALSE(rigLimitsFromSchema("{}").ok);
}

// ---- rigMaskPanel --------------------------------------------------------------------------

TEST(RigMaskPanelConfigParse, UT36_ShippedSectionReads)
{
    const RigPanelConfigResult r = parseRigPanelConfig(readRepo("config/launcher.json"), limits());
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(r.sectionMissing);
    EXPECT_EQ(100, r.config.writeIntervalMs);
    EXPECT_FLOAT_EQ(25.0f, r.config.holeScalePercent.min);
    EXPECT_FLOAT_EQ(300.0f, r.config.holeScalePercent.max);
    EXPECT_FLOAT_EQ(-150.0f, r.config.positionCm.min);
    EXPECT_FLOAT_EQ(150.0f, r.config.positionCm.max);
    EXPECT_FLOAT_EQ(-90.0f, r.config.pitchRollDeg.min);
    EXPECT_FLOAT_EQ(180.0f, r.config.yawDeg.max);
    EXPECT_FLOAT_EQ(1.0f, r.config.sizeCm.min);
    EXPECT_FLOAT_EQ(150.0f, r.config.sizeCm.max);
    EXPECT_FLOAT_EQ(0.5f, r.config.radiusCm.min);
    EXPECT_FLOAT_EQ(75.0f, r.config.radiusCm.max);
    EXPECT_FLOAT_EQ(0.0f, r.config.marginCm.min);
    EXPECT_FLOAT_EQ(10.0f, r.config.marginCm.max);
}

TEST(RigMaskPanelConfigParse, UT36_NoSectionIsSectionMissing)
{
    const std::string text = "{ \"version\": 1, \"games\": [] }";
    const RigPanelConfigResult r = parseRigPanelConfig(text, limits());
    EXPECT_FALSE(r.ok);
    EXPECT_TRUE(r.sectionMissing);
    const RigPanelConfigResult broken = parseRigPanelConfig("{ not json", limits());
    EXPECT_FALSE(broken.ok);
    EXPECT_FALSE(broken.sectionMissing);
}

TEST(RigMaskPanelConfigParse, UT36_BadSectionsAreRefusedNamingTheField)
{
    const std::string shipped = readRepo("config/launcher.json");
    ASSERT_TRUE(contains(shipped, "\"rigMaskPanel\""));
    struct Case {
        const char* what;
        std::string text;
        std::vector<const char*> named;  // the error names one of these
    };
    const Case cases[] = {
        {"unknown field in ranges", editPanel(shipped, "\"marginCm\": { \"min\": 0, \"max\": 10 }", "\"marginCm\": { \"min\": 0, \"max\": 10 }, \"colour\": { \"min\": 0, \"max\": 1 }"), {"colour"}},
        {"unknown field in a range", editPanel(shipped, "\"marginCm\": { \"min\": 0, \"max\": 10 }", "\"marginCm\": { \"min\": 0, \"max\": 10, \"step\": 1 }"), {"step"}},
        {"unknown top field", editPanel(shipped, "\"writeIntervalMs\": 100,", "\"writeIntervalMs\": 100, \"extra\": true,"), {"extra"}},
        {"missing range", editPanel(shipped, ",\n      \"marginCm\": { \"min\": 0, \"max\": 10 }", ""), {"marginCm"}},
        {"missing writeIntervalMs", editPanel(shipped, "\"writeIntervalMs\": 100,", ""), {"writeIntervalMs"}},
        {"min equal to max", editPanel(shipped, "\"positionCm\": { \"min\": -150, \"max\": 150 }", "\"positionCm\": { \"min\": 20, \"max\": 20 }"), {"positionCm"}},
        {"min above max", editPanel(shipped, "\"yawDeg\": { \"min\": -180, \"max\": 180 }", "\"yawDeg\": { \"min\": 10, \"max\": -10 }"), {"yawDeg"}},
        {"position beyond 10 m", editPanel(shipped, "\"positionCm\": { \"min\": -150, \"max\": 150 }", "\"positionCm\": { \"min\": -150, \"max\": 1001 }"), {"positionCm"}},
        {"yaw beyond 360", editPanel(shipped, "\"yawDeg\": { \"min\": -180, \"max\": 180 }", "\"yawDeg\": { \"min\": -361, \"max\": 180 }"), {"yawDeg"}},
        {"pitch beyond 360", editPanel(shipped, "\"pitchRollDeg\": { \"min\": -90, \"max\": 90 }", "\"pitchRollDeg\": { \"min\": -90, \"max\": 400 }"), {"pitchRollDeg"}},
        {"size min 0", editPanel(shipped, "\"sizeCm\": { \"min\": 1, \"max\": 150 }", "\"sizeCm\": { \"min\": 0, \"max\": 150 }"), {"sizeCm"}},
        {"radius above 5 m", editPanel(shipped, "\"radiusCm\": { \"min\": 0.5, \"max\": 75 }", "\"radiusCm\": { \"min\": 0.5, \"max\": 501 }"), {"radiusCm"}},
        {"margin above 0.5 m", editPanel(shipped, "\"marginCm\": { \"min\": 0, \"max\": 10 }", "\"marginCm\": { \"min\": 0, \"max\": 51 }"), {"marginCm"}},
        {"margin below 0", editPanel(shipped, "\"marginCm\": { \"min\": 0, \"max\": 10 }", "\"marginCm\": { \"min\": -1, \"max\": 10 }"), {"marginCm"}},
        {"hole size without 100", editPanel(shipped, "\"holeScalePercent\": { \"min\": 25, \"max\": 300 }", "\"holeScalePercent\": { \"min\": 110, \"max\": 300 }"), {"holeScalePercent"}},
        {"hole size up to 90", editPanel(shipped, "\"holeScalePercent\": { \"min\": 25, \"max\": 300 }", "\"holeScalePercent\": { \"min\": 25, \"max\": 90 }"), {"holeScalePercent"}},
        {"hole size min 0", editPanel(shipped, "\"holeScalePercent\": { \"min\": 25, \"max\": 300 }", "\"holeScalePercent\": { \"min\": 0, \"max\": 300 }"), {"holeScalePercent"}},
        {"size max x hole max above 500 cm", editPanel(shipped, "\"sizeCm\": { \"min\": 1, \"max\": 150 }", "\"sizeCm\": { \"min\": 1, \"max\": 200 }"), {"sizeCm", "holeScalePercent"}},
        {"radius max x hole max above 500 cm", editPanel(shipped, "\"radiusCm\": { \"min\": 0.5, \"max\": 75 }", "\"radiusCm\": { \"min\": 0.5, \"max\": 170 }"), {"radiusCm", "holeScalePercent"}},
        {"writeIntervalMs 9", editPanel(shipped, "\"writeIntervalMs\": 100", "\"writeIntervalMs\": 9"), {"writeIntervalMs"}},
        {"writeIntervalMs 2001", editPanel(shipped, "\"writeIntervalMs\": 100", "\"writeIntervalMs\": 2001"), {"writeIntervalMs"}},
        {"writeIntervalMs not an integer", editPanel(shipped, "\"writeIntervalMs\": 100", "\"writeIntervalMs\": 100.5"), {"writeIntervalMs"}},
        {"writeIntervalMs as text", editPanel(shipped, "\"writeIntervalMs\": 100", "\"writeIntervalMs\": \"100\""), {"writeIntervalMs"}},
        {"range as a number", editPanel(shipped, "\"marginCm\": { \"min\": 0, \"max\": 10 }", "\"marginCm\": 10"), {"marginCm"}},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        const RigPanelConfigResult r = parseRigPanelConfig(c.text, limits());
        EXPECT_FALSE(r.ok);
        EXPECT_FALSE(r.sectionMissing);
        bool named = false;
        for (const char* n : c.named) named = named || contains(r.error, n);
        EXPECT_TRUE(named) << r.error;
        EXPECT_TRUE(contains(r.error, "rigMaskPanel")) << r.error;
    }
}

TEST(RigMaskPanelConfigParse, UT36_EdgesThatAreAllowed)
{
    const std::string shipped = readRepo("config/launcher.json");
    const std::string cases[] = {
        editPanel(shipped, "\"writeIntervalMs\": 100", "\"writeIntervalMs\": 10"),
        editPanel(shipped, "\"writeIntervalMs\": 100", "\"writeIntervalMs\": 2000"),
        // sizeCm.max x hole max exactly 500 cm.
        editPanel(editPanel(shipped, "\"holeScalePercent\": { \"min\": 25, \"max\": 300 }", "\"holeScalePercent\": { \"min\": 25, \"max\": 200 }"),
            "\"sizeCm\": { \"min\": 1, \"max\": 150 }", "\"sizeCm\": { \"min\": 1, \"max\": 250 }"),
        // the hole size range ending at 100, the position range at the schema's limits.
        editPanel(shipped, "\"holeScalePercent\": { \"min\": 25, \"max\": 300 }", "\"holeScalePercent\": { \"min\": 25, \"max\": 100 }"),
        editPanel(shipped, "\"positionCm\": { \"min\": -150, \"max\": 150 }", "\"positionCm\": { \"min\": -1000, \"max\": 1000 }"),
    };
    for (const std::string& text : cases) {
        const RigPanelConfigResult r = parseRigPanelConfig(text, limits());
        EXPECT_TRUE(r.ok) << r.error;
    }
}

// ---- roundTo ---------------------------------------------------------------------------------

TEST(RigMaskRounding, UT36_RoundToGivesTheNearestDoubleAndNeverMinusZero)
{
    EXPECT_EQ(0.3512, roundTo(0.35119999, 1e-4));
    EXPECT_EQ(0.3512, roundTo(0.35124, kMetreStep));
    EXPECT_EQ(-0.3512, roundTo(-0.35119999, kMetreStep));
    EXPECT_EQ(12.35, roundTo(12.3456, kDegreeStep));
    EXPECT_EQ(0.3, roundTo(0.26, kPercentStep));
    const double z = roundTo(-0.00004, kMetreStep);
    EXPECT_EQ(0.0, z);
    EXPECT_FALSE(std::signbit(z)) << "-0";
    EXPECT_FALSE(std::signbit(roundTo(-0.0, kMetreStep)));
    EXPECT_TRUE(std::isnan(roundTo(std::numeric_limits<double>::quiet_NaN(), kMetreStep)));
    EXPECT_EQ(std::numeric_limits<double>::infinity(), roundTo(std::numeric_limits<double>::infinity(), kMetreStep));
}

// ---- clampToLimits -----------------------------------------------------------------------------

TEST(RigMaskClamp, UT36_EveryValueOutsideTheSchemaIsClampedWithANoticeNamingItsPointer)
{
    cfg::RigConfig c = shippedRig();
    ASSERT_TRUE(clampToLimits(c, limits()).empty()) << "the shipped default needs nothing";
    cfg::RigProfile& r = c.rigs[0];
    cfg::MaskConfig& box = r.masks[0];
    box.sizeM = {6.0, 0.0, -1.0};
    box.positionM = {11.0, -0.35, -12.0};
    box.rotationDeg = {-400.0, 0.0, 361.0};
    box.marginM = 0.6;
    box.softM = 0.7;
    box.realWorld = 1.2;
    r.edges.softM = 0.6;
    r.edges.steps = 9;
    r.realWorld = -0.1;
    cfg::MaskConfig& rim = r.wheels[0].masks[0];
    rim.majorSegments = 2;
    rim.minorSegments = 300;
    const std::vector<std::string> notices = clampToLimits(c, limits());
    EXPECT_EQ(5.0, box.sizeM[0]);
    EXPECT_NEAR(0.0001, box.sizeM[1], 1e-15);
    EXPECT_NEAR(0.0001, box.sizeM[2], 1e-15);
    EXPECT_EQ(10.0, box.positionM[0]);
    EXPECT_EQ(-10.0, box.positionM[2]);
    EXPECT_EQ(-360.0, box.rotationDeg[0]);
    EXPECT_EQ(360.0, box.rotationDeg[2]);
    EXPECT_EQ(0.5, box.marginM);
    EXPECT_EQ(0.5, *box.softM);
    EXPECT_EQ(1.0, *box.realWorld);
    EXPECT_EQ(0.5, r.edges.softM);
    EXPECT_EQ(8, r.edges.steps);
    EXPECT_EQ(0.0, r.realWorld);
    EXPECT_EQ(3, rim.majorSegments);
    EXPECT_EQ(256, rim.minorSegments);
    // The rim has no soft_m, so the rig's clamped soft edge (0.5) counts for it: 0.02 + 0.01 + 0.5
    // is no ring under 0.15, so margin 0, then minor at its floor, then major = minor + soft + step.
    EXPECT_EQ(0.0, rim.marginM);
    EXPECT_NEAR(kInsideStepM, rim.minorRadiusM, 1e-12);
    EXPECT_NEAR(kInsideStepM + 0.5 + kInsideStepM, rim.majorRadiusM, 1e-12);
    const char* const pointers[] = {"/rigs/0/masks/0/size_m/0", "/rigs/0/masks/0/size_m/1", "/rigs/0/masks/0/size_m/2", "/rigs/0/masks/0/position_m/0",
        "/rigs/0/masks/0/position_m/2", "/rigs/0/masks/0/rotation_deg/0", "/rigs/0/masks/0/rotation_deg/2", "/rigs/0/masks/0/margin_m",
        "/rigs/0/masks/0/soft_m", "/rigs/0/masks/0/real_world", "/rigs/0/edges/soft_m", "/rigs/0/edges/steps", "/rigs/0/real_world",
        "/rigs/0/wheels/0/masks/0/major_segments", "/rigs/0/wheels/0/masks/0/minor_segments", "/rigs/0/wheels/0/masks/0/margin_m",
        "/rigs/0/wheels/0/masks/0/minor_radius_m", "/rigs/0/wheels/0/masks/0/major_radius_m"};
    for (const char* p : pointers) EXPECT_EQ(1u, noticesNaming(notices, p)) << p << "\n" << joined(notices);
    EXPECT_EQ(sizeof(pointers) / sizeof(pointers[0]), notices.size()) << joined(notices);
    // The clamped config is one the layer takes.
    RigFileChecker checker;
    ASSERT_TRUE(checker.ok()) << checker.error();
    const Serialised s = serialiseRig(c, checker);
    EXPECT_TRUE(s.ok) << s.error;
}

TEST(RigMaskClamp, UT36_TorusIsFixedMarginFirstThenMinorThenMajor)
{
    struct Case {
        const char* what;
        double major, minor, margin;
        double wantMajor, wantMinor, wantMargin;
        const char* changed;  // the pointer suffix that must be named
    };
    const Case cases[] = {
        {"margin shrinks", 0.15, 0.14, 0.02, 0.15, 0.14, 0.15 - 0.14 - kInsideStepM, "margin_m"},
        {"margin 0, then minor", 0.15, 0.15, 0.01, 0.15, 0.15 - kInsideStepM, 0.0, "minor_radius_m"},
        {"then major", 0.0001, 0.0001, 0.0, 0.0001 + 0.0 + kInsideStepM, 0.0001, 0.0, "major_radius_m"},
    };
    for (const Case& k : cases) {
        SCOPED_TRACE(k.what);
        cfg::RigConfig c = shippedRig();
        c.rigs[0].wheels[0].masks[0] = torus("rim", k.major, k.minor, k.margin);
        const std::vector<std::string> notices = clampToLimits(c, limits());
        const cfg::MaskConfig& t = c.rigs[0].wheels[0].masks[0];
        EXPECT_NEAR(k.wantMajor, t.majorRadiusM, 1e-12);
        EXPECT_NEAR(k.wantMinor, t.minorRadiusM, 1e-12);
        EXPECT_NEAR(k.wantMargin, t.marginM, 1e-12);
        EXPECT_LT(t.minorRadiusM + t.marginM, t.majorRadiusM);
        EXPECT_GE(noticesNaming(notices, std::string("/rigs/0/wheels/0/masks/0/") + k.changed), 1u) << joined(notices);
        std::string error;
        const cfg::json::ParseResult p = cfg::json::parse(cfg::rigToJson(c));
        ASSERT_TRUE(p.ok);
        EXPECT_TRUE(cfg::checkRigDocument(p.value, error)) << error;
    }
}

// ---- RigMaskEditor ---------------------------------------------------------------------------

namespace
{
// The shipped rig with a second wheel and two masks on wheel_1 (hub before rim).
cfg::RigConfig editorRig()
{
    cfg::RigConfig c = shippedRig();
    cfg::RigProfile& r = c.rigs[0];
    cfg::DeviceConfig w2;
    w2.id = "wheel_2";
    w2.masks.push_back(torus("rim2", 0.16, 0.02, 0.0));
    r.wheels.push_back(w2);
    return c;
}

const MaskListEntry* entryWithId(const std::vector<MaskListEntry>& list, const std::string& id)
{
    for (const MaskListEntry& e : list) {
        if (e.id == id) return &e;
    }
    return nullptr;
}
}  // namespace

TEST(RigMaskEditorEdits, UT36_LoadSelectsTheFirstListedMaskAndKeepsASelectionByOwnerAndId)
{
    RigMaskEditor editor(limits());
    editor.load(editorRig());
    ASSERT_TRUE(editor.selected().has_value());
    EXPECT_EQ(cfg::MaskOwner::Rig, editor.selected()->owner);
    ASSERT_NE(nullptr, editor.selectedMask());
    EXPECT_EQ("test_box", editor.selectedMask()->id);
    EXPECT_DOUBLE_EQ(100.0, editor.scalePercent());
    EXPECT_NEAR(60.0, editor.baseSizeCm(0), 1e-9);

    const std::vector<MaskListEntry> list = listMasks(editor.config());
    const MaskListEntry* rim = entryWithId(list, "rim");
    ASSERT_NE(nullptr, rim);
    ASSERT_TRUE(editor.select(rim->ref));
    EXPECT_EQ("rim", editor.selectedMask()->id);
    ASSERT_TRUE(editor.setScalePercent(150));

    // The file changes: a new mask before the rim on wheel_1. The selection follows the rim.
    cfg::RigConfig changed = editorRig();
    cfg::MaskConfig hub = torus("hub", 0.05, 0.01, 0.0);
    changed.rigs[0].wheels[0].masks.insert(changed.rigs[0].wheels[0].masks.begin(), hub);
    editor.load(changed);
    ASSERT_TRUE(editor.selected().has_value());
    EXPECT_EQ(cfg::MaskOwner::Wheel, editor.selected()->owner);
    EXPECT_EQ(1u, editor.selected()->mask);
    EXPECT_EQ("rim", editor.selectedMask()->id);
    EXPECT_DOUBLE_EQ(100.0, editor.scalePercent()) << "load puts the factor back to 100 %";

    // The rim gone: the first listed mask.
    cfg::RigConfig without = editorRig();
    without.rigs[0].wheels[0].masks.clear();
    editor.load(without);
    ASSERT_NE(nullptr, editor.selectedMask());
    EXPECT_EQ("test_box", editor.selectedMask()->id);

    EXPECT_FALSE(editor.select(MaskRef{cfg::MaskOwner::ButtonBox, 9}));
}

TEST(RigMaskEditorEdits, UT36_ChangingTheFittedWheelDropsItsMaskSelection)
{
    RigMaskEditor editor(limits());
    editor.load(editorRig());
    const std::vector<MaskListEntry> list = listMasks(editor.config());
    const MaskListEntry* rim = entryWithId(list, "rim");
    ASSERT_NE(nullptr, rim);
    ASSERT_TRUE(editor.select(rim->ref));
    EXPECT_FALSE(editor.setActiveWheel(std::string("wheel_9"))) << "unknown id";
    EXPECT_FALSE(editor.setActiveWheel(std::string("wheel_1"))) << "no change";
    EXPECT_EQ("rim", editor.selectedMask()->id);
    ASSERT_TRUE(editor.setActiveWheel(std::string("wheel_2")));
    ASSERT_TRUE(editor.activeRig()->activeWheel.has_value());
    EXPECT_EQ("wheel_2", *editor.activeRig()->activeWheel);
    ASSERT_NE(nullptr, editor.selectedMask());
    EXPECT_EQ("test_box", editor.selectedMask()->id) << "the first listed mask";
    ASSERT_TRUE(editor.setActiveWheel(std::nullopt));
    EXPECT_FALSE(editor.activeRig()->activeWheel.has_value());
    const std::vector<MaskListEntry> after = listMasks(editor.config());
    EXPECT_EQ(nullptr, entryWithId(after, "rim2")) << "no wheel fitted: no wheel masks listed";

    EXPECT_FALSE(editor.setActiveButtonBox(std::string("box_9")));
    ASSERT_TRUE(editor.setActiveButtonBox(std::nullopt));
    EXPECT_FALSE(editor.activeRig()->activeButtonBox.has_value());
    EXPECT_TRUE(editor.setActiveButtonBox(std::string("box_1")));
}

TEST(RigMaskEditorEdits, UT36_HoleSizeScalesEverySlotAndBaseSizeOneSlot)
{
    RigMaskEditor editor(limits());
    editor.load(shippedRig());  // test_box 0.6 x 0.35 x 0.4
    ASSERT_TRUE(editor.setScalePercent(200));
    const cfg::MaskConfig* box = editor.selectedMask();
    ASSERT_NE(nullptr, box);
    EXPECT_EQ(1.2, box->sizeM[0]);
    EXPECT_EQ(0.7, box->sizeM[1]);
    EXPECT_EQ(0.8, box->sizeM[2]);
    EXPECT_TRUE(editor.notices().empty());
    // 1000 %: the width would be 6 m, clamped to 5 with a notice; the others fit.
    ASSERT_TRUE(editor.setScalePercent(1000));
    box = editor.selectedMask();
    EXPECT_EQ(5.0, box->sizeM[0]);
    EXPECT_EQ(3.5, box->sizeM[1]);
    EXPECT_EQ(4.0, box->sizeM[2]);
    EXPECT_EQ(1u, noticesNaming(editor.notices(), "/rigs/0/masks/0/size_m/0")) << joined(editor.notices());
    ASSERT_TRUE(editor.setScalePercent(100));
    // One slot's base size.
    ASSERT_TRUE(editor.setBaseSizeCm(1, 50));
    box = editor.selectedMask();
    EXPECT_EQ(0.6, box->sizeM[0]);
    EXPECT_EQ(0.5, box->sizeM[1]);
    EXPECT_EQ(0.4, box->sizeM[2]);
    EXPECT_NEAR(50.0, editor.baseSizeCm(1), 1e-9);
    ASSERT_TRUE(editor.setScalePercent(50));
    EXPECT_EQ(0.25, editor.selectedMask()->sizeM[1]);
    EXPECT_FALSE(editor.setBaseSizeCm(3, 10)) << "a box has 3 slots";
    EXPECT_EQ(3, sizeSlotCount(cfg::MaskShape::Box));
    EXPECT_EQ(2, sizeSlotCount(cfg::MaskShape::Cylinder));
    EXPECT_EQ(2, sizeSlotCount(cfg::MaskShape::Torus));
}

TEST(RigMaskEditorEdits, UT36_SettersRoundAndOverridesComeAndGo)
{
    RigMaskEditor editor(limits());
    editor.load(shippedRig());
    ASSERT_TRUE(editor.setPositionCm(0, 12.34567));
    EXPECT_EQ(0.1235, editor.selectedMask()->positionM[0]);
    EXPECT_FALSE(editor.setPositionCm(3, 1.0));
    ASSERT_TRUE(editor.setRotationDeg(1, 12.3456));
    EXPECT_EQ(12.35, editor.selectedMask()->rotationDeg[1]);
    ASSERT_TRUE(editor.setMarginCm(1.234));
    EXPECT_EQ(0.0123, editor.selectedMask()->marginM);
    EXPECT_FALSE(editor.setSegments(0, 12)) << "a box has no facets";

    ASSERT_TRUE(editor.setSoftOverrideCm(3.0));
    ASSERT_TRUE(editor.selectedMask()->softM.has_value());
    EXPECT_EQ(0.03, *editor.selectedMask()->softM);
    ASSERT_TRUE(editor.setBlendOverridePercent(50.0));
    ASSERT_TRUE(editor.selectedMask()->realWorld.has_value());
    EXPECT_EQ(0.5, *editor.selectedMask()->realWorld);
    ASSERT_TRUE(editor.setSoftOverrideCm(std::nullopt));
    ASSERT_TRUE(editor.setBlendOverridePercent(std::nullopt));
    EXPECT_FALSE(editor.selectedMask()->softM.has_value());
    EXPECT_FALSE(editor.selectedMask()->realWorld.has_value());
    // Off means the key is left out of the file.
    RigFileChecker checker;
    const Serialised s = serialiseRig(editor.config(), checker);
    ASSERT_TRUE(s.ok) << s.error;
    const std::size_t box = s.text.find("\"test_box\"");
    const std::size_t end = s.text.find('}', box);
    ASSERT_NE(std::string::npos, box);
    EXPECT_EQ(std::string::npos, s.text.substr(box, end - box).find("soft_m")) << s.text;
    EXPECT_EQ(std::string::npos, s.text.substr(box, end - box).find("real_world")) << s.text;

    // The rig's values.
    ASSERT_TRUE(editor.setRigSoftCm(1.0));
    EXPECT_EQ(0.01, editor.activeRig()->edges.softM);
    ASSERT_TRUE(editor.setRigBlendPercent(50.0));
    EXPECT_EQ(0.5, editor.activeRig()->realWorld);
    ASSERT_TRUE(editor.setRigSteps(9));
    EXPECT_EQ(8, editor.activeRig()->edges.steps);
    EXPECT_EQ(1u, noticesNaming(editor.notices(), "/rigs/0/edges/steps")) << joined(editor.notices());

    // A torus's facets, clamped.
    const std::vector<MaskListEntry> list = listMasks(editor.config());
    const MaskListEntry* rim = entryWithId(list, "rim");
    ASSERT_NE(nullptr, rim);
    ASSERT_TRUE(editor.select(rim->ref));
    ASSERT_TRUE(editor.setSegments(1, 2));
    EXPECT_EQ(3, editor.selectedMask()->minorSegments);
    EXPECT_EQ(1u, noticesNaming(editor.notices(), "/rigs/0/wheels/0/masks/0/minor_segments")) << joined(editor.notices());
    ASSERT_TRUE(editor.setEnabled(rim->ref, true));
    EXPECT_TRUE(editor.selectedMask()->enabled);
}

TEST(RigMaskEditorEdits, UT36_SelectedMaskSettersAreFalseWithoutASelection)
{
    cfg::RigConfig c = shippedRig();
    c.rigs[0].masks.clear();
    c.rigs[0].wheels.clear();
    c.rigs[0].buttonBoxes.clear();
    c.rigs[0].activeWheel.reset();
    c.rigs[0].activeButtonBox.reset();
    RigMaskEditor editor(limits());
    editor.load(c);
    EXPECT_FALSE(editor.selected().has_value());
    EXPECT_EQ(nullptr, editor.selectedMask());
    EXPECT_FALSE(editor.setPositionCm(0, 1.0));
    EXPECT_FALSE(editor.setRotationDeg(0, 1.0));
    EXPECT_FALSE(editor.setBaseSizeCm(0, 10.0));
    EXPECT_FALSE(editor.setScalePercent(120.0));
    EXPECT_FALSE(editor.setMarginCm(1.0));
    EXPECT_FALSE(editor.setSegments(0, 12));
    EXPECT_FALSE(editor.setSoftOverrideCm(1.0));
    EXPECT_FALSE(editor.setBlendOverridePercent(50.0));
    EXPECT_EQ(0.0, editor.baseSizeCm(0));
    EXPECT_TRUE(editor.setRigSteps(5)) << "the rig's own values need no selection";
}

// ---- Checks --------------------------------------------------------------------------------

TEST(RigMaskChecks, UT36_SerialiseRigRefusesWhatTheLayerRefuses)
{
    RigFileChecker checker;
    ASSERT_TRUE(checker.ok()) << checker.error();
    const Serialised good = serialiseRig(shippedRig(), checker);
    ASSERT_TRUE(good.ok) << good.error;
    EXPECT_EQ(cfg::rigToJson(shippedRig()), good.text);
    cfg::RigConfig dup = shippedRig();
    dup.rigs[0].masks.push_back(dup.rigs[0].masks[0]);
    const Serialised refused = serialiseRig(dup, checker);
    EXPECT_FALSE(refused.ok);
    EXPECT_TRUE(contains(refused.error, "/rigs/0/masks/1/id")) << refused.error;
    std::string error;
    EXPECT_FALSE(checker.check("{", error));
    cfg::RigConfig parsed;
    EXPECT_TRUE(checker.parse(good.text, parsed, error)) << error;
    EXPECT_TRUE(parsed == shippedRig());
}

TEST(RigMaskChecks, UT36_HasJsonCommentsIgnoresSlashesInStrings)
{
    EXPECT_FALSE(hasJsonComments("{ \"a\": \"http://x/y\" }"));
    EXPECT_FALSE(hasJsonComments("{ \"a\": \"/* not */\" }"));
    EXPECT_FALSE(hasJsonComments("{ \"a\": \"q\\\"//\" }"));
    EXPECT_FALSE(hasJsonComments(cfg::embeddedDefault("rig.json")));
    EXPECT_TRUE(hasJsonComments("{ \"a\": 1 // why\n}"));
    EXPECT_TRUE(hasJsonComments("/* head */ { }"));
    EXPECT_TRUE(hasJsonComments("{ \"a\": \"x\" /* after a string */ }"));
}

TEST(RigMaskChecks, UT36_LayerWarningsForAMaskLeftOutAfterItsMargin)
{
    // layerWarnings gives activeMasks' problems only (RigMaskEditor.h). A torus whose soft
    // edge closes its ring is refused by checkRigDocument and prevented by the editor
    // (80b6a6b), so it is no warning any more.
    cfg::RigConfig c = shippedRig();
    cfg::MaskConfig rim = torus("rim", 0.15, 0.02, 0.01, true);
    rim.softM = 0.12;  // 0.02 + 0.01 + 0.12 = 0.15: soft edge reaches the axis
    c.rigs[0].wheels[0].masks[0] = rim;
    EXPECT_TRUE(layerWarnings(c).empty()) << joined(layerWarnings(c));
    // Minor + margin reaching the major radius leaves the mask out: one warning naming it.
    c.rigs[0].wheels[0].masks[0] = torus("rim", 0.15, 0.14, 0.01, true);
    std::vector<std::string> w = layerWarnings(c);
    ASSERT_EQ(1u, w.size()) << joined(w);
    EXPECT_TRUE(contains(w[0], "rim")) << w[0];
    EXPECT_TRUE(contains(w[0], "left out")) << w[0];
    // Just below (0.13 + 0.01 < 0.15): no warning.
    c.rigs[0].wheels[0].masks[0].minorRadiusM = 0.13;
    EXPECT_TRUE(layerWarnings(c).empty()) << joined(layerWarnings(c));
    c.rigs[0].wheels[0].masks[0].minorRadiusM = 0.14;
    // Disabled, or on a wheel that isn't fitted: no warning.
    c.rigs[0].wheels[0].masks[0].enabled = false;
    EXPECT_TRUE(layerWarnings(c).empty()) << joined(layerWarnings(c));
    c.rigs[0].wheels[0].masks[0].enabled = true;
    c.rigs[0].activeWheel.reset();
    EXPECT_TRUE(layerWarnings(c).empty()) << joined(layerWarnings(c));
}

// ---- Files -------------------------------------------------------------------------------------

namespace
{
cfg::FileReader readerOf(cfg::FileRead::Status status, const std::string& text = "", const std::string& error = "")
{
    return [=](const fs::path&) {
        cfg::FileRead r;
        r.status = status;
        r.text = text;
        r.error = error;
        return r;
    };
}
}  // namespace

TEST(RigMaskFiles, UT36_ReadRigFileFourStates)
{
    RigFileChecker checker;
    const fs::path file = fs::path("ut") / "rig.json";
    const RigFileRead missing = readRigFile(file, checker, readerOf(cfg::FileRead::Status::Missing));
    EXPECT_EQ(FileState::Missing, missing.state);
    EXPECT_TRUE(missing.config == shippedRig());
    EXPECT_STREQ("missing", toString(FileState::Missing));

    const std::string withComment = "// mine\n" + cfg::rigToJson(shippedRig());
    const RigFileRead loaded = readRigFile(file, checker, readerOf(cfg::FileRead::Status::Ok, withComment));
    EXPECT_EQ(FileState::Loaded, loaded.state);
    EXPECT_TRUE(loaded.hasComments);
    EXPECT_EQ(withComment, loaded.text);
    EXPECT_TRUE(loaded.config == shippedRig());

    const std::string bad = replaceOnce(cfg::rigToJson(shippedRig()), "\"enabled\": true", "\"enabled\": 1");
    const RigFileRead refused = readRigFile(file, checker, readerOf(cfg::FileRead::Status::Ok, bad));
    EXPECT_EQ(FileState::Refused, refused.state);
    EXPECT_TRUE(contains(refused.error, "/rigs/0/masks/0/enabled")) << refused.error;
    EXPECT_EQ(bad, refused.text);

    const RigFileRead unreadable = readRigFile(file, checker, readerOf(cfg::FileRead::Status::Failed, "", "UT-36 locked"));
    EXPECT_EQ(FileState::Unreadable, unreadable.state);
    EXPECT_TRUE(contains(unreadable.error, "UT-36 locked")) << unreadable.error;
    EXPECT_STREQ("unreadable", toString(FileState::Unreadable));
}

TEST(RigMaskFiles, UT36_WriteRigFileRoundTripsAndRefusesConflicts)
{
    TempDir dir;
    const fs::path file = dir.path() / "rig.json";
    RigFileChecker checker;
    RigMaskEditor editor(limits());
    editor.load(shippedRig());
    ASSERT_TRUE(editor.setScalePercent(120));

    // No file, expected none: written; read back identical.
    DiskState none;
    RigWriteResult w = writeRigFile(file, editor.config(), checker, testmask::replaceFileStd, &none);
    ASSERT_TRUE(w.ok) << w.error;
    EXPECT_EQ(w.text, slurp(file));
    RigFileRead back = readRigFile(file, checker);
    EXPECT_EQ(FileState::Loaded, back.state);
    EXPECT_TRUE(back.config == editor.config());

    // Changed outside since: conflict, file left as it is.
    DiskState expected{true, w.text};
    spit(file, w.text + " ");
    ASSERT_TRUE(editor.setScalePercent(130));
    w = writeRigFile(file, editor.config(), checker, testmask::replaceFileStd, &expected);
    EXPECT_FALSE(w.ok);
    EXPECT_TRUE(w.conflict);
    EXPECT_EQ(expected.text + " ", slurp(file));

    // Deleted outside: conflict, nothing created.
    fs::remove(file);
    w = writeRigFile(file, editor.config(), checker, testmask::replaceFileStd, &expected);
    EXPECT_TRUE(w.conflict);
    EXPECT_FALSE(fs::exists(file));

    // Created outside while the panel thought there was none: conflict.
    spit(file, "{}");
    w = writeRigFile(file, editor.config(), checker, testmask::replaceFileStd, &none);
    EXPECT_TRUE(w.conflict);
    EXPECT_EQ("{}", slurp(file));

    // Without expected: overwritten.
    w = writeRigFile(file, editor.config(), checker, testmask::replaceFileStd, nullptr);
    ASSERT_TRUE(w.ok) << w.error;
    EXPECT_EQ(w.text, slurp(file));

    // As expected: written.
    DiskState now{true, w.text};
    ASSERT_TRUE(editor.setScalePercent(90));
    w = writeRigFile(file, editor.config(), checker, testmask::replaceFileStd, &now);
    ASSERT_TRUE(w.ok) << w.error;
    EXPECT_TRUE(readRigFile(file, checker).config == editor.config());

    // A config the layer would refuse: nothing written.
    const std::string before = slurp(file);
    cfg::RigConfig dup = editor.config();
    dup.rigs[0].masks.push_back(dup.rigs[0].masks[0]);
    w = writeRigFile(file, dup, checker, testmask::replaceFileStd, nullptr);
    EXPECT_FALSE(w.ok);
    EXPECT_TRUE(w.refused);
    EXPECT_EQ(before, slurp(file));
    EXPECT_EQ((std::vector<std::string>{"rig.json"}), folderEntries(dir.path()));
}

TEST(RigMaskFiles, UT36_FailingReplaceLeavesTheFileAndNoTemporaryFile)
{
    TempDir dir;
    const fs::path file = dir.path() / "rig.json";
    spit(file, "old");
    RigFileChecker checker;
    const testmask::ReplaceFileFn failing = [](const fs::path&, const fs::path&, std::string& error) {
        error = "UT-36 replace failed";
        return false;
    };
    const RigWriteResult w = writeRigFile(file, shippedRig(), checker, failing, nullptr);
    EXPECT_FALSE(w.ok);
    EXPECT_FALSE(w.conflict);
    EXPECT_FALSE(w.refused);
    EXPECT_TRUE(contains(w.error, "UT-36 replace failed")) << w.error;
    EXPECT_EQ("old", slurp(file));
    EXPECT_EQ((std::vector<std::string>{"rig.json"}), folderEntries(dir.path()));
}

TEST(RigMaskFiles, UT36_ReplaceWithDefaultsKeepsABackup)
{
    TempDir dir;
    const fs::path file = dir.path() / "rig.json";
    const std::string broken = "{ \"version\": 1, broken \xC3\xA9\r\n";
    spit(file, broken);
    const RigReplaceResult r = replaceRigWithDefaults(file, testmask::replaceFileStd);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(fs::path(file.string() + ".bak"), r.backup);
    EXPECT_EQ(broken, slurp(r.backup));
    EXPECT_EQ(std::string(cfg::embeddedDefault("rig.json")), slurp(file));
    EXPECT_EQ(r.text, slurp(file));

    // No file: the default, no backup.
    TempDir empty;
    const fs::path fresh = empty.path() / "rig.json";
    const RigReplaceResult n = replaceRigWithDefaults(fresh, testmask::replaceFileStd);
    ASSERT_TRUE(n.ok) << n.error;
    EXPECT_TRUE(n.backup.empty());
    EXPECT_EQ(std::string(cfg::embeddedDefault("rig.json")), slurp(fresh));

    // A file that can't be read is left alone.
    TempDir locked;
    const fs::path keep = locked.path() / "rig.json";
    spit(keep, "mine");
    const RigReplaceResult u = replaceRigWithDefaults(keep, testmask::replaceFileStd, readerOf(cfg::FileRead::Status::Failed, "", "UT-36 locked"));
    EXPECT_FALSE(u.ok);
    EXPECT_EQ("mine", slurp(keep));
    EXPECT_FALSE(fs::exists(keep.string() + ".bak"));
}
