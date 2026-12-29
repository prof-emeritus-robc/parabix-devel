#include <kernel/pipeline/pipeline_builder.h>
#include <kernel/pipeline/program_builder.h>
#include "compiler/pipeline_compiler.hpp"
#include <kernel/core/kernel_builder.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/Timer.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Constants.h>
#include <toolchain/toolchain.h>

using namespace llvm;

#define ADD_CL_SCALAR(Id,Type) \
    mTarget->mInputScalars.emplace_back(Id, mDriver.CreateCommandLineScalar(CommandLineScalarType::Type))

namespace kernel {

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief compile()
 ** ------------------------------------------------------------------------------------------------------------- */
void * ProgramBuilder::compile() {
    Kernel * const kernel = makeProgramKernel();
    if (LLVM_UNLIKELY(kernel == nullptr)) {
        report_fatal_error("Main pipeline contains no kernels nor function calls.");
    }
    NamedRegionTimer T(kernel->getSignature(), kernel->getName(), "pipeline", "Pipeline Compilation", codegen::TimeKernelsIsEnabled);
    return compileKernel(kernel);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief compileKernel
 ** ------------------------------------------------------------------------------------------------------------- */
void * ProgramBuilder::compileKernel(Kernel * const kernel) {
    mDriver.addKernel(kernel);
    mDriver.generateUncachedKernels();
    return mDriver.finalizeObject(kernel);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief makeKernel
 ** ------------------------------------------------------------------------------------------------------------- */
Kernel * ProgramBuilder::makeKernel() {
    // A pipeline compiles as nested only if it is internally synchronized
    // (PipelineAnalysis::IsNestedPipeline). Without the attribute, a pipeline called by
    // another would compile as a main program: with threads of its own, which run its
    // kernels concurrently, and with returned output buffers (issue #31).
    if (!mTarget->hasAttribute(AttrId::InternallySynchronized)) {
        setExternallySynchronized(true);
    }
    // A nested pipeline may not finish in its final invocation: a partition after one whose
    // output rate is variable (e.g. after a deletion, FilterByMask) runs its final partial
    // stride only once it sees that partition terminated, in a later iteration. The calling
    // pipeline takes a kernel's final invocation as its termination unless the kernel must
    // terminate explicitly, and the nested pipeline would lose the end of its output
    // (issue #31). Its termination signal (hasPipelineTerminated) tells the caller when
    // its sink partitions have terminated.
    if (!mTarget->hasAttribute(AttrId::MustExplicitlyTerminate)) {
        mTarget->addAttribute(MustExplicitlyTerminate());
    }
    // The calling pipeline takes the items it gives a kernel with a Fixed (or PartialSum or
    // Greedy) rate input as processed. A nested pipeline may process fewer: a partition may
    // need the items of several strides of the pipeline kernel, or lookahead. The caller would
    // move past those left over, and the nested pipeline read them later from memory that no
    // longer holds them. With a Deferred input, it returns the items it has processed (see
    // updateExternalConsumedItemCounts), and the caller keeps the others and gives them again.
    for (Binding & input : mTarget->mInputStreamSets) {
        const ProcessingRate & rate = input.getRate();
        if (!input.isDeferred() && (rate.isFixed() || rate.isPartialSum() || rate.isGreedy())) {
            input.addAttribute(Deferred());
        }
    }
    // Likewise, the caller takes a Fixed rate output as produced for all of the input it gave,
    // unless the output is Deferred: then it reads the count that the nested pipeline returns.
    for (Binding & output : mTarget->mOutputStreamSets) {
        if (!output.isDeferred() && output.getRate().isFixed()) {
            output.addAttribute(Deferred());
        }
    }
    return makeProgramKernel();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief makeProgramKernel
 ** ------------------------------------------------------------------------------------------------------------- */
Kernel * ProgramBuilder::makeProgramKernel() {
    if (codegen::EnableDynamicMultithreading) {
        ADD_CL_SCALAR(MINIMUM_NUM_OF_THREADS, MinThreadCount);
        ADD_CL_SCALAR(MAXIMUM_NUM_OF_THREADS, MaxThreadCount);
        ADD_CL_SCALAR(DYNAMIC_MULTITHREADING_SEGMENT_PERIOD, DynamicMultithreadingPeriod);
        ADD_CL_SCALAR(DYNAMIC_MULTITHREADING_ADDITIONAL_THREAD_SYNCHRONIZATION_THRESHOLD, DynamicMultithreadingAddSynchronizationThreshold);
        ADD_CL_SCALAR(DYNAMIC_MULTITHREADING_REMOVE_THREAD_SYNCHRONIZATION_THRESHOLD, DynamicMultithreadingRemoveSynchronizationThreshold);
    } else {
        ADD_CL_SCALAR(MAXIMUM_NUM_OF_THREADS, MaxThreadCount);
    }
    // ADD_CL_SCALAR(BUFFER_SEGMENT_LENGTH, BufferSegmentLength);
    mDriver.generateUncachedKernels();
    return PipelineBuilder::makeKernel();

}

ProgramBuilder::ProgramBuilder(BaseDriver & driver, PipelineKernel * const kernel)
: PipelineBuilder(driver, kernel) {
    mIsProgram = true;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief makePipelineKernel
 ** ------------------------------------------------------------------------------------------------------------- */
PipelineKernel * ProgramBuilder::makePipelineKernel(BaseDriver & driver, PipelineConfig && config) {
    // An output scalar given only its type (by the run-time form) gets a scalar of its own.
    for (Binding & binding : config.OutputScalars) {
        if (binding.getRelationship() == nullptr && binding.getType()) {
            binding.setRelationship(driver.CreateScalar(binding.getType()));
        }
    }
    return new PipelineKernel(*driver.getMainBuilder(),
                              std::move(config.Signature),
                              std::move(config.Attributes),
                              std::move(config.InputStreamSets), std::move(config.OutputStreamSets),
                              std::move(config.InputScalars), std::move(config.OutputScalars));
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief CreatePipeline (the run-time form)
 ** ------------------------------------------------------------------------------------------------------------- */
ProgramBuilder CreatePipeline(BaseDriver & driver, PipelineConfig config) {
    auto check = [](const Bindings & bindings, const char * kind) {
        for (const Binding & binding : bindings) {
            if (LLVM_UNLIKELY(binding.getRelationship() == nullptr)) {
                report_fatal_error(Twine("CreatePipeline: ") + kind + " " + binding.getName() + " has no stream set or scalar");
            }
        }
    };
    check(config.InputStreamSets, "input stream set");
    check(config.OutputStreamSets, "output stream set");
    check(config.InputScalars, "input scalar");
    PipelineKernel * const kernel = ProgramBuilder::makePipelineKernel(driver, std::move(config));
    check(kernel->getOutputScalarBindings(), "output scalar");
    return ProgramBuilder(driver, kernel);
}

}
