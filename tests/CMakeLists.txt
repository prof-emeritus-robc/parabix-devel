#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#

# Place test executables in build/tests/bin
set(TEST_BIN_DIR ${CMAKE_CURRENT_BINARY_DIR}/bin)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${TEST_BIN_DIR})

# Add a new kernel-test target.
#
# Creates a new target with a given `NAME` from a source file with the same name
# (e.g., target `test0` from `test0.cpp`). Additional dependencies may be added
# after `NAME` and they will be linked with the resultant executable.
#
# Also adds a new test to `make check`.
function(parabix_add_kernel_test NAME)
    parabix_add_executable(NAME ${NAME} SRC ${NAME}.cpp DEPS testing ${ARGN})
    set(KERNEL_TEST_LIST ${KERNEL_TEST_LIST} ${TEST_BIN_DIR}/${NAME} PARENT_SCOPE)
    set(KERNEL_TEST_TARGET_LIST ${KERNEL_TEST_TARGET_LIST} ${NAME} PARENT_SCOPE)
    add_test(NAME "${NAME}"
        WORKING_DIRECTORY ${TEST_BIN_DIR}
        COMMAND ./${NAME})
endfunction(parabix_add_kernel_test)


###   Test Targets   ###
parabix_add_kernel_test(meta_tests kernel.streamutils)
parabix_add_kernel_test(test_scan kernel.basis kernel.scan kernel.unicode kernel.util)
parabix_add_kernel_test(test_data_rearrangement kernel.scan kernel.basis kernel.unicode)
parabix_add_kernel_test(test_region_rearrangement kernel.scan)
parabix_add_kernel_test(test_span_replace kernel.scan kernel.basis)
# (Run with -VerifyIR: the bug it covers gave invalid IR, which crashed only sometimes.)
parabix_add_executable(NAME inout_thread_local SRC inout_thread_local.cpp DEPS testing kernel.streamutils kernel.bitwise)
add_test(NAME inout_thread_local WORKING_DIRECTORY ${TEST_BIN_DIR} COMMAND ./inout_thread_local -VerifyIR)
parabix_add_kernel_test(test_bit_movement kernel.streamutils)
parabix_add_kernel_test(test_run_replace kernel.streamutils)
parabix_add_kernel_test(index_test kernel.streamutils)
parabix_add_kernel_test(nesting_tests kernel.util)
parabix_add_kernel_test(everynth_tests pablo.compiler)
parabix_add_kernel_test(test_repeatingstreamset kernel.io)
parabix_add_kernel_test(test_bitwise_kernels kernel.bitwise)
parabix_add_kernel_test(test_bytefilterandspread kernel.io kernel.streamutils)
parabix_add_kernel_test(test_emptyprogram kernel.io)
parabix_add_kernel_test(test_emptystreamset kernel.basis kernel.streamutils)
parabix_add_kernel_test(test_truncatedstreamset kernel.io)
parabix_add_kernel_test(test_sorting kernel.streamutils)
parabix_add_kernel_test(test_cumulative_sum kernel.streamutils)
parabix_add_kernel_test(test_reversed_stash kernel.streamutils kernel.basis kernel.io)
parabix_add_kernel_test(test_name_writers kernel.unicode kernel.basis kernel.streamutils unicode.algo)
parabix_add_kernel_test(test_name_escapes kernel.unicode.names kernel.basis)
parabix_add_kernel_test(test_name_any_fast kernel.unicode.names kernel.basis kernel.streamutils unicode.algo)
parabix_add_kernel_test(test_name_any kernel.unicode.names kernel.basis kernel.streamutils unicode.algo unicode.data)
parabix_add_kernel_test(test_hex_decode kernel.util)
parabix_add_kernel_test(test_hex_any_utf8 kernel.util kernel.re kernel.basis kernel.streamutils kernel.unicode re.parse)
# The processor detection behind the default thread counts (toolchain/host_cpus.h), on fake Linux trees.
parabix_add_executable(NAME test_host_cpus SRC test_host_cpus.cpp DEPS toolchain)
add_test(NAME test_host_cpus WORKING_DIRECTORY ${TEST_BIN_DIR} COMMAND ./test_host_cpus)
# A family call whose output is unread (its kernel is removed from the pipeline).
parabix_add_kernel_test(unread_family_call kernel.streamutils)
# A zero-extended input at a popcount rate that runs out before the 1 bits of its mask.
parabix_add_kernel_test(test_zero_extended_popcount kernel.streamutils kernel.bitwise)
# (The memory that the pipeline gives for such an input is checked too.)
add_test(NAME test_zero_extended_popcount_asserts WORKING_DIRECTORY ${TEST_BIN_DIR} COMMAND ./test_zero_extended_popcount --asserts=streams)

# ProvisionalLookAheadStride: compare provisional and normal processing of a lookahead chain with a reference
parabix_add_executable(NAME provisional_lookahead SRC provisional_lookahead.cpp
                       DEPS pablo.compiler kernel.basis kernel.io kernel.pipeline toolchain)
add_test(NAME provisional_lookahead_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/provisional_lookahead_test.py ${TEST_BIN_DIR}/provisional_lookahead)

# Nested pipelines with outputs longer than their inputs (issue #31), checked with a reference
parabix_add_executable(NAME nested_pipeline_outputs SRC nested_pipeline_outputs.cpp
                       DEPS kernel.io kernel.pipeline kernel.basis kernel.streamutils toolchain)
add_test(NAME nested_pipeline_outputs_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/nested_pipeline_outputs_test.py ${TEST_BIN_DIR}/nested_pipeline_outputs)

# The cases of --asserts: each reports the fault it is for
parabix_add_executable(NAME assertion_cases SRC assertion_cases.cpp
                       DEPS kernel.io kernel.pipeline toolchain)
add_test(NAME assertion_cases_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/assertion_cases_test.py ${TEST_BIN_DIR}/assertion_cases)

# LocalCarries: compare rebuilt and stored carries of an advance chain with a reference
parabix_add_executable(NAME local_carries SRC local_carries.cpp
                       DEPS pablo.compiler kernel.basis kernel.io kernel.pipeline toolchain)
add_test(NAME local_carries_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/local_carries_test.py ${TEST_BIN_DIR}/local_carries)

# Expressions of a Var written before and after an assignment to it, checked with a reference
parabix_add_executable(NAME pablo_var_reuse SRC pablo_var_reuse.cpp
                       DEPS pablo.compiler kernel.basis kernel.io kernel.pipeline toolchain)
add_test(NAME pablo_var_reuse_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/pablo_var_reuse_test.py ${TEST_BIN_DIR}/pablo_var_reuse)

# A finite-state scan (BlockPrefixMaps, BlockEntryScan) checked with a reference
parabix_add_executable(NAME state_scan SRC state_scan.cpp
                       DEPS pablo.compiler kernel.basis kernel.io kernel.pipeline kernel.streamutils toolchain)
add_test(NAME state_scan_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/state_scan_test.py ${TEST_BIN_DIR}/state_scan)

# Clearing of a wide stream's output past its final produced item, checked with a reference
parabix_add_executable(NAME unwritten_wide_output SRC unwritten_wide_output.cpp
                       DEPS kernel.io kernel.pipeline toolchain)
add_test(NAME unwritten_wide_output_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/unwritten_wide_output_test.py ${TEST_BIN_DIR}/unwritten_wide_output)

# S2P_PabloKernel (PackL and PackH of Pablo) over code units of 8 to 64 bits, checked with a reference
parabix_add_executable(NAME s2p_pablo SRC s2p_pablo.cpp
                       DEPS pablo.compiler kernel.basis kernel.io kernel.pipeline kernel.streamutils toolchain)
add_test(NAME s2p_pablo_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/s2p_pablo_test.py ${TEST_BIN_DIR}/s2p_pablo)

# Pablo operations on streams of 8 to 64 bit items, checked with a reference
parabix_add_executable(NAME pablo_wide_ops SRC pablo_wide_ops.cpp
                       DEPS pablo.compiler kernel.basis kernel.io kernel.pipeline toolchain)
add_test(NAME pablo_wide_ops_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/pablo_wide_ops_test.py ${TEST_BIN_DIR}/pablo_wide_ops)

# A kernel reading from a partition that advances in larger steps than its own, checked with a reference
parabix_add_executable(NAME partition_lag SRC partition_lag.cpp
                       DEPS grep pablo.compiler kernel.basis kernel.io kernel.pipeline kernel.streamutils toolchain)
add_test(NAME partition_lag_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/partition_lag_test.py ${TEST_BIN_DIR}/partition_lag)

# Nested repetitions combined and in star normal form, compared by their languages
parabix_add_executable(NAME re_star_normal SRC re_star_normal.cpp
                       DEPS re.parse re.printer re.transforms re.adt toolchain)
add_test(NAME re_star_normal_test
    WORKING_DIRECTORY ${TEST_BIN_DIR}
    COMMAND ./re_star_normal)

# The preconditions of the regular expression engine and the passes of its goals (no pipeline compiled)
parabix_add_executable(NAME re_preconditions SRC re_preconditions.cpp
                       DEPS kernel.re re.parse re.unicode toolchain)
# Relaxed lookaheads (re::relaxLookaheads) and where lookaheads are tested (no pipeline compiled)
parabix_add_executable(NAME re_relax_lookaheads SRC re_relax_lookaheads.cpp
                       DEPS kernel.re re.parse re.transforms re.unicode toolchain)
add_test(NAME re_relax_lookaheads_test
    WORKING_DIRECTORY ${TEST_BIN_DIR}
    COMMAND ./re_relax_lookaheads)

add_test(NAME re_preconditions_test
    WORKING_DIRECTORY ${TEST_BIN_DIR}
    COMMAND ./re_preconditions)

# Replacement patterns of search and replace and their analyses (no pipeline compiled)
parabix_add_executable(NAME re_replacement SRC re_replacement.cpp
                       DEPS re.parse re.analysis re.adt re.unicode toolchain)
add_test(NAME re_replacement_test
    WORKING_DIRECTORY ${TEST_BIN_DIR}
    COMMAND ./re_replacement)

# UnicodeSet insertions and set operations against a bit-vector reference (no pipeline compiled)
parabix_add_executable(NAME unicode_set SRC unicode_set.cpp
                       DEPS unicode.core)
add_test(NAME unicode_set_operations_test
    WORKING_DIRECTORY ${TEST_BIN_DIR}
    COMMAND ./unicode_set)

# Multiplexed alphabets: partitions, codes and their basis (no pipeline compiled)
parabix_add_executable(NAME multiplexed_alphabet SRC multiplexed_alphabet.cpp
                       DEPS re.adt)
add_test(NAME multiplexed_alphabet_test
    WORKING_DIRECTORY ${TEST_BIN_DIR}
    COMMAND ./multiplexed_alphabet)

# The regular expression engine over the codes of a multiplexed alphabet, compared with the Unicode basis
parabix_add_executable(NAME multiplexed_engine SRC multiplexed_engine.cpp
                       DEPS kernel.re kernel.basis kernel.io kernel.pipeline kernel.streamutils kernel.unicode kernel.util re.parse toolchain)
add_test(NAME multiplexed_engine_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/multiplexed_engine_test.py ${TEST_BIN_DIR}/multiplexed_engine)

# REs in grapheme mode over an alphabet of grapheme clusters (no pipeline compiled)
parabix_add_executable(NAME cluster_lowering SRC cluster_lowering.cpp
                       DEPS re.adt re.parse re.printer re.transforms re.unicode toolchain)
add_test(NAME cluster_lowering_test
    WORKING_DIRECTORY ${TEST_BIN_DIR}
    COMMAND ./cluster_lowering)

# The grapheme cluster index, for a text of known clusters
parabix_add_executable(NAME grapheme_index SRC grapheme_index.cpp
                       DEPS kernel.re kernel.basis kernel.io kernel.pipeline kernel.streamutils kernel.unicode kernel.util toolchain)
add_test(NAME grapheme_index_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/grapheme_index_test.py ${TEST_BIN_DIR}/grapheme_index)

# The MatchStarts mode of the regular expression engine, checked with Python's re
parabix_add_executable(NAME match_starts SRC match_starts.cpp
                       DEPS kernel.re kernel.basis kernel.io kernel.pipeline kernel.streamutils kernel.util re.parse toolchain)
add_test(NAME match_starts_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/match_starts_test.py ${TEST_BIN_DIR}/match_starts)
# The same, over the codes of multiplexed alphabets where the RE allows them
add_test(NAME match_starts_multiplexed_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/match_starts_test.py ${TEST_BIN_DIR}/match_starts)
set_tests_properties(match_starts_multiplexed_test PROPERTIES ENVIRONMENT "TEST_FLAGS=--re-multiplex=force")

# The boundaries of captures in a search and replace, checked with Python's re
parabix_add_executable(NAME capture_spans SRC capture_spans.cpp
                       DEPS kernel.re kernel.basis kernel.io kernel.pipeline kernel.streamutils kernel.util re.parse toolchain)
add_test(NAME capture_spans_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/capture_spans_test.py ${TEST_BIN_DIR}/capture_spans)
add_test(NAME capture_spans_multiplexed_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/capture_spans_test.py ${TEST_BIN_DIR}/capture_spans)
set_tests_properties(capture_spans_multiplexed_test PROPERTIES ENVIRONMENT "TEST_FLAGS=--re-multiplex=force")

# A search and replace within a text mask on UTF-8, in byte mode against full
# Unicode indexing
parabix_add_executable(NAME masked_replace SRC masked_replace.cpp
                       DEPS kernel.re kernel.basis kernel.io kernel.pipeline kernel.streamutils kernel.util re.parse toolchain)
add_test(NAME masked_replace_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/masked_replace_test.py ${TEST_BIN_DIR}/masked_replace)

# Regions reversed in place (kernel::RegionReversal), checked with Python
parabix_add_executable(NAME region_reversal SRC region_reversal.cpp
                       DEPS kernel.basis kernel.io kernel.pipeline kernel.streamutils kernel.unicode re.toolchain toolchain)
add_test(NAME region_reversal_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/region_reversal_test.py ${TEST_BIN_DIR}/region_reversal)

# FilterByMask, SpreadByMask and MergeByMask, for the CPU features that select
# different implementations of simd_pext and simd_pdep, checked with Python
parabix_add_executable(NAME filter_spread_merge SRC filter_spread_merge.cpp
                       DEPS kernel.basis kernel.bitwise kernel.io kernel.pipeline kernel.streamutils toolchain)
add_test(NAME filter_spread_merge_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/filter_spread_merge_test.py ${TEST_BIN_DIR}/filter_spread_merge)
# (It runs its cases four at a time.)
set_tests_properties(filter_spread_merge_test PROPERTIES PROCESSORS 4)

# Character classes on UTF-8 bytes (kernel::CharClassesKernel), checked with Python
# StringSet kernels: the longest matches of sets with strings, compared with a reference
parabix_add_executable(NAME string_set SRC string_set.cpp
                       DEPS kernel.basis kernel.io kernel.pipeline kernel.streamutils kernel.unicode toolchain)
add_test(NAME string_set_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/string_set_test.py ${TEST_BIN_DIR}/string_set)

parabix_add_executable(NAME utf8_classes SRC utf8_classes.cpp
                       DEPS kernel.basis kernel.io kernel.pipeline kernel.streamutils kernel.unicode toolchain)
add_test(NAME utf8_classes_test
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/utf8_classes_test.py ${TEST_BIN_DIR}/utf8_classes)

# make_circular_buffer under each --CircularBufferImpl: every copy mirrors the same pages
parabix_add_executable(NAME test_circular_buffer SRC test_circular_buffer.cpp
                       DEPS kernel.core toolchain)
add_test(NAME circular_buffer_test
    WORKING_DIRECTORY ${TEST_BIN_DIR}
    COMMAND ${TEST_BIN_DIR}/test_circular_buffer)

# The input and output conventions of the tools (toolchain/toolio.h), on a cat
# program of them
parabix_add_executable(NAME toolio_cat SRC toolio_cat.cpp DEPS kernel.io)
add_test(NAME toolio_test
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/QA
    COMMAND python3 toolio_test.py ${TEST_BIN_DIR}/toolio_cat)

# Minimal cases of fixed bugs (QA/minimal/README.md)
parabix_add_executable(NAME minimal_kernels SRC minimal_kernels.cpp DEPS testing kernel.io kernel.streamutils kernel.bitwise pablo.compiler pablo.parse)
add_test(NAME minimal_kernels WORKING_DIRECTORY ${TEST_BIN_DIR} COMMAND ./minimal_kernels -VerifyIR)
parabix_add_executable(NAME minimal_unicode_set SRC minimal_unicode_set.cpp DEPS unicode.core)
add_test(NAME minimal_unicode_set WORKING_DIRECTORY ${TEST_BIN_DIR} COMMAND ./minimal_unicode_set)

# `make kernel-tests` to run all kernel tests
add_custom_target(kernel-tests
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMAND python3 run_kernel_tests.py ${KERNEL_TEST_LIST})

add_dependencies(kernel-tests ${KERNEL_TEST_TARGET_LIST})

# Build target for all kernel tests: does not run any tests
add_custom_target(kernel-test-suite DEPENDS ${KERNEL_TEST_TARGET_LIST})
