# SrxrCli: the portable logic of srxr, the command-line launcher in src/frontend/Cli
# (milestone M2; SR-09, SR-12, SR-14, IF-10, IT-02). Proposed UT-34.
#
# The code under test is src/frontend's own srxr_cli_logic static library (portable
# C++17), added by LauncherLogic.cmake, which must be included first. The test reads
# the shipped config/launcher.json, so it gets the repository root as a definition.
if(NOT TARGET srxr_cli_logic)
    message(FATAL_ERROR "tests/unit/frontend/SrxrCli.cmake needs srxr_cli_logic: include LauncherLogic.cmake first")
endif()

add_executable(ut_frontend_srxrcli
    "${CMAKE_CURRENT_LIST_DIR}/SrxrCliTest.cpp")
target_link_libraries(ut_frontend_srxrcli PRIVATE srxr_cli_logic GTest::gtest_main)
target_compile_definitions(ut_frontend_srxrcli PRIVATE SRXR_UT34_REPO_ROOT="${SRXR_REPO_ROOT}")
srxr_unit_test_warnings(ut_frontend_srxrcli)

gtest_discover_tests(ut_frontend_srxrcli DISCOVERY_MODE PRE_TEST)
