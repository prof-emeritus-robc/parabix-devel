#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Chooses the core tier of the tests: the cases, and whole tests, to be run between the
# steps of a piece of work.  The others are the extended tier, listed in QA/test-tiers.json,
# which only the daily run of CI has (QA/testcase.py, doc/coverage.md).
#
# The tests are taken together: what one covers, another need not.  From the elements that
# each case covers (coverage_report.py), cases are chosen one by one, each time that which
# adds the most elements for the time it takes, until the core tier covers the share asked
# for (--share) of all that the tests do.  Before that, it has
#   - the cases with a pin in the driver: races, and others that coverage can't tell apart;
#   - the tests in PINNED_TESTS;
#   - the quickest case of each driver, so that none is left out;
#   - the whole tests that take no longer than --quick seconds: little is gained without them.
# The tests in EXTENDED_TESTS are never taken.
# The elements of pipelines count only for the tests of pipelines (--pipeline-tests).  Kernels
# whose names differ only by a hash of what they are for, a regular expression say, are taken
# as one: each case would have its own.  The code that generates them counts in full.
#
# The daily run is what makes up for the rest: a fault that depends on the length of the
# input, say, and not on the branches taken, may be found by a case of the extended tier only.
#
# The directories are those of $PARABIX_COVERAGE_DIR, all with the cases of one build; one
# with the same cases as another is a further run of them, and what every run covers counts.
#
# With --update, the cases of the drivers in the directories are chosen again and those of the
# others left as they are.  They are then chosen by what they cover among themselves, as the
# data of other builds can't be compared: a few more than if all tests were taken together.
#
# usage: coverage_select.py --build <PARABIX_COVERAGE build> [--share <fraction>] [--write [--update]] <directory>...

import argparse
import collections
import concurrent.futures
import datetime
import glob
import heapq
import json
import os
import re
import sys

import coverage_report
import testcase

WHOLE_TEST = 'ctest'    # the driver name of the ids of whole tests (coverage_tests.py)

# Whole tests to be in the core tier whatever they cover, as a pin is for a case
PINNED_TESTS = {
    # Those that check errors: equal coverage is not the same check
    'input_errors_test', 'utf8_errors_test', 'xlit_input_errors_test',
    # Those that are to cover the pipeline compiler (doc/coverage.md), whose elements don't count here
    'partition_lag_test', 'provisional_lookahead_test', 'unread_family_call', 'test_repeatingstreamset',
    'test_truncatedstreamset', 'test_emptyprogram', 'test_emptystreamset', 'inout_thread_local', 'nesting_tests',
    # A fault found: captures at the end of a filtered run (issue #51)
    'xlit_filter_run_end_test',
    # Those that found faults when fixes were undone, though the rest covers what they do
    'pablo_var_reuse_test', 'test_bit_movement', 'xlit_filter_captures_test',
    # The outputs of the CSV tools for small inputs: quotes, line ends, the end of the input
    'csv2json_test', 'csv_tools_test',
    # Minimal cases of fixed bugs (QA/minimal; those of minimal_test have pins)
    'minimal_kernels', 'minimal_unicode_set'}

# Whole tests to be in the extended tier whatever they cover
EXTENDED_TESTS = {
    # 40 s, most of it to compile one kernel, the lengths of the names (UnicodeNamePipeline)
    'test_name_writers'}


HASH = re.compile(r'(?<![0-9a-f])[0-9a-f]{40}(?![0-9a-f])')


def driver_of(case):
    return case.split(':')[0]


def main():
    parser = argparse.ArgumentParser(description='Choose the core tier of the tests.')
    parser.add_argument('--build', required=True, help='the PARABIX_COVERAGE build the cases were run with')
    parser.add_argument('--share', type=float, default=0.9, help='the share of the elements to cover (%(default)s)')
    parser.add_argument('--pipeline-tests', default='nested_pipeline_outputs', metavar='REGEX',
                        help='the drivers for which the elements of pipelines count (%(default)s)')
    parser.add_argument('--write', action='store_true', help='write ' + testcase.TIERS)
    parser.add_argument('--update', action='store_true',
                        help='with --write: only the drivers in the directories, leaving the rest of the file as it is')
    parser.add_argument('--quick', type=float, default=7, metavar='SECONDS',
                        help='keep the whole tests that take no longer, in the coverage build (%(default)s)')
    parser.add_argument('--trim', action='store_true',
                        help='with --write: the directories have only the core tier, and the rest stays extended')
    parser.add_argument('directories', nargs='+')
    args = parser.parse_args()

    reducer = coverage_report.Reducer(args.build, False)
    names = {}          # element: its number (there are millions of mentions of them)
    records = {}
    covered = {}
    problems = []
    for directory in args.directories:
        stems = [p[:-len('.json')] for p in sorted(glob.glob(os.path.join(glob.escape(directory), '*.json')))]
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
            for record, elements in pool.map(reducer.reduce, stems):
                case = record['id']
                if elements is None:
                    problems.append(case)
                    continue
                if not re.fullmatch(args.pipeline_tests, driver_of(case)):
                    elements = {HASH.sub('#', e) for e in elements if not coverage_report.PIPELINE_ELEMENT.match(e)}
                numbers = frozenset(names.setdefault(e, len(names)) for e in elements)
                covered[case] = covered[case] & numbers if case in covered else numbers
                records.setdefault(case, record)
    cases = sorted(covered)
    seconds = {c: max(records[c]['seconds'], 0.01) for c in cases}
    every = frozenset().union(*covered.values())
    total = sum(seconds.values())

    pinned = {c for c in cases if 'pin' in records[c]} | {c for c in cases if c in {WHOLE_TEST + ':' + t for t in PINNED_TESTS}}
    quickest = {}
    for c in sorted(cases, key=lambda c: (seconds[c], c)):
        if driver_of(c) != WHOLE_TEST:
            quickest.setdefault(driver_of(c), c)
    quick = {c for c in cases if driver_of(c) == WHOLE_TEST and seconds[c] <= args.quick
             and c not in {WHOLE_TEST + ':' + t for t in EXTENDED_TESTS}}
    core = pinned | quick | set(quickest.values()) | set(problems)
    have = set().union(*(covered[c] for c in core if c in covered))
    time = sum(seconds[c] for c in core if c in covered)
    print('%d cases, %.0f s, %d elements' % (len(cases), total, len(every)))
    print('%6s %7s %7s' % ('share', 'cases', 'time'))
    marks = [m for m in (0.5, 0.6, 0.7, 0.8, 0.85, 0.9, 0.95, 0.97, 0.98, 0.99, 1.0) if m * len(every) > len(have)]
    # What a case adds only becomes less, so that the first whose value is up to date is the best.
    heap = [(-len(covered[c] - have) / seconds[c], c) for c in cases
            if c not in core and c not in {WHOLE_TEST + ':' + t for t in EXTENDED_TESTS}]
    heapq.heapify(heap)
    chosen = set(core)
    reached = len(have) >= args.share * len(every)
    while heap and marks:
        value, c = heapq.heappop(heap)
        now = -len(covered[c] - have) / seconds[c]
        if now == 0:
            continue
        if now > value:
            heapq.heappush(heap, (now, c))
            continue
        core.add(c)
        have |= covered[c]
        time += seconds[c]
        while marks and len(have) >= marks[0] * len(every):
            print('%5.0f%% %7d %5.0f s (%.0f%%)' % (100 * marks.pop(0), len(core), time, 100 * time / total))
        if not reached:
            chosen.add(c)
            reached = len(have) >= args.share * len(every)

    extended = collections.defaultdict(list)
    for c in cases:
        if c not in chosen:
            extended[driver_of(c)].append(c)
    print('core tier with %.0f%%: %d cases, %.0f s' % (100 * args.share, len(chosen), sum(seconds[c] for c in chosen if c in seconds)))
    by = collections.defaultdict(lambda: [0, 0, 0.0, 0.0])
    for c in cases:
        row = by[driver_of(c)]
        row[1] += 1
        row[3] += seconds[c]
        if c in chosen:
            row[0] += 1
            row[2] += seconds[c]
    for driver, (n, of, s, of_s) in sorted(by.items(), key=lambda x: -x[1][3]):
        print('  %-44s %4d of %4d  %6.0f of %6.0f s' % (driver, n, of, s, of_s))
    if problems:
        print('without coverage data (they end in an error), and so in the core tier: %d cases' % len(problems))
    if args.write:
        tiers = {'analysed': datetime.date.today().isoformat(), 'share': args.share,
                 'tests': sorted(c.split(':')[1] for c in extended.pop(WHOLE_TEST, [])), 'cases': extended}
        if args.update:
            with open(testcase.TIERS, encoding='utf-8') as f:
                before = json.load(f)
            drivers = {driver_of(c) for c in records} | {driver_of(c) for c in problems}
            tiers['analysed'] = before['analysed']
            tiers['share'] = before['share']
            if WHOLE_TEST not in drivers:
                tiers['tests'] = before['tests']
            tiers['cases'] = {**{d: c for d, c in before['cases'].items() if d not in drivers}, **extended}
        if args.trim:
            with open(testcase.TIERS, encoding='utf-8') as f:
                before = json.load(f)
            tiers['tests'] = sorted({*before['tests'], *tiers['tests']})
            tiers['cases'] = {d: sorted({*before['cases'].get(d, []), *extended.get(d, [])})
                              for d in {*before['cases'], *extended}}
        tiers['extended_cases'] = sum(len(c) for c in tiers['cases'].values())    # for the summary of ctest
        with open(testcase.TIERS, 'w', encoding='utf-8') as f:
            json.dump(tiers, f, indent=1, sort_keys=True)
            f.write('\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
