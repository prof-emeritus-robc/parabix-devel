#include <kernel/re/regexp_engine.h>
#include <kernel/core/kernel.h>
#include <functional>
#include <algorithm>
#include <set>
#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamset.h>
#include <kernel/io/source_kernel.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/scan/scanmatchgen.h>
#include <kernel/scan/region_rearrangement.h>
#include <kernel/streamutils/sorting.h>
#include <kernel/streamutils/run_index.h>
#include <pablo/bixnum/bixnum.h>
#include <kernel/streamutils/sentinel.h>
#include <re/cc/cc_kernel.h>
#include <kernel/pipeline/pipeline_builder.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/unicode/utf8gen.h>
#include <re/analysis/replacement_analysis.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/stream_select.h>
#include <kernel/streamutils/stream_shift.h>
#include <kernel/streamutils/streams_merge.h>
#include <kernel/unicode/boundary_kernels.h>
#include <kernel/unicode/charclasses.h>
#include <kernel/unicode/UCD_property_kernel.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/util/linebreak_kernel.h>
#include <pablo/pablo.h>
#include <re/adt/adt.h>
#include <re/adt/memoization.h>
#include <re/alphabet/alphabet.h>
#include <re/alphabet/cluster_alphabet.h>
#include <re/alphabet/multiplex_CCs.h>
#include <re/analysis/re_analysis.h>
#include <re/analysis/cc_sequence_search.h>
#include <re/analysis/validation.h>
#include <re/analysis/collect_ccs.h>
#include <re/transforms/re_reverse.h>
#include <kernel/streamutils/region_reversal.h>
#include <kernel/streamutils/reversed_stash.h>
#include <unistd.h>
#include <ucd/core/unicode_set.h>
#include <re/analysis/re_name_gather.h>
#include <re/analysis/re_inspector.h>
#include <re/analysis/nullable.h>
#include <re/analysis/capture-ref.h>
#include <re/printer/re_printer.h>
#include <re/toolchain/toolchain.h>
#include <re/unicode/cluster_lowering.h>
#include <re/unicode/regex_passes.h>
#include <re/transforms/to_utf8.h>
#include <re/transforms/re_multiplex.h>
#include <re/transforms/capture_removal.h>
#include <re/transforms/expand_permutes.h>
#include <re/transforms/name_lookaheads.h>
#include <re/transforms/reference_transform.h>
#include <re/transforms/remove_nullable.h>
#include <re/transforms/variable_alt_promotion.h>
#include <re/unicode/boundaries.h>
#include <re/unicode/resolve_properties.h>
#include <re/cc/cc_compiler.h>         // for CC_Compiler
#include <re/cc/cc_compiler_target.h>
#include <re/compile/re_compiler.h>
#include <re/transforms/name_intro.h>
#include <re/transforms/relax_lookaheads.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <ucd/utf/utf_compiler.h>
#include <toolchain/toolchain.h>

using namespace re;
using namespace pablo;
using namespace kernel;
using namespace llvm;

RE_CompilerContext::RE_CompilerContext() : mCodeUnitAlphabet(nullptr), mCodeUnitStream(nullptr),
    mMultiplexed(nullptr), mMatchStarts(nullptr), mMatchFollows(nullptr), mLengthAlphabet(nullptr), mIndexStream(nullptr),
    mCombiningType(RE_CombiningType::None), mCombiningStream(nullptr) {}

void RE_CompilerContext::setCodeUnitContext(const cc::Alphabet * a, StreamSet * basis) {
    mCodeUnitAlphabet = a;
    mLengthAlphabet = a; // default
    mCodeUnitStream = basis;
    mMultiplexed = nullptr;
    addAlphabet(a, basis);
}

void RE_CompilerContext::setMultiplexedCodeUnitContext(const cc::MultiplexedAlphabet * mpx, StreamSet * basis) {
    mCodeUnitAlphabet = mpx->getSourceAlphabet();
    // (Clusters as characters: each is of length 1, at one position, as a character of Unicode.)
    if (cc::isCharacterAlphabet(mCodeUnitAlphabet)) mCodeUnitAlphabet = &cc::Unicode;
    mLengthAlphabet = mCodeUnitAlphabet;
    mCodeUnitStream = basis;
    mMultiplexed = mpx;
    addAlphabet(mpx, basis);
}

void RE_CompilerContext::setMatchRegions(StreamSet * starts, StreamSet * follows) {
    mMatchStarts = starts;
    mMatchFollows = follows;
}

void RE_CompilerContext::setIndexingContext(const cc::Alphabet * a, StreamSet * s) {
    mLengthAlphabet = a;
    mIndexStream = s;
}

void RE_CompilerContext::addAlphabet(const cc::Alphabet * a, StreamSet * basis) {
    mAlphabets.emplace_back(a, basis);
}

void RE_CompilerContext::addExternal(std::string extName, ExternalStream s) {
    mExternals.emplace(extName, s);
}

void RE_CompilerContext::setCombiningStream(kernel::StreamSet * s, RE_CombiningType k) {
    mCombiningStream = s;
    mCombiningType = k;
}


namespace {
// The CCs of the source alphabet of a multiplexed alphabet translated to
// their codes, within the definitions of the names that are not externals
// (which are compiled from their definitions, see RE_Compiler).
struct CodeUnitMultiplexer final : public RE_Transformer {
    CodeUnitMultiplexer(const cc::MultiplexedAlphabet * mpx, const ExternalNameMap & externals)
    : RE_Transformer("CodeUnitMultiplexer"), mMultiplexed(mpx), mExternals(externals) {}
    RE * transformCC(CC * cc) override {
        if (cc->getAlphabet() == mMultiplexed->getSourceAlphabet()) return mMultiplexed->transformCC(cc);
        return cc;
    }
    RE * transformString(re::String * s) override {
        if (mMultiplexed->getSourceAlphabet() == &cc::Unicode) return transformStringAsSeq(s);
        return s;
    }
    RE * transformName(Name * n) override {
        RE * const defn = n->getDefinition();
        if ((defn == nullptr) || (mExternals.count(n->getFullName()) == 1)) return n;
        RE * const t = transform(defn);
        if (t == defn) return n;
        return n->hasNamespace() ? makeName(n->getNamespace(), n->getName(), t) : makeName(n->getName(), t);
    }
private:
    const cc::MultiplexedAlphabet * const mMultiplexed;
    const ExternalNameMap & mExternals;
};

RE * multiplexedCodeUnits(RE * re, const cc::MultiplexedAlphabet * mpx, const ExternalNameMap & externals) {
    if (mpx == nullptr) return re;
    return CodeUnitMultiplexer(mpx, externals).transformRE(re);
}
}

// Whether an RE kernel would have no input streams (an RE of anchors alone,
// such as (?<=^), without match regions): the code units are then an input
// (unused), which gives the kernel the length of the text.
bool RE_Kernel::needsTextInput(RE_CompilerContext & ctxt, RE * re) {
    if (ctxt.mMatchStarts || ctxt.mIndexStream || ctxt.mTextMask || ctxt.mCombiningType != RE_CombiningType::None) return false;
    std::set<std::string> localExternals;
    std::set<std::string> localAlphabets;
    gatherExternals(re, localExternals, localAlphabets);
    for (auto & a : ctxt.mAlphabets) {
        if (localAlphabets.count(a.first->getName()) == 1) return false;
    }
    for (const auto & e : ctxt.mExternals) {
        if (localExternals.count(e.first) == 1) return false;
    }
    return true;
}

RE_Kernel::RE_Kernel(LLVMTypeSystemInterface & ts, RE_CompilerContext & ctxt, RE * re, StreamSet * results)
: RE_Kernel(ts, ctxt, Multiplexed{multiplexedCodeUnits(re, ctxt.mMultiplexed, ctxt.mExternals)}, results) {}

RE_Kernel::RE_Kernel(LLVMTypeSystemInterface & ts, RE_CompilerContext & ctxt, Multiplexed m, StreamSet * results)
: PabloKernel(ts, makeSignature(ctxt, m.re), makeInputBindings(ctxt, m.re), makeOutputBindings(ctxt, m.re, results), {}, {}),
mContext(ctxt), mRE(m.re) {
    addAttribute(InfrequentlyUsed());
}

std::string RE_Kernel::makeSignature(RE_CompilerContext & ctxt, RE * re) {
    std::string signature;
    llvm::raw_string_ostream sigstrm(signature);
    sigstrm << AnnotateWithREflags("RE");
    if (ctxt.mMatchStarts) {
        // Match start and follow streams to mark regions are normally expected.
        if (anyEndAnchor(re)) {
            // For end anchors, a lookahead attribute is added.
            sigstrm << "+R";
        }
    } else {
        sigstrm << "-R";
    }
    if (ctxt.mIndexStream) {
        sigstrm << "+X";
    }
    if (ctxt.mTextMask) {
        sigstrm << "+M";
    }
    std::set<std::string> localExternals;
    std::set<std::string> localAlphabets;
    gatherExternals(re, localExternals, localAlphabets);
    for (auto & a : ctxt.mAlphabets) {
        auto alphaName = a.first->getName();
        if (localAlphabets.count(alphaName) == 1) {
            sigstrm << '!' << a.second->getNumElements() << 'x' << a.second->getFieldWidth();
        }
    }
    std::vector<std::string> externalList;
    for (const auto & e : ctxt.mExternals) {
        auto name = e.first;
        if (localExternals.count(name) == 1) {
            auto ext = e.second;
            if (ext.kind == ExternalStreamKind::ZeroWidth) {
                sigstrm << "+Z";
            } else if (ext.kind == ExternalStreamKind::FixedLength) {
                sigstrm << "+F";
                sigstrm << ext.lgthRange.second;
                if (ext.offset == 1) sigstrm << "o";
            } else if (ext.kind == ExternalStreamKind::StringClassRep) {
                sigstrm << "+C";
                // (The ends of a single string: see ExternalStreamKind.)
                if (ext.lgthRange.first > 0) sigstrm << ext.lgthRange.first << "u" << ext.offset;
            } else if (ext.kind == ExternalStreamKind::StartIndexed) {
                sigstrm << "+S";
                sigstrm << ext.offset;
                if (ext.negated) sigstrm << "n";
            } else {
                sigstrm << "+E";
                sigstrm << ext.lgthRange.first << "-" << ext.lgthRange.second;
                if (ext.offset == 1) sigstrm << "o";
            }
            externalList.push_back(name);
        }
    }
    if (needsTextInput(ctxt, re)) {
        sigstrm << "+T";
    }
    if (ctxt.mCombiningType == RE_CombiningType::Exclude) {
        sigstrm << "&~";
    } else if (ctxt.mCombiningType == RE_CombiningType::Include) {
        sigstrm << "|=";
    }
    std::string canon_string = Printer_RE::PrintRE(canonicalizeExternals(re, externalList));
    //llvm::errs() << "RE_Kernel: " << canon_string << "\n";
    if (LLVM_UNLIKELY(codegen::AnyAssertionOptionIsSet())) {
        // The assertions on a stream set report the name of its binding (see makeInputBindings).
        for (const auto & name : localAlphabets) canon_string += '\n' + name;
        for (const auto & name : externalList) canon_string += '\n' + name;
    }
    sigstrm << ":" << Kernel::getStringHash(canon_string);
    sigstrm.flush();
    return signature;
}

static unsigned round_up_to_blocksize(int lgth) {
    unsigned lookahead_blocks = (codegen::BlockSize - 1 + lgth)/codegen::BlockSize;
    return lookahead_blocks * codegen::BlockSize;
}

// The names that end the body of a lookahead after its characters, or whose
// complements do (in grapheme mode, the boundary of (?=x\b{g})): the RE compiler reads such a
// zero-width external ahead of the character of a lookahead of one character
// (see RE_Block_Compiler::compileOneCharacterLookahead), so its input needs a
// lookahead.  (Names are not followed into their definitions: those are
// compiled in kernels of their own.)
class LookaheadTrailingNames final : public RE_Inspector {
public:
    LookaheadTrailingNames() : RE_Inspector(NameProcessingMode::None, InspectionMode::TraverseNonUnique) {}
    std::set<std::string> names;
protected:
    void inspectAssertion(Assertion * a) override {
        if (a->getKind() == Assertion::Kind::LookAhead) trailing(a->getAsserted());
        RE_Inspector::inspectAssertion(a);
    }
private:
    // The names at the end of x, and within its last item before them (the
    // alternatives of an alternation, (?g)[bc]).
    void trailing(RE * x) {
        if (Alt * const alt = dyn_cast<Alt>(x)) {
            for (RE * e : *alt) trailing(e);
        } else if (Seq * const seq = dyn_cast<Seq>(x)) {
            auto i = seq->end();
            for (; i != seq->begin(); --i) {
                RE * e = *(i - 1);
                if (isa<End>(e)) continue;
                if (const Diff * const d = dyn_cast<Diff>(e)) {
                    if (isEmptySeq(d->getLH())) e = d->getRH();    // a complement (\B{g})
                }
                if (!isa<Name>(e)) break;
                names.insert(cast<Name>(e)->getFullName());
            }
            if (i != seq->begin()) trailing(*(i - 1));
        }
    }
};

// TODO:  limit the alphabets and externals to those in the RE top-level
Bindings RE_Kernel::makeInputBindings(RE_CompilerContext & ctxt, RE * re) {
    std::set<std::string> localExternals;
    std::set<std::string> localAlphabets;
    gatherExternals(re, localExternals, localAlphabets);
    Bindings externalBindings;
    if (ctxt.mMatchStarts) {
        externalBindings.emplace_back("mStarts", ctxt.mMatchStarts);
        if (anyEndAnchor(re)) {
            externalBindings.emplace_back("mFollows", ctxt.mMatchFollows, FixedRate(), LookAhead(1));
        } else {
            externalBindings.emplace_back("mFollows", ctxt.mMatchFollows);
        }
    }
    if (ctxt.mIndexStream) {
        externalBindings.emplace_back("mIndexing", ctxt.mIndexStream);
    }
    if (ctxt.mTextMask) {
        externalBindings.emplace_back("mTextMask", ctxt.mTextMask);
    }
    for (auto & a : ctxt.mAlphabets) {
        auto alphaName = a.first->getName();
        //llvm::errs() << "alphaName: " << alphaName << " count = " << localAlphabets.count(alphaName) << "\n";
        if (localAlphabets.count(alphaName) == 1) {
            externalBindings.emplace_back(alphaName + "_basis", a.second);
        }
    }
    LookaheadTrailingNames trailing;
    trailing.inspectRE(re);
    std::vector<std::string> externalList;
    for (const auto & e : ctxt.mExternals) {
        auto name = e.first;
        if (localExternals.count(name) == 1) {
            //llvm::errs() << "RE_Kernel - adding external: " << name << "\n";
            auto ext = e.second;
            if (ext.kind == StartIndexed) {
                unsigned blk_ahead = round_up_to_blocksize(ext.offset);
                externalBindings.emplace_back(name, ext.extStream, FixedRate(), LookAhead(blk_ahead));
            } else if (trailing.names.count(name) && (ext.lgthRange.second == 0) && (ext.offset > 0)) {
                // Read ahead by offset positions (see LookaheadTrailingNames).
                externalBindings.emplace_back(name, ext.extStream, FixedRate(), LookAhead(round_up_to_blocksize(ext.offset)));
            } else {
                externalBindings.emplace_back(name, ext.extStream);
            }
        }
    }
    if (ctxt.mCombiningType != RE_CombiningType::None) {
        externalBindings.emplace_back("toCombine", ctxt.mCombiningStream, FixedRate(), Add1());
    }
    if (needsTextInput(ctxt, re)) {
        externalBindings.emplace_back("text", ctxt.mCodeUnitStream);
    }
    return externalBindings;
}

Bindings RE_Kernel::makeOutputBindings(RE_CompilerContext & ctxt, RE * re, StreamSet * results) {
    if (grepOffset(re, ctxt.mIndexStream != nullptr) == 0) {
        return {Binding{"matches", results}};
    }
    return {Binding{"matches", results, FixedRate(), Add1()}};    
}

void RE_Kernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    std::set<std::string> localExternals;
    std::set<std::string> localAlphabets;
    gatherExternals(mRE, localExternals, localAlphabets);
    PabloAST * matchStarts = nullptr;
    PabloAST * matchFollows = nullptr;
    if (mContext.mMatchStarts) {
        matchStarts = pb.createExtract(getInputStreamVar("mStarts"), pb.getInteger(0));
        matchFollows = pb.createExtract(getInputStreamVar("mFollows"), pb.getInteger(0));
    }
    // With a multiplexed context, the code units are its codes (the CCs of mRE).
    // (Not with an index, as the codes are those of characters or clusters of several code units.)
    const cc::Alphabet * const codeUnits = (mContext.mMultiplexed && !mContext.mIndexStream) ? mContext.mMultiplexed
                                                                                            : mContext.mCodeUnitAlphabet;
    RE_Compiler re_compiler(getEntryScope(), matchStarts, matchFollows, codeUnits);
    for (auto & a : mContext.mAlphabets) {
        auto alphaName = a.first->getName();
        if (localAlphabets.count(alphaName) == 1) {
            auto basis = getInputStreamSet(alphaName + "_basis");
            re_compiler.addAlphabet(a.first, basis);
        }
    }
    if (mContext.mIndexStream) {
        PabloAST * idxStrm = pb.createExtract(getInputStreamVar("mIndexing"), pb.getInteger(0));
        re_compiler.setIndexing(&cc::Unicode, idxStrm);
    }
    if (mContext.mTextMask) {
        re_compiler.setTextMask(pb.createExtract(getInputStreamVar("mTextMask"), pb.getInteger(0)));
    }
    for (auto & e : mContext.mExternals) {
        auto name = e.first;
        if (localExternals.count(name) == 1) {
            auto ext = e.second;
            if (ext.kind == ExternalStreamKind::StringClassRep) {
                std::vector<PabloAST *> fse = getInputStreamSet(name);
                if (ext.lgthRange.first > 0) {
                    re_compiler.addStringRep(name, fse[0], ext.lgthRange.first, ext.offset);
                } else {
                    re_compiler.addStringClassRep(name, fse[0], fse[1], fse[2]);
                }
                continue;
            }
            PabloAST * extStrm = pb.createExtract(getInputStreamVar(name), pb.getInteger(0));
            unsigned offset = ext.offset;
            bool fromFirst = false;
            if (ext.kind == ExternalStreamKind::StartIndexed) {
                fromFirst = true;
            }
            re_compiler.addPrecompiled(name, RE_Compiler::ExternalStream(extStrm, offset, ext.lgthRange, fromFirst));
        }
    }
    Var * const final_matches = pb.createVar("final_matches", pb.createZeroes());
    RE_Compiler::Marker matches = re_compiler.compileRE(mRE);
    PabloAST * matchResult = matches.stream();
    //if (matches.offset() != mOffset) {
        //errs() << Printer_RE::PrintRE(mContext.mRE) <<"\n mOffset = " << mOffset << "\n";
        //report_fatal_error("matches.offset() != mOffset");
    //}
    pb.createAssign(final_matches, matchResult);
    Var * const output = pb.createExtract(getOutputStreamVar("matches"), pb.getInteger(0));

    PabloAST * value = nullptr;
    if (mContext.mCombiningType == RE_CombiningType::None) {
        value = final_matches;
    } else {
        PabloAST * toCombine = pb.createExtract(getInputStreamVar("toCombine"), pb.getInteger(0));
        if (mContext.mCombiningType == RE_CombiningType::Exclude) {
            value = pb.createAnd(toCombine, pb.createNot(final_matches), "toCombine");
        } else {
            value = pb.createOr(toCombine, final_matches, "toCombine");
        }
    }
    pb.createAssign(output, value);
}

// Checks a `length`-character (fixed) window at fixed `distance`: basis1
// advanced by distance is XOR'd against basis2 to give a single per-character
// mismatch signal (differ). A match of the whole length-character capture
// requires `length` consecutive 0 bits in differ; OR-ing `length - 1` shifted
// copies of differ collapses that run down to a single 0 bit at the position
// where the whole window matches.
PabloAST * matchDistanceCheck(PabloBuilder & b, unsigned distance, unsigned length, std::vector<PabloAST *> basis1, std::vector<PabloAST *> basis2) {
    PabloAST * differ = b.createZeroes();
    for (unsigned i = 0; i < basis1.size(); i++) {
        PabloAST * advanced = b.createAdvance(basis1[i], distance);
        differ = b.createOr(differ, b.createXor(advanced, basis2[i]));
    }
    PabloAST * match = b.createInFile(b.createNot(differ));
    for (unsigned j = 1; j < length; j++) {
        match = b.createAnd(match, b.createAdvance(match, 1), "dist_match_" + std::to_string(distance) + "_len_" + std::to_string(j+1));
    }
    return match;
}

void FixedDistanceMatchesKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    auto basis = getInputStreamSet("Basis");
    Var * match = pb.createVar("match", pb.createZeroes());
    if (mHasCheckStream) {
        auto ToCheck = getInputStreamSet("ToCheck")[0];
        auto it = pb.createScope();
        pb.createIf(ToCheck, it);
        PabloAST * m = matchDistanceCheck(it, mMatchDistance, mMatchLength, basis, basis);
        it.createAssign(match, it.createAnd(ToCheck, m));
    } else {
        pb.createAssign(match, matchDistanceCheck(pb, mMatchDistance, mMatchLength, basis, basis));
    }
    Var * const MatchVar = getOutputStreamVar("Matches");
    pb.createAssign(pb.createExtract(MatchVar, pb.getInteger(0)), match);
}

FixedDistanceMatchesKernel::FixedDistanceMatchesKernel (LLVMTypeSystemInterface & ts, unsigned distance, unsigned length, StreamSet * Basis, StreamSet * Matches, StreamSet * ToCheck)
: PabloKernel(ts, "Distance_" + std::to_string(distance) + "_len" + std::to_string(length) + "_Matches_" + std::to_string(Basis->getNumElements()) + "x1" + (ToCheck == nullptr ? "" : "_withCheck"),
// inputs
{Binding{"Basis", Basis}},
// output
{Binding{"Matches", Matches}}), mMatchDistance(distance), mMatchLength(length), mHasCheckStream(ToCheck != nullptr) {
    if (mHasCheckStream) {
        mInputStreamSets.push_back({"ToCheck", ToCheck});
    }
}

void CodePointMatchKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    UCD::PropertyObject * propObj = UCD::getPropertyObject(mProperty);
    if (UCD::CodePointPropertyObject * p = dyn_cast<UCD::CodePointPropertyObject>(propObj)) {
        const UCD::UnicodeSet & nullSet = p->GetNullSet();
        std::vector<UCD::UnicodeSet> & xfrm_ccs = p->GetBitTransformSets();
        UTF::UTF_Compiler unicodeCompiler(getInput(0), pb);
        std::vector<Var *> xfrm_vars;
        for (unsigned i = 0; i < xfrm_ccs.size(); i++) {
            xfrm_vars.push_back(pb.createVar("xfrm_cc_" + std::to_string(i), pb.createZeroes()));
        }
        Var * nullVar = nullptr;
        if (!nullSet.empty()) {
            xfrm_ccs.push_back(nullSet);
            nullVar = pb.createVar("null_set", pb.createZeroes());
            xfrm_vars.push_back(nullVar);
        }
        unicodeCompiler.compile(xfrm_vars, xfrm_ccs);
        std::vector<PabloAST *> basis = getInputStreamSet("Basis");
        std::vector<PabloAST *> transformed(basis.size());
        for (unsigned i = 0; i < basis.size(); i++) {
            if (i < xfrm_vars.size()) {
                transformed[i] = pb.createXor(xfrm_vars[i], basis[i]);
            } else {
                transformed[i] = basis[i];
            }
        }
        PabloAST * match;
        bool involution = ((mProperty == UCD::bpb) || (mProperty == UCD::bmg));
        if (involution) {
            match = matchDistanceCheck(pb, mMatchDistance, mMatchLength, transformed, basis);
        } else {
            match = matchDistanceCheck(pb, mMatchDistance, mMatchLength, transformed, transformed);
        }
        if (!nullSet.empty()) {
            match = pb.createAnd(match, pb.createNot(nullVar));
        }
        PabloAST * matches = pb.createInFile(match);
        Var * const MatchVar = getOutputStreamVar("Matches");
        pb.createAssign(pb.createExtract(MatchVar, pb.getInteger(0)), matches);
    } else {
        llvm::report_fatal_error("Expecting codepoint property");
    }
}

CodePointMatchKernel::CodePointMatchKernel (LLVMTypeSystemInterface & ts, UCD::property_t prop, unsigned distance, unsigned length, StreamSet * Basis, StreamSet * Matches)
: PabloKernel(ts, getPropertyEnumName(prop) + "_dist_" + std::to_string(distance) + "_len" + std::to_string(length) + "_Matches_" + std::to_string(Basis->getNumElements()) + "x1" + UTF::kernelAnnotation(),
// inputs
{Binding{"Basis", Basis}},
// output
{Binding{"Matches", Matches}}),
    mMatchDistance(distance),
    mMatchLength(length),
    mProperty(prop) {
}

FixedMatchSpansKernel::FixedMatchSpansKernel(LLVMTypeSystemInterface & ts, unsigned length, unsigned offset, StreamSet * MatchMarks, StreamSet * MatchSpans)
: PabloKernel(ts, "FixedMatchSpansKernel" + std::to_string(MatchMarks->getNumElements()) + "x1_by" + std::to_string(length) + '@' + std::to_string(offset),
// (The lookahead is that of the starts, length + offset - 1: a lookahead
// rounded up to a block lost the spans of the final partial stride in some
// pipelines, e.g. xlit --lines am-am_FONIPA in mixed mode.)
{Binding{"MatchMarks", MatchMarks, FixedRate(1), LookAhead(std::max(length + offset, 2u) - 1)}}, {Binding{"MatchSpans", MatchSpans}}),
mMatchLength(length), mOffset(offset) {
}

void FixedMatchSpansKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * marks = pb.createExtract(getInputStreamVar("MatchMarks"), pb.getInteger(0));
    Var * matchSpansVar = getOutputStreamVar("MatchSpans");
    // (Named for the illustrator: "fms<length>_...".)
    const std::string tag = "fms" + std::to_string(mMatchLength) + "_";
    marks = pb.createAnd(marks, pb.createOnes(), tag + "marks");
    // starts of all the matches
    PabloAST * starts = pb.createLookahead(marks, mMatchLength + mOffset - 1, tag + "starts");
    // now find all consecutive positions within mMatchLength of any start.
    unsigned consecutiveCount = 1;
    PabloAST * consecutive = starts;
    for (unsigned i = 1; i <= mMatchLength/2; i *= 2) {
        consecutiveCount += i;
        consecutive = pb.createOr(consecutive,
                                  pb.createAdvance(consecutive, i),
                                  tag + "consecutive" + std::to_string(consecutiveCount));
    }
    if (consecutiveCount < mMatchLength) {
        consecutive = pb.createOr(consecutive,
                                  pb.createAdvance(consecutive, mMatchLength - consecutiveCount),
                                  tag + "consecutive" + std::to_string(mMatchLength));
    }
    pb.createAssign(pb.createExtract(matchSpansVar, 0), consecutive);
}

void LongestSpan::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * pfxStrm = getInputStreamSet("pfxStrm")[0];
    PabloAST * endBack = getInputStreamSet("endBack")[0];
    PabloAST * matchEnd = getInputStreamSet("matchEnd")[0];
    // (Lookahead reads input streams only.)
    PabloAST * starting = pb.createLookahead(endBack, mPfxOffset);
    if (mAtPrefix) starting = pb.createOr(starting, pb.createLookahead(getInputStreamSet("atPrefix")[0], mPfxOffset));
    PabloAST * pfxStart = pb.createAnd(pb.createLookahead(pfxStrm, mPfxOffset), starting);
    PabloAST * longestEnd = pb.createAnd(matchEnd, pb.createNot(endBack));
    PabloAST * spans = nullptr;
    if (mEndOffset > 0) {
        // An end marked after the match (a lookahead) may coincide with the
        // prefix of the next match: an end shifted back to it is that match's,
        // not a longer one of the match it ends (which cannot consume a prefix
        // character, as the prefix is unique), so the end there is kept.
        longestEnd = pb.createAnd(matchEnd, pb.createNot(pb.createAnd(endBack, pb.createNot(pfxStrm))));
        spans = pb.createIntrinsicCall(pablo::Intrinsic::SpanUpTo, {pfxStart, longestEnd});
    } else {
        spans = pb.createIntrinsicCall(pablo::Intrinsic::InclusiveSpan, {pfxStart, longestEnd});
    }
    writeOutputStreamSet("spans", std::vector<PabloAST*>{spans});
}

static Bindings longestSpanInputs(unsigned pfxOffset, StreamSet * pfxStrm, StreamSet * endBack, StreamSet * matchEnd,
                                  StreamSet * atPrefix) {
    Bindings inputs{Binding{"pfxStrm", pfxStrm, FixedRate(1), LookAhead(pfxOffset)},
                    Binding{"endBack", endBack, FixedRate(1), LookAhead(pfxOffset)},
                    Binding{"matchEnd", matchEnd}};
    if (atPrefix) inputs.emplace_back("atPrefix", atPrefix, FixedRate(1), LookAhead(pfxOffset));
    return inputs;
}

LongestSpan::LongestSpan (LLVMTypeSystemInterface & ts, unsigned pfxOffset, unsigned endOffset, 
    StreamSet * pfxStrm, StreamSet * endBack, StreamSet * matchEnd, StreamSet * spans, StreamSet * atPrefix)
: PabloKernel(ts, "LongestSpan_" + std::to_string(pfxOffset) + ":" + std::to_string(endOffset) + (atPrefix ? ":atPrefix" : ""),
// inputs
longestSpanInputs(pfxOffset, pfxStrm, endBack, matchEnd, atPrefix),
// output
{Binding{"spans", spans}}), mPfxOffset(pfxOffset),  mEndOffset(endOffset), mAtPrefix(atPrefix != nullptr) {

}

static Bindings starLookaheadInputs(StreamSet * B, StreamSet * breaks, unsigned lookahead) {
    Bindings inputs;
    inputs.emplace_back("B", B, FixedRate(1), LookAhead(lookahead));
    if (breaks) {
        inputs.emplace_back("breaks", breaks, FixedRate(1), LookAhead(lookahead));
    }
    return inputs;
}

StarLookaheadIndex::StarLookaheadIndex(LLVMTypeSystemInterface & ts, StreamSet * B, StreamSet * breaks, StreamSet * index)
: PabloKernel(ts, std::string("StarLookaheadIndex") + (breaks ? "_br" : ""),
              starLookaheadInputs(B, breaks, 0), {Binding{"index", index}}),
  mHasBreaks(breaks != nullptr) {
}

void StarLookaheadIndex::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * Bp = getInputStreamSet("B")[0];
    if (mHasBreaks) {
        Bp = pb.createAnd(Bp, pb.createNot(getInputStreamSet("breaks")[0]));
    }
    PabloAST * runStarts = pb.createAnd(Bp, pb.createNot(pb.createAdvance(Bp, 1)));
    PabloAST * index = pb.createOr(pb.createNot(Bp), runStarts);
    writeOutputStreamSet("index", std::vector<PabloAST *>{index});
}

static std::string stringClassSignature(const std::vector<std::vector<re::CC *>> & strings, StreamSet * basis,
                                        const StringGuards & guards = {}) {
    std::string sig;
    raw_string_ostream out(sig);
    out << basis->getNumElements();
    for (size_t i = 0; i < strings.size(); ++i) {
        out << "|";
        for (re::CC * cc : strings[i]) out << cc->canonicalName() << ";";
        if (i < guards.size()) {
            for (const auto & guard : guards[i]) {
                out << "!";
                for (re::CC * cc : guard) out << cc->canonicalName() << ";";
            }
        }
    }
    out.flush();
    return sig;
}

StringClassShape::StringClassShape(const std::vector<std::vector<re::CC *>> & strings, const StringGuards & stringGuards) {
    std::map<std::string, unsigned> guardIndex;
    std::map<std::pair<size_t, std::vector<unsigned>>, unsigned> groupIndex;
    for (size_t i = 0; i < strings.size(); ++i) {
        std::vector<unsigned> g;
        if (i < stringGuards.size()) {
            for (const auto & guard : stringGuards[i]) {
                std::string key;
                for (re::CC * cc : guard) key += cc->canonicalName() + ";";
                const auto f = guardIndex.emplace(key, static_cast<unsigned>(guards.size()));
                if (f.second) guards.push_back(guard);
                g.push_back(f.first->second);
            }
        }
        std::sort(g.begin(), g.end());
        g.erase(std::unique(g.begin(), g.end()), g.end());
        const auto f = groupIndex.emplace(std::make_pair(strings[i].size(), g), static_cast<unsigned>(groups.size()));
        if (f.second) groups.push_back(Group{static_cast<unsigned>(strings[i].size()), std::move(g)});
        groupOf.push_back(f.first->second);
    }
}

unsigned StringClassShape::lookahead() const {
    size_t la = 0;
    for (const Group & g : groups) {
        size_t guard = 0;
        for (unsigned k : g.guards) guard = std::max(guard, guards[k].size());
        la = std::max(la, g.length - 1 + guard);
    }
    return static_cast<unsigned>(la);
}

std::string StringClassShape::name() const {
    std::string s;
    for (const Group & g : groups) {
        s += "_" + std::to_string(g.length);
        for (unsigned k : g.guards) s += "n" + std::to_string(k);
    }
    for (const auto & g : guards) s += "_g" + std::to_string(g.size());
    return s;
}

static std::string stringClassEndsSignature(const std::vector<std::vector<re::CC *>> & strings, StreamSet * basis,
                                            const StringGuards & guards, bool follows, bool textMask) {
    return stringClassSignature(strings, basis, guards) + (follows ? "_f" : "") + (textMask ? "_m" : "")
            + "_gap" + std::to_string(IfInsertionGap);
}

StringClassEnds::StringClassEnds(LLVMTypeSystemInterface & ts, std::vector<std::vector<re::CC *>> strings,
                                 StreamSet * basis, StreamSet * ends, StreamSet * follows,
                                 StringGuards guards, StreamSet * textMask)
: PabloKernel(ts, "StringClassEnds_" + Kernel::getStringHash(stringClassEndsSignature(strings, basis, guards, follows, textMask)),
              [&] {
                  Bindings inputs;
                  inputs.emplace_back("basis", basis);
                  if (follows) inputs.emplace_back("follows", follows);
                  if (textMask) inputs.emplace_back("textMask", textMask);
                  return inputs;
              }(),
              {Binding{"ends", ends}}),
  mStrings(std::move(strings)),
  mGuards(std::move(guards)),
  mHasFollows(follows != nullptr),
  mHasTextMask(textMask != nullptr),
  mSignature(stringClassEndsSignature(mStrings, basis, mGuards, mHasFollows, mHasTextMask)) {
}

void StringClassEnds::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    cc::Parabix_CC_Compiler ccc(getInputStreamSet("basis"));
    const StringClassShape shape(mStrings, mGuards);
    // The positions that an occurrence may cover.
    PabloAST * matchable = mHasTextMask ? getInputStreamSet("textMask")[0] : nullptr;
    if (mHasFollows) {
        PabloAST * const free = pb.createNot(getInputStreamSet("follows")[0]);
        matchable = matchable ? pb.createAnd(matchable, free) : free;
    }
    auto charClass = [&](re::CC * cc, PabloBuilder & b) {
        PabloAST * const c = ccc.compileCC(cc, b);
        return matchable ? b.createAnd(c, matchable) : c;
    };
    // The characters after the first IfInsertionGap of a string are matched
    // only where a match of those is pending, as in the RE compiler; their
    // classes are computed there, other than those of several strings.
    const size_t gap = std::max(IfInsertionGap, 1);
    std::vector<const std::vector<re::CC *> *> sequences;
    for (const auto & s : mStrings) sequences.push_back(&s);
    for (const auto & g : shape.guards) sequences.push_back(&g);
    std::map<std::string, std::pair<re::CC *, std::set<size_t>>> users;
    for (size_t i = 0; i < sequences.size(); ++i) {
        for (size_t k = gap; k < sequences[i]->size(); ++k) {
            re::CC * const cc = (*sequences[i])[k];
            auto & u = users[cc->canonicalName()];
            u.first = cc;
            u.second.insert(i);
        }
    }
    for (const auto & u : users) {
        if (u.second.second.size() > 1) charClass(u.second.first, pb);
    }
    std::function<PabloAST *(const std::vector<re::CC *> &, size_t, PabloAST *, PabloBuilder &)> match =
    [&](const std::vector<re::CC *> & str, size_t k, PabloAST * m, PabloBuilder & b) -> PabloAST * {
        for (const size_t end = std::min(k + gap, str.size()); k < end; ++k) {
            PabloAST * const c = charClass(str[k], b);
            m = m ? b.createAnd(b.createAdvance(m, 1), c) : c;
        }
        if (k == str.size()) return m;
        Var * const rest = b.createVar("rest", b.createZeroes());
        auto nested = b.createScope();
        nested.createAssign(rest, match(str, k, m, nested));
        b.createIf(m, nested);
        return rest;
    };
    std::vector<PabloAST *> ends(shape.streams(), pb.createZeroes());
    for (size_t i = 0; i < sequences.size(); ++i) {
        const size_t out = (i < mStrings.size()) ? shape.groupOf[i] : (shape.groups.size() + i - mStrings.size());
        ends[out] = pb.createOr(ends[out], match(*sequences[i], 0, nullptr, pb));
    }
    for (PabloAST * & e : ends) e = pb.createInFile(e);
    writeOutputStreamSet("ends", ends);
}

StringClassSpans::StringClassSpans(LLVMTypeSystemInterface & ts, StringClassShape shape, StreamSet * ends,
                                   StreamSet * fillStartsEnds)
: PabloKernel(ts, "StringClassSpans" + shape.name(),
              {Binding{"ends", ends, FixedRate(1), LookAhead(shape.lookahead())}},
              {Binding{"fillStartsEnds", fillStartsEnds}}),
  mShape(std::move(shape)) {
}

void StringClassSpans::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    const std::vector<PabloAST *> streams = getInputStreamSet("ends");
    auto ahead = [&](unsigned stream, unsigned n) -> PabloAST * {
        return (n == 0) ? streams[stream] : pb.createLookahead(streams[stream], n);
    };
    const unsigned groups = static_cast<unsigned>(mShape.groups.size());
    PabloAST * fill = pb.createZeroes();
    PabloAST * starts = pb.createZeroes();
    PabloAST * ends = pb.createZeroes();
    for (unsigned i = 0; i < groups; ++i) {
        const auto & g = mShape.groups[i];
        PabloAST * s = ahead(i, g.length - 1);
        PabloAST * e = streams[i];
        // Not where a guard ends after the end, by its length.
        for (unsigned k : g.guards) {
            const unsigned n = static_cast<unsigned>(mShape.guards[k].size());
            s = pb.createAnd(s, pb.createNot(ahead(groups + k, g.length - 1 + n)));
            e = pb.createAnd(e, pb.createNot(ahead(groups + k, n)));
        }
        fill = pb.createOr(fill, (g.length == 1) ? e : pb.createIntrinsicCall(pablo::Intrinsic::InclusiveSpan, {s, e}));
        starts = pb.createOr(starts, s);
        ends = pb.createOr(ends, e);
    }
    writeOutputStreamSet("fillStartsEnds", std::vector<PabloAST *>{fill, starts, ends});
}

// The fill, starts and ends of a string class (see StringClassEnds).
static StreamSet * stringClassFillStartsEnds(PipelineBuilder & P, std::vector<std::vector<re::CC *>> strings,
                                             StreamSet * basis, StreamSet * follows = nullptr,
                                             StringGuards guards = {}, StreamSet * textMask = nullptr) {
    StringClassShape shape(strings, guards);
    StreamSet * const ends = P.CreateStreamSet(shape.streams());
    P.CreateKernelCall<StringClassEnds>(std::move(strings), basis, ends, follows, std::move(guards), textMask);
    StreamSet * const fillStartsEnds = P.CreateStreamSet(3);
    P.CreateKernelCall<StringClassSpans>(std::move(shape), ends, fillStartsEnds);
    return fillStartsEnds;
}

StringClassStarIndex::StringClassStarIndex(LLVMTypeSystemInterface & ts, StreamSet * fillStartsEnds, StreamSet * H,
                                           StreamSet * breaks, StreamSet * index, StreamSet * good)
: PabloKernel(ts, std::string("StringClassStarIndex") + (breaks ? "_br" : ""),
              [&] {
                  Bindings inputs;
                  inputs.emplace_back("fillStartsEnds", fillStartsEnds);
                  inputs.emplace_back("H", H);
                  if (breaks) inputs.emplace_back("breaks", breaks);
                  return inputs;
              }(),
              {Binding{"index", index}, Binding{"good", good}}),
  mHasBreaks(breaks != nullptr) {
}

void StringClassStarIndex::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    const std::vector<PabloAST *> fse = getInputStreamSet("fillStartsEnds");
    PabloAST * const H = getInputStreamSet("H")[0];
    PabloAST * good = pb.createAnd(H, pb.createAdvance(fse[2], 1));
    PabloAST * fill = fse[0];
    if (mHasBreaks) {
        fill = pb.createAnd(fill, pb.createNot(getInputStreamSet("breaks")[0]));
    }
    // The first position of each run of fill is an index position (so that a
    // run at the beginning of the text has one).
    PabloAST * runStarts = pb.createAnd(fill, pb.createNot(pb.createAdvance(fill, 1)));
    PabloAST * index = pb.createOr(pb.createOr(good, pb.createNot(fill)), runStarts);
    writeOutputStreamSet("index", std::vector<PabloAST *>{index});
    writeOutputStreamSet("good", std::vector<PabloAST *>{good});
}

StringClassStarSpans::StringClassStarSpans(LLVMTypeSystemInterface & ts, unsigned lb, StreamSet * fillStartsEnds,
                                           StreamSet * H, StreamSet * index, StreamSet * goodNext, StreamSet * result)
: PabloKernel(ts, "StringClassStarSpans" + std::to_string(lb),
              {Binding{"fillStartsEnds", fillStartsEnds}, Binding{"H", H},
               Binding{"index", index}, Binding{"goodNext", goodNext}},
              {Binding{"result", result}}),
  mLB(lb) {
}

void StringClassStarSpans::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    const std::vector<PabloAST *> fse = getInputStreamSet("fillStartsEnds");
    PabloAST * const H = getInputStreamSet("H")[0];
    PabloAST * const index = getInputStreamSet("index")[0];
    PabloAST * const goodNext = getInputStreamSet("goodNext")[0];
    // Each position whose next index position (strictly after it) is good:
    // an index position marked by goodNext, and the positions after it up
    // to the next index position.
    PabloAST * const notIndex = pb.createNot(index);
    PabloAST * following = pb.createMatchStar(pb.createAdvance(goodNext, 1), notIndex);
    PabloAST * spans = pb.createOr(goodNext, pb.createAnd(following, notIndex));
    PabloAST * result = pb.createAnd(spans, fse[1]);
    if (mLB == 0) {
        result = pb.createOr(result, H);
    }
    writeOutputStreamSet("result", std::vector<PabloAST *>{result});
}

static std::string chainAssertionEndName(const std::vector<bool> & negated, bool follows, bool rest) {
    std::string name = "ChainAssertionEnd_";
    for (bool n : negated) name += n ? 'n' : 'p';
    return name + (follows ? "_f" : "") + (rest ? "_h" : "");
}

EndOfTextMark::EndOfTextMark(LLVMTypeSystemInterface & ts, StreamSet * source, StreamSet * mark)
: PabloKernel(ts, "EndOfTextMark" + std::to_string(source->getNumElements()) + "x" + std::to_string(source->getFieldWidth()),
              {Binding{"source", source}},
              {Binding{"mark", mark, FixedRate(), Add1()}}) {
}

void EndOfTextMark::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    // The position after the last code unit (that of an empty text too, which
    // an advance of the ones would not mark).
    writeOutputStreamSet("mark", std::vector<PabloAST *>{pb.createAtEOF(pb.createOnes())});
}

ExtendByOne::ExtendByOne(LLVMTypeSystemInterface & ts, StreamSet * source, StreamSet * extended)
: PabloKernel(ts, "ExtendByOne" + std::to_string(source->getNumElements()) + "x1",
              {Binding{"source", source}},
              {Binding{"extended", extended, FixedRate(), Add1()}}) {
}

void ExtendByOne::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const inText = pb.createNot(pb.createAtEOF(pb.createOnes()));
    std::vector<PabloAST *> extended;
    for (PabloAST * strm : getInputStreamSet("source")) extended.push_back(pb.createAnd(strm, inText));
    writeOutputStreamSet("extended", extended);
}

StartOfTextMark::StartOfTextMark(LLVMTypeSystemInterface & ts, StreamSet * source, StreamSet * mark)
: PabloKernel(ts, "StartOfTextMark" + std::to_string(source->getNumElements()) + "x" + std::to_string(source->getFieldWidth()),
              {Binding{"source", source}},
              {Binding{"mark", mark}}) {
}

void StartOfTextMark::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    writeOutputStreamSet("mark", std::vector<PabloAST *>{pb.createNot(pb.createAdvance(pb.createOnes(), 1))});
}

ChainAssertionEnd::ChainAssertionEnd(LLVMTypeSystemInterface & ts, std::vector<StreamSet *> classes,
                                     std::vector<bool> negated, StreamSet * follows, StreamSet * Hrest, StreamSet * H)
: PabloKernel(ts, chainAssertionEndName(negated, follows != nullptr, Hrest != nullptr),
              [&] {
                  Bindings inputs;
                  for (unsigned i = 0; i < classes.size(); ++i) {
                      inputs.emplace_back("Y" + std::to_string(i), classes[i]);
                  }
                  if (follows) inputs.emplace_back("follows", follows);
                  if (Hrest) inputs.emplace_back("Hrest", Hrest);
                  return inputs;
              }(),
              {Binding{"H", H}}),
  mNegated(std::move(negated)), mHasFollows(follows != nullptr), mHasRest(Hrest != nullptr) {
}

void ChainAssertionEnd::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * H = pb.createOnes();
    bool allNegated = true;
    for (unsigned i = 0; i < mNegated.size(); ++i) {
        PabloAST * Y = getInputStreamSet("Y" + std::to_string(i))[0];
        H = pb.createAnd(H, mNegated[i] ? pb.createNot(Y) : Y);
        allNegated &= mNegated[i];
    }
    if (mHasFollows) {
        PabloAST * const follows = getInputStreamSet("follows")[0];
        H = allNegated ? pb.createOr(H, follows) : pb.createAnd(H, pb.createNot(follows));
    }
    if (mHasRest) {
        //  Within the chain: the rest must also hold at the position.
        H = pb.createAnd(H, getInputStreamSet("Hrest")[0]);
    }
    writeOutputStreamSet("H", std::vector<PabloAST *>{H});
}

static std::string chainCoverageName(const std::vector<ChainCoverage::Step> & steps,
                                     const std::vector<ChainCoverage::Final> & finals, bool follows) {
    std::string name = "ChainCoverage_";
    for (const auto & st : steps) {
        name += st.kind + std::to_string(st.n);
        for (unsigned len : st.lengths) name += "-" + std::to_string(len);
        name += std::string(st.Hnext ? "h" : "") + "_";
    }
    if (!finals.empty()) {
        name += "final";
        for (const auto & f : finals) name += f.kind;
    }
    return name + (follows ? "_f" : "");
}

ChainCoverage::ChainCoverage(LLVMTypeSystemInterface & ts, StreamSet * starts, std::vector<Step> steps,
                             std::vector<Final> finals, StreamSet * follows, StreamSet * coverage)
: PabloKernel(ts, chainCoverageName(steps, finals, follows != nullptr),
              [&] {
                  Bindings inputs;
                  inputs.emplace_back("starts", starts);
                  for (unsigned i = 0; i < steps.size(); ++i) {
                      const std::string k = std::to_string(i);
                      const Step & st = steps[i];
                      if (st.Hnext) inputs.emplace_back("H" + k, st.Hnext);
                      if (st.kind == 's') inputs.emplace_back("cls" + k, st.cls);
                      if (st.kind == 'c') {
                          inputs.emplace_back("fse" + k, st.fse);
                          inputs.emplace_back("index" + k, st.index);
                          inputs.emplace_back("goodNext" + k, st.goodNext);
                      }
                      if (st.kind == 'm') {
                          for (unsigned j = 0; j < st.classStarts.size(); ++j) {
                              inputs.emplace_back("S" + k + "_" + std::to_string(j), st.classStarts[j]);
                          }
                      }
                  }
                  for (unsigned i = 0; i < finals.size(); ++i) {
                      inputs.emplace_back("final" + std::to_string(i), finals[i].strm);
                  }
                  if (follows) inputs.emplace_back("follows", follows);
                  return inputs;
              }(),
              {Binding{"coverage", coverage}}),
  mSteps(std::move(steps)), mFinals(std::move(finals)), mHasFollows(follows != nullptr) {
}

void ChainCoverage::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const notFollow = mHasFollows ? pb.createNot(getInputStreamSet("follows")[0]) : pb.createOnes();
    PabloAST * E = getInputStreamSet("starts")[0];    // the entries of the current segment
    PabloAST * cover = pb.createZeroes();
    for (unsigned i = 0; i < mSteps.size(); ++i) {
        const std::string k = std::to_string(i);
        const Step & st = mSteps[i];
        PabloAST * const H = st.Hnext ? getInputStreamSet("H" + k)[0] : nullptr;
        if (st.kind == 'f') {
            PabloAST * shifted = E;
            for (unsigned j = 0; j < st.n; ++j) {
                cover = pb.createOr(cover, shifted);
                shifted = pb.createAdvance(shifted, 1);
            }
            E = H ? pb.createAnd(shifted, H) : shifted;
        } else if (st.kind == 'm') {
            // Each length class from its own entries (where it begins on the
            // way to a complete match).
            PabloAST * next = pb.createZeroes();
            for (unsigned j = 0; j < st.lengths.size(); ++j) {
                PabloAST * shifted = pb.createAnd(E, getInputStreamSet("S" + k + "_" + std::to_string(j))[0]);
                for (unsigned m = 0; m < st.lengths[j]; ++m) {
                    cover = pb.createOr(cover, shifted);
                    shifted = pb.createAdvance(shifted, 1);
                }
                next = pb.createOr(next, shifted);
            }
            E = next;
        } else if (st.kind == 's') {
            PabloAST * const B = pb.createAnd(getInputStreamSet("cls" + k)[0], notFollow);
            PabloAST * const reach = pb.createMatchStar(E, B);
            cover = pb.createOr(cover, pb.createAnd(reach, B));
            E = pb.createAnd(reach, pb.createNot(B));
            if (H) E = pb.createAnd(E, H);
        } else if (st.kind == 'c') {
            const std::vector<PabloAST *> fse = getInputStreamSet("fse" + k);
            PabloAST * const fill = pb.createAnd(fse[0], notFollow);
            PabloAST * const reach = pb.createMatchStar(pb.createAnd(E, fse[1]), fill);
            // The positions with an end of an occurrence followed by H after
            // them in the run (see StringClassStarSpans).
            PabloAST * const notIndex = pb.createNot(getInputStreamSet("index" + k)[0]);
            PabloAST * const goodNext = getInputStreamSet("goodNext" + k)[0];
            PabloAST * const following = pb.createMatchStar(pb.createAdvance(goodNext, 1), notIndex);
            PabloAST * const beforeGood = pb.createOr(goodNext, pb.createAnd(following, notIndex));
            cover = pb.createOr(cover, pb.createAnd(pb.createAnd(reach, fill), beforeGood));
            PabloAST * next = pb.createAnd(reach, pb.createAdvance(fse[2], 1));
            if (st.n == 0) next = pb.createOr(next, E);
            E = H ? pb.createAnd(next, H) : next;
        }
        // 'z': zero-width, the entries are unchanged.
    }
    // The final stars: each covers its runs from the entries, and every
    // position it reaches is an entry of the next.
    for (unsigned i = 0; i < mFinals.size(); ++i) {
        const std::string name = "final" + std::to_string(i);
        if (mFinals[i].kind == 's') {
            PabloAST * const B = pb.createAnd(getInputStreamSet(name)[0], notFollow);
            PabloAST * const reach = pb.createMatchStar(E, B);
            cover = pb.createOr(cover, pb.createAnd(reach, B));
            E = reach;
        } else {
            const std::vector<PabloAST *> fse = getInputStreamSet(name);
            PabloAST * const fill = pb.createAnd(fse[0], notFollow);
            PabloAST * const reach = pb.createMatchStar(pb.createAnd(E, fse[1]), fill);
            cover = pb.createOr(cover, pb.createAnd(reach, fill));
            E = pb.createOr(E, pb.createAnd(reach, pb.createAdvance(fse[2], 1)));
        }
    }
    writeOutputStreamSet("coverage", std::vector<PabloAST *>{cover});
}

CharClassFillStartsEnds::CharClassFillStartsEnds(LLVMTypeSystemInterface & ts, StreamSet * X, StreamSet * follows,
                                                 StreamSet * fillStartsEnds)
: PabloKernel(ts, std::string("CharClassFillStartsEnds") + (follows ? "_f" : ""),
              [&] {
                  Bindings inputs;
                  inputs.emplace_back("X", X);
                  if (follows) inputs.emplace_back("follows", follows);
                  return inputs;
              }(),
              {Binding{"fillStartsEnds", fillStartsEnds}}),
  mHasFollows(follows != nullptr) {
}

void CharClassFillStartsEnds::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * X = getInputStreamSet("X")[0];
    if (mHasFollows) {
        X = pb.createAnd(X, pb.createNot(getInputStreamSet("follows")[0]));
    }
    writeOutputStreamSet("fillStartsEnds", std::vector<PabloAST *>{X, X, X});
}

void MatchedLinesKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    auto matchResults = getInputStreamSet("matchResults");
    PabloAST * lineBreaks = pb.createExtract(getInputStreamVar("lineBreaks"), pb.getInteger(0));
    PabloAST * notLB = pb.createNot(lineBreaks);
    PabloAST * match_follow = pb.createMatchStar(matchResults.back(), notLB);
    Var * const matchedLines = getOutputStreamVar("matchedLines");
    pb.createAssign(pb.createExtract(matchedLines, pb.getInteger(0)), pb.createAnd(match_follow, lineBreaks, "matchedLines"));
}

MatchedLinesKernel::MatchedLinesKernel (LLVMTypeSystemInterface & ts, StreamSet * Matches, StreamSet * LineBreakStream, StreamSet * MatchedLines)
: PabloKernel(ts, "MatchedLines" + std::to_string(Matches->getNumElements()),
// inputs
{Binding{"matchResults", Matches}
,Binding{"lineBreaks", LineBreakStream, FixedRate(), Principal()}},
// output
{Binding{"matchedLines", MatchedLines}}) {

}

StarChainFixedStep::StarChainFixedStep(LLVMTypeSystemInterface & ts, unsigned length, StreamSet * Fends,
                                       StreamSet * H, StreamSet * result)
: PabloKernel(ts, "StarChainFixed" + std::to_string(length) + (H ? "_h" : ""),
              [&] {
                  Bindings inputs;
                  inputs.emplace_back("Fends", Fends, FixedRate(1), LookAhead(length - 1));
                  if (H) {
                      inputs.emplace_back("H", H, FixedRate(1), LookAhead(length));
                  }
                  return inputs;
              }(),
              {Binding{"result", result}}),
  mLength(length), mHasH(H != nullptr) {
}

void StarChainFixedStep::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const Fends = getInputStreamSet("Fends")[0];
    // The starts of F matches, ...
    PabloAST * result = (mLength > 1) ? pb.createLookahead(Fends, mLength - 1) : Fends;
    // ... followed immediately by a position of H.
    if (mHasH) {
        result = pb.createAnd(result, pb.createLookahead(getInputStreamSet("H")[0], mLength));
    }
    writeOutputStreamSet("result", std::vector<PabloAST *>{result});
}

StarLookaheadSpans::StarLookaheadSpans(LLVMTypeSystemInterface & ts, unsigned lb, StreamSet * B, StreamSet * breaks,
                                       StreamSet * runStarts, StreamSet * Cstarts, StreamSet * spans)
: PabloKernel(ts, "StarLookaheadSpans" + std::to_string(lb) + (breaks ? "_br" : ""),
              [&] {
                  Bindings inputs = starLookaheadInputs(B, breaks, lb);
                  inputs.emplace_back("runStarts", runStarts);
                  inputs.emplace_back("Cstarts", Cstarts);
                  return inputs;
              }(),
              {Binding{"spans", spans}}),
  mLB(lb), mHasBreaks(breaks != nullptr) {
}

void StarLookaheadSpans::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const B = getInputStreamSet("B")[0];
    PabloAST * const breaks = mHasBreaks ? getInputStreamSet("breaks")[0] : nullptr;
    // B' at the position i characters ahead.
    auto Bp = [&](unsigned i) -> PabloAST * {
        PabloAST * b = (i == 0) ? B : pb.createLookahead(B, i);
        if (breaks) {
            PabloAST * br = (i == 0) ? breaks : pb.createLookahead(breaks, i);
            b = pb.createAnd(b, pb.createNot(br));
        }
        return b;
    };
    PabloAST * const B0 = Bp(0);
    PabloAST * const Cstarts = getInputStreamSet("Cstarts")[0];
    // Keep only shifted C starts that reached the start of a run of B'.
    PabloAST * runStarts = pb.createAnd(getInputStreamSet("runStarts")[0],
                                        pb.createAnd(B0, pb.createNot(pb.createAdvance(B0, 1))));
    // From each run start through the following C start, and each C start itself.
    PabloAST * spans = pb.createOr(pb.createMatchStar(runStarts, B0), Cstarts);
    for (unsigned i = 0; i < mLB; ++i) {
        spans = pb.createAnd(spans, Bp(i));
    }
    writeOutputStreamSet("spans", std::vector<PabloAST *>{spans});
}




// In byte mode, a variable-length lookahead is compiled by the unique prefix
// method on UTF-8 code units, which can fail where it succeeds on characters
// (e.g. the prefix [éÉ] is an alternation of code unit sequences).  The length
// is that in code units, as LookAheadNamer measures it there: a body of a fixed
// number of characters, such as (?:ab|éx){3}, may have several.
struct ByteModeLookaheads : public RE_Validator {
    ByteModeLookaheads() : RE_Validator("ByteModeLookaheads") {}

    bool validateAssertion(const Assertion * a) override {
        if (a->getKind() == Assertion::Kind::LookAhead) {
            const auto range = getLengthRange(a->getAsserted(), &cc::UTF8);
            // (A prefix unique before a bounded suffix also gives the starts
            // in code units, see LookAheadNamer.)
            unsigned prefixEnd, suffixStart;
            if ((range.first != range.second) && !hasUniquePrefix(toUTF8(a->getAsserted())) &&
                    !parsePrefixBeforeSuffix(toUTF8(a->getAsserted()), &cc::UTF8, false, true, prefixEnd, suffixStart)) {
                return false;
            }
        }
        return validate(a->getAsserted());
    }
};

// The steps of a lookahead chain matched on the code units in the UTF-8
// indexed mode (see codeUnitChainStarts), from the left: a star of a class
// (lb 0; a lower bound is that many character steps before it), a star of a
// class not disjoint from the rest (a string class of one-character strings,
// lb <= 1), a character of a class, the end of the text, or one-character
// lookaheads.
struct CodeUnitChainStep {
    enum class Kind {Star, StringStar, Character, End, Assertions} kind;
    CC * cc = nullptr;
    int lb = 0;     // StringStar
    // Assertions: one-character lookaheads (?=Y) or (?!Y), all holding at the
    // first code unit of the next character (see ChainAssertionEnd).
    std::vector<std::pair<CC *, bool>> assertions = {};     // (Y, negated)
};

namespace {
// Whether an RE has a boundary property (\b{g}, \b{w}, ...).
struct BoundaryFinder final : public RE_Inspector {
    BoundaryFinder() : RE_Inspector(NameProcessingMode::ProcessDefinition, InspectionMode::IgnoreNonUnique) {}
    void inspectPropertyExpression(PropertyExpression * pe) override {
        if (pe->getKind() == PropertyExpression::Kind::Boundary) mFound = true;
    }
    bool mFound = false;
};

bool hasBoundary(RE * re) {
    BoundaryFinder finder;
    finder.inspectRE(re);
    return finder.mFound;
}

// Whether a lookahead needs one position per character: one of more than one
// character whose asserted RE has several UTF-8 lengths, or one with a
// boundary (as of a character followed by a boundary, a(?=b\b{g}), or any
// lookahead in grapheme mode).  units: the code units of the indexed mode, UTF-8 or
// the characters of grapheme clusters.
bool needsCharacterPositions(Assertion * a, const cc::Alphabet * units = &cc::UTF8) {
    RE * const asserted = a->getAsserted();
    if (getLengthRange(asserted, &cc::Unicode).second > 1) {
        const auto lengths = getLengthRange(asserted, units);
        if (lengths.first != lengths.second) return true;
    }
    return hasBoundary(asserted);
}

// The classes of a fixed segment of a chain: a sequence of classes, of its
// length, or false.
static bool fixedClasses(RE * re, std::vector<CC *> & classes) {
    if (Seq * const seq = dyn_cast<Seq>(re)) {
        for (RE * e : *seq) if (!fixedClasses(e, classes)) return false;
        return true;
    }
    if (Name * const n = dyn_cast<Name>(re)) {
        if (n->getDefinition() && fixedClasses(n->getDefinition(), classes)) return true;
    }
    if (Rep * const rep = dyn_cast<Rep>(re)) {
        if ((rep->getLB() != rep->getUB()) || (rep->getLB() > 8)) return false;
        for (int i = 0; i < rep->getLB(); ++i) if (!fixedClasses(rep->getRE(), classes)) return false;
        return true;
    }
    // (A class as an Any, an alternation, a difference or an intersection of
    // classes, as written.)
    CC * const cc = isa<Name>(re) ? nullptr : resolveCharClass(re);
    if ((cc == nullptr) || !cc::isCharacterAlphabet(cc->getAlphabet())) return false;
    classes.push_back(cc);
    return true;
}

// Whether the body of a lookahead is a chain (parseLookaheadChain) of stars
// of classes (or of one-character strings), sequences of classes and the end
// of the text, matched on the code units, as the steps: a run of characters
// of a class is a run of their code units, and a character is matched at its
// last code unit, with the rest of the chain at the next (see
// codeUnitChainStarts).
static bool parseCodeUnitChain(RE * body, std::vector<CodeUnitChainStep> & steps) {
    std::vector<LookaheadSegment> segments;
    if (!parseLookaheadChain(body, &cc::Unicode, segments, false)) return false;
    steps.clear();
    using Kind = CodeUnitChainStep::Kind;
    for (const LookaheadSegment & seg : segments) {
        if (!seg.lengths.empty()) return false;
        if (seg.assertion) {
            CodeUnitChainStep step{Kind::Assertions};
            for (Assertion * la : seg.assertions) {
                std::vector<CC *> classes;
                if (!fixedClasses(la->getAsserted(), classes) || (classes.size() != 1)) return false;
                step.assertions.emplace_back(classes[0], la->getSense() == Assertion::Sense::Negative);
            }
            steps.push_back(std::move(step));
        } else if (seg.end) {
            steps.push_back({Kind::End});
        } else if (seg.star) {
            if ((seg.cc == nullptr) || !cc::isCharacterAlphabet(seg.cc->getAlphabet()) || !seg.guards.empty()) return false;
            if (seg.strings.empty()) {
                if (seg.lb > 4) return false;
                for (int i = 0; i < seg.lb; ++i) steps.push_back({Kind::Character, seg.cc});
                steps.push_back({Kind::Star, seg.cc});
            } else {
                for (const auto & str : seg.strings) if (str.size() != 1) return false;
                if (seg.lb > 1) return false;
                steps.push_back({Kind::StringStar, seg.cc, seg.lb});
            }
        } else {
            // (A fixed segment may end with End, see parseLookaheadChain.)
            RE * fixed = seg.re;
            bool end = false;
            if (Seq * const seq = dyn_cast<Seq>(fixed)) {
                if (!seq->empty() && isa<End>(seq->back())) {
                    fixed = makeSeq(seq->begin(), seq->end() - 1);
                    end = true;
                }
            }
            std::vector<CC *> classes;
            if (!fixedClasses(fixed, classes) || (static_cast<int>(classes.size()) != seg.length)) return false;
            for (CC * cc : classes) steps.push_back({Kind::Character, cc});
            if (end) steps.push_back({Kind::End});
        }
    }
    return !steps.empty();
}

// Whether a lookahead that needs one position per character is matched on
// the code units in the UTF-8 indexed mode (see parseCodeUnitChain).
bool codeUnitChainLookahead(Assertion * a, const cc::Alphabet * units = &cc::UTF8) {
    if ((a->getKind() != Assertion::Kind::LookAhead) || !needsCharacterPositions(a, units)) return false;
    std::vector<CodeUnitChainStep> steps;
    return parseCodeUnitChain(a->getAsserted(), steps);
}

// Whether a lookahead that needs one position per character is matched, in
// the UTF-8 indexed mode, by a pipeline of its own (see UnicodeLookaheadNamer).
bool unicodeIndexedLookahead(Assertion * a, const cc::Alphabet * units = &cc::UTF8);

// The lookaheads that the UTF-8 indexed mode does not match: those of more
// than one character whose asserted RE has several UTF-8 lengths.  One of a
// single UTF-8 length is read with Pablo Lookahead over its code units (the
// offset of its external counts them, see compileExternal); one of at most
// one character is compiled inline, stepping along the UTF-8 index.
struct UTF8IndexedLookaheads final : public RE_Inspector {
    UTF8IndexedLookaheads() : RE_Inspector(NameProcessingMode::ProcessDefinition, InspectionMode::IgnoreNonUnique) {}
    void inspectAssertion(Assertion * a) override {
        if ((a->getKind() == Assertion::Kind::LookAhead) && needsCharacterPositions(a)) {
            // Matched on the code units (a chain, see parseCodeUnitChain), or
            // by a pipeline of its own with full Unicode indexing, if it can
            // be (see UnicodeLookaheadNamer), with the lookaheads within it.
            if (codeUnitChainLookahead(a) || unicodeIndexedLookahead(a)) return;
            mFound = true;
        }
        RE_Inspector::inspectAssertion(a);
    }
    // A boundary (\b{g}, \b{w}) is computed by a pipeline of its own, in the
    // positions it needs (see UnicodePropertyLogic): its lookaheads are not
    // those of the RE.
    void inspectPropertyExpression(PropertyExpression * pe) override {
        if (pe->getKind() != PropertyExpression::Kind::Boundary) RE_Inspector::inspectPropertyExpression(pe);
    }
    bool mFound = false;
};

bool hasVariableUTF8Lookahead(RE * re) {
    UTF8IndexedLookaheads inspector;
    inspector.inspectRE(re);
    return inspector.mFound;
}

// Small bounded repetitions written out as alternations (BoundedRepExpander).
RE * expandBoundedReps(RE * re, const cc::Alphabet * lengthAlphabet);
}

namespace {
// Does the RE (including its assertions and the definitions of names) have a
// CC of U+FFFD, the character of each maximal ill-formed subpart of UTF-8
// input with codegen::UTF8ErrorMode::UseReplacementChar?
struct ReplacementCharClasses final : public RE_Inspector {
    ReplacementCharClasses() : RE_Inspector(NameProcessingMode::ProcessDefinition, InspectionMode::IgnoreNonUnique) {}
    void inspectCC(CC * cc) override {
        if ((cc->getAlphabet() == &cc::Unicode) && cc->contains(0xFFFD)) mFound = true;
    }
    void inspectString(re::String * s) override {
        for (const char32_t c : *s) {
            if (c == 0xFFFD) mFound = true;
        }
    }
    bool mFound = false;
};

bool hasReplacementCharClass(RE * re) {
    ReplacementCharClasses classes;
    classes.inspectRE(re);
    return classes.mFound;
}

// Does the RE (including its assertions and the definitions of names) have a
// CC or string with a character beyond ASCII (of more than one UTF-8 code unit)?
struct NonASCIIClasses final : public RE_Inspector {
    NonASCIIClasses() : RE_Inspector(NameProcessingMode::ProcessDefinition, InspectionMode::IgnoreNonUnique) {}
    void inspectCC(CC * cc) override {
        if ((cc->getAlphabet() == &cc::Unicode) && !cc->empty() && (cc->max_codepoint() > 0x7F)) mFound = true;
    }
    void inspectString(re::String * s) override {
        for (const char32_t c : *s) {
            if (c > 0x7F) mFound = true;
        }
    }
    bool mFound = false;
};

bool hasNonASCIIClass(RE * re) {
    NonASCIIClasses classes;
    classes.inspectRE(re);
    return classes.mFound;
}

// Whether ill-formed UTF-8 input is characters U+FFFD (as it is up to the
// first error with Abort), rather than dropped.  (Of no effect where the input
// is well-formed: see RE_ModeOptions::wellFormedInput.)
bool replacedUTF8Errors() {
    return codegen::UTF8Errors != codegen::UTF8ErrorMode::DropBadInput;
}
}

// Whether the starts of the matches of an RE (in UTF-8 code units) are found
// by its unique prefix (see startsStrategy).
static bool byteUniquePrefixStarts(RE * re);
// Whether the starts of the matches of an RE (in UTF-8 code units) are found
// by its filtered repetition (see startsStrategy).
static bool byteFilteredRepetitionStarts(RE * re, bool reversal);
// Whether the starts of the matches of an RE (in UTF-8 code units) are found
// by a prefix unique before a bounded suffix (see startsStrategy).
static bool bytePrefixBeforeSuffixStarts(RE * re);
static bool byteLeadingStarStarts(RE * re, bool reversal);

// Whether some spans of the matches of an RE are partial in byte mode (see
// planMatchSpans).
static bool byteModePartialSpans(RE * re, const RE_ModeOptions & opts);
// Whether the spans of the matches of an RE fail the preconditions of the
// MatchSpans goal in the UTF-8 indexed mode (are partial, or not computed).
static bool utf8IndexedSpanFailures(RE * re, const RE_ModeOptions & opts);
static bool utf8IndexedStartsFailures(RE * re, const RE_ModeOptions & opts);

bool RE_WellFormedInputByDefault = false;

namespace {
// Whether an RE has CCs of UTF-8 code units before the mode passes: the
// octets of the rules of a grammar of octets (see re::inlineGrammarRules).
struct CodeUnitFree : public RE_Validator {
    CodeUnitFree() : RE_Validator("CodeUnitFree") {}
    bool validateCC(const CC * cc) override {return cc->getAlphabet() != &cc::UTF8;}
};
}

static bool hasCodeUnitCC(const RE * re) {
    return !CodeUnitFree().validateRE(re);
}

// Whether the RE, transformed for the UTF-8 code units, with the length alphabet
// given, has a bounded repetition beyond --max-repetition-expansion.
static bool expandsTooFar(RE * re, const cc::Alphabet * lengthAlphabet, const RE_ModeOptions & opts);

// The repetitions of a prepared RE beyond --max-star-height or
// --max-log2-repetition-steps, whatever the mode.
static std::vector<PreconditionFailure> repetitionLimitFailures(RE * re, RE_Goal goal);

// Why the back references of an RE cannot be compared in byte mode: the code units of a
// capture are compared with those at a fixed distance before.  Empty if they can be.
static std::string byteReferenceFailure(RE * re, const RE_ModeOptions & opts);

static const char * const RequiresUnicodeIndexing = "full Unicode indexing is required (by -Unicode-lines, references "
                                                    "in a replacement, or the tool)";

// The mode of an RE, and why byte mode (notByteMode) and the UTF-8 indexed mode
// (notIndexedMode) are not used, if they are not.
static RE_Mode determineMode(RE * re, const RE_ModeOptions & opts, std::string & notByteMode, std::string & notIndexedMode) {
    RE_Mode mode;
    // Ill-formed UTF-8 input dropped (see codegen::UTF8Errors) leaves the
    // characters around it adjacent: only the positions of characters (full
    // Unicode indexing) skip it, not those of code units.
    if (!opts.wellFormedInput && codegen::UTF8Errors == codegen::UTF8ErrorMode::DropBadInput) {
        notByteMode = "ill-formed UTF-8 input is dropped (-UTF8Errors), which needs full Unicode indexing";
        notIndexedMode = notByteMode;
        mode.lengthAlphabet = &cc::Unicode;
        mode.indexAlphabet = &cc::Unicode;
        return mode;
    }
    // Determine the unit of length for the RE.  If the RE involves
    // fixed length UTF-8 sequences only, then UTF-8 can be used
    // for most efficient processing.   Otherwise we must use full
    // Unicode length calculations.
    bool useFixedUTF8 = true;
    auto exclude = [&](const std::string & reason) {
        if (useFixedUTF8) notByteMode = reason;
        useFixedUTF8 = false;
    };
    if (opts.unicodeIndexingOverride) exclude("-UnicodeIndexing is given");
    if (opts.forceUnicodeIndexing) exclude(RequiresUnicodeIndexing);
    if (!validateFixedUTF8(re)) exclude("it has a class of characters of several UTF-8 lengths, a property, "
                                        "a name or `.`");
    if (useFixedUTF8 && hasReference(re)) {
        // (Search and replace with byte mode leaves ill-formed input as it is, which it
        // replaces with Unicode indexing.)
        const std::string failure = (opts.goal == RE_Goal::SearchReplace) ? "it has a back reference, in a search and replace"
                                                                         : byteReferenceFailure(re, opts);
        if (!failure.empty()) exclude(failure);
    }
    // (A repetition of a fixed length in characters may vary in code units.)
    if (useFixedUTF8 && expandsTooFar(re, &cc::UTF8, opts)) {
        exclude("it has a bounded repetition expanded too far on code units");
    }
    // A CC of U+FFFD matches each maximal ill-formed subpart of the input, of
    // 1 to 3 code units.
    if (useFixedUTF8 && !opts.wellFormedInput && replacedUTF8Errors() && hasReplacementCharClass(re)) {
        exclude("it has a class with U+FFFD, which matches ill-formed input of 1 to 3 code units");
    }
    // Byte mode tries every code unit position.  A match that consumes no
    // characters, but is conditioned by lookarounds, could then succeed
    // within a multibyte character.
    if (useFixedUTF8 && (getLengthRange(re, &cc::UTF8).first == 0) && hasAssertion(re)) {
        exclude("it may match the empty string and has an assertion");
    }
    // A lookahead chain (parseLookaheadChain) is compiled with one position
    // per character, which full Unicode indexing provides (its unbounded
    // length already rules out the UTF8-indexed mode).
    if (hasLookaheadChain(re)) {
        exclude("it has a lookahead chain");
    }
    if (useFixedUTF8 && !ByteModeLookaheads().validateRE(re)) {
        exclude("it has a lookahead not matched in byte mode");
    }
    // The starts of the matches (and search and replace) are computed in code
    // units: in byte mode only for alternatives of fixed length or with length
    // classes in UTF-8 code units (shifted back from their ends), or (for the
    // starts) with a unique prefix of fixed length in code units (the ends
    // shifted back to it), a prefix unique before a bounded suffix, or a
    // leading star of ASCII characters before a rest with one of these (see
    // leadingStarStrategy), which match at least one character (an empty match
    // would be found at every byte), and otherwise in the UTF-8 indexed mode
    // where every alternative has a strategy there (see startsStrategy), or
    // with full Unicode indexing.
    const bool codeUnitGoal = (opts.goal == RE_Goal::MatchStarts) || (opts.goal == RE_Goal::SearchReplace);
    if (useFixedUTF8 && codeUnitGoal) {
        std::vector<RE *> alts;
        if (Alt * const alt = dyn_cast<Alt>(re)) {
            alts.assign(alt->begin(), alt->end());
        } else {
            alts.push_back(re);
        }
        // (Checking only: the passes print nothing.)
        QuietREPrinting quiet;
        for (RE * a : alts) {
            const auto range = getLengthRange(a, &cc::UTF8);
            LengthClasses classes;
            if (range.first == 0) {
                exclude("the starts of its matches are needed, and an alternative may match the empty string");
            } else if ((range.first != range.second) &&
                    !lengthClasses(expandBoundedReps(toUTF8(a), &cc::UTF8), &cc::UTF8, LengthClassLimit, classes) &&
                    !((opts.goal == RE_Goal::MatchStarts) && byteUniquePrefixStarts(toUTF8(a))) &&
                    !((opts.goal == RE_Goal::MatchStarts) && bytePrefixBeforeSuffixStarts(toUTF8(a))) &&
                    !((opts.goal == RE_Goal::MatchStarts) && byteLeadingStarStarts(toUTF8(a), opts.reversal)) &&
                    !byteFilteredRepetitionStarts(toUTF8(a), opts.reversal)) {
                exclude("the starts of its matches are needed, and an alternative has no strategy for them "
                        "in code units");
            }
        }
    }
    // Partial spans (where accepted, as for colouring) are computed in code
    // units in byte mode, and may begin or end within a character; in the
    // UTF-8 indexed mode, they are computed in characters and extended to
    // whole characters (CharacterSpans).
    // (Partial spans are accepted only where spans are computed, whatever the
    // goal the RE is prepared for: grep colors the lines of MatchEnds.)
    if (useFixedUTF8 && opts.partialSpans && hasNonASCIIClass(re) &&
            byteModePartialSpans(re, opts)) {
        exclude("its spans are partial, and partial spans in code units may split a character");
    }
    if (useFixedUTF8) {
        mode.lengthAlphabet = &cc::UTF8;
        mode.indexAlphabet = &cc::UTF8;
    } else {
        mode.lengthAlphabet = &cc::Unicode;
        // Determine whether UTF8-indexed or Unicode-indexed streams will
        // be used for regular expression processing.
        // (Boundaries are computed for the UTF-8 index, see
        // UnicodePropertyLogic; lookaheads of one UTF-8 length are read
        // over code units, see UTF8IndexedLookaheads.)
        bool useIndexedUTF8 = true;
        auto excludeIndexed = [&](const char * reason) {
            if (useIndexedUTF8) notIndexedMode = reason;
            useIndexedUTF8 = false;
        };
        if (opts.unicodeBasisOverride) excludeIndexed("-UnicodeBasisMode is given");
        if (opts.forceUnicodeIndexing) excludeIndexed(RequiresUnicodeIndexing);
        if (hasReference(re)) excludeIndexed("it has a back reference");
        if (useIndexedUTF8 && hasVariableUTF8Lookahead(re)) {
            excludeIndexed("it has a lookahead that needs one position per character throughout");
        }
        // The starts of the matches (MatchStarts, SearchReplace) are found in
        // the UTF-8 indexed mode only if every alternative has a forward
        // strategy for them there.
        if (useIndexedUTF8 && codeUnitGoal && utf8IndexedStartsFailures(re, opts)) {
            excludeIndexed("the starts of its matches are needed, and an alternative has no strategy for them there");
        }
        // Where spans are computed (see above), some span algorithms count
        // one position per code unit and do not apply in the UTF-8 indexed
        // mode (prefix-closed extensions, filtered repetitions): it is used
        // only if every span is exact there.
        if (useIndexedUTF8 && ((opts.goal == RE_Goal::MatchSpans) || opts.spansComputed || opts.partialSpans) &&
                utf8IndexedSpanFailures(re, opts)) {
            excludeIndexed("its spans are not exact there");
        }
        if (useIndexedUTF8 && expandsTooFar(re, &cc::Unicode, opts)) {
            excludeIndexed("it has a bounded repetition expanded too far on code units");
        }
        if (useIndexedUTF8) {
            mode.indexAlphabet = &cc::UTF8;
        } else {
            mode.indexAlphabet = &cc::Unicode;
        }
    }
    return mode;
}

// The nesting depth of the repetitions of an RE, and the log2 steps in which nested
// ones are counted in all. A repetition is one that may match its body more than once:
// not X?. The definition of a name, compiled as an external, is counted apart from
// where the name is used (the rules of grammars are inlined by now).
struct RepetitionLimitInspector final : public RE_Inspector {
    enum class Count {Depth, Log2Steps};
    RepetitionLimitInspector(Count count)
    : RE_Inspector(NameProcessingMode::None, InspectionMode::TraverseNonUnique), mCount(count) {}
    // For each limit, the outermost repetition around the nesting furthest beyond it.
    Rep * mTooDeep = nullptr;
    unsigned mDepthFound = 0;
    Rep * mTooManySteps = nullptr;
    unsigned mStepsFound = 0;
protected:
    void inspectRep(Rep * rep) override {
        const unsigned steps = (mCount == Count::Log2Steps) ? log2Steps(rep) : 0;
        if (mDepth == 0) mOuter = rep;
        const bool repeats = (rep->getUB() == Rep::UNBOUNDED_REP) || (rep->getUB() > 1);
        if (repeats) mDepth++;
        mSteps += steps;
        if ((MaxStarHeight != 0) && (mDepth > MaxStarHeight) && (mDepth > mDepthFound)) {
            mTooDeep = mOuter;
            mDepthFound = mDepth;
        }
        if ((MaxLog2RepetitionSteps != 0) && (mSteps > MaxLog2RepetitionSteps) && (mSteps > mStepsFound)) {
            mTooManySteps = mOuter;
            mStepsFound = mSteps;
        }
        RE_Inspector::inspectRep(rep);
        mSteps -= steps;
        if (repeats) mDepth--;
    }
    void inspectName(Name * n) override {
        inspectDefinition(n, n->getDefinition());
    }
    void inspectPropertyExpression(PropertyExpression * pe) override {
        inspectDefinition(pe, pe->getResolvedRE());
    }
private:
    void inspectDefinition(RE * named, RE * defn) {
        if ((defn == nullptr) || !mSeen.insert(named).second) return;
        const auto saved = std::make_tuple(mDepth, mSteps, mOuter);
        mDepth = 0;
        mSteps = 0;
        inspect(defn);
        std::tie(mDepth, mSteps, mOuter) = saved;
    }
    // ceil(log2(bound)) for a repetition counted so, rather than expanded.
    static unsigned log2Steps(Rep * rep) {
        const int bound = (rep->getUB() == Rep::UNBOUNDED_REP) ? rep->getLB() : rep->getUB();
        if (bound <= 2) return 0;
        std::vector<std::string> rejected;
        const RepetitionForm form = repetitionForm(rep->getLB(), rep->getUB(), rep->getRE(), &cc::Unicode, nullptr, rejected);
        if ((form == RepetitionForm::Expansion) || (form == RepetitionForm::ZeroWidth)) return 0;
        unsigned steps = 0;
        while ((uint64_t{1} << steps) < static_cast<uint64_t>(bound)) ++steps;
        return steps;
    }
    const Count mCount;
    unsigned mDepth = 0;
    unsigned mSteps = 0;
    Rep * mOuter = nullptr;
    std::set<RE *> mSeen;
};

static std::vector<PreconditionFailure> repetitionLimitFailures(RE * re, RE_Goal goal) {
    std::vector<PreconditionFailure> failures;
    // (The depth first: to find the form of each repetition, for its steps, takes time
    // that grows with the depth.)
    RepetitionLimitInspector depth(RepetitionLimitInspector::Count::Depth);
    depth.inspectRE(re);
    if (depth.mTooDeep) {
        failures.push_back(PreconditionFailure{goal, depth.mTooDeep,
                           "repetitions are nested " + std::to_string(depth.mDepthFound) + " deep, more than "
                           "--max-star-height=" + std::to_string(MaxStarHeight)});
        return failures;
    }
    RepetitionLimitInspector limits(RepetitionLimitInspector::Count::Log2Steps);
    limits.inspectRE(re);
    if (limits.mTooManySteps) {
        failures.push_back(PreconditionFailure{goal, limits.mTooManySteps,
                           "bounded repetitions are counted in " + std::to_string(limits.mStepsFound) +
                           " log2 steps in all, more than --max-log2-repetition-steps=" +
                           std::to_string(MaxLog2RepetitionSteps)});
    }
    return failures;
}

namespace {
void reportFailures(const std::vector<PreconditionFailure> & failures);
}

static RE_Mode modeOf(RE_ForcedMode m) {
    RE_Mode mode{&cc::Unicode, &cc::Unicode};
    if (m == RE_ForcedMode::Byte) mode.lengthAlphabet = &cc::UTF8;
    if (m != RE_ForcedMode::UnicodeIndexed) mode.indexAlphabet = &cc::UTF8;
    return mode;
}

static const char * forcedModeName(RE_ForcedMode m) {
    switch (m) {
        case RE_ForcedMode::Auto: return "auto";
        case RE_ForcedMode::Byte: return "byte";
        case RE_ForcedMode::UTF8Indexed: return "utf8";
        case RE_ForcedMode::UnicodeIndexed: return "unicode";
    }
    return "";
}

// Why a mode given for an RE (RE_ModeOptions::forcedMode) would match it wrongly,
// with no other precondition to report it; empty if it would not.
static std::string wrongInForcedMode(RE * re, const RE_ModeOptions & opts) {
    if ((opts.forcedMode == RE_ForcedMode::Auto) || (opts.forcedMode == RE_ForcedMode::UnicodeIndexed)) return "";
    if (opts.forceUnicodeIndexing) return RequiresUnicodeIndexing;
    if (!opts.wellFormedInput && codegen::UTF8Errors == codegen::UTF8ErrorMode::DropBadInput) {
        return "ill-formed UTF-8 input is dropped, which needs full Unicode indexing";
    }
    if (opts.forcedMode == RE_ForcedMode::UTF8Indexed) {
        return hasReference(re) ? "a back reference is at a distance in characters" : "";
    }
    if (!validateFixedUTF8(re)) {
        // (An item after such a class is taken to be a code unit after it.)
        return "a class of characters of several UTF-8 lengths, a property, a name or `.` takes one code unit there";
    }
    if (hasPropertyReference(re)) return "a back reference compares a property of characters";
    const bool codeUnitGoal = (opts.goal == RE_Goal::MatchStarts) || (opts.goal == RE_Goal::SearchReplace);
    if ((codeUnitGoal || hasAssertion(re)) && (getLengthRange(re, &cc::UTF8).first == 0)) {
        return "an empty match may be found within a character";
    }
    if (opts.partialSpans && hasNonASCIIClass(re) && byteModePartialSpans(re, opts)) {
        return "partial spans in code units may split a character";
    }
    return "";
}

static std::vector<PreconditionFailure> forcedModeFailures(const PreparedRE & prepared) {
    const std::string wrong = wrongInForcedMode(prepared.re, prepared.options);
    if (wrong.empty()) return {};
    return {PreconditionFailure{prepared.options.goal, prepared.re,
            std::string("--re-mode=") + forcedModeName(prepared.options.forcedMode) + ": " + wrong}};
}

namespace {
// The estimated cost of the modes that can match an RE (see estimateModes).
struct ModeEstimate {
    RE_ForcedMode mode;
    unsigned cost;              // ms of CPU for 1 GB, over the common part of the modes
    std::string items;          // what it is for
};
}
static std::vector<ModeEstimate> estimateModes(RE * re, const RE_ModeOptions & opts, const RE_Mode & first);
static std::string estimateText(const ModeEstimate & e);

// The estimate of the least cost (the lowest mode of these), or null.
static const ModeEstimate * cheapest(const std::vector<ModeEstimate> & estimates) {
    const ModeEstimate * best = nullptr;
    for (const ModeEstimate & e : estimates) {
        if ((best == nullptr) || (e.cost < best->cost)) best = &e;
    }
    return best;
}

static RE_Mode determineREMode(RE * re, const RE_ModeOptions & opts) {
    std::string notByteMode, notIndexedMode;
    RE_Mode mode;
    if ((opts.forcedMode != RE_ForcedMode::Auto) && !opts.forceUnicodeIndexing) {
        mode = modeOf(opts.forcedMode);
        notByteMode = "another mode is given (--re-mode)";
    } else {
        mode = determineMode(re, opts, notByteMode, notIndexedMode);
        const std::vector<ModeEstimate> estimates = estimateModes(re, opts, mode);
        if (const ModeEstimate * const best = cheapest(estimates)) mode = modeOf(best->mode);
    }
    // The rules of a grammar of octets are matched over the code units of the
    // input: in byte mode only (doc/abnf-grammars.md §3.3).
    if ((mode.indexAlphabet != &cc::UTF8 || mode.lengthAlphabet != &cc::UTF8) && hasCodeUnitCC(re)) {
        llvm::report_fatal_error(llvm::Twine("A pattern with rules of a grammar of octets is matched over bytes "
                                             "(byte mode), which this pattern does not allow: ") + notByteMode);
    }
    return mode;
}

namespace {
struct AtomicGroupFinder final : public RE_Inspector {
    AtomicGroupFinder() : RE_Inspector(NameProcessingMode::ProcessDefinition) {}
    void inspectGroup(Group * g) override {
        mFound |= g->getMode() == Group::Mode::Atomic;
        if (!mFound) RE_Inspector::inspectGroup(g);
    }
    bool mFound = false;
};
}

// An RE prepared for the goal of the options, with the replacement of a search
// and replace (keeping the captures it refers to).
static PreparedRE prepareFor(RE * re, const RE_ModeOptions & opts, RE * replacement) {
    PreparedRE prepared;
    AtomicGroupFinder atomic;
    atomic.inspectRE(re);
    // Property values given by regular expressions are resolved by a search
    // of the lines of property value names.
    RE * const parsed = re;
    const bool useClusters = opts.clusterIndexing && (re::GraphemeIndexing != re::GraphemeIndexingMode::Off) &&
                             hasGraphemeMode(parsed);
    if (!opts.ofClusters) re = resolveModesAndExternalSymbols(re, matchingLineNumbers, opts.goal, replacement);
    if (opts.transformResolved) re = opts.transformResolved(re, &cc::Unicode);
    ClusterRE clusters;
    if (hasGraphemeMode(parsed) && (useClusters || re::PrintOptionIsSet(re::ShowREs))) {
        clusters = resolveModesToClusters(parsed, matchingLineNumbers, opts.goal, replacement);
        if (clusters.re && opts.transformResolved) {
            clusters.re = regular_expression_passes(opts.transformResolved(clusters.re, clusters.alphabet), &cc::Unicode, opts.goal);
        }
    }
    if (re::PrintOptionIsSet(re::ShowREs) && hasGraphemeMode(parsed)) {
        if (clusters.re) {
            llvm::errs() << "As grapheme clusters (" << clusters.alphabet->describe() << "):\n"
                         << Printer_RE::PrintRE(clusters.re) << "\n";
        } else {
            llvm::errs() << "Not as grapheme clusters: " << clusters.failure << "\n";
        }
    }
    prepared.re = regular_expression_passes(re, &cc::Unicode, opts.goal);
    prepared.options = opts;
    prepared.options.transformResolved = nullptr;       // (done)
    prepared.options.atomicGroups = atomic.mFound;
    if (repetitionLimitFailures(prepared.re, opts.goal).empty()) {
        prepared.mode = determineREMode(prepared.re, prepared.options);
        if (PrintOptionIsSet(ShowPlan)) prepared.otherModes = otherModes(prepared);
    } else {
        // The RE will be refused (see checkPreconditions). Determining the mode would run
        // the passes and analyses that the limits are to avoid.
        prepared.mode = RE_Mode{&cc::Unicode, &cc::Unicode};
    }
    if (useClusters) {
        // (The text of a search and replace is assembled in characters.)
        const bool replaces = (opts.goal == RE_Goal::SearchReplace);
        const bool unitsOnly = replaces || opts.clusterUnitsOnly;
        if (unitsOnly && (re::GraphemeIndexing != re::GraphemeIndexingMode::Index)) {
            clusters.failure = replaces ? "a search and replace is matched over characters"
                                        : "the source is of code points";
        } else if (opts.forcedMode != RE_ForcedMode::Auto) {
            clusters.failure = "another mode is given (--re-mode)";
        } else if (opts.unicodeBasisOverride) {
            clusters.failure = "the Unicode basis is required (unicodeBasisOverride)";
        }
        prepared.notClusters = clusters.failure;
        if (clusters.failure.empty()) {
            PreparedRE overClusters = prepared;
            overClusters.re = clusters.re;
            overClusters.mode = RE_Mode{&cc::Unicode, &cc::Unicode};
            overClusters.clusters = clusters.alphabet;
            overClusters.otherModes.clear();    // (those of the RE over characters)
            // (The RE over characters, if it is matched where this one is not.)
            auto feasible = [](PreparedRE p) {
                if (!checkPreconditions(p).empty()) return false;
                if (!p.options.spansComputed || (p.options.goal != RE_Goal::MatchEnds)) return true;
                // (Exact spans of its matches as well.)
                p.options.goal = RE_Goal::MatchSpans;
                p.options.partialSpans = false;
                return checkPreconditions(p).empty();
            };
            if (re::GraphemeIndexing == re::GraphemeIndexingMode::Index) {
                // (With no reversal, nor partial spans: these are left to one position for each cluster.)
                PreparedRE overUnits = overClusters;
                overUnits.mode.indexAlphabet = &cc::ClusterUnits;
                overUnits.options.reversal = false;
                overUnits.options.partialSpans = false;
                if (feasible(overUnits)) return overUnits;
                const auto failures = checkPreconditions(overUnits);
                overClusters.notClusterUnits = failures.empty() ? "its spans are not exact" : failures.front().reason;
            }
            if (!unitsOnly && (feasible(overClusters) || !feasible(prepared))) return overClusters;
            prepared.notClusterUnits = overClusters.notClusterUnits;
            prepared.notClusters = replaces ? "a search and replace is matched over characters"
                                 : opts.clusterUnitsOnly ? "the source is of code points" : "its preconditions are not met";
        }
    }
    return prepared;
}

PreparedRE prepareRE(RE * re, const RE_ModeOptions & opts) {
    return prepareFor(re, opts, nullptr);
}

bool utf8References(const PreparedSearchReplace & sr);

PreparedSearchReplace prepareSearchReplace(RE * search, RE * replacement, const RE_ModeOptions & opts) {
    RE_ModeOptions o = opts;
    o.goal = RE_Goal::SearchReplace;
    PreparedSearchReplace sr;
    sr.search = prepareFor(search, o, replacement);
    sr.replacement = replacement;
    if (sr.search.mode.indexAlphabet == &cc::ClusterUnits) {
        // (Or over the characters alone, if its references are made there only.)
        const auto failures = checkPreconditions(sr, &cc::UTF8);
        if (failures.empty()) return sr;
        o.clusterIndexing = false;
        PreparedSearchReplace characters;
        characters.search = prepareFor(search, o, replacement);
        characters.replacement = replacement;
        if (!checkPreconditions(characters, &cc::UTF8).empty()) return sr;
        characters.search.notClusterUnits = failures.front().reason;
        sr = characters;
    }
    // Captures moved back by rotation, which are otherwise assembled by
    // sorting each match, need full Unicode indexing, unless the search is not
    // supported with it (as the starts of some searches, found on the code
    // units only).  (A search prepared on UTF-8 code units has a source of
    // UTF-8.)
    if (!o.forceUnicodeIndexing && (o.forcedMode == RE_ForcedMode::Auto) && (sr.search.mode.indexAlphabet != &cc::Unicode) && !utf8References(sr)) {
        o.forceUnicodeIndexing = true;
        PreparedSearchReplace forced;
        forced.search = prepareFor(search, o, replacement);
        forced.replacement = replacement;
        if (checkPreconditions(forced, &cc::UTF8).empty() || !checkPreconditions(sr, &cc::UTF8).empty()) sr = forced;
    }
    return sr;
}

std::pair<int, int> PreparedRE::lengthRange() const {
    return getLengthRange(re, mode.lengthAlphabet);
}

bool PreparedRE::endAnchored() const {
    return hasEndAnchor(re);
}

unsigned PreparedRE::grepOffset(const cc::Alphabet * sourceEncoding) const {
    if (sourceEncoding == &cc::Unicode) return re::grepOffset(re);
    // In byte mode, as the RE is compiled: a lookahead of one character of
    // several code units leaves the marker in place, one of a single code unit
    // does not.
    if ((mode.lengthAlphabet == &cc::UTF8) && (mode.indexAlphabet == &cc::UTF8)) return re::grepOffset(toUTF8(re));
    // (An indexed mode: the lookahead of a character is of one position of its index.)
    return re::grepOffset(re, cc::isIndexed(mode.lengthAlphabet, mode.indexAlphabet));
}

void matchingRecords(PipelineBuilder & P, RE * re, StreamSet * basis, StreamSet * u8index,
                     StreamSet * breaks, StreamSet * matchStarts, StreamSet * records) {
    const PreparedRE prepared = prepareRE(re);
    RE_PipelineBuilder RE_PB(P, RE_context{&cc::UTF8, basis, matchStarts, breaks});
    RE_PB.setU8IndexHint(u8index);
    StreamSet * const matches = P.CreateStreamSet();
    RE_PB.matchSearchPipeline(prepared, matches);
    // A match marks the end of the matched text; move each to its record break
    // (in the index space of the mode).
    if (!RE_PB.usesUnicodeIndexing()) {
        P.CreateKernelCall<MatchedLinesKernel>(matches, breaks, records);
        return;
    }
    StreamSet * const matchedRecords = P.CreateStreamSet();
    P.CreateKernelCall<MatchedLinesKernel>(matches, RE_PB.getMatchFollows(), matchedRecords);
    StreamSet * index = u8index;
    if (prepared.grepOffset() > 0) {
        index = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<AddSentinel>(u8index, index);
    }
    SpreadByMask(P, index, matchedRecords, records);
}

namespace {
// The line numbers reported by ScanMatchKernel.
struct LineNumberCollector {
    std::vector<uint64_t> lines;
};
void collect_line_number(LineNumberCollector * c, const size_t lineNum, char * /*start*/, char * /*end*/) {
    c->lines.push_back(lineNum);
}
void collect_finalize(LineNumberCollector * /*c*/, char * /*end*/) {
}
}

std::vector<uint64_t> matchingLineNumbers(RE * pattern, const char * buffer, size_t bufSize) {
    assert ((((uintptr_t)buffer) % (512 / 8)) == 0);
    CPUDriver driver("matchingLineNumbers");
    auto E = CreatePipeline(driver, Input<const char *>{"buffer"}, Input<size_t>{"length"},
                            Input<LineNumberCollector *>{"collector"});
    StreamSet * const ByteStream = E.CreateStreamSet(1, 8);
    E.CreateKernelCall<MemorySourceKernel>(E.getInputScalar(0), E.getInputScalar(1), ByteStream);
    StreamSet * const BasisBits = E.CreateStreamSet(8);
    E.CreateKernelCall<S2PKernel>(ByteStream, BasisBits);
    StreamSet * const breaks = E.CreateStreamSet();
    E.CreateKernelCall<CharacterClassKernelBuilder>(std::vector<re::CC *>{re::makeCC(0x0A, &cc::UTF8)}, BasisBits, breaks);
    StreamSet * const matchStarts = E.CreateStreamSet(1, 1);
    E.CreateKernelCall<LineStartsKernel>(breaks, matchStarts);
    StreamSet * const u8index = E.CreateStreamSet();
    E.CreateKernelCall<UTF8_index>(BasisBits, u8index);
    StreamSet * const records = E.CreateStreamSet();
    matchingRecords(E, pattern, BasisBits, u8index, breaks, matchStarts, records);
    Kernel * const scanK = E.CreateKernelCall<ScanMatchKernel>(records, breaks, ByteStream, E.getInputScalar(2));
    E.LinkFunction(scanK, "accumulate_match_wrapper", collect_line_number);
    E.LinkFunction(scanK, "finalize_match_wrapper", collect_finalize);
    auto f = E.compile();
    LineNumberCollector collector;
    f(buffer, bufSize, &collector);
    return std::move(collector.lines);
}

RE_PipelineBuilder::RE_PipelineBuilder(PipelineBuilder & P, RE_context context)
: mPB(P), mCtxt(),
  mHaveSourceContext(true), mSourceContext(context), mPrepared(false), mHaveMode(false),
  mLineBreakHint(nullptr), mU8IndexHint(nullptr),
  mUsesUnicodeIndexing(false), mU8Index(nullptr),
  mFinalMatchStarts(context.matchStarts), mFinalMatchFollows(context.matchFollows) {
}

// Does the RE refer to the end of the text anywhere (including within
// assertions and the definitions of names): End, or a negative lookahead,
// which holds at the end of the text?
static bool hasEndAnchorAnywhere(const RE * re) {
    if (isa<End>(re)) return true;
    if (const Assertion * a = dyn_cast<Assertion>(re)) {
        if ((a->getKind() == Assertion::Kind::LookAhead) && (a->getSense() == Assertion::Sense::Negative)) return true;
    }
    if (const Seq * seq = dyn_cast<Seq>(re)) {
        for (const RE * e : *seq) if (hasEndAnchorAnywhere(e)) return true;
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * e : *alt) if (hasEndAnchorAnywhere(e)) return true;
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        return hasEndAnchorAnywhere(rep->getRE());
    } else if (const Assertion * a = dyn_cast<Assertion>(re)) {
        return hasEndAnchorAnywhere(a->getAsserted());
    } else if (const Diff * d = dyn_cast<Diff>(re)) {
        return hasEndAnchorAnywhere(d->getLH()) || hasEndAnchorAnywhere(d->getRH());
    } else if (const re::Intersect * x = dyn_cast<re::Intersect>(re)) {
        return hasEndAnchorAnywhere(x->getLH()) || hasEndAnchorAnywhere(x->getRH());
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        return hasEndAnchorAnywhere(c->getCapturedRE());
    } else if (const Group * g = dyn_cast<Group>(re)) {
        return hasEndAnchorAnywhere(g->getRE());
    } else if (const Name * n = dyn_cast<Name>(re)) {
        return n->getDefinition() && hasEndAnchorAnywhere(n->getDefinition());
    }
    return false;
}

namespace {
// The bits of a code at the marked positions, and of the classes elsewhere.
class CodeAtMarks final : public pablo::PabloKernel {
public:
    CodeAtMarks(LLVMTypeSystemInterface & ts, StreamSet * Classes, StreamSet * Marks, unsigned code, StreamSet * Result)
    : PabloKernel(ts, "CodeAtMarks_" + std::to_string(Classes->getNumElements()) + "_" + std::to_string(code),
                  {Binding{"Classes", Classes}, Binding{"Marks", Marks}}, {Binding{"Result", Result}}),
      mCode(code) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> classes = getInputStreamSet("Classes");
        PabloAST * const marks = getInputStreamSet("Marks")[0];
        PabloAST * const unmarked = pb.createNot(marks);
        std::vector<PabloAST *> result;
        for (unsigned i = 0; i < classes.size(); i++) {
            PabloAST * bit = pb.createAnd(classes[i], unmarked);
            if ((mCode >> i) & 1) bit = pb.createOr(bit, marks);
            result.push_back(bit);
        }
        writeOutputStreamSet("Result", result);
    }
private:
    const unsigned mCode;
};

// What, in an RE as prepared (including the definitions of names), needs the
// codepoints of the text rather than the classes of its CCs: boundaries and
// properties that are not resolved to a class (compiled as kernels over the
// basis), references, CCs of other alphabets and names without definitions.
// The first found is reported.  The classes of the other properties are
// collected, for the partition of the codepoints.
struct CodepointNeeds final : public RE_Inspector {
    CodepointNeeds() : RE_Inspector(NameProcessingMode::ProcessDefinition, InspectionMode::IgnoreNonUnique) {}
    void inspectName(Name * n) override {
        if (n->getDefinition() == nullptr) {
            need("the name " + n->getFullName() + " has no definition");
        } else {
            RE_Inspector::inspectName(n);
        }
    }
    void inspectPropertyExpression(PropertyExpression * pe) override {
        CC * const cc = exactCharClass(pe);
        if (cc && (cc->getAlphabet() == &cc::Unicode)) {
            mPropertyClasses.push_back(cc);
        } else {
            need("the property " + pe->getFullName() + " is compiled from the codepoints");
        }
    }
    void inspectReference(Reference * r) override {
        need("the reference " + r->getName() + " compares codepoints");
    }
    void inspectCC(CC * cc) override {
        if (cc->getAlphabet() != &cc::Unicode) need("a character class of the " + cc->getAlphabet()->getName() + " alphabet");
    }
    void need(const std::string & reason) {
        if (mReason.empty()) mReason = reason;
    }
    std::string mReason;
    re::CC_Set mPropertyClasses;
};
}

// The multiplexed alphabet of a prepared RE with full Unicode indexing, or null where the
// 21-bit Unicode basis is used: why, in failure.
static cc::MultiplexedAlphabet * multiplexedAlphabetOf(RE * re, const RE_ModeOptions & opts, bool needsCodepoints,
                                                       std::string & failure) {
    if (re::Multiplexing == re::MultiplexMode::Off) {
        failure = "multiplexing is off (--re-multiplex)";
        return nullptr;
    }
    if (opts.unicodeBasisOverride) {
        failure = "the Unicode basis is required (unicodeBasisOverride)";
        return nullptr;
    }
    if (needsCodepoints) {
        failure = "the text of the replacement needs the codepoints";
        return nullptr;
    }
    CodepointNeeds needs;
    needs.inspectRE(re);
    failure = needs.mReason;
    if (!failure.empty()) return nullptr;
    re::CC_Set classes = re::collectCCs(re, cc::Unicode, re::NameProcessingMode::ProcessDefinition);
    classes.insert(classes.end(), needs.mPropertyClasses.begin(), needs.mPropertyClasses.end());
    // An RE without classes (only `.`) distinguishes no characters: the
    // codes, of which there has to be a stream, are of any class.
    if (std::all_of(classes.begin(), classes.end(), [](const CC * cc) {return cc->empty();})) {
        classes.push_back(makeCC(0x0A, &cc::Unicode));
    }
    cc::MultiplexedAlphabet * const mpx = cc::makeMultiplexedAlphabet("mpx", classes);
    const unsigned bits = mpx->getMultiplexedCCs().size();
    if ((re::Multiplexing == re::MultiplexMode::Auto) && (bits > re::MultiplexedStreamLimit)) {
        // More streams than the limit are not worth computing from the
        // UTF-8 basis in place of the 21 of the Unicode basis.
        failure = "its codes need " + std::to_string(bits) + " streams, more than " +
                  std::to_string(re::MultiplexedStreamLimit) + " (--multiplexed-stream-limit)";
        return nullptr;
    }
    return mpx;
}

namespace {
// The starts of regions of UTF-8, at the first code units of characters, moved
// to the final code units of these characters (the index).
class StartsAtFinalUnits final : public pablo::PabloKernel {
public:
    StartsAtFinalUnits(LLVMTypeSystemInterface & ts, StreamSet * Starts, StreamSet * Index, StreamSet * Moved)
    : PabloKernel(ts, "StartsAtFinalUnits", {Binding{"Starts", Starts}, Binding{"Index", Index}}, {Binding{"Moved", Moved}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const notFinal = pb.createInFile(pb.createNot(getInputStreamSet("Index")[0]));
        writeOutputStreamSet("Moved", std::vector<PabloAST *>{pb.createScanThru(getInputStreamSet("Starts")[0], notFinal)});
    }
};
}

// Whether an RE repeats an item that is not of single code units, more than twice.
static bool repeatsSequences(RE * re) {
    struct RepeatedSequences final : public RE_Inspector {
        RepeatedSequences() : RE_Inspector(NameProcessingMode::ProcessDefinition) {}
        void inspectRep(Rep * rep) override {
            const bool several = (rep->getUB() == Rep::UNBOUNDED_REP) || (rep->getUB() > 2);
            if (several && (exactCharClass(rep->getRE()) == nullptr)) mFound = true;
            RE_Inspector::inspectRep(rep);
        }
        bool mFound = false;
    };
    RepeatedSequences r;
    r.inspectRE(re);
    return r.mFound;
}

void RE_PipelineBuilder::ensurePrepared(RE *& re) {
    if (mPrepared) return;
    mPrepared = true;
    if (!mHaveSourceContext) {
        // Low-level construction: the caller already populated mCtxt by hand.
        return;
    }

    StreamSet * source = mSourceContext.source;
    StreamSet * matchStarts = mSourceContext.matchStarts;
    StreamSet * matchFollows = mSourceContext.matchFollows;

    // Without match regions, Start and End match at the start and the end of
    // the text: if the RE refers to the end of the text (End, or a negative
    // lookahead, which holds there), or a pipeline needs the follow of the
    // last match to be a position (mExtendText), the text (of bit streams) is made one
    // match region, from its first position to the position after its last
    // code unit, which the text is extended by (as an unterminated last line
    // is in grep).  The results then have that position too.
    if ((matchStarts == nullptr) && (source->getFieldWidth() == 1) && (mExtendText || hasEndAnchorAnywhere(re))) {
        StreamSet * const extended = mPB.CreateStreamSet(source->getNumElements(), 1);
        mPB.CreateKernelCall<ExtendByOne>(source, extended);
        matchFollows = mPB.CreateStreamSet(1, 1);
        mPB.CreateKernelCall<EndOfTextMark>(source, matchFollows);
        mTextExtended = true;
        mTextEnd = matchFollows;
        matchStarts = mPB.CreateStreamSet(1, 1);
        mPB.CreateKernelCall<StartOfTextMark>(extended, matchStarts);
        source = extended;
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBitstream("textStart", matchStarts);
            mPB.captureBitstream("textFollow", matchFollows);
        }
    } else if (matchStarts && mSourceContext.followsPastText && (source->getFieldWidth() == 1) &&
               (mExtendText || hasEndAnchorAnywhere(re))) {
        // The client's regions, the last of which may be followed by the
        // position after the text (see RE_context::followsPastText): the text
        // and the starts extended by that position (the follows have it).
        StreamSet * const extended = mPB.CreateStreamSet(source->getNumElements(), 1);
        mPB.CreateKernelCall<ExtendByOne>(source, extended);
        StreamSet * const starts = mPB.CreateStreamSet(1, 1);
        mPB.CreateKernelCall<ExtendByOne>(matchStarts, starts);
        mTextEnd = mPB.CreateStreamSet(1, 1);
        mPB.CreateKernelCall<EndOfTextMark>(source, mTextEnd);
        mTextExtended = true;
        matchStarts = starts;
        source = extended;
    }

    const auto * const sourceCodes = dyn_cast<cc::MultiplexedAlphabet>(mSourceContext.encoding);
    if (mClusters && (mSourceContext.encoding == &cc::Unicode)) {
        if ((mMode.indexAlphabet != &cc::ClusterUnits) || mSourceContext.textMask || !mSourceContext.externals.empty()) {
            llvm::report_fatal_error("RE_PipelineBuilder: a source of code points has an index of the grapheme clusters "
                                     "only (RE_ModeOptions::clusterUnitsOnly), with no text mask or externals");
        }
        prepareClusters(re, source, matchStarts, matchFollows);
        return;
    }
    if ((mSourceContext.encoding == &cc::Unicode) || sourceCodes) {
        // Already fully Unicode-encoded by the caller (e.g. grepcsv), or the
        // codes of a multiplexed alphabet of Unicode; use as-is.
        if (sourceCodes) {
            if (!cc::isCharacterAlphabet(sourceCodes->getSourceAlphabet())) {
                llvm::report_fatal_error("RE_PipelineBuilder: a multiplexed source must be of Unicode, or of grapheme clusters");
            }
            mCtxt.setMultiplexedCodeUnitContext(sourceCodes, source);
        } else {
            mCtxt.setCodeUnitContext(&cc::Unicode, source);
        }
        if (matchStarts) {
            mCtxt.setMatchRegions(matchStarts, matchFollows);
        }
        //  The client's externals (extended as the text is).
        for (const auto & e : mSourceContext.externals) {
            ExternalStream x = e.second;
            if (mTextExtended) {
                StreamSet * const extended = mPB.CreateStreamSet(x.extStream->getNumElements(), 1);
                mPB.CreateKernelCall<ExtendByOne>(x.extStream, extended);
                x.extStream = extended;
            }
            addExternal(e.first, x);
        }
        //  The text mask (likewise).
        if (StreamSet * mask = mSourceContext.textMask) {
            if (sourceCodes) llvm::report_fatal_error("RE_PipelineBuilder: a text mask requires a source of Unicode");
            if (mTextExtended) {
                StreamSet * const extended = mPB.CreateStreamSet(1, 1);
                mPB.CreateKernelCall<ExtendByOne>(mask, extended);
                mask = extended;
            }
            mCtxt.setTextMask(mask);
        }
        mUsesUnicodeIndexing = true;
        mFinalMatchStarts = matchStarts;
        mFinalMatchFollows = matchFollows;
        return;
    }
    if (mSourceContext.textMask && (mSourceContext.encoding != &cc::UTF8)) {
        llvm::report_fatal_error("RE_PipelineBuilder: a text mask requires a source of Unicode or UTF-8");
    }
    if (!mSourceContext.externals.empty()) {
        llvm::report_fatal_error("RE_PipelineBuilder: externals of the client are for a source of Unicode only");
    }

    RE_Mode mode = mHaveMode ? mMode : determineREMode(re, mModeOptions);

    // A text mask on a source of UTF-8 has the same bit at every code unit
    // of a character: in byte mode, where the code units matched are those
    // of whole characters, it applies to them as given; in the UTF-8 indexed
    // mode, not yet.
    if ((mode.indexAlphabet == &cc::UTF8) && (mode.lengthAlphabet != &cc::UTF8) && mSourceContext.textMask) {
        llvm::report_fatal_error("RE_PipelineBuilder: a text mask on a source of UTF-8 requires byte mode or full "
                                 "Unicode indexing (RE_ModeOptions::forceUnicodeIndexing)");
    }
    if (mode.indexAlphabet == &cc::UTF8) {
        // A source of bytes whose regions are followed by the position after
        // the text, which a span pipeline of the UTF-8 indexed mode needs (see
        // matchSpanPipeline): the text is extended after transposition.
        const bool extendBasis = !mTextExtended && matchStarts && mSourceContext.followsPastText && mExtendText &&
                                 (source->getFieldWidth() == 8) && (mode.lengthAlphabet == &cc::Unicode);
        // The tests of bytes are those of the RE on UTF-8 code units: of [\u4E00-\u9FA5],
        // those of three code units. An item of several code units that is repeated has
        // kernels of its own (see compileRep), and it is faster to transpose the bytes once
        // than to test them in each.
        auto fewByteTests = [&]() {
            QuietREPrinting quiet;
            RE * const units = toUTF8(re);
            return !repeatsSequences(units) && byteTestsWithinLimit(units, mModeOptions.byteCClimit);
        };
        if ((source->getNumElements() == 1) &&
            (extendBasis || (mode.lengthAlphabet == &cc::Unicode) || hasReference(re) || !fewByteTests())) {
            StreamSet * basis = mPB.CreateStreamSet(8, 1);
            Selected_S2P(mPB, source, basis);
            source = basis;
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                mPB.captureBixNum("basis", basis);
            }
        }
        if (extendBasis && (source->getFieldWidth() == 1)) {
            StreamSet * const extended = mPB.CreateStreamSet(source->getNumElements(), 1);
            mPB.CreateKernelCall<ExtendByOne>(source, extended);
            StreamSet * const starts = mPB.CreateStreamSet(1, 1);
            mPB.CreateKernelCall<ExtendByOne>(matchStarts, starts);
            mTextEnd = mPB.CreateStreamSet(1, 1);
            mPB.CreateKernelCall<EndOfTextMark>(source, mTextEnd);
            mTextExtended = true;
            matchStarts = starts;
            source = extended;
        }
        mCtxt.setCodeUnitContext(&cc::UTF8, source);
        if (matchStarts) {
            mCtxt.setMatchRegions(matchStarts, matchFollows);
        }
        if (mode.lengthAlphabet == &cc::Unicode) {
            if (mU8IndexHint) {
                mU8Index = mU8IndexHint;
            } else {
                mU8Index = mPB.CreateStreamSet(1, 1);
                mPB.CreateKernelCall<UTF8_index>(source, mU8Index, mLineBreakHint);
            }
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                mPB.captureBitstream("mU8index", mU8Index);
            }
            mCtxt.setIndexingContext(&cc::Unicode, mU8Index);
        }
        // The text mask, at the code units (extended as the text is).
        if (StreamSet * mask = mSourceContext.textMask) {
            if (mTextExtended) {
                StreamSet * const extended = mPB.CreateStreamSet(1, 1);
                mPB.CreateKernelCall<ExtendByOne>(mask, extended);
                mask = extended;
            }
            mCtxt.setTextMask(mask);
        }
        mFinalMatchStarts = matchStarts;
        mFinalMatchFollows = matchFollows;
        return;
    }

    // Full Unicode indexing required.
    if (source->getNumElements() == 1) {
        StreamSet * basis = mPB.CreateStreamSet(8, 1);
        Selected_S2P(mPB, source, basis);
        source = basis;
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBixNum("basis", basis);
        }
    }
    if (mU8IndexHint) {
        mU8Index = mU8IndexHint;
    } else {
        mU8Index = mPB.CreateStreamSet(1, 1);
        mPB.CreateKernelCall<UTF8_index>(source, mU8Index, mLineBreakHint);
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("mU8index", mU8Index);
    }
    // (An index made with the line breaks has the position after the text
    // where the last line is unterminated, which a search and replace drops:
    // see selectMatches.  Not where the text is extended, whose end is
    // mTextEnd.)
    mIndexExtended = (mLineBreakHint != nullptr) && (mU8IndexHint == nullptr) && !mTextExtended;

    if (mClusters) {
        if (mSourceContext.textMask) {
            llvm::report_fatal_error("RE_PipelineBuilder: a text mask with grapheme cluster indexing");
        }
        prepareClusters(re, source, matchStarts, matchFollows);
        return;
    }

    // The code units: the codes of a multiplexed alphabet of the CCs of the
    // RE (including those of its assertions and the definitions of names),
    // computed from the UTF-8 basis at the final code units of the
    // characters, or the 21-bit Unicode basis.  The CCs of the passes of the
    // pipelines are unions, intersections and complements of these, which
    // the codes express (see cc::MultiplexedAlphabet::transformCC).
    cc::MultiplexedAlphabet * const mpx = multiplexedAlphabetOf(re, mModeOptions, mNeedsCodepoints, mMultiplexingFailure);
    if (re::PrintOptionIsSet(re::ShowREs)) {
        if (mpx) {
            llvm::errs() << "Multiplexed: " << mpx->getSize() << " codes, " << mpx->getMultiplexedCCs().size() << " streams\n";
        } else {
            llvm::errs() << "Not multiplexed: " << mMultiplexingFailure << "\n";
        }
    }
    // The streams filtered by the index: all by one FilterByMask, below.
    std::vector<StreamSet *> atUnits;
    std::vector<StreamSet *> atCharacters;
    auto filteredByIndex = [&](StreamSet * s, StreamSet * f) {
        atUnits.push_back(s);
        atCharacters.push_back(f);
        return f;
    };
    if (mpx) {
        const auto & mpx_basis = mpx->getMultiplexedCCs();
        StreamSet * u8CharClasses = mPB.CreateStreamSet(mpx_basis.size());
        mPB.CreateKernelFamilyCall<CharClassesKernel>(mpx_basis, source, u8CharClasses);
        if (!mModeOptions.wellFormedInput && replacedUTF8Errors()) {
            // Each maximal ill-formed subpart of the input is the character
            // U+FFFD, at its final code unit (see UTF8_index).
            StreamSet * const errors = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<UTF8_ErrorMarks>(source, errors, pablo::BitMovementMode::Advance);
            StreamSet * const replaced = mPB.CreateStreamSet(mpx_basis.size());
            mPB.CreateKernelCall<CodeAtMarks>(u8CharClasses, errors, mpx->codeOf(0xFFFD), replaced);
            u8CharClasses = replaced;
        }
        StreamSet * const codes = mPB.CreateStreamSet(mpx_basis.size());
        filteredByIndex(u8CharClasses, codes);
        mCtxt.setMultiplexedCodeUnitContext(mpx, codes);
        mMultiplexed = true;
    } else {
        StreamSet * u21_u8indexed = mPB.CreateStreamSet(21);
        mPB.CreateKernelCall<UTF8_Decoder>(source, u21_u8indexed);
        StreamSet * u21 = mPB.CreateStreamSet(21);
        filteredByIndex(u21_u8indexed, u21);
        mCtxt.setCodeUnitContext(&cc::Unicode, u21);
    }
    mUsesUnicodeIndexing = true;

    // The text mask of a source of UTF-8 (the same bit at every code unit of
    // a character), at the final code units of the characters (extended as
    // the text is).
    if (StreamSet * mask = mSourceContext.textMask) {
        if (mTextExtended) {
            StreamSet * const extended = mPB.CreateStreamSet(1, 1);
            mPB.CreateKernelCall<ExtendByOne>(mask, extended);
            mask = extended;
        }
        mCtxt.setTextMask(filteredByIndex(mask, mPB.CreateStreamSet(1, 1)));
    }

    if (matchStarts) {
        // Recalculate the match regions in the new (Unicode-codeunit) index
        // space. Rather than independently filtering the byte-space starts
        // (which were already InFile-masked at byte granularity, and so can
        // disagree with an InFile mask applied at the coarser U21
        // granularity near EOF), filter follows and rederive starts from it
        // -- the same construction grep_engine itself uses to get starts
        // from a line-break (follows) stream in the first place.
        StreamSet * const newFollows = filteredByIndex(matchFollows, mPB.CreateStreamSet(1));
        // (Regions that do not follow one another keep their own starts.)
        StreamSet * newStarts = mPB.CreateStreamSet(1, 1);
        if (mSourceContext.separateRegions) {
            StreamSet * const atFinal = mPB.CreateStreamSet(1, 1);
            mPB.CreateKernelCall<StartsAtFinalUnits>(matchStarts, mU8Index, atFinal);
            filteredByIndex(atFinal, newStarts);
        }
        mCtxt.setMatchRegions(newStarts, newFollows);
        mFinalMatchStarts = newStarts;
        mFinalMatchFollows = newFollows;
    }

    // The position after the text, which the selection of the matches drops
    // (selectMatches), at the characters too.  (Left at the code units, it
    // marked a position past the characters of a text with a character of
    // several code units: the position after the text was kept, a character
    // U+0000 at the end of the result; xlit's search and replace passes within
    // a filter, doc/known-bugs.md, Bopo-Latn.)
    if (mTextExtended && mTextEnd) {
        if (matchStarts && (mTextEnd == matchFollows)) {
            mTextEnd = mFinalMatchFollows;
        } else {
            mTextEnd = filteredByIndex(mTextEnd, mPB.CreateStreamSet(1, 1));
        }
    }
    FilterByMask(mPB, mU8Index, atUnits, atCharacters);
    if (matchStarts && !mSourceContext.separateRegions) {
        mPB.CreateKernelCall<LineStartsKernel>(mFinalMatchFollows, mFinalMatchStarts);
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBixNum(mpx ? "mpxCodes" : "u21basis", atCharacters[0]);
        if (matchStarts) mPB.captureBitstream("mU21_LB", mFinalMatchFollows);
    }
}

namespace {
//
// The codes of the grapheme clusters, at their last characters (given by the index of
// GraphemeClusterIndex), in a multiplexed alphabet of a cluster alphabet:
//   - a cluster of one character has the code of the character;
//   - one of several has the code of U+D800 + i + 1 if it is a string of set i of the cluster
//     alphabet, or that of U+D800.
// A cluster begins after the end of another, or at the start of the text, so a string is a
// whole cluster if it begins there, has no end of a cluster within it, and ends with one.  The
// strings are matched from the first characters of clusters of several characters, along
// the trie of the strings.
//
class ClusterCodesKernel final : public pablo::PabloKernel {
public:
    ClusterCodesKernel(LLVMTypeSystemInterface & ts, const cc::MultiplexedAlphabet * characters,
                       const cc::ClusterAlphabet * clusters, const cc::MultiplexedAlphabet * codes,
                       StreamSet * Characters, StreamSet * Index, StreamSet * Codes)
    : ClusterCodesKernel(ts, signature(characters, clusters, codes), characters, clusters, codes, Characters, Index, Codes) {}
    bool hasSignature() const override { return true; }
    llvm::StringRef getSignature() const override { return mSignature; }
protected:
    ClusterCodesKernel(LLVMTypeSystemInterface & ts, std::string sig, const cc::MultiplexedAlphabet * characters,
                       const cc::ClusterAlphabet * clusters, const cc::MultiplexedAlphabet * codes,
                       StreamSet * Characters, StreamSet * Index, StreamSet * Codes)
    : PabloKernel(ts, "ClusterCodes_" + getStringHash(sig),
                  {Binding{"Characters", Characters}, Binding{"Index", Index}}, {Binding{"Codes", Codes}}),
      mCharacters(characters), mClusters(clusters), mCodes(codes), mSignature(std::move(sig)) {}
    static std::string signature(const cc::MultiplexedAlphabet * characters, const cc::ClusterAlphabet * clusters,
                                 const cc::MultiplexedAlphabet * codes) {
        return characters->getPartitionSignature() + "|" + clusters->getName() + "|" + codes->getPartitionSignature();
    }
    void generatePabloMethod() override;
private:
    //  A prefix of the strings of the cluster alphabet, and the code of the cluster that it is, if any.
    struct Node {
        std::map<char32_t, Node> next;
        bool final = false;
        unsigned code = 0;
    };
    const cc::MultiplexedAlphabet * const mCharacters;
    const cc::ClusterAlphabet * const mClusters;
    const cc::MultiplexedAlphabet * const mCodes;
    const std::string mSignature;
};

void ClusterCodesKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const index = getInputStreamSet("Index")[0];
    PabloAST * const notIndex = pb.createNot(index);
    PabloAST * const first = pb.createNot(pb.createAdvance(notIndex, 1));
    PabloAST * const single = pb.createAnd(index, first);
    PabloAST * const several = pb.createAnd(index, pb.createNot(first));
    const std::vector<PabloAST *> characters = getInputStreamSet("Characters");
    cc::Parabix_CC_Compiler_Builder ccc(characters);
    const std::vector<CC *> & basis = mCodes->getMultiplexedCCs();
    const UCD::UnicodeSet surrogates(cc::ClusterAlphabet::OtherClusters, cc::ClusterAlphabet::LastCode);
    const unsigned other = mCodes->codeOf(cc::ClusterAlphabet::OtherClusters);
    std::vector<Var *> bits;
    for (unsigned i = 0; i < basis.size(); i++) {
        PabloAST * const chars = ccc.compileCC(mCharacters->transformCC(makeCC(UCD::UnicodeSet(*basis[i]) - surrogates, &cc::Unicode)), pb);
        PabloAST * bit = pb.createAnd(single, chars);
        if ((other >> i) & 1) bit = pb.createOr(bit, several);
        bits.push_back(pb.createVar("bit" + std::to_string(i), bit));
    }
    //  The strings with the code of the others need not be found.
    Node root;
    bool any = false;
    const auto & sets = mClusters->getStringSets();
    for (unsigned s = 0; s < sets.size(); s++) {
        const unsigned code = mCodes->codeOf(cc::ClusterAlphabet::OtherClusters + 1 + s);
        if (code == other) continue;
        for (const std::u32string & str : sets[s]) {
            Node * n = &root;
            for (const char32_t c : str) n = &n->next[c];
            n->final = true;
            n->code = code;
            any = true;
        }
    }
    if (any) {
        PabloAST * const begins = pb.createAnd(first, notIndex);
        auto it = pb.createScope();
        pb.createIf(begins, it);
        std::vector<PabloAST *> found(basis.size(), nullptr);
        std::function<void(const Node &, PabloAST *)> match = [&](const Node & n, PabloAST * at) {
            for (const auto & e : n.next) {
                const CC * const c = makeCC(e.first, &cc::Unicode);
                PabloAST * const matched = it.createAnd(at, ccc.compileCC(mCharacters->transformCC(c), it));
                if (e.second.final) {
                    PabloAST * const whole = it.createAnd(matched, index);
                    for (unsigned i = 0; i < basis.size(); i++) {
                        if (((e.second.code ^ other) >> i) & 1) found[i] = found[i] ? it.createOr(found[i], whole) : whole;
                    }
                }
                if (!e.second.next.empty()) match(e.second, it.createAdvance(it.createAnd(matched, notIndex), 1));
            }
        };
        match(root, begins);
        for (unsigned i = 0; i < basis.size(); i++) {
            if (found[i]) it.createAssign(bits[i], it.createXor(bits[i], found[i]));
        }
    }
    writeOutputStreamSet("Codes", std::vector<PabloAST *>(bits.begin(), bits.end()));
}

// The first characters of clusters, given the last ones: each after another, and at the start of the text.
class ClusterStarts final : public pablo::PabloKernel {
public:
    ClusterStarts(LLVMTypeSystemInterface & ts, StreamSet * Index, StreamSet * Starts)
    : PabloKernel(ts, "ClusterStarts", {Binding{"Index", Index}}, {Binding{"Starts", Starts}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const notIndex = pb.createNot(getInputStreamSet("Index")[0]);
        writeOutputStreamSet("Starts", std::vector<PabloAST *>{pb.createInFile(pb.createNot(pb.createAdvance(notIndex, 1)))});
    }
};

// The marks at the positions of a text, without those after it.
class MarksWithinText final : public pablo::PabloKernel {
public:
    MarksWithinText(LLVMTypeSystemInterface & ts, StreamSet * Text, StreamSet * Marks, StreamSet * Within)
    : PabloKernel(ts, "MarksWithinText_" + Text->shapeString(),
                  {Binding{"Text", Text, FixedRate(1), Principal()}, Binding{"Marks", Marks}},
                  {Binding{"Within", Within}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        writeOutputStreamSet("Within", std::vector<PabloAST *>{pb.createInFile(getInputStreamSet("Marks")[0])});
    }
};
}

void RE_PipelineBuilder::prepareClusters(RE * re, StreamSet * basis, StreamSet * matchStarts, StreamSet * matchFollows) {
    // The codes of the clusters, in an alphabet that always is multiplexed.  (It has a class at
    // least, as a stream set has a stream.)
    std::vector<CC *> classes = re::collectCCs(re, *mClusters, re::NameProcessingMode::ProcessDefinition);
    const bool units = mHaveMode && (mMode.indexAlphabet == &cc::ClusterUnits);
    // (One of every cluster, so that the code 0, at the other characters, is in no class.)
    if (units) classes.push_back(makeCC(0, UCD::UNICODE_MAX, mClusters));
    const cc::MultiplexedAlphabet * codes = cc::makeMultiplexedAlphabet("clusters", classes);
    if (codes->getMultiplexedCCs().empty()) {
        classes = {makeCC(cc::ClusterAlphabet::OtherClusters, mClusters)};
        codes = cc::makeMultiplexedAlphabet("clusters", classes);
    }
    // The codes of the characters: for the boundaries of the clusters, the classes of those
    // of one character, and the strings of the others.
    const UCD::UnicodeSet surrogates(cc::ClusterAlphabet::OtherClusters, cc::ClusterAlphabet::LastCode);
    std::vector<CC *> characterClasses = graphemeClusterCCs();
    for (const CC * cc : classes) characterClasses.push_back(makeCC(UCD::UnicodeSet(*cc) - surrogates, &cc::Unicode));
    std::set<char32_t> ofStrings;
    for (const auto & strings : mClusters->getStringSets()) {
        for (const auto & str : strings) ofStrings.insert(str.begin(), str.end());
    }
    for (const char32_t c : ofStrings) characterClasses.push_back(makeCC(c, &cc::Unicode));
    const cc::MultiplexedAlphabet * const characters = cc::makeMultiplexedAlphabet("characters", characterClasses);
    const auto & characterBasis = characters->getMultiplexedCCs();
    if (re::PrintOptionIsSet(re::ShowREs)) {
        llvm::errs() << "Grapheme clusters: " << codes->getSize() << " codes, " << codes->getMultiplexedCCs().size()
                     << " streams; characters: " << characters->getSize() << " codes, " << characterBasis.size() << " streams\n";
    }
    RE_context text{characters, nullptr};
    StreamSet * const characterIndex = mU8Index;
    // (The match regions as in ensurePrepared: separate ones keep their starts.)
    const bool separate = matchStarts && mSourceContext.separateRegions;
    if (mSourceContext.encoding == &cc::Unicode) {
        // (One position for each character already.)
        text.source = mPB.CreateStreamSet(characterBasis.size());
        mPB.CreateKernelFamilyCall<CharClassesKernel>(characterBasis, basis, text.source);
        text.matchStarts = matchStarts;
        text.matchFollows = matchFollows;
    } else {
        StreamSet * atUnits = mPB.CreateStreamSet(characterBasis.size());
        mPB.CreateKernelFamilyCall<CharClassesKernel>(characterBasis, basis, atUnits);
        if (!mModeOptions.wellFormedInput && replacedUTF8Errors()) {
            // (As characters, see ensurePrepared.)
            StreamSet * const errors = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<UTF8_ErrorMarks>(basis, errors, pablo::BitMovementMode::Advance);
            StreamSet * const replaced = mPB.CreateStreamSet(characterBasis.size());
            mPB.CreateKernelCall<CodeAtMarks>(atUnits, errors, characters->codeOf(0xFFFD), replaced);
            atUnits = replaced;
        }
        text.source = mPB.CreateStreamSet(characterBasis.size());
        std::vector<StreamSet *> unitStreams{atUnits}, characterStreams{text.source};
        if (matchStarts) {
            text.matchStarts = mPB.CreateStreamSet(1);
            text.matchFollows = mPB.CreateStreamSet(1);
            unitStreams.push_back(matchFollows);
            characterStreams.push_back(text.matchFollows);
        }
        if (separate) {
            StreamSet * const atFinal = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<StartsAtFinalUnits>(matchStarts, characterIndex, atFinal);
            unitStreams.push_back(atFinal);
            characterStreams.push_back(text.matchStarts);
        }
        FilterByMask(mPB, characterIndex, unitStreams, characterStreams);
        if (matchStarts && !separate) mPB.CreateKernelCall<LineStartsKernel>(text.matchFollows, text.matchStarts);
    }
    // The clusters, and their codes at their last characters.
    StreamSet * const clusterIndex = mPB.CreateStreamSet(1);
    GraphemeClusterIndex(mPB, text, clusterIndex);
    StreamSet * const atCharacters = mPB.CreateStreamSet(codes->getMultiplexedCCs().size());
    mPB.CreateKernelCall<ClusterCodesKernel>(characters, mClusters, codes, text.source, clusterIndex, atCharacters);
    if (units) {
        // The characters as the code units, with the index of the clusters.
        mCtxt.setMultiplexedCodeUnitContext(codes, atCharacters);
        mCtxt.mCodeUnitAlphabet = &cc::ClusterUnits;
        mCtxt.setIndexingContext(&cc::Unicode, clusterIndex);
        if (matchStarts) mCtxt.setMatchRegions(text.matchStarts, text.matchFollows);
        mMultiplexed = true;
        mUsesUnicodeIndexing = true;
        mFinalMatchStarts = text.matchStarts;
        mFinalMatchFollows = text.matchFollows;
        StreamSet * const firsts = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<ClusterStarts>(clusterIndex, firsts);
        mCharacters = std::make_shared<ClusterCharacters>(ClusterCharacters{basis, characterIndex, text.matchStarts,
                                                                            text.matchFollows, firsts, clusterIndex,
                                                                            (mSourceContext.encoding == &cc::Unicode) ? basis : nullptr});
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBixNum("characterCodes", text.source);
            mPB.captureBitstream("clusterIndex", clusterIndex);
            mPB.captureBixNum("clusterCodes", atCharacters);
        }
        return;
    }
    StreamSet * const atClusters = mPB.CreateStreamSet(codes->getMultiplexedCCs().size());
    StreamSet * const follows = matchStarts ? mPB.CreateStreamSet(1) : nullptr;
    if (follows) {
        FilterByMask(mPB, clusterIndex, {atCharacters, text.matchFollows}, {atClusters, follows});
    } else {
        FilterByMask(mPB, clusterIndex, atCharacters, atClusters);
    }
    StreamSet * const clusterStarts = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<ClusterStarts>(clusterIndex, clusterStarts);
    mCtxt.setMultiplexedCodeUnitContext(codes, atClusters);
    StreamSet * starts = nullptr;
    if (matchStarts) {
        starts = mPB.CreateStreamSet(1);
        if (separate) {
            // (A region begins with the first character of a cluster.)
            FilterByMask(mPB, clusterStarts, text.matchStarts, starts);
        } else {
            mPB.CreateKernelCall<LineStartsKernel>(follows, starts);
        }
        mCtxt.setMatchRegions(starts, follows);
    }
    mMultiplexed = true;
    mUsesUnicodeIndexing = true;
    mFinalMatchStarts = starts;
    mFinalMatchFollows = follows;
    // What the boundary properties of the characters are computed from (see boundaryMarks).
    mCharacters = std::make_shared<ClusterCharacters>(ClusterCharacters{basis, characterIndex, text.matchStarts,
                                                                        text.matchFollows, clusterStarts, clusterIndex, nullptr});
    // The last code units of the clusters, for the client.
    mU8Index = mPB.CreateStreamSet(1);
    SpreadByMask(mPB, characterIndex, clusterIndex, mU8Index);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBixNum("characterCodes", text.source);
        mPB.captureBitstream("clusterIndex", clusterIndex);
        mPB.captureBixNum("clusterCodes", atClusters);
        if (follows) mPB.captureBitstream("clusterFollows", follows);
    }
}

StreamSet * RE_PipelineBuilder::codeUnitSpans(StreamSet * spans) {
    if (!mUsesUnicodeIndexing || (mU8Index == nullptr)) return spans;
    StreamSet * const marks = mPB.CreateStreamSet(1);
    StreamSet * const covered = mPB.CreateStreamSet(1);
    if (mClusters && !clusterUnits()) {
        // From the first code unit of each cluster to its last, however long it is.
        StreamSet * const firsts = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<ClusterStarts>(mU8Index, firsts);
        SpreadByMask(mPB, firsts, spans, marks);
        StreamSet * const spanned = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<U8Spans>(marks, mU8Index, spanned, pablo::BitMovementMode::Advance);
        // (The position after the text is marked as a first one, and the spans may have a mark there.)
        mPB.CreateKernelCall<MarksWithinText>(mSourceContext.source, spanned, covered);
    } else {
        SpreadByMask(mPB, mU8Index, spans, marks);
        // (The characters of clusters are marked up to the position after the text, see characterSpans.)
        StreamSet * const spanned = clusterUnits() ? mPB.CreateStreamSet(1) : covered;
        mPB.CreateKernelCall<U8Spans>(marks, mU8Index, spanned);
        if (clusterUnits()) mPB.CreateKernelCall<MarksWithinText>(mSourceContext.source, spanned, covered);
    }
    return covered;
}

void RE_PipelineBuilder::addExternal(std::string extName, ExternalStream s) {
    //llvm::errs() << "addExternal(" << extName << ", ";
    //if (s.kind == ExternalStreamKind::StartIndexed) llvm::errs() << "StartIndexed";
    //if (s.kind == ExternalStreamKind::ZeroWidth) llvm::errs() << "ZeroWidth";
    //if (s.kind == ExternalStreamKind::FixedLength) llvm::errs() << "FixedLength";
    //if (s.kind == ExternalStreamKind::EndIndexed) llvm::errs() << "EndIndexed";
    //llvm::errs() << ", (" << s.lgthRange.first << ", " << s.lgthRange.second << "), " << s.offset << ")\n";
    mCtxt.mExternals.emplace(extName, s);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream(extName, s.extStream);
    }
}

StreamSet * RE_PipelineBuilder::charactersOfClusters() {
    ClusterCharacters & text = *mCharacters;
    if (text.codepoints == nullptr) {
        StreamSet * const atUnits = mPB.CreateStreamSet(21);
        mPB.CreateKernelCall<UTF8_Decoder>(text.basis, atUnits);
        text.codepoints = mPB.CreateStreamSet(21);
        FilterByMask(mPB, text.index, atUnits, text.codepoints);
    }
    return text.codepoints;
}

StreamSet * RE_PipelineBuilder::boundaryMarks(PropertyExpression * pe) {
    StreamSet * const marks = mPB.CreateStreamSet(1);
    if (mCharacters == nullptr) {
        UnicodePropertyLogic(mPB, pe, mCtxt.mCodeUnitStream, mCtxt.mIndexStream, marks, mCtxt.mMatchStarts, mCtxt.mMatchFollows);
        return marks;
    }
    // A boundary of the characters, where one is before the first character of a cluster.
    const ClusterCharacters & text = *mCharacters;
    StreamSet * const atCharacters = mPB.CreateStreamSet(1);
    UnicodePropertyLogic(mPB, pe, charactersOfClusters(), nullptr, atCharacters, text.matchStarts, text.matchFollows);
    if (clusterUnits()) {
        // (Read at the last characters of the clusters, see RE_Block_Compiler::compileName.)
        StreamSet * const firsts = mPB.CreateStreamSet(1);
        AndCombine(mPB, atCharacters, text.clusterStarts, firsts);
        mPB.CreateKernelCall<StartsAtFinalUnits>(firsts, text.clusterIndex, marks);
    } else {
        FilterByMask(mPB, text.clusterStarts, atCharacters, marks);
    }
    return marks;
}

// The text of the mode of &cc::ClusterUnits with one position for each cluster (as made by
// prepareClusters for that mode).
const RE_context & RE_PipelineBuilder::textAtClusters() {
    if (mAtClusters == nullptr) {
        std::vector<StreamSet *> atUnits{mCtxt.mCodeUnitStream};
        std::vector<StreamSet *> atClusters{mPB.CreateStreamSet(mCtxt.mCodeUnitStream->getNumElements())};
        StreamSet * starts = nullptr;
        StreamSet * follows = nullptr;
        if (mCtxt.mMatchStarts) {
            follows = mPB.CreateStreamSet(1);
            atUnits.push_back(mCtxt.mMatchFollows);
            atClusters.push_back(follows);
            starts = mPB.CreateStreamSet(1);
            FilterByMask(mPB, mCharacters->clusterStarts, mCtxt.mMatchStarts, starts);
        }
        FilterByMask(mPB, mCtxt.mIndexStream, atUnits, atClusters);
        mAtClusters = std::make_shared<RE_context>(RE_context{mCtxt.mMultiplexed, atClusters[0], starts, follows});
    }
    return *mAtClusters;
}

void RE_PipelineBuilder::compileProperty(PropertyExpression * pe) {
    if (mCharacters && (pe->getKind() == re::PropertyExpression::Kind::Boundary)) {
        addExternal("\\b{" + pe->getFullName() + "}", ExternalStream{ExternalStreamKind::ZeroWidth, 1, {0, 0}, boundaryMarks(pe)});
        return;
    }
    StreamSet * pStrm  = mPB.CreateStreamSet(1);
    if (mCtxt.mMultiplexed) {
        // The class of a property is a union of the sets of the codes (see
        // CodepointNeeds).
        CC * const cc = exactCharClass(pe);
        if (cc == nullptr) {
            llvm::report_fatal_error("RE_PipelineBuilder: property " + llvm::StringRef(pe->getFullName()) +
                                     " is compiled from the codepoints, not with a multiplexed basis");
        }
        compileClasses(std::vector<CC *>{cc}, pStrm);
        addExternal(pe->getFullName(), ExternalStream{ExternalStreamKind::FixedLength, 0, {1, 1}, pStrm});
        return;
    }
    UnicodePropertyLogic(mPB, pe, mCtxt.mCodeUnitStream, mCtxt.mIndexStream, pStrm, mCtxt.mMatchStarts, mCtxt.mMatchFollows);
    std::string propName = pe->getFullName();
    if (pe->getKind() == re::PropertyExpression::Kind::Codepoint) {
        addExternal(propName, ExternalStream{ExternalStreamKind::FixedLength, 0, {1, 1}, pStrm});
    } else { //PropertyExpression::Kind::Boundary
        // The name given by UCD::PropertyExternalizer, e.g. \b{g} or \b{gc}.
        addExternal("\\b{" + propName + "}", ExternalStream{ExternalStreamKind::ZeroWidth, 1, {0, 0}, pStrm});
    }
}

void RE_PipelineBuilder::prepareExternals(RE * re) {
    std::set<re::Name *> externals;
    re::gatherNames(re, externals);
    for (const auto & e : externals) {
        compileExternal(e);
    }
}

// The number of characters of an RE of fixed length as compiled in the UTF-8
// indexed mode, or -1: a UTF-8 class begins a character unless it holds only
// continuation bytes, and a named class of several UTF-8 lengths is one.
static int fixedCharacters(RE * re) {
    if (const CC * c = dyn_cast<CC>(re)) {
        if (c->getAlphabet() == &cc::UTF8) return (c->min_codepoint() >= 0x80 && c->max_codepoint() <= 0xBF) ? 0 : 1;
        return 1;
    }
    if (Name * n = dyn_cast<Name>(re)) {
        RE * const d = n->getDefinition();
        if (d == nullptr) return -1;
        if (isa<CC>(d)) return 1;
        return fixedCharacters(d);
    }
    if (const Seq * seq = dyn_cast<Seq>(re)) {
        int total = 0;
        for (RE * e : *seq) {
            const int k = fixedCharacters(e);
            if (k < 0) return -1;
            total += k;
        }
        return total;
    }
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        int k = -1;
        for (RE * e : *alt) {
            const int j = fixedCharacters(e);
            if (j < 0 || (k >= 0 && j != k)) return -1;
            k = j;
        }
        return k;
    }
    if (const Rep * rep = dyn_cast<Rep>(re)) {
        if (rep->getLB() != rep->getUB()) return -1;
        const int k = fixedCharacters(rep->getRE());
        return (k < 0) ? -1 : k * rep->getLB();
    }
    if (isa<Assertion>(re)) return 0;
    return -1;
}

// The unique prefix of an RE whose starts matchStartPipeline finds by it, or nullptr.
static RE * startsPrefix(RE * re) {
    if (Seq * const seq = dyn_cast<Seq>(re)) {
        Name * const front = seq->empty() ? nullptr : dyn_cast<Name>(seq->front());
        if (front && isUniquePrefixName(front)) return front;
    }
    return nullptr;
}

// Marks at the last code units of characters, moved to their first code
// units (of UTF-8 characters, given the index of their last code units).
class FirstCodeUnits final : public pablo::PabloKernel {
public:
    FirstCodeUnits(LLVMTypeSystemInterface & ts, StreamSet * Marks, StreamSet * Index, StreamSet * Firsts)
    : PabloKernel(ts, "FirstCodeUnits",
                  {Binding{"marks", Marks, FixedRate(1), LookAhead(3)}, Binding{"index", Index, FixedRate(1), LookAhead(3)}},
                  {Binding{"firsts", Firsts}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const marks = getInputStreamSet("marks")[0];
        PabloAST * const index = getInputStreamSet("index")[0];
        // A first code unit: after an index position (or at the start).  Its
        // character's last code unit is the first index position from it.
        PabloAST * const firsts = pb.createInFile(pb.createNot(pb.createAdvance(pb.createNot(index), 1)));
        PabloAST * result = pb.createAnd(index, marks);
        PabloAST * within = pb.createNot(index);
        for (unsigned k = 1; k <= 3; ++k) {
            result = pb.createOr(result, pb.createAnd(within, pb.createAnd(pb.createLookahead(index, k), pb.createLookahead(marks, k))));
            within = pb.createAnd(within, pb.createNot(pb.createLookahead(index, k)));
        }
        writeOutputStreamSet("firsts", std::vector<PabloAST *>{pb.createAnd(firsts, result)});
    }
};

// The code units of the characters of a class, given the class marked at the
// first code units of its characters and the index of their last code units:
// from each first code unit through the next index position.  complement: the
// code units of the characters not marked (where the marked class is the
// complement of the class, without U+FFFD, so that the code units of each
// maximal ill-formed subpart of the input, U+FFFD, are those of the class).
class UTF8ClassFill final : public pablo::PabloKernel {
public:
    UTF8ClassFill(LLVMTypeSystemInterface & ts, StreamSet * Firsts, StreamSet * Index, StreamSet * Fill, bool complement)
    : PabloKernel(ts, std::string("UTF8ClassFill") + (complement ? "_c" : ""),
                  {Binding{"firsts", Firsts}, Binding{"index", Index}}, {Binding{"fill", Fill}}),
      mComplement(complement) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const firsts = getInputStreamSet("firsts")[0];
        PabloAST * const notIndex = pb.createNot(getInputStreamSet("index")[0]);
        // (A character of several code units: its first code unit is not an
        // index position, and MatchStar reaches its last.)
        PabloAST * fill = pb.createOr(firsts, pb.createMatchStar(pb.createAnd(firsts, notIndex), notIndex));
        if (mComplement) fill = pb.createInFile(pb.createNot(fill));
        writeOutputStreamSet("fill", std::vector<PabloAST *>{fill});
    }
private:
    const bool mComplement;
};

StreamSet * RE_PipelineBuilder::firstCodeUnits(StreamSet * marks, StreamSet * firsts) {
    if (firsts == nullptr) firsts = mPB.CreateStreamSet(1);
    if (clusterUnits()) {
        // (A cluster has any number of characters.)
        StreamSet * const atClusters = mPB.CreateStreamSet(1);
        FilterByMask(mPB, mCtxt.mIndexStream, marks, atClusters);
        SpreadByMask(mPB, mCharacters->clusterStarts, atClusters, firsts);
    } else {
        mPB.CreateKernelCall<FirstCodeUnits>(marks, mCtxt.mIndexStream, firsts);
    }
    return firsts;
}

// A character step of a lookahead chain on the code units: the last code
// units of the characters of the class (its fill at the index positions)
// followed by a position of H (if given).
class CodeUnitChainCharacter final : public pablo::PabloKernel {
public:
    CodeUnitChainCharacter(LLVMTypeSystemInterface & ts, StreamSet * Fill, StreamSet * Index, StreamSet * H, StreamSet * Lasts)
    : PabloKernel(ts, std::string("CodeUnitChainCharacter") + (H ? "_H" : ""),
                  [&] {
                      Bindings inputs{Binding{"fill", Fill}, Binding{"index", Index}};
                      if (H) inputs.emplace_back("H", H, FixedRate(1), LookAhead(1));
                      return inputs;
                  }(),
                  {Binding{"lasts", Lasts}}),
      mHasH(H != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * lasts = pb.createAnd(getInputStreamSet("fill")[0], getInputStreamSet("index")[0]);
        if (mHasH) lasts = pb.createAnd(lasts, pb.createLookahead(getInputStreamSet("H")[0], 1));
        writeOutputStreamSet("lasts", std::vector<PabloAST *>{lasts});
    }
private:
    const bool mHasH;
};

// The fill, starts and ends of a class of one-character strings on the code
// units (see StringClassStarIndex): the code units of its characters, outside
// the region follows, their first and their last code units.
class CodeUnitFillStartsEnds final : public pablo::PabloKernel {
public:
    CodeUnitFillStartsEnds(LLVMTypeSystemInterface & ts, StreamSet * Fill, StreamSet * Index, StreamSet * follows, StreamSet * FSE)
    : PabloKernel(ts, std::string("CodeUnitFillStartsEnds") + (follows ? "_f" : ""),
                  [&] {
                      Bindings inputs{Binding{"fill", Fill}, Binding{"index", Index}};
                      if (follows) inputs.emplace_back("follows", follows);
                      return inputs;
                  }(),
                  {Binding{"fillStartsEnds", FSE}}),
      mHasFollows(follows != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * fill = getInputStreamSet("fill")[0];
        if (mHasFollows) fill = pb.createAnd(fill, pb.createNot(getInputStreamSet("follows")[0]));
        PabloAST * const index = getInputStreamSet("index")[0];
        PabloAST * const charStarts = pb.createInFile(pb.createNot(pb.createAdvance(pb.createNot(index), 1)));
        writeOutputStreamSet("fillStartsEnds", std::vector<PabloAST *>{fill, pb.createAnd(fill, charStarts), pb.createAnd(fill, index)});
    }
private:
    const bool mHasFollows;
};

// The positions of a stream at the first code units of characters (or, with
// no stream, all of them), other than those of excluded (if given).
class AtCharacterStarts final : public pablo::PabloKernel {
public:
    AtCharacterStarts(LLVMTypeSystemInterface & ts, StreamSet * Marks, StreamSet * Index, StreamSet * Result,
                      StreamSet * Excluded = nullptr)
    : PabloKernel(ts, std::string("AtCharacterStarts") + (Marks ? "" : "_all") + (Excluded ? "_x" : ""),
                  [&] {
                      Bindings inputs{Binding{"index", Index}};
                      if (Marks) inputs.emplace_back("marks", Marks);
                      if (Excluded) inputs.emplace_back("excluded", Excluded);
                      return inputs;
                  }(),
                  {Binding{"result", Result}}),
      mHasMarks(Marks != nullptr), mHasExcluded(Excluded != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const index = getInputStreamSet("index")[0];
        PabloAST * result = pb.createInFile(pb.createNot(pb.createAdvance(pb.createNot(index), 1)));
        if (mHasMarks) result = pb.createAnd(result, getInputStreamSet("marks")[0]);
        if (mHasExcluded) result = pb.createAnd(result, pb.createNot(getInputStreamSet("excluded")[0]));
        writeOutputStreamSet("result", std::vector<PabloAST *>{result});
    }
private:
    const bool mHasMarks;
    const bool mHasExcluded;
};

// The leading star of C{lb,} E (StartsStrategy::LeadingStar, see
// leadingStarStarts).  With B' the positions of C other than region follows
// and H the starts of the matches of E, Hp marks the starts of E preceded by
// a position of B' (those that the star extends back), and index the first
// position of each run of B' together with Hp.  Shifting Hp back along the
// index (IndexedShiftBack) moves each such start to the start of its run of
// B', or to the start of E before it within that run.
class LeadingStarIndex final : public pablo::PabloKernel {
public:
    LeadingStarIndex(LLVMTypeSystemInterface & ts, StreamSet * B, StreamSet * breaks, StreamSet * H,
                     StreamSet * index, StreamSet * Hp)
    : PabloKernel(ts, std::string("LeadingStarIndex") + (breaks ? "_br" : ""),
                  [&] {
                      Bindings inputs{Binding{"B", B}, Binding{"H", H}};
                      if (breaks) inputs.emplace_back("breaks", breaks);
                      return inputs;
                  }(),
                  {Binding{"index", index}, Binding{"Hp", Hp}}),
      mHasBreaks(breaks != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * Bp = getInputStreamSet("B")[0];
        if (mHasBreaks) Bp = pb.createAnd(Bp, pb.createNot(getInputStreamSet("breaks")[0]));
        PabloAST * const afterB = pb.createAdvance(Bp, 1);
        PabloAST * const Hp = pb.createAnd(getInputStreamSet("H")[0], afterB);
        PabloAST * const runStarts = pb.createAnd(Bp, pb.createNot(afterB));
        writeOutputStreamSet("index", std::vector<PabloAST *>{pb.createOr(runStarts, Hp)});
        writeOutputStreamSet("Hp", std::vector<PabloAST *>{Hp});
    }
private:
    const bool mHasBreaks;
};

// The starts of C* E: the starts of E (H), and the positions from each
// position of Q (Hp moved back, see LeadingStarIndex) through the start of E
// it was moved from.  From Q, a MatchStar through B' stops at the first start
// of E preceded by B' that is not itself a position of Q (a start of E that
// is in Q begins the extension of a later one, through which the MatchStar
// continues): each position reached is followed by positions of B' up to a
// start of E.  For C{lb,} E with lb > 0, those of them preceded by lb
// positions of B', to be shifted back by lb (one position per character).
class LeadingStarStarts final : public pablo::PabloKernel {
public:
    LeadingStarStarts(LLVMTypeSystemInterface & ts, unsigned lb, StreamSet * B, StreamSet * breaks, StreamSet * H,
                      StreamSet * Q, StreamSet * starts)
    : PabloKernel(ts, "LeadingStarStarts" + std::to_string(lb) + (breaks ? "_br" : ""),
                  [&] {
                      Bindings inputs{Binding{"B", B}, Binding{"H", H}, Binding{"Q", Q}};
                      if (breaks) inputs.emplace_back("breaks", breaks);
                      return inputs;
                  }(),
                  {Binding{"starts", starts}}),
      mLB(lb), mHasBreaks(breaks != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * Bp = getInputStreamSet("B")[0];
        if (mHasBreaks) Bp = pb.createAnd(Bp, pb.createNot(getInputStreamSet("breaks")[0]));
        PabloAST * const H = getInputStreamSet("H")[0];
        PabloAST * const Q = getInputStreamSet("Q")[0];
        PabloAST * const Hp = pb.createAnd(H, pb.createAdvance(Bp, 1));
        PabloAST * const through = pb.createAnd(Bp, pb.createOr(pb.createNot(Hp), Q));
        PabloAST * starts = pb.createOr(H, pb.createMatchStar(Q, through));
        for (unsigned i = 1; i <= mLB; ++i) starts = pb.createAnd(starts, pb.createAdvance(Bp, i));
        writeOutputStreamSet("starts", std::vector<PabloAST *>{starts});
    }
private:
    const unsigned mLB;
    const bool mHasBreaks;
};

StreamSet * RE_PipelineBuilder::codeUnitClassFill(CC * cc) {
    if (clusterUnits()) {
        // The characters of each cluster of the class, from its code at the last.
        StreamSet * const lasts = mPB.CreateStreamSet(1);
        compileClasses({cc}, lasts);
        StreamSet * const filled = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<UTF8ClassFill>(firstCodeUnits(lasts), mCtxt.mIndexStream, filled, false);
        return filled;
    }
    // A class with U+FFFD is the complement of the fill of its complement
    // (without U+FFFD): each maximal ill-formed subpart of the input is the
    // character U+FFFD (see UTF8_index).
    const bool complement = cc->contains(0xFFFD);
    CC * const marked = complement ? makeCC(UCD::UnicodeSet(0, UCD::UNICODE_MAX) - *cc, &cc::Unicode) : cc;
    StreamSet * const firsts = mPB.CreateStreamSet(1);
    mPB.CreateKernelFamilyCall<CharClassesKernel>(std::vector<CC *>{marked}, codeUnitBasis(), firsts, pablo::BitMovementMode::LookAhead);
    StreamSet * const fill = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<UTF8ClassFill>(firsts, mCtxt.mIndexStream, fill, complement);
    return fill;
}

StreamSet * RE_PipelineBuilder::codeUnitChainStarts(const std::vector<CodeUnitChainStep> & steps) {
    using Kind = CodeUnitChainStep::Kind;
    StreamSet * const index = mCtxt.mIndexStream;
    StreamSet * const follows = mCtxt.mMatchFollows;
    StreamSet * H = nullptr;    // where the rest of the chain holds, at first code units (nullptr: everywhere)
    for (auto step = steps.rbegin(); step != steps.rend(); ++step) {
        if (step->kind == Kind::End) {
            if (follows == nullptr) {
                llvm::report_fatal_error("A lookahead ending with the end of the text requires match regions");
            }
            H = follows;
            continue;
        }
        if (step->kind == Kind::Assertions) {
            // (The fill of a class at the first code unit of a character: the
            // character is of the class.)
            std::vector<StreamSet *> classes;
            std::vector<bool> negated;
            for (const auto & a : step->assertions) {
                classes.push_back(codeUnitClassFill(a.first));
                negated.push_back(a.second);
            }
            StreamSet * const holds = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<ChainAssertionEnd>(classes, negated, follows, H, holds);
            H = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<AtCharacterStarts>(holds, index, H);
            continue;
        }
        StreamSet * const fill = codeUnitClassFill(step->cc);
        if (step->kind == Kind::Character) {
            // (Not a character at a region follow: a match lies within its region.)
            StreamSet * const lasts = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<CodeUnitChainCharacter>(fill, index, H, lasts);
            StreamSet * const firsts = firstCodeUnits(lasts);
            if (follows) {
                H = mPB.CreateStreamSet(1);
                mPB.CreateKernelCall<AtCharacterStarts>(firsts, index, H, follows);
            } else {
                H = firsts;
            }
            continue;
        }
        if (H == nullptr) continue;     // (a star with nothing after it holds everywhere)
        StreamSet * result = mPB.CreateStreamSet(1);
        if (step->kind == Kind::Star) {
            // A run of the class (disjoint from the rest), as in chainMatchStarts.
            StreamSet * const runIndex = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<StarLookaheadIndex>(fill, follows, runIndex);
            StreamSet * const runStarts = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<IndexedShiftBack>(runIndex, H, runStarts, IndexedShiftBack::FirstMarker::MayBeLost);
            mPB.CreateKernelCall<StarLookaheadSpans>(0, fill, follows, runStarts, H, result);
        } else {
            // A class of one-character strings (see StringClassStarIndex).
            StreamSet * const fse = mPB.CreateStreamSet(3);
            mPB.CreateKernelCall<CodeUnitFillStartsEnds>(fill, index, follows, fse);
            StreamSet * const starIndex = mPB.CreateStreamSet(1);
            StreamSet * const good = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<StringClassStarIndex>(fse, H, follows, starIndex, good);
            StreamSet * const goodNext = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<IndexedShiftBack>(starIndex, good, goodNext);
            mPB.CreateKernelCall<StringClassStarSpans>(step->lb, fse, H, starIndex, goodNext, result);
        }
        H = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<AtCharacterStarts>(result, index, H);
    }
    if (H == nullptr) {
        H = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<AtCharacterStarts>(nullptr, index, H);
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("codeUnitChainStarts", H);
    }
    return H;
}

StreamSet * RE_PipelineBuilder::unicodeIndexedStarts(RE * re) {
    if (!clusterUnits() && ((mCtxt.mCodeUnitAlphabet != &cc::UTF8) || (mU8Index == nullptr))) {
        llvm::report_fatal_error("unicodeIndexedStarts: for an indexed mode only");
    }
    // The same text (as extended, if it is), basis, index and match regions:
    // its positions are the characters of this one, so that its starts are
    // spread back by the index.
    RE_context context{&cc::UTF8, mCtxt.mCodeUnitStream, mFinalMatchStarts, mFinalMatchFollows};
    if (clusterUnits()) context = textAtClusters();
    RE_PipelineBuilder nested(mPB, context);
    if (clusterUnits()) {
        nested.mCharacters = mCharacters;
    } else {
        nested.setU8IndexHint(mU8Index);
    }
    RE_ModeOptions opts = mModeOptions;
    opts.ofClusters = clusterUnits();
    opts.goal = RE_Goal::MatchStarts;
    opts.forceUnicodeIndexing = true;
    opts.forcedMode = RE_ForcedMode::Auto;
    opts.reversal = false;  // (see UnicodeLookaheadNamer)
    opts.partialSpans = false;
    opts.spansComputed = false;
    PreparedRE prepared;
    prepared.re = re;
    prepared.mode = RE_Mode{&cc::Unicode, &cc::Unicode};
    prepared.options = opts;
    StreamSet * const charStarts = mPB.CreateStreamSet(1);
    nested.matchStartsPipeline(prepared, charStarts);
    StreamSet * firsts = nullptr;
    if (clusterUnits()) {
        firsts = mPB.CreateStreamSet(1);
        SpreadByMask(mPB, mCharacters->clusterStarts, charStarts, firsts);
    } else {
        StreamSet * const atLast = mPB.CreateStreamSet(1);
        SpreadByMask(mPB, mU8Index, charStarts, atLast);
        firsts = firstCodeUnits(atLast);
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("unicodeIndexedStarts", firsts);
    }
    return firsts;
}

StreamSet * RE_PipelineBuilder::nextCodeUnitEnds(StreamSet * ends, unsigned offset) {
    if ((offset == 0) || (mCtxt.mIndexStream == nullptr) ||
        !cc::isIndexed(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet)) return ends;
    return firstCodeUnits(ends);
}

// In the UTF-8 indexed mode, a unique prefix (ParseUniquePrefix) ends where
// a character does: an external at the start of an RE is matched at the last
// code units of characters (RE_Block_Compiler::compileName, mMatchable), so a
// prefix ending within a character (the first code unit of é) would match
// nowhere.  The prefix is extended over the continuation bytes that begin the
// suffix (a longer prefix is unique too); the suffix may become empty.
static bool isContinuationClass(RE * re) {
    const CC * const cc = dyn_cast<CC>(re);
    return cc && (cc->getAlphabet() == &cc::UTF8) && !cc->empty() &&
           (cc->min_codepoint() >= 0x80) && (cc->max_codepoint() <= 0xBF);
}

static void prefixToCharacter(RE *& prefix, RE *& suffix) {
    std::vector<RE *> p, s;
    if (Seq * const ps = dyn_cast<Seq>(prefix)) p.assign(ps->begin(), ps->end()); else p.push_back(prefix);
    if (Seq * const ss = dyn_cast<Seq>(suffix)) s.assign(ss->begin(), ss->end()); else s.push_back(suffix);
    size_t k = 0;
    while ((k < s.size()) && isContinuationClass(s[k])) p.push_back(s[k++]);
    if (k == 0) return;
    prefix = makeSeq(p.begin(), p.end());
    suffix = makeSeq(s.begin() + k, s.end());
}

struct SpanPlan;
// Whether P R{m,n} S has spans (and starts) found from its filtered
// repetition, and the plan (see planFilteredRepetitionSpans).
static bool planFilteredRepetitionSpans(RE * re, const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet,
                                        SpanPlan & plan, std::string & why);
// Whether P Y S has spans (and starts) found from the ends of P Y, P unique in
// P Y (see parsePrefixBeforeSuffix), and the plan (fixedUnits: P of a fixed
// length in code units also in the UTF-8 indexed mode, for starts).
static bool planPrefixBeforeSuffixSpans(RE * re, const cc::Alphabet * codeUnitAlphabet, bool indexed,
                                        SpanPlan & plan, std::string & why, bool fixedUnits);
// The note and the decisions within a plan of a prefix unique before the
// suffix (see spanDecision).
static void prefixBeforeSuffixParts(const SpanPlan & plan, const cc::Alphabet * codeUnitAlphabet,
                                    const cc::Alphabet * indexingAlphabet, RE_Decision & d);
// The decisions within a filtered repetition plan (see spanDecision).
static void filteredRepetitionParts(const SpanPlan & plan, const cc::Alphabet * codeUnitAlphabet,
                                    const cc::Alphabet * indexingAlphabet, std::vector<RE_Decision> & parts);

// The plan of a lookahead named as an external (by LookAheadNamer or
// ReversedLookaheadNamer), of a nonzero maximum length: the starts of the
// matches of its asserted RE, by the first strategy that applies:
//   Reversal:     named for it (LArev_, see reversedStarts);
//   FixedLength:  the ends of the asserted RE (offset by its length);
//   UniquePrefix: the asserted RE begins with a named unique prefix of fixed
//                 length (see uniquePrefixEndsBack);
//   Chain:        a lookahead chain (parseLookaheadChain, chainMatchStarts),
//                 with Unicode code units.
// (The ends of the asserted RE are those of one RE kernel.)
//   FilteredRepetition: (in place of reversal) P R{m,n} S with R filtered
//                 (see filteredRepetitionStarts).
//   UnicodeIndexed: (the UTF-8 indexed mode) named for it (LAuni_, see
//                 unicodeIndexedStarts).
//   PrefixBeforeSuffix: named for it (LApys_, see LookAheadNamer): P Y S, P
//                 unique in P Y (see prefixBeforeSuffixStarts).
enum class LookaheadStrategy {Reversal, FixedLength, UniquePrefix, Chain, FilteredRepetition, UnicodeIndexed,
                              PrefixBeforeSuffix};

struct LookaheadPlan {
    Name * name = nullptr;
    Assertion * assertion = nullptr;
    RE * asserted = nullptr;
    bool negated = false;
    std::pair<int, int> length;
    LookaheadStrategy strategy = LookaheadStrategy::FixedLength;
    Name * prefixName = nullptr;                // UniquePrefix
    std::vector<LookaheadSegment> segments;     // Chain
    std::vector<CodeUnitChainStep> codeUnitSteps;   // Chain, on the code units (the UTF-8 indexed mode)
    std::shared_ptr<SpanPlan> filtered;         // FilteredRepetition, PrefixBeforeSuffix (its plan)
    // Why the strategy does not apply (a chain that does not parse), if so.
    std::string unsupported;
    std::vector<std::string> rejected;
};

// Is the name that of a lookahead whose starts are found (see LookaheadPlan)?
static bool isLookaheadExternal(Name * n, const cc::Alphabet * lengthAlphabet) {
    Assertion * const a = dyn_cast_or_null<Assertion>(n->getDefinition());
    if ((a == nullptr) || (a->getKind() != Assertion::Kind::LookAhead)) return false;
    if (n->getFullName().compare(0, ReversedLookaheadPrefix.size(), ReversedLookaheadPrefix) == 0) return true;
    if (n->getFullName().compare(0, UnicodeLookaheadPrefix.size(), UnicodeLookaheadPrefix) == 0) return true;
    if (n->getFullName().compare(0, CodeUnitChainPrefix.size(), CodeUnitChainPrefix) == 0) return true;
    return getLengthRange(a->getAsserted(), lengthAlphabet).second > 0;
}

static LookaheadPlan planLookahead(Name * n, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet);

static LookaheadPlan planLookaheadDefinition(Name * n, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet) {
    LookaheadPlan plan;
    plan.name = n;
    plan.assertion = cast<Assertion>(n->getDefinition());
    plan.asserted = plan.assertion->getAsserted();
    plan.negated = (plan.assertion->getSense() == Assertion::Sense::Negative);
    plan.length = getLengthRange(plan.asserted, lengthAlphabet);
    const auto & r = plan.length;
    const std::string lengths = std::to_string(r.first) + " to " +
                                ((r.second == INT_MAX) ? std::string("unbounded") : std::to_string(r.second));
    if (n->getFullName().compare(0, UnicodeLookaheadPrefix.size(), UnicodeLookaheadPrefix) == 0) {
        plan.strategy = LookaheadStrategy::UnicodeIndexed;
        plan.rejected.push_back("the UTF-8 indexed mode: one position per character is needed "
                                "(of lengths " + lengths + " in characters, see UnicodeLookaheadNamer)");
        return plan;
    }
    if (n->getFullName().compare(0, ReversedLookaheadPrefix.size(), ReversedLookaheadPrefix) == 0) {
        plan.strategy = LookaheadStrategy::Reversal;
        plan.rejected.push_back("fixed length: of lengths " + lengths);
        plan.rejected.push_back("a unique prefix or a lookahead chain (see ReversedLookaheadNamer)");
        return plan;  // (a filtered repetition is tried first, see planLookahead)
    }
    if (n->getFullName().compare(0, LookaheadPrefixSuffixPrefix.size(), LookaheadPrefixSuffixPrefix) == 0) {
        plan.strategy = LookaheadStrategy::PrefixBeforeSuffix;
        plan.rejected.push_back("fixed length: of lengths " + lengths);
        plan.rejected.push_back("a unique prefix: none of a fixed length");
        auto pys = std::make_shared<SpanPlan>();
        const bool indexed = cc::isIndexed(lengthAlphabet, codeUnitAlphabet);
        std::string why;
        if (planPrefixBeforeSuffixSpans(plan.asserted, codeUnitAlphabet, indexed, *pys, why, true)) {
            plan.filtered = pys;
        } else {
            plan.unsupported = "a prefix unique before the suffix: " + why;
        }
        return plan;
    }
    if ((n->getFullName().compare(0, CodeUnitChainPrefix.size(), CodeUnitChainPrefix) == 0) &&
            parseCodeUnitChain(plan.asserted, plan.codeUnitSteps)) {
        // The UTF-8 indexed mode: a chain on the code units (named as written,
        // see UnicodeLookaheadNamer).
        plan.rejected.push_back("fixed length or a unique prefix: one position per character is needed "
                                "(of lengths " + lengths + " in characters)");
        plan.strategy = LookaheadStrategy::Chain;
        return plan;
    }
    if (r.first == r.second) {
        plan.strategy = LookaheadStrategy::FixedLength;
        return plan;
    }
    plan.rejected.push_back("fixed length: of lengths " + lengths);
    if (Name * const prefix = dyn_cast_or_null<Name>(startsPrefix(plan.asserted))) {
        plan.strategy = LookaheadStrategy::UniquePrefix;
        plan.prefixName = prefix;
        if (getLengthRange(prefix, lengthAlphabet).first != getLengthRange(prefix, lengthAlphabet).second) {
            plan.unsupported = "Expecting a fixed length unique prefix";
        }
        return plan;
    }
    plan.rejected.push_back("a unique prefix: none named");
    plan.strategy = LookaheadStrategy::Chain;
    if ((codeUnitAlphabet != &cc::Unicode) || !parseLookaheadChain(plan.asserted, lengthAlphabet, plan.segments)) {
        plan.unsupported = "Unsupported lookahead assertion: " + Printer_RE::PrintRE(plan.asserted);
    }
    return plan;
}

// The plan of an external: a name read by the RE compiler as a stream of
// its own (see ExternalStream), computed by the first that applies:
//   Client:      given by the client (no definition, see
//                RE_context::externals);
//   Class:       a class named by VariableLengthCCNamer (of characters of
//                several UTF-8 lengths), by CharClassesKernel (see
//                applyModePasses);
//   StringClass: a repetition of a string class named by StringClassRepNamer:
//                the fill, starts and ends of the class, or only the ends of
//                a single string (StringClassEnds, StringClassSpans);
//   FilteredRepetition: a repetition filtered by the occurrences of its
//                characteristic subexpression (see filteredRepetition and
//                planEnds);
//   Reference:   a back reference to a capture of fixed length at a fixed
//                distance (see compileReference);
//   Property, Boundary: a codepoint property (of length 1) or a boundary
//                property (zero width), see compileProperty;
//   Lookahead:   a lookahead of nonzero maximum length (see LookaheadPlan);
//   Kernel:      the ends of the definition by one RE kernel: zero width, of
//                fixed length (counted in characters in the UTF-8 indexed
//                mode, see fixedCharacters) or end-indexed.
// (The externals of Class, StringClass and FilteredRepetition are
// computed before they are read; if not, they are computed as by Kernel.)
enum class ExternalStrategy {Client, Class, StringClass, FilteredRepetition, Reference, Property, Boundary, Lookahead,
                             Kernel};

static const std::string FilteredRepetitionPrefix = "FilteredRep_";

// The names of the externals computed by the mode passes (see applyModePasses).
struct ModeExternals {
    std::set<std::string> classes;
    std::set<std::string> stringClasses;
};

struct ExternalPlan {
    Name * name = nullptr;
    ExternalStrategy strategy = ExternalStrategy::Kernel;
    LookaheadPlan lookahead;                // Lookahead
    // Kernel (and the strategies computed before): the lengths of the
    // matches (in code units, or in characters), and the offset of the marks.
    std::pair<int, int> length{0, 0};
    bool characters = false;
    unsigned offset = 0;
};

// indexed: with an index stream (the UTF-8 indexed mode).
static ExternalPlan planExternal(Name * n, const ModeExternals & named, const cc::Alphabet * lengthAlphabet,
                                 const cc::Alphabet * codeUnitAlphabet, bool indexed) {
    ExternalPlan plan;
    plan.name = n;
    RE * const defn = n->getDefinition();
    if (defn == nullptr) {
        plan.strategy = ExternalStrategy::Client;
        return plan;
    }
    const std::string name = n->getFullName();
    if (PropertyExpression * pe = dyn_cast<PropertyExpression>(defn)) {
        plan.strategy = (pe->getKind() == PropertyExpression::Kind::Codepoint) ? ExternalStrategy::Property
                                                                              : ExternalStrategy::Boundary;
        plan.length = (plan.strategy == ExternalStrategy::Property) ? std::make_pair(1, 1) : std::make_pair(0, 0);
        return plan;
    }
    if (isLookaheadExternal(n, lengthAlphabet)) {
        plan.strategy = ExternalStrategy::Lookahead;
        plan.lookahead = planLookahead(n, lengthAlphabet, codeUnitAlphabet);
        plan.length = plan.lookahead.length;
        return plan;
    }
    if (named.classes.count(name)) {
        plan.strategy = ExternalStrategy::Class;
    } else if (named.stringClasses.count(name)) {
        plan.strategy = ExternalStrategy::StringClass;
    } else if (name.compare(0, FilteredRepetitionPrefix.size(), FilteredRepetitionPrefix) == 0) {
        plan.strategy = ExternalStrategy::FilteredRepetition;
    } else if (isa<Reference>(defn)) {
        plan.strategy = ExternalStrategy::Reference;
    }
    plan.offset = grepOffset(defn, indexed);
    plan.length = getLengthRange(defn, codeUnitAlphabet);
    const auto & r = plan.length;
    if ((r.first == r.second) && (r.second > 1) && indexed) {
        const int characters = fixedCharacters(defn);
        if (characters > 0) {
            plan.length = std::make_pair(characters, characters);
            plan.characters = true;
        }
    }
    return plan;
}

// The minimum length of a compiled external in code units, the positions of
// its stream and of the spans and starts computed from it.  In the UTF-8
// indexed mode, planExternal records the length of an external fixed in code
// units and of several characters in characters, as the RE compiler steps it
// (an Advance by the index), not in code units (tʼːwa: 5 characters, 7 bytes;
// xlit's hybrid spans of am_FONIPA-am, a span of 5 bytes lost the t).
int RE_PipelineBuilder::externalCodeUnits(Name * n) const {
    auto f = mCtxt.mExternals.find(n->getFullName());
    assert(f != mCtxt.mExternals.end());
    RE * const defn = n->getDefinition();
    if ((mCtxt.mIndexStream != nullptr) && (defn != nullptr)) {
        const auto units = getLengthRange(defn, mCtxt.mCodeUnitAlphabet);
        if (units.first == units.second) return units.first;
    }
    return f->second.lgthRange.first;
}

void RE_PipelineBuilder::compileExternal(Name * n) {
    auto name = n->getFullName();
    auto f = mCtxt.mExternals.find(name);
    if (f != mCtxt.mExternals.end()) {
        // already compiled.
        return;
    }
    RE * defn = n->getDefinition();
    if (defn == nullptr) {
        llvm::report_fatal_error("RE_PipelineBuilder: Name is undefined.");
    }
    //  A positive lookaround is a context, compiled without the text mask (see
    //  RE_context::textMask); the starts of a negative lookahead of variable
    //  length are not found by the RE compiler (see textMaskFailures).
    StreamSet * const textMask = mCtxt.mTextMask;
    if (textMask && isa<Assertion>(defn)) {
        Assertion * const a = cast<Assertion>(defn);
        if (a->getSense() == Assertion::Sense::Positive) {
            mCtxt.mTextMask = nullptr;
            compileExternal(n);
            mCtxt.mTextMask = textMask;
            return;
        }
        const auto r = getLengthRange(a->getAsserted(), mCtxt.mLengthAlphabet);
        if ((a->getKind() == Assertion::Kind::LookAhead) && (r.first != r.second)) {
            llvm::report_fatal_error("RE_PipelineBuilder: a negative lookahead of variable length within a text mask");
        }
    }
    const ModeExternals named{mNamedClasses, mNamedStringClasses};
    const ExternalPlan ext = planExternal(n, named, mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet,
                                          mCtxt.mIndexStream != nullptr);
    if ((ext.strategy == ExternalStrategy::Property) || (ext.strategy == ExternalStrategy::Boundary)) {
        compileProperty(cast<PropertyExpression>(defn));
        return;
    }
    if (ext.strategy == ExternalStrategy::Reference) {
        compileReference(n);
        return;
    }
    const bool lookahead = (ext.strategy == ExternalStrategy::Lookahead);
    const LookaheadPlan & plan = ext.lookahead;
    if (lookahead && (plan.strategy == LookaheadStrategy::UnicodeIndexed)) {
        // A lookahead of the UTF-8 indexed mode that needs one position per
        // character: the starts of the matches of its asserted RE, at the
        // first code units of their first characters.
        StreamSet * const starts = unicodeIndexedStarts(plan.asserted);
        addExternal(name, ExternalStream{ExternalStreamKind::StartIndexed, 1, plan.length, starts, plan.negated});
        return;
    }
    if (lookahead && (plan.strategy == LookaheadStrategy::Reversal)) {
        // A lookahead matched by reversal (see ReversedLookaheadNamer): the
        // starts of the matches of its asserted RE, at their first characters.
        // (Found already by whole-text reversal, see ReversalStages.)
        StreamSet * starts = nullptr;
        if (mReversalStages) {
            const auto & bodies = mReversalStages->mBodies;
            // (Starts found only where an RE tests its lookaheads are for the
            // ends of that RE, see reversalMask.)
            const bool tested = !mReversalStages->mTestingRE.empty();
            const bool usable = !tested || (mTestingRE && (Printer_RE::PrintRE(mTestingRE) == mReversalStages->mTestingRE));
            for (unsigned i = 0; usable && (i < bodies.size()); ++i) {
                if (bodies[i].name == name) starts = streamutils::Select(mPB, mReversalResults, std::vector<uint32_t>{i});
            }
        }
        if (starts == nullptr) {
            starts = mPB.CreateStreamSet(1);
            reversedStarts(plan.asserted, starts, n);
        } else if (!mReversalStages->mTestingRE.empty()) {
            mFilteredLookaheads.push_back(name);
        }
        addExternal(name, ExternalStream{ExternalStreamKind::StartIndexed, 1, plan.length, starts, plan.negated});
        return;
    }
    //
    // The defining expression can now be compiled.  In most cases,
    // a single RE_Kernel can be used.   However, for lookahead
    // assertions (other than zero-width ones), the starts of the matches
    // of the asserted expression are needed (see lookaheadStarts).
    //  Need to compile this defn.   Make sure all referenced externals
    //  are compiled first: for a lookahead chain, those of the kernels of its
    //  segments, as they are made (see chainMatchStarts), as the chain may
    //  not use the others (the guards of its string classes, assertions
    //  before the end of the text).
    const bool chain = lookahead && (plan.strategy == LookaheadStrategy::Chain);
    if (!chain) prepareExternals(defn);
    if (!lookahead) {
        // Not a lookahead; compile using a single kernel call.
        StreamSet * extStrm = mPB.CreateStreamSet(1);
        mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, defn, extStrm);
        const auto r = ext.length;
        if (r.second == 0) {
            addExternal(name, ExternalStream{ExternalStreamKind::ZeroWidth, 1, r, extStrm});
        } else if (r.first == r.second) {
            addExternal(name, ExternalStream{ExternalStreamKind::FixedLength, ext.offset, r, extStrm});
        } else {
            addExternal(name, ExternalStream{ExternalStreamKind::EndIndexed, ext.offset, r, extStrm});
        }
    } else {
        // The external stream marks where the positive lookahead holds, for
        // either sense; negative lookaheads are negated where the stream is
        // read, so that they also hold for positions whose lookahead extends
        // past the end of the data.  The sense is part of the RE_Kernel signature.
        RE * asserted = plan.asserted;
        const bool negated = plan.negated;
        const auto r = plan.length;
        MatchStarts starts = lookaheadStarts(plan);
        // In the UTF-8 indexed mode, the offset counts the positions of the RE
        // as compiled: a code unit for each of its UTF-8 classes, but a
        // character for each of its classes of characters of several UTF-8
        // lengths (named, see VariableLengthCCNamer), while the readers of the
        // external (RE_Compiler) count it in code units.  Where the code units
        // of the matched part vary, the marks (at the last code unit of that
        // part) are moved to the first code units of the starts, with offset 1.
        RE * const measured = (r.first == r.second) ? asserted : startsPrefix(asserted);
        const int characters = measured ? fixedCharacters(measured) : -1;
        const auto units = measured ? getLengthRange(measured, mCtxt.mCodeUnitAlphabet) : std::make_pair(0, 0);
        // (The starts of a chain on the code units are at first code units.)
        if (cc::isIndexed(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet) && (mCtxt.mIndexStream != nullptr)
                && (units.first != units.second) && (characters > 0) && plan.codeUnitSteps.empty()) {
            StreamSet * marks = starts.stream;
            for (int k = 1; k < characters; ++k) {
                StreamSet * const shifted = mPB.CreateStreamSet(1);
                mPB.CreateKernelCall<IndexedShiftBack>(mCtxt.mIndexStream, marks, shifted);
                marks = shifted;
            }
            starts = MatchStarts{firstCodeUnits(marks), 1};
        }
        addExternal(name, ExternalStream{ExternalStreamKind::StartIndexed, starts.offset, r, starts.stream, negated});
    }
}

FilteredRepetitionKernel::FilteredRepetitionKernel(LLVMTypeSystemInterface & ts, int lb, int ub,
                                                   StreamSet * start, StreamSet * step, StreamSet * result)
: PabloKernel(ts, "FilteredRepetition_" + std::to_string(lb) + "_" +
                  ((ub == Rep::UNBOUNDED_REP) ? std::string("inf") : std::to_string(ub)),
              {Binding{"start", start}, Binding{"step", step}},
              {Binding{"result", result}})
, mLB(lb), mUB(ub) {
}

void FilteredRepetitionKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const start = getInputStreamSet("start")[0];
    PabloAST * const step = getInputStreamSet("step")[0];
    PabloAST * atLB = start;
    if (mLB > 1) {
        // The ends of runs of lb-1 steps, by doubling: run marks the ends of
        // runs of j steps.
        const int n = mLB - 1;
        PabloAST * run = step;
        for (int j = 1; j < n; ) {
            const int i = std::min(j, n - j);
            j += i;
            run = pb.createAnd(run, pb.createAdvance(run, i), "steps" + std::to_string(j));
        }
        atLB = pb.createAnd(pb.createAdvance(start, n), run, "atLB");
    }
    PabloAST * result = atLB;
    if (mUB != mLB) {
        // The steps from atLB, through marked steps only: a run of masked
        // positions from a position of atLB (MatchStar also marks the position
        // after the run, which is not one).
        PabloAST * masked = pb.createOr(step, atLB);
        if (mUB != Rep::UNBOUNDED_REP) {
            // At most ub-lb steps from a position of atLB.
            const int n = mUB - mLB;
            PabloAST * within = pb.createOr(atLB, pb.createAdvance(atLB, 1), "within1");
            int i = 1;
            while ((i * 2) < n) {
                within = pb.createOr(within, pb.createAdvance(within, i));
                i *= 2;
            }
            if (i < n) within = pb.createOr(within, pb.createAdvance(within, n - i));
            masked = pb.createAnd(masked, within, "masked");
        }
        result = pb.createAnd(pb.createMatchStar(atLB, masked), masked, "bounded");
    }
    writeOutputStreamSet("result", std::vector<PabloAST *>{result});
}

FilteredReachKernel::FilteredReachKernel(LLVMTypeSystemInterface & ts, unsigned k, StreamSet * marks, StreamSet * reach)
: PabloKernel(ts, "FilteredReach_" + std::to_string(k), {Binding{"marks", marks}}, {Binding{"reach", reach}}), mK(k) {
}

void FilteredReachKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const marks = getInputStreamSet("marks")[0];
    PabloAST * reach = marks;
    if (mK > 0) {
        // Doubling: within covers the distances [0, i].
        reach = pb.createOr(marks, pb.createAdvance(marks, 1), "within1");
        unsigned i = 1;
        while ((i * 2) < mK) {
            reach = pb.createOr(reach, pb.createAdvance(reach, i));
            i *= 2;
        }
        if (i < mK) reach = pb.createOr(reach, pb.createAdvance(reach, mK - i));
    }
    writeOutputStreamSet("reach", std::vector<PabloAST *>{reach});
}

FilteredBackReachStep::FilteredBackReachStep(LLVMTypeSystemInterface & ts, unsigned d, StreamSet * reach,
                                             StreamSet * cont, StreamSet * reach2, StreamSet * cont2)
: PabloKernel(ts, "FilteredBackReach_" + std::to_string(d),
              {Binding{"reach", reach, FixedRate(1), LookAhead(d)}, Binding{"cont", cont, FixedRate(1), LookAhead(d)}},
              {Binding{"reach2", reach2}, Binding{"cont2", cont2}}), mD(d) {
}

void FilteredBackReachStep::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const reach = getInputStreamSet("reach")[0];
    PabloAST * const cont = getInputStreamSet("cont")[0];
    PabloAST * const reach2 = pb.createOr(reach, pb.createAnd(cont, pb.createLookahead(reach, mD)), "reach2");
    PabloAST * const cont2 = pb.createAnd(cont, pb.createLookahead(cont, mD), "cont2");
    writeOutputStreamSet("reach2", std::vector<PabloAST *>{reach2});
    writeOutputStreamSet("cont2", std::vector<PabloAST *>{cont2});
}

static unsigned floorLog2(unsigned x) {
    unsigned k = 0;
    while ((2u << k) <= x) k++;
    return k;
}

static std::string rangesName(const std::vector<std::pair<unsigned, unsigned>> & ranges) {
    std::string name;
    for (const auto & r : ranges) name += "_" + std::to_string(r.first) + "-" + std::to_string(r.second);
    return name;
}

static Bindings filteredRangeInputs(const std::vector<std::pair<unsigned, unsigned>> & ranges, StreamSet * starts,
                                    StreamSet * lasts, const std::vector<StreamSet *> & rangeEnds,
                                    const std::vector<StreamSet *> & reach, const std::vector<StreamSet *> & cont) {
    const unsigned la = ranges.back().second;
    Bindings inputs;
    inputs.emplace_back("starts", starts);
    inputs.emplace_back("lasts", lasts, FixedRate(1), LookAhead(la));
    for (unsigned i = 0; i < rangeEnds.size(); i++) {
        inputs.emplace_back("rangeEnds" + std::to_string(i), rangeEnds[i], FixedRate(1), LookAhead(la));
    }
    for (unsigned k = 0; k < reach.size(); k++) {
        inputs.emplace_back("reach" + std::to_string(k), reach[k], FixedRate(1), LookAhead(la));
        inputs.emplace_back("cont" + std::to_string(k), cont[k], FixedRate(1), LookAhead(la));
    }
    return inputs;
}

FilteredRangeKernel::FilteredRangeKernel(LLVMTypeSystemInterface & ts, std::vector<std::pair<unsigned, unsigned>> ranges,
                                         StreamSet * starts, StreamSet * lasts, std::vector<StreamSet *> rangeEnds,
                                         std::vector<StreamSet *> reach, std::vector<StreamSet *> cont,
                                         StreamSet * firsts, StreamSet * joined)
: PabloKernel(ts, "FilteredRange" + rangesName(ranges) + "_e" + std::to_string(rangeEnds.size()) +
                  "_l" + std::to_string(reach.size()),
              filteredRangeInputs(ranges, starts, lasts, rangeEnds, reach, cont),
              {Binding{"firsts", firsts}, Binding{"joined", joined}})
, mRanges(std::move(ranges)), mLevels(reach.size()) {
    assert(rangeEnds.size() + 1 >= mRanges.size());
}

void FilteredRangeKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const starts = getInputStreamSet("starts")[0];
    PabloAST * const lasts = getInputStreamSet("lasts")[0];
    std::vector<PabloAST *> reach, cont;
    for (unsigned k = 0; k < mLevels; k++) {
        reach.push_back(getInputStreamSet("reach" + std::to_string(k))[0]);
        cont.push_back(getInputStreamSet("cont" + std::to_string(k))[0]);
    }
    auto ahead = [&](PabloAST * s, unsigned o) -> PabloAST * {
        return (o == 0) ? s : pb.createLookahead(s, o);
    };
    // The s steps after position p + o all present.
    auto contAt = [&](unsigned o, unsigned s) -> PabloAST * {
        if (s == 0) return pb.createOnes();
        const unsigned k = floorLog2(s);
        PabloAST * c = ahead(cont[k], o);
        if (s > (1u << k)) c = pb.createAnd(c, ahead(cont[k], o + s - (1u << k)));
        return c;
    };
    // A last within [p + o, p + o + w], the steps between continuous.
    auto reachAt = [&](unsigned o, unsigned w) -> PabloAST * {
        const unsigned k = floorLog2(w + 1);
        PabloAST * r = ahead(reach[k], o);
        const unsigned t = w + 1 - (1u << k);
        if (t > 0) r = pb.createOr(r, pb.createAnd(contAt(o, t), ahead(reach[k], o + t)));
        return r;
    };
    // Forward: the positions within k after a marked one.
    auto within = [&](PabloAST * marks, unsigned k) -> PabloAST * {
        if (k == 0) return marks;
        PabloAST * r = pb.createOr(marks, pb.createAdvance(marks, 1));
        unsigned i = 1;
        while ((i * 2) < k) {
            r = pb.createOr(r, pb.createAdvance(r, i));
            i *= 2;
        }
        if (i < k) r = pb.createOr(r, pb.createAdvance(r, k - i));
        return r;
    };
    PabloAST * firsts = pb.createZeroes();
    PabloAST * joined = pb.createZeroes();
    for (unsigned i = 0; i < mRanges.size(); i++) {
        const unsigned a = mRanges[i].first;
        const unsigned b = mRanges[i].second;
        // The lasts of the matches of a count in [a,b].
        auto lastsAt = [&](unsigned o) -> PabloAST * {
            PabloAST * l = ahead(lasts, o);
            if (mRanges.size() > 1) {
                l = pb.createAnd(l, ahead(getInputStreamSet("rangeEnds" + std::to_string(i))[0], o));
            }
            return l;
        };
        PabloAST * f = nullptr;
        if (a == b) {
            f = lastsAt(a - 1);
        } else {
            // A start with a last of the whole range from a - 1 to b - 1 after
            // it, the steps between continuous: a match of a count in [a,b].
            f = pb.createAnd(starts, pb.createAnd(contAt(0, a - 1), reachAt(a - 1, b - a)));
        }
        firsts = pb.createOr(firsts, f);
        if (a >= 2) {
            // Within a match of a count in [a,b] (b <= 2a - 1), each
            // occurrence but the last is within a - 2 after a first, or within
            // a - 1 before a last.
            joined = pb.createOr(joined, within(f, a - 2));
            if (a != b) joined = pb.createOr(joined, within(lastsAt(a - 1), a - 2));
        }
    }
    writeOutputStreamSet("firsts", std::vector<PabloAST *>{firsts});
    writeOutputStreamSet("joined", std::vector<PabloAST *>{joined});
}

JoinedOccurrenceSpans::JoinedOccurrenceSpans(LLVMTypeSystemInterface & ts, StreamSet * marks, StreamSet * occurrences,
                                             StreamSet * spans)
: PabloKernel(ts, "JoinedOccurrenceSpans", {Binding{"marks", marks}, Binding{"occurrences", occurrences}},
              {Binding{"spans", spans}}) {
}

void JoinedOccurrenceSpans::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const marks = getInputStreamSet("marks")[0];
    PabloAST * const occurrences = getInputStreamSet("occurrences")[0];
    // From the position after each mark through the positions before the next
    // occurrence, and that occurrence (MatchStar stops just after the run).
    PabloAST * const after = pb.createAdvance(marks, 1);
    PabloAST * const spans = pb.createMatchStar(after, pb.createNot(occurrences), "joined");
    writeOutputStreamSet("spans", std::vector<PabloAST *>{pb.createInFile(spans)});
}

// The occurrences from which a last occurrence is reached through linked
// occurrences (P R{m,} S, see filteredMatchStreams), in the positions of the
// occurrences: an unbounded reach back.  An occurrence that is not a last
// reaches one if the next is linked to it (a step) and is a last or reaches one:
// it is before a run of linked occurrences that are not lasts (run) up to a
// linked last (linked).  The starts of these runs that a linked last follows
// are found as those of the lookahead of a star, run* linked (see
// StarLookaheadIndex and StarLookaheadSpans).
class FilteredLastRuns final : public pablo::PabloKernel {
public:
    FilteredLastRuns(LLVMTypeSystemInterface & ts, StreamSet * lasts, StreamSet * step, StreamSet * run, StreamSet * linked)
    : PabloKernel(ts, "FilteredLastRuns", {Binding{"lasts", lasts}, Binding{"step", step}},
                  {Binding{"run", run}, Binding{"linked", linked}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const lasts = getInputStreamSet("lasts")[0];
        PabloAST * const step = getInputStreamSet("step")[0];
        writeOutputStreamSet("run", std::vector<PabloAST *>{pb.createAnd(step, pb.createNot(lasts))});
        writeOutputStreamSet("linked", std::vector<PabloAST *>{pb.createAnd(step, lasts)});
    }
};

// The first occurrences of the matches of P R{m,} S, and those joined to the
// next within a match (see filteredMatchStreams), in the positions of the
// occurrences, given the starts, the steps, the occurrences from which a last
// is reached (reach, but for those not linked to the one before, and not
// lasts: see FilteredLastRuns) and the runs of 2^k steps (cont, as for
// FilteredRangeKernel).  A first: a start with the m - 1 steps after it, and
// a last reached from the occurrence m - 1 after it.  Joined: an occurrence
// reached from a start through steps, whose next occurrence is linked and
// reaches a last.  (Any last of a run is m - 1 or more after the first start
// of the run, so a match runs from it to the last.)
class FilteredUnboundedKernel final : public pablo::PabloKernel {
public:
    FilteredUnboundedKernel(LLVMTypeSystemInterface & ts, unsigned m, StreamSet * starts, StreamSet * step,
                            StreamSet * reach, std::vector<StreamSet *> cont, StreamSet * firsts, StreamSet * joined)
    : PabloKernel(ts, "FilteredUnbounded_" + std::to_string(m) + "_l" + std::to_string(cont.size()),
                  [&] {
                      Bindings inputs{Binding{"starts", starts},
                                      Binding{"step", step, FixedRate(1), LookAhead(std::max(m, 2u))},
                                      Binding{"reach", reach, FixedRate(1), LookAhead(std::max(m, 2u))}};
                      for (unsigned k = 0; k < cont.size(); k++) {
                          inputs.emplace_back("cont" + std::to_string(k), cont[k], FixedRate(1), LookAhead(m));
                      }
                      return inputs;
                  }(),
                  {Binding{"firsts", firsts}, Binding{"joined", joined}}),
      mM(m), mLevels(cont.size()) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const starts = getInputStreamSet("starts")[0];
        PabloAST * const step = getInputStreamSet("step")[0];
        PabloAST * const reach = getInputStreamSet("reach")[0];
        std::vector<PabloAST *> cont;
        for (unsigned k = 0; k < mLevels; k++) cont.push_back(getInputStreamSet("cont" + std::to_string(k))[0]);
        auto ahead = [&](PabloAST * s, unsigned o) -> PabloAST * {
            return (o == 0) ? s : pb.createLookahead(s, o);
        };
        // The s steps after position p all present.
        auto contAt = [&](unsigned s) -> PabloAST * {
            if (s == 0) return pb.createOnes();
            const unsigned k = floorLog2(s);
            PabloAST * c = cont[k];
            if (s > (1u << k)) c = pb.createAnd(c, ahead(cont[k], s - (1u << k)));
            return c;
        };
        // A last reached from position p + o.
        auto reachAt = [&](unsigned o) -> PabloAST * {
            return pb.createOr(ahead(reach, o), pb.createAnd(ahead(step, o + 1), ahead(reach, o + 1)));
        };
        PabloAST * const firsts = pb.createAnd(starts, pb.createAnd(contAt(mM - 1), reachAt(mM - 1)), "firsts");
        PabloAST * const linked = pb.createOr(step, starts);
        PabloAST * const fromStart = pb.createAnd(pb.createMatchStar(starts, linked), linked, "fromStart");
        PabloAST * const joined = pb.createAnd(fromStart, pb.createAnd(ahead(step, 1), reachAt(1)), "joined");
        writeOutputStreamSet("firsts", std::vector<PabloAST *>{firsts});
        writeOutputStreamSet("joined", std::vector<PabloAST *>{joined});
    }
private:
    const unsigned mM;
    const unsigned mLevels;
};

// An RE of CCs (and names defined as CCs) only: compiled to marks at the
// last code units of its matches.
static bool onlyCCs(RE * re) {
    if (isa<CC>(re)) return true;
    if (Name * n = dyn_cast<Name>(re)) return n->getDefinition() && isa<CC>(n->getDefinition());
    if (Seq * s = dyn_cast<Seq>(re)) {
        if (s->empty()) return false;
        for (RE * e : *s) if (!onlyCCs(e)) return false;
        return true;
    }
    if (Alt * a = dyn_cast<Alt>(re)) {
        if (a->empty()) return false;
        for (RE * e : *a) if (!onlyCCs(e)) return false;
        return true;
    }
    return false;
}

//
// The plan of the engine (see RE_Decision): the strategies for the ends, the
// starts and the spans of the matches of an RE as compiled, decided before
// any kernel is made (planEnds, planSpans, planMatchStarts), with the
// strategies rejected and why.  The pipeline methods carry out the plans; the
// preconditions are reported from them (see ModeTransformation::failures).
//

// The plan for the ends of the matches of an RE (see compileMatchEnds).  A
// repetition R{lb,ub} of its main sequence P R{lb,ub} S with a characteristic
// subexpression C (R = E1 C E2, C of classes only), lb >= 1, not of single
// code units, with a bound (ub, or lb if unbounded) of at least
// re::FilteredRepetitionThreshold, is filtered: the RE is compiled as X E2 S,
// where X is the external of P R{lb-1,ub-1} E1 C, its ends bounded by
// FilteredRepetitionKernel in the positions of the occurrences of C (the last
// such repetition; the ends of P E1 C are planned in turn).  In the UTF-8 indexed
// mode (indexingAlphabet not null), C has to be of whole characters.
struct EndsPlan {
    RE * re = nullptr;
    RE * compiled = nullptr;            // the RE compiled for the ends
    Rep * rep = nullptr;                // the repetition filtered, if any
    RE * C = nullptr;
    RE * E1 = nullptr;
    RE * E2 = nullptr;
    RE * step = nullptr;                // C E2 E1 C
    Name * filtered = nullptr;          // X
    std::shared_ptr<EndsPlan> start;    // the ends of P E1 C
    // The large repetitions of the main sequence not filtered, and why.
    std::vector<std::pair<Rep *, std::string>> notFiltered;
};

static EndsPlan planEnds(RE * re, const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet) {
    EndsPlan plan;
    plan.re = re;
    plan.compiled = re;
    if ((re::FilteredRepetitionThreshold == 0) || AlgorithmOptionIsSet(DisableLog2BoundedRepetition)) return plan;
    std::vector<RE *> items;
    if (Seq * s = dyn_cast<Seq>(re)) {
        items.assign(s->begin(), s->end());
    } else {
        items.push_back(re);
    }
    const int threshold = static_cast<int>(re::FilteredRepetitionThreshold);
    for (unsigned k = items.size(); k-- > 0; ) {
        Rep * const rep = dyn_cast<Rep>(items[k]);
        if (rep == nullptr) continue;
        const int lb = rep->getLB();
        const int ub = rep->getUB();
        if (((ub == Rep::UNBOUNDED_REP) ? lb : ub) < threshold) continue;
        if (lb < 1) {
            plan.notFiltered.emplace_back(rep, "a lower bound of 0");
            continue;
        }
        RE * const R = rep->getRE();
        // A repetition of single code units is bounded with ordinary advances
        // by the RE compiler.
        const auto lengths = getLengthRange(R, codeUnitAlphabet);
        if ((lengths.first == 1) && (lengths.second == 1)) {
            plan.notFiltered.emplace_back(rep, "a repetition of single code units (bounded with ordinary advances)");
            continue;
        }
        RE * E1; RE * C; RE * E2;
        std::string why;
        if (!CharacteristicSubexpressionAnalysis(R, E1, C, E2, &why)) {
            plan.notFiltered.emplace_back(rep, "no characteristic subexpression: " + why);
            continue;
        }
        if (!onlyCCs(C)) {
            plan.notFiltered.emplace_back(rep, "its characteristic subexpression is not of classes only");
            continue;
        }
        // The kernel of the steps, C E2 E1 C, begins with C, and with an index an
        // RE is matched from the final code units of the characters before it: a C
        // of the first code unit of a character only is never matched there.
        if (splitsCharacter(C, indexingAlphabet)) {
            plan.notFiltered.emplace_back(rep, "its characteristic subexpression is part of a character (UTF-8 indexed)");
            continue;
        }
        RE * const P = makeSeq(items.begin(), items.begin() + k);
        RE * const defn = makeSeq({P, makeRep(R, lb - 1, (ub == Rep::UNBOUNDED_REP) ? ub : ub - 1), E1, C});
        plan.rep = rep;
        plan.C = C;
        plan.E1 = E1;
        plan.E2 = E2;
        plan.step = makeSeq({C, E2, E1, C});
        plan.filtered = makeName(FilteredRepetitionPrefix + Kernel::getStringHash(Printer_RE::PrintRE(defn)), defn);
        plan.start = std::make_shared<EndsPlan>(planEnds(makeSeq({P, E1, C}), codeUnitAlphabet, indexingAlphabet));
        std::vector<RE *> rest{plan.filtered, E2};
        rest.insert(rest.end(), items.begin() + k + 1, items.end());
        plan.compiled = makeSeq(rest.begin(), rest.end());
        return plan;
    }
    return plan;
}

// The decisions for the repetitions of an RE as compiled by RE_Compiler (see
// re::repetitionForm), outside the definitions of names (externals).
static void repetitionDecisions(RE * re, const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet,
                                std::vector<RE_Decision> & decisions) {
    if (Rep * const rep = dyn_cast<Rep>(re)) {
        RE_Decision d;
        d.subject = "repetition";
        d.construct = rep;
        const RepetitionForm form = repetitionForm(rep->getLB(), rep->getUB(), rep->getRE(), codeUnitAlphabet,
                                                   indexingAlphabet, d.rejected);
        d.strategy = repetitionFormName(form);
        repetitionDecisions(rep->getRE(), codeUnitAlphabet, indexingAlphabet, d.parts);
        // Small repetitions, as written, are not reported (unless within others).
        if ((form == RepetitionForm::SmallExpansion) && d.parts.empty()) return;
        decisions.push_back(std::move(d));
    } else if (Seq * const seq = dyn_cast<Seq>(re)) {
        for (RE * e : *seq) repetitionDecisions(e, codeUnitAlphabet, indexingAlphabet, decisions);
    } else if (Alt * const alt = dyn_cast<Alt>(re)) {
        for (RE * e : *alt) repetitionDecisions(e, codeUnitAlphabet, indexingAlphabet, decisions);
    } else if (Capture * const c = dyn_cast<Capture>(re)) {
        repetitionDecisions(c->getCapturedRE(), codeUnitAlphabet, indexingAlphabet, decisions);
    } else if (Assertion * const a = dyn_cast<Assertion>(re)) {
        repetitionDecisions(a->getAsserted(), codeUnitAlphabet, indexingAlphabet, decisions);
    } else if (Diff * const d = dyn_cast<Diff>(re)) {
        repetitionDecisions(d->getLH(), codeUnitAlphabet, indexingAlphabet, decisions);
        repetitionDecisions(d->getRH(), codeUnitAlphabet, indexingAlphabet, decisions);
    } else if (re::Intersect * const x = dyn_cast<re::Intersect>(re)) {
        repetitionDecisions(x->getLH(), codeUnitAlphabet, indexingAlphabet, decisions);
        repetitionDecisions(x->getRH(), codeUnitAlphabet, indexingAlphabet, decisions);
    }
}

// The repetitions of an RE, as compiled for the alphabets given, that expand it
// beyond --max-repetition-expansion: each with the number of copies made of its
// body, which is its bound times the copies made of the repetition itself.
// Those of a fixed length or with a characteristic subexpression, bounded in
// log2 steps (see re::repetitionForm), or that would be for a bound above 2,
// do not add to the copies.
class RepetitionExpansions final {
public:
    RepetitionExpansions(const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet)
    : mCodeUnitAlphabet(codeUnitAlphabet), mIndexingAlphabet(indexingAlphabet) {}

    std::vector<std::pair<Rep *, uint64_t>> mExceeding;
    // The copies accepted.
    uint64_t mLimit = MaxRepetitionExpansion;

    void gather(RE * re, uint64_t copies = 1) {
        if (MaxRepetitionExpansion == 0) return;
        if (Rep * const rep = dyn_cast<Rep>(re)) {
            std::vector<std::string> rejected;
            const int bound = (rep->getUB() == Rep::UNBOUNDED_REP) ? rep->getLB() : rep->getUB();
            if ((bound > 1) && (repetitionForm(std::max(bound, 3), std::max(bound, 3), rep->getRE(), mCodeUnitAlphabet,
                                               mIndexingAlphabet, rejected) == RepetitionForm::Expansion)) {
                copies *= static_cast<uint64_t>(bound);
                if (copies > mLimit) {
                    mExceeding.emplace_back(rep, copies);
                    return;
                }
            }
            gather(rep->getRE(), copies);
        } else if (Seq * const seq = dyn_cast<Seq>(re)) {
            for (RE * e : *seq) gather(e, copies);
        } else if (Alt * const alt = dyn_cast<Alt>(re)) {
            for (RE * e : *alt) gather(e, copies);
        } else if (Capture * const c = dyn_cast<Capture>(re)) {
            gather(c->getCapturedRE(), copies);
        } else if (Group * const g = dyn_cast<Group>(re)) {
            gather(g->getRE(), copies);
        } else if (Assertion * const a = dyn_cast<Assertion>(re)) {
            gather(a->getAsserted(), copies);
        } else if (Diff * const d = dyn_cast<Diff>(re)) {
            gather(d->getLH(), copies);
            gather(d->getRH(), copies);
        } else if (re::Intersect * const x = dyn_cast<re::Intersect>(re)) {
            gather(x->getLH(), copies);
            gather(x->getRH(), copies);
        } else if (Name * const n = dyn_cast<Name>(re)) {
            // An external, compiled once; those with pipelines of their own
            // are checked with their own modes.
            const std::string name = n->getFullName();
            for (const std::string & prefix : {ReversedLookaheadPrefix, ForwardLookbehindPrefix, UnicodeLookaheadPrefix}) {
                if (name.compare(0, prefix.size(), prefix) == 0) return;
            }
            if (n->getDefinition() && mSeen.insert(name).second) gather(n->getDefinition());
        }
    }
private:
    const cc::Alphabet * const mCodeUnitAlphabet;
    const cc::Alphabet * const mIndexingAlphabet;
    std::set<std::string> mSeen;
};

static RE_Decision endsDecision(const EndsPlan & plan, const cc::Alphabet * codeUnitAlphabet,
                                const cc::Alphabet * indexingAlphabet, std::string subject = "ends") {
    RE_Decision d;
    d.subject = std::move(subject);
    d.construct = plan.re;
    for (const auto & n : plan.notFiltered) {
        d.rejected.push_back("filtered repetition of " + Printer_RE::PrintRE(n.first) + ": " + n.second);
    }
    if (plan.rep) {
        d.strategy = "filtered repetition";
        d.note = Printer_RE::PrintRE(plan.rep) + " bounded in the occurrences of C = " + Printer_RE::PrintRE(plan.C) +
                 " (E1 = " + Printer_RE::PrintRE(plan.E1) + ", E2 = " + Printer_RE::PrintRE(plan.E2) + ")";
        d.parts.push_back(endsDecision(*plan.start, codeUnitAlphabet, indexingAlphabet, "ends of the start (P E1 C)"));
        RE_Decision step;
        step.subject = "ends of the steps (C E2 E1 C)";
        step.construct = plan.step;
        step.strategy = "RE kernel";
        repetitionDecisions(plan.step, codeUnitAlphabet, indexingAlphabet, step.parts);
        d.parts.push_back(std::move(step));
        RE_Decision rest;
        rest.subject = "ends after the repetition (X E2 S)";
        rest.construct = plan.compiled;
        rest.strategy = "RE kernel";
        repetitionDecisions(plan.compiled, codeUnitAlphabet, indexingAlphabet, rest.parts);
        d.parts.push_back(std::move(rest));
    } else {
        d.strategy = "RE kernel";
        repetitionDecisions(plan.compiled, codeUnitAlphabet, indexingAlphabet, d.parts);
    }
    return d;
}

void RE_PipelineBuilder::filteredRepetition(const EndsPlan & plan) {
    const std::string name = plan.filtered->getFullName();
    if (mCtxt.mExternals.count(name) != 0) return;
    // The ends of the matches of an RE (at the last code units of C).
    auto ends = [&](RE * e) {
        prepareExternals(e);
        StreamSet * const s = mPB.CreateStreamSet(1);
        mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, e, s);
        return s;
    };
    StreamSet * occurrences = ends(plan.C);
    // The region follows bound the lag of the kernels in the positions of the
    // occurrences, which run when a block of these is complete: without them
    // the pipeline holds the text from one occurrence to the next, and that of
    // a text with no occurrences whole.  A match lies within its region, so no
    // follow is between an occurrence and the next one linked to it by a step:
    // these positions, of no start, step or last, change no run of steps.
    if (mCtxt.mMatchFollows) {
        StreamSet * const bounded = mPB.CreateStreamSet(1);
        OrCombine(mPB, occurrences, mCtxt.mMatchFollows, bounded);
        occurrences = bounded;
    }
    StreamSet * const start = mPB.CreateStreamSet(1);
    compileMatchEnds(*plan.start, start);
    StreamSet * const step = ends(plan.step);
    StreamSet * const bounded = mPB.CreateStreamSet(1);
    StreamSet * const startF = mPB.CreateStreamSet(1);
    StreamSet * const stepF = mPB.CreateStreamSet(1);
    FilterByMask(mPB, occurrences, {start, step}, {startF, stepF});
    mPB.CreateKernelCall<FilteredRepetitionKernel>(plan.rep->getLB(), plan.rep->getUB(), startF, stepF, bounded);
    StreamSet * const spread = mPB.CreateStreamSet(1);
    SpreadByMask(mPB, occurrences, bounded, spread);
    RE * const defn = plan.filtered->getDefinition();
    addExternal(name, ExternalStream{ExternalStreamKind::EndIndexed, 0, getLengthRange(defn, mCtxt.mCodeUnitAlphabet), spread});
    mFilteredStreams.emplace(name, FilteredStreams{occurrences, startF, stepF});
}

void RE_PipelineBuilder::compileMatchEnds(const EndsPlan & plan, StreamSet * ends) {
    if (plan.rep) filteredRepetition(plan);
    prepareExternals(plan.compiled);
    mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, plan.compiled, ends);
}

// The plan for the spans of the matches of an RE (see matchSpanPipeline and
// getSpan).  At the top: LengthClasses (the RE bounded with few lengths, with
// one position per code unit: each class of fixed length), or Factored (the
// ends of the RE, and the spans of its form factored for spans, see
// spanFactoringOf, in parts[0]).  Within the factored form, by the first that
// applies: Alternatives (parts: those of an alternation, the alternatives
// with a shared star merged as chains); External (a name: its fixed-length
// spans); Chain (chainSpans); UniquePrefix (uniquePrefixSpans); LengthClasses
// (lengthClassSpans); NullableExtension (the spans of the base, parts[0], with
// the ends); FilteredRepetition (P R{n} S with R filtered, see
// filteredRepetitionSpans); PrefixBeforeSuffix (P Y S with P unique in P Y,
// see prefixBeforeSuffixSpans); LeadingStar (C{lb,} E: the spans of E,
// parts[0], with the positions of the runs of C before its starts, see
// leadingStarSpans); MinimumLength (the shortest length before each end).
// exact:
// whether the spans are those of the matches (else partial, and why).
enum class SpanStrategy {LengthClasses, Factored, Alternatives, External, Chain, UniquePrefix, NullableExtension,
                         FilteredRepetition, PrefixBeforeSuffix, LeadingStar, MinimumLength};

struct SpanPlan {
    SpanStrategy strategy = SpanStrategy::MinimumLength;
    RE * re = nullptr;
    bool exact = true;
    std::string partial;
    std::vector<std::string> rejected;
    std::vector<SpanPlan> parts;
    std::map<int, std::pair<RE *, EndsPlan>> classes;   // LengthClasses: by length
    // LengthClasses: the class of the empty matches, if any: matches (for the
    // lines selected) without spans.
    RE * emptyClass = nullptr;
    EndsPlan emptyEnds;
    EndsPlan ends;                                       // Factored, UniquePrefix, NullableExtension, MinimumLength
    RE * spanRE = nullptr;                               // Factored
    Name * prefixName = nullptr;                         // UniquePrefix
    RE * split = nullptr;                                // UniquePrefix: Seq[prefixName, suffix]
    RE * base = nullptr;                                 // NullableExtension
    // FilteredRepetition: the ends (with R filtered), the length classes (in
    // code units) of P E1 C (classes) and of the ends of X S_k for the
    // classes S_k of E2 S (suffixClasses).  PrefixBeforeSuffix: the ends of
    // P Y S_k for the classes S_k of S (suffixClasses), and prefixName (P).
    std::map<int, std::pair<RE *, EndsPlan>> suffixClasses;
    // LeadingStar: the plan of the starts of the RE (StartsStrategy::LeadingStar).
    std::shared_ptr<MatchStartsAlternative> leadingStar;
};

// An RE with the names of the repetitions of string classes among the
// externals replaced by their definitions.
static RE * stringClassRepDefinitions(const ExternalNameMap & externals, RE * re);

// The plan for the spans of an RE as compiled; unnamed: the RE with the names
// of the repetitions of string classes replaced by their definitions (see
// spanFactoringOf).
static SpanPlan planMatchSpans(RE * re, RE * unnamed, const cc::Alphabet * lengthAlphabet,
                               const cc::Alphabet * codeUnitAlphabet, bool reversal);
static RE_Decision spanDecision(const SpanPlan & plan, const cc::Alphabet * codeUnitAlphabet,
                                const cc::Alphabet * indexingAlphabet);
// The alternatives of a plan whose spans are partial, and why.
static void partialSpans(const SpanPlan & plan, std::vector<std::pair<RE *, std::string>> & partial);

// The indexing alphabet of the RE compiler (see RE_Kernel) for the alphabets
// of a mode: the length alphabet in an indexed mode.
static const cc::Alphabet * indexingAlphabetOf(const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet) {
    return cc::isIndexed(lengthAlphabet, codeUnitAlphabet) ? lengthAlphabet : nullptr;
}

static const char * lookaheadStrategyName(LookaheadStrategy s) {
    switch (s) {
        case LookaheadStrategy::Reversal: return "by reversal";
        case LookaheadStrategy::FixedLength: return "fixed length";
        case LookaheadStrategy::UniquePrefix: return "a unique prefix";
        case LookaheadStrategy::Chain: return "a lookahead chain";
        case LookaheadStrategy::FilteredRepetition: return "a filtered repetition";
        case LookaheadStrategy::UnicodeIndexed: return "with full Unicode indexing, by a pipeline of its own";
        case LookaheadStrategy::PrefixBeforeSuffix: return "a prefix unique before the suffix";
    }
    return "";
}

// The decision for a lookahead named as an external (see LookaheadPlan).
static RE_Decision lookaheadDecision(const LookaheadPlan & plan, const cc::Alphabet * codeUnitAlphabet,
                                     const cc::Alphabet * indexingAlphabet) {
    RE_Decision d;
    d.subject = plan.negated ? "negative lookahead" : "lookahead";
    d.construct = plan.assertion;
    d.strategy = plan.unsupported.empty() ? lookaheadStrategyName(plan.strategy) : "";
    if (plan.unsupported.empty() && !plan.codeUnitSteps.empty()) d.strategy = "a lookahead chain on the code units";
    if (plan.strategy == LookaheadStrategy::UniquePrefix) d.note = "prefix " + Printer_RE::PrintRE(plan.prefixName);
    d.rejected = plan.rejected;
    if (!plan.unsupported.empty()) d.rejected.push_back(plan.unsupported);
    if ((plan.strategy == LookaheadStrategy::FixedLength) || (plan.strategy == LookaheadStrategy::UniquePrefix)) {
        EndsPlan ends;
        ends.re = ends.compiled = plan.asserted;
        d.parts.push_back(endsDecision(ends, codeUnitAlphabet, indexingAlphabet));
    } else if (plan.strategy == LookaheadStrategy::FilteredRepetition) {
        filteredRepetitionParts(*plan.filtered, codeUnitAlphabet, indexingAlphabet, d.parts);
    } else if ((plan.strategy == LookaheadStrategy::PrefixBeforeSuffix) && plan.filtered) {
        prefixBeforeSuffixParts(*plan.filtered, codeUnitAlphabet, indexingAlphabet, d);
    }
    return d;
}

static std::string lengthsName(std::pair<int, int> r) {
    if (r.first == r.second) return "length " + std::to_string(r.first);
    return "lengths " + std::to_string(r.first) + " to " +
           ((r.second == INT_MAX) ? std::string("unbounded") : std::to_string(r.second));
}

// The decision for an external (see ExternalPlan).
static RE_Decision externalDecision(const ExternalPlan & plan, const cc::Alphabet * codeUnitAlphabet,
                                    const cc::Alphabet * indexingAlphabet) {
    if (plan.strategy == ExternalStrategy::Lookahead) {
        return lookaheadDecision(plan.lookahead, codeUnitAlphabet, indexingAlphabet);
    }
    RE_Decision d;
    d.subject = "external";
    d.construct = plan.name;
    switch (plan.strategy) {
        case ExternalStrategy::Client: d.strategy = "given by the client"; break;
        case ExternalStrategy::Class: d.strategy = "a class of characters of several UTF-8 lengths"; break;
        case ExternalStrategy::StringClass: d.strategy = "the fill, starts and ends of a string class"; break;
        case ExternalStrategy::FilteredRepetition: d.strategy = "a filtered repetition (see the ends)"; break;
        case ExternalStrategy::Reference: d.strategy = "a reference at a fixed distance"; break;
        case ExternalStrategy::Property: d.strategy = "a codepoint property"; break;
        case ExternalStrategy::Boundary: d.strategy = "a boundary property"; break;
        case ExternalStrategy::Lookahead: break;
        case ExternalStrategy::Kernel:
            d.strategy = "an RE kernel";
            if (plan.length.second == 0) {
                d.note = "zero width";
            } else {
                d.note = lengthsName(plan.length) + (plan.characters ? " characters" : "");
            }
            break;
    }
    return d;
}

// The decisions for the externals of an RE (see ExternalPlan), within the
// definitions of its names too, by name.
static std::vector<RE_Decision> externalDecisions(RE * re, const ModeExternals & named,
                                                  const cc::Alphabet * lengthAlphabet,
                                                  const cc::Alphabet * codeUnitAlphabet) {
    std::map<std::string, Name *> names;
    std::vector<RE *> pending{re};
    while (!pending.empty()) {
        RE * const e = pending.back();
        pending.pop_back();
        std::set<Name *> found;
        re::gatherNames(e, found);
        for (Name * n : found) {
            if (names.emplace(n->getFullName(), n).second && n->getDefinition()) pending.push_back(n->getDefinition());
        }
    }
    const cc::Alphabet * const indexingAlphabet = indexingAlphabetOf(lengthAlphabet, codeUnitAlphabet);
    std::vector<RE_Decision> decisions;
    for (const auto & entry : names) {
        const ExternalPlan plan = planExternal(entry.second, named, lengthAlphabet, codeUnitAlphabet,
                                               indexingAlphabet != nullptr);
        decisions.push_back(externalDecision(plan, codeUnitAlphabet, indexingAlphabet));
    }
    return decisions;
}

static RE_Decision modeDecision(const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet, RE_Goal goal,
                                const cc::ClusterAlphabet * clusters, const std::string & notClusters,
                                const std::string & notClusterUnits) {
    RE_Decision d;
    d.subject = std::string("mode (goal ") + goalName(goal) + ")";
    RE_Plan p;
    p.lengthAlphabet = lengthAlphabet;
    p.codeUnitAlphabet = codeUnitAlphabet;
    p.clusters = clusters != nullptr;
    d.strategy = p.modeName();
    if (!notClusterUnits.empty()) {
        p.clusters = true;
        p.codeUnitAlphabet = &cc::ClusterUnits;
        d.rejected.push_back(p.modeName() + ": " + notClusterUnits);
    }
    if (!notClusters.empty()) d.rejected.push_back("grapheme cluster indexed: " + notClusters);
    return d;
}

void RE_PipelineBuilder::showPlan(RE_Goal goal, const std::vector<RE_Decision> & decisions) {
    if (!PrintOptionIsSet(ShowPlan) || mPlanHidden) return;
    std::vector<RE_Decision> all{modeDecision(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet, goal, mClusters,
                                              mNotClusters, mNotClusterUnits)};
    all.front().rejected.insert(all.front().rejected.end(), mOtherModes.begin(), mOtherModes.end());
    all.insert(all.end(), decisions.begin(), decisions.end());
    if (mRE) {
        const ModeExternals named{mNamedClasses, mNamedStringClasses};
        for (const RE_Decision & d : externalDecisions(mRE, named, mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet)) {
            all.push_back(d);
        }
    }
    llvm::errs() << decisionReport(all);
}

std::string decisionReport(const std::vector<RE_Decision> & decisions, unsigned depth) {
    std::string report;
    const std::string indent(2 * depth, ' ');
    for (const RE_Decision & d : decisions) {
        report += indent + d.subject + ": " + (d.strategy.empty() ? "none" : d.strategy);
        if (!d.note.empty()) report += " (" + d.note + ")";
        if (d.construct) report += ": " + Printer_RE::PrintRE(d.construct);
        report += "\n";
        for (const std::string & r : d.rejected) report += indent + "  not " + r + "\n";
        report += decisionReport(d.parts, depth + 1);
    }
    return report;
}

RE_PipelineBuilder::MatchStarts RE_PipelineBuilder::lookaheadStarts(const LookaheadPlan & plan) {
    RE * const re = plan.asserted;
    const auto r = plan.length;
    if (!plan.unsupported.empty()) {
        llvm::report_fatal_error(llvm::StringRef(plan.unsupported));
    }
    if ((plan.strategy == LookaheadStrategy::Chain) && !plan.codeUnitSteps.empty()) {
        // A lookahead chain on the code units, at the first code units.
        return MatchStarts{codeUnitChainStarts(plan.codeUnitSteps), 1};
    }
    if (plan.strategy == LookaheadStrategy::Chain) {
        // A lookahead chain, compiled with one position per character.
        return MatchStarts{chainMatchStarts(plan.segments), 1};
    }
    if (plan.strategy == LookaheadStrategy::FilteredRepetition) {
        // Marked at the first code units of the matches.
        prepareExternals(re);
        StreamSet * const starts = mPB.CreateStreamSet(1);
        filteredRepetitionStarts(*plan.filtered, starts);
        return MatchStarts{starts, 1};
    }
    if (plan.strategy == LookaheadStrategy::PrefixBeforeSuffix) {
        // Marked at the first code units of the matches (P is of a fixed
        // length in code units).
        StreamSet * const starts = mPB.CreateStreamSet(1);
        prefixBeforeSuffixStarts(*plan.filtered, starts);
        return MatchStarts{starts, 1};
    }
    Name * const prefName = plan.prefixName;
    prepareExternals(re);
    StreamSet * const ends = mPB.CreateStreamSet(1);
    mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, re, ends);
    if (plan.strategy == LookaheadStrategy::FixedLength) {
        // Fixed length: the ends are the starts, offset by the length (and
        // by the offset of the ends of a body that ends with a boundary,
        // x\b{g}, see grepOffset).
        return MatchStarts{ends, static_cast<unsigned>(r.second) + grepOffset(re, mCtxt.mIndexStream != nullptr)};
    }
    // A unique prefix: the ends are shifted back to the matches of the prefix
    // that begin them.
    auto f = mCtxt.mExternals.find(prefName->getFullName());
    assert(f != mCtxt.mExternals.end());
    StreamSet * const prefStrm = f->second.extStream;
    StreamSet * endsBack = nullptr;
    if (isa<Start>(prefName->getDefinition()) && (grepOffset(re, mCtxt.mIndexStream != nullptr) == 0)) {
        // ^ is marked at the first code unit of a line (offset 1): the end
        // of a match of one character there is at its own prefix, which the
        // shift back would pass; such ends are kept (see alternativeStarts).
        StreamSet * const ownPrefix = mPB.CreateStreamSet(1);
        AndCombine(mPB, ends, prefStrm, ownPrefix);
        StreamSet * const others = mPB.CreateStreamSet(1);
        XorCombine(mPB, ends, ownPrefix, others);
        StreamSet * const back = uniquePrefixEndsBack(prefStrm, ends, others);
        endsBack = mPB.CreateStreamSet(1);
        OrCombine(mPB, back, ownPrefix, endsBack);
    } else {
        endsBack = uniquePrefixEndsBack(prefStrm, ends);
    }
    StreamSet * const starts = mPB.CreateStreamSet(1);
    AndCombine(mPB, prefStrm, endsBack, starts);
    // The prefix is marked at its last code unit, plus the offset of its
    // marks (1 for ^, at the first code unit of the match).
    return MatchStarts{starts, static_cast<unsigned>(getLengthRange(prefName, mCtxt.mLengthAlphabet).first) +
                               f->second.offset};
}

//
// The starts of the matches of a lookahead chain (e.g. B*C D{2,}E), with one
// position per character (see StarChainFixedStep, StarLookaheadIndex and
// StarLookaheadSpans).  Processing the segments from the right, the stream H
// marks the first character after each position where the rest of the chain
// holds; for the whole chain, these are the starts of its matches.
//
StreamSet * RE_PipelineBuilder::chainMatchStarts(const std::vector<LookaheadSegment> & segments,
                                                  std::vector<ChainStepStreams> * steps, StreamSet * Hend) {
    if (steps) steps->assign(segments.size(), ChainStepStreams{});
    StreamSet * H = Hend;  // where the rest after the chain holds (nullptr: all positions)
    for (auto seg = segments.rbegin(); seg != segments.rend(); ++seg) {
        ChainStepStreams * const step = steps ? &(*steps)[segments.rend() - seg - 1] : nullptr;
        if (step) step->Hnext = H;
        if (seg->assertion) {
            // One-character lookaheads (see ChainAssertionEnd), within the
            // chain (where the rest must also hold) or at its end.
            std::vector<StreamSet *> classes;
            std::vector<bool> negated;
            for (Assertion * la : seg->assertions) {
                // (A positive lookahead, a context, without the text mask.)
                StreamSet * const textMask = mCtxt.mTextMask;
                if (la->getSense() == Assertion::Sense::Positive) mCtxt.mTextMask = nullptr;
                prepareExternals(la->getAsserted());
                StreamSet * const Y = mPB.CreateStreamSet(1);
                mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, la->getAsserted(), Y);
                mCtxt.mTextMask = textMask;
                classes.push_back(Y);
                negated.push_back(la->getSense() == Assertion::Sense::Negative);
            }
            StreamSet * const Hrest = H;
            H = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<ChainAssertionEnd>(classes, negated, mCtxt.mMatchFollows, Hrest, H);
            continue;
        }
        if (seg->end) {
            // The end of the text holds at a position followed by the end of
            // a match region (as End is compiled): H is the region follows.
            // (Without match regions, the text is made one region, see
            // ensurePrepared.)
            if (mCtxt.mMatchFollows == nullptr) {
                llvm::report_fatal_error("A lookahead ending with the end of the text requires match regions");
            }
            H = mCtxt.mMatchFollows;
            continue;
        }
        if (!seg->star && !seg->lengths.empty()) {
            // Several lengths: each length class as a fixed segment, where it
            // begins followed by a position of H; the rest of the chain holds
            // where any of them begins.
            std::vector<StreamSet *> classStarts;
            for (const auto & c : seg->lengths) {
                prepareExternals(c.second);
                StreamSet * const Fends = mPB.CreateStreamSet(1);
                mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, c.second, Fends);
                StreamSet * const result = mPB.CreateStreamSet(1);
                mPB.CreateKernelCall<StarChainFixedStep>(c.first, Fends, H, result);
                classStarts.push_back(result);
            }
            H = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<StreamsMerge>(classStarts, H);
            if (step) step->classStarts = std::move(classStarts);
            continue;
        }
        if (!seg->star) {
            prepareExternals(seg->re);
            StreamSet * const Fends = mPB.CreateStreamSet(1);
            mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, seg->re, Fends);
            StreamSet * const result = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<StarChainFixedStep>(seg->length, Fends, H, result);
            H = result;
            continue;
        }
        if (!seg->strings.empty()) {
            // A string class (see StringClassStarIndex).
            StreamSet * fillStartsEnds = nullptr;
            if ((seg->strings.size() == 1) && (seg->strings[0].size() == 1) && seg->guards.empty()) {
                // A class X (of one-character strings): fill, starts and ends
                // are all X, which may already be an external.
                StreamSet * const X = classStream(seg->re, seg->cc);
                fillStartsEnds = mPB.CreateStreamSet(3);
                mPB.CreateKernelCall<CharClassFillStartsEnds>(X, mCtxt.mMatchFollows, fillStartsEnds);
            } else {
                StringGuards guards;
                for (const auto & g : seg->guards) guards.push_back(codeUnitStrings(g));
                fillStartsEnds = stringClassFillStartsEnds(mPB, codeUnitStrings(seg->strings), codeUnitBasis(),
                                                           mCtxt.mMatchFollows, std::move(guards), mCtxt.mTextMask);
            }
            StreamSet * const index = mPB.CreateStreamSet(1);
            StreamSet * const good = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<StringClassStarIndex>(fillStartsEnds, H, mCtxt.mMatchFollows, index, good);
            StreamSet * const goodNext = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<IndexedShiftBack>(index, good, goodNext);
            StreamSet * const result = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<StringClassStarSpans>(seg->lb, fillStartsEnds, H, index, goodNext, result);
            if (step) {
                step->fse = fillStartsEnds;
                step->index = index;
                step->goodNext = goodNext;
            }
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                mPB.captureBixNum("scFSE", fillStartsEnds);
                mPB.captureBitstream("scH", H);
                mPB.captureBitstream("scIndex", index);
                mPB.captureBitstream("scGood", good);
                mPB.captureBitstream("scGoodNext", goodNext);
                mPB.captureBitstream("scResult", result);
            }
            H = result;
            continue;
        }
        StreamSet * const Bstrm = classStream(seg->re, seg->cc);
        if (step) step->cls = Bstrm;
        StreamSet * const index = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<StarLookaheadIndex>(Bstrm, mCtxt.mMatchFollows, index);
        StreamSet * const runStarts = mPB.CreateStreamSet(1);
        // (A position of H at the beginning of the text has no run before it to be
        // moved to, and StarLookaheadSpans reads it from H.)
        mPB.CreateKernelCall<IndexedShiftBack>(index, H, runStarts, IndexedShiftBack::FirstMarker::MayBeLost);
        StreamSet * const spans = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<StarLookaheadSpans>(seg->lb, Bstrm, mCtxt.mMatchFollows, runStarts, H, spans);
        H = spans;
    }
    return H;
}

StreamSet * RE_PipelineBuilder::uniquePrefixEndsBack(StreamSet * prefix, StreamSet * ends, StreamSet * moved) {
    // An indexed shift back over the positions of the prefix and the ends moves
    // each end to the position of the preceding prefix (or end).
    StreamSet * mask = mPB.CreateStreamSet(1);
    OrCombine(mPB, prefix, ends, mask);
    // The region follows bound the shift, and so the lag of the deferred output:
    // a match lies within its region, so no end is moved to a follow.  Without
    // them, a consumer waiting on the output (the colorizer) may stall when no
    // prefix or end occurs for megabytes (with --max-segment-strides-factor).
    if (mCtxt.mMatchFollows) {
        StreamSet * const bounded = mPB.CreateStreamSet(1);
        OrCombine(mPB, mask, mCtxt.mMatchFollows, bounded);
        mask = bounded;
    }
    StreamSet * const endsBack = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<IndexedShiftBack>(mask, moved ? moved : ends, endsBack);
    return endsBack;
}

// The ends of the matches of mRE.  Its lookaheads matched by reversal are read
// only by the kernels made here, which agree with mRE for any value of these
// streams where mRE does not test them (see reversalMask); the streams are not
// kept for other REs, which may test them elsewhere.
void RE_PipelineBuilder::compileTestedEnds(StreamSet * ends) {
    mTestingRE = mRE;
    prepareExternals(mRE);
    const EndsPlan plan = planEnds(mRE, mCtxt.mCodeUnitAlphabet,
                                indexingAlphabetOf(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet));
    showPlan(RE_Goal::MatchEnds, {endsDecision(plan, mCtxt.mCodeUnitAlphabet, indexingAlphabetOf(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet))});
    compileMatchEnds(plan, ends);
    mTestingRE = nullptr;
    for (const std::string & name : mFilteredLookaheads) mCtxt.mExternals.erase(name);
    mFilteredLookaheads.clear();
}

void RE_PipelineBuilder::matchSearchPipeline(RE * re, StreamSet * results) {
    if (mHaveSourceContext) {
        matchSearchPipeline(::prepareRE(re, mModeOptions), results);
        return;
    }
    // A hand-built RE_CompilerContext: the RE is compiled as given.
    mRE = applyModePasses(re, RE_Goal::MatchEnds);
    compileTestedEnds(results);
}

void RE_PipelineBuilder::matchSearchPipeline(const PreparedRE & prepared, StreamSet * results) {
    usePrepared(prepared);
    RE * re = prepared.re;
    ensurePrepared(re);
    mRE = applyModePasses(re, RE_Goal::MatchEnds);
    compileTestedEnds(results);
}

void RE_PipelineBuilder::usePrepared(const PreparedRE & prepared) {
    if (mHaveSourceContext) {
        mModeOptions = prepared.options;
        mMode = prepared.mode;
        mOtherModes = prepared.otherModes;
        // (For a client that has not checked the preconditions.)
        reportFailures(forcedModeFailures(prepared));
        mHaveMode = true;
        mClusters = prepared.clusters;
        mNotClusters = prepared.notClusters;
        mNotClusterUnits = prepared.notClusterUnits;
    }
}

void RE_PipelineBuilder::matchSpanPipeline(RE * re, StreamSet * matches, StreamSet * spans) {
    if (mHaveSourceContext) {
        matchSpanPipeline(::prepareRE(re, mModeOptions), matches, spans);
        return;
    }
    matchSpanPipeline(PreparedRE{re, RE_Mode{nullptr, nullptr}, mModeOptions}, matches, spans);
}

static RE * spanFactoringOf(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet);

// A prefix-closed extension (for spans): an RE every prefix of whose matches
// is a match.  Each repeated item matches a single position (one code unit, or
// in the UTF-8 indexed mode one character, completed by CharacterSpans): the
// repetitions with a lower bound of 0 of such items or of prefix-closed REs,
// and the sequences and alternations of prefix-closed REs.  [^"]{0,200},
// \w*, [ \t]*[^;]{0,50}; not (ab){0,3}, nor any assertion.
static bool prefixClosed(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet, bool indexed) {
    if (Seq * const seq = dyn_cast<Seq>(re)) {
        for (RE * e : *seq) if (!prefixClosed(e, lengthAlphabet, codeUnitAlphabet, indexed)) return false;
        return true;
    }
    if (Alt * const alt = dyn_cast<Alt>(re)) {
        if (alt->empty()) return false;
        for (RE * e : *alt) if (!prefixClosed(e, lengthAlphabet, codeUnitAlphabet, indexed)) return false;
        return true;
    }
    if (Rep * const rep = dyn_cast<Rep>(re)) {
        if ((rep->getKind() != Rep::Kind::Standard) || (rep->getLB() != 0)) return false;
        RE * const item = rep->getRE();
        if (prefixClosed(item, lengthAlphabet, codeUnitAlphabet, indexed)) return true;
        if (resolveCharClass(item) == nullptr) return false;
        if (getLengthRange(item, lengthAlphabet) != std::make_pair(1, 1)) return false;
        return indexed || (getLengthRange(item, codeUnitAlphabet) == std::make_pair(1, 1));
    }
    return false;
}

// A sequence B X whose maximal nullable suffix X is prefix-closed and can be
// nonempty, after a nonempty B (whose last item is then not nullable).  Every
// match of B is a match of B X, and the matches of X from the end e of a match
// of B end at each position from e to the farthest: the spans of B X are those
// of B with the ends of B X (see nullableExtensionSpans).  (Matches of B may
// lie within the extension of another: no end is paired with a start.)
static bool prefixClosedExtension(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet,
                                  bool indexed, RE *& base, RE *& extension) {
    Seq * const seq = dyn_cast<Seq>(re);
    if ((seq == nullptr) || (seq->size() < 2)) return false;
    auto split = seq->end();
    while ((split != seq->begin()) && isNullable(*(split - 1))) --split;
    if ((split == seq->begin()) || (split == seq->end())) return false;
    extension = makeSeq(split, seq->end());
    if (getLengthRange(extension, lengthAlphabet).second == 0) return false;
    if (!prefixClosed(extension, lengthAlphabet, codeUnitAlphabet, indexed)) return false;
    //  (An end marked after the match, by a lookahead, is not an extent.)
    if (grepOffset(re, indexed) != 0) return false;
    base = (split - seq->begin() == 1) ? seq->front() : makeSeq(seq->begin(), split);
    return true;
}

// The spans of an RE compiled in the UTF-8 indexed mode, as whole characters:
// the code units of each character whose last code unit is in a span.  (A span
// may begin at the last code unit of a character, see uniquePrefixSpans, and a
// span up to an end marked at the next character, at its last code unit, may
// hold the code units before it, see LongestSpan.)
class CharacterSpans final : public pablo::PabloKernel {
public:
    CharacterSpans(LLVMTypeSystemInterface & ts, StreamSet * Spans, StreamSet * Index, StreamSet * Completed)
    : PabloKernel(ts, "CharacterSpansAtLastCodeUnits",
                  {Binding{"spans", Spans, FixedRate(1), LookAhead(3)}, Binding{"index", Index, FixedRate(1), LookAhead(3)}},
                  {Binding{"completed", Completed}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const spans = getInputStreamSet("spans")[0];
        PabloAST * const index = getInputStreamSet("index")[0];
        // (A code unit k before the last code unit of its character, which
        // is in a span: no last code unit from it up to there.)
        PabloAST * completed = pb.createAnd(spans, index);
        PabloAST * within = pb.createNot(index);
        for (unsigned k = 1; k <= 3; ++k) {
            completed = pb.createOr(completed, pb.createAnd(within, pb.createAnd(pb.createLookahead(index, k),
                                                                                   pb.createLookahead(spans, k))));
            within = pb.createAnd(within, pb.createNot(pb.createLookahead(index, k)));
        }
        writeOutputStreamSet("completed", std::vector<PabloAST *>{pb.createInFile(completed)});
    }
};

void RE_PipelineBuilder::characterSpans(StreamSet * marks, StreamSet * spans) {
    if (clusterUnits()) {
        mPB.CreateKernelCall<UTF8ClassFill>(firstCodeUnits(marks), mCtxt.mIndexStream, spans, false);
    } else {
        mPB.CreateKernelCall<CharacterSpans>(marks, mCtxt.mIndexStream, spans);
    }
}

void RE_PipelineBuilder::matchSpanPipeline(const PreparedRE & prepared, StreamSet * matches, StreamSet * spans) {
    usePrepared(prepared);
    RE * re = prepared.re;
    // In the UTF-8 indexed mode, the ends after the matches (at the next
    // characters) of a match at the end of the text are at the position after
    // it, which the text then needs (with Unicode indexing, the index of the
    // characters has it).
    if (mHaveMode && cc::isIndexed(mMode.lengthAlphabet, mMode.indexAlphabet)) {
        mExtendText = true;
    }
    ensurePrepared(re);
    mRE = applyModePasses(re, RE_Goal::MatchSpans);
    prepareExternals(mRE);
    // The plan (see SpanPlan).  LengthClasses: a fixed-length RE, or an
    // alternation of fixed-length branches, grouped by length, as for icgrep's
    // own LengthClasses strategy for alternations of fixed-length spans (see
    // alternativeStarts). One RE_Kernel family call per distinct length gives
    // that class's matchEnd, shared by both outputs below, instead of a
    // second, separate RE_Kernel call (through spanFactoringOf's FixedSpanNamer
    // and getSpan's Name case) recompiling the same RE a second time.
    // FixedMatchSpansKernel gives each class's span from its matchEnd. (Not
    // InclusiveSpan of ShiftBack starts and the ends, e.g. LineSpansKernel:
    // the matches of one length may overlap, and InclusiveSpan pairs each
    // start with the next end only; z{3} on zzzz.)
    RE * const unnamed = stringClassRepDefinitions(mCtxt.mExternals, mRE);
    const SpanPlan plan = planMatchSpans(mRE, unnamed, mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet, mModeOptions.reversal);
    const cc::Alphabet * const indexing = indexingAlphabetOf(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet);
    showPlan(RE_Goal::MatchSpans, {spanDecision(plan, mCtxt.mCodeUnitAlphabet, indexing)});
    if (plan.strategy == SpanStrategy::LengthClasses) {
        std::vector<StreamSet *> allEnds, allSpans;
        // The empty matches select their lines, with nothing to color
        // (a|b{0}: every line).
        if (plan.emptyClass) {
            StreamSet * const emptyEnd = mPB.CreateStreamSet(1);
            compileMatchEnds(plan.emptyEnds, emptyEnd);
            allEnds.push_back(emptyEnd);
        }
        const bool oneEnds = (plan.classes.size() == 1) && (plan.emptyClass == nullptr);
        // (In the UTF-8 indexed mode, lengths in characters, see lengthClassSpans.)
        const bool indexed = (mCtxt.mIndexStream != nullptr);
        std::vector<std::pair<unsigned, StreamSet *>> characterEnds;
        for (const auto & c : plan.classes) {
            RE * const cls = c.second.first;
            StreamSet * const matchEnd = oneEnds ? matches : mPB.CreateStreamSet(1);
            compileMatchEnds(c.second.second, matchEnd);
            allEnds.push_back(matchEnd);
            if (indexed) {
                StreamSet * end = matchEnd;
                if (grepOffset(cls, true) > 0) {
                    end = mPB.CreateStreamSet(1);
                    mPB.CreateKernelCall<IndexedShiftBack>(mCtxt.mIndexStream, matchEnd, end);
                }
                characterEnds.emplace_back(static_cast<unsigned>(c.first), end);
                continue;
            }
            StreamSet * const span = (plan.classes.size() == 1) ? spans : mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<FixedMatchSpansKernel>(c.first, grepOffset(cls, false), matchEnd, span);
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                mPB.captureBitstream("lengthClass" + std::to_string(c.first), span);
            }
            allSpans.push_back(span);
        }
        if (allEnds.size() > 1) {
            mPB.CreateKernelCall<StreamsMerge>(allEnds, matches);
        }
        if (indexed) {
            StreamSet * const marks = mPB.CreateStreamSet(1);
            characterSpanMarks(characterEnds, marks);
            characterSpans(marks, spans);
        } else if (allSpans.size() > 1) {
            mPB.CreateKernelCall<StreamsMerge>(allSpans, spans);
        }
        return;
    }
    compileMatchEnds(plan.ends, matches);
    // The spans are the union of the extents of the nonempty matches,
    // computed for the alternatives of a factored form of the RE (see
    // partialSpans: those with no span algorithm have partial spans, only
    // where RE_ModeOptions::partialSpans allows them).
    if (!mModeOptions.partialSpans) {
        std::vector<std::pair<RE *, std::string>> partial;
        partialSpans(plan, partial);
        if (!partial.empty()) {
            llvm::report_fatal_error(llvm::StringRef("matchSpanPipeline: ") + partial.front().second + ": "
                                     + Printer_RE::PrintRE(partial.front().first));
        }
    }
    StreamSet * const spanned = (mCtxt.mIndexStream != nullptr) ? mPB.CreateStreamSet(1) : spans;
    if (plan.strategy == SpanStrategy::Factored) {
        prepareExternals(plan.spanRE);
        getSpan(plan.parts.front(), spanned);
    } else {
        getSpan(plan, spanned);  // FilteredRepetition
    }
    if (mCtxt.mIndexStream != nullptr) {
        characterSpans(spanned, spans);
    }
}

static std::vector<RE *> mergeSharedStarAlternatives(Alt * a, const cc::Alphabet * lengthAlphabet);

void RE_PipelineBuilder::getSpan(const SpanPlan & plan, StreamSet * spans) {
    switch (plan.strategy) {
    case SpanStrategy::Alternatives: {
            if (plan.parts.empty()) {
                compileMatchEnds(plan.ends, spans);
                break;
            }
            std::vector<StreamSet *> allSpans;
            for (const SpanPlan & p : plan.parts) {
                StreamSet * span = mPB.CreateStreamSet(1);
                getSpan(p, span);
                allSpans.push_back(span);
            }
            if (allSpans.empty()) {
                // No alternatives: nothing matches ([a&&b]), and the RE itself marks nothing.
                mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, makeAlt(), spans);
                break;
            }
            mPB.CreateKernelCall<StreamsMerge>(allSpans, spans);
        }
        break;
    case SpanStrategy::External: {
            auto name = cast<Name>(plan.re)->getFullName();
            auto f = mCtxt.mExternals.find(name);
            assert(f != mCtxt.mExternals.end());
            auto matchEnd = f->second.extStream;
            const unsigned minlgth = externalCodeUnits(cast<Name>(plan.re));
            if (minlgth == 0) {
                // (A boundary alone: its matches are empty.)
                mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, makeAlt(), spans);
                break;
            }
            auto endOffset = f->second.offset;
            mPB.CreateKernelCall<FixedMatchSpansKernel>(minlgth, endOffset, nextCodeUnitEnds(matchEnd, endOffset), spans);
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                auto spanName = name + "Span";
                mPB.captureBitstream(spanName, spans);
            }
        }
        break;
    case SpanStrategy::Chain:
        chainSpans(plan.re, spans);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBitstream("chainSpans", spans);
        }
        break;
    case SpanStrategy::UniquePrefix:
        uniquePrefixSpans(plan, spans);
        break;
    case SpanStrategy::LengthClasses:
        lengthClassSpans(plan, spans);
        break;
    case SpanStrategy::NullableExtension:
        nullableExtensionSpans(plan, spans);
        break;
    case SpanStrategy::FilteredRepetition:
        filteredRepetitionSpans(plan, spans);
        break;
    case SpanStrategy::PrefixBeforeSuffix:
        prefixBeforeSuffixSpans(plan, spans);
        break;
    case SpanStrategy::LeadingStar: {
            // The spans of E, with the positions of the runs of C before them.
            StreamSet * const starts = mPB.CreateStreamSet(1);
            StreamSet * const runs = leadingStarStarts(*plan.leadingStar, starts, true);
            StreamSet * const restSpans = mPB.CreateStreamSet(1);
            getSpan(plan.parts.front(), restSpans);
            OrCombine(mPB, runs, restSpans, spans);
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                mPB.captureBitstream("leadingStarRuns", runs);
                mPB.captureBitstream("leadingStarRestSpans", restSpans);
            }
        }
        break;
    case SpanStrategy::MinimumLength: {
            RE * const re = plan.re;
            prepareExternals(re);
            StreamSet * matchEnd = mPB.CreateStreamSet(1);
            compileMatchEnds(plan.ends, matchEnd);
            auto minlgth = getLengthRange(re, mCtxt.mLengthAlphabet).first;
            auto offset = grepOffset(re, mCtxt.mIndexStream != nullptr);
            mPB.CreateKernelCall<FixedMatchSpansKernel>(minlgth, offset, nextCodeUnitEnds(matchEnd, offset), spans);
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                auto spanName = "minlen" + std::to_string(minlgth + offset);
                mPB.captureBitstream(spanName, spans);
            }
        }
        break;
    case SpanStrategy::Factored:
        getSpan(plan.parts.front(), spans);
        break;
    }
}

StreamSet * RE_PipelineBuilder::codeUnitBasis() {
    if (mCodeUnitBasis == nullptr) {
        mCodeUnitBasis = mCtxt.mCodeUnitStream;
        if (mCodeUnitBasis->getFieldWidth() > 1) {
            mCodeUnitBasis = mPB.CreateStreamSet(8, 1);
            Selected_S2P(mPB, mCtxt.mCodeUnitStream, mCodeUnitBasis);
        }
    }
    return mCodeUnitBasis;
}

CC * RE_PipelineBuilder::codeUnitCC(CC * cc) const {
    if (mCtxt.mMultiplexed && (cc->getAlphabet() == mCtxt.mMultiplexed->getSourceAlphabet())) {
        return mCtxt.mMultiplexed->transformCC(cc);
    }
    return cc;
}

std::vector<std::vector<CC *>> RE_PipelineBuilder::codeUnitStrings(const std::vector<std::vector<CC *>> & strings) const {
    std::vector<std::vector<CC *>> translated;
    for (const auto & str : strings) {
        translated.emplace_back();
        for (CC * cc : str) translated.back().push_back(codeUnitCC(cc));
    }
    return translated;
}

const cc::Alphabet * RE_PipelineBuilder::codeUnitEncoding() const {
    if (mCtxt.mMultiplexed) return mCtxt.mMultiplexed;
    return mCtxt.mCodeUnitAlphabet;
}

namespace {
// The streams of classes of the codes of a multiplexed alphabet (given as
// CCs of the alphabet), over the basis of the codes.
class MultiplexedClassesKernel final : public pablo::PabloKernel {
public:
    MultiplexedClassesKernel(LLVMTypeSystemInterface & ts, std::vector<CC *> ccs, StreamSet * basis, StreamSet * classes)
    : MultiplexedClassesKernel(ts, signature(ccs, basis), std::move(ccs), basis, classes) {}
    bool hasSignature() const override { return true; }
    llvm::StringRef getSignature() const override { return mSignature; }
protected:
    MultiplexedClassesKernel(LLVMTypeSystemInterface & ts, std::string sig, std::vector<CC *> && ccs,
                             StreamSet * basis, StreamSet * classes)
    : PabloKernel(ts, "mpxcc_" + getStringHash(sig), {Binding{"basis", basis}}, {Binding{"classes", classes}}),
      mCCs(std::move(ccs)), mSignature(std::move(sig)) {}
    static std::string signature(const std::vector<CC *> & ccs, StreamSet * basis) {
        std::string sig = std::to_string(basis->getNumElements());
        for (const CC * cc : ccs) sig += "|" + cc->canonicalName();
        return sig;
    }
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        cc::Parabix_CC_Compiler_Builder ccc(getInputStreamSet("basis"));
        std::vector<PabloAST *> classes;
        for (CC * cc : mCCs) classes.push_back(pb.createInFile(ccc.compileCC(cc, pb)));
        writeOutputStreamSet("classes", classes);
    }
private:
    const std::vector<CC *> mCCs;
    const std::string mSignature;
};
}

void RE_PipelineBuilder::compileClasses(const std::vector<CC *> & ccs, StreamSet * out, StreamSet * basis) {
    if (mCtxt.mMultiplexed) {
        std::vector<CC *> codes;
        for (CC * cc : ccs) codes.push_back(codeUnitCC(cc));
        mPB.CreateKernelCall<MultiplexedClassesKernel>(codes, mCtxt.mCodeUnitStream, out);
    } else {
        mPB.CreateKernelFamilyCall<CharClassesKernel>(ccs, basis ? basis : codeUnitBasis(), out);
    }
}

StreamSet * RE_PipelineBuilder::classStream(RE * re, CC * cc) {
    // The class may already be an external (e.g. a property), whose kernel
    // must then be the one used.
    StreamSet * strm = nullptr;
    if (Name * const n = dyn_cast<Name>(re)) {
        if (n->getDefinition()) compileExternal(n);
        auto f = mCtxt.mExternals.find(n->getFullName());
        if (f != mCtxt.mExternals.end()) strm = f->second.extStream;
    }
    if (strm == nullptr) {
        strm = mPB.CreateStreamSet(1);
        std::set<Name *> names;
        re::gatherNames(re, names);
        if (names.empty()) {
            compileClasses(std::vector<re::CC *>{cc}, strm);
        } else {
            // A class over externals (e.g. \W, the complement of the property
            // word): computed from them rather than from the codepoints.
            assert (grepOffset(re, mCtxt.mIndexStream != nullptr) == 0);
            prepareExternals(re);
            mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, re, strm);
        }
    }
    // Within a text mask, the positions of the class in the text of matches
    // (classStream is used for the classes of the stars of chains, outside
    // their contexts; a chain within a positive lookahead is compiled without
    // the text mask, see compileExternal).
    if (mCtxt.mTextMask) {
        StreamSet * const masked = mPB.CreateStreamSet(1);
        AndCombine(mPB, strm, mCtxt.mTextMask, masked);
        strm = masked;
    }
    return strm;
}

void RE_PipelineBuilder::uniquePrefixSpans(const SpanPlan & plan, StreamSet * spans) {
    Name * const pfxName = plan.prefixName;
    compileExternal(pfxName);
    auto fp = mCtxt.mExternals.find(pfxName->getFullName());
    assert(fp != mCtxt.mExternals.end());
    StreamSet * const pfxStrm = fp->second.extStream;
    const auto pfxLgth = externalCodeUnits(pfxName);
    const auto pfxOffset = fp->second.offset;
    RE * const split = plan.split;
    prepareExternals(split);
    StreamSet * matchEnd = mPB.CreateStreamSet(1);
    compileMatchEnds(plan.ends, matchEnd);
    const unsigned endOffset = grepOffset(split, mCtxt.mIndexStream != nullptr);
    StreamSet * endBack = nullptr;
    StreamSet * atPrefix = nullptr;
    if ((endOffset == 0) && (mCtxt.mIndexStream != nullptr)) {
        // With an index, ends at the last code units of the matches, after a
        // suffix that may be zero-width (as of \p{L}$, or a lookahead read as
        // an external), may be at their own prefixes (the prefix is unique),
        // which the shift back (to the position before) would pass: they are
        // kept in place, and the others shifted.  (Not the ends moved to the
        // next code units: the text may have no position after its last.)
        atPrefix = mPB.CreateStreamSet(1);
        AndCombine(mPB, matchEnd, pfxStrm, atPrefix);
        StreamSet * const others = mPB.CreateStreamSet(1);
        XorCombine(mPB, matchEnd, atPrefix, others);
        endBack = uniquePrefixEndsBack(pfxStrm, matchEnd, others);
    } else {
        // Ends after the matches, at the next characters, are at their first
        // code units (see nextCodeUnitEnds): an end at the last code unit of
        // a character of several code units that begins the next match would
        // be past the prefix of that match.
        matchEnd = nextCodeUnitEnds(matchEnd, endOffset);
        endBack = uniquePrefixEndsBack(pfxStrm, matchEnd);
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("pfxStrm", pfxStrm);
        mPB.captureBitstream("endBack", endBack);
        mPB.captureBitstream("matchEnd", matchEnd);
        if (atPrefix) mPB.captureBitstream("endsAtPrefix", atPrefix);
    }
    mPB.CreateKernelCall<LongestSpan>(pfxLgth + pfxOffset - 1, endOffset, pfxStrm, endBack, matchEnd, spans, atPrefix);
}

StreamSet * RE_PipelineBuilder::prefixYEnds(const SpanPlan & plan, std::vector<StreamSet *> * suffixSpans) {
    // The ends of P Y in the matches, at their last code units: the ends of
    // P Y S_k shifted back by k (with the spans of the S_k after them).
    std::vector<StreamSet *> yEnds;
    for (const auto & c : plan.suffixClasses) {
        prepareExternals(c.second.first);
        StreamSet * const xsEnds = mPB.CreateStreamSet(1);
        compileMatchEnds(c.second.second, xsEnds);
        if (c.first == 0) {
            yEnds.push_back(xsEnds);
            continue;
        }
        StreamSet * const back = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<ShiftBack>(xsEnds, back, c.first);
        yEnds.push_back(back);
        if (suffixSpans) {
            StreamSet * const span = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<FixedMatchSpansKernel>(c.first, 0, xsEnds, span);
            suffixSpans->push_back(span);
        }
    }
    if (yEnds.size() == 1) return yEnds.front();
    StreamSet * const yEnd = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<StreamsMerge>(yEnds, yEnd);
    return yEnd;
}

void RE_PipelineBuilder::prefixBeforeSuffixSpans(const SpanPlan & plan, StreamSet * spans) {
    Name * const pfxName = plan.prefixName;
    compileExternal(pfxName);
    auto fp = mCtxt.mExternals.find(pfxName->getFullName());
    assert(fp != mCtxt.mExternals.end());
    StreamSet * const pfxStrm = fp->second.extStream;
    const auto pfxLgth = externalCodeUnits(pfxName);
    const auto pfxOffset = fp->second.offset;
    std::vector<StreamSet *> allSpans;
    StreamSet * const yEnd = prefixYEnds(plan, &allSpans);
    // P ends nowhere in a match after its own P, up to the end of Y, and Y
    // is not empty: each end of P Y is shifted back to an end of P Y of the
    // same P, or to that P.
    StreamSet * const endBack = uniquePrefixEndsBack(pfxStrm, yEnd);
    StreamSet * const pySpan = allSpans.empty() ? spans : mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<LongestSpan>(pfxLgth + pfxOffset - 1, 0, pfxStrm, endBack, yEnd, pySpan);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("pfxStrm", pfxStrm);
        mPB.captureBitstream("prefixYEnds", yEnd);
        mPB.captureBitstream("prefixYEndBack", endBack);
    }
    if (allSpans.empty()) return;
    allSpans.push_back(pySpan);
    mPB.CreateKernelCall<StreamsMerge>(allSpans, spans);
}

void RE_PipelineBuilder::prefixBeforeSuffixStarts(const SpanPlan & plan, StreamSet * starts) {
    Name * const pfxName = plan.prefixName;
    compileExternal(pfxName);
    auto fp = mCtxt.mExternals.find(pfxName->getFullName());
    assert(fp != mCtxt.mExternals.end());
    StreamSet * const pfxStrm = fp->second.extStream;
    // (P is of a fixed length in code units, see planPrefixBeforeSuffixSpans.)
    const int shift = externalCodeUnits(pfxName) - 1 + static_cast<int>(fp->second.offset);
    // The matches of P reached from the ends of P Y begin the matches.
    StreamSet * const endBack = uniquePrefixEndsBack(pfxStrm, prefixYEnds(plan, nullptr));
    StreamSet * const atPrefix = (shift <= 0) ? starts : mPB.CreateStreamSet(1);
    AndCombine(mPB, pfxStrm, endBack, atPrefix);
    if (shift > 0) {
        mPB.CreateKernelCall<ShiftBack>(atPrefix, starts, shift);
    }
}

void RE_PipelineBuilder::filteredRepetitionStarts(const SpanPlan & plan, StreamSet * starts) {
    FilteredMatchStreams fm = filteredMatchStreams(plan, false);
    std::vector<StreamSet *> classStarts;
    for (const auto & c : plan.classes) {
        RE * const cls = c.second.first;
        StreamSet * const classEnds = mPB.CreateStreamSet(1);
        compileMatchEnds(c.second.second, classEnds);
        const int shift = std::max(0, c.first - 1 + static_cast<int>(grepOffset(cls)));
        StreamSet * const atFirst = ((shift == 0) && (plan.classes.size() == 1)) ? starts : mPB.CreateStreamSet(1);
        AndCombine(mPB, classEnds, fm.first, atFirst);
        StreamSet * s = atFirst;
        if (shift > 0) {
            s = (plan.classes.size() == 1) ? starts : mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<ShiftBack>(atFirst, s, shift);
        }
        classStarts.push_back(s);
    }
    if (classStarts.size() > 1) {
        mPB.CreateKernelCall<StreamsMerge>(classStarts, starts);
    }
}

void RE_PipelineBuilder::filteredRepetitionSpans(const SpanPlan & plan, StreamSet * spans) {
    FilteredMatchStreams fm = filteredMatchStreams(plan, true);
    std::vector<StreamSet *> allSpans = fm.suffixSpans;
    if (fm.joined) {
        StreamSet * const span = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<JoinedOccurrenceSpans>(fm.joined, fm.occurrences, span);
        allSpans.push_back(span);
    }
    // The spans of P E1 C, ending at the first occurrences.
    for (const auto & c : plan.classes) {
        StreamSet * const classEnds = mPB.CreateStreamSet(1);
        compileMatchEnds(c.second.second, classEnds);
        StreamSet * const atFirst = mPB.CreateStreamSet(1);
        AndCombine(mPB, classEnds, fm.first, atFirst);
        StreamSet * const span = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<FixedMatchSpansKernel>(c.first, 0, atFirst, span);
        allSpans.push_back(span);
    }
    if (allSpans.size() == 1) {
        mPB.CreateKernelCall<StreamSelect>(spans, Select(allSpans.front(), {0}));
    } else {
        mPB.CreateKernelCall<StreamsMerge>(allSpans, spans);
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("filteredFirst", fm.first);
        mPB.captureBitstream("filteredSpans", spans);
    }
}

RE_PipelineBuilder::FilteredMatchStreams RE_PipelineBuilder::filteredMatchStreams(const SpanPlan & plan, bool spans) {
    FilteredMatchStreams fm;
    const EndsPlan & ends = plan.ends;
    filteredRepetition(ends);
    const FilteredStreams & fs = mFilteredStreams.at(ends.filtered->getFullName());
    StreamSet * const occurrences = fs.occurrences;
    const unsigned m = static_cast<unsigned>(ends.rep->getLB());
    const unsigned n = static_cast<unsigned>(ends.rep->getUB());
    // The last occurrences of the matches, and (for spans) the spans after them.
    std::vector<StreamSet *> lasts;
    for (const auto & c : plan.suffixClasses) {
        StreamSet * const xsEnds = mPB.CreateStreamSet(1);
        compileMatchEnds(c.second.second, xsEnds);
        if (c.first == 0) {
            lasts.push_back(xsEnds);
            continue;
        }
        StreamSet * const last = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<ShiftBack>(xsEnds, last, c.first);
        lasts.push_back(last);
        if (spans) {
            StreamSet * const span = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<FixedMatchSpansKernel>(c.first, 0, xsEnds, span);
            fm.suffixSpans.push_back(span);
        }
    }
    StreamSet * last = lasts.front();
    if (lasts.size() > 1) {
        last = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<StreamsMerge>(lasts, last);
    }
    StreamSet * const lastF = mPB.CreateStreamSet(1);
    FilterByMask(mPB, occurrences, last, lastF);
    fm.occurrences = occurrences;
    if (ends.rep->getUB() == Rep::UNBOUNDED_REP) {
        // R{m,}: the occurrences from which a last is reached (see
        // FilteredLastRuns), and the runs of steps for m - 1.
        StreamSet * const run = mPB.CreateStreamSet(1);
        StreamSet * const linked = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<FilteredLastRuns>(lastF, fs.step, run, linked);
        StreamSet * const runIndex = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<StarLookaheadIndex>(run, nullptr, runIndex);
        StreamSet * const runStarts = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<IndexedShiftBack>(runIndex, linked, runStarts);
        StreamSet * const reachLinked = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<StarLookaheadSpans>(0, run, nullptr, runStarts, linked, reachLinked);
        StreamSet * const reachF = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<StreamsMerge>(std::vector<StreamSet *>{reachLinked, lastF}, reachF);
        std::vector<StreamSet *> cont;
        if (m > 1) {
            StreamSet * reach = lastF;
            StreamSet * const cont0 = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<ShiftBack>(fs.step, cont0, 1);
            cont.push_back(cont0);
            for (unsigned d = 1; (2 * d) <= (m - 1); d *= 2) {
                StreamSet * const r2 = mPB.CreateStreamSet(1);
                StreamSet * const c2 = mPB.CreateStreamSet(1);
                mPB.CreateKernelCall<FilteredBackReachStep>(d, reach, cont.back(), r2, c2);
                reach = r2;
                cont.push_back(c2);
            }
        }
        StreamSet * const firstF = mPB.CreateStreamSet(1);
        StreamSet * const joinedF = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<FilteredUnboundedKernel>(m, fs.start, fs.step, reachF, cont, firstF, joinedF);
        fm.first = mPB.CreateStreamSet(1);
        SpreadByMask(mPB, occurrences, firstF, fm.first);
        if (spans) {
            fm.joined = mPB.CreateStreamSet(1);
            SpreadByMask(mPB, occurrences, joinedF, fm.joined);
        }
        return fm;
    }
    // In the positions of the occurrences, for the sub-ranges [a,b] of [m,n]
    // with b <= 2a - 1: the first occurrences of the matches, and those
    // joined to the next within a match (FilteredRangeKernel).
    std::vector<std::pair<unsigned, unsigned>> ranges;
    for (unsigned a = m; a <= n; ) {
        const unsigned b = std::min(2 * a - 1, n);
        ranges.emplace_back(a, b);
        a = b + 1;
    }
    std::vector<StreamSet *> rangeEnds;
    if (ranges.size() > 1) {
        for (const auto & r : ranges) {
            StreamSet * const e = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<FilteredRepetitionKernel>(r.first, r.second, fs.start, fs.step, e);
            rangeEnds.push_back(e);
        }
    }
    std::vector<StreamSet *> reach, cont;
    if (m != n) {
        reach.push_back(lastF);
        StreamSet * const cont0 = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<ShiftBack>(fs.step, cont0, 1);
        cont.push_back(cont0);
        for (unsigned d = 1; (2 * d) <= n; d *= 2) {
            StreamSet * const r2 = mPB.CreateStreamSet(1);
            StreamSet * const c2 = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<FilteredBackReachStep>(d, reach.back(), cont.back(), r2, c2);
            reach.push_back(r2);
            cont.push_back(c2);
        }
    }
    StreamSet * const firstF = mPB.CreateStreamSet(1);
    StreamSet * const joinedF = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<FilteredRangeKernel>(ranges, fs.start, lastF, rangeEnds, reach, cont, firstF, joinedF);
    fm.first = mPB.CreateStreamSet(1);
    SpreadByMask(mPB, occurrences, firstF, fm.first);
    if (spans && (n > 1)) {
        fm.joined = mPB.CreateStreamSet(1);
        SpreadByMask(mPB, occurrences, joinedF, fm.joined);
    }
    return fm;
}

void RE_PipelineBuilder::nullableExtensionSpans(const SpanPlan & plan, StreamSet * spans) {
    prepareExternals(plan.re);
    StreamSet * const matchEnd = mPB.CreateStreamSet(1);
    compileMatchEnds(plan.ends, matchEnd);
    StreamSet * const baseSpans = mPB.CreateStreamSet(1);
    getSpan(plan.parts.front(), baseSpans);
    OrCombine(mPB, baseSpans, matchEnd, spans);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("extensionEnds", matchEnd);
        mPB.captureBitstream("extensionSpans", spans);
    }
}

namespace {
// The strings matched by r (an alternation of sequences of items resolving
// to character classes), or false if r is not of that form.
bool classStrings(RE * r, std::vector<std::vector<CC *>> & strings) {
    if (CC * const cc = resolveCharClass(r)) {
        strings.push_back({cc});
        return !cc->empty();
    }
    return parseStringClass(r, strings);
}

// Is every string matched by Y also matched by X (character classes, or
// string classes; see classStrings)?
bool coversStrings(RE * X, RE * Y) {
    std::vector<std::vector<CC *>> xs, ys;
    if (!classStrings(X, xs) || !classStrings(Y, ys)) return false;
    for (const auto & y : ys) {
        bool covered = false;
        for (const auto & x : xs) {
            if (x.size() != y.size()) continue;
            covered = true;
            for (size_t i = 0; covered && (i < y.size()); ++i) covered = y[i]->subset(*x[i]);
            if (covered) break;
        }
        if (!covered) return false;
    }
    return true;
}

// An assertion, possibly as the definition of a name (an externalized
// assertion), or nullptr.
Assertion * definedAssertion(RE * r) {
    while (Name * const n = dyn_cast<Name>(r)) {
        if (n->getDefinition() == nullptr) return nullptr;
        r = n->getDefinition();
    }
    return dyn_cast<Assertion>(r);
}

// A negative lookahead assertion (see definedAssertion), or nullptr.
Assertion * negativeLookahead(RE * r) {
    Assertion * const a = definedAssertion(r);
    if ((a == nullptr) || (a->getKind() != Assertion::Kind::LookAhead) || (a->getSense() != Assertion::Sense::Negative)) {
        return nullptr;
    }
    return a;
}

// Is r a lookahead assertion (see definedAssertion)?
bool isLookahead(RE * r) {
    Assertion * const a = definedAssertion(r);
    return a && (a->getKind() == Assertion::Kind::LookAhead);
}

// Do the negative lookaheads among the assertions fail wherever an
// occurrence of a string of X begins: does each string of X begin with (a
// subset of) a string of the body of one of them?
bool excludesStrings(RE * X, const std::vector<RE *> & assertions) {
    std::vector<std::vector<CC *>> xs;
    if (!classStrings(X, xs)) return false;
    // The one-character strings of the lookaheads exclude their union.
    std::vector<std::vector<CC *>> ys;
    CC * single = nullptr;
    for (RE * a : assertions) {
        if (Assertion * const la = negativeLookahead(a)) {
            std::vector<std::vector<CC *>> strings;
            if (!classStrings(la->getAsserted(), strings)) continue;
            for (auto & y : strings) {
                if ((y.size() == 1) && (single == nullptr || single->getAlphabet() == y[0]->getAlphabet())) {
                    single = single ? makeCC(single, y[0]) : y[0];
                } else {
                    ys.push_back(y);
                }
            }
        }
    }
    if (single) ys.push_back({single});
    for (const auto & x : xs) {
        bool excluded = false;
        for (const auto & y : ys) {
            if (y.size() > x.size()) continue;
            excluded = true;
            for (size_t i = 0; excluded && (i < y.size()); ++i) excluded = x[i]->subset(*y[i]);
            if (excluded) break;
        }
        if (!excluded) return false;
    }
    return true;
}

// Is r a lookbehind assertion (see definedAssertion)?
bool isLookbehind(RE * r) {
    Assertion * const a = definedAssertion(r);
    return a && (a->getKind() == Assertion::Kind::LookBehind);
}
}

void RE_PipelineBuilder::characterSpanMarks(const std::vector<std::pair<unsigned, StreamSet *>> & ends, StreamSet * out) {
    // From the furthest: the ends moved back one character at a time, with
    // those of each length joined as they are reached; each stream so formed
    // marks the last code units of the characters at that distance from the
    // starts.
    unsigned furthest = 0;
    for (const auto & e : ends) furthest = std::max(furthest, e.first);
    StreamSet * moved = nullptr;
    std::vector<StreamSet *> marks;
    for (unsigned k = furthest; k > 0; --k) {
        if (moved) {
            StreamSet * const back = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<IndexedShiftBack>(mCtxt.mIndexStream, moved, back);
            moved = back;
        }
        for (const auto & e : ends) {
            if (e.first != k) continue;
            if (moved == nullptr) {
                moved = e.second;
            } else {
                StreamSet * const both = mPB.CreateStreamSet(1);
                OrCombine(mPB, moved, e.second, both);
                moved = both;
            }
        }
        if (moved) marks.push_back(moved);
    }
    mPB.CreateKernelCall<StreamsMerge>(marks, out);
}

void RE_PipelineBuilder::lengthClassSpans(const SpanPlan & plan, StreamSet * spans) {
    if (mCtxt.mIndexStream != nullptr) {
        // The UTF-8 indexed mode: lengths in characters, the ends at the last
        // code units (those of a match marked at the next character moved
        // back to its own), and the spans of the last code units of the
        // characters, completed by CharacterSpans.
        std::vector<std::pair<unsigned, StreamSet *>> ends;
        for (const auto & c : plan.classes) {
            prepareExternals(c.second.first);
            StreamSet * matchEnd = mPB.CreateStreamSet(1);
            compileMatchEnds(c.second.second, matchEnd);
            if (grepOffset(c.second.first, true) > 0) {
                StreamSet * const back = mPB.CreateStreamSet(1);
                mPB.CreateKernelCall<IndexedShiftBack>(mCtxt.mIndexStream, matchEnd, back);
                matchEnd = back;
            }
            ends.emplace_back(static_cast<unsigned>(c.first), matchEnd);
        }
        characterSpanMarks(ends, spans);
        return;
    }
    std::vector<StreamSet *> allSpans;
    for (const auto & c : plan.classes) {
        RE * const cls = c.second.first;
        prepareExternals(cls);
        StreamSet * const matchEnd = mPB.CreateStreamSet(1);
        compileMatchEnds(c.second.second, matchEnd);
        StreamSet * const span = (plan.classes.size() == 1) ? spans : mPB.CreateStreamSet(1);
        const unsigned offset = grepOffset(cls, mCtxt.mIndexStream != nullptr);
        mPB.CreateKernelCall<FixedMatchSpansKernel>(c.first, offset, nextCodeUnitEnds(matchEnd, offset), span);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBitstream("lengthClass" + std::to_string(c.first), span);
        }
        allSpans.push_back(span);
    }
    if (allSpans.size() > 1) {
        mPB.CreateKernelCall<StreamsMerge>(allSpans, spans);
    }
}

//
// A lookahead chain, possibly preceded by lookbehinds and followed by final
// stars or lookaheads, as matched by chainSpans and chainFormStarts (see
// parseChainForm).
//
struct ChainForm {
    // A final star: 's' of a class cc, 'c' of a string class (strings).
    struct Final {
        char kind;
        RE * re;
        CC * cc;
        std::vector<std::vector<CC *>> strings;
    };
    std::vector<RE *> lookbehinds;      // at the start: restrict the starts
    std::vector<RE *> afterChain;       // lookaheads after the chain
    std::vector<Final> finals;          // from the right
    bool occurrenceRequired = false;    // an occurrence of the first final string class
    std::vector<LookaheadSegment> segments;
};

// Parse an RE as a chain with final stars (see chainSpans): no kernels are
// made, so that the form can be checked before compiling.
static bool parseChainForm(RE * re, const cc::Alphabet * lengthAlphabet, ChainForm & form) {
    std::vector<RE *> elems;
    if (Seq * seq = dyn_cast<Seq>(re)) {
        elems.assign(seq->begin(), seq->end());
    } else {
        elems.push_back(re);
    }
    // A final lookahead of the end of the text, (?=$), is the end of the text.
    if (!elems.empty() && isEndLookahead(elems.back())) elems.back() = makeEnd();
    // Lookbehinds at the start hold at the starts of the matches: they are
    // compiled on their own and restrict the starts of the rest.
    const auto lookbehindEnd = std::find_if_not(elems.begin(), elems.end(), isLookbehind);
    form.lookbehinds.assign(elems.begin(), lookbehindEnd);
    elems.erase(elems.begin(), lookbehindEnd);
    if (elems.empty()) return false;
    // Negative lookaheads (?!Y) at the end (possibly externalized), following
    // a final star X{lb,} where every string of Y is a string of X (as in the
    // possessive form X{lb,} (?!X)), do not change the spans: the furthest
    // end of a match from each start cannot be followed by Y, as X{lb,} would
    // extend over it.  They are dropped.
    size_t n = elems.size();
    while ((n > 1) && negativeLookahead(elems[n - 1])) {
        n--;
    }
    if (n < elems.size()) {
        Rep * const rep = dyn_cast<Rep>(elems[n - 1]);
        if (rep && (rep->getUB() == Rep::UNBOUNDED_REP)) {
            bool covered = true;
            for (size_t i = n; covered && (i < elems.size()); ++i) {
                covered = coversStrings(rep->getRE(), negativeLookahead(elems[i])->getAsserted());
            }
            if (covered) elems.resize(n);
        }
    }
    // Lookaheads at the end following a final star X{lb,}, whose negative
    // lookaheads fail wherever an occurrence of X begins (as in the
    // possessive form X{lb,} (?!X) followed by an after context), hold only
    // at the ends of the runs of X.  Unless they are all one-character
    // lookaheads (which the chain itself handles), they are compiled on their
    // own, as the positions where the rest after the chain holds, and the
    // star is the last segment of the chain.
    std::vector<RE *> & afterChain = form.afterChain;
    {
        size_t m = elems.size();
        while ((m > 1) && isLookahead(elems[m - 1])) {
            m--;
        }
        const std::vector<RE *> lookaheads(elems.begin() + m, elems.end());
        Rep * const rep = lookaheads.empty() ? nullptr : dyn_cast<Rep>(elems[m - 1]);
        const bool oneCharacter = std::all_of(lookaheads.begin(), lookaheads.end(), [](RE * a) {
            return resolveCharClass(definedAssertion(a)->getAsserted()) != nullptr;
        });
        if (rep && (rep->getUB() == Rep::UNBOUNDED_REP) && !oneCharacter && excludesStrings(rep->getRE(), lookaheads)) {
            afterChain = lookaheads;
            elems.resize(m);
        }
    }
    // Final stars, each of a class or of a string class: a final X{lb,} of a
    // class with lb > 0 is X{lb} followed by X*, where X{lb} ends the chain;
    // a string class with lb = 1 must be the first final star, and the
    // chain then ends where an occurrence begins.  (Kernels are created only
    // once the form is known.)
    using Final = ChainForm::Final;
    std::vector<Final> & finals = form.finals;
    bool & occurrenceRequired = form.occurrenceRequired;
    while (afterChain.empty() && !elems.empty()) {
        Rep * const rep = dyn_cast<Rep>(elems.back());
        if ((rep == nullptr) || (rep->getUB() != Rep::UNBOUNDED_REP)) break;
        RE * const X = rep->getRE();
        const int lb = rep->getLB();
        Final f{0, X, nullptr, {}};
        if ((f.cc = resolveCharClass(X))) {
            f.kind = 's';
            elems.pop_back();
            finals.push_back(f);
            if (lb > 0) {
                elems.push_back(makeRep(X, lb, lb));
                break;
            }
        } else if ((lb <= 1) && parseStringClass(X, f.strings) && isRepeatableStringClass(f.strings)) {
            f.kind = 'c';
            elems.pop_back();
            finals.push_back(f);
            // With lb = 1, an occurrence must begin where the chain ends.
            if (lb == 1) {
                occurrenceRequired = true;
                break;
            }
        } else {
            break;
        }
    }
    std::vector<LookaheadSegment> & segments = form.segments;
    if (elems.empty()) {
        if (!occurrenceRequired) return false;
    } else {
        // When an occurrence of the first final string class is required,
        // the chain is parsed as followed by a lookahead to the first
        // characters of the strings (so that a star at its end is checked
        // against them), which is then replaced by the starts of the
        // occurrences (Hend, below).
        if (occurrenceRequired) {
            CC * first = nullptr;
            for (const auto & str : finals.back().strings) first = first ? makeCC(first, str[0]) : str[0];
            elems.push_back(makeLookAheadAssertion(first));
        }
        // Likewise, lookaheads after the chain are parsed as a lookahead to
        // the characters that can follow its final star (not of a class X,
        // or any character after a string class), which is then replaced by
        // the positions where they hold (Hend, below).
        if (!afterChain.empty()) {
            RE * const X = cast<Rep>(elems.back())->getRE();
            if (CC * const cc = resolveCharClass(X)) {
                elems.push_back(makeNegativeLookAheadAssertion(cc));
            } else {
                std::vector<std::vector<CC *>> strings;
                if (!classStrings(X, strings)) return false;
                const cc::Alphabet * const alphabet = strings[0][0]->getAlphabet();
                elems.push_back(makeLookAheadAssertion(makeCC(0, UCD::UNICODE_MAX, alphabet)));
            }
        }
        if (!parseLookaheadChain(makeSeq(elems.begin(), elems.end()), lengthAlphabet, segments, false, true)) {
            return false;
        }
        if (occurrenceRequired || !afterChain.empty()) segments.pop_back();
        if (segments.empty()) return false;
    }
    return true;
}

// For spans: the alternatives that are sequences with the same items up to
// and including their last unbounded repetition (a star), followed by items
// of bounded length, are merged into one, the shared items followed by the
// alternation of the rest, where that is a chain (with a fixed segment of
// several lengths, see parseLookaheadChain).  The star is then processed once
// for all of them, as for the alternatives of the permutation after x+ in
// x+\A{a|bc}q.  The union of the spans is the same.  The other alternatives
// are kept, in order.
static std::vector<RE *> mergeSharedStarAlternatives(Alt * a, const cc::Alphabet * lengthAlphabet) {
    std::vector<RE *> alts(a->begin(), a->end());
    // The shared items, and the alternatives with them (index, rest).
    std::map<RE *, std::vector<std::pair<size_t, RE *>>, MemoizerComparator> groups;
    std::vector<RE *> order;    // the shared items, in order of their first alternative
    for (size_t i = 0; i < alts.size(); ++i) {
        Seq * const seq = dyn_cast<Seq>(alts[i]);
        if (seq == nullptr) continue;
        size_t k = seq->size();
        for (size_t j = seq->size(); j > 0; --j) {
            const Rep * const rep = dyn_cast<Rep>((*seq)[j - 1]);
            if (rep && (rep->getUB() == Rep::UNBOUNDED_REP)) {
                k = j;
                break;
            }
        }
        if ((k == seq->size()) || (k == 0)) continue;
        RE * const rest = makeSeq(seq->begin() + k, seq->end());
        if (getLengthRange(rest, lengthAlphabet).second == INT_MAX) continue;
        RE * const shared = makeSeq(seq->begin(), seq->begin() + k);
        auto f = groups.find(shared);
        if (f == groups.end()) {
            order.push_back(shared);
            f = groups.emplace(shared, std::vector<std::pair<size_t, RE *>>{}).first;
        }
        f->second.emplace_back(i, rest);
    }
    bool merged = false;
    for (RE * shared : order) {
        const auto & members = groups.find(shared)->second;
        if (members.size() < 2) continue;
        std::vector<RE *> rests;
        for (const auto & m : members) rests.push_back(m.second);
        RE * const combined = makeSeq({shared, makeAlt(rests.begin(), rests.end())});
        ChainForm form;
        if (!parseChainForm(combined, lengthAlphabet, form)) continue;
        alts[members.front().first] = combined;
        for (size_t m = 1; m < members.size(); ++m) alts[members[m].first] = nullptr;
        merged = true;
    }
    if (merged) alts.erase(std::remove(alts.begin(), alts.end(), nullptr), alts.end());
    return alts;
}

StreamSet * RE_PipelineBuilder::chainFormStarts(const ChainForm & form, std::vector<ChainStepStreams> & rec,
                                                std::vector<ChainCoverage::Final> & finalSteps, StreamSet * out) {
    // The streams of the final stars are made for the coverage (finalSteps
    // given), or for the starts when an occurrence of the first is required.
    // (A kernel whose output is not used would be removed from the pipeline.)
    const bool coverage = (out == nullptr);
    for (auto f = form.finals.rbegin(); f != form.finals.rend(); ++f) {
        if (!coverage && !(form.occurrenceRequired && finalSteps.empty())) break;
        StreamSet * strm = nullptr;
        if (f->kind == 's') {
            strm = classStream(f->re, f->cc);
        } else {
            strm = stringClassFillStartsEnds(mPB, codeUnitStrings(f->strings), codeUnitBasis(), mCtxt.mMatchFollows,
                                             StringGuards{}, mCtxt.mTextMask);
        }
        finalSteps.push_back(ChainCoverage::Final{f->kind, strm});
    }
    // The starts of the occurrences of the first final star, if one is
    // required, or where the lookaheads after the chain hold (compiled as a
    // zero-width RE, whose matches are marked at the positions after which
    // they hold, as are the starts).
    StreamSet * Hend = nullptr;
    if (!form.afterChain.empty()) {
        for (RE * e : form.afterChain) prepareExternals(e);
        Hend = mPB.CreateStreamSet(1);
        mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, makeSeq(form.afterChain.begin(), form.afterChain.end()), Hend);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBitstream("afterChainHolds", Hend);
        }
    } else if (form.occurrenceRequired) {
        Hend = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<StreamSelect>(Hend, Select(finalSteps.front().strm, {1}));
    }
    StreamSet * starts = form.segments.empty() ? Hend : chainMatchStarts(form.segments, &rec, Hend);
    if (!form.lookbehinds.empty()) {
        for (RE * e : form.lookbehinds) prepareExternals(e);
        StreamSet * const holds = mPB.CreateStreamSet(1);
        mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, makeSeq(form.lookbehinds.begin(), form.lookbehinds.end()), holds);
        StreamSet * const restricted = out ? out : mPB.CreateStreamSet(1);
        AndCombine(mPB, starts, holds, restricted);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBitstream("chainStarts", starts);
            mPB.captureBitstream("lookbehindHolds", holds);
        }
        starts = restricted;
    }
    if (out && (starts != out)) {
        mPB.CreateKernelCall<StreamSelect>(out, Select(starts, {0}));
        starts = out;
    }
    return starts;
}

void RE_PipelineBuilder::chainSpans(RE * re, StreamSet * spans) {
    // Chains are compiled with one position per code unit (as planned).
    assert(mCtxt.mIndexStream == nullptr);
    ChainForm form;
    if (!parseChainForm(re, mCtxt.mLengthAlphabet, form)) {
        llvm::report_fatal_error("chainSpans: not a chain form");
    }
    std::vector<ChainStepStreams> rec;
    std::vector<ChainCoverage::Final> finalSteps;
    StreamSet * const starts = chainFormStarts(form, rec, finalSteps);
    const std::vector<LookaheadSegment> & segments = form.segments;
    std::vector<ChainCoverage::Step> steps;
    for (unsigned i = 0; i < segments.size(); ++i) {
        const LookaheadSegment & seg = segments[i];
        ChainCoverage::Step step{'z', 0, rec[i].Hnext, rec[i].cls, rec[i].fse, rec[i].index, rec[i].goodNext};
        if (seg.end || seg.assertion) {
            step.kind = 'z';
        } else if (!seg.star && !seg.lengths.empty()) {
            step.kind = 'm';
            step.n = static_cast<unsigned>(seg.lengths.size());
            for (const auto & c : seg.lengths) step.lengths.push_back(static_cast<unsigned>(c.first));
            step.classStarts = rec[i].classStarts;
        } else if (!seg.star) {
            step.kind = 'f';
            step.n = static_cast<unsigned>(seg.length);
        } else {
            step.kind = seg.strings.empty() ? 's' : 'c';
            step.n = static_cast<unsigned>(seg.lb);
        }
        steps.push_back(step);
    }
    mPB.CreateKernelCall<ChainCoverage>(starts, steps, finalSteps, mCtxt.mMatchFollows, spans);
}

//
// The strategies for the starts of the matches of an alternative of an RE as
// compiled (see RE_PipelineBuilder::matchStartsPipeline):
//   FixedLength:  the ends of the matches, shifted back by the length (and
//                 the offset of the marks after the ends);
//   (In the UTF-8 indexed mode, the lengths of FixedLength and LengthClasses
//   are in characters (getCharacterLengthRange), and the ends are moved back
//   along the index, then to the first code units of the characters reached,
//   see characterStarts; a unique prefix of variable length in code units
//   likewise.  Filtered repetitions, which count one position per code unit,
//   and lookahead chains, compiled with one position per character, are not
//   used; nor are starts by reversal.)
//   UniquePrefix: after any lookbehinds at its start, a prefix of fixed length
//                 that can match nowhere else within a match (ParseUniquePrefix),
//                 followed by a suffix that is not nullable: the matches of the
//                 prefix that begin matches, restricted to where the
//                 lookbehinds hold;
//   LengthClasses: a bounded RE, as the alternation of its matches of each
//                 length (lengthClasses), each of fixed length;
//   Chain:        a lookahead chain with final stars (parseChainForm), with
//                 Unicode code units.
//
//   FilteredRepetition: P R{m,n} S with R filtered (planFilteredRepetitionSpans):
//                 the classes of P E1 C ending at the first occurrences of C
//                 in the matches (filteredRepetitionStarts), shifted back.
//   PrefixBeforeSuffix: P Y S, P unique in P Y (parsePrefixBeforeSuffix):
//                 the matches of P reached from the ends of P Y
//                 (prefixBeforeSuffixStarts), shifted back.
//   LeadingStar:  after any lookbehinds at its start (not in the UTF-8
//                 indexed mode), C{lb,} E with C a class (of one code unit,
//                 in byte mode) and E not nullable, with a strategy of its
//                 own: the starts of E extended back through the runs of C
//                 (leadingStarStarts).
enum class StartsStrategy {FixedLength, UniquePrefix, LengthClasses, FilteredRepetition, PrefixBeforeSuffix, Chain,
                           LeadingStar};

struct MatchStartsAlternative {
    RE * re = nullptr;
    StartsStrategy strategy = StartsStrategy::FixedLength;
    std::vector<RE *> lookbehinds;      // UniquePrefix, LeadingStar
    RE * prefix = nullptr;              // UniquePrefix
    RE * suffix = nullptr;              // UniquePrefix
    Name * prefixName = nullptr;        // UniquePrefix
    std::map<int, RE *> classes;        // LengthClasses: by length
    ChainForm chain;                    // Chain
    std::shared_ptr<SpanPlan> filtered; // FilteredRepetition, PrefixBeforeSuffix (its plan)
    // LeadingStar: the star C{starLB,} (its RE and class, compiled as the
    // mode needs it, see leadingStarClass) and the plan of the rest, E.
    RE * starRE = nullptr;
    CC * starCC = nullptr;
    int starLB = 0;
    std::shared_ptr<MatchStartsAlternative> rest;
    int length = 0;                     // FixedLength (in characters in the UTF-8 indexed mode)
    // UniquePrefix in the UTF-8 indexed mode: the prefix is of variable length
    // in code units, and of prefixCharacters characters.
    bool prefixByCharacters = false;
    int prefixCharacters = 0;
    // The ends of the matches: of the RE (FixedLength), of the prefix name
    // with the suffix (UniquePrefix), of each class (LengthClasses).
    EndsPlan ends;
    std::map<int, EndsPlan> classEnds;
    // The strategies tried before the one chosen (or all, if none applies).
    std::vector<std::string> rejected;
};

// An alternative with no strategy for the starts of its matches, and why.
struct UnsupportedStarts {
    RE * re;
    std::vector<std::string> rejected;
};

// Does an RE as compiled for the UTF-8 indexed mode begin at the first code
// unit of a character (its first class is not one of continuation bytes)?
static bool beginsAtCharacter(RE * re) {
    CC * const first = firstCharClass(re);
    return first && !((first->getAlphabet() == &cc::UTF8) && first->intersects(UCD::UnicodeSet(0x80, 0xBF)));
}

static bool startsStrategy(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet,
                           bool reversal, MatchStartsAlternative & a);

// The class of the star of a leading star (StartsStrategy::LeadingStar), as
// compiled in the mode: with Unicode code units, any class (one position per
// character); in the UTF-8 indexed mode, any class, as a class of Unicode
// (whose fill marks the code units of its characters, see codeUnitClassFill);
// in byte mode, a class of ASCII characters (one code unit each), as a class
// of UTF-8 code units.  Else nullptr, and why.
static CC * leadingStarClass(RE * body, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet,
                             std::string & why) {
    CC * const cc = resolveCharClass(body);
    if ((cc == nullptr) || cc->empty()) {
        why = "the repetition is not of a class";
        return nullptr;
    }
    if (codeUnitAlphabet == &cc::Unicode) return cc;
    const bool ascii = cc->subset(UCD::UnicodeSet(0, 0x7F));
    const bool indexed = cc::isIndexed(lengthAlphabet, codeUnitAlphabet);
    if (indexed && cc::isCharacterAlphabet(cc->getAlphabet())) return cc;
    if (cc->getAlphabet() == &cc::Unicode) {
        if (ascii) return makeCC(UCD::UnicodeSet(*cc), &cc::UTF8);
    } else if ((cc->getAlphabet() == &cc::UTF8) && ascii) {
        return indexed ? makeCC(UCD::UnicodeSet(*cc), &cc::Unicode) : cc;
    }
    why = indexed ? "the repetition is not of a class of characters"
                  : "the repetition is not of a class of one code unit (in byte mode)";
    return nullptr;
}

// A leading star (StartsStrategy::LeadingStar): after any lookbehinds,
// C{lb,} E (lb at most 4) with E not nullable and with a strategy of its own
// for its starts.
static bool leadingStarStrategy(const std::vector<RE *> & elems, std::vector<RE *>::const_iterator lookbehindEnd,
                                const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet,
                                bool reversal, MatchStartsAlternative & a, std::string & why) {
    const bool indexed = cc::isIndexed(lengthAlphabet, codeUnitAlphabet);
    if (lookbehindEnd == elems.end()) {
        why = "none";
        return false;
    }
    const Rep * const rep = dyn_cast<Rep>(*lookbehindEnd);
    if ((rep == nullptr) || (rep->getUB() != Rep::UNBOUNDED_REP)) {
        why = "the RE does not begin with an unbounded repetition";
        return false;
    }
    if (rep->getLB() > 4) {
        why = "a lower bound of more than 4";
        return false;
    }
    if (indexed && (lookbehindEnd != elems.begin())) {
        why = "after lookbehinds (not in the UTF-8 indexed mode)";
        return false;
    }
    RE * const rest = makeSeq(lookbehindEnd + 1, elems.end());
    if (isEmptySeq(rest) || isNullable(rest)) {
        why = "the rest after it is nullable";
        return false;
    }
    CC * const cc = leadingStarClass(rep->getRE(), lengthAlphabet, codeUnitAlphabet, why);
    if (cc == nullptr) return false;
    auto restPlan = std::make_shared<MatchStartsAlternative>();
    if (!startsStrategy(rest, lengthAlphabet, codeUnitAlphabet, reversal, *restPlan)) {
        why = "no strategy for the starts of the rest, " + Printer_RE::PrintRE(rest);
        return false;
    }
    a.strategy = StartsStrategy::LeadingStar;
    a.lookbehinds.assign(elems.cbegin(), lookbehindEnd);
    a.starRE = rep->getRE();
    a.starCC = cc;
    a.starLB = rep->getLB();
    a.rest = restPlan;
    return true;
}

static bool startsStrategy(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet,
                           bool reversal, MatchStartsAlternative & a) {
    a.re = re;
    const bool indexed = cc::isIndexed(lengthAlphabet, codeUnitAlphabet);
    const cc::Alphabet * const indexingAlphabet = indexingAlphabetOf(lengthAlphabet, codeUnitAlphabet);
    const auto range = indexed ? getCharacterLengthRange(re) : getLengthRange(re, lengthAlphabet);
    if ((range.first == range.second) && (range.first != INT_MAX) && (!indexed || (range.first > 0))) {
        a.strategy = StartsStrategy::FixedLength;
        a.length = range.first;
        a.ends = planEnds(re, codeUnitAlphabet, indexingAlphabet);
        return true;
    }
    a.rejected.push_back("fixed length: of lengths " + std::to_string(range.first) + " to " +
                         ((range.second == INT_MAX) ? std::string("unbounded") : std::to_string(range.second)));
    std::vector<RE *> elems;
    if (Seq * seq = dyn_cast<Seq>(re)) {
        elems.assign(seq->begin(), seq->end());
    } else {
        elems.push_back(re);
    }
    const auto lookbehindEnd = std::find_if_not(elems.begin(), elems.end(), isLookbehind);
    RE * prefix, * suffix;
    std::tie(prefix, suffix) = ParseUniquePrefix(makeSeq(lookbehindEnd, elems.end()));
    if (indexed && !isEmptySeq(prefix)) prefixToCharacter(prefix, suffix);
    if (isEmptySeq(prefix) || isEmptySeq(suffix)) {
        a.rejected.push_back("a unique prefix: none, followed by a nonempty suffix");
    } else if (isNullable(suffix)) {
        a.rejected.push_back("a unique prefix: the suffix after it is nullable");
    } else {
        auto pfxRange = getLengthRange(prefix, lengthAlphabet);
        if (indexed && !isa<Start>(prefix)) {
            // (In code units, shifted back as in byte mode, or else in
            // characters, from a prefix that ends where a character does.)
            pfxRange = getLengthRange(prefix, codeUnitAlphabet);
            const auto chars = getCharacterLengthRange(prefix);
            if ((pfxRange.first != pfxRange.second) && (chars.first == chars.second) && (chars.first > 0) &&
                    ((codeUnitAlphabet == &cc::ClusterUnits) || beginsAtCharacter(suffix))) {
                a.prefixByCharacters = true;
                a.prefixCharacters = chars.first;
                pfxRange = chars;
            }
        }
        // (^, Start, is a unique prefix of length 0, marked at the first
        // code unit of the line: see alternativeStarts.)
        if (indexed && (lookbehindEnd != elems.begin())) {
            a.rejected.push_back("a unique prefix: after lookbehinds (not in the UTF-8 indexed mode)");
        } else if ((pfxRange.first == pfxRange.second) && ((pfxRange.first > 0) || isa<Start>(prefix))) {
            a.strategy = StartsStrategy::UniquePrefix;
            a.lookbehinds.assign(elems.begin(), lookbehindEnd);
            a.prefix = prefix;
            a.suffix = suffix;
            a.prefixName = makeUniquePrefixName(prefix);
            a.ends = planEnds(makeSeq({a.prefixName, suffix}), codeUnitAlphabet, indexingAlphabet);
            return true;
        } else {
            a.prefixByCharacters = false;
            a.rejected.push_back("a unique prefix: " + Printer_RE::PrintRE(prefix) + " is not of a fixed nonzero length, or ^");
        }
    }
    {
        RE * const expanded = expandBoundedReps(re, lengthAlphabet);
        const bool classes = indexed ? characterLengthClasses(expanded, LengthClassLimit, a.classes)
                                     : lengthClasses(expanded, lengthAlphabet, LengthClassLimit, a.classes);
        if (classes && !(indexed && a.classes.count(0))) {
            a.strategy = StartsStrategy::LengthClasses;
            for (const auto & c : a.classes) a.classEnds.emplace(c.first, planEnds(c.second, codeUnitAlphabet, indexingAlphabet));
            return true;
        }
        a.classes.clear();
        a.rejected.push_back(classes ? "length classes: a class of empty matches (in characters, in the UTF-8 indexed mode)"
                                     : "length classes: unbounded, or more than " + std::to_string(LengthClassLimit) + " lengths");
    }
    // (The filtered repetition of an unbounded R{m,} is tried after a lookahead
    // chain.)
    auto filtered = std::make_shared<SpanPlan>();
    filtered->re = re;
    std::string why = "it counts one position per code unit (not in the UTF-8 indexed mode)";
    const bool isFiltered = !indexed && planFilteredRepetitionSpans(re, codeUnitAlphabet, indexingAlphabet, *filtered, why);
    const bool unbounded = isFiltered && (filtered->ends.rep->getUB() == Rep::UNBOUNDED_REP);
    if (isFiltered && !unbounded) {
        a.strategy = StartsStrategy::FilteredRepetition;
        a.filtered = filtered;
        return true;
    }
    if (!isFiltered) a.rejected.push_back("a filtered repetition: " + why);
    // (Before a lookahead chain, which needs Unicode code units, and a
    // unbounded filtered repetition.)
    auto pys = std::make_shared<SpanPlan>();
    if (planPrefixBeforeSuffixSpans(re, codeUnitAlphabet, indexed, *pys, why, true)) {
        a.strategy = StartsStrategy::PrefixBeforeSuffix;
        a.filtered = pys;
        if (unbounded) a.rejected.push_back("a filtered repetition: tried after a prefix unique before the suffix (unbounded)");
        return true;
    }
    a.rejected.push_back("a prefix unique before the suffix: " + why);
    if (codeUnitAlphabet != &cc::Unicode) {
        a.rejected.push_back("a lookahead chain: requires Unicode code units (full Unicode indexing)");
    } else if (parseChainForm(re, lengthAlphabet, a.chain)) {
        a.strategy = StartsStrategy::Chain;
        if (unbounded) a.rejected.push_back("a filtered repetition: tried after a lookahead chain (unbounded)");
        return true;
    } else {
        a.rejected.push_back("a lookahead chain: not a chain with final stars");
    }
    {
        std::string whyStar;
        if (leadingStarStrategy(elems, lookbehindEnd, lengthAlphabet, codeUnitAlphabet, reversal, a, whyStar)) {
            if (unbounded) a.rejected.push_back("a filtered repetition: tried after a leading star (unbounded)");
            return true;
        }
        a.rejected.push_back("a leading star: " + whyStar);
    }
    if (unbounded) {
        a.strategy = StartsStrategy::FilteredRepetition;
        a.filtered = filtered;
        return true;
    }
    return false;
}

static bool byteUniquePrefixStarts(RE * re) {
    MatchStartsAlternative a;
    return startsStrategy(re, &cc::UTF8, &cc::UTF8, false, a) && (a.strategy == StartsStrategy::UniquePrefix);
}

static bool bytePrefixBeforeSuffixStarts(RE * re) {
    MatchStartsAlternative a;
    return startsStrategy(re, &cc::UTF8, &cc::UTF8, false, a) && (a.strategy == StartsStrategy::PrefixBeforeSuffix);
}

static bool byteLeadingStarStarts(RE * re, bool reversal) {
    MatchStartsAlternative a;
    return startsStrategy(re, &cc::UTF8, &cc::UTF8, reversal, a) && (a.strategy == StartsStrategy::LeadingStar);
}

static bool byteFilteredRepetitionStarts(RE * re, bool reversal) {
    MatchStartsAlternative a;
    return startsStrategy(re, &cc::UTF8, &cc::UTF8, reversal, a) && (a.strategy == StartsStrategy::FilteredRepetition);
}

// The strategies of the alternatives of an RE as compiled, and the
// alternatives that have none.  An alternative with none is split by promoting
// its variable-length alternations (as for spans, see spanFactoringOf), if each
// of the alternatives so formed has one.
static void planMatchStarts(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet,
                            bool reversal, std::vector<MatchStartsAlternative> & plan, std::vector<UnsupportedStarts> & unsupported) {
    std::vector<RE *> alts;
    if (Alt * const alt = dyn_cast<Alt>(re)) {
        alts.assign(alt->begin(), alt->end());
    } else {
        alts.push_back(re);
    }
    if (alts.empty()) {
        // Matching nothing: no starts, as for a fixed-length RE (of one
        // position, so that its marks, of which there are none, are not moved).
        const cc::Alphabet * const indexingAlphabet = indexingAlphabetOf(lengthAlphabet, codeUnitAlphabet);
        MatchStartsAlternative a;
        a.re = re;
        a.length = 1;
        a.ends = planEnds(re, codeUnitAlphabet, indexingAlphabet);
        plan.push_back(a);
        return;
    }
    const size_t limit = 32;
    for (RE * r : alts) {
        MatchStartsAlternative a;
        if (startsStrategy(r, lengthAlphabet, codeUnitAlphabet, reversal, a)) {
            plan.push_back(std::move(a));
            continue;
        }
        RE * promoted = r;
        for (unsigned pass = 0; pass < 4; ++pass) {
            RE * const next = variableAltPromotion(promoted, lengthAlphabet);
            if ((next == promoted) || (isa<Alt>(next) && (cast<Alt>(next)->size() > limit))) break;
            promoted = next;
        }
        std::vector<MatchStartsAlternative> split;
        bool supported = isa<Alt>(promoted);
        if (!supported) {
            a.rejected.push_back("the alternatives of its variable-length alternations: it has none to promote");
        } else {
            for (RE * p : *cast<Alt>(promoted)) {
                MatchStartsAlternative pa;
                if (!startsStrategy(p, lengthAlphabet, codeUnitAlphabet, reversal, pa)) {
                    supported = false;
                    a.rejected.push_back("the alternatives of its variable-length alternations: none for " +
                                         Printer_RE::PrintRE(p));
                    break;
                }
                split.push_back(std::move(pa));
            }
        }
        if (supported) {
            for (auto & pa : split) plan.push_back(std::move(pa));
        } else {
            unsupported.push_back(UnsupportedStarts{r, a.rejected});
        }
    }
}

static const char * startsStrategyName(StartsStrategy s) {
    switch (s) {
        case StartsStrategy::FixedLength: return "fixed length";
        case StartsStrategy::UniquePrefix: return "a unique prefix";
        case StartsStrategy::LengthClasses: return "length classes";
        case StartsStrategy::Chain: return "a lookahead chain";
        case StartsStrategy::FilteredRepetition: return "a filtered repetition";
        case StartsStrategy::PrefixBeforeSuffix: return "a prefix unique before the suffix";
        case StartsStrategy::LeadingStar: return "a leading star";
    }
    return "";
}

// The decisions for the starts of the matches of each alternative.
static std::vector<RE_Decision> startsDecisions(const std::vector<MatchStartsAlternative> & plan,
                                                const std::vector<UnsupportedStarts> & unsupported,
                                                const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet) {
    std::vector<RE_Decision> decisions;
    std::function<RE_Decision(const MatchStartsAlternative &)> decide = [&](const MatchStartsAlternative & a) {
        RE_Decision d;
        d.subject = "starts";
        d.construct = a.re;
        d.strategy = startsStrategyName(a.strategy);
        d.rejected = a.rejected;
        if (a.strategy == StartsStrategy::UniquePrefix) {
            d.note = "prefix " + Printer_RE::PrintRE(a.prefix);
        }
        if ((a.strategy == StartsStrategy::FixedLength) || (a.strategy == StartsStrategy::UniquePrefix)) {
            d.parts.push_back(endsDecision(a.ends, codeUnitAlphabet, indexingAlphabet));
        } else if (a.strategy == StartsStrategy::LengthClasses) {
            for (const auto & c : a.classEnds) {
                d.parts.push_back(endsDecision(c.second, codeUnitAlphabet, indexingAlphabet,
                                               "ends of the length " + std::to_string(c.first)));
            }
        } else if (a.strategy == StartsStrategy::FilteredRepetition) {
            filteredRepetitionParts(*a.filtered, codeUnitAlphabet, indexingAlphabet, d.parts);
        } else if (a.strategy == StartsStrategy::PrefixBeforeSuffix) {
            prefixBeforeSuffixParts(*a.filtered, codeUnitAlphabet, indexingAlphabet, d);
        } else if (a.strategy == StartsStrategy::LeadingStar) {
            d.note = "star of " + Printer_RE::PrintRE(a.starCC) + ((a.starLB > 0) ? ", at least " + std::to_string(a.starLB) : "");
            d.parts.push_back(decide(*a.rest));
        }
        return d;
    };
    for (const MatchStartsAlternative & a : plan) decisions.push_back(decide(a));
    for (const UnsupportedStarts & u : unsupported) {
        RE_Decision d;
        d.subject = "starts";
        d.construct = u.re;
        d.rejected = u.rejected;
        decisions.push_back(std::move(d));
    }
    return decisions;
}

void RE_PipelineBuilder::matchStartsPipeline(RE * re, StreamSet * starts) {
    RE_ModeOptions opts = mModeOptions;
    opts.goal = RE_Goal::MatchStarts;
    if (mHaveSourceContext) {
        matchStartsPipeline(::prepareRE(re, opts), starts);
        return;
    }
    // A hand-built RE_CompilerContext: the RE is compiled as given.
    matchStartsPipeline(PreparedRE{re, RE_Mode{nullptr, nullptr}, opts}, starts);
}

static std::vector<PreconditionFailure> modeFailures(const PreparedRE & prepared, const cc::Alphabet * sourceEncoding,
                                                     bool & byReversal);

namespace {
RE * nameForwardLookbehinds(RE * re, std::vector<std::pair<Name *, Assertion *>> & lookbehinds, bool all = false);
std::vector<PreconditionFailure> forwardFailures(RE * re, const cc::Alphabet * lengthAlphabet,
                                                 const cc::Alphabet * codeUnitAlphabet);
}

void RE_PipelineBuilder::matchStartsPipeline(const PreparedRE & prepared, StreamSet * starts) {
    if (prepared.options.goal != RE_Goal::MatchStarts) {
        llvm::report_fatal_error("matchStartsPipeline: the RE must be prepared with the MatchStarts goal");
    }
    usePrepared(prepared);
    RE * re = prepared.re;
    // The starts found by reversal, when no forward strategy applies (decided
    // before the mode passes, which make the kernels of the forward strategies).
    bool byReversal = false;
    if (mHaveSourceContext) modeFailures(prepared, mSourceContext.encoding, byReversal);
    if (byReversal) {
        // The text is extended as the reversed RE needs it (a negative
        // lookbehind of the RE is a negative lookahead of the reversed RE).
        std::vector<std::pair<Name *, Assertion *>> lookbehinds;
        if (hasEndAnchorAnywhere(reverse(nameForwardLookbehinds(re, lookbehinds)))) mExtendText = true;
        ensurePrepared(re);
        RE_Decision d;
        d.subject = "starts";
        d.construct = re;
        d.strategy = "by reversal";
        d.note = "no forward strategy applies; the ends of the reversed RE are planned in turn";
        showPlan(RE_Goal::MatchStarts, {d});
        reversedStarts(re, starts);
        return;
    }
    ensurePrepared(re);
    mRE = applyModePasses(re, RE_Goal::MatchStarts);
    std::vector<MatchStartsAlternative> plan;
    std::vector<UnsupportedStarts> unsupported;
    planMatchStarts(mRE, mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet, mModeOptions.reversal, plan, unsupported);
    showPlan(RE_Goal::MatchStarts, startsDecisions(plan, unsupported, mCtxt.mCodeUnitAlphabet,
                                                   indexingAlphabetOf(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet)));
    // (The preconditions have been checked by applyModePasses.)
    assert(unsupported.empty());
    // (The externals are compiled for the kernels of each alternative, as they
    // are made: a lookahead chain may not use them all; see alternativeStarts.)
    compileStarts(plan, starts);
}

// The boundary properties of an RE (\b{g}, \b{w}, \b{script}), by name.
class BoundaryPropertyGatherer final : public RE_Inspector {
public:
    BoundaryPropertyGatherer() : RE_Inspector(NameProcessingMode::ProcessDefinition, InspectionMode::TraverseNonUnique) {}
    std::map<std::string, PropertyExpression *> properties;
protected:
    void inspectPropertyExpression(PropertyExpression * pe) override {
        if (pe->getKind() == PropertyExpression::Kind::Boundary) properties.emplace(pe->getFullName(), pe);
    }
};

static std::map<std::string, PropertyExpression *> boundaryProperties(RE * re) {
    BoundaryPropertyGatherer g;
    g.inspectRE(re);
    return g.properties;
}

StreamSet * RE_PipelineBuilder::reversalBarriers(RE * re) {
    // An RE with boundary properties is reversed in the match regions alone
    // (lines): the boundaries it is given are those of the text, reversed
    // (see reversedStarts), and at the edges of a region, which are line
    // breaks, every boundary holds.
    if (mCtxt.mMatchFollows && !boundaryProperties(re).empty()) return mCtxt.mMatchFollows;
    // The characters that no match of the RE (or assertion within it) can reach.
    UCD::UnicodeSet matchable;
    const cc::Alphabet * const alphabet = mCtxt.mMultiplexed ? mCtxt.mMultiplexed->getSourceAlphabet() : &cc::Unicode;
    re::CC * barrierChars = re::makeCC(alphabet);
    if (matchableCodepoints(re, matchable)) {
        barrierChars = re::makeCC(UCD::UnicodeSet(0, UCD::UNICODE_MAX) - matchable, alphabet);
    }
    StreamSet * barriers = mPB.CreateStreamSet(1);
    compileClasses(std::vector<re::CC *>{barrierChars}, barriers, mCtxt.mCodeUnitStream);
    if (mCtxt.mMatchFollows) {
        StreamSet * const all = mPB.CreateStreamSet(1);
        OrCombine(mPB, barriers, mCtxt.mMatchFollows, all);
        barriers = all;
    }
    return barriers;
}

namespace {
// The positions of a text, without the position it is extended by (see
// ExtendByOne): a mask of one more position than the source, all but the
// last set.
class TextPositionsMask final : public pablo::PabloKernel {
public:
    TextPositionsMask(LLVMTypeSystemInterface & ts, StreamSet * Source, StreamSet * Mask)
    : PabloKernel(ts, "TextPositionsMask", {Binding{"Source", Source}}, {Binding{"Mask", Mask, FixedRate(), Add1()}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        writeOutputStreamSet("Mask", std::vector<PabloAST *>{pb.createNot(pb.createAtEOF(pb.createOnes()))});
    }
};

// The names of the anchors of a reversed RE (see ReversedAnchorNamer).
const std::string ReversedStartName = "^rev";
const std::string ReversedEndName = "$rev";

// The anchors of a reversed RE, matched in the regions reversed with
// barriers other than the region follows (see RE_PipelineBuilder::
// reversedStarts), named as zero-width externals: where its Start and End
// hold is not at the region starts and follows of the text.
struct ReversedAnchorNamer final : public RE_Transformer {
    ReversedAnchorNamer() : RE_Transformer("ReversedAnchorNamer") {}
    RE * transformStart(Start * s) override {
        mStart = true;
        return makeName(ReversedStartName, s);
    }
    RE * transformEnd(End * e) override {
        mEnd = true;
        return makeName(ReversedEndName, e);
    }
    bool mStart = false;
    bool mEnd = false;
};

// The positions to reverse for the anchors of a reversed RE, given the
// region starts and follows of the text and the barriers of the reversal:
// the last character of each region (before its follow), and the first
// character of each region, where these are not barriers.
class ForwardAnchorMarks final : public pablo::PabloKernel {
public:
    ForwardAnchorMarks(LLVMTypeSystemInterface & ts, StreamSet * Starts, StreamSet * Follows, StreamSet * Barriers,
                       StreamSet * Marks)
    : PabloKernel(ts, "ForwardAnchorMarks",
                  {Binding{"Starts", Starts}, Binding{"Follows", Follows, FixedRate(1), LookAhead(1)},
                   Binding{"Barriers", Barriers}},
                  {Binding{"Marks", Marks}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const notBarrier = pb.createNot(getInputStreamSet("Barriers")[0]);
        PabloAST * const last = pb.createAnd(pb.createLookahead(getInputStreamSet("Follows")[0], 1), notBarrier);
        PabloAST * const first = pb.createAnd(getInputStreamSet("Starts")[0], notBarrier);
        writeOutputStreamSet("Marks", std::vector<PabloAST *>{last, first});
    }
};

// The boundaries of a text (each marked at the position after it) for a reversal of its
// regions in place: each at the position before it, and the one before a region, which
// its reversal reaches last, at the follow of that region.  (The position before a region is
// the follow of another, or there is none.)
class ReversibleBoundaries final : public pablo::PabloKernel {
public:
    ReversibleBoundaries(LLVMTypeSystemInterface & ts, StreamSet * Boundaries, StreamSet * Starts, StreamSet * Follows,
                         StreamSet * Marks)
    : PabloKernel(ts, "ReversibleBoundaries",
                  {Binding{"Boundaries", Boundaries, FixedRate(1), LookAhead(1)},
                   Binding{"Starts", Starts}, Binding{"Follows", Follows}},
                  {Binding{"Marks", Marks}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const boundaries = getInputStreamSet("Boundaries")[0];
        PabloAST * const follows = getInputStreamSet("Follows")[0];
        PabloAST * const inRegion = pb.createNot(follows);
        PabloAST * const before = pb.createAnd(pb.createLookahead(boundaries, 1), inRegion);
        PabloAST * const atStart = pb.createAnd(getInputStreamSet("Starts")[0], boundaries);
        PabloAST * const atFollow = pb.createAnd(pb.createMatchStar(atStart, inRegion), follows);
        writeOutputStreamSet("Marks", std::vector<PabloAST *>{pb.createOr(before, atFollow)});
    }
};

// Where the anchors of a reversed RE hold in the reversed regions, given the
// marks of ForwardAnchorMarks reversed (Reversed), and the region starts,
// follows and barriers.  The End of a region of the text, at its follow f,
// is the start of the region reversed that ends at f, which is that of the
// reversal of its last character (or f, if the region reversed is empty: f
// at a barrier, or at the start of the text).  The Start of a region of the
// text, at its start s, is the follow of the region reversed that begins at
// s: one after the reversal of its first character (or s, if s is a barrier).
class ReversedAnchors final : public pablo::PabloKernel {
public:
    ReversedAnchors(LLVMTypeSystemInterface & ts, StreamSet * Reversed, StreamSet * Starts, StreamSet * Follows,
                    StreamSet * Barriers, StreamSet * ReversedStart, StreamSet * ReversedEnd)
    : PabloKernel(ts, "ReversedAnchors",
                  {Binding{"Reversed", Reversed}, Binding{"Starts", Starts}, Binding{"Follows", Follows},
                   Binding{"Barriers", Barriers}},
                  {Binding{"ReversedStart", ReversedStart}, Binding{"ReversedEnd", ReversedEnd}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> reversed = getInputStreamSet("Reversed");
        PabloAST * const barriers = getInputStreamSet("Barriers")[0];
        PabloAST * const afterBarrier = pb.createNot(pb.createAdvance(pb.createNot(barriers), 1));
        PabloAST * const emptyAtFollow = pb.createAnd(getInputStreamSet("Follows")[0], afterBarrier);
        PabloAST * const atStartBarrier = pb.createAnd(getInputStreamSet("Starts")[0], barriers);
        writeOutputStreamSet("ReversedStart", std::vector<PabloAST *>{pb.createOr(reversed[0], emptyAtFollow)});
        writeOutputStreamSet("ReversedEnd", std::vector<PabloAST *>{pb.createOr(pb.createAdvance(reversed[1], 1),
                                                                                 atStartBarrier)});
    }
};
}

namespace {
// The positions at which a lookahead may be tested and hold: after the matches
// of the RE before it (Reached, marked offset positions after the last
// character of a match), and where a simple approximation of it holds
// (Simple); not at barriers, which its matches cannot begin at.
class LookaheadTests final : public pablo::PabloKernel {
public:
    LookaheadTests(LLVMTypeSystemInterface & ts, StreamSet * Reached, unsigned offset, StreamSet * Simple,
                   StreamSet * Barriers, StreamSet * Tests)
    : PabloKernel(ts, "LookaheadTests" + (Reached ? "_r" + std::to_string(offset) : std::string()) + (Simple ? "_s" : ""),
                  inputs(Reached, Simple, Barriers), {Binding{"Tests", Tests}})
    , mReached(Reached != nullptr), mSimple(Simple != nullptr), mOffset(offset) {}
protected:
    static Bindings inputs(StreamSet * Reached, StreamSet * Simple, StreamSet * Barriers) {
        Bindings b{Binding{"Barriers", Barriers}};
        if (Reached) b.push_back(Binding{"Reached", Reached});
        if (Simple) b.push_back(Binding{"Simple", Simple});
        return b;
    }
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * tests = pb.createNot(getInputStreamSet("Barriers")[0]);
        if (mReached) {
            PabloAST * reached = getInputStreamSet("Reached")[0];
            if (mOffset == 0) reached = pb.createAdvance(reached, 1);
            tests = pb.createAnd(tests, reached);
        }
        if (mSimple) tests = pb.createAnd(tests, getInputStreamSet("Simple")[0]);
        writeOutputStreamSet("Tests", std::vector<PabloAST *>{tests});
    }
private:
    const bool mReached;
    const bool mSimple;
    const unsigned mOffset;
};

// The windows from the tests of a lookahead (from the position before them,
// if it is not a barrier, with before), each up to and including the next
// barrier.
class ReversalWindows final : public pablo::PabloKernel {
public:
    ReversalWindows(LLVMTypeSystemInterface & ts, StreamSet * Tests, StreamSet * Barriers, bool before, StreamSet * Mask)
    : PabloKernel(ts, std::string("ReversalWindows") + (before ? "_before" : ""),
                  {before ? Binding{"Tests", Tests, FixedRate(1), LookAhead(1)} : Binding{"Tests", Tests},
                   Binding{"Barriers", Barriers}},
                  {Binding{"Mask", Mask}})
    , mBefore(before) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * first = getInputStreamSet("Tests")[0];
        PabloAST * const notBarrier = pb.createNot(getInputStreamSet("Barriers")[0]);
        if (mBefore) first = pb.createOr(first, pb.createAnd(pb.createLookahead(first, 1), notBarrier));
        writeOutputStreamSet("Mask", std::vector<PabloAST *>{pb.createInFile(pb.createMatchStar(first, notBarrier))});
    }
private:
    const bool mBefore;
};

// The lookaheads of an RE as compiled that are matched by reversal (see
// ReversedLookaheadNamer), other than those within others.
struct ReversedLookaheadGatherer final : public RE_Inspector {
    ReversedLookaheadGatherer(const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet)
    : RE_Inspector(NameProcessingMode::ProcessDefinition, InspectionMode::TraverseNonUnique),
      mLengthAlphabet(lengthAlphabet), mCodeUnitAlphabet(codeUnitAlphabet) {}
    void inspectName(Name * n) override {
        const std::string name = n->getFullName();
        if (name.compare(0, ReversedLookaheadPrefix.size(), ReversedLookaheadPrefix) != 0) {
            RE_Inspector::inspectName(n);
            return;
        }
        const LookaheadPlan plan = planLookahead(n, mLengthAlphabet, mCodeUnitAlphabet);
        if (plan.strategy == LookaheadStrategy::Reversal) mLookaheads.emplace(name, plan.asserted);
    }
    const cc::Alphabet * const mLengthAlphabet;
    const cc::Alphabet * const mCodeUnitAlphabet;
    std::map<std::string, RE *> mLookaheads;
};

// An RE with its hard lookaheads (names, see ReversedLookaheadNamer) omitted:
// its matches are also those with any value of them.
struct HardLookaheadEraser final : public RE_Transformer {
    HardLookaheadEraser() : RE_Transformer("HardLookaheadEraser") {}
    RE * transformName(Name * n) override {
        if (n->getFullName().compare(0, ReversedLookaheadPrefix.size(), ReversedLookaheadPrefix) == 0) return makeSeq();
        return n;
    }
    // (Within an assertion, which may be negative, they are kept.)
    RE * transformAssertion(Assertion * a) override {return a;}
};

// The follows of the match regions without a match, given those with one.
class UnmatchedFollows final : public pablo::PabloKernel {
public:
    UnmatchedFollows(LLVMTypeSystemInterface & ts, StreamSet * Follows, StreamSet * Matched, StreamSet * Unmatched)
    : PabloKernel(ts, "UnmatchedFollows", {Binding{"Follows", Follows}, Binding{"Matched", Matched}},
                  {Binding{"Unmatched", Unmatched}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        writeOutputStreamSet("Unmatched", std::vector<PabloAST *>{
            pb.createAnd(getInputStreamSet("Follows")[0], pb.createNot(getInputStreamSet("Matched")[0]))});
    }
};

// The match regions (with their follows) other than those of the starts given.
class OtherRegions final : public pablo::PabloKernel {
public:
    OtherRegions(LLVMTypeSystemInterface & ts, StreamSet * Starts, StreamSet * Follows, StreamSet * Mask)
    : PabloKernel(ts, "OtherRegions", {Binding{"Starts", Starts}, Binding{"Follows", Follows}},
                  {Binding{"Mask", Mask}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const within = pb.createMatchStar(getInputStreamSet("Starts")[0],
                                                     pb.createNot(getInputStreamSet("Follows")[0]));
        writeOutputStreamSet("Mask", std::vector<PabloAST *>{pb.createInFile(pb.createNot(within))});
    }
};

// The positions after the matches that end at the characters marked.
class PositionsAfter final : public pablo::PabloKernel {
public:
    PositionsAfter(LLVMTypeSystemInterface & ts, StreamSet * Ends, StreamSet * After)
    : PabloKernel(ts, "PositionsAfter", {Binding{"Ends", Ends}}, {Binding{"After", After}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        writeOutputStreamSet("After", std::vector<PabloAST *>{pb.createAdvance(getInputStreamSet("Ends")[0], 1)});
    }
};

// The tests of a lookahead that hold, given the starts of the matches of its
// asserted RE (all in the reversed text).
class TestsThatHold final : public pablo::PabloKernel {
public:
    TestsThatHold(LLVMTypeSystemInterface & ts, StreamSet * Tests, StreamSet * Starts, bool negated, StreamSet * Holding)
    : PabloKernel(ts, std::string("TestsThatHold") + (negated ? "_n" : ""),
                  {Binding{"Tests", Tests}, Binding{"Starts", Starts}}, {Binding{"Holding", Holding}})
    , mNegated(negated) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * holds = getInputStreamSet("Starts")[0];
        if (mNegated) holds = pb.createNot(holds);
        writeOutputStreamSet("Holding", std::vector<PabloAST *>{pb.createAnd(getInputStreamSet("Tests")[0], holds)});
    }
private:
    const bool mNegated;
};

// For a negative lookahead tested after the matches of an RE (Reached, marked
// offset positions after their last characters): the marks for the tests at
// positions that are not reversed (Where: the windows reversed), or at the end of
// a match region (Where: the follows), where its asserted RE has no match.  The
// marks stay where they are: the position after the last character of an
// unterminated text is not in it.
class TestsNotReversed final : public pablo::PabloKernel {
public:
    TestsNotReversed(LLVMTypeSystemInterface & ts, StreamSet * Reached, unsigned offset, StreamSet * Where, bool windows,
                     StreamSet * Holding)
    : PabloKernel(ts, "TestsNotReversed" + std::to_string(offset) + (windows ? "_w" : "_f"),
                  {Binding{"Reached", Reached},
                   (offset == 0) ? Binding{"Where", Where, FixedRate(1), LookAhead(1)} : Binding{"Where", Where}},
                  {Binding{"Holding", Holding}})
    , mOffset(offset), mWindows(windows) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * where = getInputStreamSet("Where")[0];
        if (mOffset == 0) where = pb.createLookahead(where, 1);
        if (mWindows) where = pb.createNot(where);
        writeOutputStreamSet("Holding", std::vector<PabloAST *>{pb.createAnd(getInputStreamSet("Reached")[0], where)});
    }
private:
    const unsigned mOffset;
    const bool mWindows;
};

// Whether an RE has a lookbehind other than within the
// names of ForwardLookbehindNamer (and the boundary properties).
struct LookbehindFinder final : public RE_Inspector {
    LookbehindFinder() : RE_Inspector(NameProcessingMode::None) {}
    void inspectAssertion(Assertion * a) override {
        if (a->getKind() == Assertion::Kind::LookBehind) mFound = true;
        else RE_Inspector::inspectAssertion(a);
    }
    void inspectName(Name * n) override {
        if (n->getFullName().compare(0, ForwardLookbehindPrefix.size(), ForwardLookbehindPrefix) == 0) return;
        if (n->getDefinition() && !isa<PropertyExpression>(n->getDefinition())) inspect(n->getDefinition());
    }
    bool mFound = false;
};
}

// Where a lookahead is tested (see RE_PipelineBuilder::matchRegionsPipeline).
struct RE_PipelineBuilder::RegionTests {
    // The ends of the part of the RE before the lookahead, at the last characters
    // of its matches (offset 0) or one after them; or null if it may be tested
    // anywhere.
    StreamSet * reached = nullptr;
    unsigned offset = 0;
    // The lookahead holds where its asserted RE does not match.
    bool negated = false;
    // Every match of the asserted RE begins with a match of this one.
    RE * beginning = nullptr;
};

RE_ModeOptions RE_PipelineBuilder::partOptions() const {
    RE_ModeOptions opts;
    opts.goal = RE_Goal::MatchEnds;
    opts.forceUnicodeIndexing = true;
    opts.ofClusters = mCtxt.mMultiplexed && isa<cc::ClusterAlphabet>(mCtxt.mMultiplexed->getSourceAlphabet());
    return opts;
}

StreamSet * RE_PipelineBuilder::textEnds(const PreparedRE & prepared) {
    StreamSet * const ends = mPB.CreateStreamSet(1);
    RE_PipelineBuilder engine(mPB, RE_context{codeUnitEncoding(), mCtxt.mCodeUnitStream, mCtxt.mMatchStarts,
                                              mCtxt.mMatchFollows});
    engine.mCharacters = mCharacters;
    engine.matchSearchPipeline(prepared, ends);
    return ends;
}

StreamSet * RE_PipelineBuilder::reversalMask(Name * lookahead, StreamSet * barriers, bool before, bool & regions,
                                             const RegionTests * tested) {
    regions = false;
    if (ReversalFilter == ReversalFilterMode::None) return nullptr;
    RE_ModeOptions opts = partOptions();
    opts.reversal = false;
    auto forward = [](RE * re) { return forwardFailures(re, &cc::Unicode, &cc::Unicode).empty(); };
    if (ReversalFilter == ReversalFilterMode::Regions) {
        if (((mTestingRE == nullptr) && (tested == nullptr)) || (mNamedRE == nullptr) || (mCtxt.mMatchFollows == nullptr) ||
            hasReference(mNamedRE)) return nullptr;
        RE * const relaxed = relaxLookaheads(mNamedRE, forward);
        if ((relaxed == nullptr) || !forward(relaxed)) return nullptr;
        StreamSet * const ends = textEnds(prepareRE(relaxed, opts));
        StreamSet * const matched = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<MatchedLinesKernel>(ends, mCtxt.mMatchFollows, matched);
        StreamSet * const unmatched = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<UnmatchedFollows>(mCtxt.mMatchFollows, matched, unmatched);
        // From the follows of the regions to their starts.  (A last region
        // without a follow is not known to be unmatched.)
        StreamSet * const byRegion = mPB.CreateStreamSet(1);
        FilterByMask(mPB, mCtxt.mMatchFollows, unmatched, byRegion);
        StreamSet * const starts = mPB.CreateStreamSet(1);
        SpreadByMask(mPB, mCtxt.mMatchStarts, byRegion, starts, 0, true);
        StreamSet * const mask = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<OtherRegions>(starts, mCtxt.mMatchFollows, mask);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBitstream("unmatchedStarts", starts);
            mPB.captureBitstream("reversalMask", mask);
        }
        if (tested == nullptr) mFilteredLookaheads.push_back(lookahead->getFullName());
        regions = true;
        return mask;
    }
    // Where the matches of the RE reach the lookahead.
    StreamSet * reached = nullptr;
    unsigned offset = 1;
    RE * reach = mTestingRE ? lookaheadReach(mTestingRE, lookahead->getFullName()) : nullptr;
    if (reach && mStashing) {
        // (The forward pass of whole-text reversal does not have the values of
        // the other hard lookaheads.)
        HardLookaheadEraser eraser;
        reach = eraser.transformRE(reach);
        ReversedLookaheadGatherer g(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet);
        g.inspectRE(reach);
        if (!g.mLookaheads.empty()) reach = nullptr;
    }
    if (reach) {
        reached = mPB.CreateStreamSet(1);
        const EndsPlan plan = planEnds(reach, mCtxt.mCodeUnitAlphabet,
                                    indexingAlphabetOf(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet));
        offset = grepOffset(plan.compiled);
        compileMatchEnds(plan, reached);
        mFilteredLookaheads.push_back(lookahead->getFullName());
    }
    if (tested) {
        reached = tested->reached;
        offset = tested->offset;
    }
    // Where its body may begin: elsewhere, it has no match (for either sense).
    StreamSet * simple = nullptr;
    std::map<int, std::vector<RE *>> byLength;
    RE * const beginning = tested ? tested->beginning : cast<Assertion>(lookahead->getDefinition())->getAsserted();
    for (const FixedPrefix & p : fixedPrefixes(beginning)) {
        byLength[p.length].push_back(p.re);
    }
    std::vector<std::pair<int, PreparedRE>> prefixes;
    bool compiled = true;
    for (const auto & p : byLength) {
        RE * const re = (p.second.size() == 1) ? p.second.front() : makeAlt(p.second.begin(), p.second.end());
        if (!forward(re)) compiled = false;
        else prefixes.emplace_back(p.first, prepareRE(re, opts));
    }
    if (compiled && !prefixes.empty()) {
        std::vector<StreamSet *> starts;
        for (const auto & p : prefixes) {
            StreamSet * marks = textEnds(p.second);
            if (const unsigned back = p.second.grepOffset() + p.first - 1) {
                StreamSet * const shifted = mPB.CreateStreamSet(1);
                mPB.CreateKernelCall<ShiftBack>(marks, shifted, back);
                marks = shifted;
            }
            starts.push_back(marks);
        }
        simple = starts.front();
        if (starts.size() > 1) {
            simple = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<StreamsMerge>(starts, simple);
        }
    }
    if ((reached == nullptr) && (simple == nullptr)) return nullptr;
    StreamSet * const tests = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<LookaheadTests>(reached, offset, simple, barriers, tests);
    StreamSet * const mask = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<ReversalWindows>(tests, barriers, before, mask);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("reversalTests", tests);
        mPB.captureBitstream("reversalMask", mask);
    }
    return mask;
}

std::vector<StreamSet *> RE_PipelineBuilder::forwardLookbehindEnds(const std::vector<std::pair<Name *, Assertion *>> & lookbehinds) {
    RE_ModeOptions opts = partOptions();
    std::vector<StreamSet *> allEnds;
    for (const auto & lb : lookbehinds) {
        const PreparedRE prepared = prepareRE(lb.second->getAsserted(), opts);
        RE_PipelineBuilder forward(mPB, RE_context{codeUnitEncoding(), mCtxt.mCodeUnitStream, mCtxt.mMatchStarts,
                                                   mCtxt.mMatchFollows});
        forward.mCharacters = mCharacters;
        StreamSet * lbEnds = mPB.CreateStreamSet(1);
        forward.matchSearchPipeline(prepared, lbEnds);
        if (const unsigned offset = prepared.grepOffset()) {
            StreamSet * const shifted = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<ShiftBack>(lbEnds, shifted, offset);
            lbEnds = shifted;
        }
        allEnds.push_back(lbEnds);
    }
    return allEnds;
}

void RE_PipelineBuilder::reversedStarts(RE * re, StreamSet * starts, Name * lookahead, const RegionTests * tests) {
    if (mCtxt.mCodeUnitAlphabet != &cc::Unicode) {
        llvm::report_fatal_error("the starts of matches by reversal require full Unicode indexing");
    }
    StreamSet * barriers = reversalBarriers(re);
    RE_ModeOptions opts = partOptions();
    // Lookbehinds matched forward (see ForwardLookbehindNamer): the ends of
    // their asserted REs, at their last characters, reversed, mark the
    // characters where their lookaheads in the reversed RE hold.
    std::vector<std::pair<Name *, Assertion *>> lookbehinds;
    RE * named = nameForwardLookbehinds(re, lookbehinds);
    PreparedRE reversed = prepareRE(reverse(named), opts);
    // For a lookahead, the text may be filtered to the parts in which it is
    // tested (see reversalMask), each ended by a barrier, and the backward pass
    // then runs in the positions of the filtered text.  All the lookbehinds
    // are then matched forward, in the whole text; their marks (and those of
    // boundaries) before the first position tested are at the position before.
    StreamSet * mask = nullptr;
    bool wholeRegions = false;
    if (lookahead && (ReversalFilter != ReversalFilterMode::None) && !hasReference(re)) {
        std::vector<std::pair<Name *, Assertion *>> allLookbehinds;
        RE * const allNamed = nameForwardLookbehinds(re, allLookbehinds, true);
        const PreparedRE allReversed = prepareRE(reverse(allNamed), opts);
        LookbehindFinder finder;
        finder.inspectRE(allNamed);
        if (!finder.mFound && checkPreconditions(allReversed, &cc::Unicode).empty()) {
            const bool before = !allLookbehinds.empty() || !boundaryProperties(allReversed.re).empty();
            mask = reversalMask(lookahead, barriers, before, wholeRegions, tests);
            if (mask) {
                lookbehinds = std::move(allLookbehinds);
                named = allNamed;
                reversed = allReversed;
            }
        }
    }
    // Without match regions, the reversed text is extended by one position
    // (and made one region) if the reversed RE refers to its end: for a
    // negative lookahead (a negative lookbehind of the RE), which holds at
    // the end, and for the matches whose ends are then marked there (see
    // ensurePrepared).  The externals given to it are extended with it, and
    // the extension is removed from its results.
    const bool extended = (mCtxt.mMatchStarts == nullptr) && hasEndAnchorAnywhere(reversed.re);
    auto extendedExternal = [&](StreamSet * s) {
        if (!extended) return s;
        StreamSet * const x = mPB.CreateStreamSet(s->getNumElements(), 1);
        mPB.CreateKernelCall<ExtendByOne>(s, x);
        return x;
    };
    // The streams reversed, with the same barriers, by one RegionReversal:
    // the code units, the marks of the anchors (if the reversed RE has any)
    // and the ends of the lookbehinds matched forward.
    std::vector<StreamSet *> forwardStreams{mCtxt.mCodeUnitStream};
    // The anchors of the reversed RE: the Start and End of the regions of
    // the text reversed (the barriers that are not region follows divide
    // them), as zero-width externals.  (A text without regions is extended,
    // and given its own region, for the anchors, see matchStartsPipeline.)
    const bool anchored = hasAnchorAnywhere(reversed.re);
    if (anchored) {
        if ((mCtxt.mMatchStarts == nullptr) || (mCtxt.mMatchFollows == nullptr)) {
            llvm::report_fatal_error("the starts of matches by reversal: anchors require match regions");
        }
        StreamSet * const marks = mPB.CreateStreamSet(2);
        mPB.CreateKernelCall<ForwardAnchorMarks>(mCtxt.mMatchStarts, mCtxt.mMatchFollows, barriers, marks);
        forwardStreams.push_back(marks);
    }
    for (StreamSet * lbEnds : forwardLookbehindEnds(lookbehinds)) forwardStreams.push_back(lbEnds);
    // The boundary properties of the reversed RE (\b{g}, \b{w}): those of the
    // text, not of the reversed text (their rules are not symmetric: no break
    // before a mark, a break after it).  A boundary between positions q - 1
    // and q is marked at q; reversed, it is between the reversed positions of
    // q and q - 1, marked at that of q - 1: the stream is shifted back by one
    // position, and reversed with the text.  (At the far edge of a region, its barrier
    // has the bit of the one before the region: see ReversibleBoundaries.)
    std::vector<std::string> boundaryNames;
    for (const auto & b : boundaryProperties(reversed.re)) {
        StreamSet * const forward = boundaryMarks(b.second);
        StreamSet * const back = mPB.CreateStreamSet(1);
        if (mCtxt.mMatchStarts) {
            mPB.CreateKernelCall<ReversibleBoundaries>(forward, mCtxt.mMatchStarts, mCtxt.mMatchFollows, back);
        } else {
            mPB.CreateKernelCall<ShiftBack>(forward, back, 1);
        }
        forwardStreams.push_back(back);
        boundaryNames.push_back("\\b{" + b.first + "}");
    }
    // For the regions with a match, where the lookahead is tested: compared
    // with its starts in the reversed text (the last of the streams).
    const bool tested = tests && tests->reached;
    if (tested) {
        StreamSet * positions = tests->reached;
        if (tests->offset == 0) {
            positions = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<PositionsAfter>(tests->reached, positions);
        }
        forwardStreams.push_back(positions);
    }
    // The streams taken apart again, in the order given.
    auto parts = [&](StreamSet * all, const std::vector<StreamSet *> & streams) {
        if (streams.size() == 1) return std::vector<StreamSet *>{all};
        std::vector<StreamSet *> separate;
        uint32_t first = 0;
        for (StreamSet * f : streams) {
            std::vector<uint32_t> indices;
            for (uint32_t i = 0; i < f->getNumElements(); i++) indices.push_back(first + i);
            separate.push_back(streamutils::Select(mPB, all, indices));
            first += f->getNumElements();
        }
        return separate;
    };
    // The match regions, those of the anchors (of the text) and the barriers of
    // the text reversed.
    StreamSet * regionStarts = mCtxt.mMatchStarts;
    StreamSet * regionFollows = mCtxt.mMatchFollows;
    StreamSet * anchorStarts = regionStarts;
    StreamSet * anchorFollows = regionFollows;
    StreamSet * const textBarriers = barriers;
    StreamSet * all = (forwardStreams.size() == 1) ? forwardStreams[0] : streamutils::Select(mPB, forwardStreams);
    if (mask) {
        // (All by one FilterByMask.)
        std::vector<StreamSet *> unfiltered;
        std::vector<StreamSet *> filtered;
        auto filteredMarks = [&](StreamSet * s) {
            unfiltered.push_back(s);
            filtered.push_back(mPB.CreateStreamSet(s->getNumElements()));
            return filtered.back();
        };
        all = filteredMarks(all);
        barriers = filteredMarks(textBarriers);
        if (regionFollows) {
            if (wholeRegions || anchored) anchorFollows = filteredMarks(regionFollows);
            if (anchored) anchorStarts = filteredMarks(regionStarts);
        }
        FilterByMask(mPB, mask, unfiltered, filtered);
        if (regionFollows) {
            // The windows are the regions of the filtered text (the follow of
            // a region is not in it, unless a window ends there).
            regionFollows = wholeRegions ? anchorFollows : barriers;
            regionStarts = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<LineStartsKernel>(regionFollows, regionStarts);
        }
    }
    StreamSet * const reversedAll = mPB.CreateStreamSet(all->getNumElements());
    mPB.CreateKernelCall<RegionReversal>(barriers, all, reversedAll, ReverseRegionLimit, mOverflowHandler);
    const std::vector<StreamSet *> reversedStreams = parts(reversedAll, forwardStreams);
    StreamSet * const reversedText = reversedStreams[0];
    RE_PipelineBuilder backward(mPB, RE_context{codeUnitEncoding(), reversedText, regionStarts, regionFollows});
    backward.signalRegionOverflow(mOverflowHandler);
    unsigned next = 1;
    if (anchored) {
        StreamSet * const reversedMarks = reversedStreams[next++];
        StreamSet * const reversedStart = mPB.CreateStreamSet(1);
        StreamSet * const reversedEnd = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<ReversedAnchors>(reversedMarks, anchorStarts, anchorFollows, barriers,
                                              reversedStart, reversedEnd);
        ReversedAnchorNamer anchors;
        reversed.re = anchors.transformRE(reversed.re);
        if (anchors.mStart) {
            backward.addExternal(ReversedStartName, ExternalStream{ExternalStreamKind::ZeroWidth, 1, {0, 0}, reversedStart});
        }
        if (anchors.mEnd) {
            backward.addExternal(ReversedEndName, ExternalStream{ExternalStreamKind::ZeroWidth, 1, {0, 0}, reversedEnd});
        }
    }
    for (const auto & lb : lookbehinds) {
        RE * const asserted = lb.second->getAsserted();
        StreamSet * const marks = extendedExternal(reversedStreams[next++]);
        backward.addExternal(lb.first->getFullName(),
                             ExternalStream{ExternalStreamKind::StartIndexed, 1, getLengthRange(asserted, &cc::Unicode),
                                            marks, lb.second->getSense() == Assertion::Sense::Negative});
    }
    for (const auto & name : boundaryNames) {
        StreamSet * const marks = extendedExternal(reversedStreams[next++]);
        backward.addExternal(name, ExternalStream{ExternalStreamKind::ZeroWidth, 1, {0, 0}, marks});
    }
    StreamSet * ends = mPB.CreateStreamSet(1);
    backward.matchSearchPipeline(reversed, ends);
    assert(backward.mTextExtended == extended);
    if (const unsigned offset = reversed.grepOffset()) {
        StreamSet * const shifted = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<ShiftBack>(ends, shifted, offset);
        ends = shifted;
    }
    if (extended) {
        // (A match marked at the extension, past the last character, is at
        // that character once shifted back by the offset.)
        StreamSet * const textMask = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<TextPositionsMask>(reversedText, textMask);
        StreamSet * const inText = mPB.CreateStreamSet(1);
        FilterByMask(mPB, textMask, ends, inText);
        ends = inText;
    }
    if (tests) {
        // Each mark is in the region of the text of its test, which is all that
        // the client needs: no reversal back.
        if (tested) {
            StreamSet * const holding = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<TestsThatHold>(reversedStreams.back(), ends, tests->negated, holding);
            ends = holding;
        }
        if (mask) {
            StreamSet * const spread = mPB.CreateStreamSet(1);
            SpreadByMask(mPB, mask, ends, spread);
            ends = spread;
        }
        std::vector<StreamSet *> marks{ends};
        if (tests->negated) {
            const bool windows = (mask != nullptr) && !wholeRegions;
            StreamSet * const others = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<TestsNotReversed>(tests->reached, tests->offset, windows ? mask : mCtxt.mMatchFollows,
                                                   windows, others);
            marks.push_back(others);
        }
        mPB.CreateKernelCall<StreamsMerge>(marks, starts);
    } else if (mask) {
        StreamSet * const filteredStarts = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<RegionReversal>(barriers, ends, filteredStarts, ReverseRegionLimit, mOverflowHandler);
        SpreadByMask(mPB, mask, filteredStarts, starts);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBitstream("filteredBarriers", barriers);
            mPB.captureBitstream("filteredStarts", filteredStarts);
            mPB.captureBitstream("lookaheadStarts", starts);
        }
    } else {
        mPB.CreateKernelCall<RegionReversal>(barriers, ends, starts, ReverseRegionLimit, mOverflowHandler);
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("reversalBarriers", barriers);
        mPB.captureBitstream("reversedEnds", ends);
    }
}

namespace {
// The streams of the stash of whole-text reversal (see ReversalStages), from
// those of the text: the code units, the region starts, the region follows,
// the ends of the lookbehinds and the boundaries, in this order.  The text is
// extended by one position, at which an unterminated last region has its
// follow, and the boundary at the end of the text its mark.  (The characters of
// icgrep have that position already, with both: see mIndexExtended.)
class ReversalStash final : public pablo::PabloKernel {
public:
    ReversalStash(LLVMTypeSystemInterface & ts, StreamSet * Text, unsigned codeUnits, unsigned boundaries, StreamSet * Stash)
    : PabloKernel(ts, "ReversalStash" + std::to_string(Text->getNumElements()) + "_" + std::to_string(codeUnits) +
                      "_" + std::to_string(boundaries),
                  {Binding{"Text", Text}}, {Binding{"Stash", Stash, FixedRate(), Add1()}})
    , mCodeUnits(codeUnits), mBoundaries(boundaries) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> streams = getInputStreamSet("Text");
        PabloAST * const atEnd = pb.createAtEOF(pb.createOnes());
        PabloAST * const inText = pb.createNot(atEnd);
        for (PabloAST * & s : streams) s = pb.createAnd(s, inText);
        PabloAST * & follows = streams[mCodeUnits + 1];
        PabloAST * const open = pb.createMatchStar(streams[mCodeUnits], pb.createNot(follows));
        follows = pb.createOr(follows, pb.createAnd(atEnd, open));
        for (unsigned i = streams.size() - mBoundaries; i < streams.size(); ++i) {
            streams[i] = pb.createOr(streams[i], atEnd);
        }
        writeOutputStreamSet("Stash", streams);
    }
private:
    const unsigned mCodeUnits;
    const unsigned mBoundaries;
};

// The windows of the text to stash (see reversalMask), for a text extended by
// one position (see ReversalStash), which is in a window: the follow of an
// unterminated last region.
class StashWindows final : public pablo::PabloKernel {
public:
    StashWindows(LLVMTypeSystemInterface & ts, std::vector<StreamSet *> masks, StreamSet * Windows)
    : PabloKernel(ts, "StashWindows" + std::to_string(masks.size()), inputs(masks),
                  {Binding{"Windows", Windows, FixedRate(), Add1()}})
    , mMasks(masks.size()) {}
protected:
    static Bindings inputs(const std::vector<StreamSet *> & masks) {
        Bindings b;
        for (unsigned i = 0; i < masks.size(); ++i) b.push_back(Binding{"Mask" + std::to_string(i), masks[i]});
        return b;
    }
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * windows = pb.createZeroes();
        for (unsigned i = 0; i < mMasks; ++i) {
            windows = pb.createOr(windows, getInputStreamSet("Mask" + std::to_string(i))[0]);
        }
        PabloAST * const atEnd = pb.createAtEOF(pb.createOnes());
        windows = pb.createOr(pb.createAnd(windows, pb.createNot(atEnd)), atEnd);
        writeOutputStreamSet("Windows", std::vector<PabloAST *>{windows});
    }
private:
    const unsigned mMasks;
};

// The streams of the stash of ReversalStash to be filtered to windows: the code
// units, the ends of the windows, the region starts and follows (only for a
// reversed RE with anchors), the ends of the lookbehinds and the boundaries.
// The windows are the regions of the filtered text: the last position of each
// run of windows ends one, as does each region follow in a run.  Neither is in
// a match of a lookahead from a position at which it is tested: its own window
// reaches a barrier (a follow, or a character it cannot match), at that
// position or before it.  A lookbehind that ends there is for a position
// that is not in the window (else there would be no end), and is not to be
// read for the window that follows it in the filtered text.
class WindowStash final : public pablo::PabloKernel {
public:
    WindowStash(LLVMTypeSystemInterface & ts, StreamSet * Stash, StreamSet * Windows, unsigned codeUnits,
                unsigned boundaries, bool anchored, StreamSet * Filterable)
    : PabloKernel(ts, "WindowStash" + std::to_string(Stash->getNumElements()) + "_" + std::to_string(codeUnits) +
                      "_" + std::to_string(boundaries) + (anchored ? "_a" : ""),
                  {Binding{"Stash", Stash}, Binding{"Windows", Windows, FixedRate(), LookAhead(1)}},
                  {Binding{"Filterable", Filterable}})
    , mCodeUnits(codeUnits), mBoundaries(boundaries), mAnchored(anchored) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> stash = getInputStreamSet("Stash");
        PabloAST * const windows = getInputStreamSet("Windows")[0];
        PabloAST * const last = pb.createNot(pb.createLookahead(windows, 1));
        PabloAST * const ends = pb.createAnd(windows, pb.createOr(last, stash[mCodeUnits + 1]));
        std::vector<PabloAST *> streams(stash.begin(), stash.begin() + mCodeUnits);
        streams.push_back(ends);
        if (mAnchored) {
            streams.push_back(stash[mCodeUnits]);
            streams.push_back(stash[mCodeUnits + 1]);
        }
        for (unsigned i = mCodeUnits + 2; i < stash.size(); ++i) {
            const bool lookbehind = i < (stash.size() - mBoundaries);
            streams.push_back(lookbehind ? pb.createAnd(stash[i], pb.createNot(ends)) : stash[i]);
        }
        writeOutputStreamSet("Filterable", streams);
    }
private:
    const unsigned mCodeUnits;
    const unsigned mBoundaries;
    const bool mAnchored;
};

// The streams of the backward pass, from the filtered streams of WindowStash
// read in reverse order: the code units, the starts and the follows of the
// windows reversed, where the Start and the End of the reversed RE hold (if
// anchored), the ends of the lookbehinds and the boundaries.  A window begins
// after the end of the one before it, so its follow is the position of that end
// (or the position after the text, as in ReversedRegions).
class ReversedWindows final : public pablo::PabloKernel {
public:
    ReversedWindows(LLVMTypeSystemInterface & ts, StreamSet * Stash, unsigned codeUnits, unsigned boundaries,
                    bool anchored, StreamSet * Text)
    : PabloKernel(ts, "ReversedWindows" + std::to_string(Stash->getNumElements()) + "_" + std::to_string(codeUnits) +
                      "_" + std::to_string(boundaries) + (anchored ? "_a" : ""),
                  {Binding{"Stash", Stash}}, {Binding{"Text", Text, FixedRate(), Add1()}})
    , mCodeUnits(codeUnits), mBoundaries(boundaries), mAnchored(anchored) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> stash = getInputStreamSet("Stash");
        PabloAST * const atEnd = pb.createAtEOF(pb.createOnes());
        PabloAST * const inText = pb.createNot(atEnd);
        for (PabloAST * & s : stash) s = pb.createAnd(s, inText);
        std::vector<PabloAST *> streams(stash.begin(), stash.begin() + mCodeUnits);
        PabloAST * const ends = stash[mCodeUnits];
        PabloAST * const starts = pb.createAdvance(ends, 1);
        streams.push_back(starts);
        // (The first end in this order, that of the position the text was
        // extended by, is not the follow of a window: the follows are to be
        // paired with the starts.)
        PabloAST * const started = pb.createMatchStar(starts, pb.createOnes());
        streams.push_back(pb.createOr(pb.createAnd(ends, started), atEnd));
        unsigned next = mCodeUnits + 1;
        if (mAnchored) {
            streams.push_back(pb.createAdvance(stash[next + 1], 1));
            streams.push_back(pb.createAdvance(stash[next], 1));
            next += 2;
        }
        for (; next < stash.size(); ++next) {
            const bool boundary = next >= (stash.size() - mBoundaries);
            streams.push_back(boundary ? pb.createAdvance(stash[next], 1) : stash[next]);
        }
        writeOutputStreamSet("Text", streams);
    }
private:
    const unsigned mCodeUnits;
    const unsigned mBoundaries;
    const bool mAnchored;
};

// The streams of the backward pass, from the stash of ReversalStash read in
// reverse order, in the same order.  The region [s, f) of the text is, with
// p' the position of p in the reversed text, [f' + 1, s' + 1): its start is one
// after the follow reversed, and its follow one after the start reversed (for
// the first region, the position after the reversed text, which is extended by
// it).  The boundary between q - 1 and q, marked at q, is marked at the
// reversed position of q - 1, which is one after that of q.
class ReversedRegions final : public pablo::PabloKernel {
public:
    ReversedRegions(LLVMTypeSystemInterface & ts, StreamSet * Stash, unsigned codeUnits, unsigned boundaries, StreamSet * Text)
    : PabloKernel(ts, "ReversedRegions" + std::to_string(Stash->getNumElements()) + "_" + std::to_string(codeUnits) +
                      "_" + std::to_string(boundaries),
                  {Binding{"Stash", Stash}}, {Binding{"Text", Text, FixedRate(), Add1()}})
    , mCodeUnits(codeUnits), mBoundaries(boundaries) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> streams = getInputStreamSet("Stash");
        PabloAST * const inText = pb.createNot(pb.createAtEOF(pb.createOnes()));
        for (PabloAST * & s : streams) s = pb.createAnd(s, inText);
        PabloAST * const starts = streams[mCodeUnits];
        streams[mCodeUnits] = pb.createAdvance(streams[mCodeUnits + 1], 1);
        streams[mCodeUnits + 1] = pb.createAdvance(starts, 1);
        for (unsigned i = streams.size() - mBoundaries; i < streams.size(); ++i) {
            streams[i] = pb.createAdvance(streams[i], 1);
        }
        writeOutputStreamSet("Text", streams);
    }
private:
    const unsigned mCodeUnits;
    const unsigned mBoundaries;
};
}

bool ReversalStages::needed(const PreparedRE & prepared) {
    const RE_Plan plan = planRE(prepared);
    if (!plan.feasible() || (plan.compiled == nullptr) || (plan.codeUnitAlphabet != &cc::Unicode)) return false;
    ReversedLookaheadGatherer g(plan.lengthAlphabet, plan.codeUnitAlphabet);
    g.inspectRE(plan.compiled);
    return !g.mLookaheads.empty();
}

bool ReversalStages::selected(const PreparedRE & prepared, uint64_t textBytes) {
    if (ReversalMethod == ReversalMethodMode::Region) return false;
    return ((ReversalMethod == ReversalMethodMode::Whole) || withinMemory(textBytes)) && needed(prepared);
}

bool ReversalStages::withinMemory(uint64_t textBytes) {
    // The text, the stash (at most a position for each byte, in the bits of
    // a character and a few marks), its growth, and the results: up to 9.6
    // bytes for each byte of the text, as measured.
    constexpr uint64_t MemoryPerTextByte = 10;
    const uint64_t limit = memoryLimit();
    return (limit == 0) || (textBytes <= limit / MemoryPerTextByte);
}

uint64_t ReversalStages::memoryLimit() {
    if (WholeTextReversalLimit != 0) return WholeTextReversalLimit;
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGESIZE);
    if ((pages <= 0) || (pageSize <= 0)) return 0;
    return static_cast<uint64_t>(pages) * static_cast<uint64_t>(pageSize) / 2;
}

void RE_PipelineBuilder::useReversalStages(const ReversalStages & stages) {
    StreamSet * results = mPB.CreateStreamSet(stages.resultStreams(), 1);
    mPB.CreateKernelCall<ReversedStashSource>(mPB.getInputScalar("lookaheads"), mPB.getInputScalar("positions"),
                                              results, StashOrder::Reversed);
    if (stages.mFiltered) {
        StreamSet * const windows = mPB.CreateStreamSet(1, 1);
        mPB.CreateKernelCall<MemorySourceKernel>(mPB.getInputScalar("windows"), mPB.getInputScalar("windowPositions"), windows);
        StreamSet * const spread = mPB.CreateStreamSet(stages.resultStreams(), 1);
        SpreadByMask(mPB, windows, results, spread);
        results = spread;
    }
    mReversalStages = &stages;
    mReversalResults = results;
}

StreamSet * RE_PipelineBuilder::reversalStash(const PreparedRE & prepared, ReversalStages & stages, StreamSet * & windows, bool endsOnly) {
    usePrepared(prepared);
    RE * re = prepared.re;
    ensurePrepared(re);
    mRE = applyModePasses(re, prepared.options.goal);
    if ((mCtxt.mCodeUnitAlphabet != &cc::Unicode) || (mCtxt.mMatchStarts == nullptr) || (mCtxt.mMatchFollows == nullptr)) {
        llvm::report_fatal_error("whole-text reversal requires full Unicode indexing and match regions");
    }
    ReversedLookaheadGatherer g(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet);
    g.inspectRE(mRE);
    RE_ModeOptions opts = partOptions();
    std::vector<StreamSet *> streams{mCtxt.mCodeUnitStream, mCtxt.mMatchStarts, mCtxt.mMatchFollows};
    std::vector<StreamSet *> boundaries;
    std::vector<RE_Decision> decisions;
    stages.mEncoding = codeUnitEncoding();
    stages.mCodeUnits = mCtxt.mCodeUnitStream->getNumElements();
    const std::vector<StreamSet *> masks = stashMasks(g.mLookaheads, endsOnly, stages);
    windows = nullptr;
    stages.mFiltered = !masks.empty();
    for (const auto & lookahead : g.mLookaheads) {
        ReversalStages::Body body;
        body.name = lookahead.first;
        RE * const named = nameForwardLookbehinds(lookahead.second, body.lookbehinds, stages.mFiltered);
        body.reversed = prepareRE(reverse(named), opts);
        if (stages.mFiltered && hasAnchorAnywhere(body.reversed.re)) stages.mAnchored = true;
        for (StreamSet * lbEnds : forwardLookbehindEnds(body.lookbehinds)) streams.push_back(lbEnds);
        stages.mLookbehinds += body.lookbehinds.size();
        // The boundaries are those of the text (see reversedStarts).
        for (const auto & b : boundaryProperties(body.reversed.re)) {
            boundaries.push_back(boundaryMarks(b.second));
            body.boundaries.push_back("\\b{" + b.first + "}");
        }
        stages.mBoundaries += body.boundaries.size();
        RE_Decision d;
        d.subject = "starts of the lookahead";
        d.construct = lookahead.second;
        d.strategy = "by whole-text reversal";
        if (stages.mFiltered) d.strategy += (ReversalFilter == ReversalFilterMode::Regions) ? " (of regions)" : " (of windows)";
        decisions.push_back(std::move(d));
        stages.mBodies.push_back(std::move(body));
    }
    streams.insert(streams.end(), boundaries.begin(), boundaries.end());
    if (PrintOptionIsSet(ShowPlan)) llvm::errs() << decisionReport(decisions);
    StreamSet * const text = streamutils::Select(mPB, streams);
    StreamSet * const stash = mPB.CreateStreamSet(text->getNumElements(), 1);
    mPB.CreateKernelCall<ReversalStash>(text, stages.mCodeUnits, stages.mBoundaries, stash);
    if (!stages.mFiltered) return stash;
    windows = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<StashWindows>(masks, windows);
    StreamSet * const filterable = mPB.CreateStreamSet(stages.stashStreams());
    mPB.CreateKernelCall<WindowStash>(stash, windows, stages.mCodeUnits, stages.mBoundaries, stages.mAnchored, filterable);
    StreamSet * const filtered = mPB.CreateStreamSet(stages.stashStreams());
    FilterByMask(mPB, windows, filterable, filtered);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("stashWindows", windows);
    }
    return filtered;
}

std::vector<StreamSet *> RE_PipelineBuilder::stashMasks(const std::map<std::string, RE *> & lookaheads, bool endsOnly,
                                                        ReversalStages & stages) {
    if (ReversalFilter == ReversalFilterMode::None) return {};
    RE_ModeOptions opts = partOptions();
    // (As for reversedStarts: the lookbehinds must all be matched forward.)
    std::map<std::string, bool> before;
    for (const auto & lookahead : lookaheads) {
        if (hasReference(lookahead.second)) return {};
        // (The anchors of the lookaheads of the backward pass that are matched
        // by reversal in turn are the edges of its regions: not windows.)
        std::vector<std::pair<Name *, Assertion *>> some;
        if (ReversalStages::needed(prepareRE(reverse(nameForwardLookbehinds(lookahead.second, some)), opts))) return {};
        std::vector<std::pair<Name *, Assertion *>> lookbehinds;
        RE * const named = nameForwardLookbehinds(lookahead.second, lookbehinds, true);
        LookbehindFinder finder;
        finder.inspectRE(named);
        if (finder.mFound || !checkPreconditions(prepareRE(reverse(named), opts), &cc::Unicode).empty()) return {};
        // (A boundary before the first position tested is marked at that
        // position in the stash, see ReversedWindows.)
        before.emplace(lookahead.first, !lookbehinds.empty());
    }
    mStashing = true;
    if (endsOnly) mTestingRE = mRE;
    std::vector<StreamSet *> masks;
    for (const auto & lookahead : lookaheads) {
        bool regions = false;
        Name * const name = makeName(lookahead.first, makeAssertion(lookahead.second, Assertion::Kind::LookAhead,
                                                                    Assertion::Sense::Positive));
        StreamSet * const mask = reversalMask(name, reversalBarriers(lookahead.second), before[lookahead.first], regions);
        if (mask == nullptr) {
            masks.clear();
            break;
        }
        masks.push_back(mask);
        if (regions) break;     // (the same for all of them)
    }
    if (!masks.empty() && !mFilteredLookaheads.empty()) stages.mTestingRE = Printer_RE::PrintRE(mRE);
    mFilteredLookaheads.clear();
    mTestingRE = nullptr;
    mStashing = false;
    return masks;
}

unsigned ReversalStages::stashStreams() const {
    const unsigned marks = mFiltered ? (mAnchored ? 3 : 1) : 2;
    return mCodeUnits + marks + mLookbehinds + mBoundaries;
}

void ReversalStages::compile(BaseDriver & driver) {
    // The lookaheads of the reversed REs that are matched by reversal in turn:
    // by stages of the backward pass (a text like any other), which its
    // pipeline then reads the results of.
    std::vector<RE *> nested;
    for (const Body & body : mBodies) if (needed(body.reversed)) nested.push_back(body.reversed.re);
    if (nested.empty()) {
        auto P = CreatePipeline(driver, Input<const uint8_t *>{"stash"}, Input<size_t>{"stashPositions"},
                                Input<StashBuffer &>{"results"});
        backwardPipeline(P);
        mBackward = P.compile();
        return;
    }
    mNested = std::make_unique<ReversalStages>();
    {
        auto P = CreatePipeline(driver, Input<const uint8_t *>{"stash"}, Input<size_t>{"stashPositions"},
                                Input<StashBuffer &>{"nestedStash"}, Input<StashBuffer &>{"nestedWindows"});
        const std::vector<RE_context> contexts = backwardContexts(P);
        RE_context context = contexts.front();
        PreparedRE all = mBodies.front().reversed;
        all.re = (nested.size() == 1) ? nested.front() : makeAlt(nested.begin(), nested.end());
        std::set<std::string> names;
        context.externals.clear();
        for (const RE_context & c : contexts) {
            for (const auto & e : c.externals) if (names.insert(e.first).second) context.externals.push_back(e);
        }
        RE_PipelineBuilder forward(P, context);
        StreamSet * windows = nullptr;
        StreamSet * const stash = forward.reversalStash(all, *mNested, windows, nested.size() == 1);
        P.CreateKernelCall<StashSink>(P.getInputScalar("nestedStash"), stash);
        if (windows) P.CreateKernelCall<StashSink>(P.getInputScalar("nestedWindows"), windows);
        mNestedForward = P.compile();
    }
    mNested->compile(driver);
    auto P = CreatePipeline(driver, Input<const uint8_t *>{"stash"}, Input<size_t>{"stashPositions"},
                            Input<StashBuffer &>{"results"}, Input<const uint8_t *>{"lookaheads"}, Input<size_t>{"positions"},
                            Input<const uint8_t *>{"windows"}, Input<size_t>{"windowPositions"});
    backwardPipeline(P);
    mStagedBackward = P.compile();
}

// The text of the backward pass, from the stash, and its regions, with the
// externals of each of the reversed REs.
std::vector<RE_context> ReversalStages::backwardContexts(PipelineBuilder & P) const {
    StreamSet * const reversed = P.CreateStreamSet(stashStreams(), 1);
    P.CreateKernelCall<ReversedStashSource>(P.getInputScalar("stash"), P.getInputScalar("stashPositions"), reversed, StashOrder::Text);
    StreamSet * const text = P.CreateStreamSet(stashStreams() + (mFiltered ? 1 : 0), 1);
    if (mFiltered) {
        P.CreateKernelCall<ReversedWindows>(reversed, mCodeUnits, mBoundaries, mAnchored, text);
    } else {
        P.CreateKernelCall<ReversedRegions>(reversed, mCodeUnits, mBoundaries, text);
    }
    auto part = [&](unsigned first, unsigned count) {
        std::vector<uint32_t> indices;
        for (unsigned i = 0; i < count; ++i) indices.push_back(first + i);
        return streamutils::Select(P, text, indices);
    };
    StreamSet * const codeUnits = part(0, mCodeUnits);
    StreamSet * const starts = part(mCodeUnits, 1);
    StreamSet * const follows = part(mCodeUnits + 1, 1);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        P.captureBitstream("reversedRegionStarts", starts);
        P.captureBitstream("reversedRegionFollows", follows);
    }
    // (The anchors are those of the text, not of its windows.)
    StreamSet * const reversedStart = mAnchored ? part(mCodeUnits + 2, 1) : nullptr;
    StreamSet * const reversedEnd = mAnchored ? part(mCodeUnits + 3, 1) : nullptr;
    unsigned nextLookbehind = mCodeUnits + (mAnchored ? 4 : 2);
    unsigned nextBoundary = nextLookbehind + mLookbehinds;
    std::vector<RE_context> contexts;
    for (const Body & body : mBodies) {
        RE_context context{mEncoding, codeUnits, starts, follows};
        for (const auto & lb : body.lookbehinds) {
            context.externals.emplace_back(lb.first->getFullName(),
                                           ExternalStream{ExternalStreamKind::StartIndexed, 1,
                                                          getLengthRange(lb.second->getAsserted(), &cc::Unicode),
                                                          part(nextLookbehind++, 1),
                                                          lb.second->getSense() == Assertion::Sense::Negative});
        }
        for (const auto & name : body.boundaries) {
            context.externals.emplace_back(name, ExternalStream{ExternalStreamKind::ZeroWidth, 1, {0, 0}, part(nextBoundary++, 1)});
        }
        if (mFiltered) {
            ReversedAnchorNamer anchors;
            anchors.transformRE(body.reversed.re);
            if (anchors.mStart) {
                context.externals.emplace_back(ReversedStartName, ExternalStream{ExternalStreamKind::ZeroWidth, 1, {0, 0}, reversedStart});
            }
            if (anchors.mEnd) {
                context.externals.emplace_back(ReversedEndName, ExternalStream{ExternalStreamKind::ZeroWidth, 1, {0, 0}, reversedEnd});
            }
        }
        contexts.push_back(context);
    }
    return contexts;
}

void ReversalStages::backwardPipeline(PipelineBuilder & P) const {
    const std::vector<RE_context> contexts = backwardContexts(P);
    std::vector<StreamSet *> results;
    // (The results of the nested stages have one source.)
    StreamSet * nestedResults = nullptr;
    for (size_t i = 0; i < mBodies.size(); ++i) {
        const Body & body = mBodies[i];
        PreparedRE backwardRE = body.reversed;
        if (mFiltered) {
            ReversedAnchorNamer anchors;
            backwardRE.re = anchors.transformRE(backwardRE.re);
        }
        RE_PipelineBuilder backward(P, contexts[i]);
        if (mNested && needed(body.reversed)) {
            if (nestedResults) {
                backward.mReversalStages = mNested.get();
                backward.mReversalResults = nestedResults;
            } else {
                backward.useReversalStages(*mNested);
                nestedResults = backward.mReversalResults;
            }
        }
        StreamSet * ends = P.CreateStreamSet(1);
        backward.matchSearchPipeline(backwardRE, ends);
        if (const unsigned offset = backwardRE.grepOffset()) {   // (with its anchors named)
            StreamSet * const shifted = P.CreateStreamSet(1);
            P.CreateKernelCall<ShiftBack>(ends, shifted, offset);
            ends = shifted;
        }
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("reversedEnds", ends);
        }
        results.push_back(ends);
    }
    P.CreateKernelCall<StashSink>(P.getInputScalar("results"), (results.size() == 1) ? results[0] : streamutils::Select(P, results));
}

size_t ReversalStages::run(StashBuffer & stash, StashBuffer & results) const {
    const size_t positions = stash.positions();
    if (positions == 0) return 0;
    if (mNested) {
        ReversalResults nested;
        StashBuffer nestedStash(memoryLimit());
        mNestedForward(stash.data(), positions, nestedStash, nested.windows);
        nested.positions = mNested->run(nestedStash, nested.lookaheads);
        mStagedBackward(stash.data(), positions, results, nested.lookaheads.data(), nested.positions,
                        nested.mask(), nested.windows.positions());
    } else {
        mBackward(stash.data(), positions, results);
    }
    // (The main pipeline reads as many blocks as the stash had.)
    if (results.positions() < positions) {
        llvm::report_fatal_error("whole-text reversal: the backward pass is shorter than the text");
    }
    stash.release();
    return positions;
}

void RE_PipelineBuilder::compileStarts(const std::vector<MatchStartsAlternative> & plan, StreamSet * starts) {
    if (plan.size() == 1) {
        alternativeStarts(plan.front(), starts);
        return;
    }
    std::vector<StreamSet *> allStarts;
    for (const MatchStartsAlternative & a : plan) {
        StreamSet * const s = mPB.CreateStreamSet(1);
        alternativeStarts(a, s);
        allStarts.push_back(s);
    }
    if (allStarts.empty()) {
        // (Nothing matches: see getSpan.)
        mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, makeAlt(), starts);
        return;
    }
    mPB.CreateKernelCall<StreamsMerge>(allStarts, starts);
}

void RE_PipelineBuilder::fixedLengthStarts(RE * re, int length, const EndsPlan & ends, StreamSet * out) {
    // A match of length L marked at its last code unit plus the offset g
    // begins L - 1 + g positions before the mark.
    const int shift = std::max(0, length - 1 + static_cast<int>(grepOffset(re)));
    prepareExternals(re);
    if (shift == 0) {
        compileMatchEnds(ends, out);
    } else {
        StreamSet * const marks = mPB.CreateStreamSet(1);
        compileMatchEnds(ends, marks);
        mPB.CreateKernelCall<ShiftBack>(marks, out, shift);
    }
}

void RE_PipelineBuilder::characterStarts(const std::vector<std::pair<unsigned, StreamSet *>> & marks, StreamSet * out) {
    if (marks.empty()) {
        // (Nothing matches: see getSpan.)
        mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, makeAlt(), out);
        return;
    }
    // From the furthest: the marks moved back one character at a time, with
    // those of each number of characters joined as they are reached.
    unsigned furthest = 0;
    for (const auto & m : marks) furthest = std::max(furthest, m.first);
    StreamSet * moved = nullptr;
    for (unsigned k = furthest + 1; k-- > 0; ) {
        if (moved) {
            StreamSet * const back = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<IndexedShiftBack>(mCtxt.mIndexStream, moved, back);
            moved = back;
        }
        for (const auto & m : marks) {
            if (m.first != k) continue;
            if (moved == nullptr) {
                moved = m.second;
            } else {
                StreamSet * const both = mPB.CreateStreamSet(1);
                OrCombine(mPB, moved, m.second, both);
                moved = both;
            }
        }
    }
    firstCodeUnits(moved, out);
}

void RE_PipelineBuilder::alternativeStarts(const MatchStartsAlternative & a, StreamSet * out) {
    // Code units are positions: the starts are marked at the first code units.
    // (In the UTF-8 indexed mode, the ends are marked at the last code units
    // of characters, those after a match at the next character, and lengths
    // in characters are counted along the index, see characterStarts.)
    const bool indexed = (mCtxt.mIndexStream != nullptr);
    if (indexed && ((a.strategy == StartsStrategy::FixedLength) || (a.strategy == StartsStrategy::LengthClasses))) {
        std::vector<std::pair<unsigned, StreamSet *>> marks;
        auto add = [&](RE * r, int length, const EndsPlan & ends) {
            if (isEmptySet(r)) return;      // (nothing matches: [a&&b])
            prepareExternals(r);
            StreamSet * const e = mPB.CreateStreamSet(1);
            compileMatchEnds(ends, e);
            marks.emplace_back(static_cast<unsigned>(length - 1) + grepOffset(r, true), e);
        };
        if (a.strategy == StartsStrategy::FixedLength) {
            add(a.re, a.length, a.ends);
        } else {
            for (const auto & c : a.classes) add(c.second, c.first, a.classEnds.at(c.first));
        }
        characterStarts(marks, out);
    } else if (a.strategy == StartsStrategy::FixedLength) {
        prepareExternals(a.re);
        fixedLengthStarts(a.re, a.length, a.ends, out);
    } else if (a.strategy == StartsStrategy::LengthClasses) {
        std::vector<StreamSet *> classStarts;
        for (const auto & c : a.classes) {
            prepareExternals(c.second);
            StreamSet * const s = (a.classes.size() == 1) ? out : mPB.CreateStreamSet(1);
            fixedLengthStarts(c.second, c.first, a.classEnds.at(c.first), s);
            classStarts.push_back(s);
        }
        if (classStarts.size() > 1) {
            mPB.CreateKernelCall<StreamsMerge>(classStarts, out);
        }
    } else if (a.strategy == StartsStrategy::UniquePrefix) {
        // The ends of the matches, shifted back to the preceding match of the
        // prefix (see uniquePrefixEndsBack), which begins them, then back by
        // the length of the prefix (and the offset of its marks).
        Name * const pfxName = a.prefixName;
        compileExternal(pfxName);
        prepareExternals(a.suffix);
        for (RE * lb : a.lookbehinds) prepareExternals(lb);
        auto fp = mCtxt.mExternals.find(pfxName->getFullName());
        assert(fp != mCtxt.mExternals.end());
        StreamSet * const pfxStrm = fp->second.extStream;
        const int shift = a.prefixByCharacters ? 0 : externalCodeUnits(pfxName) - 1 + static_cast<int>(fp->second.offset);
        if (a.prefixByCharacters && (fp->second.offset != 0)) {
            llvm::report_fatal_error("alternativeStarts: a unique prefix in characters marked after its end");
        }
        StreamSet * matchEnd = mPB.CreateStreamSet(1);
        compileMatchEnds(a.ends, matchEnd);
        // (In the UTF-8 indexed mode, the ends after the matches, at the next
        // characters, at their first code units: an end at the last code unit
        // of a character of several code units that begins the next match
        // would be past the prefix of that match, see uniquePrefixSpans.)
        const unsigned endOffset = grepOffset(a.ends.compiled, indexed);
        if (indexed && !isa<Start>(a.prefix)) matchEnd = nextCodeUnitEnds(matchEnd, endOffset);
        // With ^ (with an index, marked at the last code unit of the first
        // character of a line), the end of a match of one character is at its own prefix,
        // which the shift back (to the position before) would pass: such ends
        // are starts, and the others are shifted (as for the spans of a
        // unique prefix with an index, see uniquePrefixSpans).
        StreamSet * ownPrefix = nullptr;
        StreamSet * endsBack = nullptr;
        if (isa<Start>(a.prefix) && (endOffset == 0)) {
            ownPrefix = mPB.CreateStreamSet(1);
            AndCombine(mPB, matchEnd, pfxStrm, ownPrefix);
            StreamSet * const others = mPB.CreateStreamSet(1);
            XorCombine(mPB, matchEnd, ownPrefix, others);
            StreamSet * const back = uniquePrefixEndsBack(pfxStrm, matchEnd, others);
            endsBack = mPB.CreateStreamSet(1);
            OrCombine(mPB, back, ownPrefix, endsBack);
        } else {
            endsBack = uniquePrefixEndsBack(pfxStrm, matchEnd);
        }
        // (^ is marked at the last code unit of the first character of a line.)
        const bool startOfText = indexed && isa<Start>(a.prefix);
        const bool last = (shift <= 0) && a.lookbehinds.empty() && !a.prefixByCharacters && !startOfText;
        StreamSet * const atPrefix = last ? out : mPB.CreateStreamSet(1);
        AndCombine(mPB, pfxStrm, endsBack, atPrefix);
        StreamSet * starts = atPrefix;
        if (startOfText) {
            firstCodeUnits(atPrefix, out);
            return;
        }
        if (a.prefixByCharacters) {
            // (The lookbehinds are not, see startsStrategy.)
            characterStarts({{static_cast<unsigned>(a.prefixCharacters - 1), atPrefix}}, out);
            return;
        }
        if (shift > 0) {
            starts = a.lookbehinds.empty() ? out : mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<ShiftBack>(atPrefix, starts, shift);
        }
        if (!a.lookbehinds.empty()) {
            // The lookbehinds, compiled as a zero-width RE, are marked at the
            // positions where they hold.
            StreamSet * const holds = mPB.CreateStreamSet(1);
            mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, makeSeq(a.lookbehinds.begin(), a.lookbehinds.end()), holds);
            AndCombine(mPB, starts, holds, out);
        }
    } else if (a.strategy == StartsStrategy::FilteredRepetition) {
        prepareExternals(a.re);
        filteredRepetitionStarts(*a.filtered, out);
    } else if (a.strategy == StartsStrategy::PrefixBeforeSuffix) {
        prefixBeforeSuffixStarts(*a.filtered, out);
    } else if (a.strategy == StartsStrategy::LeadingStar) {
        leadingStarStarts(a, out);
    } else {
        std::vector<ChainStepStreams> rec;
        std::vector<ChainCoverage::Final> finalSteps;
        chainFormStarts(a.chain, rec, finalSteps, out);
    }
}

StreamSet * RE_PipelineBuilder::leadingStarStarts(const MatchStartsAlternative & a, StreamSet * out, bool runCoverage) {
    // (In the UTF-8 indexed mode, the starts of E are at first code units,
    // and the class is filled over the code units of its characters.)
    StreamSet * const index = mCtxt.mIndexStream;
    StreamSet * const follows = mCtxt.mMatchFollows;
    StreamSet * const H = mPB.CreateStreamSet(1);
    alternativeStarts(*a.rest, H);
    // (With Unicode code units, the class may be an external, a property,
    // whose kernel is used, see classStream.)
    StreamSet * const B = index ? codeUnitClassFill(a.starCC)
                                : classStream((mCtxt.mCodeUnitAlphabet == &cc::Unicode) ? a.starRE : a.starCC, a.starCC);
    StreamSet * const runIndex = mPB.CreateStreamSet(1);
    StreamSet * const Hp = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<LeadingStarIndex>(B, follows, H, runIndex, Hp);
    StreamSet * const Q = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<IndexedShiftBack>(runIndex, Hp, Q);
    // One position per character outside the UTF-8 indexed mode: the lower
    // bound is counted there, and shifted back by afterwards.
    const unsigned lb = index ? 0 : static_cast<unsigned>(a.starLB);
    const bool last = a.lookbehinds.empty() && (lb == 0) && (index == nullptr);
    StreamSet * starts = last ? out : mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<LeadingStarStarts>(lb, B, follows, H, Q, starts);
    // The positions of the runs within the matches (for spans, without a
    // lower bound or lookbehinds, see leadingStarSpans): the starts of C* E,
    // on every code unit.
    if (runCoverage && ((a.starLB != 0) || !a.lookbehinds.empty())) {
        llvm::report_fatal_error("leadingStarStarts: the coverage of a star with a lower bound or lookbehinds");
    }
    StreamSet * const coverage = runCoverage ? starts : nullptr;
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("leadingStarH", H);
        mPB.captureBitstream("leadingStarB", B);
        mPB.captureBitstream("leadingStarQ", Q);
        mPB.captureBitstream("leadingStarStarts", starts);
    }
    if (index) {
        // At the first code units of characters, then each of the lb
        // characters of C before them (as the character steps of
        // codeUnitChainStarts).
        StreamSet * firsts = (a.starLB == 0) ? out : mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<AtCharacterStarts>(starts, index, firsts);
        for (int i = 0; i < a.starLB; ++i) {
            StreamSet * const lasts = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<CodeUnitChainCharacter>(B, index, firsts, lasts);
            StreamSet * const stepped = firstCodeUnits(lasts);
            firsts = (i + 1 == a.starLB) ? out : mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<AtCharacterStarts>(stepped, index, firsts, follows);
        }
        return coverage;
    }
    if (lb > 0) {
        StreamSet * const back = a.lookbehinds.empty() ? out : mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<ShiftBack>(starts, back, lb);
        starts = back;
    }
    if (!a.lookbehinds.empty()) {
        // The lookbehinds, compiled as a zero-width RE, are marked at the
        // positions where they hold (see the unique prefix, alternativeStarts).
        for (RE * lbRE : a.lookbehinds) prepareExternals(lbRE);
        StreamSet * const holds = mPB.CreateStreamSet(1);
        mPB.CreateKernelFamilyCall<RE_Kernel>(mCtxt, makeSeq(a.lookbehinds.begin(), a.lookbehinds.end()), holds);
        AndCombine(mPB, starts, holds, out);
    }
    return coverage;
}

namespace {
// Expand each bounded repetition X{m,n} with a small range (m < n) into the
// alternation of X{m}, ..., X{n}, where X{k} is written out as k copies of
// X if X has a variable length (so that its alternations may be promoted).
// For such an X, X{m,} (1 < m <= 4) is written out as m - 1 copies of X
// followed by X+.
class BoundedRepExpander final : public RE_Transformer {
public:
    BoundedRepExpander(const cc::Alphabet * lengthAlphabet) : RE_Transformer("BoundedRepExpander"),
        mAlphabet(lengthAlphabet) {}
protected:
    RE * transformRep(Rep * rep) override {
        RE * const x = transform(rep->getRE());
        const int lb = rep->getLB();
        const int ub = rep->getUB();
        const auto range = getLengthRange(x, mAlphabet);
        if ((ub == Rep::UNBOUNDED_REP) && (lb >= 2) && (lb <= 4) && (range.first != range.second)) {
            // X{lb,} is lb - 1 copies of X followed by X+.
            std::vector<RE *> seq(lb - 1, x);
            seq.push_back(makeRep(x, 1, Rep::UNBOUNDED_REP));
            return makeSeq(seq.begin(), seq.end());
        }
        if ((ub == Rep::UNBOUNDED_REP) || (ub > 4) || ((lb != ub) && (ub - lb > 3))) {
            return (x == rep->getRE()) ? rep : makeRep(x, lb, ub);
        }
        auto copies = [&](int k) -> RE * {
            if (range.first == range.second) return makeRep(x, k, k);
            std::vector<RE *> seq(k, x);
            return makeSeq(seq.begin(), seq.end());
        };
        if (lb == ub) {
            return copies(lb);
        }
        std::vector<RE *> alts;
        for (int k = lb; k <= ub; ++k) alts.push_back(copies(k));
        return makeAlt(alts.begin(), alts.end());
    }
    RE * transformAssertion(Assertion * a) override {
        return a;
    }
private:
    const cc::Alphabet * mAlphabet;
};

RE * expandBoundedReps(RE * re, const cc::Alphabet * lengthAlphabet) {
    return BoundedRepExpander(lengthAlphabet).transformRE(re);
}
}

namespace {
// Replace the names of the repetitions of string classes (named by
// StringClassRepNamer) by their definitions.
class StringClassRepSubstitution final : public RE_Transformer {
public:
    StringClassRepSubstitution(const std::map<std::string, std::vector<std::vector<CC *>>> & names)
    : RE_Transformer("StringClassRepSubstitution"), mNames(names) {}
protected:
    RE * transformName(Name * n) override {
        if (mNames.count(n->getFullName()) && n->getDefinition()) return transform(n->getDefinition());
        return n;
    }
private:
    const std::map<std::string, std::vector<std::vector<CC *>>> & mNames;
};

// Replace the names of the given externals by their definitions.
class ExternalDefinitionSubstitution final : public RE_Transformer {
public:
    ExternalDefinitionSubstitution(const ExternalNameMap & externals, ExternalStreamKind kind)
    : RE_Transformer("ExternalDefinitionSubstitution"), mExternals(externals), mKind(kind) {}
protected:
    RE * transformName(Name * n) override {
        auto f = mExternals.find(n->getFullName());
        if ((f != mExternals.end()) && (f->second.kind == mKind) && n->getDefinition()) {
            return transform(n->getDefinition());
        }
        return n;
    }
private:
    const ExternalNameMap & mExternals;
    const ExternalStreamKind mKind;
};
}

static RE * stringClassRepDefinitions(const ExternalNameMap & externals, RE * re) {
    return ExternalDefinitionSubstitution(externals, ExternalStreamKind::StringClassRep).transformRE(re);
}


// For spans, each alternative of the whole RE that is a repetition X{m,n}
// (standard, m >= 1, or n >= 1 for m = 0) restated as X{m} (X{1} for m = 0):
// the union of the extents of their (nonempty) matches is the same, as every
// match of X{k}, m <= k <= n, is covered by matches of X{m} (its windows of m
// consecutive matches of X), each a match of X{m,n}.  [a-z]{5,15} is then
// spanned as [a-z]{5}, of fixed length (exactly; see planSpan).
// (Not within a sequence, where the rest of the match depends on the length.)
static RE * shortestRepetitions(RE * re) {
    if (Alt * const a = dyn_cast<Alt>(re)) {
        std::vector<RE *> alts;
        bool changed = false;
        for (RE * e : *a) {
            RE * const r = shortestRepetitions(e);
            changed |= (r != e);
            alts.push_back(r);
        }
        return changed ? makeAlt(alts.begin(), alts.end()) : re;
    }
    if (Rep * const rep = dyn_cast<Rep>(re)) {
        if (rep->getKind() != Rep::Kind::Standard) return re;
        const int lb = rep->getLB();
        const int ub = rep->getUB();
        if (lb == ub) return re;
        if ((lb == 0) && (ub == 0)) return re;
        const int m = std::max(lb, 1);
        return makeRep(rep->getRE(), m, m);
    }
    return re;
}

// The factoring of an RE for spans (see SpanPlan), after the names of the
// repetitions of string classes are replaced by their definitions (see
// stringClassRepDefinitions): their spans are computed by chainSpans.
static RE * spanFactoringOf(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet) {
    // The empty matches are eliminated, and variable-length alternations
    // (including small bounded repetitions) are promoted to the top level,
    // so that the alternatives are fixed-length, have a unique prefix or
    // are chains (see chainSpans), within a limit on their number.
    // (Promotion distributes the alternations directly within sequences; it
    // is repeated for those it exposes.)
    RE * const nonempty = shortestRepetitions(emptyMatchElimination(re));
    const size_t limit = 32;
    auto alternatives = [](RE * r) -> size_t {
        if (const Alt * alt = dyn_cast<Alt>(r)) return alt->size();
        return 1;
    };
    RE * promoted = BoundedRepExpander(lengthAlphabet).transformRE(nonempty);
    for (unsigned pass = 0; pass < 4; ++pass) {
        RE * const next = variableAltPromotion(promoted, lengthAlphabet);
        if ((next == promoted) || (alternatives(next) > limit)) break;
        promoted = next;
    }
    promoted = shortestRepetitions(emptyMatchElimination(promoted));
    if (alternatives(promoted) > limit) promoted = nonempty;
    re::FixedSpanNamer FLnamer(codeUnitAlphabet);
    RE * xfrmedRE = FLnamer.transformRE(promoted);
    //re::Repeated_CC_Seq_Namer RCCSnamer;
    //xfrmedRE = mRCCSnamer.transformRE(xfrmedRE);
    return xfrmedRE;
}

// The RE with each R{m} of its main sequence followed by a star of a string
// class of the same strings, or repetition N{1,} of the name of one
// (StringClassRepNamer's forms of R{m,}), as R{m,}.
static RE * rejoinRepetitionStars(RE * re) {
    auto plus = [](RE * r) -> RE * {
        Rep * const rep = dyn_cast<Rep>(r);
        if ((rep == nullptr) || (rep->getLB() != 1) || (rep->getUB() != Rep::UNBOUNDED_REP)) return r;
        Name * const n = dyn_cast<Name>(rep->getRE());
        std::vector<std::vector<CC *>> strings;
        if ((n == nullptr) || (n->getDefinition() == nullptr) || !parseStringClass(n->getDefinition(), strings)) return r;
        return makeRep(n->getDefinition(), 1, Rep::UNBOUNDED_REP);
    };
    Seq * const seq = dyn_cast<Seq>(re);
    if (seq == nullptr) return plus(re);
    const MemoizerComparator less;
    auto same = [&](RE * a, RE * b) {return !less(a, b) && !less(b, a);};
    std::vector<RE *> items;
    bool changed = false;
    for (unsigned i = 0; i < seq->size(); i++) {
        RE * const item = (*seq)[i];
        if (i + 1 < seq->size()) {
            Rep * const star = dyn_cast<Rep>((*seq)[i + 1]);
            Name * const n = star ? dyn_cast<Name>(star->getRE()) : nullptr;
            RE * const d = n ? n->getDefinition() : nullptr;
            if (d && (star->getLB() == 0) && (star->getUB() == Rep::UNBOUNDED_REP)) {
                Rep * const rep = dyn_cast<Rep>(item);
                RE * joined = nullptr;
                if (rep && (rep->getLB() == rep->getUB()) && same(d, rep->getRE())) {
                    joined = makeRep(rep->getRE(), rep->getLB(), Rep::UNBOUNDED_REP);
                } else if (same(d, item)) {
                    joined = makeRep(item, 1, Rep::UNBOUNDED_REP);
                }
                if (joined) {
                    items.push_back(joined);
                    i++;
                    changed = true;
                    continue;
                }
            }
        }
        items.push_back(plus(item));
        changed |= (items.back() != item);
    }
    return changed ? makeSeq(items.begin(), items.end()) : re;
}

// The plan for the spans of an RE as factored for spans (see spanFactoringOf),
// by alternative, as getSpan computes them.  Exact: an external (a name) or an
// alternative with no other span algorithm (FixedMatchSpansKernel), spanned
// by its shortest length counted in positions, is exact only if its length in
// code units is fixed and the same as in the length alphabet; a lookahead
// chain or one bounded with few lengths (chainSpans, lengthClassSpans: one
// position per code unit) is exact; a unique prefix (uniquePrefixSpans) is
// exact if the prefix has a fixed length in code units, or (in the UTF-8
// indexed mode, the spans completed to whole characters, see CharacterSpans)
// is one character; a nullable extension is exact if its base is.
// The spans of P R{n} S, R = E1 C E2 filtered (see EndsPlan), from the
// occurrences of C: the last occurrences of matches are those of X followed
// by a match of E2 S, for each class S_k of E2 S of k code units (the ends of
// X S_k shifted back by k); in the positions of the occurrences, the first
// occurrence of a match is n - 1 before its last, and an occurrence is
// joined to the next within a match if a last occurrence is within n - 1
// after it.  The spans are those of the classes of P E1 C ending at first
// occurrences, the text from each joined occurrence to the next, and those of
// the classes S_k (k > 0) of the ends of X S_k.  This requires the classes:
// P E1 C and E2 S bounded with at most LengthClassLimit lengths in code
// units, and the end of each X S_k marked at its last code unit.  For
// P R{m,} S (as StringClassRepNamer leaves it, R{m} followed by a star of
// the string class R, rejoined), the first occurrences and those joined to
// the next need the occurrences from which a last is reached through linked
// occurrences, an unbounded reach back, found by region reversal in the
// positions of the occurrences (see filteredMatchStreams): only if reversal
// is allowed.
static bool planFilteredRepetitionSpans(RE * re, const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet,
                                        SpanPlan & plan, std::string & why) {
    const EndsPlan ends = planEnds(rejoinRepetitionStars(re), codeUnitAlphabet, indexingAlphabet);
    if (ends.rep == nullptr) {
        why = "no filtered repetition";
        if (!ends.notFiltered.empty()) why += " (" + ends.notFiltered.front().second + ")";
        return false;
    }
    LengthClasses startClasses;
    if (!lengthClasses(ends.start->re, codeUnitAlphabet, LengthClassLimit, startClasses)) {
        why = "P E1 C is not bounded with at most " + std::to_string(LengthClassLimit) + " lengths in code units";
        return false;
    }
    RE * suffix = makeSeq();
    if (Seq * const seq = dyn_cast<Seq>(ends.compiled)) suffix = makeSeq(seq->begin() + 1, seq->end());
    LengthClasses suffixClasses;
    if (!lengthClasses(suffix, codeUnitAlphabet, LengthClassLimit, suffixClasses)) {
        why = "E2 S is not bounded with at most " + std::to_string(LengthClassLimit) + " lengths in code units";
        return false;
    }
    for (const auto & c : suffixClasses) {
        RE * const xs = makeSeq({ends.filtered, c.second});
        if (grepOffset(xs, false) != 0) {
            why = "the end of a match is marked after it (a trailing lookahead)";
            return false;
        }
        plan.suffixClasses.emplace(c.first, std::make_pair(xs, planEnds(xs, codeUnitAlphabet, indexingAlphabet)));
    }
    for (const auto & c : startClasses) {
        plan.classes.emplace(c.first, std::make_pair(c.second, planEnds(c.second, codeUnitAlphabet, indexingAlphabet)));
    }
    plan.strategy = SpanStrategy::FilteredRepetition;
    plan.ends = ends;
    return true;
}

static void prefixBeforeSuffixParts(const SpanPlan & plan, const cc::Alphabet * codeUnitAlphabet,
                                    const cc::Alphabet * indexingAlphabet, RE_Decision & d) {
    d.note = "P = " + Printer_RE::PrintRE(plan.prefixName->getDefinition()) + ", Y = " + Printer_RE::PrintRE(plan.split);
    for (const auto & c : plan.suffixClasses) {
        d.parts.push_back(endsDecision(c.second.second, codeUnitAlphabet, indexingAlphabet,
                                       "ends of P Y S of suffix length " + std::to_string(c.first)));
    }
}

static void filteredRepetitionParts(const SpanPlan & plan, const cc::Alphabet * codeUnitAlphabet,
                                    const cc::Alphabet * indexingAlphabet, std::vector<RE_Decision> & parts) {
    parts.push_back(endsDecision(plan.ends, codeUnitAlphabet, indexingAlphabet));
    if (plan.ends.rep->getUB() == Rep::UNBOUNDED_REP) {
        RE_Decision d;
        d.subject = "occurrences reaching a last";
        d.strategy = "by the lookahead of a star in the positions of the occurrences";
        parts.push_back(d);
    }
    for (const auto & c : plan.classes) {
        parts.push_back(endsDecision(c.second.second, codeUnitAlphabet, indexingAlphabet,
                                     "ends of P E1 C of length " + std::to_string(c.first)));
    }
    for (const auto & c : plan.suffixClasses) {
        parts.push_back(endsDecision(c.second.second, codeUnitAlphabet, indexingAlphabet,
                                     "ends of X E2 S of suffix length " + std::to_string(c.first)));
    }
}

// A lookahead named for reversal is matched by its filtered repetition
// instead, where that applies.
static LookaheadPlan planLookahead(Name * n, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet) {
    LookaheadPlan plan = planLookaheadDefinition(n, lengthAlphabet, codeUnitAlphabet);
    if (plan.strategy == LookaheadStrategy::Reversal) {
        auto filtered = std::make_shared<SpanPlan>();
        filtered->re = plan.asserted;
        std::string why;
        if (planFilteredRepetitionSpans(plan.asserted, codeUnitAlphabet, indexingAlphabetOf(lengthAlphabet, codeUnitAlphabet), *filtered, why)) {
            plan.strategy = LookaheadStrategy::FilteredRepetition;
            plan.filtered = filtered;
        } else {
            plan.rejected.push_back("a filtered repetition: " + why);
        }
    }
    return plan;
}

// The spans of P Y S, a sequence split as a prefix P of classes, of a fixed
// length in code units (or, in the UTF-8 indexed mode, one character), a
// middle Y of at least one code unit (in the UTF-8 indexed mode, beginning
// with a character: the positions are the last code units of characters), and a suffix S bounded with at most
// LengthClassLimit lengths in code units, where P is unique in P Y: no match
// of P ends within P Y after its first (CC_Sequence_Search finds P nowhere
// in Y preceded by the rest of P), as in c[ab]{3,70}c, P = c, Y = [ab]{3,70},
// S = c.  Then every match of P Y in a match of the RE (P Y S_k for a class
// S_k of k code units, its end shifted back by k) is of the last match of P
// before it, and the spans of P Y are those of a unique prefix (LongestSpan
// over the ends of P Y, see uniquePrefixSpans); with them, the spans of the
// S_k.  The ends of each P Y S_k must be marked at their last code units.
// The split chosen: for each prefix of classes, the shortest Y with a
// bounded suffix.
static bool planPrefixBeforeSuffixSpans(RE * re, const cc::Alphabet * codeUnitAlphabet, bool indexed,
                                        SpanPlan & plan, std::string & why, bool fixedUnits) {
    unsigned i = 0, j = 0;
    if (!parsePrefixBeforeSuffix(re, codeUnitAlphabet, indexed, fixedUnits, i, j, &why)) return false;
    const cc::Alphabet * const indexingAlphabet = indexed ? &cc::Unicode : nullptr;
    Seq * const seq = cast<Seq>(re);
    LengthClasses suffixClasses;
    lengthClasses(makeSeq(seq->begin() + j, seq->end()), codeUnitAlphabet, LengthClassLimit, suffixClasses);
    std::map<int, std::pair<RE *, EndsPlan>> classes;
    for (const auto & c : suffixClasses) {
        std::vector<RE *> items(seq->begin(), seq->begin() + j);
        items.push_back(c.second);
        RE * const xs = makeSeq(items.begin(), items.end());
        classes.emplace(c.first, std::make_pair(xs, planEnds(xs, codeUnitAlphabet, indexingAlphabet)));
    }
    plan.re = re;
    plan.strategy = SpanStrategy::PrefixBeforeSuffix;
    plan.prefixName = makeUniquePrefixName(makeSeq(seq->begin(), seq->begin() + i));
    plan.split = makeSeq(seq->begin() + i, seq->begin() + j);   // Y (for the plan)
    plan.suffixClasses = std::move(classes);
    plan.ends = planEnds(re, codeUnitAlphabet, indexingAlphabet);
    return true;
}

static SpanPlan planSpan(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet,
                         bool reversal);

// The spans of a leading star C* E (see leadingStarStrategy), with E of exact
// spans: a position within the run of C of a match is a start of C* E (the
// rest of the run, then E), and every match of E is a match of C* E, so the
// spans are those of E with the starts of C* E (see leadingStarSpans).
// C{lb,} E is C* E' with E' = C{lb} E (lb copies of C).  (Not after
// lookbehinds: the matches of E would not all be matches of the RE.)
static bool leadingStarSpans(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet,
                             bool reversal, SpanPlan & plan, std::string & why) {
    std::vector<RE *> elems;
    if (Seq * const seq = dyn_cast<Seq>(re)) {
        elems.assign(seq->begin(), seq->end());
    } else {
        elems.push_back(re);
    }
    if (!elems.empty() && isLookbehind(elems.front())) {
        why = "after lookbehinds (the matches of the rest would not all be matches)";
        return false;
    }
    if (!elems.empty()) {
        if (Rep * const rep = dyn_cast<Rep>(elems.front())) {
            if ((rep->getUB() == Rep::UNBOUNDED_REP) && (rep->getLB() > 0) && (rep->getLB() <= 4)) {
                std::vector<RE *> rewritten{makeRep(rep->getRE(), 0, Rep::UNBOUNDED_REP)};
                rewritten.insert(rewritten.end(), rep->getLB(), rep->getRE());
                rewritten.insert(rewritten.end(), elems.begin() + 1, elems.end());
                elems = std::move(rewritten);
            }
        }
    }
    auto a = std::make_shared<MatchStartsAlternative>();
    a->re = re;
    if (!leadingStarStrategy(elems, elems.cbegin(), lengthAlphabet, codeUnitAlphabet, reversal, *a, why)) return false;
    assert((a->starLB == 0) && a->lookbehinds.empty());
    SpanPlan rest = planSpan(a->rest->re, lengthAlphabet, codeUnitAlphabet, reversal);
    if (!rest.exact) {
        why = "the spans of the rest, " + Printer_RE::PrintRE(a->rest->re) + ", are partial";
        return false;
    }
    plan.strategy = SpanStrategy::LeadingStar;
    plan.leadingStar = a;
    plan.parts.push_back(std::move(rest));
    return true;
}

static SpanPlan planSpan(RE * re, const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet,
                         bool reversal) {
    const bool indexed = cc::isIndexed(lengthAlphabet, codeUnitAlphabet);
    const cc::Alphabet * const indexingAlphabet = indexingAlphabetOf(lengthAlphabet, codeUnitAlphabet);
    SpanPlan plan;
    plan.re = re;
    auto fixedPositions = [&](RE * r) {
        const auto units = getLengthRange(r, codeUnitAlphabet);
        const auto lengths = getLengthRange(r, lengthAlphabet);
        return (units.first == units.second) && (lengths.first == units.first);
    };
    if (Alt * const a = dyn_cast<Alt>(re)) {
        // (Chains are compiled with one position per code unit.)
        const std::vector<RE *> alts = indexed ? std::vector<RE *>(a->begin(), a->end())
                                               : mergeSharedStarAlternatives(a, lengthAlphabet);
        if (alts.size() == 1) return planSpan(alts.front(), lengthAlphabet, codeUnitAlphabet, reversal);
        plan.strategy = SpanStrategy::Alternatives;
        // Matching nothing: no spans, as it has no ends.
        if (alts.empty()) plan.ends = planEnds(re, codeUnitAlphabet, indexingAlphabet);
        for (RE * e : alts) {
            plan.parts.push_back(planSpan(e, lengthAlphabet, codeUnitAlphabet, reversal));
            plan.exact = plan.exact && plan.parts.back().exact;
        }
        return plan;
    }
    if (isa<Name>(re)) {
        plan.strategy = SpanStrategy::External;
        // (In the UTF-8 indexed mode, the span of one character, of any UTF-8
        // length, is its last code unit, completed by CharacterSpans.)
        const bool oneCharacter = indexed && (getLengthRange(re, lengthAlphabet) == std::make_pair(1, 1));
        if (!fixedPositions(re) && !oneCharacter) {
            plan.exact = false;
            plan.partial = "partial spans: an external of variable length in code units";
        }
        return plan;
    }
    if (indexed) {
        plan.rejected.push_back("a chain: chains need one position per code unit");
    } else {
        ChainForm form;
        if (parseChainForm(re, lengthAlphabet, form)) {
            plan.strategy = SpanStrategy::Chain;
            return plan;
        }
        plan.rejected.push_back("a chain: not a lookahead chain with final stars");
    }
    RE * prefix, * suffix;
    std::tie(prefix, suffix) = ParseUniquePrefix(re);
    if (indexed && !isEmptySeq(prefix)) prefixToCharacter(prefix, suffix);
    if (!isEmptySeq(prefix) && !isEmptySeq(suffix)) {
        plan.strategy = SpanStrategy::UniquePrefix;
        plan.prefixName = makeUniquePrefixName(prefix);
        plan.split = makeSeq({plan.prefixName, suffix});
        plan.ends = planEnds(plan.split, codeUnitAlphabet, indexingAlphabet);
        const auto units = getLengthRange(prefix, codeUnitAlphabet);
        if (!(units.first == units.second) &&
                !(indexed && (getLengthRange(prefix, &cc::Unicode) == std::make_pair(1, 1)))) {
            SpanPlan filtered;
            filtered.re = re;
            std::string why;
            if (planFilteredRepetitionSpans(re, codeUnitAlphabet, indexingAlphabet, filtered, why)) {
                filtered.rejected.push_back("a unique prefix: " + Printer_RE::PrintRE(prefix) +
                                            " is of variable length in code units (partial spans)");
                return filtered;
            }
            plan.exact = false;
            plan.partial = "partial spans: a unique prefix of variable length in code units";
        }
        return plan;
    }
    plan.rejected.push_back("a unique prefix: none, followed by a nonempty suffix");
    {
        // (In the UTF-8 indexed mode, of lengths in characters, see
        // characterSpanMarks.)
        LengthClasses classes;
        if (indexed ? characterLengthClasses(re, LengthClassLimit, classes)
                    : lengthClasses(re, lengthAlphabet, LengthClassLimit, classes)) {
            // Empty matches have no spans.
            classes.erase(0);
            if (!classes.empty()) {
                plan.strategy = SpanStrategy::LengthClasses;
                for (const auto & c : classes) {
                    plan.classes.emplace(c.first, std::make_pair(c.second, planEnds(c.second, codeUnitAlphabet, indexingAlphabet)));
                }
                return plan;
            }
        }
        plan.rejected.push_back("length classes: unbounded, or more than " + std::to_string(LengthClassLimit) + " lengths");
    }
    RE * base = nullptr, * extension = nullptr;
    if (!fixedPositions(re) && prefixClosedExtension(re, lengthAlphabet, codeUnitAlphabet, indexed, base, extension)) {
        plan.strategy = SpanStrategy::NullableExtension;
        plan.ends = planEnds(re, codeUnitAlphabet, indexingAlphabet);
        plan.base = base;
        plan.parts.push_back(planSpan(base, lengthAlphabet, codeUnitAlphabet, reversal));
        plan.exact = plan.parts.front().exact;
        return plan;
    }
    plan.rejected.push_back("a nullable extension: no prefix-closed nullable suffix after a nonempty base");
    if (!fixedPositions(re)) {
        std::string why;
        // (A filtered repetition by region reversal is tried after a leading
        // star, which needs none.)
        SpanPlan filtered = plan;
        const bool isFiltered = planFilteredRepetitionSpans(re, codeUnitAlphabet, indexingAlphabet, filtered, why);
        const bool unbounded = isFiltered && (filtered.ends.rep->getUB() == Rep::UNBOUNDED_REP);
        if (isFiltered && !unbounded) return filtered;
        if (!isFiltered) plan.rejected.push_back("a filtered repetition: " + why);
        if (planPrefixBeforeSuffixSpans(re, codeUnitAlphabet, indexed, plan, why, false)) return plan;
        plan.rejected.push_back("a prefix unique before the suffix: " + why);
        if (leadingStarSpans(re, lengthAlphabet, codeUnitAlphabet, reversal, plan, why)) {
            if (unbounded) plan.rejected.push_back("a filtered repetition: tried after a leading star (unbounded)");
            return plan;
        }
        plan.rejected.push_back("a leading star: " + why);
        if (unbounded) {
            filtered.rejected = plan.rejected;
            return filtered;
        }
    }
    plan.strategy = SpanStrategy::MinimumLength;
    plan.ends = planEnds(re, codeUnitAlphabet, indexingAlphabet);
    if (!fixedPositions(re)) {
        plan.exact = false;
        plan.partial = "no span algorithm (partial spans): not of fixed length in code units, without a unique prefix "
                       "of fixed length, not bounded with at most " + std::to_string(LengthClassLimit) + " lengths, "
                       "without a prefix unique before a bounded suffix, "
                       "not a leading star before a rest of exact spans, "
                       "and not a lookahead chain (one position per code unit)";
    }
    return plan;
}

static SpanPlan planMatchSpans(RE * re, RE * unnamed, const cc::Alphabet * lengthAlphabet,
                               const cc::Alphabet * codeUnitAlphabet, bool reversal) {
    const bool indexed = cc::isIndexed(lengthAlphabet, codeUnitAlphabet);
    const cc::Alphabet * const indexingAlphabet = indexingAlphabetOf(lengthAlphabet, codeUnitAlphabet);
    SpanPlan plan;
    plan.re = re;
    LengthClasses classes;
    if (indexed ? characterLengthClasses(re, LengthClassLimit, classes)
                : lengthClasses(re, lengthAlphabet, LengthClassLimit, classes)) {
        RE * empty = nullptr;
        const auto e = classes.find(0);
        if (e != classes.end()) {
            empty = e->second;
            classes.erase(e);
        }
        if (!classes.empty()) {
            plan.strategy = SpanStrategy::LengthClasses;
            if (empty) {
                plan.emptyClass = empty;
                plan.emptyEnds = planEnds(empty, codeUnitAlphabet, indexingAlphabet);
            }
            for (const auto & c : classes) {
                plan.classes.emplace(c.first, std::make_pair(c.second, planEnds(c.second, codeUnitAlphabet, indexingAlphabet)));
            }
            return plan;
        }
    }
    plan.rejected.push_back("length classes: unbounded, or more than " + std::to_string(LengthClassLimit) + " lengths");
    plan.strategy = SpanStrategy::Factored;
    plan.ends = planEnds(re, codeUnitAlphabet, indexingAlphabet);
    plan.spanRE = spanFactoringOf(unnamed, lengthAlphabet, codeUnitAlphabet);
    plan.parts.push_back(planSpan(plan.spanRE, lengthAlphabet, codeUnitAlphabet, reversal));
    plan.exact = plan.parts.front().exact;
    if (!plan.exact) {
        // Factoring for spans may hide a characteristic subexpression
        // ((a?bc?){n} becomes a repetition of an alternation of strings).
        SpanPlan filtered;
        filtered.re = re;
        std::string why;
        if (planFilteredRepetitionSpans(re, codeUnitAlphabet, indexingAlphabet, filtered, why)) {
            filtered.rejected = plan.rejected;
            filtered.rejected.push_back("factored for spans: partial spans");
            return filtered;
        }
        plan.rejected.push_back("a filtered repetition: " + why);
    }
    return plan;
}

static void partialSpans(const SpanPlan & plan, std::vector<std::pair<RE *, std::string>> & partial) {
    if (!plan.partial.empty()) partial.emplace_back(plan.re, plan.partial);
    for (const SpanPlan & p : plan.parts) partialSpans(p, partial);
}

static const char * spanStrategyName(SpanStrategy s) {
    switch (s) {
        case SpanStrategy::LengthClasses: return "length classes";
        case SpanStrategy::Factored: return "factored for spans";
        case SpanStrategy::Alternatives: return "alternatives";
        case SpanStrategy::External: return "an external of fixed length";
        case SpanStrategy::Chain: return "a lookahead chain";
        case SpanStrategy::UniquePrefix: return "a unique prefix";
        case SpanStrategy::NullableExtension: return "a nullable extension";
        case SpanStrategy::FilteredRepetition: return "a filtered repetition";
        case SpanStrategy::PrefixBeforeSuffix: return "a prefix unique before the suffix";
        case SpanStrategy::LeadingStar: return "a leading star";
        case SpanStrategy::MinimumLength: return "the minimum length before each end";
    }
    return "";
}

static RE_Decision spanDecision(const SpanPlan & plan, const cc::Alphabet * codeUnitAlphabet,
                                const cc::Alphabet * indexingAlphabet) {
    RE_Decision d;
    d.subject = "spans";
    d.construct = plan.re;
    d.strategy = spanStrategyName(plan.strategy);
    d.note = plan.partial;
    d.rejected = plan.rejected;
    switch (plan.strategy) {
    case SpanStrategy::LengthClasses:
        if (plan.emptyClass) {
            d.parts.push_back(endsDecision(plan.emptyEnds, codeUnitAlphabet, indexingAlphabet,
                                           "ends of the empty matches (no spans)"));
        }
        for (const auto & c : plan.classes) {
            d.parts.push_back(endsDecision(c.second.second, codeUnitAlphabet, indexingAlphabet,
                                           "ends of the length " + std::to_string(c.first)));
        }
        break;
    case SpanStrategy::Factored:
        d.parts.push_back(endsDecision(plan.ends, codeUnitAlphabet, indexingAlphabet));
        break;
    case SpanStrategy::UniquePrefix:
    case SpanStrategy::NullableExtension:
    case SpanStrategy::MinimumLength:
        d.parts.push_back(endsDecision(plan.ends, codeUnitAlphabet, indexingAlphabet));
        break;
    case SpanStrategy::FilteredRepetition:
        filteredRepetitionParts(plan, codeUnitAlphabet, indexingAlphabet, d.parts);
        break;
    case SpanStrategy::PrefixBeforeSuffix:
        d.parts.push_back(endsDecision(plan.ends, codeUnitAlphabet, indexingAlphabet));
        prefixBeforeSuffixParts(plan, codeUnitAlphabet, indexingAlphabet, d);
        break;
    case SpanStrategy::LeadingStar: {
            const MatchStartsAlternative & a = *plan.leadingStar;
            d.note = "star of " + Printer_RE::PrintRE(a.starCC) + ((a.starLB > 0) ? ", at least " + std::to_string(a.starLB) : "");
            // (The starts of the rest, before its spans in parts.)
            RE_Decision rd;
            rd.subject = "starts";
            rd.construct = a.rest->re;
            rd.strategy = startsStrategyName(a.rest->strategy);
            rd.rejected = a.rest->rejected;
            d.parts.push_back(std::move(rd));
        }
        break;
    default:
        break;
    }
    for (const SpanPlan & p : plan.parts) d.parts.push_back(spanDecision(p, codeUnitAlphabet, indexingAlphabet));
    return d;
}

namespace {
// The back references of an RE, including those within the definitions of
// its names, other than the names of the references compiled as externals,
// and of the lookarounds matched by pipelines of their own, from the
// references (by reversal, and forward for it).
struct ReferenceGatherer final : public RE_Inspector {
    ReferenceGatherer(const std::map<std::string, RE *> & compiled)
    : RE_Inspector(NameProcessingMode::ProcessDefinition), mCompiled(compiled) {}
    void inspectName(Name * n) override {
        const std::string name = n->getFullName();
        if (name.compare(0, ReversedLookaheadPrefix.size(), ReversedLookaheadPrefix) == 0) return;
        if (name.compare(0, ForwardLookbehindPrefix.size(), ForwardLookbehindPrefix) == 0) return;
        if (mCompiled.count(name) == 0) RE_Inspector::inspectName(n);
    }
    void inspectReference(Reference * r) override {
        mReferences.push_back(r);
    }
    const std::map<std::string, RE *> & mCompiled;
    std::vector<Reference *> mReferences;
};

// Why the starts of the matches of an RE (prepared with the MatchStarts goal)
// cannot be found by reversal (see RE_PipelineBuilder::reversedStarts), or ""
// if they can: as the ends of the matches of the reversed RE in the reversed
// regions, compiled for the MatchEnds goal, with full Unicode indexing (each
// position a character).  The RE must not match the empty string (an empty
// match is between positions, which reversal does not map to a start).  Its
// anchors are those of the regions of the text, reversed (see
// ReversedAnchors), which requires match regions.  (A reversed RE that
// refers to the end of the text otherwise, by a negative lookahead, extends
// the reversed text alone, see reversedStarts.)
std::string reversalFailure(RE * re, const cc::Alphabet * codeUnitAlphabet) {
    if (codeUnitAlphabet != &cc::Unicode) return "it requires full Unicode indexing";
    if (getLengthRange(re, &cc::Unicode).first == 0) return "the RE can match the empty string";
    // (Before the exchange of references and captures: in (?:(a)|b)\1, the
    // reversed RE would have the capture that some matches do not have.)
    if (hasReference(re)) {
        const re::ReferenceInfo refInfo = re::buildReferenceInfo(re);
        re::FixedReferenceTransformer FRT(refInfo, cc::Unicode);
        ReferenceGatherer refs(FRT.mNameMap);
        refs.inspectRE(FRT.transformRE(re));
        if (!refs.mReferences.empty()) {
            return "a back reference must be to a capture of fixed length at a fixed distance";
        }
    }
    std::vector<std::pair<Name *, Assertion *>> lookbehinds;
    RE * const named = nameForwardLookbehinds(re, lookbehinds);
    RE_ModeOptions opts;
    opts.goal = RE_Goal::MatchEnds;
    opts.forceUnicodeIndexing = true;
    const std::vector<PreconditionFailure> failures = checkPreconditions(prepareRE(reverse(named), opts), &cc::Unicode);
    if (failures.empty()) return "";
    std::string reason = "the reversed RE: ";
    for (const PreconditionFailure & f : failures) reason += f.reason + "; ";
    reason.resize(reason.size() - 2);
    return reason;
}

// The lookaheads of an RE that no forward strategy compiles, and whose starts
// reversal finds (see reversalFailure), named
// ReversedLookaheadPrefix + a hash, with the lookahead as its definition: the
// external is computed by RE_PipelineBuilder::reversedStarts (see
// compileExternal).  Lookaheads within them are left to the reversed RE.
struct ReversedLookaheadNamer final : public NameIntroduction {
    ReversedLookaheadNamer(const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet)
    : NameIntroduction("ReversedLookaheadNamer"), mLengthAlphabet(lengthAlphabet), mCodeUnitAlphabet(codeUnitAlphabet) {}
    RE * transformAssertion(Assertion * a) override;
    const cc::Alphabet * const mLengthAlphabet;
    const cc::Alphabet * const mCodeUnitAlphabet;
    // The lookaheads without a forward strategy that reversal does not
    // match either, with the reasons.
    std::vector<std::pair<Assertion *, std::string>> mNotReversed;
};

// The precondition failures of the forward compilation of an RE (no reversal).
std::vector<PreconditionFailure> forwardFailures(RE * re, const cc::Alphabet * lengthAlphabet,
                                                 const cc::Alphabet * codeUnitAlphabet);

// In the UTF-8 indexed mode, the lookaheads that need one position per
// character (needsCharacterPositions), of more than one character (one of a
// single character is compiled in place, see re::grepOffset), whose starts a
// forward strategy finds with full Unicode indexing (not reversal, which may
// extend the text of its pipeline), named UnicodeLookaheadPrefix + a hash,
// with the lookahead as its definition, before the passes: the external is
// computed by RE_PipelineBuilder::unicodeIndexedStarts, and the main RE stays
// in the UTF-8 indexed mode.  Lookaheads within them are left to that
// pipeline.
// Whether the starts of the matches of an RE are not found with full Unicode
// indexing and no reversal (see unicodeIndexedStarts).
static bool unicodeStartsFailures(RE * re);

bool unicodeIndexedLookahead(Assertion * a, const cc::Alphabet * units) {
    if ((a->getKind() != Assertion::Kind::LookAhead) || !needsCharacterPositions(a, units)) return false;
    if (codeUnitChainLookahead(a, units)) return false;    // (matched on the code units)
    if (getLengthRange(a->getAsserted(), &cc::Unicode).second <= 1) return false;
    if (hasReference(a->getAsserted())) return false;
    // (As unicodeIndexedStarts compiles it: the starts of the matches of the
    // asserted RE, with full Unicode indexing and no reversal.)
    return !unicodeStartsFailures(a->getAsserted());
}

struct UnicodeLookaheadNamer final : public NameIntroduction {
    UnicodeLookaheadNamer(const cc::Alphabet * units) : NameIntroduction("UnicodeLookaheadNamer"), mUnits(units) {}
    RE * transformAssertion(Assertion * a) override {
        if (codeUnitChainLookahead(a, mUnits)) {
            return createName(CodeUnitChainPrefix + kernel::Kernel::getStringHash(Printer_RE::PrintRE(a)), a);
        }
        if (unicodeIndexedLookahead(a, mUnits)) {
            return createName(UnicodeLookaheadPrefix + kernel::Kernel::getStringHash(Printer_RE::PrintRE(a)), a);
        }
        return RE_Transformer::transformAssertion(a);
    }
private:
    const cc::Alphabet * const mUnits;
};

// The lookbehinds of an RE whose starts are found by reversal (see
// RE_PipelineBuilder::reversedStarts) that are matched forward, as externals
// of the backward pass.  In the reversed RE, a lookbehind (?<=B) is the
// lookahead (?=reverse(B)), which holds before the characters (of the
// reversed text) that follow an end of B in the text: the ends of B, marked
// at their last characters and reversed, mark them (a StartIndexed external).
// The lookbehinds named are those whose lookaheads in the reversed RE have no
// forward strategy, where B is not nullable and is compiled forward, without
// extending the text.  The names (ForwardLookbehindPrefix + a hash) are
// defined by the lookaheads of the reversed RE (so that a negative one still
// refers to the end of the text, which the reversed regions need for its
// matches at their ends, see matchStartsPipeline).
struct ForwardLookbehindNamer final : public NameIntroduction {
    // all: also those whose lookaheads have a forward strategy, for a text
    // reversed in part, which may not have the characters before it.
    ForwardLookbehindNamer(bool all) : NameIntroduction("ForwardLookbehindNamer"), mAll(all) {}
    RE * transformAssertion(Assertion * a) override;
    const bool mAll;
    std::vector<std::pair<Name *, Assertion *>> mLookbehinds;
};

RE * ForwardLookbehindNamer::transformAssertion(Assertion * a) {
    if (a->getKind() == Assertion::Kind::LookBehind) {
        RE * const asserted = a->getAsserted();
        RE * const lookahead = makeAssertion(reverse(asserted), Assertion::Kind::LookAhead, a->getSense());
        if ((getLengthRange(asserted, &cc::Unicode).first > 0) && !hasEndAnchorAnywhere(asserted) &&
            (mAll || hasPropertyReference(asserted) || !forwardFailures(lookahead, &cc::Unicode, &cc::Unicode).empty()) &&
            forwardFailures(asserted, &cc::Unicode, &cc::Unicode).empty()) {
            const std::string name = ForwardLookbehindPrefix + kernel::Kernel::getStringHash(Printer_RE::PrintRE(a));
            const bool named = mNameMap.count(name) != 0;
            Name * const n = createName(name, lookahead);
            if (!named) mLookbehinds.emplace_back(n, a);
            return n;
        }
    }
    return RE_Transformer::transformAssertion(a);
}

// The RE with the lookbehinds matched forward named (see
// ForwardLookbehindNamer), and these lookbehinds: those of the references
// restated for reversal among them.
RE * nameForwardLookbehinds(RE * re, std::vector<std::pair<Name *, Assertion *>> & lookbehinds, bool all) {
    ForwardLookbehindNamer namer(all);
    RE * const named = namer.transformRE(restateReferencesForReversal(re));
    lookbehinds = std::move(namer.mLookbehinds);
    return named;
}

RE * ReversedLookaheadNamer::transformAssertion(Assertion * a) {
    if ((a->getKind() == Assertion::Kind::LookAhead) && !forwardFailures(a, mLengthAlphabet, mCodeUnitAlphabet).empty()) {
        const std::string reason = reversalFailure(a->getAsserted(), mCodeUnitAlphabet);
        if (reason.empty()) {
            return createName(ReversedLookaheadPrefix + kernel::Kernel::getStringHash(Printer_RE::PrintRE(a)), a);
        }
        mNotReversed.emplace_back(a, reason);
    }
    return RE_Transformer::transformAssertion(a);
}

// The RE transformations of the mode passes (see
// RE_PipelineBuilder::applyModePasses) for the length and code unit alphabets
// of a mode, apart from the kernels of the names that they introduce, which
// the namers record.
struct ModeTransformation {
    ModeTransformation(const cc::Alphabet * lengthAlphabet, const cc::Alphabet * codeUnitAlphabet)
    : mLengthAlphabet(lengthAlphabet), mCodeUnitAlphabet(codeUnitAlphabet),
      SCnamer(codeUnitAlphabet), LA(*lengthAlphabet, 1, codeUnitAlphabet) {}

    RE * transform(RE * re, RE_Goal goal);

    // The preconditions of the transformed RE (see checkPreconditions).
    std::vector<PreconditionFailure> failures(RE * transformed, RE_Goal goal);

    const cc::Alphabet * const mLengthAlphabet;
    const cc::Alphabet * const mCodeUnitAlphabet;
    // The RE with its hard lookaheads named (see relaxLookaheads).
    RE * mNamed = nullptr;
    // The RE before the transformations, and whether the starts of its
    // matches (the MatchStarts goal) are found by reversal (see failures).
    RE * mSource = nullptr;
    // Whether lookaheads (and, if mAcceptStartsByReversal, the starts of the
    // matches) may be matched by reversal (see RE_ModeOptions::reversal).
    bool mAllowReversal = true;
    bool mAcceptStartsByReversal = true;
    bool mStartsByReversal = false;
    // Whether partial spans are accepted (see RE_ModeOptions::partialSpans).
    bool mPartialSpans = false;
    // The decisions of the plan for the goal (see failures).
    std::vector<RE_Decision> mDecisions;
    std::vector<std::pair<Assertion *, std::string>> mLookaheadsNotReversed;
    // The plan for the spans, for the MatchSpans goal (see failures).
    std::shared_ptr<SpanPlan> mSpanPlan;
    // The references named (see FixedReferenceTransformer).
    std::map<std::string, RE *> mReferenceNames;
    std::map<std::string, re::FixedReferenceTransformer::Compared> mReferences;
    UCD::PropertyExternalizer PE;
    // (CCs of U+FFFD are named too: they also match ill-formed input, unless the
    // input is well-formed, see applyModePasses.)
    re::VariableLengthCCNamer CCnamer{8, replacedUTF8Errors()};
    re::StringClassRepNamer SCnamer;
    re::LookAheadNamer LA;
};

RE * ModeTransformation::transform(RE * re, RE_Goal goal) {
    // The captures of a search and replace that only the replacement refers
    // to are found from its matches (see re::CaptureWalk): the matches are
    // computed without them.
    mSource = re;
    if (goal == RE_Goal::SearchReplace) re = removeUnneededCaptures(re);
    // In an indexed mode, lookaheads that need one position per
    // character are named first: chains matched on the code units, and the
    // others matched by pipelines of their own.
    if (cc::isIndexed(mLengthAlphabet, mCodeUnitAlphabet)) {
        UnicodeLookaheadNamer ULA(mCodeUnitAlphabet);
        re = ULA.transformRE(re);
    }
    // Lookaheads without a forward strategy, matched by reversal, are named
    // before the passes, which leave the names as they are.
    if (mAllowReversal) {
        ReversedLookaheadNamer RLA(mLengthAlphabet, mCodeUnitAlphabet);
        re = RLA.transformRE(re);
        mLookaheadsNotReversed = std::move(RLA.mNotReversed);
    }
    mNamed = re;
    // References to captures of fixed length at a fixed distance are named, so
    // that the passes and the strategies (those of the lookaheads that have
    // them, too) take them as externals; the captures are then not needed.
    if (hasReference(re)) {
        const re::ReferenceInfo refInfo = re::buildReferenceInfo(re);
        re::FixedReferenceTransformer FRT(refInfo, *mLengthAlphabet);
        re = removeUnneededCaptures(FRT.transformRE(re));
        mReferenceNames = std::move(FRT.mNameMap);
        mReferences = std::move(FRT.mCompared);
    }
    RE * xfrmedRE = expandPermutes(re);
    xfrmedRE = regular_expression_passes(xfrmedRE, mLengthAlphabet, goal);
    xfrmedRE = PE.transformRE(xfrmedRE);
    // CCs of characters of more than one UTF-8 length are computed as externals
    // when the code units are UTF-8.  (With Unicode code units, every CC is one
    // code unit.)
    if (mCodeUnitAlphabet == &cc::UTF8) {
        xfrmedRE = CCnamer.transformRE(xfrmedRE);
        xfrmedRE = toUTF8(xfrmedRE);
        // (The pieces of permutation phrases have classes of characters of
        // one UTF-8 length, see expandPermutes.)
        xfrmedRE = convertPermutePiecesToUTF8(xfrmedRE);
    }
    // Unbounded repetitions of suitable string classes are matched using
    // the Fill, Starts and Ends of the string class.
    xfrmedRE = SCnamer.transformRE(xfrmedRE);
    // Lookahead lengths are measured in the mode's length alphabet.
    xfrmedRE = LA.transformRE(xfrmedRE);
    return xfrmedRE;
}

std::vector<PreconditionFailure> ModeTransformation::failures(RE * transformed, RE_Goal goal) {
    QuietREPrinting quiet;
    std::vector<PreconditionFailure> failures;
    // The failures of the forward strategies for the starts of the matches:
    // for the MatchStarts goal, the starts are otherwise found by reversal,
    // if it applies (see reversalFailure).
    std::vector<PreconditionFailure> forward;
    // Lookaheads named as externals (see RE_PipelineBuilder::compileExternal
    // and matchStartPipeline).
    for (const auto & u : LA.mUnsupported) {
        forward.push_back(PreconditionFailure{goal, u.first, u.second});
    }
    for (const auto & u : mLookaheadsNotReversed) {
        forward.push_back(PreconditionFailure{goal, u.first, "and not by reversal: " + u.second});
    }
    if (mCodeUnitAlphabet != &cc::Unicode) {
        for (const auto & m : LA.mNameMap) {
            if (m.first.compare(0, LookaheadChainPrefix.size(), LookaheadChainPrefix) == 0) {
                failures.push_back(PreconditionFailure{goal, m.second,
                                   "a lookahead chain requires Unicode code units (full Unicode indexing)"});
            }
        }
    }
    // Back references (see RE_PipelineBuilder::compileReference): those to a
    // capture of fixed length at a fixed distance are compiled as externals,
    // for enumerated and codepoint properties; others are not supported.
    for (const auto & m : mReferenceNames) {
        re::Reference * ref = cast<re::Reference>(m.second);
        UCD::PropertyObject * propObj = UCD::getPropertyObject(ref->getReferencedProperty());
        if (!isa<UCD::EnumeratedPropertyObject>(propObj) && !isa<UCD::CodePointPropertyObject>(propObj)) {
            failures.push_back(PreconditionFailure{goal, ref,
                               "a property reference must be to an enumerated or codepoint property"});
        }
    }
    ReferenceGatherer refs(mReferenceNames);
    refs.inspectRE(transformed);
    for (Reference * r : refs.mReferences) {
        failures.push_back(PreconditionFailure{goal, r,
                           "a back reference must be to a capture of fixed length at a fixed distance"});
    }
    // Bounded repetitions expanded too far.
    RepetitionExpansions expansions(mCodeUnitAlphabet, indexingAlphabetOf(mLengthAlphabet, mCodeUnitAlphabet));
    expansions.gather(transformed);
    for (const auto & x : expansions.mExceeding) {
        failures.push_back(PreconditionFailure{goal, x.first,
                           "a bounded repetition neither of a fixed length nor with a characteristic subexpression "
                           "is expanded, here to " + std::to_string(x.second) + " copies of its body in all, more than "
                           "--max-repetition-expansion=" + std::to_string(MaxRepetitionExpansion)});
    }
    // The starts of the matches of each alternative (see matchStartsPipeline),
    // of the RE as compiled.
    if ((goal == RE_Goal::MatchStarts) || (goal == RE_Goal::SearchReplace)) {
        std::vector<MatchStartsAlternative> plan;
        std::vector<UnsupportedStarts> unsupported;
        planMatchStarts(transformed, mLengthAlphabet, mCodeUnitAlphabet, mAllowReversal, plan, unsupported);
        mDecisions = startsDecisions(plan, unsupported, mCodeUnitAlphabet, indexingAlphabetOf(mLengthAlphabet, mCodeUnitAlphabet));
        for (const UnsupportedStarts & u : unsupported) {
            std::string reason = "no strategy for the starts of the matches: not ";
            for (size_t i = 0; i < u.rejected.size(); ++i) reason += ((i > 0) ? "; not " : "") + u.rejected[i];
            forward.push_back(PreconditionFailure{goal, u.re, reason});
        }
    }
    // The spans of the matches (see RE_PipelineBuilder::matchSpanPipeline), of
    // the RE as factored for them.
    if (goal == RE_Goal::MatchSpans) {
        RE * const unnamed = StringClassRepSubstitution(SCnamer.mStrings).transformRE(transformed);
        const SpanPlan plan = planMatchSpans(transformed, unnamed, mLengthAlphabet, mCodeUnitAlphabet, mAllowReversal);
        mSpanPlan = std::make_shared<SpanPlan>(plan);
        mDecisions = {spanDecision(plan, mCodeUnitAlphabet, indexingAlphabetOf(mLengthAlphabet, mCodeUnitAlphabet))};
        if (!mPartialSpans) {
            std::vector<std::pair<RE *, std::string>> partial;
            partialSpans(plan, partial);
            for (const auto & p : partial) failures.push_back(PreconditionFailure{goal, p.first, p.second});
        }
    }
    const cc::Alphabet * const indexing = indexingAlphabetOf(mLengthAlphabet, mCodeUnitAlphabet);
    if (goal == RE_Goal::MatchEnds) {
        mDecisions = {endsDecision(planEnds(transformed, mCodeUnitAlphabet, indexing), mCodeUnitAlphabet,
                                   indexing)};
    } else if (goal == RE_Goal::SearchReplace) {
        mDecisions.push_back(endsDecision(planEnds(transformed, mCodeUnitAlphabet, indexing), mCodeUnitAlphabet,
                                          indexing));
    }
    if (!forward.empty() && (goal == RE_Goal::MatchStarts) && mAllowReversal && mAcceptStartsByReversal) {
        const std::string reason = reversalFailure(mSource, mCodeUnitAlphabet);
        if (reason.empty()) {
            mStartsByReversal = true;
            forward.clear();
            RE_Decision d;
            d.subject = "starts";
            d.construct = mSource;
            d.strategy = "by reversal";
            for (const RE_Decision & a : mDecisions) {
                for (const std::string & r : a.rejected) d.rejected.push_back(r);
            }
            mDecisions = {d};
        } else {
            forward.push_back(PreconditionFailure{goal, mSource, "and no starts by reversal: " + reason});
        }
    }
    // The externals (with the lookaheads among them), and the lookaheads left unsupported.
    if (!mStartsByReversal) {
        ModeExternals named;
        for (const auto & m : CCnamer.mNameMap) named.classes.insert(m.first);
        for (const auto & m : SCnamer.mStrings) named.stringClasses.insert(m.first);
        for (const RE_Decision & d : externalDecisions(transformed, named, mLengthAlphabet, mCodeUnitAlphabet)) {
            mDecisions.push_back(d);
        }
        for (const auto & u : LA.mUnsupported) {
            RE_Decision d;
            d.subject = "lookahead";
            d.construct = u.first;
            d.rejected.push_back(u.second);
            mDecisions.push_back(d);
        }
    }
    failures.insert(failures.end(), forward.begin(), forward.end());
    return failures;
}
}

// The preconditions checked before the mode passes: the limits of repetitions, and
// whether a mode given for the RE would match it wrongly.
static std::vector<PreconditionFailure> preliminaryFailures(const PreparedRE & prepared) {
    const auto failures = repetitionLimitFailures(prepared.re, prepared.options.goal);
    return failures.empty() ? forcedModeFailures(prepared) : failures;
}

// The preconditions of a prepared RE (see checkPreconditions), and whether
// the starts of its matches are found by reversal (byReversal).
static std::vector<PreconditionFailure> modeFailures(const PreparedRE & prepared, const cc::Alphabet * sourceEncoding,
                                                     bool & byReversal) {
    std::vector<PreconditionFailure> beyondLimits = preliminaryFailures(prepared);
    if (!beyondLimits.empty()) return beyondLimits;
    // (The codes of a multiplexed alphabet are characters of its source.)
    if (const auto * mpx = dyn_cast_or_null<cc::MultiplexedAlphabet>(sourceEncoding)) {
        sourceEncoding = mpx->getSourceAlphabet();
        if (cc::isCharacterAlphabet(sourceEncoding)) sourceEncoding = &cc::Unicode;
    }
    // The alphabets of the RE as compiled (see RE_PipelineBuilder::ensurePrepared).
    const cc::Alphabet * lengthAlphabet = &cc::Unicode;
    const cc::Alphabet * codeUnitAlphabet = &cc::Unicode;
    if (prepared.mode.indexAlphabet == &cc::ClusterUnits) codeUnitAlphabet = &cc::ClusterUnits;
    if ((sourceEncoding != &cc::Unicode) && (prepared.mode.indexAlphabet == &cc::UTF8)) {
        lengthAlphabet = prepared.mode.lengthAlphabet;
        codeUnitAlphabet = &cc::UTF8;
    }
    // The rules of a grammar of octets need a source of UTF-8 code units.
    if ((codeUnitAlphabet != &cc::UTF8) && hasCodeUnitCC(prepared.re)) {
        return {PreconditionFailure{prepared.options.goal, prepared.re,
                "a rule of a grammar of octets is matched over UTF-8 code units, not over a source of "
                "Unicode code points"}};
    }
    // The passes are run to check the RE, not to compile it.
    QuietREPrinting quiet;
    ModeTransformation M(lengthAlphabet, codeUnitAlphabet);
    M.mAllowReversal = prepared.options.reversal;
    M.mPartialSpans = prepared.options.partialSpans;
    RE * const transformed = M.transform(prepared.re, prepared.options.goal);
    std::vector<PreconditionFailure> failures = M.failures(transformed, prepared.options.goal);
    byReversal = M.mStartsByReversal;
    return failures;
}

static std::string byteReferenceFailure(RE * re, const RE_ModeOptions & opts) {
    if (hasPropertyReference(re)) return "it has a back reference that compares a property of characters";
    QuietREPrinting quiet;
    auto fails = [&](RE_Goal goal) {
        ModeTransformation M(&cc::UTF8, &cc::UTF8);
        M.mAllowReversal = opts.reversal;
        return !M.failures(M.transform(re, goal), goal).empty();
    };
    if (fails(opts.goal)) return "it has a back reference that is not of a fixed length at a fixed distance in code units";
    if ((opts.spansComputed || opts.partialSpans) && (opts.goal == RE_Goal::MatchEnds) && fails(RE_Goal::MatchSpans)) {
        return "it has a back reference, and its spans are not exact in code units";
    }
    return "";
}

static bool byteModePartialSpans(RE * re, const RE_ModeOptions & opts) {
    QuietREPrinting quiet;
    ModeTransformation M(&cc::UTF8, &cc::UTF8);
    M.mAllowReversal = opts.reversal;
    M.mPartialSpans = false;
    for (const PreconditionFailure & f : M.failures(M.transform(re, RE_Goal::MatchSpans), RE_Goal::MatchSpans)) {
        if (f.reason.find("partial spans") != std::string::npos) return true;
    }
    return false;
}

namespace {
static bool unicodeStartsFailures(RE * re) {
    QuietREPrinting quiet;
    ModeTransformation M(&cc::Unicode, &cc::Unicode);
    M.mAllowReversal = false;
    RE * const compiled = M.transform(re, RE_Goal::MatchStarts);
    return !M.failures(compiled, RE_Goal::MatchStarts).empty();
}
}

// Whether the bounds of nested repetitions multiply beyond the limit, whatever
// the form in which they are compiled.
struct LargeBoundFinder final : public RE_Inspector {
    LargeBoundFinder() : RE_Inspector(NameProcessingMode::ProcessDefinition, InspectionMode::TraverseNonUnique) {}
    void inspectRep(Rep * rep) override {
        const uint64_t saved = mCopies;
        const int bound = (rep->getUB() == Rep::UNBOUNDED_REP) ? rep->getLB() : rep->getUB();
        if (bound > 1) mCopies *= static_cast<uint64_t>(bound);
        if (mCopies > MaxRepetitionExpansion) mFound = true;
        if (!mFound) RE_Inspector::inspectRep(rep);
        mCopies = saved;
    }
    uint64_t mCopies = 1;
    bool mFound = false;
};

static bool expandsTooFar(RE * re, const cc::Alphabet * lengthAlphabet, const RE_ModeOptions & opts) {
    if (MaxRepetitionExpansion == 0) return false;
    if (opts.atomicGroups) {
        // More than 2 copies, where there are fewer such repetitions on characters.
        auto expanded = [&](const cc::Alphabet * lengths, const cc::Alphabet * codeUnits) {
            QuietREPrinting quiet;
            ModeTransformation M(lengths, codeUnits);
            M.mAllowReversal = opts.reversal;
            RepetitionExpansions x(codeUnits, indexingAlphabetOf(lengths, codeUnits));
            x.mLimit = 2;
            x.gather(M.transform(re, opts.goal));
            return x.mExceeding.size();
        };
        const size_t n = expanded(lengthAlphabet, &cc::UTF8);
        if ((n > 0) && (expanded(&cc::Unicode, &cc::Unicode) < n)) return true;
    }
    LargeBoundFinder large;
    large.inspectRE(re);
    if (!large.mFound) return false;
    QuietREPrinting quiet;
    ModeTransformation M(lengthAlphabet, &cc::UTF8);
    M.mAllowReversal = opts.reversal;
    RepetitionExpansions x(&cc::UTF8, indexingAlphabetOf(lengthAlphabet, &cc::UTF8));
    x.gather(M.transform(re, opts.goal));
    return !x.mExceeding.empty();
}

static bool utf8IndexedStartsFailures(RE * re, const RE_ModeOptions & opts) {
    QuietREPrinting quiet;
    ModeTransformation M(&cc::Unicode, &cc::UTF8);
    M.mAllowReversal = opts.reversal;
    M.mAcceptStartsByReversal = false;
    M.mPartialSpans = false;
    return !M.failures(M.transform(re, opts.goal), opts.goal).empty();
}

static bool utf8IndexedSpanFailures(RE * re, const RE_ModeOptions & opts) {
    QuietREPrinting quiet;
    ModeTransformation M(&cc::Unicode, &cc::UTF8);
    M.mAllowReversal = opts.reversal;
    M.mPartialSpans = false;
    return !M.failures(M.transform(re, RE_Goal::MatchSpans), RE_Goal::MatchSpans).empty();
}

namespace {
std::vector<PreconditionFailure> forwardFailures(RE * re, const cc::Alphabet * lengthAlphabet,
                                                 const cc::Alphabet * codeUnitAlphabet) {
    ModeTransformation M(lengthAlphabet, codeUnitAlphabet);
    M.mAllowReversal = false;
    return M.failures(M.transform(re, RE_Goal::MatchEnds), RE_Goal::MatchEnds);
}
}

std::vector<PreconditionFailure> checkPreconditions(const PreparedRE & prepared, const cc::Alphabet * sourceEncoding) {
    bool byReversal = false;
    return modeFailures(prepared, sourceEncoding, byReversal);
}

namespace {
// The cost of the parts of a mode, in ms of CPU for 1 GB of text over those common to the
// modes: the mean over texts of ASCII, of 2-byte and of 3-byte characters, from
// QA/mode_perf.py (doc/re-modes.md §2.1).
struct ModeCostTable {
    unsigned shortAdvance;      // an indexed advance, of fewer than 64 positions
    unsigned longAdvance;       // and of 64 or more
    unsigned unicodeIndexing;   // filtering up to 2 streams of codes, and the results
    unsigned codeStream;        // each further stream of codes
    unsigned characterIndex;    // the index of the characters, which byte mode does without
    unsigned filteredRepetition;
    unsigned lookahead;         // UTF-8 indexed: a lookahead with a pipeline of its own
    unsigned characterShift;    // UTF-8 indexed, for spans: marks moved back a character
};
// A Xeon W-2102; an i7-7700 (not the AVX2 code of the Xeon, for which Unicode indexing costs
// less); both of these with PEXT and PDEP off; an M3.
const ModeCostTable CostsAVX512 = { 51, 250, 133, 25, 55, 245, 230,  46};
const ModeCostTable CostsAVX2   = { 47, 130, 200, 25, 50, 316, 440,  47};
const ModeCostTable CostsSSE2   = {450, 150, 360, 45, 80, 860, 840, 450};
const ModeCostTable CostsARM    = {200,  90, 100, 45, 145, 600, 620, 330};
}

static const ModeCostTable * modeCosts() {
    switch (re::ModeCosts) {
        case re::ModeCostsOf::AVX512: return &CostsAVX512;
        case re::ModeCostsOf::AVX2: return &CostsAVX2;
        case re::ModeCostsOf::SSE2: return &CostsSSE2;
        case re::ModeCostsOf::ARM: return &CostsARM;
        case re::ModeCostsOf::None: return nullptr;
        case re::ModeCostsOf::Host: break;
    }
#ifdef PARABIX_ARM_TARGET
    return &CostsARM;
#else
    // (As the IDISA builder is chosen: the indexed advances by PEXT and PDEP are of blocks
    // of 256 bits or more.)
    llvm::StringMap<bool> names = codegen::GetFeatureNames();
    codegen::ApplyCPUFeatureOptions(names);
    const codegen::FeatureSet features = codegen::MapFeatureNames(names);
    auto has = [&](codegen::Feature f) {return features.test(static_cast<size_t>(f));};
    if (!has(codegen::Feature::AVX2) || !has(codegen::Feature::AVX_BMI2) || (codegen::BlockSize < 256)) return &CostsSSE2;
    return (has(codegen::Feature::AVX512F) && (codegen::BlockSize >= 512)) ? &CostsAVX512 : &CostsAVX2;
#endif
}

namespace {
// What the code of an RE as transformed for a mode has of the items of a ModeCostTable.
struct ModeItems {
    IndexedAdvances advances;
    unsigned filtered = 0;
    unsigned lookaheads = 0;
    unsigned characterShifts = 0;
    // Spans, with the ends that they are found from.  (Not the kernels of the strategies
    // that are much the same in every mode.)  endsUsed: whether the ends of the matches of
    // the whole RE are used too: of a factored RE, the spans are found without them, and the
    // pipeline leaves out a kernel whose results are not used.
    void count(const SpanPlan & plan, const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet,
               bool endsUsed = true) {
        auto ends = [&](const EndsPlan & e) {
            if (e.compiled && mEnds.insert(e.compiled).second) count(e, codeUnitAlphabet, indexingAlphabet);
        };
        if (plan.strategy == SpanStrategy::LengthClasses) {
            if (plan.emptyClass) ends(plan.emptyEnds);
            for (const auto & c : plan.classes) {
                ends(c.second.second);
                if (indexingAlphabet && (re::grepOffset(c.second.first, true) > 0)) characterShifts++;
            }
            // (From the longest, one character at a time: see characterSpanMarks.)
            if (indexingAlphabet) characterShifts += static_cast<unsigned>(plan.classes.rbegin()->first) - 1;
        } else if (plan.strategy == SpanStrategy::External) {
            const Name * const n = cast<Name>(plan.re);
            if (n->getDefinition() && mSeen.insert(n->getFullName()).second) {
                ends(planEnds(n->getDefinition(), codeUnitAlphabet, indexingAlphabet));
            }
        } else if (endsUsed || (plan.strategy != SpanStrategy::Factored)) {
            ends(plan.ends);
        }
        for (const SpanPlan & part : plan.parts) count(part, codeUnitAlphabet, indexingAlphabet);
    }
    void count(const EndsPlan & plan, const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet) {
        // (Each lookahead once, though the plan has it in several REs.)
        const std::function<bool(const Name *)> ownPipeline = [&](const Name * n) {
            const std::string name = n->getFullName();
            for (const std::string & prefix : {UnicodeLookaheadPrefix, CodeUnitChainPrefix}) {
                if (name.compare(0, prefix.size(), prefix) == 0) {
                    if (mSeen.insert(name).second) lookaheads++;
                    return true;
                }
            }
            for (const std::string & prefix : {FilteredRepetitionPrefix, ReversedLookaheadPrefix, ForwardLookbehindPrefix}) {
                if (name.compare(0, prefix.size(), prefix) == 0) return true;
            }
            return !mSeen.insert(name).second;
        };
        auto add = [&](RE * re) {
            const IndexedAdvances a = indexedAdvances(re, codeUnitAlphabet, indexingAlphabet, ownPipeline);
            advances.shorter += a.shorter;
            advances.longer += a.longer;
        };
        add(plan.compiled);
        if (plan.rep) {
            filtered++;
            count(*plan.start, codeUnitAlphabet, indexingAlphabet);
            add(plan.step);
        }
    }
private:
    std::set<std::string> mSeen;
    std::set<RE *, MemoizerComparator> mEnds;
};
}

// The modes that can match an RE, with the cost of each, in the order of preference, where
// the mode is chosen by cost (RE_ModeOptions::modeByCost); otherwise none.  first: the first
// of them (see determineMode), which is the only one if it has nothing that another may save.
// Full Unicode indexing is one of them only with multiplexed codes, and where it is not the
// first, the costs not being known with the 21 bits.
static std::vector<ModeEstimate> estimateModes(RE * re, const RE_ModeOptions & opts, const RE_Mode & first) {
    std::vector<ModeEstimate> estimates;
    if (!opts.modeByCost || ((opts.goal != RE_Goal::MatchEnds) && (opts.goal != RE_Goal::MatchSpans)) ||
            opts.forceUnicodeIndexing || opts.unicodeIndexingOverride || opts.unicodeBasisOverride ||
            (first.indexAlphabet == &cc::Unicode) || hasCodeUnitCC(re)) {
        return estimates;
    }
    const ModeCostTable * const costs = modeCosts();
    if (costs == nullptr) return estimates;
    const bool byteFirst = (first.lengthAlphabet == &cc::UTF8);
    // Where spans are computed, the costs are of these and of the ends they are found from,
    // and the mode is chosen only among those with exact spans: where a client accepts
    // partial ones, what it shows is not to depend on the costs of a machine.
    const bool spans = opts.spansComputed || opts.partialSpans || (opts.goal == RE_Goal::MatchSpans);
    const RE_Goal goal = spans ? RE_Goal::MatchSpans : opts.goal;
    std::string notMultiplexed;
    for (const RE_ForcedMode m : {RE_ForcedMode::Byte, RE_ForcedMode::UTF8Indexed, RE_ForcedMode::UnicodeIndexed}) {
        if ((m == RE_ForcedMode::Byte) && !byteFirst) continue;
        unsigned streams = 0;
        if (m == RE_ForcedMode::UnicodeIndexed) {
            const auto * const mpx = multiplexedAlphabetOf(re, opts, false, notMultiplexed);
            if (mpx == nullptr) continue;
            streams = mpx->getMultiplexedCCs().size();
        }
        if (byteFirst && (m == RE_ForcedMode::UTF8Indexed)) {
            // (What rules it out where byte mode is ruled out too.)
            RE_ModeOptions indexed = opts;
            indexed.unicodeIndexingOverride = true;
            std::string notByteMode, notIndexedMode;
            if (determineMode(re, indexed, notByteMode, notIndexedMode).indexAlphabet != &cc::UTF8) continue;
        }
        const RE_Mode mode = modeOf(m);
        QuietREPrinting quiet;
        ModeTransformation M(mode.lengthAlphabet, mode.indexAlphabet);
        M.mAllowReversal = opts.reversal;
        RE * const transformed = M.transform(re, goal);
        const bool isFirst = estimates.empty();
        // (The preconditions of the first mode are reported, if they fail.)
        if ((!isFirst || spans) && !M.failures(transformed, goal).empty()) {
            if (isFirst) return estimates;
            continue;
        }
        const cc::Alphabet * const indexing = indexingAlphabetOf(mode.lengthAlphabet, mode.indexAlphabet);
        ModeItems items;
        if (spans) {
            // (Of spans alone, grep's -o uses nothing else; coloring writes the lines too.)
            const bool endsUsed = opts.partialSpans || (opts.goal == RE_Goal::MatchSpans);
            items.count(*M.mSpanPlan, mode.indexAlphabet, indexing, endsUsed);
        } else {
            items.count(planEnds(transformed, mode.indexAlphabet, indexing), mode.indexAlphabet, indexing);
        }
        ModeEstimate e{m, 0, ""};
        auto item = [&](unsigned n, unsigned cost, const std::string & what) {
            if (n == 0) return;
            e.cost += n * cost;
            e.items += (e.items.empty() ? "" : ", ") + (n == 1 ? what : std::to_string(n) + " " + what + "s");
        };
        item(items.advances.shorter, costs->shortAdvance, "indexed advance");
        item(items.advances.longer, costs->longAdvance, "long indexed advance");
        item(items.filtered, costs->filteredRepetition, "filtered repetition");
        item(items.lookaheads, costs->lookahead, "lookahead pipeline");
        item(items.characterShifts, costs->characterShift, "character shift");
        if (isFirst && e.items.empty()) return estimates;
        if (byteFirst && (m != RE_ForcedMode::Byte)) item(1, costs->characterIndex, "index of the characters");
        if (m == RE_ForcedMode::UnicodeIndexed) {
            e.cost += costs->unicodeIndexing + costs->codeStream * ((streams > 2) ? streams - 2 : 0);
            e.items = "indexing with codes of " + std::to_string(streams) + ((streams == 1) ? " stream" : " streams") +
                      (e.items.empty() ? "" : ", " + e.items);
        }
        estimates.push_back(std::move(e));
    }
    return estimates;
}

static std::string estimateText(const ModeEstimate & e) {
    return std::to_string(e.cost) + " ms/GB (" + e.items + ")";
}

std::vector<std::string> otherModes(const PreparedRE & prepared) {
    std::vector<std::string> modes;
    if (hasCodeUnitCC(prepared.re)) return modes;   // (octets: byte mode only)
    const RE_ModeOptions & opts = prepared.options;
    const bool chosen = (opts.forcedMode == RE_ForcedMode::Auto) || opts.forceUnicodeIndexing;
    std::string notByteMode, notIndexedMode;
    std::vector<ModeEstimate> estimates;
    if (chosen) {
        const RE_Mode first = determineMode(prepared.re, opts, notByteMode, notIndexedMode);
        if (opts.forcedMode == RE_ForcedMode::Auto) estimates = estimateModes(prepared.re, opts, first);
    }
    const ModeEstimate * const best = cheapest(estimates);
    for (const RE_ForcedMode m : {RE_ForcedMode::Byte, RE_ForcedMode::UTF8Indexed, RE_ForcedMode::UnicodeIndexed}) {
        const RE_Mode mode = modeOf(m);
        if ((mode.lengthAlphabet == prepared.mode.lengthAlphabet) && (mode.indexAlphabet == prepared.mode.indexAlphabet)) continue;
        RE_Plan named;
        named.lengthAlphabet = mode.lengthAlphabet;
        named.codeUnitAlphabet = mode.indexAlphabet;
        std::string why = (m == RE_ForcedMode::Byte) ? notByteMode : (m == RE_ForcedMode::UTF8Indexed) ? notIndexedMode : "";
        if (why.empty()) {
            RE_Plan used;
            used.lengthAlphabet = prepared.mode.lengthAlphabet;
            used.codeUnitAlphabet = prepared.mode.indexAlphabet;
            why = chosen ? "the " + used.modeName() + " mode comes first" : "another mode is given";
            for (const ModeEstimate & e : estimates) {
                if (e.mode == m) why = "it is estimated to cost " + estimateText(e) + ", the mode used " + estimateText(*best);
            }
        }
        PreparedRE given = prepared;
        given.mode = mode;
        given.options.forcedMode = m;
        auto failures = checkPreconditions(given, &cc::UTF8);
        if (failures.empty() && opts.spansComputed && !opts.partialSpans && (opts.goal == RE_Goal::MatchEnds)) {
            // (Exact spans, as icgrep requires for -o.)
            given.options.goal = RE_Goal::MatchSpans;
            failures = checkPreconditions(given, &cc::UTF8);
        }
        const std::string option = std::string("--re-mode=") + forcedModeName(m);
        if (failures.empty()) {
            why += "; possible with " + option;
        } else {
            std::string reason = failures.front().reason;
            if (reason.compare(0, option.size(), option) == 0) reason = reason.substr(option.size() + 2);
            why += (reason == why) ? "; not possible" : "; not possible: " + reason;
        }
        modes.push_back(named.modeName() + ": " + why);
    }
    return modes;
}

//  (As modeFailures, keeping the RE as transformed.)
RE_Plan planRE(const PreparedRE & prepared, const cc::Alphabet * sourceEncoding) {
    if (const auto * mpx = dyn_cast_or_null<cc::MultiplexedAlphabet>(sourceEncoding)) {
        sourceEncoding = mpx->getSourceAlphabet();
        if (cc::isCharacterAlphabet(sourceEncoding)) sourceEncoding = &cc::Unicode;
    }
    RE_Plan plan;
    plan.lengthAlphabet = &cc::Unicode;
    plan.codeUnitAlphabet = &cc::Unicode;
    plan.clusters = prepared.clusters != nullptr;
    if (prepared.mode.indexAlphabet == &cc::ClusterUnits) plan.codeUnitAlphabet = &cc::ClusterUnits;
    if ((sourceEncoding != &cc::Unicode) && (prepared.mode.indexAlphabet == &cc::UTF8)) {
        plan.lengthAlphabet = prepared.mode.lengthAlphabet;
        plan.codeUnitAlphabet = &cc::UTF8;
    }
    plan.failures = preliminaryFailures(prepared);
    if (!plan.failures.empty()) {
        plan.compiled = prepared.re;
        plan.startsByReversal = false;
        plan.matchOffset = 0;
        return plan;
    }
    QuietREPrinting quiet;
    ModeTransformation M(plan.lengthAlphabet, plan.codeUnitAlphabet);
    M.mAllowReversal = prepared.options.reversal;
    M.mPartialSpans = prepared.options.partialSpans;
    plan.compiled = M.transform(prepared.re, prepared.options.goal);
    plan.failures = M.failures(plan.compiled, prepared.options.goal);
    plan.startsByReversal = M.mStartsByReversal;
    plan.decisions = {modeDecision(plan.lengthAlphabet, plan.codeUnitAlphabet, prepared.options.goal,
                                   prepared.clusters, prepared.notClusters, prepared.notClusterUnits)};
    plan.decisions.insert(plan.decisions.end(), M.mDecisions.begin(), M.mDecisions.end());
    // (The marks of an RE kernel, see RE_Kernel::makeOutputBindings: with an
    // index stream in an indexed mode.)
    const bool indexed = cc::isIndexed(plan.lengthAlphabet, plan.codeUnitAlphabet);
    plan.matchOffset = re::grepOffset(plan.compiled, indexed);
    return plan;
}

std::string RE_Plan::modeName() const {
    if (codeUnitAlphabet == &cc::ClusterUnits) return "Unicode, with an index of the grapheme clusters";
    if (clusters) return "grapheme cluster indexed";
    if (codeUnitAlphabet == &cc::Unicode) return "Unicode indexed";
    return (lengthAlphabet == &cc::UTF8) ? "byte" : "UTF-8 indexed";
}

std::string preconditionReport(const std::vector<PreconditionFailure> & failures) {
    std::string report;
    for (const PreconditionFailure & f : failures) {
        report += std::string(goalName(f.goal)) + ": " + f.reason + ": " + Printer_RE::PrintRE(f.construct) + "\n";
    }
    return report;
}

//
// Search and replace.
//
namespace {

// The matches selected from the left without overlap, given the starts and
// the ends (last positions) of the matches, where no match ends within
// another (re::matchEndsUnique): overlapping matches then end at the same
// position, and a start is selected unless it is within the match of an
// earlier start.  Selected: the selected starts; Covered: the positions of the
// selected matches; Keep: the positions not covered, less those of Drop.
class LeftmostMatchSelection final : public pablo::PabloKernel {
public:
    LeftmostMatchSelection(LLVMTypeSystemInterface & ts, StreamSet * Starts, StreamSet * Ends, StreamSet * Drop,
                           StreamSet * Selected, StreamSet * Covered, StreamSet * Keep)
    : PabloKernel(ts, std::string("LeftmostMatchSelection") + (Drop ? "_drop" : ""),
                  [&] {
                      Bindings inputs{Binding{"Starts", Starts}, Binding{"Ends", Ends}};
                      if (Drop) inputs.emplace_back("Drop", Drop);
                      return inputs;
                  }(),
                  {Binding{"Selected", Selected}, Binding{"Covered", Covered}, Binding{"Keep", Keep}}),
      mHasDrop(Drop != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const S = getInputStreamSet("Starts")[0];
        PabloAST * const E = getInputStreamSet("Ends")[0];
        PabloAST * const notE = pb.createNot(E);
        // The positions from marks M through the next end: the next end of each
        // mark is the end of its match.  (MatchStar over the positions other
        // than ends stops at the next end, which it includes.)
        auto through = [&](PabloAST * M) {
            return pb.createOr(pb.createAnd(M, E), pb.createMatchStar(pb.createAnd(M, notE), notE));
        };
        PabloAST * const inside = through(pb.createAdvance(pb.createAnd(S, notE), 1));
        PabloAST * const selected = pb.createAnd(S, pb.createNot(inside), "selected");
        PabloAST * const covered = through(selected);
        PabloAST * keep = pb.createNot(covered);
        if (mHasDrop) keep = pb.createAnd(keep, pb.createNot(getInputStreamSet("Drop")[0]));
        writeOutputStreamSet("Selected", std::vector<PabloAST *>{selected});
        writeOutputStreamSet("Covered", std::vector<PabloAST *>{covered});
        writeOutputStreamSet("Keep", std::vector<PabloAST *>{pb.createInFile(keep)});
    }
private:
    const bool mHasDrop;
};

// The bixnum of a constant count at the marked positions (zero elsewhere).
class ConstantCount final : public pablo::PabloKernel {
public:
    ConstantCount(LLVMTypeSystemInterface & ts, StreamSet * Marks, unsigned count, StreamSet * Counts)
    : PabloKernel(ts, "ConstantCount" + std::to_string(count) + "_" + std::to_string(Counts->getNumElements()),
                  {Binding{"Marks", Marks}}, {Binding{"Counts", Counts}}),
      mCount(count), mBits(Counts->getNumElements()) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const marks = getInputStreamSet("Marks")[0];
        std::vector<PabloAST *> counts;
        for (unsigned j = 0; j < mBits; j++) {
            counts.push_back(((mCount >> j) & 1) ? marks : pb.createZeroes());
        }
        writeOutputStreamSet("Counts", counts);
    }
private:
    const unsigned mCount;
    const unsigned mBits;
};

std::string walkStepsSignature(const std::vector<re::CaptureWalk::Step> & steps) {
    std::string s;
    for (const re::CaptureWalk::Step & step : steps) {
        if (step.run) {
            s += "r[";
            for (const auto & r : *step.run) s += std::to_string(r.first) + "-" + std::to_string(r.second) + ",";
            s += "]";
        } else {
            s += "a" + std::to_string(step.length);
        }
    }
    return s;
}

std::string captureWalkSignature(const re::CaptureWalk & walk) {
    std::string s = walkStepsSignature(walk.steps);
    auto boundary = [&](const re::CaptureWalk::Boundary & b) {
        s += (b.fromEnd ? "b" : b.backward ? "w" : "f") + std::to_string(b.at);
    };
    for (const re::CaptureWalk::CaptureBoundaries & c : walk.captures) {
        s += "|";
        boundary(c.start);
        boundary(c.follow);
    }
    return s;
}

unsigned captureWalkLookahead(const re::CaptureWalk & walk) {
    unsigned la = 1;
    for (const re::CaptureWalk::CaptureBoundaries & c : walk.captures) {
        if (c.start.fromEnd) la = std::max(la, c.start.at);
        if (c.follow.fromEnd) la = std::max(la, c.follow.at);
    }
    return la;
}

// The class of each run of the walk back from the ends of the selected matches
// (see re::CaptureWalk::backSteps), over Unicode code units (Basis).
class BackwardWalkClasses final : public pablo::PabloKernel {
public:
    BackwardWalkClasses(LLVMTypeSystemInterface & ts, const re::CaptureWalk & walk, StreamSet * Basis, StreamSet * Classes)
    : PabloKernel(ts, "BackwardWalkClasses_" + std::to_string(Basis->getNumElements()) + "_" +
                      getStringHash(walkStepsSignature(walk.backSteps)),
                  {Binding{"Basis", Basis}}, {Binding{"Classes", Classes}}),
      mSteps(walk.backSteps) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        cc::Parabix_CC_Compiler_Builder ccc(getInputStreamSet("Basis"));
        std::vector<PabloAST *> classes;
        for (const re::CaptureWalk::Step & step : mSteps) {
            if (step.run) classes.push_back(ccc.compileCC(step.run, pb));
        }
        writeOutputStreamSet("Classes", classes);
    }
private:
    const std::vector<re::CaptureWalk::Step> mSteps;
};

// A part of the walk back from the ends of the selected matches (see
// RE_PipelineBuilder::backwardWalk): steps of fixed lengths, up to a run of a
// class or the end of the walk.  The cursor of each match is at first at A and
// B (the ends of the matches, and the positions covered by the selected ones),
// or, after a run, at A or B (the cursors moved over it, and those not in it).
// Cursors: the cursor before the steps and after each.  Then, with a run of
// the class of stream run of Classes: the cursors on the class (Moved), those
// not on it (Stay), and the index along which the former are shifted back to
// the character before the run: the positions not of the class, and the
// cursors.  (There is such a character in the match, not of the class, as the
// run is maximal and the items before it are not nullable; and the match has no
// other cursor, so it is the index position before that of the cursor.)
class BackwardWalkPart final : public pablo::PabloKernel {
public:
    BackwardWalkPart(LLVMTypeSystemInterface & ts, bool first, const std::vector<unsigned> & lengths,
                     StreamSet * A, StreamSet * B, StreamSet * Cursors)
    : PabloKernel(ts, name(first, lengths),
                  {Binding{"A", A, FixedRate(1), LookAhead(total(lengths))},
                   Binding{"B", B, FixedRate(1), LookAhead(total(lengths))}},
                  {Binding{"Cursors", Cursors}}),
      mFirst(first), mLengths(lengths) {}
    BackwardWalkPart(LLVMTypeSystemInterface & ts, bool first, const std::vector<unsigned> & lengths,
                     StreamSet * A, StreamSet * B, StreamSet * Cursors, unsigned run, StreamSet * Classes,
                     StreamSet * Index, StreamSet * Moved, StreamSet * Stay)
    : PabloKernel(ts, name(first, lengths) + "_r" + std::to_string(run) + "of" + std::to_string(Classes->getNumElements()),
                  {Binding{"A", A, FixedRate(1), LookAhead(total(lengths))},
                   Binding{"B", B, FixedRate(1), LookAhead(total(lengths))},
                   Binding{"Classes", Classes}},
                  {Binding{"Cursors", Cursors}, Binding{"Index", Index}, Binding{"Moved", Moved}, Binding{"Stay", Stay}}),
      mFirst(first), mLengths(lengths), mHasRun(true), mRun(run) {}
protected:
    static unsigned total(const std::vector<unsigned> & lengths) {
        unsigned n = 0;
        for (const unsigned l : lengths) n += l;
        return n;
    }
    static std::string name(bool first, const std::vector<unsigned> & lengths) {
        std::string s = first ? "BackwardWalkPart_first" : "BackwardWalkPart";
        for (const unsigned l : lengths) s += "_" + std::to_string(l);
        return s;
    }
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const A = getInputStreamSet("A")[0];
        PabloAST * const B = getInputStreamSet("B")[0];
        auto cursorAt = [&](unsigned back) -> PabloAST * {
            PabloAST * const a = back ? pb.createLookahead(A, back) : A;
            PabloAST * const b = back ? pb.createLookahead(B, back) : B;
            return mFirst ? pb.createAnd(a, b) : pb.createOr(a, b);
        };
        unsigned back = 0;
        std::vector<PabloAST *> cursors{cursorAt(0)};
        for (const unsigned l : mLengths) {
            back += l;
            cursors.push_back(cursorAt(back));
        }
        writeOutputStreamSet("Cursors", cursors);
        if (mHasRun) {
            PabloAST * const X = getInputStreamSet("Classes")[mRun];
            PabloAST * const cursor = cursors.back();
            PabloAST * const notX = pb.createNot(X);
            writeOutputStreamSet("Index", std::vector<PabloAST *>{pb.createOr(notX, cursor)});
            writeOutputStreamSet("Moved", std::vector<PabloAST *>{pb.createAnd(cursor, X)});
            writeOutputStreamSet("Stay", std::vector<PabloAST *>{pb.createAnd(cursor, notX)});
        }
    }
private:
    const bool mFirst;
    const std::vector<unsigned> mLengths;
    const bool mHasRun = false;
    const unsigned mRun = 0;
};

// The characters of UTF-8 code units (Basis), at their first code units
// (Firsts: the code units other than continuation bytes), and the ends of
// matches (at the last code units of their last characters) moved to the
// first code units of those characters (EndFirsts).
class UTF8CharacterView final : public pablo::PabloKernel {
public:
    UTF8CharacterView(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * Ends, StreamSet * Firsts,
                      StreamSet * EndFirsts)
    : PabloKernel(ts, "UTF8CharacterView",
                  {Binding{"Basis", Basis, FixedRate(1), LookAhead(3)}, Binding{"Ends", Ends, FixedRate(1), LookAhead(3)}},
                  {Binding{"Firsts", Firsts}, Binding{"EndFirsts", EndFirsts}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> basis = getInputStreamSet("Basis");
        PabloAST * const ends = getInputStreamSet("Ends")[0];
        PabloAST * const firsts = pb.createNot(pb.createAnd(basis[7], pb.createNot(basis[6])));
        PabloAST * result = pb.createAnd(firsts, ends);
        PabloAST * within = firsts;
        for (unsigned k = 1; k <= 3; k++) {
            within = pb.createAnd(within, pb.createAnd(pb.createLookahead(basis[7], k), pb.createNot(pb.createLookahead(basis[6], k))));
            result = pb.createOr(result, pb.createAnd(within, pb.createLookahead(ends, k)));
        }
        writeOutputStreamSet("Firsts", std::vector<PabloAST *>{firsts});
        writeOutputStreamSet("EndFirsts", std::vector<PabloAST *>{result});
    }
};

// The boundaries of captures in the selected matches (see re::CaptureWalk),
// over Unicode code units (Basis): for each capture, its start and its follow
// (Marks, two streams per capture).  Starts: the selected starts; Ends: the
// ends of the matches, of which those of the selected ones are Covered;
// Backward: the cursors of the walk back (see RE_PipelineBuilder::
// backwardWalk), at the characters before the boundaries, if the walk has
// backward boundaries.
// With classes, Basis is instead the class of each run of the walk's steps,
// in order (on UTF-8 code units, at the characters: see RE_PipelineBuilder::
// captureBoundaries).
class CaptureBoundaries final : public pablo::PabloKernel {
public:
    CaptureBoundaries(LLVMTypeSystemInterface & ts, const re::CaptureWalk & walk, StreamSet * Basis,
                      StreamSet * Starts, StreamSet * Ends, StreamSet * Covered, StreamSet * Backward,
                      StreamSet * Marks, bool classes = false)
    : PabloKernel(ts, std::string(classes ? "CaptureBoundariesC_" : "CaptureBoundaries_") +
                      std::to_string(Basis->getNumElements()) + "_" + getStringHash(captureWalkSignature(walk)),
                  [&] {
                      Bindings inputs{Binding{"Basis", Basis}, Binding{"Starts", Starts},
                                      Binding{"Ends", Ends, FixedRate(1), LookAhead(captureWalkLookahead(walk))},
                                      Binding{"Covered", Covered, FixedRate(1), LookAhead(captureWalkLookahead(walk))}};
                      if (Backward) inputs.emplace_back("Backward", Backward);
                      return inputs;
                  }(),
                  {Binding{"Marks", Marks}}),
      mWalk(walk), mHasBackward(Backward != nullptr), mClasses(classes) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> basis = getInputStreamSet("Basis");
        cc::Parabix_CC_Compiler_Builder ccc(basis);
        PabloAST * const ends = getInputStreamSet("Ends")[0];
        PabloAST * const covered = getInputStreamSet("Covered")[0];
        // The cursor after each step of the walk from the starts.
        std::vector<PabloAST *> at{getInputStreamSet("Starts")[0]};
        unsigned run = 0;
        for (const re::CaptureWalk::Step & step : mWalk.steps) {
            if (step.run) {
                PabloAST * const cls = mClasses ? basis[run++] : ccc.compileCC(step.run, pb);
                at.push_back(pb.createScanThru(at.back(), pb.createAnd(cls, covered)));
            } else {
                at.push_back(pb.createAdvance(at.back(), step.length));
            }
        }
        // Back from the follows of the selected matches (the positions after
        // their ends).
        std::vector<PabloAST *> backward;
        if (mHasBackward) backward = getInputStreamSet("Backward");
        auto boundary = [&](const re::CaptureWalk::Boundary & b) -> PabloAST * {
            if (b.backward) return pb.createAdvance(backward[b.at], 1);
            if (!b.fromEnd) return at[b.at];
            if (b.at == 0) return pb.createAdvance(pb.createAnd(ends, covered), 1);
            if (b.at == 1) return pb.createAnd(ends, covered);
            return pb.createAnd(pb.createLookahead(ends, b.at - 1), pb.createLookahead(covered, b.at - 1));
        };
        std::vector<PabloAST *> marks;
        for (const re::CaptureWalk::CaptureBoundaries & c : mWalk.captures) {
            marks.push_back(boundary(c.start));
            marks.push_back(boundary(c.follow));
        }
        writeOutputStreamSet("Marks", marks);
    }
private:
    const re::CaptureWalk mWalk;
    const bool mHasBackward;
    const bool mClasses;
};

// The positions from the start S of a capture to the position before its
// follow F, given the starts and the follows of the capture in all the
// selected matches.  A position marked by both is either an empty capture or
// the follow of the capture of a match and the start of the capture of the
// next (adjacent) match, which is then within a capture: from a start that is
// not a follow, the captures extend through the positions other than the
// follows that are not starts.  (Both cases at one position would make the
// search pattern nullable: an empty capture at the start of a match, after a
// capture ending at the follow of the previous match.)
PabloAST * captureCoverage(PabloBuilder & pb, PabloAST * S, PabloAST * F) {
    PabloAST * const open = pb.createAnd(S, pb.createNot(F));
    PabloAST * const notClose = pb.createNot(pb.createAnd(F, pb.createNot(S)));
    return pb.createAnd(pb.createMatchStar(open, notClose), notClose);
}

// The starts, coverage and follows of captures, given their starts and
// follows (CaptureBoundaries).
class CaptureSpans final : public pablo::PabloKernel {
public:
    CaptureSpans(LLVMTypeSystemInterface & ts, StreamSet * Marks, StreamSet * Spans)
    : PabloKernel(ts, "CaptureSpans" + std::to_string(Marks->getNumElements()),
                  {Binding{"Marks", Marks}}, {Binding{"Spans", Spans}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> marks = getInputStreamSet("Marks");
        std::vector<PabloAST *> spans;
        for (unsigned j = 0; j + 1 < marks.size(); j += 2) {
            spans.push_back(marks[j]);
            spans.push_back(captureCoverage(pb, marks[j], marks[j + 1]));
            spans.push_back(marks[j + 1]);
        }
        writeOutputStreamSet("Spans", spans);
    }
};

// A rotation of a capture moved back (see ReferencePlan).  The capture moved
// is carried back either as the basis bits of its text, or, if the characters
// at each of its positions are of a small set (chars: the characters of each
// position, in order), multiplexed: as the bits of the index of its character
// in the set of its position (bits streams, as many as the largest set
// needs; none if each set has one character).
struct Rotation {
    unsigned moved;                     // the reference moved
    unsigned destination;               // the reference before which it is moved
    unsigned length;
    unsigned advance;                   // the positions F is shifted forward before it is shifted back
    std::vector<unsigned> shifted;      // the references of the captures rotated forward
    std::vector<std::vector<UCD::codepoint_t>> chars;   // empty: the basis is carried
    unsigned bits = 0;
    //  A region move (as xlit's MoveRegions): the capture moved of any length,
    //  by moving the region from the start of the destination to the start
    //  of the capture moved (of at most MaxMovedRegion positions) after it
    //  (see RE_PipelineBuilder::moveRegion); length and advance unused.
    bool region = false;
    bool multiplexed() const {return !chars.empty();}
    std::string signature() const {
        std::string s = std::to_string(destination) + "_" + std::to_string(moved) + "_" + std::to_string(length) + "_" +
                        std::to_string(advance) + (region ? "_r" : "") + "_";
        for (unsigned x : shifted) s += std::to_string(x) + ",";
        if (multiplexed()) {
            std::string c;
            for (const auto & p : chars) {
                for (const UCD::codepoint_t cp : p) c += std::to_string(cp) + ",";
                c += "|";
            }
            s += "_m" + std::to_string(bits) + "_" + c;
        }
        return s;
    }
};

// The largest number of characters of a position of a capture carried
// multiplexed (decoded one by one at its destination).
constexpr size_t MaxMultiplexedChars = 64;

// The rotation of a capture moved back in each selected match: the capture
// moved (F: from the start of capture Moved to its follow, of Length
// characters) goes before the positions S from the start of capture
// Destination to the start of the capture moved, which go forward by Length.
// F is shifted forward by Advance positions (A), then back by Length
// positions of an index, the positions not in S shifted forward by A
// (IndexedShiftBack, applied Length times, to all the streams carried at
// once): it lands Length - A positions before S, and is shifted forward by
// Length - A, as S is by Length.  The positions F passes through are in the
// text: the A - 1 positions after F are in the match, or its follow, and the
// Length - A positions before S in the match (see planReferences).
//
// RotationPrepare: the index (Index) and the streams carried (Carried: the
// text of F, or its multiplexed codes); Marks: the starts and follows of the
// captures (two streams per capture).
class RotationPrepare final : public pablo::PabloKernel {
public:
    RotationPrepare(LLVMTypeSystemInterface & ts, const Rotation & r,
                    StreamSet * Marks, StreamSet * Text, StreamSet * Index, StreamSet * Carried)
    : PabloKernel(ts, "RotationPrepare" + std::to_string(Marks->getNumElements()) + "_" +
                      std::to_string(Text->getNumElements()) + "_" + getStringHash(r.signature()),
                  {Binding{"Marks", Marks}, Binding{"Text", Text}},
                  [&] {
                      Bindings outputs{Binding{"Index", Index}};
                      if (Carried) outputs.emplace_back("Carried", Carried);
                      return outputs;
                  }()),
      mRotation(r), mCarried(Carried != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> marks = getInputStreamSet("Marks");
        const std::vector<PabloAST *> text = getInputStreamSet("Text");
        const unsigned d = mRotation.destination, m = mRotation.moved;
        const unsigned A = mRotation.advance;
        auto ahead = [&](PabloAST * x) {return (A == 0) ? x : pb.createAdvance(x, A);};
        PabloAST * const S = captureCoverage(pb, marks[2 * d], marks[2 * m]);
        writeOutputStreamSet("Index", std::vector<PabloAST *>{pb.createInFile(pb.createNot(ahead(S)))});
        if (!mCarried) return;
        std::vector<PabloAST *> carried;
        if (!mRotation.multiplexed()) {
            PabloAST * const F = captureCoverage(pb, marks[2 * m], marks[2 * m + 1]);
            for (PabloAST * t : text) carried.push_back(ahead(pb.createAnd(t, F)));
        } else {
            // The code of the character at position i of F: its index in chars[i].
            cc::Parabix_CC_Compiler_Builder ccc(text);
            carried.assign(mRotation.bits, pb.createZeroes());
            PabloAST * at = marks[2 * m];
            for (size_t i = 0; i < mRotation.chars.size(); i++) {
                if (i > 0) at = pb.createAdvance(at, 1);
                const std::vector<UCD::codepoint_t> & set = mRotation.chars[i];
                for (unsigned j = 0; j < mRotation.bits; j++) {
                    UCD::UnicodeSet withBit;
                    for (size_t k = 0; k < set.size(); k++) if ((k >> j) & 1) withBit.insert(set[k]);
                    if (withBit.empty()) continue;
                    PabloAST * const chars = ccc.compileCC(makeCC(std::move(withBit), &cc::Unicode), pb);
                    carried[j] = pb.createOr(carried[j], pb.createAnd(at, chars));
                }
            }
            for (PabloAST *& x : carried) x = ahead(x);
        }
        writeOutputStreamSet("Carried", carried);
    }
private:
    const Rotation mRotation;
    const bool mCarried;
};

// RotationMerge: the text rotated (Rotated), given the streams carried back
// (Back), and the marks of the captures after the rotation (RotatedMarks):
// those of the captures in S (the destination and the captures shifted) go
// forward by Length, and the capture moved takes the place of the start of S.
// Multiplexed, the characters of the capture moved are decoded from their
// codes at its new positions.
class RotationMerge final : public pablo::PabloKernel {
public:
    RotationMerge(LLVMTypeSystemInterface & ts, const Rotation & r, StreamSet * Marks, StreamSet * Text,
                  StreamSet * Back, StreamSet * Rotated, StreamSet * RotatedMarks)
    : PabloKernel(ts, "RotationMerge" + std::to_string(Marks->getNumElements()) + "_" +
                      std::to_string(Text->getNumElements()) + "_" + getStringHash(r.signature()),
                  [&] {
                      Bindings inputs{Binding{"Marks", Marks}, Binding{"Text", Text}};
                      if (Back) inputs.emplace_back("Back", Back);
                      return inputs;
                  }(),
                  {Binding{"Rotated", Rotated}, Binding{"RotatedMarks", RotatedMarks}}),
      mRotation(r), mBack(Back != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> marks = getInputStreamSet("Marks");
        const std::vector<PabloAST *> text = getInputStreamSet("Text");
        std::vector<PabloAST *> back;
        if (mBack) back = getInputStreamSet("Back");
        const unsigned d = mRotation.destination, m = mRotation.moved, L = mRotation.length;
        auto forward = [&](PabloAST * x) {return (L == 0) ? x : pb.createAdvance(x, L);};
        // (F, carried back, the rest of the way.)
        const unsigned rest = L - mRotation.advance;
        auto rejoin = [&](PabloAST * x) {return (rest == 0) ? x : pb.createAdvance(x, rest);};
        PabloAST * const S = captureCoverage(pb, marks[2 * d], marks[2 * m]);
        PabloAST * const F = captureCoverage(pb, marks[2 * m], marks[2 * m + 1]);
        PabloAST * const unchanged = pb.createNot(pb.createOr(S, F));
        std::vector<PabloAST *> rotated;
        for (size_t b = 0; b < text.size(); b++) {
            PabloAST * r = pb.createOr(pb.createAnd(text[b], unchanged), forward(pb.createAnd(text[b], S)));
            if (!mRotation.multiplexed()) r = pb.createOr(r, rejoin(back[b]));
            rotated.push_back(r);
        }
        if (mRotation.multiplexed()) {
            // The codes at the new positions of the capture moved (from the
            // start of S), decoded.
            std::vector<PabloAST *> code;
            for (PabloAST * x : back) code.push_back(rejoin(x));
            PabloAST * at = marks[2 * d];
            for (size_t i = 0; i < mRotation.chars.size(); i++) {
                if (i > 0) at = pb.createAdvance(at, 1);
                const std::vector<UCD::codepoint_t> & set = mRotation.chars[i];
                for (size_t k = 0; k < set.size(); k++) {
                    PabloAST * hit = at;
                    for (unsigned j = 0; j < mRotation.bits; j++) {
                        hit = pb.createAnd(hit, ((k >> j) & 1) ? code[j] : pb.createNot(code[j]));
                    }
                    for (size_t b = 0; b < rotated.size(); b++) {
                        if ((set[k] >> b) & 1) rotated[b] = pb.createOr(rotated[b], hit);
                    }
                }
            }
        }
        std::vector<PabloAST *> newMarks(marks);
        for (unsigned x : mRotation.shifted) {
            newMarks[2 * x] = forward(marks[2 * x]);
            newMarks[2 * x + 1] = forward(marks[2 * x + 1]);
        }
        newMarks[2 * m] = marks[2 * d];
        newMarks[2 * m + 1] = forward(marks[2 * d]);
        writeOutputStreamSet("Rotated", rotated);
        writeOutputStreamSet("RotatedMarks", newMarks);
    }
private:
    const Rotation mRotation;
    const bool mBack;
};

// A region move (Rotation::region, as xlit's MoveRegions): given the
// starts and follows of the captures (Marks), the region from the start of
// the destination up to the start of the capture moved (X), the capture moved
// (J, from its start, JStart, to its last position, JEnd), and the starts and
// coverage of the captures that move (those shifted and the capture moved, in
// that order: Data, two streams each).
class RegionMovePrepare final : public pablo::PabloKernel {
public:
    RegionMovePrepare(LLVMTypeSystemInterface & ts, const Rotation & r, StreamSet * Marks,
                      StreamSet * X, StreamSet * JStart, StreamSet * J, StreamSet * JEnd, StreamSet * Data)
    : PabloKernel(ts, "RegionMovePrepare" + std::to_string(Marks->getNumElements()) + "_" + r.signature(),
                  {Binding{"Marks", Marks, FixedRate(1), LookAhead(1)}},
                  {Binding{"X", X}, Binding{"JStart", JStart}, Binding{"J", J}, Binding{"JEnd", JEnd}, Binding{"Data", Data}}),
      mRotation(r) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> marks = getInputStreamSet("Marks");
        const unsigned d = mRotation.destination, m = mRotation.moved;
        PabloAST * const jStart = marks[2 * m];
        PabloAST * const x = pb.createIntrinsicCall(pablo::Intrinsic::SpanUpTo, {marks[2 * d], jStart});
        PabloAST * const j = captureCoverage(pb, jStart, marks[2 * m + 1]);
        PabloAST * const jEnd = pb.createAnd(j, pb.createLookahead(marks[2 * m + 1], 1));
        std::vector<PabloAST *> data;
        std::vector<unsigned> moving(mRotation.shifted);
        moving.push_back(m);
        for (unsigned c : moving) {
            data.push_back(marks[2 * c]);
            data.push_back(captureCoverage(pb, marks[2 * c], marks[2 * c + 1]));
        }
        writeOutputStreamSet("X", std::vector<PabloAST *>{x});
        writeOutputStreamSet("JStart", std::vector<PabloAST *>{jStart});
        writeOutputStreamSet("J", std::vector<PabloAST *>{j});
        writeOutputStreamSet("JEnd", std::vector<PabloAST *>{jEnd});
        writeOutputStreamSet("Data", data);
    }
private:
    const Rotation mRotation;
};

// The number of positions of each region X (given its run index, Index) at
// the last position of the capture J after it (as xlit's MoveCounts).
class RegionMoveCounts final : public pablo::PabloKernel {
public:
    RegionMoveCounts(LLVMTypeSystemInterface & ts, StreamSet * X, StreamSet * Index, StreamSet * JStart, StreamSet * J,
                     StreamSet * JEnd, StreamSet * Counts)
    : PabloKernel(ts, "RegionMoveCounts" + std::to_string(Index->getNumElements()),
                  {Binding{"X", X}, Binding{"Index", Index}, Binding{"JStart", JStart, FixedRate(1), LookAhead(1)},
                   Binding{"J", J}, Binding{"JEnd", JEnd}},
                  {Binding{"Counts", Counts}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        BixNumCompiler bnc(pb);
        PabloAST * const x = getInputStreamSet("X")[0];
        PabloAST * const j = getInputStreamSet("J")[0];
        PabloAST * const jEnd = getInputStreamSet("JEnd")[0];
        PabloAST * const xLast = pb.createAnd(x, pb.createLookahead(getInputStreamSet("JStart")[0], 1));
        const BixNum index = getInputStreamSet("Index");
        // The length of the region at its last position, carried through J.
        BixNum length = bnc.AddModular(bnc.ZeroExtend(index, index.size() + 1), 1);
        std::vector<PabloAST *> counts;
        for (unsigned b = 0; b < length.size(); b++) {
            PabloAST * const bit = pb.createAnd(length[b], xLast);
            counts.push_back(pb.createAnd(pb.createMatchStar(pb.createAdvance(bit, 1), j), jEnd));
        }
        writeOutputStreamSet("Counts", counts);
    }
};

// The marks of the captures after a region move: those that moved (their
// starts and coverage moved with the text, Data, see RegionMovePrepare), with
// follows after their coverage (or at a start of the same capture, in the
// next match), and the others as they were.
class RegionMoveMarks final : public pablo::PabloKernel {
public:
    RegionMoveMarks(LLVMTypeSystemInterface & ts, const Rotation & r, StreamSet * Marks, StreamSet * Data, StreamSet * Moved)
    : PabloKernel(ts, "RegionMoveMarks" + std::to_string(Marks->getNumElements()) + "_" + r.signature(),
                  {Binding{"Marks", Marks}, Binding{"Data", Data}}, {Binding{"Moved", Moved}}),
      mRotation(r) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> marks = getInputStreamSet("Marks");
        const std::vector<PabloAST *> data = getInputStreamSet("Data");
        std::vector<unsigned> moving(mRotation.shifted);
        moving.push_back(mRotation.moved);
        for (unsigned k = 0; k < moving.size(); k++) {
            PabloAST * const start = data[2 * k];
            PabloAST * const covered = data[2 * k + 1];
            PabloAST * const after = pb.createAdvance(covered, 1);
            marks[2 * moving[k]] = start;
            marks[2 * moving[k] + 1] = pb.createAnd(after, pb.createOr(pb.createNot(covered), start));
        }
        writeOutputStreamSet("Moved", marks);
    }
private:
    const Rotation mRotation;
};

// A literal piece of a replacement, inserted before an anchor of a match: its
// start, its follow (the position after its last code unit), or the start of
// a capture, possibly only where that is (or is not) the follow of the match.
struct ReplacementSlot {
    enum class Anchor {Start, Follow, CaptureStart};
    enum class When {Always, AtFollow, NotAtFollow};
    Anchor anchor;
    unsigned capture;
    When when;
    std::vector<unsigned> units;
};

// The positions kept when the matches are replaced (Kept: those of Keep and
// the captures referenced, given by their starts and follows, Marks), and
// the anchors of the slots of the replacement (Flags, one per slot, and Any).
class ReplacementAnchors final : public pablo::PabloKernel {
public:
    ReplacementAnchors(LLVMTypeSystemInterface & ts, const std::vector<ReplacementSlot> & slots,
                       StreamSet * Selected, StreamSet * Ends, StreamSet * Covered, StreamSet * Keep,
                       StreamSet * Marks, StreamSet * Kept, StreamSet * Flags, StreamSet * Any)
    : PabloKernel(ts, "ReplacementAnchors" + std::to_string(Marks ? Marks->getNumElements() : 0) + "_" + [&] {
                      std::string sig;
                      for (const ReplacementSlot & s : slots) {
                          sig += std::to_string(static_cast<int>(s.anchor)) + std::to_string(s.capture) +
                                 std::to_string(static_cast<int>(s.when)) + ",";
                      }
                      return sig;
                  }(),
                  [&] {
                      Bindings inputs{Binding{"Selected", Selected}, Binding{"Ends", Ends},
                                      Binding{"Covered", Covered}, Binding{"Keep", Keep}};
                      if (Marks) inputs.emplace_back("Marks", Marks);
                      return inputs;
                  }(),
                  [&] {
                      Bindings outputs{Binding{"Kept", Kept}};
                      if (Flags) {
                          outputs.emplace_back("Flags", Flags);
                          outputs.emplace_back("Any", Any);
                      }
                      return outputs;
                  }()),
      mSlots(slots), mHasMarks(Marks != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const selected = getInputStreamSet("Selected")[0];
        PabloAST * const covered = getInputStreamSet("Covered")[0];
        PabloAST * const follow = pb.createAdvance(pb.createAnd(getInputStreamSet("Ends")[0], covered), 1);
        std::vector<PabloAST *> marks;
        if (mHasMarks) marks = getInputStreamSet("Marks");
        PabloAST * kept = getInputStreamSet("Keep")[0];
        for (unsigned j = 0; j + 1 < marks.size(); j += 2) {
            kept = pb.createOr(kept, captureCoverage(pb, marks[j], marks[j + 1]));
        }
        writeOutputStreamSet("Kept", std::vector<PabloAST *>{kept});
        if (mSlots.empty()) return;
        std::vector<PabloAST *> flags;
        PabloAST * any = pb.createZeroes();
        for (const ReplacementSlot & s : mSlots) {
            PabloAST * f = (s.anchor == ReplacementSlot::Anchor::Start) ? selected
                         : (s.anchor == ReplacementSlot::Anchor::Follow) ? follow : marks[2 * s.capture];
            if (s.when == ReplacementSlot::When::AtFollow) {
                f = pb.createAnd(f, follow);
            } else if (s.when == ReplacementSlot::When::NotAtFollow) {
                f = pb.createAnd(f, pb.createNot(follow));
            }
            flags.push_back(f);
            any = pb.createOr(any, f);
        }
        writeOutputStreamSet("Flags", flags);
        writeOutputStreamSet("Any", std::vector<PabloAST *>{any});
    }
private:
    const std::vector<ReplacementSlot> mSlots;
    const bool mHasMarks;
};

// The code units of the slots written into the positions inserted before
// their anchors: before each position with a flag, a block of all the slots
// (Size code units) was inserted, of which those flagged there are written
// and kept (Kept), the others deleted.
class FillSlots final : public pablo::PabloKernel {
public:
    FillSlots(LLVMTypeSystemInterface & ts, const std::vector<ReplacementSlot> & slots, unsigned size,
              StreamSet * Text, StreamSet * Keep, StreamSet * Flags, StreamSet * Filled, StreamSet * Kept)
    : PabloKernel(ts, "FillSlots" + std::to_string(Text->getNumElements()) + "_" + [&] {
                      std::string sig;
                      for (const ReplacementSlot & s : slots) {
                          for (unsigned u : s.units) sig += std::to_string(u) + ",";
                          sig += "|";
                      }
                      return getStringHash(sig);
                  }(),
                  {Binding{"Text", Text}, Binding{"Keep", Keep},
                   Binding{"Flags", Flags, FixedRate(1), LookAhead(size)}},
                  {Binding{"Filled", Filled}, Binding{"Kept", Kept}}),
      mSlots(slots), mSize(size) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> text = getInputStreamSet("Text");
        const std::vector<PabloAST *> flags = getInputStreamSet("Flags");
        // Code unit k of a slot at offset off of the block is at the
        // position mSize - off - k before the flag.
        std::vector<std::pair<PabloAST *, unsigned>> written;
        unsigned off = 0;
        for (unsigned s = 0; s < mSlots.size(); s++) {
            for (unsigned k = 0; k < mSlots[s].units.size(); k++) {
                written.emplace_back(pb.createLookahead(flags[s], mSize - off - k), mSlots[s].units[k]);
            }
            off += mSlots[s].units.size();
        }
        std::vector<PabloAST *> filled(text);
        PabloAST * kept = getInputStreamSet("Keep")[0];
        for (const auto & w : written) {
            kept = pb.createOr(kept, w.first);
            for (unsigned b = 0; b < filled.size(); b++) {
                if ((w.second >> b) & 1) filled[b] = pb.createOr(filled[b], w.first);
            }
        }
        writeOutputStreamSet("Filled", filled);
        writeOutputStreamSet("Kept", std::vector<PabloAST *>{kept});
    }
private:
    const std::vector<ReplacementSlot> mSlots;
    const unsigned mSize;
};

// The references of a replacement assembled by sorting each match (see
// RE_PipelineBuilder::replaceMatches): for n references and S code units of
// the literal pieces, the positions inserted before each position of a
// selected match, n - 1 (for the copies of its text, one per reference), and
// before its start also S + 1 (a separator, then the code units of the
// pieces), as Counts; and the properties of each position (Props): whether it
// is in a selected match, its start, kept outside the matches (Keep), and
// within the text referred to by each reference j (the capture of
// Capture[j], whose starts and follows are Marks[2c] and Marks[2c + 1], or
// the whole match, -1).
class ReferenceLayout final : public pablo::PabloKernel {
public:
    ReferenceLayout(LLVMTypeSystemInterface & ts, const std::vector<int> & capture, unsigned size,
                    StreamSet * Selected, StreamSet * Covered, StreamSet * Keep, StreamSet * Marks,
                    StreamSet * Props, StreamSet * Counts)
    : PabloKernel(ts, "ReferenceLayout" + std::to_string(size) + "_" + std::to_string(Marks ? Marks->getNumElements() : 0) + "_" + [&] {
                      std::string sig;
                      for (const int c : capture) sig += std::to_string(c) + ",";
                      return sig;
                  }(),
                  [&] {
                      Bindings inputs{Binding{"Selected", Selected}, Binding{"Covered", Covered}, Binding{"Keep", Keep}};
                      if (Marks) inputs.emplace_back("Marks", Marks);
                      return inputs;
                  }(),
                  {Binding{"Props", Props}, Binding{"Counts", Counts}}),
      mCapture(capture), mSize(size), mHasMarks(Marks != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const selected = getInputStreamSet("Selected")[0];
        PabloAST * const covered = getInputStreamSet("Covered")[0];
        std::vector<PabloAST *> marks;
        if (mHasMarks) marks = getInputStreamSet("Marks");
        std::vector<PabloAST *> props{covered, selected, getInputStreamSet("Keep")[0]};
        for (const int c : mCapture) {
            props.push_back((c < 0) ? covered : pb.createAnd(captureCoverage(pb, marks[2 * c], marks[2 * c + 1]), covered));
        }
        writeOutputStreamSet("Props", props);
        const unsigned n = mCapture.size();
        const unsigned atStart = n + mSize, inMatch = n - 1;
        PabloAST * const rest = pb.createAnd(covered, pb.createNot(selected));
        std::vector<PabloAST *> counts;
        for (unsigned b = 0; b < getOutputStreamSet(1)->getNumElements(); b++) {
            PabloAST * bit = pb.createZeroes();
            if ((atStart >> b) & 1) bit = pb.createOr(bit, selected);
            if ((inMatch >> b) & 1) bit = pb.createOr(bit, rest);
            counts.push_back(bit);
        }
        writeOutputStreamSet("Counts", counts);
    }
private:
    const std::vector<int> mCapture;
    const unsigned mSize;
    const bool mHasMarks;
};

// The positions of the matches laid out by ReferenceLayout (Orig: the
// positions of the text, spread; Text and Props, spread), as the items to
// sort: before each position p of a match, the copies of its text for the
// references 0 to n - 2 (p itself is the copy for reference n - 1), each kept
// if the text referred to has p, with the key 2j + 1; before the start of a
// match, the separator (Sep, kept, in no run) and the code units of the
// pieces, each with its key (2j for piece j).  The positions outside the
// matches kept as Keep says.  Runs: the positions to sort, those of the
// matches kept (an item at distance d before the next position of the text
// belongs to that position).
class ReferenceExpand final : public pablo::PabloKernel {
public:
    ReferenceExpand(LLVMTypeSystemInterface & ts, unsigned n, const std::vector<std::pair<unsigned, unsigned>> & units,
                    StreamSet * Text, StreamSet * Orig, StreamSet * Props,
                    StreamSet * Out, StreamSet * Keys, StreamSet * Kept, StreamSet * Runs, StreamSet * Sep)
    : PabloKernel(ts, "ReferenceExpand" + std::to_string(Text->getNumElements()) + "_" + std::to_string(n) + "_" +
                      std::to_string(Keys->getNumElements()) + "_" + [&] {
                          std::string sig;
                          for (const auto & u : units) sig += std::to_string(u.first) + ":" + std::to_string(u.second) + ",";
                          return getStringHash(sig);
                      }(),
                  {Binding{"Text", Text, FixedRate(1), LookAhead(n + units.size())},
                   Binding{"Orig", Orig, FixedRate(1), LookAhead(n + units.size())},
                   Binding{"Props", Props, FixedRate(1), LookAhead(n + units.size())}},
                  {Binding{"Out", Out}, Binding{"Keys", Keys}, Binding{"Kept", Kept}, Binding{"Runs", Runs},
                   Binding{"Sep", Sep}}),
      mN(n), mUnits(units) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> text = getInputStreamSet("Text");
        PabloAST * const orig = getInputStreamSet("Orig")[0];
        const std::vector<PabloAST *> props = getInputStreamSet("Props");
        const unsigned n = mN, S = mUnits.size(), D = n + S;
        auto ahead = [&](PabloAST * x, unsigned d) {return (d == 0) ? x : pb.createLookahead(x, d);};
        // at[d]: the next position of the text is d positions ahead.
        std::vector<PabloAST *> at(D + 1);
        at[0] = orig;
        PabloAST * between = pb.createOnes();
        for (unsigned d = 1; d <= D; d++) {
            between = pb.createAnd(between, pb.createNot(ahead(orig, d - 1)));
            at[d] = pb.createAnd(between, ahead(orig, d));
        }
        std::vector<PabloAST *> out(text.size(), pb.createZeroes());
        std::vector<PabloAST *> keys(getOutputStreamSet(1)->getNumElements(), pb.createZeroes());
        PabloAST * kept = pb.createZeroes();
        PabloAST * runs = pb.createZeroes();
        auto item = [&](PabloAST * where, unsigned key) {
            runs = pb.createOr(runs, where);
            kept = pb.createOr(kept, where);
            for (unsigned b = 0; b < keys.size(); b++) {
                if ((key >> b) & 1) keys[b] = pb.createOr(keys[b], where);
            }
        };
        // The copies of the text of a match (d = 0: the position itself).
        for (unsigned d = 0; d < n; d++) {
            const unsigned j = n - 1 - d;
            PabloAST * const copy = pb.createAnd(at[d], ahead(props[0], d));
            for (unsigned b = 0; b < text.size(); b++) out[b] = pb.createOr(out[b], pb.createAnd(copy, ahead(text[b], d)));
            item(pb.createAnd(copy, ahead(props[3 + j], d)), 2 * j + 1);
        }
        // The positions outside the matches.
        PabloAST * const outside = pb.createAnd(orig, pb.createNot(props[0]));
        for (unsigned b = 0; b < text.size(); b++) out[b] = pb.createOr(out[b], pb.createAnd(outside, text[b]));
        kept = pb.createOr(kept, pb.createAnd(outside, props[2]));
        // The code units of the pieces, before the start of a match.
        for (unsigned o = 0; o < S; o++) {
            const unsigned d = n + S - 1 - o;
            PabloAST * const unit = pb.createAnd(at[d], ahead(props[1], d));
            for (unsigned b = 0; b < text.size(); b++) {
                if ((mUnits[o].first >> b) & 1) out[b] = pb.createOr(out[b], unit);
            }
            item(unit, mUnits[o].second);
        }
        PabloAST * const sep = pb.createAnd(at[D], ahead(props[1], D));
        kept = pb.createOr(kept, sep);
        writeOutputStreamSet("Out", out);
        writeOutputStreamSet("Keys", keys);
        writeOutputStreamSet("Kept", std::vector<PabloAST *>{kept});
        writeOutputStreamSet("Runs", std::vector<PabloAST *>{runs});
        writeOutputStreamSet("Sep", std::vector<PabloAST *>{sep});
    }
private:
    const unsigned mN;
    const std::vector<std::pair<unsigned, unsigned>> mUnits;
};

// The regions of the matches for their rearrangement (see RE_PipelineBuilder::
// rearrangeReferences): the capture of each reference j (Marks[2j],
// Marks[2j + 1]) is a region, with piece j of the replacement (of Lengths[j]
// code units) inserted before its start, and the last piece, n, inserted
// before the follow of the capture of reference n - 1 (ahead of the piece of
// a capture starting there).  Counts: the code units inserted before each
// position.  Props: within a capture (in the matches, Covered), kept outside
// the matches (Keep), the follow of a capture, the follow of the capture of
// reference n - 1, and the start of the capture of each reference.
class RegionLayout final : public pablo::PabloKernel {
public:
    RegionLayout(LLVMTypeSystemInterface & ts, const std::vector<unsigned> & lengths,
                 StreamSet * Covered, StreamSet * Keep, StreamSet * Marks, StreamSet * Props, StreamSet * Counts)
    : PabloKernel(ts, "RegionLayout" + std::to_string(Marks->getNumElements()) + "_" +
                      std::to_string(Counts->getNumElements()) + "_" + [&] {
                      std::string sig;
                      for (const unsigned l : lengths) sig += std::to_string(l) + ",";
                      return sig;
                  }(),
                  {Binding{"Covered", Covered}, Binding{"Keep", Keep}, Binding{"Marks", Marks}},
                  {Binding{"Props", Props}, Binding{"Counts", Counts}}),
      mLengths(lengths) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const covered = getInputStreamSet("Covered")[0];
        const std::vector<PabloAST *> marks = getInputStreamSet("Marks");
        const unsigned n = mLengths.size() - 1;
        PabloAST * inCapture = pb.createZeroes();
        PabloAST * follow = pb.createZeroes();
        PabloAST * anyStart = pb.createZeroes();
        std::vector<PabloAST *> starts;
        for (unsigned j = 0; j < n; j++) {
            inCapture = pb.createOr(inCapture, captureCoverage(pb, marks[2 * j], marks[2 * j + 1]));
            follow = pb.createOr(follow, marks[2 * j + 1]);
            anyStart = pb.createOr(anyStart, marks[2 * j]);
            starts.push_back(marks[2 * j]);
        }
        PabloAST * const lastEnd = marks[2 * n - 1];
        std::vector<PabloAST *> counts(getOutputStreamSet(1)->getNumElements(), pb.createZeroes());
        auto add = [&](PabloAST * where, unsigned count) {
            for (unsigned b = 0; b < counts.size(); b++) {
                if ((count >> b) & 1) counts[b] = pb.createOr(counts[b], where);
            }
        };
        // (Captures are not within one another: at most one starts at a position.)
        for (unsigned j = 0; j < n; j++) {
            add(pb.createAnd(starts[j], pb.createNot(lastEnd)), mLengths[j]);
            add(pb.createAnd(starts[j], lastEnd), mLengths[j] + mLengths[n]);
        }
        add(pb.createAnd(lastEnd, pb.createNot(anyStart)), mLengths[n]);
        writeOutputStreamSet("Counts", counts);
        std::vector<PabloAST *> props{pb.createAnd(inCapture, covered),
                                      pb.createAnd(getInputStreamSet("Keep")[0], pb.createNot(covered)), follow, lastEnd};
        props.insert(props.end(), starts.begin(), starts.end());
        writeOutputStreamSet("Props", props);
    }
private:
    const std::vector<unsigned> mLengths;
};

// The positions laid out by RegionLayout (Orig: the positions of the text,
// spread; Text and Props, spread), with the code units of the pieces
// inserted (Pieces: those of each, of the UTF-8 code units of Out).  Rec: the
// positions of the regions (the captures and their pieces); Kept: those and
// the positions kept outside the matches; Starts: the start of each region
// (the first code unit of its piece, if any).
class RegionExpand final : public pablo::PabloKernel {
public:
    RegionExpand(LLVMTypeSystemInterface & ts, const std::vector<std::vector<unsigned>> & pieces, unsigned lookahead,
                 StreamSet * Orig, StreamSet * Text, StreamSet * Props,
                 StreamSet * Out, StreamSet * Kept, StreamSet * Rec, StreamSet * Starts)
    : PabloKernel(ts, "RegionExpand" + std::to_string(Text->getNumElements()) + "_" +
                      std::to_string(Props->getNumElements()) + "_" + [&] {
                      std::string sig;
                      for (const auto & piece : pieces) {
                          for (const unsigned u : piece) sig += std::to_string(u) + ",";
                          sig += ";";
                      }
                      return getStringHash(sig);
                  }(),
                  {Binding{"Orig", Orig, FixedRate(1), LookAhead(lookahead)}, Binding{"Text", Text},
                   Binding{"Props", Props, FixedRate(1), LookAhead(lookahead)}},
                  {Binding{"Out", Out}, Binding{"Kept", Kept}, Binding{"Rec", Rec}, Binding{"Starts", Starts}}),
      mPieces(pieces), mLookahead(lookahead) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const orig = getInputStreamSet("Orig")[0];
        const std::vector<PabloAST *> text = getInputStreamSet("Text");
        const std::vector<PabloAST *> props = getInputStreamSet("Props");
        const unsigned n = mPieces.size() - 1;
        const unsigned M = mPieces[n].size();
        auto ahead = [&](PabloAST * x, unsigned d) {return (d == 0) ? x : pb.createLookahead(x, d);};
        auto start = [&](unsigned j, unsigned d) {return ahead(props[4 + j], d);};
        // at[d]: the next position of the text is d positions ahead.
        std::vector<PabloAST *> at(mLookahead + 1);
        at[0] = orig;
        PabloAST * between = pb.createOnes();
        for (unsigned d = 1; d <= mLookahead; d++) {
            between = pb.createAnd(between, pb.createNot(ahead(orig, d - 1)));
            at[d] = pb.createAnd(between, ahead(orig, d));
        }
        std::vector<PabloAST *> out(text.size());
        for (unsigned b = 0; b < text.size(); b++) out[b] = pb.createAnd(orig, text[b]);
        auto put = [&](PabloAST * where, unsigned unit) {
            for (unsigned b = 0; b < out.size(); b++) {
                if ((unit >> b) & 1) out[b] = pb.createOr(out[b], where);
            }
        };
        PabloAST * starts = pb.createZeroes();
        for (unsigned j = 0; j < n; j++) {
            const unsigned L = mPieces[j].size();
            starts = pb.createOr(starts, pb.createAnd(at[L], start(j, L)));
            // Piece j, just before the start of its capture.
            for (unsigned d = 1; d <= L; d++) put(pb.createAnd(at[d], start(j, d)), mPieces[j][L - d]);
            // The last piece, before piece j (the follow of the capture of
            // reference n - 1 at the start of capture j).
            for (unsigned d = L + 1; d <= L + M; d++) {
                put(pb.createAnd(pb.createAnd(at[d], ahead(props[3], d)), start(j, d)), mPieces[n][M + L - d]);
            }
        }
        // The last piece, where no capture starts.
        for (unsigned d = 1; d <= M; d++) {
            PabloAST * where = pb.createAnd(at[d], ahead(props[3], d));
            for (unsigned j = 0; j < n; j++) where = pb.createAnd(where, pb.createNot(start(j, d)));
            put(where, mPieces[n][M - d]);
        }
        PabloAST * const rec = pb.createOr(pb.createAnd(orig, props[0]), pb.createNot(orig));
        writeOutputStreamSet("Out", out);
        writeOutputStreamSet("Kept", std::vector<PabloAST *>{pb.createOr(rec, pb.createAnd(orig, props[1]))});
        writeOutputStreamSet("Rec", std::vector<PabloAST *>{rec});
        writeOutputStreamSet("Starts", std::vector<PabloAST *>{starts});
    }
private:
    const std::vector<std::vector<unsigned>> mPieces;
    const unsigned mLookahead;
};

// The follows of the regions of the positions kept (Rec, Starts: see
// RegionExpand, filtered): the position after a run of the regions, or the
// start of a region just after another.  (A region at the end of the text has
// no follow: RegionRearrangementKernel ends it at the end of the input.)
class RegionFollows final : public pablo::PabloKernel {
public:
    RegionFollows(LLVMTypeSystemInterface & ts, StreamSet * Rec, StreamSet * Starts, StreamSet * Follows)
    : PabloKernel(ts, "RegionFollows", {Binding{"Rec", Rec}, Binding{"Starts", Starts}}, {Binding{"Follows", Follows}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const rec = getInputStreamSet("Rec")[0];
        PabloAST * const starts = getInputStreamSet("Starts")[0];
        PabloAST * const after = pb.createAdvance(rec, 1);
        writeOutputStreamSet("Follows", std::vector<PabloAST *>{
                             pb.createAnd(after, pb.createOr(pb.createNot(rec), starts))});
    }
};

// The replacement as literal pieces around the references that are not
// folded (n references, between n + 1 pieces), or false if it is not a
// sequence of literal characters and references.
bool replacementPieces(const PreparedSearchReplace & sr, std::vector<std::u32string> & pieces,
                       std::vector<std::string> & references) {
    std::vector<re::ReplacementItem> items;
    if (!foldReplacement(sr.replacement, sr.search.re, items)) return false;
    pieces.assign(1, std::u32string());
    references.clear();
    for (const re::ReplacementItem & item : items) {
        if (item.reference) {
            references.push_back(item.reference->getName());
            pieces.emplace_back();
        } else {
            pieces.back() += item.literal;
        }
    }
    return true;
}

// (The longest region moved after a capture, see Rotation::region: the run
// index of its positions, RunIndex, has at most 6 bits.)
constexpr int MaxMovedRegion = 64;

// The references of a replacement (as given by replacementPieces), as kept
// in place or moved back.  The captures kept are in the order of the search
// pattern.  A capture moved has a fixed length L (on every path of the search
// pattern, in characters), and is referred to just before a capture kept that
// precedes it in the search pattern (its destination): in each selected match,
// the capture moved is rotated back over the positions from the start of its
// destination to its own start (see RotationMerge), after which the references
// are in the order of the captures in the text, and replaced in place.  The
// regions rotated (from a destination to its capture moved) must be disjoint.
// The capture moved passes through positions of the text around the region
// (see RotationPrepare): first forward by A = min(L, 1 + the least length of
// the match after it), into the match and its follow, then back to L - A
// positions before the destination, which must have that many characters of
// the match before it (with L = 1, none).  Otherwise, a capture moved of any
// length is moved by a region move (Rotation::region): the region from the
// start of its destination to its own start (at most MaxMovedRegion
// characters long in every match) is moved after it; every capture of the
// region and the capture moved must be nonempty (their starts move with
// their first characters).  The
// references must be to distinct captures, not within one another.  Of the
// choices of the captures kept, the one keeping the most.
struct ReferencePlan {
    std::vector<Rotation> rotations;    // in their order in the text
};

bool planReferences(const PreparedSearchReplace & sr, const std::vector<std::string> & references,
                    const re::CaptureWalk & walk, ReferencePlan & plan, std::string & reason) {
    const size_t n = references.size();
    plan.rotations.clear();
    const re::CaptureWalk::CaptureBoundaries * const c = walk.captures.data();
    // (a, b): the capture of reference a before that of reference b.
    auto before = [&](size_t a, size_t b) {return c[a].close < c[b].open;};
    for (size_t a = 0; a < n; a++) {
        for (size_t b = a + 1; b < n; b++) {
            if (!before(a, b) && !before(b, a)) {
                reason = "the references must be to distinct captures, each referred to once and not within "
                         "another: copying captured text is not yet supported";
                return false;
            }
        }
    }
    // Whether the references of a set (a mask) are in the order of their captures.
    auto inOrder = [&](uint64_t set) {
        long last = -1;
        for (size_t a = 0; a < n; a++) {
            if (((set >> a) & 1) == 0) continue;
            if ((last >= 0) && !before(static_cast<size_t>(last), a)) return false;
            last = static_cast<long>(a);
        }
        return true;
    };
    const uint64_t all = (n >= 64) ? ~uint64_t{0} : ((uint64_t{1} << n) - 1);
    if (inOrder(all)) return true;
    const std::string unsupported =
        "the references must be to captures in their order in the search pattern, but for captures moved "
        "back, each referred to just before a capture kept in place that precedes it, over disjoint regions: "
        "of fixed lengths, with enough characters of the match around them (as many before the destination "
        "and after the capture moved, but one, as the capture has), or else nonempty, as the captures they "
        "pass, over regions of at most 64 characters";
    if (n > 16) {
        reason = unsupported;
        return false;
    }
    // The fixed lengths of the captures (-1: variable), and whether they are
    // nonempty.
    const auto captures = re::allCapturesByName(sr.search.re);
    std::vector<int> fixed(n, -1);
    std::vector<bool> nonempty(n, false);
    for (size_t a = 0; a < n; a++) {
        const auto f = captures.find(references[a]);
        if (f == captures.end()) continue;
        int lgth = -1;
        bool same = true, full = true;
        for (Capture * const cap : f->second) {
            const auto range = getLengthRange(cap, &cc::Unicode);
            if (lgth < 0) lgth = range.first;
            same = same && (range.first == range.second) && (range.first == lgth);
            full = full && (range.first > 0);
        }
        if (same) fixed[a] = lgth;
        nonempty[a] = full;
    }
    // The rotations for a set of references kept, if they apply.
    auto rotationsFor = [&](uint64_t kept, std::vector<Rotation> & rotations) {
        rotations.clear();
        if (!inOrder(kept)) return false;
        // The references in the order of their captures in the text.
        std::vector<unsigned> order(n);
        for (unsigned a = 0; a < n; a++) order[a] = a;
        std::sort(order.begin(), order.end(), [&](unsigned x, unsigned y) {return c[x].open < c[y].open;});
        std::vector<bool> touched(n, false);
        for (unsigned a = 0; a < n; a++) {
            if ((kept >> a) & 1) continue;
            unsigned d = a + 1;
            while ((d < n) && (((kept >> d) & 1) == 0)) d++;
            if ((d == n) || !before(d, a)) return false;
            // F goes forward by A (through the positions after it in the
            // match, and its follow), then back to Length - A positions before
            // the destination, in the match.
            if (fixed[a] >= 0) {
                const int A = std::min(fixed[a], 1 + c[a].suffixMinLength);
                if (c[d].prefixMinLength >= fixed[a] - A) {
                    rotations.push_back(Rotation{a, d, static_cast<unsigned>(fixed[a]), static_cast<unsigned>(A), {}});
                    continue;
                }
            }
            // Else by a region move: the region bounded, its captures and
            // the capture moved nonempty (checked with the shifted captures
            // below).
            if ((c[a].prefixMaxLength == INT_MAX) || (c[a].prefixMaxLength - c[d].prefixMinLength > MaxMovedRegion)) {
                return false;
            }
            Rotation r{a, d, 0, 0, {}};
            r.region = true;
            rotations.push_back(r);
        }
        // Applied in the order of the text, over disjoint regions.
        std::sort(rotations.begin(), rotations.end(),
                  [&](const Rotation & x, const Rotation & y) {return c[x.moved].open < c[y.moved].open;});
        for (Rotation & r : rotations) {
            const auto pos = [&](unsigned x) {return std::find(order.begin(), order.end(), x) - order.begin();};
            const auto from = pos(r.destination), to = pos(r.moved);
            for (auto k = from; k <= to; k++) {
                if (touched[order[k]]) return false;
                touched[order[k]] = true;
            }
            r.shifted.assign(order.begin() + from, order.begin() + to);
            if (r.region) {
                if (!nonempty[r.moved]) return false;
                for (unsigned x : r.shifted) if (!nonempty[x]) return false;
            }
            order.erase(order.begin() + to);
            order.insert(order.begin() + from, r.moved);
        }
        for (unsigned a = 0; a < n; a++) {
            if (order[a] != a) return false;
        }
        return true;
    };
    bool found = false;
    unsigned bestKept = 0;
    std::vector<Rotation> rotations;
    for (uint64_t kept = 0; kept <= all; kept++) {
        const unsigned count = __builtin_popcountll(kept);
        if ((found && (count <= bestKept)) || !rotationsFor(kept, rotations)) continue;
        found = true;
        bestKept = count;
        plan.rotations = rotations;
    }
    if (!found) {
        reason = unsupported;
        return false;
    }
    // The captures moved carried multiplexed, where their sets are small.
    for (Rotation & r : plan.rotations) {
        if (r.region) continue;
        std::vector<UCD::UnicodeSet> sets;
        if (!re::captureCharacterSets(sr.search.re, references[r.moved], sets) || (sets.size() != r.length)) continue;
        std::vector<std::vector<UCD::codepoint_t>> chars;
        size_t largest = 0;
        for (const UCD::UnicodeSet & set : sets) {
            chars.emplace_back();
            for (const auto & range : set) {
                for (UCD::codepoint_t cp = range.first; (cp <= range.second) && (chars.back().size() <= MaxMultiplexedChars); cp++) {
                    chars.back().push_back(cp);
                }
            }
            largest = std::max(largest, chars.back().size());
        }
        if (largest > MaxMultiplexedChars) continue;
        r.chars = std::move(chars);
        r.bits = 0;
        while ((size_t{1} << r.bits) < largest) r.bits++;
    }
    return true;
}

// The plan of a search and replace beyond the starts and ends of its matches
// (doc/re-modes.md §6): the replacement as literal pieces around references
// (replacementPieces, if it is such a sequence: pieced), the capture walk
// that finds the boundaries of the captures referred to (re::planCaptureWalk,
// if there are references to captures of the search pattern: walked, else
// the construct and why not), and the captures moved back (planReferences,
// once walked: rotated, else why not), or else the references assembled by
// sorting each match (sorted: copies of captured text, any order, captures
// within others, and the whole match, re::WholeMatchName; see
// RE_PipelineBuilder::sortReferences).  The walk is over the distinct
// captures referred to (names), other than the whole match: the capture of
// reference j is names[capture[j]], or the whole match (-1).  For
// captureSpansPipeline, the walk for the captures requested.
struct SearchReplacePlan {
    bool pieced = false;
    std::vector<std::u32string> pieces;
    std::vector<std::string> references;
    std::vector<std::string> names;
    std::vector<int> capture;
    bool walked = false;
    re::CaptureWalk walk;
    RE * walkConstruct = nullptr;
    std::string walkReason;
    bool rotated = false;
    ReferencePlan rotations;
    std::string rotationReason;
    bool sorted = false;
    bool rotationsOnUTF8 = false;       // rotations planned, sorted on UTF-8 code units
    // Rearranged (--capture-replace=rearrange, see RE_PipelineBuilder::
    // rearrangeReferences): the region order of each record (1 + r: the
    // capture of rank r in the text, for each reference in turn).
    bool rearranged = false;
    std::vector<unsigned> regionOrder;
    std::string rearrangeReason;
};

// (The sort keys of the pieces and references of a match: piece j, 2j, and
// reference j, 2j + 1; at most MaxSortedReferences references.)
constexpr unsigned MaxSortedReferences = 31;

static void planWalk(const PreparedSearchReplace & sr, SearchReplacePlan & plan) {
    if (plan.names.empty()) {
        plan.walked = true;
        return;
    }
    plan.walked = planCaptureWalk(sr.search.re, plan.names, plan.walk, plan.walkConstruct, plan.walkReason);
}

// Whether the references of a plan may be assembled by rearranging the
// captures of each match as the regions of a record (see RE_PipelineBuilder::
// rearrangeReferences): each reference to a capture of its own (no copies,
// not the whole match), the captures not within one another
// and nonempty (so that their regions, marked by their starts and follows, are
// nonempty: adjacent regions share a position, the follow of one and the
// start of the next).
static bool planRearrangement(const PreparedSearchReplace & sr, SearchReplacePlan & plan) {
    const size_t n = plan.references.size();
    if (plan.names != plan.references) {
        plan.rearrangeReason = "copies of captured text, or the whole match";
        return false;
    }
    if (n > MaxSortedReferences) {
        plan.rearrangeReason = "more than " + std::to_string(MaxSortedReferences) + " references";
        return false;
    }
    const auto captures = re::allCapturesByName(sr.search.re);
    for (const std::string & name : plan.names) {
        const auto f = captures.find(name);
        bool nonempty = (f != captures.end());
        if (nonempty) {
            for (Capture * const cap : f->second) nonempty = nonempty && (getLengthRange(cap, &cc::Unicode).first > 0);
        }
        if (!nonempty) {
            plan.rearrangeReason = "capture " + name + " may be empty";
            return false;
        }
    }
    const std::vector<re::CaptureWalk::CaptureBoundaries> & c = plan.walk.captures;
    std::vector<int> order(n);
    for (size_t j = 0; j < n; j++) order[j] = static_cast<int>(j);
    std::sort(order.begin(), order.end(), [&](int a, int b) {return c[a].open < c[b].open;});
    for (size_t r = 1; r < n; r++) {
        if (c[order[r - 1]].close > c[order[r]].open) {
            plan.rearrangeReason = "a capture within another";
            return false;
        }
    }
    std::vector<unsigned> rank(n);
    for (size_t r = 0; r < n; r++) rank[order[r]] = static_cast<unsigned>(r);
    for (size_t j = 0; j < n; j++) plan.regionOrder.push_back(1 + rank[j]);
    return true;
}

static SearchReplacePlan planSearchReplace(const PreparedSearchReplace & sr) {
    SearchReplacePlan plan;
    if (sr.replacement == nullptr) return plan;
    plan.pieced = replacementPieces(sr, plan.pieces, plan.references);
    if (!plan.pieced || plan.references.empty() || !unresolvedReferences(sr.replacement, sr.search.re).empty()) {
        return plan;
    }
    for (const std::string & name : plan.references) {
        if (name == re::WholeMatchName) {
            plan.capture.push_back(-1);
            continue;
        }
        const auto f = std::find(plan.names.begin(), plan.names.end(), name);
        plan.capture.push_back(static_cast<int>(f - plan.names.begin()));
        if (f == plan.names.end()) plan.names.push_back(name);
    }
    planWalk(sr, plan);
    if (!plan.walked) return plan;
    // The strategy chosen by --capture-replace, where it applies.
    const bool rearrangeable = planRearrangement(sr, plan);
    if ((re::CaptureReplace == re::CaptureReplaceMode::Rearrange) && rearrangeable) {
        plan.rearranged = true;
        return plan;
    }
    if ((re::CaptureReplace == re::CaptureReplaceMode::Sort) && (plan.references.size() <= MaxSortedReferences)) {
        plan.sorted = true;
        plan.rotationReason = "--capture-replace=sort";
        return plan;
    }
    // (In place, or by rotation, where each reference is to a capture of its
    // own: the walk's captures are those of the references.)
    if (plan.names == plan.references) {
        plan.rotated = planReferences(sr, plan.references, plan.walk, plan.rotations, plan.rotationReason);
    } else {
        plan.rotationReason = "copies of captured text, or the whole match";
    }
    // (On UTF-8 code units, the captures are not moved by rotation, whose
    // lengths are in code units: the references are assembled by sorting.)
    // (Where the client forces no mode, prepareSearchReplace then chooses
    // full Unicode indexing, see utf8References.)
    // (Likewise on the characters of grapheme clusters.)
    const bool clusterUnits = (sr.search.mode.indexAlphabet == &cc::ClusterUnits);
    if (plan.rotated && !plan.rotations.rotations.empty() && ((sr.search.mode.indexAlphabet == &cc::UTF8) || clusterUnits)) {
        plan.rotated = false;
        plan.rotationsOnUTF8 = true;
        plan.rotationReason = clusterUnits ? "captures moved back, of grapheme clusters" : "captures moved back, on UTF-8 code units";
    }
    if (!plan.rotated) {
        if (plan.references.size() <= MaxSortedReferences) {
            plan.sorted = true;
        } else {
            plan.rotationReason += "; assembled by sorting, at most " + std::to_string(MaxSortedReferences) + " references";
        }
    }
    return plan;
}

}

std::string referencesStrategy(const PreparedSearchReplace & sr) {
    const SearchReplacePlan plan = planSearchReplace(sr);
    if (plan.rearranged) return "rearrangement";
    if (plan.sorted) return "sorting";
    if (plan.rotated) return plan.rotations.rotations.empty() ? "in place" : "rotation";
    return "";
}

// Whether the references of a search and replace prepared on UTF-8 code units
// are made there (see RE_PipelineBuilder::captureBoundaries): not those moved back by rotation (which moves characters:
// full Unicode indexing; the plan on UTF-8 code units would sort them).
bool utf8References(const PreparedSearchReplace & sr) {
    const SearchReplacePlan plan = planSearchReplace(sr);
    return !plan.rotationsOnUTF8;
}

namespace {

static SearchReplacePlan planCaptureSpans(const PreparedSearchReplace & sr, const std::vector<std::string> & captures) {
    SearchReplacePlan plan;
    plan.references = captures;
    plan.names = captures;
    planWalk(sr, plan);
    return plan;
}

// The decisions of a search and replace plan (see SearchReplacePlan): the
// capture walk, with the boundaries of each capture, then the references.
static std::vector<RE_Decision> searchReplaceDecisions(const SearchReplacePlan & plan, RE * search, bool references) {
    std::vector<RE_Decision> decisions;
    if (plan.references.empty()) return decisions;
    RE_Decision w;
    w.subject = "capture walk";
    if (plan.names.empty()) w.strategy = "none (the whole match)";
    w.construct = plan.walked ? search : plan.walkConstruct;
    if (!plan.walked) {
        w.rejected.push_back(plan.walkReason);
        decisions.push_back(w);
        return decisions;
    }
    const re::CaptureWalk & walk = plan.walk;
    if (!plan.names.empty()) {
        w.strategy = walk.hasBackward() ? "forward and backward" : "forward";
        auto steps = [](const std::vector<re::CaptureWalk::Step> & s) {
            std::string text;
            for (const re::CaptureWalk::Step & step : s) {
                if (!text.empty()) text += ", ";
                text += step.run ? "the run of " + Printer_RE::PrintRE(step.run) : std::to_string(step.length);
            }
            return text.empty() ? std::string("none") : text;
        };
        w.note = "steps " + steps(walk.steps);
        if (walk.hasBackward()) w.note += "; back steps " + steps(walk.backSteps);
        auto boundary = [](const re::CaptureWalk::Boundary & b) {
            if (b.fromEnd) return std::to_string(b.at) + " before the follow of the match";
            if (b.backward) return "after " + std::to_string(b.at) + " back steps from the last character";
            return "after " + std::to_string(b.at) + " steps";
        };
        for (size_t j = 0; j < walk.captures.size(); j++) {
            RE_Decision c;
            c.subject = "capture " + plan.names[j];
            c.strategy = "start " + boundary(walk.captures[j].start) + ", follow " + boundary(walk.captures[j].follow);
            w.parts.push_back(c);
        }
    }
    decisions.push_back(w);
    if (!references) return decisions;
    RE_Decision r;
    r.subject = "references";
    if (plan.rearranged) {
        r.strategy = "assembled by rearranging the captures of each match as the regions of a record";
        std::string order;
        for (const unsigned f : plan.regionOrder) order += (order.empty() ? "" : ",") + std::to_string(f);
        r.note = "regions " + order + " of " + std::to_string(plan.regionOrder.size());
    } else if (plan.sorted) {
        r.strategy = "assembled by sorting each match";
        r.note = plan.rotationReason;
        if (re::CaptureReplace == re::CaptureReplaceMode::Rearrange) r.note += "; not rearranged: " + plan.rearrangeReason;
    } else if (!plan.rotated) {
        r.rejected.push_back(plan.rotationReason);
    } else if (plan.rotations.rotations.empty()) {
        r.strategy = "the captures kept in place";
    } else {
        r.strategy = "captures moved back by rotation";
        for (const Rotation & rot : plan.rotations.rotations) {
            RE_Decision m;
            m.subject = "rotation";
            m.strategy = "capture " + plan.references[rot.moved] + " before capture " + plan.references[rot.destination];
            m.note = rot.region ? std::string("a region move (of at most " + std::to_string(MaxMovedRegion) + " characters)")
                   : "length " + std::to_string(rot.length) +
                     (rot.multiplexed() ? ", multiplexed in " + std::to_string(rot.bits) + " bits" : ", the basis carried");
            r.parts.push_back(m);
        }
    }
    decisions.push_back(r);
    return decisions;
}

// The preconditions of a search and replace other than those of the search
// pattern as compiled (see ModeTransformation::failures).
std::vector<PreconditionFailure> searchReplaceFailures(const PreparedSearchReplace & sr) {
    const RE_Goal goal = RE_Goal::SearchReplace;
    std::vector<PreconditionFailure> failures;
    RE * const search = sr.search.re;
    if (sr.replacement == nullptr) {
        failures.push_back(PreconditionFailure{goal, search, "no replacement"});
        return failures;
    }
    if (getLengthRange(search, &cc::Unicode).first == 0) {
        failures.push_back(PreconditionFailure{goal, search, "the search pattern can match the empty string"});
    }
    if (!matchEndsUnique(search)) {
        failures.push_back(PreconditionFailure{goal, search,
                           "a match may end within another match (other than at its end): which matches are "
                           "replaced may then depend on the matching conventions (greedy or lazy, longest or "
                           "first), or need a sequential selection of overlapping matches (not yet supported)"});
    }
    const std::vector<Reference *> unresolved = unresolvedReferences(sr.replacement, search);
    for (Reference * r : unresolved) {
        failures.push_back(PreconditionFailure{goal, r, "a reference to a capture that the search pattern does not have"});
    }
    const SearchReplacePlan plan = planSearchReplace(sr);
    if (!plan.pieced) {
        failures.push_back(PreconditionFailure{goal, sr.replacement,
                           "the replacement is not a sequence of literal characters and references"});
    } else if (!plan.references.empty() && unresolved.empty()) {
        if (!plan.walked) {
            failures.push_back(PreconditionFailure{goal, plan.walkConstruct, plan.walkReason});
        } else if (!plan.rotated && !plan.sorted && !plan.rearranged) {
            failures.push_back(PreconditionFailure{goal, sr.replacement, plan.rotationReason});
        }
    }
    return failures;
}

void reportFailures(const std::vector<PreconditionFailure> & failures) {
    if (!failures.empty()) {
        llvm::report_fatal_error(llvm::StringRef("Regular expression engine preconditions not met:\n") +
                                 preconditionReport(failures));
    }
}

}

std::vector<PreconditionFailure> textMaskFailures(const PreparedRE & search) {
    std::vector<PreconditionFailure> failures;
    const RE_Goal goal = search.options.goal;
    QuietREPrinting quiet;
    // (In the mode of the search: full Unicode indexing, or byte mode, whose
    // lengths are in code units.)
    const RE_Mode & mode = search.mode;
    const bool byteMode = (mode.lengthAlphabet == &cc::UTF8) && (mode.indexAlphabet == &cc::UTF8);
    const cc::Alphabet * const lengths = byteMode ? static_cast<const cc::Alphabet *>(&cc::UTF8) : &cc::Unicode;
    if (!byteMode && (mode.indexAlphabet == &cc::UTF8)) {
        failures.push_back(PreconditionFailure{goal, search.re, "the UTF-8 indexed mode, within a text mask"});
        return failures;
    }
    ModeTransformation M(lengths, lengths);
    M.mAllowReversal = search.options.reversal;
    RE * const transformed = M.transform(search.re, goal);
    if (!M.failures(transformed, goal).empty()) return failures;   // (reported by checkPreconditions)
    if (M.mStartsByReversal) {
        failures.push_back(PreconditionFailure{goal, transformed, "the starts of matches found by reversal, within a text mask"});
    }
    std::set<re::Name *> names;
    re::gatherNames(transformed, names);
    for (re::Name * n : names) {
        const Assertion * const a = dyn_cast_or_null<Assertion>(n->getDefinition());
        if (!a || (a->getSense() != Assertion::Sense::Negative) || (a->getKind() != Assertion::Kind::LookAhead)) continue;
        const auto r = getLengthRange(a->getAsserted(), lengths);
        if (r.first != r.second) {
            failures.push_back(PreconditionFailure{goal, n, "a negative lookahead of variable length, within a text mask"});
        }
    }
    return failures;
}

std::vector<PreconditionFailure> textMaskFailures(const PreparedSearchReplace & sr) {
    return textMaskFailures(sr.search);
}

std::vector<PreconditionFailure> checkPreconditions(const PreparedSearchReplace & sr, const cc::Alphabet * sourceEncoding) {
    std::vector<PreconditionFailure> failures = checkPreconditions(sr.search, sourceEncoding);
    for (PreconditionFailure & f : searchReplaceFailures(sr)) failures.push_back(std::move(f));
    return failures;
}

RE_PipelineBuilder::SelectedMatches RE_PipelineBuilder::selectMatches(const PreparedSearchReplace & sr, bool extendText,
                                                                      const std::vector<RE_Decision> & captureDecisions) {
    usePrepared(sr.search);
    mExtendText = extendText;
    RE * re = sr.search.re;
    ensurePrepared(re);
    mRE = applyModePasses(re, RE_Goal::SearchReplace);
    prepareExternals(mRE);
    // The starts of the matches, and their ends (last positions).
    std::vector<MatchStartsAlternative> plan;
    std::vector<UnsupportedStarts> unsupported;
    planMatchStarts(mRE, mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet, mModeOptions.reversal, plan, unsupported);
    // (The preconditions have been checked by applyModePasses.)
    assert(unsupported.empty());
    const EndsPlan endsPlan = planEnds(mRE, mCtxt.mCodeUnitAlphabet,
                                indexingAlphabetOf(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet));
    const cc::Alphabet * const indexing = indexingAlphabetOf(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet);
    std::vector<RE_Decision> decisions = startsDecisions(plan, unsupported, mCtxt.mCodeUnitAlphabet, indexing);
    decisions.push_back(endsDecision(endsPlan, mCtxt.mCodeUnitAlphabet, indexing));
    decisions.insert(decisions.end(), captureDecisions.begin(), captureDecisions.end());
    showPlan(RE_Goal::SearchReplace, decisions);
    StreamSet * const starts = mPB.CreateStreamSet(1);
    compileStarts(plan, starts);
    StreamSet * ends = mPB.CreateStreamSet(1);
    compileMatchEnds(endsPlan, ends);
    // (In the UTF-8 indexed mode, the ends of matches marked at the next
    // character are moved back a character, to the last code unit of their
    // own.)
    if (const unsigned offset = grepOffset(mRE, mCtxt.mIndexStream != nullptr)) {
        StreamSet * const shifted = mPB.CreateStreamSet(1);
        if (mCtxt.mIndexStream != nullptr) {
            mPB.CreateKernelCall<IndexedShiftBack>(mCtxt.mIndexStream, ends, shifted);
        } else {
            mPB.CreateKernelCall<ShiftBack>(ends, shifted, offset);
        }
        ends = shifted;
    }
    SelectedMatches m;
    m.ends = ends;
    m.selected = mPB.CreateStreamSet(1);
    m.covered = mPB.CreateStreamSet(1);
    m.keep = mPB.CreateStreamSet(1);
    // (The character after an unterminated last line that the index made with
    // the line breaks has, at the characters; made here, as a kernel whose
    // output is not read breaks the pipeline.)
    if (mIndexExtended && (mIndexEnd == nullptr)) {
        StreamSet * const end = mPB.CreateStreamSet(1, 1);
        mPB.CreateKernelCall<EndOfTextMark>(mSourceContext.source, end);
        mIndexEnd = mPB.CreateStreamSet(1, 1);
        FilterByMask(mPB, mU8Index, end, mIndexEnd);
    }
    StreamSet * const drop = mTextExtended ? mTextEnd : mIndexEnd;
    mPB.CreateKernelCall<LeftmostMatchSelection>(starts, ends, drop, m.selected, m.covered, m.keep);

    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("srStarts", starts);
        mPB.captureBitstream("srEnds", ends);
        mPB.captureBitstream("srSelected", m.selected);
        mPB.captureBitstream("srCovered", m.covered);
        mPB.captureBitstream("srKeep", m.keep);
    }
    return m;
}

// The boundaries found by the walk back from the ends of the matches: the
// cursor of the walk in each selected match, from its last character, before
// the steps and after each (a stream each).  After k characters, it is at the
// character before the boundary k characters back from the follow of the match
// (a character of the match, as the items before a backward boundary are not
// nullable).  A step over a run of a class shifts it back by one position of an
// index (see BackwardWalkPart), so a run may have any length.  Ends, Covered,
// Classes: over the characters.
StreamSet * RE_PipelineBuilder::backwardWalk(const re::CaptureWalk & walk, StreamSet * ends, StreamSet * covered,
                                             StreamSet * classes) {
    // (The steps after the last boundary found are not made.)
    unsigned last = 0;
    for (const re::CaptureWalk::CaptureBoundaries & c : walk.captures) {
        if (c.start.backward) last = std::max(last, c.start.at);
        if (c.follow.backward) last = std::max(last, c.follow.at);
    }
    std::vector<StreamSet *> parts;
    StreamSet * A = ends;
    StreamSet * B = covered;
    unsigned run = 0;
    for (unsigned i = 0; ; i++) {
        const bool first = (run == 0);
        std::vector<unsigned> lengths;
        for (; (i < last) && !walk.backSteps[i].run; i++) lengths.push_back(walk.backSteps[i].length);
        StreamSet * const cursors = mPB.CreateStreamSet(lengths.size() + 1);
        parts.push_back(cursors);
        if (i == last) {
            mPB.CreateKernelCall<BackwardWalkPart>(first, lengths, A, B, cursors);
            break;
        }
        StreamSet * const index = mPB.CreateStreamSet(1);
        StreamSet * const moved = mPB.CreateStreamSet(1);
        StreamSet * const stay = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<BackwardWalkPart>(first, lengths, A, B, cursors, run++, classes, index, moved, stay);
        A = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<IndexedShiftBack>(index, moved, A);
        B = stay;
    }
    StreamSet * const cursors = (parts.size() == 1) ? parts[0] : streamutils::Select(mPB, parts);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBixNum("srBackwardCursors", cursors);
    }
    return cursors;
}

StreamSet * RE_PipelineBuilder::captureBoundaries(const re::CaptureWalk & walk, const SelectedMatches & m) {
    // On UTF-8 code units (byte mode or the UTF-8 indexed mode): the walk
    // over the characters, at their first code units (the starts of the
    // selected matches are first code units, their ends last code units:
    // moved to the first code units of their characters), with the classes of
    // its runs at the first code units of their characters; the boundaries
    // spread back to the first code units.
    if ((mCtxt.mCodeUnitAlphabet == &cc::UTF8) && (mCtxt.mMultiplexed == nullptr)) {
        StreamSet * const basis = codeUnitBasis();
        StreamSet * const firsts = mPB.CreateStreamSet(1);
        StreamSet * const endFirsts = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<UTF8CharacterView>(basis, m.ends, firsts, endFirsts);
        auto atCharacters = [&](StreamSet * s) {
            StreamSet * const c = mPB.CreateStreamSet(s->getNumElements());
            FilterByMask(mPB, firsts, s, c);
            return c;
        };
        StreamSet * const starts = mPB.CreateStreamSet(1);
        StreamSet * const ends = mPB.CreateStreamSet(1);
        StreamSet * const covered = mPB.CreateStreamSet(1);
        FilterByMask(mPB, firsts, {m.selected, endFirsts, m.covered}, {starts, ends, covered});
        auto runClasses = [&](const std::vector<re::CaptureWalk::Step> & steps) {
            std::vector<re::CC *> runs;
            for (const re::CaptureWalk::Step & step : steps) if (step.run) runs.push_back(step.run);
            if (runs.empty()) return starts;      // (unused without runs)
            StreamSet * const codeUnitClasses = mPB.CreateStreamSet(runs.size());
            mPB.CreateKernelCall<CharClassesKernel>(runs, basis, codeUnitClasses, pablo::BitMovementMode::LookAhead);
            return atCharacters(codeUnitClasses);
        };
        StreamSet * const classes = runClasses(walk.steps);
        StreamSet * const backward = walk.hasBackward() ? backwardWalk(walk, ends, covered, runClasses(walk.backSteps)) : nullptr;
        StreamSet * const charMarks = mPB.CreateStreamSet(2 * walk.captures.size());
        mPB.CreateKernelCall<CaptureBoundaries>(walk, classes, starts, ends, covered, backward, charMarks, true);
        StreamSet * const marks = mPB.CreateStreamSet(2 * walk.captures.size());
        SpreadByMask(mPB, firsts, charMarks, marks);
        return marks;
    }
    if (clusterUnits()) {
        // Likewise over the clusters, at their first characters.
        StreamSet * const firsts = mCharacters->clusterStarts;
        SelectedMatches c;
        c.selected = mPB.CreateStreamSet(1);
        c.ends = mPB.CreateStreamSet(1);
        c.covered = mPB.CreateStreamSet(1);
        FilterByMask(mPB, firsts, {m.selected, m.covered}, {c.selected, c.covered});
        FilterByMask(mPB, mCtxt.mIndexStream, m.ends, c.ends);
        StreamSet * const marks = mPB.CreateStreamSet(2 * walk.captures.size());
        SpreadByMask(mPB, firsts, captureBoundaries(walk, textAtClusters().source, c), marks);
        return marks;
    }
    if (mCtxt.mCodeUnitAlphabet != &cc::Unicode) {
        llvm::report_fatal_error("the boundaries of captures require full Unicode indexing (see prepareSearchReplace)");
    }
    return captureBoundaries(walk, mCtxt.mCodeUnitStream, m);
}

StreamSet * RE_PipelineBuilder::captureBoundaries(const re::CaptureWalk & walk, StreamSet * text, const SelectedMatches & m) {
    // The classes of the runs of the walk, as compiled over the code units.
    re::CaptureWalk codeUnitWalk = walk;
    for (re::CaptureWalk::Step & step : codeUnitWalk.steps) if (step.run) step.run = codeUnitCC(step.run);
    for (re::CaptureWalk::Step & step : codeUnitWalk.backSteps) if (step.run) step.run = codeUnitCC(step.run);
    StreamSet * backward = nullptr;
    if (walk.hasBackward()) {
        unsigned runs = 0;
        for (const re::CaptureWalk::Step & step : walk.backSteps) if (step.run) runs++;
        StreamSet * classes = m.ends;      // (unused without runs)
        if (runs) {
            classes = mPB.CreateStreamSet(runs);
            mPB.CreateKernelCall<BackwardWalkClasses>(codeUnitWalk, text, classes);
        }
        backward = backwardWalk(walk, m.ends, m.covered, classes);
    }
    StreamSet * const marks = mPB.CreateStreamSet(2 * walk.captures.size());
    mPB.CreateKernelCall<CaptureBoundaries>(codeUnitWalk, text, m.selected, m.ends, m.covered, backward, marks);
    return marks;
}

void RE_PipelineBuilder::captureSpansPipeline(const PreparedSearchReplace & sr, const std::vector<std::string> & captures,
                                              StreamSet * spans) {
    if (sr.search.options.goal != RE_Goal::SearchReplace) {
        llvm::report_fatal_error("captureSpansPipeline: the search pattern must be prepared with prepareSearchReplace");
    }
    reportFailures(searchReplaceFailures(sr));
    const SearchReplacePlan plan = planCaptureSpans(sr, captures);
    if (!plan.walked) {
        reportFailures({PreconditionFailure{RE_Goal::SearchReplace, plan.walkConstruct, plan.walkReason}});
    }
    const SelectedMatches m = selectMatches(sr, true, searchReplaceDecisions(plan, sr.search.re, false));
    StreamSet * const marks = captureBoundaries(plan.walk, m);
    mPB.CreateKernelCall<CaptureSpans>(marks, spans);
}

// The result in the form of its shape (see searchReplaceCodeUnitsPipeline):
// written by the strategies where it is the basis bits of the code units (or,
// by the rearrangement, UTF-8), else converted from the code units.
RE_PipelineBuilder::ReplacedText RE_PipelineBuilder::replaceMatches(const PreparedSearchReplace & sr, bool follows,
                                                                    bool replaced, StreamSet * result,
                                                                    kernel::PositionMap * positions) {
    const bool bytesOut = result && (result->getNumElements() == 1) && (result->getFieldWidth() == 8);
    const bool basisOut = result && (result->getFieldWidth() == 1) &&
                          ((result->getNumElements() == 8) || (result->getNumElements() == 21));
    if (result && !bytesOut && !basisOut) {
        llvm::report_fatal_error("searchReplaceCodeUnitsPipeline: the result must be the bytes of UTF-8 (<1 x i8>), "
                                 "or the basis bits of UTF-8 (8 streams) or of codepoints (21 streams)");
    }
    ReplacedText r = replaceMatchesInCodeUnits(sr, follows, replaced, result, positions);
    if ((result == nullptr) || (r.text == result)) return r;
    if ((r.text->getNumElements() == 21) && (bytesOut || (result->getNumElements() == 8))) {
        // Codepoints to UTF-8: the follows of the result, and the changes to
        // the positions, at the final code units of the characters (the code
        // units before the final one of a character inserted before it, with
        // its bit).
        StreamSet * const u8basis = bytesOut ? mPB.CreateStreamSet(8) : result;
        StreamSet * const u8final = mPB.CreateStreamSet(1);
        U21_to_UTF8(mPB, r.text, u8basis, mPB.CreateStreamSet(1), u8final);
        auto toBytes = [&](StreamSet * s) {
            StreamSet * const x = mPB.CreateStreamSet(1);
            SpreadByMask(mPB, u8final, s, x);
            return x;
        };
        if (r.follows) r.follows = toBytes(r.follows);
        if (r.replaced) r.replaced = toBytes(r.replaced);
        if (positions) positions->insert(u8final, kernel::PositionMap::Inserted::InheritNext, 3);
        if (bytesOut) {
            mPB.CreateKernelCall<P2SKernel>(u8basis, result);
            r.bytes = result;
        }
    } else if ((r.text->getNumElements() == 8) && bytesOut) {
        mPB.CreateKernelCall<P2SKernel>(r.text, result);
        r.bytes = result;
    } else {
        llvm::report_fatal_error("searchReplaceCodeUnitsPipeline: a result of codepoints from UTF-8 code units is not "
                                 "supported");
    }
    r.text = result;
    return r;
}

RE_PipelineBuilder::ReplacedText RE_PipelineBuilder::replaceMatchesInCodeUnits(const PreparedSearchReplace & sr,
                                                                               bool follows, bool replaced,
                                                                               StreamSet * target,
                                                                               kernel::PositionMap * positions) {
    if (sr.search.options.goal != RE_Goal::SearchReplace) {
        llvm::report_fatal_error("search and replace: the search pattern must be prepared with prepareSearchReplace");
    }
    reportFailures(searchReplaceFailures(sr));
    // The replacement: literal pieces around references to captures, in the
    // order of the captures (see the preconditions).
    // The captures, found by the walk, and those moved back (see
    // SearchReplacePlan).
    const SearchReplacePlan srPlan = planSearchReplace(sr);
    const std::vector<std::u32string> & pieces = srPlan.pieces;
    const unsigned n = srPlan.references.size();
    const re::CaptureWalk & walk = srPlan.walk;
    const ReferencePlan & plan = srPlan.rotations;
    // With references, a piece may be inserted before the follow of a
    // match, which must be a position of the text: without match regions,
    // the text is extended by one.
    mNeedsCodepoints = true;
    SelectedMatches m = selectMatches(sr, n > 0, searchReplaceDecisions(srPlan, sr.search.re, true));
    const bool utf8Units = (mCtxt.mCodeUnitAlphabet == &cc::UTF8);
    if (!mTextExtended && (clusterUnits() || ((utf8Units || (mCtxt.mCodeUnitAlphabet == &cc::Unicode)) && (mCtxt.mMultiplexed == nullptr)))) {
        // The positions kept are those of the code units: the streams of the
        // matches may have a position after the text (where a lookahead was
        // tested, a(?=b)), which is not a code unit to keep.
        // (For UTF-8, the positions other than the one after the text.)
        StreamSet * units = mPB.CreateStreamSet(1);
        if (utf8Units) {
            StreamSet * const end = mPB.CreateStreamSet(1, 1);
            mPB.CreateKernelCall<EndOfTextMark>(mCtxt.mCodeUnitStream, end);
            Invert(mPB, end, units);
        } else if (clusterUnits()) {
            mPB.CreateKernelFamilyCall<CharClassesKernel>(std::vector<re::CC *>{makeCC(0, UCD::UNICODE_MAX, &cc::Unicode)}, charactersOfClusters(), units);
        } else {
            compileClasses(std::vector<re::CC *>{makeCC(0, UCD::UNICODE_MAX, &cc::Unicode)}, units, mCtxt.mCodeUnitStream);
        }
        StreamSet * const keep = mPB.CreateStreamSet(1);
        AndCombine(mPB, m.keep, units, keep);
        m.keep = keep;
    }
    if ((follows || replaced) && (mCtxt.mMatchFollows == nullptr)) {
        llvm::report_fatal_error("searchReplacePipeline: the follows of the result require match regions");
    }
    // (None for the whole match alone.)
    StreamSet * marks = !walk.captures.empty() ? captureBoundaries(walk, m) : nullptr;
    const bool utf8 = (mCtxt.mCodeUnitAlphabet == &cc::UTF8);
    // (Of grapheme clusters, the code units are codes: the text is that of the characters.)
    StreamSet * text = utf8 ? codeUnitBasis() : clusterUnits() ? charactersOfClusters() : mCtxt.mCodeUnitStream;
    // The result wanted (see replaceMatches): the basis bits of the code
    // units, written by every strategy; UTF-8 (its bytes, or its basis bits
    // from codepoints), by the rearrangement only.
    StreamSet * const result = (target && (target->getFieldWidth() == 1) &&
                                (target->getNumElements() == text->getNumElements())) ? target : nullptr;
    StreamSet * const utf8Out = (target && ((target->getFieldWidth() == 8) ||
                                            (!utf8 && (target->getNumElements() == 8)))) ? target : nullptr;
    // The changes to the positions of the source (see
    // searchReplaceCodeUnitsPipeline): the position after the text, where it
    // is extended (outside the matches).  (Rotations only move text within
    // matches.)
    if (positions && mTextExtended) {
        StreamSet * const end = mPB.CreateStreamSet(1, 1);
        mPB.CreateKernelCall<EndOfTextMark>(mSourceContext.source, end);
        StreamSet * const notEnd = mPB.CreateStreamSet(1, 1);
        Invert(mPB, end, notEnd);
        positions->insert(notEnd, kernel::PositionMap::Inserted::Out);
    }
    // A source of UTF-8 with full Unicode indexing: from its code units to its
    // characters, at their final code units (the changes that follow are to
    // the characters, see searchReplaceCodeUnitsPipeline).
    if (positions && (mSourceContext.encoding == &cc::UTF8) && mUsesUnicodeIndexing) {
        positions->remove(mU8Index);
    }
    if (srPlan.rearranged && ((mCtxt.mMultiplexed == nullptr) || clusterUnits())) {
        return rearrangeReferences(pieces, srPlan.regionOrder, m, marks, text, follows, replaced, result, utf8Out,
                                   positions);
    }
    if (srPlan.sorted || srPlan.rearranged) {
        return sortReferences(pieces, srPlan.capture, m, marks, text, follows, replaced, result, positions);
    }
    // The captures moved back rotated into place, in each selected match
    // (within the match: its coverage and the positions kept outside the
    // matches are unchanged), with the marks of the captures after the
    // rotation: the references are then in the order of the captures.
    // The minimum length of the match before each capture: after a rotation, the
    // capture moved has that of its destination, and is before those shifted.
    std::vector<int> prefixMin;
    for (const re::CaptureWalk::CaptureBoundaries & c : walk.captures) prefixMin.push_back(c.prefixMinLength);
    for (const Rotation & r : plan.rotations) {
        prefixMin[r.moved] = prefixMin[r.destination];
        for (const unsigned x : r.shifted) prefixMin[x] += r.region ? 1 : r.length;     // (a region move: nonempty)
        // A region move: the region taken out (FilterByMask) and put into as
        // many positions inserted after the capture moved (InsertionSpreadMask,
        // MergeByMask), with the starts and coverage of the captures that move.
        if (r.region) {
            StreamSet * const x = mPB.CreateStreamSet(1);
            StreamSet * const jStart = mPB.CreateStreamSet(1);
            StreamSet * const j = mPB.CreateStreamSet(1);
            StreamSet * const jEnd = mPB.CreateStreamSet(1);
            StreamSet * const data = mPB.CreateStreamSet(2 * (r.shifted.size() + 1));
            mPB.CreateKernelCall<RegionMovePrepare>(r, marks, x, jStart, j, jEnd, data);
            StreamSet * const index = mPB.CreateStreamSet(6);
            mPB.CreateKernelCall<RunIndex>(x, index);
            StreamSet * const counts = mPB.CreateStreamSet(7);
            mPB.CreateKernelCall<RegionMoveCounts>(x, index, jStart, j, jEnd, counts);
            StreamSet * const rest = mPB.CreateStreamSet(1);
            Invert(mPB, x, rest);
            // The text and the marks: the region, and the others with the counts.
            auto sameSize = [&](StreamSet * s) {return mPB.CreateStreamSet(s->getNumElements());};
            StreamSet * const restCounts = sameSize(counts);
            StreamSet * const textX = sameSize(text);
            StreamSet * const dataX = sameSize(data);
            FilterByMask(mPB, x, {text, data}, {textX, dataX});
            StreamSet * const textRest = sameSize(text);
            StreamSet * const dataRest = sameSize(data);
            FilterByMask(mPB, rest, {counts, text, data}, {restCounts, textRest, dataRest});
            StreamSet * const spreadMask = mPB.CreateStreamSet(1);
            InsertionSpreadMask(mPB, restCounts, spreadMask, kernel::InsertPosition::After);
            StreamSet * const inserted = mPB.CreateStreamSet(1);
            Invert(mPB, spreadMask, inserted);
            auto merge = [&](StreamSet * extracted, StreamSet * others) {
                StreamSet * const merged = sameSize(others);
                MergeByMask(mPB, inserted, extracted, others, merged);
                return merged;
            };
            text = merge(textX, textRest);
            StreamSet * const movedMarks = mPB.CreateStreamSet(marks->getNumElements());
            mPB.CreateKernelCall<RegionMoveMarks>(r, marks, merge(dataX, dataRest), movedMarks);
            marks = movedMarks;
            continue;
        }
        // The streams carried back: the basis bits of the text, or the codes
        // of the characters (none if each position has one character).
        const unsigned carried = r.multiplexed() ? r.bits : text->getNumElements();
        StreamSet * const index = mPB.CreateStreamSet(1);
        StreamSet * back = (carried > 0) ? mPB.CreateStreamSet(carried) : nullptr;
        mPB.CreateKernelCall<RotationPrepare>(r, marks, text, index, back);
        for (unsigned k = 0; back && (k < r.length); k++) {
            StreamSet * const shifted = mPB.CreateStreamSet(carried);
            mPB.CreateKernelCall<IndexedShiftBack>(index, back, shifted);
            back = shifted;
        }
        StreamSet * const rotated = mPB.CreateStreamSet(text->getNumElements());
        StreamSet * const rotatedMarks = mPB.CreateStreamSet(marks->getNumElements());
        mPB.CreateKernelCall<RotationMerge>(r, marks, text, back, rotated, rotatedMarks);
        text = rotated;
        marks = rotatedMarks;
    }
    // Each match is deleted but for the captures referenced, which stay in
    // place, and each literal piece is inserted before an anchor: piece j
    // before the start of the capture of reference j, and the last piece
    // before the follow of the match (or before its start, without
    // references).  The pieces inserted before one position are those of the
    // match that it follows, then those of the match that it is in: they are
    // given slots in that order, and a block of all the slots is inserted
    // before each anchor, of which only the pieces anchored there are kept.
    // The start of a capture whose prefix in the match (after the rotations)
    // is not nullable is never the start of a match: if it is the follow of a match,
    // it is that of its own match.  (The start of a capture whose prefix is
    // nullable may be the start of its match, and the follow of the previous
    // match: its pieces are inserted after those of the previous match.)
    auto codeUnits = [&](const std::u32string & s) {
        std::vector<unsigned> units;
        if (utf8) {
            for (const char c : toUTF8String(s)) units.push_back(static_cast<unsigned char>(c));
        } else {
            units.assign(s.begin(), s.end());
        }
        return units;
    };
    using Anchor = ReplacementSlot::Anchor;
    using When = ReplacementSlot::When;
    std::vector<ReplacementSlot> followSlots, inMatchSlots;
    for (unsigned j = 0; j <= n; j++) {
        if (pieces[j].empty()) continue;
        const std::vector<unsigned> units = codeUnits(pieces[j]);
        if (j < n) {
            if (prefixMin[j] > 0) {
                followSlots.push_back(ReplacementSlot{Anchor::CaptureStart, j, When::AtFollow, units});
                inMatchSlots.push_back(ReplacementSlot{Anchor::CaptureStart, j, When::NotAtFollow, units});
            } else {
                inMatchSlots.push_back(ReplacementSlot{Anchor::CaptureStart, j, When::Always, units});
            }
        } else if (n == 0) {
            inMatchSlots.push_back(ReplacementSlot{Anchor::Start, 0, When::Always, units});
        } else {
            followSlots.push_back(ReplacementSlot{Anchor::Follow, 0, When::Always, units});
        }
    }
    std::vector<ReplacementSlot> slots(followSlots);
    slots.insert(slots.end(), inMatchSlots.begin(), inMatchSlots.end());
    unsigned size = 0;
    for (const ReplacementSlot & s : slots) size += s.units.size();
    StreamSet * keep = m.keep;
    StreamSet * flags = nullptr;
    StreamSet * any = nullptr;
    if (marks || !slots.empty()) {
        keep = mPB.CreateStreamSet(1);
        if (!slots.empty()) {
            flags = mPB.CreateStreamSet(slots.size());
            any = mPB.CreateStreamSet(1);
        }
        mPB.CreateKernelCall<ReplacementAnchors>(slots, m.selected, m.ends, m.covered, m.keep, marks, keep, flags, any);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            if (marks) mPB.captureBixNum("srCaptureMarks", marks);
            if (flags) mPB.captureBixNum("srSlotFlags", flags);
        }
    }
    StreamSet * matchedFollows = nullptr;
    if (replaced) {
        matchedFollows = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<MatchedLinesKernel>(m.selected, mCtxt.mMatchFollows, matchedFollows);
    }
    if (mCtxt.mMultiplexed && !clusterUnits()) {
        llvm::report_fatal_error("RE_PipelineBuilder: the text of a replacement needs the codepoints, not a multiplexed basis");
    }
    StreamSet * resultFollows = follows ? mCtxt.mMatchFollows : nullptr;
    StreamSet * resultReplaced = matchedFollows;
    // The blocks of slots inserted and filled.
    if (size > 0) {
        unsigned bits = 0;
        while ((size >> bits) != 0) bits++;
        StreamSet * const counts = mPB.CreateStreamSet(bits);
        mPB.CreateKernelCall<ConstantCount>(any, size, counts);
        StreamSet * const spreadMask = mPB.CreateStreamSet(1);
        InsertionSpreadMask(mPB, counts, spreadMask, kernel::InsertPosition::Before);
        auto spread = [&](StreamSet * s) {
            StreamSet * const x = mPB.CreateStreamSet(s->getNumElements());
            SpreadByMask(mPB, spreadMask, s, x);
            return x;
        };
        text = spread(text);
        keep = spread(keep);
        // (The text inserted lies within the matches replaced.)
        if (positions) positions->insert(spreadMask, kernel::PositionMap::Inserted::In);
        flags = spread(flags);
        if (resultFollows) resultFollows = spread(resultFollows);
        if (resultReplaced) resultReplaced = spread(resultReplaced);
        StreamSet * const filled = mPB.CreateStreamSet(text->getNumElements());
        StreamSet * const kept = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<FillSlots>(slots, size, text, keep, flags, filled, kept);
        text = filled;
        keep = kept;
    }
    std::vector<StreamSet *> unfiltered;
    std::vector<StreamSet *> allFiltered;
    auto filtered = [&](StreamSet * s, StreamSet * f) {
        if (f == nullptr) f = mPB.CreateStreamSet(s->getNumElements());
        unfiltered.push_back(s);
        allFiltered.push_back(f);
        return f;
    };
    ReplacedText r;
    r.text = filtered(text, result);
    if (positions) positions->remove(keep);
    if (resultFollows) r.follows = filtered(resultFollows, nullptr);
    if (resultReplaced) r.replaced = filtered(resultReplaced, nullptr);
    FilterByMask(mPB, keep, unfiltered, allFiltered);
    return r;
}

// The references assembled by sorting each selected match (SearchReplacePlan::
// sorted): before each position of a match, a copy of its text for each
// reference but the last (the position itself), and before its start, a
// separator and the code units of the literal pieces (ReferenceLayout).  The
// copies within the text referred to by their references are kept, each with
// the key 2j + 1 for reference j, and the code units of piece j with the key
// 2j (ReferenceExpand).  Each match, a run of the positions kept (between
// separators), is sorted stably by the keys (SortRuns): the text of each
// reference is then in its place, in order, after its piece.  The separators
// are deleted.  (Copies, any order of the references, captures within
// others, the whole match.)
RE_PipelineBuilder::ReplacedText RE_PipelineBuilder::sortReferences(const std::vector<std::u32string> & pieces,
                                                                    const std::vector<int> & capture,
                                                                    const SelectedMatches & m, StreamSet * marks,
                                                                    StreamSet * text, bool follows, bool replaced,
                                                                    StreamSet * result, kernel::PositionMap * positions) {
    const bool utf8 = (mCtxt.mCodeUnitAlphabet == &cc::UTF8);
    const unsigned n = capture.size();
    std::vector<std::pair<unsigned, unsigned>> units;     // (code unit, key)
    for (unsigned j = 0; j <= n; j++) {
        if (utf8) {
            for (const char c : toUTF8String(pieces[j])) units.emplace_back(static_cast<unsigned char>(c), 2 * j);
        } else {
            for (const char32_t c : pieces[j]) units.emplace_back(static_cast<unsigned>(c), 2 * j);
        }
    }
    const unsigned S = units.size();
    auto bitsOf = [](unsigned v) {unsigned b = 0; while ((v >> b) != 0) b++; return std::max(b, 1u);};
    StreamSet * const props = mPB.CreateStreamSet(3 + n);
    StreamSet * const counts = mPB.CreateStreamSet(bitsOf(n + S));
    mPB.CreateKernelCall<ReferenceLayout>(capture, S, m.selected, m.covered, m.keep, marks, props, counts);
    StreamSet * const spreadMask = mPB.CreateStreamSet(1);
    InsertionSpreadMask(mPB, counts, spreadMask, kernel::InsertPosition::Before);
    auto spread = [&](StreamSet * s) {
        StreamSet * const x = mPB.CreateStreamSet(s->getNumElements());
        SpreadByMask(mPB, spreadMask, s, x);
        return x;
    };
    // Filter streams by a mask, all by one FilterByMask, and replace them.
    auto filter = [&](StreamSet * mask, const std::vector<StreamSet **> & streams) {
        std::vector<StreamSet *> from;
        std::vector<StreamSet *> to;
        for (StreamSet ** s : streams) {
            if (*s == nullptr) continue;
            from.push_back(*s);
            to.push_back(mPB.CreateStreamSet((*s)->getNumElements()));
            *s = to.back();
        }
        FilterByMask(mPB, mask, from, to);
    };
    // (The text inserted lies within the matches replaced.)
    if (positions) positions->insert(spreadMask, kernel::PositionMap::Inserted::In);
    StreamSet * out = mPB.CreateStreamSet(text->getNumElements());
    StreamSet * keys = mPB.CreateStreamSet(bitsOf(2 * n));
    StreamSet * const kept = mPB.CreateStreamSet(1);
    StreamSet * runs = mPB.CreateStreamSet(1);
    StreamSet * sep = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<ReferenceExpand>(n, units, spread(text), spreadMask, spread(props), out, keys, kept, runs, sep);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        if (marks) mPB.captureBixNum("srCaptureMarks", marks);
        mPB.captureBixNum("srSortKeys", keys);
        mPB.captureBitstream("srSortRuns", runs);
    }
    StreamSet * resultFollows = follows ? mCtxt.mMatchFollows : nullptr;
    StreamSet * resultReplaced = nullptr;
    if (replaced) {
        resultReplaced = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<MatchedLinesKernel>(m.selected, mCtxt.mMatchFollows, resultReplaced);
    }
    if (resultFollows) resultFollows = spread(resultFollows);
    if (resultReplaced) resultReplaced = spread(resultReplaced);
    filter(kept, {&out, &keys, &runs, &sep, &resultFollows, &resultReplaced});
    if (positions) positions->remove(kept);
    StreamSet * const sorted = mPB.CreateStreamSet(text->getNumElements());
    SortRuns(mPB, runs, keys, out, sorted);
    StreamSet * const notSep = mPB.CreateStreamSet(1);
    Invert(mPB, sep, notSep);
    if (result && (result->getNumElements() != text->getNumElements())) {
        llvm::report_fatal_error("searchReplaceCodeUnitsPipeline: the result must have the basis bits of the code units "
                                 "of the source (8 for UTF-8, 21 for Unicode)");
    }
    ReplacedText r;
    r.text = result ? result : mPB.CreateStreamSet(sorted->getNumElements());
    std::vector<StreamSet *> last{sorted};
    std::vector<StreamSet *> lastFiltered{r.text};
    auto filterLast = [&](StreamSet * s) {
        last.push_back(s);
        lastFiltered.push_back(mPB.CreateStreamSet(1));
        return lastFiltered.back();
    };
    if (resultFollows) r.follows = filterLast(resultFollows);
    if (resultReplaced) r.replaced = filterLast(resultReplaced);
    FilterByMask(mPB, notSep, last, lastFiltered);
    if (positions) positions->remove(notSep);
    return r;
}

// The references assembled by rearranging the captures of each selected
// match as the regions of a record (SearchReplacePlan::rearranged, --capture-
// replace=rearrange): the capture of each reference is a
// region, with the piece before the reference in the replacement inserted
// before its start, and the last piece after the end of the capture of the
// last reference (RegionLayout, RegionExpand); the text of the matches outside
// the captures is deleted.  The regions of each match, marked by their starts
// and follows (RegionFollows), are put in the order of the references
// (RegionRearrangementKernel, on the code units: bytes, or 32 bits for
// Unicode): piece 0, reference 0, piece 1, ..., the last piece.  The kernel
// writes the text outside the regions too (in place), so the result is its
// output, transposed.  With utf8Out given (the bytes of UTF-8, or with Unicode
// code units also their basis bits), the result is written there (with Unicode
// code units, the kept text encoded first and the regions rearranged on its
// bytes), and its follows and the changes to the positions are at the
// positions of the bytes.  (No copies, nor the whole match.)
RE_PipelineBuilder::ReplacedText RE_PipelineBuilder::rearrangeReferences(const std::vector<std::u32string> & pieces,
                                                                         const std::vector<unsigned> & regionOrder,
                                                                         const SelectedMatches & m, StreamSet * marks,
                                                                         StreamSet * text, bool follows, bool replaced,
                                                                         StreamSet * result, StreamSet * utf8Out,
                                                                         kernel::PositionMap * positions) {
    const unsigned n = regionOrder.size();
    const bool utf8 = (mCtxt.mCodeUnitAlphabet == &cc::UTF8);
    const unsigned width = utf8 ? 8 : 21;
    auto bitsOf = [](unsigned v) {unsigned b = 0; while ((v >> b) != 0) b++; return std::max(b, 1u);};
    if (text->getNumElements() != width || (result && (result->getNumElements() != width))) {
        llvm::report_fatal_error("searchReplaceCodeUnitsPipeline: the result must have the basis bits of the code units "
                                 "of the source (8 for UTF-8, 21 for Unicode)");
    }
    // The code units of the pieces.
    std::vector<std::vector<unsigned>> pieceUnits(n + 1);
    std::vector<unsigned> lengths(n + 1);
    for (unsigned t = 0; t <= n; t++) {
        if (utf8) {
            for (const char c : toUTF8String(pieces[t])) pieceUnits[t].push_back(static_cast<unsigned char>(c));
        } else {
            for (const char32_t c : pieces[t]) pieceUnits[t].push_back(static_cast<unsigned>(c));
        }
        lengths[t] = pieceUnits[t].size();
    }
    const unsigned maxCount = *std::max_element(lengths.begin(), lengths.begin() + n) + lengths[n];
    // The regions, with the pieces inserted (without pieces, no position is
    // inserted), and the text outside the matches.
    StreamSet * const props = mPB.CreateStreamSet(4 + n);
    StreamSet * const counts = mPB.CreateStreamSet(bitsOf(maxCount));
    mPB.CreateKernelCall<RegionLayout>(lengths, m.covered, m.keep, marks, props, counts);
    StreamSet * const spreadMask = mPB.CreateStreamSet(1);
    InsertionSpreadMask(mPB, counts, spreadMask, kernel::InsertPosition::Before);
    auto spread = [&](StreamSet * s) {
        StreamSet * const x = mPB.CreateStreamSet(s->getNumElements());
        SpreadByMask(mPB, spreadMask, s, x);
        return x;
    };
    // (The pieces inserted lie within the matches replaced.  The rearrangement
    // in place permutes the positions within each match only: a stream of the
    // client's constant over each match stays in step, see
    // searchReplaceCodeUnitsPipeline.)
    if (positions) positions->insert(spreadMask, kernel::PositionMap::Inserted::In);
    StreamSet * out = mPB.CreateStreamSet(width);
    StreamSet * const kept = mPB.CreateStreamSet(1);
    StreamSet * rec = mPB.CreateStreamSet(1);
    StreamSet * starts = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<RegionExpand>(pieceUnits, std::max(maxCount, 1u), spreadMask, spread(text), spread(props),
                                       out, kept, rec, starts);
    // (Those kept, all by one FilterByMask.)
    std::vector<StreamSet *> expanded;
    std::vector<StreamSet *> filtered;
    auto filter = [&](StreamSet * s) {
        expanded.push_back(s);
        filtered.push_back(mPB.CreateStreamSet(s->getNumElements()));
        return filtered.back();
    };
    ReplacedText r;
    if (follows) r.follows = filter(spread(mCtxt.mMatchFollows));
    if (replaced) {
        StreamSet * const lines = mPB.CreateStreamSet(1);
        mPB.CreateKernelCall<MatchedLinesKernel>(m.selected, mCtxt.mMatchFollows, lines);
        r.replaced = filter(spread(lines));
    }
    out = filter(out);
    rec = filter(rec);
    starts = filter(starts);
    FilterByMask(mPB, kept, expanded, filtered);
    if (positions) positions->remove(kept);
    StreamSet * const regionFollows = mPB.CreateStreamSet(1);
    mPB.CreateKernelCall<RegionFollows>(rec, starts, regionFollows);
    // With Unicode code units, the regions rearranged as UTF-8 bytes (u8out):
    // the text encoded in UTF-8, the starts and follows of the regions spread
    // to the first bytes of their characters, and the regions rearranged as
    // bytes, in place (each record keeps its place and length in bytes too).
    // As the result (asResult), the follows of the result and the changes to
    // the positions at the final bytes of the characters.
    auto rearrangeBytes = [&](StreamSet * u8out, bool asResult) {
        StreamSet * const u8basis = mPB.CreateStreamSet(8);
        StreamSet * const u8initial = mPB.CreateStreamSet(1);
        StreamSet * const u8final = mPB.CreateStreamSet(1);
        U21_to_UTF8(mPB, out, u8basis, u8initial, u8final);
        auto toBytes = [&](StreamSet * mask, StreamSet * s) {
            StreamSet * const x = mPB.CreateStreamSet(1);
            SpreadByMask(mPB, mask, s, x);
            return x;
        };
        StreamSet * const u8starts = toBytes(u8initial, starts);
        StreamSet * const u8follows = toBytes(u8initial, regionFollows);
        if (asResult) {
            if (r.follows) r.follows = toBytes(u8final, r.follows);
            if (r.replaced) r.replaced = toBytes(u8final, r.replaced);
            if (positions) positions->insert(u8final, kernel::PositionMap::Inserted::InheritNext, 3);
        }
        StreamSet * const u8units = mPB.CreateStreamSet(1, 8);
        mPB.CreateKernelCall<P2SKernel>(u8basis, u8units);
        mPB.CreateKernelCall<RegionRearrangementKernel>(n, regionOrder, u8starts, u8follows, u8units, u8out, true);
        if (asResult && LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            mPB.captureBitstream("srRegionStarts", u8starts);
            mPB.captureBitstream("srRegionFollows", u8follows);
        }
    };
    // With Unicode code units and UTF-8 wanted (its bytes, or their basis
    // bits): the regions rearranged as bytes.
    if (!utf8 && utf8Out) {
        const bool bytesOut = (utf8Out->getFieldWidth() == 8);
        StreamSet * const u8out = bytesOut ? utf8Out : mPB.CreateStreamSet(1, 8);
        rearrangeBytes(u8out, true);
        if (!bytesOut) mPB.CreateKernelCall<S2PKernel>(u8out, utf8Out);
        r.text = utf8Out;
        r.bytes = u8out;
        return r;
    }
    // The regions of each match rearranged in place, as the code units (bytes,
    // or 32 bits for Unicode): the whole text, each record keeping its place
    // and length.  On UTF-8, the bytes may be the result (utf8Out).
    StreamSet * const units = mPB.CreateStreamSet(1, utf8 ? 8 : 32);
    if (utf8) {
        mPB.CreateKernelCall<P2SKernel>(out, units);
    } else {
        mPB.CreateKernelCall<P2S21Kernel>(out, units);
    }
    StreamSet * const rearranged = (utf8 && utf8Out) ? utf8Out : mPB.CreateStreamSet(1, utf8 ? 8 : 32);
    mPB.CreateKernelCall<RegionRearrangementKernel>(n, regionOrder, starts, regionFollows, units, rearranged, true);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        mPB.captureBitstream("srRegions", rec);
        mPB.captureBitstream("srRegionStarts", starts);
        mPB.captureBitstream("srRegionFollows", regionFollows);
    }
    if (utf8) r.bytes = rearranged;
    if (utf8 && utf8Out) {
        r.text = utf8Out;
        return r;
    }
    r.text = result ? result : mPB.CreateStreamSet(width);
    if (utf8) {
        mPB.CreateKernelCall<S2PKernel>(rearranged, r.text);
    } else {
        mPB.CreateKernelCall<S2P_21Kernel>(rearranged, r.text);
        // (Also the bytes of UTF-8, built only to be removed from the pipeline
        // unless the client reads them, see searchReplaceCodeUnitsPipeline.)
        r.bytes = mPB.CreateStreamSet(1, 8);
        rearrangeBytes(r.bytes, false);
    }
    return r;
}

void RE_PipelineBuilder::searchReplacePipeline(const PreparedSearchReplace & sr, StreamSet * output,
                                               StreamSet * follows, StreamSet * replaced) {
    // The bytes of the result, and its follows at their positions.
    ReplacedText r = replaceMatches(sr, follows != nullptr, replaced != nullptr, output);
    if (follows) mPB.CreateKernelCall<StreamSelect>(follows, Select(r.follows, {0}));
    if (replaced) mPB.CreateKernelCall<StreamSelect>(replaced, Select(r.replaced, {0}));
}

StreamSet * RE_PipelineBuilder::searchReplaceCodeUnitsPipeline(const PreparedSearchReplace & sr, StreamSet * result,
                                                               kernel::PositionMap * positions) {
    // (A source of UTF-8 with full Unicode indexing: the matches are replaced
    // in the codepoints decoded from it, its code units mapped to its
    // characters, at their final code units, see replaceMatchesInCodeUnits;
    // a result of UTF-8 is then encoded, see replaceMatches.)
    return replaceMatches(sr, false, false, result, positions).bytes;
}

namespace {
// The parts of an RE whose matches select match regions (see
// planRegionMatches): P(?=B) or P(?!B), for the alternatives P of before (none:
// the lookahead may be tested anywhere).
struct RegionMatch {
    std::vector<RE *> before;
    Name * lookahead = nullptr;
    bool negated = false;
    RE * beginning = nullptr;       // (see RegionTests)
};

struct RegionMatchPlan {
    std::vector<RegionMatch> reversed;
    std::vector<RE *> forward;      // the alternatives without a hard lookahead
};

// The hard lookaheads of an RE replaced by their definitions.
struct HardLookaheadExpander final : public RE_Transformer {
    HardLookaheadExpander() : RE_Transformer("HardLookaheadExpander") {}
    RE * transformName(Name * n) override {
        if (n->getFullName().compare(0, ReversedLookaheadPrefix.size(), ReversedLookaheadPrefix) == 0) return n->getDefinition();
        return n;
    }
};

void topLevelAlternatives(RE * re, std::vector<RE *> & alternatives) {
    if (Alt * const alt = dyn_cast<Alt>(re)) {
        for (RE * e : *alt) topLevelAlternatives(e, alternatives);
    } else if (Capture * const c = dyn_cast<Capture>(re)) {
        topLevelAlternatives(c->getCapturedRE(), alternatives);
    } else {
        alternatives.push_back(re);
    }
}

void topLevelItems(RE * re, std::vector<RE *> & items) {
    if (Seq * const seq = dyn_cast<Seq>(re)) {
        for (RE * e : *seq) topLevelItems(e, items);
    } else if (Capture * const c = dyn_cast<Capture>(re)) {
        topLevelItems(c->getCapturedRE(), items);
    } else {
        items.push_back(re);
    }
}

// Which match regions have a match of an RE with its hard lookaheads named (see
// ReversedLookaheadNamer), without the reversal of their starts back into the
// text.  An alternative P (?=B) S has a match in a region if and only if (?=B)
// and (?=S) hold after some match of P there.  A match of P and what follows it
// are in one region, and so are their marks after its reversal: the ends of
// P (?=S), found forward, are reversed with the text, and compared with the ends
// of the backward pass, where (?=B) or (?!B) holds.
//
// If S has hard lookaheads too, (?=(?=B)S) is matched backward as one RE, in
// which they are lookbehinds, with no reversal of their own.  S then matches
// only characters that B can also match, so that the windows reversed are no
// longer than those for B alone (see --reverse-region-limit).
//
// There are no more reversals of the text than lookaheads.  False if any
// alternative is not of this form (a hard lookahead within a repetition or
// another assertion).
bool planRegionMatches(RE * named, RegionMatchPlan & plan) {
    auto hardLookaheads = [](RE * re) {
        ReversedLookaheadGatherer g(&cc::Unicode, &cc::Unicode);
        g.inspectRE(re);
        return g.mLookaheads;
    };
    auto isHardName = [](RE * re) {
        Name * const n = dyn_cast<Name>(re);
        return n && (n->getFullName().compare(0, ReversedLookaheadPrefix.size(), ReversedLookaheadPrefix) == 0);
    };
    // Whether a part of the RE can be matched forward, by a pipeline of its own.
    auto matchesForward = [](RE * re) {
        return repetitionLimitFailures(re, RE_Goal::MatchEnds).empty() &&
               forwardFailures(re, &cc::Unicode, &cc::Unicode).empty();
    };
    // A lookahead of one position at a time, or with a forward strategy.
    auto isSoftLookahead = [&](RE * re) {
        Assertion * const a = dyn_cast<Assertion>(re);
        return a && (a->getKind() == Assertion::Kind::LookAhead) && hardLookaheads(a).empty();
    };
    std::map<std::string, RegionMatch> matches;
    std::vector<RE *> alternatives;
    topLevelAlternatives(named, alternatives);
    const size_t maxAlternatives = alternatives.size() + 16;
    // (By index: an alternative may be replaced by several, added at the end.)
    for (size_t i = 0; i < alternatives.size(); ++i) {
        RE * const a = alternatives[i];
        std::vector<RE *> items;
        topLevelItems(a, items);
        size_t first = 0;
        while ((first < items.size()) && !isHardName(items[first]) && hardLookaheads(items[first]).empty()) first++;
        if (first == items.size()) {
            plan.forward.push_back(a);
            continue;
        }
        // The simplifier divides a lookahead into those of the alternatives of its
        // body, some of them matched forward ((?=(?:a*b)*c) is (?=c)|(?=(?:a*b)+c)):
        // P (X|Y) S is P X S | P Y S.
        if (isa<Alt>(items[first])) {
            std::vector<RE *> choices;
            topLevelAlternatives(items[first], choices);
            for (RE * c : choices) {
                std::vector<RE *> chosen(items);
                chosen[first] = c;
                alternatives.push_back(makeSeq(chosen.begin(), chosen.end()));
            }
            if (alternatives.size() > maxAlternatives) return false;
            continue;
        }
        // A negative one is divided into several, tested at the same position, in
        // any order: those matched forward first.
        for (size_t next = first + 1; (next < items.size()) && isSoftLookahead(items[next]); ++next) {
            std::swap(items[first], items[next]);
            first = next;
        }
        // Several of them, matched in the same parts of the text: (?!B)(?!C) is
        // (?!B|C).
        auto matchable = [](RE * re, UCD::UnicodeSet & chars) {
            return matchableCodepoints(re, chars) && boundaryProperties(re).empty();
        };
        while ((first + 1 < items.size()) && isHardName(items[first]) && isHardName(items[first + 1])) {
            Assertion * const x = cast<Assertion>(cast<Name>(items[first])->getDefinition());
            Assertion * const y = cast<Assertion>(cast<Name>(items[first + 1])->getDefinition());
            UCD::UnicodeSet xChars, yChars;
            if ((x->getSense() != Assertion::Sense::Negative) || (y->getSense() != Assertion::Sense::Negative) ||
                hasReference(x) || hasReference(y) || !matchable(x, xChars) || !matchable(y, yChars) ||
                !(xChars == yChars)) break;
            RE * const either = makeAlt({x->getAsserted(), y->getAsserted()});
            if (!reversalFailure(either, &cc::Unicode).empty()) break;
            RE * const neither = makeAssertion(either, Assertion::Kind::LookAhead, Assertion::Sense::Negative);
            items[first] = makeName(ReversedLookaheadPrefix + kernel::Kernel::getStringHash(Printer_RE::PrintRE(neither)), neither);
            items.erase(items.begin() + first + 1);
        }
        // (Not within a repetition or an assertion, or matched forward after all.)
        if (!isHardName(items[first]) || hardLookaheads(items[first]).empty()) return false;
        Name * lookahead = cast<Name>(items[first]);
        Assertion * const assertion = cast<Assertion>(lookahead->getDefinition());
        RegionMatch m;
        m.negated = (assertion->getSense() == Assertion::Sense::Negative);
        m.beginning = assertion->getAsserted();
        std::vector<RE *> after(items.begin() + first + 1, items.end());
        while (!after.empty() && isNullable(after.back())) after.pop_back();
        std::vector<RE *> before(items.begin(), items.begin() + first);
        // (The references of the lookahead are to captures within it.)
        for (RE * e : before) if (hasReference(e)) return false;
        for (RE * e : after) if (hasReference(e)) return false;
        if (!after.empty()) {
            RE * const rest = makeSeq(after.begin(), after.end());
            if (hardLookaheads(rest).empty()) {
                before.push_back(makeAssertion(rest, Assertion::Kind::LookAhead, Assertion::Sense::Positive));
            } else {
                if (m.negated || hasReference(assertion)) return false;
                RE * const expanded = HardLookaheadExpander().transformRE(rest);
                LookbehindFinder lookbehinds;
                lookbehinds.inspectRE(expanded);
                UCD::UnicodeSet restChars, bodyChars;
                if (lookbehinds.mFound || !matchable(expanded, restChars) || !matchable(assertion, bodyChars) ||
                    !(restChars - bodyChars).empty()) return false;
                RE * const body = makeSeq({assertion, expanded});
                if (!reversalFailure(body, &cc::Unicode).empty()) return false;
                RE * const whole = makeAssertion(body, Assertion::Kind::LookAhead, Assertion::Sense::Positive);
                lookahead = makeName(ReversedLookaheadPrefix + kernel::Kernel::getStringHash(Printer_RE::PrintRE(whole)), whole);
            }
        }
        RE * const reach = makeSeq(before.begin(), before.end());
        const bool anywhere = isNullable(reach);     // (an empty RE is)
        if (anywhere) {
            if (m.negated) return false;
        } else if (!matchesForward(reach)) {
            return false;
        }
        const auto f = matches.find(lookahead->getFullName());
        if (f == matches.end()) {
            m.lookahead = lookahead;
            if (!anywhere) m.before.push_back(reach);
            matches.emplace(lookahead->getFullName(), m);
        } else if (anywhere) {
            f->second.before.clear();
        } else if (!f->second.before.empty()) {
            f->second.before.push_back(reach);
        }
    }
    if (matches.empty() || (matches.size() > hardLookaheads(named).size())) return false;
    for (RE * re : plan.forward) {
        if (hasReference(re) || !matchesForward(re)) return false;
    }
    for (auto & m : matches) plan.reversed.push_back(std::move(m.second));
    return true;
}
}

bool RE_PipelineBuilder::matchRegionsPipeline(const PreparedRE & prepared, StreamSet * results) {
    usePrepared(prepared);
    RE * re = prepared.re;
    ensurePrepared(re);
    // (As in applyModePasses: the plan is made without it.)
    reportFailures(repetitionLimitFailures(re, RE_Goal::MatchEnds));
    if (mHaveSourceContext && (mCtxt.mCodeUnitAlphabet == &cc::Unicode) && mCtxt.mMatchStarts && mCtxt.mMatchFollows &&
        mModeOptions.reversal && (mReversalStages == nullptr) && (mCtxt.mTextMask == nullptr)) {
        // (Decided before the mode passes, which make the kernels of the RE.)
        ModeTransformation M(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet);
        M.transform(re, RE_Goal::MatchEnds);
        RegionMatchPlan plan;
        if (planRegionMatches(M.mNamed, plan)) {
            mNamedRE = M.mNamed;
            RE_ModeOptions opts = partOptions();
            opts.reversal = false;
            auto anyOf = [](const std::vector<RE *> & v) {return (v.size() == 1) ? v.front() : makeAlt(v.begin(), v.end());};
            std::vector<RE_Decision> decisions;
            for (const RegionMatch & m : plan.reversed) {
                RE_Decision d;
                d.subject = "regions with a match";
                d.construct = m.lookahead->getDefinition();
                d.strategy = "by reversal, not reversed back";
                if (!m.before.empty()) d.note = "tested after " + Printer_RE::PrintRE(anyOf(m.before));
                decisions.push_back(std::move(d));
            }
            if (!plan.forward.empty()) {
                RE_Decision d;
                d.subject = "regions with a match";
                d.construct = anyOf(plan.forward);
                d.strategy = "ends";
                decisions.push_back(std::move(d));
            }
            showPlan(RE_Goal::MatchEnds, decisions);
            std::vector<StreamSet *> marks;
            for (const RegionMatch & m : plan.reversed) {
                RegionTests tests;
                tests.negated = m.negated;
                tests.beginning = m.beginning;
                if (!m.before.empty()) {
                    const PreparedRE before = prepareRE(anyOf(m.before), opts);
                    tests.reached = textEnds(before);
                    tests.offset = before.grepOffset();
                }
                StreamSet * const found = mPB.CreateStreamSet(1);
                reversedStarts(cast<Assertion>(m.lookahead->getDefinition())->getAsserted(), found, m.lookahead, &tests);
                marks.push_back(found);
            }
            if (!plan.forward.empty()) marks.push_back(textEnds(prepareRE(anyOf(plan.forward), opts)));
            mPB.CreateKernelCall<StreamsMerge>(marks, results);
            return true;
        }
    }
    mRE = applyModePasses(re, RE_Goal::MatchEnds);
    compileTestedEnds(results);
    return false;
}

RE * RE_PipelineBuilder::applyModePasses(RE * re, RE_Goal goal) {
    reportFailures(repetitionLimitFailures(re, goal));
    ModeTransformation M(mCtxt.mLengthAlphabet, mCtxt.mCodeUnitAlphabet);
    // (Compiled forward: the starts by reversal are chosen before, see
    // matchStartsPipeline.)
    M.mAllowReversal = mModeOptions.reversal;
    M.mAcceptStartsByReversal = false;
    M.mPartialSpans = mModeOptions.partialSpans;
    RE * const xfrmedRE = M.transform(re, goal);
    mNamedRE = M.mNamed;
    mReferences.insert(M.mReferences.begin(), M.mReferences.end());
    const std::vector<PreconditionFailure> failures = M.failures(xfrmedRE, goal);
    if (!failures.empty()) {
        llvm::report_fatal_error(llvm::StringRef("Regular expression engine preconditions not met:\n") +
                                 preconditionReport(failures));
    }

    // The properties named by M.PE are compiled when used (see compileExternal):
    // a kernel compiled here could have no reader (e.g. when a class of a
    // lookahead chain is compiled from its codepoints), and a family kernel
    // without a reader breaks the pipeline.

    for (auto m : M.CCnamer.mNameMap) {
        std::vector<re::CC *> ccs = {cast<re::CC>(m.second)};
        StreamSet * ccStrm = mPB.CreateStreamSet(1);
        compileClasses(ccs, ccStrm, mCtxt.mCodeUnitStream);
        if ((mCtxt.mCodeUnitAlphabet == &cc::UTF8) && !mModeOptions.wellFormedInput && replacedUTF8Errors()
                && ccs[0]->contains(0xFFFD)) {
            // The maximal ill-formed subparts of the input, at their final
            // code units, are characters U+FFFD (see codegen::UTF8Errors).
            StreamSet * const errors = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<UTF8_ErrorMarks>(mCtxt.mCodeUnitStream, errors, pablo::BitMovementMode::Advance);
            StreamSet * const withErrors = mPB.CreateStreamSet(1);
            OrCombine(mPB, ccStrm, errors, withErrors);
            ccStrm = withErrors;
        }
        addExternal(m.first, ExternalStream{ExternalStreamKind::FixedLength, 0, {1, 1}, ccStrm});
        mNamedClasses.insert(m.first);
    }

    // (Strings within a region only: a class may have the line break, and a run
    // of the strings would go on in the next regions.)
    for (auto & m : M.SCnamer.mStrings) {
        if (re::isRepeatableStringClass(m.second)) {
            StreamSet * const fillStartsEnds = stringClassFillStartsEnds(mPB, codeUnitStrings(m.second), codeUnitBasis(),
                                                                         mCtxt.mMatchFollows);
            addExternal(m.first, ExternalStream{ExternalStreamKind::StringClassRep, 0, {0, 0}, fillStartsEnds});
        } else {
            // A string whose occurrences may overlap (see re::isPrimitiveString).
            const std::vector<re::CC *> & str = m.second.front();
            const int length = static_cast<int>(str.size());
            StreamSet * const ends = mPB.CreateStreamSet(1);
            mPB.CreateKernelCall<StringClassEnds>(codeUnitStrings(m.second), codeUnitBasis(), ends, mCtxt.mMatchFollows);
            addExternal(m.first, ExternalStream{ExternalStreamKind::StringClassRep, re::firstCharacterLength(str),
                                                {length, length}, ends});
        }
        mNamedStringClasses.insert(m.first);
    }

    return xfrmedRE;
}

void RE_PipelineBuilder::compileReference(Name * n) {
    if (mCtxt.mMultiplexed) {
        llvm::report_fatal_error("RE_PipelineBuilder: references compare codepoints, not with a multiplexed basis");
    }
    const std::string name = n->getFullName();
    const auto f = mReferences.find(name);
    if (f == mReferences.end()) {
        llvm::report_fatal_error("RE_PipelineBuilder: a reference that was not named by the mode passes: " + llvm::StringRef(name));
    }
    const UCD::property_t p = f->second.property;
    const unsigned dist = f->second.distance;
    const unsigned captureLen = f->second.length;
    UCD::PropertyObject * propObj = UCD::getPropertyObject(p);
    StreamSet * distStrm = mPB.CreateStreamSet(1);
    if (auto * obj = dyn_cast<UCD::EnumeratedPropertyObject>(propObj)) {
        std::vector<UCD::UnicodeSet> & bases = obj->GetEnumerationBasisSets();
        std::vector<re::CC *> ccs;
        for (auto & b : bases) ccs.push_back(makeCC(b, &cc::Unicode));
        StreamSet * propertyBasis = mPB.CreateStreamSet(ccs.size());
        mPB.CreateKernelFamilyCall<CharClassesKernel>(ccs, mCtxt.mCodeUnitStream, propertyBasis);
        mPB.CreateKernelCall<FixedDistanceMatchesKernel>(dist, captureLen, propertyBasis, distStrm);
        addExternal(name, ExternalStream{ExternalStreamKind::FixedLength, 0u, {1, 1}, distStrm});
    } else if (isa<UCD::CodePointPropertyObject>(propObj)) {
        // Identity or other codepoint properties
        mPB.CreateKernelCall<CodePointMatchKernel>(p, dist, captureLen, mCtxt.mCodeUnitStream, distStrm);
        addExternal(name, ExternalStream{ExternalStreamKind::FixedLength, 0u, {captureLen, captureLen}, distStrm});
    } else {
        llvm::report_fatal_error("Property reference must be an enumerated or codepoint property.");
    }
}

// The ends of the grapheme clusters, from their boundaries (each marked at the position
// after it, which may be the position after the text), and the region follows.
class GraphemeClusterEnds final : public pablo::PabloKernel {
public:
    GraphemeClusterEnds(LLVMTypeSystemInterface & ts, StreamSet * Extent, StreamSet * Boundaries, bool regions, StreamSet * Index)
    : PabloKernel(ts, "GraphemeClusterEnds_" + std::string(regions ? "follows" : std::to_string(Extent->getNumElements())),
                  {Binding{"Extent", Extent, FixedRate(1), Principal()},
                   Binding{"Boundaries", Boundaries, FixedRate(1), LookAhead(1)}},
                  {Binding{"Index", Index}}), mRegions(regions) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * index = pb.createLookahead(getInputStreamSet("Boundaries")[0], 1);
        if (mRegions) index = pb.createOr(index, getInputStreamSet("Extent")[0]);
        writeOutputStreamSet("Index", std::vector<PabloAST *>{pb.createInFile(index)});
    }
private:
    const bool mRegions;
};

// Properties as their CCs, which a multiplexed source requires.
struct PropertiesAsCCs final : public RE_Transformer {
    PropertiesAsCCs() : RE_Transformer("PropertiesAsCCs") {}
    RE * transformPropertyExpression(PropertyExpression * pe) override {
        return pe->getResolvedRE();
    }
};

static const PreparedRE & graphemeClusterRule() {
    static const PreparedRE rule = prepareRE(PropertiesAsCCs().transformRE(re::generateGraphemeClusterBoundaryRule()));
    return rule;
}

std::vector<re::CC *> graphemeClusterCCs() {
    return re::collectCCs(graphemeClusterRule().re, cc::Unicode, re::NameProcessingMode::ProcessDefinition);
}

void GraphemeClusterIndex(PipelineBuilder & P, const RE_context & text, StreamSet * Index) {
    RE_context codes = text;
    codes.externals.clear();
    codes.textMask = nullptr;
    if (text.encoding == &cc::Unicode) {
        auto * const mpx = cc::makeMultiplexedAlphabet("gcb_mpx", graphemeClusterCCs());
        codes.encoding = mpx;
        codes.source = P.CreateStreamSet(mpx->getMultiplexedCCs().size());
        P.CreateKernelFamilyCall<CharClassesKernel>(mpx->getMultiplexedCCs(), text.source, codes.source);
    } else if (!isa<cc::MultiplexedAlphabet>(text.encoding)) {
        llvm::report_fatal_error("GraphemeClusterIndex: a source of Unicode, or of the codes of a multiplexed alphabet of it, is required");
    }
    StreamSet * const boundaries = P.CreateStreamSet(1);
    RE_PipelineBuilder engine(P, codes);
    engine.hidePlan();
    engine.matchSearchPipeline(graphemeClusterRule(), boundaries);
    const bool regions = text.matchFollows != nullptr;
    P.CreateKernelCall<GraphemeClusterEnds>(regions ? text.matchFollows : text.source, boundaries, regions, Index);
}

void UnicodePropertyLogic(PipelineBuilder & P, PropertyExpression * pe,
                          StreamSet * BasisBits, StreamSet * PropertyStream) {
    UnicodePropertyLogic(P, pe, BasisBits, nullptr, PropertyStream);
}

void UnicodePropertyLogic(PipelineBuilder & P, re::PropertyExpression * pe,
                          StreamSet * BasisBits, StreamSet * IndexStream, StreamSet * PropertyStream,
                          StreamSet * MatchStarts, StreamSet * MatchFollows) {
    //pe = cast<PropertyExpression>(UCD::linkAndResolve(pe, grep::lineNumGrep));
    std::string propName = pe->getFullName();
    if (pe->getKind() == re::PropertyExpression::Kind::Codepoint) {
        P.CreateKernelFamilyCall<UnicodePropertyKernelBuilder>(pe, BasisBits, PropertyStream);
    } else { //PropertyExpression::Kind::Boundary
        if (pe->getOperator() == re::PropertyExpression::Operator::NEq) {
            // Boundary kernels compute positive boundaries only.
            llvm::report_fatal_error("negated boundary " + llvm::StringRef(propName) +
                                     " must be compiled as a zero-width complement");
        }
        if (BasisBits->getNumElements() < 21) {
            if (IndexStream == nullptr) {
                llvm::report_fatal_error("index stream required for boundary properties without full Unicode basis");
            }
        }
        UCD::property_t prop = static_cast<UCD::property_t>(pe->getPropertyCode());
        UCD::PropertyObject * propObj = UCD::getPropertyObject(prop);
        if (UCD::BoundaryPropertyObject * bObj = dyn_cast<UCD::BoundaryPropertyObject>(propObj)) {
            // Grapheme Cluster and level 2 word boundaries \b{g}, \b{w} 
            re::RE * bRE = bObj->GetBoundaryExpression();
            const auto b_Sets = re::collectCCs(bRE, cc::Unicode, re::NameProcessingMode::ProcessDefinition);
            auto b_mpx = cc::makeMultiplexedAlphabet("b_mpx", b_Sets);
            bRE = transformCCs(b_mpx, bRE, re::NameTransformationMode::TransformDefinition);
            auto b_basis = b_mpx->getMultiplexedCCs();
            StreamSet * b_Classes = P.CreateStreamSet(b_basis.size());
            P.CreateKernelFamilyCall<CharClassesKernel>(b_basis, BasisBits, b_Classes);
            re::LookAheadNamer LA;
            bRE = LA.transformRE(bRE);
            //
            RE_CompilerContext ctxt;

            if (IndexStream && (prop == UCD::w)) {
                // Must switch to Unicode indexing for word boundaries.
                StreamSet * b_Classes_Uindexed = P.CreateStreamSet(b_basis.size());
                FilterByMask(P, IndexStream, b_Classes, b_Classes_Uindexed);
                ctxt.setCodeUnitContext(b_mpx, b_Classes_Uindexed);
                if (MatchStarts) {
                    StreamSet * const atFinal = P.CreateStreamSet(1, 1);
                    P.CreateKernelCall<StartsAtFinalUnits>(MatchStarts, IndexStream, atFinal);
                    StreamSet * const starts = P.CreateStreamSet(1, 1);
                    FilterByMask(P, IndexStream, atFinal, starts);
                    StreamSet * const follows = P.CreateStreamSet(1, 1);
                    FilterByMask(P, IndexStream, MatchFollows, follows);
                    ctxt.setMatchRegions(starts, follows);
                }
                StreamSet * U_property = P.CreateStreamSet(1);
                RE_PipelineBuilder RE_PB(P, ctxt);
                RE_PB.matchSearchPipeline(bRE, U_property);
                SpreadByMask(P, IndexStream, U_property, PropertyStream);
            } else {
                if (BasisBits->getNumElements() < 21) {
                    ctxt.setCodeUnitContext(&cc::UTF8, BasisBits);
                } else {
                    ctxt.setCodeUnitContext(&cc::Unicode, BasisBits);
                }
                ctxt.addAlphabet(b_mpx, b_Classes);
                if (IndexStream) {
                    ctxt.setIndexingContext(&cc::Unicode, IndexStream);
                }
                if (MatchStarts) ctxt.setMatchRegions(MatchStarts, MatchFollows);
                RE_PipelineBuilder RE_PB(P, ctxt);
                RE_PB.matchSearchPipeline(bRE, PropertyStream);
            }
        } else if (auto * obj = dyn_cast<UCD::EnumeratedPropertyObject>(propObj)) {
            std::vector<UCD::UnicodeSet> & bases = obj->GetEnumerationBasisSets();
            std::vector<re::CC *> ccs;
            for (auto & b : bases) ccs.push_back(makeCC(b, &cc::Unicode));
            StreamSet * enumBasis = P.CreateStreamSet(ccs.size());
            P.CreateKernelFamilyCall<CharClassesKernel>(ccs, BasisBits, enumBasis);
            P.CreateKernelCall<BoundaryKernel>(enumBasis, IndexStream, PropertyStream);
        } else if (auto * obj = dyn_cast<UCD::BinaryPropertyObject>(propObj)) {
            std::vector<re::CC *> ccs = {makeCC(obj->GetCodepointSet("Y"), &cc::Unicode)};
            StreamSet * pStrm = P.CreateStreamSet(1);
            P.CreateKernelFamilyCall<CharClassesKernel>(ccs, BasisBits, pStrm);
            P.CreateKernelCall<BoundaryKernel>(pStrm, IndexStream, PropertyStream);
        } else {
            llvm::report_fatal_error("Unsupported property for boundary expression");
        }
    }
}
