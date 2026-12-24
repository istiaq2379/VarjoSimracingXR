// FrameHookLayer, the OpenXR API layer skeleton (IF-01): LayerDispatch and FrameHook
// in one class for now.
//   UT-24 LayerDispatch: negotiate with a mock loader, an unhooked call reaches the
//         next layer unchanged, and after the layer's own setup fails (no log, no
//         xrDestroyInstance downstream, an exception) every call passes straight
//         through. The missing-extension part isn't covered yet.
//   UT-15 FrameHook: the frame passes through unchanged while hooked, while stepped
//         aside, in modes off and passthrough, and after every documented masking
//         fallback (renderer fails to start or to draw, no ALPHA_BLEND, no D3D11
//         binding, the runtime refusing the masked frame); in mode mask, the masked
//         copy carries ALPHA_BLEND and source alpha and the game's structs are untouched
//         (M3, 9ce8187; fake runtime FakeNextLayer.hpp, fake renderer FakeMaskRenderer.hpp).
//         From e2f6f63: xrWaitSwapchainImage hooked and only waited images drawn, a
//         failed release falls back, only VALIDATION_FAILURE, ENVIRONMENT_BLEND_MODE_UNSUPPORTED
//         and LAYER_INVALID count as refusing the mask (and fall back only if the game's
//         frame then succeeds), locates in another space ignored, unmasked reasons.
//         From 0e7fb01: the live box (FrameHookMaskLive, end of this file).
//   UT-27 (proposed) LayerDispatch: refusals, a newer loader's larger create info,
//         the full-version API clamp, lookups before any instance, instance tracking,
//         one next-layer chain per instance, no exception leaving the layer, caught
//         exceptions counted and the first per entry point logged once.
//   UT-28 (proposed) FrameHook: one summary line per timing window in the format the
//         header gives, setup lines never lost, no per-frame allocation, and
//         xrWaitFrame and xrEndFrame on two threads at once.
// Written from the design in FrameHookLayer.h, FrameHookSettings.h, LayerLog.h and
// src/varjo/README.md (20f5036).
// The loader and the next layer are fakes (FakeNextLayer.hpp); no headset or runtime.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "FakeMaskRenderer.hpp"
#include "FakeNextLayer.hpp"
#include "FrameHookLayer.h"
#include "MaskMath.h"
#include "MaskSettings.h"
#include "FrameHookTestSupport.hpp"

using srxr_test::fakeFunction;
using srxr_test::fakeHandle;
using srxr_test::fakeNext;

namespace
{
constexpr int64_t kMs = 1'000'000;
const char* const kHookedNames[] = {"xrGetInstanceProcAddr", "xrWaitFrame", "xrEndFrame", "xrDestroyInstance"};
const char* const kUnhookedNames[] = {"xrCreateSession", "xrBeginFrame", "xrPollEvent"};
const char* const kGameExtensions[] = {"XR_KHR_D3D11_enable", "XR_UT_extension_the_runtime_lacks"};

// A zeroed OpenXR struct with its type set.
template <typename T>
T xrStruct(XrStructureType type)
{
    T s{};
    s.type = type;
    return s;
}

XRAPI_ATTR void XRAPI_CALL sentinelFunction() {}
PFN_xrVoidFunction sentinel() { return reinterpret_cast<PFN_xrVoidFunction>(&sentinelFunction); }

XrNegotiateLoaderInfo loaderInfo()
{
    // What the OpenXR loader passes today.
    XrNegotiateLoaderInfo info{};
    info.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
    info.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
    info.structSize = sizeof(XrNegotiateLoaderInfo);
    info.minInterfaceVersion = 1;
    info.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    info.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    info.maxApiVersion = XR_MAKE_VERSION(1, 0x3ff, 0xfff);
    return info;
}

XrNegotiateApiLayerRequest emptyRequest()
{
    XrNegotiateApiLayerRequest request{};
    request.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
    request.structVersion = XR_API_LAYER_INFO_STRUCT_VERSION;
    request.structSize = sizeof(XrNegotiateApiLayerRequest);
    return request;
}

XrInstanceCreateInfo gameCreateInfo()
{
    XrInstanceCreateInfo info = xrStruct<XrInstanceCreateInfo>(XR_TYPE_INSTANCE_CREATE_INFO);
    std::snprintf(info.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "%s", "UT fake game");
    info.applicationInfo.applicationVersion = 7;
    std::snprintf(info.applicationInfo.engineName, XR_MAX_ENGINE_NAME_SIZE, "%s", "UT engine");
    info.applicationInfo.engineVersion = 3;
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    info.enabledExtensionCount = 2;
    info.enabledExtensionNames = kGameExtensions;
    return info;
}

// The loader's side of xrCreateApiLayerInstance: our layer's link, then one more
// layer's link after it, which the fake next layer only ever sees, never calls.
struct LoaderChain {
    XrApiLayerNextInfo downstream{};
    XrApiLayerNextInfo ours{};
    XrApiLayerCreateInfo createInfo{};
    int loaderInstanceTag = 0;

    LoaderChain()
    {
        downstream.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO;
        downstream.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION;
        downstream.structSize = sizeof(XrApiLayerNextInfo);
        std::snprintf(downstream.layerName, XR_MAX_API_LAYER_NAME_SIZE, "%s", "XR_APILAYER_UT_downstream");
        downstream.nextGetInstanceProcAddr = &srxr_test::fakeNextGetInstanceProcAddr;
        downstream.nextCreateApiLayerInstance = &srxr_test::fakeNextCreateApiLayerInstance;
        downstream.next = nullptr;

        ours = downstream;
        std::snprintf(ours.layerName, XR_MAX_API_LAYER_NAME_SIZE, "%s", SRXR_LAYER_NAME);
        ours.next = &downstream;

        createInfo.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO;
        createInfo.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION;
        createInfo.structSize = sizeof(XrApiLayerCreateInfo);
        createInfo.loaderInstance = &loaderInstanceTag;
        std::snprintf(createInfo.settings_file_location, XR_API_LAYER_MAX_SETTINGS_PATH_SIZE, "%s", "ut-layer-settings.json");
        createInfo.nextInfo = &ours;
    }
    LoaderChain(const LoaderChain&) = delete;
    LoaderChain& operator=(const LoaderChain&) = delete;
};
}  // namespace

class FrameHookLayerFixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        srxr_test::resetFakeNext();
        srxr_test::setFakeClock(5'000 * kMs, 1'000);
    }
    void TearDown() override { srxr::setActiveLayerForTesting(nullptr); }

    srxr::FrameHookSettings settingsWithLog(const std::filesystem::path& logFile) const
    {
        srxr::FrameHookSettings settings;
        settings.logFile = logFile;
        settings.logQueueLines = 64;
        settings.timingWindowNs = 100 * kMs;
        settings.timingCapacityFrames = 64;
        return settings;
    }
    std::filesystem::path goodLog(const char* name = "layer.log") const { return m_dir.path() / "logs" / name; }
    // A log path that can't be opened: its folder would sit under a regular file.
    std::filesystem::path unopenableLog() const
    {
        const std::filesystem::path blocker = m_dir.path() / "not-a-folder";
        srxr_test::writeTextFile(blocker, "x");
        return blocker / "logs" / "layer.log";
    }

    // A layer the entry points route to, as the loader would reach it.
    std::unique_ptr<srxr::FrameHookLayer> makeActiveLayer(const srxr::FrameHookSettings& settings,
        srxr::FrameHookLayer::ClockNs clock = &srxr_test::fakeClockNs)
    {
        auto layer = std::make_unique<srxr::FrameHookLayer>(SRXR_LAYER_NAME, settings, clock);
        srxr::setActiveLayerForTesting(layer.get());
        return layer;
    }

    static XrResult negotiate(XrNegotiateApiLayerRequest* request)
    {
        const XrNegotiateLoaderInfo info = loaderInfo();
        return srxr::negotiateLoaderApiLayerInterface(&info, SRXR_LAYER_NAME, request);
    }

    static PFN_xrVoidFunction lookup(const XrNegotiateApiLayerRequest& request, XrInstance instance, const char* name, XrResult* result = nullptr)
    {
        PFN_xrVoidFunction function = sentinel();
        const XrResult r = request.getInstanceProcAddr(instance, name, &function);
        if (result != nullptr) *result = r;
        return function;
    }

    // Runs count frames through the layer's hooked functions; returns how many calls didn't return XR_SUCCESS.
    static int runFrames(PFN_xrWaitFrame waitFrame, PFN_xrEndFrame endFrame, XrSession session, int count,
                         std::chrono::milliseconds pause = std::chrono::milliseconds(0))
    {
        int failures = 0;
        for (int i = 0; i < count; ++i) {
            XrFrameWaitInfo waitInfo = xrStruct<XrFrameWaitInfo>(XR_TYPE_FRAME_WAIT_INFO);
            XrFrameState state = xrStruct<XrFrameState>(XR_TYPE_FRAME_STATE);
            if (waitFrame(session, &waitInfo, &state) != XR_SUCCESS) ++failures;
            XrFrameEndInfo endInfo = xrStruct<XrFrameEndInfo>(XR_TYPE_FRAME_END_INFO);
            endInfo.displayTime = state.predictedDisplayTime;
            endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            if (endFrame(session, &endInfo) != XR_SUCCESS) ++failures;
            if (pause.count() > 0) std::this_thread::sleep_for(pause);
        }
        return failures;
    }

    srxr_test::TempDir m_dir;
};

// Test suites named after the plan's modules.
class LayerDispatch : public FrameHookLayerFixture
{
};
class FrameHook : public FrameHookLayerFixture
{
};

namespace
{
// One summary line, in the format FrameHookLayer.h gives (20f5036).
struct Summary {
    unsigned frames = 0;
    double spanMs = 0, waitMean = 0, waitP99 = 0, waitMax = 0, endMean = 0, endP99 = 0, endMax = 0;
    double layerMean = 0, layerP99 = 0, layerMax = 0;  // the layer's own time per frame
    unsigned missed = 0, droppedSamples = 0;
    unsigned long long lockMisses = 0, lostLines = 0, exceptions = 0;
};

// True when the line holds a complete summary in the documented format.
bool parseSummary(const std::string& line, Summary& s)
{
    const size_t at = line.find("frames ");
    if (at == std::string::npos) return false;
    const int fields = std::sscanf(line.c_str() + at,
        "frames %u in %lf ms | wait ms mean %lf p99 %lf max %lf | end ms mean %lf p99 %lf max %lf | "
        "layer ms per frame mean %lf p99 %lf max %lf | missed %u | dropped %u, lock misses %llu, log lines %llu, exceptions %llu",
        &s.frames, &s.spanMs, &s.waitMean, &s.waitP99, &s.waitMax, &s.endMean, &s.endP99, &s.endMax, &s.layerMean, &s.layerP99,
        &s.layerMax, &s.missed, &s.droppedSamples, &s.lockMisses, &s.lostLines, &s.exceptions);
    return fields == 16;
}
}  // namespace

// ---------------------------------------------------------------------------------
// UT-24 LayerDispatch

TEST_F(LayerDispatch, UT24_NegotiationWithMockLoaderSucceeds)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    const XrNegotiateLoaderInfo info = loaderInfo();
    XrNegotiateApiLayerRequest request = emptyRequest();

    ASSERT_EQ(XR_SUCCESS, srxr::negotiateLoaderApiLayerInterface(&info, SRXR_LAYER_NAME, &request));
    EXPECT_EQ(static_cast<uint32_t>(XR_CURRENT_LOADER_API_LAYER_VERSION), request.layerInterfaceVersion);
    EXPECT_GE(request.layerApiVersion, info.minApiVersion);
    EXPECT_LE(request.layerApiVersion, info.maxApiVersion);
    EXPECT_TRUE(request.getInstanceProcAddr != nullptr);
    EXPECT_TRUE(request.createApiLayerInstance != nullptr);
    EXPECT_EQ(XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST, request.structType);
    EXPECT_EQ(static_cast<uint32_t>(XR_API_LAYER_INFO_STRUCT_VERSION), request.structVersion);
    EXPECT_EQ(sizeof(XrNegotiateApiLayerRequest), request.structSize);
}

TEST_F(LayerDispatch, UT24_CreateInstancePassesNextLinkOnAndCreateInfoUnchanged)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));

    LoaderChain chain;
    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));

    const srxr_test::FakeNext& f = fakeNext();
    ASSERT_EQ(1, f.createCalls);
    EXPECT_EQ(f.lastCreatedInstance, instance);

    // The next layer gets the link after ours; the rest of the layer create info is the loader's.
    ASSERT_TRUE(f.createHadLayerInfo);
    EXPECT_EQ(&chain.downstream, f.createLayerInfoCopy.nextInfo);
    EXPECT_EQ(chain.createInfo.structType, f.createLayerInfoCopy.structType);
    EXPECT_EQ(chain.createInfo.structVersion, f.createLayerInfoCopy.structVersion);
    EXPECT_EQ(chain.createInfo.structSize, f.createLayerInfoCopy.structSize);
    EXPECT_EQ(chain.createInfo.loaderInstance, f.createLayerInfoCopy.loaderInstance);
    EXPECT_STREQ(chain.createInfo.settings_file_location, f.createLayerInfoCopy.settings_file_location);
    // The loader's own structs aren't changed.
    EXPECT_EQ(&chain.ours, chain.createInfo.nextInfo);
    EXPECT_EQ(&chain.downstream, chain.ours.next);

    // The game's instance create info reaches the next layer unchanged.
    EXPECT_EQ(XR_TYPE_INSTANCE_CREATE_INFO, f.createInfoCopy.type);
    EXPECT_EQ(game.next, f.createInfoCopy.next);
    EXPECT_EQ(game.createFlags, f.createInfoCopy.createFlags);
    EXPECT_STREQ("UT fake game", f.createInfoCopy.applicationInfo.applicationName);
    EXPECT_EQ(7u, f.createInfoCopy.applicationInfo.applicationVersion);
    EXPECT_STREQ("UT engine", f.createInfoCopy.applicationInfo.engineName);
    EXPECT_EQ(3u, f.createInfoCopy.applicationInfo.engineVersion);
    EXPECT_EQ(game.applicationInfo.apiVersion, f.createInfoCopy.applicationInfo.apiVersion);
    ASSERT_EQ(2u, f.createExtensions.size());
    EXPECT_EQ(std::string(kGameExtensions[0]), f.createExtensions[0]);
    EXPECT_EQ(std::string(kGameExtensions[1]), f.createExtensions[1]);
    EXPECT_TRUE(f.createApiLayers.empty());
}

TEST_F(LayerDispatch, UT24_UnhookedCallReachesNextLayerUnchanged)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    LoaderChain chain;
    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));

    // Every function the layer doesn't hook is the next layer's own pointer.
    for (const char* name : kUnhookedNames) {
        SCOPED_TRACE(name);
        XrResult result = XR_ERROR_RUNTIME_FAILURE;
        const PFN_xrVoidFunction function = lookup(request, instance, name, &result);
        EXPECT_EQ(XR_SUCCESS, result);
        EXPECT_TRUE(function == fakeFunction(name));
        EXPECT_EQ(instance, fakeNext().gipaInstance);
        EXPECT_STREQ(name, fakeNext().gipaName);
    }

    // Called through that pointer, the arguments reach the next layer and its result comes back.
    const auto createSession = reinterpret_cast<PFN_xrCreateSession>(lookup(request, instance, "xrCreateSession"));
    XrSessionCreateInfo sessionInfo = xrStruct<XrSessionCreateInfo>(XR_TYPE_SESSION_CREATE_INFO);
    sessionInfo.systemId = 42;
    XrSession session = XR_NULL_HANDLE;
    fakeNext().createSessionResult = XR_ERROR_GRAPHICS_DEVICE_INVALID;
    EXPECT_EQ(XR_ERROR_GRAPHICS_DEVICE_INVALID, createSession(instance, &sessionInfo, &session));
    EXPECT_EQ(1, fakeNext().createSessionCalls);
    EXPECT_EQ(instance, fakeNext().createSessionInstance);
    EXPECT_EQ(&sessionInfo, fakeNext().createSessionInfo);
    EXPECT_EQ(&session, fakeNext().createSessionOut);

    // A name the next layer doesn't know: its error and null pointer come back.
    XrResult result = XR_SUCCESS;
    const PFN_xrVoidFunction unknown = lookup(request, instance, "xrUtNoSuchFunction", &result);
    EXPECT_EQ(XR_ERROR_FUNCTION_UNSUPPORTED, result);
    EXPECT_TRUE(unknown == nullptr);
}

TEST_F(LayerDispatch, UT24_MissingExtensionIsNotEnabledAndIsLogged)
{
    GTEST_SKIP() << "Not covered yet: the layer skeleton (20f5036) enables no extensions. "
                    "Write this part of UT-24 when LayerDispatch enables its first one.";
}

TEST_F(LayerDispatch, UT24_AfterSetupFailureEveryCallPassesStraightThrough)
{
    struct Case {
        const char* what;
        std::filesystem::path log;
    };
    const Case cases[] = {
        {"log file can't be opened", unopenableLog()},
        {"empty log path", std::filesystem::path()},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        srxr_test::resetFakeNext();
        auto layer = makeActiveLayer(settingsWithLog(c.log));
        XrNegotiateApiLayerRequest request = emptyRequest();
        ASSERT_EQ(XR_SUCCESS, negotiate(&request));

        // The game's instance is still created, through the next layer.
        LoaderChain chain;
        const XrInstanceCreateInfo game = gameCreateInfo();
        XrInstance instance = XR_NULL_HANDLE;
        ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
        EXPECT_EQ(1, fakeNext().createCalls);
        EXPECT_EQ(fakeNext().lastCreatedInstance, instance);
        EXPECT_EQ(&chain.downstream, fakeNext().createLayerInfoCopy.nextInfo);
        EXPECT_FALSE(layer->log().running());

        // Nothing is hooked: every function, the four the layer normally hooks included,
        // is the next layer's own.
        for (const char* name : kHookedNames) {
            SCOPED_TRACE(name);
            XrResult result = XR_ERROR_RUNTIME_FAILURE;
            EXPECT_TRUE(lookup(request, instance, name, &result) == fakeFunction(name));
            EXPECT_EQ(XR_SUCCESS, result);
        }
        for (const char* name : kUnhookedNames) {
            SCOPED_TRACE(name);
            EXPECT_TRUE(lookup(request, instance, name) == fakeFunction(name));
        }
        srxr::setActiveLayerForTesting(nullptr);
    }
}

TEST_F(LayerDispatch, UT24_StepsAsideWhenNextLayerLacksDestroyInstance)
{
    // Without its own xrDestroyInstance hook the layer couldn't stop its log thread, so it
    // hooks nothing and starts no log for that instance.
    fakeNext().hideDestroyInstance = true;
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    LoaderChain chain;
    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
    EXPECT_EQ(fakeNext().lastCreatedInstance, instance);
    EXPECT_FALSE(layer->log().running());

    for (const char* name : {"xrGetInstanceProcAddr", "xrWaitFrame", "xrEndFrame", "xrCreateSession"}) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(lookup(request, instance, name) == fakeFunction(name));
    }
    // xrDestroyInstance: the next layer's own answer comes back.
    XrResult result = XR_SUCCESS;
    EXPECT_TRUE(lookup(request, instance, "xrDestroyInstance", &result) == nullptr);
    EXPECT_EQ(XR_ERROR_FUNCTION_UNSUPPORTED, result);
}

TEST_F(LayerDispatch, UT24_StepsAsideWhenSetupThrows)
{
    // The next layer throws while the layer resolves xrDestroyInstance for its setup.
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    LoaderChain chain;
    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    fakeNext().throwOnceInGipaFor = "xrDestroyInstance";
    // The game still gets the next layer's instance and result.
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
    EXPECT_EQ(1, fakeNext().createCalls);
    EXPECT_EQ(fakeNext().lastCreatedInstance, instance);
    EXPECT_FALSE(layer->log().running());
    EXPECT_EQ(1u, layer->caughtExceptions());
    for (const char* name : kHookedNames) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(lookup(request, instance, name) == fakeFunction(name));
    }
}

// ---------------------------------------------------------------------------------
// UT-15 FrameHook, partly: what exists of "frame passed through unchanged".

TEST_F(FrameHook, UT15_HookedFramePassesThroughUnchanged)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    LoaderChain chain;
    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));

    const auto waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(request, instance, "xrWaitFrame"));
    const auto endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(request, instance, "xrEndFrame"));
    ASSERT_TRUE(waitFrame != nullptr && reinterpret_cast<PFN_xrVoidFunction>(waitFrame) != sentinel());
    ASSERT_TRUE(endFrame != nullptr && reinterpret_cast<PFN_xrVoidFunction>(endFrame) != sentinel());
    const XrSession session = fakeHandle<XrSession>(0x5001);

    // xrWaitFrame: the arguments go down, the runtime's frame state and result come back.
    XrBaseOutStructure stateExtension{};
    XrFrameWaitInfo waitInfo = xrStruct<XrFrameWaitInfo>(XR_TYPE_FRAME_WAIT_INFO);
    XrFrameState state = xrStruct<XrFrameState>(XR_TYPE_FRAME_STATE);
    state.next = &stateExtension;
    const XrTime predicted = fakeNext().nextDisplayTime;
    fakeNext().waitResult = XR_SESSION_LOSS_PENDING;  // a success code that isn't XR_SUCCESS
    EXPECT_EQ(XR_SESSION_LOSS_PENDING, waitFrame(session, &waitInfo, &state));
    EXPECT_EQ(1, fakeNext().waitCalls);
    EXPECT_EQ(session, fakeNext().waitSession);
    EXPECT_TRUE(fakeNext().waitHadInfo);
    EXPECT_EQ(XR_TYPE_FRAME_WAIT_INFO, fakeNext().waitInfoCopy.type);
    EXPECT_EQ(nullptr, fakeNext().waitInfoCopy.next);
    EXPECT_EQ(static_cast<void*>(&stateExtension), fakeNext().waitStateNext);
    EXPECT_EQ(XR_TYPE_FRAME_STATE, state.type);
    EXPECT_EQ(static_cast<void*>(&stateExtension), state.next);
    EXPECT_EQ(predicted, state.predictedDisplayTime);
    EXPECT_EQ(fakeNext().displayPeriod, state.predictedDisplayPeriod);
    EXPECT_EQ(static_cast<XrBool32>(XR_TRUE), state.shouldRender);

    // xrEndFrame: the frame and its layers reach the runtime unchanged, the result comes back.
    XrCompositionLayerProjection projection = xrStruct<XrCompositionLayerProjection>(XR_TYPE_COMPOSITION_LAYER_PROJECTION);
    projection.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    projection.space = fakeHandle<XrSpace>(0x7001);
    XrCompositionLayerQuad quad = xrStruct<XrCompositionLayerQuad>(XR_TYPE_COMPOSITION_LAYER_QUAD);
    quad.space = fakeHandle<XrSpace>(0x7002);
    const XrCompositionLayerBaseHeader* layers[] = {
        reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection),
        reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad),
    };
    XrFrameEndInfo endInfo = xrStruct<XrFrameEndInfo>(XR_TYPE_FRAME_END_INFO);
    endInfo.displayTime = state.predictedDisplayTime;
    endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
    endInfo.layerCount = 2;
    endInfo.layers = layers;
    fakeNext().endResult = XR_SESSION_LOSS_PENDING;
    EXPECT_EQ(XR_SESSION_LOSS_PENDING, endFrame(session, &endInfo));
    EXPECT_EQ(1, fakeNext().endCalls);
    EXPECT_EQ(session, fakeNext().endSession);
    ASSERT_TRUE(fakeNext().endHadInfo);
    EXPECT_EQ(XR_TYPE_FRAME_END_INFO, fakeNext().endInfoCopy.type);
    EXPECT_EQ(nullptr, fakeNext().endInfoCopy.next);
    EXPECT_EQ(endInfo.displayTime, fakeNext().endInfoCopy.displayTime);
    EXPECT_EQ(XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND, fakeNext().endInfoCopy.environmentBlendMode);
    ASSERT_EQ(2u, fakeNext().endLayersSeen);
    EXPECT_EQ(layers[0], fakeNext().endLayers[0]);
    EXPECT_EQ(layers[1], fakeNext().endLayers[1]);
    EXPECT_EQ(static_cast<XrCompositionLayerFlags>(XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT), projection.layerFlags);
    EXPECT_EQ(fakeHandle<XrSpace>(0x7001), projection.space);
    EXPECT_EQ(fakeHandle<XrSpace>(0x7002), quad.space);

    // Errors come back unchanged too. The failing xrWaitFrame leaves the frame state alone.
    XrFrameState lostState = xrStruct<XrFrameState>(XR_TYPE_FRAME_STATE);
    fakeNext().waitResult = XR_ERROR_SESSION_LOST;
    EXPECT_EQ(XR_ERROR_SESSION_LOST, waitFrame(session, &waitInfo, &lostState));
    EXPECT_EQ(0, lostState.predictedDisplayTime);
    EXPECT_EQ(0, lostState.predictedDisplayPeriod);
    fakeNext().endResult = XR_ERROR_CALL_ORDER_INVALID;
    EXPECT_EQ(XR_ERROR_CALL_ORDER_INVALID, endFrame(session, &endInfo));
    EXPECT_EQ(2, fakeNext().waitCalls);
    EXPECT_EQ(2, fakeNext().endCalls);

    // And frames carry on normally after the errors.
    fakeNext().waitResult = XR_SUCCESS;
    fakeNext().endResult = XR_SUCCESS;
    EXPECT_EQ(0, runFrames(waitFrame, endFrame, session, 3));
    EXPECT_EQ(5, fakeNext().waitCalls);
    EXPECT_EQ(5, fakeNext().endCalls);
}

TEST_F(FrameHook, UT15_SteppedAsideFrameGoesStraightToRuntime)
{
    auto layer = makeActiveLayer(settingsWithLog(unopenableLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    LoaderChain chain;
    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));

    // The game gets the runtime's own frame functions, so the layer can't touch the frame.
    const PFN_xrVoidFunction waitFrame = lookup(request, instance, "xrWaitFrame");
    const PFN_xrVoidFunction endFrame = lookup(request, instance, "xrEndFrame");
    EXPECT_TRUE(waitFrame == fakeFunction("xrWaitFrame"));
    EXPECT_TRUE(endFrame == fakeFunction("xrEndFrame"));
}

// ---------------------------------------------------------------------------------
// UT-15 FrameHook, M3: "Disable the layer, then inject a renderer error" -> "Frame
// passed through unchanged both times". Written from src/varjo/README.md (M3 sections),
// FrameHookLayer.h, FrameHookSettings.h, MaskSettings.h and MaskRenderer.h (9ce8187).
// "Disable" is mode off (hooks nothing) and mode passthrough (M2 behaviour); the
// renderer errors are a fake MaskRenderer (FakeMaskRenderer.hpp) failing to start or to
// draw, plus the other documented fallbacks: no ALPHA_BLEND, no D3D11 binding, the
// runtime refusing the masked frame. A frame "passed through unchanged" is the game's
// own XrFrameEndInfo (same pointer, OPAQUE, its layer flags) reaching the fake runtime.

namespace
{
const char* const kMaskHookNames[] = {"xrCreateSession", "xrDestroySession", "xrCreateSwapchain", "xrDestroySwapchain",
    "xrAcquireSwapchainImage", "xrWaitSwapchainImage", "xrReleaseSwapchainImage", "xrLocateViews"};
constexpr int64_t kDxgiR8G8B8A8UnormSrgb = 29;
constexpr int32_t kEyeWidth = 1000;
constexpr int32_t kEyeHeight = 800;
constexpr XrCompositionLayerFlags kMaskFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
constexpr XrSystemId kSystemId = 0x5157;

srxr::MaskSettingsLoad maskLoad(srxr::LayerMode mode)
{
    srxr::MaskSettingsLoad load;
    load.settings = srxr::defaultMaskSettings();
    load.settings.mode = mode;
    return load;
}

// The game: an instance, a D3D11 session, one swapchain per eye, and its frame structs
// of the latest frame (kept so a test can see what the layer passed down).
struct MaskGame {
    LoaderChain chain;
    XrNegotiateApiLayerRequest request = emptyRequest();
    XrInstance instance = XR_NULL_HANDLE;
    PFN_xrWaitFrame waitFrame = nullptr;
    PFN_xrEndFrame endFrame = nullptr;
    PFN_xrCreateSession createSession = nullptr;
    PFN_xrDestroySession destroySession = nullptr;
    PFN_xrCreateSwapchain createSwapchain = nullptr;
    PFN_xrDestroySwapchain destroySwapchain = nullptr;
    PFN_xrAcquireSwapchainImage acquire = nullptr;
    PFN_xrWaitSwapchainImage waitImage = nullptr;
    PFN_xrReleaseSwapchainImage release = nullptr;
    PFN_xrLocateViews locateViews = nullptr;
    PFN_xrDestroyInstance destroyInstance = nullptr;

    void* device = reinterpret_cast<void*>(static_cast<uintptr_t>(0xD3D11));
    srxr_test::FakeGraphicsBindingD3D11 binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, nullptr};
    XrSessionCreateInfo sessionInfo{};
    XrSession session = XR_NULL_HANDLE;
    XrSwapchain swapchains[2] = {};
    XrSpace space = fakeHandle<XrSpace>(0x7001);
    XrRect2Di rects[2] = {{{0, 0}, {kEyeWidth, kEyeHeight}}, {{0, 0}, {kEyeWidth, kEyeHeight}}};
    XrCompositionLayerFlags gameFlags = XR_COMPOSITION_LAYER_CORRECT_CHROMATIC_ABERRATION_BIT;
    // How the next frames run (a test changes these between frames).
    bool skipWait[2] = {false, false};  // release the eye's image without waiting on it
    XrSpace locateSpace = XR_NULL_HANDLE;  // non-null: views located in this space instead of space
    XrViewConfigurationType locateConfig = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    XrSpace extraLocateSpace = XR_NULL_HANDLE;  // non-null: a second locate (culling, say) in this space after the first
    uint32_t submittedViewCount = 2;  // views in the projection layer
    // Called after each eye's xrReleaseSwapchainImage returned (a test publishes a new box
    // between the two eyes with it). Empty: nothing; an empty std::function doesn't allocate.
    std::function<void(int eye)> afterRelease;

    // The latest frame.
    XrViewState viewState{};
    XrView views[4] = {};
    XrView extraViews[4] = {};
    uint32_t viewCount = 0;
    uint32_t acquired[2] = {};
    XrResult releaseResults[2] = {};
    XrCompositionLayerProjectionView projectionViews[4] = {};
    XrCompositionLayerProjection projection{};
    const XrCompositionLayerBaseHeader* layers[1] = {};
    XrFrameEndInfo endInfo{};
    XrResult endResult = XR_SUCCESS;
    // Byte copies of the frame structs taken just before xrEndFrame.
    XrCompositionLayerProjectionView projectionViewsBefore[4] = {};
    XrCompositionLayerProjection projectionBefore{};
    const XrCompositionLayerBaseHeader* layersBefore[1] = {};
    XrFrameEndInfo endInfoBefore{};

    bool gameStructsUnchanged() const
    {
        return std::memcmp(projectionViews, projectionViewsBefore, sizeof(projectionViews)) == 0 &&
               std::memcmp(&projection, &projectionBefore, sizeof(projection)) == 0 &&
               std::memcmp(layers, layersBefore, sizeof(layers)) == 0 && std::memcmp(&endInfo, &endInfoBefore, sizeof(endInfo)) == 0;
    }

    // One frame as a D3D11 game runs it: wait, locate the views, acquire, wait and release
    // each eye's image, end the frame with one projection layer. Returns the number of
    // calls that didn't return XR_SUCCESS. No gtest assertions, so it can run while
    // allocations are counted.
    int frame()
    {
        int failures = 0;
        XrFrameWaitInfo waitInfo = xrStruct<XrFrameWaitInfo>(XR_TYPE_FRAME_WAIT_INFO);
        XrFrameState state = xrStruct<XrFrameState>(XR_TYPE_FRAME_STATE);
        if (waitFrame(session, &waitInfo, &state) != XR_SUCCESS) ++failures;

        XrViewLocateInfo locateInfo = xrStruct<XrViewLocateInfo>(XR_TYPE_VIEW_LOCATE_INFO);
        locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locateInfo.displayTime = state.predictedDisplayTime;
        locateInfo.viewConfigurationType = locateConfig;
        locateInfo.space = locateSpace != XR_NULL_HANDLE ? locateSpace : space;
        viewState = xrStruct<XrViewState>(XR_TYPE_VIEW_STATE);
        for (XrView& v : views) v = xrStruct<XrView>(XR_TYPE_VIEW);
        viewCount = 0;
        if (locateViews(session, &locateInfo, &viewState, 4, &viewCount, views) != XR_SUCCESS) ++failures;
        if (extraLocateSpace != XR_NULL_HANDLE) {
            XrViewLocateInfo extraInfo = locateInfo;
            extraInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            extraInfo.space = extraLocateSpace;
            XrViewState extraState = xrStruct<XrViewState>(XR_TYPE_VIEW_STATE);
            for (XrView& v : extraViews) v = xrStruct<XrView>(XR_TYPE_VIEW);
            uint32_t extraCount = 0;
            if (locateViews(session, &extraInfo, &extraState, 4, &extraCount, extraViews) != XR_SUCCESS) ++failures;
        }

        for (int e = 0; e < 2; ++e) {
            XrSwapchainImageAcquireInfo acquireInfo = xrStruct<XrSwapchainImageAcquireInfo>(XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO);
            if (acquire(swapchains[e], &acquireInfo, &acquired[e]) != XR_SUCCESS) ++failures;
            XrSwapchainImageWaitInfo imageWaitInfo = xrStruct<XrSwapchainImageWaitInfo>(XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO);
            imageWaitInfo.timeout = XR_INFINITE_DURATION;
            if (!skipWait[e] && waitImage(swapchains[e], &imageWaitInfo) != XR_SUCCESS) ++failures;
            XrSwapchainImageReleaseInfo releaseInfo = xrStruct<XrSwapchainImageReleaseInfo>(XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO);
            releaseResults[e] = release(swapchains[e], &releaseInfo);
            if (releaseResults[e] != XR_SUCCESS) ++failures;
            if (afterRelease) afterRelease(e);
        }

        for (int e = 0; e < 4; ++e) {
            const int eye = e < 2 ? e : 1;  // views 2 and 3 (quad views) repeat eye 1's image
            projectionViews[e] = xrStruct<XrCompositionLayerProjectionView>(XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW);
            projectionViews[e].pose = views[eye].pose;
            projectionViews[e].fov = views[eye].fov;
            projectionViews[e].subImage.swapchain = swapchains[eye];
            projectionViews[e].subImage.imageRect = rects[eye];
            projectionViews[e].subImage.imageArrayIndex = 0;
        }
        projection = xrStruct<XrCompositionLayerProjection>(XR_TYPE_COMPOSITION_LAYER_PROJECTION);
        projection.layerFlags = gameFlags;
        projection.space = space;
        projection.viewCount = submittedViewCount;
        projection.views = projectionViews;
        layers[0] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
        endInfo = xrStruct<XrFrameEndInfo>(XR_TYPE_FRAME_END_INFO);
        endInfo.displayTime = state.predictedDisplayTime;
        endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        endInfo.layerCount = 1;
        endInfo.layers = layers;
        std::memcpy(projectionViewsBefore, projectionViews, sizeof(projectionViews));
        std::memcpy(&projectionBefore, &projection, sizeof(projection));
        std::memcpy(layersBefore, layers, sizeof(layers));
        std::memcpy(&endInfoBefore, &endInfo, sizeof(endInfo));
        endResult = endFrame(session, &endInfo);
        if (endResult != XR_SUCCESS) ++failures;
        return failures;
    }

    int frames(int count, std::chrono::milliseconds pause = std::chrono::milliseconds(0))
    {
        int failures = 0;
        for (int i = 0; i < count; ++i) {
            failures += frame();
            if (pause.count() > 0) std::this_thread::sleep_for(pause);
        }
        return failures;
    }
};

// The last xrEndFrame the runtime got is the game's own frame, as the game sent it.
void expectGamesFrameWentDown(const MaskGame& g)
{
    const srxr_test::FakeNext& f = fakeNext();
    EXPECT_TRUE(g.gameStructsUnchanged());
    EXPECT_EQ(&g.endInfo, f.endInfoPtr);
    EXPECT_EQ(XR_ENVIRONMENT_BLEND_MODE_OPAQUE, f.endInfoCopy.environmentBlendMode);
    EXPECT_EQ(g.endInfo.displayTime, f.endInfoCopy.displayTime);
    ASSERT_EQ(1u, f.endInfoCopy.layerCount);
    EXPECT_EQ(g.layers[0], f.endLayers[0]);
    ASSERT_TRUE(f.endHadProjection);
    EXPECT_EQ(g.gameFlags, f.endProjectionCopy.layerFlags);
    EXPECT_EQ(g.space, f.endProjectionCopy.space);
    EXPECT_EQ(static_cast<const XrCompositionLayerProjectionView*>(g.projectionViews), f.endProjectionCopy.views);
}

// The last xrEndFrame the runtime got is the masked copy: ALPHA_BLEND, the game's flags
// plus source alpha and unpremultiplied alpha, everything else as the game sent it; the
// game's own structs untouched.
void expectMaskedFrameWentDown(const MaskGame& g)
{
    const srxr_test::FakeNext& f = fakeNext();
    EXPECT_TRUE(g.gameStructsUnchanged());
    EXPECT_NE(&g.endInfo, f.endInfoPtr);
    EXPECT_EQ(XR_TYPE_FRAME_END_INFO, f.endInfoCopy.type);
    EXPECT_EQ(XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND, f.endInfoCopy.environmentBlendMode);
    EXPECT_EQ(g.endInfo.displayTime, f.endInfoCopy.displayTime);
    EXPECT_EQ(g.endInfo.next, f.endInfoCopy.next);
    ASSERT_EQ(1u, f.endInfoCopy.layerCount);
    ASSERT_TRUE(f.endHadProjection);
    EXPECT_EQ(XR_TYPE_COMPOSITION_LAYER_PROJECTION, f.endProjectionCopy.type);
    EXPECT_EQ(g.gameFlags | kMaskFlags, f.endProjectionCopy.layerFlags);
    EXPECT_EQ(g.space, f.endProjectionCopy.space);
    EXPECT_EQ(g.projection.next, f.endProjectionCopy.next);
    ASSERT_EQ(2u, f.endProjectionCopy.viewCount);
    for (int e = 0; e < 2; ++e) {
        SCOPED_TRACE(e);
        const XrCompositionLayerProjectionView& sent = f.endProjectionViews[e];
        const XrCompositionLayerProjectionView& game = g.projectionViews[e];
        EXPECT_EQ(0, std::memcmp(&game.pose, &sent.pose, sizeof(XrPosef)));
        EXPECT_EQ(0, std::memcmp(&game.fov, &sent.fov, sizeof(XrFovf)));
        EXPECT_EQ(game.subImage.swapchain, sent.subImage.swapchain);
        EXPECT_EQ(game.subImage.imageArrayIndex, sent.subImage.imageArrayIndex);
        EXPECT_EQ(0, std::memcmp(&game.subImage.imageRect, &sent.subImage.imageRect, sizeof(XrRect2Di)));
    }
}

// Log lines that report the fallback cause (not the once-a-second mask summary).
size_t fallbackLines(const std::vector<std::string>& lines, const std::string& cause)
{
    size_t n = 0;
    for (const std::string& line : lines) {
        if (line.find("Masking off for this session") != std::string::npos && line.find(cause) != std::string::npos) ++n;
    }
    return n;
}

// A frame-path log line (LayerLog::write) is dropped, and counted, when the writer holds
// the queue at that moment (LayerLog.h). So a line logged once from the frame path is
// there exactly once, or missing with a dropped line counted; never twice, never lost
// silently.
void expectFramePathLineOnce(size_t count, uint64_t droppedLines, const char* what)
{
    EXPECT_LE(count, 1u) << what;
    if (count == 0) EXPECT_GT(droppedLines, 0u) << what << " missing from the log, and no dropped line counted";
}

srxr::mask::Fov toFov(const XrFovf& f) { return {f.angleLeft, f.angleRight, f.angleUp, f.angleDown}; }
srxr::detection::Pose toPose(const XrPosef& p)
{
    srxr::detection::Pose pose;
    pose.orientation = {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w};
    pose.position = {p.position.x, p.position.y, p.position.z};
    return pose;
}
}  // namespace

class FrameHookMask : public FrameHook
{
protected:
    void SetUp() override
    {
        FrameHook::SetUp();
        srxr_test::resetFakeRenderer();
    }

    srxr::FrameHookSettings maskSettings(srxr::LayerMode mode)
    {
        srxr::FrameHookSettings settings = settingsWithLog(goodLog());
        settings.loadMaskSettings = [mode]() { return maskLoad(mode); };
        settings.makeMaskRenderer = srxr_test::fakeMaskRendererFactory();
        return settings;
    }

    void startInstance(MaskGame& g)
    {
        ASSERT_EQ(XR_SUCCESS, negotiate(&g.request));
        const XrInstanceCreateInfo game = gameCreateInfo();
        ASSERT_EQ(XR_SUCCESS, g.request.createApiLayerInstance(&game, &g.chain.createInfo, &g.instance));
        g.waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(g.request, g.instance, "xrWaitFrame"));
        g.endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(g.request, g.instance, "xrEndFrame"));
        g.createSession = reinterpret_cast<PFN_xrCreateSession>(lookup(g.request, g.instance, "xrCreateSession"));
        g.destroySession = reinterpret_cast<PFN_xrDestroySession>(lookup(g.request, g.instance, "xrDestroySession"));
        g.createSwapchain = reinterpret_cast<PFN_xrCreateSwapchain>(lookup(g.request, g.instance, "xrCreateSwapchain"));
        g.destroySwapchain = reinterpret_cast<PFN_xrDestroySwapchain>(lookup(g.request, g.instance, "xrDestroySwapchain"));
        g.acquire = reinterpret_cast<PFN_xrAcquireSwapchainImage>(lookup(g.request, g.instance, "xrAcquireSwapchainImage"));
        g.waitImage = reinterpret_cast<PFN_xrWaitSwapchainImage>(lookup(g.request, g.instance, "xrWaitSwapchainImage"));
        g.release = reinterpret_cast<PFN_xrReleaseSwapchainImage>(lookup(g.request, g.instance, "xrReleaseSwapchainImage"));
        g.locateViews = reinterpret_cast<PFN_xrLocateViews>(lookup(g.request, g.instance, "xrLocateViews"));
        g.destroyInstance = reinterpret_cast<PFN_xrDestroyInstance>(lookup(g.request, g.instance, "xrDestroyInstance"));
        for (PFN_xrVoidFunction f : {reinterpret_cast<PFN_xrVoidFunction>(g.waitFrame), reinterpret_cast<PFN_xrVoidFunction>(g.endFrame),
                 reinterpret_cast<PFN_xrVoidFunction>(g.createSession), reinterpret_cast<PFN_xrVoidFunction>(g.destroySession),
                 reinterpret_cast<PFN_xrVoidFunction>(g.createSwapchain), reinterpret_cast<PFN_xrVoidFunction>(g.destroySwapchain),
                 reinterpret_cast<PFN_xrVoidFunction>(g.acquire), reinterpret_cast<PFN_xrVoidFunction>(g.waitImage),
                 reinterpret_cast<PFN_xrVoidFunction>(g.release), reinterpret_cast<PFN_xrVoidFunction>(g.locateViews),
                 reinterpret_cast<PFN_xrVoidFunction>(g.destroyInstance)}) {
            ASSERT_TRUE(f != nullptr && f != sentinel());
        }
    }

    void startSession(MaskGame& g, XrStructureType bindingType = XR_TYPE_GRAPHICS_BINDING_D3D11_KHR)
    {
        g.binding.type = bindingType;
        g.binding.device = g.device;
        g.sessionInfo = xrStruct<XrSessionCreateInfo>(XR_TYPE_SESSION_CREATE_INFO);
        g.sessionInfo.next = &g.binding;
        g.sessionInfo.systemId = kSystemId;
        ASSERT_EQ(XR_SUCCESS, g.createSession(g.instance, &g.sessionInfo, &g.session));
        ASSERT_EQ(fakeHandle<XrSession>(srxr_test::kFakeSessionHandle), g.session);
        for (int e = 0; e < 2; ++e) {
            XrSwapchainCreateInfo info = xrStruct<XrSwapchainCreateInfo>(XR_TYPE_SWAPCHAIN_CREATE_INFO);
            info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
            info.format = kDxgiR8G8B8A8UnormSrgb;
            info.sampleCount = 1;
            info.width = static_cast<uint32_t>(kEyeWidth);
            info.height = static_cast<uint32_t>(kEyeHeight);
            info.faceCount = 1;
            info.arraySize = 1;
            info.mipCount = 1;
            ASSERT_EQ(XR_SUCCESS, g.createSwapchain(g.session, &info, &g.swapchains[e]));
            ASSERT_EQ(fakeHandle<XrSwapchain>(srxr_test::kFakeSwapchainBase + 1 + e), g.swapchains[e]);
        }
    }

    // Destroys the swapchains, the session and the instance, so the log is complete.
    void endGame(MaskGame& g)
    {
        for (XrSwapchain s : g.swapchains) {
            if (s != XR_NULL_HANDLE) EXPECT_EQ(XR_SUCCESS, g.destroySwapchain(s));
        }
        if (g.session != XR_NULL_HANDLE) EXPECT_EQ(XR_SUCCESS, g.destroySession(g.session));
        EXPECT_EQ(XR_SUCCESS, g.destroyInstance(g.instance));
    }
};

TEST_F(FrameHookMask, UT15_ModeOffHooksNothingSoFramesGoStraightToRuntime)
{
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Off));
    MaskGame g;
    ASSERT_EQ(XR_SUCCESS, negotiate(&g.request));
    const XrInstanceCreateInfo game = gameCreateInfo();
    ASSERT_EQ(XR_SUCCESS, g.request.createApiLayerInstance(&game, &g.chain.createInfo, &g.instance));
    EXPECT_EQ(fakeNext().lastCreatedInstance, g.instance);

    // Mode off: not even the timing is hooked. Every function is the runtime's own.
    for (const char* name : kHookedNames) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(lookup(g.request, g.instance, name) == fakeFunction(name));
    }
    for (const char* name : kMaskHookNames) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(lookup(g.request, g.instance, name) == fakeFunction(name));
    }
    EXPECT_EQ(srxr::LayerMode::Off, layer->maskStatus().mode);

    // So the game's frames reach the runtime exactly as sent, and no renderer is made.
    g.waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(g.request, g.instance, "xrWaitFrame"));
    g.endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(g.request, g.instance, "xrEndFrame"));
    g.createSession = reinterpret_cast<PFN_xrCreateSession>(lookup(g.request, g.instance, "xrCreateSession"));
    g.createSwapchain = reinterpret_cast<PFN_xrCreateSwapchain>(lookup(g.request, g.instance, "xrCreateSwapchain"));
    g.acquire = reinterpret_cast<PFN_xrAcquireSwapchainImage>(lookup(g.request, g.instance, "xrAcquireSwapchainImage"));
    g.waitImage = reinterpret_cast<PFN_xrWaitSwapchainImage>(lookup(g.request, g.instance, "xrWaitSwapchainImage"));
    g.release = reinterpret_cast<PFN_xrReleaseSwapchainImage>(lookup(g.request, g.instance, "xrReleaseSwapchainImage"));
    g.locateViews = reinterpret_cast<PFN_xrLocateViews>(lookup(g.request, g.instance, "xrLocateViews"));
    ASSERT_NO_FATAL_FAILURE(startSession(g));
    for (int i = 0; i < 3; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    EXPECT_EQ(0, srxr_test::fakeRenderer().made);
    EXPECT_EQ(0, srxr_test::fakeRenderer().drawCalls);
}

TEST_F(FrameHookMask, UT15_ModePassThroughTimesFramesAndSendsThemUnchanged)
{
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::PassThrough));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    // Only the M2 hooks: the frame timing. The mask hooks are the runtime's own functions.
    EXPECT_FALSE(reinterpret_cast<PFN_xrVoidFunction>(g.waitFrame) == fakeFunction("xrWaitFrame"));
    EXPECT_FALSE(reinterpret_cast<PFN_xrVoidFunction>(g.endFrame) == fakeFunction("xrEndFrame"));
    for (const char* name : kMaskHookNames) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(lookup(g.request, g.instance, name) == fakeFunction(name));
    }
    ASSERT_NO_FATAL_FAILURE(startSession(g));
    for (int i = 0; i < 4; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    EXPECT_EQ(4, fakeNext().endCalls);
    EXPECT_EQ(0, srxr_test::fakeRenderer().made);
    const srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
    EXPECT_EQ(srxr::LayerMode::PassThrough, status.mode);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::Inactive, status.state);
    EXPECT_EQ(0u, status.maskedFrames);
}

TEST_F(FrameHookMask, UT15_MaskModeMasksFromSecondFrameWithAlphaBlendAndSourceAlpha)
{
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Mask));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    for (const char* name : kMaskHookNames) {
        SCOPED_TRACE(name);
        EXPECT_FALSE(lookup(g.request, g.instance, name) == fakeFunction(name));
    }
    EXPECT_EQ(srxr::LayerMode::Mask, layer->maskStatus().mode);

    // xrCreateSession: the game's create info goes down; the layer checks the blend modes
    // and starts the renderer on the game's D3D11 device with the box mesh.
    ASSERT_NO_FATAL_FAILURE(startSession(g));
    const srxr_test::FakeNext& f = fakeNext();
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    EXPECT_EQ(1, f.createSessionCalls);
    EXPECT_EQ(&g.sessionInfo, f.createSessionInfo);
    EXPECT_EQ(g.instance, f.createSessionInstance);
    EXPECT_GE(f.blendModesCalls, 1);
    EXPECT_EQ(kSystemId, f.blendModesSystemId);
    EXPECT_EQ(XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, f.blendModesViewConfig);
    ASSERT_EQ(1, r.made);
    ASSERT_EQ(1, r.startCalls);
    EXPECT_EQ(g.device, r.startDesc.nativeDevice);
    EXPECT_TRUE(r.startDesc.forceAlphaOne);
    ASSERT_EQ(8u, r.meshVertexCount);
    ASSERT_EQ(36u, r.meshIndexCount);
    // The mesh is the default box (centre 0, -0.35, -0.5; size 0.6, 0.35, 0.4), in the reference space.
    const srxr::MaskSettings defaults = srxr::defaultMaskSettings();
    for (int axis = 0; axis < 3; ++axis) {
        float lo = 1e9f, hi = -1e9f;
        for (uint32_t v = 0; v < r.meshVertexCount; ++v) {
            lo = std::min(lo, r.meshPositions[3 * v + axis]);
            hi = std::max(hi, r.meshPositions[3 * v + axis]);
        }
        EXPECT_NEAR(defaults.boxCenterM[axis] - 0.5f * defaults.boxSizeM[axis], lo, 1e-5f) << "axis " << axis;
        EXPECT_NEAR(defaults.boxCenterM[axis] + 0.5f * defaults.boxSizeM[axis], hi, 1e-5f) << "axis " << axis;
    }
    for (uint32_t i = 0; i < r.meshIndexCount; ++i) EXPECT_LT(r.meshIndices[i], r.meshVertexCount);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::Armed, layer->maskStatus().state);

    // xrCreateSwapchain: the game gets the runtime's handles; the renderer gets each
    // swapchain as the game asked for it, with the runtime's D3D11 textures in order.
    EXPECT_EQ(2, f.createSwapchainCalls);
    EXPECT_EQ(XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR, f.enumerateImagesType);
    ASSERT_EQ(2u, r.swapchainCount);
    for (uint32_t s = 0; s < 2; ++s) {
        SCOPED_TRACE(s);
        EXPECT_EQ(kDxgiR8G8B8A8UnormSrgb, r.swapchains[s].desc.format);
        EXPECT_EQ(static_cast<uint32_t>(kEyeWidth), r.swapchains[s].desc.width);
        EXPECT_EQ(static_cast<uint32_t>(kEyeHeight), r.swapchains[s].desc.height);
        EXPECT_EQ(1u, r.swapchains[s].desc.arraySize);
        EXPECT_EQ(1u, r.swapchains[s].desc.sampleCount);
        EXPECT_EQ(1u, r.swapchains[s].desc.mipCount);
        ASSERT_EQ(3u, r.swapchains[s].textureCount);
        for (uint32_t i = 0; i < 3; ++i) EXPECT_EQ(srxr_test::fakeTexture(s, i), r.swapchains[s].textures[i]);
    }
    EXPECT_NE(r.swapchains[0].key, r.swapchains[1].key);

    // Frame 1: the layout isn't known yet, so nothing is drawn and the game's frame goes down.
    EXPECT_EQ(0, g.frame());
    EXPECT_EQ(0, r.drawCalls);
    expectGamesFrameWentDown(g);
    // The game still gets the runtime's views and image indices.
    EXPECT_EQ(2u, g.viewCount);
    EXPECT_EQ(0, std::memcmp(&f.viewPose[0], &g.views[0].pose, sizeof(XrPosef)));
    EXPECT_EQ(0, std::memcmp(&f.viewFov[1], &g.views[1].fov, sizeof(XrFovf)));
    EXPECT_EQ(0u, g.acquired[0]);

    // Frame 2: each eye is drawn into the image the game holds, before its release goes
    // down, then the masked copy is submitted. "Masking on" is a frame-path log line,
    // which LayerLog drops when its writer holds the queue (LayerLog.h): a short pause
    // first, as a real frame has, so the writer is idle.
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    EXPECT_EQ(0, g.frame());
    ASSERT_EQ(2, r.drawCalls);
    const srxr::MaskSettings s = srxr::defaultMaskSettings();
    for (int e = 0; e < 2; ++e) {
        SCOPED_TRACE(e);
        const srxr_test::FakeRendererDraw& d = r.draws[e];
        EXPECT_EQ(r.swapchains[e].key, d.key);
        EXPECT_EQ(g.acquired[e], d.imageIndex);
        EXPECT_EQ(1u, g.acquired[e]);
        ASSERT_EQ(1u, d.eyeCount);
        EXPECT_EQ(2 + e, d.releaseCallsBefore);
        EXPECT_EQ(g.rects[e].offset.x, d.eyes[0].x);
        EXPECT_EQ(g.rects[e].offset.y, d.eyes[0].y);
        EXPECT_EQ(g.rects[e].extent.width, d.eyes[0].width);
        EXPECT_EQ(g.rects[e].extent.height, d.eyes[0].height);
        EXPECT_EQ(0u, d.eyes[0].arraySlice);
        // Clip space from mesh space for the eye's located pose and fov (box anchor reference_space: the mesh is in the game's space).
        const srxr::mask::Mat4 expected = srxr::mask::clipFromMesh(toFov(g.views[e].fov), toPose(g.views[e].pose), srxr::detection::identityPose(), s.nearM, s.farM);
        for (int k = 0; k < 16; ++k) EXPECT_NEAR(expected.m[k], d.eyes[0].clipFromMesh[k], 1e-4f * std::max(1.0f, std::fabs(expected.m[k]))) << "element " << k;
    }
    EXPECT_EQ(4, f.releaseCalls);
    EXPECT_EQ(XR_SUCCESS, g.endResult);
    expectMaskedFrameWentDown(g);
    srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, status.state);
    EXPECT_EQ(1u, status.maskedFrames);
    EXPECT_EQ(1u, status.unmaskedFrames);
    EXPECT_STREQ("", status.cause);

    // Later frames stay masked; the runtime's results come back.
    fakeNext().endResult = XR_SESSION_LOSS_PENDING;
    g.frame();
    EXPECT_EQ(XR_SESSION_LOSS_PENDING, g.endResult);
    fakeNext().endResult = XR_SUCCESS;
    for (int i = 0; i < 3; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectMaskedFrameWentDown(g);
    }
    EXPECT_EQ(10, r.drawCalls);
    EXPECT_EQ(6, f.endCalls);
    status = layer->maskStatus();
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, status.state);
    EXPECT_EQ(5u, status.maskedFrames);

    // Tear-down goes to the runtime and frees the renderer's resources.
    endGame(g);
    EXPECT_EQ(2, f.destroySwapchainCalls);
    EXPECT_EQ(2, r.removeSwapchainCalls);
    EXPECT_EQ(1, f.destroySessionCalls);
    EXPECT_EQ(g.session, f.destroyedSession);
    EXPECT_GE(r.endSessionCalls, 1);
    const std::vector<std::string> lines = srxr_test::readLines(goodLog());
    EXPECT_EQ(1u, srxr_test::linesContaining(lines, "Masking armed").size());
    EXPECT_EQ(2u, srxr_test::linesContaining(lines, "Swapchain ready for masking").size());
    expectFramePathLineOnce(srxr_test::linesContaining(lines, "Masking on").size(), layer->log().droppedLines(), "Masking on");
    EXPECT_EQ(0u, srxr_test::linesContaining(lines, "Masking off for this session").size());
}

TEST_F(FrameHookMask, UT15_RendererErrorFallsBackToPassThrough)
{
    // The row as written: disable the layer (instance 1, mode off), then inject a renderer
    // error (instance 2, mode mask, every draw fails). The frame passes through unchanged both times.
    int instances = 0;
    srxr::FrameHookSettings settings = maskSettings(srxr::LayerMode::Mask);
    settings.loadMaskSettings = [&instances]() { return maskLoad(++instances == 1 ? srxr::LayerMode::Off : srxr::LayerMode::Mask); };
    auto layer = makeActiveLayer(settings);
    srxr_test::fakeRenderer().drawResult = false;

    {
        SCOPED_TRACE("disabled (mode off)");
        MaskGame g;
        ASSERT_NO_FATAL_FAILURE(startInstance(g));
        EXPECT_TRUE(reinterpret_cast<PFN_xrVoidFunction>(g.endFrame) == fakeFunction("xrEndFrame"));
        ASSERT_NO_FATAL_FAILURE(startSession(g));
        for (int i = 0; i < 3; ++i) {
            EXPECT_EQ(0, g.frame());
            expectGamesFrameWentDown(g);
        }
        EXPECT_EQ(0, srxr_test::fakeRenderer().drawCalls);
        EXPECT_EQ(XR_SUCCESS, g.destroyInstance(g.instance));
    }
    {
        SCOPED_TRACE("renderer error (mode mask, draw fails)");
        srxr_test::resetFakeNext();
        MaskGame g;
        ASSERT_NO_FATAL_FAILURE(startInstance(g));
        EXPECT_FALSE(reinterpret_cast<PFN_xrVoidFunction>(g.endFrame) == fakeFunction("xrEndFrame"));
        ASSERT_NO_FATAL_FAILURE(startSession(g));
        for (int i = 0; i < 4; ++i) {
            SCOPED_TRACE(i);
            EXPECT_EQ(0, g.frame());
            expectGamesFrameWentDown(g);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        EXPECT_EQ(1, srxr_test::fakeRenderer().drawCalls);  // the first draw failed; masking is off for the session
        EXPECT_EQ(srxr::FrameHookLayer::MaskState::FellBack, layer->maskStatus().state);
        EXPECT_EQ(0u, layer->maskStatus().maskedFrames);
        endGame(g);
    }
    EXPECT_EQ(2, instances);
}

TEST_F(FrameHookMask, UT15_DrawErrorFallsBackLogsCauseOnceAndPassesLaterFramesThrough)
{
    // Which draw fails: the very first (frame 2, eye 0), the first of a later frame
    // (frame 3, eye 0) and the second eye of a frame (frame 3, eye 1).
    for (const int failDraw : {1, 3, 4}) {
        SCOPED_TRACE(failDraw);
        srxr_test::resetFakeNext();
        srxr_test::resetFakeRenderer();
        srxr_test::fakeRenderer().failDrawNumber = failDraw;
        const std::string logName = "draw-error-" + std::to_string(failDraw) + ".log";
        srxr::FrameHookSettings settings = maskSettings(srxr::LayerMode::Mask);
        settings.logFile = goodLog(logName.c_str());
        auto layer = makeActiveLayer(settings);
        MaskGame g;
        ASSERT_NO_FATAL_FAILURE(startInstance(g));
        ASSERT_NO_FATAL_FAILURE(startSession(g));

        const int failFrame = 2 + (failDraw - 1) / 2;
        for (int frame = 1; frame <= failFrame + 4; ++frame) {
            SCOPED_TRACE(frame);
            EXPECT_EQ(0, g.frame());
            EXPECT_EQ(XR_SUCCESS, g.releaseResults[0]);
            EXPECT_EQ(XR_SUCCESS, g.releaseResults[1]);
            if (frame >= 2 && frame < failFrame) {
                expectMaskedFrameWentDown(g);
            } else {
                expectGamesFrameWentDown(g);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
        EXPECT_EQ(failDraw, r.drawCalls);  // no draw after the failure
        EXPECT_EQ(1, r.failedDraws);
        EXPECT_EQ(2 * (failFrame + 4), fakeNext().releaseCalls);  // every release still goes down
        EXPECT_EQ(failFrame + 4, fakeNext().endCalls);           // one xrEndFrame per frame
        const srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
        EXPECT_EQ(srxr::FrameHookLayer::MaskState::FellBack, status.state);
        EXPECT_NE(nullptr, std::strstr(status.cause, r.errorText)) << status.cause;
        EXPECT_EQ(static_cast<uint64_t>((failDraw - 1) / 2), status.maskedFrames);
        endGame(g);
        const std::vector<std::string> lines = srxr_test::readLines(goodLog(logName.c_str()));
        expectFramePathLineOnce(fallbackLines(lines, r.errorText), layer->log().droppedLines(), "fallback cause");
        srxr::setActiveLayerForTesting(nullptr);
    }
}

TEST_F(FrameHookMask, UT15_RendererStartErrorFallsBack)
{
    srxr_test::fakeRenderer().startResult = false;
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Mask));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    ASSERT_NO_FATAL_FAILURE(startSession(g));  // the game still gets its session and swapchains
    for (int i = 0; i < 4; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    EXPECT_EQ(1, r.startCalls);
    EXPECT_EQ(0, r.drawCalls);
    const srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::FellBack, status.state);
    EXPECT_NE(nullptr, std::strstr(status.cause, r.errorText)) << status.cause;
    EXPECT_EQ(0u, status.maskedFrames);
    endGame(g);
    EXPECT_EQ(1u, fallbackLines(srxr_test::readLines(goodLog()), r.errorText));
}

TEST_F(FrameHookMask, UT15_NoRendererPassesFramesThrough)
{
    // FrameHookSettings.h: a factory that returns nullptr means masking is unavailable.
    srxr_test::fakeRenderer().factoryReturnsNull = true;
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Mask));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    ASSERT_NO_FATAL_FAILURE(startSession(g));
    for (int i = 0; i < 3; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    EXPECT_EQ(0u, layer->maskStatus().maskedFrames);
    endGame(g);
}

TEST_F(FrameHookMask, UT15_AlphaBlendNotOfferedFallsBack)
{
    fakeNext().offerAlphaBlend = false;
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Mask));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    ASSERT_NO_FATAL_FAILURE(startSession(g));
    EXPECT_GE(fakeNext().blendModesCalls, 1);
    for (int i = 0; i < 4; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    EXPECT_EQ(0, srxr_test::fakeRenderer().drawCalls);
    const srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::FellBack, status.state);
    EXPECT_NE(nullptr, std::strstr(status.cause, "ALPHA_BLEND")) << status.cause;
    endGame(g);
    EXPECT_EQ(1u, fallbackLines(srxr_test::readLines(goodLog()), "ALPHA_BLEND"));
}

TEST_F(FrameHookMask, UT15_NonD3D11BindingFallsBack)
{
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Mask));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    ASSERT_NO_FATAL_FAILURE(startSession(g, XR_TYPE_GRAPHICS_BINDING_D3D12_KHR));
    EXPECT_EQ(&g.sessionInfo, fakeNext().createSessionInfo);  // the game's create info still goes down as sent
    for (int i = 0; i < 3; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    EXPECT_EQ(0, srxr_test::fakeRenderer().startCalls);
    EXPECT_EQ(0, srxr_test::fakeRenderer().drawCalls);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::FellBack, layer->maskStatus().state);
    endGame(g);
}

TEST_F(FrameHookMask, UT15_RuntimeRefusingMaskedFrameResendsGamesFrame)
{
    fakeNext().refuseAlphaBlendResult = XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED;
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Mask));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    ASSERT_NO_FATAL_FAILURE(startSession(g));
    EXPECT_EQ(0, g.frame());
    EXPECT_EQ(1, fakeNext().endCalls);

    // Frame 2 is masked and refused: the game's own frame goes down in its place, and
    // the game gets that call's result. (Pause: the fallback line is a frame-path line.)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    EXPECT_EQ(0, g.frame());
    EXPECT_EQ(XR_SUCCESS, g.endResult);
    ASSERT_EQ(3, fakeNext().endCalls);
    const srxr_test::EndCallRecord& masked = fakeNext().endHistory[1];
    const srxr_test::EndCallRecord& resent = fakeNext().endHistory[2];
    EXPECT_EQ(XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND, masked.blendMode);
    EXPECT_EQ(XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED, masked.result);
    EXPECT_EQ(&g.endInfo, resent.info);
    EXPECT_EQ(XR_ENVIRONMENT_BLEND_MODE_OPAQUE, resent.blendMode);
    EXPECT_EQ(g.gameFlags, resent.projectionFlags);
    expectGamesFrameWentDown(g);

    // Later frames: one call each, the game's frame, no more draws.
    const int drawsAfterRefusal = srxr_test::fakeRenderer().drawCalls;
    EXPECT_EQ(2, drawsAfterRefusal);
    for (int i = 0; i < 3; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    EXPECT_EQ(6, fakeNext().endCalls);
    EXPECT_EQ(drawsAfterRefusal, srxr_test::fakeRenderer().drawCalls);
    const srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::FellBack, status.state);
    EXPECT_NE(status.cause[0], '\0');
    endGame(g);
    expectFramePathLineOnce(srxr_test::linesContaining(srxr_test::readLines(goodLog()), "Masking off for this session").size(),
        layer->log().droppedLines(), "fallback cause");
}

TEST_F(FrameHookMask, UT15_LayoutChangeFrameGoesUnmaskedThenMasksAgain)
{
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Mask));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    ASSERT_NO_FATAL_FAILURE(startSession(g));
    EXPECT_EQ(0, g.frames(2));
    expectMaskedFrameWentDown(g);

    // The game submits eye 0 with a smaller rectangle: drawn with the old layout, so not masked.
    g.rects[0].extent.width = kEyeWidth - 100;
    EXPECT_EQ(0, g.frame());
    expectGamesFrameWentDown(g);
    EXPECT_NE(srxr::FrameHookLayer::MaskState::FellBack, layer->maskStatus().state);

    // The next frame is drawn with the new layout and masked.
    EXPECT_EQ(0, g.frame());
    expectMaskedFrameWentDown(g);
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    ASSERT_GE(r.drawCalls, 2);
    const srxr_test::FakeRendererDraw& eye0 = r.draws[r.drawCalls - 2];
    EXPECT_EQ(r.swapchains[0].key, eye0.key);
    EXPECT_EQ(kEyeWidth - 100, eye0.eyes[0].width);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
    endGame(g);
}

TEST_F(FrameHookMask, UT15_HookedCallsReturnTheRuntimesResults)
{
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Mask));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    ASSERT_NO_FATAL_FAILURE(startSession(g));

    // A swapchain the runtime refuses: its error comes back, nothing is registered.
    fakeNext().createSwapchainResult = XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;
    XrSwapchainCreateInfo info = xrStruct<XrSwapchainCreateInfo>(XR_TYPE_SWAPCHAIN_CREATE_INFO);
    info.format = 9999;
    info.sampleCount = 1;
    info.width = 16;
    info.height = 16;
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;
    XrSwapchain refused = XR_NULL_HANDLE;
    EXPECT_EQ(XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED, g.createSwapchain(g.session, &info, &refused));
    EXPECT_EQ(&info, fakeNext().createSwapchainInfo);
    EXPECT_EQ(2u, srxr_test::fakeRenderer().swapchainCount);
    fakeNext().createSwapchainResult = XR_SUCCESS;

    // Acquire, release and locate errors and success codes come back unchanged.
    XrSwapchainImageAcquireInfo acquireInfo = xrStruct<XrSwapchainImageAcquireInfo>(XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO);
    uint32_t index = 77;
    fakeNext().acquireResult = XR_ERROR_CALL_ORDER_INVALID;
    EXPECT_EQ(XR_ERROR_CALL_ORDER_INVALID, g.acquire(g.swapchains[0], &acquireInfo, &index));
    EXPECT_EQ(77u, index);
    fakeNext().acquireResult = XR_SUCCESS;
    EXPECT_EQ(XR_SUCCESS, g.acquire(g.swapchains[0], &acquireInfo, &index));
    EXPECT_EQ(fakeNext().lastAcquiredIndex, index);
    XrSwapchainImageReleaseInfo releaseInfo = xrStruct<XrSwapchainImageReleaseInfo>(XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO);
    fakeNext().releaseResult = XR_SESSION_LOSS_PENDING;
    EXPECT_EQ(XR_SESSION_LOSS_PENDING, g.release(g.swapchains[0], &releaseInfo));
    EXPECT_EQ(&releaseInfo, fakeNext().releaseInfo);
    EXPECT_EQ(g.swapchains[0], fakeNext().releaseSwapchain);
    fakeNext().releaseResult = XR_SUCCESS;

    XrViewLocateInfo locateInfo = xrStruct<XrViewLocateInfo>(XR_TYPE_VIEW_LOCATE_INFO);
    locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    locateInfo.space = g.space;
    XrViewState state = xrStruct<XrViewState>(XR_TYPE_VIEW_STATE);
    XrView views[2] = {xrStruct<XrView>(XR_TYPE_VIEW), xrStruct<XrView>(XR_TYPE_VIEW)};
    uint32_t count = 0;
    fakeNext().locateViewsResult = XR_ERROR_TIME_INVALID;
    EXPECT_EQ(XR_ERROR_TIME_INVALID, g.locateViews(g.session, &locateInfo, &state, 2, &count, views));
    fakeNext().locateViewsResult = XR_SUCCESS;
    EXPECT_EQ(XR_SUCCESS, g.locateViews(g.session, &locateInfo, &state, 2, &count, views));
    EXPECT_EQ(2u, count);
    EXPECT_EQ(g.space, fakeNext().locateInfoCopy.space);
    EXPECT_EQ(0, std::memcmp(&fakeNext().viewPose[1], &views[1].pose, sizeof(XrPosef)));

    // Destroy errors come back too.
    fakeNext().destroySwapchainResult = XR_ERROR_HANDLE_INVALID;
    EXPECT_EQ(XR_ERROR_HANDLE_INVALID, g.destroySwapchain(g.swapchains[1]));
    fakeNext().destroySwapchainResult = XR_SUCCESS;
    endGame(g);
}

TEST_F(FrameHookMask, UT15_MaskedFramesDontAllocateAfterWarmUp)
{
    auto layer = makeActiveLayer(maskSettings(srxr::LayerMode::Mask));
    MaskGame g;
    ASSERT_NO_FATAL_FAILURE(startInstance(g));
    ASSERT_NO_FATAL_FAILURE(startSession(g));
    EXPECT_EQ(0, g.frames(3));
    expectMaskedFrameWentDown(g);
    const uint64_t maskedBefore = layer->maskStatus().maskedFrames;

    srxr_test::startCountingAllocations();
    const int failures = g.frames(20);
    const uint64_t allocations = srxr_test::stopCountingAllocations();

    EXPECT_EQ(0, failures);
    EXPECT_EQ(0u, allocations);
    EXPECT_EQ(maskedBefore + 20, layer->maskStatus().maskedFrames);
    endGame(g);
}

// --- UT-15, the M3 review changes (e2f6f63): waited images only, release failures,
// narrower refusal handling, locates kept per space, unmasked reasons.

namespace
{
bool hasReason(const srxr::FrameHookLayer::MaskStatus& status, uint32_t bit) { return (status.unmaskedReasons & bit) != 0; }
}  // namespace

class FrameHookMaskReview : public FrameHookMask
{
protected:
    // Instance, session and the first two frames (frame 2 masked).
    std::unique_ptr<srxr::FrameHookLayer> maskedGame(MaskGame& g, const char* logName = "layer.log")
    {
        srxr::FrameHookSettings settings = maskSettings(srxr::LayerMode::Mask);
        settings.logFile = goodLog(logName);
        auto layer = makeActiveLayer(settings);
        startInstance(g);
        if (HasFatalFailure()) return layer;
        startSession(g);
        if (HasFatalFailure()) return layer;
        EXPECT_EQ(0, g.frames(2));
        expectMaskedFrameWentDown(g);
        EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
        // Frame-path log lines are dropped when the writer is busy: let it go idle.
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return layer;
    }
};

TEST_F(FrameHookMaskReview, UT15_WaitIsHookedAndPassesThrough)
{
    MaskGame g;
    auto layer = maskedGame(g);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(reinterpret_cast<PFN_xrVoidFunction>(g.waitImage) == fakeFunction("xrWaitSwapchainImage"));
    // Two waits per frame went down to the runtime, for the right swapchains.
    EXPECT_EQ(4, fakeNext().waitImageCalls);
    EXPECT_EQ(g.swapchains[1], fakeNext().waitImageSwapchain);
    // A wait error comes back to the game unchanged.
    fakeNext().waitImageResult = XR_TIMEOUT_EXPIRED;
    XrSwapchainImageAcquireInfo acquireInfo = xrStruct<XrSwapchainImageAcquireInfo>(XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO);
    uint32_t index = 0;
    ASSERT_EQ(XR_SUCCESS, g.acquire(g.swapchains[0], &acquireInfo, &index));
    XrSwapchainImageWaitInfo waitInfo = xrStruct<XrSwapchainImageWaitInfo>(XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO);
    waitInfo.timeout = 1000;
    EXPECT_EQ(XR_TIMEOUT_EXPIRED, g.waitImage(g.swapchains[0], &waitInfo));
    fakeNext().waitImageResult = XR_SUCCESS;
    EXPECT_EQ(XR_SUCCESS, g.waitImage(g.swapchains[0], &waitInfo));
    XrSwapchainImageReleaseInfo releaseInfo = xrStruct<XrSwapchainImageReleaseInfo>(XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO);
    EXPECT_EQ(XR_SUCCESS, g.release(g.swapchains[0], &releaseInfo));
    endGame(g);
}

TEST_F(FrameHookMaskReview, UT15_FailedReleaseFallsBackNamingTheCauseAndDrawsStop)
{
    MaskGame g;
    auto layer = maskedGame(g);
    ASSERT_FALSE(HasFatalFailure());
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    ASSERT_EQ(2, r.drawCalls);

    // Frame 3: eye 0 is drawn before its release goes down; the release fails.
    fakeNext().releaseResult = XR_ERROR_RUNTIME_FAILURE;
    g.frame();
    EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, g.releaseResults[0]);  // the game gets the runtime's result
    EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, g.releaseResults[1]);
    EXPECT_EQ(3, r.drawCalls);  // eye 0 only: masking fell back at its failed release
    expectGamesFrameWentDown(g);
    srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::FellBack, status.state);
    EXPECT_NE(nullptr, std::strstr(status.cause, "xrReleaseSwapchainImage")) << status.cause;

    // Later frames: no draws, the game's frame every time.
    fakeNext().releaseResult = XR_SUCCESS;
    for (int i = 0; i < 3; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    EXPECT_EQ(3, r.drawCalls);
    EXPECT_EQ(1u, layer->maskStatus().maskedFrames);
    endGame(g);
    expectFramePathLineOnce(fallbackLines(srxr_test::readLines(goodLog()), "xrReleaseSwapchainImage"), layer->log().droppedLines(),
        "release fallback");
}

TEST_F(FrameHookMaskReview, UT15_ReleaseWithoutWaitDrawsNothingAndLeavesTheFrameUnmasked)
{
    MaskGame g;
    auto layer = maskedGame(g);
    ASSERT_FALSE(HasFatalFailure());
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();

    // Frame 3: the game releases eye 0's image without waiting on it.
    g.skipWait[0] = true;
    EXPECT_EQ(0, g.frame());
    ASSERT_EQ(3, r.drawCalls);  // eye 1 only
    EXPECT_EQ(r.swapchains[1].key, r.draws[2].key);
    expectGamesFrameWentDown(g);
    srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
    EXPECT_TRUE(hasReason(status, srxr::FrameHookLayer::UnmaskedReason::ImageNotWaited)) << status.unmaskedReasons;
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, status.state);  // no fallback
    EXPECT_STREQ("image_not_waited", srxr::FrameHookLayer::unmaskedReasonName(srxr::FrameHookLayer::UnmaskedReason::ImageNotWaited));

    // Frame 4 waits again and is masked.
    g.skipWait[0] = false;
    EXPECT_EQ(0, g.frame());
    EXPECT_EQ(5, r.drawCalls);
    expectMaskedFrameWentDown(g);
    status = layer->maskStatus();
    EXPECT_EQ(2u, status.maskedFrames);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, status.state);
    endGame(g);
}

TEST_F(FrameHookMaskReview, UT15_MaskedFrameRuntimeFailureGoesBackAndMaskingStaysOn)
{
    MaskGame g;
    auto layer = maskedGame(g);
    ASSERT_FALSE(HasFatalFailure());
    // Not a refusal of the mask: the game gets the error, nothing is re-sent.
    fakeNext().refuseAlphaBlendResult = XR_ERROR_RUNTIME_FAILURE;
    const int endsBefore = fakeNext().endCalls;
    g.frame();
    EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, g.endResult);
    ASSERT_EQ(endsBefore + 1, fakeNext().endCalls);
    EXPECT_EQ(XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND, fakeNext().endHistory[endsBefore].blendMode);
    EXPECT_TRUE(g.gameStructsUnchanged());
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);

    fakeNext().refuseAlphaBlendResult = XR_SUCCESS;
    EXPECT_EQ(0, g.frame());
    expectMaskedFrameWentDown(g);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
    endGame(g);
    EXPECT_EQ(0u, srxr_test::linesContaining(srxr_test::readLines(goodLog()), "Masking off for this session").size());
}

TEST_F(FrameHookMaskReview, UT15_RefusalResendsGamesFrameAndFallsBackOnlyIfTheRetrySucceeds)
{
    // The three results the README counts as refusing the mask, with the retry succeeding: fallback.
    for (const XrResult refusal : {XR_ERROR_VALIDATION_FAILURE, XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED, XR_ERROR_LAYER_INVALID}) {
        SCOPED_TRACE(refusal);
        srxr_test::resetFakeNext();
        srxr_test::resetFakeRenderer();
        MaskGame g;
        const std::string logName = "refusal-" + std::to_string(-static_cast<int>(refusal)) + ".log";
        auto layer = maskedGame(g, logName.c_str());
        ASSERT_FALSE(HasFatalFailure());
        fakeNext().refuseAlphaBlendResult = refusal;
        const int endsBefore = fakeNext().endCalls;
        EXPECT_EQ(0, g.frame());
        EXPECT_EQ(XR_SUCCESS, g.endResult);
        ASSERT_EQ(endsBefore + 2, fakeNext().endCalls);
        EXPECT_EQ(XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND, fakeNext().endHistory[endsBefore].blendMode);
        EXPECT_EQ(&g.endInfo, fakeNext().endHistory[endsBefore + 1].info);
        expectGamesFrameWentDown(g);
        EXPECT_EQ(srxr::FrameHookLayer::MaskState::FellBack, layer->maskStatus().state);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
        endGame(g);
        srxr::setActiveLayerForTesting(nullptr);
    }

    // VALIDATION_FAILURE, and the game's own frame fails too: the game gets the retry's
    // result and masking stays on.
    srxr_test::resetFakeNext();
    srxr_test::resetFakeRenderer();
    MaskGame g;
    auto layer = maskedGame(g, "refusal-retry-fails.log");
    ASSERT_FALSE(HasFatalFailure());
    fakeNext().refuseAlphaBlendResult = XR_ERROR_VALIDATION_FAILURE;
    fakeNext().endResult = XR_ERROR_SESSION_LOST;  // what the game's frame gets
    const int endsBefore = fakeNext().endCalls;
    g.frame();
    EXPECT_EQ(XR_ERROR_SESSION_LOST, g.endResult);
    ASSERT_EQ(endsBefore + 2, fakeNext().endCalls);
    EXPECT_EQ(XR_ERROR_VALIDATION_FAILURE, fakeNext().endHistory[endsBefore].result);
    EXPECT_EQ(&g.endInfo, fakeNext().endHistory[endsBefore + 1].info);
    EXPECT_EQ(XR_ERROR_SESSION_LOST, fakeNext().endHistory[endsBefore + 1].result);
    EXPECT_TRUE(g.gameStructsUnchanged());
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
    fakeNext().refuseAlphaBlendResult = XR_SUCCESS;
    fakeNext().endResult = XR_SUCCESS;
    EXPECT_EQ(0, g.frame());
    expectMaskedFrameWentDown(g);
    endGame(g);
}

TEST_F(FrameHookMaskReview, UT15_ViewsLocatedInAnotherSpaceAreIgnored)
{
    MaskGame g;
    auto layer = maskedGame(g);
    ASSERT_FALSE(HasFatalFailure());
    const XrSpace other = fakeHandle<XrSpace>(0x7999);

    // A second locate in another space (a culling locate, say) after the game's own: ignored, still masked.
    // Views located there are 5 m off, so a draw made with them would show it.
    fakeNext().offsetSpace = other;
    fakeNext().offsetX = 5.0f;
    g.extraLocateSpace = other;
    EXPECT_EQ(0, g.frame());
    expectMaskedFrameWentDown(g);
    EXPECT_EQ(other, fakeNext().locateInfoCopy.space);  // the extra locate did reach the runtime
    EXPECT_FLOAT_EQ(5.0f - 0.032f, g.extraViews[0].pose.position.x);
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    ASSERT_GE(r.drawCalls, 2);
    const srxr::MaskSettings s = srxr::defaultMaskSettings();
    for (int e = 0; e < 2; ++e) {
        SCOPED_TRACE(e);
        const srxr::mask::Mat4 expected =
            srxr::mask::clipFromMesh(toFov(g.views[e].fov), toPose(g.views[e].pose), srxr::detection::identityPose(), s.nearM, s.farM);
        const srxr_test::FakeRendererDraw& d = r.draws[r.drawCalls - 2 + e];
        for (int k = 0; k < 16; ++k) EXPECT_NEAR(expected.m[k], d.eyes[0].clipFromMesh[k], 1e-4f * std::max(1.0f, std::fabs(expected.m[k]))) << k;
    }
    g.extraLocateSpace = XR_NULL_HANDLE;

    // Only a locate in another space: the frame can't be masked, and that is all.
    g.locateSpace = other;
    EXPECT_EQ(0, g.frame());
    expectGamesFrameWentDown(g);
    srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
    EXPECT_TRUE(hasReason(status, srxr::FrameHookLayer::UnmaskedReason::LocateSpace)) << status.unmaskedReasons;
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, status.state);
    EXPECT_STREQ("", status.cause);

    // Back in the projection layer's space: masked again.
    g.locateSpace = XR_NULL_HANDLE;
    EXPECT_EQ(0, g.frame());
    expectMaskedFrameWentDown(g);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
    endGame(g);
}

TEST_F(FrameHookMaskReview, UT15_NonStereoLocatesAndViewCountsShowInUnmaskedReasons)
{
    struct Case {
        const char* what;
        XrViewConfigurationType config;
        uint32_t locatedViews;
        uint32_t submittedViews;
        uint32_t reason;
    };
    const Case cases[] = {
        {"quad views locate", XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO, 4, 2, srxr::FrameHookLayer::UnmaskedReason::LocateNotStereo},
        {"stereo locate with 4 views", XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 4, 2, srxr::FrameHookLayer::UnmaskedReason::LocateNotStereo},
        {"projection layer with 4 views", XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, 4, srxr::FrameHookLayer::UnmaskedReason::ViewCount},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        srxr_test::resetFakeNext();
        srxr_test::resetFakeRenderer();
        MaskGame g;
        auto layer = maskedGame(g);
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(0u, layer->maskStatus().unmaskedReasons & c.reason);

        g.locateConfig = c.config;
        fakeNext().locateViewCount = c.locatedViews;
        g.submittedViewCount = c.submittedViews;
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
        EXPECT_EQ(c.submittedViews, fakeNext().endProjectionCopy.viewCount);
        srxr::FrameHookLayer::MaskStatus status = layer->maskStatus();
        EXPECT_TRUE(hasReason(status, c.reason)) << status.unmaskedReasons;
        EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, status.state);

        // Back to stereo: masked again, no fallback.
        g.locateConfig = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        fakeNext().locateViewCount = 2;
        g.submittedViewCount = 2;
        EXPECT_EQ(0, g.frame());
        // A frame drawn for a 4-view layout may need one more frame to relearn the layout.
        if (fakeNext().endInfoCopy.environmentBlendMode != XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND) EXPECT_EQ(0, g.frame());
        expectMaskedFrameWentDown(g);
        EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
        endGame(g);
        srxr::setActiveLayerForTesting(nullptr);
    }
    EXPECT_STREQ("locate_not_stereo", srxr::FrameHookLayer::unmaskedReasonName(srxr::FrameHookLayer::UnmaskedReason::LocateNotStereo));
    EXPECT_STREQ("view_count_not_2", srxr::FrameHookLayer::unmaskedReasonName(srxr::FrameHookLayer::UnmaskedReason::ViewCount));
    EXPECT_STREQ("locate_space", srxr::FrameHookLayer::unmaskedReasonName(srxr::FrameHookLayer::UnmaskedReason::LocateSpace));
}

// ---------------------------------------------------------------------------------
// UT-27 (proposed) LayerDispatch: refusals, version clamp and instance tracking.

TEST_F(LayerDispatch, UT27_RefusesWrongLayerName)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    const XrNegotiateLoaderInfo info = loaderInfo();
    const std::string longer = std::string(SRXR_LAYER_NAME) + "_more";
    const std::string shorter = std::string(SRXR_LAYER_NAME).substr(0, std::strlen(SRXR_LAYER_NAME) - 1);
    const char* const names[] = {"XR_APILAYER_UT_someone_else", "", longer.c_str(), shorter.c_str()};
    for (const char* name : names) {
        SCOPED_TRACE(name);
        XrNegotiateApiLayerRequest request = emptyRequest();
        EXPECT_EQ(XR_ERROR_INITIALIZATION_FAILED, srxr::negotiateLoaderApiLayerInterface(&info, name, &request));
    }
}

TEST_F(LayerDispatch, UT27_RefusesWrongLoaderInfoStruct)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    struct Case {
        const char* what;
        void (*spoil)(XrNegotiateLoaderInfo&);
    };
    const Case cases[] = {
        {"struct type", [](XrNegotiateLoaderInfo& i) { i.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST; }},
        {"struct version", [](XrNegotiateLoaderInfo& i) { i.structVersion = XR_LOADER_INFO_STRUCT_VERSION + 1; }},
        {"struct size", [](XrNegotiateLoaderInfo& i) { i.structSize = sizeof(XrNegotiateLoaderInfo) - 8; }},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        XrNegotiateLoaderInfo info = loaderInfo();
        c.spoil(info);
        XrNegotiateApiLayerRequest request = emptyRequest();
        EXPECT_EQ(XR_ERROR_INITIALIZATION_FAILED, srxr::negotiateLoaderApiLayerInterface(&info, SRXR_LAYER_NAME, &request));
    }
}

TEST_F(LayerDispatch, UT27_RefusesWrongRequestStruct)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    struct Case {
        const char* what;
        void (*spoil)(XrNegotiateApiLayerRequest&);
    };
    const Case cases[] = {
        {"struct type", [](XrNegotiateApiLayerRequest& r) { r.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO; }},
        {"struct version", [](XrNegotiateApiLayerRequest& r) { r.structVersion = XR_API_LAYER_INFO_STRUCT_VERSION + 1; }},
        {"struct size", [](XrNegotiateApiLayerRequest& r) { r.structSize = sizeof(XrNegotiateApiLayerRequest) - 8; }},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        const XrNegotiateLoaderInfo info = loaderInfo();
        XrNegotiateApiLayerRequest request = emptyRequest();
        c.spoil(request);
        EXPECT_EQ(XR_ERROR_INITIALIZATION_FAILED, srxr::negotiateLoaderApiLayerInterface(&info, SRXR_LAYER_NAME, &request));
    }
}

TEST_F(LayerDispatch, UT27_RefusesInterfaceRangeWithoutVersion1)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    const uint32_t ranges[][2] = {{0, 0}, {2, 3}, {2, 1}};
    for (const auto& range : ranges) {
        SCOPED_TRACE(std::to_string(range[0]) + ".." + std::to_string(range[1]));
        XrNegotiateLoaderInfo info = loaderInfo();
        info.minInterfaceVersion = range[0];
        info.maxInterfaceVersion = range[1];
        XrNegotiateApiLayerRequest request = emptyRequest();
        EXPECT_EQ(XR_ERROR_INITIALIZATION_FAILED, srxr::negotiateLoaderApiLayerInterface(&info, SRXR_LAYER_NAME, &request));
    }
    // A range that holds 1 among others is accepted, at version 1.
    XrNegotiateLoaderInfo info = loaderInfo();
    info.minInterfaceVersion = 1;
    info.maxInterfaceVersion = 3;
    XrNegotiateApiLayerRequest request = emptyRequest();
    EXPECT_EQ(XR_SUCCESS, srxr::negotiateLoaderApiLayerInterface(&info, SRXR_LAYER_NAME, &request));
    EXPECT_EQ(1u, request.layerInterfaceVersion);
}

TEST_F(LayerDispatch, UT27_ClampsLayerApiVersionToLoaderOnFullVersion)
{
    // layerApiVersion is the lower of the header's version and the loader's maximum,
    // patch included.
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    struct Case {
        XrVersion loaderMax;
        XrVersion expected;
    };
    const XrVersion header = XR_CURRENT_API_VERSION;
    const XrVersion headerPatchBelow = XR_MAKE_VERSION(XR_VERSION_MAJOR(header), XR_VERSION_MINOR(header), XR_VERSION_PATCH(header) - 1);
    const XrVersion headerPatchAbove = XR_MAKE_VERSION(XR_VERSION_MAJOR(header), XR_VERSION_MINOR(header), XR_VERSION_PATCH(header) + 1);
    const Case cases[] = {
        {XR_MAKE_VERSION(1, 0, 0), XR_MAKE_VERSION(1, 0, 0)},
        {XR_MAKE_VERSION(1, 0, 30), XR_MAKE_VERSION(1, 0, 30)},
        {headerPatchBelow, headerPatchBelow},
        {header, header},
        {headerPatchAbove, header},
        {XR_MAKE_VERSION(1, 0x3ff, 0xfff), header},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(std::to_string(XR_VERSION_MAJOR(c.loaderMax)) + "." + std::to_string(XR_VERSION_MINOR(c.loaderMax)) + "." +
                     std::to_string(XR_VERSION_PATCH(c.loaderMax)));
        XrNegotiateLoaderInfo info = loaderInfo();
        info.maxApiVersion = c.loaderMax;
        XrNegotiateApiLayerRequest request = emptyRequest();
        ASSERT_EQ(XR_SUCCESS, srxr::negotiateLoaderApiLayerInterface(&info, SRXR_LAYER_NAME, &request));
        EXPECT_EQ(c.expected, request.layerApiVersion);
    }
}

TEST_F(LayerDispatch, UT27_AcceptsNewerLargerCreateInfoAndChainsIt)
{
    // A newer loader's structs: a higher struct version and trailing fields this layer
    // doesn't know. They start with every field the layer reads, so they're accepted.
    struct NewerNextInfo {
        XrApiLayerNextInfo info;
        uint64_t newerFields[2];
    };
    struct NewerCreateInfo {
        XrApiLayerCreateInfo info;
        uint64_t newerFields[2];
    };
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));

    LoaderChain chain;
    NewerNextInfo ours{};
    ours.info = chain.ours;
    ours.info.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION + 1;
    ours.info.structSize = sizeof(NewerNextInfo);
    NewerCreateInfo createInfo{};
    createInfo.info = chain.createInfo;
    createInfo.info.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION + 1;
    createInfo.info.structSize = sizeof(NewerCreateInfo);
    createInfo.info.nextInfo = &ours.info;

    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &createInfo.info, &instance));
    ASSERT_EQ(1, fakeNext().createCalls);
    EXPECT_EQ(fakeNext().lastCreatedInstance, instance);
    EXPECT_EQ(&chain.downstream, fakeNext().createLayerInfoCopy.nextInfo);
    EXPECT_EQ(chain.createInfo.loaderInstance, fakeNext().createLayerInfoCopy.loaderInstance);
    EXPECT_STREQ(chain.createInfo.settings_file_location, fakeNext().createLayerInfoCopy.settings_file_location);
    // And the instance is timed as usual.
    const PFN_xrVoidFunction wait = lookup(request, instance, "xrWaitFrame");
    EXPECT_TRUE(wait != fakeFunction("xrWaitFrame") && wait != nullptr && wait != sentinel());
}

TEST_F(LayerDispatch, UT27_NextLayerGetsWholeLargerCreateInfo)
{
    // A newer next layer trusts the structSize it is given. It must get the loader's
    // struct whole: the loader's struct version and size, the trailing fields unchanged,
    // and nextInfo moved on to the loader's next link. The loader's own struct stays as
    // it was. The fake reads structSize bytes, so a short copy shows up here (and under
    // ASan as a read past the copy).
    struct NewerCreateInfo {
        XrApiLayerCreateInfo info;
        uint64_t newerFields[3];
    };
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));

    LoaderChain chain;
    NewerCreateInfo createInfo{};
    createInfo.info = chain.createInfo;
    createInfo.info.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION + 1;
    createInfo.info.structSize = sizeof(NewerCreateInfo);
    createInfo.newerFields[0] = 0x1111111111111111ull;
    createInfo.newerFields[1] = 0x2222222222222222ull;
    createInfo.newerFields[2] = 0x3333333333333333ull;
    NewerCreateInfo loaderSent{};
    std::memcpy(&loaderSent, &createInfo, sizeof(createInfo));

    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &createInfo.info, &instance));
    ASSERT_EQ(1, fakeNext().createCalls);
    ASSERT_TRUE(fakeNext().createHadLayerInfo);

    const XrApiLayerCreateInfo& got = fakeNext().createLayerInfoCopy;
    EXPECT_EQ(XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO, got.structType);
    EXPECT_EQ(static_cast<uint32_t>(XR_API_LAYER_CREATE_INFO_STRUCT_VERSION + 1), got.structVersion);
    EXPECT_EQ(sizeof(NewerCreateInfo), static_cast<size_t>(got.structSize));
    EXPECT_EQ(&chain.downstream, got.nextInfo);
    EXPECT_EQ(chain.createInfo.loaderInstance, got.loaderInstance);
    EXPECT_STREQ(chain.createInfo.settings_file_location, got.settings_file_location);

    ASSERT_EQ(sizeof(createInfo.newerFields), fakeNext().createLayerInfoTailBytes);
    uint64_t tail[3] = {};
    std::memcpy(tail, fakeNext().createLayerInfoTail, sizeof(tail));
    EXPECT_EQ(0x1111111111111111ull, tail[0]);
    EXPECT_EQ(0x2222222222222222ull, tail[1]);
    EXPECT_EQ(0x3333333333333333ull, tail[2]);

    // The loader's struct is untouched: its nextInfo still points at this layer's link.
    EXPECT_EQ(&chain.ours, createInfo.info.nextInfo);
    EXPECT_EQ(0, std::memcmp(&loaderSent, &createInfo, sizeof(createInfo)));
}

TEST_F(LayerDispatch, UT27_NextLayerGetsWholeCreateInfoBeyondTheStackCopy)
{
    // FrameHookLayer.cpp copies the create info on a 512-byte stack buffer when it fits
    // and on the heap above that. A 4 KB struct must still reach the next layer whole:
    // its size, every trailing byte, and nextInfo moved on to the loader's next link.
    constexpr size_t kBytes = 4096;
    struct BigCreateInfo {
        XrApiLayerCreateInfo info;
        unsigned char tail[kBytes - sizeof(XrApiLayerCreateInfo)];
    };
    static_assert(sizeof(BigCreateInfo) == kBytes, "no padding expected");
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));

    LoaderChain chain;
    auto createInfo = std::make_unique<BigCreateInfo>();
    std::memset(createInfo.get(), 0, sizeof(BigCreateInfo));
    createInfo->info = chain.createInfo;
    createInfo->info.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION + 1;
    createInfo->info.structSize = kBytes;
    for (size_t i = 0; i < sizeof(createInfo->tail); ++i) createInfo->tail[i] = static_cast<unsigned char>((i * 31u + 7u) & 0xffu);
    const auto loaderSent = std::make_unique<BigCreateInfo>(*createInfo);

    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &createInfo->info, &instance));
    ASSERT_EQ(1, fakeNext().createCalls);

    const XrApiLayerCreateInfo& got = fakeNext().createLayerInfoCopy;
    EXPECT_EQ(kBytes, static_cast<size_t>(got.structSize));
    EXPECT_EQ(static_cast<uint32_t>(XR_API_LAYER_CREATE_INFO_STRUCT_VERSION + 1), got.structVersion);
    EXPECT_EQ(&chain.downstream, got.nextInfo);
    EXPECT_EQ(chain.createInfo.loaderInstance, got.loaderInstance);
    EXPECT_STREQ(chain.createInfo.settings_file_location, got.settings_file_location);
    EXPECT_EQ(sizeof(createInfo->tail), fakeNext().createLayerInfoTailBytes);
    EXPECT_EQ(srxr_test::fnv1a(createInfo->tail, sizeof(createInfo->tail)), fakeNext().createLayerInfoTailHash);
    EXPECT_EQ(0, std::memcmp(createInfo->tail, fakeNext().createLayerInfoTail, sizeof(fakeNext().createLayerInfoTail)));
    // The loader's struct is untouched.
    EXPECT_EQ(0, std::memcmp(loaderSent.get(), createInfo.get(), kBytes));
}

TEST_F(LayerDispatch, UT27_LookupBeforeAnyInstanceIsHandleInvalid)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstance handles[] = {XR_NULL_HANDLE, fakeHandle<XrInstance>(0xBEEF)};
    for (const XrInstance instance : handles) {
        XrResult result = XR_SUCCESS;
        lookup(request, instance, "xrCreateSession", &result);
        EXPECT_EQ(XR_ERROR_HANDLE_INVALID, result);
    }
    EXPECT_EQ(0, fakeNext().gipaCalls);
}

TEST_F(LayerDispatch, UT27_NoExceptionLeavesTheLayer)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstanceCreateInfo game = gameCreateInfo();

    // xrCreateApiLayerInstance: the next layer throws.
    {
        LoaderChain chain;
        XrInstance instance = XR_NULL_HANDLE;
        fakeNext().throwInCreate = true;
        EXPECT_EQ(XR_ERROR_INITIALIZATION_FAILED, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
        fakeNext().throwInCreate = false;
    }

    LoaderChain chain;
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
    const auto waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(request, instance, "xrWaitFrame"));
    const auto endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(request, instance, "xrEndFrame"));
    const auto destroy = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, instance, "xrDestroyInstance"));
    ASSERT_TRUE(reinterpret_cast<PFN_xrVoidFunction>(waitFrame) != fakeFunction("xrWaitFrame"));
    ASSERT_TRUE(reinterpret_cast<PFN_xrVoidFunction>(destroy) != fakeFunction("xrDestroyInstance"));
    const XrSession session = fakeHandle<XrSession>(0x5001);

    // xrGetInstanceProcAddr: the next layer throws.
    XrResult result = XR_SUCCESS;
    fakeNext().throwOnceInGipaFor = "xrCreateSession";
    lookup(request, instance, "xrCreateSession", &result);
    EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, result);

    // xrWaitFrame and xrEndFrame: the runtime throws.
    XrFrameWaitInfo waitInfo = xrStruct<XrFrameWaitInfo>(XR_TYPE_FRAME_WAIT_INFO);
    XrFrameState state = xrStruct<XrFrameState>(XR_TYPE_FRAME_STATE);
    fakeNext().throwInWait = true;
    EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, waitFrame(session, &waitInfo, &state));
    fakeNext().throwInWait = false;
    XrFrameEndInfo endInfo = xrStruct<XrFrameEndInfo>(XR_TYPE_FRAME_END_INFO);
    fakeNext().throwInEnd = true;
    EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, endFrame(session, &endInfo));
    fakeNext().throwInEnd = false;

    // Frames carry on normally afterwards.
    EXPECT_EQ(0, runFrames(waitFrame, endFrame, session, 3));

    // xrDestroyInstance: the runtime throws.
    fakeNext().throwInDestroy = true;
    EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, destroy(instance));
    fakeNext().throwInDestroy = false;

    // Every one was caught and counted: create, lookup, wait, end, destroy.
    EXPECT_EQ(5u, layer->caughtExceptions());
}

TEST_F(LayerDispatch, UT27_CaughtExceptionsAreCountedAndFirstPerEntryPointLoggedOnce)
{
    // FrameHookLayer.h: every caught exception is counted ("exceptions" in the summary
    // line); the first in each entry point is reported once to the log with the entry
    // point's name. Three exceptions in each of five entry points while the log runs.
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstanceCreateInfo game = gameCreateInfo();
    LoaderChain chain;
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
    ASSERT_TRUE(layer->log().running());
    const auto waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(request, instance, "xrWaitFrame"));
    const auto endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(request, instance, "xrEndFrame"));
    const auto destroy = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, instance, "xrDestroyInstance"));
    ASSERT_TRUE(reinterpret_cast<PFN_xrVoidFunction>(destroy) != fakeFunction("xrDestroyInstance"));
    const XrSession session = fakeHandle<XrSession>(0x5001);
    EXPECT_EQ(0u, layer->caughtExceptions());
    // A report goes through write(), which drops a line when the log writer holds the
    // queue's lock (counted). A pause after each call leaves the writer idle.
    const auto letLogIdle = [] { std::this_thread::sleep_for(std::chrono::milliseconds(2)); };

    for (int i = 0; i < 3; ++i) {
        SCOPED_TRACE("round " + std::to_string(i));
        XrResult result = XR_SUCCESS;
        fakeNext().throwOnceInGipaFor = "xrCreateSession";
        lookup(request, instance, "xrCreateSession", &result);
        EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, result);
        letLogIdle();

        XrFrameWaitInfo waitInfo = xrStruct<XrFrameWaitInfo>(XR_TYPE_FRAME_WAIT_INFO);
        XrFrameState state = xrStruct<XrFrameState>(XR_TYPE_FRAME_STATE);
        fakeNext().throwInWait = true;
        EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, waitFrame(session, &waitInfo, &state));
        fakeNext().throwInWait = false;
        letLogIdle();

        XrFrameEndInfo endInfo = xrStruct<XrFrameEndInfo>(XR_TYPE_FRAME_END_INFO);
        fakeNext().throwInEnd = true;
        EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, endFrame(session, &endInfo));
        fakeNext().throwInEnd = false;
        letLogIdle();

        LoaderChain other;  // a second instance's create, while the first is timed
        XrInstance second = XR_NULL_HANDLE;
        fakeNext().throwInCreate = true;
        EXPECT_EQ(XR_ERROR_INITIALIZATION_FAILED, request.createApiLayerInstance(&game, &other.createInfo, &second));
        fakeNext().throwInCreate = false;
        letLogIdle();
    }
    EXPECT_EQ(12u, layer->caughtExceptions());

    // A window closes after them (11 frames of 11.1 ms in a 100 ms window): its summary
    // line carries the count so far.
    EXPECT_EQ(0, runFrames(waitFrame, endFrame, session, 12));

    for (int i = 0; i < 3; ++i) {
        fakeNext().throwInDestroy = true;
        EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, destroy(instance));
        fakeNext().throwInDestroy = false;
        letLogIdle();
    }
    EXPECT_EQ(15u, layer->caughtExceptions());
    ASSERT_EQ(XR_SUCCESS, destroy(instance));  // stops the log after writing what is queued
    EXPECT_FALSE(layer->log().running());

    const std::vector<std::string> lines = srxr_test::readLines(goodLog());
    const uint64_t dropped = layer->log().droppedLines();
    // One report per entry point, however many were caught. write() may drop a line when
    // the queue's lock is busy (counted in droppedLines), so a missing one must be counted.
    uint64_t unreported = 0;
    for (const char* name : {"xrGetInstanceProcAddr", "xrWaitFrame", "xrEndFrame", "xrCreateApiLayerInstance", "xrDestroyInstance"}) {
        SCOPED_TRACE(name);
        size_t reports = 0;
        for (const std::string& line : lines) {
            if (line.find("xception") != std::string::npos && line.find(name) != std::string::npos) ++reports;
        }
        EXPECT_LE(reports, 1u);
        if (reports == 0) ++unreported;
    }
    EXPECT_LE(unreported, dropped) << unreported << " entry points without a report, " << dropped << " log lines dropped";

    size_t summaries = 0;
    for (const std::string& line : lines) {
        Summary s;
        if (!parseSummary(line, s)) continue;
        ++summaries;
        SCOPED_TRACE(line);
        EXPECT_EQ(12u, s.exceptions);
    }
    if (summaries == 0) {
        EXPECT_GT(dropped, 0u) << "the window's summary line is neither in the log nor counted as dropped";
    } else {
        EXPECT_EQ(1u, summaries);
    }
}

TEST_F(LayerDispatch, UT27_RefusesBadLayerCreateInfo)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    struct Case {
        const char* what;
        void (*spoil)(LoaderChain&);
    };
    const Case cases[] = {
        {"create info struct type", [](LoaderChain& c) { c.createInfo.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO; }},
        {"create info struct version", [](LoaderChain& c) { c.createInfo.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION - 1; }},
        {"create info struct size", [](LoaderChain& c) { c.createInfo.structSize = sizeof(XrApiLayerCreateInfo) - 8; }},
        {"no next info", [](LoaderChain& c) { c.createInfo.nextInfo = nullptr; }},
        {"next info struct type", [](LoaderChain& c) { c.ours.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO; }},
        {"next info struct version", [](LoaderChain& c) { c.ours.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION - 1; }},
        {"next info struct size", [](LoaderChain& c) { c.ours.structSize = sizeof(XrApiLayerNextInfo) - 8; }},
        {"next info names another layer", [](LoaderChain& c) {
             std::snprintf(c.ours.layerName, XR_MAX_API_LAYER_NAME_SIZE, "%s", "XR_APILAYER_UT_someone_else");
         }},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        srxr_test::resetFakeNext();
        LoaderChain chain;
        c.spoil(chain);
        const XrInstanceCreateInfo game = gameCreateInfo();
        XrInstance instance = XR_NULL_HANDLE;
        const XrResult result = request.createApiLayerInstance(&game, &chain.createInfo, &instance);
        EXPECT_TRUE(XR_FAILED(result));
        EXPECT_EQ(XR_ERROR_INITIALIZATION_FAILED, result);
        EXPECT_EQ(0, fakeNext().createCalls);
        EXPECT_EQ(XR_NULL_HANDLE, instance);
    }
}

TEST_F(LayerDispatch, UT27_SecondInstancePassesThroughUntouched)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstanceCreateInfo game = gameCreateInfo();

    LoaderChain first;
    XrInstance a = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &first.createInfo, &a));
    const PFN_xrVoidFunction aWait = lookup(request, a, "xrWaitFrame");
    ASSERT_TRUE(aWait != fakeFunction("xrWaitFrame") && aWait != nullptr && aWait != sentinel());

    LoaderChain second;
    XrInstance b = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &second.createInfo, &b));
    EXPECT_EQ(2, fakeNext().createCalls);
    EXPECT_EQ(fakeNext().lastCreatedInstance, b);
    EXPECT_NE(a, b);
    EXPECT_EQ(&second.downstream, fakeNext().createLayerInfoCopy.nextInfo);

    for (const char* name : kHookedNames) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(lookup(request, b, name) == fakeFunction(name));
    }
    // The first instance is still hooked.
    EXPECT_TRUE(lookup(request, a, "xrWaitFrame") == aWait);
    EXPECT_TRUE(lookup(request, a, "xrEndFrame") != fakeFunction("xrEndFrame"));
}

TEST_F(LayerDispatch, UT27_SetupFailureOnSecondInstanceLeavesFirstHooked)
{
    // Stepping aside is "for that instance" (FrameHookLayer.h, SR-11). Here the layer's
    // first allocation after the second create succeeds fails, as when memory runs out
    // while it records that instance. The first instance, already timed, must keep its
    // hooks, and its frames and destroy must still reach the runtime.
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstanceCreateInfo game = gameCreateInfo();

    LoaderChain first;
    XrInstance a = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &first.createInfo, &a));
    const auto waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(request, a, "xrWaitFrame"));
    const auto endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(request, a, "xrEndFrame"));
    const auto destroyA = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, a, "xrDestroyInstance"));
    ASSERT_TRUE(reinterpret_cast<PFN_xrVoidFunction>(waitFrame) != fakeFunction("xrWaitFrame"));
    ASSERT_TRUE(reinterpret_cast<PFN_xrVoidFunction>(destroyA) != fakeFunction("xrDestroyInstance"));

    LoaderChain second;
    XrInstance b = XR_NULL_HANDLE;
    fakeNext().failAllocationAfterCreate = true;
    EXPECT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &second.createInfo, &b));
    const bool injected = !srxr_test::cancelAllocationFailure();
    SCOPED_TRACE(injected ? "allocation failed inside the second instance's setup" : "the second instance's setup allocated nothing; no failure injected");
    EXPECT_EQ(fakeNext().lastCreatedInstance, b);

    // The first instance: still timed, frames pass through, destroy reaches the runtime.
    const PFN_xrVoidFunction aWait = lookup(request, a, "xrWaitFrame");
    EXPECT_TRUE(aWait != fakeFunction("xrWaitFrame") && aWait != nullptr && aWait != sentinel());
    EXPECT_EQ(0, runFrames(waitFrame, endFrame, fakeHandle<XrSession>(0x5001), 3));
    EXPECT_EQ(3, fakeNext().waitCalls);
    EXPECT_EQ(3, fakeNext().endCalls);
    EXPECT_TRUE(layer->log().running());
    EXPECT_EQ(XR_SUCCESS, destroyA(a));
    EXPECT_EQ(1, fakeNext().destroyCalls);
    EXPECT_EQ(a, fakeNext().destroyedInstance);
    EXPECT_FALSE(layer->log().running());
}

TEST_F(LayerDispatch, UT27_EachInstanceKeepsItsOwnNextChain)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstanceCreateInfo game = gameCreateInfo();
    int* const calls = fakeNext().gipaCallsByChain;

    // A is created through chain 1 and timed; B through chain 2 and passed through.
    LoaderChain first;
    first.ours.nextGetInstanceProcAddr = srxr_test::fakeChainGetInstanceProcAddr(1);
    XrInstance a = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &first.createInfo, &a));
    LoaderChain second;
    second.ours.nextGetInstanceProcAddr = srxr_test::fakeChainGetInstanceProcAddr(2);
    XrInstance b = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &second.createInfo, &b));

    // Each instance's lookups go down its own chain.
    const int before1 = calls[1];
    const int before2 = calls[2];
    EXPECT_TRUE(lookup(request, a, "xrCreateSession") == fakeFunction("xrCreateSession"));
    EXPECT_EQ(before1 + 1, calls[1]);
    EXPECT_EQ(before2, calls[2]);
    EXPECT_TRUE(lookup(request, b, "xrCreateSession") == fakeFunction("xrCreateSession"));
    EXPECT_EQ(before1 + 1, calls[1]);
    EXPECT_EQ(before2 + 1, calls[2]);
    const PFN_xrVoidFunction aWait = lookup(request, a, "xrWaitFrame");
    EXPECT_TRUE(aWait != fakeFunction("xrWaitFrame") && aWait != nullptr && aWait != sentinel());
    EXPECT_EQ(before2 + 1, calls[2]);

    // An instance the layer never saw created goes down the newest chain.
    const int newest = calls[2];
    EXPECT_TRUE(lookup(request, fakeHandle<XrInstance>(0xBEEF), "xrCreateSession") == fakeFunction("xrCreateSession"));
    EXPECT_EQ(newest + 1, calls[2]);

    // A destroyed, C created through chain 0: C is timed and uses chain 0; B keeps chain 2.
    const auto destroyA = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, a, "xrDestroyInstance"));
    ASSERT_EQ(XR_SUCCESS, destroyA(a));
    LoaderChain third;
    XrInstance c = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &third.createInfo, &c));
    const int c0 = calls[0];
    const int c2 = calls[2];
    const PFN_xrVoidFunction cWait = lookup(request, c, "xrWaitFrame");
    EXPECT_TRUE(cWait != fakeFunction("xrWaitFrame") && cWait != nullptr && cWait != sentinel());
    EXPECT_EQ(c0 + 1, calls[0]);
    EXPECT_TRUE(lookup(request, b, "xrCreateSession") == fakeFunction("xrCreateSession"));
    EXPECT_EQ(c0 + 1, calls[0]);
    EXPECT_EQ(c2 + 1, calls[2]);
}

TEST_F(LayerDispatch, UT27_ReusedHandleGetsTheNewInstancesChain)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstanceCreateInfo game = gameCreateInfo();
    int* const calls = fakeNext().gipaCallsByChain;

    // A is timed. B (chain 1) passes through, so the layer never sees B destroyed;
    // the runtime then hands B's handle to a new instance D on chain 2.
    LoaderChain first;
    XrInstance a = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &first.createInfo, &a));
    const XrInstance reused = fakeHandle<XrInstance>(0x2001);
    fakeNext().forcedInstanceHandle = 0x2001;
    LoaderChain second;
    second.ours.nextGetInstanceProcAddr = srxr_test::fakeChainGetInstanceProcAddr(1);
    XrInstance b = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &second.createInfo, &b));
    ASSERT_EQ(reused, b);
    LoaderChain third;
    third.ours.nextGetInstanceProcAddr = srxr_test::fakeChainGetInstanceProcAddr(2);
    XrInstance d = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &third.createInfo, &d));
    ASSERT_EQ(reused, d);

    const int before1 = calls[1];
    const int before2 = calls[2];
    EXPECT_TRUE(lookup(request, d, "xrCreateSession") == fakeFunction("xrCreateSession"));
    EXPECT_EQ(before1, calls[1]);
    EXPECT_EQ(before2 + 1, calls[2]);
}

TEST_F(LayerDispatch, UT27_DestroyPassesThroughThenNextInstanceIsHookedAgain)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstanceCreateInfo game = gameCreateInfo();

    LoaderChain first;
    XrInstance a = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &first.createInfo, &a));
    EXPECT_TRUE(layer->log().running());
    const auto destroyA = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, a, "xrDestroyInstance"));
    ASSERT_TRUE(destroyA != nullptr && reinterpret_cast<PFN_xrVoidFunction>(destroyA) != fakeFunction("xrDestroyInstance"));

    EXPECT_EQ(XR_SUCCESS, destroyA(a));
    EXPECT_EQ(1, fakeNext().destroyCalls);
    EXPECT_EQ(a, fakeNext().destroyedInstance);
    EXPECT_FALSE(layer->log().running());
    EXPECT_TRUE(std::filesystem::is_regular_file(goodLog()));
    // No longer tracked: its handle gets the next layer's functions.
    EXPECT_TRUE(lookup(request, a, "xrWaitFrame") == fakeFunction("xrWaitFrame"));

    LoaderChain second;
    XrInstance c = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &second.createInfo, &c));
    EXPECT_TRUE(layer->log().running());
    const PFN_xrVoidFunction cWait = lookup(request, c, "xrWaitFrame");
    EXPECT_TRUE(cWait != fakeFunction("xrWaitFrame") && cWait != nullptr && cWait != sentinel());

    // A destroy error comes back unchanged.
    const auto destroyC = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, c, "xrDestroyInstance"));
    fakeNext().destroyResult = XR_ERROR_RUNTIME_FAILURE;
    EXPECT_EQ(XR_ERROR_RUNTIME_FAILURE, destroyC(c));
    EXPECT_EQ(c, fakeNext().destroyedInstance);
}

TEST_F(LayerDispatch, UT27_FailedCreatePassesErrorAndTracksNothing)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstanceCreateInfo game = gameCreateInfo();

    // The game's variable still holds an old handle; a failed create leaves it as it was.
    LoaderChain failing;
    const XrInstance stale = fakeHandle<XrInstance>(0xDEAD);
    XrInstance none = stale;
    fakeNext().createResult = XR_ERROR_RUNTIME_UNAVAILABLE;
    EXPECT_EQ(XR_ERROR_RUNTIME_UNAVAILABLE, request.createApiLayerInstance(&game, &failing.createInfo, &none));
    EXPECT_EQ(stale, none);

    // Nothing was left tracked, so the game's next try is hooked.
    LoaderChain retry;
    XrInstance instance = XR_NULL_HANDLE;
    fakeNext().createResult = XR_SUCCESS;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &retry.createInfo, &instance));
    const PFN_xrVoidFunction wait = lookup(request, instance, "xrWaitFrame");
    EXPECT_TRUE(wait != fakeFunction("xrWaitFrame") && wait != nullptr && wait != sentinel());
}

// ---------------------------------------------------------------------------------
// UT-28 (proposed) FrameHook: timing through the hooked calls.

TEST_F(FrameHook, UT28_LogsOneSummaryPerClosedWindowAndKeepsSetupLines)
{
    // The layer's own time is 0, so the logged durations are exactly the runtime's.
    srxr_test::setFakeClock(5'000 * kMs, 0);
    const XrSession session = fakeHandle<XrSession>(0x5001);
    fakeNext().waitDownstreamNs = 4 * kMs;
    fakeNext().endDownstreamNs = 1 * kMs;

    struct Run {
        std::vector<std::string> lines;
        uint64_t dropped = 0;
        uint64_t lockMisses = 0;
        int frameFailures = 0;
    };
    const auto runInstance = [&](const char* logName, int frames, Run& run) {
        auto layer = makeActiveLayer(settingsWithLog(goodLog(logName)));
        XrNegotiateApiLayerRequest request = emptyRequest();
        ASSERT_EQ(XR_SUCCESS, negotiate(&request));
        LoaderChain chain;
        const XrInstanceCreateInfo game = gameCreateInfo();
        XrInstance instance = XR_NULL_HANDLE;
        ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
        const auto waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(request, instance, "xrWaitFrame"));
        const auto endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(request, instance, "xrEndFrame"));
        // A short pause per frame, as a real frame has: the log writer is idle when a summary comes.
        run.frameFailures = runFrames(waitFrame, endFrame, session, frames, std::chrono::milliseconds(2));
        const auto destroy = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, instance, "xrDestroyInstance"));
        ASSERT_EQ(XR_SUCCESS, destroy(instance));  // stops the log, writing every queued line
        run.lines = srxr_test::readLines(goodLog(logName));
        run.dropped = layer->log().droppedLines();
        run.lockMisses = layer->timerLockMisses();
        srxr::setActiveLayerForTesting(nullptr);
    };

    // Setup and teardown lines go through writeOutsideFrame(): none is ever dropped.
    Run baseline;
    runInstance("baseline.log", 0, baseline);
    EXPECT_EQ(0u, baseline.dropped);
    EXPECT_FALSE(baseline.lines.empty());
    Summary unused;
    for (const std::string& line : baseline.lines) EXPECT_FALSE(parseSummary(line, unused)) << line;

    // 40 frames at 90 Hz through 100 ms windows: windows close at frames 11, 22 and 33.
    Run framed;
    runInstance("frames.log", 40, framed);
    EXPECT_EQ(0, framed.frameFailures);
    EXPECT_EQ(0u, framed.lockMisses);

    std::vector<Summary> summaries;
    size_t otherLines = 0;
    for (const std::string& line : framed.lines) {
        Summary s;
        if (parseSummary(line, s)) {
            summaries.push_back(s);
        } else {
            ++otherLines;
        }
    }
    // Every setup and teardown line is in the file; the only lines write() may drop
    // (a busy lock, by design) are summaries, and those are counted.
    EXPECT_EQ(baseline.lines.size(), otherLines);
    EXPECT_EQ(3u, summaries.size() + framed.dropped) << summaries.size() << " summaries written, " << framed.dropped << " dropped";
    EXPECT_FALSE(summaries.empty());

    for (size_t i = 0; i < summaries.size(); ++i) {
        SCOPED_TRACE("summary " + std::to_string(i));
        const Summary& s = summaries[i];
        EXPECT_EQ(11u, s.frames);
        EXPECT_NEAR(111.111, s.spanMs, 0.06);
        EXPECT_NEAR(4.0, s.waitMean, 0.001);
        EXPECT_NEAR(4.0, s.waitP99, 0.001);
        EXPECT_NEAR(4.0, s.waitMax, 0.001);
        EXPECT_NEAR(1.0, s.endMean, 0.001);
        EXPECT_NEAR(1.0, s.endP99, 0.001);
        EXPECT_NEAR(1.0, s.endMax, 0.001);
        EXPECT_NEAR(0.0, s.layerMean, 0.0001);
        EXPECT_NEAR(0.0, s.layerP99, 0.0001);
        EXPECT_NEAR(0.0, s.layerMax, 0.0001);
        EXPECT_EQ(0u, s.missed);
        EXPECT_EQ(0u, s.droppedSamples);
        EXPECT_EQ(0u, s.lockMisses);
        EXPECT_EQ(0u, s.exceptions);
    }
}

TEST_F(FrameHook, UT28_LayerTimePerFrameIncludesTheWaitCall)
{
    // FrameHookLayer.h: "layer" is the layer's own time per frame, each xrEndFrame call's
    // time plus that of the latest xrWaitFrame call before it. A per-thread fake clock
    // moving 1 ms a read gives every call of a kind the same own time.
    //   Phase A: 33 whole frames close three 100 ms windows of 11 frames. Every frame is
    //   wait + end: mean = p99 = max = A.
    //   Phase B: 3 x 64 xrEndFrame calls with no xrWaitFrame fill three 64-frame windows.
    //   The first carries in phase A's closing frame (max A, mean (A + 63 E) / 64); the
    //   other two are the end call alone: mean = p99 = max = E.
    // So the wait call's own time W = A - E and E must both be above 0.
    // Summary lines go through write(), which may drop one on a busy lock (counted). A
    // pause before each closing call keeps the log writer idle, and each kind of window
    // comes more than once.
    srxr_test::setFakeClock(5'000 * kMs, 1 * kMs);
    auto layer = makeActiveLayer(settingsWithLog(goodLog()), &srxr_test::fakeThreadClockNs);
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    LoaderChain chain;
    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
    const auto waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(request, instance, "xrWaitFrame"));
    const auto endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(request, instance, "xrEndFrame"));
    const XrSession session = fakeHandle<XrSession>(0x5001);
    EXPECT_EQ(0, runFrames(waitFrame, endFrame, session, 33, std::chrono::milliseconds(2)));
    for (int window = 0; window < 3; ++window) {
        for (int i = 0; i < 64; ++i) {
            if (i == 63) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            XrFrameEndInfo endInfo = xrStruct<XrFrameEndInfo>(XR_TYPE_FRAME_END_INFO);
            EXPECT_EQ(XR_SUCCESS, endFrame(session, &endInfo));
        }
    }
    const auto destroy = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, instance, "xrDestroyInstance"));
    ASSERT_EQ(XR_SUCCESS, destroy(instance));

    std::vector<Summary> whole;
    std::vector<Summary> endOnly;
    size_t summaries = 0;
    for (const std::string& line : srxr_test::readLines(goodLog())) {
        Summary s;
        if (!parseSummary(line, s)) continue;
        ++summaries;
        if (s.frames == 11) whole.push_back(s);
        if (s.frames == 64) endOnly.push_back(s);
    }
    const uint64_t dropped = layer->log().droppedLines();
    EXPECT_EQ(6u, summaries + dropped) << summaries << " summaries written, " << dropped << " dropped";
    EXPECT_EQ(summaries, whole.size() + endOnly.size());
    ASSERT_FALSE(whole.empty()) << "dropped log lines: " << dropped;
    ASSERT_FALSE(endOnly.empty()) << "dropped log lines: " << dropped;

    const double a = whole[0].layerMean;
    for (const Summary& s : whole) {
        EXPECT_NEAR(a, s.layerMean, 0.0001);
        EXPECT_NEAR(a, s.layerP99, 0.0001);
        EXPECT_NEAR(a, s.layerMax, 0.0001);
    }
    // The window with the end call alone has the lowest mean.
    const Summary* alone = &endOnly[0];
    for (const Summary& s : endOnly) {
        if (s.layerMean < alone->layerMean) alone = &s;
    }
    const double e = alone->layerMean;
    ASSERT_NEAR(e, alone->layerMax, 0.0001) << "no window of the end call alone was logged; dropped log lines: " << dropped;
    EXPECT_NEAR(e, alone->layerP99, 0.0001);
    EXPECT_GT(e, 0.01);
    EXPECT_GT(a - e, 0.01) << "per frame " << a << " ms with the wait call, " << e << " ms without: the wait call's time is missing";
    for (const Summary& s : endOnly) {
        if (s.layerMax > e + 0.0001) {
            // The first end-only window: phase A's closing frame counts in it.
            EXPECT_NEAR(a, s.layerMax, 0.0001);
            EXPECT_NEAR((a + 63.0 * e) / 64.0, s.layerMean, 0.0002);
        }
    }
}

TEST_F(FrameHook, UT28_WaitAndEndFrameOnTwoThreadsAddUp)
{
    // Some engines call xrWaitFrame and xrEndFrame on different threads. One thread waits
    // and another ends, N times each, at the same time. Nothing may crash, and every call
    // reaches the runtime and its result comes back. FrameHookLayer.h: lock misses count
    // hooked calls whose timing was skipped because the other hook held the timer, each
    // losing all of its samples. So every hooked call is in the window or one miss:
    //   lock misses = calls - waits kept - frames.
    // Waits kept follow from the display times: the fake runtime predicts them one period
    // apart for every xrWaitFrame, so each skipped wait shows as a missed frame
    // (FrameTimer.h: display periods skipped between consecutive kept results):
    //   waits kept = (last display - first display) / period + 1 - missed.
    constexpr int kFrames = 2000;
    constexpr int64_t kGapPeriods = 10'000;  // the closing frame's display time jump
    fakeNext().displayPeriod = 1 * kMs;
    srxr::FrameHookSettings settings = settingsWithLog(goodLog());
    settings.timingWindowNs = 5'000 * kMs;  // closes only at the jump
    settings.timingCapacityFrames = 4096;
    auto layer = makeActiveLayer(settings);
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    LoaderChain chain;
    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
    const auto waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(request, instance, "xrWaitFrame"));
    const auto endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(request, instance, "xrEndFrame"));
    const XrSession session = fakeHandle<XrSession>(0x5001);

    // One frame alone first: the window's first display time is known to be kept.
    EXPECT_EQ(0, runFrames(waitFrame, endFrame, session, 1));

    std::atomic<int> waitFailures{0};
    std::atomic<int> endFailures{0};
    std::atomic<int> ready{0};
    const auto startTogether = [&ready] {
        ready.fetch_add(1);
        while (ready.load() < 2) std::this_thread::yield();
    };
    std::thread waiter([&] {
        startTogether();
        for (int i = 0; i < kFrames; ++i) {
            XrFrameWaitInfo waitInfo = xrStruct<XrFrameWaitInfo>(XR_TYPE_FRAME_WAIT_INFO);
            XrFrameState state = xrStruct<XrFrameState>(XR_TYPE_FRAME_STATE);
            if (waitFrame(session, &waitInfo, &state) != XR_SUCCESS) waitFailures.fetch_add(1);
        }
    });
    std::thread ender([&] {
        startTogether();
        for (int i = 0; i < kFrames; ++i) {
            XrFrameEndInfo endInfo = xrStruct<XrFrameEndInfo>(XR_TYPE_FRAME_END_INFO);
            if (endFrame(session, &endInfo) != XR_SUCCESS) endFailures.fetch_add(1);
        }
    });
    waiter.join();
    ender.join();
    EXPECT_EQ(0, waitFailures.load());
    EXPECT_EQ(0, endFailures.load());
    EXPECT_EQ(kFrames + 1, fakeNext().waitCalls);
    EXPECT_EQ(kFrames + 1, fakeNext().endCalls);

    // One more frame alone, kGapPeriods later, closes the window with everything in it.
    // The pause leaves the log writer idle, so write() doesn't drop the summary line.
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    fakeNext().nextDisplayTime += kGapPeriods * fakeNext().displayPeriod;
    EXPECT_EQ(0, runFrames(waitFrame, endFrame, session, 1));
    const uint64_t lockMisses = layer->timerLockMisses();
    const auto destroy = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, instance, "xrDestroyInstance"));
    ASSERT_EQ(XR_SUCCESS, destroy(instance));

    std::vector<Summary> summaries;
    for (const std::string& line : srxr_test::readLines(goodLog())) {
        Summary s;
        if (parseSummary(line, s)) summaries.push_back(s);
    }
    ASSERT_EQ(1u, summaries.size()) << "dropped log lines: " << layer->log().droppedLines();
    const Summary& s = summaries[0];
    // Display times: the first frame at step 0, the threaded waits at 1..N, the last frame
    // at N + 1 + kGapPeriods. The first and last are always kept.
    const uint64_t displaySteps = static_cast<uint64_t>(kFrames) + 1 + static_cast<uint64_t>(kGapPeriods);
    EXPECT_NEAR(static_cast<double>(displaySteps), s.spanMs, 0.06);
    ASSERT_LE(static_cast<uint64_t>(s.missed), displaySteps);
    const uint64_t waitsKept = displaySteps + 1 - s.missed;
    const uint64_t calls = 2u * (kFrames + 2);
    EXPECT_LE(waitsKept, static_cast<uint64_t>(kFrames) + 2);
    EXPECT_LE(static_cast<uint64_t>(s.frames), static_cast<uint64_t>(kFrames) + 2);
    EXPECT_EQ(calls - waitsKept - s.frames, lockMisses) << "waits kept " << waitsKept << ", frames " << s.frames << ", lock misses " << lockMisses;
    EXPECT_EQ(lockMisses, s.lockMisses);
    EXPECT_EQ(0u, s.droppedSamples);
    EXPECT_EQ(0u, s.exceptions);
}

TEST_F(FrameHook, UT28_HookedFramesDontAllocateAfterWarmUp)
{
    auto layer = makeActiveLayer(settingsWithLog(goodLog()));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    LoaderChain chain;
    const XrInstanceCreateInfo game = gameCreateInfo();
    XrInstance instance = XR_NULL_HANDLE;
    ASSERT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
    const auto waitFrame = reinterpret_cast<PFN_xrWaitFrame>(lookup(request, instance, "xrWaitFrame"));
    const auto endFrame = reinterpret_cast<PFN_xrEndFrame>(lookup(request, instance, "xrEndFrame"));
    const XrSession session = fakeHandle<XrSession>(0x5001);

    // Warm-up: the first window closes and logs its summary.
    EXPECT_EQ(0, runFrames(waitFrame, endFrame, session, 12));

    // Two more windows, each closing and logging, with nothing allocated on this thread.
    srxr_test::startCountingAllocations();
    const int failures = runFrames(waitFrame, endFrame, session, 24);
    const uint64_t allocations = srxr_test::stopCountingAllocations();
    EXPECT_EQ(0, failures);
    EXPECT_EQ(0u, allocations);
}

// --- UT-15, the live box (M3, 0e7fb01) ----------------------------------------------
// Through the real hooks with the fake runtime and renderer, a fake test-mask.cfg
// (FrameHookTestSupport.hpp FakeMaskFile) in FrameHookSettings::maskSettingsFile, no
// watcher thread (maskWatcherThread false) and FrameHookLayer::pollMaskSettings for one
// check, except in the one case that runs the thread. From FrameHookLayer.h ("Live box"),
// FrameHookSettings.h, LiveMaskBox.h, MaskSettingsWatcher.h and src/varjo/README.md:
// after a reload, the draw matrix takes each vertex of the mesh uploaded at session start
// (the start box) to where the same corner of the live box projects; an unchanged box
// draws exactly the matrices of before; both eyes of a frame use one box; a bad, missing,
// empty or oversized file keeps the box; restart-only keys are logged and ignored;
// variables still win; masked frames stay allocation-free. Log lines written by
// pollMaskSettings go through LayerLog, which may drop a line and count it (LayerLog.h),
// so a line missing from the log file passes only with a dropped line counted.

namespace
{
// The box rotation by hand: R = Ry(yaw) * Rx(pitch) * Rz(roll), applied to v.
srxr::detection::Vec3 rotateYawPitchRollByHand(const float (&ypr)[3], srxr::detection::Vec3 v)
{
    const float k = 3.14159265358979323846f / 180.0f;
    const float cy = std::cos(ypr[0] * k), sy = std::sin(ypr[0] * k);
    const float cp = std::cos(ypr[1] * k), sp = std::sin(ypr[1] * k);
    const float cr = std::cos(ypr[2] * k), sr = std::sin(ypr[2] * k);
    const srxr::detection::Vec3 a{cr * v.x - sr * v.y, sr * v.x + cr * v.y, v.z};  // roll about +Z
    const srxr::detection::Vec3 b{a.x, cp * a.y - sp * a.z, sp * a.y + cp * a.z};   // pitch about +X
    return {cy * b.x + sy * b.z, b.y, -sy * b.x + cy * b.z};                        // yaw about +Y
}
srxr::detection::Vec3 inverseRotateYawPitchRollByHand(const float (&ypr)[3], srxr::detection::Vec3 v)
{
    const float k = 3.14159265358979323846f / 180.0f;
    const float cy = std::cos(ypr[0] * k), sy = std::sin(ypr[0] * k);
    const float cp = std::cos(ypr[1] * k), sp = std::sin(ypr[1] * k);
    const float cr = std::cos(ypr[2] * k), sr = std::sin(ypr[2] * k);
    const srxr::detection::Vec3 a{cy * v.x - sy * v.z, v.y, sy * v.x + cy * v.z};
    const srxr::detection::Vec3 b{a.x, cp * a.y + sp * a.z, -sp * a.y + cp * a.z};
    return {cr * b.x + sr * b.y, -sr * b.x + cr * b.y, b.z};
}

void applyMat(const float (&m)[16], const float (&p)[4], float (&out)[4])
{
    for (int r = 0; r < 4; ++r) {
        out[r] = 0.0f;
        for (int c = 0; c < 4; ++c) out[r] += m[4 * r + c] * p[c];
    }
}

srxr::MaskSettings liveBox(const float (&c)[3], const float (&s)[3], const float (&r)[3], srxr::MaskSettings base)
{
    for (int i = 0; i < 3; ++i) {
        base.boxCenterM[i] = c[i];
        base.boxSizeM[i] = s[i];
        base.boxRotationDeg[i] = r[i];
    }
    return base;
}

std::string boxText(const srxr::MaskSettings& b, const char* extra = "")
{
    char text[512];
    std::snprintf(text, sizeof(text), "%sbox_center_m = %.6f, %.6f, %.6f\nbox_size_m = %.6f, %.6f, %.6f\nbox_rotation_deg = %.6f, %.6f, %.6f\n", extra,
        b.boxCenterM[0], b.boxCenterM[1], b.boxCenterM[2], b.boxSizeM[0], b.boxSizeM[1], b.boxSizeM[2], b.boxRotationDeg[0], b.boxRotationDeg[1],
        b.boxRotationDeg[2]);
    return text;
}

// A draw's matrix takes every vertex of the start mesh (anchor reference_space) to the
// clip position of the same corner of the live box, projected for that eye's located
// pose and fov with the start settings' near and far.
void expectDrawMapsStartBoxToLiveBox(const srxr_test::FakeRenderer& r, const srxr_test::FakeRendererDraw& d, const XrView& view,
    const srxr::MaskSettings& start, const srxr::MaskSettings& live)
{
    ASSERT_EQ(1u, d.eyeCount);
    const srxr::mask::Mat4 eyeClip = srxr::mask::clipFromMesh(toFov(view.fov), toPose(view.pose), srxr::detection::identityPose(), start.nearM, start.farM);
    for (uint32_t v = 0; v < r.meshVertexCount; ++v) {
        SCOPED_TRACE(testing::Message() << "mesh vertex " << v);
        const srxr::detection::Vec3 p{r.meshPositions[3 * v], r.meshPositions[3 * v + 1], r.meshPositions[3 * v + 2]};
        const srxr::detection::Vec3 local = inverseRotateYawPitchRollByHand(start.boxRotationDeg,
            {p.x - start.boxCenterM[0], p.y - start.boxCenterM[1], p.z - start.boxCenterM[2]});
        const srxr::detection::Vec3 unit{local.x / start.boxSizeM[0], local.y / start.boxSizeM[1], local.z / start.boxSizeM[2]};
        const srxr::detection::Vec3 turned = rotateYawPitchRollByHand(live.boxRotationDeg, {unit.x * live.boxSizeM[0], unit.y * live.boxSizeM[1], unit.z * live.boxSizeM[2]});
        const float corner[4] = {live.boxCenterM[0] + turned.x, live.boxCenterM[1] + turned.y, live.boxCenterM[2] + turned.z, 1.0f};
        const float vertex[4] = {p.x, p.y, p.z, 1.0f};
        float expected[4], got[4];
        applyMat(eyeClip.m, corner, expected);
        applyMat(d.eyes[0].clipFromMesh, vertex, got);
        for (int k = 0; k < 4; ++k) EXPECT_NEAR(expected[k], got[k], 1e-4f * std::max(1.0f, std::fabs(expected[k]))) << "clip " << k;
    }
}

// The draw's matrix is bit for bit the one the layer drew with before live reload: no box
// model multiplied in (LiveMaskBox.h).
void expectDrawExactlyUnchanged(const srxr_test::FakeRendererDraw& d, const XrView& view, const srxr::MaskSettings& start)
{
    const srxr::mask::Mat4 expected = srxr::mask::clipFromMesh(toFov(view.fov), toPose(view.pose), srxr::detection::identityPose(), start.nearM, start.farM);
    for (int k = 0; k < 16; ++k) EXPECT_EQ(expected.m[k], d.eyes[0].clipFromMesh[k]) << "element " << k;
}

// A log line written by pollMaskSettings: present `expected` times, or fewer with dropped lines counted.
void expectPollLines(size_t count, size_t expected, uint64_t droppedLines, const char* what)
{
    EXPECT_LE(count, expected) << what;
    if (count < expected) EXPECT_GT(droppedLines, 0u) << what << " missing from the log, and no dropped line counted";
}
}  // namespace

class FrameHookMaskLive : public FrameHookMask
{
protected:
    srxr::MaskSettings startSettings() const
    {
        srxr::MaskSettings s = srxr::defaultMaskSettings();
        s.mode = srxr::LayerMode::Mask;
        return s;
    }

    srxr::FrameHookSettings liveSettings(const srxr::MaskSettings& start)
    {
        srxr::FrameHookSettings settings = maskSettings(srxr::LayerMode::Mask);
        settings.loadMaskSettings = [start]() {
            srxr::MaskSettingsLoad load;
            load.settings = start;
            return load;
        };
        std::shared_ptr<srxr_test::FakeMaskFile> file = m_file;
        settings.maskSettingsFile = [file]() { return srxr_test::fakeMaskSettingsFile(file); };
        settings.maskWatcherThread = false;
        settings.maskReloadLogIntervalNs = 0;
        return settings;
    }

    // Instance, session and two frames (the second masked).
    std::unique_ptr<srxr::FrameHookLayer> liveGame(MaskGame& g, const srxr::MaskSettings& start, srxr::FrameHookSettings* custom = nullptr)
    {
        auto layer = makeActiveLayer(custom != nullptr ? *custom : liveSettings(start));
        startInstance(g);
        if (HasFatalFailure()) return layer;
        startSession(g);
        if (HasFatalFailure()) return layer;
        EXPECT_EQ(0, g.frames(2));
        expectMaskedFrameWentDown(g);
        EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
        return layer;
    }

    // Writes the file, lets the log writer go idle, runs one check.
    void reload(srxr::FrameHookLayer& layer, const std::string& text)
    {
        m_file->write(text, ++m_stamp);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        layer.pollMaskSettings();
    }

    const srxr_test::FakeRendererDraw& lastDraw(int eye) const
    {
        const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
        const int index = r.drawCalls - 2 + eye;
        // The fake records the first kMaxRecordedDraws draws; past that, the last recorded one fails the test.
        if (index < 0 || index >= static_cast<int>(srxr_test::kMaxRecordedDraws)) {
            ADD_FAILURE() << "draw " << index << " not recorded by the fake renderer";
            return r.draws[0];
        }
        return r.draws[index];
    }

    void expectStatusBox(const srxr::FrameHookLayer::MaskStatus& st, const srxr::MaskSettings& b)
    {
        for (int i = 0; i < 3; ++i) {
            EXPECT_FLOAT_EQ(b.boxCenterM[i], st.boxCenterM[i]) << "centre " << i;
            EXPECT_FLOAT_EQ(b.boxSizeM[i], st.boxSizeM[i]) << "size " << i;
            EXPECT_FLOAT_EQ(b.boxRotationDeg[i], st.boxRotationDeg[i]) << "rotation " << i;
        }
    }

    std::shared_ptr<srxr_test::FakeMaskFile> m_file = std::make_shared<srxr_test::FakeMaskFile>();
    int64_t m_stamp = 100;
};

namespace
{
const float kLiveC[3] = {0.1f, -0.3f, -0.6f};
const float kLiveS[3] = {0.8f, 0.5f, 0.3f};
const float kLiveR[3] = {30.0f, 15.0f, -10.0f};
}  // namespace

TEST_F(FrameHookMaskLive, UT15_ReloadPutsStartBoxCornersOnTheLiveBoxCorners)
{
    const srxr::MaskSettings start = startSettings();
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    srxr::FrameHookLayer::MaskStatus st = layer->maskStatus();
    EXPECT_EQ(1u, st.boxPublishes);  // the start box
    EXPECT_EQ(0u, st.boxReloads);
    expectStatusBox(st, start);

    const srxr::MaskSettings live = liveBox(kLiveC, kLiveS, kLiveR, start);
    reload(*layer, "mode = mask\n" + boxText(live));
    EXPECT_EQ(0, g.frame());
    expectMaskedFrameWentDown(g);
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    ASSERT_EQ(4, r.drawCalls);
    for (int e = 0; e < 2; ++e) {
        SCOPED_TRACE(testing::Message() << "eye " << e);
        expectDrawMapsStartBoxToLiveBox(r, lastDraw(e), g.views[e], start, live);
    }
    st = layer->maskStatus();
    expectStatusBox(st, live);
    EXPECT_EQ(2u, st.boxPublishes);
    EXPECT_EQ(1u, st.boxReloads);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, st.state);
    // No new GPU resource: the mesh and swapchains were set up once.
    EXPECT_EQ(1, r.startCalls);
    EXPECT_EQ(2, r.addSwapchainCalls);
    // Later frames keep the live box.
    EXPECT_EQ(0, g.frames(2));
    expectDrawMapsStartBoxToLiveBox(r, lastDraw(1), g.views[1], start, live);
    endGame(g);
    const std::vector<std::string> lines = srxr_test::readLines(goodLog());
    expectPollLines(srxr_test::linesContaining(lines, "Mask box now").size(), 1, layer->log().droppedLines(), "Mask box now");
}

TEST_F(FrameHookMaskLive, UT15_UnchangedBoxDrawsExactlyTheMatricesOfBefore)
{
    const srxr::MaskSettings start = startSettings();
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    for (int e = 0; e < 2; ++e) expectDrawExactlyUnchanged(lastDraw(e), g.views[e], start);

    // The start box restated in other words (new stamp): nothing to publish, same matrices.
    reload(*layer, "# restated\nmode = mask\nbox_center_m = 0, -0.35, -0.50\nbox_size_m = 0.60, 0.35, 0.40\nbox_rotation_deg = 0, 0, 0\n");
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) expectDrawExactlyUnchanged(lastDraw(e), g.views[e], start);
    EXPECT_EQ(1u, layer->maskStatus().boxPublishes);
    EXPECT_EQ(0u, layer->maskStatus().boxReloads);

    // Changed, then back to the start box: exactly the matrices of before again.
    reload(*layer, boxText(liveBox(kLiveC, kLiveS, kLiveR, start)));
    EXPECT_EQ(0, g.frame());
    reload(*layer, boxText(start));
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) {
        SCOPED_TRACE(e);
        expectDrawExactlyUnchanged(lastDraw(e), g.views[e], start);
    }
    expectStatusBox(layer->maskStatus(), start);
    EXPECT_EQ(2u, layer->maskStatus().boxReloads);
    endGame(g);
}

TEST_F(FrameHookMaskLive, UT15_NoReloadWhileTheFileStampIsUnchanged)
{
    const srxr::MaskSettings start = startSettings();
    m_file->write(boxText(start), 1);
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    layer->pollMaskSettings();
    const int reads = m_file->reads();
    const int stats = m_file->stats();
    EXPECT_GE(stats, 1);
    // New text, same stamp (time and size): checked, not read, not applied.
    srxr::MaskSettings same = start;
    same.boxSizeM[0] = 0.7f;
    {
        std::string text = boxText(same);
        std::lock_guard<std::mutex> lock(m_file->mutex);
        m_file->text = text;  // the stamp stays as it was
    }
    for (int i = 0; i < 3; ++i) layer->pollMaskSettings();
    EXPECT_EQ(stats + 3, m_file->stats());
    EXPECT_EQ(reads, m_file->reads());
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) expectDrawExactlyUnchanged(lastDraw(e), g.views[e], start);
    EXPECT_EQ(0u, layer->maskStatus().boxReloads);
    endGame(g);
}

TEST_F(FrameHookMaskLive, UT15_BadFileKeepsTheBoxAndLogsLineAndField)
{
    const srxr::MaskSettings start = startSettings();
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    const srxr::MaskSettings live = liveBox(kLiveC, kLiveS, kLiveR, start);
    reload(*layer, boxText(live));
    EXPECT_EQ(0, g.frame());

    reload(*layer, "mode = mask\nbox_size_m = 0.5, banana, 0.5\n");
    EXPECT_EQ(0, g.frames(2));
    expectMaskedFrameWentDown(g);
    for (int e = 0; e < 2; ++e) expectDrawMapsStartBoxToLiveBox(srxr_test::fakeRenderer(), lastDraw(e), g.views[e], start, live);
    const srxr::FrameHookLayer::MaskStatus st = layer->maskStatus();
    expectStatusBox(st, live);
    EXPECT_EQ(1u, st.boxReloads);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, st.state);
    endGame(g);
    const std::vector<std::string> lines = srxr_test::readLines(goodLog());
    size_t named = 0;
    for (const std::string& l : lines) named += (l.find("line 2") != std::string::npos && l.find("box_size_m") != std::string::npos) ? 1 : 0;
    expectPollLines(named, 1, layer->log().droppedLines(), "bad file line naming line 2 and box_size_m");
}

TEST_F(FrameHookMaskLive, UT15_BoxSizeAbove5mIsRefused)
{
    const srxr::MaskSettings start = startSettings();
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    reload(*layer, "box_size_m = 6, 0.35, 0.4\n");
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) expectDrawExactlyUnchanged(lastDraw(e), g.views[e], start);
    expectStatusBox(layer->maskStatus(), start);
    EXPECT_EQ(0u, layer->maskStatus().boxReloads);
    // 5 m exactly is allowed.
    const float c[3] = {0.0f, -0.35f, -0.5f}, s[3] = {5.0f, 0.35f, 0.4f}, r[3] = {0, 0, 0};
    const srxr::MaskSettings five = liveBox(c, s, r, start);
    reload(*layer, boxText(five));
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) expectDrawMapsStartBoxToLiveBox(srxr_test::fakeRenderer(), lastDraw(e), g.views[e], start, five);
    endGame(g);
    const std::vector<std::string> lines = srxr_test::readLines(goodLog());
    size_t named = 0;
    for (const std::string& l : lines) named += (l.find("line 1") != std::string::npos && l.find("box_size_m") != std::string::npos) ? 1 : 0;
    expectPollLines(named, 1, layer->log().droppedLines(), "oversized box_size_m named");
}

TEST_F(FrameHookMaskLive, UT15_RestartKeyChangeIsLoggedOnceAndIgnored)
{
    const srxr::MaskSettings start = startSettings();
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    const srxr::MaskSettings live = liveBox(kLiveC, kLiveS, kLiveR, start);
    reload(*layer, "mode = off\nnear_m = 0.2\nforce_alpha_one = false\nlive_reload_ms = 50\n" + boxText(live));
    EXPECT_EQ(0, g.frames(2));
    // Still mode mask with the start near/far (the corner check projects with them), the box applied.
    expectMaskedFrameWentDown(g);
    const srxr::FrameHookLayer::MaskStatus st = layer->maskStatus();
    EXPECT_EQ(srxr::LayerMode::Mask, st.mode);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, st.state);
    for (int e = 0; e < 2; ++e) expectDrawMapsStartBoxToLiveBox(srxr_test::fakeRenderer(), lastDraw(e), g.views[e], start, live);
    EXPECT_TRUE(srxr_test::fakeRenderer().startDesc.forceAlphaOne);
    EXPECT_EQ(1, srxr_test::fakeRenderer().startCalls);
    // The same restart keys with another box: applied, not reported again.
    srxr::MaskSettings live2 = live;
    live2.boxSizeM[0] = 0.5f;
    reload(*layer, "mode = off\nnear_m = 0.2\nforce_alpha_one = false\nlive_reload_ms = 50\n" + boxText(live2));
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) expectDrawMapsStartBoxToLiveBox(srxr_test::fakeRenderer(), lastDraw(e), g.views[e], start, live2);
    endGame(g);
    const std::vector<std::string> lines = srxr_test::readLines(goodLog());
    std::vector<std::string> restart = srxr_test::linesContaining(lines, "restart");
    // The "Live box on" setup line also mentions a restart; count the lines naming near_m.
    restart = srxr_test::linesContaining(restart, "near_m");
    expectPollLines(restart.size(), 1, layer->log().droppedLines(), "restart-only keys line");
    for (const std::string& l : restart) {
        EXPECT_NE(std::string::npos, l.find("mode")) << l;
        EXPECT_NE(std::string::npos, l.find("force_alpha_one")) << l;
        EXPECT_NE(std::string::npos, l.find("live_reload_ms")) << l;
    }
}

TEST_F(FrameHookMaskLive, UT15_EnvironmentStillWinsAfterReload)
{
    srxr::MaskSettings start = startSettings();
    m_file->env = {{"SRXR_MASK_BOX_SIZE_M", "0.3, 0.2, 0.25"}};
    start.boxSizeM[0] = 0.3f;  // what the instance's own load got with the variable set
    start.boxSizeM[1] = 0.2f;
    start.boxSizeM[2] = 0.25f;
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    const float c[3] = {0.0f, -0.35f, -0.5f}, fileSize[3] = {0.9f, 0.6f, 0.5f}, r[3] = {0.0f, 25.0f, 0.0f};
    reload(*layer, boxText(liveBox(c, fileSize, r, start)));
    EXPECT_EQ(0, g.frame());
    const float envSize[3] = {0.3f, 0.2f, 0.25f};
    const srxr::MaskSettings expected = liveBox(c, envSize, r, start);
    for (int e = 0; e < 2; ++e) expectDrawMapsStartBoxToLiveBox(srxr_test::fakeRenderer(), lastDraw(e), g.views[e], start, expected);
    expectStatusBox(layer->maskStatus(), expected);
    endGame(g);
}

TEST_F(FrameHookMaskLive, UT15_DeletedOrEmptyFileKeepsTheBox)
{
    const srxr::MaskSettings start = startSettings();
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    const srxr::MaskSettings live = liveBox(kLiveC, kLiveS, kLiveR, start);
    reload(*layer, boxText(live));
    EXPECT_EQ(0, g.frame());
    m_file->remove();
    layer->pollMaskSettings();
    layer->pollMaskSettings();
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) expectDrawMapsStartBoxToLiveBox(srxr_test::fakeRenderer(), lastDraw(e), g.views[e], start, live);
    reload(*layer, "");
    layer->pollMaskSettings();
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) expectDrawMapsStartBoxToLiveBox(srxr_test::fakeRenderer(), lastDraw(e), g.views[e], start, live);
    expectStatusBox(layer->maskStatus(), live);
    EXPECT_EQ(1u, layer->maskStatus().boxReloads);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
    endGame(g);
}

TEST_F(FrameHookMaskLive, UT15_BothEyesOfAFrameUseTheSameBox)
{
    const srxr::MaskSettings start = startSettings();
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    const srxr::MaskSettings live = liveBox(kLiveC, kLiveS, kLiveR, start);
    const std::string text = boxText(live);
    srxr::FrameHookLayer* raw = layer.get();
    // A new box lands between eye 0's and eye 1's release, as the watcher thread could.
    g.afterRelease = [&](int eye) {
        if (eye == 0) {
            m_file->write(text, ++m_stamp);
            raw->pollMaskSettings();
        }
    };
    EXPECT_EQ(0, g.frame());
    g.afterRelease = nullptr;
    EXPECT_EQ(1u, layer->maskStatus().boxReloads);
    for (int e = 0; e < 2; ++e) {
        SCOPED_TRACE(testing::Message() << "eye " << e << ", frame of the change");
        expectDrawExactlyUnchanged(lastDraw(e), g.views[e], start);
    }
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) {
        SCOPED_TRACE(testing::Message() << "eye " << e << ", next frame");
        expectDrawMapsStartBoxToLiveBox(srxr_test::fakeRenderer(), lastDraw(e), g.views[e], start, live);
    }
    endGame(g);
}

TEST_F(FrameHookMaskLive, UT15_NoWatcherWithLiveReloadOffOutsideMaskOrWithoutAFile)
{
    {
        SCOPED_TRACE("live_reload_ms 0");
        srxr::MaskSettings start = startSettings();
        start.liveReloadMs = 0;
        m_file->write(boxText(liveBox(kLiveC, kLiveS, kLiveR, start)), 1);
        MaskGame g;
        auto layer = liveGame(g, start);
        ASSERT_FALSE(HasFatalFailure());
        layer->pollMaskSettings();
        EXPECT_EQ(0, m_file->stats());
        EXPECT_EQ(0, g.frame());
        for (int e = 0; e < 2; ++e) expectDrawExactlyUnchanged(lastDraw(e), g.views[e], start);
        EXPECT_EQ(1u, layer->maskStatus().boxPublishes);
        endGame(g);
        srxr::setActiveLayerForTesting(nullptr);
    }
    {
        SCOPED_TRACE("mode passthrough");
        srxr_test::resetFakeNext();
        srxr_test::resetFakeRenderer();
        srxr::MaskSettings start = srxr::defaultMaskSettings();
        srxr::FrameHookSettings settings = liveSettings(start);
        settings.logFile = goodLog("passthrough.log");
        auto layer = makeActiveLayer(settings);
        MaskGame g;
        ASSERT_NO_FATAL_FAILURE(startInstance(g));
        ASSERT_NO_FATAL_FAILURE(startSession(g));
        layer->pollMaskSettings();
        EXPECT_EQ(0, m_file->stats());
        EXPECT_EQ(0u, layer->maskStatus().boxPublishes);
        EXPECT_EQ(0, g.frames(2));
        expectGamesFrameWentDown(g);
        endGame(g);
        srxr::setActiveLayerForTesting(nullptr);
    }
    {
        SCOPED_TRACE("no maskSettingsFile");
        srxr_test::resetFakeNext();
        srxr_test::resetFakeRenderer();
        srxr::FrameHookSettings settings = liveSettings(startSettings());
        settings.maskSettingsFile = nullptr;
        settings.logFile = goodLog("nofile.log");
        MaskGame g;
        auto layer = liveGame(g, startSettings(), &settings);
        ASSERT_FALSE(HasFatalFailure());
        layer->pollMaskSettings();
        EXPECT_EQ(0, g.frame());
        for (int e = 0; e < 2; ++e) expectDrawExactlyUnchanged(lastDraw(e), g.views[e], startSettings());
        endGame(g);
    }
}

TEST_F(FrameHookMaskLive, UT15_DestroyedInstanceStopsTheWatcher)
{
    const srxr::MaskSettings start = startSettings();
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    layer->pollMaskSettings();
    EXPECT_GE(m_file->stats(), 1);
    endGame(g);
    const int stats = m_file->stats();
    m_file->write(boxText(liveBox(kLiveC, kLiveS, kLiveR, start)), 5);
    layer->pollMaskSettings();
    EXPECT_EQ(stats, m_file->stats());
}

TEST_F(FrameHookMaskLive, UT15_LiveBoxFramesDontAllocateAfterWarmUp)
{
    const srxr::MaskSettings start = startSettings();
    MaskGame g;
    auto layer = liveGame(g, start);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(0, g.frames(2));
    uint64_t allocations = 0;
    int failures = 0;
    srxr::MaskSettings live = liveBox(kLiveC, kLiveS, kLiveR, start);
    for (int i = 0; i < 10; ++i) {
        live.boxSizeM[0] = 0.5f + 0.02f * static_cast<float>(i);
        live.boxRotationDeg[1] = static_cast<float>(i);
        m_file->write(boxText(live), ++m_stamp);
        layer->pollMaskSettings();  // the watcher's side: allocates, not counted
        srxr_test::startCountingAllocations();
        failures += g.frames(2);
        allocations += srxr_test::stopCountingAllocations();
    }
    EXPECT_EQ(0, failures);
    EXPECT_EQ(0u, allocations);
    EXPECT_EQ(10u, layer->maskStatus().boxReloads);
    expectStatusBox(layer->maskStatus(), live);
    endGame(g);
}

TEST_F(FrameHookMaskLive, UT15_BoxLogLinesAreRateLimitedWithTheSettledValueLast)
{
    const srxr::MaskSettings start = startSettings();
    srxr::FrameHookSettings settings = liveSettings(start);
    settings.maskReloadLogIntervalNs = 1000 * kMs;  // the layer's clock is the test's fake clock
    MaskGame g;
    auto layer = liveGame(g, start, &settings);
    ASSERT_FALSE(HasFatalFailure());
    srxr::MaskSettings live = start;
    for (int i = 1; i <= 3; ++i) {
        live.boxSizeM[0] = 0.7f + 0.01f * static_cast<float>(i);  // 0.710, 0.720, 0.730
        reload(*layer, boxText(live));
        srxr_test::advanceFakeClock(10 * kMs);
    }
    srxr_test::advanceFakeClock(2000 * kMs);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    layer->pollMaskSettings();  // steady: the settled value is logged
    EXPECT_EQ(3u, layer->maskStatus().boxReloads);
    endGame(g);
    const std::vector<std::string> boxLines = srxr_test::linesContaining(srxr_test::readLines(goodLog()), "Mask box now");
    expectPollLines(boxLines.size(), 2, layer->log().droppedLines(), "Mask box now: the first change and the settled value");
    if (boxLines.size() == 2) EXPECT_NE(std::string::npos, boxLines.back().find("0.730")) << boxLines.back();
}

TEST_F(FrameHookMaskLive, UT15_WatcherThreadPicksUpTheFileWhileFramesRun)
{
    srxr::MaskSettings start = startSettings();
    start.liveReloadMs = 1;
    srxr::FrameHookSettings settings = liveSettings(start);
    settings.maskWatcherThread = true;
    MaskGame g;
    auto layer = liveGame(g, start, &settings);
    ASSERT_FALSE(HasFatalFailure());
    const srxr::MaskSettings live = liveBox(kLiveC, kLiveS, kLiveR, start);
    m_file->write(boxText(live), 7);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (layer->maskStatus().boxReloads == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_EQ(1u, layer->maskStatus().boxReloads);
    EXPECT_EQ(0, g.frame());
    for (int e = 0; e < 2; ++e) expectDrawMapsStartBoxToLiveBox(srxr_test::fakeRenderer(), lastDraw(e), g.views[e], start, live);
    endGame(g);  // joins the thread
    const int stats = m_file->stats();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(stats, m_file->stats()) << "no checks after the instance is destroyed";
}

// --- UT-15, masks from rig.json (M4, 4f23aaf) ---------------------------------------------------
// Through the real hooks with the fake runtime and renderer and a fake rig.json
// (FrameHookTestSupport.hpp FakeRigFile) in FrameHookSettings::rigMaskSource, no watcher
// thread (maskWatcherThread false) and FrameHookLayer::pollRigMasks for one check. From
// FrameHookLayer.h ("Masks from rig.json", MaskStatus), FrameHookSettings.h, RigMasks.h,
// LayerMasks.h, MaskRenderer.h (updateMesh, capacities) and src/varjo/README.md (M4):
// with rig.json the renderer starts with the rig's mesh and the cap as capacities; a
// change applied by the watcher reaches the renderer as one updateMesh before the first
// draw of the next frame, with no allocation on that frame, and both eyes of a frame use
// the same mesh; every mask off gives an empty update and unmasked frames with reason
// no_masks (masking stays on and comes back with a mask); a refused, deleted or empty file
// changes nothing; a failed updateMesh falls back to pass-through for the session; a source
// that isn't available gives the M3 test box; test-mask.cfg's box keys are ignored (one
// log line); live_reload_ms 0 means no rig watcher.

namespace
{
// A rig.json: the test box (width and switch), the rim on the active wheel (switch), the
// rig's soft edge.
std::string rigJson(double boxWidth, bool boxOn, bool rimOn, double softM = 0.02, int steps = 4)
{
    char text[2048];
    std::snprintf(text, sizeof(text),
        "{\n  \"version\": 1,\n  \"active_rig\": \"rig_a\",\n  \"rigs\": [\n    {\n      \"id\": \"rig_a\",\n"
        "      \"active_wheel\": \"wheel_1\",\n      \"active_button_box\": null,\n"
        "      \"edges\": { \"soft_m\": %.3f, \"steps\": %d },\n      \"real_world\": 1.0,\n"
        "      \"masks\": [\n        { \"id\": \"test_box\", \"enabled\": %s, \"shape\": \"box\", \"position_m\": [0.0, -0.35, -0.5],\n"
        "          \"rotation_deg\": [0.0, 0.0, 0.0], \"size_m\": [%.3f, 0.35, 0.4], \"margin_m\": 0.0 }\n      ],\n"
        "      \"wheels\": [\n        { \"id\": \"wheel_1\", \"masks\": [\n"
        "          { \"id\": \"rim\", \"enabled\": %s, \"shape\": \"torus\", \"position_m\": [0.0, -0.3, -0.45],\n"
        "            \"rotation_deg\": [0.0, 70.0, 0.0], \"major_radius_m\": 0.15, \"minor_radius_m\": 0.02,\n"
        "            \"major_segments\": 8, \"minor_segments\": 4, \"margin_m\": 0.01, \"soft_m\": 0.0 } ] }\n      ]\n    }\n  ]\n}\n",
        softM, steps, boxOn ? "true" : "false", boxWidth, rimOn ? "true" : "false");
    return text;
}

constexpr uint32_t kDefaultRigVertices = 5 * 8;    // rigJson's test box at the default soft edge: core and 4 soft rings
constexpr uint32_t kDefaultRigIndices = 5 * 36;
// The built-in default (config/rig.json): the test box hard-edged (soft_m 0, 80b6a6b), the core only.
constexpr uint32_t kBuiltInRigVertices = 8;
constexpr uint32_t kBuiltInRigIndices = 36;
}  // namespace

class FrameHookMaskRig : public FrameHookMask
{
protected:
    srxr::FrameHookSettings rigSettings(uint32_t liveReloadMs = 250)
    {
        srxr::FrameHookSettings settings = maskSettings(srxr::LayerMode::Mask);
        settings.loadMaskSettings = [liveReloadMs]() {
            srxr::MaskSettingsLoad load = maskLoad(srxr::LayerMode::Mask);
            load.settings.liveReloadMs = liveReloadMs;
            return load;
        };
        std::shared_ptr<srxr_test::FakeRigFile> file = m_rig;
        settings.rigMaskSource = [file]() { return srxr_test::fakeRigMaskSource(file); };
        settings.maskWatcherThread = false;
        settings.maskReloadLogIntervalNs = 0;
        return settings;
    }

    // Instance, session and two frames (the second masked).
    std::unique_ptr<srxr::FrameHookLayer> rigGame(MaskGame& g, const srxr::FrameHookSettings& settings)
    {
        auto layer = makeActiveLayer(settings);
        startInstance(g);
        if (HasFatalFailure()) return layer;
        startSession(g);
        if (HasFatalFailure()) return layer;
        EXPECT_EQ(0, g.frames(2));
        expectMaskedFrameWentDown(g);
        EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
        return layer;
    }

    void change(srxr::FrameHookLayer& layer, const std::string& text)
    {
        m_rig->write(text, ++m_stamp);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        layer.pollRigMasks();
    }

    std::shared_ptr<srxr_test::FakeRigFile> m_rig = std::make_shared<srxr_test::FakeRigFile>();
    int64_t m_stamp = 100;
};

TEST_F(FrameHookMaskRig, UT15_BuiltInDefaultStartsTheRendererWithTheRigMeshAndTheCap)
{
    MaskGame g;
    auto layer = rigGame(g, rigSettings());  // no rig.json: the built-in default
    ASSERT_FALSE(HasFatalFailure());
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    ASSERT_EQ(1, r.startCalls);
    EXPECT_EQ(kBuiltInRigVertices, r.startDesc.vertexCount);
    EXPECT_EQ(kBuiltInRigIndices, r.startDesc.indexCount);
    EXPECT_EQ(static_cast<uint32_t>(srxr::kMaxMaskVertices), r.startDesc.vertexCapacity);
    EXPECT_EQ(static_cast<uint32_t>(srxr::kMaxMaskIndices), r.startDesc.indexCapacity);
    ASSERT_TRUE(r.startDesc.alphas != nullptr);
    // One shell, the core: real_world 1, so alpha 0 on every vertex.
    for (uint32_t v = 0; v < kBuiltInRigVertices; ++v) EXPECT_NEAR(0.0f, r.meshAlphas[v], 1e-6f) << "vertex " << v;
    EXPECT_EQ(0, r.updateMeshCalls) << "the start mesh came with startSession";
    const srxr::FrameHookLayer::MaskStatus st = layer->maskStatus();
    EXPECT_TRUE(st.rigMasks);
    EXPECT_EQ(1u, st.meshPublishes);
    EXPECT_EQ(0u, st.rigReloads);
    EXPECT_EQ(0u, st.meshUploads);
    EXPECT_EQ(kBuiltInRigVertices, st.meshVertices);
    EXPECT_EQ(kBuiltInRigIndices, st.meshIndices);
    EXPECT_EQ(0u, st.boxPublishes) << "no live box with rig.json";
    EXPECT_GE(m_rig->reads(), 1);
    endGame(g);
    const std::vector<std::string> lines = srxr_test::readLines(goodLog());
    size_t boxKeysIgnored = 0;
    for (const std::string& l : lines) {
        if (l.find("box_size_m") != std::string::npos && l.find("ignored") != std::string::npos) ++boxKeysIgnored;
    }
    EXPECT_EQ(1u, boxKeysIgnored) << "one line says test-mask.cfg's box keys are ignored";
}

TEST_F(FrameHookMaskRig, UT15_AcceptedChangeIsOneUpdateBeforeTheNextFramesFirstDrawWithoutAllocating)
{
    m_rig->write(rigJson(0.6, true, false), m_stamp);
    MaskGame g;
    auto layer = rigGame(g, rigSettings());
    ASSERT_FALSE(HasFatalFailure());
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    EXPECT_EQ(kDefaultRigVertices, r.startDesc.vertexCount);

    change(*layer, rigJson(0.7, true, true));  // box 0.7 wide with 4 rings, plus the rim (8 x 4, no rings)
    EXPECT_EQ(0, r.updateMeshCalls) << "updateMesh only on the render thread, at a draw";
    const int drawsBefore = r.drawCalls;
    srxr_test::startCountingAllocations();
    const int failures = g.frame();
    const uint64_t allocations = srxr_test::stopCountingAllocations();
    EXPECT_EQ(0, failures);
    EXPECT_EQ(0u, allocations);
    ASSERT_EQ(1, r.updateMeshCalls);
    EXPECT_EQ(drawsBefore, r.drawCallsAtLastUpdate) << "the update comes before the frame's first draw";
    EXPECT_EQ(kDefaultRigVertices + 32u, r.lastUpdate.vertexCount);
    EXPECT_EQ(kDefaultRigIndices + 192u, r.lastUpdate.indexCount);
    EXPECT_NEAR(0.35f, std::fabs(r.lastUpdatePositions[0]), 1e-5f);  // the core box is now 0.7 m wide, centred on x 0
    expectMaskedFrameWentDown(g);
    EXPECT_EQ(0, g.frames(3));
    EXPECT_EQ(1, r.updateMeshCalls);
    const srxr::FrameHookLayer::MaskStatus st = layer->maskStatus();
    EXPECT_EQ(2u, st.meshPublishes);
    EXPECT_EQ(1u, st.rigReloads);
    EXPECT_EQ(1u, st.meshUploads);
    EXPECT_EQ(kDefaultRigVertices + 32u, st.meshVertices);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, st.state);
    EXPECT_EQ(1, r.startCalls);
    endGame(g);
}

TEST_F(FrameHookMaskRig, UT15_BothEyesOfAFrameUseTheSameMesh)
{
    MaskGame g;
    auto layer = rigGame(g, rigSettings());
    ASSERT_FALSE(HasFatalFailure());
    srxr::FrameHookLayer* raw = layer.get();
    const std::string text = rigJson(0.7, true, true);
    // A new mesh lands between eye 0's and eye 1's release, as the watcher thread could.
    g.afterRelease = [&](int eye) {
        if (eye == 0) {
            m_rig->write(text, ++m_stamp);
            raw->pollRigMasks();
        }
    };
    EXPECT_EQ(0, g.frame());
    g.afterRelease = nullptr;
    EXPECT_EQ(1u, layer->maskStatus().rigReloads);
    EXPECT_EQ(0, srxr_test::fakeRenderer().updateMeshCalls) << "eye 1 drew with another mesh than eye 0";
    expectMaskedFrameWentDown(g);
    const int drawsBefore = srxr_test::fakeRenderer().drawCalls;
    EXPECT_EQ(0, g.frame());
    EXPECT_EQ(1, srxr_test::fakeRenderer().updateMeshCalls);
    EXPECT_EQ(drawsBefore, srxr_test::fakeRenderer().drawCallsAtLastUpdate);
    endGame(g);
}

TEST_F(FrameHookMaskRig, UT15_AllMasksOffLeavesFramesUnmaskedWithNoMasksThenMasksAgain)
{
    MaskGame g;
    auto layer = rigGame(g, rigSettings());
    ASSERT_FALSE(HasFatalFailure());
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    change(*layer, rigJson(0.6, false, false));
    for (int i = 0; i < 3; ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    ASSERT_EQ(1, r.updateMeshCalls);
    EXPECT_EQ(0u, r.lastUpdate.vertexCount);
    EXPECT_EQ(0u, r.lastUpdate.indexCount);
    srxr::FrameHookLayer::MaskStatus st = layer->maskStatus();
    EXPECT_NE(0u, st.unmaskedReasons & srxr::FrameHookLayer::UnmaskedReason::NoMasks);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, st.state) << "an empty mesh is not a fallback";
    EXPECT_STREQ("", st.cause);
    EXPECT_EQ(0u, st.meshVertices);
    EXPECT_STREQ("no_masks", srxr::FrameHookLayer::unmaskedReasonName(srxr::FrameHookLayer::UnmaskedReason::NoMasks));

    // A mask back on: masked again from the next frame.
    change(*layer, rigJson(0.6, true, false));
    EXPECT_EQ(0, g.frame());
    EXPECT_EQ(2, r.updateMeshCalls);
    EXPECT_EQ(kDefaultRigVertices, r.lastUpdate.vertexCount);
    expectMaskedFrameWentDown(g);
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::On, layer->maskStatus().state);
    endGame(g);
}

TEST_F(FrameHookMaskRig, UT15_BrokenFileChangesNothingAndIsLoggedOnceNamingTheField)
{
    m_rig->write(rigJson(0.6, true, false), m_stamp);
    MaskGame g;
    auto layer = rigGame(g, rigSettings());
    ASSERT_FALSE(HasFatalFailure());
    change(*layer, rigJson(0.0, true, false));
    EXPECT_EQ(0, g.frame());
    change(*layer, rigJson(0.0, true, false) + "\n");  // saved again with the same mistake
    EXPECT_EQ(0, g.frames(2));
    expectMaskedFrameWentDown(g);
    EXPECT_EQ(0, srxr_test::fakeRenderer().updateMeshCalls);
    const srxr::FrameHookLayer::MaskStatus st = layer->maskStatus();
    EXPECT_EQ(1u, st.meshPublishes);
    EXPECT_EQ(0u, st.rigReloads);
    EXPECT_EQ(kDefaultRigVertices, st.meshVertices);
    const uint64_t dropped = layer->log().droppedLines();
    endGame(g);
    size_t refusals = 0;
    for (const std::string& l : srxr_test::readLines(goodLog())) {
        if (l.find("not applied") != std::string::npos && l.find("/rigs/0/masks/0/size_m/0") != std::string::npos) ++refusals;
    }
    expectPollLines(refusals, 1, dropped, "the refusal naming /rigs/0/masks/0/size_m/0");
}

TEST_F(FrameHookMaskRig, UT15_DeletedOrEmptyFileKeepsTheMasks)
{
    m_rig->write(rigJson(0.7, true, true), m_stamp);
    MaskGame g;
    auto layer = rigGame(g, rigSettings());
    ASSERT_FALSE(HasFatalFailure());
    m_rig->remove();
    layer->pollRigMasks();
    EXPECT_EQ(0, g.frame());
    change(*layer, "");
    EXPECT_EQ(0, g.frame());
    expectMaskedFrameWentDown(g);
    EXPECT_EQ(0, srxr_test::fakeRenderer().updateMeshCalls);
    EXPECT_EQ(kDefaultRigVertices + 32u, layer->maskStatus().meshVertices);
    EXPECT_EQ(1u, layer->maskStatus().meshPublishes);
    endGame(g);
}

TEST_F(FrameHookMaskRig, UT15_UpdateMeshFailureFallsBackToPassThroughForTheSession)
{
    MaskGame g;
    auto layer = rigGame(g, rigSettings());
    ASSERT_FALSE(HasFatalFailure());
    srxr_test::fakeRenderer().updateMeshResult = false;
    change(*layer, rigJson(0.7, true, true));
    const int draws = srxr_test::fakeRenderer().drawCalls;
    EXPECT_EQ(0, g.frame());
    expectGamesFrameWentDown(g);
    EXPECT_EQ(1, srxr_test::fakeRenderer().updateMeshCalls);
    srxr::FrameHookLayer::MaskStatus st = layer->maskStatus();
    EXPECT_EQ(srxr::FrameHookLayer::MaskState::FellBack, st.state);
    EXPECT_NE(std::string::npos, std::string(st.cause).find("updateMesh")) << st.cause;
    // The rest of the session passes through, with no more draws or updates.
    change(*layer, rigJson(0.65, true, false));
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(0, g.frame());
        expectGamesFrameWentDown(g);
    }
    EXPECT_EQ(draws, srxr_test::fakeRenderer().drawCalls);
    EXPECT_EQ(1, srxr_test::fakeRenderer().updateMeshCalls);
    endGame(g);
}

TEST_F(FrameHookMaskRig, UT15_UnavailableSourceUsesTheM3TestBoxWithOneLine)
{
    srxr::FrameHookSettings settings = rigSettings();
    settings.rigMaskSource = []() {
        srxr::RigMaskSource s;
        s.available = false;
        s.why = "UT-15 no LOCALAPPDATA";
        return s;
    };
    MaskGame g;
    auto layer = rigGame(g, settings);
    ASSERT_FALSE(HasFatalFailure());
    const srxr_test::FakeRenderer& r = srxr_test::fakeRenderer();
    EXPECT_EQ(8u, r.startDesc.vertexCount);
    EXPECT_EQ(36u, r.startDesc.indexCount);
    const srxr::FrameHookLayer::MaskStatus st = layer->maskStatus();
    EXPECT_FALSE(st.rigMasks);
    EXPECT_EQ(1u, st.boxPublishes) << "the M3 start box";
    layer->pollRigMasks();  // no rig watcher: nothing happens
    EXPECT_EQ(0, g.frame());
    expectMaskedFrameWentDown(g);
    endGame(g);
    size_t why = 0;
    for (const std::string& l : srxr_test::readLines(goodLog())) why += l.find("UT-15 no LOCALAPPDATA") != std::string::npos ? 1 : 0;
    EXPECT_EQ(1u, why);
}

TEST_F(FrameHookMaskRig, UT15_LiveReloadOffMeansNoRigWatcher)
{
    m_rig->write(rigJson(0.6, true, false), m_stamp);
    MaskGame g;
    auto layer = rigGame(g, rigSettings(0));
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(layer->maskStatus().rigMasks);
    const int stats = m_rig->stats(), reads = m_rig->reads();
    change(*layer, rigJson(0.7, true, true));
    layer->pollRigMasks();
    EXPECT_EQ(stats, m_rig->stats());
    EXPECT_EQ(reads, m_rig->reads());
    EXPECT_EQ(0, g.frames(2));
    EXPECT_EQ(0, srxr_test::fakeRenderer().updateMeshCalls);
    EXPECT_EQ(0u, layer->maskStatus().rigReloads);
    endGame(g);
}
