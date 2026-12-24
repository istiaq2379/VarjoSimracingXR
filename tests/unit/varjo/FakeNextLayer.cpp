#include "FakeNextLayer.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "FrameHookTestSupport.hpp"

namespace srxr_test
{
namespace
{
FakeNext g_fake;
std::atomic<int64_t> g_nowNs{0};
std::atomic<int64_t> g_stepNs{0};

XRAPI_ATTR XrResult XRAPI_CALL fakeWaitFrame(XrSession session, const XrFrameWaitInfo* info, XrFrameState* state)
{
    FakeNext& f = g_fake;
    ++f.waitCalls;
    f.waitSession = session;
    f.waitHadInfo = info != nullptr;
    if (info != nullptr) f.waitInfoCopy = *info;
    f.waitStateNext = state != nullptr ? state->next : nullptr;
    advanceFakeClock(f.waitDownstreamNs);
    if (f.throwInWait) throw std::runtime_error("fake xrWaitFrame threw");
    if (XR_FAILED(f.waitResult) || state == nullptr) return f.waitResult;  // a failing runtime leaves the state alone
    state->predictedDisplayTime = f.nextDisplayTime;
    state->predictedDisplayPeriod = f.displayPeriod;
    state->shouldRender = XR_TRUE;
    f.nextDisplayTime += f.displayPeriod;
    return f.waitResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeEndFrame(XrSession session, const XrFrameEndInfo* info)
{
    FakeNext& f = g_fake;
    ++f.endCalls;
    f.endSession = session;
    f.endInfoPtr = info;
    f.endHadInfo = info != nullptr;
    f.endLayersSeen = 0;
    f.endHadProjection = false;
    EndCallRecord record;
    record.info = info;
    if (info != nullptr) {
        f.endInfoCopy = *info;
        record.blendMode = info->environmentBlendMode;
        record.layerCount = info->layerCount;
        for (uint32_t i = 0; i < info->layerCount && info->layers != nullptr; ++i) {
            const XrCompositionLayerBaseHeader* layer = info->layers[i];
            if (i < kMaxRecordedLayers) {
                f.endLayers[i] = layer;
                f.endLayersSeen = i + 1;
            }
            if (!f.endHadProjection && layer != nullptr && layer->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
                f.endHadProjection = true;
                f.endProjectionCopy = *projection;
                for (uint32_t v = 0; v < 2; ++v) {
                    f.endProjectionViews[v] = (projection->views != nullptr && v < projection->viewCount) ? projection->views[v]
                                                                                                      : XrCompositionLayerProjectionView{};
                }
                record.hasProjection = true;
                record.projectionFlags = projection->layerFlags;
            }
        }
    }
    advanceFakeClock(f.endDownstreamNs);
    if (f.throwInEnd) throw std::runtime_error("fake xrEndFrame threw");
    XrResult result = f.endResult;
    if (info != nullptr && info->environmentBlendMode == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND && XR_FAILED(f.refuseAlphaBlendResult)) {
        result = f.refuseAlphaBlendResult;
    }
    record.result = result;
    if (f.endCalls >= 1 && static_cast<uint32_t>(f.endCalls) <= kMaxRecordedEndCalls) f.endHistory[f.endCalls - 1] = record;
    return result;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeDestroyInstance(XrInstance instance)
{
    ++g_fake.destroyCalls;
    g_fake.destroyedInstance = instance;
    if (g_fake.throwInDestroy) throw std::runtime_error("fake xrDestroyInstance threw");
    return g_fake.destroyResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeCreateSession(XrInstance instance, const XrSessionCreateInfo* info, XrSession* session)
{
    FakeNext& f = g_fake;
    ++f.createSessionCalls;
    f.createSessionInstance = instance;
    f.createSessionInfo = info;
    f.createSessionOut = session;
    if (info != nullptr) {
        f.createSessionInfoCopy = *info;
        f.createSessionSystemId = info->systemId;
    }
    if (XR_SUCCEEDED(f.createSessionResult) && session != nullptr) *session = fakeHandle<XrSession>(kFakeSessionHandle);
    return f.createSessionResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeDestroySession(XrSession session)
{
    ++g_fake.destroySessionCalls;
    g_fake.destroyedSession = session;
    return g_fake.destroySessionResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeEnumerateEnvironmentBlendModes(XrInstance instance, XrSystemId systemId, XrViewConfigurationType viewConfig,
    uint32_t capacity, uint32_t* count, XrEnvironmentBlendMode* modes)
{
    FakeNext& f = g_fake;
    ++f.blendModesCalls;
    f.blendModesInstance = instance;
    f.blendModesSystemId = systemId;
    f.blendModesViewConfig = viewConfig;
    if (XR_FAILED(f.blendModesResult)) return f.blendModesResult;
    if (count == nullptr) return XR_ERROR_VALIDATION_FAILURE;
    const XrEnvironmentBlendMode offered[] = {XR_ENVIRONMENT_BLEND_MODE_OPAQUE, XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND};
    const uint32_t n = f.offerAlphaBlend ? 2u : 1u;
    *count = n;
    if (capacity == 0) return f.blendModesResult;
    if (capacity < n || modes == nullptr) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < n; ++i) modes[i] = offered[i];
    return f.blendModesResult;
}

// The create-order index of a swapchain handle the fake made, or kMaxFakeSwapchains.
uint32_t swapchainOrdinal(XrSwapchain swapchain)
{
    for (uint32_t i = 0; i < kMaxFakeSwapchains; ++i) {
        if (g_fake.createdSwapchains[i] != XR_NULL_HANDLE && g_fake.createdSwapchains[i] == swapchain) return i;
    }
    return kMaxFakeSwapchains;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeCreateSwapchain(XrSession session, const XrSwapchainCreateInfo* info, XrSwapchain* swapchain)
{
    FakeNext& f = g_fake;
    ++f.createSwapchainCalls;
    f.createSwapchainSession = session;
    f.createSwapchainInfo = info;
    if (info != nullptr) f.createSwapchainInfoCopy = *info;
    if (XR_FAILED(f.createSwapchainResult) || swapchain == nullptr) return f.createSwapchainResult;
    const uint32_t ordinal = static_cast<uint32_t>(f.createSwapchainCalls - 1);
    *swapchain = fakeHandle<XrSwapchain>(kFakeSwapchainBase + static_cast<uint64_t>(f.createSwapchainCalls));
    if (ordinal < kMaxFakeSwapchains) f.createdSwapchains[ordinal] = *swapchain;
    return f.createSwapchainResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeDestroySwapchain(XrSwapchain swapchain)
{
    ++g_fake.destroySwapchainCalls;
    g_fake.destroyedSwapchain = swapchain;
    return g_fake.destroySwapchainResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeEnumerateSwapchainImages(XrSwapchain swapchain, uint32_t capacity, uint32_t* count, XrSwapchainImageBaseHeader* images)
{
    FakeNext& f = g_fake;
    ++f.enumerateImagesCalls;
    if (XR_FAILED(f.enumerateImagesResult)) return f.enumerateImagesResult;
    const uint32_t ordinal = swapchainOrdinal(swapchain);
    if (ordinal >= kMaxFakeSwapchains) return XR_ERROR_HANDLE_INVALID;
    if (count == nullptr) return XR_ERROR_VALIDATION_FAILURE;
    *count = f.imagesPerSwapchain;
    if (capacity == 0) return f.enumerateImagesResult;
    if (capacity < f.imagesPerSwapchain || images == nullptr) return XR_ERROR_SIZE_INSUFFICIENT;
    auto* d3d = reinterpret_cast<FakeSwapchainImageD3D11*>(images);
    f.enumerateImagesType = d3d[0].type;
    for (uint32_t i = 0; i < f.imagesPerSwapchain; ++i) d3d[i].texture = fakeTexture(ordinal, i);
    return f.enumerateImagesResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeAcquireSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageAcquireInfo*, uint32_t* index)
{
    FakeNext& f = g_fake;
    ++f.acquireCalls;
    f.acquireSwapchain = swapchain;
    if (XR_FAILED(f.acquireResult)) return f.acquireResult;
    const uint32_t ordinal = swapchainOrdinal(swapchain);
    if (ordinal >= kMaxFakeSwapchains) return XR_ERROR_HANDLE_INVALID;
    if (index == nullptr) return XR_ERROR_VALIDATION_FAILURE;
    *index = f.nextImage[ordinal];
    f.lastAcquiredIndex = *index;
    f.nextImage[ordinal] = (f.nextImage[ordinal] + 1) % (f.imagesPerSwapchain == 0 ? 1 : f.imagesPerSwapchain);
    return f.acquireResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeWaitSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageWaitInfo*)
{
    ++g_fake.waitImageCalls;
    g_fake.waitImageSwapchain = swapchain;
    return g_fake.waitImageResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeReleaseSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo* info)
{
    ++g_fake.releaseCalls;
    g_fake.releaseSwapchain = swapchain;
    g_fake.releaseInfo = info;
    return g_fake.releaseResult;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeLocateViews(XrSession session, const XrViewLocateInfo* info, XrViewState* state, uint32_t capacity, uint32_t* count,
    XrView* views)
{
    FakeNext& f = g_fake;
    ++f.locateViewsCalls;
    f.locateSession = session;
    f.locateCapacity = capacity;
    if (info != nullptr) f.locateInfoCopy = *info;
    if (XR_FAILED(f.locateViewsResult)) return f.locateViewsResult;
    if (count == nullptr || state == nullptr) return XR_ERROR_VALIDATION_FAILURE;
    *count = f.locateViewCount;
    if (capacity == 0) return f.locateViewsResult;
    if (capacity < f.locateViewCount || views == nullptr) return XR_ERROR_SIZE_INSUFFICIENT;
    state->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_TRACKED_BIT |
                            XR_VIEW_STATE_POSITION_TRACKED_BIT;
    for (uint32_t e = 0; e < f.locateViewCount; ++e) {
        views[e].pose = f.viewPose[e < 2 ? e : 1];
        views[e].fov = f.viewFov[e < 2 ? e : 1];
        if (info != nullptr && f.offsetSpace != XR_NULL_HANDLE && info->space == f.offsetSpace) views[e].pose.position.x += f.offsetX;
    }
    return f.locateViewsResult;
}

// Two more functions the layer doesn't hook. Their bodies differ so a linker can't fold them together.
XRAPI_ATTR XrResult XRAPI_CALL fakeBeginFrame(XrSession, const XrFrameBeginInfo*)
{
    ++g_fake.beginFrameCalls;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fakePollEvent(XrInstance, XrEventDataBuffer*)
{
    ++g_fake.pollEventCalls;
    return XR_EVENT_UNAVAILABLE;
}
}  // namespace

FakeNext& fakeNext() { return g_fake; }

void resetFakeNext() { g_fake = FakeNext{}; }

void* fakeTexture(uint32_t swapchainOrdinal, uint32_t imageIndex)
{
    return reinterpret_cast<void*>(static_cast<uintptr_t>(0xA000u + 0x100u * swapchainOrdinal + imageIndex));
}

uint64_t fnv1a(const void* data, size_t bytes)
{
    uint64_t hash = 14695981039346656037ull;
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) {
        hash ^= p[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

int64_t fakeClockNs() { return g_nowNs.fetch_add(g_stepNs.load()); }

int64_t fakeThreadClockNs()
{
    thread_local int64_t now = 1'000'000'000;
    const int64_t value = now;
    now += g_stepNs.load();
    return value;
}

void setFakeClock(int64_t nowNs, int64_t stepNs)
{
    g_nowNs.store(nowNs);
    g_stepNs.store(stepNs);
}

void advanceFakeClock(int64_t ns) { g_nowNs.fetch_add(ns); }

PFN_xrVoidFunction fakeFunction(const char* name)
{
    if (name == nullptr) return nullptr;
    if (std::strcmp(name, "xrGetInstanceProcAddr") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeNextGetInstanceProcAddr);
    if (std::strcmp(name, "xrWaitFrame") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeWaitFrame);
    if (std::strcmp(name, "xrEndFrame") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeEndFrame);
    if (std::strcmp(name, "xrDestroyInstance") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeDestroyInstance);
    if (std::strcmp(name, "xrCreateSession") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeCreateSession);
    if (std::strcmp(name, "xrBeginFrame") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeBeginFrame);
    if (std::strcmp(name, "xrPollEvent") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakePollEvent);
    if (std::strcmp(name, "xrDestroySession") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeDestroySession);
    if (std::strcmp(name, "xrCreateSwapchain") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeCreateSwapchain);
    if (std::strcmp(name, "xrDestroySwapchain") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeDestroySwapchain);
    if (std::strcmp(name, "xrEnumerateSwapchainImages") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeEnumerateSwapchainImages);
    if (std::strcmp(name, "xrAcquireSwapchainImage") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeAcquireSwapchainImage);
    if (std::strcmp(name, "xrWaitSwapchainImage") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeWaitSwapchainImage);
    if (std::strcmp(name, "xrReleaseSwapchainImage") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeReleaseSwapchainImage);
    if (std::strcmp(name, "xrLocateViews") == 0) return reinterpret_cast<PFN_xrVoidFunction>(&fakeLocateViews);
    if (std::strcmp(name, "xrEnumerateEnvironmentBlendModes") == 0)
        return reinterpret_cast<PFN_xrVoidFunction>(&fakeEnumerateEnvironmentBlendModes);
    return nullptr;
}

namespace
{
XrResult getInstanceProcAddrOnChain(int chain, XrInstance instance, const char* name, PFN_xrVoidFunction* function)
{
    FakeNext& f = g_fake;
    ++f.gipaCalls;
    ++f.gipaCallsByChain[chain];
    f.gipaInstance = instance;
    std::snprintf(f.gipaName, sizeof(f.gipaName), "%s", name != nullptr ? name : "");
    if (function == nullptr || name == nullptr) return XR_ERROR_VALIDATION_FAILURE;
    if (f.throwOnceInGipaFor != nullptr && std::strcmp(name, f.throwOnceInGipaFor) == 0) {
        f.throwOnceInGipaFor = nullptr;
        throw std::runtime_error("fake xrGetInstanceProcAddr threw");
    }
    *function = f.hideDestroyInstance && std::strcmp(name, "xrDestroyInstance") == 0 ? nullptr : fakeFunction(name);
    return *function != nullptr ? XR_SUCCESS : XR_ERROR_FUNCTION_UNSUPPORTED;
}

XRAPI_ATTR XrResult XRAPI_CALL chain1GetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function)
{
    return getInstanceProcAddrOnChain(1, instance, name, function);
}

XRAPI_ATTR XrResult XRAPI_CALL chain2GetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function)
{
    return getInstanceProcAddrOnChain(2, instance, name, function);
}
}  // namespace

XRAPI_ATTR XrResult XRAPI_CALL fakeNextGetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function)
{
    return getInstanceProcAddrOnChain(0, instance, name, function);
}

PFN_xrGetInstanceProcAddr fakeChainGetInstanceProcAddr(int chain)
{
    return chain == 1 ? &chain1GetInstanceProcAddr : chain == 2 ? &chain2GetInstanceProcAddr : &fakeNextGetInstanceProcAddr;
}

XRAPI_ATTR XrResult XRAPI_CALL fakeNextCreateApiLayerInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layerInfo, XrInstance* instance)
{
    FakeNext& f = g_fake;
    ++f.createCalls;
    f.createInfo = info;
    f.createExtensions.clear();
    f.createApiLayers.clear();
    if (info != nullptr) {
        f.createInfoCopy = *info;
        for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) f.createExtensions.emplace_back(info->enabledExtensionNames[i]);
        for (uint32_t i = 0; i < info->enabledApiLayerCount; ++i) f.createApiLayers.emplace_back(info->enabledApiLayerNames[i]);
    }
    f.createHadLayerInfo = layerInfo != nullptr;
    if (layerInfo != nullptr) f.createLayerInfoCopy = *layerInfo;
    f.createLayerInfoTailBytes = 0;
    f.createLayerInfoTailHash = 0;
    if (layerInfo != nullptr && layerInfo->structSize > sizeof(XrApiLayerCreateInfo)) {
        const auto* tail = reinterpret_cast<const unsigned char*>(layerInfo) + sizeof(XrApiLayerCreateInfo);
        const size_t tailBytes = static_cast<size_t>(layerInfo->structSize - sizeof(XrApiLayerCreateInfo));
        std::memcpy(f.createLayerInfoTail, tail, (std::min)(tailBytes, sizeof(f.createLayerInfoTail)));
        f.createLayerInfoTailBytes = tailBytes;
        f.createLayerInfoTailHash = fnv1a(tail, tailBytes);
    }
    if (f.throwInCreate) throw std::runtime_error("fake xrCreateApiLayerInstance threw");
    if (XR_FAILED(f.createResult) || instance == nullptr) return f.createResult;
    *instance = fakeHandle<XrInstance>(f.forcedInstanceHandle != 0 ? f.forcedInstanceHandle
                                                                   : kFakeInstanceBase + static_cast<uint64_t>(f.createCalls));
    f.lastCreatedInstance = *instance;
    if (f.failAllocationAfterCreate) {
        f.failAllocationAfterCreate = false;
        failNextAllocationOnThisThread();
    }
    return f.createResult;
}
}  // namespace srxr_test
