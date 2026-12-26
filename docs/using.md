# Using RachisRHI

## Contents

- **Setup & basics:** [CMake targets](#cmake-targets) · [Windows runtime DLLs](#windows-runtime-dlls) · [Headers](#headers) · [Creating a device](#creating-a-device) · [Errors](#errors)
- **Shaders & pipelines:** [Shaders](#shaders) ([Runtime shader modules](#runtime-shader-modules), [Optional shader stages](#optional-shader-stages), [Stage inputs and outputs](#stage-inputs-and-outputs)) · [Vertex input](#vertex-input) · [Graphics pipeline limits on Metal](#graphics-pipeline-limits-on-metal) · [Point lists](#point-lists) · [Multiview rendering](#multiview-rendering)
- **Presentation:** [Surfaces](#surfaces)
- **Resources & lifetimes:** [Handles and lifetime](#handles-and-lifetime) · [Texture layouts](#texture-layouts) · [Cube texture views](#cube-texture-views) · [Readback buffers](#readback-buffers) · [Acceleration structures](#acceleration-structures) · [Sharing resources](#sharing-resources)
- **Bindings & barriers:** [Samplers](#samplers) · [Binding pools](#binding-pools) · [Variable-count binding arrays](#variable-count-binding-arrays) · [Direct3D 12 without enhanced barriers](#direct3d-12-without-enhanced-barriers)
- **Execution & operations:** [Threads](#threads) · [Queries](#queries) · [Device loss](#device-loss) · [Diagnostics](#diagnostics) · [Examples](#examples)

---

### Creating a surface before choosing the device

Create an instance with the backend and device defaults. Its surfaces can be used to enumerate adapters that support presentation to the host window. The window must remain valid while its surface or swapchain is in use.

```cpp
auto instance = rachis::createInstance(defaults).value();
auto pending = instance.createSurface(windowSurfaceDesc).value();
auto adapters = instance.enumerateAdapters(&pending).value();
if (adapters.empty()) return;
auto device = instance.createDevice(adapters.front().id).value();
auto surface = device.attachSurface(std::move(pending)).value();
```

Use the returned surface handle for capability queries and swapchain creation. A successful attach transfers surface ownership to the device. A failed attach leaves the instance surface available to retry. The device and pending surface retain their instance.


## Attachmentless rasterization and depth clamp

For a pass that writes storage resources, set `RenderingDesc::attachmentless` to the render width, height, layer count, and sample count. Use a graphics pipeline with empty color targets, an unknown depth format, and the same sample count. Query `DeviceLimits::attachmentlessSampleCounts` before choosing a multisample count. MoltenVK supports single-sample coverage on this path.

Set `GraphicsPipelineDesc::depthClipEnabled` to false to clamp out-of-range depth when `DeviceCapabilities::unclippedDepth` is true. In the C API the corresponding fields are `depth_clamp_enabled` and `unclipped_depth`.

## Write-only storage textures

When a shader only writes a storage texture, check `FormatFeature::storageWrite` and create the texture with `TextureUsage::storageWriteOnly` (`RACHIS_TEXTURE_STORAGE_WRITE_ONLY` in C). Bind a storage view and use the unordered-access layout. Metal can use two-channel formats such as RG32Uint for compressor output this way. Check `storageRead` as well when the shader needs read-write access.

## CPU timestamp readback

Set `TimestampQueryPoolDesc::cpuReadable` when creating a profiling pool. After submitting timestamp writes and waiting for their timeline point, call `device.readQueryResults(pool, firstQuery, queryCount, ticks)` with a span of at least `queryCount` 64-bit integers. Read before resetting or overwriting the slots or resolving them to a GPU buffer. Divide a tick difference by the queue's timestamp frequency to obtain seconds. D3D12 maintains a readback buffer only for pools created with this option.

## C ABI queue waits and resource leases

Pass timeline handles to `rachis_command_submit_with_waits` to order work across queues on the GPU. The caller retains ownership of each wait handle. A buffer lease works anywhere a buffer handle is accepted. Release it with `rachis_buffer_lease_release`. Destroying the original handle retires it immediately and keeps the native buffer alive through its last lease.

Call `rachis_enumerate_adapters` with a null array and zero capacity to get the count for a backend. Initialize each output entry's `struct_size` before the second call. The function writes up to the supplied capacity and returns the total available count.

## CMake targets

An installed Rachis package (`find_package(Rachis 0.9 CONFIG REQUIRED)`) exports the following targets:

| Target | Kind | Purpose |
| --- | --- | --- |
| `Rachis::RHI` | Static library | C++23 core API (`rachis::`) and headers |
| `Rachis::C` | Shared library | `rachis` C11 ABI library ([C ABI guide](c-abi.md)) |
| `Rachis::RHID3D12` | Backend library | Direct3D 12 backend (present when built) |
| `Rachis::RHIVulkan` | Backend library | Vulkan 1.3 / 1.4 backend (present when built) |
| `Rachis::RHIMetal` | Backend library | Metal backend (present when built) |
| `Rachis::ShaderBinaryTool` | Host executable | Shader cooking tool invoked by `rachis_add_shader` |

Minimal C++ consumer configuration:

```cmake
find_package(Rachis 0.9 CONFIG REQUIRED)

add_executable(app main.cpp)
target_compile_features(app PRIVATE cxx_std_23)
target_link_libraries(app PRIVATE Rachis::RHI)
```

Point CMake at the installed prefix during configuration:

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=<prefix>
```

CMake searches `<prefix>/<libdir>/cmake/Rachis` (or an explicit `Rachis_DIR` directory). `<libdir>` is `lib` on Windows, macOS, Debian, and Arch; `lib64` on Fedora, openSUSE, RHEL, and NixOS; or `lib/<multiarch>` under `/usr` on Debian.

### Package discovery, components, and private dependencies

- **Cross-compiled shader tool:** Packages built with `RACHIS_SHADER_BINARY_TOOL` omit `Rachis::ShaderBinaryTool`. Consumers calling `rachis_add_shader` against such a package must set `RACHIS_SHADER_BINARY_TOOL` to a runnable host build of the tool.
- **Bundled internal libraries:** The installed package bundles private copies of `volk` and `D3D12MemoryAllocator` under `<libdir>/Rachis` with no headers or CMake package configs exported, preventing other copies on `CMAKE_PREFIX_PATH` from replacing them (`find_package(Rachis)` only looks up `Threads` for Vulkan). If your own targets also link static `volk` or `D3D12MemoryAllocator` (or define `VMA_IMPLEMENTATION`), embed RachisRHI from source instead of consuming the installed package to avoid duplicate symbols; see [Using the source tree directly](building.md#using-the-source-tree-directly).
- **MSVC multi-configuration linking:** `Rachis::RHI` must link with a matching Debug or Release CRT configuration (mismatching triggers `LNK2038`). A combined prefix built per [Debug and Release in one prefix](building.md#debug-and-release-in-one-prefix) satisfies both (`RelWithDebInfo` and `MinSizeRel` resolve to the Release libraries). `Rachis::C` (`rachis.dll`) is configuration-independent.
- **Backend detection and components:** Enabled backends are exposed as boolean target properties on `Rachis::RHI`: `RACHIS_ENABLE_D3D12`, `RACHIS_ENABLE_VULKAN`, and `RACHIS_ENABLE_METAL`. Package components drop the `Rachis::` prefix and report `Rachis_<component>_FOUND`:
  - `find_package(Rachis 0.9 CONFIG REQUIRED COMPONENTS RHI RHIVulkan)` fails configuration if the Vulkan backend is absent.
  - Passing components under `OPTIONAL_COMPONENTS` leaves `Rachis_<component>_FOUND` for conditional checks without failing configure.
- **C ABI consumers:** Link `Rachis::C` instead of `Rachis::RHI`; no C++ toolchain or standard library linkage is required by the caller. On Windows, deploy `rachis.dll` alongside the executable. See [`tests/package/consumer`](../tests/package/consumer) for a complete package consumer example.

### Windows runtime DLLs

> [!IMPORTANT]
> When RachisRHI is built with Direct3D 12 and `RACHIS_ENABLE_DEBUG_MARKERS` enabled (the default), every executable linking `Rachis::RHI` or `Rachis::C` loads `WinPixEventRuntime.dll` at process startup—even if debug markers are never called or the application selects Vulkan at runtime. Executables linking `Rachis::C` also load `rachis.dll`. Both DLLs live in `<prefix>/bin`; missing either fails launch with `STATUS_DLL_NOT_FOUND` (`0xC0000135`). Building with `-DRACHIS_ENABLE_DEBUG_MARKERS=OFF` removes the `WinPixEventRuntime.dll` dependency.

For a single executable, copy runtime DLLs post-build and install them alongside the binary:

```cmake
if(WIN32)
    add_custom_command(TARGET app POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy -t "$<TARGET_FILE_DIR:app>" $<TARGET_RUNTIME_DLLS:app>
        COMMAND_EXPAND_LISTS)

    install(FILES $<TARGET_RUNTIME_DLLS:app> TYPE BIN)
endif()
```

Use `copy -t <dir>` rather than `copy_if_different $<TARGET_RUNTIME_DLLS:app> <dir>`: `copy -t` succeeds even when `$<TARGET_RUNTIME_DLLS:app>` expands to empty (for instance, when linking `Rachis::RHI` without D3D12 or debug markers), whereas `copy_if_different` errors on an empty file list.

When multiple executables share one output directory in a single build, avoid parallel post-build copy races by dedicating one custom target with `copy_if_different` (which skips rewriting loaded DLLs already on disk) ordered before the executables link. [`tests/package/consumer/CMakeLists.txt`](../tests/package/consumer/CMakeLists.txt) illustrates this pattern: its list is guaranteed non-empty because it links `Rachis::C` (`rachis.dll`), and it declares an explicit dependency on `Rachis::C` so `$<TARGET_RUNTIME_DLLS>` waits for `rachis.dll` when built via `add_subdirectory`.

---

## Headers

All public headers live under `Rachis/`, and C++ symbols live in namespace `rachis::`:

| Area | Headers |
| --- | --- |
| Core device, errors, handles | `Device.h`, `Error.h`, `Handle.h`, `Diagnostics.h` |
| Resources, samplers, bindings | `Resource.h`, `Sampler.h`, `Binding.h` |
| Commands, rendering, pipelines | `Command.h`, `Rendering.h`, `Pipeline.h` |
| Presentation, queries, ray tracing, interop | `Presentation.h`, `Query.h`, `AccelerationStructure.h`, `Interop.h` |
| C11 ABI | `rachis.h` |

---

## Creating a device

On Vulkan, `maxBufferSize` reports the maximum size of one buffer. When the Vulkan 1.3 property is unavailable, Rachis reports the storage-buffer range as a conservative fallback. `maxStorageBufferBindingSize` limits the range accessible through one storage-buffer binding.

```cpp
#include <Rachis/Device.h>

#include <cstdio>
#include <utility>

int main()
{
    rachis::DeviceDesc desc{};
#ifndef NDEBUG
    desc.validation = rachis::ValidationLevel::standard;
#endif

    auto deviceResult = rachis::createDevice(desc);
    if (!deviceResult)
    {
        std::fprintf(stderr, "createDevice failed: %s\n", deviceResult.error().message.c_str());
        return 1;
    }

    rachis::Device device = std::move(*deviceResult);
    (void)device;
    return 0;
}
```

Key `DeviceDesc` selection and validation rules:

- **Default backend:** `defaultHostBackend()` selects `Backend::d3d12` on Windows, `Backend::metal` on macOS, and `Backend::vulkan` elsewhere. Override `desc.backend` to target another built-in backend. If the requested backend was not compiled in or lacks host support, `createDevice` returns `ErrorCode::backendUnavailable`.
- **Adapter selection:** `adapterId` takes precedence over `adapterPreference` (`highPerformance`, `minimumPower`, `warp`). When `adapterPreference` is `highPerformance` or `minimumPower`, specifying `adapterId` opens that exact adapter—including software WARP, which `enumerateAdapters(Backend::d3d12)` reports with `AdapterType::software`. Setting `adapterPreference = AdapterPreference::warp` is Direct3D 12-only and requires any provided `adapterId` to refer to WARP. Unknown IDs fail with `ErrorCode::adapterNotFound`. Without an `adapterId`, `highPerformance` and `minimumPower` pick only hardware adapters: on Direct3D 12 they skip adapters that DXGI flags as software and the Microsoft Basic Render Driver (vendor `0x1414`, device `0x8c`), which Windows exposes on machines without a GPU driver, such as virtual machines, even when DXGI does not flag it as software. Use `AdapterPreference::warp` for software rendering there.
- **Validation levels:** Validation defaults to `ValidationLevel::disabled`:
  - `standard`: enables the Direct3D 12 debug layer, Vulkan validation layer (`VK_LAYER_KHRONOS_validation`), or Metal `MTLLogState` shader logging.
  - `gpu`: adds Direct3D 12 GPU-based validation, Vulkan GPU-assisted validation, and Metal debug log level. Metal API and shader validation (`MTL_DEBUG_LAYER`, `MTL_SHADER_VALIDATION`) remain external runtime environment variables.
  - Missing validation layers/tools are silently skipped unless `requireValidation = true`.

---

## Errors

RachisRHI does not throw exceptions across its public API. Operations return either `rachis::Result<T>` (`std::expected<T, rachis::Error>`) or `rachis::Status` (`Result<void>`).

Each `rachis::Error` carries:
- `code`: portable `rachis::ErrorCode`
- `nativeCode`: backend-specific HRESULT, `VkResult`, or OS/driver status (`std::int64_t`)
- `message`: diagnostic `std::string` describing the failure

---

## Shaders

RachisRHI consumes precompiled shader bytecode—DXIL for Direct3D 12, SPIR-V for Vulkan, and packed Metal libraries (`.pnms`) for Metal—paired with an explicit `ShaderModuleDesc` or `ShaderLibraryDesc` (`Rachis/Pipeline.h`). It can also create modules from SPIR-V on every backend or Metal Shading Language on Metal at run time (see [Runtime shader modules](#runtime-shader-modules)). The RHI does not compile user HLSL/Slang source directly at runtime and enforces these interface rules at module/library creation:

- Generated Vulkan interfaces take their active descriptors, vertex locations, and workgroup dimensions from the compiled SPIR-V entry point. Source reflection supplies the names for surviving bindings and data structures. Direct3D 12 checks active DXIL resource registers, spaces, counts, and types when it creates a module or selects a library specialization.
- **SPIR-V structural checks:** Submitted SPIR-V must be valid (`spirv-val`). Before accepting a module or library, Vulkan inspects function boundaries, entry points, declared shader interfaces, and defined targets of entry points, execution modes, calls, names, and decorations—rejecting truncated modules or missing referenced definitions without re-implementing a full validator.
- **Vertex attribute locations:** `vertexInputLocations` must list every input location consumed by a vertex shader (`float4x4 world : TEXCOORD1` spans locations `1..4`; `float4 weights[2] : TEXCOORD1` spans `1..2`), and every location must be `< rachis::maxVertexAttributes` (`16`). Vulkan assigns vertex attribute locations strictly according to SPIR-V rules and rejects inputs exceeding the limit or struct-typed vertex inputs. Every backend checks the list against the bytecode in the same way: it must include every input the compiled shader reads, which is every `TEXCOORDn` input the DXIL input signature reads on Direct3D 12, every input of the SPIR-V entry point on Vulkan, and every active attribute of the `MTLFunction` (`vertexAttributes`) on Metal. A list that omits one fails with `ErrorCode::invalidArgument`. Compilers may remove an input the shader never reads, so the list may also name such inputs.
- **Push constants:** `pushConstants` declares the push-constant bytes the stage reads. With `REFLECT`, an entry point that reads no push constants declares none, even when another entry point in the same source file reads a push-constant block.
- **Specialization constants:** Only 32-bit scalar `SpecializationConstant` entries (`boolean`, `signedInt32`, `unsignedInt32`, `float32`) are supported. Vulkan rejects 8-bit, 16-bit, or 64-bit specialization entries with `ErrorCode::invalidArgument`; omit an entry to keep its shader default.
- **Packed Metal libraries:** `.pnms` blobs combine `.metallib` bytecode with Metal reflection metadata and are produced exclusively by `RachisShaderBinaryTool`.

**Modules are strict; pipelines accept supersets.** A shader module's contract is the same on every backend: its `ShaderModuleDesc` must describe what the bytecode uses, and `createShaderModule` rejects a description that omits something the bytecode reads instead of deriving the interface from the bytecode (unless `reflectInterface` is explicitly requested on SPIR-V). Pipeline creation then checks the pipeline against those declared interfaces, and on every backend it accepts more than the shaders declare:

- **Push constants:** the pipeline layout must make every push-constant byte a stage declares visible to that stage. It may also hold ranges, bytes, or stages that no shader declares, as in Vulkan.
- **Vertex attributes:** the vertex layout must provide every location in the vertex shader's `vertexInputLocations`. Attributes at other locations are ignored.
- **Bindings:** the binding layouts must hold every binding a shader declares, and may hold more.
- **Stage outputs:** a stage may write outputs the next stage does not read (see [Stage inputs and outputs](#stage-inputs-and-outputs)).

Anything a shader declares but the pipeline does not provide fails pipeline creation with `ErrorCode::validationError`.

### Runtime shader modules

Set `ShaderModuleDesc::codeFormat` to create shader modules from SPIR-V or Metal Shading Language at run time:

| `codeFormat` | `bytecode` holds | Vulkan | Metal | Direct3D 12 |
| --- | --- | --- | --- | --- |
| `native` (default) | DXIL, SPIR-V, or a `.pnms` packed library | yes | yes | yes |
| `spirv` | SPIR-V words | used as is | translated to Metal Shading Language with SPIRV-Cross | translated to HLSL with SPIRV-Cross and compiled to DXIL via dynamically loaded `dxcompiler.dll` |
| `metalSource` | Metal Shading Language source (UTF-8) | `ErrorCode::unsupported` | compiled | `ErrorCode::unsupported` |

**Deriving the interface.** Set `reflectInterface` and leave `shaderInterface` empty to derive bindings, push constants, vertex input locations, and workgroup size from SPIR-V (`spirv` on Vulkan, Metal, and Direct3D 12; `native` on Vulkan); stage inputs and outputs are retained internally (or validated from the compiled DXIL signatures on Direct3D 12) for graphics stage-linkage validation. `Device::shaderModuleInterface` returns the derived snapshot and `derivePipelineLayout` turns module interfaces into binding layouts:

```cpp
const rachis::ShaderModuleDesc desc{
    .stage = rachis::ShaderStage::compute,
    .bytecode = std::as_bytes(std::span{spirvWords}),
    .codeFormat = rachis::ShaderCodeFormat::spirv,
    .reflectInterface = true,
};
auto shader = device.createShaderModule(desc);
auto interface = device.shaderModuleInterface(*shader);
auto layout = rachis::derivePipelineLayout(std::span{&*interface, 1});
```

Without `reflectInterface`, `createShaderModule` checks the declared `shaderInterface` against the SPIR-V.

On Vulkan, check `DeviceCapabilities::colorInputAttachments` before using a SPIR-V pixel shader with a color subpass input. Create a single-sample 2D texture with `TextureUsage::renderTarget | TextureUsage::inputAttachment`. Use its render-target view both as a color attachment and as the binding-set write for `BindingType::inputAttachment`. The shader's `input_attachment_index` selects the color attachment slot. Keep the texture in `TextureLayout::renderTarget` throughout the rendering scope. Later draws can read values written by earlier draws at the same pixel.

**SPIR-V on Metal and Direct3D 12** supports vertex, pixel, and compute shaders with uniform and storage buffers, separate sampled and storage textures, and samplers in sets 0 to 3 with bounded arrays. On mesh-capable Metal devices, SPIR-V task and mesh modules can share a payload and specialize their workgroup dimensions per pipeline. Uniform and storage texel buffers use a buffer created with `BufferUsage::storage`. Set `BufferBinding::texelFormat` on each write and specify the byte offset and byte length of the view. The range must contain whole texels and meet the adapter’s offset alignment. On Metal devices that report `DeviceCapabilities::rayQuery`, build a bottom-level structure from geometry, build a top-level structure from its CPU-provided instances, and bind the top-level handle to the shader. Scalar, bounded-array, and variable-count acceleration-structure bindings support versioned binding-set updates. An acceleration-structure layout entry with `BindingFlag::updateAfterBind` returns `ErrorCode::unsupported`. Auxiliary Metal buffers (such as runtime-array `.length()`) fail with `ErrorCode::unsupported`. Direct3D 12 supports bounded combined image samplers. Unbounded arrays and runtime SPIR-V `DrawIndex` are unsupported on Direct3D 12. Metal maps separate unbounded buffer, texture and sampler arrays to one argument-buffer slot per array. Use a variable-count binding and supply the descriptor count at set creation. Unbounded combined image samplers remain unsupported. Metal maps a vertex shader’s scalar `DrawIndex` builtin to the per-draw constant buffer, including for multi-record indirect draws. On Metal and Direct3D 12, runtime reflection splits each combined image sampler into a sampled texture at its SPIR-V binding and a sampler at that binding XOR `0x80000000`, in the same set and with the same array length. A layout can expose both entries separately or declare a single `BindingType::combinedTextureSampler` at the original binding. Write `CombinedTextureSampler{view, sampler}` to a combined entry, or write only the view when the layout supplies immutable samplers. Vulkan uses a native combined descriptor for this layout. A collision with an explicit companion binding is rejected. Metal and Direct3D 12 translate fragment subpass inputs into texture reads at the fragment coordinate. Store the previous pass attachment and bind it as a sampled texture in the next scope. On Metal, set `ShaderModuleDesc::metalFramebufferFetch` on a SPIR-V pixel shader to read the current color attachment in the same scope. Its `input_attachment_index` selects the color attachment, and framebuffer fetch requires no binding-set entry for that input. On Direct3D 12, SPIR-V storage buffers translate to `ByteAddressBuffer`/`RWByteAddressBuffer`, so bind them with `structureByteStride = 0` (the default); `dxcompiler.dll` (and `dxil.dll` for signed DXIL on retail drivers) is loaded dynamically from `RACHIS_DXC_DIRECTORY`, beside the executable, or `PATH` only when `codeFormat == ShaderCodeFormat::spirv` is used.

**Metal Shading Language** requires an explicit `shaderInterface` plus `metalSource.bindings` giving each binding's Metal argument-table index (arrays of `count` elements consume `count` consecutive indices), `metalSource.pushConstantBufferIndex` for push constants, and optional `metalSource.stageInterface` for stage-linkage checks. Indices must fit Metal's 31 buffers, 128 textures, and 16 samplers per stage without overlapping; vertex buffers follow the highest buffer index used by the stage.

**Specialization constants.** `ShaderModuleDesc::specializationConstants` sets defaults on `spirv` and `metalSource` modules (and selects precompiled variants from a `ShaderLibrary`); `ComputePipelineDesc::specializationConstants` and `GraphicsPipelineDesc::specializationConstants` override them per pipeline (Vulkan SPIR-V specialization constants, Metal `MTLFunctionConstantValues` on runtime modules, and on Direct3D 12 either cached SPIR-V-to-DXIL recompilation for `spirv` modules or precompiled variant lookup for `ShaderLibrary`-backed modules). Each stage ignores pipeline overrides for IDs it does not declare. Formats must match for IDs it declares. Metal SPIR-V compute pipelines can override workgroup dimensions per pipeline. For portable workgroup dimensions and interface or resource array sizes, set specialization constants on the shader module. Direct non-library DXIL bytecode has no specialization IDs and ignores pipeline overrides. Include specialization values in `PipelineCacheKey` when using a pipeline cache.

### Cooking and reflecting shaders with CMake

`rachis_add_shader` compiles one HLSL, Slang, or GLSL source file at build time for every enabled backend and generates a header under `${CMAKE_CURRENT_BINARY_DIR}` containing embedded bytecode and optional reflection metadata. The target comes first:

```cmake
rachis_add_shader(app
    NAME BlurShader
    SOURCE shaders/Blur.hlsl
    ENTRY blurMain
    STAGE compute
    REFLECT
)
```

Include `"BlurShader.h"` and pass the generated descriptors directly into RachisRHI:

```cpp
#include "BlurShader.h"

namespace blur = rachis_shaders::reflection::BlurShader;

auto shader = device.createShaderModule(blur::moduleDesc(backend, "Blur"));
auto bindingLayout = device.createBindingLayout({
    .entries = blur::bindingLayout(backend, 0),
    .label = "Blur bindings",
});
auto bindingPool = device.createBindingPool({
    .maxBindingSets = 1,
    .sizes = blur::bindingPoolSizes(backend, 0),
});
```

Without `REFLECT`, only raw bytecode arrays are generated (`rachis_shaders::BlurShader(backend)`), and `slangc` is required only for Slang shaders or when building with Metal enabled. Adding `REFLECT` to an HLSL or Slang shader requires `slangc` on **every** backend; a GLSL shader's interface comes from its SPIR-V. `REFLECT` generates `rachis_shaders::reflection::<NAME>` (plus backend sub-namespaces such as `rachis_shaders::reflection::BlurShader::vulkan`) containing:

| Generated member | Description |
| --- | --- |
| `moduleDesc(backend, label)` | Complete `ShaderModuleDesc` pairing bytecode with reflected interface |
| `shaderInterface(backend)` | Reflected `ShaderInterface` (entry point, workgroup size, stage I/O) |
| `bindingLayout(backend, set)` | `BindingLayoutEntry` span for set `set` |
| `bindingPoolSizes(backend, set)` | Required pool counts for set `set` (excludes unbounded binding arrays) |
| `pushConstantRanges(backend)` | Push constant ranges declared by the shader |
| `bindingSetCount(backend)` | Number of descriptor sets referenced |
| `stage`, `entryPoint` | Compile-time stage enum and entry-point name |

`createShaderModule` still cross-checks the supplied `ShaderModuleDesc` against the bytecode and rejects mismatches rather than silently deriving an unverified layout.

Reflected C++ structs are also emitted for every constant buffer, push-constant block, and structured-buffer element type with exact field offsets, padding, and `static_assert` size/offset checks:
- Vectors map to `std::array`, matrices to arrays of columns, and strided arrays to `rachis_shaders::layout::StridedArray` (`sizeof(Sample)` matches element stride).
- D3D12 and Metal buffer layouts are extracted via `slangc`. Vulkan layouts come from the SPIR-V the Vulkan compiler emits: `dxc`'s relaxed `std140`/`std430` for HLSL, Slang's `std140`/`std430` for Slang, and the declared block layouts for GLSL. The same struct can therefore differ between backends and between languages. For Direct3D 12 and Metal, reflecting matrix order requires Python 3 and the compiler library installed alongside `slangc`.
- Limitations: buffer arrays require an explicit element count, arrays of matrices are unsupported, reflected buffer matrices must use `column_major` order, and Vulkan does not accept reflected column-major matrices directly inside buffer blocks.
- Multiple targets in one executable can safely define shaders with the same `NAME`: `rachis_add_shader` scopes definitions into project/target-unique inline namespaces inside `rachis_shaders` and `rachis_shaders::reflection::<NAME>`, while duplicate `NAME`s within the same target fail CMake configure.

### Shader languages

`LANGUAGE HLSL`, `LANGUAGE SLANG`, or `LANGUAGE GLSL` picks the compilers. Without it, the extension of `SOURCE` decides: `.hlsl` is HLSL, `.slang` is Slang, and `.glsl`, `.vert`, `.frag`, and `.comp` are GLSL. Any other extension fails CMake configure until `LANGUAGE` names the language.

| Language | Direct3D 12 | Vulkan | Metal | `REFLECT` reads the interface from |
| --- | --- | --- | --- | --- |
| HLSL | `dxc` DXIL | Vulkan SDK `dxc` SPIR-V | `slangc` + `RachisShaderBinaryTool` | `slangc`, once per backend |
| Slang | `slangc` DXIL | `slangc` SPIR-V | `slangc` + `RachisShaderBinaryTool` | `slangc`, once per backend |
| GLSL | not compiled | `glslangValidator` SPIR-V | not compiled | the SPIR-V `glslangValidator` emits |

- **Slang** follows the HLSL rules below: `register(<class>N, spaceM)` is binding `N` in set `M`, and a push-constant block is `[[vk::push_constant]] ConstantBuffer<T> name : register(b0, space4);`, which Slang accepts on every target without an `#if`. `slangc` reads the dialect from the file extension, so `LANGUAGE SLANG` on a `.hlsl` file compiles that HLSL with `slangc` on every backend. Vulkan builds define `__spirv__=1`, as `dxc` does for HLSL.
- **GLSL** is Vulkan-only. On Direct3D 12 and Metal its bytecode and its reflection are empty, and configuring a GLSL shader against a package without Vulkan fails. The entry function is always `main`; `ENTRY`, which defaults to `main`, names the SPIR-V entry point. `layout(set = M, binding = N)` is binding `N` in set `M`, `layout(push_constant)` declares the push constants, and `layout(location = N) in` is vertex input location `N`. A `readonly buffer` is a `readOnlyStorageBuffer`, and a block holding one runtime array of structs gets a C++ struct for its element, like an HLSL `StructuredBuffer`. `REFLECT` rejects combined image samplers (`sampler2D`); declare a `texture2D` and a `sampler` and combine them with `sampler2D(texture, sampler)` in the shader.
- `gl_VertexIndex` and `gl_InstanceIndex` keep their Vulkan meaning and include `firstVertex`, `baseVertex`, and `firstInstance`, unlike `SV_VertexID` and `SV_InstanceID` in HLSL and Slang shaders (see below).

### Compiler targets, register mapping, and matrix packing

For HLSL:

| Backend | Compiler / tool | Output format | Preprocessor define |
| --- | --- | --- | --- |
| Direct3D 12 | `dxc` (Shader Model 6.0) | DXIL | `RACHIS_D3D12=1` |
| Vulkan | Vulkan SDK `dxc` + `spirv-val` (Vulkan 1.3) | SPIR-V | `RACHIS_VULKAN=1` |
| Metal | `slangc` + `RachisShaderBinaryTool` | `.pnms` packed metallib | `RACHIS_METAL=1` |

Slang and GLSL shaders get the same defines, and their Vulkan SPIR-V is checked with `spirv-val` for Vulkan 1.3 too.

Cooking conventions and cross-backend rules:
- `#include` dependencies are tracked automatically; extra macros can be passed via `DEFINES NAME=VALUE...`. GLSL includes need `#extension GL_GOOGLE_include_directive : require`.
- `STAGE` passes the profile directly to `dxc`, `-stage` to `slangc`, and `-S` to `glslangValidator`, so shaders do not need `[shader(...)]` attributes.
- **Registers & binding slots:** `register(<class>N, spaceM)` maps to binding `N` in set `M`. Binding numbers must be unique across register classes within each set on every backend. For example, a constant buffer at `b0` and a structured buffer at `t0` collide in the same space. Use `t1` and set its layout binding to 1, or place the buffers in different spaces. Push constants use `register(b0, space4)` on Direct3D 12 and `[[vk::push_constant]]` on Vulkan and Metal. D3D12 vertex inputs at location `N` use semantic `TEXCOORDn`.
- **Storage buffer writability:** `t` (`StructuredBuffer`, `ByteAddressBuffer`) maps to `BindingType::readOnlyStorageBuffer`, while `u` (`RWStructuredBuffer`) maps to `BindingType::storageBuffer`. On Vulkan, `createShaderModule` checks `NonWritable` on the SPIR-V variable (Slang) or on every block member (`dxc`).
- Set `BindingLayoutEntry::immutableSamplers` to one sampler handle per array element to bake a fixed sampler binding into the layout. Omit writes to that binding when creating or updating sets. The layout retains its samplers, so their public handles can be destroyed after layout creation. C callers use `immutable_sampler_count` and `immutable_samplers` in ABI 8.
- Metal packs fixed buffer, texture and sampler descriptors into separate native tables. A buffer array at logical binding 0 can share a layout with a different buffer at binding 1. Metal selects vertex buffer slots after the highest native buffer slot used by the vertex shader.
- **Matrix packing:** RachisRHI assumes HLSL's default `column_major` order (do not pass `-Zpr` or `-Zpc`). In constant buffers and push constants, `float3x4` (4 columns of 3 floats) pads every column to 16 bytes (`64` bytes total) on all backends. In structured buffers, `float3x4` is tightly packed (`48` bytes) on Direct3D 12 and Metal, but padded to 16-byte columns (`64` bytes) on Vulkan; `float4x4` and `float4x3` use 16-byte columns on all backends. Explicit `row_major` packs rows contiguously (`dxc` writes SPIR-V `RowMajor` for `column_major` and `ColMajor` for `row_major`, and Vulkan accepts both in push-constant blocks).

### Base vertex, base instance, and cross-compiling

- **Zero-based `SV_VertexID` / `SV_InstanceID`:** In HLSL and Slang shaders, both semantics are zero-based relative to the draw call (`firstVertex`/`baseVertex` and `firstInstance` are excluded, including in indirect draws).
  - Vulkan compiles HLSL with `-fvk-support-nonzero-base-vertex` and `-fvk-support-nonzero-base-instance`, and `slangc` subtracts the same bases from Slang's, emitting SPIR-V `DrawParameters` (requires `shaderDrawParameters`, otherwise `createShaderModule` returns `ErrorCode::unsupported`).
  - Metal: `slangc` subtracts `[[base_instance]]` automatically. When a vertex shader reads `SV_VertexID`, `RachisShaderBinaryTool cook-metallib` emits `.metal` source, subtracts `[[base_vertex]]` from `[[vertex_id]]` (reusing the `SV_StartVertexLocation` parameter's `[[base_vertex]]`), and compiles via `xcrun --sdk macosx metal`. Enable `RACHIS_METAL_EMIT_DEBUG_SOURCE` to inspect the generated `.metallib.metal` beside `.metallib`.
- **Cross-compiling:** When `CMAKE_CROSSCOMPILING` is set, provide `RACHIS_SHADER_BINARY_TOOL` pointing to a host build of `RachisShaderBinaryTool`.

### Cooking manually for C or custom build systems

C ABI callers and custom build pipelines can cook shaders outside `rachis_add_shader` (preserving `<NAME>.<backend>.reflection.json` beside the bytecode when reflection is needed):

- **Vulkan (`dxc`):** Pass `-spirv -fspv-target-env=vulkan1.3 -fvk-support-nonzero-base-vertex -fvk-support-nonzero-base-instance` and validate with `spirv-val`.
- **Slang (`slangc`):** Pass `-profile sm_6_0 -matrix-layout-column-major` with `-target dxil`, or with `-target spirv -fvk-use-entrypoint-name -fvk-b-shift 0 all -fvk-t-shift 0 all -fvk-s-shift 0 all -fvk-u-shift 0 all`, and validate SPIR-V with `spirv-val`.
- **GLSL (`glslangValidator`):** Pass `-V --target-env vulkan1.3 -S <vert|frag|comp>` and validate with `spirv-val`. `RachisShaderBinaryTool reflect-interface --spirv-reflection vulkan=<shader.spv>` generates the interface header from the module.
- **Metal (`RachisShaderBinaryTool cook-metallib`):**

```bash
RachisShaderBinaryTool cook-metallib \
    --slangc <path/to/slangc> \
    --source <shader.hlsl> \
    --entry <entryPoint> \
    --stage <vertex|pixel|compute|...> \
    --output <shader.metallib> \
    --pnms <shader.pnms> \
    --json <shader.metal.reflection.json> \
    [--define KEY=VALUE ...] \
    [--no-warnings-as-errors] \
    [--depfile <shader.d>]
```

### Optional shader stages

On Vulkan, binding visibility masks, push-constant stage masks, and pipeline barriers ignore unsupported optional shader stages as long as at least one supported stage remains (`ShaderStage::all` and `ShaderStage::allGraphics` always work). Passing a stage mask containing **only** unsupported stages fails with `ErrorCode::unsupported`.

Similarly, barriers whose `stagesBefore` or `stagesAfter` mask contains no supported stage (or whose `Access` flags belong exclusively to unsupported stages) return `ErrorCode::unsupported`. Specifically on Vulkan:
- `streamOutput` and `accelerationStructureCopy` are rejected as unsupported when targeted exclusively.
- `conditionalExecution` requires `DeviceCapabilities::conditionalExecution` (`VK_EXT_conditional_rendering`).
- `Access::shadingRateSource` requires `DeviceCapabilities::variableRateShadingTier2`.

### Stage inputs and outputs

Graphics pipeline creation validates pixel shader inputs against the last enabled pre-rasterization stage (`geometry` > `domain` > `mesh` or `vertex`) using bytecode signatures across all backends and the C ABI:

- Every pixel input location and component type must be produced by the preceding stage (`SV_*` system values are excluded; arrays and matrices count as one location per element or column; 64-bit scalars consume two locations). Reading fewer vector components or leaving upstream outputs unused is valid; mismatches fail with `ErrorCode::validationError`.
- HLSL assigns locations in declaration order unless `[[vk::location(N)]]` overrides them on Vulkan (`[[vk::location]]` has no effect on DXIL/Metal). Matrices occupy one register per row in DXIL/Metal versus SPIR-V conventions unless decomposed consistently.
- Metal additionally checks exact semantic names and exact scalar/vector types across stage boundaries.
- For Direct3D 12 `SV_Position` and custom stage outputs, keep semantic names, types, and declaration order identical between paired stages.

---

Rachis uses a top-left framebuffer origin. Positive clip-space Y maps toward the top of a Rachis viewport on Metal and Vulkan. The Vulkan backend uses a negative native viewport height. SPIR-V authored for a positive-height native Vulkan viewport needs a vertex-position Y inversion when ported to this convention. For Metal runtime translation, set `ShaderModuleDesc::flipMetalSpirvVertexY` (C field `flip_metal_spirv_vertex_y`) on the vertex module if the engine needs that inversion. Leave it disabled for shaders already using the Rachis convention.

## Vertex input

For every vertex attribute format, alignment is $\min(4, \text{formatBytes})$ (`unorm8x2` requires 2-byte alignment; all other vertex formats require 4-byte alignment):

- `VertexAttribute::offset` must be a multiple of that attribute's alignment.
- `VertexBufferLayout::stride` and `VertexBufferBinding::offset` must be multiples of the maximum alignment required by any attribute in that buffer slot. For example, three `unorm8x2` attributes permit stride `6`, whereas adding a `unorm8x4` attribute increases the required stride and binding offset multiple to `4`.
- A non-zero stride must hold each of the slot's attributes (`offset` plus the format size). A stride of `0` feeds the same values to every vertex and instance, whatever the step mode (`MTLVertexStepFunctionConstant` on Metal, a zero binding stride on Vulkan, and a zero `StrideInBytes` on Direct3D 12); its attributes need only an `offset` within `maxAttributeOffset`. On Metal, a zero-stride attribute must also end within `maxBufferStride` (2048 bytes), because Metal still needs a stride that holds it.

Violations fail with `ErrorCode::invalidArgument`, and `bindVertexBuffers` updates bindings atomically (a failed call leaves prior bindings unchanged).

A graphics pipeline's vertex layout must provide every location in the vertex shader's `vertexInputLocations`, including a declared input the compiler removed because the shader never reads it. It may provide more: attributes at other locations are ignored. A layout missing a declared location fails with `ErrorCode::validationError` on every backend.

---

### Per-record state in indirect draws

All records in an indirect draw use the pipeline, binding sets, vertex and index buffers, and push constants bound when recording the call. GPU-written records supply draw arguments only. Group records by pipeline and material state, bind that state once, and issue one indirect call per group. To vary material data within a group, use `rachisDrawIndex()` from `Rachis/DrawIndex.hlsli` to look up a per-record entry in a shader buffer. That entry can select resources from a bound descriptor array.

## Surfaces

Create a surface by populating `SurfaceDesc` (`Rachis/Presentation.h`):

| `SurfaceKind` | `windowHandle` | `displayHandle` | Notes |
| --- | --- | --- | --- |
| `win32` | `HWND` | Ignored | Windows only |
| `win32Composition` | `HWND` | Ignored | Windows Direct3D 12 only (`CreateSwapChainForComposition`, `PresentMode::fifo` only) |
| `wayland` | `wl_surface*` | `wl_display*` | Both non-null |
| `xcb` | `xcb_window_t` cast via `uintptr_t` (`void*`) | `xcb_connection_t*` | Window ID passed as pointer integer value, **not** `&window` |
| `caMetalLayer` | `CAMetalLayer*` | Hosting `NSView*` or null | Native Metal only; rejected by MoltenVK |

Surface and swapchain lifecycle rules:
- **Ownership & destruction:** RachisRHI does not take ownership of the window, display, or layer; keep native objects alive until `destroySurface` completes. Destroy all swapchains attached to a surface before calling `destroySurface` (`ErrorCode::invalidState` otherwise).
- **One swapchain per native window:** RachisRHI allows at most one active swapchain per `HWND`, `(wl_display*, wl_surface*)`, `(xcb_connection_t*, xcb_window_t)`, or `CAMetalLayer*` within a `Device`. Cross-device swapchains on the same Wayland surface violate the Wayland protocol inside Mesa.
- **Metal drawable count:** Request two or three images independently of FIFO or immediate presentation. The reported image count and frames-in-flight bound reflect the layer’s drawable count. Each acquire leases one drawable.
- **Metal layer & `NSView` handling:** `windowHandle` must be a `CAMetalLayer*`; pass an optional hosting `NSView*` in `displayHandle` to report hidden views and non-visible windows (window state applies after the surface's first present). Occluded or unavailable drawables return `ErrorCode::notReady` on acquire or `PresentStatus::occluded` on present.
- **Metal threads & shared-event limit:** Surface and swapchain calls drain an internal autorelease pool and may run on threads without an active `NSAutoreleasePool`. If the system-wide IOSurface shared-event table is exhausted, `createDevice` returns `ErrorCode::resourceExhausted` until the holding process exits.
- **Surface usage flags:** Query `SurfaceCapabilities::usages` first. On Direct3D 12, requesting `TextureUsage::sampled` with `rgba8UnormSrgb` or `bgra8UnormSrgb` fails with `ErrorCode::unsupported` unless the adapter supports `CastingFullyTypedFormatSupported`.
- **Acquired image & queue rules:**
  - On Vulkan, the `TimelinePoint` passed to `present` must come from a graphics queue and satisfy post-acquire ordering (`ErrorCode::invalidArgument` otherwise).
  - `acquireNextImage` returns `ErrorCode::notReady` on transient timeout, hidden surfaces, or a pending present; `acquireNextImage(swapchain, timeout)` returns `ErrorCode::timeout` when `timeout` expires (`nanoseconds::max()` waits unboundedly, except on Metal when the main thread cannot refresh host view visibility).
  - On Direct3D 12 and Vulkan, only one acquired image may be active at a time (`acquire` -> record/submit -> `present` or `cancelSwapchainImage`); out-of-order calls return `ErrorCode::invalidState`.
  - If Direct3D 12 `present` or `resizeSwapchain` fails, `querySwapchainPresentation` and `querySwapchainFrameTiming` still succeed and let you inspect state before recovering or recreating.
  - On Vulkan, a failed `resizeSwapchain` retires the old swapchain cleanly—call `resizeSwapchain` again to recover or `destroySwapchain` to tear down.
  - On Vulkan, surfaces with a fixed extent (Win32) create swapchains at the surface's current extent rather than the requested size—read the actual dimensions from `AcquiredSwapchainImage`. A zero surface extent at `createSwapchain` or a minimized `present` (`PresentStatus::occluded`) suspends the swapchain (`acquireNextImage` returns `ErrorCode::invalidState`, or `notReady` for the timed overload while minimized) until `resizeSwapchain` recreates it, even if restored to the same size.
  - On Direct3D 12, `resizeSwapchain` fails with `ErrorCode::invalidState` if any C++ swapchain image views or binding sets referencing them are still alive.

---

## Multiview rendering

Set `RenderingDesc::viewMask` (non-zero bitmask) when `DeviceCapabilities::multiviewRendering` is `true` (Metal rejects non-zero `viewMask` with `ErrorCode::unsupported`):

- **Attachment clears differ by backend:** Vulkan clears only the layers selected by `viewMask`, whereas Direct3D 12 clears all attachment layers. Avoid relying on out-of-mask layers keeping prior contents across a multiview clear.
- **Query restrictions on Vulkan:** See [Queries](#queries) for query calls disabled inside multiview scopes on Vulkan.

---

## Point lists

Rasterized point lists render at a fixed **1 px** point size across all backends. On Vulkan without the `maintenance5` feature (core 1.4 or `VK_KHR_maintenance5`), any vertex shader rendered with a point-list topology must declare `[[vk::builtin("PointSize")]] float pointSize : PSIZE;` and assign `1.0`—otherwise pipeline creation fails with `ErrorCode::unsupported`.

---

## Graphics pipeline limits on Metal

- **Primitive restart for indexed strips:** Metal always enables index-buffer primitive restart at `0xFFFF` (`uint16`) / `0xFFFFFFFF` (`uint32`) for triangle and line strips. Any graphics pipeline using a strip topology with `drawIndexed` or `drawIndexedIndirect` must explicitly set `GraphicsPipelineDesc::stripIndexFormat` or Metal pipeline creation fails with `ErrorCode::unsupported` (non-indexed strip draws are unaffected). Both Direct3D 12 and Metal reject an index buffer whose index format disagrees with `stripIndexFormat` (`ErrorCode::invalidArgument`).
- **Sample masks:** Metal rejects `GraphicsPipelineDesc::sampleMask` values that mask out active pipeline samples with `ErrorCode::unsupported`.

---

## Handles and lifetime

All GPU objects are returned as typed generational handles backed by monotonic process-wide slot identities:

- Each C++ handle table has up to 16,777,215 concurrent slots and 65,535 generations per slot. A slot retires after its last generation. The 24-bit owner token distinguishes tables across devices.
- **Automatic retention vs. unretained pools:** By default, submitted command buffers retain referenced resources, views, samplers, pipelines, binding sets, heaps, and query pools until the submission retires on the GPU, so destroying handles right after `submit` is safe. Pools created with `CommandPoolFlag::unretainedResources` (C++ only) skip retention tracking; callers using unretained pools **must** observe GPU completion—via `Device::wait`, `TimelinePointStatus::complete` from `queryTimelinePoint`/timed `wait`, or `completedValue >= point`—before destroying referenced handles (backend-owned internal temporaries remain retained automatically).
- **Texture views:** Keeping a `TextureViewHandle` alive extends the parent texture's native lifetime on Direct3D 12, whereas Vulkan and Metal require destroying all views before `destroyTexture` (`ErrorCode::invalidState` otherwise). Destroy swapchain image views before `resizeSwapchain` or `destroySwapchain` (except `destroySwapchain` after device loss; on Vulkan surviving swapchain views become stale and accept only `destroyTextureView`).

---

## Texture layouts

Texture layout tracking is **always active**, even when `ValidationLevel::disabled` is set:

- **Deterministic validation:** An intra-command-buffer layout mismatch fails that recording call atomically (`ErrorCode::invalidState`). At `submit`, RachisRHI validates the first barrier/access of each command buffer across the batch in order and fails the entire batch atomically (`ErrorCode::invalidState`) on mismatch.
- **Literal portable comparison:** RachisRHI compares logical `TextureLayout` enums directly (`common` != `unorderedAccess`, `copySource`/`copyDestination` != `resolveSource`/`resolveDestination`), matching backend state rather than silently coalescing them.
- **Initial and transition states:**
  - `TextureLayout::undefined` is always valid as `layoutBefore` (discarding prior contents). Newly created textures start in `undefined` (`common` on Direct3D 12 under the hood, `present` for swapchain images), and an acquired swapchain image starts in `AcquiredSwapchainImage::initialLayout`.
  - Copies and resolves require the appropriate layouts on entry and leave subresources in those same layouts.
  - Shared textures imported into another device have unknown external entry layout—only intra-command-buffer transitions are checked until the caller re-establishes known state.
  - `generateMipmaps` transitions the base mip from `baseLayout` and leaves all touched mips in `finalLayout`.
  - `activateTextureAlias` sets all activated subresources to `layoutAfter`.

---

## Transient attachments

Add `TextureUsage::transientAttachment` (`RACHIS_TEXTURE_TRANSIENT_ATTACHMENT` in C) to a single-mip 2D render target or depth/stencil texture. Begin the pass with clear or discard and end with discard for every aspect present. Use a persistent single-sample resolve view to keep the result. Metal uses memoryless storage, Vulkan requests a transient attachment and prefers lazily allocated memory, and D3D12 uses device-local backing.

## Resolving multisampled attachments

Set the attachment’s `resolveView` to a single-sample attachment view with the same format, mip extent, and layer count. Transition both views to the appropriate attachment layout before beginning the pass. Choose a supported `resolveMode` from `queryFormatProperties`. For depth or stencil, select the aspect with `resolveAspect`. The resolved view contains the result after `endRendering`. On Vulkan, an actual mid-pass shading-rate image change stores and reloads the attachments across the split. The final segment honors the requested color, depth, and stencil store operations. Setting `RenderingDesc::fixedShadingRateImage` lets Vulkan encode discard immediately and makes a mid-pass image change return `invalidState`. Use `StoreOperation::discard` when the source samples are no longer needed, or `store` to preserve them.

## Reading multisampled attachments

Check `FormatFeature::multisampleLoad` in `queryFormatProperties` first. It means the format can be created multisampled with `TextureUsage::sampled` at every count in `sampleCounts`. Without it, `createTexture` returns `ErrorCode::unsupported`. Create a single-mip 2D color or depth attachment with `TextureUsage::sampled` and the desired sample count. Create a sampled `texture2D` or `texture2DArray` view; multisampled textures have no cube, 3D, or storage views. Bind the view to a `BindingType::multisampledTexture` entry and transition the corresponding aspect to `TextureLayout::shaderResource` before reading it. Binding sets reject a multisampled view in any other texture entry and a single-sampled view in a `multisampledTexture` entry with `ErrorCode::invalidArgument`. Shader reflection reports `Texture2DMS` and `Texture2DMSArray` (Metal `texture2d_ms` and `texture2d_ms_array`, SPIR-V sampled images with `MS = 1`) as `ShaderResourceType::multisampledTexture`, so a pipeline layout must use `multisampledTexture` for them and `sampledTexture` for single-sampled textures. The shader selects a sample with `Texture2DMS.Load(pixel, sampleIndex)` or `Texture2DMSArray.Load(int3(pixel, layer), sampleIndex)`. Metal's native `read` takes unsigned coordinates. The [multisample load fixture](../tests/shaders/MultisampleLoad.hlsl) shows both paths for the pinned Slang compiler.

---

## Cube texture views

A square, single-sampled 2D texture with a multiple of six array layers supports sampled cube and cube-array views, including depth-aspect views of depth textures. Set `firstArrayLayer` to a multiple of six. A cube view selects six faces in +X, -X, +Y, -Y, +Z, -Z order. A cube-array view selects one or more consecutive cubes. A 1D or 2D view of an array selects one layer at `firstArrayLayer`.

---

## GPU buffer addresses

Check `DeviceCapabilities::bufferDeviceAddress`, include `BufferUsage::deviceAddress` alongside the buffer's access usages, and call `Device::queryBufferDeviceAddress(buffer)` for its 64-bit GPU base address. The address belongs to the device that owns the buffer. Keep the buffer alive and its memory resident until every command using that address completes. Use buffer barriers for its shader reads or writes, including when the shader obtains the address through another buffer.

---

## Readback buffers

Buffers created with `MemoryType::readback` are host-visible once GPU work completes (`Device::wait`):

| Backend | Allowed usages / notes |
| --- | --- |
| Direct3D 12 | Supports only `BufferUsage::copyDestination` |
| Vulkan | Rejects `BufferUsage::storage` with `ErrorCode::unsupported` |
| Metal | Permits `BufferUsage::storage` |

---

## Acceleration structures

Acceleration structures follow a single-build / in-place-update contract:

- **Creation & build order:** An acceleration structure accepts one initial build, out-of-place update, compaction copy, or deserialization, after which only in-place updates are valid. Recording a build marks the target as built—submit the builder's command buffer before submitting any dependent command buffer. Resetting or abandoning a command buffer, or a failed `submit`, rolls back its recorded acceleration-structure state transitions.
- **Direct3D 12 in-place update exclusivity:** Direct3D 12 rejects submitting concurrent command buffers where one records an in-place update of an acceleration structure while another reads the same structure (binding it as a shader resource, building/updating a TLAS referencing it, compacting, serializing, or writing compacted-size / serialization-info queries) with `ErrorCode::invalidState`. Sequential commands within the same command buffer remain valid.
- **Update sizes:** An update's destination (the target itself for an in-place update) must hold the `accelerationStructureSize` that `queryBottomLevelAccelerationStructureBuildSizes` or `queryTopLevelAccelerationStructureBuildSizes` reports for the update's input, even when the source was compacted or deserialized into less memory; a smaller destination fails with `ErrorCode::invalidArgument`. The scratch range must hold the reported `updateScratchSize`, which may be `0`.

---

## Sharing resources

When `DeviceCapabilities::sharedBufferHandles`, `sharedTextureHandles`, and `sharedTimelineHandles` report `true` (Windows NT handles via `createShared*`, `exportShared*`, `importShared*`, `exportTimelinePoint`, and `enqueueSharedTimelineWait`), follow a strict two-step cross-device handoff:

1. Transition the resource to `TextureLayout::common` (for textures), record a release barrier with `OwnershipTransfer::releaseExternal`, `submit`, and call `exportTimelinePoint`.
2. On the importing device, call `enqueueSharedTimelineWait` on the target queue, record an acquire barrier (`OwnershipTransfer::acquireExternal`, `common` -> `common`) before any other use, and then transition to the working layout.

Using an invalid transfer target or releasing from a non-`common` layout returns `ErrorCode::invalidArgument`. For Windows NT handle rules and backend compatibility details, see [Platforms: Shared resources](platforms.md#shared-resources).

`importSharedTexture` requires matching `dimension`, `width`, `height`, `depthOrArrayLayers`, `mipLevels`, `sampleCount`, `format`, `usage`, and unordered `viewFormats`. Direct3D 12 validates descriptors against native allocation properties; Vulkan detects descriptor mismatches across same-process exports (cross-process OS imports cannot detect descriptor mismatches automatically).

---

## Samplers

- Setting `maxAnisotropy > 1` forces `minFilter` and `magFilter` to `FilterMode::linear`.
- `mipFilter` supports `MipmapFilterMode::none`, `nearest`, and `linear`. On Direct3D 12, combining `MipmapFilterMode::nearest` with `maxAnisotropy > 1` requires `AnisoFilterWithPointMipSupported` (`D3D12_FEATURE_DATA_D3D12_OPTIONS19`) and fails with `ErrorCode::unsupported` otherwise.
- `lodBias` must be finite and within `[-maxSamplerLodBias, +maxSamplerLodBias]` (`ErrorCode::invalidArgument` outside range—RachisRHI does not clamp). Hardware bounds are at least `2` on Vulkan, `15.99` on Direct3D 12, and `15.999` on Metal. (In the C ABI, `lodBias` is fixed to `0.0f`.)

---

## Binding pools

`createBindingPool` reserves capacity up to `maxBindingSets` and per-type descriptor `sizes`:

- Calling `updateBindingSet` preserves previous descriptor versions if any active or unobserved-completion command buffer may still reference them (even when recorded from `CommandPoolFlag::unretainedResources` pools), and updates in place once idle. Exhausting pool space returns `ErrorCode::resourceExhausted`; targeting a destroyed pool returns `ErrorCode::invalidState`.
- **Direct3D 12 descriptor heap budgets (`DeviceLimits`):**
  - `maxBindingPoolResourceDescriptors` (`868,928`): reserved up front by `createBindingPool` until the pool and all its sets and retained versions finish and are destroyed.
  - `maxBindingSamplerDescriptors` (`2,048`): shared online sampler heap entries deduplicated by each binding set's ordered `SamplerHandle` sequence and checked at `createBindingSet` / `updateBindingSet`.
  - Two separate `65,536`-descriptor ranges remain unreserved for internal utilities (mipmap generation, depth resolve, sampler feedback clears) and non-root dynamic buffer offsets (`count == 1` `dynamicUniformBuffer` bindings promote directly to root descriptors while root-signature space remains; remaining dynamic buffers allocate per-CB offset tables deduplicated in doubling pages up to `256` descriptors and reclaimed on CB retirement).
  - Vulkan and Metal report `UINT32_MAX` for both limits.

---

## Variable-count binding arrays

Each descriptor array occupies one logical binding number. For example, a texture
array at binding 0 with four elements can sit next to another texture at binding
1. Select an array element with `BindingWrite::arrayElement`. Pool capacity
counts every descriptor. Vulkan uses the logical binding directly and Metal
assigns native slots per shader argument class. D3D12 packs ascending bindings
separately for each register class and set, placing each at the greater of its
logical number and the first free register after the preceding range. For
precompiled DXIL, use those native HLSL registers and declare logical numbers in
the shader interface. Runtime SPIR-V translation applies the mapping automatically.

Declare an unbounded trailing binding with `BindingFlag::variableDescriptorCount` and `unboundedBindingCount`, then supply the concrete allocation size in `BindingSetDesc::variableDescriptorCount`:

- Query `DeviceLimits::maxVariableBufferDescriptors`, `maxVariableSamplerDescriptors`, and `maxVariableResourceDescriptors` before choosing array capacities.
- On Vulkan, pipeline/binding layout limits cap variable array lengths at `3/4` of the backend stage/pipeline limit (or `limit - 1024` when `1/4 > 1024`) minus other descriptors of the same category in that layout (dynamic and read-only storage buffers share the storage-buffer budget; acceleration structure arrays are capped by the stricter AS descriptor limits).
- Exceeding per-type variable limits fails with `ErrorCode::invalidArgument`; combining sets in `createPipelineLayout` beyond cross-set limits fails with `ErrorCode::unsupported`.

---

## Clearing buffers and textures outside rendering

Use `Device::fillBuffer` with a zero pattern to clear a four-byte-aligned range
in a buffer with storage and copy-destination usage. `Device::clearTexture` takes a texture handle,
mip and array-layer range, and a clear value. Record on the graphics queue
outside rendering. Transition the selected subresources to `copyDestination`
with copy-stage destination access. Color textures need copy-destination usage.
Depth/stencil textures also carry their ordinary depth-stencil usage.

Use a float clear for normalized or floating-point color, or the matching signed
or unsigned integer clear for integer color. The transfer clear supports
single-sampled R, RG, RGBA, and BGRA formats with ordinary 8-, 16-, or 32-bit
channels. For depth or stencil, select the aspect in `TextureSubresourceRange`
and supply `depth` in [0, 1] or `stencil` in [0, 255]. Clear both aspects
with two calls. A range on a 3D texture covers every depth slice of each mip.

## Direct3D 12 without enhanced barriers

When `DeviceCapabilities::enhancedBarriers` is `false`, Direct3D 12 falls back to legacy resource transitions with stricter constraints:

| Operation | Legacy fallback behavior (`enhancedBarriers == false`) |
| --- | --- |
| Write-combined buffer barriers | Rejected (`ErrorCode::unsupported`) |
| Combined `common` + `copyDestination` texture barriers | Rejected (`ErrorCode::unsupported`; `depthStencilRead \| depthStencilWrite` in `depthStencilWrite` layout remains valid) |
| Global memory barriers | Only `Access::unorderedAccess` -> `Access::unorderedAccess` allowed; others return `ErrorCode::unsupported` |
| Same-buffer `copyBuffer` | Rejected (`ErrorCode::unsupported`); stage through a second buffer instead (distinct-subresource `copyTexture` within one texture remains valid) |
| `activateBufferAlias` / `activateTextureAlias` | Rejected (`ErrorCode::unsupported`) |
| Cross-queue texture handoff (graphics <-> compute) | Must transition through `TextureLayout::common` + `Access::common` (omitting `common` in favor of `shaderResource` triggers D3D12 debug error `527` / undefined behavior) |

---

## Threads

`Device` methods are thread-safe, subject to explicit caller invariants:

- **Per-command-buffer thread affinity:** At most one thread may record into a given `CommandBuffer` at any time. Debug groups and GPU profile scopes must begin and end on the same thread while open (`ErrorCode::invalidState`).
- **No concurrent destruction or device move:** Never destroy a handle concurrently with another call using it, destroy/move a `Device` while other calls are executing on it, or re-enter `Device` methods from inside `diagnosticCallback`.
- **Mapped memory & synchronization:** Host reads/writes through `mapBuffer` require manual synchronization against GPU timelines. `Device::waitIdle()` drains every queue on the device.
- **Internal serialization characteristics:**
  - Submissions serialize per queue (except shared native Vulkan queues, which serialize together). Swapchain calls serialize per swapchain (and on Vulkan lock the presenting queue during driver present).
  - Vulkan and Metal acquire an internal device lock during `writeBuffer` / `readBuffer` (plus Vulkan resource create/destroy, copies, barriers, `beginRendering`, `queryTextureTransferLayout`, and handle lookups; and all Metal recording calls), and Vulkan copies/barriers serialize across command buffers. Direct3D 12 `writeBuffer` / `readBuffer` lock per buffer instead—on Vulkan/Metal, chunk large CPU transfers or stream via `mapBuffer`.

---

## Queries

- **Scope rules:**
  - Occlusion queries must begin and end inside the same `beginRendering` / `endRendering` scope.
  - Pipeline-statistics and stream-output-statistics queries must begin and end on the same side of any rendering boundary (mismatches return `ErrorCode::invalidState` and leave both the query and rendering scope open).
- **Vulkan multiview restrictions:** Inside a multiview rendering pass (`viewMask` selecting multiple views) on Vulkan, `writeTimestamp`, `beginGpuProfileScope` / `endGpuProfileScope`, `beginOcclusionQuery`, and `beginPipelineStatisticsQuery` fail with `ErrorCode::unsupported`. `RenderingDesc::timestampWrites` works on all backends (Vulkan writes timestamps immediately before and after the render pass).
- **Queue clock calibration:** `calibrateQueueClock` pairs a GPU timestamp with the host monotonic counter named by `cpuClock` (`queryPerformanceCounter` on Windows, `monotonic` on Linux, `machAbsoluteTime` on Metal, `monotonicRaw` on MoltenVK), with `maxDeviationNanoseconds` bounding the sampling gap and `VK_KHR_calibrated_timestamps` / `VK_EXT_calibrated_timestamps` on Vulkan. Convert a GPU timestamp $t$ via $\text{cpuTimestamp} + (t - \text{gpuTimestamp}) \cdot \text{cpuFrequency} / \text{gpuFrequency}$; unsupported queues or Vulkan devices return `ErrorCode::unsupported`.

---

## Device loss

Once a device enters a lost state, recovery is permanent:

- Query `Device::operationalState()` and `Device::deviceLossError()` at any time.
- Resource creation, submissions, `mapBuffer`, `flushMappedMemoryRanges`, `invalidateMappedMemoryRanges`, `writeBuffer`, and `readBuffer` return `ErrorCode::deviceLost` (`completedValue` freezes at its last observed value).
- Cleanup calls (`destroy*`, `unmapBuffer`) continue to succeed (`destroySwapchain` allows tearing down with still-acquired images or live swapchain views; on Vulkan those swapchain views become stale and accept only `destroyTextureView`; normal non-swapchain textures still require destroying their views first).
- Direct3D 12 resource creation calls may be the first place `deviceLost` surfaces; command recording calls that hit driver failures report `ErrorCode::nativeFailure` or `ErrorCode::outOfMemory` until the next `submit` or `wait` latches device loss.
- If an imported Direct3D 12 shared timeline fence returns `UINT64_MAX`, `enqueueSharedTimelineWait` fails with `ErrorCode::invalidState` without marking the importing device lost.

---

## Diagnostics

RachisRHI writes nothing to `stdout`/`stderr` on its own. Attach `DeviceDesc::diagnosticCallback` (and `diagnosticUserData`) to stream backend messages, and poll `Device::diagnosticCounts()` regardless of whether a callback is installed.

> [!WARNING]
> `diagnosticCallback` may fire on backend or validation threads: never re-enter `Device` methods from inside the callback, copy any string data you need before returning, and keep `diagnosticUserData` alive until `~Device()` returns (Vulkan validation reports leaked handles during device teardown).

---

## Examples

Runnable end-to-end programs and smoke tests:

- Compute buffer squaring pipeline: [`examples/compute/main.cpp`](../examples/compute/main.cpp)
- Offscreen triangle rendered to PPM: [`examples/triangle/main.cpp`](../examples/triangle/main.cpp)
- Building and CLI options for all examples: [`examples/README.md`](../examples/README.md)
- Minimal C11 ABI program: [`tests/c_abi/CAbiSmoke.c`](../tests/c_abi/CAbiSmoke.c)

### Temporal upscaling

Request DLSS during device creation and check `Device::capabilities()->dlss`.
Create one `UpscalerHandle` per camera. Its history persists between evaluations.
Set `UpscalerDesc::output` to the display size and select a quality mode. Use
`UpscalerQuality::native` for DLAA at display resolution. Query
`queryUpscalerRenderSizes(quality, output)` for the optimal, minimum, and
maximum render sizes. Recreate the object when its output size or mode changes.

Record `Device::upscale` on the graphics queue outside rendering and conditional
execution. Transition color, depth and motion inputs to `shaderResource`, and
the storage output to `unorderedAccess`, with compute shader access. Supply
single-sampled, single-mip, single-layer 2D textures. Color and output accept
RGBA8 UNORM, RGBA16 float, or RGBA32 float. Depth accepts D16, D32 float or
R32 float, and motion accepts RG16 or RG32 float. Use dedicated views matching
the underlying format. Supply an intermediate output texture for presentation.

`renderX`, `renderY`, and `renderSize` identify the active input region in
texels. Display-resolution motion vectors start at the origin. Jitter is in
render pixels. Motion scale converts velocity values to pixel displacement.
Set positive pre-exposure and request a history reset on camera cuts. Creation
flags describe HDR, reversed depth, the motion-vector resolution, and whether
the motion vectors include jitter. Submit a camera's evaluations in frame order.
After evaluation, bind the next compute or ray-tracing pipeline before use.
Transition the output for its next consumer. Destroy the upscaler when the
camera retires. A recorded command retains its feature through GPU completion.

### Vulkan 1.4 shader cooking

Set `-DRACHIS_SHADER_SPIRV_ENVIRONMENT=vulkan1.4` at CMake configuration time to use the Vulkan 1.4 target for glslang and spirv-val. The default is `vulkan1.3`. Slang emits SPIR-V directly. DXC uses its native 1.4 target when advertised by its help output, otherwise CMake reports the 1.3 compiler target and still validates against 1.4. The artifact key records the validation environment and compiler options separately. Use a compiler that supports the instructions your shader needs. Keep 1.3-compatible variants for devices without the corresponding features.
