#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: kernel.streamutils

parabix_add_module(
NAME
    kernel.streamutils
SRC
    collapse.cpp
    cumulative_sum.cpp
    extend_length.cpp
    filterbymask.cpp
    focused_transform.cpp
    position_map.cpp
    region_reversal.cpp
    reversed_stash.cpp
    run_index.cpp
    run_replace.cpp
    sentinel.cpp
    sorting.cpp
    spreadbymask.cpp
    state_scan.cpp
    stream_select.cpp
    stream_shift.cpp
    streams_merge.cpp
    string_insert.cpp
    swizzle.cpp
    swizzled_multiple_pdep_kernel.cpp
    until_n.cpp
    zeroextend.cpp
DEPS
    pablo.bixnum
    kernel.pipeline
    kernel.basis
    kernel.bitwise
    kernel.scan
# The other kernel modules are linked only to build pipelines from their kernels;
# InsertionSpreadMaskKernel derives from kernel.scan's TwoLevelScanKernel.
CODEGEN_DEPS
    pablo.bixnum
    kernel.scan
)
