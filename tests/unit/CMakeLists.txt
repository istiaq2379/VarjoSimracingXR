# SimRacingXR unit tests (UT-xx): GoogleTest through CTest, no headset, no GPU.
# Standalone project; see README.md for the three commands.
cmake_minimum_required(VERSION 3.20)
project(SimRacingXRUnitTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Repository root and the code under test.
get_filename_component(SRXR_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(SRXR_VARJO_DIR "${SRXR_REPO_ROOT}/varjo-openxr")
set(SRXR_OPENXR_INCLUDE "${SRXR_VARJO_DIR}/vendor/OpenXR/include")

# GoogleTest v1.15.2 (BSD-3-Clause), fetched at configure time.
# Offline: add -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=<path to a googletest v1.15.2 checkout>.
include(FetchContent)
FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.15.2
    GIT_SHALLOW    TRUE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)  # MSVC: same runtime library as the test targets
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()
include(GoogleTest)

# Warnings on for every test target. Not fatal: a warning in production code is reported, not hidden.
function(srxr_unit_test_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# One folder per subsystem. config first: src/varjo and src/frontend add src/config only
# when the srxr_config target doesn't exist yet, so tests/unit/config adds it once for all.
# frontend last: src/frontend reuses the srxr_openxr and srxr_diagnostics targets that
# openxr and diagnostics add.
add_subdirectory(config)
add_subdirectory(varjo)
add_subdirectory(openxr)
add_subdirectory(diagnostics)
add_subdirectory(detection)

add_subdirectory(frontend)
