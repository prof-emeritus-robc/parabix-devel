/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/unicode/names/name_any.h>

#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/re/regexp_engine.h>
#include <re/adt/re_cc.h>
#include <re/cc/cc_compiler.h>
#include <re/cc/cc_compiler_target.h>
#include <re/parse/parser.h>
#include <re/unicode/regex_passes.h>
#include <llvm/Support/ErrorHandling.h>

using namespace pablo;

namespace kernel {

re::RE * NameEscapePattern() {
    return re::RE_Parser::parse("\\\\N[\\t-\\r ]*\\{[-_A-Za-z0-9<>\\t-\\r ]+\\}");
}

void NameEscapeCandidates(PipelineBuilder & P, StreamSet * Basis,
                          StreamSet * starts, StreamSet * ends, StreamSet * spans,
                          StreamSet * regionStarts, StreamSet * regionFollows) {
    RE_ModeOptions opts;
    opts.goal = re::RE_Goal::MatchStarts;
    const PreparedRE prepared = prepareRE(NameEscapePattern(), opts);
    RE_PipelineBuilder engine(P, regionStarts ? RE_context{&cc::UTF8, Basis, regionStarts, regionFollows}
                                              : RE_context{&cc::UTF8, Basis});
    engine.matchStartsPipeline(prepared, starts);
    if (engine.usesUnicodeIndexing()) {
        //  (The pattern has a unique prefix, '\', and ASCII classes only.)
        llvm::report_fatal_error("NameEscapeCandidates: the escapes are not found on the bytes");
    }
    P.CreateKernelCall<NameEscapeSpans>(Basis, starts, ends, spans);
}

NameEscapeSpans::NameEscapeSpans(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * starts,
                                 StreamSet * ends, StreamSet * spans)
: PabloKernel(ts, "NameEscapeSpans",
              {Binding{"basis", Basis}, Binding{"starts", starts}},
              {Binding{"ends", ends}, Binding{"spans", spans}}) {}

void NameEscapeSpans::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    cc::Parabix_CC_Compiler_Builder ccc(getInputStreamSet("basis"));
    PabloAST * const close = ccc.compileCC(re::makeByte('}'), pb);
    PabloAST * const starts = getInputStreamSet("starts")[0];
    PabloAST * const ends = pb.createAdvanceThenScanTo(starts, close);
    PabloAST * const spans = pb.createIntrinsicCall(Intrinsic::InclusiveSpan, {starts, ends});
    pb.createAssign(pb.createExtract(getOutputStreamVar("ends"), pb.getInteger(0)), ends);
    pb.createAssign(pb.createExtract(getOutputStreamVar("spans"), pb.getInteger(0)), spans);
}

}
