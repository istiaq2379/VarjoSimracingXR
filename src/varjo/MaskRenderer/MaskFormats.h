#pragma once

// MaskFormats: which render target view format the mask renderer writes alpha through,
// for a swapchain image. Plain C++ on DXGI_FORMAT numbers (the values never change;
// the names are in the .cpp), so it is unit-tested anywhere.
//
// Runtimes often create the swapchain textures TYPELESS so the game can view them
// as UNORM or UNORM_SRGB; a render target view needs a typed format of the same
// family. Alpha is never gamma-converted, so UNORM and UNORM_SRGB views write the
// same alpha.

#include <cstdint>

namespace srxr::mask
{
// The typed format to create the render target view with, or 0 when the mask can't
// be written:
//   - a typed texture format with an alpha channel the renderer supports: that format
//   - a TYPELESS texture: the swapchain's (game's) format when it is a supported typed
//     format of the same family, else the family's UNORM (FLOAT for 16- and 32-bit float families)
//   - anything else (no alpha channel, e.g. R11G11B10_FLOAT or B8G8R8X8; depth formats): 0
int64_t renderTargetFormatFor(int64_t swapchainFormat, int64_t textureFormat);

// True for a typed format with an alpha channel the renderer writes.
bool isSupportedTypedFormat(int64_t format);
}  // namespace srxr::mask
