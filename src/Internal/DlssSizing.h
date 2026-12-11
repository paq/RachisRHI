#pragma once

#include "Internal/DlssIdentity.h"

#include <nvsdk_ngx_helpers.h>

namespace rachis::detail
{
    [[nodiscard]] inline NVSDK_NGX_PerfQuality_Value ngxQuality(UpscalerQuality quality) noexcept
    {
        switch (quality)
        {
        case UpscalerQuality::native:
            return NVSDK_NGX_PerfQuality_Value_DLAA;
        case UpscalerQuality::quality:
            return NVSDK_NGX_PerfQuality_Value_MaxQuality;
        case UpscalerQuality::balanced:
            return NVSDK_NGX_PerfQuality_Value_Balanced;
        case UpscalerQuality::performance:
            return NVSDK_NGX_PerfQuality_Value_MaxPerf;
        case UpscalerQuality::ultraPerformance:
            return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
        }
        return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    }

    [[nodiscard]] inline Result<UpscalerRenderSizes> ngxRenderSizes(UpscalerQuality quality,
                                                                    UpscalerExtent output,
                                                                    auto getParameters,
                                                                    auto destroyParameters)
    {
        if (quality == UpscalerQuality::native)
            return UpscalerRenderSizes{output, output, output};
        const std::scoped_lock lock(ngxMutex);
        NVSDK_NGX_Parameter* parameters = nullptr;
        auto status = getParameters(&parameters);
        if (NVSDK_NGX_FAILED(status) || !parameters)
            return std::unexpected(Error{ErrorCode::nativeFailure,
                                         static_cast<std::int64_t>(status),
                                         "NGX capability parameters are unavailable."});
        UpscalerRenderSizes sizes{};
        float sharpness = 0;
        status = NGX_DLSS_GET_OPTIMAL_SETTINGS(parameters,
                                               output.width,
                                               output.height,
                                               ngxQuality(quality),
                                               &sizes.optimal.width,
                                               &sizes.optimal.height,
                                               &sizes.maximum.width,
                                               &sizes.maximum.height,
                                               &sizes.minimum.width,
                                               &sizes.minimum.height,
                                               &sharpness);
        destroyParameters(parameters);
        if (NVSDK_NGX_FAILED(status) || sizes.minimum.width == 0 || sizes.minimum.height == 0 ||
            sizes.minimum.width > sizes.optimal.width || sizes.minimum.height > sizes.optimal.height ||
            sizes.maximum.width < sizes.optimal.width || sizes.maximum.height < sizes.optimal.height)
            return std::unexpected(Error{ErrorCode::unsupported,
                                         static_cast<std::int64_t>(status),
                                         "NGX could not provide render sizes for the requested mode."});
        return sizes;
    }
} // namespace rachis::detail
