#include "Metal/MetalInternal.h"

#include "Internal/DeviceIdentity.h"

#import <IOKit/IOKitLib.h>

#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace rachis::metal
{
    namespace
    {

        [[nodiscard]] rachis::SampleCountMask sampleCountsForDevice(id<MTLDevice> device) noexcept
        {
            rachis::SampleCountMask mask = rachis::SampleCountMask::none;
            if ([device supportsTextureSampleCount:1])
            {
                mask |= rachis::SampleCountMask::x1;
            }
            if ([device supportsTextureSampleCount:2])
            {
                mask |= rachis::SampleCountMask::x2;
            }
            if ([device supportsTextureSampleCount:4])
            {
                mask |= rachis::SampleCountMask::x4;
            }
            if ([device supportsTextureSampleCount:8])
            {
                mask |= rachis::SampleCountMask::x8;
            }
            return mask;
        }

        [[nodiscard]] rachis::MetalReadWriteTextureTier readWriteTierForDevice(id<MTLDevice> device) noexcept
        {
            switch (device.readWriteTextureSupport)
            {
            case MTLReadWriteTextureTier1:
                return rachis::MetalReadWriteTextureTier::tier1;
            case MTLReadWriteTextureTier2:
                return rachis::MetalReadWriteTextureTier::tier2;
            case MTLReadWriteTextureTierNone:
                break;
            }
            return rachis::MetalReadWriteTextureTier::none;
        }

        [[nodiscard]] rachis::FormatFeature storageFeaturesForDevice(id<MTLDevice> device,
                                                                     rachis::Format format) noexcept
        {
            if (!rachis::metalReadWriteFormat(format, readWriteTierForDevice(device)))
            {
                return rachis::metalWriteOnlyFormat(format) ? rachis::FormatFeature::storageWrite
                                                            : rachis::FormatFeature::none;
            }
            return rachis::FormatFeature::storageRead | rachis::FormatFeature::storageWrite;
        }

    } // namespace

    [[nodiscard]] rachis::FormatProperties probeFormat(id<MTLDevice> device, rachis::Format format) noexcept
    {
        rachis::FormatProperties properties{};
        if (device == nil || metalPixelFormat(format) == MTLPixelFormatInvalid)
        {
            return properties;
        }
        if (format == rachis::Format::d24UnormS8Uint && !device.isDepth24Stencil8PixelFormatSupported)
        {
            return properties;
        }
        if (formatIsBc(format))
        {
            if (!device.supportsBCTextureCompression)
            {
                return properties;
            }
            properties.features = rachis::FormatFeature::texture2D | rachis::FormatFeature::cube |
                                  rachis::FormatFeature::sampled | rachis::FormatFeature::filterable |
                                  rachis::FormatFeature::copySource | rachis::FormatFeature::copyDestination;
            if (formatAllowsViewReinterpretation(format))
            {
                properties.features |= rachis::FormatFeature::viewFormatReinterpretation;
            }
            properties.sampleCounts = rachis::SampleCountMask::x1;
            return properties;
        }
        if (rachis::detail::formatIsEtc2(format) || rachis::detail::formatIsAstc(format))
        {
            if (![device supportsFamily:MTLGPUFamilyApple2])
            {
                return properties;
            }
            properties.features = rachis::FormatFeature::texture2D | rachis::FormatFeature::cube |
                                  rachis::FormatFeature::sampled | rachis::FormatFeature::filterable |
                                  rachis::FormatFeature::copySource | rachis::FormatFeature::copyDestination;
            if (formatAllowsViewReinterpretation(format))
            {
                properties.features |= rachis::FormatFeature::viewFormatReinterpretation;
            }
            properties.sampleCounts = rachis::SampleCountMask::x1;
            return properties;
        }

        const auto deviceSamples = sampleCountsForDevice(device);
        const auto nonEmptySamples =
            deviceSamples == rachis::SampleCountMask::none ? rachis::SampleCountMask::x1 : deviceSamples;
        const auto supportsMultisample = [](rachis::SampleCountMask mask) noexcept {
            return rachis::supportsSampleCount(mask, 2) || rachis::supportsSampleCount(mask, 4) ||
                   rachis::supportsSampleCount(mask, 8);
        };

        if (formatIsDepth(format))
        {
            properties.features = rachis::FormatFeature::texture2D | rachis::FormatFeature::sampled |
                                  rachis::FormatFeature::depthStencilAttachment | rachis::FormatFeature::copySource |
                                  rachis::FormatFeature::copyDestination;
            properties.sampleCounts = nonEmptySamples;
            if (detail::formatHasDepth(format) && supportsMultisample(properties.sampleCounts))
            {
                properties.features |=
                    rachis::FormatFeature::multisampleResolve | rachis::FormatFeature::multisampleLoad;
                properties.depthResolveModes = rachis::ResolveModeMask::minimum | rachis::ResolveModeMask::maximum;
            }
            return properties;
        }

        if (formatIsInteger(format))
        {
            const bool int32 = format == rachis::Format::r32Uint || format == rachis::Format::rg32Uint ||
                               format == rachis::Format::rgba32Uint || format == rachis::Format::r32Sint ||
                               format == rachis::Format::rg32Sint || format == rachis::Format::rgba32Sint;
            properties.features = rachis::FormatFeature::texture1D | rachis::FormatFeature::texture2D |
                                  rachis::FormatFeature::texture3D | rachis::FormatFeature::cube |
                                  rachis::FormatFeature::sampled | storageFeaturesForDevice(device, format) |
                                  rachis::FormatFeature::colorAttachment | rachis::FormatFeature::copySource |
                                  rachis::FormatFeature::copyDestination;
            properties.features |= rachis::FormatFeature::viewFormatReinterpretation;
            properties.sampleCounts =
                (!int32 || device.supports32BitMSAA) ? nonEmptySamples : rachis::SampleCountMask::x1;
            if (supportsMultisample(properties.sampleCounts))
            {
                properties.features |= rachis::FormatFeature::multisampleLoad;
            }
            return properties;
        }

        const bool float32 = format == rachis::Format::r32Float || format == rachis::Format::rg32Float ||
                             format == rachis::Format::rgba32Float;
        properties.features = rachis::FormatFeature::texture1D | rachis::FormatFeature::texture2D |
                              rachis::FormatFeature::texture3D | rachis::FormatFeature::cube |
                              rachis::FormatFeature::sampled | storageFeaturesForDevice(device, format) |
                              rachis::FormatFeature::colorAttachment | rachis::FormatFeature::blendable |
                              rachis::FormatFeature::copySource | rachis::FormatFeature::copyDestination;
        if (!float32 || device.supports32BitFloatFiltering)
        {
            properties.features |= rachis::FormatFeature::filterable;
        }
        if (formatAllowsViewReinterpretation(format))
        {
            properties.features |= rachis::FormatFeature::viewFormatReinterpretation;
        }
        properties.sampleCounts = nonEmptySamples;
        if (supportsMultisample(properties.sampleCounts))
        {
            properties.features |= rachis::FormatFeature::multisampleLoad;
        }
        const bool canResolve = (!float32 || device.supports32BitMSAA) &&
                                (format != rachis::Format::rgba32Float || [device supportsFamily:MTLGPUFamilyApple9]);
        if (canResolve && supportsMultisample(properties.sampleCounts))
        {
            properties.features |= rachis::FormatFeature::multisampleResolve;
            properties.colorResolveModes = rachis::ResolveModeMask::average;
        }
        return properties;
    }

    namespace
    {

        [[nodiscard]] std::uint32_t maxTexture2DForDevice(id<MTLDevice> device) noexcept
        {
            if ([device supportsFamily:MTLGPUFamilyMetal4] || [device supportsFamily:MTLGPUFamilyMetal3] ||
                [device supportsFamily:MTLGPUFamilyApple7] || [device supportsFamily:MTLGPUFamilyApple8] ||
                [device supportsFamily:MTLGPUFamilyApple9])
            {
                return 16384;
            }
            return 8192;
        }

        [[nodiscard]] rachis::MetalHostReport probeHost(id<MTLDevice> device)
        {
            rachis::MetalHostReport host{};
            const auto version = NSProcessInfo.processInfo.operatingSystemVersion;
            host.macosMajor = static_cast<std::uint16_t>(version.majorVersion);
            host.macosMinor = static_cast<std::uint16_t>(version.minorVersion);
#ifdef __arm64__
            host.appleSiliconArm64 = true;
            host.intelMac = false;
#else
            host.appleSiliconArm64 = false;
            host.intelMac = true;
#endif
            host.hasDevice = device != nil;
            if (device == nil)
            {
                return host;
            }
            const char* const deviceName = device.name.UTF8String;
            const std::string_view name = deviceName != nullptr ? deviceName : "";
            host.translationLayer = name.contains("Dozen") || name.contains("MoltenVK");
            host.metal3Family = [device supportsFamily:MTLGPUFamilyMetal3];
            host.metal4Family = [device supportsFamily:MTLGPUFamilyMetal4];
            // The profile asks whether the command APIs exist, not whether an instance can be created
            // right now. Creating a queue here turned a transient nil (a saturated or unreachable GPU)
            // into a permanent-looking "unsupported" rejection, so createDevice creates and retries
            // the real queue instead.
            host.classicCommandQueue = [device respondsToSelector:@selector(newCommandQueue)];
            host.metal4CommandQueue = [device respondsToSelector:@selector(newMTL4CommandQueueWithDescriptor:error:)];
            host.metal4CommandAllocator = [device respondsToSelector:@selector(newCommandAllocatorWithDescriptor:
                                                                                                           error:)];
            host.metal4CommandBuffer = [device respondsToSelector:@selector(newCommandBuffer)];
            const auto rgba = probeFormat(device, rachis::Format::rgba8Unorm);
            const auto bgra = probeFormat(device, rachis::Format::bgra8Unorm);
            const auto depth = probeFormat(device, rachis::Format::d32Float);
            host.formatRgba8Unorm = rachis::hasAny(rgba.features, rachis::FormatFeature::colorAttachment);
            host.formatBgra8Unorm = rachis::hasAny(bgra.features, rachis::FormatFeature::colorAttachment);
            host.formatD32Float = rachis::hasAny(depth.features, rachis::FormatFeature::depthStencilAttachment);
            host.maxBufferLength = device.maxBufferLength;
            host.recommendedMaxWorkingSetSize = device.recommendedMaxWorkingSetSize;
            host.maxTexture2D = maxTexture2DForDevice(device);
            return host;
        }

        [[nodiscard]] rachis::DeviceCapabilities publishMetalCapabilities(id<MTLDevice> device,
                                                                          const rachis::MetalHostReport& host) noexcept
        {
            rachis::DeviceCapabilities capabilities{};
            capabilities.coordinateConventions = {
                .ndcYAxis = rachis::NdcYAxisDirection::up,
                .ndcDepthRange = rachis::NdcDepthRange::zeroToOne,
                .textureOrigin = rachis::TextureOrigin::upperLeft,
            };
            capabilities.nodeCount = 1;
            capabilities.unifiedMemory = device.hasUnifiedMemory;
            capabilities.cacheCoherentUnifiedMemory = device.hasUnifiedMemory;
            capabilities.memoryBudgets = true;
            capabilities.limits.maxTextureDimension1D = host.maxTexture2D;
            capabilities.limits.maxTextureDimension2D = host.maxTexture2D;
            capabilities.limits.maxTextureDimension3D = 2048;
            capabilities.limits.maxTextureArrayLayers = 2048;
            capabilities.limits.maxFramebufferLayers = 2048;
            capabilities.limits.maxTextureMipLevels =
                host.maxTexture2D == 0 ? 0 : static_cast<std::uint32_t>(std::bit_width(host.maxTexture2D));
            const MTLSize threadgroup = device.maxThreadsPerThreadgroup;
            capabilities.limits.maxComputeWorkgroupSize = {
                static_cast<std::uint32_t>(threadgroup.width),
                static_cast<std::uint32_t>(threadgroup.height),
                static_cast<std::uint32_t>(threadgroup.depth),
            };
            capabilities.limits.maxComputeWorkgroupInvocations = static_cast<std::uint32_t>(threadgroup.width);
            capabilities.limits.maxComputeWorkgroupCount = {65535, 65535, 65535};
            capabilities.limits.maxBufferSize = host.maxBufferLength;
            capabilities.limits.maxUniformBufferSize = std::min(host.maxBufferLength, 64ULL * 1024ULL);
            capabilities.limits.minUniformBufferOffsetAlignment = 16;
            capabilities.limits.maxStorageBufferBindingSize =
                std::min(host.maxBufferLength, metalMaxStorageBufferViewElements * sizeof(std::uint32_t));
            capabilities.limits.minStorageBufferOffsetAlignment = metalStorageBufferOffsetAlignment;
            capabilities.limits.maxSamplerAnisotropy = 16;
            capabilities.limits.maxSamplerLodBias = 15.999F;
            capabilities.limits.maxColorAttachments = rachis::maxColorAttachments;
            capabilities.limits.maxViewports = 1;
            capabilities.limits.maxVertexBuffers = rachis::maxVertexBuffers;
            capabilities.limits.maxVertexAttributes = rachis::maxVertexAttributes;
            capabilities.limits.maxBindingSets = rachis::maxBindingSets;
            capabilities.limits.maxPushConstantBytes = rachis::maxPushConstantBytes;
            capabilities.limits.maxVariableResourceDescriptors = metalMaxArgumentBufferResources;
            capabilities.limits.maxVariableBufferDescriptors = metalMaxArgumentBufferResources;
            capabilities.limits.maxVariableSamplerDescriptors = metalArgumentBufferSamplerLimit(device);
            capabilities.vertexInput.supportedFormats = (std::uint64_t{1} << rachis::vertexFormatCount) - 1U;
            capabilities.vertexInput.maxBufferStride = 2048;
            capabilities.vertexInput.maxAttributeOffset = 2048;
            capabilities.vertexInput.maxInstanceStepRate = 2048;
            capabilities.pipelineCaches = true;
            capabilities.mipmapGeneration = true;
            capabilities.layeredRenderingModes = rachis::LayeredRenderingMode::vertexStage;
            capabilities.shaderFloat16 = true;
            capabilities.shaderInt16 = true;
            capabilities.shaderInt64 = true;
            capabilities.subgroupOperations = true;
            capabilities.subgroup = {.minSize = 32, .maxSize = 32, .requiredSizeStages = rachis::ShaderStage::compute};
            capabilities.partiallyBoundBindingArrays = true;
            capabilities.variableDescriptorCountBindingArrays = true;
            capabilities.enhancedBarriers = true;
            capabilities.bufferBarrierRanges = true;
            capabilities.debugMarkers = true;
            capabilities.persistentMapping = true;
            capabilities.textureViewComponentSwizzle = true;
            capabilities.swapchainViewFormats = true;
            capabilities.mappedMemory.hostCoherent = true;
            capabilities.mappedMemory.nonCoherentAtomSize = 1;
            capabilities.indirectDispatch = true;
            capabilities.indirectDraws = true;
            capabilities.indirectDrawBaseInstance = true;
            capabilities.multiDrawIndirect = true;
            capabilities.drawIndirectCount = true;
            capabilities.multiDispatchIndirect = true;
            capabilities.bufferDeviceAddress = true;
            capabilities.rayQuery = device.supportsRaytracing && [device supportsFamily:MTLGPUFamilyApple9];
            if (capabilities.rayQuery)
                capabilities.rayTracingLimits = metalRayQueryLimits;
            capabilities.dispatchIndirectCount = true;
            capabilities.updateAfterBindBindingArrays = true;
            capabilities.shaderDrawIndex = true;
            capabilities.primitiveRestart = true;
            capabilities.unclippedDepth = true;
            for (const auto [count, bit] : {std::pair{1U, rachis::SampleCountMask::x1},
                                            std::pair{2U, rachis::SampleCountMask::x2},
                                            std::pair{4U, rachis::SampleCountMask::x4},
                                            std::pair{8U, rachis::SampleCountMask::x8}})
            {
                if ([device supportsTextureSampleCount:count])
                {
                    capabilities.limits.attachmentlessSampleCounts |= bit;
                }
            }
            if ([device supportsFamily:MTLGPUFamilyApple9])
            {
                const auto invocations = static_cast<std::uint32_t>(threadgroup.width);
                capabilities.meshShaders = true;
                capabilities.taskShaders = true;
                capabilities.meshShader = {
                    .maxTaskWorkgroupInvocations = invocations,
                    .maxTaskPayloadBytes = metalMaxMeshPayloadBytes,
                    .maxMeshWorkgroupInvocations = invocations,
                    .maxMeshOutputVertices = metalMaxMeshOutputVertices,
                    .maxMeshOutputPrimitives = metalMaxMeshOutputPrimitives,
                    .maxMeshOutputMemoryBytes = metalMaxMeshOutputMemoryBytes,
                    .maxWorkgroupCount = {65535, 65535, 65535},
                    .maxTotalWorkgroups = metalMaxMeshGridThreadgroups,
                };
            }
            return capabilities;
        }

        [[nodiscard]] id<MTLDevice> selectDevice(const std::optional<rachis::AdapterId>& adapterId)
        {
            NSArray<id<MTLDevice>>* const devices = MTLCopyAllDevices();
            if (adapterId.has_value())
            {
                for (id<MTLDevice> device in devices)
                {
                    if (device != nil && device.registryID == adapterId->value)
                    {
                        return device;
                    }
                }
                return nil;
            }

            for (id<MTLDevice> device in devices)
            {
                if (device != nil)
                {
                    return device;
                }
            }
            return MTLCreateSystemDefaultDevice();
        }

    } // namespace

    Result<std::vector<AdapterInfo>> enumerateAdapters()
    {
        @autoreleasepool
        {
            NSArray<id<MTLDevice>>* const devices = MTLCopyAllDevices();
            std::vector<AdapterInfo> adapters;
            adapters.reserve(devices.count);

            for (id<MTLDevice> device in devices)
            {
                if (device == nil)
                {
                    continue;
                }
                adapters.push_back(adapterFromDevice(device));
            }
            if (adapters.empty())
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::backendUnavailable, "No Metal device is available."));
            }
            return adapters;
        }
    }

    namespace
    {

        [[nodiscard]] MetalHostReport probeSelectedHost(id<MTLDevice> selected)
        {
            MetalHostReport host{};
            if (selected != nil)
            {
                host = probeHost(selected);
            }
            else
            {
#ifdef __arm64__
                host.appleSiliconArm64 = true;
#else
                host.intelMac = true;
#endif
                const auto version = NSProcessInfo.processInfo.operatingSystemVersion;
                host.macosMajor = static_cast<std::uint16_t>(version.majorVersion);
                host.macosMinor = static_cast<std::uint16_t>(version.minorVersion);
            }

#ifdef RACHIS_TESTING
            {
                std::scoped_lock const lock(metalTestingState().mutex);
                if (metalTestingState().hostReportOverride.has_value())
                {
                    host = *metalTestingState().hostReportOverride;
                }
            }
#endif
            return host;
        }

        struct CommandApiFailureInjection final
        {
            bool fail = false;
            NSError* error = nil;
        };

        [[nodiscard]] CommandApiFailureInjection consumeCommandApiFailureInjection()
        {
            CommandApiFailureInjection injection{};
#ifdef RACHIS_TESTING
            {
                std::scoped_lock const lock(metalTestingState().mutex);
                auto& remaining = metalTestingState().failCommandApiCreateAttempts;
                injection.fail = remaining > 0;
                if (injection.fail && remaining != UINT32_MAX)
                {
                    --remaining;
                }
                const auto& description = metalTestingState().failCommandApiNativeDescription;
                if (injection.fail && !description.empty())
                {
                    injection.error =
                        [NSError errorWithDomain:@"TestInjectedError"
                                            code:1
                                        userInfo:@{NSLocalizedDescriptionKey : metalNsString(description)}];
                }
            }
#endif
            return injection;
        }

        // Metal returns nil from command-object creation while the GPU is saturated or the process
        // briefly cannot reach it, even on a device whose MTLGPUFamilyMetal4 check passed. Retry a few
        // times with a short backoff before reporting the failure as transient.
        constexpr std::uint32_t metalBootstrapQueueAttempts = 5;
        constexpr std::chrono::milliseconds metalBootstrapQueueFirstBackoff{20};

        struct BootstrapQueueAttempt final
        {
            id<MTL4CommandQueue> queue = nil;
            std::string_view failedObject;
            NSError* error = nil;
        };

        [[nodiscard]] BootstrapQueueAttempt tryCreateBootstrapCommandQueue(id<MTLDevice> selected)
        {
            BootstrapQueueAttempt attempt{};
            if (const auto injection = consumeCommandApiFailureInjection(); injection.fail)
            {
                attempt.failedObject = "MTL4CommandQueue";
                attempt.error = injection.error;
                return attempt;
            }

            MTL4CommandQueueDescriptor* const queueDesc = [MTL4CommandQueueDescriptor new];
            queueDesc.label = metalNsString(kMetalQueueLabel);
            NSError* queueError = nil;
            id<MTL4CommandQueue> const queue = [selected newMTL4CommandQueueWithDescriptor:queueDesc error:&queueError];
            if (queue == nil)
            {
                attempt.failedObject = "MTL4CommandQueue";
                attempt.error = queueError;
                return attempt;
            }

            MTL4CommandAllocatorDescriptor* const allocatorDesc = [MTL4CommandAllocatorDescriptor new];
            allocatorDesc.label = @"RHI.Metal.BootstrapAllocator";
            NSError* allocatorError = nil;
            id<MTL4CommandAllocator> const allocator = [selected newCommandAllocatorWithDescriptor:allocatorDesc
                                                                                             error:&allocatorError];
            if (allocator == nil)
            {
                attempt.failedObject = "MTL4CommandAllocator";
                attempt.error = allocatorError;
                return attempt;
            }

            id<MTL4CommandBuffer> const commandBuffer = [selected newCommandBuffer];
            if (commandBuffer == nil)
            {
                attempt.failedObject = "MTL4CommandBuffer";
                return attempt;
            }
            attempt.queue = queue;
            return attempt;
        }

        // Full system IOSurfaceSharedEvent table (65535 entries) makes MTL4CommandQueue creation return nil with no
        // NSError.
        constexpr std::uint64_t systemSharedEventLimit = 65535;
        constexpr std::uint64_t sharedEventTableHeadroom = 64;

        [[nodiscard]] bool sharedEventCreationFails(id<MTLDevice> selected)
        {
#ifdef RACHIS_TESTING
            {
                std::scoped_lock const lock(metalTestingState().mutex);
                if (metalTestingState().failSharedEventProbe)
                {
                    return true;
                }
            }
#endif
            @autoreleasepool
            {
                return [selected newSharedEvent] == nil;
            }
        }

        [[nodiscard]] std::optional<std::uint64_t> systemSharedEventCount()
        {
#ifdef RACHIS_TESTING
            {
                std::scoped_lock const lock(metalTestingState().mutex);
                if (metalTestingState().overrideSharedEventCount)
                {
                    return metalTestingState().sharedEventCountOverride;
                }
            }
#endif
            io_registry_entry_t const root = IORegistryGetRootEntry(kIOMainPortDefault);
            if (root == MACH_PORT_NULL)
            {
                return std::nullopt;
            }
            std::optional<std::uint64_t> count;
            CFTypeRef const diagnostics =
                IORegistryEntryCreateCFProperty(root, CFSTR("IOKitDiagnostics"), kCFAllocatorDefault, 0);
            if (diagnostics != nullptr && CFGetTypeID(diagnostics) == CFDictionaryGetTypeID())
            {
                const void* const classes =
                    CFDictionaryGetValue(static_cast<CFDictionaryRef>(diagnostics), CFSTR("Classes"));
                if (classes != nullptr && CFGetTypeID(classes) == CFDictionaryGetTypeID())
                {
                    const void* const value =
                        CFDictionaryGetValue(static_cast<CFDictionaryRef>(classes), CFSTR("IOSurfaceSharedEvent"));
                    std::int64_t number = 0;
                    if (value != nullptr && CFGetTypeID(value) == CFNumberGetTypeID() &&
                        CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt64Type, &number) && number >= 0)
                    {
                        count = static_cast<std::uint64_t>(number);
                    }
                }
            }
            if (diagnostics != nullptr)
            {
                CFRelease(diagnostics);
            }
            IOObjectRelease(root);
            return count;
        }

        [[nodiscard]] bool sharedEventTableNearlyFull(std::optional<std::uint64_t> count) noexcept
        {
            return count.has_value() && *count + sharedEventTableHeadroom >= systemSharedEventLimit;
        }

        [[nodiscard]] Error sharedEventTableFullError(std::string_view failedObject, std::uint64_t count)
        {
            std::string message = "System-wide IOSurface shared-event table is full (";
            message += std::to_string(count);
            message += " of ";
            message += std::to_string(systemSharedEventLimit);
            message += " in use); ";
            message += failedObject;
            message += " and MTLSharedEvent returned nil. Exit the process holding shared events before retrying "
                       "(top -o ports).";
            return metalSelectionError(ErrorCode::resourceExhausted, message);
        }

        [[nodiscard]] Result<id<MTL4CommandQueue>> createBootstrapCommandQueue(id<MTLDevice> selected)
        {
            BootstrapQueueAttempt attempt{};
            auto backoff = metalBootstrapQueueFirstBackoff;
            for (std::uint32_t index = 0; index < metalBootstrapQueueAttempts; ++index)
            {
                if (index > 0)
                {
                    std::this_thread::sleep_for(backoff);
                    backoff *= 2;
                }
                attempt = tryCreateBootstrapCommandQueue(selected);
                if (attempt.queue != nil)
                {
                    return attempt.queue;
                }
                if (attempt.error == nil)
                {
                    if (const auto count = systemSharedEventCount();
                        sharedEventTableNearlyFull(count) && sharedEventCreationFails(selected))
                    {
                        return std::unexpected(sharedEventTableFullError(attempt.failedObject, *count));
                    }
                }
            }

            std::string message = "Retry device creation later: the GPU is busy or unreachable (";
            message += attempt.failedObject;
            message += " returned nil on all ";
            message += std::to_string(metalBootstrapQueueAttempts);
            message += " attempts; the device supports MTLGPUFamilyMetal4). Partial Metal objects were released.";
            std::int64_t nativeCode = 0;
            if (attempt.error != nil)
            {
                nativeCode = static_cast<std::int64_t>(attempt.error.code);
                const char* const domain = attempt.error.domain.UTF8String;
                const char* const description = attempt.error.localizedDescription.UTF8String;
                message += " Native detail: ";
                message += domain != nullptr ? domain : "unknown domain";
                message += " code ";
                message += std::to_string(nativeCode);
                if (description != nullptr && description[0] != '\0')
                {
                    message += ": ";
                    message += description;
                }
            }
            else
            {
                message += " Metal gave no NSError.";
            }
            return std::unexpected(Error{ErrorCode::notReady, nativeCode, truncateMetalDiagnostic(message)});
        }

        [[nodiscard]] bool consumeLogStateFailureInjection()
        {
            bool failLogState = false;
#ifdef RACHIS_TESTING
            {
                std::scoped_lock const lock(metalTestingState().mutex);
                failLogState = metalTestingState().failNextLogStateCreate;
                metalTestingState().failNextLogStateCreate = false;
            }
#endif
            return failLogState;
        }

        [[nodiscard]] std::shared_ptr<MetalDiagnosticSink> makeDiagnosticSink(const DeviceDesc& desc)
        {
            auto sink = std::make_shared<MetalDiagnosticSink>();
            sink->callback = desc.diagnosticCallback;
            sink->userData = desc.diagnosticUserData;
            return sink;
        }

        [[nodiscard]] std::string formatMetalLogMessage(NSString* subSystem, NSString* category, NSString* message)
        {
            std::string text;
            const char* const subsystemText = subSystem.UTF8String;
            const char* const categoryText = category.UTF8String;
            const char* const messageText = message.UTF8String;
            if (subsystemText != nullptr && subSystem.length > 0)
            {
                text += subsystemText;
                text += '/';
            }
            if (categoryText != nullptr && category.length > 0)
            {
                text += categoryText;
                text += ": ";
            }
            if (messageText != nullptr)
            {
                text += messageText;
            }
            return text;
        }

        void addDiagnosticLogHandler(id<MTLLogState> logState, const std::shared_ptr<MetalDiagnosticSink>& sink)
        {
            std::weak_ptr<MetalDiagnosticSink> const weakSink = sink;
            [logState addLogHandler:^(NSString* subSystem, NSString* category, MTLLogLevel level, NSString* message) {
              @autoreleasepool
              {
                  const auto locked = weakSink.lock();
                  if (locked == nullptr)
                  {
                      return;
                  }
                  const std::string text = formatMetalLogMessage(subSystem, category, message);
                  locked->publish(metalLogSeverity(level), static_cast<std::uint32_t>(level), text);
              }
            }];
        }

        [[nodiscard]] bool gpuTraceCaptureSupported()
        {
            MTLCaptureManager* const captureManager = [MTLCaptureManager sharedCaptureManager];
            return captureManager != nil && [captureManager supportsDestination:MTLCaptureDestinationGPUTraceDocument];
        }

        [[nodiscard]] std::vector<FormatProperties> probeAllFormats(id<MTLDevice> selected)
        {
            std::vector<FormatProperties> formats(detail::formatCount);
            for (std::size_t i = 0; i < formats.size(); ++i)
            {
                formats[i] = probeFormat(selected, static_cast<Format>(i));
            }
            return formats;
        }

        [[nodiscard]] Status createQueueTimelines(id<MTLDevice> selected, MetalDeviceNative& native)
        {
            constexpr std::array timelineQueues{
                QueueType::graphics,
                QueueType::compute,
                QueueType::copy,
            };
            for (std::size_t index = 0; index < timelineQueues.size(); ++index)
            {
                auto& timeline = native.timelines[index];
                timeline.type = timelineQueues[index];
                timeline.event = [selected newSharedEvent];
                if (timeline.event == nil || native.queueGate == nullptr)
                {
                    return std::unexpected(metalSelectionError(
                        ErrorCode::deviceCreationFailed,
                        "Metal shared-event timelines could not be created. Partial Metal objects were released."));
                }
                timeline.event.label = [NSString stringWithUTF8String:metalQueueTimelineLabel(timelineQueues[index])];
                timeline.nextValue = 1;
                timeline.lastSubmitted.store(0, std::memory_order_relaxed);
            }
            return {};
        }

        [[nodiscard]] Result<std::shared_ptr<MetalDeviceNative>> assembleDeviceNative(
            id<MTLDevice> selected,
            id<MTL4CommandQueue> queue,
            id<MTLLogState> logState,
            std::shared_ptr<MetalDiagnosticSink>& sink)
        {
            auto native =
                std::shared_ptr<MetalDeviceNative>(new MetalDeviceNative(), [](MetalDeviceNative* released) noexcept {
                    @autoreleasepool
                    {
                        delete released;
                    }
                });
            native->device = selected;
            native->commandQueue = queue;
            MTL4CompilerDescriptor* const compilerDesc = [MTL4CompilerDescriptor new];
            compilerDesc.label = @"RHI.Metal.Compiler";
            NSError* compilerError = nil;
            native->compiler = [selected newCompilerWithDescriptor:compilerDesc error:&compilerError];
            if (native->compiler == nil)
            {
                return std::unexpected(
                    metalNsError(ErrorCode::deviceCreationFailed, compilerError, "newCompilerWithDescriptor"));
            }
            native->logState = logState;
            native->sink = std::move(sink);
            const auto token = detail::deviceTokenSource().acquire();
            if (!token.has_value())
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::resourceExhausted, "Metal device-token identities are exhausted."));
            }
            native->deviceToken = *token;
            if (auto timelines = createQueueTimelines(selected, *native); !timelines)
            {
                return std::unexpected(std::move(timelines.error()));
            }
            return native;
        }

        [[nodiscard]] MetalValidationConfiguration makeValidationConfiguration(const DeviceDesc& desc,
                                                                               MetalValidationPlan plan,
                                                                               bool logStateEnabled,
                                                                               bool gpuTraceSupported)
        {
            return MetalValidationConfiguration{
                .requested = desc.validation,
                .requireValidation = desc.requireValidation,
                .plan = plan,
                .logStateEnabled = logStateEnabled,
                .debugLayerEnvironment = metalDebugLayerEnvironmentEnabled(),
                .shaderValidationEnvironment = metalShaderValidationEnvironmentEnabled(),
                .gpuTraceCaptureSupported = gpuTraceSupported,
                .debugMarkers = true,
                .deviceLabel = std::string(kMetalDeviceLabel),
                .queueLabel = std::string(kMetalQueueLabel),
            };
        }

        [[nodiscard]] QueueProperties makeQueueClock(id<MTLDevice> selected)
        {
            QueueProperties queueClock{};
            queueClock.timestampQueries = true;
            queueClock.inlineTimestampWrites = true;
            queueClock.timestampValidBits = 64;
            queueClock.timestampFrequency = [selected queryTimestampFrequency];
            if (queueClock.timestampFrequency == 0)
            {
                queueClock.timestampQueries = false;
                queueClock.inlineTimestampWrites = false;
                queueClock.timestampValidBits = 0;
            }
            return queueClock;
        }

    } // namespace

    Result<std::unique_ptr<detail::BackendDevice>> createDevice(const DeviceDesc& desc)
    {
        @autoreleasepool
        {
            id<MTLDevice> const selected = selectDevice(desc.adapterId);
            if (desc.adapterId.has_value() && selected == nil)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::adapterNotFound,
                                        "The requested Metal adapterId is not in this backend's enumerated list."));
            }

            const MetalHostReport host = probeSelectedHost(selected);
            const auto decision = evaluateMacosMetalProfile(host, MetalCreateIntent{.warpPreference = false});
            if (!decision.accepted)
            {
                return std::unexpected(metalProfileError(decision));
            }
            if (selected == nil)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::backendUnavailable, "No Metal device is available."));
            }

            auto bootstrapQueue = createBootstrapCommandQueue(selected);
            if (!bootstrapQueue)
            {
                return std::unexpected(std::move(bootstrapQueue.error()));
            }
            id<MTL4CommandQueue> queue = *bootstrapQueue;

            const bool failLogState = consumeLogStateFailureInjection();
            const bool validationRequested = desc.validation != ValidationLevel::disabled || desc.requireValidation;
            auto sink = makeDiagnosticSink(desc);

            id<MTLLogState> logState = nil;
            if (validationRequested && !failLogState)
            {
                MTLLogStateDescriptor* const logDesc = [MTLLogStateDescriptor new];
                logDesc.bufferSize = static_cast<NSInteger>(metalLogStateBufferBytes);
                logDesc.level = desc.validation == ValidationLevel::gpu ? MTLLogLevelDebug : MTLLogLevelNotice;
                NSError* logError = nil;
                logState = [selected newLogStateWithDescriptor:logDesc error:&logError];
                if (logState != nil)
                {
                    addDiagnosticLogHandler(logState, sink);
                }
                else if (desc.requireValidation)
                {
                    queue = nil;
                    return std::unexpected(
                        metalNsError(ErrorCode::validationError, logError, "newLogStateWithDescriptor"));
                }
            }

            const auto plan = planMetalValidation(desc.validation, desc.requireValidation, logState != nil);
            if (plan == MetalValidationPlan::requiredUnavailable)
            {
                queue = nil;
                logState = nil;
                return std::unexpected(
                    metalSelectionError(ErrorCode::validationError,
                                        "MTLLogState could not be created for DeviceDesc::requireValidation. Partial "
                                        "Metal objects were released."));
            }

            const bool gpuTraceSupported = gpuTraceCaptureSupported();
            std::vector<FormatProperties> formats = probeAllFormats(selected);

            auto native = assembleDeviceNative(selected, queue, logState, sink);
            if (!native)
            {
                return std::unexpected(std::move(native.error()));
            }
            (*native)->validation = makeValidationConfiguration(desc, plan, logState != nil, gpuTraceSupported);
            QueueProperties queueClock = makeQueueClock(selected);
            std::unique_ptr<MetalDevice> device =
                std::make_unique<MetalDevice>(adapterFromDevice(selected),
                                              publishMetalCapabilities(selected, host),
                                              std::move(formats),
                                              queueClock,
                                              std::move(*native));
#ifdef RACHIS_TESTING
            bindMetalDiagnosticTestDevice(device.get());
#endif
            return std::unique_ptr<detail::BackendDevice>(std::move(device));
        }
    }

} // namespace rachis::metal
