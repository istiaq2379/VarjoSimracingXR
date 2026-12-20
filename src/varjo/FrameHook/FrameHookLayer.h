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
// Masking (M3, build step 3, IT-03; SR-01, SR-07, SR-11): in mode mask
// (MaskSettings.h) the layer also hooks xrCreateSession, xrDestroySession,
// xrCreateSwapchain, xrDestroySwapchain, xrAcquireSwapchainImage,
// xrReleaseSwapchainImage and xrLocateViews, and cuts one hard-coded box into the
// game's frame: alpha 0 inside it, submitted with XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND
// and source alpha, so the Varjo video passthrough shows there. FrameHookMasking.cpp
// has the design; in short:
//   - xrCreateSession: the game's ID3D11Device from XrGraphicsBindingD3D11KHR, a check
//     that the system offers ALPHA_BLEND, the box mesh, MaskRenderer::startSession.
//   - xrCreateSwapchain: the images (the layer enumerates them itself), one render
//     target view each. xrAcquireSwapchainImage: which image the game holds.
//   - xrLocateViews: the eye poses and fields of view the game renders this frame with.
//   - xrReleaseSwapchainImage: the mask is drawn here, just before the image goes back
//     to the runtime, while the game still owns it. The spec doesn't allow writing to
//     an image after its release, so xrEndFrame is too late. Which eye sits where in
//     which swapchain comes from the previous xrEndFrame's projection layer, so the
//     first frame of a session (and the first after the game changes its layout)
//     passes unmasked.
//   - xrEndFrame: when both eyes of the projection layer were masked this frame with
//     the layout it submits, the layer submits a copy of the game's frame info in
//     layer-owned storage with ALPHA_BLEND and the projection layer's flags plus
//     BLEND_TEXTURE_SOURCE_ALPHA and UNPREMULTIPLIED_ALPHA (colour is left as the game
//     wrote it). Every other frame goes down exactly as the game sent it.
// Any masking error (no D3D11 device, ALPHA_BLEND not offered, a swapchain format
// without alpha, a D3D11 failure, the runtime refusing the masked frame) turns masking
// off for the rest of the session, logs the cause once, and frames pass through
// unchanged. In modes passthrough (the default) and off none of these calls is hooked.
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

    // The calls hooked in mode mask only (FrameHookMasking.cpp).
    XrResult createSession(XrInstance instance, const XrSessionCreateInfo* createInfo, XrSession* session);
    XrResult destroySession(XrSession session);
    XrResult createSwapchain(XrSession session, const XrSwapchainCreateInfo* createInfo, XrSwapchain* swapchain);
    XrResult destroySwapchain(XrSwapchain swapchain);
    XrResult acquireSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageAcquireInfo* acquireInfo, uint32_t* index);
    XrResult releaseSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo* releaseInfo);
    XrResult locateViews(XrSession session, const XrViewLocateInfo* viewLocateInfo, XrViewState* viewState, uint32_t viewCapacityInput,
        uint32_t* viewCountOutput, XrView* views);

    // The entry points, for counting and reporting caught exceptions.
    enum class EntryPoint : uint32_t {
        Negotiate,
        CreateApiLayerInstance,
        GetInstanceProcAddr,
        WaitFrame,
        EndFrame,
        DestroyInstance,
        CreateSession,
        DestroySession,
        CreateSwapchain,
        DestroySwapchain,
        AcquireSwapchainImage,
        ReleaseSwapchainImage,
        LocateViews,
    };
    // Counts a caught exception; the first in each entry point is reported once. Never throws.
    void noteCaughtException(EntryPoint where) noexcept;
    uint64_t caughtExceptions() const { return m_caughtExceptions.load(std::memory_order_relaxed); }

    const LayerLog& log() const { return m_log; }

    // Masking, for the log and for tests (UT-15).
    enum class MaskState : uint32_t {
        Inactive,  // mode is not mask, or no session yet
        Armed,     // a session is set up for masking; no frame masked yet
        On,        // frames are being masked
        FellBack,  // masking failed in this session; frames pass through unchanged
    };
    struct MaskStatus {
        LayerMode mode = LayerMode::PassThrough;  // the mode in effect for the latest instance (Off after a mode-off step-aside)
        MaskState state = MaskState::Inactive;
        uint64_t maskedFrames = 0;    // frames submitted with the mask, this session
        uint64_t unmaskedFrames = 0;  // frames submitted unchanged, this session
        char cause[192] = {};         // why masking fell back, when it did
    };
    MaskStatus maskStatus();
    // Timing samples skipped because the wait and end hooks ran at the same moment on two threads.
    uint64_t timerLockMisses() const { return m_timerLockMisses.load(std::memory_order_relaxed); }

private:
    struct MaskSession;  // FrameHookMasking.cpp

    bool startLog(const XrInstanceCreateInfo& info);  // false: setup failed, step aside
    // Mask settings and the mask hooks' downstream functions; returns the mode in effect. Never throws.
    LayerMode configureMasking(PFN_xrGetInstanceProcAddr next, XrInstance instance) noexcept;
    void clearMaskHooks() noexcept;
    // The hook to hand out for name in mode mask, or nullptr.
    PFN_xrVoidFunction maskHook(const char* name) const;
    void startMaskSession(XrInstance instance, const XrSessionCreateInfo& createInfo, XrSession session);
    void endMaskSession(const char* why);  // takes the mask lock
    void registerSwapchain(XrSession session, const XrSwapchainCreateInfo& createInfo, XrSwapchain swapchain);
    void maskBeforeRelease(XrSwapchain swapchain);
    // xrEndFrame: the frame info to send down (the game's, or the layer's masked copy).
    const XrFrameEndInfo* prepareSubmit(XrSession session, const XrFrameEndInfo* frameEndInfo);
    void maskFallback(const char* cause, bool onFramePath);  // caller holds the mask lock
    void writeMaskSummary();
    void stepAside(const char* cause) noexcept;
    bool recordEndFrame(int64_t entered, int64_t before, int64_t after);  // true: a timing window closed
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

    // Masking (mode mask only). The mode is set at instance creation; the mask hooks'
    // downstream functions are resolved then, and cleared when the instance goes.
    std::atomic<LayerMode> m_mode{LayerMode::PassThrough};
    MaskSettings m_maskSettings;  // written at instance creation, before the hooks are handed out
    std::atomic<PFN_xrCreateSession> m_nextCreateSession{nullptr};
    std::atomic<PFN_xrDestroySession> m_nextDestroySession{nullptr};
    std::atomic<PFN_xrCreateSwapchain> m_nextCreateSwapchain{nullptr};
    std::atomic<PFN_xrDestroySwapchain> m_nextDestroySwapchain{nullptr};
    std::atomic<PFN_xrEnumerateSwapchainImages> m_nextEnumerateSwapchainImages{nullptr};
    std::atomic<PFN_xrAcquireSwapchainImage> m_nextAcquireSwapchainImage{nullptr};
    std::atomic<PFN_xrReleaseSwapchainImage> m_nextReleaseSwapchainImage{nullptr};
    std::atomic<PFN_xrLocateViews> m_nextLocateViews{nullptr};
    std::atomic<PFN_xrEnumerateEnvironmentBlendModes> m_nextEnumerateEnvironmentBlendModes{nullptr};
    // Taken by the mask hooks, briefly (the longest hold is one mask draw, on the game's
    // render thread). Lock order: m_setupMutex before m_maskMutex, never the reverse.
    std::mutex m_maskMutex;
    std::unique_ptr<MaskSession> m_mask;  // allocated in the constructor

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
