#pragma once

#define HCHECK(value) HCheck(#value, value, __FILE__, __LINE__)

void HCheck(const char* what, HRESULT hr, const char* fileName, int line);

Microsoft::WRL::ComPtr<IDXGIAdapter> getAdapter(const Microsoft::WRL::ComPtr<IDXGIFactory>& factory, LUID luid);

Microsoft::WRL::ComPtr<ID3DBlob> compileVertexShader();
Microsoft::WRL::ComPtr<ID3DBlob> compilePixelShader();

struct Matrix4x4f {
    float m[16];
};

DirectX::XMMATRIX XM_CALLCONV poseToXmMatrix(const XrPosef& pose);
DirectX::XMMATRIX XM_CALLCONV LoadXrMatrix(const Matrix4x4f& matrix);

void createProjection(
    Matrix4x4f* result, float tanAngleLeft, float tanAngleRight, float tanAngleUp, float const tanAngleDown, const float nearZ, const float farZ);

void createProjectionFov(Matrix4x4f* result, XrFovf fov, float nearZ, float farZ);
