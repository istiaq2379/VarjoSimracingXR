#include "RunHealth.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace srxr::diagnostics
{
namespace
{
std::string fixed(double value, int decimals)
{
    char text[64];
    std::snprintf(text, sizeof(text), "%.*f", decimals, value);
    return text;
}

const char* verdictText(Verdict verdict)
{
    switch (verdict) {
    case Verdict::Pass:
        return "PASS";
    case Verdict::Fail:
        return "FAIL";
    case Verdict::NotApplicable:
        break;
    }
    return "n/a";
}

std::string orNa(const std::optional<double>& value, int decimals) { return value ? fixed(*value, decimals) : "n/a"; }
std::string orNa(const std::optional<uint64_t>& value) { return value ? std::to_string(*value) : "n/a"; }
std::string orNa(const std::optional<bool>& value) { return value ? (*value ? "yes" : "no") : "n/a"; }
std::string orNa(const std::string& value) { return value.empty() ? "n/a" : value; }

void appendText(std::string& out, const std::string& text, const char* emptyNote)
{
    if (text.empty()) {
        out += emptyNote;
        out += '\n';
        return;
    }
    out += text;
    if (out.back() != '\n') {
        out += '\n';
    }
}
}  // namespace

RunHealth evaluateRunHealth(const LayerSession& session, const RunHealthInput& input)
{
    RunHealth h;
    h.input = input;
    h.layerLoaded = session.startSeen;
    if (h.layerLoaded) {
        h.durationS = session.lastTimeS;
    }

    if (!h.layerLoaded) {
        h.state = "off";
    } else if (session.hooksLineSeen && session.endFrameHooked && !session.windows.empty()) {
        // Frames go through the layer, but there is no mask yet: pass-through.
        h.state = "passthrough";
    } else {
        h.state = "loaded";
    }

    // Each exception has its own line only the first time per entry point, and every
    // exception is in the summary line's running total. The larger of the two is the
    // count; adding them would count the first ones twice. The total is the layer
    // process's, so it may include exceptions from an earlier instance in the same
    // process: conservative.
    uint64_t errors = session.exceptionLines.size();
    if (!session.windows.empty()) {
        errors = (std::max)(errors, session.windows.back().exceptionsTotal);
    }
    h.errors = errors;
    if (h.layerLoaded) {
        h.cleanShutdown = session.instanceDestroyedSeen && session.instanceDestroyedOk;
    }

    double worstP99 = 0.0;
    uint64_t missed = 0;
    for (const LayerWindow& window : session.windows) {
        if (window.timeS < input.warmupS) {
            continue;
        }
        h.windowsAfterWarmup++;
        // The highest per-window p99, not the p99 over the whole run, which the log
        // can't give (it keeps per-window statistics only). It is conservative for
        // SR-07: with nearest-rank p99, at most 1% of each window's samples lie above
        // that window's p99, so at most 1% of all samples lie above the highest one,
        // and the run's p99 is never above it.
        worstP99 = (std::max)(worstP99, window.layerPerFrame.p99Ms);
        missed += window.missedFrames;
    }

    if (h.windowsAfterWarmup > 0) {
        h.hookCpuMsP99 = worstP99;
        h.hookCpuVerdict = worstP99 <= input.hookBudgetMs ? Verdict::Pass : Verdict::Fail;
        h.missedFrames = missed;
        if (input.baselineMissedFrames) {
            h.missedFramesVerdict = missed <= *input.baselineMissedFrames ? Verdict::Pass : Verdict::Fail;
        }
    }

    auto fail = [&h](const std::string& reason) { h.failReasons.push_back(reason); };
    if (!h.layerLoaded) {
        fail("layer not loaded: no layer start line in the log");
    } else if (h.windowsAfterWarmup == 0) {
        fail("no summary window after the " + fixed(input.warmupS, 1) + " s warm-up");
    }
    if (h.errors && *h.errors > 0) {
        fail("errors=" + std::to_string(*h.errors) + ": the layer caught exceptions");
    }
    if (h.crash && *h.crash) {
        fail("crash=yes");
    }
    if (h.layerLoaded && h.cleanShutdown && !*h.cleanShutdown) {
        fail(session.instanceDestroyedSeen ? "clean_shutdown=no: the runtime returned an error from xrDestroyInstance"
                                           : "clean_shutdown=no: no \"OpenXR instance destroyed\" line");
    }
    if (h.hookCpuVerdict == Verdict::Fail) {
        fail("hook_cpu_ms_p99 over the " + fixed(input.hookBudgetMs, 2) + " ms budget");
    }
    if (h.maskGpuVerdict == Verdict::Fail) {
        fail("mask_gpu_ms_p99 over budget");
    }
    if (h.missedFramesVerdict == Verdict::Fail) {
        fail("missed_frames above the baseline");
    }
    h.result = h.failReasons.empty() ? Verdict::Pass : Verdict::Fail;
    return h;
}

std::string formatRunHealth(const RunHealth& h)
{
    const RunHealthInput& in = h.input;
    const std::optional<double> duration = h.durationS ? std::optional<double>(std::round(*h.durationS)) : std::nullopt;
    std::string out;
    out += "=== SimRacingXR run health ===\n";
    out += "commit=" + orNa(in.commit) + " branch=" + orNa(in.branch) + " date=" + orNa(in.date) + "\n";
    out += "target=" + orNa(in.target) + " varjo_base=" + orNa(in.varjoBase) + " duration_s=" + orNa(duration, 0) +
           " warmup_s=" + fixed(in.warmupS, 0) + "\n";
    out += std::string("layer_loaded=") + (h.layerLoaded ? "yes" : "no") + " state=" + orNa(h.state) + "\n";
    out += "errors=" + orNa(h.errors) + " passthrough_fallbacks=" + orNa(h.passthroughFallbacks) + " crash=" + orNa(h.crash) +
           " clean_shutdown=" + orNa(h.cleanShutdown) + "\n";
    out += "hook_cpu_ms_p99=" + orNa(h.hookCpuMsP99, 4) + " budget=" + fixed(in.hookBudgetMs, 2) + " " + verdictText(h.hookCpuVerdict) + "\n";
    out += "mask_gpu_ms_p99=" + orNa(h.maskGpuMsP99, 4) + " budget=" + fixed(in.maskGpuBudgetMs, 2) + " " + verdictText(h.maskGpuVerdict) + "\n";
    out += "missed_frames=" + orNa(h.missedFrames) + " baseline=" + orNa(in.baselineMissedFrames) + " " + verdictText(h.missedFramesVerdict) + "\n";
    // Memory and CSV verdicts stay n/a: nothing measures them yet (MemorySampler, CsvWriter).
    out += "cpu_private_growth_mb_per_h=" + orNa(h.cpuPrivateGrowthMbPerH, 1) + " budget=" + fixed(in.cpuPrivateGrowthBudgetMbPerH, 0) + " n/a\n";
    out += "gpu_dedicated_growth_mb=" + orNa(h.gpuDedicatedGrowthMb, 0) + " budget=" + fixed(in.gpuDedicatedGrowthBudgetMb, 0) + " n/a\n";
    out += "csv_rows=" + orNa(h.csvRows) + " expected=n/a gaps=n/a n/a\n";
    out += "openxr_validation_errors=" + orNa(h.openxrValidationErrors) + "\n";
    out += std::string("result=") + (h.result == Verdict::Pass ? "PASS" : "FAIL") + "\n";
    return out;
}

std::string formatRunLog(const std::vector<std::string>& headerLines, const std::string& benchConsoleText, const std::string& layerLogText,
    const RunHealth& health)
{
    std::string out;
    for (const std::string& line : headerLines) {
        out += line;
        out += '\n';
    }
    out += "\n--- Bench console ---\n";
    appendText(out, benchConsoleText, "(none)");
    out += "\n--- Layer log ---\n";
    appendText(out, layerLogText, "(none)");
    out += '\n';
    out += formatRunHealth(health);
    return out;
}
}  // namespace srxr::diagnostics
