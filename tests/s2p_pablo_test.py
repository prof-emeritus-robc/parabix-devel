#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Checks S2P_PabloKernel over 8, 16, 32 and 64 bit code units: the basis bits, transposed back by
# P2SKernel or P2S16Kernel, must give the code units of the input (or 16 bits of each).
# By default, a few cases complete in about a second; --extended-testing runs all the cases with block
# widths of 128, 256 and, where the processor has AVX-512BW, 512 bits.
#
# usage: s2p_pablo_test.py <path to s2p_pablo> [--extended-testing] [-v]

import os
import random
import subprocess
import sys
import tempfile

# (bits of a code unit, first basis bit stream written)
CASES = [(8, 0), (16, 0), (32, 0), (32, 16), (64, 0), (64, 48)]

# The default cases: (block width, bits of a code unit, first basis bit stream written)
QUICK_CASES = [(128, 16, 0), (256, 8, 0), (256, 16, 0), (256, 32, 16)]


def block_widths():
    widths = [128, 256]
    try:
        with open("/proc/cpuinfo") as f:
            if "avx512bw" in f.read():
                widths.append(512)
    except OSError:
        pass
    return widths


def reference(data, width, first):
    if width <= 16:
        return data
    unit = width // 8
    return b"".join(data[i + first // 8:i + first // 8 + 2] for i in range(0, len(data), unit))


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    exe = sys.argv[1]
    verbose = "-v" in sys.argv[2:]
    if "--extended-testing" in sys.argv[2:]:
        tests = [(b, w, f, n) for b in block_widths() for n in (b // 2 + 3, 5000) for w, f in CASES]
    else:
        tests = [(b, w, f, 1000) for b, w, f in QUICK_CASES]
    rng = random.Random(20261226)
    failures = 0
    cases = 0
    with tempfile.TemporaryDirectory() as tmp:
        for block_width, width, first, units in tests:
            data = bytes(rng.getrandbits(8) for _ in range(units * width // 8))
            path = os.path.join(tmp, "in")
            with open(path, "wb") as f:
                f.write(data)
            cmd = [exe, path, "-BlockSize=%d" % block_width, "-width=%d" % width, "-first=%d" % first,
                   "-enable-object-cache=0"]
            cases += 1
            proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120)
            expected = reference(data, width, first)
            if proc.returncode != 0 or proc.stdout != expected:
                failures += 1
                print("FAIL (%d code units): %s" % (units, " ".join(cmd)))
                if proc.returncode != 0:
                    print("  exited with %d: %s" % (proc.returncode, proc.stderr.decode(errors="replace").strip()[:400]))
                else:
                    diff = next((i for i, (a, b) in enumerate(zip(expected, proc.stdout)) if a != b),
                                min(len(expected), len(proc.stdout)))
                    print("  output differs from the reference at byte %d (lengths %d, %d)"
                          % (diff, len(expected), len(proc.stdout)))
            elif verbose:
                print("ok (%d code units): %s" % (units, " ".join(cmd)))
    print("%d of %d cases failed" % (failures, cases))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
