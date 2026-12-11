#pragma once

#include <Rachis/Resource.h>

#include <volk.h>

namespace rachis::vulkan
{

    [[nodiscard]] constexpr VkImageLayout shaderImageDescriptorLayout(TextureUsage usage,
                                                                      bool externallyVisible) noexcept
    {
        // Common permits both sampling and transfers. A transfer-capable or storage image
        // needs GENERAL for the same descriptor to remain usable in both public layouts.
        constexpr auto generalUsage = TextureUsage::copySource | TextureUsage::copyDestination | storageTextureUsages;
        return hasAny(usage, TextureUsage::sampled) && !hasAny(usage, generalUsage) && !externallyVisible
                   ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                   : VK_IMAGE_LAYOUT_GENERAL;
    }

    inline void ensureImageLayoutTransitionSourceScope(VkImageMemoryBarrier2& barrier) noexcept
    {
        if (barrier.oldLayout == barrier.newLayout)
        {
            return;
        }
        if (barrier.srcStageMask == VK_PIPELINE_STAGE_2_NONE && barrier.srcAccessMask == VK_ACCESS_2_NONE)
        {
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        }
        if (barrier.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && barrier.srcStageMask != VK_PIPELINE_STAGE_2_NONE)
        {
            barrier.srcAccessMask |= VK_ACCESS_2_MEMORY_WRITE_BIT;
        }
    }

} // namespace rachis::vulkan
