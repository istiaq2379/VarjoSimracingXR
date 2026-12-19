// FrameHook masking (M3 "First hole in iRacing", build step 3, IT-03; SR-01, SR-07,
// SR-11, SR-14; IF-01, IF-02). Mode mask only: in modes passthrough and off none of
// these hooks is handed out, and the layer behaves exactly as in M2.
//
// Route: alpha in the game frame (pipeline.json "alpha_in_game_frame", the plan's first
// route to try). One box from the mask settings is cut into the game's own swapchain
// images: alpha 0 inside it, colour untouched; the frame goes to the runtime with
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
// Which views. xrLocateViews is hooked: its latest stereo result before the release
// is the pose and field of view the game rendered with. xrEndFrame compares them with
// the views the game submits; a difference (more than 1 mm or 0.1 degrees) is counted
// as "pose mismatch" in the mask summary line, the sign of a game that locates the next
// frame's views before it releases this frame's image (the mask would lag the image).
//
// Errors (SR-11): anything that stops the mask from being right turns masking off for
// the rest of the session with the cause logged once (and shown in every mask summary
// line): no D3D11 graphics binding, ALPHA_BLEND not offered, the renderer failing to
// start or to draw, a projection swapchain the renderer can't draw into, views located
// in another space than the one the game submits, or the runtime refusing a masked
// frame (the game's own frame is then sent instead). The game's frame then passes
// through unchanged, and the game's calls always get the downstream result.

#include "FrameHookMasking.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <exception>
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

// Views the mask was drawn with and views the game submitted count as the same within this.
constexpr float kPoseMatchM = 0.001f;
constexpr float kPoseMatchRad = 0.1f * 3.14159265f / 180.0f;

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
    m_nextReleaseSwapchainImage.store(nullptr, std::memory_order_release);
    m_nextLocateViews.store(nullptr, std::memory_order_release);
    m_nextEnumerateEnvironmentBlendModes.store(nullptr, std::memory_order_release);
}

LayerMode FrameHookLayer::configureMasking(PFN_xrGetInstanceProcAddr next, XrInstance instance) noexcept
{
    clearMaskHooks();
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

        m_nextCreateSession.store(resolveMask<PFN_xrCreateSession>(next, instance, "xrCreateSession"));
        m_nextDestroySession.store(resolveMask<PFN_xrDestroySession>(next, instance, "xrDestroySession"));
        m_nextCreateSwapchain.store(resolveMask<PFN_xrCreateSwapchain>(next, instance, "xrCreateSwapchain"));
        m_nextDestroySwapchain.store(resolveMask<PFN_xrDestroySwapchain>(next, instance, "xrDestroySwapchain"));
        m_nextEnumerateSwapchainImages.store(resolveMask<PFN_xrEnumerateSwapchainImages>(next, instance, "xrEnumerateSwapchainImages"));
        m_nextAcquireSwapchainImage.store(resolveMask<PFN_xrAcquireSwapchainImage>(next, instance, "xrAcquireSwapchainImage"));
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
            "xrReleaseSwapchainImage and xrLocateViews; masking starts with a D3D11 session, from its second frame");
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

    // The box, in anchor space (MaskSettings: pose and size, never numbers in code).
    const MaskSettings& s = m_maskSettings;
    detection::Box box;
    box.pose.orientation = mask::fromYawPitchRollDeg(s.boxRotationDeg[0], s.boxRotationDeg[1], s.boxRotationDeg[2]);
    box.pose.position = {s.boxCenterM[0], s.boxCenterM[1], s.boxCenterM[2]};
    box.halfExtents = {0.5f * s.boxSizeM[0], 0.5f * s.boxSizeM[1], 0.5f * s.boxSizeM[2]};
    detection::reserve(m.mesh, detection::boxMeshSize());
    if (!detection::appendBox(m.mesh, box)) {
        maskFallback("the box in the mask settings is not a valid box", false);
        return;
    }
    m.anchor = detection::identityPose();
    m.anchorSet = s.anchor == BoxAnchor::ReferenceSpace;

    m.renderer = m_settings.makeMaskRenderer ? m_settings.makeMaskRenderer() : nullptr;
    if (!m.renderer) {
        maskFallback("no mask renderer for this platform", false);
        return;
    }
    static_assert(sizeof(detection::Vec3) == 3 * sizeof(float), "the mesh positions are packed floats");
    MaskSessionDesc desc;
    desc.nativeDevice = device;
    desc.positions = reinterpret_cast<const float*>(m.mesh.positions.data());
    desc.vertexCount = static_cast<uint32_t>(m.mesh.positions.size());
    desc.indices = m.mesh.indices.data();
    desc.indexCount = static_cast<uint32_t>(m.mesh.indices.size());
    desc.forceAlphaOne = s.forceAlphaOne;
    MaskRendererError error;
    if (!m.renderer->startSession(desc, error)) {
        char cause[224];
        std::snprintf(cause, sizeof(cause), "the mask renderer did not start: %s", error.text);
        maskFallback(cause, false);
        return;
    }
    m_log.writeOutsideFrame("Masking armed: D3D11 session, ALPHA_BLEND offered, box mesh %u vertices %u indices, anchor %s, force_alpha_one %s",
        desc.vertexCount, desc.indexCount, toString(s.anchor), s.forceAlphaOne ? "true" : "false");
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
    std::lock_guard<std::mutex> lock(m_maskMutex);
    status.state = m_mask->state;
    status.maskedFrames = m_mask->maskedFrames;
    status.unmaskedFrames = m_mask->unmaskedFrames;
    std::snprintf(status.cause, sizeof(status.cause), "%s", m_mask->cause);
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

XrResult FrameHookLayer::releaseSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo* releaseInfo)
{
    const PFN_xrReleaseSwapchainImage next = m_nextReleaseSwapchainImage.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: handed out only when next exists
    }
    // Draw while the game still owns the image: after the release the runtime may read it.
    try {
        maskBeforeRelease(swapchain);
    } catch (...) {
        noteCaughtException(EntryPoint::ReleaseSwapchainImage);
    }
    return next(swapchain, releaseInfo);
}

void FrameHookLayer::maskBeforeRelease(XrSwapchain swapchain)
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
        return;  // not tracked, or released without an acquire this layer saw
    }
    // The release gives back the oldest acquired image (OpenXR swapchain image order).
    const uint32_t imageIndex = slot->acquired[slot->head];
    slot->head = (slot->head + 1) % MaskSession::kMaxAcquired;
    --slot->count;

    if (m.state != MaskState::Armed && m.state != MaskState::On) {
        return;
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
        return;  // not an eye swapchain (depth, a quad layer), or the first frame
    }
    if (slot->refused) {
        maskFallback(slot->cause, true);
        return;
    }
    if (!slot->registered || slot->trackingLost || !m.viewsValid || !m.anchorSet) {
        return;  // this frame goes unmasked; xrEndFrame sees nothing drawn
    }

    for (uint32_t k = 0; k < eyeCount; ++k) {
        const int e = eyeIndex[k];
        const MaskSession::EyeTarget& target = m.eyes[e];
        MaskEyeDraw& eye = eyes[k];
        eye.x = target.rect.offset.x;
        eye.y = target.rect.offset.y;
        eye.width = target.rect.extent.width;
        eye.height = target.rect.extent.height;
        eye.arraySlice = target.arrayIndex;
        const mask::Mat4 matrix = mask::clipFromMesh(m.eyeFov[e], m.eyePose[e], m.anchor, m_maskSettings.nearM, m_maskSettings.farM);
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
        return;
    }
    for (uint32_t k = 0; k < eyeCount; ++k) {
        const int e = eyeIndex[k];
        MaskSession::Drawn& d = m.drawn[e];
        d.serial = m.serial;
        d.swapchain = swapchain;
        d.arrayIndex = m.eyes[e].arrayIndex;
        d.rect = m.eyes[e].rect;
        d.eyePose = m.eyePose[e];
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
    if (XR_FAILED(result) || viewLocateInfo == nullptr || viewState == nullptr || viewCountOutput == nullptr || views == nullptr ||
        viewCapacityInput < 2 || *viewCountOutput != 2 || viewLocateInfo->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) {
        return result;
    }
    try {
        const XrViewStateFlags needed = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
        std::lock_guard<std::mutex> lock(m_maskMutex);
        MaskSession& m = *m_mask;
        if (m.session == XR_NULL_HANDLE || m.session != session) {
            return result;
        }
        if ((viewState->viewStateFlags & needed) != needed) {
            m.viewsValid = false;  // tracking lost: no mask until the views are valid again
            return result;
        }
        m.viewsValid = true;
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

// --- Frame end ------------------------------------------------------------------------------

const XrFrameEndInfo* FrameHookLayer::prepareSubmit(XrSession session, const XrFrameEndInfo* frameEndInfo)
{
    std::lock_guard<std::mutex> lock(m_maskMutex);
    MaskSession& m = *m_mask;
    if (m.session == XR_NULL_HANDLE || m.session != session || frameEndInfo == nullptr) {
        return frameEndInfo;
    }
    const uint64_t frame = m.serial++;  // releases from here on belong to the next frame
    ++m.windowFrames;

    // The game's first projection layer: the one the mask goes into.
    uint32_t projectionIndex = frameEndInfo->layerCount;
    for (uint32_t i = 0; i < frameEndInfo->layerCount && frameEndInfo->layers != nullptr; ++i) {
        if (frameEndInfo->layers[i] != nullptr && frameEndInfo->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            projectionIndex = i;
            break;
        }
    }
    if (projectionIndex == frameEndInfo->layerCount) {
        ++m.unmaskedFrames;
        return frameEndInfo;  // nothing to mask this frame; keep the layout learned so far
    }
    const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(frameEndInfo->layers[projectionIndex]);
    if (projection->viewCount != 2 || projection->views == nullptr) {
        for (int e = 0; e < 2; ++e) {
            m.eyes[e] = MaskSession::EyeTarget{};
        }
        ++m.unmaskedFrames;
        return frameEndInfo;
    }

    // Was each eye drawn this frame, with exactly the layout the game submits?
    bool masked = m.state == MaskState::Armed || m.state == MaskState::On;
    bool poseMismatch = false;
    for (int e = 0; e < 2; ++e) {
        const XrCompositionLayerProjectionView& view = projection->views[e];
        const MaskSession::Drawn& d = m.drawn[e];
        const bool drawnHere = d.serial == frame && d.swapchain == view.subImage.swapchain && d.arrayIndex == view.subImage.imageArrayIndex &&
                               sameRect(d.rect, view.subImage.imageRect);
        masked = masked && drawnHere;
        if (drawnHere) {
            float positionM = 0.0f;
            float angleRad = 0.0f;
            mask::poseDifference(d.eyePose, toPose(view.pose), positionM, angleRad);
            poseMismatch = poseMismatch || positionM > kPoseMatchM || angleRad > kPoseMatchRad;
        }
        // The layout for the next frame's releases.
        m.eyes[e].valid = true;
        m.eyes[e].swapchain = view.subImage.swapchain;
        m.eyes[e].arrayIndex = view.subImage.imageArrayIndex;
        m.eyes[e].rect = view.subImage.imageRect;
    }
    if (poseMismatch) {
        ++m.windowPoseMismatch;
    }

    if (m.state == MaskState::Armed || m.state == MaskState::On) {
        // The box lives in the space the game locates its views in; it is only right if
        // the game submits in that space too.
        if (m.viewsValid && m.viewSpace != projection->space) {
            maskFallback("the game locates its views in another space than it submits them in; M3 can't place the box", true);
            masked = false;
        }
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

    if (!masked || frameEndInfo->layerCount > MaskSession::kMaxLayers) {
        ++m.unmaskedFrames;
        return frameEndInfo;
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
    std::lock_guard<std::mutex> lock(m_maskMutex);
    MaskSession& m = *m_mask;
    MaskTiming gpu;
    if (m.renderer && m.state != MaskState::Inactive) {
        m.renderer->takeTiming(gpu);
    }
    const double drawMeanMs = m.windowDraws > 0 ? static_cast<double>(m.windowDrawNsSum) / m.windowDraws / 1.0e6 : 0.0;
    m_log.write("mask %s | masked %u of %u frames | draw cpu ms mean %.4f max %.4f | gpu ms mean %.4f max %.4f (%u) | pose mismatch %u%s%s",
        stateName(m.state), m.windowMasked, m.windowFrames, drawMeanMs, static_cast<double>(m.windowDrawNsMax) / 1.0e6, gpu.gpuMeanMs, gpu.gpuMaxMs,
        gpu.gpuSamples, m.windowPoseMismatch, m.cause[0] != '\0' ? " | cause: " : "", m.cause);
    m.windowFrames = 0;
    m.windowMasked = 0;
    m.windowDraws = 0;
    m.windowPoseMismatch = 0;
    m.windowDrawNsSum = 0;
    m.windowDrawNsMax = 0;
}
}  // namespace srxr
