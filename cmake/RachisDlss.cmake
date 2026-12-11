if(APPLE)
    message(FATAL_ERROR "RACHIS_ENABLE_DLSS is unavailable on macOS. Configure with RACHIS_ENABLE_DLSS=OFF.")
endif()

string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" rachis_ngx_processor)
if(rachis_ngx_processor MATCHES "^(x86_64|amd64)$")
    set(rachis_ngx_arch x86_64)
elseif(rachis_ngx_processor MATCHES "^(aarch64|arm64)$")
    set(rachis_ngx_arch aarch64)
else()
    message(FATAL_ERROR "The DLSS SDK has no NGX library for ${CMAKE_SYSTEM_PROCESSOR}.")
endif()

# NVIDIA DLSS v310.9.16.
FetchContent_Declare(RachisDlss
    URL https://codeload.github.com/NVIDIA/DLSS/tar.gz/9981c6350dc58c0ce21f024fd65e31e851c31689
    URL_HASH SHA256=701cec0cd869566b9f3deb7a30b318521f8f1e2b2fb73081741ea5427ae94dca
)
FetchContent_MakeAvailable(RachisDlss)
list(APPEND rachis_fetched_dependencies RachisDlss)

set(rachis_ngx_dir "${rachisdlss_SOURCE_DIR}/lib/${CMAKE_SYSTEM_NAME}_${rachis_ngx_arch}")
add_library(RachisNgx STATIC IMPORTED GLOBAL)
set_target_properties(RachisNgx PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${rachisdlss_SOURCE_DIR}/include")
if(WIN32)
    set(rachis_ngx_archive_dir "${rachis_ngx_dir}")
    if(rachis_ngx_arch STREQUAL "x86_64")
        string(APPEND rachis_ngx_archive_dir "/x64")
    endif()
    set_target_properties(RachisNgx PROPERTIES
        IMPORTED_LOCATION "${rachis_ngx_archive_dir}/nvsdk_ngx_d.lib"
        IMPORTED_LOCATION_DEBUG "${rachis_ngx_archive_dir}/nvsdk_ngx_d_dbg.lib")
    set(rachis_dlss_runtime "${rachis_ngx_dir}/rel/nvngx_dlss.dll")
else()
    set_target_properties(RachisNgx PROPERTIES
        IMPORTED_LOCATION "${rachis_ngx_dir}/libnvsdk_ngx.a"
        INTERFACE_LINK_LIBRARIES "stdc++;${CMAKE_DL_LIBS}")
    set(rachis_ngx_system_libraries stdc++ ${CMAKE_DL_LIBS})
    set(rachis_dlss_runtime "${rachis_ngx_dir}/rel/libnvidia-ngx-dlss.so.310.9.16")
endif()


try_compile(rachis_ngx_links
    SOURCE_FROM_CONTENT rachis_ngx_link.cpp
        "#include <nvsdk_ngx.h>
int main() { return NVSDK_NGX_UpdateFeature(nullptr, NVSDK_NGX_Feature_SuperSampling); }"
    LINK_LIBRARIES RachisNgx
    OUTPUT_VARIABLE rachis_ngx_link_output)
if(NOT rachis_ngx_links)
    message(FATAL_ERROR "Could not link the NVIDIA NGX SDK:
${rachis_ngx_link_output}")
endif()
