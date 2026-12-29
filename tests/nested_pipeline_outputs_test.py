#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Checks the output of nested_pipeline_outputs (each input byte repeated k times by a nested
# pipeline kernel) against a reference computed here, for the declarations of the nested output
# (unknown, bounded or fixed rate; managed or not) and of the nested pipeline (declared
# internally synchronized or not), with and without a copy kernel after the expansion inside the
# nested pipeline, on one thread and on four.  Cases that failed before their fixes (issue #31):
#   - the fixed rate on four threads crashed: the nested pipeline took its output buffer, which
#     the outer pipeline owns, for its own;
#   - without -sync, the nested pipeline compiled as a main program, with threads of its own;
#   - variable rates on four threads with the copy kernel wrote zeros without end or released a
#     buffer twice: the outer pipeline ran the internally synchronized nested pipeline
#     data-parallel, and its produced count went backwards.
#   - -TraceDynamicBuffers wrote invalid IR: the outer pipeline passed the expansion callback to
#     a nested pipeline only for a managed output, and a pipeline kernel always expects it; an
#     unknown-rate output without ManagedBuffer() was not traced, and a null callback was passed.
#   - two inputs of a nested pipeline given one stream set: the error report indexed the kernels
#     with the pipeline's input vertex, and crashed (the test now gives each a stream set).
#   - -delete lost the end of the output: the calling pipeline took the nested pipeline's final
#     invocation as its termination, before its partitions after the deletion had finished.
#   - -stage-deferred overran the heap: a managed output read in its producer's partition was
#     taken for a thread-local buffer (a slot of size 0, no consumed count); then, on inputs over
#     about 10 KB, it hung: a kernel with only Greedy inputs took the first to close for its final
#     segment, and was called again and again in that segment, before the others could close.
#   - a nested pipeline with fixed-rate inputs lost input: the outer pipeline took the items it
#     gave as processed, but a partition of the nested pipeline may need more per stride (-delete,
#     -wide) or lookahead (-ahead), and left some.  The nested inputs are now made Deferred, and
#     fixed-rate outputs too.  With lookahead, a nested pipeline was also given items past the end
#     of the input, and told that its input had ended a stride too early.
#   - with fixed rates only, segments were processed twice or the output overrun, rarely: the
#     outer pipeline runs the nested pipeline data-parallel, and let the next thread in before
#     it had written the item counts from which that thread starts (-segment-size=1 made it
#     frequent).  Since f79106ca the inputs of a nested pipeline are Deferred, and it no longer
#     runs data-parallel: with the fault put back, the same code is generated.  What is
#     checked is that it does not (in the pipeline's graph), and one run of each case.
#   - a part of the output was zeros: when the last nested kernel ended, the clearing of its
#     unwritten output rounded the end of the range up from an offset in the circular buffer, whose
#     capacity is no multiple of the alignment (the expansion, 7 blocks), and so zeroed items not
#     yet read.  With one thread this depends only on the length of the input and the block width.
#
# usage: nested_pipeline_outputs_test.py <path to nested_pipeline_outputs> [-v]

import functools
import os
import random
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "QA"))
import testcase

VARIANTS = [[], ["-fixed"], ["-bounded"], ["-bounded", "-managed=false"], ["-managed=false"], ["-sync=false"]]

SIZE = 100003      # of the input, unless a case has another

# Lengths at which the clearing of the unwritten output reached unread items, one for each block
# width (the last, for 512-bit blocks, is run at the default width).
CLEARING_SIZES = {"-BlockSize=128": 1103, "-BlockSize=256": 945, "": 2905}

# Why a case is in the core tier whatever it covers (QA/testcase.py).
def pin_of(flags, size):
    if "-stage-extra=2" in flags and "-segment-size=1" in flags:
        return "threads that hand over segments of one stride"
    if "-trace-expansions" in flags:
        return "kernels loaded from the object cache"
    if flags == ["-wide=3", "-ahead=70", "-thread-num=1", "-segment-size=1", "-BlockSize=256"] and size == 4097:
        return "output cleared past the space reserved (d79e1fcf): the only case of the grid that found it"
    if size in CLEARING_SIZES.values():
        return "output cleared past the space reserved (d79e1fcf)"
    return None

@functools.lru_cache(maxsize=None)      # (many cases have the same)
def expected_output(data, k, delete, ahead):
    """The data from the position ahead, then as many 0s, k times each byte, without any a."""
    text = data[ahead:] + bytes(min(ahead, len(data)))
    copies = [bytes([c]) * k for c in range(256)]
    if delete:
        copies[ord("a")] = b""
    return b"".join([copies[c] for c in text])


def data_parallel(program, flags, path):
    """The nested pipelines that a pipeline runs data-parallel (state free), of all it has."""
    graph = subprocess.run([program, "-expand=6"] + flags + ["-PrintPipelineGraph", path], stdout=subprocess.DEVNULL,
                           stderr=subprocess.PIPE, timeout=60).stderr.decode("utf-8", "replace")
    nested = re.findall(r'^v\d+ \[label="\[\d+\] P[0-9a-f]{40}\b.*', graph, re.M)
    return ["<StateFree>" in line for line in nested]


def main():
    args = [a for a in sys.argv[1:] if a != "-v"]
    verbose = "-v" in sys.argv[1:]
    if len(args) != 1:
        print(__doc__ if __doc__ else "usage: nested_pipeline_outputs_test.py <path to nested_pipeline_outputs> [-v]")
        return 2
    program = args[0]
    rng = random.Random(31)
    data = bytes(rng.choice(b"abcdefghij") for _ in range(SIZE))
    cases = []
    for k in [6]:
        cases.append((k, ["-nested=false", "-thread-num=1"]))
        for v in VARIANTS:
            for copy in [[], ["-copy=false"]]:
                cases.append((k, v + copy + ["-thread-num=1"]))
                cases.append((k, v + copy + ["-thread-num=4"]))
        # -TraceDynamicBuffers adds arguments to each kernel's segment function; the history it
        # writes on stderr is not checked.
        for v in [[], ["-fixed"], ["-managed=false"]]:
            cases.append((k, v + ["-TraceDynamicBuffers", "-thread-num=4"]))
        # -trace-expansions, twice: the second run loads the kernels from the object cache, where
        # the trace function was not found while the kernel linked it as its body was generated.
        for v in [["-nested=false"], []]:
            cases += [(k, v + ["-trace-expansions", "-thread-num=4"])] * 2
        # A chain of nested pipelines after the first (-stages, written to measure their cost).
        for n in [["-nested=false"], []]:
            cases.append((k, n + ["-stages=3", "-stage-kernels=2", "-thread-num=4"]))
        # The run-time form of CreatePipeline (a PipelineConfig), with every output declaration,
        # and with nested pipelines of several streams in and out (-stage-extra).
        for v in VARIANTS:
            cases.append((k, v + ["-runtime", "-thread-num=4"]))
        for n in [["-nested=false"], ["-runtime"]]:
            cases.append((k, n + ["-stages=3", "-stage-kernels=2", "-stage-extra=2", "-thread-num=4"]))
        cases.append((k, ["-runtime", "-stages=3", "-stage-kernels=2", "-stage-extra=2", "-stage-unknown", "-thread-num=4"]))
        # -EnableCycleCounter adds code to count the cycles of each kernel; the report on stderr
        # is not checked.
        cases.append((k, ["-runtime", "-stages=3", "-stage-kernels=2", "-stage-extra=2", "-EnableCycleCounter", "-thread-num=4"]))
        # Deletions in the nested pipeline (FilterByMask), with its input declared GreedyRate(1),
        # Deferred(), or with a fixed-rate input (made Deferred by ProgramBuilder::makeKernel).
        for v in [[], ["-copy=false"], ["-bounded"], ["-managed=false"]]:
            for t in ["-thread-num=1", "-thread-num=4"]:
                cases.append((k, v + ["-delete", "-runtime", "-deferred-input", t]))
                cases.append((k, v + ["-delete", "-runtime", t]))
                cases.append((k, v + ["-delete", t]))
        cases.append((k, ["-delete", "-nested=false", "-thread-num=4"]))
        # Chains of nested pipelines with several Greedy, Deferred inputs and UnknownRate,
        # ManagedBuffer outputs (xlit --nested-transforms: the text and the masks).
        for t in ["-thread-num=1", "-thread-num=4"]:
            cases.append((k, ["-runtime", "-stages=2", "-stage-extra=1", "-stage-unknown", "-stage-deferred", t]))
            cases.append((k, ["-runtime", "-stages=3", "-stage-extra=2", "-stage-unknown", "-stage-deferred",
                              "-delete", "-deferred-input", t]))
        # Short segments, for the races between the threads that run a nested pipeline.  Less
        # input: with a segment of one stride the threads hand over thousands of times, and
        # on a loaded machine (ctest -j on a FreeBSD VM) the whole input took over the 60 s limit.
        for v in [["-stages=3", "-stage-kernels=2"], ["-stages=1", "-stage-kernels=1"], ["-stages=1", "-stage-kernels=2", "-fixed"]]:
            for t in ["-thread-num=2", "-thread-num=4"]:
                cases += [(k, ["-runtime"] + v + ["-stage-extra=2", "-segment-size=1", t], 40001)]
        # Nested pipelines that process less of a fixed-rate input than they are given: a kernel with
        # a stride of several blocks, or lookahead.  The lengths leave partial strides at the end.
        for size in [0, 1, 136, 200, 300, 1000, 4097, 5000, 40001]:
            for v in [["-delete"], ["-wide=4"], ["-wide=4", "-fixed"], ["-ahead=70"], ["-ahead=70", "-fixed"],
                      ["-ahead=70", "-delete"], ["-wide=3", "-ahead=70"], ["-wide=3", "-ahead=70", "-delete"]]:
                for t in [["-thread-num=1", "-segment-size=1"], ["-thread-num=2"]]:
                    for block in ["-BlockSize=128", "-BlockSize=256"]:
                        cases.append((k, v + t + [block], size))
    for block, size in CLEARING_SIZES.items():
        cases.append((7, ["-runtime", "-fixed", "-stages=1", "-stage-kernels=1", "-stage-extra=1",
                          "-segment-size=1", "-thread-num=1"] + ([block] if block else []), size))
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        paths = {}
        for case in cases:
            k, flags = case[:2]
            size = case[2] if len(case) > 2 else len(data)
            if size not in paths:
                paths[size] = os.path.join(tmp, "input%d.txt" % size)
                with open(paths[size], "wb") as f:
                    f.write(data[:size])
            path = paths[size]
            cmd = [program, "-expand=%d" % k] + flags + [path]
            case_id = testcase.case_id("nested_pipeline_outputs", flags, size)
            if not testcase.selected(case_id):
                continue
            ahead = max([int(f[7:]) for f in flags if f.startswith("-ahead=")] + [0])
            expected = expected_output(data[:size], k, "-delete" in flags, ahead)
            try:
                r = testcase.run(case_id, cmd, pin=pin_of(flags, size), capture_output=True, timeout=60)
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
        # (With fixed rates only: those that ran data-parallel.)
        for flags in [["-fixed"], ["-runtime", "-fixed", "-stages=1", "-stage-kernels=2", "-stage-extra=2"]]:
            marked = data_parallel(program, flags + ["-thread-num=4"], paths[40001])
            if not marked or any(marked):
                failures += 1
                print("FAIL: %s: nested pipelines that run data-parallel: %s" % (" ".join(flags), marked))
    print("%d cases: %d failed%s" % (len(cases) + 2, failures, testcase.left_out()))
    return 1 if failures else 0

if __name__ == "__main__":
    sys.exit(main())
