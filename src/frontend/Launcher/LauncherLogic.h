// LauncherLogic: the non-UI decisions of SimRacingXR_Launcher (milestone M1; IF-09,
// IF-10, IT-01; groundwork for ConfigEditor). Owner: frontend-dev.
//
// Portable C++17 with no platform headers, so unit-tester can test it on any
// compiler: the bundle paths, the bench's environment block built from the layer
// manifest's variables, the bench command line and console log header, the two
// headline lines from SystemStatus, and the checks before a run log is written.
// All strings are UTF-8; the Windows code converts to UTF-16 at the API boundary.
#pragma once

#include "LayerRegistration.h"  // srxr::openxr::LayerManifestInfo
#include "RunHealth.h"          // srxr::diagnostics::RunHealth, LayerLogReport
#include "SystemStatus.h"       // srxr::diagnostics::SystemStatus, StatusLevel

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace srxr::frontend {

// ---- UTF-8 paths ----------------------------------------------------------------

// The same in C++17 and C++20 (u8string returns std::u8string there).
std::string pathToUtf8(const std::filesystem::path& path);
std::filesystem::path utf8ToPath(const std::string& text);

// ---- Paths of the release bundle ---------------------------------------------------
//
//   <launcherDir>\SimRacingXR_Launcher.exe, srxr_runlog.exe
//   <launcherDir>\bench\SimRacingXR.exe
//   <launcherDir>\layer\SimRacingXR_Layer.json (+ .dll, .pdb)
//   <launcherDir>\scripts\*.ps1
//
// and the per-user data under <dataRoot>\SimRacingXR (dataRoot is %LOCALAPPDATA%, or
// the temp folder when it is unset, as the layer does). Never the working directory.
struct LauncherPaths {
    std::filesystem::path launcherDir;
    std::filesystem::path benchExe;
    std::filesystem::path layerManifest;
    std::filesystem::path runlogExe;
    std::filesystem::path scriptsDir;
    std::filesystem::path benchWorkDir;         // <dataRoot>\SimRacingXR\bench (the bench writes its calibration here)
    std::filesystem::path logsDir;              // <dataRoot>\SimRacingXR\logs
    std::filesystem::path benchConsoleLog;      // <logsDir>\bench-console.log, truncated at each start
    std::filesystem::path benchConsolePrevLog;  // <logsDir>\bench-console.prev.log, the run before
    std::filesystem::path layerLog;             // as given: diagnostics::defaultLayerLogFile()
};

// launcherExe: the launcher's own full path. Paths are lexically normal, and
// launcherDir has no trailing separator ("/a/x/../L.exe" gives "/a"; a root keeps
// its own, e.g. "/"). Nothing is checked on disk. An empty dataRoot leaves the
// per-user paths empty.
LauncherPaths defaultLauncherPaths(const std::filesystem::path& launcherExe, const std::filesystem::path& dataRoot,
                                   const std::filesystem::path& layerLog);

// ---- The bench's environment -----------------------------------------------------

enum class LayerMode { WithLayer, WithoutLayer };
const char* toString(LayerMode mode);  // "with layer", "without layer"

// The layer's variables, from its manifest. An empty name is left alone.
struct LayerVariables {
    std::string enableEnvironment;
    std::string disableEnvironment;
};

// The name of one "NAME=value" entry. Windows keeps hidden per-drive entries such as
// "=C:=C:\dir": a leading '=' belongs to the name. An entry with no '=' is all name.
std::string environmentName(const std::string& entry);

// Environment names compare case-insensitively (ASCII letters; other bytes as they are).
bool environmentNamesEqual(const std::string& a, const std::string& b);

// The order CreateProcess wants: by name, case-insensitive, without regard to locale.
// Compares the upper-cased names (as Windows does, so '_' sorts after letters), byte
// by byte, which for UTF-8 is code point order.
bool environmentNameLess(const std::string& a, const std::string& b);

// The bench's environment from the launcher's (each "NAME=value"), never changing the
// launcher's own. WithLayer: enable variable = "1", disable variable removed.
// WithoutLayer: enable variable removed, disable variable = "1". A non-empty
// loaderDebug sets XR_LOADER_DEBUG to it; an empty one leaves XR_LOADER_DEBUG as the
// launcher's environment has it (an existing value survives, none is added). A set
// variable keeps the name as the manifest spells it, replacing an entry whose name
// differs only in case. Names match case-insensitively; a duplicate
// name keeps its first entry; empty entries are dropped. The result is sorted with
// environmentNameLess, ready for an environment block.
std::vector<std::string> buildChildEnvironment(const std::vector<std::string>& parentEnvironment,
                                               const LayerVariables& variables, LayerMode mode,
                                               const std::string& loaderDebug);

// The loader's debug variable, set only for the bench and only when asked.
inline constexpr const char* kLoaderDebugVariable = "XR_LOADER_DEBUG";

// ---- The bench's command line and console log --------------------------------------

// One argument as CommandLineToArgvW reads it back (quoted only when needed).
std::string quoteCommandLineArgument(const std::string& argument);

// The quoted exe followed by extraArguments as typed (may be empty), UTF-8.
std::string buildCommandLine(const std::filesystem::path& exe, const std::string& extraArguments);

struct BenchStartInfo {
    std::filesystem::path benchExe;
    std::string arguments;
    std::filesystem::path workDir;
    std::filesystem::path manifest;
    openxr::LayerManifestInfo manifestInfo;
    LayerMode mode = LayerMode::WithLayer;
    std::string loaderDebug;  // empty: not set
    std::string dateUtc;      // utcIso()
};

// The "# ..." lines the launcher writes at the top of bench-console.log, the same
// lines as installer/dev/Start-BenchWithLayer.ps1.
std::vector<std::string> benchConsoleHeader(const BenchStartInfo& start);

// What is wrong with a manifest for "Start with layer" or "Register layer": invalid,
// no enable_environment (the layer would load into every OpenXR app), or a
// library_path that finds no DLL. Checks the DLL on disk. Empty: nothing to say.
std::vector<std::string> manifestWarnings(const std::filesystem::path& manifest, const openxr::LayerManifestInfo& info);

// ---- Headlines ------------------------------------------------------------------

struct Headline {
    diagnostics::StatusLevel level = diagnostics::StatusLevel::Amber;
    std::string text;    // e.g. "Varjo XR-4: running"
    std::string detail;  // one short sentence on why
};

// Green "Varjo XR-4: running" only when Varjo Base is Running and the headset is
// Connected. Red "Varjo XR-4: not running" when Varjo Base is NotRunning or the
// headset is NotFound. Otherwise amber "Varjo XR-4: can't confirm" (partly known).
Headline varjoHeadline(const diagnostics::SystemStatus& status);

// Green "SimRacingXR: bench running with layer active" (bench Running, layer Active);
// amber "SimRacingXR: bench running, layer not seen" (bench Running, layer not Active);
// red "SimRacingXR: not running" (bench NotRunning, layer not Active); amber
// "SimRacingXR: bench not running, layer active in another app" and
// "SimRacingXR: can't tell" (process list unreadable).
Headline applicationHeadline(const diagnostics::SystemStatus& status);

// ---- Log text -------------------------------------------------------------------

// The last maxLines lines of text, without a trailing newline. Lines end at "\n";
// trailing "\n" and "\r" are dropped first, and every '\r' in the result is removed,
// so CRLF text comes back with "\n" only. maxLines 0 or text of only newlines gives "".
std::string lastLines(const std::string& text, std::size_t maxLines);

// The last maxBytes of a file, starting after the first newline when the file is
// longer (no cut line). nullopt when it can't be opened. On Windows both readers open
// the file with read, write and delete sharing, so a writer and a rename
// (bench-console.log to bench-console.prev.log) are never blocked by them.
std::optional<std::string> readFileTail(const std::filesystem::path& file, std::size_t maxBytes);

// The whole file; nullopt when it can't be opened.
std::optional<std::string> readWholeFile(const std::filesystem::path& file);

// ---- Run log --------------------------------------------------------------------

std::string utcIso(std::time_t time);          // "2026-12-19T13:00:00Z"
std::string runLogFileName(std::time_t time);  // "run-20261219-130000.log", UTC

// What the launcher knows when "Write run log" is pressed. Times are Unix seconds.
struct RunLogContext {
    std::optional<LayerMode> lastStartMode;      // nullopt: the launcher didn't start the bench this session
    std::optional<std::int64_t> lastStartUnixS;  // when it did
    bool benchRunning = false;                   // the bench the launcher started still runs
    bool layerLogExists = false;
    std::optional<std::int64_t> layerLogWriteUnixS;  // last write of the layer log
};

// Reasons to ask before writing a run log: the bench was last started without the
// layer, the layer log is missing (layerLogExists false), the launcher didn't start
// the bench, or the bench still runs (no clean shutdown yet). The layer log is stale
// when its last write is more than 1 s before the last start (layerLogWriteUnixS + 1 <
// lastStartUnixS); the 1 s covers file time stamp resolution, so a write in the same
// or the previous second counts as fresh. With layerLogExists true but no write time,
// or no start time, the staleness check is skipped (no warning from it).
// Empty: write without asking.
std::vector<std::string> runLogWarnings(const RunLogContext& context);

struct RunLogHeaderInfo {
    std::string launcherVersion;
    std::filesystem::path layerLog;
    std::filesystem::path benchConsoleLog;
    std::string varjoBaseSource;                 // where the Varjo Base version came from
    std::optional<LayerMode> lastStartMode;
    std::vector<std::string> acceptedWarnings;   // runLogWarnings the person confirmed
};

// The header lines of the run log, as srxr_runlog writes them, plus the launcher's
// version, how the bench was started, the confirmed warnings and the FAIL reasons.
std::vector<std::string> runLogHeaderLines(const RunLogHeaderInfo& info, const diagnostics::LayerLogReport& report,
                                           const diagnostics::RunHealth& health);

}  // namespace srxr::frontend
