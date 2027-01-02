#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Times the indexing modes of the regular expression engine (doc/re-modes.md §2) with
#  icgrep's --re-mode, and writes Markdown tables: the same on every platform, for the choice
#  of a mode by its cost.
#
#      python3 QA/mode_perf.py build/bin/icgrep > results.md
#
#  The figures are milliseconds of CPU time (user and system) of one thread for 1 GB of text:
#  the median of runs interleaved over the modes, less the time of a run on a text of one line.
#  Run it on a machine with nothing else running.
#  "reference" is one fixed case, timed again with every row: where it differs from row to row
#  the machine ran at another speed (other work, efficiency cores, a lower clock), and such
#  rows cannot be compared with others.
#  The modes of a pattern must select as many lines as each other: if not, it is an error.
#  With --output=matches or colors, the output is not read where it is timed, and has to be
#  the same for the first megabyte of each text.
#  The texts are synthetic, of words of random letters: ASCII, Cyrillic (2 bytes) and Han
#  (3 bytes).
#
#  The costs below the tables are worked out from them: by least squares, that of a short
#  (under 64) and of a long indexed advance, as -ShowPablo prints them for the UTF-8 indexed
#  mode (one by 1 is an AdvanceThenScanTo, and not counted); and that of full Unicode
#  indexing over that mode, for a pattern with no such advances, and by the number of
#  streams of codes.

import argparse
import os
import platform
import random
import re
import resource
import statistics
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('icgrep')
parser.add_argument('--size', type=int, default=600, help='MB of text for each run (default: 600)')
parser.add_argument('--repeat', type=int, default=5, help='runs of each case (default: 5)')
parser.add_argument('--texts', default='ascii,cyrillic,han', help='the texts (default: ascii,cyrillic,han)')
parser.add_argument('--platforms', default='', help='only these feature sets (comma-separated names)')
parser.add_argument('--groups', default='', help='only these groups of patterns (comma-separated names)')
parser.add_argument('--output', default='lines', choices=['lines', 'matches', 'colors'],
                    help='what is found: the lines, counted (-c, the default), the spans of the matches (-o), or the '
                         'lines with these in color (--colors=always)')
args = parser.parse_args()

OUTPUT = {'lines': ['-c'], 'matches': ['-o'], 'colors': ['--colors=always']}[args.output]

MODES = ['byte', 'utf8', 'unicode']
BLOCK = 1 << 26         # the bytes of a file, which is given several times
REPEATS = max(1, round(args.size * 1000000 / BLOCK))

AVX512 = ','.join('-avx512' + f for f in
                  'f bw vl dq cd vbmi vbmi2 vpopcntdq bitalg vnni ifma fp16 bf16'.split())


def feature_sets():
    if platform.machine() not in ('x86_64', 'AMD64'):
        return {'native': []}
    sets = {'native': []}
    try:
        with open('/proc/cpuinfo') as f:
            flags = set(f.read().split())
    except OSError:
        return sets
    if 'avx512f' in flags:
        sets['AVX2'] = ['-BlockSize=256', '-cpu-features=' + AVX512]
    if 'avx2' in flags:
        sets['no PDEP'] = ['-BlockSize=128', '-cpu-features=-avx,-avx2,-bmi2,-bmi,-gfni,' + AVX512]
    return sets


# The groups of patterns: name, what it shows, and the patterns.  ([^#] is of every character
# of the texts, in multiplexed codes.)
GROUPS = [
    ('advances', 'A repetition by indexed advances (UTF-8 indexed) or plain ones (Unicode indexed)',
     ['a[^#]b', '[^#]{3}q', '[^#]{5}q', '[^#]{8}q', '[^#]{15}q', '[^#]{30}$', '[^#]{60}$', '[^#]{100}$', '[^#]{300}$',
      '^[^#]{20,60}$', '^[^#]{20,200}$']),
    ('streams', 'Full Unicode indexing with more streams of codes',
     ['a[^#]b', '[a-d][^#]e|[f-h][^#]i', '(?:[a-c][^#][d-f]|[g-i][^#][j-l]|[m-o][^#][p-r])[stu][vw][xy]z']),
    ('bytes', 'A repetition of characters of 2 or 3 code units',
     ['[а-п]{5}', '[а-п]{20,40}', '[一-龥]{5}', '[一-龥]{3,50}', '[一-龥]{100}']),
    ('properties', 'Properties and `.`',
     [r'\w{2}q', r'\w{8}q', r'\w{40}', r'\d{4}', '.{8}q', '.{60}$']),
    ('others', 'Back references and lookaheads',
     [r'([a-z])\1', 'foo(?=.*bar)', 'foo(?=[a-z]*bar)', 'x(?=(?:ab|c)+d)']),
]

# With --output: the spans of matches of a fixed length in characters, which the UTF-8
# indexed mode finds one character at a time, and those of other strategies.
SPAN_GROUPS = [
    ('lengths', 'Spans of matches of one length in characters',
     [r'\w{2}q', '[^#]{3}q', '[^#]{5}q', '[^#]{8}q', '[^#]{15}q', '[^#]{60}$', r'\d{4}', '[аé]{1,4}x']),
    ('bytes', 'Spans of characters of 2 or 3 code units', ['[а-п]{5}', '[一-龥]{5}', '[一-龥]{3,50}', 'x[一-龥]*y']),
    ('others', 'Other spans', ['qqq', r'\d+', r'\w+@', '1[^#]{2,9}4', 'foo.*bar', r'([a-z])\1']),
]
if args.output != 'lines':
    GROUPS = SPAN_GROUPS


def text(kind):
    rng = random.Random(7)
    letters = {'ascii': 'etaoinshrdlucmfwypvbgk', 'cyrillic': 'оеаинтсрвлкмдпуяыьгзбчй',
               'han': [chr(rng.randint(0x4E00, 0x9FA5)) for _ in range(3000)]}[kind]
    words = [''.join(rng.choices(letters, k=rng.randint(1, 11))) for _ in range(5000)] + ['1984', 'end.']
    block = ''.join(' '.join(rng.choices(words, k=rng.randint(6, 14))) + '\n' for _ in range(20000)).encode()
    data = (block * (BLOCK // len(block) + 1))[:BLOCK]
    return data[:data.rindex(b'\n') + 1]


def run(pattern, options, paths, read=args.output == 'lines', output=OUTPUT):
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    r = subprocess.run([args.icgrep, '-thread-num=1', *output, *options, '--', pattern, *paths],
                       stdout=subprocess.PIPE if read else subprocess.DEVNULL, stderr=subprocess.PIPE)
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    if r.returncode not in (0, 1):
        if (b'preconditions not met' in r.stderr) or (b'is not supported' in r.stderr) or (b'-o: ' in r.stderr):
            return None
        sys.exit('mode_perf: exit %d: %s %s\n%s' % (r.returncode, pattern, ' '.join(options),
                                                   r.stderr.decode(errors='replace')))
    if args.output != 'lines':
        count = r.stdout
    else:
        count = sum(int(line.split(b':')[-1]) for line in r.stdout.split())
    return (after.ru_utime - before.ru_utime + after.ru_stime - before.ru_stime) * 1000, count


def chosen(pattern, options, line):
    r = subprocess.run([args.icgrep, '-ShowPlan', *OUTPUT, *options, '--', pattern, line], capture_output=True)
    modes = re.findall(r'^mode \(goal \w+\): (.*)$', r.stderr.decode(errors='replace'), re.M)
    if not modes:
        return None             # (no mode can match it)
    return {'byte': 'byte', 'UTF-8 indexed': 'utf8', 'Unicode indexed': 'unicode'}[modes[-1]]


def advances(pattern, options, line):
    # Short and long indexed advances, in the initial Pablo of the kernels (each is printed
    # again after the passes, if at all, under another heading).
    r = subprocess.run([args.icgrep, '-enable-object-cache=false', '-ShowPablo', '-c', '--re-mode=utf8', *options, '--',
                        pattern, line], capture_output=True)
    found = re.findall(r'IndexedAdvance\((.*)\)', r.stderr.decode(errors='replace'))
    amounts = [int(a.split(',')[-1]) for a in found]
    return sum(a < 64 for a in amounts), sum(a >= 64 for a in amounts)


def streams(pattern, line):
    r = subprocess.run([args.icgrep, '-ShowREs', '-c', '--re-mode=unicode', '--', pattern, line], capture_output=True)
    found = re.findall(r'^Multiplexed: \d+ codes, (\d+) streams', r.stderr.decode(errors='replace'), re.M)
    return int(found[-1]) if found else 21


def solve(rows, values):
    # Least squares by the normal equations (no numpy needed).
    n = len(rows[0])
    m = [[sum(r[i] * r[j] for r in rows) for j in range(n)] + [sum(r[i] * v for r, v in zip(rows, values))] for i in range(n)]
    for i in range(n):
        p = max(range(i, n), key=lambda k: abs(m[k][i]))
        m[i], m[p] = m[p], m[i]
        if abs(m[i][i]) < 1e-9:
            return None
        for k in range(n):
            if k != i:
                f = m[k][i] / m[i][i]
                m[k] = [a - f * b for a, b in zip(m[k], m[i])]
    return [m[i][n] / m[i][i] for i in range(n)]


def main():
    sets = feature_sets()
    only = [p for p in args.platforms.split(',') if p]
    groups = [g for g in args.groups.split(',') if g]
    texts = args.texts.split(',')
    for name, known in (('platforms', sets), ('groups', [g[0] for g in GROUPS])):
        unknown = [x for x in (only if name == 'platforms' else groups) if x not in known]
        if unknown:
            sys.exit('mode_perf: no such %s here: %s (there are: %s)' % (name, ', '.join(unknown), ', '.join(known)))
    print('# Indexing modes: %s, %s\n' % (platform.system(), platform.processor() or platform.machine()))
    print('CPU time in ms for 1 GB of text, 1 thread; medians of %d runs of %d MB. In bold, the mode chosen '
          'now; — where the mode cannot match the pattern.%s' % (args.repeat, REPEATS * BLOCK // 1000000,
              '' if args.output == 'lines' else ' The output is %s.' % OUTPUT[0]))
    with tempfile.TemporaryDirectory() as tmp:
        line = os.path.join(tmp, 'line')
        with open(line, 'wb') as f:
            f.write(b'a\n')
        for t in texts:
            with open(os.path.join(tmp, t), 'wb') as f:
                f.write(text(t))
            with open(os.path.join(tmp, 'sample.' + t), 'wb') as f:
                f.write(text(t)[:1000000])
        gigabytes = {t: REPEATS * os.path.getsize(os.path.join(tmp, t)) / 1e9 for t in texts}
        for target, options in sets.items():
            if only and target not in only:
                continue
            print('\n## %s' % target)
            results = {}        # (pattern, text, mode): ms

            def measure(pattern, t):
                paths = [os.path.join(tmp, t)] * REPEATS
                cases = [(pattern, m, options + ['--re-mode=' + m]) for m in MODES]
                if args.output != 'lines':
                    # (Colors are of partial spans where a mode has no exact ones, which -o requires.)
                    exact = [c for c in cases if run(pattern, c[2], [line], output=['-o']) is not None]
                    outputs = {run(pattern, c[2], [os.path.join(tmp, 'sample.' + t)], read=True)[1] for c in exact}
                    if len(outputs) > 1:
                        sys.exit('mode_perf: the modes differ: %s on %s' % (pattern, t))
                    cases = exact
                cases.append(('qqq', 'reference', options + ['--re-mode=byte']))
                # (The first run of each compiles its kernels.)
                cases = [c for c in cases if run(c[0], c[2], [line]) is not None]
                times = {c[1]: [] for c in cases}
                start = {c[1]: [] for c in cases}
                counts = {}
                for _ in range(args.repeat):
                    for p, m, o in cases:
                        start[m].append(run(p, o, [line])[0])
                        ms, n = run(p, o, paths)
                        times[m].append(ms)
                        if m != 'reference':
                            counts[m] = n
                if len(set(counts.values())) > 1:
                    sys.exit('mode_perf: the modes differ: %s on %s: %s' % (pattern, t, counts))
                return {m: (statistics.median(times[m]) - statistics.median(start[m])) / gigabytes[t] for m in times}

            for name, what, patterns in GROUPS:
                if groups and name not in groups:
                    continue
                print('\n### %s\n\n| pattern | text | %s | reference |\n|---|---|%s' % (what, ' | '.join(MODES), '---:|' * 4))
                for pattern in patterns:
                    now = chosen(pattern, options, line)
                    for t in texts:
                        r = measure(pattern, t)
                        for m in MODES:
                            if m in r:
                                results[pattern, t, m] = r[m]
                        cells = [('**%.0f**' if m == now else '%.0f') % r[m] if m in r else '—' for m in MODES]
                        print('| `%s` | %s | %s | %.0f |' % (pattern.replace('|', '\\|'), t, ' | '.join(cells), r['reference']),
                              flush=True)

            if args.output != 'lines':
                continue
            print('\n### Costs\n')
            base = 'a[^#]b'
            if not groups or 'advances' in groups:
                counts = {p: advances(p, options, line) for p in GROUPS[0][2]}
                print('| text | short advance | long advance | largest error | full Unicode indexing |\n|---|---:|---:|---:|---:|')
                for t in texts:
                    ps = [p for p in GROUPS[0][2] if p != base and (p, t, 'utf8') in results]
                    zero = results[base, t, 'utf8']
                    rows = [[counts[p][0] - counts[base][0], counts[p][1] - counts[base][1]] for p in ps]
                    values = [results[p, t, 'utf8'] - zero for p in ps]
                    cost = solve(rows, values)
                    if cost is None:
                        continue
                    error = max(abs(sum(a * c for a, c in zip(r, cost)) - v) for r, v in zip(rows, values))
                    print('| %s | %.0f | %.0f | %.0f | %.0f |' % (t, cost[0], cost[1], error, results[base, t, 'unicode'] - zero))
                print('\nIndexed advances (short, long): %s.' % ', '.join('`%s` %d, %d' % (p, *counts[p]) for p in GROUPS[0][2]))
            if not groups or 'streams' in groups:
                ps = GROUPS[1][2]
                ks = [streams(p, line) for p in ps]
                print('\nFull Unicode indexing over the UTF-8 indexed mode, by the streams of codes: %s.' % '; '.join(
                    '%s: %s' % (t, ', '.join('%d: %.0f' % (k, results[p, t, 'unicode'] - results[p, t, 'utf8'])
                                             for p, k in zip(ps, ks))) for t in texts))


if __name__ == '__main__':
    main()
