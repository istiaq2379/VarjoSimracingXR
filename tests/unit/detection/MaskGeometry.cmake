# MaskGeometry in src/detection (model-algorithm-dev; SR-01, SR-02, IF-02): UT-08.
#
# The code under test is src/detection's own srxr_detection static library, plain
# C++17 with no OpenXR, Varjo or D3D headers, so no fake is needed.
# EXCLUDE_FROM_ALL: only what the tests link is built.
add_subdirectory("${SRXR_REPO_ROOT}/src/detection" "${CMAKE_CURRENT_BINARY_DIR}/src-detection" EXCLUDE_FROM_ALL)

add_executable(ut_detection_maskgeometry
    "${CMAKE_CURRENT_LIST_DIR}/MaskGeometryTest.cpp")
target_link_libraries(ut_detection_maskgeometry PRIVATE srxr_detection GTest::gtest_main)
srxr_unit_test_warnings(ut_detection_maskgeometry)

gtest_discover_tests(ut_detection_maskgeometry DISCOVERY_MODE PRE_TEST)
