#pragma once

#include "Common/HandleTable.h"
#include "Internal/BackendDevice.h"
#include "Internal/DlssSizing.h"

namespace rachis::detail
{
    struct NgxFeature final
    {
        UpscalerDesc desc{};
        UpscalerRenderSizes sizes{};
        NVSDK_NGX_Handle* handle = nullptr;
        NVSDK_NGX_Parameter* parameters = nullptr;
        decltype(&NVSDK_NGX_D3D12_ReleaseFeature) releaseFeature = nullptr;
        decltype(&NVSDK_NGX_D3D12_DestroyParameters) destroyParameters = nullptr;

        void release() noexcept
        {
            const std::scoped_lock lock(ngxMutex);
            if (handle)
                releaseFeature(std::exchange(handle, nullptr));
            if (parameters)
                destroyParameters(std::exchange(parameters, nullptr));
        }
        ~NgxFeature()
        {
            release();
        }
    };

    class NgxUpscalers final
    {
    public:
        Result<UpscalerHandle> create(
            BackendDevice& device, const UpscalerDesc& desc, auto allocate, auto destroy, auto release, auto record)
        {
            auto sizes = device.queryUpscalerRenderSizes(desc.quality, desc.output);
            if (!sizes)
                return std::unexpected(std::move(sizes.error()));
            auto feature = std::make_shared<NgxFeature>();
            feature->desc = desc;
            feature->sizes = *sizes;
            feature->destroyParameters = destroy;
            feature->releaseFeature = release;
            auto pool = device.createCommandPool(
                {.queueType = QueueType::graphics, .maxCommandBuffers = 1, .label = "Upscaler creation"});
            if (!pool)
                return std::unexpected(std::move(pool.error()));
            struct PoolOwner final
            {
                BackendDevice& device;
                CommandPoolHandle handle;
                ~PoolOwner()
                {
                    static_cast<void>(device.destroyCommandPool(handle));
                }
            } owner{device, *pool};
            auto command = device.acquireCommandBuffer(*pool);
            if (!command)
                return std::unexpected(std::move(command.error()));
            NVSDK_NGX_DLSS_Create_Params params{};
            params.Feature = {sizes->optimal.width,
                              sizes->optimal.height,
                              desc.output.width,
                              desc.output.height,
                              ngxQuality(desc.quality)};
            params.InFeatureCreateFlags =
                (desc.hdr ? NVSDK_NGX_DLSS_Feature_Flags_IsHDR : 0) |
                (desc.reverseDepth ? NVSDK_NGX_DLSS_Feature_Flags_DepthInverted : 0) |
                (desc.renderSizeMotionVectors ? NVSDK_NGX_DLSS_Feature_Flags_MVLowRes : 0) |
                (desc.motionVectorsIncludeJitter ? NVSDK_NGX_DLSS_Feature_Flags_MVJittered : 0) |
                NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
            {
                const std::scoped_lock lock(ngxMutex);
                const auto allocated = allocate(&feature->parameters);
                if (NVSDK_NGX_FAILED(allocated) || !feature->parameters)
                    return std::unexpected(Error{ErrorCode::nativeFailure,
                                                 static_cast<std::int64_t>(allocated),
                                                 "NGX parameter allocation failed."});
                auto created = record(**command, *feature, params);
                if (!created)
                    return std::unexpected(std::move(created.error()));
            }
            auto submitted = device.submit(std::span{&*command, 1}, {});
            if (!submitted)
                return std::unexpected(std::move(submitted.error()));
            if (auto waited = device.wait(*submitted); !waited)
                return std::unexpected(std::move(waited.error()));
            device.collectGarbage();
            const std::scoped_lock lock(mutex_);
            std::erase_if(features_, [](const auto& item) { return item.expired(); });
            features_.emplace_back(feature);
            return handles_.emplace(std::move(feature));
        }

        Result<std::shared_ptr<NgxFeature>> get(UpscalerHandle handle)
        {
            const std::scoped_lock lock(mutex_);
            const auto* found = handles_.find(handle);
            if (!found)
                return std::unexpected(
                    Error{ErrorCode::invalidArgument, 0, "The upscaler handle is invalid or stale."});
            return *found;
        }

        Status destroy(UpscalerHandle handle)
        {
            const std::scoped_lock lock(mutex_);
            if (!handles_.erase(handle))
                return std::unexpected(
                    Error{ErrorCode::invalidArgument, 0, "The upscaler handle is invalid or stale."});
            return {};
        }

        void shutdown() noexcept
        {
            // Commands may still own a feature after its public handle was retired.
            for (const auto& weak : features_)
                if (auto feature = weak.lock())
                    feature->release();
            handles_.clear();
        }

    private:
        std::mutex mutex_;
        HandleTable<std::shared_ptr<NgxFeature>, UpscalerHandle> handles_;
        std::vector<std::weak_ptr<NgxFeature>> features_;
    };

    inline Status ngxResult(NVSDK_NGX_Result status, const char* operation)
    {
        if (NVSDK_NGX_FAILED(status))
            return std::unexpected(Error{ErrorCode::nativeFailure, static_cast<std::int64_t>(status), operation});
        return {};
    }

    struct UpscaleView final
    {
        TextureHandle texture{};
        TextureViewUsage usage{};
        Format format{};
        UpscalerExtent extent{};
        bool single2D = false;
    };

    inline Status validateUpscaleViews(const NgxFeature& feature,
                                       const UpscaleDesc& desc,
                                       const std::array<UpscaleView, 4>& views)
    {
        const auto& size = desc.renderSize;
        const auto& limits = feature.sizes;
        if (size.width < limits.minimum.width || size.height < limits.minimum.height ||
            size.width > limits.maximum.width || size.height > limits.maximum.height)
            return std::unexpected(
                Error{ErrorCode::invalidArgument, 0, "Render size is outside the dynamic resolution range."});
        for (std::size_t index = 0; index < views.size(); ++index)
        {
            const auto& view = views[index];
            const bool output = index == 3;
            if (!view.single2D || view.usage != (output ? TextureViewUsage::storage : TextureViewUsage::sampled))
                return std::unexpected(
                    Error{ErrorCode::invalidArgument,
                          0,
                          "Upscaling requires single-sample 2D sampled inputs and a storage output."});
            if (!output && view.texture == views.back().texture)
                return std::unexpected(Error{ErrorCode::invalidArgument, 0, "An upscaler input aliases the output."});
            const bool fullSize = output || (index == 2 && !feature.desc.renderSizeMotionVectors);
            const auto extent = fullSize ? feature.desc.output : size;
            const auto x = fullSize ? 0U : desc.renderX;
            const auto y = fullSize ? 0U : desc.renderY;
            if (extent.width > view.extent.width || extent.height > view.extent.height ||
                x > view.extent.width - extent.width || y > view.extent.height - extent.height ||
                (output && (view.extent.width != extent.width || view.extent.height != extent.height)))
                return std::unexpected(
                    Error{ErrorCode::invalidArgument, 0, "An upscaler texture does not contain its requested region."});
        }
        if (views[1].format != Format::d32Float && views[1].format != Format::d16Unorm &&
            views[1].format != Format::r32Float)
            return std::unexpected(
                Error{ErrorCode::invalidArgument, 0, "Upscaling requires a depth or single-channel float input."});
        if (views[2].format != Format::rg16Float && views[2].format != Format::rg32Float)
            return std::unexpected(Error{
                ErrorCode::invalidArgument, 0, "Upscaling requires two-component floating-point motion vectors."});
        const auto color = [](Format f) {
            return f == Format::rgba16Float || f == Format::rgba32Float || f == Format::rgba8Unorm;
        };
        if (!color(views[0].format) || !color(views[3].format))
            return std::unexpected(
                Error{ErrorCode::invalidArgument, 0, "Upscaling requires RGBA color input and output."});
        return {};
    }

    inline void setNgxEvaluation(auto& eval, const NgxFeature& feature, const UpscaleDesc& desc)
    {
        eval.InRenderSubrectDimensions = {desc.renderSize.width, desc.renderSize.height};
        eval.InColorSubrectBase = {desc.renderX, desc.renderY};
        eval.InDepthSubrectBase = eval.InColorSubrectBase;
        if (feature.desc.renderSizeMotionVectors)
            eval.InMVSubrectBase = eval.InColorSubrectBase;
        eval.InJitterOffsetX = desc.jitterX;
        eval.InJitterOffsetY = desc.jitterY;
        eval.InMVScaleX = desc.motionScaleX;
        eval.InMVScaleY = desc.motionScaleY;
        eval.InPreExposure = desc.preExposure;
        eval.InReset = desc.reset;
    }
} // namespace rachis::detail
