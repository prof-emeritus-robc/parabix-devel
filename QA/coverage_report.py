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
#
# Pipelines are set apart, as the layer
#   pipeline  the same of the pipeline compiler and driver (the directories kernel/pipeline),
#             and of the pipelines compiled
# since every test runs them.  Covering them is for the tests of pipelines (doc/coverage.md):
# that no other case covers one of its elements is no reason to keep a case of another test.
# With --pipeline, for the tests of pipelines, these elements are counted with the others.
#
# With several runs, a case's elements are those covered in every run; those covered in only
# some of its runs are unstable.
#
# The raw profiles of a case (tens of MB) are reduced to a compressed list of its elements,
# <hash>.elements.gz, the first time they are read, and deleted unless --keep-raw is given.
#
# usage: coverage_report.py --build <PARABIX_COVERAGE build> [-j N] [--tsv <file>] [--keep-raw] [--pipeline]
#                           <directory>...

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

LAYERS = {'H': 'host', 'J': 'jit', 'K': 'kernel', 'P': 'pipeline'}
IGNORED_DIRECTORIES = ('third_party/', 'research/')
# Files of the pipeline compiler and driver, and pipelines (named by a hash).
PIPELINE_ELEMENT = re.compile(r'H (lib|include)/kernel/pipeline/|[JK] P[0-9a-f]{38}')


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


def layer(element):
    return 'P' if PIPELINE_ELEMENT.match(element) else element[0]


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
        if len(raws) < 2:
            return record, None     # not exited normally: a crash or a time-out
        # The profile of the library, with the counters of all its code, is the largest.
        raws.sort(key=os.path.getsize)
        self.host_elements(raws[-1], self.library, elements)
        # A test program has one more, for the testing library: neither is Parabix code.  The
        # command of a whole test (coverage_tests.py) is a driver, not the tool.
        if len(raws) == 2 and not record.get('whole'):
            self.host_elements(raws[0], record['argv'][0], elements)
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
    parser.add_argument('--pipeline', action='store_true',
                        help='count the elements of pipelines that no other case covers with the others')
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

    layer_of = {e: layer(e) for e in every}
    rows = []
    for case in runs:
        count = collections.Counter(layer_of[e] for e in stable[case])
        only = collections.Counter(layer_of[e] for e in stable[case] if cases_of[e] == 1)
        rows.append({'case': case,
                     'seconds': sorted(r['seconds'] for r in records[case])[len(records[case]) // 2],
                     'input_size': records[case][0]['input_size'],
                     'exit_status': records[case][0]['exit_status'],
                     **{name: count[key] for key, name in LAYERS.items()},
                     'unstable': len(reached[case]) - len(stable[case]),
                     **{'only_' + name: only[key] for key, name in LAYERS.items()}})
    counted = ['only_' + name for name in LAYERS.values() if args.pipeline or name != 'pipeline']

    def alone(row):
        return sum(row[column] for column in counted)

    rows.sort(key=lambda r: (-alone(r), r['case']))
    if args.tsv and rows:
        with open(args.tsv, 'w', encoding='utf-8') as f:
            f.write('\t'.join(rows[0]) + '\n')
            for r in rows:
                f.write('\t'.join(str(v) for v in r.values()) + '\n')

    print('%d cases, %d runs, %.1f s a run' % (len(rows), len(args.directories), sum(r['seconds'] for r in rows)))
    print('%-8s %10s %10s' % ('layer', 'covered', 'unstable'))
    covered = collections.Counter(layer_of[e] for e in cases_of)
    total = collections.Counter(layer_of.values())
    for key, name in LAYERS.items():
        print('%-8s %10d %10d' % (name, covered[key], total[key] - covered[key]))
    print('%d cases cover an element that no other case covers%s (%d on the host layer)' % (
        sum(1 for r in rows if alone(r)), '' if args.pipeline else ', apart from those of pipelines',
        sum(1 for r in rows if r['only_host'])))
    print('%d cases reach some element in only some of their runs' % sum(1 for r in rows if r['unstable']))
    for problem in problems:
        print('PROBLEM: ' + problem)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
