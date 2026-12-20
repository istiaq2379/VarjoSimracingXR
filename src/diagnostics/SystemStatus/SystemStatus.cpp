#include "SystemStatus.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <sstream>

namespace srxr::diagnostics
{
namespace
{
std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool containsNoCase(const std::string& text, const std::string& part) { return lower(text).find(lower(part)) != std::string::npos; }
bool equalsNoCase(const std::string& a, const std::string& b) { return lower(a) == lower(b); }

std::string fixed(double value, int decimals)
{
    char text[64];
    std::snprintf(text, sizeof(text), "%.*f", decimals, value);
    return text;
}

std::string joined(const std::vector<std::string>& items)
{
    std::string out;
    for (const std::string& item : items) {
        out += (out.empty() ? "" : ", ") + item;
    }
    return out;
}

StatusLine line(const char* name, const char* state, StatusLevel level, std::string sentence)
{
    return StatusLine{name, state, level, std::move(sentence)};
}

std::string parentFolder(const std::string& path)
{
    return std::filesystem::u8path(path).parent_path().u8string();
}

LayerActivity activityOf(const LayerWindow& w)
{
    LayerActivity a;
    a.windowTimeS = w.timeS;
    a.fps = (w.frames > 1 && w.displaySpanMs > 0.0) ? (w.frames - 1) * 1000.0 / w.displaySpanMs : 0.0;
    a.waitP99Ms = w.waitFrame.p99Ms;
    a.layerP99Ms = w.layerPerFrame.p99Ms;
    a.missedFrames = w.missedFrames;
    return a;
}
}  // namespace

std::string manifestStringValue(const std::string& text, const std::string& key)
{
    const std::string quotedKey = "\"" + key + "\"";
    size_t pos = text.find(quotedKey);
    if (pos == std::string::npos) {
        return {};
    }
    pos = text.find(':', pos + quotedKey.size());
    if (pos == std::string::npos) {
        return {};
    }
    pos = text.find_first_not_of(" \t\r\n", pos + 1);
    if (pos == std::string::npos || text[pos] != '"') {
        return {};
    }
    std::string value;
    for (size_t i = pos + 1; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"') {
            return value;
        }
        if (c == '\\' && i + 1 < text.size()) {
            const char next = text[++i];
            switch (next) {
            case 'n':
                value += '\n';
                break;
            case 't':
                value += '\t';
                break;
            default:
                value += next;  // \\ \" \/ ; \uXXXX is not expected in a runtime path
                break;
            }
            continue;
        }
        value += c;
    }
    return {};  // no closing quote
}

std::string varjoBaseVersionFromPrograms(const std::vector<InstalledProgram>& programs)
{
    for (const InstalledProgram& program : programs) {
        if (containsNoCase(program.displayName, kVarjoBaseDisplayName) && !program.displayVersion.empty()) {
            return program.displayVersion;
        }
    }
    return {};
}

std::vector<std::string> varjoLibSearchFolders(const SystemFacts& facts, SystemProbe& probe)
{
    std::vector<std::string> folders;
    auto add = [&folders](const std::string& folder) {
        if (folder.empty()) {
            return;
        }
        for (const std::string& known : folders) {
            if (equalsNoCase(known, folder)) {
                return;
            }
        }
        folders.push_back(folder);
    };
    if (!facts.activeRuntimeLibraryPath.empty()) {
        add(parentFolder(facts.activeRuntimeLibraryPath));
    }
    for (const std::string& exe : facts.varjoProcessesRunning) {
        if (const std::optional<std::string> image = probe.processImagePath(exe)) {
            add(parentFolder(*image));
        }
    }
    return folders;
}

SystemFacts gatherSystemFacts(SystemProbe& probe, const SystemStatusInput& input)
{
    SystemFacts f;
    // Every step on its own: a failure in one leaves that fact unknown, never the rest.
    try {
        f.runningProcesses = probe.runningProcessNames();
        if (f.runningProcesses) {
            for (const VarjoProcessName& varjo : kVarjoProcessNames) {
                for (const std::string& running : *f.runningProcesses) {
                    if (equalsNoCase(running, varjo.exeName)) {
                        f.varjoProcessesRunning.push_back(varjo.exeName);
                        break;
                    }
                }
            }
        }
    } catch (const std::exception&) {
    }

    try {
        f.activeRuntimeManifest = probe.activeOpenXrRuntime();
        if (f.activeRuntimeManifest) {
            if (const std::optional<std::string> text = probe.readTextFile(*f.activeRuntimeManifest)) {
                f.activeRuntimeManifestRead = true;
                f.activeRuntimeName = manifestStringValue(*text, "name");
                const std::string library = manifestStringValue(*text, "library_path");
                if (!library.empty()) {
                    // The loader resolves a relative library_path against the manifest's folder.
                    std::filesystem::path path = std::filesystem::u8path(library);
                    if (path.is_relative()) {
                        path = std::filesystem::u8path(*f.activeRuntimeManifest).parent_path() / path;
                    }
                    f.activeRuntimeLibraryPath = path.lexically_normal().u8string();
                }
            }
        }
    } catch (const std::exception&) {
    }

    try {
        f.varjoBaseVersion = "unknown";
        // The uninstall entry first: it is the installer's own product version. The file
        // version of a running Varjo exe is the fallback; a component's file version can
        // differ from the product's, so the source is recorded with it.
        const std::string fromPrograms = varjoBaseVersionFromPrograms(probe.installedPrograms());
        if (!fromPrograms.empty()) {
            f.varjoBaseVersion = fromPrograms;
            f.varjoBaseVersionSource = "uninstall entry";
        } else {
            for (const std::string& exe : f.varjoProcessesRunning) {
                const std::optional<std::string> image = probe.processImagePath(exe);
                const std::optional<std::string> version = image ? probe.fileVersion(*image) : std::nullopt;
                if (version && !version->empty()) {
                    f.varjoBaseVersion = *version;
                    f.varjoBaseVersionSource = "file version of " + *image;
                    break;
                }
            }
        }
    } catch (const std::exception&) {
    }

    try {
        f.headsetDetail = std::string(kVarjoLibName) + " not found";
        for (const std::string& folder : varjoLibSearchFolders(f, probe)) {
            const std::string candidate = (std::filesystem::u8path(folder) / kVarjoLibName).u8string();
            if (probe.fileExists(candidate)) {
                f.headset = probe.queryVarjoIsAvailable(candidate, f.headsetDetail);
                break;
            }
        }
    } catch (const std::exception&) {
        f.headset = HeadsetPresence::Unknown;
    }

    try {
        if (!input.layerLogFile.empty()) {
            const std::string logPath = input.layerLogFile.u8string();
            f.layerLogExists = probe.fileExists(logPath);
            if (f.layerLogExists) {
                f.layerLogAgeS = probe.fileAgeSeconds(logPath);
                if (const std::optional<std::string> text = probe.readTextFile(logPath)) {
                    std::istringstream in(*text);
                    const LayerLogReport report = parseLayerLog(in);
                    if (const LayerSession* session = report.lastSession()) {
                        f.layerSession = *session;
                    }
                }
            }
        }
    } catch (const std::exception&) {
    }
    return f;
}

SystemStatus evaluateSystemStatus(const SystemFacts& f, const SystemStatusInput& input)
{
    SystemStatus s;
    s.varjoBaseVersion = f.varjoBaseVersion.empty() ? "unknown" : f.varjoBaseVersion;
    const std::string version = s.varjoBaseVersion == "unknown" ? "version unknown" : s.varjoBaseVersion;

    // Varjo Base.
    if (!f.runningProcesses) {
        s.varjoBase = line("Varjo Base", "Unknown", StatusLevel::Amber, "Can't list processes (Varjo Base " + version + ").");
    } else if (!f.varjoProcessesRunning.empty()) {
        s.varjoBase = line("Varjo Base", "Running", StatusLevel::Green, "Varjo Base " + version + " is running (" + joined(f.varjoProcessesRunning) + ").");
    } else {
        s.varjoBase = line("Varjo Base", "NotRunning", StatusLevel::Red, "No Varjo Base process is running (Varjo Base " + version + ").");
    }

    // OpenXR runtime.
    if (!f.activeRuntimeManifest || f.activeRuntimeManifest->empty()) {
        s.openxrRuntime = line("OpenXR runtime", "NotSet", StatusLevel::Red, "No active OpenXR runtime is set.");
    } else {
        const bool varjo = containsNoCase(*f.activeRuntimeManifest, kVarjoRuntimeMarker) || containsNoCase(f.activeRuntimeName, kVarjoRuntimeMarker);
        const std::string what = f.activeRuntimeName.empty() ? *f.activeRuntimeManifest : f.activeRuntimeName + " (" + *f.activeRuntimeManifest + ")";
        if (varjo) {
            s.openxrRuntime = line("OpenXR runtime", "Varjo", StatusLevel::Green, "Varjo is the active OpenXR runtime: " + what + ".");
        } else {
            s.openxrRuntime = line("OpenXR runtime", "Other", StatusLevel::Amber, "The active OpenXR runtime is not Varjo's: " + what + ".");
        }
        if (!f.activeRuntimeManifestRead) {
            s.openxrRuntime.sentence += " Its manifest can't be read.";
        }
    }

    // Headset.
    switch (f.headset) {
    case HeadsetPresence::Available:
        s.headset = line("Headset", "Connected", StatusLevel::Green, "Varjo reports the headset available (" + f.headsetDetail + ").");
        break;
    case HeadsetPresence::NotAvailable:
        s.headset = line("Headset", "NotFound", StatusLevel::Red, "Varjo reports no headset available (" + f.headsetDetail + ").");
        break;
    case HeadsetPresence::Unknown:
        s.headset = line("Headset", "Unknown", StatusLevel::Amber, "Can't tell whether the headset is there: " + f.headsetDetail + ".");
        break;
    }

    // Bench app.
    if (!f.runningProcesses) {
        s.benchApp = line("Bench app", "Unknown", StatusLevel::Amber, "Can't list processes.");
    } else {
        const bool running = std::any_of(f.runningProcesses->begin(), f.runningProcesses->end(),
            [&input](const std::string& name) { return equalsNoCase(name, input.benchExeName); });
        s.benchApp = running ? line("Bench app", "Running", StatusLevel::Green, input.benchExeName + " is running.")
                             : line("Bench app", "NotRunning", StatusLevel::Red, input.benchExeName + " is not running.");
    }

    // SimRacingXR layer.
    const LayerSession* session = f.layerSession ? &*f.layerSession : nullptr;
    if (!f.layerLogExists || session == nullptr || !session->startSeen) {
        s.layer = line("SimRacingXR layer", "NotSeen", StatusLevel::Red,
            f.layerLogExists ? "The layer log has no layer start line." : "No layer log: the layer has not run.");
    } else {
        if (!session->windows.empty()) {
            s.layerActivity = activityOf(session->windows.back());
        }
        const std::string app = "\"" + session->applicationName + "\"";
        const bool recent = f.layerLogAgeS && *f.layerLogAgeS <= input.activeWindowS;
        if (s.layerActivity && recent && !session->instanceDestroyedSeen) {
            const LayerActivity& a = *s.layerActivity;
            s.layer = line("SimRacingXR layer", "Active", StatusLevel::Green,
                "Timing " + app + ": " + fixed(a.fps, 1) + " fps, wait p99 " + fixed(a.waitP99Ms, 2) + " ms, layer p99 " + fixed(a.layerP99Ms, 3) +
                    " ms, " + std::to_string(a.missedFrames) + " missed.");
        } else {
            std::string why;
            if (session->instanceDestroyedSeen) {
                why = "the OpenXR instance of " + app + " was destroyed";
            } else if (!s.layerActivity) {
                why = "loaded in " + app + ", no timing window yet";
            } else if (f.layerLogAgeS) {
                why = "no timing window for " + fixed(*f.layerLogAgeS, 0) + " s";
            } else {
                why = "can't tell when the log was last written";
            }
            s.layer = line("SimRacingXR layer", "Idle", StatusLevel::Amber, "Layer idle: " + why + ".");
        }
    }
    return s;
}

std::filesystem::path defaultLayerLogFile()
{
    std::filesystem::path base;
#if defined(_WIN32)
    wchar_t* value = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&value, &length, L"LOCALAPPDATA") == 0 && value != nullptr) {
        base = std::filesystem::path(value);
        std::free(value);
    }
#endif
    if (base.empty()) {
        std::error_code error;
        base = std::filesystem::temp_directory_path(error);
        if (error) {
            return {};
        }
    }
    return base / "SimRacingXR" / "logs" / "SimRacingXR_Layer.log";
}

SystemStatus querySystemStatus(SystemProbe& probe, const SystemStatusInput& input)
{
    return evaluateSystemStatus(gatherSystemFacts(probe, input), input);
}
}  // namespace srxr::diagnostics
