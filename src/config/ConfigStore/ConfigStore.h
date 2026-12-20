// ConfigStore: where the config folder lives (SR-14, IF-06, IF-08; UT-03).
// Owner: frontend-dev. Part of srxr_config (src/config).
//
// Design rule (plan, Module design): %LOCALAPPDATA%\SimRacingXR\config, never the
// working directory. The folder is always an absolute path built from LOCALAPPDATA,
// so the game (iRacing's sim, whose working directory is the game's folder), the
// bench, srxr and the editor all find the same files.
//
// No fallback: when LOCALAPPDATA is unset, empty or not an absolute path, resolving
// fails with an error that says so, rather than guessing a folder (a relative or temp
// folder would make the game read a different rig.json from the one the person edits).
//
// Portable C++17, never throws. The environment is injectable so tests resolve the
// folder on any platform from a LOCALAPPDATA of their choosing; the system version
// reads the process's LOCALAPPDATA (on Windows as UTF-16, so a non-ASCII user name works).
#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace srxr::config {

// The variable's value as UTF-8, or nullopt when it is unset.
using EnvironmentLookup = std::function<std::optional<std::string>(const char* name)>;

inline constexpr const char* kLocalAppDataVariable = "LOCALAPPDATA";
inline constexpr const char* kAppFolderName = "SimRacingXR";
inline constexpr const char* kConfigFolderName = "config";

struct ConfigFolder {
    bool ok = false;
    std::filesystem::path path;  // <LOCALAPPDATA>\SimRacingXR\config, absolute and normalised, when ok
    std::string error;           // why not, when !ok
};

// From a LOCALAPPDATA value already read (nullopt: unset).
ConfigFolder resolveConfigFolder(const std::optional<std::filesystem::path>& localAppData);

// From LOCALAPPDATA as env returns it (UTF-8).
ConfigFolder resolveConfigFolder(const EnvironmentLookup& env);

// From the process's own LOCALAPPDATA.
ConfigFolder resolveConfigFolderFromSystem();

// <folder>/<fileName>, e.g. configFile(folder, "rig.json").
std::filesystem::path configFile(const ConfigFolder& folder, std::string_view fileName);

// A path as UTF-8, for logs and error messages (Windows paths are UTF-16 inside).
std::string pathToUtf8(const std::filesystem::path& path);

}  // namespace srxr::config
