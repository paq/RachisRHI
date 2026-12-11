#pragma once

#include "Rachis/Error.h"
#include "Rachis/Pipeline.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rachis::d3d12
{

    struct D3D12RegisterRemap final
    {
        std::uint32_t set;
        std::uint32_t binding;
        std::uint32_t shaderRegister;
        friend auto operator<=>(const D3D12RegisterRemap&, const D3D12RegisterRemap&) = default;
    };

    struct D3D12SpirvSpecializationConstant final
    {
        std::uint32_t id = 0;
        SpecializationConstantFormat format = SpecializationConstantFormat::unsignedInt32;
    };

    struct D3D12SpirvModuleReflection final
    {
        std::vector<std::uint32_t> words;
        std::string entryPoint;
        std::vector<ShaderBindingRequirement> bindings;
        std::uint32_t pushConstantBytes = 0;
        std::vector<std::uint32_t> vertexInputLocations;
        std::optional<ShaderWorkgroupSize> workgroupSize;
        std::vector<D3D12SpirvSpecializationConstant> declaredConstants;
        std::vector<std::uint32_t> interfaceShapingSpecIds;
    };

    [[nodiscard]] Result<D3D12SpirvModuleReflection> reflectSpirvForD3D12(
        std::span<const std::byte> spirv,
        std::string_view entryPoint,
        ShaderStage stage,
        std::span<const SpecializationConstant> moduleDefaults);

    [[nodiscard]] Result<std::vector<std::byte>> compileSpirvToDxil(
        std::span<const std::uint32_t> spirvWords,
        std::string_view entryPoint,
        ShaderStage stage,
        std::span<const SpecializationConstant> specializationConstants,
        std::uint32_t pushRegister,
        std::uint32_t pushRegisterSpace,
        std::span<const D3D12RegisterRemap> remaps);

} // namespace rachis::d3d12
