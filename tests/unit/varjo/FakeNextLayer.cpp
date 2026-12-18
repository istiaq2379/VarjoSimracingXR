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
    f.endHadInfo = info != nullptr;
    f.endLayersSeen = 0;
    if (info != nullptr) {
        f.endInfoCopy = *info;
        for (uint32_t i = 0; i < info->layerCount && i < kMaxRecordedLayers && info->layers != nullptr; ++i) {
            f.endLayers[i] = info->layers[i];
            f.endLayersSeen = i + 1;
        }
    }
    advanceFakeClock(f.endDownstreamNs);
    if (f.throwInEnd) throw std::runtime_error("fake xrEndFrame threw");
    return f.endResult;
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
    if (XR_SUCCEEDED(f.createSessionResult) && session != nullptr) *session = fakeHandle<XrSession>(0x5001);
    return f.createSessionResult;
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
