# MaskHotkeys: the launcher's mask switches, from launcher.json's hotkeys to
# mask-switches.cfg (SR-01, SR-14, IF-08). Part of UT-31.
#
# The code under test is src/frontend's own srxr_recenter_logic static library (portable
# C++17), added by LauncherLogic.cmake, which must be included first. One test reads the
# shipped config/launcher.json and schemas/launcher.schema.json, so it gets the
# repository root as a definition.
if(NOT TARGET srxr_recenter_logic)
    message(FATAL_ERROR "tests/unit/frontend/MaskHotkeys.cmake needs srxr_recenter_logic: include LauncherLogic.cmake first")
endif()

add_executable(ut_frontend_maskhotkeys
    "${CMAKE_CURRENT_LIST_DIR}/MaskHotkeysTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MaskSwitchStoreTest.cpp")
target_link_libraries(ut_frontend_maskhotkeys PRIVATE srxr_recenter_logic GTest::gtest_main)
target_compile_definitions(ut_frontend_maskhotkeys PRIVATE SRXR_UT31_REPO_ROOT="${SRXR_REPO_ROOT}")
srxr_unit_test_warnings(ut_frontend_maskhotkeys)

gtest_discover_tests(ut_frontend_maskhotkeys DISCOVERY_MODE PRE_TEST)
