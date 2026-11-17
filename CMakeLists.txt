
cmake_minimum_required(VERSION 3.20)

project(SanAnSkateasTrickHUD LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

FetchContent_Declare(
    MinHook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG v1.3.4
    GIT_SHALLOW TRUE
)

FetchContent_MakeAvailable(MinHook)

FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG master
    GIT_SHALLOW TRUE
)

FetchContent_MakeAvailable(stb)

add_library(SanAnSkateasTrickHUD SHARED
    src/main.cpp
)

target_include_directories(SanAnSkateasTrickHUD PRIVATE
    ${stb_SOURCE_DIR}
)

target_compile_definitions(SanAnSkateasTrickHUD PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(SanAnSkateasTrickHUD PRIVATE
    minhook
    d3d9
)

set_target_properties(SanAnSkateasTrickHUD PROPERTIES
    PREFIX ""
    SUFFIX ".asi"
    OUTPUT_NAME "SanAnSkateasTrickHUD"
)
