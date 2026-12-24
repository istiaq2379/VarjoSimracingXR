# Configuration subsystem (frontend-dev): srxr_config (SR-14, IF-06).
# Today: the JSON reader and writer (Json/JsonValue) that every config file goes through,
# the JSON Schema checker (Json/JsonSchema, UT-18) and ConfigStore, the config folder
# %LOCALAPPDATA%\SimRacingXR\config (UT-03), and ConfigLoader, which loads each file,
# checks it against its schema and keeps the last good one (UT-02, UT-18), and
# EmbeddedConfig, the copies of the schemas and default files built into the library,
# and RigConfig, the mask primitives of rig.json (UT-01). Links srxr_detection
# (src/detection) for MaskGeometry's primitive types.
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

get_filename_component(SRXR_CONFIG_REPO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

# EmbeddedConfig: schemas/rig.schema.json and config/rig.json go into a generated
# source file as byte arrays, so the layer inside the game never looks for a schema on
# disk (EmbeddedConfig/EmbeddedConfig.h). Byte arrays rather than string literals:
# MSVC caps a string literal at 16 KiB. The configure step re-runs when a file changes.
function(srxr_config_embed_bytes file out_var)
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "srxr_config: ${file} is missing; it is embedded into the library")
    endif()
    file(READ "${file}" _hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _bytes "${_hex}")
    # 16 bytes a line, so no source line gets long.
    string(REPEAT "0x[0-9a-f][0-9a-f]," 16 _sixteen)
    string(REGEX REPLACE "(${_sixteen})" "\\1\n" _bytes "${_bytes}")
    set(${out_var} "${_bytes}" PARENT_SCOPE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
endfunction()
srxr_config_embed_bytes("${SRXR_CONFIG_REPO_DIR}/schemas/rig.schema.json" SRXR_RIG_SCHEMA_BYTES)
srxr_config_embed_bytes("${SRXR_CONFIG_REPO_DIR}/config/rig.json" SRXR_RIG_DEFAULT_BYTES)
set(SRXR_CONFIG_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated/EmbeddedConfigData.cpp")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/EmbeddedConfig/EmbeddedConfigData.cpp.in" "${SRXR_CONFIG_GENERATED}" @ONLY)

# srxr_detection (model-algorithm-dev's src/detection): RigConfig hands out masks as
# MaskGeometry primitives. Built on its own, this project adds it. Under a parent
# project the parent must add src/detection itself, before or after this folder
# (tests/unit adds it after; src/frontend and src/varjo before). A deferred call at the
# end of the parent's top-level folder only checks that it did: CMake doesn't allow
# add_subdirectory during deferred execution, so it can't add it there.
# target_link_libraries below names the target before it exists; CMake resolves the
# name at generate time.
get_filename_component(_srxr_config_src_dir "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
function(_srxr_config_check_detection)
    if(NOT TARGET srxr_detection)
        message(FATAL_ERROR "srxr_config links srxr_detection, but the project that added src/config never added "
                            "src/detection. Add it there: if(NOT TARGET srxr_detection) add_subdirectory(<src>/detection ...) endif()")
    endif()
endfunction()
if(NOT TARGET srxr_detection)
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        add_subdirectory("${_srxr_config_src_dir}/detection" "${CMAKE_CURRENT_BINARY_DIR}/detection" EXCLUDE_FROM_ALL)
    else()
        cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _srxr_config_check_detection)
    endif()
endif()

add_library(srxr_config STATIC
    Json/JsonValue.cpp
    Json/JsonSchema.cpp
    ConfigStore/ConfigStore.cpp
    ConfigLoader/ConfigLoader.cpp
    RigConfig/RigConfig.cpp
    "${SRXR_CONFIG_GENERATED}")
target_include_directories(srxr_config PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Json"
    "${CMAKE_CURRENT_SOURCE_DIR}/ConfigStore"
    "${CMAKE_CURRENT_SOURCE_DIR}/ConfigLoader"
    "${CMAKE_CURRENT_SOURCE_DIR}/EmbeddedConfig"
    "${CMAKE_CURRENT_SOURCE_DIR}/RigConfig")
target_link_libraries(srxr_config PUBLIC srxr_detection)
target_compile_features(srxr_config PUBLIC cxx_std_17)

if(MSVC)
    target_compile_options(srxr_config PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(srxr_config PRIVATE -Wall -Wextra -Wpedantic)
endif()
