/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  The phases of an xlit run, timed with --time-phases: where the time of a
//  cold start goes (doc/xlit.md §10, Compile and run times).  A phase is a
//  scope of the calling thread; phases nest, and each is reported in the tree
//  of the phases that were open when it began (the same phase reached by
//  another path is another node), with its total time and its self time (the
//  total less that of the phases nested in it).  Each phase has a kind; the
//  self times are summed by kind, so that time spent analyzing a transform
//  while building a pipeline (analyses are computed on demand) counts as
//  analysis.  Phases are timed only once enabled (a disabled scope does
//  nothing).

#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace llvm {class raw_ostream;}

namespace xlit {

enum class PhaseKind {Startup, Analysis, Build, Compile, Run};

//  Called first in main: the start of the run (and of the phase of parsing the
//  options, recorded by enablePhaseTiming).
void startPhaseTiming();
//  Enables timing (after the options are parsed: their parsing becomes the
//  first phase).
void enablePhaseTiming();
bool phaseTimingEnabled();
//  The report, from the start of the process: the time before main, the tree
//  of phases, the self times by kind, the CPU time of the process, and the
//  statistics of the compile threads (see kernel::CompileStatistics).
void reportPhaseTimes(llvm::raw_ostream & out);

class PhaseScope {
public:
    PhaseScope(PhaseKind kind, const std::string & name);
    PhaseScope(const PhaseScope &) = delete;
    PhaseScope & operator=(const PhaseScope &) = delete;
    ~PhaseScope() {stop();}
    //  Ends the phase before the end of the scope.
    void stop();
private:
    bool mActive = false;
};

//  The value of f, timed as a phase.
template <typename F>
auto timedPhase(PhaseKind kind, const char * name, F && f) {
    PhaseScope scope(kind, name);
    return std::forward<F>(f)();
}

}
