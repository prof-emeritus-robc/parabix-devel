# Read by ctest, not by cmake: ctest runs the core tier of the tests, and with
# PARABIX_TEST_TIER=all in the environment all of them (doc/coverage.md).  The tests of the
# extended tier are in the list "tests" of QA/test-tiers.json; the test drivers leave out the cases of the extended tier themselves (QA/testcase.py).
if(NOT "$ENV{PARABIX_TEST_TIER}" STREQUAL "all")
    file(READ "${CMAKE_CURRENT_LIST_DIR}/../../QA/test-tiers.json" TIERS)
    string(REGEX MATCH "\"tests\": \\[[^]]*" TIERS "${TIERS}")
    string(REPLACE "\"tests\": [" "" TIERS "${TIERS}")
    string(REGEX MATCHALL "[A-Za-z0-9_.+-]+" TIERS "${TIERS}")
    foreach(TEST_NAME IN LISTS TIERS)
        set_tests_properties(${TEST_NAME} PROPERTIES DISABLED TRUE)
    endforeach()
endif()
