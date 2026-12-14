/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

// The processors this process may use, from which the default thread counts
// are chosen (codegen::resolveThreadCounts; doc/command-line-options.md,
// "Thread counts").
//
//   usable            logical CPUs the process may run on: the affinity mask
//                     (Linux, FreeBSD) or the active CPUs (macOS), within a
//                     cgroup CPU quota (Linux, rounded up).
//   physicalCores     physical cores among them (SMT siblings counted once).
//   performanceCores  physical cores of the fastest class: the performance
//                     cores of a hybrid processor (Apple perflevel0, Intel
//                     cpu_core, the highest ARM cpu_capacity), else all.
//
// Each is at least 1 and at most usable.  Detected once, on first use.

#include <string>
#include <vector>

namespace codegen {

struct HostCPUs {
    unsigned usable = 1;
    unsigned physicalCores = 1;
    unsigned performanceCores = 1;
    // How each was found (for -print-thread-config).
    std::string usableSource;
    std::string physicalSource;
    std::string performanceSource;
};

const HostCPUs & hostCPUs();

namespace host_cpus_detail {

// A Linux CPU list ("0-3,8,10-11"); an empty result for a malformed list.
std::vector<unsigned> parseCPUList(const std::string & list);

// Linux detection from the files under root ("" for the real system; a test
// gives a directory holding proc/self/cgroup, sys/fs/cgroup/... and
// sys/devices/...), for the CPUs of the affinity mask.
HostCPUs linuxHostCPUs(const std::string & root, const std::vector<unsigned> & affinity);

} // namespace host_cpus_detail

} // namespace codegen
