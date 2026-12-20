# Configuration in src/config (frontend-dev; M4; SR-14, IF-06, IF-08): RigConfig (UT-01),
# ConfigLoader and JsonSchema (UT-02, UT-18), ConfigStore (UT-03), EmbeddedConfig and
# activeMasks.
#
# The code under test is src/config's own srxr_config static library, plain C++17 with
# no OpenXR, Varjo or D3D headers, so no fake is needed beyond the injectable file reader
# and environment. src/frontend and src/varjo add src/config only when the target doesn't
# exist yet, and this folder does the same, so whichever comes first adds it once.
# src/config adds src/detection itself at the end of the top-level folder if nobody
# else has. The EmbeddedConfig cases compare the built-in copies with schemas/ and
# config/, so the test gets the repository root as a definition.
# EXCLUDE_FROM_ALL: only what the tests link is built.
if(NOT TARGET srxr_config)
    add_subdirectory("${SRXR_REPO_ROOT}/src/config" "${CMAKE_CURRENT_BINARY_DIR}/src-config" EXCLUDE_FROM_ALL)
endif()

if(NOT TARGET ut_config)
    add_executable(ut_config
        "${CMAKE_CURRENT_LIST_DIR}/RigConfigTest.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/ConfigLoaderTest.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/ConfigStoreTest.cpp")
    target_include_directories(ut_config PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
    target_link_libraries(ut_config PRIVATE srxr_config GTest::gtest_main)
    target_compile_definitions(ut_config PRIVATE SRXR_CONFIG_TEST_REPO_ROOT="${SRXR_REPO_ROOT}")
    srxr_unit_test_warnings(ut_config)

    gtest_discover_tests(ut_config DISCOVERY_MODE PRE_TEST)
endif()
