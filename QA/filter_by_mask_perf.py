#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Times the modes of FilterByMask (doc/working/filter-by-mask.md) over masks of
#  different kinds, with tests/filter_spread_merge, and writes Markdown tables:
#  the same tables on every platform, for the choice of the default modes.  "current" is
#  without the optional modes, and "default" as FilterByMask chooses.
#
#      python3 QA/filter_by_mask_perf.py build/tests/bin/filter_spread_merge > results.md
#
#  The figures are the medians, of runs interleaved over the modes, of the count of the
#  cycle counter in the filter kernels per 512 positions of the mask.  The counter of
#  ARM is a timer much slower than the CPU clock (24 MHz on an Apple M3), so there the
#  figures are ticks of it, with two decimals.  "current" is timed twice: the
#  difference is noise.  Run it on a machine with nothing else running.
#  "reference" is one fixed case, timed again with every row: where it differs from row to
#  row the machine ran at another speed (other work, efficiency cores, a lower clock), and
#  such rows cannot be compared with others.
#  Every output is compared with that of the current mode.
#  Under each table are the differences from "current" in the same unit, not in percent: a
#  few percent of a slow mask can be more time than a large part of a fast one.

import argparse
import hashlib
import os
import platform
import random
import re
import statistics
import subprocess
import sys
import tempfile
import time

parser = argparse.ArgumentParser()
parser.add_argument('program', help='the program filter_spread_merge')
parser.add_argument('--size', type=int, default=8000000, help='bytes of data (default: 8000000)')
parser.add_argument('--repeat', type=int, default=9, help='runs of each case (default: 9)')
parser.add_argument('--streams', default='1,8,21', help='numbers of streams (default: 1,8,21)')
parser.add_argument('--widths', default='', help='instead, one stream of elements of these widths, e.g. 8,16,32,64')
parser.add_argument('--masks', default='', help='only these masks (names separated by semicolons), or "tools" for those modelled on the masks of the tools')
parser.add_argument('--modes', default='', help='only these modes (comma-separated names)')
parser.add_argument('--platforms', default='', help='only these feature sets (comma-separated names)')
parser.add_argument('--threads', default='', help='instead, wall times of the states of the filter for these numbers of threads, e.g. 1,2,4 (at most the number of performance cores)')
args = parser.parse_args()
N = args.size
ARM = platform.machine() in ('arm64', 'aarch64')
UNIT = 'timer ticks' if ARM else 'cycles'
FIGURE = '%.2f' if ARM else '%.0f'

# The limit of runs in 512 positions for run copy.
RUNS = 8 if ARM else 4


def bits(shift='none', copy=0, recheck=0, parts=0, window=2048):
    return ['--filter-shift-copy=' + shift, '--filter-run-copy=%d' % copy, '--filter-run-recheck=%d' % recheck,
            '--filter-shift-parts=%d' % parts, '--filter-window=%d' % window, '--filter-join=vector']


MODES = {
    # Without any of the optional modes.
    'current': bits(),
    'current (again)': bits(),
    # As FilterByMask chooses by the number of streams.
    'default': [],
    # The default, with one or the other way of joining the bits of the fields.
    # The settings for fewer than 8 streams, and for 8 and more, with any number of streams.
    'few': bits('window')[:-1] + ['--filter-join=words'],
    'many': bits('window', RUNS, 3, 512, 4096)[:-1] + ['--filter-join=words'],
    'default vector': ['--filter-join=vector'],
    'default words': ['--filter-join=words'],
    'shift window': bits('window'),
    # (at most so many runs in 512 positions)
    'copy 2': bits(copy=2),
    'copy 4': bits(copy=4),
    'copy 8': bits(copy=8),
    'window+copy': bits('window', RUNS),
    # The number of windows whose runs are not counted, after one with too many.
    'recheck 3': bits('window', RUNS, 3),
    'recheck 7': bits('window', RUNS, 7),
    # The size of the window for which a mode is chosen (otherwise 2048 positions).
    'window 512': bits('window', RUNS, 3, 0, 512),
    'window 1024': bits('window', RUNS, 3, 0, 1024),
    'window 4096': bits('window', RUNS, 3, 0, 4096),
    # In windows with few runs, shift-copy for stretches of all 1s of at least 512 positions.
    'parts': bits('window', RUNS, 3, 512),
    # (the default with 8 streams and more)
    'full': bits('window', RUNS, 3, 512, 4096),
    'state parallel': bits() + ['--filter-state=parallel'],
}
def elements(copy=0, small=0, table=0):
    return ['--filter-elem-copy=%d' % copy, '--filter-elem-small-packs=%d' % small, '--filter-elem-table=%d' % table]


BYTE_MODES = {
    # Without any of the optional modes.
    'current': elements(),
    'current (again)': elements(),
    # As FilterByMask chooses.
    'default': [],
    'by packs': elements() + ['--ElemFilter=0'],
    'copy blocks': elements(copy=1),
    # (for i8 and i16)
    'table': elements(copy=1, table=1),
    # (for i64 on AVX2, and i32 and i64 on NEON)
    'small packs': elements(small=1),
    'small packs+copy': elements(small=1, copy=1),
    'by runs': elements() + ['--filter-bytes-by-runs'],
}


def expo(rng, mean):
    return max(1, int(rng.expovariate(1 / mean) + 0.5))


def make_masks():
    rng = random.Random(7)

    def runs(ones, zeros):
        out = bytearray()
        while len(out) < N:
            out += b'\1' * expo(rng, ones) + b'\0' * expo(rng, zeros)
        return bytes(out[:N])

    def lines():
        out = bytearray()
        while len(out) < N:
            out += (b'\1' if rng.random() < 0.1 else b'\0') * rng.randint(20, 120)
        return bytes(out[:N])

    yield 'random, half 1s', lambda: bytes(rng.getrandbits(1) for _ in range(N))
    yield '1 in 3 kept', lambda: (b'\0\0\1' * (N // 3 + 1))[:N]
    for mean in (8, 32, 128, 512, 4096):
        yield 'runs, mean %d' % mean, lambda mean=mean: runs(mean, mean)
    for k in (100, 1000, 10000):
        yield '1 in %d deleted' % k, lambda k=k: runs(k, 1)
    for k in (100, 1000):
        yield '1 in %d kept' % k, lambda k=k: runs(1, k)
    yield 'lines, 1 in 10 kept', lines

    # The masks that the tools have.
    def characters(lengths):
        # UTF-8 to an index of characters: one position of each character is kept.
        def make():
            out = bytearray()
            while len(out) < N:
                for _ in range(max(1, int(rng.gauss(6, 2.5)))):
                    out += b'\0' * (rng.choice(lengths) - 1) + b'\1'
                out += b'\1'  # (a space)
            return bytes(out[:N])
        return make

    def sparse_lines():
        out = bytearray()
        while len(out) < N:
            out += (b'\1' if rng.random() < 0.01 else b'\0') * rng.randint(20, 120)
        return bytes(out[:N])

    def errors():
        out = bytearray(b'\1' * N)
        for _ in range(3):
            out[rng.randrange(N)] = 0
        return bytes(out)

    yield 'UTF-8, French', characters([1] * 24 + [2])
    yield 'UTF-8, Greek', characters([2])
    yield 'UTF-8, Chinese', characters([3])
    yield 'errors, 3 in all', errors
    yield 'lines, 1 in 100 kept', sparse_lines
    yield 'strings, 1 in 40 deleted', lambda: runs(40, 1)
    yield 'strings, 1 in 400 deleted', lambda: runs(400, 1)


def feature_sets():
    if ARM:
        return {'NEON': []}
    flags = ''
    try:
        with open('/proc/cpuinfo') as f:
            flags = next((line for line in f if line.startswith('flags')), '')
    except OSError:
        flags = ' avx2 bmi2 '
    flags = set(flags.split())
    avx512 = [f for f in ('avx512f', 'avx512vl', 'avx512bw', 'avx512vpopcntdq', 'avx512bitalg') if f in flags]
    without = ','.join('-' + f for f in avx512)
    sets = {}
    if 'avx512bw' in flags:
        sets['AVX-512'] = []
    if 'avx2' in flags:
        off = ['--BlockSize=256'] + (['--cpu-features=' + without] if without else [])
        sets['AVX2'] = off
        sets['AVX2 without BMI2'] = ['--BlockSize=256', '--cpu-features=' + ','.join(filter(None, [without, '-bmi2']))]
    return sets


def chosen(table, names):
    names = [n.strip() for n in names.split(',') if n.strip()]
    return {k: v for k, v in table.items() if not names or k in names}


def run(op, data, mask, options):
    start = time.perf_counter()
    r = subprocess.run([args.program, op, data, mask] + options, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    seconds = time.perf_counter() - start
    if r.returncode != 0:
        sys.exit('failed: %s\n%s' % (options, r.stderr.decode(errors='replace')[:1000]))
    return hashlib.sha256(r.stdout).digest(), r.stderr.decode(errors='replace'), seconds


KERNELS = re.compile(r'^\s*\d+ (streamCompress|fieldCompress|elemFilter|elemTableFilter|ByteFilterByMask|RunFilter|RunStarts)\S*\s+(\d+)\s+(\d+)')


def cycles(report):
    total = sum(int(m.group(3)) for m in map(KERNELS.match, report.split('\n')) if m)
    if total == 0:
        sys.exit('no cycle counts of a filter kernel in:\n' + report[:2000])
    return total / (N / 512)


references = []


def table(op, modes, options, masks, data, reference):
    print('| Mask | ' + ' | '.join(modes) + ' | reference |')
    print('|---|' + '---|' * (len(modes) + 1))
    changes = {m: [] for m in modes}
    for name, mask in masks:
        times = {m: [] for m in modes}
        expected = None
        reference_times = []
        for _ in range(args.repeat):
            _, report, _ = run('filter', data, reference, ['-n=8', '-EnableCycleCounter', '--thread-num=1'])
            reference_times.append(cycles(report))
            for mode, mode_options in modes.items():
                digest, report, _ = run(op, data, mask, options + mode_options + ['-EnableCycleCounter', '--thread-num=1'])
                expected = expected or digest
                if digest != expected:
                    sys.exit('the output of mode %s differs: %s' % (mode, name))
                times[mode].append(cycles(report))
        references.append(statistics.median(reference_times))
        print('| %s | ' % name + ' | '.join(FIGURE % statistics.median(times[m]) for m in modes)
              + ' | ' + FIGURE % references[-1] + ' |', flush=True)
        if 'current' in modes:
            for m in modes:
                changes[m].append((statistics.median(times[m]) - statistics.median(times['current']), name))
    print()
    if 'current' in modes:
        signed = FIGURE.replace('%', '%+')
        print('| Difference from current | Mean of the masks | Most added | Most saved |')
        print('|---|---|---|---|')
        for m in modes:
            if m != 'current':
                worst, best = max(changes[m]), min(changes[m])
                print('| %s | %s | %s (%s) | %s (%s) |' % (m, signed % statistics.mean(c for c, _ in changes[m]),
                                                           signed % worst[0], worst[1], signed % best[0], best[1]))
        print()


with tempfile.TemporaryDirectory() as tmp:
    data = os.path.join(tmp, 'data')
    with open(data, 'wb') as f:
        # (an element of the greatest width for each position)
        f.write(random.Random(1).randbytes(N * max([int(w) for w in args.widths.split(',') if w] or [8]) // 8))
    masks = []
    wanted = [m.strip() for m in args.masks.split(';') if m.strip()]
    for i, (name, make) in enumerate(make_masks()):
        if wanted == ['tools']:
            if not name.startswith(('UTF-8', 'errors', 'lines', 'strings')):
                continue
        elif wanted and name not in wanted:
            continue
        path = os.path.join(tmp, 'mask%d' % i)
        with open(path, 'wb') as f:
            f.write(make())
        masks.append((name, path))
    reference = os.path.join(tmp, 'reference')  # (a random mask)
    with open(reference, 'wb') as f:
        f.write(random.Random(2).randbytes(N))
    streams = [int(n) for n in args.streams.split(',')]
    print('# FilterByMask modes on %s, %s CPUs\n' % (platform.processor() or platform.machine(), os.cpu_count()))
    for features, options in chosen(feature_sets(), args.platforms).items():
        if args.threads:
            threads = args.threads.split(',')
            states = ['kernel', 'parallel']
            for n in streams:
                print('## %s, %d streams: wall ms\n' % (features, n))
                print('| Mask | ' + ' | '.join('%s, %s' % (s, t) for t in threads for s in states) + ' |')
                print('|---|' + '---|' * (len(threads) * len(states)))
                for name, mask in masks:
                    times = {(s, t): [] for t in threads for s in states}
                    expected = None
                    for r in range(args.repeat + 1):  # (the first compiles)
                        for s, t in times:
                            digest, _, seconds = run('filter', data, mask, options + ['-n=%d' % n, '--filter-state=' + s, '--thread-num=' + t])
                            expected = expected or digest
                            if digest != expected:
                                sys.exit('the output of state %s with %s threads differs: %s' % (s, t, name))
                            if r > 0:
                                times[s, t].append(seconds)
                    print('| %s | ' % name + ' | '.join('%.1f' % (1000 * min(v)) for v in times.values()) + ' |', flush=True)
                print()
            continue
        for width in [w.strip() for w in args.widths.split(',') if w.strip()]:
            element_modes = {k: v for k, v in chosen(BYTE_MODES, args.modes).items() if (width == '8' or k != 'by runs')
                             and (int(width) >= 32 or 'small' not in k) and (int(width) <= 16 or k != 'table')}
            print('## %s, i%s: %s per 512 positions\n' % (features, width, UNIT))
            table('bytes', element_modes, options + ['-width=' + width], masks, data, reference)
        if args.widths:
            continue
        for n in streams:
            print('## %s, %d bit streams: %s per 512 positions\n' % (features, n, UNIT))
            table('filter', chosen(MODES, args.modes), options + ['-n=%d' % n], masks, data, reference)
        if not args.modes:
            print('## %s, bytes: %s per 512 positions\n' % (features, UNIT))
            table('bytes', BYTE_MODES, options, masks, data, reference)
    if references:
        slow = sum(r > 1.15 * min(references) for r in references)
        if slow:
            print('**The machine was not steady:** the reference took over 15%% longer than its fastest in %d of %d rows (%s to %s).'
                  % (slow, len(references), FIGURE % min(references), FIGURE % max(references)))
        else:
            print('The machine was steady: the reference took %s to %s in every row.' % (FIGURE % min(references), FIGURE % max(references)))
