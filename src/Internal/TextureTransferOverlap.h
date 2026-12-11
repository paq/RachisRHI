#pragma once

#include "Rachis/Resource.h"

namespace rachis::detail
{

    struct TextureTransferFootprint final
    {
        const TextureTransferLayout& layout;
        std::uint64_t offset;
        std::uint64_t depth;

        [[nodiscard]] constexpr std::uint64_t rowBegin(std::uint64_t row) const noexcept
        {
            return offset + (row / layout.rowCount) * layout.bytesPerImage +
                   (row % layout.rowCount) * layout.bytesPerRow;
        }
    };

    // The validated bounding ranges include pitch padding. Only copied row bytes conflict.
    [[nodiscard]] constexpr bool textureTransferFootprintsOverlap(TextureTransferFootprint left,
                                                                  TextureTransferFootprint right) noexcept
    {
        if (left.offset >= right.layout.requiredBufferSize || right.offset >= left.layout.requiredBufferSize)
        {
            return false;
        }
        std::uint64_t leftRow = 0;
        std::uint64_t rightRow = 0;
        while (leftRow < left.depth * left.layout.rowCount && rightRow < right.depth * right.layout.rowCount)
        {
            const auto leftBegin = left.rowBegin(leftRow);
            const auto rightBegin = right.rowBegin(rightRow);
            if (leftBegin + left.layout.rowDataSize <= rightBegin)
            {
                ++leftRow;
            }
            else if (rightBegin + right.layout.rowDataSize <= leftBegin)
            {
                ++rightRow;
            }
            else
            {
                return true;
            }
        }
        return false;
    }

} // namespace rachis::detail
