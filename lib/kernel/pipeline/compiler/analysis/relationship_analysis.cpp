#include "pipeline_analysis.hpp"
#include "lexographic_ordering.hpp"
#include "../internal/popcount_kernel.h"
#include "../internal/regionselectionkernel.h"
#include <boost/graph/topological_sort.hpp>
#include <llvm/Support/ErrorHandling.h>
#include <toolchain/toolchain.h>

namespace kernel {

// TODO: support call bindings that produce output that are inputs of
// other call bindings or become scalar outputs of the pipeline

// TODO: with a better model of stride rates, we could determine whether
// being unable to execute a kernel implies we won't be able to execute
// another and "skip" over the unnecessary kernels.

using RefVector = SmallVector<ProgramGraph::Vertex, 4>;

using KernelVertexVec = SmallVector<ProgramGraph::Vertex, 64>;

struct TruncatedStreamSetData {

    TruncatedStreamSetData(const unsigned producer, const unsigned binding, StreamSet * const src, const unsigned streamSet)
    : Producer(producer)
    , Binding(binding)
    , SourceData(src)
    , TruncatedStreamSetVertex(streamSet) {

    }

    const unsigned Producer;
    const unsigned Binding;
    StreamSet * const SourceData;
    const unsigned TruncatedStreamSetVertex;
};

using TruncatedStreamSetVec = SmallVector<TruncatedStreamSetData, 2>;

using CommandLineScalarVec = std::array<Relationship *, (unsigned)CommandLineScalarType::CommandLineScalarCount>;

using RedundantStreamSetMap = PipelineAnalysis::RedundantStreamSetMap;

using StreamSetVertexMap = flat_map<Relationship *, ProgramGraph::Vertex>;

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateInitialPipelineGraph
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineAnalysis::generateInitialPipelineGraph(KernelBuilder & b) {

//TODO: change enum tag to distinguish relationships and streamsets

struct RelationshipGraphBuilder {

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief addProducerRelationships
     ** ------------------------------------------------------------------------------------------------------------- */
    void addProducerStreamSets(const PortType portType, const unsigned producer, const Bindings & array) {
        const auto n = array.size();
        for (unsigned i = 0; i < n; ++i) {
            const Binding & item = array[i];
            const auto binding = G.add(RelationshipNode::IsBinding, &item);
            add_edge(producer, binding, RelationshipType{portType, i}, G);
            const auto rel = item.getRelationship();
            assert (isa<StreamSet>(rel) || isa<TruncatedStreamSet>(rel));
            const auto relationship = G.addOrFind(RelationshipNode::IsStreamSet, rel);
            add_edge(binding, relationship, RelationshipType{portType, i}, G);
            if (isa<TruncatedStreamSet>(rel)) {
                const Relationship * d = rel;
                for (;;) {
                    d = cast<TruncatedStreamSet>(d)->getData();
                    if (LLVM_LIKELY(!isa<TruncatedStreamSet>(d))) {
                        break;
                    }
                }
                assert (isa<StreamSet>(d) || isa<RepeatingStreamSet>(d));
                const auto s = static_cast<const StreamSet *>(d);
                TruncatedStreamSets.emplace_back(producer, binding, const_cast<StreamSet *>(s), relationship);
            }
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief canonicalizeAnyCommandLineScalar
     ** ------------------------------------------------------------------------------------------------------------- */
    inline Relationship * canonicalizeAnyCommandLineScalar(Relationship * const rel) { assert (rel);
        if (isa<CommandLineScalar>(rel)) {
            const unsigned k = (unsigned)cast<CommandLineScalar>(rel)->getCLType();
            if (CommandLineScalars[k] == nullptr) {
                CommandLineScalars[k] = rel;
            } else {
                return CommandLineScalars[k];
            }
        }
        return rel;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief addProducerRelationships
     ** ------------------------------------------------------------------------------------------------------------- */
    void addProducerScalars(const PortType portType, const unsigned producer, const Bindings & array) {
        const auto n = array.size();
        for (unsigned i = 0; i < n; ++i) {
            Relationship * const r = canonicalizeAnyCommandLineScalar(array[i].getRelationship());
            assert (isa<Scalar>(r) || isa<CommandLineScalar>(r));
            const auto relationship = G.addOrFind(RelationshipNode::IsScalar, r);
            add_edge(producer, relationship, RelationshipType{portType, i}, G);
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief addConsumerRelationships
     ** ------------------------------------------------------------------------------------------------------------- */
    void addConsumerStreamSets(const PortType portType, const unsigned consumer, const Bindings & array, const bool addRelationship) {
        const auto n = array.size();
        for (unsigned i = 0; i < n; ++i) {
            const Binding & item = array[i];
            const auto binding = G.add(RelationshipNode::IsBinding, &item);
            add_edge(binding, consumer, RelationshipType{portType, i}, G);
            const auto rel = item.getRelationship();
            assert (isa<RepeatingStreamSet>(rel) || isa<StreamSet>(rel) || isa<TruncatedStreamSet>(rel));
            auto relationship = G.addOrFind(RelationshipNode::IsStreamSet, rel, addRelationship || isa<RepeatingStreamSet>(rel));
            add_edge(relationship, binding, RelationshipType{portType, i}, G);
            if (LLVM_UNLIKELY(isa<RepeatingStreamSet>(rel))) {
                RepeatingStreamSets.emplace(rel, relationship);
            }
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief addConsumerRelationships
     ** ------------------------------------------------------------------------------------------------------------- */
    void addConsumerScalars(const PortType portType, const unsigned consumer, const Bindings & array, const bool addRelationship) {
        const auto n = array.size();
        for (unsigned i = 0; i < n; ++i) {
            Relationship * const rel = canonicalizeAnyCommandLineScalar(array[i].getRelationship());
            assert (isa<Scalar>(rel) || isa<ScalarConstant>(rel) || isa<CommandLineScalar>(rel));
            const auto relationship = G.addOrFind(RelationshipNode::IsScalar, rel, addRelationship);
            add_edge(relationship, consumer, RelationshipType{portType, i}, G);
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief addConsumerRelationships
     ** ------------------------------------------------------------------------------------------------------------- */
    void addConsumerCalls(const PortType portType, const CallBinding & call) {
        const auto & array = call.Args;
        const auto n = array.size();
        if (LLVM_UNLIKELY(n == 0)) {
            return;
        }
        const auto callFunc = G.addOrFind(RelationshipNode::IsCallee, &call);
        for (unsigned i = 0; i < n; ++i) {
            Relationship * const rel = canonicalizeAnyCommandLineScalar(array[i]);
            // (A constant has no producer, and may have no other consumer.)
            const auto relationship = G.addOrFind(RelationshipNode::IsScalar, rel, isa<ScalarConstant>(rel));
            add_edge(relationship, callFunc, RelationshipType{portType, i}, G);
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief getReferencePort
     ** ------------------------------------------------------------------------------------------------------------- */
    StreamSetPort getReferencePort(const Kernel * const kernel, const StringRef ref) {
        const Bindings & inputs = kernel->getInputStreamSetBindings();
        const auto n = inputs.size();
        for (unsigned i = 0; i != n; ++i) {
            if (ref.compare(inputs[i].getName()) == 0) {
                return StreamSetPort{PortType::Input, i};
            }
        }
        const Bindings & outputs = kernel->getOutputStreamSetBindings();
        const auto m = outputs.size();
        for (unsigned i = 0; i != m; ++i) {
            if (ref.compare(outputs[i].getName()) == 0) {
                return StreamSetPort{PortType::Output, i};
            }
        }
        SmallVector<char, 256> tmp;
        raw_svector_ostream msg(tmp);
        msg << "Invalid reference name: "
            << kernel->getName()
            << " does not contain a StreamSet called "
            << ref;
        report_fatal_error(StringRef(msg.str()));
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief getReferenceBinding
     ** ------------------------------------------------------------------------------------------------------------- */
    inline const Binding & getReferenceBinding(const Kernel * const kernel, const StreamSetPort port) {
        if (port.Type == PortType::Input) {
            return kernel->getInputStreamSetBinding(port.Number);
        } else if (port.Type == PortType::Output) {
            return kernel->getOutputStreamSetBinding(port.Number);
        }
        llvm_unreachable("unknown port type?");
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief addReferenceRelationships
     ** ------------------------------------------------------------------------------------------------------------- */
    void addReferenceRelationships(const PortType portType, const unsigned index, const Bindings & array) {
        const auto n = array.size();
        if (LLVM_UNLIKELY(n == 0)) {
            return;
        }
        for (unsigned i = 0; i != n; ++i) {
            const Binding & item = array[i];
            const ProcessingRate & rate = item.getRate();
            if (LLVM_UNLIKELY(rate.hasReference())) {
                const Kernel * const kernel = G[index].Kernel;
                const StreamSetPort refPort = getReferencePort(kernel, rate.getReference());
                if (LLVM_UNLIKELY(portType == PortType::Input && refPort.Type == PortType::Output)) {
                    SmallVector<char, 256> tmp;
                    raw_svector_ostream msg(tmp);
                    msg << "Reference of input stream "
                        << kernel->getName()
                        << "."
                        << item.getName()
                        << " cannot refer to an output stream";
                    report_fatal_error(StringRef(msg.str()));
                }
                const Binding & ref = getReferenceBinding(kernel, refPort);
                assert (ref.getRelationship()->isStreamSet());
                if (LLVM_UNLIKELY(rate.isRelative() && ref.getRate().isFixed())) {
                    SmallVector<char, 256> tmp;
                    raw_svector_ostream msg(tmp);
                    msg << "Reference of a Relative-rate stream "
                        << kernel->getName()
                        << "."
                        << item.getName()
                        << " cannot refer to a Fixed-rate stream";
                    report_fatal_error(StringRef(msg.str()));
                }
                // To preserve acyclicity, reference bindings always point to the binding that refers to it.
                // To simplify later I/O lookup, the edge stores the info of the reference port.
                auto I = G.find(RelationshipNode::IsBinding, &item);
                assert (in_degree(I, G) == 1);
                add_edge(G.find(RelationshipNode::IsBinding, &ref), I, RelationshipType{refPort, ReasonType::Reference}, G);
                assert (G[first_in_edge(I, G)].Reason != ReasonType::Reference);
                assert (in_degree(I, G) == 2);
            }
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief addTruncatedStreamSetContraints
     ** ------------------------------------------------------------------------------------------------------------- */
    void addTruncatedStreamSetContraints() {
        for (const auto & c : TruncatedStreamSets) {
            const auto src = G.find(RelationshipNode::IsStreamSet, c.SourceData);
            const auto dst = c.TruncatedStreamSetVertex;
            assert (in_degree(dst, G) > 0);
            add_edge(src, dst, RelationshipType{ReasonType::Reference}, G);
            assert (G[first_in_edge(dst, G)].Reason != ReasonType::Reference);

            assert (G[c.Binding].Type == RelationshipNode::IsBinding);
            const Binding & output = G[c.Binding].Binding;
            const auto producer = c.Producer;
            assert (G[producer].Type == RelationshipNode::IsKernel);

            // TODO: if we take this as an input with an equivalent rate, do not add it as a check?
            // Or make general check to prevent that for any port drawing from the same streamset?

            Binding * const trunc = new Binding("#trunc", c.SourceData, output.getRate());
            mInternalBindings.emplace_back(trunc);
            const auto truncBinding = G.add(RelationshipNode::IsBinding, trunc, RelationshipNodeFlag::ImplicitlyAdded);

            const unsigned portNum = in_degree(producer, G);
            add_edge(src, truncBinding, RelationshipType{PortType::Input, portNum, ReasonType::ImplicitTruncatedSource}, G);
            add_edge(truncBinding, producer, RelationshipType{PortType::Input, portNum, ReasonType::ImplicitTruncatedSource}, G);



        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief associateRepeatingStreamSets
     ** ------------------------------------------------------------------------------------------------------------- */
    void associateRepeatingStreamSets(const unsigned pipelineInput) {
        const auto m = RepeatingStreamSets.size();
        for (unsigned i = 0; i < m; ++i) {
            const auto r = RepeatingStreamSets.nth(i);
            const unsigned outDeg = mPipelineKernel->getNumOfStreamInputs() + i;
            Binding * const repeating = new Binding("#repeating" + std::to_string(outDeg), r->first, GreedyRate(0));
            mInternalBindings.emplace_back(repeating);
            const auto repeatingBinding = G.add(RelationshipNode::IsBinding, repeating, RelationshipNodeFlag::ImplicitlyAdded);
            add_edge(pipelineInput, repeatingBinding, RelationshipType{PortType::Output, outDeg, ReasonType::ImplicitRepeatingStreamSet}, G);
            add_edge(repeatingBinding, r->second, RelationshipType{PortType::Output, outDeg, ReasonType::ImplicitRepeatingStreamSet}, G);
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief getInputStreamSet
     *
     * The stream set at the given input port of a kernel, in the graph. (The binding still names the original
     * one after combineDuplicateKernels.)
     ** ------------------------------------------------------------------------------------------------------------- */
    unsigned getInputStreamSet(const unsigned kernel, const unsigned port) const {
        for (const auto e : make_iterator_range(in_edges(kernel, G))) {
            const auto binding = source(e, G);
            if (G[binding].Type == RelationshipNode::IsBinding && G[e].Number == port) {
                return getBoundStreamSet(binding);
            }
        }
        llvm_unreachable("kernel has no such input port");
    }

    unsigned getBoundStreamSet(const unsigned inputBinding) const {
        for (const auto e : make_iterator_range(in_edges(inputBinding, G))) {
            if (G[e].Reason != ReasonType::Reference) {
                return source(e, G);
            }
        }
        llvm_unreachable("input binding has no stream set");
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief getReplacedInputs
     *
     * The inputs that an output of a kernel replaces in place (its InOut attributes).
     ** ------------------------------------------------------------------------------------------------------------- */
    struct ReplacedInput {
        unsigned Kernel;
        unsigned Port;
    };

    std::vector<ReplacedInput> getReplacedInputs(const KernelVertexVec & kernelList) const {
        std::vector<ReplacedInput> replaced;
        if (LLVM_UNLIKELY(codegen::DebugOptionIsSet(codegen::DisableInOutAttributes))) {
            return replaced;
        }
        for (const auto v : kernelList) {
            if (G[v].Type != RelationshipNode::IsKernel) continue;
            const Kernel * const kernel = G[v].Kernel;
            const auto & inputs = kernel->getInputStreamSetBindings();
            for (const Binding & output : kernel->getOutputStreamSetBindings()) {
                for (const auto & attr : output.getAttributes()) {
                    if (LLVM_LIKELY(attr.getKind() != AttrId::InOut)) continue;
                    unsigned j = 0;
                    while (j < inputs.size() && attr.label().compare(inputs[j].getName()) != 0) ++j;
                    if (LLVM_UNLIKELY(j == inputs.size())) {
                        SmallVector<char, 256> tmp;
                        raw_svector_ostream msg(tmp);
                        msg << kernel->getName() << "." << output.getName()
                            << " is an InOut that does not refer to an input binding name.";
                        report_fatal_error(StringRef(msg.str()));
                    }
                    replaced.push_back(ReplacedInput{static_cast<unsigned>(v), j});
                }
            }
        }
        return replaced;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief mapInOutStreamSets
     *
     * Suppose we have a streamset S that is an input to kernels A and B and both A before B and B before A are valid
     * topological orderings of the program. If S is an inout of B, we want to ensure that we cannot produce a B before
     * A ordering or A would end up reading B's modified version of S instead of the original.
     *
     * This must be after combineDuplicateKernels, which gives S the readers of its duplicates.
     ** ------------------------------------------------------------------------------------------------------------- */
    void mapInOutStreamSets(const KernelVertexVec & kernelList) {

        flat_map<unsigned, unsigned> InOutRemap;
        for (const auto & r : getReplacedInputs(kernelList)) {
            // (If two kernels replace the same streamset, and both are used, buffer analysis reports it.)
            InOutRemap.emplace(getInputStreamSet(r.Kernel, r.Port), r.Kernel);
        }
        if (LLVM_LIKELY(InOutRemap.empty())) return;

        SmallVector<unsigned, 8> replacedBy;
        for (const auto v : kernelList) {
            if (G[v].Type != RelationshipNode::IsKernel) continue;
            replacedBy.clear();
            for (const auto e : make_iterator_range(in_edges(v, G))) {
                const auto binding = source(e, G);
                if (G[binding].Type != RelationshipNode::IsBinding) continue;
                const auto f = InOutRemap.find(getBoundStreamSet(binding));
                if (LLVM_UNLIKELY(f != InOutRemap.end() && f->second != v)) {
                    replacedBy.push_back(f->second);
                }
            }
            for (const auto r : replacedBy) {
                add_edge(v, r, RelationshipType{ReasonType::OrderingConstraint}, G);
            }
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief addPopCountKernels
     ** ------------------------------------------------------------------------------------------------------------- */
    void addPopCountKernels(KernelBuilder & b, Kernels & kernels, KernelVertexVec & vertex) {

        struct Edge {
            CountingType    Type;
            StreamSetPort   Port;
            size_t          StrideLength;

            Edge() : Type(Unknown), Port(), StrideLength() { }
            Edge(const CountingType type, const StreamSetPort port, size_t stepFactor) : Type(type), Port(port), StrideLength(stepFactor) { }
        };

        using Graph = adjacency_list<vecS, vecS, directedS, Relationship *, Edge>;
        using Vertex = Graph::vertex_descriptor;
        using Map = flat_map<Relationship *, Vertex>;

        const auto numOfKernels = kernels.size();

        Graph H(numOfKernels);
        Map M;

        for (unsigned i = 0; i < numOfKernels; ++i) {

            const Kernel * const kernel = kernels[i].Object;

            auto addPopCountDependency = [&](const ProgramGraph::vertex_descriptor bindingVertex,
                                             const RelationshipType & port) {
                assert (port.Reason != ReasonType::OrderingConstraint);
                const RelationshipNode & rn = G[bindingVertex];
                assert (rn.Type == RelationshipNode::IsBinding);
                const Binding & binding = rn.Binding;
                const ProcessingRate & rate = binding.getRate();
                if (LLVM_UNLIKELY(rate.isPopCount() || rate.isNegatedPopCount())) {
                    // determine which port this I/O port refers to
                    for (const auto e : make_iterator_range(in_edges(bindingVertex, G))) {
                        const RelationshipType & rt = G[e];
                        if (rt.Reason == ReasonType::Reference) {
                            const auto refStreamVertex = source(e, G);
                            const RelationshipNode & rn = G[refStreamVertex];
                            assert (rn.Type == RelationshipNode::IsBinding);
                            const Binding & refBinding = rn.Binding;
                            const ProcessingRate & refRate = refBinding.getRate();
                            Relationship * const refStream = refBinding.getRelationship();
                            const auto f = M.find(refStream);
                            Vertex refVertex = 0;
                            if (LLVM_UNLIKELY(f != M.end())) {
                                refVertex = f->second;
                            } else {
                                if (LLVM_UNLIKELY(refBinding.isDeferred() || !refRate.isFixed())) {
                                    SmallVector<char, 0> tmp;
                                    raw_svector_ostream msg(tmp);
                                    msg << kernel->getName();
                                    msg << ": pop count reference ";
                                    msg << refBinding.getName();
                                    msg << " must refer to a non-deferred Fixed rate stream";
                                    report_fatal_error(StringRef(msg.str()));
                                }
                                refVertex = add_vertex(refStream, H);
                                M.emplace(refStream, refVertex);
                            }
                            const Rational strideLength = refRate.getRate() * kernel->getStride();
                            if (LLVM_UNLIKELY(strideLength.denominator() != 1)) {
                                SmallVector<char, 0> tmp;
                                raw_svector_ostream msg(tmp);
                                msg << kernel->getName();
                                msg << ": pop count reference ";
                                msg << refBinding.getName();
                                msg << " cannot have a rational rate";
                                report_fatal_error(StringRef(msg.str()));
                            }
                            const auto type = rate.isPopCount() ? CountingType::Positive : CountingType::Negative;
                            add_edge(refVertex, i, Edge{type, port, strideLength.numerator()}, H);
                            return;
                        }
                    }
                    llvm_unreachable("could not find reference for popcount rate?");
                }
            };

            const auto j = G.find(RelationshipNode::IsKernel, kernel);

            for (const auto e : make_iterator_range(in_edges(j, G))) {
                addPopCountDependency(source(e, G), G[e]);
            }
            for (const auto e : make_iterator_range(out_edges(j, G))) {
                addPopCountDependency(target(e, G), G[e]);
            }
        }

        const auto n = num_vertices(H);
        if (LLVM_LIKELY(n == numOfKernels)) {
            return;
        }

        IntegerType * const sizeTy = b.getSizeTy();

        assert (n > numOfKernels);

        kernels.reserve(n - numOfKernels);

        for (auto i = numOfKernels; i < n; ++i) {

            size_t strideLength = 0;
            #ifdef FORCE_POP_COUNTS_TO_BE_BITBLOCK_STEPS
            strideLength = b.getBitBlockWidth();
            #endif
            CountingType type = CountingType::Unknown;
            for (const auto e : make_iterator_range(out_edges(i, H))) {
                const Edge & ed = H[e];
                type |= ed.Type;
                if (strideLength == 0) {
                    strideLength = ed.StrideLength;
                } else {
                    strideLength = boost::gcd(strideLength, ed.StrideLength);
                }
            }
            assert (strideLength != 1);
            assert (type != CountingType::Unknown);

            StreamSet * positive = nullptr;
            if (LLVM_LIKELY(type & CountingType::Positive)) {
                positive = new StreamSet(b.getContext(), 1, sizeTy->getBitWidth());
            }

            StreamSet * negative = nullptr;
            if (LLVM_UNLIKELY(type & CountingType::Negative)) {
                negative = new StreamSet(b.getContext(), 1, sizeTy->getBitWidth());
            }
            assert (H[i]->isStreamSet());
            StreamSet * const input = static_cast<StreamSet *>(H[i]); assert (input);
            PopCountKernel * popCountKernel = nullptr;
            // reinterpret_cast<LLVMTypeSystemInterface &>(b)
            switch (type) {
                case CountingType::Positive:
                    popCountKernel = new PopCountKernel(b, PopCountKernel::POSITIVE, strideLength, input, positive);
                    break;
                case CountingType::Negative:
                    popCountKernel = new PopCountKernel(b, PopCountKernel::NEGATIVE, strideLength, input, negative);
                    break;
                case CountingType::Both:
                    popCountKernel = new PopCountKernel(b, PopCountKernel::BOTH, strideLength, input, positive, negative);
                    break;
                default: llvm_unreachable("unknown counting type?");
            }
            // Add the popcount kernel to the pipeline
            kernels.emplace_back(popCountKernel, 0U);
            mInternalKernels.emplace_back(popCountKernel);

            const auto k = G.add(RelationshipNode::IsKernel, popCountKernel, RelationshipNodeFlag::ImplicitlyAdded);
            vertex.push_back(k);
            addConsumerStreamSets(PortType::Input, k, popCountKernel->getInputStreamSetBindings(), false);
            addProducerStreamSets(PortType::Output, k, popCountKernel->getOutputStreamSetBindings());
            #ifndef NDEBUG
            unsigned _FlagCheck = 0;
            #endif

            // subsitute the popcount relationships
            for (const auto e : make_iterator_range(out_edges(i, H))) {
                const Edge & ed = H[e];
                const Kernel * const kernel = kernels[target(e, H)].Object;
                const auto consumer = G.find(RelationshipNode::IsKernel, kernel);
                assert (ed.Type == CountingType::Positive || ed.Type == CountingType::Negative);
                #ifndef NDEBUG
                _FlagCheck |= ed.Type;
                #endif
                StreamSet * const stream = ed.Type == CountingType::Positive ? positive : negative; assert (stream);
                const auto streamVertex = G.find(RelationshipNode::IsStreamSet, stream);

                // append the popcount rate stream to the kernel
                Rational stepRate{ed.StrideLength, strideLength * kernel->getStride()};
                Binding * const popCount = new Binding("#popcount" + std::to_string(ed.Port.Number), stream, FixedRate(stepRate));
                mInternalBindings.emplace_back(popCount);
                const auto popCountBinding = G.add(RelationshipNode::IsBinding, popCount, RelationshipNodeFlag::ImplicitlyAdded);

                const unsigned portNum = in_degree(consumer, G);
                add_edge(streamVertex, popCountBinding, RelationshipType{PortType::Input, portNum, ReasonType::ImplicitPopCount}, G);
                add_edge(popCountBinding, consumer, RelationshipType{PortType::Input, portNum, ReasonType::ImplicitPopCount}, G);

                auto rebind_reference = [&](const unsigned binding) {

                    RelationshipNode & rn = G[binding];
                    assert (rn.Type == RelationshipNode::IsBinding);

                    graph_traits<ProgramGraph>::in_edge_iterator ei, ei_end;
                    std::tie(ei, ei_end) = in_edges(binding, G);
                    assert (std::distance(ei, ei_end) == 2);

                    for (;;) {
                        const RelationshipType & type = G[*ei];
                        if (type.Reason == ReasonType::Reference) {
                            remove_edge(*ei, G);
                            break;
                        }
                        ++ei;
                        assert (ei != ei_end);
                    }

                    // create a new binding with the partial sum rate.
                    const Binding & orig = rn.Binding;
                    assert (orig.getRate().isPopCount() || orig.getRate().isNegatedPopCount());
                    Binding * const replacement = new Binding(orig, PartialSum(popCount->getName()));
                    mInternalBindings.emplace_back(replacement);
                    rn.Binding = replacement;

                    assert (in_degree(binding, G) > 0);
                    add_edge(popCountBinding, binding, RelationshipType{PortType::Input, portNum, ReasonType::Reference}, G);
                    assert (G[first_in_edge(binding, G)].Reason != ReasonType::Reference);
                };

                bool notFound = true;
                if (ed.Port.Type == PortType::Input) {
                    for (const auto e : make_iterator_range(in_edges(consumer, G))) {
                        const RelationshipType & type = G[e];
                        if (type.Number == ed.Port.Number) {
                            assert (type.Type == PortType::Input);
                            rebind_reference(source(e, G));
                            notFound = false;
                            break;
                        }
                    }
                } else { // if (ed.Port.Type == PortType::Output) {
                    for (const auto e : make_iterator_range(out_edges(consumer, G))) {
                        const RelationshipType & type = G[e];
                        if (type.Number == ed.Port.Number) {
                            assert (type.Type == PortType::Output);
                            rebind_reference(target(e, G));
                            notFound = false;
                            break;
                        }
                    }
                }
                if (LLVM_UNLIKELY(notFound)) {
                    report_fatal_error("Internal error: failed to locate PopCount binding.");
                }
            }
            assert ((_FlagCheck & CountingType::Positive) != 0 || positive == nullptr);
            assert ((_FlagCheck & CountingType::Negative) != 0 || negative == nullptr);
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief KernelId
     *
     * Two kernels with the same id compute the same outputs.
     ** ------------------------------------------------------------------------------------------------------------- */
    using StreamSetVector = std::vector<std::pair<unsigned, StreamSetPort>>;
    using ScalarVector = std::vector<unsigned>;

    struct KernelId {
        std::string Id;
        StreamSetVector Streams;
        ScalarVector Scalars;

        KernelId(const std::string & id, const StreamSetVector & streams, const ScalarVector & scalars)
        : Id(id), Streams(streams), Scalars(scalars) {

        }
        bool operator<(const KernelId & other) const {
            const auto diff = Id.compare(other.Id);
            if (LLVM_LIKELY(diff != 0)) {
                return diff < 0;
            } else {
                if (Scalars != other.Scalars) {
                    return Scalars < other.Scalars;
                }
                return Streams < other.Streams;
            }
        }
    };

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief CombinedNodes
     *
     * Nodes of the graph that are, or would be, combined: each duplicate with the node that stands for it.
     ** ------------------------------------------------------------------------------------------------------------- */
    struct CombinedNodes {
        unsigned operator[](const unsigned v) const {
            const auto f = Original.find(v);
            return f == Original.end() ? v : f->second;
        }
        bool combine(const unsigned duplicate, const unsigned original) {
            const auto a = (*this)[duplicate];
            const auto b = (*this)[original];
            if (a == b) return false;
            for (auto & o : Original) {
                if (o.second == a) o.second = b;
            }
            Original.emplace(a, b);
            return true;
        }
        bool standsForOthers(const unsigned v) const {
            return llvm::any_of(Original, [v](const auto & o) { return o.second == v; });
        }
        flat_map<unsigned, unsigned> Original;
    };

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief mayBeCombined
     ** ------------------------------------------------------------------------------------------------------------- */
    bool mayBeCombined(const unsigned v) const {
        const RelationshipNode & rn = G[v];
        assert (rn.Type == RelationshipNode::IsKernel);
        // We cannot reason about a family of kernels nor safely combine two
        // side-effecting kernels.
        return (rn.Flags & RelationshipNodeFlag::IndirectFamily) == 0
            && !rn.Kernel->hasAttribute(AttrId::SideEffecting)
            && (rn.Kernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject) == 0;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief getKernelId
     ** ------------------------------------------------------------------------------------------------------------- */
    KernelId getKernelId(const unsigned v, const CombinedNodes & combined) const {
        const auto n = in_degree(v, G);
        StreamSetVector inputs(n);
        ScalarVector scalars(n);
        unsigned numOfStreams = 0;
        for (const auto e : make_iterator_range(in_edges(v, G))) {
            const RelationshipType & port = G[e];
            const auto input = source(e, G);
            const RelationshipNode & node = G[input];
            if (node.Type == RelationshipNode::IsBinding) {
                unsigned relationship = 0;
                StreamSetPort ref{};
                for (const auto f : make_iterator_range(in_edges(input, G))) {
                    const RelationshipType & rt = G[f];
                    if (rt.Reason == ReasonType::Reference) {
                        ref = rt;
                        assert (G[source(f, G)].Type == RelationshipNode::IsBinding);
                    } else {
                        relationship = source(f, G);
                        assert (G[relationship].Type == RelationshipNode::IsStreamSet);
                    }
                }
                inputs[port.Number] = std::make_pair(combined[relationship], ref);
                ++numOfStreams;
            } else if (node.Type == RelationshipNode::IsScalar) {
                scalars[port.Number] = combined[input];
            }
        }
        inputs.resize(numOfStreams);
        scalars.resize(n - numOfStreams);
        return KernelId(G[v].Kernel->getName(), inputs, scalars);
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief canCombineInPlace
     *
     * Whether a kernel can be combined with an identical one although a kernel replaces an output of either in
     * place. Every reader of the combined streamset must run before the kernel that replaces it. That cannot be if
     *
     *  - two kernels would replace it, unless they then are identical too (and will be combined);
     *  - the kernel that replaces it would also read it through another port;
     *  - it would be an output of the pipeline, or be read in a later phase than it is replaced in;
     *  - a reader depends on what replaces it, be it directly or by the order that other InOut attributes need.
     *
     * Both are then computed. Before combining, the order is one that the program permits. Combining kernels whose
     * outputs are not replaced cannot change this: they have the same inputs, so must precede the same kernels.
     ** ------------------------------------------------------------------------------------------------------------- */
    bool canCombineInPlace(const unsigned duplicate, const unsigned original, const std::vector<ReplacedInput> & replaced,
                           const unsigned p_out, const flat_map<size_t, size_t> & phaseId) const {

        if (LLVM_LIKELY(replaced.empty())) return true;

        CombinedNodes combined;
        flat_map<unsigned, unsigned> replacedBy; // streamset -> kernel

        auto combineOutputs = [&](const unsigned i, const unsigned j) {
            combined.combine(i, j);
            for (const auto e : make_iterator_range(out_edges(i, G))) {
                for (const auto f : make_iterator_range(out_edges(j, G))) {
                    const auto a = target(e, G);
                    const auto b = target(f, G);
                    if (G[e].Number == G[f].Number && G[a].Type == G[b].Type) {
                        if (G[a].Type == RelationshipNode::IsBinding) {
                            combined.combine(child(a, G), child(b, G));
                        } else if (G[a].Type == RelationshipNode::IsScalar) {
                            combined.combine(a, b);
                        }
                    }
                }
            }
        };

        combineOutputs(duplicate, original);

        // Find the kernels that replace each streamset, and combine those that become identical.
        for (bool unmodified = false; !unmodified; ) {
            unmodified = true;
            replacedBy.clear();
            for (const auto & r : replaced) {
                if (G[r.Kernel].Type != RelationshipNode::IsKernel) continue;
                const auto streamSet = combined[getInputStreamSet(r.Kernel, r.Port)];
                const auto f = replacedBy.emplace(streamSet, r.Kernel);
                const auto other = f.first->second;
                if (f.second || combined[other] == combined[r.Kernel]) continue;
                if (!combined.standsForOthers(streamSet)) continue; // not due to this
                if (!mayBeCombined(r.Kernel) || !mayBeCombined(other)) return false;
                const auto A = getKernelId(r.Kernel, combined);
                const auto B = getKernelId(other, combined);
                if (A < B || B < A) return false;
                combineOutputs(r.Kernel, other);
                unmodified = false;
                break;
            }
        }

        auto phaseOf = [&](const unsigned kernel) -> size_t {
            const auto f = phaseId.find(kernel);
            return f == phaseId.end() ? 0 : f->second;
        };

        // The nodes that each (combined) node stands for.
        flat_map<unsigned, SmallVector<unsigned, 2>> members;
        for (const auto & o : combined.Original) {
            members[o.second].push_back(o.first);
        }

        auto forEachMember = [&](const unsigned v, const std::function<void(unsigned)> & f) {
            f(v);
            const auto m = members.find(v);
            if (m != members.end()) {
                for (const auto u : m->second) f(u);
            }
        };

        for (const auto & r : replacedBy) {
            const auto streamSet = r.first;
            if (LLVM_LIKELY(!combined.standsForOthers(streamSet))) continue;
            const auto replacer = combined[r.second];

            bool valid = true;
            forEachMember(streamSet, [&](const unsigned s) {
                for (const auto e : make_iterator_range(out_edges(s, G))) {
                    const auto binding = target(e, G);
                    // (An input of a kernel already removed as a duplicate has no reader.)
                    if (out_degree(binding, G) == 0) continue;
                    const auto reader = child(binding, G);
                    valid &= reader != p_out && phaseOf(reader) <= phaseOf(r.second);
                }
            });
            forEachMember(replacer, [&](const unsigned k) {
                unsigned ports = 0;
                for (const auto e : make_iterator_range(in_edges(k, G))) {
                    const auto binding = source(e, G);
                    ports += G[binding].Type == RelationshipNode::IsBinding && combined[getBoundStreamSet(binding)] == streamSet;
                }
                valid &= ports == 1;
            });
            if (!valid) return false;

            // Does anything need to run both after and before the replacement?
            flat_set<unsigned> visited;
            std::vector<unsigned> pending{replacer};
            auto visit = [&](const unsigned v) {
                const auto c = combined[v];
                if (c == replacer) {
                    valid = false;
                } else if (visited.insert(c).second) {
                    pending.push_back(c);
                }
            };
            while (valid && !pending.empty()) {
                const auto v = pending.back();
                pending.pop_back();
                forEachMember(v, [&](const unsigned u) {
                    for (const auto e : make_iterator_range(out_edges(u, G))) {
                        visit(target(e, G));
                    }
                    if (G[u].Type == RelationshipNode::IsKernel) {
                        for (const auto e : make_iterator_range(in_edges(u, G))) {
                            const auto binding = source(e, G);
                            if (G[binding].Type != RelationshipNode::IsBinding) continue;
                            const auto f = replacedBy.find(combined[getBoundStreamSet(binding)]);
                            if (f != replacedBy.end() && combined[f->second] != v) {
                                visit(f->second);
                            }
                        }
                    }
                });
            }
            if (!valid) return false;
        }
        return true;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief combineDuplicateKernels
     ** ------------------------------------------------------------------------------------------------------------- */
    void combineDuplicateKernels(const KernelVertexVec & kernelList, const unsigned p_out, const flat_map<size_t, size_t> & phaseId) {

        std::map<KernelId, unsigned> Ids;

        ScalarVector scalars;
        ScalarVector outputs;

        const auto replaced = getReplacedInputs(kernelList);

        for (;;) {
            bool unmodified = true;
            Ids.clear();

            for (const auto i : kernelList) {

                RelationshipNode & bn = G[i];
                if (bn.Type == RelationshipNode::IsKernel) {
                    const Kernel * const kernel = bn.Kernel;
                    if (!mayBeCombined(i)) {
                        continue;
                    }

                    const auto f = Ids.emplace(getKernelId(i, CombinedNodes{}), i);
                    if (LLVM_UNLIKELY(!f.second)) {
                        // We already have an identical kernel; replace kernel i with kernel j
                        bool error = false;
                        const auto j = f.first->second;
                        if (LLVM_UNLIKELY(!canCombineInPlace(i, j, replaced, p_out, phaseId))) {
                            continue;
                        }
                        const auto m = out_degree(j, G);
                        if (LLVM_UNLIKELY(out_degree(i, G) != m)) {
                            error = true;
                        } else {
                            // Collect all of the output information from kernel j.
                            outputs.resize(m);
                            scalars.resize(m);
                            unsigned numOfStreams = 0;
                            for (const auto e : make_iterator_range(out_edges(j, G))) {

                                const RelationshipType & port = G[e];
                                const auto output = target(e, G);
                                const RelationshipNode & node = G[output];
                                if (node.Type == RelationshipNode::IsBinding) {
                                    const auto relationship = child(output, G);
                                    assert (G[relationship].Type == RelationshipNode::IsStreamSet);
                                    assert (isa<StreamSet>(G[relationship].Relationship));
                                    outputs[port.Number] = relationship;
                                    ++numOfStreams;
                                } else if (node.Type == RelationshipNode::IsScalar) {
                                    assert (isa<Scalar>(G[output].Relationship));
                                    scalars[port.Number] = output;
                                }
                            }
                            outputs.resize(numOfStreams);
                            scalars.resize(m - numOfStreams);

                            // Replace the consumers of kernel i's outputs with j's.
                            for (const auto e : make_iterator_range(out_edges(i, G))) {
                                const StreamSetPort & port = G[e];
                                const auto output = target(e, G);
                                const RelationshipNode & node = G[output];
                                unsigned original = 0;
                                if (node.Type == RelationshipNode::IsBinding) {
                                    const auto relationship = child(output, G);
                                    assert (G[relationship].Type == RelationshipNode::IsStreamSet);
                                    assert (isa<StreamSet>(G[relationship].Relationship));
                                    original = relationship;
                                } else if (node.Type == RelationshipNode::IsScalar) {
                                    original = output;
                                }

                                unsigned replacement = 0;
                                if (node.Type == RelationshipNode::IsBinding) {
                                    assert (port.Number < outputs.size());
                                    replacement = outputs[port.Number];
                                } else {
                                    assert (port.Number < scalars.size());
                                    replacement = scalars[port.Number];
                                }
                                assert (G[replacement].Type == G[original].Type);

                                Relationship * const a = G[original].Relationship;
                                Relationship * const b = G[replacement].Relationship;
                                if (LLVM_UNLIKELY(a->getType() != b->getType())) {
                                    error = true;
                                    break;
                                }

                                // (Only stream sets are remapped for the buffers; a
                                // scalar output is replaced by its edges below.)
                                if (node.Type == RelationshipNode::IsBinding) {
                                    RemappedStreamSets.emplace(cast<StreamSet>(a), cast<StreamSet>(b));
                                }

                                struct EdgeReplacement {
                                    ProgramGraph::vertex_descriptor Source;
                                    ProgramGraph::vertex_descriptor Target;
                                    ProgramGraph::edge_property_type EdgeType;

                                    EdgeReplacement(ProgramGraph::vertex_descriptor s, ProgramGraph::vertex_descriptor t, ProgramGraph::edge_property_type et)
                                    : Source(s), Target(t), EdgeType(et) {

                                    }
                                };

                                SmallVector<EdgeReplacement, 16> toCopy;

                                for (const auto e : make_iterator_range(out_edges(original, G))) {
                                    const auto t = target(e, G);
                                    if (node.Type == RelationshipNode::IsScalar) {
                                        // A scalar is read by its consumers directly.
                                        toCopy.emplace_back(replacement, t, G[e]);
                                        continue;
                                    }
                                    assert (G[t].Type == RelationshipNode::IsBinding);
                                    assert (G[e].Reason != ReasonType::Reference);
                                    assert (in_degree(t, G) == 1 || in_degree(t, G) == 2);
                                    toCopy.emplace_back(replacement, t, G[e]);
                                    // we need to ensure a canonical ordering. since boost won't let me insert
                                    // edges at a specific position using their exposed API, we remove the ref
                                    // edge and reinsert it in the correct position.
                                    if (LLVM_UNLIKELY(in_degree(t, G) == 2)) {
                                        auto ei = *(++in_edges(t, G).first);
                                        assert (G[ei].Reason == ReasonType::Reference);
                                        const auto s = source(ei, G);
                                        assert (G[s].Type == RelationshipNode::IsBinding);
                                        toCopy.emplace_back(s, t, G[ei]);
                                        remove_edge(s, t, G);
                                    }
                                }

                                clear_vertex(original, G);
                                RelationshipNode & rn = G[original];
                                rn.Type = RelationshipNode::IsNil;
                                rn.Relationship = nullptr;

                                for (auto & E : toCopy) {
                                    add_edge(E.Source, E.Target, E.EdgeType, G);
                                }

                            }
                            clear_vertex(i, G);
                            RelationshipNode & rn = G[i];
                            rn.Type = RelationshipNode::IsNil;
                            rn.Kernel = nullptr;
                            unmodified = false;
                        }

                        if (LLVM_UNLIKELY(error)) {
                            report_fatal_error(StringRef(kernel->getName()) + " is ambiguous: multiple I/O layouts have the same signature");
                        }
                    }
                }
            }
            if (unmodified) {
                break;
            }
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief removeUnusedKernels
     ** ------------------------------------------------------------------------------------------------------------- */
    void removeUnusedKernels(const unsigned p_in, const unsigned p_out) {

        flat_set<unsigned> visited;
        std::queue<unsigned> pending;
        pending.push(p_out);
        assert (p_in < p_out);
        visited.insert_unique(p_in);
        visited.insert_unique(p_out);

        // identify all nodes that must be in the final pipeline
        for (const Binding & output : mPipelineKernel->getOutputScalarBindings()) {
            const auto p = G.find(RelationshipNode::IsScalar, output.getRelationship());
            pending.push(p);
            visited.insert_unique(p);
        }
        for (const CallBinding & C : mPipelineKernel->getCallBindings()) {
            const auto c = G.find(RelationshipNode::IsCallee, &C);
            pending.push(c);
            visited.insert_unique(c);
        }
        for (const auto & K : mKernels) {
            const Kernel * kernel = K.Object;
            // TODO: replace kernelflags with attribute?
            if (LLVM_UNLIKELY(kernel->hasAttribute(AttrId::SideEffecting) || kernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject)) {
                const auto k = G.find(RelationshipNode::IsKernel, kernel);
                if (visited.insert(k).second) {
                     pending.push(k);
                }
            }
        }

        // determine the inputs for each of the required nodes
        for (;;) {
            const auto v = pending.front(); pending.pop();
            for (const auto e : make_iterator_range(in_edges(v, G))) {
                const auto input = source(e, G);
                if (visited.insert(input).second) {
                    pending.push(input);
                }
            }
            if (pending.empty()) {
                break;
            }
        }

        // To cut any non-required kernel from G, we cannot simply
        // remove every unvisited node as we still need to keep the
        // unused outputs of a kernel in G. Instead we make two
        // passes: (1) marks the outputs of all used kernels as
        // live. (2) deletes every dead node.

        for (const auto v : make_iterator_range(vertices(G))) {
            const RelationshipNode & rn = G[v];
            if (rn.Type == RelationshipNode::IsKernel) {
                if (LLVM_LIKELY(visited.count(v) != 0)) {
                    for (const auto e : make_iterator_range(out_edges(v, G))) {
                        const auto b = target(e, G);
                        const RelationshipNode & rb = G[b];
                        assert (rb.Type == RelationshipNode::IsBinding || rb.Type == RelationshipNode::IsScalar || G[e].Reason == ReasonType::OrderingConstraint);
                        visited.insert(b); // output binding/scalar
                        if (LLVM_LIKELY(rb.Type == RelationshipNode::IsBinding)) {
                            assert (G[e].Reason != ReasonType::OrderingConstraint);
                            if (LLVM_LIKELY(out_degree(b, G) > 0)) {
                                const auto f = first_out_edge(b, G);
                                assert (G[f].Reason != ReasonType::OrderingConstraint);
                                assert (G[f].Reason != ReasonType::Reference);
                                visited.insert(target(f, G)); // output stream
                            }
                        }
                    }
                }
            }
        }

        const auto m = num_vertices(G);

        for (size_t v = 0; v < m; ++v) {
            if (LLVM_UNLIKELY(visited.count(v) == 0)) {
                RelationshipNode & rn = G[v];
                clear_vertex(v, G);
                rn.Type = RelationshipNode::IsNil;
                rn.Kernel = nullptr;
            }
        }

    }

    RelationshipGraphBuilder(ProgramGraph & G, PipelineAnalysis & P)
    : G(G)
    , mPipelineKernel(P.mPipelineKernel)
    , mKernels(P.mKernels)
    , mInternalKernels(P.mInternalKernels)
    , mInternalBindings(P.mInternalBindings)
    , mInternalBuffers(P.mInternalBuffers)
    , RemappedStreamSets(P.RemappedStreamSets) {
        std::fill_n(CommandLineScalars.begin(), CommandLineScalars.size(), nullptr);
    }

    ProgramGraph & G;
    PipelineKernel * const mPipelineKernel;
    Kernels & mKernels;
    OwningVector<Kernel> &          mInternalKernels;
    OwningVector<Binding> &         mInternalBindings;
    OwningVector<StreamSetBuffer> & mInternalBuffers;
    RedundantStreamSetMap &         RemappedStreamSets;
    CommandLineScalarVec            CommandLineScalars;
    TruncatedStreamSetVec           TruncatedStreamSets;
    StreamSetVertexMap              RepeatingStreamSets;

};
    const auto n = mKernels.size();

    RelationshipGraphBuilder B(Relationships, *this);

    // Copy the list of kernels and add in any internal kernels
    assert (num_vertices(Relationships) == 0);
    const auto p_in = add_vertex(RelationshipNode(RelationshipNode::IsKernel, mPipelineKernel), Relationships);
    assert (p_in == PipelineInput);

    KernelVertexVec vertex(n);

    if (LLVM_UNLIKELY(mPipelineKernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject)) {
        RequiresIllustratorObject = true;
    }

    size_t boundaryIndex = 0;
    size_t nextBoundaryPosition;

    const auto & boundaries = mPipelineKernel->mPhaseBoundaries;

    if (boundaries.empty()) {
        nextBoundaryPosition = -1U;
    } else {
        const auto & boundary = boundaries[boundaryIndex];
        nextBoundaryPosition = boundary.second;
        assert (nextBoundaryPosition < n);
    }

    KernelPhaseId.reserve(n);

    KernelPhaseId.emplace_hint(KernelPhaseId.end(), p_in, boundaryIndex);

    for (unsigned i = 0; i < n; ++i) {
        const auto & P = mKernels[i];
        const Kernel * K = P.Object;
        if (LLVM_UNLIKELY(K == mPipelineKernel)) {
            std::string tmp;
            raw_string_ostream msg(tmp);
            msg << mPipelineKernel->getName()
                << " contains itself in its pipeline";
            report_fatal_error(StringRef(msg.str()));
        }

        const auto flags = P.isFamilyCall() ? RelationshipNodeFlag::IndirectFamily : 0U;

        assert (boundaryIndex <= boundaries.size());

        if (LLVM_UNLIKELY(nextBoundaryPosition == i)) {
            ++boundaryIndex;
            if (boundaryIndex == boundaries.size()) {
                nextBoundaryPosition = -1U;
            } else {
                const auto & boundary = boundaries[boundaryIndex];
                nextBoundaryPosition = boundary.second;
                assert (nextBoundaryPosition < n);
            }
        }

        if (LLVM_UNLIKELY(K->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject)) {
            RequiresIllustratorObject = true;
        }

        const auto v = Relationships.add(RelationshipNode::IsKernel, K, flags);
        KernelPhaseId.emplace_hint(KernelPhaseId.end(), v, boundaryIndex);
        vertex[i] = v;
    }

    assert (boundaryIndex == boundaries.size());

    const auto p_out = add_vertex(RelationshipNode(RelationshipNode::IsKernel, mPipelineKernel), Relationships);
    PipelineOutput = p_out;

    KernelPhaseId.emplace_hint(KernelPhaseId.end(), p_out, boundaryIndex);

    // From the pipeline's perspective, a pipeline input node "produces" the inputs of the pipeline and a
    // pipeline output node "consumes" its outputs. Internally this means the inputs and outputs of the
    // pipeline are inverted from its external view but this change simplifies the analysis considerably
    // by permitting the compiler's internal graphs to acyclic.

    B.addProducerStreamSets(PortType::Output, p_in, mPipelineKernel->getInputStreamSetBindings());
    B.addConsumerStreamSets(PortType::Input, p_out, mPipelineKernel->getOutputStreamSetBindings(), true);

    for (unsigned i = 0; i < n; ++i) {
        const Kernel * const K = mKernels[i].Object;
        B.addProducerStreamSets(PortType::Output, vertex[i], K->getOutputStreamSetBindings());
    }
    for (unsigned i = 0; i < n; ++i) {
        const Kernel * const K = mKernels[i].Object;
        B.addConsumerStreamSets(PortType::Input, vertex[i], K->getInputStreamSetBindings(), false);
    }
    for (unsigned i = 0; i < n; ++i) {
        const Kernel * const K = mKernels[i].Object;
        B.addReferenceRelationships(PortType::Input, vertex[i], K->getInputStreamSetBindings());
    }
    for (unsigned i = 0; i < n; ++i) {
        const Kernel * const K = mKernels[i].Object;
        B.addReferenceRelationships(PortType::Output, vertex[i], K->getOutputStreamSetBindings());
    }
    B.addTruncatedStreamSetContraints();
    B.addPopCountKernels(b, mKernels, vertex);

    // A PopCount kernel added for a PopcountOf rate belongs to the (earliest) phase of
    // its consumers.  Without a phase, it could share a partition of an earlier phase
    // with the producer of its input, and the consumers would then read its partial
    // sums across the phase boundary (e.g., a phase boundary between a work mask and
    // the FilterByMask that uses it gave empty output).
    if (LLVM_UNLIKELY(!boundaries.empty())) {
        for (auto i = n; i < mKernels.size(); ++i) {
            const auto k = vertex[i];
            size_t phase = boundaries.size() + 1;
            for (const auto e : make_iterator_range(out_edges(k, Relationships))) {
                const auto output = target(e, Relationships);
                if (Relationships[output].Type != RelationshipNode::IsBinding) continue;
                for (const auto f : make_iterator_range(out_edges(output, Relationships))) {
                    const auto streamSet = target(f, Relationships);
                    for (const auto g : make_iterator_range(out_edges(streamSet, Relationships))) {
                        const auto input = target(g, Relationships);
                        for (const auto h : make_iterator_range(out_edges(input, Relationships))) {
                            const auto p = KernelPhaseId.find(target(h, Relationships));
                            if (p != KernelPhaseId.end()) {
                                phase = std::min<size_t>(phase, p->second);
                            }
                        }
                    }
                }
            }
            if (phase <= boundaries.size()) {
                KernelPhaseId.emplace(k, phase);
            }
        }
    }

    B.addProducerScalars(PortType::Output, p_in, mPipelineKernel->getInputScalarBindings());
    B.addConsumerScalars(PortType::Input, p_out, mPipelineKernel->getOutputScalarBindings(), true);
    for (unsigned i = 0; i < n; ++i) {
        const Kernel * const K = mKernels[i].Object;
        B.addProducerScalars(PortType::Output, vertex[i], K->getOutputScalarBindings());
    }

    for (unsigned i = 0; i < n; ++i) {
        const Kernel * const K = mKernels[i].Object;
        B.addConsumerScalars(PortType::Input, vertex[i], K->getInputScalarBindings(), true);
    }

    for (const CallBinding & C : mPipelineKernel->getCallBindings()) {
        B.addConsumerCalls(PortType::Input, C);
    }

    B.associateRepeatingStreamSets(p_in);

    #ifndef NDEBUG
    for (auto v : make_iterator_range(vertices(B.G))) {
        const auto & vi = B.G[v];
        if (vi.Type == RelationshipNode::IsBinding) {
            assert (in_degree(v, B.G) == 1 || in_degree(v, B.G) == 2);
            const auto f = first_in_edge(v, B.G);
            assert (B.G[f].Reason != ReasonType::Reference);
        }
    }
    #endif

    // Pipeline optimizations
    B.combineDuplicateKernels(vertex, p_out, KernelPhaseId);
    B.mapInOutStreamSets(vertex);
    B.removeUnusedKernels(p_in, p_out);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief transcribeRelationshipGraph
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineAnalysis::transcribeRelationshipGraph(const PartitionGraph & partitionGraph) {

    using Vertices = Vec<unsigned, 64>;

    // Compute the lexographical ordering of G
    std::vector<unsigned> O;
    if (LLVM_UNLIKELY(!lexical_ordering(Relationships, O))) {
        // TODO: inspect G to determine what type of cycle. E.g., do we have circular references in the binding of
        // a kernel or is it a problem with the I/O relationships?
        #ifndef NDEBUG
        printRelationshipGraph(Relationships, errs(), "Relationships");
        #endif
        report_fatal_error("Pipeline contains a cycle");
    }

    // TODO: in u32u8, calls to the StreamExpand/FieldDeposit kernels could be "merged" if we had the ability to
    // "re-execute" pipeline code with a different input kernel & I/O state. However, we may not necessarily want
    // to just re-execute the same kernel and may instead want to do the full sequence before repeating.

    Vertices kernels;
    Vertices bindings;
    Vertices streamSets;
    Vertices callees;
    Vertices scalars;

    for (const auto i : O) {
        const RelationshipNode & rn = Relationships[i];
        switch (rn.Type) {
            case RelationshipNode::IsKernel:
                assert (rn.Kernel);
                kernels.push_back(i);
                break;
            case RelationshipNode::IsScalar:
                scalars.push_back(i);
                break;
            case RelationshipNode::IsStreamSet:
                streamSets.push_back(i);
                break;
            case RelationshipNode::IsCallee:
                assert (&rn.Callee);
                callees.push_back(i);
                break;
            case RelationshipNode::IsBinding:
                assert (&rn.Binding);
                bindings.push_back(i);
                break;
            default:
                break;
        }
    }

    // Transcribe the pipeline graph based on the lexical ordering, accounting for any auxillary
    // kernels and subsituted kernels/relationships.

    const auto numOfKernels = kernels.size();
    assert (numOfKernels >= 2);
    const auto numOfStreamSets = streamSets.size();
    const auto numOfBindings = bindings.size();
    const auto numOfCallees = callees.size();
    const auto numOfScalars = scalars.size();

    SmallVector<unsigned, 256> subsitution(num_vertices(Relationships), -1U);

    FirstKernel = (numOfKernels == 2) ? PipelineInput : 1;
    LastKernel = PipelineInput + (numOfKernels - 2);

    // Now fill in all of the remaining kernels subsitute position
    KernelPartitionId.resize(numOfKernels);

    MinimumNumOfStrides.resize(numOfKernels);
    MaximumNumOfStrides.resize(numOfKernels);
    StrideRepetitionVector.resize(numOfKernels);

    KernelPartitionId[PipelineInput] = 0;

    unsigned inputPartitionId = -1U;
    unsigned outputPartitionId = -1U;
//    unsigned currentGroupId = -1U;

    assert (kernels[0] == PipelineInput);
    assert (kernels[numOfKernels - 1] == PipelineOutput);

    auto calculateSegmentLengthBounds = [&](const unsigned kernelId, const unsigned partitionId, const unsigned newKernelId) {
        const PartitionData & P = partitionGraph[partitionId];
        const KernelIdVector & K = P.Kernels;
        assert (P.Repetitions.size() == K.size());
        const auto k = std::find(K.begin(), K.end(), kernelId);
        assert (k != K.end());
        const auto j = std::distance(K.begin(), k);
        const Rational & rep = P.Repetitions[j];
        assert (rep.denominator() == 1);
        const auto sl = rep.numerator();
        StrideRepetitionVector[newKernelId] = sl;
    };

    size_t priorPhaseId = -1U;

    for (unsigned i = 0; i < (numOfKernels - 1); ++i) {
        const auto in = kernels[i];
        assert (subsitution[in] == -1U);
        const auto out = PipelineInput + i;
        subsitution[in] = out;

        const auto f = PartitionIds.find(in);
        assert (f != PartitionIds.end());
        const auto origPartitionId = f->second;

        calculateSegmentLengthBounds(in, origPartitionId, out);

        // renumber the partitions to reflect the selected ordering
        #ifdef FORCE_EACH_KERNEL_INTO_UNIQUE_PARTITION
        inputPartitionId = -1U;
        #endif
        if (origPartitionId != inputPartitionId) {
            inputPartitionId = origPartitionId;
            ++outputPartitionId;
            const PartitionData & P = partitionGraph[origPartitionId];
            if (priorPhaseId != P.PhaseId && outputPartitionId > 0) {
                PartitionPhaseBoundaries.push_back(outputPartitionId);
                priorPhaseId = P.PhaseId;
            }
        }
        KernelPartitionId[out] = outputPartitionId;
    }
    if (LLVM_UNLIKELY(PartitionPhaseBoundaries.empty())) {
        assert (numOfKernels == 2);
        PartitionPhaseBoundaries.push_back(0);
    }

    const auto newPipelineOutput = LastKernel + 1U;
    KernelPartitionId[newPipelineOutput] = ++outputPartitionId;
    subsitution[PipelineOutput] = newPipelineOutput;
    PartitionPhaseBoundaries.push_back(outputPartitionId);
    assert (PartitionPhaseBoundaries.size() == mPipelineKernel->mPhaseBoundaries.size() + 2);

    BEGIN_SCOPED_REGION
    const auto f = PartitionIds.find(PipelineOutput);
    assert (f != PartitionIds.end());
    const auto origPartitionId = f->second;
    calculateSegmentLengthBounds(PipelineOutput, origPartitionId, newPipelineOutput);
    END_SCOPED_REGION

    PartitionCount = outputPartitionId + 1U;
    FirstKernelInPartition.resize(PartitionCount + 1U);
    FirstKernelInPartition[0] = PipelineInput;

    auto currentPartitionId = KernelPartitionId[FirstKernel];
    auto firstKernelInPartition = FirstKernel;
    FirstKernelInPartition[currentPartitionId] = firstKernelInPartition;
    for (auto kernel = (FirstKernel + 1U); kernel <= LastKernel; ++kernel) {
        const auto partitionId = KernelPartitionId[kernel];
        if (partitionId != currentPartitionId) {
            assert (partitionId == currentPartitionId + 1);
            // set the first kernel for the next partition
            firstKernelInPartition = kernel;
            currentPartitionId = partitionId;
            FirstKernelInPartition[partitionId] = kernel;
        }
    }

    FirstKernelInPartition[PartitionCount - 1] = newPipelineOutput;
    FirstKernelInPartition[PartitionCount] = newPipelineOutput;

    // Originally, if the pipeline kernel does not have external I/O, both the pipeline in/out
    // nodes would be placed into the same (ignored) set but this won't be true after scheduling.
    // Similarly, if we disable partitioning, every kernel will be placed into its own partition.
    // Accept whatever the prior loops determines is the new partition count.

    PipelineOutput = newPipelineOutput;

    assert (FirstKernel < PipelineOutput);

    if (LLVM_UNLIKELY(numOfStreamSets == 0)) {
        FirstStreamSet = PipelineOutput;
        LastStreamSet = PipelineOutput;
    } else {
        FirstStreamSet = PipelineOutput + 1U;
        LastStreamSet = PipelineOutput + numOfStreamSets;
    }

    assert (FirstStreamSet <= LastStreamSet);

    FirstBinding = LastStreamSet + 1U;
    LastBinding = LastStreamSet + numOfBindings;

    FirstCall = PipelineOutput + 1U;
    LastCall = PipelineOutput + numOfCallees;
    FirstScalar = LastCall + 1U;
    LastScalar = LastCall + numOfScalars;

    assert (KernelPartitionId[PipelineInput] == 0);

    assert (Relationships[kernels[PipelineInput]].Kernel == mPipelineKernel);
    assert (Relationships[kernels[PipelineOutput]].Kernel == mPipelineKernel);

    for (unsigned i = 0; i < numOfStreamSets; ++i) {
        assert (subsitution[streamSets[i]] == -1U);
        subsitution[streamSets[i]] = FirstStreamSet + i;
    }

    for (unsigned i = 0; i < numOfBindings; ++i) {
        assert (subsitution[bindings[i]] == -1U);
        subsitution[bindings[i]] = FirstBinding  + i;
    }
    for (unsigned i = 0; i < numOfCallees; ++i) {
        assert (subsitution[callees[i]] == -1U);
        subsitution[callees[i]] = FirstCall + i;
    }
    for (unsigned i = 0; i < numOfScalars; ++i) {
        assert (subsitution[scalars[i]] == -1U);
        subsitution[scalars[i]] = FirstScalar + i;
    }

    SmallVector<std::pair<RelationshipType, unsigned>, 64> temp;

    auto transcribe = [&](const Vertices & V, RelationshipGraph & H) {
        for (const auto j : V) {
            assert (j < subsitution.size());
            const auto v = subsitution[j];
            assert (j < num_vertices(Relationships));
            assert (v < num_vertices(H));
            H[v] = Relationships[j];
        }
    };

    auto copy_in_edges = [&](const Vertices & V, RelationshipGraph & H,
            const RelationshipNode::RelationshipNodeType type) {
        for (const auto j : V) {
            const auto v = subsitution[j];
            for (const auto e : make_iterator_range(in_edges(j, Relationships))) {
                const auto i = source(e, Relationships);
                if (Relationships[i].Type == type) {
                    assert (Relationships[e].Reason != ReasonType::OrderingConstraint);
                    const auto u = subsitution[i];
                    assert (u < num_vertices(H));
                    temp.emplace_back(Relationships[e], u);
                }
            }
            std::sort(temp.begin(), temp.end());
            for (const auto & e : temp) {
                add_edge(e.second, v, e.first, H);
            }
            temp.clear();
        }
    };

    auto copy_out_edges = [&](const Vertices & V, RelationshipGraph & H,
            const RelationshipNode::RelationshipNodeType type) {
        for (const auto j : V) {
            const auto v = subsitution[j];
            for (const auto e : make_iterator_range(out_edges(j, Relationships))) {
                const auto i = target(e, Relationships);
                if (Relationships[i].Type == type) {
                    assert (Relationships[e].Reason != ReasonType::OrderingConstraint);
                    const auto w = subsitution[i];
                    assert (w < num_vertices(H));
                    temp.emplace_back(Relationships[e], w);
                }
            }
            std::sort(temp.begin(), temp.end());
            for (const auto & e : temp) {
                add_edge(v, e.second, e.first, H);
            }
            temp.clear();
        }
    };

    // create the stream graph
    mStreamGraph = RelationshipGraph{numOfKernels + numOfBindings + numOfStreamSets};

    transcribe(kernels, mStreamGraph);
    copy_in_edges(kernels, mStreamGraph, RelationshipNode::IsBinding);
    copy_out_edges(kernels, mStreamGraph, RelationshipNode::IsBinding);

    transcribe(streamSets, mStreamGraph);
    copy_in_edges(streamSets, mStreamGraph, RelationshipNode::IsStreamSet);
    copy_in_edges(streamSets, mStreamGraph, RelationshipNode::IsBinding);
    copy_out_edges(streamSets, mStreamGraph, RelationshipNode::IsBinding);

    transcribe(bindings, mStreamGraph);
    copy_out_edges(bindings, mStreamGraph, RelationshipNode::IsBinding);

     // create the scalar graph
    mScalarGraph = RelationshipGraph{numOfKernels + numOfCallees + numOfScalars};

    transcribe(kernels, mScalarGraph);
    copy_in_edges(kernels, mScalarGraph, RelationshipNode::IsScalar);
    copy_out_edges(kernels, mScalarGraph, RelationshipNode::IsScalar);

    transcribe(callees, mScalarGraph);
    copy_in_edges(callees, mScalarGraph, RelationshipNode::IsScalar);
    copy_out_edges(callees, mScalarGraph, RelationshipNode::IsScalar);

    transcribe(scalars, mScalarGraph);

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief addKernelRelationshipsInReferenceOrdering
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineAnalysis::addKernelRelationshipsInReferenceOrdering(const unsigned kernel, const RelationshipGraph & G,
                                                                 std::function<void(PortType, unsigned, unsigned)> insertionFunction) {

    using Graph = adjacency_list<hash_setS, vecS, bidirectionalS, RelationshipGraph::edge_descriptor>;
    using Vertex = graph_traits<Graph>::vertex_descriptor;

    const RelationshipNode & node = G[kernel];
    assert (node.Type == RelationshipNode::IsKernel);
    const Kernel * const kernelObj = node.Kernel; assert (kernelObj);

    int maxInputPort = -1;
    for (auto e : reverse(make_iterator_range(in_edges(kernel, G)))) {
        const auto binding = source(e, G);
        const RelationshipNode & rn = G[binding];
        if (LLVM_LIKELY(rn.Type == RelationshipNode::IsBinding)) {
            const RelationshipType & port = G[e];
            assert (port.Reason != ReasonType::OrderingConstraint);
            maxInputPort = std::max<int>(maxInputPort, port.Number);
        }
    }
    assert (maxInputPort >= -1);
    const auto numOfInputs = maxInputPort + 1;

    int maxOutputPort = -1;
    for (auto e : reverse(make_iterator_range(out_edges(kernel, G)))) {
        const auto binding = target(e, G);
        const RelationshipNode & rn = G[binding];
        if (LLVM_LIKELY(rn.Type == RelationshipNode::IsBinding)) {
            const RelationshipType & port = G[e];
            assert (port.Reason != ReasonType::OrderingConstraint);
            maxOutputPort = std::max<int>(maxOutputPort, port.Number);
        }
    }
    assert (maxOutputPort >= -1);
    const auto numOfOutputs = maxOutputPort + 1;

    // Evaluate the input/output ordering here and ensure that any reference port is stored first.
    const unsigned numOfPorts = numOfInputs + numOfOutputs; // (each at least 0: asserted above)

    if (LLVM_UNLIKELY(numOfPorts == 0)) {
        return;
    }

    Graph E(numOfPorts);

    #ifndef NDEBUG
    flat_set<size_t> _portCount;
    #endif

    for (auto e : make_iterator_range(in_edges(kernel, G))) {
        const auto binding = source(e, G);
        const RelationshipNode & rn = G[binding];
        if (LLVM_LIKELY(rn.Type == RelationshipNode::IsBinding)) {
            const RelationshipType & port = G[e];
            assert (port.Reason != ReasonType::OrderingConstraint);
            assert (port.Number < numOfInputs);
            assert (_portCount.insert(port.Number).second);
            E[port.Number] = e;
            if (LLVM_UNLIKELY(in_degree(binding, G) != 1)) {
                for (const auto f : make_iterator_range(in_edges(binding, G))) {
                    const RelationshipType & ref = G[f];
                    if (ref.Reason == ReasonType::Reference) {
                        if (LLVM_UNLIKELY(port.Type == PortType::Output)) {
                            SmallVector<char, 256> tmp;
                            raw_svector_ostream out(tmp);
                            out << "Error: input reference for binding " <<
                                   kernelObj->getName() << "." << rn.Binding.get().getName() <<
                                   " refers to an output stream.";
                            report_fatal_error(StringRef(out.str()));
                        }
                        add_edge(ref.Number, port.Number, E);
                        break;
                    }
                }
            }
        }
    }
    assert (_portCount.size() == numOfInputs);

    for (auto e : make_iterator_range(out_edges(kernel, G))) {
        const auto binding = target(e, G);
        const RelationshipNode & rn = G[binding];
        if (LLVM_LIKELY(rn.Type == RelationshipNode::IsBinding)) {
            const RelationshipType & port = G[e];
            assert (port.Reason != ReasonType::OrderingConstraint);
            assert (port.Number < numOfOutputs);
            const auto portNum = port.Number + numOfInputs;
            assert (_portCount.insert(portNum).second);
            E[portNum] = e;
            if (LLVM_UNLIKELY(in_degree(binding, G) != 1)) {
                for (const auto f : make_iterator_range(in_edges(binding, G))) {
                    const RelationshipType & ref = G[f];
                    if (ref.Reason == ReasonType::Reference) {
                        auto refPort = ref.Number;
                        if (LLVM_UNLIKELY(ref.Type == PortType::Output)) {
                            refPort += numOfInputs;
                        }
                        add_edge(refPort, portNum, E);
                        break;
                    }
                }
            }
        }
    }
    assert (_portCount.size() == numOfPorts);

    BitVector V(numOfPorts);
    std::queue<Vertex> Q;

    auto add_edge_if_no_induced_cycle = [&](const Vertex s, const Vertex t) {
        // If s-t exists, skip adding this edge
        if (LLVM_UNLIKELY(edge(s, t, E).second || s == t)) {
            return;
        }

        // If G is a DAG and there is a t-s path, adding s-t will induce a cycle.
        if (in_degree(s, E) > 0) {
            // do a BFS to search for a t-s path
            V.reset();
            assert (Q.empty());
            Q.push(t);
            for (;;) {
                const auto u = Q.front();
                Q.pop();
                for (auto e : make_iterator_range(out_edges(u, E))) {
                    const auto v = target(e, E);
                    if (LLVM_UNLIKELY(v == s)) {
                        // we found a t-s path
                        return;
                    }
                    if (LLVM_LIKELY(!V.test(v))) {
                        V.set(v);
                        Q.push(v);
                    }
                }
                if (Q.empty()) {
                    break;
                }
            }
        }
        add_edge(s, t, E);
    };

    for (unsigned j = 1; j < numOfPorts; ++j) {
        add_edge_if_no_induced_cycle(j - 1, j);
    }

    SmallVector<Graph::vertex_descriptor, 16> ordering;
    ordering.reserve(numOfPorts);
    lexical_ordering(E, ordering);
    assert (ordering.size() == numOfPorts);

    for (const auto k : ordering) {
        const auto e = E[k];
        const RelationshipType & port = G[e];
        if (port.Type == PortType::Input) {
            const auto binding = source(e, G);
            assert(G[binding].Type == RelationshipNode::IsBinding);
            const auto f = first_in_edge(binding, G);
            assert (G[f].Reason != ReasonType::Reference);
            const auto streamSet = source(f, G);
            assert (G[streamSet].Type == RelationshipNode::IsStreamSet);
            insertionFunction(PortType::Input, binding, streamSet);
        } else {
            const auto binding = target(e, G);
            assert(G[binding].Type == RelationshipNode::IsBinding);
            const auto f = first_out_edge(binding, G);
            assert (G[f].Reason != ReasonType::Reference);
            const auto streamSet = target(f, G);
            assert (G[streamSet].Type == RelationshipNode::IsStreamSet);
            insertionFunction(PortType::Output, binding, streamSet);
        }
    }

}

} // end of namespace
