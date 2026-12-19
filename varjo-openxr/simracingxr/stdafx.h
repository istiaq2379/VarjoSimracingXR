#pragma once

// Without NOMINMAX, <windows.h> defines min and max macros that break std::min and std::max.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <DirectXMath.h>
#include <d3d11_1.h>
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
#include <openxr/openxr_platform.h>