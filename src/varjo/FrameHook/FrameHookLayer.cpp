#include "FrameHookLayer.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifndef SRXR_LAYER_NAME
#error "SRXR_LAYER_NAME must come from the build, which also writes it into the layer manifest"
#endif

namespace srxr
{
namespace
{
FrameHookLayer* g_testLayer = nullptr;

int64_t steadyClockNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Major and minor only: the loader ignores the patch number when it compares versions.
XrVersion majorMinor(XrVersion version) { return XR_MAKE_VERSION(XR_VERSION_MAJOR(version), XR_VERSION_MINOR(version), 0); }

// Where a cause goes when the log can't take it: the debugger output on Windows
// (DebugView or a debugger shows it), nowhere elsewhere.
void reportOutsideLog(const char* text)
{
#if defined(_WIN32)
    OutputDebugStringA(text);
#else
    (void)text;
#endif
}

// The functions handed to the loader and the game. Each forwards to the active
// layer. The methods keep their own work from throwing past a downstream call;
// these catch-alls are the last guard, so no exception reaches the loader.
XrResult XRAPI_CALL hookCreateApiLayerInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layerInfo, XrInstance* instance)
{
    try {
        return activeLayer().createApiLayerInstance(info, layerInfo, instance);
    } catch (...) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
}

XrResult XRAPI_CALL hookGetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function)
{
    try {
        return activeLayer().getInstanceProcAddr(instance, name, function);
    } catch (...) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookWaitFrame(XrSession session, const XrFrameWaitInfo* frameWaitInfo, XrFrameState* frameState)
{
    try {
        return activeLayer().waitFrame(session, frameWaitInfo, frameState);
    } catch (...) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookEndFrame(XrSession session, const XrFrameEndInfo* frameEndInfo)
{
    try {
        return activeLayer().endFrame(session, frameEndInfo);
    } catch (...) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookDestroyInstance(XrInstance instance)
{
    try {
        return activeLayer().destroyInstance(instance);
    } catch (...) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

template <typename Pfn>
Pfn resolveNext(PFN_xrGetInstanceProcAddr next, XrInstance instance, const char* name)
{
    PFN_xrVoidFunction function = nullptr;
    if (XR_FAILED(next(instance, name, &function))) {
        return nullptr;
    }
    return reinterpret_cast<Pfn>(function);
}
}  // namespace

FrameHookLayer::FrameHookLayer(std::string layerName, FrameHookSettings settings, ClockNs clock)
    : m_layerName(std::move(layerName))
    , m_settings(std::move(settings))
    , m_clock(clock != nullptr ? clock : &steadyClockNs)
    , m_timer(m_settings.timingWindowNs, m_settings.timingCapacityFrames)
    , m_log(m_settings.logQueueLines)
{
}

XrResult FrameHookLayer::negotiate(const XrNegotiateLoaderInfo* loaderInfo, const char* layerName, XrNegotiateApiLayerRequest* request)
{
    if (loaderInfo == nullptr || request == nullptr || layerName == nullptr) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (loaderInfo->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO || loaderInfo->structVersion != XR_LOADER_INFO_STRUCT_VERSION ||
        loaderInfo->structSize != sizeof(XrNegotiateLoaderInfo)) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (request->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST || request->structVersion != XR_API_LAYER_INFO_STRUCT_VERSION ||
        request->structSize != sizeof(XrNegotiateApiLayerRequest)) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (std::strcmp(layerName, m_layerName.c_str()) != 0) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (loaderInfo->minInterfaceVersion > XR_CURRENT_LOADER_API_LAYER_VERSION ||
        loaderInfo->maxInterfaceVersion < XR_CURRENT_LOADER_API_LAYER_VERSION) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    // Run at the newest API version both sides know. This layer only hooks core
    // 1.0 functions, so any 1.x the loader offers will do.
    const XrVersion apiVersion = (std::min)(static_cast<XrVersion>(XR_CURRENT_API_VERSION), loaderInfo->maxApiVersion);
    if (XR_VERSION_MAJOR(apiVersion) != 1 || majorMinor(apiVersion) < majorMinor(loaderInfo->minApiVersion)) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    request->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    request->layerApiVersion = apiVersion;
    request->getInstanceProcAddr = &hookGetInstanceProcAddr;
    request->createApiLayerInstance = &hookCreateApiLayerInstance;
    return XR_SUCCESS;
}

XrResult FrameHookLayer::createApiLayerInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layerInfo, XrInstance* instance)
{
    // Refuse only structs older or smaller than this layer knows, as the Khronos layers
    // do: a newer loader's larger struct still starts with every field this layer reads.
    // The copy below, like theirs, passes only the version 1 fields down.
    if (info == nullptr || instance == nullptr || layerInfo == nullptr || layerInfo->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO ||
        layerInfo->structVersion < XR_API_LAYER_CREATE_INFO_STRUCT_VERSION || layerInfo->structSize < sizeof(XrApiLayerCreateInfo) ||
        layerInfo->nextInfo == nullptr) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    const XrApiLayerNextInfo* nextInfo = layerInfo->nextInfo;
    if (nextInfo->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO || nextInfo->structVersion < XR_API_LAYER_NEXT_INFO_STRUCT_VERSION ||
        nextInfo->structSize < sizeof(XrApiLayerNextInfo) || nextInfo->nextGetInstanceProcAddr == nullptr ||
        nextInfo->nextCreateApiLayerInstance == nullptr || std::strncmp(nextInfo->layerName, m_layerName.c_str(), XR_MAX_API_LAYER_NAME_SIZE) != 0) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    // Hand the game's request to the next layer unchanged, minus this layer's link in the
    // chain. A newer loader's larger struct is copied whole, so the next layer gets every
    // field the loader sent and never reads past the copy (instance creation only).
    std::vector<std::max_align_t> chainedStorage((layerInfo->structSize + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
    std::memcpy(chainedStorage.data(), layerInfo, layerInfo->structSize);
    auto* chained = reinterpret_cast<XrApiLayerCreateInfo*>(chainedStorage.data());
    chained->nextInfo = nextInfo->next;
    const XrResult result = nextInfo->nextCreateApiLayerInstance(info, chained, instance);
    if (XR_FAILED(result)) {
        return result;
    }

    // From here on the game's instance exists: whatever happens to the layer's own
    // setup, the game gets the downstream result. On any failure the layer steps aside.
    bool timingThisInstance = false;
    try {
        std::lock_guard<std::mutex> lock(m_setupMutex);
        if (m_instance.load(std::memory_order_acquire) != XR_NULL_HANDLE) {
            // A second live instance: pass it through untouched; timing stays on the first.
            // Nothing here may touch the first instance's hooks, even if it throws.
            rememberChain(*instance, nextInfo->nextGetInstanceProcAddr);
            m_log.writeOutsideFrame("Another OpenXR instance was created; it is passed through without timing");
            return result;
        }
        timingThisInstance = true;
        rememberChain(*instance, nextInfo->nextGetInstanceProcAddr);

        const PFN_xrGetInstanceProcAddr next = nextInfo->nextGetInstanceProcAddr;
        m_nextWaitFrame.store(resolveNext<PFN_xrWaitFrame>(next, *instance, "xrWaitFrame"), std::memory_order_release);
        m_nextEndFrame.store(resolveNext<PFN_xrEndFrame>(next, *instance, "xrEndFrame"), std::memory_order_release);
        m_nextDestroyInstance.store(resolveNext<PFN_xrDestroyInstance>(next, *instance, "xrDestroyInstance"), std::memory_order_release);
        {
            std::lock_guard<std::mutex> timerLock(m_timerMutex);
            m_timer.reset();
        }

        // Without the xrDestroyInstance hook the log thread could outlive the DLL.
        if (m_nextDestroyInstance.load(std::memory_order_acquire) == nullptr) {
            stepAside("SimRacingXR layer: xrDestroyInstance not found downstream; stepping aside, every call passes straight through\n");
            return result;
        }
        if (!startLog(*info)) {
            stepAside("SimRacingXR layer: can't open its log; stepping aside, every call passes straight through\n");
            return result;
        }
        m_instance.store(*instance, std::memory_order_release);
    } catch (...) {
        if (timingThisInstance) {
            // Take the setup lock again, so an instance another thread set up meanwhile keeps its hooks.
            try {
                std::lock_guard<std::mutex> lock(m_setupMutex);
                if (m_instance.load(std::memory_order_acquire) == XR_NULL_HANDLE) {
                    stepAside("SimRacingXR layer: setup failed with an exception; stepping aside, every call passes straight through\n");
                }
            } catch (...) {
                stepAside("SimRacingXR layer: setup failed with an exception; stepping aside, every call passes straight through\n");
            }
        } else {
            reportOutsideLog("SimRacingXR layer: setup of a second OpenXR instance failed with an exception; it passes straight through\n");
        }
    }
    return result;
}

void FrameHookLayer::stepAside(const char* cause)
{
    m_nextWaitFrame.store(nullptr, std::memory_order_release);
    m_nextEndFrame.store(nullptr, std::memory_order_release);
    m_nextDestroyInstance.store(nullptr, std::memory_order_release);
    m_instance.store(XR_NULL_HANDLE, std::memory_order_release);
    reportOutsideLog(cause);
#if defined(_WIN32)
    if (!m_settings.logFile.empty()) {
        const std::wstring where = L"SimRacingXR layer log path: " + m_settings.logFile.wstring() + L"\n";
        OutputDebugStringW(where.c_str());
    }
#endif
}

bool FrameHookLayer::startLog(const XrInstanceCreateInfo& info)
{
    try {
        if (m_settings.logFile.empty() || !m_log.start(m_settings.logFile)) {
            return false;
        }
        m_log.writeOutsideFrame("SimRacingXR layer %s in \"%.*s\" (engine \"%.*s\"), OpenXR %u.%u requested", m_layerName.c_str(), XR_MAX_APPLICATION_NAME_SIZE,
            info.applicationInfo.applicationName, XR_MAX_ENGINE_NAME_SIZE, info.applicationInfo.engineName,
            static_cast<unsigned>(XR_VERSION_MAJOR(info.applicationInfo.apiVersion)), static_cast<unsigned>(XR_VERSION_MINOR(info.applicationInfo.apiVersion)));
        m_log.writeOutsideFrame("Hooks: xrWaitFrame %s, xrEndFrame %s, xrDestroyInstance %s; every other call passes straight through",
            m_nextWaitFrame.load() != nullptr ? "on" : "off (not found downstream)", m_nextEndFrame.load() != nullptr ? "on" : "off (not found downstream)",
            m_nextDestroyInstance.load() != nullptr ? "on" : "off (not found downstream)");
        return true;
    } catch (const std::exception&) {
        // Nowhere to report it: the log itself is what failed.
        m_log.stop();
        return false;
    }
}

void FrameHookLayer::rememberChain(XrInstance instance, PFN_xrGetInstanceProcAddr next)
{
    std::lock_guard<std::mutex> lock(m_chainMutex);
    m_latestNextGetInstanceProcAddr = next;
    for (auto& chain : m_chains) {
        if (chain.first == instance) {  // a handle value reused after a destroy
            chain.second = next;
            return;
        }
    }
    m_chains.emplace_back(instance, next);  // instance creation only, never per frame
}

void FrameHookLayer::forgetChain(XrInstance instance)
{
    std::lock_guard<std::mutex> lock(m_chainMutex);
    for (auto it = m_chains.begin(); it != m_chains.end(); ++it) {
        if (it->first == instance) {
            m_chains.erase(it);
            return;
        }
    }
}

PFN_xrGetInstanceProcAddr FrameHookLayer::nextChain(XrInstance instance)
{
    std::lock_guard<std::mutex> lock(m_chainMutex);
    for (const auto& chain : m_chains) {
        if (chain.first == instance) {
            return chain.second;
        }
    }
    // An instance this layer didn't see created (or XR_NULL_HANDLE): use the newest chain.
    return m_latestNextGetInstanceProcAddr;
}

XrResult FrameHookLayer::getInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function)
{
    const PFN_xrGetInstanceProcAddr next = nextChain(instance);
    if (next == nullptr) {
        return XR_ERROR_HANDLE_INVALID;  // no instance has been created through this layer
    }

    const XrResult result = next(instance, name, function);
    if (XR_FAILED(result) || name == nullptr || function == nullptr || *function == nullptr) {
        return result;
    }
    if (instance == XR_NULL_HANDLE || instance != m_instance.load(std::memory_order_acquire)) {
        return result;  // not the instance this layer times: pass through
    }

    if (std::strcmp(name, "xrGetInstanceProcAddr") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(&hookGetInstanceProcAddr);
    } else if (std::strcmp(name, "xrWaitFrame") == 0 && m_nextWaitFrame.load(std::memory_order_acquire) != nullptr) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(&hookWaitFrame);
    } else if (std::strcmp(name, "xrEndFrame") == 0 && m_nextEndFrame.load(std::memory_order_acquire) != nullptr) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(&hookEndFrame);
    } else if (std::strcmp(name, "xrDestroyInstance") == 0 && m_nextDestroyInstance.load(std::memory_order_acquire) != nullptr) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(&hookDestroyInstance);
    }
    return result;
}

XrResult FrameHookLayer::waitFrame(XrSession session, const XrFrameWaitInfo* frameWaitInfo, XrFrameState* frameState)
{
    const int64_t entered = m_clock();
    const PFN_xrWaitFrame next = m_nextWaitFrame.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: this hook is only handed out when next exists
    }

    const int64_t before = m_clock();
    const XrResult result = next(session, frameWaitInfo, frameState);
    const int64_t after = m_clock();

    if (XR_SUCCEEDED(result) && frameState != nullptr) {
        try {
            std::unique_lock<std::mutex> lock(m_timerMutex, std::try_to_lock);
            if (lock.owns_lock()) {
                m_timer.addWaitFrame(after - before, frameState->predictedDisplayTime, frameState->predictedDisplayPeriod);
                m_timer.addHook((before - entered) + (m_clock() - after));
            } else {
                m_timerLockMisses.fetch_add(1, std::memory_order_relaxed);
            }
        } catch (...) {
            // Timing is the layer's own business; the game's result stands.
        }
    }
    return result;
}

XrResult FrameHookLayer::endFrame(XrSession session, const XrFrameEndInfo* frameEndInfo)
{
    const int64_t entered = m_clock();
    const PFN_xrEndFrame next = m_nextEndFrame.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: this hook is only handed out when next exists
    }

    const int64_t before = m_clock();
    const XrResult result = next(session, frameEndInfo);
    const int64_t after = m_clock();

    if (XR_FAILED(result)) {
        return result;
    }

    try {
        recordEndFrame(after - before);
    } catch (...) {
        // Timing is the layer's own business; the game's result stands.
    }
    // The layer's own time in this call, the log line included, counts in the next window when one just closed.
    try {
        recordHook((before - entered) + (m_clock() - after));
    } catch (...) {
    }
    return result;
}

void FrameHookLayer::recordEndFrame(int64_t durationNs)
{
    FrameTimingSummary summary;
    bool windowClosed = false;
    {
        std::unique_lock<std::mutex> lock(m_timerMutex, std::try_to_lock);
        if (!lock.owns_lock()) {
            m_timerLockMisses.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        windowClosed = m_timer.addEndFrame(durationNs, summary);
    }

    if (windowClosed) {
        // Once a window (a second): formats into a fixed buffer and queues it; never touches the disk here.
        m_log.write(
            "frames %u in %.1f ms | wait ms mean %.3f p99 %.3f max %.3f | end ms mean %.3f p99 %.3f max %.3f | "
            "layer ms per call p99 %.4f max %.4f, per frame mean %.4f | missed %u | dropped samples %u, lock misses %llu, log lines %llu",
            summary.frames, summary.displaySpanMs, summary.waitFrame.meanMs, summary.waitFrame.p99Ms, summary.waitFrame.maxMs, summary.endFrame.meanMs,
            summary.endFrame.p99Ms, summary.endFrame.maxMs, summary.hook.p99Ms, summary.hook.maxMs, summary.hookPerFrameMeanMs, summary.missedFrames,
            summary.droppedSamples, static_cast<unsigned long long>(m_timerLockMisses.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(m_log.droppedLines()));
    }
}

void FrameHookLayer::recordHook(int64_t ownNs)
{
    std::unique_lock<std::mutex> lock(m_timerMutex, std::try_to_lock);
    if (lock.owns_lock()) {
        m_timer.addHook(ownNs);
    } else {
        m_timerLockMisses.fetch_add(1, std::memory_order_relaxed);
    }
}

XrResult FrameHookLayer::destroyInstance(XrInstance instance)
{
    const PFN_xrDestroyInstance next = m_nextDestroyInstance.load(std::memory_order_acquire);
    if (next == nullptr) {
        return XR_ERROR_FUNCTION_UNSUPPORTED;  // unreachable: this hook is only handed out when next exists
    }
    const XrResult result = next(instance);

    try {
        teardown(instance, result);
    } catch (...) {
        // The game's result stands; nothing more the layer can do.
    }
    return result;
}

void FrameHookLayer::teardown(XrInstance instance, XrResult destroyResult)
{
    std::lock_guard<std::mutex> lock(m_setupMutex);
    forgetChain(instance);
    if (instance != XR_NULL_HANDLE && instance == m_instance.load(std::memory_order_acquire)) {
        m_instance.store(XR_NULL_HANDLE, std::memory_order_release);
        m_nextWaitFrame.store(nullptr, std::memory_order_release);
        m_nextEndFrame.store(nullptr, std::memory_order_release);
        m_nextDestroyInstance.store(nullptr, std::memory_order_release);
        {
            std::lock_guard<std::mutex> timerLock(m_timerMutex);
            m_timer.reset();
        }
        // Stop the writer before returning: the loader may unload this DLL right after.
        try {
            m_log.writeOutsideFrame("OpenXR instance destroyed (%s); layer idle", XR_SUCCEEDED(destroyResult) ? "ok" : "the runtime returned an error");
            m_log.stop();
        } catch (const std::exception&) {
        }
    }
}

FrameHookLayer& activeLayer()
{
    if (g_testLayer != nullptr) {
        return *g_testLayer;
    }
    // Deliberately never deleted: no destructor (and no thread join) at DLL unload.
    static FrameHookLayer* const layer = new FrameHookLayer(SRXR_LAYER_NAME, bootstrapFrameHookSettings(), &steadyClockNs);
    return *layer;
}

void setActiveLayerForTesting(FrameHookLayer* layer) { g_testLayer = layer; }

XrResult negotiateLoaderApiLayerInterface(const XrNegotiateLoaderInfo* loaderInfo, const char* layerName, XrNegotiateApiLayerRequest* request)
{
    try {
        return activeLayer().negotiate(loaderInfo, layerName, request);
    } catch (...) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
}
}  // namespace srxr
