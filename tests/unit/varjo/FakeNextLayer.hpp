#pragma once

// The fake next link in the OpenXR API layer chain (IF-01) for the FrameHook tests:
// the next layer's xrGetInstanceProcAddr and xrCreateApiLayerInstance, and the
// runtime functions they hand out. Plain functions over one global record, so a
// test sets what comes back and sees exactly what the layer passed down.
// One thread only, except that xrWaitFrame and xrEndFrame may each run on their own
// thread (they touch separate fields). The frame functions (xrWaitFrame, xrEndFrame,
// xrLocateViews, xrAcquire/Wait/ReleaseSwapchainImage) don't allocate, so the layer's
// per-frame path can be checked for allocations through them.
//
// M3 (UT-15): the session and swapchain functions the layer hooks in mode mask, as a
// D3D11 runtime would answer them. Swapchain images are XrSwapchainImageD3D11KHR-shaped
// (FakeSwapchainImageD3D11 below, so no D3D headers are needed) with made-up texture
// pointers; nothing is ever dereferenced.

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace srxr_test
{
template <typename Handle>
Handle fakeHandle(uint64_t value)
{
    if constexpr (std::is_pointer_v<Handle>) {
        return reinterpret_cast<Handle>(static_cast<uintptr_t>(value));
    } else {
        return static_cast<Handle>(value);
    }
}

// The fake next layer hands out instance handles 0x1001, 0x1002, ... in create order.
constexpr uint64_t kFakeInstanceBase = 0x1000;
constexpr uint32_t kMaxRecordedLayers = 8;
// The fake runtime hands out swapchain handles 0x6001, 0x6002, ... in create order,
// and session handle 0x5001.
constexpr uint64_t kFakeSwapchainBase = 0x6000;
constexpr uint64_t kFakeSessionHandle = 0x5001;
constexpr uint32_t kMaxFakeSwapchains = 16;
constexpr uint32_t kMaxRecordedEndCalls = 16;

// XrGraphicsBindingD3D11KHR and XrSwapchainImageD3D11KHR, mirrored (same members in the
// same order) so the tests build without d3d11.h.
struct FakeGraphicsBindingD3D11 {
    XrStructureType type;
    const void* next;
    void* device;
};
struct FakeSwapchainImageD3D11 {
    XrStructureType type;
    void* next;
    void* texture;
};

// The made-up texture pointer the fake hands out for image index of the swapchain created index-th (0-based).
void* fakeTexture(uint32_t swapchainOrdinal, uint32_t imageIndex);

// One xrEndFrame call as the runtime saw it.
struct EndCallRecord {
    const XrFrameEndInfo* info = nullptr;
    XrEnvironmentBlendMode blendMode = XR_ENVIRONMENT_BLEND_MODE_MAX_ENUM;
    uint32_t layerCount = 0;
    bool hasProjection = false;
    XrCompositionLayerFlags projectionFlags = 0;
    XrResult result = XR_SUCCESS;
};

struct FakeNext {
    // What comes back. Set by the test before the call.
    XrResult createResult = XR_SUCCESS;
    XrResult waitResult = XR_SUCCESS;
    XrResult endResult = XR_SUCCESS;
    XrResult destroyResult = XR_SUCCESS;
    XrResult createSessionResult = XR_SUCCESS;
    XrResult destroySessionResult = XR_SUCCESS;
    XrResult createSwapchainResult = XR_SUCCESS;
    XrResult destroySwapchainResult = XR_SUCCESS;
    XrResult enumerateImagesResult = XR_SUCCESS;
    XrResult acquireResult = XR_SUCCESS;
    XrResult waitImageResult = XR_SUCCESS;
    XrResult releaseResult = XR_SUCCESS;
    XrResult locateViewsResult = XR_SUCCESS;
    XrResult blendModesResult = XR_SUCCESS;
    // Non-success: what xrEndFrame returns for a frame submitted with ALPHA_BLEND (a runtime refusing the masked frame).
    XrResult refuseAlphaBlendResult = XR_SUCCESS;
    uint32_t imagesPerSwapchain = 3;
    bool offerAlphaBlend = true;  // xrEnumerateEnvironmentBlendModes lists OPAQUE, then ALPHA_BLEND when true
    // xrLocateViews: how many views it reports (2: stereo; 4: Varjo quad views), and the
    // first two views' poses and fields of view (any others copy view 1).
    uint32_t locateViewCount = 2;
    // Views located in this space get offsetX added to their x position (so a test can tell them apart).
    XrSpace offsetSpace = XR_NULL_HANDLE;
    float offsetX = 0.0f;
    // What xrLocateViews returns (two views, both valid).
    XrPosef viewPose[2] = {{{0, 0, 0, 1}, {-0.032f, 0.0f, 0.0f}}, {{0, 0, 0, 1}, {0.032f, 0.0f, 0.0f}}};
    XrFovf viewFov[2] = {{-0.9f, 0.8f, 0.85f, -0.75f}, {-0.8f, 0.9f, 0.85f, -0.75f}};
    int64_t waitDownstreamNs = 0;          // the fake clock moves this much inside xrWaitFrame
    int64_t endDownstreamNs = 0;           // and this much inside xrEndFrame
    XrTime nextDisplayTime = 7'000'000'000;  // predicted display time of the next successful xrWaitFrame
    XrDuration displayPeriod = 11'111'111;   // 90 Hz
    uint64_t forcedInstanceHandle = 0;       // non-zero: the next create returns this handle, as when a runtime reuses one
    bool hideDestroyInstance = false;        // the next layer can't resolve xrDestroyInstance
    // Faults: a C++ exception thrown out of the next layer, to check none leaves the layer under test.
    const char* throwOnceInGipaFor = nullptr;  // xrGetInstanceProcAddr throws once when asked for this name
    bool throwInCreate = false;
    bool throwInWait = false;
    bool throwInEnd = false;
    bool throwInDestroy = false;
    bool failAllocationAfterCreate = false;  // the layer's first allocation after a successful create fails

    // What reached the fake.
    int createCalls = 0;
    const XrInstanceCreateInfo* createInfo = nullptr;
    XrInstanceCreateInfo createInfoCopy{};
    std::vector<std::string> createExtensions;
    std::vector<std::string> createApiLayers;
    bool createHadLayerInfo = false;
    XrApiLayerCreateInfo createLayerInfoCopy{};
    // Bytes past the version 1 XrApiLayerCreateInfo that the create received, read as a
    // newer next layer would: trusting the structSize it was given. All of them are
    // read: their number, their FNV-1a hash and the first 32.
    unsigned char createLayerInfoTail[32] = {};
    size_t createLayerInfoTailBytes = 0;
    uint64_t createLayerInfoTailHash = 0;
    XrInstance lastCreatedInstance = XR_NULL_HANDLE;

    int gipaCalls = 0;
    int gipaCallsByChain[3] = {};  // calls to each next xrGetInstanceProcAddr: 0 is fakeNextGetInstanceProcAddr
    XrInstance gipaInstance = XR_NULL_HANDLE;
    char gipaName[128] = {};

    int waitCalls = 0;
    XrSession waitSession = XR_NULL_HANDLE;
    XrFrameWaitInfo waitInfoCopy{};
    bool waitHadInfo = false;
    void* waitStateNext = nullptr;

    int endCalls = 0;
    XrSession endSession = XR_NULL_HANDLE;
    const XrFrameEndInfo* endInfoPtr = nullptr;  // the pointer the last xrEndFrame got
    XrFrameEndInfo endInfoCopy{};
    bool endHadInfo = false;
    uint32_t endLayersSeen = 0;
    const XrCompositionLayerBaseHeader* endLayers[kMaxRecordedLayers] = {};
    // The last xrEndFrame's first projection layer and its first two views, copied.
    bool endHadProjection = false;
    XrCompositionLayerProjection endProjectionCopy{};
    XrCompositionLayerProjectionView endProjectionViews[2] = {};
    // Every xrEndFrame call in order (the first kMaxRecordedEndCalls of them).
    EndCallRecord endHistory[kMaxRecordedEndCalls] = {};

    int destroyCalls = 0;
    XrInstance destroyedInstance = XR_NULL_HANDLE;

    int createSessionCalls = 0;
    XrInstance createSessionInstance = XR_NULL_HANDLE;
    const XrSessionCreateInfo* createSessionInfo = nullptr;
    XrSession* createSessionOut = nullptr;

    XrSessionCreateInfo createSessionInfoCopy{};
    XrSystemId createSessionSystemId = 0;

    int destroySessionCalls = 0;
    XrSession destroyedSession = XR_NULL_HANDLE;

    int blendModesCalls = 0;
    XrInstance blendModesInstance = XR_NULL_HANDLE;
    XrSystemId blendModesSystemId = 0;
    XrViewConfigurationType blendModesViewConfig = XR_VIEW_CONFIGURATION_TYPE_MAX_ENUM;

    int createSwapchainCalls = 0;
    XrSession createSwapchainSession = XR_NULL_HANDLE;
    const XrSwapchainCreateInfo* createSwapchainInfo = nullptr;
    XrSwapchainCreateInfo createSwapchainInfoCopy{};
    XrSwapchain createdSwapchains[kMaxFakeSwapchains] = {};
    int destroySwapchainCalls = 0;
    XrSwapchain destroyedSwapchain = XR_NULL_HANDLE;

    int enumerateImagesCalls = 0;
    XrStructureType enumerateImagesType = XR_TYPE_UNKNOWN;  // the type of the first image struct the caller passed

    // Per swapchain (by create order): the next image xrAcquireSwapchainImage hands out, round robin.
    uint32_t nextImage[kMaxFakeSwapchains] = {};
    int acquireCalls = 0;
    XrSwapchain acquireSwapchain = XR_NULL_HANDLE;
    uint32_t lastAcquiredIndex = 0;
    int waitImageCalls = 0;
    XrSwapchain waitImageSwapchain = XR_NULL_HANDLE;
    int releaseCalls = 0;
    XrSwapchain releaseSwapchain = XR_NULL_HANDLE;
    const XrSwapchainImageReleaseInfo* releaseInfo = nullptr;

    int locateViewsCalls = 0;
    XrSession locateSession = XR_NULL_HANDLE;
    XrViewLocateInfo locateInfoCopy{};
    uint32_t locateCapacity = 0;

    int beginFrameCalls = 0;
    int pollEventCalls = 0;
};

FakeNext& fakeNext();
void resetFakeNext();

// FNV-1a over bytes, for comparing what the fake received with what a test sent.
uint64_t fnv1a(const void* data, size_t bytes);

// The clock the layer under test reads. Every read moves it on by stepNs, which
// stands in for the layer's own time between two reads.
int64_t fakeClockNs();
// A clock per thread: each thread's own reads move it by the step setFakeClock gave;
// other threads and advanceFakeClock don't move it.
int64_t fakeThreadClockNs();
void setFakeClock(int64_t nowNs, int64_t stepNs);
void advanceFakeClock(int64_t ns);

// The next layer's entry points, as the loader passes them in XrApiLayerNextInfo.
XRAPI_ATTR XrResult XRAPI_CALL fakeNextGetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function);
XRAPI_ATTR XrResult XRAPI_CALL fakeNextCreateApiLayerInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layerInfo, XrInstance* instance);

// Two more next-layer xrGetInstanceProcAddr functions, for instances whose chain below
// the layer differs. chain is 1 or 2. They hand out the same runtime functions as
// fakeNextGetInstanceProcAddr, but count their calls apart.
PFN_xrGetInstanceProcAddr fakeChainGetInstanceProcAddr(int chain);

// The pointer fakeNextGetInstanceProcAddr hands out for name, or nullptr when it doesn't know it.
// Knows xrGetInstanceProcAddr, xrWaitFrame, xrEndFrame, xrDestroyInstance, xrCreateSession,
// xrBeginFrame, xrPollEvent, and (M3) xrDestroySession, xrCreateSwapchain, xrDestroySwapchain,
// xrEnumerateSwapchainImages, xrAcquireSwapchainImage, xrWaitSwapchainImage,
// xrReleaseSwapchainImage, xrLocateViews and xrEnumerateEnvironmentBlendModes.
PFN_xrVoidFunction fakeFunction(const char* name);
}  // namespace srxr_test
