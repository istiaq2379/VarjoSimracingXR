#pragma once

// The fake next link in the OpenXR API layer chain (IF-01) for the FrameHook tests:
// the next layer's xrGetInstanceProcAddr and xrCreateApiLayerInstance, and the
// runtime functions they hand out. Plain functions over one global record, so a
// test sets what comes back and sees exactly what the layer passed down.
// One thread only, except that xrWaitFrame and xrEndFrame may each run on their own
// thread (they touch separate fields). The frame functions don't allocate, so the layer's per-frame
// path can be checked for allocations through them.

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

struct FakeNext {
    // What comes back. Set by the test before the call.
    XrResult createResult = XR_SUCCESS;
    XrResult waitResult = XR_SUCCESS;
    XrResult endResult = XR_SUCCESS;
    XrResult destroyResult = XR_SUCCESS;
    XrResult createSessionResult = XR_SUCCESS;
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
    XrFrameEndInfo endInfoCopy{};
    bool endHadInfo = false;
    uint32_t endLayersSeen = 0;
    const XrCompositionLayerBaseHeader* endLayers[kMaxRecordedLayers] = {};

    int destroyCalls = 0;
    XrInstance destroyedInstance = XR_NULL_HANDLE;

    int createSessionCalls = 0;
    XrInstance createSessionInstance = XR_NULL_HANDLE;
    const XrSessionCreateInfo* createSessionInfo = nullptr;
    XrSession* createSessionOut = nullptr;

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
// xrBeginFrame and xrPollEvent.
PFN_xrVoidFunction fakeFunction(const char* name);
}  // namespace srxr_test
