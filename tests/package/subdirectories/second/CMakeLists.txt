if(NOT TARGET Rachis::RHI)
    find_package(Rachis 0.9 CONFIG REQUIRED)
endif()
add_fill_library(RachisShaderSecond)
