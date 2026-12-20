// FrameHook masking (M3 "First hole in iRacing", build step 3, IT-03; SR-01, SR-07,
// SR-11, SR-14; IF-01, IF-02). Mode mask only: in modes passthrough and off none of
// these hooks is handed out, and the layer behaves exactly as in M2.
//
// Route: alpha in the game frame (pipeline.json "alpha_in_game_frame", the plan's first
// route to try). The masks (LayerMasks.h; M4: rig.json's, live, through RigMasks.h, or
// the M3 test box when there is no config folder) are cut into the game's own swapchain
// images as one mesh: alpha 1 - real_world inside each, ramping to 1 across its soft
// rings, colour untouched; the frame goes to the runtime with
// XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND and the projection layer flagged
// BLEND_TEXTURE_SOURCE_ALPHA | UNPREMULTIPLIED_ALPHA, so the compositor shows the
// passthrough camera where alpha is 0 and the game where it is 1.
//
// When to draw. The spec gives the application exclusive access to a swapchain image
// only between xrWaitSwapchainImage and xrReleaseSwapchainImage; after the release the
// runtime may already be reading it, so writing to it from xrEndFrame is not allowed.
// So the layer draws inside xrReleaseSwapchainImage, before passing the call down, on
// the game's immediate context: D3D11 orders the draw after the game's own rendering of
// the image. What the release doesn't say is which eye (or eyes) the image holds and
// where: that is only in the projection layer the game submits at xrEndFrame. The layer
// learns that layout from each xrEndFrame and uses it for the next frame's releases.
// The first frame of a session therefore goes unmasked, and so does any frame whose
// layout differs from the one the layer drew with; xrEndFrame checks that both eyes
// were drawn this frame with exactly the submitted swapchain, array index and
// rectangle, and only then submits the masked copy.
//
// Which image. xrAcquireSwapchainImage and xrWaitSwapchainImage are hooked too: the
// mask goes only into the oldest acquired image, and only once it was waited (before
// the wait the runtime may still own it). The image leaves the layer's ring only after
// the downstream release succeeded; a failed release marks the swapchain lost, drops
// what was drawn for its eyes, and masking falls back.
//
// Which views. xrLocateViews is hooked: its latest stereo result in this frame, in the
// space of the previous frame's projection layer, is the pose and field of view the
// game rendered with; locates in another space are ignored. xrEndFrame compares them
// with the views the game submits; a difference beyond pose_match_mm or pose_match_deg
// (MaskSettings) is counted as "pose mismatch" in the mask summary line, the sign of a
// game that locates the next frame's views before it releases this frame's image.
//
// Locking. The mask lock is held through a draw (on the game's render thread, inside
// the release). Acquire, wait and release take it (same thread; the ring must see
// every call). xrLocateViews, xrEndFrame and the summary only try it: a miss leaves
// the frame unmasked (or defers the summary) and counts a lock miss. The frame serial
// advances outside the lock, so a missed xrEndFrame never lets an old draw count.
//
// Errors (SR-11): anything that stops the mask from being right turns masking off for
// the rest of the session with the cause logged once (and shown in every mask summary
// line): no D3D11 graphics binding, ALPHA_BLEND not offered, the renderer failing to
// start or to draw, a projection swapchain the renderer can't draw into, a failed
// release, or the runtime refusing a masked frame (VALIDATION_FAILURE,
// ENVIRONMENT_BLEND_MODE_UNSUPPORTED or LAYER_INVALID, and the game's own frame then
// succeeding; see FrameHookLayer::endFrame). The game's frame then passes through
// unchanged, and the game's calls always get the downstream result. Frames that only
// can't be masked (UnmaskedReason in FrameHookLayer.h) go down unchanged, with the
// reason in the summary line, and masking stays on.

#include "FrameHookMasking.h"

#include "ConfigStore.h"
#include "MaskSettingsWatcher.h"
#include "RigMasks.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <exception>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#ifndef XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_D3D11
#endif
#include <openxr/openxr_platform.h>
#endif

namespace srxr
{
namespace
{
// The D3D11 structs, mirrored so this file compiles without D3D headers on any
// platform. On Windows they are checked against the real ones.
struct GraphicsBindingD3D11 {
    XrStructureType type;
    const void* next;
    void* device;  // ID3D11Device*
};
struct SwapchainImageD3D11 {
    XrStructureType type;
    void* next;
    void* texture;  // ID3D11Texture2D*
};
#if defined(_WIN32)
static_assert(sizeof(GraphicsBindingD3D11) == sizeof(XrGraphicsBindingD3D11KHR) &&
                  offsetof(GraphicsBindingD3D11, device) == offsetof(XrGraphicsBindingD3D11KHR, device),
    "GraphicsBindingD3D11 must mirror XrGraphicsBindingD3D11KHR");
static_assert(sizeof(SwapchainImageD3D11) == sizeof(XrSwapchainImageD3D11KHR) &&
                  offsetof(SwapchainImageD3D11, texture) == offsetof(XrSwapchainImageD3D11KHR, texture),
    "SwapchainImageD3D11 must mirror XrSwapchainImageD3D11KHR");
#endif

template <typename Handle>
uint64_t handleKey(Handle handle)
{
    uint64_t key = 0;
    static_assert(sizeof(Handle) <= sizeof(key), "handles fit 64 bits");
    std::memcpy(&key, &handle, sizeof(handle));
    return key;
}

detection::Pose toPose(const XrPosef& pose)
{
    detection::Pose out;
    out.orientation = {pose.orientation.x, pose.orientation.y, pose.orientation.z, pose.orientation.w};
    out.position = {pose.position.x, pose.position.y, pose.position.z};
    return out;
}

bool sameRect(const XrRect2Di& a, const XrRect2Di& b)
{
    return a.offset.x == b.offset.x && a.offset.y == b.offset.y && a.extent.width == b.extent.width && a.extent.height == b.extent.height;
}

const char* stateName(FrameHookLayer::MaskState state)
{
    switch (state) {
    case FrameHookLayer::MaskState::Inactive:
        return "inactive";
    case FrameHookLayer::MaskState::Armed:
        return "armed";
    case FrameHookLayer::MaskState::On:
        return "on";
    case FrameHookLayer::MaskState::FellBack:
        return "off (fell back)";
    }
    return "?";
}

void noteCaught(FrameHookLayer::EntryPoint where) noexcept
{
    try {
        activeLayer().noteCaughtException(where);
    } catch (...) {
    }
}

// The functions handed to the game in mode mask. As in FrameHookLayer.cpp, the methods
// keep their own work from throwing past a downstream call; these are the last guard.
XrResult XRAPI_CALL hookCreateSession(XrInstance instance, const XrSessionCreateInfo* createInfo, XrSession* session)
{
    try {
        return activeLayer().createSession(instance, createInfo, session);
    } catch (...) {
        noteCaught(FrameHookLayer::EntryPoint::CreateSession);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookDestroySession(XrSession session)
{
    try {
        return activeLayer().destroySession(session);
    } catch (...) {
        noteCaught(FrameHookLayer::EntryPoint::DestroySession);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookCreateSwapchain(XrSession session, const XrSwapchainCreateInfo* createInfo, XrSwapchain* swapchain)
{
    try {
        return activeLayer().createSwapchain(session, createInfo, swapchain);
    } catch (...) {
        noteCaught(FrameHookLayer::EntryPoint::CreateSwapchain);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookDestroySwapchain(XrSwapchain swapchain)
{
    try {
        return activeLayer().destroySwapchain(swapchain);
    } catch (...) {
        noteCaught(FrameHookLayer::EntryPoint::DestroySwapchain);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookAcquireSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageAcquireInfo* acquireInfo, uint32_t* index)
{
    try {
        return activeLayer().acquireSwapchainImage(swapchain, acquireInfo, index);
    } catch (...) {
        noteCaught(FrameHookLayer::EntryPoint::AcquireSwapchainImage);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookWaitSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageWaitInfo* waitInfo)
{
    try {
        return activeLayer().waitSwapchainImage(swapchain, waitInfo);
    } catch (...) {
        noteCaught(FrameHookLayer::EntryPoint::WaitSwapchainImage);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookReleaseSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo* releaseInfo)
{
    try {
        return activeLayer().releaseSwapchainImage(swapchain, releaseInfo);
    } catch (...) {
        noteCaught(FrameHookLayer::EntryPoint::ReleaseSwapchainImage);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookLocateViews(XrSession session, const XrViewLocateInfo* viewLocateInfo, XrViewState* viewState, uint32_t viewCapacityInput,
    uint32_t* viewCountOutput, XrView* views)
{
    try {
        return activeLayer().locateViews(session, viewLocateInfo, viewState, viewCapacityInput, viewCountOutput, views);
    } catch (...) {
        noteCaught(FrameHookLayer::EntryPoint::LocateViews);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

template <typename Pfn>
Pfn resolveMask(PFN_xrGetInstanceProcAddr next, XrInstance instance, const char* name)
{
    PFN_xrVoidFunction function = nullptr;
    if (XR_FAILED(next(instance, name, &function))) {
        return nullptr;
    }
    return reinterpret_cast<Pfn>(function);
}
}  // namespace

// --- Setup ------------------------------------------------------------------------------

void FrameHookLayer::clearMaskHooks() noexcept
{
    m_mode.store(LayerMode::PassThrough, std::memory_order_release);
    m_nextCreateSession.store(nullptr, std::memory_order_release);
    m_nextDestroySession.store(nullptr, std::memory_order_release);
    m_nextCreateSwapchain.store(nullptr, std::memory_order_release);
    m_nextDestroySwapchain.store(nullptr, std::memory_order_release);
    m_nextEnumerateSwapchainImages.store(nullptr, std::memory_order_release);
    m_nextAcquireSwapchainImage.store(nullptr, std::memory_order_release);
    m_nextWaitSwapchainImage.store(nullptr, std::memory_order_release);
    m_nextReleaseSwapchainImage.store(nullptr, std::memory_order_release);
    m_nextLocateViews.store(nullptr, std::memory_order_release);
    m_nextEnumerateEnvironmentBlendModes.store(nullptr, std::memory_order_release);
}

LayerMode FrameHookLayer::configureMasking(PFN_xrGetInstanceProcAddr next, XrInstance instance) noexcept
{
    clearMaskHooks();
    stopMaskWatcher();  // none runs here (teardown and stepAside join it); kept for safety
    try {
        if (!m_settings.loadMaskSettings) {
            return LayerMode::PassThrough;  // no settings source (unit tests): M2's behaviour, no log lines
        }
        const MaskSettingsLoad load = m_settings.loadMaskSettings();
        for (const std::string& line : load.logLines) {
            m_log.writeOutsideFrame("%s", line.c_str());
        }
        m_maskSettings = load.settings;
        if (load.settings.mode == LayerMode::Off) {
            return LayerMode::Off;
        }
        if (load.settings.mode == LayerMode::PassThrough) {
            m_log.writeOutsideFrame("Mode passthrough: frames are timed and pass through unchanged; set mode = mask to cut the test box");
            return LayerMode::PassThrough;
        }

        // Mode mask only (MaskStatus::boxPublishes stays 0 in the other modes): the masks and
        // their mesh, and for the test box its start box, before any hook or watcher can
        // read or write either.
        prepareMasks();
        m_nextCreateSession.store(resolveMask<PFN_xrCreateSession>(next, instance, "xrCreateSession"));
        m_nextDestroySession.store(resolveMask<PFN_xrDestroySession>(next, instance, "xrDestroySession"));
        m_nextCreateSwapchain.store(resolveMask<PFN_xrCreateSwapchain>(next, instance, "xrCreateSwapchain"));
        m_nextDestroySwapchain.store(resolveMask<PFN_xrDestroySwapchain>(next, instance, "xrDestroySwapchain"));
        m_nextEnumerateSwapchainImages.store(resolveMask<PFN_xrEnumerateSwapchainImages>(next, instance, "xrEnumerateSwapchainImages"));
        m_nextAcquireSwapchainImage.store(resolveMask<PFN_xrAcquireSwapchainImage>(next, instance, "xrAcquireSwapchainImage"));
        m_nextWaitSwapchainImage.store(resolveMask<PFN_xrWaitSwapchainImage>(next, instance, "xrWaitSwapchainImage"));
        m_nextReleaseSwapchainImage.store(resolveMask<PFN_xrReleaseSwapchainImage>(next, instance, "xrReleaseSwapchainImage"));
        m_nextLocateViews.store(resolveMask<PFN_xrLocateViews>(next, instance, "xrLocateViews"));
        m_nextEnumerateEnvironmentBlendModes.store(
            resolveMask<PFN_xrEnumerateEnvironmentBlendModes>(next, instance, "xrEnumerateEnvironmentBlendModes"));
        const char* missing = nullptr;
        if (m_nextCreateSession.load() == nullptr) {
            missing = "xrCreateSession";
        } else if (m_nextDestroySession.load() == nullptr) {
            missing = "xrDestroySession";
        } else if (m_nextCreateSwapchain.load() == nullptr) {
            missing = "xrCreateSwapchain";
        } else if (m_nextDestroySwapchain.load() == nullptr) {
            missing = "xrDestroySwapchain";
        } else if (m_nextEnumerateSwapchainImages.load() == nullptr) {
            missing = "xrEnumerateSwapchainImages";
        } else if (m_nextAcquireSwapchainImage.load() == nullptr) {
            missing = "xrAcquireSwapchainImage";
        } else if (m_nextWaitSwapchainImage.load() == nullptr) {
            missing = "xrWaitSwapchainImage";
        } else if (m_nextReleaseSwapchainImage.load() == nullptr) {
            missing = "xrReleaseSwapchainImage";
        } else if (m_nextLocateViews.load() == nullptr) {
            missing = "xrLocateViews";
        } else if (m_nextEnumerateEnvironmentBlendModes.load() == nullptr) {
            missing = "xrEnumerateEnvironmentBlendModes";
        }
        if (missing != nullptr) {
            clearMaskHooks();
            m_log.writeOutsideFrame("Masking unavailable: %s not found downstream; frames pass through unchanged", missing);
            return LayerMode::PassThrough;
        }
        if (!m_settings.makeMaskRenderer) {
            clearMaskHooks();
            m_log.writeOutsideFrame("Masking unavailable: no mask renderer in this build; frames pass through unchanged");
            return LayerMode::PassThrough;
        }
        m_log.writeOutsideFrame(
            "Mode mask: also hooking xrCreateSession, xrDestroySession, xrCreateSwapchain, xrDestroySwapchain, xrAcquireSwapchainImage, "
            "xrWaitSwapchainImage, xrReleaseSwapchainImage and xrLocateViews; masking starts with a D3D11 session, from its second frame");
        startMaskWatcher();  // never throws out: a watcher that can't start leaves the start box
        m_mode.store(LayerMode::Mask, std::memory_order_release);
        return LayerMode::Mask;
    } catch (...) {
        clearMaskHooks();
        noteCaughtException(EntryPoint::CreateApiLayerInstance);
        try {
            m_log.writeOutsideFrame("Mask settings failed with an exception; mode passthrough, frames pass through unchanged");
        } catch (...) {
        }
        return LayerMode::PassThrough;
    }
}

void FrameHookLayer::prepareMasks()
{
    m_rigMasks = false;
    m_rigReader.reset();
    m_rigStartStamp.reset();
    std::vector<LayerMask> masks;
    if (m_settings.rigMaskSource) {
        const RigMaskSource source = m_settings.rigMaskSource();
        if (!source.available) {
            m_log.writeOutsideFrame("Masks: no config folder (%s); the M3 test box from the mask settings is used instead of rig.json", source.why.c_str());
        } else {
            m_log.writeOutsideFrame("Masks from rig.json: config folder %s", config::pathToUtf8(source.folder).c_str());
            m_rigStartStamp = source.stat ? source.stat() : std::nullopt;
            auto reader = std::make_unique<RigMaskReader>(source);
            RigMaskLoad load = reader->loadFromSource();
            for (const std::string& line : load.logLines) {
                m_log.writeOutsideFrame("%s", line.c_str());
            }
            if (load.usable) {
                masks = std::move(load.masks);
                m_rigMasks = true;
                m_rigReader = std::move(reader);
                m_log.writeOutsideFrame("Masks from rig.json (%s): test-mask.cfg's box_center_m, box_size_m and box_rotation_deg are ignored, so the "
                                        "launcher's Test mask sliders don't move them; box_anchor, near_m, far_m, force_alpha_one, pose_match_* and "
                                        "live_reload_ms still apply",
                    config::toString(load.source));
            } else {
                m_log.writeOutsideFrame("Masks: rig.json gave no usable rig (%s); the M3 test box from the mask settings is used",
                    load.error.empty() ? "no active rig" : load.error.c_str());
            }
        }
    }
    const MaskMeshLimits limits;
    if (m_rigMasks) {
        m_meshStore->reserve(limits.maxVertices, limits.maxIndices);  // later meshes from the watcher fit without allocating
    } else {
        masks = layerMasksFromSettings(m_maskSettings);
        m_liveBox.publish(maskBoxValues(m_maskSettings, m_maskSettings));
    }
    detection::Mesh mesh;
    std::vector<float> alphas;
    std::vector<std::string> lines;
    const MaskMeshCounts counts = buildLayerMesh(masks, limits, mesh, alphas, lines, m_rigMasks ? "Rig masks" : "Test box mask");
    for (const std::string& line : lines) {
        m_log.writeOutsideFrame("%s", line.c_str());
    }
    m_meshStore->publish(mesh, alphas, counts);
}

void FrameHookLayer::startMaskWatcher()
{
    try {
        if (m_rigMasks) {
            if (!m_rigReader) {
                return;
            }
            if (m_maskSettings.liveReloadMs == 0) {
                m_log.writeOutsideFrame("Live rig.json off (live_reload_ms = 0): the masks stay as read now until the game restarts");
                return;
            }
            const std::string path = m_rigReader->source().pathForLog;
            auto watcher = std::make_unique<RigMaskWatcher>(std::move(m_rigReader), m_rigStartStamp, *m_meshStore, MaskMeshLimits{},
                m_settings.maskReloadLogIntervalNs);
            if (m_settings.maskWatcherThread) {
                const ClockNs clock = m_clock;
                std::string error;
                if (!watcher->start(m_maskSettings.liveReloadMs, [clock]() { return clock(); },
                        [this](const std::string& line) { m_log.writeOutsideFrame("%s", line.c_str()); }, error)) {
                    m_log.writeOutsideFrame("Live rig.json unavailable (the watcher thread did not start: %s); the masks stay as read now", error.c_str());
                    return;
                }
            }
            m_log.writeOutsideFrame("Live rig.json on: %s is checked every %u ms; a change is applied without a game restart", path.c_str(),
                m_maskSettings.liveReloadMs);
            std::lock_guard<std::mutex> lock(m_watcherMutex);
            m_rigWatcher = std::move(watcher);
            return;
        }
        if (!m_settings.maskSettingsFile) {
            return;  // no live reload source (unit tests unless they set one)
        }
        if (m_maskSettings.liveReloadMs == 0) {
            m_log.writeOutsideFrame("Live box off (live_reload_ms = 0): the box stays as read now until the game restarts");
            return;
        }
        auto watcher = std::make_unique<MaskSettingsWatcher>(m_settings.maskSettingsFile(), m_maskSettings, m_liveBox, m_settings.maskReloadLogIntervalNs);
        if (m_settings.maskWatcherThread) {
            const ClockNs clock = m_clock;
            std::string error;
            if (!watcher->start(m_maskSettings.liveReloadMs, [clock]() { return clock(); },
                    [this](const std::string& line) { m_log.writeOutsideFrame("%s", line.c_str()); }, error)) {
                m_log.writeOutsideFrame("Live box unavailable (the watcher thread did not start: %s); the box stays as read now", error.c_str());
                return;
            }
        }
        m_log.writeOutsideFrame("Live box on: box_center_m, box_size_m and box_rotation_deg follow the settings file, checked every %u ms; "
                                "the other keys need a game restart",
            m_maskSettings.liveReloadMs);
        std::lock_guard<std::mutex> lock(m_watcherMutex);
        m_watcher = std::move(watcher);
    } catch (...) {
        noteCaughtException(EntryPoint::CreateApiLayerInstance);
        try {
            m_log.writeOutsideFrame("Live box unavailable (setting up the watcher failed with an exception); the box stays as read now");
        } catch (...) {
        }
    }
}

void FrameHookLayer::stopMaskWatcher() noexcept
{
    std::unique_ptr<MaskSettingsWatcher> watcher;
    std::unique_ptr<RigMaskWatcher> rigWatcher;
    try {
        std::lock_guard<std::mutex> lock(m_watcherMutex);
        watcher = std::move(m_watcher);
        rigWatcher = std::move(m_rigWatcher);
    } catch (...) {
        // Locking failed: nothing to take. The watchers' own destructors still join them.
    }
    if (watcher) {
        watcher->stop();  // wakes and joins the thread outside m_watcherMutex
    }
    if (rigWatcher) {
        rigWatcher->stop();
    }
}

void FrameHookLayer::pollRigMasks()
{
    std::lock_guard<std::mutex> lock(m_watcherMutex);
    if (!m_rigWatcher) {
        return;
    }
    std::vector<std::string> lines;
    m_rigWatcher->poll(m_clock(), lines);
    for (const std::string& line : lines) {
        m_log.writeOutsideFrame("%s", line.c_str());
    }
}

void FrameHookLayer::pollMaskSettings()
{
    std::lock_guard<std::mutex> lock(m_watcherMutex);
    if (!m_watcher) {
        return;
    }
    std::vector<std::string> lines;
    m_watcher->poll(m_clock(), lines);
    for (const std::string& line : lines) {
        m_log.writeOutsideFrame("%s", line.c_str());
    }
}

PFN_xrVoidFunction FrameHookLayer::maskHook(const char* name) const
{
    if (m_mode.load(std::memory_order_acquire) != LayerMode::Mask || name == nullptr) {
        return nullptr;
    }
    if (std::strcmp(name, "xrCreateSession") == 0 && m_nextCreateSession.load() != nullptr) {
        return reinterpret_cast<PFN_xrVoidFunction>(&hookCreateSession);
    }
    if (std::strcmp(name, "xrDestroySession") == 0 && m_nextDestroySession.load() != nullptr) {
        return reinterpret_cast<PFN_xrVoidFunction>(&hookDestroySession);
    }
    if (std::strcmp(name, "xrCreateSwapchain") == 0 && m_nextCreateSwapchain.load() != nullptr) {
        return reinterpret_cast<PFN_xrVoidFunction>(&hookCreateSwapchain);
    }
    if (std::strcmp(name, "xrDestroySwapchain") == 0 && m_nextDestroySwapchain.load() != nullptr) {
        return reinterpret_cast<PFN_xrVoidFunction>(&hookDestroySwapchain);
    }
    if (std::strcmp(name, "xrAcquireSwapchainImage") == 0 && m_nextAcquireSwapchainImage.load() != nullptr) {
        return reinterpret_cast<PFN_xrVoidFunction>(&hookAcquireSwapchainImage);
    }
    if (std::strcmp(name, "xrWaitSwapchainImage") == 0 && m_nextWaitSwapchainImage.load() != nullptr) {
        return reinterpret_cast<PFN_xrVoidFunction>(&hookWaitSwapchainImage);
    }
    if (std::strcmp(name, "xrReleaseSwapchainImage") == 0 && m_nextReleaseSwapchainImage.load() != nullptr) {
        return reinterpret_cast<PFN_xrVoidFunction>(&hookReleaseSwapchainImage);
    }
    if (std::strcmp(name, "xrLocateViews") == 0 && m_nextLocateViews.load() != nullptr) {
        return reinterpret_cast<PFN_xrVoidFunction>(&hookLocateViews);
    }
    return nullptr;
}

// --- Session ------------------------------------------------------------------------------

XrResult FrameHookLayer::createSession(XrInstance instance, const XrSessionCreateInfo* createInfo, XrSession* session)
{
    const PFN_xrCreateSession next = m_nextCreateSession.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: handed out only when next exists
    }
    const XrResult result = next(instance, createInfo, session);
    if (XR_FAILED(result) || createInfo == nullptr || session == nullptr) {
        return result;
    }
    try {
        startMaskSession(instance, *createInfo, *session);
    } catch (...) {
        noteCaughtException(EntryPoint::CreateSession);
        try {
            std::lock_guard<std::mutex> lock(m_maskMutex);
            if (m_mask->session == *session) {
                maskFallback("setting up the mask failed with an exception", false);
            }
        } catch (...) {
        }
    }
    return result;
}

void FrameHookLayer::startMaskSession(XrInstance instance, const XrSessionCreateInfo& createInfo, XrSession session)
{
    std::lock_guard<std::mutex> lock(m_maskMutex);
    MaskSession& m = *m_mask;
    if (m.session != XR_NULL_HANDLE) {
        m_log.writeOutsideFrame("Another OpenXR session was created while one is masked; it is passed through unmasked");
        return;
    }
    m.reset();
    m.session = session;
    m.state = MaskState::Armed;

    // The game's D3D11 device, from the graphics binding in the create info's chain.
    void* device = nullptr;
    int otherBinding = 0;
    for (auto* item = static_cast<const XrBaseInStructure*>(createInfo.next); item != nullptr; item = item->next) {
        if (item->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) {
            device = reinterpret_cast<const GraphicsBindingD3D11*>(item)->device;
            break;
        }
        if (item->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR || item->type == XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR ||
            item->type == XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR) {
            otherBinding = static_cast<int>(item->type);
        }
    }
    if (device == nullptr) {
        char cause[160];
        if (otherBinding != 0) {
            std::snprintf(cause, sizeof(cause), "the game's graphics API is not D3D11 (binding type %d); D3D12 and Vulkan masking come in M14 and M15",
                otherBinding);
        } else {
            std::snprintf(cause, sizeof(cause), "no D3D11 device in the session's graphics binding");
        }
        maskFallback(cause, false);
        return;
    }

    // The runtime must offer ALPHA_BLEND for the session's system (primary stereo).
    const PFN_xrEnumerateEnvironmentBlendModes enumerateModes = m_nextEnumerateEnvironmentBlendModes.load();
    uint32_t modeCount = 0;
    std::vector<XrEnvironmentBlendMode> modes;  // session start only
    XrResult modeResult = enumerateModes(instance, createInfo.systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &modeCount, nullptr);
    if (XR_SUCCEEDED(modeResult) && modeCount > 0) {
        modes.resize(modeCount);
        modeResult = enumerateModes(instance, createInfo.systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, modeCount, &modeCount, modes.data());
    }
    bool alphaBlend = false;
    if (XR_SUCCEEDED(modeResult)) {
        for (uint32_t i = 0; i < modeCount && i < modes.size(); ++i) {
            alphaBlend = alphaBlend || modes[i] == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
        }
    }
    if (!alphaBlend) {
        char cause[160];
        std::snprintf(cause, sizeof(cause), "the runtime does not offer XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND for primary stereo (XrResult %d, %u modes)",
            static_cast<int>(modeResult), modeCount);
        maskFallback(cause, false);
        return;
    }

    // The masks: the newest mesh in the store, in anchor space (built at instance creation
    // from rig.json or the test box, or by the rig.json watcher since).
    const MaskSettings& s = m_maskSettings;
    m.anchor = detection::identityPose();
    m.anchorSet = s.anchor == BoxAnchor::ReferenceSpace;

    m.renderer = m_settings.makeMaskRenderer ? m_settings.makeMaskRenderer() : nullptr;
    if (!m.renderer) {
        maskFallback("no mask renderer for this platform", false);
        return;
    }
    MaskSessionDesc desc;
    desc.nativeDevice = device;
    desc.forceAlphaOne = s.forceAlphaOne;
    if (m_rigMasks) {
        // rig.json may change while the game runs: room for any mesh within the cap, and an
        // empty mesh (every mask off) is fine; frames then go unmasked until one is on.
        desc.vertexCapacity = static_cast<uint32_t>(kMaxMaskVertices);
        desc.indexCapacity = static_cast<uint32_t>(kMaxMaskIndices);
    }
    MaskMeshCounts counts;
    bool started = false;
    bool empty = true;
    MaskRendererError error;
    const uint64_t generation = m_meshStore->read([&](const MaskMeshView& view) {
        counts = view.counts;
        empty = view.indexCount == 0;
        if (empty && !m_rigMasks) {
            return;  // the test box always has a mesh; without one there is nothing to start
        }
        desc.positions = view.positions;
        desc.vertexCount = view.vertexCount;
        desc.indices = view.indices;
        desc.indexCount = view.indexCount;
        desc.alphas = view.alphas;
        desc.coreIndexCount = view.counts.coreIndices;
        started = m.renderer->startSession(desc, error);
    });
    if (generation == 0 || (empty && !m_rigMasks)) {
        char cause[160];
        std::snprintf(cause, sizeof(cause), "no mask could be drawn (%u refused; the log names each and why)", counts.refused);
        maskFallback(cause, false);
        return;
    }
    if (!started) {
        char cause[224];
        std::snprintf(cause, sizeof(cause), "the mask renderer did not start: %s", error.text);
        maskFallback(cause, false);
        return;
    }
    m.meshGeneration = generation;
    m.meshVertices = desc.vertexCount;
    m.meshIndices = desc.indexCount;
    m_log.writeOutsideFrame(
        "Masking armed: D3D11 session, ALPHA_BLEND offered, masks from %s, %u masks drawn (%u refused), %u shells, mesh %u vertices %u indices "
        "(room for %u, %u), anchor %s, force_alpha_one %s",
        m_rigMasks ? "rig.json" : "the test box", counts.masks, counts.refused, counts.shells, desc.vertexCount, desc.indexCount,
        desc.vertexCapacity > desc.vertexCount ? desc.vertexCapacity : desc.vertexCount,
        desc.indexCapacity > desc.indexCount ? desc.indexCapacity : desc.indexCount, toString(s.anchor), s.forceAlphaOne ? "true" : "false");
}

XrResult FrameHookLayer::destroySession(XrSession session)
{
    const PFN_xrDestroySession next = m_nextDestroySession.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: handed out only when next exists
    }
    try {
        bool ours = false;
        {
            std::lock_guard<std::mutex> lock(m_maskMutex);
            ours = m_mask->session != XR_NULL_HANDLE && m_mask->session == session;
        }
        if (ours) {
            endMaskSession("the game destroyed it");  // before the session's swapchains go
        }
    } catch (...) {
        noteCaughtException(EntryPoint::DestroySession);
    }
    return next(session);
}

void FrameHookLayer::endMaskSession(const char* why)
{
    std::lock_guard<std::mutex> lock(m_maskMutex);
    MaskSession& m = *m_mask;
    if (m.session == XR_NULL_HANDLE) {
        return;
    }
    if (m.renderer) {
        m.renderer->endSession();
    }
    m_log.writeOutsideFrame("Masking session ended (%s): %llu frames masked, %llu passed through unchanged, state %s%s%s", why,
        static_cast<unsigned long long>(m.maskedFrames), static_cast<unsigned long long>(m.unmaskedFrames), stateName(m.state),
        m.cause[0] != '\0' ? ": " : "", m.cause);
    m.reset();
}

void FrameHookLayer::maskFallback(const char* cause, bool onFramePath)
{
    MaskSession& m = *m_mask;
    if (m.state == MaskState::FellBack) {
        return;  // logged once already
    }
    m.state = MaskState::FellBack;
    std::snprintf(m.cause, sizeof(m.cause), "%s", cause);
    const char* format = "Masking off for this session: %s; frames pass through unchanged";
    if (onFramePath) {
        m_log.write(format, m.cause);  // never waits on the frame path; the summary line repeats the cause
    } else {
        m_log.writeOutsideFrame(format, m.cause);
    }
}

FrameHookLayer::MaskStatus FrameHookLayer::maskStatus()
{
    MaskStatus status;
    status.mode = m_mode.load(std::memory_order_acquire);
    std::unique_lock<std::mutex> lock(m_maskMutex);
    status.state = m_mask->state;
    status.maskedFrames = m_mask->maskedFrames;
    status.unmaskedFrames = m_mask->unmaskedFrames + m_mask->lockMissFrames.load();
    status.lockMisses = m_mask->lockMisses.load();
    status.unmaskedReasons = m_mask->sessionReasons.load();
    std::snprintf(status.cause, sizeof(status.cause), "%s", m_mask->cause);
    status.meshUploads = m_mask->meshUploads;
    status.meshUploadRestarts = m_mask->uploadRestarts;
    status.meshVertices = m_mask->meshVertices;
    status.meshIndices = m_mask->meshIndices;
    lock.unlock();
    status.rigMasks = m_rigMasks;
    status.meshPublishes = m_meshStore->generation();
    MaskBoxValues box;
    for (int attempt = 0; attempt < 1000 && m_liveBox.publishes() > 0 && !m_liveBox.tryRead(box); ++attempt) {
        std::this_thread::yield();  // a publish in progress; not the frame path, so wait a little
    }
    for (int k = 0; k < 3; ++k) {
        status.boxCenterM[k] = box.centerM[k];
        status.boxSizeM[k] = box.sizeM[k];
        status.boxRotationDeg[k] = box.rotationDeg[k];
    }
    status.boxPublishes = m_liveBox.publishes();
    std::lock_guard<std::mutex> watcherLock(m_watcherMutex);
    status.boxReloads = m_watcher ? m_watcher->appliedChanges() : 0;
    status.rigReloads = m_rigWatcher ? m_rigWatcher->appliedChanges() : 0;
    return status;
}

// --- Swapchains ------------------------------------------------------------------------------

XrResult FrameHookLayer::createSwapchain(XrSession session, const XrSwapchainCreateInfo* createInfo, XrSwapchain* swapchain)
{
    const PFN_xrCreateSwapchain next = m_nextCreateSwapchain.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: handed out only when next exists
    }
    const XrResult result = next(session, createInfo, swapchain);
    if (XR_FAILED(result) || createInfo == nullptr || swapchain == nullptr) {
        return result;
    }
    try {
        registerSwapchain(session, *createInfo, *swapchain);
    } catch (...) {
        noteCaughtException(EntryPoint::CreateSwapchain);
        try {
            std::lock_guard<std::mutex> lock(m_maskMutex);
            if (m_mask->session == session) {
                maskFallback("registering a swapchain failed with an exception", false);
            }
        } catch (...) {
        }
    }
    return result;
}

void FrameHookLayer::registerSwapchain(XrSession session, const XrSwapchainCreateInfo& createInfo, XrSwapchain swapchain)
{
    std::lock_guard<std::mutex> lock(m_maskMutex);
    MaskSession& m = *m_mask;
    if (m.session == XR_NULL_HANDLE || m.session != session) {
        return;
    }
    MaskSession::Swapchain* slot = nullptr;
    for (MaskSession::Swapchain& candidate : m.swapchains) {
        if (candidate.handle == XR_NULL_HANDLE) {
            slot = &candidate;
            break;
        }
    }
    if (slot == nullptr) {
        if (!m.reportedSwapchainOverflow) {
            m.reportedSwapchainOverflow = true;
            m_log.writeOutsideFrame("More than %u swapchains in the session; the extra ones are not tracked, and a frame that uses one is not masked",
                MaskSession::kMaxSwapchains);
        }
        return;
    }
    *slot = MaskSession::Swapchain{};
    slot->handle = swapchain;

    const bool colour = (createInfo.usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 &&
                        (createInfo.usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0;
    if (!colour || m.state == MaskState::FellBack || !m.renderer) {
        return;  // depth and other swapchains are only tracked, never drawn into
    }

    // The images, enumerated by the layer itself (swapchain creation, not per frame).
    const PFN_xrEnumerateSwapchainImages enumerate = m_nextEnumerateSwapchainImages.load();
    uint32_t count = 0;
    XrResult result = enumerate(swapchain, 0, &count, nullptr);
    std::vector<SwapchainImageD3D11> images;
    if (XR_SUCCEEDED(result) && count > 0) {
        images.assign(count, SwapchainImageD3D11{XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR, nullptr, nullptr});
        result = enumerate(swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
    }
    if (XR_FAILED(result) || count == 0) {
        slot->refused = true;
        std::snprintf(slot->cause, sizeof(slot->cause), "xrEnumerateSwapchainImages failed (XrResult %d, %u images)", static_cast<int>(result), count);
        m_log.writeOutsideFrame("Swapchain not maskable: %s", slot->cause);
        return;
    }
    std::vector<void*> textures(count);
    for (uint32_t i = 0; i < count; ++i) {
        textures[i] = images[i].texture;
    }
    MaskSwapchainDesc desc;
    desc.format = createInfo.format;
    desc.width = createInfo.width;
    desc.height = createInfo.height;
    desc.arraySize = createInfo.arraySize;
    desc.sampleCount = createInfo.sampleCount;
    desc.mipCount = createInfo.mipCount;
    MaskRendererError error;
    if (!m.renderer->addSwapchain(handleKey(swapchain), desc, textures.data(), count, error)) {
        slot->refused = true;
        std::snprintf(slot->cause, sizeof(slot->cause), "swapchain format %lld %ux%u: %s", static_cast<long long>(createInfo.format), createInfo.width,
            createInfo.height, error.text);
        m_log.writeOutsideFrame("Swapchain not maskable (only a problem if the game submits it as an eye): %s", slot->cause);
        return;
    }
    slot->registered = true;
    m_log.writeOutsideFrame("Swapchain ready for masking: format %lld, %ux%u, array %u, %u images", static_cast<long long>(createInfo.format),
        createInfo.width, createInfo.height, createInfo.arraySize, count);
}

XrResult FrameHookLayer::destroySwapchain(XrSwapchain swapchain)
{
    const PFN_xrDestroySwapchain next = m_nextDestroySwapchain.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: handed out only when next exists
    }
    try {
        std::lock_guard<std::mutex> lock(m_maskMutex);
        MaskSession& m = *m_mask;
        for (MaskSession::Swapchain& slot : m.swapchains) {
            if (slot.handle != XR_NULL_HANDLE && slot.handle == swapchain) {
                if (slot.registered && m.renderer) {
                    m.renderer->removeSwapchain(handleKey(swapchain));
                }
                slot = MaskSession::Swapchain{};
                break;
            }
        }
        for (int e = 0; e < 2; ++e) {
            if (m.eyes[e].swapchain == swapchain) {
                m.eyes[e] = MaskSession::EyeTarget{};
            }
            if (m.drawn[e].swapchain == swapchain) {
                m.drawn[e] = MaskSession::Drawn{};
            }
        }
    } catch (...) {
        noteCaughtException(EntryPoint::DestroySwapchain);
    }
    return next(swapchain);
}

XrResult FrameHookLayer::acquireSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageAcquireInfo* acquireInfo, uint32_t* index)
{
    const PFN_xrAcquireSwapchainImage next = m_nextAcquireSwapchainImage.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: handed out only when next exists
    }
    const XrResult result = next(swapchain, acquireInfo, index);
    if (XR_FAILED(result) || index == nullptr) {
        return result;
    }
    try {
        // A blocking take: the acquired ring must see every acquire. Held only briefly
        // here; the game acquires and releases on its render thread, where draws run too.
        std::lock_guard<std::mutex> lock(m_maskMutex);
        for (MaskSession::Swapchain& slot : m_mask->swapchains) {
            if (slot.handle != XR_NULL_HANDLE && slot.handle == swapchain) {
                if (slot.count < MaskSession::kMaxAcquired) {
                    slot.acquired[(slot.head + slot.count) % MaskSession::kMaxAcquired] = *index;
                    ++slot.count;
                } else {
                    slot.trackingLost = true;  // which image a release gives back is unknown from here on
                }
                break;
            }
        }
    } catch (...) {
        noteCaughtException(EntryPoint::AcquireSwapchainImage);
    }
    return result;
}

XrResult FrameHookLayer::waitSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageWaitInfo* waitInfo)
{
    const PFN_xrWaitSwapchainImage next = m_nextWaitSwapchainImage.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: handed out only when next exists
    }
    const XrResult result = next(swapchain, waitInfo);
    if (result != XR_SUCCESS) {
        return result;  // XR_TIMEOUT_EXPIRED succeeds but waits for nothing; errors wait for nothing either
    }
    try {
        std::lock_guard<std::mutex> lock(m_maskMutex);
        for (MaskSession::Swapchain& slot : m_mask->swapchains) {
            if (slot.handle != XR_NULL_HANDLE && slot.handle == swapchain) {
                if (slot.waited < slot.count) {
                    ++slot.waited;  // waits come in acquire order: the oldest image not yet waited
                }
                break;
            }
        }
    } catch (...) {
        noteCaughtException(EntryPoint::WaitSwapchainImage);
    }
    return result;
}

XrResult FrameHookLayer::releaseSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo* releaseInfo)
{
    const PFN_xrReleaseSwapchainImage next = m_nextReleaseSwapchainImage.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: handed out only when next exists
    }
    // Draw while the game still owns the image: after the release the runtime may read it.
    bool tracked = false;
    try {
        tracked = maskBeforeRelease(swapchain);
    } catch (...) {
        noteCaughtException(EntryPoint::ReleaseSwapchainImage);
    }
    const XrResult result = next(swapchain, releaseInfo);
    // The image leaves the ring only once the runtime has it back.
    if (tracked) {
        try {
            afterRelease(swapchain, result);
        } catch (...) {
            noteCaughtException(EntryPoint::ReleaseSwapchainImage);
        }
    }
    return result;
}

bool FrameHookLayer::maskBeforeRelease(XrSwapchain swapchain)
{
    std::lock_guard<std::mutex> lock(m_maskMutex);
    MaskSession& m = *m_mask;
    MaskSession::Swapchain* slot = nullptr;
    for (MaskSession::Swapchain& candidate : m.swapchains) {
        if (candidate.handle != XR_NULL_HANDLE && candidate.handle == swapchain) {
            slot = &candidate;
            break;
        }
    }
    if (slot == nullptr || slot->count == 0) {
        return false;  // not tracked, or released without an acquire this layer saw
    }
    // The release gives back the oldest acquired image (OpenXR swapchain image order).
    // Peek only: it leaves the ring in afterRelease, once the release succeeded.
    const uint32_t imageIndex = slot->acquired[slot->head];

    if (m.state != MaskState::Armed && m.state != MaskState::On) {
        return true;
    }
    // The eyes this swapchain held in the previous frame's projection layer.
    MaskEyeDraw eyes[2];
    int eyeIndex[2] = {};
    uint32_t eyeCount = 0;
    for (int e = 0; e < 2; ++e) {
        if (m.eyes[e].valid && m.eyes[e].swapchain == swapchain) {
            eyeIndex[eyeCount++] = e;
        }
    }
    if (eyeCount == 0) {
        return true;  // not an eye swapchain (depth, a quad layer), or the first frame
    }
    if (slot->refused) {
        maskFallback(slot->cause, true);
        return true;
    }
    // Each of these leaves this frame unmasked; xrEndFrame sees nothing drawn.
    if (!slot->registered) {
        return true;
    }
    if (slot->trackingLost) {
        noteUnmasked(UnmaskedReason::SwapchainUntracked);
        return true;
    }
    if (slot->waited == 0) {
        noteUnmasked(UnmaskedReason::ImageNotWaited);  // the game may not own it yet: never draw
        return true;
    }
    if (!m.viewsValid) {
        noteUnmasked(UnmaskedReason::ViewsInvalid);
        return true;
    }
    const uint64_t frame = m.serial.load();
    if (m.viewsSerial != frame) {
        noteUnmasked(UnmaskedReason::ViewsStale);
        return true;
    }
    if (!m.anchorSet) {
        return true;
    }

    // A newer mesh (rig.json changed), uploaded in steps by the first draw of each frame
    // (at most maskUploadBytesPerFrame a frame, into GPU buffers the draws don't use) and
    // switched to by the first draw of the frame its last step runs in, so both eyes of
    // a frame use the same mesh. Each step runs under the store's lock, which is only
    // tried: when the watcher holds it, this frame keeps the mesh in use and does no
    // step. A mesh published between two steps starts the upload again. The store
    // checked the mesh in full when it was published; here only counts are checked.
    // No allocation, no waiting.
    if (m.meshSerial != frame) {
        m.meshSerial = frame;
        if (m.uploadGeneration != 0 || m_meshStore->latestGeneration() != m.meshGeneration) {
            bool uploadFailed = false;
            bool stepped = false;
            MaskRendererError meshError;
            const int64_t uploadStart = m_clock();
            m_meshStore->tryUse([&](const MaskMeshView& view, uint64_t generation) {
                if (generation == m.meshGeneration) {
                    m.uploadGeneration = 0;  // back to the mesh in use: nothing to upload
                    return;
                }
                stepped = true;
                if (generation != m.uploadGeneration) {
                    if (m.uploadGeneration != 0) {
                        ++m.uploadRestarts;
                        ++m.windowUploadRestarts;
                    }
                    m.uploadGeneration = 0;
                    MaskMeshData data;
                    data.positions = view.positions;
                    data.vertexCount = view.vertexCount;
                    data.indices = view.indices;
                    data.indexCount = view.indexCount;
                    data.alphas = view.alphas;
                    data.coreIndexCount = view.counts.coreIndices;
                    if (!m.renderer->beginMeshUpload(data, meshError)) {
                        uploadFailed = true;
                        return;
                    }
                    m.uploadGeneration = generation;
                }
                const MaskUploadStep step = m.renderer->stepMeshUpload(m_settings.maskUploadBytesPerFrame, meshError);
                if (step == MaskUploadStep::Failed) {
                    uploadFailed = true;
                } else if (step == MaskUploadStep::Ready) {
                    if (m.renderer->finishMeshUpload(meshError)) {
                        m.meshGeneration = generation;
                        m.meshVertices = view.vertexCount;
                        m.meshIndices = view.indexCount;
                        ++m.meshUploads;
                    } else {
                        uploadFailed = true;
                    }
                    m.uploadGeneration = 0;
                }
            });
            if (stepped) {
                const int64_t took = m_clock() - uploadStart;
                ++m.windowUploadSteps;
                m.windowUploadNsSum += took;
                m.windowUploadNsMax = took > m.windowUploadNsMax ? took : m.windowUploadNsMax;
            }
            if (uploadFailed) {
                m.uploadGeneration = 0;
                char cause[224];
                std::snprintf(cause, sizeof(cause), "the new mask mesh could not be uploaded: %s", meshError.text);
                maskFallback(cause, true);
                return true;
            }
        }
    }
    if (m.meshIndices == 0) {
        noteUnmasked(UnmaskedReason::NoMasks);  // every mask off or refused: the game's frame as it is
        return true;
    }

    // The live box, decided once per frame by its first draw, so both eyes always see the
    // same one. A publish in progress keeps the previous box for this whole frame; the
    // next frame reads again. Never waits or allocates.
    if (m.boxSerial != frame) {
        MaskBoxValues box;
        if (m_liveBox.tryRead(box)) {
            std::memcpy(m.liveFromStart.m, box.liveFromStart, sizeof(m.liveFromStart.m));
        }
        m.boxSerial = frame;
    }
    // Anchor space from mesh space: the anchor, then start box to live box.
    const mask::Mat4 spaceFromMesh = mask::multiply(mask::fromPose(m.anchor), m.liveFromStart);

    for (uint32_t k = 0; k < eyeCount; ++k) {
        const int e = eyeIndex[k];
        const MaskSession::EyeTarget& target = m.eyes[e];
        MaskEyeDraw& eye = eyes[k];
        eye.x = target.rect.offset.x;
        eye.y = target.rect.offset.y;
        eye.width = target.rect.extent.width;
        eye.height = target.rect.extent.height;
        eye.arraySlice = target.arrayIndex;
        const mask::Mat4 matrix = mask::clipFromMeshMatrix(m.eyeFov[e], m.eyePose[e], spaceFromMesh, m_maskSettings.nearM, m_maskSettings.farM);
        std::memcpy(eye.clipFromMesh, matrix.m, sizeof(eye.clipFromMesh));
    }

    const int64_t start = m_clock();
    MaskRendererError error;
    const bool drawnOk = m.renderer->draw(handleKey(swapchain), imageIndex, eyes, eyeCount, error);
    const int64_t took = m_clock() - start;
    ++m.windowDraws;
    m.windowDrawNsSum += took;
    m.windowDrawNsMax = took > m.windowDrawNsMax ? took : m.windowDrawNsMax;
    if (!drawnOk) {
        char cause[224];
        std::snprintf(cause, sizeof(cause), "the mask draw failed: %s", error.text);
        maskFallback(cause, true);
        return true;
    }
    for (uint32_t k = 0; k < eyeCount; ++k) {
        const int e = eyeIndex[k];
        MaskSession::Drawn& d = m.drawn[e];
        d.serial = frame;
        d.swapchain = swapchain;
        d.arrayIndex = m.eyes[e].arrayIndex;
        d.rect = m.eyes[e].rect;
        d.space = m.viewSpace;
        d.eyePose = m.eyePose[e];
    }
    return true;
}

void FrameHookLayer::afterRelease(XrSwapchain swapchain, XrResult result)
{
    std::lock_guard<std::mutex> lock(m_maskMutex);
    MaskSession& m = *m_mask;
    for (MaskSession::Swapchain& slot : m.swapchains) {
        if (slot.handle == XR_NULL_HANDLE || slot.handle != swapchain || slot.count == 0) {
            continue;
        }
        if (XR_SUCCEEDED(result)) {
            slot.head = (slot.head + 1) % MaskSession::kMaxAcquired;
            --slot.count;
            slot.waited -= slot.waited > 0 ? 1 : 0;
            return;
        }
        // The runtime kept or lost the image: which one the game holds from now on is
        // unknown, so never draw into this swapchain again, and nothing drawn for it counts.
        slot.trackingLost = true;
        for (int e = 0; e < 2; ++e) {
            if (m.drawn[e].swapchain == swapchain) {
                m.drawn[e] = MaskSession::Drawn{};
            }
        }
        char cause[128];
        std::snprintf(cause, sizeof(cause), "xrReleaseSwapchainImage failed (XrResult %d); the layer no longer knows which image the game holds",
            static_cast<int>(result));
        maskFallback(cause, true);
        return;
    }
}

// --- Views ------------------------------------------------------------------------------

XrResult FrameHookLayer::locateViews(XrSession session, const XrViewLocateInfo* viewLocateInfo, XrViewState* viewState, uint32_t viewCapacityInput,
    uint32_t* viewCountOutput, XrView* views)
{
    const PFN_xrLocateViews next = m_nextLocateViews.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: handed out only when next exists
    }
    const XrResult result = next(session, viewLocateInfo, viewState, viewCapacityInput, viewCountOutput, views);
    if (XR_FAILED(result) || viewLocateInfo == nullptr || viewState == nullptr || viewCountOutput == nullptr) {
        return result;
    }
    if (views == nullptr || viewCapacityInput == 0) {
        return result;  // the count query of the two-call idiom
    }
    try {
        // Never wait here: a draw may hold the lock. A miss keeps the older views, so
        // this frame's release sees them as stale and leaves the frame unmasked.
        std::unique_lock<std::mutex> lock(m_maskMutex, std::try_to_lock);
        MaskSession& m = *m_mask;
        if (!lock.owns_lock()) {
            m.lockMisses.fetch_add(1, std::memory_order_relaxed);
            m.windowLockMisses.fetch_add(1, std::memory_order_relaxed);
            noteUnmasked(UnmaskedReason::LockBusy);
            return result;
        }
        if (m.session == XR_NULL_HANDLE || m.session != session) {
            return result;
        }
        if (viewLocateInfo->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO || *viewCountOutput != 2 || viewCapacityInput < 2) {
            noteUnmasked(UnmaskedReason::LocateNotStereo);  // e.g. Varjo quad views
            return result;
        }
        // Only views in the space the game submits its projection layer in place the box
        // right. Others (a culling locate in another space, say) are ignored.
        if (m.projectionSpace != XR_NULL_HANDLE && viewLocateInfo->space != m.projectionSpace) {
            noteUnmasked(UnmaskedReason::LocateSpace);
            return result;
        }
        const XrViewStateFlags needed = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
        if ((viewState->viewStateFlags & needed) != needed) {
            m.viewsValid = false;  // tracking lost: no mask until the views are valid again
            return result;
        }
        m.viewsValid = true;
        m.viewsSerial = m.serial.load();
        m.viewSpace = viewLocateInfo->space;
        for (int e = 0; e < 2; ++e) {
            m.eyePose[e] = toPose(views[e].pose);
            m.eyeFov[e] = {views[e].fov.angleLeft, views[e].fov.angleRight, views[e].fov.angleUp, views[e].fov.angleDown};
        }
        if (!m.anchorSet && m.state != MaskState::FellBack) {
            // BoxAnchor::FirstHeadPose: the box sits relative to this first head pose, level.
            m.anchor = mask::levelHeadPose(m.eyePose[0], m.eyePose[1]);
            m.anchorSet = true;
            m_log.write("Box anchored at the first head pose: position %.3f, %.3f, %.3f m in the game's space", m.anchor.position.x, m.anchor.position.y,
                m.anchor.position.z);
        }
    } catch (...) {
        noteCaughtException(EntryPoint::LocateViews);
    }
    return result;
}

// --- Unmasked frames ----------------------------------------------------------------------

const char* FrameHookLayer::unmaskedReasonName(uint32_t bit)
{
    switch (bit) {
    case UnmaskedReason::NotDrawn:
        return "not_drawn";
    case UnmaskedReason::NoProjectionLayer:
        return "no_projection_layer";
    case UnmaskedReason::ViewCount:
        return "view_count_not_2";
    case UnmaskedReason::TooManyLayers:
        return "too_many_layers";
    case UnmaskedReason::ViewsInvalid:
        return "views_invalid";
    case UnmaskedReason::LocateNotStereo:
        return "locate_not_stereo";
    case UnmaskedReason::LocateSpace:
        return "locate_space";
    case UnmaskedReason::ViewsStale:
        return "views_stale";
    case UnmaskedReason::LockBusy:
        return "lock_busy";
    case UnmaskedReason::NoMasks:
        return "no_masks";
    case UnmaskedReason::ImageNotWaited:
        return "image_not_waited";
    case UnmaskedReason::SwapchainUntracked:
        return "swapchain_untracked";
    default:
        return "?";
    }
}

void FrameHookLayer::noteUnmasked(uint32_t reasons) noexcept
{
    m_mask->frameReasons.fetch_or(reasons, std::memory_order_relaxed);
}

// The frame went down unmasked for these reasons: into the window, and each reason's
// first time in the session into the log. Lock-free; never allocates or waits.
void FrameHookLayer::recordUnmaskedReasons(uint32_t reasons) noexcept
{
    MaskSession& m = *m_mask;
    m.windowReasons.fetch_or(reasons, std::memory_order_relaxed);
    const uint32_t fresh = reasons & ~m.sessionReasons.fetch_or(reasons, std::memory_order_relaxed);
    for (uint32_t k = 0; k < UnmaskedReason::Count; ++k) {
        const uint32_t bit = 1u << k;
        if ((fresh & bit) != 0) {
            try {
                m_log.write("Frame not masked: %s (first time this session; the mask summary line names each second's reasons)", unmaskedReasonName(bit));
            } catch (...) {
            }
        }
    }
}

namespace
{
// "a,b,c" into a fixed buffer, or "-" for none.
void formatReasons(uint32_t reasons, char* out, size_t size)
{
    size_t used = 0;
    out[0] = '\0';
    for (uint32_t k = 0; k < FrameHookLayer::UnmaskedReason::Count && used + 1 < size; ++k) {
        const uint32_t bit = 1u << k;
        if ((reasons & bit) != 0) {
            const int n = std::snprintf(out + used, size - used, "%s%s", used > 0 ? "," : "", FrameHookLayer::unmaskedReasonName(bit));
            if (n < 0) {
                break;
            }
            used += static_cast<size_t>(n);
        }
    }
    if (used == 0) {
        std::snprintf(out, size, "-");
    }
}
}  // namespace

// --- Frame end ------------------------------------------------------------------------------

const XrFrameEndInfo* FrameHookLayer::prepareSubmit(XrSession session, const XrFrameEndInfo* frameEndInfo)
{
    MaskSession& m = *m_mask;
    if (frameEndInfo == nullptr) {
        return frameEndInfo;
    }
    // Releases from here on belong to the next frame, whether or not the lock is free.
    const uint64_t frame = m.serial.fetch_add(1);
    const uint32_t frameReasons = m.frameReasons.exchange(0, std::memory_order_relaxed);

    // Never wait on the frame path: a draw may hold the lock. A miss sends the game's frame.
    std::unique_lock<std::mutex> lock(m_maskMutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        m.lockMisses.fetch_add(1, std::memory_order_relaxed);
        m.windowLockMisses.fetch_add(1, std::memory_order_relaxed);
        m.lockMissFrames.fetch_add(1, std::memory_order_relaxed);
        m.windowLockMissFrames.fetch_add(1, std::memory_order_relaxed);
        recordUnmaskedReasons(frameReasons | UnmaskedReason::LockBusy);
        return frameEndInfo;
    }
    if (m.session == XR_NULL_HANDLE || m.session != session) {
        return frameEndInfo;
    }
    ++m.windowFrames;
    const bool active = m.state == MaskState::Armed || m.state == MaskState::On;
    auto unmasked = [&](uint32_t reasons) {
        ++m.unmaskedFrames;
        if (active) {
            recordUnmaskedReasons(reasons != 0 ? reasons : static_cast<uint32_t>(UnmaskedReason::NotDrawn));
        }
        return frameEndInfo;
    };

    // The game's first projection layer: the one the mask goes into.
    uint32_t projectionIndex = frameEndInfo->layerCount;
    for (uint32_t i = 0; i < frameEndInfo->layerCount && frameEndInfo->layers != nullptr; ++i) {
        if (frameEndInfo->layers[i] != nullptr && frameEndInfo->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            projectionIndex = i;
            break;
        }
    }
    if (projectionIndex == frameEndInfo->layerCount) {
        return unmasked(frameReasons | UnmaskedReason::NoProjectionLayer);  // keep the layout learned so far
    }
    const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(frameEndInfo->layers[projectionIndex]);
    if (projection->viewCount != 2 || projection->views == nullptr) {
        for (int e = 0; e < 2; ++e) {
            m.eyes[e] = MaskSession::EyeTarget{};
        }
        return unmasked(frameReasons | UnmaskedReason::ViewCount);
    }

    // Was each eye drawn this frame, with exactly the layout and space the game submits?
    bool masked = active;
    uint32_t reasons = frameReasons;
    bool poseMismatch = false;
    const float poseMatchM = m_maskSettings.poseMatchMm * 0.001f;
    const float poseMatchRad = m_maskSettings.poseMatchDeg * 3.14159265f / 180.0f;
    for (int e = 0; e < 2; ++e) {
        const XrCompositionLayerProjectionView& view = projection->views[e];
        const MaskSession::Drawn& d = m.drawn[e];
        const bool drawnHere = d.serial == frame && d.swapchain == view.subImage.swapchain && d.arrayIndex == view.subImage.imageArrayIndex &&
                               sameRect(d.rect, view.subImage.imageRect);
        if (drawnHere && d.space != projection->space) {
            reasons |= UnmaskedReason::LocateSpace;  // drawn with views in another space: this frame only
            masked = false;
        }
        masked = masked && drawnHere;
        if (drawnHere) {
            float positionM = 0.0f;
            float angleRad = 0.0f;
            mask::poseDifference(d.eyePose, toPose(view.pose), positionM, angleRad);
            poseMismatch = poseMismatch || positionM > poseMatchM || angleRad > poseMatchRad;
        }
        // The layout for the next frame's releases.
        m.eyes[e].valid = true;
        m.eyes[e].swapchain = view.subImage.swapchain;
        m.eyes[e].arrayIndex = view.subImage.imageArrayIndex;
        m.eyes[e].rect = view.subImage.imageRect;
    }
    m.projectionSpace = projection->space;  // the space the next frame's views must be located in
    if (poseMismatch) {
        ++m.windowPoseMismatch;
    }

    if (active) {
        // An eye swapchain the renderer can't draw into ends masking now, not at its next release.
        for (int e = 0; e < 2 && m.state != MaskState::FellBack; ++e) {
            for (const MaskSession::Swapchain& slot : m.swapchains) {
                if (slot.handle != XR_NULL_HANDLE && slot.handle == m.eyes[e].swapchain && slot.refused) {
                    maskFallback(slot.cause, true);
                    masked = false;
                    break;
                }
            }
        }
    }
    if (masked && frameEndInfo->layerCount > MaskSession::kMaxLayers) {
        masked = false;
        reasons |= UnmaskedReason::TooManyLayers;
    }
    if (!masked) {
        return unmasked(reasons);
    }

    // The masked frame: copies in layer-owned storage; the game's structs stay untouched.
    for (uint32_t i = 0; i < frameEndInfo->layerCount; ++i) {
        m.submitLayers[i] = frameEndInfo->layers[i];
    }
    m.submitProjection = *projection;
    m.submitProjection.layerFlags |= XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
    m.submitLayers[projectionIndex] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&m.submitProjection);
    m.submitInfo = *frameEndInfo;
    m.submitInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
    m.submitInfo.layers = m.submitLayers;

    ++m.maskedFrames;
    ++m.windowMasked;
    if (m.state != MaskState::On) {
        m.state = MaskState::On;
        m_log.write("Masking on: first masked frame submitted with ALPHA_BLEND and source alpha (box anchor %s)", toString(m_maskSettings.anchor));
    }
    return &m.submitInfo;
}

void FrameHookLayer::writeMaskSummary()
{
    MaskSession& m = *m_mask;
    // Never wait on the frame path: on a miss this window's counts roll into the next one.
    std::unique_lock<std::mutex> lock(m_maskMutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        m.lockMisses.fetch_add(1, std::memory_order_relaxed);
        m.windowLockMisses.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    MaskTiming gpu;
    if (m.renderer && m.state != MaskState::Inactive) {
        m.renderer->takeTiming(gpu);  // accumulators only, under the lock draw() runs under
    }
    const uint32_t lockMissFrames = m.windowLockMissFrames.exchange(0, std::memory_order_relaxed);
    const uint32_t lockMisses = m.windowLockMisses.exchange(0, std::memory_order_relaxed);
    char reasons[160];
    formatReasons(m.windowReasons.exchange(0, std::memory_order_relaxed), reasons, sizeof(reasons));
    const double drawMeanMs = m.windowDraws > 0 ? static_cast<double>(m.windowDrawNsSum) / m.windowDraws / 1.0e6 : 0.0;
    // The mesh upload's own part, only in windows that had one (rig.json changed): its
    // CPU time is on top of the draw's in those frames (SR-07 counts both).
    char upload[200] = "";
    if (m.windowUploadSteps > 0 || gpu.uploadGpuSamples > 0) {
        std::snprintf(upload, sizeof(upload), " | mesh upload steps %u restarts %u cpu ms mean %.4f max %.4f gpu ms mean %.4f max %.4f (%u)",
            m.windowUploadSteps, m.windowUploadRestarts,
            m.windowUploadSteps > 0 ? static_cast<double>(m.windowUploadNsSum) / m.windowUploadSteps / 1.0e6 : 0.0,
            static_cast<double>(m.windowUploadNsMax) / 1.0e6, gpu.uploadGpuMeanMs, gpu.uploadGpuMaxMs, gpu.uploadGpuSamples);
    }
    m_log.write("mask %s | masked %u of %u frames | unmasked because %s | draw cpu ms mean %.4f max %.4f | gpu ms mean %.4f max %.4f (%u) | "
                "pose mismatch %u | lock misses %u%s%s%s",
        stateName(m.state), m.windowMasked, m.windowFrames + lockMissFrames, reasons, drawMeanMs, static_cast<double>(m.windowDrawNsMax) / 1.0e6,
        gpu.gpuMeanMs, gpu.gpuMaxMs, gpu.gpuSamples, m.windowPoseMismatch, lockMisses, upload, m.cause[0] != '\0' ? " | cause: " : "", m.cause);
    m.windowFrames = 0;
    m.windowMasked = 0;
    m.windowDraws = 0;
    m.windowPoseMismatch = 0;
    m.windowDrawNsSum = 0;
    m.windowDrawNsMax = 0;
    m.windowUploadSteps = 0;
    m.windowUploadRestarts = 0;
    m.windowUploadNsSum = 0;
    m.windowUploadNsMax = 0;
}
}  // namespace srxr
