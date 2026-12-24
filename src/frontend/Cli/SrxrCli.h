// SrxrCli: the decisions of srxr, the command-line launcher (milestone M2, first
// version of M8d; SR-09, SR-12 in part, SR-14, IF-10, IT-02; proposed UT-34). Owner: frontend-dev.
//
// Portable C++17 with no platform headers, so unit-tester can test it on any
// compiler: the arguments, the game list from launcher.json, the launch plan (exe,
// working folder, command line, the game's environment with the layer's variables
// from the manifest, refusals and warnings) and the text srxr prints. runCli() is
// the whole program behind a CliPlatform interface; srxr.exe passes the Windows one
// (CliWin.h), tests a fake. All strings are UTF-8.
//
//   srxr list
//   srxr launch <game> [--no-layer] [--loader-debug <level>] [--exe <path>]
//                      [--manifest <path>] [--config <path>] [--force] [--dry-run]
//                      [-- <game arguments>]
//   srxr help | --help | -h
//   srxr --version
//
// M8d adds launch options (--rig, --wheel, --mask) to the option table in
// SrxrCli.cpp and fields to LaunchRequest; nothing else changes shape.
#pragma once

#include "LauncherLogic.h"      // LayerMode, LayerVariables, buildChildEnvironment
#include "LayerRegistration.h"  // srxr::openxr::LayerManifestInfo, RegistrationStatus

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::frontend::cli {

// ---- Exit codes ---------------------------------------------------------------------

inline constexpr int kExitOk = 0;       // started, listed, printed help, or a dry run with nothing refused
inline constexpr int kExitRefused = 1;  // refused, the game list is broken or missing, or the start failed
inline constexpr int kExitUsage = 2;    // bad arguments or an unknown game id

// ---- Arguments ----------------------------------------------------------------------

enum class Command { Help, Version, List, Launch };

struct LaunchRequest {
    std::string gameId;  // lower-case ASCII
    LayerMode mode = LayerMode::WithLayer;  // --no-layer: WithoutLayer
    std::string loaderDebug;                // --loader-debug, lower-case; empty: XR_LOADER_DEBUG left as it is
    std::filesystem::path exe;              // --exe: replaces the game's exe candidates
    std::filesystem::path manifest;         // --manifest: replaces <exe dir>\layer\SimRacingXR_Layer.json
    bool force = false;                     // --force: a conflicting process or a layer the loader won't load warns instead of refusing
    bool dryRun = false;                    // --dry-run: print the plan, start nothing
    std::vector<std::string> gameArguments; // after "--", passed on as given
};

struct Request {
    Command command = Command::Help;
    std::filesystem::path configFile;  // --config (list and launch): replaces the launcher.json lookup
    LaunchRequest launch;              // Command::Launch only
};

struct ParseResult {
    bool ok = false;
    Request request;
    std::string error;  // names the bad argument; empty when ok
};

// The loader levels --loader-debug takes: error, warn, info, verbose, all.
const std::vector<std::string>& loaderDebugLevels();

// args without the program name, UTF-8. No arguments is an error ("no command given").
// Option names are case-sensitive; game ids and loader levels are not. Options take
// "--name value" or "--name=value"; a flag given a value, an option given twice, a
// missing value, an unknown option or command, or a second positional argument is an
// error that names it.
ParseResult parseArguments(const std::vector<std::string>& args);

std::string helpText();
std::string versionText(const std::string& version, const std::string& commit, const std::string& branch);

// ---- Game list (launcher.json, schemas/launcher.schema.json) ------------------------

inline constexpr int kGameListVersion = 1;

struct GameEntry {
    std::string id;                            // lower-case, unique
    std::string name;                          // shown, e.g. "iRacing"
    std::vector<std::string> exeCandidates;    // tried in order; %NAME% expanded from srxr's environment
    std::vector<std::string> arguments;        // always passed, before the game arguments
    std::string layerProcess;                  // the exe that opens OpenXR (shown and logged), may be empty
    std::vector<std::string> mustNotBeRunning; // exe file names; a running one would not get the variable
    std::string note;                          // shown by srxr list, may be empty
};

struct GameList {
    int version = kGameListVersion;
    std::vector<GameEntry> games;
};

struct GameListResult {
    bool ok = false;
    GameList list;
    std::string error;  // names the field, e.g. "games[0].exeCandidates[1]: must be a string"
};

// Checks the same rules as schemas/launcher.schema.json (types, required fields, no
// unknown fields (the launcher's "testMaskPanel" and "rigMaskPanel" sections are allowed and not checked), id pattern ^[a-z0-9][a-z0-9_-]*$, unique ids, version 1) and adds
// the line and column of the bad field. A version above 1 is refused as written by a
// newer srxr. No migration is needed yet; a version 2 adds one here.
GameListResult parseGameList(std::string_view text);

// Where launcher.json is looked for, in order: <dataRoot>\SimRacingXR\config\launcher.json
// (the person's copy; skipped when dataRoot is empty), then <exeDir>\config\launcher.json
// (the default bundled with srxr). The first that exists is used, and a broken one is
// refused, never skipped for the next.
std::vector<std::filesystem::path> gameListSearchPaths(const std::filesystem::path& dataRoot,
                                                       const std::filesystem::path& exeDir);

// The game with this id, case-insensitive; nullptr when there is none.
const GameEntry* findGame(const GameList& list, std::string_view id);

// ---- Environment variables in paths --------------------------------------------------

struct ExpandResult {
    bool ok = false;
    std::string text;
    std::string missing;  // the first %NAME% the environment doesn't have
};

// Replaces each %NAME% with its value from environment ("NAME=value" entries, names
// case-insensitive, as Windows). A '%' with no closing '%' stays as it is. A name the
// environment doesn't have makes the result not ok.
ExpandResult expandEnvironmentVariables(const std::string& text, const std::vector<std::string>& environment);

// ---- Launch plan ----------------------------------------------------------------------

struct LaunchInput {
    LaunchRequest request;
    GameEntry game;
    std::vector<std::string> parentEnvironment;  // srxr's own, "NAME=value"
    std::filesystem::path manifest;              // the manifest used (from --manifest or the default)
    openxr::LayerManifestInfo manifestInfo;
    std::vector<std::string> runningProcesses;  // exe file names of running processes
    bool processListRead = true;                // false: the list couldn't be read
    std::optional<openxr::RegistrationStatus> registration;  // nullopt: not checked
    std::filesystem::path gameListFile;         // shown in the header
    std::filesystem::path logFile;              // shown in the header; may be empty
    std::string dateUtc;
    std::string version;
};

// The one question the plan asks the disk: is there a file here? An empty function
// answers no for every path.
using FileExists = std::function<bool(const std::filesystem::path& file)>;

struct LaunchPlan {
    bool canStart = false;  // no refusals
    std::filesystem::path exe;
    std::filesystem::path workDir;      // the exe's folder
    std::string commandLine;            // quoted exe, the game's arguments, then the game arguments
    std::vector<std::string> environment;  // the game's whole block, sorted, from buildChildEnvironment
    std::vector<std::string> environmentChanges;  // "NAME=value" or "NAME not set" (in the game's block), layer and loader variables only
    std::vector<std::string> header;    // "# ..." lines for the console and the log
    std::vector<std::string> notes;     // exe candidates tried
    std::vector<std::string> warnings;
    std::vector<std::string> refusals;
};

// isFile answers for the exe candidates, --exe and the manifest's DLL (resolved with
// openxr::layerLibraryFile).
// Refuses when:
//   - no exe is found (--exe or a candidate);
//   - a mustNotBeRunning process runs (a warning with --force);
//   - with the layer: the manifest is invalid, its DLL is missing, or (registration
//     given) the layer is NotRegistered, RegisteredDisabled or RegisteredElsewhere
//     (each a warning with --force, as the loader wouldn't load this layer).
// Warns when:
//   - the process list couldn't be read;
//   - with the layer: the manifest has no enable_environment, the registration is
//     QueryFailed, or other copies are registered beside this one;
//   - without the layer: the manifest can't be read (its disable variable isn't set).
// The registration isn't looked at without the layer.
LaunchPlan buildLaunchPlan(const LaunchInput& input, const FileExists& isFile);

// The header, the notes as "# ...", then "WARNING: ..." and "REFUSED: ..." lines.
std::vector<std::string> planText(const LaunchPlan& plan);

// What srxr list prints: each game's id, name, the exe found (or "not found"), what
// must not be running, and its note; the file it came from first.
std::string listText(const GameList& list, const std::filesystem::path& source,
                     const std::vector<std::string>& environment, const FileExists& isFile);

// The manifest srxr uses by default: <exeDir>\layer\SimRacingXR_Layer.json (rig bundle).
std::filesystem::path defaultManifestPath(const std::filesystem::path& exeDir);

// The log srxr writes at each start: <dataRoot>\SimRacingXR\logs\srxr-launch.log (empty
// when dataRoot is empty).
std::filesystem::path launchLogPath(const std::filesystem::path& dataRoot);

// ---- The whole program ------------------------------------------------------------------

struct BuildInfo {
    std::string version;
    std::string commit;
    std::string branch;
};

// What srxr asks of the system. srxr.exe implements it with Win32 (CliWin.h).
class CliPlatform {
public:
    virtual ~CliPlatform() = default;
    virtual std::vector<std::string> environment() = 0;    // srxr's own
    virtual std::filesystem::path exeDir() = 0;            // srxr.exe's folder
    virtual std::filesystem::path dataRoot() = 0;          // %LOCALAPPDATA% (temp when unset), may be empty
    virtual std::filesystem::path absolute(const std::filesystem::path& path) = 0;  // against the working directory
    virtual bool isFile(const std::filesystem::path& file) = 0;
    virtual std::optional<std::string> readFile(const std::filesystem::path& file) = 0;
    virtual std::vector<std::string> runningProcesses(bool& ok) = 0;  // exe file names
    virtual std::optional<openxr::RegistrationStatus> registration(const std::filesystem::path& manifest) = 0;
    // Warnings when the layer's variables are set user-wide or machine-wide.
    virtual std::vector<std::string> globalEnvironmentWarnings(const LayerVariables& variables) = 0;
    virtual std::string utcNow() = 0;  // "2026-12-19T13:00:00Z"
    // Starts the plan's exe in its folder with its command line and environment, does
    // not wait. False and error on failure.
    virtual bool start(const LaunchPlan& plan, std::uint32_t& processId, std::string& error) = 0;
    // Replaces the file with these lines; false on failure (srxr then only warns).
    virtual bool writeLines(const std::filesystem::path& file, const std::vector<std::string>& lines,
                            std::string& error) = 0;
    virtual void out(const std::string& text) = 0;  // stdout, text ends with '\n' where needed
    virtual void err(const std::string& text) = 0;  // stderr
};

// Parses args (without the program name), loads launcher.json, and lists, prints help
// or the version, or plans and starts a launch. Returns kExitOk, kExitRefused or kExitUsage.
int runCli(const std::vector<std::string>& args, CliPlatform& platform, const BuildInfo& build);

}  // namespace srxr::frontend::cli
