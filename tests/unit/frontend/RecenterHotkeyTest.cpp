// UT-36: the launcher's recenter hotkey,
// its "recenter" section in launcher.json and the request file
// (src/frontend/Launcher/RecenterHotkey.h; SR-04, SR-14).
// Written from that header and schemas/launcher.schema.json ("recenter"), not
// from the .cpp file. The key codes are Windows' virtual-key codes, written out here.
//
// Not covered here (Windows only, no seam): registering the hotkey with Windows
// (WinUtil, LauncherApp), WM_HOTKEY and the Recenter now button.

#include <gtest/gtest.h>

#include "ConfigFile.h"
#include "FileAccess.h"
#include "RecenterHotkey.h"
#include "RecenterWatcher.h"  // the layer's side, for the round trip (built into this test)
#include "SrxrCli.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace srxr::frontend::recenter;

#ifndef SRXR_UT36_REPO_ROOT
#error "SRXR_UT36_REPO_ROOT must be defined (tests/unit/frontend/Recenter.cmake)"
#endif

namespace
{
constexpr std::uint32_t kHome = 0x24;
const Hotkey kDefaultHotkey{kModCtrl | kModAlt, kHome};

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// Every key the header lists, with its Windows virtual-key code.
std::vector<std::pair<std::string, std::uint32_t>> allKeys()
{
    std::vector<std::pair<std::string, std::uint32_t>> keys = {{"Home", 0x24}, {"End", 0x23}, {"PageUp", 0x21}, {"PageDown", 0x22}, {"Insert", 0x2D},
        {"Delete", 0x2E}, {"Up", 0x26}, {"Down", 0x28}, {"Left", 0x25}, {"Right", 0x27}, {"Space", 0x20}};
    for (char c = 'A'; c <= 'Z'; ++c) keys.emplace_back(std::string(1, c), static_cast<std::uint32_t>(c));
    for (std::uint32_t i = 0; i <= 9; ++i) {
        keys.emplace_back(std::to_string(i), 0x30 + i);
        keys.emplace_back("Numpad" + std::to_string(i), 0x60 + i);
    }
    for (std::uint32_t i = 1; i <= 24; ++i) keys.emplace_back("F" + std::to_string(i), 0x70 + i - 1);
    return keys;
}

void expectParses(const std::string& text, const Hotkey& expected)
{
    SCOPED_TRACE("\"" + text + "\"");
    Hotkey got;
    std::string error;
    ASSERT_TRUE(parseHotkey(text, got, error)) << error;
    EXPECT_EQ(expected.modifiers, got.modifiers);
    EXPECT_EQ(expected.virtualKey, got.virtualKey);
}

void expectRefused(const std::string& text)
{
    SCOPED_TRACE("\"" + text + "\"");
    const Hotkey before{kModWin | kModShift, 0x51};
    Hotkey out = before;
    std::string error;
    EXPECT_FALSE(parseHotkey(text, out, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(out == before) << "out must be left alone";
}

std::string readAll(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

std::string shippedLauncherJson() { return readAll(fs::path(SRXR_UT36_REPO_ROOT) / "config" / "launcher.json"); }

// A launcher.json that is only a recenter section with this value.
std::string withRecenter(const std::string& value) { return "{\n  \"recenter\": " + value + "\n}\n"; }
std::string withHotkey(const std::string& hotkey) { return withRecenter("{\n    \"hotkey\": \"" + hotkey + "\"\n  }"); }

// A whole, valid launcher.json with this text after the games (empty: no recenter section).
std::string gameList(const std::string& more)
{
    return "{ \"version\": 1, \"games\": [ { \"id\": \"g\", \"name\": \"G\", \"exeCandidates\": [\"C:/g.exe\"] } ]" + more + " }";
}

class TempFolder
{
public:
    TempFolder()
    {
        std::random_device rd;
        m_path = fs::temp_directory_path() / ("srxr-ut36r-" + std::to_string(rd()) + "-" + std::to_string(rd()));
        fs::create_directories(m_path);
    }
    ~TempFolder()
    {
        std::error_code ignored;
        fs::remove_all(m_path, ignored);
    }
    const fs::path& path() const { return m_path; }

private:
    fs::path m_path;
};
}  // namespace

// ---- The hotkey ---------------------------------------------------------------------

TEST(RecenterHotkey, UT36_ModifierBitsAreWindowsOwn)
{
    EXPECT_EQ(0x1u, kModAlt);
    EXPECT_EQ(0x2u, kModCtrl);
    EXPECT_EQ(0x4u, kModShift);
    EXPECT_EQ(0x8u, kModWin);
}

TEST(RecenterHotkey, UT36_EveryKeyParsesAndRoundTrips)
{
    for (const auto& key : allKeys()) {
        SCOPED_TRACE(key.first);
        const Hotkey expected{kModCtrl, key.second};
        expectParses("Ctrl+" + key.first, expected);
        EXPECT_EQ("Ctrl+" + key.first, toString(expected));
    }
}

TEST(RecenterHotkey, UT36_EveryModifierSetParsesAndRoundTripsInCanonicalOrder)
{
    for (std::uint32_t modifiers = 0; modifiers < 16; ++modifiers) {
        std::string text;
        if ((modifiers & kModCtrl) != 0) text += "Ctrl+";
        if ((modifiers & kModAlt) != 0) text += "Alt+";
        if ((modifiers & kModShift) != 0) text += "Shift+";
        if ((modifiers & kModWin) != 0) text += "Win+";
        const Hotkey f13{modifiers, 0x7C};  // F13 takes any set, none included
        expectParses(text + "F13", f13);
        EXPECT_EQ(text + "F13", toString(f13));
        if ((modifiers & (kModCtrl | kModAlt | kModWin)) != 0) {
            const Hotkey home{modifiers, kHome};
            expectParses(text + "Home", home);
            EXPECT_EQ(text + "Home", toString(home));
        } else {
            expectRefused(text + "Home");
        }
    }
}

TEST(RecenterHotkey, UT36_CaseSpacesAndOrderDontMatter)
{
    for (const char* text : {"Ctrl+Alt+Home", "ctrl+alt+home", "CTRL+ALT+HOME", "cTrL+aLt+hOmE", "Alt+Ctrl+Home", "Home+Ctrl+Alt", "Ctrl+Home+Alt",
             " Ctrl + Alt + Home ", "\tCtrl\t+ \tAlt+Home\t"}) {
        expectParses(text, kDefaultHotkey);
    }
    expectParses("win+shift+pagedown", {kModWin | kModShift, 0x22});
    expectParses("alt+numpad7", {kModAlt, 0x67});
    expectParses("ctrl+r", {kModCtrl, 0x52});
    expectParses("f24", {0, 0x87});
    EXPECT_EQ("Ctrl+Alt+Home", toString(kDefaultHotkey));
}

TEST(RecenterHotkey, UT36_ToStringIsEmptyForAKeyItDoesntKnow)
{
    for (std::uint32_t key : {0x00u, 0x0Du, 0x1Bu, 0x2Cu, 0x6Au, 0x88u, 0x10024u}) {
        SCOPED_TRACE(key);
        EXPECT_EQ("", toString({kModCtrl, key}));
    }
}

TEST(RecenterHotkey, UT36_EqualityComparesModifiersAndKey)
{
    EXPECT_TRUE(kDefaultHotkey == (Hotkey{kModAlt | kModCtrl, kHome}));
    EXPECT_FALSE(kDefaultHotkey != (Hotkey{kModAlt | kModCtrl, kHome}));
    EXPECT_TRUE(kDefaultHotkey != (Hotkey{kModCtrl, kHome}));
    EXPECT_TRUE(kDefaultHotkey != (Hotkey{kModAlt | kModCtrl, 0x23}));
}

TEST(RecenterHotkey, UT36_EmptyTextOrPartIsRefused)
{
    for (const char* text : {"", " ", "\t", "+", "Ctrl+", "+Home", "Ctrl++Home", "Ctrl+ +Home", "Ctrl+Alt+Home+"}) expectRefused(text);
}

TEST(RecenterHotkey, UT36_UnknownNamesAreRefused)
{
    for (const char* text : {"Ctrl+Hom", "Ctrl+Escape", "Ctrl+F0", "Ctrl+F25", "Ctrl+F01", "Ctrl+Numpad", "Ctrl+Numpad10", "Ctrl+Page Up", "Ctrl+;",
             "Control+Home", "Super+Home", "Ctrl-Alt-Home", "Ctrl+10", "Ctrl+\xC3\x84"}) {
        expectRefused(text);
    }
}

TEST(RecenterHotkey, UT36_ModifierTwiceIsRefused)
{
    for (const char* text : {"Ctrl+Ctrl+Home", "Ctrl+Alt+ctrl+Home", "Alt+Home+Alt", "Win+Win+F13", "Ctrl+Shift+Shift+A"}) expectRefused(text);
}

TEST(RecenterHotkey, UT36_NoKeyOrMoreThanOneIsRefused)
{
    for (const char* text : {"Ctrl", "Ctrl+Alt", "Ctrl+Alt+Shift+Win", "Ctrl+Home+End", "Ctrl+A+B", "Ctrl+Home+Home", "F13+F14"}) expectRefused(text);
}

TEST(RecenterHotkey, UT36_PlainKeysNeedAModifierExceptF13ToF24)
{
    for (const auto& key : allKeys()) {
        const bool standsAlone = key.second >= 0x7C && key.second <= 0x87;  // F13-F24
        if (standsAlone) {
            expectParses(key.first, {0, key.second});
            expectParses("Shift+" + key.first, {kModShift, key.second});
        } else {
            expectRefused(key.first);
            expectRefused("Shift+" + key.first);
        }
    }
}

TEST(RecenterHotkey, UT36_ShiftWithANumpadKeyIsRefused)
{
    for (std::uint32_t i = 0; i <= 9; ++i) {
        const std::string digit = std::to_string(i);
        for (const char* others : {"Ctrl+", "Alt+", "Win+", "Ctrl+Alt+", "Ctrl+Alt+Win+"}) {
            expectRefused(std::string(others) + "Shift+Numpad" + digit);
        }
        expectRefused("numpad" + digit + "+shift+ctrl");
        // Without Shift, and Shift with the digit row, both stay allowed.
        expectParses("Ctrl+Alt+Win+Numpad" + digit, {kModCtrl | kModAlt | kModWin, 0x60 + i});
        expectParses("Ctrl+Shift+" + digit, {kModCtrl | kModShift, 0x30 + i});
    }
    Hotkey out;
    std::string error;
    EXPECT_FALSE(parseHotkey("Ctrl+Shift+Numpad5", out, error));
    EXPECT_TRUE(contains(error, "Windows")) << error;  // the reason, not only the text repeated
}

TEST(RecenterHotkey, UT36_CtrlAltDeleteIsRefused)
{
    for (const char* text : {"Ctrl+Alt+Delete", "delete+alt+ctrl", "Ctrl+Alt+Shift+Delete", "Ctrl+Alt+Win+Delete"}) expectRefused(text);
    expectParses("Ctrl+Delete", {kModCtrl, 0x2E});
    expectParses("Alt+Delete", {kModAlt, 0x2E});
}

// ---- The "recenter" section ----------------------------------------------------------

TEST(RecenterConfig, UT36_ShippedFileGivesCtrlAltHome)
{
    const SectionResult r = parseRecenterSection(shippedLauncherJson());
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(r.sectionMissing);
    EXPECT_TRUE(r.hotkey == kDefaultHotkey);
    EXPECT_EQ("Ctrl+Alt+Home", toString(r.hotkey));
}

TEST(RecenterConfig, UT36_SectionIsReadWithoutCheckingTheRest)
{
    const SectionResult r = parseRecenterSection(withHotkey("shift + win + f5"));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.hotkey == (Hotkey{kModShift | kModWin, 0x74}));
    EXPECT_TRUE(parseRecenterSection("{ \"games\": 3, \"recenter\": { \"hotkey\": \"F13\" } }").ok);
}

TEST(RecenterConfig, UT36_MissingSectionIsToldApartFromABrokenOne)
{
    for (const std::string& text : {std::string("{}"), gameList("")}) {
        const SectionResult r = parseRecenterSection(text);
        EXPECT_FALSE(r.ok);
        EXPECT_TRUE(r.sectionMissing) << text;
    }
    for (const std::string& text : {std::string(""), std::string("{ not json"), std::string("{ \"recenter\": "), std::string("[]")}) {
        SCOPED_TRACE(text);
        const SectionResult r = parseRecenterSection(text);
        EXPECT_FALSE(r.ok);
        EXPECT_FALSE(r.sectionMissing);
        EXPECT_FALSE(r.error.empty());
    }
}

TEST(RecenterConfig, UT36_BrokenSectionIsRefusedNamingTheField)
{
    struct Case {
        const char* value;
        const char* field;
    };
    const Case cases[] = {
        {"null", "recenter"},
        {"\"Ctrl+Alt+Home\"", "recenter"},
        {"[]", "recenter"},
        {"{}", "recenter.hotkey"},
        {"{ \"hotkey\": 36 }", "recenter.hotkey"},
        {"{ \"hotkey\": null }", "recenter.hotkey"},
        {"{ \"hotkey\": [\"Ctrl\", \"Home\"] }", "recenter.hotkey"},
        {"{ \"hotkey\": \"\" }", "recenter.hotkey"},
        {"{ \"hotkey\": \"Home\" }", "recenter.hotkey"},
        {"{ \"hotkey\": \"Ctrl+Alt+Delete\" }", "recenter.hotkey"},
        {"{ \"hotkey\": \"Ctrl+Shift+Numpad0\" }", "recenter.hotkey"},
        {"{ \"hotkey\": \"Ctrl+Alt+Home\", \"button\": 3 }", "recenter.button"},
        {"{ \"Hotkey\": \"Ctrl+Alt+Home\" }", "recenter.Hotkey"},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.value);
        const SectionResult r = parseRecenterSection(withRecenter(c.value));
        EXPECT_FALSE(r.ok);
        EXPECT_FALSE(r.sectionMissing);
        EXPECT_TRUE(contains(r.error, c.field)) << r.error;
    }
    // Line and column of the value, in the form of the header's example.
    const SectionResult r = parseRecenterSection(withHotkey("Home"));
    EXPECT_FALSE(r.ok);
    EXPECT_TRUE(contains(r.error, "recenter.hotkey (line 3 column 15)")) << r.error;
}

TEST(RecenterConfig, UT36_LoadTakesThePersonsCopyThenTheBundledOne)
{
    const fs::path dataRoot = fs::path("/fake/local");
    const fs::path exeDir = fs::path("/fake/bundle");
    const fs::path user = (dataRoot / "SimRacingXR" / "config" / "launcher.json").lexically_normal();
    const fs::path bundled = (exeDir / "config" / "launcher.json").lexically_normal();
    const std::string u = user.generic_string(), b = bundled.generic_string();
    std::map<std::string, std::optional<std::string>> files;  // nullopt: there, but can't be read
    const auto load = [&]() {
        return loadRecenterConfig(
            dataRoot, exeDir, [&](const fs::path& p) { return files.count(p.lexically_normal().generic_string()) != 0; },
            [&](const fs::path& p) -> std::optional<std::string> {
                const auto it = files.find(p.lexically_normal().generic_string());
                return it == files.end() ? std::nullopt : it->second;
            });
    };

    // Only the bundled copy.
    files[b] = shippedLauncherJson();
    ConfigLoad l = load();
    ASSERT_TRUE(l.ok) << l.error;
    EXPECT_EQ(bundled, l.source.lexically_normal());
    EXPECT_TRUE(l.hotkey == kDefaultHotkey);
    EXPECT_TRUE(l.notes.empty());

    // The person's copy wins.
    files[u] = withHotkey("F13");
    l = load();
    ASSERT_TRUE(l.ok) << l.error;
    EXPECT_EQ(user, l.source.lexically_normal());
    EXPECT_TRUE(l.hotkey == (Hotkey{0, 0x7C}));
    EXPECT_TRUE(l.notes.empty());

    // A person's copy from before recenter: skipped with a note that names it.
    files[u] = gameList("");
    l = load();
    ASSERT_TRUE(l.ok) << l.error;
    EXPECT_EQ(bundled, l.source.lexically_normal());
    EXPECT_TRUE(l.hotkey == kDefaultHotkey);
    ASSERT_EQ(1u, l.notes.size());
    EXPECT_TRUE(contains(l.notes[0], "launcher.json")) << l.notes[0];

    // A broken one, or one that can't be read, is refused and named, not skipped.
    const std::pair<std::optional<std::string>, const char*> broken[] = {
        {withHotkey("Home"), "recenter.hotkey"}, {std::string("{ not json"), "launcher.json"}, {std::nullopt, "launcher.json"}};
    for (const auto& c : broken) {
        SCOPED_TRACE(c.first.value_or("(can't be read)"));
        files[u] = c.first;
        l = load();
        EXPECT_FALSE(l.ok);
        EXPECT_EQ(user, l.source.lexically_normal());
        EXPECT_TRUE(contains(l.error, "launcher.json")) << l.error;
        EXPECT_TRUE(contains(l.error, c.second)) << l.error;
    }

    // Neither has the section, then no file at all.
    files[u] = gameList("");
    files[b] = gameList("");
    l = load();
    EXPECT_FALSE(l.ok);
    EXPECT_FALSE(l.error.empty());
    EXPECT_EQ(2u, l.notes.size());
    files.clear();
    l = load();
    EXPECT_FALSE(l.ok);
    EXPECT_FALSE(l.error.empty());
}

TEST(RecenterConfig, UT36_SrxrAcceptsAndIgnoresTheSection)
{
    namespace cli = srxr::frontend::cli;
    const cli::GameListResult shipped = cli::parseGameList(shippedLauncherJson());
    EXPECT_TRUE(shipped.ok) << shipped.error;
    for (const char* member : {"", ", \"recenter\": { \"hotkey\": \"Ctrl+Alt+Home\" }", ", \"recenter\": { \"hotkey\": \"Home\" }"}) {
        SCOPED_TRACE(member);
        const cli::GameListResult r = cli::parseGameList(gameList(member));
        ASSERT_TRUE(r.ok) << r.error;  // a hotkey the launcher refuses doesn't stop srxr
        EXPECT_EQ(1u, r.list.games.size());
    }
    const cli::GameListResult misspelt = cli::parseGameList(gameList(", \"recentre\": { \"hotkey\": \"Ctrl+Alt+Home\" }"));
    EXPECT_FALSE(misspelt.ok);
    EXPECT_TRUE(contains(misspelt.error, "recentre")) << misspelt.error;
}

// ---- The request file ------------------------------------------------------------------

TEST(RecenterRequest, UT36_PathAndText)
{
    EXPECT_STREQ("recenter.request", kRequestFileName);
    const fs::path root = fs::path("/data") / "x" / "..";
    EXPECT_EQ((fs::path("/data") / "SimRacingXR" / "config" / "recenter.request").lexically_normal(), requestFilePath(root));
    EXPECT_TRUE(requestFilePath({}).empty());

    const std::time_t time = 1782320788;  // 2026-06-24T17:06:28Z
    EXPECT_EQ("2026-06-24T17:06:28Z recenter request 3\n", requestText(time, 3));
    EXPECT_EQ("1970-01-01T00:00:00Z recenter request 18446744073709551615\n", requestText(0, UINT64_MAX));
}

TEST(RecenterRequest, UT36_LayerCountsEachRequestTheLauncherWrites)
{
    // The two sides of the file: replaced in one step, watched as the layer does.
    TempFolder dir;
    const fs::path file = requestFilePath(dir.path());
    std::atomic<std::uint32_t> requests{0};
    srxr::RecenterWatcher watcher([file]() { return srxr::stampFile(file); }, requests);
    EXPECT_FALSE(watcher.poll());
    for (std::uint32_t i = 1; i <= 3; ++i) {
        SCOPED_TRACE(i);
        std::string error;
        // The same length each time: only the write time tells them apart.
        ASSERT_TRUE(srxr::frontend::writeFileAtomic(file, requestText(1782320788, i), srxr::frontend::replaceFileStd, error)) << error;
        EXPECT_TRUE(watcher.poll());
        EXPECT_EQ(i, requests.load());
        EXPECT_FALSE(watcher.poll()) << "one press, one request";
        std::this_thread::sleep_for(std::chrono::milliseconds(50));  // presses are further apart than the file clock's tick
    }
}
