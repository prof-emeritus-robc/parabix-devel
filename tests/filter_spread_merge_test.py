#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Compares filter_spread_merge with a reference, for numbers of streams and
#  CPU features that select different implementations of simd_pext and simd_pdep.
#
#  usage: filter_spread_merge_test.py <filter_spread_merge program>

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

# FilterByMask of bit streams with settings that it does not choose
general = '--filter-by-mask=shift-copy=0,run-copy=0'
filter_modes = [
    [general + ',join=vector'],
    [general + ',join=words'],
    [general + ',join=words', '-segment-size=1', '--thread-num=4'],
    [general, '-segment-size=1'],
    ['--filter-by-mask=join=vector'],
    ['--filter-by-mask=run-copy=6,recheck=3,shift-parts=0,window=512'],
    ['--filter-by-mask=run-copy=6,recheck=1,shift-parts=0,window=4096'],
    ['--filter-by-mask=run-copy=8,recheck=3,shift-parts=512'],
    ['--filter-by-mask=shift-copy=0,run-copy=1000,shift-parts=0'],
    ['--filter-by-mask=run-copy=1000,shift-parts=1,window=4096'],
    ['--filter-by-mask=run-copy=1000,shift-parts=1024,parallel=1', '--thread-num=4', '-segment-size=4096'],
    ['--filter-by-mask=parallel=1', '--thread-num=4', '-segment-size=1'],
    ['--filter-by-mask=parallel=1', '--thread-num=4', '-segment-size=4096'],
    ['--filter-by-mask=parallel=1,run-copy=6', '--thread-num=4', '-segment-size=4096'],
]

# The modes of SpreadByMask of bit streams (some are not used by default)
spread_modes = [
    ['--spread-mode=separate'],
    ['--spread-mode=vector', '--spread-max-runs=0'],
    ['--spread-mode=vector', '--spread-max-runs=0', '--spread-block-modes=0'],
    ['--spread-mode=vector', '--spread-max-runs=2', '-segment-size=1'],
    ['--spread-mode=vector', '--spread-max-runs=2', '--thread-num=4', '-segment-size=4096'],
    ['--spread-mode=words', '--thread-num=4', '-segment-size=4096'],
    ['--spread-mode=words', '--spread-block-modes=0', '-segment-size=1'],
]

# The modes of MergeByMask of bit streams
merge_modes = [
    ['--spread-mode=vector'],
    ['--spread-mode=words', '-segment-size=1'],
    ['--spread-mode=words', '--spread-block-modes=0', '--thread-num=4', '-segment-size=4096'],
]


# InsertionSpreadMask: counts by 64-bit words with none, few or many insertions, of small or
# any counts, and its different ways with each
insertion_modes = [
    ([], []),
    ([], ['--insertion-mask-dense-min=1', '--insertion-mask-wide-min=1', '-segment-size=1']),
    ([], ['--insertion-mask-dense-min=65', '--insertion-mask-wide-min=65', '--thread-num=4', '-segment-size=4096']),
    (['--BlockSize=256'], []),
    (['--BlockSize=128'], ['-segment-size=1']),
    (['-bmi2'], []),
    (['-bmi2'], ['--thread-num=4', '-segment-size=4096']),
]


def insertion_counts(size, bits, rng):
    top = (1 << bits) - 1
    counts = []
    while len(counts) < size:
        density = rng.choice((0, 0.02, 0.1, 0.4, 1))
        limit = min(top, rng.choice((3, 7, 15, top)))
        counts += [rng.randint(0, limit) if rng.random() < density else 0 for _ in range(rng.choice((64, 64, 128, 600)))]
    return counts[:size - 1] + [top]


# In the core tier: a case of every operation with every mode and set of CPU features, whose
# instructions may be wrong though no branch tells them apart.  The masks (and the widths of
# elements) are taken in turn, of those that the configuration is run with.
PINNED_MASKS = ('few runs', 'runs', 'density 0.5', 'sparse', 'density 0.9', 'density 0.02', 'density 0.999')
PINNED_FILTER_MASKS = PINNED_MASKS[1:]
PINNED_SPREAD_MODE_MASKS = PINNED_MASKS[:4]
numbers = {}     # (over all the cases, also those not selected: the pins don't depend on the tier)


def number_of(*configuration):
    return numbers.setdefault(configuration, len(numbers))


def pin_of(number, name, pinned_masks=PINNED_MASKS):
    return 'operation, mode and CPU features' if name == pinned_masks[number % len(pinned_masks)] else None


def run(case, cmd, pin, name, expected):
    """Run a case: a report if it fails, or None."""
    r = testcase.run(case, cmd, pin, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode == 0 and r.stdout == expected:
        return None
    return 'FAIL (exit %d): mask %s: %s\n%s' % (r.returncode, name, ' '.join(cmd), r.stderr.decode(errors='replace')[:500])


# The cases of a mask are run together, while its files exist, and reported in order.
failures = 0
runs = 0
with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(WORKERS) as pool:
    data = bytes(rng.randrange(256) for _ in range(SIZE))
    data_file = os.path.join(tmp, 'data')
    with open(data_file, 'wb') as f:
        f.write(data)
    for name, bits in masks():
        results = []
        mask_file = os.path.join(tmp, 'mask')
        with open(mask_file, 'wb') as f:
            mask_bytes = bytes(rng.randrange(128) * 2 + b for b in bits)
            f.write(mask_bytes)
        for n in (1, 3, 8, 21):
            low = data if n >= 8 else bytes(c & ((1 << n) - 1) for c in data)
            ones = [i for i in range(SIZE) if bits[i]]
            shifted = bytearray(SIZE)
            for to, source in zip(ones, ones[1:]):
                shifted[to] = low[source]
            # items: d (low) where marked, with 0xA5, the mask byte (rotated) or d itself elsewhere,
            # and the streams of d in reverse order (0 elsewhere)
            width = (1 << min(n, 8)) - 1
            items = bytearray(SIZE)
            for i, (d, m) in enumerate(zip(data, mask_bytes)):
                streams = d | m << 8 | (d & 31) << 16  # stream k is bit k
                reverse = int(format(streams & ((1 << n) - 1), '0%db' % n)[::-1], 2)
                items[i] = width & (d ^ d ^ d ^ reverse if bits[i] else 0xA5 ^ (m >> 1 | (m & 1) << 7) ^ d)
            expected = {
                'items': bytes(items),
                'shiftback': bytes(shifted),
                'filter': bytes(c for c, b in zip(low, bits) if b),
                'fields': bytes(c for c, b in zip(low, bits) if b),
                'bytes': bytes(c for c, b in zip(data, bits) if b),
                'sets': bytes(c for c, b in zip(low, bits) if b),
                'pairs': bytes(c for c, b in zip(low, bits) if b),
                'spread': bytes(c if b else 0 for c, b in zip(low, bits)),
                'merge': low,
            }
            for features in feature_sets:
                for op, fw in [(op, 64) for op in expected] + ([('spread', 16), ('spread', 32)] if n == 3 else []):
                    configurations = [[]]
                    if name == 'few runs' and op not in ('spread', 'items', 'merge'):
                        continue  # (a mask for the modes of spreading)
                    if op == 'items' and features not in ([], ['--BlockSize=256'], ['-bmi2']):
                        continue  # (the kernels of spread and merge again, in one pipeline)
                    if op == 'bytes':
                        if n > 1:  # (the number of streams has no effect)
                            continue
                    if op in ('filter', 'fields') and name in ('runs', 'sparse'):
                        configurations.append(['-segment-size=1'])  # (pending data between segments)
                    if op == 'items' and features == [] and n in (3, 21):
                        configurations += [['-segment-size=1'], ['--thread-num=4', '-segment-size=4096'],
                                           ['-DisableInOutAttributes'], ['--separated-merge-by-mask']]
                        if len(feature_sets) > 1:
                            configurations.append(['--BlockSize=256', '--cpu-features=-avx512f,-bmi2'])
                    if (op == 'spread' and fw == 64 and n in (1, 21) and (name == 'density 0.5' or not name.startswith('density'))
                            and features in ([], ['--BlockSize=256'], ['-bmi2'])):
                        # (words need PDEP)
                        pdep = '-bmi2' not in features and platform.machine() == 'x86_64'
                        configurations += [mode for mode in spread_modes if pdep or '--spread-mode=words' not in mode]
                    if (op == 'merge' and n in (1, 21) and (name == 'density 0.5' or not name.startswith('density'))
                            and features in ([], ['--BlockSize=256'])):
                        configurations += merge_modes if platform.machine() == 'x86_64' else merge_modes[:1]
                    if op == 'items' and n == 8 and features == []:
                        configurations += spread_modes[:2]
                    if op == 'filter' and n in (1, 21) and features in ([], ['--BlockSize=256'], ['-bmi2']):
                        configurations += filter_modes
                    for segment in configurations:
                        cmd = [program, op, data_file, mask_file, '-n=%d' % n, '-fw=%d' % fw, '--enable-object-cache=0'] + segment
                        if features and features[0].startswith('--'):
                            cmd += features
                        elif features:
                            cmd.append('--cpu-features=' + ','.join(features))
                        case = testcase.case_id('filter_spread_merge', [op] + cmd[4:], name)
                        pin = None
                        # (the most streams that the configuration has)
                        if n == (1 if op == 'bytes' else 3 if fw != 64 else 8 if op == 'items' and segment in spread_modes else 21):
                            pinned_masks = PINNED_FILTER_MASKS
                            if op in ('filter', 'fields') and segment == ['-segment-size=1']:
                                pinned_masks = ('runs', 'sparse')
                            elif op == 'spread' and segment in spread_modes:
                                pinned_masks = PINNED_SPREAD_MODE_MASKS
                            elif op in ('spread', 'items', 'merge'):
                                pinned_masks = PINNED_MASKS
                            if op == 'merge' and segment in merge_modes:
                                number = merge_modes.index(segment) + (0 if features == [] else 2)
                                pin = pin_of(number, name, PINNED_SPREAD_MODE_MASKS)
                            else:
                                pin = pin_of(number_of(op, fw, *cmd[7:]), name, pinned_masks)
                        if name in ('all', 'none') and n in (1, 21) and features == segment == []:
                            pin = 'nothing or everything marked'
                        if not testcase.selected(case):
                            continue
                        results.append(pool.submit(run, case, cmd, pin, name, expected[op]))
        # One stream of bytes or wider elements, one for each position.
        for width in (8, 16, 32, 64) if name != 'few runs' else ():
            size = width // 8
            elements_file = os.path.join(tmp, 'elements%d' % width)
            elements = data[:SIZE * size] if size == 1 else bytes(rng.randrange(256) for _ in range(SIZE * size))
            with open(elements_file, 'wb') as f:
                f.write(elements)
            expected_elements = b''.join(elements[i * size:(i + 1) * size] for i in range(SIZE) if bits[i])
            for features in feature_sets:
                for mode in ([], ['--filter-by-mask=elements=packs'], ['--filter-by-mask=elements=compress'],
                             ['--filter-by-mask=elements=compress', '-segment-size=1'], ['--filter-by-mask=elements=table'],
                             ['--filter-by-mask=elements=table', '-segment-size=1', '--thread-num=4']):
                    cmd = [program, 'bytes', elements_file, mask_file, '-width=%d' % width, '--enable-object-cache=0'] + mode
                    if features and features[0].startswith('--'):
                        cmd += features
                    elif features:
                        cmd.append('--cpu-features=' + ','.join(features))
                    case = testcase.case_id('filter_spread_merge', ['bytes'] + cmd[4:], name)
                    number = number_of('elements', *cmd[6:])
                    pin = pin_of(number, name, PINNED_FILTER_MASKS) if width == (8, 16, 32, 64)[number % 4] else None
                    if not testcase.selected(case):
                        continue
                    results.append(pool.submit(run, case, cmd, pin, name, expected_elements))
        for result in results:
            runs += 1
            failure = result.result()
            if failure:
                failures += 1
                print(failure, flush=True)
    # The data with 0s inserted before or after each position.
    insertion_rng = random.Random(2)
    results = []
    for size in (4096, 10001):
        for bits in (2, 3, 4, 6, 8):
            counts = insertion_counts(size, bits, insertion_rng)
            name = '%d counts of %d bits' % (size, bits)
            insert_file = os.path.join(tmp, 'insert%d' % size)
            counts_file = os.path.join(tmp, 'counts%d.%d' % (size, bits))
            with open(insert_file, 'wb') as f:
                f.write(data[:size])
            with open(counts_file, 'wb') as f:
                f.write(bytes(counts))
            for after in (False, True):
                expected_bytes = b''.join(data[i:i + 1] + bytes(c) if after else bytes(c) + data[i:i + 1] for i, c in enumerate(counts))
                for number, (features, mode) in enumerate(insertion_modes):
                    if platform.machine() != 'x86_64' and features:
                        continue
                    if features == ['--BlockSize=256'] and len(feature_sets) == 1:
                        continue
                    cmd = [program, 'insert', insert_file, counts_file, '-n=%d' % bits, '--enable-object-cache=0'] + mode
                    if after:
                        cmd.append('-after')
                    if features and features[0].startswith('--'):
                        cmd += features
                    elif features:
                        cmd.append('--cpu-features=' + ','.join(features))
                    case = testcase.case_id('filter_spread_merge', ['insert'] + cmd[4:], name)
                    # (4 bits: every way of the kernel; 8: runs of more than a word)
                    pin = 'mode of insertion' if size == 10001 and bits == (4 if number != 5 else 8) and after == (number % 2 == 1) else None
                    if size == 10001 and bits == 8 and mode == [] and features == [] and not after:
                        pin = 'mode of insertion'
                    if not testcase.selected(case):
                        continue
                    results.append(pool.submit(run, case, cmd, pin, name, expected_bytes))
    for result in results:
        runs += 1
        failure = result.result()
        if failure:
            failures += 1
            print(failure, flush=True)
print('%d runs, %d failures%s' % (runs, failures, testcase.left_out()))
sys.exit(1 if failures else 0)
