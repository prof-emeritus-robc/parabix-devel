#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Checks the Pablo operations on streams of 8 to 64 bit items (pablo_wide_ops) against a reference.
# By default, a few cases complete in about a second; --extended-testing runs all the operations and
# widths with blocks of 128, 256 and, where the processor has AVX-512BW, 512 bits.
#
# usage: pablo_wide_ops_test.py <path to pablo_wide_ops> [--extended-testing] [-v]

import os
import random
import subprocess
import sys
import tempfile

OPS = ["add", "sub", "double", "nested", "copy", "fill", "pack", "bits", "local"]
WIDTHS = [8, 16, 32, 64]
K = 0x35    # the constant operand (as in pablo_wide_ops.cpp)

# The default cases: (block width, bits of an item, operation)
QUICK_CASES = [(256, 16, "nested"), (256, 8, "bits"), (128, 32, "pack"), (256, 32, "local")]


def block_widths():
    widths = [128, 256]
    try:
        with open("/proc/cpuinfo") as f:
            if "avx512bw" in f.read():
                widths.append(512)
    except OSError:
        pass
    return widths


def reference(data, width, op):
    size = width // 8
    mask = (1 << width) - 1
    items = [int.from_bytes(data[i:i + size], "little") for i in range(0, len(data), size)]
    if op in ("bits", "local"):
        c = 1 << (width - 2)
        out = bytearray()
        previous = 0
        for x in items:
            s = (x + K) & mask
            d = (x - K) & mask
            less = int(s < c)
            low, high = (less, less) if op == "local" else (s & 1, d >> (width - 1))
            bits = [less, 1, x < s, previous, low, high, c < d, s == c]
            out.append(sum(int(b) << i for i, b in enumerate(bits)))
            previous = less
        return bytes(out)
    if op == "pack":
        return b"".join((((x + K) & mask) & (mask >> (width // 2))).to_bytes(size // 2, "little") for x in items)
    f = {"add": lambda x: x + K, "sub": lambda x: x - K, "double": lambda x: x + x,
         "nested": lambda x: x + (K - (x + x)), "copy": lambda x: x, "fill": lambda x: K}[op]
    return b"".join((f(x) & mask).to_bytes(size, "little") for x in items)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    exe = sys.argv[1]
    verbose = "-v" in sys.argv[2:]
    if "--extended-testing" in sys.argv[2:]:
        tests = [(b, w, op, n) for b in block_widths() for n in (b // 2 + 3, 5000) for w in WIDTHS for op in OPS
                 if not (op == "pack" and w == 8)]
    else:
        tests = [(b, w, op, 1000) for b, w, op in QUICK_CASES]
    rng = random.Random(20261226)
    failures = 0
    cases = 0
    with tempfile.TemporaryDirectory() as tmp:
        for block_width, width, op, items in tests:
            data = bytes(rng.getrandbits(8) for _ in range(items * width // 8))
            path = os.path.join(tmp, "in")
            with open(path, "wb") as f:
                f.write(data)
            cmd = [exe, path, "-BlockSize=%d" % block_width, "-width=%d" % width, "-op=" + op,
                   "-enable-object-cache=0"]
            cases += 1
            proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120)
            expected = reference(data, width, op)
            if proc.returncode != 0 or proc.stdout != expected:
                failures += 1
                print("FAIL (%d items): %s" % (items, " ".join(cmd)))
                if proc.returncode != 0:
                    print("  exited with %d: %s" % (proc.returncode, proc.stderr.decode(errors="replace").strip()[:400]))
                else:
                    diff = next((i for i, (a, b) in enumerate(zip(expected, proc.stdout)) if a != b),
                                min(len(expected), len(proc.stdout)))
                    print("  output differs from the reference at byte %d (lengths %d, %d)"
                          % (diff, len(expected), len(proc.stdout)))
            elif verbose:
                print("ok (%d items): %s" % (items, " ".join(cmd)))
    print("%d of %d cases failed" % (failures, cases))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
