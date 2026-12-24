
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <iostream>
#include <string>
#include <sstream>
#include <chrono>
#include <cstdio>
#include <cmath>
#include "D3D11Renderer.hpp"
#include "Window.h"
#include "SpatialEntityHelpers.hpp"
#include "RigCalibration.hpp"
#include "HandGestures.hpp"
#include "SeatedAnchor.hpp"
#include "KeyQueue.hpp"

#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

// Use this function to identify which runtime we are currently using
std::string GetRuntimePath(XrInstance instance)
{
    char path[MAX_PATH]{};
    HMODULE hm = NULL;

    PFN_xrVoidFunction func{nullptr};  // query any function NOT exported by the OpenXR loader.
    [[maybe_unused]] XrResult res = xrGetInstanceProcAddr(instance, "xrPollEvent", &func);

    if (func != nullptr && GetModuleHandleEx(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)func, &hm)) {
        GetModuleFileName(hm, path, sizeof(path));
    }

    return std::string(path);
}

struct SwapChain {
    XrSwapchain handle;
    uint32_t width;
    uint32_t height;
};

enum Key { NOOP, Quit, ViewOffset, Passthrough, CreateSpatialAnchor, DeleteSpatialAnchors, Recentre };

// The console input the keys come from. Standard input when it is a console; otherwise (a
// launcher redirected stdin, or it is not a console) the console itself through CONIN$, opened
// once, so Esc and m still work. Prints once which input is used.
HANDLE keyInput()
{
    static HANDLE input = [] {
        HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
        DWORD mode = 0;
        if (in != NULL && in != INVALID_HANDLE_VALUE && GetConsoleMode(in, &mode)) {
            printf("Keys: read from standard input (a console)\n");
            return in;
        }
        HANDLE con = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (con != INVALID_HANDLE_VALUE) {
            printf("Keys: standard input is not a console, reading from CONIN$\n");
            return con;
        }
        printf("Keys: standard input is not a console and CONIN$ could not be opened (error %lu); keys will not work\n", GetLastError());
        return in;
    }();
    return input;
}

// The next typed character from the console, or 0 when there is none.
char nextConsoleChar()
{
    HANDLE in = keyInput();
    INPUT_RECORD input;
    DWORD count = 0;
    while (GetNumberOfConsoleInputEvents(in, &count) && count > 0) {
        if (ReadConsoleInputA(in, &input, 1, &count) && count > 0 && input.EventType == KEY_EVENT && input.Event.KeyEvent.bKeyDown &&
            input.Event.KeyEvent.uChar.AsciiChar != 0) {
            return input.Event.KeyEvent.uChar.AsciiChar;
        }
    }
    return 0;
}

// One key per frame, from the console or else from the mirror window (KeyQueue), so the
// keys work whichever of the two has focus. rawChar gets the lower-case character for
// RigCalibration::handleKey.
Key gotKey(char* rawChar = nullptr)
{
    char ascii = nextConsoleChar();
    if (ascii == 0 && !popKeyChar(ascii)) {
        return NOOP;
    }
    const char lower = static_cast<char>(tolower(static_cast<unsigned char>(ascii)));
    if (rawChar) *rawChar = lower;
    switch (lower) {
        case '\033': printf("Quit requested.\n"); return Quit;
        case 'v': return ViewOffset;
        case 'p': return Passthrough;
        case 'a': return CreateSpatialAnchor;
        case 'd': return DeleteSpatialAnchors;
        case 'c': return Recentre;
        default: return NOOP;
    }
}

bool shouldLogControllersNow()
{
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (now - last > std::chrono::seconds{1}) {
        last = now;
        return true;
    }
    return false;
}

#pragma region State Management
bool isVisible(XrSessionState sessionState) { return sessionState == XR_SESSION_STATE_FOCUSED || sessionState == XR_SESSION_STATE_VISIBLE; }

#pragma endregion

#define LOAD_XR_FUNCTION(instance, function)                                                                   \
    do {                                                                                                       \
        static_assert(std::is_same<decltype(function), PFN_##function>::value);                                \
        XRCHECK(xrGetInstanceProcAddr(instance, #function, reinterpret_cast<PFN_xrVoidFunction*>(&function))); \
    } while (false)

bool hasExtension(const std::vector<XrExtensionProperties>& extensions, const char* name)
{
    for (const auto& ext : extensions) {
        if (strcmp(ext.extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

bool hasArgument(int argc, char** argv, const char* parameter)
{
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], parameter) == 0) {
            return true;
        }
    }
    return false;
}

// Whether name is set in this process's environment, where the OpenXR loader looks for
// a layer's enable and disable variables. value gets its value when it is set.
bool getEnvironmentVariable(const char* name, std::string& value)
{
    value.clear();
    const DWORD size = GetEnvironmentVariableA(name, nullptr, 0);
    if (size == 0) {
        return false;
    }
    value.resize(size);
    const DWORD length = GetEnvironmentVariableA(name, value.data(), size);
    value.resize(length < size ? length : 0);
    return true;
}

// What the run log needs to tell whether the SimRacingXR layer is in this process's chain (IT-01).
struct LayerReport {
    bool found = false;       // the loader reports it in xrEnumerateApiLayerProperties
    bool enableSet = false;   // SRXR_LAYER_ENABLE_ENV is set (information only)
    bool disableSet = false;  // SRXR_LAYER_DISABLE_ENV is set (information only)
    // The loader already leaves an implicit layer out of xrEnumerateApiLayerProperties when its
    // enable variable is unset or its disable variable is set, so a layer it reports is active.
    bool active() const { return found; }
};

// Lists every API layer the loader reports, and the state of our layer's enable and
// disable variables. The loader leaves out an implicit layer whose enable variable is
// unset or whose disable variable is set, so a layer missing here was skipped, not broken.
LayerReport printApiLayers()
{
    LayerReport report;
    uint32_t layerCount = 0;
    XRCHECK(xrEnumerateApiLayerProperties(0, &layerCount, nullptr));
    std::vector<XrApiLayerProperties> layers(layerCount, XrApiLayerProperties{XR_TYPE_API_LAYER_PROPERTIES});
    XRCHECK(xrEnumerateApiLayerProperties(layerCount, &layerCount, layers.data()));
    layers.resize(layerCount);

    printf("API layers reported by the loader: %u\n", layerCount);
    for (const XrApiLayerProperties& layer : layers) {
        printf("    %s, spec %u.%u.%u, layer version %u: %s\n", layer.layerName, static_cast<unsigned>(XR_VERSION_MAJOR(layer.specVersion)),
            static_cast<unsigned>(XR_VERSION_MINOR(layer.specVersion)), static_cast<unsigned>(XR_VERSION_PATCH(layer.specVersion)), layer.layerVersion,
            layer.description);
        if (strcmp(layer.layerName, SRXR_LAYER_NAME) == 0) {
            report.found = true;
        }
    }

    std::string value;
    report.enableSet = getEnvironmentVariable(SRXR_LAYER_ENABLE_ENV, value);
    printf("SimRacingXR layer %s: %s by the loader\n", SRXR_LAYER_NAME, report.found ? "found" : "not found");
    printf("    %s: %s%s%s\n", SRXR_LAYER_ENABLE_ENV, report.enableSet ? "set (\"" : "not set", report.enableSet ? value.c_str() : "", report.enableSet ? "\")" : "");
    report.disableSet = getEnvironmentVariable(SRXR_LAYER_DISABLE_ENV, value);
    printf("    %s: %s%s%s\n", SRXR_LAYER_DISABLE_ENV, report.disableSet ? "set (\"" : "not set", report.disableSet ? value.c_str() : "", report.disableSet ? "\")" : "");
    if (!report.found) {
        printf("    Set XR_LOADER_DEBUG=all to see which manifests the loader read and why it skipped them\n");
    }
    return report;
}

// The absolute form of a path relative to the working directory, or path itself if that fails.
std::string absolutePath(const char* path)
{
    char full[MAX_PATH]{};
    const DWORD length = GetFullPathNameA(path, MAX_PATH, full, nullptr);
    return (length > 0 && length < MAX_PATH) ? std::string(full) : std::string(path);
}

void printViewSizes(bool foveationSupported, const std::vector<XrViewConfigurationView>& configViews, const std::vector<XrViewConfigurationView>& foveatedViews)
{
    auto outputViews = [](const std::vector<XrViewConfigurationView>& views) {
        std::ostringstream buffer;
        for (const auto& view : views) {
            buffer << view.recommendedImageRectWidth << "x" << view.recommendedImageRectHeight << " ";
        }
        return buffer.str();
    };

    printf("Recommended view sizes: %s\n", outputViews(configViews).c_str());
    printf("Recommended foveated view sizes (%s): %s\n", foveationSupported ? "foveation supported" : "foveation not supported",
        outputViews(foveatedViews).c_str());
}

std::string pathToString(XrInstance instance, XrPath path)
{
    std::array<char, XR_MAX_PATH_LENGTH> profileName{};
    uint32_t profileNameLength = 0;
    xrPathToString(instance, path, static_cast<uint32_t>(std::size(profileName)), &profileNameLength, profileName.data());
    return profileName.data();
}

// Helper function to create swapchains for current view configuration
// Returns true if successful, false otherwise
bool createSwapchainsForViews(XrSession session, const std::vector<XrViewConfigurationView>& configViews,
    const std::vector<XrViewConfigurationView>& foveatedViews, bool foveationSupported, bool depthExtEnabled, IRenderer* renderer,
    std::vector<SwapChain>& outColorSwapchains, std::vector<SwapChain>& outDepthSwapchains)
{
    outColorSwapchains.clear();
    outDepthSwapchains.clear();

    const uint32_t viewCount = static_cast<uint32_t>(configViews.size());

    for (uint32_t i = 0; i < viewCount; i++) {
        const XrViewConfigurationView& view = configViews[i];
        const XrViewConfigurationView* foveatedView = foveationSupported ? &foveatedViews[i] : nullptr;

        // Create color swapchain
        XrSwapchainCreateInfo swapchainCreateInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        swapchainCreateInfo.arraySize = 1;
        swapchainCreateInfo.format = renderer->getColorTextureFormat();
        swapchainCreateInfo.width = std::max(view.recommendedImageRectWidth, foveationSupported ? foveatedView->recommendedImageRectWidth : 0);
        swapchainCreateInfo.height = std::max(view.recommendedImageRectHeight, foveationSupported ? foveatedView->recommendedImageRectHeight : 0);
        swapchainCreateInfo.mipCount = 1;
        swapchainCreateInfo.faceCount = 1;
        swapchainCreateInfo.sampleCount = view.recommendedSwapchainSampleCount;
        swapchainCreateInfo.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;

        SwapChain swapchain{nullptr, swapchainCreateInfo.width, swapchainCreateInfo.height};
        XrResult result = xrCreateSwapchain(session, &swapchainCreateInfo, &swapchain.handle);
        if (XR_FAILED(result)) {
            printf("ERROR: Failed to create color swapchain %u: %d\n", i, result);
            return false;
        }

        outColorSwapchains.push_back(swapchain);
        renderer->insertColorSwapchain(swapchain.handle, swapchain.width, swapchain.height);

        // Create depth swapchain if enabled
        if (depthExtEnabled) {
            XrSwapchainCreateInfo depthSwapChainCreateInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
            depthSwapChainCreateInfo.arraySize = 1;
            depthSwapChainCreateInfo.format = renderer->getDepthMapTextureFormat();
            depthSwapChainCreateInfo.width = std::max(view.recommendedImageRectWidth, foveationSupported ? foveatedView->recommendedImageRectWidth : 0);
            depthSwapChainCreateInfo.height = std::max(view.recommendedImageRectHeight, foveationSupported ? foveatedView->recommendedImageRectHeight : 0);
            depthSwapChainCreateInfo.mipCount = 1;
            depthSwapChainCreateInfo.faceCount = 1;
            depthSwapChainCreateInfo.sampleCount = view.recommendedSwapchainSampleCount;
            depthSwapChainCreateInfo.usageFlags = XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

            SwapChain depthSwapchain{nullptr, depthSwapChainCreateInfo.width, depthSwapChainCreateInfo.height};
            result = xrCreateSwapchain(session, &depthSwapChainCreateInfo, &depthSwapchain.handle);
            if (XR_FAILED(result)) {
                printf("ERROR: Failed to create depth swapchain %u: %d\n", i, result);
                return false;
            }

            outDepthSwapchains.push_back(depthSwapchain);
            renderer->insertDepthSwapchain(depthSwapchain.handle, depthSwapchain.width, depthSwapchain.height);
        }
    }

    printf("Created %u color swapchains and %u depth swapchains\n", static_cast<uint32_t>(outColorSwapchains.size()),
        static_cast<uint32_t>(outDepthSwapchains.size()));

    return true;
}

int main(int argc, char** argv)
{
    // The launcher redirects the console to a file: write every line as it happens, so the
    // log streams and keeps what came before a crash. (The MSVC runtime treats _IOLBF as full
    // buffering, hence _IONBF; std::cout is synced with stdout and follows it.)
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);

    const bool useDepthTest = hasArgument(argc, argv, "--use-depth-test");
    const bool useDepthTestRange = hasArgument(argc, argv, "--use-depth-test-range");
    const bool useEnvironmentDepthEstimation = hasArgument(argc, argv, "--use-environment-depth-estimation");
    const bool useStereo = hasArgument(argc, argv, "--use-stereo");
    const bool useHands = hasArgument(argc, argv, "--use-hands");
    const bool disableFoveation = hasArgument(argc, argv, "--disable-foveation");
    const bool useMarkers = hasArgument(argc, argv, "--use-markers");
    const bool disableDepth = hasArgument(argc, argv, "--disable-depth");
    const bool noSrgb = hasArgument(argc, argv, "--no-srgb");
    const bool useSpatialEntityMarkers = hasArgument(argc, argv, "--spatial-entity-markers");
    const bool useOpenXR11 = hasArgument(argc, argv, "--openxr11");

    // IT-01: which layers this run has, and which calibration file it reads and writes.
    const LayerReport layerReport = printApiLayers();
    const std::string rigCalibrationPath = absolutePath("rig_calibration.txt");
    printf("Rig calibration file: %s\n", rigCalibrationPath.c_str());

#pragma region Boilerplate
    uint32_t instanceExtensionCount;
    XRCHECK(xrEnumerateInstanceExtensionProperties(nullptr, 0, &instanceExtensionCount, nullptr));

    std::vector<XrExtensionProperties> extensions(instanceExtensionCount);
    for (XrExtensionProperties& extension : extensions) {
        extension.type = XR_TYPE_EXTENSION_PROPERTIES;
    }
    XRCHECK(xrEnumerateInstanceExtensionProperties(nullptr, static_cast<uint32_t>(extensions.size()), &instanceExtensionCount, extensions.data()));
    std::cout << "Supported extensions:\n";
    for (const auto& ext : extensions) {
        std::cout << "    " << ext.extensionName << ", " << ext.extensionVersion << std::endl;
    }

    //  xrCreateInstance
    std::vector<const char*> requiredExtensions;

    // D3D11 is the only renderer.
    if (hasExtension(extensions, XR_KHR_D3D11_ENABLE_EXTENSION_NAME)) {
        requiredExtensions.push_back(XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
    } else {
        printf(XR_KHR_D3D11_ENABLE_EXTENSION_NAME " extension not available\n");
        exit(-1);
    }

    bool spatialEntitiesEnabled = false;
    if (hasExtension(extensions, XR_EXT_SPATIAL_ENTITY_EXTENSION_NAME)) {
        requiredExtensions.push_back(XR_EXT_FUTURE_EXTENSION_NAME);
        requiredExtensions.push_back(XR_EXT_SPATIAL_ENTITY_EXTENSION_NAME);
        requiredExtensions.push_back(XR_EXT_SPATIAL_ANCHOR_EXTENSION_NAME);
        spatialEntitiesEnabled = true;
    }

    if (useSpatialEntityMarkers) {
        requiredExtensions.push_back(XR_EXT_SPATIAL_MARKER_TRACKING_EXTENSION_NAME);
    }

    if (hasExtension(extensions, XR_VARJO_QUAD_VIEWS_EXTENSION_NAME)) {
        requiredExtensions.push_back(XR_VARJO_QUAD_VIEWS_EXTENSION_NAME);
    }

    bool performanceCounterTimeExtensionEnabled = false;
    if (hasExtension(extensions, XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME)) {
        requiredExtensions.push_back(XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME);
        performanceCounterTimeExtensionEnabled = true;
    }

    bool depthExtEnabled = false;
    if (hasExtension(extensions, XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME) && !disableDepth) {
        requiredExtensions.push_back(XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME);
        depthExtEnabled = true;
    }

    bool handTrackingEnabled = false;
    if (useHands) {
        if (hasExtension(extensions, XR_EXT_HAND_TRACKING_EXTENSION_NAME)) {
            requiredExtensions.push_back(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
            handTrackingEnabled = true;
        } else {
            printf("Hand Tracking Extension not available\n");
            exit(-1);
        }
    }

    bool handInteractionEnabled = false;
    if (useHands) {
        if (hasExtension(extensions, XR_EXT_HAND_INTERACTION_EXTENSION_NAME)) {
            requiredExtensions.push_back(XR_EXT_HAND_INTERACTION_EXTENSION_NAME);
            handInteractionEnabled = true;
        } else {
            printf("Hand Interaction Extension not available\n");
            exit(-1);
        }
    }

    bool gazeInteractionEnabled = false;
    if (hasExtension(extensions, XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME)) {
        requiredExtensions.push_back(XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME);
        gazeInteractionEnabled = true;
    }

    bool foveationExtensionEnabled = false;
    if (hasExtension(extensions, XR_VARJO_FOVEATED_RENDERING_EXTENSION_NAME) && !disableFoveation) {
        requiredExtensions.push_back(XR_VARJO_FOVEATED_RENDERING_EXTENSION_NAME);
        foveationExtensionEnabled = true;
    }

    bool depthTestEnabled = false;
    if (useDepthTest) {
        if (hasExtension(extensions, XR_VARJO_COMPOSITION_LAYER_DEPTH_TEST_EXTENSION_NAME)) {
            requiredExtensions.push_back(XR_VARJO_COMPOSITION_LAYER_DEPTH_TEST_EXTENSION_NAME);
            depthTestEnabled = true;
        } else {
            printf("Cannot enable depth test - " XR_VARJO_COMPOSITION_LAYER_DEPTH_TEST_EXTENSION_NAME " not supported\n");
            abort();
        }
    }

    bool depthTestRangeEnabled = false;
    if (useDepthTestRange) {
        if (depthTestEnabled) {
            depthTestRangeEnabled = true;
        } else {
            printf("Please enable depth test to use depth test range\n");
            abort();
        }
    }

    bool environmentDepthEstimationEnabled = false;
    if (useEnvironmentDepthEstimation) {
        if (!depthExtEnabled) {
            printf("Cannot enable environment depth estimation - " XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME " extension not supported\n");
            abort();
        } else if (!hasExtension(extensions, XR_VARJO_ENVIRONMENT_DEPTH_ESTIMATION_EXTENSION_NAME)) {
            printf("Cannot enable environment depth estimation - " XR_VARJO_ENVIRONMENT_DEPTH_ESTIMATION_EXTENSION_NAME " extension not supported\n");
            abort();
        } else {
            requiredExtensions.push_back(XR_VARJO_ENVIRONMENT_DEPTH_ESTIMATION_EXTENSION_NAME);
            environmentDepthEstimationEnabled = true;
        }
    }

    bool markersEnabled = false;
    if (useMarkers) {
        if (hasExtension(extensions, XR_VARJO_MARKER_TRACKING_EXTENSION_NAME)) {
            markersEnabled = true;
            requiredExtensions.push_back(XR_VARJO_MARKER_TRACKING_EXTENSION_NAME);
        } else {
            printf("Cannot enable markers - " XR_VARJO_MARKER_TRACKING_EXTENSION_NAME " not supported\n");
            abort();
        }
    }

    bool viewOffsetAvailable = false;
    if (hasExtension(extensions, XR_VARJO_VIEW_OFFSET_EXTENSION_NAME)) {
        viewOffsetAvailable = true;
        requiredExtensions.push_back(XR_VARJO_VIEW_OFFSET_EXTENSION_NAME);
    }

    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    createInfo.next = nullptr;
    createInfo.enabledExtensionCount = static_cast<uint32_t>(requiredExtensions.size());
    createInfo.enabledExtensionNames = requiredExtensions.data();

    strcpy_s(createInfo.applicationInfo.applicationName, "SimRacingXR");
    createInfo.applicationInfo.apiVersion = useOpenXR11 ? XR_MAKE_VERSION(1, 1, 0) : XR_MAKE_VERSION(1, 0, 0);

    XrInstance instance;
    XRCHECK(xrCreateInstance(&createInfo, &instance));
    printf("SimRacingXR layer: %s\n", layerReport.active() ? "active" : "not in the chain");

    {
        const std::string title = "Varjo SimRacingXR running on " + GetRuntimePath(instance) + " runtime";
        SetConsoleTitle(title.c_str());
    }

    // ACTION SETUP
    XrActionSetCreateInfo actionSetInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy_s(actionSetInfo.actionSetName, "gameplay");
    strcpy_s(actionSetInfo.localizedActionSetName, "Gameplay");
    actionSetInfo.priority = 0;
    XrActionSet gameplayActionSet;
    XRCHECK(xrCreateActionSet(instance, &actionSetInfo, &gameplayActionSet));

    XrPath leftSubactionPath, rightSubactionPath;
    XRCHECK(xrStringToPath(instance, "/user/hand/left", &leftSubactionPath));
    XRCHECK(xrStringToPath(instance, "/user/hand/right", &rightSubactionPath));

    PFN_xrSetViewOffsetVARJO xrSetViewOffsetVARJO = nullptr;
    if (viewOffsetAvailable) {
        LOAD_XR_FUNCTION(instance, xrSetViewOffsetVARJO);
    }

    PFN_xrSetEnvironmentDepthEstimationVARJO xrSetEnvironmentDepthEstimationVARJO = nullptr;
    if (environmentDepthEstimationEnabled) {
        LOAD_XR_FUNCTION(instance, xrSetEnvironmentDepthEstimationVARJO);
    }

    //  xrGetSystem
    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId;
    XRCHECK(xrGetSystem(instance, &systemInfo, &systemId));

    // xrEnumerateViewConfigurations
    uint32_t viewConfigTypeCount;
    XRCHECK(xrEnumerateViewConfigurations(instance, systemId, 0, &viewConfigTypeCount, nullptr));
    std::vector<XrViewConfigurationType> viewConfigTypes(viewConfigTypeCount);
    XRCHECK(xrEnumerateViewConfigurations(instance, systemId, viewConfigTypeCount, &viewConfigTypeCount, viewConfigTypes.data()));

    if (viewConfigTypes.empty()) {
        printf("Don't have good configs\n");
        abort();
    }

    XrViewConfigurationType viewConfigType = viewConfigTypes[0];  // Pick first view config
    if (useStereo && std::find(viewConfigTypes.begin(), viewConfigTypes.end(), XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) != viewConfigTypes.end()) {
        viewConfigType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    }

    // xrEnumerateEnvironmentBlendModes
    uint32_t environmentBlendModeCount;
    XRCHECK(xrEnumerateEnvironmentBlendModes(instance, systemId, viewConfigType, 0, &environmentBlendModeCount, nullptr));
    std::vector<XrEnvironmentBlendMode> environmentBlendModes(environmentBlendModeCount);
    XRCHECK(xrEnumerateEnvironmentBlendModes(
        instance, systemId, viewConfigType, environmentBlendModeCount, &environmentBlendModeCount, environmentBlendModes.data()));

    // Default blend mode is ALPHA when a XR3 is plugged in
    XrEnvironmentBlendMode environmentBlendMode = environmentBlendModes[0];
    if (std::find(environmentBlendModes.cbegin(), environmentBlendModes.cend(), XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND) != environmentBlendModes.cend()) {
        environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
    }
    // Blend modes are per view configuration: list them for each one the runtime has.
    for (const XrViewConfigurationType type : viewConfigTypes) {
        uint32_t count = 0;
        XrEnvironmentBlendMode modes[8]{};
        const XrResult r = xrEnumerateEnvironmentBlendModes(instance, systemId, type, 8, &count, modes);
        printf("    view configuration %d%s: result %d, blend modes", static_cast<int>(type), type == viewConfigType ? " (used)" : "", static_cast<int>(r));
        for (uint32_t i = 0; XR_SUCCEEDED(r) && i < count && i < 8; ++i) {
            printf(" %d", static_cast<int>(modes[i]));
        }
        printf("  (1 OPAQUE, 2 ADDITIVE, 3 ALPHA_BLEND)\n");
    }
    printf("Environment blend modes offered by the runtime:");
    for (const XrEnvironmentBlendMode mode : environmentBlendModes) {
        printf(" %s", mode == XR_ENVIRONMENT_BLEND_MODE_OPAQUE ? "OPAQUE"
                      : mode == XR_ENVIRONMENT_BLEND_MODE_ADDITIVE ? "ADDITIVE"
                      : mode == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND ? "ALPHA_BLEND"
                                                                     : "other");
    }
    {
        // The runtime's own name: GetRuntimePath() gives the module of the topmost layer when layers are loaded.
        XrInstanceProperties instanceProperties{XR_TYPE_INSTANCE_PROPERTIES};
        const bool known = XR_SUCCEEDED(xrGetInstanceProperties(instance, &instanceProperties));
        printf("\nOpenXR runtime: %s %u.%u.%u\n", known ? instanceProperties.runtimeName : "(unknown)",
            static_cast<unsigned>(XR_VERSION_MAJOR(instanceProperties.runtimeVersion)),
            static_cast<unsigned>(XR_VERSION_MINOR(instanceProperties.runtimeVersion)),
            static_cast<unsigned>(XR_VERSION_PATCH(instanceProperties.runtimeVersion)));
    }
    printf("Environment blend mode: %s\n",
        environmentBlendMode == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND
            ? "ALPHA_BLEND (masking available)"
            : "not ALPHA_BLEND - passthrough cutout will NOT work");
    if (environmentBlendMode != XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND) {
        printf(
            "    ALPHA_BLEND was not offered. Likely causes:\n"
            "    - the runtime has no video pass-through right now: check that Varjo Base / Varjo Home shows the\n"
            "      camera image (mixed reality) at all; if it doesn't, it is a Varjo Base or headset issue\n"
            "    - the active OpenXR runtime is not Varjo (see 'OpenXR runtime' above)\n"
            "    - another API layer lists only OPAQUE: rerun with DISABLE_<its name>=1 for each other layer\n");
    }
    if (std::find(environmentBlendModes.cbegin(), environmentBlendModes.cend(), environmentBlendMode) == environmentBlendModes.cend()) {
        printf("Environment blend mode appropriate for selected mr configuration is not supported\n");
        abort();
    }

    // xrGetSystemProperties
    XrSystemProperties systemProperties{XR_TYPE_SYSTEM_PROPERTIES};
    XrSystemFoveatedRenderingPropertiesVARJO foveatedRenderingProperties{XR_TYPE_SYSTEM_FOVEATED_RENDERING_PROPERTIES_VARJO};
    if (foveationExtensionEnabled) {
        systemProperties.next = &foveatedRenderingProperties;
    }

    XrSystemHandTrackingPropertiesEXT handTrackingProperties{XR_TYPE_SYSTEM_HAND_TRACKING_PROPERTIES_EXT};
    if (handTrackingEnabled) {
        handTrackingProperties.next = systemProperties.next;
        systemProperties.next = &handTrackingProperties;
    }

    XrSystemEyeGazeInteractionPropertiesEXT gazeInteractionProperties{XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT};
    if (gazeInteractionEnabled) {
        gazeInteractionProperties.next = systemProperties.next;
        systemProperties.next = &gazeInteractionProperties;
    }

    XrSystemMarkerTrackingPropertiesVARJO markerTrackingProperties{XR_TYPE_SYSTEM_MARKER_TRACKING_PROPERTIES_VARJO};
    markerTrackingProperties.supportsMarkerTracking = false;
    if (markersEnabled) {
        markerTrackingProperties.next = systemProperties.next;
        systemProperties.next = &markerTrackingProperties;
    }

    XRCHECK(xrGetSystemProperties(instance, systemId, &systemProperties));

    if (markersEnabled) {
        printf("Marker tracking supported: %s\n", markerTrackingProperties.supportsMarkerTracking ? "Yes" : "No");
    }
    markersEnabled = markerTrackingProperties.supportsMarkerTracking;

    uint32_t viewCount;
    XRCHECK(xrEnumerateViewConfigurationViews(instance, systemId, viewConfigType, 0, &viewCount, nullptr));
    std::vector<XrViewConfigurationView> configViews(viewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    XRCHECK(xrEnumerateViewConfigurationViews(instance, systemId, viewConfigType, viewCount, &viewCount, configViews.data()));

    const bool foveationSupported =
        foveationExtensionEnabled && foveatedRenderingProperties.supportsFoveatedRendering && viewConfigType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO;
    std::vector<XrViewConfigurationView> foveatedViews;
    if (foveationSupported) {
        std::vector<XrFoveatedViewConfigurationViewVARJO> requestFoveatedConfig{viewCount, {XR_TYPE_FOVEATED_VIEW_CONFIGURATION_VIEW_VARJO, nullptr, XR_TRUE}};
        foveatedViews = std::vector<XrViewConfigurationView>(viewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
        for (uint32_t i = 0; i < viewCount; i++) {
            foveatedViews[i].next = &requestFoveatedConfig[i];
        }
        XRCHECK(xrEnumerateViewConfigurationViews(instance, systemId, viewConfigType, viewCount, &viewCount, foveatedViews.data()));
    }

    std::vector<XrView> views(viewCount, {XR_TYPE_VIEW});

    std::unique_ptr<IRenderer> renderer;
    renderer = std::make_unique<D3D11Renderer>(instance, systemId, markersEnabled, noSrgb);

    // xrCreateSession
    XrSession session;
    XrSessionCreateInfo sessionCreateInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessionCreateInfo.next = static_cast<const XrBaseInStructure*>(renderer->getGraphicsBindings());
    sessionCreateInfo.systemId = systemId;
    XRCHECK(xrCreateSession(instance, &sessionCreateInfo, &session));


    // Spatial entities are handled by a helper class that wraps the functionality
    XrSpatialContextEXT spatialContext = XR_NULL_HANDLE;
    std::unique_ptr<SpatialEntityHelper> entityHelper = nullptr;
    if (spatialEntitiesEnabled) {
        XrSpace localSpace;
        XrReferenceSpaceCreateInfo localSpaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO, NULL};
        localSpaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        localSpaceInfo.poseInReferenceSpace = {{0, 0, 0, 1}, {0, 0, 0}};
        XRCHECK(xrCreateReferenceSpace(session, &localSpaceInfo, &localSpace));
        entityHelper = std::make_unique<SpatialEntityHelper>(instance, session, localSpace);
        spatialContext = entityHelper->createSpatialContext(true, useSpatialEntityMarkers);
    }

    // xrEnumerateSwapchainFormats
    uint32_t swapchainFormatCount;
    XRCHECK(xrEnumerateSwapchainFormats(session, 0, &swapchainFormatCount, nullptr));
    std::vector<int64_t> swapchainFormats(swapchainFormatCount);
    XRCHECK(xrEnumerateSwapchainFormats(session, static_cast<uint32_t>(swapchainFormats.size()), &swapchainFormatCount, swapchainFormats.data()));

    // TODO select texture format more dynamically
    if (std::find(swapchainFormats.cbegin(), swapchainFormats.cend(), renderer->getColorTextureFormat()) == swapchainFormats.cend()) {
        printf("Can't find %llu as a supported texture format", renderer->getColorTextureFormat());
        exit(0);
    }

    if (depthExtEnabled) {
        if (std::find(swapchainFormats.cbegin(), swapchainFormats.cend(), renderer->getDepthMapTextureFormat()) == swapchainFormats.cend()) {
            printf("Can't find %s as a supported texture format", "DXGI_FORMAT_D24_UNORM_S8_UINT");
            exit(0);
        }
    }

    PFN_xrSetMarkerTrackingVARJO xrSetMarkerTrackingVARJO = nullptr;
    PFN_xrSetMarkerTrackingTimeoutVARJO xrSetMarkerTrackingTimeoutVARJO = nullptr;
    PFN_xrSetMarkerTrackingPredictionVARJO xrSetMarkerTrackingPredictionVARJO = nullptr;
    PFN_xrCreateMarkerSpaceVARJO xrCreateMarkerSpaceVARJO = nullptr;
    PFN_xrGetMarkerSizeVARJO xrGetMarkerSizeVARJO = nullptr;
    if (markersEnabled) {
        LOAD_XR_FUNCTION(instance, xrSetMarkerTrackingVARJO);
        LOAD_XR_FUNCTION(instance, xrSetMarkerTrackingTimeoutVARJO);
        LOAD_XR_FUNCTION(instance, xrSetMarkerTrackingPredictionVARJO);
        LOAD_XR_FUNCTION(instance, xrCreateMarkerSpaceVARJO);
        LOAD_XR_FUNCTION(instance, xrGetMarkerSizeVARJO);
        XRCHECK(xrSetMarkerTrackingVARJO(session, true));
    }

    std::vector<SwapChain> swapchains;
    std::vector<SwapChain> depthSwapchains;

    printViewSizes(foveationSupported, configViews, foveatedViews);

    // Create initial swapchains using helper function
    if (!createSwapchainsForViews(session, configViews, foveatedViews, foveationSupported, depthExtEnabled, renderer.get(), swapchains, depthSwapchains)) {
        printf("FATAL: Failed to create initial swapchains\n");
        exit(-1);
    }

    XrPosef identity{};
    identity.orientation.w = 1;
    XrReferenceSpaceCreateInfo referenceSpaceCreateInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO, nullptr, XR_REFERENCE_SPACE_TYPE_LOCAL, identity};

    XrSpace appSpace;
    XRCHECK(xrCreateReferenceSpace(session, &referenceSpaceCreateInfo, &appSpace));

    // The head, located in appSpace to anchor the rig at the seated head position (SR-04).
    XrReferenceSpaceCreateInfo headSpaceCreateInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO, nullptr, XR_REFERENCE_SPACE_TYPE_VIEW, identity};
    XrSpace headSpace;
    XRCHECK(xrCreateReferenceSpace(session, &headSpaceCreateInfo, &headSpace));

#pragma endregion Boilerplate

#pragma region Hand Tracking

    PFN_xrCreateHandTrackerEXT xrCreateHandTrackerEXT = nullptr;
    std::array<XrHandTrackerEXT, 2> handTrackers = {nullptr, nullptr};

    PFN_xrLocateHandJointsEXT xrLocateHandJointsEXT = nullptr;

    if (handTrackingProperties.supportsHandTracking) {
        LOAD_XR_FUNCTION(instance, xrCreateHandTrackerEXT);

        for (size_t i = 0; i < handTrackers.size(); i++) {
            XrHandTrackerCreateInfoEXT handTrackerInfo{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
            XrHandEXT hand{i == 0 ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT};
            XrHandJointSetEXT handJoinSet{XR_HAND_JOINT_SET_DEFAULT_EXT};
            handTrackerInfo.hand = hand;
            handTrackerInfo.handJointSet = handJoinSet;

            XRCHECK(xrCreateHandTrackerEXT(session, &handTrackerInfo, &handTrackers[i]));
        }

        LOAD_XR_FUNCTION(instance, xrLocateHandJointsEXT);
    }

#pragma endregion Hand Tracking

#pragma region Hand Interactions
    struct HandInteraction{
        std::string hand; // left, right
        std::string component; // aim, grip, pinch etc
        std::string poseLocation; // /input/aim/pose
        std::string valueLocation; // /input/aim_activate_ext/value
        std::string readyLocation; // /input/aim_activate_ext/ready_ext
        XrPath subactionPath; // /user/hand/left

        XrAction pose{XR_NULL_HANDLE};
        XrSpace space{XR_NULL_HANDLE};
        XrAction value{XR_NULL_HANDLE};
        XrAction ready{XR_NULL_HANDLE};
    };

    std::vector<HandInteraction> handInteractions;
    if(handInteractionEnabled){
        handInteractions = {
            {"left", "aim", "/input/aim/pose", "/input/aim_activate_ext/value", "/input/aim_activate_ext/ready_ext", leftSubactionPath},
            {"left", "grip", "/input/grip/pose", "/input/grasp_ext/value", "/input/grasp_ext/ready_ext", leftSubactionPath},
            {"left", "pinch", "/input/pinch_ext/pose", "/input/pinch_ext/value", "/input/pinch_ext/ready_ext", leftSubactionPath},
            {"left", "poke", "/input/poke_ext/pose", "", "", leftSubactionPath},

            {"right","aim",  "/input/aim/pose", "/input/aim_activate_ext/value", "/input/aim_activate_ext/ready_ext", rightSubactionPath},
            {"right","grip", "/input/grip/pose", "/input/grasp_ext/value", "/input/grasp_ext/ready_ext", rightSubactionPath},
            {"right","pinch", "/input/pinch_ext/pose", "/input/pinch_ext/value", "/input/pinch_ext/ready_ext", rightSubactionPath},
            {"right","poke", "/input/poke_ext/pose", "", "", rightSubactionPath},
        };

        XrPath handInteractionProfilePath;
        XRCHECK(xrStringToPath(instance, "/interaction_profiles/ext/hand_interaction_ext", &handInteractionProfilePath));

        std::vector<XrActionSuggestedBinding> handInteractionBindings;

        XrActionCreateInfo actionInfo{XR_TYPE_ACTION_CREATE_INFO};
        actionInfo.countSubactionPaths = 1;
        for( HandInteraction& interaction :  handInteractions){
            const std::string subactionStr = "/user/hand/" + interaction.hand;
            actionInfo.subactionPaths = &interaction.subactionPath;
            XrPath actionPath {XR_NULL_PATH};

            actionInfo.actionType = XR_ACTION_TYPE_POSE_INPUT;            
            strcpy_s(actionInfo.actionName, (interaction.hand + "_hand_interaction_" + interaction.component +"_pose").c_str());
            strcpy_s(actionInfo.localizedActionName, actionInfo.actionName);
            XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &interaction.pose));            
            XRCHECK(xrStringToPath(instance, (subactionStr + interaction.poseLocation).c_str(), &actionPath));
            handInteractionBindings.emplace_back(XrActionSuggestedBinding{interaction.pose, actionPath});

            XrActionSpaceCreateInfo spaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
            spaceInfo.poseInActionSpace.orientation.w = 1.0f;
            spaceInfo.action = interaction.pose;
            XRCHECK(xrCreateActionSpace(session, &spaceInfo, &interaction.space));

            if(!interaction.valueLocation.empty()){
                actionInfo.actionType = XR_ACTION_TYPE_FLOAT_INPUT;
                strcpy_s(actionInfo.actionName, (interaction.hand + "_hand_interaction_" + interaction.component +"_value").c_str());
                strcpy_s(actionInfo.localizedActionName, actionInfo.actionName);
                XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &interaction.value));            
                XRCHECK(xrStringToPath(instance, (subactionStr + interaction.valueLocation).c_str(), &actionPath));
                handInteractionBindings.emplace_back(XrActionSuggestedBinding{interaction.value, actionPath});
            }

            if(!interaction.readyLocation.empty()){
                actionInfo.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
                strcpy_s(actionInfo.actionName, (interaction.hand + "_hand_interaction_" + interaction.component +"_ready").c_str());
                strcpy_s(actionInfo.localizedActionName, actionInfo.actionName);
                XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &interaction.ready));            
                XRCHECK(xrStringToPath(instance, (subactionStr + interaction.readyLocation).c_str(), &actionPath));
                handInteractionBindings.emplace_back(XrActionSuggestedBinding{interaction.ready, actionPath});
            }
        }

        XrInteractionProfileSuggestedBinding suggestedHandInteractionBindings{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        suggestedHandInteractionBindings.interactionProfile = handInteractionProfilePath;
        suggestedHandInteractionBindings.suggestedBindings = handInteractionBindings.data();
        suggestedHandInteractionBindings.countSuggestedBindings = static_cast<uint32_t>(handInteractionBindings.size());
        XRCHECK(xrSuggestInteractionProfileBindings(instance, &suggestedHandInteractionBindings));
    }

#pragma endregion Hand Interactions

    XrAction userIntentAction{};
    XrSpace gazeActionSpace{};
    XrSpace localReferenceSpace{};
    std::vector<XrActionSuggestedBinding> gazeBindings;

    if (gazeInteractionProperties.supportsEyeGazeInteraction) {
        XrActionCreateInfo actionGazeInfo{XR_TYPE_ACTION_CREATE_INFO};
        strcpy_s(actionGazeInfo.actionName, "user_intent");
        actionGazeInfo.actionType = XR_ACTION_TYPE_POSE_INPUT;
        strcpy_s(actionGazeInfo.localizedActionName, "User Intent");
        XRCHECK(xrCreateAction(gameplayActionSet, &actionGazeInfo, &userIntentAction));

        XrPath gazePosePath;
        XRCHECK(xrStringToPath(instance, "/user/eyes_ext/input/gaze_ext/pose", &gazePosePath));

        XrActionSuggestedBinding binding;
        binding.action = userIntentAction;
        binding.binding = gazePosePath;

        gazeBindings.push_back(binding);

        XrActionSpaceCreateInfo createActionSpaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        createActionSpaceInfo.action = userIntentAction;
        createActionSpaceInfo.poseInActionSpace.orientation.w = 1.0f;
        XRCHECK(xrCreateActionSpace(session, &createActionSpaceInfo, &gazeActionSpace));

        XrReferenceSpaceCreateInfo createReferenceSpaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        createReferenceSpaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        createReferenceSpaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
        XRCHECK(xrCreateReferenceSpace(session, &createReferenceSpaceInfo, &localReferenceSpace));
    }

#pragma region Foveated Rendering
    XrSpace renderGazeSpace;
    XrSpace viewSpace;

    if (foveationSupported) {
        XrReferenceSpaceCreateInfo createViewSpaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        createViewSpaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
        createViewSpaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
        XRCHECK(xrCreateReferenceSpace(session, &createViewSpaceInfo, &viewSpace));

        XrReferenceSpaceCreateInfo createReferenceSpaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        createReferenceSpaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_COMBINED_EYE_VARJO;
        createReferenceSpaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
        XRCHECK(xrCreateReferenceSpace(session, &createReferenceSpaceInfo, &renderGazeSpace));
    }
#pragma endregion Foveated Rendering

    if (!gazeBindings.empty()) {
        // Create suggested bindings
        XrPath eyeGazeInteractionProfilePath;
        XRCHECK(xrStringToPath(instance, "/interaction_profiles/ext/eye_gaze_interaction", &eyeGazeInteractionProfilePath));

        XrInteractionProfileSuggestedBinding suggestedGazeBindings{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        suggestedGazeBindings.interactionProfile = eyeGazeInteractionProfilePath;
        suggestedGazeBindings.suggestedBindings = gazeBindings.data();
        suggestedGazeBindings.countSuggestedBindings = static_cast<uint32_t>(gazeBindings.size());
        XRCHECK(xrSuggestInteractionProfileBindings(instance, &suggestedGazeBindings));
    }

    XrSessionBeginInfo sessionBeginInfo{XR_TYPE_SESSION_BEGIN_INFO};
    sessionBeginInfo.primaryViewConfigurationType = viewConfigType;
    XRCHECK(xrBeginSession(session, &sessionBeginInfo));

    XrSessionActionSetsAttachInfo attachInfo{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO, nullptr, 1, &gameplayActionSet};
    XRCHECK(xrAttachSessionActionSets(session, &attachInfo));

    if (environmentDepthEstimationEnabled) {
        XRCHECK(xrSetEnvironmentDepthEstimationVARJO(session, XR_TRUE));
    }

    std::unordered_map<uint64_t, XrSpace> markerSpaces;

    std::vector<Cube> cubes;
    float viewOffset = 1.f;
    bool enablePassthrough = true;

    RigCalibration rigCalibration(rigCalibrationPath);
    GestureRecognizer gestureRecognizer;
    rigCalibration.printHelp();
    renderer->setRigConfig(rigCalibration.config());
    rigCalibration.clearConfigDirty();

    const XrSessionState sessionState = XR_SESSION_STATE_VISIBLE;

    // Where the rig sits: the seated head pose (yaw only) from the first tracked frame, then
    // from each press of the recentre key. Until then, appSpace's origin.
    XrPosef seatedAnchor{};
    seatedAnchor.orientation.w = 1.0f;
    bool anchorSet = false;

    Key key;
    char rawKey = 0;
    while (rawKey = 0, key = gotKey(&rawKey), key != Quit) {
        if (!renderer->showWindow()) break;

        if (rawKey != 0) {
            rigCalibration.handleKey(rawKey);
        }

        if (viewOffsetAvailable && (key == ViewOffset)) {
            // toggle between offset values
            if (viewOffset == 0.f) {
                viewOffset = 1.f;
            } else {
                viewOffset = 0.f;
            }
            // note - this has an effect only is blend mode is ALPHA (XR3)
            XRCHECK(xrSetViewOffsetVARJO(session, viewOffset));
        }

        if (key == Passthrough) {
            enablePassthrough = enablePassthrough ? false : true;
        }

        cubes.clear();

        XrFrameWaitInfo frameWaitInfo{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState frameState{XR_TYPE_FRAME_STATE};
        XRCHECK(xrWaitFrame(session, &frameWaitInfo, &frameState));

        if (!anchorSet || key == Recentre) {
            XrSpaceLocation headLocation{XR_TYPE_SPACE_LOCATION};
            const XrSpaceLocationFlags needed = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            if (XR_SUCCEEDED(xrLocateSpace(headSpace, appSpace, frameState.predictedDisplayTime, &headLocation)) &&
                (headLocation.locationFlags & needed) == needed) {
                seatedAnchor = seatedAnchorFromHeadPose(headLocation.pose);
                anchorSet = true;
                printf("Recentred at (%.3f %.3f %.3f) yaw %.1f deg\n", seatedAnchor.position.x, seatedAnchor.position.y, seatedAnchor.position.z,
                    yawDegrees(seatedAnchor.orientation));
            } else if (key == Recentre) {
                printf("Recentre ignored: the head is not tracked\n");
            }
        }

        if (!isVisible(sessionState)) {
            continue;
        }

        if (spatialEntitiesEnabled) {
            if (key == CreateSpatialAnchor) {
                XrPosef initialPose = {{0, 0, 0, 1}, {0, 0, -1}};
                entityHelper->createAnchor(spatialContext, viewSpace, initialPose, frameState.predictedDisplayTime);
                std::printf("Spatial anchor created\n");
            } else if (key == DeleteSpatialAnchors) {
                entityHelper->destroyAnchors(spatialContext);
                std::printf("Spatial anchors deleted\n");
            }
            std::vector<XrPosef> anchorEntityPoses;
            std::vector<XrPosef> markerEntityPoses;
            entityHelper->getUpdatedPoses(spatialContext, frameState.predictedDisplayTime, anchorEntityPoses, markerEntityPoses);
            for (const auto& pose : anchorEntityPoses) {
                cubes.emplace_back(Cube{pose, 0.1f, 1.0f, false});
            }
            for (const auto& pose : markerEntityPoses) {
                cubes.emplace_back(Cube{pose, 0.2f, 1.0f, false});
            }
        }


        XrEventDataBuffer buffer{};
        while (xrPollEvent(instance, &buffer) == XR_SUCCESS) {
            switch (buffer.type) {
                case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED: {
                    XrInteractionProfileState interactionProfileState{XR_TYPE_INTERACTION_PROFILE_STATE};

                    std::vector topLevelPaths = {leftSubactionPath, rightSubactionPath};

                    printf("Interaction profile changed, new profiles:\n");
                    for (const XrPath topLevelPath : topLevelPaths) {
                        if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(session, topLevelPath, &interactionProfileState)) &&
                            interactionProfileState.interactionProfile != XR_NULL_PATH) {
                            printf("  Top level path: %s, interaction profile: %s\n", pathToString(instance, topLevelPath).c_str(),
                                pathToString(instance, interactionProfileState.interactionProfile).c_str());
                        }
                    }

                    break;
                }

                case XR_TYPE_EVENT_DATA_MARKER_TRACKING_UPDATE_VARJO: {
                    const auto& marker_update = *reinterpret_cast<XrEventDataMarkerTrackingUpdateVARJO*>(&buffer);
                    const auto id = marker_update.markerId;
                    // If marker appeared for the first time then set some settings and
                    // add it to collection
                    if (0 == markerSpaces.count(id)) {
                        XrMarkerSpaceCreateInfoVARJO spaceInfo;
                        spaceInfo.type = XR_TYPE_MARKER_SPACE_CREATE_INFO_VARJO;
                        spaceInfo.markerId = id;
                        spaceInfo.poseInMarkerSpace = XrPosef{0};
                        spaceInfo.poseInMarkerSpace.orientation.w = 1.0f;
                        XrSpace markerSpace;
                        // Set timeout
                        if (XR_SUCCESS != xrSetMarkerTrackingTimeoutVARJO(session, id, 2'000'000'000)) {
                            break;
                        }
                        // Enable prediction for markers with `odd` ids.
                        if (XR_SUCCESS != xrSetMarkerTrackingPredictionVARJO(session, id, id % 2)) {
                            break;
                        }
                        if (XR_SUCCESS != xrCreateMarkerSpaceVARJO(session, &spaceInfo, &markerSpace)) {
                            break;
                        }
                        XrExtent2Df markerSize;
                        if (XR_SUCCESS != xrGetMarkerSizeVARJO(session, id, &markerSize)) {
                            break;
                        }
                        markerSpaces[id] = markerSpace;
                        renderer->addMarker(id, XrPosef(), markerSize);
                        printf("Add marker: %llu\n", id);
                    }
                    if (marker_update.isActive) {
                        XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
                        if (XR_SUCCESS != xrLocateSpace(markerSpaces.at(id), appSpace, frameState.predictedDisplayTime, &location)) {
                            break;
                        }
                        renderer->updateMarkerPose(id, location.pose);
                    } else {
                        // Remove previously tracked marker
                        printf("Remove marker %llu\n", id);
                        markerSpaces.erase(id);
                        renderer->removeMarker(id);
                    }
                    break;
                }

                case XR_TYPE_EVENT_DATA_SPATIAL_DISCOVERY_RECOMMENDED_EXT: {
                    std::printf("Spatial discovery event received\n");
                    if (spatialEntitiesEnabled && useSpatialEntityMarkers) {
                        const XrEventDataSpatialDiscoveryRecommendedEXT& discoveryRecommendData =
                            *reinterpret_cast<XrEventDataSpatialDiscoveryRecommendedEXT*>(&buffer);
                        entityHelper->doSpatialDiscovery(spatialContext, frameState.predictedDisplayTime);
                        std::printf("Spatial discovery event processed\n");
                    }
                    break;
                }
            }
        }

#pragma region Actions
        const bool shouldLogControllersThisFrame = shouldLogControllersNow();
        XrActiveActionSet activeActionSet;
        activeActionSet.actionSet = gameplayActionSet;
        activeActionSet.subactionPath = XR_NULL_PATH;
        XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
        syncInfo.activeActionSets = &activeActionSet;
        syncInfo.countActiveActionSets = 1;
        XrResult syncResult{XR_SUCCESS};
        XRCHECK(syncResult = xrSyncActions(session, &syncInfo));

        if (handInteractionEnabled) {
            for (const HandInteraction& interaction : handInteractions) {
                XrActionStateGetInfo actionStateInfo{XR_TYPE_ACTION_STATE_GET_INFO};

                XrActionStateFloat valueState{XR_TYPE_ACTION_STATE_FLOAT};
                if (interaction.value != XR_NULL_HANDLE) {
                    actionStateInfo.action = interaction.value;
                    XRCHECK(xrGetActionStateFloat(session, &actionStateInfo, &valueState));
                }

                XrActionStateBoolean readyState{XR_TYPE_ACTION_STATE_BOOLEAN};
                if (interaction.ready != XR_NULL_HANDLE) {
                    actionStateInfo.action = interaction.ready;
                    XRCHECK(xrGetActionStateBoolean(session, &actionStateInfo, &readyState));
                }

                XrActionStatePose poseState{XR_TYPE_ACTION_STATE_POSE};
                if (interaction.pose != XR_NULL_HANDLE) {
                    actionStateInfo.action = interaction.pose;
                    XRCHECK(xrGetActionStatePose(session, &actionStateInfo, &poseState));
                }

                XrSpaceLocation spaceLocation{XR_TYPE_SPACE_LOCATION};
                XRCHECK(xrLocateSpace(interaction.space, appSpace, frameState.predictedDisplayTime, &spaceLocation));
                if ((spaceLocation.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0 &&
                    (spaceLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0) {
                    const auto& position = spaceLocation.pose.position;

                    float scale = 0.1f;
                    if (valueState.isActive) {
                        scale *= (1.f + valueState.currentState);
                    }

                    cubes.emplace_back(Cube{spaceLocation.pose, scale, 1.0f, false});
                }

                if (shouldLogControllersThisFrame) {
                    const auto position = spaceLocation.pose.position;
                    const auto oValid = (spaceLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0 ? "valid" : "";
                    const auto oTracked = (spaceLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) != 0 ? "tracked" : "";
                    const auto pValid = (spaceLocation.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0 ? "valid" : "";
                    const auto pTracked = (spaceLocation.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0 ? "tracked" : "";
                    printf("%s %s: %f, %f, %f orientation: {%s %s}, position: {%s %s} value: %f, ready: %s, active: %s, changed: %lld\n",
                        interaction.hand.c_str(), interaction.component.c_str(), position.x, position.y, position.z, oValid, oTracked, pValid, pTracked,
                        valueState.currentState, readyState.currentState ? "true" : "false", poseState.isActive ? "true" : "false", readyState.lastChangeTime);
                }
            }
        }

        if (gazeInteractionProperties.supportsEyeGazeInteraction) {
            XrActionStateGetInfo getGazeInfo{XR_TYPE_ACTION_STATE_GET_INFO};
            getGazeInfo.action = userIntentAction;
            XrActionStatePose gazePose{XR_TYPE_ACTION_STATE_POSE};
            XRCHECK(xrGetActionStatePose(session, &getGazeInfo, &gazePose));
            if (shouldLogControllersThisFrame && gazePose.isActive) {
                XrEyeGazeSampleTimeEXT eyeGazeSampleTime{XR_TYPE_EYE_GAZE_SAMPLE_TIME_EXT};
                XrSpaceLocation gazeLocation{XR_TYPE_SPACE_LOCATION, &eyeGazeSampleTime};
                xrLocateSpace(gazeActionSpace, localReferenceSpace, frameState.predictedDisplayTime, &gazeLocation);
                printf("Eye gaze direction %f, %f, %f, %f\n", gazeLocation.pose.orientation.w, gazeLocation.pose.orientation.x, gazeLocation.pose.orientation.y,
                    gazeLocation.pose.orientation.z);
            }
        }

#pragma endregion Actions

        if (handTrackingProperties.supportsHandTracking) {
            for (size_t i = 0; i < handTrackers.size(); i++) {
                XrHandJointsLocateInfoEXT handJointsLocateInfo{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
                XrHandJointLocationsEXT handLocations{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
                XrHandJointVelocitiesEXT handVelocities{XR_TYPE_HAND_JOINT_VELOCITIES_EXT};
                XrHandJointLocationEXT handLocation[XR_HAND_JOINT_COUNT_EXT];
                XrHandJointVelocityEXT handVelocity[XR_HAND_JOINT_COUNT_EXT];

                handLocations.jointLocations = handLocation;
                handLocations.jointCount = XR_HAND_JOINT_COUNT_EXT;
                handLocations.next = &handVelocities;
                handVelocities.jointVelocities = handVelocity;
                handVelocities.jointCount = XR_HAND_JOINT_COUNT_EXT;

                handJointsLocateInfo.baseSpace = localReferenceSpace;
                handJointsLocateInfo.time = frameState.predictedDisplayTime;

                XRCHECK(xrLocateHandJointsEXT(handTrackers[i], &handJointsLocateInfo, &handLocations));

                gestureRecognizer.update(i, handLocation, handLocations.isActive == XR_TRUE);

                if (handLocations.isActive) {
                    if (shouldLogControllersThisFrame) {
                        const auto& pos = handLocation[XR_HAND_JOINT_PALM_EXT].pose.position;
                        printf("%s hand palm postion tracked=%s (%f, %f, %f), rotation tracked=%s\n", i == 0 ? "Left" : "Right",
                            (handLocation[XR_HAND_JOINT_PALM_EXT].locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT ? "true" : "false"), pos.x, pos.y,
                            pos.z, (handLocation[XR_HAND_JOINT_PALM_EXT].locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT ? "true" : "false"));
                    }

                    for (size_t i = 0; i < handLocations.jointCount; i++) {
                        bool tracked = (handLocations.jointLocations[i].locationFlags &
                                           (XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT)) != 0;
                        cubes.emplace_back(handLocations.jointLocations[i].pose, 0.007f, tracked ? 1.0f : 0.0f, false);
                    }
                }
            }
        }

        // Hands are tracked in appSpace; the rig primitives live in the seated anchor's frame.
        GestureState gesturesInRig = gestureRecognizer.state();
        const XrPosef appToRig = invertPose(seatedAnchor);
        for (HandGesture& hand : gesturesInRig.hands) {
            hand.pinchPose = composePose(appToRig, hand.pinchPose);
        }
        rigCalibration.updateGestures(gesturesInRig);
        if (rigCalibration.configDirty()) {
            renderer->setRigConfig(rigCalibration.config());
            rigCalibration.clearConfigDirty();
        }
        // The renderer applies the calibrated rig pose, then this one: the seated anchor.
        RigState rigState = rigCalibration.makeState(0.0f);
        rigState.rigPose = composePose(seatedAnchor, rigState.rigPose);
        renderer->updateRigState(rigState);

        bool foveationActive = false;
        if (foveationSupported) {
            XrSpaceLocation renderGazeLocation{XR_TYPE_SPACE_LOCATION};
            XRCHECK(xrLocateSpace(renderGazeSpace, viewSpace, frameState.predictedDisplayTime, &renderGazeLocation));

            foveationActive = (renderGazeLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) != 0;
        }

        XrFrameBeginInfo frameBeginInfo{XR_TYPE_FRAME_BEGIN_INFO};
        XRCHECK(xrBeginFrame(session, &frameBeginInfo));

        std::vector<XrCompositionLayerProjectionView> projectionLayerViews;
        std::vector<XrCompositionLayerDepthInfoKHR> depthLayerViews;

        XrViewState viewState{XR_TYPE_VIEW_STATE};
        uint32_t viewCapacityInput = static_cast<uint32_t>(views.size());
        uint32_t viewCountOutput;

        XrViewLocateFoveatedRenderingVARJO foveatedLocateInfo{XR_TYPE_VIEW_LOCATE_FOVEATED_RENDERING_VARJO, nullptr, foveationActive};
        XrViewLocateInfo viewLocateInfo{XR_TYPE_VIEW_LOCATE_INFO, &foveatedLocateInfo};
        viewLocateInfo.viewConfigurationType = viewConfigType;
        viewLocateInfo.displayTime = frameState.predictedDisplayTime;
        viewLocateInfo.space = appSpace;

        XrResult res = xrLocateViews(session, &viewLocateInfo, &viewState, viewCapacityInput, &viewCountOutput, views.data());
        XRCHECK(res);
        if (XR_UNQUALIFIED_SUCCESS(res)) {
            projectionLayerViews.resize(viewCountOutput);
            depthLayerViews.resize(viewCountOutput);

            for (uint32_t i = 0; i < viewCountOutput; i++) {
                const SwapChain colorSwapchain = swapchains[i];
                XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                uint32_t swapchainImageIndex;
                XRCHECK(xrAcquireSwapchainImage(colorSwapchain.handle, &acquireInfo, &swapchainImageIndex));

                XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                waitInfo.timeout = XR_INFINITE_DURATION;
                XRCHECK(xrWaitSwapchainImage(colorSwapchain.handle, &waitInfo));

                projectionLayerViews[i] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
                projectionLayerViews[i].pose = views[i].pose;
                projectionLayerViews[i].fov = views[i].fov;
                projectionLayerViews[i].subImage.swapchain = colorSwapchain.handle;
                projectionLayerViews[i].subImage.imageRect.offset = {0, 0};
                const uint32_t subImageWidth = foveationActive ? foveatedViews[i].recommendedImageRectWidth : configViews[i].recommendedImageRectWidth;
                const uint32_t subImageHeight = foveationActive ? foveatedViews[i].recommendedImageRectHeight : configViews[i].recommendedImageRectHeight;
                projectionLayerViews[i].subImage.imageRect.extent = {static_cast<int32_t>(subImageWidth), static_cast<int32_t>(subImageHeight)};

                SwapChain depthSwapchain{};
                uint32_t depthSwapchainImageIndex = 0;
                if (depthExtEnabled) {
                    depthSwapchain = depthSwapchains[i];
                    depthLayerViews[i] = {XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR};
                    depthLayerViews[i].subImage = projectionLayerViews[i].subImage;
                    depthLayerViews[i].subImage.swapchain = depthSwapchain.handle;
                    depthLayerViews[i].minDepth = 0.0f;
                    depthLayerViews[i].maxDepth = 1.0f;
                    depthLayerViews[i].nearZ = renderer->nearZ;
                    depthLayerViews[i].farZ = renderer->farZ;

                    projectionLayerViews[i].next = &depthLayerViews[i];

                    XRCHECK(xrAcquireSwapchainImage(depthSwapchain.handle, &acquireInfo, &depthSwapchainImageIndex));
                    XRCHECK(xrWaitSwapchainImage(depthSwapchain.handle, &waitInfo));
                }

                renderer->render(
                    cubes, colorSwapchain.handle, depthSwapchain.handle, swapchainImageIndex, depthSwapchainImageIndex, projectionLayerViews[i]);

                if (i == 0) {
                    renderer->copyForWindow(colorSwapchain.handle, swapchainImageIndex);
                }

                XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                XRCHECK(xrReleaseSwapchainImage(colorSwapchain.handle, &releaseInfo));
                if (depthExtEnabled) {
                    XRCHECK(xrReleaseSwapchainImage(depthSwapchain.handle, &releaseInfo));
                }
            }
        }

        XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        XrCompositionLayerDepthTestVARJO depthTest{XR_TYPE_COMPOSITION_LAYER_DEPTH_TEST_VARJO, layer.next};
        if (depthTestEnabled) {
            depthTest.depthTestRangeNearZ = depthTestRangeEnabled ? 0.1f : 0.0f;
            depthTest.depthTestRangeFarZ = depthTestRangeEnabled ? 0.5f : HUGE_VALF;

            layer.next = &depthTest;
        }
        layer.space = appSpace;
        layer.viewCount = static_cast<uint32_t>(projectionLayerViews.size());
        layer.views = projectionLayerViews.data();
        layer.layerFlags =
            (enablePassthrough && environmentBlendMode == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND) ? XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT : 0;
        XrCompositionLayerBaseHeader* layers[] = {reinterpret_cast<XrCompositionLayerBaseHeader*>(&layer)};

        XrFrameEndInfo frameEndInfo{XR_TYPE_FRAME_END_INFO};
        frameEndInfo.displayTime = frameState.predictedDisplayTime;
        frameEndInfo.environmentBlendMode = environmentBlendMode;
        frameEndInfo.layerCount = 1;
        frameEndInfo.layers = layers;

        XRCHECK(xrEndFrame(session, &frameEndInfo));
    }

    XRCHECK(xrRequestExitSession(session));

    XrEventDataBuffer buffer{};
    while (xrPollEvent(instance, &buffer) == XR_SUCCESS) {
        if (buffer.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            XrEventDataSessionStateChanged* sessionStateChangedEvent = reinterpret_cast<XrEventDataSessionStateChanged*>(&buffer);
            if (sessionStateChangedEvent->state == XR_SESSION_STATE_EXITING) {
                break;
            }
        }
    }

    for (size_t i = 0; i < swapchains.size(); i++) {
        xrDestroySwapchain(swapchains[i].handle);
        if (depthExtEnabled) {
            xrDestroySwapchain(depthSwapchains[i].handle);
        }
    }

    if (handTrackingProperties.supportsHandTracking) {
        PFN_xrDestroyHandTrackerEXT xrDestroyHandTrackerEXT = nullptr;
        LOAD_XR_FUNCTION(instance, xrDestroyHandTrackerEXT);

        for (const auto& handTracker : handTrackers) {
            XRCHECK(xrDestroyHandTrackerEXT(handTracker));
        }
    }

    if (markersEnabled) {
        XRCHECK(xrSetMarkerTrackingVARJO(session, false));
    }
    if (spatialEntitiesEnabled && spatialContext != XR_NULL_HANDLE) {
        entityHelper->destroyContext(spatialContext);
    }

    XRCHECK(xrEndSession(session));
    XRCHECK(xrDestroySession(session));
    XRCHECK(xrDestroyInstance(instance));
    return 0;
}
