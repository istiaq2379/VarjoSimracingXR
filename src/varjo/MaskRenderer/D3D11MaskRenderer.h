#pragma once

// D3D11MaskRenderer: MaskRenderer for D3D11 games (iRacing; M3, M4). Windows only.
//
// Draws into the game's swapchain image on the game's own immediate context, on the
// thread that releases the image. It never touches the game's pipeline state: it swaps
// in its own ID3DDeviceContextState (ID3D11DeviceContext1::SwapDeviceContextState),
// draws, and swaps the game's state back, so every binding the game had is restored
// exactly. Needs D3D11.1 (Windows 8 and later; WARP has it).
//
// Per eye: optionally a full-rectangle triangle writing alpha 1 (no blending), then the
// mask mesh writing each vertex's alpha (second vertex stream, MaskSessionDesc::alphas;
// all 0 without one) through blend op MIN on alpha, so overlapping shells and masks
// keep the smallest alpha in any order. Colour write mask alpha only, no depth, no
// culling, depth clip off (a mesh around the eye still covers the whole view), scissor
// to the eye's rectangle. A swapchain whose view format can't be blended on the device
// (CheckFormatSupport BLENDABLE) is refused in addSwapchain. Feature level 10_0 and
// vs_4_0 / ps_4_0 as in M3, so WARP still runs UT-14.
//
// Mesh buffers: D3D11_USAGE_DEFAULT, made at session start at the capacity in
// MaskSessionDesc (else the initial mesh's size). updateMesh copies a new mesh's used
// part in with UpdateSubresource on the render thread (M4: rig.json changed), so the
// mesh can change while the game runs without creating anything.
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
