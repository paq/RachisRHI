#include "Rachis/Device.h"

#include <catch2/catch_test_macros.hpp>

#include <array>

namespace
{

    [[nodiscard]] rachis::DeviceDesc metalDesc() noexcept
    {
        return rachis::DeviceDesc{
            .backend = rachis::Backend::metal,
            .validation = rachis::ValidationLevel::standard,
            .requireValidation = false,
            .enableDred = false,
        };
    }

} // namespace

TEST_CASE("Metal sizes triangle and instance acceleration structures and reserves their storage ranges",
          "[size:large][rhi][metal][ray]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    const auto top = device.queryTopLevelAccelerationStructureBuildSizes({.instanceCount = 1});
    if (!top && top.error().code == rachis::ErrorCode::unsupported)
        SKIP("The selected Metal device lacks acceleration structure support.");
    REQUIRE(top);
    REQUIRE(top->accelerationStructureSize > 0);
    REQUIRE_FALSE(device.queryTopLevelAccelerationStructureBuildSizes({}));
    auto vertices = device.createBuffer({.size = 96,
                                         .usage = rachis::BufferUsage::accelerationStructureBuildInput,
                                         .memoryType = rachis::MemoryType::upload});
    REQUIRE(vertices);
    std::array geometry{
        rachis::AccelerationStructureGeometry{.data = rachis::AccelerationStructureTriangleGeometry{
                                                  .vertexBuffer = *vertices, .vertexCount = 3, .vertexStride = 12}}};
    auto bottom = device.queryBottomLevelAccelerationStructureBuildSizes({.geometries = geometry});
    REQUIRE(bottom);
    REQUIRE(bottom->accelerationStructureSize > 0);
    auto& triangle = std::get<rachis::AccelerationStructureTriangleGeometry>(geometry[0].data);
    triangle.indexBuffer = *vertices;
    triangle.indexCount = 3;
    triangle.indexOffset = 36;
    triangle.transformBuffer = *vertices;
    triangle.transformOffset = 48;
    REQUIRE(device.queryBottomLevelAccelerationStructureBuildSizes({.geometries = geometry}));
    triangle.vertexCount = 9;
    CHECK_FALSE(device.queryBottomLevelAccelerationStructureBuildSizes({.geometries = geometry}));
    geometry[0].data = rachis::AccelerationStructureAabbGeometry{.buffer = *vertices, .count = 4};
    REQUIRE(device.queryBottomLevelAccelerationStructureBuildSizes({.geometries = geometry}));
    std::get<rachis::AccelerationStructureAabbGeometry>(geometry[0].data).offset = 1;
    CHECK_FALSE(device.queryBottomLevelAccelerationStructureBuildSizes({.geometries = geometry}));
    CHECK_FALSE(device.queryBottomLevelAccelerationStructureBuildSizes({}));
    auto storage = device.createBuffer(
        {.size = bottom->accelerationStructureSize, .usage = rachis::BufferUsage::accelerationStructureStorage});
    REQUIRE(storage);
    auto blas = device.createAccelerationStructure(
        {.type = rachis::AccelerationStructureType::bottomLevel, .storage = *storage});
    REQUIRE(blas);
    auto overlap =
        device.createAccelerationStructure({.type = rachis::AccelerationStructureType::topLevel, .storage = *storage});
    REQUIRE_FALSE(overlap);
    CHECK(overlap.error().code == rachis::ErrorCode::invalidArgument);
    REQUIRE(device.destroyAccelerationStructure(*blas));
    CHECK_FALSE(device.destroyAccelerationStructure(*blas));
    auto reused = device.createAccelerationStructure({.storage = *storage});
    REQUIRE(reused);
    REQUIRE(device.destroyBuffer(*storage));
    REQUIRE(device.destroyAccelerationStructure(*reused));
    const rachis::BufferDesc placedDesc{.size = top->accelerationStructureSize,
                                        .usage = rachis::BufferUsage::accelerationStructureStorage};
    const auto requirements = device.queryBufferMemoryRequirements(placedDesc);
    REQUIRE(requirements);
    auto heap = device.createResourceHeap({.size = requirements->size * 2, .alignment = requirements->alignment});
    REQUIRE(heap);
    auto placed = device.createPlacedBuffer({.heap = *heap, .offset = requirements->size}, placedDesc);
    REQUIRE(placed);
    auto tlas =
        device.createAccelerationStructure({.type = rachis::AccelerationStructureType::topLevel, .storage = *placed});
    REQUIRE(tlas);
    REQUIRE(device.destroyBuffer(*placed));
    REQUIRE(device.destroyAccelerationStructure(*tlas));
    REQUIRE(device.destroyResourceHeap(*heap));
    REQUIRE(device.destroyBuffer(*vertices));

    const std::array acceleration{
        rachis::BindingLayoutEntry{0, rachis::BindingType::accelerationStructure, rachis::ShaderStage::compute, 1},
    };
    auto accelerationLayout = device.createBindingLayout({.entries = acceleration});
    REQUIRE_FALSE(accelerationLayout);
    CHECK(accelerationLayout.error().code == rachis::ErrorCode::unsupported);
}
