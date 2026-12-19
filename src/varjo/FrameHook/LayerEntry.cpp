// The one function the layer DLL exports. The OpenXR loader finds it by name
// (GetProcAddress) after reading SimRacingXR_Layer.json, and gets every other
// entry point from the request it fills in.

#include "FrameHookLayer.h"

#if defined(_WIN32)
#define SRXR_LAYER_EXPORT extern "C" __declspec(dllexport)
#else
#define SRXR_LAYER_EXPORT extern "C" __attribute__((visibility("default")))
#endif

SRXR_LAYER_EXPORT XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(
    const XrNegotiateLoaderInfo* loaderInfo, const char* layerName, XrNegotiateApiLayerRequest* apiLayerRequest)
{
    return srxr::negotiateLoaderApiLayerInterface(loaderInfo, layerName, apiLayerRequest);
}
