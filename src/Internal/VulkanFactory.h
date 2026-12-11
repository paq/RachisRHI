#pragma once

#include "Internal/InstanceSurface.h"

#include <memory>
#include <vector>

namespace rachis::vulkan
{

    struct VulkanInstanceInfo;
    [[nodiscard]] Result<std::shared_ptr<VulkanInstanceInfo>> createSharedInstance(const DeviceDesc& desc);
    [[nodiscard]] Result<std::vector<AdapterInfo>> enumerateAdapters(VulkanInstanceInfo& instance);
    [[nodiscard]] Result<std::shared_ptr<detail::InstanceSurfaceState>> createInstanceSurface(
        std::shared_ptr<VulkanInstanceInfo> instance, const SurfaceDesc& desc);
    [[nodiscard]] Result<std::unique_ptr<detail::BackendDevice>> createDevice(
        const DeviceDesc& desc, std::shared_ptr<VulkanInstanceInfo> instance);
    [[nodiscard]] Result<std::vector<AdapterInfo>> enumerateAdapters();
    [[nodiscard]] Result<std::unique_ptr<detail::BackendDevice>> createDevice(const DeviceDesc& desc);

} // namespace rachis::vulkan
