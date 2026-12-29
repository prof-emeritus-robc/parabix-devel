#pragma once

#include <kernel/core/kernel.h>
#include <type_traits>
#include <functional>
#include <kernel/pipeline/driver/driver.h>
#include <kernel/pipeline/pipeline_layer.h>
#include <boost/container/flat_map.hpp>
#include <kernel/illustrator/illustrator_binding.h>

namespace llvm { class Value; }

class BaseDriver;

namespace kernel {

const static std::string INITIALIZE_FUNCTION_POINTER_SUFFIX = "_IFP";
const static std::string ALLOCATE_SHARED_INTERNAL_STREAMSETS_FUNCTION_POINTER_SUFFIX = "_AFP";
const static std::string INITIALIZE_THREAD_LOCAL_FUNCTION_POINTER_SUFFIX = "_ITFP";
const static std::string ALLOCATE_THREAD_LOCAL_INTERNAL_STREAMSETS_FUNCTION_POINTER_SUFFIX = "_ATFP";
const static std::string DO_SEGMENT_FUNCTION_POINTER_SUFFIX = "_SFP";
const static std::string FINALIZE_THREAD_LOCAL_FUNCTION_POINTER_SUFFIX = "_FTIP";
const static std::string FINALIZE_FUNCTION_POINTER_SUFFIX = "_FIP";

// The function attribute of a chunk of a pipeline's compute function (--pipeline-chunk-size): the ORC
// driver compiles each chunk as a module of its own (doc/working/split-pipeline-compilation.md).
inline constexpr char ComputeChunkAttribute[] = "parabix-compute-chunk";

class PipelineAnalysis;
class PipelineBuilder;
class PipelineCompiler;

class PipelineKernel final : public Kernel {
    friend class Kernel;
    friend class PipelineCompiler;
    friend class PipelineAnalysis;
    friend class PipelineBuilder;
    friend class ProgramBuilder;
    template<typename ... Args>
    friend class TypedProgramBuilder;
    friend class ::BaseDriver;
public:

    static bool classof(const Kernel * const k) {
        return k->getTypeId() == TypeId::Pipeline;
    }

    static bool classof(const void *) { return false; }

public:

    using Scalars = std::vector<Scalar *>;

    using Relationships = std::vector<const Relationship *>;

    enum KernelBindingFlag {
        None = 0
        , Family = 1
    };

    struct KernelBinding {
        Kernel * Object = nullptr;
        unsigned Flags = KernelBindingFlag::None;

        bool isFamilyCall() const {
            return (Flags & KernelBindingFlag::Family) != 0;
        }

        KernelBinding(Kernel * kernel, unsigned flags)
        : Object(kernel)
        , Flags(flags) {

        }
    };

    using Kernels = std::vector<KernelBinding>;

    using PhaseBoundaries = std::vector<std::pair<std::unique_ptr<PipelinePhaseBoundary>, size_t>>;

    struct CallBinding {
        std::string Name;
        llvm::FunctionType * Type;
        void * FunctionPointer;
        Scalars Args;

        mutable llvm::Constant * Callee;

        CallBinding(std::string Name, llvm::FunctionType * Type, void * FunctionPointer, std::initializer_list<Scalar *> && Args)
        : Name(std::move(Name)), Type(Type), FunctionPointer(FunctionPointer), Args(Args.begin(), Args.end()), Callee(nullptr) { }    
    };

    using CallBindings = std::vector<CallBinding>;

    using IllustratorBindings = std::vector<IllustratorBinding>;

    using LengthAssertion = std::array<const StreamSet *, 2>;

    using LengthAssertions = std::vector<LengthAssertion>;

    bool hasSignature() const final { return true; }

    bool isCachable() const override;

    KernelCompilationPriority getCompilationPriority() const final { return KernelCompilationPriority::High; }

    void setInputStreamSetAt(const unsigned i, StreamSet * const value) final;

    void setOutputStreamSetAt(const unsigned i, StreamSet * const value) final;

    void setInputScalarAt(const unsigned i, Scalar * const value) final;

    void setOutputScalarAt(const unsigned i, Scalar * const value) final;

    llvm::StringRef getSignature() const final {
        return mSignature;
    }

    std::string getSourceTag() const final;

    const Kernels & getKernels() const {
        return mKernels;
    }

    const CallBindings & getCallBindings() const {
        return mCallBindings;
    }

    const LengthAssertions & getLengthAssertions() const {
        return mLengthAssertions;
    }

    std::unique_ptr<KernelCompiler> instantiateKernelCompiler(KernelBuilder & b) final;

    ~PipelineKernel() override;

    llvm::Function * addOrDeclareMainFunction(KernelBuilder & b, const MainMethodGenerationType method) const final;

private:
    // KernelBuilder::setCompiler is protected, with friendship granted to PipelineKernel
    // specifically so this wrapper can bracket it around addOrDeclareMainFunction (see
    // its definition for why that's needed); a struct local to that function can't use
    // the friendship directly since it isn't itself a PipelineKernel member.
    void setBuilderCompiler(KernelBuilder & b, KernelCompiler * const compiler) const;
public:

    PipelinePhaseBoundary * InsertPhaseBoundary() {
        auto boundary = std::make_unique<PipelinePhaseBoundary>();
        auto ptr = boundary.get();
        mPhaseBoundaries.emplace_back(std::move(boundary), mKernels.size());
        return ptr;
    }

    // Label the kernels added from now on as belonging to the given stage of the
    // pipeline.  Labels are used only for reporting (e.g., by -EnableCycleCounter).
    void SetStageLabel(llvm::StringRef label) {
        mStageLabels.emplace_back(label.str(), mKernels.size());
    }

    // The stage label of the given kernel, or an empty string if it has none.
    llvm::StringRef getStageLabel(const Kernel * const kernel) const;

    template<typename... OtherBoundaryTypes>
    PipelinePhaseBoundary * InsertLayerBoundary(const StreamSet * const streamSet, const double restriction, OtherBoundaryTypes... other) {
        auto boundary = std::make_unique<PipelinePhaseBoundary>();
        auto ptr = boundary.get();
        __addPhaseBoundary(ptr, streamSet, restriction, other...);
        mPhaseBoundaries.emplace_back(std::move(boundary), mKernels.size());
        return ptr;
    }

protected:

    PipelineKernel(LLVMTypeSystemInterface & ts,
                   std::string && signature,
                   const unsigned numOfKernelFamilyCalls,
                   Kernels && kernels, CallBindings && callBindings,
                   Bindings && stream_inputs, Bindings && stream_outputs,
                   Bindings && scalar_inputs, Bindings && scalar_outputs,
                   Relationships && internallyGenerated,
                   LengthAssertions && lengthAssertions,
                   PhaseBoundaries && layerBoundaries);

    PipelineKernel(LLVMTypeSystemInterface & ts,
                   std::string && signature,
                   AttributeSet && attributes,
                   Bindings && stream_inputs, Bindings && stream_outputs,
                   Bindings && scalar_inputs, Bindings && scalar_outputs);

    static std::string annotateSignatureWithPipelineFlags(std::string && name);

    static std::string makePipelineHashName(const std::string & signature);

    unsigned getNumOfNestedKernelFamilyCalls() const override;

    void addOptimizationPasses(KernelBuilder & b, SelectedOptimizationPasses & passes) const final;

private:

    struct Internal {};

    PipelineKernel(Internal, LLVMTypeSystemInterface & ts,
                   std::string && signature,
                   const unsigned numOfKernelFamilyCalls,
                   Kernels && kernels, CallBindings && callBindings,
                   Bindings && stream_inputs, Bindings && stream_outputs,
                   Bindings && scalar_inputs, Bindings && scalar_outputs,
                   Relationships && internallyGenerated,
                   LengthAssertions && lengthAssertions,
                   PhaseBoundaries && layerBoundaries);

private:

    void addAdditionalInitializationArgTypes(KernelBuilder & b, InitArgTypes & argTypes) const final;

    void recursivelyConstructFamilyKernels(KernelBuilder & b, InitArgs & args, ParamMap & params, NestedStateObjs & toFree) const final;

    void recursivelyListFamilyKernels(llvm::raw_ostream & familyName) const final;

    void generateAllocateSharedInternalStreamSetsMethod(KernelBuilder & b, llvm::Value * expectedNumOfStrides) final;

    void generateAllocateThreadLocalInternalStreamSetsMethod(KernelBuilder & b, llvm::Value * expectedNumOfStrides) final;

    void addAdditionalFunctions(KernelBuilder & b) final;

    // Whether a pipeline that calls KERNEL through its family holds KERNEL's name, for the
    // reports of debugging and statistics options, assertions or the illustrator.  Its
    // signature then holds it too: such a pipeline is not shared by the kernels of the family.
    static bool namesFamilyKernels(const Kernel * kernel);

    void addInternalProperties(KernelBuilder & b) final;

    void generateInitializeMethod(KernelBuilder & b) final;

    void generateInitializeThreadLocalMethod(KernelBuilder & b) final;

    void generateKernelMethod(KernelBuilder & b, llvm::TargetMachine * TM) final;

    void generateFinalizeThreadLocalMethod(KernelBuilder & b) final;

    void generateFinalizeMethod(KernelBuilder & b) final;

protected:

    bool hasInternallyGeneratedStreamSets() const final {
        return !mInternallyGeneratedStreamSets.empty();
    }

    const Relationships & getInternallyGeneratedStreamSets() const final {
        return mInternallyGeneratedStreamSets;
    }

    void writeInternallyGeneratedStreamSetScaleVector(KernelBuilder & b, const Relationships & R, MetadataScaleVector & V, const size_t scale) const final;

    void loadCachedSubclassMetadata(const llvm::Module * m) final;

    ParamMap::PairEntry createRepeatingStreamSet(KernelBuilder & b, const RepeatingStreamSet * streamSet, const size_t maxStrideLength) const;

    const IllustratorBindings & getIllustratorBindings() const {
        return mIllustratorBindings;
    }

private:

    template<typename... OtherBoundaryTypes>
    static void __addPhaseBoundary(PipelinePhaseBoundary * boundary, const StreamSet * const streamSet, const double expected, OtherBoundaryTypes... other) {
        boundary->addExpectedIORatio(streamSet, expected);
        __addPhaseBoundary(boundary, other...);
    }

    template<typename... OtherBoundaryTypes>
    static void __addPhaseBoundary(PipelinePhaseBoundary * boundary) {

    }

public:

     void linkExternalMethods(KernelBuilder & b) final;

protected:

    unsigned                            mNumOfKernelFamilyCalls;
    std::string                         mSignature;
    Relationships                       mInternallyGeneratedStreamSets;
    //  For a pipeline loaded from the object cache: the "rsl" array (the scale of each
    //  repeating streamset, see generateMetaDataForRepeatingStreamSets) recorded in its
    //  .kernel file, as plain integers (the module it came from may be of another context).
    std::vector<uint64_t>               mCachedRepeatingStreamSetScales;
    Kernels                             mKernels;
    CallBindings                        mCallBindings;
    LengthAssertions                    mLengthAssertions;
    IllustratorBindings                 mIllustratorBindings;
    PhaseBoundaries                     mPhaseBoundaries;
    // (label, index of the first kernel it applies to)
    std::vector<std::pair<std::string, size_t>> mStageLabels;
};

}

