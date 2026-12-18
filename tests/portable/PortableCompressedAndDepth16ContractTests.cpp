#include "Rachis/Device.h"

#include "DepthHalfPixel.h"
#include "DepthHalfVertex.h"
#include "MultisampleArrayLoad.h"
#include "MultisampleLoad.h"
#include "RhiTestSupport.h"
#include "TexelLoad.h"

#if defined(__APPLE__) && defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL
#include "Metal/MetalTestHooks.h"
#endif

#include <catch2/catch_approx.hpp>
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
#define RACHIS_FORMAT_CONTRACT_TAGS "[size:large][rhi][portable][format]"
#else
#define RACHIS_FORMAT_CONTRACT_TAGS "[size:medium][rhi][portable][format]"
#endif

namespace
{

    namespace texelLoad = rachis_shaders::reflection::TexelLoad;
    namespace depthVertex = rachis_shaders::reflection::DepthHalfVertex;
    namespace depthPixel = rachis_shaders::reflection::DepthHalfPixel;

    constexpr std::uint32_t textureSize = 8;
    constexpr std::uint32_t texelCount = textureSize * textureSize;
    constexpr std::uint64_t texelBytes = texelCount * 4 * sizeof(float);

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

    struct CompressedFormat final
    {
        rachis::Format format = rachis::Format::unknown;
        std::uint32_t blockWidth = 0;
        std::uint32_t blockHeight = 0;
        std::uint32_t bytesPerBlock = 0;
        bool astc = false;
    };

    constexpr std::array compressedFormats{
        CompressedFormat{rachis::Format::etc2Rgb8Unorm, 4, 4, 8, false},
        CompressedFormat{rachis::Format::etc2Rgb8UnormSrgb, 4, 4, 8, false},
        CompressedFormat{rachis::Format::etc2Rgb8A1Unorm, 4, 4, 8, false},
        CompressedFormat{rachis::Format::etc2Rgb8A1UnormSrgb, 4, 4, 8, false},
        CompressedFormat{rachis::Format::etc2Rgba8Unorm, 4, 4, 16, false},
        CompressedFormat{rachis::Format::etc2Rgba8UnormSrgb, 4, 4, 16, false},
        CompressedFormat{rachis::Format::eacR11Unorm, 4, 4, 8, false},
        CompressedFormat{rachis::Format::eacR11Snorm, 4, 4, 8, false},
        CompressedFormat{rachis::Format::eacRg11Unorm, 4, 4, 16, false},
        CompressedFormat{rachis::Format::eacRg11Snorm, 4, 4, 16, false},
        CompressedFormat{rachis::Format::astc4x4Unorm, 4, 4, 16, true},
        CompressedFormat{rachis::Format::astc4x4UnormSrgb, 4, 4, 16, true},
        CompressedFormat{rachis::Format::astc5x4Unorm, 5, 4, 16, true},
        CompressedFormat{rachis::Format::astc5x4UnormSrgb, 5, 4, 16, true},
        CompressedFormat{rachis::Format::astc5x5Unorm, 5, 5, 16, true},
        CompressedFormat{rachis::Format::astc5x5UnormSrgb, 5, 5, 16, true},
        CompressedFormat{rachis::Format::astc6x5Unorm, 6, 5, 16, true},
        CompressedFormat{rachis::Format::astc6x5UnormSrgb, 6, 5, 16, true},
        CompressedFormat{rachis::Format::astc6x6Unorm, 6, 6, 16, true},
        CompressedFormat{rachis::Format::astc6x6UnormSrgb, 6, 6, 16, true},
        CompressedFormat{rachis::Format::astc8x5Unorm, 8, 5, 16, true},
        CompressedFormat{rachis::Format::astc8x5UnormSrgb, 8, 5, 16, true},
        CompressedFormat{rachis::Format::astc8x6Unorm, 8, 6, 16, true},
        CompressedFormat{rachis::Format::astc8x6UnormSrgb, 8, 6, 16, true},
        CompressedFormat{rachis::Format::astc8x8Unorm, 8, 8, 16, true},
        CompressedFormat{rachis::Format::astc8x8UnormSrgb, 8, 8, 16, true},
        CompressedFormat{rachis::Format::astc10x5Unorm, 10, 5, 16, true},
        CompressedFormat{rachis::Format::astc10x5UnormSrgb, 10, 5, 16, true},
        CompressedFormat{rachis::Format::astc10x6Unorm, 10, 6, 16, true},
        CompressedFormat{rachis::Format::astc10x6UnormSrgb, 10, 6, 16, true},
        CompressedFormat{rachis::Format::astc10x8Unorm, 10, 8, 16, true},
        CompressedFormat{rachis::Format::astc10x8UnormSrgb, 10, 8, 16, true},
        CompressedFormat{rachis::Format::astc10x10Unorm, 10, 10, 16, true},
        CompressedFormat{rachis::Format::astc10x10UnormSrgb, 10, 10, 16, true},
        CompressedFormat{rachis::Format::astc12x10Unorm, 12, 10, 16, true},
        CompressedFormat{rachis::Format::astc12x10UnormSrgb, 12, 10, 16, true},
        CompressedFormat{rachis::Format::astc12x12Unorm, 12, 12, 16, true},
        CompressedFormat{rachis::Format::astc12x12UnormSrgb, 12, 12, 16, true},
    };

    constexpr rachis::FormatFeature sampledCopyFeatures =
        rachis::FormatFeature::texture2D | rachis::FormatFeature::sampled | rachis::FormatFeature::copySource |
        rachis::FormatFeature::copyDestination;

    [[nodiscard]] std::byte patternByte(std::size_t format, std::uint64_t offset) noexcept
    {
        return static_cast<std::byte>((offset * 29U + format * 53U + 11U) & 0xFFU);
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

    class TexelReader final
    {
    public:
        explicit TexelReader(rachis::Device& device, rachis::Backend backend)
            : TexelReader(device, texelLoad::moduleDesc(backend, "Texel load"), texelLoad::bindingLayout(backend, 0))
        {
        }

        TexelReader(rachis::Device& device,
                    const rachis::ShaderModuleDesc& shader,
                    std::span<const rachis::BindingLayoutEntry> entries)
            : device_(device)
        {
            auto module = device.createShaderModule(shader);
            INFO("createShaderModule: " << (module ? std::string{} : module.error().message));
            REQUIRE(module.has_value());
            module_ = *module;
            for (const auto& entry : entries)
            {
                if (entry.type == rachis::BindingType::sampledTexture ||
                    entry.type == rachis::BindingType::multisampledTexture)
                {
                    textureBinding_ = entry.binding;
                }
                else
                {
                    bufferBinding_ = entry.binding;
                }
            }
            auto layout = device.createBindingLayout({.entries = entries, .label = "Texel load bindings"});
            REQUIRE(layout.has_value());
            bindingLayout_ = *layout;
            const std::array bindingLayouts{bindingLayout_};
            auto pipelineLayout = device.createPipelineLayout({.bindingLayouts = bindingLayouts});
            REQUIRE(pipelineLayout.has_value());
            pipelineLayout_ = *pipelineLayout;
            auto pipeline = device.createComputePipeline({.layout = pipelineLayout_, .computeShader = module_});
            INFO("createComputePipeline: " << (pipeline ? std::string{} : pipeline.error().message));
            REQUIRE(pipeline.has_value());
            pipeline_ = *pipeline;
            auto output = device.createBuffer({
                .size = texelBytes,
                .usage = rachis::BufferUsage::storage | rachis::BufferUsage::copySource,
                .label = "Texel load output",
            });
            auto readback = device.createBuffer({
                .size = texelBytes,
                .usage = rachis::BufferUsage::copyDestination,
                .memoryType = rachis::MemoryType::readback,
                .label = "Texel load readback",
            });
            REQUIRE(output.has_value());
            REQUIRE(readback.has_value());
            output_ = *output;
            readback_ = *readback;
        }

        TexelReader(const TexelReader&) = delete;
        TexelReader& operator=(const TexelReader&) = delete;
        TexelReader(TexelReader&&) = delete;
        TexelReader& operator=(TexelReader&&) = delete;

        ~TexelReader()
        {
            for (const auto set : sets_)
            {
                CHECK(device_.destroyBindingSet(set).has_value());
            }
            CHECK(device_.destroyBuffer(readback_).has_value());
            CHECK(device_.destroyBuffer(output_).has_value());
            CHECK(device_.destroyPipeline(pipeline_).has_value());
            CHECK(device_.destroyPipelineLayout(pipelineLayout_).has_value());
            CHECK(device_.destroyBindingLayout(bindingLayout_).has_value());
            CHECK(device_.destroyShaderModule(module_).has_value());
        }

        // The view must already be in TextureLayout::shaderResource.
        void record(rachis::CommandBuffer& command, rachis::TextureViewHandle view)
        {
            const std::array writes{
                rachis::BindingWrite{.binding = textureBinding_, .resource = view},
                rachis::BindingWrite{
                    .binding = bufferBinding_,
                    .resource =
                        rachis::BufferBinding{
                            .buffer = output_,
                            .size = texelBytes,
                            .structureByteStride = 4 * sizeof(float),
                        },
                },
            };
            auto set = rachis::test::createBindingSet(device_, {.layout = bindingLayout_, .writes = writes});
            REQUIRE(set.has_value());
            sets_.push_back(*set);
            REQUIRE(device_
                        .bufferBarrier(command,
                                       {
                                           .buffer = output_,
                                           .stagesBefore = rachis::PipelineStage::all,
                                           .stagesAfter = rachis::PipelineStage::computeShader,
                                           .accessBefore = rachis::Access::common,
                                           .accessAfter = rachis::Access::unorderedAccess,
                                       })
                        .has_value());
            REQUIRE(device_.bindComputePipeline(command, pipeline_).has_value());
            REQUIRE(device_.bindComputeBindingSet(command, 0, *set).has_value());
            REQUIRE(device_.dispatch(command, 1).has_value());
            REQUIRE(device_
                        .bufferBarrier(command,
                                       {
                                           .buffer = output_,
                                           .stagesBefore = rachis::PipelineStage::computeShader,
                                           .stagesAfter = rachis::PipelineStage::copy,
                                           .accessBefore = rachis::Access::unorderedAccess,
                                           .accessAfter = rachis::Access::copySource,
                                       })
                        .has_value());
            REQUIRE(device_.copyBuffer(command, {.source = output_, .destination = readback_, .size = texelBytes})
                        .has_value());
        }

        [[nodiscard]] std::array<float, texelCount * 4> texels() const
        {
            std::array<float, texelCount * 4> values{};
            std::vector<std::byte> bytes(texelBytes);
            REQUIRE(device_.readBuffer(readback_, 0, bytes).has_value());
            std::memcpy(values.data(), bytes.data(), bytes.size());
            return values;
        }

    private:
        rachis::Device& device_;
        rachis::ShaderModuleHandle module_{};
        rachis::BindingLayoutHandle bindingLayout_{};
        rachis::PipelineLayoutHandle pipelineLayout_{};
        rachis::PipelineHandle pipeline_{};
        rachis::BufferHandle output_{};
        rachis::BufferHandle readback_{};
        std::uint32_t textureBinding_ = 0;
        std::uint32_t bufferBinding_ = 0;
        std::vector<rachis::BindingSetHandle> sets_;
    };

    // ETC2 RGBA8: an EAC alpha block (base 255, multiplier 1, table 0, every index 0, so 255 - 3)
    // followed by an ETC2 color block in individual mode (base colors 0xF, 0x8, 0x0 expanded to
    // 255, 136, 0; table 0; every index 0, so +2 per channel).
    constexpr std::array<std::uint8_t, 16> etc2Rgba8Block{
        0xFF,
        0x10,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0xFF,
        0x88,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
    };
    constexpr std::array<float, 4> etc2Rgba8Texel{1.0F, 138.0F / 255.0F, 2.0F / 255.0F, 252.0F / 255.0F};

    // ASTC LDR void-extent block: one constant color for the whole block, given as UNORM16
    // red 0xFFFF, green 0x8080, blue 0x0000, alpha 0x4040.
    constexpr std::array<std::uint8_t, 16> astcVoidExtentBlock{
        0xFC,
        0xFD,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0x80,
        0x80,
        0x00,
        0x00,
        0x40,
        0x40,
    };
    constexpr std::array<float, 4> astcVoidExtentTexel{1.0F, 128.0F / 255.0F, 0.0F, 64.0F / 255.0F};

    struct DecodeCase final
    {
        rachis::Format format = rachis::Format::unknown;
        std::uint32_t blockWidth = 0;
        std::uint32_t blockHeight = 0;
        std::span<const std::uint8_t> block;
        std::array<float, 4> expected{};
        std::string_view label;
    };

} // namespace

TEST_CASE("Portable ETC2, EAC, and ASTC formats report support and reject creation where unsupported",
          RACHIS_FORMAT_CONTRACT_TAGS)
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
        std::uint32_t supported = 0;
        for (std::size_t index = 0; index < compressedFormats.size(); ++index)
        {
            const auto& format = compressedFormats[index];
            CAPTURE(static_cast<unsigned int>(format.format));
            const auto properties = device.queryFormatProperties(format.format);
            CHECK_FALSE(rachis::hasAny(properties.features,
                                       rachis::FormatFeature::colorAttachment |
                                           rachis::FormatFeature::depthStencilAttachment |
                                           rachis::FormatFeature::storageRead | rachis::FormatFeature::storageWrite |
                                           rachis::FormatFeature::multisampleResolve));
            if (backend.desc.backend == rachis::Backend::d3d12)
            {
                CHECK(properties.features == rachis::FormatFeature::none);
            }

            const std::uint32_t width = format.blockWidth * 2;
            const std::uint32_t height = format.blockHeight * 2;
            const rachis::TextureDesc desc{
                .width = width,
                .height = height,
                .format = format.format,
                .usage = rachis::TextureUsage::sampled | rachis::TextureUsage::copySource |
                         rachis::TextureUsage::copyDestination,
                .label = "Portable compressed texture",
            };
            if (!rachis::hasAll(properties.features, sampledCopyFeatures))
            {
                CHECK(properties.features == rachis::FormatFeature::none);
                CHECK(properties.sampleCounts == rachis::SampleCountMask::none);
                CHECK(properties.colorResolveModes == rachis::ResolveModeMask::none);
                CHECK(properties.depthResolveModes == rachis::ResolveModeMask::none);
                CHECK(properties.stencilResolveModes == rachis::ResolveModeMask::none);
                auto rejected = device.createTexture(desc);
                REQUIRE_FALSE(rejected.has_value());
                CHECK(rejected.error().code == rachis::ErrorCode::unsupported);
                continue;
            }
            ++supported;
            CHECK(rachis::hasAny(properties.features, rachis::FormatFeature::viewFormatReinterpretation) ==
                  (format.format != rachis::Format::eacR11Unorm && format.format != rachis::Format::eacR11Snorm &&
                   format.format != rachis::Format::eacRg11Unorm && format.format != rachis::Format::eacRg11Snorm));

            auto renderTarget = device.createTexture({
                .width = width,
                .height = height,
                .format = format.format,
                .usage = rachis::TextureUsage::renderTarget,
            });
            REQUIRE_FALSE(renderTarget.has_value());
            CHECK(renderTarget.error().code == rachis::ErrorCode::unsupported);

            auto texture = device.createTexture(desc);
            INFO("createTexture: " << (texture ? std::string{} : texture.error().message));
            REQUIRE(texture.has_value());
            auto copy = device.createTexture(desc);
            REQUIRE(copy.has_value());

            const rachis::Extent3D extent{width, height, 1};
            auto layout = device.queryTextureTransferLayout(*texture, {.extent = extent});
            REQUIRE(layout.has_value());
            CHECK(layout->rowDataSize == 2U * format.bytesPerBlock);
            CHECK(layout->rowCount == 2U);
            CHECK(layout->bytesPerRow >= layout->rowDataSize);
            CHECK(layout->bytesPerRow % layout->rowPitchAlignment == 0U);

            auto upload = device.createBuffer({
                .size = layout->requiredBufferSize,
                .usage = rachis::BufferUsage::copySource,
                .memoryType = rachis::MemoryType::upload,
            });
            auto readback = device.createBuffer({
                .size = layout->requiredBufferSize,
                .usage = rachis::BufferUsage::copyDestination,
                .memoryType = rachis::MemoryType::readback,
            });
            REQUIRE(upload.has_value());
            REQUIRE(readback.has_value());
            std::vector<std::byte> source(static_cast<std::size_t>(layout->requiredBufferSize));
            for (std::size_t offset = 0; offset < source.size(); ++offset)
            {
                source[offset] = patternByte(index, offset);
            }
            REQUIRE(device.writeBuffer(*upload, 0, source).has_value());

            auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
            REQUIRE(command.has_value());
            const std::array toCopy{
                textureTransition(*texture,
                                  rachis::PipelineStage::all,
                                  rachis::Access::none,
                                  rachis::TextureLayout::undefined,
                                  rachis::PipelineStage::copy,
                                  rachis::Access::copyDestination,
                                  rachis::TextureLayout::copyDestination),
                textureTransition(*copy,
                                  rachis::PipelineStage::all,
                                  rachis::Access::none,
                                  rachis::TextureLayout::undefined,
                                  rachis::PipelineStage::copy,
                                  rachis::Access::copyDestination,
                                  rachis::TextureLayout::copyDestination),
            };
            REQUIRE(device.resourceBarriers(*command, {.textureBarriers = toCopy}).has_value());
            REQUIRE(device
                        .copyBufferToTexture(*command,
                                             {
                                                 .buffer = *upload,
                                                 .bytesPerRow = layout->bytesPerRow,
                                                 .rowsPerImage = layout->rowsPerImage,
                                                 .texture = *texture,
                                                 .extent = extent,
                                             })
                        .has_value());
            REQUIRE(device
                        .textureBarrier(*command,
                                        textureTransition(*texture,
                                                          rachis::PipelineStage::copy,
                                                          rachis::Access::copyDestination,
                                                          rachis::TextureLayout::copyDestination,
                                                          rachis::PipelineStage::copy,
                                                          rachis::Access::copySource,
                                                          rachis::TextureLayout::copySource))
                        .has_value());
            REQUIRE(device
                        .copyTexture(*command,
                                     {
                                         .source = *texture,
                                         .destination = *copy,
                                         .extent = {width, format.blockHeight, 1},
                                     })
                        .has_value());
            REQUIRE(device
                        .copyTexture(*command,
                                     {
                                         .source = *texture,
                                         .sourceOrigin = {0, format.blockHeight, 0},
                                         .destination = *copy,
                                         .destinationOrigin = {0, format.blockHeight, 0},
                                         .extent = {width, format.blockHeight, 1},
                                     })
                        .has_value());
            REQUIRE(device
                        .textureBarrier(*command,
                                        textureTransition(*copy,
                                                          rachis::PipelineStage::copy,
                                                          rachis::Access::copyDestination,
                                                          rachis::TextureLayout::copyDestination,
                                                          rachis::PipelineStage::copy,
                                                          rachis::Access::copySource,
                                                          rachis::TextureLayout::copySource))
                        .has_value());
            REQUIRE(device
                        .copyTextureToBuffer(*command,
                                             {
                                                 .buffer = *readback,
                                                 .bytesPerRow = layout->bytesPerRow,
                                                 .rowsPerImage = layout->rowsPerImage,
                                                 .texture = *copy,
                                                 .extent = extent,
                                             })
                        .has_value());
            auto submitted = device.submit(std::move(*command));
            REQUIRE(submitted.has_value());
            REQUIRE(device.wait(*submitted).has_value());

            std::vector<std::byte> actual(source.size());
            REQUIRE(device.readBuffer(*readback, 0, actual).has_value());
            std::uint32_t mismatches = 0;
            for (std::uint32_t row = 0; row < layout->rowCount; ++row)
            {
                const auto offset = static_cast<std::size_t>(row) * layout->bytesPerRow;
                mismatches += std::memcmp(actual.data() + offset,
                                          source.data() + offset,
                                          static_cast<std::size_t>(layout->rowDataSize)) == 0
                                  ? 0U
                                  : 1U;
            }
            CHECK(mismatches == 0U);

            REQUIRE(device.destroyBuffer(*readback).has_value());
            REQUIRE(device.destroyBuffer(*upload).has_value());
            REQUIRE(device.destroyTexture(*copy).has_value());
            REQUIRE(device.destroyTexture(*texture).has_value());
        }
        auto compressedDepthStencil = device.createTexture({
            .width = 4,
            .height = 4,
            .format = rachis::Format::etc2Rgb8Unorm,
            .usage = rachis::TextureUsage::depthStencil,
        });
        REQUIRE_FALSE(compressedDepthStencil.has_value());
        CHECK(compressedDepthStencil.error().code == rachis::ErrorCode::unsupported);

        auto invalidEnumFormat = device.createTexture({
            .width = 4,
            .height = 4,
            .format = static_cast<rachis::Format>(255),
            .usage = rachis::TextureUsage::sampled,
        });
        REQUIRE_FALSE(invalidEnumFormat.has_value());
        CHECK(invalidEnumFormat.error().code == rachis::ErrorCode::invalidArgument);

        if (backend.desc.backend == rachis::Backend::vulkan)
        {
            auto pitchProbe = device.createTexture({
                .width = 4,
                .height = 4,
                .format = rachis::Format::rgba8Unorm,
                .usage = rachis::TextureUsage::copyDestination,
            });
            REQUIRE(pitchProbe.has_value());
            auto oversizedPitch =
                device.queryTextureTransferLayout(*pitchProbe, {.bytesPerRow = 0x80000000U, .extent = {4, 4, 1}});
            REQUIRE_FALSE(oversizedPitch.has_value());
            CHECK(oversizedPitch.error().code == rachis::ErrorCode::invalidArgument);
            REQUIRE(device.destroyTexture(*pitchProbe).has_value());
        }

        const auto astc5x4Props = device.queryFormatProperties(rachis::Format::astc5x4Unorm);
        if (rachis::hasAll(astc5x4Props.features, sampledCopyFeatures))
        {
            // The edge copies target a middle layer: the Vulkan synchronization validation layer misreports
            // hazards for a partial-block copy that ends at the last layer of a compressed array texture.
            const std::array viewFormats{rachis::Format::astc5x4UnormSrgb};
            auto edgeTex = device.createTexture({
                .width = 13,
                .height = 9,
                .depthOrArrayLayers = 3,
                .format = rachis::Format::astc5x4Unorm,
                .usage = rachis::TextureUsage::sampled | rachis::TextureUsage::copySource |
                         rachis::TextureUsage::copyDestination,
                .viewFormats = viewFormats,
            });
            REQUIRE(edgeTex.has_value());
            auto srgbView = device.createTextureView({
                .texture = *edgeTex,
                .usage = rachis::TextureViewUsage::sampled,
                .dimension = rachis::TextureViewDimension::texture2DArray,
                .format = rachis::Format::astc5x4UnormSrgb,
                .firstArrayLayer = 1,
                .arrayLayerCount = 1,
            });
            INFO("createTextureView: " << (srgbView ? std::string{} : srgbView.error().message));
            REQUIRE(srgbView.has_value());

            auto badInterior =
                device.queryTextureTransferLayout(*edgeTex, {.textureOrigin = {0, 0, 0}, .extent = {8, 5, 1}});
            REQUIRE_FALSE(badInterior.has_value());
            CHECK(badInterior.error().code == rachis::ErrorCode::invalidArgument);

            if (backend.desc.backend == rachis::Backend::vulkan)
            {
                auto oversizedAstcPitch =
                    device.queryTextureTransferLayout(*edgeTex, {.bytesPerRow = 0x80000000U, .extent = {5, 4, 1}});
                REQUIRE_FALSE(oversizedAstcPitch.has_value());
                CHECK(oversizedAstcPitch.error().code == rachis::ErrorCode::invalidArgument);
            }

            const rachis::TextureSubresource edgeLayer{.arrayLayer = 1};
            const rachis::Origin3D edgeOrigin{5, 4, 0};
            const rachis::Extent3D edgeExtent{8, 5, 1};
            auto baseEdgeLayout = device.queryTextureTransferLayout(
                *edgeTex, {.textureSubresource = edgeLayer, .textureOrigin = edgeOrigin, .extent = edgeExtent});
            REQUIRE(baseEdgeLayout.has_value());
            CHECK(baseEdgeLayout->rowDataSize == 32U);
            CHECK(baseEdgeLayout->rowCount == 2U);
            const std::uint32_t paddedRowPitch = baseEdgeLayout->bytesPerRow + baseEdgeLayout->rowPitchAlignment;
            auto paddedLayout = device.queryTextureTransferLayout(*edgeTex,
                                                                  {.bytesPerRow = paddedRowPitch,
                                                                   .textureSubresource = edgeLayer,
                                                                   .textureOrigin = edgeOrigin,
                                                                   .extent = edgeExtent});
            REQUIRE(paddedLayout.has_value());
            CHECK(paddedLayout->bytesPerRow == paddedRowPitch);

            auto edgeUpload = device.createBuffer({
                .size = paddedLayout->requiredBufferSize,
                .usage = rachis::BufferUsage::copySource,
                .memoryType = rachis::MemoryType::upload,
            });
            auto edgeReadback = device.createBuffer({
                .size = paddedLayout->requiredBufferSize,
                .usage = rachis::BufferUsage::copyDestination,
                .memoryType = rachis::MemoryType::readback,
            });
            REQUIRE(edgeUpload.has_value());
            REQUIRE(edgeReadback.has_value());
            std::vector<std::byte> edgeBytes(static_cast<std::size_t>(paddedLayout->requiredBufferSize));
            for (std::size_t byteIndex = 0; byteIndex < edgeBytes.size(); ++byteIndex)
            {
                edgeBytes[byteIndex] = patternByte(17, byteIndex);
            }
            REQUIRE(device.writeBuffer(*edgeUpload, 0, edgeBytes).has_value());

            auto srgbPartner = device.createTexture({
                .width = 13,
                .height = 9,
                .depthOrArrayLayers = 3,
                .format = rachis::Format::astc5x4UnormSrgb,
                .usage = rachis::TextureUsage::sampled | rachis::TextureUsage::copySource |
                         rachis::TextureUsage::copyDestination,
            });
            REQUIRE(srgbPartner.has_value());

            auto edgeCmd = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
            REQUIRE(edgeCmd.has_value());
            const std::array edgeInit{
                textureTransition(*edgeTex,
                                  rachis::PipelineStage::all,
                                  rachis::Access::none,
                                  rachis::TextureLayout::undefined,
                                  rachis::PipelineStage::copy,
                                  rachis::Access::copyDestination,
                                  rachis::TextureLayout::copyDestination),
                textureTransition(*srgbPartner,
                                  rachis::PipelineStage::all,
                                  rachis::Access::none,
                                  rachis::TextureLayout::undefined,
                                  rachis::PipelineStage::copy,
                                  rachis::Access::copyDestination,
                                  rachis::TextureLayout::copyDestination),
            };
            REQUIRE(device.resourceBarriers(*edgeCmd, {.textureBarriers = edgeInit}).has_value());
            REQUIRE(device
                        .copyBufferToTexture(*edgeCmd,
                                             {
                                                 .buffer = *edgeUpload,
                                                 .bytesPerRow = paddedLayout->bytesPerRow,
                                                 .rowsPerImage = paddedLayout->rowsPerImage,
                                                 .texture = *edgeTex,
                                                 .textureSubresource = edgeLayer,
                                                 .textureOrigin = edgeOrigin,
                                                 .extent = edgeExtent,
                                             })
                        .has_value());
            REQUIRE(device
                        .textureBarrier(*edgeCmd,
                                        textureTransition(*edgeTex,
                                                          rachis::PipelineStage::copy,
                                                          rachis::Access::copyDestination,
                                                          rachis::TextureLayout::copyDestination,
                                                          rachis::PipelineStage::copy,
                                                          rachis::Access::copySource,
                                                          rachis::TextureLayout::copySource))
                        .has_value());
            if (backend.desc.backend == rachis::Backend::vulkan)
            {
                REQUIRE(device
                            .copyTexture(*edgeCmd,
                                         {
                                             .source = *edgeTex,
                                             .sourceSubresource = edgeLayer,
                                             .sourceOrigin = edgeOrigin,
                                             .destination = *srgbPartner,
                                             .destinationSubresource = edgeLayer,
                                             .destinationOrigin = edgeOrigin,
                                             .extent = edgeExtent,
                                         })
                            .has_value());
                const std::array swapBack{
                    textureTransition(*srgbPartner,
                                      rachis::PipelineStage::copy,
                                      rachis::Access::copyDestination,
                                      rachis::TextureLayout::copyDestination,
                                      rachis::PipelineStage::copy,
                                      rachis::Access::copySource,
                                      rachis::TextureLayout::copySource),
                    textureTransition(*edgeTex,
                                      rachis::PipelineStage::copy,
                                      rachis::Access::copySource,
                                      rachis::TextureLayout::copySource,
                                      rachis::PipelineStage::copy,
                                      rachis::Access::copyDestination,
                                      rachis::TextureLayout::copyDestination),
                };
                REQUIRE(device.resourceBarriers(*edgeCmd, {.textureBarriers = swapBack}).has_value());
                REQUIRE(device
                            .copyTexture(*edgeCmd,
                                         {
                                             .source = *srgbPartner,
                                             .sourceSubresource = edgeLayer,
                                             .sourceOrigin = edgeOrigin,
                                             .destination = *edgeTex,
                                             .destinationSubresource = edgeLayer,
                                             .destinationOrigin = edgeOrigin,
                                             .extent = edgeExtent,
                                         })
                            .has_value());
                REQUIRE(device
                            .textureBarrier(*edgeCmd,
                                            textureTransition(*edgeTex,
                                                              rachis::PipelineStage::copy,
                                                              rachis::Access::copyDestination,
                                                              rachis::TextureLayout::copyDestination,
                                                              rachis::PipelineStage::copy,
                                                              rachis::Access::copySource,
                                                              rachis::TextureLayout::copySource))
                            .has_value());
            }
            REQUIRE(device
                        .copyTextureToBuffer(*edgeCmd,
                                             {
                                                 .buffer = *edgeReadback,
                                                 .bytesPerRow = paddedLayout->bytesPerRow,
                                                 .rowsPerImage = paddedLayout->rowsPerImage,
                                                 .texture = *edgeTex,
                                                 .textureSubresource = edgeLayer,
                                                 .textureOrigin = edgeOrigin,
                                                 .extent = edgeExtent,
                                             })
                        .has_value());
            auto edgeSubmitted = device.submit(std::move(*edgeCmd));
            REQUIRE(edgeSubmitted.has_value());
            REQUIRE(device.wait(*edgeSubmitted).has_value());

            std::vector<std::byte> edgeActual(edgeBytes.size());
            REQUIRE(device.readBuffer(*edgeReadback, 0, edgeActual).has_value());
            std::uint32_t edgeMismatches = 0;
            for (std::uint32_t row = 0; row < paddedLayout->rowCount; ++row)
            {
                const auto offset = static_cast<std::size_t>(row) * paddedLayout->bytesPerRow;
                edgeMismatches += std::memcmp(edgeActual.data() + offset,
                                              edgeBytes.data() + offset,
                                              static_cast<std::size_t>(paddedLayout->rowDataSize)) == 0
                                      ? 0U
                                      : 1U;
            }
            CHECK(edgeMismatches == 0U);

            REQUIRE(device.destroyBuffer(*edgeReadback).has_value());
            REQUIRE(device.destroyBuffer(*edgeUpload).has_value());
            REQUIRE(device.destroyTexture(*srgbPartner).has_value());
            REQUIRE(device.destroyTextureView(*srgbView).has_value());
            REQUIRE(device.destroyTexture(*edgeTex).has_value());
        }

        if (backend.desc.backend == rachis::Backend::metal)
        {
            const auto info = rachis::test::requireAdapterInfo(device);
            INFO("adapter: " << info.name);
            if (info.name.starts_with("Apple"))
            {
                CHECK(supported == compressedFormats.size());
            }
        }
        const auto counts = device.diagnosticCounts();
        CHECK(counts.errors == 0);
        CHECK(counts.corruptions == 0);
    }
}

TEST_CASE("Portable ETC2 and ASTC textures create single-layer views in their sRGB or UNORM counterpart",
          RACHIS_FORMAT_CONTRACT_TAGS)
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
        std::uint32_t pairs = 0;
        for (const auto& format : compressedFormats)
        {
            const auto counterpart = std::ranges::find_if(compressedFormats, [&](const CompressedFormat& other) {
                return other.format != format.format &&
                       rachis::isTextureViewFormatCompatible(format.format, other.format);
            });
            if (counterpart == compressedFormats.end())
            {
                continue;
            }
            ++pairs;
            CAPTURE(static_cast<unsigned int>(format.format), static_cast<unsigned int>(counterpart->format));
            CHECK(counterpart->blockWidth == format.blockWidth);
            CHECK(counterpart->blockHeight == format.blockHeight);
            CHECK(counterpart->bytesPerBlock == format.bytesPerBlock);
            CHECK(rachis::isTextureViewFormatCompatible(counterpart->format, format.format));
            if (!rachis::hasAll(device.queryFormatProperties(format.format).features, sampledCopyFeatures) ||
                !rachis::hasAll(device.queryFormatProperties(counterpart->format).features,
                                rachis::FormatFeature::sampled))
            {
                continue;
            }

            const std::array viewFormats{counterpart->format};
            const std::uint32_t width = format.blockWidth * 2 + 1;
            const std::uint32_t height = format.blockHeight + 1;
            auto layered = device.createTexture({
                .width = width,
                .height = height,
                .depthOrArrayLayers = 2,
                .format = format.format,
                .usage = rachis::TextureUsage::sampled | rachis::TextureUsage::copyDestination,
                .viewFormats = viewFormats,
            });
            INFO("createTexture: " << (layered ? std::string{} : layered.error().message));
            REQUIRE(layered.has_value());
#if defined(__APPLE__) && defined(RACHIS_ENABLE_METAL) && RACHIS_ENABLE_METAL
            if (backend.desc.backend == rachis::Backend::metal)
            {
                const auto native = rachis::metal::boundTextureNativeState(*layered);
                REQUIRE(native.has_value());
                CHECK(native->pixelFormatView == (format.format == rachis::Format::etc2Rgb8A1Unorm ||
                                                  format.format == rachis::Format::etc2Rgb8A1UnormSrgb));
            }
#endif
            for (std::uint32_t layer = 0; layer < 2; ++layer)
            {
                CAPTURE(layer);
                auto view = device.createTextureView({
                    .texture = *layered,
                    .dimension = rachis::TextureViewDimension::texture2DArray,
                    .format = counterpart->format,
                    .firstArrayLayer = layer,
                    .arrayLayerCount = 1,
                });
                INFO("createTextureView: " << (view ? std::string{} : view.error().message));
                REQUIRE(view.has_value());
                REQUIRE(device.destroyTextureView(*view).has_value());
            }
            auto flatOfLayered = device.createTextureView({
                .texture = *layered,
                .dimension = rachis::TextureViewDimension::texture2D,
                .format = counterpart->format,
                .firstArrayLayer = 1,
                .arrayLayerCount = 1,
            });
            INFO("createTextureView: " << (flatOfLayered ? std::string{} : flatOfLayered.error().message));
            REQUIRE(flatOfLayered.has_value());
            REQUIRE(device.destroyTextureView(*flatOfLayered).has_value());
            REQUIRE(device.destroyTexture(*layered).has_value());

            auto single = device.createTexture({
                .width = width,
                .height = height,
                .format = format.format,
                .usage = rachis::TextureUsage::sampled | rachis::TextureUsage::copyDestination,
                .viewFormats = viewFormats,
            });
            REQUIRE(single.has_value());
            auto flat = device.createTextureView({.texture = *single, .format = counterpart->format});
            INFO("createTextureView: " << (flat ? std::string{} : flat.error().message));
            REQUIRE(flat.has_value());
            REQUIRE(device.destroyTextureView(*flat).has_value());
            REQUIRE(device.destroyTexture(*single).has_value());
        }
        CHECK(pairs == 34U);
        const auto counts = device.diagnosticCounts();
        CHECK(counts.errors == 0);
        CHECK(counts.corruptions == 0);
    }
}

TEST_CASE("Portable ASTC 4x4 and ETC2 RGBA8 textures upload and sample known texel values", RACHIS_FORMAT_CONTRACT_TAGS)
{
    const std::array cases{
        DecodeCase{rachis::Format::astc4x4Unorm, 4, 4, astcVoidExtentBlock, astcVoidExtentTexel, "ASTC 4x4"},
        DecodeCase{rachis::Format::etc2Rgba8Unorm, 4, 4, etc2Rgba8Block, etc2Rgba8Texel, "ETC2 RGBA8"},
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
        for (const auto& decode : cases)
        {
            CAPTURE(decode.label);
            const auto properties = device.queryFormatProperties(decode.format);
            if (!rachis::hasAll(properties.features, sampledCopyFeatures))
            {
                CHECK(backend.desc.backend != rachis::Backend::metal);
                continue;
            }
            const bool checkSrgbView = decode.format == rachis::Format::astc4x4Unorm;
            const std::array srgbViewFormats{rachis::Format::astc4x4UnormSrgb};
            auto texture = device.createTexture({
                .width = textureSize,
                .height = textureSize,
                .format = decode.format,
                .usage = rachis::TextureUsage::sampled | rachis::TextureUsage::copyDestination,
                .viewFormats = checkSrgbView ? std::span<const rachis::Format>{srgbViewFormats}
                                             : std::span<const rachis::Format>{},
                .label = "Portable decoded texture",
            });
            REQUIRE(texture.has_value());
            auto view = device.createTextureView({.texture = *texture, .usage = rachis::TextureViewUsage::sampled});
            REQUIRE(view.has_value());
            std::optional<rachis::TextureViewHandle> srgbView;
            if (checkSrgbView)
            {
                auto createdSrgb = device.createTextureView({
                    .texture = *texture,
                    .usage = rachis::TextureViewUsage::sampled,
                    .format = rachis::Format::astc4x4UnormSrgb,
                });
                REQUIRE(createdSrgb.has_value());
                srgbView = *createdSrgb;
            }

            const rachis::Extent3D extent{textureSize, textureSize, 1};
            auto layout = device.queryTextureTransferLayout(*texture, {.extent = extent});
            REQUIRE(layout.has_value());
            const std::uint32_t blocksWide = textureSize / decode.blockWidth;
            const std::uint32_t blockRows = textureSize / decode.blockHeight;
            REQUIRE(layout->rowDataSize == blocksWide * decode.block.size());
            REQUIRE(layout->rowCount == blockRows);
            std::vector<std::byte> source(static_cast<std::size_t>(layout->requiredBufferSize));
            for (std::uint32_t row = 0; row < blockRows; ++row)
            {
                for (std::uint32_t column = 0; column < blocksWide; ++column)
                {
                    std::memcpy(source.data() + static_cast<std::size_t>(row) * layout->bytesPerRow +
                                    static_cast<std::size_t>(column) * decode.block.size(),
                                decode.block.data(),
                                decode.block.size());
                }
            }
            auto upload = device.createBuffer({
                .size = layout->requiredBufferSize,
                .usage = rachis::BufferUsage::copySource,
                .memoryType = rachis::MemoryType::upload,
            });
            REQUIRE(upload.has_value());
            REQUIRE(device.writeBuffer(*upload, 0, source).has_value());

            std::optional<TexelReader> reader;
            reader.emplace(device, backend.desc.backend);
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
            REQUIRE(device
                        .copyBufferToTexture(*command,
                                             {
                                                 .buffer = *upload,
                                                 .bytesPerRow = layout->bytesPerRow,
                                                 .rowsPerImage = layout->rowsPerImage,
                                                 .texture = *texture,
                                                 .extent = extent,
                                             })
                        .has_value());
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
            reader->record(*command, *view);
            auto submitted = device.submit(std::move(*command));
            REQUIRE(submitted.has_value());
            REQUIRE(device.wait(*submitted).has_value());

            const auto texels = reader->texels();
            std::uint32_t mismatches = 0;
            for (std::uint32_t texel = 0; texel < texelCount; ++texel)
            {
                for (std::uint32_t component = 0; component < 4; ++component)
                {
                    const auto actual = texels[texel * 4 + component];
                    if (!(std::abs(actual - decode.expected[component]) <= 1.5F / 255.0F))
                    {
                        UNSCOPED_INFO("texel " << texel << " component " << component << ": " << actual
                                               << " != " << decode.expected[component]);
                        ++mismatches;
                    }
                }
            }
            CHECK(mismatches == 0U);

            if (srgbView.has_value())
            {
                auto srgbCmd = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
                REQUIRE(srgbCmd.has_value());
                reader->record(*srgbCmd, *srgbView);
                auto srgbSubmitted = device.submit(std::move(*srgbCmd));
                REQUIRE(srgbSubmitted.has_value());
                REQUIRE(device.wait(*srgbSubmitted).has_value());
                const auto srgbTexels = reader->texels();
                const std::array<float, 4> expectedSrgb{1.0F, 0.2158605F, 0.0F, 64.0F / 255.0F};
                std::uint32_t srgbMismatches = 0;
                for (std::uint32_t texel = 0; texel < texelCount; ++texel)
                {
                    for (std::uint32_t component = 0; component < 4; ++component)
                    {
                        const auto actual = srgbTexels[texel * 4 + component];
                        if (!(std::abs(actual - expectedSrgb[component]) <= 2.0F / 255.0F))
                        {
                            UNSCOPED_INFO("srgb texel " << texel << " component " << component << ": " << actual
                                                        << " != " << expectedSrgb[component]);
                            ++srgbMismatches;
                        }
                    }
                }
                CHECK(srgbMismatches == 0U);
            }
            reader.reset();

            REQUIRE(device.destroyBuffer(*upload).has_value());
            if (srgbView.has_value())
            {
                REQUIRE(device.destroyTextureView(*srgbView).has_value());
            }
            REQUIRE(device.destroyTextureView(*view).has_value());
            REQUIRE(device.destroyTexture(*texture).has_value());
        }
        const auto counts = device.diagnosticCounts();
        CHECK(counts.errors == 0);
        CHECK(counts.corruptions == 0);
    }
}

TEST_CASE("Portable D16 depth attachments test, store, sample, and copy 16-bit depth", RACHIS_FORMAT_CONTRACT_TAGS)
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
        const auto properties = device.queryFormatProperties(rachis::Format::d16Unorm);
        REQUIRE(rachis::hasAll(properties.features,
                               rachis::FormatFeature::texture2D | rachis::FormatFeature::sampled |
                                   rachis::FormatFeature::depthStencilAttachment | rachis::FormatFeature::copySource |
                                   rachis::FormatFeature::copyDestination));
        CHECK_FALSE(rachis::hasAny(properties.features,
                                   rachis::FormatFeature::colorAttachment | rachis::FormatFeature::storageWrite));

        auto stencilView = [&] {
            auto texture = device.createTexture({
                .width = textureSize,
                .height = textureSize,
                .format = rachis::Format::d16Unorm,
                .usage = rachis::TextureUsage::depthStencil | rachis::TextureUsage::sampled,
            });
            REQUIRE(texture.has_value());
            auto view = device.createTextureView({.texture = *texture,
                                                  .usage = rachis::TextureViewUsage::sampled,
                                                  .aspect = rachis::TextureAspect::stencil});
            CHECK_FALSE(view.has_value());
            REQUIRE(device.destroyTexture(*texture).has_value());
        };
        stencilView();

        auto vertexModule = device.createShaderModule(depthVertex::moduleDesc(api, "Depth half vertex"));
        auto pixelModule = device.createShaderModule(depthPixel::moduleDesc(api, "Depth half pixel"));
        REQUIRE(vertexModule.has_value());
        REQUIRE(pixelModule.has_value());
        auto graphicsLayout = device.createPipelineLayout({});
        REQUIRE(graphicsLayout.has_value());
        const std::array colorTargets{rachis::ColorTargetState{.format = rachis::Format::rgba8Unorm}};
        auto pipeline = device.createGraphicsPipeline({
            .layout = *graphicsLayout,
            .vertexShader = *vertexModule,
            .pixelShader = *pixelModule,
            .cullMode = rachis::CullMode::none,
            .colorTargets = colorTargets,
            .depthStencil =
                {
                    .format = rachis::Format::d16Unorm,
                    .depthTestEnabled = true,
                    .depthWriteEnabled = true,
                    .depthCompare = rachis::CompareOperation::less,
                },
            .label = "Portable D16 pipeline",
        });
        INFO("createGraphicsPipeline: " << (pipeline ? std::string{} : pipeline.error().message));
        REQUIRE(pipeline.has_value());

        auto color = device.createTexture({
            .width = textureSize,
            .height = textureSize,
            .format = rachis::Format::rgba8Unorm,
            .usage = rachis::TextureUsage::renderTarget,
        });
        auto depth = device.createTexture({
            .width = textureSize,
            .height = textureSize,
            .format = rachis::Format::d16Unorm,
            .usage =
                rachis::TextureUsage::depthStencil | rachis::TextureUsage::sampled | rachis::TextureUsage::copySource,
            .label = "Portable D16 depth",
        });
        REQUIRE(color.has_value());
        INFO("createTexture: " << (depth ? std::string{} : depth.error().message));
        REQUIRE(depth.has_value());
        auto colorView = device.createTextureView({.texture = *color, .usage = rachis::TextureViewUsage::renderTarget});
        auto depthView = device.createTextureView({
            .texture = *depth,
            .usage = rachis::TextureViewUsage::depthStencil,
            .aspect = rachis::TextureAspect::depth,
        });
        auto sampledView = device.createTextureView({
            .texture = *depth,
            .usage = rachis::TextureViewUsage::sampled,
            .aspect = rachis::TextureAspect::depth,
        });
        REQUIRE(colorView.has_value());
        REQUIRE(depthView.has_value());
        INFO("sampled view: " << (sampledView ? std::string{} : sampledView.error().message));
        REQUIRE(sampledView.has_value());

        const rachis::Extent3D extent{textureSize, textureSize, 1};
        auto layout = device.queryTextureTransferLayout(
            *depth, {.textureSubresource = {.aspect = rachis::TextureAspect::depth}, .extent = extent});
        REQUIRE(layout.has_value());
        CHECK(layout->rowDataSize == textureSize * sizeof(std::uint16_t));
        CHECK(layout->rowCount == textureSize);
        auto depthReadback = device.createBuffer({
            .size = layout->requiredBufferSize,
            .usage = rachis::BufferUsage::copyDestination,
            .memoryType = rachis::MemoryType::readback,
        });
        REQUIRE(depthReadback.has_value());

        std::optional<TexelReader> reader;
        reader.emplace(device, api);
        constexpr float clearedDepth = 0.75F;
        constexpr float drawnDepth = 0.25F;
        auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
        REQUIRE(command.has_value());
        const std::array toAttachments{
            textureTransition(*color,
                              rachis::PipelineStage::all,
                              rachis::Access::none,
                              rachis::TextureLayout::undefined,
                              rachis::PipelineStage::renderTarget,
                              rachis::Access::renderTarget,
                              rachis::TextureLayout::renderTarget),
            textureTransition(*depth,
                              rachis::PipelineStage::all,
                              rachis::Access::none,
                              rachis::TextureLayout::undefined,
                              rachis::PipelineStage::depthStencil,
                              rachis::Access::depthStencilWrite,
                              rachis::TextureLayout::depthStencilWrite,
                              rachis::TextureAspect::depth),
        };
        REQUIRE(device.resourceBarriers(*command, {.textureBarriers = toAttachments}).has_value());
        const std::array colorAttachments{
            rachis::ColorAttachment{
                .view = *colorView,
                .loadOperation = rachis::LoadOperation::clear,
                .storeOperation = rachis::StoreOperation::discard,
            },
        };
        REQUIRE(device
                    .beginRendering(*command,
                                    {
                                        .colorAttachments = colorAttachments,
                                        .depthStencilAttachment =
                                            rachis::DepthStencilAttachment{
                                                .view = *depthView,
                                                .depthLoadOperation = rachis::LoadOperation::clear,
                                                .depthStoreOperation = rachis::StoreOperation::store,
                                                .depthClearValue = clearedDepth,
                                            },
                                    })
                    .has_value());
        REQUIRE(device
                    .setViewport(*command,
                                 {.width = static_cast<float>(textureSize), .height = static_cast<float>(textureSize)})
                    .has_value());
        REQUIRE(device.setScissor(*command, {.width = textureSize, .height = textureSize}).has_value());
        REQUIRE(device.bindGraphicsPipeline(*command, *pipeline).has_value());
        REQUIRE(device.draw(*command, 6).has_value());
        REQUIRE(device.draw(*command, 6, 1, 6, 0).has_value());
        REQUIRE(device.endRendering(*command).has_value());
        REQUIRE(device
                    .textureBarrier(*command,
                                    textureTransition(*depth,
                                                      rachis::PipelineStage::depthStencil,
                                                      rachis::Access::depthStencilWrite,
                                                      rachis::TextureLayout::depthStencilWrite,
                                                      rachis::PipelineStage::computeShader,
                                                      rachis::Access::shaderResource,
                                                      rachis::TextureLayout::shaderResource,
                                                      rachis::TextureAspect::depth))
                    .has_value());
        reader->record(*command, *sampledView);
        REQUIRE(device
                    .textureBarrier(*command,
                                    textureTransition(*depth,
                                                      rachis::PipelineStage::computeShader,
                                                      rachis::Access::shaderResource,
                                                      rachis::TextureLayout::shaderResource,
                                                      rachis::PipelineStage::copy,
                                                      rachis::Access::copySource,
                                                      rachis::TextureLayout::copySource,
                                                      rachis::TextureAspect::depth))
                    .has_value());
        REQUIRE(device
                    .copyTextureToBuffer(*command,
                                         {
                                             .buffer = *depthReadback,
                                             .bytesPerRow = layout->bytesPerRow,
                                             .rowsPerImage = layout->rowsPerImage,
                                             .texture = *depth,
                                             .textureSubresource = {.aspect = rachis::TextureAspect::depth},
                                             .extent = extent,
                                         })
                    .has_value());
        auto submitted = device.submit(std::move(*command));
        REQUIRE(submitted.has_value());
        REQUIRE(device.wait(*submitted).has_value());

        const auto expectedAt = [&](std::uint32_t x) { return x < textureSize / 2 ? drawnDepth : clearedDepth; };
        const auto sampled = reader->texels();
        reader.reset();
        std::vector<std::byte> copied(static_cast<std::size_t>(layout->requiredBufferSize));
        REQUIRE(device.readBuffer(*depthReadback, 0, copied).has_value());
        std::uint32_t sampledMismatches = 0;
        std::uint32_t copiedMismatches = 0;
        for (std::uint32_t y = 0; y < textureSize; ++y)
        {
            for (std::uint32_t x = 0; x < textureSize; ++x)
            {
                const float expected = expectedAt(x);
                const float sampledDepth = sampled[(y * textureSize + x) * 4];
                if (!(std::abs(sampledDepth - expected) <= 2.0F / 65535.0F))
                {
                    UNSCOPED_INFO("sampled (" << x << ", " << y << "): " << sampledDepth << " != " << expected);
                    ++sampledMismatches;
                }
                std::uint16_t raw = 0;
                std::memcpy(&raw,
                            copied.data() + static_cast<std::size_t>(y) * layout->bytesPerRow +
                                static_cast<std::size_t>(x) * sizeof(raw),
                            sizeof(raw));
                const auto expectedRaw = std::lround(expected * 65535.0F);
                if (std::abs(static_cast<long>(raw) - expectedRaw) > 1)
                {
                    UNSCOPED_INFO("copied (" << x << ", " << y << "): " << raw << " != " << expectedRaw);
                    ++copiedMismatches;
                }
            }
        }
        CHECK(sampledMismatches == 0U);
        CHECK(copiedMismatches == 0U);

        REQUIRE(device.destroyBuffer(*depthReadback).has_value());
        REQUIRE(device.destroyTextureView(*sampledView).has_value());
        REQUIRE(device.destroyTextureView(*depthView).has_value());
        REQUIRE(device.destroyTextureView(*colorView).has_value());
        REQUIRE(device.destroyTexture(*depth).has_value());
        REQUIRE(device.destroyTexture(*color).has_value());
        REQUIRE(device.destroyPipeline(*pipeline).has_value());
        REQUIRE(device.destroyPipelineLayout(*graphicsLayout).has_value());
        REQUIRE(device.destroyShaderModule(*pixelModule).has_value());
        REQUIRE(device.destroyShaderModule(*vertexModule).has_value());
        const auto counts = device.diagnosticCounts();
        CHECK(counts.errors == 0);
        CHECK(counts.corruptions == 0);
    }
}

TEST_CASE("Portable shaders read individual color and depth samples from multisampled textures",
          RACHIS_FORMAT_CONTRACT_TAGS "[msaa]")
{
    namespace ms = rachis_shaders::reflection::MultisampleLoad;
    namespace array = rachis_shaders::reflection::MultisampleArrayLoad;
    using namespace rachis;
    for (const auto& backend : portableBackends())
    {
        CAPTURE(backend.name);
        auto created = createDeviceOrSkip(backend);
        if (!created)
        {
            continue;
        }
        auto& device = *created;
        for (const bool layered : {false, true})
        {
            const auto api = backend.desc.backend;
            TexelReader reader(device,
                               layered ? array::moduleDesc(api) : ms::moduleDesc(api),
                               layered ? array::bindingLayout(api, 0) : ms::bindingLayout(api, 0));
            for (const bool depth : {false, true})
            {
                CAPTURE(layered, depth);
                const auto format = depth ? Format::d32Float : Format::rgba8Unorm;
                const auto aspect = depth ? TextureAspect::depth : TextureAspect::color;
                const auto dimension = layered ? TextureViewDimension::texture2DArray : TextureViewDimension::texture2D;
                const auto stage = depth ? PipelineStage::depthStencil : PipelineStage::renderTarget;
                const auto access = depth ? Access::depthStencilWrite : Access::renderTarget;
                const auto layout = depth ? TextureLayout::depthStencilWrite : TextureLayout::renderTarget;
                const auto attachmentUsage = depth ? TextureUsage::depthStencil : TextureUsage::renderTarget;
                const auto texture = device.createTexture({.width = textureSize,
                                                           .height = textureSize,
                                                           .depthOrArrayLayers = layered ? 2U : 1U,
                                                           .sampleCount = 4,
                                                           .format = format,
                                                           .usage = attachmentUsage | TextureUsage::sampled});
                INFO("createTexture: " << (texture ? std::string{} : texture.error().message));
                REQUIRE(texture);
                const auto attachment = device.createTextureView(
                    {.texture = *texture,
                     .usage = depth ? TextureViewUsage::depthStencil : TextureViewUsage::renderTarget,
                     .dimension = dimension,
                     .aspect = aspect,
                     .firstArrayLayer = layered ? 1U : 0U,
                     .arrayLayerCount = 1});
                const auto sampled = device.createTextureView({.texture = *texture,
                                                               .usage = TextureViewUsage::sampled,
                                                               .dimension = dimension,
                                                               .aspect = aspect});
                REQUIRE(attachment);
                REQUIRE(sampled);
                auto cmd = test::acquireCommandBuffer(device, QueueType::graphics);
                REQUIRE(cmd);
                REQUIRE(device.textureBarrier(*cmd,
                                              textureTransition(*texture,
                                                                PipelineStage::all,
                                                                Access::none,
                                                                TextureLayout::undefined,
                                                                stage,
                                                                access,
                                                                layout,
                                                                aspect)));
                if (depth)
                {
                    REQUIRE(device.beginRendering(
                        *cmd,
                        {.depthStencilAttachment = DepthStencilAttachment{.view = *attachment,
                                                                          .depthLoadOperation = LoadOperation::clear,
                                                                          .depthClearValue = 0.5F}}));
                }
                else
                {
                    const std::array colors{ColorAttachment{.view = *attachment,
                                                            .loadOperation = LoadOperation::clear,
                                                            .clearValue = {1.0F, 0.0F, 0.0F, 1.0F}}};
                    REQUIRE(device.beginRendering(*cmd, {.colorAttachments = colors}));
                }
                REQUIRE(device.endRendering(*cmd));
                REQUIRE(device.textureBarrier(*cmd,
                                              textureTransition(*texture,
                                                                stage,
                                                                access,
                                                                layout,
                                                                PipelineStage::computeShader,
                                                                Access::shaderResource,
                                                                TextureLayout::shaderResource,
                                                                aspect)));
                reader.record(*cmd, *sampled);
                const auto submitted = device.submit(std::move(*cmd));
                REQUIRE(submitted);
                REQUIRE(device.wait(*submitted));
                const auto result = reader.texels();
                for (std::size_t pixel = 0; pixel < texelCount; ++pixel)
                {
                    REQUIRE(result[pixel * 4] == (depth ? 0.5F : 1.0F));
                }
                REQUIRE(device.destroyTextureView(*attachment));
                REQUIRE(device.destroyTextureView(*sampled));
                REQUIRE(device.destroyTexture(*texture));
            }
        }
        CHECK(device.diagnosticCounts().errors == 0);
    }
}

TEST_CASE("Multisampled texture bindings accept only views of multisampled textures",
          RACHIS_FORMAT_CONTRACT_TAGS "[msaa]")
{
    namespace ms = rachis_shaders::reflection::MultisampleLoad;
    using namespace rachis;
    for (const auto& backend : portableBackends())
    {
        CAPTURE(backend.name);
        auto created = createDeviceOrSkip(backend);
        if (!created)
        {
            continue;
        }
        auto& device = *created;
        const auto api = backend.desc.backend;

        // The reflected interface and the generated layout use the dedicated binding type.
        const auto msDesc = ms::moduleDesc(api, "Multisample load");
        REQUIRE(msDesc.shaderInterface.bindings.size() == 2U);
        CHECK(msDesc.shaderInterface.bindings[0].type == ShaderResourceType::multisampledTexture);
        CHECK(ms::bindingLayout(api, 0)[0].type == BindingType::multisampledTexture);
        const auto texelDesc = texelLoad::moduleDesc(api, "Texel load");
        REQUIRE_FALSE(texelDesc.shaderInterface.bindings.empty());
        CHECK(texelDesc.shaderInterface.bindings[0].type == ShaderResourceType::sampledTexture);

        // Pipelines accept only the binding type the shader declares.
        const auto msModule = device.createShaderModule(msDesc);
        const auto texelModule = device.createShaderModule(texelDesc);
        REQUIRE(msModule);
        REQUIRE(texelModule);
        const auto pipelineResult = [&](ShaderModuleHandle module, BindingType textureType) {
            const std::array entries{
                BindingLayoutEntry{.binding = 0, .type = textureType, .visibility = ShaderStage::compute},
                BindingLayoutEntry{
                    .binding = 1, .type = BindingType::storageBuffer, .visibility = ShaderStage::compute},
            };
            auto layout = device.createBindingLayout({.entries = entries});
            REQUIRE(layout);
            const std::array layouts{*layout};
            auto pipelineLayout = device.createPipelineLayout({.bindingLayouts = layouts});
            REQUIRE(pipelineLayout);
            auto pipeline = device.createComputePipeline({.layout = *pipelineLayout, .computeShader = module});
            const auto code = pipeline ? std::optional<ErrorCode>{} : std::optional{pipeline.error().code};
            if (pipeline)
            {
                REQUIRE(device.destroyPipeline(*pipeline));
            }
            REQUIRE(device.destroyPipelineLayout(*pipelineLayout));
            REQUIRE(device.destroyBindingLayout(*layout));
            return code;
        };
        CHECK_FALSE(pipelineResult(*msModule, BindingType::multisampledTexture).has_value());
        CHECK(pipelineResult(*msModule, BindingType::sampledTexture).has_value());
        CHECK_FALSE(pipelineResult(*texelModule, BindingType::sampledTexture).has_value());
        CHECK(pipelineResult(*texelModule, BindingType::multisampledTexture).has_value());
        REQUIRE(device.destroyShaderModule(*texelModule));
        REQUIRE(device.destroyShaderModule(*msModule));

        // FormatFeature::multisampleLoad reports exactly which formats create sampled multisampled textures.
        for (const auto format : {Format::rgba8Unorm,
                                  Format::rgba16Float,
                                  Format::r32Float,
                                  Format::rgba32Float,
                                  Format::r32Uint,
                                  Format::d16Unorm,
                                  Format::d32Float,
                                  Format::d24UnormS8Uint,
                                  Format::d32FloatS8Uint})
        {
            CAPTURE(format);
            const auto properties = device.queryFormatProperties(format);
            const bool depth = hasAny(properties.features, FormatFeature::depthStencilAttachment);
            const auto attachment = depth ? FormatFeature::depthStencilAttachment : FormatFeature::colorAttachment;
            std::uint32_t sampleCount = 0;
            for (const auto count : {8U, 4U, 2U})
            {
                if (sampleCount == 0 && supportsSampleCount(properties.sampleCounts, count))
                {
                    sampleCount = count;
                }
            }
            if (sampleCount == 0 || !hasAny(properties.features, attachment))
            {
                CHECK_FALSE(hasAny(properties.features, FormatFeature::multisampleLoad));
                continue;
            }
            CAPTURE(sampleCount);
            const auto texture = device.createTexture(
                {.width = 4,
                 .height = 4,
                 .sampleCount = sampleCount,
                 .format = format,
                 .usage = (depth ? TextureUsage::depthStencil : TextureUsage::renderTarget) | TextureUsage::sampled});
            INFO("createTexture: " << (texture ? std::string{} : texture.error().message));
            CHECK(texture.has_value() == hasAny(properties.features, FormatFeature::multisampleLoad));
            if (texture)
            {
                REQUIRE(device.destroyTexture(*texture));
            }
            else
            {
                CHECK(texture.error().code == ErrorCode::unsupported);
            }
        }

        const auto msProperties = device.queryFormatProperties(Format::rgba8Unorm);
        if (!hasAny(msProperties.features, FormatFeature::multisampleLoad) ||
            !supportsSampleCount(msProperties.sampleCounts, 4))
        {
            continue;
        }
        const auto multisampled = device.createTexture({.width = textureSize,
                                                        .height = textureSize,
                                                        .depthOrArrayLayers = 2,
                                                        .sampleCount = 4,
                                                        .format = Format::rgba8Unorm,
                                                        .usage = TextureUsage::renderTarget | TextureUsage::sampled});
        const auto singleSampled = device.createTexture({.width = textureSize,
                                                         .height = textureSize,
                                                         .format = Format::rgba8Unorm,
                                                         .usage = TextureUsage::sampled});
        REQUIRE(multisampled);
        REQUIRE(singleSampled);
        const auto msView = device.createTextureView({.texture = *multisampled,
                                                      .usage = TextureViewUsage::sampled,
                                                      .dimension = TextureViewDimension::texture2D});
        const auto msArrayView = device.createTextureView({.texture = *multisampled,
                                                           .usage = TextureViewUsage::sampled,
                                                           .dimension = TextureViewDimension::texture2DArray});
        const auto singleView = device.createTextureView({.texture = *singleSampled,
                                                          .usage = TextureViewUsage::sampled,
                                                          .dimension = TextureViewDimension::texture2D});
        REQUIRE(msView);
        REQUIRE(msArrayView);
        REQUIRE(singleView);

        // Multisampled textures have only 2D and 2D-array views, and no storage views.
        const auto cubeView = device.createTextureView(
            {.texture = *multisampled, .usage = TextureViewUsage::sampled, .dimension = TextureViewDimension::cube});
        REQUIRE_FALSE(cubeView);
        CHECK(cubeView.error().code == ErrorCode::invalidArgument);
        const auto storageView = device.createTextureView({.texture = *multisampled,
                                                           .usage = TextureViewUsage::storage,
                                                           .dimension = TextureViewDimension::texture2D});
        REQUIRE_FALSE(storageView);
        CHECK(storageView.error().code == ErrorCode::invalidArgument);

        const std::array entries{
            BindingLayoutEntry{
                .binding = 0, .type = BindingType::multisampledTexture, .visibility = ShaderStage::compute},
            BindingLayoutEntry{.binding = 1, .type = BindingType::sampledTexture, .visibility = ShaderStage::compute},
        };
        const auto layout = device.createBindingLayout({.entries = entries, .label = "Multisampled bindings"});
        REQUIRE(layout);
        const std::array poolSizes{BindingPoolSize{BindingType::multisampledTexture, 2},
                                   BindingPoolSize{BindingType::sampledTexture, 2}};
        const auto pool = device.createBindingPool({.maxBindingSets = 2, .sizes = poolSizes});
        REQUIRE(pool);
        const auto bindingSetResult = [&](TextureViewHandle multisampledSlot, TextureViewHandle sampledSlot) {
            const std::array writes{BindingWrite{.binding = 0, .resource = multisampledSlot},
                                    BindingWrite{.binding = 1, .resource = sampledSlot}};
            auto set = device.createBindingSet({.layout = *layout, .writes = writes, .pool = *pool});
            UNSCOPED_INFO("createBindingSet: " << (set ? std::string{} : set.error().message));
            const auto code = set ? std::optional<ErrorCode>{} : std::optional{set.error().code};
            if (set)
            {
                REQUIRE(device.destroyBindingSet(*set));
            }
            return code;
        };
        CHECK_FALSE(bindingSetResult(*msView, *singleView).has_value());
        CHECK_FALSE(bindingSetResult(*msArrayView, *singleView).has_value());
        CHECK(bindingSetResult(*singleView, *singleView) == ErrorCode::invalidArgument);
        CHECK(bindingSetResult(*msView, *msView) == ErrorCode::invalidArgument);
        CHECK(bindingSetResult(*singleView, *msView) == ErrorCode::invalidArgument);

        REQUIRE(device.destroyBindingPool(*pool));
        REQUIRE(device.destroyBindingLayout(*layout));
        REQUIRE(device.destroyTextureView(*singleView));
        REQUIRE(device.destroyTextureView(*msArrayView));
        REQUIRE(device.destroyTextureView(*msView));
        REQUIRE(device.destroyTexture(*singleSampled));
        REQUIRE(device.destroyTexture(*multisampled));
        CHECK(device.diagnosticCounts().errors == 0);
    }
}
