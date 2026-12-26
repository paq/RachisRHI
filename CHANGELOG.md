# Changelog

## 0.9.0

- C ABI version 9 (`RACHIS_ABI_VERSION` 9, `librachis.so.9` / `librachis.9.dylib`):
  - Multisampled texture bindings and format queries: `RACHIS_BINDING_MULTISAMPLED_TEXTURE` and `RACHIS_FORMAT_FEATURE_MULTISAMPLE_LOAD`.
  - Mipmap generation and sampler anisotropy: `rachis_command_generate_mipmaps` (`rachis_texture_mipmap_desc`), `rachis_sampler_desc::max_anisotropy`, and `rachis_device_capabilities::max_sampler_anisotropy`.
  - Optional Vulkan 1.4 features: synchronous host texture upload and readback (`rachis_texture_create_with_data`, `rachis_texture_read_data`, `RACHIS_HOST_IMAGE_MEMORY_*`), 8-bit indices and strip restart (`RACHIS_INDEX_FORMAT_UINT8`, `RACHIS_STRIP_INDEX_UINT8`), line rasterization and stipple controls (`RACHIS_LINE_RASTERIZATION_*`, `line_rasterization_mode`, `line_stipple_*` on `rachis_graphics_pipeline_desc`), and device capability flags (`index_type_uint8`, `host_image_copy`, `rectangular_lines`, `bresenham_lines`, `smooth_lines`, `stippled_*_lines`, `shader_subgroup_rotate`, `shader_subgroup_rotate_clustered`, `shader_float_controls2`, `shader_expect_assume`).
- Multisampled texture bindings: `BindingType::multisampledTexture` and `ShaderResourceType::multisampledTexture` bind sampled views of multisampled textures for per-sample loads (`Texture2DMS` / `Texture2DMSArray`, Metal `texture2d_ms` / `texture2d_ms_array`, SPIR-V sampled images with `MS = 1`) on Direct3D 12, Vulkan, and Metal. Shader reflection, generated binding layouts, and pipeline validation keep them apart from `sampledTexture`, and binding sets reject a view whose sample count does not match its entry. `FormatFeature::multisampleLoad` reports the formats that support sampled multisampled textures, and Metal and Vulkan reject cube, 3D, and storage views of multisampled textures as Direct3D 12 already did.
- Vulkan 1.4 negotiation, optional features, and shader cooking:
  - Negotiate Vulkan 1.4 core features (`maintenance5`, `dynamicRenderingLocalRead`, and `maintenance6` via `vkCmdBindDescriptorSets2` / `vkCmdPushConstants2` with replay-safe arguments) while falling back automatically to Vulkan 1.3.
  - Expose optional Vulkan 1.4 features in the C++ API: synchronous host texture upload and readback (`Device::createTextureWithData`, `Device::readTextureData`, `HostImageMemory::deviceLocal` / `hostCached`, packed mip arrays, and staged readback for device-local images), `IndexFormat::uint8` (with `0xFF` strip restart), per-instance vertex divisors (`instanceStepRate > 1`), line rasterization and stipple state (`LineRasterizationMode`, `LineRasterizationState`), and shader capability flags (`shaderSubgroupRotate`, `shaderSubgroupRotateClustered`, `shaderFloatControls2`, `shaderExpectAssume`).
  - Selectable SPIR-V cooking target via `RACHIS_SHADER_SPIRV_ENVIRONMENT` (`vulkan1.3` default or `vulkan1.4`, reflected in `spirv-val` validation and shader artifact keys).
- Interop, presentation, backend fixes, and formal verification:
  - **Vulkan / Direct3D 12 interop & Linux WSI:** reuse imported Direct3D 12 fences across overlapping waits, order Vulkan interop readbacks and bidirectional payload transfers on import-only drivers, reject closed DMA-BUFs, drain outstanding swapchain acquire waits, select byte-addressable RGBA8/BGRA8 formats for Linux WSI pixel checks, and add isolated Weston Wayland presentation testing.
  - **Tests & Lean proofs:** expand explicit vertex-input and attachmentless pipeline coverage, update compressed array-layer view and Metal strip-restart / minimize-restore tests, and add Lean 4 proofs for minimal timeline wait counts, host completion queries, and observation models.

## 0.8.0

- C ABI version 8 (`RACHIS_ABI_VERSION` 8, `librachis.so.8` / `librachis.8.dylib`):
  - Runtime shader modules and specialization: `RACHIS_SHADER_CODE_SPIRV`, `RACHIS_SHADER_CODE_METAL_SOURCE`, `reflect_interface`, `metal_source_bindings`, `metal_push_constant_buffer_index`, Metal source stage linkage metadata, module and pipeline `specialization_constants` (`RACHIS_SPECIALIZATION_*`), and `rachis_shader_module_get_interface` (including `bindings` and `vertex_input_locations`).
  - Pre-device instances and adapter enumeration: `rachis_instance_create`, `rachis_instance_destroy`, `rachis_instance_surface_create`, `rachis_instance_surface_destroy`, `rachis_instance_enumerate_adapters`, `rachis_instance_device_create`, `rachis_device_attach_surface`, and `rachis_enumerate_adapters`.
  - Temporal upscaling (DLSS): `rachis_upscaler_query_render_sizes`, `rachis_upscaler_create`, `rachis_command_upscale`, `rachis_upscaler_destroy`, and DLSS device configuration/capability fields.
  - Rendering, commands, leases, and binding parity: `rachis_command_clear_texture`, `rachis_command_resolve_texture`, `rachis_command_set_blend_constants`, `rachis_command_submit_with_waits`, `rachis_buffer_lease_acquire` / `rachis_buffer_lease_release`, pass-end `resolve_view` / `resolve_mode` / `resolve_aspect`, immutable samplers (`immutable_sampler_count` / `immutable_samplers`), uniform/storage texel buffers, combined texture-sampler bindings, and color input attachments.
  - Release the C handle table lock during driver object creation and WSI calls to reduce contention.
- Runtime shader modules and per-pipeline specialization constants across all backends (`ShaderModuleDesc::codeFormat`, `reflectInterface`, `metalSource`, and `specializationConstants` on `ComputePipelineDesc` and `GraphicsPipelineDesc`):
  - **Vulkan:** runtime SPIR-V and interface reflection, format-checked module/pipeline specialization constants, rejecting overrides that reshape workgroup or array sizes.
  - **Metal:** SPIRV-Cross translation of runtime SPIR-V to MSL and runtime MSL compilation via `newLibraryWithSource`, dense argument-table slot assignment for sparse bindings, per-pipeline `MTLFunctionConstantValues` (including compute workgroup dimensions), `DrawIndex`, variable descriptor arrays, combined samplers, framebuffer-fetch subpass inputs, task/mesh shaders, and ray queries.
  - **Direct3D 12:** SPIRV-Cross translation of runtime SPIR-V to HLSL and compilation to DXIL via dynamically loaded `dxcompiler.dll` (with per-module DXIL caching for pipeline specialization overrides), plus `ShaderLibrary` variant lookup for pipeline specialization overrides on cooked DXIL modules.
- Pipeline, binding, and shader-interface improvements:
  - Pipelines accept supersets of what their shaders declare on every backend (push-constant ranges/bytes/stages and unused vertex attributes), while retaining strict `ShaderInterfaceDesc::vertexInputLocations` checks and zero-stride vertex buffer layouts (`stride == 0`).
  - Preserve graphics input and descriptor bindings across pipeline selection and equivalent binding set layouts; keep descriptor arrays at a single logical binding; ignore unused per-stage pipeline specialization constants; reconcile generated interfaces with compiled shader resources, reflect grouped SPIR-V decorations and arrayed built-ins, reject row-major matrices in generated buffer layouts, and fix `rachis_add_shader(... REFLECT)` for Vulkan entry points without push-constant reads.
- Cross-backend rendering, resource, and interop additions:
  - Pre-device `Instance` creation and surface-aware adapter selection (`createInstance`, `Instance::createSurface`, `Instance::enumerateAdapters`, `Instance::createDevice`, `Device::attachSurface`).
  - Opt-in NVIDIA DLSS temporal upscaling (`UpscalerHandle`, `queryUpscalerRenderSizes`, `createUpscaler`, `upscale`, `destroyUpscaler`) on Direct3D 12 and Vulkan with a SHA-256-pinned SDK build option.
  - New binding types and resource features: layout-owned `immutableSamplers`, `BindingType::uniformTexelBuffer` / `storageTexelBuffer`, `BindingType::combinedTextureSampler`, `BindingType::inputAttachment` (color subpass input reads across Vulkan, Metal, and Direct3D 12), opt-in GPU buffer device addresses, write-only storage textures, and `std::hash<rachis::Handle<Tag>>`.
  - Rendering and format capabilities: pass-end multisample resolves (`resolveView` / `resolveMode` / `resolveAspect`), attachmentless rasterization (`AttachmentlessRenderingDesc`) and depth clamp, sampled MSAA color and depth attachments, out-of-pass texture clears (`clearTexture`), memoryless attachments, standalone stencil attachments and one-byte transfers, packed/normalized mobile color formats, declared same-size color and Vulkan BC block views, aligned cube/cube-array and single-layer array views, explicit cube backing, HDR presentation formats, and CPU-readable fenced timestamp query pools (`TimestampQueryPoolDesc::cpuReadable`).
  - Cross-API and Linux external handle sharing: Direct3D 12 ↔ Vulkan resource/fence sharing (`SharedHandleType::windowsD3D12`), Linux POSIX FD queue timelines (`SharedHandleType::posixFd`), and dedicated Vulkan DMA-BUF sharing (`SharedHandleType::dmaBuf`).
- Backend optimizations and fixes:
  - **Direct3D 12:** stored SPIR-V subpass inputs, D32 shader resolve path for pass attachments, reduced command-recording lock and validation overhead without heap-allocating recording scratch, in-place idle sampler updates, native sparse tile updates on the requested queue, and sampler feedback validation against descriptor deltas.
  - **Metal:** native acceleration structures for runtime SPIR-V ray queries, in-encoder attachment rectangle clears, reduced recording lock contention with command-owned argument/residency state, preserved deferred barriers until consumer stages, stage-aware vertex buffer slot allocation, honored requested drawable counts across creation and resize, ordered GPU timestamp comparisons, and prompt drawable release after queue operations.
  - **Vulkan:** Linux WSI display timing (`VK_EXT_present_timing` and `VK_GOOGLE_display_timing`), optimal layouts for sampled attachments, cached mipmap descriptor sets and depth resolve views, fixed shading-rate pass discard preservation (`fixedShadingRateImage`), parallelized cache access, per-command-entry layout/lease tracking, in-place updates for idle descriptor sets, per-image fenced present retirement, independent max buffer size reporting, and expanded TLA+ safety models.
- Docs: reorder the `README.md` API equivalence table by usage frequency and document cube/cube-array views, cross-class binding rules, and per-record indirect draw state.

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
