
#include "D3DShared.hpp"

using Microsoft::WRL::ComPtr;

namespace
{
ComPtr<ID3DBlob> compileShader(const char* src, const char* target)
{
    ComPtr<ID3DBlob> compiledShader = nullptr;
    ComPtr<ID3DBlob> compilerMsgs = nullptr;
    const HRESULT hr =
        D3DCompile(src, strlen(src) + 1, "context_vs", nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &compiledShader, &compilerMsgs);
    if (compilerMsgs != nullptr)
        printf("compiler errors: '%.*s'\n", static_cast<int>(compilerMsgs->GetBufferSize()), reinterpret_cast<char*>(compilerMsgs->GetBufferPointer()));
    HCHECK(hr);
    return compiledShader;
}
}  // namespace

void HCheck(const char* what, HRESULT hr, const char* fileName, int line)
{
    if (FAILED(hr)) {
        printf("%s failed with code %x at %s:%d\n", what, hr, fileName, line);
        abort();
    }
}

ComPtr<ID3DBlob> compileVertexShader()
{
    return compileShader(
        "cbuffer ConstantBuffer : register(b0) {"
        "  matrix world;"
        "  matrix view;"
        "  matrix projection;"
        "  float alpha;"
        "  float3 padding;"
        "};"
        "struct VsInput {"
        "  float3 pos : POSITION;"
        "  float4 color : COLOR;"
        "};"
        "struct VsOutput {"
        "  float4 position : SV_POSITION;"
        "  float4 color : COLOR;"
        "};"
        "VsOutput main(VsInput input) {"
        "  VsOutput output;"
        "  float4 pos = float4(input.pos, 1.0f);"
        "  pos = mul(pos, world);"
        "  pos = mul(pos, view);"
        "  pos = mul(pos, projection);"
        "  output.position = pos;"
        "  output.color = float4(input.color.rgb * alpha, alpha);"
        "  return output;"
        "}",
        "vs_4_0");
}

ComPtr<ID3DBlob> compilePixelShader()
{
    return compileShader(
        "struct PsInput {"
        "  float4 position : SV_POSITION;"
        "  float4 color : COLOR;"
        "};"
        "float4 main(PsInput input) : SV_TARGET {"
        "  return input.color;"
        "}",
        "ps_4_0");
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
