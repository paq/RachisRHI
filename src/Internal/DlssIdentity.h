#pragma once

#include <Rachis/Device.h>
#include <filesystem>
#include <mutex>
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_params.h>

namespace rachis::detail
{
    inline std::mutex ngxMutex;

    inline std::wstring ngxDataPath(const DeviceDesc& desc)
    {
        if (!desc.enableDlss || desc.dlssProjectId.empty() || desc.dlssDataPath.empty() ||
            desc.dlssEngineType > DlssEngineType::omniverse)
        {
            return {};
        }
        try
        {
            const std::u8string utf8(desc.dlssDataPath.begin(), desc.dlssDataPath.end());
            return std::filesystem::path(utf8).wstring();
        }
        catch (const std::filesystem::filesystem_error&)
        {
            return {};
        }
    }

    inline bool ngxSupportsSuperSampling(auto getParameters, auto destroyParameters)
    {
        NVSDK_NGX_Parameter* parameters = nullptr;
        if (NVSDK_NGX_FAILED(getParameters(&parameters)) || parameters == nullptr)
        {
            return false;
        }
        int available = 0;
        const auto result = parameters->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
        destroyParameters(parameters);
        return NVSDK_NGX_SUCCEED(result) && available != 0;
    }
} // namespace rachis::detail
