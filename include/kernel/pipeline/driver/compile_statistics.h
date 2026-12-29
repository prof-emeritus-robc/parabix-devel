/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

//  Where the time of compiling kernels goes, summed over the compile threads of
//  the ORC JIT backend (see --compile-threads) and the waits of the thread that
//  calls compile(): collected always (a few clock readings per kernel, against
//  milliseconds of compiling one), reported by tools that ask for it (xlit
//  --time-phases).  The MCJIT backend does not collect them.
//  Times are in nanoseconds; the span of the workers' tasks is in nanoseconds of
//  std::chrono::steady_clock since its epoch (0 if no task ran).

namespace kernel {

//  The times of a task (declarations, IR generation, optimization, codegen),
//  kept for the longest task of each level.
struct CompileTaskTimes {
    uint64_t declareNs = 0, generateNs = 0, optimizeNs = 0, codegenNs = 0;
};

struct CompileStatistics {
    using TaskTimes = CompileTaskTimes;
    //  The times of the task the calling worker is running.
    static inline thread_local TaskTimes current;
    std::atomic<uint64_t> cachedKernels{0};      // loaded from the object cache
    std::atomic<uint64_t> compiledKernels{0};    // generated, optimized and compiled
    std::atomic<uint64_t> sameIRKernels{0};      // generated, their objects then found in the object cache by the IR
    std::atomic<uint64_t> dedupedKernels{0};     // the same kernel as another of the run
    std::atomic<uint64_t> mainFunctions{0};
    std::atomic<uint64_t> cacheLookupNs{0};      // looking up and reading entries, hit or miss
    std::atomic<uint64_t> cachedLoadNs{0};       // restoring the kernels of the hits, adding their objects
    std::atomic<uint64_t> declareNs{0};          // the modules and state types of the misses (a Pablo kernel
                                                 // builds its program here: PabloKernel::addInternalProperties)
    std::atomic<uint64_t> generateNs{0};         // generating the IR
    std::atomic<uint64_t> irLookupNs{0};         // hashing the IR and looking for an object of it
    std::atomic<uint64_t> optimizeNs{0};         // the IR optimization passes
    std::atomic<uint64_t> codegenNs{0};          // the back end: the object code
    std::atomic<uint64_t> cacheSaveNs{0};
    std::atomic<uint64_t> objectAddNs{0};        // adding the objects compiled to the JIT
    std::atomic<uint64_t> mainNs{0};             // the main functions of the programs
    std::atomic<uint64_t> busyNs{0};             // all the tasks of the workers
    std::atomic<uint64_t> waitNs{0};             // the calling thread waiting for the workers
    std::atomic<uint64_t> linkNs{0};             // the calling thread linking the program (symbol lookup)
    std::atomic<uint64_t> firstTaskStart{0};
    std::atomic<uint64_t> lastTaskEnd{0};
    std::atomic<uint64_t> requeues{0};           // tasks put back: the same kernel as another not yet declared
    //  The time workers slept while the lowest level with tasks in flight had
    //  none left to start (its last tasks running: the levels are run in
    //  order, see CPUDriverWorkQueue::pop).
    std::atomic<uint64_t> barrierIdleNs{0};
    unsigned threads = 0;
    //  The task groups (levels: one for each generateUncachedKernels, i.e. each
    //  pipeline made, nested ones first) in order.
    struct Level {
        uint64_t tasks = 0;
        uint64_t firstStart = 0;
        uint64_t lastEnd = 0;
        uint64_t busyNs = 0;
        uint64_t longestNs = 0;
        std::string longestName;
        TaskTimes longestTimes;
    };
    std::vector<Level> levels;
    //  The longest task, and the kernel it compiled or loaded.
    std::mutex longestLock;
    uint64_t longestNs = 0;
    std::string longestName;

    static uint64_t now() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    //  A task of a worker, from start to end.
    void recordTask(uint64_t start, uint64_t end, const std::string & name, size_t level) {
        busyNs += end - start;
        const TaskTimes times = current;
        current = TaskTimes{};
        {
            std::lock_guard<std::mutex> guard(longestLock);
            if (end - start > longestNs) {
                longestNs = end - start;
                longestName = name;
            }
            if (levels.size() <= level) levels.resize(level + 1);
            Level & l = levels[level];
            l.tasks++;
            if (l.firstStart == 0 || start < l.firstStart) l.firstStart = start;
            if (end > l.lastEnd) l.lastEnd = end;
            l.busyNs += end - start;
            if (end - start > l.longestNs) {
                l.longestNs = end - start;
                l.longestName = name;
                l.longestTimes = times;
            }
        }
        uint64_t first = firstTaskStart.load();
        while ((first == 0 || start < first) && !firstTaskStart.compare_exchange_weak(first, start)) {}
        uint64_t last = lastTaskEnd.load();
        while (end > last && !lastTaskEnd.compare_exchange_weak(last, end)) {}
    }
};

CompileStatistics & compileStatistics();

}
