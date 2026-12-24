// UT-31 LauncherLogic, the mask hotkeys (SR-01, SR-14):
// - MaskHotkeys: launcher.json's maskHotkeys section, its defaults, and one key per action;
// - LauncherSection: which launcher.json a section is taken from;
// - the shipped config/launcher.json and schemas/launcher.schema.json agree with the code,
//   and srxr accepts the section.
// Written from MaskHotkeys.h, LauncherSection.h, SrxrCli.h and the launcher's README
// (b41d912). Files are fakes, except the two shipped ones.

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "JsonValue.h"
#include "LauncherLogic.h"  // pathToUtf8
#include "LauncherSection.h"
#include "MaskHotkeys.h"
#include "SrxrCli.h"

#ifndef SRXR_UT31_REPO_ROOT
#error "SRXR_UT31_REPO_ROOT must name the repository root (for config/ and schemas/)"
#endif

namespace fs = std::filesystem;
namespace cli = srxr::frontend::cli;
namespace json = srxr::frontend::json;
using namespace srxr::frontend::maskswitch;
using srxr::frontend::findLauncherSection;
using srxr::frontend::IsFileFn;
using srxr::frontend::pathToUtf8;
using srxr::frontend::ReadTextFn;
using srxr::frontend::SectionLookup;
using srxr::frontend::recenter::Hotkey;

namespace {

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// The hotkey as text; "none" without one.
std::string keyText(const GroupHotkey& key) { return key.hotkey ? srxr::frontend::recenter::toString(*key.hotkey) : "none"; }

std::vector<std::string> keyTexts(const HotkeysLoad& load)
{
    std::vector<std::string> texts;
    for (const MaskGroup group : kMaskGroups) texts.push_back(keyText(load[group]));
    return texts;
}

const std::vector<std::string> kDefaults = {"Ctrl+Shift+1", "Ctrl+Shift+2", "Ctrl+Shift+3"};
const std::vector<std::string> kNone = {"none", "none", "none"};

Hotkey hotkey(const char* text)
{
    Hotkey key;
    std::string error;
    EXPECT_TRUE(srxr::frontend::recenter::parseHotkey(text, key, error)) << error;
    return key;
}

std::string withSection(const std::string& section) { return "{\"version\": 1, \"maskHotkeys\": " + section + "}"; }

std::string readRepoFile(const fs::path& relative)
{
    std::ifstream in(fs::path(SRXR_UT31_REPO_ROOT) / relative, std::ios::binary);
    EXPECT_TRUE(in) << "cannot open " << relative;
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

// launcher.json files in memory; nullopt: there, but it can't be read.
class LauncherFiles : public ::testing::Test
{
protected:
    const fs::path m_dataRoot = "data";
    const fs::path m_exeDir = "app";
    const fs::path m_personal = m_dataRoot / "SimRacingXR" / "config" / "launcher.json";
    const fs::path m_bundled = m_exeDir / "config" / "launcher.json";

    std::map<fs::path, std::optional<std::string>> m_files;
    std::vector<fs::path> m_read;
    const IsFileFn m_isFile = [this](const fs::path& file) { return m_files.count(file) != 0; };
    const ReadTextFn m_readText = [this](const fs::path& file) {
        m_read.push_back(file);
        return m_files.at(file);
    };

    // Takes a text that contains "has it".
    SectionLookup find()
    {
        return findLauncherSection("recenter", m_dataRoot, m_exeDir, m_isFile, m_readText,
                                   [](const std::string& text) { return contains(text, "has it"); });
    }
    HotkeysLoad load() { return loadMaskHotkeys(m_dataRoot, m_exeDir, m_isFile, m_readText); }
};
class LauncherSection : public LauncherFiles
{
};
class MaskHotkeysLoad : public LauncherFiles
{
};

}  // namespace

// =======================================================================================
// LauncherSection
// =======================================================================================

TEST_F(LauncherSection, UT31_ThePersonsCopyComesBeforeTheBundledOne)
{
    m_files[m_personal] = "personal, has it";
    m_files[m_bundled] = "bundled, has it";
    const SectionLookup found = find();
    EXPECT_TRUE(found.found);
    EXPECT_EQ(m_personal, found.source);
    EXPECT_TRUE(found.error.empty());
    EXPECT_TRUE(found.notes.empty());
    EXPECT_EQ(std::vector<fs::path>{m_personal}, m_read) << "the search ends at the first file with the section";
}

TEST_F(LauncherSection, UT31_AMissingFileIsSkipped)
{
    m_files[m_bundled] = "bundled, has it";
    const SectionLookup found = find();
    EXPECT_TRUE(found.found);
    EXPECT_EQ(m_bundled, found.source);
    EXPECT_TRUE(found.error.empty());
}

TEST_F(LauncherSection, UT31_AFileWithoutTheSectionIsSkippedWithANote)
{
    m_files[m_personal] = "nothing";
    m_files[m_bundled] = "bundled, has it";
    const SectionLookup found = find();
    EXPECT_TRUE(found.found);
    EXPECT_EQ(m_bundled, found.source);
    ASSERT_EQ(1u, found.notes.size());
    EXPECT_TRUE(contains(found.notes[0], pathToUtf8(m_personal))) << found.notes[0];
    EXPECT_TRUE(contains(found.notes[0], "recenter")) << found.notes[0];
}

TEST_F(LauncherSection, UT31_AnUnreadableFileEndsTheSearch)
{
    m_files[m_personal] = std::nullopt;
    m_files[m_bundled] = "bundled, has it";
    const SectionLookup found = find();
    EXPECT_FALSE(found.found);
    EXPECT_EQ(m_personal, found.source);
    EXPECT_TRUE(contains(found.error, pathToUtf8(m_personal))) << found.error;
    EXPECT_EQ(std::vector<fs::path>{m_personal}, m_read);
}

TEST_F(LauncherSection, UT31_NoFileWithTheSectionIsAnErrorWithoutASource)
{
    SectionLookup found = find();
    EXPECT_FALSE(found.found);
    EXPECT_TRUE(found.source.empty());
    EXPECT_TRUE(contains(found.error, "recenter")) << found.error;

    m_files[m_personal] = "nothing";
    m_files[m_bundled] = "nothing";
    found = find();
    EXPECT_FALSE(found.found);
    EXPECT_TRUE(found.source.empty());
    EXPECT_FALSE(found.error.empty());
    EXPECT_EQ(2u, found.notes.size());
}

// =======================================================================================
// MaskHotkeys: the text
// =======================================================================================

TEST(MaskHotkeys, UT31_FieldNamesAndDefaults)
{
    EXPECT_STREQ("cabin", hotkeyField(MaskGroup::Cabin));
    EXPECT_STREQ("wheel", hotkeyField(MaskGroup::Wheel));
    EXPECT_STREQ("buttonBox", hotkeyField(MaskGroup::ButtonBox));
    EXPECT_TRUE(defaultHotkey(MaskGroup::Cabin) == hotkey("Ctrl+Shift+1"));
    EXPECT_TRUE(defaultHotkey(MaskGroup::Wheel) == hotkey("Ctrl+Shift+2"));
    EXPECT_TRUE(defaultHotkey(MaskGroup::ButtonBox) == hotkey("Ctrl+Shift+3"));
}

TEST(MaskHotkeys, UT31_AMissingSectionGivesTheDefaults)
{
    const HotkeysLoad load = parseMaskHotkeys("{\"version\": 1}");
    EXPECT_TRUE(load.sectionMissing);
    EXPECT_EQ(kDefaults, keyTexts(load));
    EXPECT_TRUE(load.problems.empty());
}

TEST(MaskHotkeys, UT31_AMissingMemberGivesItsDefault)
{
    HotkeysLoad load = parseMaskHotkeys(withSection("{}"));
    EXPECT_FALSE(load.sectionMissing);
    EXPECT_EQ(kDefaults, keyTexts(load));

    load = parseMaskHotkeys(withSection("{\"wheel\": \"Ctrl+Alt+W\"}"));
    EXPECT_FALSE(load.sectionMissing);
    EXPECT_EQ((std::vector<std::string>{"Ctrl+Shift+1", "Ctrl+Alt+W", "Ctrl+Shift+3"}), keyTexts(load));
    EXPECT_TRUE(load.problems.empty());
}

TEST(MaskHotkeys, UT31_ABadValueCostsOnlyItsOwnKey)
{
    for (const char* bad : {"\"Ctrl+Nonsense\"", "\"W\"", "\"\"", "5", "null", "{}"}) {
        SCOPED_TRACE(bad);
        const HotkeysLoad load =
            parseMaskHotkeys(withSection("{\"cabin\": \"F13\", \"wheel\": " + std::string(bad) + "}"));
        EXPECT_EQ((std::vector<std::string>{"F13", "none", "Ctrl+Shift+3"}), keyTexts(load));
        EXPECT_TRUE(contains(load[MaskGroup::Wheel].error, "maskHotkeys.wheel (line 1 column ")) << load[MaskGroup::Wheel].error;
        EXPECT_TRUE(load[MaskGroup::Cabin].error.empty());
        EXPECT_TRUE(load[MaskGroup::ButtonBox].error.empty());
    }
}

TEST(MaskHotkeys, UT31_AnUnknownFieldIsReportedAndIgnored)
{
    const HotkeysLoad load = parseMaskHotkeys(withSection("{\"cabin\": \"F13\", \"button_box\": \"F14\"}"));
    EXPECT_EQ((std::vector<std::string>{"F13", "Ctrl+Shift+2", "Ctrl+Shift+3"}), keyTexts(load));
    ASSERT_EQ(1u, load.problems.size());
    EXPECT_TRUE(contains(load.problems[0], "button_box")) << load.problems[0];
}

TEST(MaskHotkeys, UT31_BrokenJsonOrSectionLeavesNoHotkeys)
{
    for (const std::string& text : {std::string("{\"version\": 1,"), std::string(), std::string("[]"), withSection("[]"),
                                    withSection("\"Ctrl+Shift+1\""), withSection("null")}) {
        SCOPED_TRACE(text);
        const HotkeysLoad load = parseMaskHotkeys(text);
        EXPECT_FALSE(load.sectionMissing);
        EXPECT_EQ(kNone, keyTexts(load));
        EXPECT_EQ(1u, load.problems.size());
    }
}

// =======================================================================================
// MaskHotkeys: one key, one action
// =======================================================================================

TEST(MaskHotkeys, UT31_DifferentHotkeysAreAllKept)
{
    HotkeysLoad load = parseMaskHotkeys("{}");
    refuseRepeatedHotkeys(load, hotkey("Ctrl+Alt+Home"));
    EXPECT_EQ(kDefaults, keyTexts(load));
    refuseRepeatedHotkeys(load, std::nullopt);
    EXPECT_EQ(kDefaults, keyTexts(load));
    for (const MaskGroup group : kMaskGroups) EXPECT_TRUE(load[group].error.empty());
}

TEST(MaskHotkeys, UT31_AHotkeyEqualToRecentersIsRefused)
{
    // The same keys written another way.
    HotkeysLoad load = parseMaskHotkeys(withSection("{\"wheel\": \"alt + ctrl + home\"}"));
    refuseRepeatedHotkeys(load, hotkey("Ctrl+Alt+Home"));
    EXPECT_EQ((std::vector<std::string>{"Ctrl+Shift+1", "none", "Ctrl+Shift+3"}), keyTexts(load));
    EXPECT_TRUE(contains(load[MaskGroup::Wheel].error, "recenter")) << load[MaskGroup::Wheel].error;
    EXPECT_TRUE(load[MaskGroup::Cabin].error.empty());
    EXPECT_TRUE(load[MaskGroup::ButtonBox].error.empty());
}

TEST(MaskHotkeys, UT31_TheLaterOfTwoEqualHotkeysIsRefused)
{
    // Equal to the default of a member that isn't there.
    HotkeysLoad load = parseMaskHotkeys(withSection("{\"buttonBox\": \"Ctrl+Shift+1\"}"));
    refuseRepeatedHotkeys(load, std::nullopt);
    EXPECT_EQ((std::vector<std::string>{"Ctrl+Shift+1", "Ctrl+Shift+2", "none"}), keyTexts(load));
    EXPECT_TRUE(contains(load[MaskGroup::ButtonBox].error, displayName(MaskGroup::Cabin))) << load[MaskGroup::ButtonBox].error;

    load = parseMaskHotkeys(withSection("{\"cabin\": \"F13\", \"wheel\": \"F13\", \"buttonBox\": \"F13\"}"));
    refuseRepeatedHotkeys(load, std::nullopt);
    EXPECT_EQ((std::vector<std::string>{"F13", "none", "none"}), keyTexts(load));
}

TEST(MaskHotkeys, UT31_ABadValueKeepsItsOwnErrorWhenRepeatsAreChecked)
{
    HotkeysLoad load = parseMaskHotkeys(withSection("{\"cabin\": 5, \"wheel\": 5}"));
    const std::string before = load[MaskGroup::Wheel].error;
    refuseRepeatedHotkeys(load, std::nullopt);
    EXPECT_EQ(before, load[MaskGroup::Wheel].error);
    EXPECT_EQ("Ctrl+Shift+3", keyText(load[MaskGroup::ButtonBox]));
}

// =======================================================================================
// MaskHotkeys: from the files
// =======================================================================================

TEST_F(MaskHotkeysLoad, UT31_TakesTheFirstFileWithTheSection)
{
    m_files[m_personal] = "{\"version\": 1}";
    m_files[m_bundled] = withSection("{\"cabin\": \"F13\"}");
    HotkeysLoad found = load();
    EXPECT_EQ(m_bundled, found.source);
    EXPECT_EQ("F13", keyText(found[MaskGroup::Cabin]));

    m_files[m_personal] = withSection("{\"cabin\": \"F14\"}");
    found = load();
    EXPECT_EQ(m_personal, found.source);
    EXPECT_EQ("F14", keyText(found[MaskGroup::Cabin]));
}

TEST_F(MaskHotkeysLoad, UT31_NoFileOrNoSectionGivesTheDefaults)
{
    HotkeysLoad found = load();
    EXPECT_TRUE(found.source.empty());
    EXPECT_EQ(kDefaults, keyTexts(found));
    EXPECT_TRUE(found.problems.empty());

    m_files[m_personal] = "{\"version\": 1}";
    m_files[m_bundled] = "{\"version\": 1}";
    found = load();
    EXPECT_TRUE(found.source.empty());
    EXPECT_EQ(kDefaults, keyTexts(found));
}

TEST_F(MaskHotkeysLoad, UT31_ABrokenOrUnreadableFileIsRefusedNotSkipped)
{
    m_files[m_bundled] = withSection("{}");
    for (const std::optional<std::string>& personal : {std::optional<std::string>("{ broken"), std::optional<std::string>()}) {
        SCOPED_TRACE(personal ? "broken" : "unreadable");
        m_files[m_personal] = personal;
        const HotkeysLoad found = load();
        EXPECT_EQ(kNone, keyTexts(found));
        EXPECT_EQ(m_personal, found.source);
        ASSERT_EQ(1u, found.problems.size());
        EXPECT_TRUE(contains(found.problems[0], pathToUtf8(m_personal))) << found.problems[0];
    }
}

TEST_F(MaskHotkeysLoad, UT31_ErrorsNameTheFile)
{
    m_files[m_personal] = withSection("{\"wheel\": 5, \"seat\": \"F13\"}");
    const HotkeysLoad found = load();
    EXPECT_TRUE(contains(found[MaskGroup::Wheel].error, pathToUtf8(m_personal))) << found[MaskGroup::Wheel].error;
    EXPECT_TRUE(contains(found[MaskGroup::Wheel].error, "maskHotkeys.wheel")) << found[MaskGroup::Wheel].error;
    ASSERT_EQ(1u, found.problems.size());
    EXPECT_TRUE(contains(found.problems[0], pathToUtf8(m_personal))) << found.problems[0];
}

// =======================================================================================
// The shipped files
// =======================================================================================

TEST(MaskHotkeysShipped, UT31_ConfigSchemaAndCodeAgreeAndSrxrAcceptsTheSection)
{
    const std::string config = readRepoFile(fs::path("config") / "launcher.json");
    const json::ParseResult configJson = json::parse(config);
    ASSERT_TRUE(configJson.ok) << configJson.error;
    const json::Value* section = configJson.value.find(kHotkeysSection);
    ASSERT_NE(nullptr, section);
    EXPECT_EQ(kMaskGroups.size(), section->members.size());

    const json::ParseResult schemaJson = json::parse(readRepoFile(fs::path("schemas") / "launcher.schema.json"));
    ASSERT_TRUE(schemaJson.ok) << schemaJson.error;
    const json::Value* fields = &schemaJson.value;
    for (const char* name : {"$defs", kHotkeysSection, "properties"}) {
        fields = fields->find(name);
        ASSERT_NE(nullptr, fields) << name;
    }
    EXPECT_EQ(kMaskGroups.size(), fields->members.size());

    for (const MaskGroup group : kMaskGroups) {
        SCOPED_TRACE(hotkeyField(group));
        const std::string expected = srxr::frontend::recenter::toString(defaultHotkey(group));
        const json::Value* shipped = section->find(hotkeyField(group));
        ASSERT_NE(nullptr, shipped);
        EXPECT_EQ(expected, shipped->text);
        const json::Value* field = fields->find(hotkeyField(group));
        ASSERT_NE(nullptr, field);
        const json::Value* schemaDefault = field->find("default");
        ASSERT_NE(nullptr, schemaDefault);
        EXPECT_EQ(expected, schemaDefault->text);
    }

    // None of them is recenter's, as shipped.
    const json::Value* recenterSection = configJson.value.find("recenter");
    ASSERT_NE(nullptr, recenterSection);
    const json::Value* recenterKey = recenterSection->find("hotkey");
    ASSERT_NE(nullptr, recenterKey);
    HotkeysLoad load = parseMaskHotkeys(config);
    EXPECT_FALSE(load.sectionMissing);
    refuseRepeatedHotkeys(load, hotkey(recenterKey->text.c_str()));
    EXPECT_EQ(kDefaults, keyTexts(load));
    EXPECT_TRUE(load.problems.empty());

    const cli::GameListResult games = cli::parseGameList(config);
    EXPECT_TRUE(games.ok) << games.error;
}

TEST(MaskHotkeysShipped, UT31_SrxrLeavesCheckingTheSectionToTheLauncher)
{
    // README of srxr: it allows maskHotkeys and ignores it.
    const std::string game = "\"games\": [{\"id\": \"a\", \"name\": \"A\", \"exeCandidates\": [\"C:/a.exe\"]}]";
    const cli::GameListResult games =
        cli::parseGameList("{\"version\": 1, " + game + ", \"maskHotkeys\": {\"wheel\": \"nonsense\"}}");
    EXPECT_TRUE(games.ok) << games.error;
}
