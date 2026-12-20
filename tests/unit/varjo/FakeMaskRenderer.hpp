#pragma once

// A fake MaskRenderer (src/varjo/MaskRenderer/MaskRenderer.h) for the FrameHook tests
// (UT-15): it records what FrameHook asks of it in one global record and fails on
// request, so a test can inject a renderer error. No GPU: textures and devices are
// opaque pointers it never dereferences.
//
// FrameHookSettings::makeMaskRenderer = srxr_test::fakeMaskRendererFactory(); every
// renderer the factory makes writes to fakeRenderer(). draw, takeTiming and the error
// path don't allocate, so the layer's per-frame path can be checked for allocations.

#include <cstdint>

#include "MaskRenderer.h"

namespace srxr_test
{
constexpr uint32_t kMaxFakeRendererSwapchains = 16;
constexpr uint32_t kMaxFakeRendererTextures = 8;
constexpr uint32_t kMaxRecordedDraws = 64;
constexpr uint32_t kMaxRecordedMeshVertices = 64;
constexpr uint32_t kMaxRecordedMeshIndices = 256;

struct FakeRendererDraw {
    uint64_t key = 0;
    uint32_t imageIndex = 0;
    uint32_t eyeCount = 0;
    srxr::MaskEyeDraw eyes[2];
    int releaseCallsBefore = 0;  // fakeNext().releaseCalls when the draw ran: the draw must come before the release goes down
};

struct FakeRendererSwapchain {
    uint64_t key = 0;
    srxr::MaskSwapchainDesc desc;
    uint32_t textureCount = 0;
    void* textures[kMaxFakeRendererTextures] = {};
    bool removed = false;
};

struct FakeRenderer {
    // What the fake does. Set by the test.
    bool startResult = true;
    bool addSwapchainResult = true;
    bool drawResult = true;
    int failDrawNumber = 0;  // > 0: the draw with this 1-based number (and every later one) fails, whatever drawResult says
    const char* errorText = "UT-15 injected renderer error";
    bool factoryReturnsNull = false;

    // What reached it.
    int made = 0;  // renderers the factory made
    int destroyed = 0;
    int startCalls = 0;
    srxr::MaskSessionDesc startDesc;  // positions, indices and (when given) alphas point at the copies below
    uint32_t meshVertexCount = 0;
    float meshPositions[3 * kMaxRecordedMeshVertices] = {};
    float meshAlphas[kMaxRecordedMeshVertices] = {};
    uint32_t meshIndexCount = 0;
    uint32_t meshIndices[kMaxRecordedMeshIndices] = {};
    bool updateMeshResult = true;  // set by the test: false makes updateMesh fail
    int updateMeshCalls = 0;       // every call, failed ones included
    int drawCallsAtLastUpdate = -1;  // drawCalls when the latest updateMesh came (the layer updates before a frame's first draw)
    srxr::MaskMeshData lastUpdate; // the latest call's counts; its pointers are cleared (the layer may reuse its arrays)
    float lastUpdatePositions[3 * kMaxRecordedMeshVertices] = {};  // copies of the latest call's first vertices
    float lastUpdateAlphas[kMaxRecordedMeshVertices] = {};
    int addSwapchainCalls = 0;
    uint32_t swapchainCount = 0;
    FakeRendererSwapchain swapchains[kMaxFakeRendererSwapchains];
    int removeSwapchainCalls = 0;
    int drawCalls = 0;  // every call, failed ones included
    int failedDraws = 0;
    FakeRendererDraw draws[kMaxRecordedDraws];  // the first kMaxRecordedDraws calls
    int takeTimingCalls = 0;
    int endSessionCalls = 0;
};

FakeRenderer& fakeRenderer();
void resetFakeRenderer();

// The factory to put in FrameHookSettings::makeMaskRenderer.
srxr::MaskRendererFactory fakeMaskRendererFactory();
}  // namespace srxr_test
