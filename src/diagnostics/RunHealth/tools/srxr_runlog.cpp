// srxr_runlog: writes a pull request's run log from the bench console and the layer
// log, ending with the run health summary (plan: "Proof of a working change", IF-09,
// SR-07). Prints the summary; exit 0 on PASS, 1 on FAIL, 2 on bad input.

#include "RunHealth.h"
#include "SystemStatus.h"
#if defined(_WIN32)
#include "SystemStatusWin.h"
#endif

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <locale>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace dg = srxr::diagnostics;

namespace
{
constexpr int kExitPass = 0;
constexpr int kExitFail = 1;
constexpr int kExitBadInput = 2;

const char* const kUsage =
    "usage: srxr_runlog [--layer-log <path>] [--console <path>] --out <path>\n"
    "                   [--commit <sha>] [--branch <name>] [--target <name>] [--varjo-base <version>]\n"
    "                   [--warmup-s <seconds>] [--baseline-missed <frames>] [--hook-budget-ms <ms>]\n"
    "  --layer-log        the layer log; default %LOCALAPPDATA%\\SimRacingXR\\logs\\SimRacingXR_Layer.log\n"
    "  --console          the bench's console output, saved to a file\n"
    "  --out              the run log to write, e.g. tests/results/runs/<branch with / as ->.log\n"
    "  --varjo-base       default: read from the Varjo Base install on Windows, else n/a\n"
    "  --warmup-s         summary windows earlier than this are skipped (default 5)\n"
    "  --baseline-missed  missed frames of the same run with the layer off; without it missed_frames is n/a\n"
    "  --hook-budget-ms   default 0.30 (plan, SR-07)\n"
    "exit: 0 PASS, 1 FAIL, 2 bad input\n";

struct Options {
    std::string layerLog;
    std::string console;
    std::string out;
    std::string commit = "unknown";
    std::string branch = "unknown";
    std::string target = "bench";
    std::optional<std::string> varjoBase;
    double warmupS = dg::RunHealthInput{}.warmupS;
    double hookBudgetMs = dg::RunHealthInput{}.hookBudgetMs;
    std::optional<uint64_t> baselineMissed;
};

template <typename T>
bool parseValue(const std::string& text, T& out)
{
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    T value{};
    in >> value;
    if (in.fail() || !in.eof()) {
        return false;
    }
    out = value;
    return true;
}

// args: the command line without the program name, in UTF-8.
bool parseArgs(const std::vector<std::string>& args, Options& o, std::string& error)
{
    const size_t argc = args.size();
    for (size_t i = 0; i < argc; ++i) {
        const std::string& arg = args[i];
        if (arg == "--help" || arg == "-h") {
            error.clear();
            return false;
        }
        if (i + 1 >= argc) {
            error = "missing value after " + arg;
            return false;
        }
        const std::string& value = args[++i];
        if (arg == "--layer-log") {
            o.layerLog = value;
        } else if (arg == "--console") {
            o.console = value;
        } else if (arg == "--out") {
            o.out = value;
        } else if (arg == "--commit") {
            o.commit = value;
        } else if (arg == "--branch") {
            o.branch = value;
        } else if (arg == "--target") {
            o.target = value;
        } else if (arg == "--varjo-base") {
            o.varjoBase = value;
        } else if (arg == "--warmup-s") {
            if (!parseValue(value, o.warmupS) || o.warmupS < 0.0) {
                error = "--warmup-s needs a number >= 0";
                return false;
            }
        } else if (arg == "--hook-budget-ms") {
            if (!parseValue(value, o.hookBudgetMs) || o.hookBudgetMs <= 0.0) {
                error = "--hook-budget-ms needs a number > 0";
                return false;
            }
        } else if (arg == "--baseline-missed") {
            unsigned long long n = 0;
            if (value.empty() || value[0] == '-' || !parseValue(value, n)) {
                error = "--baseline-missed needs a whole number >= 0";
                return false;
            }
            o.baselineMissed = n;
        } else {
            error = "unknown option " + arg;
            return false;
        }
    }
    if (o.out.empty()) {
        error = "--out is required";
        return false;
    }
    return true;
}

std::optional<std::string> readFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in.is_open()) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string utcNowIso()
{
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return text;
}

std::string installedVarjoBase(std::string& source)
{
#if defined(_WIN32)
    try {
        const std::unique_ptr<dg::SystemProbe> probe = dg::makeWindowsSystemProbe();
        const dg::SystemFacts facts = dg::gatherSystemFacts(*probe, dg::SystemStatusInput{});
        if (facts.varjoBaseVersion != "unknown" && !facts.varjoBaseVersion.empty()) {
            source = facts.varjoBaseVersionSource;
            return facts.varjoBaseVersion;
        }
    } catch (const std::exception&) {
    }
#endif
    source = "no Varjo Base install found";
    return "n/a";
}

int run(const std::vector<std::string>& args)
{
    Options o;
    std::string error;
    if (!parseArgs(args, o, error)) {
        if (!error.empty()) {
            std::cerr << "srxr_runlog: " << error << "\n";
        }
        std::cerr << kUsage;
        return error.empty() ? kExitPass : kExitBadInput;
    }

    const std::filesystem::path layerLogPath = o.layerLog.empty() ? dg::defaultLayerLogFile() : std::filesystem::u8path(o.layerLog);
    if (layerLogPath.empty()) {
        std::cerr << "srxr_runlog: no --layer-log and no default log folder (LOCALAPPDATA or temp)\n";
        return kExitBadInput;
    }
    const std::optional<std::string> layerText = readFile(layerLogPath);
    if (!layerText) {
        std::cerr << "srxr_runlog: can't read the layer log " << layerLogPath.u8string() << "\n";
        return kExitBadInput;
    }
    std::string consoleText;
    if (!o.console.empty()) {
        const std::optional<std::string> text = readFile(std::filesystem::u8path(o.console));
        if (!text) {
            std::cerr << "srxr_runlog: can't read the console file " << o.console << "\n";
            return kExitBadInput;
        }
        consoleText = *text;
    }

    std::istringstream layerStream(*layerText);
    const dg::LayerLogReport report = dg::parseLayerLog(layerStream);
    const dg::LayerSession* session = report.lastSession();
    const dg::LayerSession none;

    dg::RunHealthInput input;
    input.commit = o.commit;
    input.branch = o.branch;
    input.date = utcNowIso();
    input.target = o.target;
    std::string varjoSource = "--varjo-base";
    input.varjoBase = o.varjoBase ? *o.varjoBase : installedVarjoBase(varjoSource);
    input.warmupS = o.warmupS;
    input.hookBudgetMs = o.hookBudgetMs;
    input.baselineMissedFrames = o.baselineMissed;
    const dg::RunHealth health = dg::evaluateRunHealth(session ? *session : none, input);

    std::vector<std::string> header = {
        "SimRacingXR run log (srxr_runlog)",
        "commit=" + input.commit + " branch=" + input.branch + " date=" + input.date + " target=" + input.target,
        "layer_log=" + layerLogPath.u8string() + " console=" + (o.console.empty() ? std::string("(none)") : o.console),
        "varjo_base=" + input.varjoBase + " (from " + varjoSource + ")",
        "layer log: " + std::to_string(report.totalLines) + " lines, " + std::to_string(report.sessions.size()) + " session(s), " +
            std::to_string(report.unparsedLines) + " unparsed; last session: " + (session ? std::to_string(session->windows.size()) : "0") +
            " windows, " + std::to_string(health.windowsAfterWarmup) + " after the warm-up",
    };
    if (session && session->startSeen) {
        header.push_back("layer " + session->layerName + " in \"" + session->applicationName + "\", OpenXR " + std::to_string(session->openxrMajor) +
                         "." + std::to_string(session->openxrMinor));
    }
    for (const std::string& reason : health.failReasons) {
        header.push_back("FAIL: " + reason);
    }

    const std::string runLog = dg::formatRunLog(header, consoleText, *layerText, health);
    const std::filesystem::path outPath = std::filesystem::u8path(o.out);
    std::error_code ignored;
    if (outPath.has_parent_path()) {
        std::filesystem::create_directories(outPath.parent_path(), ignored);
    }
    std::ofstream out(outPath, std::ios::out | std::ios::trunc | std::ios::binary);
    out << runLog;
    out.close();
    if (!out) {
        std::cerr << "srxr_runlog: can't write " << o.out << "\n";
        return kExitBadInput;
    }

    std::cout << dg::formatRunHealth(health);
    for (const std::string& reason : health.failReasons) {
        std::cerr << "FAIL: " << reason << "\n";
    }
    return health.result == dg::Verdict::Pass ? kExitPass : kExitFail;
}
}  // namespace

#if defined(_WIN32)
// The arguments arrive as UTF-16 so that paths outside the ANSI code page survive;
// everything after this works in UTF-8 and opens files through u8path.
int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> args;
    try {
        for (int i = 1; i < argc; ++i) {
            args.push_back(std::filesystem::path(argv[i]).u8string());
        }
    } catch (const std::exception&) {
        std::cerr << "srxr_runlog: an argument is not valid UTF-16\n";
        return kExitBadInput;
    }
    return run(args);
}
#else
int main(int argc, char** argv)
{
    // Other platforms pass the bytes as they are, which is UTF-8 on Linux and macOS.
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }
    return run(args);
}
#endif
