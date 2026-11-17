
cmake_minimum_required(VERSION 3.20)

project(SanAnSkateasTrickHUD LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(SanAnSkateasTrickHUD SHARED
    src/main.cpp
)

target_compile_definitions(SanAnSkateasTrickHUD PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

set_target_properties(SanAnSkateasTrickHUD PROPERTIES
    PREFIX ""
    SUFFIX ".asi"
    OUTPUT_NAME "SanAnSkateasTrickHUD"
)
