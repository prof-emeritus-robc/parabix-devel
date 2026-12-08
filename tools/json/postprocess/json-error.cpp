/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include "json-error.h"

#include <atomic>
#include <cstdio>

static std::atomic<bool> errorReported{false};

void json_reportError(const std::string & message) {
    if (!errorReported.exchange(true)) {
        fprintf(stderr, "%s\n", message.c_str());
    }
}

bool json_errorReported() {
    return errorReported.load();
}
