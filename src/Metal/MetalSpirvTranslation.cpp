#include "Internal/MetalSpirvTranslation.h"

#include <spirv_msl.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <exception>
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
            default:
                return std::unexpected(translationError(
                    ErrorCode::unsupported, "Metal translates SPIR-V vertex, pixel, and compute shaders only."));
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
                return std::unexpected(translationError(ErrorCode::unsupported,
                                                        "Metal does not translate unbounded SPIR-V resource arrays."));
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
            if (!resources.sampled_images.empty())
            {
                return std::unexpected(translationError(
                    ErrorCode::invalidArgument,
                    "Combined image samplers are not supported; declare a separate texture and sampler."));
            }
            if (!resources.subpass_inputs.empty() || !resources.atomic_counters.empty() ||
                !resources.acceleration_structures.empty() || !resources.shader_record_buffers.empty() ||
                !resources.gl_plain_uniforms.empty() || !resources.tensors.empty())
            {
                return std::unexpected(translationError(
                    ErrorCode::unsupported,
                    "The SPIR-V module uses a resource kind that Metal does not translate (subpass inputs, atomic "
                    "counters, acceleration structures, shader records, plain uniforms, or tensors)."));
            }
            for (const auto& builtin : resources.builtin_inputs)
            {
                if (builtin.builtin == spv::BuiltInDrawIndex)
                {
                    return std::unexpected(translationError(
                        ErrorCode::unsupported, "Metal does not translate SPIR-V shaders that read DrawIndex."));
                }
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
                {
                    return std::unexpected(
                        translationError(ErrorCode::unsupported, "Metal does not translate SPIR-V texel buffers."));
                }
                if (base.image.dim == spv::DimSubpassData)
                {
                    return std::unexpected(
                        translationError(ErrorCode::unsupported, "Metal does not translate SPIR-V subpass inputs."));
                }
                return ResourceKind{type, MetalArgumentClass::texture};
            };
            if (auto status = appendBindings(compiler,
                                             resources.separate_images,
                                             bindings,
                                             [&](const sc::Resource&, const sc::SPIRType& base) {
                                                 return texture(ShaderResourceType::sampledTexture, base);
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
            sc::CompilerMSL& compiler, spv::ExecutionModel model, std::span<const ReflectedBinding> bindings)
        {
            std::uint32_t nextBuffer = firstResourceBufferIndex;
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
                std::uint32_t* next = nullptr;
                std::uint32_t limit = 0;
                switch (reflected.argumentClass)
                {
                case MetalArgumentClass::buffer:
                    next = &nextBuffer;
                    limit = maxBufferIndices;
                    binding.msl_buffer = nextBuffer;
                    break;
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

        [[nodiscard]] std::uint32_t elementCount(const sc::SPIRType& type)
        {
            std::uint32_t count = 1;
            for (std::size_t index = 0; index < type.array.size(); ++index)
            {
                count *= type.array_size_literal[index] ? (std::max)(type.array[index], 1U) : 1U;
            }
            return count;
        }

        [[nodiscard]] Status appendStageVariable(const sc::SPIRType& type,
                                                 std::uint32_t location,
                                                 std::uint32_t firstComponent,
                                                 std::vector<detail::StageInterfaceVariable>& out)
        {
            const auto component = componentType(type);
            if (!component)
            {
                return std::unexpected(translationError(ErrorCode::unsupported,
                                                        "A SPIR-V stage input or output has an unsupported type."));
            }
            const auto locations = elementCount(type) * type.columns;
            for (std::uint32_t offset = 0; offset < locations; ++offset)
            {
                out.push_back(detail::StageInterfaceVariable{
                    .location = location + offset,
                    .firstComponent = firstComponent,
                    .componentCount = (std::min)(type.vecsize, detail::stageComponentsPerLocation),
                    .componentType = *component,
                });
            }
            return {};
        }

        [[nodiscard]] Status reflectStageVariables(const sc::CompilerMSL& compiler,
                                                   const sc::SmallVector<sc::Resource>& resources,
                                                   std::vector<detail::StageInterfaceVariable>& out)
        {
            for (const auto& resource : resources)
            {
                const auto& type = compiler.get_type(resource.type_id);
                if (type.basetype == sc::SPIRType::Struct)
                {
                    for (std::uint32_t member = 0; member < type.member_types.size(); ++member)
                    {
                        if (!compiler.has_member_decoration(type.self, member, spv::DecorationLocation))
                        {
                            continue;
                        }
                        const auto& memberType = compiler.get_type(type.member_types[member]);
                        if (auto status = appendStageVariable(
                                memberType,
                                compiler.get_member_decoration(type.self, member, spv::DecorationLocation),
                                compiler.get_member_decoration(type.self, member, spv::DecorationComponent),
                                out);
                            !status)
                        {
                            return status;
                        }
                    }
                    continue;
                }
                if (auto status = appendStageVariable(type,
                                                      compiler.get_decoration(resource.id, spv::DecorationLocation),
                                                      compiler.get_decoration(resource.id, spv::DecorationComponent),
                                                      out);
                    !status)
                {
                    return status;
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
                const auto& type = compiler.get_type(input.type_id);
                if (type.basetype == sc::SPIRType::Struct)
                {
                    return std::unexpected(translationError(ErrorCode::invalidArgument,
                                                            "Struct-typed SPIR-V vertex inputs are not supported."));
                }
                const auto first = compiler.get_decoration(input.id, spv::DecorationLocation);
                const auto count = elementCount(type) * type.columns;
                for (std::uint32_t offset = 0; offset < count; ++offset)
                {
                    if (first + offset >= maxVertexAttributes)
                    {
                        return std::unexpected(translationError(
                            ErrorCode::invalidArgument, "A SPIR-V vertex input location exceeds the attribute limit."));
                    }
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
                if (!std::ranges::binary_search(declared, constant.id, {}, &MetalSpirvSpecializationConstant::id))
                {
                    return std::unexpected(translationError(
                        ErrorCode::invalidArgument,
                        "A specialization constant ID is not a bool or 32-bit scalar spec constant of the SPIR-V "
                        "module."));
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
            if (compiler.get_work_group_size_specialization_constants(x, y, z) != 0)
            {
                const std::array<std::pair<sc::SpecializationConstant*, std::uint32_t*>, 3> axes{{
                    {&x, &size.x},
                    {&y, &size.y},
                    {&z, &size.z},
                }};
                for (const auto& [constant, value] : axes)
                {
                    if (constant->id != 0)
                    {
                        *value = specializedValue(compiler, *constant, moduleDefaults);
                        translation.workgroupSizeSpecIds.push_back(constant->constant_id);
                    }
                }
                std::ranges::sort(translation.workgroupSizeSpecIds);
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

        [[nodiscard]] Result<MetalSpirvTranslation> translate(std::vector<std::uint32_t>&& words,
                                                              std::string_view entryPoint,
                                                              ShaderStage stage,
                                                              std::span<const SpecializationConstant> moduleDefaults)
        {
            auto model = executionModelFor(stage);
            if (!model)
            {
                return std::unexpected(std::move(model.error()));
            }
            sc::CompilerMSL compiler(std::move(words));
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

            auto options = compiler.get_msl_options();
            options.platform = sc::CompilerMSL::Options::macOS;
            options.set_msl_version(3, 2);
            options.enable_decoration_binding = false;
            options.argument_buffers = false;
            compiler.set_msl_options(options);

            const auto active = compiler.get_active_interface_variables();
            const auto resources = compiler.get_shader_resources(active);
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
            auto assigned = assignMetalIndices(compiler, *model, *bindings);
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
                                                        std::span<const SpecializationConstant> moduleDefaults)
    {
        auto words = spirvWords(spirv);
        if (!words)
        {
            return std::unexpected(std::move(words.error()));
        }
        try
        {
            return translate(std::move(*words), entryPoint, stage, moduleDefaults);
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
