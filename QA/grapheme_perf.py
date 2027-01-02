#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Times the ways to match a regular expression in grapheme mode, (?g), with icgrep's
#  --grapheme-indexing (doc/re-modes.md §2), and writes Markdown tables: the same on every
#  platform, for the choice of a default (doc/working/grapheme-indexing.md, stage 7).
#
#      python3 QA/grapheme_perf.py build/bin/icgrep > results.md
#
#  off:      over characters, the RE rewritten with the boundaries of grapheme clusters;
#  cluster:  over grapheme clusters, each at one position;
#  index:    over characters, with an index of the clusters.
#
#  The figures are milliseconds of CPU time (user and system) of one thread for 1 GB of text:
#  the median of runs interleaved over the three, less the time of a run on a text of one line.
#  Run it on a machine with nothing else running: it takes about 45 minutes for
#  each feature set on a 2.3 GHz Xeon.  --groups and --platforms do a part of it.
#  "reference" is one fixed case, timed again with every row: where it differs from row to row
#  the machine ran at another speed (other work, efficiency cores, a lower clock), and such
#  rows cannot be compared with others.
#  A case has no figure where the RE can't be matched in that way: -ShowPlan gives the mode
#  used, so that one that icgrep falls back to is not timed in the place of another.
#  The output of the three has to be the same for the first megabyte of each text.
#  The texts are synthetic: English words (ascii), Hindi with a few of these (hindi), and
#  a mixture of Hindi, decomposed French, emoji and English (mixed).
#
#  A figure with ~ is not certain to 10%, from the spread of the runs (of the median absolute
#  deviations): run its group again, with more --repeat or --size.  Its case is left out of the rules.
#  The time to start, which the figures leave out, has a table of its own.
#  The tables at the end compare rules for the choice, by their total time and by the most
#  that each loses on a case, in milliseconds and not in percent.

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
parser.add_argument('--size', type=int, default=400, help='MB of text for each run (default: 400)')
parser.add_argument('--repeat', type=int, default=5, help='runs of each case (default: 5)')
parser.add_argument('--texts', default='ascii,hindi,mixed', help='the texts (default: ascii,hindi,mixed)')
parser.add_argument('--platforms', default='', help='only these feature sets (comma-separated names)')
parser.add_argument('--groups', default='', help='only these groups of patterns (comma-separated names)')
args = parser.parse_args()

MODES = ['off', 'cluster', 'index']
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


LINES = ['-c']
MATCHES = ['-o']
REPLACE = ['--replace=<$0>']

# The groups of patterns: name, what it shows, the output, and the patterns.
GROUPS = [
    ('simple', 'The boundaries and the codes', LINES,
     ['(?g)z', '(?g).z', r'(?g)e\u{301}', r'(?g)\b{w}.z']),
    ('repetitions', 'Repetitions of clusters', LINES,
     ['(?g)[a-f]{3,8}q', '(?g)[^x]{4}z', '(?g)[^x]{12}q', '(?g)^.{1,20}$', '(?g)^.{20,60}$', '(?g).{100}$', '(?g)a[^x]*x']),
    ('lookaheads', 'Lookaheads', LINES,
     ['(?g).{9}(?=.{2,4}z)', '(?g)a(?=[^z]*b.$)', '(?g).(?!.{1,3}a)', '(?g)z(?=(?:x.)*b)']),
    ('classes', 'More classes, in more streams of codes', LINES,
     ['(?g)a[^x]b', '(?g:[a-d][^x]e|[f-h][^x]i)', '(?g)(?:[a-c][^x][d-f]|[g-i][^x][j-l]|[m-o][^x][p-r])[stu][vw][xy]z',
      r'(?g)\p{L}{2}\p{N}']),
    ('strings', 'Classes with strings', LINES,
     [r'(?g)[\q{e\u{301}|a\u{300}|\u{915}\u{93F}}]z', r'(?g)\p{RGI_Emoji}', r'(?g)[^\p{RGI_Emoji}]{3}q']),
    ('matches', 'The text matched: -o', MATCHES,
     ['(?g)zz', '(?g)a.b', '(?g)a.{2,3}b', '(?g)[^z]{5}q', '(?g)z[a-m]*q', '(?g).{9}(?=.{2,4}z)']),
    ('replace', 'Search and replace: --replace', REPLACE,
     ['(?g)zq', '(?g)a[^zb]b', '(?g)z[^z]{2}x', '(?g)z[^zq]*q']),
]

# For the time to start.
STARTED = [(LINES, '(?g).z'), (LINES, '(?g)[^x]{12}q'), (LINES, '(?g).{9}(?=.{2,4}z)'), (LINES, r'(?g)\p{RGI_Emoji}'),
            (MATCHES, '(?g)a.{2,3}b')]


def text(kind):
    rng = random.Random(7)
    consonants = 'कखगघचछजझटठडढणतथदधनपफबभमयरलवशषसह'
    signs = ['', '', 'ा', 'ि', 'ी', 'ु', 'े', 'ो', 'ं', '्' + 'य', '्' + 'र']
    decomposed = ['e\u0301', 'e\u0300', 'a\u0300', 'c\u0327', 'o\u0302'] + list('etaoinshrdlucm')
    emoji = ['\U0001F468\u200D\U0001F469\u200D\U0001F467', '\U0001F44D\U0001F3FD', '\U0001F1E8\U0001F1E6', '\u2764\uFE0F',
             '\U0001F600']

    def english():
        return ''.join(rng.choices('etaoinshrdlucmfwypvbgkxqz', k=rng.randint(1, 11)))

    def hindi():
        return ''.join(rng.choice(consonants) + rng.choice(signs) for _ in range(rng.randint(1, 6)))

    def french():
        return ''.join(rng.choices(decomposed, k=rng.randint(1, 11)))

    def word():
        r = rng.random()
        if kind == 'ascii' or r < 0.1:
            return english()
        if kind == 'hindi' or r < 0.4:
            return hindi()
        return french() if r < 0.7 else rng.choice(emoji) if r < 0.75 else english()

    words = [word() for _ in range(5000)] + ['1984', 'end.']
    block = ''.join(' '.join(rng.choices(words, k=rng.randint(1, 14))) + '\n' for _ in range(20000)).encode()
    data = (block * (BLOCK // len(block) + 1))[:BLOCK]
    return data[:data.rindex(b'\n') + 1]


def command(output, pattern, mode, options):
    return [args.icgrep, '-thread-num=1', *output, '--grapheme-indexing=' + mode, *options, '-e', pattern]


def run(cmd, paths, read=False):
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    r = subprocess.run(cmd + paths, stdout=subprocess.PIPE if read else subprocess.DEVNULL, stderr=subprocess.PIPE)
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    if r.returncode not in (0, 1):
        sys.exit('grapheme_perf: exit %d: %s\n%s' % (r.returncode, ' '.join(cmd), r.stderr.decode(errors='replace')))
    return (after.ru_utime - before.ru_utime + after.ru_stime - before.ru_stime) * 1000, r.stdout


def mode_used(output, pattern, mode, options, line):
    # The mode in the plan, or None where the RE can't be matched.
    r = subprocess.run(command(output, pattern, mode, options) + ['-ShowPlan', line], capture_output=True)
    error = r.stderr.decode(errors='replace')
    if r.returncode not in (0, 1):
        if ('preconditions not met' in error) or ('is not supported' in error) or ('-o: ' in error):
            return None
        sys.exit('grapheme_perf: exit %d: %s\n%s' % (r.returncode, pattern, error))
    # (With those of the parts that have a pipeline of their own.)
    modes = re.findall(r'^mode \(goal \w+\): (.*)$', error, re.M)
    if not modes:
        sys.exit('grapheme_perf: no mode in the plan of %s' % pattern)
    if any('index of the grapheme clusters' in m for m in modes):
        return 'index'
    return 'cluster' if 'grapheme cluster indexed' in modes else 'off'


def spread(times):
    middle = statistics.median(times)
    return statistics.median(abs(t - middle) for t in times)


def cell(pattern):
    return '`%s`' % pattern.replace('|', '\\|')


# The rules for the choice, each of the modes of an RE in order of preference.
def rules(group):
    return {'off, or else index': ['off', 'index', 'cluster'],
            'index, or else cluster': ['index', 'cluster', 'off'],
            'cluster, or else index': ['cluster', 'index', 'off'],
            'cluster for -o, or else index': ['cluster', 'index', 'off'] if group == 'matches' else ['index', 'cluster', 'off'],
            'index for lookaheads, or else cluster': ['index', 'cluster', 'off'] if group == 'lookaheads'
            else ['cluster', 'index', 'off']}


def compare_rules(results, texts, uncertain):
    # results: (group, pattern, text): {mode: ms}
    print('\n### Rules\n\nThe total of the cases above, in ms for 1 GB, and the most that the rule loses to the best mode of a '
          'case.%s\n' % (' Left out, as not certain: %d.' % uncertain if uncertain else ''))
    print('| rule | %s |\n|---|%s' % (' | '.join('%s: total | most lost' % t for t in texts), '---:|---|' * len(texts)))
    for rule in ['the best of each case'] + list(rules('')):
        cells = []
        for t in texts:
            total = 0
            worst = (0, '')
            for (group, pattern, kind), times in results.items():
                if kind != t or not times:
                    continue
                best = min(times.values())
                ms = best if rule not in rules('') else next(times[m] for m in rules(group)[rule] if m in times)
                total += ms
                worst = max(worst, (ms - best, '%s (%s)' % (cell(pattern), group)))
            cells += ['%.0f' % total, '%.0f: %s' % worst if worst[1] else '—']
        print('| %s | %s |' % (rule, ' | '.join(cells)))


def main():
    sets = feature_sets()
    only = [p for p in args.platforms.split(',') if p]
    groups = [g for g in args.groups.split(',') if g]
    texts = args.texts.split(',')
    for name, given, known in (('platform', only, list(sets)), ('group', groups, [g[0] for g in GROUPS]),
                               ('text', texts, ['ascii', 'hindi', 'mixed'])):
        unknown = [x for x in given if x not in known]
        if unknown:
            sys.exit('grapheme_perf: no such %s here: %s (there are: %s)' % (name, ', '.join(unknown), ', '.join(known)))
    print('# Grapheme mode: %s, %s\n' % (platform.system(), platform.processor() or platform.machine()))
    print('CPU time in ms for 1 GB of text, 1 thread; medians of %d runs of %d MB. In bold, the least; — where the RE is not '
          'matched in that way.' % (args.repeat, REPEATS * BLOCK // 1000000))
    with tempfile.TemporaryDirectory() as tmp:
        line = os.path.join(tmp, 'line')
        with open(line, 'wb') as f:
            f.write(b'a\n')
        gigabytes = {}
        for t in texts:
            data = text(t)
            gigabytes[t] = REPEATS * len(data) / 1e9
            for name, part in ((t, data), ('sample.' + t, data[:1000000])):
                with open(os.path.join(tmp, name), 'wb') as f:
                    f.write(part)
        for target, options in sets.items():
            if only and target not in only:
                continue
            print('\n## %s' % target)
            results = {}
            uncertain = 0

            def measure(output, pattern, possible, t):
                cases = {m: command(output, pattern, m, options) for m in possible}
                outputs = {run(c, [os.path.join(tmp, 'sample.' + t)], read=True)[1] for c in cases.values()}
                if len(outputs) > 1:
                    sys.exit('grapheme_perf: the modes differ: %s %s on %s' % (output[0], pattern, t))
                cases['reference'] = command(LINES, 'qqq', 'off', options)
                paths = [os.path.join(tmp, t)] * REPEATS
                # (The first run of each compiles its kernels.)
                for c in cases.values():
                    run(c, [line])
                times = {m: [] for m in cases}
                start = {m: [] for m in cases}
                for _ in range(args.repeat):
                    for m, c in cases.items():
                        start[m].append(run(c, [line])[0])
                        times[m].append(run(c, paths)[0])
                found = {}
                for m in cases:
                    ms = statistics.median(times[m]) - statistics.median(start[m])
                    found[m] = (ms / gigabytes[t], spread(times[m]) + spread(start[m]) <= 0.1 * ms)
                return found

            for name, what, output, patterns in GROUPS:
                if groups and name not in groups:
                    continue
                print('\n### %s\n\n| pattern | text | %s | reference |\n|---|---|%s' % (what, ' | '.join(MODES), '---:|' * 4))
                for pattern in patterns:
                    possible = [m for m in MODES if mode_used(output, pattern, m, options, line) == m]
                    for t in texts:
                        found = measure(output, pattern, possible, t)
                        reference, _ = found.pop('reference')
                        r = {m: ms for m, (ms, _) in found.items()}
                        if all(certain for _, certain in found.values()):
                            results[name, pattern, t] = r
                        else:
                            uncertain += 1
                        cells = [('' if found[m][1] else '~') + ('**%.0f**' if r[m] == min(r.values()) else '%.0f') % r[m]
                                 if m in r else '—' for m in MODES]
                        print('| %s | %s | %s | %.0f |' % (cell(pattern), t, ' | '.join(cells), reference), flush=True)
            compare_rules(results, texts, uncertain)

            print('\n### Starting\n\nCPU time in ms of a run on one line: with the kernels in the object cache, and without '
                  'the cache (one run).\n')
            print('| pattern | %s |\n|---|%s' % (' | '.join(MODES), '---:|' * 3))
            for output, pattern in STARTED:
                cells = []
                for m in MODES:
                    if mode_used(output, pattern, m, options, line) != m:
                        cells.append('—')
                        continue
                    cmd = command(output, pattern, m, options)
                    run(cmd, [line])
                    warm = statistics.median(run(cmd, [line])[0] for _ in range(args.repeat))
                    cells.append('%.0f, %.0f' % (warm, run(cmd + ['-enable-object-cache=false'], [line])[0]))
                print('| `%s` %s | %s |' % (output[0], cell(pattern), ' | '.join(cells)), flush=True)


if __name__ == '__main__':
    main()
