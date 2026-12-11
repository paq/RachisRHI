#pragma once

#include "Internal/VulkanValidationHelpers.h"

#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>
#include <volk.h>

namespace rachis::vulkan
{
    class VulkanSwapchainImageLease;
    struct LayoutWrite final
    {
        std::shared_ptr<std::vector<VkImageLayout>> submitted;
        std::size_t index = 0;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        std::shared_ptr<std::vector<TextureLayout>> submittedPublic;
        TextureLayout publicLayout = TextureLayout::undefined;
    };
    struct LayoutCell final
    {
        const std::vector<VkImageLayout>* submitted = nullptr;
        std::size_t index = 0;

        [[nodiscard]] bool operator==(const LayoutCell&) const noexcept = default;
    };
    struct LayoutCellHash final
    {
        [[nodiscard]] std::size_t operator()(const LayoutCell& cell) const noexcept
        {
            const auto pointer = std::hash<const void*>{}(cell.submitted);
            return pointer ^
                   (std::hash<std::size_t>{}(cell.index) + 0x9e3779b97f4a7c15ULL + (pointer << 6U) + (pointer >> 2U));
        }
    };
    struct LayoutEntryRequirement final
    {
        std::shared_ptr<std::vector<TextureLayout>> submittedPublic;
        std::size_t index = 0;
        TextureLayout layout = TextureLayout::undefined;
        TextureSubresource subresource{};
    };
    struct LayoutRequirement final
    {
        std::shared_ptr<std::vector<VkImageLayout>> submitted;
        std::shared_ptr<void> keepAlive;
        VkImage image = VK_NULL_HANDLE;
        VkImageAspectFlags aspectMask = 0;
        std::uint32_t mipLevel = 0;
        std::uint32_t arrayLayer = 0;
        std::size_t index = 0;
        VkImageLayout expectedLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        validation_detail::SubresourceTransferUse use = validation_detail::SubresourceTransferUse::copySource;
        bool hasSubsequentBarrier = false;
        VkImageLayout firstBarrierOldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    };
    struct CommandLayoutState final
    {
        std::vector<std::shared_ptr<VulkanSwapchainImageLease>> swapchainImages;
        std::vector<LayoutWrite> writes;
        std::unordered_map<LayoutCell, std::size_t, LayoutCellHash> writeIndex;
        std::vector<LayoutRequirement> transfers;
        std::unordered_map<LayoutCell, std::size_t, LayoutCellHash> transferIndex;
        std::vector<LayoutEntryRequirement> entries;
    };

    struct VulkanTrackedCommand final
    {
        VkCommandBuffer handle = VK_NULL_HANDLE;
        CommandLayoutState* state = nullptr;

        operator VkCommandBuffer() const noexcept
        {
            return handle;
        }
    };
} // namespace rachis::vulkan
