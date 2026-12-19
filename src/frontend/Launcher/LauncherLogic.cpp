// LauncherLogic: portable decisions of SimRacingXR_Launcher (M1; IF-09, IF-10, IT-01).
#include "LauncherLogic.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace srxr::frontend {

namespace {

namespace dg = srxr::diagnostics;

// The bundle's fixed names. The bench exe name comes from SystemStatusInput, the
// single place the status code keeps it.
constexpr const char* kBenchFolder = "bench";
constexpr const char* kLayerFolder = "layer";
constexpr const char* kScriptsFolder = "scripts";
constexpr const char* kLayerManifestName = "SimRacingXR_Layer.json";
constexpr const char* kRunlogExeName = "srxr_runlog.exe";
constexpr const char* kDataFolder = "SimRacingXR";

char upperAscii(char c)
{
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

std::string upperName(const std::string& name)
{
    std::string out = name;
    std::transform(out.begin(), out.end(), out.begin(), upperAscii);
    return out;
}

// Lexically normal and without a trailing separator ("/a/b/" -> "/a/b"), except a
// root such as "/" or "C:\\", which keeps it.
std::filesystem::path normalFolder(const std::filesystem::path& folder)
{
    std::filesystem::path p = folder.lexically_normal();
    while (!p.empty() && !p.has_filename() && p.has_relative_path()) {
        p = p.parent_path();
    }
    return p;
}

}  // namespace

// ---- UTF-8 paths ----------------------------------------------------------------

std::string pathToUtf8(const std::filesystem::path& path)
{
#if defined(__cpp_char8_t)
    const auto s = path.u8string();
    return std::string(s.begin(), s.end());
#else
    return path.u8string();
#endif
}

std::filesystem::path utf8ToPath(const std::string& text)
{
#if defined(__cpp_char8_t)
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
#else
    return std::filesystem::u8path(text);
#endif
}

// ---- Paths ---------------------------------------------------------------------

LauncherPaths defaultLauncherPaths(const std::filesystem::path& launcherExe, const std::filesystem::path& dataRoot,
                                   const std::filesystem::path& layerLog)
{
    LauncherPaths p;
    p.launcherDir = normalFolder(launcherExe.lexically_normal().parent_path());
    p.benchExe = (p.launcherDir / kBenchFolder / utf8ToPath(dg::SystemStatusInput{}.benchExeName)).lexically_normal();
    p.layerManifest = (p.launcherDir / kLayerFolder / kLayerManifestName).lexically_normal();
    p.runlogExe = (p.launcherDir / kRunlogExeName).lexically_normal();
    p.scriptsDir = (p.launcherDir / kScriptsFolder).lexically_normal();
    if (!dataRoot.empty()) {
        const std::filesystem::path root = dataRoot / kDataFolder;
        p.benchWorkDir = (root / "bench").lexically_normal();
        p.logsDir = (root / "logs").lexically_normal();
        p.benchConsoleLog = p.logsDir / "bench-console.log";
        p.benchConsolePrevLog = p.logsDir / "bench-console.prev.log";
    }
    p.layerLog = layerLog;
    return p;
}

// ---- Environment ----------------------------------------------------------------

const char* toString(LayerMode mode)
{
    return mode == LayerMode::WithLayer ? "with layer" : "without layer";
}

std::string environmentName(const std::string& entry)
{
    const std::size_t eq = entry.find('=', entry.empty() ? 0 : 1);  // a leading '=' is part of the name
    return eq == std::string::npos ? entry : entry.substr(0, eq);
}

bool environmentNamesEqual(const std::string& a, const std::string& b)
{
    return a.size() == b.size() && upperName(a) == upperName(b);
}

bool environmentNameLess(const std::string& a, const std::string& b)
{
    const std::string ua = upperName(a);
    const std::string ub = upperName(b);
    // Unsigned bytes: UTF-8 then sorts in code point order.
    return std::lexicographical_compare(ua.begin(), ua.end(), ub.begin(), ub.end(), [](char x, char y) {
        return static_cast<unsigned char>(x) < static_cast<unsigned char>(y);
    });
}

std::vector<std::string> buildChildEnvironment(const std::vector<std::string>& parentEnvironment,
                                               const LayerVariables& variables, LayerMode mode,
                                               const std::string& loaderDebug)
{
    std::vector<std::string> out;
    out.reserve(parentEnvironment.size() + 3);
    auto indexOf = [&out](const std::string& name) -> std::size_t {
        for (std::size_t i = 0; i < out.size(); ++i) {
            if (environmentNamesEqual(environmentName(out[i]), name)) {
                return i;
            }
        }
        return out.size();
    };
    for (const std::string& entry : parentEnvironment) {
        if (entry.empty()) {
            continue;
        }
        if (indexOf(environmentName(entry)) == out.size()) {
            out.push_back(entry);
        }
    }
    auto remove = [&](const std::string& name) {
        if (name.empty()) {
            return;
        }
        out.erase(std::remove_if(out.begin(), out.end(),
                                 [&name](const std::string& e) { return environmentNamesEqual(environmentName(e), name); }),
                  out.end());
    };
    auto set = [&](const std::string& name, const std::string& value) {
        if (name.empty()) {
            return;
        }
        const std::size_t i = indexOf(name);
        const std::string entry = name + "=" + value;
        if (i == out.size()) {
            out.push_back(entry);
        } else {
            out[i] = entry;
        }
    };

    if (mode == LayerMode::WithLayer) {
        set(variables.enableEnvironment, "1");
        remove(variables.disableEnvironment);
    } else {
        remove(variables.enableEnvironment);
        set(variables.disableEnvironment, "1");
    }
    if (!loaderDebug.empty()) {
        set(kLoaderDebugVariable, loaderDebug);
    }
    std::stable_sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return environmentNameLess(environmentName(a), environmentName(b));
    });
    return out;
}

// ---- Command line and console header -------------------------------------------

std::string quoteCommandLineArgument(const std::string& argument)
{
    if (!argument.empty() && argument.find_first_of(" \t\n\v\"") == std::string::npos) {
        return argument;
    }
    std::string out = "\"";
    std::size_t backslashes = 0;
    for (const char c : argument) {
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        if (c == '"') {
            out.append(2 * backslashes + 1, '\\');
            out += '"';
        } else {
            out.append(backslashes, '\\');
            out += c;
        }
        backslashes = 0;
    }
    out.append(2 * backslashes, '\\');  // before the closing quote
    out += '"';
    return out;
}

std::string buildCommandLine(const std::filesystem::path& exe, const std::string& extraArguments)
{
    std::string line = quoteCommandLineArgument(pathToUtf8(exe));
    const std::size_t first = extraArguments.find_first_not_of(" \t\r\n");
    if (first != std::string::npos) {
        const std::size_t last = extraArguments.find_last_not_of(" \t\r\n");
        line += ' ';
        line += extraArguments.substr(first, last - first + 1);
    }
    return line;
}

std::vector<std::string> benchConsoleHeader(const BenchStartInfo& s)
{
    const openxr::LayerManifestInfo& m = s.manifestInfo;
    std::string layer = s.mode == LayerMode::WithLayer ? "on" : "off";
    if (m.valid) {
        layer += " (" + m.name + "; enable " + (m.enableEnvironment.empty() ? std::string("(none)") : m.enableEnvironment) +
                 "; disable " + m.disableEnvironment + ")";
    } else {
        layer += " (manifest not read: " + m.error + ")";
    }
    std::string bench = "# bench " + pathToUtf8(s.benchExe);
    if (!s.arguments.empty()) {
        bench += " " + s.arguments;
    }
    return {
        "# bench-console.log " + s.dateUtc + " (SimRacingXR_Launcher)",
        bench,
        "# workdir " + pathToUtf8(s.workDir),
        "# manifest " + pathToUtf8(s.manifest),
        "# layer " + layer,
        std::string("# XR_LOADER_DEBUG ") + (s.loaderDebug.empty() ? "not set" : s.loaderDebug),
    };
}

std::vector<std::string> manifestWarnings(const std::filesystem::path& manifest, const openxr::LayerManifestInfo& info)
{
    std::vector<std::string> out;
    if (!info.valid) {
        out.push_back("The layer manifest can't be used: " + info.error);
        return out;
    }
    if (info.enableEnvironment.empty()) {
        out.push_back("The manifest has no enable_environment: if registered, the layer loads into every OpenXR app, "
                      "not just the bench.");
    }
    std::string error;
    const std::filesystem::path library = openxr::layerLibraryFile(manifest, info, error);
    if (library.empty()) {
        out.push_back("The manifest's library_path can't be resolved: " + error);
    } else {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(library, ec)) {
            out.push_back("The manifest's library_path finds no DLL at " + pathToUtf8(library) +
                          ": the loader will skip the layer.");
        }
    }
    return out;
}

// ---- Headlines ------------------------------------------------------------------

Headline varjoHeadline(const dg::SystemStatus& s)
{
    Headline h;
    const bool baseRunning = s.varjoBase.state == "Running";
    const bool headsetConnected = s.headset.state == "Connected";
    if (baseRunning && headsetConnected) {
        h.level = dg::StatusLevel::Green;
        h.text = "Varjo XR-4: running";
        h.detail = "Varjo Base " + s.varjoBaseVersion + " runs and the headset is connected.";
    } else if (s.varjoBase.state == "NotRunning" || s.headset.state == "NotFound") {
        h.level = dg::StatusLevel::Red;
        h.text = "Varjo XR-4: not running";
        h.detail = s.varjoBase.state == "NotRunning" ? s.varjoBase.sentence : s.headset.sentence;
    } else {
        h.level = dg::StatusLevel::Amber;
        h.text = "Varjo XR-4: can't confirm";
        h.detail = !baseRunning ? s.varjoBase.sentence : s.headset.sentence;
    }
    return h;
}

Headline applicationHeadline(const dg::SystemStatus& s)
{
    Headline h;
    const bool layerActive = s.layer.state == "Active";
    if (s.benchApp.state == "Running") {
        if (layerActive) {
            h.level = dg::StatusLevel::Green;
            h.text = "SimRacingXR: bench running with layer active";
        } else {
            h.level = dg::StatusLevel::Amber;
            h.text = "SimRacingXR: bench running, layer not seen";
        }
        h.detail = s.layer.sentence;
    } else if (s.benchApp.state == "NotRunning") {
        if (layerActive) {
            h.level = dg::StatusLevel::Amber;
            h.text = "SimRacingXR: bench not running, layer active in another app";
            h.detail = s.layer.sentence;
        } else {
            h.level = dg::StatusLevel::Red;
            h.text = "SimRacingXR: not running";
            h.detail = s.benchApp.sentence;
        }
    } else {
        h.level = dg::StatusLevel::Amber;
        h.text = "SimRacingXR: can't tell";
        h.detail = s.benchApp.sentence;
    }
    return h;
}

// ---- Log text -------------------------------------------------------------------

std::string lastLines(const std::string& text, std::size_t maxLines)
{
    std::size_t end = text.size();
    while (end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r')) {
        --end;
    }
    if (maxLines == 0 || end == 0) {
        return {};
    }
    std::size_t start = end;
    std::size_t lines = 0;
    while (start > 0) {
        if (text[start - 1] == '\n' && ++lines == maxLines) {
            break;
        }
        --start;
    }
    std::string out;
    out.reserve(end - start);
    for (std::size_t i = start; i < end; ++i) {
        if (text[i] != '\r') {
            out += text[i];
        }
    }
    return out;
}

namespace {

// Bytes [size - maxBytes, size) of a file (pass SIZE_MAX for the whole file), read
// without blocking anyone else. On Windows the file is opened with read, write and
// delete sharing, so the bench keeps writing and the launcher can rotate
// bench-console.log while the status thread reads it (std::ifstream shares only read
// and write there, which makes MoveFileExW fail). nullopt when it can't be opened.
// cut is set when bytes before the returned range were skipped.
std::optional<std::string> readSharedFile(const std::filesystem::path& file, std::size_t maxBytes, bool& cut)
{
    cut = false;
#if defined(_WIN32)
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0) {
        CloseHandle(h);
        return std::nullopt;
    }
    const std::uint64_t total = static_cast<std::uint64_t>(size.QuadPart);
    cut = total > maxBytes;
    const std::uint64_t start = cut ? total - maxBytes : 0;
    LARGE_INTEGER offset{};
    offset.QuadPart = static_cast<LONGLONG>(start);
    if (!SetFilePointerEx(h, offset, nullptr, FILE_BEGIN)) {
        CloseHandle(h);
        return std::nullopt;
    }
    std::string text(static_cast<std::size_t>(total - start), '\0');
    std::size_t got = 0;
    while (got < text.size()) {
        const DWORD want = static_cast<DWORD>(std::min<std::size_t>(text.size() - got, 1u << 20));
        DWORD chunk = 0;
        if (!ReadFile(h, text.data() + got, want, &chunk, nullptr) || chunk == 0) {
            break;  // shrunk meanwhile (truncated by a new start): keep what was read
        }
        got += chunk;
    }
    CloseHandle(h);
    text.resize(got);
    return text;
#else
    std::ifstream in(file, std::ios::in | std::ios::binary);
    if (!in.is_open()) {
        return std::nullopt;
    }
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0) {
        return std::nullopt;
    }
    cut = static_cast<std::uint64_t>(size) > maxBytes;
    const std::streamoff start = cut ? size - static_cast<std::streamoff>(maxBytes) : 0;
    in.seekg(start, std::ios::beg);
    std::string text(static_cast<std::size_t>(size - start), '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return text;
#endif
}

}  // namespace

std::optional<std::string> readFileTail(const std::filesystem::path& file, std::size_t maxBytes)
{
    bool cut = false;
    std::optional<std::string> text = readSharedFile(file, maxBytes, cut);
    if (text && cut) {
        const std::size_t nl = text->find('\n');
        text->erase(0, nl == std::string::npos ? text->size() : nl + 1);
    }
    return text;
}

std::optional<std::string> readWholeFile(const std::filesystem::path& file)
{
    bool cut = false;
    return readSharedFile(file, SIZE_MAX, cut);
}

// ---- Run log --------------------------------------------------------------------

namespace {
std::tm utcTm(std::time_t time)
{
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &time);
#else
    gmtime_r(&time, &utc);
#endif
    return utc;
}
}  // namespace

std::string utcIso(std::time_t time)
{
    const std::tm utc = utcTm(time);
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return text;
}

std::string runLogFileName(std::time_t time)
{
    const std::tm utc = utcTm(time);
    char text[48];
    std::strftime(text, sizeof(text), "run-%Y%m%d-%H%M%S.log", &utc);
    return text;
}

std::vector<std::string> runLogWarnings(const RunLogContext& c)
{
    std::vector<std::string> out;
    if (!c.lastStartMode) {
        out.push_back("The launcher hasn't started the bench since it opened: the logs may come from another run.");
    } else if (*c.lastStartMode == LayerMode::WithoutLayer) {
        out.push_back("The bench was last started without the layer: the layer log is from an earlier run.");
    }
    if (!c.layerLogExists) {
        out.push_back("There is no layer log: the layer has not run.");
    } else if (c.lastStartUnixS && c.layerLogWriteUnixS && *c.layerLogWriteUnixS + 1 < *c.lastStartUnixS) {
        // 1 s of slack for the file system's time stamp resolution.
        out.push_back("The layer log was last written before the bench was started: it is stale, from an earlier run.");
    }
    if (c.benchRunning) {
        out.push_back("The bench is still running: the run log will be partial and clean_shutdown will fail. "
                      "Quit the bench with Esc in its console window first.");
    }
    return out;
}

std::vector<std::string> runLogHeaderLines(const RunLogHeaderInfo& info, const dg::LayerLogReport& report,
                                           const dg::RunHealth& health)
{
    const dg::RunHealthInput& in = health.input;
    const dg::LayerSession* session = report.lastSession();
    std::vector<std::string> header = {
        "SimRacingXR run log (SimRacingXR_Launcher " + info.launcherVersion + ")",
        "commit=" + in.commit + " branch=" + in.branch + " date=" + in.date + " target=" + in.target,
        "layer_log=" + pathToUtf8(info.layerLog) + " console=" +
            (info.benchConsoleLog.empty() ? std::string("(none)") : pathToUtf8(info.benchConsoleLog)),
        "varjo_base=" + in.varjoBase + " (from " + (info.varjoBaseSource.empty() ? std::string("the launcher") : info.varjoBaseSource) + ")",
        std::string("bench started ") +
            (info.lastStartMode ? toString(*info.lastStartMode) : "outside the launcher (or not at all)"),
        "layer log: " + std::to_string(report.totalLines) + " lines, " + std::to_string(report.sessions.size()) +
            " session(s), " + std::to_string(report.unparsedLines) + " unparsed; last session: " +
            (session ? std::to_string(session->windows.size()) : "0") + " windows, " +
            std::to_string(health.windowsAfterWarmup) + " after the warm-up",
    };
    if (session && session->startSeen) {
        header.push_back("layer " + session->layerName + " in \"" + session->applicationName + "\", OpenXR " +
                         std::to_string(session->openxrMajor) + "." + std::to_string(session->openxrMinor));
    }
    for (const std::string& warning : info.acceptedWarnings) {
        header.push_back("WARNING (confirmed): " + warning);
    }
    for (const std::string& reason : health.failReasons) {
        header.push_back("FAIL: " + reason);
    }
    return header;
}

}  // namespace srxr::frontend
