#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# The assertions of each case of --asserts report the fault they are for, and only the cases
# given (or the default ones, with -EnableAsserts) are compiled.  The faults known when the code is generated
# ("-constant") must be reported too: only checks known to hold are left out of the code.
#
# usage: assertion_cases_test.py <path to assertion_cases>

import os
import subprocess
import sys
import tempfile

CASES = ["pipeline", "streams", "kernels", "values", "system", "address", "align"]
DEFAULT = CASES[:5]

# fault: (the case that reports it, its message)
FAULTS = {
    "stream-index": ("streams", "out-of-bounds stream access"),
    "bit-position": ("values", "position exceeds block width"),
    "overlap": ("system", "overlapping ranges is undefined"),
    "stack-variable": ("address", "invalid stack address"),
    "stack-constant": ("address", "invalid stack address"),
    "align-variable": ("align", "is misaligned"),
    "align-constant": ("align", "is misaligned"),
    "align-loop": ("align", "is misaligned"),
    "align-loop-pointer": ("align", "is misaligned"),
}

# Further faults of a case: run only with the options that are to report them, and with none.
FURTHER = ["stack-constant", "align-constant", "align-loop", "align-loop-pointer"]

def main():
    if len(sys.argv) != 2:
        print("usage: assertion_cases_test.py <path to assertion_cases>")
        return 2
    options = [([], [])] + [(["--asserts=" + c], [c]) for c in CASES]
    options += [
        (["--asserts=default"], DEFAULT),
        (["--asserts=all"], CASES),
        (["-EnableAsserts"], DEFAULT),
        (["-EnableStreamSetAsserts"], ["streams"]),
        (["-EnablePipelineAsserts"], ["pipeline"]),
        (["--asserts=address,values"], ["address", "values"]),
        (["--asserts=default,align"], DEFAULT + ["align"]),
    ]
    runs = failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "input")
        with open(path, "wb") as f:
            f.write(b"\x08" + b"a" * 999)
        for fault in ["none"] + list(FAULTS):
            for flags, enabled in options:
                case, message = FAULTS.get(fault, (None, None))
                if fault in FURTHER and flags and case not in enabled:
                    continue
                r = subprocess.run([sys.argv[1], "-fault=" + fault] + flags + [path], capture_output=True, timeout=120)
                err = r.stderr.decode("utf-8", "replace")
                if case in enabled:
                    ok = r.returncode != 0 and "Assertion Failure" in err and message in err
                else:
                    ok = r.returncode == 0 and r.stdout == b"completed\n" and not err
                runs += 1
                if not ok:
                    failures += 1
                    print("FAIL: -fault=%s %s: exit %d, %s" % (fault, " ".join(flags), r.returncode, err[:300]))
    print("%d runs: %d failed" % (runs, failures))
    return 1 if failures else 0

if __name__ == "__main__":
    sys.exit(main())
