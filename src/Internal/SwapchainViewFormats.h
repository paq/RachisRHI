#pragma once

#include "Rachis/Error.h"
#include "Rachis/Presentation.h"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace rachis::detail
{

    // Shared by every backend: a swapchain may declare only the sRGB/UNORM counterpart of its own format,
    // and only on a device that reports DeviceCapabilities::swapchainViewFormats.
    [[nodiscard]] inline Status validateSwapchainViewFormats(const SwapchainDesc& desc, bool supported)
    {
        for (std::size_t index = 0; index < desc.viewFormats.size(); ++index)
        {
            const auto viewFormat = desc.viewFormats[index];
            const auto earlier = desc.viewFormats.first(index);
            if (viewFormat == desc.format || std::ranges::find(earlier, viewFormat) != earlier.end() ||
                !isTextureViewFormatCompatible(desc.format, viewFormat))
            {
                return std::unexpected(Error{
                    ErrorCode::invalidArgument,
                    0,
                    "Swapchain view formats must be unique, differ from the swapchain format, and be its sRGB or "
                    "UNORM counterpart.",
                });
            }
        }
        if (!desc.viewFormats.empty() && !supported)
        {
            return std::unexpected(Error{
                ErrorCode::unsupported,
                0,
                "This device cannot create swapchain image views in another format "
                "(DeviceCapabilities::swapchainViewFormats is false).",
            });
        }
        return {};
    }

    // Swapchain records keep their SwapchainDesc; this points its viewFormats span at storage the record owns.
    inline void retainSwapchainViewFormats(SwapchainDesc& desc, std::vector<Format>& storage)
    {
        storage.assign(desc.viewFormats.begin(), desc.viewFormats.end());
        desc.viewFormats = storage;
    }

} // namespace rachis::detail
