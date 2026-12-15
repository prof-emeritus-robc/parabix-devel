/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <toolchain/host_cpus.h>

#include <llvm/Support/Threading.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

#if defined(__linux__)
#include <sched.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#elif defined(__FreeBSD__)
#include <sys/param.h>
#include <sys/cpuset.h>
#endif

namespace codegen {

namespace host_cpus_detail {

// The contents of a file with surrounding white space removed; empty if it
// cannot be read.
static std::string readTrimmed(const std::string & path) {
    std::ifstream in(path);
    if (!in) return std::string();
    std::stringstream s;
    s << in.rdbuf();
    std::string text = s.str();
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return std::string();
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

static bool parseUnsigned(const std::string & text, unsigned long long & value) {
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) return false;
    errno = 0;
    value = std::strtoull(text.c_str(), nullptr, 10);
    return errno == 0;
}

std::vector<unsigned> parseCPUList(const std::string & list) {
    std::vector<unsigned> cpus;
    std::stringstream in(list);
    std::string item;
    while (std::getline(in, item, ',')) {
        if (item.empty()) continue;
        const auto dash = item.find('-');
        unsigned long long lo = 0, hi = 0;
        if (dash == std::string::npos) {
            if (!parseUnsigned(item, lo)) return {};
            hi = lo;
        } else if (!parseUnsigned(item.substr(0, dash), lo) || !parseUnsigned(item.substr(dash + 1), hi) || hi < lo) {
            return {};
        }
        if (hi > 1u << 20) return {};
        for (auto c = lo; c <= hi; ++c) cpus.push_back(static_cast<unsigned>(c));
    }
    std::sort(cpus.begin(), cpus.end());
    cpus.erase(std::unique(cpus.begin(), cpus.end()), cpus.end());
    return cpus;
}

// The parent of an absolute cgroup path ("/a/b" -> "/a", "/a" -> "/").
static std::string parentCgroup(const std::string & path) {
    const auto slash = path.find_last_of('/');
    if (slash == 0 || slash == std::string::npos) return "/";
    return path.substr(0, slash);
}

static std::string joinCgroup(const std::string & base, const std::string & path) {
    return (path == "/") ? base : base + path;
}

// The CPU limit of a cgroup v2 cpu.max ("max 100000", "150000 100000"); 0 for none.
static double cgroupV2Limit(const std::string & file) {
    std::stringstream in(readTrimmed(file));
    std::string quota, period;
    if (!(in >> quota >> period) || quota == "max") return 0;
    unsigned long long q, p;
    if (!parseUnsigned(quota, q) || !parseUnsigned(period, p) || q == 0 || p == 0) return 0;
    return static_cast<double>(q) / static_cast<double>(p);
}

// The CPU limit of a cgroup v1 directory (cpu.cfs_quota_us, -1 for none); 0 for none.
static double cgroupV1Limit(const std::string & dir) {
    const auto quota = readTrimmed(dir + "/cpu.cfs_quota_us");
    unsigned long long q, p;
    if (!parseUnsigned(quota, q) || !parseUnsigned(readTrimmed(dir + "/cpu.cfs_period_us"), p) || q == 0 || p == 0) return 0;
    return static_cast<double>(q) / static_cast<double>(p);
}

// The smallest CPU quota of the cgroups of this process and their ancestors
// (in CPUs, possibly fractional); 0 if none.
static double cgroupCPULimit(const std::string & root) {
    std::ifstream in(root + "/proc/self/cgroup");
    std::string line;
    double limit = 0;
    auto consider = [&limit](const double l) {
        if (l > 0 && (limit == 0 || l < limit)) limit = l;
    };
    while (std::getline(in, line)) {
        // hierarchy-ID:controller-list:cgroup-path
        const auto c1 = line.find(':');
        if (c1 == std::string::npos) continue;
        const auto c2 = line.find(':', c1 + 1);
        if (c2 == std::string::npos) continue;
        const auto id = line.substr(0, c1);
        const auto controllers = line.substr(c1 + 1, c2 - c1 - 1);
        std::string path = line.substr(c2 + 1);
        if (path.empty() || path[0] != '/') continue;
        if (id == "0" && controllers.empty()) {
            // cgroup v2: the quota of the cgroup or any ancestor applies.  In a
            // container the path may name a cgroup outside its namespace, so
            // the walk ends at the mount's root, which is the container's own.
            const std::string base = root + "/sys/fs/cgroup";
            for (;;) {
                consider(cgroupV2Limit(joinCgroup(base, path) + "/cpu.max"));
                if (path == "/") break;
                path = parentCgroup(path);
            }
        } else {
            std::stringstream names(controllers);
            std::string name;
            bool cpu = false;
            while (std::getline(names, name, ',')) cpu |= (name == "cpu");
            if (!cpu) continue;
            for (const char * mount : {"/sys/fs/cgroup/cpu,cpuacct", "/sys/fs/cgroup/cpu"}) {
                const std::string base = root + mount;
                consider(cgroupV1Limit(joinCgroup(base, path)));
                consider(cgroupV1Limit(base));
            }
        }
    }
    return limit;
}

static std::string cpuDir(const std::string & root, const unsigned cpu) {
    return root + "/sys/devices/system/cpu/cpu" + std::to_string(cpu);
}

// The number of physical cores among cpus: the distinct sets of SMT siblings.
static unsigned countPhysicalCores(const std::string & root, const std::vector<unsigned> & cpus, bool & known) {
    std::set<std::string> cores;
    known = true;
    for (const auto cpu : cpus) {
        auto siblings = readTrimmed(cpuDir(root, cpu) + "/topology/core_cpus_list");
        if (siblings.empty()) siblings = readTrimmed(cpuDir(root, cpu) + "/topology/thread_siblings_list");
        if (siblings.empty()) {
            known = false;
            return static_cast<unsigned>(cpus.size());
        }
        cores.insert(siblings);
    }
    return static_cast<unsigned>(cores.size());
}

HostCPUs linuxHostCPUs(const std::string & root, const std::vector<unsigned> & affinity) {
    HostCPUs H;
    H.usable = std::max<unsigned>(affinity.size(), 1);
    H.usableSource = "affinity mask";
    const double quota = cgroupCPULimit(root);
    if (quota > 0) {
        const auto limit = std::max(static_cast<unsigned>(std::ceil(quota - 1e-9)), 1u);
        if (limit < H.usable) {
            H.usable = limit;
            H.usableSource = "cgroup CPU quota";
        }
    }

    bool known;
    H.physicalCores = countPhysicalCores(root, affinity, known);
    H.physicalSource = known ? "sysfs topology" : "logical CPUs (no sysfs topology)";

    // The fastest class of core among the CPUs of the mask.
    std::vector<unsigned> fastest;
    const auto hybridCores = parseCPUList(readTrimmed(root + "/sys/devices/cpu_core/cpus"));
    if (!hybridCores.empty()) {
        std::set_intersection(affinity.begin(), affinity.end(), hybridCores.begin(), hybridCores.end(),
                              std::back_inserter(fastest));
        H.performanceSource = "cpu_core (hybrid)";
    } else {
        std::map<unsigned long long, std::vector<unsigned>> byCapacity;
        bool all = !affinity.empty();
        for (const auto cpu : affinity) {
            unsigned long long capacity;
            if (!parseUnsigned(readTrimmed(cpuDir(root, cpu) + "/cpu_capacity"), capacity)) {
                all = false;
                break;
            }
            byCapacity[capacity].push_back(cpu);
        }
        if (all && byCapacity.size() > 1) {
            fastest = byCapacity.rbegin()->second;
            H.performanceSource = "cpu_capacity";
        }
    }
    if (fastest.empty()) {
        H.performanceCores = H.physicalCores;
        H.performanceSource = "one class of core";
    } else {
        H.performanceCores = countPhysicalCores(root, fastest, known);
    }

    H.physicalCores = std::max(std::min(H.physicalCores, H.usable), 1u);
    H.performanceCores = std::max(std::min(H.performanceCores, H.usable), 1u);
    return H;
}

} // namespace host_cpus_detail

#if defined(__APPLE__)
static bool sysctlUnsigned(const char * name, unsigned & value) {
    int v = 0;
    size_t size = sizeof(v);
    if (sysctlbyname(name, &v, &size, nullptr, 0) != 0 || v <= 0) return false;
    value = static_cast<unsigned>(v);
    return true;
}
#endif

static HostCPUs detectHostCPUs() {
    HostCPUs H;
#if defined(__linux__)
    std::vector<unsigned> affinity;
    for (size_t n = 1024; n <= (1u << 16) && affinity.empty(); n *= 4) {
        cpu_set_t * const set = CPU_ALLOC(n);
        if (set == nullptr) break;
        const size_t size = CPU_ALLOC_SIZE(n);
        CPU_ZERO_S(size, set);
        if (sched_getaffinity(0, size, set) == 0) {
            for (size_t c = 0; c < n; ++c) {
                if (CPU_ISSET_S(c, size, set)) affinity.push_back(static_cast<unsigned>(c));
            }
            CPU_FREE(set);
            break;
        }
        const int error = errno;   // EINVAL: the set is too small for the kernel's
        CPU_FREE(set);
        if (error != EINVAL) break;
    }
    if (!affinity.empty()) {
        return host_cpus_detail::linuxHostCPUs("", affinity);
    }
#elif defined(__APPLE__)
    unsigned active, physical, levels, perf;
    if (sysctlUnsigned("hw.activecpu", active)) {
        H.usable = active;
        H.usableSource = "hw.activecpu";
        if (sysctlUnsigned("hw.physicalcpu", physical)) {
            H.physicalCores = physical;
            H.physicalSource = "hw.physicalcpu";
        } else {
            H.physicalCores = active;
            H.physicalSource = "logical CPUs";
        }
        if (sysctlUnsigned("hw.nperflevels", levels) && levels > 1 && sysctlUnsigned("hw.perflevel0.physicalcpu", perf)) {
            H.performanceCores = perf;
            H.performanceSource = "hw.perflevel0";
        } else {
            H.performanceCores = H.physicalCores;
            H.performanceSource = "one class of core";
        }
        H.physicalCores = std::max(std::min(H.physicalCores, H.usable), 1u);
        H.performanceCores = std::max(std::min(H.performanceCores, H.usable), 1u);
        return H;
    }
#elif defined(__FreeBSD__)
    cpuset_t set;
    CPU_ZERO(&set);
    if (cpuset_getaffinity(CPU_LEVEL_WHICH, CPU_WHICH_PID, -1, sizeof(set), &set) == 0 && CPU_COUNT(&set) > 0) {
        H.usable = static_cast<unsigned>(CPU_COUNT(&set));
        H.usableSource = "affinity mask";
    }
#endif
    if (H.usableSource.empty()) {
        H.usable = std::max(std::thread::hardware_concurrency(), 1u);
        H.usableSource = "std::thread::hardware_concurrency";
    }
    const int cores = llvm::get_physical_cores();
    if (cores > 0) {
        H.physicalCores = static_cast<unsigned>(cores);
        H.physicalSource = "llvm::get_physical_cores";
    } else {
        H.physicalCores = H.usable;
        H.physicalSource = "logical CPUs";
    }
    H.physicalCores = std::max(std::min(H.physicalCores, H.usable), 1u);
    H.performanceCores = H.physicalCores;
    H.performanceSource = "one class of core";
    return H;
}

const HostCPUs & hostCPUs() {
    static const HostCPUs H = detectHostCPUs();
    return H;
}

} // namespace codegen
