
#include "D3DShared.hpp"

using Microsoft::WRL::ComPtr;

void HCheck(const char* what, HRESULT hr, const char* fileName, int line)
{
    if (FAILED(hr)) {
        printf("%s failed with code %x at %s:%d\n", what, hr, fileName, line);
        abort();
    }
}

DirectX::XMMATRIX XM_CALLCONV poseToXmMatrix(const XrPosef& pose)
{
    return XMMatrixAffineTransformation(DirectX::g_XMOne, DirectX::g_XMZero, XMLoadFloat4(reinterpret_cast<const DirectX::XMFLOAT4*>(&pose.orientation)),
        XMLoadFloat3(reinterpret_cast<const DirectX::XMFLOAT3*>(&pose.position)));
}

DirectX::XMMATRIX XM_CALLCONV LoadXrMatrix(const Matrix4x4f& matrix) { return XMLoadFloat4x4(reinterpret_cast<const DirectX::XMFLOAT4X4*>(&matrix)); }

void createProjection(
    Matrix4x4f* result, float tanAngleLeft, float tanAngleRight, float tanAngleUp, float const tanAngleDown, const float nearZ, const float farZ)
{
    const float tanAngleWidth = tanAngleRight - tanAngleLeft;
    const float tanAngleHeight = tanAngleUp - tanAngleDown;

    const float offsetZ = 0;

    result->m[0] = 2 / tanAngleWidth;
    result->m[4] = 0;
    result->m[8] = (tanAngleRight + tanAngleLeft) / tanAngleWidth;
    result->m[12] = 0;

    result->m[1] = 0;
    result->m[5] = 2 / tanAngleHeight;
    result->m[9] = (tanAngleUp + tanAngleDown) / tanAngleHeight;
    result->m[13] = 0;

    result->m[2] = 0;
    result->m[6] = 0;
    result->m[10] = -(farZ + offsetZ) / (farZ - nearZ);
    result->m[14] = -(farZ * (nearZ + offsetZ)) / (farZ - nearZ);

    result->m[3] = 0;
    result->m[7] = 0;
    result->m[11] = -1;
    result->m[15] = 0;
}

void createProjectionFov(Matrix4x4f* result, XrFovf fov, float nearZ, float farZ)
{
    const float tanLeft = tanf(fov.angleLeft);
    const float tanRight = tanf(fov.angleRight);

    const float tanDown = tanf(fov.angleDown);
    const float tanUp = tanf(fov.angleUp);

    createProjection(result, tanLeft, tanRight, tanUp, tanDown, nearZ, farZ);
}

ComPtr<IDXGIAdapter> getAdapter(const ComPtr<IDXGIFactory>& factory, LUID luid)
{
    UINT i = 0;
    while (true) {
        ComPtr<IDXGIAdapter> adapter = nullptr;
        if (factory->EnumAdapters(i++, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC desc;
        if (SUCCEEDED(adapter->GetDesc(&desc)) && desc.AdapterLuid.HighPart == luid.HighPart && desc.AdapterLuid.LowPart == luid.LowPart) {
            return adapter;
        }
    }
    return nullptr;
}
