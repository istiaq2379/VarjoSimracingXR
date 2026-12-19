# Diagnostics subsystem (diagnostics-dev), IF-09.
# Today: RunHealth (the layer log parser, the run health summary and srxr_runlog,
# plan "Proof of a working change", SR-07) and SystemStatus (is the XR-4 and our
# app running, for the GUI).
#
# Builds on its own (cmake -S src/diagnostics -B build/diagnostics) or through
# add_subdirectory from another project such as tests/unit.
# src/diagnostics/memory/ belongs to memory-management-dev and is not built here yet.
cmake_minimum_required(VERSION 3.20)
project(SimRacingXRDiagnostics VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

option(SRXR_DIAGNOSTICS_BUILD_TOOLS "Build the srxr_runlog console tool" ON)

function(srxr_diagnostics_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

# Portable: no platform headers, unit-tested anywhere (UT-16).
add_library(srxr_diagnostics STATIC
    RunHealth/LayerLogParser.cpp
    RunHealth/RunHealth.cpp
    SystemStatus/SystemStatus.cpp)
target_include_directories(srxr_diagnostics PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/RunHealth"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemStatus")
srxr_diagnostics_warnings(srxr_diagnostics)

# Windows only: the real SystemProbe (processes, registry, file versions, VarjoLib).
if(WIN32)
    add_library(srxr_diagnostics_win STATIC SystemStatus/SystemStatusWin.cpp)
    target_link_libraries(srxr_diagnostics_win PUBLIC srxr_diagnostics PRIVATE advapi32 version)
    target_compile_definitions(srxr_diagnostics_win PRIVATE UNICODE _UNICODE)
    srxr_diagnostics_warnings(srxr_diagnostics_win)
endif()

if(SRXR_DIAGNOSTICS_BUILD_TOOLS)
    add_executable(srxr_runlog RunHealth/tools/srxr_runlog.cpp)
    if(WIN32)
        target_link_libraries(srxr_runlog PRIVATE srxr_diagnostics_win)
    else()
        target_link_libraries(srxr_runlog PRIVATE srxr_diagnostics)
    endif()
    srxr_diagnostics_warnings(srxr_runlog)
    if(MINGW)
        # The Windows entry point is wmain (UTF-16 arguments); MSVC finds it on its own.
        target_link_options(srxr_runlog PRIVATE -municode)
    endif()
endif()
