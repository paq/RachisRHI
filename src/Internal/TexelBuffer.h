#pragma once

#include "Rachis/Binding.h"

namespace rachis::detail
{
    [[nodiscard]] constexpr std::uint32_t texelBufferElementSize(Format format) noexcept
    {
        switch (format)
        {
        case Format::r8Unorm:
        case Format::r8Uint:
        case Format::r8Sint:
            return 1;
        case Format::rg8Unorm:
        case Format::rg8Uint:
        case Format::rg8Sint:
        case Format::r16Float:
        case Format::r16Uint:
        case Format::r16Sint:
            return 2;
        case Format::rgba8Unorm:
        case Format::rgba8Uint:
        case Format::rgba8Sint:
        case Format::rg16Float:
        case Format::rg16Uint:
        case Format::rg16Sint:
        case Format::r32Uint:
        case Format::r32Sint:
        case Format::r32Float:
            return 4;
        case Format::rg32Uint:
        case Format::rg32Sint:
        case Format::rg32Float:
        case Format::rgba16Float:
        case Format::rgba16Uint:
        case Format::rgba16Sint:
            return 8;
        case Format::rgba32Uint:
        case Format::rgba32Sint:
        case Format::rgba32Float:
            return 16;
        default:
            return 0;
        }
    }
} // namespace rachis::detail
