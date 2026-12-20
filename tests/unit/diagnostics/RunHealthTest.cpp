// UT-16 (part): the run health summary computed from the run's own samples, as far as
// RunHealth provides it until the Logger and Sampler exist (build step 9). Written from
// the design in src/diagnostics/RunHealth/RunHealth.h, src/diagnostics/README.md and
// the plan's "Proof of a working change":
//
// - parseLayerLog reads the exact lines src/varjo/FrameHook writes ("[%10.3f] " prefix,
//   the start, hooks, summary window, exception, other instance and destroyed lines),
//   one session per start line, counts any other line as unparsed, never throws.
// - evaluateRunHealth: layer_loaded and state; duration is the last time stamp; errors
//   is the larger of the exception lines and the summary's running total; clean_shutdown
//   is "destroyed (ok)" seen; windows stamped earlier than the warm-up are skipped;
//   hook_cpu_ms_p99 is the highest window p99 after the warm-up against the budget;
//   missed_frames is the sum after the warm-up against the baseline, n/a without one;
//   everything without a source yet is n/a; PASS only when the layer loaded, at least
//   one window lies after the warm-up and every indicator with a value passes.
// - formatRunHealth prints the plan's block in the plan's line order, n/a for unmeasured
//   values, "\n" after each line, result=PASS or result=FAIL last.
// - formatRunLog: header, "--- Bench console ---", console, "--- Layer log ---", layer
//   log, summary last; empty console or layer text prints "(none)".
//
// What UT-16's row also asks and nothing here can check yet: the Sampler's fixed CSV
// header and columns, and every Logger line in the log (UT16_SamplerCsvAndLoggerLines
// is a GTEST_SKIP for it).

#include <gtest/gtest.h>

#include "LayerLogLines.hpp"
#include "RunHealth.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace srxr_test;
using srxr::diagnostics::LayerLogReport;
using srxr::diagnostics::LayerSession;
using srxr::diagnostics::RunHealth;
using srxr::diagnostics::RunHealthInput;
using srxr::diagnostics::Verdict;

namespace
{
LayerLogReport parse(const std::string& text)
{
    std::istringstream in(text);
    return srxr::diagnostics::parseLayerLog(in);
}

LayerSession lastSessionOf(const std::string& text)
{
    const LayerLogReport report = parse(text);
    const LayerSession* s = report.lastSession();
    return s != nullptr ? *s : LayerSession{};
}

RunHealth evaluate(const std::string& log, RunHealthInput input = {})
{
    return srxr::diagnostics::evaluateRunHealth(lastSessionOf(log), input);
}

std::vector<std::string> splitLines(const std::string& text)
{
    std::vector<std::string> lines;
    std::string line;
    std::istringstream in(text);
    while (std::getline(in, line)) lines.push_back(line);
    return lines;
}

std::vector<std::string> splitWords(const std::string& line)
{
    std::vector<std::string> words;
    std::istringstream in(line);
    std::string w;
    while (in >> w) words.push_back(w);
    return words;
}

// key -> value for the "key=value" words of a line.
std::map<std::string, std::string> keyValues(const std::string& line)
{
    std::map<std::string, std::string> kv;
    for (const std::string& w : splitWords(line)) {
        const size_t eq = w.find('=');
        if (eq != std::string::npos) kv[w.substr(0, eq)] = w.substr(eq + 1);
    }
    return kv;
}

double number(const std::string& s)
{
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    EXPECT_TRUE(end != s.c_str() && *end == '\0') << "not a number: '" << s << "'";
    return v;
}

// The last word of a line: the verdict on the indicator lines.
std::string lastWord(const std::string& line)
{
    const std::vector<std::string> words = splitWords(line);
    return words.empty() ? std::string() : words.back();
}

// The plan's block: 13 lines, the first key of each in this order.
const std::vector<std::string> kBlockFirstKeys = {"", "commit", "target", "layer_loaded", "errors", "hook_cpu_ms_p99", "mask_gpu_ms_p99",
    "missed_frames", "cpu_private_growth_mb_per_h", "gpu_dedicated_growth_mb", "csv_rows", "openxr_validation_errors", "result"};

std::string firstKey(const std::string& line)
{
    const std::vector<std::string> words = splitWords(line);
    if (words.empty()) return {};
    const size_t eq = words[0].find('=');
    return eq == std::string::npos ? std::string() : words[0].substr(0, eq);
}

RunHealthInput planInput()
{
    RunHealthInput in;
    in.commit = "3698513";
    in.branch = "varjo-xr4-integration-dev/example";
    in.date = "2026-12-17T08:30:00Z";
    in.target = "bench";
    in.varjoBase = "4.10";
    return in;
}
}  // namespace

// ================================================================ parseLayerLog

TEST(LayerLogParser, UT16_StartLineGivesLayerAppEngineAndVersion)
{
    const LayerSession s = lastSessionOf(startLine(0.001, "XR_APILAYER_SIMRACINGXR_framehook", "iRacing Sim", "iRacing Engine", 1, 1));
    EXPECT_TRUE(s.startSeen);
    EXPECT_DOUBLE_EQ(s.startTimeS, 0.001);
    EXPECT_EQ(s.layerName, "XR_APILAYER_SIMRACINGXR_framehook");
    EXPECT_EQ(s.applicationName, "iRacing Sim");
    EXPECT_EQ(s.engineName, "iRacing Engine");
    EXPECT_EQ(s.openxrMajor, 1u);
    EXPECT_EQ(s.openxrMinor, 1u);
    EXPECT_EQ(s.unparsedLines, 0u);
}

TEST(LayerLogParser, UT16_StartLineWithEmptyEngineName)
{
    const LayerSession s = lastSessionOf(startLine(0.0, "XR_APILAYER_SIMRACINGXR_framehook", "SimRacingXR", "", 1, 0));
    EXPECT_TRUE(s.startSeen);
    EXPECT_EQ(s.applicationName, "SimRacingXR");
    EXPECT_EQ(s.engineName, "");
    EXPECT_EQ(s.openxrMinor, 0u);
    EXPECT_EQ(s.unparsedLines, 0u);
}

TEST(LayerLogParser, UT16_HooksLineAllOn)
{
    const LayerSession s = lastSessionOf(startLine(0.0) + hooksLine(0.001, true, true, true));
    EXPECT_TRUE(s.hooksLineSeen);
    EXPECT_TRUE(s.waitFrameHooked);
    EXPECT_TRUE(s.endFrameHooked);
    EXPECT_TRUE(s.destroyInstanceHooked);
    EXPECT_EQ(s.unparsedLines, 0u);
}

TEST(LayerLogParser, UT16_HooksLineOffNotFoundDownstream)
{
    const LayerSession a = lastSessionOf(startLine(0.0) + hooksLine(0.001, false, true, true));
    EXPECT_TRUE(a.hooksLineSeen);
    EXPECT_FALSE(a.waitFrameHooked);
    EXPECT_TRUE(a.endFrameHooked);
    EXPECT_TRUE(a.destroyInstanceHooked);

    const LayerSession b = lastSessionOf(startLine(0.0) + hooksLine(0.001, true, false, false));
    EXPECT_TRUE(b.waitFrameHooked);
    EXPECT_FALSE(b.endFrameHooked);
    EXPECT_FALSE(b.destroyInstanceHooked);
    EXPECT_EQ(a.unparsedLines + b.unparsedLines, 0u);
}

TEST(LayerLogParser, UT16_WindowLineGivesEveryField)
{
    Window w;
    w.frames = 89;
    w.spanMs = 977.7;
    w.waitMean = 10.111, w.waitP99 = 11.222, w.waitMax = 12.333;
    w.endMean = 0.444, w.endP99 = 0.555, w.endMax = 0.666;
    w.layerMean = 0.0123, w.layerP99 = 0.0456, w.layerMax = 0.0789;
    w.missed = 4;
    w.dropped = 2;
    w.lockMisses = 17;
    w.logLines = 5;
    w.exceptions = 3;
    const LayerSession s = lastSessionOf(startLine(0.0) + hooksLine(0.0) + windowLine(1.234, w));
    ASSERT_EQ(s.windows.size(), 1u);
    const auto& win = s.windows[0];
    EXPECT_DOUBLE_EQ(win.timeS, 1.234);
    EXPECT_EQ(win.frames, 89u);
    EXPECT_NEAR(win.displaySpanMs, 977.7, 1e-9);
    EXPECT_NEAR(win.waitFrame.meanMs, 10.111, 1e-9);
    EXPECT_NEAR(win.waitFrame.p99Ms, 11.222, 1e-9);
    EXPECT_NEAR(win.waitFrame.maxMs, 12.333, 1e-9);
    EXPECT_NEAR(win.endFrame.meanMs, 0.444, 1e-9);
    EXPECT_NEAR(win.endFrame.p99Ms, 0.555, 1e-9);
    EXPECT_NEAR(win.endFrame.maxMs, 0.666, 1e-9);
    EXPECT_NEAR(win.layerPerFrame.meanMs, 0.0123, 1e-9);
    EXPECT_NEAR(win.layerPerFrame.p99Ms, 0.0456, 1e-9);
    EXPECT_NEAR(win.layerPerFrame.maxMs, 0.0789, 1e-9);
    EXPECT_EQ(win.missedFrames, 4u);
    EXPECT_EQ(win.droppedSamples, 2u);
    EXPECT_EQ(win.lockMissesTotal, 17u);
    EXPECT_EQ(win.logLinesDroppedTotal, 5u);
    EXPECT_EQ(win.exceptionsTotal, 3u);
    EXPECT_EQ(s.unparsedLines, 0u);
}

TEST(LayerLogParser, UT16_WindowLineWithLargeCounts)
{
    Window w;
    w.lockMisses = 4000000000ULL * 3ULL;  // running totals are 64-bit
    w.logLines = 5000000000ULL;
    w.exceptions = 4294967296ULL;
    const LayerSession s = lastSessionOf(startLine(0.0) + windowLine(1.0, w));
    ASSERT_EQ(s.windows.size(), 1u);
    EXPECT_EQ(s.windows[0].lockMissesTotal, 12000000000ULL);
    EXPECT_EQ(s.windows[0].logLinesDroppedTotal, 5000000000ULL);
    EXPECT_EQ(s.windows[0].exceptionsTotal, 4294967296ULL);
}

TEST(LayerLogParser, UT16_ExceptionOtherInstanceAndDestroyedLines)
{
    const LayerSession s = lastSessionOf(startLine(0.0) + hooksLine(0.0) + exceptionLine(1.5, "xrEndFrame") +
                                         exceptionLine(1.75, "xrDestroyInstance") + otherInstanceLine(2.0) + otherInstanceLine(2.5) +
                                         destroyedLine(3.25, true));
    ASSERT_EQ(s.exceptionLines.size(), 2u);
    EXPECT_EQ(s.exceptionLines[0].entryPoint, "xrEndFrame");
    EXPECT_DOUBLE_EQ(s.exceptionLines[0].timeS, 1.5);
    EXPECT_EQ(s.exceptionLines[1].entryPoint, "xrDestroyInstance");
    EXPECT_EQ(s.otherInstances, 2u);
    EXPECT_TRUE(s.instanceDestroyedSeen);
    EXPECT_TRUE(s.instanceDestroyedOk);
    EXPECT_DOUBLE_EQ(s.instanceDestroyedTimeS, 3.25);
    EXPECT_DOUBLE_EQ(s.lastTimeS, 3.25);
    EXPECT_EQ(s.unparsedLines, 0u);
}

TEST(LayerLogParser, UT16_DestroyedWithRuntimeErrorIsNotOk)
{
    const LayerSession s = lastSessionOf(startLine(0.0) + destroyedLine(2.0, false));
    EXPECT_TRUE(s.instanceDestroyedSeen);
    EXPECT_FALSE(s.instanceDestroyedOk);
    EXPECT_EQ(s.unparsedLines, 0u);
}

TEST(LayerLogParser, UT16_LastTimeIsTheLastStampedLine)
{
    const LayerSession s = lastSessionOf(healthyRun(3));
    EXPECT_DOUBLE_EQ(s.lastTimeS, 3.5);
    EXPECT_EQ(s.windows.size(), 3u);
}

TEST(LayerLogParser, UT16_TimeStampsWiderThanTheFieldAreRead)
{
    // "[%10.3f]" fills ten characters up to 99999.999 s and grows after that.
    const LayerSession s = lastSessionOf(startLine(0.0) + windowLine(123456.789, Window{}) + windowLine(1234567.891, Window{}));
    ASSERT_EQ(s.windows.size(), 2u);
    EXPECT_DOUBLE_EQ(s.windows[0].timeS, 123456.789);
    EXPECT_DOUBLE_EQ(s.windows[1].timeS, 1234567.891);
    EXPECT_EQ(s.unparsedLines, 0u);
}

TEST(LayerLogParser, UT16_UnknownLinesAreCountedNotThrown)
{
    const std::string log = startLine(0.0) + stamped(0.5, "Something the parser has never seen") + "no time stamp at all\n" +
                            stamped(0.6, "frames 90 in") +  // a window line cut short
                            "[not a time] text\n" + windowLine(1.0, Window{});
    LayerLogReport report;
    EXPECT_NO_THROW(report = parse(log));
    ASSERT_NE(report.lastSession(), nullptr);
    EXPECT_EQ(report.lastSession()->unparsedLines, 4u);
    EXPECT_EQ(report.unparsedLines, 4u);
    EXPECT_EQ(report.lastSession()->windows.size(), 1u) << "a cut-short window line was taken as a window";
}

TEST(LayerLogParser, UT16_BinaryGarbageDoesNotThrow)
{
    std::string garbage;
    for (int i = 0; i < 4096; ++i) garbage.push_back(static_cast<char>((i * 7919) & 0xff));
    LayerLogReport report;
    EXPECT_NO_THROW(report = parse(garbage));
    EXPECT_NO_THROW(report = parse(startLine(0.0) + garbage + "\n" + windowLine(1.0, Window{})));
}

TEST(LayerLogParser, UT16_TotalLinesCountsNonEmptyLines)
{
    const std::string log = startLine(0.0) + "\n\n" + hooksLine(0.0) + "\n" + windowLine(1.0, Window{});
    const LayerLogReport report = parse(log);
    EXPECT_EQ(report.totalLines, 3u);
    EXPECT_EQ(report.unparsedLines, 0u);
}

TEST(LayerLogParser, UT16_EmptyLogHasNoSession)
{
    const LayerLogReport report = parse("");
    EXPECT_TRUE(report.fileRead);
    EXPECT_TRUE(report.sessions.empty());
    EXPECT_EQ(report.lastSession(), nullptr);
    EXPECT_EQ(report.totalLines, 0u);
}

TEST(LayerLogParser, UT16_EachStartLineBeginsASession)
{
    Window first;
    first.frames = 11;
    Window second;
    second.frames = 22;
    const std::string log = startLine(0.0, "XR_APILAYER_SIMRACINGXR_framehook", "First") + windowLine(1.0, first) + destroyedLine(1.5) +
                            startLine(0.0, "XR_APILAYER_SIMRACINGXR_framehook", "Second") + windowLine(1.0, second) + windowLine(2.0, second);
    const LayerLogReport report = parse(log);
    ASSERT_EQ(report.sessions.size(), 2u);
    EXPECT_EQ(report.sessions[0].applicationName, "First");
    ASSERT_EQ(report.sessions[0].windows.size(), 1u);
    EXPECT_EQ(report.sessions[0].windows[0].frames, 11u);
    EXPECT_TRUE(report.sessions[0].instanceDestroyedSeen);

    ASSERT_NE(report.lastSession(), nullptr);
    EXPECT_EQ(report.lastSession(), &report.sessions.back());
    EXPECT_EQ(report.lastSession()->applicationName, "Second");
    EXPECT_EQ(report.lastSession()->windows.size(), 2u);
    EXPECT_FALSE(report.lastSession()->instanceDestroyedSeen);
}

TEST(LayerLogParser, UT16_LinesBeforeTheFirstStartLineGoInASessionWithoutStart)
{
    const std::string log = windowLine(1.0, Window{}) + startLine(2.0) + windowLine(3.0, Window{});
    const LayerLogReport report = parse(log);
    ASSERT_EQ(report.sessions.size(), 2u);
    EXPECT_FALSE(report.sessions[0].startSeen);
    EXPECT_EQ(report.sessions[0].windows.size(), 1u);
    EXPECT_TRUE(report.sessions[1].startSeen);
    EXPECT_EQ(report.sessions[1].windows.size(), 1u);
}

TEST(LayerLogParser, UT16_UnparsedCountedPerSessionAndInTotal)
{
    const std::string log = startLine(0.0) + stamped(0.1, "odd one") + startLine(0.0) + stamped(0.1, "odd two") + stamped(0.2, "odd three");
    const LayerLogReport report = parse(log);
    ASSERT_EQ(report.sessions.size(), 2u);
    EXPECT_EQ(report.sessions[0].unparsedLines, 1u);
    EXPECT_EQ(report.sessions[1].unparsedLines, 2u);
    EXPECT_EQ(report.unparsedLines, 3u);
}

namespace
{
class LayerLogFileTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        static std::atomic<int> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir_ = fs::temp_directory_path() / ("srxr_ut16_" + std::to_string(stamp) + "_" + std::to_string(counter++));
        fs::create_directories(dir_);
    }
    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(dir_, ec);
    }
    fs::path dir_;
};
}  // namespace

TEST_F(LayerLogFileTest, UT16_ParseFileReadsTheLayerLog)
{
    const fs::path file = dir_ / "SimRacingXR_Layer.log";
    {
        std::ofstream out(file, std::ios::binary);
        out << healthyRun(4);
    }
    const LayerLogReport report = srxr::diagnostics::parseLayerLogFile(file);
    EXPECT_TRUE(report.fileRead);
    ASSERT_NE(report.lastSession(), nullptr);
    EXPECT_EQ(report.lastSession()->windows.size(), 4u);
    EXPECT_TRUE(report.lastSession()->instanceDestroyedOk);
}

TEST_F(LayerLogFileTest, UT16_ParseMissingFileIsNotRead)
{
    LayerLogReport report;
    EXPECT_NO_THROW(report = srxr::diagnostics::parseLayerLogFile(dir_ / "missing.log"));
    EXPECT_FALSE(report.fileRead);
    EXPECT_TRUE(report.sessions.empty());
}

// ================================================================ evaluateRunHealth

TEST(RunHealthEvaluate, UT16_HealthyRunPasses)
{
    const RunHealth h = evaluate(healthyRun(10), planInput());
    EXPECT_EQ(h.result, Verdict::Pass);
    EXPECT_TRUE(h.failReasons.empty());
    EXPECT_TRUE(h.layerLoaded);
    EXPECT_EQ(h.state, "passthrough");
    ASSERT_TRUE(h.durationS.has_value());
    EXPECT_DOUBLE_EQ(*h.durationS, 10.5);
    ASSERT_TRUE(h.errors.has_value());
    EXPECT_EQ(*h.errors, 0u);
    ASSERT_TRUE(h.cleanShutdown.has_value());
    EXPECT_TRUE(*h.cleanShutdown);
    ASSERT_TRUE(h.hookCpuMsP99.has_value());
    EXPECT_NEAR(*h.hookCpuMsP99, 0.0456, 1e-9);
    EXPECT_EQ(h.hookCpuVerdict, Verdict::Pass);
    EXPECT_EQ(h.input.commit, "3698513");
    EXPECT_EQ(h.input.varjoBase, "4.10");
}

TEST(RunHealthEvaluate, UT16_IndicatorsWithoutASourceAreNotApplicable)
{
    const RunHealth h = evaluate(healthyRun(10));
    EXPECT_FALSE(h.passthroughFallbacks.has_value());
    EXPECT_FALSE(h.crash.has_value());
    EXPECT_FALSE(h.maskGpuMsP99.has_value());
    EXPECT_EQ(h.maskGpuVerdict, Verdict::NotApplicable);
    EXPECT_FALSE(h.cpuPrivateGrowthMbPerH.has_value());
    EXPECT_FALSE(h.gpuDedicatedGrowthMb.has_value());
    EXPECT_FALSE(h.csvRows.has_value());
    EXPECT_FALSE(h.openxrValidationErrors.has_value());
}

TEST(RunHealthEvaluate, UT16_WindowsBeforeTheWarmupAreSkipped)
{
    // Windows at 1 s .. 10 s, warm-up 5 s: 5 s .. 10 s count (only earlier ones are skipped).
    Window slowStart;
    slowStart.layerP99 = 0.9;  // over budget, but inside the warm-up
    slowStart.missed = 50;
    std::string log = startLine(0.0) + hooksLine(0.0);
    for (int s = 1; s <= 4; ++s) log += windowLine(s, slowStart);
    Window steady;
    steady.layerP99 = 0.05;
    steady.missed = 1;
    for (int s = 5; s <= 10; ++s) log += windowLine(s, steady);
    log += destroyedLine(10.5);

    RunHealthInput in;
    in.warmupS = 5.0;
    const RunHealth h = evaluate(log, in);
    EXPECT_EQ(h.windowsAfterWarmup, 6u);
    ASSERT_TRUE(h.hookCpuMsP99.has_value());
    EXPECT_NEAR(*h.hookCpuMsP99, 0.05, 1e-9);
    ASSERT_TRUE(h.missedFrames.has_value());
    EXPECT_EQ(*h.missedFrames, 6u);
    EXPECT_EQ(h.result, Verdict::Pass);
}

TEST(RunHealthEvaluate, UT16_HookP99IsTheHighestWindowP99AfterWarmup)
{
    std::string log = startLine(0.0) + hooksLine(0.0);
    const double p99s[] = {0.02, 0.11, 0.07, 0.03};
    for (int i = 0; i < 4; ++i) {
        Window w;
        w.layerP99 = p99s[i];
        w.layerMax = 0.2;
        log += windowLine(6.0 + i, w);
    }
    const RunHealth h = evaluate(log);
    ASSERT_TRUE(h.hookCpuMsP99.has_value());
    EXPECT_NEAR(*h.hookCpuMsP99, 0.11, 1e-9);
    EXPECT_EQ(h.hookCpuVerdict, Verdict::Pass);
}

TEST(RunHealthEvaluate, UT16_HookP99OverBudgetFails)
{
    Window w;
    w.layerP99 = 0.45;
    const RunHealth h = evaluate(healthyRun(10, w));
    EXPECT_EQ(h.hookCpuVerdict, Verdict::Fail);
    EXPECT_EQ(h.result, Verdict::Fail);
    EXPECT_FALSE(h.failReasons.empty());
}

TEST(RunHealthEvaluate, UT16_HookBudgetIsAnInput)
{
    Window w;
    w.layerP99 = 0.25;
    RunHealthInput tight;
    tight.hookBudgetMs = 0.20;
    EXPECT_EQ(evaluate(healthyRun(10, w), tight).hookCpuVerdict, Verdict::Fail);
    RunHealthInput loose;
    loose.hookBudgetMs = 0.30;
    EXPECT_EQ(evaluate(healthyRun(10, w), loose).hookCpuVerdict, Verdict::Pass);
}

TEST(RunHealthEvaluate, UT16_MissedFramesWithoutBaselineAreNotApplicable)
{
    Window w;
    w.missed = 2;
    const RunHealth h = evaluate(healthyRun(10, w));  // warm-up 5 s: windows 5..10
    ASSERT_TRUE(h.missedFrames.has_value());
    EXPECT_EQ(*h.missedFrames, 12u);
    EXPECT_EQ(h.missedFramesVerdict, Verdict::NotApplicable);
    EXPECT_EQ(h.result, Verdict::Pass) << "an n/a verdict failed the run";
}

TEST(RunHealthEvaluate, UT16_MissedFramesAgainstBaseline)
{
    Window w;
    w.missed = 1;  // 6 after the warm-up
    RunHealthInput in;
    in.baselineMissedFrames = 6;  // plan example: missed_frames=3 baseline=3 PASS
    RunHealth h = evaluate(healthyRun(10, w), in);
    EXPECT_EQ(h.missedFramesVerdict, Verdict::Pass);
    EXPECT_EQ(h.result, Verdict::Pass);

    in.baselineMissedFrames = 9;
    EXPECT_EQ(evaluate(healthyRun(10, w), in).missedFramesVerdict, Verdict::Pass);

    in.baselineMissedFrames = 5;
    h = evaluate(healthyRun(10, w), in);
    EXPECT_EQ(h.missedFramesVerdict, Verdict::Fail);
    EXPECT_EQ(h.result, Verdict::Fail);
    EXPECT_FALSE(h.failReasons.empty());
}

TEST(RunHealthEvaluate, UT16_ErrorsAreTheLargerOfExceptionLinesAndRunningTotal)
{
    // One line (the first at xrEndFrame), and the summary's running total says 3.
    Window w1;
    w1.exceptions = 1;
    Window w3;
    w3.exceptions = 3;
    std::string log = startLine(0.0) + hooksLine(0.0) + windowLine(6.0, w1) + exceptionLine(6.5, "xrEndFrame") + windowLine(7.0, w3) +
                      destroyedLine(7.5);
    RunHealth h = evaluate(log);
    ASSERT_TRUE(h.errors.has_value());
    EXPECT_EQ(*h.errors, 3u);

    // Two lines, but the summary lines never got the count (no window after them).
    log = startLine(0.0) + hooksLine(0.0) + windowLine(6.0, Window{}) + exceptionLine(6.2, "xrEndFrame") +
          exceptionLine(6.3, "xrDestroyInstance") + destroyedLine(6.5);
    h = evaluate(log);
    ASSERT_TRUE(h.errors.has_value());
    EXPECT_EQ(*h.errors, 2u);
}

TEST(RunHealthEvaluate, UT16_ErrorsFailTheRun)
{
    // Plan: errors is one of the "nothing broke" indicators; errors=0 is its pass.
    Window w;
    w.exceptions = 1;
    const std::string log = startLine(0.0) + hooksLine(0.0) + exceptionLine(5.5, "xrEndFrame") + windowLine(6.0, w) + destroyedLine(6.5);
    const RunHealth h = evaluate(log);
    ASSERT_TRUE(h.errors.has_value());
    EXPECT_EQ(*h.errors, 1u);
    EXPECT_EQ(h.result, Verdict::Fail);
    EXPECT_FALSE(h.failReasons.empty());
}

TEST(RunHealthEvaluate, UT16_DestroyWithRuntimeErrorIsNotACleanShutdown)
{
    std::string log = startLine(0.0) + hooksLine(0.0) + windowLine(6.0, Window{}) + destroyedLine(6.5, false);
    const RunHealth h = evaluate(log);
    ASSERT_TRUE(h.cleanShutdown.has_value());
    EXPECT_FALSE(*h.cleanShutdown);
    EXPECT_EQ(h.result, Verdict::Fail);
}

TEST(RunHealthEvaluate, UT16_NoDestroyLineIsNotACleanShutdown)
{
    std::string log = startLine(0.0) + hooksLine(0.0) + windowLine(6.0, Window{});
    const RunHealth h = evaluate(log);
    ASSERT_TRUE(h.cleanShutdown.has_value());
    EXPECT_FALSE(*h.cleanShutdown);
    EXPECT_EQ(h.result, Verdict::Fail);
}

TEST(RunHealthEvaluate, UT16_LayerNotLoadedFails)
{
    const RunHealth none = srxr::diagnostics::evaluateRunHealth(LayerSession{}, RunHealthInput{});
    EXPECT_FALSE(none.layerLoaded);
    EXPECT_EQ(none.state, "off");
    EXPECT_EQ(none.result, Verdict::Fail);
    EXPECT_FALSE(none.failReasons.empty());

    // Windows but no start line: the layer's start was never seen.
    const RunHealth noStart = evaluate(windowLine(6.0, Window{}) + windowLine(7.0, Window{}));
    EXPECT_FALSE(noStart.layerLoaded);
    EXPECT_EQ(noStart.state, "off");
    EXPECT_EQ(noStart.result, Verdict::Fail);
}

TEST(RunHealthEvaluate, UT16_LoadedWithoutEndFrameHookIsStateLoaded)
{
    std::string log = startLine(0.0) + hooksLine(0.0, true, false, true) + destroyedLine(8.0);
    const RunHealth h = evaluate(log);
    EXPECT_TRUE(h.layerLoaded);
    EXPECT_EQ(h.state, "loaded");
    EXPECT_EQ(h.result, Verdict::Fail) << "passed with no window after the warm-up";
}

TEST(RunHealthEvaluate, UT16_HookedWithoutWindowsIsStateLoaded)
{
    const RunHealth h = evaluate(startLine(0.0) + hooksLine(0.0) + destroyedLine(8.0));
    EXPECT_TRUE(h.layerLoaded);
    EXPECT_EQ(h.state, "loaded");
    EXPECT_EQ(h.windowsAfterWarmup, 0u);
    EXPECT_EQ(h.result, Verdict::Fail);
}

TEST(RunHealthEvaluate, UT16_NoWindowAfterWarmupFails)
{
    std::string log = startLine(0.0) + hooksLine(0.0);
    for (int s = 1; s <= 4; ++s) log += windowLine(s, Window{});
    log += destroyedLine(4.5);
    RunHealthInput in;
    in.warmupS = 5.0;
    const RunHealth h = evaluate(log, in);
    EXPECT_EQ(h.state, "passthrough");
    EXPECT_EQ(h.windowsAfterWarmup, 0u);
    EXPECT_EQ(h.result, Verdict::Fail);
    EXPECT_FALSE(h.failReasons.empty());
}

TEST(RunHealthEvaluate, UT16_WarmupIsAnInput)
{
    RunHealthInput in;
    in.warmupS = 0.0;
    EXPECT_EQ(evaluate(healthyRun(10), in).windowsAfterWarmup, 10u);
    in.warmupS = 8.5;
    EXPECT_EQ(evaluate(healthyRun(10), in).windowsAfterWarmup, 2u);
}

// ================================================================ formatRunHealth

TEST(RunHealthFormat, UT16_BlockHasThePlanLinesInOrder)
{
    const std::string block = srxr::diagnostics::formatRunHealth(evaluate(healthyRun(10), planInput()));
    ASSERT_FALSE(block.empty());
    EXPECT_EQ(block.back(), '\n');
    EXPECT_EQ(block.find("\n\n"), std::string::npos) << "empty line inside the block";
    EXPECT_EQ(block.find('\r'), std::string::npos);
    const std::vector<std::string> lines = splitLines(block);
    ASSERT_EQ(lines.size(), kBlockFirstKeys.size()) << block;
    EXPECT_EQ(lines[0], "=== SimRacingXR run health ===");
    for (size_t i = 1; i < lines.size(); ++i) EXPECT_EQ(firstKey(lines[i]), kBlockFirstKeys[i]) << "line " << i << ": " << lines[i];
}

TEST(RunHealthFormat, UT16_BlockValuesForAHealthyBenchRun)
{
    Window w;
    w.missed = 1;
    RunHealthInput in = planInput();
    in.baselineMissedFrames = 6;
    const std::string block = srxr::diagnostics::formatRunHealth(evaluate(healthyRun(10, w), in));
    const std::vector<std::string> lines = splitLines(block);
    ASSERT_EQ(lines.size(), 13u) << block;

    EXPECT_EQ(lines[1], "commit=3698513 branch=varjo-xr4-integration-dev/example date=2026-12-17T08:30:00Z");

    auto kv = keyValues(lines[2]);
    EXPECT_EQ(kv["target"], "bench");
    EXPECT_EQ(kv["varjo_base"], "4.10");
    EXPECT_NEAR(number(kv["duration_s"]), 10.5, 0.51);  // whole seconds in the plan's example
    EXPECT_NEAR(number(kv["warmup_s"]), 5.0, 1e-9);

    kv = keyValues(lines[3]);
    EXPECT_EQ(kv["layer_loaded"], "yes");
    EXPECT_EQ(kv["state"], "passthrough");

    kv = keyValues(lines[4]);
    EXPECT_EQ(kv["errors"], "0");
    EXPECT_EQ(kv["passthrough_fallbacks"], "n/a");
    EXPECT_EQ(kv["crash"], "n/a");
    EXPECT_EQ(kv["clean_shutdown"], "yes");

    kv = keyValues(lines[5]);
    EXPECT_NEAR(number(kv["hook_cpu_ms_p99"]), 0.0456, 0.005);
    EXPECT_NEAR(number(kv["budget"]), 0.30, 1e-9);
    EXPECT_EQ(lastWord(lines[5]), "PASS");

    kv = keyValues(lines[6]);
    EXPECT_EQ(kv["mask_gpu_ms_p99"], "n/a");
    EXPECT_NEAR(number(kv["budget"]), 0.50, 1e-9);
    EXPECT_EQ(lastWord(lines[6]), "n/a");

    kv = keyValues(lines[7]);
    EXPECT_EQ(kv["missed_frames"], "6");
    EXPECT_EQ(kv["baseline"], "6");
    EXPECT_EQ(lastWord(lines[7]), "PASS");

    kv = keyValues(lines[8]);
    EXPECT_EQ(kv["cpu_private_growth_mb_per_h"], "n/a");
    EXPECT_NEAR(number(kv["budget"]), 2.0, 1e-9);
    EXPECT_EQ(lastWord(lines[8]), "n/a");

    kv = keyValues(lines[9]);
    EXPECT_EQ(kv["gpu_dedicated_growth_mb"], "n/a");
    EXPECT_NEAR(number(kv["budget"]), 0.0, 1e-9);
    EXPECT_EQ(lastWord(lines[9]), "n/a");

    kv = keyValues(lines[10]);
    EXPECT_EQ(kv["csv_rows"], "n/a");
    EXPECT_EQ(lastWord(lines[10]), "n/a");

    EXPECT_EQ(lines[11], "openxr_validation_errors=n/a");
    EXPECT_EQ(lines[12], "result=PASS");
}

TEST(RunHealthFormat, UT16_MissedFramesWithoutBaselinePrintsNotApplicable)
{
    const std::vector<std::string> lines = splitLines(srxr::diagnostics::formatRunHealth(evaluate(healthyRun(10))));
    ASSERT_EQ(lines.size(), 13u);
    auto kv = keyValues(lines[7]);
    EXPECT_EQ(kv["missed_frames"], "0");
    EXPECT_EQ(kv["baseline"], "n/a");
    EXPECT_EQ(lastWord(lines[7]), "n/a");
}

TEST(RunHealthFormat, UT16_FailingRunPrintsFailVerdicts)
{
    Window w;
    w.layerP99 = 0.45;
    const std::vector<std::string> lines = splitLines(srxr::diagnostics::formatRunHealth(evaluate(healthyRun(10, w))));
    ASSERT_EQ(lines.size(), 13u);
    EXPECT_EQ(lastWord(lines[5]), "FAIL");
    EXPECT_EQ(lines.back(), "result=FAIL");
}

TEST(RunHealthFormat, UT16_LayerNotLoadedPrintsNoAndNotApplicable)
{
    RunHealthInput in;  // every default: commit, branch, date unknown, target bench, varjo_base n/a
    const std::string block = srxr::diagnostics::formatRunHealth(srxr::diagnostics::evaluateRunHealth(LayerSession{}, in));
    const std::vector<std::string> lines = splitLines(block);
    ASSERT_EQ(lines.size(), 13u) << block;
    EXPECT_EQ(lines[1], "commit=unknown branch=unknown date=unknown");
    auto kv = keyValues(lines[2]);
    EXPECT_EQ(kv["target"], "bench");
    EXPECT_EQ(kv["varjo_base"], "n/a");
    EXPECT_EQ(kv["duration_s"], "n/a");
    kv = keyValues(lines[3]);
    EXPECT_EQ(kv["layer_loaded"], "no");
    EXPECT_EQ(kv["state"], "off");
    kv = keyValues(lines[5]);
    EXPECT_EQ(kv["hook_cpu_ms_p99"], "n/a");
    EXPECT_EQ(lines.back(), "result=FAIL");
}

TEST(RunHealthFormat, UT16_FailReasonsStayOutOfTheBlock)
{
    Window w;
    w.layerP99 = 0.45;
    const RunHealth h = evaluate(healthyRun(10, w));
    ASSERT_FALSE(h.failReasons.empty());
    const std::string block = srxr::diagnostics::formatRunHealth(h);
    for (const std::string& reason : h.failReasons)
        if (!reason.empty()) EXPECT_EQ(block.find(reason), std::string::npos) << reason;
}

// ================================================================ formatRunLog

TEST(RunLogFormat, UT16_RunLogOrderWithTheSummaryLast)
{
    const RunHealth h = evaluate(healthyRun(10), planInput());
    const std::string console = "bench line one\nbench line two\n";
    const std::string layerText = healthyRun(10);
    const std::vector<std::string> header = {"SimRacingXR run log", "commit=3698513"};
    const std::string log = srxr::diagnostics::formatRunLog(header, console, layerText, h);
    const std::string summary = srxr::diagnostics::formatRunHealth(h);

    const size_t h0 = log.find("SimRacingXR run log");
    const size_t h1 = log.find("commit=3698513");
    const size_t benchMark = log.find("--- Bench console ---");
    const size_t consoleAt = log.find("bench line one\nbench line two");
    const size_t layerMark = log.find("--- Layer log ---");
    const size_t layerAt = log.find(layerText);
    const size_t summaryAt = log.rfind(summary);
    ASSERT_NE(h0, std::string::npos);
    ASSERT_NE(benchMark, std::string::npos);
    ASSERT_NE(consoleAt, std::string::npos);
    ASSERT_NE(layerMark, std::string::npos);
    ASSERT_NE(layerAt, std::string::npos) << "the layer log is not in the run log whole";
    ASSERT_NE(summaryAt, std::string::npos);
    EXPECT_LT(h0, h1);
    EXPECT_LT(h1, benchMark);
    EXPECT_LT(benchMark, consoleAt);
    EXPECT_LT(consoleAt, layerMark);
    EXPECT_LT(layerMark, layerAt);
    EXPECT_LT(layerAt, summaryAt);
    EXPECT_EQ(summaryAt + summary.size(), log.size()) << "something follows the summary";
}

TEST(RunLogFormat, UT16_EmptyConsoleAndLayerLogPrintNone)
{
    const RunHealth h = srxr::diagnostics::evaluateRunHealth(LayerSession{}, RunHealthInput{});
    const std::string log = srxr::diagnostics::formatRunLog({"header"}, "", "", h);
    const size_t benchMark = log.find("--- Bench console ---");
    const size_t layerMark = log.find("--- Layer log ---");
    const size_t summaryAt = log.rfind("=== SimRacingXR run health ===");
    ASSERT_NE(benchMark, std::string::npos);
    ASSERT_NE(layerMark, std::string::npos);
    ASSERT_NE(summaryAt, std::string::npos);
    const size_t noneInConsole = log.find("(none)", benchMark);
    ASSERT_NE(noneInConsole, std::string::npos);
    EXPECT_LT(noneInConsole, layerMark) << "no (none) note for the empty console";
    const size_t noneInLayer = log.find("(none)", layerMark);
    ASSERT_NE(noneInLayer, std::string::npos);
    EXPECT_LT(noneInLayer, summaryAt) << "no (none) note for the empty layer log";
}

TEST(RunLogFormat, UT16_ConsoleWithoutFinalNewlineStillLeavesTheSummaryOnItsOwnLines)
{
    // The proof check looks for a line that is exactly "result=PASS".
    const RunHealth h = evaluate(healthyRun(10), planInput());
    const std::string log = srxr::diagnostics::formatRunLog({"header"}, "no newline at the end", "layer text without newline", h);
    const std::vector<std::string> lines = splitLines(log);
    ASSERT_FALSE(lines.empty());
    EXPECT_EQ(lines.back(), "result=PASS");
    bool headingOnItsOwnLine = false;
    for (const std::string& line : lines) headingOnItsOwnLine |= (line == "=== SimRacingXR run health ===");
    EXPECT_TRUE(headingOnItsOwnLine);
    bool benchMarkOnItsOwnLine = false, layerMarkOnItsOwnLine = false;
    for (const std::string& line : lines) {
        benchMarkOnItsOwnLine |= (line == "--- Bench console ---");
        layerMarkOnItsOwnLine |= (line == "--- Layer log ---");
    }
    EXPECT_TRUE(benchMarkOnItsOwnLine);
    EXPECT_TRUE(layerMarkOnItsOwnLine);
}

// ================================================================ end to end

TEST(RunHealthEndToEnd, UT16_SummaryValuesMatchTheLayerLogWindows)
{
    // UT-16's pass criterion: a health summary whose values match the samples. Until the
    // Sampler exists, the samples are the layer's summary windows.
    std::string log = startLine(0.001) + hooksLine(0.002);
    const double p99s[] = {0.031, 0.044, 0.029, 0.052, 0.040, 0.038, 0.047, 0.035, 0.041, 0.039};
    const unsigned missed[] = {9, 9, 9, 9, 1, 0, 2, 0, 0, 1};
    for (int i = 0; i < 10; ++i) {
        Window w;
        w.layerP99 = p99s[i];
        w.missed = missed[i];
        log += windowLine(1.0 + i, w);
    }
    log += destroyedLine(10.75);
    RunHealthInput in = planInput();
    in.warmupS = 5.0;  // windows at 5..10 s count: p99 max 0.047, missed 4
    in.baselineMissedFrames = 4;
    const RunHealth h = evaluate(log, in);
    ASSERT_TRUE(h.hookCpuMsP99.has_value());
    EXPECT_NEAR(*h.hookCpuMsP99, 0.047, 1e-9);
    ASSERT_TRUE(h.missedFrames.has_value());
    EXPECT_EQ(*h.missedFrames, 4u);
    EXPECT_EQ(h.windowsAfterWarmup, 6u);
    EXPECT_EQ(h.result, Verdict::Pass);

    const std::vector<std::string> lines = splitLines(srxr::diagnostics::formatRunHealth(h));
    ASSERT_EQ(lines.size(), 13u);
    EXPECT_NEAR(number(keyValues(lines[5])["hook_cpu_ms_p99"]), 0.047, 0.005);
    EXPECT_EQ(keyValues(lines[7])["missed_frames"], "4");
    EXPECT_EQ(lines.back(), "result=PASS");
}

TEST(RunHealthEndToEnd, UT16_SamplerCsvAndLoggerLines)
{
    GTEST_SKIP() << "UT-16 also needs the Sampler's CSV (fixed header and columns) and the Logger's lines; neither exists until build step 9";
}
