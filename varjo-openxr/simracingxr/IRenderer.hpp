#pragma once

#include "RigConfig.hpp"

using Microsoft::WRL::ComPtr;

#define XRCHECK(value) XRCheck(#value, value, __FILE__, __LINE__);

inline XrResult XRCheck(const char* what, XrResult xrRes, const char* fileName, int line)
{
    if (XR_FAILED(xrRes)) {
        printf("%s failed with code %d at %s:%d\n", what, xrRes, fileName, line);
        abort();
    }
    return xrRes;
}

inline DirectX::XMMATRIX XM_CALLCONV ToXmMatrix(const XrPosef& pose, float scale)
{
    return XMMatrixAffineTransformation(DirectX::XMVectorReplicate(scale), DirectX::g_XMZero,
        XMLoadFloat4(reinterpret_cast<const DirectX::XMFLOAT4*>(&pose.orientation)), XMLoadFloat3(reinterpret_cast<const DirectX::XMFLOAT3*>(&pose.position)));
}

struct Cube {
    XrPosef pose{};
    float scale = 1.0f;
    float alpha = 1.0f;
    bool isPoseNdc = false;

    Cube() { pose.orientation.w = 1.0f; }

    Cube(XrPosef pose, float scale, float alpha, bool isPoseNdc)
        : pose(pose)
        , scale(scale)
        , alpha(alpha)
        , isPoseNdc(isPoseNdc)
    {
    }
};

class IRenderer
{
public:
    virtual ~IRenderer() {}

    virtual int64_t getColorTextureFormat() = 0;
    virtual int64_t getDepthMapTextureFormat() = 0;
    virtual void insertColorSwapchain(XrSwapchain handle, uint32_t width, uint32_t height) = 0;
    virtual void insertDepthSwapchain(XrSwapchain handle, uint32_t width, uint32_t height) = 0;
    virtual void render(const std::vector<Cube>& cubes, XrSwapchain color, XrSwapchain depth, uint32_t colorIndex, uint32_t depthIndex,
        const XrCompositionLayerProjectionView& view) = 0;
    virtual void* getGraphicsBindings() = 0;
    virtual void beginFrame(){};
    virtual void endFrame(){};


    virtual void copyForWindow(XrSwapchain handle, int index) = 0;
    virtual bool showWindow() = 0;

    virtual void addMarker(uint64_t markerId, const XrPosef& pose, const XrExtent2Df& markerSize) = 0;
    virtual void removeMarker(uint64_t markerId) = 0;
    virtual void updateMarkerPose(uint64_t markerId, const XrPosef& pose) = 0;

    virtual void setRigConfig(const RigConfig&) {}
    virtual void updateRigState(const RigState&) {}

    float nearZ = 0.05f;
    float farZ = 100.0f;
};
