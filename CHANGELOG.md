# Changelog

## Unreleased

- C ABI version 8 (`RACHIS_ABI_VERSION` 8, `librachis.so.8` / `librachis.8.dylib`):
  - Runtime shader modules (`RACHIS_SHADER_CODE_SPIRV`, `RACHIS_SHADER_CODE_METAL_SOURCE`, `reflect_interface`, `metal_source_bindings`, `metal_push_constant_buffer_index`), module and pipeline `specialization_constants` (`RACHIS_SPECIALIZATION_*`), and `rachis_shader_module_get_interface` (including `bindings` and `vertex_input_locations`).
- Runtime shader modules and per-pipeline specialization constants across all backends (`ShaderModuleDesc::codeFormat`, `reflectInterface`, `metalSource`, and `specializationConstants` on `ComputePipelineDesc` and `GraphicsPipelineDesc`):
  - **Vulkan:** runtime SPIR-V and interface reflection, format-checked module/pipeline specialization constants, rejecting overrides that reshape workgroup or array sizes.
  - **Metal:** SPIRV-Cross translation of runtime SPIR-V to MSL and runtime MSL compilation via `newLibraryWithSource`, dense argument-table slot assignment for sparse bindings, and per-pipeline `MTLFunctionConstantValues`.
  - **Direct3D 12:** SPIRV-Cross translation of runtime SPIR-V to HLSL and compilation to DXIL via dynamically loaded `dxcompiler.dll` (with per-module DXIL caching for pipeline specialization overrides), plus `ShaderLibrary` variant lookup for pipeline specialization overrides on cooked DXIL modules.
- Pipelines accept supersets of what their shaders declare, on every backend: a pipeline layout may hold push-constant ranges, bytes, or stages that no shader declares (as in Vulkan), and a vertex layout may provide attributes at locations the vertex shader does not declare, which are ignored. Every declared push-constant byte and vertex location must still be provided; a missing one fails with `ErrorCode::validationError`. This matches the existing rules for bindings and stage outputs.
- Shader modules keep a strict contract that is the same on every backend: `ShaderInterfaceDesc::vertexInputLocations` must include every input the bytecode reads, and may also name an input the compiler removed because the shader never reads it. Direct3D 12 now checks the list against the `TEXCOORDn` inputs the DXIL input signature reads, Vulkan against the SPIR-V entry point's inputs, and Metal against the `MTLFunction`'s active attributes; an omitted input fails with `ErrorCode::invalidArgument` (on Metal and Vulkan, a list naming an input the compiler removed was previously rejected).
- Vertex buffer layouts accept a stride of `0` (also through the C ABI's `rachis_vertex_buffer_layout::stride`), which feeds one value to every vertex and instance: `MTLVertexStepFunctionConstant` on Metal, a zero binding stride on Vulkan, and a zero `StrideInBytes` on Direct3D 12. On Metal, a zero-stride attribute must end within `maxBufferStride`.
- `rachis_add_shader(... REFLECT)` no longer fails on a Vulkan entry point that does not read a push-constant block another entry point in its source reads; that entry point's interface declares no push constants.
- Document cube and cube-array views of `6n`-layer 2D textures, and test sampling them on every backend.

## 0.7.1

- Metal: request `MTLTextureUsagePixelFormatView` for packed depth/stencil textures (`d24UnormS8Uint`, `d32FloatS8Uint`), whose stencil-aspect views use `X24_Stencil8` / `X32_Stencil8`, and for ETC2 RGB8A1 textures that declare their sRGB or UNORM counterpart, which Metal does not treat as a pure encoding view. Both failed Metal API validation in 0.7.0.
- Tests: the ASTC 5x4 sRGB single-layer view check now uses a `texture2DArray` view, since a `texture2D` view of a multi-layer texture is rejected on every backend; a new portable test covers single-layer sRGB/UNORM views of every ETC2 and ASTC pair.

## 0.7.0

- C ABI version 7 (`RACHIS_ABI_VERSION` 7, `librachis.so.7` / `librachis.7.dylib`):
  - GPU-driven rendering, stencil state, and conditional execution: `rachis_command_draw_indirect`, `rachis_command_draw_indexed_indirect`, `rachis_command_dispatch_indirect`, `rachis_command_dispatch_mesh`, `rachis_command_dispatch_mesh_indirect`, `rachis_command_fill_buffer`, `rachis_command_clear_storage_texture`, `rachis_binding_set_update`, `rachis_command_set_stencil_reference`, `rachis_command_begin_conditional_execution`, and `rachis_command_end_conditional_execution`, plus capability/descriptor extensions for mesh/task shaders, multi-draw `draw_index`, update-after-bind and variable-count binding arrays, required compute subgroup sizes, 64-bit storage-buffer atomics, and stencil test/mask state.
  - Format queries and expanded texture formats: `rachis_format_properties`, `rachis_device_query_format_properties`, and `RACHIS_FORMAT_*` entries covering integer formats, `R64_UINT`, BC1–BC7, `D32_FLOAT_S8_UINT`, `D16_UNORM`, ETC2/EAC, and ASTC LDR (`4x4`–`12x12`, UNORM and sRGB).
- GPU-driven rendering and formats across the C++ API and shader tooling: `fillBuffer`, `clearStorageTexture`, multi-draw `drawIndex` (`include/Rachis/DrawIndex.hlsli`), `BindingFlag::updateAfterBind`, `ComputePipelineDesc::requiredSubgroupSize`, GPU-written TLAS instance buffers (`buildTopLevelAccelerationStructureFromBuffer`, `updateTopLevelAccelerationStructureFromBuffer`, `updateTopLevelAccelerationStructureInPlaceFromBuffer`), `Format::d32FloatS8Uint`, `Format::d16Unorm`, ETC2/EAC, and ASTC LDR formats, plus `SHADER_MODEL` and reflection depfile tracking in `rachis_add_shader`.
- Reject destroying borrowed swapchain image views across all backends and the C ABI.
- Direct3D 12: mark `partiallyBound`, `variableDescriptorCount`, and `updateAfterBind` root descriptor ranges `DESCRIPTORS_VOLATILE`, fix enhanced-barrier sync/access translation and legacy intra-command-list buffer state tracking, reuse idle descriptor tables in place, cache bound descriptor heaps, batch `UpdateTileMappings` atomically, isolate process-wide DRED settings and `ID3D12InfoQueue` filtering, and classify adapters via DXCore before falling back to device probing.
- Metal: support mesh/task shaders, multi-record and GPU-counted indirect draws/dispatches, argument-buffer binding arrays and update-after-bind; omit `MTLTextureUsagePixelFormatView` for UNORM/sRGB-only view formats; defer window occlusion until first present and refresh visibility on restore; stop touching the host `NSView` once `destroySurface` returns, bound worker-thread unbounded acquires when main cannot refresh visibility, and release abandoned drawables promptly.
- Vulkan: support `VK_EXT_conditional_rendering`, multi-record and GPU-counted indirect dispatch batches, TLAS updates, coalesced packed depth-stencil barriers without `separateDepthStencilLayouts`, depth/stencil resolve-mode gating, and validated row-pitch bounds and linear/sRGB image-copy parity for compressed formats.

## 0.6.0

- C ABI version 6 (`RACHIS_ABI_VERSION` 6, `librachis.so.6` / `librachis.6.dylib`):
  - Buffer binding limits: `DeviceLimits::maxStorageBufferBindingSize`, `DeviceLimits::minStorageBufferOffsetAlignment`, and `rachis_device_capabilities` (`max_storage_buffer_binding_size`, `max_uniform_buffer_binding_size`, `min_storage_buffer_offset_alignment`). Direct3D 12 enforces the `2^27`-element storage view limit; Vulkan shares reported and enforced limits with spec-minimum fallbacks for `0`.
  - Texture and swapchain view formats: `rachis_texture_desc` and `rachis_swapchain_desc` (`view_formats`, `view_format_count`), `SwapchainDesc::viewFormats`, borrowed `AcquiredSwapchainImage::viewFormatRenderTargetView` / `rachis_swapchain_image::view_format_render_target_view`, and `DeviceCapabilities::swapchainViewFormats` / `rachis_device_capabilities::swapchain_view_formats` (Direct3D 12, Metal, and Vulkan with `VK_KHR_swapchain_mutable_format`).
- `rachis_swapchain_query_present_timings` writes directly into the caller's buffer without per-call heap allocations.
- Metal: treat miniaturized and occluded (`NSWindow.occlusionState`) windows as hidden, bound untimed `acquireNextImage` waits while `CAMetalLayer` withholds drawables, and cache view visibility and display refresh intervals instead of posting to the main queue on every acquire or present-timing query.
- Vulkan: refresh `lastAcquireNs` when reacquiring a cancelled swapchain image.
- Fix a timed-lock teardown race in `TimedMutex` / `CAbiDeviceMutex` so waiters settle before the deadline wake is destroyed.

## 0.5.1

- Metal: match the `acquireNextImage` in-flight present wait threshold and `SwapchainInfo::framesInFlightBound` to the layer's drawable count (2 in `PresentMode::immediate`, 3 otherwise) so immediate acquires wait on the oldest present instead of blocking inside `nextDrawable`.
- Vulkan: on Win32 surfaces, presenting while the window is hidden retains the acquired swapchain image, orders it through the graphics timeline, and returns `PresentStatus::occluded` without calling `vkQueuePresentKHR`.
- Windows: use a high-resolution waitable timer for timed device-lock and wait deadlines so short `acquireNextImage` / `rachis_swapchain_acquire_for` timeouts do not overrun the default 15.625 ms system timer tick.

## 0.5.0

- C ABI version 5 (`RACHIS_ABI_VERSION` 5, `librachis.so.5` / `librachis.5.dylib`):
  - `SurfaceKind::win32Composition` / `RACHIS_SURFACE_WIN32_COMPOSITION`: DirectComposition swapchains (`CreateSwapChainForComposition`) on Windows Direct3D 12.
  - `Device::queryPresentTimings` and `rachis_swapchain_query_present_timings` (`rachis_present_timing`, `rachis_present_timing_query`, `RACHIS_PRESENT_TIMING_*`) on Metal and Direct3D 12.
- Timed swapchain acquire (`acquireNextImage(swapchain, timeout)` / `rachis_swapchain_acquire_for`) measures its deadline from call entry, bounding internal device-lock and drawable waits.
- Metal: use two drawables in `PresentMode::immediate` and request the next drawable at present; report shared-event table exhaustion only near the cap.

## 0.4.0

- `Device::acquireNextImage(swapchain, timeout)` and `rachis_swapchain_acquire_for` (`ErrorCode::timeout` / `RACHIS_STATUS_TIMEOUT`, `RACHIS_ABI_VERSION` 4: `librachis.so.4` / `librachis.4.dylib`).
- Metal: support `PresentMode::immediate` (`RACHIS_PRESENT_MODE_IMMEDIATE_BIT`) via `CAMetalLayer.displaySyncEnabled = NO`.
- Metal: place retry guidance before `NSError` detail in Metal 4 bootstrap `notReady` messages so it survives 255-byte C ABI truncation.
- Metal: drain an internal autorelease pool in surface and swapchain calls so worker threads without a draining pool do not retain `CAMetalDrawable` objects across frames.
- Metal: return `ErrorCode::resourceExhausted` (`RACHIS_STATUS_RESOURCE_EXHAUSTED`) immediately with the live `IOSurfaceSharedEvent` count when `createDevice` hits a full system shared-event table.

## 0.3.1

- Metal: probe command API availability with `respondsToSelector:` instead of creating throwaway command objects, and retry Metal 4 command-queue creation briefly in `createDevice`. Persistent `nil` on a Metal 4 device now returns `ErrorCode::notReady` (`RACHIS_STATUS_NOT_READY`) with Metal's `NSError` details instead of `ErrorCode::unsupported` (`"Missing: MTL4CommandQueue"`).

## 0.3.0

- C ABI version 3 (`RACHIS_ABI_VERSION` 3, `librachis.so.3` / `librachis.3.dylib`):
  - `rachis_timeline_query` and `rachis_timeline_wait_for` (`RACHIS_TIMELINE_STATUS_*`).
  - `rachis_queue_timestamp_valid_bits` and `rachis_queue_calibrate_timestamps` (`rachis_timestamp_calibration`, `RACHIS_CPU_CLOCK_*`).
  - `rachis_device_memory_budget` (`rachis_memory_budget`).
- `QueueClockCalibration` adds `cpuClock` and `maxDeviationNanoseconds` (Metal reports `mach_absolute_time` ticks); Vulkan enables `VK_KHR_calibrated_timestamps` and returns `ErrorCode::unsupported` when calibration is unavailable.
- `MemoryBudgetFeature::driverReported` marks driver-reported budgets; Metal `queryMemoryBudgets` avoids copying an allocation snapshot.
- Vulkan: `createSwapchain` uses the surface's current extent on fixed-extent
  surfaces and creates a suspended swapchain on zero extent.
- Vulkan: `present` suspends minimized or zero-extent swapchains so
  `resizeSwapchain` recreates them on restore.

## 0.2.0

- The C ABI is at `RACHIS_ABI_VERSION` 2, and the shared library is
  `librachis.so.2` and `librachis.2.dylib`. Modules built against version 1
  must be rebuilt. [C ABI](docs/c-abi.md) describes what version 2 adds:
  - `rachis_buffer_map` and `rachis_buffer_unmap`, with
    `rachis_buffer_flush_mapped_ranges` and
    `rachis_buffer_invalidate_mapped_ranges` for memory that is not host
    coherent. A mapped pointer needs no device lock and stays valid until the
    buffer is unmapped, also after device loss.
  - Vertex buffer layouts and `strip_index_format` in
    `rachis_graphics_pipeline_desc`, and `vertex_input_locations` in
    `rachis_shader_module_desc`.
  - `rachis_command_bind_vertex_buffers`, `rachis_command_bind_index_buffer`,
    and `rachis_command_draw_indexed`.
  - `rachis_device_query_capabilities`, which reports unified memory,
    persistent mapping, mapped-memory coherence, and the vertex-input limits.
- Mapped buffers now follow the same rules on every backend:
  - On Metal, `destroyBuffer` fails with `ErrorCode::invalidState` while the
    buffer is mapped, and `flushMappedMemoryRanges` and
    `invalidateMappedMemoryRanges` check the buffer's memory type and that
    every range lies inside the mapping, as Direct3D 12 and Vulkan already do.
  - On Vulkan and Metal, an `unmapBuffer` range must lie inside the mapping, as
    on Direct3D 12. Vulkan flushes only the mapped range when it unmaps the
    whole buffer.
  - On Direct3D 12 and Metal, `flushMappedMemoryRanges` and
    `invalidateMappedMemoryRanges` return `ErrorCode::deviceLost` on a lost
    device, as on Vulkan.
  - On Vulkan, `unmapBuffer` on a lost device skips the flush, so it cannot
    fail and leave a buffer that can never be destroyed.

## 0.1.0

First release.

- C++23 API over Direct3D 12 (Windows 11 x64), Vulkan 1.3 (Windows 11 x64 and
  Linux x64), and Metal 4 (macOS 26 or later on Apple silicon).
- A C11 ABI in `rachis.h`, starting at `RACHIS_ABI_VERSION` 1, so separately
  compiled modules can share one device.
- CMake package `Rachis` with the `Rachis::RHI` and `Rachis::C` targets.
- `rachis_add_shader` in the package, which compiles an HLSL entry point for
  every backend in the package and embeds the bytecode in a header, and the
  `Rachis::ShaderBinaryTool` it uses to embed the bytecode and to package
  Metal shaders.
- `rachis_add_shader` also compiles Slang, with `slangc` on every backend, and
  GLSL, with `glslangValidator` for Vulkan only. `LANGUAGE HLSL`, `SLANG`, or
  `GLSL` picks the language, which otherwise comes from the source's extension;
  a source with any other extension now needs `LANGUAGE`. A GLSL shader's
  `REFLECT` interface comes from its SPIR-V, through the new
  `RachisShaderBinaryTool reflect-interface --spirv-reflection` option.
  [Using](docs/using.md#shader-languages) lists the rules for each language.
- A `StructuredBuffer` or `ByteAddressBuffer` in an HLSL `t` register is a
  `readOnlyStorageBuffer` binding on every backend, including Vulkan with the
  `dxc` SPIR-V that `rachis_add_shader` cooks. A shader interface that declared
  `storageBuffer` for such a binding to pass the Vulkan check is now rejected
  with `ErrorCode::invalidArgument`; declare `readOnlyStorageBuffer`, as
  Direct3D 12 and Metal already require.
- HLSL matrices in constant buffers, push constants, and structured buffers
  work on Vulkan with the `dxc` SPIR-V that `rachis_add_shader` cooks. The
  Vulkan backend accepts the `RowMajor` decoration that `dxc` writes for HLSL's
  default `column_major` packing instead of rejecting the module, and sizes a
  push-constant block by each matrix's decoration. [Using](docs/using.md#shaders)
  describes the layout of a matrix on each backend.
- `SV_VertexID` and `SV_InstanceID` count from zero in every draw on every
  backend, as on Direct3D 12, in shaders that `rachis_add_shader` and
  `RachisShaderBinaryTool cook-metallib` cook. `firstVertex`, `baseVertex`, and
  `firstInstance` stay out of them, in direct and indirect draws.
  [Using](docs/using.md#shaders) explains.
- Compute and offscreen triangle examples in [`examples/`](examples).
- A `nix develop` shell for Linux and macOS. See [Building](docs/building.md).

Until 1.0.0, the C++ API can change between minor versions. The C ABI changes
only together with its version number.
