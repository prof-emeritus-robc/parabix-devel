# Read by ctest, not by cmake, before the tests (<build>/CTestTiers.cmake, which sets
# PARABIX_BUILD_DIR, and CTestCustom.cmake for summary.cmake).  The level of the tests is
# $PARABIX_TEST_TIER (doc/coverage.md):
#   core-changed   the tests of the core tier but those unchanged since they last passed
#                  (QA/test_keys.py); this is the default
#   core-all       the core tier (or: core)
#   extended       all the tests (or: all)
# The tests left out are not added.  The test drivers leave out the cases of the extended
# tier themselves (QA/testcase.py).
#
# For ctest -R and the other options that select tests, the default is core-all: a test asked
# for is run.
set(PARABIX_LEVEL "$ENV{PARABIX_TEST_TIER}")
execute_process(COMMAND sh -c "ps -o args= -p $PPID" OUTPUT_VARIABLE PARABIX_CTEST ERROR_QUIET)
if(PARABIX_LEVEL STREQUAL "")
    set(PARABIX_LEVEL "core-changed")
    if(PARABIX_CTEST MATCHES " (-[RILFE]|--rerun-failed|--tests-|--label-|--exclude-)")
        set(PARABIX_LEVEL "core-all")
    endif()
    # (For the tests, and summary.cmake.)
    set(ENV{PARABIX_TEST_TIER} "${PARABIX_LEVEL}")
endif()
string(REGEX REPLACE "^core$" "core-all" PARABIX_LEVEL "${PARABIX_LEVEL}")
string(REGEX REPLACE "^all$" "extended" PARABIX_LEVEL "${PARABIX_LEVEL}")

# The tests are only listed, with nothing else in the output: by -N, or by test_keys.py
set(PARABIX_LISTING FALSE)
if(PARABIX_CTEST MATCHES " (-N|--show-only|--print-labels)" OR DEFINED ENV{PARABIX_TEST_KEYS})
    set(PARABIX_LISTING TRUE)
endif()
set(ENV{PARABIX_TEST_LISTING} "${PARABIX_LISTING}")

# The tests of the extended tier: the list "tests" of QA/test-tiers.json
set(PARABIX_LEFT_OUT "")
if(NOT PARABIX_LEVEL STREQUAL "extended")
    file(READ "${CMAKE_CURRENT_LIST_DIR}/../../QA/test-tiers.json" PARABIX_TIERS)
    string(REGEX MATCH "\"tests\": \\[[^]]*" PARABIX_LEFT_OUT "${PARABIX_TIERS}")
    string(REPLACE "\"tests\": [" "" PARABIX_LEFT_OUT "${PARABIX_LEFT_OUT}")
    string(REGEX MATCHALL "[A-Za-z0-9_.+-]+" PARABIX_LEFT_OUT "${PARABIX_LEFT_OUT}")
endif()

# Those unchanged.  (The keys of the tests are kept for the end of the run at every level.)
set(PARABIX_UNCHANGED "")
if(NOT DEFINED ENV{PARABIX_TEST_KEYS} AND (PARABIX_LEVEL STREQUAL "core-changed" OR NOT PARABIX_LISTING))
    execute_process(COMMAND python3 "${CMAKE_CURRENT_LIST_DIR}/../../QA/test_keys.py" "${PARABIX_BUILD_DIR}" --unchanged
        OUTPUT_VARIABLE PARABIX_UNCHANGED RESULT_VARIABLE PARABIX_RESULT)
    if(PARABIX_RESULT EQUAL 0 AND PARABIX_LEVEL STREQUAL "core-changed")
        string(REGEX MATCHALL "[^\n]+" PARABIX_UNCHANGED "${PARABIX_UNCHANGED}")
    else()
        set(PARABIX_UNCHANGED "")
    endif()
endif()
list(LENGTH PARABIX_UNCHANGED PARABIX_COUNT)
set(ENV{PARABIX_TESTS_UNCHANGED} "${PARABIX_COUNT}")
set(ENV{PARABIX_TESTS_CHANGED} 0)     # (1 if there are any)
list(APPEND PARABIX_LEFT_OUT ${PARABIX_UNCHANGED})

# (Defined over the command of ctest, which is then _add_test.)
function(add_test NAME)
    list(FIND PARABIX_LEFT_OUT "${NAME}" FOUND)
    if(FOUND EQUAL -1)
        set(ENV{PARABIX_TESTS_CHANGED} 1)
        _add_test("${NAME}" ${ARGN})
    endif()
endfunction()
