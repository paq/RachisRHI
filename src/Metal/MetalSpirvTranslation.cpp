#include "Internal/MetalSpirvTranslation.h"
#include "Common/CombinedBindings.h"

#include <spirv_msl.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <limits>
#include <new>
#include <string>
#include <utility>

namespace rachis::metal
{

    namespace
    {

        namespace sc = SPIRV_CROSS_NAMESPACE;
        namespace spv = SPIRV_CROSS_SPV_HEADER_NAMESPACE;

        inline constexpr std::uint32_t spirvMagic = 0x07230203U;
        inline constexpr std::uint32_t pushConstantBufferIndex = 0;
        inline constexpr std::uint32_t firstResourceBufferIndex = 1;
        inline constexpr std::uint32_t maxBufferIndices = 31;
        inline constexpr std::uint32_t maxTextureIndices = 128;
        inline constexpr std::uint32_t maxSamplerIndices = 16;
        inline constexpr std::uint32_t maxStageInterfaceLocations = 1024;

        [[nodiscard]] Error translationError(ErrorCode code, std::string message)
        {
            return Error{code, 0, std::move(message)};
        }

        [[nodiscard]] Result<spv::ExecutionModel> executionModelFor(ShaderStage stage)
        {
            switch (stage)
            {
            case ShaderStage::vertex:
                return spv::ExecutionModelVertex;
            case ShaderStage::pixel:
                return spv::ExecutionModelFragment;
            case ShaderStage::compute:
                return spv::ExecutionModelGLCompute;
            case ShaderStage::task:
                return spv::ExecutionModelTaskEXT;
            case ShaderStage::mesh:
                return spv::ExecutionModelMeshEXT;
            default:
                return std::unexpected(translationError(
                    ErrorCode::unsupported, "The requested SPIR-V execution model is unavailable on Metal."));
            }
        }

        [[nodiscard]] Result<std::vector<std::uint32_t>> spirvWords(std::span<const std::byte> spirv)
        {
            if (spirv.size() < 5 * sizeof(std::uint32_t) || spirv.size() % sizeof(std::uint32_t) != 0)
            {
                return std::unexpected(translationError(
                    ErrorCode::invalidArgument, "SPIR-V code must be a whole number of 32-bit words with a header."));
            }
            std::vector<std::uint32_t> words(spirv.size() / sizeof(std::uint32_t));
            std::memcpy(words.data(), spirv.data(), spirv.size());
            if (words.front() != spirvMagic)
            {
                return std::unexpected(
                    translationError(ErrorCode::invalidArgument, "The shader code is not SPIR-V (bad magic number)."));
            }
            return words;
        }

        enum class MetalArgumentClass : std::uint8_t
        {
            buffer,
            texture,
            sampler,
            combinedImageSampler,
        };

        struct ReflectedBinding final
        {
            ShaderBindingRequirement binding{};
            MetalArgumentClass argumentClass = MetalArgumentClass::buffer;
        };

        [[nodiscard]] Result<std::uint32_t> arrayCount(const sc::CompilerMSL& compiler, const sc::SPIRType& type)
        {
            if (type.array.empty())
            {
                return 1U;
            }
            if (type.array.size() != 1)
            {
                return std::unexpected(translationError(
                    ErrorCode::unsupported, "Metal does not translate multidimensional arrays of SPIR-V resources."));
            }
            if (!type.array_size_literal.front())
            {
                return std::unexpected(translationError(
                    ErrorCode::unsupported,
                    "Metal does not translate SPIR-V resource arrays sized by a specialization constant."));
            }
            if (type.array.front() == 0)
            {
                return unboundedBindingCount;
            }
            (void)compiler;
            return type.array.front();
        }

        [[nodiscard]] Status appendBindings(const sc::CompilerMSL& compiler,
                                            const sc::SmallVector<sc::Resource>& resources,
                                            std::vector<ReflectedBinding>& out,
                                            auto&& classify)
        {
            for (const auto& resource : resources)
            {
                const auto& type = compiler.get_type(resource.type_id);
                auto count = arrayCount(compiler, type);
                if (!count)
                {
                    return std::unexpected(std::move(count.error()));
                }
                auto kind = classify(resource, compiler.get_type(resource.base_type_id));
                if (!kind)
                {
                    return std::unexpected(std::move(kind.error()));
                }
                out.push_back(ReflectedBinding{
                    .binding =
                        ShaderBindingRequirement{
                            .set = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet),
                            .binding = compiler.get_decoration(resource.id, spv::DecorationBinding),
                            .type = kind->first,
                            .count = *count,
                        },
                    .argumentClass = kind->second,
                });
            }
            return {};
        }

        using ResourceKind = std::pair<ShaderResourceType, MetalArgumentClass>;

        [[nodiscard]] Status rejectUnsupportedResources(const sc::ShaderResources& resources)
        {
            if (!resources.atomic_counters.empty() || !resources.shader_record_buffers.empty() ||
                !resources.gl_plain_uniforms.empty() || !resources.tensors.empty())
            {
                return std::unexpected(
                    translationError(ErrorCode::unsupported,
                                     "The SPIR-V module uses a resource kind that Metal does not translate (atomic "
                                     "counters, shader records, plain uniforms, or tensors)."));
            }
            return {};
        }

        [[nodiscard]] Result<std::vector<ReflectedBinding>> reflectBindings(const sc::CompilerMSL& compiler,
                                                                            const sc::ShaderResources& resources)
        {
            std::vector<ReflectedBinding> bindings;
            const auto buffer = [](ShaderResourceType type) -> Result<ResourceKind> {
                return ResourceKind{type, MetalArgumentClass::buffer};
            };
            if (auto status = appendBindings(compiler,
                                             resources.acceleration_structures,
                                             bindings,
                                             [&](const sc::Resource&, const sc::SPIRType&) {
                                                 return buffer(ShaderResourceType::accelerationStructure);
                                             });
                !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            if (auto status = appendBindings(compiler,
                                             resources.uniform_buffers,
                                             bindings,
                                             [&](const sc::Resource&, const sc::SPIRType&) {
                                                 return buffer(ShaderResourceType::uniformBuffer);
                                             });
                !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            if (auto status = appendBindings(compiler,
                                             resources.storage_buffers,
                                             bindings,
                                             [&](const sc::Resource& resource, const sc::SPIRType&) {
                                                 const auto flags = compiler.get_buffer_block_flags(resource.id);
                                                 return buffer(flags.get(spv::DecorationNonWritable)
                                                                   ? ShaderResourceType::readOnlyStorageBuffer
                                                                   : ShaderResourceType::storageBuffer);
                                             });
                !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            const auto texture = [](ShaderResourceType type, const sc::SPIRType& base) -> Result<ResourceKind> {
                if (base.image.dim == spv::DimBuffer)
                    return ResourceKind{type == ShaderResourceType::storageTexture
                                            ? ShaderResourceType::storageTexelBuffer
                                            : ShaderResourceType::uniformTexelBuffer,
                                        MetalArgumentClass::texture};
                if (base.image.dim == spv::DimSubpassData)
                {
                    return std::unexpected(
                        translationError(ErrorCode::unsupported, "Metal does not translate SPIR-V subpass inputs."));
                }
                return ResourceKind{type, MetalArgumentClass::texture};
            };
            if (auto status = appendBindings(compiler,
                                             resources.sampled_images,
                                             bindings,
                                             [](const sc::Resource&, const sc::SPIRType& base) -> Result<ResourceKind> {
                                                 if (base.image.dim == spv::DimBuffer)
                                                     return ResourceKind{ShaderResourceType::uniformTexelBuffer,
                                                                         MetalArgumentClass::texture};
                                                 return ResourceKind{ShaderResourceType::sampledTexture,
                                                                     MetalArgumentClass::combinedImageSampler};
                                             });
                !status)
                return std::unexpected(std::move(status.error()));
            if (auto status = appendBindings(compiler,
                                             resources.subpass_inputs,
                                             bindings,
                                             [](const sc::Resource&, const sc::SPIRType&) -> Result<ResourceKind> {
                                                 return ResourceKind{ShaderResourceType::sampledTexture,
                                                                     MetalArgumentClass::texture};
                                             });
                !status)
                return std::unexpected(std::move(status.error()));
            if (auto status = appendBindings(compiler,
                                             resources.separate_images,
                                             bindings,
                                             [&](const sc::Resource&, const sc::SPIRType& base) {
                                                 return texture(base.image.ms ? ShaderResourceType::multisampledTexture
                                                                              : ShaderResourceType::sampledTexture,
                                                                base);
                                             });
                !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            if (auto status = appendBindings(compiler,
                                             resources.storage_images,
                                             bindings,
                                             [&](const sc::Resource&, const sc::SPIRType& base) {
                                                 return texture(ShaderResourceType::storageTexture, base);
                                             });
                !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            if (auto status = appendBindings(compiler,
                                             resources.separate_samplers,
                                             bindings,
                                             [&](const sc::Resource&, const sc::SPIRType&) -> Result<ResourceKind> {
                                                 return ResourceKind{ShaderResourceType::sampler,
                                                                     MetalArgumentClass::sampler};
                                             });
                !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            std::ranges::sort(bindings, [](const ReflectedBinding& left, const ReflectedBinding& right) {
                return left.binding.set != right.binding.set ? left.binding.set < right.binding.set
                                                             : left.binding.binding < right.binding.binding;
            });
            const auto duplicate =
                std::ranges::adjacent_find(bindings, [](const ReflectedBinding& left, const ReflectedBinding& right) {
                    return left.binding.set == right.binding.set && left.binding.binding == right.binding.binding;
                });
            if (duplicate != bindings.end())
            {
                return std::unexpected(translationError(ErrorCode::invalidArgument,
                                                        "Two SPIR-V resources share one descriptor set and binding."));
            }
            for (const auto& binding : bindings)
            {
                if (binding.binding.set >= maxBindingSets)
                {
                    return std::unexpected(translationError(ErrorCode::invalidArgument,
                                                            "A SPIR-V resource uses a descriptor set above 3."));
                }
            }
            return bindings;
        }

        [[nodiscard]] Result<std::vector<MetalSpirvBinding>> assignMetalIndices(
            sc::CompilerMSL& compiler,
            spv::ExecutionModel model,
            std::span<const ReflectedBinding> bindings,
            std::uint32_t firstBufferIndex)
        {
            std::uint32_t nextBuffer = firstBufferIndex;
            std::uint32_t nextTexture = 0;
            std::uint32_t nextSampler = 0;
            std::vector<MetalSpirvBinding> assigned;
            assigned.reserve(bindings.size());
            for (const auto& reflected : bindings)
            {
                sc::MSLResourceBinding binding{};
                binding.stage = model;
                binding.desc_set = reflected.binding.set;
                binding.binding = reflected.binding.binding;
                binding.count = reflected.binding.count;
                if (reflected.binding.count == unboundedBindingCount)
                {
                    if (reflected.argumentClass == MetalArgumentClass::combinedImageSampler)
                        return std::unexpected(translationError(
                            ErrorCode::unsupported,
                            "An unbounded combined image sampler requires two variable bindings in a set."));
                    if (nextBuffer >= maxBufferIndices)
                        return std::unexpected(
                            translationError(ErrorCode::unsupported,
                                             "The SPIR-V argument buffer exceeds Metal's buffer argument limit."));
                    // SPIRV-Cross selects the index field by element type, but emits a buffer
                    // argument for the descriptor array. A zero count preserves its runtime size.
                    binding.count = 0;
                    binding.msl_buffer = nextBuffer;
                    binding.msl_texture = nextBuffer;
                    binding.msl_sampler = nextBuffer;
                    compiler.add_msl_resource_binding(binding);
                    assigned.push_back({.binding = reflected.binding, .metalIndex = nextBuffer++});
                    continue;
                }
                std::uint32_t* next = nullptr;
                std::uint32_t limit = 0;
                switch (reflected.argumentClass)
                {
                case MetalArgumentClass::buffer:
                    next = &nextBuffer;
                    limit = maxBufferIndices;
                    binding.msl_buffer = nextBuffer;
                    break;
                case MetalArgumentClass::combinedImageSampler: {
                    auto sampler = reflected.binding;
                    sampler.type = ShaderResourceType::sampler;
                    sampler.binding = detail::companionSamplerBinding(sampler.binding);
                    if (std::ranges::any_of(bindings, [&](const auto& candidate) {
                            return candidate.binding.set == sampler.set && candidate.binding.binding == sampler.binding;
                        }))
                        return std::unexpected(
                            translationError(ErrorCode::invalidArgument,
                                             "The companion sampler binding collides with another SPIR-V resource."));
                    if (sampler.count > maxSamplerIndices - nextSampler)
                        return std::unexpected(
                            translationError(ErrorCode::unsupported,
                                             "The combined SPIR-V samplers exceed Metal's sampler argument limit."));
                    binding.msl_sampler = nextSampler;
                    assigned.push_back({.binding = sampler, .metalIndex = nextSampler});
                    nextSampler += sampler.count;
                    [[fallthrough]];
                }
                case MetalArgumentClass::texture:
                    next = &nextTexture;
                    limit = maxTextureIndices;
                    binding.msl_texture = nextTexture;
                    break;
                case MetalArgumentClass::sampler:
                    next = &nextSampler;
                    limit = maxSamplerIndices;
                    binding.msl_sampler = nextSampler;
                    break;
                }
                if (reflected.binding.count > limit - *next)
                {
                    return std::unexpected(
                        translationError(ErrorCode::unsupported,
                                         "The SPIR-V shader's resources do not fit one Metal stage's argument table."));
                }
                assigned.push_back(MetalSpirvBinding{.binding = reflected.binding, .metalIndex = *next});
                *next += reflected.binding.count;
                compiler.add_msl_resource_binding(binding);
            }
            return assigned;
        }

        [[nodiscard]] std::optional<detail::StageComponentType> componentType(const sc::SPIRType& type)
        {
            switch (type.basetype)
            {
            case sc::SPIRType::Half:
                return detail::StageComponentType::float16;
            case sc::SPIRType::Float:
                return detail::StageComponentType::float32;
            case sc::SPIRType::Double:
                return detail::StageComponentType::float64;
            case sc::SPIRType::Short:
                return detail::StageComponentType::sint16;
            case sc::SPIRType::Int:
                return detail::StageComponentType::sint32;
            case sc::SPIRType::Int64:
                return detail::StageComponentType::sint64;
            case sc::SPIRType::UShort:
                return detail::StageComponentType::uint16;
            case sc::SPIRType::UInt:
                return detail::StageComponentType::uint32;
            case sc::SPIRType::UInt64:
                return detail::StageComponentType::uint64;
            default:
                return std::nullopt;
            }
        }

        [[nodiscard]] Result<std::uint32_t> checkedStageArrayElements(const sc::SPIRType& type)
        {
            std::uint32_t count = 1;
            for (std::size_t index = 0; index < type.array.size(); ++index)
            {
                if (!type.array_size_literal[index])
                {
                    return std::unexpected(translationError(
                        ErrorCode::unsupported,
                        "Metal does not translate SPIR-V stage interface arrays sized by a specialization constant."));
                }
                const std::uint32_t dim = type.array[index];
                if (dim == 0 || dim > maxStageInterfaceLocations / count)
                {
                    return std::unexpected(translationError(
                        ErrorCode::invalidArgument,
                        "A SPIR-V stage input or output array exceeds the stage interface location limit."));
                }
                count *= dim;
            }
            return count;
        }

        [[nodiscard]] Result<std::uint32_t> appendStageType(const sc::CompilerMSL& compiler,
                                                            const sc::SPIRType& type,
                                                            std::optional<std::uint32_t> baseLocation,
                                                            std::uint32_t firstComponent,
                                                            std::uint32_t depth,
                                                            std::vector<detail::StageInterfaceVariable>& out)
        {
            if (depth > 8U)
            {
                return std::unexpected(translationError(
                    ErrorCode::invalidArgument, "A SPIR-V stage input or output exceeds nesting depth limits."));
            }
            auto elements = checkedStageArrayElements(type);
            if (!elements)
            {
                return std::unexpected(std::move(elements.error()));
            }
            if (type.basetype == sc::SPIRType::Struct)
            {
                std::uint32_t totalConsumed = 0;
                for (std::uint32_t element = 0; element < *elements; ++element)
                {
                    std::uint32_t elementConsumed = 0;
                    for (std::uint32_t member = 0; member < type.member_types.size(); ++member)
                    {
                        if (compiler.has_member_decoration(type.self, member, spv::DecorationBuiltIn))
                        {
                            continue;
                        }
                        const bool hasMemberLoc =
                            compiler.has_member_decoration(type.self, member, spv::DecorationLocation);
                        std::optional<std::uint32_t> memberLocation;
                        std::uint32_t memberComponent = 0;
                        if (hasMemberLoc)
                        {
                            if (*elements > 1U)
                            {
                                return std::unexpected(translationError(
                                    ErrorCode::unsupported,
                                    "Arrayed SPIR-V stage structs with explicit member locations are not supported."));
                            }
                            memberLocation = compiler.get_member_decoration(type.self, member, spv::DecorationLocation);
                            memberComponent =
                                compiler.get_member_decoration(type.self, member, spv::DecorationComponent);
                        }
                        else if (baseLocation.has_value())
                        {
                            const std::uint32_t offset = totalConsumed + elementConsumed;
                            if (*baseLocation > std::numeric_limits<std::uint32_t>::max() - offset)
                            {
                                return std::unexpected(translationError(
                                    ErrorCode::invalidArgument,
                                    "A SPIR-V stage input or output location overflows 32-bit bounds."));
                            }
                            memberLocation = *baseLocation + offset;
                            memberComponent =
                                compiler.has_member_decoration(type.self, member, spv::DecorationComponent)
                                    ? compiler.get_member_decoration(type.self, member, spv::DecorationComponent)
                                    : 0U;
                        }
                        else
                        {
                            continue;
                        }
                        const auto& memberType = compiler.get_type(type.member_types[member]);
                        auto consumed =
                            appendStageType(compiler, memberType, memberLocation, memberComponent, depth + 1U, out);
                        if (!consumed)
                        {
                            return std::unexpected(std::move(consumed.error()));
                        }
                        if (*consumed > maxStageInterfaceLocations - elementConsumed)
                        {
                            return std::unexpected(translationError(
                                ErrorCode::invalidArgument,
                                "A SPIR-V stage input or output exceeds the stage interface location limit."));
                        }
                        elementConsumed += *consumed;
                    }
                    if (elementConsumed > maxStageInterfaceLocations - totalConsumed)
                    {
                        return std::unexpected(translationError(
                            ErrorCode::invalidArgument,
                            "A SPIR-V stage input or output exceeds the stage interface location limit."));
                    }
                    totalConsumed += elementConsumed;
                }
                return totalConsumed;
            }
            if (!baseLocation.has_value())
            {
                return 0U;
            }
            const auto component = componentType(type);
            if (!component)
            {
                return std::unexpected(translationError(ErrorCode::unsupported,
                                                        "A SPIR-V stage input or output has an unsupported type."));
            }
            const std::uint32_t columns = (std::max)(type.columns, 1U);
            if (columns > maxStageInterfaceLocations / *elements)
            {
                return std::unexpected(
                    translationError(ErrorCode::invalidArgument,
                                     "A SPIR-V stage input or output exceeds the stage interface location limit."));
            }
            const std::uint32_t locations = *elements * columns;
            if (locations > maxStageInterfaceLocations - out.size() ||
                *baseLocation > std::numeric_limits<std::uint32_t>::max() - locations)
            {
                return std::unexpected(
                    translationError(ErrorCode::invalidArgument,
                                     "A SPIR-V stage input or output exceeds the stage interface location limit."));
            }
            for (std::uint32_t offset = 0; offset < locations; ++offset)
            {
                out.push_back(detail::StageInterfaceVariable{
                    .location = *baseLocation + offset,
                    .firstComponent = firstComponent,
                    .componentCount = (std::min)(type.vecsize, detail::stageComponentsPerLocation),
                    .componentType = *component,
                });
            }
            return locations;
        }

        [[nodiscard]] Status reflectStageVariables(const sc::CompilerMSL& compiler,
                                                   const sc::SmallVector<sc::Resource>& resources,
                                                   std::vector<detail::StageInterfaceVariable>& out)
        {
            for (const auto& resource : resources)
            {
                if (compiler.has_decoration(resource.id, spv::DecorationBuiltIn))
                {
                    continue;
                }
                const auto& type = compiler.get_type(resource.type_id);
                std::optional<std::uint32_t> baseLocation;
                if (compiler.has_decoration(resource.id, spv::DecorationLocation))
                {
                    baseLocation = compiler.get_decoration(resource.id, spv::DecorationLocation);
                }
                const auto firstComponent = compiler.get_decoration(resource.id, spv::DecorationComponent);
                auto consumed = appendStageType(compiler, type, baseLocation, firstComponent, 0, out);
                if (!consumed)
                {
                    return std::unexpected(std::move(consumed.error()));
                }
            }
            std::ranges::sort(
                out, [](const detail::StageInterfaceVariable& left, const detail::StageInterfaceVariable& right) {
                    return left.location != right.location ? left.location < right.location
                                                           : left.firstComponent < right.firstComponent;
                });
            return {};
        }

        [[nodiscard]] Result<std::vector<std::uint32_t>> reflectVertexInputLocations(
            const sc::CompilerMSL& compiler, const sc::SmallVector<sc::Resource>& inputs)
        {
            std::vector<std::uint32_t> locations;
            for (const auto& input : inputs)
            {
                if (compiler.has_decoration(input.id, spv::DecorationBuiltIn))
                {
                    continue;
                }
                const auto& type = compiler.get_type(input.type_id);
                if (type.basetype == sc::SPIRType::Struct)
                {
                    return std::unexpected(translationError(ErrorCode::invalidArgument,
                                                            "Struct-typed SPIR-V vertex inputs are not supported."));
                }
                auto elements = checkedStageArrayElements(type);
                if (!elements)
                {
                    return std::unexpected(std::move(elements.error()));
                }
                const std::uint32_t columns = (std::max)(type.columns, 1U);
                if (columns > maxVertexAttributes / *elements)
                {
                    return std::unexpected(translationError(
                        ErrorCode::invalidArgument, "A SPIR-V vertex input location exceeds the attribute limit."));
                }
                const std::uint32_t first = compiler.get_decoration(input.id, spv::DecorationLocation);
                const std::uint32_t count = *elements * columns;
                if (first >= maxVertexAttributes || count > maxVertexAttributes - first)
                {
                    return std::unexpected(translationError(
                        ErrorCode::invalidArgument, "A SPIR-V vertex input location exceeds the attribute limit."));
                }
                for (std::uint32_t offset = 0; offset < count; ++offset)
                {
                    locations.push_back(first + offset);
                }
            }
            std::ranges::sort(locations);
            const auto duplicates = std::ranges::unique(locations);
            locations.erase(duplicates.begin(), duplicates.end());
            return locations;
        }

        [[nodiscard]] std::optional<SpecializationConstantFormat> specializationFormat(const sc::SPIRType& type)
        {
            if (!type.array.empty() || type.vecsize != 1 || type.columns != 1)
            {
                return std::nullopt;
            }
            switch (type.basetype)
            {
            case sc::SPIRType::Boolean:
                return SpecializationConstantFormat::boolean;
            case sc::SPIRType::Float:
                return type.width == 32 ? std::optional{SpecializationConstantFormat::float32} : std::nullopt;
            case sc::SPIRType::Int:
                return type.width == 32 ? std::optional{SpecializationConstantFormat::signedInt32} : std::nullopt;
            case sc::SPIRType::UInt:
                return type.width == 32 ? std::optional{SpecializationConstantFormat::unsignedInt32} : std::nullopt;
            default:
                return std::nullopt;
            }
        }

        [[nodiscard]] Result<std::vector<MetalSpirvSpecializationConstant>> reflectSpecializationConstants(
            const sc::CompilerMSL& compiler, std::span<const SpecializationConstant> moduleDefaults)
        {
            std::vector<MetalSpirvSpecializationConstant> declared;
            for (const auto& constant : compiler.get_specialization_constants())
            {
                const auto& value = compiler.get_constant(constant.id);
                const auto format = specializationFormat(compiler.get_type(value.constant_type));
                if (format.has_value())
                {
                    declared.push_back({.id = constant.constant_id, .format = *format});
                }
            }
            std::ranges::sort(declared, {}, &MetalSpirvSpecializationConstant::id);
            for (const auto& constant : moduleDefaults)
            {
                const auto found =
                    std::ranges::lower_bound(declared, constant.id, {}, &MetalSpirvSpecializationConstant::id);
                if (found == declared.end() || found->id != constant.id)
                {
                    return std::unexpected(translationError(
                        ErrorCode::invalidArgument,
                        "A specialization constant ID is not a bool or 32-bit scalar spec constant of the SPIR-V "
                        "module."));
                }
                if (found->format != constant.format)
                {
                    return std::unexpected(translationError(
                        ErrorCode::invalidArgument,
                        "A specialization constant format does not match the SPIR-V spec constant's scalar type."));
                }
            }
            return declared;
        }

        [[nodiscard]] std::uint32_t specializedValue(const sc::CompilerMSL& compiler,
                                                     const sc::SpecializationConstant& constant,
                                                     std::span<const SpecializationConstant> moduleDefaults)
        {
            const auto found = std::ranges::find(moduleDefaults, constant.constant_id, &SpecializationConstant::id);
            if (found != moduleDefaults.end())
            {
                return found->valueBits;
            }
            return compiler.get_constant(constant.id).scalar();
        }

        void reflectWorkgroupSize(const sc::CompilerMSL& compiler,
                                  std::span<const SpecializationConstant> moduleDefaults,
                                  MetalSpirvTranslation& translation)
        {
            sc::SpecializationConstant x{};
            sc::SpecializationConstant y{};
            sc::SpecializationConstant z{};
            ShaderWorkgroupSize size{
                .x = compiler.get_execution_mode_argument(spv::ExecutionModeLocalSize, 0),
                .y = compiler.get_execution_mode_argument(spv::ExecutionModeLocalSize, 1),
                .z = compiler.get_execution_mode_argument(spv::ExecutionModeLocalSize, 2),
            };
            compiler.get_work_group_size_specialization_constants(x, y, z);
            const std::array constants{x, y, z};
            const std::array dimensions{&size.x, &size.y, &size.z};
            for (std::size_t axis = 0; axis < constants.size(); ++axis)
            {
                const auto& constant = constants[axis];
                if (constant.id != 0)
                {
                    *dimensions[axis] = specializedValue(compiler, constant, moduleDefaults);
                    translation.workgroupSizeSpecIds[axis] = constant.constant_id;
                }
            }
            translation.workgroupSize = size;
        }

        [[nodiscard]] Status rejectAuxiliaryBuffers(const sc::CompilerMSL& compiler)
        {
            if (compiler.needs_swizzle_buffer() || compiler.needs_buffer_size_buffer() ||
                compiler.needs_view_mask_buffer() || compiler.needs_dispatch_base_buffer() ||
                compiler.needs_output_buffer() || compiler.needs_patch_output_buffer() ||
                compiler.needs_input_threadgroup_mem())
            {
                return std::unexpected(translationError(
                    ErrorCode::unsupported,
                    "The SPIR-V shader needs an auxiliary Metal buffer (runtime array lengths, swizzles, multiview, "
                    "or dispatch base), which runtime shader modules do not provide."));
            }
            return {};
        }

        class MetalRuntimeCompiler final : public sc::CompilerMSL
        {
        public:
            using sc::CompilerMSL::CompilerMSL;

            // SPIRV-Cross strides mesh output writes by gl_WorkGroupSize. Its fallback reads LocalSize
            // literals, which are zero when the entry point uses LocalSizeId.
            void defineMeshWorkgroupSize()
            {
                auto& entry = get_entry_point();
                if (!entry.flags.get(spv::ExecutionModeLocalSizeId) || entry.workgroup_size.constant)
                    return;
                const auto type = build_extended_vector_type(get_uint_type_id(), 3);
                const auto id = ir.increase_bound_by(1);
                const sc::SPIRConstant* dimensions[] = {&get<sc::SPIRConstant>(entry.workgroup_size.id_x),
                                                        &get<sc::SPIRConstant>(entry.workgroup_size.id_y),
                                                        &get<sc::SPIRConstant>(entry.workgroup_size.id_z)};
                const bool specialized = std::ranges::any_of(dimensions, [](auto* dim) { return dim->specialization; });
                set<sc::SPIRConstant>(id, type, dimensions, 3, specialized);
                set_decoration(id, spv::DecorationBuiltIn, spv::BuiltInWorkgroupSize);
                entry.workgroup_size.constant = id;
            }

            // The Metal encoder supplies the per-draw scalar in a four-byte constant buffer.
            Status bindDrawIndex(const sc::BuiltInResource& builtin, spv::ExecutionModel model, std::uint32_t index)
            {
                const auto id = builtin.resource.id;
                if ((model != spv::ExecutionModelVertex && model != spv::ExecutionModelTaskEXT &&
                     model != spv::ExecutionModelMeshEXT) ||
                    !has_decoration(id, spv::DecorationBuiltIn))
                    return std::unexpected(
                        translationError(ErrorCode::unsupported,
                                         "Metal runtime DrawIndex requires a scalar vertex, task, or mesh builtin."));
                const auto privatePtrId = ir.increase_bound_by(6);
                const auto blockId = privatePtrId + 1, blockPtrId = privatePtrId + 2, bufferId = privatePtrId + 3;
                const auto loadedBlock = privatePtrId + 4, loadedIndex = privatePtrId + 5;
                auto& variable = get<sc::SPIRVariable>(id);
                const auto scalar = get<sc::SPIRType>(variable.basetype).parent_type;
                auto& pointer = set<sc::SPIRType>(privatePtrId, spv::OpTypePointer);
                pointer = get<sc::SPIRType>(variable.basetype);
                pointer.storage = spv::StorageClassPrivate;
                variable.basetype = privatePtrId;
                variable.storage = spv::StorageClassPrivate;
                global_variables.push_back(id);
                unset_decoration(id, spv::DecorationBuiltIn);
                set_name(id, "rachisDrawIndex");
                auto& block = set<sc::SPIRType>(blockId, spv::OpTypeStruct);
                block.basetype = sc::SPIRType::Struct;
                block.member_types.push_back(scalar);
                set_decoration(blockId, spv::DecorationBlock);
                set_member_decoration(blockId, 0, spv::DecorationOffset, 0);
                auto& blockPtr = set<sc::SPIRType>(blockPtrId, spv::OpTypePointer);
                blockPtr = block;
                blockPtr.pointer = true;
                blockPtr.pointer_depth = 1;
                blockPtr.parent_type = blockId;
                blockPtr.storage = spv::StorageClassUniform;
                set<sc::SPIRVariable>(bufferId, blockPtrId, spv::StorageClassUniform);
                set_decoration(bufferId, spv::DecorationDescriptorSet, drawIndexRegisterSpace);
                set_decoration(bufferId, spv::DecorationBinding, 0);
                get_entry_point().interface_variables.push_back(bufferId);
                active_interface_variables.insert(bufferId);

                // Mesh entry points are wrapped in an MSL helper. Copy the constant buffer value into
                // the invocation's private scalar so helpers can take its address in thread memory.
                auto instruction = [&](spv::Op op, std::initializer_list<std::uint32_t> operands) {
                    sc::Instruction result{};
                    result.op = op;
                    result.offset = static_cast<std::uint32_t>(ir.spirv.size());
                    result.length = static_cast<std::uint16_t>(operands.size());
                    ir.spirv.insert(ir.spirv.end(), operands.begin(), operands.end());
                    return result;
                };
                const std::array prefix{instruction(spv::OpLoad, {blockId, loadedBlock, bufferId}),
                                        instruction(spv::OpCompositeExtract, {scalar, loadedIndex, loadedBlock, 0}),
                                        instruction(spv::OpStore, {id, loadedIndex})};
                auto& function = get<sc::SPIRFunction>(get_entry_point().self);
                auto& ops = get<sc::SPIRBlock>(function.entry_block).ops;
                ops.insert(ops.begin(), prefix.data(), prefix.data() + prefix.size());
                sc::MSLResourceBinding binding{};
                binding.stage = model;
                binding.desc_set = drawIndexRegisterSpace;
                binding.binding = 0;
                binding.count = 1;
                binding.msl_buffer = index;
                add_msl_resource_binding(binding);
                return {};
            }
        };

        [[nodiscard]] Result<MetalSpirvTranslation> translate(std::vector<std::uint32_t>&& words,
                                                              std::string_view entryPoint,
                                                              ShaderStage stage,
                                                              std::span<const SpecializationConstant> moduleDefaults,
                                                              bool flipVertexY,
                                                              bool framebufferFetch)
        {
            auto model = executionModelFor(stage);
            if (!model)
            {
                return std::unexpected(std::move(model.error()));
            }
            MetalRuntimeCompiler compiler(std::move(words));
            const std::string entryName(entryPoint);
            const auto entries = compiler.get_entry_points_and_stages();
            const bool found = std::ranges::any_of(entries, [&](const sc::EntryPoint& entry) {
                return entry.name == entryName && entry.execution_model == *model;
            });
            if (!found)
            {
                return std::unexpected(
                    translationError(ErrorCode::invalidArgument,
                                     "The SPIR-V module does not contain the requested entry point and stage."));
            }
            compiler.set_entry_point(entryName, *model);

            auto common = compiler.get_common_options();
            common.vertex.flip_vert_y = flipVertexY;
            compiler.set_common_options(common);
            auto options = compiler.get_msl_options();
            options.platform = sc::CompilerMSL::Options::macOS;
            options.set_msl_version(3, 2);
            options.enable_decoration_binding = false;
            options.argument_buffers = false;
            options.use_framebuffer_fetch_subpasses = framebufferFetch;
            options.texture_buffer_native = true;
            options.argument_buffers_tier = sc::CompilerMSL::Options::ArgumentBuffersTier::Tier2;
            compiler.set_msl_options(options);

            const auto active = compiler.get_active_interface_variables();
            auto resources = compiler.get_shader_resources(active);
            if (framebufferFetch)
                resources.subpass_inputs.clear(); // The fragment function reads color attachments without descriptors.
            compiler.set_enabled_interface_variables(active);
            if (auto status = rejectUnsupportedResources(resources); !status)
            {
                return std::unexpected(std::move(status.error()));
            }

            MetalSpirvTranslation translation;
            auto specialization = reflectSpecializationConstants(compiler, moduleDefaults);
            if (!specialization)
            {
                return std::unexpected(std::move(specialization.error()));
            }
            translation.specializationConstants = std::move(*specialization);

            auto bindings = reflectBindings(compiler, resources);
            if (!bindings)
            {
                return std::unexpected(std::move(bindings.error()));
            }
            const bool hasPushConstants = !resources.push_constant_buffers.empty();
            auto nextBuffer = hasPushConstants ? firstResourceBufferIndex : 0U;
            for (const auto& builtin : resources.builtin_inputs)
            {
                if (builtin.builtin == spv::BuiltInDrawIndex)
                {
                    translation.drawIndexMetalIndex = nextBuffer++;
                    if (auto bound = compiler.bindDrawIndex(builtin, *model, *translation.drawIndexMetalIndex); !bound)
                        return std::unexpected(std::move(bound.error()));
                }
            }
            auto assigned = assignMetalIndices(compiler, *model, *bindings, nextBuffer);
            if (!assigned)
            {
                return std::unexpected(std::move(assigned.error()));
            }
            translation.bindings = std::move(*assigned);

            for (const auto& block : resources.push_constant_buffers)
            {
                const auto bytes = compiler.get_declared_struct_size(compiler.get_type(block.base_type_id));
                if (bytes > maxPushConstantBytes)
                {
                    return std::unexpected(translationError(ErrorCode::invalidArgument,
                                                            "The SPIR-V push-constant block exceeds 128 bytes."));
                }
                translation.pushConstantBytes = static_cast<std::uint32_t>(bytes);
                translation.pushConstantMetalIndex = pushConstantBufferIndex;
                sc::MSLResourceBinding binding{};
                binding.stage = *model;
                binding.desc_set = sc::kPushConstDescSet;
                binding.binding = sc::kPushConstBinding;
                binding.count = 1;
                binding.msl_buffer = pushConstantBufferIndex;
                compiler.add_msl_resource_binding(binding);
            }

            if (stage == ShaderStage::vertex)
            {
                auto locations = reflectVertexInputLocations(compiler, resources.stage_inputs);
                if (!locations)
                {
                    return std::unexpected(std::move(locations.error()));
                }
                translation.vertexInputLocations = std::move(*locations);
                if (auto status = reflectStageVariables(compiler, resources.stage_outputs, translation.stageOutputs);
                    !status)
                {
                    return std::unexpected(std::move(status.error()));
                }
            }
            else if (stage == ShaderStage::pixel)
            {
                if (auto status = reflectStageVariables(compiler, resources.stage_inputs, translation.stageInputs);
                    !status)
                {
                    return std::unexpected(std::move(status.error()));
                }
                if (auto status = reflectStageVariables(compiler, resources.stage_outputs, translation.stageOutputs);
                    !status)
                {
                    return std::unexpected(std::move(status.error()));
                }
            }
            else
            {
                reflectWorkgroupSize(compiler, moduleDefaults, translation);
            }

            if (stage == ShaderStage::mesh)
                compiler.defineMeshWorkgroupSize();
            translation.source = compiler.compile();
            translation.entryPoint = compiler.get_cleansed_entry_point_name(entryName, *model);
            if (auto status = rejectAuxiliaryBuffers(compiler); !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            return translation;
        }

    } // namespace

    Result<MetalSpirvTranslation> translateSpirvToMetal(std::span<const std::byte> spirv,
                                                        std::string_view entryPoint,
                                                        ShaderStage stage,
                                                        std::span<const SpecializationConstant> moduleDefaults,
                                                        bool flipVertexY,
                                                        bool framebufferFetch)
    {
        auto words = spirvWords(spirv);
        if (!words)
        {
            return std::unexpected(std::move(words.error()));
        }
        try
        {
            return translate(std::move(*words), entryPoint, stage, moduleDefaults, flipVertexY, framebufferFetch);
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(translationError(ErrorCode::outOfMemory, "Out of memory translating SPIR-V."));
        }
        catch (const std::exception& exception)
        {
            return std::unexpected(
                translationError(ErrorCode::invalidArgument,
                                 std::string("SPIRV-Cross rejected the SPIR-V module: ") + exception.what()));
        }
    }

} // namespace rachis::metal
