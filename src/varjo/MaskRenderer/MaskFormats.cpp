#include "MaskFormats.h"

namespace srxr::mask
{
namespace
{
// DXGI_FORMAT values (dxgiformat.h).
enum : int64_t {
    kR32G32B32A32_TYPELESS = 1,
    kR32G32B32A32_FLOAT = 2,
    kR16G16B16A16_TYPELESS = 9,
    kR16G16B16A16_FLOAT = 10,
    kR16G16B16A16_UNORM = 11,
    kR10G10B10A2_TYPELESS = 23,
    kR10G10B10A2_UNORM = 24,
    kR8G8B8A8_TYPELESS = 27,
    kR8G8B8A8_UNORM = 28,
    kR8G8B8A8_UNORM_SRGB = 29,
    kB8G8R8A8_UNORM = 87,
    kB8G8R8A8_TYPELESS = 90,
    kB8G8R8A8_UNORM_SRGB = 91,
};

// The TYPELESS family of a supported typed format, or 0.
int64_t familyOf(int64_t typed)
{
    switch (typed) {
    case kR32G32B32A32_FLOAT:
        return kR32G32B32A32_TYPELESS;
    case kR16G16B16A16_FLOAT:
    case kR16G16B16A16_UNORM:
        return kR16G16B16A16_TYPELESS;
    case kR10G10B10A2_UNORM:
        return kR10G10B10A2_TYPELESS;
    case kR8G8B8A8_UNORM:
    case kR8G8B8A8_UNORM_SRGB:
        return kR8G8B8A8_TYPELESS;
    case kB8G8R8A8_UNORM:
    case kB8G8R8A8_UNORM_SRGB:
        return kB8G8R8A8_TYPELESS;
    default:
        return 0;
    }
}

// A typed format for a TYPELESS family, or 0 when the family isn't supported.
int64_t defaultTypedFor(int64_t typeless)
{
    switch (typeless) {
    case kR32G32B32A32_TYPELESS:
        return kR32G32B32A32_FLOAT;
    case kR16G16B16A16_TYPELESS:
        return kR16G16B16A16_FLOAT;
    case kR10G10B10A2_TYPELESS:
        return kR10G10B10A2_UNORM;
    case kR8G8B8A8_TYPELESS:
        return kR8G8B8A8_UNORM;
    case kB8G8R8A8_TYPELESS:
        return kB8G8R8A8_UNORM;
    default:
        return 0;
    }
}
}  // namespace

bool isSupportedTypedFormat(int64_t format) { return familyOf(format) != 0; }

int64_t renderTargetFormatFor(int64_t swapchainFormat, int64_t textureFormat)
{
    if (isSupportedTypedFormat(textureFormat)) {
        return textureFormat;
    }
    if (defaultTypedFor(textureFormat) == 0) {
        return 0;  // neither a supported typed format nor a supported TYPELESS family
    }
    if (isSupportedTypedFormat(swapchainFormat) && familyOf(swapchainFormat) == textureFormat) {
        return swapchainFormat;
    }
    return defaultTypedFor(textureFormat);
}
}  // namespace srxr::mask
