#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Reports what each test case covers, from the directories that test drivers using
# QA/testcase.py leave with $PARABIX_COVERAGE_DIR (see doc/coverage.md).  Each directory is
# one run of the same cases.  It only reports: it does not choose which cases to run.
#
# A case covers elements on three layers:
#   host    outcomes of the branches of the C++ sources: (file, line, column, true or false)
#   jit     edges out of the branches of the generated code: (kernel, function, branch, successor)
#   kernel  the kernels compiled
# With several runs, a case's elements are those covered in every run; those covered in only
# some of its runs are unstable.
#
# The raw profiles of a case (tens of MB) are reduced to a compressed list of its elements,
# <hash>.elements.gz, the first time they are read, and deleted unless --keep-raw is given.
#
# usage: coverage_report.py --build <PARABIX_COVERAGE build> [-j N] [--tsv <file>] [--keep-raw] <directory>...

import argparse
import collections
import concurrent.futures
import glob
import gzip
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

LAYERS = {'H': 'host', 'J': 'jit', 'K': 'kernel'}
IGNORED_DIRECTORIES = ('third_party/', 'research/')


def cached(build, name):
    """A variable of the build's CMakeCache.txt."""
    with open(os.path.join(build, 'CMakeCache.txt'), encoding='utf-8') as f:
        return re.search('^%s:\\w+=(.*)$' % name, f.read(), re.M).group(1)


def llvm_tool(build, name):
    """The LLVM tool that comes with the compiler of the build, whose profile format it reads."""
    compiler = cached(build, 'CMAKE_CXX_COMPILER')
    for path in (os.path.join(os.path.dirname(os.path.realpath(compiler)), name),
                 compiler.replace('clang++', name)):
        if path != compiler and os.path.exists(path):
            return path
    if shutil.which('xcrun'):   # Apple's compiler, run by way of /usr/bin/c++
        r = subprocess.run(['xcrun', '-f', name], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        if r.returncode == 0:
            return r.stdout.decode('utf-8').strip()
    sys.exit('coverage_report.py: no %s for %s' % (name, compiler))


class Reducer:
    def __init__(self, build, keep_raw):
        self.build = os.path.abspath(build)
        self.keep_raw = keep_raw
        self.profdata = llvm_tool(build, 'llvm-profdata')
        self.cov = llvm_tool(build, 'llvm-cov')
        self.source = cached(build, 'CMAKE_HOME_DIRECTORY')
        libraries = [p for ext in ('.so', '.dylib') for p in glob.glob(os.path.join(self.build, 'lib*', 'libparabix' + ext))]
        if len(libraries) != 1:
            sys.exit('coverage_report.py: no libparabix in %s: not a PARABIX_COVERAGE build?' % build)
        self.library = libraries[0]

    def output(self, *cmd):
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if r.returncode != 0:
            raise RuntimeError('%s failed: %s' % (os.path.basename(cmd[0]), r.stderr.decode('utf-8', 'replace').strip()))
        return r.stdout.decode('utf-8', 'replace'), r.stderr.decode('utf-8', 'replace')

    def host_elements(self, raw, image, elements):
        # Each image is read with its own profile alone: an inline function compiled into both
        # can have different counters in each, which llvm-cov would report as mismatched.
        with tempfile.TemporaryDirectory() as tmp:
            merged = os.path.join(tmp, 'profdata')
            self.output(self.profdata, 'merge', '-sparse', raw, '-o', merged)
            text, warnings = self.output(self.cov, 'export', '-format=text', '-skip-functions', '-skip-expansions',
                                         '-instr-profile=' + merged, image)
        if 'mismatched' in warnings:
            print('coverage_report.py: %s: %s' % (image, warnings.strip()), file=sys.stderr)
        for data in json.loads(text)['data']:
            for source in data['files']:
                name = source['filename']
                for directory in (self.build, self.source):     # (either may be in the other)
                    if name.startswith(directory + '/'):
                        name = name[len(directory) + 1:]
                        break
                else:
                    continue    # a header of the system, LLVM or Boost
                if name.startswith(IGNORED_DIRECTORIES):
                    continue
                for b in source.get('branches', []):
                    for count, outcome in ((b[4], 'T'), (b[5], 'F')):
                        if count:
                            elements.add('H %s:%d:%d:%s' % (name, b[0], b[1], outcome))

    def reduce(self, stem):
        """The (record, elements) of the case with files <stem>.*; elements is None without data."""
        with open(stem + '.json', encoding='utf-8') as f:
            record = json.load(f)
        reduced = stem + '.elements.gz'
        if os.path.exists(reduced):
            with gzip.open(reduced, 'rt', encoding='utf-8') as f:
                return record, set(f.read().splitlines())
        raws = glob.glob(glob.escape(stem) + '-*.profraw')
        jit = stem + '.jit'
        elements = set()
        if len(raws) != 2:
            return record, None     # not exited normally: a crash or a time-out
        # The profile of the library, with the counters of all its code, is the larger.
        raws.sort(key=os.path.getsize)
        for raw, image in zip(raws, (record['argv'][0], self.library)):
            self.host_elements(raw, image, elements)
        # (no file: the tool compiled no kernel, e.g. for an error in its options)
        if os.path.exists(jit):
            raws.append(jit)
            with open(jit, encoding='utf-8') as f:
                lines = f.read().splitlines()
            module = function = ''
            for line in lines:
                if line.startswith('M '):
                    module = line[2:]
                    elements.add('K ' + module)
                elif line.startswith('F '):
                    function = line.split(' ', 2)[2]
                elif not line.startswith('#'):
                    elements.add('J %s %s %s' % (module, function, line))
        with gzip.open(reduced + '.tmp', 'wt', encoding='utf-8') as f:
            f.write('\n'.join(sorted(elements)))
        os.replace(reduced + '.tmp', reduced)
        if not self.keep_raw:
            for path in raws:
                os.remove(path)
        return record, elements


def main():
    parser = argparse.ArgumentParser(description='Report what each test case covers.')
    parser.add_argument('--build', required=True, help='the PARABIX_COVERAGE build the cases were run with')
    parser.add_argument('-j', type=int, default=os.cpu_count(), help='cases to reduce at a time')
    parser.add_argument('--tsv', help='write the table of cases to this file')
    parser.add_argument('--keep-raw', action='store_true', help='keep the raw profiles')
    parser.add_argument('directories', nargs='+', help='$PARABIX_COVERAGE_DIR of each run')
    args = parser.parse_args()

    reducer = Reducer(args.build, args.keep_raw)
    records = collections.defaultdict(list)     # id: its record in each run
    runs = collections.defaultdict(list)        # id: its elements in each run
    problems = []
    for directory in args.directories:
        stems = [p[:-len('.json')] for p in sorted(glob.glob(os.path.join(glob.escape(directory), '*.json')))]
        if not stems:
            sys.exit('coverage_report.py: no cases in ' + directory)
        with concurrent.futures.ThreadPoolExecutor(args.j) as pool:
            for record, elements in pool.map(reducer.reduce, stems):
                records[record['id']].append(record)
                if elements is None:
                    problems.append('%s: no coverage data in %s (exit status %s)' % (record['id'], directory, record['exit_status']))
                else:
                    runs[record['id']].append(elements)
    for case in sorted(records):
        if len(records[case]) != len(args.directories):
            problems.append('%s: in %d of %d runs' % (case, len(records[case]), len(args.directories)))

    stable = {case: set.intersection(*sets) for case, sets in runs.items()}
    reached = {case: set.union(*sets) for case, sets in runs.items()}
    cases_of = collections.Counter(e for s in stable.values() for e in s)
    every = set().union(*reached.values()) if reached else set()

    rows = []
    for case in runs:
        count = collections.Counter(e[0] for e in stable[case])
        only = collections.Counter(e[0] for e in stable[case] if cases_of[e] == 1)
        seconds = sorted(r['seconds'] for r in records[case])[len(records[case]) // 2]
        rows.append((case, seconds, records[case][0]['input_size'], records[case][0]['exit_status'],
                     count['H'], count['J'], count['K'], len(reached[case]) - len(stable[case]),
                     only['H'], only['J'], only['K']))
    rows.sort(key=lambda r: (-(r[8] + r[9] + r[10]), r[0]))
    if args.tsv:
        with open(args.tsv, 'w', encoding='utf-8') as f:
            f.write('\t'.join(['case', 'seconds', 'input_size', 'exit_status', 'host', 'jit', 'kernel', 'unstable',
                               'only_host', 'only_jit', 'only_kernel']) + '\n')
            for r in rows:
                f.write('\t'.join(str(v) for v in r) + '\n')

    print('%d cases, %d runs, %.1f s a run' % (len(rows), len(args.directories), sum(r[1] for r in rows)))
    print('%-8s %10s %10s' % ('layer', 'covered', 'unstable'))
    for key, layer in LAYERS.items():
        covered = sum(1 for e in cases_of if e[0] == key)
        print('%-8s %10d %10d' % (layer, covered, sum(1 for e in every if e[0] == key) - covered))
    alone = [r for r in rows if r[8] + r[9] + r[10]]
    host_alone = sum(1 for r in rows if r[8])
    print('%d cases cover an element that no other case covers (%d on the host layer)' % (len(alone), host_alone))
    print('%d cases reach some element in only some of their runs' % sum(1 for r in rows if r[7]))
    for problem in problems:
        print('PROBLEM: ' + problem)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
