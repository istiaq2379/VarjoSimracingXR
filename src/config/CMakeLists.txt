# Configuration subsystem (frontend-dev): srxr_config (SR-14, IF-06).
# Today: the JSON reader and writer (Json/JsonValue) that every config file goes through,
# the JSON Schema checker (Json/JsonSchema, UT-18) and ConfigStore, the config folder
# %LOCALAPPDATA%\SimRacingXR\config (UT-03), and ConfigLoader, which loads each file,
# checks it against its schema and keeps the last good one (UT-02, UT-18).
#
# Plain C++17 with no OpenXR, Varjo, D3D or third-party headers, so CI unit-tests it
# without a headset. Builds on its own (cmake -S src/config -B build/config) or through
# add_subdirectory from another project (src/frontend, src/varjo, tests/unit), each of
# which adds it only when the srxr_config target doesn't exist yet.
cmake_minimum_required(VERSION 3.20)
project(SimRacingXRConfig VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

add_library(srxr_config STATIC
    Json/JsonValue.cpp
    Json/JsonSchema.cpp
    ConfigStore/ConfigStore.cpp
    ConfigLoader/ConfigLoader.cpp)
target_include_directories(srxr_config PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Json"
    "${CMAKE_CURRENT_SOURCE_DIR}/ConfigStore"
    "${CMAKE_CURRENT_SOURCE_DIR}/ConfigLoader")
target_compile_features(srxr_config PUBLIC cxx_std_17)

if(MSVC)
    target_compile_options(srxr_config PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(srxr_config PRIVATE -Wall -Wextra -Wpedantic)
endif()
