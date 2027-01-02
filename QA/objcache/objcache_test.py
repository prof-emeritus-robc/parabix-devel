#!/usr/bin/env python3
#
# Part of the Parabix Project, under the Open Software License 3.0.
# SPDX-License-Identifier: OSL-3.0
#
# Tests that cached kernels are keyed by the source of the modules they depend
# on (see cmake/ParabixSourceHash.cmake and Kernel::getSourceTag).  Each tool
# runs with --trace-object-cache against a fresh cache directory.
#
# Quick checks (always run; wcount and a small hexlines input, so that ctest
# stays fast):
#   - a first run compiles and writes every kernel; a second run, with
#     -VerifyCache, reads every kernel back from the cache and verifies that it
#     matches the IR generated for it now;
#   - every kernel's tag comes from a registered source hash, and the cache
#     name of every kernel ends with that tag;
#   - objects are shared by IR: with the .kernel files gone (as after a change of
#     source that changes no IR), every kernel gets its object back without being
#     compiled, and a damaged object is not used;
#   - hosts: entries of another processor are not used, but compiled for this one;
#   - optimization levels: an object is replaced by one of higher levels, which
#     then serves runs at lower levels, and every .kernel file that names it;
#   - names: runs with options that change the code of a pipeline, and runs of icgrep
#     that share a pipeline but not the regular expression, one after the other on one
#     cache, with -VerifyCache: each finds the code that would be generated for it;
#   - a pipeline compiled around kernels read from the cache sees their full
#     state (hexlines, three threads), so that stateful kernels are not run
#     data parallel.
#
# Full checks (--full, or --build-dir): the quick checks for icgrep as well,
# which takes many seconds to compile from an empty cache.
#
# Rebuild checks (--build-dir): for each scenario, append a comment to one
# source file, rebuild the tools, and check that exactly the kernels whose
# code generation depends on the edited module (per the module lists in
# <build>/srchash/*.inputs), and the pipelines holding them, are recompiled,
# while all the others are read from the cache.  The scenarios cover a module
# of the RE front end, the pipeline compiler (only pipelines depend on it), the
# pipeline driver and kernel.core (every kernel depends on those).  The file is then
# restored and rebuilt, and every kernel must be read from the cache, and
# verified, again.  These checks edit the source tree (restoring it afterwards)
# and rebuild much of the framework; `make objcache_test` runs them.
#
# Usage: python3 objcache_test.py [options] <bin_dir>
#
#   python3 objcache_test.py ../build/bin                       (ctest)
#   python3 objcache_test.py --build-dir ../build ../build/bin
#

import argparse
import os
import random
import re
import shlex
import signal
import subprocess
import sys
import tempfile
import time

SOURCE_DIR = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# (module, file in that module) edited by each rebuild scenario.
SCENARIOS = {
    're.printer': 'lib/re/printer/re_printer.cpp',
    # the pipeline compiler: only pipeline kernels depend on it
    'kernel.pipeline': 'lib/kernel/pipeline/compiler/codegen/pipeline_logic.cpp',
    # the driver optimizes and compiles every kernel
    'kernel.pipeline/driver': 'lib/kernel/pipeline/driver/driver.cpp',
    'kernel.core': 'lib/kernel/core/kernel.cpp',
}

EDIT_MARKER = '\n// objcache_test.py: temporary edit\n'

TAG_LINE = re.compile(r'^Source tag of (.*): ([0-9a-f]{16}) \((.*?) of ([^,)]*)(, with the tags of its nested kernels)?\)$')
LOOKUP_LINE = re.compile(r'^(No cache file|Read cache file|Failed to load cache file|Mismatched signature in cache file|'
                         r'Recompiling at a higher optimization level): (\S+)\.kernel')
WRITE_LINE = re.compile(r'^Wrote cache file: (\S+)\.kernel')
VERIFY_LINE = re.compile(r'^(Verified cache file|Not verified \(nondeterministic code generation\)): parabix-host-[0-9a-f]{16}_(\S+)\.kernel')


class Lookup:
    def __init__(self, name, tag, basis, image, nested):
        self.name = name
        self.tag = tag
        self.basis = basis
        self.image = image
        self.nested = nested
        self.result = None
        self.cache_name = None
        self.verified = False
        self.unverifiable = False

    def hit(self):
        return self.result == 'Read cache file'


class Failures:
    def __init__(self):
        self.messages = []

    def check(self, condition, message):
        if not condition:
            self.messages.append(message)
            print('FAIL: ' + message)
        return condition


def parse_args():
    parser = argparse.ArgumentParser(description='Object cache source-tag test.')
    parser.add_argument('bin_dir', help='directory holding the icgrep, wcount and hexlines executables')
    parser.add_argument('--full', action='store_true', help='also run the quick checks for icgrep')
    parser.add_argument('--build-dir', help='build directory; enables the rebuild checks (implies --full)')
    parser.add_argument('-j', '--jobs', type=int, default=4,
                        help='parallel jobs for the rebuilds (default: %(default)s)')
    parser.add_argument('--scenarios', default=','.join(SCENARIOS),
                        help='comma-separated rebuild scenarios (default: %(default)s)')
    parser.add_argument('--flags', default='',
                        help='extra flags to pass to the executables under test')
    parser.add_argument('-v', '--verbose', action='store_true', help='show each invocation and its trace')
    return parser.parse_args()


class Tool:
    def __init__(self, name, args):
        self.name = name
        self.args = args


def make_tools(args, work_dir):
    text = os.path.join(work_dir, 'input.txt')
    with open(text, 'w') as f:
        f.write('hello world\nfoo bar\nworkers of the world\n')
    tools = [Tool('wcount', [text])]
    if args.full or args.build_dir:
        tools.append(Tool('icgrep', ['wor[a-z]+', text]))
    return tools


def run_tool(args, tool, cache_dir, verify=False, trace=None):
    cmd = [os.path.join(args.bin_dir, tool.name), '--trace-object-cache', '--object-cache-dir=' + cache_dir]
    if verify:
        cmd.append('-VerifyCache')
    cmd += shlex.split(args.flags) + tool.args
    if args.verbose:
        print('Doing: ' + ' '.join(shlex.quote(c) for c in cmd))
    result = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, universal_newlines=True,
                            timeout=600)
    if args.verbose:
        print(result.stderr)
    if result.returncode != 0:
        raise RuntimeError('%s exited with %d:\n%s' % (tool.name, result.returncode, result.stderr))
    if trace is not None:
        trace += result.stderr.splitlines()
    lookups = []
    written = []
    verified = set()
    unverifiable = set()
    for line in result.stderr.splitlines():
        m = VERIFY_LINE.match(line)
        if m:
            (verified if m.group(1).startswith('Verified') else unverifiable).add(m.group(2))
            continue
        m = TAG_LINE.match(line)
        if m:
            lookups.append(Lookup(m.group(1), m.group(2), m.group(3), m.group(4), m.group(5) is not None))
            continue
        m = LOOKUP_LINE.match(line)
        if m and lookups and lookups[-1].result is None:
            lookups[-1].result = m.group(1)
            lookups[-1].cache_name = m.group(2)
            continue
        m = WRITE_LINE.match(line)
        if m:
            written.append(m.group(1))
    for k in lookups:
        k.verified = k.cache_name in verified
        k.unverifiable = k.cache_name in unverifiable
    return lookups, written


def check_verified(failures, what, k):
    return failures.check(k.verified and not k.unverifiable, '%s: %s was not verified' % (what, describe(k)))


def describe(lookup):
    return '%s [%s, %s]' % (lookup.name, lookup.tag, lookup.image)


def long_name_checks(args, tool, failures):
    """Options that are part of the names of the entries may be of any length, and each value has its own entries."""
    # (aes is a feature of both x86 and ARM)
    features = '--cpu-features=' + ','.join(['-aes'] * 80)
    salt = '--object-cache-salt=' + 's' * 300
    with tempfile.TemporaryDirectory(prefix='objcache-') as cache_dir:
        names = set()
        for options in ([], [features], [features + ',-aes'], [salt], [salt + 's'], [features, salt]):
            what = 'long options (%s)' % ' '.join(o[:24] for o in options)
            first, written = run_tool(args, Tool(tool.name, options + tool.args), cache_dir)
            failures.check(len(written) == len(first) > 0 and not any(k.hit() for k in first),
                           '%s: wrote %d of %d kernels' % (what, len(written), len(first)))
            second, written = run_tool(args, Tool(tool.name, options + tool.args), cache_dir)
            failures.check(not written and all(k.hit() for k in second), '%s: second run wrote %s' % (what, written))
            files = set(os.listdir(cache_dir))
            failures.check(len([f for f in files - names if f.endswith('.o')]) > 0, '%s: no objects of its own' % what)
            names = files


def quick_checks(args, tools, failures):
    for tool in tools:
        with tempfile.TemporaryDirectory(prefix='objcache-') as cache_dir:
            first, written = run_tool(args, tool, cache_dir)
            failures.check(len(first) > 0, '%s: no kernels were traced' % tool.name)
            for k in first:
                failures.check(k.result == 'No cache file', '%s, first run: %s: %s' % (tool.name, describe(k), k.result))
                failures.check(k.basis == 'source hash',
                               '%s: tag of %s does not come from a source hash (%s)' % (tool.name, describe(k), k.basis))
                failures.check(k.cache_name is not None and k.cache_name.endswith('_' + k.tag),
                               '%s: cache name %s does not end with the tag %s' % (tool.name, k.cache_name, k.tag))
            failures.check(sorted(written) == sorted(k.cache_name for k in first),
                           '%s, first run: wrote %s, looked up %s' % (tool.name, sorted(written),
                                                                      sorted(k.cache_name for k in first)))
            failures.check(any(k.nested for k in first), '%s: no pipeline was traced' % tool.name)
            second, written = run_tool(args, tool, cache_dir, verify=True)
            failures.check(sorted(k.cache_name for k in second) == sorted(k.cache_name for k in first),
                           '%s: second run looked up different kernels' % tool.name)
            for k in second:
                failures.check(k.hit(), '%s, second run: %s: %s' % (tool.name, describe(k), k.result))
                check_verified(failures, '%s, second run' % tool.name, k)
            failures.check(not written, '%s, second run: wrote %s' % (tool.name, written))
            print('%s: %d kernels written, then read back and verified' % (tool.name, len(first)))


def cache_files(cache_dir, extension):
    """name -> (contents, inode) of the files of a cache; a file written anew has a new inode."""
    found = {}
    for name in os.listdir(cache_dir):
        if name.endswith(extension):
            path = os.path.join(cache_dir, name)
            with open(path, 'rb') as f:
                found[name] = (f.read(), os.stat(path).st_ino)
    return found


def shared_object_checks(args, tool, failures):
    """Objects are found by the IR of a kernel, and kept at the highest levels asked for."""
    def run(what, cache_dir, levels=None):
        flags = ['-optimization-level=' + levels, '-backend-optimization-level=' + levels] if levels else []
        trace = []
        lookups, written = run_tool(args, Tool(tool.name, flags + tool.args), cache_dir, trace=trace)
        failures.check(len(lookups) > 0, 'shared objects, %s: no kernels were traced' % what)
        return lookups, written, trace

    def count(trace, pattern):
        return sum(re.match(pattern, line) is not None for line in trace)

    with tempfile.TemporaryDirectory(prefix='objcache-') as cache_dir:
        first, _, _ = run('first', cache_dir)
        n = len(first)
        kernels, objects = cache_files(cache_dir, '.kernel'), cache_files(cache_dir, '.o')
        failures.check(len(kernels) == n and 0 < len(objects) <= n,
                       'shared objects: %d kernels, %d .kernel files, %d objects' % (n, len(kernels), len(objects)))

        for name in kernels:
            os.remove(os.path.join(cache_dir, name))
        lookups, written, trace = run('no .kernel files', cache_dir)
        failures.check(not any(k.hit() for k in lookups) and not written and count(trace, 'Object of the same IR: ') == n,
                       'shared objects: compiled %s, whose objects are in the cache' % written)
        failures.check(cache_files(cache_dir, '.o') == objects, 'shared objects: objects were replaced by the same')
        failures.check(set(cache_files(cache_dir, '.kernel')) == set(kernels), 'shared objects: .kernel files not restored')

        # as if made on another processor: not used, whatever instructions they have
        host = re.match('parabix-(host-[0-9a-f]{16})_', sorted(kernels)[0])
        if failures.check(host is not None, 'hosts: no host in the name of %s' % sorted(kernels)[0]):
            other = 'host-' + '0' * 16
            for name in list(kernels) + list(objects):
                os.rename(os.path.join(cache_dir, name), os.path.join(cache_dir, name.replace(host[1], other)))
            lookups, written, trace = run('another host', cache_dir)
            failures.check(not any(k.hit() for k in lookups) and len(written) == n and
                           count(trace, 'Object of the same IR: ') == 0,
                           'hosts: used the entries of another host (wrote %d of %d)' % (len(written), n))
            failures.check(set(cache_files(cache_dir, '.o')) ==
                           set(objects) | {name.replace(host[1], other) for name in objects},
                           'hosts: the entries of two hosts are not kept apart')

        # as if compiled for another module, or damaged on the way: neither may be used
        victim = sorted(objects)[0]
        for what, contents in (('damaged', bytes([objects[victim][0][0] ^ 1]) + objects[victim][0][1:]),
                               ('truncated', objects[victim][0][:-1]), ('empty', b'')):
            with open(os.path.join(cache_dir, victim), 'wb') as f:
                f.write(contents)
            lookups, written, trace = run(what, cache_dir)
            failures.check(len(written) == 1 and count(trace, 'Invalid object file: ') >= 1,
                           'shared objects: %s object: wrote %s' % (what, written))
            failures.check(cache_files(cache_dir, '.o')[victim][0] == objects[victim][0],
                           'shared objects: %s object: not replaced' % what)

    with tempfile.TemporaryDirectory(prefix='objcache-') as cache_dir:
        run('low', cache_dir, 'none')
        low_kernels, low = cache_files(cache_dir, '.kernel'), cache_files(cache_dir, '.o')
        lookups, written, _ = run('high', cache_dir, 'standard')
        high = cache_files(cache_dir, '.o')
        failures.check(len(written) == n and all(k.result == 'Recompiling at a higher optimization level' for k in lookups),
                       'levels: %d of %d kernels recompiled at a higher level' % (len(written), n))
        failures.check(set(high) == set(low) and all(high[o] != low[o] for o in low),
                       'levels: objects of the higher level did not replace those of the lower')
        lookups, written, trace = run('low again', cache_dir, 'none')
        failures.check(all(k.hit() for k in lookups) and not written
                       and count(trace, r'Read cache file: .*\(standard/standard\)$') == n,
                       'levels: objects of a higher level not used at a lower one (wrote %s)' % written)
        # By the IR alone, too: a kernel new to the cache gets the higher object, at a lower level
        for name in low_kernels:
            os.remove(os.path.join(cache_dir, name))
        lookups, written, trace = run('low, by IR', cache_dir, 'none')
        failures.check(not written and count(trace, r'Object of the same IR: .*\(standard/standard\)$') == n,
                       'levels: objects of a higher level not found by the IR at a lower one (wrote %s)' % written)
        failures.check(cache_files(cache_dir, '.o') == high, 'levels: a run at a lower level changed the objects')
        # Another .kernel file of the same object (here, those written at the lower level) gets the higher one
        for name, (contents, _) in low_kernels.items():
            with open(os.path.join(cache_dir, name), 'wb') as f:
                f.write(contents)
        lookups, written, _ = run('high, .kernel files of the lower level', cache_dir, 'standard')
        failures.check(all(k.hit() for k in lookups) and not written,
                       'levels: .kernel files older than their objects not used (wrote %s)' % written)
    print('%s: objects shared by IR, and replaced by those of higher levels only' % tool.name)


def cache_name_checks(args, failures, work_dir):
    """What changes the code of a kernel must change its name, or a run uses the code of another."""
    path = os.path.join(work_dir, 'names_input.txt')
    with open(path, 'w') as f:
        f.write('hello world\nabcabc\nbbbbbb \u00e9\n')

    def runs(program, variants):
        tool = os.path.join(args.bin_dir, program)
        if not os.path.exists(tool):
            return
        with tempfile.TemporaryDirectory(prefix='objcache-') as cache_dir:
            for variant in variants:
                cmd = [tool, '--object-cache-dir=' + cache_dir, '-VerifyCache'] + shlex.split(args.flags) + variant + [path]
                result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=600)
                failures.check(result.returncode in (0, 1) and b'ERROR' not in result.stderr, 'names: %s %s: %s' % (
                    program, ' '.join(variant), result.stderr.decode('utf-8', 'replace')[:200]))
                yield variant, result.stderr.decode('utf-8', 'replace')

    # (-SerializeThreads is left out: hexlines does not compile with it.)
    for _ in runs('hexlines', [[], ['-VerifyIR'], ['-DisableInOutAttributes'], ['-DisableThreadLocalStreamSets'], ['-TraceCounts'],
                               ['-EnableCycleCounter'], ['-asserts=pipeline'], []]):
        pass
    # These regular expressions have the same pipelines, which call the RE kernel by pointer.
    named = {}
    for variant, report in runs('icgrep', [['-c', 'abc'], ['-c', 'w[a-z]r'],
                                           ['-c', '-EnableCycleCounter', 'abc'], ['-c', '-EnableCycleCounter', 'w[a-z]r']]):
        named[' '.join(variant)] = set(re.findall(r'\bRE[^:\s]*:[0-9a-f]{40}', report))
    reports = [v for k, v in named.items() if 'Cycle' in k]
    failures.check(not named or (all(reports) and not reports[0] & reports[1]),
                   'names: a cycle counter report names the RE kernel of another run: %s' % reports)
    print('names: options and regular expressions that share a cache checked')


def cached_kernel_state_check(args, failures, work_dir):
    """A pipeline compiled around kernels read from the cache must see their full state.

    hexlines populates an empty cache; hexlines -EnableCycleCounter then compiles a new
    pipeline that reads those kernels back.  Kernels with carries (e.g., Hexify) must not
    be treated as state free there, or multithreaded runs corrupt their carries."""
    hexlines = os.path.join(args.bin_dir, 'hexlines')
    if not os.path.exists(hexlines):
        return
    rng = random.Random(1)
    data = b'\n'.join(bytes(rng.choice(b'abcdefXYZ0189 ') for _ in range(rng.randrange(120)))
                       for _ in range(5000))
    path = os.path.join(work_dir, 'hexlines_input.txt')
    with open(path, 'wb') as f:
        f.write(data)
    expected = '\n'.join(' '.join('%02X' % c for c in line) for line in data.split(b'\n')).encode()
    with tempfile.TemporaryDirectory(prefix='objcache-') as cache_dir:
        cmd = [hexlines, '--object-cache-dir=' + cache_dir] + shlex.split(args.flags)
        subprocess.run(cmd + [path], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=600)
        result = subprocess.run(cmd + ['-EnableCycleCounter', '--thread-num=3', path],
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=600)
        failures.check(result.returncode == 0 and result.stdout == expected,
                       'hexlines: pipeline compiled around cached kernels produced wrong output')
    print('hexlines: pipeline compiled around cached kernels checked')


def image_modules(build_dir, image):
    """The Parabix modules the image named IMAGE depends on, from build/srchash/<target>.inputs."""
    target = image
    if target.startswith('libparabix_'):
        target = target[len('libparabix_'):]
        for ext in ('.dylib', '.so', '.a'):
            if target.endswith(ext):
                target = target[:-len(ext)]
    path = os.path.join(build_dir, 'srchash', re.sub(r'[^A-Za-z0-9_]', '_', target) + '.inputs')
    with open(path) as f:
        first = f.readline()
    if not first.startswith('# modules:'):
        raise RuntimeError('%s has no module list' % path)
    return set(first[len('# modules:'):].split())


def rebuild(args, tools):
    cmd = ['cmake', '--build', args.build_dir, '--target'] + [t.name for t in tools] + ['--parallel', str(args.jobs)]
    if args.verbose:
        print('Doing: ' + ' '.join(cmd))
    subprocess.run(cmd, check=True, stdout=None if args.verbose else subprocess.DEVNULL)


def expected_misses(args, lookups, module):
    """Kernels whose image depends on MODULE miss; so do pipelines holding a kernel that misses."""
    affected = {k.cache_name for k in lookups if module in image_modules(args.build_dir, k.image)}
    if any(not k.nested for k in lookups if k.cache_name in affected):
        affected |= {k.cache_name for k in lookups if k.nested}
    return affected


def rebuild_checks(args, tools, failures):
    with tempfile.TemporaryDirectory(prefix='objcache-') as cache_dir:
        for tool in tools:
            run_tool(args, tool, cache_dir)
        for module in args.scenarios.split(','):
            path = os.path.join(SOURCE_DIR, SCENARIOS[module])
            with open(path, 'rb') as f:
                original = f.read()
            try:
                # GNU make compares whole-second timestamps: let a second pass so the
                # edited file is newer than everything the previous build produced.
                time.sleep(1.1)
                with open(path, 'ab') as f:
                    f.write(EDIT_MARKER.encode())
                rebuild(args, tools)
                for tool in tools:
                    lookups, _ = run_tool(args, tool, cache_dir)
                    expected = expected_misses(args, lookups, module)
                    missed = {k.cache_name for k in lookups if not k.hit()}
                    for k in lookups:
                        should_miss = k.cache_name in expected
                        failures.check(should_miss != k.hit(), '%s, after editing %s: %s: %s (expected %s)' % (
                            tool.name, module, describe(k), k.result, 'a miss' if should_miss else 'a hit'))
                    print('%s, after editing %s: %d of %d kernels recompiled' % (tool.name, module, len(missed), len(lookups)))
            finally:
                time.sleep(1.1)
                with open(path, 'wb') as f:
                    f.write(original)
            rebuild(args, tools)
            for tool in tools:
                lookups, _ = run_tool(args, tool, cache_dir, verify=True)
                for k in lookups:
                    what = '%s, after restoring %s' % (tool.name, module)
                    failures.check(k.hit(), '%s: %s: %s' % (what, describe(k), k.result))
                    check_verified(failures, what, k)
            print('after restoring %s: all kernels read from the cache and verified' % module)


def terminate(signum, frame):
    # Raise, so that the rebuild checks restore the file they edited.
    raise KeyboardInterrupt('terminated by signal %d' % signum)


def main():
    args = parse_args()
    signal.signal(signal.SIGTERM, terminate)
    signal.signal(signal.SIGHUP, terminate)
    for module in args.scenarios.split(','):
        if module not in SCENARIOS:
            print('Unknown scenario %s; choose from %s' % (module, ', '.join(SCENARIOS)))
            sys.exit(2)
    failures = Failures()
    with tempfile.TemporaryDirectory(prefix='objcache-input-') as work_dir:
        tools = make_tools(args, work_dir)
        quick_checks(args, tools, failures)
        shared_object_checks(args, tools[0], failures)
        long_name_checks(args, tools[0], failures)
        cache_name_checks(args, failures, work_dir)
        cached_kernel_state_check(args, failures, work_dir)
        if args.build_dir:
            rebuild_checks(args, tools, failures)
    if failures.messages:
        print('%d failures' % len(failures.messages))
        sys.exit(1)
    print('All object cache tests passed')


if __name__ == '__main__':
    main()
