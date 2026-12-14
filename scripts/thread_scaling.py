#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

#  thread_scaling.py: how the run and compile times of xlit and icgrep scale
#  with their thread counts, for choosing the caps of the automatic counts
#  (doc/command-line-options.md §2.5, §6.4).
#
#  thread_scaling.py <build directory> [--work <dir>] [--mode exec|compile|both]
#                    [--counts 1,2,4,...] [--reps N] [--only <workload> ...]
#
#  exec     Warm runs (each workload's kernels compiled first into an object
#           cache of the work directory) with -thread-num=N for each count:
#           the median of --reps runs (default 3).
#  compile  Cold runs on one line, each into an empty object cache, with
#           --compile-threads=N (and -thread-num=1).
#
#  Every output is compared with the output of the first count (normally 1);
#  a difference is reported, and makes the exit status 1.  The counts are by
#  default 1-6 and 8, then 12, 16, 24, ... up to the usable CPUs of the host.
#  Runs are one at a time; run nothing else meanwhile.
#
#  Inputs: the 20 MB corpora of QA/xlit/TestData/corpora (nat-mix, nat-zh,
#  pool-Deva; not in git, see QA/xlit/TestData/xlit_corpora.py) if present,
#  else text from the CLDR transform tests
#  (third_party/cldr/common/testData/transforms): every source for the mixed
#  text, every source or expected result with Han or Devanagari for the other
#  two (about 0.16 MB of Han, 0.5 MB of Devanagari).  Each is repeated to
#  500 MB (mixed text) or 100 MB (Han, Devanagari: slower transforms) in the
#  work directory (default: a temporary directory, removed at the end).
#
#  The table printed is Markdown, with the host's processors
#  (-print-thread-config) above it.

import argparse, hashlib, os, re, shutil, statistics, subprocess, sys, tempfile, time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CORPORA = os.path.join(REPO, 'QA', 'xlit', 'TestData', 'corpora')
CLDR_TESTS = os.path.join(REPO, 'third_party', 'cldr', 'common', 'testData', 'transforms')
MB = 1000 * 1000

# name: (corpus file, CLDR test sources selected by this RE (None: all), size)
INPUTS = {
    'mix': ('nat-mix.txt', None, 500 * MB),
    'zh': ('nat-zh.txt', r'[㐀-䶿一-鿿]', 100 * MB),
    'deva': ('pool-Deva.txt', r'[ऀ-ॿ]', 100 * MB),
}

# name: (tool and arguments, input); icgrep exits with 1 when nothing matches.
GREP_RE = r'\p{Greek}\w+\s\p{Lu}'
EXEC = [
    ('xlit Any-NFC', ['xlit', 'Any-NFC'], 'mix'),
    ('xlit Any-Upper', ['xlit', 'Any-Upper'], 'mix'),
    ('xlit Han-Latin', ['xlit', 'Han-Latin'], 'zh'),
    ('xlit Deva-Latn', ['xlit', 'Deva-Latn'], 'deva'),
    ('icgrep -c', ['icgrep', '-c', GREP_RE], 'mix'),
]
COMPILE = [
    ('xlit Latin-Greek', ['xlit', 'Latin-Greek']),
    ('xlit Any-Upper', ['xlit', 'Any-Upper']),
    ('icgrep -c', ['icgrep', '-c', GREP_RE]),
]
ONE_LINE = 'hello world Ελλάδα Αθήνα\n'


def cldr_sources(select):
    pattern = re.compile(select) if select else None
    lines = []
    for name in sorted(os.listdir(CLDR_TESTS)):
        if not name.endswith('.txt'):
            continue
        with open(os.path.join(CLDR_TESTS, name), encoding='utf-8') as f:
            for line in f:
                if line.startswith('#'):
                    continue
                fields = [f.strip() for f in line.rstrip('\n').split('\t')]
                if pattern is None:
                    if fields[0]:
                        lines.append(fields[0])
                else:
                    lines.extend(f for f in fields if f and pattern.search(f))
    return ('\n'.join(lines) + '\n').encode('utf-8')


def make_input(work, name):
    corpus, select, size = INPUTS[name]
    path = os.path.join(work, name + '.txt')
    if os.path.exists(path):
        return path
    source = os.path.join(CORPORA, corpus)
    if os.path.exists(source):
        with open(source, 'rb') as f:
            text = f.read()
        origin = source
    else:
        text = cldr_sources(select)
        origin = 'CLDR tests' + (', the fields matching ' + select if select else ', the sources')
    with open(path, 'wb') as out:
        written = 0
        while written < size:
            out.write(text)
            written += len(text)
    print('input %s: %d MB from %s' % (name, written // MB, origin), file=sys.stderr, flush=True)
    return path


def run(build, cmd, opts, path):
    full = [os.path.join(build, 'bin', cmd[0])] + opts + cmd[1:] + [path]
    start = time.perf_counter()
    p = subprocess.run(full, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    seconds = time.perf_counter() - start
    if p.returncode not in ((0, 1) if cmd[0] == 'icgrep' else (0,)):
        sys.exit('failed (status %d): %s\n%s' % (p.returncode, ' '.join(full), p.stderr.decode(errors='replace')[-2000:]))
    return seconds, hashlib.sha256(p.stdout).hexdigest()


def default_counts(usable):
    counts = [1, 2, 3, 4, 5, 6, 8]
    n = 12
    while n <= usable:
        counts.append(n)
        n = n * 3 // 2 if n < 16 else n + 8
    return [c for c in counts if c <= max(usable, 1)]


def table(title, counts, rows):
    print('\n' + title + '\n')
    print('| Workload | ' + ' | '.join(str(c) for c in counts) + ' |')
    print('|---|' + '---:|' * len(counts))
    for name, values in rows:
        print('| %s | %s |' % (name, ' | '.join(values)))


def main():
    ap = argparse.ArgumentParser(description='Thread scaling of xlit and icgrep (see the header comment).')
    ap.add_argument('build', help='a build directory, with bin/xlit and bin/icgrep')
    ap.add_argument('--work', help='the directory of the inputs and object caches (default: a temporary one)')
    ap.add_argument('--mode', choices=['exec', 'compile', 'both'], default='both')
    ap.add_argument('--counts', help='the thread counts, comma-separated')
    ap.add_argument('--reps', type=int, default=3, help='runs per count in exec mode (the median is shown)')
    ap.add_argument('--only', nargs='+', help='only these workloads (e.g. "xlit Any-NFC")')
    args = ap.parse_args()

    build = os.path.abspath(args.build)
    usable = len(os.sched_getaffinity(0)) if hasattr(os, 'sched_getaffinity') else (os.cpu_count() or 1)
    counts = [int(c) for c in args.counts.split(',')] if args.counts else default_counts(usable)
    work = os.path.abspath(args.work) if args.work else tempfile.mkdtemp(prefix='thread_scaling_')
    os.makedirs(work, exist_ok=True)
    differs = False

    config = subprocess.run([os.path.join(build, 'bin', 'icgrep'), '-print-thread-config', '-c', 'x', os.devnull],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    print('```\n' + config.stderr.decode().strip() + '\n```')

    try:
        if args.mode in ('exec', 'both'):
            rows = []
            cache = os.path.join(work, 'cache')
            for name, cmd, input_name in EXEC:
                if args.only and name not in args.only:
                    continue
                path = make_input(work, input_name)
                base = ['-object-cache-dir=' + cache]
                run(build, cmd, base + ['-thread-num=1'], path)      # compile into the cache
                reference, values = None, []
                for n in counts:
                    times, digests = [], set()
                    for _ in range(args.reps):
                        seconds, digest = run(build, cmd, base + ['-thread-num=%d' % n], path)
                        times.append(seconds)
                        digests.add(digest)
                    if reference is None:
                        reference = next(iter(digests))
                    same = digests == {reference}
                    differs |= not same
                    values.append('%.2f%s' % (statistics.median(times), '' if same else ' (output differs)'))
                    print('%s, %d threads: %s s' % (name, n, values[-1]), file=sys.stderr, flush=True)
                rows.append(('%s (%d MB)' % (name, os.path.getsize(path) // MB), values))
            table('Running (-thread-num), warm, median of %d, s:' % args.reps, counts, rows)

        if args.mode in ('compile', 'both'):
            rows = []
            path = os.path.join(work, 'one.txt')
            with open(path, 'w', encoding='utf-8') as f:
                f.write(ONE_LINE)
            for name, cmd in COMPILE:
                if args.only and name not in args.only:
                    continue
                reference, values = None, []
                for n in counts:
                    cache = os.path.join(work, 'cold')
                    shutil.rmtree(cache, ignore_errors=True)
                    seconds, digest = run(build, cmd, ['-object-cache-dir=' + cache, '-thread-num=1',
                                                       '--compile-threads=%d' % n], path)
                    shutil.rmtree(cache, ignore_errors=True)
                    if reference is None:
                        reference = digest
                    same = digest == reference
                    differs |= not same
                    values.append('%.2f%s' % (seconds, '' if same else ' (output differs)'))
                    print('%s, %d compile threads: %s s' % (name, n, values[-1]), file=sys.stderr, flush=True)
                rows.append((name, values))
            table('Compiling (--compile-threads), cold, one run, s:', counts, rows)
    finally:
        if not args.work:
            shutil.rmtree(work, ignore_errors=True)
    return 1 if differs else 0


if __name__ == '__main__':
    sys.exit(main())
