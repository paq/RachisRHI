#pragma once

#include "Internal/StageLinkage.h"
#include "Rachis/Error.h"
#include "Rachis/Pipeline.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rachis::metal
{

    struct MetalSpirvBinding final
    {
        ShaderBindingRequirement binding{};
        std::uint32_t metalIndex = 0;
    };

    struct MetalSpirvSpecializationConstant final
    {
        std::uint32_t id = 0;
        SpecializationConstantFormat format = SpecializationConstantFormat::unsignedInt32;
    };

    struct MetalSpirvTranslation final
    {
        std::string source;
        std::string entryPoint;
        std::vector<MetalSpirvBinding> bindings;
        std::optional<std::uint32_t> drawIndexMetalIndex;
        std::uint32_t pushConstantBytes = 0;
        std::uint32_t pushConstantMetalIndex = 0;
        std::vector<std::uint32_t> vertexInputLocations;
        std::optional<ShaderWorkgroupSize> workgroupSize;
        std::array<std::optional<std::uint32_t>, 3> workgroupSizeSpecIds;
        std::vector<detail::StageInterfaceVariable> stageInputs;
        std::vector<detail::StageInterfaceVariable> stageOutputs;
        std::vector<MetalSpirvSpecializationConstant> specializationConstants;
    };

    [[nodiscard]] Result<MetalSpirvTranslation> translateSpirvToMetal(
        std::span<const std::byte> spirv,
        std::string_view entryPoint,
        ShaderStage stage,
        std::span<const SpecializationConstant> moduleDefaults,
        bool flipVertexY,
        bool framebufferFetch);

} // namespace rachis::metal
