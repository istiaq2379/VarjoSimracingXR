#pragma once

// FrameHookLayer's masking state (mode mask; FrameHookMasking.cpp). Internal to the
// FrameHook sources: FrameHookLayer.h only forward-declares it.
//
// Everything here is sized when the layer is constructed or when the session and its
// swapchains are created; the per-frame hooks only read and write fixed fields.

#include "FrameHookLayer.h"
#include "LayerMasks.h"
#include "MaskGeometry.h"
#include "MaskMath.h"
#include "MaskRenderer.h"

#include <atomic>
#include <memory>
#include <vector>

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
        bool trackingLost = false;  // too many acquired, or a release failed: which image is released is unknown
        char cause[192] = {};
        uint32_t acquired[kMaxAcquired] = {};  // acquired image indices, oldest first (a ring)
        uint32_t head = 0;
        uint32_t count = 0;   // acquired, not yet released
        uint32_t waited = 0;  // of those, the oldest ones the game has waited on (waits come in acquire order)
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
        XrSpace space = XR_NULL_HANDLE;  // the space of the views it was drawn with
        detection::Pose eyePose;         // the eye pose it was drawn with
    };

    XrSession session = XR_NULL_HANDLE;
    MaskState state = MaskState::Inactive;
    char cause[192] = {};
    std::unique_ptr<MaskRenderer> renderer;
    // The mesh the renderer draws (FrameHookLayer::m_meshStore's generation it came from),
    // latched by the first draw of each frame, so both eyes of a frame use the same mesh.
    uint64_t meshGeneration = 0;
    uint64_t meshSerial = 0;  // the frame the mesh was last checked in; 0: not yet
    uint32_t meshVertices = 0;
    uint32_t meshIndices = 0;  // 0: no mask to draw (frames go unmasked, reason no_masks)
    uint64_t meshUploads = 0;  // new meshes switched to this session
    // The mesh being uploaded in steps (MaskRenderer::beginMeshUpload); 0: none.
    uint64_t uploadGeneration = 0;
    uint64_t uploadRestarts = 0;  // uploads dropped for a newer mesh this session

    Swapchain swapchains[kMaxSwapchains];
    bool reportedSwapchainOverflow = false;

    // The latest stereo views the game located, in the previous projection layer's space.
    bool viewsValid = false;
    uint64_t viewsSerial = 0;  // the frame they were located in
    XrSpace viewSpace = XR_NULL_HANDLE;
    detection::Pose eyePose[2];
    mask::Fov eyeFov[2];

    // Anchor space to the game's reference space (BoxAnchor). Identity for ReferenceSpace.
    bool anchorSet = false;
    detection::Pose anchor;

    // The live box, latched by the first draw of each frame (LiveMaskBox.h): both eyes
    // of a frame use the same box. Identity: the box the mesh was built from.
    uint64_t boxSerial = 0;  // the frame liveFromStart was latched in; 0: not yet
    mask::Mat4 liveFromStart;

    EyeTarget eyes[2];  // learned from the previous xrEndFrame
    XrSpace projectionSpace = XR_NULL_HANDLE;  // the previous projection layer's space
    Drawn drawn[2];
    // The frame in progress; advanced by each xrEndFrame before it tries the lock, so a
    // missed lock can never let an older frame's draw count for a newer frame.
    std::atomic<uint64_t> serial{1};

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
    uint32_t windowUploadSteps = 0;  // frames that ran an upload step
    uint32_t windowUploadRestarts = 0;
    int64_t windowUploadNsSum = 0;
    int64_t windowUploadNsMax = 0;

    // Lock-free counters: written where the mask lock may be missed.
    std::atomic<uint32_t> frameReasons{0};     // UnmaskedReason bits noted in the frame in progress
    std::atomic<uint32_t> windowReasons{0};    // bits of the window's unmasked frames
    std::atomic<uint32_t> sessionReasons{0};   // bits seen this session (each is logged once)
    std::atomic<uint32_t> windowLockMisses{0};
    std::atomic<uint32_t> windowLockMissFrames{0};  // frames sent unchanged because xrEndFrame missed the lock
    std::atomic<uint64_t> lockMisses{0};
    std::atomic<uint64_t> lockMissFrames{0};

    // Back to the state before a session.
    void reset()
    {
        session = XR_NULL_HANDLE;
        state = MaskState::Inactive;
        cause[0] = '\0';
        renderer.reset();
        meshGeneration = 0;
        meshSerial = 0;
        meshVertices = 0;
        meshIndices = 0;
        meshUploads = 0;
        uploadGeneration = 0;
        uploadRestarts = 0;
        for (Swapchain& swapchain : swapchains) {
            swapchain = Swapchain{};
        }
        reportedSwapchainOverflow = false;
        viewsValid = false;
        viewsSerial = 0;
        viewSpace = XR_NULL_HANDLE;
        projectionSpace = XR_NULL_HANDLE;
        anchorSet = false;
        anchor = detection::identityPose();
        boxSerial = 0;
        liveFromStart = mask::Mat4{};
        for (int e = 0; e < 2; ++e) {
            eyes[e] = EyeTarget{};
            drawn[e] = Drawn{};
        }
        serial.store(1);
        maskedFrames = 0;
        unmaskedFrames = 0;
        windowFrames = 0;
        windowMasked = 0;
        windowDraws = 0;
        windowPoseMismatch = 0;
        windowDrawNsSum = 0;
        windowDrawNsMax = 0;
        windowUploadSteps = 0;
        windowUploadRestarts = 0;
        windowUploadNsSum = 0;
        windowUploadNsMax = 0;
        frameReasons.store(0);
        windowReasons.store(0);
        sessionReasons.store(0);
        windowLockMisses.store(0);
        windowLockMissFrames.store(0);
        lockMisses.store(0);
        lockMissFrames.store(0);
    }
};
}  // namespace srxr
