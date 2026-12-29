/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include "xlit_phases.h"
#include <kernel/pipeline/driver/compile_statistics.h>
#include <llvm/Support/Format.h>
#include <llvm/Support/raw_ostream.h>
#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <vector>
#include <sys/resource.h>
#include <sys/time.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <fstream>
#include <sstream>
#include <time.h>
#endif

namespace xlit {

namespace {

using kernel::CompileStatistics;

struct Node {
    std::string name;
    PhaseKind kind = PhaseKind::Run;
    Node * parent = nullptr;
    uint64_t total = 0;         // ns
    uint64_t self = 0;          // ns
    uint64_t firstStart = 0;    // steady ns
    unsigned count = 0;
    std::vector<std::unique_ptr<Node>> children;    // in the order of their first start
};

struct Frame {
    Node * node;
    uint64_t start;
    uint64_t nested;            // the total of the phases nested in it
};

bool Enabled = false;
uint64_t MainStart = 0;         // steady ns
double BeforeMain = -1.0;       // s; < 0 if not known
std::mutex TreeLock;
Node Root;
thread_local std::vector<Frame> Stack;

//  The time from the start of the process to now, in seconds (< 0 if not known).
double sinceProcessStart() {
#if defined(__APPLE__)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(getpid())};
    struct kinfo_proc kp;
    size_t len = sizeof(kp);
    if (sysctl(mib, 4, &kp, &len, nullptr, 0) != 0 || len == 0) return -1.0;
    struct timeval now;
    gettimeofday(&now, nullptr);
    const struct timeval & start = kp.kp_proc.p_starttime;
    return (now.tv_sec - start.tv_sec) + (now.tv_usec - start.tv_usec) * 1e-6;
#elif defined(__linux__)
    //  (The start time is in clock ticks since boot: 10 ms, usually.)
    std::ifstream in("/proc/self/stat");
    std::string stat;
    if (!std::getline(in, stat)) return -1.0;
    const size_t close = stat.rfind(')');
    if (close == std::string::npos) return -1.0;
    std::istringstream fields(stat.substr(close + 2));
    std::string field;
    for (unsigned i = 3; i <= 22 && fields >> field; i++) {
        if (i == 22) {
            struct timespec now;
            clock_gettime(CLOCK_BOOTTIME, &now);
            const double start = std::stod(field) / sysconf(_SC_CLK_TCK);
            return now.tv_sec + now.tv_nsec * 1e-9 - start;
        }
    }
    return -1.0;
#else
    return -1.0;
#endif
}

void begin(PhaseKind kind, const std::string & name, uint64_t start) {
    std::lock_guard<std::mutex> guard(TreeLock);
    Node * const parent = Stack.empty() ? &Root : Stack.back().node;
    Node * node = nullptr;
    for (const auto & c : parent->children) {
        if (c->name == name && c->kind == kind) {
            node = c.get();
            break;
        }
    }
    if (node == nullptr) {
        parent->children.push_back(std::make_unique<Node>());
        node = parent->children.back().get();
        node->name = name;
        node->kind = kind;
        node->parent = parent;
        node->firstStart = start;
    }
    Stack.push_back(Frame{node, start, 0});
}

void end(uint64_t now) {
    const Frame f = Stack.back();
    Stack.pop_back();
    const uint64_t elapsed = now - f.start;
    if (!Stack.empty()) Stack.back().nested += elapsed;
    std::lock_guard<std::mutex> guard(TreeLock);
    f.node->total += elapsed;
    f.node->self += elapsed - std::min(elapsed, f.nested);
    f.node->count++;
}

const char * kindName(PhaseKind k) {
    switch (k) {
        case PhaseKind::Startup: return "startup";
        case PhaseKind::Analysis: return "analysis";
        case PhaseKind::Build: return "pipeline build";
        case PhaseKind::Compile: return "compile";
        case PhaseKind::Run: return "run";
    }
    return "";
}

double seconds(uint64_t ns) {return ns * 1e-9;}

//  Nodes of less than this total are summed into "(n others)" of their parent.
constexpr uint64_t ShownThreshold = 1000000;    // 1 ms

void printNode(llvm::raw_ostream & out, const Node & n, unsigned depth);

//  The children of n, at depth.
void printChildren(llvm::raw_ostream & out, const Node & n, unsigned depth) {
    uint64_t hidden = 0;
    unsigned hiddenCount = 0;
    for (const auto & c : n.children) {
        if (c->total < ShownThreshold) {
            hidden += c->total;
            hiddenCount++;
        } else {
            printNode(out, *c, depth);
        }
    }
    if (hiddenCount > 0) {
        const std::string others = std::string(2 * depth, ' ') + "(" + std::to_string(hiddenCount) + " shorter)";
        out << llvm::format("  %-64s %9.3f\n", others.c_str(), seconds(hidden));
    }
}

void printNode(llvm::raw_ostream & out, const Node & n, unsigned depth) {
    std::string label(2 * depth, ' ');
    label += n.name;
    if (n.count > 1) label += " (×" + std::to_string(n.count) + ")";
    out << llvm::format("  %-64s %9.3f %9.3f %9.3f  %s\n", label.c_str(), seconds(n.total), seconds(n.self),
                        seconds(n.firstStart - MainStart), kindName(n.kind));
    printChildren(out, n, depth + 1);
}

void sumByKind(const Node & n, std::array<uint64_t, 5> & byKind) {
    for (const auto & c : n.children) {
        byKind[static_cast<size_t>(c->kind)] += c->self;
        sumByKind(*c, byKind);
    }
}

}

void startPhaseTiming() {
    MainStart = CompileStatistics::now();
    const double since = sinceProcessStart();
    BeforeMain = since;
}

void enablePhaseTiming() {
    if (Enabled) return;
    Enabled = true;
    //  (The options parsed: from the start of main.)
    begin(PhaseKind::Startup, "parse the options", MainStart);
    end(CompileStatistics::now());
}

bool phaseTimingEnabled() {
    return Enabled;
}

PhaseScope::PhaseScope(PhaseKind kind, const std::string & name) {
    if (!Enabled) return;
    begin(kind, name, CompileStatistics::now());
    mActive = true;
}

void PhaseScope::stop() {
    if (!mActive) return;
    mActive = false;
    end(CompileStatistics::now());
}

void reportPhaseTimes(llvm::raw_ostream & out) {
    if (!Enabled) return;
    const uint64_t now = CompileStatistics::now();
    const double wall = seconds(now - MainStart);
    out << "xlit --time-phases (seconds; self: less the phases nested; start: from main)\n";
    if (BeforeMain >= 0) {
        // String literals go through const char *: llvm::format keeps its arguments
        // in a std::tuple, which LLVM 21 cannot build from an array.
        const char * const label = "before main (exec, loading libraries, static initialization)";
        out << llvm::format("  %-64s %9.3f\n", label, BeforeMain);
    }
    out << llvm::format("  %-64s %9s %9s %9s  %s\n", static_cast<const char *>("phase"), static_cast<const char *>("total"),
                        static_cast<const char *>("self"), static_cast<const char *>("start"), static_cast<const char *>("kind"));
    uint64_t phases = 0;
    for (const auto & c : Root.children) phases += c->total;
    printChildren(out, Root, 0);
    std::array<uint64_t, 5> byKind{};
    sumByKind(Root, byKind);
    out << "  by kind (self):";
    for (size_t k = 0; k < byKind.size(); k++) {
        out << llvm::format("  %s %.3f", kindName(static_cast<PhaseKind>(k)), seconds(byKind[k]));
    }
    out << llvm::format("  outside phases %.3f\n", wall - seconds(phases));
    struct rusage usage;
    getrusage(RUSAGE_SELF, &usage);
    const double user = usage.ru_utime.tv_sec + usage.ru_utime.tv_usec * 1e-6;
    const double sys = usage.ru_stime.tv_sec + usage.ru_stime.tv_usec * 1e-6;
#if defined(__APPLE__)
    const double rssMB = usage.ru_maxrss / 1048576.0;      // bytes
#else
    const double rssMB = usage.ru_maxrss / 1024.0;         // KB
#endif
    const double total = wall + (BeforeMain > 0 ? BeforeMain : 0);
    out << llvm::format("  wall %.3f from main (%.3f from exec); CPU user %.3f + sys %.3f = %.2f cores on average; max RSS %.0f MB\n",
                        wall, total, user, sys, (user + sys) / total, rssMB);
    CompileStatistics & s = kernel::compileStatistics();
    const uint64_t kernels = s.cachedKernels + s.sameIRKernels + s.compiledKernels + s.dedupedKernels;
    if (kernels == 0 && s.mainFunctions == 0) {
        out << "  compile threads: no tasks recorded (the MCJIT backend does not record them)\n";
        return;
    }
    const uint64_t first = s.firstTaskStart, last = s.lastTaskEnd;
    const double span = first && last > first ? seconds(last - first) : 0.0;
    out << llvm::format("  compile threads (%u): %llu kernels: %llu from the cache, %llu generated and found there by their IR, %llu compiled, %llu the same as another; %llu main functions\n",
                        s.threads, (unsigned long long)kernels, (unsigned long long)s.cachedKernels.load(),
                        (unsigned long long)s.sameIRKernels.load(), (unsigned long long)s.compiledKernels.load(), (unsigned long long)s.dedupedKernels.load(),
                        (unsigned long long)s.mainFunctions.load());
    out << llvm::format("    busy %.3f over %.3f (from %.3f to %.3f): %.2f of %u threads on average\n",
                        seconds(s.busyNs), span, first ? seconds(first - MainStart) : 0.0, last ? seconds(last - MainStart) : 0.0,
                        span > 0 ? seconds(s.busyNs) / span : 0.0, s.threads);
    if (span > 0) {
        const double idle = s.threads * span - seconds(s.busyNs);
        const double barrier = seconds(s.barrierIdleNs);
        out << llvm::format("    idle %.3f thread-seconds within the span: %.3f at level barriers (the last tasks of a level running),\n"
                            "    %.3f with no task to start (the levels to come not yet made); %llu tasks requeued\n",
                            idle, barrier, idle - barrier, (unsigned long long)s.requeues.load());
    }
    if (!s.levels.empty()) {
        //  The levels that lost the most: threads × span - busy.
        std::vector<size_t> order;
        for (size_t i = 0; i < s.levels.size(); i++) if (s.levels[i].tasks > 0) order.push_back(i);
        auto lost = [&](size_t i) {
            const auto & l = s.levels[i];
            return s.threads * seconds(l.lastEnd - l.firstStart) - seconds(l.busyNs);
        };
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {return lost(a) > lost(b);});
        out << "    " << order.size() << " levels; those losing the most (threads × span - busy):\n";
        for (size_t k = 0; k < order.size() && k < 8; k++) {
            const auto & l = s.levels[order[k]];
            out << llvm::format("      level %4zu: %4llu tasks, %7.3f to %7.3f, busy %7.3f, lost %7.3f, longest %.3f ",
                                order[k], (unsigned long long)l.tasks, seconds(l.firstStart - MainStart), seconds(l.lastEnd - MainStart),
                                seconds(l.busyNs), lost(order[k]), seconds(l.longestNs)) << l.longestName << "\n";
            const auto & t = l.longestTimes;
            out << llvm::format("        (its declaration %.3f, IR generation %.3f, optimization %.3f, codegen %.3f)\n",
                                seconds(t.declareNs), seconds(t.generateNs), seconds(t.optimizeNs), seconds(t.codegenNs));
        }
    }
    if (s.longestNs > 0) {
        out << llvm::format("    longest task %.3f: ", seconds(s.longestNs)) << s.longestName << "\n";
    }
    out << llvm::format("    cache lookups %.3f, cached loads %.3f, declarations (Pablo programs built) %.3f, IR generation %.3f, IR lookups %.3f, optimization %.3f, codegen %.3f,\n"
                        "    cache saves %.3f, objects added %.3f, main functions %.3f\n",
                        seconds(s.cacheLookupNs), seconds(s.cachedLoadNs), seconds(s.declareNs), seconds(s.generateNs),
                        seconds(s.irLookupNs), seconds(s.optimizeNs), seconds(s.codegenNs), seconds(s.cacheSaveNs), seconds(s.objectAddNs), seconds(s.mainNs));
    out << llvm::format("    the main thread: waiting for them %.3f, linking %.3f (in compile)\n", seconds(s.waitNs), seconds(s.linkNs));
}

}
