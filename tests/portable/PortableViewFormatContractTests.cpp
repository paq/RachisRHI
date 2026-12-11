#include "Rachis/Device.h"

#include "RhiTestSupport.h"
#include "ViewFormatBlendPixel.h"
#include "ViewFormatBlendVertex.h"

#if defined(__APPLE__) && defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL
#include "Metal/MetalTestHooks.h"
#include "MetalSurfaceTestHost.h"
#elif defined(_WIN32)
#include <Windows.h>
#elif defined(__linux__)
#include "LinuxSurfaceTestHost.h"
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#if defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL && !(defined(RACHIS_ENABLE_D3D12) && RACHIS_ENABLE_D3D12) &&   \
    !(defined(RACHIS_ENABLE_VULKAN) && RACHIS_ENABLE_VULKAN)
#define RACHIS_VIEW_FORMAT_CONTRACT_TAGS "[size:large][rhi][portable][view-formats]"
#else
#define RACHIS_VIEW_FORMAT_CONTRACT_TAGS "[size:medium][rhi][portable][view-formats]"
#endif

namespace
{

    constexpr std::uint32_t targetWidth = 8;
    constexpr std::uint32_t targetHeight = 8;
    constexpr float storedValue = 51.0F / 255.0F;
    constexpr std::uint8_t encodedBlend = 153;
    constexpr std::uint8_t linearBlend = 190;

    struct BackendSpec final
    {
        std::string_view name = {};
        rachis::Backend backend = rachis::Backend::d3d12;
        rachis::DeviceDesc desc = {};
        bool skipWhenUnavailable = false;
    };

    [[nodiscard]] const std::vector<BackendSpec>& enabledBackends()
    {
        static const std::vector<BackendSpec> specs = [] {
            std::vector<BackendSpec> list;
#if defined(RACHIS_ENABLE_D3D12) && RACHIS_ENABLE_D3D12
            list.push_back(BackendSpec{
                .name = "D3D12-WARP",
                .backend = rachis::Backend::d3d12,
                .desc = rachis::test::d3d12WarpDeviceDesc(),
            });
#endif
#if defined(RACHIS_ENABLE_VULKAN) && RACHIS_ENABLE_VULKAN
            list.push_back(BackendSpec{
                .name = "Vulkan",
                .backend = rachis::Backend::vulkan,
                .desc = rachis::test::vulkanDeviceDesc(),
                .skipWhenUnavailable = true,
            });
#endif
#if defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL
            list.push_back(BackendSpec{
                .name = "Metal",
                .backend = rachis::Backend::metal,
                .desc =
                    rachis::DeviceDesc{
                        .backend = rachis::Backend::metal,
                        .validation = rachis::ValidationLevel::standard,
                        .requireValidation = false,
                        .enableDred = false,
                    },
            });
#endif
            return list;
        }();
        return specs;
    }

    [[nodiscard]] std::optional<rachis::Device> createDeviceOrSkip(const BackendSpec& spec)
    {
        auto created = rachis::createDevice(spec.desc);
        if (!created && spec.skipWhenUnavailable && rachis::test::skipWithoutCreatedDevice(created))
        {
            return std::nullopt;
        }
        INFO("Backend: " << spec.name << (created ? "" : " error: " + created.error().message));
        REQUIRE(created.has_value());
        CHECK(rachis::test::requireAdapterInfo(*created).backend == spec.backend);
        return std::move(*created);
    }

    struct BlendPipelines final
    {
        rachis::ShaderModuleHandle vertex{};
        rachis::ShaderModuleHandle pixel{};
        rachis::PipelineLayoutHandle layout{};
        rachis::PipelineHandle unorm{};
        rachis::PipelineHandle srgb{};
    };

    [[nodiscard]] rachis::PipelineHandle createBlendPipeline(rachis::Device& device,
                                                             const BlendPipelines& shared,
                                                             rachis::Format format)
    {
        const std::array colorTargets{
            rachis::ColorTargetState{
                .format = format,
                .blend =
                    {
                        .enabled = true,
                        .color =
                            {
                                .sourceFactor = rachis::BlendFactor::sourceAlpha,
                                .destinationFactor = rachis::BlendFactor::oneMinusSourceAlpha,
                            },
                    },
            },
        };
        auto pipeline = device.createGraphicsPipeline({
            .layout = shared.layout,
            .vertexShader = shared.vertex,
            .pixelShader = shared.pixel,
            .cullMode = rachis::CullMode::none,
            .colorTargets = colorTargets,
            .label = "View-format blend pipeline",
        });
        if (!pipeline)
        {
            UNSCOPED_INFO(pipeline.error().message);
        }
        REQUIRE(pipeline.has_value());
        return *pipeline;
    }

    [[nodiscard]] BlendPipelines createBlendPipelines(rachis::Device& device,
                                                      rachis::Backend backend,
                                                      rachis::Format unormFormat,
                                                      rachis::Format srgbFormat)
    {
        BlendPipelines pipelines;
        auto vertex = device.createShaderModule({
            .stage = rachis::ShaderStage::vertex,
            .bytecode = rachis_shaders::ViewFormatBlendVertex(backend),
            .entryPoint = "viewFormatBlendVertex",
            .label = "View-format blend vertex shader",
        });
        REQUIRE(vertex.has_value());
        pipelines.vertex = *vertex;
        auto pixel = device.createShaderModule({
            .stage = rachis::ShaderStage::pixel,
            .bytecode = rachis_shaders::ViewFormatBlendPixel(backend),
            .entryPoint = "viewFormatBlendPixel",
            .label = "View-format blend pixel shader",
        });
        REQUIRE(pixel.has_value());
        pipelines.pixel = *pixel;
        auto layout = device.createPipelineLayout({});
        REQUIRE(layout.has_value());
        pipelines.layout = *layout;
        pipelines.unorm = createBlendPipeline(device, pipelines, unormFormat);
        pipelines.srgb = createBlendPipeline(device, pipelines, srgbFormat);
        return pipelines;
    }

    void destroyBlendPipelines(rachis::Device& device, const BlendPipelines& pipelines)
    {
        CHECK(device.destroyPipeline(pipelines.srgb).has_value());
        CHECK(device.destroyPipeline(pipelines.unorm).has_value());
        CHECK(device.destroyPipelineLayout(pipelines.layout).has_value());
        CHECK(device.destroyShaderModule(pipelines.pixel).has_value());
        CHECK(device.destroyShaderModule(pipelines.vertex).has_value());
    }

    struct Readback final
    {
        rachis::BufferHandle buffer{};
        std::uint32_t bytesPerRow = 0;
        std::uint32_t rowsPerImage = 0;
        std::uint64_t size = 0;
    };

    struct BlendTarget final
    {
        rachis::TextureHandle texture{};
        rachis::TextureViewHandle storeView{};
        rachis::TextureViewHandle blendView{};
        rachis::PipelineHandle blendPipeline{};
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        rachis::TextureLayout initialLayout = rachis::TextureLayout::undefined;
        rachis::PipelineStage initialStages = rachis::PipelineStage::none;
        rachis::Access initialAccess = rachis::Access::none;
        rachis::TextureLayout finalLayout = rachis::TextureLayout::copySource;
        rachis::PipelineStage finalStages = rachis::PipelineStage::none;
        rachis::Access finalAccess = rachis::Access::none;
    };

    [[nodiscard]] rachis::Result<rachis::TimelinePoint> submitBlend(rachis::Device& device,
                                                                    const BlendTarget& target,
                                                                    const Readback& readback)
    {
        auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
        if (!command)
        {
            return std::unexpected(std::move(command.error()));
        }
        const auto barrier = [&](rachis::PipelineStage stagesBefore,
                                 rachis::Access accessBefore,
                                 rachis::TextureLayout layoutBefore,
                                 rachis::PipelineStage stagesAfter,
                                 rachis::Access accessAfter,
                                 rachis::TextureLayout layoutAfter) {
            return device.textureBarrier(*command,
                                         {
                                             .texture = target.texture,
                                             .stagesBefore = stagesBefore,
                                             .stagesAfter = stagesAfter,
                                             .accessBefore = accessBefore,
                                             .accessAfter = accessAfter,
                                             .layoutBefore = layoutBefore,
                                             .layoutAfter = layoutAfter,
                                         });
        };
        const auto pass = [&](rachis::TextureViewHandle view, bool store) -> rachis::Status {
            const std::array attachments{
                rachis::ColorAttachment{
                    .view = view,
                    .loadOperation = store ? rachis::LoadOperation::clear : rachis::LoadOperation::load,
                    .storeOperation = rachis::StoreOperation::store,
                    .clearValue = {storedValue, storedValue, storedValue, 1.0F},
                },
            };
            if (auto began = device.beginRendering(*command, {.colorAttachments = attachments}); !began)
            {
                return began;
            }
            if (!store)
            {
                if (auto bound = device.bindGraphicsPipeline(*command, target.blendPipeline); !bound)
                {
                    return bound;
                }
                const rachis::Viewport viewport{
                    .width = static_cast<float>(target.width),
                    .height = static_cast<float>(target.height),
                };
                if (auto set = device.setViewport(*command, viewport); !set)
                {
                    return set;
                }
                if (auto set = device.setScissor(*command, {.width = target.width, .height = target.height}); !set)
                {
                    return set;
                }
                if (auto drawn = device.draw(*command, 3); !drawn)
                {
                    return drawn;
                }
            }
            return device.endRendering(*command);
        };

        using rachis::Access;
        using rachis::PipelineStage;
        using rachis::TextureLayout;
        auto recorded = barrier(target.initialStages,
                                target.initialAccess,
                                target.initialLayout,
                                PipelineStage::renderTarget,
                                Access::renderTarget,
                                TextureLayout::renderTarget);
        if (recorded)
        {
            recorded = pass(target.storeView, true);
        }
        if (recorded)
        {
            recorded = barrier(PipelineStage::renderTarget,
                               Access::renderTarget,
                               TextureLayout::renderTarget,
                               PipelineStage::renderTarget,
                               Access::renderTarget,
                               TextureLayout::renderTarget);
        }
        if (recorded)
        {
            recorded = pass(target.blendView, false);
        }
        if (recorded)
        {
            recorded = barrier(PipelineStage::renderTarget,
                               Access::renderTarget,
                               TextureLayout::renderTarget,
                               PipelineStage::copy,
                               Access::copySource,
                               TextureLayout::copySource);
        }
        if (recorded)
        {
            recorded = device.copyTextureToBuffer(*command,
                                                  {
                                                      .buffer = readback.buffer,
                                                      .bytesPerRow = readback.bytesPerRow,
                                                      .rowsPerImage = readback.rowsPerImage,
                                                      .texture = target.texture,
                                                      .extent = {target.width, target.height, 1},
                                                  });
        }
        if (recorded && target.finalLayout != TextureLayout::copySource)
        {
            recorded = barrier(PipelineStage::copy,
                               Access::copySource,
                               TextureLayout::copySource,
                               target.finalStages,
                               target.finalAccess,
                               target.finalLayout);
        }
        if (!recorded)
        {
            return std::unexpected(std::move(recorded.error()));
        }
        return device.submit(std::move(*command));
    }

    [[nodiscard]] Readback createReadback(rachis::Device& device,
                                          rachis::TextureHandle texture,
                                          std::uint32_t width,
                                          std::uint32_t height)
    {
        const auto layout = device.queryTextureTransferLayout(texture, {.extent = {width, height, 1}});
        REQUIRE(layout.has_value());
        auto buffer = device.createBuffer({
            .size = layout->requiredBufferSize,
            .usage = rachis::BufferUsage::copyDestination,
            .memoryType = rachis::MemoryType::readback,
            .label = "View-format blend readback",
        });
        REQUIRE(buffer.has_value());
        return Readback{
            .buffer = *buffer,
            .bytesPerRow = layout->bytesPerRow,
            .rowsPerImage = layout->rowsPerImage,
            .size = layout->requiredBufferSize,
        };
    }

    void checkColorChannels(rachis::Device& device,
                            const Readback& readback,
                            std::uint32_t width,
                            std::uint32_t height,
                            std::uint8_t expected)
    {
        std::vector<std::byte> bytes(static_cast<std::size_t>(readback.size));
        REQUIRE(device.readBuffer(readback.buffer, 0, bytes).has_value());
        std::uint32_t mismatches = 0;
        std::uint32_t firstMismatch = 0;
        for (std::uint32_t y = 0; y < height; ++y)
        {
            for (std::uint32_t x = 0; x < width; ++x)
            {
                const auto offset =
                    static_cast<std::size_t>(y) * readback.bytesPerRow + static_cast<std::size_t>(x) * 4;
                for (std::size_t channel = 0; channel < 3; ++channel)
                {
                    const auto value = std::to_integer<std::uint8_t>(bytes[offset + channel]);
                    const auto difference = value > expected ? value - expected : expected - value;
                    if (difference > 1)
                    {
                        firstMismatch = mismatches == 0 ? value : firstMismatch;
                        ++mismatches;
                    }
                }
            }
        }
        CAPTURE(expected, firstMismatch);
        CHECK(mismatches == 0);
    }

    void checkNoDiagnosticErrors(const rachis::Device& device)
    {
        const auto counts = device.diagnosticCounts();
        CHECK(counts.errors == 0);
        CHECK(counts.corruptions == 0);
    }

} // namespace

TEST_CASE("Portable declared same-size integer texture views", RACHIS_VIEW_FORMAT_CONTRACT_TAGS)
{
    const auto& spec = GENERATE_REF(from_range(enabledBackends()));
    auto created = createDeviceOrSkip(spec);
    if (!created)
    {
        SKIP("Backend unavailable for the texture view contract");
    }
    auto& device = *created;
    const auto alternate = GENERATE(rachis::Format::rgba8Uint, rachis::Format::r32Uint);
    const std::array formats{alternate};
    auto texture = device.createTexture({.width = 8,
                                         .height = 8,
                                         .format = rachis::Format::rgba8Unorm,
                                         .usage = rachis::TextureUsage::sampled,
                                         .viewFormats = formats});
    if (spec.backend == rachis::Backend::d3d12 && alternate == rachis::Format::r32Uint)
    {
        REQUIRE_FALSE(texture);
        CHECK(texture.error().code == rachis::ErrorCode::unsupported);
        return;
    }
    REQUIRE(texture);
    auto view = device.createTextureView(
        {.texture = *texture, .usage = rachis::TextureViewUsage::sampled, .format = alternate});
    REQUIRE(view);
    REQUIRE(device.destroyTextureView(*view));
    REQUIRE(device.destroyTexture(*texture));
}

TEST_CASE("Vulkan exposes BC1 blocks through a declared two-component uint storage view",
          RACHIS_VIEW_FORMAT_CONTRACT_TAGS)
{
    const auto& spec = GENERATE_REF(from_range(enabledBackends()));
    if (spec.backend != rachis::Backend::vulkan)
    {
        SKIP("This test exercises Vulkan block views.");
    }
    auto device = createDeviceOrSkip(spec);
    if (!device)
    {
        return;
    }
    const std::array formats{rachis::Format::rg32Uint};
    auto texture = device->createTexture({.width = 16,
                                          .height = 16,
                                          .mipLevels = 2,
                                          .format = rachis::Format::bc1RgbaUnorm,
                                          .usage = rachis::TextureUsage::sampled | rachis::TextureUsage::storage,
                                          .viewFormats = formats});
    if (!texture && texture.error().code == rachis::ErrorCode::unsupported)
    {
        SKIP(texture.error().message);
    }
    REQUIRE(texture);
    rachis::TextureViewDesc desc{
        .texture = *texture, .usage = rachis::TextureViewUsage::storage, .format = formats.front()};
    auto multipleMips = device->createTextureView(desc);
    REQUIRE_FALSE(multipleMips);
    CHECK(multipleMips.error().code == rachis::ErrorCode::invalidArgument);
    desc.mipLevelCount = 1;
    auto view = device->createTextureView(desc);
    REQUIRE(view);
    REQUIRE(device->destroyTextureView(*view));
    REQUIRE(device->destroyTexture(*texture));
}

TEST_CASE("Portable sRGB textures blend encoded values through a declared UNORM view", RACHIS_VIEW_FORMAT_CONTRACT_TAGS)
{
    const auto& spec = GENERATE_REF(from_range(enabledBackends()));
    CAPTURE(spec.name);
    auto maybeDevice = createDeviceOrSkip(spec);
    if (!maybeDevice)
    {
        return;
    }
    auto& device = *maybeDevice;
    const auto [srgbFormat, unormFormat] =
        GENERATE(std::tuple{rachis::Format::bgra8UnormSrgb, rachis::Format::bgra8Unorm},
                 std::tuple{rachis::Format::rgba8UnormSrgb, rachis::Format::rgba8Unorm});
    CAPTURE(srgbFormat);

    const std::array undeclared{rachis::Format::r16Float};
    auto incompatible = device.createTexture({
        .width = targetWidth,
        .height = targetHeight,
        .format = srgbFormat,
        .usage = rachis::TextureUsage::renderTarget,
        .viewFormats = undeclared,
    });
    REQUIRE_FALSE(incompatible.has_value());
    CHECK(incompatible.error().code == rachis::ErrorCode::invalidArgument);

    const std::array viewFormats{unormFormat};
    auto texture = device.createTexture({
        .width = targetWidth,
        .height = targetHeight,
        .format = srgbFormat,
        .usage = rachis::TextureUsage::renderTarget | rachis::TextureUsage::copySource,
        .viewFormats = viewFormats,
        .label = "View-format blend target",
    });
    REQUIRE(texture.has_value());
#if defined(__APPLE__) && defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL
    if (spec.backend == rachis::Backend::metal)
    {
        const auto native = rachis::metal::boundTextureNativeState(*texture);
        REQUIRE(native.has_value());
        CHECK_FALSE(native->pixelFormatView);
        CHECK(native->allowGpuOptimizedContents);
    }
#endif
    auto srgbView = device.createTextureView({.texture = *texture, .usage = rachis::TextureViewUsage::renderTarget});
    REQUIRE(srgbView.has_value());
    auto unormView = device.createTextureView({
        .texture = *texture,
        .usage = rachis::TextureViewUsage::renderTarget,
        .format = unormFormat,
    });
    REQUIRE(unormView.has_value());

    const auto pipelines = createBlendPipelines(device, spec.backend, unormFormat, srgbFormat);
    const auto readback = createReadback(device, *texture, targetWidth, targetHeight);

    const auto blendThrough = [&](rachis::TextureViewHandle view, rachis::PipelineHandle pipeline, bool written) {
        const BlendTarget target{
            .texture = *texture,
            .storeView = *unormView,
            .blendView = view,
            .blendPipeline = pipeline,
            .width = targetWidth,
            .height = targetHeight,
            .initialLayout = written ? rachis::TextureLayout::copySource : rachis::TextureLayout::undefined,
            .initialStages = written ? rachis::PipelineStage::copy : rachis::PipelineStage::none,
            .initialAccess = written ? rachis::Access::copySource : rachis::Access::none,
        };
        auto submitted = submitBlend(device, target, readback);
        if (!submitted)
        {
            UNSCOPED_INFO(submitted.error().message);
        }
        REQUIRE(submitted.has_value());
        REQUIRE(device.wait(*submitted).has_value());
    };

    blendThrough(*unormView, pipelines.unorm, false);
    checkColorChannels(device, readback, targetWidth, targetHeight, encodedBlend);
    blendThrough(*srgbView, pipelines.srgb, true);
    checkColorChannels(device, readback, targetWidth, targetHeight, linearBlend);

    CHECK(device.destroyBuffer(readback.buffer).has_value());
    destroyBlendPipelines(device, pipelines);
    CHECK(device.destroyTextureView(*unormView).has_value());
    CHECK(device.destroyTextureView(*srgbView).has_value());
    CHECK(device.destroyTexture(*texture).has_value());
    checkNoDiagnosticErrors(device);
}

namespace
{

    struct HostSurface final
    {
        rachis::SurfaceKind kind = rachis::SurfaceKind::win32;
        void* window = nullptr;
        void* display = nullptr;
    };

    void checkSwapchainViewFormats(rachis::Device& device, rachis::Backend backend, const HostSurface& host)
    {
        const auto capabilities = rachis::test::requireCapabilities(device);
        auto surface = device.createSurface({
            .kind = host.kind,
            .windowHandle = host.window,
            .displayHandle = host.display,
            .label = "View-format swapchain",
        });
        if (!surface)
        {
            UNSCOPED_INFO(surface.error().message);
        }
        REQUIRE(surface.has_value());
        auto surfaceCapabilities = device.querySurfaceCapabilities(*surface);
        REQUIRE(surfaceCapabilities.has_value());
        const auto supportsFormat = [&](rachis::Format format) {
            return std::ranges::any_of(surfaceCapabilities->formats, [&](const rachis::SurfaceFormat& candidate) {
                return candidate.format == format && candidate.colorSpace == rachis::SurfaceColorSpace::srgbNonlinear;
            });
        };
        if (!supportsFormat(rachis::Format::bgra8UnormSrgb) ||
            !rachis::hasAny(surfaceCapabilities->usages, rachis::TextureUsage::copySource))
        {
            CHECK(device.destroySurface(*surface).has_value());
            SKIP("The surface has no copyable bgra8UnormSrgb swapchain format.");
        }

        const auto extent = [&](std::uint32_t preferred, std::uint32_t minimum, std::uint32_t maximum) {
            return std::clamp(preferred == 0 ? 64U : preferred, std::max(minimum, 1U), std::max(maximum, 1U));
        };
        rachis::SwapchainDesc desc{
            .surface = *surface,
            .width = extent(
                surfaceCapabilities->preferredWidth, surfaceCapabilities->minWidth, surfaceCapabilities->maxWidth),
            .height = extent(
                surfaceCapabilities->preferredHeight, surfaceCapabilities->minHeight, surfaceCapabilities->maxHeight),
            .imageCount = std::clamp(2U, surfaceCapabilities->minImageCount, surfaceCapabilities->maxImageCount),
            .format = rachis::Format::bgra8UnormSrgb,
            .usage = rachis::TextureUsage::renderTarget | rachis::TextureUsage::copySource,
            .presentMode = rachis::PresentMode::fifo,
            .label = "View-format swapchain",
        };

        const auto rejects = [&](std::span<const rachis::Format> viewFormats, rachis::ErrorCode code) {
            auto invalid = desc;
            invalid.viewFormats = viewFormats;
            auto created = device.createSwapchain(invalid);
            REQUIRE_FALSE(created.has_value());
            CHECK(created.error().code == code);
        };
        const std::array incompatible{rachis::Format::rgba8Unorm};
        const std::array base{rachis::Format::bgra8UnormSrgb};
        const std::array duplicate{rachis::Format::bgra8Unorm, rachis::Format::bgra8Unorm};
        rejects(incompatible, rachis::ErrorCode::invalidArgument);
        rejects(base, rachis::ErrorCode::invalidArgument);
        rejects(duplicate, rachis::ErrorCode::invalidArgument);

        const std::array viewFormats{rachis::Format::bgra8Unorm};
        desc.viewFormats = viewFormats;
        if (!capabilities.swapchainViewFormats)
        {
            rejects(viewFormats, rachis::ErrorCode::unsupported);
            CHECK(device.destroySurface(*surface).has_value());
            SKIP("The device reports no swapchain view-format support.");
        }
        auto swapchain = device.createSwapchain(desc);
        if (!swapchain)
        {
            UNSCOPED_INFO(swapchain.error().message);
        }
        REQUIRE(swapchain.has_value());

        const auto pipelines =
            createBlendPipelines(device, backend, rachis::Format::bgra8Unorm, rachis::Format::bgra8UnormSrgb);
        const auto blendFrame = [&](bool throughUnorm, std::uint8_t expected) {
            auto acquired = device.acquireNextImage(*swapchain, std::chrono::seconds(5));
            if (!acquired)
            {
                UNSCOPED_INFO(acquired.error().message);
            }
            REQUIRE(acquired.has_value());
            CHECK(acquired->format == rachis::Format::bgra8UnormSrgb);
            REQUIRE(acquired->viewFormatRenderTargetView.isValid());
            for (const auto borrowed : {acquired->renderTargetView, acquired->viewFormatRenderTargetView})
            {
                const auto destroyed = device.destroyTextureView(borrowed);
                REQUIRE_FALSE(destroyed.has_value());
                CHECK(destroyed.error().code == rachis::ErrorCode::invalidState);
            }
            auto unormView = device.createTextureView({
                .texture = acquired->texture,
                .usage = rachis::TextureViewUsage::renderTarget,
                .format = rachis::Format::bgra8Unorm,
                .label = "View-format swapchain UNORM view",
            });
            if (!unormView)
            {
                UNSCOPED_INFO(unormView.error().message);
            }
            REQUIRE(unormView.has_value());
            const auto readback = createReadback(device, acquired->texture, acquired->width, acquired->height);
            const BlendTarget target{
                .texture = acquired->texture,
                .storeView = throughUnorm ? *unormView : acquired->viewFormatRenderTargetView,
                .blendView = throughUnorm ? acquired->viewFormatRenderTargetView : acquired->renderTargetView,
                .blendPipeline = throughUnorm ? pipelines.unorm : pipelines.srgb,
                .width = acquired->width,
                .height = acquired->height,
                .initialLayout = acquired->initialLayout,
                .initialStages = acquired->initialStages,
                .initialAccess = acquired->initialAccess,
                .finalLayout = acquired->requiredFinalLayout,
                .finalStages = acquired->requiredFinalStages,
                .finalAccess = acquired->requiredFinalAccess,
            };
            auto submitted = submitBlend(device, target, readback);
            if (!submitted)
            {
                UNSCOPED_INFO(submitted.error().message);
            }
            REQUIRE(submitted.has_value());
            auto presented = device.present(*swapchain, *submitted);
            REQUIRE(presented.has_value());
            REQUIRE(device.wait(*submitted).has_value());
            checkColorChannels(device, readback, acquired->width, acquired->height, expected);
            CHECK(device.destroyTextureView(*unormView).has_value());
            CHECK(device.destroyBuffer(readback.buffer).has_value());
        };
        blendFrame(true, encodedBlend);
        blendFrame(false, linearBlend);

        REQUIRE(device.waitIdle().has_value());
        destroyBlendPipelines(device, pipelines);
        CHECK(device.destroySwapchain(*swapchain).has_value());
        CHECK(device.destroySurface(*surface).has_value());
        checkNoDiagnosticErrors(device);
    }

    [[nodiscard]] std::optional<BackendSpec> enabledBackend(rachis::Backend backend)
    {
        for (const auto& spec : enabledBackends())
        {
            if (spec.backend == backend)
            {
                return spec;
            }
        }
        return std::nullopt;
    }

    void checkSwapchainViewFormatsOn(rachis::Backend backend, const HostSurface& host)
    {
        const auto spec = enabledBackend(backend);
        if (!spec)
        {
            SKIP("The backend is not enabled in this build.");
        }
        CAPTURE(spec->name);
        auto device = createDeviceOrSkip(*spec);
        if (!device)
        {
            return;
        }
        checkSwapchainViewFormats(*device, backend, host);
    }

} // namespace

#if defined(__APPLE__) && defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL

namespace
{

    struct LayerHost final
    {
        void* layer = rxMetalTestCreateLayer(64, 64);
        void* view = rxMetalTestCreateView(layer);

        LayerHost() = default;
        ~LayerHost()
        {
            rxMetalTestRelease(view);
            rxMetalTestRelease(layer);
        }
        LayerHost(const LayerHost&) = delete;
        LayerHost& operator=(const LayerHost&) = delete;
        LayerHost(LayerHost&&) = delete;
        LayerHost& operator=(LayerHost&&) = delete;

        [[nodiscard]] HostSurface surface() const noexcept
        {
            return {.kind = rachis::SurfaceKind::caMetalLayer, .window = layer, .display = view};
        }
    };

} // namespace

TEST_CASE("Metal sRGB swapchain images blend encoded values through a declared UNORM view",
          "[size:large][rhi][portable][view-formats][presentation][metal]")
{
    const LayerHost host;
    checkSwapchainViewFormatsOn(rachis::Backend::metal, host.surface());
}

TEST_CASE("Metal swapchains with view formats keep drawables out of framebuffer-only mode",
          "[size:large][rhi][portable][view-formats][presentation][metal]")
{
    const auto spec = enabledBackend(rachis::Backend::metal);
    REQUIRE(spec.has_value());
    auto device = createDeviceOrSkip(*spec);
    REQUIRE(device.has_value());
    CHECK(rachis::test::requireCapabilities(*device).swapchainViewFormats);
    void* const layer = rxMetalTestCreateLayer(64, 64);
    void* const view = rxMetalTestCreateView(layer);
    auto surface = device->createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
    });
    REQUIRE(surface.has_value());
    const auto createWith = [&](std::span<const rachis::Format> viewFormats) {
        auto swapchain = device->createSwapchain({
            .surface = *surface,
            .width = 64,
            .height = 64,
            .imageCount = 1,
            .format = rachis::Format::bgra8UnormSrgb,
            .usage = rachis::TextureUsage::renderTarget,
            .viewFormats = viewFormats,
        });
        REQUIRE(swapchain.has_value());
        const bool framebufferOnly = rxMetalTestQueryLayerState(layer).framebufferOnly;
        REQUIRE(device->destroySwapchain(*swapchain).has_value());
        return framebufferOnly;
    };
    const std::array viewFormats{rachis::Format::bgra8Unorm};
    CHECK(createWith({}));
    CHECK_FALSE(createWith(viewFormats));
    REQUIRE(device->destroySurface(*surface).has_value());
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
}

#elif defined(_WIN32)

namespace
{

    class TestWindow final
    {
    public:
        explicit TestWindow(bool visible)
            : window_(CreateWindowExW(0,
                                      L"STATIC",
                                      L"Rachis view-format swapchain",
                                      WS_OVERLAPPEDWINDOW,
                                      CW_USEDEFAULT,
                                      CW_USEDEFAULT,
                                      96,
                                      64,
                                      nullptr,
                                      nullptr,
                                      GetModuleHandleW(nullptr),
                                      nullptr))
        {
            if (visible && window_ != nullptr)
            {
                static_cast<void>(ShowWindow(window_, SW_SHOWNOACTIVATE));
            }
        }

        ~TestWindow()
        {
            if (window_ != nullptr)
            {
                static_cast<void>(DestroyWindow(window_));
            }
        }

        TestWindow(const TestWindow&) = delete;
        TestWindow& operator=(const TestWindow&) = delete;
        TestWindow(TestWindow&&) = delete;
        TestWindow& operator=(TestWindow&&) = delete;

        [[nodiscard]] HWND get() const noexcept
        {
            return window_;
        }

    private:
        HWND window_ = nullptr;
    };

} // namespace

#if defined(RACHIS_ENABLE_D3D12) && RACHIS_ENABLE_D3D12
TEST_CASE("D3D12 sRGB swapchain images blend encoded values through a declared UNORM view",
          "[size:medium][rhi][portable][view-formats][presentation][warp]")
{
    const TestWindow window(false);
    REQUIRE(window.get() != nullptr);
    checkSwapchainViewFormatsOn(rachis::Backend::d3d12, {.kind = rachis::SurfaceKind::win32, .window = window.get()});
}
#endif

#if defined(RACHIS_ENABLE_VULKAN) && RACHIS_ENABLE_VULKAN
TEST_CASE("Vulkan sRGB swapchain images blend encoded values through a declared UNORM view",
          "[size:medium][requires:InteractiveDesktop][requires:HardwareVulkan][rhi][portable][view-formats]["
          "presentation][vulkan]")
{
    const TestWindow window(true);
    REQUIRE(window.get() != nullptr);
    checkSwapchainViewFormatsOn(rachis::Backend::vulkan, {.kind = rachis::SurfaceKind::win32, .window = window.get()});
}
#endif

#elif defined(__linux__) && defined(RACHIS_ENABLE_VULKAN) && RACHIS_ENABLE_VULKAN

TEST_CASE("Vulkan sRGB swapchain images on XCB blend encoded values through a declared UNORM view",
          "[size:medium][requires:InteractiveDesktop][requires:X11][rhi][portable][view-formats][presentation][vulkan]")
{
    const char* display = std::getenv("DISPLAY");
    if (display == nullptr || display[0] == '\0')
    {
        SKIP("No X server is configured for this process: DISPLAY is unset.");
    }
    std::string error;
    auto window = rachis::test::XcbTestWindow::open("Rachis view-format swapchain", {.width = 64, .height = 64}, error);
    INFO(error);
    REQUIRE(window != nullptr);
    checkSwapchainViewFormatsOn(
        rachis::Backend::vulkan,
        {.kind = rachis::SurfaceKind::xcb, .window = window->window(), .display = window->connection()});
}

#endif
