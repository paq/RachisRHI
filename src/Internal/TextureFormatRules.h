#pragma once

#include "Rachis/Resource.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>

namespace rachis::detail
{

    [[nodiscard]] constexpr bool cubeTextureShape(const TextureDesc& desc) noexcept
    {
        return desc.dimension == TextureDimension::texture2D && desc.width == desc.height && desc.sampleCount == 1 &&
               desc.depthOrArrayLayers >= 6 && desc.depthOrArrayLayers % 6 == 0;
    }

    [[nodiscard]] constexpr bool cubeBackingEnabled(const TextureDesc& desc) noexcept
    {
        return !hasAny(desc.usage, TextureUsage::transientAttachment) && desc.cubeCompatible.value_or(true) &&
               cubeTextureShape(desc);
    }

    [[nodiscard]] constexpr bool formatHasStencil(Format format) noexcept
    {
        return format == Format::s8Uint || format == Format::d24UnormS8Uint || format == Format::d32FloatS8Uint;
    }

    [[nodiscard]] constexpr bool formatHasDepth(Format format) noexcept
    {
        return format == Format::d32Float || format == Format::d16Unorm || format == Format::d24UnormS8Uint ||
               format == Format::d32FloatS8Uint;
    }

    [[nodiscard]] constexpr bool formatIsDepthStencil(Format format) noexcept
    {
        return formatHasDepth(format) || formatHasStencil(format);
    }

    inline constexpr std::size_t formatCount = static_cast<std::size_t>(Format::s8Uint) + 1U;

    [[nodiscard]] constexpr bool formatIsEtc2(Format format) noexcept
    {
        switch (format)
        {
        case Format::etc2Rgb8Unorm:
        case Format::etc2Rgb8UnormSrgb:
        case Format::etc2Rgb8A1Unorm:
        case Format::etc2Rgb8A1UnormSrgb:
        case Format::etc2Rgba8Unorm:
        case Format::etc2Rgba8UnormSrgb:
        case Format::eacR11Unorm:
        case Format::eacR11Snorm:
        case Format::eacRg11Unorm:
        case Format::eacRg11Snorm:
            return true;
        default:
            return false;
        }
    }

    [[nodiscard]] constexpr bool formatIsAstc(Format format) noexcept
    {
        switch (format)
        {
        case Format::astc4x4Unorm:
        case Format::astc4x4UnormSrgb:
        case Format::astc5x4Unorm:
        case Format::astc5x4UnormSrgb:
        case Format::astc5x5Unorm:
        case Format::astc5x5UnormSrgb:
        case Format::astc6x5Unorm:
        case Format::astc6x5UnormSrgb:
        case Format::astc6x6Unorm:
        case Format::astc6x6UnormSrgb:
        case Format::astc8x5Unorm:
        case Format::astc8x5UnormSrgb:
        case Format::astc8x6Unorm:
        case Format::astc8x6UnormSrgb:
        case Format::astc8x8Unorm:
        case Format::astc8x8UnormSrgb:
        case Format::astc10x5Unorm:
        case Format::astc10x5UnormSrgb:
        case Format::astc10x6Unorm:
        case Format::astc10x6UnormSrgb:
        case Format::astc10x8Unorm:
        case Format::astc10x8UnormSrgb:
        case Format::astc10x10Unorm:
        case Format::astc10x10UnormSrgb:
        case Format::astc12x10Unorm:
        case Format::astc12x10UnormSrgb:
        case Format::astc12x12Unorm:
        case Format::astc12x12UnormSrgb:
            return true;
        default:
            return false;
        }
    }

    struct CompressedBlock final
    {
        std::uint32_t width = 1;
        std::uint32_t height = 1;
        std::uint32_t bytes = 0;
    };

    [[nodiscard]] constexpr std::optional<CompressedBlock> etc2OrAstcBlock(Format format) noexcept
    {
        switch (format)
        {
        case Format::etc2Rgb8Unorm:
        case Format::etc2Rgb8UnormSrgb:
        case Format::etc2Rgb8A1Unorm:
        case Format::etc2Rgb8A1UnormSrgb:
        case Format::eacR11Unorm:
        case Format::eacR11Snorm:
            return CompressedBlock{4, 4, 8};
        case Format::etc2Rgba8Unorm:
        case Format::etc2Rgba8UnormSrgb:
        case Format::eacRg11Unorm:
        case Format::eacRg11Snorm:
        case Format::astc4x4Unorm:
        case Format::astc4x4UnormSrgb:
            return CompressedBlock{4, 4, 16};
        case Format::astc5x4Unorm:
        case Format::astc5x4UnormSrgb:
            return CompressedBlock{5, 4, 16};
        case Format::astc5x5Unorm:
        case Format::astc5x5UnormSrgb:
            return CompressedBlock{5, 5, 16};
        case Format::astc6x5Unorm:
        case Format::astc6x5UnormSrgb:
            return CompressedBlock{6, 5, 16};
        case Format::astc6x6Unorm:
        case Format::astc6x6UnormSrgb:
            return CompressedBlock{6, 6, 16};
        case Format::astc8x5Unorm:
        case Format::astc8x5UnormSrgb:
            return CompressedBlock{8, 5, 16};
        case Format::astc8x6Unorm:
        case Format::astc8x6UnormSrgb:
            return CompressedBlock{8, 6, 16};
        case Format::astc8x8Unorm:
        case Format::astc8x8UnormSrgb:
            return CompressedBlock{8, 8, 16};
        case Format::astc10x5Unorm:
        case Format::astc10x5UnormSrgb:
            return CompressedBlock{10, 5, 16};
        case Format::astc10x6Unorm:
        case Format::astc10x6UnormSrgb:
            return CompressedBlock{10, 6, 16};
        case Format::astc10x8Unorm:
        case Format::astc10x8UnormSrgb:
            return CompressedBlock{10, 8, 16};
        case Format::astc10x10Unorm:
        case Format::astc10x10UnormSrgb:
            return CompressedBlock{10, 10, 16};
        case Format::astc12x10Unorm:
        case Format::astc12x10UnormSrgb:
            return CompressedBlock{12, 10, 16};
        case Format::astc12x12Unorm:
        case Format::astc12x12UnormSrgb:
            return CompressedBlock{12, 12, 16};
        default:
            return std::nullopt;
        }
    }

    inline constexpr FormatFeature allTextureDimensionFeatures =
        FormatFeature::texture1D | FormatFeature::texture2D | FormatFeature::texture3D | FormatFeature::cube;

    inline constexpr FormatFeature depthTextureDimensionFeatures =
        FormatFeature::texture1D | FormatFeature::texture2D | FormatFeature::cube;

    [[nodiscard]] constexpr FormatProperties withoutUnsupportedCapabilities(const FormatProperties& properties) noexcept
    {
        return hasAny(properties.features, allTextureDimensionFeatures) ? properties : FormatProperties{};
    }

    [[nodiscard]] constexpr FormatFeature textureDimensionFeature(TextureDimension dimension) noexcept
    {
        switch (dimension)
        {
        case TextureDimension::texture1D:
            return FormatFeature::texture1D;
        case TextureDimension::texture2D:
            return FormatFeature::texture2D;
        case TextureDimension::texture3D:
            return FormatFeature::texture3D;
        }
        return FormatFeature::none;
    }

    [[nodiscard]] constexpr bool depthTextureSupportsDimension(TextureDimension dimension) noexcept
    {
        return hasAny(depthTextureDimensionFeatures, textureDimensionFeature(dimension));
    }

    [[nodiscard]] constexpr FormatFeature depthTextureFormatFeatures(FormatFeature features) noexcept
    {
        using Bits = std::underlying_type_t<FormatFeature>;
        constexpr auto disallowedDepth = FormatFeature::colorAttachment | FormatFeature::blendable |
                                         FormatFeature::logicOperation | FormatFeature::storageRead |
                                         FormatFeature::storageWrite;
        const auto otherFeatures =
            static_cast<Bits>(features) & ~static_cast<Bits>(allTextureDimensionFeatures | disallowedDepth);
        return static_cast<FormatFeature>(otherFeatures) | (features & depthTextureDimensionFeatures);
    }

    // Views of a multisampled texture are 2D or 2D-array attachment or sampled views, as on Direct3D 12. Returns the
    // violated rule, or nullptr.
    [[nodiscard]] constexpr const char* multisampledViewViolation(const TextureDesc& texture,
                                                                  const TextureViewDesc& view) noexcept
    {
        if (texture.sampleCount == 1)
        {
            return nullptr;
        }
        if (view.usage == TextureViewUsage::storage || (view.dimension != TextureViewDimension::texture2D &&
                                                        view.dimension != TextureViewDimension::texture2DArray))
        {
            return "A multisampled texture requires a 2D or 2D-array attachment or sampled view.";
        }
        return nullptr;
    }

} // namespace rachis::detail
