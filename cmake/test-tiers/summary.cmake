# Read by ctest after the tests (test-tiers.cmake): a test that is not run, whose name says in
# the summary of ctest what else there is to run.
if(PARABIX_EXTENDED_TESTS)
    list(LENGTH PARABIX_EXTENDED_TESTS PARABIX_MORE_TESTS)
    string(REGEX MATCH "\"extended_cases\": ([0-9]+)" PARABIX_MORE_CASES "${PARABIX_TIERS}")
    set(PARABIX_MORE "${PARABIX_MORE_TESTS} more tests and ${CMAKE_MATCH_1} more cases: PARABIX_TEST_TIER=all")
    _add_test("${PARABIX_MORE}" "cmake")
    set_tests_properties("${PARABIX_MORE}" PROPERTIES DISABLED TRUE COST -1)
endif()
