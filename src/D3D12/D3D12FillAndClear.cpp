#include "D3D12/D3D12ResourceInternal.h"

#include "D3D12/D3D12Binding.h"
#include "D3D12/D3D12View.h"
#include "Internal/FillAndClearValidation.h"

#include <bit>

namespace rachis::d3d12
{

    using namespace resource_detail;

    namespace
    {

        inline constexpr std::uint64_t maxTypedBufferClearElements = std::uint64_t{1}
                                                                     << D3D12_REQ_BUFFER_RESOURCE_TEXEL_COUNT_2_TO_EXP;

        [[nodiscard]] Status retainClearDependencies(const QueueManager& queues,
                                                     detail::BackendCommandBuffer& commandBuffer,
                                                     std::span<const QueueManager::ResourceRetention> resources,
                                                     std::span<const std::shared_ptr<SwapchainImageLeaseState>> leases,
                                                     const std::optional<SparseBindingSnapshot>& sparseSnapshot)
        {
            std::vector<QueueManager::ResourceRetention> dependencies(resources.begin(), resources.end());
            std::array<TimelinePoint, 1> sparseDependencies{};
            std::size_t sparseDependencyCount = 0;
            if (sparseSnapshot.has_value())
            {
                dependencies.push_back(QueueManager::ResourceRetention{
                    .owner = sparseSnapshot->owner,
                    .internal = true,
                    .sparseLeases = {&sparseSnapshot->owner, 1},
                });
                if (sparseSnapshot->publication.isValid())
                {
                    sparseDependencies[sparseDependencyCount++] = sparseSnapshot->publication;
                }
            }
            return queues.retainCommandDependencies(
                commandBuffer, dependencies, leases, std::span{sparseDependencies}.first(sparseDependencyCount));
        }

        [[nodiscard]] std::uint64_t typedBufferClearElementLimit() noexcept
        {
            const auto forced = test::bufferFillChunkElementLimit().load(std::memory_order_relaxed);
            return forced == 0 ? maxTypedBufferClearElements : (std::min)(forced, maxTypedBufferClearElements);
        }

        void recordFillChunkBarrier(ID3D12GraphicsCommandList& commandList,
                                    ID3D12GraphicsCommandList7* enhanced,
                                    ID3D12Resource& resource) noexcept
        {
            if (enhanced != nullptr)
            {
                const D3D12_BUFFER_BARRIER barrier{
                    .SyncBefore = D3D12_BARRIER_SYNC_CLEAR_UNORDERED_ACCESS_VIEW,
                    .SyncAfter = D3D12_BARRIER_SYNC_CLEAR_UNORDERED_ACCESS_VIEW,
                    .AccessBefore = D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                    .AccessAfter = D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                    .pResource = &resource,
                    .Offset = 0,
                    .Size = UINT64_MAX,
                };
                const D3D12_BARRIER_GROUP group{
                    .Type = D3D12_BARRIER_TYPE_BUFFER,
                    .NumBarriers = 1,
                    .pBufferBarriers = &barrier,
                };
                enhanced->Barrier(1, &group);
            }
            else
            {
                const D3D12_RESOURCE_BARRIER barrier{
                    .Type = D3D12_RESOURCE_BARRIER_TYPE_UAV,
                    .Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE,
                    .UAV = {.pResource = &resource},
                };
                commandList.ResourceBarrier(1, &barrier);
            }
            test::noteBufferFillChunkBarrier();
        }

        void bindClearDescriptorHeaps(QueueManager& queues,
                                      detail::BackendCommandBuffer& commandBuffer,
                                      const BindingManager& bindings) noexcept
        {
            const auto heaps = bindings.nativeDescriptorHeaps();
            queues.bindDescriptorHeaps(commandBuffer, heaps.resources, heaps.samplers);
        }

        [[nodiscard]] TextureSubresourceRange storageViewSubresources(const TextureDesc& texture,
                                                                      const TextureViewDesc& view) noexcept
        {
            const bool layered = view.dimension == TextureViewDimension::texture1DArray ||
                                 view.dimension == TextureViewDimension::texture2DArray;
            return TextureSubresourceRange{
                .firstMipLevel = view.firstMipLevel,
                .mipLevelCount = 1,
                .firstArrayLayer = texture.dimension == TextureDimension::texture3D ? 0U : view.firstArrayLayer,
                .arrayLayerCount = layered ? view.arrayLayerCount : 1U,
                .aspect = TextureAspect::color,
            };
        }

        struct NormalizedClearRange final
        {
            float minimum = 0.0F;
            float maximum = 1.0F;
        };

        [[nodiscard]] constexpr std::optional<NormalizedClearRange> normalizedClearRange(DXGI_FORMAT format) noexcept
        {
            switch (format)
            {
            case DXGI_FORMAT_R8_UNORM:
            case DXGI_FORMAT_R8G8_UNORM:
            case DXGI_FORMAT_R8G8B8A8_UNORM:
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            case DXGI_FORMAT_R16_UNORM:
            case DXGI_FORMAT_R16G16_UNORM:
            case DXGI_FORMAT_R16G16B16A16_UNORM:
            case DXGI_FORMAT_R10G10B10A2_UNORM:
                return NormalizedClearRange{.minimum = 0.0F, .maximum = 1.0F};
            case DXGI_FORMAT_R8_SNORM:
            case DXGI_FORMAT_R8G8_SNORM:
            case DXGI_FORMAT_R8G8B8A8_SNORM:
            case DXGI_FORMAT_R16_SNORM:
            case DXGI_FORMAT_R16G16_SNORM:
            case DXGI_FORMAT_R16G16B16A16_SNORM:
                return NormalizedClearRange{.minimum = -1.0F, .maximum = 1.0F};
            default:
                return std::nullopt;
            }
        }

        [[nodiscard]] std::array<float, 4> nativeFloatClearValues(const detail::StorageTextureClearFormat& clearFormat,
                                                                  Format viewFormat,
                                                                  const StorageTextureClearValue& value) noexcept
        {
            const auto range = normalizedClearRange(format::view(viewFormat));
            std::array<float, 4> values{};
            for (std::uint32_t channel = 0; channel < clearFormat.channelCount && channel < values.size(); ++channel)
            {
                const float component = value.float32[channel];
                values[channel] = range ? std::clamp(component, range->minimum, range->maximum) : component;
            }
            return values;
        }

        [[nodiscard]] std::array<UINT, 4> nativeIntegerClearValues(const detail::StorageTextureClearFormat& clearFormat,
                                                                   const StorageTextureClearValue& value) noexcept
        {
            std::array<UINT, 4> values{};
            for (std::uint32_t channel = 0; channel < clearFormat.channelCount && channel < values.size(); ++channel)
            {
                switch (clearFormat.type)
                {
                case StorageTextureClearType::uint32:
                    values[channel] = value.uint32[channel];
                    break;
                case StorageTextureClearType::sint32:
                    values[channel] = std::bit_cast<std::uint32_t>(value.sint32[channel]);
                    break;
                case StorageTextureClearType::float32:
                    values[channel] = std::bit_cast<std::uint32_t>(value.float32[channel]);
                    break;
                }
            }
            return values;
        }

        [[nodiscard]] constexpr bool clearsFloatBits(const detail::StorageTextureClearFormat& clearFormat) noexcept
        {
            return clearFormat.type == StorageTextureClearType::float32 && clearFormat.channelBits == 32;
        }

        void noteStorageTextureClear(bool floatPath, std::span<const std::uint32_t, 4> bits) noexcept
        {
            auto& recorded = test::lastStorageTextureClear();
            recorded.floatPath = floatPath;
            std::ranges::copy(bits, recorded.bits.begin());
        }

    } // namespace

    Status ResourceManager::fillBuffer(QueueManager& queues,
                                       BindingManager& bindings,
                                       detail::BackendCommandBuffer& commandBuffer,
                                       BufferHandle buffer,
                                       std::uint64_t offset,
                                       std::uint64_t size,
                                       std::uint32_t value)
    {
        auto source = bufferBindingSource(buffer);
        if (!source)
        {
            return std::unexpected(std::move(source.error()));
        }
        auto range = detail::resolveBufferFillRange(source->desc, offset, size);
        if (!range)
        {
            return std::unexpected(std::move(range.error()));
        }
        auto commandList = queues.commandList(commandBuffer);
        if (!commandList)
        {
            return std::unexpected(std::move(commandList.error()));
        }
        auto sparseSnapshot = captureSparseBufferBinding(*source);
        if (!sparseSnapshot)
        {
            return std::unexpected(std::move(sparseSnapshot.error()));
        }

        const std::uint64_t firstElement = offset / detail::bufferFillAlignment;
        const std::uint64_t elementCount = *range / detail::bufferFillAlignment;
        const std::uint64_t chunkElements = typedBufferClearElementLimit();
        ID3D12GraphicsCommandList7* enhanced = nullptr;
        if (impl_->enhancedBarriers && elementCount > chunkElements)
        {
            auto prepared = queues.commandList7(commandBuffer);
            if (!prepared)
            {
                return std::unexpected(std::move(prepared.error()));
            }
            enhanced = *prepared;
        }
        std::vector<ClearResourceDescriptorPair> descriptors;
        std::vector<QueueManager::ResourceRetention> retentions{
            QueueManager::ResourceRetention{
                .owner = source->owner,
                .residency = source->residency,
            },
        };
        for (std::uint64_t cleared = 0; cleared < elementCount; cleared += chunkElements)
        {
            auto pair = bindings.allocateClearResourceDescriptors();
            if (!pair)
            {
                return std::unexpected(std::move(pair.error()));
            }
            D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
            view.Format = DXGI_FORMAT_R32_UINT;
            view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            view.Buffer.FirstElement = firstElement + cleared;
            view.Buffer.NumElements = static_cast<UINT>(std::min(elementCount - cleared, chunkElements));
            impl_->device->CreateUnorderedAccessView(
                source->resource, nullptr, &view, pair->shaderVisible->cpuHandle());
            impl_->device->CreateUnorderedAccessView(source->resource, nullptr, &view, pair->cpuVisible->handle());
            retentions.push_back(QueueManager::ResourceRetention{.owner = pair->shaderVisible, .internal = true});
            retentions.push_back(QueueManager::ResourceRetention{.owner = pair->cpuVisible, .internal = true});
            descriptors.push_back(std::move(*pair));
        }
        auto retained = retainClearDependencies(queues, commandBuffer, retentions, {}, *sparseSnapshot);
        if (!retained)
        {
            return retained;
        }

        bindClearDescriptorHeaps(queues, commandBuffer, bindings);
        const std::array values{value, value, value, value};
        for (const auto& pair : descriptors)
        {
            if (&pair != &descriptors.front())
            {
                recordFillChunkBarrier(**commandList, enhanced, *source->resource);
            }
            (*commandList)
                ->ClearUnorderedAccessViewUint(pair.shaderVisible->gpuHandle(),
                                               pair.cpuVisible->handle(),
                                               source->resource,
                                               values.data(),
                                               0,
                                               nullptr);
        }
        test::noteResourceCommandRecorded();
        return {};
    }

    Status ResourceManager::prepareUpscaleViews(QueueManager& queues,
                                                detail::BackendCommandBuffer& command,
                                                std::span<const NativeTextureView, 4> views,
                                                std::shared_ptr<void> feature)
    {
        auto recording = queues.legacyTextureStates(command);
        if (!recording)
            return std::unexpected(std::move(recording.error()));
        LegacyTextureStateInsertionGuard insertions(*recording);
        std::array<TextureLayoutUse, 4> uses{};
        std::array<QueueManager::ResourceRetention, 5> dependencies{};
        for (std::size_t i = 0; i < views.size(); ++i)
        {
            const auto& view = views[i];
            const auto texture = std::static_pointer_cast<TextureRecord>(view.texture.owner);
            const bool output = i == 3;
            auto use =
                prepareTextureLayoutUse(queues,
                                        command,
                                        *texture,
                                        {.mipLevelCount = 1, .arrayLayerCount = 1, .aspect = view.viewDesc.aspect},
                                        output ? TextureLayout::unorderedAccess : TextureLayout::shaderResource,
                                        output ? Access::unorderedAccess : Access::shaderResource,
                                        impl_->enhancedBarriers,
                                        "upscale");
            if (!use)
                return std::unexpected(std::move(use.error()));
            uses[i] = std::move(*use);
            dependencies[i] = {.owner = texture, .residency = view.texture.residency, .internal = true};
        }
        dependencies.back() = {.owner = std::move(feature), .internal = true};
        if (auto retained = queues.retainCommandDependencies(command, dependencies, {}, {}); !retained)
            return retained;
        for (const auto& use : uses)
            commitTextureLayoutUse(use);
        insertions.commit();
        return {};
    }

    Status ResourceManager::clearStorageTexture(QueueManager& queues,
                                                BindingManager& bindings,
                                                detail::BackendCommandBuffer& commandBuffer,
                                                const NativeTextureView& view,
                                                const StorageTextureClearValue& value)
    {
        const auto texture = std::static_pointer_cast<TextureRecord>(view.texture.owner);
        if (texture == nullptr || texture->resource.Get() != view.texture.resource)
        {
            return std::unexpected(Error{
                ErrorCode::invalidArgument,
                0,
                "The storage-texture clear view does not reference a live texture.",
            });
        }
        auto format = detail::validateStorageTextureClear(texture->desc, view.usage, view.viewDesc.format, value);
        if (!format)
        {
            return std::unexpected(std::move(format.error()));
        }
        auto layoutRecording = queues.legacyTextureStates(commandBuffer);
        if (!layoutRecording)
        {
            return std::unexpected(std::move(layoutRecording.error()));
        }
        LegacyTextureStateInsertionGuard insertions(*layoutRecording);
        auto layoutUse = prepareTextureLayoutUse(queues,
                                                 commandBuffer,
                                                 *texture,
                                                 storageViewSubresources(texture->desc, view.viewDesc),
                                                 TextureLayout::unorderedAccess,
                                                 Access::unorderedAccess,
                                                 impl_->enhancedBarriers,
                                                 "clearStorageTexture");
        if (!layoutUse)
        {
            return std::unexpected(std::move(layoutUse.error()));
        }
        auto commandList = queues.commandList(commandBuffer);
        if (!commandList)
        {
            return std::unexpected(std::move(commandList.error()));
        }
        auto shaderVisible = bindings.allocateResourceDescriptors(1);
        if (!shaderVisible)
        {
            return std::unexpected(std::move(shaderVisible.error()));
        }
        auto sparseSnapshot = captureSparseTextureBinding(view.texture);
        if (!sparseSnapshot)
        {
            return std::unexpected(std::move(sparseSnapshot.error()));
        }
        impl_->device->CopyDescriptorsSimple(
            1, (*shaderVisible)->cpuHandle(), view.descriptor, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        const std::array retentions{
            QueueManager::ResourceRetention{
                .owner = view.texture.owner,
                .residency = view.texture.residency,
            },
            QueueManager::ResourceRetention{.owner = view.owner},
            QueueManager::ResourceRetention{.owner = *shaderVisible, .internal = true},
        };
        const std::array swapchainLeases{view.texture.swapchainLease};
        auto retained = retainClearDependencies(queues, commandBuffer, retentions, swapchainLeases, *sparseSnapshot);
        if (!retained)
        {
            return retained;
        }

        bindClearDescriptorHeaps(queues, commandBuffer, bindings);
        if (format->type == StorageTextureClearType::float32 && !clearsFloatBits(*format))
        {
            const Format resolvedFormat =
                view.viewDesc.format == Format::unknown ? texture->desc.format : view.viewDesc.format;
            const auto values = nativeFloatClearValues(*format, resolvedFormat, value);
            (*commandList)
                ->ClearUnorderedAccessViewFloat(
                    (*shaderVisible)->gpuHandle(), view.descriptor, view.texture.resource, values.data(), 0, nullptr);
            const std::array bits{std::bit_cast<std::uint32_t>(values[0]),
                                  std::bit_cast<std::uint32_t>(values[1]),
                                  std::bit_cast<std::uint32_t>(values[2]),
                                  std::bit_cast<std::uint32_t>(values[3])};
            noteStorageTextureClear(true, bits);
        }
        else
        {
            const auto values = nativeIntegerClearValues(*format, value);
            (*commandList)
                ->ClearUnorderedAccessViewUint(
                    (*shaderVisible)->gpuHandle(), view.descriptor, view.texture.resource, values.data(), 0, nullptr);
            noteStorageTextureClear(false, values);
        }
        commitTextureLayoutUse(*layoutUse);
        insertions.commit();
        test::noteResourceCommandRecorded();
        return {};
    }

} // namespace rachis::d3d12
