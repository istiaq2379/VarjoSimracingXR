# FrameHook: the OpenXR API layer skeleton in src/varjo/FrameHook (LayerDispatch and
# FrameHook in one class for now). UT-24, UT-15 (partly), and the proposed UT-25 to UT-28.
#
# The code under test is src/varjo's own srxr_framehook static library, the same code
# the layer DLL links; the DLL itself isn't built here. No OpenXR loader or runtime:
# FakeNextLayer.cpp is the next link in the chain, and the tests drive the layer
# through the function pointers it hands the loader.
set(SRXR_BUILD_LAYER_DLL OFF)
add_subdirectory("${SRXR_REPO_ROOT}/src/varjo" "${CMAKE_CURRENT_BINARY_DIR}/src-varjo")

add_executable(ut_varjo_framehook
    "${CMAKE_CURRENT_LIST_DIR}/FrameHookLayerTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/FrameTimerTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/LayerLogTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MaskSwitchesTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MaskSwitchWatcherTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/RecenterWatcherTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/FakeNextLayer.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/FrameHookTestSupport.cpp")
target_link_libraries(ut_varjo_framehook PRIVATE srxr_framehook GTest::gtest_main)
srxr_unit_test_warnings(ut_varjo_framehook)

gtest_discover_tests(ut_varjo_framehook DISCOVERY_MODE PRE_TEST)
