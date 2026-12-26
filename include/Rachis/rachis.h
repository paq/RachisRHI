#ifndef RACHIS_C_ABI_H
#define RACHIS_C_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#ifdef RACHIS_C_EXPORTS
#define RACHIS_API __declspec(dllexport)
#else
#define RACHIS_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define RACHIS_API __attribute__((visibility("default")))
#else
#define RACHIS_API
#endif

#ifdef __cplusplus
extern "C"
{
#endif

#define RACHIS_ABI_VERSION 9U
#define RACHIS_ERROR_MESSAGE_CAPACITY 256u
#define RACHIS_MAX_SURFACE_FORMATS 16U
#define RACHIS_MAX_VERTEX_BUFFERS 8U
#define RACHIS_MAX_VERTEX_ATTRIBUTES 16U

#define RACHIS_REMAINING_SUBRESOURCES 0xffffffffu

#define RACHIS_UNBOUNDED_BINDING_COUNT 0xffffffffu

#define RACHIS_WHOLE_SIZE 0xffffffffffffffffull

    typedef struct rachis_instance rachis_instance;
    typedef struct rachis_instance_surface rachis_instance_surface;
    typedef struct rachis_device rachis_device;
    typedef uint64_t rachis_handle;
    typedef uint32_t rachis_status;

    enum
    {
        RACHIS_STATUS_OK = 0,
        RACHIS_STATUS_INVALID_ARGUMENT = 1,
        RACHIS_STATUS_UNSUPPORTED = 2,
        RACHIS_STATUS_BACKEND_UNAVAILABLE = 3,
        RACHIS_STATUS_ADAPTER_NOT_FOUND = 4,
        RACHIS_STATUS_DEVICE_CREATION_FAILED = 5,
        RACHIS_STATUS_RESOURCE_EXHAUSTED = 6,
        RACHIS_STATUS_INVALID_STATE = 7,
        RACHIS_STATUS_DEVICE_LOST = 8,
        RACHIS_STATUS_OUT_OF_MEMORY = 9,
        RACHIS_STATUS_NATIVE_FAILURE = 10,
        RACHIS_STATUS_VALIDATION_ERROR = 11,
        RACHIS_STATUS_PIPELINE_CACHE_MISS = 12,
        RACHIS_STATUS_NOT_READY = 13,
        RACHIS_STATUS_ABI_MISMATCH = 14,
        RACHIS_STATUS_TIMEOUT = 15
    };

    enum
    {
        RACHIS_BACKEND_D3D12 = 0,
        RACHIS_BACKEND_VULKAN = 1,
        RACHIS_BACKEND_METAL = 2
    };
    enum
    {
        RACHIS_ADAPTER_HIGH_PERFORMANCE = 0,
        RACHIS_ADAPTER_MINIMUM_POWER = 1,
        RACHIS_ADAPTER_WARP = 2
    };
    enum
    {
        RACHIS_ADAPTER_TYPE_UNKNOWN = 0,
        RACHIS_ADAPTER_TYPE_INTEGRATED = 1,
        RACHIS_ADAPTER_TYPE_DISCRETE = 2,
        RACHIS_ADAPTER_TYPE_SOFTWARE = 3
    };
    enum
    {
        RACHIS_VALIDATION_DISABLED = 0,
        RACHIS_VALIDATION_STANDARD = 1,
        RACHIS_VALIDATION_GPU = 2
    };

    enum
    {
        RACHIS_DIAGNOSTIC_INFORMATION = 0,
        RACHIS_DIAGNOSTIC_WARNING = 1,
        RACHIS_DIAGNOSTIC_ERROR = 2,
        RACHIS_DIAGNOSTIC_CORRUPTION = 3
    };
    enum
    {
        RACHIS_QUEUE_GRAPHICS = 0,
        RACHIS_QUEUE_COMPUTE = 1,
        RACHIS_QUEUE_COPY = 2
    };
    enum
    {
        RACHIS_MEMORY_DEVICE_LOCAL = 0,
        RACHIS_MEMORY_UPLOAD = 1,
        RACHIS_MEMORY_READBACK = 2
    };
    enum
    {
        RACHIS_BUFFER_COPY_SOURCE = 1U << 0U,
        RACHIS_BUFFER_COPY_DESTINATION = 1U << 1U,
        RACHIS_BUFFER_VERTEX = 1U << 2U,
        RACHIS_BUFFER_INDEX = 1U << 3U,
        RACHIS_BUFFER_CONSTANT = 1U << 4U,
        RACHIS_BUFFER_STORAGE = 1U << 5U,
        RACHIS_BUFFER_INDIRECT = 1U << 6U,
        RACHIS_BUFFER_PREDICATE = 1U << 7U
    };
    enum
    {
        RACHIS_SURFACE_WIN32 = 0,
        RACHIS_SURFACE_WAYLAND = 1,
        RACHIS_SURFACE_XCB = 2,
        RACHIS_SURFACE_CA_METAL_LAYER = 3,
        RACHIS_SURFACE_WIN32_COMPOSITION = 4
    };
    enum
    {
        RACHIS_FORMAT_UNKNOWN = 0,
        RACHIS_FORMAT_R8_UNORM = 1,
        RACHIS_FORMAT_RG8_UNORM = 2,
        RACHIS_FORMAT_RGBA8_UNORM = 3,
        RACHIS_FORMAT_RGBA8_UNORM_SRGB = 4,
        RACHIS_FORMAT_BGRA8_UNORM = 5,
        RACHIS_FORMAT_BGRA8_UNORM_SRGB = 6,
        RACHIS_FORMAT_R16_FLOAT = 7,
        RACHIS_FORMAT_RG16_FLOAT = 8,
        RACHIS_FORMAT_RGBA16_FLOAT = 9,
        RACHIS_FORMAT_R32_FLOAT = 10,
        RACHIS_FORMAT_RG32_FLOAT = 11,
        RACHIS_FORMAT_RGBA32_FLOAT = 12,
        RACHIS_FORMAT_D32_FLOAT = 13,
        RACHIS_FORMAT_D24_UNORM_S8_UINT = 14,
        RACHIS_FORMAT_BC1_RGBA_UNORM = 15,
        RACHIS_FORMAT_BC1_RGBA_UNORM_SRGB = 16,
        RACHIS_FORMAT_BC3_RGBA_UNORM = 17,
        RACHIS_FORMAT_BC3_RGBA_UNORM_SRGB = 18,
        RACHIS_FORMAT_BC5_RG_UNORM = 19,
        RACHIS_FORMAT_BC7_RGBA_UNORM = 20,
        RACHIS_FORMAT_BC7_RGBA_UNORM_SRGB = 21,
        RACHIS_FORMAT_R32_UINT = 22,
        RACHIS_FORMAT_R8_UINT = 23,
        RACHIS_FORMAT_RG8_UINT = 24,
        RACHIS_FORMAT_RGBA8_UINT = 25,
        RACHIS_FORMAT_R8_SINT = 26,
        RACHIS_FORMAT_RG8_SINT = 27,
        RACHIS_FORMAT_RGBA8_SINT = 28,
        RACHIS_FORMAT_R16_UINT = 29,
        RACHIS_FORMAT_RG16_UINT = 30,
        RACHIS_FORMAT_RGBA16_UINT = 31,
        RACHIS_FORMAT_R16_SINT = 32,
        RACHIS_FORMAT_RG16_SINT = 33,
        RACHIS_FORMAT_RGBA16_SINT = 34,
        RACHIS_FORMAT_RG32_UINT = 35,
        RACHIS_FORMAT_RGBA32_UINT = 36,
        RACHIS_FORMAT_R32_SINT = 37,
        RACHIS_FORMAT_RG32_SINT = 38,
        RACHIS_FORMAT_RGBA32_SINT = 39,
        RACHIS_FORMAT_R64_UINT = 40,
        RACHIS_FORMAT_BC2_RGBA_UNORM = 41,
        RACHIS_FORMAT_BC2_RGBA_UNORM_SRGB = 42,
        RACHIS_FORMAT_BC4_R_UNORM = 43,
        RACHIS_FORMAT_BC4_R_SNORM = 44,
        RACHIS_FORMAT_BC5_RG_SNORM = 45,
        RACHIS_FORMAT_BC6H_RGB_UFLOAT = 46,
        RACHIS_FORMAT_BC6H_RGB_SFLOAT = 47,
        RACHIS_FORMAT_D32_FLOAT_S8_UINT = 48,
        RACHIS_FORMAT_D16_UNORM = 49,
        RACHIS_FORMAT_ETC2_RGB8_UNORM = 50,
        RACHIS_FORMAT_ETC2_RGB8_UNORM_SRGB = 51,
        RACHIS_FORMAT_ETC2_RGB8A1_UNORM = 52,
        RACHIS_FORMAT_ETC2_RGB8A1_UNORM_SRGB = 53,
        RACHIS_FORMAT_ETC2_RGBA8_UNORM = 54,
        RACHIS_FORMAT_ETC2_RGBA8_UNORM_SRGB = 55,
        RACHIS_FORMAT_EAC_R11_UNORM = 56,
        RACHIS_FORMAT_EAC_R11_SNORM = 57,
        RACHIS_FORMAT_EAC_RG11_UNORM = 58,
        RACHIS_FORMAT_EAC_RG11_SNORM = 59,
        RACHIS_FORMAT_ASTC_4X4_UNORM = 60,
        RACHIS_FORMAT_ASTC_4X4_UNORM_SRGB = 61,
        RACHIS_FORMAT_ASTC_5X4_UNORM = 62,
        RACHIS_FORMAT_ASTC_5X4_UNORM_SRGB = 63,
        RACHIS_FORMAT_ASTC_5X5_UNORM = 64,
        RACHIS_FORMAT_ASTC_5X5_UNORM_SRGB = 65,
        RACHIS_FORMAT_ASTC_6X5_UNORM = 66,
        RACHIS_FORMAT_ASTC_6X5_UNORM_SRGB = 67,
        RACHIS_FORMAT_ASTC_6X6_UNORM = 68,
        RACHIS_FORMAT_ASTC_6X6_UNORM_SRGB = 69,
        RACHIS_FORMAT_ASTC_8X5_UNORM = 70,
        RACHIS_FORMAT_ASTC_8X5_UNORM_SRGB = 71,
        RACHIS_FORMAT_ASTC_8X6_UNORM = 72,
        RACHIS_FORMAT_ASTC_8X6_UNORM_SRGB = 73,
        RACHIS_FORMAT_ASTC_8X8_UNORM = 74,
        RACHIS_FORMAT_ASTC_8X8_UNORM_SRGB = 75,
        RACHIS_FORMAT_ASTC_10X5_UNORM = 76,
        RACHIS_FORMAT_ASTC_10X5_UNORM_SRGB = 77,
        RACHIS_FORMAT_ASTC_10X6_UNORM = 78,
        RACHIS_FORMAT_ASTC_10X6_UNORM_SRGB = 79,
        RACHIS_FORMAT_ASTC_10X8_UNORM = 80,
        RACHIS_FORMAT_ASTC_10X8_UNORM_SRGB = 81,
        RACHIS_FORMAT_ASTC_10X10_UNORM = 82,
        RACHIS_FORMAT_ASTC_10X10_UNORM_SRGB = 83,
        RACHIS_FORMAT_ASTC_12X10_UNORM = 84,
        RACHIS_FORMAT_ASTC_12X10_UNORM_SRGB = 85,
        RACHIS_FORMAT_ASTC_12X12_UNORM = 86,
        RACHIS_FORMAT_ASTC_12X12_UNORM_SRGB = 87,
        RACHIS_FORMAT_RGB10A2_UNORM = 88,
        RACHIS_FORMAT_RG11B10_UFLOAT = 89,
        RACHIS_FORMAT_RGB9E5_UFLOAT = 90,
        RACHIS_FORMAT_R16_UNORM = 91,
        RACHIS_FORMAT_RG16_UNORM = 92,
        RACHIS_FORMAT_RGBA16_UNORM = 93,
        RACHIS_FORMAT_R8_SNORM = 94,
        RACHIS_FORMAT_RG8_SNORM = 95,
        RACHIS_FORMAT_RGBA8_SNORM = 96,
        RACHIS_FORMAT_R16_SNORM = 97,
        RACHIS_FORMAT_RG16_SNORM = 98,
        RACHIS_FORMAT_RGBA16_SNORM = 99,
        RACHIS_FORMAT_S8_UINT = 100
    };
    enum
    {
        RACHIS_FORMAT_FEATURE_TEXTURE_1D = 1U << 0U,
        RACHIS_FORMAT_FEATURE_TEXTURE_2D = 1U << 1U,
        RACHIS_FORMAT_FEATURE_TEXTURE_3D = 1U << 2U,
        RACHIS_FORMAT_FEATURE_CUBE = 1U << 3U,
        RACHIS_FORMAT_FEATURE_SAMPLED = 1U << 4U,
        RACHIS_FORMAT_FEATURE_FILTERABLE = 1U << 5U,
        RACHIS_FORMAT_FEATURE_STORAGE_READ = 1U << 6U,
        RACHIS_FORMAT_FEATURE_STORAGE_WRITE = 1U << 7U,
        RACHIS_FORMAT_FEATURE_COLOR_ATTACHMENT = 1U << 8U,
        RACHIS_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT = 1U << 9U,
        RACHIS_FORMAT_FEATURE_BLENDABLE = 1U << 10U,
        RACHIS_FORMAT_FEATURE_COPY_SOURCE = 1U << 11U,
        RACHIS_FORMAT_FEATURE_COPY_DESTINATION = 1U << 12U,
        RACHIS_FORMAT_FEATURE_MULTISAMPLE_RESOLVE = 1U << 13U,
        RACHIS_FORMAT_FEATURE_VIEW_FORMAT_REINTERPRETATION = 1U << 14U,
        RACHIS_FORMAT_FEATURE_LOGIC_OPERATION = 1U << 15U,
        RACHIS_FORMAT_FEATURE_MULTISAMPLE_LOAD = 1U << 16U
    };
    enum
    {
        RACHIS_SAMPLE_COUNT_1_BIT = 1U << 0U,
        RACHIS_SAMPLE_COUNT_2_BIT = 1U << 1U,
        RACHIS_SAMPLE_COUNT_4_BIT = 1U << 2U,
        RACHIS_SAMPLE_COUNT_8_BIT = 1U << 3U
    };
    enum
    {
        RACHIS_RESOLVE_AVERAGE = 0,
        RACHIS_RESOLVE_MINIMUM = 1,
        RACHIS_RESOLVE_MAXIMUM = 2,
        RACHIS_RESOLVE_MODE_AVERAGE_BIT = 1U << 0U,
        RACHIS_RESOLVE_MODE_MINIMUM_BIT = 1U << 1U,
        RACHIS_RESOLVE_MODE_MAXIMUM_BIT = 1U << 2U
    };
    enum
    {
        RACHIS_COLOR_SPACE_SRGB_NONLINEAR = 0,
        RACHIS_COLOR_SPACE_EXTENDED_SRGB_LINEAR = 1,
        RACHIS_COLOR_SPACE_HDR10_ST2084 = 2
    };

    enum
    {
        RACHIS_PRESENT_FIFO = 0,
        RACHIS_PRESENT_IMMEDIATE = 1
    };
    enum
    {
        RACHIS_PRESENT_MODE_FIFO_BIT = 1U << 0U,
        RACHIS_PRESENT_MODE_IMMEDIATE_BIT = 1U << 1U
    };

    enum
    {
        RACHIS_PRESENT_STATUS_PRESENTED = 0,
        RACHIS_PRESENT_STATUS_OCCLUDED = 1,
        RACHIS_PRESENT_STATUS_SURFACE_OUT_OF_DATE = 2
    };
    enum
    {
        RACHIS_TEXTURE_1D = 0,
        RACHIS_TEXTURE_2D = 1,
        RACHIS_TEXTURE_3D = 2
    };
    enum
    {
        RACHIS_TEXTURE_COPY_SOURCE = 1U << 0U,
        RACHIS_TEXTURE_COPY_DESTINATION = 1U << 1U,
        RACHIS_TEXTURE_SAMPLED = 1U << 2U,
        RACHIS_TEXTURE_STORAGE = 1U << 3U,
        RACHIS_TEXTURE_RENDER_TARGET = 1U << 4U,
        RACHIS_TEXTURE_DEPTH_STENCIL = 1U << 5U,
        RACHIS_TEXTURE_STORAGE_WRITE_ONLY = 1U << 7U,
        RACHIS_TEXTURE_TRANSIENT_ATTACHMENT = 1U << 8U,
        RACHIS_TEXTURE_INPUT_ATTACHMENT = 1U << 9U
    };
    enum
    {
        RACHIS_VIEW_USAGE_SAMPLED = 0,
        RACHIS_VIEW_USAGE_STORAGE = 1,
        RACHIS_VIEW_USAGE_RENDER_TARGET = 2,
        RACHIS_VIEW_USAGE_DEPTH_STENCIL = 3
    };
    enum
    {
        RACHIS_VIEW_1D = 0,
        RACHIS_VIEW_1D_ARRAY = 1,
        RACHIS_VIEW_2D = 2,
        RACHIS_VIEW_2D_ARRAY = 3,
        RACHIS_VIEW_3D = 4,
        RACHIS_VIEW_CUBE = 5,
        RACHIS_VIEW_CUBE_ARRAY = 6
    };
    enum
    {
        RACHIS_ASPECT_COLOR = 0,
        RACHIS_ASPECT_DEPTH = 1,
        RACHIS_ASPECT_STENCIL = 2
    };
    enum
    {
        RACHIS_LAYOUT_UNDEFINED = 0,
        RACHIS_LAYOUT_COMMON = 1,
        RACHIS_LAYOUT_PRESENT = 2,
        RACHIS_LAYOUT_SHADER_RESOURCE = 3,
        RACHIS_LAYOUT_UNORDERED_ACCESS = 4,
        RACHIS_LAYOUT_RENDER_TARGET = 5,
        RACHIS_LAYOUT_DEPTH_STENCIL_WRITE = 6,
        RACHIS_LAYOUT_DEPTH_STENCIL_READ = 7,
        RACHIS_LAYOUT_COPY_SOURCE = 8,
        RACHIS_LAYOUT_COPY_DESTINATION = 9,
        RACHIS_LAYOUT_RESOLVE_SOURCE = 10,
        RACHIS_LAYOUT_RESOLVE_DESTINATION = 11
    };
    enum
    {
        RACHIS_STAGE_NONE = 0,
        RACHIS_STAGE_ALL = 1U << 0U,
        RACHIS_STAGE_DRAW = 1U << 1U,
        RACHIS_STAGE_VERTEX_INPUT = 1U << 2U,
        RACHIS_STAGE_VERTEX_SHADER = 1U << 3U,
        RACHIS_STAGE_PIXEL_SHADER = 1U << 4U,
        RACHIS_STAGE_COMPUTE_SHADER = 1U << 5U,
        RACHIS_STAGE_COPY = 1U << 6U,
        RACHIS_STAGE_RESOLVE = 1U << 7U,
        RACHIS_STAGE_RENDER_TARGET = 1U << 8U,
        RACHIS_STAGE_DEPTH_STENCIL = 1U << 9U,
        RACHIS_STAGE_INDIRECT = 1U << 10U,
        RACHIS_STAGE_TASK_SHADER = 1U << 14U,
        RACHIS_STAGE_MESH_SHADER = 1U << 15U,
        RACHIS_STAGE_CONDITIONAL_EXECUTION = 1U << 16U
    };
    enum
    {
        RACHIS_ACCESS_NONE = 0,
        RACHIS_ACCESS_COMMON = 1U << 0U,
        RACHIS_ACCESS_VERTEX_BUFFER = 1U << 1U,
        RACHIS_ACCESS_CONSTANT_BUFFER = 1U << 2U,
        RACHIS_ACCESS_INDEX_BUFFER = 1U << 3U,
        RACHIS_ACCESS_SHADER_RESOURCE = 1U << 4U,
        RACHIS_ACCESS_UNORDERED_ACCESS = 1U << 5U,
        RACHIS_ACCESS_COPY_SOURCE = 1U << 6U,
        RACHIS_ACCESS_COPY_DESTINATION = 1U << 7U,
        RACHIS_ACCESS_INDIRECT_ARGUMENT = 1U << 8U,
        RACHIS_ACCESS_RENDER_TARGET = 1U << 9U,
        RACHIS_ACCESS_DEPTH_STENCIL_READ = 1U << 10U,
        RACHIS_ACCESS_DEPTH_STENCIL_WRITE = 1U << 11U,
        RACHIS_ACCESS_RESOLVE_SOURCE = 1U << 12U,
        RACHIS_ACCESS_RESOLVE_DESTINATION = 1U << 13U,
        RACHIS_ACCESS_PREDICATE = 1U << 14U
    };
    enum
    {
        RACHIS_LOAD_OP_LOAD = 0,
        RACHIS_LOAD_OP_CLEAR = 1,
        RACHIS_LOAD_OP_DISCARD = 2
    };
    enum
    {
        RACHIS_STORE_OP_STORE = 0,
        RACHIS_STORE_OP_DISCARD = 1
    };
    enum
    {
        RACHIS_SHADER_VERTEX = 1U << 0U,
        RACHIS_SHADER_PIXEL = 1U << 1U,
        RACHIS_SHADER_COMPUTE = 1U << 2U,
        RACHIS_SHADER_TASK = 1U << 6U,
        RACHIS_SHADER_MESH = 1U << 7U,
        RACHIS_SHADER_ALL = 0xc7U
    };
    enum
    {
        RACHIS_BINDING_UNIFORM_BUFFER = 0,
        RACHIS_BINDING_READ_ONLY_STORAGE_BUFFER = 1,
        RACHIS_BINDING_STORAGE_BUFFER = 2,
        RACHIS_BINDING_SAMPLED_TEXTURE = 3,
        RACHIS_BINDING_STORAGE_TEXTURE = 4,
        RACHIS_BINDING_SAMPLER = 5,
        RACHIS_BINDING_UNIFORM_TEXEL_BUFFER = 12,
        RACHIS_BINDING_STORAGE_TEXEL_BUFFER = 13,
        RACHIS_BINDING_COMBINED_TEXTURE_SAMPLER = 14,
        RACHIS_BINDING_INPUT_ATTACHMENT = 15,
        RACHIS_BINDING_MULTISAMPLED_TEXTURE = 16
    };
    enum
    {
        RACHIS_SHADER_CODE_NATIVE = 0,
        RACHIS_SHADER_CODE_SPIRV = 1,
        RACHIS_SHADER_CODE_METAL_SOURCE = 2
    };
    enum
    {
        RACHIS_SHADER_COMPONENT_FLOAT16 = 0,
        RACHIS_SHADER_COMPONENT_FLOAT32 = 1,
        RACHIS_SHADER_COMPONENT_SINT16 = 2,
        RACHIS_SHADER_COMPONENT_SINT32 = 3,
        RACHIS_SHADER_COMPONENT_UINT16 = 4,
        RACHIS_SHADER_COMPONENT_UINT32 = 5
    };
    enum
    {
        RACHIS_SPECIALIZATION_BOOL = 0,
        RACHIS_SPECIALIZATION_FLOAT32 = 1,
        RACHIS_SPECIALIZATION_SINT32 = 2,
        RACHIS_SPECIALIZATION_UINT32 = 3
    };
    enum
    {
        RACHIS_BINDING_FLAG_PARTIALLY_BOUND = 1U << 0U,
        RACHIS_BINDING_FLAG_VARIABLE_DESCRIPTOR_COUNT = 1U << 1U,
        RACHIS_BINDING_FLAG_UPDATE_AFTER_BIND = 1U << 2U
    };
    enum
    {
        RACHIS_STORAGE_TEXTURE_CLEAR_FLOAT32 = 0,
        RACHIS_STORAGE_TEXTURE_CLEAR_UINT32 = 1,
        RACHIS_STORAGE_TEXTURE_CLEAR_SINT32 = 2
    };
    enum
    {
        RACHIS_FILTER_NEAREST = 0,
        RACHIS_FILTER_LINEAR = 1
    };
    enum
    {
        RACHIS_MIP_FILTER_NONE = 0,
        RACHIS_MIP_FILTER_NEAREST = 1,
        RACHIS_MIP_FILTER_LINEAR = 2
    };
    enum
    {
        RACHIS_ADDRESS_REPEAT = 0,
        RACHIS_ADDRESS_MIRROR_REPEAT = 1,
        RACHIS_ADDRESS_CLAMP_TO_EDGE = 2,
        RACHIS_ADDRESS_CLAMP_TO_BORDER = 3
    };
    enum
    {
        RACHIS_TOPOLOGY_POINT_LIST = 0,
        RACHIS_TOPOLOGY_LINE_LIST = 1,
        RACHIS_TOPOLOGY_LINE_STRIP = 2,
        RACHIS_TOPOLOGY_TRIANGLE_LIST = 3,
        RACHIS_TOPOLOGY_TRIANGLE_STRIP = 4
    };
    enum
    {
        RACHIS_CULL_NONE = 0,
        RACHIS_CULL_FRONT = 1,
        RACHIS_CULL_BACK = 2
    };
    enum
    {
        RACHIS_COMPARE_NEVER = 0,
        RACHIS_COMPARE_LESS = 1,
        RACHIS_COMPARE_EQUAL = 2,
        RACHIS_COMPARE_LESS_EQUAL = 3,
        RACHIS_COMPARE_GREATER = 4,
        RACHIS_COMPARE_NOT_EQUAL = 5,
        RACHIS_COMPARE_GREATER_EQUAL = 6,
        RACHIS_COMPARE_ALWAYS = 7
    };
    enum
    {
        RACHIS_STENCIL_OP_KEEP = 0,
        RACHIS_STENCIL_OP_ZERO = 1,
        RACHIS_STENCIL_OP_REPLACE = 2,
        RACHIS_STENCIL_OP_INCREMENT_CLAMP = 3,
        RACHIS_STENCIL_OP_DECREMENT_CLAMP = 4,
        RACHIS_STENCIL_OP_INVERT = 5,
        RACHIS_STENCIL_OP_INCREMENT_WRAP = 6,
        RACHIS_STENCIL_OP_DECREMENT_WRAP = 7
    };
    enum
    {
        RACHIS_STENCIL_FACE_FRONT = 0,
        RACHIS_STENCIL_FACE_BACK = 1,
        RACHIS_STENCIL_FACE_FRONT_AND_BACK = 2
    };
    enum
    {
        RACHIS_PREDICATE_EQUAL_ZERO = 0,
        RACHIS_PREDICATE_NOT_EQUAL_ZERO = 1
    };
    enum
    {
        RACHIS_BLEND_ZERO = 0,
        RACHIS_BLEND_ONE = 1,
        RACHIS_BLEND_SOURCE = 2,
        RACHIS_BLEND_ONE_MINUS_SOURCE = 3,
        RACHIS_BLEND_SOURCE_ALPHA = 4,
        RACHIS_BLEND_ONE_MINUS_SOURCE_ALPHA = 5,
        RACHIS_BLEND_DESTINATION = 6,
        RACHIS_BLEND_ONE_MINUS_DESTINATION = 7,
        RACHIS_BLEND_DESTINATION_ALPHA = 8,
        RACHIS_BLEND_ONE_MINUS_DESTINATION_ALPHA = 9,
        RACHIS_BLEND_SOURCE_ALPHA_SATURATED = 10,
        RACHIS_BLEND_CONSTANT = 11,
        RACHIS_BLEND_ONE_MINUS_CONSTANT = 12,
        RACHIS_BLEND_SOURCE1 = 13,
        RACHIS_BLEND_ONE_MINUS_SOURCE1 = 14,
        RACHIS_BLEND_SOURCE1_ALPHA = 15,
        RACHIS_BLEND_ONE_MINUS_SOURCE1_ALPHA = 16
    };
    enum
    {
        RACHIS_BLEND_OP_ADD = 0,
        RACHIS_BLEND_OP_SUBTRACT = 1,
        RACHIS_BLEND_OP_REVERSE_SUBTRACT = 2,
        RACHIS_BLEND_OP_MINIMUM = 3,
        RACHIS_BLEND_OP_MAXIMUM = 4
    };
    enum
    {
        RACHIS_COLOR_WRITE_RED = 1U << 0U,
        RACHIS_COLOR_WRITE_GREEN = 1U << 1U,
        RACHIS_COLOR_WRITE_BLUE = 1U << 2U,
        RACHIS_COLOR_WRITE_ALPHA = 1U << 3U,
        RACHIS_COLOR_WRITE_ALL = 0xfU
    };
    enum
    {
        RACHIS_INDEX_FORMAT_UINT16 = 0,
        RACHIS_INDEX_FORMAT_UINT32 = 1,
        RACHIS_INDEX_FORMAT_UINT8 = 2
    };
    enum
    {
        RACHIS_STRIP_INDEX_NONE = 0,
        RACHIS_STRIP_INDEX_UINT16 = 1,
        RACHIS_STRIP_INDEX_UINT32 = 2,
        RACHIS_STRIP_INDEX_UINT8 = 3
    };
    enum
    {
        RACHIS_VERTEX_STEP_VERTEX = 0,
        RACHIS_VERTEX_STEP_INSTANCE = 1
    };
    enum
    {
        RACHIS_VERTEX_FORMAT_FLOAT32 = 0,
        RACHIS_VERTEX_FORMAT_FLOAT32X2 = 1,
        RACHIS_VERTEX_FORMAT_FLOAT32X3 = 2,
        RACHIS_VERTEX_FORMAT_FLOAT32X4 = 3,
        RACHIS_VERTEX_FORMAT_UINT32 = 4,
        RACHIS_VERTEX_FORMAT_UINT32X2 = 5,
        RACHIS_VERTEX_FORMAT_UINT32X3 = 6,
        RACHIS_VERTEX_FORMAT_UINT32X4 = 7,
        RACHIS_VERTEX_FORMAT_SINT32 = 8,
        RACHIS_VERTEX_FORMAT_SINT32X2 = 9,
        RACHIS_VERTEX_FORMAT_SINT32X3 = 10,
        RACHIS_VERTEX_FORMAT_SINT32X4 = 11,
        RACHIS_VERTEX_FORMAT_UINT8X2 = 12,
        RACHIS_VERTEX_FORMAT_UINT8X4 = 13,
        RACHIS_VERTEX_FORMAT_SINT8X2 = 14,
        RACHIS_VERTEX_FORMAT_SINT8X4 = 15,
        RACHIS_VERTEX_FORMAT_UNORM8X2 = 16,
        RACHIS_VERTEX_FORMAT_UNORM8X4 = 17,
        RACHIS_VERTEX_FORMAT_SNORM8X2 = 18,
        RACHIS_VERTEX_FORMAT_SNORM8X4 = 19,
        RACHIS_VERTEX_FORMAT_UINT16X2 = 20,
        RACHIS_VERTEX_FORMAT_UINT16X4 = 21,
        RACHIS_VERTEX_FORMAT_SINT16X2 = 22,
        RACHIS_VERTEX_FORMAT_SINT16X4 = 23,
        RACHIS_VERTEX_FORMAT_UNORM16X2 = 24,
        RACHIS_VERTEX_FORMAT_UNORM16X4 = 25,
        RACHIS_VERTEX_FORMAT_SNORM16X2 = 26,
        RACHIS_VERTEX_FORMAT_SNORM16X4 = 27,
        RACHIS_VERTEX_FORMAT_FLOAT16X2 = 28,
        RACHIS_VERTEX_FORMAT_FLOAT16X4 = 29
    };
    enum
    {
        RACHIS_DEVICE_INVALID = 0,
        RACHIS_DEVICE_ACTIVE = 1,
        RACHIS_DEVICE_LOST = 2
    };

    typedef struct rachis_error
    {
        uint32_t struct_size;
        rachis_status code;
        int64_t native_code;
        char message[RACHIS_ERROR_MESSAGE_CAPACITY];
    } rachis_error;

    typedef void (*rachis_diagnostic_callback)(uint32_t severity,
                                               uint32_t native_id,
                                               const char* message,
                                               void* user_data);

    enum
    {
        RACHIS_DLSS_ENGINE_CUSTOM,
        RACHIS_DLSS_ENGINE_UNREAL,
        RACHIS_DLSS_ENGINE_UNITY,
        RACHIS_DLSS_ENGINE_OMNIVERSE
    };

    typedef struct rachis_device_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint32_t backend;
        uint32_t adapter_preference;
        uint32_t validation_level;
        uint32_t require_validation;
        uint32_t enable_dred;
        uint32_t enable_device_fault;
        uint64_t adapter_id;
        const char* application_name;
        const char* engine_name;
        rachis_diagnostic_callback diagnostic_callback;
        void* diagnostic_user_data;
        uint32_t enable_dlss;
        uint32_t dlss_engine_type;
        const char* dlss_project_id;
        const char* dlss_data_path;
        const char* dlss_engine_version;
    } rachis_device_desc;

    typedef struct rachis_device_capabilities
    {
        uint32_t struct_size;
        uint32_t unified_memory;
        uint32_t persistent_mapping;
        uint32_t mapped_memory_host_coherent;
        uint64_t mapped_memory_non_coherent_atom_size;
        uint64_t vertex_formats;
        uint32_t max_vertex_buffers;
        uint32_t max_vertex_attributes;
        uint32_t max_vertex_buffer_stride;
        uint32_t max_vertex_attribute_offset;
        uint32_t max_vertex_instance_step_rate;
        uint32_t max_sampler_anisotropy;
        uint64_t max_storage_buffer_binding_size;
        uint64_t max_uniform_buffer_binding_size;
        uint64_t min_storage_buffer_offset_alignment;
        uint32_t swapchain_view_formats;
        uint32_t reserved1;
        uint32_t indirect_dispatch;
        uint32_t multi_dispatch_indirect;
        uint32_t dispatch_indirect_count;
        uint32_t indirect_draws;
        uint32_t indirect_draw_base_instance;
        uint32_t multi_draw_indirect;
        uint32_t draw_indirect_count;
        uint32_t shader_draw_index;
        uint32_t conditional_execution;
        uint32_t mesh_shaders;
        uint32_t task_shaders;
        uint32_t partially_bound_binding_arrays;
        uint32_t variable_descriptor_count_binding_arrays;
        uint32_t update_after_bind_binding_arrays;
        uint32_t shader_int64;
        uint32_t shader_int64_atomic_group_shared;
        uint32_t shader_int64_atomic_typed_resource;
        uint32_t shader_int64_atomic_storage_buffer;
        uint32_t subgroup_operations;
        uint32_t subgroup_min_size;
        uint32_t subgroup_max_size;
        uint32_t subgroup_required_size_stages;
        uint32_t max_variable_resource_descriptors;
        uint32_t max_variable_buffer_descriptors;
        uint32_t max_variable_sampler_descriptors;
        uint32_t max_task_workgroup_invocations;
        uint32_t max_task_payload_bytes;
        uint32_t max_mesh_workgroup_invocations;
        uint32_t max_mesh_output_vertices;
        uint32_t max_mesh_output_primitives;
        uint32_t max_mesh_output_memory_bytes;
        uint32_t max_mesh_workgroup_count[3];
        uint32_t max_mesh_total_workgroups;
        uint32_t max_draw_indirect_count;
        uint32_t independent_front_and_back_stencil_reference;
        uint32_t dlss;
        uint32_t unclipped_depth;
        uint32_t attachmentless_sample_counts;
        uint64_t min_uniform_buffer_offset_alignment;
        uint32_t color_input_attachments;
        uint32_t reserved2;
        uint32_t index_type_uint8;
        uint32_t host_image_copy;
        uint32_t rectangular_lines;
        uint32_t bresenham_lines;
        uint32_t smooth_lines;
        uint32_t stippled_rectangular_lines;
        uint32_t stippled_bresenham_lines;
        uint32_t stippled_smooth_lines;
        uint32_t shader_subgroup_rotate;
        uint32_t shader_subgroup_rotate_clustered;
        uint32_t shader_float_controls2;
        uint32_t shader_expect_assume;
    } rachis_device_capabilities;

    typedef struct rachis_format_properties
    {
        uint32_t struct_size;
        uint32_t features;
        uint32_t sample_counts;
        uint32_t color_resolve_modes;
        uint32_t depth_resolve_modes;
        uint32_t stencil_resolve_modes;
    } rachis_format_properties;

    typedef struct rachis_buffer_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint64_t size;
        uint32_t usage;
        uint32_t memory_type;
        const char* label;
    } rachis_buffer_desc;

    typedef struct rachis_mapped_memory
    {
        uint32_t struct_size;
        void* data;
        uint64_t size;
    } rachis_mapped_memory;

    typedef struct rachis_mapped_range
    {
        uint64_t offset;
        uint64_t size;
    } rachis_mapped_range;

    typedef struct rachis_texture_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint32_t dimension;
        uint32_t format;
        uint32_t usage;
        uint32_t width;
        uint32_t height;
        uint32_t depth_or_array_layers;
        uint32_t mip_levels;
        uint32_t sample_count;
        const char* label;
        const uint32_t* view_formats;
        uint32_t view_format_count;
        uint32_t reserved0;
    } rachis_texture_desc;

    typedef struct rachis_texture_view_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle texture;
        uint32_t usage;
        uint32_t dimension;
        uint32_t format;
        uint32_t aspect;
        uint32_t first_mip_level;
        uint32_t mip_level_count;
        uint32_t first_array_layer;
        uint32_t array_layer_count;
        const char* label;
    } rachis_texture_view_desc;

    typedef struct rachis_command_pool_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint32_t queue_type;
        uint32_t max_command_buffers;
        const char* label;
    } rachis_command_pool_desc;

    typedef struct rachis_surface_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint32_t kind;
        void* window_handle;
        void* display_handle;
        const char* label;
    } rachis_surface_desc;

    typedef struct rachis_surface_format
    {
        uint32_t format;
        uint32_t color_space;
    } rachis_surface_format;

    typedef struct rachis_surface_capabilities
    {
        uint32_t struct_size;
        uint32_t min_image_count;
        uint32_t max_image_count;
        uint32_t min_width;
        uint32_t min_height;
        uint32_t max_width;
        uint32_t max_height;
        uint32_t preferred_width;
        uint32_t preferred_height;
        uint32_t usages;
        uint32_t present_modes;
        uint32_t format_count;
        rachis_surface_format formats[RACHIS_MAX_SURFACE_FORMATS];
    } rachis_surface_capabilities;

    typedef struct rachis_swapchain_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle surface;
        uint32_t width;
        uint32_t height;
        uint32_t image_count;
        uint32_t format;
        uint32_t color_space;
        uint32_t usage;
        uint32_t present_mode;
        const char* label;
        const uint32_t* view_formats;
        uint32_t view_format_count;
        uint32_t reserved0;
    } rachis_swapchain_desc;

    typedef struct rachis_swapchain_image
    {
        uint32_t struct_size;
        rachis_handle texture;
        rachis_handle render_target_view;
        uint32_t image_index;
        uint32_t width;
        uint32_t height;
        uint32_t format;
        uint32_t color_space;
        uint32_t initial_layout;
        uint32_t initial_stages;
        uint32_t initial_access;
        uint32_t required_final_layout;
        uint32_t required_final_stages;
        uint32_t required_final_access;
        uint32_t contents_defined;
        uint64_t generation;
        rachis_handle view_format_render_target_view;
    } rachis_swapchain_image;

    typedef struct rachis_diagnostic_counts
    {
        uint32_t struct_size;
        uint64_t information;
        uint64_t warnings;
        uint64_t errors;
        uint64_t corruptions;
    } rachis_diagnostic_counts;

    typedef struct rachis_adapter_info
    {
        uint32_t struct_size;
        uint32_t backend;
        uint64_t id;
        uint32_t vendor_id;
        uint32_t device_id;
        uint32_t type;
        uint32_t reserved0;
        uint64_t dedicated_video_memory;
        uint64_t shared_system_memory;
        char name[256];
    } rachis_adapter_info;

    typedef struct rachis_global_barrier
    {
        uint32_t stages_before;
        uint32_t stages_after;
        uint32_t access_before;
        uint32_t access_after;
    } rachis_global_barrier;

    typedef struct rachis_buffer_barrier
    {
        rachis_handle buffer;
        uint32_t stages_before;
        uint32_t stages_after;
        uint32_t access_before;
        uint32_t access_after;
        uint64_t offset;
        uint64_t size;
    } rachis_buffer_barrier;

    typedef struct rachis_texture_barrier
    {
        rachis_handle texture;
        uint32_t stages_before;
        uint32_t stages_after;
        uint32_t access_before;
        uint32_t access_after;
        uint32_t layout_before;
        uint32_t layout_after;
        uint32_t aspect;
        uint32_t first_mip_level;
        uint32_t mip_level_count;
        uint32_t first_array_layer;
        uint32_t array_layer_count;
    } rachis_texture_barrier;

    typedef struct rachis_barrier_batch
    {
        uint32_t struct_size;
        uint32_t abi_version;
        const rachis_global_barrier* global_barriers;
        uint32_t global_barrier_count;
        const rachis_buffer_barrier* buffer_barriers;
        uint32_t buffer_barrier_count;
        const rachis_texture_barrier* texture_barriers;
        uint32_t texture_barrier_count;
    } rachis_barrier_batch;

    typedef struct rachis_color_attachment
    {
        rachis_handle view;
        uint32_t load_op;
        uint32_t store_op;
        float clear_color[4];
        rachis_handle resolve_view;
        uint32_t resolve_mode;
    } rachis_color_attachment;

    typedef struct rachis_depth_stencil_attachment
    {
        rachis_handle view;
        uint32_t depth_load_op;
        uint32_t depth_store_op;
        float depth_clear_value;
        uint32_t stencil_load_op;
        uint32_t stencil_store_op;
        uint32_t stencil_clear_value;
        rachis_handle resolve_view;
        uint32_t resolve_mode;
        uint32_t resolve_aspect;
    } rachis_depth_stencil_attachment;

    typedef struct rachis_rendering_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        const rachis_color_attachment* color_attachments;
        uint32_t color_attachment_count;
        const rachis_depth_stencil_attachment* depth_stencil_attachment;
        uint32_t attachmentless_width;
        uint32_t attachmentless_height;
        uint32_t attachmentless_layer_count;
        uint32_t attachmentless_sample_count;
        uint32_t fixed_shading_rate_image;
    } rachis_rendering_desc;

    typedef struct rachis_buffer_texture_region
    {
        uint64_t buffer_offset;
        uint32_t bytes_per_row;
        uint32_t rows_per_image;
        uint32_t mip_level;
        uint32_t array_layer;
        uint32_t aspect;
        uint32_t x;
        uint32_t y;
        uint32_t z;
        uint32_t width;
        uint32_t height;
        uint32_t depth;
    } rachis_buffer_texture_region;

    typedef struct rachis_buffer_texture_copy_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle buffer;
        rachis_handle texture;
        const rachis_buffer_texture_region* regions;
        uint32_t region_count;
    } rachis_buffer_texture_copy_desc;

    typedef struct rachis_texture_transfer_layout
    {
        uint32_t struct_size;
        uint32_t bytes_per_row;
        uint32_t rows_per_image;
        uint32_t row_count;
        uint64_t row_data_size;
        uint64_t bytes_per_image;
        uint64_t required_buffer_size;
        uint32_t buffer_offset_alignment;
        uint32_t row_pitch_alignment;
    } rachis_texture_transfer_layout;

    typedef struct rachis_binding_layout_entry
    {
        uint32_t binding;
        uint32_t type;
        uint32_t visibility;
        uint32_t count;
        uint32_t flags;
        uint32_t immutable_sampler_count;
        const rachis_handle* immutable_samplers;
    } rachis_binding_layout_entry;

    typedef struct rachis_binding_layout_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        const rachis_binding_layout_entry* entries;
        uint32_t entry_count;
        const char* label;
    } rachis_binding_layout_desc;

    typedef struct rachis_binding_pool_size
    {
        uint32_t type;
        uint32_t descriptor_count;
    } rachis_binding_pool_size;

    typedef struct rachis_binding_pool_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint32_t max_binding_sets;
        const rachis_binding_pool_size* sizes;
        uint32_t size_count;
        const char* label;
    } rachis_binding_pool_desc;

    typedef struct rachis_buffer_binding
    {
        uint32_t binding;
        uint32_t array_element;
        rachis_handle buffer;
        uint64_t offset;
        uint64_t size;
        uint32_t structure_byte_stride;
        uint32_t texel_format;
    } rachis_buffer_binding;

    typedef struct rachis_texture_binding
    {
        uint32_t binding;
        uint32_t array_element;
        rachis_handle view;
        rachis_handle sampler; /* Optional paired sampler for a combined descriptor. */
    } rachis_texture_binding;

    typedef struct rachis_sampler_binding
    {
        uint32_t binding;
        uint32_t array_element;
        rachis_handle sampler;
    } rachis_sampler_binding;

    enum
    {
        RACHIS_BORDER_TRANSPARENT_BLACK,
        RACHIS_BORDER_OPAQUE_BLACK,
        RACHIS_BORDER_OPAQUE_WHITE
    };

    typedef struct rachis_texture_subresource
    {
        uint32_t mip_level;
        uint32_t array_layer;
        uint32_t aspect;
    } rachis_texture_subresource;

    typedef struct rachis_texture_resolve_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle source;
        rachis_texture_subresource source_subresource;
        uint32_t mode_bit;
        rachis_handle destination;
        rachis_texture_subresource destination_subresource;
        uint32_t reserved0;
    } rachis_texture_resolve_desc;

    typedef struct rachis_texture_mipmap_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle texture;
        uint32_t first_mip_level;
        uint32_t mip_level_count;
        uint32_t first_array_layer;
        uint32_t array_layer_count;
        uint32_t base_layout;
        uint32_t final_layout;
    } rachis_texture_mipmap_desc;

    enum
    {
        RACHIS_UPSCALER_QUALITY_NATIVE = 0,
        RACHIS_UPSCALER_QUALITY_QUALITY = 1,
        RACHIS_UPSCALER_QUALITY_BALANCED = 2,
        RACHIS_UPSCALER_QUALITY_PERFORMANCE = 3,
        RACHIS_UPSCALER_QUALITY_ULTRA_PERFORMANCE = 4
    };

    typedef struct rachis_upscaler_extent
    {
        uint32_t width;
        uint32_t height;
    } rachis_upscaler_extent;

    typedef struct rachis_upscaler_render_sizes
    {
        rachis_upscaler_extent optimal;
        rachis_upscaler_extent minimum;
        rachis_upscaler_extent maximum;
    } rachis_upscaler_render_sizes;

    typedef struct rachis_upscaler_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint32_t quality;
        rachis_upscaler_extent output;
        uint32_t hdr;
        uint32_t reverse_depth;
        uint32_t render_size_motion_vectors;
        uint32_t motion_vectors_include_jitter;
    } rachis_upscaler_desc;

    typedef struct rachis_upscale_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle color;
        rachis_handle depth;
        rachis_handle motion_vectors;
        rachis_handle output;
        uint32_t render_x;
        uint32_t render_y;
        rachis_upscaler_extent render_size;
        float jitter_x;
        float jitter_y;
        float motion_scale_x;
        float motion_scale_y;
        float pre_exposure;
        uint32_t reset;
    } rachis_upscale_desc;

    typedef struct rachis_sampler_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint32_t min_filter;
        uint32_t mag_filter;
        uint32_t mip_filter;
        uint32_t address_u;
        uint32_t address_v;
        uint32_t address_w;
        const char* label;
        uint32_t border_color;
        uint32_t max_anisotropy;
    } rachis_sampler_desc;

    typedef struct rachis_binding_set_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle layout;
        rachis_handle pool;
        const rachis_buffer_binding* writes;
        uint32_t write_count;
        const char* label;
        const rachis_texture_binding* texture_writes;
        uint32_t texture_write_count;
        const rachis_sampler_binding* sampler_writes;
        uint32_t sampler_write_count;
        uint32_t variable_descriptor_count;
    } rachis_binding_set_desc;

    typedef struct rachis_binding_set_update_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        const rachis_buffer_binding* writes;
        uint32_t write_count;
        const rachis_texture_binding* texture_writes;
        uint32_t texture_write_count;
        const rachis_sampler_binding* sampler_writes;
        uint32_t sampler_write_count;
    } rachis_binding_set_update_desc;

    typedef struct rachis_shader_binding_requirement
    {
        uint32_t set;
        uint32_t binding;
        uint32_t type;
        uint32_t count;
    } rachis_shader_binding_requirement;

    typedef struct rachis_shader_push_constant_requirement
    {
        uint32_t offset;
        uint32_t size;
    } rachis_shader_push_constant_requirement;

    typedef struct rachis_specialization_constant
    {
        uint32_t id;
        uint32_t format;
        uint32_t value_bits;
    } rachis_specialization_constant;

    typedef struct rachis_metal_source_binding
    {
        uint32_t set;
        uint32_t binding;
        uint32_t index;
    } rachis_metal_source_binding;

    typedef struct rachis_shader_stage_variable
    {
        uint32_t location;
        uint32_t first_component;
        uint32_t component_count;
        uint32_t component_type;
    } rachis_shader_stage_variable;

    typedef struct rachis_shader_stage_interface
    {
        const rachis_shader_stage_variable* inputs;
        uint32_t input_count;
        const rachis_shader_stage_variable* outputs;
        uint32_t output_count;
    } rachis_shader_stage_interface;

    typedef struct rachis_shader_module_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint32_t stage;
        const void* bytecode;
        uint64_t bytecode_size;
        const char* entry_point;
        const rachis_shader_binding_requirement* bindings;
        uint32_t binding_count;
        uint32_t workgroup_x;
        uint32_t workgroup_y;
        uint32_t workgroup_z;
        const char* label;
        const rachis_shader_push_constant_requirement* push_constants;
        uint32_t push_constant_count;
        const uint32_t* vertex_input_locations;
        uint32_t vertex_input_location_count;
        uint32_t draw_index;
        uint32_t code_format;
        uint32_t reflect_interface;
        const rachis_specialization_constant* specialization_constants;
        uint32_t specialization_constant_count;
        const rachis_metal_source_binding* metal_source_bindings;
        uint32_t metal_source_binding_count;
        uint32_t metal_push_constant_buffer_index;
        const rachis_shader_stage_interface* metal_stage_interface;
        uint32_t flip_metal_spirv_vertex_y;
        uint32_t metal_framebuffer_fetch;
    } rachis_shader_module_desc;

    typedef struct rachis_shader_module_interface
    {
        uint32_t struct_size;
        rachis_shader_binding_requirement* bindings;
        uint32_t binding_capacity;
        uint32_t binding_count;
        uint32_t* vertex_input_locations;
        uint32_t vertex_input_location_capacity;
        uint32_t vertex_input_location_count;
        uint32_t push_constant_size;
        uint32_t workgroup_x;
        uint32_t workgroup_y;
        uint32_t workgroup_z;
        uint32_t draw_index;
    } rachis_shader_module_interface;

    typedef struct rachis_push_constant_range
    {
        uint32_t visibility;
        uint32_t offset;
        uint32_t size;
    } rachis_push_constant_range;

    typedef struct rachis_pipeline_layout_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        const rachis_handle* binding_layouts;
        uint32_t binding_layout_count;
        const char* label;
        const rachis_push_constant_range* push_constant_ranges;
        uint32_t push_constant_range_count;
        uint32_t draw_index;
    } rachis_pipeline_layout_desc;

    typedef struct rachis_compute_pipeline_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle layout;
        rachis_handle shader;
        const char* label;
        uint32_t required_subgroup_size;
        const rachis_specialization_constant* specialization_constants;
        uint32_t specialization_constant_count;
    } rachis_compute_pipeline_desc;

    typedef struct rachis_blend_component
    {
        uint32_t source_factor;
        uint32_t destination_factor;
        uint32_t operation;
    } rachis_blend_component;

    typedef struct rachis_color_target
    {
        uint32_t format;
        uint32_t write_mask;
        uint32_t blend_enabled;
        rachis_blend_component color_blend;
        rachis_blend_component alpha_blend;
    } rachis_color_target;

    typedef struct rachis_stencil_face_state
    {
        uint32_t compare;
        uint32_t fail_op;
        uint32_t depth_fail_op;
        uint32_t pass_op;
    } rachis_stencil_face_state;

    typedef struct rachis_depth_stencil_state
    {
        uint32_t format;
        uint32_t depth_test_enabled;
        uint32_t depth_write_enabled;
        uint32_t depth_compare;
        uint32_t stencil_test_enabled;
        rachis_stencil_face_state front_face;
        rachis_stencil_face_state back_face;
        uint32_t stencil_read_mask;
        uint32_t stencil_write_mask;
    } rachis_depth_stencil_state;

    typedef struct rachis_vertex_attribute
    {
        uint32_t format;
        uint32_t offset;
        uint32_t shader_location;
    } rachis_vertex_attribute;

    typedef struct rachis_vertex_buffer_layout
    {
        uint32_t stride;
        uint32_t step_mode;
        uint32_t instance_step_rate;
        const rachis_vertex_attribute* attributes;
        uint32_t attribute_count;
    } rachis_vertex_buffer_layout;

    typedef struct rachis_vertex_buffer_binding
    {
        rachis_handle buffer;
        uint64_t offset;
    } rachis_vertex_buffer_binding;

    enum
    {
        RACHIS_LINE_RASTERIZATION_AUTOMATIC = 0,
        RACHIS_LINE_RASTERIZATION_RECTANGULAR = 1,
        RACHIS_LINE_RASTERIZATION_BRESENHAM = 2,
        RACHIS_LINE_RASTERIZATION_SMOOTH = 3
    };

    typedef struct rachis_graphics_pipeline_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle layout;
        rachis_handle vertex_shader;
        rachis_handle pixel_shader;
        uint32_t topology;
        uint32_t cull_mode;
        const rachis_color_target* color_targets;
        uint32_t color_target_count;
        const char* label;
        const rachis_depth_stencil_state* depth_stencil;
        const rachis_vertex_buffer_layout* vertex_buffers;
        uint32_t vertex_buffer_count;
        uint32_t strip_index_format;
        rachis_handle task_shader;
        rachis_handle mesh_shader;
        const rachis_specialization_constant* specialization_constants;
        uint32_t specialization_constant_count;
        uint32_t sample_count;
        uint32_t depth_clamp_enabled;
        uint32_t line_rasterization_mode;
        uint32_t line_stipple_enabled;
        uint32_t line_stipple_factor;  /* 1..256 when enabled */
        uint32_t line_stipple_pattern; /* 16 bits */
    } rachis_graphics_pipeline_desc;

    typedef struct rachis_viewport
    {
        float x;
        float y;
        float width;
        float height;
        float min_depth;
        float max_depth;
    } rachis_viewport;

    typedef struct rachis_scissor
    {
        int32_t x;
        int32_t y;
        uint32_t width;
        uint32_t height;
    } rachis_scissor;

    typedef struct rachis_dispatch_indirect_arguments
    {
        uint32_t group_count_x;
        uint32_t group_count_y;
        uint32_t group_count_z;
    } rachis_dispatch_indirect_arguments;

    typedef struct rachis_draw_indirect_arguments
    {
        uint32_t vertex_count;
        uint32_t instance_count;
        uint32_t first_vertex;
        uint32_t first_instance;
    } rachis_draw_indirect_arguments;

    typedef struct rachis_draw_indexed_indirect_arguments
    {
        uint32_t index_count;
        uint32_t instance_count;
        uint32_t first_index;
        int32_t base_vertex;
        uint32_t first_instance;
    } rachis_draw_indexed_indirect_arguments;

    typedef struct rachis_indirect_dispatch_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle argument_buffer;
        uint64_t argument_offset;
        uint32_t max_dispatch_count;
        uint32_t stride;
        rachis_handle count_buffer;
        uint64_t count_offset;
    } rachis_indirect_dispatch_desc;

    typedef struct rachis_indirect_draw_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle argument_buffer;
        uint64_t argument_offset;
        uint32_t max_draw_count;
        uint32_t stride;
        rachis_handle count_buffer;
        uint64_t count_offset;
        uint32_t draw_index_prefix;
    } rachis_indirect_draw_desc;

    typedef struct rachis_indirect_mesh_dispatch_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle argument_buffer;
        uint64_t argument_offset;
        uint32_t max_dispatch_count;
        uint32_t stride;
        rachis_handle count_buffer;
        uint64_t count_offset;
        uint32_t draw_index_prefix;
    } rachis_indirect_mesh_dispatch_desc;

    typedef struct rachis_storage_texture_clear_value
    {
        uint32_t type;
        float float32[4];
        uint32_t uint32[4];
        int32_t sint32[4];
    } rachis_storage_texture_clear_value;

    typedef struct rachis_texture_clear_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle texture;
        uint32_t first_mip_level;
        uint32_t mip_level_count;
        uint32_t first_array_layer;
        uint32_t array_layer_count;
        uint32_t aspect;
        rachis_storage_texture_clear_value color;
        float depth;
        uint32_t stencil;
    } rachis_texture_clear_desc;

    typedef struct rachis_conditional_execution_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        rachis_handle buffer;
        uint64_t offset;
        uint32_t operation;
        uint32_t reserved0;
    } rachis_conditional_execution_desc;

    typedef struct rachis_timestamp_pool_desc
    {
        uint32_t struct_size;
        uint32_t abi_version;
        uint32_t queue_type;
        uint32_t query_count;
        const char* label;
    } rachis_timestamp_pool_desc;

    RACHIS_API uint32_t rachis_abi_version(void);
    RACHIS_API rachis_status rachis_device_create(const rachis_device_desc* desc,
                                                  rachis_device** output,
                                                  rachis_error* error);

    RACHIS_API void rachis_device_destroy(rachis_device* device);
    RACHIS_API rachis_status rachis_device_diagnostic_counts(rachis_device* device,
                                                             rachis_diagnostic_counts* output,
                                                             rachis_error* error);
    RACHIS_API rachis_status rachis_device_operational_state(rachis_device* device,
                                                             uint32_t* output,
                                                             rachis_error* error);

    RACHIS_API rachis_status rachis_device_backend(rachis_device* device, uint32_t* output, rachis_error* error);
    RACHIS_API rachis_status rachis_instance_create(const rachis_device_desc* defaults,
                                                    rachis_instance** output,
                                                    rachis_error* error);
    RACHIS_API void rachis_instance_destroy(rachis_instance* instance);
    RACHIS_API rachis_status rachis_instance_enumerate_adapters(rachis_instance* instance,
                                                                const rachis_instance_surface* surface,
                                                                rachis_adapter_info* adapters,
                                                                uint32_t capacity,
                                                                uint32_t* count,
                                                                rachis_error* error);
    RACHIS_API rachis_status rachis_instance_surface_create(rachis_instance* instance,
                                                            const rachis_surface_desc* desc,
                                                            rachis_instance_surface** output,
                                                            rachis_error* error);
    RACHIS_API void rachis_instance_surface_destroy(rachis_instance_surface* surface);
    RACHIS_API rachis_status rachis_instance_device_create(rachis_instance* instance,
                                                           uint64_t adapter_id,
                                                           rachis_device** output,
                                                           rachis_error* error);
    RACHIS_API rachis_status rachis_device_attach_surface(rachis_device* device,
                                                          rachis_instance_surface* surface,
                                                          rachis_handle* output,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_enumerate_adapters(
        uint32_t backend, rachis_adapter_info* adapters, uint32_t capacity, uint32_t* count, rachis_error* error);
    RACHIS_API rachis_status rachis_command_submit_with_waits(rachis_device* device,
                                                              rachis_handle command,
                                                              const rachis_handle* waits,
                                                              uint32_t wait_count,
                                                              rachis_handle* timeline,
                                                              rachis_error* error);
    RACHIS_API rachis_status rachis_buffer_lease_acquire(rachis_device* device,
                                                         rachis_handle buffer,
                                                         rachis_handle* lease,
                                                         rachis_error* error);
    RACHIS_API rachis_status rachis_buffer_lease_release(rachis_device* device,
                                                         rachis_handle lease,
                                                         rachis_error* error);
    RACHIS_API rachis_status rachis_command_set_blend_constants(rachis_device* device,
                                                                rachis_handle command,
                                                                float red,
                                                                float green,
                                                                float blue,
                                                                float alpha,
                                                                rachis_error* error);
    RACHIS_API rachis_status rachis_command_resolve_texture(rachis_device* device,
                                                            rachis_handle command,
                                                            const rachis_texture_resolve_desc* desc,
                                                            rachis_error* error);
    RACHIS_API rachis_status rachis_command_generate_mipmaps(rachis_device* device,
                                                             rachis_handle command,
                                                             const rachis_texture_mipmap_desc* desc,
                                                             rachis_error* error);
    RACHIS_API rachis_status rachis_device_adapter_info(rachis_device* device,
                                                        rachis_adapter_info* output,
                                                        rachis_error* error);
    RACHIS_API rachis_status rachis_device_loss_error(rachis_device* device,
                                                      rachis_error* loss_error,
                                                      rachis_error* error);
    RACHIS_API rachis_status rachis_device_query_capabilities(rachis_device* device,
                                                              rachis_device_capabilities* output,
                                                              rachis_error* error);
    RACHIS_API rachis_status rachis_device_query_format_properties(rachis_device* device,
                                                                   uint32_t format,
                                                                   rachis_format_properties* output,
                                                                   rachis_error* error);

    RACHIS_API rachis_status rachis_queue_timestamp_frequency(rachis_device* device,
                                                              uint32_t queue_type,
                                                              uint64_t* output,
                                                              rachis_error* error);

    RACHIS_API rachis_status rachis_buffer_create(rachis_device* device,
                                                  const rachis_buffer_desc* desc,
                                                  rachis_handle* output,
                                                  rachis_error* error);
    RACHIS_API rachis_status rachis_buffer_destroy(rachis_device* device, rachis_handle buffer, rachis_error* error);

    RACHIS_API rachis_status rachis_buffer_write(rachis_device* device,
                                                 rachis_handle buffer,
                                                 uint64_t offset,
                                                 const void* bytes,
                                                 uint64_t size,
                                                 rachis_error* error);
    RACHIS_API rachis_status rachis_buffer_read(
        rachis_device* device, rachis_handle buffer, uint64_t offset, void* bytes, uint64_t size, rachis_error* error);
    RACHIS_API rachis_status rachis_buffer_map(rachis_device* device,
                                               rachis_handle buffer,
                                               uint64_t offset,
                                               uint64_t size,
                                               rachis_mapped_memory* output,
                                               rachis_error* error);
    RACHIS_API rachis_status rachis_buffer_unmap(rachis_device* device, rachis_handle buffer, rachis_error* error);
    RACHIS_API rachis_status rachis_buffer_flush_mapped_ranges(rachis_device* device,
                                                               rachis_handle buffer,
                                                               const rachis_mapped_range* ranges,
                                                               uint32_t range_count,
                                                               rachis_error* error);
    RACHIS_API rachis_status rachis_buffer_invalidate_mapped_ranges(rachis_device* device,
                                                                    rachis_handle buffer,
                                                                    const rachis_mapped_range* ranges,
                                                                    uint32_t range_count,
                                                                    rachis_error* error);

    enum
    {
        RACHIS_HOST_IMAGE_MEMORY_DEVICE_LOCAL = 0,
        RACHIS_HOST_IMAGE_MEMORY_HOST_CACHED = 1
    };

    /* Tightly packed RGBA8/BGRA8, all layers of each mip before the next mip. */
    RACHIS_API rachis_status rachis_texture_create_with_data(rachis_device* device,
                                                             const rachis_texture_desc* desc,
                                                             const void* bytes,
                                                             uint64_t size,
                                                             uint32_t memory,
                                                             rachis_handle* output,
                                                             rachis_error* error);
    /* Wait for prior GPU use and return every subresource to COMMON before reading. */
    RACHIS_API rachis_status rachis_texture_read_data(
        rachis_device* device, rachis_handle texture, void* bytes, uint64_t size, rachis_error* error);
    RACHIS_API rachis_status rachis_texture_create(rachis_device* device,
                                                   const rachis_texture_desc* desc,
                                                   rachis_handle* output,
                                                   rachis_error* error);
    RACHIS_API rachis_status rachis_texture_destroy(rachis_device* device, rachis_handle texture, rachis_error* error);

    RACHIS_API rachis_status rachis_texture_lease_acquire(rachis_device* device,
                                                          rachis_handle texture,
                                                          rachis_handle* lease,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_texture_lease_release(rachis_device* device,
                                                          rachis_handle lease,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_texture_view_create(rachis_device* device,
                                                        const rachis_texture_view_desc* desc,
                                                        rachis_handle* output,
                                                        rachis_error* error);
    RACHIS_API rachis_status rachis_texture_view_destroy(rachis_device* device,
                                                         rachis_handle view,
                                                         rachis_error* error);
    RACHIS_API rachis_status rachis_texture_query_transfer_layout(rachis_device* device,
                                                                  rachis_handle texture,
                                                                  const rachis_buffer_texture_region* region,
                                                                  rachis_texture_transfer_layout* output,
                                                                  rachis_error* error);

    RACHIS_API rachis_status rachis_command_pool_create(rachis_device* device,
                                                        const rachis_command_pool_desc* desc,
                                                        rachis_handle* output,
                                                        rachis_error* error);
    RACHIS_API rachis_status rachis_command_pool_destroy(rachis_device* device,
                                                         rachis_handle pool,
                                                         rachis_error* error);
    RACHIS_API rachis_status rachis_command_acquire(rachis_device* device,
                                                    rachis_handle pool,
                                                    rachis_handle* output,
                                                    rachis_error* error);
    RACHIS_API rachis_status rachis_command_copy_buffer(rachis_device* device,
                                                        rachis_handle command,
                                                        rachis_handle source,
                                                        rachis_handle destination,
                                                        uint64_t source_offset,
                                                        uint64_t destination_offset,
                                                        uint64_t size,
                                                        rachis_error* error);
    RACHIS_API rachis_status rachis_command_copy_buffer_to_texture(rachis_device* device,
                                                                   rachis_handle command,
                                                                   const rachis_buffer_texture_copy_desc* desc,
                                                                   rachis_error* error);
    RACHIS_API rachis_status rachis_command_copy_texture_to_buffer(rachis_device* device,
                                                                   rachis_handle command,
                                                                   const rachis_buffer_texture_copy_desc* desc,
                                                                   rachis_error* error);
    RACHIS_API rachis_status rachis_command_fill_buffer(rachis_device* device,
                                                        rachis_handle command,
                                                        rachis_handle buffer,
                                                        uint64_t offset,
                                                        uint64_t size,
                                                        uint32_t value,
                                                        rachis_error* error);
    RACHIS_API rachis_status rachis_command_clear_texture(rachis_device* device,
                                                          rachis_handle command,
                                                          const rachis_texture_clear_desc* desc,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_command_clear_storage_texture(rachis_device* device,
                                                                  rachis_handle command,
                                                                  rachis_handle view,
                                                                  const rachis_storage_texture_clear_value* value,
                                                                  rachis_error* error);

    RACHIS_API rachis_status rachis_command_barriers(rachis_device* device,
                                                     rachis_handle command,
                                                     const rachis_barrier_batch* batch,
                                                     rachis_error* error);

    RACHIS_API rachis_status rachis_command_begin_rendering(rachis_device* device,
                                                            rachis_handle command,
                                                            const rachis_rendering_desc* desc,
                                                            rachis_error* error);
    RACHIS_API rachis_status rachis_command_end_rendering(rachis_device* device,
                                                          rachis_handle command,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_command_discard(rachis_device* device, rachis_handle command, rachis_error* error);
    RACHIS_API rachis_status rachis_command_submit(rachis_device* device,
                                                   rachis_handle command,
                                                   rachis_handle* timeline,
                                                   rachis_error* error);
    RACHIS_API rachis_status rachis_timeline_wait(rachis_device* device, rachis_handle timeline, rachis_error* error);
    RACHIS_API rachis_status rachis_timeline_release(rachis_device* device,
                                                     rachis_handle timeline,
                                                     rachis_error* error);

    RACHIS_API rachis_status rachis_binding_layout_create(rachis_device* device,
                                                          const rachis_binding_layout_desc* desc,
                                                          rachis_handle* output,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_binding_layout_destroy(rachis_device* device,
                                                           rachis_handle layout,
                                                           rachis_error* error);
    RACHIS_API rachis_status rachis_binding_pool_create(rachis_device* device,
                                                        const rachis_binding_pool_desc* desc,
                                                        rachis_handle* output,
                                                        rachis_error* error);
    RACHIS_API rachis_status rachis_binding_pool_destroy(rachis_device* device,
                                                         rachis_handle pool,
                                                         rachis_error* error);
    RACHIS_API rachis_status rachis_binding_set_create(rachis_device* device,
                                                       const rachis_binding_set_desc* desc,
                                                       rachis_handle* output,
                                                       rachis_error* error);
    RACHIS_API rachis_status rachis_binding_set_update(rachis_device* device,
                                                       rachis_handle set,
                                                       const rachis_binding_set_update_desc* desc,
                                                       rachis_error* error);
    RACHIS_API rachis_status rachis_binding_set_destroy(rachis_device* device, rachis_handle set, rachis_error* error);
    RACHIS_API rachis_status rachis_upscaler_query_render_sizes(rachis_device* device,
                                                                uint32_t quality,
                                                                rachis_upscaler_extent extent,
                                                                rachis_upscaler_render_sizes* output,
                                                                rachis_error* error);
    RACHIS_API rachis_status rachis_upscaler_create(rachis_device* device,
                                                    const rachis_upscaler_desc* desc,
                                                    rachis_handle* output,
                                                    rachis_error* error);
    RACHIS_API rachis_status rachis_upscaler_destroy(rachis_device* device, rachis_handle handle, rachis_error* error);
    RACHIS_API rachis_status rachis_command_upscale(rachis_device* device,
                                                    rachis_handle command,
                                                    rachis_handle handle,
                                                    const rachis_upscale_desc* desc,
                                                    rachis_error* error);
    RACHIS_API rachis_status rachis_sampler_create(rachis_device* device,
                                                   const rachis_sampler_desc* desc,
                                                   rachis_handle* output,
                                                   rachis_error* error);
    RACHIS_API rachis_status rachis_sampler_destroy(rachis_device* device, rachis_handle sampler, rachis_error* error);
    RACHIS_API rachis_status rachis_shader_module_create(rachis_device* device,
                                                         const rachis_shader_module_desc* desc,
                                                         rachis_handle* output,
                                                         rachis_error* error);
    RACHIS_API rachis_status rachis_shader_module_destroy(rachis_device* device,
                                                          rachis_handle shader,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_shader_module_get_interface(rachis_device* device,
                                                                rachis_handle shader,
                                                                rachis_shader_module_interface* output,
                                                                rachis_error* error);
    RACHIS_API rachis_status rachis_pipeline_layout_create(rachis_device* device,
                                                           const rachis_pipeline_layout_desc* desc,
                                                           rachis_handle* output,
                                                           rachis_error* error);
    RACHIS_API rachis_status rachis_pipeline_layout_destroy(rachis_device* device,
                                                            rachis_handle layout,
                                                            rachis_error* error);
    RACHIS_API rachis_status rachis_compute_pipeline_create(rachis_device* device,
                                                            const rachis_compute_pipeline_desc* desc,
                                                            rachis_handle* output,
                                                            rachis_error* error);
    RACHIS_API rachis_status rachis_graphics_pipeline_create(rachis_device* device,
                                                             const rachis_graphics_pipeline_desc* desc,
                                                             rachis_handle* output,
                                                             rachis_error* error);
    RACHIS_API rachis_status rachis_pipeline_destroy(rachis_device* device,
                                                     rachis_handle pipeline,
                                                     rachis_error* error);
    RACHIS_API rachis_status rachis_command_bind_compute_pipeline(rachis_device* device,
                                                                  rachis_handle command,
                                                                  rachis_handle pipeline,
                                                                  rachis_error* error);
    RACHIS_API rachis_status rachis_command_bind_graphics_pipeline(rachis_device* device,
                                                                   rachis_handle command,
                                                                   rachis_handle pipeline,
                                                                   rachis_error* error);
    RACHIS_API rachis_status rachis_command_bind_graphics_set(
        rachis_device* device, rachis_handle command, uint32_t set_index, rachis_handle set, rachis_error* error);
    RACHIS_API rachis_status rachis_command_set_graphics_push_constants(rachis_device* device,
                                                                        rachis_handle command,
                                                                        uint32_t visibility,
                                                                        uint32_t offset,
                                                                        const void* data,
                                                                        uint32_t size,
                                                                        rachis_error* error);
    RACHIS_API rachis_status rachis_command_set_viewport(rachis_device* device,
                                                         rachis_handle command,
                                                         const rachis_viewport* viewport,
                                                         rachis_error* error);
    RACHIS_API rachis_status rachis_command_set_scissor(rachis_device* device,
                                                        rachis_handle command,
                                                        const rachis_scissor* scissor,
                                                        rachis_error* error);
    RACHIS_API rachis_status rachis_command_set_stencil_reference(
        rachis_device* device, rachis_handle command, uint32_t face, uint32_t reference, rachis_error* error);
    RACHIS_API rachis_status rachis_command_draw(rachis_device* device,
                                                 rachis_handle command,
                                                 uint32_t vertex_count,
                                                 uint32_t instance_count,
                                                 uint32_t first_vertex,
                                                 uint32_t first_instance,
                                                 rachis_error* error);
    RACHIS_API rachis_status rachis_command_bind_vertex_buffers(rachis_device* device,
                                                                rachis_handle command,
                                                                uint32_t first_slot,
                                                                const rachis_vertex_buffer_binding* bindings,
                                                                uint32_t binding_count,
                                                                rachis_error* error);
    RACHIS_API rachis_status rachis_command_bind_index_buffer(rachis_device* device,
                                                              rachis_handle command,
                                                              rachis_handle buffer,
                                                              uint32_t index_format,
                                                              uint64_t offset,
                                                              rachis_error* error);
    RACHIS_API rachis_status rachis_command_draw_indexed(rachis_device* device,
                                                         rachis_handle command,
                                                         uint32_t index_count,
                                                         uint32_t instance_count,
                                                         uint32_t first_index,
                                                         int32_t base_vertex,
                                                         uint32_t first_instance,
                                                         rachis_error* error);
    RACHIS_API rachis_status rachis_command_draw_indirect(rachis_device* device,
                                                          rachis_handle command,
                                                          const rachis_indirect_draw_desc* desc,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_command_draw_indexed_indirect(rachis_device* device,
                                                                  rachis_handle command,
                                                                  const rachis_indirect_draw_desc* desc,
                                                                  rachis_error* error);
    RACHIS_API rachis_status rachis_command_dispatch_mesh(
        rachis_device* device, rachis_handle command, uint32_t x, uint32_t y, uint32_t z, rachis_error* error);
    RACHIS_API rachis_status rachis_command_dispatch_mesh_indirect(rachis_device* device,
                                                                   rachis_handle command,
                                                                   const rachis_indirect_mesh_dispatch_desc* desc,
                                                                   rachis_error* error);
    RACHIS_API rachis_status rachis_command_bind_compute_set(
        rachis_device* device, rachis_handle command, uint32_t set_index, rachis_handle set, rachis_error* error);
    RACHIS_API rachis_status rachis_command_set_compute_push_constants(rachis_device* device,
                                                                       rachis_handle command,
                                                                       uint32_t offset,
                                                                       const void* data,
                                                                       uint32_t size,
                                                                       rachis_error* error);
    RACHIS_API rachis_status rachis_command_dispatch(
        rachis_device* device, rachis_handle command, uint32_t x, uint32_t y, uint32_t z, rachis_error* error);
    RACHIS_API rachis_status rachis_command_dispatch_indirect(rachis_device* device,
                                                              rachis_handle command,
                                                              const rachis_indirect_dispatch_desc* desc,
                                                              rachis_error* error);
    RACHIS_API rachis_status rachis_command_begin_conditional_execution(rachis_device* device,
                                                                        rachis_handle command,
                                                                        const rachis_conditional_execution_desc* desc,
                                                                        rachis_error* error);
    RACHIS_API rachis_status rachis_command_end_conditional_execution(rachis_device* device,
                                                                      rachis_handle command,
                                                                      rachis_error* error);
    RACHIS_API rachis_status rachis_timestamp_pool_create(rachis_device* device,
                                                          const rachis_timestamp_pool_desc* desc,
                                                          rachis_handle* output,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_query_pool_destroy(rachis_device* device, rachis_handle pool, rachis_error* error);

    RACHIS_API rachis_status rachis_command_reset_queries(rachis_device* device,
                                                          rachis_handle command,
                                                          rachis_handle pool,
                                                          uint32_t first_query,
                                                          uint32_t query_count,
                                                          rachis_error* error);
    RACHIS_API rachis_status rachis_command_write_timestamp(
        rachis_device* device, rachis_handle command, rachis_handle pool, uint32_t query_index, rachis_error* error);
    RACHIS_API rachis_status rachis_command_resolve_timestamps(rachis_device* device,
                                                               rachis_handle command,
                                                               rachis_handle pool,
                                                               uint32_t first_query,
                                                               uint32_t query_count,
                                                               rachis_handle destination,
                                                               uint64_t destination_offset,
                                                               rachis_error* error);

    RACHIS_API rachis_status rachis_surface_create(rachis_device* device,
                                                   const rachis_surface_desc* desc,
                                                   rachis_handle* output,
                                                   rachis_error* error);
    RACHIS_API rachis_status rachis_surface_query_capabilities(rachis_device* device,
                                                               rachis_handle surface,
                                                               rachis_surface_capabilities* output,
                                                               rachis_error* error);
    RACHIS_API rachis_status rachis_surface_destroy(rachis_device* device, rachis_handle surface, rachis_error* error);
    RACHIS_API rachis_status rachis_swapchain_create(rachis_device* device,
                                                     const rachis_swapchain_desc* desc,
                                                     rachis_handle* output,
                                                     rachis_error* error);
    RACHIS_API rachis_status rachis_swapchain_destroy(rachis_device* device,
                                                      rachis_handle swapchain,
                                                      rachis_error* error);
    RACHIS_API rachis_status rachis_swapchain_resize(
        rachis_device* device, rachis_handle swapchain, uint32_t width, uint32_t height, rachis_error* error);
    RACHIS_API rachis_status rachis_swapchain_acquire(rachis_device* device,
                                                      rachis_handle swapchain,
                                                      rachis_swapchain_image* output,
                                                      rachis_error* error);
    RACHIS_API rachis_status rachis_swapchain_acquire_for(rachis_device* device,
                                                          rachis_handle swapchain,
                                                          uint64_t timeout_ns,
                                                          rachis_swapchain_image* output,
                                                          rachis_error* error);

    typedef struct rachis_swapchain_presentation_progress
    {
        uint32_t struct_size;
        uint32_t supported;
        uint64_t generation;
        uint64_t submitted_sequence;
        uint64_t displayed_sequence;
    } rachis_swapchain_presentation_progress;
    RACHIS_API rachis_status
    rachis_swapchain_query_presentation_progress(rachis_device* device,
                                                 rachis_handle swapchain,
                                                 rachis_swapchain_presentation_progress* output,
                                                 rachis_error* error);

#define RACHIS_PRESENT_TIMING_MIN_HISTORY 64U

    enum
    {
        RACHIS_PRESENT_TIMING_DISPLAYED = 1U << 0U,
        RACHIS_PRESENT_TIMING_DROPPED = 1U << 1U,
        RACHIS_PRESENT_TIMING_ESTIMATED = 1U << 2U,
        RACHIS_PRESENT_TIMING_HIDDEN = 1U << 3U
    };

    typedef struct rachis_present_timing
    {
        uint64_t present_sequence;
        uint64_t present_time;
        uint32_t flags;
        uint32_t reserved0;
    } rachis_present_timing;

    typedef struct rachis_swapchain_present_timings
    {
        uint32_t struct_size;
        uint32_t cpu_clock;
        uint64_t cpu_frequency;
        uint64_t generation;
        uint64_t submitted_sequence;
        uint64_t settled_sequence;
        uint64_t first_available_sequence;
        uint64_t refresh_interval_ns;
        uint64_t max_refresh_interval_ns;
        uint32_t record_count;
        uint32_t reserved0;
    } rachis_swapchain_present_timings;

    RACHIS_API rachis_status rachis_swapchain_query_present_timings(rachis_device* device,
                                                                    rachis_handle swapchain,
                                                                    uint64_t first_sequence,
                                                                    rachis_present_timing* records,
                                                                    uint32_t capacity,
                                                                    rachis_swapchain_present_timings* output,
                                                                    rachis_error* error);

    RACHIS_API rachis_status rachis_swapchain_cancel(rachis_device* device,
                                                     rachis_handle swapchain,
                                                     rachis_error* error);

    RACHIS_API rachis_status rachis_swapchain_present(rachis_device* device,
                                                      rachis_handle swapchain,
                                                      rachis_handle render_complete,
                                                      uint32_t* present_status,
                                                      rachis_error* error);

    enum
    {
        RACHIS_TIMELINE_STATUS_PENDING = 0,
        RACHIS_TIMELINE_STATUS_COMPLETE = 1
    };

    RACHIS_API rachis_status rachis_timeline_query(rachis_device* device,
                                                   rachis_handle timeline,
                                                   uint32_t* status,
                                                   rachis_error* error);
    RACHIS_API rachis_status rachis_timeline_wait_for(
        rachis_device* device, rachis_handle timeline, uint64_t timeout_ns, uint32_t* status, rachis_error* error);

    enum
    {
        RACHIS_CPU_CLOCK_NONE = 0,
        RACHIS_CPU_CLOCK_QUERY_PERFORMANCE_COUNTER = 1,
        RACHIS_CPU_CLOCK_MONOTONIC = 2,
        RACHIS_CPU_CLOCK_MACH_ABSOLUTE_TIME = 3
    };

    typedef struct rachis_timestamp_calibration
    {
        uint32_t struct_size;
        uint32_t cpu_clock;
        uint64_t gpu_timestamp;
        uint64_t gpu_frequency;
        uint64_t cpu_timestamp;
        uint64_t cpu_frequency;
        uint64_t max_deviation_ns;
    } rachis_timestamp_calibration;

    RACHIS_API rachis_status rachis_queue_timestamp_valid_bits(rachis_device* device,
                                                               uint32_t queue_type,
                                                               uint32_t* output,
                                                               rachis_error* error);
    RACHIS_API rachis_status rachis_queue_calibrate_timestamps(rachis_device* device,
                                                               uint32_t queue_type,
                                                               rachis_timestamp_calibration* output,
                                                               rachis_error* error);

    typedef struct rachis_memory_budget
    {
        uint32_t struct_size;
        uint32_t reserved0;
        uint64_t local_budget;
        uint64_t local_usage;
        uint64_t non_local_budget;
        uint64_t non_local_usage;
    } rachis_memory_budget;

    RACHIS_API rachis_status rachis_device_memory_budget(rachis_device* device,
                                                         rachis_memory_budget* output,
                                                         rachis_error* error);

#ifdef __cplusplus
}
#endif

#endif
