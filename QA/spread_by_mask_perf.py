#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Times the modes of SpreadByMask, or MergeByMask, of bit streams (doc/working/spread-by-mask.md) over masks
#  modelled on those of the tools, with tests/filter_spread_merge, and writes Markdown tables.
#
#      python3 QA/spread_by_mask_perf.py build/tests/bin/filter_spread_merge > results.md
#
#  The figures are the medians, of runs interleaved over the modes, of the count of the cycle
#  counter in the spread kernels per 512 positions of the mask (on ARM: timer ticks).
#  "separate" is expansion and deposit in two kernels, timed twice: the difference is noise.
#  "auto" is as SpreadByMask chooses.  Every output is compared with that of "separate".
#  With --operation merge, MergeByMask of two such sets: "vector" is the expansion and deposit
#  of both in vectors, "words" by words, "auto" as chosen.
#  Run it on a machine with nothing else running.  See also filter_by_mask_perf.py.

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

parser = argparse.ArgumentParser()
parser.add_argument('program', help='the program filter_spread_merge')
parser.add_argument('--operation', choices=('spread', 'merge', 'bytemerge', 'fill', 'inplace'), default='spread', help='(default: spread)')
parser.add_argument('--masks', default='', help='only the masks whose names have one of these texts (comma-separated)')
parser.add_argument('--size', type=int, default=8000000, help='mask positions (default: 8000000)')
parser.add_argument('--repeat', type=int, default=9, help='runs of each case (default: 9)')
parser.add_argument('--streams', default='1,2,4,8,16,21', help='numbers of streams (default: 1,2,4,8,16,21)')
parser.add_argument('--modes', default='', help='comma-separated names, or "all" (default: the kernels of before, twice, and auto)')
parser.add_argument('--platforms', default='', help='only these feature sets (comma-separated names)')
args = parser.parse_args()
N = args.size
ARM = platform.machine() in ('arm64', 'aarch64')
FIGURE = '%.2f' if ARM else '%.0f'

MODES = {
    'separate': ['--spread-mode=separate'],
    'separate (again)': ['--spread-mode=separate'],
    'auto': [],
    # The general path in every block, then with the tests for blocks of all 0s or all 1s.
    'words': ['--spread-mode=words', '--spread-block-modes=0'],
    'words+blocks': ['--spread-mode=words'],
    'vector': ['--spread-mode=vector', '--spread-block-modes=0', '--spread-max-runs=0'],
    'vector+blocks': ['--spread-mode=vector', '--spread-max-runs=0'],
    'vector+blocks+runs': ['--spread-mode=vector', '--spread-max-runs=2'],
}
if args.operation == 'merge':
    MODES = {
        'vector': ['--spread-mode=vector'],
        'vector (again)': ['--spread-mode=vector'],
        'auto': [],
        'words': ['--spread-mode=words', '--spread-block-modes=0'],
        'words+blocks': ['--spread-mode=words'],
    }

if args.operation == 'bytemerge':
    MODES = {
        'elements': ['--byte-merge-mode=elements'],
        'elements (again)': ['--byte-merge-mode=elements'],
        'auto': [],
        'expand': ['--byte-merge-mode=expand'],
        'lookup': ['--byte-merge-mode=lookup'],
        'runs': ['--byte-merge-mode=runs'],
    }

rng = random.Random(7)


def expo(mean):
    return max(1, int(rng.expovariate(1 / mean) + 0.5))


def repeated(item):
    """A mask of the items, of which the first million positions are repeated."""
    out = bytearray()
    while len(out) < min(N, 1000000):
        out += item()
    return (bytes(out) * (N // len(out) + 1))[:N]


def utf8(lengths):
    # Results by character, spread to one position of each UTF-8 sequence; words and spaces.
    return lambda: b''.join(b'\0' * (rng.choice(lengths) - 1) + b'\1' for _ in range(max(1, int(rng.gauss(6, 2.5))))) + b'\1'


def syllables(inserted):
    # Characters decomposed: 0s for the marks or jamo.
    return lambda: b''.join(b'\1' + b'\0' * rng.choice(inserted) for _ in range(rng.randint(2, 4))) + b'\1'


def longer(gap):
    # Strings replaced by longer ones.
    return lambda: b'\1' * expo(gap) + b'\0' * rng.randint(1, 6)


def words(gap):
    # Reintegration of transformed words; the unmodified text has the inverse mask.
    return lambda: b'\0' * expo(gap) + b'\1' * rng.randint(2, 10)


def colours(gap):
    # Escapes of 11 and 3 bytes before and after each match, of about 5 characters.
    return lambda: b'\1' * expo(gap) + b'\0' * 11 + b'\1' * rng.randint(3, 7) + b'\0' * 3


def template(lengths):
    # Fields of a record, each after its name (and quotes and so on).
    names = [rng.randint(4, 14) for _ in lengths]
    return lambda: b''.join(b'\0' * n + b'\1' * max(1, int(rng.gauss(l, l / 4))) for n, l in zip(names, lengths)) + b'\0' * 2 + b'\1'


def lines(p):
    return lambda: (b'\1' if rng.random() < p else b'\0') * rng.randint(20, 120)


MASKS = {
    'UTF-8 index, ASCII': lambda: b'\1' * 64,
    'UTF-8 index, French': utf8([1] * 24 + [2]),
    'UTF-8 index, Greek': utf8([2]),
    'UTF-8 index, Chinese': utf8([3]),
    'NFD, French': lambda: b'\1' * expo(24) + b'\0',
    'NFD, Vietnamese': syllables([0, 0, 0, 1, 1, 2]),
    'NFD, Korean': syllables([1, 2]),
    'longer strings, 1 in 40': longer(40),
    'longer strings, 1 in 400': longer(400),
    'longer strings, 1 in 4000': longer(4000),
    'colours, 1 match in 60': colours(55),
    'colours, every word': colours(1),
    'template, short fields': template([6, 5, 6, 2, 8, 10, 6, 4]),
    'template, a long field': template([6, 6, 150]),
    'reintegration, words 1 in 50': words(50),
    'reintegration, words 1 in 500': words(500),
    'reintegration, lines 1 in 10': lines(0.1),
    'reintegration, lines 1 in 100': lines(0.01),
}


def feature_sets():
    if ARM:
        return {'NEON': []}
    try:
        with open('/proc/cpuinfo') as f:
            flags = set(next((line for line in f if line.startswith('flags')), '').split())
    except OSError:
        flags = {'avx2', 'bmi2'}
    avx512 = ['-' + f for f in ('avx512f', 'avx512vl', 'avx512bw', 'avx512vpopcntdq', 'avx512bitalg') if f in flags]
    sets = {}
    if 'avx512bw' in flags:
        sets['AVX-512'] = []
    if 'avx2' in flags:
        sets['AVX2'] = ['--BlockSize=256'] + (['--cpu-features=' + ','.join(avx512)] if avx512 else [])
        sets['AVX2 without BMI2'] = ['--BlockSize=256', '--cpu-features=' + ','.join(avx512 + ['-bmi2'])]
    return sets


KERNELS = re.compile(r'^\s*\d+ (bitSpread|streamExpand|FieldDeposit|streamMerge|elemMerge|byteMerge|RunMerge|RunStarts|FillUnmarked)\S*\s+(\d+)\s+(\d+)')


def run(data, mask, options):
    r = subprocess.run([args.program, args.operation, data, mask] + options + ['-EnableCycleCounter', '--thread-num=1'],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    report = r.stderr.decode(errors='replace')
    if r.returncode != 0:
        sys.exit('failed: %s\n%s' % (options, report[:1000]))
    total = sum(int(m.group(3)) for m in map(KERNELS.match, report.split('\n')) if m)
    if total == 0:
        sys.exit('no cycle counts of a spread kernel in:\n' + report[:2000])
    return hashlib.sha256(r.stdout).digest(), total / (N / 512)


names = list(MODES) if args.modes == 'all' else [m.strip() for m in args.modes.split(',')] if args.modes else list(MODES)[:3]
wanted = [p.strip() for p in args.platforms.split(',') if p.strip()]
with tempfile.TemporaryDirectory() as tmp:
    data = os.path.join(tmp, 'data')
    with open(data, 'wb') as f:
        f.write(random.Random(1).randbytes(N))
    masks = {name: repeated(item) for name, item in MASKS.items()
             if not args.masks or any(text.strip() in name for text in args.masks.split(','))}
    for name in [name for name in masks if name.startswith('reintegration')]:
        masks[name + ' (unmodified)'] = masks[name].translate(bytes([1, 0]) + bytes(254))
    paths = {}
    for i, name in enumerate(masks):
        paths[name] = os.path.join(tmp, 'mask%d' % i)
        with open(paths[name], 'wb') as f:
            f.write(masks[name][:-1] + b'\1')
    print('# ' + args.operation.capitalize() + 'ByMask modes on %s, %s CPUs' % (platform.processor() or platform.machine(), os.cpu_count()))
    for features, options in feature_sets().items():
        if wanted and features not in wanted:
            continue
        # (words need PDEP)
        modes = [m for m in names if not (m.startswith('words') and (ARM or 'BMI2' in features))]
        for n in [int(n) for n in args.streams.split(',')]:
            print('\n## %s, %d streams: %s per 512 positions\n' % (features, n, 'timer ticks' if ARM else 'cycles'))
            print('| Mask | ' + ' | '.join(modes) + ' |\n|---|' + '---:|' * len(modes))
            for name, path in paths.items():
                times = {m: [] for m in modes}
                expected = None
                for _ in range(args.repeat):
                    for m in modes:
                        digest, cycles = run(data, path, ['-n=%d' % n] + options + MODES[m])
                        expected = expected or digest
                        if digest != expected:
                            sys.exit('the output of mode %s differs: %s' % (m, name))
                        times[m].append(cycles)
                print('| %s | ' % name + ' | '.join(FIGURE % statistics.median(times[m]) for m in modes) + ' |', flush=True)
