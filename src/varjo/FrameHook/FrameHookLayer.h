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
//   layer ms per frame mean <a> p99 <b> max <c> | missed <n> | dropped <n>, lock misses <n>, log lines <n>, exceptions <n>
// wait and end are the downstream xrWaitFrame and xrEndFrame. "layer" is this layer's
// own time per frame: each xrEndFrame call's time plus that of the latest xrWaitFrame
// call before it, downstream time excluded. Its p99 is the statistic of the SR-07 CPU
// budget (hook time per frame). A frame whose xrWaitFrame missed the timer lock
// counts only its xrEndFrame time.
// dropped: samples this window couldn't keep because a buffer was full.
// lock misses: hooked calls so far whose timing was skipped because the other hook
// held the timer; each such call loses all of its samples (wait or end, and own time).
// log lines: log lines lost so far because the log queue was full or busy.
// exceptions: exceptions the layer caught so far. The first in each entry point is
// also reported once, with the entry point's name: in the log, and for the entry
// points off the frame path also in the debugger output (never from xrWaitFrame or
// xrEndFrame, where OutputDebugString could stall the frame).
//
// Recenter (SR-01, SR-04): for the instance it times, the layer also runs a RecenterWatcher
// thread that counts and logs the launcher's recenter requests (changes of the file
// recenter.request; the layer reads no keyboard). It only counts: there is no mask to move
// until M3, which reads recenterRequests. The thread starts once the log runs and is joined
// before the log stops. If it can't start, only recenter is lost. Nothing is added to the
// per-frame calls.
//
// Mask switches (SR-01): a MaskSwitchWatcher runs the same way beside it. It reads the
// launcher's mask-switches.cfg when the instance is created and again when it changes, and
// publishes the switches for maskSwitches(). They are only logged today: there is no mask to
// switch until M3 and M4. If it can't be set up, only later changes, or at worst all the
// switches, are lost (every mask then counts as on); the game and recenter go on.
//
// The DLL stays loaded until the process ends once a watcher thread is about to start: it
// is pinned first (ModulePin.h), so it can't be unloaded under a running thread when the
// xrDestroyInstance hook that joins the threads never runs. If it can't be pinned, neither thread
// starts: recenter is off, and the mask switches are read only when the instance is created.
//
// SR-11: the game's calls and results always pass through unchanged. If the
// layer's own setup fails (the log can't be opened, xrDestroyInstance can't be
// found downstream, or anything throws), it steps aside for that instance and
// hooks nothing, so every call goes straight to the next layer. A failure while
// a second instance is created leaves the first, timed instance as it was. On Windows the
// cause goes to the debugger output (OutputDebugString; DebugView shows it), since
// the log may be what failed. No exception ever leaves the layer into the loader or
// the game: each is caught, counted and reported, and the downstream result stands.

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "FrameHookSettings.h"
#include "FrameTimer.h"
#include "LayerLog.h"
#include "MaskSwitchWatcher.h"
#include "MaskSwitches.h"
#include "RecenterWatcher.h"

namespace srxr
{
class FrameHookLayer
{
public:
    using ClockNs = int64_t (*)();  // monotonic nanoseconds

    // layerName must match the manifest. Allocates the timer and log queue here,
    // never on the per-frame path.
    FrameHookLayer(std::string layerName, FrameHookSettings settings, ClockNs clock);
    ~FrameHookLayer();

    // The loader entry points, in the order the loader uses them.
    XrResult negotiate(const XrNegotiateLoaderInfo* loaderInfo, const char* layerName, XrNegotiateApiLayerRequest* request);
    XrResult createApiLayerInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layerInfo, XrInstance* instance);
    XrResult getInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function);

    // The hooked calls.
    XrResult waitFrame(XrSession session, const XrFrameWaitInfo* frameWaitInfo, XrFrameState* frameState);
    XrResult endFrame(XrSession session, const XrFrameEndInfo* frameEndInfo);
    XrResult destroyInstance(XrInstance instance);

    // The entry points, for counting and reporting caught exceptions.
    enum class EntryPoint : uint32_t { Negotiate, CreateApiLayerInstance, GetInstanceProcAddr, WaitFrame, EndFrame, DestroyInstance };
    // Counts a caught exception; the first in each entry point is reported once. Never throws.
    void noteCaughtException(EntryPoint where) noexcept;
    uint64_t caughtExceptions() const { return m_caughtExceptions.load(std::memory_order_relaxed); }

    const LayerLog& log() const { return m_log; }
    // Timing samples skipped because the wait and end hooks ran at the same moment on two threads.
    uint64_t timerLockMisses() const { return m_timerLockMisses.load(std::memory_order_relaxed); }

    // Recenter requests counted so far, over all instances this layer timed. Lock-free.
    uint32_t recenterRequests() const noexcept { return m_recenterRequests.load(std::memory_order_acquire); }
    // One check of the request file now, a request's line to the log. The watcher thread does
    // this every recenterPollMs; with FrameHookSettings::recenterThread false tests call this
    // instead. Does nothing without a watcher (no timed instance, no recenterFile,
    // recenterPollMs 0). Never call it on the frame path.
    void pollRecenter();

    // The launcher's mask switches for the instance this layer times; every mask on without
    // one. Lock-free, so the frame path can call it: once per frame, for one consistent state.
    MaskSwitches maskSwitches() const noexcept { return unpackMaskSwitches(m_maskSwitches.load(std::memory_order_acquire)); }
    // One check of the switches file now, its lines to the log. As pollRecenter, for
    // FrameHookSettings::maskSwitchThread false. Never call it on the frame path.
    void pollMaskSwitches();

private:
    bool startLog(const XrInstanceCreateInfo& info);  // false: setup failed, step aside
    void startRecenterWatcher() noexcept;  // the timed instance only, once the log runs; a failure costs only recenter
    void stopRecenterWatcher() noexcept;   // joins the thread; safe when none runs
    void startMaskSwitchWatcher() noexcept;  // the same for the mask switches; reads the file once before it returns
    void stopMaskSwitchWatcher() noexcept;   // joins the thread, then every mask is on; safe when none runs
    void stepAside(const char* cause) noexcept;
    void recordEndFrame(int64_t entered, int64_t before, int64_t after);
    void teardown(XrInstance instance, XrResult destroyResult);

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

    std::atomic<uint64_t> m_caughtExceptions{0};
    std::atomic<uint32_t> m_reportedEntryPoints{0};  // one bit per EntryPoint already reported

    // Written by the watcher, readable anywhere without a lock. Declared before the
    // watcher, which refers to it.
    std::atomic<uint32_t> m_recenterRequests{0};
    static_assert(std::atomic<uint32_t>::is_always_lock_free, "the frame path must never take a lock to read the request count");
    std::mutex m_recenterMutex;  // m_recenterWatcher itself: setup, teardown, pollRecenter; never per frame
    std::unique_ptr<RecenterWatcher> m_recenterWatcher;

    // The same for the mask switches: packMaskSwitches, where 0 is every mask on.
    std::atomic<uint32_t> m_maskSwitches{0};
    std::mutex m_maskSwitchMutex;  // m_maskSwitchWatcher itself; never per frame
    std::unique_ptr<MaskSwitchWatcher> m_maskSwitchWatcher;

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
