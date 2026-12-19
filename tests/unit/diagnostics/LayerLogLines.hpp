// Layer log lines for the diagnostics tests, in the exact formats the layer writes.
//
// The format strings are copied from src/varjo/FrameHook (FrameHookLayer.cpp, as of
// f20051e) and the "[%10.3f] " prefix from LayerLog.cpp. They are the contract
// between the layer and RunHealth's parser: when the layer changes a line, this file
// changes with it, and the parser tests show whether RunHealth kept up.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace srxr_test
{
// "[%10.3f] <text>\n", as LayerLog.cpp writes every line.
inline std::string stamped(double seconds, const std::string& text)
{
    char prefix[64];
    std::snprintf(prefix, sizeof(prefix), "[%10.3f] ", seconds);
    return prefix + text + "\n";
}

inline std::string startLine(double t, const std::string& layer = "XR_APILAYER_SIMRACINGXR_framehook", const std::string& app = "SimRacingXR",
    const std::string& engine = "", unsigned major = 1, unsigned minor = 0)
{
    char text[512];
    std::snprintf(text, sizeof(text), "SimRacingXR layer %s in \"%s\" (engine \"%s\"), OpenXR %u.%u requested", layer.c_str(), app.c_str(),
        engine.c_str(), major, minor);
    return stamped(t, text);
}

inline const char* hookState(bool on) { return on ? "on" : "off (not found downstream)"; }

inline std::string hooksLine(double t, bool wait = true, bool end = true, bool destroy = true)
{
    char text[512];
    std::snprintf(text, sizeof(text), "Hooks: xrWaitFrame %s, xrEndFrame %s, xrDestroyInstance %s; every other call passes straight through",
        hookState(wait), hookState(end), hookState(destroy));
    return stamped(t, text);
}

struct Window {
    unsigned frames = 90;
    double spanMs = 988.9;
    double waitMean = 10.123, waitP99 = 11.0, waitMax = 12.5;
    double endMean = 0.5, endP99 = 0.9, endMax = 1.2;
    double layerMean = 0.0123, layerP99 = 0.0456, layerMax = 0.0789;
    unsigned missed = 0;
    unsigned dropped = 0;
    unsigned long long lockMisses = 0, logLines = 0, exceptions = 0;
};

inline std::string windowLine(double t, const Window& w)
{
    char text[1024];
    std::snprintf(text, sizeof(text),
        "frames %u in %.1f ms | wait ms mean %.3f p99 %.3f max %.3f | end ms mean %.3f p99 %.3f max %.3f | "
        "layer ms per frame mean %.4f p99 %.4f max %.4f | missed %u | dropped %u, lock misses %llu, log lines %llu, exceptions %llu",
        w.frames, w.spanMs, w.waitMean, w.waitP99, w.waitMax, w.endMean, w.endP99, w.endMax, w.layerMean, w.layerP99, w.layerMax, w.missed,
        w.dropped, w.lockMisses, w.logLines, w.exceptions);
    return stamped(t, text);
}

inline std::string exceptionLine(double t, const std::string& entryPoint)
{
    return stamped(t, "Caught an exception in " + entryPoint + "; the downstream result stands, later ones are counted in the summary line");
}

inline std::string otherInstanceLine(double t)
{
    return stamped(t, "Another OpenXR instance was created; it is passed through without timing");
}

inline std::string destroyedLine(double t, bool ok = true)
{
    return stamped(t, std::string("OpenXR instance destroyed (") + (ok ? "ok" : "the runtime returned an error") + "); layer idle");
}

// A whole healthy bench run: start, hooks, one window a second from 1 s to `seconds`,
// then a clean destroy. Every window uses `w`.
inline std::string healthyRun(int seconds = 10, const Window& w = {})
{
    std::string log = startLine(0.001) + hooksLine(0.002);
    for (int s = 1; s <= seconds; ++s) log += windowLine(static_cast<double>(s), w);
    log += destroyedLine(seconds + 0.5);
    return log;
}
}  // namespace srxr_test
