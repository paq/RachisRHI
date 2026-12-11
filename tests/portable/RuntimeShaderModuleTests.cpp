#include "Rachis/Device.h"

#include "RhiTestSupport.h"
#include "RuntimeSpirvShaders.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL && !(defined(RACHIS_ENABLE_D3D12) && RACHIS_ENABLE_D3D12) &&   \
    !(defined(RACHIS_ENABLE_VULKAN) && RACHIS_ENABLE_VULKAN)
#define RACHIS_RUNTIME_SHADER_TAGS "[size:large][rhi][portable][runtime-shader]"
#else
#define RACHIS_RUNTIME_SHADER_TAGS "[size:medium][rhi][portable][runtime-shader]"
#endif

namespace
{

    namespace spirv = rachis::test::runtime_spirv;

    constexpr std::uint32_t targetSize = 16;
    constexpr std::uint32_t computeCount = 64;
    constexpr std::uint32_t computeAddend = 11;
    constexpr std::uint32_t multiplierId = 7;
    constexpr std::uint32_t colorScaleId = 3;

    struct RuntimeBackend final
    {
        std::string_view name;
        rachis::DeviceDesc desc;
        bool skipWhenUnavailable = false;
    };

    [[nodiscard]] std::vector<RuntimeBackend> runtimeBackends()
    {
        std::vector<RuntimeBackend> backends;
#if defined(RACHIS_ENABLE_D3D12) && RACHIS_ENABLE_D3D12
        backends.push_back({"D3D12-WARP", rachis::test::d3d12WarpDeviceDesc(), false});
#endif
#if defined(RACHIS_ENABLE_VULKAN) && RACHIS_ENABLE_VULKAN
        backends.push_back({"Vulkan", rachis::test::vulkanDeviceDesc(), true});
#endif
#if defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL
        backends.push_back({"Metal",
                            rachis::DeviceDesc{
                                .backend = rachis::Backend::metal,
                                .validation = rachis::ValidationLevel::standard,
                                .requireValidation = false,
                                .enableDred = false,
                            },
                            false});
#endif
        return backends;
    }

    [[nodiscard]] bool runsSpirv(rachis::Backend backend) noexcept
    {
        return backend == rachis::Backend::d3d12 || backend == rachis::Backend::vulkan ||
               backend == rachis::Backend::metal;
    }

    template<std::size_t Count>
    [[nodiscard]] std::span<const std::byte> spirvBytes(const std::uint32_t (&words)[Count]) noexcept
    {
        return std::as_bytes(std::span{words});
    }

    [[nodiscard]] rachis::ShaderModuleDesc spirvModule(rachis::ShaderStage stage,
                                                       std::span<const std::byte> code,
                                                       std::string_view label)
    {
        return rachis::ShaderModuleDesc{
            .stage = stage,
            .bytecode = code,
            .label = label,
            .codeFormat = rachis::ShaderCodeFormat::spirv,
            .reflectInterface = true,
        };
    }

    struct RuntimeLayout final
    {
        std::vector<rachis::BindingLayoutHandle> bindingLayouts;
        std::vector<std::vector<rachis::BindingPoolSize>> poolSizes;
        rachis::PipelineLayoutHandle pipelineLayout{};
    };

    [[nodiscard]] RuntimeLayout createDerivedLayout(rachis::Device& device,
                                                    std::span<const rachis::ShaderModuleHandle> modules,
                                                    std::uint32_t variableCount = 0)
    {
        std::vector<rachis::ShaderInterfaceSnapshot> snapshots;
        for (const auto module : modules)
        {
            auto snapshot = device.shaderModuleInterface(module);
            REQUIRE(snapshot.has_value());
            snapshots.push_back(std::move(*snapshot));
        }
        auto derived = rachis::derivePipelineLayout(snapshots);
        REQUIRE(derived.has_value());
        RuntimeLayout layout;
        for (const auto& entries : derived->bindingSets)
        {
            auto bindingLayout = device.createBindingLayout({.entries = entries});
            REQUIRE(bindingLayout.has_value());
            layout.bindingLayouts.push_back(*bindingLayout);
            auto& sizes = layout.poolSizes.emplace_back();
            for (const auto& entry : entries)
            {
                auto size = std::ranges::find(sizes, entry.type, &rachis::BindingPoolSize::type);
                const auto count = entry.count == rachis::unboundedBindingCount ? variableCount : entry.count;
                if (size == sizes.end())
                    sizes.push_back({.type = entry.type, .descriptorCount = count});
                else
                    size->descriptorCount += count;
            }
        }
        auto pipelineLayout = device.createPipelineLayout({
            .bindingLayouts = layout.bindingLayouts,
            .pushConstantRanges = derived->pushConstantRanges,
            .drawIndex = derived->drawIndex,
        });
        if (!pipelineLayout)
        {
            FAIL(pipelineLayout.error().message);
        }
        layout.pipelineLayout = *pipelineLayout;
        return layout;
    }

    void destroyLayout(rachis::Device& device, const RuntimeLayout& layout)
    {
        CHECK(device.destroyPipelineLayout(layout.pipelineLayout).has_value());
        for (const auto bindingLayout : layout.bindingLayouts)
        {
            CHECK(device.destroyBindingLayout(bindingLayout).has_value());
        }
    }

    [[nodiscard]] rachis::BufferHandle createUploadBuffer(rachis::Device& device,
                                                          std::span<const std::byte> bytes,
                                                          std::string_view label)
    {
        auto buffer = device.createBuffer({
            .size = 256,
            .usage = rachis::BufferUsage::constant,
            .memoryType = rachis::MemoryType::upload,
            .label = label,
        });
        REQUIRE(buffer.has_value());
        REQUIRE(device.writeBuffer(*buffer, 0, bytes).has_value());
        return *buffer;
    }

    struct BoundSet final
    {
        rachis::BindingPoolHandle pool{};
        rachis::BindingSetHandle set{};
    };

    [[nodiscard]] BoundSet createSet(rachis::Device& device,
                                     const RuntimeLayout& layout,
                                     std::uint32_t setIndex,
                                     std::span<const rachis::BindingWrite> writes,
                                     std::uint32_t variableCount = 0)
    {
        auto pool = device.createBindingPool({.maxBindingSets = 1, .sizes = layout.poolSizes[setIndex]});
        REQUIRE(pool.has_value());
        auto set = device.createBindingSet({.layout = layout.bindingLayouts[setIndex],
                                            .writes = writes,
                                            .variableDescriptorCount = variableCount,
                                            .pool = *pool});
        if (!set)
        {
            FAIL(set.error().message);
        }
        return {.pool = *pool, .set = *set};
    }

    void destroySet(rachis::Device& device, const BoundSet& set)
    {
        CHECK(device.destroyBindingSet(set.set).has_value());
        CHECK(device.destroyBindingPool(set.pool).has_value());
    }

    struct ColorTarget final
    {
        rachis::TextureHandle texture{};
        rachis::TextureViewHandle view{};
        rachis::BufferHandle readback{};
        rachis::TextureTransferLayout layout{};
    };

    [[nodiscard]] ColorTarget createColorTarget(rachis::Device& device,
                                                rachis::TextureUsage extra = rachis::TextureUsage::none)
    {
        ColorTarget target;
        auto texture = device.createTexture({
            .width = targetSize,
            .height = targetSize,
            .format = rachis::Format::rgba8Unorm,
            .usage = rachis::TextureUsage::renderTarget | rachis::TextureUsage::copySource | extra,
            .label = "Runtime shader color",
        });
        REQUIRE(texture.has_value());
        target.texture = *texture;
        auto view = device.createTextureView({
            .texture = target.texture,
            .usage = rachis::TextureViewUsage::renderTarget,
            .dimension = rachis::TextureViewDimension::texture2D,
        });
        REQUIRE(view.has_value());
        target.view = *view;
        auto layout = device.queryTextureTransferLayout(
            target.texture, {.extent = {.width = targetSize, .height = targetSize, .depth = 1}});
        REQUIRE(layout.has_value());
        target.layout = *layout;
        auto readback = device.createBuffer({
            .size = layout->requiredBufferSize,
            .usage = rachis::BufferUsage::copyDestination,
            .memoryType = rachis::MemoryType::readback,
            .label = "Runtime shader readback",
        });
        REQUIRE(readback.has_value());
        target.readback = *readback;
        return target;
    }

    void destroyColorTarget(rachis::Device& device, const ColorTarget& target)
    {
        CHECK(device.destroyBuffer(target.readback).has_value());
        CHECK(device.destroyTextureView(target.view).has_value());
        CHECK(device.destroyTexture(target.texture).has_value());
    }

    [[nodiscard]] std::array<std::uint8_t, 4> drawAndReadPixel(rachis::Device& device,
                                                               rachis::PipelineHandle pipeline,
                                                               rachis::BindingSetHandle set,
                                                               std::span<const std::byte> push,
                                                               const ColorTarget& target,
                                                               std::uint32_t row = targetSize / 2,
                                                               rachis::BufferHandle indirect = {},
                                                               rachis::ClearColor clear = {0, 0, 0, 0},
                                                               bool dispatchMesh = false)
    {
        auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
        REQUIRE(command.has_value());
        REQUIRE(device
                    .textureBarrier(*command,
                                    {
                                        .texture = target.texture,
                                        .stagesAfter = rachis::PipelineStage::renderTarget,
                                        .accessAfter = rachis::Access::renderTarget,
                                        .layoutAfter = rachis::TextureLayout::renderTarget,
                                    })
                    .has_value());
        const std::array attachment{rachis::ColorAttachment{
            .view = target.view,
            .loadOperation = rachis::LoadOperation::clear,
            .clearValue = clear,
        }};
        REQUIRE(device.beginRendering(*command, {.colorAttachments = attachment}).has_value());
        REQUIRE(device.bindGraphicsPipeline(*command, pipeline).has_value());
        if (set.isValid())
            REQUIRE(device.bindGraphicsBindingSet(*command, 0, set).has_value());
        if (!push.empty())
            REQUIRE(device.setGraphicsPushConstants(*command, rachis::ShaderStage::pixel, 0, push).has_value());
        REQUIRE(device
                    .setViewport(*command,
                                 {.width = static_cast<float>(targetSize), .height = static_cast<float>(targetSize)})
                    .has_value());
        REQUIRE(device.setScissor(*command, {.width = targetSize, .height = targetSize}).has_value());
        if (dispatchMesh)
            REQUIRE(device.dispatchMesh(*command, 1));
        else if (indirect.isValid())
            REQUIRE(device.drawIndirect(
                *command, {.argumentBuffer = indirect, .maxDrawCount = 2, .stride = 20, .drawIndexPrefix = true}));
        else
            REQUIRE(device.draw(*command, 3, 1, 0, 0).has_value());
        REQUIRE(device.endRendering(*command).has_value());
        REQUIRE(device
                    .textureBarrier(*command,
                                    {
                                        .texture = target.texture,
                                        .stagesBefore = rachis::PipelineStage::renderTarget,
                                        .stagesAfter = rachis::PipelineStage::copy,
                                        .accessBefore = rachis::Access::renderTarget,
                                        .accessAfter = rachis::Access::copySource,
                                        .layoutBefore = rachis::TextureLayout::renderTarget,
                                        .layoutAfter = rachis::TextureLayout::copySource,
                                    })
                    .has_value());
        const rachis::BufferTextureCopyRegion region{
            .bytesPerRow = target.layout.bytesPerRow,
            .rowsPerImage = target.layout.rowsPerImage,
            .extent = {.width = targetSize, .height = targetSize, .depth = 1},
        };
        REQUIRE(device.copyTextureToBuffer(*command, target.texture, target.readback, std::array{region}).has_value());
        auto submitted = device.submit(std::move(*command));
        REQUIRE(submitted.has_value());
        REQUIRE(device.wait(*submitted).has_value());

        std::vector<std::byte> bytes(target.layout.requiredBufferSize);
        REQUIRE(device.readBuffer(target.readback, 0, bytes).has_value());
        const auto offset = static_cast<std::size_t>(row) * target.layout.bytesPerRow + (targetSize / 2) * 4;
        return {std::to_integer<std::uint8_t>(bytes[offset]),
                std::to_integer<std::uint8_t>(bytes[offset + 1]),
                std::to_integer<std::uint8_t>(bytes[offset + 2]),
                std::to_integer<std::uint8_t>(bytes[offset + 3])};
    }

    [[nodiscard]] bool near(const std::array<std::uint8_t, 4>& actual, const std::array<std::uint8_t, 4>& expected)
    {
        for (std::size_t index = 0; index < actual.size(); ++index)
        {
            const int difference = static_cast<int>(actual[index]) - static_cast<int>(expected[index]);
            if (difference < -2 || difference > 2)
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] std::vector<std::uint32_t> dispatchAndRead(rachis::Device& device,
                                                             rachis::PipelineHandle pipeline,
                                                             rachis::BindingSetHandle set,
                                                             rachis::BufferHandle output,
                                                             std::uint32_t groups = 1)
    {
        auto readback = device.createBuffer({
            .size = computeCount * sizeof(std::uint32_t),
            .usage = rachis::BufferUsage::copyDestination,
            .memoryType = rachis::MemoryType::readback,
            .label = "Runtime compute readback",
        });
        REQUIRE(readback.has_value());
        auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::compute);
        REQUIRE(command.has_value());
        REQUIRE(device.bindComputePipeline(*command, pipeline).has_value());
        REQUIRE(device.bindComputeBindingSet(*command, 0, set).has_value());
        REQUIRE(device.dispatch(*command, groups).has_value());
        REQUIRE(device
                    .bufferBarrier(*command,
                                   {
                                       .buffer = output,
                                       .stagesBefore = rachis::PipelineStage::computeShader,
                                       .stagesAfter = rachis::PipelineStage::copy,
                                       .accessBefore = rachis::Access::unorderedAccess,
                                       .accessAfter = rachis::Access::copySource,
                                   })
                    .has_value());
        REQUIRE(
            device
                .copyBuffer(*command,
                            {.source = output, .destination = *readback, .size = computeCount * sizeof(std::uint32_t)})
                .has_value());
        auto submitted = device.submit(std::move(*command));
        REQUIRE(submitted.has_value());
        REQUIRE(device.wait(*submitted).has_value());
        std::vector<std::uint32_t> values(computeCount);
        REQUIRE(device.readBuffer(*readback, 0, std::as_writable_bytes(std::span{values})).has_value());
        CHECK(device.destroyBuffer(*readback).has_value());
        return values;
    }

    [[nodiscard]] rachis::BufferHandle createComputeOutput(rachis::Device& device)
    {
        auto output = device.createBuffer({
            .size = computeCount * sizeof(std::uint32_t),
            .usage = rachis::BufferUsage::storage | rachis::BufferUsage::copySource,
            .label = "Runtime compute output",
        });
        REQUIRE(output.has_value());
        return *output;
    }

    void checkMultiplier(std::span<const std::uint32_t> values, std::uint32_t multiplier)
    {
        CAPTURE(multiplier);
        for (std::uint32_t index = 0; index < computeCount; ++index)
        {
            CAPTURE(index);
            CHECK(values[index] == index * multiplier + computeAddend);
        }
    }

    void checkRuntimeCompute(rachis::Device& device, rachis::ShaderModuleHandle module)
    {
        auto snapshot = device.shaderModuleInterface(module);
        REQUIRE(snapshot.has_value());
        REQUIRE(snapshot->bindings.size() == 2);
        CHECK(snapshot->bindings[0].set == 0);
        CHECK(snapshot->bindings[0].binding == 13);
        CHECK(snapshot->bindings[0].type == rachis::ShaderResourceType::uniformBuffer);
        CHECK(snapshot->bindings[1].set == 0);
        CHECK(snapshot->bindings[1].binding == 40);
        CHECK(snapshot->bindings[1].type == rachis::ShaderResourceType::storageBuffer);
        REQUIRE(snapshot->workgroupSize.has_value());
        CHECK(snapshot->workgroupSize->x == 64);
        CHECK(snapshot->workgroupSize->y == 1);
        CHECK(snapshot->workgroupSize->z == 1);

        const std::array modules{module};
        const auto layout = createDerivedLayout(device, modules);
        const std::uint32_t addend = computeAddend;
        const auto params = createUploadBuffer(device, std::as_bytes(std::span{&addend, 1}), "Runtime params");

        auto defaultPipeline = device.createComputePipeline({.layout = layout.pipelineLayout, .computeShader = module});
        if (!defaultPipeline)
        {
            FAIL(defaultPipeline.error().message);
        }
        const std::array tripled{rachis::SpecializationConstant::makeUnsignedInt32(multiplierId, 3)};
        auto tripledPipeline = device.createComputePipeline(
            {.layout = layout.pipelineLayout, .computeShader = module, .specializationConstants = tripled});
        if (!tripledPipeline)
        {
            FAIL(tripledPipeline.error().message);
        }
        const std::array wrongType{rachis::SpecializationConstant::makeFloat32(multiplierId, 3.0F)};
        auto wrongTypePipeline = device.createComputePipeline({
            .layout = layout.pipelineLayout,
            .computeShader = module,
            .specializationConstants = wrongType,
        });
        REQUIRE_FALSE(wrongTypePipeline.has_value());
        CHECK(wrongTypePipeline.error().code == rachis::ErrorCode::invalidArgument);

        const std::array unknown{rachis::SpecializationConstant::makeUnsignedInt32(99, 3)};
        auto unknownPipeline = device.createComputePipeline(
            {.layout = layout.pipelineLayout, .computeShader = module, .specializationConstants = unknown});
        REQUIRE(unknownPipeline.has_value());

        for (const auto& [pipeline, multiplier] : std::array{
                 std::pair{*defaultPipeline, 5U}, std::pair{*tripledPipeline, 3U}, std::pair{*unknownPipeline, 5U}})
        {
            const auto output = createComputeOutput(device);
            const std::array writes{
                rachis::BindingWrite{.binding = 13, .resource = rachis::BufferBinding{.buffer = params}},
                rachis::BindingWrite{
                    .binding = 40,
                    .resource = rachis::BufferBinding{.buffer = output},
                },
            };
            const auto set = createSet(device, layout, 0, writes);
            checkMultiplier(dispatchAndRead(device, pipeline, set.set, output), multiplier);
            destroySet(device, set);
            CHECK(device.destroyBuffer(output).has_value());
        }

        CHECK(device.destroyPipeline(*unknownPipeline).has_value());
        CHECK(device.destroyPipeline(*tripledPipeline).has_value());
        CHECK(device.destroyPipeline(*defaultPipeline).has_value());
        CHECK(device.destroyBuffer(params).has_value());
        destroyLayout(device, layout);
    }

} // namespace

TEST_CASE("Runtime SPIR-V keeps a buffer binding adjacent to an array distinct", RACHIS_RUNTIME_SHADER_TAGS)
{
    using namespace rachis;
    for (const auto& spec : runtimeBackends())
    {
        CAPTURE(spec.name);
        auto device = rachis::createDevice(spec.desc);
        if (!device && spec.skipWhenUnavailable && test::skipWithoutCreatedDevice(device))
            continue;
        REQUIRE(device);
        const std::array defaults{SpecializationConstant::makeUnsignedInt32(multiplierId, 5)};
        auto desc = spirvModule(ShaderStage::compute, spirvBytes(spirv::compute), "Adjacent UAV registers");
        desc.specializationConstants = defaults;
        auto module = device->createShaderModule(desc);
        REQUIRE(module);
        const std::array entries{BindingLayoutEntry{13, BindingType::uniformBuffer, ShaderStage::compute},
                                 BindingLayoutEntry{39, BindingType::storageBuffer, ShaderStage::compute, 2},
                                 BindingLayoutEntry{40, BindingType::storageBuffer, ShaderStage::compute}};
        auto bindings = device->createBindingLayout({.entries = entries});
        REQUIRE(bindings);
        RuntimeLayout layout;
        layout.bindingLayouts = {*bindings};
        layout.poolSizes = {{{BindingType::uniformBuffer, 1}, {BindingType::storageBuffer, 3}}};
        auto pipelineLayout = device->createPipelineLayout({.bindingLayouts = layout.bindingLayouts});
        REQUIRE(pipelineLayout);
        layout.pipelineLayout = *pipelineLayout;
        auto pipeline = device->createComputePipeline({.layout = layout.pipelineLayout, .computeShader = *module});
        REQUIRE(pipeline);
        const std::uint32_t addend = computeAddend;
        const auto params = createUploadBuffer(*device, std::as_bytes(std::span{&addend, 1}), "Adjacent binding input");
        const auto unused = createComputeOutput(*device);
        const auto output = createComputeOutput(*device);
        const std::array writes{
            BindingWrite{.binding = 13, .resource = BufferBinding{.buffer = params}},
            BindingWrite{.binding = 39, .arrayElement = 0, .resource = BufferBinding{.buffer = unused}},
            BindingWrite{.binding = 39, .arrayElement = 1, .resource = BufferBinding{.buffer = unused}},
            BindingWrite{.binding = 40, .resource = BufferBinding{.buffer = output}}};
        const auto set = createSet(*device, layout, 0, writes);
        checkMultiplier(dispatchAndRead(*device, *pipeline, set.set, output), 5);
        destroySet(*device, set);
        REQUIRE(device->destroyPipeline(*pipeline));
        destroyLayout(*device, layout);
        REQUIRE(device->destroyShaderModule(*module));
        REQUIRE(device->destroyBuffer(output));
        REQUIRE(device->destroyBuffer(unused));
        REQUIRE(device->destroyBuffer(params));
    }
}

TEST_CASE("Runtime SPIR-V vertex and pixel shaders draw with pipeline specialization constants",
          RACHIS_RUNTIME_SHADER_TAGS)
{
    for (const auto& spec : runtimeBackends())
    {
        CAPTURE(spec.name);
        auto created = rachis::createDevice(spec.desc);
        if (!created && spec.skipWhenUnavailable && rachis::test::skipWithoutCreatedDevice(created))
        {
            continue;
        }
        REQUIRE(created.has_value());
        auto device = std::move(*created);

        auto vertex = device.createShaderModule(
            spirvModule(rachis::ShaderStage::vertex, spirvBytes(spirv::vertex), "Runtime VS"));
        auto pixel =
            device.createShaderModule(spirvModule(rachis::ShaderStage::pixel, spirvBytes(spirv::pixel), "Runtime PS"));
        if (!runsSpirv(spec.desc.backend))
        {
            REQUIRE_FALSE(vertex.has_value());
            CHECK(vertex.error().code == rachis::ErrorCode::unsupported);
            REQUIRE_FALSE(pixel.has_value());
            CHECK(pixel.error().code == rachis::ErrorCode::unsupported);
            continue;
        }
        if (!vertex)
        {
            FAIL(vertex.error().message);
        }
        if (!pixel)
        {
            FAIL(pixel.error().message);
        }

        const std::array modules{*vertex, *pixel};
        const auto layout = createDerivedLayout(device, modules);
        REQUIRE(layout.bindingLayouts.size() == 1);

        const std::array tint{0.8F, 0.4F, 0.2F, 1.0F};
        const std::array bias{0.1F, 0.2F, 0.3F, 0.0F};
        const auto tintBuffer = createUploadBuffer(device, std::as_bytes(std::span{tint}), "Runtime tint");
        const std::array writes{
            rachis::BindingWrite{.binding = 13, .resource = rachis::BufferBinding{.buffer = tintBuffer}},
        };
        const auto set = createSet(device, layout, 0, writes);

        const std::array colorTargets{rachis::ColorTargetState{.format = rachis::Format::rgba8Unorm}};
        const auto makePipeline = [&](std::span<const rachis::SpecializationConstant> constants) {
            auto pipeline = device.createGraphicsPipeline({
                .layout = layout.pipelineLayout,
                .vertexShader = *vertex,
                .pixelShader = *pixel,
                .cullMode = rachis::CullMode::none,
                .colorTargets = colorTargets,
                .label = "Runtime SPIR-V pipeline",
                .specializationConstants = constants,
            });
            if (!pipeline)
            {
                FAIL(pipeline.error().message);
            }
            return *pipeline;
        };
        const auto unscaled = makePipeline({});
        const std::array halved{rachis::SpecializationConstant::makeFloat32(colorScaleId, 0.5F)};
        const auto scaled = makePipeline(halved);

        const auto target = createColorTarget(device);
        const auto push = std::as_bytes(std::span{bias});
        CHECK(near(drawAndReadPixel(device, unscaled, set.set, push, target), {230, 153, 128, 255}));
        CHECK(near(drawAndReadPixel(device, scaled, set.set, push, target), {128, 102, 102, 128}));

        destroyColorTarget(device, target);
        CHECK(device.destroyPipeline(scaled).has_value());
        CHECK(device.destroyPipeline(unscaled).has_value());
        destroySet(device, set);
        CHECK(device.destroyBuffer(tintBuffer).has_value());
        destroyLayout(device, layout);
        CHECK(device.destroyShaderModule(*pixel).has_value());
        CHECK(device.destroyShaderModule(*vertex).has_value());
        const auto counts = device.diagnosticCounts();
        CHECK(counts.errors == 0);
        CHECK(counts.corruptions == 0);
    }
}

#if RACHIS_ENABLE_METAL
TEST_CASE("Metal dispatches a runtime SPIR-V task and mesh shader with a shared payload", RACHIS_RUNTIME_SHADER_TAGS)
{
    using namespace rachis;
    auto created = createDevice(DeviceDesc{.backend = Backend::metal});
    REQUIRE(created);
    auto& device = *created;
    if (!rachis::test::requireCapabilities(device).taskShaders)
        SKIP("The Metal GPU does not support task shaders.");
    auto task = device.createShaderModule(spirvModule(ShaderStage::task, spirvBytes(spirv::task), "Task"));
    if (!task)
        FAIL(task.error().message);
    auto mesh = device.createShaderModule(spirvModule(ShaderStage::mesh, spirvBytes(spirv::mesh), "Mesh"));
    if (!mesh)
        FAIL(mesh.error().message);
    auto pixel = device.createShaderModule(spirvModule(ShaderStage::pixel, spirvBytes(spirv::pixel), "Pixel"));
    REQUIRE(pixel);
    const auto layout = createDerivedLayout(device, std::array{*task, *mesh, *pixel});
    const std::array formats{ColorTargetState{.format = Format::rgba8Unorm}};
    GraphicsPipelineDesc desc{.layout = layout.pipelineLayout,
                              .pixelShader = *pixel,
                              .taskShader = *task,
                              .meshShader = *mesh,
                              .cullMode = CullMode::none,
                              .colorTargets = formats};
    const std::array tooLarge{SpecializationConstant::makeUnsignedInt32(5, 0xffffffffU)};
    desc.specializationConstants = tooLarge;
    auto invalid = device.createGraphicsPipeline(desc);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().code == ErrorCode::unsupported);
    const std::array twoThreads{SpecializationConstant::makeUnsignedInt32(5, 2)};
    desc.specializationConstants = twoThreads;
    auto pipeline = device.createGraphicsPipeline(desc);
    if (!pipeline)
        FAIL(pipeline.error().message);
    const std::array<float, 4> bias{};
    const auto target = createColorTarget(device);
    CHECK(near(
        drawAndReadPixel(device, *pipeline, {}, std::as_bytes(std::span{bias}), target, targetSize / 2, {}, {}, true),
        {0, 255, 0, 255}));
    destroyColorTarget(device, target);
    REQUIRE(device.destroyPipeline(*pipeline));
    destroyLayout(device, layout);
    REQUIRE(device.destroyShaderModule(*pixel));
    REQUIRE(device.destroyShaderModule(*mesh));
    REQUIRE(device.destroyShaderModule(*task));
}

TEST_CASE("Metal compiles a runtime SPIR-V ray query and reflects its acceleration structure",
          RACHIS_RUNTIME_SHADER_TAGS)
{
    using namespace rachis;
    auto created = createDevice(DeviceDesc{.backend = Backend::metal});
    REQUIRE(created);
    auto& device = *created;
    auto shader =
        device.createShaderModule(spirvModule(ShaderStage::compute, spirvBytes(spirv::rayQueryCompute), "Ray query"));
    if (!shader)
        FAIL(shader.error().message);
    auto reflected = device.shaderModuleInterface(*shader);
    REQUIRE(reflected);
    REQUIRE(reflected->bindings.size() == 2);
    CHECK(std::ranges::any_of(reflected->bindings, [](const auto& binding) {
        return binding.set == 0 && binding.binding == 4 && binding.type == ShaderResourceType::accelerationStructure &&
               binding.count == 1;
    }));
    REQUIRE(device.destroyShaderModule(*shader));
}

TEST_CASE("Metal runtime SPIR-V ray queries distinguish hit and translated miss after building a scene",
          RACHIS_RUNTIME_SHADER_TAGS)
{
    using namespace rachis;
    auto created = createDevice(DeviceDesc{.backend = Backend::metal, .validation = ValidationLevel::standard});
    REQUIRE(created);
    auto& device = *created;
    REQUIRE(device.capabilities());
    if (!device.capabilities()->rayQuery)
        SKIP("The selected Metal adapter lacks inline ray queries.");
    const bool array = GENERATE(false, true);
    CAPTURE(array);
    const auto count = array ? 2U : 1U;
    const auto bytes = count * sizeof(std::uint32_t);
    const auto code = array ? spirvBytes(spirv::rayArrayCompute) : spirvBytes(spirv::rayQueryCompute);
    auto shader = device.createShaderModule(spirvModule(ShaderStage::compute, code, "Query scene"));
    REQUIRE(shader);
    const std::array modules{*shader};
    auto layout = createDerivedLayout(device, modules, array ? count : 0U);
    auto pipeline = device.createComputePipeline({.layout = layout.pipelineLayout, .computeShader = *shader});
    REQUIRE(pipeline);
    const std::array vertices{-1.f, -1.f, 0.f, 1.f, -1.f, 0.f, 0.f, 1.f, 0.f};
    auto vertex = device.createBuffer({.size = sizeof(vertices),
                                       .usage = BufferUsage::accelerationStructureBuildInput,
                                       .memoryType = MemoryType::upload});
    REQUIRE(vertex);
    REQUIRE(device.writeBuffer(*vertex, 0, std::as_bytes(std::span(vertices))));
    const std::array geometry{AccelerationStructureGeometry{
        .data = AccelerationStructureTriangleGeometry{.vertexBuffer = *vertex, .vertexCount = 3, .vertexStride = 12},
        .flags = AccelerationStructureGeometryFlag::opaque}};
    const BottomLevelAccelerationStructureBuildInput bottomInput{.geometries = geometry};
    const auto bottomSize = device.queryBottomLevelAccelerationStructureBuildSizes(bottomInput);
    const auto topSize = device.queryTopLevelAccelerationStructureBuildSizes({.instanceCount = 1});
    REQUIRE(bottomSize);
    REQUIRE(topSize);
    auto scratch = device.createBuffer({.size = std::max(bottomSize->buildScratchSize, topSize->buildScratchSize),
                                        .usage = BufferUsage::accelerationStructureScratch});
    auto storage = device.createBuffer(
        {.size = bottomSize->accelerationStructureSize, .usage = BufferUsage::accelerationStructureStorage});
    REQUIRE(scratch);
    REQUIRE(storage);
    auto blas = device.createAccelerationStructure({.storage = *storage});
    REQUIRE(blas);
    const BottomLevelAccelerationStructureBuildDesc build{
        .destination = *blas, .input = bottomInput, .scratch = *scratch};
    {
        auto abandoned = rachis::test::acquireCommandBuffer(device, QueueType::compute);
        REQUIRE(abandoned);
        REQUIRE(device.buildBottomLevelAccelerationStructure(*abandoned, build));
    }
    auto producer = rachis::test::acquireCommandBuffer(device, QueueType::compute);
    REQUIRE(producer);
    REQUIRE(device.buildBottomLevelAccelerationStructure(*producer, build));
    CHECK_FALSE(device.buildBottomLevelAccelerationStructure(*producer, build));
    REQUIRE(device.destroyBuffer(*vertex));
    REQUIRE(device.destroyBuffer(*storage));

    for (const float translateX : {0.f, 4.f})
    {
        CAPTURE(translateX);
        auto command = rachis::test::acquireCommandBuffer(device, QueueType::compute);
        REQUIRE(command);
        std::vector<AccelerationStructureHandle> scenes;
        std::vector<BindingWrite> writes;
        for (std::uint32_t i = 0; i < count; ++i)
        {
            auto sceneStorage = device.createBuffer(
                {.size = topSize->accelerationStructureSize, .usage = BufferUsage::accelerationStructureStorage});
            REQUIRE(sceneStorage);
            auto scene = device.createAccelerationStructure(
                {.type = AccelerationStructureType::topLevel, .storage = *sceneStorage});
            REQUIRE(scene);
            REQUIRE(device.destroyBuffer(*sceneStorage));
            AccelerationStructureInstance instance{.bottomLevel = *blas};
            instance.transform[3] = i == 0 ? translateX : 4.f - translateX;
            REQUIRE(device.buildTopLevelAccelerationStructure(
                *command, {.destination = *scene, .instances = std::span(&instance, 1), .scratch = *scratch}));
            scenes.push_back(*scene);
            writes.push_back({.binding = array ? 8U : 4U, .arrayElement = i, .resource = *scene});
        }
        auto output = device.createBuffer({.size = bytes, .usage = BufferUsage::storage | BufferUsage::copySource});
        auto readback = device.createBuffer(
            {.size = bytes, .usage = BufferUsage::copyDestination, .memoryType = MemoryType::readback});
        REQUIRE(output);
        REQUIRE(readback);
        writes.push_back(
            {.binding = 7, .resource = BufferBinding{.buffer = *output, .size = bytes, .structureByteStride = 4}});
        auto bound = createSet(device, layout, 0, writes, array ? count : 0U);
        REQUIRE(device.bindComputePipeline(*command, *pipeline));
        REQUIRE(device.bindComputeBindingSet(*command, 0, bound.set));
        REQUIRE(device.dispatch(*command, count));
        REQUIRE(device.bufferBarrier(*command,
                                     {.buffer = *output,
                                      .stagesBefore = PipelineStage::computeShader,
                                      .stagesAfter = PipelineStage::copy,
                                      .accessBefore = Access::unorderedAccess,
                                      .accessAfter = Access::copySource}));
        REQUIRE(device.copyBuffer(*command, {.source = *output, .destination = *readback, .size = bytes}));
        destroySet(device, bound);
        for (auto scene : scenes)
            REQUIRE(device.destroyAccelerationStructure(scene));
        REQUIRE(device.destroyBuffer(*output));
        if (translateX == 0.f)
        {
            auto unordered = device.submit(std::move(*command));
            REQUIRE_FALSE(unordered);
            CHECK(unordered.error().code == ErrorCode::invalidState);
            auto built = device.submit(std::move(*producer));
            REQUIRE(built);
        }
        else
            REQUIRE(device.destroyAccelerationStructure(*blas));
        auto submitted = device.submit(std::move(*command));
        REQUIRE(submitted);
        REQUIRE(device.wait(*submitted));
        std::array<std::uint32_t, 2> hits{9, 9};
        REQUIRE(device.readBuffer(*readback, 0, std::as_writable_bytes(std::span(hits).first(count))));
        CHECK(hits[0] == (translateX == 0.f ? 1U : 0U));
        if (array)
            CHECK(hits[1] == (translateX == 0.f ? 0U : 1U));
        REQUIRE(device.destroyBuffer(*readback));
    }
    REQUIRE(device.destroyBuffer(*scratch));
    REQUIRE(device.destroyPipeline(*pipeline));
    destroyLayout(device, layout);
    REQUIRE(device.destroyShaderModule(*shader));
    CHECK(device.diagnosticCounts().errors == 0);
}

#endif

TEST_CASE("Metal SPIR-V DrawIndex reads direct and indirect record indices", RACHIS_RUNTIME_SHADER_TAGS)
{
    for (const auto& spec : runtimeBackends())
    {
        if (spec.desc.backend != rachis::Backend::metal)
            continue;
        auto created = rachis::createDevice(spec.desc);
        REQUIRE(created);
        auto device = std::move(*created);
        auto vertexDesc = spirvModule(rachis::ShaderStage::vertex, spirvBytes(spirv::drawIndexVertex), "Draw index");
        auto vertex = device.createShaderModule(vertexDesc);
        if (!vertex)
            FAIL(vertex.error().message);
        auto reflected = device.shaderModuleInterface(*vertex);
        REQUIRE(reflected);
        CHECK(reflected->drawIndex);
        CHECK(reflected->bindings.empty());
        vertexDesc.reflectInterface = false;
        REQUIRE_FALSE(device.createShaderModule(vertexDesc));
        vertexDesc.shaderInterface.drawIndex = true;
        auto declared = device.createShaderModule(vertexDesc);
        REQUIRE(declared);
        auto pixel =
            device.createShaderModule(spirvModule(rachis::ShaderStage::pixel, spirvBytes(spirv::pixel), "Pixel"));
        REQUIRE(pixel);
        const auto layout = createDerivedLayout(device, std::array{*declared, *pixel});
        const std::array formats{rachis::ColorTargetState{.format = rachis::Format::rgba8Unorm}};
        const auto pipeline = device.createGraphicsPipeline({.layout = layout.pipelineLayout,
                                                             .vertexShader = *declared,
                                                             .pixelShader = *pixel,
                                                             .cullMode = rachis::CullMode::none,
                                                             .colorTargets = formats});
        if (!pipeline)
            FAIL(pipeline.error().message);
        const std::array<std::uint32_t, 10> records{0, 3, 1, 0, 0, 1, 3, 1, 0, 0};
        auto arguments = device.createBuffer({.size = sizeof(records),
                                              .usage = rachis::BufferUsage::indirect,
                                              .memoryType = rachis::MemoryType::upload});
        REQUIRE(arguments);
        REQUIRE(device.writeBuffer(*arguments, 0, std::as_bytes(std::span{records})));
        const auto target = createColorTarget(device);
        const std::array<float, 4> zero{};
        const auto push = std::as_bytes(std::span{zero});
        CHECK(near(drawAndReadPixel(device, *pipeline, {}, push, target), {255, 0, 0, 255}));
        CHECK(
            near(drawAndReadPixel(device, *pipeline, {}, push, target, targetSize / 2, *arguments), {0, 255, 0, 255}));
        destroyColorTarget(device, target);
        REQUIRE(device.destroyBuffer(*arguments));
        REQUIRE(device.destroyPipeline(*pipeline));
        destroyLayout(device, layout);
        REQUIRE(device.destroyShaderModule(*pixel));
        REQUIRE(device.destroyShaderModule(*declared));
        REQUIRE(device.destroyShaderModule(*vertex));
        CHECK(device.diagnosticCounts().errors == 0);
    }
}

TEST_CASE("Metal runtime SPIR-V indexes a variable descriptor array", RACHIS_RUNTIME_SHADER_TAGS)
{
    for (const auto& spec : runtimeBackends())
    {
        if (spec.desc.backend != rachis::Backend::metal)
            continue;
        auto created = rachis::createDevice(spec.desc);
        REQUIRE(created);
        auto device = std::move(*created);
        if (!rachis::test::requireCapabilities(device).variableDescriptorCountBindingArrays)
            SKIP("Variable descriptor arrays are unavailable.");
        auto module = device.createShaderModule(
            spirvModule(rachis::ShaderStage::compute, spirvBytes(spirv::runtimeArrayCompute), "Variable descriptors"));
        if (!module)
            FAIL(module.error().message);
        const auto reflected = device.shaderModuleInterface(*module);
        REQUIRE(reflected);
        REQUIRE(reflected->bindings.size() == 2);
        CHECK(reflected->bindings.back().count == rachis::unboundedBindingCount);
        const auto derived = rachis::derivePipelineLayout(std::array{*reflected});
        REQUIRE(derived);
        const auto layout = device.createBindingLayout({.entries = derived->bindingSets.front()});
        REQUIRE(layout);
        const auto pipelineLayout = device.createPipelineLayout({.bindingLayouts = std::array{*layout}});
        REQUIRE(pipelineLayout);
        const auto pipeline = device.createComputePipeline({.layout = *pipelineLayout, .computeShader = *module});
        if (!pipeline)
            FAIL(pipeline.error().message);
        const std::array sizes{rachis::BindingPoolSize{rachis::BindingType::storageBuffer, 1},
                               rachis::BindingPoolSize{rachis::BindingType::uniformBuffer, 3}};
        auto pool = device.createBindingPool({.maxBindingSets = 1, .sizes = sizes});
        REQUIRE(pool);
        const auto output = createComputeOutput(device);
        const std::array<std::uint32_t, 3> expected{11, 22, 37};
        std::array<rachis::BufferHandle, 3> inputs{};
        std::vector<rachis::BindingWrite> writes{{0, 0, rachis::BufferBinding{output, 0, 256, sizeof(std::uint32_t)}}};
        for (std::uint32_t i = 0; i < inputs.size(); ++i)
        {
            inputs[i] = createUploadBuffer(device, std::as_bytes(std::span{&expected[i], 1}), "Array element");
            writes.push_back({7, i, rachis::BufferBinding{inputs[i]}});
        }
        auto set =
            device.createBindingSet({.layout = *layout, .writes = writes, .variableDescriptorCount = 3, .pool = *pool});
        if (!set)
            FAIL(set.error().message);
        const auto values = dispatchAndRead(device, *pipeline, *set, output);
        for (std::size_t i = 0; i < values.size(); ++i)
            CHECK(values[i] == expected[i % expected.size()]);
        REQUIRE(device.destroyBindingSet(*set));
        REQUIRE(device.destroyBindingPool(*pool));
        REQUIRE(device.destroyPipeline(*pipeline));
        REQUIRE(device.destroyPipelineLayout(*pipelineLayout));
        REQUIRE(device.destroyBindingLayout(*layout));
        REQUIRE(device.destroyShaderModule(*module));
        REQUIRE(device.destroyBuffer(output));
        for (const auto input : inputs)
            REQUIRE(device.destroyBuffer(input));
    }
}

TEST_CASE("Combined texture sampler bindings sample with immutable and writable samplers", RACHIS_RUNTIME_SHADER_TAGS)
{
    using namespace rachis;
    for (const auto& spec : runtimeBackends())
    {
        CAPTURE(spec.name);
        auto created = createDevice(spec.desc);
        if (!created && spec.skipWhenUnavailable)
            continue;
        REQUIRE(created);
        auto& device = *created;
        auto shader = device.createShaderModule(
            spirvModule(ShaderStage::compute, spirvBytes(spirv::combinedCompute), "Combined sampling"));
        if (!shader)
            FAIL(shader.error().message);
        auto image = device.createTexture({.width = 1,
                                           .height = 1,
                                           .format = Format::rgba8Unorm,
                                           .usage = TextureUsage::sampled | TextureUsage::renderTarget});
        REQUIRE(image);
        auto target = device.createTextureView({.texture = *image, .usage = TextureViewUsage::renderTarget});
        auto view = device.createTextureView({.texture = *image});
        REQUIRE(target);
        REQUIRE(view);
        auto command = rachis::test::acquireCommandBuffer(device, QueueType::graphics);
        REQUIRE(command);
        REQUIRE(device.textureBarrier(*command,
                                      {.texture = *image,
                                       .stagesAfter = PipelineStage::renderTarget,
                                       .accessAfter = Access::renderTarget,
                                       .layoutAfter = TextureLayout::renderTarget}));
        const std::array clear{
            ColorAttachment{.view = *target, .loadOperation = LoadOperation::clear, .clearValue = {0, 1, 0, 1}}};
        REQUIRE(device.beginRendering(*command, {.colorAttachments = clear}));
        REQUIRE(device.endRendering(*command));
        REQUIRE(device.textureBarrier(*command,
                                      {.texture = *image,
                                       .stagesBefore = PipelineStage::renderTarget,
                                       .stagesAfter = PipelineStage::computeShader,
                                       .accessBefore = Access::renderTarget,
                                       .accessAfter = Access::shaderResource,
                                       .layoutBefore = TextureLayout::renderTarget,
                                       .layoutAfter = TextureLayout::shaderResource}));
        auto point = device.submit(std::move(*command));
        REQUIRE(point);
        REQUIRE(device.wait(*point));
        auto caps = device.capabilities();
        REQUIRE(caps);
        if (caps->variableDescriptorCountBindingArrays)
        {
            for (const auto type : {BindingType::sampledTexture, BindingType::sampler})
            {
                const std::array mixed{BindingLayoutEntry{.binding = 4,
                                                          .type = BindingType::combinedTextureSampler,
                                                          .visibility = ShaderStage::compute},
                                       BindingLayoutEntry{.binding = 7,
                                                          .type = type,
                                                          .visibility = ShaderStage::compute,
                                                          .count = unboundedBindingCount,
                                                          .flags = BindingFlag::variableDescriptorCount}};
                auto mixedLayout = device.createBindingLayout({.entries = mixed});
                if (!mixedLayout)
                    FAIL(mixedLayout.error().message);
                const std::array layouts{*mixedLayout};
                auto pipelineLayout = device.createPipelineLayout({.bindingLayouts = layouts});
                if (!pipelineLayout)
                    FAIL(pipelineLayout.error().message);
                CHECK(device.destroyPipelineLayout(*pipelineLayout));
                CHECK(device.destroyBindingLayout(*mixedLayout));
            }
        }
        for (bool immutable : {false, true})
        {
            CAPTURE(immutable);
            auto sampler = device.createSampler({});
            REQUIRE(sampler);
            const std::array samplers{*sampler};
            const std::array entries{
                BindingLayoutEntry{.binding = 4,
                                   .type = BindingType::combinedTextureSampler,
                                   .visibility = ShaderStage::compute,
                                   .immutableSamplers = immutable ? std::span<const SamplerHandle>{samplers}
                                                                  : std::span<const SamplerHandle>{}},
                BindingLayoutEntry{
                    .binding = 7, .type = BindingType::storageBuffer, .visibility = ShaderStage::compute}};
            auto layout = device.createBindingLayout({.entries = entries});
            if (!layout)
                FAIL(layout.error().message);
            const std::array layouts{*layout};
            auto pipelineLayout = device.createPipelineLayout({.bindingLayouts = layouts});
            REQUIRE(pipelineLayout);
            auto pipeline = device.createComputePipeline({.layout = *pipelineLayout, .computeShader = *shader});
            if (!pipeline)
                FAIL(pipeline.error().message);
            const std::array sizes{BindingPoolSize{BindingType::combinedTextureSampler, 1},
                                   BindingPoolSize{BindingType::storageBuffer, 1}};
            auto pool = device.createBindingPool({.maxBindingSets = 1, .sizes = sizes});
            REQUIRE(pool);
            auto output = createComputeOutput(device);
            if (immutable)
                REQUIRE(device.destroySampler(*sampler));
            const std::array writes{
                BindingWrite{.binding = 4,
                             .resource = immutable ? BindingResource{*view}
                                                   : BindingResource{CombinedTextureSampler{*view, *sampler}}},
                BindingWrite{.binding = 7, .resource = BufferBinding{.buffer = output}}};
            auto set = device.createBindingSet({.layout = *layout, .writes = writes, .pool = *pool});
            if (!set)
                FAIL(set.error().message);
            REQUIRE(device.updateBindingSet(*set, std::span(writes).first(1)));
            if (!immutable)
                REQUIRE(device.destroySampler(*sampler));
            const auto values = dispatchAndRead(device, *pipeline, *set, output);
            for (std::uint32_t i = 0; i < values.size(); ++i)
                CHECK(values[i] == 255 + i);
            CHECK(device.diagnosticCounts().errors == 0);
        }
    }
}

TEST_CASE("Runtime SPIR-V reads and writes typed buffer views", RACHIS_RUNTIME_SHADER_TAGS)
{
    using namespace rachis;
    for (const auto& spec : runtimeBackends())
    {
        CAPTURE(spec.name);
        auto created = createDevice(spec.desc);
        if (!created && spec.skipWhenUnavailable)
            continue;
        REQUIRE(created);
        auto& device = *created;
        auto module = device.createShaderModule(
            spirvModule(ShaderStage::compute, spirvBytes(spirv::texelCompute), "Texel arithmetic"));
        if (!module)
            FAIL(module.error().message);
        auto layout = createDerivedLayout(device, std::array{*module});
        auto pipeline = device.createComputePipeline({.layout = layout.pipelineLayout, .computeShader = *module});
        if (!pipeline)
            FAIL(pipeline.error().message);
        std::array<std::uint32_t, computeCount> values{};
        for (std::uint32_t i = 0; i < computeCount; ++i)
            values[i] = i;
        auto upload = device.createBuffer(
            {.size = sizeof(values), .usage = BufferUsage::copySource, .memoryType = MemoryType::upload});
        REQUIRE(upload);
        REQUIRE(device.writeBuffer(*upload, 0, std::as_bytes(std::span{values})));
        auto input =
            device.createBuffer({.size = sizeof(values), .usage = BufferUsage::storage | BufferUsage::copyDestination});
        REQUIRE(input);
        auto command = rachis::test::acquireCommandBuffer(device, QueueType::graphics);
        REQUIRE(command);
        REQUIRE(device.copyBuffer(*command, {.source = *upload, .destination = *input, .size = sizeof(values)}));
        REQUIRE(device.bufferBarrier(*command,
                                     {.buffer = *input,
                                      .stagesBefore = PipelineStage::copy,
                                      .stagesAfter = PipelineStage::computeShader,
                                      .accessBefore = Access::copyDestination,
                                      .accessAfter = Access::shaderResource}));
        auto point = device.submit(std::move(*command));
        REQUIRE(point);
        REQUIRE(device.wait(*point));
        auto output = createComputeOutput(device);
        const std::array writes{
            BindingWrite{.binding = 0, .resource = BufferBinding{.buffer = *input, .texelFormat = Format::r32Uint}},
            BindingWrite{.binding = 1, .resource = BufferBinding{.buffer = output, .texelFormat = Format::r32Uint}}};
        const auto set = createSet(device, layout, 0, writes);
        for (const auto invalid : {BufferBinding{.buffer = *input},
                                   BufferBinding{.buffer = *input, .size = 3, .texelFormat = Format::r32Uint}})
        {
            const std::array update{BindingWrite{.binding = 0, .resource = invalid}};
            const auto rejected = device.updateBindingSet(set.set, update);
            REQUIRE_FALSE(rejected);
            CHECK(rejected.error().code == ErrorCode::invalidArgument);
        }
        REQUIRE(device.destroyBuffer(*input));
        checkMultiplier(dispatchAndRead(device, *pipeline, set.set, output), 3);
        CHECK(device.diagnosticCounts().errors == 0);
    }
}

TEST_CASE("Metal SPIR-V compute pipelines specialize their threadgroup dimensions", RACHIS_RUNTIME_SHADER_TAGS)
{
    using namespace rachis;
    for (const auto& spec : runtimeBackends())
    {
        if (spec.desc.backend != Backend::metal)
            continue;
        auto device = createDevice(spec.desc);
        REQUIRE(device);
        const std::array defaults{SpecializationConstant::makeUnsignedInt32(0, computeCount)};
        auto desc = spirvModule(ShaderStage::compute, spirvBytes(spirv::workgroupCompute), "Specialized threadgroup");
        desc.specializationConstants = defaults;
        auto module = device->createShaderModule(desc);
        REQUIRE(module);
        const std::array modules{*module};
        const auto layout = createDerivedLayout(*device, modules);
        const auto output = createComputeOutput(*device);
        const std::array writes{BindingWrite{.binding = 0, .resource = BufferBinding{.buffer = output}}};
        const auto set = createSet(*device, layout, 0, writes);
        for (const auto width : {32U, 64U})
        {
            const std::array overrides{SpecializationConstant::makeUnsignedInt32(0, width)};
            ComputePipelineDesc pipelineDesc{.layout = layout.pipelineLayout, .computeShader = *module};
            if (width != computeCount)
                pipelineDesc.specializationConstants = overrides;
            auto pipeline = device->createComputePipeline(pipelineDesc);
            REQUIRE(pipeline);
            const auto values = dispatchAndRead(*device, *pipeline, set.set, output, computeCount / width);
            CHECK(std::ranges::all_of(values, [width](auto value) { return value == width; }));
            CHECK(device->destroyPipeline(*pipeline));
        }
        destroySet(*device, set);
        CHECK(device->destroyBuffer(output));
        destroyLayout(*device, layout);
        CHECK(device->destroyShaderModule(*module));
    }
}

TEST_CASE("Runtime SPIR-V compute shaders use sparse bindings and specialization constants", RACHIS_RUNTIME_SHADER_TAGS)
{
    for (const auto& spec : runtimeBackends())
    {
        CAPTURE(spec.name);
        auto created = rachis::createDevice(spec.desc);
        if (!created && spec.skipWhenUnavailable && rachis::test::skipWithoutCreatedDevice(created))
        {
            continue;
        }
        REQUIRE(created.has_value());
        auto device = std::move(*created);

        const std::array defaults{rachis::SpecializationConstant::makeUnsignedInt32(multiplierId, 5)};
        auto desc = spirvModule(rachis::ShaderStage::compute, spirvBytes(spirv::compute), "Runtime CS");
        desc.specializationConstants = defaults;
        auto module = device.createShaderModule(desc);
        if (!runsSpirv(spec.desc.backend))
        {
            REQUIRE_FALSE(module.has_value());
            CHECK(module.error().code == rachis::ErrorCode::unsupported);
            continue;
        }
        if (!module)
        {
            FAIL(module.error().message);
        }
        const std::array wrongDefaultType{rachis::SpecializationConstant::makeFloat32(multiplierId, 5.0F)};
        auto badDefaultDesc = spirvModule(rachis::ShaderStage::compute, spirvBytes(spirv::compute), "Bad Default");
        badDefaultDesc.specializationConstants = wrongDefaultType;
        auto badDefault = device.createShaderModule(badDefaultDesc);
        REQUIRE_FALSE(badDefault.has_value());
        CHECK(badDefault.error().code == rachis::ErrorCode::invalidArgument);

        checkRuntimeCompute(device, *module);
        CHECK(device.destroyShaderModule(*module).has_value());
        const auto counts = device.diagnosticCounts();
        CHECK(counts.errors == 0);
        CHECK(counts.corruptions == 0);
    }
}

TEST_CASE("Runtime SPIR-V modules check a declared interface against the code", RACHIS_RUNTIME_SHADER_TAGS)
{
    for (const auto& spec : runtimeBackends())
    {
        CAPTURE(spec.name);
        if (!runsSpirv(spec.desc.backend))
        {
            continue;
        }
        auto created = rachis::createDevice(spec.desc);
        if (!created && spec.skipWhenUnavailable && rachis::test::skipWithoutCreatedDevice(created))
        {
            continue;
        }
        REQUIRE(created.has_value());
        auto device = std::move(*created);

        std::array bindings{
            rachis::ShaderBindingRequirement{
                .set = 0, .binding = 13, .type = rachis::ShaderResourceType::uniformBuffer},
            rachis::ShaderBindingRequirement{
                .set = 0, .binding = 40, .type = rachis::ShaderResourceType::storageBuffer},
        };
        rachis::ShaderModuleDesc desc{
            .stage = rachis::ShaderStage::compute,
            .bytecode = spirvBytes(spirv::compute),
            .shaderInterface = {.bindings = bindings, .workgroupSize = rachis::ShaderWorkgroupSize{64, 1, 1}},
            .codeFormat = rachis::ShaderCodeFormat::spirv,
        };
        auto matching = device.createShaderModule(desc);
        if (!matching)
        {
            FAIL(matching.error().message);
        }
        CHECK(device.destroyShaderModule(*matching).has_value());

        bindings[1].binding = 12;
        auto mismatched = device.createShaderModule(desc);
        REQUIRE_FALSE(mismatched.has_value());
        CHECK(mismatched.error().code == rachis::ErrorCode::invalidArgument);

        desc.reflectInterface = true;
        auto both = device.createShaderModule(desc);
        REQUIRE_FALSE(both.has_value());
        CHECK(both.error().code == rachis::ErrorCode::invalidArgument);

        const std::array badPush{rachis::ShaderPushConstantRequirement{.offset = 0, .size = 256}};
        auto badPushDesc = desc;
        badPushDesc.reflectInterface = false;
        badPushDesc.shaderInterface.bindings = bindings;
        badPushDesc.shaderInterface.pushConstants = badPush;
        auto rejectedPush = device.createShaderModule(badPushDesc);
        REQUIRE_FALSE(rejectedPush.has_value());
        CHECK(rejectedPush.error().code == rachis::ErrorCode::invalidArgument);

        auto source = device.createShaderModule({
            .stage = rachis::ShaderStage::compute,
            .bytecode = std::as_bytes(std::span{std::string_view{"kernel void main0() {}"}}),
            .entryPoint = "main0",
            .shaderInterface = {.workgroupSize = rachis::ShaderWorkgroupSize{1, 1, 1}},
            .codeFormat = rachis::ShaderCodeFormat::metalSource,
        });
        if (spec.desc.backend == rachis::Backend::metal)
        {
            CHECK(source.has_value());
            if (source)
            {
                CHECK(device.destroyShaderModule(*source).has_value());
            }
        }
        else
        {
            REQUIRE_FALSE(source.has_value());
            CHECK(source.error().code == rachis::ErrorCode::unsupported);
        }
    }
}

#if defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL
TEST_CASE("Metal Shading Language modules dispatch with caller-declared slots and function constants",
          "[size:large][rhi][metal][runtime-shader]")
{
    auto created = rachis::createDevice(rachis::DeviceDesc{
        .backend = rachis::Backend::metal,
        .validation = rachis::ValidationLevel::standard,
        .requireValidation = false,
        .enableDred = false,
    });
    REQUIRE(created.has_value());
    auto device = std::move(*created);

    constexpr std::string_view source = R"(
#include <metal_stdlib>
using namespace metal;

constant uint multiplierValue [[function_constant(7)]];
constant uint multiplier = is_function_constant_defined(multiplierValue) ? multiplierValue : 2;

struct Params
{
    uint addend;
};

kernel void fill(constant Params& params [[buffer(2)]],
                 device uint* values [[buffer(5)]],
                 uint index [[thread_position_in_grid]])
{
    values[index] = index * multiplier + params.addend;
}
)";
    const std::array bindings{
        rachis::ShaderBindingRequirement{.set = 0, .binding = 13, .type = rachis::ShaderResourceType::uniformBuffer},
        rachis::ShaderBindingRequirement{.set = 0, .binding = 40, .type = rachis::ShaderResourceType::storageBuffer},
    };
    const std::array slots{
        rachis::MetalSourceBinding{.set = 0, .binding = 13, .index = 2},
        rachis::MetalSourceBinding{.set = 0, .binding = 40, .index = 5},
    };
    const std::array defaults{rachis::SpecializationConstant::makeUnsignedInt32(multiplierId, 5)};
    auto module = device.createShaderModule({
        .stage = rachis::ShaderStage::compute,
        .bytecode = std::as_bytes(std::span{source}),
        .entryPoint = "fill",
        .label = "Runtime MSL",
        .shaderInterface = {.bindings = bindings, .workgroupSize = rachis::ShaderWorkgroupSize{64, 1, 1}},
        .specializationConstants = defaults,
        .codeFormat = rachis::ShaderCodeFormat::metalSource,
        .metalSource = {.bindings = slots},
    });
    if (!module)
    {
        FAIL(module.error().message);
    }
    checkRuntimeCompute(device, *module);

    const std::array overlapping{
        rachis::MetalSourceBinding{.set = 0, .binding = 13, .index = 5},
        rachis::MetalSourceBinding{.set = 0, .binding = 40, .index = 5},
    };
    auto collided = device.createShaderModule({
        .stage = rachis::ShaderStage::compute,
        .bytecode = std::as_bytes(std::span{source}),
        .entryPoint = "fill",
        .shaderInterface = {.bindings = bindings, .workgroupSize = rachis::ShaderWorkgroupSize{64, 1, 1}},
        .codeFormat = rachis::ShaderCodeFormat::metalSource,
        .metalSource = {.bindings = overlapping},
    });
    REQUIRE_FALSE(collided.has_value());
    CHECK(collided.error().code == rachis::ErrorCode::invalidArgument);

    auto broken = device.createShaderModule({
        .stage = rachis::ShaderStage::compute,
        .bytecode = std::as_bytes(std::span{std::string_view{"kernel void fill( {"}}),
        .entryPoint = "fill",
        .shaderInterface = {.workgroupSize = rachis::ShaderWorkgroupSize{64, 1, 1}},
        .codeFormat = rachis::ShaderCodeFormat::metalSource,
    });
    REQUIRE_FALSE(broken.has_value());
    CHECK(broken.error().code == rachis::ErrorCode::invalidArgument);

    auto wrongStage = device.createShaderModule({
        .stage = rachis::ShaderStage::compute,
        .bytecode = std::as_bytes(std::span{std::string_view{
            "#include <metal_stdlib>\nusing namespace metal;\nfragment float4 wrongFn() { return float4(1.0); }"}}),
        .entryPoint = "wrongFn",
        .shaderInterface = {.workgroupSize = rachis::ShaderWorkgroupSize{1, 1, 1}},
        .codeFormat = rachis::ShaderCodeFormat::metalSource,
    });
    REQUIRE_FALSE(wrongStage.has_value());
    CHECK(wrongStage.error().code == rachis::ErrorCode::invalidArgument);

    const std::array wrappedPush{rachis::ShaderPushConstantRequirement{.offset = 0xFFFFFFFCU, .size = 8}};
    auto wrappedPushModule = device.createShaderModule({
        .stage = rachis::ShaderStage::compute,
        .bytecode = std::as_bytes(std::span{source}),
        .entryPoint = "fill",
        .shaderInterface =
            {
                .bindings = bindings,
                .pushConstants = wrappedPush,
                .workgroupSize = rachis::ShaderWorkgroupSize{64, 1, 1},
            },
        .codeFormat = rachis::ShaderCodeFormat::metalSource,
        .metalSource = {.bindings = slots, .pushConstantBufferIndex = 0},
    });
    REQUIRE_FALSE(wrappedPushModule.has_value());
    CHECK(wrappedPushModule.error().code == rachis::ErrorCode::invalidArgument);

    const std::array wrongMslDefault{rachis::SpecializationConstant::makeFloat32(multiplierId, 5.0F)};
    auto wrongMslDefaultModule = device.createShaderModule({
        .stage = rachis::ShaderStage::compute,
        .bytecode = std::as_bytes(std::span{source}),
        .entryPoint = "fill",
        .shaderInterface = {.bindings = bindings, .workgroupSize = rachis::ShaderWorkgroupSize{64, 1, 1}},
        .specializationConstants = wrongMslDefault,
        .codeFormat = rachis::ShaderCodeFormat::metalSource,
        .metalSource = {.bindings = slots},
    });
    REQUIRE_FALSE(wrongMslDefaultModule.has_value());
    CHECK(wrongMslDefaultModule.error().code == rachis::ErrorCode::invalidArgument);

    CHECK(device.destroyShaderModule(*module).has_value());
}
#endif

#if RACHIS_ENABLE_VULKAN
TEST_CASE("Vulkan SPIR-V reads a color attachment in the current rendering scope", RACHIS_RUNTIME_SHADER_TAGS)
{
    using namespace rachis;
    auto created = createDevice(rachis::test::vulkanDeviceDesc());
    if (rachis::test::skipWithoutCreatedDevice(created))
        return;
    auto& device = *created;
    auto capabilities = device.capabilities();
    REQUIRE(capabilities);
    if (!capabilities->colorInputAttachments)
        SKIP("Vulkan dynamic rendering local read is unavailable");
    auto vertex =
        device.createShaderModule(spirvModule(ShaderStage::vertex, spirvBytes(spirv::subpassVertex), "Input VS"));
    auto pixel = device.createShaderModule(
        spirvModule(ShaderStage::pixel, spirvBytes(spirv::storedInputPixel), "Local input PS"));
    REQUIRE(vertex);
    REQUIRE(pixel);
    const auto layout = createDerivedLayout(device, std::array{*vertex, *pixel});
    const auto target = createColorTarget(device, TextureUsage::inputAttachment);
    const std::array half{0.5F, 0.5F, 0.5F, 1.F};
    const auto tint = createUploadBuffer(device, std::as_bytes(std::span{half}), "Local input tint");
    const std::array writes{BindingWrite{.binding = 4, .resource = target.view},
                            BindingWrite{.binding = 13, .resource = BufferBinding{.buffer = tint}}};
    const auto set = createSet(device, layout, 0, writes);
    const std::array colors{ColorTargetState{.format = Format::rgba8Unorm}};
    auto pipeline = device.createGraphicsPipeline({.layout = layout.pipelineLayout,
                                                   .vertexShader = *vertex,
                                                   .pixelShader = *pixel,
                                                   .cullMode = CullMode::none,
                                                   .colorTargets = colors});
    REQUIRE(pipeline);
    const auto first = drawAndReadPixel(device, *pipeline, set.set, {}, target, targetSize / 4, {}, {1, 0, 0, 1});
    const auto second = drawAndReadPixel(device, *pipeline, set.set, {}, target, 3 * targetSize / 4, {}, {1, 0, 0, 1});
    CHECK((near(first, {128, 0, 0, 255}) || near(second, {128, 0, 0, 255})));
    CHECK(device.diagnosticCounts().errors == 0);
}
#endif

#if RACHIS_ENABLE_METAL || RACHIS_ENABLE_D3D12
TEST_CASE("Runtime SPIR-V reads a stored subpass input at the fragment coordinate", RACHIS_RUNTIME_SHADER_TAGS)
{
    using namespace rachis;
    for (const auto& spec : runtimeBackends())
    {
        if (spec.desc.backend == Backend::vulkan)
            continue;
        CAPTURE(spec.name);
        const bool metal = spec.desc.backend == Backend::metal;
        auto created = createDevice(spec.desc);
        REQUIRE(created);
        auto& device = *created;
        auto vertexDesc = spirvModule(ShaderStage::vertex, spirvBytes(spirv::subpassVertex), "Upper half VS");
        auto vertex = device.createShaderModule(vertexDesc);
        auto pixel = device.createShaderModule(
            spirvModule(ShaderStage::pixel,
                        metal ? spirvBytes(spirv::subpassPixel) : spirvBytes(spirv::storedInputPixel),
                        "Input PS"));
        REQUIRE(vertex);
        if (!pixel)
            FAIL(pixel.error().message);
        const auto layout = createDerivedLayout(device, std::array{*vertex, *pixel});
        auto previous = device.createTexture({.width = targetSize,
                                              .height = targetSize,
                                              .format = Format::rgba8Unorm,
                                              .usage = TextureUsage::sampled | TextureUsage::renderTarget});
        REQUIRE(previous);
        auto input = device.createTextureView({.texture = *previous});
        auto output = device.createTextureView({.texture = *previous, .usage = TextureViewUsage::renderTarget});
        REQUIRE(input);
        REQUIRE(output);
        auto command = rachis::test::acquireCommandBuffer(device, QueueType::graphics);
        REQUIRE(command);
        REQUIRE(device.textureBarrier(*command,
                                      {.texture = *previous,
                                       .stagesAfter = PipelineStage::renderTarget,
                                       .accessAfter = Access::renderTarget,
                                       .layoutAfter = TextureLayout::renderTarget}));
        const std::array clear{
            ColorAttachment{.view = *output, .loadOperation = LoadOperation::clear, .clearValue = {0, 1, 0, 1}}};
        REQUIRE(device.beginRendering(*command, {.colorAttachments = clear}));
        REQUIRE(device.endRendering(*command));
        REQUIRE(device.textureBarrier(*command,
                                      {.texture = *previous,
                                       .stagesBefore = PipelineStage::renderTarget,
                                       .stagesAfter = PipelineStage::pixelShader,
                                       .accessBefore = Access::renderTarget,
                                       .accessAfter = Access::shaderResource,
                                       .layoutBefore = TextureLayout::renderTarget,
                                       .layoutAfter = TextureLayout::shaderResource}));
        auto point = device.submit(std::move(*command));
        REQUIRE(point);
        REQUIRE(device.wait(*point));
        const std::array white{1.F, 1.F, 1.F, 1.F};
        const auto tint = createUploadBuffer(device, std::as_bytes(std::span{white}), "Tint");
        auto sampler = device.createSampler({});
        REQUIRE(sampler);
        std::vector writes{BindingWrite{.binding = 4, .resource = *input},
                           BindingWrite{.binding = 13, .resource = BufferBinding{.buffer = tint}}};
        if (metal)
        {
            writes.push_back({.binding = 5, .resource = *input});
            writes.push_back({.binding = 0x80000005U, .resource = *sampler});
        }
        const auto set = createSet(device, layout, 0, writes);
        const std::array colors{ColorTargetState{.format = Format::rgba8Unorm}};
        auto pipeline = device.createGraphicsPipeline({.layout = layout.pipelineLayout,
                                                       .vertexShader = *vertex,
                                                       .pixelShader = *pixel,
                                                       .cullMode = CullMode::none,
                                                       .colorTargets = colors});
        if (!pipeline)
            FAIL(pipeline.error().message);
        const auto target = createColorTarget(device);
        CHECK(near(drawAndReadPixel(device, *pipeline, set.set, {}, target, targetSize / 4), {0, 255, 0, 255}));
        CHECK(device.diagnosticCounts().errors == 0);
        if (!metal)
            continue;
        auto fetchDesc = spirvModule(ShaderStage::pixel, spirvBytes(spirv::storedInputPixel), "Framebuffer fetch");
        fetchDesc.metalFramebufferFetch = true;
        auto fetch = device.createShaderModule(fetchDesc);
        if (!fetch)
            FAIL(fetch.error().message);
        const auto fetchLayout = createDerivedLayout(device, std::array{*vertex, *fetch});
        const std::array half{0.5F, 0.5F, 0.5F, 1.F};
        const auto halfTint = createUploadBuffer(device, std::as_bytes(std::span{half}), "Fetch tint");
        const std::array fetchWrites{BindingWrite{.binding = 13, .resource = BufferBinding{.buffer = halfTint}}};
        const auto fetchSet = createSet(device, fetchLayout, 0, fetchWrites);
        auto fetchPipeline = device.createGraphicsPipeline({.layout = fetchLayout.pipelineLayout,
                                                            .vertexShader = *vertex,
                                                            .pixelShader = *fetch,
                                                            .cullMode = CullMode::none,
                                                            .colorTargets = colors});
        if (!fetchPipeline)
            FAIL(fetchPipeline.error().message);
        CHECK(near(drawAndReadPixel(device, *fetchPipeline, fetchSet.set, {}, target, targetSize / 4, {}, {1, 0, 0, 1}),
                   {128, 0, 0, 255}));
        vertexDesc.flipMetalSpirvVertexY = true;
        auto flipped = device.createShaderModule(vertexDesc);
        REQUIRE(flipped);
        auto flippedPipeline = device.createGraphicsPipeline({.layout = layout.pipelineLayout,
                                                              .vertexShader = *flipped,
                                                              .pixelShader = *pixel,
                                                              .cullMode = CullMode::none,
                                                              .colorTargets = colors});
        REQUIRE(flippedPipeline);
        CHECK(near(drawAndReadPixel(device, *flippedPipeline, set.set, {}, target, targetSize / 4), {0, 0, 0, 0}));
        CHECK(near(drawAndReadPixel(device, *flippedPipeline, set.set, {}, target, 3 * targetSize / 4),
                   {0, 255, 0, 255}));
        CHECK(device.diagnosticCounts().errors == 0);
    }
}
#endif
