# FrameHook: the OpenXR API layer in src/varjo/FrameHook (LayerDispatch and FrameHook in
# one class for now) and MaskRenderer in src/varjo/MaskRenderer (M3). UT-24, UT-15,
# UT-14 (Windows only, WARP), and the proposed UT-25 to UT-28 and UT-35 (the live box
# watcher and math from 0e7fb01 included; FakeMaskFile in FrameHookTestSupport), and
# M4's masks from rig.json (RigMasksTest.cpp, FakeRigFile; links srxr_config through
# srxr_framehook).
#
# The code under test is src/varjo's own srxr_framehook static library, the same code
# the layer DLL links; the DLL itself isn't built here. No OpenXR loader or runtime:
# FakeNextLayer.cpp is the next link in the chain, and the tests drive the layer
# through the function pointers it hands the loader.
set(SRXR_BUILD_LAYER_DLL OFF)
add_subdirectory("${SRXR_REPO_ROOT}/src/varjo" "${CMAKE_CURRENT_BINARY_DIR}/src-varjo")

add_executable(ut_varjo_framehook
    "${CMAKE_CURRENT_LIST_DIR}/FrameHookLayerTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/RigMasksTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/FrameTimerTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/LayerLogTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MaskSettingsTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MaskMathFormatsTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/FakeNextLayer.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/FakeMaskRenderer.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/FrameHookTestSupport.cpp")
target_link_libraries(ut_varjo_framehook PRIVATE srxr_framehook GTest::gtest_main)
srxr_unit_test_warnings(ut_varjo_framehook)

gtest_discover_tests(ut_varjo_framehook DISCOVERY_MODE PRE_TEST)

# UT-14: the D3D11 MaskRenderer on a WARP software device (no GPU, no headset). Windows
# only. The renderer itself imports nothing from d3d11.dll (it uses the game's device);
# the test links d3d11 to create the WARP device.
if(WIN32)
    add_executable(ut_varjo_maskrenderer_warp
        "${CMAKE_CURRENT_LIST_DIR}/MaskRendererWarpTest.cpp")
    target_link_libraries(ut_varjo_maskrenderer_warp PRIVATE srxr_framehook d3d11 GTest::gtest_main)
    srxr_unit_test_warnings(ut_varjo_maskrenderer_warp)
    gtest_discover_tests(ut_varjo_maskrenderer_warp DISCOVERY_MODE PRE_TEST)
endif()
