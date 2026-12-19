# OpenXR integration subsystem (openxr-integration-dev).
# Today: LayerRegistration, the development registration of the API layer
# (IF-10, build step 3). GameProfiles and GameQuirks join it later.
#
# Builds on its own (cmake -S src/openxr -B build/openxr) or through add_subdirectory
# from another project such as tests/unit or the launcher.
cmake_minimum_required(VERSION 3.20)
project(SimRacingXROpenXR VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

# Reads the manifest the src/varjo build generates and registers it as an implicit
# layer. Portable apart from WindowsRegistryStore, so unit tests run with a fake store.
add_library(srxr_openxr STATIC
    LayerRegistration/LayerManifest.cpp
    LayerRegistration/LayerRegistration.cpp)
if(WIN32)
    target_sources(srxr_openxr PRIVATE LayerRegistration/WindowsRegistryStore.cpp)
    target_link_libraries(srxr_openxr PUBLIC advapi32)
endif()
target_include_directories(srxr_openxr PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/LayerRegistration")
target_compile_features(srxr_openxr PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(srxr_openxr PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(srxr_openxr PRIVATE -Wall -Wextra -Wpedantic)
endif()
