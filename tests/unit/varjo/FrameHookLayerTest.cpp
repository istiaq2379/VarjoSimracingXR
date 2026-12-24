// FrameHookLayer, the OpenXR API layer skeleton (IF-01): LayerDispatch and FrameHook
// in one class for now.
//   UT-24 LayerDispatch: negotiate with a mock loader, an unhooked call reaches the
//         next layer unchanged, and after the layer's own setup fails (no log, no
//         xrDestroyInstance downstream, an exception) every call passes straight
//         through. The missing-extension part isn't covered yet.
//   UT-15 FrameHook, partly: the frame passes through unchanged while hooked and
//         while stepped aside. No off state or renderer exists yet.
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

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <optional>

#include "FakeNextLayer.hpp"
#include "FrameHookLayer.h"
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

TEST_F(FrameHook, UT15_RendererErrorFallsBackToPassThrough)
{
    GTEST_SKIP() << "Not covered yet: 20f5036 has no MaskRenderer and no off, pass-through or masking "
                    "state to switch, so neither 'disable the layer' nor 'inject a renderer error' exists.";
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

// --- UT-15, the launcher's recenter requests -------------------------------------------
// From FrameHookLayer.h ("Recenter") and FrameHookSettings.h: the layer counts and logs
// requests for the instance it times, and a failure there costs only recenter. The
// watcher itself is tested in RecenterWatcherTest.cpp.

namespace
{
// A recenter.request whose stamp the test sets; the watcher thread may read it.
struct FakeRequestFile {
    std::shared_ptr<std::atomic<int64_t>> modified = std::make_shared<std::atomic<int64_t>>(0);  // 0: no file

    srxr::RecenterFile file() const
    {
        srxr::RecenterFile out;
        out.pathForLog = "fake recenter.request";
        out.stamp = [m = modified]() -> std::optional<srxr::FileStamp> {
            const int64_t value = m->load();
            return value == 0 ? std::nullopt : std::optional<srxr::FileStamp>(srxr::FileStamp{value, 45});
        };
        return out;
    }
};
}  // namespace

class FrameHookRecenter : public FrameHookLayerFixture
{
protected:
    srxr::FrameHookSettings recenterSettings(uint32_t pollMs, bool thread)
    {
        srxr::FrameHookSettings settings = settingsWithLog(goodLog());
        settings.recenterFile = [file = m_file]() { return file.file(); };
        settings.recenterPollMs = pollMs;
        settings.recenterThread = thread;
        return settings;
    }
    XrInstance createInstance(XrNegotiateApiLayerRequest& request)
    {
        const XrInstanceCreateInfo game = gameCreateInfo();
        LoaderChain chain;
        XrInstance instance = XR_NULL_HANDLE;
        EXPECT_EQ(XR_SUCCESS, request.createApiLayerInstance(&game, &chain.createInfo, &instance));
        return instance;
    }
    static void destroyInstance(const XrNegotiateApiLayerRequest& request, XrInstance instance)
    {
        const auto destroy = reinterpret_cast<PFN_xrDestroyInstance>(lookup(request, instance, "xrDestroyInstance"));
        ASSERT_TRUE(destroy != nullptr);
        EXPECT_EQ(XR_SUCCESS, destroy(instance));
    }

    FakeRequestFile m_file;
};

TEST_F(FrameHookRecenter, UT15_RequestsAreCountedAndLoggedForTheTimedInstanceOnly)
{
    m_file.modified->store(10);  // there before the game: no request
    auto layer = makeActiveLayer(recenterSettings(250, false));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    layer->pollRecenter();  // no instance yet: nothing happens
    const XrInstance a = createInstance(request);
    layer->pollRecenter();
    EXPECT_EQ(0u, layer->recenterRequests());

    m_file.modified->store(11);
    layer->pollRecenter();
    layer->pollRecenter();
    EXPECT_EQ(1u, layer->recenterRequests());

    // A second instance neither restarts nor stops the first one's watcher.
    const XrInstance b = createInstance(request);
    m_file.modified->store(12);
    layer->pollRecenter();
    EXPECT_EQ(2u, layer->recenterRequests());
    destroyInstance(request, b);
    m_file.modified->store(13);
    layer->pollRecenter();
    EXPECT_EQ(3u, layer->recenterRequests());

    destroyInstance(request, a);
    m_file.modified->store(14);
    layer->pollRecenter();
    EXPECT_EQ(3u, layer->recenterRequests());

    const std::vector<std::string> lines = srxr_test::readLines(goodLog());
    EXPECT_EQ(1u, srxr_test::linesContaining(lines, "Recenter requests on").size());
    EXPECT_EQ(3u, srxr_test::linesContaining(lines, "Recenter request ").size() + layer->log().droppedLines());
}

TEST_F(FrameHookRecenter, UT15_ThreadCountsAndStopsWithTheInstance)
{
    auto layer = makeActiveLayer(recenterSettings(1, true));
    XrNegotiateApiLayerRequest request = emptyRequest();
    ASSERT_EQ(XR_SUCCESS, negotiate(&request));
    const XrInstance instance = createInstance(request);
    m_file.modified->store(10);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (layer->recenterRequests() == 0 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(1u, layer->recenterRequests());
    destroyInstance(request, instance);
    m_file.modified->store(11);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    EXPECT_EQ(1u, layer->recenterRequests());

    // A new instance watches again, and the layer can go while its thread runs.
    createInstance(request);
    m_file.modified->store(12);
    srxr::setActiveLayerForTesting(nullptr);
    layer.reset();
}

TEST_F(FrameHookRecenter, UT15_PeriodZeroOrAThrowingFileCostsOnlyRecenter)
{
    for (const bool throwing : {false, true}) {
        SCOPED_TRACE(throwing);
        srxr::FrameHookSettings settings = recenterSettings(throwing ? 250 : 0, false);
        if (throwing) settings.recenterFile = []() -> srxr::RecenterFile { throw std::runtime_error("no file"); };
        auto layer = makeActiveLayer(settings);
        XrNegotiateApiLayerRequest request = emptyRequest();
        ASSERT_EQ(XR_SUCCESS, negotiate(&request));
        const XrInstance instance = createInstance(request);
        m_file.modified->fetch_add(1);
        layer->pollRecenter();
        EXPECT_EQ(0u, layer->recenterRequests());
        EXPECT_TRUE(lookup(request, instance, "xrEndFrame") != fakeFunction("xrEndFrame")) << "the frame hooks stay on";
        destroyInstance(request, instance);
        const std::vector<std::string> lines = srxr_test::readLines(goodLog());
        EXPECT_EQ(1u, srxr_test::linesContaining(lines, throwing ? "Recenter unavailable" : "Recenter off").size());
        srxr::setActiveLayerForTesting(nullptr);
    }
}
