#include "common.hpp"
#include "../config.h"
namespace kernel {

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getReferenceVertex
 ** ------------------------------------------------------------------------------------------------------------- */
BOOST_NOINLINE
RelationshipGraph::edge_descriptor PipelineCommonGraphFunctions::getReferenceEdge(const size_t kernel, const StreamSetPort port) const {
    using InEdgeIterator = graph_traits<RelationshipGraph>::in_edge_iterator;
    using OutEdgeIterator = graph_traits<RelationshipGraph>::out_edge_iterator;
    RelationshipGraph::vertex_descriptor binding = 0;
    if (port.Type == PortType::Input) {
        InEdgeIterator ei, ei_end;
        std::tie(ei, ei_end) = in_edges(kernel, mStreamGraphRef);
        assert (port.Number < std::distance(ei, ei_end));
        const auto e = *(ei + port.Number);
        assert (mStreamGraphRef[e].Number == port.Number);
        binding = source(e, mStreamGraphRef);
    } else { // if (port.Type == PortType::Output) {
        OutEdgeIterator ei, ei_end;
        std::tie(ei, ei_end) = out_edges(kernel, mStreamGraphRef);
        assert (port.Number < std::distance(ei, ei_end));
        const auto e = *(ei + port.Number);
        assert (mStreamGraphRef[e].Number == port.Number);
        binding = target(e, mStreamGraphRef);
    }

    assert (mStreamGraphRef[binding].Type == RelationshipNode::IsBinding);
    assert (in_degree(binding, mStreamGraphRef) == 2);

    InEdgeIterator ei, ei_end;
    std::tie(ei, ei_end) = in_edges(binding, mStreamGraphRef);
    assert (std::distance(ei, ei_end) == 2);
    const auto e = *(ei + 1);
    assert (mStreamGraphRef[e].Reason == ReasonType::Reference);
    return e;
}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getInputBinding
 ** ------------------------------------------------------------------------------------------------------------- */
const Binding & PipelineCommonGraphFunctions::getInputBinding(const size_t kernel, const StreamSetPort inputPort) const {

    RelationshipGraph::vertex_descriptor v;
    RelationshipGraph::edge_descriptor e;

    graph_traits<RelationshipGraph>::in_edge_iterator ei, ei_end;
    std::tie(ei, ei_end) = in_edges(kernel, mStreamGraphRef);
    assert (inputPort.Number < static_cast<size_t>(std::distance(ei, ei_end)));
    e = *(ei + inputPort.Number);
    v = source(e, mStreamGraphRef);

    assert (static_cast<StreamSetPort>(mStreamGraphRef[e]) == inputPort);
    const RelationshipNode & rn = mStreamGraphRef[v];
    assert (rn.Type == RelationshipNode::IsBinding);
    return rn.Binding;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getInput
 ** ------------------------------------------------------------------------------------------------------------- */
const BufferPort & PipelineCommonGraphFunctions::getInputPort(const size_t kernel, const StreamSetPort inputPort) const {
    assert (inputPort.Type == PortType::Input);
    assert (inputPort.Number < in_degree(kernel, mBufferGraphRef));
    for (const auto e : make_iterator_range(in_edges(kernel, mBufferGraphRef))) {
        const BufferPort & br = mBufferGraphRef[e];
        if (br.Port.Number == inputPort.Number) {
            return br;
        }
    }
    llvm_unreachable("could not find input port");
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getInput
 ** ------------------------------------------------------------------------------------------------------------- */
const BufferGraph::edge_descriptor PipelineCommonGraphFunctions::getInput(const size_t kernel, const StreamSetPort inputPort) const {
    assert (inputPort.Type == PortType::Input);
    assert (inputPort.Number < in_degree(kernel, mBufferGraphRef));
    for (const auto e : make_iterator_range(in_edges(kernel, mBufferGraphRef))) {
        const BufferPort & br = mBufferGraphRef[e];
        if (br.Port.Number == inputPort.Number) {
            return e;
        }
    }
    llvm_unreachable("could not find input port");
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getOutputBufferVertex
 ** ------------------------------------------------------------------------------------------------------------- */
unsigned PipelineCommonGraphFunctions::getOutputBufferVertex(const size_t kernel, const StreamSetPort outputPort) const {
    assert (outputPort.Type == PortType::Output);
    return target(getOutput(kernel, outputPort), mBufferGraphRef);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getOutputBinding
 ** ------------------------------------------------------------------------------------------------------------- */
const Binding & PipelineCommonGraphFunctions::getOutputBinding(const size_t kernel, const StreamSetPort outputPort) const {

    assert (outputPort.Type == PortType::Output);

    RelationshipGraph::vertex_descriptor v;
    RelationshipGraph::edge_descriptor e;

    graph_traits<RelationshipGraph>::out_edge_iterator ei, ei_end;
    std::tie(ei, ei_end) = out_edges(kernel, mStreamGraphRef);
    assert (outputPort.Number < static_cast<size_t>(std::distance(ei, ei_end)));
    e = *(ei + outputPort.Number);
    v = target(e, mStreamGraphRef);

    assert (static_cast<StreamSetPort>(mStreamGraphRef[e]) == outputPort);

    const RelationshipNode & rn = mStreamGraphRef[v];
    assert (rn.Type == RelationshipNode::IsBinding);
    return rn.Binding;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getOutputBuffer
 ** ------------------------------------------------------------------------------------------------------------- */
StreamSetBuffer * PipelineCommonGraphFunctions::getOutputBuffer(const size_t kernel, const StreamSetPort outputPort) const {
    assert (outputPort.Type == PortType::Output);
    return mBufferGraphRef[getOutputBufferVertex(kernel, outputPort)].Buffer;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getOutput
 ** ------------------------------------------------------------------------------------------------------------- */
const BufferGraph::edge_descriptor PipelineCommonGraphFunctions::getOutput(const size_t kernel, const StreamSetPort outputPort) const {
    assert (outputPort.Type == PortType::Output);
    assert (outputPort.Number < out_degree(kernel, mBufferGraphRef));
    for (const auto e : make_iterator_range(out_edges(kernel, mBufferGraphRef))) {
        const BufferPort & br = mBufferGraphRef[e];
        if (br.Port.Number == outputPort.Number) {
            return e;
        }
    }
    llvm_unreachable("could not find output port");
}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getOutputPort
 ** ------------------------------------------------------------------------------------------------------------- */
const BufferPort & PipelineCommonGraphFunctions::getOutputPort(const size_t kernel, const StreamSetPort outputPort) const {
    assert (outputPort.Type == PortType::Output);
    assert (outputPort.Number < out_degree(kernel, mBufferGraphRef));
    for (const auto e : make_iterator_range(out_edges(kernel, mBufferGraphRef))) {
        const BufferPort & br = mBufferGraphRef[e];
        if (br.Port.Number == outputPort.Number) {
            return br;
        }
    }
    llvm_unreachable("could not find output port");
}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getBinding
 ** ------------------------------------------------------------------------------------------------------------- */
const Binding & PipelineCommonGraphFunctions::getBinding(const unsigned kernel, const StreamSetPort port) const {
    if (port.Type == PortType::Input) {
        return getInputBinding(kernel, port);
    } else if (port.Type == PortType::Output) {
        return getOutputBinding(kernel, port);
    }
    llvm_unreachable("unknown port binding type!");
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief mayHaveNonLinearIO
 ** ------------------------------------------------------------------------------------------------------------- */
bool PipelineCommonGraphFunctions::mayHaveNonLinearIO(const size_t kernel) const {

    // If this kernel has I/O that crosses a partition boundary and the
    // buffer itself is not guaranteed to be linear then this kernel
    // may have non-linear I/O. A kernel with non-linear I/O may not be
    // able to execute its full segment without splitting the work across
    // two or more linear sub-segments.

    for (const auto input : make_iterator_range(in_edges(kernel, mBufferGraphRef))) {
        const auto streamSet = source(input, mBufferGraphRef);
        const BufferNode & node = mBufferGraphRef[streamSet];
        if (!node.IsLinear) {
            return true;
        }
    }
    for (const auto output : make_iterator_range(out_edges(kernel, mBufferGraphRef))) {
        const auto streamSet = target(output, mBufferGraphRef);
        const BufferNode & node = mBufferGraphRef[streamSet];
        if (!node.IsLinear) {
            return true;
        }
    }
    return false;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief isKernelStateFree
 ** ------------------------------------------------------------------------------------------------------------- */
bool PipelineCommonGraphFunctions::isKernelStateFree(KernelBuilder & b, const size_t kernel) const {
#ifdef DISABLE_ALL_DATA_PARALLEL_SYNCHRONIZATION
    return false;
#else

    const Kernel * const kernelObj = getKernel(kernel);

    if (kernelObj->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject) {
        return false;
    }

    if ((mBufferGraphRef[kernel].Type & HasIllustratedStreamset) != 0) {
        return false;
    }

    // A provisional stride writes the output of the stride past the full strides, which is the
    // start of the next segment's output: a later invocation that processed that segment on
    // another thread would have its output overwritten with the provisional one.
    if ((mBufferGraphRef[kernel].Type & HasProvisionalStride) != 0) {
        return false;
    }

    bool notStatefree = kernelObj->getNumOfNestedKernelFamilyCalls() > 0;
    bool internallySynchronized = false;

    for (const Attribute & attr : kernelObj->getAttributes()) {
        switch (attr.getKind()) {
            case AttrId::MayFatallyTerminate:
            case AttrId::CanTerminateEarly:
            case AttrId::MustExplicitlyTerminate:
            case AttrId::SideEffecting:
            #ifndef ALLOW_INTERNALLY_SYNCHRONIZED_KERNELS_TO_BE_DATA_PARALLEL
            case AttrId::InternallySynchronized:
            #endif
                notStatefree = true;
                break;
            #ifdef ALLOW_INTERNALLY_SYNCHRONIZED_KERNELS_TO_BE_DATA_PARALLEL
            // An internally synchronized kernel keeps its own state safe, but the pipeline must
            // still know its item counts before invoking it: see the rates checked below.
            case AttrId::InternallySynchronized:
                internallySynchronized = true;
                break;
            #endif
            case AttrId::Statefree:
                return true;
            default: break;
        }
    }

    if (notStatefree && !internallySynchronized) {
        return false;
    }

    for (const auto e : make_iterator_range(in_edges(kernel, mBufferGraphRef))) {
        const BufferPort & p = mBufferGraphRef[e];
        const Binding & b = p.Binding;
        const ProcessingRate & r = b.getRate();
        switch (r.getKind()) {
            case ProcessingRate::KindId::Fixed:
                break;
            // The item count of a PartialSum input is known before invocation (see
            // updateProcessedAndProducedItemCounts), so it does not serialize execution.
            case ProcessingRate::KindId::PartialSum:
                break;
//            case ProcessingRate::KindId::Greedy:
            default:
                return false;
        }

        if (p.isDeferred()) {
            return false;
        }
    }

    for (const auto e : make_iterator_range(out_edges(kernel, mBufferGraphRef))) {
        const BufferPort & p = mBufferGraphRef[e];
        const Binding & b = p.Binding;
        const ProcessingRate & r = b.getRate();

        switch (r.getKind()) {
            case ProcessingRate::KindId::Fixed:
                break;
            default:
                return false;
        }
        if (p.isDeferred() || p.isManaged() || p.LookBehind > 0) {
            return false;
        }
    }
    // A data-parallel kernel starts its next segment before this one ends, from the item counts
    // the pipeline computes for this segment before invoking it, which only the fixed rates
    // (and PartialSum inputs) checked above allow. An internally synchronized kernel with a
    // variable rate, such as a nested pipeline with an UnknownRate output, would have the
    // counts of an earlier segment returned for a later one, and they would go backwards
    // (issue #31).
    if (internallySynchronized) {
        return true;
    }
    if (LLVM_UNLIKELY(isKernelFamilyCall(kernel))) {
        // Even if this kernel object has no mutable scalars, we cannot determine whether a different kernel
        // belonging to the same family would have none too.
        return false;
    } else {
        return !kernelObj->hasPersistentMutableState();
    }
    return true;
#endif
}

}
