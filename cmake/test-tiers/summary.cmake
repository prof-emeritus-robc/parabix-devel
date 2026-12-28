# Run by ctest after its summary (CTestCustom.cmake): what the extended tier has besides.
if(NOT "$ENV{PARABIX_TEST_TIER}" STREQUAL "all")
    include("${CMAKE_CURRENT_LIST_DIR}/test-tiers.cmake")
    list(LENGTH PARABIX_EXTENDED_TESTS TESTS)
    string(REGEX MATCH "\"extended_cases\": ([0-9]+)" CASES "${PARABIX_TIERS}")
    set(CASES ${CMAKE_MATCH_1})
    # (message(STATUS) would add "-- ", and message() writes to the standard error.)
    execute_process(COMMAND ${CMAKE_COMMAND} -E echo "")
    execute_process(COMMAND ${CMAKE_COMMAND} -E echo
        "This was the core tier.  The extended tier has ${TESTS} more tests and ${CASES} more cases: PARABIX_TEST_TIER=all ctest")
endif()
