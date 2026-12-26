#include "Rachis/rachis.h"

#include "C/CAbiDeviceMutex.h"
#include "C/CAbiSlotTable.h"
#include "C/CAbiText.h"
#include "C/CAbiTokenSource.h"
#include "Common/AcquireDeadline.h"
#include "Common/MonotonicIdentitySource.h"
#include "Common/PresentTimingSink.h"
#include "Common/TimedMutex.h"
#include "Internal/DeviceAccess.h"
#include "Internal/FillAndClearValidation.h"
#include "Rachis/Device.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
    enum class TokenKind : std::uint8_t
    {
        buffer,
        bufferLease,
        retiredBuffer,
        texture,

        retiredTexture,
        textureLease,
        textureView,
        retiredView,
        commandPool,
        surface,
        borrowedTexture,
        borrowedView,
        bindingLayout,
        bindingPool,
        bindingSet,
        sampler,
        shaderModule,
        pipelineLayout,
        pipeline,
        timestampPool,
        upscaler,
    };

    struct Token final
    {
        TokenKind kind;
        std::uint64_t native = 0;

        rachis_handle parent = 0;

        std::uint64_t dependents = 0;

        std::uint64_t byteSize = 0;

        rachis::Format format = rachis::Format::unknown;
    };

    struct CommandLease final
    {
        mutable rachis::CommandBuffer command;
        mutable std::atomic<bool> inUse{false};

        CommandLease() noexcept = default;
        CommandLease(CommandLease&& other) noexcept : command(std::move(other.command)), inUse(false)
        {
        }
        CommandLease& operator=(CommandLease&& other) noexcept
        {
            if (this != &other)
            {
                command = std::move(other.command);
                inUse.store(false, std::memory_order_relaxed);
            }
            return *this;
        }
        CommandLease(const CommandLease&) = delete;
        CommandLease& operator=(const CommandLease&) = delete;
    };

    struct SwapchainEntry final
    {
        rachis::SwapchainHandle native;
        std::shared_ptr<rachis::detail::TimedMutex> gate;
        rachis::cabi::detail::CAbiBorrowedImageHandles borrowed;
        bool viewFormatView = false;
    };

    rachis::detail::MonotonicIdentitySource nextToken;
#ifdef RACHIS_TESTING
    std::atomic<rachis::detail::MonotonicIdentitySource*> tokenSourceOverride{nullptr};

    struct CommandRecordingHookState final
    {
        rachis::cabi::detail::CommandRecordingHook hook = nullptr;
        void* userData = nullptr;
    };

    struct SwapchainPresentHookState final
    {
        rachis::cabi::detail::SwapchainPresentHook hook = nullptr;
        void* userData = nullptr;
    };

    struct NativeCallHookState final
    {
        rachis::cabi::detail::NativeCallHook hook = nullptr;
        void* userData = nullptr;
    };

    struct TimelineWaitHookState final
    {
        rachis::cabi::detail::TimelineWaitHook hook = nullptr;
        void* userData = nullptr;
    };

    std::mutex testHookMutex;
    CommandRecordingHookState commandRecordingHookState;
    SwapchainPresentHookState swapchainPresentHookState;
    NativeCallHookState nativeCallHookState;
    TimelineWaitHookState timelineWaitHookState;

    void invokeCommandRecordingHook(rachis_handle command) noexcept
    {
        CommandRecordingHookState snapshot;
        {
            const std::scoped_lock lock(testHookMutex);
            snapshot = commandRecordingHookState;
        }
        if (snapshot.hook != nullptr)
        {
            snapshot.hook(command, snapshot.userData);
        }
    }

    void invokeTimelineWaitHook(rachis_handle timeline) noexcept
    {
        TimelineWaitHookState snapshot;
        {
            const std::scoped_lock lock(testHookMutex);
            snapshot = timelineWaitHookState;
        }
        if (snapshot.hook != nullptr)
        {
            snapshot.hook(timeline, snapshot.userData);
        }
    }

    void invokeSwapchainPresentHook(rachis_handle swapchain) noexcept
    {
        SwapchainPresentHookState snapshot;
        {
            const std::scoped_lock lock(testHookMutex);
            snapshot = swapchainPresentHookState;
        }
        if (snapshot.hook != nullptr)
        {
            snapshot.hook(swapchain, snapshot.userData);
        }
    }

    [[nodiscard]] rachis::Status invokeNativeCallHook(rachis::cabi::detail::NativeCall call)
    {
        NativeCallHookState snapshot;
        {
            const std::scoped_lock lock(testHookMutex);
            snapshot = nativeCallHookState;
        }
        if (snapshot.hook == nullptr)
        {
            return {};
        }
        return snapshot.hook(call, snapshot.userData);
    }
#endif

    template<typename Value>
    [[nodiscard]] constexpr std::uint32_t bitsOf(Value value) noexcept
    {
        return static_cast<std::uint32_t>(value);
    }

    static_assert(bitsOf(RACHIS_ADAPTER_TYPE_UNKNOWN) == bitsOf(rachis::AdapterType::unknown));
    static_assert(bitsOf(RACHIS_ADAPTER_TYPE_INTEGRATED) == bitsOf(rachis::AdapterType::integrated));
    static_assert(bitsOf(RACHIS_ADAPTER_TYPE_DISCRETE) == bitsOf(rachis::AdapterType::discrete));
    static_assert(bitsOf(RACHIS_ADAPTER_TYPE_SOFTWARE) == bitsOf(rachis::AdapterType::software));
    static_assert(bitsOf(RACHIS_BUFFER_COPY_SOURCE) == bitsOf(rachis::BufferUsage::copySource));
    static_assert(bitsOf(RACHIS_BUFFER_COPY_DESTINATION) == bitsOf(rachis::BufferUsage::copyDestination));
    static_assert(bitsOf(RACHIS_BUFFER_VERTEX) == bitsOf(rachis::BufferUsage::vertex));
    static_assert(bitsOf(RACHIS_BUFFER_INDEX) == bitsOf(rachis::BufferUsage::index));
    static_assert(bitsOf(RACHIS_BUFFER_CONSTANT) == bitsOf(rachis::BufferUsage::constant));
    static_assert(bitsOf(RACHIS_BUFFER_STORAGE) == bitsOf(rachis::BufferUsage::storage));
    static_assert(bitsOf(RACHIS_BUFFER_INDIRECT) == bitsOf(rachis::BufferUsage::indirect));
    static_assert(bitsOf(RACHIS_BUFFER_PREDICATE) == bitsOf(rachis::BufferUsage::predicate));
    static_assert(bitsOf(RACHIS_FORMAT_UNKNOWN) == bitsOf(rachis::Format::unknown));
    static_assert(bitsOf(RACHIS_FORMAT_R8_UNORM) == bitsOf(rachis::Format::r8Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_RG8_UNORM) == bitsOf(rachis::Format::rg8Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA8_UNORM) == bitsOf(rachis::Format::rgba8Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA8_UNORM_SRGB) == bitsOf(rachis::Format::rgba8UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_BGRA8_UNORM) == bitsOf(rachis::Format::bgra8Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_BGRA8_UNORM_SRGB) == bitsOf(rachis::Format::bgra8UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_R16_FLOAT) == bitsOf(rachis::Format::r16Float));
    static_assert(bitsOf(RACHIS_FORMAT_RG16_FLOAT) == bitsOf(rachis::Format::rg16Float));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA16_FLOAT) == bitsOf(rachis::Format::rgba16Float));
    static_assert(bitsOf(RACHIS_FORMAT_R32_FLOAT) == bitsOf(rachis::Format::r32Float));
    static_assert(bitsOf(RACHIS_FORMAT_RG32_FLOAT) == bitsOf(rachis::Format::rg32Float));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA32_FLOAT) == bitsOf(rachis::Format::rgba32Float));
    static_assert(bitsOf(RACHIS_FORMAT_D32_FLOAT) == bitsOf(rachis::Format::d32Float));
    static_assert(bitsOf(RACHIS_FORMAT_D24_UNORM_S8_UINT) == bitsOf(rachis::Format::d24UnormS8Uint));
    static_assert(bitsOf(RACHIS_FORMAT_BC1_RGBA_UNORM) == bitsOf(rachis::Format::bc1RgbaUnorm));
    static_assert(bitsOf(RACHIS_FORMAT_BC1_RGBA_UNORM_SRGB) == bitsOf(rachis::Format::bc1RgbaUnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_BC3_RGBA_UNORM) == bitsOf(rachis::Format::bc3RgbaUnorm));
    static_assert(bitsOf(RACHIS_FORMAT_BC3_RGBA_UNORM_SRGB) == bitsOf(rachis::Format::bc3RgbaUnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_BC5_RG_UNORM) == bitsOf(rachis::Format::bc5RgUnorm));
    static_assert(bitsOf(RACHIS_FORMAT_BC7_RGBA_UNORM) == bitsOf(rachis::Format::bc7RgbaUnorm));
    static_assert(bitsOf(RACHIS_FORMAT_BC7_RGBA_UNORM_SRGB) == bitsOf(rachis::Format::bc7RgbaUnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_R32_UINT) == bitsOf(rachis::Format::r32Uint));
    static_assert(bitsOf(RACHIS_FORMAT_R8_UINT) == bitsOf(rachis::Format::r8Uint));
    static_assert(bitsOf(RACHIS_FORMAT_RG8_UINT) == bitsOf(rachis::Format::rg8Uint));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA8_UINT) == bitsOf(rachis::Format::rgba8Uint));
    static_assert(bitsOf(RACHIS_FORMAT_R8_SINT) == bitsOf(rachis::Format::r8Sint));
    static_assert(bitsOf(RACHIS_FORMAT_RG8_SINT) == bitsOf(rachis::Format::rg8Sint));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA8_SINT) == bitsOf(rachis::Format::rgba8Sint));
    static_assert(bitsOf(RACHIS_FORMAT_R16_UINT) == bitsOf(rachis::Format::r16Uint));
    static_assert(bitsOf(RACHIS_FORMAT_RG16_UINT) == bitsOf(rachis::Format::rg16Uint));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA16_UINT) == bitsOf(rachis::Format::rgba16Uint));
    static_assert(bitsOf(RACHIS_FORMAT_R16_SINT) == bitsOf(rachis::Format::r16Sint));
    static_assert(bitsOf(RACHIS_FORMAT_RG16_SINT) == bitsOf(rachis::Format::rg16Sint));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA16_SINT) == bitsOf(rachis::Format::rgba16Sint));
    static_assert(bitsOf(RACHIS_FORMAT_RG32_UINT) == bitsOf(rachis::Format::rg32Uint));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA32_UINT) == bitsOf(rachis::Format::rgba32Uint));
    static_assert(bitsOf(RACHIS_FORMAT_R32_SINT) == bitsOf(rachis::Format::r32Sint));
    static_assert(bitsOf(RACHIS_FORMAT_RG32_SINT) == bitsOf(rachis::Format::rg32Sint));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA32_SINT) == bitsOf(rachis::Format::rgba32Sint));
    static_assert(bitsOf(RACHIS_FORMAT_R64_UINT) == bitsOf(rachis::Format::r64Uint));
    static_assert(bitsOf(RACHIS_FORMAT_BC2_RGBA_UNORM) == bitsOf(rachis::Format::bc2RgbaUnorm));
    static_assert(bitsOf(RACHIS_FORMAT_BC2_RGBA_UNORM_SRGB) == bitsOf(rachis::Format::bc2RgbaUnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_BC4_R_UNORM) == bitsOf(rachis::Format::bc4RUnorm));
    static_assert(bitsOf(RACHIS_FORMAT_BC4_R_SNORM) == bitsOf(rachis::Format::bc4RSnorm));
    static_assert(bitsOf(RACHIS_FORMAT_BC5_RG_SNORM) == bitsOf(rachis::Format::bc5RgSnorm));
    static_assert(bitsOf(RACHIS_FORMAT_BC6H_RGB_UFLOAT) == bitsOf(rachis::Format::bc6hRgbUfloat));
    static_assert(bitsOf(RACHIS_FORMAT_BC6H_RGB_SFLOAT) == bitsOf(rachis::Format::bc6hRgbSfloat));
    static_assert(bitsOf(RACHIS_FORMAT_D32_FLOAT_S8_UINT) == bitsOf(rachis::Format::d32FloatS8Uint));
    static_assert(bitsOf(RACHIS_FORMAT_D16_UNORM) == bitsOf(rachis::Format::d16Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ETC2_RGB8_UNORM) == bitsOf(rachis::Format::etc2Rgb8Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ETC2_RGB8_UNORM_SRGB) == bitsOf(rachis::Format::etc2Rgb8UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ETC2_RGB8A1_UNORM) == bitsOf(rachis::Format::etc2Rgb8A1Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ETC2_RGB8A1_UNORM_SRGB) == bitsOf(rachis::Format::etc2Rgb8A1UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ETC2_RGBA8_UNORM) == bitsOf(rachis::Format::etc2Rgba8Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ETC2_RGBA8_UNORM_SRGB) == bitsOf(rachis::Format::etc2Rgba8UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_EAC_R11_UNORM) == bitsOf(rachis::Format::eacR11Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_EAC_R11_SNORM) == bitsOf(rachis::Format::eacR11Snorm));
    static_assert(bitsOf(RACHIS_FORMAT_EAC_RG11_UNORM) == bitsOf(rachis::Format::eacRg11Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_EAC_RG11_SNORM) == bitsOf(rachis::Format::eacRg11Snorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_4X4_UNORM) == bitsOf(rachis::Format::astc4x4Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_4X4_UNORM_SRGB) == bitsOf(rachis::Format::astc4x4UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_5X4_UNORM) == bitsOf(rachis::Format::astc5x4Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_5X4_UNORM_SRGB) == bitsOf(rachis::Format::astc5x4UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_5X5_UNORM) == bitsOf(rachis::Format::astc5x5Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_5X5_UNORM_SRGB) == bitsOf(rachis::Format::astc5x5UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_6X5_UNORM) == bitsOf(rachis::Format::astc6x5Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_6X5_UNORM_SRGB) == bitsOf(rachis::Format::astc6x5UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_6X6_UNORM) == bitsOf(rachis::Format::astc6x6Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_6X6_UNORM_SRGB) == bitsOf(rachis::Format::astc6x6UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_8X5_UNORM) == bitsOf(rachis::Format::astc8x5Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_8X5_UNORM_SRGB) == bitsOf(rachis::Format::astc8x5UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_8X6_UNORM) == bitsOf(rachis::Format::astc8x6Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_8X6_UNORM_SRGB) == bitsOf(rachis::Format::astc8x6UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_8X8_UNORM) == bitsOf(rachis::Format::astc8x8Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_8X8_UNORM_SRGB) == bitsOf(rachis::Format::astc8x8UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_10X5_UNORM) == bitsOf(rachis::Format::astc10x5Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_10X5_UNORM_SRGB) == bitsOf(rachis::Format::astc10x5UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_10X6_UNORM) == bitsOf(rachis::Format::astc10x6Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_10X6_UNORM_SRGB) == bitsOf(rachis::Format::astc10x6UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_10X8_UNORM) == bitsOf(rachis::Format::astc10x8Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_10X8_UNORM_SRGB) == bitsOf(rachis::Format::astc10x8UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_10X10_UNORM) == bitsOf(rachis::Format::astc10x10Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_10X10_UNORM_SRGB) == bitsOf(rachis::Format::astc10x10UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_12X10_UNORM) == bitsOf(rachis::Format::astc12x10Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_12X10_UNORM_SRGB) == bitsOf(rachis::Format::astc12x10UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_12X12_UNORM) == bitsOf(rachis::Format::astc12x12Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_ASTC_12X12_UNORM_SRGB) == bitsOf(rachis::Format::astc12x12UnormSrgb));
    static_assert(bitsOf(RACHIS_FORMAT_RGB10A2_UNORM) == bitsOf(rachis::Format::rgb10a2Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_RG11B10_UFLOAT) == bitsOf(rachis::Format::rg11b10Ufloat));
    static_assert(bitsOf(RACHIS_FORMAT_RGB9E5_UFLOAT) == bitsOf(rachis::Format::rgb9e5Ufloat));
    static_assert(bitsOf(RACHIS_FORMAT_R16_UNORM) == bitsOf(rachis::Format::r16Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_RG16_UNORM) == bitsOf(rachis::Format::rg16Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA16_UNORM) == bitsOf(rachis::Format::rgba16Unorm));
    static_assert(bitsOf(RACHIS_FORMAT_R8_SNORM) == bitsOf(rachis::Format::r8Snorm));
    static_assert(bitsOf(RACHIS_FORMAT_RG8_SNORM) == bitsOf(rachis::Format::rg8Snorm));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA8_SNORM) == bitsOf(rachis::Format::rgba8Snorm));
    static_assert(bitsOf(RACHIS_FORMAT_R16_SNORM) == bitsOf(rachis::Format::r16Snorm));
    static_assert(bitsOf(RACHIS_FORMAT_RG16_SNORM) == bitsOf(rachis::Format::rg16Snorm));
    static_assert(bitsOf(RACHIS_FORMAT_RGBA16_SNORM) == bitsOf(rachis::Format::rgba16Snorm));
    static_assert(bitsOf(RACHIS_FORMAT_S8_UINT) == bitsOf(rachis::Format::s8Uint));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_TEXTURE_1D) == bitsOf(rachis::FormatFeature::texture1D));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_TEXTURE_2D) == bitsOf(rachis::FormatFeature::texture2D));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_TEXTURE_3D) == bitsOf(rachis::FormatFeature::texture3D));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_CUBE) == bitsOf(rachis::FormatFeature::cube));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_SAMPLED) == bitsOf(rachis::FormatFeature::sampled));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_FILTERABLE) == bitsOf(rachis::FormatFeature::filterable));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_STORAGE_READ) == bitsOf(rachis::FormatFeature::storageRead));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_STORAGE_WRITE) == bitsOf(rachis::FormatFeature::storageWrite));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_COLOR_ATTACHMENT) == bitsOf(rachis::FormatFeature::colorAttachment));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT) ==
                  bitsOf(rachis::FormatFeature::depthStencilAttachment));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_BLENDABLE) == bitsOf(rachis::FormatFeature::blendable));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_COPY_SOURCE) == bitsOf(rachis::FormatFeature::copySource));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_COPY_DESTINATION) == bitsOf(rachis::FormatFeature::copyDestination));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_MULTISAMPLE_RESOLVE) ==
                  bitsOf(rachis::FormatFeature::multisampleResolve));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_VIEW_FORMAT_REINTERPRETATION) ==
                  bitsOf(rachis::FormatFeature::viewFormatReinterpretation));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_LOGIC_OPERATION) == bitsOf(rachis::FormatFeature::logicOperation));
    static_assert(bitsOf(RACHIS_FORMAT_FEATURE_MULTISAMPLE_LOAD) == bitsOf(rachis::FormatFeature::multisampleLoad));
    static_assert(bitsOf(RACHIS_SAMPLE_COUNT_1_BIT) == bitsOf(rachis::SampleCountMask::x1));
    static_assert(bitsOf(RACHIS_SAMPLE_COUNT_2_BIT) == bitsOf(rachis::SampleCountMask::x2));
    static_assert(bitsOf(RACHIS_SAMPLE_COUNT_4_BIT) == bitsOf(rachis::SampleCountMask::x4));
    static_assert(bitsOf(RACHIS_SAMPLE_COUNT_8_BIT) == bitsOf(rachis::SampleCountMask::x8));
    static_assert(bitsOf(RACHIS_RESOLVE_MODE_AVERAGE_BIT) == bitsOf(rachis::ResolveModeMask::average));
    static_assert(bitsOf(RACHIS_RESOLVE_MODE_MINIMUM_BIT) == bitsOf(rachis::ResolveModeMask::minimum));
    static_assert(bitsOf(RACHIS_RESOLVE_MODE_MAXIMUM_BIT) == bitsOf(rachis::ResolveModeMask::maximum));
    static_assert(bitsOf(RACHIS_STAGE_ALL) == bitsOf(rachis::PipelineStage::all));
    static_assert(bitsOf(RACHIS_STAGE_DRAW) == bitsOf(rachis::PipelineStage::draw));
    static_assert(bitsOf(RACHIS_STAGE_VERTEX_INPUT) == bitsOf(rachis::PipelineStage::vertexInput));
    static_assert(bitsOf(RACHIS_STAGE_VERTEX_SHADER) == bitsOf(rachis::PipelineStage::vertexShader));
    static_assert(bitsOf(RACHIS_STAGE_PIXEL_SHADER) == bitsOf(rachis::PipelineStage::pixelShader));
    static_assert(bitsOf(RACHIS_STAGE_COMPUTE_SHADER) == bitsOf(rachis::PipelineStage::computeShader));
    static_assert(bitsOf(RACHIS_STAGE_COPY) == bitsOf(rachis::PipelineStage::copy));
    static_assert(bitsOf(RACHIS_STAGE_RESOLVE) == bitsOf(rachis::PipelineStage::resolve));
    static_assert(bitsOf(RACHIS_STAGE_RENDER_TARGET) == bitsOf(rachis::PipelineStage::renderTarget));
    static_assert(bitsOf(RACHIS_STAGE_DEPTH_STENCIL) == bitsOf(rachis::PipelineStage::depthStencil));
    static_assert(bitsOf(RACHIS_STAGE_INDIRECT) == bitsOf(rachis::PipelineStage::indirect));
    static_assert(bitsOf(RACHIS_STAGE_TASK_SHADER) == bitsOf(rachis::PipelineStage::taskShader));
    static_assert(bitsOf(RACHIS_STAGE_MESH_SHADER) == bitsOf(rachis::PipelineStage::meshShader));
    static_assert(bitsOf(RACHIS_STAGE_CONDITIONAL_EXECUTION) == bitsOf(rachis::PipelineStage::conditionalExecution));
    static_assert(bitsOf(RACHIS_ACCESS_COMMON) == bitsOf(rachis::Access::common));
    static_assert(bitsOf(RACHIS_ACCESS_VERTEX_BUFFER) == bitsOf(rachis::Access::vertexBuffer));
    static_assert(bitsOf(RACHIS_ACCESS_CONSTANT_BUFFER) == bitsOf(rachis::Access::constantBuffer));
    static_assert(bitsOf(RACHIS_ACCESS_INDEX_BUFFER) == bitsOf(rachis::Access::indexBuffer));
    static_assert(bitsOf(RACHIS_ACCESS_SHADER_RESOURCE) == bitsOf(rachis::Access::shaderResource));
    static_assert(bitsOf(RACHIS_ACCESS_UNORDERED_ACCESS) == bitsOf(rachis::Access::unorderedAccess));
    static_assert(bitsOf(RACHIS_ACCESS_COPY_SOURCE) == bitsOf(rachis::Access::copySource));
    static_assert(bitsOf(RACHIS_ACCESS_COPY_DESTINATION) == bitsOf(rachis::Access::copyDestination));
    static_assert(bitsOf(RACHIS_ACCESS_INDIRECT_ARGUMENT) == bitsOf(rachis::Access::indirectArgument));
    static_assert(bitsOf(RACHIS_ACCESS_RENDER_TARGET) == bitsOf(rachis::Access::renderTarget));
    static_assert(bitsOf(RACHIS_ACCESS_DEPTH_STENCIL_READ) == bitsOf(rachis::Access::depthStencilRead));
    static_assert(bitsOf(RACHIS_ACCESS_DEPTH_STENCIL_WRITE) == bitsOf(rachis::Access::depthStencilWrite));
    static_assert(bitsOf(RACHIS_ACCESS_RESOLVE_SOURCE) == bitsOf(rachis::Access::resolveSource));
    static_assert(bitsOf(RACHIS_ACCESS_RESOLVE_DESTINATION) == bitsOf(rachis::Access::resolveDestination));
    static_assert(bitsOf(RACHIS_ACCESS_PREDICATE) == bitsOf(rachis::Access::predicate));
    static_assert(bitsOf(RACHIS_LAYOUT_UNDEFINED) == bitsOf(rachis::TextureLayout::undefined));
    static_assert(bitsOf(RACHIS_LAYOUT_COMMON) == bitsOf(rachis::TextureLayout::common));
    static_assert(bitsOf(RACHIS_LAYOUT_PRESENT) == bitsOf(rachis::TextureLayout::present));
    static_assert(bitsOf(RACHIS_LAYOUT_SHADER_RESOURCE) == bitsOf(rachis::TextureLayout::shaderResource));
    static_assert(bitsOf(RACHIS_LAYOUT_UNORDERED_ACCESS) == bitsOf(rachis::TextureLayout::unorderedAccess));
    static_assert(bitsOf(RACHIS_LAYOUT_RENDER_TARGET) == bitsOf(rachis::TextureLayout::renderTarget));
    static_assert(bitsOf(RACHIS_LAYOUT_DEPTH_STENCIL_WRITE) == bitsOf(rachis::TextureLayout::depthStencilWrite));
    static_assert(bitsOf(RACHIS_LAYOUT_DEPTH_STENCIL_READ) == bitsOf(rachis::TextureLayout::depthStencilRead));
    static_assert(bitsOf(RACHIS_LAYOUT_COPY_SOURCE) == bitsOf(rachis::TextureLayout::copySource));
    static_assert(bitsOf(RACHIS_LAYOUT_COPY_DESTINATION) == bitsOf(rachis::TextureLayout::copyDestination));
    static_assert(bitsOf(RACHIS_LAYOUT_RESOLVE_SOURCE) == bitsOf(rachis::TextureLayout::resolveSource));
    static_assert(bitsOf(RACHIS_LAYOUT_RESOLVE_DESTINATION) == bitsOf(rachis::TextureLayout::resolveDestination));
    static_assert(bitsOf(RACHIS_TEXTURE_COPY_SOURCE) == bitsOf(rachis::TextureUsage::copySource));
    static_assert(bitsOf(RACHIS_TEXTURE_COPY_DESTINATION) == bitsOf(rachis::TextureUsage::copyDestination));
    static_assert(bitsOf(RACHIS_TEXTURE_SAMPLED) == bitsOf(rachis::TextureUsage::sampled));
    static_assert(bitsOf(RACHIS_TEXTURE_STORAGE_WRITE_ONLY) == bitsOf(rachis::TextureUsage::storageWriteOnly));
    static_assert(bitsOf(RACHIS_TEXTURE_STORAGE) == bitsOf(rachis::TextureUsage::storage));
    static_assert(bitsOf(RACHIS_TEXTURE_RENDER_TARGET) == bitsOf(rachis::TextureUsage::renderTarget));
    static_assert(bitsOf(RACHIS_TEXTURE_DEPTH_STENCIL) == bitsOf(rachis::TextureUsage::depthStencil));
    static_assert(bitsOf(RACHIS_TEXTURE_3D) == bitsOf(rachis::TextureDimension::texture3D));
    static_assert(bitsOf(RACHIS_BINDING_SAMPLED_TEXTURE) == bitsOf(rachis::BindingType::sampledTexture));
    static_assert(bitsOf(RACHIS_BINDING_STORAGE_TEXTURE) == bitsOf(rachis::BindingType::storageTexture));
    static_assert(bitsOf(RACHIS_BINDING_UNIFORM_TEXEL_BUFFER) == bitsOf(rachis::BindingType::uniformTexelBuffer));
    static_assert(bitsOf(RACHIS_BINDING_STORAGE_TEXEL_BUFFER) ==
                  bitsOf(rachis::ShaderResourceType::storageTexelBuffer));
    static_assert(bitsOf(RACHIS_BINDING_SAMPLER) == bitsOf(rachis::BindingType::sampler));
    static_assert(bitsOf(RACHIS_BINDING_MULTISAMPLED_TEXTURE) == bitsOf(rachis::BindingType::multisampledTexture));
    static_assert(bitsOf(RACHIS_BINDING_MULTISAMPLED_TEXTURE) ==
                  bitsOf(rachis::ShaderResourceType::multisampledTexture));
    static_assert(bitsOf(RACHIS_BINDING_FLAG_PARTIALLY_BOUND) == bitsOf(rachis::BindingFlag::partiallyBound));
    static_assert(bitsOf(RACHIS_BINDING_FLAG_VARIABLE_DESCRIPTOR_COUNT) ==
                  bitsOf(rachis::BindingFlag::variableDescriptorCount));
    static_assert(bitsOf(RACHIS_BINDING_FLAG_UPDATE_AFTER_BIND) == bitsOf(rachis::BindingFlag::updateAfterBind));
    static_assert(RACHIS_UNBOUNDED_BINDING_COUNT == rachis::unboundedBindingCount);
    static_assert(bitsOf(RACHIS_SHADER_VERTEX) == bitsOf(rachis::ShaderStage::vertex));
    static_assert(bitsOf(RACHIS_SHADER_PIXEL) == bitsOf(rachis::ShaderStage::pixel));
    static_assert(bitsOf(RACHIS_SHADER_COMPUTE) == bitsOf(rachis::ShaderStage::compute));
    static_assert(bitsOf(RACHIS_SHADER_TASK) == bitsOf(rachis::ShaderStage::task));
    static_assert(bitsOf(RACHIS_SHADER_MESH) == bitsOf(rachis::ShaderStage::mesh));
    static_assert(bitsOf(RACHIS_SHADER_ALL) ==
                  bitsOf(rachis::ShaderStage::vertex | rachis::ShaderStage::pixel | rachis::ShaderStage::compute |
                         rachis::ShaderStage::task | rachis::ShaderStage::mesh));
    static_assert(bitsOf(RACHIS_STORAGE_TEXTURE_CLEAR_FLOAT32) == bitsOf(rachis::StorageTextureClearType::float32));
    static_assert(bitsOf(RACHIS_STORAGE_TEXTURE_CLEAR_UINT32) == bitsOf(rachis::StorageTextureClearType::uint32));
    static_assert(bitsOf(RACHIS_STORAGE_TEXTURE_CLEAR_SINT32) == bitsOf(rachis::StorageTextureClearType::sint32));
    static_assert(sizeof(rachis_dispatch_indirect_arguments) == sizeof(rachis::DispatchIndirectArguments));
    static_assert(sizeof(rachis_draw_indirect_arguments) == sizeof(rachis::DrawIndirectArguments));
    static_assert(sizeof(rachis_draw_indexed_indirect_arguments) == sizeof(rachis::DrawIndexedIndirectArguments));
    static_assert(bitsOf(RACHIS_BLEND_ONE_MINUS_SOURCE1_ALPHA) == bitsOf(rachis::BlendFactor::oneMinusSource1Alpha));
    static_assert(bitsOf(RACHIS_COMPARE_LESS) == bitsOf(rachis::CompareOperation::less));
    static_assert(bitsOf(RACHIS_COMPARE_ALWAYS) == bitsOf(rachis::CompareOperation::always));
    static_assert(bitsOf(RACHIS_STENCIL_OP_KEEP) == bitsOf(rachis::StencilOperation::keep));
    static_assert(bitsOf(RACHIS_STENCIL_OP_ZERO) == bitsOf(rachis::StencilOperation::zero));
    static_assert(bitsOf(RACHIS_STENCIL_OP_REPLACE) == bitsOf(rachis::StencilOperation::replace));
    static_assert(bitsOf(RACHIS_STENCIL_OP_INCREMENT_CLAMP) == bitsOf(rachis::StencilOperation::incrementClamp));
    static_assert(bitsOf(RACHIS_STENCIL_OP_DECREMENT_CLAMP) == bitsOf(rachis::StencilOperation::decrementClamp));
    static_assert(bitsOf(RACHIS_STENCIL_OP_INVERT) == bitsOf(rachis::StencilOperation::invert));
    static_assert(bitsOf(RACHIS_STENCIL_OP_INCREMENT_WRAP) == bitsOf(rachis::StencilOperation::incrementWrap));
    static_assert(bitsOf(RACHIS_STENCIL_OP_DECREMENT_WRAP) == bitsOf(rachis::StencilOperation::decrementWrap));
    static_assert(bitsOf(RACHIS_STENCIL_FACE_FRONT) == bitsOf(rachis::StencilFace::front));
    static_assert(bitsOf(RACHIS_STENCIL_FACE_BACK) == bitsOf(rachis::StencilFace::back));
    static_assert(bitsOf(RACHIS_STENCIL_FACE_FRONT_AND_BACK) == bitsOf(rachis::StencilFace::frontAndBack));
    static_assert(bitsOf(RACHIS_PREDICATE_EQUAL_ZERO) == bitsOf(rachis::PredicateOperation::equalZero));
    static_assert(bitsOf(RACHIS_PREDICATE_NOT_EQUAL_ZERO) == bitsOf(rachis::PredicateOperation::notEqualZero));
    static_assert(bitsOf(RACHIS_BLEND_OP_MAXIMUM) == bitsOf(rachis::BlendOperation::maximum));
    static_assert(bitsOf(RACHIS_CULL_BACK) == bitsOf(rachis::CullMode::back));
    static_assert(bitsOf(RACHIS_TOPOLOGY_TRIANGLE_STRIP) == bitsOf(rachis::PrimitiveTopology::triangleStrip));
    static_assert(bitsOf(RACHIS_VIEW_USAGE_DEPTH_STENCIL) == bitsOf(rachis::TextureViewUsage::depthStencil));
    static_assert(bitsOf(RACHIS_VIEW_CUBE_ARRAY) == bitsOf(rachis::TextureViewDimension::cubeArray));
    static_assert(bitsOf(RACHIS_ASPECT_STENCIL) == bitsOf(rachis::TextureAspect::stencil));
    static_assert(bitsOf(RACHIS_LOAD_OP_DISCARD) == bitsOf(rachis::LoadOperation::discard));
    static_assert(bitsOf(RACHIS_STORE_OP_DISCARD) == bitsOf(rachis::StoreOperation::discard));
    static_assert(bitsOf(RACHIS_SURFACE_WIN32) == bitsOf(rachis::SurfaceKind::win32));
    static_assert(bitsOf(RACHIS_SURFACE_WAYLAND) == bitsOf(rachis::SurfaceKind::wayland));
    static_assert(bitsOf(RACHIS_SURFACE_XCB) == bitsOf(rachis::SurfaceKind::xcb));
    static_assert(bitsOf(RACHIS_SURFACE_CA_METAL_LAYER) == bitsOf(rachis::SurfaceKind::caMetalLayer));
    static_assert(bitsOf(RACHIS_SURFACE_WIN32_COMPOSITION) == bitsOf(rachis::SurfaceKind::win32Composition));
    static_assert(bitsOf(RACHIS_COLOR_SPACE_HDR10_ST2084) == bitsOf(rachis::SurfaceColorSpace::hdr10St2084));
    static_assert(bitsOf(RACHIS_PRESENT_FIFO) == bitsOf(rachis::PresentMode::fifo));
    static_assert(bitsOf(RACHIS_PRESENT_IMMEDIATE) == bitsOf(rachis::PresentMode::immediate));
    static_assert(bitsOf(RACHIS_PRESENT_MODE_FIFO_BIT) == bitsOf(rachis::PresentModeMask::fifo));
    static_assert(bitsOf(RACHIS_PRESENT_MODE_IMMEDIATE_BIT) == bitsOf(rachis::PresentModeMask::immediate));
    static_assert(bitsOf(RACHIS_PRESENT_MODE_FIFO_BIT) == 1U << bitsOf(RACHIS_PRESENT_FIFO));
    static_assert(bitsOf(RACHIS_PRESENT_MODE_IMMEDIATE_BIT) == 1U << bitsOf(RACHIS_PRESENT_IMMEDIATE));
    static_assert(RACHIS_REMAINING_SUBRESOURCES == rachis::remainingSubresources);
    static_assert(RACHIS_WHOLE_SIZE == rachis::wholeResource);
    static_assert(bitsOf(RACHIS_INDEX_FORMAT_UINT8) == bitsOf(rachis::IndexFormat::uint8));
    static_assert(bitsOf(RACHIS_STRIP_INDEX_UINT8) == bitsOf(rachis::IndexFormat::uint8) + 1U);
    static_assert(bitsOf(RACHIS_LINE_RASTERIZATION_AUTOMATIC) == bitsOf(rachis::LineRasterizationMode::automatic));
    static_assert(bitsOf(RACHIS_LINE_RASTERIZATION_RECTANGULAR) == bitsOf(rachis::LineRasterizationMode::rectangular));
    static_assert(bitsOf(RACHIS_LINE_RASTERIZATION_BRESENHAM) == bitsOf(rachis::LineRasterizationMode::bresenham));
    static_assert(bitsOf(RACHIS_LINE_RASTERIZATION_SMOOTH) == bitsOf(rachis::LineRasterizationMode::smooth));
    static_assert(bitsOf(RACHIS_INDEX_FORMAT_UINT16) == bitsOf(rachis::IndexFormat::uint16));
    static_assert(bitsOf(RACHIS_INDEX_FORMAT_UINT32) == bitsOf(rachis::IndexFormat::uint32));
    static_assert(bitsOf(RACHIS_STRIP_INDEX_UINT16) == bitsOf(rachis::IndexFormat::uint16) + 1U);
    static_assert(bitsOf(RACHIS_STRIP_INDEX_UINT32) == bitsOf(rachis::IndexFormat::uint32) + 1U);
    static_assert(bitsOf(RACHIS_VERTEX_STEP_VERTEX) == bitsOf(rachis::VertexStepMode::vertex));
    static_assert(bitsOf(RACHIS_VERTEX_STEP_INSTANCE) == bitsOf(rachis::VertexStepMode::instance));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_FLOAT32) == bitsOf(rachis::VertexFormat::float32));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_FLOAT32X2) == bitsOf(rachis::VertexFormat::float32x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_FLOAT32X3) == bitsOf(rachis::VertexFormat::float32x3));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_FLOAT32X4) == bitsOf(rachis::VertexFormat::float32x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UINT32) == bitsOf(rachis::VertexFormat::uint32));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UINT32X2) == bitsOf(rachis::VertexFormat::uint32x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UINT32X3) == bitsOf(rachis::VertexFormat::uint32x3));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UINT32X4) == bitsOf(rachis::VertexFormat::uint32x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SINT32) == bitsOf(rachis::VertexFormat::sint32));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SINT32X2) == bitsOf(rachis::VertexFormat::sint32x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SINT32X3) == bitsOf(rachis::VertexFormat::sint32x3));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SINT32X4) == bitsOf(rachis::VertexFormat::sint32x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UINT8X2) == bitsOf(rachis::VertexFormat::uint8x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UINT8X4) == bitsOf(rachis::VertexFormat::uint8x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SINT8X2) == bitsOf(rachis::VertexFormat::sint8x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SINT8X4) == bitsOf(rachis::VertexFormat::sint8x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UNORM8X2) == bitsOf(rachis::VertexFormat::unorm8x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UNORM8X4) == bitsOf(rachis::VertexFormat::unorm8x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SNORM8X2) == bitsOf(rachis::VertexFormat::snorm8x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SNORM8X4) == bitsOf(rachis::VertexFormat::snorm8x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UINT16X2) == bitsOf(rachis::VertexFormat::uint16x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UINT16X4) == bitsOf(rachis::VertexFormat::uint16x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SINT16X2) == bitsOf(rachis::VertexFormat::sint16x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SINT16X4) == bitsOf(rachis::VertexFormat::sint16x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UNORM16X2) == bitsOf(rachis::VertexFormat::unorm16x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_UNORM16X4) == bitsOf(rachis::VertexFormat::unorm16x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SNORM16X2) == bitsOf(rachis::VertexFormat::snorm16x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_SNORM16X4) == bitsOf(rachis::VertexFormat::snorm16x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_FLOAT16X2) == bitsOf(rachis::VertexFormat::float16x2));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_FLOAT16X4) == bitsOf(rachis::VertexFormat::float16x4));
    static_assert(bitsOf(RACHIS_VERTEX_FORMAT_FLOAT16X4) + 1U == rachis::vertexFormatCount);
    static_assert(RACHIS_MAX_VERTEX_BUFFERS == rachis::maxVertexBuffers);
    static_assert(RACHIS_MAX_VERTEX_ATTRIBUTES == rachis::maxVertexAttributes);
    static_assert(RACHIS_PRESENT_TIMING_MIN_HISTORY == rachis::presentTimingMinHistory);
    static_assert(RACHIS_PRESENT_TIMING_DISPLAYED == static_cast<std::uint32_t>(rachis::PresentTimingFlags::displayed));
    static_assert(RACHIS_PRESENT_TIMING_DROPPED == static_cast<std::uint32_t>(rachis::PresentTimingFlags::dropped));
    static_assert(RACHIS_PRESENT_TIMING_ESTIMATED == static_cast<std::uint32_t>(rachis::PresentTimingFlags::estimated));
    static_assert(RACHIS_PRESENT_TIMING_HIDDEN == static_cast<std::uint32_t>(rachis::PresentTimingFlags::hidden));

    constexpr std::uint32_t knownStages =
        RACHIS_STAGE_ALL | RACHIS_STAGE_DRAW | RACHIS_STAGE_VERTEX_INPUT | RACHIS_STAGE_VERTEX_SHADER |
        RACHIS_STAGE_PIXEL_SHADER | RACHIS_STAGE_COMPUTE_SHADER | RACHIS_STAGE_COPY | RACHIS_STAGE_RESOLVE |
        RACHIS_STAGE_RENDER_TARGET | RACHIS_STAGE_DEPTH_STENCIL | RACHIS_STAGE_INDIRECT | RACHIS_STAGE_TASK_SHADER |
        RACHIS_STAGE_MESH_SHADER | RACHIS_STAGE_CONDITIONAL_EXECUTION;
    constexpr std::uint32_t knownAccess =
        RACHIS_ACCESS_COMMON | RACHIS_ACCESS_VERTEX_BUFFER | RACHIS_ACCESS_CONSTANT_BUFFER |
        RACHIS_ACCESS_INDEX_BUFFER | RACHIS_ACCESS_SHADER_RESOURCE | RACHIS_ACCESS_UNORDERED_ACCESS |
        RACHIS_ACCESS_COPY_SOURCE | RACHIS_ACCESS_COPY_DESTINATION | RACHIS_ACCESS_INDIRECT_ARGUMENT |
        RACHIS_ACCESS_RENDER_TARGET | RACHIS_ACCESS_DEPTH_STENCIL_READ | RACHIS_ACCESS_DEPTH_STENCIL_WRITE |
        RACHIS_ACCESS_RESOLVE_SOURCE | RACHIS_ACCESS_RESOLVE_DESTINATION | RACHIS_ACCESS_PREDICATE;
    constexpr std::uint32_t knownTextureUsage =
        RACHIS_TEXTURE_COPY_SOURCE | RACHIS_TEXTURE_COPY_DESTINATION | RACHIS_TEXTURE_SAMPLED | RACHIS_TEXTURE_STORAGE |
        RACHIS_TEXTURE_STORAGE_WRITE_ONLY | RACHIS_TEXTURE_INPUT_ATTACHMENT | RACHIS_TEXTURE_TRANSIENT_ATTACHMENT |
        RACHIS_TEXTURE_RENDER_TARGET | RACHIS_TEXTURE_DEPTH_STENCIL;
    constexpr std::uint32_t knownBindingFlags = RACHIS_BINDING_FLAG_PARTIALLY_BOUND |
                                                RACHIS_BINDING_FLAG_VARIABLE_DESCRIPTOR_COUNT |
                                                RACHIS_BINDING_FLAG_UPDATE_AFTER_BIND;

    [[nodiscard]] rachis::detail::MonotonicIdentitySource& activeTokenSource() noexcept
    {
#ifdef RACHIS_TESTING
        if (auto* const overrideSource = tokenSourceOverride.load(std::memory_order_acquire); overrideSource != nullptr)
        {
            return *overrideSource;
        }
#endif
        return nextToken;
    }

    [[nodiscard]] std::string_view optionalString(const char* value) noexcept
    {
        return value == nullptr ? std::string_view{} : std::string_view{value};
    }

    [[nodiscard]] rachis_status statusOf(rachis::ErrorCode code) noexcept
    {
        switch (code)
        {
        case rachis::ErrorCode::invalidArgument:
            return RACHIS_STATUS_INVALID_ARGUMENT;
        case rachis::ErrorCode::unsupported:
            return RACHIS_STATUS_UNSUPPORTED;
        case rachis::ErrorCode::backendUnavailable:
            return RACHIS_STATUS_BACKEND_UNAVAILABLE;
        case rachis::ErrorCode::adapterNotFound:
            return RACHIS_STATUS_ADAPTER_NOT_FOUND;
        case rachis::ErrorCode::deviceCreationFailed:
            return RACHIS_STATUS_DEVICE_CREATION_FAILED;
        case rachis::ErrorCode::resourceExhausted:
            return RACHIS_STATUS_RESOURCE_EXHAUSTED;
        case rachis::ErrorCode::invalidState:
            return RACHIS_STATUS_INVALID_STATE;
        case rachis::ErrorCode::deviceLost:
            return RACHIS_STATUS_DEVICE_LOST;
        case rachis::ErrorCode::outOfMemory:
            return RACHIS_STATUS_OUT_OF_MEMORY;
        case rachis::ErrorCode::nativeFailure:
            return RACHIS_STATUS_NATIVE_FAILURE;
        case rachis::ErrorCode::validationError:
            return RACHIS_STATUS_VALIDATION_ERROR;
        case rachis::ErrorCode::pipelineCacheMiss:
            return RACHIS_STATUS_PIPELINE_CACHE_MISS;
        case rachis::ErrorCode::notReady:
            return RACHIS_STATUS_NOT_READY;
        case rachis::ErrorCode::timeout:
            return RACHIS_STATUS_TIMEOUT;
        }
        return RACHIS_STATUS_NATIVE_FAILURE;
    }

    [[nodiscard]] std::uint32_t diagnosticSeverityOf(rachis::DiagnosticSeverity severity) noexcept
    {
        switch (severity)
        {
        case rachis::DiagnosticSeverity::information:
            return RACHIS_DIAGNOSTIC_INFORMATION;
        case rachis::DiagnosticSeverity::warning:
            return RACHIS_DIAGNOSTIC_WARNING;
        case rachis::DiagnosticSeverity::error:
            return RACHIS_DIAGNOSTIC_ERROR;
        case rachis::DiagnosticSeverity::corruption:
            return RACHIS_DIAGNOSTIC_CORRUPTION;
        }
        return RACHIS_DIAGNOSTIC_ERROR;
    }

    [[nodiscard]] std::uint32_t presentStatusOf(rachis::PresentStatus status) noexcept
    {
        switch (status)
        {
        case rachis::PresentStatus::presented:
            return RACHIS_PRESENT_STATUS_PRESENTED;
        case rachis::PresentStatus::occluded:
            return RACHIS_PRESENT_STATUS_OCCLUDED;
        case rachis::PresentStatus::surfaceOutOfDate:
            return RACHIS_PRESENT_STATUS_SURFACE_OUT_OF_DATE;
        }
        return RACHIS_PRESENT_STATUS_SURFACE_OUT_OF_DATE;
    }

    [[nodiscard]] constexpr bool validBindingType(std::uint32_t type) noexcept
    {
        return type <= RACHIS_BINDING_SAMPLER || type == RACHIS_BINDING_UNIFORM_TEXEL_BUFFER ||
               type == RACHIS_BINDING_STORAGE_TEXEL_BUFFER || type == RACHIS_BINDING_COMBINED_TEXTURE_SAMPLER ||
               type == RACHIS_BINDING_INPUT_ATTACHMENT || type == RACHIS_BINDING_MULTISAMPLED_TEXTURE;
    }

    [[nodiscard]] std::optional<rachis::Format> nativeFormat(std::uint32_t format) noexcept
    {
        if (format == RACHIS_FORMAT_UNKNOWN || format > RACHIS_FORMAT_S8_UINT)
        {
            return std::nullopt;
        }
        return static_cast<rachis::Format>(format);
    }

    inline constexpr std::uint32_t maxCViewFormats = 16;

    [[nodiscard]] std::optional<std::vector<rachis::Format>> nativeViewFormats(const std::uint32_t* formats,
                                                                               std::uint32_t count,
                                                                               std::uint32_t reserved)
    {
        if (reserved != 0 || (count != 0 && formats == nullptr) || count > maxCViewFormats)
        {
            return std::nullopt;
        }
        std::vector<rachis::Format> native;
        native.reserve(count);
        for (std::uint32_t index = 0; index < count; ++index)
        {
            const auto format = nativeFormat(formats[index]);
            if (!format)
            {
                return std::nullopt;
            }
            native.push_back(*format);
        }
        return native;
    }

    [[nodiscard]] std::uint32_t formatOf(rachis::Format format) noexcept
    {
        const auto raw = static_cast<std::uint32_t>(format);
        return raw <= RACHIS_FORMAT_S8_UINT ? raw : RACHIS_FORMAT_UNKNOWN;
    }

    [[nodiscard]] bool validStages(std::uint32_t stages) noexcept
    {
        return (stages & ~knownStages) == 0;
    }

    [[nodiscard]] bool validAccess(std::uint32_t access) noexcept
    {
        return (access & ~knownAccess) == 0;
    }

    [[nodiscard]] std::uint32_t maxSamplerAnisotropy(const rachis::DeviceCapabilities& capabilities) noexcept
    {
        return std::clamp(capabilities.limits.maxSamplerAnisotropy, 1U, 16U);
    }

    [[nodiscard]] bool validLayout(std::uint32_t layout) noexcept
    {
        return layout <= RACHIS_LAYOUT_RESOLVE_DESTINATION;
    }

    [[nodiscard]] bool validAspect(std::uint32_t aspect) noexcept
    {
        return aspect <= RACHIS_ASPECT_STENCIL;
    }

    [[nodiscard]] rachis::TextureSubresource subresourceOf(const rachis_buffer_texture_region& region) noexcept
    {
        return rachis::TextureSubresource{.mipLevel = region.mip_level,
                                          .arrayLayer = region.array_layer,
                                          .aspect = static_cast<rachis::TextureAspect>(region.aspect)};
    }

    [[nodiscard]] rachis::BufferTextureCopyRegion regionOf(const rachis_buffer_texture_region& region) noexcept
    {
        return rachis::BufferTextureCopyRegion{
            .bufferOffset = region.buffer_offset,
            .bytesPerRow = region.bytes_per_row,
            .rowsPerImage = region.rows_per_image,
            .textureSubresource = subresourceOf(region),
            .textureOrigin = {.x = region.x, .y = region.y, .z = region.z},
            .extent = {.width = region.width, .height = region.height, .depth = region.depth},
        };
    }

    [[nodiscard]] rachis_status fail(rachis_error* error,
                                     rachis_status code,
                                     std::string_view message,
                                     std::int64_t nativeCode = 0) noexcept
    {
        if (error != nullptr)
        {
            error->code = code;
            error->native_code = nativeCode;
            rachis::cabi::detail::copyText(error->message, message);
        }
        return code;
    }

    [[nodiscard]] rachis_status result(rachis_error* error, const rachis::Error& value) noexcept
    {
        return fail(error, statusOf(value.code), value.message, value.nativeCode);
    }

    [[nodiscard]] rachis_status result(rachis_error* error, const rachis::Status& value) noexcept
    {
        if (value)
        {
            return RACHIS_STATUS_OK;
        }
        return result(error, value.error());
    }

    template<typename Action>
    [[nodiscard]] rachis_status boundary(rachis_error* error, Action&& action) noexcept
    {
        if (error != nullptr)
        {
            if (error->struct_size != sizeof(rachis_error))
            {
                return RACHIS_STATUS_ABI_MISMATCH;
            }
            error->code = RACHIS_STATUS_OK;
            error->native_code = 0;
            error->message[0] = '\0';
        }
        try
        {
            return std::forward<Action>(action)();
        }
        catch (const std::bad_alloc&)
        {
            return fail(error, RACHIS_STATUS_OUT_OF_MEMORY, "C ABI allocation failed");
        }
        catch (const std::exception& exception)
        {
            return fail(error, RACHIS_STATUS_NATIVE_FAILURE, exception.what());
        }
        catch (...)
        {
            return fail(error, RACHIS_STATUS_NATIVE_FAILURE, "unknown C++ exception");
        }
    }

    template<typename Desc>
    [[nodiscard]] bool validDesc(const Desc* desc) noexcept
    {
        return desc != nullptr && desc->struct_size == sizeof(Desc) && desc->abi_version == RACHIS_ABI_VERSION;
    }

    [[nodiscard]] bool validHostByteSpan(const void* bytes, std::uint64_t size) noexcept
    {
        if (bytes == nullptr || size == 0 || size == RACHIS_WHOLE_SIZE ||
            size > std::numeric_limits<std::size_t>::max() || size > std::numeric_limits<std::uintptr_t>::max())
        {
            return false;
        }
        const auto address = reinterpret_cast<std::uintptr_t>(bytes);
        return address <= std::numeric_limits<std::uintptr_t>::max() - static_cast<std::uintptr_t>(size);
    }

    [[nodiscard]] bool validHostBufferRange(std::uint64_t bufferSize, std::uint64_t offset, std::uint64_t size) noexcept
    {
        return offset < bufferSize && size != 0 && size <= bufferSize - offset;
    }

    [[nodiscard]] bool validMappedBufferRange(std::uint64_t bufferSize,
                                              std::uint64_t offset,
                                              std::uint64_t size) noexcept
    {
        return size == RACHIS_WHOLE_SIZE ? offset < bufferSize : validHostBufferRange(bufferSize, offset, size);
    }

    template<typename Value>
    [[nodiscard]] bool validArray(const Value* values, std::uint32_t count) noexcept
    {
        return count == 0 || values != nullptr;
    }

    using TokenTable = rachis::cabi::detail::CAbiSlotTable<Token>;

    [[nodiscard]] rachis_handle reserveToken(TokenTable& tokens, TokenKind kind, rachis_handle parent = 0)
    {
        return tokens.emplace(activeTokenSource(), Token{kind, 0, parent});
    }

    [[nodiscard]] const Token* findToken(const TokenTable& tokens, rachis_handle handle, TokenKind kind) noexcept
    {
        const auto* const entry = tokens.find(handle);
        return entry != nullptr && entry->kind == kind && entry->native != 0 ? entry : nullptr;
    }

    [[nodiscard]] const Token* findBuffer(const TokenTable& tokens, rachis_handle handle) noexcept
    {
        const auto* token = tokens.find(handle);
        return token && token->native && (token->kind == TokenKind::buffer || token->kind == TokenKind::bufferLease)
                   ? token
                   : nullptr;
    }

    [[nodiscard]] Token* findMutableToken(TokenTable& tokens, rachis_handle handle, TokenKind kind) noexcept
    {
        auto* const entry = tokens.find(handle);
        return entry != nullptr && entry->kind == kind && entry->native != 0 ? entry : nullptr;
    }

    [[nodiscard]] const Token* findTexture(const TokenTable& tokens, rachis_handle handle) noexcept
    {
        const auto* const entry = tokens.find(handle);
        if (entry == nullptr || entry->native == 0)
        {
            return nullptr;
        }
        switch (entry->kind)
        {
        case TokenKind::texture:
        case TokenKind::textureLease:
        case TokenKind::borrowedTexture:
            return entry;
        default:
            return nullptr;
        }
    }

    [[nodiscard]] const Token* findView(const TokenTable& tokens, rachis_handle handle) noexcept
    {
        const auto* const entry = tokens.find(handle);
        if (entry == nullptr || entry->native == 0)
        {
            return nullptr;
        }
        return entry->kind == TokenKind::textureView || entry->kind == TokenKind::borrowedView ? entry : nullptr;
    }

    [[nodiscard]] rachis_handle textureOwner(const TokenTable& tokens, rachis_handle handle) noexcept
    {
        const auto* const entry = tokens.find(handle);
        if (entry == nullptr || entry->native == 0)
        {
            return 0;
        }
        if (entry->kind == TokenKind::texture)
        {
            return handle;
        }
        return entry->kind == TokenKind::textureLease ? entry->parent : 0;
    }

    template<typename Destroy>
    [[nodiscard]] rachis_status destroyToken(
        rachis_device& device, TokenKind kind, rachis_handle handle, rachis_error* error, Destroy&& destroy);

    void writeAdapterInfo(rachis_adapter_info& output, const rachis::AdapterInfo& adapter)
    {
        output.backend = static_cast<std::uint32_t>(adapter.backend);
        output.id = adapter.id.value;
        output.vendor_id = adapter.vendorId;
        output.device_id = adapter.deviceId;
        output.type = static_cast<std::uint32_t>(adapter.type);
        output.reserved0 = 0;
        output.dedicated_video_memory = adapter.dedicatedVideoMemory;
        output.shared_system_memory = adapter.sharedSystemMemory;
        std::memset(output.name, 0, sizeof(output.name));
        rachis::cabi::detail::copyText(output.name, adapter.name);
    }

    void onDiagnostic(const rachis::DiagnosticMessage& message, void* userData) noexcept;

} // namespace

struct DiagnosticContext final
{
    rachis_diagnostic_callback callback;
    void* callbackUserData;
};

struct rachis_instance final
{
    std::shared_ptr<DiagnosticContext> diagnostics;
    rachis::Instance native;
};

struct rachis_instance_surface final
{
    std::shared_ptr<DiagnosticContext> diagnostics;
    rachis::InstanceSurface native;
};

struct rachis_device final
{
    std::shared_ptr<DiagnosticContext> diagnostics;
    rachis::Device native;

    rachis::cabi::detail::CAbiDeviceMutex mutex;
    // View publication and final parent retirement must agree on the owner token.
    std::shared_mutex textureLifetimeMutex;
    rachis::cabi::detail::CAbiSlotTable<Token> tokens;
    rachis::cabi::detail::CAbiSlotTable<CommandLease> commands;
    rachis::cabi::detail::CAbiSlotTable<rachis::TimelinePoint> timelines;

    rachis::cabi::detail::CAbiSlotTable<SwapchainEntry> swapchains;
};

namespace
{
    template<typename Lock, typename Operation>
    auto callUnlocked(Lock& lock, Operation&& operation)
    {
        lock.unlock();
        struct Relock final
        {
            Lock& lock;
            ~Relock()
            {
                lock.lock();
            }
        } relock{lock};
        return std::forward<Operation>(operation)();
    }

    template<typename Create>
    rachis_status createToken(rachis_device& device,
                              std::unique_lock<rachis::cabi::detail::CAbiDeviceMutex>& lock,
                              TokenKind kind,
                              rachis_handle* output,
                              rachis_error* error,
                              Create&& create)
    {
        const auto token = reserveToken(device.tokens, kind);
        if (token == 0)
        {
            return fail(error, RACHIS_STATUS_RESOURCE_EXHAUSTED, "C handle space exhausted");
        }
        try
        {
            auto created = callUnlocked(lock, [&]() -> decltype(create()) {
#ifdef RACHIS_TESTING
                if (auto injected = invokeNativeCallHook(rachis::cabi::detail::NativeCall::createObject); !injected)
                {
                    return std::unexpected(std::move(injected.error()));
                }
#endif
                return std::forward<Create>(create)();
            });
            if (!created)
            {
                device.tokens.erase(token);
                return result(error, created.error());
            }
            device.tokens.find(token)->native = created->identity;
            *output = token;
            return RACHIS_STATUS_OK;
        }
        catch (...)
        {
            device.tokens.erase(token);
            throw;
        }
    }

    template<typename Destroy>
    rachis_status destroyToken(
        rachis_device& device, TokenKind kind, rachis_handle handle, rachis_error* error, Destroy&& destroy)
    {
        const auto* token = findToken(device.tokens, handle, kind);
        if (token == nullptr)
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "handle type, owner, or lifetime mismatch");
        }
        const auto destroyed = std::forward<Destroy>(destroy)(token->native);
        if (!destroyed)
        {
            return result(error, destroyed.error());
        }
        device.tokens.erase(handle);
        return RACHIS_STATUS_OK;
    }

    void onDiagnostic(const rachis::DiagnosticMessage& message, void* userData) noexcept
    {
        auto* context = static_cast<DiagnosticContext*>(userData);
        if (context == nullptr || context->callback == nullptr)
        {
            return;
        }
        std::array<char, RACHIS_ERROR_MESSAGE_CAPACITY> buffer{};
        rachis::cabi::detail::copyText(buffer, message.description);
        const char* text = buffer.data();
        std::string whole;
        if (message.description.size() >= buffer.size())
        {
            try
            {
                whole.assign(message.description);
                text = whole.c_str();
            }
            catch (...)
            {
            }
        }
        try
        {
            context->callback(
                diagnosticSeverityOf(message.severity), message.nativeId, text, context->callbackUserData);
        }

        catch (...)
        {
        }
    }

    [[nodiscard]] rachis_status invalidHandle(rachis_error* error) noexcept
    {
        return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "handle type, owner, or lifetime mismatch");
    }

    [[nodiscard]] const SwapchainEntry* findSwapchain(const rachis_device& device, rachis_handle swapchain) noexcept
    {
        const auto* const entry = device.swapchains.find(swapchain);
        return entry != nullptr && entry->native.isValid() ? entry : nullptr;
    }

    [[nodiscard]] SwapchainEntry* findMutableSwapchain(rachis_device& device, rachis_handle swapchain) noexcept
    {
        auto* const entry = device.swapchains.find(swapchain);
        return entry != nullptr && entry->native.isValid() ? entry : nullptr;
    }

    struct SwapchainGateLock final
    {
        std::shared_ptr<rachis::detail::TimedMutex> gate;
        std::unique_lock<rachis::detail::TimedMutex> lock;
    };

    [[nodiscard]] SwapchainGateLock lockSwapchainGate(rachis_device& device, rachis_handle swapchain)
    {
        SwapchainGateLock held;
        {
            std::shared_lock const lock(device.mutex);
            const auto* const entry = findSwapchain(device, swapchain);
            if (entry == nullptr)
            {
                return held;
            }
            held.gate = entry->gate;
        }

        held.lock = std::unique_lock{*held.gate};
        return held;
    }

    [[nodiscard]] std::optional<SwapchainGateLock> lockSwapchainGate(rachis_device& device,
                                                                     rachis_handle swapchain,
                                                                     const rachis::detail::AcquireDeadline& deadline)
    {
        SwapchainGateLock held;
        {
            const auto lock = deadline.lockShared(device.mutex);
            if (!lock.owns_lock())
            {
                return std::nullopt;
            }
            const auto* const entry = findSwapchain(device, swapchain);
            if (entry == nullptr)
            {
                return held;
            }
            held.gate = entry->gate;
        }

        held.lock = deadline.lock(*held.gate);
        if (!held.lock.owns_lock())
        {
            return std::nullopt;
        }
        return held;
    }

    [[nodiscard]] std::optional<rachis_status> rejectLostDevice(const rachis_device& device,
                                                                rachis_error* error) noexcept
    {
        if (device.native.operationalState() != rachis::DeviceOperationalState::lost)
        {
            return std::nullopt;
        }
        try
        {
            if (const auto loss = device.native.deviceLossError())
            {
                return fail(error, RACHIS_STATUS_DEVICE_LOST, loss->message, loss->nativeCode);
            }
        }

        catch (...)
        {
        }
        return fail(error, RACHIS_STATUS_DEVICE_LOST, "the device is lost");
    }

    [[nodiscard]] rachis_status releaseTextureDependent(rachis_device& device,
                                                        rachis_handle dependent,
                                                        rachis_error* error)
    {
        const auto owner = device.tokens.find(dependent)->parent;
        auto& ownerToken = *device.tokens.find(owner);
        if (ownerToken.kind == TokenKind::retiredTexture && ownerToken.dependents == 1)
        {
#ifdef RACHIS_TESTING
            if (auto injected = invokeNativeCallHook(rachis::cabi::detail::NativeCall::destroyRetiredTexture);
                !injected)
            {
                return result(error, injected.error());
            }
#endif
            const auto destroyed = device.native.destroyTexture(rachis::TextureHandle{ownerToken.native});
            if (!destroyed)
            {
                return result(error, destroyed.error());
            }
            device.tokens.erase(owner);
        }
        else
        {
            --ownerToken.dependents;
        }
        device.tokens.erase(dependent);
        return RACHIS_STATUS_OK;
    }

    class CommandUseGuard final
    {
    public:
        CommandUseGuard() noexcept = default;
        explicit CommandUseGuard(std::atomic<bool>* flag) noexcept : flag_(flag)
        {
        }

        CommandUseGuard(CommandUseGuard&& other) noexcept : flag_(std::exchange(other.flag_, nullptr))
        {
        }
        CommandUseGuard& operator=(CommandUseGuard&& other) noexcept
        {
            if (this != &other)
            {
                release();
                flag_ = std::exchange(other.flag_, nullptr);
            }
            return *this;
        }
        CommandUseGuard(const CommandUseGuard&) = delete;
        CommandUseGuard& operator=(const CommandUseGuard&) = delete;

        ~CommandUseGuard()
        {
            release();
        }

        void release() noexcept
        {
            if (flag_ != nullptr)
            {
                flag_->store(false, std::memory_order_release);
                flag_ = nullptr;
            }
        }

    private:
        std::atomic<bool>* flag_ = nullptr;
    };

    [[nodiscard]] rachis_status acquireCommandForRecording(const rachis_device& device,
                                                           rachis_handle command,
                                                           CommandUseGuard& guard,
                                                           rachis::CommandBuffer*& outCommand,
                                                           rachis_error* error) noexcept
    {
        const auto* const entry = device.commands.find(command);
        if (entry == nullptr)
        {
            return invalidHandle(error);
        }
        if (entry->inUse.exchange(true, std::memory_order_acquire))
        {
            return fail(error, RACHIS_STATUS_INVALID_STATE, "command buffer is concurrently in use");
        }
        CommandUseGuard localGuard(&entry->inUse);
        if (!entry->command.isValid())
        {
            return invalidHandle(error);
        }
#ifdef RACHIS_TESTING
        invokeCommandRecordingHook(command);
#endif
        outCommand = &entry->command;
        guard = std::move(localGuard);
        return RACHIS_STATUS_OK;
    }

    [[nodiscard]] rachis_status copyBufferTexture(rachis_device* device,
                                                  rachis_handle command,
                                                  const rachis_buffer_texture_copy_desc* desc,
                                                  rachis_error* error,
                                                  bool toTexture)
    {
        if (device == nullptr)
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
        }
        if (desc == nullptr)
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
        }
        if (!validDesc(desc))
        {
            return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported buffer-texture copy descriptor");
        }
        if (!validArray(desc->regions, desc->region_count))
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "buffer-texture copy regions are null");
        }
        std::vector<rachis::BufferTextureCopyRegion> regions;
        regions.reserve(desc->region_count);
        for (std::uint32_t i = 0; i < desc->region_count; ++i)
        {
            if (!validAspect(desc->regions[i].aspect))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid texture aspect");
            }
            regions.push_back(regionOf(desc->regions[i]));
        }
        std::shared_lock const lock(device->mutex);
        if (const auto lost = rejectLostDevice(*device, error))
        {
            return *lost;
        }
        CommandUseGuard commandUse;
        rachis::CommandBuffer* commandBuffer = nullptr;
        if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
            status != RACHIS_STATUS_OK)
        {
            return status;
        }
        const auto* buffer = findBuffer(device->tokens, desc->buffer);
        const auto* texture = findTexture(device->tokens, desc->texture);
        if (buffer == nullptr || texture == nullptr)
        {
            return invalidHandle(error);
        }
        const auto nativeBuffer = rachis::BufferHandle{buffer->native};
        const auto nativeTexture = rachis::TextureHandle{texture->native};
        return result(error,
                      toTexture
                          ? device->native.copyBufferToTexture(*commandBuffer, nativeBuffer, nativeTexture, regions)
                          : device->native.copyTextureToBuffer(*commandBuffer, nativeTexture, nativeBuffer, regions));
    }

    [[nodiscard]] rachis_status synchronizeMappedRanges(rachis_device* device,
                                                        rachis_handle buffer,
                                                        const rachis_mapped_range* ranges,
                                                        std::uint32_t rangeCount,
                                                        rachis_error* error,
                                                        bool flush)
    {
        if (device == nullptr || ranges == nullptr || rangeCount == 0)
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null or no mapped ranges were given");
        }
        std::vector<rachis::MappedMemoryRange> nativeRanges;
        nativeRanges.reserve(rangeCount);
        for (std::uint32_t i = 0; i < rangeCount; ++i)
        {
            nativeRanges.push_back({.offset = ranges[i].offset, .size = ranges[i].size});
        }
        std::shared_lock const lock(device->mutex);
        if (const auto lost = rejectLostDevice(*device, error))
        {
            return *lost;
        }
        const auto* token = findBuffer(device->tokens, buffer);
        if (token == nullptr)
        {
            return invalidHandle(error);
        }
        for (const auto& range : nativeRanges)
        {
            if (!validMappedBufferRange(token->byteSize, range.offset, range.size))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "a mapped range is empty or outside the buffer");
            }
        }
        const auto nativeBuffer = rachis::BufferHandle{token->native};
        return result(error,
                      flush ? device->native.flushMappedMemoryRanges(nativeBuffer, nativeRanges)
                            : device->native.invalidateMappedMemoryRanges(nativeBuffer, nativeRanges));
    }

    [[nodiscard]] rachis_status collectBindingWrites(const rachis_device& device,
                                                     std::span<const rachis_buffer_binding> buffers,
                                                     std::span<const rachis_texture_binding> textures,
                                                     std::span<const rachis_sampler_binding> samplers,
                                                     bool zeroHandleEmptiesElement,
                                                     std::vector<rachis::BindingWrite>& writes,
                                                     rachis_error* error)
    {
        writes.reserve(buffers.size() + textures.size() + samplers.size());
        for (const auto& value : buffers)
        {
            if (zeroHandleEmptiesElement && value.buffer == 0)
            {
                writes.push_back({.binding = value.binding, .arrayElement = value.array_element});
                continue;
            }
            if (value.texel_format != RACHIS_FORMAT_UNKNOWN && !nativeFormat(value.texel_format))
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid texel buffer format");
            const auto* buffer = findBuffer(device.tokens, value.buffer);
            if (buffer == nullptr)
            {
                return invalidHandle(error);
            }
            writes.push_back(
                {.binding = value.binding,
                 .arrayElement = value.array_element,
                 .resource = rachis::BufferBinding{.buffer = rachis::BufferHandle{buffer->native},
                                                   .offset = value.offset,
                                                   .size = value.size,
                                                   .structureByteStride = value.structure_byte_stride,
                                                   .texelFormat = static_cast<rachis::Format>(value.texel_format)}});
        }
        for (const auto& value : textures)
        {
            if (zeroHandleEmptiesElement && value.view == 0)
            {
                writes.push_back({.binding = value.binding, .arrayElement = value.array_element});
                continue;
            }
            const auto* view = findView(device.tokens, value.view);
            if (view == nullptr)
            {
                return invalidHandle(error);
            }
            if (value.sampler != 0)
            {
                const auto* sampler = findToken(device.tokens, value.sampler, TokenKind::sampler);
                if (!sampler)
                    return invalidHandle(error);
                writes.push_back(
                    {.binding = value.binding,
                     .arrayElement = value.array_element,
                     .resource = rachis::CombinedTextureSampler{.view = rachis::TextureViewHandle{view->native},
                                                                .sampler = rachis::SamplerHandle{sampler->native}}});
            }
            else
                writes.push_back({.binding = value.binding,
                                  .arrayElement = value.array_element,
                                  .resource = rachis::TextureViewHandle{view->native}});
        }
        for (const auto& value : samplers)
        {
            if (zeroHandleEmptiesElement && value.sampler == 0)
            {
                writes.push_back({.binding = value.binding, .arrayElement = value.array_element});
                continue;
            }
            const auto* sampler = findToken(device.tokens, value.sampler, TokenKind::sampler);
            if (sampler == nullptr)
            {
                return invalidHandle(error);
            }
            writes.push_back({.binding = value.binding,
                              .arrayElement = value.array_element,
                              .resource = rachis::SamplerHandle{sampler->native}});
        }
        return RACHIS_STATUS_OK;
    }

    template<typename Record>
    [[nodiscard]] rachis_status recordCommand(rachis_device& device,
                                              rachis_handle command,
                                              rachis_error* error,
                                              Record&& record)
    {
        std::shared_lock const lock(device.mutex);
        if (const auto lost = rejectLostDevice(device, error))
        {
            return *lost;
        }
        CommandUseGuard commandUse;
        rachis::CommandBuffer* commandBuffer = nullptr;
        if (const auto status = acquireCommandForRecording(device, command, commandUse, commandBuffer, error);
            status != RACHIS_STATUS_OK)
        {
            return status;
        }
        return std::forward<Record>(record)(*commandBuffer);
    }

    struct IndirectBuffers final
    {
        rachis::BufferHandle arguments;
        rachis::BufferHandle count;
    };

    [[nodiscard]] std::optional<IndirectBuffers> findIndirectBuffers(const rachis_device& device,
                                                                     rachis_handle argumentBuffer,
                                                                     rachis_handle countBuffer) noexcept
    {
        const auto* arguments = findBuffer(device.tokens, argumentBuffer);
        if (arguments == nullptr)
        {
            return std::nullopt;
        }
        IndirectBuffers buffers{.arguments = rachis::BufferHandle{arguments->native}};
        if (countBuffer != 0)
        {
            const auto* count = findBuffer(device.tokens, countBuffer);
            if (count == nullptr)
            {
                return std::nullopt;
            }
            buffers.count = rachis::BufferHandle{count->native};
        }
        return buffers;
    }

    template<typename Desc>
    [[nodiscard]] std::optional<rachis_status> rejectIndirectDesc(const rachis_device* device,
                                                                  const Desc* desc,
                                                                  rachis_error* error) noexcept
    {
        if (device == nullptr)
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
        }
        if (desc == nullptr)
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
        }
        if (!validDesc(desc))
        {
            return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported indirect command descriptor");
        }
        return std::nullopt;
    }

    [[nodiscard]] rachis_status drawIndirect(rachis_device* device,
                                             rachis_handle command,
                                             const rachis_indirect_draw_desc* desc,
                                             rachis_error* error,
                                             bool indexed)
    {
        if (const auto rejected = rejectIndirectDesc(device, desc, error))
        {
            return *rejected;
        }
        if (desc->draw_index_prefix > 1)
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid indirect draw descriptor");
        }
        return recordCommand(*device, command, error, [&](rachis::CommandBuffer& commandBuffer) {
            const auto buffers = findIndirectBuffers(*device, desc->argument_buffer, desc->count_buffer);
            if (!buffers)
            {
                return invalidHandle(error);
            }
            const rachis::IndirectDrawDesc native{
                .argumentBuffer = buffers->arguments,
                .argumentOffset = desc->argument_offset,
                .maxDrawCount = desc->max_draw_count,
                .stride = desc->stride,
                .countBuffer = buffers->count,
                .countOffset = desc->count_offset,
                .drawIndexPrefix = desc->draw_index_prefix != 0,
            };
            return result(error,
                          indexed ? device->native.drawIndexedIndirect(commandBuffer, native)
                                  : device->native.drawIndirect(commandBuffer, native));
        });
    }
    [[nodiscard]] bool convertStageVariables(const rachis_shader_stage_variable* values,
                                             std::uint32_t count,
                                             std::vector<rachis::ShaderStageVariable>& output)
    {
        if (!validArray(values, count))
        {
            return false;
        }
        output.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            const auto& value = values[i];
            if (value.component_type > RACHIS_SHADER_COMPONENT_UINT32 || value.first_component >= 4 ||
                value.component_count == 0 || value.component_count > 4 - value.first_component)
            {
                return false;
            }
            output.push_back({.location = value.location,
                              .firstComponent = value.first_component,
                              .componentCount = value.component_count,
                              .componentType = static_cast<rachis::ShaderStageComponentType>(value.component_type)});
        }
        return true;
    }

    [[nodiscard]] bool convertSpecializationConstants(const rachis_specialization_constant* values,
                                                      std::uint32_t count,
                                                      std::vector<rachis::SpecializationConstant>& output)
    {
        if (!validArray(values, count) || count > rachis::maxSpecializationConstants)
        {
            return false;
        }
        output.reserve(count);
        for (std::uint32_t index = 0; index < count; ++index)
        {
            const auto& value = values[index];
            if (value.format > RACHIS_SPECIALIZATION_UINT32)
            {
                return false;
            }
            output.push_back({.id = value.id,
                              .format = static_cast<rachis::SpecializationConstantFormat>(value.format),
                              .valueBits = value.value_bits});
        }
        return true;
    }

    rachis_status readDeviceDesc(const rachis_device_desc* desc,
                                 rachis::DeviceDesc& native,
                                 std::shared_ptr<DiagnosticContext>& diagnostics,
                                 rachis_error* error)
    {
        if (desc == nullptr)
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
        }
        if (!validDesc(desc))
        {
            return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported device descriptor layout");
        }
        if (desc->backend > RACHIS_BACKEND_METAL || desc->adapter_preference > RACHIS_ADAPTER_WARP ||
            desc->validation_level > RACHIS_VALIDATION_GPU)
        {
            return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid device enum value");
        }

        native.backend = static_cast<rachis::Backend>(desc->backend);
        native.adapterPreference = static_cast<rachis::AdapterPreference>(desc->adapter_preference);
        native.validation = static_cast<rachis::ValidationLevel>(desc->validation_level);
        native.requireValidation = desc->require_validation != 0;
        native.enableDred = desc->enable_dred != 0;
        native.enableDeviceFault = desc->enable_device_fault != 0;
        if (desc->adapter_id != 0)
        {
            native.adapterId = rachis::AdapterId{desc->adapter_id};
        }
        native.applicationName = optionalString(desc->application_name);
        native.engineName = optionalString(desc->engine_name);
        native.enableDlss = desc->enable_dlss != 0;
        if (native.enableDlss)
        {
            if (desc->dlss_engine_type > RACHIS_DLSS_ENGINE_OMNIVERSE)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid DLSS engine type");
            native.dlssEngineType = static_cast<rachis::DlssEngineType>(desc->dlss_engine_type);
            native.dlssProjectId = optionalString(desc->dlss_project_id);
            native.dlssDataPath = optionalString(desc->dlss_data_path);
            native.dlssEngineVersion = optionalString(desc->dlss_engine_version);
        }
        if (desc->diagnostic_callback != nullptr)
        {
            native.diagnosticCallback = onDiagnostic;
            diagnostics = std::make_shared<DiagnosticContext>(
                DiagnosticContext{desc->diagnostic_callback, desc->diagnostic_user_data});
            native.diagnosticUserData = diagnostics.get();
        }
        return RACHIS_STATUS_OK;
    }

    rachis_status copyAdapters(const std::vector<rachis::AdapterInfo>& found,
                               rachis_adapter_info* adapters,
                               uint32_t capacity,
                               uint32_t* count,
                               rachis_error* error)
    {
        const auto copied = std::min<std::size_t>(capacity, found.size());
        for (std::size_t i = 0; i < copied; ++i)
            if (adapters[i].struct_size != sizeof(rachis_adapter_info))
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid adapter info layout");
        for (std::size_t i = 0; i < copied; ++i)
            writeAdapterInfo(adapters[i], found[i]);
        *count = static_cast<uint32_t>(found.size());
        return RACHIS_STATUS_OK;
    }

} // namespace

extern "C"
{
    std::uint32_t rachis_abi_version(void)
    {
        return RACHIS_ABI_VERSION;
    }

    rachis_status rachis_instance_create(const rachis_device_desc* defaults,
                                         rachis_instance** output,
                                         rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!output)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "output instance is null");
            *output = nullptr;
            auto instance = std::make_unique<rachis_instance>();
            rachis::DeviceDesc desc;
            const auto status = readDeviceDesc(defaults, desc, instance->diagnostics, error);
            if (status != RACHIS_STATUS_OK)
                return status;
            auto created = rachis::createInstance(desc);
            if (!created)
                return result(error, created.error());
            instance->native = std::move(*created);
            *output = instance.release();
            return RACHIS_STATUS_OK;
        });
    }

    void rachis_instance_destroy(rachis_instance* instance)
    {
        delete instance;
    }

    rachis_status rachis_instance_enumerate_adapters(rachis_instance* instance,
                                                     const rachis_instance_surface* surface,
                                                     rachis_adapter_info* adapters,
                                                     uint32_t capacity,
                                                     uint32_t* count,
                                                     rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!instance || !count || !validArray(adapters, capacity))
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid instance adapter enumeration");
            *count = 0;
            auto found = instance->native.enumerateAdapters(surface ? &surface->native : nullptr);
            if (!found)
                return result(error, found.error());
            return copyAdapters(*found, adapters, capacity, count, error);
        });
    }

    rachis_status rachis_instance_surface_create(rachis_instance* instance,
                                                 const rachis_surface_desc* desc,
                                                 rachis_instance_surface** output,
                                                 rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!output)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "output surface is null");
            *output = nullptr;
            if (!instance || !desc)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "instance or descriptor is null");
            if (!validDesc(desc))
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported surface descriptor layout");
            if (desc->kind > RACHIS_SURFACE_WIN32_COMPOSITION)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid surface kind");
            auto surface = std::make_unique<rachis_instance_surface>();
            auto prepared = instance->native.createSurface({.kind = static_cast<rachis::SurfaceKind>(desc->kind),
                                                            .windowHandle = desc->window_handle,
                                                            .displayHandle = desc->display_handle,
                                                            .label = optionalString(desc->label)});
            if (!prepared)
                return result(error, prepared.error());
            surface->native = std::move(*prepared);
            surface->diagnostics = instance->diagnostics;
            *output = surface.release();
            return RACHIS_STATUS_OK;
        });
    }

    void rachis_instance_surface_destroy(rachis_instance_surface* surface)
    {
        delete surface;
    }

    rachis_status rachis_instance_device_create(rachis_instance* instance,
                                                uint64_t adapter_id,
                                                rachis_device** output,
                                                rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!output)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "output device is null");
            *output = nullptr;
            if (!instance)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "instance is null");
            auto device = std::make_unique<rachis_device>();
            auto created =
                instance->native.createDevice(adapter_id ? std::optional{rachis::AdapterId{adapter_id}} : std::nullopt);
            if (!created)
                return result(error, created.error());
            device->native = std::move(*created);
            device->diagnostics = instance->diagnostics;
            *output = device.release();
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_device_attach_surface(rachis_device* device,
                                               rachis_instance_surface* surface,
                                               rachis_handle* output,
                                               rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!output)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "output surface handle is null");
            *output = 0;
            if (!device || !surface)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or surface is null");
            std::unique_lock lock(device->mutex);
            if (auto lost = rejectLostDevice(*device, error))
                return *lost;
            return createToken(*device, lock, TokenKind::surface, output, error, [&] {
                return device->native.attachSurface(std::move(surface->native));
            });
        });
    }

    rachis_status rachis_device_create(const rachis_device_desc* desc, rachis_device** output, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "output device is null");
            }
            *output = nullptr;
            auto device = std::make_unique<rachis_device>();
            rachis::DeviceDesc native;
            const auto status = readDeviceDesc(desc, native, device->diagnostics, error);
            if (status != RACHIS_STATUS_OK)
                return status;
            auto created = rachis::createDevice(native);
            if (!created)
            {
                return result(error, created.error());
            }
            device->native = std::move(*created);
            *output = device.release();
            return RACHIS_STATUS_OK;
        });
    }

    void rachis_device_destroy(rachis_device* device)
    {
        try
        {
            delete device;
        }

        catch (...)
        {
        }
    }

    rachis_status rachis_device_diagnostic_counts(rachis_device* device,
                                                  rachis_diagnostic_counts* output,
                                                  rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or diagnostic output is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid diagnostic count output layout");
            }
            std::shared_lock const lock(device->mutex);
            const auto counts = device->native.diagnosticCounts();
            output->information = counts.information;
            output->warnings = counts.warnings;
            output->errors = counts.errors;
            output->corruptions = counts.corruptions;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_device_operational_state(rachis_device* device, std::uint32_t* output, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output state is null");
            }
            std::shared_lock const lock(device->mutex);
            *output = static_cast<std::uint32_t>(device->native.operationalState());
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_device_backend(rachis_device* device, std::uint32_t* output, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or backend output is null");
            }
            std::shared_lock const lock(device->mutex);
            const auto adapter = device->native.adapterInfo();
            if (!adapter)
            {
                return fail(error, RACHIS_STATUS_INVALID_STATE, "device has no selected adapter");
            }
            *output = static_cast<std::uint32_t>(adapter->backend);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_enumerate_adapters(
        uint32_t backend, rachis_adapter_info* adapters, uint32_t capacity, uint32_t* count, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!count || !validArray(adapters, capacity) || backend > RACHIS_BACKEND_METAL)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid adapter enumeration request");
            *count = 0;
            const auto found = rachis::enumerateAdapters(static_cast<rachis::Backend>(backend));
            if (!found)
                return result(error, found.error());
            return copyAdapters(*found, adapters, capacity, count, error);
        });
    }

    rachis_status rachis_device_adapter_info(rachis_device* device, rachis_adapter_info* output, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or adapter output is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid adapter output layout");
            }
            std::shared_lock const lock(device->mutex);
            const auto adapter = device->native.adapterInfo();
            if (!adapter)
            {
                return fail(error, RACHIS_STATUS_INVALID_STATE, "device has no selected adapter");
            }
            writeAdapterInfo(*output, *adapter);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_device_loss_error(rachis_device* device, rachis_error* lossError, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || lossError == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or loss error is null");
            }
            if (lossError->struct_size != sizeof(*lossError))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid loss error layout");
            }
            std::shared_lock const lock(device->mutex);
            const auto loss = device->native.deviceLossError();
            if (loss)
            {
                (void)result(lossError, *loss);
            }
            else
            {
                (void)fail(lossError, RACHIS_STATUS_OK, "");
            }
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_device_query_capabilities(rachis_device* device,
                                                   rachis_device_capabilities* output,
                                                   rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or capabilities output is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid device capabilities output layout");
            }
            std::shared_lock const lock(device->mutex);
            const auto capabilities = device->native.capabilities();
            if (!capabilities)
            {
                return fail(error, RACHIS_STATUS_INVALID_STATE, "device has no capabilities");
            }
            output->unified_memory = capabilities->unifiedMemory ? 1U : 0U;
            output->persistent_mapping = capabilities->persistentMapping ? 1U : 0U;
            output->mapped_memory_host_coherent = capabilities->mappedMemory.hostCoherent ? 1U : 0U;
            output->mapped_memory_non_coherent_atom_size = capabilities->mappedMemory.nonCoherentAtomSize;
            output->vertex_formats = capabilities->vertexInput.supportedFormats;
            output->max_vertex_buffers = capabilities->limits.maxVertexBuffers;
            output->max_vertex_attributes = capabilities->limits.maxVertexAttributes;
            output->max_vertex_buffer_stride = capabilities->vertexInput.maxBufferStride;
            output->max_vertex_attribute_offset = capabilities->vertexInput.maxAttributeOffset;
            output->max_vertex_instance_step_rate = capabilities->vertexInput.maxInstanceStepRate;
            output->max_sampler_anisotropy = maxSamplerAnisotropy(*capabilities);
            output->max_storage_buffer_binding_size = capabilities->limits.maxStorageBufferBindingSize;
            output->max_uniform_buffer_binding_size = capabilities->limits.maxUniformBufferSize;
            output->color_input_attachments = capabilities->colorInputAttachments;
            output->index_type_uint8 = capabilities->indexTypeUint8;
            output->host_image_copy = capabilities->hostImageCopy;
            output->rectangular_lines = capabilities->rectangularLines;
            output->bresenham_lines = capabilities->bresenhamLines;
            output->smooth_lines = capabilities->smoothLines;
            output->stippled_rectangular_lines = capabilities->stippledRectangularLines;
            output->stippled_bresenham_lines = capabilities->stippledBresenhamLines;
            output->stippled_smooth_lines = capabilities->stippledSmoothLines;
            output->shader_subgroup_rotate = capabilities->shaderSubgroupRotate;
            output->shader_subgroup_rotate_clustered = capabilities->shaderSubgroupRotateClustered;
            output->shader_float_controls2 = capabilities->shaderFloatControls2;
            output->shader_expect_assume = capabilities->shaderExpectAssume;
            output->reserved2 = 0;
            output->min_uniform_buffer_offset_alignment = capabilities->limits.minUniformBufferOffsetAlignment;
            output->min_storage_buffer_offset_alignment = capabilities->limits.minStorageBufferOffsetAlignment;
            output->swapchain_view_formats = capabilities->swapchainViewFormats ? 1U : 0U;
            output->reserved1 = 0;
            output->dlss = capabilities->dlss ? 1U : 0U;
            const auto flag = [](bool value) noexcept { return value ? 1U : 0U; };
            output->indirect_dispatch = flag(capabilities->indirectDispatch);
            output->multi_dispatch_indirect = flag(capabilities->multiDispatchIndirect);
            output->dispatch_indirect_count = flag(capabilities->dispatchIndirectCount);
            output->indirect_draws = flag(capabilities->indirectDraws);
            output->indirect_draw_base_instance = flag(capabilities->indirectDrawBaseInstance);
            output->multi_draw_indirect = flag(capabilities->multiDrawIndirect);
            output->draw_indirect_count = flag(capabilities->drawIndirectCount);
            output->shader_draw_index = flag(capabilities->shaderDrawIndex);
            output->conditional_execution = flag(capabilities->conditionalExecution);
            output->mesh_shaders = flag(capabilities->meshShaders);
            output->task_shaders = flag(capabilities->taskShaders);
            output->partially_bound_binding_arrays = flag(capabilities->partiallyBoundBindingArrays);
            output->variable_descriptor_count_binding_arrays = flag(capabilities->variableDescriptorCountBindingArrays);
            output->update_after_bind_binding_arrays = flag(capabilities->updateAfterBindBindingArrays);
            output->shader_int64 = flag(capabilities->shaderInt64);
            output->shader_int64_atomic_group_shared = flag(capabilities->shaderInt64AtomicGroupShared);
            output->shader_int64_atomic_typed_resource = flag(capabilities->shaderInt64AtomicTypedResource);
            output->shader_int64_atomic_storage_buffer = flag(capabilities->shaderInt64AtomicStorageBuffer);
            output->subgroup_operations = flag(capabilities->subgroupOperations);
            output->subgroup_min_size = capabilities->subgroup.minSize;
            output->subgroup_max_size = capabilities->subgroup.maxSize;
            output->subgroup_required_size_stages =
                bitsOf(capabilities->subgroup.requiredSizeStages) & RACHIS_SHADER_ALL;
            output->max_variable_resource_descriptors = capabilities->limits.maxVariableResourceDescriptors;
            output->max_variable_buffer_descriptors = capabilities->limits.maxVariableBufferDescriptors;
            output->max_variable_sampler_descriptors = capabilities->limits.maxVariableSamplerDescriptors;
            const auto& mesh = capabilities->meshShader;
            output->max_task_workgroup_invocations = mesh.maxTaskWorkgroupInvocations;
            output->max_task_payload_bytes = mesh.maxTaskPayloadBytes;
            output->max_mesh_workgroup_invocations = mesh.maxMeshWorkgroupInvocations;
            output->max_mesh_output_vertices = mesh.maxMeshOutputVertices;
            output->max_mesh_output_primitives = mesh.maxMeshOutputPrimitives;
            output->max_mesh_output_memory_bytes = mesh.maxMeshOutputMemoryBytes;
            for (std::size_t axis = 0; axis < mesh.maxWorkgroupCount.size(); ++axis)
            {
                output->max_mesh_workgroup_count[axis] = mesh.maxWorkgroupCount[axis];
            }
            output->max_mesh_total_workgroups = mesh.maxTotalWorkgroups;
            output->max_draw_indirect_count = capabilities->limits.maxDrawIndirectCount;
            output->independent_front_and_back_stencil_reference =
                flag(capabilities->independentFrontAndBackStencilReference);
            output->unclipped_depth = flag(capabilities->unclippedDepth);
            output->attachmentless_sample_counts = bitsOf(capabilities->limits.attachmentlessSampleCounts);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_device_query_format_properties(rachis_device* device,
                                                        std::uint32_t format,
                                                        rachis_format_properties* output,
                                                        rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or format properties output is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid format properties output layout");
            }
            output->features = 0;
            output->sample_counts = 0;
            output->color_resolve_modes = 0;
            output->depth_resolve_modes = 0;
            output->stencil_resolve_modes = 0;
            const auto native = nativeFormat(format);
            if (!native)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid texture format");
            }
            std::shared_lock const lock(device->mutex);
            const auto properties = device->native.queryFormatProperties(*native);
            output->features = bitsOf(properties.features);
            output->sample_counts = bitsOf(properties.sampleCounts);
            output->color_resolve_modes = bitsOf(properties.colorResolveModes);
            output->depth_resolve_modes = bitsOf(properties.depthResolveModes);
            output->stencil_resolve_modes = bitsOf(properties.stencilResolveModes);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_queue_timestamp_frequency(rachis_device* device,
                                                   std::uint32_t queueType,
                                                   std::uint64_t* output,
                                                   rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output frequency is null");
            }
            *output = 0;
            if (queueType > RACHIS_QUEUE_COPY)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid queue type");
            }
            std::shared_lock const lock(device->mutex);
            const auto properties = device->native.queueProperties(static_cast<rachis::QueueType>(queueType));
            if (!properties.timestampQueries || properties.timestampFrequency == 0)
            {
                return fail(error, RACHIS_STATUS_UNSUPPORTED, "the queue does not support timestamp queries");
            }
            *output = properties.timestampFrequency;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_buffer_create(rachis_device* device,
                                       const rachis_buffer_desc* desc,
                                       rachis_handle* output,
                                       rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (output == nullptr || device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output buffer is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported buffer descriptor layout");
            }
            constexpr auto knownUsage = RACHIS_BUFFER_COPY_SOURCE | RACHIS_BUFFER_COPY_DESTINATION |
                                        RACHIS_BUFFER_VERTEX | RACHIS_BUFFER_INDEX | RACHIS_BUFFER_CONSTANT |
                                        RACHIS_BUFFER_STORAGE | RACHIS_BUFFER_INDIRECT | RACHIS_BUFFER_PREDICATE;
            if (desc->memory_type > RACHIS_MEMORY_READBACK || (desc->usage & ~knownUsage) != 0)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid buffer enum value");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto status = createToken(*device, lock, TokenKind::buffer, output, error, [&] {
                return device->native.createBuffer(rachis::BufferDesc{
                    .size = desc->size,
                    .usage = static_cast<rachis::BufferUsage>(desc->usage),
                    .memoryType = static_cast<rachis::MemoryType>(desc->memory_type),
                    .label = optionalString(desc->label),
                });
            });
            if (status == RACHIS_STATUS_OK)
            {
                device->tokens.find(*output)->byteSize = desc->size;
            }
            return status;
        });
    }

    rachis_status rachis_buffer_destroy(rachis_device* device, rachis_handle buffer, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            auto* token = findMutableToken(device->tokens, buffer, TokenKind::buffer);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            if (token->dependents != 0)
            {
                token->kind = TokenKind::retiredBuffer;
                return RACHIS_STATUS_OK;
            }
            const auto destroyed = device->native.destroyBuffer(rachis::BufferHandle{token->native});
            if (!destroyed)
            {
                return result(error, destroyed.error());
            }
            device->tokens.erase(buffer);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_buffer_lease_acquire(rachis_device* device,
                                              rachis_handle buffer,
                                              rachis_handle* lease,
                                              rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!device || !lease)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or lease output is null");
            *lease = 0;
            std::scoped_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
                return *lost;
            const auto* input = findBuffer(device->tokens, buffer);
            if (!input)
                return invalidHandle(error);
            const auto owner = input->kind == TokenKind::bufferLease ? input->parent : buffer;
            const auto handle = reserveToken(device->tokens, TokenKind::bufferLease, owner);
            if (!handle)
                return fail(error, RACHIS_STATUS_RESOURCE_EXHAUSTED, "C handle space exhausted");
            auto& parent = *device->tokens.find(owner);
            auto& created = *device->tokens.find(handle);
            created.native = parent.native;
            created.byteSize = parent.byteSize;
            ++parent.dependents;
            *lease = handle;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_buffer_lease_release(rachis_device* device, rachis_handle lease, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!device)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            std::scoped_lock lock(device->mutex);
            const auto* token = findToken(device->tokens, lease, TokenKind::bufferLease);
            if (!token)
                return invalidHandle(error);
            const auto owner = token->parent;
            auto& parent = *device->tokens.find(owner);
            if (parent.kind == TokenKind::retiredBuffer && parent.dependents == 1)
            {
                const auto destroyed = device->native.destroyBuffer(rachis::BufferHandle{parent.native});
                if (!destroyed)
                    return result(error, destroyed.error());
                device->tokens.erase(owner);
            }
            else
            {
                --parent.dependents;
            }
            device->tokens.erase(lease);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_buffer_write(rachis_device* device,
                                      rachis_handle buffer,
                                      std::uint64_t offset,
                                      const void* bytes,
                                      std::uint64_t size,
                                      rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || !validHostByteSpan(bytes, size))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid buffer write arguments");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* token = findBuffer(device->tokens, buffer);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            if (!validHostBufferRange(token->byteSize, offset, size))
            {
                return fail(error,
                            RACHIS_STATUS_INVALID_ARGUMENT,
                            "the host buffer write range is empty or outside the buffer");
            }
            return result(
                error,
                device->native.writeBuffer(rachis::BufferHandle{token->native},
                                           offset,
                                           {static_cast<const std::byte*>(bytes), static_cast<std::size_t>(size)}));
        });
    }

    rachis_status rachis_buffer_read(rachis_device* device,
                                     rachis_handle buffer,
                                     std::uint64_t offset,
                                     void* bytes,
                                     std::uint64_t size,
                                     rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || !validHostByteSpan(bytes, size))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid buffer read arguments");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* token = findBuffer(device->tokens, buffer);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            if (!validHostBufferRange(token->byteSize, offset, size))
            {
                return fail(
                    error, RACHIS_STATUS_INVALID_ARGUMENT, "the host buffer read range is empty or outside the buffer");
            }
            return result(error,
                          device->native.readBuffer(rachis::BufferHandle{token->native},
                                                    offset,
                                                    {static_cast<std::byte*>(bytes), static_cast<std::size_t>(size)}));
        });
    }

    rachis_status rachis_buffer_map(rachis_device* device,
                                    rachis_handle buffer,
                                    std::uint64_t offset,
                                    std::uint64_t size,
                                    rachis_mapped_memory* output,
                                    rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or mapped memory output is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid mapped memory output layout");
            }
            output->data = nullptr;
            output->size = 0;
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* token = findBuffer(device->tokens, buffer);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            if (!validMappedBufferRange(token->byteSize, offset, size))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "the map range is empty or outside the buffer");
            }
            const auto mapped = device->native.mapBuffer(rachis::BufferHandle{token->native}, offset, size);
            if (!mapped)
            {
                return result(error, mapped.error());
            }
            output->data = mapped->data;
            output->size = mapped->size;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_buffer_unmap(rachis_device* device, rachis_handle buffer, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            const auto* token = findBuffer(device->tokens, buffer);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            return result(error, device->native.unmapBuffer(rachis::BufferHandle{token->native}));
        });
    }

    rachis_status rachis_buffer_flush_mapped_ranges(rachis_device* device,
                                                    rachis_handle buffer,
                                                    const rachis_mapped_range* ranges,
                                                    std::uint32_t rangeCount,
                                                    rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            return synchronizeMappedRanges(device, buffer, ranges, rangeCount, error, true);
        });
    }

    rachis_status rachis_buffer_invalidate_mapped_ranges(rachis_device* device,
                                                         rachis_handle buffer,
                                                         const rachis_mapped_range* ranges,
                                                         std::uint32_t rangeCount,
                                                         rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            return synchronizeMappedRanges(device, buffer, ranges, rangeCount, error, false);
        });
    }

    static rachis_status createTextureImpl(const void* bytes,
                                           uint64_t size,
                                           uint32_t memory,
                                           bool upload,
                                           rachis_device* device,
                                           const rachis_texture_desc* desc,
                                           rachis_handle* output,
                                           rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output texture is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported texture descriptor layout");
            }
            if (upload && (!validHostByteSpan(bytes, size) || memory > RACHIS_HOST_IMAGE_MEMORY_HOST_CACHED))
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid host texture upload arguments");
            const auto format = nativeFormat(desc->format);
            if (!format || desc->dimension > RACHIS_TEXTURE_3D || (desc->usage & ~knownTextureUsage) != 0)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid texture enum value");
            }
            const auto viewFormats = nativeViewFormats(desc->view_formats, desc->view_format_count, desc->reserved0);
            if (!viewFormats)
            {
                return fail(error,
                            RACHIS_STATUS_INVALID_ARGUMENT,
                            "texture view_formats must be valid formats, with view_format_count 0 or a non-null "
                            "view_formats pointer, and reserved0 must be 0");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto status = createToken(*device, lock, TokenKind::texture, output, error, [&] {
                rachis::TextureDesc native{};
                native.dimension = static_cast<rachis::TextureDimension>(desc->dimension);
                native.width = desc->width;
                native.height = desc->height;
                native.depthOrArrayLayers = desc->depth_or_array_layers;
                native.mipLevels = desc->mip_levels;
                native.sampleCount = desc->sample_count;
                native.format = *format;
                native.usage = static_cast<rachis::TextureUsage>(desc->usage);
                native.viewFormats = *viewFormats;
                native.label = optionalString(desc->label);
                if (upload)
                    return device->native.createTextureWithData(
                        native,
                        {static_cast<const std::byte*>(bytes), static_cast<std::size_t>(size)},
                        memory == RACHIS_HOST_IMAGE_MEMORY_HOST_CACHED ? rachis::HostImageMemory::hostCached
                                                                       : rachis::HostImageMemory::deviceLocal);
                return device->native.createTexture(native);
            });
            if (status == RACHIS_STATUS_OK)
            {
                device->tokens.find(*output)->format = *format;
            }
            return status;
        });
    }

    rachis_status rachis_texture_create(rachis_device* device,
                                        const rachis_texture_desc* desc,
                                        rachis_handle* output,
                                        rachis_error* error)
    {
        return createTextureImpl(nullptr, 0, 0, false, device, desc, output, error);
    }

    rachis_status rachis_texture_create_with_data(rachis_device* device,
                                                  const rachis_texture_desc* desc,
                                                  const void* bytes,
                                                  uint64_t size,
                                                  uint32_t memory,
                                                  rachis_handle* output,
                                                  rachis_error* error)
    {
        return createTextureImpl(bytes, size, memory, true, device, desc, output, error);
    }

    rachis_status rachis_texture_read_data(
        rachis_device* device, rachis_handle texture, void* bytes, uint64_t size, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || !validHostByteSpan(bytes, size))
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid host texture read arguments");
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
                return *lost;
            const auto* token = findTexture(device->tokens, texture);
            if (!token)
                return invalidHandle(error);
            return result(
                error,
                device->native.readTextureData(rachis::TextureHandle{token->native},
                                               {static_cast<std::byte*>(bytes), static_cast<std::size_t>(size)}));
        });
    }

    rachis_status rachis_texture_destroy(rachis_device* device, rachis_handle texture, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::unique_lock const lifetimeLock(device->textureLifetimeMutex);
            std::scoped_lock const lock(device->mutex);
            auto* token = findMutableToken(device->tokens, texture, TokenKind::texture);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            if (token->dependents != 0)
            {
                token->kind = TokenKind::retiredTexture;
                return RACHIS_STATUS_OK;
            }
            const auto destroyed = device->native.destroyTexture(rachis::TextureHandle{token->native});
            if (!destroyed)
            {
                return result(error, destroyed.error());
            }
            device->tokens.erase(texture);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_texture_lease_acquire(rachis_device* device,
                                               rachis_handle texture,
                                               rachis_handle* lease,
                                               rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || lease == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output lease is null");
            }
            *lease = 0;
            std::scoped_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto owner = textureOwner(device->tokens, texture);
            if (owner == 0)
            {
                return findTexture(device->tokens, texture) != nullptr
                           ? fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "swapchain images cannot be leased")
                           : invalidHandle(error);
            }
            const auto id = reserveToken(device->tokens, TokenKind::textureLease, owner);
            if (id == 0)
            {
                return fail(error, RACHIS_STATUS_RESOURCE_EXHAUSTED, "C handle space exhausted");
            }
            auto& ownerToken = *device->tokens.find(owner);
            device->tokens.find(id)->native = ownerToken.native;
            ++ownerToken.dependents;
            *lease = id;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_texture_lease_release(rachis_device* device, rachis_handle lease, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::unique_lock const lifetimeLock(device->textureLifetimeMutex);
            std::scoped_lock const lock(device->mutex);
            if (findToken(device->tokens, lease, TokenKind::textureLease) == nullptr)
            {
                return invalidHandle(error);
            }
            return releaseTextureDependent(*device, lease, error);
        });
    }

    rachis_status rachis_texture_view_create(rachis_device* device,
                                             const rachis_texture_view_desc* desc,
                                             rachis_handle* output,
                                             rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output view is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported texture view descriptor layout");
            }
            const auto format = desc->format == RACHIS_FORMAT_UNKNOWN ? std::optional{rachis::Format::unknown}
                                                                      : nativeFormat(desc->format);
            if (!format || desc->usage > RACHIS_VIEW_USAGE_DEPTH_STENCIL || desc->dimension > RACHIS_VIEW_CUBE_ARRAY ||
                !validAspect(desc->aspect))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid texture view enum value");
            }
            std::shared_lock const lifetimeLock(device->textureLifetimeMutex);
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto owner = textureOwner(device->tokens, desc->texture);
            if (owner == 0)
            {
                return findTexture(device->tokens, desc->texture) != nullptr
                           ? fail(error,
                                  RACHIS_STATUS_INVALID_ARGUMENT,
                                  "use the borrowed render-target view of a swapchain image")
                           : invalidHandle(error);
            }
            const auto nativeTexture = rachis::TextureHandle{device->tokens.find(owner)->native};
            const auto status = createToken(*device, lock, TokenKind::textureView, output, error, [&] {
                rachis::TextureViewDesc native{};
                native.texture = nativeTexture;
                native.usage = static_cast<rachis::TextureViewUsage>(desc->usage);
                native.dimension = static_cast<rachis::TextureViewDimension>(desc->dimension);
                native.format = *format;
                native.aspect = static_cast<rachis::TextureAspect>(desc->aspect);
                native.firstMipLevel = desc->first_mip_level;
                native.mipLevelCount = desc->mip_level_count;
                native.firstArrayLayer = desc->first_array_layer;
                native.arrayLayerCount = desc->array_layer_count;
                native.label = optionalString(desc->label);
                return device->native.createTextureView(native);
            });
            if (status == RACHIS_STATUS_OK)
            {
                auto* const created = device->tokens.find(*output);
                auto* const texture = device->tokens.find(owner);
                created->parent = owner;
                created->format = *format != rachis::Format::unknown ? *format : texture->format;
                ++texture->dependents;
            }
            return status;
        });
    }

    rachis_status rachis_texture_view_destroy(rachis_device* device, rachis_handle view, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::unique_lock const lifetimeLock(device->textureLifetimeMutex);
            std::scoped_lock const lock(device->mutex);
            auto* token = findMutableToken(device->tokens, view, TokenKind::textureView);
            if (token == nullptr)
            {
                token = findMutableToken(device->tokens, view, TokenKind::retiredView);
            }
            if (token == nullptr)
            {
                if (const auto* borrowed = device->tokens.find(view);
                    borrowed != nullptr && borrowed->kind == TokenKind::borrowedView)
                {
                    return fail(error,
                                RACHIS_STATUS_INVALID_ARGUMENT,
                                "swapchain image views are borrowed and cannot be destroyed directly");
                }
                return invalidHandle(error);
            }
            if (token->kind == TokenKind::textureView)
            {
                const auto destroyed = device->native.destroyTextureView(rachis::TextureViewHandle{token->native});
                if (!destroyed)
                {
                    return result(error, destroyed.error());
                }
                token->kind = TokenKind::retiredView;
            }
            return releaseTextureDependent(*device, view, error);
        });
    }

    rachis_status rachis_texture_query_transfer_layout(rachis_device* device,
                                                       rachis_handle texture,
                                                       const rachis_buffer_texture_region* region,
                                                       rachis_texture_transfer_layout* output,
                                                       rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || region == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device, region, or output layout is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid transfer layout output layout");
            }
            if (!validAspect(region->aspect))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid texture aspect");
            }
            std::shared_lock const lock(device->mutex);
            const auto* token = findTexture(device->tokens, texture);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            const auto layout =
                device->native.queryTextureTransferLayout(rachis::TextureHandle{token->native}, regionOf(*region));
            if (!layout)
            {
                return result(error, layout.error());
            }
            output->bytes_per_row = layout->bytesPerRow;
            output->rows_per_image = layout->rowsPerImage;
            output->row_count = layout->rowCount;
            output->row_data_size = layout->rowDataSize;
            output->bytes_per_image = layout->bytesPerImage;
            output->required_buffer_size = layout->requiredBufferSize;
            output->buffer_offset_alignment = layout->bufferOffsetAlignment;
            output->row_pitch_alignment = layout->rowPitchAlignment;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_command_pool_create(rachis_device* device,
                                             const rachis_command_pool_desc* desc,
                                             rachis_handle* output,
                                             rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output pool is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported command pool descriptor layout");
            }
            if (desc->queue_type > RACHIS_QUEUE_COPY)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid queue type");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            return createToken(*device, lock, TokenKind::commandPool, output, error, [&] {
                return device->native.createCommandPool(rachis::CommandPoolDesc{
                    .queueType = static_cast<rachis::QueueType>(desc->queue_type),
                    .maxCommandBuffers = desc->max_command_buffers,
                    .label = optionalString(desc->label),
                });
            });
        });
    }

    rachis_status rachis_command_pool_destroy(rachis_device* device, rachis_handle pool, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            const auto* token = findToken(device->tokens, pool, TokenKind::commandPool);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            const auto destroyed = device->native.destroyCommandPool(rachis::CommandPoolHandle{token->native});
            if (!destroyed)
            {
                return result(error, destroyed.error());
            }
            device->tokens.erase(pool);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_command_acquire(rachis_device* device,
                                         rachis_handle pool,
                                         rachis_handle* output,
                                         rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output command is null");
            }
            *output = 0;
            std::scoped_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* token = findToken(device->tokens, pool, TokenKind::commandPool);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            const auto nativePool = rachis::CommandPoolHandle{token->native};
            const auto id = device->commands.emplace(activeTokenSource());
            if (id == 0)
            {
                return fail(error, RACHIS_STATUS_RESOURCE_EXHAUSTED, "C handle space exhausted");
            }
            try
            {
                auto created = device->native.acquireCommandBuffer(nativePool);
                if (!created)
                {
                    device->commands.erase(id);
                    return result(error, created.error());
                }
                device->commands.find(id)->command = std::move(*created);
                *output = id;
                return RACHIS_STATUS_OK;
            }
            catch (...)
            {
                device->commands.erase(id);
                throw;
            }
        });
    }

    rachis_status rachis_command_copy_buffer(rachis_device* device,
                                             rachis_handle command,
                                             rachis_handle source,
                                             rachis_handle destination,
                                             std::uint64_t sourceOffset,
                                             std::uint64_t destinationOffset,
                                             std::uint64_t size,
                                             rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto* sourceEntry = findBuffer(device->tokens, source);
            const auto* destinationEntry = findBuffer(device->tokens, destination);
            if (sourceEntry == nullptr || destinationEntry == nullptr)
            {
                return invalidHandle(error);
            }
            return result(error,
                          device->native.copyBuffer(
                              *commandBuffer,
                              rachis::BufferCopy{.source = rachis::BufferHandle{sourceEntry->native},
                                                 .sourceOffset = sourceOffset,
                                                 .destination = rachis::BufferHandle{destinationEntry->native},
                                                 .destinationOffset = destinationOffset,
                                                 .size = size}));
        });
    }

    rachis_status rachis_command_copy_buffer_to_texture(rachis_device* device,
                                                        rachis_handle command,
                                                        const rachis_buffer_texture_copy_desc* desc,
                                                        rachis_error* error)
    {
        return boundary(error,
                        [&]() -> rachis_status { return copyBufferTexture(device, command, desc, error, true); });
    }

    rachis_status rachis_command_copy_texture_to_buffer(rachis_device* device,
                                                        rachis_handle command,
                                                        const rachis_buffer_texture_copy_desc* desc,
                                                        rachis_error* error)
    {
        return boundary(error,
                        [&]() -> rachis_status { return copyBufferTexture(device, command, desc, error, false); });
    }

    rachis_status rachis_command_fill_buffer(rachis_device* device,
                                             rachis_handle command,
                                             rachis_handle buffer,
                                             std::uint64_t offset,
                                             std::uint64_t size,
                                             std::uint32_t value,
                                             rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& commandBuffer) {
                const auto* token = findBuffer(device->tokens, buffer);
                if (token == nullptr)
                {
                    return invalidHandle(error);
                }
                return result(
                    error,
                    device->native.fillBuffer(commandBuffer, rachis::BufferHandle{token->native}, offset, size, value));
            });
        });
    }

    rachis_status rachis_command_clear_texture(rachis_device* device,
                                               rachis_handle command,
                                               const rachis_texture_clear_desc* desc,
                                               rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!device || !desc)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or clear descriptor is null");
            if (!validDesc(desc))
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported texture clear descriptor");
            if (!validAspect(desc->aspect) ||
                (desc->aspect == RACHIS_ASPECT_COLOR && desc->color.type > RACHIS_STORAGE_TEXTURE_CLEAR_SINT32))
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid texture clear aspect or color type");
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& cb) {
                const auto* tex = findTexture(device->tokens, desc->texture);
                if (!tex)
                    return invalidHandle(error);
                rachis::TextureClearValue value{};
                if (desc->aspect == RACHIS_ASPECT_DEPTH)
                    value.depth = desc->depth;
                else if (desc->aspect == RACHIS_ASPECT_STENCIL)
                    value.stencil = desc->stencil;
                else
                {
                    value.color.type = static_cast<rachis::StorageTextureClearType>(desc->color.type);
                    switch (value.color.type)
                    {
                    case rachis::StorageTextureClearType::float32:
                        std::memcpy(value.color.float32.data(), desc->color.float32, sizeof(desc->color.float32));
                        break;
                    case rachis::StorageTextureClearType::uint32:
                        std::memcpy(value.color.uint32.data(), desc->color.uint32, sizeof(desc->color.uint32));
                        break;
                    case rachis::StorageTextureClearType::sint32:
                        std::memcpy(value.color.sint32.data(), desc->color.sint32, sizeof(desc->color.sint32));
                        break;
                    }
                }
                return result(error,
                              device->native.clearTexture(cb,
                                                          rachis::TextureHandle{tex->native},
                                                          {desc->first_mip_level,
                                                           desc->mip_level_count,
                                                           desc->first_array_layer,
                                                           desc->array_layer_count,
                                                           static_cast<rachis::TextureAspect>(desc->aspect)},
                                                          value));
            });
        });
    }

    rachis_status rachis_command_clear_storage_texture(rachis_device* device,
                                                       rachis_handle command,
                                                       rachis_handle view,
                                                       const rachis_storage_texture_clear_value* value,
                                                       rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || value == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or clear value is null");
            }
            if (value->type > RACHIS_STORAGE_TEXTURE_CLEAR_SINT32)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid storage texture clear type");
            }
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& commandBuffer) {
                const auto* token = findView(device->tokens, view);
                if (token == nullptr)
                {
                    return invalidHandle(error);
                }
                const auto channels = rachis::detail::storageTextureClearFormat(token->format);
                const std::size_t present = channels.has_value() ? channels->channelCount : 0U;
                rachis::StorageTextureClearValue clear{.type =
                                                           static_cast<rachis::StorageTextureClearType>(value->type)};
                switch (value->type)
                {
                case RACHIS_STORAGE_TEXTURE_CLEAR_FLOAT32:
                    std::copy_n(value->float32, present, clear.float32.begin());
                    break;
                case RACHIS_STORAGE_TEXTURE_CLEAR_UINT32:
                    std::copy_n(value->uint32, present, clear.uint32.begin());
                    break;
                default:
                    std::copy_n(value->sint32, present, clear.sint32.begin());
                    break;
                }
                return result(
                    error,
                    device->native.clearStorageTexture(commandBuffer, rachis::TextureViewHandle{token->native}, clear));
            });
        });
    }

    rachis_status rachis_command_barriers(rachis_device* device,
                                          rachis_handle command,
                                          const rachis_barrier_batch* batch,
                                          rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            if (batch == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(batch))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported barrier batch layout");
            }
            if (!validArray(batch->global_barriers, batch->global_barrier_count) ||
                !validArray(batch->buffer_barriers, batch->buffer_barrier_count) ||
                !validArray(batch->texture_barriers, batch->texture_barrier_count))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "barrier arrays are null");
            }
            const auto validSync = [](std::uint32_t stagesBefore,
                                      std::uint32_t stagesAfter,
                                      std::uint32_t accessBefore,
                                      std::uint32_t accessAfter) noexcept {
                return validStages(stagesBefore) && validStages(stagesAfter) && validAccess(accessBefore) &&
                       validAccess(accessAfter);
            };
            std::vector<rachis::GlobalBarrier> globals;
            globals.reserve(batch->global_barrier_count);
            for (std::uint32_t i = 0; i < batch->global_barrier_count; ++i)
            {
                const auto& value = batch->global_barriers[i];
                if (!validSync(value.stages_before, value.stages_after, value.access_before, value.access_after))
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid global barrier");
                }
                globals.push_back({.stagesBefore = static_cast<rachis::PipelineStage>(value.stages_before),
                                   .stagesAfter = static_cast<rachis::PipelineStage>(value.stages_after),
                                   .accessBefore = static_cast<rachis::Access>(value.access_before),
                                   .accessAfter = static_cast<rachis::Access>(value.access_after)});
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            std::vector<rachis::BufferBarrier> buffers;
            buffers.reserve(batch->buffer_barrier_count);
            for (std::uint32_t i = 0; i < batch->buffer_barrier_count; ++i)
            {
                const auto& value = batch->buffer_barriers[i];
                if (!validSync(value.stages_before, value.stages_after, value.access_before, value.access_after))
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid buffer barrier");
                }
                const auto* buffer = findBuffer(device->tokens, value.buffer);
                if (buffer == nullptr)
                {
                    return invalidHandle(error);
                }
                buffers.push_back({.buffer = rachis::BufferHandle{buffer->native},
                                   .stagesBefore = static_cast<rachis::PipelineStage>(value.stages_before),
                                   .stagesAfter = static_cast<rachis::PipelineStage>(value.stages_after),
                                   .accessBefore = static_cast<rachis::Access>(value.access_before),
                                   .accessAfter = static_cast<rachis::Access>(value.access_after),
                                   .offset = value.offset,
                                   .size = value.size});
            }
            std::vector<rachis::TextureBarrier> textures;
            textures.reserve(batch->texture_barrier_count);
            for (std::uint32_t i = 0; i < batch->texture_barrier_count; ++i)
            {
                const auto& value = batch->texture_barriers[i];
                if (!validSync(value.stages_before, value.stages_after, value.access_before, value.access_after) ||
                    !validLayout(value.layout_before) || !validLayout(value.layout_after) || !validAspect(value.aspect))
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid texture barrier");
                }
                const auto* texture = findTexture(device->tokens, value.texture);
                if (texture == nullptr)
                {
                    return invalidHandle(error);
                }
                textures.push_back({
                    .texture = rachis::TextureHandle{texture->native},
                    .stagesBefore = static_cast<rachis::PipelineStage>(value.stages_before),
                    .stagesAfter = static_cast<rachis::PipelineStage>(value.stages_after),
                    .accessBefore = static_cast<rachis::Access>(value.access_before),
                    .accessAfter = static_cast<rachis::Access>(value.access_after),
                    .layoutBefore = static_cast<rachis::TextureLayout>(value.layout_before),
                    .layoutAfter = static_cast<rachis::TextureLayout>(value.layout_after),
                    .subresources = {.firstMipLevel = value.first_mip_level,
                                     .mipLevelCount = value.mip_level_count,
                                     .firstArrayLayer = value.first_array_layer,
                                     .arrayLayerCount = value.array_layer_count,
                                     .aspect = static_cast<rachis::TextureAspect>(value.aspect)},
                });
            }
            return result(error,
                          device->native.resourceBarriers(*commandBuffer,
                                                          rachis::ResourceBarrierBatch{
                                                              .globalBarriers = globals,
                                                              .bufferBarriers = buffers,
                                                              .textureBarriers = textures,
                                                          }));
        });
    }

    rachis_status rachis_command_begin_rendering(rachis_device* device,
                                                 rachis_handle command,
                                                 const rachis_rendering_desc* desc,
                                                 rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported rendering descriptor layout");
            }
            if (desc->fixed_shading_rate_image > 1)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "fixed_shading_rate_image must be zero or one");
            if (!validArray(desc->color_attachments, desc->color_attachment_count))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "color attachments are null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            std::vector<rachis::ColorAttachment> colors;
            colors.reserve(desc->color_attachment_count);
            for (std::uint32_t i = 0; i < desc->color_attachment_count; ++i)
            {
                const auto& value = desc->color_attachments[i];
                if (value.load_op > RACHIS_LOAD_OP_DISCARD || value.store_op > RACHIS_STORE_OP_DISCARD)
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid color attachment operation");
                }
                const auto* view = findView(device->tokens, value.view);
                if (view == nullptr)
                {
                    return invalidHandle(error);
                }
                const auto* resolve = value.resolve_view ? findView(device->tokens, value.resolve_view) : nullptr;
                if (value.resolve_view && !resolve)
                    return invalidHandle(error);
                if (resolve && value.resolve_mode > RACHIS_RESOLVE_MAXIMUM)
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid resolve mode");
                colors.push_back({
                    .view = rachis::TextureViewHandle{view->native},
                    .loadOperation = static_cast<rachis::LoadOperation>(value.load_op),
                    .storeOperation = static_cast<rachis::StoreOperation>(value.store_op),
                    .clearValue =
                        {value.clear_color[0], value.clear_color[1], value.clear_color[2], value.clear_color[3]},
                    .resolveView = resolve ? rachis::TextureViewHandle{resolve->native} : rachis::TextureViewHandle{},
                    .resolveMode = static_cast<rachis::ResolveMode>(value.resolve_mode),
                });
            }
            std::optional<rachis::DepthStencilAttachment> depthStencil;
            if (const auto* value = desc->depth_stencil_attachment; value != nullptr)
            {
                if (value->depth_load_op > RACHIS_LOAD_OP_DISCARD || value->depth_store_op > RACHIS_STORE_OP_DISCARD ||
                    value->stencil_load_op > RACHIS_LOAD_OP_DISCARD ||
                    value->stencil_store_op > RACHIS_STORE_OP_DISCARD)
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid depth-stencil attachment operation");
                }
                const auto* view = findView(device->tokens, value->view);
                if (view == nullptr)
                {
                    return invalidHandle(error);
                }
                const auto* resolve = value->resolve_view ? findView(device->tokens, value->resolve_view) : nullptr;
                if (value->resolve_view && !resolve)
                    return invalidHandle(error);
                if (resolve &&
                    (value->resolve_mode > RACHIS_RESOLVE_MAXIMUM || value->resolve_aspect < RACHIS_ASPECT_DEPTH ||
                     value->resolve_aspect > RACHIS_ASPECT_STENCIL))
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid depth/stencil resolve mode or aspect");
                depthStencil = rachis::DepthStencilAttachment{
                    .view = rachis::TextureViewHandle{view->native},
                    .depthLoadOperation = static_cast<rachis::LoadOperation>(value->depth_load_op),
                    .depthStoreOperation = static_cast<rachis::StoreOperation>(value->depth_store_op),
                    .depthClearValue = value->depth_clear_value,
                    .stencilLoadOperation = static_cast<rachis::LoadOperation>(value->stencil_load_op),
                    .stencilStoreOperation = static_cast<rachis::StoreOperation>(value->stencil_store_op),
                    .stencilClearValue = value->stencil_clear_value,
                    .resolveView = resolve ? rachis::TextureViewHandle{resolve->native} : rachis::TextureViewHandle{},
                    .resolveMode = static_cast<rachis::ResolveMode>(value->resolve_mode),
                    .resolveAspect = static_cast<rachis::TextureAspect>(value->resolve_aspect),
                };
            }
            std::optional<rachis::AttachmentlessRenderingDesc> attachmentless;
            const bool hasArea = desc->attachmentless_width != 0 || desc->attachmentless_height != 0 ||
                                 desc->attachmentless_layer_count != 0 || desc->attachmentless_sample_count != 0;
            if (hasArea && colors.empty() && !depthStencil.has_value())
            {
                attachmentless = rachis::AttachmentlessRenderingDesc{
                    .width = desc->attachmentless_width,
                    .height = desc->attachmentless_height,
                    .layerCount = desc->attachmentless_layer_count == 0 ? 1U : desc->attachmentless_layer_count,
                    .sampleCount = desc->attachmentless_sample_count == 0 ? 1U : desc->attachmentless_sample_count,
                };
            }
            else if (hasArea)
            {
                return fail(error,
                            RACHIS_STATUS_INVALID_ARGUMENT,
                            "attachmentless rendering fields must be zero when the pass has attachments");
            }
            return result(error,
                          device->native.beginRendering(
                              *commandBuffer,
                              rachis::RenderingDesc{.colorAttachments = colors,
                                                    .depthStencilAttachment = depthStencil,
                                                    .attachmentless = attachmentless,
                                                    .fixedShadingRateImage = desc->fixed_shading_rate_image != 0}));
        });
    }

    rachis_status rachis_command_end_rendering(rachis_device* device, rachis_handle command, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            return result(error, device->native.endRendering(*commandBuffer));
        });
    }

    rachis_status rachis_command_discard(rachis_device* device, rachis_handle command, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            if (!device->commands.erase(command))
            {
                return invalidHandle(error);
            }
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_command_submit(rachis_device* device,
                                        rachis_handle command,
                                        rachis_handle* timeline,
                                        rachis_error* error)
    {
        return rachis_command_submit_with_waits(device, command, nullptr, 0, timeline, error);
    }

    rachis_status rachis_command_submit_with_waits(rachis_device* device,
                                                   rachis_handle command,
                                                   const rachis_handle* waits,
                                                   uint32_t waitCount,
                                                   rachis_handle* timeline,
                                                   rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || timeline == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output timeline is null");
            }
            *timeline = 0;
            std::scoped_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            auto* const entry = device->commands.find(command);
            if (entry == nullptr || !entry->command.isValid())
            {
                return invalidHandle(error);
            }
            if (!validArray(waits, waitCount))
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "wait array is null");
            std::vector<rachis::TimelinePoint> points;
            points.reserve(waitCount);
            for (const auto handle : std::span{waits, waitCount})
            {
                const auto* point = device->timelines.find(handle);
                if (!point)
                    return invalidHandle(error);
                points.push_back(*point);
            }
            const auto id = device->timelines.emplace(activeTokenSource());
            if (id == 0)
            {
                return fail(error, RACHIS_STATUS_RESOURCE_EXHAUSTED, "C handle space exhausted");
            }
            std::optional<rachis::Result<rachis::TimelinePoint>> submitted;
            try
            {
                submitted.emplace(device->native.submit(std::span<rachis::CommandBuffer>{&entry->command, 1}, points));
            }
            catch (...)
            {
                device->timelines.erase(id);
                if (!entry->command.isValid())
                {
                    device->commands.erase(command);
                }
                throw;
            }
            if (!*submitted)
            {
                device->timelines.erase(id);
                if (!entry->command.isValid())
                {
                    device->commands.erase(command);
                }
                return result(error, submitted->error());
            }
            *device->timelines.find(id) = **submitted;
            device->commands.erase(command);
            *timeline = id;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_timeline_wait(rachis_device* device, rachis_handle timeline, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            rachis::TimelinePoint point;
            {
                std::shared_lock const lock(device->mutex);
                const auto* const entry = device->timelines.find(timeline);
                if (entry == nullptr)
                {
                    return invalidHandle(error);
                }
                point = *entry;
            }
#ifdef RACHIS_TESTING
            invokeTimelineWaitHook(timeline);
#endif
            return result(error, device->native.wait(point));
        });
    }

    rachis_status rachis_timeline_release(rachis_device* device, rachis_handle timeline, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            if (!device->timelines.erase(timeline))
            {
                return invalidHandle(error);
            }
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_binding_layout_create(rachis_device* device,
                                               const rachis_binding_layout_desc* desc,
                                               rachis_handle* output,
                                               rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output layout is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported binding layout descriptor");
            }
            if (!validArray(desc->entries, desc->entry_count))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "binding layout entries are null");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            std::vector<std::vector<rachis::SamplerHandle>> immutableSamplers;
            std::vector<rachis::BindingLayoutEntry> entries;
            entries.reserve(desc->entry_count);
            for (std::uint32_t i = 0; i < desc->entry_count; ++i)
            {
                const auto& value = desc->entries[i];
                if (!validBindingType(value.type) || value.count == 0 || value.visibility == 0 ||
                    (value.visibility & ~RACHIS_SHADER_ALL) != 0 || (value.flags & ~knownBindingFlags) != 0)
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid binding layout entry");
                }
                if (!validArray(value.immutable_samplers, value.immutable_sampler_count) ||
                    (value.immutable_sampler_count &&
                     ((value.type != RACHIS_BINDING_SAMPLER && value.type != RACHIS_BINDING_COMBINED_TEXTURE_SAMPLER) ||
                      value.immutable_sampler_count != value.count)))
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid immutable sampler array");
                std::span<const rachis::SamplerHandle> handles;
                if (value.immutable_sampler_count)
                {
                    auto& retained = immutableSamplers.emplace_back();
                    retained.reserve(value.immutable_sampler_count);
                    for (std::uint32_t j = 0; j < value.immutable_sampler_count; ++j)
                    {
                        const auto* sampler =
                            findToken(device->tokens, value.immutable_samplers[j], TokenKind::sampler);
                        if (!sampler)
                            return invalidHandle(error);
                        retained.push_back(rachis::SamplerHandle{sampler->native});
                    }
                    handles = retained;
                }
                entries.push_back(rachis::BindingLayoutEntry{
                    .binding = value.binding,
                    .type = static_cast<rachis::BindingType>(value.type),
                    .visibility = static_cast<rachis::ShaderStage>(value.visibility),
                    .count = value.count,
                    .flags = static_cast<rachis::BindingFlag>(value.flags),
                    .immutableSamplers = handles,
                });
            }
            return createToken(*device, lock, TokenKind::bindingLayout, output, error, [&] {
                return device->native.createBindingLayout({.entries = entries, .label = optionalString(desc->label)});
            });
        });
    }

    rachis_status rachis_binding_layout_destroy(rachis_device* device, rachis_handle layout, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            return destroyToken(*device, TokenKind::bindingLayout, layout, error, [&](std::uint64_t native) {
                return device->native.destroyBindingLayout(rachis::BindingLayoutHandle{native});
            });
        });
    }

    rachis_status rachis_binding_pool_create(rachis_device* device,
                                             const rachis_binding_pool_desc* desc,
                                             rachis_handle* output,
                                             rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output pool is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported binding pool descriptor");
            }
            if (!validArray(desc->sizes, desc->size_count))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "binding pool sizes are null");
            }
            std::vector<rachis::BindingPoolSize> sizes;
            sizes.reserve(desc->size_count);
            for (std::uint32_t i = 0; i < desc->size_count; ++i)
            {
                const auto& value = desc->sizes[i];
                if (!validBindingType(value.type))
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid binding pool type");
                }
                sizes.push_back(
                    {.type = static_cast<rachis::BindingType>(value.type), .descriptorCount = value.descriptor_count});
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            return createToken(*device, lock, TokenKind::bindingPool, output, error, [&] {
                return device->native.createBindingPool(
                    {.maxBindingSets = desc->max_binding_sets, .sizes = sizes, .label = optionalString(desc->label)});
            });
        });
    }

    rachis_status rachis_binding_pool_destroy(rachis_device* device, rachis_handle pool, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            return destroyToken(*device, TokenKind::bindingPool, pool, error, [&](std::uint64_t native) {
                return device->native.destroyBindingPool(rachis::BindingPoolHandle{native});
            });
        });
    }

    rachis_status rachis_binding_set_create(rachis_device* device,
                                            const rachis_binding_set_desc* desc,
                                            rachis_handle* output,
                                            rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output set is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported binding set descriptor");
            }
            if (!validArray(desc->writes, desc->write_count) ||
                !validArray(desc->texture_writes, desc->texture_write_count) ||
                !validArray(desc->sampler_writes, desc->sampler_write_count))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "binding writes are null");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* layout = findToken(device->tokens, desc->layout, TokenKind::bindingLayout);
            const auto* pool = findToken(device->tokens, desc->pool, TokenKind::bindingPool);
            if (layout == nullptr || pool == nullptr)
            {
                return invalidHandle(error);
            }
            const auto nativeLayout = rachis::BindingLayoutHandle{layout->native};
            const auto nativePool = rachis::BindingPoolHandle{pool->native};
            std::vector<rachis::BindingWrite> writes;
            if (const auto status = collectBindingWrites(*device,
                                                         std::span{desc->writes, desc->write_count},
                                                         std::span{desc->texture_writes, desc->texture_write_count},
                                                         std::span{desc->sampler_writes, desc->sampler_write_count},
                                                         false,
                                                         writes,
                                                         error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            return createToken(*device, lock, TokenKind::bindingSet, output, error, [&] {
                return device->native.createBindingSet({.layout = nativeLayout,
                                                        .writes = writes,
                                                        .variableDescriptorCount = desc->variable_descriptor_count,
                                                        .label = optionalString(desc->label),
                                                        .pool = nativePool});
            });
        });
    }

    rachis_status rachis_binding_set_update(rachis_device* device,
                                            rachis_handle set,
                                            const rachis_binding_set_update_desc* desc,
                                            rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported binding set update descriptor");
            }
            if (!validArray(desc->writes, desc->write_count) ||
                !validArray(desc->texture_writes, desc->texture_write_count) ||
                !validArray(desc->sampler_writes, desc->sampler_write_count))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "binding writes are null");
            }
            std::scoped_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* token = findToken(device->tokens, set, TokenKind::bindingSet);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            std::vector<rachis::BindingWrite> writes;
            if (const auto status = collectBindingWrites(*device,
                                                         std::span{desc->writes, desc->write_count},
                                                         std::span{desc->texture_writes, desc->texture_write_count},
                                                         std::span{desc->sampler_writes, desc->sampler_write_count},
                                                         true,
                                                         writes,
                                                         error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            return result(error, device->native.updateBindingSet(rachis::BindingSetHandle{token->native}, writes));
        });
    }

    rachis_status rachis_binding_set_destroy(rachis_device* device, rachis_handle set, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            return destroyToken(*device, TokenKind::bindingSet, set, error, [&](std::uint64_t native) {
                return device->native.destroyBindingSet(rachis::BindingSetHandle{native});
            });
        });
    }

    rachis_status rachis_upscaler_query_render_sizes(rachis_device* device,
                                                     uint32_t quality,
                                                     rachis_upscaler_extent extent,
                                                     rachis_upscaler_render_sizes* output,
                                                     rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!output)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "output sizes are null");
            *output = {};
            if (!device || quality > RACHIS_UPSCALER_QUALITY_ULTRA_PERFORMANCE)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid device or quality");
            std::shared_lock lock(device->mutex);
            auto sizes = device->native.queryUpscalerRenderSizes(static_cast<rachis::UpscalerQuality>(quality),
                                                                 {extent.width, extent.height});
            if (!sizes)
                return result(error, sizes.error());
            *output = {{sizes->optimal.width, sizes->optimal.height},
                       {sizes->minimum.width, sizes->minimum.height},
                       {sizes->maximum.width, sizes->maximum.height}};
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_upscaler_create(rachis_device* device,
                                         const rachis_upscaler_desc* desc,
                                         rachis_handle* output,
                                         rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!output)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "output handle is null");
            *output = 0;
            if (!device || !desc)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or descriptor is null");
            if (!validDesc(desc))
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported upscaler descriptor");
            if (desc->quality > RACHIS_UPSCALER_QUALITY_ULTRA_PERFORMANCE || desc->hdr > 1 || desc->reverse_depth > 1 ||
                desc->render_size_motion_vectors > 1 || desc->motion_vectors_include_jitter > 1)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid upscaler settings");
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
                return *lost;
            return createToken(*device, lock, TokenKind::upscaler, output, error, [&] {
                return device->native.createUpscaler({static_cast<rachis::UpscalerQuality>(desc->quality),
                                                      {desc->output.width, desc->output.height},
                                                      desc->hdr != 0,
                                                      desc->reverse_depth != 0,
                                                      desc->render_size_motion_vectors != 0,
                                                      desc->motion_vectors_include_jitter != 0});
            });
        });
    }

    rachis_status rachis_upscaler_destroy(rachis_device* device, rachis_handle handle, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!device)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            std::scoped_lock lock(device->mutex);
            return destroyToken(*device, TokenKind::upscaler, handle, error, [&](std::uint64_t native) {
                return device->native.destroyUpscaler(rachis::UpscalerHandle{native});
            });
        });
    }

    rachis_status rachis_command_upscale(rachis_device* device,
                                         rachis_handle command,
                                         rachis_handle handle,
                                         const rachis_upscale_desc* desc,
                                         rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!device || !desc)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or descriptor is null");
            if (!validDesc(desc))
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported upscale descriptor");
            if (desc->reset > 1)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid reset flag");
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& cb) {
                const auto* feature = findToken(device->tokens, handle, TokenKind::upscaler);
                const auto* color = findView(device->tokens, desc->color);
                const auto* depth = findView(device->tokens, desc->depth);
                const auto* motion = findView(device->tokens, desc->motion_vectors);
                const auto* output = findView(device->tokens, desc->output);
                if (!feature || !color || !depth || !motion || !output)
                    return invalidHandle(error);
                return result(error,
                              device->native.upscale(cb,
                                                     rachis::UpscalerHandle{feature->native},
                                                     {.color = rachis::TextureViewHandle{color->native},
                                                      .depth = rachis::TextureViewHandle{depth->native},
                                                      .motionVectors = rachis::TextureViewHandle{motion->native},
                                                      .output = rachis::TextureViewHandle{output->native},
                                                      .renderX = desc->render_x,
                                                      .renderY = desc->render_y,
                                                      .renderSize = {desc->render_size.width, desc->render_size.height},
                                                      .jitterX = desc->jitter_x,
                                                      .jitterY = desc->jitter_y,
                                                      .motionScaleX = desc->motion_scale_x,
                                                      .motionScaleY = desc->motion_scale_y,
                                                      .preExposure = desc->pre_exposure,
                                                      .reset = desc->reset != 0}));
            });
        });
    }

    rachis_status rachis_sampler_create(rachis_device* device,
                                        const rachis_sampler_desc* desc,
                                        rachis_handle* output,
                                        rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output sampler is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported sampler descriptor");
            }
            if (desc->min_filter > RACHIS_FILTER_LINEAR || desc->mag_filter > RACHIS_FILTER_LINEAR ||
                desc->mip_filter > RACHIS_MIP_FILTER_LINEAR || desc->address_u > RACHIS_ADDRESS_CLAMP_TO_BORDER ||
                desc->address_v > RACHIS_ADDRESS_CLAMP_TO_BORDER || desc->address_w > RACHIS_ADDRESS_CLAMP_TO_BORDER ||
                desc->border_color > RACHIS_BORDER_OPAQUE_WHITE)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid sampler descriptor");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto capabilities = device->native.capabilities();
            if (!capabilities)
            {
                return fail(error, RACHIS_STATUS_INVALID_STATE, "device has no capabilities");
            }
            const auto anisotropy = std::clamp(desc->max_anisotropy, 1U, maxSamplerAnisotropy(*capabilities));
            return createToken(*device, lock, TokenKind::sampler, output, error, [&] {
                return device->native.createSampler(
                    {.minFilter = static_cast<rachis::FilterMode>(desc->min_filter),
                     .magFilter = static_cast<rachis::FilterMode>(desc->mag_filter),
                     .mipFilter = static_cast<rachis::MipmapFilterMode>(desc->mip_filter),
                     .addressU = static_cast<rachis::AddressMode>(desc->address_u),
                     .addressV = static_cast<rachis::AddressMode>(desc->address_v),
                     .addressW = static_cast<rachis::AddressMode>(desc->address_w),
                     .maxAnisotropy = anisotropy,
                     .borderColor = static_cast<rachis::BorderColor>(desc->border_color),
                     .label = optionalString(desc->label)});
            });
        });
    }

    rachis_status rachis_sampler_destroy(rachis_device* device, rachis_handle sampler, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            return destroyToken(*device, TokenKind::sampler, sampler, error, [&](std::uint64_t native) {
                return device->native.destroySampler(rachis::SamplerHandle{native});
            });
        });
    }

    rachis_status rachis_shader_module_create(rachis_device* device,
                                              const rachis_shader_module_desc* desc,
                                              rachis_handle* output,
                                              rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output shader is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported shader descriptor");
            }
            const bool workgroupStage = desc->stage == RACHIS_SHADER_COMPUTE || desc->stage == RACHIS_SHADER_TASK ||
                                        desc->stage == RACHIS_SHADER_MESH;
            const bool reflectInterface = desc->reflect_interface != 0;
            const bool declaresWorkgroup = workgroupStage && !reflectInterface;
            if ((desc->stage != RACHIS_SHADER_VERTEX && desc->stage != RACHIS_SHADER_PIXEL && !workgroupStage) ||
                !validHostByteSpan(desc->bytecode, desc->bytecode_size) ||
                !validArray(desc->bindings, desc->binding_count) ||
                !validArray(desc->push_constants, desc->push_constant_count) ||
                !validArray(desc->vertex_input_locations, desc->vertex_input_location_count) ||
                !validArray(desc->metal_source_bindings, desc->metal_source_binding_count) ||
                desc->vertex_input_location_count > RACHIS_MAX_VERTEX_ATTRIBUTES || desc->draw_index > 1 ||
                desc->code_format > RACHIS_SHADER_CODE_METAL_SOURCE || desc->reflect_interface > 1 ||
                desc->flip_metal_spirv_vertex_y > 1 || desc->metal_framebuffer_fetch > 1 ||
                (declaresWorkgroup && (desc->workgroup_x == 0 || desc->workgroup_y == 0 || desc->workgroup_z == 0)) ||
                (!declaresWorkgroup && (desc->workgroup_x != 0 || desc->workgroup_y != 0 || desc->workgroup_z != 0)))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid shader descriptor");
            }
            std::vector<rachis::SpecializationConstant> specializationConstants;
            if (!convertSpecializationConstants(
                    desc->specialization_constants, desc->specialization_constant_count, specializationConstants))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid shader specialization constants");
            }
            std::vector<rachis::ShaderStageVariable> inputs;
            std::vector<rachis::ShaderStageVariable> outputs;
            const auto* stageInterface = desc->metal_stage_interface;
            if (stageInterface != nullptr &&
                (desc->code_format != RACHIS_SHADER_CODE_METAL_SOURCE ||
                 !convertStageVariables(stageInterface->inputs, stageInterface->input_count, inputs) ||
                 !convertStageVariables(stageInterface->outputs, stageInterface->output_count, outputs)))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid Metal stage interface");
            }
            std::vector<rachis::MetalSourceBinding> metalSourceBindings;
            metalSourceBindings.reserve(desc->metal_source_binding_count);
            for (std::uint32_t i = 0; i < desc->metal_source_binding_count; ++i)
            {
                const auto& value = desc->metal_source_bindings[i];
                metalSourceBindings.push_back({.set = value.set, .binding = value.binding, .index = value.index});
            }
            std::vector<rachis::ShaderBindingRequirement> bindings;
            bindings.reserve(desc->binding_count);
            for (std::uint32_t i = 0; i < desc->binding_count; ++i)
            {
                const auto& value = desc->bindings[i];
                if (!validBindingType(value.type) || value.count == 0)
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid shader binding requirement");
                }
                bindings.push_back({.set = value.set,
                                    .binding = value.binding,
                                    .type = static_cast<rachis::ShaderResourceType>(value.type),
                                    .count = value.count});
            }
            std::vector<rachis::ShaderPushConstantRequirement> pushConstants;
            pushConstants.reserve(desc->push_constant_count);
            for (std::uint32_t i = 0; i < desc->push_constant_count; ++i)
            {
                const auto& value = desc->push_constants[i];
                pushConstants.push_back({.offset = value.offset, .size = value.size});
            }
            const auto bytecode = std::span<const std::byte>{static_cast<const std::byte*>(desc->bytecode),
                                                             static_cast<std::size_t>(desc->bytecode_size)};
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            return createToken(*device, lock, TokenKind::shaderModule, output, error, [&] {
                rachis::ShaderModuleDesc native{};
                native.stage = static_cast<rachis::ShaderStage>(desc->stage);
                native.bytecode = bytecode;
                native.entryPoint =
                    desc->entry_point == nullptr ? std::string_view{"main"} : optionalString(desc->entry_point);
                native.label = optionalString(desc->label);
                native.shaderInterface.bindings = bindings;
                native.shaderInterface.pushConstants = pushConstants;
                if (desc->vertex_input_location_count != 0)
                {
                    native.shaderInterface.vertexInputLocations =
                        std::span<const std::uint32_t>{desc->vertex_input_locations, desc->vertex_input_location_count};
                }
                if (declaresWorkgroup)
                {
                    native.shaderInterface.workgroupSize =
                        rachis::ShaderWorkgroupSize{desc->workgroup_x, desc->workgroup_y, desc->workgroup_z};
                }
                native.shaderInterface.drawIndex = desc->draw_index != 0;
                native.specializationConstants = specializationConstants;
                native.codeFormat = static_cast<rachis::ShaderCodeFormat>(desc->code_format);
                native.reflectInterface = reflectInterface;
                native.flipMetalSpirvVertexY = desc->flip_metal_spirv_vertex_y != 0;
                native.metalFramebufferFetch = desc->metal_framebuffer_fetch != 0;
                if (stageInterface != nullptr)
                {
                    native.metalSource.stageInterface =
                        rachis::ShaderStageInterfaceDesc{.inputs = inputs, .outputs = outputs};
                }
                native.metalSource.bindings = metalSourceBindings;
                native.metalSource.pushConstantBufferIndex = desc->metal_push_constant_buffer_index;
                return device->native.createShaderModule(native);
            });
        });
    }

    rachis_status rachis_shader_module_destroy(rachis_device* device, rachis_handle shader, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            return destroyToken(*device, TokenKind::shaderModule, shader, error, [&](std::uint64_t native) {
                return device->native.destroyShaderModule(rachis::ShaderModuleHandle{native});
            });
        });
    }

    rachis_status rachis_shader_module_get_interface(rachis_device* device,
                                                     rachis_handle shader,
                                                     rachis_shader_module_interface* output,
                                                     rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or interface output is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid shader interface output layout");
            }
            if (!validArray(output->bindings, output->binding_capacity))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid shader interface binding array");
            }
            if (!validArray(output->vertex_input_locations, output->vertex_input_location_capacity))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid shader interface vertex location array");
            }
            std::scoped_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* token = findToken(device->tokens, shader, TokenKind::shaderModule);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            auto snapshot = device->native.shaderModuleInterface(rachis::ShaderModuleHandle{token->native});
            if (!snapshot)
            {
                return result(error, snapshot.error());
            }
            const auto bindingCount = static_cast<std::uint32_t>(snapshot->bindings.size());
            const auto written = std::min(bindingCount, output->binding_capacity);
            for (std::uint32_t i = 0; i < written; ++i)
            {
                const auto& binding = snapshot->bindings[i];
                output->bindings[i] = rachis_shader_binding_requirement{
                    .set = binding.set,
                    .binding = binding.binding,
                    .type = static_cast<std::uint32_t>(binding.type),
                    .count = binding.count,
                };
            }
            output->binding_count = bindingCount;
            const auto locationCount = static_cast<std::uint32_t>(snapshot->vertexInputLocations.size());
            const auto writtenLocations = std::min(locationCount, output->vertex_input_location_capacity);
            for (std::uint32_t i = 0; i < writtenLocations; ++i)
            {
                output->vertex_input_locations[i] = snapshot->vertexInputLocations[i];
            }
            output->vertex_input_location_count = locationCount;
            std::uint32_t pushConstantSize = 0;
            for (const auto& range : snapshot->pushConstants)
            {
                pushConstantSize = std::max(pushConstantSize, range.offset + range.size);
            }
            output->push_constant_size = pushConstantSize;
            const auto workgroup = snapshot->workgroupSize.value_or(rachis::ShaderWorkgroupSize{});
            output->workgroup_x = workgroup.x;
            output->workgroup_y = workgroup.y;
            output->workgroup_z = workgroup.z;
            output->draw_index = snapshot->drawIndex ? 1U : 0U;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_pipeline_layout_create(rachis_device* device,
                                                const rachis_pipeline_layout_desc* desc,
                                                rachis_handle* output,
                                                rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output pipeline layout is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported pipeline layout descriptor");
            }
            if (!validArray(desc->binding_layouts, desc->binding_layout_count) ||
                !validArray(desc->push_constant_ranges, desc->push_constant_range_count) ||
                desc->binding_layout_count > rachis::maxBindingSets || desc->draw_index > 1)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid pipeline binding layouts");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            std::vector<rachis::BindingLayoutHandle> layouts;
            layouts.reserve(desc->binding_layout_count);
            for (std::uint32_t i = 0; i < desc->binding_layout_count; ++i)
            {
                const auto handle = desc->binding_layouts[i];
                if (handle == 0)
                {
                    layouts.push_back({});
                    continue;
                }
                const auto* layout = findToken(device->tokens, handle, TokenKind::bindingLayout);
                if (layout == nullptr)
                {
                    return invalidHandle(error);
                }
                layouts.push_back(rachis::BindingLayoutHandle{layout->native});
            }
            std::vector<rachis::PushConstantRange> pushRanges;
            pushRanges.reserve(desc->push_constant_range_count);
            for (std::uint32_t i = 0; i < desc->push_constant_range_count; ++i)
            {
                const auto& range = desc->push_constant_ranges[i];
                if (range.visibility == 0 || (range.visibility & ~RACHIS_SHADER_ALL) != 0)
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid push constant visibility");
                }
                pushRanges.push_back({.visibility = static_cast<rachis::ShaderStage>(range.visibility),
                                      .offset = range.offset,
                                      .size = range.size});
            }
            return createToken(*device, lock, TokenKind::pipelineLayout, output, error, [&] {
                rachis::PipelineLayoutDesc native{};
                native.bindingLayouts = layouts;
                native.pushConstantRanges = pushRanges;
                native.drawIndex = desc->draw_index != 0;
                native.label = optionalString(desc->label);
                return device->native.createPipelineLayout(native);
            });
        });
    }

    rachis_status rachis_pipeline_layout_destroy(rachis_device* device, rachis_handle layout, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            return destroyToken(*device, TokenKind::pipelineLayout, layout, error, [&](std::uint64_t native) {
                return device->native.destroyPipelineLayout(rachis::PipelineLayoutHandle{native});
            });
        });
    }

    rachis_status rachis_compute_pipeline_create(rachis_device* device,
                                                 const rachis_compute_pipeline_desc* desc,
                                                 rachis_handle* output,
                                                 rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output pipeline is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported compute pipeline descriptor");
            }
            std::vector<rachis::SpecializationConstant> specializationConstants;
            if (!convertSpecializationConstants(
                    desc->specialization_constants, desc->specialization_constant_count, specializationConstants))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid pipeline specialization constants");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* layout = findToken(device->tokens, desc->layout, TokenKind::pipelineLayout);
            const auto* shader = findToken(device->tokens, desc->shader, TokenKind::shaderModule);
            if (layout == nullptr || shader == nullptr)
            {
                return invalidHandle(error);
            }
            const auto nativeLayout = rachis::PipelineLayoutHandle{layout->native};
            const auto nativeShader = rachis::ShaderModuleHandle{shader->native};
            return createToken(*device, lock, TokenKind::pipeline, output, error, [&] {
                rachis::ComputePipelineDesc native{};
                native.layout = nativeLayout;
                native.computeShader = nativeShader;
                native.label = optionalString(desc->label);
                native.requiredSubgroupSize = desc->required_subgroup_size;
                native.specializationConstants = specializationConstants;
                return device->native.createComputePipeline(native);
            });
        });
    }

    rachis_status rachis_graphics_pipeline_create(rachis_device* device,
                                                  const rachis_graphics_pipeline_desc* desc,
                                                  rachis_handle* output,
                                                  rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output pipeline is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported graphics pipeline descriptor");
            }
            if (!validArray(desc->color_targets, desc->color_target_count) || desc->color_target_count > 8 ||
                desc->topology > RACHIS_TOPOLOGY_TRIANGLE_STRIP || desc->cull_mode > RACHIS_CULL_BACK ||
                desc->depth_clamp_enabled > 1)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid graphics pipeline descriptor");
            }
            std::vector<rachis::ColorTargetState> colorTargets;
            colorTargets.reserve(desc->color_target_count);
            for (std::uint32_t i = 0; i < desc->color_target_count; ++i)
            {
                const auto& target = desc->color_targets[i];
                const auto format = nativeFormat(target.format);
                if (!format || target.write_mask > RACHIS_COLOR_WRITE_ALL || target.blend_enabled > 1 ||
                    target.color_blend.source_factor > RACHIS_BLEND_ONE_MINUS_SOURCE1_ALPHA ||
                    target.color_blend.destination_factor > RACHIS_BLEND_ONE_MINUS_SOURCE1_ALPHA ||
                    target.color_blend.operation > RACHIS_BLEND_OP_MAXIMUM ||
                    target.alpha_blend.source_factor > RACHIS_BLEND_ONE_MINUS_SOURCE1_ALPHA ||
                    target.alpha_blend.destination_factor > RACHIS_BLEND_ONE_MINUS_SOURCE1_ALPHA ||
                    target.alpha_blend.operation > RACHIS_BLEND_OP_MAXIMUM)
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid graphics color target");
                }
                colorTargets.push_back(
                    {.format = *format,
                     .writeMask = static_cast<rachis::ColorWriteMask>(target.write_mask),
                     .blend = {
                         .enabled = target.blend_enabled != 0,
                         .color = {.sourceFactor = static_cast<rachis::BlendFactor>(target.color_blend.source_factor),
                                   .destinationFactor =
                                       static_cast<rachis::BlendFactor>(target.color_blend.destination_factor),
                                   .operation = static_cast<rachis::BlendOperation>(target.color_blend.operation)},
                         .alpha = {.sourceFactor = static_cast<rachis::BlendFactor>(target.alpha_blend.source_factor),
                                   .destinationFactor =
                                       static_cast<rachis::BlendFactor>(target.alpha_blend.destination_factor),
                                   .operation = static_cast<rachis::BlendOperation>(target.alpha_blend.operation)}}});
            }
            rachis::DepthStencilState depthStencil{};
            if (desc->depth_stencil != nullptr)
            {
                const auto& depth = *desc->depth_stencil;
                const auto format = depth.format == RACHIS_FORMAT_UNKNOWN ? std::optional{rachis::Format::unknown}
                                                                          : nativeFormat(depth.format);
                const auto validStencilFace = [](const rachis_stencil_face_state& face) noexcept {
                    return face.compare <= RACHIS_COMPARE_ALWAYS && face.fail_op <= RACHIS_STENCIL_OP_DECREMENT_WRAP &&
                           face.depth_fail_op <= RACHIS_STENCIL_OP_DECREMENT_WRAP &&
                           face.pass_op <= RACHIS_STENCIL_OP_DECREMENT_WRAP;
                };
                const auto stencilFaceOf = [](const rachis_stencil_face_state& face) noexcept {
                    return rachis::StencilFaceState{
                        .compare = static_cast<rachis::CompareOperation>(face.compare),
                        .failOperation = static_cast<rachis::StencilOperation>(face.fail_op),
                        .depthFailOperation = static_cast<rachis::StencilOperation>(face.depth_fail_op),
                        .passOperation = static_cast<rachis::StencilOperation>(face.pass_op),
                    };
                };
                const bool hasStencilPlane =
                    depth.format == RACHIS_FORMAT_D24_UNORM_S8_UINT || depth.format == RACHIS_FORMAT_D32_FLOAT_S8_UINT;
                if (!format ||
                    (depth.format != RACHIS_FORMAT_UNKNOWN && depth.format != RACHIS_FORMAT_D32_FLOAT &&
                     depth.format != RACHIS_FORMAT_D16_UNORM && !hasStencilPlane) ||
                    (depth.format == RACHIS_FORMAT_UNKNOWN &&
                     (depth.depth_test_enabled != 0 || depth.depth_write_enabled != 0 ||
                      depth.stencil_test_enabled != 0)) ||
                    depth.depth_test_enabled > 1 || depth.depth_write_enabled > 1 ||
                    depth.depth_compare > RACHIS_COMPARE_ALWAYS || depth.stencil_test_enabled > 1 ||
                    (depth.stencil_test_enabled != 0 && !hasStencilPlane) || !validStencilFace(depth.front_face) ||
                    !validStencilFace(depth.back_face) || depth.stencil_read_mask > 0xFFU ||
                    depth.stencil_write_mask > 0xFFU)
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid graphics depth state");
                }
                depthStencil.format = *format;
                depthStencil.depthTestEnabled = depth.depth_test_enabled != 0;
                depthStencil.depthWriteEnabled = depth.depth_write_enabled != 0;
                depthStencil.depthCompare = static_cast<rachis::CompareOperation>(depth.depth_compare);
                depthStencil.stencilTestEnabled = depth.stencil_test_enabled != 0;
                if (depthStencil.stencilTestEnabled)
                {
                    depthStencil.frontFace = stencilFaceOf(depth.front_face);
                    depthStencil.backFace = stencilFaceOf(depth.back_face);
                    depthStencil.stencilReadMask = static_cast<std::uint8_t>(depth.stencil_read_mask);
                    depthStencil.stencilWriteMask = static_cast<std::uint8_t>(depth.stencil_write_mask);
                }
            }
            if (!validArray(desc->vertex_buffers, desc->vertex_buffer_count) ||
                desc->vertex_buffer_count > RACHIS_MAX_VERTEX_BUFFERS ||
                desc->strip_index_format > RACHIS_STRIP_INDEX_UINT8)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid graphics vertex input");
            }
            if (desc->line_rasterization_mode > RACHIS_LINE_RASTERIZATION_SMOOTH || desc->line_stipple_enabled > 1 ||
                desc->line_stipple_pattern > 0xffff || desc->line_stipple_factor > 256 ||
                (desc->line_stipple_enabled && !desc->line_stipple_factor))
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid line rasterization state");
            std::vector<std::vector<rachis::VertexAttribute>> vertexAttributes(desc->vertex_buffer_count);
            std::vector<rachis::VertexBufferLayout> vertexBuffers;
            vertexBuffers.reserve(desc->vertex_buffer_count);
            for (std::uint32_t i = 0; i < desc->vertex_buffer_count; ++i)
            {
                const auto& layout = desc->vertex_buffers[i];
                if (!validArray(layout.attributes, layout.attribute_count) ||
                    layout.attribute_count > RACHIS_MAX_VERTEX_ATTRIBUTES ||
                    layout.step_mode > RACHIS_VERTEX_STEP_INSTANCE)
                {
                    return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid graphics vertex buffer layout");
                }
                auto& attributes = vertexAttributes[i];
                attributes.reserve(layout.attribute_count);
                for (std::uint32_t j = 0; j < layout.attribute_count; ++j)
                {
                    const auto& attribute = layout.attributes[j];
                    if (attribute.format > RACHIS_VERTEX_FORMAT_FLOAT16X4)
                    {
                        return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid graphics vertex attribute format");
                    }
                    attributes.push_back({.format = static_cast<rachis::VertexFormat>(attribute.format),
                                          .offset = attribute.offset,
                                          .shaderLocation = attribute.shader_location});
                }
                vertexBuffers.push_back(
                    {.stride = layout.stride,
                     .stepMode = static_cast<rachis::VertexStepMode>(layout.step_mode),
                     .instanceStepRate = layout.instance_step_rate == 0 ? 1U : layout.instance_step_rate,
                     .attributes = attributes});
            }
            const rachis::StripIndexFormat stripIndexFormat =
                desc->strip_index_format == RACHIS_STRIP_INDEX_NONE
                    ? rachis::StripIndexFormat{}
                    : rachis::StripIndexFormat{static_cast<rachis::IndexFormat>(desc->strip_index_format - 1U)};
            std::vector<rachis::SpecializationConstant> specializationConstants;
            if (!convertSpecializationConstants(
                    desc->specialization_constants, desc->specialization_constant_count, specializationConstants))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid pipeline specialization constants");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* layout = findToken(device->tokens, desc->layout, TokenKind::pipelineLayout);
            const auto* pixel = findToken(device->tokens, desc->pixel_shader, TokenKind::shaderModule);
            const auto findStage = [&](rachis_handle handle, rachis::ShaderModuleHandle& native) {
                if (handle == 0)
                {
                    return true;
                }
                const auto* shader = findToken(device->tokens, handle, TokenKind::shaderModule);
                if (shader == nullptr)
                {
                    return false;
                }
                native = rachis::ShaderModuleHandle{shader->native};
                return true;
            };
            rachis::ShaderModuleHandle nativeVertex;
            rachis::ShaderModuleHandle nativeTask;
            rachis::ShaderModuleHandle nativeMesh;
            if (layout == nullptr || pixel == nullptr || (desc->vertex_shader == 0 && desc->mesh_shader == 0) ||
                !findStage(desc->vertex_shader, nativeVertex) || !findStage(desc->task_shader, nativeTask) ||
                !findStage(desc->mesh_shader, nativeMesh))
            {
                return invalidHandle(error);
            }
            const auto nativeLayout = rachis::PipelineLayoutHandle{layout->native};
            const auto nativePixel = rachis::ShaderModuleHandle{pixel->native};
            return createToken(*device, lock, TokenKind::pipeline, output, error, [&] {
                return device->native.createGraphicsPipeline({
                    .layout = nativeLayout,
                    .vertexShader = nativeVertex,
                    .pixelShader = nativePixel,
                    .taskShader = nativeTask,
                    .meshShader = nativeMesh,
                    .vertexBuffers = vertexBuffers,
                    .topology = static_cast<rachis::PrimitiveTopology>(desc->topology),
                    .stripIndexFormat = stripIndexFormat,
                    .cullMode = static_cast<rachis::CullMode>(desc->cull_mode),
                    .depthClipEnabled = desc->depth_clamp_enabled == 0,
                    .colorTargets = colorTargets,
                    .depthStencil = depthStencil,
                    .sampleCount = desc->sample_count == 0 ? 1U : desc->sample_count,
                    .label = optionalString(desc->label),
                    .specializationConstants = specializationConstants,
                    .lineRasterization = {static_cast<rachis::LineRasterizationMode>(desc->line_rasterization_mode),
                                          desc->line_stipple_enabled != 0,
                                          desc->line_stipple_enabled ? desc->line_stipple_factor : 1U,
                                          static_cast<std::uint16_t>(desc->line_stipple_pattern)},
                });
            });
        });
    }

    rachis_status rachis_pipeline_destroy(rachis_device* device, rachis_handle pipeline, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            return destroyToken(*device, TokenKind::pipeline, pipeline, error, [&](std::uint64_t native) {
                return device->native.destroyPipeline(rachis::PipelineHandle{native});
            });
        });
    }

    rachis_status rachis_command_bind_compute_pipeline(rachis_device* device,
                                                       rachis_handle command,
                                                       rachis_handle pipeline,
                                                       rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto* token = findToken(device->tokens, pipeline, TokenKind::pipeline);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            return result(error,
                          device->native.bindComputePipeline(*commandBuffer, rachis::PipelineHandle{token->native}));
        });
    }

    rachis_status rachis_command_bind_graphics_pipeline(rachis_device* device,
                                                        rachis_handle command,
                                                        rachis_handle pipeline,
                                                        rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto* token = findToken(device->tokens, pipeline, TokenKind::pipeline);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            return result(error,
                          device->native.bindGraphicsPipeline(*commandBuffer, rachis::PipelineHandle{token->native}));
        });
    }

    rachis_status rachis_command_bind_graphics_set(
        rachis_device* device, rachis_handle command, std::uint32_t setIndex, rachis_handle set, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto* token = findToken(device->tokens, set, TokenKind::bindingSet);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            return result(error,
                          device->native.bindGraphicsBindingSet(
                              *commandBuffer, setIndex, rachis::BindingSetHandle{token->native}));
        });
    }

    rachis_status rachis_command_set_graphics_push_constants(rachis_device* device,
                                                             rachis_handle command,
                                                             std::uint32_t visibility,
                                                             std::uint32_t offset,
                                                             const void* data,
                                                             std::uint32_t size,
                                                             rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || (size != 0 && !validHostByteSpan(data, size)) || visibility == 0 ||
                (visibility & ~RACHIS_SHADER_ALL) != 0)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid push constant arguments");
            }
            if ((visibility & RACHIS_SHADER_COMPUTE) != 0)
            {
                return fail(error,
                            RACHIS_STATUS_INVALID_ARGUMENT,
                            "graphics push constants cannot target the compute stage; use "
                            "rachis_command_set_compute_push_constants");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto bytes = size == 0 ? std::span<const std::byte>{}
                                         : std::span<const std::byte>{static_cast<const std::byte*>(data), size};
            return result(error,
                          device->native.setGraphicsPushConstants(
                              *commandBuffer, static_cast<rachis::ShaderStage>(visibility), offset, bytes));
        });
    }

    rachis_status rachis_command_set_viewport(rachis_device* device,
                                              rachis_handle command,
                                              const rachis_viewport* viewport,
                                              rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || viewport == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or viewport is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            return result(error,
                          device->native.setViewport(*commandBuffer,
                                                     {.x = viewport->x,
                                                      .y = viewport->y,
                                                      .width = viewport->width,
                                                      .height = viewport->height,
                                                      .minDepth = viewport->min_depth,
                                                      .maxDepth = viewport->max_depth}));
        });
    }

    rachis_status rachis_command_set_scissor(rachis_device* device,
                                             rachis_handle command,
                                             const rachis_scissor* scissor,
                                             rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || scissor == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or scissor is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            return result(error,
                          device->native.setScissor(
                              *commandBuffer,
                              {.x = scissor->x, .y = scissor->y, .width = scissor->width, .height = scissor->height}));
        });
    }

    rachis_status rachis_command_set_blend_constants(rachis_device* device,
                                                     rachis_handle command,
                                                     float red,
                                                     float green,
                                                     float blue,
                                                     float alpha,
                                                     rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!device)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& cb) {
                return result(error, device->native.setBlendConstants(cb, {red, green, blue, alpha}));
            });
        });
    }

    rachis_status rachis_command_resolve_texture(rachis_device* device,
                                                 rachis_handle command,
                                                 const rachis_texture_resolve_desc* desc,
                                                 rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!device || !desc)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or resolve descriptor is null");
            if (!validDesc(desc))
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid resolve descriptor layout");
            if (!validAspect(desc->source_subresource.aspect) || !validAspect(desc->destination_subresource.aspect))
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid texture aspect");
            rachis::ResolveMode mode;
            switch (desc->mode_bit)
            {
            case RACHIS_RESOLVE_MODE_AVERAGE_BIT:
                mode = rachis::ResolveMode::average;
                break;
            case RACHIS_RESOLVE_MODE_MINIMUM_BIT:
                mode = rachis::ResolveMode::minimum;
                break;
            case RACHIS_RESOLVE_MODE_MAXIMUM_BIT:
                mode = rachis::ResolveMode::maximum;
                break;
            default:
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid resolve mode");
            }
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& cb) {
                const auto* source = findTexture(device->tokens, desc->source);
                const auto* destination = findTexture(device->tokens, desc->destination);
                if (!source || !destination)
                    return invalidHandle(error);
                const auto subresource = [](const rachis_texture_subresource& sub) {
                    return rachis::TextureSubresource{
                        sub.mip_level, sub.array_layer, static_cast<rachis::TextureAspect>(sub.aspect)};
                };
                return result(
                    error,
                    device->native.resolveTexture(cb,
                                                  {.source = {source->native},
                                                   .sourceSubresource = subresource(desc->source_subresource),
                                                   .destination = {destination->native},
                                                   .destinationSubresource = subresource(desc->destination_subresource),
                                                   .mode = mode}));
            });
        });
    }

    rachis_status rachis_command_generate_mipmaps(rachis_device* device,
                                                  rachis_handle command,
                                                  const rachis_texture_mipmap_desc* desc,
                                                  rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (!device || !desc)
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or mipmap descriptor is null");
            if (!validDesc(desc))
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid mipmap descriptor layout");
            if (!validLayout(desc->base_layout) || !validLayout(desc->final_layout))
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid mipmap texture layout");
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& cb) {
                const auto* texture = findTexture(device->tokens, desc->texture);
                if (!texture)
                    return invalidHandle(error);
                return result(error,
                              device->native.generateMipmaps(
                                  cb,
                                  {.texture = {texture->native},
                                   .subresources = {.firstMipLevel = desc->first_mip_level,
                                                    .mipLevelCount = desc->mip_level_count,
                                                    .firstArrayLayer = desc->first_array_layer,
                                                    .arrayLayerCount = desc->array_layer_count},
                                   .baseLayout = static_cast<rachis::TextureLayout>(desc->base_layout),
                                   .finalLayout = static_cast<rachis::TextureLayout>(desc->final_layout)}));
            });
        });
    }

    rachis_status rachis_command_set_stencil_reference(
        rachis_device* device, rachis_handle command, std::uint32_t face, std::uint32_t reference, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            if (face > RACHIS_STENCIL_FACE_FRONT_AND_BACK || reference > 0xFFU)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid stencil reference arguments");
            }
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& commandBuffer) {
                return result(error,
                              device->native.setStencilReference(
                                  commandBuffer, static_cast<rachis::StencilFace>(face), reference));
            });
        });
    }

    rachis_status rachis_command_draw(rachis_device* device,
                                      rachis_handle command,
                                      std::uint32_t vertexCount,
                                      std::uint32_t instanceCount,
                                      std::uint32_t firstVertex,
                                      std::uint32_t firstInstance,
                                      rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            return result(error,
                          device->native.draw(*commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance));
        });
    }

    rachis_status rachis_command_bind_vertex_buffers(rachis_device* device,
                                                     rachis_handle command,
                                                     std::uint32_t firstSlot,
                                                     const rachis_vertex_buffer_binding* bindings,
                                                     std::uint32_t bindingCount,
                                                     rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || bindings == nullptr || bindingCount == 0 ||
                firstSlot >= RACHIS_MAX_VERTEX_BUFFERS || bindingCount > RACHIS_MAX_VERTEX_BUFFERS - firstSlot)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid vertex buffer bindings");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            std::array<rachis::VertexBufferBinding, RACHIS_MAX_VERTEX_BUFFERS> nativeBindings{};
            for (std::uint32_t i = 0; i < bindingCount; ++i)
            {
                const auto* token = findToken(device->tokens, bindings[i].buffer, TokenKind::buffer);
                if (token == nullptr)
                {
                    return invalidHandle(error);
                }
                nativeBindings[i] = {.buffer = rachis::BufferHandle{token->native}, .offset = bindings[i].offset};
            }
            return result(error,
                          device->native.bindVertexBuffers(
                              *commandBuffer, firstSlot, std::span{nativeBindings.data(), bindingCount}));
        });
    }

    rachis_status rachis_command_bind_index_buffer(rachis_device* device,
                                                   rachis_handle command,
                                                   rachis_handle buffer,
                                                   std::uint32_t indexFormat,
                                                   std::uint64_t offset,
                                                   rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || indexFormat > RACHIS_INDEX_FORMAT_UINT8)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null or the index format is invalid");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto* token = findBuffer(device->tokens, buffer);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            return result(error,
                          device->native.bindIndexBuffer(*commandBuffer,
                                                         rachis::BufferHandle{token->native},
                                                         static_cast<rachis::IndexFormat>(indexFormat),
                                                         offset));
        });
    }

    rachis_status rachis_command_draw_indexed(rachis_device* device,
                                              rachis_handle command,
                                              std::uint32_t indexCount,
                                              std::uint32_t instanceCount,
                                              std::uint32_t firstIndex,
                                              std::int32_t baseVertex,
                                              std::uint32_t firstInstance,
                                              rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            return result(error,
                          device->native.drawIndexed(
                              *commandBuffer, indexCount, instanceCount, firstIndex, baseVertex, firstInstance));
        });
    }

    rachis_status rachis_command_draw_indirect(rachis_device* device,
                                               rachis_handle command,
                                               const rachis_indirect_draw_desc* desc,
                                               rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status { return drawIndirect(device, command, desc, error, false); });
    }

    rachis_status rachis_command_draw_indexed_indirect(rachis_device* device,
                                                       rachis_handle command,
                                                       const rachis_indirect_draw_desc* desc,
                                                       rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status { return drawIndirect(device, command, desc, error, true); });
    }

    rachis_status rachis_command_dispatch_mesh(rachis_device* device,
                                               rachis_handle command,
                                               std::uint32_t x,
                                               std::uint32_t y,
                                               std::uint32_t z,
                                               rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& commandBuffer) {
                return result(error, device->native.dispatchMesh(commandBuffer, x, y, z));
            });
        });
    }

    rachis_status rachis_command_dispatch_mesh_indirect(rachis_device* device,
                                                        rachis_handle command,
                                                        const rachis_indirect_mesh_dispatch_desc* desc,
                                                        rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (const auto rejected = rejectIndirectDesc(device, desc, error))
            {
                return *rejected;
            }
            if (desc->draw_index_prefix > 1)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid indirect mesh dispatch descriptor");
            }
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& commandBuffer) {
                const auto buffers = findIndirectBuffers(*device, desc->argument_buffer, desc->count_buffer);
                if (!buffers)
                {
                    return invalidHandle(error);
                }
                return result(error,
                              device->native.dispatchMeshIndirect(commandBuffer,
                                                                  {
                                                                      .argumentBuffer = buffers->arguments,
                                                                      .argumentOffset = desc->argument_offset,
                                                                      .maxDispatchCount = desc->max_dispatch_count,
                                                                      .stride = desc->stride,
                                                                      .countBuffer = buffers->count,
                                                                      .countOffset = desc->count_offset,
                                                                      .drawIndexPrefix = desc->draw_index_prefix != 0,
                                                                  }));
            });
        });
    }

    rachis_status rachis_command_bind_compute_set(
        rachis_device* device, rachis_handle command, std::uint32_t setIndex, rachis_handle set, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto* token = findToken(device->tokens, set, TokenKind::bindingSet);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            return result(error,
                          device->native.bindComputeBindingSet(
                              *commandBuffer, setIndex, rachis::BindingSetHandle{token->native}));
        });
    }

    rachis_status rachis_command_set_compute_push_constants(rachis_device* device,
                                                            rachis_handle command,
                                                            std::uint32_t offset,
                                                            const void* data,
                                                            std::uint32_t size,
                                                            rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || (size != 0 && !validHostByteSpan(data, size)))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid push constant arguments");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto bytes = size == 0 ? std::span<const std::byte>{}
                                         : std::span<const std::byte>{static_cast<const std::byte*>(data), size};
            return result(error, device->native.setComputePushConstants(*commandBuffer, offset, bytes));
        });
    }

    rachis_status rachis_command_dispatch(rachis_device* device,
                                          rachis_handle command,
                                          std::uint32_t x,
                                          std::uint32_t y,
                                          std::uint32_t z,
                                          rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            return result(error, device->native.dispatch(*commandBuffer, x, y, z));
        });
    }

    rachis_status rachis_command_dispatch_indirect(rachis_device* device,
                                                   rachis_handle command,
                                                   const rachis_indirect_dispatch_desc* desc,
                                                   rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (const auto rejected = rejectIndirectDesc(device, desc, error))
            {
                return *rejected;
            }
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& commandBuffer) {
                const auto buffers = findIndirectBuffers(*device, desc->argument_buffer, desc->count_buffer);
                if (!buffers)
                {
                    return invalidHandle(error);
                }
                return result(error,
                              device->native.dispatchIndirect(commandBuffer,
                                                              rachis::IndirectDispatchDesc{
                                                                  .argumentBuffer = buffers->arguments,
                                                                  .argumentOffset = desc->argument_offset,
                                                                  .maxDispatchCount = desc->max_dispatch_count,
                                                                  .stride = desc->stride,
                                                                  .countBuffer = buffers->count,
                                                                  .countOffset = desc->count_offset,
                                                              }));
            });
        });
    }

    rachis_status rachis_command_begin_conditional_execution(rachis_device* device,
                                                             rachis_handle command,
                                                             const rachis_conditional_execution_desc* desc,
                                                             rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported conditional execution descriptor layout");
            }
            if (desc->operation > RACHIS_PREDICATE_NOT_EQUAL_ZERO || desc->reserved0 != 0)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid conditional execution descriptor");
            }
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& commandBuffer) {
                const auto* token = findBuffer(device->tokens, desc->buffer);
                if (token == nullptr)
                {
                    return invalidHandle(error);
                }
                return result(error,
                              device->native.beginConditionalExecution(
                                  commandBuffer,
                                  rachis::ConditionalExecutionDesc{
                                      .buffer = rachis::BufferHandle{token->native},
                                      .offset = desc->offset,
                                      .operation = static_cast<rachis::PredicateOperation>(desc->operation),
                                  }));
            });
        });
    }

    rachis_status rachis_command_end_conditional_execution(rachis_device* device,
                                                           rachis_handle command,
                                                           rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            return recordCommand(*device, command, error, [&](rachis::CommandBuffer& commandBuffer) {
                return result(error, device->native.endConditionalExecution(commandBuffer));
            });
        });
    }

    rachis_status rachis_timestamp_pool_create(rachis_device* device,
                                               const rachis_timestamp_pool_desc* desc,
                                               rachis_handle* output,
                                               rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output query pool is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported query pool descriptor");
            }
            if (desc->queue_type > RACHIS_QUEUE_COPY)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid query queue type");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            return createToken(*device, lock, TokenKind::timestampPool, output, error, [&] {
                return device->native.createTimestampQueryPool(
                    {.queueType = static_cast<rachis::QueueType>(desc->queue_type),
                     .queryCount = desc->query_count,
                     .label = optionalString(desc->label)});
            });
        });
    }

    rachis_status rachis_query_pool_destroy(rachis_device* device, rachis_handle pool, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            return destroyToken(*device, TokenKind::timestampPool, pool, error, [&](std::uint64_t native) {
                return device->native.destroyQueryPool(rachis::QueryPoolHandle{native});
            });
        });
    }

    rachis_status rachis_command_reset_queries(rachis_device* device,
                                               rachis_handle command,
                                               rachis_handle pool,
                                               std::uint32_t firstQuery,
                                               std::uint32_t queryCount,
                                               rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto* token = findToken(device->tokens, pool, TokenKind::timestampPool);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            return result(error,
                          device->native.resetQueryPool(
                              *commandBuffer, rachis::QueryPoolHandle{token->native}, firstQuery, queryCount));
        });
    }

    rachis_status rachis_command_write_timestamp(
        rachis_device* device, rachis_handle command, rachis_handle pool, std::uint32_t queryIndex, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto* token = findToken(device->tokens, pool, TokenKind::timestampPool);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            return result(
                error,
                device->native.writeTimestamp(*commandBuffer, rachis::QueryPoolHandle{token->native}, queryIndex));
        });
    }

    rachis_status rachis_command_resolve_timestamps(rachis_device* device,
                                                    rachis_handle command,
                                                    rachis_handle pool,
                                                    std::uint32_t firstQuery,
                                                    std::uint32_t queryCount,
                                                    rachis_handle destination,
                                                    std::uint64_t destinationOffset,
                                                    rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            CommandUseGuard commandUse;
            rachis::CommandBuffer* commandBuffer = nullptr;
            if (const auto status = acquireCommandForRecording(*device, command, commandUse, commandBuffer, error);
                status != RACHIS_STATUS_OK)
            {
                return status;
            }
            const auto* query = findToken(device->tokens, pool, TokenKind::timestampPool);
            const auto* buffer = findBuffer(device->tokens, destination);
            if (query == nullptr || buffer == nullptr)
            {
                return invalidHandle(error);
            }
            return result(error,
                          device->native.resolveTimestamps(*commandBuffer,
                                                           {.queryPool = rachis::QueryPoolHandle{query->native},
                                                            .firstQuery = firstQuery,
                                                            .queryCount = queryCount,
                                                            .destination = rachis::BufferHandle{buffer->native},
                                                            .destinationOffset = destinationOffset}));
        });
    }

    rachis_status rachis_surface_create(rachis_device* device,
                                        const rachis_surface_desc* desc,
                                        rachis_handle* output,
                                        rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output surface is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported surface descriptor layout");
            }
            if (desc->kind > RACHIS_SURFACE_WIN32_COMPOSITION)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid surface kind");
            }
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            return createToken(*device, lock, TokenKind::surface, output, error, [&] {
                return device->native.createSurface(rachis::SurfaceDesc{
                    .kind = static_cast<rachis::SurfaceKind>(desc->kind),
                    .windowHandle = desc->window_handle,
                    .displayHandle = desc->display_handle,
                    .label = optionalString(desc->label),
                });
            });
        });
    }

    rachis_status rachis_surface_query_capabilities(rachis_device* device,
                                                    rachis_handle surface,
                                                    rachis_surface_capabilities* output,
                                                    rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output capabilities are null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid surface capability output layout");
            }
            std::shared_lock const lock(device->mutex);
            const auto* token = findToken(device->tokens, surface, TokenKind::surface);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            const auto capabilities = device->native.querySurfaceCapabilities(rachis::SurfaceHandle{token->native});
            if (!capabilities)
            {
                return result(error, capabilities.error());
            }
            output->min_image_count = capabilities->minImageCount;
            output->max_image_count = capabilities->maxImageCount;
            output->min_width = capabilities->minWidth;
            output->min_height = capabilities->minHeight;
            output->max_width = capabilities->maxWidth;
            output->max_height = capabilities->maxHeight;
            output->preferred_width = capabilities->preferredWidth;
            output->preferred_height = capabilities->preferredHeight;
            output->usages = static_cast<std::uint32_t>(capabilities->usages) & knownTextureUsage;
            output->present_modes = 0;
            if (rachis::supportsPresentMode(capabilities->presentModes, rachis::PresentMode::fifo))
            {
                output->present_modes |= RACHIS_PRESENT_MODE_FIFO_BIT;
            }
            if (rachis::supportsPresentMode(capabilities->presentModes, rachis::PresentMode::immediate))
            {
                output->present_modes |= RACHIS_PRESENT_MODE_IMMEDIATE_BIT;
            }
            output->format_count = 0;
            std::memset(output->formats, 0, sizeof(output->formats));
            for (const auto& format : capabilities->formats)
            {
                const auto value = formatOf(format.format);
                if (value == RACHIS_FORMAT_UNKNOWN)
                {
                    continue;
                }
                if (output->format_count == RACHIS_MAX_SURFACE_FORMATS)
                {
                    break;
                }
                output->formats[output->format_count++] =
                    rachis_surface_format{value, static_cast<std::uint32_t>(format.colorSpace)};
            }
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_surface_destroy(rachis_device* device, rachis_handle surface, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            std::scoped_lock const lock(device->mutex);
            const auto* token = findToken(device->tokens, surface, TokenKind::surface);
            if (token == nullptr)
            {
                return invalidHandle(error);
            }
            const auto destroyed = device->native.destroySurface(rachis::SurfaceHandle{token->native});
            if (!destroyed)
            {
                return result(error, destroyed.error());
            }
            device->tokens.erase(surface);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_swapchain_create(rachis_device* device,
                                          const rachis_swapchain_desc* desc,
                                          rachis_handle* output,
                                          rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output swapchain is null");
            }
            *output = 0;
            if (desc == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "descriptor is null");
            }
            if (!validDesc(desc))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "unsupported swapchain descriptor layout");
            }
            const auto format = nativeFormat(desc->format);
            if (!format || desc->present_mode > RACHIS_PRESENT_IMMEDIATE ||
                desc->color_space > RACHIS_COLOR_SPACE_HDR10_ST2084 || (desc->usage & ~knownTextureUsage) != 0)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid swapchain enum value");
            }
            const auto viewFormats = nativeViewFormats(desc->view_formats, desc->view_format_count, desc->reserved0);
            if (!viewFormats)
            {
                return fail(error,
                            RACHIS_STATUS_INVALID_ARGUMENT,
                            "swapchain view_formats must be valid formats, with view_format_count 0 or a non-null "
                            "view_formats pointer, and reserved0 must be 0");
            }
            std::scoped_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto* surface = findToken(device->tokens, desc->surface, TokenKind::surface);
            if (surface == nullptr)
            {
                return invalidHandle(error);
            }
            const auto nativeSurface = rachis::SurfaceHandle{surface->native};
            const auto id = device->swapchains.emplace(
                activeTokenSource(),
                SwapchainEntry{.native = {}, .gate = {}, .borrowed = {}, .viewFormatView = !viewFormats->empty()});
            if (id == 0)
            {
                return fail(error, RACHIS_STATUS_RESOURCE_EXHAUSTED, "C handle space exhausted");
            }
            try
            {
                device->swapchains.find(id)->gate = std::make_shared<rachis::detail::TimedMutex>();
                auto created = device->native.createSwapchain(rachis::SwapchainDesc{
                    .surface = nativeSurface,
                    .width = desc->width,
                    .height = desc->height,
                    .imageCount = desc->image_count,
                    .format = *format,
                    .colorSpace = static_cast<rachis::SurfaceColorSpace>(desc->color_space),
                    .usage = desc->usage == 0 ? rachis::TextureUsage::renderTarget
                                              : static_cast<rachis::TextureUsage>(desc->usage),
                    .presentMode = static_cast<rachis::PresentMode>(desc->present_mode),
                    .viewFormats = *viewFormats,
                    .label = optionalString(desc->label),
                });
                if (!created)
                {
                    device->swapchains.erase(id);
                    return result(error, created.error());
                }
                device->swapchains.find(id)->native = *created;
                *output = id;
                return RACHIS_STATUS_OK;
            }
            catch (...)
            {
                device->swapchains.erase(id);
                throw;
            }
        });
    }

    rachis_status rachis_swapchain_destroy(rachis_device* device, rachis_handle swapchain, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            const auto gate = lockSwapchainGate(*device, swapchain);
            std::scoped_lock const lock(device->mutex);
            auto* const entry = findMutableSwapchain(*device, swapchain);
            if (entry == nullptr)
            {
                return invalidHandle(error);
            }
            const auto destroyed = device->native.destroySwapchain(entry->native);
            if (!destroyed)
            {
                return result(error, destroyed.error());
            }
            entry->borrowed.erase(device->tokens);
            device->swapchains.erase(swapchain);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_swapchain_resize(
        rachis_device* device, rachis_handle swapchain, std::uint32_t width, std::uint32_t height, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            const auto gate = lockSwapchainGate(*device, swapchain);
            std::unique_lock lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            auto* const entry = findMutableSwapchain(*device, swapchain);
            if (entry == nullptr)
            {
                return invalidHandle(error);
            }
            const auto native = entry->native;
            const auto borrowed = entry->borrowed.suspend(device->tokens);
            const auto reconcile = [&] {
                auto& handles = findMutableSwapchain(*device, swapchain)->borrowed;
                if (device->native.hasAcquiredSwapchainImage(native))
                {
                    handles.restoreSuspended(device->tokens, borrowed);
                }
                else
                {
                    handles.eraseSuspended(device->tokens, borrowed);
                }
            };
            try
            {
                const auto resized =
                    callUnlocked(lock, [&] { return device->native.resizeSwapchain(native, width, height); });
                if (!resized)
                {
                    reconcile();
                    return result(error, resized.error());
                }
            }
            catch (...)
            {
                reconcile();
                throw;
            }
            findMutableSwapchain(*device, swapchain)->borrowed.eraseSuspended(device->tokens, borrowed);
            return RACHIS_STATUS_OK;
        });
    }
}

namespace
{
    [[nodiscard]] rachis_status acquireSwapchainImage(rachis_device* device,
                                                      rachis_handle swapchain,
                                                      std::optional<std::chrono::nanoseconds> timeout,
                                                      rachis_swapchain_image* output,
                                                      rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output image is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid swapchain image output layout");
            }
            output->texture = 0;
            output->render_target_view = 0;
            output->view_format_render_target_view = 0;
            const rachis::detail::AcquireDeadline deadline(timeout, std::chrono::nanoseconds::zero());
            const auto gate = lockSwapchainGate(*device, swapchain, deadline);
            if (!gate)
            {
                return result(error, deadline.lockTimeout());
            }
            auto lock = deadline.lock(device->mutex);
            if (!lock.owns_lock())
            {
                return result(error, deadline.lockTimeout());
            }
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            auto* swapchainEntry = findMutableSwapchain(*device, swapchain);
            if (swapchainEntry == nullptr)
            {
                return invalidHandle(error);
            }
            const auto texture = reserveToken(device->tokens, TokenKind::borrowedTexture, swapchain);
            if (texture == 0)
            {
                return fail(error, RACHIS_STATUS_RESOURCE_EXHAUSTED, "C handle space exhausted");
            }
            rachis_handle view = 0;
            rachis_handle formatView = 0;
            const auto eraseReserved = [&]() noexcept {
                for (const auto handle : {texture, view, formatView})
                {
                    if (handle != 0)
                    {
                        device->tokens.erase(handle);
                    }
                }
            };
            try
            {
                view = reserveToken(device->tokens, TokenKind::borrowedView, swapchain);
                if (view != 0 && swapchainEntry->viewFormatView)
                {
                    formatView = reserveToken(device->tokens, TokenKind::borrowedView, swapchain);
                }
            }
            catch (...)
            {
                eraseReserved();
                throw;
            }
            if (view == 0 || (swapchainEntry->viewFormatView && formatView == 0))
            {
                eraseReserved();
                return fail(error, RACHIS_STATUS_RESOURCE_EXHAUSTED, "C handle space exhausted");
            }
            std::optional<rachis::Result<rachis::AcquiredSwapchainImage>> acquired;
            try
            {
                const auto native = swapchainEntry->native;
                acquired.emplace(callUnlocked(lock, [&] {
                    return timeout.has_value() ? device->native.acquireNextImage(native, deadline.remaining())
                                               : device->native.acquireNextImage(native);
                }));
                swapchainEntry = findMutableSwapchain(*device, swapchain);
            }
            catch (...)
            {
                eraseReserved();
                throw;
            }
            if (!*acquired)
            {
                eraseReserved();
                return result(error, acquired->error());
            }
            swapchainEntry->borrowed.erase(device->tokens);
            device->tokens.find(texture)->native = (*acquired)->texture.identity;
            device->tokens.find(view)->native = (*acquired)->renderTargetView.identity;
            if (formatView != 0)
            {
                device->tokens.find(formatView)->native = (*acquired)->viewFormatRenderTargetView.identity;
            }
            swapchainEntry->borrowed.publish(texture, view, formatView);
            output->texture = texture;
            output->render_target_view = view;
            output->view_format_render_target_view = formatView;
            output->image_index = (*acquired)->imageIndex;
            output->width = (*acquired)->width;
            output->height = (*acquired)->height;
            output->format = formatOf((*acquired)->format);
            output->color_space = static_cast<std::uint32_t>((*acquired)->colorSpace);
            output->initial_layout = static_cast<std::uint32_t>((*acquired)->initialLayout);
            output->initial_stages = static_cast<std::uint32_t>((*acquired)->initialStages);
            output->initial_access = static_cast<std::uint32_t>((*acquired)->initialAccess);
            output->required_final_layout = static_cast<std::uint32_t>((*acquired)->requiredFinalLayout);
            output->required_final_stages = static_cast<std::uint32_t>((*acquired)->requiredFinalStages);
            output->required_final_access = static_cast<std::uint32_t>((*acquired)->requiredFinalAccess);
            output->contents_defined = (*acquired)->contentsDefined ? 1U : 0U;
            output->generation = (*acquired)->generation;
            return RACHIS_STATUS_OK;
        });
    }
} // namespace

extern "C"
{
    rachis_status rachis_swapchain_acquire(rachis_device* device,
                                           rachis_handle swapchain,
                                           rachis_swapchain_image* output,
                                           rachis_error* error)
    {
        return acquireSwapchainImage(device, swapchain, std::nullopt, output, error);
    }

    rachis_status rachis_swapchain_acquire_for(rachis_device* device,
                                               rachis_handle swapchain,
                                               std::uint64_t timeoutNs,
                                               rachis_swapchain_image* output,
                                               rachis_error* error)
    {
        constexpr auto longest = static_cast<std::uint64_t>(std::chrono::nanoseconds::max().count());
        return acquireSwapchainImage(
            device,
            swapchain,
            std::chrono::nanoseconds{static_cast<std::chrono::nanoseconds::rep>(std::min(timeoutNs, longest))},
            output,
            error);
    }

    rachis_status rachis_swapchain_query_presentation_progress(rachis_device* device,
                                                               rachis_handle swapchain,
                                                               rachis_swapchain_presentation_progress* output,
                                                               rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or presentation progress is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "presentation progress size mismatch");
            }
            *output = {.struct_size = sizeof(*output),
                       .supported = 0,
                       .generation = 0,
                       .submitted_sequence = 0,
                       .displayed_sequence = 0};
            const auto gate = lockSwapchainGate(*device, swapchain);
            rachis::SwapchainHandle native;
            {
                std::shared_lock const lock(device->mutex);
                if (const auto lost = rejectLostDevice(*device, error))
                {
                    return *lost;
                }
                const auto* const entry = findSwapchain(*device, swapchain);
                if (entry == nullptr)
                {
                    return invalidHandle(error);
                }
                native = entry->native;
            }
            const auto timing = device->native.querySwapchainFrameTiming(native);
            if (!timing)
            {
                return result(error, timing.error());
            }
            output->supported = timing->presentationSupported ? 1U : 0U;
            output->generation = timing->presentationGeneration;
            output->submitted_sequence = timing->submittedPresentationSequence;
            output->displayed_sequence = timing->displayedPresentationSequence;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_swapchain_cancel(rachis_device* device, rachis_handle swapchain, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device is null");
            }
            const auto gate = lockSwapchainGate(*device, swapchain);
            std::scoped_lock const lock(device->mutex);
            auto* const entry = findMutableSwapchain(*device, swapchain);
            if (entry == nullptr)
            {
                return invalidHandle(error);
            }
            const auto canceled = device->native.cancelSwapchainImage(entry->native);
            if (!canceled)
            {
                return result(error, canceled.error());
            }
            entry->borrowed.erase(device->tokens);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_swapchain_present(rachis_device* device,
                                           rachis_handle swapchain,
                                           rachis_handle renderComplete,
                                           std::uint32_t* presentStatus,
                                           rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || presentStatus == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or present status is null");
            }
            const auto gate = lockSwapchainGate(*device, swapchain);
            rachis::SwapchainHandle native;
            rachis::TimelinePoint point;
            std::array<rachis::cabi::detail::CAbiSuspendedHandle, rachis::cabi::detail::borrowedImageHandleCount>
                borrowed{};
            {
                std::scoped_lock const lock(device->mutex);
                if (const auto lost = rejectLostDevice(*device, error))
                {
                    return *lost;
                }
                auto* const swapchainEntry = findMutableSwapchain(*device, swapchain);
                const auto* const timelineEntry = device->timelines.find(renderComplete);
                if (swapchainEntry == nullptr || timelineEntry == nullptr)
                {
                    return invalidHandle(error);
                }
                native = swapchainEntry->native;
                point = *timelineEntry;
                borrowed = swapchainEntry->borrowed.suspend(device->tokens);
            }
            const auto retireBorrowed = [&]() noexcept {
                if (auto* const swapchainEntry = findMutableSwapchain(*device, swapchain); swapchainEntry != nullptr)
                {
                    swapchainEntry->borrowed.eraseSuspended(device->tokens, borrowed);
                    return;
                }
                for (const auto& entry : borrowed)
                {
                    if (entry.handle != 0)
                    {
                        device->tokens.erase(entry.handle);
                    }
                }
            };
            const auto reconcileBorrowed = [&]() noexcept {
                if (device->native.hasAcquiredSwapchainImage(native))
                {
                    rachis::cabi::detail::CAbiBorrowedImageHandles::restoreSuspended(device->tokens, borrowed);
                    return;
                }
                retireBorrowed();
            };
            std::optional<rachis::Result<rachis::PresentStatus>> presented;
            try
            {
#ifdef RACHIS_TESTING
                invokeSwapchainPresentHook(swapchain);
#endif
                presented.emplace(device->native.present(native, point));
            }
            catch (...)
            {
                std::scoped_lock const lock(device->mutex);
                reconcileBorrowed();
                throw;
            }
            std::scoped_lock const lock(device->mutex);
            if (!*presented)
            {
                reconcileBorrowed();
                return result(error, presented->error());
            }
            *presentStatus = presentStatusOf(**presented);
            retireBorrowed();
            return RACHIS_STATUS_OK;
        });
    }
}

namespace
{
    [[nodiscard]] std::uint32_t timelineStatusOf(rachis::TimelinePointStatus status) noexcept
    {
        return status == rachis::TimelinePointStatus::complete ? RACHIS_TIMELINE_STATUS_COMPLETE
                                                               : RACHIS_TIMELINE_STATUS_PENDING;
    }

    [[nodiscard]] std::chrono::nanoseconds timelineTimeout(std::uint64_t timeoutNs) noexcept
    {
        constexpr auto longest = static_cast<std::uint64_t>(std::chrono::nanoseconds::max().count());
        return std::chrono::nanoseconds{static_cast<std::chrono::nanoseconds::rep>(std::min(timeoutNs, longest))};
    }

    [[nodiscard]] std::optional<rachis::TimelinePoint> findTimelinePoint(rachis_device& device, rachis_handle timeline)
    {
        std::shared_lock const lock(device.mutex);
        const auto* const entry = device.timelines.find(timeline);
        if (entry == nullptr)
        {
            return std::nullopt;
        }
        return *entry;
    }

    [[nodiscard]] std::uint32_t cpuClockOf(rachis::CpuClock clock) noexcept
    {
        switch (clock)
        {
        case rachis::CpuClock::queryPerformanceCounter:
            return RACHIS_CPU_CLOCK_QUERY_PERFORMANCE_COUNTER;
        case rachis::CpuClock::monotonic:
            return RACHIS_CPU_CLOCK_MONOTONIC;
        case rachis::CpuClock::machAbsoluteTime:
            return RACHIS_CPU_CLOCK_MACH_ABSOLUTE_TIME;
        case rachis::CpuClock::none:
        case rachis::CpuClock::monotonicRaw:
            return RACHIS_CPU_CLOCK_NONE;
        }
        return RACHIS_CPU_CLOCK_NONE;
    }
} // namespace

extern "C"
{
    rachis_status rachis_timeline_query(rachis_device* device,
                                        rachis_handle timeline,
                                        std::uint32_t* status,
                                        rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || status == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or timeline status is null");
            }
            *status = RACHIS_TIMELINE_STATUS_PENDING;
            const auto point = findTimelinePoint(*device, timeline);
            if (!point)
            {
                return invalidHandle(error);
            }
            const auto queried = device->native.queryTimelinePoint(*point);
            if (!queried)
            {
                return result(error, queried.error());
            }
            *status = timelineStatusOf(*queried);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_timeline_wait_for(rachis_device* device,
                                           rachis_handle timeline,
                                           std::uint64_t timeoutNs,
                                           std::uint32_t* status,
                                           rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || status == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or timeline status is null");
            }
            *status = RACHIS_TIMELINE_STATUS_PENDING;
            const auto point = findTimelinePoint(*device, timeline);
            if (!point)
            {
                return invalidHandle(error);
            }
            const auto waited = device->native.wait(*point, timelineTimeout(timeoutNs));
            if (!waited)
            {
                return result(error, waited.error());
            }
            *status = timelineStatusOf(*waited);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_queue_timestamp_valid_bits(rachis_device* device,
                                                    std::uint32_t queueType,
                                                    std::uint32_t* output,
                                                    rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or output valid bits is null");
            }
            *output = 0;
            if (queueType > RACHIS_QUEUE_COPY)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid queue type");
            }
            std::shared_lock const lock(device->mutex);
            const auto properties = device->native.queueProperties(static_cast<rachis::QueueType>(queueType));
            if (!properties.timestampQueries || properties.timestampValidBits == 0)
            {
                return fail(error, RACHIS_STATUS_UNSUPPORTED, "the queue does not support timestamp queries");
            }
            *output = properties.timestampValidBits;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_queue_calibrate_timestamps(rachis_device* device,
                                                    std::uint32_t queueType,
                                                    rachis_timestamp_calibration* output,
                                                    rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or calibration output is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid timestamp calibration output layout");
            }
            *output = rachis_timestamp_calibration{};
            output->struct_size = sizeof(*output);
            if (queueType > RACHIS_QUEUE_COPY)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "invalid queue type");
            }
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto calibrated = device->native.calibrateQueueClock(static_cast<rachis::QueueType>(queueType));
            if (!calibrated)
            {
                return result(error, calibrated.error());
            }
            const auto clock = cpuClockOf(calibrated->cpuClock);
            if (clock == RACHIS_CPU_CLOCK_NONE || calibrated->cpuFrequency == 0 || calibrated->gpuFrequency == 0)
            {
                return fail(error,
                            RACHIS_STATUS_UNSUPPORTED,
                            "the queue clock is not calibrated against the platform's monotonic CPU counter");
            }
            output->cpu_clock = clock;
            output->gpu_timestamp = calibrated->gpuTimestamp;
            output->gpu_frequency = calibrated->gpuFrequency;
            output->cpu_timestamp = calibrated->cpuTimestamp;
            output->cpu_frequency = calibrated->cpuFrequency;
            output->max_deviation_ns = calibrated->maxDeviationNanoseconds;
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_swapchain_query_present_timings(rachis_device* device,
                                                         rachis_handle swapchain,
                                                         std::uint64_t firstSequence,
                                                         rachis_present_timing* records,
                                                         std::uint32_t capacity,
                                                         rachis_swapchain_present_timings* output,
                                                         rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr || (records == nullptr && capacity != 0))
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device, present timings, or records is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "present timings size mismatch");
            }
            *output = rachis_swapchain_present_timings{};
            output->struct_size = sizeof(*output);
            const auto gate = lockSwapchainGate(*device, swapchain);
            rachis::SwapchainHandle native;
            {
                std::shared_lock const lock(device->mutex);
                if (const auto lost = rejectLostDevice(*device, error))
                {
                    return *lost;
                }
                const auto* const entry = findSwapchain(*device, swapchain);
                if (entry == nullptr)
                {
                    return invalidHandle(error);
                }
                native = entry->native;
            }
            const auto writeRecord = [records](std::size_t index, const rachis::PresentTiming& record) noexcept {
                records[index] = rachis_present_timing{
                    .present_sequence = record.presentSequence,
                    .present_time = record.presentTime,
                    .flags = static_cast<std::uint32_t>(record.flags),
                    .reserved0 = 0,
                };
            };
            const auto timings = rachis::detail::DeviceAccess::querySwapchainPresentTimings(
                device->native, native, firstSequence, rachis::detail::PresentTimingSink{capacity, writeRecord});
            if (!timings)
            {
                return result(error, timings.error());
            }
            const auto clock = cpuClockOf(timings->cpuClock);
            if (clock == RACHIS_CPU_CLOCK_NONE || timings->cpuFrequency == 0)
            {
                return fail(error,
                            RACHIS_STATUS_UNSUPPORTED,
                            "present timings are not on the platform's monotonic CPU counter");
            }
            output->cpu_clock = clock;
            output->cpu_frequency = timings->cpuFrequency;
            output->generation = timings->generation;
            output->submitted_sequence = timings->submittedSequence;
            output->settled_sequence = timings->settledSequence;
            output->first_available_sequence = timings->firstAvailableSequence;
            output->refresh_interval_ns = timings->refreshIntervalNs;
            output->max_refresh_interval_ns = timings->maxRefreshIntervalNs;
            output->record_count = std::min(timings->recordCount, capacity);
            return RACHIS_STATUS_OK;
        });
    }

    rachis_status rachis_device_memory_budget(rachis_device* device, rachis_memory_budget* output, rachis_error* error)
    {
        return boundary(error, [&]() -> rachis_status {
            if (device == nullptr || output == nullptr)
            {
                return fail(error, RACHIS_STATUS_INVALID_ARGUMENT, "device or memory budget output is null");
            }
            if (output->struct_size != sizeof(*output))
            {
                return fail(error, RACHIS_STATUS_ABI_MISMATCH, "invalid memory budget output layout");
            }
            *output = rachis_memory_budget{};
            output->struct_size = sizeof(*output);
            std::shared_lock const lock(device->mutex);
            if (const auto lost = rejectLostDevice(*device, error))
            {
                return *lost;
            }
            const auto budgets = device->native.queryMemoryBudgets();
            if (!budgets)
            {
                return result(error, budgets.error());
            }
            const auto reported = [](const rachis::MemoryBudget& budget) {
                return rachis::hasAny(budget.features, rachis::MemoryBudgetFeature::driverReported);
            };
            if (budgets->empty() || !std::ranges::all_of(*budgets, reported))
            {
                return fail(error,
                            RACHIS_STATUS_UNSUPPORTED,
                            "the device does not report its memory budget (Vulkan needs VK_EXT_memory_budget)");
            }
            rachis_memory_budget summed{};
            summed.struct_size = sizeof(summed);
            for (const auto& budget : *budgets)
            {
                const bool local = rachis::hasAny(budget.properties, rachis::MemoryHeapProperty::deviceLocal);
                (local ? summed.local_budget : summed.non_local_budget) += budget.budgetBytes;
                (local ? summed.local_usage : summed.non_local_usage) += budget.usageBytes;
            }
            *output = summed;
            return RACHIS_STATUS_OK;
        });
    }
}

#ifdef RACHIS_TESTING
namespace rachis::cabi::detail
{
    void setTokenSourceOverrideForTesting(rachis::detail::MonotonicIdentitySource* overrideSource) noexcept
    {
        tokenSourceOverride.store(overrideSource, std::memory_order_release);
    }

    void setCommandRecordingHookForTesting(CommandRecordingHook hook, void* userData) noexcept
    {
        const std::scoped_lock lock(testHookMutex);
        commandRecordingHookState = CommandRecordingHookState{.hook = hook, .userData = userData};
    }

    void setSwapchainPresentHookForTesting(SwapchainPresentHook hook, void* userData) noexcept
    {
        const std::scoped_lock lock(testHookMutex);
        swapchainPresentHookState = SwapchainPresentHookState{.hook = hook, .userData = userData};
    }

    void setTimelineWaitHookForTesting(TimelineWaitHook hook, void* userData) noexcept
    {
        const std::scoped_lock lock(testHookMutex);
        timelineWaitHookState = TimelineWaitHookState{.hook = hook, .userData = userData};
    }

    void setNativeCallHookForTesting(NativeCallHook hook, void* userData) noexcept
    {
        const std::scoped_lock lock(testHookMutex);
        nativeCallHookState = NativeCallHookState{.hook = hook, .userData = userData};
    }

    bool deviceLockAdmitsSharedCallersForTesting(rachis_device* device) noexcept
    {
        if (device == nullptr || !device->mutex.try_lock_shared())
        {
            return false;
        }
        device->mutex.unlock_shared();
        return true;
    }

    std::size_t liveTokenCountForTesting(rachis_device* device)
    {
        if (device == nullptr)
        {
            return 0;
        }
        std::shared_lock const lock(device->mutex);
        return device->tokens.size();
    }

    void emitDiagnosticForTesting(rachis_device* device, const rachis::DiagnosticMessage& message) noexcept
    {
        onDiagnostic(message, device ? device->diagnostics.get() : nullptr);
    }

    rachis::Device* nativeDeviceForTesting(rachis_device* device) noexcept
    {
        return device == nullptr ? nullptr : &device->native;
    }

    rachis_handle adoptTimelinePointForTesting(rachis_device* device, rachis::TimelinePoint point)
    {
        if (device == nullptr)
        {
            return 0;
        }
        std::scoped_lock const lock(device->mutex);
        const auto id = device->timelines.emplace(activeTokenSource());
        if (id != 0)
        {
            *device->timelines.find(id) = point;
        }
        return id;
    }
} // namespace rachis::cabi::detail
#endif
