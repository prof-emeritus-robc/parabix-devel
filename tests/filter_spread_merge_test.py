#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Compares filter_spread_merge with a reference in Python, over the settings of FilterByMask,
#  SpreadByMask and InsertionSpreadMask, the CPU features that select different implementations of simd_pext and
#  simd_pdep, masks of different kinds, and more.  Each run has a value of every factor
#  (FACTORS), and the runs are a 2-way cover: every pair of values of two factors is in one.
#
#  usage: filter_spread_merge_test.py <filter_spread_merge program>

import collections
import itertools
import operator
import os
import platform
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "QA"))
import testcase

program = sys.argv[1]
rng = random.Random(1)
SIZE = 40000
WORKERS = min(4, os.cpu_count() or 1)    # (PROCESSORS of the test in CMakeLists.txt)


def masks():
    """Low bits of the mask bytes: densities, runs of all 0s and all 1s."""
    for density in (0.02, 0.5, 0.9, 0.999):
        yield 'density %s' % density, [rng.random() < density for _ in range(SIZE)]
    runs = []
    while len(runs) < SIZE:
        runs += [rng.random() < rng.choice((0, 0.5, 1))] * rng.choice((1, 7, 64, 65, 512, 700))
    yield 'runs', runs[:SIZE - 1] + [True]
    # (whole strides of 0s, after pending data that ends within a field, at a field or at a block)
    sparse = [True]
    while len(sparse) < SIZE:
        sparse += [True] * rng.choice((1, 63, 64, 127, 128, 512, 1000)) + [False] * rng.choice((512, 1500, 2048, 5000))
    yield 'sparse', sparse[:SIZE - 1] + [True]
    # (1 to 3 runs of 1s in each 64-bit field, some at its ends; blocks of all 0s or all 1s between)
    few = []
    while len(few) < SIZE:
        limit = rng.choice((1, 2, 2, 3))
        for _ in range(rng.choice((4, 8, 16))):
            cuts = sorted(rng.sample(range(0, 65), 2 * rng.randint(1, limit)))
            few += [sum(c <= i for c in cuts) % 2 == 1 for i in range(64)]
        few += [rng.random() < 0.5] * rng.choice((0, 512, 1024))
        # (whole fields of 1s whose items begin one after, or one before, the start of a field)
        ones = rng.choice((1, 63))
        few += [False] * (64 - ones) + [True] * (ones + 64 * rng.randint(1, 6))
        few += [False] * (-len(few) % 512)
    yield 'few runs', few[:SIZE - 1] + [True]
    yield 'all', [True] * SIZE
    yield 'none', [False] * SIZE


def host_features():
    try:
        with open('/proc/cpuinfo') as f:
            for line in f:
                if line.startswith('flags'):
                    return line.split()
    except OSError:
        pass
    return []


feature_sets = [[]]
if 'avx512bw' in host_features() and platform.machine() == 'x86_64':
    # (of the newest CPUs, then Cannon Lake, then Skylake; each with and without BMI2)
    cannonlake = ['-gfni', '-avx512vbmi2', '-avx512vpopcntdq', '-avx512bitalg']
    skylake = cannonlake + ['-avx512vbmi']
    # and 256-bit blocks
    feature_sets += [['--BlockSize=256'], ['-bmi2'], cannonlake, cannonlake + ['-bmi2'], skylake, skylake + ['-bmi2']]
elif platform.machine() in ('arm64', 'aarch64'):
    # with PMULL, where the CPU has it, and without
    feature_sets += [['-aes']]

FEATURES_256_NO_BMI2 = ['--BlockSize=256', '--cpu-features=-avx512f,-bmi2']

# Settings of FilterByMask for bit streams: its own choices, and others
filter_modes = [
    '',
    'join=vector',
    'join=words',
    'shift-copy=0,run-copy=0',
    'shift-copy=0,run-copy=0,join=vector',
    'shift-copy=0,run-copy=0,join=words',
    'run-copy=6,recheck=3,shift-parts=0,window=512',
    'run-copy=6,recheck=1,shift-parts=0,window=4096',
    'run-copy=8,recheck=3,shift-parts=512',
    'shift-copy=0,run-copy=1000,shift-parts=0',
    'run-copy=1000,shift-parts=1,window=4096',
    'run-copy=1000,shift-parts=1024,parallel=1',
    'parallel=1',
    'parallel=1,run-copy=6',
]

# and for bytes and wider elements
element_modes = ['', 'elements=packs', 'elements=compress', 'elements=table']

# The modes of SpreadByMask of bit streams
spread_modes = [
    [],
    ['--spread-mode=separate'],
    ['--spread-mode=vector', '--spread-max-runs=0'],
    ['--spread-mode=vector', '--spread-max-runs=0', '--spread-block-modes=0'],
    ['--spread-mode=vector', '--spread-max-runs=2'],
    ['--spread-mode=words'],
    ['--spread-mode=words', '--spread-block-modes=0'],
]

# What is done with the filtered streams, besides SpreadByMask with 64-bit fields
then_modes = [
    ['-then=merge'],
    ['-then=items'],
    ['-then=items', '--separated-merge-by-mask'],
    ['-then=items', '-DisableInOutAttributes'],
    ['-then=spread', '-fw=16'],
    ['-then=spread', '-fw=32'],
    ['-then=shiftback'],
]

# MergeByMask of bytes (expansion without the instruction for it, and so for AVX2 too)
byte_merge_modes = [
    [],
    ['--byte-merge-mode=expand'],
    ['--byte-merge-mode=lookup'],
    ['--byte-merge-mode=runs'],
    ['--byte-merge-mode=elements'],
]

# InsertionSpreadMask: its choice for each 64-bit word of numbers, and its way for many or for
# few insertions with all of them
insertion_modes = [
    [],
    ['--insertion-mask-dense-min=1', '--insertion-mask-wide-min=1'],
    ['--insertion-mask-dense-min=65', '--insertion-mask-wide-min=65'],
]

MASKS = ('few runs', 'runs', 'density 0.5', 'sparse', 'density 0.9', 'density 0.02', 'density 0.999')
WHOLE_MASKS = ('all', 'none')    # (with the settings of a few runs again: their kernels are in the object cache)

FACTORS = {
    'filter': filter_modes,
    'spread': spread_modes,
    'elements': element_modes,
    'features': feature_sets,
    'mask': MASKS,
    'then': then_modes,
    'operation': ['filter', 'fields', 'sets', 'pairs'],
    'streams': [21, 8, 3, 1],
    'width': [8, 16, 32, 64],
    'segments': [[], ['-segment-size=1'], ['-segment-size=1', '--thread-num=4'], ['-segment-size=4096', '--thread-num=4']],
    'byte merge': byte_merge_modes,
    'insertion': insertion_modes,
    'insert bits': [2, 3, 4, 6, 8],
    'position': [[], ['-after']],
}


def cover():
    """The runs, each a dictionary: factor -> the index of its value.

    One for each pair of the 14 filter and 7 spread modes.  With a = filter mod 7, a factor
    that has the value (spread + k * a) mod 7 meets all the values of filter and of spread, and
    of any factor with another k (from 1 to 6).  Factors with fewer values take these modulo
    their number.  The others are found by a search."""
    runs = []
    for f, s in itertools.product(range(14), range(7)):
        # (the second 7 filter modes: other values with the same spread mode)
        value = [(s + k * (f % 7) + k * (f // 7)) % 7 for k in range(7)]
        runs.append({'filter': f, 'spread': s, 'features': value[1], 'mask': value[2], 'then': value[3],
                     'elements': value[4], 'streams': value[5], 'segments': value[6]})
        for factor in runs[-1]:
            runs[-1][factor] %= len(FACTORS[factor])
    choice = random.Random(2)
    for factor in FACTORS:
        if factor in runs[0]:
            continue
        count = len(FACTORS[factor])
        others = [other for other in FACTORS if other in runs[0]]    # (those found before included)
        met = collections.Counter()
        for sweep in range(100):
            for run in runs:
                if factor in run:
                    met.subtract((other, run[other], run[factor]) for other in others)
                # the value that meets most values of the others for the first time
                new = [sum(met[other, run[other], v] == 0 for other in others) for v in range(count)]
                run[factor] = choice.choice([v for v in range(count) if new[v] == max(new)])
                met.update((other, run[other], run[factor]) for other in others)
            if sum(n > 0 for n in met.values()) == count * sum(len(FACTORS[other]) for other in others):
                break
    for one, two in itertools.combinations(FACTORS, 2):
        pairs = {(run[one], run[two]) for run in runs}
        assert len(pairs) == len(FACTORS[one]) * len(FACTORS[two]), 'not every pair of %s and %s' % (one, two)
    return runs


def without_bmi2(run):
    """A run with 256-bit blocks, for every spread mode one, again without BMI2: the ways of
    SpreadByMask and MergeByMask depend on both, which are values of one factor in the cover."""
    return FEATURES_256_NO_BMI2 if FACTORS['features'][run['features']] == ['--BlockSize=256'] and run['filter'] < 7 else None


def optimized(run):
    """Whether to compile a run's kernels as usual.  The others are not optimized by the back
    end, which takes a third of the time.  These are 14 of the runs, with every mode of filter,
    spread and elements and every set of CPU features."""
    return run['spread'] == run['filter'] % 7


def random_bytes(count):
    return rng.getrandbits(8 * count).to_bytes(count, 'little')


class Reference:
    """The input files, and the expected output for them."""

    def __init__(self, directory):
        self.directory = directory
        self.data = random_bytes(SIZE)
        self.write('data', self.data)
        self.masks = {}
        for name, bits in masks():
            self.masks[name] = bits, bytes([r & 0xFE | b for r, b in zip(random_bytes(SIZE), bits)])
            self.write('mask ' + name, self.masks[name][1])
        self.elements = {}
        for width in FACTORS['width']:
            self.elements[width] = random_bytes(SIZE * width // 8)
            self.write('elements %d' % width, self.elements[width])

        self.counts = {}
        for bits in FACTORS['insert bits']:
            self.counts[bits] = self.insertion_counts(bits)
            self.write('counts %d' % bits, self.counts[bits])

    @staticmethod
    def insertion_counts(bits):
        """Numbers of 0s to insert at each position: none, few or many, of small or any numbers."""
        top = (1 << bits) - 1
        counts = []
        while len(counts) < SIZE:
            density = rng.choice((0, 0.02, 0.1, 0.4, 1))
            limit = min(top, rng.choice((3, 7, 15, top)))
            counts += [rng.randint(0, limit) if rng.random() < density else 0 for _ in range(rng.choice((64, 64, 128, 600)))]
        return bytes(counts[:SIZE - 1] + [top])

    def path(self, name):
        return os.path.join(self.directory, name.replace(' ', '_'))

    def write(self, name, contents):
        with open(self.path(name), 'wb') as f:
            f.write(contents)

    def expected(self, mask, n, then, width, insert_bits, after):
        """Suffix of the output file -> its contents."""
        bits, mask_bytes = self.masks[mask]
        low = self.data if n >= 8 else self.data.translate(bytes(c & ((1 << n) - 1) for c in range(256)))
        spread = bytes(map(operator.mul, low, bits))
        size = width // 8
        elements = self.elements[width]
        return {
            'filter': bytes(itertools.compress(low, bits)),
            'spread': spread,
            'then': spread if then == 'spread' else low if then == 'merge' else
                    self.items(bits, mask_bytes, n) if then == 'items' else self.shiftback(bits, low),
            'bytes': low,
            'elements': b''.join(elements[i * size:(i + 1) * size] for i in itertools.compress(range(SIZE), bits)),
            'insert': self.inserted(low, insert_bits, after),
        }

    def inserted(self, low, insert_bits, after):
        """Each byte with 0s before or after it, as many as its number says."""
        pieces = [b''] * (2 * SIZE)
        pieces[0 if after else 1::2] = [low[i:i + 1] for i in range(SIZE)]
        pieces[1 if after else 0::2] = map(bytes, self.counts[insert_bits])
        return b''.join(pieces)

    @staticmethod
    def shiftback(bits, low):
        ones = [i for i in range(SIZE) if bits[i]]
        shifted = bytearray(SIZE)
        for to, source in zip(ones, ones[1:]):
            shifted[to] = low[source]
        return bytes(shifted)

    def items(self, bits, mask_bytes, n):
        """d (low) where marked, with 0xA5, the mask byte or d itself elsewhere, and
        the streams of d in reverse order (0 elsewhere), combined by XOR."""
        width = (1 << min(n, 8)) - 1

        def reversed_streams(streams):
            return int(format(streams & ((1 << n) - 1), '0%db' % n)[::-1], 2)
        # (stream k is bit k of d | m << 8 | (d & 31) << 16)
        of_data = [width & (d ^ reversed_streams(d | (d & 31) << 16)) for d in range(256)]
        of_mask = [width & reversed_streams(m << 8) for m in range(256)]
        elsewhere = [0xA5 ^ m for m in range(256)]
        return bytes([of_data[d] ^ of_mask[m] if b else width & (d ^ elsewhere[m])
                      for d, m, b in zip(self.data, mask_bytes, bits)])


def check(reference, number, run, mask, features=None):
    """Do a run (with other CPU features, if given): a report if it fails, or None."""
    value = {factor: FACTORS[factor][i] for factor, i in run.items() if factor != 'mask'}
    n, width = value['streams'], value['width']
    settings = ['-filter=' + value['operation'], '-n=%d' % n, '-width=%d' % width] + value['then'] + value['spread'] + value['segments']
    settings += ['-insert=%d' % value['insert bits']] + value['position'] + value['insertion'] + value['byte merge']
    filter_settings = ','.join(s for s in (value['filter'], value['elements']) if s)
    if filter_settings:
        settings.append('--filter-by-mask=' + filter_settings)
    features = features or value['features']
    if features and features[0].startswith('--'):
        settings += features
    elif features:
        settings.append('--cpu-features=' + ','.join(features))
    if not optimized(run):
        settings.append('--backend-optimization-level=none')
    case = testcase.case_id('filter_spread_merge', settings, mask)
    if not testcase.selected(case):
        return None
    output = reference.path('output %d' % number)
    cmd = [program, 'all', reference.path('data'), reference.path('mask ' + mask),
           '-elements=' + reference.path('elements %d' % width),
           '-counts=' + reference.path('counts %d' % value['insert bits']), '-o=' + output] + settings
    r = testcase.run(case, cmd, 'the 2-way cover of the settings', stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    wrong = []
    for suffix, expected in reference.expected(mask, n, value['then'][0][len('-then='):], width, value['insert bits'],
                                                 value['position'] != []).items():
        try:
            with open(output + '.' + suffix, 'rb') as f:
                if f.read() != expected:
                    wrong.append(suffix)
            os.remove(output + '.' + suffix)
        except OSError:
            wrong.append(suffix + ' (no file)')
    if r.returncode == 0 and not wrong:
        return None
    return 'FAIL (exit %d): mask %s: %s: %s\n%s' % (r.returncode, mask, ', '.join(wrong), ' '.join(cmd),
                                                   r.stdout.decode(errors='replace')[:500])


runs = cover()
runs = ([(run, MASKS[run['mask']]) for run in runs] + [(run, mask) for mask in WHOLE_MASKS for run in runs if optimized(run)]
        + [(run, MASKS[run['mask']], without_bmi2(run)) for run in runs if without_bmi2(run)])
failures = 0
with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(WORKERS) as pool:
    reference = Reference(tmp)
    for failure in pool.map(lambda numbered: check(reference, numbered[0], *numbered[1]), enumerate(runs)):
        if failure:
            failures += 1
            print(failure, flush=True)
print('%d runs, %d failures%s' % (len(runs), failures, testcase.left_out()))
sys.exit(1 if failures else 0)
