#pragma once

// D3D11MaskRenderer: MaskRenderer for D3D11 games (iRacing; M3). Windows only.
//
// Draws into the game's swapchain image on the game's own immediate context, on the
// thread that releases the image. It never touches the game's pipeline state: it swaps
// in its own ID3DDeviceContextState (ID3D11DeviceContext1::SwapDeviceContextState),
// draws, and swaps the game's state back, so every binding the game had is restored
// exactly. Needs D3D11.1 (Windows 8 and later; WARP has it).
//
// Per eye: optionally a full-rectangle triangle writing alpha 1, then the mask mesh
// writing alpha 0; colour write mask alpha only, no blending, no depth, no culling,
// depth clip off (a mesh around the eye still covers the whole view), scissor to the
// eye's rectangle.
//
// Shaders: HLSL embedded in the .cpp, compiled once at session start with D3DCompile
// from d3dcompiler_47.dll, loaded with LoadLibrary rather than imported, so a missing
// compiler is a logged fallback to pass-through, never a layer DLL that fails to load.
// The layer DLL imports nothing from d3d11.dll either: everything goes through the
// game's device.
//
// GPU time: D3D11 timestamp queries around each draw call, in a ring of four, read
// back a few frames later without waiting (D3D11_ASYNC_GETDATA_DONOTFLUSH), only
// inside draw() on the render thread; takeTiming reads the sums and touches no context.
//
// UT-14 drives it on a WARP device: makeD3D11MaskRenderer(), startSession with the
// WARP ID3D11Device* as MaskSessionDesc::nativeDevice, addSwapchain with a test
// texture, draw, then read the texture back.

#include "MaskRenderer.h"

#include <memory>

namespace srxr
{
// A new D3D11 mask renderer (no GPU work until startSession). On other platforms: nullptr.
std::unique_ptr<MaskRenderer> makeD3D11MaskRenderer();
}  // namespace srxr
