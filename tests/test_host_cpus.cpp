/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

// The Linux processor detection of toolchain/host_cpus.h on fake sysfs and
// cgroup trees (hybrid Intel, ARM big.LITTLE, SMT, cgroup v1 and v2 quotas),
// then the detection of this host, which must give sane counts.

#include <toolchain/host_cpus.h>
#include <llvm/ADT/SmallString.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/raw_ostream.h>
#include <fstream>
#include <string>
#include <vector>

using namespace codegen;
using namespace codegen::host_cpus_detail;

static unsigned failures = 0;

static void check(const bool ok, const std::string & what) {
    if (!ok) {
        llvm::errs() << "FAIL: " << what << "\n";
        failures++;
    }
}

static void checkCPUs(const std::string & name, const HostCPUs & H, unsigned usable, unsigned physical, unsigned performance) {
    check(H.usable == usable, name + ": usable " + std::to_string(H.usable) + ", expected " + std::to_string(usable));
    check(H.physicalCores == physical, name + ": physical cores " + std::to_string(H.physicalCores) + ", expected " + std::to_string(physical));
    check(H.performanceCores == performance, name + ": performance cores " + std::to_string(H.performanceCores) + ", expected " + std::to_string(performance));
}

// A fake root directory.
class FakeRoot {
public:
    explicit FakeRoot(const std::string & name) {
        llvm::SmallString<128> dir;
        if (llvm::sys::fs::createUniqueDirectory("host_cpus_" + name, dir)) {
            llvm::errs() << "cannot make a temporary directory\n";
            exit(2);
        }
        root = std::string(dir.str());
    }
    ~FakeRoot() {
        llvm::sys::fs::remove_directories(root);
    }
    void write(const std::string & path, const std::string & contents) {
        const std::string full = root + "/" + path;
        llvm::sys::fs::create_directories(llvm::sys::path::parent_path(full));
        std::ofstream out(full);
        out << contents << "\n";
    }
    // CPU cpu, its SMT siblings and (if given) its capacity.
    void cpu(const unsigned cpu, const std::string & siblings, const std::string & capacity = "") {
        const std::string dir = "sys/devices/system/cpu/cpu" + std::to_string(cpu);
        write(dir + "/topology/core_cpus_list", siblings);
        if (!capacity.empty()) write(dir + "/cpu_capacity", capacity);
    }
    std::string root;
};

static std::vector<unsigned> range(const unsigned lo, const unsigned hi) {
    std::vector<unsigned> v;
    for (unsigned c = lo; c <= hi; ++c) v.push_back(c);
    return v;
}

// 4 performance cores with SMT (CPUs 0-7) and 8 efficiency cores (8-15).
static void intelHybrid(FakeRoot & R) {
    for (unsigned c = 0; c < 8; ++c) {
        const unsigned first = c & ~1u;
        R.cpu(c, std::to_string(first) + "-" + std::to_string(first + 1));
    }
    for (unsigned c = 8; c < 16; ++c) R.cpu(c, std::to_string(c));
    R.write("sys/devices/cpu_core/cpus", "0-7");
}

int main() {
    // CPU lists
    check(parseCPUList("0-3,8,10-11") == std::vector<unsigned>({0, 1, 2, 3, 8, 10, 11}), "parseCPUList 0-3,8,10-11");
    check(parseCPUList("5") == std::vector<unsigned>({5}), "parseCPUList 5");
    check(parseCPUList("3-1").empty(), "parseCPUList 3-1");
    check(parseCPUList("a").empty(), "parseCPUList a");
    check(parseCPUList("").empty(), "parseCPUList (empty)");

    {   FakeRoot R("hybrid");
        intelHybrid(R);
        checkCPUs("Intel hybrid", linuxHostCPUs(R.root, range(0, 15)), 16, 12, 4);
        // taskset to two P-core threads and the E-cores
        checkCPUs("Intel hybrid, CPUs 0,1,8-15", linuxHostCPUs(R.root, parseCPUList("0,1,8-15")), 10, 9, 1);
        // taskset to E-cores only: no performance cores in the mask, all are one class
        checkCPUs("Intel hybrid, CPUs 8-11", linuxHostCPUs(R.root, range(8, 11)), 4, 4, 4);
    }
    {   FakeRoot R("cgroup2");
        intelHybrid(R);
        R.write("proc/self/cgroup", "0::/user.slice/job");
        R.write("sys/fs/cgroup/user.slice/job/cpu.max", "250000 100000");
        R.write("sys/fs/cgroup/user.slice/cpu.max", "max 100000");
        const auto H = linuxHostCPUs(R.root, range(0, 15));
        checkCPUs("cgroup v2 quota 2.5", H, 3, 3, 3);
        check(H.usableSource == "cgroup CPU quota", "cgroup v2 source: " + H.usableSource);
        // an ancestor's quota applies
        R.write("sys/fs/cgroup/user.slice/cpu.max", "100000 100000");
        checkCPUs("cgroup v2 ancestor quota 1", linuxHostCPUs(R.root, range(0, 15)), 1, 1, 1);
    }
    {   FakeRoot R("cgroup2none");
        for (unsigned c = 0; c < 4; ++c) R.cpu(c, std::to_string(c));
        R.write("proc/self/cgroup", "0::/");
        R.write("sys/fs/cgroup/cpu.max", "max 100000");
        checkCPUs("cgroup v2 no quota", linuxHostCPUs(R.root, range(0, 3)), 4, 4, 4);
    }
    {   FakeRoot R("cgroup1");
        for (unsigned c = 0; c < 8; ++c) R.cpu(c, std::to_string(c));
        R.write("proc/self/cgroup", "12:memory:/docker/abc\n3:cpu,cpuacct:/docker/abc\n");
        R.write("sys/fs/cgroup/cpu,cpuacct/docker/abc/cpu.cfs_quota_us", "150000");
        R.write("sys/fs/cgroup/cpu,cpuacct/docker/abc/cpu.cfs_period_us", "100000");
        checkCPUs("cgroup v1 quota 1.5", linuxHostCPUs(R.root, range(0, 7)), 2, 2, 2);
    }
    {   FakeRoot R("cgroup1container");
        // Inside a container, the path names the host's cgroup; the mount root is the container's.
        for (unsigned c = 0; c < 8; ++c) R.cpu(c, std::to_string(c));
        R.write("proc/self/cgroup", "3:cpu,cpuacct:/docker/abc\n");
        R.write("sys/fs/cgroup/cpu/cpu.cfs_quota_us", "300000");
        R.write("sys/fs/cgroup/cpu/cpu.cfs_period_us", "100000");
        checkCPUs("cgroup v1 quota at the mount root", linuxHostCPUs(R.root, range(0, 7)), 3, 3, 3);
        R.write("sys/fs/cgroup/cpu/cpu.cfs_quota_us", "-1");
        checkCPUs("cgroup v1 no quota", linuxHostCPUs(R.root, range(0, 7)), 8, 8, 8);
    }
    {   FakeRoot R("biglittle");
        for (unsigned c = 0; c < 4; ++c) R.cpu(c, std::to_string(c), "446");
        for (unsigned c = 4; c < 8; ++c) R.cpu(c, std::to_string(c), "1024");
        const auto H = linuxHostCPUs(R.root, range(0, 7));
        checkCPUs("big.LITTLE", H, 8, 8, 4);
        check(H.performanceSource == "cpu_capacity", "big.LITTLE source: " + H.performanceSource);
        checkCPUs("big.LITTLE, CPUs 0-5", linuxHostCPUs(R.root, range(0, 5)), 6, 6, 2);
    }
    {   FakeRoot R("smt");
        // 4 cores, 2 threads each, siblings n and n+4
        for (unsigned c = 0; c < 8; ++c) R.cpu(c, std::to_string(c % 4) + "," + std::to_string(c % 4 + 4));
        checkCPUs("SMT", linuxHostCPUs(R.root, range(0, 7)), 8, 4, 4);
    }
    {   FakeRoot R("nosysfs");
        const auto H = linuxHostCPUs(R.root, range(0, 3));
        checkCPUs("no sysfs", H, 4, 4, 4);
    }

    // This host
    const auto & H = hostCPUs();
    check(H.usable >= 1 && H.physicalCores >= 1 && H.performanceCores >= 1, "this host: counts at least 1");
    check(H.physicalCores <= H.usable && H.performanceCores <= H.physicalCores, "this host: performance <= physical <= usable");
    llvm::outs() << "this host: " << H.usable << " usable (" << H.usableSource << "), "
                 << H.physicalCores << " physical (" << H.physicalSource << "), "
                 << H.performanceCores << " performance (" << H.performanceSource << ")\n";

    if (failures) {
        llvm::errs() << failures << " failures\n";
        return 1;
    }
    llvm::outs() << "all host CPU detection tests passed\n";
    return 0;
}
