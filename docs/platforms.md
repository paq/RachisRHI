# Platforms

This page describes the host platforms RachisRHI targets, optional feature availability per backend, validation behavior, and backend-specific constraints that affect portable code.

## Contents

- [Supported hosts](#supported-hosts)
- [Optional features by backend](#optional-features-by-backend)
- [Vulkan profile](#vulkan-profile)
- [Fallback and validation](#fallback-and-validation)
- [Direct3D 12 validation is process-wide](#direct3d-12-validation-is-process-wide)
- [Vulkan copy queues](#vulkan-copy-queues)
- [Attachment clears on Metal](#attachment-clears-on-metal)
- [Scissors on Metal](#scissors-on-metal)
- [Shared resources](#shared-resources)
- [1D textures on Metal](#1d-textures-on-metal)
- [Storage texture formats on Metal](#storage-texture-formats-on-metal)
- [Variable-count binding arrays](#variable-count-binding-arrays)
- [Vulkan on macOS](#vulkan-on-macos)

## Supported hosts

| Host | Backend | Runtime requirement |
| --- | --- | --- |
| Windows 11 x64 | Direct3D 12 | Direct3D 12 adapter at feature level 12.0+ (or WARP software adapter) and DXGI 1.6 |
| Windows 11 x64 | Vulkan 1.3 / 1.4 | Vulkan 1.3 or newer loader (`vulkan-1.dll`) and a driver meeting the [Vulkan profile](#vulkan-profile) |
| Linux x64 | Vulkan 1.3 / 1.4 | Vulkan 1.3 or newer loader (`libvulkan.so.1`) and a driver meeting the [Vulkan profile](#vulkan-profile); presentation requires Wayland or XCB (offscreen work does not) |
| macOS 26.0+ (Apple silicon) | Metal 4 | GPU in `MTLGPUFamilyMetal4` (Intel Macs are rejected) |

On macOS, RachisRHI records commands with the **Metal 4** command API and presents through an application-owned `CAMetalLayer`.

> [!NOTE]
> This table reflects what the project builds and tests today, not a policy against older OS versions:
> - **Windows 10:** Neither Windows backend checks the Windows version, though neither is tested on Windows 10.
> - **Earlier macOS / Intel Macs:** The Metal backend relies on the Metal 4 command API, so older macOS versions and Intel Macs (whose GPUs lack Metal 4) would require a separate code path.

## Optional features by backend

Backends do not implement the same optional features. Query `Device::capabilities()` for what the active device supports; calling an operation that needs an unsupported feature fails with `ErrorCode::unsupported`.

The table below shows which backends *can* report each feature (subject to adapter and driver support):

| `DeviceCapabilities` field | Direct3D 12 | Vulkan | Metal |
| --- | --- | --- | --- |
| `rayTracing`, `rayQuery` | Yes | Yes | No |
| `meshShaders`, `taskShaders` | Yes | Yes | Yes |
| `geometryShaders`, `tessellationShaders` | Yes | Yes | No |
| `variableRateShading`, `variableRateShadingTier2` | Yes | Yes | No |
| `sparseBuffers`, `sparseTextures` | Yes | No | No |
| `samplerFeedback` | Yes | No | No |

## Vulkan profile

### Loader and adapter filtering

RachisRHI loads the Vulkan loader dynamically at run time rather than linking against it:

- `vkEnumerateInstanceVersion` must report **Vulkan 1.3 or later**; otherwise `createDevice` and `enumerateAdapters(Backend::vulkan)` fail with `ErrorCode::backendUnavailable`.
- Drivers layered on Direct3D 12 (such as Mesa Dozen) are rejected.
- CPU implementations (`VK_PHYSICAL_DEVICE_TYPE_CPU`, such as lavapipe and SwiftShader) are rejected on every host. `enumerateAdapters(Backend::vulkan)` may still list them as `AdapterType::software`, but `createDevice` rejects them—even when requested explicitly via `DeviceDesc::adapterId`.

The backend requests Vulkan 1.4 when the loader supports it and Vulkan 1.3 otherwise. Each adapter uses the lower of the requested instance version and its own API version. On Vulkan 1.4, the backend queries and enables `maintenance5` and `dynamicRenderingLocalRead` through core features. On 1.3, each feature requires its corresponding extension (`VK_KHR_maintenance5` or `VK_KHR_dynamic_rendering_local_read`). Shader cooking defaults to `vulkan1.3` for compatibility across both paths. Configure with `-DRACHIS_SHADER_SPIRV_ENVIRONMENT=vulkan1.4` for 1.4 validation and shader artifact keys. See [shader cooking](using.md#vulkan-14-shader-cooking).

For line lists and strips, set `GraphicsPipelineDesc::lineRasterization.mode` to `rectangular`, `bresenham` or `smooth`. Check `rectangularLines`, `bresenhamLines` or `smoothLines` respectively. Stippling requires the matching `stippledRectangularLines`, `stippledBresenhamLines` or `stippledSmoothLines` capability. Set `stippled = true`, a 16-bit pattern and a repeat factor from 1 to 256. Bresenham and smooth modes require alpha-to-coverage off. The default `automatic` mode preserves the original rasterizer state.

Select shader variants using `shaderSubgroupRotate`, `shaderSubgroupRotateClustered`, `shaderFloatControls2` and `shaderExpectAssume` in `DeviceCapabilities`. A rotate instruction with a cluster size needs both rotate flags. These line and shader features are enabled only on the Vulkan 1.4 core path.

The C++ API also exposes the following optional Vulkan 1.4 features. On Vulkan 1.3, use 16/32-bit indices, an instance step rate of one, and staging-buffer uploads.

- Check `DeviceCapabilities::indexTypeUint8` before binding `IndexFormat::uint8` or using it for strip restart (restart value `0xff`).
- For per-instance vertex buffers, `instanceStepRate` can range from 1 through `vertexInput.maxInstanceStepRate`. Rates above one require support for nonzero first instance. A rate of two shares one element across two instances.
- Check `DeviceCapabilities::hostImageCopy` before calling `Device::createTextureWithData`. Supply tightly packed RGBA8 or BGRA8 bytes (UNORM or sRGB) for a non-transient, single-sampled 2D texture or array. Pack all layers of mip 0 in ascending order, followed by all layers of mip 1 and so on, without padding. Each mip halves both dimensions, rounding down with a minimum of one. The upload completes before return. Transition from `TextureLayout::common` for the first GPU use. Individual format and usage combinations still need host transfer support.
- `Device::readTextureData` reads the entire texture created by `createTextureWithData` into an exactly sized span in the same order. Return every subresource to `TextureLayout::common`, wait for all GPU work on the texture to complete and prevent concurrent access during the call. Ordinary textures still use buffer copies.
- The default `HostImageMemory::deviceLocal` keeps the direct host upload. Include `TextureUsage::copySource` to make `readTextureData` submit a graphics-queue copy into a temporary readback buffer, restore the common layout and wait for that copy. The graphics queue must own the texture or have concurrent access. Without copy-source usage, the function uses direct host reads, which can be slow on discrete GPUs.
- For frequent CPU reads, pass `HostImageMemory::hostCached` as the third argument to `createTextureWithData`. This requires compatible host-visible, cached memory and uses direct host reads even with copy-source usage. If unavailable, retry with device-local memory and copy-source usage. Cached placement may reduce GPU sampling performance.

Run the Vulkan `[benchmark][transfer]` test to compare synchronous RGBA8 round trips. It rotates between direct upload with staged readback, fully staged transfers and (when supported) direct transfers with cached memory. It discards three warm-ups per path and reports the median of 21 samples. All paths include resource creation and destruction. Staged transfers allocate fresh buffers and wait for one submission per sample. This measures single-operation latency including test harness overhead. Batched transfers and reusable staging buffers have different costs.

**Readback performance.** On Windows with an RTX 4080 and NVIDIA 621.14, the original direct-read benchmark before automatic staging at 1024 × 1024 in Debug with validation disabled took 299.27 ms for the host read alone on the default device-local, host-visible, coherent allocation without `HOST_CACHED`. Temporarily restricting the same image to host-visible, coherent, cached system memory reduced the read to 1.55 ms (21-sample medians, matching bytes). The complete cached round trip took 2.75 ms versus 2.67 ms for staging in that run. An independent optimized Vulkan-only test reproduced the slowdown inside `vkCopyImageToMemory`. These results are specific to this driver and memory configuration. Prefer staged readback for GPU-resident images on this configuration. Changing image placement can affect GPU sampling performance, which this benchmark does not measure.

On Vulkan 1.4 devices with `maintenance6`, the backend uses `vkCmdBindDescriptorSets2` and `vkCmdPushConstants2` for graphics, compute, and ray tracing. Vulkan 1.3 devices use the original commands, as do devices without the feature or the corresponding entry point. Both paths use the same pipeline layouts and shader binaries.

### Required features, formats, and limits

A Vulkan device must support Vulkan 1.3 with:

- **Core features:** dynamic rendering, `synchronization2`, timeline semaphores, independent blending, sampler anisotropy, BC texture compression, dynamically indexed sampled-image arrays, and timestamps on graphics and compute queues.
- **Formats:** `RGBA8` and `BGRA8` (with their sRGB variants), `D32`, at least one packed depth-stencil format, `RGBA16F`, and `R32` unsigned.
- **Minimum limits:** 2D images up to `8192` texels, `4` binding sets, `128` bytes of push constants, `8` color attachments, and `256` compute invocations per workgroup.

When provided by the driver, RachisRHI also enables swapchain maintenance, present wait, device fault extensions, and `shaderDrawParameters` (required by shader modules declaring SPIR-V `DrawParameters`, such as vertex shaders compiled via `rachis_add_shader` that read `SV_VertexID` or `SV_InstanceID`; see [Shaders](using.md#shaders)).

### Native queue mapping

Each `QueueType` receives its own native Vulkan queue when the device exposes enough queues:

- **Compute queue selection order:**
  1. A compute family without graphics.
  2. Any remaining compute-capable family.

  On a GeForce RTX 4080 running NVIDIA Windows driver `621.14`, the backend first tries a second graphics-family queue to avoid device loss during concurrent graphics and compute submissions.
- **Copy queue selection order:**
  1. A transfer-only family (no graphics or compute) with `minImageTransferGranularity == (1, 1, 1)`.
  2. The graphics family.
  3. Any remaining graphics- or compute-capable family.
- **Fallback sharing:** On devices with fewer native queues than queue types (such as single-queue devices), unallocated queue types share the graphics queue. Shared queue types execute in a single submission order: work on one waits behind earlier work on the others, `waitIdle(queueType)` waits on all of them, and a shared timeline wait on one blocks the others until satisfied.

### Windows timeline point export

On Windows, Vulkan exports the queue's timeline semaphore. Each exported point owns a duplicate NT handle and the submitted counter value. A consumer waiting on that value can proceed as soon as the producing GPU reaches it, even when later work on the queue is blocked.

Vulkan selects D3D12 fence and dedicated resource handles when the adapter supports importing and exporting the corresponding payload. These exports carry `SharedHandleType::windowsD3D12`. Vulkan-only opaque handles carry `windowsNt`. Preserve the type alongside the handle when passing it between processes. Import the resource on the same physical adapter using the original description.

## Fallback and validation

Device creation validates every requirement above and fails with an error naming the missing requirement. **Backends never fall back to another API**—a device either opens on the requested backend or fails.

Validation is a development tool and is **disabled by default** (both a default `DeviceDesc` and a zero-initialized `rachis_device_desc` leave it off):

| `ValidationLevel` | Direct3D 12 | Vulkan | Metal |
| --- | --- | --- | --- |
| `disabled` | Off | Off | Off |
| `standard` | D3D12 debug layer | Khronos validation + synchronization validation | `MTLLogState` forwarding shader log messages to the diagnostic callback |
| `gpu` | Adds GPU-based validation (GBV) | Adds GPU-assisted validation | `MTLLogState` at debug level |

If the requested layers or log state are not installed, device creation succeeds without them unless `DeviceDesc::requireValidation` is set, in which case device creation fails instead.

## Direct3D 12 validation is process-wide

> [!WARNING]
> On Direct3D 12, both the debug layer and GPU-based validation (`ValidationLevel::gpu`) apply **to the entire process** and remain active for every subsequent Direct3D 12 device. Configure validation before creating your first D3D12 device.

- **Enabling the debug layer removes existing devices:** Turning on the D3D12 debug layer removes every live Direct3D 12 device in the process. RachisRHI therefore refuses to enable it while a non-validated RachisRHI device is still alive—instead creating the new device without validation and reporting a warning via its diagnostic callback (or failing with `ErrorCode::validationError` if `requireValidation` is set). Once those devices are destroyed, validation can be enabled again.
- **Enabling GPU-based validation removes non-GBV devices:** Turning on GBV removes every live D3D12 device, including devices using only the standard debug layer. While such a device is alive, requesting `ValidationLevel::gpu` falls back to standard validation with a diagnostic warning (or fails with `ErrorCode::validationError` if `requireValidation` is set).
- **Sticky process-wide state:** Once enabled, the debug layer (and GBV, once enabled) stays active for the rest of the process. Later devices created with `ValidationLevel::disabled` still run under the active layer, though their own diagnostic callbacks receive no validation messages.
- **Shared native devices:** Multiple RachisRHI devices on the same adapter can share an underlying `ID3D12Device`, so debug-layer messages triggered by one device may arrive at another device's diagnostic callback on that adapter.
- **Visibility boundary:** RachisRHI tracks only the devices it created itself. It cannot see devices created directly by the application or by a second copy of RachisRHI in the process (such as a statically linked copy alongside `rachis.dll`), and enabling validation will still remove those devices.

## Vulkan copy queues

When a Vulkan device exposes a transfer-only queue family (supporting neither graphics nor compute) with `minImageTransferGranularity == (1, 1, 1)`, `QueueType::copy` uses it. Because RachisRHI does not enable `VK_KHR_maintenance10`:

- On a transfer-only copy queue (or a compute queue whose family lacks graphics support), `copyBufferToTexture` and `copyTextureToBuffer` fail with `ErrorCode::unsupported` without recording anything if any region specifies `TextureAspect::depth` or `TextureAspect::stencil`.
- Color buffer-texture copies and `copyTexture` between depth-stencil textures still work on the copy queue.
- **Portable rule:** Record depth and stencil buffer uploads/readbacks on a **graphics** command buffer, which works on every backend. (Vulkan devices without a qualifying transfer-only family fall back as noted in [Native queue mapping](#native-queue-mapping) and allow depth/stencil buffer copies when the selected family supports graphics; D3D12 and Metal accept them on `QueueType::copy`.)

## Attachment clears on Metal

Metal clears sub-rectangles with scissored draws in the active render encoder. Color, depth, and stencil clears affect only the requested attachments and aspects. Empty rectangle lists and lists covering the entire target use full-attachment load actions. Rectangles must have positive extents and fit within the target.

## Scissors on Metal

All backends clip scissor rectangles to the render target. However, when the clipped scissor lies **wholly outside** the render target:

- **Metal** (and Vulkan on `VK_KHR_portability_subset` devices such as MoltenVK; see [Vulkan on macOS](#vulkan-on-macos)) skips draws whose pipeline has rasterization enabled once validation passes—so the vertex shader does not run and any buffer writes from it are skipped.
- **Direct3D 12 and standard Vulkan** still submit the draw, running the vertex shader and discarding only fragments.
- Draws with rasterization disabled execute on every backend.

## Shared resources

On Linux, Vulkan exports dedicated buffer and texture allocations as DMA-BUF FDs when the driver supports the corresponding resource. Imports borrow the FD and require matching resource descriptions on the same physical device. Texture sharing uses the driver’s optimal tiling.

Linux Vulkan devices that support import and export of opaque timeline semaphore file descriptors expose `sharedTimelineHandles`. An exported `SharedTimelinePoint` owns its POSIX FD. Import borrows the FD, so callers can enqueue multiple waits and close the exported handle after the calls return.

Shared buffers and textures move between two devices using the release/acquire barriers described in [Sharing resources](using.md#sharing-resources):

| Backend | Ownership transfer behavior |
| --- | --- |
| **Vulkan** | Each RachisRHI device owns a separate `VkInstance`, so external queues map to `VK_QUEUE_FAMILY_EXTERNAL`. Release transfers from the recording queue's family to `VK_QUEUE_FAMILY_EXTERNAL` and acquire transfers back, both with `oldLayout = newLayout = VK_IMAGE_LAYOUT_GENERAL` (`VK_QUEUE_FAMILY_IGNORED` instead of the recording family when `VK_SHARING_MODE_CONCURRENT` is used). Transfers are required in both sharing modes; omitting them risks stale or compressed contents on drivers that track compression across transfers. |
| **Direct3D 12** | No ownership transfer is needed; barriers record as ordinary `common` -> `common` transitions with the specified stages and accesses. |
| **Metal** | Shared resources are not supported; every ownership transfer fails with `ErrorCode::invalidArgument`. |

## Cube textures

Set `TextureDesc::cubeCompatible` to `false` for an ordinary 2D array or `true` for square single-sample cube faces in groups of six. Omitting the field preserves automatic selection for existing callers.

## 1D textures on Metal

Metal restricts 1D textures and 1D texture arrays in two ways:

- **Single mip level:** `createTexture`, `createPlacedTexture`, and `queryTextureMemoryRequirements` fail with `ErrorCode::unsupported` (`RACHIS_STATUS_UNSUPPORTED` in `rachis_texture_create`) if `TextureDimension::texture1D` (`RACHIS_TEXTURE_1D`) has `mipLevels > 1`. `generateMipmaps` fails with `ErrorCode::unsupported` on every 1D texture. `DeviceLimits::maxTextureMipLevels` applies only to 2D and 3D textures on Metal.
- **No attachment usage:** Metal cannot render to 1D textures. Descriptions with `TextureUsage::renderTarget` (`RACHIS_TEXTURE_RENDER_TARGET`) or `TextureUsage::depthStencil` (`RACHIS_TEXTURE_DEPTH_STENCIL`) fail with `ErrorCode::unsupported`, and `colorAttachment` / `depthStencilAttachment` bits in `queryFormatProperties` do not cover 1D textures. Sampled, storage, and copy usages work.

> [!TIP]
> Direct3D 12 and Vulkan (including MoltenVK) allow mipmapped and renderable 1D textures. For portable mipmapped or renderable 1D textures across all backends, use a **2D texture with `height = 1`**.

## Storage texture formats on Metal

Metal binds storage textures with `read_write` access, which Apple supports only on formats included in the device's read-write texture tier:

- **Tier 1:** `r32Float`, `r32Uint`, `r32Sint`
- **Tier 2 (Apple silicon):** adds `rgba32Float`, `rgba32Uint`, `rgba32Sint`, `rgba16Float`, `rgba16Uint`, `rgba16Sint`, `rgba8Unorm`, `rgba8Uint`, `rgba8Sint`, `r16Float`, `r16Uint`, `r16Sint`, `r8Unorm`, `r8Uint`, `r8Sint`

On Metal:
- `queryFormatProperties` reports `storageRead` and `storageWrite` only for those formats.
- Other formats (including `rg8Unorm`, `rg16Float`, `rg32Float`, `bgra8Unorm`) fail `createTexture`, `createPlacedTexture`, `queryTextureMemoryRequirements`, `createTextureView` (for storage views), and `rachis_texture_create` with `ErrorCode::unsupported` (`RACHIS_STATUS_UNSUPPORTED`) when requesting `TextureUsage::storage`.
- **sRGB and mipmap generation:** sRGB formats have no direct storage support. Like Direct3D 12, `rgba8UnormSrgb` allows `TextureUsage::storage` (and thus `generateMipmaps`) if `TextureDesc::viewFormats` includes `rgba8Unorm`, using that linear format for storage views. Because `bgra8Unorm` lacks Metal storage support, neither `bgra8Unorm` nor `bgra8UnormSrgb` supports `generateMipmaps` on Metal. Use `rgba8Unorm` or `rgba8UnormSrgb` for portable mipmapped color textures.

## Declared texture view formats

List each alternate format in `TextureDesc::viewFormats` when creating the texture. Metal and Vulkan support equal-size color texels such as `rgba8Unorm` viewed as `r32Uint` where the device supports the format pair. Direct3D 12 accepts formats in one DXGI typeless family, such as `rgba8Unorm` and `rgba8Uint`.

On Vulkan, a BC image can expose its compressed blocks through an uncompressed sampled or storage view. Use `rg32Uint` for eight-byte BC1 or BC4 blocks and `rgba32Uint` for sixteen-byte BC blocks. Select one mip level and one array layer. Each view texel corresponds to one compressed block. Image creation checks the declared format list and usage against the physical device.

## Variable-count binding arrays

A binding layout entry with `BindingFlag::variableDescriptorCount` gets its size per set from `BindingSetDesc::variableDescriptorCount`. `DeviceCapabilities::limits` exposes separate maximums by binding kind:

| Limit field | Applies to | Direct3D 12 | Vulkan | Metal |
| --- | --- | --- | --- | --- |
| `maxVariableBufferDescriptors` | `uniformBuffer`, `readOnlyStorageBuffer`, `storageBuffer` | `868,928` | Min of resource limit and stage/set uniform-buffer quota (e.g., `12` when stage limit is `15`) | `500,000` |
| `maxVariableSamplerDescriptors` | `sampler` | — | Device sampler quota | `1,024` (`996` before Apple9) |
| `maxVariableResourceDescriptors` | Other types (`sampledTexture`, `storageTexture`, etc.) | `868,928` | Device resource quota (e.g., `65,536`) | `500,000` |

Rules and caveats:
- **Shared capacity:** A set reaches the full limit only when the variable-count entry is alone in its layout; other entries in the layout consume slots from the same argument table or heap.
- **Metal argument buffers vs. argument tables:** Variable-count arrays on Metal use argument buffers (up to `500,000` resources or buffers per set, `1,000,000` textures per stage, and `maxVariableSamplerDescriptors` samplers per set). Non-variable sets bind directly to each stage's `31` buffer, `128` texture, and `16` sampler argument-table slots, where buffer slots are shared across all buffer bindings visible to that stage across all sets, push constants, and vertex buffers.
- **Size buffer arrays correctly:** On D3D12, buffers and other resources share the `868,928`-descriptor heap range (`maxBindingPoolResourceDescriptors`), whereas on Vulkan `maxVariableBufferDescriptors` can be much smaller than `maxVariableResourceDescriptors` on devices with tighter uniform-buffer limits. **Always size buffer arrays from `maxVariableBufferDescriptors`.**
- The C ABI exposes variable-count and update-after-bind binding arrays together with `max_variable_resource_descriptors`, `max_variable_buffer_descriptors`, and `max_variable_sampler_descriptors` in `rachis_device_capabilities`.

## Vulkan on macOS

> [!NOTE]
> The `macos-arm64-vulkan` preset builds the Vulkan backend against **MoltenVK** for investigation only and is **not** a supported production configuration.

Known MoltenVK / `VK_KHR_portability_subset` caveats and workarounds:

- **Timestamp queries:** Resolved timestamps can intermittently read `0` even after submission completion, so Vulkan timestamp tests verify ordering on macOS only when all stamps were written.
- **Clock calibration:** MoltenVK reports `CLOCK_MONOTONIC_RAW` (rather than `CLOCK_MONOTONIC`) as its calibratable host time domain, so `calibrateQueueClock` reports `CpuClock::monotonicRaw` and `rachis_queue_calibrate_timestamps` returns `RACHIS_STATUS_UNSUPPORTED` on macOS Vulkan; the Vulkan calibration test checks field validity without comparing resolved timestamps against calibration.
- **Empty scissor handling:** MoltenVK clamps out-of-bounds scissor origins into the render area, which would otherwise light a corner pixel. On `VK_KHR_portability_subset` devices, RachisRHI clips scissors to the render area itself, passes empty scissors as a zero-sized rectangle at `(0, 0)`, and skips rasterized draws and mesh dispatches when every scissor is empty (matching [Scissors on Metal](#scissors-on-metal); the C ABI scissor test allows at most one lit pixel on macOS Vulkan).
- **Barrier source stage workaround (MoltenVK 1.4.2):** With Metal argument buffers, MoltenVK 1.4.2 drops execution-dependency chains (a barrier waits only on its own source stages, risking races like a copy waiting on a pixel shader before an earlier compute `generateMipmaps` finishes). On `VK_KHR_portability_subset` devices, RachisRHI records all texture, buffer, global, and alias-activation barriers with `VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT` as the source stage mask regardless of `stagesBefore`.
- **Dynamic buffer pipeline translation workaround (MoltenVK 1.4.2):** With Metal argument buffers, MoltenVK 1.4.2 reuses the Metal translation of a SPIR-V module across pipelines even when layouts differ in dynamic buffers, causing dynamic offsets to read from `0`. On `VK_KHR_portability_subset` devices, pipelines whose layouts contain a dynamic buffer are built from private copies of their shader modules without the native pipeline cache (`PipelineCacheKey` is still tracked, but MoltenVK compiles those shaders on every creation).
- **Vertex stride alignment:** When `VK_KHR_portability_subset` reports `minVertexInputBindingStrideAlignment`, graphics pipelines with non-multiple vertex strides fail with `ErrorCode::unsupported`.
- **Independent stencil reference:** `independentFrontAndBackStencilReference` follows `VK_KHR_portability_subset`'s `separateStencilMaskRef`.
