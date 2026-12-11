#pragma once

#include "Internal/InstanceSurface.h"

#include <memory>
#include <vector>

namespace rachis::d3d12
{

    [[nodiscard]] Result<std::shared_ptr<detail::InstanceSurfaceState>> createInstanceSurface(const SurfaceDesc& desc);
    [[nodiscard]] Result<std::vector<AdapterInfo>> enumerateAdapters();
    [[nodiscard]] Result<std::unique_ptr<detail::BackendDevice>> createDevice(const DeviceDesc& desc);

} // namespace rachis::d3d12
