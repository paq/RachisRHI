#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace rachis::dxil_resources
{
    struct DxilResourceRange final
    {
        std::uint32_t type = 0;
        std::uint32_t space = 0;
        std::uint32_t lowerBound = 0;
        std::uint32_t upperBound = 0;
        std::uint32_t kind = 0;
    };

    inline constexpr std::uint32_t dxilSamplerType = 1;
    inline constexpr std::uint32_t dxilConstantBufferType = 2;
    inline constexpr std::uint32_t dxilFirstShaderResourceType = 3;
    inline constexpr std::uint32_t dxilLastShaderResourceType = 5;
    inline constexpr std::uint32_t dxilFirstUnorderedAccessType = 6;
    inline constexpr std::uint32_t dxilLastUnorderedAccessType = 9;
    inline constexpr std::uint32_t dxilUnboundedUpperBound = 0xFFFFFFFFU;
    // DXIL resource kinds of Texture2DMS and Texture2DMSArray.
    inline constexpr std::uint32_t dxilTexture2DMSKind = 3;
    inline constexpr std::uint32_t dxilTexture2DMSArrayKind = 8;

    [[nodiscard]] inline std::expected<std::vector<DxilResourceRange>, std::string> dxilResourceRanges(
        std::span<const std::byte> container)
    {
        constexpr std::size_t headerSize = 32;
        constexpr std::uint32_t bindInfoSize = 16;
        const auto readU32 = [](std::span<const std::byte> bytes, std::size_t offset) {
            std::uint32_t value = 0;
            std::memcpy(&value, bytes.data() + offset, sizeof(value));
            return value;
        };
        if (container.size() < headerSize || std::memcmp(container.data(), "DXBC", 4) != 0)
        {
            return std::unexpected("The Direct3D 12 bytecode is not a DXIL container.");
        }
        const auto size = std::min<std::size_t>(readU32(container, 24), container.size());
        const auto parts = readU32(container, 28);
        if (size < headerSize || parts > (size - headerSize) / sizeof(std::uint32_t))
        {
            return std::unexpected("The DXIL container has an invalid size or part count.");
        }
        for (std::uint32_t part = 0; part < parts; ++part)
        {
            const std::size_t offset = readU32(container, headerSize + part * sizeof(std::uint32_t));
            if (offset > size || size - offset < 8)
            {
                return std::unexpected("The DXIL container has a part outside the container.");
            }
            const std::size_t partSize = readU32(container, offset + 4);
            if (partSize > size - offset - 8)
            {
                return std::unexpected("The DXIL container has a part that runs past the container.");
            }
            if (std::memcmp(container.data() + offset, "PSV0", 4) != 0)
            {
                continue;
            }
            const auto data = container.subspan(offset + 8, partSize);
            if (data.size() < sizeof(std::uint32_t))
            {
                return std::unexpected("The DXIL PSV0 part is truncated.");
            }
            const std::size_t infoSize = readU32(data, 0);
            if (infoSize > data.size() - 4 || data.size() - 4 - infoSize < sizeof(std::uint32_t))
            {
                return std::unexpected("The DXIL PSV0 part is truncated.");
            }
            const auto resources = readU32(data, 4 + infoSize);
            std::vector<DxilResourceRange> ranges;
            if (resources == 0)
            {
                return ranges;
            }
            const std::size_t table = 4 + infoSize + 4;
            if (data.size() - table < sizeof(std::uint32_t))
            {
                return std::unexpected("The DXIL PSV0 resource table is truncated.");
            }
            const std::size_t recordSize = readU32(data, table);
            if (recordSize < bindInfoSize || resources > (data.size() - table - 4) / recordSize)
            {
                return std::unexpected("The DXIL PSV0 resource table is truncated.");
            }
            ranges.reserve(resources);
            for (std::uint32_t resource = 0; resource < resources; ++resource)
            {
                const auto record = table + 4 + resource * recordSize;
                ranges.push_back(DxilResourceRange{
                    .type = readU32(data, record),
                    .space = readU32(data, record + 4),
                    .lowerBound = readU32(data, record + 8),
                    .upperBound = readU32(data, record + 12),
                    .kind = recordSize >= 24 ? readU32(data, record + 16) : 0U,
                });
            }
            return ranges;
        }
        return std::unexpected("The DXIL container has no PSV0 part.");
    }

} // namespace rachis::dxil_resources
