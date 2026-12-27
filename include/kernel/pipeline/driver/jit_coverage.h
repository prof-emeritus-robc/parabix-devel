/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <llvm/IR/PassManager.h>

namespace kernel {

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief JITCoveragePass
 *
 * Records which edges out of the conditional branches and switches of the generated code are taken: each edge
 * gets a block that stores 1 to a byte of this process.  On exit, the edges taken are written to
 * codegen::JITCoverageFile ($PARABIX_JIT_COVERAGE_FILE), after those of earlier processes, with the modules
 * (kernels) compiled:
 *
 *      # parabix-jit-coverage 1
 *      M <module identifier>
 *      F <number of edges> <function>
 *      <branch>:<successor>            an edge taken: the ordinal of the branch in the function,
 *                                      and that of the successor
 *
 * Names are escaped as by llvm::printEscapedString.  The ordinals are those of one build.
 *
 * The addresses of the bytes are constants of the code, which is therefore of use to this process only: see
 * cachePrefix (lib/objcache/object_cache.cpp).
 ** ------------------------------------------------------------------------------------------------------------- */
struct JITCoveragePass : public llvm::PassInfoMixin<JITCoveragePass> {
    llvm::PreservedAnalyses run(llvm::Function & F, llvm::FunctionAnalysisManager &);
    static bool isRequired() { return true; }
};

}
