# Read by ctest, not by cmake, before the tests: ctest runs the core tier, and with
# PARABIX_TEST_TIER=all in the environment all of the tests (doc/coverage.md).  Those of the
# extended tier, the list "tests" of QA/test-tiers.json, are not added.  The test drivers leave
# out the cases of the extended tier themselves (QA/testcase.py).
set(PARABIX_EXTENDED_TESTS "")
if(NOT "$ENV{PARABIX_TEST_TIER}" STREQUAL "all")
    file(READ "${CMAKE_CURRENT_LIST_DIR}/../../QA/test-tiers.json" PARABIX_TIERS)
    string(REGEX MATCH "\"tests\": \\[[^]]*" PARABIX_EXTENDED_TESTS "${PARABIX_TIERS}")
    string(REPLACE "\"tests\": [" "" PARABIX_EXTENDED_TESTS "${PARABIX_EXTENDED_TESTS}")
    string(REGEX MATCHALL "[A-Za-z0-9_.+-]+" PARABIX_EXTENDED_TESTS "${PARABIX_EXTENDED_TESTS}")
    # (Defined over the command of ctest, which is then _add_test.)
    function(add_test NAME)
        list(FIND PARABIX_EXTENDED_TESTS "${NAME}" FOUND)
        if(FOUND EQUAL -1)
            _add_test("${NAME}" ${ARGN})
        endif()
    endfunction()
endif()
