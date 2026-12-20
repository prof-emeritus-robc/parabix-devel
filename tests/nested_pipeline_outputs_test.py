#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Checks the output of nested_pipeline_outputs (each input byte repeated k times by a nested
# pipeline kernel) against a reference computed here, for the declarations of the nested output
# (unknown, bounded or fixed rate; managed or not) and of the nested pipeline (internally
# synchronized or not).  On one thread every variant runs, with and without a copy kernel
# after the expansion inside the nested pipeline; on four threads, only the variants without
# the copy kernel: a dynamic buffer between two kernels of a nested pipeline that several
# threads run at once is open work (doc/known-bugs.md, "Nested pipelines").  The fixed rate
# case on four threads crashed when the nested pipeline took its output buffer, which the outer
# pipeline owns, for its own.
#
# usage: nested_pipeline_outputs_test.py <path to nested_pipeline_outputs> [-v]

import os
import random
import subprocess
import sys
import tempfile

VARIANTS = [[], ["-fixed"], ["-bounded"], ["-bounded", "-managed=false"], ["-managed=false"], ["-sync=false"]]

def main():
    args = [a for a in sys.argv[1:] if a != "-v"]
    verbose = "-v" in sys.argv[1:]
    if len(args) != 1:
        print(__doc__ if __doc__ else "usage: nested_pipeline_outputs_test.py <path to nested_pipeline_outputs> [-v]")
        return 2
    program = args[0]
    rng = random.Random(31)
    data = bytes(rng.choice(b"abcdefghij") for _ in range(100003))
    cases = []
    for k in [8]:
        cases.append((k, ["-nested=false", "-thread-num=1"]))
        for v in VARIANTS:
            cases.append((k, v + ["-thread-num=1"]))
            cases.append((k, v + ["-thread-num=1", "-copy=false"]))
            cases.append((k, v + ["-thread-num=4", "-copy=false"]))
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "input.txt")
        with open(path, "wb") as f:
            f.write(data)
        for k, flags in cases:
            expected = bytes(c for c in data for _ in range(k))
            cmd = [program, "-expand=%d" % k] + flags + [path]
            try:
                r = subprocess.run(cmd, capture_output=True, timeout=60)
                ok = r.returncode == 0 and r.stdout == expected
                detail = "" if ok else "exit %d, %d bytes (expected %d) %s" % (
                    r.returncode, len(r.stdout), len(expected), r.stderr.decode("utf-8", "replace")[:200])
            except subprocess.TimeoutExpired:
                ok, detail = False, "timed out"
            if not ok:
                failures += 1
                print("FAIL: " + " ".join(cmd[1:-1]) + ": " + detail)
            elif verbose:
                print("ok: " + " ".join(cmd[1:-1]))
    print("%d cases: %d failed" % (len(cases), failures))
    return 1 if failures else 0

if __name__ == "__main__":
    sys.exit(main())
