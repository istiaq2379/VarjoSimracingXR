#pragma once

// FrameHook: the OpenXR API layer core (IF-01). This skeleton sits between the
// game and the next layer or runtime, passes every call through unchanged, and
// times the game's xrWaitFrame and xrEndFrame calls. It hooks only
// xrGetInstanceProcAddr, xrWaitFrame, xrEndFrame and xrDestroyInstance; every
// other function goes straight to the next layer or the runtime.
//
// Written from the OpenXR loader specification ("API layer interaction"). No code
// from OpenXR-Layer-Template is copied. XR_NO_PROTOTYPES is defined for this code,
// so it can never call the loader directly: every downstream call goes through a
// function pointer from the next layer.
//
// Once per timing window (a second) the layer writes one line to its log:
//   frames <n> in <span> ms | wait ms mean <a> p99 <b> max <c> | end ms mean <a> p99 <b> max <c> |
//   layer ms per call p99 <a> max <b>, per frame mean <c> | missed <n> | dropped samples <n>, lock misses <n>, log lines <n>
// wait and end are the downstream xrWaitFrame and xrEndFrame; "layer" is this layer's
// own time, per hooked call and as a mean per frame (the SR-07 budget's unit).
// dropped samples: samples this window couldn't keep because a buffer was full.
// lock misses: hooked calls so far whose timing was skipped because the other hook
// held the timer; each such call loses all of its samples (wait or end, and own time).
// log lines: log lines lost so far because the log queue was full or busy.
//
// SR-11: the game's calls and results always pass through unchanged. If the
// layer's own setup fails (the log can't be opened, xrDestroyInstance can't be
// found downstream, or anything throws), it steps aside for that instance and
// hooks nothing, so every call goes straight to the next layer. A failure while
// a second instance is created leaves the first, timed instance as it was. On Windows the
// cause goes to the debugger output (OutputDebugString), since the log may be
// what failed. No exception ever leaves the layer into the loader or the game.

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "FrameHookSettings.h"
#include "FrameTimer.h"
#include "LayerLog.h"

namespace srxr
{
class FrameHookLayer
{
public:
    using ClockNs = int64_t (*)();  // monotonic nanoseconds

    // layerName must match the manifest. Allocates the timer and log queue here,
    // never on the per-frame path.
    FrameHookLayer(std::string layerName, FrameHookSettings settings, ClockNs clock);

    // The loader entry points, in the order the loader uses them.
    XrResult negotiate(const XrNegotiateLoaderInfo* loaderInfo, const char* layerName, XrNegotiateApiLayerRequest* request);
    XrResult createApiLayerInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layerInfo, XrInstance* instance);
    XrResult getInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function);

    // The hooked calls.
    XrResult waitFrame(XrSession session, const XrFrameWaitInfo* frameWaitInfo, XrFrameState* frameState);
    XrResult endFrame(XrSession session, const XrFrameEndInfo* frameEndInfo);
    XrResult destroyInstance(XrInstance instance);

    const LayerLog& log() const { return m_log; }
    // Timing samples skipped because the wait and end hooks ran at the same moment on two threads.
    uint64_t timerLockMisses() const { return m_timerLockMisses.load(std::memory_order_relaxed); }

private:
    bool startLog(const XrInstanceCreateInfo& info);  // false: setup failed, step aside
    void stepAside(const char* cause);
    void recordEndFrame(int64_t durationNs);
    void teardown(XrInstance instance, XrResult destroyResult);
    void recordHook(int64_t ownNs);

    const std::string m_layerName;
    const FrameHookSettings m_settings;
    const ClockNs m_clock;

    std::mutex m_setupMutex;  // instance create and destroy only; never taken per frame

    // The next layer's xrGetInstanceProcAddr for each instance created through this
    // layer, since each instance can have its own chain below this layer. Kept apart
    // from the per-frame path; xrGetInstanceProcAddr takes this lock briefly.
    void rememberChain(XrInstance instance, PFN_xrGetInstanceProcAddr next);
    void forgetChain(XrInstance instance);
    PFN_xrGetInstanceProcAddr nextChain(XrInstance instance);
    std::mutex m_chainMutex;
    std::vector<std::pair<XrInstance, PFN_xrGetInstanceProcAddr>> m_chains;
    PFN_xrGetInstanceProcAddr m_latestNextGetInstanceProcAddr = nullptr;

    // The instance this layer times: set when it is created through this layer,
    // cleared when it is destroyed.
    std::atomic<XrInstance> m_instance{XR_NULL_HANDLE};
    std::atomic<PFN_xrWaitFrame> m_nextWaitFrame{nullptr};
    std::atomic<PFN_xrEndFrame> m_nextEndFrame{nullptr};
    std::atomic<PFN_xrDestroyInstance> m_nextDestroyInstance{nullptr};

    std::mutex m_timerMutex;  // per frame only with try_lock: a busy lock skips the sample
    FrameTimer m_timer;
    std::atomic<uint64_t> m_timerLockMisses{0};

    LayerLog m_log;
};

// The process-wide layer behind the exported entry points. Created on first use
// with the bootstrap settings and never destroyed, so nothing runs at DLL unload.
FrameHookLayer& activeLayer();

// Tests only: route the entry points to another layer; nullptr goes back to the
// process-wide one. Not thread-safe.
void setActiveLayerForTesting(FrameHookLayer* layer);

// The body of the exported xrNegotiateLoaderApiLayerInterface. Catches everything,
// so no exception crosses into the loader.
XrResult negotiateLoaderApiLayerInterface(const XrNegotiateLoaderInfo* loaderInfo, const char* layerName, XrNegotiateApiLayerRequest* request);
}  // namespace srxr
