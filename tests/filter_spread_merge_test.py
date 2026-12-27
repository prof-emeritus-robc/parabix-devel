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

program = sys.argv[1]
rng = random.Random(1)
SIZE = 40000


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

# The modes of FilterByMask of bit streams (not used by default)
filter_modes = [
    ['--filter-shift-copy=none', '--filter-run-copy=0'],
    ['--filter-shift-copy=none', '--filter-run-copy=0', '-segment-size=1'],
    ['--filter-shift-copy=window'],
    ['--filter-shift-copy=window', '--filter-run-copy=6', '--filter-run-recheck=3', '--filter-window=512'],
    ['--filter-shift-copy=window', '--filter-run-copy=6', '--filter-run-recheck=1', '--filter-window=4096'],
    ['--filter-run-copy=1000', '--filter-window=4096'],
    ['--filter-shift-copy=window', '--filter-run-copy=8', '--filter-run-recheck=3', '--filter-shift-parts=512'],
    ['--filter-run-copy=1000', '--filter-shift-parts=1', '--filter-window=4096'],
    ['--filter-run-copy=1000', '--filter-shift-parts=1024', '--filter-state=parallel', '--thread-num=4', '-segment-size=4096'],
    ['--filter-shift-copy=block', '-segment-size=1'],
    ['--filter-max-runs=1'],
    ['--filter-max-runs=3', '--filter-shift-copy=block'],
    ['--filter-max-runs=-1'],
    ['--filter-run-copy=1000'],
    ['--filter-run-copy=6', '--filter-max-runs=2', '--filter-shift-copy=block', '-segment-size=1'],
    ['--filter-state=output', '-segment-size=1'],
    ['--filter-state=parallel', '--thread-num=4', '-segment-size=1'],
    ['--filter-state=parallel', '--thread-num=4', '-segment-size=4096'],
    ['--filter-state=parallel', '--thread-num=4', '-segment-size=4096', '--filter-run-copy=6', '--filter-max-runs=2', '--filter-shift-copy=block'],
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

failures = 0
runs = 0
with tempfile.TemporaryDirectory() as tmp:
    data = bytes(rng.randrange(256) for _ in range(SIZE))
    data_file = os.path.join(tmp, 'data')
    with open(data_file, 'wb') as f:
        f.write(data)
    for name, bits in masks():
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
                'bytes': bytes(c for c, b in zip(data, bits) if b),
                'sets': bytes(c for c, b in zip(low, bits) if b),
                'pairs': bytes(c for c, b in zip(low, bits) if b),
                'spread': bytes(c if b else 0 for c, b in zip(low, bits)),
                'merge': low,
            }
            for features in feature_sets:
                for op, fw in [(op, 64) for op in expected] + ([('spread', 16), ('spread', 32)] if n == 3 else []):
                    if op in ('bytes', 'pairs') and '-bmi2' in features and '-avx512vbmi2' in features:
                        # (mvmd_compress of bytes uses PEXT where AVX-512 has no VBMI2: no CPU
                        # has AVX512BW without BMI2)
                        continue
                    configurations = [('block', []), ('none', [])] if op in ('filter', 'sets') else [('block', [])]
                    if op == 'bytes':
                        if n > 1:  # (the number of streams has no effect)
                            continue
                        configurations.append(('block', ['--filter-bytes-by-runs']))
                    if op == 'filter' and name in ('runs', 'sparse'):
                        configurations.append(('block', ['-segment-size=1']))  # (pending data between segments)
                    if op == 'items' and features == []:
                        configurations += [('block', ['-segment-size=1']), ('block', ['--thread-num=4', '-segment-size=4096']),
                                           ('block', ['-DisableInOutAttributes']), ('block', ['--separated-merge-by-mask'])]
                        if len(feature_sets) > 1:
                            configurations.append(('block', ['--BlockSize=256', '--cpu-features=-avx512f,-bmi2']))
                    if op == 'spread' and fw == 64 and n in (1, 21) and features in ([], ['--BlockSize=256'], ['-bmi2']):
                        # (words need PDEP)
                        pdep = '-bmi2' not in features and platform.machine() == 'x86_64'
                        configurations += [('block', mode) for mode in spread_modes if pdep or '--spread-mode=words' not in mode]
                    if op == 'items' and n == 8 and features == []:
                        configurations += [('block', mode) for mode in spread_modes[:2]]
                    if op == 'filter' and n in (1, 21) and features in ([], ['--BlockSize=256'], ['-bmi2']):
                        configurations += [('block', mode) for mode in filter_modes]
                    for fused, segment in configurations:
                        cmd = [program, op, data_file, mask_file, '-n=%d' % n, '--filter-by-mask-fused=' + fused,
                               '-fw=%d' % fw, '--enable-object-cache=0'] + segment
                        if features and features[0].startswith('--'):
                            cmd += features
                        elif features:
                            cmd.append('--cpu-features=' + ','.join(features))
                        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                        runs += 1
                        if r.returncode != 0 or r.stdout != expected[op]:
                            failures += 1
                            print('FAIL (exit %d): mask %s: %s' % (r.returncode, name, ' '.join(cmd)))
                            print(r.stderr.decode(errors='replace')[:500])
        # One stream of bytes or wider elements, one for each position.
        for width in (8, 16, 32, 64):
            size = width // 8
            elements_file = os.path.join(tmp, 'elements')
            elements = data[:SIZE * size] if size == 1 else bytes(rng.randrange(256) for _ in range(SIZE * size))
            with open(elements_file, 'wb') as f:
                f.write(elements)
            expected_elements = b''.join(elements[i * size:(i + 1) * size] for i in range(SIZE) if bits[i])
            for features in feature_sets:
                if width == 8 and '-bmi2' in features and '-avx512vbmi2' in features:  # (see above)
                    continue
                for mode in ([], ['--ElemFilter=0'], ['--filter-elem-copy'], ['--filter-elem-small-packs'],
                             ['--filter-elem-small-packs', '--filter-elem-copy', '-segment-size=1']):
                    cmd = [program, 'bytes', elements_file, mask_file, '-width=%d' % width, '--enable-object-cache=0'] + mode
                    if features and features[0].startswith('--'):
                        cmd += features
                    elif features:
                        cmd.append('--cpu-features=' + ','.join(features))
                    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                    runs += 1
                    if r.returncode != 0 or r.stdout != expected_elements:
                        failures += 1
                        print('FAIL (exit %d): mask %s: %s' % (r.returncode, name, ' '.join(cmd)))
                        print(r.stderr.decode(errors='replace')[:500])
print('%d runs, %d failures' % (runs, failures))
sys.exit(1 if failures else 0)
