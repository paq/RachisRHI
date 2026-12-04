#pragma once

#include "Rachis/Resource.h"

#include <algorithm>
#include <cstdint>
#include <span>

namespace rachis
{

    enum class MetalReadWriteTextureTier : std::uint8_t
    {
        none,
        tier1,
        tier2,
    };

    [[nodiscard]] constexpr bool metalReadWriteFormat(Format format, MetalReadWriteTextureTier tier) noexcept
    {
        switch (format)
        {
        case Format::r32Float:
        case Format::r32Uint:
        case Format::r32Sint:
            return tier == MetalReadWriteTextureTier::tier1 || tier == MetalReadWriteTextureTier::tier2;
        case Format::rgba32Float:
        case Format::rgba32Uint:
        case Format::rgba32Sint:
        case Format::rgba16Float:
        case Format::rgba16Uint:
        case Format::rgba16Sint:
        case Format::rgba8Unorm:
        case Format::rgba8Uint:
        case Format::rgba8Sint:
        case Format::r16Float:
        case Format::r16Uint:
        case Format::r16Sint:
        case Format::r8Unorm:
        case Format::r8Uint:
        case Format::r8Sint:
            return tier == MetalReadWriteTextureTier::tier2;
        default:
            return false;
        }
    }

    [[nodiscard]] constexpr Format metalLinearViewFormat(Format format) noexcept
    {
        switch (format)
        {
        case Format::rgba8UnormSrgb:
            return Format::rgba8Unorm;
        case Format::bgra8UnormSrgb:
            return Format::bgra8Unorm;
        default:
            return Format::unknown;
        }
    }

    [[nodiscard]] constexpr Format metalSrgbCounterpartFormat(Format format) noexcept
    {
        switch (format)
        {
        case Format::rgba8Unorm:
            return Format::rgba8UnormSrgb;
        case Format::rgba8UnormSrgb:
            return Format::rgba8Unorm;
        case Format::bgra8Unorm:
            return Format::bgra8UnormSrgb;
        case Format::bgra8UnormSrgb:
            return Format::bgra8Unorm;
        case Format::bc1RgbaUnorm:
            return Format::bc1RgbaUnormSrgb;
        case Format::bc1RgbaUnormSrgb:
            return Format::bc1RgbaUnorm;
        case Format::bc2RgbaUnorm:
            return Format::bc2RgbaUnormSrgb;
        case Format::bc2RgbaUnormSrgb:
            return Format::bc2RgbaUnorm;
        case Format::bc3RgbaUnorm:
            return Format::bc3RgbaUnormSrgb;
        case Format::bc3RgbaUnormSrgb:
            return Format::bc3RgbaUnorm;
        case Format::bc7RgbaUnorm:
            return Format::bc7RgbaUnormSrgb;
        case Format::bc7RgbaUnormSrgb:
            return Format::bc7RgbaUnorm;
        default:
            return Format::unknown;
        }
    }

    // MTLTextureUsagePixelFormatView makes a texture ineligible for lossless compression on Apple GPUs.
    // Metal documents that the option is not needed when a texture view only converts between linear
    // space and sRGB, so request it only for views that reinterpret anything else. Every host this
    // backend accepts (Apple silicon, MTLGPUFamilyMetal4, macOS 26 or newer) follows that rule.
    [[nodiscard]] constexpr bool metalViewFormatsNeedPixelFormatView(Format format,
                                                                     std::span<const Format> viewFormats) noexcept
    {
        const auto counterpart = metalSrgbCounterpartFormat(format);
        return std::ranges::any_of(viewFormats, [&](Format viewFormat) {
            return viewFormat != format && (counterpart == Format::unknown || viewFormat != counterpart);
        });
    }

} // namespace rachis
