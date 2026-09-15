
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <iostream>
#include <limits>
#include <string>
#include <sstream>
#include <chrono>
#include <cstdio>
#include <cinttypes>
#include "OpenGLRenderer.hpp"
#include "D3D11Renderer.hpp"
#include "D3D12Renderer.hpp"
#include "Window.h"
#include "SpatialEntityHelpers.hpp"
#include "RigCalibration.hpp"
#include "HandGestures.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#ifdef USE_EXPERIMENTAL_API
#include <include_experimental/varjo_openxr_experimental.h>
#include <include_experimental/ext_view_configuration_views_change.h>
#endif

#ifdef USE_EYE_TRACKING_ANALYTICS_API_PREVIEW
// The XR_VARJO_eye_tracking_analytics API is in preview. For instructions on how to enable it,
// see https://developer.varjo.com/docs/openxr/eye-tracking
#include "varjo_eye_tracking_analytics.h"
#endif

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

enum class GraphicsAPI {
    D3D11,
    OpenGL,
    D3D12,
};

enum Key { NOOP, Quit, ViewOffset, Passthrough, EyeTrackingAnalytics, CreateSpatialAnchor, DeleteSpatialAnchors };

Key gotKey(char* rawChar = nullptr)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    INPUT_RECORD input;
    DWORD count = 0;
    while (GetNumberOfConsoleInputEvents(in, &count) && count > 0) {
        if (ReadConsoleInputA(in, &input, 1, &count) && count > 0 && input.EventType == KEY_EVENT && input.Event.KeyEvent.bKeyDown) {
            const char ascii = input.Event.KeyEvent.uChar.AsciiChar;
            if (rawChar) *rawChar = static_cast<char>(tolower(ascii));
            if (ascii == '\033') {
                printf("Quit requested.\n");
                return Quit;
            } else if (tolower(input.Event.KeyEvent.uChar.AsciiChar) == 'v') {
                return ViewOffset;
            } else if (tolower(input.Event.KeyEvent.uChar.AsciiChar) == 'p') {
                return Passthrough;
            } else if (tolower(input.Event.KeyEvent.uChar.AsciiChar) == 'e') {
                return EyeTrackingAnalytics;
            } else if (tolower(input.Event.KeyEvent.uChar.AsciiChar) == 'a') {
                return CreateSpatialAnchor;
            } else if (tolower(input.Event.KeyEvent.uChar.AsciiChar) == 'd') {
                return DeleteSpatialAnchors;
            }
        }
    }
    return NOOP;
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

void actionStateChanged(
    std::unordered_map<XrAction, std::unordered_map<XrPath, bool>>& changedMap, XrAction action, XrPath subactionPath, XrBool32 changedSinceLastSync)
{
    changedMap[action][subactionPath] |= (changedSinceLastSync == XR_TRUE);
}

bool didActionStateChange(std::unordered_map<XrAction, std::unordered_map<XrPath, bool>>& changedMap, XrAction action, XrPath subactionPath)
{
    bool& didChange = changedMap[action][subactionPath];
    const bool result = didChange;
    didChange = false;
    return result;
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

XrPosef getCubeXrPose(float x, float y, float z, float angle)
{
    XrPosef pose;
    pose.position.x = x;
    pose.position.y = y;
    pose.position.z = z;
    const glm::quat orientation = glm::quat(glm::vec3(0, angle, 0));
    pose.orientation.x = orientation.x;
    pose.orientation.y = orientation.y;
    pose.orientation.z = orientation.z;
    pose.orientation.w = orientation.w;
    return pose;
}

void cubeRayInLocalDirection(
    std::vector<Cube>& outCubes, glm::vec3 localDir, XrPosef origin, int numCubes = 10, float scale = 0.02f, float alpha = 1.f, bool includeOrigin = false)
{
    const glm::quat rot{origin.orientation.w, origin.orientation.x, origin.orientation.y, origin.orientation.z};
    const glm::vec3 pos = rot * localDir;

    for (int i = 0; i < numCubes; ++i) {
        if (i != 0 || !includeOrigin) {
            origin.position.x += pos.x;
            origin.position.y += pos.y;
            origin.position.z += pos.z;
        }

        outCubes.emplace_back(origin, scale, alpha, false);
    }
}

void cubeCoordinateAxis(std::vector<Cube>& outCubes, XrPosef origin, float scale = 0.02f, float alpha = 1.f)
{
    const int numCubes = 4;
    const float dist = 0.01f;
    cubeRayInLocalDirection(outCubes, {dist, 0.f, 0.f}, origin, numCubes, scale, alpha);
    cubeRayInLocalDirection(outCubes, {0.f, dist, 0.f}, origin, numCubes, scale, alpha);
    cubeRayInLocalDirection(outCubes, {0.f, 0.f, dist}, origin, numCubes, scale, alpha);
}

// Helper function to destroy swapchains
void destroySwapchains(const std::vector<SwapChain>& swapchains)
{
    for (const auto& swapchain : swapchains) {
        if (swapchain.handle != XR_NULL_HANDLE) {
            xrDestroySwapchain(swapchain.handle);
        }
    }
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
    const bool useDx12 = hasArgument(argc, argv, "--use-dx12");
    const bool useOpengl = hasArgument(argc, argv, "--use-opengl");
    const bool staticScene = hasArgument(argc, argv, "--static-scene");
    const bool mrDisabled = hasArgument(argc, argv, "--use-vr");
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

    if (useOpengl && useDx12) {
        printf("Please select only one renderer\n");
        exit(-1);
    }

    const GraphicsAPI graphicsAPI = useOpengl ? GraphicsAPI::OpenGL : useDx12 ? GraphicsAPI::D3D12 : GraphicsAPI::D3D11;

    //  xrCreateInstance
    std::vector<const char*> requiredExtensions;

    if (graphicsAPI == GraphicsAPI::D3D11) {
        if (hasExtension(extensions, XR_KHR_D3D11_ENABLE_EXTENSION_NAME)) {
            requiredExtensions.push_back(XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
        } else {
            printf(XR_KHR_D3D11_ENABLE_EXTENSION_NAME " extension not available\n");
            exit(-1);
        }
    } else if (graphicsAPI == GraphicsAPI::OpenGL) {
        if (hasExtension(extensions, XR_KHR_OPENGL_ENABLE_EXTENSION_NAME)) {
            requiredExtensions.push_back(XR_KHR_OPENGL_ENABLE_EXTENSION_NAME);
        } else {
            printf(XR_KHR_OPENGL_ENABLE_EXTENSION_NAME " extension not available\n");
            exit(-1);
        }
    } else if (graphicsAPI == GraphicsAPI::D3D12) {
        if (hasExtension(extensions, XR_KHR_D3D12_ENABLE_EXTENSION_NAME)) {
            requiredExtensions.push_back(XR_KHR_D3D12_ENABLE_EXTENSION_NAME);
        } else {
            printf(XR_KHR_D3D12_ENABLE_EXTENSION_NAME " extension not available\n");
            exit(-1);
        }
    } else {
        printf("Unsupported graphics API selected\n");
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

    bool palmPoseExtensionsEnabled = false;
    if (hasExtension(extensions, XR_EXT_PALM_POSE_EXTENSION_NAME)) {
        requiredExtensions.push_back(XR_EXT_PALM_POSE_EXTENSION_NAME);
        palmPoseExtensionsEnabled = true;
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
        if (mrDisabled) {
            printf("Please enable mr to use environment depth estimation\n");
            abort();
        } else if (!depthExtEnabled) {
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

    bool viveTrackersEnabled = false;
    if (hasExtension(extensions, XR_HTCX_VIVE_TRACKER_INTERACTION_EXTENSION_NAME)) {
        viveTrackersEnabled = true;
        requiredExtensions.push_back(XR_HTCX_VIVE_TRACKER_INTERACTION_EXTENSION_NAME);
    }

    bool viewOffsetAvailable = false;
    if (hasExtension(extensions, XR_VARJO_VIEW_OFFSET_EXTENSION_NAME)) {
        viewOffsetAvailable = true;
        requiredExtensions.push_back(XR_VARJO_VIEW_OFFSET_EXTENSION_NAME);
    }

    bool userPresenceEnabled = false;
    if (hasExtension(extensions, XR_EXT_USER_PRESENCE_EXTENSION_NAME)) {
        userPresenceEnabled = true;
        requiredExtensions.push_back(XR_EXT_USER_PRESENCE_EXTENSION_NAME);
    }

    bool varjoControllerInteractionEnabled = false;
    bool eyeFoveationEnabled = false;
    bool eyeTrackingAnalyticsEnabled = false;

#ifdef USE_EXPERIMENTAL_API
    if (hasExtension(extensions, XR_EXT_EYE_FOVEATION_EXTENSION_NAME)) {
        eyeFoveationEnabled = true;
        requiredExtensions.push_back(XR_EXT_EYE_FOVEATION_EXTENSION_NAME);
    }
#endif

#ifdef USE_EYE_TRACKING_ANALYTICS_API_PREVIEW
    if (hasExtension(extensions, XR_VARJO_EYE_TRACKING_ANALYTICS_EXTENSION_NAME)) {
        eyeTrackingAnalyticsEnabled = true;
        requiredExtensions.push_back(XR_VARJO_EYE_TRACKING_ANALYTICS_EXTENSION_NAME);
    }
#endif

#ifdef USE_EXPERIMENTAL_API
    bool dynamicViewsEnabled = false;
    if (hasExtension(extensions, XR_EXT_VIEW_CONFIGURATION_VIEWS_CHANGE_EXTENSION_NAME)) {
        dynamicViewsEnabled = true;
        requiredExtensions.push_back(XR_EXT_VIEW_CONFIGURATION_VIEWS_CHANGE_EXTENSION_NAME);
    }
#endif

    if (hasExtension(extensions, XR_VARJO_XR4_CONTROLLER_INTERACTION_EXTENSION_NAME)) {
        varjoControllerInteractionEnabled = true;
        requiredExtensions.push_back(XR_VARJO_XR4_CONTROLLER_INTERACTION_EXTENSION_NAME);
    }

    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    createInfo.next = nullptr;
    createInfo.enabledExtensionCount = static_cast<uint32_t>(requiredExtensions.size());
    createInfo.enabledExtensionNames = requiredExtensions.data();

    strcpy_s(createInfo.applicationInfo.applicationName, "SimRacingXR");
    createInfo.applicationInfo.apiVersion = useOpenXR11 ? XR_MAKE_VERSION(1, 1, 0) : XR_MAKE_VERSION(1, 0, 0);

    XrInstance instance;
    XRCHECK(xrCreateInstance(&createInfo, &instance));

    {
        const std::string title = "Varjo SimRacingXR running on " + GetRuntimePath(instance) + " runtime";
        SetConsoleTitle(title.c_str());
    }

    PFN_xrEnumerateViveTrackerPathsHTCX xrEnumerateViveTrackerPathsHTCX = nullptr;
    std::vector<XrViveTrackerPathsHTCX> activeTrackers;
    if (viveTrackersEnabled) {
        LOAD_XR_FUNCTION(instance, xrEnumerateViveTrackerPathsHTCX);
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
    std::array<XrPath, 2> handSubactionPaths{leftSubactionPath, rightSubactionPath};

    // Create an input action for gripping objects with the left and right hands.
    XrActionCreateInfo actionInfo{XR_TYPE_ACTION_CREATE_INFO};

    // action_type_vector1f
    actionInfo.actionType = XR_ACTION_TYPE_FLOAT_INPUT;
    strcpy_s(actionInfo.actionName, "grip_object");
    strcpy_s(actionInfo.localizedActionName, "Grip Object");
    actionInfo.countSubactionPaths = static_cast<uint32_t>(handSubactionPaths.size());
    actionInfo.subactionPaths = handSubactionPaths.data();
    XrAction gripAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &gripAction));

    strcpy_s(actionInfo.actionName, "trigger_value");
    strcpy_s(actionInfo.localizedActionName, "trigger_value");
    XrAction triggerValueAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &triggerValueAction));

    strcpy_s(actionInfo.actionName, "joystick_x");
    strcpy_s(actionInfo.localizedActionName, "joystick_x");
    XrAction thumbstickXAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &thumbstickXAction));

    strcpy_s(actionInfo.actionName, "joystick_y");
    strcpy_s(actionInfo.localizedActionName, "joystick_y");
    XrAction thumbstickYAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &thumbstickYAction));

    // action_type_vector2f
    actionInfo.actionType = XR_ACTION_TYPE_VECTOR2F_INPUT;
    strcpy_s(actionInfo.actionName, "joystick");
    strcpy_s(actionInfo.localizedActionName, "joystick");
    actionInfo.countSubactionPaths = static_cast<uint32_t>(handSubactionPaths.size());
    actionInfo.subactionPaths = handSubactionPaths.data();
    XrAction thumbstickAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &thumbstickAction));

    // action_type_boolean
    actionInfo.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
    strcpy_s(actionInfo.actionName, "select");
    strcpy_s(actionInfo.localizedActionName, "Select");
    actionInfo.countSubactionPaths = static_cast<uint32_t>(handSubactionPaths.size());
    actionInfo.subactionPaths = handSubactionPaths.data();
    XrAction aAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &aAction));

    strcpy_s(actionInfo.actionName, "deselect");
    strcpy_s(actionInfo.localizedActionName, "Deselect");
    actionInfo.countSubactionPaths = static_cast<uint32_t>(handSubactionPaths.size());
    actionInfo.subactionPaths = handSubactionPaths.data();
    XrAction bAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &bAction));

    strcpy_s(actionInfo.actionName, "track_touch");
    strcpy_s(actionInfo.localizedActionName, "track_touch");
    actionInfo.countSubactionPaths = static_cast<uint32_t>(handSubactionPaths.size());
    actionInfo.subactionPaths = handSubactionPaths.data();
    XrAction trackTouchAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &trackTouchAction));

    strcpy_s(actionInfo.actionName, "track_click");
    strcpy_s(actionInfo.localizedActionName, "track_click");
    actionInfo.countSubactionPaths = static_cast<uint32_t>(handSubactionPaths.size());
    actionInfo.subactionPaths = handSubactionPaths.data();
    XrAction trackClickAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &trackClickAction));

    strcpy_s(actionInfo.actionName, "trigger");
    strcpy_s(actionInfo.localizedActionName, "trigger");
    XrAction triggerAction;
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &triggerAction));

    // action_type_pose
    actionInfo.actionType = XR_ACTION_TYPE_POSE_INPUT;
    actionInfo.countSubactionPaths = static_cast<uint32_t>(handSubactionPaths.size());
    actionInfo.subactionPaths = handSubactionPaths.data();
    XrAction gripPoseAction, palmPoseAction, aimPoseAction;

    strcpy_s(actionInfo.actionName, "grip_pose");
    strcpy_s(actionInfo.localizedActionName, "grip_pose");
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &gripPoseAction));

    strcpy_s(actionInfo.actionName, "palm_pose_ext");
    strcpy_s(actionInfo.localizedActionName, "palm_pose_ext");
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &palmPoseAction));

    strcpy_s(actionInfo.actionName, "aim_pose");
    strcpy_s(actionInfo.localizedActionName, "aim_pose");
    XRCHECK(xrCreateAction(gameplayActionSet, &actionInfo, &aimPoseAction));

    XrPath aButtonClickLeft, aButtonClickRight;
    XrPath bButtonClickLeft, bButtonClickRight;
    XrPath gripPoseLeft, gripPoseRight;
    XrPath gripValueLeft, gripValueRight;
    XrPath gripForceLeft, gripForceRight;
    XrPath triggerClickLeft, triggerClickRight;
    XrPath triggerValueLeft, triggerValueRight;
    XrPath thumbstickXLeft, thumbstickXRight;
    XrPath thumbstickYLeft, thumbstickYRight;
    XrPath thumbstickLeft, thumbstickRight;
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/a/click", &aButtonClickLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/a/click", &aButtonClickRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/b/click", &bButtonClickLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/b/click", &bButtonClickRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/trigger/click", &triggerClickLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/trigger/click", &triggerClickRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/trigger/value", &triggerValueLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/trigger/value", &triggerValueRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/grip/pose", &gripPoseLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/grip/pose", &gripPoseRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/squeeze/value", &gripValueLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/squeeze/value", &gripValueRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/squeeze/force", &gripForceLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/squeeze/force", &gripForceRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/thumbstick/x", &thumbstickXLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/thumbstick/x", &thumbstickXRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/thumbstick/y", &thumbstickYLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/thumbstick/y", &thumbstickYRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/thumbstick", &thumbstickLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/thumbstick", &thumbstickRight));

    XrPath gripClickLeft, gripClickRight;
    XrPath menuClickLeft, menuClickRight;
    XrPath trackpadClickLeft, trackpadClickRight;
    XrPath trackpadTouchLeft, trackpadTouchRight;
    XrPath trackpadXLeft, trackpadXRight;
    XrPath trackpadYLeft, trackpadYRight;
    XrPath trackpadLeft, trackpadRight;
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/squeeze/click", &gripClickLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/squeeze/click", &gripClickRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/menu/click", &menuClickLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/menu/click", &menuClickRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/trackpad/click", &trackpadClickLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/trackpad/click", &trackpadClickRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/trackpad/touch", &trackpadTouchLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/trackpad/touch", &trackpadTouchRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/trackpad/x", &trackpadXLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/trackpad/x", &trackpadXRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/trackpad/y", &trackpadYLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/trackpad/y", &trackpadYRight));
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/trackpad", &trackpadLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/trackpad", &trackpadRight));

    XrPath selectClickLeft, selectClickRight;
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/select/click", &selectClickLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/select/click", &selectClickRight));

    XrPath aimPoseLeft, aimPoseRight;
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/aim/pose", &aimPoseLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/aim/pose", &aimPoseRight));

    XrPath palmExtPoseLeft, palmExtPoseRight;
    XRCHECK(xrStringToPath(instance, "/user/hand/left/input/palm_ext/pose", &palmExtPoseLeft));
    XRCHECK(xrStringToPath(instance, "/user/hand/right/input/palm_ext/pose", &palmExtPoseRight));

    XrPath varjoControllerInteractionProfilePath;
    XRCHECK(xrStringToPath(instance, "/interaction_profiles/varjo/xr-4_controller", &varjoControllerInteractionProfilePath));

    XrPath knucklesInteractionProfilePath;
    XRCHECK(xrStringToPath(instance, "/interaction_profiles/valve/index_controller", &knucklesInteractionProfilePath));

    XrPath viveControllerInteractionProfilePath;
    XRCHECK(xrStringToPath(instance, "/interaction_profiles/htc/vive_controller", &viveControllerInteractionProfilePath));

    XrPath simpleControllerInteractionProfilePath;
    XRCHECK(xrStringToPath(instance, "/interaction_profiles/khr/simple_controller", &simpleControllerInteractionProfilePath));

    // clang-format off
    std::vector<XrActionSuggestedBinding> varjoControllerBindings{{
        {aAction, aButtonClickLeft},
        {aAction, aButtonClickRight},
        {bAction, bButtonClickLeft},
        {bAction, bButtonClickRight},
        {gripPoseAction, gripPoseLeft},
        {gripPoseAction, gripPoseRight},
        {aimPoseAction, aimPoseLeft},
        {aimPoseAction, aimPoseRight},
        {gripAction, gripValueLeft},
        {gripAction, gripValueRight},
        {triggerValueAction, triggerValueLeft},
        {triggerValueAction, triggerValueRight},
        {thumbstickXAction, thumbstickXLeft},
        {thumbstickXAction, thumbstickXRight},
        {thumbstickYAction, thumbstickYLeft},
        {thumbstickYAction, thumbstickYRight},
        {thumbstickAction, thumbstickLeft},
        {thumbstickAction, thumbstickRight}
    }};

    std::vector<XrActionSuggestedBinding> knucklesBindings{{
        {aAction, aButtonClickLeft},
        {aAction, aButtonClickRight},
        {bAction, bButtonClickLeft},
        {bAction, bButtonClickRight},
        {gripPoseAction, gripPoseLeft},
        {gripPoseAction, gripPoseRight},
        {aimPoseAction, aimPoseLeft},
        {aimPoseAction, aimPoseRight},
        {gripAction, gripValueLeft},
        {gripAction, gripValueRight},
        {triggerAction, triggerClickLeft},
        {triggerAction, triggerClickRight},
        {triggerValueAction, triggerValueLeft},
        {triggerValueAction, triggerValueRight},
        {thumbstickXAction, thumbstickXLeft},
        {thumbstickXAction, thumbstickXRight},
        {thumbstickYAction, thumbstickYLeft},
        {thumbstickYAction, thumbstickYRight},
        {thumbstickAction, thumbstickLeft},
        {thumbstickAction, thumbstickRight}
    }};

    std::vector<XrActionSuggestedBinding> viveControllerBindings{{
        {aAction, gripClickLeft},
        {aAction, gripClickRight},
        {bAction, menuClickLeft},
        {bAction, menuClickRight},
        {triggerAction, triggerClickLeft},
        {triggerAction, triggerClickRight},
        {trackClickAction, trackpadClickLeft},
        {trackClickAction, trackpadClickRight},
        {trackTouchAction, trackpadTouchLeft},
        {trackTouchAction, trackpadTouchRight},
        {triggerValueAction, triggerValueLeft},
        {triggerValueAction, triggerValueRight},
        {thumbstickXAction, trackpadXLeft},
        {thumbstickXAction, trackpadXRight},
        {thumbstickYAction, trackpadYLeft},
        {thumbstickYAction, trackpadYRight},
        {gripPoseAction, gripPoseLeft},
        {gripPoseAction, gripPoseRight},
        {aimPoseAction, aimPoseLeft},
        {aimPoseAction, aimPoseRight},
        {thumbstickAction, trackpadLeft},
        {thumbstickAction, trackpadRight},
    }};

    std::vector<XrActionSuggestedBinding> simpleControllerBindings {{
        {aAction, selectClickLeft},
        {aAction, selectClickRight},
        {bAction, menuClickLeft},
        {bAction, menuClickRight},
        {gripPoseAction, gripPoseLeft},
        {gripPoseAction, gripPoseRight},
        {aimPoseAction, aimPoseLeft},
        {aimPoseAction, aimPoseRight},
    }};

    if(palmPoseExtensionsEnabled)
    {
        varjoControllerBindings.emplace_back(XrActionSuggestedBinding{palmPoseAction, palmExtPoseLeft});
        varjoControllerBindings.emplace_back(XrActionSuggestedBinding{palmPoseAction, palmExtPoseRight});

        knucklesBindings.emplace_back(XrActionSuggestedBinding{palmPoseAction, palmExtPoseLeft});
        knucklesBindings.emplace_back(XrActionSuggestedBinding{palmPoseAction, palmExtPoseRight});

        viveControllerBindings.emplace_back(XrActionSuggestedBinding{palmPoseAction, palmExtPoseLeft});
        viveControllerBindings.emplace_back(XrActionSuggestedBinding{palmPoseAction, palmExtPoseRight});

        simpleControllerBindings.emplace_back(XrActionSuggestedBinding{palmPoseAction, palmExtPoseLeft});
        simpleControllerBindings.emplace_back(XrActionSuggestedBinding{palmPoseAction, palmExtPoseRight});
    }

    // clang-format on
    XrInteractionProfileSuggestedBinding suggestedBindings{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggestedBindings.interactionProfile = knucklesInteractionProfilePath;
    suggestedBindings.suggestedBindings = &knucklesBindings[0];
    suggestedBindings.countSuggestedBindings = static_cast<uint32_t>(knucklesBindings.size());
    XrResult res = xrSuggestInteractionProfileBindings(instance, &suggestedBindings);

    suggestedBindings.interactionProfile = viveControllerInteractionProfilePath;
    suggestedBindings.suggestedBindings = &viveControllerBindings[0];
    suggestedBindings.countSuggestedBindings = static_cast<uint32_t>(viveControllerBindings.size());
    res = xrSuggestInteractionProfileBindings(instance, &suggestedBindings);

    suggestedBindings.interactionProfile = simpleControllerInteractionProfilePath;
    suggestedBindings.suggestedBindings = &simpleControllerBindings[0];
    suggestedBindings.countSuggestedBindings = static_cast<uint32_t>(simpleControllerBindings.size());
    res = xrSuggestInteractionProfileBindings(instance, &suggestedBindings);

    if (varjoControllerInteractionEnabled) {
        suggestedBindings.interactionProfile = varjoControllerInteractionProfilePath;
        suggestedBindings.suggestedBindings = &varjoControllerBindings[0];
        suggestedBindings.countSuggestedBindings = static_cast<uint32_t>(varjoControllerBindings.size());
        res = xrSuggestInteractionProfileBindings(instance, &suggestedBindings);
    }

#pragma region Vive Tracker
    struct ViveTrackerAction {
        std::string rolePath;
        XrAction triggerClick{XR_NULL_HANDLE};
        XrAction triggerValue{XR_NULL_HANDLE};
        XrAction menuClick{XR_NULL_HANDLE};
        XrAction gripPose{XR_NULL_HANDLE};
        XrSpace space{XR_NULL_HANDLE};
    };

    // clang-format off
    std::vector<ViveTrackerAction> viveTrackerActionSpaces ={
        {"/user/vive_tracker_htcx/role/handheld_object"},
        {"/user/vive_tracker_htcx/role/left_foot"},
        {"/user/vive_tracker_htcx/role/right_foot"},
        {"/user/vive_tracker_htcx/role/left_shoulder"},
        {"/user/vive_tracker_htcx/role/right_shoulder"},
        {"/user/vive_tracker_htcx/role/left_elbow"},
        {"/user/vive_tracker_htcx/role/right_elbow"},
        {"/user/vive_tracker_htcx/role/left_knee"},
        {"/user/vive_tracker_htcx/role/right_knee"},
        {"/user/vive_tracker_htcx/role/left_wrist"},
        {"/user/vive_tracker_htcx/role/right_wrist"},
        {"/user/vive_tracker_htcx/role/left_ankle"},
        {"/user/vive_tracker_htcx/role/right_ankle"},
        {"/user/vive_tracker_htcx/role/waist"},
        {"/user/vive_tracker_htcx/role/chest"},
        {"/user/vive_tracker_htcx/role/camera"},
        {"/user/vive_tracker_htcx/role/keyboard"}
    };
    // clang-format on

    if (viveTrackersEnabled) {
        XrPath viveTrackerInteractionProfilePath{XR_NULL_PATH};
        XRCHECK(xrStringToPath(instance, "/interaction_profiles/htc/vive_tracker_htcx", &viveTrackerInteractionProfilePath));

        std::vector<XrActionSuggestedBinding> suggestedBindings;

        for (ViveTrackerAction& tracker : viveTrackerActionSpaces) {
            // tracker.space is initialized later when XrSession was created
            const std::string roleName = tracker.rolePath.substr(tracker.rolePath.find_last_of('/') + 1);
            XrPath rolePath{XR_NULL_PATH};
            XRCHECK(xrStringToPath(instance, tracker.rolePath.c_str(), &rolePath));

            XrActionCreateInfo actionCreateInfo{XR_TYPE_ACTION_CREATE_INFO};
            actionCreateInfo.subactionPaths = &rolePath;
            actionCreateInfo.countSubactionPaths = 1;

            strcpy_s(actionCreateInfo.actionName, (roleName + "_tracker_grip_pose").c_str());
            strcpy_s(actionCreateInfo.localizedActionName, (roleName + " Tracker Grip Pose").c_str());
            actionCreateInfo.actionType = XR_ACTION_TYPE_POSE_INPUT;
            XRCHECK(xrCreateAction(gameplayActionSet, &actionCreateInfo, &tracker.gripPose));
            XrPath gripPosePath{XR_NULL_PATH};
            XRCHECK(xrStringToPath(instance, (tracker.rolePath + "/input/grip/pose").c_str(), &gripPosePath));
            suggestedBindings.emplace_back(XrActionSuggestedBinding{tracker.gripPose, gripPosePath});

            strcpy_s(actionCreateInfo.actionName, (roleName + "_tracker_menu_click").c_str());
            strcpy_s(actionCreateInfo.localizedActionName, (roleName + " Tracker Menu Click").c_str());
            actionCreateInfo.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
            XRCHECK(xrCreateAction(gameplayActionSet, &actionCreateInfo, &tracker.menuClick));
            XrPath menuClickPath{XR_NULL_PATH};
            XRCHECK(xrStringToPath(instance, (tracker.rolePath + "/input/menu/click").c_str(), &menuClickPath));
            suggestedBindings.emplace_back(XrActionSuggestedBinding{tracker.menuClick, menuClickPath});

            strcpy_s(actionCreateInfo.actionName, (roleName + "_tracker_trigger_click").c_str());
            strcpy_s(actionCreateInfo.localizedActionName, (roleName + " Tracker Trigger Click").c_str());
            actionCreateInfo.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
            XRCHECK(xrCreateAction(gameplayActionSet, &actionCreateInfo, &tracker.triggerClick));
            XrPath triggerClickPath{XR_NULL_PATH};
            XRCHECK(xrStringToPath(instance, (tracker.rolePath + "/input/trigger/click").c_str(), &triggerClickPath));
            suggestedBindings.emplace_back(XrActionSuggestedBinding{tracker.triggerClick, triggerClickPath});

            strcpy_s(actionCreateInfo.actionName, (roleName + "_tracker_trigger_value").c_str());
            strcpy_s(actionCreateInfo.localizedActionName, (roleName + " Tracker Trigger Value").c_str());
            actionCreateInfo.actionType = XR_ACTION_TYPE_FLOAT_INPUT;
            XRCHECK(xrCreateAction(gameplayActionSet, &actionCreateInfo, &tracker.triggerValue));
            XrPath triggerValuePath{XR_NULL_PATH};
            XRCHECK(xrStringToPath(instance, (tracker.rolePath + "/input/trigger/value").c_str(), &triggerValuePath));
            suggestedBindings.emplace_back(XrActionSuggestedBinding{tracker.triggerValue, triggerValuePath});
        }

        XrInteractionProfileSuggestedBinding profileSuggBindings{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        profileSuggBindings.interactionProfile = viveTrackerInteractionProfilePath;
        profileSuggBindings.suggestedBindings = suggestedBindings.data();
        profileSuggBindings.countSuggestedBindings = static_cast<uint32_t>(suggestedBindings.size());

        const XrResult xrRes = xrSuggestInteractionProfileBindings(instance, &profileSuggBindings);
        XRCHECK(xrRes);
    }  //! viveTrackersEnabled

#pragma endregion Vive Tracker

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
    XrEnvironmentBlendMode environmentBlendMode = mrDisabled ? XR_ENVIRONMENT_BLEND_MODE_OPAQUE : environmentBlendModes[0];
    if (!mrDisabled && std::find(environmentBlendModes.cbegin(), environmentBlendModes.cend(), XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND) != environmentBlendModes.cend()) {
        environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
    }
    printf("Environment blend mode: %s\n",
        environmentBlendMode == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND
            ? "ALPHA_BLEND (masking available)"
            : "not ALPHA_BLEND - passthrough cutout will NOT work");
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

    XrSystemUserPresencePropertiesEXT userPresenceProperties{XR_TYPE_SYSTEM_USER_PRESENCE_PROPERTIES_EXT};
    if (userPresenceEnabled) {
        userPresenceProperties.next = systemProperties.next;
        systemProperties.next = &userPresenceProperties;
    }

#ifdef USE_EXPERIMENTAL_API
    XrSystemEyeFoveationPropertiesEXT eyeFoveationProperties{XR_TYPE_SYSTEM_EYE_FOVEATION_PROPERTIES_EXT};
    if (eyeFoveationEnabled) {
        eyeFoveationProperties.next = systemProperties.next;
        systemProperties.next = &eyeFoveationProperties;
    }
#endif

#ifdef USE_EYE_TRACKING_ANALYTICS_API_PREVIEW
    XrSystemEyeTrackingAnalyticsPropertiesVARJO eyeTrackingAnalyticsProperties{XR_TYPE_SYSTEM_EYE_TRACKING_ANALYTICS_PROPERTIES_VARJO};
    if (eyeTrackingAnalyticsEnabled) {
        eyeTrackingAnalyticsProperties.next = systemProperties.next;
        systemProperties.next = &eyeTrackingAnalyticsProperties;
    }
#endif

    XRCHECK(xrGetSystemProperties(instance, systemId, &systemProperties));

#ifdef USE_EXPERIMENTAL_API
    bool supportsDynamicViews = false;
    if (dynamicViewsEnabled) {
        XrSystemViewConfigurationViewsPropertiesEXT dynamicViewsProperties{XR_TYPE_SYSTEM_VIEW_CONFIGURATION_VIEWS_PROPERTIES_EXT};
        XrSystemProperties systemPropertiesChain{XR_TYPE_SYSTEM_PROPERTIES};
        systemPropertiesChain.next = &dynamicViewsProperties;
        XRCHECK(xrGetSystemProperties(instance, systemId, &systemPropertiesChain));
        supportsDynamicViews = dynamicViewsProperties.supportsDynamicViews == XR_TRUE;

        printf("Dynamic view configuration changes: %s\n", supportsDynamicViews ? "SUPPORTED" : "NOT SUPPORTED");
    }
#endif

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
#ifdef USE_EXPERIMENTAL_API
    std::vector<XrViewFoveaMappingInfoEXT> viewsFoveation(viewCount, {XR_TYPE_VIEW_FOVEA_MAPPING_INFO_EXT});
    if (eyeFoveationEnabled && eyeFoveationProperties.supportsEyeFoveation) {
        for (uint32_t i = 0; i < viewCount; i++) {
            views[i].next = &viewsFoveation[i];
        }
    }
#endif

    std::unique_ptr<IRenderer> renderer;
    if (graphicsAPI == GraphicsAPI::D3D11) {
        renderer = std::make_unique<D3D11Renderer>(instance, systemId, markersEnabled, noSrgb);
    } else if (graphicsAPI == GraphicsAPI::OpenGL) {
        renderer = std::make_unique<OpenGLRenderer>(instance, systemId, noSrgb);
    } else if (graphicsAPI == GraphicsAPI::D3D12) {
        renderer = std::make_unique<D3D12Renderer>(instance, systemId, noSrgb);
    } else {
        printf("Unsupported graphics API selected\n");
        exit(-1);
    }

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

#ifdef USE_EYE_TRACKING_ANALYTICS_API_PREVIEW
    if (eyeTrackingAnalyticsEnabled && !eyeTrackingAnalyticsProperties.supportsEyeTrackingAnalytics) {
        eyeTrackingAnalyticsEnabled = false;
    }

    PFN_xrCreateEyeTrackerVARJO xrCreateEyeTrackerVARJO = nullptr;
    PFN_xrDestroyEyeTrackerVARJO xrDestroyEyeTrackerVARJO = nullptr;
    PFN_xrGetEyeTrackingAnalyticsDataVARJO xrGetEyeTrackingAnalyticsDataVARJO = nullptr;
    if (eyeTrackingAnalyticsEnabled) {
        LOAD_XR_FUNCTION(instance, xrCreateEyeTrackerVARJO);
        LOAD_XR_FUNCTION(instance, xrDestroyEyeTrackerVARJO);
        LOAD_XR_FUNCTION(instance, xrGetEyeTrackingAnalyticsDataVARJO);
    }

    XrEyeTrackerVARJO eyeAnalyticsTracker;
    if (eyeTrackingAnalyticsEnabled) {
        XrEyeTrackerCreateInfoVARJO createInfo{XR_TYPE_EYE_TRACKER_CREATE_INFO_VARJO};
        const XrResult result = xrCreateEyeTrackerVARJO(session, &createInfo, &eyeAnalyticsTracker);
        if (result == XR_ERROR_PERMISSION_DENIED_VARJO) {
            printf("Eye tracking analytics not allowed, disabling\n");
            eyeTrackingAnalyticsEnabled = false;
        } else {
            XRCHECK(result);
        }
    }
#endif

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
            printf("Can't find %s as a supported texture format", useOpengl ? "GL_DEPTH24_STENCIL8" : "DXGI_FORMAT_D24_UNORM_S8_UINT");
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

    ///
    uint32_t spaceCount;
    XRCHECK(xrEnumerateReferenceSpaces(session, 0, &spaceCount, nullptr));
    std::vector<XrReferenceSpaceType> spaces(spaceCount);
    XRCHECK(xrEnumerateReferenceSpaces(session, spaceCount, &spaceCount, spaces.data()));
    ///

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

    // ACTION SPACE SETUP
    XrSpace leftGripPoseSpace, rightGripPoseSpace;
    XrSpace leftAimPoseSpace, rightAimPoseSpace;
    XrSpace leftPalmPoseSpace, rightPalmPoseSpace;

    XrActionSpaceCreateInfo actionSpace{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    actionSpace.poseInActionSpace.orientation.w = 1.0f;

    actionSpace.action = gripPoseAction;
    actionSpace.subactionPath = leftSubactionPath;
    XRCHECK(xrCreateActionSpace(session, &actionSpace, &leftGripPoseSpace));
    actionSpace.subactionPath = rightSubactionPath;
    XRCHECK(xrCreateActionSpace(session, &actionSpace, &rightGripPoseSpace));

    actionSpace.action = aimPoseAction;
    actionSpace.subactionPath = leftSubactionPath;
    XRCHECK(xrCreateActionSpace(session, &actionSpace, &leftAimPoseSpace));
    actionSpace.subactionPath = rightSubactionPath;
    XRCHECK(xrCreateActionSpace(session, &actionSpace, &rightAimPoseSpace));

    actionSpace.action = palmPoseAction;
    actionSpace.subactionPath = leftSubactionPath;
    XRCHECK(xrCreateActionSpace(session, &actionSpace, &leftPalmPoseSpace));
    actionSpace.subactionPath = rightSubactionPath;
    XRCHECK(xrCreateActionSpace(session, &actionSpace, &rightPalmPoseSpace));

    struct PoseActionSpaceMapping {
        std::string name;
        XrAction action;
        XrSpace space[2];  // left, right
    };

    // clang-format off
    const std::vector<PoseActionSpaceMapping> controllerPoseActions
    {
        {"Grip", gripPoseAction, {leftGripPoseSpace, rightGripPoseSpace}},
        {"Aim", aimPoseAction, {leftAimPoseSpace, rightAimPoseSpace}},
        {"Palm", palmPoseAction, {leftPalmPoseSpace, rightPalmPoseSpace}}
    };

    if (viveTrackersEnabled) {
        // Create action space for locating tracker
        XrActionSpaceCreateInfo actionSpaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        actionSpaceInfo.subactionPath = XR_NULL_PATH;
        actionSpaceInfo.poseInActionSpace.orientation.w = 1.0f;
        for (ViveTrackerAction& tracker : viveTrackerActionSpaces) {
            actionSpaceInfo.action = tracker.gripPose;
            XRCHECK(xrCreateActionSpace(session, &actionSpaceInfo, &tracker.space));
        }
    }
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

    std::vector<XrAction> booleanActions{aAction, bAction, triggerAction, trackClickAction, trackTouchAction};
    // clang-format off
    std::unordered_map<XrAction, std::string> actionNames{
        {aAction, "knuckles A button | Vive Grip button"},
        {bAction, "knuckles B button | Vive Menu button"},
        {gripAction, "Grip"},
        {triggerAction, "Trigger"},
        {triggerValueAction, "Trigger Value"},
        {thumbstickXAction, "knuckles Thumbstick X | Vive Trackpad X"},
        {thumbstickYAction, "knuckles Thumbstick Y | Vive Trackpad Y"},
        {thumbstickAction, "knuckles Thumbstick XY | Vive Trackpad XY"},
        {trackClickAction, "Vive Trackpad Click"},
        {trackTouchAction, "Vive Trackpad Touch"},
    };
    // clang-format on
    std::vector<XrAction> vectorActions{gripAction, triggerValueAction, thumbstickXAction, thumbstickYAction};
    std::vector<XrAction> vector2fActions{thumbstickAction};

    std::unordered_map<XrAction, std::unordered_map<XrPath, bool>> changedSinceLastPrint;

    XrSessionBeginInfo sessionBeginInfo{XR_TYPE_SESSION_BEGIN_INFO};
    sessionBeginInfo.primaryViewConfigurationType = viewConfigType;
    res = xrBeginSession(session, &sessionBeginInfo);
    XRCHECK(res);

    XrSessionActionSetsAttachInfo attachInfo{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO, nullptr, 1, &gameplayActionSet};
    XRCHECK(xrAttachSessionActionSets(session, &attachInfo));

    if (environmentDepthEstimationEnabled) {
        XRCHECK(xrSetEnvironmentDepthEstimationVARJO(session, XR_TRUE));
    }

    XrTime previousDisplayTime = -1;

    std::unordered_map<uint64_t, XrSpace> markerSpaces;

    std::vector<Cube> cubes;
    float cubeRotationAngle = 0.35f;
    float viewOffset = 1.f;
    bool enablePassthrough = true;

    std::vector<Cube> eyeTrackingAnalyticsCubes;

    RigCalibration rigCalibration("rig_calibration.txt");
    GestureRecognizer gestureRecognizer;
    rigCalibration.printHelp();
    renderer->setRigConfig(rigCalibration.config());
    rigCalibration.clearConfigDirty();

    const XrSessionState sessionState = XR_SESSION_STATE_VISIBLE;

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

                    if (viveTrackersEnabled) {
                        const auto roles = {"", "handheld_object", "left_foot", "right_foot", "left_shoulder", "right_shoulder", "left_elbow", "right_elbow",
                            "left_knee", "right_knee", "left_wrist", "right_wrist", "left_ankle", "right_ankle", "waist", "chest", "camera", "keyboard"};
                        for (const auto& role : roles) {
                            XrPath rolePath;
                            const char* separator = std::strlen(role) > 0 ? "/" : "";
                            XRCHECK(xrStringToPath(instance, (std::string("/user/vive_tracker_htcx/role") + separator + role).c_str(), &rolePath));
                            topLevelPaths.push_back(rolePath);
                        }
                    }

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

                case XR_TYPE_EVENT_DATA_VIVE_TRACKER_CONNECTED_HTCX: {
                    const XrEventDataViveTrackerConnectedHTCX& viveTrackerConnected = *reinterpret_cast<XrEventDataViveTrackerConnectedHTCX*>(&buffer);
                    std::printf("Vive Tracker connected: %s \n", pathToString(instance, viveTrackerConnected.paths->persistentPath).c_str());
                    if (viveTrackerConnected.paths->rolePath != XR_NULL_PATH) {
                        std::printf("  New role is: %s\n\n", pathToString(instance, viveTrackerConnected.paths->rolePath).c_str());
                    } else {
                        std::printf("  No role path.\n\n");
                    }
                    break;
                }

                case XR_TYPE_EVENT_DATA_VISIBILITY_MASK_CHANGED_KHR: {
                    const XrEventDataVisibilityMaskChangedKHR& visibilityMaskChangedData = *reinterpret_cast<XrEventDataVisibilityMaskChangedKHR*>(&buffer);
                    std::printf("Visibility mask changed for Configuration %d, View %d\n", static_cast<int>(visibilityMaskChangedData.viewConfigurationType),
                        visibilityMaskChangedData.viewIndex);
                    break;
                }

                case XR_TYPE_EVENT_DATA_USER_PRESENCE_CHANGED_EXT: {
                    const XrEventDataUserPresenceChangedEXT& userPresenceChangedData = *reinterpret_cast<XrEventDataUserPresenceChangedEXT*>(&buffer);
                    std::printf("User presence changed: %s\n", (userPresenceChangedData.isUserPresent == XR_TRUE) ? "present" : "not present");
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

#ifdef USE_EXPERIMENTAL_API
                case XR_TYPE_EVENT_DATA_VIEW_CONFIGURATION_VIEWS_CHANGED_EXT: {
                    if (supportsDynamicViews) {
                        const auto& viewsChangedEvent = *reinterpret_cast<const XrEventDataViewConfigurationViewsChangedEXT*>(&buffer);

                        printf("\n=== VIEW CONFIGURATION CHANGED ===\n");
                        printf("  System ID: %llu\n", viewsChangedEvent.systemId);
                        printf("  View Configuration Type: %d (%s)\n", viewsChangedEvent.viewConfigurationType,
                            viewsChangedEvent.viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO ? "PRIMARY_STEREO" : "PRIMARY_QUAD_VARJO");

                        // Only process if event is for our active view configuration
                        if (viewsChangedEvent.viewConfigurationType == viewConfigType) {
                            // Re-query view configuration with updated dimensions
                            uint32_t newViewCount = 0;
                            XRCHECK(xrEnumerateViewConfigurationViews(instance, systemId, viewConfigType, 0, &newViewCount, nullptr));

                            if (newViewCount != configViews.size()) {
                                printf("  WARNING: View count changed from %zu to %u\n", configViews.size(), newViewCount);
                            }

                            configViews.resize(newViewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
                            XRCHECK(xrEnumerateViewConfigurationViews(instance, systemId, viewConfigType, newViewCount, &newViewCount, configViews.data()));

                            // Re-query foveated views if supported
                            if (foveationSupported) {
                                std::vector<XrFoveatedViewConfigurationViewVARJO> requestFoveatedConfig{
                                    newViewCount, {XR_TYPE_FOVEATED_VIEW_CONFIGURATION_VIEW_VARJO, nullptr, XR_TRUE}};
                                foveatedViews.resize(newViewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
                                for (uint32_t i = 0; i < newViewCount; i++) {
                                    foveatedViews[i].next = &requestFoveatedConfig[i];
                                }
                                XRCHECK(
                                    xrEnumerateViewConfigurationViews(instance, systemId, viewConfigType, newViewCount, &newViewCount, foveatedViews.data()));
                            }

                            printf("  New view sizes:\n  ");
                            printViewSizes(foveationSupported, configViews, foveatedViews);

                            // Destroy old swapchains
                            printf("  Destroying old swapchains...\n");
                            destroySwapchains(swapchains);
                            destroySwapchains(depthSwapchains);

                            // Create new swapchains with updated dimensions
                            printf("  Creating new swapchains...\n");
                            if (!createSwapchainsForViews(
                                    session, configViews, foveatedViews, foveationSupported, depthExtEnabled, renderer.get(), swapchains, depthSwapchains)) {
                                printf("  FATAL ERROR: Failed to recreate swapchains after resolution change!\n");
                                exit(-1);
                            }

                            printf("=== VIEW CONFIGURATION CHANGE COMPLETE ===\n\n");
                        } else {
                            printf("  Ignoring event for view configuration type %d\n\n", viewsChangedEvent.viewConfigurationType);
                        }
                    }
                    break;
                }
#endif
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

        if (viveTrackersEnabled) {
            uint32_t pathCount{0};
            XRCHECK(xrEnumerateViveTrackerPathsHTCX(instance, 0, &pathCount, nullptr));
            const std::vector<XrViveTrackerPathsHTCX> prevTrackers = activeTrackers;
            activeTrackers.resize(pathCount);

            XRCHECK(xrEnumerateViveTrackerPathsHTCX(instance, pathCount, &pathCount, activeTrackers.data()));

            if (!std::equal(prevTrackers.begin(), prevTrackers.end(), activeTrackers.begin(), activeTrackers.end(),
                    [](const XrViveTrackerPathsHTCX& lhs, const XrViveTrackerPathsHTCX& rhs) -> bool {
                        return lhs.persistentPath == rhs.persistentPath && lhs.rolePath == rhs.rolePath;
                    })) {
                printf("Enumerate HTC Trackers: %u active\n", pathCount);

                for (const XrViveTrackerPathsHTCX& tracker : activeTrackers) {
                    const std::string persistent = pathToString(instance, tracker.persistentPath);
                    const std::string role = pathToString(instance, tracker.rolePath);
                    printf(" role: %s tracker: %s\n", role.c_str(), persistent.c_str());
                }
            }

            for (const ViveTrackerAction& tracker : viveTrackerActionSpaces) {
                XrSpaceLocation spaceLocation{XR_TYPE_SPACE_LOCATION};
                XRCHECK(xrLocateSpace(tracker.space, appSpace, frameState.predictedDisplayTime, &spaceLocation));
                if ((spaceLocation.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0 &&
                    (spaceLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0) {
                    cubes.emplace_back(spaceLocation.pose, 0.4f, 1.0f, false);

                    if (shouldLogControllersThisFrame) {
                        const auto position = spaceLocation.pose.position;
                        const auto oValid = (spaceLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0 ? "valid" : "";
                        const auto oTracked = (spaceLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) != 0 ? "tracked" : "";
                        printf("%s %f, %f, %f orientation: {%s %s}, position: {valid tracked}\n", tracker.rolePath.c_str(), position.x, position.y, position.z,
                            oValid, oTracked);
                    }
                }

                XrActionStateGetInfo getInfo{XR_TYPE_ACTION_STATE_GET_INFO};
                getInfo.subactionPath = XR_NULL_PATH;
                XrActionStateBoolean booleanState{XR_TYPE_ACTION_STATE_BOOLEAN};

                getInfo.action = tracker.menuClick;
                XRCHECK(xrGetActionStateBoolean(session, &getInfo, &booleanState));
                actionStateChanged(changedSinceLastPrint, getInfo.action, XR_NULL_PATH, booleanState.changedSinceLastSync);
                if (shouldLogControllersThisFrame && booleanState.isActive && didActionStateChange(changedSinceLastPrint, getInfo.action, XR_NULL_PATH)) {
                    printf(" %s Menu Click changed state: %s\n", tracker.rolePath.c_str(), booleanState.currentState ? "pressed" : "released");
                }

                getInfo.action = tracker.triggerClick;
                XRCHECK(xrGetActionStateBoolean(session, &getInfo, &booleanState));
                actionStateChanged(changedSinceLastPrint, getInfo.action, XR_NULL_PATH, booleanState.changedSinceLastSync);
                if (shouldLogControllersThisFrame && booleanState.isActive && didActionStateChange(changedSinceLastPrint, getInfo.action, XR_NULL_PATH)) {
                    printf(" %s Trigger Click changed state: %s\n", tracker.rolePath.c_str(), booleanState.currentState ? "pressed" : "released");
                }

                getInfo.action = tracker.triggerValue;
                XrActionStateFloat floatState{XR_TYPE_ACTION_STATE_FLOAT};
                XRCHECK(xrGetActionStateFloat(session, &getInfo, &floatState));
                actionStateChanged(changedSinceLastPrint, getInfo.action, XR_NULL_PATH, floatState.changedSinceLastSync);
                if (shouldLogControllersThisFrame && floatState.isActive && didActionStateChange(changedSinceLastPrint, getInfo.action, XR_NULL_PATH)) {
                    printf(" %s Trigger Value changed state: %f\n", tracker.rolePath.c_str(), floatState.currentState);
                }
            }
        }

        for (const auto [side, subactionPath] : {std::make_pair("left", leftSubactionPath), std::make_pair("right", rightSubactionPath)}) {
            XrActionStateGetInfo getInfo{XR_TYPE_ACTION_STATE_GET_INFO};
            getInfo.subactionPath = subactionPath;

            for (const auto& [name, action, space] : controllerPoseActions) {
                XrActionStatePose pose{XR_TYPE_ACTION_STATE_POSE};
                getInfo.action = action;
                XRCHECK(xrGetActionStatePose(session, &getInfo, &pose));

                if (pose.isActive) {
                    XrSpaceLocation spaceRelation{XR_TYPE_SPACE_LOCATION};
                    XrSpace subactionSpace = subactionPath == leftSubactionPath ? space[0] : space[1];
                    XRCHECK(xrLocateSpace(subactionSpace, appSpace, frameState.predictedDisplayTime, &spaceRelation));

                    if (shouldLogControllersThisFrame) {
                        const auto position = spaceRelation.pose.position;
                        const auto oValid = (spaceRelation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0 ? "valid" : "";
                        const auto oTracked = (spaceRelation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) != 0 ? "tracked" : "";
                        const auto pValid = (spaceRelation.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0 ? "valid" : "";
                        const auto pTracked = (spaceRelation.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0 ? "tracked" : "";
                        printf("%s %s %f, %f, %f orientation: {%s %s}, position: {%s %s}\n", name.c_str(), side, position.x, position.y, position.z, oValid,
                            oTracked, pValid, pTracked);
                    }

                    // visualize action pose with a cube
                    cubes.emplace_back(spaceRelation.pose, 0.025f, 1.0f, false);

                    if (name == "Aim") {
                        cubeRayInLocalDirection(cubes, {0.f, 0.f, -0.05f}, spaceRelation.pose, 8);
                    } else {
                        cubeCoordinateAxis(cubes, spaceRelation.pose, 0.01f);
                    }
                }
            }

            for (auto action : booleanActions) {
                XrActionStateBoolean booleanState{XR_TYPE_ACTION_STATE_BOOLEAN};
                getInfo.action = action;
                XRCHECK(xrGetActionStateBoolean(session, &getInfo, &booleanState));
                actionStateChanged(changedSinceLastPrint, action, subactionPath, booleanState.changedSinceLastSync);
                if (shouldLogControllersThisFrame && booleanState.isActive && didActionStateChange(changedSinceLastPrint, action, subactionPath)) {
                    printf("%s %s %s\n", side, actionNames[action].c_str(), booleanState.currentState ? "pressed" : "released");
                }
            }

            for (auto action : vectorActions) {
                XrActionStateFloat vectorState{XR_TYPE_ACTION_STATE_FLOAT};
                getInfo.action = action;
                XRCHECK(xrGetActionStateFloat(session, &getInfo, &vectorState));
                actionStateChanged(changedSinceLastPrint, action, subactionPath, vectorState.changedSinceLastSync);
                if (shouldLogControllersThisFrame && vectorState.isActive && didActionStateChange(changedSinceLastPrint, action, subactionPath)) {
                    printf("%s %s %f\n", side, actionNames[action].c_str(), vectorState.currentState);
                }
            }

            for (auto action : vector2fActions) {
                getInfo.action = action;
                XrActionStateVector2f vector2fState{XR_TYPE_ACTION_STATE_VECTOR2F};
                XRCHECK(xrGetActionStateVector2f(session, &getInfo, &vector2fState));
                actionStateChanged(changedSinceLastPrint, action, subactionPath, vector2fState.changedSinceLastSync);
                if (shouldLogControllersThisFrame && vector2fState.isActive && didActionStateChange(changedSinceLastPrint, action, subactionPath)) {
                    printf("%s %s : X:%f, Y:%f\n", side, actionNames[action].c_str(), vector2fState.currentState.x, vector2fState.currentState.y);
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

#ifdef USE_EYE_TRACKING_ANALYTICS_API_PREVIEW
        if (eyeTrackingAnalyticsEnabled) {
            // Update visualization and dump data to console by pressing E key.
            if (key == EyeTrackingAnalytics) {
                eyeTrackingAnalyticsCubes.clear();

                XrEyeTrackerDataInfoVARJO info{XR_TYPE_EYE_TRACKER_DATA_INFO_VARJO};
                info.baseSpace = appSpace;

                XrEyeTrackingAnalyticsDataVARJO data{XR_TYPE_EYE_TRACKING_ANALYTICS_DATA_VARJO};

                const XrResult result = xrGetEyeTrackingAnalyticsDataVARJO(eyeAnalyticsTracker, &info, &data);
                if (result == XR_ERROR_PERMISSION_DENIED_VARJO) {
                    printf("Eye tracking analytics not allowed\n");
                } else {
                    XRCHECK(result);

                    printf("\n");
                    printf("Frame %" PRIu64 ", timestamp %" PRId64 "\n", data.frameNumber, data.captureTime);
                    printf("Gaze rays:\n");
                    const XrEyeTrackedStateFlagsVARJO c_validBit = XR_EYE_TRACKED_STATE_VALID_BIT_VARJO;
                    for (const auto [eye, eyeStr] : {std::make_pair(XR_EYE_GAZE_COMBINED_VARJO, "Combined"), std::make_pair(XR_EYE_GAZE_LEFT_VARJO, "Left"),
                             std::make_pair(XR_EYE_GAZE_RIGHT_VARJO, "Right")}) {
                        const XrEyeGazeDataVARJO& gazeData = data.eyeGaze[eye];
                        if (gazeData.gazeStatus & c_validBit) {
                            printf("  - %s: position (%f, %f, %f), orientation (%f, %f, %f, %f)\n", eyeStr, gazeData.gaze.position.x, gazeData.gaze.position.y,
                                gazeData.gaze.position.z, gazeData.gaze.orientation.w, gazeData.gaze.orientation.x, gazeData.gaze.orientation.y,
                                gazeData.gaze.orientation.z);
                        } else {
                            printf("  - %s: not tracked\n", eyeStr);
                        }
                    }
                    const XrEyeCombinedDataVARJO& combinedMeasurements = data.combinedMeasurements;
                    constexpr float c_nan = std::numeric_limits<float>::quiet_NaN();
                    printf(
                        "Focus distance:          %f\n", (combinedMeasurements.focusDistanceStatus & c_validBit) ? combinedMeasurements.focusDistance : c_nan);
                    printf("Interpupillary distance: %f\n",
                        (combinedMeasurements.interPupillaryDistanceMMStatus & c_validBit) ? combinedMeasurements.interPupillaryDistanceMM : c_nan);
                    printf("Eye measurements:\n");
                    const XrEyeMeasurementsDataVARJO& leftEyeMeasurements = data.eyeMeasurements[XR_EYE_MEASUREMENT_LEFT_VARJO];
                    const XrEyeMeasurementsDataVARJO& rightEyeMeasurements = data.eyeMeasurements[XR_EYE_MEASUREMENT_RIGHT_VARJO];
                    printf("  Left pupil/iris ratio:     %f\n",
                        (leftEyeMeasurements.pupilIrisDiameterRatioStatus & c_validBit) ? leftEyeMeasurements.pupilIrisDiameterRatio : c_nan);
                    printf("  Right pupil/iris ratio:    %f\n",
                        (rightEyeMeasurements.pupilIrisDiameterRatioStatus & c_validBit) ? rightEyeMeasurements.pupilIrisDiameterRatio : c_nan);
                    printf("  Left pupil diameter (mm):  %f\n",
                        (leftEyeMeasurements.pupilDiameterMMStatus & c_validBit) ? leftEyeMeasurements.pupilDiameterMM : c_nan);
                    printf("  Right pupil diameter (mm): %f\n",
                        (rightEyeMeasurements.pupilDiameterMMStatus & c_validBit) ? rightEyeMeasurements.pupilDiameterMM : c_nan);
                    printf("  Left iris diameter (mm):   %f\n",
                        (leftEyeMeasurements.irisDiameterMMStatus & c_validBit) ? leftEyeMeasurements.irisDiameterMM : c_nan);
                    printf("  Right iris diameter (mm):  %f\n",
                        (rightEyeMeasurements.irisDiameterMMStatus & c_validBit) ? rightEyeMeasurements.irisDiameterMM : c_nan);
                    printf("  Left eye openness:         %f\n", (leftEyeMeasurements.eyeOpennessStatus & c_validBit) ? leftEyeMeasurements.eyeOpenness : c_nan);
                    printf(
                        "  Right eye openness:        %f\n", (rightEyeMeasurements.eyeOpennessStatus & c_validBit) ? rightEyeMeasurements.eyeOpenness : c_nan);
                    printf("\n");

                    // Visualize gaze rays with cubes.
                    constexpr int c_numCubes = 100;
                    constexpr float c_interval = 0.02f;
                    constexpr float c_scale = 0.02f;
                    for (const XrEyeGazeVARJO eye : {XR_EYE_GAZE_LEFT_VARJO, XR_EYE_GAZE_RIGHT_VARJO, XR_EYE_GAZE_COMBINED_VARJO}) {
                        if (data.eyeGaze[eye].gazeStatus & c_validBit) {
                            cubeRayInLocalDirection(
                                eyeTrackingAnalyticsCubes, glm::vec3(0.0f, 0.0f, -c_interval), data.eyeGaze[eye].gaze, c_numCubes, c_scale, 1.0f, true);
                        }
                    }
                }
            }

            cubes.insert(cubes.end(), eyeTrackingAnalyticsCubes.begin(), eyeTrackingAnalyticsCubes.end());
        }
#endif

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

        rigCalibration.updateGestures(gestureRecognizer.state());
        if (rigCalibration.configDirty()) {
            renderer->setRigConfig(rigCalibration.config());
            rigCalibration.clearConfigDirty();
        }
        renderer->updateRigState(rigCalibration.makeState(0.0f));

        if (!staticScene && previousDisplayTime > 0) {
            constexpr float NANOSECONDS_IN_SECOND = 1'000'000'000;
            float deltaTime = (frameState.predictedDisplayTime - previousDisplayTime) / NANOSECONDS_IN_SECOND;
            if (!staticScene) {
                cubeRotationAngle += 0.35f * deltaTime;
            }
        }

        previousDisplayTime = frameState.predictedDisplayTime;

        bool foveationActive = false;
        if (foveationSupported) {
            XrSpaceLocation renderGazeLocation{XR_TYPE_SPACE_LOCATION};
            XRCHECK(xrLocateSpace(renderGazeSpace, viewSpace, frameState.predictedDisplayTime, &renderGazeLocation));

            foveationActive = (renderGazeLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) != 0;
        }

        XrFrameBeginInfo frameBeginInfo{XR_TYPE_FRAME_BEGIN_INFO};
        XRCHECK(xrBeginFrame(session, &frameBeginInfo));
        renderer->beginFrame();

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
                std::vector<Cube> viewCubes = cubes;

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

#ifdef USE_EXPERIMENTAL_API
                if (eyeFoveationEnabled && eyeFoveationProperties.supportsEyeFoveation) {
                    viewCubes.emplace_back(getCubeXrPose(viewsFoveation[i].foveaMapping.x, viewsFoveation[i].foveaMapping.y, 0.0f, 0.0f), 0.5f, 1.0f, true);
                }
#endif

                renderer->render(
                    viewCubes, colorSwapchain.handle, depthSwapchain.handle, swapchainImageIndex, depthSwapchainImageIndex, projectionLayerViews[i]);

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

        renderer->endFrame();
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

#ifdef USE_EYE_TRACKING_ANALYTICS_API_PREVIEW
    if (eyeTrackingAnalyticsEnabled) {
        XRCHECK(xrDestroyEyeTrackerVARJO(eyeAnalyticsTracker));
    }
#endif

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
