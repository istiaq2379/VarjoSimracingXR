# Detection subsystem (model-algorithm-dev), IF-02 to IF-05.
# Today: MaskGeometry (meshes for the mask volumes, UT-08) and the shared math types
# in Math/RigMath.h. WheelInput, WheelCalibration, RigKinematics, Anchoring, HandMask
# and PoseFilter follow as their milestones come.
#
# Plain C++17 with no OpenXR, Varjo, D3D or third-party headers, so CI unit-tests it
# without a headset. Builds on its own (cmake -S src/detection -B build/detection) or
# through add_subdirectory from another project such as tests/unit.
cmake_minimum_required(VERSION 3.20)
project(SimRacingXRDetection VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

add_library(srxr_detection STATIC
    MaskGeometry/MaskGeometry.cpp)
target_include_directories(srxr_detection PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Math"
    "${CMAKE_CURRENT_SOURCE_DIR}/MaskGeometry")
target_compile_features(srxr_detection PUBLIC cxx_std_17)

if(MSVC)
    target_compile_options(srxr_detection PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(srxr_detection PRIVATE -Wall -Wextra -Wpedantic)
endif()
