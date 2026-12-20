# LayerRegistration: the development registration of the API layer in src/openxr
# (IF-10, build step 3). Proposed UT-29.
#
# The code under test is src/openxr's own srxr_openxr static library. The registry is
# a fake RegistryStore in the test; nothing here reads or writes the real registry.
# On Windows srxr_openxr also holds WindowsRegistryStore, which the tests never call.
# EXCLUDE_FROM_ALL: only what the tests link is built.
add_subdirectory("${SRXR_REPO_ROOT}/src/openxr" "${CMAKE_CURRENT_BINARY_DIR}/src-openxr" EXCLUDE_FROM_ALL)

add_executable(ut_openxr_layerregistration
    "${CMAKE_CURRENT_LIST_DIR}/LayerRegistrationTest.cpp")
target_link_libraries(ut_openxr_layerregistration PRIVATE srxr_openxr GTest::gtest_main)
srxr_unit_test_warnings(ut_openxr_layerregistration)

gtest_discover_tests(ut_openxr_layerregistration DISCOVERY_MODE PRE_TEST)
