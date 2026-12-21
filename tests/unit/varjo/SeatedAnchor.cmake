add_executable(ut_varjo_seatedanchor
    "${CMAKE_CURRENT_LIST_DIR}/SeatedAnchorTest.cpp"
    "${SRXR_VARJO_DIR}/simracingxr/SeatedAnchor.cpp"
    "${SRXR_VARJO_DIR}/simracingxr/KeyQueue.cpp")
target_include_directories(ut_varjo_seatedanchor PRIVATE "${SRXR_VARJO_DIR}/simracingxr" "${SRXR_OPENXR_INCLUDE}")
target_link_libraries(ut_varjo_seatedanchor PRIVATE GTest::gtest_main)
srxr_unit_test_warnings(ut_varjo_seatedanchor)
gtest_discover_tests(ut_varjo_seatedanchor DISCOVERY_MODE PRE_TEST)