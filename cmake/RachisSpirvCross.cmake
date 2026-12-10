# Compiled under a private namespace so a program that links its own SPIRV-Cross does not clash with it.
set(RACHIS_SPIRV_CROSS_TAG "vulkan-sdk-1.4.350.1")
set(rachis_spirv_cross_commit 1a6169566c73d3da552748fc372fe2bbb856e46e)

FetchContent_Declare(
    RachisSpirvCross
    GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Cross.git
    GIT_TAG ${rachis_spirv_cross_commit}
    SOURCE_SUBDIR rachis-sources-only
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(RachisSpirvCross)
list(APPEND rachis_fetched_dependencies RachisSpirvCross)

set(rachis_spirv_cross_sources
    "${rachisspirvcross_SOURCE_DIR}/spirv_cfg.cpp"
    "${rachisspirvcross_SOURCE_DIR}/spirv_cross.cpp"
    "${rachisspirvcross_SOURCE_DIR}/spirv_cross_parsed_ir.cpp"
    "${rachisspirvcross_SOURCE_DIR}/spirv_glsl.cpp"
    "${rachisspirvcross_SOURCE_DIR}/spirv_parser.cpp"
)
if(RACHIS_ENABLE_METAL)
    list(APPEND rachis_spirv_cross_sources "${rachisspirvcross_SOURCE_DIR}/spirv_msl.cpp")
endif()
if(RACHIS_ENABLE_D3D12)
    list(APPEND rachis_spirv_cross_sources "${rachisspirvcross_SOURCE_DIR}/spirv_hlsl.cpp")
endif()

add_library(RachisSpirvCross OBJECT ${rachis_spirv_cross_sources})
target_compile_features(RachisSpirvCross PRIVATE cxx_std_17)
set(rachis_spirv_cross_definitions
    SPIRV_CROSS_NAMESPACE_OVERRIDE=rachis_spirv_cross
    SPIRV_CROSS_SPV_HEADER_NAMESPACE_OVERRIDE=rachis_spv)
target_compile_definitions(RachisSpirvCross PUBLIC ${rachis_spirv_cross_definitions})
target_include_directories(RachisSpirvCross PUBLIC "${rachisspirvcross_SOURCE_DIR}")
set_target_properties(RachisSpirvCross PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(RachisSpirvCross PRIVATE /W0)
else()
    target_compile_options(RachisSpirvCross PRIVATE -w)
endif()
