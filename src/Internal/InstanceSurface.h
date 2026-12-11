#pragma once

#include "Internal/BackendDevice.h"

namespace rachis::detail
{
    struct InstanceState;
    class InstanceSurfaceState
    {
    public:
        InstanceSurfaceState(Backend backend, const SurfaceDesc& desc)
            : backend_(backend), kind_(desc.kind), window_(desc.windowHandle), display_(desc.displayHandle),
              label_(desc.label)
        {
        }
        virtual ~InstanceSurfaceState() = default;
        virtual Result<std::vector<AdapterInfo>> enumerateAdapters() const
        {
            return rachis::enumerateAdapters(backend_);
        }
        virtual Result<SurfaceHandle> attach(BackendDevice& device)
        {
            return device.createSurface(description());
        }

    protected:
        [[nodiscard]] SurfaceDesc description() const
        {
            return {kind_, window_, display_, label_};
        }

    private:
        Backend backend_;
        SurfaceKind kind_;
        void* window_;
        void* display_;
        std::string label_;
    };
} // namespace rachis::detail
