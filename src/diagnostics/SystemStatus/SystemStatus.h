#pragma once

// SystemStatus: at a glance, is the Varjo XR-4 running and is our application
// running (IF-09). Five lines for the GUI, each a one-word state, a level for its
// dot and a short sentence:
//   Varjo Base, OpenXR runtime, Headset, Bench app, SimRacingXR layer.
//
// The decisions are portable and unit-tested here: gatherSystemFacts() asks a
// SystemProbe what the machine shows, and evaluateSystemStatus() turns those facts
// into the lines. The Windows probe (processes, registry, VarjoLib, file versions) is
// in SystemStatusWin.h; tests use a fake probe. Nothing here opens an OpenXR session:
// Varjo runs one OpenXR app at a time, and a status check must never take that slot.

#include "RunHealth.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace srxr::diagnostics
{
// Varjo Base process names, matched case-insensitively against running .exe names.
// UNVERIFIED: written from memory of a Varjo Base install, not checked against a
// source or the rig. Confirm in Task Manager (Details tab) on gunner2379 and fix this
// table; a missing name only makes the Varjo Base line amber or red, it breaks nothing.
struct VarjoProcessName {
    const char* exeName;
    const char* role;
};
inline constexpr VarjoProcessName kVarjoProcessNames[] = {
    {"VarjoCompositor.exe", "compositor"},
    {"VarjoBase.exe", "Varjo Base"},
    {"VarjoHome.exe", "Varjo Home"},
};

// Uninstall entries whose DisplayName contains this (case-insensitive) give the Varjo Base version.
inline constexpr const char* kVarjoBaseDisplayName = "Varjo Base";
// An OpenXR runtime is Varjo's when its manifest path or its "name" contains this (case-insensitive).
inline constexpr const char* kVarjoRuntimeMarker = "varjo";
// The Varjo native SDK library whose varjo_IsAvailable() answers "is the headset there".
inline constexpr const char* kVarjoLibName = "VarjoLib.dll";

enum class HeadsetPresence { Unknown, Available, NotAvailable };

// One "Programs and Features" entry.
struct InstalledProgram {
    std::string displayName;
    std::string displayVersion;
};

// What the machine shows. Each probe call may fail; a failure is "unknown", never an
// exception. All strings are UTF-8.
class SystemProbe
{
public:
    virtual ~SystemProbe() = default;
    // Running process exe names (e.g. "VarjoCompositor.exe"). nullopt: can't tell.
    virtual std::optional<std::vector<std::string>> runningProcessNames() = 0;
    // Full path of the first running process with this exe name (case-insensitive).
    virtual std::optional<std::string> processImagePath(const std::string& exeName) = 0;
    // HKLM\SOFTWARE\Khronos\OpenXR\1\ActiveRuntime. nullopt: not set or can't read.
    virtual std::optional<std::string> activeOpenXrRuntime() = 0;
    virtual std::optional<std::string> readTextFile(const std::string& path) = 0;
    virtual bool fileExists(const std::string& path) = 0;
    // Seconds since the file was last written. nullopt: no such file or can't tell.
    virtual std::optional<double> fileAgeSeconds(const std::string& path) = 0;
    // Installed programs (the 64-bit and 32-bit uninstall lists).
    virtual std::vector<InstalledProgram> installedPrograms() = 0;
    // The file version resource of an exe or DLL, e.g. "4.10.0.12". nullopt: none.
    virtual std::optional<std::string> fileVersion(const std::string& path) = 0;
    // Loads VarjoLib.dll from this full path and calls varjo_IsAvailable(). Unknown
    // when it can't load or the function is missing; detail says why.
    virtual HeadsetPresence queryVarjoIsAvailable(const std::string& varjoLibPath, std::string& detail) = 0;
};

struct SystemStatusInput {
    std::string benchExeName = "SimRacingXR.exe";  // the bench target in varjo-openxr/CMakeLists.txt
    std::filesystem::path layerLogFile;            // the layer's log; empty: layer NotSeen
    double activeWindowS = 3.0;  // layer Active when its log was written this recently and holds a window
};

// The latest summary window of the layer, in the units the GUI shows.
struct LayerActivity {
    double windowTimeS = 0.0;  // the window's stamp, seconds since the layer log started
    double fps = 0.0;          // (frames - 1) / display span: the span runs from the first frame's display time to the last's
    double waitP99Ms = 0.0;
    double layerP99Ms = 0.0;
    uint32_t missedFrames = 0;
};

// Everything gatherSystemFacts() learned; evaluateSystemStatus() decides from this alone.
struct SystemFacts {
    std::optional<std::vector<std::string>> runningProcesses;
    std::vector<std::string> varjoProcessesRunning;  // exe names from kVarjoProcessNames that run

    std::optional<std::string> activeRuntimeManifest;  // path from the registry
    bool activeRuntimeManifestRead = false;
    std::string activeRuntimeName;         // the manifest's runtime "name", if any
    std::string activeRuntimeLibraryPath;  // the manifest's "library_path", made absolute

    HeadsetPresence headset = HeadsetPresence::Unknown;
    std::string headsetDetail;  // which VarjoLib was asked, or why it couldn't be

    std::string varjoBaseVersion = "unknown";
    std::string varjoBaseVersionSource;  // "uninstall entry" or "file version of <path>"

    bool layerLogExists = false;
    std::optional<double> layerLogAgeS;
    std::optional<LayerSession> layerSession;  // the log's last session
};

enum class StatusLevel { Green, Amber, Red };

struct StatusLine {
    std::string name;      // "Varjo Base", "OpenXR runtime", "Headset", "Bench app", "SimRacingXR layer"
    std::string state;     // one word: Running, NotRunning, Varjo, Other, NotSet, Connected, NotFound, Active, Idle, NotSeen, Unknown
    StatusLevel level = StatusLevel::Amber;
    std::string sentence;  // short, for a person
};

struct SystemStatus {
    StatusLine varjoBase;
    StatusLine openxrRuntime;
    StatusLine headset;
    StatusLine benchApp;
    StatusLine layer;
    std::string varjoBaseVersion = "unknown";
    std::optional<LayerActivity> layerActivity;  // set when the layer log has a window

    // The five lines in display order.
    std::vector<StatusLine> lines() const { return {varjoBase, openxrRuntime, headset, benchApp, layer}; }
};

// Extracts a top-level string value ("library_path", "name") from an OpenXR runtime
// manifest. Minimal: handles the escapes a Windows path needs. Empty when absent.
std::string manifestStringValue(const std::string& manifestText, const std::string& key);

// Varjo Base's version from the uninstall list: the DisplayVersion of the first entry
// whose DisplayName contains kVarjoBaseDisplayName. Empty when there is none.
std::string varjoBaseVersionFromPrograms(const std::vector<InstalledProgram>& programs);

// Folders where VarjoLib.dll may sit: the active runtime's library folder, then the
// folders of the running Varjo processes. No fixed install path.
std::vector<std::string> varjoLibSearchFolders(const SystemFacts& facts, SystemProbe& probe);

// Asks the probe everything. Never throws; each failure leaves its fact unknown.
SystemFacts gatherSystemFacts(SystemProbe& probe, const SystemStatusInput& input);

// Pure: the five lines from the facts.
SystemStatus evaluateSystemStatus(const SystemFacts& facts, const SystemStatusInput& input);

// %LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log, where the layer's bootstrap
// settings put its log (src/varjo/FrameHook/FrameHookSettings.cpp); the system temp
// folder instead when LOCALAPPDATA is unset, as the layer does. Empty if neither exists.
// The folder and file name mirror the layer's bootstrap until diagnostics.json gives
// both (IF-06).
std::filesystem::path defaultLayerLogFile();

// One call for the GUI: gather, then evaluate.
SystemStatus querySystemStatus(SystemProbe& probe, const SystemStatusInput& input);
}  // namespace srxr::diagnostics
