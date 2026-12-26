#pragma once

#include "Internal/VulkanRenderCommands.h"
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
        VulkanRenderCommands* pending = nullptr;

        template<class F, class... Args>
        void emit(F function, Args... args) const noexcept
        {
            VulkanRenderCommands::emit(pending, handle, function, args...);
        }

        // Build pointer-bearing structures at replay time, after emit has copied the spans.
        void bindSets(const VolkDeviceTable& table,
                      VkPipelineBindPoint point,
                      VkPipelineLayout layout,
                      uint32_t first,
                      std::span<const VkDescriptorSet> sets,
                      std::span<const uint32_t> offsets) const noexcept
        {
            const auto count = static_cast<uint32_t>(sets.size());
            const auto dynamicCount = static_cast<uint32_t>(offsets.size());
            if (const auto fn = table.vkCmdBindDescriptorSets2)
            {
                const VkShaderStageFlags stages = point == VK_PIPELINE_BIND_POINT_COMPUTE ? VK_SHADER_STAGE_COMPUTE_BIT
                                                  : point == VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR
                                                      ? VK_SHADER_STAGE_RAYGEN_BIT_KHR
                                                      : VK_SHADER_STAGE_ALL_GRAPHICS;
                emit(
                    [=](VkCommandBuffer cb, const VkDescriptorSet* descriptors, const uint32_t* dynamic) {
                        const VkBindDescriptorSetsInfo info{VK_STRUCTURE_TYPE_BIND_DESCRIPTOR_SETS_INFO,
                                                            nullptr,
                                                            stages,
                                                            layout,
                                                            first,
                                                            count,
                                                            descriptors,
                                                            dynamicCount,
                                                            dynamic};
                        fn(cb, &info);
                    },
                    sets,
                    offsets);
                return;
            }
            emit(table.vkCmdBindDescriptorSets, point, layout, first, count, sets, dynamicCount, offsets);
        }

        void pushConstants(const VolkDeviceTable& table,
                           VkPipelineLayout layout,
                           VkShaderStageFlags stages,
                           uint32_t offset,
                           std::span<const std::byte> bytes) const noexcept
        {
            const auto size = static_cast<uint32_t>(bytes.size());
            if (const auto fn = table.vkCmdPushConstants2)
            {
                emit(
                    [=](VkCommandBuffer cb, const std::byte* data) {
                        const VkPushConstantsInfo info{
                            VK_STRUCTURE_TYPE_PUSH_CONSTANTS_INFO, nullptr, layout, stages, offset, size, data};
                        fn(cb, &info);
                    },
                    bytes);
                return;
            }
            emit(table.vkCmdPushConstants, layout, stages, offset, size, bytes);
        }

        void pipelineBarrier(PFN_vkCmdPipelineBarrier2 fn, const VkDependencyInfo& info) const noexcept
        {
            if (!pending)
            {
                fn(handle, &info);
                return;
            }
            emit(
                [fn,
                 flags = info.dependencyFlags,
                 m = info.memoryBarrierCount,
                 b = info.bufferMemoryBarrierCount,
                 i = info.imageMemoryBarrierCount](VkCommandBuffer cb,
                                                   const VkMemoryBarrier2* memory,
                                                   const VkBufferMemoryBarrier2* buffers,
                                                   const VkImageMemoryBarrier2* images) {
                    const VkDependencyInfo saved{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                                 .pNext = nullptr,
                                                 .dependencyFlags = flags,
                                                 .memoryBarrierCount = m,
                                                 .pMemoryBarriers = memory,
                                                 .bufferMemoryBarrierCount = b,
                                                 .pBufferMemoryBarriers = buffers,
                                                 .imageMemoryBarrierCount = i,
                                                 .pImageMemoryBarriers = images};
                    fn(cb, &saved);
                },
                std::span(info.pMemoryBarriers, info.memoryBarrierCount),
                std::span(info.pBufferMemoryBarriers, info.bufferMemoryBarrierCount),
                std::span(info.pImageMemoryBarriers, info.imageMemoryBarrierCount));
        }

        void debugLabel(PFN_vkCmdBeginDebugUtilsLabelEXT fn, VkDebugUtilsLabelEXT label) const noexcept
        {
            emit(
                [fn, label](VkCommandBuffer cb, const char* name) {
                    auto saved = label;
                    saved.pLabelName = name;
                    fn(cb, &saved);
                },
                std::span(label.pLabelName, std::strlen(label.pLabelName) + 1));
        }

        operator VkCommandBuffer() const noexcept
        {
            return handle;
        }
    };
} // namespace rachis::vulkan
