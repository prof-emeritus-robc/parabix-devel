/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

// Not part of toolchain/toolchain.h: llvm::Regex would clash with names of
// the tools (e.g., grepcsv's Regex option) where llvm is a used namespace.

#include <llvm/ADT/StringRef.h>
#include <llvm/Support/Regex.h>

namespace codegen {

// The regular expression of a filter option (-ToShow, -trace,
// -pablo-illustrate-kernel, ...), in POSIX extended syntax (llvm::Regex),
// matched anywhere in a name.  An invalid one is reported with the option's
// name, and the program exits.
llvm::Regex compileFilterRegex(llvm::StringRef pattern, llvm::StringRef optionName);

} // namespace codegen
