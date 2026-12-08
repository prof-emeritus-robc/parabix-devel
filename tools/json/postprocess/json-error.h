/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <string>

// Errors found by the validation callbacks of the json pipeline.
//
// A callback must not exit: it runs in whichever pipeline thread processes
// its segment, while the other threads go on. Exiting there ran the static
// destructors under the running threads, and if the callback's thread was not
// the main one, main then returned and ran them a second time ("double free or
// corruption" with glibc). Instead the first error is printed and recorded,
// the callbacks do nothing more, and main returns a failure status once the
// pipeline has finished.

// Prints the message to stderr if it is the first error, and records it.
void json_reportError(const std::string & message);

// Whether an error has been reported
bool json_errorReported();
