# RigCalibration: the bench's calibration keys and pinch editing. UT-10.
add_executable(ut_varjo_rigcalibration
    "${CMAKE_CURRENT_LIST_DIR}/RigCalibrationTest.cpp"
    "${SRXR_VARJO_DIR}/simracingxr/RigCalibration.cpp"
    "${SRXR_VARJO_DIR}/simracingxr/RigConfig.cpp")
target_include_directories(ut_varjo_rigcalibration PRIVATE "${SRXR_VARJO_DIR}/simracingxr" "${SRXR_OPENXR_INCLUDE}")
# RigCalibration.cpp takes std::max and std::min from the bench's precompiled stdafx.h.
# Force in the one standard header it needs, not the Windows and Direct3D ones.
if(MSVC)
    target_compile_options(ut_varjo_rigcalibration PRIVATE /FIalgorithm)
else()
    target_compile_options(ut_varjo_rigcalibration PRIVATE "SHELL:-include algorithm")
endif()
target_link_libraries(ut_varjo_rigcalibration PRIVATE GTest::gtest_main)
srxr_unit_test_warnings(ut_varjo_rigcalibration)
gtest_discover_tests(ut_varjo_rigcalibration DISCOVERY_MODE PRE_TEST)
