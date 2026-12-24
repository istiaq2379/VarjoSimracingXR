# Recenter: the launcher's recenter hotkey without Windows, src/frontend's
# srxr_recenter_logic (RecenterHotkey.h; SR-04, SR-14). UT-36.
#
# srxr_recenter_logic is added by src/frontend, which LauncherLogic.cmake adds, so that
# file must be included first. The layer's side of the request file (plain C++17, no
# OpenXR) is compiled in, for the round trip. The test reads the shipped
# config/launcher.json, so it gets the repository root as a definition.
if(NOT TARGET srxr_recenter_logic)
    message(FATAL_ERROR "tests/unit/frontend/Recenter.cmake needs srxr_recenter_logic: include LauncherLogic.cmake first")
endif()

add_executable(ut_frontend_recenter
    "${CMAKE_CURRENT_LIST_DIR}/RecenterHotkeyTest.cpp"
    "${SRXR_REPO_ROOT}/src/varjo/FrameHook/ConfigFile.cpp"
    "${SRXR_REPO_ROOT}/src/varjo/FrameHook/RecenterWatcher.cpp")
target_include_directories(ut_frontend_recenter PRIVATE "${SRXR_REPO_ROOT}/src/varjo/FrameHook")
target_link_libraries(ut_frontend_recenter PRIVATE srxr_recenter_logic GTest::gtest_main)
target_compile_definitions(ut_frontend_recenter PRIVATE SRXR_UT36_REPO_ROOT="${SRXR_REPO_ROOT}")
srxr_unit_test_warnings(ut_frontend_recenter)

gtest_discover_tests(ut_frontend_recenter DISCOVERY_MODE PRE_TEST)
