#pragma once

// FrameHookLayer's masking state (mode mask; FrameHookMasking.cpp). Internal to the
// FrameHook sources: FrameHookLayer.h only forward-declares it.
//
// Everything here is sized when the layer is constructed or when the session and its
// swapchains are created; the per-frame hooks only read and write fixed fields.

#include "FrameHookLayer.h"
#include "MaskGeometry.h"
#include "MaskMath.h"
#include "MaskRenderer.h"

#include <memory>

namespace srxr
{
struct FrameHookLayer::MaskSession {
    static constexpr uint32_t kMaxSwapchains = 16;  // swapchains tracked per session; more are passed through unmasked
    static constexpr uint32_t kMaxAcquired = 8;     // images one swapchain may hold acquired at once
    static constexpr uint32_t kMaxLayers = 16;      // composition layers in one masked frame; more: the frame goes unmasked

    struct Swapchain {
        XrSwapchain handle = XR_NULL_HANDLE;
        bool registered = false;    // the renderer can draw into it
        bool refused = false;       // a colour swapchain the renderer can't draw into (cause says why)
        bool trackingLost = false;  // more images acquired than kMaxAcquired: which one is released is unknown
        char cause[192] = {};
        uint32_t acquired[kMaxAcquired] = {};  // acquired image indices, oldest first (a ring)
        uint32_t head = 0;
        uint32_t count = 0;
    };

    // Where one eye sits: the projection layer view's sub-image.
    struct EyeTarget {
        bool valid = false;
        XrSwapchain swapchain = XR_NULL_HANDLE;
        uint32_t arrayIndex = 0;
        XrRect2Di rect{};
    };

    // What the layer drew for one eye, and in which frame.
    struct Drawn {
        uint64_t serial = 0;  // the frame it was drawn in; 0: never
        XrSwapchain swapchain = XR_NULL_HANDLE;
        uint32_t arrayIndex = 0;
        XrRect2Di rect{};
        detection::Pose eyePose;  // the eye pose it was drawn with
    };

    XrSession session = XR_NULL_HANDLE;
    MaskState state = MaskState::Inactive;
    char cause[192] = {};
    std::unique_ptr<MaskRenderer> renderer;
    detection::Mesh mesh;  // the box, in anchor space

    Swapchain swapchains[kMaxSwapchains];
    bool reportedSwapchainOverflow = false;

    // The latest stereo views the game located this frame.
    bool viewsValid = false;
    XrSpace viewSpace = XR_NULL_HANDLE;
    detection::Pose eyePose[2];
    mask::Fov eyeFov[2];

    // Anchor space to the game's reference space (BoxAnchor). Identity for ReferenceSpace.
    bool anchorSet = false;
    detection::Pose anchor;

    EyeTarget eyes[2];  // learned from the previous xrEndFrame
    Drawn drawn[2];
    uint64_t serial = 1;  // the frame in progress; advanced by each xrEndFrame

    // The masked frame info, in storage the layer owns (the game's structs are const).
    XrFrameEndInfo submitInfo{};
    XrCompositionLayerProjection submitProjection{};
    const XrCompositionLayerBaseHeader* submitLayers[kMaxLayers] = {};

    // Counters: the session's, and the current summary window's.
    uint64_t maskedFrames = 0;
    uint64_t unmaskedFrames = 0;
    uint32_t windowFrames = 0;
    uint32_t windowMasked = 0;
    uint32_t windowDraws = 0;
    uint32_t windowPoseMismatch = 0;
    int64_t windowDrawNsSum = 0;
    int64_t windowDrawNsMax = 0;

    // Back to the state before a session, keeping the mesh's capacity.
    void reset()
    {
        session = XR_NULL_HANDLE;
        state = MaskState::Inactive;
        cause[0] = '\0';
        renderer.reset();
        mesh.clear();
        for (Swapchain& swapchain : swapchains) {
            swapchain = Swapchain{};
        }
        reportedSwapchainOverflow = false;
        viewsValid = false;
        viewSpace = XR_NULL_HANDLE;
        anchorSet = false;
        anchor = detection::identityPose();
        for (int e = 0; e < 2; ++e) {
            eyes[e] = EyeTarget{};
            drawn[e] = Drawn{};
        }
        serial = 1;
        maskedFrames = 0;
        unmaskedFrames = 0;
        windowFrames = 0;
        windowMasked = 0;
        windowDraws = 0;
        windowPoseMismatch = 0;
        windowDrawNsSum = 0;
        windowDrawNsMax = 0;
    }
};
}  // namespace srxr
