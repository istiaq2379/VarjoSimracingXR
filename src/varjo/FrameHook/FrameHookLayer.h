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
// xrWaitSwapchainImage, xrReleaseSwapchainImage and xrLocateViews, and cuts one hard-coded box into the
// game's frame: alpha 0 inside it, submitted with XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND
// and source alpha, so the Varjo video passthrough shows there. FrameHookMasking.cpp
// has the design; in short:
//   - xrCreateSession: the game's ID3D11Device from XrGraphicsBindingD3D11KHR, a check
//     that the system offers ALPHA_BLEND, the box mesh, MaskRenderer::startSession.
//   - xrCreateSwapchain: the images (the layer enumerates them itself), one render
//     target view each. xrAcquireSwapchainImage and xrWaitSwapchainImage: which image
//     the game holds; the mask only goes into an image acquired and waited.
//   - xrLocateViews: the eye poses and fields of view the game renders this frame with,
//     kept only when located in the space of the previous frame's projection layer.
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
// without alpha, a D3D11 failure, a failed release of a masked image, the runtime
// refusing the masked frame) turns masking off for the rest of the session, logs the
// cause once, and frames pass through unchanged. A frame that merely can't be masked
// (first frame, views not valid, another view configuration, a busy mask lock, ...)
// goes down unchanged and its reason shows in the mask summary line ("unmasked
// because"). The mask lock is held through a draw, so xrLocateViews, xrEndFrame and the
// summary only try it: a miss leaves that frame unmasked and counts a lock miss.
// In modes passthrough (the default) and off none of these calls is hooked.
//
// Live box (M3): in mode mask the box's centre, size and rotation follow test-mask.cfg
// while the game runs, so the launcher's sliders move the hole without a restart. A
// MaskSettingsWatcher thread (started with masking at instance creation, stopped and
// joined when the instance is destroyed or the layer steps aside) checks the file every
// live_reload_ms and publishes a changed box to a LiveMaskBox (a sequence lock). The
// release hook latches the box once per frame with a non-blocking read and multiplies
// its liveFromStart matrix into clipFromMesh; the mesh uploaded at session start never
// changes, so a new box needs no GPU resource and no allocation. The other settings
// stay as read at instance creation.
//
// Masks from rig.json (M4): when the config folder resolves (FrameHookSettings::
// rigMaskSource), the masks come from rig.json through srxr_config at instance creation
// (RigMasks.h) and the test box's box_* keys are ignored; the live box above then stays
// off. A RigMaskWatcher thread reloads rig.json every live_reload_ms and publishes the
// rebuilt mesh to a MaskMeshStore (LayerMasks.h), which checks it in full. The release
// hook uploads a newer mesh in steps of at most maskUploadBytesPerFrame, one per frame at
// its first draw under a try-lock, into the renderer's second set of buffers (both made at
// session start at the mesh cap), and the draws switch to it at the first draw of the
// frame its last step runs in; nothing is allocated or waited for per frame.
// An empty mesh (every mask off) leaves frames unmasked with reason no_masks. Without a
// config folder (or in unit tests that set no source) the M3 test box and its live box
// are used as before.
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
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "FrameHookSettings.h"
#include "FrameTimer.h"
#include "LayerLog.h"
#include "LiveMaskBox.h"

namespace srxr
{
class MaskMeshStore;
class MaskSettingsWatcher;
class RigMaskWatcher;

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
    XrResult waitSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageWaitInfo* waitInfo);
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
        WaitSwapchainImage,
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
        uint64_t lockMisses = 0;      // mask lock misses (a frame left unmasked or a summary deferred), this session
        uint32_t unmaskedReasons = 0; // UnmaskedReason bits seen on unmasked frames, this session
        char cause[192] = {};         // why masking fell back, when it did
        // The live box (MaskSettingsWatcher.h): the values in use now, how many boxes
        // were published (the start box counts as 1; 0 before mode mask was configured)
        // and how many of them came from file changes.
        float boxCenterM[3] = {};
        float boxSizeM[3] = {};
        float boxRotationDeg[3] = {};
        uint32_t boxPublishes = 0;
        uint64_t boxReloads = 0;
        // The masks (M4): from rig.json (else the M3 test box), meshes published to the
        // renderer's hand-over store (the first at instance creation counts as 1), rig.json
        // changes applied by the watcher, new meshes switched to in this session, uploads
        // dropped part way for a newer mesh, and the mesh the session draws now.
        bool rigMasks = false;
        uint64_t meshPublishes = 0;
        uint64_t rigReloads = 0;
        uint64_t meshUploads = 0;
        uint64_t meshUploadRestarts = 0;
        uint32_t meshVertices = 0;
        uint32_t meshIndices = 0;
    };
    // Why a frame went down unmasked (bits; named in the mask summary line).
    struct UnmaskedReason {
        enum : uint32_t {
            NotDrawn = 1u << 0,            // no other reason: first frame, or the layout changed
            NoProjectionLayer = 1u << 1,   // the frame has no projection layer
            ViewCount = 1u << 2,           // the projection layer doesn't have 2 views (quad views)
            TooManyLayers = 1u << 3,       // more composition layers than the layer copies
            ViewsInvalid = 1u << 4,        // xrLocateViews reported no valid position or orientation
            LocateNotStereo = 1u << 5,     // a locate for another view configuration, or not 2 views
            LocateSpace = 1u << 6,         // views located in another space than the projection layer's
            ViewsStale = 1u << 7,          // no usable xrLocateViews in this frame before the release
            LockBusy = 1u << 8,            // the mask lock was busy
            ImageNotWaited = 1u << 9,      // released an image the layer didn't see waited
            SwapchainUntracked = 1u << 10, // which image is released is unknown (too many acquired, a failed release)
            NoMasks = 1u << 11,            // the mesh in use is empty (every rig.json mask off or refused)
            Count = 12,
        };
    };
    static const char* unmaskedReasonName(uint32_t bit);
    MaskStatus maskStatus();
    // One live-reload check of the mask settings file now, its lines to the log. The
    // watcher thread does this every live_reload_ms; with FrameHookSettings::
    // maskWatcherThread false there is no thread and tests call this instead. Does
    // nothing without a watcher (not mode mask, live_reload_ms 0, no maskSettingsFile).
    // Never call it on the frame path.
    void pollMaskSettings();
    // The same for rig.json (RigMaskWatcher): one check now, its lines to the log. Does
    // nothing without a rig watcher (masks not from rig.json, live_reload_ms 0). Never
    // call it on the frame path.
    void pollRigMasks();
    // Timing samples skipped because the wait and end hooks ran at the same moment on two threads.
    uint64_t timerLockMisses() const { return m_timerLockMisses.load(std::memory_order_relaxed); }

private:
    struct MaskSession;  // FrameHookMasking.cpp

    bool startLog(const XrInstanceCreateInfo& info);  // false: setup failed, step aside
    // Mask settings and the mask hooks' downstream functions; returns the mode in effect. Never throws.
    LayerMode configureMasking(PFN_xrGetInstanceProcAddr next, XrInstance instance) noexcept;
    void clearMaskHooks() noexcept;
    // configureMasking, mode mask only: the mask list (rig.json, else the test box), its
    // mesh into m_meshStore, and the live box's start value for the test box.
    void prepareMasks();
    void startMaskWatcher();          // configureMasking, mode mask only
    void stopMaskWatcher() noexcept;  // joins the watcher threads; safe when none runs
    // The hook to hand out for name in mode mask, or nullptr.
    PFN_xrVoidFunction maskHook(const char* name) const;
    void startMaskSession(XrInstance instance, const XrSessionCreateInfo& createInfo, XrSession session);
    void endMaskSession(const char* why);  // takes the mask lock
    void registerSwapchain(XrSession session, const XrSwapchainCreateInfo& createInfo, XrSwapchain swapchain);
    // xrReleaseSwapchainImage: draws into the oldest acquired image if it was waited;
    // true when the layer tracks that image. afterRelease pops it once the release
    // succeeded, or marks the swapchain lost and falls back when it failed.
    bool maskBeforeRelease(XrSwapchain swapchain);
    void afterRelease(XrSwapchain swapchain, XrResult result);
    void noteUnmasked(uint32_t reasons) noexcept;  // this frame can't be masked, and why; lock-free
    void recordUnmaskedReasons(uint32_t reasons) noexcept;  // an unmasked frame's reasons into the window and, first time, the log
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
    std::atomic<PFN_xrWaitSwapchainImage> m_nextWaitSwapchainImage{nullptr};
    std::atomic<PFN_xrReleaseSwapchainImage> m_nextReleaseSwapchainImage{nullptr};
    std::atomic<PFN_xrLocateViews> m_nextLocateViews{nullptr};
    std::atomic<PFN_xrEnumerateEnvironmentBlendModes> m_nextEnumerateEnvironmentBlendModes{nullptr};
    // Taken by the mask hooks, briefly (the longest hold is one mask draw, on the game's
    // render thread). Lock order: m_setupMutex before m_maskMutex, never the reverse.
    std::mutex m_maskMutex;
    std::unique_ptr<MaskSession> m_mask;  // allocated in the constructor

    // The live box: written by instance setup (the start box) and the watcher thread,
    // read lock-free by the release hook and maskStatus.
    LiveMaskBox m_liveBox;
    std::mutex m_watcherMutex;  // m_watcher and m_rigWatcher themselves: setup, teardown, the polls; never per frame
    std::unique_ptr<MaskSettingsWatcher> m_watcher;

    // The masks (M4). m_rigMasks and m_rigSource are written at instance creation, before
    // the hooks are handed out. The mesh store is written there and by the rig watcher
    // thread, read by session start and (try_lock only) the release hook.
    bool m_rigMasks = false;
    std::unique_ptr<MaskMeshStore> m_meshStore;  // allocated in the constructor
    std::unique_ptr<RigMaskReader> m_rigReader;  // instance creation until the watcher takes it
    std::optional<MaskFileStamp> m_rigStartStamp;
    std::unique_ptr<RigMaskWatcher> m_rigWatcher;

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
