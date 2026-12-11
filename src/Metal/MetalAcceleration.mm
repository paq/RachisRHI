#include "Metal/MetalInternal.h"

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
            if (input.geometries.empty())
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument, "A bottom-level build requires geometry."));
            auto* geometries = [NSMutableArray<MTL4AccelerationStructureGeometryDescriptor*>
                arrayWithCapacity:input.geometries.size()];
            for (const auto& item : input.geometries)
            {
                using Flag = AccelerationStructureGeometryFlag;
                if ((item.flags & (Flag::opaque | Flag::noDuplicateAnyHitInvocation)) != item.flags)
                    return std::unexpected(metalSelectionError(ErrorCode::invalidArgument, "Invalid geometry flags."));
                const auto* triangle = std::get_if<AccelerationStructureTriangleGeometry>(&item.data);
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
            if (!input.instanceCount)
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument, "A top-level build requires instances."));
            auto* desc = [MTL4InstanceAccelerationStructureDescriptor new];
            desc.usage = *usage;
            desc.instanceCount = input.instanceCount;
            desc.instanceDescriptorStride = sizeof(MTLIndirectAccelerationStructureInstanceDescriptor);
            return desc;
        }

        AccelerationStructureBuildSizes buildSizes(id<MTLDevice> device,
                                                   MTL4AccelerationStructureDescriptor* descriptor)
        {
            const auto sizes = [device accelerationStructureSizesWithDescriptor:descriptor];
            return {sizes.accelerationStructureSize, sizes.buildScratchBufferSize, sizes.refitScratchBufferSize};
        }
    } // namespace

    Result<AccelerationStructureBuildSizes> MetalDevice::queryBottomLevelAccelerationStructureBuildSizes(
        const BottomLevelAccelerationStructureBuildInput& input) const
    {
        const MetalAutoreleasePool pool;
        const std::scoped_lock lock(mutex_);
        if (!native_ || !native_->device.supportsRaytracing)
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
        if (!native_ || !native_->device.supportsRaytracing)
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
        if (!native_ || !native_->device.supportsRaytracing)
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
} // namespace rachis::metal
