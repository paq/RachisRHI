#include "D3D12/D3D12SpirvTranslation.h"
#include "Common/CombinedBindings.h"

#include <spirv_hlsl.hpp>

#include <windows.h>

#include <objbase.h>
#include <oleauto.h>

#include <dxcapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <exception>
#include <mutex>
#include <new>
#include <string>
#include <utility>

namespace rachis::d3d12
{

    namespace
    {

        namespace sc = SPIRV_CROSS_NAMESPACE;
        namespace spv = SPIRV_CROSS_SPV_HEADER_NAMESPACE;

        inline constexpr std::uint32_t spirvMagic = 0x07230203U;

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
                    ErrorCode::unsupported, "Direct3D 12 translates SPIR-V vertex, pixel, and compute shaders only."));
            }
        }

        [[nodiscard]] const wchar_t* hlslTargetProfile(ShaderStage stage) noexcept
        {
            switch (stage)
            {
            case ShaderStage::vertex:
                return L"vs_6_0";
            case ShaderStage::pixel:
                return L"ps_6_0";
            case ShaderStage::compute:
                return L"cs_6_0";
            default:
                return L"";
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

        [[nodiscard]] Result<std::uint32_t> arrayCount(const sc::SPIRType& type)
        {
            if (type.array.empty())
            {
                return 1U;
            }
            if (type.array.size() != 1)
            {
                return std::unexpected(
                    translationError(ErrorCode::unsupported,
                                     "Direct3D 12 does not translate multidimensional arrays of SPIR-V resources."));
            }
            if (!type.array_size_literal.front())
            {
                return std::unexpected(translationError(
                    ErrorCode::unsupported,
                    "Direct3D 12 does not translate SPIR-V resource arrays sized by a specialization constant."));
            }
            if (type.array.front() == 0)
            {
                return std::unexpected(translationError(
                    ErrorCode::unsupported, "Direct3D 12 does not translate unbounded SPIR-V resource arrays."));
            }
            return type.array.front();
        }

        [[nodiscard]] Status rejectUnsupportedResources(const sc::ShaderResources& resources)
        {
            if (!resources.atomic_counters.empty() || !resources.acceleration_structures.empty() ||
                !resources.shader_record_buffers.empty() || !resources.gl_plain_uniforms.empty() ||
                !resources.tensors.empty())
            {
                return std::unexpected(translationError(
                    ErrorCode::unsupported,
                    "The SPIR-V module uses a resource kind that Direct3D 12 does not translate ("
                    "atomic counters, acceleration structures, shader records, plain uniforms, or tensors)."));
            }
            for (const auto& builtin : resources.builtin_inputs)
            {
                if (builtin.builtin == spv::BuiltInDrawIndex)
                {
                    return std::unexpected(translationError(
                        ErrorCode::unsupported, "Direct3D 12 does not translate SPIR-V shaders that read DrawIndex."));
                }
            }
            return {};
        }

        [[nodiscard]] Status appendBindings(const sc::CompilerHLSL& compiler,
                                            const sc::SmallVector<sc::Resource>& resources,
                                            std::vector<ShaderBindingRequirement>& out,
                                            auto&& classify)
        {
            for (const auto& resource : resources)
            {
                const auto& type = compiler.get_type(resource.type_id);
                auto count = arrayCount(type);
                if (!count)
                {
                    return std::unexpected(std::move(count.error()));
                }
                auto kind = classify(resource, compiler.get_type(resource.base_type_id));
                if (!kind)
                {
                    return std::unexpected(std::move(kind.error()));
                }
                out.push_back(ShaderBindingRequirement{
                    .set = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet),
                    .binding = compiler.get_decoration(resource.id, spv::DecorationBinding),
                    .type = *kind,
                    .count = *count,
                });
            }
            return {};
        }

        [[nodiscard]] Result<std::vector<ShaderBindingRequirement>> reflectBindings(
            const sc::CompilerHLSL& compiler, const sc::ShaderResources& resources)
        {
            std::vector<ShaderBindingRequirement> bindings;
            if (auto status =
                    appendBindings(compiler,
                                   resources.uniform_buffers,
                                   bindings,
                                   [&](const sc::Resource&, const sc::SPIRType&) -> Result<ShaderResourceType> {
                                       return ShaderResourceType::uniformBuffer;
                                   });
                !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            if (auto status = appendBindings(
                    compiler,
                    resources.storage_buffers,
                    bindings,
                    [&](const sc::Resource& resource, const sc::SPIRType&) -> Result<ShaderResourceType> {
                        const auto flags = compiler.get_buffer_block_flags(resource.id);
                        return flags.get(spv::DecorationNonWritable) ? ShaderResourceType::readOnlyStorageBuffer
                                                                     : ShaderResourceType::storageBuffer;
                    });
                !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            const auto texture = [](ShaderResourceType type, const sc::SPIRType& base) -> Result<ShaderResourceType> {
                if (base.image.dim == spv::DimBuffer)
                    return type == ShaderResourceType::sampledTexture ? ShaderResourceType::uniformTexelBuffer
                                                                      : ShaderResourceType::storageTexelBuffer;
                return type;
            };
            if (auto status =
                    appendBindings(compiler,
                                   resources.sampled_images,
                                   bindings,
                                   [](const sc::Resource&, const sc::SPIRType& base) -> Result<ShaderResourceType> {
                                       if (base.image.dim == spv::DimBuffer)
                                           return ShaderResourceType::uniformTexelBuffer;
                                       return ShaderResourceType::sampledTexture;
                                   });
                !status)
                return std::unexpected(std::move(status.error()));
            if (auto status =
                    appendBindings(compiler,
                                   resources.subpass_inputs,
                                   bindings,
                                   [](const sc::Resource&, const sc::SPIRType&) -> Result<ShaderResourceType> {
                                       return ShaderResourceType::sampledTexture;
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
            if (auto status =
                    appendBindings(compiler,
                                   resources.separate_samplers,
                                   bindings,
                                   [&](const sc::Resource&, const sc::SPIRType&) -> Result<ShaderResourceType> {
                                       return ShaderResourceType::sampler;
                                   });
                !status)
            {
                return std::unexpected(std::move(status.error()));
            }
            for (const auto& resource : resources.sampled_images)
            {
                if (compiler.get_type(resource.base_type_id).image.dim == spv::DimBuffer)
                    continue;
                const auto set = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
                const auto binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
                auto count = arrayCount(compiler.get_type(resource.type_id));
                if (!count)
                    return std::unexpected(std::move(count.error()));
                bindings.push_back({.set = set,
                                    .binding = detail::companionSamplerBinding(binding),
                                    .type = ShaderResourceType::sampler,
                                    .count = *count});
            }
            std::ranges::sort(bindings,
                              [](const ShaderBindingRequirement& left, const ShaderBindingRequirement& right) {
                                  return left.set != right.set ? left.set < right.set : left.binding < right.binding;
                              });
            const auto duplicate = std::ranges::adjacent_find(
                bindings, [](const ShaderBindingRequirement& left, const ShaderBindingRequirement& right) {
                    return left.set == right.set && left.binding == right.binding;
                });
            if (duplicate != bindings.end())
            {
                return std::unexpected(translationError(ErrorCode::invalidArgument,
                                                        "Two SPIR-V resources share one descriptor set and binding."));
            }
            for (const auto& binding : bindings)
            {
                if (binding.set >= maxBindingSets)
                {
                    return std::unexpected(translationError(ErrorCode::invalidArgument,
                                                            "A SPIR-V resource uses a descriptor set above 3."));
                }
            }
            return bindings;
        }

        [[nodiscard]] Result<std::uint32_t> checkedVertexArrayElements(const sc::SPIRType& type)
        {
            std::uint32_t count = 1;
            for (std::size_t index = 0; index < type.array.size(); ++index)
            {
                if (!type.array_size_literal[index])
                {
                    return std::unexpected(translationError(
                        ErrorCode::unsupported,
                        "Direct3D 12 does not translate SPIR-V vertex input arrays sized by a specialization "
                        "constant."));
                }
                const std::uint32_t dim = type.array[index];
                if (dim == 0 || dim > maxVertexAttributes / count)
                {
                    return std::unexpected(translationError(
                        ErrorCode::invalidArgument, "A SPIR-V vertex input location exceeds the attribute limit."));
                }
                count *= dim;
            }
            return count;
        }

        [[nodiscard]] Result<std::vector<std::uint32_t>> reflectVertexInputLocations(
            const sc::CompilerHLSL& compiler, const sc::SmallVector<sc::Resource>& inputs)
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
                auto elements = checkedVertexArrayElements(type);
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

        [[nodiscard]] Result<std::vector<D3D12SpirvSpecializationConstant>> reflectSpecializationConstants(
            const sc::CompilerHLSL& compiler, std::span<const SpecializationConstant> moduleDefaults)
        {
            std::vector<D3D12SpirvSpecializationConstant> declared;
            for (const auto& constant : compiler.get_specialization_constants())
            {
                const auto& value = compiler.get_constant(constant.id);
                const auto format = specializationFormat(compiler.get_type(value.constant_type));
                if (format.has_value())
                {
                    declared.push_back({.id = constant.constant_id, .format = *format});
                }
            }
            std::ranges::sort(declared, {}, &D3D12SpirvSpecializationConstant::id);
            for (const auto& constant : moduleDefaults)
            {
                const auto found =
                    std::ranges::lower_bound(declared, constant.id, {}, &D3D12SpirvSpecializationConstant::id);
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

        [[nodiscard]] std::uint32_t specializedValue(const sc::CompilerHLSL& compiler,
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

        void reflectWorkgroupSize(const sc::CompilerHLSL& compiler,
                                  std::span<const SpecializationConstant> moduleDefaults,
                                  D3D12SpirvModuleReflection& reflection)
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
                        reflection.interfaceShapingSpecIds.push_back(constant->constant_id);
                    }
                }
                std::ranges::sort(reflection.interfaceShapingSpecIds);
                const auto duplicates = std::ranges::unique(reflection.interfaceShapingSpecIds);
                reflection.interfaceShapingSpecIds.erase(duplicates.begin(), duplicates.end());
            }
            reflection.workgroupSize = size;
        }

        void applySpecializationConstants(sc::CompilerHLSL& compiler,
                                          std::span<const SpecializationConstant> specializationConstants)
        {
            if (specializationConstants.empty())
            {
                return;
            }
            const auto declared = compiler.get_specialization_constants();
            for (const auto& overrideValue : specializationConstants)
            {
                const auto found =
                    std::ranges::find(declared, overrideValue.id, &sc::SpecializationConstant::constant_id);
                if (found == declared.end())
                {
                    continue;
                }
                auto& constant = compiler.get_constant(found->id);
                switch (overrideValue.format)
                {
                case SpecializationConstantFormat::boolean:
                    constant.m.c[0].r[0].u32 = overrideValue.valueBits != 0 ? 1U : 0U;
                    break;
                case SpecializationConstantFormat::float32:
                    constant.m.c[0].r[0].f32 = std::bit_cast<float>(overrideValue.valueBits);
                    break;
                case SpecializationConstantFormat::signedInt32:
                    constant.m.c[0].r[0].i32 = std::bit_cast<std::int32_t>(overrideValue.valueBits);
                    break;
                case SpecializationConstantFormat::unsignedInt32:
                    constant.m.c[0].r[0].u32 = overrideValue.valueBits;
                    break;
                }
            }
        }

        [[nodiscard]] HMODULE tryLoadDxcompilerFromDirectory(const std::wstring& directory) noexcept
        {
            if (directory.empty())
            {
                return nullptr;
            }
            std::wstring fullPath = directory;
            if (fullPath.back() != L'\\' && fullPath.back() != L'/')
            {
                fullPath.push_back(L'\\');
            }
            fullPath += L"dxcompiler.dll";
            return LoadLibraryExW(
                fullPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        }

        [[nodiscard]] std::wstring directoryOfPath(const wchar_t* path)
        {
            if (path == nullptr || *path == L'\0')
            {
                return {};
            }
            std::wstring value(path);
            const auto slash = value.find_last_of(L"\\/");
            return slash == std::wstring::npos ? std::wstring{} : value.substr(0, slash);
        }

        [[nodiscard]] HMODULE loadDxcompilerModule() noexcept
        {
            // 1. Optional explicit directory override.
            wchar_t envDir[MAX_PATH * 4]{};
            const DWORD envLen = GetEnvironmentVariableW(L"RACHIS_DXC_DIRECTORY", envDir, ARRAYSIZE(envDir));
            if (envLen > 0 && envLen < ARRAYSIZE(envDir))
            {
                if (HMODULE module = tryLoadDxcompilerFromDirectory(envDir))
                {
                    return module;
                }
            }

            // 2. Beside the host executable (standard deployment layout for bundled apps).
            wchar_t exePath[MAX_PATH * 4]{};
            const DWORD exeLen = GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
            if (exeLen > 0 && exeLen < ARRAYSIZE(exePath))
            {
                if (HMODULE module = tryLoadDxcompilerFromDirectory(directoryOfPath(exePath)))
                {
                    return module;
                }
            }

            // 3. Prefer a PATH directory that also ships dxil.dll so DXC signs DXIL for retail drivers.
            wchar_t dxilPath[MAX_PATH * 4]{};
            const DWORD dxilLen = SearchPathW(nullptr, L"dxil.dll", nullptr, ARRAYSIZE(dxilPath), dxilPath, nullptr);
            if (dxilLen > 0 && dxilLen < ARRAYSIZE(dxilPath))
            {
                if (HMODULE module = tryLoadDxcompilerFromDirectory(directoryOfPath(dxilPath)))
                {
                    return module;
                }
            }

            // 4. Fallback to standard DLL search order.
            return LoadLibraryW(L"dxcompiler.dll");
        }

        [[nodiscard]] Result<DxcCreateInstanceProc> resolveDxcCreateInstance()
        {
            static std::mutex mutex;
            static DxcCreateInstanceProc cachedProc = nullptr;
            const std::scoped_lock lock(mutex);
            if (cachedProc != nullptr)
            {
                return cachedProc;
            }
            // Keep dxcompiler.dll loaded for process lifetime; unloading DXC before static teardown can crash.
            HMODULE const module = loadDxcompilerModule();
            if (module == nullptr)
            {
                return std::unexpected(translationError(
                    ErrorCode::unsupported,
                    "Direct3D 12 runtime SPIR-V requires dxcompiler.dll (and dxil.dll for signed DXIL) beside the "
                    "executable or on PATH."));
            }
            const auto symbol = GetProcAddress(module, "DxcCreateInstance");
            if (symbol == nullptr)
            {
                return std::unexpected(translationError(ErrorCode::unsupported,
                                                        "Loaded dxcompiler.dll does not export DxcCreateInstance."));
            }
            cachedProc = reinterpret_cast<DxcCreateInstanceProc>(symbol);
            return cachedProc;
        }

        [[nodiscard]] Result<std::vector<std::byte>> compileHlslToDxil(std::string_view hlslSource, ShaderStage stage)
        {
            auto createInstance = resolveDxcCreateInstance();
            if (!createInstance)
            {
                return std::unexpected(std::move(createInstance.error()));
            }
            Microsoft::WRL::ComPtr<IDxcCompiler3> compiler;
            const HRESULT createResult = (*createInstance)(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler));
            if (FAILED(createResult) || compiler == nullptr)
            {
                return std::unexpected(Error{
                    ErrorCode::nativeFailure,
                    static_cast<std::int64_t>(createResult),
                    "DxcCreateInstance(CLSID_DxcCompiler) failed.",
                });
            }

            const DxcBuffer sourceBuffer{
                .Ptr = hlslSource.data(),
                .Size = hlslSource.size(),
                .Encoding = DXC_CP_UTF8,
            };
            std::array<LPCWSTR, 4> arguments{
                L"-E",
                L"main",
                L"-T",
                hlslTargetProfile(stage),
            };

            Microsoft::WRL::ComPtr<IDxcResult> result;
            const HRESULT compileCall = compiler->Compile(
                &sourceBuffer, arguments.data(), static_cast<UINT32>(arguments.size()), nullptr, IID_PPV_ARGS(&result));
            if (FAILED(compileCall) || result == nullptr)
            {
                return std::unexpected(Error{
                    ErrorCode::nativeFailure,
                    static_cast<std::int64_t>(compileCall),
                    "IDxcCompiler3::Compile failed.",
                });
            }

            HRESULT compileStatus = S_OK;
            const HRESULT statusCall = result->GetStatus(&compileStatus);
            if (FAILED(statusCall) || FAILED(compileStatus))
            {
                std::string message = "DXC failed to compile translated HLSL to DXIL.";
                Microsoft::WRL::ComPtr<IDxcBlobUtf8> errors;
                if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr)) && errors != nullptr &&
                    errors->GetStringPointer() != nullptr && errors->GetStringLength() > 0)
                {
                    message += " ";
                    message.append(errors->GetStringPointer(), errors->GetStringLength());
                }
                return std::unexpected(Error{
                    ErrorCode::invalidArgument,
                    static_cast<std::int64_t>(FAILED(statusCall) ? statusCall : compileStatus),
                    std::move(message),
                });
            }

            Microsoft::WRL::ComPtr<IDxcBlob> dxilObject;
            const HRESULT objectCall = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&dxilObject), nullptr);
            if (FAILED(objectCall) || dxilObject == nullptr || dxilObject->GetBufferPointer() == nullptr ||
                dxilObject->GetBufferSize() == 0)
            {
                return std::unexpected(Error{
                    ErrorCode::nativeFailure,
                    static_cast<std::int64_t>(objectCall),
                    "DXC produced no DXIL bytecode object.",
                });
            }

            std::vector<std::byte> bytecode(dxilObject->GetBufferSize());
            std::memcpy(bytecode.data(), dxilObject->GetBufferPointer(), bytecode.size());
            return bytecode;
        }

        [[nodiscard]] Result<D3D12SpirvModuleReflection> reflectModule(
            std::vector<std::uint32_t>&& words,
            std::string_view entryPoint,
            ShaderStage stage,
            std::span<const SpecializationConstant> moduleDefaults)
        {
            auto model = executionModelFor(stage);
            if (!model)
            {
                return std::unexpected(std::move(model.error()));
            }
            sc::CompilerHLSL compiler(words);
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

            const auto active = compiler.get_active_interface_variables();
            const auto resources = compiler.get_shader_resources(active);
            if (auto status = rejectUnsupportedResources(resources); !status)
            {
                return std::unexpected(std::move(status.error()));
            }

            D3D12SpirvModuleReflection reflection;
            reflection.words = std::move(words);
            reflection.entryPoint = entryName;

            auto specialization = reflectSpecializationConstants(compiler, moduleDefaults);
            if (!specialization)
            {
                return std::unexpected(std::move(specialization.error()));
            }
            reflection.declaredConstants = std::move(*specialization);

            auto bindings = reflectBindings(compiler, resources);
            if (!bindings)
            {
                return std::unexpected(std::move(bindings.error()));
            }
            reflection.bindings = std::move(*bindings);

            for (const auto& block : resources.push_constant_buffers)
            {
                const auto bytes = compiler.get_declared_struct_size(compiler.get_type(block.base_type_id));
                if (bytes > maxPushConstantBytes)
                {
                    return std::unexpected(translationError(ErrorCode::invalidArgument,
                                                            "The SPIR-V push-constant block exceeds 128 bytes."));
                }
                reflection.pushConstantBytes =
                    (std::max)(reflection.pushConstantBytes, static_cast<std::uint32_t>(bytes));
            }

            if (stage == ShaderStage::vertex)
            {
                auto locations = reflectVertexInputLocations(compiler, resources.stage_inputs);
                if (!locations)
                {
                    return std::unexpected(std::move(locations.error()));
                }
                reflection.vertexInputLocations = std::move(*locations);
            }
            else if (stage == ShaderStage::compute)
            {
                reflectWorkgroupSize(compiler, moduleDefaults, reflection);
            }

            return reflection;
        }

        [[nodiscard]] Result<std::vector<std::byte>> translateAndCompile(
            std::span<const std::uint32_t> spirvWords,
            std::string_view entryPoint,
            ShaderStage stage,
            std::span<const SpecializationConstant> specializationConstants,
            std::uint32_t pushRegister,
            std::uint32_t pushRegisterSpace,
            std::span<const D3D12RegisterRemap> remaps)
        {
            auto model = executionModelFor(stage);
            if (!model)
            {
                return std::unexpected(std::move(model.error()));
            }
            sc::CompilerHLSL compiler(spirvWords.data(), spirvWords.size());
            const std::string entryName(entryPoint);
            compiler.set_entry_point(entryName, *model);
            applySpecializationConstants(compiler, specializationConstants);

            auto options = compiler.get_hlsl_options();
            options.shader_model = 60;
            options.point_size_compat = true;
            options.point_coord_compat = false;
            options.support_nonzero_base_vertex_base_instance = false;
            options.force_storage_buffer_as_uav = false;
            options.nonwritable_uav_texture_as_srv = false;
            options.flatten_matrix_vertex_input_semantics = true;
            options.use_entry_point_name = false;
            compiler.set_hlsl_options(options);

            const auto active = compiler.get_active_interface_variables();
            compiler.set_enabled_interface_variables(active);

            for (const auto& remap : remaps)
            {
                sc::HLSLResourceBinding mapping{};
                mapping.stage = *model;
                mapping.desc_set = remap.set;
                mapping.binding = remap.binding;
                mapping.cbv = mapping.srv = mapping.uav = mapping.sampler = {remap.set, remap.shaderRegister};
                compiler.add_hlsl_resource_binding(mapping);
            }
            for (const auto& resource : compiler.get_shader_resources(active).sampled_images)
            {
                if (compiler.get_type(resource.base_type_id).image.dim == spv::DimBuffer)
                    continue;
                const auto set = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
                const auto binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
                const auto reg = [&](std::uint32_t slot) {
                    const auto remap = std::ranges::find_if(
                        remaps, [&](const auto& item) { return item.set == set && item.binding == slot; });
                    return remap == remaps.end() ? slot : remap->shaderRegister;
                };
                sc::HLSLResourceBinding mapping{};
                mapping.stage = *model;
                mapping.desc_set = set;
                mapping.binding = binding;
                mapping.srv = {set, reg(binding)};
                mapping.sampler = {set, reg(detail::companionSamplerBinding(binding))};
                compiler.add_hlsl_resource_binding(mapping);
            }
            sc::HLSLResourceBinding pushBinding{};
            pushBinding.stage = *model;
            pushBinding.desc_set = sc::ResourceBindingPushConstantDescriptorSet;
            pushBinding.binding = sc::ResourceBindingPushConstantBinding;
            pushBinding.cbv.register_space = pushRegisterSpace;
            pushBinding.cbv.register_binding = pushRegister;
            compiler.add_hlsl_resource_binding(pushBinding);

            const std::string hlslSource = compiler.compile();
            return compileHlslToDxil(hlslSource, stage);
        }

    } // namespace

    Result<D3D12SpirvModuleReflection> reflectSpirvForD3D12(std::span<const std::byte> spirv,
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
            return reflectModule(std::move(*words), entryPoint, stage, moduleDefaults);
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

    Result<std::vector<std::byte>> compileSpirvToDxil(std::span<const std::uint32_t> spirvWords,
                                                      std::string_view entryPoint,
                                                      ShaderStage stage,
                                                      std::span<const SpecializationConstant> specializationConstants,
                                                      std::uint32_t pushRegister,
                                                      std::uint32_t pushRegisterSpace,
                                                      std::span<const D3D12RegisterRemap> remaps)
    {
        try
        {
            return translateAndCompile(
                spirvWords, entryPoint, stage, specializationConstants, pushRegister, pushRegisterSpace, remaps);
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

} // namespace rachis::d3d12
