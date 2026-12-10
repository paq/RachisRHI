#pragma once

#include "Rachis/Error.h"
#include "Rachis/Pipeline.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace rachis::detail
{

    [[nodiscard]] inline Result<std::vector<SpecializationConstant>> normalizeSpecializationConstants(
        std::span<const SpecializationConstant> constants)
    {
        if (constants.size() > maxSpecializationConstants)
        {
            return std::unexpected(Error{
                ErrorCode::invalidArgument,
                0,
                "A shader specialization set exceeds the portable constant-count limit.",
            });
        }
        std::vector<SpecializationConstant> result(constants.begin(), constants.end());
        for (auto& constant : result)
        {
            switch (constant.format)
            {
            case SpecializationConstantFormat::boolean:
                constant.valueBits = constant.valueBits != 0 ? 1U : 0U;
                break;
            case SpecializationConstantFormat::float32:
            case SpecializationConstantFormat::signedInt32:
            case SpecializationConstantFormat::unsignedInt32:
                break;
            default:
                return std::unexpected(Error{
                    ErrorCode::invalidArgument,
                    0,
                    "A shader specialization constant has an invalid format.",
                });
            }
        }
        std::ranges::sort(result, {}, &SpecializationConstant::id);
        if (std::ranges::adjacent_find(result, {}, &SpecializationConstant::id) != result.end())
        {
            return std::unexpected(Error{
                ErrorCode::invalidArgument,
                0,
                "Shader specialization constant IDs must be unique within one value set.",
            });
        }
        return result;
    }

    template<class Declares>
    [[nodiscard]] std::vector<SpecializationConstant> mergeSpecializationConstants(
        std::span<const SpecializationConstant> moduleDefaults,
        std::span<const SpecializationConstant> pipelineValues,
        const Declares& declares)
    {
        std::vector<SpecializationConstant> merged;
        merged.reserve(moduleDefaults.size() + pipelineValues.size());
        for (const auto& constant : pipelineValues)
        {
            if (declares(constant.id))
            {
                merged.push_back(constant);
            }
        }
        for (const auto& constant : moduleDefaults)
        {
            if (std::ranges::find(merged, constant.id, &SpecializationConstant::id) == merged.end())
            {
                merged.push_back(constant);
            }
        }
        std::ranges::sort(merged, {}, &SpecializationConstant::id);
        return merged;
    }

} // namespace rachis::detail
