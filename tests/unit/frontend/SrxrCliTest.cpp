// UT-34 (proposed): SrxrCli, the portable logic of the srxr command-line launcher
// (milestone M2, first version of M8d; SR-09, SR-12, SR-14, IF-10, IT-02).
// Written from the design in src/frontend/Cli/SrxrCli.h, src/config/Json/JsonValue.h,
// src/frontend/Cli/README.md, schemas/launcher.schema.json and the module design rule of
// SR-14 (a bad file is refused with the field named), not from the .cpp files.
//
// Proposed row:
//   Module: SrxrCli.
//   Check: parse every command and option including bad ones, load good and broken
//     launcher.json game lists, expand %VARIABLES% in exe candidates, and build the
//     launch plan for iRacing with and without the layer, with iRacing already
//     running, with and without --force, with a broken manifest, and with a layer
//     that is not registered, registered disabled, registered elsewhere or whose
//     registration can't be read, through a fake platform.
//   Pass when: usage errors exit 2 naming the argument; a broken file is refused
//     naming the field; the child environment has only the layer variables changed,
//     every other entry passed on unchanged and untruncated, and is sorted; a running
//     iRacing refuses unless --force; with the layer, a layer that is not registered,
//     registered disabled or registered elsewhere refuses unless --force (then a
//     warning), and an unreadable registration only warns; a dry run starts nothing.
//
// What the cases check, in more detail:
// - parseArguments: help, --help, -h, --version, list, launch; every option in the
//   "--name value" and "--name=value" forms, before and after the game id; game ids
//   and loader levels case-insensitive, option names not; everything after "--" is a
//   game argument. Errors name the argument: no command, unknown command or option,
//   missing value, option twice, a flag given a value, a bad loader level, a stray
//   positional argument, launch without a game id.
// - parseGameList: the shipped config/launcher.json; required and optional fields;
//   comments; every rule of the schema refused with the field named (and line and
//   column, as in the README's example); unique ids; version 2 refused as newer.
// - JsonValue: line and column of values, BOM and comments, duplicate names, text after
//   the document, depth over 64 and documents over 1 MiB refused.
// - gameListSearchPaths, findGame, defaultManifestPath, launchLogPath.
// - expandEnvironmentVariables: case-insensitive names, an unset name not ok and
//   named, a lone '%' kept.
// - buildLaunchPlan: exe candidates in order with unset variables skipped, --exe, the
//   command line, the environment (only the layer and loader variables differ from
//   srxr's own, the others byte for byte and never truncated, sorted for
//   CreateProcess), refusals and warnings as the header lists, including the
//   registration refusals and their --force warnings (SrxrCli.h, README refusal table).
// - runCli through a fake CliPlatform: exit codes, dry run starts nothing and writes
//   no log, a start writes the log, a failed start exits 1, the launcher.json lookup
//   order and a broken user copy never falling back to the bundled default, list,
//   help and version, and the rest of the environment never printed.
//
// No process, registry, OpenXR or file system call: everything goes through the fake.

#include <gtest/gtest.h>

#include "JsonValue.h"
#include "LauncherLogic.h"
#include "LayerRegistration.h"
#include "SrxrCli.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifndef SRXR_UT34_REPO_ROOT
#error "SRXR_UT34_REPO_ROOT must name the repository root (for config/launcher.json)"
#endif

namespace fs = std::filesystem;
namespace cli = srxr::frontend::cli;
namespace json = srxr::config::json;
using srxr::frontend::LayerMode;
using srxr::openxr::LayerManifestInfo;
using srxr::openxr::RegistrationState;
using srxr::openxr::RegistrationStatus;

namespace
{
// ---- Helpers --------------------------------------------------------------------------

fs::path root()
{
#ifdef _WIN32
    return fs::path("C:\\");
#else
    return fs::path("/");
#endif
}

std::string norm(const fs::path& p) { return p.lexically_normal().generic_string(); }
bool samePath(const fs::path& a, const fs::path& b) { return norm(a) == norm(b); }
bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string upperAscii(std::string s)
{
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

std::string joined(const std::vector<std::string>& lines)
{
    std::string out;
    for (const auto& l : lines) out += l + "\n";
    return out;
}

const char* kEnable = "SRXR_LAYER_ENABLE";
const char* kDisable = "SRXR_LAYER_DISABLE";

bool isLayerOrLoaderName(const std::string& name)
{
    const std::string u = upperAscii(name);
    return u == kEnable || u == kDisable || u == "XR_LOADER_DEBUG";
}

std::string manifestText(bool withEnable = true, const std::string& enable = kEnable,
                         const std::string& disable = kDisable)
{
    std::string s = "{\n  \"file_format_version\": \"1.0.0\",\n  \"api_layer\": {\n"
                    "    \"name\": \"XR_APILAYER_SIMRACINGXR_test\",\n"
                    "    \"library_path\": \"./SimRacingXR_Layer.dll\",\n"
                    "    \"api_version\": \"1.0\",\n"
                    "    \"implementation_version\": \"1\",\n"
                    "    \"description\": \"test\",\n";
    if (withEnable) s += "    \"enable_environment\": \"" + enable + "\",\n";
    s += "    \"disable_environment\": \"" + disable + "\"\n  }\n}\n";
    return s;
}

// Paths of the fake rig.
fs::path srxrDir() { return root() / "SRXR"; }
fs::path fakeDataRoot() { return root() / "Users" / "me" / "AppData" / "Local"; }
fs::path workDir() { return root() / "work"; }
fs::path pf86() { return root() / "PF 86"; }
fs::path pf() { return root() / "PF"; }
fs::path iracingUi86() { return pf86() / "iRacing" / "ui" / "iRacingUI.exe"; }
fs::path iracingUi64() { return pf() / "iRacing" / "ui" / "iRacingUI.exe"; }
fs::path bundledList() { return srxrDir() / "config" / "launcher.json"; }
fs::path userList() { return fakeDataRoot() / "SimRacingXR" / "config" / "launcher.json"; }
fs::path defaultManifest() { return srxrDir() / "layer" / "SimRacingXR_Layer.json"; }
fs::path defaultDll() { return srxrDir() / "layer" / "SimRacingXR_Layer.dll"; }

// A launcher.json like the shipped one, with portable separators.
std::string iracingList(const std::string& name = "iRacing")
{
    return "{\n  \"version\": 1,\n  \"games\": [\n    {\n"
           "      \"id\": \"iracing\",\n"
           "      \"name\": \"" + name + "\",\n"
           "      \"exeCandidates\": [\n"
           "        \"%ProgramFiles(x86)%/iRacing/ui/iRacingUI.exe\",\n"
           "        \"%ProgramFiles%/iRacing/ui/iRacingUI.exe\"\n      ],\n"
           "      \"arguments\": [\"--fromlist\"],\n"
           "      \"layerProcess\": \"iRacingSim64DX11.exe\",\n"
           "      \"mustNotBeRunning\": [\"iRacingUI.exe\", \"iRacingSim64DX11.exe\"],\n"
           "      \"note\": \"the iRacing note\"\n"
           "    }\n  ]\n}\n";
}

std::vector<std::string> parentEnvironment()
{
    return {"PATH=C:\\Windows", "ProgramFiles(x86)=" + pf86().generic_string(),
            "ProgramFiles=" + pf().generic_string(), "SECRET_TOKEN=hunter2-do-not-print",
            "TEMP=C:\\Temp", "srxr_layer_disable=0", "=C:=C:\\work", "ALPHA=1"};
}

// ---- The fake platform -------------------------------------------------------------

class FakePlatform : public cli::CliPlatform {
public:
    std::vector<std::string> env = parentEnvironment();
    fs::path exeDirectory = srxrDir();
    fs::path dataDirectory = fakeDataRoot();
    fs::path cwd = workDir();
    std::map<std::string, std::string> files;  // readable files (normalised path)
    std::set<std::string> otherFiles;          // exist, no content needed (exes, DLLs)
    std::vector<std::string> processes;
    bool processesOk = true;
    std::optional<RegistrationStatus> reg = RegistrationStatus{RegistrationState::RegisteredHere, {}, {}};
    std::vector<std::string> globalWarnings;
    bool startOk = true;
    std::string startError;
    bool writeOk = true;

    // Recorded.
    int startCalls = 0;
    cli::LaunchPlan startedPlan;
    std::map<std::string, std::vector<std::string>> written;
    std::vector<std::string> registrationQueries;
    std::vector<srxr::frontend::LayerVariables> globalQueries;
    std::string outText;
    std::string errText;

    FakePlatform()
    {
        files[norm(bundledList())] = iracingList();
        files[norm(defaultManifest())] = manifestText();
        otherFiles.insert(norm(defaultDll()));
        otherFiles.insert(norm(iracingUi86()));
    }

    void addFile(const fs::path& p, const std::string& text) { files[norm(p)] = text; }
    std::string all() const { return outText + errText; }

    std::vector<std::string> environment() override { return env; }
    fs::path exeDir() override { return exeDirectory; }
    fs::path dataRoot() override { return dataDirectory; }
    fs::path absolute(const fs::path& p) override { return p.is_absolute() ? p : (cwd / p).lexically_normal(); }
    bool isFile(const fs::path& f) override { return files.count(norm(f)) > 0 || otherFiles.count(norm(f)) > 0; }
    std::optional<std::string> readFile(const fs::path& f) override
    {
        auto it = files.find(norm(f));
        if (it == files.end()) return std::nullopt;
        return it->second;
    }
    std::vector<std::string> runningProcesses(bool& ok) override
    {
        ok = processesOk;
        return processesOk ? processes : std::vector<std::string>{};
    }
    std::optional<RegistrationStatus> registration(const fs::path& manifest) override
    {
        registrationQueries.push_back(norm(manifest));
        return reg;
    }
    std::vector<std::string> globalEnvironmentWarnings(const srxr::frontend::LayerVariables& v) override
    {
        globalQueries.push_back(v);
        return globalWarnings;
    }
    std::string utcNow() override { return "2026-12-19T23:00:00Z"; }
    bool start(const cli::LaunchPlan& plan, std::uint32_t& processId, std::string& error) override
    {
        ++startCalls;
        startedPlan = plan;
        if (!startOk) {
            error = startError;
            return false;
        }
        processId = 4242;
        return true;
    }
    bool writeLines(const fs::path& file, const std::vector<std::string>& lines, std::string& error) override
    {
        if (!writeOk) {
            error = "disk full (fake)";
            return false;
        }
        written[norm(file)] = lines;
        return true;
    }
    void out(const std::string& text) override { outText += text; }
    void err(const std::string& text) override { errText += text; }
};

const cli::BuildInfo kBuild{"0.1.0", "abc1234", "frontend-dev/m2-iracing-launch"};

std::string writtenNames(const FakePlatform& p)
{
    std::string out;
    for (const auto& kv : p.written) out += kv.first + "; ";
    return out;
}

int run(FakePlatform& p, const std::vector<std::string>& args) { return cli::runCli(args, p, kBuild); }

// The environment entries without the layer and loader variables.
std::multiset<std::string> withoutLayerVariables(const std::vector<std::string>& env)
{
    std::multiset<std::string> out;
    for (const auto& e : env) {
        if (e.empty()) continue;
        if (!isLayerOrLoaderName(srxr::frontend::environmentName(e))) out.insert(e);
    }
    return out;
}

std::vector<std::string> entriesNamed(const std::vector<std::string>& env, const std::string& name)
{
    std::vector<std::string> out;
    for (const auto& e : env)
        if (upperAscii(srxr::frontend::environmentName(e)) == upperAscii(name)) out.push_back(e);
    return out;
}

bool sortedForCreateProcess(const std::vector<std::string>& env)
{
    return std::is_sorted(env.begin(), env.end(), [](const std::string& a, const std::string& b) {
        return srxr::frontend::environmentNameLess(srxr::frontend::environmentName(a),
                                                   srxr::frontend::environmentName(b));
    });
}

// ---- Parse helpers -----------------------------------------------------------------

cli::ParseResult parse(const std::vector<std::string>& a) { return cli::parseArguments(a); }

void expectUsageError(const std::vector<std::string>& args, const std::string& named)
{
    SCOPED_TRACE(joined(args));
    const auto r = parse(args);
    EXPECT_FALSE(r.ok);
    EXPECT_TRUE(contains(r.error, named)) << "error: " << r.error << "\nexpected it to name: " << named;

    FakePlatform p;
    EXPECT_EQ(run(p, args), cli::kExitUsage);
    EXPECT_EQ(p.startCalls, 0);
    EXPECT_TRUE(contains(p.all(), named)) << "output: " << p.all();
}

// ---- Game list helpers -------------------------------------------------------------

std::string oneGame(const std::string& gameBody, const std::string& rootExtra = "")
{
    return "{ \"version\": 1, " + rootExtra + "\"games\": [ { " + gameBody + " } ] }";
}
const std::string kMinimalGame = "\"id\": \"iracing\", \"name\": \"iRacing\", \"exeCandidates\": [\"C:/a.exe\"]";

void expectListRefused(const std::string& text, const std::vector<std::string>& named)
{
    SCOPED_TRACE(text);
    const auto r = cli::parseGameList(text);
    EXPECT_FALSE(r.ok);
    EXPECT_FALSE(r.error.empty());
    for (const auto& n : named) EXPECT_TRUE(contains(r.error, n)) << "error: " << r.error << "\nexpected: " << n;
}

// ---- Plan helpers ------------------------------------------------------------------

cli::GameEntry iracingEntry()
{
    const auto r = cli::parseGameList(iracingList());
    EXPECT_TRUE(r.ok) << r.error;
    return r.ok ? r.list.games.at(0) : cli::GameEntry{};
}

cli::LaunchInput planInput()
{
    cli::LaunchInput in;
    in.request.gameId = "iracing";
    in.game = iracingEntry();
    in.parentEnvironment = parentEnvironment();
    in.manifest = defaultManifest();
    in.manifestInfo = srxr::openxr::parseLayerManifest(manifestText());
    in.registration = RegistrationStatus{RegistrationState::RegisteredHere, {}, {}};
    in.gameListFile = bundledList();
    in.logFile = fakeDataRoot() / "SimRacingXR" / "logs" / "srxr-launch.log";
    in.dateUtc = "2026-12-19T23:00:00Z";
    in.version = "0.1.0";
    return in;
}

struct Disk {
    std::set<std::string> files{norm(iracingUi86()), norm(defaultDll())};
    cli::FileExists fn() const
    {
        auto copy = files;
        return [copy](const fs::path& f) { return copy.count(norm(f)) > 0; };
    }
};

}  // namespace

// =======================================================================================
// Arguments
// =======================================================================================

TEST(SrxrArguments, UT34_NoArgumentsIsAUsageError)
{
    const auto r = parse({});
    EXPECT_FALSE(r.ok);
    EXPECT_FALSE(r.error.empty());
    FakePlatform p;
    EXPECT_EQ(run(p, {}), cli::kExitUsage);
    EXPECT_EQ(p.startCalls, 0);
}

TEST(SrxrArguments, UT34_HelpInAllThreeSpellings)
{
    for (const char* a : {"help", "--help", "-h"}) {
        SCOPED_TRACE(a);
        const auto r = parse({a});
        ASSERT_TRUE(r.ok) << r.error;
        EXPECT_EQ(r.request.command, cli::Command::Help);
        EXPECT_TRUE(r.error.empty());
    }
}

TEST(SrxrArguments, UT34_Version)
{
    const auto r = parse({"--version"});
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.request.command, cli::Command::Version);
}

TEST(SrxrArguments, UT34_ListWithAndWithoutConfig)
{
    auto r = parse({"list"});
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.request.command, cli::Command::List);
    EXPECT_TRUE(r.request.configFile.empty());

    r = parse({"list", "--config", "my games.json"});
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.request.command, cli::Command::List);
    EXPECT_EQ(r.request.configFile, fs::path("my games.json"));

    r = parse({"list", "--config=x.json"});
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.request.configFile, fs::path("x.json"));
}

TEST(SrxrArguments, UT34_LaunchDefaults)
{
    const auto r = parse({"launch", "iracing"});
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.request.command, cli::Command::Launch);
    const auto& l = r.request.launch;
    EXPECT_EQ(l.gameId, "iracing");
    EXPECT_EQ(l.mode, LayerMode::WithLayer);
    EXPECT_TRUE(l.loaderDebug.empty());
    EXPECT_TRUE(l.exe.empty());
    EXPECT_TRUE(l.manifest.empty());
    EXPECT_FALSE(l.force);
    EXPECT_FALSE(l.dryRun);
    EXPECT_TRUE(l.gameArguments.empty());
    EXPECT_TRUE(r.request.configFile.empty());
}

TEST(SrxrArguments, UT34_GameIdIsCaseInsensitiveAndStoredLowerCase)
{
    for (const char* id : {"iRacing", "IRACING", "iracing"}) {
        const auto r = parse({"launch", id});
        ASSERT_TRUE(r.ok) << r.error;
        EXPECT_EQ(r.request.launch.gameId, "iracing");
    }
}

TEST(SrxrArguments, UT34_EveryOptionWithSeparateValues)
{
    const auto r = parse({"launch", "iracing", "--no-layer", "--loader-debug", "verbose", "--exe", "C:/x/a b.exe",
                          "--manifest", "m.json", "--config", "c.json", "--force", "--dry-run", "--", "-a",
                          "two words", "--force"});
    ASSERT_TRUE(r.ok) << r.error;
    const auto& l = r.request.launch;
    EXPECT_EQ(l.gameId, "iracing");
    EXPECT_EQ(l.mode, LayerMode::WithoutLayer);
    EXPECT_EQ(l.loaderDebug, "verbose");
    EXPECT_EQ(l.exe, fs::path("C:/x/a b.exe"));
    EXPECT_EQ(l.manifest, fs::path("m.json"));
    EXPECT_EQ(r.request.configFile, fs::path("c.json"));
    EXPECT_TRUE(l.force);
    EXPECT_TRUE(l.dryRun);
    EXPECT_EQ(l.gameArguments, (std::vector<std::string>{"-a", "two words", "--force"}));
}

TEST(SrxrArguments, UT34_EveryValueOptionWithEquals)
{
    const auto r = parse({"launch", "--loader-debug=info", "--exe=C:/a.exe", "--manifest=m.json",
                          "--config=c.json", "iracing"});
    ASSERT_TRUE(r.ok) << r.error;
    const auto& l = r.request.launch;
    EXPECT_EQ(l.gameId, "iracing");
    EXPECT_EQ(l.loaderDebug, "info");
    EXPECT_EQ(l.exe, fs::path("C:/a.exe"));
    EXPECT_EQ(l.manifest, fs::path("m.json"));
    EXPECT_EQ(r.request.configFile, fs::path("c.json"));
}

TEST(SrxrArguments, UT34_EqualsValueMayContainEquals)
{
    const auto r = parse({"launch", "iracing", "--exe=C:/odd=name.exe"});
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.request.launch.exe, fs::path("C:/odd=name.exe"));
}

TEST(SrxrArguments, UT34_OptionsBeforeTheGameId)
{
    const auto r = parse({"launch", "--force", "--dry-run", "--no-layer", "iRacing"});
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.request.launch.gameId, "iracing");
    EXPECT_TRUE(r.request.launch.force);
    EXPECT_TRUE(r.request.launch.dryRun);
    EXPECT_EQ(r.request.launch.mode, LayerMode::WithoutLayer);
}

TEST(SrxrArguments, UT34_EveryLoaderLevelAnyCase)
{
    const auto& levels = cli::loaderDebugLevels();
    EXPECT_EQ(std::set<std::string>(levels.begin(), levels.end()),
              (std::set<std::string>{"error", "warn", "info", "verbose", "all"}));
    for (const auto& level : levels) {
        for (const std::string& typed : {level, upperAscii(level)}) {
            SCOPED_TRACE(typed);
            const auto r = parse({"launch", "iracing", "--loader-debug", typed});
            ASSERT_TRUE(r.ok) << r.error;
            EXPECT_EQ(r.request.launch.loaderDebug, level);
        }
    }
}

TEST(SrxrArguments, UT34_EverythingAfterDoubleDashIsAGameArgument)
{
    const auto r = parse({"launch", "iracing", "--", "--no-layer", "--exe", "x", "--", "launch"});
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.request.launch.mode, LayerMode::WithLayer);
    EXPECT_TRUE(r.request.launch.exe.empty());
    EXPECT_EQ(r.request.launch.gameArguments, (std::vector<std::string>{"--no-layer", "--exe", "x", "--", "launch"}));
}

TEST(SrxrArguments, UT34_UnknownCommandIsNamed) { expectUsageError({"start", "iracing"}, "start"); }

TEST(SrxrArguments, UT34_UnknownOptionIsNamed) { expectUsageError({"launch", "iracing", "--layer"}, "--layer"); }

TEST(SrxrArguments, UT34_OptionNamesAreCaseSensitive)
{
    expectUsageError({"launch", "iracing", "--No-Layer"}, "--No-Layer");
    expectUsageError({"launch", "iracing", "--DRY-RUN"}, "--DRY-RUN");
}

TEST(SrxrArguments, UT34_MissingValueIsNamed)
{
    for (const char* opt : {"--exe", "--manifest", "--config", "--loader-debug"}) expectUsageError({"launch", "iracing", opt}, opt);
}

TEST(SrxrArguments, UT34_OptionGivenTwiceIsNamed)
{
    expectUsageError({"launch", "iracing", "--force", "--force"}, "--force");
    expectUsageError({"launch", "iracing", "--exe", "a.exe", "--exe=b.exe"}, "--exe");
    expectUsageError({"launch", "iracing", "--no-layer", "--no-layer"}, "--no-layer");
}

TEST(SrxrArguments, UT34_FlagGivenAValueIsNamed)
{
    expectUsageError({"launch", "iracing", "--force=yes"}, "--force");
    expectUsageError({"launch", "iracing", "--dry-run=1"}, "--dry-run");
    expectUsageError({"launch", "iracing", "--no-layer=true"}, "--no-layer");
}

TEST(SrxrArguments, UT34_BadLoaderLevelIsNamed)
{
    expectUsageError({"launch", "iracing", "--loader-debug", "debug"}, "debug");
}

TEST(SrxrArguments, UT34_StrayPositionalArgumentIsNamed)
{
    expectUsageError({"launch", "iracing", "acc"}, "acc");
    expectUsageError({"list", "extra"}, "extra");
}

TEST(SrxrArguments, UT34_LaunchWithoutAGameIdIsAUsageError)
{
    const auto r = parse({"launch"});
    EXPECT_FALSE(r.ok);
    EXPECT_FALSE(r.error.empty());
    FakePlatform p;
    EXPECT_EQ(run(p, {"launch", "--dry-run"}), cli::kExitUsage);
    EXPECT_EQ(p.startCalls, 0);
}

TEST(SrxrArguments, UT34_HelpTextNamesEveryCommandAndOption)
{
    const std::string help = cli::helpText();
    for (const char* s : {"list", "launch", "--version", "--no-layer", "--loader-debug", "--exe", "--manifest",
                          "--config", "--force", "--dry-run", "--"})
        EXPECT_TRUE(contains(help, s)) << s;
}

TEST(SrxrArguments, UT34_VersionTextCarriesVersionCommitAndBranch)
{
    const std::string v = cli::versionText("0.1.0", "abc1234", "frontend-dev/m2");
    EXPECT_TRUE(contains(v, "0.1.0"));
    EXPECT_TRUE(contains(v, "abc1234"));
    EXPECT_TRUE(contains(v, "frontend-dev/m2"));
}

// =======================================================================================
// Game list
// =======================================================================================

TEST(SrxrGameList, UT34_ShippedLauncherJsonParses)
{
    const fs::path file = fs::path(SRXR_UT34_REPO_ROOT) / "config" / "launcher.json";
    std::ifstream in(file, std::ios::binary);
    ASSERT_TRUE(in) << "cannot open " << file;
    std::stringstream ss;
    ss << in.rdbuf();
    const auto r = cli::parseGameList(ss.str());
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.error.empty());
    EXPECT_EQ(r.list.version, 1);
    ASSERT_EQ(r.list.games.size(), 1u);
    const auto& g = r.list.games[0];
    EXPECT_EQ(g.id, "iracing");
    EXPECT_EQ(g.name, "iRacing");
    ASSERT_EQ(g.exeCandidates.size(), 2u);
    EXPECT_EQ(g.exeCandidates[0], "%ProgramFiles(x86)%\\iRacing\\ui\\iRacingUI.exe");
    EXPECT_EQ(g.exeCandidates[1], "%ProgramFiles%\\iRacing\\ui\\iRacingUI.exe");
    EXPECT_TRUE(g.arguments.empty());
    EXPECT_EQ(g.layerProcess, "iRacingSim64DX11.exe");
    EXPECT_EQ(g.mustNotBeRunning, (std::vector<std::string>{"iRacingUI.exe", "iRacingSim64DX11.exe"}));
    EXPECT_FALSE(g.note.empty());
}

TEST(SrxrGameList, UT34_ShippedLauncherJsonHasNoComments)
{
    // README: the bundled file has none, so any JSON Schema tool validates it.
    const fs::path file = fs::path(SRXR_UT34_REPO_ROOT) / "config" / "launcher.json";
    std::ifstream in(file, std::ios::binary);
    ASSERT_TRUE(in);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    EXPECT_FALSE(contains(text, "/*"));
    // "//" may appear inside a string (none expected); check line comments only.
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        const auto first = line.find_first_not_of(" \t");
        if (first != std::string::npos) EXPECT_NE(line.compare(first, 2, "//"), 0) << line;
    }
}

TEST(SrxrGameList, UT34_MinimalGameHasEmptyOptionalFields)
{
    const auto r = cli::parseGameList(oneGame(kMinimalGame));
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(r.list.games.size(), 1u);
    const auto& g = r.list.games[0];
    EXPECT_EQ(g.exeCandidates, (std::vector<std::string>{"C:/a.exe"}));
    EXPECT_TRUE(g.arguments.empty());
    EXPECT_TRUE(g.layerProcess.empty());
    EXPECT_TRUE(g.mustNotBeRunning.empty());
    EXPECT_TRUE(g.note.empty());
}

TEST(SrxrGameList, UT34_SeveralGamesKeepFileOrderAndSchemaFieldIsAccepted)
{
    const std::string text = "{ \"$schema\": \"../schemas/launcher.schema.json\", \"version\": 1, \"games\": ["
                             "{ \"id\": \"iracing\", \"name\": \"iRacing\", \"exeCandidates\": [\"a\"] },"
                             "{ \"id\": \"acc_2-x\", \"name\": \"ACC\", \"exeCandidates\": [\"b\", \"c\"] } ] }";
    const auto r = cli::parseGameList(text);
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(r.list.games.size(), 2u);
    EXPECT_EQ(r.list.games[0].id, "iracing");
    EXPECT_EQ(r.list.games[1].id, "acc_2-x");
    EXPECT_EQ(r.list.games[1].exeCandidates.size(), 2u);
}

TEST(SrxrGameList, UT34_LauncherPanelSectionsAreAllowedAndNotChecked)
{
    // SrxrCli.h (5cc3781): "testMaskPanel" and "rigMaskPanel" are allowed and not checked by srxr.
    const fs::path file = fs::path(SRXR_UT34_REPO_ROOT) / "config" / "launcher.json";
    std::ifstream in(file, std::ios::binary);
    ASSERT_TRUE(in);
    std::stringstream ss;
    ss << in.rdbuf();
    EXPECT_TRUE(contains(ss.str(), "\"rigMaskPanel\"")) << "the shipped launcher.json has the section";
    const std::string withBoth = "{ \"version\": 1, \"games\": [ { " + kMinimalGame + " } ],"
                                 " \"testMaskPanel\": { \"anything\": 1 }, \"rigMaskPanel\": { \"writeIntervalMs\": 1, \"x\": [true] } }";
    const auto r = cli::parseGameList(withBoth);
    EXPECT_TRUE(r.ok) << r.error;
    const std::string onlyRig = "{ \"version\": 1, \"games\": [ { " + kMinimalGame + " } ], \"rigMaskPanel\": {} }";
    EXPECT_TRUE(cli::parseGameList(onlyRig).ok);
    // Another unknown top-level field is still refused.
    const std::string other = "{ \"version\": 1, \"games\": [ { " + kMinimalGame + " } ], \"rigMaskPanelX\": {} }";
    EXPECT_FALSE(cli::parseGameList(other).ok);
}

TEST(SrxrGameList, UT34_CommentsAndByteOrderMarkAreAccepted)
{
    const std::string text = "\xEF\xBB\xBF// my copy\n{ /* version */ \"version\": 1, // one game\n"
                             "\"games\": [ { " + kMinimalGame + " } ] }\n";
    const auto r = cli::parseGameList(text);
    EXPECT_TRUE(r.ok) << r.error;
}

TEST(SrxrGameList, UT34_NotJsonIsRefused)
{
    expectListRefused("", {});
    expectListRefused("{ \"version\": 1, ", {});
    expectListRefused("{ \"version\": 1, \"games\": [] } trailing", {});
}

TEST(SrxrGameList, UT34_RootMustBeAnObject) { expectListRefused("[1, 2]", {}); }

TEST(SrxrGameList, UT34_VersionRules)
{
    expectListRefused("{ \"games\": [ { " + kMinimalGame + " } ] }", {"version"});
    expectListRefused("{ \"version\": \"1\", \"games\": [ { " + kMinimalGame + " } ] }", {"version"});
    expectListRefused("{ \"version\": 1.5, \"games\": [ { " + kMinimalGame + " } ] }", {"version"});
    expectListRefused("{ \"version\": 0, \"games\": [ { " + kMinimalGame + " } ] }", {"version"});
}

TEST(SrxrGameList, UT34_NewerVersionIsRefusedAsNewer)
{
    expectListRefused("{ \"version\": 2, \"games\": [ { " + kMinimalGame + " } ] }", {"version", "newer"});
}

TEST(SrxrGameList, UT34_GamesRules)
{
    expectListRefused("{ \"version\": 1 }", {"games"});
    expectListRefused("{ \"version\": 1, \"games\": [] }", {"games"});
    expectListRefused("{ \"version\": 1, \"games\": {} }", {"games"});
    expectListRefused("{ \"version\": 1, \"games\": [ \"iracing\" ] }", {"games[0]"});
}

TEST(SrxrGameList, UT34_UnknownFieldsAreRefusedAndNamed)
{
    expectListRefused(oneGame(kMinimalGame, "\"extra\": true, "), {"extra"});
    expectListRefused(oneGame(kMinimalGame + ", \"exe\": \"C:/a.exe\""), {"games[0]", "exe"});
    expectListRefused(oneGame(kMinimalGame, "\"Version\": 1, "), {"Version"});
}

TEST(SrxrGameList, UT34_SchemaFieldMustBeAString)
{
    expectListRefused(oneGame(kMinimalGame, "\"$schema\": 5, "), {"$schema"});
}

TEST(SrxrGameList, UT34_RequiredGameFieldsAreNamed)
{
    expectListRefused(oneGame("\"name\": \"iRacing\", \"exeCandidates\": [\"a\"]"), {"games[0]", "id"});
    expectListRefused(oneGame("\"id\": \"iracing\", \"exeCandidates\": [\"a\"]"), {"games[0]", "name"});
    expectListRefused(oneGame("\"id\": \"iracing\", \"name\": \"iRacing\""), {"games[0]", "exeCandidates"});
}

TEST(SrxrGameList, UT34_IdPatternIsChecked)
{
    for (const char* id : {"iRacing", "-iracing", "_x", "", "i racing", "ir.acing", "ir/acing"}) {
        SCOPED_TRACE(id);
        expectListRefused(oneGame(std::string("\"id\": \"") + id +
                                  "\", \"name\": \"n\", \"exeCandidates\": [\"a\"]"),
                          {"games[0].id"});
    }
    expectListRefused(oneGame("\"id\": 7, \"name\": \"n\", \"exeCandidates\": [\"a\"]"), {"games[0].id"});
}

TEST(SrxrGameList, UT34_IdsMustBeUnique)
{
    const std::string text = "{ \"version\": 1, \"games\": ["
                             "{ \"id\": \"iracing\", \"name\": \"A\", \"exeCandidates\": [\"a\"] },"
                             "{ \"id\": \"iracing\", \"name\": \"B\", \"exeCandidates\": [\"b\"] } ] }";
    expectListRefused(text, {".id"});
}

TEST(SrxrGameList, UT34_NameRules)
{
    expectListRefused(oneGame("\"id\": \"x\", \"name\": \"\", \"exeCandidates\": [\"a\"]"), {"games[0].name"});
    expectListRefused(oneGame("\"id\": \"x\", \"name\": 3, \"exeCandidates\": [\"a\"]"), {"games[0].name"});
}

TEST(SrxrGameList, UT34_ExeCandidatesRules)
{
    expectListRefused(oneGame("\"id\": \"x\", \"name\": \"n\", \"exeCandidates\": []"), {"games[0].exeCandidates"});
    expectListRefused(oneGame("\"id\": \"x\", \"name\": \"n\", \"exeCandidates\": \"a.exe\""),
                      {"games[0].exeCandidates"});
    expectListRefused(oneGame("\"id\": \"x\", \"name\": \"n\", \"exeCandidates\": [\"a\", \"\"]"),
                      {"games[0].exeCandidates[1]"});
    expectListRefused(oneGame("\"id\": \"x\", \"name\": \"n\", \"exeCandidates\": [null]"),
                      {"games[0].exeCandidates[0]"});
}

TEST(SrxrGameList, UT34_BadFieldNamesLineColumnAndType)
{
    // The README's own example: games[0].exeCandidates[1] (line 7 column 9): must be a
    // string, not number. Here the bad item sits at line 9 column 9.
    const std::string text = "{\n"                          // 1
                             "  \"version\": 1,\n"          // 2
                             "  \"games\": [\n"             // 3
                             "    {\n"                      // 4
                             "      \"id\": \"iracing\",\n" // 5
                             "      \"name\": \"iRacing\",\n"  // 6
                             "      \"exeCandidates\": [\n"    // 7
                             "        \"C:/a.exe\",\n"         // 8
                             "        5\n"                     // 9
                             "      ]\n"
                             "    }\n"
                             "  ]\n"
                             "}\n";
    expectListRefused(text, {"games[0].exeCandidates[1]", "line 9", "column 9", "string", "number"});
}

TEST(SrxrGameList, UT34_SecondGameIsNamedByIndex)
{
    const std::string text = "{ \"version\": 1, \"games\": ["
                             "{ \"id\": \"a\", \"name\": \"A\", \"exeCandidates\": [\"a\"] },"
                             "{ \"id\": \"b\", \"name\": \"B\", \"exeCandidates\": [\"b\"], \"arguments\": [1] } ] }";
    expectListRefused(text, {"games[1].arguments[0]"});
}

TEST(SrxrGameList, UT34_ArgumentsRules)
{
    expectListRefused(oneGame(kMinimalGame + ", \"arguments\": \"-vr\""), {"games[0].arguments"});
    expectListRefused(oneGame(kMinimalGame + ", \"arguments\": [\"-vr\", false]"), {"games[0].arguments[1]"});
    const auto ok = cli::parseGameList(oneGame(kMinimalGame + ", \"arguments\": [\"-vr\", \"\"]"));
    ASSERT_TRUE(ok.ok) << ok.error;  // the schema allows an empty argument
    EXPECT_EQ(ok.list.games[0].arguments, (std::vector<std::string>{"-vr", ""}));
}

TEST(SrxrGameList, UT34_LayerProcessIsAFileNameWithoutFolder)
{
    expectListRefused(oneGame(kMinimalGame + ", \"layerProcess\": \"bin/sim.exe\""), {"games[0].layerProcess"});
    expectListRefused(oneGame(kMinimalGame + ", \"layerProcess\": \"bin\\\\sim.exe\""), {"games[0].layerProcess"});
    expectListRefused(oneGame(kMinimalGame + ", \"layerProcess\": \"\""), {"games[0].layerProcess"});
    expectListRefused(oneGame(kMinimalGame + ", \"layerProcess\": 1"), {"games[0].layerProcess"});
}

TEST(SrxrGameList, UT34_MustNotBeRunningRules)
{
    expectListRefused(oneGame(kMinimalGame + ", \"mustNotBeRunning\": \"a.exe\""), {"games[0].mustNotBeRunning"});
    expectListRefused(oneGame(kMinimalGame + ", \"mustNotBeRunning\": [\"a.exe\", \"C:\\\\x\\\\b.exe\"]"),
                      {"games[0].mustNotBeRunning[1]"});
    expectListRefused(oneGame(kMinimalGame + ", \"mustNotBeRunning\": [\"\"]"), {"games[0].mustNotBeRunning[0]"});
    expectListRefused(oneGame(kMinimalGame + ", \"mustNotBeRunning\": [3]"), {"games[0].mustNotBeRunning[0]"});
}

TEST(SrxrGameList, UT34_NoteMustBeAString)
{
    expectListRefused(oneGame(kMinimalGame + ", \"note\": [\"x\"]"), {"games[0].note"});
}

TEST(SrxrGameList, UT34_DuplicateMemberNamesAreRefused)
{
    expectListRefused("{ \"version\": 1, \"version\": 1, \"games\": [ { " + kMinimalGame + " } ] }", {"version"});
}

TEST(SrxrGameList, UT34_SearchPathsUserCopyFirstThenBundled)
{
    const auto paths = cli::gameListSearchPaths(fakeDataRoot(), srxrDir());
    ASSERT_EQ(paths.size(), 2u);
    EXPECT_TRUE(samePath(paths[0], userList()));
    EXPECT_TRUE(samePath(paths[1], bundledList()));

    const auto noData = cli::gameListSearchPaths(fs::path(), srxrDir());
    ASSERT_EQ(noData.size(), 1u);
    EXPECT_TRUE(samePath(noData[0], bundledList()));
}

TEST(SrxrGameList, UT34_FindGameIsCaseInsensitive)
{
    const auto r = cli::parseGameList(iracingList());
    ASSERT_TRUE(r.ok) << r.error;
    for (const char* id : {"iracing", "iRacing", "IRACING"}) {
        const auto* g = cli::findGame(r.list, id);
        ASSERT_NE(g, nullptr) << id;
        EXPECT_EQ(g->id, "iracing");
    }
    EXPECT_EQ(cli::findGame(r.list, "acc"), nullptr);
    EXPECT_EQ(cli::findGame(r.list, ""), nullptr);
}

TEST(SrxrGameList, UT34_DefaultManifestAndLogPaths)
{
    EXPECT_TRUE(samePath(cli::defaultManifestPath(srxrDir()), defaultManifest()));
    EXPECT_TRUE(samePath(cli::launchLogPath(fakeDataRoot()), fakeDataRoot() / "SimRacingXR" / "logs" / "srxr-launch.log"));
    EXPECT_TRUE(cli::launchLogPath(fs::path()).empty());
}

// =======================================================================================
// JsonValue
// =======================================================================================

TEST(SrxrJson, UT34_ValuesKeepLineAndColumn)
{
    const auto r = json::parse("{\n  \"a\": [1, \"two\"],\n  \"b\": {\"c\": null}\n}");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.value.type, json::Type::Object);
    EXPECT_EQ(r.value.line, 1u);
    EXPECT_EQ(r.value.column, 1u);
    const auto* a = r.value.find("a");
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(a->type, json::Type::Array);
    EXPECT_EQ(a->line, 2u);
    EXPECT_EQ(a->column, 8u);
    ASSERT_EQ(a->items.size(), 2u);
    EXPECT_EQ(a->items[1].type, json::Type::String);
    EXPECT_EQ(a->items[1].text, "two");
    EXPECT_EQ(a->items[1].column, 12u);
    const auto* b = r.value.find("b");
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->line, 3u);
    ASSERT_NE(b->find("c"), nullptr);
    EXPECT_EQ(b->find("c")->type, json::Type::Null);
    EXPECT_EQ(r.value.find("missing"), nullptr);
}

TEST(SrxrJson, UT34_NumbersStringsAndBooleans)
{
    const auto r = json::parse(R"({"i": 12, "f": 1.5, "e": 1e3, "t": true, "s": "a\"b\\c\u00e9\n"})");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.value.find("i")->integer);
    EXPECT_DOUBLE_EQ(r.value.find("i")->number, 12.0);
    EXPECT_FALSE(r.value.find("f")->integer);
    EXPECT_FALSE(r.value.find("e")->integer);
    EXPECT_DOUBLE_EQ(r.value.find("e")->number, 1000.0);
    EXPECT_EQ(r.value.find("t")->type, json::Type::Bool);
    EXPECT_TRUE(r.value.find("t")->boolean);
    EXPECT_EQ(r.value.find("s")->text, "a\"b\\c\xC3\xA9\n");
    // Members in file order.
    ASSERT_EQ(r.value.members.size(), 5u);
    EXPECT_EQ(r.value.members[0].first, "i");
    EXPECT_EQ(r.value.members[4].first, "s");
}

TEST(SrxrJson, UT34_TypeNames)
{
    EXPECT_STREQ(json::toString(json::Type::Null), "null");
    EXPECT_STREQ(json::toString(json::Type::Bool), "boolean");
    EXPECT_STREQ(json::toString(json::Type::Number), "number");
    EXPECT_STREQ(json::toString(json::Type::String), "string");
    EXPECT_STREQ(json::toString(json::Type::Array), "array");
    EXPECT_STREQ(json::toString(json::Type::Object), "object");
}

TEST(SrxrJson, UT34_ErrorsCarryLineAndColumn)
{
    const auto r = json::parse("{\n  \"a\": 1,\n  \"b\": ?\n}");
    EXPECT_FALSE(r.ok);
    EXPECT_TRUE(contains(r.error, "line 3")) << r.error;
    EXPECT_TRUE(contains(r.error, "column")) << r.error;
}

TEST(SrxrJson, UT34_RefusesDuplicatesTrailingTextDepthAndSize)
{
    EXPECT_FALSE(json::parse(R"({"a": 1, "a": 2})").ok);
    EXPECT_FALSE(json::parse("{} {}").ok);
    EXPECT_FALSE(json::parse("{} x").ok);
    EXPECT_TRUE(json::parse("{}  \n// end\n").ok);

    const std::string deep64 = std::string(64, '[') + std::string(64, ']');
    const std::string deep65 = std::string(65, '[') + std::string(65, ']');
    EXPECT_TRUE(json::parse(deep64).ok) << json::parse(deep64).error;
    EXPECT_FALSE(json::parse(deep65).ok) << "65 nested arrays are deeper than 64";
    auto objects = [](int depth) {
        std::string t;
        for (int i = 0; i < depth; ++i) t += "{\"a\":";
        t += "1";
        t += std::string(static_cast<std::size_t>(depth), '}');
        return t;
    };
    EXPECT_TRUE(json::parse(objects(64)).ok);
    EXPECT_FALSE(json::parse(objects(65)).ok) << "65 nested objects are deeper than 64";

    std::string big = "\"" + std::string(json::kMaxDocumentBytes, 'a') + "\"";
    EXPECT_FALSE(json::parse(big).ok);
}

TEST(SrxrJson, UT34_UnterminatedCommentAndStringAreRefused)
{
    EXPECT_FALSE(json::parse("{ /* never closed }").ok);
    EXPECT_FALSE(json::parse("{ \"a\": \"never closed }").ok);
    EXPECT_FALSE(json::parse("{ \"a\": 1, }").ok);  // strict JSON: no trailing comma
}

// =======================================================================================
// Environment variables in paths
// =======================================================================================

TEST(SrxrExpand, UT34_ReplacesVariablesCaseInsensitively)
{
    const std::vector<std::string> env{"ProgramFiles=C:\\PF", "ProgramFiles(x86)=C:\\PF86", "HOME=/h"};
    auto r = cli::expandEnvironmentVariables("%ProgramFiles(x86)%\\iRacing\\ui\\iRacingUI.exe", env);
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.text, "C:\\PF86\\iRacing\\ui\\iRacingUI.exe");
    EXPECT_TRUE(r.missing.empty());

    r = cli::expandEnvironmentVariables("%programfiles%\\a", env);
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.text, "C:\\PF\\a");

    r = cli::expandEnvironmentVariables("%HOME%/%ProgramFiles%", env);
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.text, "/h/C:\\PF");
}

TEST(SrxrExpand, UT34_TextWithoutVariablesIsUnchanged)
{
    const auto r = cli::expandEnvironmentVariables("C:\\Games\\a.exe", {});
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.text, "C:\\Games\\a.exe");
}

TEST(SrxrExpand, UT34_UnsetVariableIsNotOkAndNamed)
{
    const auto r = cli::expandEnvironmentVariables("%ProgramFiles(x86)%\\a.exe", {"ProgramFiles=C:\\PF"});
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.missing, "ProgramFiles(x86)");
}

TEST(SrxrExpand, UT34_FirstMissingVariableIsNamed)
{
    const auto r = cli::expandEnvironmentVariables("%A%\\%B%\\%C%", {"A=1"});
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.missing, "B");
}

TEST(SrxrExpand, UT34_LonePercentStays)
{
    const auto r = cli::expandEnvironmentVariables("C:\\100% sure\\a.exe", {"X=1"});
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.text, "C:\\100% sure\\a.exe");
}

// =======================================================================================
// Launch plan
// =======================================================================================

TEST(SrxrPlan, UT34_IracingWithLayerCanStart)
{
    const auto in = planInput();
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_TRUE(plan.canStart);
    EXPECT_TRUE(plan.refusals.empty()) << joined(plan.refusals);
    EXPECT_TRUE(plan.warnings.empty()) << joined(plan.warnings);
    EXPECT_TRUE(samePath(plan.exe, iracingUi86()));
    EXPECT_TRUE(samePath(plan.workDir, iracingUi86().parent_path()));
}

TEST(SrxrPlan, UT34_CommandLineIsQuotedExeThenListArgumentsThenGameArguments)
{
    auto in = planInput();
    in.request.gameArguments = {"two words", "x"};
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    ASSERT_TRUE(plan.canStart) << joined(plan.refusals);
    // The exe path has a space ("PF 86"), so it must be quoted.
    EXPECT_EQ(plan.commandLine.front(), '"');
    EXPECT_EQ(plan.commandLine,
              srxr::frontend::quoteCommandLineArgument(srxr::frontend::pathToUtf8(plan.exe)) +
                  " --fromlist \"two words\" x");
}

TEST(SrxrPlan, UT34_WithLayerOnlyLayerVariablesChangeAndSorted)
{
    const auto in = planInput();
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    ASSERT_TRUE(plan.canStart);
    EXPECT_TRUE(sortedForCreateProcess(plan.environment)) << joined(plan.environment);
    EXPECT_EQ(withoutLayerVariables(plan.environment), withoutLayerVariables(in.parentEnvironment));
    EXPECT_EQ(entriesNamed(plan.environment, kEnable), (std::vector<std::string>{std::string(kEnable) + "=1"}));
    EXPECT_TRUE(entriesNamed(plan.environment, kDisable).empty());  // "srxr_layer_disable=0" removed
    EXPECT_TRUE(entriesNamed(plan.environment, "XR_LOADER_DEBUG").empty());
    // The hidden drive entry survives.
    EXPECT_NE(std::find(plan.environment.begin(), plan.environment.end(), "=C:=C:\\work"), plan.environment.end());
}

// Entries the portable code passes on are never cut or changed (README, CliWin row: no
// cut or changed environment): a value at the Windows limit of 32767 characters, UTF-8
// beyond ASCII, '=' inside the value, and bytes that aren't valid UTF-8 (the Windows
// platform refuses those at the start; the portable plan must not alter them first).
std::vector<std::string> awkwardEntries()
{
    return {"LONG_VALUE=" + std::string(32767, 'x'),
            "UTF8_VALUE=Gr\xC3\xBC\xC3\x9F\x65 \xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x8F\x8E end",
            "EQUALS_VALUE=a=b==c=",
            "BAD_UTF8=\xC3(\xFF\x80 tail",
            "EMPTY_VALUE="};
}

TEST(SrxrPlan, UT34_OtherEntriesAreNeverTruncatedOrChanged)
{
    for (auto mode : {LayerMode::WithLayer, LayerMode::WithoutLayer}) {
        SCOPED_TRACE(mode == LayerMode::WithLayer ? "with layer" : "without layer");
        auto in = planInput();
        in.request.mode = mode;
        for (const auto& e : awkwardEntries()) in.parentEnvironment.push_back(e);
        const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
        ASSERT_TRUE(plan.canStart) << joined(plan.refusals);
        for (const auto& e : awkwardEntries()) {
            const auto found = entriesNamed(plan.environment, srxr::frontend::environmentName(e));
            ASSERT_EQ(found.size(), 1u) << srxr::frontend::environmentName(e);
            EXPECT_EQ(found[0].size(), e.size()) << srxr::frontend::environmentName(e);
            EXPECT_TRUE(found[0] == e) << srxr::frontend::environmentName(e) << " changed";
        }
        EXPECT_EQ(withoutLayerVariables(plan.environment), withoutLayerVariables(in.parentEnvironment));
        EXPECT_TRUE(sortedForCreateProcess(plan.environment));
    }
}

TEST(SrxrPlan, UT34_EnvironmentChangesNameOnlyLayerAndLoaderVariables)
{
    auto in = planInput();
    in.request.loaderDebug = "info";
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    ASSERT_TRUE(plan.canStart);
    const auto& ch = plan.environmentChanges;
    EXPECT_NE(std::find(ch.begin(), ch.end(), std::string(kEnable) + "=1"), ch.end()) << joined(ch);
    // SrxrCli.h and the README both say "NAME not set" (since ea3f007).
    EXPECT_NE(std::find(ch.begin(), ch.end(), std::string(kDisable) + " not set"), ch.end()) << joined(ch);
    EXPECT_NE(std::find(ch.begin(), ch.end(), "XR_LOADER_DEBUG=info"), ch.end()) << joined(ch);
    for (const auto& c : ch) {
        const std::string name = c.substr(0, c.find_first_of("= "));
        EXPECT_TRUE(isLayerOrLoaderName(name)) << c;
    }
}

TEST(SrxrPlan, UT34_WithoutLayerSetsDisableAndRemovesEnable)
{
    auto in = planInput();
    in.request.mode = LayerMode::WithoutLayer;
    in.parentEnvironment.push_back(std::string("Srxr_Layer_Enable") + "=1");
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    ASSERT_TRUE(plan.canStart) << joined(plan.refusals);
    EXPECT_TRUE(sortedForCreateProcess(plan.environment));
    EXPECT_EQ(withoutLayerVariables(plan.environment), withoutLayerVariables(in.parentEnvironment));
    EXPECT_TRUE(entriesNamed(plan.environment, kEnable).empty());
    EXPECT_EQ(entriesNamed(plan.environment, kDisable), (std::vector<std::string>{std::string(kDisable) + "=1"}));
}

TEST(SrxrPlan, UT34_LoaderDebugOnlyWhenAsked)
{
    auto in = planInput();
    in.parentEnvironment.push_back("XR_LOADER_DEBUG=error");
    auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_EQ(entriesNamed(plan.environment, "XR_LOADER_DEBUG"), (std::vector<std::string>{"XR_LOADER_DEBUG=error"}));
    // Shown or not, the plan must not claim a value other than the inherited one.
    for (const auto& c : plan.environmentChanges)
        if (c.rfind("XR_LOADER_DEBUG=", 0) == 0) EXPECT_EQ(c, "XR_LOADER_DEBUG=error");

    in.request.loaderDebug = "all";
    plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_EQ(entriesNamed(plan.environment, "XR_LOADER_DEBUG"), (std::vector<std::string>{"XR_LOADER_DEBUG=all"}));
}

TEST(SrxrPlan, UT34_SecondCandidateUsedWhenFirstMissing)
{
    Disk d;
    d.files = {norm(iracingUi64()), norm(defaultDll())};
    const auto plan = cli::buildLaunchPlan(planInput(), d.fn());
    ASSERT_TRUE(plan.canStart) << joined(plan.refusals);
    EXPECT_TRUE(samePath(plan.exe, iracingUi64()));
    EXPECT_GE(plan.notes.size(), 2u) << joined(plan.notes);  // both candidates tried
}

TEST(SrxrPlan, UT34_CandidateWithUnsetVariableIsSkippedAndShown)
{
    auto in = planInput();
    in.parentEnvironment.erase(std::remove_if(in.parentEnvironment.begin(), in.parentEnvironment.end(),
                                              [](const std::string& e) { return e.rfind("ProgramFiles(x86)=", 0) == 0; }),
                               in.parentEnvironment.end());
    Disk d;
    d.files = {norm(iracingUi64()), norm(defaultDll())};
    const auto plan = cli::buildLaunchPlan(in, d.fn());
    ASSERT_TRUE(plan.canStart) << joined(plan.refusals);
    EXPECT_TRUE(samePath(plan.exe, iracingUi64()));
    EXPECT_TRUE(contains(joined(plan.notes), "ProgramFiles(x86)")) << joined(plan.notes);
}

TEST(SrxrPlan, UT34_NoExeFoundIsRefused)
{
    Disk d;
    d.files = {norm(defaultDll())};
    const auto plan = cli::buildLaunchPlan(planInput(), d.fn());
    EXPECT_FALSE(plan.canStart);
    EXPECT_FALSE(plan.refusals.empty());
}

TEST(SrxrPlan, UT34_EmptyFileExistsFindsNothing)
{
    const auto plan = cli::buildLaunchPlan(planInput(), cli::FileExists{});
    EXPECT_FALSE(plan.canStart);
    EXPECT_FALSE(plan.refusals.empty());
}

TEST(SrxrPlan, UT34_ExeOptionReplacesCandidates)
{
    auto in = planInput();
    const fs::path mine = root() / "Games" / "iRacing" / "ui" / "iRacingUI.exe";
    in.request.exe = mine;
    Disk d;
    d.files.insert(norm(mine));
    auto plan = cli::buildLaunchPlan(in, d.fn());
    ASSERT_TRUE(plan.canStart) << joined(plan.refusals);
    EXPECT_TRUE(samePath(plan.exe, mine));
    EXPECT_TRUE(samePath(plan.workDir, mine.parent_path()));

    // --exe names a missing file: refused, even though a candidate exists.
    in.request.exe = root() / "nowhere" / "a.exe";
    plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_FALSE(plan.canStart);
    EXPECT_FALSE(plan.refusals.empty());
}

TEST(SrxrPlan, UT34_RunningIracingRefusesUnlessForce)
{
    for (const char* proc : {"iRacingUI.exe", "iRacingSim64DX11.exe", "IRACINGUI.EXE", "iracingsim64dx11.exe"}) {
        SCOPED_TRACE(proc);
        auto in = planInput();
        in.runningProcesses = {"explorer.exe", proc};
        auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
        EXPECT_FALSE(plan.canStart);
        ASSERT_FALSE(plan.refusals.empty());
        EXPECT_TRUE(contains(upperAscii(joined(plan.refusals)), upperAscii(proc))) << joined(plan.refusals);

        in.request.force = true;
        plan = cli::buildLaunchPlan(in, Disk{}.fn());
        EXPECT_TRUE(plan.canStart) << joined(plan.refusals);
        EXPECT_TRUE(plan.refusals.empty());
        EXPECT_TRUE(contains(upperAscii(joined(plan.warnings)), upperAscii(proc))) << joined(plan.warnings);
    }
}

TEST(SrxrPlan, UT34_OtherProcessesDoNotRefuse)
{
    auto in = planInput();
    in.runningProcesses = {"explorer.exe", "iRacingUI.exe.bak", "notiRacingUI.exe"};
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_TRUE(plan.canStart) << joined(plan.refusals);
}

TEST(SrxrPlan, UT34_UnreadableProcessListWarns)
{
    auto in = planInput();
    in.processListRead = false;
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_TRUE(plan.canStart) << joined(plan.refusals);
    EXPECT_FALSE(plan.warnings.empty());
}

TEST(SrxrPlan, UT34_BrokenManifestRefusesWithLayer)
{
    auto in = planInput();
    in.manifestInfo = srxr::openxr::parseLayerManifest("{ \"file_format_version\": \"1.0.0\" ");
    ASSERT_FALSE(in.manifestInfo.valid);
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_FALSE(plan.canStart);
    EXPECT_FALSE(plan.refusals.empty());
}

TEST(SrxrPlan, UT34_BrokenManifestOnlyWarnsWithoutLayer)
{
    auto in = planInput();
    in.request.mode = LayerMode::WithoutLayer;
    in.manifestInfo = LayerManifestInfo{};  // could not be read
    in.manifestInfo.error = "missing";
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_TRUE(plan.canStart) << joined(plan.refusals);
    EXPECT_FALSE(plan.warnings.empty());
    // The disable variable is unknown, so the environment is srxr's own, sorted.
    EXPECT_TRUE(sortedForCreateProcess(plan.environment));
    EXPECT_EQ(withoutLayerVariables(plan.environment), withoutLayerVariables(in.parentEnvironment));
    EXPECT_TRUE(entriesNamed(plan.environment, kEnable).empty());
}

TEST(SrxrPlan, UT34_MissingDllRefusesWithLayerOnly)
{
    Disk d;
    d.files = {norm(iracingUi86())};
    auto in = planInput();
    auto plan = cli::buildLaunchPlan(in, d.fn());
    EXPECT_FALSE(plan.canStart);
    EXPECT_FALSE(plan.refusals.empty());

    in.request.mode = LayerMode::WithoutLayer;
    plan = cli::buildLaunchPlan(in, d.fn());
    EXPECT_TRUE(plan.canStart) << joined(plan.refusals);
}

TEST(SrxrPlan, UT34_ManifestWithoutEnableEnvironmentWarns)
{
    auto in = planInput();
    in.manifestInfo = srxr::openxr::parseLayerManifest(manifestText(false));
    ASSERT_TRUE(in.manifestInfo.valid) << in.manifestInfo.error;
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_TRUE(plan.canStart) << joined(plan.refusals);
    EXPECT_FALSE(plan.warnings.empty());
}

// With the layer, a layer the loader won't load from this manifest is refused; --force
// turns the refusal into a warning (SrxrCli.h buildLaunchPlan, README refusal table).
TEST(SrxrPlan, UT34_LayerTheLoaderWontLoadRefusesUnlessForce)
{
    for (auto state : {RegistrationState::NotRegistered, RegistrationState::RegisteredDisabled,
                       RegistrationState::RegisteredElsewhere}) {
        SCOPED_TRACE(srxr::openxr::toString(state));
        auto in = planInput();
        std::vector<fs::path> others;
        if (state == RegistrationState::RegisteredElsewhere) others = {root() / "old" / "SimRacingXR_Layer.json"};
        in.registration = RegistrationStatus{state, others, ""};

        auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
        EXPECT_FALSE(plan.canStart);
        EXPECT_FALSE(plan.refusals.empty());

        in.request.force = true;
        plan = cli::buildLaunchPlan(in, Disk{}.fn());
        EXPECT_TRUE(plan.canStart) << joined(plan.refusals);
        EXPECT_TRUE(plan.refusals.empty()) << joined(plan.refusals);
        EXPECT_FALSE(plan.warnings.empty());
    }
}

TEST(SrxrPlan, UT34_UnreadableRegistrationOnlyWarns)
{
    for (bool force : {false, true}) {
        SCOPED_TRACE(force ? "--force" : "no --force");
        auto in = planInput();
        in.request.force = force;
        in.registration = RegistrationStatus{RegistrationState::QueryFailed, {}, "denied (fake)"};
        const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
        EXPECT_TRUE(plan.canStart) << joined(plan.refusals);
        EXPECT_TRUE(plan.refusals.empty());
        EXPECT_FALSE(plan.warnings.empty());
    }
}

TEST(SrxrPlan, UT34_AnotherRegisteredCopyWarnsEvenWhenRegisteredHere)
{
    auto in = planInput();
    in.registration = RegistrationStatus{RegistrationState::RegisteredHere,
                                         {root() / "old" / "SimRacingXR_Layer.json"}, ""};
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    EXPECT_TRUE(plan.canStart);
    EXPECT_FALSE(plan.warnings.empty());
}

TEST(SrxrPlan, UT34_RegistrationNotLookedAtWithoutLayer)
{
    for (auto state : {RegistrationState::NotRegistered, RegistrationState::RegisteredDisabled,
                       RegistrationState::RegisteredElsewhere, RegistrationState::QueryFailed}) {
        SCOPED_TRACE(srxr::openxr::toString(state));
        auto in = planInput();
        in.request.mode = LayerMode::WithoutLayer;
        in.registration = RegistrationStatus{state, {root() / "old" / "SimRacingXR_Layer.json"}, "denied (fake)"};
        const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
        EXPECT_TRUE(plan.canStart) << joined(plan.refusals);
        EXPECT_TRUE(plan.warnings.empty()) << joined(plan.warnings);
    }
}

TEST(SrxrPlan, UT34_PlanTextOrderAndNoOtherEnvironment)
{
    auto in = planInput();
    in.runningProcesses = {"iRacingUI.exe"};  // a refusal
    in.processListRead = true;
    // A warning: an unreadable registration only warns, with or without --force.
    in.registration = RegistrationStatus{RegistrationState::QueryFailed, {}, "denied (fake)"};
    const auto plan = cli::buildLaunchPlan(in, Disk{}.fn());
    ASSERT_FALSE(plan.refusals.empty());
    ASSERT_FALSE(plan.warnings.empty());
    ASSERT_FALSE(plan.header.empty());
    const auto text = cli::planText(plan);

    // Header first, as given.
    ASSERT_GE(text.size(), plan.header.size());
    for (std::size_t i = 0; i < plan.header.size(); ++i) EXPECT_EQ(text[i], plan.header[i]);
    for (const auto& h : plan.header) EXPECT_EQ(h.rfind("#", 0), 0u) << h;

    // Then notes as "# ...", then WARNING, then REFUSED.
    std::size_t firstWarning = text.size(), lastWarning = 0, firstRefused = text.size();
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i].rfind("WARNING: ", 0) == 0) {
            firstWarning = std::min(firstWarning, i);
            lastWarning = i;
        }
        if (text[i].rfind("REFUSED: ", 0) == 0) firstRefused = std::min(firstRefused, i);
    }
    EXPECT_LT(firstWarning, text.size());
    EXPECT_LT(firstRefused, text.size());
    EXPECT_LT(lastWarning, firstRefused);
    for (std::size_t i = 0; i < firstWarning; ++i) EXPECT_EQ(text[i].rfind("#", 0), 0u) << text[i];

    const std::string all = joined(text);
    EXPECT_TRUE(contains(all, "iRacing"));
    EXPECT_TRUE(contains(all, kEnable));
    EXPECT_FALSE(contains(all, "hunter2")) << "the rest of the environment must not be shown";
    EXPECT_FALSE(contains(all, "C:\\Temp"));
}

TEST(SrxrPlan, UT34_ListTextShowsGamesFoundAndNotFound)
{
    const auto r = cli::parseGameList(iracingList());
    ASSERT_TRUE(r.ok);
    std::string text = cli::listText(r.list, bundledList(), parentEnvironment(), Disk{}.fn());
    EXPECT_TRUE(contains(text, "iracing"));
    EXPECT_TRUE(contains(text, "iRacing"));
    EXPECT_TRUE(contains(text, "iRacingSim64DX11.exe"));
    EXPECT_TRUE(contains(text, "the iRacing note"));
    EXPECT_TRUE(contains(text, "launcher.json"));
    EXPECT_FALSE(contains(text, "not found")) << text;

    text = cli::listText(r.list, bundledList(), parentEnvironment(), cli::FileExists{});
    EXPECT_TRUE(contains(text, "not found")) << text;
}

// =======================================================================================
// The whole program through a fake platform
// =======================================================================================

TEST(SrxrRun, UT34_HelpAndVersionExitZero)
{
    FakePlatform p;
    EXPECT_EQ(run(p, {"--help"}), cli::kExitOk);
    EXPECT_TRUE(contains(p.outText, "--dry-run"));
    FakePlatform q;
    EXPECT_EQ(run(q, {"--version"}), cli::kExitOk);
    EXPECT_TRUE(contains(q.outText, "0.1.0"));
    EXPECT_TRUE(contains(q.outText, "abc1234"));
    EXPECT_EQ(p.startCalls + q.startCalls, 0);
}

TEST(SrxrRun, UT34_ListExitsZero)
{
    FakePlatform p;
    EXPECT_EQ(run(p, {"list"}), cli::kExitOk);
    EXPECT_TRUE(contains(p.outText, "iracing"));
    EXPECT_EQ(p.startCalls, 0);
}

TEST(SrxrRun, UT34_DryRunStartsNothingAndWritesNoLog)
{
    FakePlatform p;
    EXPECT_EQ(run(p, {"launch", "iracing", "--dry-run"}), cli::kExitOk) << p.all();
    EXPECT_EQ(p.startCalls, 0);
    EXPECT_TRUE(p.written.empty());
    EXPECT_TRUE(contains(p.outText, "iRacing")) << p.outText;
    EXPECT_FALSE(contains(p.all(), "REFUSED:"));
}

TEST(SrxrRun, UT34_DryRunWithRefusalExitsOneAndStartsNothing)
{
    FakePlatform p;
    p.processes = {"iRacingSim64DX11.exe"};
    EXPECT_EQ(run(p, {"launch", "iracing", "--dry-run"}), cli::kExitRefused);
    EXPECT_EQ(p.startCalls, 0);
    EXPECT_TRUE(p.written.empty());
    EXPECT_TRUE(contains(p.all(), "REFUSED:"));
}

TEST(SrxrRun, UT34_LaunchStartsWithLayerAndWritesLog)
{
    FakePlatform p;
    EXPECT_EQ(run(p, {"launch", "iRacing", "--loader-debug", "info", "--", "two words"}), cli::kExitOk) << p.all();
    ASSERT_EQ(p.startCalls, 1);
    const auto& plan = p.startedPlan;
    EXPECT_TRUE(plan.canStart);
    EXPECT_TRUE(samePath(plan.exe, iracingUi86()));
    EXPECT_TRUE(samePath(plan.workDir, iracingUi86().parent_path()));
    EXPECT_TRUE(contains(plan.commandLine, "--fromlist \"two words\""));

    // Only the layer and loader variables differ from srxr's own environment, sorted.
    EXPECT_TRUE(sortedForCreateProcess(plan.environment)) << joined(plan.environment);
    EXPECT_EQ(withoutLayerVariables(plan.environment), withoutLayerVariables(p.env));
    EXPECT_EQ(entriesNamed(plan.environment, kEnable), (std::vector<std::string>{std::string(kEnable) + "=1"}));
    EXPECT_TRUE(entriesNamed(plan.environment, kDisable).empty());
    EXPECT_EQ(entriesNamed(plan.environment, "XR_LOADER_DEBUG"), (std::vector<std::string>{"XR_LOADER_DEBUG=info"}));

    // Registration checked for the default manifest; global variables checked with its names.
    ASSERT_FALSE(p.registrationQueries.empty());
    EXPECT_EQ(p.registrationQueries.back(), norm(defaultManifest()));
    ASSERT_FALSE(p.globalQueries.empty());
    EXPECT_EQ(p.globalQueries.back().enableEnvironment, kEnable);
    EXPECT_EQ(p.globalQueries.back().disableEnvironment, kDisable);

    // The log, replaced at each start.
    const std::string log = norm(cli::launchLogPath(fakeDataRoot()));
    ASSERT_EQ(p.written.count(log), 1u) << "files written: " << writtenNames(p) << "\noutput:\n" << p.all();
    const std::string logText = joined(p.written[log]);
    EXPECT_TRUE(contains(logText, "iRacingUI.exe")) << logText;
    EXPECT_FALSE(contains(logText, "hunter2"));
    EXPECT_TRUE(contains(p.outText, "4242")) << p.outText;
    EXPECT_FALSE(contains(p.all(), "hunter2"));
}

TEST(SrxrRun, UT34_NoLayerStartsWithDisableVariable)
{
    FakePlatform p;
    EXPECT_EQ(run(p, {"launch", "iracing", "--no-layer"}), cli::kExitOk) << p.all();
    ASSERT_EQ(p.startCalls, 1);
    const auto& env = p.startedPlan.environment;
    EXPECT_TRUE(sortedForCreateProcess(env));
    EXPECT_EQ(withoutLayerVariables(env), withoutLayerVariables(p.env));
    EXPECT_TRUE(entriesNamed(env, kEnable).empty());
    EXPECT_EQ(entriesNamed(env, kDisable), (std::vector<std::string>{std::string(kDisable) + "=1"}));
}

TEST(SrxrRun, UT34_RunningIracingRefusesUnlessForce)
{
    FakePlatform p;
    p.processes = {"iRacingUI.exe"};
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitRefused);
    EXPECT_EQ(p.startCalls, 0);
    EXPECT_TRUE(contains(p.all(), "REFUSED:"));
    EXPECT_TRUE(contains(p.all(), "iRacingUI.exe"));

    FakePlatform f;
    f.processes = {"iRacingUI.exe"};
    EXPECT_EQ(run(f, {"launch", "iracing", "--force"}), cli::kExitOk) << f.all();
    EXPECT_EQ(f.startCalls, 1);
    EXPECT_TRUE(contains(f.all(), "WARNING:"));
    EXPECT_FALSE(contains(f.all(), "REFUSED:"));
}

TEST(SrxrRun, UT34_BrokenManifestRefusesWithLayer)
{
    FakePlatform p;
    p.addFile(defaultManifest(), "{ not json");
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitRefused);
    EXPECT_EQ(p.startCalls, 0);
    EXPECT_TRUE(contains(p.all(), "REFUSED:"));

    FakePlatform m;
    m.files.erase(norm(defaultManifest()));
    EXPECT_EQ(run(m, {"launch", "iracing"}), cli::kExitRefused);
    EXPECT_EQ(m.startCalls, 0);
}

TEST(SrxrRun, UT34_BrokenManifestWarnsWithoutLayer)
{
    FakePlatform p;
    p.files.erase(norm(defaultManifest()));
    EXPECT_EQ(run(p, {"launch", "iracing", "--no-layer"}), cli::kExitOk) << p.all();
    EXPECT_EQ(p.startCalls, 1);
    EXPECT_TRUE(contains(p.all(), "WARNING:"));
}

TEST(SrxrRun, UT34_UnregisteredLayerRefusesUnlessForce)
{
    FakePlatform p;
    p.reg = RegistrationStatus{RegistrationState::NotRegistered, {}, {}};
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitRefused) << p.all();
    EXPECT_EQ(p.startCalls, 0);
    EXPECT_TRUE(contains(p.all(), "REFUSED:")) << p.all();

    FakePlatform f;
    f.reg = RegistrationStatus{RegistrationState::NotRegistered, {}, {}};
    EXPECT_EQ(run(f, {"launch", "iracing", "--force"}), cli::kExitOk) << f.all();
    EXPECT_EQ(f.startCalls, 1);
    EXPECT_TRUE(contains(f.all(), "WARNING:")) << f.all();
    EXPECT_FALSE(contains(f.all(), "REFUSED:")) << f.all();
}

TEST(SrxrRun, UT34_UnreadableRegistrationWarnsAndStarts)
{
    FakePlatform p;
    p.reg = RegistrationStatus{RegistrationState::QueryFailed, {}, "denied (fake)"};
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitOk) << p.all();
    EXPECT_EQ(p.startCalls, 1);
    EXPECT_TRUE(contains(p.all(), "WARNING:"));
}

TEST(SrxrRun, UT34_StartedEnvironmentKeepsOtherEntriesWhole)
{
    FakePlatform p;
    for (const auto& e : awkwardEntries()) p.env.push_back(e);
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitOk) << p.all();
    ASSERT_EQ(p.startCalls, 1);
    for (const auto& e : awkwardEntries()) {
        const auto found = entriesNamed(p.startedPlan.environment, srxr::frontend::environmentName(e));
        ASSERT_EQ(found.size(), 1u) << srxr::frontend::environmentName(e);
        EXPECT_TRUE(found[0] == e) << srxr::frontend::environmentName(e) << " changed or cut";
    }
    EXPECT_EQ(withoutLayerVariables(p.startedPlan.environment), withoutLayerVariables(p.env));
    // And never printed.
    EXPECT_FALSE(contains(p.all(), std::string(64, 'x')));
    EXPECT_FALSE(contains(p.all(), "a=b==c="));
}

TEST(SrxrRun, UT34_GlobalVariableWarningsAreShown)
{
    FakePlatform p;
    p.globalWarnings = {"SRXR_LAYER_ENABLE is set user-wide (fake)"};
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitOk) << p.all();
    EXPECT_EQ(p.startCalls, 1);
    EXPECT_TRUE(contains(p.all(), "set user-wide (fake)"));
}

TEST(SrxrRun, UT34_ManifestOptionIsMadeAbsoluteAndItsVariablesUsed)
{
    FakePlatform p;
    const fs::path mine = workDir() / "dev" / "SimRacingXR_Layer.json";
    p.addFile(mine, manifestText(true, "DEV_ENABLE", "DEV_DISABLE"));
    p.otherFiles.insert(norm(workDir() / "dev" / "SimRacingXR_Layer.dll"));
    EXPECT_EQ(run(p, {"launch", "iracing", "--manifest", "dev/SimRacingXR_Layer.json"}), cli::kExitOk) << p.all();
    ASSERT_EQ(p.startCalls, 1);
    EXPECT_EQ(entriesNamed(p.startedPlan.environment, "DEV_ENABLE"), (std::vector<std::string>{"DEV_ENABLE=1"}));
    EXPECT_TRUE(entriesNamed(p.startedPlan.environment, kEnable).empty());
    ASSERT_FALSE(p.registrationQueries.empty());
    EXPECT_EQ(p.registrationQueries.back(), norm(mine));
}

TEST(SrxrRun, UT34_ExeOptionStartsThatExe)
{
    FakePlatform p;
    const fs::path mine = root() / "Games" / "iRacingUI.exe";
    p.otherFiles.insert(norm(mine));
    EXPECT_EQ(run(p, {"launch", "iracing", "--exe=" + mine.generic_string()}), cli::kExitOk) << p.all();
    ASSERT_EQ(p.startCalls, 1);
    EXPECT_TRUE(samePath(p.startedPlan.exe, mine));
}

TEST(SrxrRun, UT34_NoExeRefuses)
{
    FakePlatform p;
    p.otherFiles.erase(norm(iracingUi86()));
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitRefused);
    EXPECT_EQ(p.startCalls, 0);
}

TEST(SrxrRun, UT34_FailedStartExitsOneAndStillLogs)
{
    FakePlatform p;
    p.startOk = false;
    p.startError = "CreateProcess failed with error 740 (fake)";
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitRefused);
    EXPECT_EQ(p.startCalls, 1);
    EXPECT_TRUE(contains(p.all(), "740")) << p.all();
    EXPECT_EQ(p.written.count(norm(cli::launchLogPath(fakeDataRoot()))), 1u) << "files written: " << writtenNames(p);
}

TEST(SrxrRun, UT34_LogWriteFailureOnlyWarns)
{
    FakePlatform p;
    p.writeOk = false;
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitOk) << p.all();
    EXPECT_EQ(p.startCalls, 1);
}

TEST(SrxrRun, UT34_UnknownGameIsAUsageErrorNamingIt)
{
    FakePlatform p;
    EXPECT_EQ(run(p, {"launch", "assetto"}), cli::kExitUsage);
    EXPECT_EQ(p.startCalls, 0);
    EXPECT_TRUE(contains(p.all(), "assetto")) << p.all();
}

TEST(SrxrRun, UT34_UserCopyOfGameListWinsOverBundled)
{
    FakePlatform p;
    p.addFile(userList(), iracingList("iRacing (my copy)"));
    EXPECT_EQ(run(p, {"launch", "iracing", "--dry-run"}), cli::kExitOk) << p.all();
    EXPECT_TRUE(contains(p.outText, "iRacing (my copy)")) << p.outText;

    FakePlatform l;
    l.addFile(userList(), iracingList("iRacing (my copy)"));
    EXPECT_EQ(run(l, {"list"}), cli::kExitOk);
    EXPECT_TRUE(contains(l.outText, "iRacing (my copy)")) << l.outText;
}

TEST(SrxrRun, UT34_BrokenUserCopyIsRefusedNamingTheFieldNeverFallsBack)
{
    FakePlatform p;
    p.addFile(userList(), oneGame("\"id\": \"iracing\", \"name\": \"n\", \"exeCandidates\": [5]"));
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitRefused);
    EXPECT_EQ(p.startCalls, 0);
    EXPECT_TRUE(contains(p.all(), "games[0].exeCandidates[0]")) << p.all();

    FakePlatform l;
    l.addFile(userList(), "{ \"version\": 2, \"games\": [] }");
    EXPECT_EQ(run(l, {"list"}), cli::kExitRefused);
    EXPECT_TRUE(contains(l.all(), "version")) << l.all();
}

TEST(SrxrRun, UT34_NoGameListAnywhereExitsOne)
{
    FakePlatform p;
    p.files.erase(norm(bundledList()));
    EXPECT_EQ(run(p, {"launch", "iracing"}), cli::kExitRefused);
    EXPECT_EQ(p.startCalls, 0);
    FakePlatform l;
    l.files.erase(norm(bundledList()));
    EXPECT_EQ(run(l, {"list"}), cli::kExitRefused);
}

TEST(SrxrRun, UT34_ConfigOptionReplacesTheLookup)
{
    FakePlatform p;
    p.addFile(userList(), "{ broken");  // would be refused if looked at
    const fs::path mine = workDir() / "games.json";
    p.addFile(mine, iracingList("iRacing (config option)"));
    EXPECT_EQ(run(p, {"launch", "iracing", "--dry-run", "--config", "games.json"}), cli::kExitOk) << p.all();
    EXPECT_TRUE(contains(p.outText, "iRacing (config option)")) << p.outText;

    FakePlatform m;
    EXPECT_EQ(run(m, {"list", "--config", "missing.json"}), cli::kExitRefused);
}
