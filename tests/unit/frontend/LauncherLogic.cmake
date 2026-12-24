# LauncherLogic: the portable decisions of SimRacingXR_Launcher in src/frontend
# (milestone M1; IF-09, IF-10, IT-01). Proposed UT-31.
#
# The code under test is src/frontend's own srxr_launcher_logic static library,
# portable C++17. src/frontend adds src/openxr and src/diagnostics only when their
# targets don't exist yet, so this folder must come after tests/unit/openxr and
# tests/unit/diagnostics (see ../CMakeLists.txt); the checks below fail the configure
# otherwise, instead of building a second copy.
# Not built here: SimRacingXR_Launcher and Dear ImGui (SRXR_FRONTEND_BUILD_APP is OFF below,
# so the configure fetches no Dear ImGui).
# EXCLUDE_FROM_ALL: only what the tests link is built.
if(NOT TARGET srxr_openxr OR NOT TARGET srxr_diagnostics)
    message(FATAL_ERROR "tests/unit/frontend must be added after tests/unit/openxr and tests/unit/diagnostics")
endif()
set(SRXR_FRONTEND_BUILD_APP OFF CACHE BOOL "" FORCE)  # only srxr_launcher_logic: no Dear ImGui fetch, no launcher
add_subdirectory("${SRXR_REPO_ROOT}/src/frontend" "${CMAKE_CURRENT_BINARY_DIR}/src-frontend" EXCLUDE_FROM_ALL)

add_executable(ut_frontend_launcherlogic
    "${CMAKE_CURRENT_LIST_DIR}/LauncherLogicTest.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MaskSwitchFileTest.cpp")
target_link_libraries(ut_frontend_launcherlogic PRIVATE srxr_launcher_logic GTest::gtest_main)
srxr_unit_test_warnings(ut_frontend_launcherlogic)

gtest_discover_tests(ut_frontend_launcherlogic DISCOVERY_MODE PRE_TEST)
