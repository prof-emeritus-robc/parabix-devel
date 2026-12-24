#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Checks partition_lag (see partition_lag.cpp) against a reference, over random texts whose lengths leave
# various numbers of blocks after the last step of 512 items, for several block widths, segment sizes and
# numbers of threads.
#
# usage: partition_lag_test.py <path to partition_lag>

import os
import random
import subprocess
import sys
import tempfile

LENGTHS = [0, 100, 5000, 40000, 40300, 40700, 41100]
CONFIGURATIONS = [["-BlockSize=128"], ["-BlockSize=256"], ["-BlockSize=128", "-thread-num=1"],
                  ["-BlockSize=128", "-segment-size=1024"]]


def reference(data):
    kept = [c for c in data if c & 0x80]
    following = kept[1:] + [0]
    x = [n ^ (0xFF if c & 1 else 0) for c, n in zip(kept, following)]
    return bytes(x[1:] + [0])[:len(kept)], sum(1 for c in kept if (c & 3) == 3)


def main():
    if len(sys.argv) != 2:
        print(__doc__ or "usage: partition_lag_test.py <path to partition_lag>")
        return 2
    rng = random.Random(20261224)
    failures = cases = 0
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "in.bin")
        for n in LENGTHS:
            # (three bytes of four have bit 7 set)
            data = bytes(rng.getrandbits(7) | (0x80 if rng.randrange(4) else 0) for _ in range(n))
            with open(path, "wb") as f:
                f.write(data)
            expected, count = reference(data)
            for config in CONFIGURATIONS:
                cases += 1
                r = subprocess.run([sys.argv[1], path] + config, capture_output=True, timeout=60)
                if r.returncode != 0 or r.stdout != expected or r.stderr.split() != [str(count).encode()]:
                    failures += 1
                    first = next((i for i, (a, b) in enumerate(zip(expected, r.stdout)) if a != b),
                                 min(len(expected), len(r.stdout)))
                    print("FAIL %d bytes %s: exit %d, first difference at %d of %d (%d written), count %s, expected %d"
                          % (n, " ".join(config), r.returncode, first, len(expected), len(r.stdout),
                             r.stderr[-200:], count))
    print("partition_lag_test: %d of %d cases failed" % (failures, cases))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
