#include "FrameHookLayer.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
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
void reportOutsideLog(const char* text) noexcept
{
#if defined(_WIN32)
    OutputDebugStringA(text);
#else
    (void)text;
#endif
}

const char* entryPointName(FrameHookLayer::EntryPoint where) noexcept
{
    switch (where) {
    case FrameHookLayer::EntryPoint::Negotiate:
        return "xrNegotiateLoaderApiLayerInterface";
    case FrameHookLayer::EntryPoint::CreateApiLayerInstance:
        return "xrCreateApiLayerInstance";
    case FrameHookLayer::EntryPoint::GetInstanceProcAddr:
        return "xrGetInstanceProcAddr";
    case FrameHookLayer::EntryPoint::WaitFrame:
        return "xrWaitFrame";
    case FrameHookLayer::EntryPoint::EndFrame:
        return "xrEndFrame";
    case FrameHookLayer::EntryPoint::DestroyInstance:
        return "xrDestroyInstance";
    }
    return "an entry point";
}

// For the catch-alls below: activeLayer() itself may be what threw (it can't be
// created), so it is called again only inside a try.
void noteCaughtInEntryPoint(FrameHookLayer::EntryPoint where) noexcept
{
    try {
        activeLayer().noteCaughtException(where);
    } catch (...) {
        reportOutsideLog("SimRacingXR layer: caught an exception and the layer can't be created; the call fails\n");
    }
}

// The functions handed to the loader and the game. Each forwards to the active
// layer. The methods keep their own work from throwing past a downstream call;
// these catch-alls are the last guard, so no exception reaches the loader.
XrResult XRAPI_CALL hookCreateApiLayerInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layerInfo, XrInstance* instance)
{
    try {
        return activeLayer().createApiLayerInstance(info, layerInfo, instance);
    } catch (...) {
        noteCaughtInEntryPoint(FrameHookLayer::EntryPoint::CreateApiLayerInstance);
        return XR_ERROR_INITIALIZATION_FAILED;
    }
}

XrResult XRAPI_CALL hookGetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function)
{
    try {
        return activeLayer().getInstanceProcAddr(instance, name, function);
    } catch (...) {
        noteCaughtInEntryPoint(FrameHookLayer::EntryPoint::GetInstanceProcAddr);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookWaitFrame(XrSession session, const XrFrameWaitInfo* frameWaitInfo, XrFrameState* frameState)
{
    try {
        return activeLayer().waitFrame(session, frameWaitInfo, frameState);
    } catch (...) {
        noteCaughtInEntryPoint(FrameHookLayer::EntryPoint::WaitFrame);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookEndFrame(XrSession session, const XrFrameEndInfo* frameEndInfo)
{
    try {
        return activeLayer().endFrame(session, frameEndInfo);
    } catch (...) {
        noteCaughtInEntryPoint(FrameHookLayer::EntryPoint::EndFrame);
        return XR_ERROR_RUNTIME_FAILURE;
    }
}

XrResult XRAPI_CALL hookDestroyInstance(XrInstance instance)
{
    try {
        return activeLayer().destroyInstance(instance);
    } catch (...) {
        noteCaughtInEntryPoint(FrameHookLayer::EntryPoint::DestroyInstance);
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

// The watcher threads write to m_log: join them before any member goes.
FrameHookLayer::~FrameHookLayer()
{
    stopRecenterWatcher();
    stopMaskSwitchWatcher();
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
    // chain. The copy keeps all structSize bytes the loader sent and replaces only
    // nextInfo, so a newer loader's larger struct reaches the next layer whole and the
    // next layer never reads past the copy. On the stack when it fits: version 1 is 544
    // bytes (settings_file_location alone is 512), so 1 KB leaves room for newer loaders.
    constexpr size_t kStackSlots = 1024 / sizeof(std::max_align_t);
    static_assert(sizeof(XrApiLayerCreateInfo) <= kStackSlots * sizeof(std::max_align_t), "the version 1 create info must fit the stack copy");
    std::max_align_t stackStorage[kStackSlots];
    std::vector<std::max_align_t> heapStorage;
    std::max_align_t* storage = stackStorage;
    const size_t slots = (layerInfo->structSize + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t);
    if (slots > kStackSlots) {
        heapStorage.resize(slots);  // instance creation only; nothing downstream exists yet if this throws
        storage = heapStorage.data();
    }
    std::memcpy(storage, layerInfo, layerInfo->structSize);
    auto* chained = reinterpret_cast<XrApiLayerCreateInfo*>(storage);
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
        startRecenterWatcher();  // never throws: without it there is only no recenter
        startMaskSwitchWatcher();  // never throws either: at worst every mask counts as on
        m_instance.store(*instance, std::memory_order_release);
    } catch (...) {
        // Everything in here is noexcept: from here the function can only return result.
        noteCaughtException(EntryPoint::CreateApiLayerInstance);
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

void FrameHookLayer::startRecenterWatcher() noexcept
{
    try {
        if (!m_settings.recenterFile) {
            return;  // no request file (unit tests unless they set one)
        }
        if (m_settings.recenterPollMs == 0) {
            m_log.writeOutsideFrame("Recenter off (poll period 0): the launcher's recenter requests are ignored");
            return;
        }
        const RecenterFile file = m_settings.recenterFile();
        if (!file.stamp) {
            return;
        }
        auto watcher = std::make_unique<RecenterWatcher>(file.stamp, m_recenterRequests);
        if (m_settings.recenterThread) {
            if (!m_settings.pinModule()) {
                m_log.writeOutsideFrame("Recenter off (the layer's DLL can't be kept loaded, so the watcher thread is not started)");
                return;
            }
            std::string error;
            if (!watcher->start(m_settings.recenterPollMs, [this](const std::string& line) { m_log.writeOutsideFrame("%s", line.c_str()); }, error)) {
                m_log.writeOutsideFrame("Recenter unavailable (the watcher thread did not start: %s)", error.c_str());
                return;
            }
        }
        m_log.writeOutsideFrame("Recenter requests on: a change of %s is one request, checked every %u ms",
            file.pathForLog.empty() ? "(no config folder)" : file.pathForLog.c_str(), m_settings.recenterPollMs);
        std::lock_guard<std::mutex> lock(m_recenterMutex);
        m_recenterWatcher = std::move(watcher);
    } catch (...) {
        noteCaughtException(EntryPoint::CreateApiLayerInstance);
        try {
            m_log.writeOutsideFrame("Recenter unavailable (setting up the watcher failed with an exception)");
        } catch (...) {
        }
    }
}

void FrameHookLayer::stopRecenterWatcher() noexcept
{
    std::unique_ptr<RecenterWatcher> watcher;
    try {
        std::lock_guard<std::mutex> lock(m_recenterMutex);
        watcher = std::move(m_recenterWatcher);
    } catch (...) {
        // Locking failed: nothing to take. The watcher's own destructor still joins it.
    }
    if (watcher) {
        watcher->stop();  // wakes and joins the thread outside m_recenterMutex
    }
}

void FrameHookLayer::pollRecenter()
{
    std::lock_guard<std::mutex> lock(m_recenterMutex);
    if (m_recenterWatcher && m_recenterWatcher->poll()) {
        m_log.writeOutsideFrame("%s", RecenterWatcher::requestLine(recenterRequests()).c_str());
    }
}

void FrameHookLayer::startMaskSwitchWatcher() noexcept
{
    try {
        if (!m_settings.maskSwitchesFile) {
            return;  // no switches file (unit tests unless they set one)
        }
        if (m_settings.maskSwitchPollMs == 0) {
            m_log.writeOutsideFrame("Mask switches not read (poll period 0): every mask is on");
            return;
        }
        MaskSwitchesFile file = m_settings.maskSwitchesFile();
        if (!file.stamp || !file.read) {
            return;
        }
        auto watcher = std::make_unique<MaskSwitchWatcher>(std::move(file), m_maskSwitches);
        // The state the game starts with: read here, so the first frame already has it.
        for (const std::string& line : watcher->poll()) {
            m_log.writeOutsideFrame("%s", line.c_str());
        }
        if (m_settings.maskSwitchThread) {
            if (!m_settings.pinModule()) {
                m_log.writeOutsideFrame("Mask switches: changes from now on are not seen (the layer's DLL can't be kept loaded, so the watcher thread is not started)");
                return;
            }
            std::string error;
            if (!watcher->start(m_settings.maskSwitchPollMs, [this](const std::string& line) { m_log.writeOutsideFrame("%s", line.c_str()); }, error)) {
                m_log.writeOutsideFrame("Mask switches: changes from now on are not seen (the watcher thread did not start: %s)", error.c_str());
                return;
            }
        }
        std::lock_guard<std::mutex> lock(m_maskSwitchMutex);
        m_maskSwitchWatcher = std::move(watcher);
    } catch (...) {
        noteCaughtException(EntryPoint::CreateApiLayerInstance);
        try {
            m_log.writeOutsideFrame("Mask switches: changes from now on are not seen (setting up the watcher failed with an exception)");
        } catch (...) {
        }
    }
}

void FrameHookLayer::stopMaskSwitchWatcher() noexcept
{
    std::unique_ptr<MaskSwitchWatcher> watcher;
    try {
        std::lock_guard<std::mutex> lock(m_maskSwitchMutex);
        watcher = std::move(m_maskSwitchWatcher);
    } catch (...) {
        // Locking failed: nothing to take. The watcher's own destructor still joins it.
    }
    if (watcher) {
        watcher->stop();  // wakes and joins the thread outside m_maskSwitchMutex
    }
    m_maskSwitches.store(0, std::memory_order_release);  // the next instance starts from its own read
}

void FrameHookLayer::pollMaskSwitches()
{
    std::lock_guard<std::mutex> lock(m_maskSwitchMutex);
    if (m_maskSwitchWatcher) {
        for (const std::string& line : m_maskSwitchWatcher->poll()) {
            m_log.writeOutsideFrame("%s", line.c_str());
        }
    }
}

void FrameHookLayer::stepAside(const char* cause) noexcept
{
    stopRecenterWatcher();
    stopMaskSwitchWatcher();
    m_nextWaitFrame.store(nullptr, std::memory_order_release);
    m_nextEndFrame.store(nullptr, std::memory_order_release);
    m_nextDestroyInstance.store(nullptr, std::memory_order_release);
    m_instance.store(XR_NULL_HANDLE, std::memory_order_release);
    reportOutsideLog(cause);
#if defined(_WIN32)
    // Three writes and no string building, so nothing here can throw.
    if (!m_settings.logFile.empty()) {
        OutputDebugStringW(L"SimRacingXR layer log path: ");
        OutputDebugStringW(m_settings.logFile.c_str());
        OutputDebugStringW(L"\n");
    }
#endif
}

void FrameHookLayer::noteCaughtException(EntryPoint where) noexcept
{
    m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
    const uint32_t bit = 1u << static_cast<uint32_t>(where);
    if ((m_reportedEntryPoints.fetch_or(bit, std::memory_order_relaxed) & bit) != 0) {
        return;  // reported already; the summary line keeps the count
    }
    const char* format = "Caught an exception in %s; the downstream result stands, later ones are counted in the summary line";
    try {
        if (where == EntryPoint::WaitFrame || where == EntryPoint::EndFrame) {
            // On the game's frame thread: only queue the line, never wait. OutputDebugString
            // is left out here because it can stall the frame (a debugger or DebugView holds
            // it). The frame hooks exist only while the log runs, and a dropped line still
            // shows in the summary's log lines and exceptions counts.
            m_log.write(format, entryPointName(where));
            return;
        }
        // Off the frame path: this is the only report for this entry point, so wait for
        // the log lock, and also tell the debugger output, since the log may be down.
        m_log.writeOutsideFrame(format, entryPointName(where));
    } catch (...) {
    }
    // A fixed buffer and C formatting: nothing here allocates or throws.
    char text[192];
    std::snprintf(text, sizeof(text), "SimRacingXR layer: caught an exception in %s; the downstream result stands, later ones are only counted\n",
        entryPointName(where));
    reportOutsideLog(text);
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
                m_timer.addHook((before - entered) + (m_clock() - after), HookCall::WaitFrame);
            } else {
                m_timerLockMisses.fetch_add(1, std::memory_order_relaxed);
            }
        } catch (...) {
            // Timing is the layer's own business; the game's result stands.
            noteCaughtException(EntryPoint::WaitFrame);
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
        recordEndFrame(entered, before, after);
    } catch (...) {
        // Timing is the layer's own business; the game's result stands.
        noteCaughtException(EntryPoint::EndFrame);
    }
    return result;
}

// One try_lock per call, like xrWaitFrame: the call keeps its end time and its own
// time together, or loses both and counts one lock miss.
void FrameHookLayer::recordEndFrame(int64_t entered, int64_t before, int64_t after)
{
    std::unique_lock<std::mutex> lock(m_timerMutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        m_timerLockMisses.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    FrameTimingSummary summary;
    if (m_timer.addEndFrame(after - before, summary)) {
        // Once a window (a second): formats into a fixed buffer and queues it with a
        // try_lock; never touches the disk here and never waits on the log.
        m_log.write(
            "frames %u in %.1f ms | wait ms mean %.3f p99 %.3f max %.3f | end ms mean %.3f p99 %.3f max %.3f | "
            "layer ms per frame mean %.4f p99 %.4f max %.4f | missed %u | dropped %u, lock misses %llu, log lines %llu, exceptions %llu",
            summary.frames, summary.displaySpanMs, summary.waitFrame.meanMs, summary.waitFrame.p99Ms, summary.waitFrame.maxMs, summary.endFrame.meanMs,
            summary.endFrame.p99Ms, summary.endFrame.maxMs, summary.hookPerFrame.meanMs, summary.hookPerFrame.p99Ms, summary.hookPerFrame.maxMs,
            summary.missedFrames, summary.droppedSamples, static_cast<unsigned long long>(m_timerLockMisses.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(m_log.droppedLines()), static_cast<unsigned long long>(m_caughtExceptions.load(std::memory_order_relaxed)));
    }
    // The layer's own time in this call, the log line included. When this call closed a
    // window, it counts in the next one, with the rest of its frame.
    m_timer.addHook((before - entered) + (m_clock() - after), HookCall::EndFrame);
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
        noteCaughtException(EntryPoint::DestroyInstance);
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
        // Before the log stops: the watchers write to it.
        stopRecenterWatcher();
        stopMaskSwitchWatcher();
        // Stop the writer before returning: the loader may unload this DLL right after.
        try {
            m_log.writeOutsideFrame("OpenXR instance destroyed (%s); layer idle", XR_SUCCEEDED(destroyResult) ? "ok" : "the runtime returned an error");
            m_log.stop();
        } catch (...) {
            noteCaughtException(EntryPoint::DestroyInstance);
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
        noteCaughtInEntryPoint(FrameHookLayer::EntryPoint::Negotiate);
        return XR_ERROR_INITIALIZATION_FAILED;
    }
}
}  // namespace srxr
