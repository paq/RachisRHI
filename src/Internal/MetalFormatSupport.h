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

    [[nodiscard]] constexpr bool metalWriteOnlyFormat(Format format) noexcept
    {
        if (metalReadWriteFormat(format, MetalReadWriteTextureTier::tier2))
            return true;
        switch (format)
        {
        case Format::rg8Unorm:
        case Format::rg8Uint:
        case Format::rg8Sint:
        case Format::rg16Float:
        case Format::rg16Uint:
        case Format::rg16Sint:
        case Format::rg32Float:
        case Format::rg32Uint:
        case Format::rg32Sint:
        case Format::r16Unorm:
        case Format::rg16Unorm:
        case Format::rgba16Unorm:
        case Format::r8Snorm:
        case Format::rg8Snorm:
        case Format::rgba8Snorm:
        case Format::r16Snorm:
        case Format::rg16Snorm:
        case Format::rgba16Snorm:
            return true;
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

    // The sRGB or UNORM twin that Metal can view without MTLTextureUsagePixelFormatView. ETC2 RGB8A1 is
    // absent: Metal requires the flag for its sRGB view.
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
        case Format::etc2Rgb8Unorm:
            return Format::etc2Rgb8UnormSrgb;
        case Format::etc2Rgb8UnormSrgb:
            return Format::etc2Rgb8Unorm;
        case Format::etc2Rgba8Unorm:
            return Format::etc2Rgba8UnormSrgb;
        case Format::etc2Rgba8UnormSrgb:
            return Format::etc2Rgba8Unorm;
        case Format::astc4x4Unorm:
            return Format::astc4x4UnormSrgb;
        case Format::astc4x4UnormSrgb:
            return Format::astc4x4Unorm;
        case Format::astc5x4Unorm:
            return Format::astc5x4UnormSrgb;
        case Format::astc5x4UnormSrgb:
            return Format::astc5x4Unorm;
        case Format::astc5x5Unorm:
            return Format::astc5x5UnormSrgb;
        case Format::astc5x5UnormSrgb:
            return Format::astc5x5Unorm;
        case Format::astc6x5Unorm:
            return Format::astc6x5UnormSrgb;
        case Format::astc6x5UnormSrgb:
            return Format::astc6x5Unorm;
        case Format::astc6x6Unorm:
            return Format::astc6x6UnormSrgb;
        case Format::astc6x6UnormSrgb:
            return Format::astc6x6Unorm;
        case Format::astc8x5Unorm:
            return Format::astc8x5UnormSrgb;
        case Format::astc8x5UnormSrgb:
            return Format::astc8x5Unorm;
        case Format::astc8x6Unorm:
            return Format::astc8x6UnormSrgb;
        case Format::astc8x6UnormSrgb:
            return Format::astc8x6Unorm;
        case Format::astc8x8Unorm:
            return Format::astc8x8UnormSrgb;
        case Format::astc8x8UnormSrgb:
            return Format::astc8x8Unorm;
        case Format::astc10x5Unorm:
            return Format::astc10x5UnormSrgb;
        case Format::astc10x5UnormSrgb:
            return Format::astc10x5Unorm;
        case Format::astc10x6Unorm:
            return Format::astc10x6UnormSrgb;
        case Format::astc10x6UnormSrgb:
            return Format::astc10x6Unorm;
        case Format::astc10x8Unorm:
            return Format::astc10x8UnormSrgb;
        case Format::astc10x8UnormSrgb:
            return Format::astc10x8Unorm;
        case Format::astc10x10Unorm:
            return Format::astc10x10UnormSrgb;
        case Format::astc10x10UnormSrgb:
            return Format::astc10x10Unorm;
        case Format::astc12x10Unorm:
            return Format::astc12x10UnormSrgb;
        case Format::astc12x10UnormSrgb:
            return Format::astc12x10Unorm;
        case Format::astc12x12Unorm:
            return Format::astc12x12UnormSrgb;
        case Format::astc12x12UnormSrgb:
            return Format::astc12x12Unorm;
        default:
            return Format::unknown;
        }
    }

    [[nodiscard]] constexpr bool metalViewFormatsNeedPixelFormatView(Format format,
                                                                     std::span<const Format> viewFormats) noexcept
    {
        // A stencil-aspect view of a packed depth/stencil texture uses X24_Stencil8 or X32_Stencil8,
        // which is a different pixel format even when no alternate view format is declared.
        if (format == Format::d24UnormS8Uint || format == Format::d32FloatS8Uint)
        {
            return true;
        }
        const auto counterpart = metalSrgbCounterpartFormat(format);
        return std::ranges::any_of(viewFormats, [&](Format viewFormat) {
            return viewFormat != format && (counterpart == Format::unknown || viewFormat != counterpart);
        });
    }

} // namespace rachis
