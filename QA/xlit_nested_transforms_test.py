#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit --nested-transforms (doc/nested-transforms-plan.md): each transform
#  invoked by a :: rule applied as a nested pipeline must give the output of
#  the inline plan of the same mode, UTF-8 (the default) or Unicode
#  (--utf8-mode=0), on the inputs of the CLDR test data.  The nested runs verify their IR (-VerifyIR, with an object
#  cache of their own, as cached kernels are not verified).  The transforms:
#    - Latin-Hangul: Latin-ConjoiningJamo nested in it, and nested in turn
#      within cs_FONIPA-ko (ko-t-cs-fonipa); a partition root of its pipeline
#      whose consumers propagate their termination took the loop exit's
#      thread-local layout from the kernel call it skipped (an instruction
#      not dominating its uses; LLVM's register allocator crashed on it).
#    - Devanagari-Bengali: a filter, then two nested transforms, the masks
#      passed from one to the next (the heap overrun of a managed output taken
#      for a thread-local buffer, and the hang of a kernel with only Greedy
#      inputs, in nested_pipeline_outputs_test.py).
#    - InterIndic-Bengali: insertions and deletions within the nested pipeline.
#  In UTF-8 mode, Devanagari-Bengali lost the conversion of a character split
#  by the end of the bytes given to the nested pipeline (its LookAhead(3)
#  input taken as met by the calling pipeline, which applies no lookahead to a
#  Greedy input).
#  A second nested run must compile nothing (the name of a family call in a
#  pipeline's signature depended on whether its kernel was declared yet).
#  By default only Devanagari-Bengali in UTF-8 mode, within the time of a test with a cold
#  object cache (a cold nested compile of Latin-Hangul takes about 10 s); with
#  --extended-testing, all four, then every file of the CLDR test data, in
#  both modes.
#
#  xlit_nested_transforms_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

CASES = [("Latin-Hangul", "ko-t-cs-fonipa.txt"),
         ("ko-t-cs-fonipa", "ko-t-cs-fonipa.txt"),
         ("Devanagari-Bengali", "und-Beng-t-und-deva.txt"),
         ("InterIndic-Bengali", None)]


def main():
    if len(sys.argv) != 2:
        print("usage: xlit_nested_transforms_test.py <xlit binary> [--extended-testing]")
        return 2
    xlit = sys.argv[1]
    test_data = os.path.join(os.environ.get("PARABIX_CLDR_DIR") or
                             os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "third_party", "cldr"),
                             "common", "testData", "transforms")
    cases = [c for c in CASES if c[0] == "Devanagari-Bengali"]
    if EXTENDED:
        cases = CASES + [(f[:-4], f) for f in sorted(os.listdir(test_data)) if f.endswith(".txt")]
    modes = [("UTF-8", [])]
    if EXTENDED:
        modes.append(("Unicode", ["--utf8-mode=0"]))
    failures = 0
    runs = 0
    with tempfile.TemporaryDirectory() as tmp:
        cache = "-object-cache-dir=" + os.path.join(tmp, "cache")
        for name, data in cases:
            path = os.path.join(tmp, "input.txt")
            if data is None:
                # InterIndic text: the Devanagari inputs restated in InterIndic.
                src = os.path.join(test_data, "und-Beng-t-und-deva.txt")
                with open(src, encoding="utf-8") as f:
                    lines = [l.split("\t")[0] for l in f if "\t" in l and not l.startswith("#")]
                r = subprocess.run([xlit, "--utf8-mode=0", "Devanagari-InterIndic"],
                                   input="\n".join(lines).encode("utf-8") + b"\n", capture_output=True)
                text = r.stdout
            else:
                with open(os.path.join(test_data, data), encoding="utf-8") as f:
                    text = "".join(l.split("\t")[0] + "\n" for l in f
                                   if "\t" in l and not l.startswith("#")).encode("utf-8")
            with open(path, "wb") as f:
                f.write(text)
            for mode, flags in modes:
                runs += 1
                inline = subprocess.run([xlit] + flags + [name, path], capture_output=True)
                if inline.returncode != 0:
                    print("FAIL: %s (%s mode): the inline plan exits with %d" % (name, mode, inline.returncode))
                    failures += 1
                    continue
                nested = subprocess.run([xlit, cache, "-VerifyIR", "--nested-transforms"] + flags + [name, path],
                                        capture_output=True)
                if nested.returncode != 0 or nested.stdout != inline.stdout:
                    a = inline.stdout.split(b"\n")
                    b = nested.stdout.split(b"\n")
                    differ = sum(1 for i in range(max(len(a), len(b)))
                                 if (a[i] if i < len(a) else None) != (b[i] if i < len(b) else None))
                    print("FAIL: %s (%s mode): exit %d, %d lines differ from the inline plan %s" % (
                        name, mode, nested.returncode, differ, nested.stderr.decode("utf-8", "replace")[-300:]))
                    failures += 1
                    continue
                # The second run finds every kernel and pipeline in the cache (a
                # family call's name in a pipeline's signature depended on whether
                # the compile threads had declared the kernel yet: the top-level
                # pipeline was compiled again).
                again = subprocess.run([xlit, cache, "-VerifyIR", "-trace-object-cache", "--nested-transforms"]
                                       + flags + [name, path], capture_output=True)
                wrote = [l for l in again.stderr.decode("utf-8", "replace").split("\n") if l.startswith("Wrote")]
                if again.returncode != 0 or again.stdout != inline.stdout or wrote:
                    print("FAIL: %s (%s mode): the second nested run exits with %d, compiles %d objects again: %s" % (
                        name, mode, again.returncode, len(wrote), "; ".join(wrote[:3])))
                    failures += 1
    print("%d runs (%d transforms, %d modes): %d failed" % (runs, len(cases), len(modes), failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
