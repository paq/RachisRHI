#include "Common/VectorReserve.h"
#include "Metal/MetalInternal.h"

#include <unordered_set>

namespace rachis::metal
{
    namespace
    {
        Result<MTLAccelerationStructureUsage> buildUsage(AccelerationStructureBuildFlag flags)
        {
            using Flag = AccelerationStructureBuildFlag;
            constexpr auto allowed = Flag::allowUpdate | Flag::allowCompaction | Flag::preferFastTrace |
                                     Flag::preferFastBuild | Flag::minimizeMemory;
            if ((flags & allowed) != flags ||
                (hasAny(flags, Flag::preferFastTrace) && hasAny(flags, Flag::preferFastBuild)))
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument, "Invalid acceleration structure build flags."));
            MTLAccelerationStructureUsage usage = MTLAccelerationStructureUsageNone;
            if (hasAny(flags, Flag::allowUpdate))
                usage |= MTLAccelerationStructureUsageRefit;
            if (hasAny(flags, Flag::preferFastTrace))
                usage |= MTLAccelerationStructureUsagePreferFastIntersection;
            if (hasAny(flags, Flag::preferFastBuild))
                usage |= MTLAccelerationStructureUsagePreferFastBuild;
            if (hasAny(flags, Flag::minimizeMemory))
                usage |= MTLAccelerationStructureUsageMinimizeMemory;
            return usage;
        }

        struct VertexFormatInfo
        {
            MTLAttributeFormat format;
            std::uint32_t bytes;
            std::uint32_t componentBytes;
        };

        VertexFormatInfo vertexFormatInfo(AccelerationStructureVertexFormat format) noexcept
        {
            using F = AccelerationStructureVertexFormat;
            switch (format)
            {
            case F::float32x2:
                return {MTLAttributeFormatFloat2, 8, 4};
            case F::float32x3:
                return {MTLAttributeFormatFloat3, 12, 4};
            case F::float16x2:
                return {MTLAttributeFormatHalf2, 4, 2};
            case F::float16x4:
                return {MTLAttributeFormatHalf4, 8, 2};
            case F::snorm16x2:
                return {MTLAttributeFormatShort2Normalized, 4, 2};
            case F::snorm16x4:
                return {MTLAttributeFormatShort4Normalized, 8, 2};
            }
            return {MTLAttributeFormatInvalid, 0, 0};
        }

        Result<MTL4BufferRange> inputRange(const MetalDeviceNative& native,
                                           BufferHandle handle,
                                           std::uint64_t offset,
                                           std::uint32_t count,
                                           std::uint32_t stride,
                                           std::uint32_t elementBytes,
                                           std::uint32_t alignment)
        {
            const auto* record = native.buffers.find(handle);
            if (!record || !hasAny(record->desc.usage, BufferUsage::accelerationStructureBuildInput) || count == 0 ||
                stride < elementBytes || offset % alignment != 0 || stride % alignment != 0 ||
                offset >= record->desc.size)
                return std::unexpected(metalSelectionError(
                    ErrorCode::invalidArgument, "A geometry input requires a live, aligned build-input buffer range."));
            const auto length = std::uint64_t(count - 1) * stride + elementBytes;
            if (length > record->desc.size - offset)
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument, "Geometry exceeds its build-input buffer."));
            return MTL4BufferRangeMake(record->buffer.gpuAddress + offset, length);
        }

        Result<MTL4AccelerationStructureGeometryDescriptor*> triangleDescriptor(
            const MetalDeviceNative& native, const AccelerationStructureTriangleGeometry& triangle)
        {
            const auto format = vertexFormatInfo(triangle.vertexFormat);
            const auto count = triangle.indexBuffer ? triangle.indexCount : triangle.vertexCount;
            if (!format.bytes || count == 0 || count % 3 != 0 ||
                (!triangle.indexBuffer && (triangle.indexOffset || triangle.indexCount)) ||
                (!triangle.transformBuffer && triangle.transformOffset))
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument,
                                        "Triangle geometry requires complete triangles and valid buffer offsets."));
            auto vertices = inputRange(native,
                                       triangle.vertexBuffer,
                                       triangle.vertexOffset,
                                       triangle.vertexCount,
                                       triangle.vertexStride,
                                       format.bytes,
                                       format.componentBytes);
            if (!vertices)
                return std::unexpected(std::move(vertices.error()));
            auto* geometry = [MTL4AccelerationStructureTriangleGeometryDescriptor new];
            geometry.vertexBuffer = *vertices;
            geometry.vertexFormat = format.format;
            geometry.vertexStride = triangle.vertexStride;
            geometry.triangleCount = count / 3;
            if (triangle.indexBuffer)
            {
                if (triangle.indexFormat != IndexFormat::uint16 && triangle.indexFormat != IndexFormat::uint32)
                    return std::unexpected(
                        metalSelectionError(ErrorCode::invalidArgument, "Invalid triangle index format."));
                const auto bytes = triangle.indexFormat == IndexFormat::uint16 ? 2U : 4U;
                auto indices =
                    inputRange(native, triangle.indexBuffer, triangle.indexOffset, count, bytes, bytes, bytes);
                if (!indices)
                    return std::unexpected(std::move(indices.error()));
                geometry.indexBuffer = *indices;
                geometry.indexType = bytes == 2 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
            }
            if (triangle.transformBuffer)
            {
                auto matrix = inputRange(native, triangle.transformBuffer, triangle.transformOffset, 1, 48, 48, 16);
                if (!matrix)
                    return std::unexpected(std::move(matrix.error()));
                geometry.transformationMatrixBuffer = *matrix;
                geometry.transformationMatrixLayout = MTLMatrixLayoutRowMajor;
            }
            return geometry;
        }

        Result<MTL4AccelerationStructureGeometryDescriptor*> boundsDescriptor(
            const MetalDeviceNative& native, const AccelerationStructureAabbGeometry& aabbs)
        {
            auto bounds = inputRange(native, aabbs.buffer, aabbs.offset, aabbs.count, aabbs.stride, 24, 8);
            if (!bounds)
                return std::unexpected(std::move(bounds.error()));
            auto* geometry = [MTL4AccelerationStructureBoundingBoxGeometryDescriptor new];
            geometry.boundingBoxBuffer = *bounds;
            geometry.boundingBoxStride = aabbs.stride;
            geometry.boundingBoxCount = aabbs.count;
            return geometry;
        }

        Result<MTL4PrimitiveAccelerationStructureDescriptor*> bottomDescriptor(
            const MetalDeviceNative& native, const BottomLevelAccelerationStructureBuildInput& input)
        {
            auto usage = buildUsage(input.flags);
            if (!usage)
                return std::unexpected(std::move(usage.error()));
            if (input.geometries.empty() || input.geometries.size() > metalRayQueryLimits.maxGeometriesPerBottomLevel)
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument, "A bottom-level build requires geometry."));
            auto* geometries = [NSMutableArray<MTL4AccelerationStructureGeometryDescriptor*>
                arrayWithCapacity:input.geometries.size()];
            std::uint64_t primitiveCount = 0;
            for (const auto& item : input.geometries)
            {
                using Flag = AccelerationStructureGeometryFlag;
                if ((item.flags & (Flag::opaque | Flag::noDuplicateAnyHitInvocation)) != item.flags)
                    return std::unexpected(metalSelectionError(ErrorCode::invalidArgument, "Invalid geometry flags."));
                const auto* triangle = std::get_if<AccelerationStructureTriangleGeometry>(&item.data);
                primitiveCount += triangle ? (triangle->indexBuffer ? triangle->indexCount : triangle->vertexCount) / 3
                                           : std::get<AccelerationStructureAabbGeometry>(item.data).count;
                if (primitiveCount > metalRayQueryLimits.maxPrimitivesPerBottomLevel)
                    return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                               "The BLAS primitive count exceeds the Metal limit."));
                auto geometry = triangle
                                    ? triangleDescriptor(native, *triangle)
                                    : boundsDescriptor(native, std::get<AccelerationStructureAabbGeometry>(item.data));
                if (!geometry)
                    return std::unexpected(std::move(geometry.error()));
                (*geometry).opaque = hasAny(item.flags, Flag::opaque);
                (*geometry).allowDuplicateIntersectionFunctionInvocation =
                    !hasAny(item.flags, Flag::noDuplicateAnyHitInvocation);
                [geometries addObject:*geometry];
            }
            auto* desc = [MTL4PrimitiveAccelerationStructureDescriptor new];
            desc.usage = *usage;
            desc.geometryDescriptors = geometries;
            return desc;
        }

        Result<MTL4InstanceAccelerationStructureDescriptor*> topDescriptor(
            const TopLevelAccelerationStructureBuildInput& input)
        {
            auto usage = buildUsage(input.flags);
            if (!usage)
                return std::unexpected(std::move(usage.error()));
            if (!input.instanceCount || input.instanceCount > metalRayQueryLimits.maxInstancesPerTopLevel)
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument, "A top-level build requires instances."));
            auto* desc = [MTL4InstanceAccelerationStructureDescriptor new];
            desc.usage = *usage;
            desc.instanceCount = input.instanceCount;
            desc.instanceTransformationMatrixLayout = MTLMatrixLayoutRowMajor;
            desc.instanceDescriptorStride = sizeof(MTLIndirectAccelerationStructureInstanceDescriptor);
            return desc;
        }

        AccelerationStructureBuildSizes buildSizes(id<MTLDevice> device,
                                                   MTL4AccelerationStructureDescriptor* descriptor)
        {
            const auto sizes = [device accelerationStructureSizesWithDescriptor:descriptor];
            return {sizes.accelerationStructureSize, sizes.buildScratchBufferSize, sizes.refitScratchBufferSize};
        }

        Status recordBuild(MetalDeviceNative& native,
                           detail::BackendCommandBuffer& command,
                           AccelerationStructureHandle destination,
                           AccelerationStructureType type,
                           MTL4AccelerationStructureDescriptor* descriptor,
                           BufferHandle scratchHandle,
                           std::uint64_t scratchOffset,
                           std::span<const std::shared_ptr<MetalBufferOwner>> inputs,
                           const std::shared_ptr<MetalBufferOwner>& instanceBuffer,
                           const std::shared_ptr<MetalAccelerationBuild>& build)
        {
            auto* target = native.accelerationStructures.find(destination);
            const auto* scratch = native.buffers.find(scratchHandle);
            if (!target || (*target)->type != type || !scratch ||
                scratch->desc.usage != BufferUsage::accelerationStructureScratch ||
                scratchOffset >= scratch->desc.size || scratchOffset % 256 != 0)
                return std::unexpected(metalSelectionError(
                    ErrorCode::invalidArgument, "Invalid acceleration structure destination or scratch range."));
            if ((*target)->build && (*target)->build->status.load() != MetalBuildStatus::abandoned)
                return std::unexpected(metalSelectionError(ErrorCode::invalidState,
                                                           "The acceleration structure already has a recorded build."));
            const auto sizes = buildSizes(native.device, descriptor);
            if (sizes.accelerationStructureSize > (*target)->size ||
                sizes.buildScratchSize > scratch->desc.size - scratchOffset)
                return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                           "Insufficient acceleration structure or scratch storage."));
            auto* cb = asMetalCommand(command, native.deviceToken);
            if (!cb || cb->queueType() == QueueType::copy)
                return std::unexpected(metalSelectionError(
                    ErrorCode::invalidArgument,
                    "An acceleration structure build requires a graphics or compute command buffer from this device."));
            auto recording = metalRecordingPool(*cb);
            if (!recording)
                return std::unexpected(std::move(recording.error()));
            const std::scoped_lock poolLock((*recording)->mutex);
            if (auto ready = metalRecordingReady(*cb); !ready)
                return ready;
            auto& entry = *cb->entry();
            detail::reserveAdditional(entry.accelerationBuilds, 1);
            detail::reserveAdditional(entry.accelerationReads, build->bottomLevels.size());
            if (auto kept = retainMetalApplicationResource(*cb, *target); !kept)
                return kept;
            if (auto kept = retainMetalApplicationResource(*cb, scratch->owner); !kept)
                return kept;
            for (const auto& input : inputs)
                if (auto kept = retainMetalApplicationResource(*cb, input); !kept)
                    return kept;
            if (instanceBuffer)
                if (auto kept = retainMetalUtilityResource(*cb, instanceBuffer); !kept)
                    return kept;
            if (auto ready = cb->ensureComputeEncoder(); !ready)
                return ready;
            metalRetainResidency(entry, (*target)->acceleration);
            metalRetainResidency(entry, scratch->buffer);
            for (const auto& input : inputs)
                metalRetainResidency(entry, input->buffer);
            if (instanceBuffer)
                metalRetainResidency(entry, instanceBuffer->buffer);
            for (const auto& child : build->bottomLevels)
            {
                entry.accelerationReads.push_back(child->build);
                metalRetainResidency(entry, child->acceleration);
            }
            [entry.computeEncoder
                buildAccelerationStructure:(*target)->acceleration
                                descriptor:descriptor
                             scratchBuffer:MTL4BufferRangeMake(scratch->buffer.gpuAddress + scratchOffset,
                                                               sizes.buildScratchSize)];
            entry.accelerationBuilds.push_back(build);
            (*target)->build = build;
            return cb->encodeStageBarrier(MTLStageAccelerationStructure, MTLStageAll);
        }

        bool validInstance(const AccelerationStructureInstance& instance) noexcept
        {
            using Flag = AccelerationStructureInstanceFlag;
            constexpr auto allowed = Flag::triangleCullDisable | Flag::triangleFrontCounterClockwise |
                                     Flag::forceOpaque | Flag::forceNonOpaque;
            const auto& m = instance.transform;
            const auto at = [&](std::size_t row, std::size_t col) { return double(m[4 * row + col]); };
            const double determinant = at(0, 0) * (at(1, 1) * at(2, 2) - at(1, 2) * at(2, 1)) -
                                       at(0, 1) * (at(1, 0) * at(2, 2) - at(1, 2) * at(2, 0)) +
                                       at(0, 2) * (at(1, 0) * at(2, 1) - at(1, 1) * at(2, 0));
            return instance.instanceMask <= 0xff && instance.instanceId <= 0xffffff &&
                   instance.hitGroupOffset <= 0xffffff && (instance.flags & allowed) == instance.flags &&
                   !(hasAny(instance.flags, Flag::forceOpaque) && hasAny(instance.flags, Flag::forceNonOpaque)) &&
                   std::ranges::all_of(m, [](float value) { return std::isfinite(value); }) && determinant != 0;
        }
    } // namespace

    Result<AccelerationStructureBuildSizes> MetalDevice::queryBottomLevelAccelerationStructureBuildSizes(
        const BottomLevelAccelerationStructureBuildInput& input) const
    {
        const MetalAutoreleasePool pool;
        const std::scoped_lock lock(mutex_);
        if (!native_ || !capabilities_.rayQuery)
            return std::unexpected(
                metalSelectionError(ErrorCode::unsupported, "Metal acceleration structure builds are unavailable."));
        auto descriptor = bottomDescriptor(*native_, input);
        if (!descriptor)
            return std::unexpected(std::move(descriptor.error()));
        return buildSizes(native_->device, *descriptor);
    }

    Result<AccelerationStructureBuildSizes> MetalDevice::queryTopLevelAccelerationStructureBuildSizes(
        const TopLevelAccelerationStructureBuildInput& input) const
    {
        const MetalAutoreleasePool pool;
        const std::scoped_lock lock(mutex_);
        if (!native_ || !capabilities_.rayQuery)
            return std::unexpected(
                metalSelectionError(ErrorCode::unsupported, "Metal acceleration structure builds are unavailable."));
        auto descriptor = topDescriptor(input);
        if (!descriptor)
            return std::unexpected(std::move(descriptor.error()));
        return buildSizes(native_->device, *descriptor);
    }
    Result<AccelerationStructureHandle> MetalDevice::createAccelerationStructure(const AccelerationStructureDesc& desc)
    {
        const MetalAutoreleasePool pool;
        if (auto active = requireActive(); !active)
            return std::unexpected(std::move(active.error()));
        const std::scoped_lock lock(mutex_);
        if (!native_ || !capabilities_.rayQuery)
            return std::unexpected(
                metalSelectionError(ErrorCode::unsupported, "Metal acceleration structures are unavailable."));
        const auto* storage = native_->buffers.find(desc.storage);
        if (!storage || storage->desc.usage != BufferUsage::accelerationStructureStorage ||
            (desc.type != AccelerationStructureType::bottomLevel && desc.type != AccelerationStructureType::topLevel) ||
            desc.offset >= storage->desc.size || desc.offset % 256 != 0 || desc.label.size() > maxDebugLabelBytes ||
            desc.label.contains('\0'))
            return std::unexpected(metalSelectionError(
                ErrorCode::invalidArgument, "Invalid Metal acceleration structure description or storage buffer."));
        const auto remaining = storage->desc.size - desc.offset;
        const auto size = desc.size == wholeResource ? remaining : desc.size;
        if (!size || size > remaining)
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument, "Acceleration structure exceeds its storage buffer."));
        const auto requirements = [native_->device heapAccelerationStructureSizeAndAlignWithSize:size];
        const auto heapOffset = storage->buffer.heapOffset + desc.offset;
        const auto& owner = storage->owner;
        const auto capacity = owner->placement ? owner->placement->size : storage->buffer.heap.size;
        if (!requirements.align || heapOffset % requirements.align != 0 || desc.offset > capacity ||
            requirements.size > capacity - desc.offset)
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument,
                                    "Acceleration structure storage does not meet the Metal heap requirements."));
        auto& ranges = owner->accelerationRanges;
        std::erase_if(ranges, [](const auto& weak) { return weak.expired(); });
        for (const auto& weak : ranges)
        {
            if (auto existing = weak.lock(); existing && desc.offset < existing->offset + existing->reservedSize &&
                                             existing->offset < desc.offset + requirements.size)
                return std::unexpected(metalSelectionError(
                    ErrorCode::invalidArgument, "Acceleration structure storage overlaps a live allocation."));
        }
        auto record = std::make_shared<MetalAccelerationRecord>();
        record->storage = owner;
        record->offset = desc.offset;
        record->reservedSize = requirements.size;
        record->size = size;
        record->type = desc.type;
        record->acceleration = [storage->buffer.heap newAccelerationStructureWithSize:size offset:heapOffset];
        if (!record->acceleration)
            return std::unexpected(metalSelectionError(
                ErrorCode::outOfMemory, "Metal could not allocate the acceleration structure in its storage heap."));
        if (!desc.label.empty())
            record->acceleration.label = metalNsString(desc.label);
        ranges.emplace_back(record);
        return native_->accelerationStructures.emplace(std::move(record));
    }

    Status MetalDevice::destroyAccelerationStructure(AccelerationStructureHandle handle)
    {
        const std::scoped_lock lock(mutex_);
        if (!native_ || !native_->accelerationStructures.erase(handle))
            return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                       "The Metal acceleration structure handle is invalid or stale."));
        return {};
    }
    Status MetalDevice::buildBottomLevelAccelerationStructure(detail::BackendCommandBuffer& command,
                                                              const BottomLevelAccelerationStructureBuildDesc& desc)
    {
        const MetalAutoreleasePool pool;
        if (auto active = requireActive(); !active)
            return active;
        const std::scoped_lock lock(mutex_);
        if (!native_ || !capabilities_.rayQuery)
            return std::unexpected(
                metalSelectionError(ErrorCode::unsupported, "Metal acceleration structure builds are unavailable."));
        auto descriptor = bottomDescriptor(*native_, desc.input);
        if (!descriptor)
            return std::unexpected(std::move(descriptor.error()));
        std::vector<std::shared_ptr<MetalBufferOwner>> inputs;
        for (const auto& geometry : desc.input.geometries)
        {
            if (const auto* triangles = std::get_if<AccelerationStructureTriangleGeometry>(&geometry.data))
            {
                for (auto handle : {triangles->vertexBuffer, triangles->indexBuffer, triangles->transformBuffer})
                    if (handle)
                        inputs.push_back(native_->buffers.find(handle)->owner);
            }
            else
                inputs.push_back(
                    native_->buffers.find(std::get<AccelerationStructureAabbGeometry>(geometry.data).buffer)->owner);
        }
        return recordBuild(*native_,
                           command,
                           desc.destination,
                           AccelerationStructureType::bottomLevel,
                           *descriptor,
                           desc.scratch,
                           desc.scratchOffset,
                           inputs,
                           {},
                           std::make_shared<MetalAccelerationBuild>());
    }

    Status MetalDevice::buildTopLevelAccelerationStructure(detail::BackendCommandBuffer& command,
                                                           const TopLevelAccelerationStructureBuildDesc& desc)
    {
        const MetalAutoreleasePool pool;
        if (auto active = requireActive(); !active)
            return active;
        const std::scoped_lock lock(mutex_);
        if (!native_ || !capabilities_.rayQuery)
            return std::unexpected(
                metalSelectionError(ErrorCode::unsupported, "Metal acceleration structure builds are unavailable."));
        if (desc.instances.size() > std::numeric_limits<std::uint32_t>::max())
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument, "Too many acceleration structure instances."));
        auto descriptor =
            topDescriptor({.instanceCount = static_cast<std::uint32_t>(desc.instances.size()), .flags = desc.flags});
        if (!descriptor)
            return std::unexpected(std::move(descriptor.error()));
        auto build = std::make_shared<MetalAccelerationBuild>();
        std::unordered_set<const MetalAccelerationRecord*> uniqueBottomLevels;
        std::vector<MTLIndirectAccelerationStructureInstanceDescriptor> instances;
        instances.reserve(desc.instances.size());
        for (const auto& instance : desc.instances)
        {
            const auto* child = native_->accelerationStructures.find(instance.bottomLevel);
            if (!validInstance(instance) || !child || (*child)->type != AccelerationStructureType::bottomLevel ||
                !(*child)->build || (*child)->build->status.load() == MetalBuildStatus::abandoned)
                return std::unexpected(metalSelectionError(
                    ErrorCode::invalidArgument, "A TLAS instance requires valid instance data and a built BLAS."));
            auto& item = instances.emplace_back();
            static_assert(sizeof(item.transformationMatrix) == sizeof(instance.transform));
            std::memcpy(&item.transformationMatrix, instance.transform.data(), sizeof(item.transformationMatrix));
            item.mask = instance.instanceMask;
            item.userID = instance.instanceId;
            item.intersectionFunctionTableOffset = instance.hitGroupOffset;
            item.options = static_cast<MTLAccelerationStructureInstanceOptions>(instance.flags);
            item.accelerationStructureID = (*child)->acceleration.gpuResourceID;
            if (uniqueBottomLevels.insert(child->get()).second)
                build->bottomLevels.push_back(*child);
        }
        const auto bytes = std::as_bytes(std::span(instances));
        auto upload = std::make_shared<MetalBufferOwner>();
        upload->buffer = [native_->device newBufferWithBytes:bytes.data()
                                                      length:bytes.size()
                                                     options:MTLResourceStorageModeShared];
        if (!upload->buffer)
            return std::unexpected(
                metalSelectionError(ErrorCode::outOfMemory, "Could not allocate Metal instance descriptors."));
        (*descriptor).instanceDescriptorBuffer = MTL4BufferRangeMake(upload->buffer.gpuAddress, bytes.size());
        return recordBuild(*native_,
                           command,
                           desc.destination,
                           AccelerationStructureType::topLevel,
                           *descriptor,
                           desc.scratch,
                           desc.scratchOffset,
                           {},
                           upload,
                           build);
    }
} // namespace rachis::metal
