#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Minimal cases of the regression tests added since July 1, 2026 (README.md):
#  for a test that covers a fixed bug, the smallest input found that fails
#  without the fix; for the others, a few of the test's own cases, chosen to
#  compile as many of its kernels as they can in a second.  Each case is one run
#  of a tool, with its expected output and exit status (cases.json).
#
#  minimal_test.py [options] <build directory>
#    -j N        run N tests at a time, each with its cases in turn (default: as many as processors, up to 4)
#    -k REGEX    only the cases whose test, fix or id matches
#    --changed   for ctest: with PARABIX_TEST_TIER=core-changed (its default), leave out the
#                cases whose program has not changed since they passed (QA/test_keys.py)
#    --no-test-programs
#                leave out the cases of the programs of tests/, for a build without them
#                (PARABIX_BUILD_TESTS=OFF)
#    --cold      an empty object cache for each test, as at the start of
#                make check (the time each test then takes is shown)
#    --limit S   a test taking more than S seconds is a failure (default: none)
#    --list      list the cases
#    -v          show each run

import argparse
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS = os.path.join(os.path.dirname(os.path.dirname(HERE)), "tests")
sys.path.insert(0, os.path.dirname(HERE))
import testcase
import test_keys


def data(spec):
    """The bytes of a text: a string, or a list of strings and [string, count] pairs."""
    if isinstance(spec, str):
        spec = [spec]
    parts = [s if isinstance(s, str) else s[0] * s[1] for s in spec]
    return "".join(parts).encode("utf-8", "surrogateescape")


def find(build, tool):
    for d in ("bin", "tests/bin", ""):
        path = os.path.join(build, d, tool)
        if os.path.isfile(path) and os.access(path, os.X_OK):
            return path
    return None


def make_tree(directory, tree):
    """Directories, files, symlinks and FIFOs: {"d/": None, "d/f": text, "d/l": {"link": target}, "d/p": {"fifo": true}}."""
    for name, what in tree.items():
        path = os.path.join(directory, name)
        os.makedirs(path if name.endswith("/") else os.path.dirname(path), exist_ok=True)
        if isinstance(what, dict):
            os.mkfifo(path) if "fifo" in what else os.symlink(what["link"], path)
        elif what is not None:
            with open(path, "wb") as f:
                f.write(data(what))


def run(case, build, env, repeat):
    """An error message, or None if the case passes."""
    path = find(build, case["tool"])
    if path is None:
        return "no program %s in %s (build it first)" % (case["tool"], build)
    with tempfile.TemporaryDirectory() as tmp:
        make_tree(tmp, case.get("files", {}))
        for _ in range(repeat):
            try:
                r = testcase.run(testcase.case_id("minimal", [case["id"]]), [path] + case["args"], pin="a minimal case",
                                 cwd=tmp, env=env, capture_output=True, timeout=case.get("timeout", 240),
                                   input=data(case["stdin"]) if "stdin" in case else b"")
            except subprocess.TimeoutExpired:
                return "timed out"
            #  "out_re": a regular expression the whole output must match, for an
            #  output that depends on the host (its processors, its block width)
            if "out_re" in case:
                want = case["out_re"].encode("utf-8")
                same = re.fullmatch(want, r.stdout, re.DOTALL) is not None
            else:
                want = data(case["out"])
                same = r.stdout == want
            if r.returncode != case.get("rc", 0) or not same:
                return "exit %d (expected %d)\n    output   %r\n    expected %r\n    stderr   %r" % (
                    r.returncode, case.get("rc", 0), r.stdout[:200], want[:200], r.stderr[-200:])
            if case.get("err", "") not in r.stderr.decode("utf-8", "replace"):
                return "standard error without %r: %r" % (case["err"], r.stderr[-200:])
    return None


def main():
    parser = argparse.ArgumentParser(description="Minimal cases of the regression tests (QA/minimal/README.md)")
    parser.add_argument("build")
    # (more than the processors take no less time, and each case then takes longer: the slowest
    # reached 52 s with 2 processors, with an empty object cache)
    parser.add_argument("-j", type=int, default=min(4, os.cpu_count() or 1))
    parser.add_argument("-k", metavar="REGEX", default="")
    parser.add_argument("--changed", action="store_true")
    parser.add_argument("--no-test-programs", action="store_true")
    parser.add_argument("--cold", action="store_true")
    parser.add_argument("--limit", type=float)
    parser.add_argument("--list", action="store_true")
    parser.add_argument("-v", action="store_true")
    options = parser.parse_args()
    with open(os.path.join(HERE, "cases.json"), encoding="utf-8") as f:
        cases = json.load(f)
    wanted = [c for c in cases if re.search(options.k, "%s %s %s" % (c["test"], c.get("fix", ""), c["id"]))]
    if not wanted:
        sys.exit("minimal_test: no case matches")
    not_built = 0
    if options.no_test_programs:
        # (By their sources, so that a tool that is missing is still a failure.)
        built = [c for c in wanted if not os.path.isfile(os.path.join(TESTS, c["tool"] + ".cpp"))]
        not_built, wanted = len(wanted) - len(built), built
    keys, passed, unchanged = {}, None, 0
    if options.changed:
        build_keys = test_keys.Keys(options.build)
        passed = test_keys.Passed(os.path.abspath(options.build), "parabix-passed-minimal.json")
        for c in wanted:
            made = build_keys.program(c["tool"])
            keys[c["id"]] = made and test_keys.key_of(build_keys.environment + made + [
                build_keys.file(os.path.abspath(__file__)), json.dumps(c, sort_keys=True)])
        if os.environ.get("PARABIX_TEST_TIER") == "core-changed":
            changed = [c for c in wanted if not passed.has(c["id"], keys[c["id"]])]
            unchanged, wanted = len(wanted) - len(changed), changed
    tests = {}
    for c in wanted:
        tests.setdefault(c["test"], []).append(c)
    if options.list:
        for c in wanted:
            print("%-40s %-10s %s %s" % (c["id"], c.get("fix", "-"), c["tool"], " ".join(c["args"])[:90]))
        return 0
    #  (Most of a cold run is the back end compiling the pipeline; TEST_FLAGS is
    #  appended to the arguments of every Parabix program, see xlit_test_mode.py.)
    flags = os.environ.get("TEST_FLAGS", "")
    if "-backend-optimization-level" not in flags:
        os.environ["TEST_FLAGS"] = (flags + " -backend-optimization-level=none").strip()

    def run_test(test, group):
        """The report of a test, the number of its failures, and the time it took."""
        report, failures, good = [], 0, []
        env = dict(os.environ)
        cache = tempfile.mkdtemp() if options.cold else None
        if cache:
            env["PARABIX_OBJECT_CACHE_DIR"] = cache
        start = time.time()
        for c in group:
            case_env = dict(env, **c.get("env", {}))
            t = time.time()
            error = run(c, os.path.abspath(options.build), case_env, c.get("repeat", 1))
            if error:
                failures += 1
                report.append("FAIL %s%s: %s %s: %s" % (c["id"], " (fix %s)" % c["fix"] if "fix" in c else "", c["tool"],
                                                        " ".join(c["args"]), error))
            else:
                good.append(c["id"])
            if options.v and not error:
                report.append("ok   %.2f s  %s" % (time.time() - t, c["id"]))
        elapsed = time.time() - start
        if cache:
            shutil.rmtree(cache, ignore_errors=True)
        if options.v or (options.limit and elapsed > options.limit):
            report.append("%-45s %.2f s (%d cases)" % (test, elapsed, len(group)))
        if options.limit and elapsed > options.limit:
            failures += 1
            report.append("FAIL %s: over %.1f s" % (test, options.limit))
        return report, failures, elapsed, good

    failures, total, slowest = 0, 0.0, (0.0, "")
    with concurrent.futures.ThreadPoolExecutor(max(options.j, 1)) as pool:
        for test, (report, failed, elapsed, good) in zip(tests, pool.map(run_test, tests, tests.values())):
            for line in report:
                print(line)
            failures += failed
            if passed:
                for c in tests[test]:
                    if c["id"] not in good:
                        passed.remove(c["id"], keys[c["id"]])
                    elif keys[c["id"]]:
                        passed.add(c["id"], keys[c["id"]])
            total += elapsed
            slowest = max(slowest, (elapsed, test))
    if passed:
        passed.save()
    print("minimal_test: %d cases of %d tests, %d failures, %.1f s (slowest: %s, %.2f s)%s%s"
          % (len(wanted), len(tests), failures, total, slowest[1], slowest[0],
             "; %d cases unchanged since they passed" % unchanged if unchanged else "",
             "; %d cases of programs of tests/ left out" % not_built if not_built else ""))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
