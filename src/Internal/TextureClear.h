#pragma once

#include "Internal/BackendDevice.h"
#include "Internal/FillAndClearValidation.h"
#include "Internal/TextureFormatRules.h"

#include <bit>
#include <cmath>
#include <cstring>

namespace rachis::detail
{
    [[nodiscard]] inline Result<TextureSubresourceRange> resolveTextureClear(const TextureDesc& desc,
                                                                             TextureSubresourceRange range,
                                                                             const TextureClearValue& value)
    {
        const auto layers = desc.dimension == TextureDimension::texture3D ? 1U : desc.depthOrArrayLayers;
        if (!hasAny(desc.usage, TextureUsage::copyDestination) || desc.sampleCount != 1 ||
            range.firstMipLevel >= desc.mipLevels || range.firstArrayLayer >= layers)
            return std::unexpected(
                Error{ErrorCode::invalidArgument,
                      0,
                      "A texture clear requires a single-sampled copy destination and a valid range."});
        const auto mipsLeft = desc.mipLevels - range.firstMipLevel;
        const auto layersLeft = layers - range.firstArrayLayer;
        if (range.mipLevelCount == remainingSubresources)
            range.mipLevelCount = mipsLeft;
        if (range.arrayLayerCount == remainingSubresources)
            range.arrayLayerCount = layersLeft;
        if (!range.mipLevelCount || range.mipLevelCount > mipsLeft || !range.arrayLayerCount ||
            range.arrayLayerCount > layersLeft)
            return std::unexpected(Error{ErrorCode::invalidArgument, 0, "Texture clear range is out of bounds."});
        if (range.aspect == TextureAspect::depth && formatHasDepth(desc.format) && value.depth >= 0 && value.depth <= 1)
            return range;
        if (range.aspect == TextureAspect::stencil && formatHasStencil(desc.format) && value.stencil <= 255)
            return range;
        if (range.aspect != TextureAspect::color || formatIsDepthStencil(desc.format))
            return std::unexpected(
                Error{ErrorCode::invalidArgument, 0, "Invalid clear aspect or depth/stencil value."});
        const auto format = storageTextureClearFormat(desc.format);
        if (!format)
            return std::unexpected(
                Error{ErrorCode::unsupported, 0, "This color format does not support transfer clears."});
        if (value.color.type != format->type || !storageTextureClearValueFinite(*format, value.color) ||
            !storageTextureClearValueFits(*format, value.color))
            return std::unexpected(
                Error{ErrorCode::invalidArgument, 0, "The texture clear value does not fit the format."});
        return range;
    }

    // Round a finite IEEE-754 float to binary16, including ties and subnormals.
    [[nodiscard]] inline std::uint16_t clearHalf(float value) noexcept
    {
        const auto bits = std::bit_cast<std::uint32_t>(value);
        const auto sign = static_cast<std::uint16_t>((bits >> 16) & 0x8000U);
        const auto exponent = static_cast<int>((bits >> 23) & 255U) - 127;
        if (exponent > 15)
            return sign | 0x7c00U;
        if (exponent < -25)
            return sign;
        const auto fraction = bits & 0x7fffffU;
        const auto shift = static_cast<unsigned>(exponent < -14 ? -exponent - 1 : 13);
        const auto significand = exponent < -14 ? fraction | 0x800000U : fraction;
        const auto rounded = (significand + ((1U << (shift - 1)) - 1) + ((significand >> shift) & 1)) >> shift;
        const auto base = exponent < -14 ? 0U : static_cast<unsigned>(exponent + 15) << 10;
        return static_cast<std::uint16_t>(sign | (base + rounded));
    }

    struct ClearTexel final
    {
        std::array<std::byte, 16> bytes{};
        std::uint32_t size = 0;
        void append(std::uint32_t bits, std::uint32_t count) noexcept
        {
            std::memcpy(bytes.data() + size, &bits, count);
            size += count;
        }
    };

    [[nodiscard]] inline ClearTexel packClearTexel(Format format, TextureAspect aspect, const TextureClearValue& value)
    {
        ClearTexel result;
        if (aspect == TextureAspect::depth)
        {
            if (format == Format::d16Unorm)
                result.append(static_cast<std::uint32_t>(std::lround(value.depth * 65535.0)), 2);
            else if (format == Format::d24UnormS8Uint)
                result.append(static_cast<std::uint32_t>(std::lround(value.depth * 16777215.0)), 4);
            else
                result.append(std::bit_cast<std::uint32_t>(value.depth), 4);
            return result;
        }
        if (aspect == TextureAspect::stencil)
        {
            result.append(value.stencil, 1);
            return result;
        }
        const auto info = *storageTextureClearFormat(format);
        const bool bgra = format == Format::bgra8Unorm || format == Format::bgra8UnormSrgb;
        const bool srgb = format == Format::rgba8UnormSrgb || format == Format::bgra8UnormSrgb;
        const bool half = format == Format::r16Float || format == Format::rg16Float || format == Format::rgba16Float;
        const bool snorm = format == Format::r8Snorm || format == Format::rg8Snorm || format == Format::rgba8Snorm ||
                           format == Format::r16Snorm || format == Format::rg16Snorm || format == Format::rgba16Snorm;
        for (std::uint32_t i = 0; i < info.channelCount; ++i)
        {
            const auto c = bgra && (i == 0 || i == 2) ? 2U - i : i;
            std::uint32_t bits = 0;
            if (info.type == StorageTextureClearType::uint32)
                bits = value.color.uint32[c];
            else if (info.type == StorageTextureClearType::sint32)
                bits = static_cast<std::uint32_t>(value.color.sint32[c]);
            else
            {
                const float v = value.color.float32[c];
                if (info.channelBits == 32)
                    bits = std::bit_cast<std::uint32_t>(v);
                else if (half)
                    bits = clearHalf(v);
                else if (snorm)
                    bits = static_cast<std::uint32_t>(std::lround(
                        std::clamp(v, -1.0F, 1.0F) * static_cast<float>((1U << (info.channelBits - 1)) - 1)));
                else
                {
                    double channel = std::clamp(static_cast<double>(v), 0.0, 1.0);
                    if (srgb && c < 3)
                        channel = channel <= 0.0031308 ? channel * 12.92 : 1.055 * std::pow(channel, 1.0 / 2.4) - 0.055;
                    bits = static_cast<std::uint32_t>(std::lround(channel * ((1U << info.channelBits) - 1)));
                }
            }
            result.append(bits, info.channelBits / 8);
        }
        return result;
    }

    [[nodiscard]] inline Status uploadTextureClear(BackendDevice& device,
                                                   BackendCommandBuffer& cmd,
                                                   TextureHandle texture,
                                                   const TextureDesc& desc,
                                                   const TextureSubresourceRange& requested,
                                                   const TextureClearValue& value,
                                                   auto retainUpload)
    {
        auto range = resolveTextureClear(desc, requested, value);
        if (!range)
            return std::unexpected(std::move(range.error()));
        const auto texel = packClearTexel(desc.format, range->aspect, value);
        std::vector<BufferTextureCopyRegion> regions;
        std::uint64_t size = 0;
        for (std::uint32_t m = 0; m < range->mipLevelCount; ++m)
        {
            const auto level = range->firstMipLevel + m;
            const auto mipSize = [level](std::uint32_t v) { return std::max(1U, v >> level); };
            BufferTextureCopyRegion region{
                .textureSubresource = {.mipLevel = level,
                                       .arrayLayer = range->firstArrayLayer,
                                       .aspect = range->aspect},
                .extent = {mipSize(desc.width),
                           mipSize(desc.height),
                           desc.dimension == TextureDimension::texture3D ? mipSize(desc.depthOrArrayLayers) : 1U}};
            auto layout = device.queryTextureTransferLayout(texture, region);
            if (!layout)
                return std::unexpected(std::move(layout.error()));
            if (layout->rowDataSize != static_cast<std::uint64_t>(texel.size) * region.extent.width ||
                layout->bytesPerRow % texel.size != 0)
                return std::unexpected(
                    Error{ErrorCode::unsupported, 0, "The backend texture plane uses an unsupported clear footprint."});
            region.bytesPerRow = layout->bytesPerRow;
            region.rowsPerImage = layout->rowsPerImage;
            size = std::max(size, layout->requiredBufferSize);
            for (std::uint32_t l = 0; l < range->arrayLayerCount; ++l)
            {
                region.textureSubresource.arrayLayer = range->firstArrayLayer + l;
                regions.push_back(region);
            }
        }
        auto buffer = device.createBuffer({.size = size,
                                           .usage = BufferUsage::copySource,
                                           .memoryType = MemoryType::upload,
                                           .label = "Texture clear upload"});
        if (!buffer)
            return std::unexpected(std::move(buffer.error()));
        struct Owner
        {
            BackendDevice& device;
            BufferHandle handle;
            ~Owner()
            {
                static_cast<void>(device.destroyBuffer(handle));
            }
        } owner{device, *buffer};
        auto mapped = device.mapBuffer(*buffer, 0, size);
        if (!mapped)
            return std::unexpected(std::move(mapped.error()));
        std::memcpy(mapped->data, texel.bytes.data(), texel.size);
        for (std::uint64_t written = texel.size; written < size;)
        {
            const auto more = std::min(written, size - written);
            std::memcpy(mapped->data + written, mapped->data, static_cast<std::size_t>(more));
            written += more;
        }
        const std::array flush{MappedMemoryRange{0, size}};
        auto flushed = device.flushMappedMemoryRanges(*buffer, flush);
        auto unmapped = device.unmapBuffer(*buffer, 0, size);
        if (!flushed)
            return flushed;
        if (!unmapped)
            return unmapped;
        if (auto kept = retainUpload(*buffer); !kept)
            return kept;
        return device.copyBufferToTextureRegions(cmd, *buffer, texture, regions);
    }
} // namespace rachis::detail
