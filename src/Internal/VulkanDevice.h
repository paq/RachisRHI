#pragma once

#include "Internal/BackendDevice.h"
#include "Internal/VulkanAcceleration.h"
#include "Internal/VulkanBindings.h"
#include "Internal/VulkanCommands.h"
#include "Internal/VulkanGraphics.h"
#include "Internal/VulkanImageUtilities.h"
#include "Internal/VulkanIndirectDispatch.h"
#include "Internal/VulkanPipelines.h"
#include "Internal/VulkanQueries.h"
#include "Internal/VulkanQueues.h"
#include "Internal/VulkanResources.h"
#include "Internal/VulkanRuntime.h"
#include "Internal/VulkanShaders.h"
#include "Internal/VulkanSwapchain.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <volk.h>

namespace rachis::detail
{
    class NgxUpscalers;
}

namespace rachis::vulkan
{

    class VulkanDevice final : public detail::BackendDevice
    {
    public:
        VulkanDevice(const VulkanDevice&) = delete;
        VulkanDevice& operator=(const VulkanDevice&) = delete;
        VulkanDevice(VulkanDevice&&) = delete;
        VulkanDevice& operator=(VulkanDevice&&) = delete;
        VulkanDevice(VulkanPhysicalDeviceRecord record,
                     VkDevice device,
                     VolkDeviceTable table,
                     VulkanQueueHandles queues,
                     DeviceCapabilities capabilities,
                     std::uint64_t deviceToken,
                     std::shared_ptr<VulkanInstanceInfo> sharedInstance = {}) noexcept;
        ~VulkanDevice() override;

        [[nodiscard]] Result<UpscalerRenderSizes> queryUpscalerRenderSizes(UpscalerQuality quality,
                                                                           UpscalerExtent output) const override;
        [[nodiscard]] Result<UpscalerHandle> createUpscaler(const UpscalerDesc&) override;
        [[nodiscard]] Status destroyUpscaler(UpscalerHandle) override;
        [[nodiscard]] Status upscale(detail::BackendCommandBuffer&, UpscalerHandle, const UpscaleDesc&) override;
        void initializeDlss(const DeviceDesc&);
        void adoptInstance(VulkanInstanceInfo instance) noexcept;
        [[nodiscard]] Result<SurfaceHandle> attachInstanceSurface(VkSurfaceKHR surface, const SurfaceDesc& desc);
        [[nodiscard]] Status initializeResources();

        [[nodiscard]] std::string_view backendName() const noexcept override
        {
            return "Vulkan";
        }
        [[nodiscard]] const AdapterInfo& adapterInfo() const noexcept override;
        [[nodiscard]] const DeviceCapabilities& capabilities() const noexcept override;
        [[nodiscard]] DeviceOperationalState operationalState() const noexcept override;
        [[nodiscard]] std::optional<Error> deviceLossError() const override;
        [[nodiscard]] Result<std::vector<MemoryBudget>> queryMemoryBudgets(std::uint32_t nodeIndex) const override;
        [[nodiscard]] Result<ResourceMemorySnapshot> captureResourceMemorySnapshot() const override;
        [[nodiscard]] Result<DeviceFaultReport> captureDeviceFaultReport() const override;
        [[nodiscard]] BackendAllocationSnapshot captureBackendAllocationSnapshot() const noexcept override;
        [[nodiscard]] FormatProperties queryFormatProperties(Format format) const noexcept override;
        [[nodiscard]] QueueProperties queueProperties(QueueType queueType) const noexcept override;
        [[nodiscard]] Result<QueueClockCalibration> calibrateQueueClock(QueueType queueType) const override;
        [[nodiscard]] DiagnosticCounts diagnosticCounts() const noexcept override;
        [[nodiscard]] BindingUpdateStatistics bindingUpdateStatistics() const noexcept override;
        [[nodiscard]] Result<TimelinePoint> submit(
            std::span<std::unique_ptr<detail::BackendCommandBuffer>> commandBuffers,
            std::span<const TimelinePoint> waits) override;
        [[nodiscard]] Result<SharedTimelinePoint> exportTimelinePoint(TimelinePoint point) override;
        [[nodiscard]] Result<TimelinePoint> enqueueSharedTimelineWait(QueueType queueType,
                                                                      SharedTimelinePointView point) override;
        [[nodiscard]] Result<TimelinePointStatus> queryTimelinePoint(TimelinePoint point) const override;
        [[nodiscard]] Result<TimelinePointStatus> wait(TimelinePoint point, std::chrono::nanoseconds timeout) override;
        [[nodiscard]] Status wait(TimelinePoint point) override;
        [[nodiscard]] Status waitIdle(QueueType queueType) override;
        [[nodiscard]] Status waitIdle() override;
        [[nodiscard]] std::uint64_t completedValue(QueueType queueType) const noexcept override;
        void collectGarbage() noexcept override;
        [[nodiscard]] Result<std::uint64_t> queryBufferDeviceAddress(BufferHandle buffer) const override;
        [[nodiscard]] Result<ResourceMemoryRequirements> queryBufferMemoryRequirements(
            const BufferDesc& desc) const override;
        [[nodiscard]] Result<ResourceHeapHandle> createResourceHeap(const ResourceHeapDesc& desc) override;
        [[nodiscard]] Status destroyResourceHeap(ResourceHeapHandle heap) override;
        [[nodiscard]] Result<BufferHandle> createBuffer(const BufferDesc& desc) override;
        [[nodiscard]] Result<AccelerationStructureBuildSizes> queryBottomLevelAccelerationStructureBuildSizes(
            const BottomLevelAccelerationStructureBuildInput& input) const override;
        [[nodiscard]] Result<AccelerationStructureBuildSizes> queryTopLevelAccelerationStructureBuildSizes(
            const TopLevelAccelerationStructureBuildInput& input) const override;
        [[nodiscard]] Result<AccelerationStructureHandle> createAccelerationStructure(
            const AccelerationStructureDesc& desc) override;
        [[nodiscard]] Status destroyAccelerationStructure(AccelerationStructureHandle accelerationStructure) override;
        [[nodiscard]] Status buildBottomLevelAccelerationStructure(
            detail::BackendCommandBuffer& commandBuffer,
            const BottomLevelAccelerationStructureBuildDesc& desc) override;
        [[nodiscard]] Status buildTopLevelAccelerationStructure(
            detail::BackendCommandBuffer& commandBuffer, const TopLevelAccelerationStructureBuildDesc& desc) override;
        [[nodiscard]] Status updateBottomLevelAccelerationStructure(
            detail::BackendCommandBuffer& commandBuffer,
            const BottomLevelAccelerationStructureUpdateDesc& desc) override;
        [[nodiscard]] Status updateTopLevelAccelerationStructure(
            detail::BackendCommandBuffer& commandBuffer, const TopLevelAccelerationStructureUpdateDesc& desc) override;
        [[nodiscard]] Status updateBottomLevelAccelerationStructureInPlace(
            detail::BackendCommandBuffer& commandBuffer,
            const BottomLevelAccelerationStructureInPlaceUpdateDesc& desc) override;
        [[nodiscard]] Status updateTopLevelAccelerationStructureInPlace(
            detail::BackendCommandBuffer& commandBuffer,
            const TopLevelAccelerationStructureInPlaceUpdateDesc& desc) override;
        [[nodiscard]] Result<AccelerationStructureInstanceLayout> queryAccelerationStructureInstanceLayout()
            const override;
        [[nodiscard]] Result<std::uint64_t> queryAccelerationStructureReference(
            AccelerationStructureHandle bottomLevel) const override;
        [[nodiscard]] Status buildTopLevelAccelerationStructureFromBuffer(
            detail::BackendCommandBuffer& commandBuffer,
            const TopLevelAccelerationStructureBufferBuildDesc& desc) override;
        [[nodiscard]] Status updateTopLevelAccelerationStructureFromBuffer(
            detail::BackendCommandBuffer& commandBuffer,
            const TopLevelAccelerationStructureBufferUpdateDesc& desc) override;
        [[nodiscard]] Status updateTopLevelAccelerationStructureInPlaceFromBuffer(
            detail::BackendCommandBuffer& commandBuffer,
            const TopLevelAccelerationStructureBufferInPlaceUpdateDesc& desc) override;
        [[nodiscard]] Status compactAccelerationStructure(detail::BackendCommandBuffer& commandBuffer,
                                                          const AccelerationStructureCompactionDesc& desc) override;
        [[nodiscard]] Result<BufferHandle> createSharedBuffer(const BufferDesc& desc) override;
        [[nodiscard]] Result<SharedHandle> exportSharedBuffer(BufferHandle buffer) override;
        [[nodiscard]] Result<BufferHandle> importSharedBuffer(SharedHandleView handle, const BufferDesc& desc) override;
        [[nodiscard]] Result<BufferHandle> createPlacedBuffer(const ResourcePlacement& placement,
                                                              const BufferDesc& desc) override;
        [[nodiscard]] Status destroyBuffer(BufferHandle buffer) override;
        [[nodiscard]] Result<MappedMemory> mapBuffer(BufferHandle buffer,
                                                     std::uint64_t offset,
                                                     std::uint64_t size) override;
        [[nodiscard]] Status unmapBuffer(BufferHandle buffer, std::uint64_t offset, std::uint64_t size) override;
        [[nodiscard]] Status flushMappedMemoryRanges(BufferHandle buffer,
                                                     std::span<const MappedMemoryRange> ranges) override;
        [[nodiscard]] Status invalidateMappedMemoryRanges(BufferHandle buffer,
                                                          std::span<const MappedMemoryRange> ranges) override;
        [[nodiscard]] Status writeBuffer(BufferHandle buffer,
                                         std::uint64_t offset,
                                         std::span<const std::byte> data) override;
        [[nodiscard]] Status readTextureData(TextureHandle texture, std::span<std::byte> destination) override;
        [[nodiscard]] Status readBuffer(BufferHandle buffer,
                                        std::uint64_t offset,
                                        std::span<std::byte> destination) override;
        [[nodiscard]] Result<ResourceMemoryRequirements> queryTextureMemoryRequirements(
            const TextureDesc& desc) const override;
        [[nodiscard]] Result<TextureHandle> createTexture(const TextureDesc& desc) override;
        [[nodiscard]] Result<TextureHandle> createTextureWithData(const TextureDesc& desc,
                                                                  std::span<const std::byte> data,
                                                                  HostImageMemory memory) override;
        [[nodiscard]] Result<TextureHandle> createSharedTexture(const TextureDesc& desc) override;
        [[nodiscard]] Result<SharedHandle> exportSharedTexture(TextureHandle texture) override;
        [[nodiscard]] Result<TextureHandle> importSharedTexture(SharedHandleView handle,
                                                                const TextureDesc& desc) override;
        [[nodiscard]] Result<TextureHandle> createPlacedTexture(const ResourcePlacement& placement,
                                                                const TextureDesc& desc) override;
        [[nodiscard]] Status destroyTexture(TextureHandle texture) override;
        [[nodiscard]] Result<TextureViewHandle> createTextureView(const TextureViewDesc& desc) override;
        [[nodiscard]] Status destroyTextureView(TextureViewHandle view) override;
        [[nodiscard]] Result<SamplerHandle> createSampler(const SamplerDesc& desc) override;
        [[nodiscard]] Status destroySampler(SamplerHandle sampler) override;
        [[nodiscard]] Result<CommandPoolHandle> createCommandPool(const CommandPoolDesc& desc) override;
        [[nodiscard]] Status destroyCommandPool(CommandPoolHandle commandPool) override;
        [[nodiscard]] Status resetCommandPool(CommandPoolHandle commandPool) override;
        [[nodiscard]] Result<std::unique_ptr<detail::BackendCommandBuffer>> acquireCommandBuffer(
            CommandPoolHandle commandPool) override;
        [[nodiscard]] Status resetCommandBuffer(detail::BackendCommandBuffer& commandBuffer) override;
        [[nodiscard]] Status beginDebugGroup(detail::BackendCommandBuffer& commandBuffer,
                                             const DebugMarkerDesc& desc) override;
        [[nodiscard]] Status endDebugGroup(detail::BackendCommandBuffer& commandBuffer) override;
        [[nodiscard]] Status insertDebugMarker(detail::BackendCommandBuffer& commandBuffer,
                                               const DebugMarkerDesc& desc) override;
        [[nodiscard]] Status bufferBarrier(detail::BackendCommandBuffer& commandBuffer,
                                           const BufferBarrier& barrier) override;
        [[nodiscard]] Status activateBufferAlias(detail::BackendCommandBuffer& commandBuffer,
                                                 const BufferAliasActivation& activation) override;
        [[nodiscard]] Status textureBarrier(detail::BackendCommandBuffer& commandBuffer,
                                            const TextureBarrier& barrier) override;
        [[nodiscard]] Status activateTextureAlias(detail::BackendCommandBuffer& commandBuffer,
                                                  const TextureAliasActivation& activation) override;
        [[nodiscard]] Status resourceBarriers(detail::BackendCommandBuffer& commandBuffer,
                                              const ResourceBarrierBatch& barriers) override;
        [[nodiscard]] Status copyBufferRegions(detail::BackendCommandBuffer& commandBuffer,
                                               BufferHandle source,
                                               BufferHandle destination,
                                               std::span<const BufferCopyRegion> regions) override;
        [[nodiscard]] Status fillBuffer(detail::BackendCommandBuffer& commandBuffer,
                                        BufferHandle buffer,
                                        std::uint64_t offset,
                                        std::uint64_t size,
                                        std::uint32_t value) override;
        [[nodiscard]] Result<TextureTransferLayout> queryTextureTransferLayout(
            TextureHandle texture, const BufferTextureCopyRegion& region) const override;
        [[nodiscard]] Status copyBufferToTextureRegions(detail::BackendCommandBuffer& commandBuffer,
                                                        BufferHandle source,
                                                        TextureHandle destination,
                                                        std::span<const BufferTextureCopyRegion> regions) override;
        [[nodiscard]] Status copyTextureToBufferRegions(detail::BackendCommandBuffer& commandBuffer,
                                                        TextureHandle source,
                                                        BufferHandle destination,
                                                        std::span<const BufferTextureCopyRegion> regions) override;
        [[nodiscard]] Status copyTextureRegions(detail::BackendCommandBuffer& commandBuffer,
                                                TextureHandle source,
                                                TextureHandle destination,
                                                std::span<const TextureCopyRegion> regions) override;
        [[nodiscard]] Status clearTexture(detail::BackendCommandBuffer&,
                                          TextureHandle,
                                          const TextureSubresourceRange&,
                                          const TextureClearValue&) override;
        [[nodiscard]] Status clearStorageTexture(detail::BackendCommandBuffer& commandBuffer,
                                                 TextureViewHandle view,
                                                 const StorageTextureClearValue& value) override;
        [[nodiscard]] Status resolveTexture(detail::BackendCommandBuffer& commandBuffer,
                                            const TextureResolve& resolve) override;
        [[nodiscard]] Status generateMipmaps(detail::BackendCommandBuffer& commandBuffer,
                                             const TextureMipmapGeneration& generation) override;
        [[nodiscard]] Result<BindingLayoutHandle> createBindingLayout(const BindingLayoutDesc& desc) override;
        [[nodiscard]] Status destroyBindingLayout(BindingLayoutHandle layout) override;
        [[nodiscard]] Result<BindingPoolHandle> createBindingPool(const BindingPoolDesc& desc) override;
        [[nodiscard]] Status destroyBindingPool(BindingPoolHandle pool) override;
        [[nodiscard]] Result<BindingSetHandle> createBindingSet(const BindingSetDesc& desc) override;
        [[nodiscard]] Status updateBindingSet(BindingSetHandle set, std::span<const BindingWrite> writes) override;
        [[nodiscard]] Status destroyBindingSet(BindingSetHandle set) override;
        [[nodiscard]] Result<ShaderLibraryHandle> createShaderLibrary(const ShaderLibraryDesc& desc) override;
        [[nodiscard]] Status destroyShaderLibrary(ShaderLibraryHandle shaderLibrary) override;
        [[nodiscard]] Result<ShaderModuleHandle> createShaderModule(const ShaderModuleDesc& desc) override;
        [[nodiscard]] Result<ShaderInterfaceSnapshot> shaderModuleInterface(
            ShaderModuleHandle shaderModule) const override;
        [[nodiscard]] Status destroyShaderModule(ShaderModuleHandle shaderModule) override;
        [[nodiscard]] Result<PipelineLayoutHandle> createPipelineLayout(const PipelineLayoutDesc& desc) override;
        [[nodiscard]] Status destroyPipelineLayout(PipelineLayoutHandle pipelineLayout) override;
        [[nodiscard]] Result<PipelineCacheHandle> createPipelineCache(const PipelineCacheDesc& desc) override;
        [[nodiscard]] Status destroyPipelineCache(PipelineCacheHandle pipelineCache) override;
        [[nodiscard]] Result<std::vector<std::byte>> pipelineCacheData(PipelineCacheHandle pipelineCache) override;
        [[nodiscard]] Result<PipelineHandle> createComputePipeline(const ComputePipelineDesc& desc) override;
        [[nodiscard]] Result<PipelineHandle> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override;
        [[nodiscard]] Result<PipelineCompilationHandle> beginComputePipelineCompilation(
            const ComputePipelineDesc& desc) override;
        [[nodiscard]] Result<PipelineCompilationHandle> beginGraphicsPipelineCompilation(
            const GraphicsPipelineDesc& desc) override;
        [[nodiscard]] Result<PipelineCompilationState> pipelineCompilationState(
            PipelineCompilationHandle compilation) override;
        [[nodiscard]] Result<PipelineHandle> waitPipelineCompilation(PipelineCompilationHandle compilation) override;
        [[nodiscard]] Status destroyPipelineCompilation(PipelineCompilationHandle compilation) override;
        [[nodiscard]] Status destroyPipeline(PipelineHandle pipeline) override;
        [[nodiscard]] Result<RayTracingPipelineLibraryHandle> createRayTracingPipelineLibrary(
            const RayTracingPipelineLibraryDesc& desc) override;
        [[nodiscard]] Status destroyRayTracingPipelineLibrary(RayTracingPipelineLibraryHandle library) override;
        [[nodiscard]] Result<PipelineHandle> createRayTracingPipeline(const RayTracingPipelineDesc& desc) override;
        [[nodiscard]] Status getRayTracingShaderGroupHandles(PipelineHandle pipeline,
                                                             std::uint32_t firstGroup,
                                                             std::uint32_t groupCount,
                                                             std::span<std::byte> destination) override;
        [[nodiscard]] Result<std::uint32_t> rayTracingShaderGroupRecordSize(PipelineHandle pipeline,
                                                                            std::uint32_t groupIndex) override;
        [[nodiscard]] Status writeRayTracingShaderGroupRecord(PipelineHandle pipeline,
                                                              std::uint32_t groupIndex,
                                                              std::span<const std::byte> localConstants,
                                                              std::span<std::byte> destination) override;
        [[nodiscard]] Status bindRayTracingPipeline(detail::BackendCommandBuffer& commandBuffer,
                                                    PipelineHandle pipeline) override;
        [[nodiscard]] Status bindRayTracingBindingSet(detail::BackendCommandBuffer& commandBuffer,
                                                      std::uint32_t setIndex,
                                                      BindingSetHandle bindingSet,
                                                      std::span<const std::uint32_t> dynamicOffsets) override;
        [[nodiscard]] Status bindRayTracingBindingSets(detail::BackendCommandBuffer& commandBuffer,
                                                       std::uint32_t firstSet,
                                                       std::span<const BindingSetHandle> bindingSets,
                                                       std::span<const std::uint32_t> dynamicOffsets) override;
        [[nodiscard]] Status setRayTracingPushConstants(detail::BackendCommandBuffer& commandBuffer,
                                                        std::uint32_t offset,
                                                        std::span<const std::byte> data) override;
        [[nodiscard]] Status dispatchRays(detail::BackendCommandBuffer& commandBuffer,
                                          const RayTracingDispatchDesc& desc) override;
        [[nodiscard]] Status dispatchRaysIndirect(detail::BackendCommandBuffer& commandBuffer,
                                                  const RayTracingIndirectDispatchDesc& desc) override;
        [[nodiscard]] Status beginRendering(detail::BackendCommandBuffer& commandBuffer,
                                            const RenderingDesc& desc) override;
        [[nodiscard]] Status endRendering(detail::BackendCommandBuffer& commandBuffer) override;
        [[nodiscard]] Status clearColorAttachment(detail::BackendCommandBuffer& commandBuffer,
                                                  std::uint32_t attachmentIndex,
                                                  const ClearColor& clearValue,
                                                  std::span<const ScissorRect> rectangles) override;
        [[nodiscard]] Status clearDepthStencilAttachment(detail::BackendCommandBuffer& commandBuffer,
                                                         DepthStencilClearAspect aspects,
                                                         float depth,
                                                         std::uint32_t stencil,
                                                         std::span<const ScissorRect> rectangles) override;
        [[nodiscard]] Status bindGraphicsPipeline(detail::BackendCommandBuffer& commandBuffer,
                                                  PipelineHandle pipeline) override;
        [[nodiscard]] Status bindGraphicsBindingSet(detail::BackendCommandBuffer& commandBuffer,
                                                    std::uint32_t setIndex,
                                                    BindingSetHandle bindingSet,
                                                    std::span<const std::uint32_t> dynamicOffsets) override;
        [[nodiscard]] Status bindGraphicsBindingSets(detail::BackendCommandBuffer& commandBuffer,
                                                     std::uint32_t firstSet,
                                                     std::span<const BindingSetHandle> bindingSets,
                                                     std::span<const std::uint32_t> dynamicOffsets) override;
        [[nodiscard]] Status setGraphicsPushConstants(detail::BackendCommandBuffer& commandBuffer,
                                                      ShaderStage visibility,
                                                      std::uint32_t offset,
                                                      std::span<const std::byte> data,
                                                      const rachis::detail::RecordingStateLock&) override;
        [[nodiscard]] Status setViewports(detail::BackendCommandBuffer& commandBuffer,
                                          std::span<const Viewport> viewports,
                                          const rachis::detail::RecordingStateLock&) override;
        [[nodiscard]] Status setScissors(detail::BackendCommandBuffer& commandBuffer,
                                         std::span<const ScissorRect> scissors,
                                         const rachis::detail::RecordingStateLock&) override;
        [[nodiscard]] Status setBlendConstants(detail::BackendCommandBuffer& commandBuffer,
                                               const BlendConstants& constants,
                                               const rachis::detail::RecordingStateLock&) override;
        [[nodiscard]] Status setStencilReference(detail::BackendCommandBuffer& commandBuffer,
                                                 StencilFace face,
                                                 std::uint32_t reference) override;
        [[nodiscard]] Status setDepthBias(detail::BackendCommandBuffer& commandBuffer, const DepthBias& bias) override;
        [[nodiscard]] Status setDepthBounds(detail::BackendCommandBuffer& commandBuffer,
                                            const DepthBounds& bounds) override;
        [[nodiscard]] Status bindVertexBuffers(detail::BackendCommandBuffer& commandBuffer,
                                               std::uint32_t firstSlot,
                                               std::span<const VertexBufferBinding> bindings) override;
        [[nodiscard]] Status bindIndexBuffer(detail::BackendCommandBuffer& commandBuffer,
                                             BufferHandle buffer,
                                             IndexFormat format,
                                             std::uint64_t offset) override;
        [[nodiscard]] Status draw(detail::BackendCommandBuffer& commandBuffer,
                                  std::uint32_t vertexCount,
                                  std::uint32_t instanceCount,
                                  std::uint32_t firstVertex,
                                  std::uint32_t firstInstance) override;
        [[nodiscard]] Status drawIndexed(detail::BackendCommandBuffer& commandBuffer,
                                         std::uint32_t indexCount,
                                         std::uint32_t instanceCount,
                                         std::uint32_t firstIndex,
                                         std::int32_t baseVertex,
                                         std::uint32_t firstInstance) override;
        [[nodiscard]] Status drawIndirect(detail::BackendCommandBuffer& commandBuffer,
                                          const IndirectDrawDesc& desc) override;
        [[nodiscard]] Status drawIndexedIndirect(detail::BackendCommandBuffer& commandBuffer,
                                                 const IndirectDrawDesc& desc) override;
        [[nodiscard]] Status beginConditionalExecution(detail::BackendCommandBuffer& commandBuffer,
                                                       const ConditionalExecutionDesc& desc) override;
        [[nodiscard]] Status endConditionalExecution(detail::BackendCommandBuffer& commandBuffer) override;
        [[nodiscard]] Status setShadingRate(detail::BackendCommandBuffer& commandBuffer,
                                            ShadingRate rate,
                                            const ShadingRateCombiners& combiners) override;
        [[nodiscard]] Status setShadingRateImage(detail::BackendCommandBuffer& commandBuffer,
                                                 TextureHandle image) override;
        [[nodiscard]] Status dispatchMesh(detail::BackendCommandBuffer& commandBuffer,
                                          std::uint32_t groupCountX,
                                          std::uint32_t groupCountY,
                                          std::uint32_t groupCountZ) override;
        [[nodiscard]] Status dispatchMeshIndirect(detail::BackendCommandBuffer& commandBuffer,
                                                  const IndirectMeshDispatchDesc& desc) override;
        [[nodiscard]] Status bindComputePipeline(detail::BackendCommandBuffer& commandBuffer,
                                                 PipelineHandle pipeline) override;
        [[nodiscard]] Status bindComputeBindingSet(detail::BackendCommandBuffer& commandBuffer,
                                                   std::uint32_t setIndex,
                                                   BindingSetHandle bindingSet,
                                                   std::span<const std::uint32_t> dynamicOffsets) override;
        [[nodiscard]] Status bindComputeBindingSets(detail::BackendCommandBuffer& commandBuffer,
                                                    std::uint32_t firstSet,
                                                    std::span<const BindingSetHandle> bindingSets,
                                                    std::span<const std::uint32_t> dynamicOffsets) override;
        [[nodiscard]] Status setComputePushConstants(detail::BackendCommandBuffer& commandBuffer,
                                                     std::uint32_t offset,
                                                     std::span<const std::byte> data,
                                                     const rachis::detail::RecordingStateLock&) override;
        [[nodiscard]] Status dispatch(detail::BackendCommandBuffer& commandBuffer,
                                      std::uint32_t groupCountX,
                                      std::uint32_t groupCountY,
                                      std::uint32_t groupCountZ) override;
        [[nodiscard]] Status dispatchIndirect(detail::BackendCommandBuffer& commandBuffer,
                                              const IndirectDispatchDesc& desc) override;
        [[nodiscard]] Result<SurfaceHandle> createSurface(const SurfaceDesc& desc) override;
        [[nodiscard]] Result<SurfaceCapabilities> querySurfaceCapabilities(SurfaceHandle surface) const override;
        [[nodiscard]] Status destroySurface(SurfaceHandle surface) override;
        [[nodiscard]] Result<SwapchainHandle> createSwapchain(const SwapchainDesc& desc) override;
        [[nodiscard]] Status destroySwapchain(SwapchainHandle swapchain) override;
        [[nodiscard]] Status resizeSwapchain(SwapchainHandle swapchain,
                                             std::uint32_t width,
                                             std::uint32_t height) override;
        [[nodiscard]] Result<AcquiredSwapchainImage> acquireNextImage(
            SwapchainHandle swapchain, std::optional<std::chrono::nanoseconds> timeout) override;
        [[nodiscard]] bool hasAcquiredSwapchainImage(SwapchainHandle swapchain) const noexcept override;
        [[nodiscard]] Status cancelSwapchainImage(SwapchainHandle swapchain) override;
        [[nodiscard]] Result<PresentStatus> present(SwapchainHandle swapchain, TimelinePoint renderComplete) override;
        [[nodiscard]] Result<SwapchainPresentationInfo> querySwapchainPresentation(
            SwapchainHandle swapchain) const override;
        [[nodiscard]] Result<SwapchainFrameTiming> querySwapchainFrameTiming(SwapchainHandle swapchain) const override;
        [[nodiscard]] Result<SwapchainPresentTimings> querySwapchainPresentTimings(
            SwapchainHandle swapchain,
            std::uint64_t firstSequence,
            const detail::PresentTimingSink& records) const override;
        [[nodiscard]] Result<QueryPoolHandle> createTimestampQueryPool(const TimestampQueryPoolDesc& desc) override;
        [[nodiscard]] Status readQueryResults(QueryPoolHandle queryPool,
                                              std::uint32_t firstQuery,
                                              std::uint32_t queryCount,
                                              std::span<std::uint64_t> destination) override;
        [[nodiscard]] Status destroyQueryPool(QueryPoolHandle queryPool) override;
        [[nodiscard]] Status resetQueryPool(detail::BackendCommandBuffer& commandBuffer,
                                            QueryPoolHandle queryPool,
                                            std::uint32_t firstQuery,
                                            std::uint32_t queryCount) override;
        [[nodiscard]] Status writeTimestamp(detail::BackendCommandBuffer& commandBuffer,
                                            QueryPoolHandle queryPool,
                                            std::uint32_t queryIndex) override;
        [[nodiscard]] Status beginGpuProfileScope(detail::BackendCommandBuffer& commandBuffer,
                                                  const GpuProfileScopeDesc& desc) override;
        [[nodiscard]] Status endGpuProfileScope(detail::BackendCommandBuffer& commandBuffer) override;
        [[nodiscard]] Status resolveTimestamps(detail::BackendCommandBuffer& commandBuffer,
                                               const TimestampQueryResolveDesc& desc) override;
        [[nodiscard]] Result<QueryPoolHandle> createOcclusionQueryPool(const OcclusionQueryPoolDesc& desc) override;
        [[nodiscard]] Status beginOcclusionQuery(detail::BackendCommandBuffer& commandBuffer,
                                                 QueryPoolHandle queryPool,
                                                 std::uint32_t queryIndex) override;
        [[nodiscard]] Status endOcclusionQuery(detail::BackendCommandBuffer& commandBuffer) override;
        [[nodiscard]] Status resolveOcclusionQueries(detail::BackendCommandBuffer& commandBuffer,
                                                     const OcclusionQueryResolveDesc& desc) override;
        [[nodiscard]] Result<QueryPoolHandle> createPipelineStatisticsQueryPool(
            const PipelineStatisticsQueryPoolDesc& desc) override;
        [[nodiscard]] Status beginPipelineStatisticsQuery(detail::BackendCommandBuffer& commandBuffer,
                                                          QueryPoolHandle queryPool,
                                                          std::uint32_t queryIndex) override;
        [[nodiscard]] Status endPipelineStatisticsQuery(detail::BackendCommandBuffer& commandBuffer) override;
        [[nodiscard]] Status resolvePipelineStatisticsQueries(detail::BackendCommandBuffer& commandBuffer,
                                                              const PipelineStatisticsQueryResolveDesc& desc) override;

#ifdef RACHIS_TESTING
        [[nodiscard]] Status injectDeviceLoss(DeviceFaultStatus status);
        void injectCreateResult(VkResult result) noexcept;
        [[nodiscard]] Result<VulkanPresentationSyncSnapshot> presentationSyncSnapshot(SwapchainHandle swapchain) const;
        [[nodiscard]] std::size_t liveMipmapBindingPoolCount() const noexcept
        {
            return images_.mipmapBindingPoolCount();
        }
        [[nodiscard]] std::vector<VkTimeDomainEXT> calibrateableTimeDomains() const;
#endif

    private:
        [[nodiscard]] VkQueue queueFor(QueueType queueType) const noexcept;
        [[nodiscard]] Status requireActive() const;
        void publishLoss(const Error& error, DeviceFaultStatus status, bool injected) const;
        template<typename T>
        [[nodiscard]] Result<T> observe(Result<T> result) const
        {
            if (!result && result.error().code == ErrorCode::deviceLost)
            {
                publishLoss(result.error(), DeviceFaultStatus::unknown, false);
            }
            if (auto blocked = requireActive(); !blocked)
            {
                return std::unexpected(std::move(blocked.error()));
            }
            return result;
        }

        VulkanInstanceInfo localInstance_{};
        std::shared_ptr<VulkanInstanceInfo> sharedInstance_;
        VulkanInstanceInfo& instance_;
        VulkanPhysicalDeviceRecord record_{};
        VkDevice device_ = VK_NULL_HANDLE;
        VolkDeviceTable table_{};
        VulkanQueueHandles queues_{};
        DeviceCapabilities capabilities_{};
        VulkanResourceAllocator resources_{};
        VulkanCommandAllocator commands_{};
        VulkanQueueManager submission_{};
        VulkanShaderManager shaders_{};
        VulkanBindingManager bindings_{};
        VulkanPipelineManager pipelines_{};
        VulkanGraphicsEncoder graphics_{};
        VulkanAccelerationManager acceleration_{};
        VulkanQueryManager queries_{};
        VulkanImageUtilities images_{};
        VulkanCountedDispatchPass countedDispatch_{};
        VulkanSwapchainManager swapchains_{};
        std::shared_ptr<detail::NgxUpscalers> upscalers_;
        mutable std::mutex acquiredPoolsMutex_{};
        std::vector<std::weak_ptr<VulkanCommandPoolState>> acquiredPools_{};
        std::size_t nextAcquiredPoolPruneThreshold_ = 64;
        mutable std::mutex lossMutex_{};
        mutable std::shared_ptr<const Error> lossError_{};
        mutable std::shared_ptr<const DeviceFaultReport> lossReport_{};
        mutable bool lossInjected_ = false;
        mutable std::atomic<DeviceOperationalState> operationalState_{DeviceOperationalState::active};
    };

#ifdef RACHIS_TESTING
    void bindVulkanDevice(VulkanDevice* device) noexcept;
    void unbindVulkanDevice(VulkanDevice* device) noexcept;
    [[nodiscard]] Status injectVulkanDeviceLoss(DeviceFaultStatus status = DeviceFaultStatus::removed);
    [[nodiscard]] Result<VulkanPresentationSyncSnapshot> queryVulkanPresentationSync(SwapchainHandle swapchain);
    [[nodiscard]] std::size_t liveVulkanMipmapBindingPoolCount() noexcept;
    [[nodiscard]] std::vector<VkTimeDomainEXT> queryVulkanCalibrateableTimeDomains();
#endif

} // namespace rachis::vulkan
