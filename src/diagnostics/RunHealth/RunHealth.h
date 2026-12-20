#pragma once

// RunHealth: reads the layer's text log and writes the run log that a pull request
// carries as its proof (plan: "Proof of a working change", IF-09, SR-07).
//
// Until the Logger exists (build step 9), the layer's own log
// (src/varjo/FrameHook/LayerLog, one summary line a second) is the only record of a
// run. This library parses that log, judges the run against the plan's budgets and
// formats the run health summary block. Portable C++17, no platform headers, so it
// is unit-tested anywhere (UT-16).
//
// Budgets and the warm-up are inputs with the plan's values as defaults; nothing in
// the logic is tuned in the source. diagnostics.json will feed them (IF-06, M4).

#include <cstdint>
#include <filesystem>
#include <istream>
#include <optional>
#include <string>
#include <vector>

namespace srxr::diagnostics
{
// One statistic over one summary window, in milliseconds.
struct WindowStat {
    double meanMs = 0.0;
    double p99Ms = 0.0;
    double maxMs = 0.0;
};

// One "frames ... exceptions N" summary line of the layer (one per timing window).
struct LayerWindow {
    double timeS = 0.0;          // the line's time stamp: seconds since the layer log started
    uint32_t frames = 0;         // xrEndFrame calls in the window
    double displaySpanMs = 0.0;  // last minus first predicted display time in the window
    WindowStat waitFrame;        // downstream xrWaitFrame
    WindowStat endFrame;         // downstream xrEndFrame
    WindowStat layerPerFrame;    // the layer's own time per frame (SR-07's statistic)
    uint32_t missedFrames = 0;   // display periods skipped, this window only
    uint32_t droppedSamples = 0; // samples a full window buffer dropped, this window only
    // The next three are running totals of the layer process, not per window.
    uint64_t lockMissesTotal = 0;
    uint64_t logLinesDroppedTotal = 0;
    uint64_t exceptionsTotal = 0;
};

// A "Caught an exception in <entry point>; ..." line. The layer writes one per entry
// point; later exceptions there are only counted in the summary line.
struct LayerExceptionLine {
    double timeS = 0.0;
    std::string entryPoint;
};

// Everything the layer logged for one OpenXR instance: from its start line to the
// next start line or the end of the file.
struct LayerSession {
    bool startSeen = false;  // "SimRacingXR layer <name> in "<app>" ..." line
    double startTimeS = 0.0;
    std::string layerName;
    std::string applicationName;
    std::string engineName;
    uint32_t openxrMajor = 0;
    uint32_t openxrMinor = 0;

    bool hooksLineSeen = false;  // "Hooks: xrWaitFrame on, ..." line
    bool waitFrameHooked = false;
    bool endFrameHooked = false;
    bool destroyInstanceHooked = false;

    std::vector<LayerWindow> windows;
    std::vector<LayerExceptionLine> exceptionLines;
    uint32_t otherInstances = 0;  // "Another OpenXR instance was created; ..." lines

    bool instanceDestroyedSeen = false;  // "OpenXR instance destroyed (...); layer idle"
    bool instanceDestroyedOk = false;    // ... with "(ok)"
    double instanceDestroyedTimeS = 0.0;

    double lastTimeS = 0.0;     // time stamp of the session's last time-stamped line
    uint32_t unparsedLines = 0; // lines in this session the parser did not recognise
};

struct LayerLogReport {
    bool fileRead = false;  // parseLayerLogFile: the file opened; parseLayerLog: always true
    // One session per layer start line. Lines before the first start line, if any, go
    // into a session with startSeen == false. The layer truncates its log at each
    // xrCreateInstance, so a real file usually holds one session.
    std::vector<LayerSession> sessions;
    uint32_t totalLines = 0;     // non-empty lines
    uint32_t unparsedLines = 0;  // over all sessions

    // The session a run log is about: the last one. nullptr when there is none.
    const LayerSession* lastSession() const { return sessions.empty() ? nullptr : &sessions.back(); }
};

// Parses the layer log format written by src/varjo/FrameHook/LayerLog.cpp:
// "[%10.3f] <text>" per line. Never throws on bad content: unknown lines are counted.
LayerLogReport parseLayerLog(std::istream& in);
LayerLogReport parseLayerLogFile(const std::filesystem::path& file);

// A measured indicator's verdict. NotApplicable prints as "n/a".
enum class Verdict { NotApplicable, Pass, Fail };

struct RunHealthInput {
    std::string commit = "unknown";
    std::string branch = "unknown";
    std::string date = "unknown";  // UTC, ISO 8601, e.g. 2026-12-19T13:00:00Z
    std::string target = "bench";
    std::string varjoBase = "n/a";
    double warmupS = 5.0;  // summary windows stamped earlier than this are skipped
    // Budgets: plan, "CPU and GPU memory and performance" (SR-07, SR-08).
    double hookBudgetMs = 0.30;
    double maskGpuBudgetMs = 0.50;
    double cpuPrivateGrowthBudgetMbPerH = 2.0;
    double gpuDedicatedGrowthBudgetMb = 0.0;
    // Missed frames of the same run with the layer off. Without it the verdict is n/a.
    std::optional<uint64_t> baselineMissedFrames;
};

struct RunHealth {
    RunHealthInput input;

    std::optional<double> durationS;  // the session's last time stamp
    bool layerLoaded = false;
    std::string state = "off";  // off, loaded, passthrough (masking comes with the mask)

    std::optional<uint64_t> errors;
    std::optional<uint64_t> passthroughFallbacks;  // n/a until the layer logs fallbacks
    std::optional<bool> crash;                     // n/a until CrashDump exists
    std::optional<bool> cleanShutdown;

    uint32_t windowsAfterWarmup = 0;

    std::optional<double> hookCpuMsP99;
    Verdict hookCpuVerdict = Verdict::NotApplicable;
    std::optional<double> maskGpuMsP99;  // n/a until the mask is drawn
    Verdict maskGpuVerdict = Verdict::NotApplicable;
    std::optional<uint64_t> missedFrames;
    Verdict missedFramesVerdict = Verdict::NotApplicable;

    // Memory and CSV come with the MemorySampler and CsvWriter; n/a until then.
    std::optional<double> cpuPrivateGrowthMbPerH;
    std::optional<double> gpuDedicatedGrowthMb;
    std::optional<uint64_t> csvRows;
    std::optional<uint64_t> openxrValidationErrors;

    Verdict result = Verdict::Fail;      // only Pass or Fail
    std::vector<std::string> failReasons;  // empty on PASS; for the console, not the block
};

// Judges one session. result is PASS only when the layer loaded, at least one window
// lies after the warm-up, and every indicator that has a value passes.
RunHealth evaluateRunHealth(const LayerSession& session, const RunHealthInput& input);

// The plan's block, from "=== SimRacingXR run health ===" to "result=...", one
// "\n" after each line. Unmeasured values print as n/a.
std::string formatRunHealth(const RunHealth& health);

// The whole run log: the header lines, "--- Bench console ---", the console text,
// "--- Layer log ---", the layer log text, then the summary last (the pr-proof check
// looks for it at the end). Empty console or layer text prints a "(none)" note.
std::string formatRunLog(const std::vector<std::string>& headerLines, const std::string& benchConsoleText, const std::string& layerLogText,
    const RunHealth& health);
}  // namespace srxr::diagnostics
