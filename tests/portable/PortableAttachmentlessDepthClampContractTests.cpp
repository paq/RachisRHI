#include "Rachis/Device.h"

#include "AttachmentlessCountFragmentPixel.h"
#include "AttachmentlessFullscreenVertex.h"
#include "DepthClampOnlyPixel.h"
#include "DepthClampOutsideRangeVertex.h"
#include "RhiTestSupport.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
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
#define RACHIS_ATTACHMENTLESS_CONTRACT_TAGS "[size:large][rhi][portable][graphics]"
#else
#define RACHIS_ATTACHMENTLESS_CONTRACT_TAGS "[size:medium][rhi][portable][graphics]"
#endif

namespace
{

    namespace fullscreenVertex = rachis_shaders::reflection::AttachmentlessFullscreenVertex;
    namespace countPixel = rachis_shaders::reflection::AttachmentlessCountFragmentPixel;
    namespace outsideRangeVertex = rachis_shaders::reflection::DepthClampOutsideRangeVertex;

    constexpr std::uint32_t areaWidth = 16;
    constexpr std::uint32_t areaHeight = 8;
    constexpr std::uint64_t counterBytes = 1024;
    constexpr std::array sampleCounts{1U, 2U, 4U, 8U};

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

    void checkNoDiagnosticErrors(const rachis::Device& device)
    {
        const auto counts = device.diagnosticCounts();
        CHECK(counts.errors == 0);
        CHECK(counts.corruptions == 0);
    }

    [[nodiscard]] rachis::TextureBarrier textureTransition(rachis::TextureHandle texture,
                                                           rachis::PipelineStage stagesBefore,
                                                           rachis::Access accessBefore,
                                                           rachis::TextureLayout layoutBefore,
                                                           rachis::PipelineStage stagesAfter,
                                                           rachis::Access accessAfter,
                                                           rachis::TextureLayout layoutAfter,
                                                           rachis::TextureAspect aspect = rachis::TextureAspect::color)
    {
        rachis::TextureBarrier barrier{
            .texture = texture,
            .stagesBefore = stagesBefore,
            .stagesAfter = stagesAfter,
            .accessBefore = accessBefore,
            .accessAfter = accessAfter,
            .layoutBefore = layoutBefore,
            .layoutAfter = layoutAfter,
        };
        barrier.subresources.aspect = aspect;
        return barrier;
    }

    // Word y * areaWidth + x holds the coverage of pixel (x, y), and word invocationWord counts invocations.
    constexpr std::uint32_t invocationWord = 128;

    struct FragmentCounts final
    {
        std::vector<std::uint32_t> coverage;
        std::uint32_t invocations = 0;

        [[nodiscard]] std::uint32_t coveredPixels(std::uint32_t width, std::uint32_t height, std::uint32_t mask) const
        {
            std::uint32_t pixels = 0;
            for (std::uint32_t y = 0; y < areaHeight; ++y)
            {
                for (std::uint32_t x = 0; x < areaWidth; ++x)
                {
                    const bool inside = x < width && y < height;
                    const auto value = coverage[static_cast<std::size_t>(y) * areaWidth + x];
                    if (inside && value == mask)
                    {
                        ++pixels;
                    }
                    else if (value != 0 && !inside)
                    {
                        UNSCOPED_INFO("pixel (" << x << ", " << y << ") outside the area has coverage " << value);
                        return 0;
                    }
                    else if (inside)
                    {
                        UNSCOPED_INFO("pixel (" << x << ", " << y << ") has coverage " << value << ", not " << mask);
                    }
                }
            }
            return pixels;
        }
    };

    // Counts the covered samples and pixel shader invocations of one viewport-covering triangle drawn in an
    // attachmentless scope.
    struct FragmentCounter final
    {
        rachis::Device& device;
        rachis::Backend api;
        rachis::ShaderModuleHandle vertex{};
        rachis::ShaderModuleHandle pixel{};
        rachis::BindingLayoutHandle bindingLayout{};
        rachis::PipelineLayoutHandle pipelineLayout{};
        rachis::BufferHandle counter{};
        rachis::BufferHandle readback{};
        rachis::BindingSetHandle bindingSet{};

        FragmentCounter(rachis::Device& owner, rachis::Backend backend) : device(owner), api(backend)
        {
            auto vertexModule =
                device.createShaderModule(fullscreenVertex::moduleDesc(api, "Attachmentless fullscreen vertex"));
            INFO("vertex module: " << (vertexModule ? std::string{} : vertexModule.error().message));
            REQUIRE(vertexModule.has_value());
            vertex = *vertexModule;
            auto pixelModule = device.createShaderModule(countPixel::moduleDesc(api, "Attachmentless counting pixel"));
            INFO("pixel module: " << (pixelModule ? std::string{} : pixelModule.error().message));
            REQUIRE(pixelModule.has_value());
            pixel = *pixelModule;
            const auto entries = countPixel::bindingLayout(api, 0);
            REQUIRE(entries.size() == 1);
            auto layout = device.createBindingLayout({.entries = entries});
            REQUIRE(layout.has_value());
            bindingLayout = *layout;
            const std::array layouts{bindingLayout};
            auto createdPipelineLayout = device.createPipelineLayout({.bindingLayouts = layouts});
            REQUIRE(createdPipelineLayout.has_value());
            pipelineLayout = *createdPipelineLayout;
            auto counterBuffer = device.createBuffer({
                .size = counterBytes,
                .usage = rachis::BufferUsage::storage | rachis::BufferUsage::copySource |
                         rachis::BufferUsage::copyDestination,
                .label = "Attachmentless fragment counter",
            });
            REQUIRE(counterBuffer.has_value());
            counter = *counterBuffer;
            auto readbackBuffer = device.createBuffer({
                .size = counterBytes,
                .usage = rachis::BufferUsage::copyDestination,
                .memoryType = rachis::MemoryType::readback,
            });
            REQUIRE(readbackBuffer.has_value());
            readback = *readbackBuffer;
            const std::array writes{
                rachis::BindingWrite{
                    .binding = entries[0].binding,
                    .resource = rachis::BufferBinding{.buffer = counter, .size = counterBytes},
                },
            };
            auto set = rachis::test::createBindingSet(device, {.layout = bindingLayout, .writes = writes});
            INFO("createBindingSet: " << (set ? std::string{} : set.error().message));
            REQUIRE(set.has_value());
            bindingSet = *set;
        }

        FragmentCounter(const FragmentCounter&) = delete;
        FragmentCounter& operator=(const FragmentCounter&) = delete;
        FragmentCounter(FragmentCounter&&) = delete;
        FragmentCounter& operator=(FragmentCounter&&) = delete;

        ~FragmentCounter()
        {
            CHECK(device.destroyBindingSet(bindingSet).has_value());
            CHECK(device.destroyBuffer(readback).has_value());
            CHECK(device.destroyBuffer(counter).has_value());
            CHECK(device.destroyPipelineLayout(pipelineLayout).has_value());
            CHECK(device.destroyBindingLayout(bindingLayout).has_value());
            CHECK(device.destroyShaderModule(pixel).has_value());
            CHECK(device.destroyShaderModule(vertex).has_value());
        }

        [[nodiscard]] rachis::Result<rachis::PipelineHandle> createPipeline(std::uint32_t sampleCount) const
        {
            return device.createGraphicsPipeline({
                .layout = pipelineLayout,
                .vertexShader = vertex,
                .pixelShader = pixel,
                .cullMode = rachis::CullMode::none,
                .sampleCount = sampleCount,
                .label = "Attachmentless counting pipeline",
            });
        }

        // Clears the counter, draws once in an attachmentless scope, and reads the count back.
        [[nodiscard]] FragmentCounts countFragments(rachis::PipelineHandle pipeline,
                                                    const rachis::AttachmentlessRenderingDesc& area) const
        {
            auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
            REQUIRE(command.has_value());
            REQUIRE(device.fillBuffer(*command, counter, 0, rachis::wholeResource, 0).has_value());
            REQUIRE(device
                        .bufferBarrier(*command,
                                       {
                                           .buffer = counter,
                                           .stagesBefore = rachis::PipelineStage::computeShader,
                                           .stagesAfter = rachis::PipelineStage::pixelShader,
                                           .accessBefore = rachis::Access::unorderedAccess,
                                           .accessAfter = rachis::Access::unorderedAccess,
                                       })
                        .has_value());
            const auto begun = device.beginRendering(*command, {.attachmentless = area});
            INFO("beginRendering: " << (begun ? std::string{} : begun.error().message));
            REQUIRE(begun.has_value());
            REQUIRE(
                device
                    .setViewport(*command,
                                 {.width = static_cast<float>(area.width), .height = static_cast<float>(area.height)})
                    .has_value());
            REQUIRE(device.setScissor(*command, {.width = area.width, .height = area.height}).has_value());
            REQUIRE(device.bindGraphicsPipeline(*command, pipeline).has_value());
            REQUIRE(device.bindGraphicsBindingSet(*command, 0, bindingSet).has_value());
            REQUIRE(device.draw(*command, 3).has_value());
            REQUIRE(device.endRendering(*command).has_value());
            REQUIRE(device
                        .bufferBarrier(*command,
                                       {
                                           .buffer = counter,
                                           .stagesBefore = rachis::PipelineStage::pixelShader,
                                           .stagesAfter = rachis::PipelineStage::copy,
                                           .accessBefore = rachis::Access::unorderedAccess,
                                           .accessAfter = rachis::Access::copySource,
                                       })
                        .has_value());
            REQUIRE(device.copyBuffer(*command, {.source = counter, .destination = readback, .size = counterBytes})
                        .has_value());
            auto submitted = device.submit(std::move(*command));
            REQUIRE(submitted.has_value());
            REQUIRE(device.wait(*submitted).has_value());
            std::vector<std::uint32_t> words(invocationWord + 1);
            REQUIRE(device.readBuffer(readback, 0, std::as_writable_bytes(std::span(words))).has_value());
            const auto invocations = words.back();
            words.resize(static_cast<std::size_t>(areaWidth) * areaHeight);
            return {.coverage = std::move(words), .invocations = invocations};
        }
    };

    [[nodiscard]] rachis::Status beginAndEnd(rachis::Device& device, const rachis::RenderingDesc& desc)
    {
        auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
        REQUIRE(command.has_value());
        auto begun = device.beginRendering(*command, desc);
        if (begun)
        {
            REQUIRE(device.endRendering(*command).has_value());
        }
        return begun;
    }

    constexpr float clearDepth = 0.5F;

    // Draws the left half beyond the far plane and the right half before the near plane into a cleared D32 depth
    // target and returns the depth of each texel.
    [[nodiscard]] std::vector<float> drawOutsideDepthRange(rachis::Device& device,
                                                           rachis::Backend api,
                                                           bool depthClipEnabled)
    {
        auto vertex = device.createShaderModule(outsideRangeVertex::moduleDesc(api, "Outside depth range vertex"));
        INFO("vertex module: " << (vertex ? std::string{} : vertex.error().message));
        REQUIRE(vertex.has_value());
        auto layout = device.createPipelineLayout({});
        REQUIRE(layout.has_value());
        auto pixel = device.createShaderModule(
            rachis_shaders::reflection::DepthClampOnlyPixel::moduleDesc(api, "Depth-only pixel"));
        REQUIRE(pixel);
        auto pipeline = device.createGraphicsPipeline({
            .layout = *layout,
            .vertexShader = *vertex,
            .pixelShader = *pixel,
            .cullMode = rachis::CullMode::none,
            .depthClipEnabled = depthClipEnabled,
            .depthStencil =
                {
                    .format = rachis::Format::d32Float,
                    .depthTestEnabled = true,
                    .depthWriteEnabled = true,
                    .depthCompare = rachis::CompareOperation::always,
                },
            .label = "Outside depth range pipeline",
        });
        INFO("createGraphicsPipeline: " << (pipeline ? std::string{} : pipeline.error().message));
        REQUIRE(pipeline.has_value());

        auto depth = device.createTexture({
            .width = areaWidth,
            .height = areaHeight,
            .format = rachis::Format::d32Float,
            .usage = rachis::TextureUsage::depthStencil | rachis::TextureUsage::copySource,
            .label = "Depth clamp target",
        });
        REQUIRE(depth.has_value());
        auto depthView = device.createTextureView({
            .texture = *depth,
            .usage = rachis::TextureViewUsage::depthStencil,
            .aspect = rachis::TextureAspect::depth,
        });
        REQUIRE(depthView.has_value());
        const rachis::Extent3D extent{areaWidth, areaHeight, 1};
        auto transfer = device.queryTextureTransferLayout(
            *depth, {.textureSubresource = {.aspect = rachis::TextureAspect::depth}, .extent = extent});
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
                                    textureTransition(*depth,
                                                      rachis::PipelineStage::all,
                                                      rachis::Access::none,
                                                      rachis::TextureLayout::undefined,
                                                      rachis::PipelineStage::depthStencil,
                                                      rachis::Access::depthStencilWrite,
                                                      rachis::TextureLayout::depthStencilWrite,
                                                      rachis::TextureAspect::depth))
                    .has_value());
        REQUIRE(device
                    .beginRendering(*command,
                                    {
                                        .depthStencilAttachment =
                                            rachis::DepthStencilAttachment{
                                                .view = *depthView,
                                                .depthLoadOperation = rachis::LoadOperation::clear,
                                                .depthStoreOperation = rachis::StoreOperation::store,
                                                .depthClearValue = clearDepth,
                                            },
                                    })
                    .has_value());
        REQUIRE(device
                    .setViewport(*command,
                                 {.width = static_cast<float>(areaWidth), .height = static_cast<float>(areaHeight)})
                    .has_value());
        REQUIRE(device.setScissor(*command, {.width = areaWidth, .height = areaHeight}).has_value());
        REQUIRE(device.bindGraphicsPipeline(*command, *pipeline).has_value());
        REQUIRE(device.draw(*command, 12).has_value());
        REQUIRE(device.endRendering(*command).has_value());
        REQUIRE(device
                    .textureBarrier(*command,
                                    textureTransition(*depth,
                                                      rachis::PipelineStage::depthStencil,
                                                      rachis::Access::depthStencilWrite,
                                                      rachis::TextureLayout::depthStencilWrite,
                                                      rachis::PipelineStage::copy,
                                                      rachis::Access::copySource,
                                                      rachis::TextureLayout::copySource,
                                                      rachis::TextureAspect::depth))
                    .has_value());
        REQUIRE(device
                    .copyTextureToBuffer(*command,
                                         {
                                             .buffer = *readback,
                                             .bytesPerRow = transfer->bytesPerRow,
                                             .rowsPerImage = transfer->rowsPerImage,
                                             .texture = *depth,
                                             .textureSubresource = {.aspect = rachis::TextureAspect::depth},
                                             .extent = extent,
                                         })
                    .has_value());
        auto submitted = device.submit(std::move(*command));
        REQUIRE(submitted.has_value());
        REQUIRE(device.wait(*submitted).has_value());

        std::vector<std::byte> raw(static_cast<std::size_t>(transfer->requiredBufferSize));
        REQUIRE(device.readBuffer(*readback, 0, raw).has_value());
        std::vector<float> depths(static_cast<std::size_t>(areaWidth) * areaHeight);
        for (std::uint32_t row = 0; row < areaHeight; ++row)
        {
            std::memcpy(depths.data() + static_cast<std::size_t>(row) * areaWidth,
                        raw.data() + static_cast<std::size_t>(row) * transfer->bytesPerRow,
                        static_cast<std::size_t>(areaWidth) * sizeof(float));
        }

        REQUIRE(device.destroyBuffer(*readback).has_value());
        REQUIRE(device.destroyTextureView(*depthView).has_value());
        REQUIRE(device.destroyTexture(*depth).has_value());
        REQUIRE(device.destroyPipeline(*pipeline).has_value());
        REQUIRE(device.destroyPipelineLayout(*layout).has_value());
        REQUIRE(device.destroyShaderModule(*pixel));
        REQUIRE(device.destroyShaderModule(*vertex).has_value());
        return depths;
    }

} // namespace

TEST_CASE("Portable attachmentless rendering rasterizes every reported sample count into storage writes",
          RACHIS_ATTACHMENTLESS_CONTRACT_TAGS)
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
        const auto capabilities = device.capabilities();
        REQUIRE(capabilities.has_value());
        const auto supported = capabilities->limits.attachmentlessSampleCounts;
        CHECK(rachis::supportsSampleCount(supported, 1));
        {
            FragmentCounter counter(device, backend.desc.backend);
            for (const auto sampleCount : sampleCounts)
            {
                CAPTURE(sampleCount);
                const rachis::AttachmentlessRenderingDesc area{
                    .width = areaWidth,
                    .height = areaHeight,
                    .sampleCount = sampleCount,
                };
                if (!rachis::supportsSampleCount(supported, sampleCount))
                {
                    auto pipeline = counter.createPipeline(sampleCount);
                    REQUIRE_FALSE(pipeline.has_value());
                    CHECK(pipeline.error().code == rachis::ErrorCode::unsupported);
                    auto begun = beginAndEnd(device, {.attachmentless = area});
                    REQUIRE_FALSE(begun.has_value());
                    CHECK(begun.error().code == rachis::ErrorCode::unsupported);
                    continue;
                }
                auto pipeline = counter.createPipeline(sampleCount);
                INFO("createGraphicsPipeline: " << (pipeline ? std::string{} : pipeline.error().message));
                REQUIRE(pipeline.has_value());
                // Every sample of every pixel in the area is covered. The pixel shader runs at least once per pixel
                // and at most once per sample.
                const auto counts = counter.countFragments(*pipeline, area);
                const auto allSamples = (1U << sampleCount) - 1U;
                CHECK(counts.coveredPixels(areaWidth, areaHeight, allSamples) == areaWidth * areaHeight);
                CHECK(counts.invocations >= areaWidth * areaHeight);
                CHECK(counts.invocations <= areaWidth * areaHeight * sampleCount);
                REQUIRE(device.destroyPipeline(*pipeline).has_value());
            }

            // A smaller area clips the same triangle, and a layered area is accepted where the device has layers.
            auto pipeline = counter.createPipeline(1);
            REQUIRE(pipeline.has_value());
            const auto single = counter.countFragments(*pipeline, {.width = areaWidth, .height = areaHeight});
            CHECK(single.invocations == areaWidth * areaHeight);
            const auto small = counter.countFragments(*pipeline, {.width = 4, .height = 2});
            CHECK(small.coveredPixels(4, 2, 1) == 8U);
            CHECK(small.invocations == 8U);
            const auto layers = capabilities->limits.maxFramebufferLayers >= 2 ? 2U : 1U;
            const auto layered = counter.countFragments(*pipeline, {.width = 4, .height = 2, .layerCount = layers});
            CHECK(layered.coveredPixels(4, 2, 1) == 8U);
            CHECK(layered.invocations == 8U);

            // The pipeline sample count must match the scope.
            for (const auto sampleCount : {2U, 4U, 8U})
            {
                if (!rachis::supportsSampleCount(supported, sampleCount))
                {
                    continue;
                }
                CAPTURE(sampleCount);
                auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
                REQUIRE(command.has_value());
                REQUIRE(
                    device
                        .beginRendering(*command,
                                        {.attachmentless =
                                             rachis::AttachmentlessRenderingDesc{
                                                 .width = areaWidth, .height = areaHeight, .sampleCount = sampleCount}})
                        .has_value());
                auto mismatched = device.bindGraphicsPipeline(*command, *pipeline);
                REQUIRE_FALSE(mismatched.has_value());
                CHECK(mismatched.error().code == rachis::ErrorCode::invalidArgument);
                REQUIRE(device.endRendering(*command).has_value());
                break;
            }
            REQUIRE(device.destroyPipeline(*pipeline).has_value());
        }
        checkNoDiagnosticErrors(device);
    }
}

TEST_CASE("Portable rendering scopes require attachments or an explicit attachmentless area",
          RACHIS_ATTACHMENTLESS_CONTRACT_TAGS)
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
        const auto capabilities = device.capabilities();
        REQUIRE(capabilities.has_value());
        const auto& limits = capabilities->limits;

        const auto expectRejected = [&](const rachis::RenderingDesc& desc, rachis::ErrorCode code) {
            auto begun = beginAndEnd(device, desc);
            REQUIRE_FALSE(begun.has_value());
            CHECK(begun.error().code == code);
        };
        if (!capabilities->streamOutputRasterizationDisable)
        {
            expectRejected({}, rachis::ErrorCode::invalidArgument);
        }
        expectRejected({.attachmentless = rachis::AttachmentlessRenderingDesc{}}, rachis::ErrorCode::invalidArgument);
        expectRejected({.attachmentless = rachis::AttachmentlessRenderingDesc{.width = areaWidth}},
                       rachis::ErrorCode::invalidArgument);
        expectRejected(
            {.attachmentless =
                 rachis::AttachmentlessRenderingDesc{.width = areaWidth, .height = areaHeight, .layerCount = 0}},
            rachis::ErrorCode::invalidArgument);
        expectRejected(
            {.attachmentless = rachis::AttachmentlessRenderingDesc{.width = areaWidth,
                                                                   .height = areaHeight,
                                                                   .layerCount = limits.maxFramebufferLayers + 1}},
            rachis::ErrorCode::invalidArgument);
        expectRejected({.attachmentless = rachis::AttachmentlessRenderingDesc{.width = limits.maxTextureDimension2D + 1,
                                                                              .height = areaHeight}},
                       rachis::ErrorCode::invalidArgument);
        expectRejected(
            {.attachmentless =
                 rachis::AttachmentlessRenderingDesc{.width = areaWidth, .height = areaHeight, .sampleCount = 3}},
            rachis::ErrorCode::invalidArgument);
        expectRejected(
            {.viewMask = 1,
             .attachmentless = rachis::AttachmentlessRenderingDesc{.width = areaWidth, .height = areaHeight}},
            rachis::ErrorCode::invalidArgument);

        // An attachment and an attachmentless area cannot be combined.
        auto target = device.createTexture({
            .width = areaWidth,
            .height = areaHeight,
            .format = rachis::Format::rgba8Unorm,
            .usage = rachis::TextureUsage::renderTarget,
        });
        REQUIRE(target.has_value());
        auto targetView =
            device.createTextureView({.texture = *target, .usage = rachis::TextureViewUsage::renderTarget});
        REQUIRE(targetView.has_value());
        const std::array colors{
            rachis::ColorAttachment{.view = *targetView, .loadOperation = rachis::LoadOperation::clear}};
        expectRejected(
            {.colorAttachments = colors,
             .attachmentless = rachis::AttachmentlessRenderingDesc{.width = areaWidth, .height = areaHeight}},
            rachis::ErrorCode::invalidArgument);
        REQUIRE(device.destroyTextureView(*targetView).has_value());
        REQUIRE(device.destroyTexture(*target).has_value());

        auto accepted =
            beginAndEnd(device, {.attachmentless = rachis::AttachmentlessRenderingDesc{.width = 1, .height = 1}});
        INFO("beginRendering: " << (accepted ? std::string{} : accepted.error().message));
        CHECK(accepted.has_value());
        checkNoDiagnosticErrors(device);
    }
}

TEST_CASE("Portable depth clamping clamps geometry outside the depth range instead of clipping it",
          RACHIS_ATTACHMENTLESS_CONTRACT_TAGS)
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
        const auto capabilities = device.capabilities();
        REQUIRE(capabilities.has_value());

        // Depth clipping discards both halves, leaving the clear value.
        const auto clipped = drawOutsideDepthRange(device, api, true);
        std::uint32_t clippedMismatches = 0;
        for (const auto value : clipped)
        {
            clippedMismatches += value == clearDepth ? 0U : 1U;
        }
        INFO("clipped depth, left " << clipped.front() << ", right " << clipped[areaWidth - 1]);
        CHECK(clippedMismatches == 0U);

        if (!capabilities->unclippedDepth)
        {
            auto vertex = device.createShaderModule(outsideRangeVertex::moduleDesc(api, "Outside depth range vertex"));
            REQUIRE(vertex.has_value());
            auto layout = device.createPipelineLayout({});
            REQUIRE(layout.has_value());
            auto pixel = device.createShaderModule(
                rachis_shaders::reflection::DepthClampOnlyPixel::moduleDesc(api, "Depth-only pixel"));
            REQUIRE(pixel);
            auto rejected = device.createGraphicsPipeline({
                .layout = *layout,
                .vertexShader = *vertex,
                .pixelShader = *pixel,
                .depthClipEnabled = false,
                .depthStencil = {.format = rachis::Format::d32Float},
            });
            REQUIRE_FALSE(rejected.has_value());
            CHECK(rejected.error().code == rachis::ErrorCode::unsupported);
            REQUIRE(device.destroyPipelineLayout(*layout).has_value());
            REQUIRE(device.destroyShaderModule(*pixel));
            REQUIRE(device.destroyShaderModule(*vertex).has_value());
            checkNoDiagnosticErrors(device);
            continue;
        }

        // Depth clamping keeps both halves: z = 1.5 clamps to the far plane and z = -1.5 to the near plane.
        const auto clamped = drawOutsideDepthRange(device, api, false);
        std::uint32_t clampedMismatches = 0;
        for (std::uint32_t row = 0; row < areaHeight; ++row)
        {
            for (std::uint32_t column = 0; column < areaWidth; ++column)
            {
                const float expected = column < areaWidth / 2 ? 1.0F : 0.0F;
                const float actual = clamped[static_cast<std::size_t>(row) * areaWidth + column];
                if (actual != expected)
                {
                    UNSCOPED_INFO("texel (" << column << ", " << row << "): " << actual << " != " << expected);
                    ++clampedMismatches;
                }
            }
        }
        CHECK(clampedMismatches == 0U);
        checkNoDiagnosticErrors(device);
    }
}
