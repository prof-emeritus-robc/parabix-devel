#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Compares the output of provisional_lookahead with and without -ProvisionalLookAheadStride over
# random inputs whose lengths fall around block and segment boundaries, and checks both against
# a reference computed here.  By default, a small set of cases (two lookahead chains, a few
# lengths and segment sizes) completes in under a second; --extended-testing runs all the
# combinations of the lookahead chains, inversion, lengths and segment sizes below, each with
# thread-local and with shared (-DisableThreadLocalStreamSets) buffers between the kernels.
#
# usage: provisional_lookahead_test.py <path to provisional_lookahead> [--extended-testing] [-v]

import os
import random
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "QA"))
import testcase

LOOKAHEAD_CHAINS = ["3", "1,5,7", "2,20,9", "31,32", "60,60,60", "200,100"]
SEGMENT_SIZES = [None, "1", "2", "3"]
INVERT = [False, True]
LENGTHS = sorted({0, 1, 2, 63, 64, 65, 127, 128, 129, 255, 256, 257, 383, 511, 512, 513,
                  761, 777, 1892, 10253, 33023, 100003})

# The default cases: a chain with a short lookahead and one across blocks, the empty input, a
# length just past a block boundary and one of several blocks and segments, and the default
# segment size and segments of one stride.
# The chains run with thread-local buffers, and the chain of provisional stride kernels in one
# partition also with shared buffers.
QUICK_LOOKAHEAD_CHAINS = [("2,200", False), ("1,5", True)]
QUICK_SEGMENT_SIZES = [None, "1"]
QUICK_INVERT = [False]
QUICK_LENGTHS = [0, 257, 10253]

# A state free provisional stride kernel (Lookahead and Xor only) alone in its partition, which
# the 200 lookahead of the next kernel gives it. A kernel that runs segments concurrently would
# have the provisional stride of one segment overwrite the output of the next, written by another
# thread.  That race shows only with several processors, threads and segments (never, in hundreds
# of runs, on a machine with 2 processors), so the check is that the pipeline does not take the
# kernel to be state free.  The extended tier also repeats the case, with 8 threads.
STATEFREE_CHAIN = "3,200"
STATEFREE_LENGTH = 100003
STATEFREE_THREADS, STATEFREE_REPEATS = ("8", 12) if testcase.tier() == "all" else ("4", 1)


def reference(data, chain, invert, statefree=False):
    """The output of provisional_lookahead, computing each stream as an integer whose bit k is
    the stream bit at position k.  Basis stream i holds bit i of each byte."""
    n = len(data)
    mask = (1 << n) - 1
    streams = []
    for i in range(8):
        bits = "".join("1" if (c >> i) & 1 else "0" for c in reversed(data))
        streams.append(int(bits, 2) if bits else 0)
    for la in (int(x) for x in chain.split(",")):
        out = []
        for i in range(8):
            lookahead = streams[(i + 1) % 8] >> la
            if statefree:
                r = lookahead ^ streams[i]
            else:
                advance = (streams[(i + 2) % 8] << 3) & mask
                m, c = streams[i], streams[(i + 3) % 8]
                star = ((((m & c) + c) ^ c) | m) & mask
                r = lookahead ^ advance ^ star
            if invert:
                r = ~r & mask
            out.append(r)
        streams = out
    result = bytearray(n)
    for i in range(8):
        bits = bin(streams[i])[2:].zfill(n)[::-1] if n else ""
        for k, bit in enumerate(bits):
            if bit == "1":
                result[k] |= 1 << i
    return bytes(result)


def run(exe, path, chain, seg, invert, provisional, shared, statefree=False, threads=None):
    cmd = [exe, path, "-la=" + chain, "-object-cache-salt=provisional_test"]
    if invert:
        cmd.append("-invert")
    if statefree:
        cmd.append("-statefree")
    if threads is not None:
        cmd.append("-thread-num=" + threads)
    if shared:
        cmd.append("-DisableThreadLocalStreamSets")
    if seg is not None:
        cmd.append("-segment-size=" + seg)
    if not provisional:
        cmd.append("-ProvisionalLookAheadStride=false")
    try:
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
    except subprocess.TimeoutExpired:
        return -1, b"", "timed out", " ".join(cmd)
    return proc.returncode, proc.stdout, proc.stderr.decode(errors="replace"), " ".join(cmd)


def state_free_kernels(exe, path, provisional):
    """Of the kernels of the state free chain, whether each is state free in the pipeline's graph."""
    cmd = [exe, path, "-la=" + STATEFREE_CHAIN, "-statefree", "-segment-size=1", "-PrintPipelineGraph",
           "-ProvisionalLookAheadStride=" + ("true" if provisional else "false")]
    graph = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60).stderr.decode(errors="replace")
    return ["<StateFree>" in line for line in graph.splitlines() if "] LookAheadMix" in line]


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    exe = sys.argv[1]
    verbose = "-v" in sys.argv[2:]
    if "--extended-testing" in sys.argv[2:]:
        chains = [(chain, shared) for chain in LOOKAHEAD_CHAINS for shared in (False, True)]
        segment_sizes, inverts, lengths = SEGMENT_SIZES, INVERT, LENGTHS
    else:
        chains, segment_sizes, inverts, lengths = QUICK_LOOKAHEAD_CHAINS, QUICK_SEGMENT_SIZES, QUICK_INVERT, QUICK_LENGTHS
    rng = random.Random(20261007)
    failures = 0
    cases = 0
    with tempfile.TemporaryDirectory() as tmp:
        files = []
        for n in lengths:
            path = os.path.join(tmp, "in%d.bin" % n)
            data = bytes(rng.getrandbits(8) for _ in range(n))
            with open(path, "wb") as f:
                f.write(data)
            files.append((path, data))
        for chain, shared in chains:
            for invert in inverts:
                for path, data in files:
                    expected = reference(data, chain, invert)
                    for seg in segment_sizes:
                        cases += 1
                        rc0, out0, err0, cmd0 = run(exe, path, chain, seg, invert, False, shared)
                        rc1, out1, err1, cmd1 = run(exe, path, chain, seg, invert, True, shared)
                        if rc0 != 0 or rc1 != 0 or out0 != expected or out1 != expected:
                            failures += 1
                            print("FAIL: %s" % cmd1)
                            if rc0 != 0:
                                print("  without provisional strides exited with %d: %s" % (rc0, err0.strip()[:400]))
                            if rc1 != 0:
                                print("  provisional exited with %d: %s" % (rc1, err1.strip()[:400]))
                            for name, out in (("without provisional strides", out0), ("provisional", out1)):
                                if out != expected:
                                    first = next((i for i, (a, b) in enumerate(zip(expected, out)) if a != b),
                                                 min(len(expected), len(out)))
                                    print("  %s output differs from reference at byte %d (lengths %d, %d)"
                                          % (name, first, len(expected), len(out)))
                        elif verbose:
                            print("ok: %s" % cmd1)
        path = os.path.join(tmp, "statefree.bin")
        data = bytes(rng.getrandbits(8) for _ in range(STATEFREE_LENGTH))
        with open(path, "wb") as f:
            f.write(data)
        # (Without provisional strides they are state free: the graph does say so.)  Only the first
        # kernel is checked with them: the second has provisional strides only if its lookahead of
        # 200 is less than its stride, a block (256 bits with AVX2, but 128 with NEON or SSE).
        cases += 1
        marked = state_free_kernels(exe, path, True), state_free_kernels(exe, path, False)
        if len(marked[0]) != 2 or marked[0][0] or marked[1] != [True, True]:
            failures += 1
            print("FAIL: kernels state free with provisional strides: %s, without: %s" % marked)
        expected = reference(data, STATEFREE_CHAIN, False, statefree=True)
        cases += 1
        for _ in range(STATEFREE_REPEATS):
            rc, out, err, cmd = run(exe, path, STATEFREE_CHAIN, "1", False, True, False,
                                    statefree=True, threads=STATEFREE_THREADS)
            if rc != 0 or out != expected:
                failures += 1
                print("FAIL: %s" % cmd)
                if rc != 0:
                    print("  exited with %d: %s" % (rc, err.strip()[:400]))
                else:
                    first = next((i for i, (a, b) in enumerate(zip(expected, out)) if a != b),
                                 min(len(expected), len(out)))
                    print("  output differs from reference at byte %d (lengths %d, %d)"
                          % (first, len(expected), len(out)))
                break
        else:
            if verbose:
                print("ok: %s (%d runs)" % (cmd, STATEFREE_REPEATS))
    print("%d of %d cases failed" % (failures, cases))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
