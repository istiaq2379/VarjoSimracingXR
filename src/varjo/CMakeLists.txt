# Varjo integration subsystem (varjo-xr4-integration-dev).
# Today: FrameHook, the OpenXR API layer (IF-01, build step 3), and MaskRenderer, which
# cuts the masks into the game's frame: rig.json's masks, live (M4), or the M3 test box
# (SR-01, SR-14, UT-14, UT-15, IT-03).
#
# Builds on its own (cmake -S src/varjo -B build/varjo) or through add_subdirectory
# from another project such as tests/unit.
cmake_minimum_required(VERSION 3.20)
project(SimRacingXRVarjo VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

option(SRXR_BUILD_LAYER_DLL "Build the API layer DLL and its manifest" ON)

# OpenXR SDK headers (1.1.54), vendored with the bench until the third-party code gets its own folder.
get_filename_component(_srxr_repo_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(SRXR_OPENXR_INCLUDE "${_srxr_repo_root}/varjo-openxr/vendor/OpenXR/include" CACHE PATH "OpenXR SDK include folder")

# The layer's identity (IF-01, IF-10): SRXR_LAYER_NAME, SRXR_LAYER_ENABLE_ENV and
# SRXR_LAYER_DISABLE_ENV. The manifest, openxr-integration-dev's registration, the code
# and the bench all take these names from LayerIdentity.cmake.
include("${CMAKE_CURRENT_LIST_DIR}/LayerIdentity.cmake")
set(SRXR_LAYER_TARGET "SimRacingXR_Layer")

# Build step 3 development registration: the implicit layer loads only in a process
# whose environment sets SRXR_LAYER_ENABLE_ENV (iRacing for the spike), until
# GameProfiles decides per game (IF-10). Turn off for a release manifest.
option(SRXR_LAYER_REQUIRE_ENABLE_ENV "Load the layer only where ${SRXR_LAYER_ENABLE_ENV} is set" ON)
if(SRXR_LAYER_REQUIRE_ENABLE_ENV)
    set(SRXR_LAYER_ENABLE_ENV_ENTRY "\"enable_environment\": \"${SRXR_LAYER_ENABLE_ENV}\",")
else()
    set(SRXR_LAYER_ENABLE_ENV_ENTRY "")
endif()

# srxr_detection (model-algorithm-dev's src/detection): MaskGeometry builds the box mesh,
# RigMath has the pose types. Built on its own, this project adds it. Under a parent
# project the parent may add src/detection itself, possibly after this folder (tests/unit
# adds varjo first, then detection), so the add waits for the end of the parent's
# top-level folder and happens only if nobody added it by then. target_link_libraries
# below names the target before it exists; CMake resolves the name at generate time.
get_filename_component(_srxr_src_dir "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
function(_srxr_varjo_ensure_detection)
    if(NOT TARGET srxr_detection)
        get_property(_dir GLOBAL PROPERTY SRXR_VARJO_DETECTION_DIR)
        add_subdirectory("${_dir}" "${CMAKE_BINARY_DIR}/srxr-varjo-detection" EXCLUDE_FROM_ALL)
    endif()
    get_property(_runtime GLOBAL PROPERTY SRXR_VARJO_STATIC_RUNTIME)
    if(_runtime)
        set_property(TARGET srxr_detection PROPERTY MSVC_RUNTIME_LIBRARY "${_runtime}")
    endif()
endfunction()
if(NOT TARGET srxr_detection)
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        add_subdirectory("${_srxr_src_dir}/detection" "${CMAKE_CURRENT_BINARY_DIR}/detection" EXCLUDE_FROM_ALL)
    else()
        set_property(GLOBAL PROPERTY SRXR_VARJO_DETECTION_DIR "${_srxr_src_dir}/detection")
        cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _srxr_varjo_ensure_detection)
    endif()
endif()

# srxr_config (frontend-dev's src/config): ConfigLoader and RigConfig, so the layer reads
# rig.json (M4, IF-06). Added here only when no other project added it already
# (src/frontend and tests/unit check the same). It links srxr_detection, which the block
# above provides, and embeds schemas/rig.schema.json and config/rig.json at configure time.
if(NOT TARGET srxr_config)
    add_subdirectory("${_srxr_src_dir}/config" "${CMAKE_CURRENT_BINARY_DIR}/config" EXCLUDE_FROM_ALL)
endif()

# FrameHook core and the mask renderer, as a static library so unit tests link the
# same code as the DLL. D3D11MaskRenderer.cpp is a stub off Windows. Nothing is
# imported from d3d11.dll or d3dcompiler_47.dll: the renderer works through the game's
# device and loads the shader compiler at session start (see D3D11MaskRenderer.h).
add_library(srxr_framehook STATIC
    FrameHook/FrameHookLayer.cpp
    FrameHook/FrameHookMasking.cpp
    FrameHook/FrameHookSettings.cpp
    FrameHook/FrameTimer.cpp
    FrameHook/LayerLog.cpp
    FrameHook/LayerMasks.cpp
    FrameHook/MaskSettings.cpp
    FrameHook/RigMasks.cpp
    FrameHook/MaskSettingsWatcher.cpp
    MaskRenderer/D3D11MaskRenderer.cpp
    MaskRenderer/MaskFormats.cpp)
target_include_directories(srxr_framehook PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/FrameHook"
    "${CMAKE_CURRENT_SOURCE_DIR}/MaskRenderer"
    "${SRXR_OPENXR_INCLUDE}")
target_compile_definitions(srxr_framehook PUBLIC
    XR_NO_PROTOTYPES  # a layer never calls the loader directly
    SRXR_LAYER_NAME="${SRXR_LAYER_NAME}")
set_target_properties(srxr_framehook PROPERTIES POSITION_INDEPENDENT_CODE ON)
find_package(Threads REQUIRED)
target_link_libraries(srxr_framehook PUBLIC Threads::Threads srxr_detection srxr_config)
if(MSVC)
    target_compile_options(srxr_framehook PRIVATE /W4 /permissive-)
else()
    target_compile_options(srxr_framehook PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(SRXR_BUILD_LAYER_DLL)
    add_library(${SRXR_LAYER_TARGET} SHARED FrameHook/LayerEntry.cpp)
    # Static C++ runtime: inside a game the layer must not use whichever msvcp140.dll
    # the game loads. An older one than the build's crashes on the first std::mutex lock.
    # Only for the DLL build; tests/unit turns the DLL off and keeps GoogleTest's /MD.
    if(MSVC)
        set_property(TARGET srxr_framehook ${SRXR_LAYER_TARGET} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        # srxr_config goes into the DLL too (rig.json, M4), so it needs the same runtime.
        set_property(TARGET srxr_config PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        # srxr_detection goes into the DLL too, so it needs the same runtime.
        if(TARGET srxr_detection)
            set_property(TARGET srxr_detection PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        else()
            set_property(GLOBAL PROPERTY SRXR_VARJO_STATIC_RUNTIME "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        endif()
    endif()
    target_link_libraries(${SRXR_LAYER_TARGET} PRIVATE srxr_framehook)
    # No "lib" prefix on any platform, so the manifest names the same file everywhere.
    set_target_properties(${SRXR_LAYER_TARGET} PROPERTIES
        PREFIX ""
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)

    # The manifest sits next to the DLL and names it by a path relative to itself.
    # Its api_version "1.0" is the oldest OpenXR the layer runs on (it hooks only core
    # 1.0 functions); negotiation then reports the newest version both the loader and
    # these headers know, as the loader specification allows.
    if(WIN32)
        set(SRXR_LAYER_LIBRARY_PATH ".\\\\${SRXR_LAYER_TARGET}${CMAKE_SHARED_LIBRARY_SUFFIX}")
    else()
        set(SRXR_LAYER_LIBRARY_PATH "./${SRXR_LAYER_TARGET}${CMAKE_SHARED_LIBRARY_SUFFIX}")
    endif()
    configure_file(FrameHook/SimRacingXR_Layer.json.in "${CMAKE_CURRENT_BINARY_DIR}/SimRacingXR_Layer.json.configured" @ONLY)
    file(GENERATE
        OUTPUT "$<TARGET_FILE_DIR:${SRXR_LAYER_TARGET}>/${SRXR_LAYER_TARGET}.json"
        INPUT "${CMAKE_CURRENT_BINARY_DIR}/SimRacingXR_Layer.json.configured")
endif()
