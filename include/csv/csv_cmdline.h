/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 *
 *  This file defines the command line options interface for Parabix csv tools.
 *
 */
#pragma once

#include <string>
#include <vector>
namespace codegen { class OptionCategory; }
namespace toolio { struct Input; }

namespace csv {

extern codegen::OptionCategory CSV_Options;

// input file parameter (the standard input if none, or -)
extern std::string inputFile;

// header information
extern bool HeaderSpecNamesFile;
extern std::string HeaderSpec;

// delimiters
extern char32_t FieldDelimiter;
extern char32_t QuoteChar;

// The column headers: of the --headers options, or the first record of the
// input (read with pread from in.start: in is an input of
// toolio::openSeekableInput, its position unchanged), parsed by the CSV rules
// (quoted names, doubled quotes, line ends within quotes).
std::vector<std::string> get_CSV_headers(const toolio::Input & in);

// Whether the input has a data record: a character other than CR and LF after
// the header record (if the headers are the first record of the input), in the
// input made well-formed as --input-errors says.
bool hasDataRecords(const toolio::Input & in);

// The header line of the --headers names (not truncated), with the field
// delimiter and quote character of the input, ending with LF.  A name is
// quoted if it contains either character, CR or LF.
std::string headerSpecLine();

// The 0-based column numbers of the --columns option (all columns if none).
// Unless anyOrder, the columns must be in strictly increasing order.
std::vector<unsigned> getColumnArgs(std::vector<std::string> & headers, bool anyOrder = false);

// Registers and parses the CSV options; the column selection options
// (--columns, --zero) only if columnSelection, so that a tool that does
// not select columns rejects them; and the input-errors options
// (--input-errors, --report-input-errors, --check-input: see
// kernel::RegisterInputCheckOptions) shown only if inputErrors, for a tool
// that makes its input well-formed.  The category of the tool's own user
// options, if any, is given by toolOptions.
void InitializeCommandLineInterface(int argc, char *argv[], bool columnSelection = true, bool inputErrors = false,
                                    const codegen::OptionCategory * toolOptions = nullptr);


//
// Command line exit codes.
enum ExitCode {
    SuccessExitCode = 0, 
    InternalFailureCode = 2,      // Fatal error code due to program logic or system problem.
    UsageErrorCode = 3            // Error in command line parameters.
};

}
