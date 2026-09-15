#pragma once

#include <windows.h>

#include <DirectXMath.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>

#include <wrl.h>

#include <cstdio>
#include <array>
#include <vector>
#include <cassert>
#include <algorithm>
#include <memory>

#include <openxr/openxr.h>
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_OPENGL
#define XR_USE_GRAPHICS_API_D3D12
#include <openxr/openxr_platform.h>