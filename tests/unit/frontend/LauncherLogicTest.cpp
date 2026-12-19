// UT-31 (proposed): LauncherLogic, the portable decisions of SimRacingXR_Launcher
// (milestone M1; IF-09, IF-10, IT-01). Written from the design in
// src/frontend/Launcher/LauncherLogic.h and src/frontend/Launcher/README.md, and for the
// console header from installer/dev/Start-BenchWithLayer.ps1, whose lines the header
// says it repeats:
//
// - pathToUtf8 / utf8ToPath round-trip UTF-8, including non-ASCII.
// - defaultLauncherPaths gives the release bundle layout beside the launcher's exe and
//   the per-user files under <dataRoot>/SimRacingXR, lexically normal; an empty
//   dataRoot leaves the per-user paths empty; layerLog is kept as given.
// - The bench's environment: buildChildEnvironment sets the manifest's enable
//   variable to 1 and removes its disable variable (WithLayer), or the reverse
//   (WithoutLayer); names match case-insensitively, so an existing lower-case spelling
//   is replaced, not doubled; XR_LOADER_DEBUG only when asked; a duplicate name keeps
//   its first entry; empty entries are dropped; hidden "=C:=C:\dir" entries are kept;
//   the result is sorted by upper-cased name byte by byte, as CreateProcess wants
//   (so "AB" before "A_B", and "ProgramFiles" before "ProgramFiles(x86)").
// - quoteCommandLineArgument and buildCommandLine read back unchanged through the
//   CommandLineToArgvW rules (a reference parser here), quote only when needed, and
//   keep the extra arguments as typed.
// - benchConsoleHeader has the "# ..." lines of Start-BenchWithLayer.ps1.
// - manifestWarnings: nothing for a good manifest; something for an invalid one, one
//   without enable_environment, or a library_path that finds no DLL.
// - The two headlines from SystemStatus states and their levels.
// - lastLines with "\n" and "\r\n", no trailing newline; readFileTail with no cut
//   line; readWholeFile; nullopt for a missing file.
// - utcIso and runLogFileName in UTC, whatever the local time zone.
// - runLogWarnings: none for a clean finished run with the layer; one or more for each
//   reason the header lists. The layer log's write time gets 1 s of slack against the
//   start time (file time stamps are coarse): written 1 s before the start is fine,
//   2 s before is stale. The slack is not in the header; it was given with the task.
// - runLogHeaderLines carries the launcher version, how the bench was started, the
//   confirmed warnings and the FAIL reasons.
//
// No window, process, registry or OpenXR call is used; files only in a temp folder.

#include <gtest/gtest.h>

#include "LauncherLogic.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using srxr::diagnostics::StatusLevel;
using srxr::diagnostics::SystemStatus;
using srxr::frontend::LayerMode;
using srxr::frontend::LayerVariables;
using srxr::frontend::RunLogContext;
using srxr::openxr::LayerManifestInfo;

namespace
{
// An absolute root on this platform.
fs::path root()
{
#ifdef _WIN32
    return fs::path("C:\\");
#else
    return fs::path("/");
#endif
}

bool samePath(const fs::path& a, const fs::path& b) { return a.lexically_normal() == b.lexically_normal(); }

std::string upperAscii(std::string s)
{
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

std::string nameOf(const std::string& entry) { return srxr::frontend::environmentName(entry); }

// The entries whose name equals `name` case-insensitively (ASCII).
std::vector<std::string> entriesNamed(const std::vector<std::string>& env, const std::string& name)
{
    std::vector<std::string> out;
    for (const auto& e : env)
        if (upperAscii(nameOf(e)) == upperAscii(name)) out.push_back(e);
    return out;
}

std::string valueOf(const std::string& entry) { return entry.substr(nameOf(entry).size() + 1); }

const LayerVariables kVars{"SRXR_LAYER_ENABLE", "SRXR_LAYER_DISABLE"};

// ---- Reference CommandLineToArgvW (documented Microsoft C/C++ rules) -------------
//
// First argument (the program name): from a leading quote up to the next quote, or
// up to the first space or tab; backslashes are literal. Later arguments: whitespace
// separates outside quotes; 2n backslashes before a quote give n backslashes and the
// quote toggles quoting; 2n+1 give n backslashes and a literal quote; backslashes not
// before a quote are literal; inside quotes, "" gives a literal quote.
std::vector<std::string> commandLineToArgv(const std::string& cmd)
{
    std::vector<std::string> args;
    std::size_t i = 0;
    const std::size_t n = cmd.size();

    // Program name.
    std::string prog;
    if (i < n && cmd[i] == '"') {
        ++i;
        while (i < n && cmd[i] != '"') prog += cmd[i++];
        if (i < n) ++i;  // closing quote
    } else {
        while (i < n && cmd[i] != ' ' && cmd[i] != '\t') prog += cmd[i++];
    }
    args.push_back(prog);

    for (;;) {
        while (i < n && (cmd[i] == ' ' || cmd[i] == '\t')) ++i;
        if (i >= n) break;
        std::string arg;
        bool inQuotes = false;
        while (i < n) {
            if (!inQuotes && (cmd[i] == ' ' || cmd[i] == '\t')) break;
            if (cmd[i] == '\\') {
                std::size_t slashes = 0;
                while (i < n && cmd[i] == '\\') {
                    ++slashes;
                    ++i;
                }
                if (i < n && cmd[i] == '"') {
                    arg.append(slashes / 2, '\\');
                    if (slashes % 2 == 1) {
                        arg += '"';
                        ++i;
                    }
                    // even: the quote is handled on the next turn
                } else {
                    arg.append(slashes, '\\');
                }
                continue;
            }
            if (cmd[i] == '"') {
                if (inQuotes && i + 1 < n && cmd[i + 1] == '"') {
                    arg += '"';
                    i += 2;
                    continue;
                }
                inQuotes = !inQuotes;
                ++i;
                continue;
            }
            arg += cmd[i++];
        }
        args.push_back(arg);
    }
    return args;
}

// The argument as read back when it follows a program name.
std::string readBack(const std::string& quoted)
{
    const auto argv = commandLineToArgv("p.exe " + quoted);
    EXPECT_EQ(argv.size(), 2u) << "command line: p.exe " << quoted;
    return argv.size() == 2 ? argv[1] : std::string("<" + std::to_string(argv.size() - 1) + " args>");
}

// A fresh temp folder per test.
class LauncherFiles : public ::testing::Test
{
protected:
    fs::path dir_;

    void SetUp() override
    {
        static std::atomic<int> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir_ = fs::temp_directory_path() / ("srxr_ut31_" + std::to_string(stamp) + "_" + std::to_string(counter++));
        fs::create_directories(dir_);
    }

    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(dir_, ec);
    }

    fs::path write(const std::string& name, const std::string& bytes)
    {
        const fs::path p = dir_ / name;
        std::ofstream out(p, std::ios::binary);
        out << bytes;
        return p;
    }

    LayerManifestInfo goodInfo(const std::string& libraryPath = "./SimRacingXR_Layer.dll")
    {
        LayerManifestInfo info;
        info.valid = true;
        info.fileFormatVersion = "1.0.0";
        info.name = "XR_APILAYER_SRXR_simracingxr";
        info.libraryPath = libraryPath;
        info.apiVersion = "1.0";
        info.implementationVersion = "1";
        info.description = "SimRacingXR";
        info.enableEnvironment = "SRXR_LAYER_ENABLE";
        info.disableEnvironment = "SRXR_LAYER_DISABLE";
        return info;
    }
};

// ---- SystemStatus states for the headlines ----------------------------------------

srxr::diagnostics::StatusLine line(const std::string& name, const std::string& state, StatusLevel level)
{
    srxr::diagnostics::StatusLine l;
    l.name = name;
    l.state = state;
    l.level = level;
    l.sentence = name + " " + state;
    return l;
}

StatusLevel levelForVarjoBase(const std::string& s)
{
    return s == "Running" ? StatusLevel::Green : s == "NotRunning" ? StatusLevel::Red : StatusLevel::Amber;
}
StatusLevel levelForHeadset(const std::string& s)
{
    return s == "Connected" ? StatusLevel::Green : s == "NotFound" ? StatusLevel::Red : StatusLevel::Amber;
}
StatusLevel levelForBench(const std::string& s)
{
    return s == "Running" ? StatusLevel::Green : s == "NotRunning" ? StatusLevel::Red : StatusLevel::Amber;
}
StatusLevel levelForLayer(const std::string& s)
{
    return s == "Active" ? StatusLevel::Green : s == "NotSeen" ? StatusLevel::Red : StatusLevel::Amber;
}

SystemStatus status(const std::string& varjoBase, const std::string& headset, const std::string& bench = "NotRunning",
                    const std::string& layer = "NotSeen")
{
    SystemStatus s;
    s.varjoBase = line("Varjo Base", varjoBase, levelForVarjoBase(varjoBase));
    s.openxrRuntime = line("OpenXR runtime", "Varjo", StatusLevel::Green);
    s.headset = line("Headset", headset, levelForHeadset(headset));
    s.benchApp = line("Bench app", bench, levelForBench(bench));
    s.layer = line("SimRacingXR layer", layer, levelForLayer(layer));
    s.varjoBaseVersion = "4.10.0.12";
    return s;
}

const char* levelName(StatusLevel l)
{
    return l == StatusLevel::Green ? "Green" : l == StatusLevel::Red ? "Red" : "Amber";
}

// Sets TZ for one scope, so a local-time mistake shows.
class ScopedTimeZone
{
public:
    explicit ScopedTimeZone(const char* tz)
    {
        const char* old = std::getenv("TZ");
        if (old) old_ = old;
        set(tz);
    }
    ~ScopedTimeZone() { old_ ? set(old_->c_str()) : unset(); }

private:
    std::optional<std::string> old_;
    static void set(const char* tz)
    {
#ifdef _WIN32
        _putenv_s("TZ", tz);
        _tzset();
#else
        setenv("TZ", tz, 1);
        tzset();
#endif
    }
    static void unset()
    {
#ifdef _WIN32
        _putenv_s("TZ", "");
        _tzset();
#else
        unsetenv("TZ");
        tzset();
#endif
    }
};

constexpr std::time_t kDec19At13 = 1797685200;  // 2026-12-19T13:00:00Z

RunLogContext cleanRun()
{
    RunLogContext c;
    c.lastStartMode = LayerMode::WithLayer;
    c.lastStartUnixS = 1000;
    c.benchRunning = false;
    c.layerLogExists = true;
    c.layerLogWriteUnixS = 1100;
    return c;
}

bool anyLineContains(const std::vector<std::string>& lines, const std::string& text)
{
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
}

const std::string* lineStartingWith(const std::vector<std::string>& lines, const std::string& prefix)
{
    for (const auto& l : lines)
        if (l.rfind(prefix, 0) == 0) return &l;
    return nullptr;
}
}  // namespace

// =====================================================================================
// UTF-8 paths
// =====================================================================================

TEST(LauncherPaths, UT31_Utf8PathRoundTripsAscii)
{
    const std::string text = "bench/SimRacingXR.exe";
    EXPECT_EQ(srxr::frontend::pathToUtf8(srxr::frontend::utf8ToPath(text)), text);
}

TEST(LauncherPaths, UT31_Utf8PathRoundTripsNonAscii)
{
    const std::string text = "Users/J\xC3\xB6rg/\xE6\x97\xA5\xE6\x9C\xAC/run.log";  // Jörg, 日本
    EXPECT_EQ(srxr::frontend::pathToUtf8(srxr::frontend::utf8ToPath(text)), text);
}

TEST(LauncherPaths, UT31_Utf8ToPathGivesTheSameElements)
{
    const fs::path p = srxr::frontend::utf8ToPath("a/J\xC3\xB6rg/b.txt");
    EXPECT_EQ(srxr::frontend::pathToUtf8(p.filename()), "b.txt");
    EXPECT_EQ(srxr::frontend::pathToUtf8(p.parent_path().filename()), "J\xC3\xB6rg");
}

// =====================================================================================
// defaultLauncherPaths
// =====================================================================================

TEST(LauncherPaths, UT31_BundleLayoutBesideTheLauncher)
{
    const fs::path dir = root() / "SRXR" / "bundle";
    const fs::path data = root() / "Users" / "x" / "AppData" / "Local";
    const fs::path layerLog = data / "SimRacingXR" / "logs" / "SimRacingXR_Layer.log";
    const auto p = srxr::frontend::defaultLauncherPaths(dir / "SimRacingXR_Launcher.exe", data, layerLog);

    EXPECT_TRUE(samePath(p.launcherDir, dir)) << p.launcherDir;
    EXPECT_TRUE(samePath(p.benchExe, dir / "bench" / "SimRacingXR.exe")) << p.benchExe;
    EXPECT_TRUE(samePath(p.layerManifest, dir / "layer" / "SimRacingXR_Layer.json")) << p.layerManifest;
    EXPECT_TRUE(samePath(p.runlogExe, dir / "srxr_runlog.exe")) << p.runlogExe;
    EXPECT_TRUE(samePath(p.scriptsDir, dir / "scripts")) << p.scriptsDir;
}

TEST(LauncherPaths, UT31_PerUserFilesUnderDataRoot)
{
    const fs::path dir = root() / "SRXR";
    const fs::path data = root() / "Users" / "x" / "AppData" / "Local";
    const auto p = srxr::frontend::defaultLauncherPaths(dir / "SimRacingXR_Launcher.exe", data, fs::path());

    const fs::path base = data / "SimRacingXR";
    EXPECT_TRUE(samePath(p.benchWorkDir, base / "bench")) << p.benchWorkDir;
    EXPECT_TRUE(samePath(p.logsDir, base / "logs")) << p.logsDir;
    EXPECT_TRUE(samePath(p.benchConsoleLog, base / "logs" / "bench-console.log")) << p.benchConsoleLog;
    EXPECT_TRUE(samePath(p.benchConsolePrevLog, base / "logs" / "bench-console.prev.log")) << p.benchConsolePrevLog;
}

TEST(LauncherPaths, UT31_LayerLogKeptAsGiven)
{
    const fs::path layerLog = root() / "elsewhere" / "custom.log";
    const auto p = srxr::frontend::defaultLauncherPaths(root() / "SRXR" / "SimRacingXR_Launcher.exe",
                                                        root() / "data", layerLog);
    EXPECT_EQ(p.layerLog, layerLog);

    const auto q = srxr::frontend::defaultLauncherPaths(root() / "SRXR" / "SimRacingXR_Launcher.exe",
                                                        root() / "data", fs::path());
    EXPECT_TRUE(q.layerLog.empty()) << q.layerLog;
}

TEST(LauncherPaths, UT31_PathsAreLexicallyNormal)
{
    const fs::path exe = root() / "SRXR" / "x" / ".." / "." / "SimRacingXR_Launcher.exe";
    const fs::path data = root() / "data" / "y" / "..";
    const auto p = srxr::frontend::defaultLauncherPaths(exe, data, fs::path());

    for (const fs::path* path : {&p.launcherDir, &p.benchExe, &p.layerManifest, &p.runlogExe, &p.scriptsDir,
                                 &p.benchWorkDir, &p.logsDir, &p.benchConsoleLog, &p.benchConsolePrevLog}) {
        EXPECT_EQ(*path, path->lexically_normal()) << *path;
        EXPECT_EQ(path->generic_string().find("/../"), std::string::npos) << *path;
        EXPECT_EQ(path->generic_string().find("/./"), std::string::npos) << *path;
    }
    EXPECT_TRUE(samePath(p.launcherDir, root() / "SRXR")) << p.launcherDir;
    EXPECT_TRUE(samePath(p.logsDir, root() / "data" / "SimRacingXR" / "logs")) << p.logsDir;
}

TEST(LauncherPaths, UT31_EmptyDataRootLeavesPerUserPathsEmpty)
{
    const fs::path layerLog = root() / "tmp" / "SimRacingXR_Layer.log";
    const auto p = srxr::frontend::defaultLauncherPaths(root() / "SRXR" / "SimRacingXR_Launcher.exe", fs::path(), layerLog);
    EXPECT_TRUE(p.benchWorkDir.empty()) << p.benchWorkDir;
    EXPECT_TRUE(p.logsDir.empty()) << p.logsDir;
    EXPECT_TRUE(p.benchConsoleLog.empty()) << p.benchConsoleLog;
    EXPECT_TRUE(p.benchConsolePrevLog.empty()) << p.benchConsolePrevLog;
    // The bundle paths do not depend on the data root.
    EXPECT_TRUE(samePath(p.benchExe, root() / "SRXR" / "bench" / "SimRacingXR.exe")) << p.benchExe;
    EXPECT_EQ(p.layerLog, layerLog);
}

// =====================================================================================
// Environment names and order
// =====================================================================================

TEST(LauncherEnvironment, UT31_LayerModeNames)
{
    EXPECT_STREQ(srxr::frontend::toString(LayerMode::WithLayer), "with layer");
    EXPECT_STREQ(srxr::frontend::toString(LayerMode::WithoutLayer), "without layer");
}

TEST(LauncherEnvironment, UT31_EnvironmentNameIsUpToTheFirstEquals)
{
    EXPECT_EQ(nameOf("PATH=C:\\Windows"), "PATH");
    EXPECT_EQ(nameOf("A=b=c"), "A");
    EXPECT_EQ(nameOf("EMPTY="), "EMPTY");
}

TEST(LauncherEnvironment, UT31_HiddenDriveEntryNameKeepsLeadingEquals)
{
    EXPECT_EQ(nameOf("=C:=C:\\dir"), "=C:");
    EXPECT_EQ(nameOf("=ExitCode=00000000"), "=ExitCode");
}

TEST(LauncherEnvironment, UT31_EntryWithoutEqualsIsAllName)
{
    EXPECT_EQ(nameOf("NOVALUE"), "NOVALUE");
}

TEST(LauncherEnvironment, UT31_NamesCompareCaseInsensitively)
{
    using srxr::frontend::environmentNamesEqual;
    EXPECT_TRUE(environmentNamesEqual("Path", "PATH"));
    EXPECT_TRUE(environmentNamesEqual("srxr_layer_enable", "SRXR_LAYER_ENABLE"));
    EXPECT_FALSE(environmentNamesEqual("PATH", "PAT"));
    EXPECT_FALSE(environmentNamesEqual("A_B", "AB"));
    EXPECT_TRUE(environmentNamesEqual("", ""));
}

TEST(LauncherEnvironment, UT31_NonAsciiBytesCompareAsTheyAre)
{
    using srxr::frontend::environmentNamesEqual;
    EXPECT_TRUE(environmentNamesEqual("X\xC3\xA9", "x\xC3\xA9"));    // é: same bytes
    EXPECT_FALSE(environmentNamesEqual("X\xC3\xA9", "X\xC3\x89"));   // é vs É: other bytes, no folding
}

TEST(LauncherEnvironment, UT31_OrderUpperCasesSoUnderscoreSortsAfterLetters)
{
    using srxr::frontend::environmentNameLess;
    EXPECT_TRUE(environmentNameLess("AB", "A_B"));
    EXPECT_FALSE(environmentNameLess("A_B", "AB"));
    // Lower case is upper-cased first: '_' (0x5F) is above 'B' but below 'b' (0x62).
    EXPECT_TRUE(environmentNameLess("ab", "A_B"));
    EXPECT_FALSE(environmentNameLess("a_b", "AB"));
}

TEST(LauncherEnvironment, UT31_OrderIsCaseInsensitive)
{
    using srxr::frontend::environmentNameLess;
    EXPECT_TRUE(environmentNameLess("apple", "Banana"));
    EXPECT_TRUE(environmentNameLess("Apple", "banana"));
    EXPECT_FALSE(environmentNameLess("path", "PATH"));
    EXPECT_FALSE(environmentNameLess("PATH", "path"));
}

TEST(LauncherEnvironment, UT31_OrderShorterPrefixFirstAndHiddenEntriesFirst)
{
    using srxr::frontend::environmentNameLess;
    EXPECT_TRUE(environmentNameLess("A", "AB"));
    EXPECT_FALSE(environmentNameLess("AB", "A"));
    EXPECT_TRUE(environmentNameLess("ProgramFiles", "ProgramFiles(x86)"));
    EXPECT_TRUE(environmentNameLess("=C:", "ALLUSERSPROFILE"));
    EXPECT_FALSE(environmentNameLess("ALLUSERSPROFILE", "=C:"));
}

TEST(LauncherEnvironment, UT31_OrderOfUtf8IsCodePointOrder)
{
    using srxr::frontend::environmentNameLess;
    // Bytes compared unsigned: a non-ASCII lead byte sorts after every ASCII letter.
    EXPECT_TRUE(environmentNameLess("Z", "\xC3\x84"));       // Z < Ä
    EXPECT_FALSE(environmentNameLess("\xC3\x84", "Z"));
    EXPECT_TRUE(environmentNameLess("\xC3\xA9", "\xE2\x82\xAC"));  // U+00E9 < U+20AC
}

// =====================================================================================
// buildChildEnvironment
// =====================================================================================

TEST(LauncherEnvironment, UT31_WithLayerSetsEnableAndRemovesDisable)
{
    const std::vector<std::string> parent{"PATH=C:\\Windows", "SRXR_LAYER_DISABLE=1", "TEMP=C:\\t"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "");

    const auto enable = entriesNamed(env, "SRXR_LAYER_ENABLE");
    ASSERT_EQ(enable.size(), 1u);
    EXPECT_EQ(valueOf(enable[0]), "1");
    EXPECT_TRUE(entriesNamed(env, "SRXR_LAYER_DISABLE").empty());
    EXPECT_EQ(entriesNamed(env, "PATH"), std::vector<std::string>{"PATH=C:\\Windows"});
    EXPECT_EQ(entriesNamed(env, "TEMP"), std::vector<std::string>{"TEMP=C:\\t"});
    EXPECT_EQ(env.size(), 3u);
}

TEST(LauncherEnvironment, UT31_WithoutLayerRemovesEnableAndSetsDisable)
{
    const std::vector<std::string> parent{"PATH=C:\\Windows", "SRXR_LAYER_ENABLE=1"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithoutLayer, "");

    EXPECT_TRUE(entriesNamed(env, "SRXR_LAYER_ENABLE").empty());
    const auto disable = entriesNamed(env, "SRXR_LAYER_DISABLE");
    ASSERT_EQ(disable.size(), 1u);
    EXPECT_EQ(valueOf(disable[0]), "1");
    EXPECT_EQ(env.size(), 2u);
}

TEST(LauncherEnvironment, UT31_ExistingLowerCaseEnableIsReplacedNotDoubled)
{
    const std::vector<std::string> parent{"srxr_layer_enable=0", "Srxr_Layer_Disable=1", "PATH=x"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "");

    const auto enable = entriesNamed(env, "SRXR_LAYER_ENABLE");
    ASSERT_EQ(enable.size(), 1u) << "one entry per name, whatever its case";
    EXPECT_EQ(valueOf(enable[0]), "1");
    EXPECT_TRUE(entriesNamed(env, "SRXR_LAYER_DISABLE").empty());
}

TEST(LauncherEnvironment, UT31_ExistingLowerCaseDisableIsReplacedWithoutLayer)
{
    const std::vector<std::string> parent{"srxr_layer_disable=0", "srxr_layer_enable=1"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithoutLayer, "");

    const auto disable = entriesNamed(env, "SRXR_LAYER_DISABLE");
    ASSERT_EQ(disable.size(), 1u);
    EXPECT_EQ(valueOf(disable[0]), "1");
    EXPECT_TRUE(entriesNamed(env, "SRXR_LAYER_ENABLE").empty());
}

TEST(LauncherEnvironment, UT31_HiddenDriveEntriesAreKept)
{
    const std::vector<std::string> parent{"PATH=x", "=C:=C:\\work", "=D:=D:\\games", "=ExitCode=00000000"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "");

    for (const char* e : {"=C:=C:\\work", "=D:=D:\\games", "=ExitCode=00000000"})
        EXPECT_NE(std::find(env.begin(), env.end(), e), env.end()) << e;
    // And they sort first: '=' is below every letter.
    ASSERT_GE(env.size(), 3u);
    EXPECT_EQ(env[0], "=C:=C:\\work");
    EXPECT_EQ(env[1], "=D:=D:\\games");
    EXPECT_EQ(env[2], "=ExitCode=00000000");
}

TEST(LauncherEnvironment, UT31_ResultIsSortedAsWindowsWants)
{
    const std::vector<std::string> parent{"windir=C:\\Windows", "A_B=2", "ProgramFiles(x86)=C:\\PF86", "AB=1",
                                          "ProgramFiles=C:\\PF", "=C:=C:\\", "Path=C:\\bin", "a=0"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, LayerVariables{}, LayerMode::WithLayer, "");

    const std::vector<std::string> expected{"=C:=C:\\", "a=0", "AB=1", "A_B=2", "Path=C:\\bin",
                                            "ProgramFiles=C:\\PF", "ProgramFiles(x86)=C:\\PF86", "windir=C:\\Windows"};
    EXPECT_EQ(env, expected);
}

TEST(LauncherEnvironment, UT31_ResultIsSortedWithAddedVariables)
{
    const std::vector<std::string> parent{"ZZZ=1", "PATH=x", "AAA=1"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "info");
    ASSERT_EQ(env.size(), 5u);
    for (std::size_t i = 1; i < env.size(); ++i)
        EXPECT_FALSE(srxr::frontend::environmentNameLess(nameOf(env[i]), nameOf(env[i - 1])))
            << env[i - 1] << " before " << env[i];
}

TEST(LauncherEnvironment, UT31_LoaderDebugOnlyWhenAsked)
{
    const std::vector<std::string> parent{"PATH=x"};
    const auto off = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "");
    EXPECT_TRUE(entriesNamed(off, srxr::frontend::kLoaderDebugVariable).empty());

    const auto on = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "info");
    EXPECT_EQ(entriesNamed(on, "XR_LOADER_DEBUG"), std::vector<std::string>{"XR_LOADER_DEBUG=info"});

    const auto without = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithoutLayer, "all");
    EXPECT_EQ(entriesNamed(without, "XR_LOADER_DEBUG"), std::vector<std::string>{"XR_LOADER_DEBUG=all"});
}

TEST(LauncherEnvironment, UT31_LoaderDebugReplacesAnExistingSpelling)
{
    const std::vector<std::string> parent{"xr_loader_debug=error", "PATH=x"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "info");
    const auto dbg = entriesNamed(env, "XR_LOADER_DEBUG");
    ASSERT_EQ(dbg.size(), 1u);
    EXPECT_EQ(valueOf(dbg[0]), "info");
}

TEST(LauncherEnvironment, UT31_DuplicateNameKeepsFirstEntry)
{
    const std::vector<std::string> parent{"Path=first", "PATH=second", "path=third", "TEMP=a", "TEMP=b"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "");
    EXPECT_EQ(entriesNamed(env, "PATH"), std::vector<std::string>{"Path=first"});
    EXPECT_EQ(entriesNamed(env, "TEMP"), std::vector<std::string>{"TEMP=a"});
}

TEST(LauncherEnvironment, UT31_EmptyEntriesAreDropped)
{
    const std::vector<std::string> parent{"", "PATH=x", ""};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "");
    EXPECT_EQ(std::count(env.begin(), env.end(), std::string()), 0);
    EXPECT_EQ(env.size(), 2u);  // PATH and the enable variable
}

TEST(LauncherEnvironment, UT31_ValuesAreKeptByteForByte)
{
    const std::string odd = "ODD=a=b;C:\\x y\\;\xC3\xB6";
    const std::vector<std::string> parent{odd, "EMPTY="};
    const auto env = srxr::frontend::buildChildEnvironment(parent, kVars, LayerMode::WithLayer, "");
    EXPECT_NE(std::find(env.begin(), env.end(), odd), env.end());
    EXPECT_NE(std::find(env.begin(), env.end(), "EMPTY="), env.end());
}

TEST(LauncherEnvironment, UT31_EmptyVariableNamesAreLeftAlone)
{
    const std::vector<std::string> parent{"PATH=x", "SRXR_LAYER_ENABLE=7"};
    const LayerVariables onlyDisable{"", "SRXR_LAYER_DISABLE"};
    const auto env = srxr::frontend::buildChildEnvironment(parent, onlyDisable, LayerMode::WithLayer, "");
    for (const auto& e : env) EXPECT_FALSE(nameOf(e).empty()) << "entry with empty name: " << e;
    EXPECT_EQ(std::find(env.begin(), env.end(), "=1"), env.end());
    // No enable name given: an unrelated variable of that spelling is not touched.
    EXPECT_EQ(entriesNamed(env, "SRXR_LAYER_ENABLE"), std::vector<std::string>{"SRXR_LAYER_ENABLE=7"});

    const auto none = srxr::frontend::buildChildEnvironment(parent, LayerVariables{}, LayerMode::WithoutLayer, "");
    EXPECT_EQ(none.size(), 2u);
    EXPECT_EQ(std::find(none.begin(), none.end(), "=1"), none.end());
}

TEST(LauncherEnvironment, UT31_EmptyParentGivesOnlyTheLayerVariable)
{
    const auto env = srxr::frontend::buildChildEnvironment({}, kVars, LayerMode::WithLayer, "");
    EXPECT_EQ(env, std::vector<std::string>{"SRXR_LAYER_ENABLE=1"});
    const auto off = srxr::frontend::buildChildEnvironment({}, kVars, LayerMode::WithoutLayer, "");
    EXPECT_EQ(off, std::vector<std::string>{"SRXR_LAYER_DISABLE=1"});
}

// =====================================================================================
// Command line
// =====================================================================================

TEST(LauncherCommandLine, UT31_PlainArgumentIsNotQuoted)
{
    using srxr::frontend::quoteCommandLineArgument;
    EXPECT_EQ(quoteCommandLineArgument("--use-hands"), "--use-hands");
    EXPECT_EQ(quoteCommandLineArgument("C:\\dir\\file.exe"), "C:\\dir\\file.exe");
    EXPECT_EQ(quoteCommandLineArgument("C:\\dir\\"), "C:\\dir\\");  // backslashes not before a quote are literal
}

TEST(LauncherCommandLine, UT31_TrailingBackslashDoubledInsideQuotes)
{
    EXPECT_EQ(srxr::frontend::quoteCommandLineArgument("C:\\a b\\"), "\"C:\\a b\\\\\"");
    EXPECT_EQ(srxr::frontend::quoteCommandLineArgument("C:\\a b\\\\"), "\"C:\\a b\\\\\\\\\"");
}

TEST(LauncherCommandLine, UT31_SpaceAndTabAreQuoted)
{
    EXPECT_EQ(srxr::frontend::quoteCommandLineArgument("a b"), "\"a b\"");
    const std::string tab = srxr::frontend::quoteCommandLineArgument("a\tb");
    ASSERT_GE(tab.size(), 2u);
    EXPECT_EQ(tab.front(), '"');
    EXPECT_EQ(tab.back(), '"');
}

TEST(LauncherCommandLine, UT31_EmptyArgumentIsAPairOfQuotes)
{
    EXPECT_EQ(srxr::frontend::quoteCommandLineArgument(""), "\"\"");
}

TEST(LauncherCommandLine, UT31_ArgumentsReadBackUnchanged)
{
    const std::vector<std::string> cases{
        "plain", "", "a b", "a\tb", "C:\\a b\\", "C:\\a b\\\\", "C:\\x\\", "say \"hi\"", "a\"b", "a\\\"b",
        "a\\\\\"b", "\\\"", "\"", "\"\"", "\\", "\\\\", "end\\ \"", "C:\\Program Files\\Varjo\\",
        "J\xC3\xB6rg \xE6\x97\xA5\xE6\x9C\xAC", "  lead and trail  "};
    for (const auto& arg : cases) {
        const std::string quoted = srxr::frontend::quoteCommandLineArgument(arg);
        EXPECT_EQ(readBack(quoted), arg) << "argument [" << arg << "] quoted as [" << quoted << "]";
    }
}

TEST(LauncherCommandLine, UT31_ExeWithSpacesIsQuotedAndReadsBack)
{
    const fs::path exe = root() / "Program Files" / "SimRacingXR" / "bench" / "SimRacingXR.exe";
    const std::string cmd = srxr::frontend::buildCommandLine(exe, "");
    ASSERT_FALSE(cmd.empty());
    EXPECT_EQ(cmd.front(), '"') << cmd;
    const auto argv = commandLineToArgv(cmd);
    ASSERT_EQ(argv.size(), 1u) << cmd;
    EXPECT_TRUE(samePath(srxr::frontend::utf8ToPath(argv[0]), exe)) << argv[0];
}

TEST(LauncherCommandLine, UT31_ExtraArgumentsFollowAsTyped)
{
    const fs::path exe = root() / "SRXR bundle" / "bench" / "SimRacingXR.exe";
    const std::string extra = "--use-hands  --name \"two words\"";
    const std::string cmd = srxr::frontend::buildCommandLine(exe, extra);
    ASSERT_GE(cmd.size(), extra.size());
    EXPECT_EQ(cmd.substr(cmd.size() - extra.size()), extra) << cmd;

    const auto argv = commandLineToArgv(cmd);
    ASSERT_EQ(argv.size(), 4u) << cmd;
    EXPECT_TRUE(samePath(srxr::frontend::utf8ToPath(argv[0]), exe)) << argv[0];
    EXPECT_EQ(argv[1], "--use-hands");
    EXPECT_EQ(argv[2], "--name");
    EXPECT_EQ(argv[3], "two words");
}

TEST(LauncherCommandLine, UT31_NonAsciiExeStaysUtf8)
{
    const fs::path exe = srxr::frontend::utf8ToPath(srxr::frontend::pathToUtf8(root()) + "J\xC3\xB6rg/b/SimRacingXR.exe");
    const std::string cmd = srxr::frontend::buildCommandLine(exe, "");
    EXPECT_NE(cmd.find("J\xC3\xB6rg"), std::string::npos) << cmd;
}

// =====================================================================================
// benchConsoleHeader (the lines of installer/dev/Start-BenchWithLayer.ps1)
// =====================================================================================

namespace
{
srxr::frontend::BenchStartInfo startInfo(LayerMode mode, const std::string& loaderDebug)
{
    srxr::frontend::BenchStartInfo s;
    s.benchExe = root() / "SRXR" / "bench" / "SimRacingXR.exe";
    s.arguments = "--use-hands";
    s.workDir = root() / "data" / "SimRacingXR" / "bench";
    s.manifest = root() / "SRXR" / "layer" / "SimRacingXR_Layer.json";
    s.manifestInfo.valid = true;
    s.manifestInfo.name = "XR_APILAYER_SRXR_simracingxr";
    s.manifestInfo.enableEnvironment = "SRXR_LAYER_ENABLE";
    s.manifestInfo.disableEnvironment = "SRXR_LAYER_DISABLE";
    s.mode = mode;
    s.loaderDebug = loaderDebug;
    s.dateUtc = "2026-12-19T13:00:00Z";
    return s;
}
}  // namespace

TEST(LauncherConsoleHeader, UT31_EveryLineIsAComment)
{
    const auto lines = srxr::frontend::benchConsoleHeader(startInfo(LayerMode::WithLayer, ""));
    ASSERT_FALSE(lines.empty());
    for (const auto& l : lines) {
        EXPECT_EQ(l.rfind("# ", 0), 0u) << l;
        EXPECT_EQ(l.find('\n'), std::string::npos) << l;
    }
}

TEST(LauncherConsoleHeader, UT31_LinesOfTheStartScript)
{
    const auto s = startInfo(LayerMode::WithLayer, "");
    const auto lines = srxr::frontend::benchConsoleHeader(s);

    const std::string* date = lineStartingWith(lines, "# bench-console.log ");
    ASSERT_NE(date, nullptr);
    EXPECT_NE(date->find(s.dateUtc), std::string::npos) << *date;

    const std::string* bench = lineStartingWith(lines, "# bench ");
    ASSERT_NE(bench, nullptr);
    EXPECT_NE(bench->find("SimRacingXR.exe"), std::string::npos) << *bench;
    EXPECT_NE(bench->find("--use-hands"), std::string::npos) << *bench;

    const std::string* work = lineStartingWith(lines, "# workdir ");
    ASSERT_NE(work, nullptr);
    EXPECT_NE(work->find(srxr::frontend::pathToUtf8(s.workDir)), std::string::npos) << *work;

    const std::string* manifest = lineStartingWith(lines, "# manifest ");
    ASSERT_NE(manifest, nullptr);
    EXPECT_NE(manifest->find("SimRacingXR_Layer.json"), std::string::npos) << *manifest;

    const std::string* layer = lineStartingWith(lines, "# layer on");
    ASSERT_NE(layer, nullptr);
    EXPECT_NE(layer->find("XR_APILAYER_SRXR_simracingxr"), std::string::npos) << *layer;
    EXPECT_NE(layer->find("SRXR_LAYER_ENABLE"), std::string::npos) << *layer;
    EXPECT_NE(layer->find("SRXR_LAYER_DISABLE"), std::string::npos) << *layer;

    const std::string* dbg = lineStartingWith(lines, "# XR_LOADER_DEBUG ");
    ASSERT_NE(dbg, nullptr);
    EXPECT_EQ(*dbg, "# XR_LOADER_DEBUG not set");
}

TEST(LauncherConsoleHeader, UT31_WithoutLayerAndLoaderDebug)
{
    const auto lines = srxr::frontend::benchConsoleHeader(startInfo(LayerMode::WithoutLayer, "info"));
    EXPECT_NE(lineStartingWith(lines, "# layer off"), nullptr);
    EXPECT_EQ(lineStartingWith(lines, "# layer on"), nullptr);
    const std::string* dbg = lineStartingWith(lines, "# XR_LOADER_DEBUG ");
    ASSERT_NE(dbg, nullptr);
    EXPECT_EQ(*dbg, "# XR_LOADER_DEBUG info");
}

// =====================================================================================
// manifestWarnings (checks the DLL on disk)
// =====================================================================================

TEST_F(LauncherFiles, UT31_GoodManifestHasNoWarnings)
{
    const fs::path manifest = write("SimRacingXR_Layer.json", "{}");
    write("SimRacingXR_Layer.dll", "MZ");
    EXPECT_TRUE(srxr::frontend::manifestWarnings(manifest, goodInfo()).empty());
}

TEST_F(LauncherFiles, UT31_GoodManifestFromDiskHasNoWarnings)
{
    const fs::path manifest = write("SimRacingXR_Layer.json", R"({
  "file_format_version": "1.0.0",
  "api_layer": {
    "name": "XR_APILAYER_SRXR_simracingxr",
    "library_path": "./SimRacingXR_Layer.dll",
    "api_version": "1.0",
    "implementation_version": "1",
    "description": "SimRacingXR",
    "enable_environment": "SRXR_LAYER_ENABLE",
    "disable_environment": "SRXR_LAYER_DISABLE"
  }
}
)");
    write("SimRacingXR_Layer.dll", "MZ");
    const auto info = srxr::openxr::readLayerManifest(manifest);
    ASSERT_TRUE(info.valid) << info.error;
    const auto w = srxr::frontend::manifestWarnings(manifest, info);
    EXPECT_TRUE(w.empty()) << (w.empty() ? "" : w.front());
}

TEST_F(LauncherFiles, UT31_InvalidManifestWarns)
{
    const fs::path manifest = write("SimRacingXR_Layer.json", "not json");
    LayerManifestInfo info;
    info.valid = false;
    info.error = "not JSON";
    EXPECT_FALSE(srxr::frontend::manifestWarnings(manifest, info).empty());
}

TEST_F(LauncherFiles, UT31_MissingEnableEnvironmentWarns)
{
    const fs::path manifest = write("SimRacingXR_Layer.json", "{}");
    write("SimRacingXR_Layer.dll", "MZ");
    auto info = goodInfo();
    info.enableEnvironment.clear();
    EXPECT_FALSE(srxr::frontend::manifestWarnings(manifest, info).empty());
}

TEST_F(LauncherFiles, UT31_MissingDllWarns)
{
    const fs::path manifest = write("SimRacingXR_Layer.json", "{}");
    EXPECT_FALSE(srxr::frontend::manifestWarnings(manifest, goodInfo()).empty());
}

TEST_F(LauncherFiles, UT31_BareLibraryFileNameWarnsEvenWithTheDllBeside)
{
    // A bare name is looked up on the system search path, not beside the manifest.
    const fs::path manifest = write("SimRacingXR_Layer.json", "{}");
    write("SimRacingXR_Layer.dll", "MZ");
    EXPECT_FALSE(srxr::frontend::manifestWarnings(manifest, goodInfo("SimRacingXR_Layer.dll")).empty());
}

TEST_F(LauncherFiles, UT31_TwoProblemsGiveTwoWarnings)
{
    const fs::path manifest = write("SimRacingXR_Layer.json", "{}");
    auto info = goodInfo();
    info.enableEnvironment.clear();
    EXPECT_GE(srxr::frontend::manifestWarnings(manifest, info).size(), 2u);
}

// =====================================================================================
// Headlines
// =====================================================================================

TEST(LauncherHeadline, UT31_VarjoRunningOnlyWithBaseRunningAndHeadsetConnected)
{
    const auto h = srxr::frontend::varjoHeadline(status("Running", "Connected"));
    EXPECT_EQ(h.level, StatusLevel::Green);
    EXPECT_EQ(h.text, "Varjo XR-4: running");
    EXPECT_FALSE(h.detail.empty());
}

TEST(LauncherHeadline, UT31_VarjoNotRunningWhenBaseNotRunningOrHeadsetNotFound)
{
    for (const auto& [base, headset] : std::vector<std::pair<std::string, std::string>>{
             {"NotRunning", "Unknown"}, {"NotRunning", "Connected"}, {"NotRunning", "NotFound"},
             {"Running", "NotFound"}, {"Unknown", "NotFound"}}) {
        const auto h = srxr::frontend::varjoHeadline(status(base, headset));
        EXPECT_EQ(h.level, StatusLevel::Red) << base << "/" << headset << ": " << levelName(h.level);
        EXPECT_EQ(h.text, "Varjo XR-4: not running") << base << "/" << headset;
        EXPECT_FALSE(h.detail.empty());
    }
}

TEST(LauncherHeadline, UT31_VarjoCantConfirmWhenPartlyKnown)
{
    for (const auto& [base, headset] : std::vector<std::pair<std::string, std::string>>{
             {"Running", "Unknown"}, {"Unknown", "Connected"}, {"Unknown", "Unknown"}}) {
        const auto h = srxr::frontend::varjoHeadline(status(base, headset));
        EXPECT_EQ(h.level, StatusLevel::Amber) << base << "/" << headset << ": " << levelName(h.level);
        EXPECT_EQ(h.text, "Varjo XR-4: can't confirm") << base << "/" << headset;
        EXPECT_FALSE(h.detail.empty());
    }
}

TEST(LauncherHeadline, UT31_AppGreenWithBenchRunningAndLayerActive)
{
    const auto h = srxr::frontend::applicationHeadline(status("Running", "Connected", "Running", "Active"));
    EXPECT_EQ(h.level, StatusLevel::Green);
    EXPECT_EQ(h.text, "SimRacingXR: bench running with layer active");
    EXPECT_FALSE(h.detail.empty());
}

TEST(LauncherHeadline, UT31_AppAmberWhenBenchRunsWithoutTheLayerSeen)
{
    for (const char* layer : {"Idle", "NotSeen", "Unknown"}) {
        const auto h = srxr::frontend::applicationHeadline(status("Running", "Connected", "Running", layer));
        EXPECT_EQ(h.level, StatusLevel::Amber) << layer;
        EXPECT_EQ(h.text, "SimRacingXR: bench running, layer not seen") << layer;
        EXPECT_FALSE(h.detail.empty());
    }
}

TEST(LauncherHeadline, UT31_AppRedWhenNothingRuns)
{
    for (const char* layer : {"Idle", "NotSeen", "Unknown"}) {
        const auto h = srxr::frontend::applicationHeadline(status("Running", "Connected", "NotRunning", layer));
        EXPECT_EQ(h.level, StatusLevel::Red) << layer;
        EXPECT_EQ(h.text, "SimRacingXR: not running") << layer;
        EXPECT_FALSE(h.detail.empty());
    }
}

TEST(LauncherHeadline, UT31_AppAmberWhenLayerActiveInAnotherApp)
{
    const auto h = srxr::frontend::applicationHeadline(status("Running", "Connected", "NotRunning", "Active"));
    EXPECT_EQ(h.level, StatusLevel::Amber);
    EXPECT_EQ(h.text, "SimRacingXR: bench not running, layer active in another app");
    EXPECT_FALSE(h.detail.empty());
}

TEST(LauncherHeadline, UT31_AppCantTellWhenProcessListUnreadable)
{
    for (const char* layer : {"Idle", "NotSeen", "Unknown"}) {
        const auto h = srxr::frontend::applicationHeadline(status("Unknown", "Unknown", "Unknown", layer));
        EXPECT_EQ(h.level, StatusLevel::Amber) << layer;
        EXPECT_EQ(h.text, "SimRacingXR: can't tell") << layer;
        EXPECT_FALSE(h.detail.empty());
    }
    // With the layer active the bench may or may not be ours: never green or red.
    const auto active = srxr::frontend::applicationHeadline(status("Unknown", "Unknown", "Unknown", "Active"));
    EXPECT_EQ(active.level, StatusLevel::Amber) << active.text;
}

TEST(LauncherHeadline, UT31_HeadlinesDependOnlyOnTheirOwnLines)
{
    // The Varjo headline ignores the bench and layer; the app headline ignores Varjo.
    const auto a = srxr::frontend::varjoHeadline(status("Running", "Connected", "Unknown", "Unknown"));
    EXPECT_EQ(a.text, "Varjo XR-4: running");
    const auto b = srxr::frontend::applicationHeadline(status("NotRunning", "NotFound", "Running", "Active"));
    EXPECT_EQ(b.text, "SimRacingXR: bench running with layer active");
}

// =====================================================================================
// lastLines, readFileTail, readWholeFile
// =====================================================================================

TEST(LauncherLogText, UT31_LastLinesWithLf)
{
    using srxr::frontend::lastLines;
    EXPECT_EQ(lastLines("a\nb\nc\n", 2), "b\nc");
    EXPECT_EQ(lastLines("a\nb\nc", 2), "b\nc");
    EXPECT_EQ(lastLines("a\nb\nc\n", 1), "c");
}

TEST(LauncherLogText, UT31_LastLinesWithCrLf)
{
    const std::string out = srxr::frontend::lastLines("a\r\nb\r\nc\r\n", 2);
    std::string noCr = out;
    noCr.erase(std::remove(noCr.begin(), noCr.end(), '\r'), noCr.end());
    EXPECT_EQ(noCr, "b\nc") << "[" << out << "]";
    ASSERT_FALSE(out.empty());
    EXPECT_NE(out.back(), '\r');
    EXPECT_NE(out.back(), '\n');
    EXPECT_NE(out.front(), '\n');
    // A '\r' only ever as part of "\r\n".
    for (std::size_t i = 0; i < out.size(); ++i)
        if (out[i] == '\r') EXPECT_TRUE(i + 1 < out.size() && out[i + 1] == '\n') << "[" << out << "]";
}

TEST(LauncherLogText, UT31_LastLinesMixedEndings)
{
    std::string out = srxr::frontend::lastLines("one\r\ntwo\nthree\r\nfour", 3);
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    EXPECT_EQ(out, "two\nthree\nfour");
}

TEST(LauncherLogText, UT31_LastLinesFewerThanAsked)
{
    using srxr::frontend::lastLines;
    EXPECT_EQ(lastLines("a\nb\n", 30), "a\nb");
    EXPECT_EQ(lastLines("only", 30), "only");
}

TEST(LauncherLogText, UT31_LastLinesEmptyCases)
{
    using srxr::frontend::lastLines;
    EXPECT_EQ(lastLines("", 30), "");
    EXPECT_EQ(lastLines("a\nb\n", 0), "");
}

TEST(LauncherLogText, UT31_LastLinesCountsBlankLinesInside)
{
    using srxr::frontend::lastLines;
    EXPECT_EQ(lastLines("a\n\nb\n", 2), "\nb");
    EXPECT_EQ(lastLines("a\n\nb\n", 3), "a\n\nb");
}

TEST_F(LauncherFiles, UT31_ReadWholeFileIsByteForByte)
{
    const std::string bytes = std::string("line1\r\nline2\n\0bin\xC3\xB6", 19);
    const fs::path p = write("whole.log", bytes);
    const auto text = srxr::frontend::readWholeFile(p);
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(*text, bytes);
}

TEST_F(LauncherFiles, UT31_ReadWholeFileEmptyAndMissing)
{
    const fs::path p = write("empty.log", "");
    const auto empty = srxr::frontend::readWholeFile(p);
    ASSERT_TRUE(empty.has_value());
    EXPECT_EQ(*empty, "");
    EXPECT_FALSE(srxr::frontend::readWholeFile(dir_ / "missing.log").has_value());
}

TEST_F(LauncherFiles, UT31_ReadFileTailWholeWhenShort)
{
    const std::string bytes = "line1\nline2\nline3\n";
    const fs::path p = write("short.log", bytes);
    const auto tail = srxr::frontend::readFileTail(p, 1024);
    ASSERT_TRUE(tail.has_value());
    EXPECT_EQ(*tail, bytes);
}

TEST_F(LauncherFiles, UT31_ReadFileTailStartsAfterACutLine)
{
    // 18 bytes; the last 8 are "2\nline3\n", which starts inside line2.
    const fs::path p = write("long.log", "line1\nline2\nline3\n");
    const auto tail = srxr::frontend::readFileTail(p, 8);
    ASSERT_TRUE(tail.has_value());
    EXPECT_EQ(*tail, "line3\n");
}

TEST_F(LauncherFiles, UT31_ReadFileTailNeverLongerThanAsked)
{
    std::string bytes;
    for (int i = 0; i < 200; ++i) bytes += "line " + std::to_string(i) + "\n";
    const fs::path p = write("many.log", bytes);
    const auto tail = srxr::frontend::readFileTail(p, 100);
    ASSERT_TRUE(tail.has_value());
    EXPECT_LE(tail->size(), 100u);
    EXPECT_FALSE(tail->empty());
    // Whole lines only, and the end of the file.
    EXPECT_EQ(tail->rfind("line ", 0), 0u) << *tail;
    EXPECT_EQ(bytes.substr(bytes.size() - tail->size()), *tail);
}

TEST_F(LauncherFiles, UT31_ReadFileTailMissingFile)
{
    EXPECT_FALSE(srxr::frontend::readFileTail(dir_ / "missing.log", 100).has_value());
}

// =====================================================================================
// utcIso, runLogFileName
// =====================================================================================

TEST(LauncherRunLog, UT31_UtcIsoFormat)
{
    EXPECT_EQ(srxr::frontend::utcIso(kDec19At13), "2026-12-19T13:00:00Z");
    EXPECT_EQ(srxr::frontend::utcIso(0), "1970-01-01T00:00:00Z");
    EXPECT_EQ(srxr::frontend::utcIso(kDec19At13 + 3600 * 11 + 60 * 5 + 9), "2026-12-20T00:05:09Z");
}

TEST(LauncherRunLog, UT31_RunLogFileNameFormat)
{
    EXPECT_EQ(srxr::frontend::runLogFileName(kDec19At13), "run-20261219-130000.log");
    EXPECT_EQ(srxr::frontend::runLogFileName(kDec19At13 + 3600 * 11 + 60 * 5 + 9), "run-20261220-000509.log");
}

TEST(LauncherRunLog, UT31_TimesAreUtcWhateverTheLocalZone)
{
    ScopedTimeZone tz("EST5EDT");  // POSIX rule, understood by the C runtime on every platform
    EXPECT_EQ(srxr::frontend::utcIso(kDec19At13), "2026-12-19T13:00:00Z");
    EXPECT_EQ(srxr::frontend::runLogFileName(kDec19At13), "run-20261219-130000.log");
}

// =====================================================================================
// runLogWarnings
// =====================================================================================

TEST(LauncherRunLog, UT31_CleanRunWithLayerHasNoWarnings)
{
    EXPECT_TRUE(srxr::frontend::runLogWarnings(cleanRun()).empty());
}

TEST(LauncherRunLog, UT31_StartedWithoutLayerWarns)
{
    auto c = cleanRun();
    c.lastStartMode = LayerMode::WithoutLayer;
    EXPECT_FALSE(srxr::frontend::runLogWarnings(c).empty());
}

TEST(LauncherRunLog, UT31_LauncherDidNotStartTheBenchWarns)
{
    auto c = cleanRun();
    c.lastStartMode.reset();
    c.lastStartUnixS.reset();
    EXPECT_FALSE(srxr::frontend::runLogWarnings(c).empty());
}

TEST(LauncherRunLog, UT31_BenchStillRunningWarns)
{
    auto c = cleanRun();
    c.benchRunning = true;
    EXPECT_FALSE(srxr::frontend::runLogWarnings(c).empty());
}

TEST(LauncherRunLog, UT31_MissingLayerLogWarns)
{
    auto c = cleanRun();
    c.layerLogExists = false;
    c.layerLogWriteUnixS.reset();
    EXPECT_FALSE(srxr::frontend::runLogWarnings(c).empty());
}

TEST(LauncherRunLog, UT31_LayerLogOlderThanTheStartWarns)
{
    auto c = cleanRun();
    c.layerLogWriteUnixS = *c.lastStartUnixS - 2;
    EXPECT_FALSE(srxr::frontend::runLogWarnings(c).empty());
    c.layerLogWriteUnixS = *c.lastStartUnixS - 3600;
    EXPECT_FALSE(srxr::frontend::runLogWarnings(c).empty());
}

TEST(LauncherRunLog, UT31_LayerLogWithinOneSecondOfTheStartIsFine)
{
    auto c = cleanRun();
    for (std::int64_t delta : {-1, 0, 1}) {
        c.layerLogWriteUnixS = *c.lastStartUnixS + delta;
        const auto w = srxr::frontend::runLogWarnings(c);
        EXPECT_TRUE(w.empty()) << "write " << delta << " s from the start: " << (w.empty() ? "" : w.front());
    }
}

TEST(LauncherRunLog, UT31_EachReasonIsItsOwnWarning)
{
    auto c = cleanRun();
    c.lastStartMode = LayerMode::WithoutLayer;
    c.benchRunning = true;
    c.layerLogWriteUnixS = *c.lastStartUnixS - 60;
    EXPECT_GE(srxr::frontend::runLogWarnings(c).size(), 3u);
}

TEST(LauncherRunLog, UT31_WarningsAreNonEmptySentences)
{
    RunLogContext worst;  // nothing known
    const auto w = srxr::frontend::runLogWarnings(worst);
    ASSERT_FALSE(w.empty());
    for (const auto& s : w) EXPECT_FALSE(s.empty());
}

// =====================================================================================
// runLogHeaderLines
// =====================================================================================

TEST(LauncherRunLog, UT31_HeaderCarriesVersionModeWarningsAndFailReasons)
{
    srxr::frontend::RunLogHeaderInfo info;
    info.launcherVersion = "0.1.0-ut31";
    info.layerLog = root() / "data" / "SimRacingXR" / "logs" / "SimRacingXR_Layer.log";
    info.benchConsoleLog = root() / "data" / "SimRacingXR" / "logs" / "bench-console.log";
    info.varjoBaseSource = "uninstall entry";
    info.lastStartMode = LayerMode::WithLayer;
    info.acceptedWarnings = {"ut31 warning one", "ut31 warning two"};

    srxr::diagnostics::LayerLogReport report;
    srxr::diagnostics::RunHealth health;
    health.result = srxr::diagnostics::Verdict::Fail;
    health.failReasons = {"ut31 fail reason"};

    const auto lines = srxr::frontend::runLogHeaderLines(info, report, health);
    ASSERT_FALSE(lines.empty());
    EXPECT_TRUE(anyLineContains(lines, "0.1.0-ut31"));
    EXPECT_TRUE(anyLineContains(lines, "with layer"));
    EXPECT_TRUE(anyLineContains(lines, "ut31 warning one"));
    EXPECT_TRUE(anyLineContains(lines, "ut31 warning two"));
    EXPECT_TRUE(anyLineContains(lines, "ut31 fail reason"));
    for (const auto& l : lines) EXPECT_EQ(l.find('\n'), std::string::npos) << l;
}
