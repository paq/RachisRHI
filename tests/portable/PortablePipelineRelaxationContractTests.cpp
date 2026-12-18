#include "Rachis/Device.h"

#include "RelaxationConstantColorVertex.h"
#include "RelaxationPushAddPixel.h"
#include "RelaxationSampleCubeFaces.h"
#include "RelaxationUnreadInputVertex.h"
#include "RhiTestSupport.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL && !(defined(RACHIS_ENABLE_D3D12) && RACHIS_ENABLE_D3D12) &&   \
    !(defined(RACHIS_ENABLE_VULKAN) && RACHIS_ENABLE_VULKAN)
#define RACHIS_RELAXATION_CONTRACT_TAGS "[size:large][rhi][portable][pipeline]"
#else
#define RACHIS_RELAXATION_CONTRACT_TAGS "[size:medium][rhi][portable][pipeline]"
#endif

namespace
{

    namespace constantVertex = rachis_shaders::reflection::RelaxationConstantColorVertex;
    namespace unreadVertex = rachis_shaders::reflection::RelaxationUnreadInputVertex;
    namespace pushPixel = rachis_shaders::reflection::RelaxationPushAddPixel;
    namespace cubeSampler = rachis_shaders::reflection::RelaxationSampleCubeFaces;

    constexpr std::uint32_t targetSize = 8;

    struct PortableBackend final
    {
        std::string_view name;
        rachis::DeviceDesc desc;
        bool skipWhenUnavailable = false;
    };

    [[nodiscard]] std::vector<PortableBackend> portableBackends()
    {
        std::vector<PortableBackend> backends;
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

    [[nodiscard]] std::optional<rachis::Device> createDeviceOrSkip(const PortableBackend& backend)
    {
        auto created = rachis::createDevice(backend.desc);
        if (!created && backend.skipWhenUnavailable && rachis::test::skipWithoutCreatedDevice(created))
        {
            return std::nullopt;
        }
        INFO("createDevice: " << (created ? std::string{} : created.error().message));
        REQUIRE(created.has_value());
        return std::move(*created);
    }

    [[nodiscard]] rachis::TextureBarrier textureTransition(rachis::TextureHandle texture,
                                                           rachis::PipelineStage stagesBefore,
                                                           rachis::Access accessBefore,
                                                           rachis::TextureLayout layoutBefore,
                                                           rachis::PipelineStage stagesAfter,
                                                           rachis::Access accessAfter,
                                                           rachis::TextureLayout layoutAfter)
    {
        return rachis::TextureBarrier{
            .texture = texture,
            .stagesBefore = stagesBefore,
            .stagesAfter = stagesAfter,
            .accessBefore = accessBefore,
            .accessAfter = accessAfter,
            .layoutBefore = layoutBefore,
            .layoutAfter = layoutAfter,
        };
    }

    void checkNoDiagnosticErrors(const rachis::Device& device)
    {
        const auto counts = device.diagnosticCounts();
        CHECK(counts.errors == 0);
        CHECK(counts.corruptions == 0);
    }

    // The pixel shader reads 16 push-constant bytes. The first range is also visible to the vertex stage, whose
    // shader reads no push constants, and the second range is visible only to that vertex stage.
    constexpr rachis::ShaderStage sharedPushStages = rachis::ShaderStage::vertex | rachis::ShaderStage::pixel;
    constexpr std::array unreadPushConstantRanges{
        rachis::PushConstantRange{sharedPushStages, 0, 16},
        rachis::PushConstantRange{rachis::ShaderStage::vertex, 16, 16},
    };

    // Slot 0 holds one float2 position per vertex; slot 1 has stride 0, so every vertex reads the same color.
    constexpr std::array positionAttributes{
        rachis::VertexAttribute{.format = rachis::VertexFormat::float32x2, .offset = 0, .shaderLocation = 0},
    };
    constexpr std::array constantColorAttributes{
        rachis::VertexAttribute{.format = rachis::VertexFormat::float32x4, .offset = 0, .shaderLocation = 1},
    };
    // Slot 1 also feeds locations 2 and 3, which constantColorVertex never reads.
    constexpr std::array constantColorAndExtraAttributes{
        rachis::VertexAttribute{.format = rachis::VertexFormat::float32x4, .offset = 0, .shaderLocation = 1},
        rachis::VertexAttribute{.format = rachis::VertexFormat::float32x4, .offset = 16, .shaderLocation = 2},
        rachis::VertexAttribute{.format = rachis::VertexFormat::float32x2, .offset = 32, .shaderLocation = 3},
    };

    [[nodiscard]] std::array<rachis::VertexBufferLayout, 2> vertexLayouts(
        std::span<const rachis::VertexAttribute> colorAttributes, std::uint32_t colorStride)
    {
        return {
            rachis::VertexBufferLayout{.stride = 2 * sizeof(float), .attributes = positionAttributes},
            rachis::VertexBufferLayout{.stride = colorStride, .attributes = colorAttributes},
        };
    }

    constexpr std::array<float, 12> fullscreenPositions{
        -1.0F,
        -1.0F,
        -1.0F,
        1.0F,
        1.0F,
        1.0F,
        -1.0F,
        -1.0F,
        1.0F,
        1.0F,
        1.0F,
        -1.0F,
    };
    // Location 1 color, then the unread location 2 and 3 values.
    constexpr std::array<float, 10> constantVertexData{
        0.25F,
        0.5F,
        0.0F,
        1.0F,
        9.0F,
        9.0F,
        9.0F,
        9.0F,
        9.0F,
        9.0F,
    };
    constexpr std::array<float, 4> pixelAddend{0.25F, 0.25F, 0.5F, 0.0F};
    constexpr std::array<float, 4> unreadVertexPush{7.0F, 7.0F, 7.0F, 7.0F};
    constexpr std::array<std::uint8_t, 4> expectedPixel{128, 191, 128, 255};

    [[nodiscard]] rachis::ShaderModuleDesc unreadVertexModuleDesc(rachis::Backend api)
    {
        // Declare the unread input even when the compiler omits it from the entry point.
        static constexpr std::array locations{0U, 1U, 2U};
        auto desc = unreadVertex::moduleDesc(api, "Unread input vertex");
        desc.shaderInterface.vertexInputLocations = locations;
        return desc;
    }

    struct GraphicsFixture final
    {
        rachis::Device& device;
        rachis::Backend api;
        rachis::ShaderModuleHandle vertex{};
        rachis::ShaderModuleHandle unreadInput{};
        rachis::ShaderModuleHandle pixel{};
        rachis::PipelineLayoutHandle layout{};

        GraphicsFixture(rachis::Device& owner, rachis::Backend backend) : device(owner), api(backend)
        {
            auto vertexModule = device.createShaderModule(constantVertex::moduleDesc(api, "Constant color vertex"));
            INFO("vertex module: " << (vertexModule ? std::string{} : vertexModule.error().message));
            REQUIRE(vertexModule.has_value());
            vertex = *vertexModule;
            auto unreadModule = device.createShaderModule(unreadVertexModuleDesc(api));
            INFO("unread-input module: " << (unreadModule ? std::string{} : unreadModule.error().message));
            REQUIRE(unreadModule.has_value());
            unreadInput = *unreadModule;
            auto pixelModule = device.createShaderModule(pushPixel::moduleDesc(api, "Push add pixel"));
            INFO("pixel module: " << (pixelModule ? std::string{} : pixelModule.error().message));
            REQUIRE(pixelModule.has_value());
            pixel = *pixelModule;
            auto created = device.createPipelineLayout({.pushConstantRanges = unreadPushConstantRanges});
            REQUIRE(created.has_value());
            layout = *created;
        }

        GraphicsFixture(const GraphicsFixture&) = delete;
        GraphicsFixture& operator=(const GraphicsFixture&) = delete;
        GraphicsFixture(GraphicsFixture&&) = delete;
        GraphicsFixture& operator=(GraphicsFixture&&) = delete;

        ~GraphicsFixture()
        {
            CHECK(device.destroyPipelineLayout(layout).has_value());
            CHECK(device.destroyShaderModule(pixel).has_value());
            CHECK(device.destroyShaderModule(unreadInput).has_value());
            CHECK(device.destroyShaderModule(vertex).has_value());
        }

        [[nodiscard]] rachis::Result<rachis::PipelineHandle> createPipeline(
            rachis::PipelineLayoutHandle pipelineLayout,
            rachis::ShaderModuleHandle vertexShader,
            std::span<const rachis::VertexBufferLayout> buffers) const
        {
            static constexpr std::array colorTargets{rachis::ColorTargetState{.format = rachis::Format::rgba8Unorm}};
            return device.createGraphicsPipeline({
                .layout = pipelineLayout,
                .vertexShader = vertexShader,
                .pixelShader = pixel,
                .vertexBuffers = buffers,
                .cullMode = rachis::CullMode::none,
                .colorTargets = colorTargets,
                .label = "Relaxed graphics pipeline",
            });
        }
    };

    // Draws two triangles that cover the target and returns its RGBA8 texels.
    [[nodiscard]] std::vector<std::uint8_t> drawAndRead(rachis::Device& device,
                                                        rachis::PipelineHandle pipeline,
                                                        std::optional<rachis::BindingSetHandle> set = {})
    {
        auto positions = device.createBuffer({
            .size = sizeof(fullscreenPositions),
            .usage = rachis::BufferUsage::vertex,
            .memoryType = rachis::MemoryType::upload,
            .label = "Relaxation positions",
        });
        auto constants = device.createBuffer({
            .size = sizeof(constantVertexData),
            .usage = rachis::BufferUsage::vertex,
            .memoryType = rachis::MemoryType::upload,
            .label = "Relaxation constant attributes",
        });
        REQUIRE(positions.has_value());
        REQUIRE(constants.has_value());
        REQUIRE(device.writeBuffer(*positions, 0, std::as_bytes(std::span(fullscreenPositions))).has_value());
        REQUIRE(device.writeBuffer(*constants, 0, std::as_bytes(std::span(constantVertexData))).has_value());

        auto target = device.createTexture({
            .width = targetSize,
            .height = targetSize,
            .format = rachis::Format::rgba8Unorm,
            .usage = rachis::TextureUsage::renderTarget | rachis::TextureUsage::copySource,
            .label = "Relaxation target",
        });
        REQUIRE(target.has_value());
        auto targetView =
            device.createTextureView({.texture = *target, .usage = rachis::TextureViewUsage::renderTarget});
        REQUIRE(targetView.has_value());
        const rachis::Extent3D extent{targetSize, targetSize, 1};
        auto transfer = device.queryTextureTransferLayout(*target, {.extent = extent});
        REQUIRE(transfer.has_value());
        auto readback = device.createBuffer({
            .size = transfer->requiredBufferSize,
            .usage = rachis::BufferUsage::copyDestination,
            .memoryType = rachis::MemoryType::readback,
        });
        REQUIRE(readback.has_value());

        auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
        REQUIRE(command.has_value());
        REQUIRE(device
                    .textureBarrier(*command,
                                    textureTransition(*target,
                                                      rachis::PipelineStage::all,
                                                      rachis::Access::none,
                                                      rachis::TextureLayout::undefined,
                                                      rachis::PipelineStage::renderTarget,
                                                      rachis::Access::renderTarget,
                                                      rachis::TextureLayout::renderTarget))
                    .has_value());
        const std::array colorAttachments{
            rachis::ColorAttachment{
                .view = *targetView,
                .loadOperation = rachis::LoadOperation::clear,
                .storeOperation = rachis::StoreOperation::store,
            },
        };
        REQUIRE(device.beginRendering(*command, {.colorAttachments = colorAttachments}).has_value());
        REQUIRE(device
                    .setViewport(*command,
                                 {.width = static_cast<float>(targetSize), .height = static_cast<float>(targetSize)})
                    .has_value());
        REQUIRE(device.setScissor(*command, {.width = targetSize, .height = targetSize}).has_value());
        const std::array bindings{
            rachis::VertexBufferBinding{.buffer = *positions},
            rachis::VertexBufferBinding{.buffer = *constants},
            rachis::VertexBufferBinding{.buffer = *constants},
        };
        REQUIRE(device.bindVertexBuffers(*command, 0, bindings).has_value());
        REQUIRE(device.bindGraphicsPipeline(*command, pipeline).has_value());
        if (set)
        {
            REQUIRE(device.bindGraphicsBindingSet(*command, 0, *set));
        }
        REQUIRE(device.setGraphicsPushConstants(*command, sharedPushStages, 0, std::as_bytes(std::span(pixelAddend)))
                    .has_value());
        REQUIRE(device
                    .setGraphicsPushConstants(
                        *command, rachis::ShaderStage::vertex, 16, std::as_bytes(std::span(unreadVertexPush)))
                    .has_value());
        REQUIRE(device.draw(*command, 6).has_value());
        REQUIRE(device.endRendering(*command).has_value());
        REQUIRE(device
                    .textureBarrier(*command,
                                    textureTransition(*target,
                                                      rachis::PipelineStage::renderTarget,
                                                      rachis::Access::renderTarget,
                                                      rachis::TextureLayout::renderTarget,
                                                      rachis::PipelineStage::copy,
                                                      rachis::Access::copySource,
                                                      rachis::TextureLayout::copySource))
                    .has_value());
        REQUIRE(device
                    .copyTextureToBuffer(*command,
                                         {
                                             .buffer = *readback,
                                             .bytesPerRow = transfer->bytesPerRow,
                                             .rowsPerImage = transfer->rowsPerImage,
                                             .texture = *target,
                                             .extent = extent,
                                         })
                    .has_value());
        auto submitted = device.submit(std::move(*command));
        REQUIRE(submitted.has_value());
        REQUIRE(device.wait(*submitted).has_value());

        std::vector<std::byte> raw(static_cast<std::size_t>(transfer->requiredBufferSize));
        REQUIRE(device.readBuffer(*readback, 0, raw).has_value());
        std::vector<std::uint8_t> texels(static_cast<std::size_t>(targetSize) * targetSize * 4);
        for (std::uint32_t row = 0; row < targetSize; ++row)
        {
            std::memcpy(texels.data() + static_cast<std::size_t>(row) * targetSize * 4,
                        raw.data() + static_cast<std::size_t>(row) * transfer->bytesPerRow,
                        static_cast<std::size_t>(targetSize) * 4);
        }

        REQUIRE(device.destroyBuffer(*readback).has_value());
        REQUIRE(device.destroyTextureView(*targetView).has_value());
        REQUIRE(device.destroyTexture(*target).has_value());
        REQUIRE(device.destroyBuffer(*constants).has_value());
        REQUIRE(device.destroyBuffer(*positions).has_value());
        return texels;
    }

    void checkEveryTexel(std::span<const std::uint8_t> texels)
    {
        std::uint32_t mismatches = 0;
        for (std::size_t texel = 0; texel < texels.size() / 4; ++texel)
        {
            for (std::size_t channel = 0; channel < 4; ++channel)
            {
                const int actual = texels[texel * 4 + channel];
                const int expected = expectedPixel[channel];
                if (std::abs(actual - expected) > 1)
                {
                    UNSCOPED_INFO("texel " << texel << " channel " << channel << ": " << actual << " != " << expected);
                    ++mismatches;
                }
            }
        }
        CHECK(mismatches == 0U);
    }

} // namespace

TEST_CASE("Portable pipelines accept push-constant ranges a stage's shader does not read",
          RACHIS_RELAXATION_CONTRACT_TAGS)
{
    for (const auto& backend : portableBackends())
    {
        CAPTURE(backend.name);
        auto maybeDevice = createDeviceOrSkip(backend);
        if (!maybeDevice)
        {
            continue;
        }
        auto& device = *maybeDevice;
        {
            GraphicsFixture fixture(device, backend.desc.backend);
            const auto buffers = vertexLayouts(constantColorAttributes, 0);

            // The layout covers more bytes and more stages than the shaders read.
            auto pipeline = fixture.createPipeline(fixture.layout, fixture.vertex, buffers);
            INFO("createGraphicsPipeline: " << (pipeline ? std::string{} : pipeline.error().message));
            REQUIRE(pipeline.has_value());
            checkEveryTexel(drawAndRead(device, *pipeline));
            REQUIRE(device.destroyPipeline(*pipeline).has_value());

            // A range wider than the pixel shader reads, visible to every graphics stage.
            const std::array wider{rachis::PushConstantRange{rachis::ShaderStage::allGraphics, 0, 64}};
            auto widerLayout = device.createPipelineLayout({.pushConstantRanges = wider});
            REQUIRE(widerLayout.has_value());
            auto widerPipeline = fixture.createPipeline(*widerLayout, fixture.vertex, buffers);
            INFO("wider layout: " << (widerPipeline ? std::string{} : widerPipeline.error().message));
            REQUIRE(widerPipeline.has_value());
            REQUIRE(device.destroyPipeline(*widerPipeline).has_value());
            REQUIRE(device.destroyPipelineLayout(*widerLayout).has_value());

            // Bytes the pixel shader reads must still be visible to the pixel stage.
            const std::array vertexOnly{rachis::PushConstantRange{rachis::ShaderStage::vertex, 0, 16}};
            const std::array narrower{rachis::PushConstantRange{sharedPushStages, 0, 8}};
            for (const auto ranges : {std::span<const rachis::PushConstantRange>(vertexOnly),
                                      std::span<const rachis::PushConstantRange>(narrower)})
            {
                auto uncovered = device.createPipelineLayout({.pushConstantRanges = ranges});
                REQUIRE(uncovered.has_value());
                auto rejected = fixture.createPipeline(*uncovered, fixture.vertex, buffers);
                REQUIRE_FALSE(rejected.has_value());
                CHECK(rejected.error().code == rachis::ErrorCode::validationError);
                REQUIRE(device.destroyPipelineLayout(*uncovered).has_value());
            }
        }
        checkNoDiagnosticErrors(device);
    }
}

TEST_CASE("Portable pipelines ignore vertex attributes the vertex shader does not read",
          RACHIS_RELAXATION_CONTRACT_TAGS)
{
    for (const auto& backend : portableBackends())
    {
        CAPTURE(backend.name);
        auto maybeDevice = createDeviceOrSkip(backend);
        if (!maybeDevice)
        {
            continue;
        }
        auto& device = *maybeDevice;
        const auto api = backend.desc.backend;
        {
            GraphicsFixture fixture(device, api);

            // Locations 2 and 3 are extra; the draw must be unaffected by them.
            const auto extra = vertexLayouts(constantColorAndExtraAttributes, 0);
            auto pipeline = fixture.createPipeline(fixture.layout, fixture.vertex, extra);
            INFO("extra attributes: " << (pipeline ? std::string{} : pipeline.error().message));
            REQUIRE(pipeline.has_value());
            checkEveryTexel(drawAndRead(device, *pipeline));
            REQUIRE(device.destroyPipeline(*pipeline).has_value());

            if (api == rachis::Backend::metal)
            {
                const std::array entries{rachis::BindingLayoutEntry{.binding = 0,
                                                                    .type = rachis::BindingType::uniformBuffer,
                                                                    .visibility = rachis::ShaderStage::all,
                                                                    .count = 31}};
                auto bindings = device.createBindingLayout({.entries = entries});
                REQUIRE(bindings);
                const std::array sets{*bindings};
                auto layout = device.createPipelineLayout(
                    {.bindingLayouts = sets, .pushConstantRanges = unreadPushConstantRanges});
                REQUIRE(layout);
                auto unusedBuffers = fixture.createPipeline(*layout, fixture.vertex, extra);
                REQUIRE(unusedBuffers);
                auto uniform = device.createBuffer({.size = 256, .usage = rachis::BufferUsage::constant});
                REQUIRE(uniform);
                std::vector<rachis::BindingWrite> writes;
                for (std::uint32_t i = 0; i < entries[0].count; ++i)
                {
                    writes.push_back({.binding = 0,
                                      .arrayElement = i,
                                      .resource = rachis::BufferBinding{.buffer = *uniform, .size = 256}});
                }
                auto set = rachis::test::createBindingSet(device, {.layout = *bindings, .writes = writes});
                REQUIRE(set);
                checkEveryTexel(drawAndRead(device, *unusedBuffers, *set));
                REQUIRE(device.destroyBindingSet(*set));
                REQUIRE(device.destroyBuffer(*uniform));
                REQUIRE(device.destroyPipeline(*unusedBuffers));
                REQUIRE(device.destroyPipelineLayout(*layout));
                REQUIRE(device.destroyBindingLayout(*bindings));
            }

            // A layout that omits a location the shader reads is still rejected.
            const std::array<rachis::VertexBufferLayout, 1> positionOnly{
                rachis::VertexBufferLayout{.stride = 2 * sizeof(float), .attributes = positionAttributes},
            };
            auto missing = fixture.createPipeline(fixture.layout, fixture.vertex, positionOnly);
            REQUIRE_FALSE(missing.has_value());
            CHECK(missing.error().code == rachis::ErrorCode::validationError);

            // unreadInputVertex declares location 2 but never reads it, and the compiler may remove it. Pipelines
            // check layouts against the declared locations, so the layout must still provide location 2.
            const auto withoutUnread = vertexLayouts(constantColorAttributes, 0);
            auto unreadPipeline = fixture.createPipeline(fixture.layout, fixture.unreadInput, withoutUnread);
            REQUIRE_FALSE(unreadPipeline.has_value());
            CHECK(unreadPipeline.error().code == rachis::ErrorCode::validationError);
            auto fedPipeline = fixture.createPipeline(fixture.layout, fixture.unreadInput, extra);
            INFO("unread input fed: " << (fedPipeline ? std::string{} : fedPipeline.error().message));
            REQUIRE(fedPipeline.has_value());
            checkEveryTexel(drawAndRead(device, *fedPipeline));
            REQUIRE(device.destroyPipeline(*fedPipeline).has_value());
        }
        checkNoDiagnosticErrors(device);
    }
}

TEST_CASE("Portable shader modules reject vertex input locations that omit an input the shader reads",
          RACHIS_RELAXATION_CONTRACT_TAGS)
{
    for (const auto& backend : portableBackends())
    {
        CAPTURE(backend.name);
        auto maybeDevice = createDeviceOrSkip(backend);
        if (!maybeDevice)
        {
            continue;
        }
        auto& device = *maybeDevice;
        const auto api = backend.desc.backend;
        // constantColorVertex reads locations 0 and 1.
        const std::array positionOnly{0U};
        const std::array colorOnly{1U};
        for (const auto locations : {std::span<const std::uint32_t>(positionOnly),
                                     std::span<const std::uint32_t>(colorOnly),
                                     std::span<const std::uint32_t>{}})
        {
            CAPTURE(locations.size());
            auto desc = constantVertex::moduleDesc(api, "Under-declared vertex");
            desc.shaderInterface.vertexInputLocations = locations;
            auto rejected = device.createShaderModule(desc);
            REQUIRE_FALSE(rejected.has_value());
            CHECK(rejected.error().code == rachis::ErrorCode::invalidArgument);
        }

        auto accepted = device.createShaderModule(unreadVertexModuleDesc(api));
        INFO("unread-input module: " << (accepted ? std::string{} : accepted.error().message));
        REQUIRE(accepted.has_value());
        REQUIRE(device.destroyShaderModule(*accepted).has_value());
        checkNoDiagnosticErrors(device);
    }
}

TEST_CASE("Portable zero-stride vertex buffers feed one value to every vertex", RACHIS_RELAXATION_CONTRACT_TAGS)
{
    for (const auto& backend : portableBackends())
    {
        CAPTURE(backend.name);
        auto maybeDevice = createDeviceOrSkip(backend);
        if (!maybeDevice)
        {
            continue;
        }
        auto& device = *maybeDevice;
        {
            GraphicsFixture fixture(device, backend.desc.backend);
            for (const auto stepMode : {rachis::VertexStepMode::vertex, rachis::VertexStepMode::instance})
            {
                CAPTURE(static_cast<int>(stepMode));
                auto buffers = vertexLayouts(constantColorAttributes, 0);
                buffers[1].stepMode = stepMode;
                auto pipeline = fixture.createPipeline(fixture.layout, fixture.vertex, buffers);
                INFO("createGraphicsPipeline: " << (pipeline ? std::string{} : pipeline.error().message));
                REQUIRE(pipeline.has_value());
                checkEveryTexel(drawAndRead(device, *pipeline));
                REQUIRE(device.destroyPipeline(*pipeline).has_value());
            }

            // A non-zero stride still has to hold each attribute.
            const auto tooNarrow = vertexLayouts(constantColorAttributes, 8);
            auto rejected = fixture.createPipeline(fixture.layout, fixture.vertex, tooNarrow);
            REQUIRE_FALSE(rejected.has_value());
            CHECK(rejected.error().code == rachis::ErrorCode::invalidArgument);
        }
        checkNoDiagnosticErrors(device);
    }
}

TEST_CASE("Portable cube and cube-array views of 2D array textures sample each face", RACHIS_RELAXATION_CONTRACT_TAGS)
{
    constexpr std::uint32_t faceSize = 4;
    constexpr std::uint32_t layerCount = 12;
    constexpr std::uint32_t sampleCount = 13;
    constexpr std::uint64_t outputBytes = sampleCount * 4 * sizeof(float);
    // Layer L is filled with (L * 20, 255 - L * 20, L, 255).
    const auto layerColor = [](std::uint32_t layer) {
        return std::array<std::uint8_t, 4>{static_cast<std::uint8_t>(layer * 20U),
                                           static_cast<std::uint8_t>(255U - layer * 20U),
                                           static_cast<std::uint8_t>(layer),
                                           255};
    };

    for (const auto& backend : portableBackends())
    {
        CAPTURE(backend.name);
        auto maybeDevice = createDeviceOrSkip(backend);
        if (!maybeDevice)
        {
            continue;
        }
        auto& device = *maybeDevice;
        const auto api = backend.desc.backend;

        rachis::TextureDesc arrayDesc{.width = faceSize,
                                      .height = faceSize,
                                      .depthOrArrayLayers = 6,
                                      .format = rachis::Format::rgba8Unorm,
                                      .usage = rachis::TextureUsage::sampled,
                                      .cubeCompatible = false};
        auto array = device.createTexture(arrayDesc);
        REQUIRE(array);
        auto forbiddenCube =
            device.createTextureView({.texture = *array, .dimension = rachis::TextureViewDimension::cube});
        REQUIRE_FALSE(forbiddenCube);
        CHECK(forbiddenCube.error().code == rachis::ErrorCode::invalidArgument);
        REQUIRE(device.destroyTexture(*array));
        arrayDesc.cubeCompatible = true;
        arrayDesc.height = 2;
        auto invalidCube = device.createTexture(arrayDesc);
        REQUIRE_FALSE(invalidCube);
        CHECK(invalidCube.error().code == rachis::ErrorCode::invalidArgument);
        auto texture = device.createTexture({
            .width = faceSize,
            .height = faceSize,
            .depthOrArrayLayers = layerCount,
            .format = rachis::Format::rgba8Unorm,
            .usage = rachis::TextureUsage::sampled | rachis::TextureUsage::copyDestination,
            .label = "Cube faces",
            .cubeCompatible = true,
        });
        INFO("createTexture: " << (texture ? std::string{} : texture.error().message));
        REQUIRE(texture.has_value());
        auto cubeView = device.createTextureView({
            .texture = *texture,
            .usage = rachis::TextureViewUsage::sampled,
            .dimension = rachis::TextureViewDimension::cube,
            .firstArrayLayer = 6,
            .arrayLayerCount = 6,
            .label = "Cube view",
        });
        INFO("cube view: " << (cubeView ? std::string{} : cubeView.error().message));
        REQUIRE(cubeView.has_value());
        auto cubeArrayView = device.createTextureView({
            .texture = *texture,
            .usage = rachis::TextureViewUsage::sampled,
            .dimension = rachis::TextureViewDimension::cubeArray,
            .arrayLayerCount = layerCount,
            .label = "Cube array view",
        });
        INFO("cube-array view: " << (cubeArrayView ? std::string{} : cubeArrayView.error().message));
        REQUIRE(cubeArrayView.has_value());
        auto face = device.createTextureView({
            .texture = *texture,
            .dimension = rachis::TextureViewDimension::texture2D,
            .firstArrayLayer = 9,
        });
        REQUIRE(face.has_value());

        auto depth = device.createTexture({
            .width = faceSize,
            .height = faceSize,
            .depthOrArrayLayers = 6,
            .format = rachis::Format::d32Float,
            .usage = rachis::TextureUsage::sampled | rachis::TextureUsage::depthStencil,
        });
        REQUIRE(depth.has_value());
        auto depthCube = device.createTextureView({
            .texture = *depth,
            .dimension = rachis::TextureViewDimension::cube,
            .aspect = rachis::TextureAspect::depth,
        });
        INFO("depth cube: " << (depthCube ? std::string{} : depthCube.error().message));
        REQUIRE(depthCube.has_value());
        REQUIRE(device.destroyTextureView(*depthCube).has_value());
        REQUIRE(device.destroyTexture(*depth).has_value());
        auto sampler = device.createSampler({});
        REQUIRE(sampler.has_value());

        const rachis::Extent3D extent{faceSize, faceSize, 1};
        auto transfer = device.queryTextureTransferLayout(*texture, {.extent = extent});
        REQUIRE(transfer.has_value());
        // Direct3D 12 places each copied subresource at a 512-byte aligned buffer offset.
        constexpr std::uint64_t placementAlignment = 512;
        const auto layerBytes =
            (transfer->requiredBufferSize + placementAlignment - 1) / placementAlignment * placementAlignment;
        std::vector<std::byte> source(static_cast<std::size_t>(layerBytes * layerCount));
        for (std::uint32_t layer = 0; layer < layerCount; ++layer)
        {
            const auto color = layerColor(layer);
            for (std::uint32_t row = 0; row < faceSize; ++row)
            {
                for (std::uint32_t column = 0; column < faceSize; ++column)
                {
                    std::memcpy(source.data() + layer * layerBytes + row * transfer->bytesPerRow + column * 4,
                                color.data(),
                                color.size());
                }
            }
        }
        auto upload = device.createBuffer({
            .size = source.size(),
            .usage = rachis::BufferUsage::copySource,
            .memoryType = rachis::MemoryType::upload,
        });
        REQUIRE(upload.has_value());
        REQUIRE(device.writeBuffer(*upload, 0, source).has_value());

        auto module = device.createShaderModule(cubeSampler::moduleDesc(api, "Cube sampler"));
        INFO("createShaderModule: " << (module ? std::string{} : module.error().message));
        REQUIRE(module.has_value());
        const auto entries = cubeSampler::bindingLayout(api, 0);
        auto bindingLayout = device.createBindingLayout({.entries = entries});
        REQUIRE(bindingLayout.has_value());
        const std::array bindingLayouts{*bindingLayout};
        auto pipelineLayout = device.createPipelineLayout({.bindingLayouts = bindingLayouts});
        REQUIRE(pipelineLayout.has_value());
        auto pipeline = device.createComputePipeline({.layout = *pipelineLayout, .computeShader = *module});
        INFO("createComputePipeline: " << (pipeline ? std::string{} : pipeline.error().message));
        REQUIRE(pipeline.has_value());
        auto output = device.createBuffer({
            .size = outputBytes,
            .usage = rachis::BufferUsage::storage | rachis::BufferUsage::copySource,
        });
        auto readback = device.createBuffer({
            .size = outputBytes,
            .usage = rachis::BufferUsage::copyDestination,
            .memoryType = rachis::MemoryType::readback,
        });
        REQUIRE(output.has_value());
        REQUIRE(readback.has_value());

        // Texture entries follow shader register order.
        std::vector<rachis::BindingWrite> writes;
        const std::array views{*cubeView, *cubeArrayView, *face};
        std::size_t textureIndex = 0;
        for (const auto& entry : entries)
        {
            switch (entry.type)
            {
            case rachis::BindingType::sampledTexture:
                REQUIRE(textureIndex < views.size());
                writes.push_back({.binding = entry.binding, .resource = views[textureIndex++]});
                break;
            case rachis::BindingType::sampler:
                writes.push_back({.binding = entry.binding, .resource = *sampler});
                break;
            default:
                writes.push_back({
                    .binding = entry.binding,
                    .resource =
                        rachis::BufferBinding{
                            .buffer = *output,
                            .size = outputBytes,
                            .structureByteStride = 4 * sizeof(float),
                        },
                });
                break;
            }
        }
        std::ranges::sort(writes, {}, &rachis::BindingWrite::binding);
        auto set = rachis::test::createBindingSet(device, {.layout = *bindingLayout, .writes = writes});
        INFO("createBindingSet: " << (set ? std::string{} : set.error().message));
        REQUIRE(set.has_value());

        auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
        REQUIRE(command.has_value());
        REQUIRE(device
                    .textureBarrier(*command,
                                    textureTransition(*texture,
                                                      rachis::PipelineStage::all,
                                                      rachis::Access::none,
                                                      rachis::TextureLayout::undefined,
                                                      rachis::PipelineStage::copy,
                                                      rachis::Access::copyDestination,
                                                      rachis::TextureLayout::copyDestination))
                    .has_value());
        for (std::uint32_t layer = 0; layer < layerCount; ++layer)
        {
            REQUIRE(device
                        .copyBufferToTexture(*command,
                                             {
                                                 .buffer = *upload,
                                                 .bufferOffset = layer * layerBytes,
                                                 .bytesPerRow = transfer->bytesPerRow,
                                                 .rowsPerImage = transfer->rowsPerImage,
                                                 .texture = *texture,
                                                 .textureSubresource = {.arrayLayer = layer},
                                                 .extent = extent,
                                             })
                        .has_value());
        }
        REQUIRE(device
                    .textureBarrier(*command,
                                    textureTransition(*texture,
                                                      rachis::PipelineStage::copy,
                                                      rachis::Access::copyDestination,
                                                      rachis::TextureLayout::copyDestination,
                                                      rachis::PipelineStage::computeShader,
                                                      rachis::Access::shaderResource,
                                                      rachis::TextureLayout::shaderResource))
                    .has_value());
        REQUIRE(device
                    .bufferBarrier(*command,
                                   {
                                       .buffer = *output,
                                       .stagesBefore = rachis::PipelineStage::all,
                                       .stagesAfter = rachis::PipelineStage::computeShader,
                                       .accessBefore = rachis::Access::common,
                                       .accessAfter = rachis::Access::unorderedAccess,
                                   })
                    .has_value());
        REQUIRE(device.bindComputePipeline(*command, *pipeline).has_value());
        REQUIRE(device.bindComputeBindingSet(*command, 0, *set).has_value());
        REQUIRE(device.dispatch(*command, 1).has_value());
        REQUIRE(device
                    .bufferBarrier(*command,
                                   {
                                       .buffer = *output,
                                       .stagesBefore = rachis::PipelineStage::computeShader,
                                       .stagesAfter = rachis::PipelineStage::copy,
                                       .accessBefore = rachis::Access::unorderedAccess,
                                       .accessAfter = rachis::Access::copySource,
                                   })
                    .has_value());
        REQUIRE(device.copyBuffer(*command, {.source = *output, .destination = *readback, .size = outputBytes})
                    .has_value());
        auto submitted = device.submit(std::move(*command));
        REQUIRE(submitted.has_value());
        REQUIRE(device.wait(*submitted).has_value());

        std::array<float, sampleCount * 4> sampled{};
        std::vector<std::byte> bytes(outputBytes);
        REQUIRE(device.readBuffer(*readback, 0, bytes).has_value());
        std::memcpy(sampled.data(), bytes.data(), bytes.size());
        // Both views select faces +X through -Z of the second cube.
        std::uint32_t mismatches = 0;
        for (std::uint32_t sample = 0; sample < sampleCount; ++sample)
        {
            const auto color = layerColor(sample == 12 ? 9 : 6 + sample % 6);
            for (std::uint32_t channel = 0; channel < 4; ++channel)
            {
                const float expected = static_cast<float>(color[channel]) / 255.0F;
                const float actual = sampled[sample * 4 + channel];
                if (!(std::abs(actual - expected) <= 0.5F / 255.0F))
                {
                    UNSCOPED_INFO("sample " << sample << " channel " << channel << ": " << actual
                                            << " != " << expected);
                    ++mismatches;
                }
            }
        }
        CHECK(mismatches == 0U);

        REQUIRE(device.destroyBindingSet(*set).has_value());
        REQUIRE(device.destroyBuffer(*readback).has_value());
        REQUIRE(device.destroyBuffer(*output).has_value());
        REQUIRE(device.destroyPipeline(*pipeline).has_value());
        REQUIRE(device.destroyPipelineLayout(*pipelineLayout).has_value());
        REQUIRE(device.destroyBindingLayout(*bindingLayout).has_value());
        REQUIRE(device.destroyShaderModule(*module).has_value());
        REQUIRE(device.destroyBuffer(*upload).has_value());
        REQUIRE(device.destroySampler(*sampler).has_value());
        REQUIRE(device.destroyTextureView(*face).has_value());
        REQUIRE(device.destroyTextureView(*cubeArrayView).has_value());
        REQUIRE(device.destroyTextureView(*cubeView).has_value());
        REQUIRE(device.destroyTexture(*texture).has_value());
        checkNoDiagnosticErrors(device);
    }
}
