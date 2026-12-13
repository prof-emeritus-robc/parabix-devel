#include <pablo/compiler/pablo_illustratorpass.h>
#include <pablo/ast/pe_illustrator.h>
#include <pablo/compiler/pablo_kernel.h>
#include <pablo/ast/pabloAST.h>
#include <pablo/ast/ps_assign.h>
#include <pablo/ast/pe_var.h>
#include <pablo/ast/branch.h>
#include <pablo/ast/codegenstate.h>
#include <pablo/toolchain/pablo_toolchain.h>
#include <toolchain/toolchain.h>
#include <toolchain/filter_regex.h>

#include <pablo/compiler/printer_pablos.h>

using namespace llvm;

namespace pablo {

void runIllustratorPass(PabloKernel * const kernel) {

    if (!pablo::PabloIllustrateKernelRegEx.empty()) {

        assert (kernel->getKernelFlags() & kernel::Kernel::KernelFlags::RequiresIllustratorObject);

        const Regex ex = codegen::compileFilterRegex(pablo::PabloIllustrateKernelRegEx, "pablo-illustrate-kernel");

        if (LLVM_UNLIKELY(ex.match(kernel->getName()))) {

            SmallVector<char, 1024> tmp;

            std::function<void(PabloBlock *)> run = [&](PabloBlock * const scope) {
                Statement * stmt = scope->front();
                while (stmt) {
                    Statement * const next = stmt->getNextNode();
                    if (isa<Branch>(stmt)) {
                        run(cast<Branch>(stmt)->getBody());
                    } else if (LLVM_UNLIKELY(isa<Illustrate>(stmt))) {
                        /* do nothing */
                    } else {
                        // TODO: should the string we compare the regex to also include the kernel name?
                        const pablo::String * str = nullptr;
                        PabloAST * value = nullptr;
                        if (isa<Assign>(stmt)) {
                            const Var * var = cast<Assign>(stmt)->getVariable();
                            while (LLVM_UNLIKELY(isa<Extract>(var))) {
                                var = cast<Extract>(var)->getArray();
                            }
                            str = &var->getName();
                            value = cast<Assign>(stmt)->getValue();
                        } else {
                            str = &stmt->getName();
                            value = stmt;
                        }
                        scope->setInsertPoint(stmt);
                        scope->createIllustrateBitstream(value, str);
                    }
                    stmt = next;
                }
            };

            run(kernel->getEntryScope());

            return;
        }

    }

    if (!pablo::PabloIllustrateBitstreamRegEx.empty()) {

        assert (kernel->getKernelFlags() & kernel::Kernel::KernelFlags::RequiresIllustratorObject);

        const Regex ex = codegen::compileFilterRegex(pablo::PabloIllustrateBitstreamRegEx, "pablo-illustrate-bitstream");

        SmallVector<char, 1024> tmp;

        std::function<void(PabloBlock *)> run = [&](PabloBlock * const scope) {
            Statement * stmt = scope->front();
            while (stmt) {
                Statement * const next = stmt->getNextNode();
                if (isa<Branch>(stmt)) {
                    run(cast<Branch>(stmt)->getBody());
                } else if (LLVM_UNLIKELY(isa<Illustrate>(stmt))) {
                    /* do nothing */
                } else {
                    // TODO: should the string we compare the regex to also include the kernel name?
                    const pablo::String * str = nullptr;
                    PabloAST * value = nullptr;
                    if (isa<Assign>(stmt)) {
                        const Var * var = cast<Assign>(stmt)->getVariable();
                        while (LLVM_UNLIKELY(isa<Extract>(var))) {
                            var = cast<Extract>(var)->getArray();
                        }
                        str = &var->getName();
                        value = cast<Assign>(stmt)->getValue();
                    } else {
                        str = &stmt->getName();
                        value = stmt;
                    }
                    if (LLVM_UNLIKELY(ex.match(str->str()))) {
                        scope->setInsertPoint(stmt);
                        scope->createIllustrateBitstream(value, str);
                    }
                }
                stmt = next;
            }
        };

        run(kernel->getEntryScope());

    }


}

}
