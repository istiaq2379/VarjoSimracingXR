# TestMask: the launcher's Test mask (M3) panel without its UI, src/frontend's
# srxr_test_mask_logic (TestMaskFile.h, TestMaskPanelConfig.h; milestone M3; SR-14).
# Proposed UT-36. Since M4 also the Masks (rig.json) panel: RigMaskPanelConfig.h and
# RigMaskEditor.h in the same library (RigMaskPanelTest.cpp).
#
# srxr_test_mask_logic is added by src/frontend, which LauncherLogic.cmake adds, so that
# file must be included first. The round-trip cases read the launcher's text with the
# layer's own parser: src/varjo/FrameHook/MaskSettings.cpp (plain C++17, no OpenXR) is
# compiled into this test directly rather than linking srxr_framehook. The test reads
# the shipped config/launcher.json, so it gets the repository root as a definition.
if(NOT TARGET srxr_test_mask_logic)
    message(FATAL_ERROR "tests/unit/frontend/TestMask.cmake needs srxr_test_mask_logic: include LauncherLogic.cmake first")
endif()

if(NOT TARGET ut_frontend_testmask)
    add_executable(ut_frontend_testmask
        "${CMAKE_CURRENT_LIST_DIR}/TestMaskFileTest.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/RigMaskPanelTest.cpp"
        "${SRXR_REPO_ROOT}/src/varjo/FrameHook/MaskSettings.cpp")
    target_include_directories(ut_frontend_testmask PRIVATE "${SRXR_REPO_ROOT}/src/varjo/FrameHook")
    target_link_libraries(ut_frontend_testmask PRIVATE srxr_test_mask_logic GTest::gtest_main)
    target_compile_definitions(ut_frontend_testmask PRIVATE SRXR_UT36_REPO_ROOT="${SRXR_REPO_ROOT}")
    srxr_unit_test_warnings(ut_frontend_testmask)

    gtest_discover_tests(ut_frontend_testmask DISCOVERY_MODE PRE_TEST)
endif()
