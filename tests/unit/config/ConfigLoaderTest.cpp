// UT-02 ConfigLoader: "Load a file that isn't valid JSON" -> "Error logged, last good
// config kept".
// UT-18 ConfigLoader: "Load a file that breaks its schema" -> "Refused; the error names
// the field".
//
// Written from src/config/ConfigLoader/ConfigLoader.h, Json/JsonSchema.h, Json/JsonValue.h,
// EmbeddedConfig/EmbeddedConfig.h, RigConfig/RigConfig.h (checkRigDocument),
// src/config/README.md and schemas/rig.schema.json at 1bf6684; not from the .cpp files.
// Design points checked:
//   UT-02: not JSON -> refused, error with the file name and line and column, a log line;
//          in use afterwards the last good config of the file, else the built-in default;
//          missing file -> the built-in default (not accepted, no refusal); unreadable
//          file -> refused, the reason in the error, last good kept; an unregistered name
//          refused; JsonValue's own refusals (duplicate names, trailing text, too deep,
//          over 1 MiB) count as not JSON; a BOM and // and /* */ comments are allowed.
//   UT-18: a file that breaks the schema is refused, the error names the file and the
//          field as a JSON pointer with "(line L column C)" of the value (a missing field:
//          the object that lacks it), last good kept: wrong type, out of range, missing
//          required, extra property, another shape's sizes, bad enum, newer version;
//          RigConfig's extra checks (duplicate rig, wheel and mask ids, unknown active
//          ids, a torus whose minor_radius_m + margin_m reaches major_radius_m) named the
//          same way; a schema with an unknown keyword (or a $ref to nothing) refused when
//          it is loaded, and registerFile refuses it and a default that breaks it; the
//          embedded schema and default are byte for byte schemas/rig.schema.json and
//          config/rig.json, and the shipped default passes its own schema.

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "ConfigLoader.h"
#include "ConfigTestSupport.hpp"
#include "EmbeddedConfig.h"
#include "JsonSchema.h"
#include "JsonValue.h"
#include "RigConfig.h"

namespace cfg = srxr::config;
namespace json = srxr::config::json;
using srxr_config_test::FakeDisk;
using srxr_config_test::positionAfter;
using srxr_config_test::positionOf;
using srxr_config_test::positionText;
using srxr_config_test::replaceOnce;

namespace
{
class ConfigLoaderRig : public ::testing::Test
{
protected:
    void SetUp() override
    {
        std::string error;
        ASSERT_TRUE(cfg::registerRigFile(m_loader, error)) << error;
        m_shipped = srxr_config_test::shippedRigJson();
        ASSERT_FALSE(m_shipped.empty());
    }

    std::filesystem::path rigPath() const { return srxr_config_test::absoluteTestFolder() / "rig.json"; }
    void putFile(const std::string& text) { m_disk.files[rigPath()] = text; }

    // A good file different from the default: the test box 0.7 m wide.
    std::string goodEditedFile() const { return replaceOnce(m_shipped, "\"size_m\": [0.6, 0.35, 0.4]", "\"size_m\": [0.7, 0.35, 0.4]"); }

    // The first rig mask's size_m[0] in the document in use.
    double firstBoxWidth(const std::shared_ptr<const json::Value>& doc)
    {
        if (!doc) return -1.0;
        const json::Value* rigs = doc->find("rigs");
        if (rigs == nullptr || rigs->items.empty()) return -1.0;
        const json::Value* masks = rigs->items[0].find("masks");
        if (masks == nullptr || masks->items.empty()) return -1.0;
        const json::Value* size = masks->items[0].find("size_m");
        if (size == nullptr || size->items.size() != 3) return -1.0;
        return size->items[0].number;
    }

    // Loads text as rig.json and expects a refusal whose error names the field at that
    // position; the document in use stays what it was.
    void expectRefused(const std::string& text, const std::string& pointer, const srxr_config_test::TextPosition& at, const char* what)
    {
        SCOPED_TRACE(what);
        ASSERT_NE(0u, at.line) << "the test's position marker isn't in the text";
        const std::shared_ptr<const json::Value> before = m_loader.current(cfg::kRigFileName);
        putFile(text);
        const cfg::LoadResult r = m_loader.load(cfg::kRigFileName);
        EXPECT_FALSE(r.accepted);
        EXPECT_NE(cfg::Source::File, r.source);
        EXPECT_NE(std::string::npos, r.error.find("rig.json")) << r.error;
        const std::string named = pointer + " " + positionText(at);
        EXPECT_NE(std::string::npos, r.error.find(named)) << "expected '" << named << "' in: " << r.error;
        EXPECT_FALSE(r.logLines.empty());
        bool logged = false;
        for (const std::string& l : r.logLines) logged = logged || l.find(pointer) != std::string::npos;
        EXPECT_TRUE(logged) << srxr_config_test::joined(r.logLines);
        EXPECT_EQ(before, m_loader.current(cfg::kRigFileName)) << "the document in use changed";
        EXPECT_EQ(before, r.config);
        // check() refuses it the same way without touching what is in use.
        const cfg::LoadResult c = m_loader.check(cfg::kRigFileName, text);
        EXPECT_FALSE(c.accepted);
        EXPECT_NE(std::string::npos, c.error.find(named)) << c.error;
    }

    FakeDisk m_disk;
    cfg::ConfigLoader m_loader{srxr_config_test::absoluteTestFolder(), m_disk.reader()};
    std::string m_shipped;
};
}  // namespace

// --- UT-02: not JSON, missing, unreadable ---------------------------------------------------------

TEST_F(ConfigLoaderRig, UT02_NotJsonBeforeAnyGoodFileKeepsTheBuiltInDefault)
{
    const std::string broken = replaceOnce(m_shipped, "\"version\": 1,", "\"version\": 1");  // a missing comma
    putFile(broken);
    const cfg::LoadResult r = m_loader.load(cfg::kRigFileName);
    EXPECT_FALSE(r.accepted);
    EXPECT_EQ(cfg::Source::BuiltInDefault, r.source);
    ASSERT_TRUE(r.config != nullptr);
    EXPECT_DOUBLE_EQ(0.6, firstBoxWidth(r.config));
    EXPECT_NE(std::string::npos, r.error.find("rig.json")) << r.error;
    // Where the parser stopped: the next member, line 4 ("active_rig").
    const srxr_config_test::TextPosition next = positionOf(broken, "\"active_rig\"");
    EXPECT_NE(std::string::npos, r.error.find("line " + std::to_string(next.line) + " column ")) << r.error;
    EXPECT_FALSE(r.logLines.empty());
    bool logged = false;
    for (const std::string& l : r.logLines) logged = logged || (l.find("rig.json") != std::string::npos && l.find("line ") != std::string::npos);
    EXPECT_TRUE(logged) << "no log line names the file and the line:\n" << srxr_config_test::joined(r.logLines);
    EXPECT_EQ(r.config, m_loader.current(cfg::kRigFileName));
}

TEST_F(ConfigLoaderRig, UT02_NotJsonAfterAGoodFileKeepsTheLastGoodOne)
{
    putFile(goodEditedFile());
    const cfg::LoadResult good = m_loader.load(cfg::kRigFileName);
    ASSERT_TRUE(good.accepted) << good.error;
    EXPECT_EQ(cfg::Source::File, good.source);
    EXPECT_EQ("", good.error);
    EXPECT_DOUBLE_EQ(0.7, firstBoxWidth(good.config));

    const char* const notJson[] = {
        "",
        "   ",
        "{",
        "{ \"version\": 1, }",
        "[1, 2",
        "{ \"version\": 01 }",
        "{ \"a\": \"unterminated }",
        "{ \"version\": 1 } trailing",
        "{ \"version\": 1, \"version\": 1, \"active_rig\": \"rig_a\", \"rigs\": [] }",  // duplicate name
        "{ \"version\": 1e999 }",                                                 // out of double range
        "nul",
    };
    for (const char* text : notJson) {
        SCOPED_TRACE(text);
        putFile(text);
        const cfg::LoadResult r = m_loader.load(cfg::kRigFileName);
        EXPECT_FALSE(r.accepted);
        EXPECT_EQ(cfg::Source::LastGood, r.source);
        EXPECT_DOUBLE_EQ(0.7, firstBoxWidth(r.config));
        EXPECT_FALSE(r.error.empty());
        EXPECT_FALSE(r.logLines.empty());
        EXPECT_DOUBLE_EQ(0.7, firstBoxWidth(m_loader.current(cfg::kRigFileName)));
    }
    // Nesting over 64 and a file over 1 MiB are not JSON either.
    putFile(std::string(65, '[') + std::string(65, ']'));
    EXPECT_EQ(cfg::Source::LastGood, m_loader.load(cfg::kRigFileName).source);
    putFile("{\"$schema\": \"" + std::string(json::kMaxDocumentBytes, 'x') + "\"}");
    EXPECT_EQ(cfg::Source::LastGood, m_loader.load(cfg::kRigFileName).source);

    // A good file again is taken.
    putFile(m_shipped);
    const cfg::LoadResult back = m_loader.load(cfg::kRigFileName);
    EXPECT_TRUE(back.accepted) << back.error;
    EXPECT_DOUBLE_EQ(0.6, firstBoxWidth(back.config));
}

TEST_F(ConfigLoaderRig, UT02_MissingFileMeansTheBuiltInDefault)
{
    const cfg::LoadResult r = m_loader.load(cfg::kRigFileName);
    EXPECT_FALSE(r.accepted);
    EXPECT_EQ(cfg::Source::BuiltInDefault, r.source);
    ASSERT_TRUE(r.config != nullptr);
    EXPECT_DOUBLE_EQ(0.6, firstBoxWidth(r.config));
    ASSERT_EQ(1u, m_disk.asked.size());
    EXPECT_EQ(rigPath(), m_disk.asked[0]);

    // After a good file, a missing file is the default again (the person deleted their copy).
    putFile(goodEditedFile());
    ASSERT_TRUE(m_loader.load(cfg::kRigFileName).accepted);
    m_disk.files.clear();
    const cfg::LoadResult gone = m_loader.load(cfg::kRigFileName);
    EXPECT_EQ(cfg::Source::BuiltInDefault, gone.source);
    EXPECT_DOUBLE_EQ(0.6, firstBoxWidth(gone.config));
}

TEST_F(ConfigLoaderRig, UT02_UnreadableFileIsRefusedWithTheReasonAndKeepsTheLastGood)
{
    m_disk.failures[rigPath()] = "UT-02 sharing violation";
    const cfg::LoadResult first = m_loader.load(cfg::kRigFileName);
    EXPECT_FALSE(first.accepted);
    EXPECT_EQ(cfg::Source::BuiltInDefault, first.source);
    EXPECT_NE(std::string::npos, first.error.find("UT-02 sharing violation")) << first.error;
    EXPECT_FALSE(first.logLines.empty());

    m_disk.failures.clear();
    putFile(goodEditedFile());
    ASSERT_TRUE(m_loader.load(cfg::kRigFileName).accepted);
    m_disk.failures[rigPath()] = "UT-02 access denied";
    const cfg::LoadResult later = m_loader.load(cfg::kRigFileName);
    EXPECT_FALSE(later.accepted);
    EXPECT_EQ(cfg::Source::LastGood, later.source);
    EXPECT_DOUBLE_EQ(0.7, firstBoxWidth(later.config));
    EXPECT_NE(std::string::npos, later.error.find("UT-02 access denied")) << later.error;
}

TEST_F(ConfigLoaderRig, UT02_CommentsAndAByteOrderMarkAreAllowed)
{
    std::string text = "\xEF\xBB\xBF// my rig\n" + replaceOnce(goodEditedFile(), "\"version\": 1,", "\"version\": /* format */ 1, // trailing\n");
    putFile(text);
    const cfg::LoadResult r = m_loader.load(cfg::kRigFileName);
    EXPECT_TRUE(r.accepted) << r.error;
    EXPECT_DOUBLE_EQ(0.7, firstBoxWidth(r.config));
}

TEST(ConfigLoader, UT02_UnregisteredNameIsRefused)
{
    FakeDisk disk;
    cfg::ConfigLoader loader(srxr_config_test::absoluteTestFolder(), disk.reader());
    const cfg::LoadResult r = loader.load("pipeline.json");
    EXPECT_FALSE(r.accepted);
    EXPECT_EQ(cfg::Source::None, r.source);
    EXPECT_TRUE(r.config == nullptr);
    EXPECT_FALSE(r.error.empty());
    EXPECT_FALSE(loader.isRegistered("pipeline.json"));
    EXPECT_TRUE(loader.current("pipeline.json") == nullptr);
}

TEST(ConfigLoader, UT02_NoDefaultAndNoGoodFileMeansNothingInUse)
{
    FakeDisk disk;
    cfg::ConfigLoader loader(srxr_config_test::absoluteTestFolder(), disk.reader());
    std::string error;
    ASSERT_TRUE(loader.registerFile("x.json", R"({"type": "object", "required": ["a"], "properties": {"a": {"type": "integer"}}})", "", nullptr, error))
        << error;
    const cfg::LoadResult missing = loader.load("x.json");
    EXPECT_EQ(cfg::Source::None, missing.source);
    EXPECT_TRUE(missing.config == nullptr);
    disk.files[srxr_config_test::absoluteTestFolder() / "x.json"] = "{";
    const cfg::LoadResult broken = loader.load("x.json");
    EXPECT_FALSE(broken.accepted);
    EXPECT_EQ(cfg::Source::None, broken.source);
    EXPECT_TRUE(broken.config == nullptr);
    disk.files[srxr_config_test::absoluteTestFolder() / "x.json"] = "{\"a\": 3}";
    const cfg::LoadResult good = loader.load("x.json");
    EXPECT_TRUE(good.accepted) << good.error;
    disk.files[srxr_config_test::absoluteTestFolder() / "x.json"] = "{\"a\": 3.5}";
    const cfg::LoadResult bad = loader.load("x.json");
    EXPECT_EQ(cfg::Source::LastGood, bad.source);
    ASSERT_TRUE(bad.config != nullptr);
    EXPECT_EQ(3.0, bad.config->find("a")->number);
}

// --- UT-18: breaks the schema -------------------------------------------------------------------------

TEST_F(ConfigLoaderRig, UT18_WrongTypeNamesTheField)
{
    const std::string text = replaceOnce(m_shipped, "\"enabled\": true", "\"enabled\": \"yes\"");
    expectRefused(text, "/rigs/0/masks/0/enabled", positionOf(text, "\"yes\""), "enabled as a string");
    const std::string t2 = replaceOnce(m_shipped, "\"version\": 1", "\"version\": 1.5");
    expectRefused(t2, "/version", positionAfter(t2, "\"version\": "), "version not an integer");
    const std::string t3 = replaceOnce(m_shipped, "\"position_m\": [0.0, -0.35, -0.5]", "\"position_m\": [0.0, \"-0.35\", -0.5]");
    expectRefused(t3, "/rigs/0/masks/0/position_m/1", positionOf(t3, "\"-0.35\""), "a position item as a string");
}

TEST_F(ConfigLoaderRig, UT18_OutOfRangeNamesTheField)
{
    const std::string t1 = replaceOnce(m_shipped, "\"size_m\": [0.6, 0.35, 0.4]", "\"size_m\": [0.6, 0.35, 0]");
    expectRefused(t1, "/rigs/0/masks/0/size_m/2", positionAfter(t1, "\"size_m\": [0.6, 0.35, "), "size 0");
    const std::string t2 = replaceOnce(m_shipped, "\"size_m\": [0.6, 0.35, 0.4]", "\"size_m\": [5.5, 0.35, 0.4]");
    expectRefused(t2, "/rigs/0/masks/0/size_m/0", positionAfter(t2, "\"size_m\": ["), "size above 5 m");
    const std::string t3 = replaceOnce(m_shipped, "\"real_world\": 1.0", "\"real_world\": 1.2");
    expectRefused(t3, "/rigs/0/real_world", positionAfter(t3, "\"real_world\": "), "real_world above 1");
    const std::string t4 = replaceOnce(m_shipped, "\"steps\": 4", "\"steps\": 9");
    expectRefused(t4, "/rigs/0/edges/steps", positionAfter(t4, "\"steps\": "), "steps above 8");
    const std::string t5 = replaceOnce(m_shipped, "\"major_segments\": 48", "\"major_segments\": 2");
    expectRefused(t5, "/rigs/0/wheels/0/masks/0/major_segments", positionAfter(t5, "\"major_segments\": "), "segments below 3");
    const std::string t6 = replaceOnce(m_shipped, "\"position_m\": [0.0, -0.35, -0.5]", "\"position_m\": [0.0, -0.35, -10.5]");
    expectRefused(t6, "/rigs/0/masks/0/position_m/2", positionOf(t6, "-10.5"), "position beyond 10 m");
    const std::string t7 = replaceOnce(m_shipped, "\"rotation_deg\": [0.0, 0.0, 0.0],\n          \"size_m\"", "\"rotation_deg\": [0.0, 361, 0.0],\n          \"size_m\"");
    expectRefused(t7, "/rigs/0/masks/0/rotation_deg/1", positionOf(t7, "361"), "rotation beyond 360");
    const std::string t8 = replaceOnce(m_shipped, "\"margin_m\": 0.0", "\"margin_m\": -0.01");
    expectRefused(t8, "/rigs/0/masks/0/margin_m", positionOf(t8, "-0.01"), "negative margin");
    const std::string t9 = replaceOnce(m_shipped, "\"id\": \"rig_a\"", "\"id\": \"Rig A\"");
    expectRefused(t9, "/rigs/0/id", positionOf(t9, "\"Rig A\","), "id with capitals and a space");
}

TEST_F(ConfigLoaderRig, UT18_MissingRequiredFieldIsNamedAtTheObjectThatLacksIt)
{
    const std::string t1 = replaceOnce(m_shipped, "          \"size_m\": [0.6, 0.35, 0.4],\n", "");
    // The object: the first rig mask, whose '{' opens on the line after "masks": [
    const srxr_config_test::TextPosition mask = positionOf(t1, "{\n          \"id\": \"test_box\"");
    expectRefused(t1, "/rigs/0/masks/0/size_m", mask, "box without size_m");
    const std::string t2 = replaceOnce(m_shipped, "  \"active_rig\": \"rig_a\",\n", "");
    expectRefused(t2, "/active_rig", positionOf(t2, "{"), "no active_rig at the top level");
    const std::string t3 = replaceOnce(m_shipped, "\"edges\": { \"soft_m\": 0.02, \"steps\": 4 }", "\"edges\": { \"soft_m\": 0.02 }");
    expectRefused(t3, "/rigs/0/edges/steps", positionOf(t3, "{ \"soft_m\""), "edges without steps");
}

TEST_F(ConfigLoaderRig, UT18_ExtraPropertyIsNamed)
{
    const std::string t1 = replaceOnce(m_shipped, "\"enabled\": true,", "\"enabled\": true,\n          \"colour\": \"red\",");
    expectRefused(t1, "/rigs/0/masks/0/colour", positionOf(t1, "\"red\""), "unknown mask key");
    const std::string t2 = replaceOnce(m_shipped, "\"version\": 1,", "\"version\": 1,\n  \"box_size_m\": [1, 1, 1],");
    expectRefused(t2, "/box_size_m", positionOf(t2, "[1, 1, 1]"), "unknown top-level key");
}

TEST_F(ConfigLoaderRig, UT18_AnotherShapesSizesAreRefused)
{
    const std::string t1 = replaceOnce(m_shipped, "\"size_m\": [0.6, 0.35, 0.4],", "\"size_m\": [0.6, 0.35, 0.4],\n          \"radius_m\": 0.1,");
    expectRefused(t1, "/rigs/0/masks/0/radius_m", positionAfter(t1, "\"radius_m\": "), "a box with radius_m");
    const std::string t2 = replaceOnce(m_shipped, "\"minor_segments\": 12,", "\"minor_segments\": 12,\n              \"size_m\": [0.1, 0.1, 0.1],");
    expectRefused(t2, "/rigs/0/wheels/0/masks/0/size_m", positionOf(t2, "[0.1, 0.1, 0.1]"), "a torus with size_m");
    // A cylinder needs radius_m, length_m and segments.
    const std::string t3 = replaceOnce(replaceOnce(m_shipped, "\"shape\": \"box\"", "\"shape\": \"cylinder\""), "\"size_m\": [0.6, 0.35, 0.4],",
        "\"radius_m\": 0.1, \"length_m\": 0.2,");
    expectRefused(t3, "/rigs/0/masks/0/segments", positionOf(t3, "{\n          \"id\": \"test_box\""), "a cylinder without segments");
}

TEST_F(ConfigLoaderRig, UT18_BadEnumAndNewerVersionAreRefused)
{
    const std::string t1 = replaceOnce(m_shipped, "\"shape\": \"box\"", "\"shape\": \"sphere\"");
    expectRefused(t1, "/rigs/0/masks/0/shape", positionOf(t1, "\"sphere\""), "shape sphere");
    const std::string t2 = replaceOnce(m_shipped, "\"version\": 1", "\"version\": 2");
    expectRefused(t2, "/version", positionAfter(t2, "\"version\": "), "version 2");
}

TEST_F(ConfigLoaderRig, UT18_CrossFieldChecksNameTheFieldTheSameWay)
{
    // A duplicate mask id in the rig's list: the second one is named.
    const std::string t1 = replaceOnce(m_shipped, "          \"margin_m\": 0.0\n        }\n      ],",
        "          \"margin_m\": 0.0\n        },\n        { \"id\": \"test_box\", \"enabled\": false, \"shape\": \"box\", \"position_m\": [0, 0, 0], "
        "\"rotation_deg\": [0, 0, 0], \"size_m\": [0.1, 0.1, 0.1], \"margin_m\": 0 }\n      ],");
    expectRefused(t1, "/rigs/0/masks/1/id", positionOf(t1, "\"test_box\"", 1), "duplicate mask id");

    // A duplicate wheel id.
    const std::string t3 = replaceOnce(m_shipped, "          ]\n        }\n      ],\n      \"button_boxes\"",
        "          ]\n        },\n        { \"id\": \"wheel_1\", \"masks\": [] }\n      ],\n      \"button_boxes\"");
    expectRefused(t3, "/rigs/0/wheels/1/id", positionOf(t3, "\"wheel_1\"", 2), "duplicate wheel id");

    // A duplicate rig id.
    const std::string t4 = replaceOnce(m_shipped, "\n  ]\n}", ",\n    { \"id\": \"rig_a\", \"active_wheel\": null, \"active_button_box\": null, "
        "\"edges\": { \"soft_m\": 0, \"steps\": 1 }, \"real_world\": 1, \"masks\": [] }\n  ]\n}");
    expectRefused(t4, "/rigs/1/id", positionOf(t4, "\"rig_a\"", 2), "duplicate rig id");

    // Active ids that don't exist.
    const std::string t5 = replaceOnce(m_shipped, "\"active_rig\": \"rig_a\"", "\"active_rig\": \"rig_z\"");
    expectRefused(t5, "/active_rig", positionOf(t5, "\"rig_z\""), "unknown active_rig");
    const std::string t6 = replaceOnce(m_shipped, "\"active_wheel\": \"wheel_1\"", "\"active_wheel\": \"wheel_9\"");
    expectRefused(t6, "/rigs/0/active_wheel", positionOf(t6, "\"wheel_9\""), "unknown active_wheel");
    const std::string t7 = replaceOnce(m_shipped, "\"active_button_box\": \"box_1\"", "\"active_button_box\": \"box_9\"");
    expectRefused(t7, "/rigs/0/active_button_box", positionOf(t7, "\"box_9\""), "unknown active_button_box");
}

TEST_F(ConfigLoaderRig, UT18_CrlfFileNamesTheSameLineAndColumn)
{
    // A file with Windows line endings: lines count CRLF once and columns don't count the CR,
    // so the position is the one of the same file with LF.
    const std::string lf = replaceOnce(m_shipped, "\"size_m\": [0.6, 0.35, 0.4]", "\"size_m\": [0.6, 0.35, 0]");
    const srxr_config_test::TextPosition at = positionAfter(lf, "\"size_m\": [0.6, 0.35, ");
    ASSERT_EQ(std::string::npos, lf.find('\r'));
    expectRefused(srxr_config_test::toCrlf(lf), "/rigs/0/masks/0/size_m/2", at, "CRLF, size 0");
    // A missing field: the object's position.
    const std::string lf2 = replaceOnce(m_shipped, "\"edges\": { \"soft_m\": 0.02, \"steps\": 4 }", "\"edges\": { \"soft_m\": 0.02 }");
    expectRefused(srxr_config_test::toCrlf(lf2), "/rigs/0/edges/steps", positionOf(lf2, "{ \"soft_m\""), "CRLF, edges without steps");
    // Not JSON: the line of the LF file.
    const std::string lf3 = replaceOnce(m_shipped, "\"version\": 1,", "\"version\": 1");
    putFile(srxr_config_test::toCrlf(lf3));
    const cfg::LoadResult r = m_loader.load(cfg::kRigFileName);
    EXPECT_FALSE(r.accepted);
    EXPECT_NE(std::string::npos, r.error.find("line " + std::to_string(positionOf(lf3, "\"active_rig\"").line) + " column ")) << r.error;
    // And a good CRLF file is taken.
    putFile(srxr_config_test::toCrlf(goodEditedFile()));
    const cfg::LoadResult good = m_loader.load(cfg::kRigFileName);
    EXPECT_TRUE(good.accepted) << good.error;
    EXPECT_DOUBLE_EQ(0.7, firstBoxWidth(good.config));
}

TEST_F(ConfigLoaderRig, UT18_TorusWhoseTubeAndMarginReachTheAxisIsRefusedNamingTheMask)
{
    // minor 0.14 + margin 0.01 = major 0.15: refused (must be below).
    const std::string text = replaceOnce(m_shipped, "\"minor_radius_m\": 0.02", "\"minor_radius_m\": 0.14");
    putFile(text);
    const cfg::LoadResult r = m_loader.load(cfg::kRigFileName);
    EXPECT_FALSE(r.accepted);
    EXPECT_NE(cfg::Source::File, r.source);
    const std::string mask = "/rigs/0/wheels/0/masks/0/";
    EXPECT_NE(std::string::npos, r.error.find("rig.json")) << r.error;
    EXPECT_NE(std::string::npos, r.error.find(mask)) << r.error;
    EXPECT_NE(std::string::npos, r.error.find("(line ")) << r.error;
    EXPECT_NE(std::string::npos, r.error.find(" column ")) << r.error;
    // Just below is fine: 0.13 + 0.01 < 0.15.
    putFile(replaceOnce(m_shipped, "\"minor_radius_m\": 0.02", "\"minor_radius_m\": 0.13"));
    EXPECT_TRUE(m_loader.load(cfg::kRigFileName).accepted);
}

TEST_F(ConfigLoaderRig, UT18_CheckRigDocumentNamesTheFieldOnItsOwn)
{
    const std::string text = replaceOnce(m_shipped, "\"active_rig\": \"rig_a\"", "\"active_rig\": \"rig_z\"");
    const json::ParseResult parsed = json::parse(text);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    std::string error;
    EXPECT_FALSE(cfg::checkRigDocument(parsed.value, error));
    EXPECT_NE(std::string::npos, error.find("/active_rig " + positionText(positionOf(text, "\"rig_z\"")))) << error;
    const json::ParseResult good = json::parse(m_shipped);
    ASSERT_TRUE(good.ok);
    error.clear();
    EXPECT_TRUE(cfg::checkRigDocument(good.value, error)) << error;
}

TEST(JsonSchemaLoad, UT18_SchemaWithAnUnknownKeywordIsRefusedWhenLoaded)
{
    struct Case {
        const char* what;
        const char* schema;
        const char* named;  // what the error must name
    };
    const Case cases[] = {
        {"typo minimun", R"({"type": "object", "properties": {"a": {"type": "number", "minimun": 0}}})", "minimun"},
        {"unsupported format", R"({"type": "string", "format": "email"})", "format"},
        {"unsupported oneOf", R"({"oneOf": [{"type": "string"}, {"type": "number"}]})", "oneOf"},
        {"$ref to nothing", R"({"$ref": "#/$defs/missing"})", "missing"},
        {"keyword of the wrong type", R"({"type": "object", "required": "a"})", "required"},
        {"bad pattern", R"({"type": "string", "pattern": "([a-z"})", "pattern"},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        json::Schema schema;
        std::string error;
        EXPECT_FALSE(schema.load(c.schema, error));
        EXPECT_FALSE(schema.loaded());
        EXPECT_NE(std::string::npos, error.find(c.named)) << error;
        // An unloaded schema refuses everything.
        std::vector<json::SchemaError> errors;
        EXPECT_FALSE(schema.validate(json::parse("{}").value, errors));
    }
    // Not JSON at all.
    json::Schema schema;
    std::string error;
    EXPECT_FALSE(schema.load("{ \"type\": ", error));
    EXPECT_FALSE(error.empty());
    // The documentation keywords are ignored, not refused.
    EXPECT_TRUE(schema.load(R"({"$schema": "x", "$id": "y", "$comment": "c", "title": "t", "description": "d", "default": 1, "examples": [1], "type": "integer"})",
        error))
        << error;
}

TEST(JsonSchemaLoad, UT18_RegisterRefusesABadSchemaAndADefaultThatBreaksIt)
{
    FakeDisk disk;
    cfg::ConfigLoader loader(srxr_config_test::absoluteTestFolder(), disk.reader());
    std::string error;
    EXPECT_FALSE(loader.registerFile("x.json", R"({"type": "object", "maximun": 3})", "", nullptr, error));
    EXPECT_NE(std::string::npos, error.find("maximun")) << error;
    EXPECT_FALSE(loader.isRegistered("x.json"));
    error.clear();
    EXPECT_FALSE(loader.registerFile("x.json", R"({"type": "object", "required": ["a"]})", "{}", nullptr, error));
    EXPECT_NE(std::string::npos, error.find("/a")) << error;
    EXPECT_FALSE(loader.isRegistered("x.json"));
    // A default that fails the extra check is refused too.
    error.clear();
    const cfg::ExtraCheck never = [](const json::Value&, std::string& e) {
        e = "/a (line 1 column 7): UT-18 extra check";
        return false;
    };
    EXPECT_FALSE(loader.registerFile("x.json", R"({"type": "object"})", R"({"a": 1})", never, error));
    EXPECT_NE(std::string::npos, error.find("UT-18 extra check")) << error;
    EXPECT_FALSE(loader.isRegistered("x.json"));
}

TEST(JsonSchemaErrors, UT18_PointersEscapeAndTheTopLevelIsNamed)
{
    EXPECT_EQ("/rigs/0", json::appendPointer("/rigs", "0"));
    EXPECT_EQ("/rigs/0", json::appendPointer("/rigs", static_cast<std::size_t>(0)));
    EXPECT_EQ("/a~1b/c~0d", json::appendPointer(json::appendPointer("", "a/b"), "c~d"));
    json::SchemaError e;
    e.pointer = "/rigs/0/masks/1/size_m/2";
    e.line = 14;
    e.column = 9;
    e.message = "must be > 0";
    EXPECT_EQ("/rigs/0/masks/1/size_m/2 (line 14 column 9): must be > 0", e.toString());
    e.pointer = "";
    e.line = 1;
    e.column = 1;
    EXPECT_NE(std::string::npos, e.toString().find("(top level)")) << e.toString();

    // A top-level type error names "(top level)".
    json::Schema schema;
    std::string error;
    ASSERT_TRUE(schema.load(R"({"type": "object"})", error)) << error;
    std::vector<json::SchemaError> errors;
    EXPECT_FALSE(schema.validate(json::parse("[1]").value, errors));
    ASSERT_FALSE(errors.empty());
    EXPECT_EQ("", errors[0].pointer);
    EXPECT_EQ(1u, errors[0].line);
    EXPECT_EQ(1u, errors[0].column);
}

TEST(JsonSchemaErrors, UT18_ErrorsComeInDocumentOrderUpToTheLimit)
{
    json::Schema schema;
    std::string error;
    ASSERT_TRUE(schema.load(R"({"type": "array", "items": {"type": "integer"}})", error)) << error;
    const json::ParseResult doc = json::parse("[\"a\", 1, \"b\", \"c\"]");
    ASSERT_TRUE(doc.ok);
    std::vector<json::SchemaError> errors;
    EXPECT_FALSE(schema.validate(doc.value, errors));
    ASSERT_EQ(3u, errors.size());
    EXPECT_EQ("/0", errors[0].pointer);
    EXPECT_EQ("/2", errors[1].pointer);
    EXPECT_EQ("/3", errors[2].pointer);
    EXPECT_EQ(2u, errors[0].column);
    errors.clear();
    EXPECT_FALSE(schema.validate(doc.value, errors, 1));
    EXPECT_EQ(1u, errors.size());
}

// --- The embedded copies -----------------------------------------------------------------------------

TEST(EmbeddedConfig, UT18_EmbeddedSchemaAndDefaultAreTheFilesInTheRepository)
{
    // Byte for byte as checked out (CRLF on a Windows checkout): the build embeds the file as it is.
    const std::string schema = srxr_config_test::shippedRigSchemaRaw();
    const std::string def = srxr_config_test::shippedRigJsonRaw();
    ASSERT_FALSE(schema.empty());
    ASSERT_FALSE(def.empty());
    EXPECT_TRUE(cfg::embeddedSchema("rig.json") == schema) << "the build's copy of schemas/rig.schema.json is stale";
    EXPECT_TRUE(cfg::embeddedDefault("rig.json") == def) << "the build's copy of config/rig.json is stale";
    EXPECT_TRUE(cfg::embeddedSchema("pipeline.json").empty());
    EXPECT_TRUE(cfg::embeddedDefault("pipeline.json").empty());
}

TEST(EmbeddedConfig, UT18_ShippedDefaultPassesItsSchemaAndExtraCheck)
{
    json::Schema schema;
    std::string error;
    ASSERT_TRUE(schema.load(cfg::embeddedSchema("rig.json"), error)) << error;
    const json::ParseResult doc = json::parse(cfg::embeddedDefault("rig.json"));
    ASSERT_TRUE(doc.ok) << doc.error;
    std::vector<json::SchemaError> errors;
    EXPECT_TRUE(schema.validate(doc.value, errors)) << (errors.empty() ? std::string() : errors[0].toString());
    EXPECT_TRUE(cfg::checkRigDocument(doc.value, error)) << error;
}
