#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

#  xlit_config_survey.py: xlit over every CLDR transform in several
#  configurations of its own (no ICU), measured as xlit_survey.py run measures
#  xlit (its helpers are in xlit_survey_lib.py), on the same 20 MB inputs
#  (--inputs, default QA/xlit/TestData/inputs.json).  The configurations
#  (CONFIGS): inline and nested (--nested-transforms, doc/nested-transforms-plan.md),
#  each in UTF-8 mode (the default) and Unicode mode (--utf8-mode=0).
#
#  xlit_config_survey.py run --out <dir> [--only NAME ...] [--configs C ...] [--threads 1 4]
#      Timed.  For each transform xlit lists, and each configuration:
#        cold    xlit on the first line of the input, with an empty object
#                cache of its own (--compile-threads=0, -thread-num=4);
#        warm    the same again, the kernels now cached;
#        run_1t  xlit -thread-num=1 on the input less the warm time of
#                -thread-num=1 (best of two when under 10 s);
#        run_4t  the same with -thread-num=4.
#      (--threads: the thread counts of the run times, by default 1 and 4.)
#      With --cache DIR, the object cache DIR (e.g. ~/.parabix/objcache), never
#      cleared or removed: no cold time; a first run, not timed, compiles what
#      the cache lacks, then the warm and run times.
#      Every output (both runs of best of two) is checked against the first
#      output measured (utf8-inline, 1 thread by default): one that differs is kept
#      in <dir>/mismatches as <name>.<config>.t<threads>.run<N>.out, and the
#      reference as <name>.ref.out.  With nested configurations, the transforms
#      nested and those applied inline are recorded (--nested-transforms-trace,
#      on the first line).  Transforms xlit does not implement are skipped.
#      Results are appended to <dir>/results.jsonl; an interrupted run
#      resumes from there.  Run it alone (timed).
#  xlit_config_survey.py report --out <dir> --csv PATH
#      The spreadsheet, one transform per row: for each configuration its
#      cold, warm, 1T and 4T times (those measured) and its output against utf8-inline; the
#      plan's mode, the transforms nested.  PATH less .csv + '-summary.txt':
#      the distribution of each measurement (median, 90th percentile, maximum)
#      and the geometric means of the ratios of each configuration to
#      utf8-inline.

import argparse
import csv
import json
import os
import shutil
import statistics
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xlit_survey_lib import (ROOT, INPUTS, geomean, last_line, list_transforms, load_inputs,  # noqa: E402
                             load_jsonl, measure, plan_mode, plan_text, timed)

COMPILE_THREADS = '--compile-threads=0'
CONFIGS = [('utf8-inline', []),
           ('utf8-nested', ['--nested-transforms']),
           ('unicode-inline', ['--utf8-mode=0']),
           ('unicode-nested', ['--utf8-mode=0', '--nested-transforms'])]


def survey_config(args, name, cargs, corpus, line, scratch, ref, keep):
    own = args.cache is None
    cache = os.path.join(scratch, 'cache') if own else args.cache
    if own:
        shutil.rmtree(cache, ignore_errors=True)
        os.makedirs(cache)
    x = {}
    try:
        base = [args.xlit, '-object-cache-dir=' + cache, COMPILE_THREADS] + cargs
        rc, text = plan_text(args.xlit, name, cargs)
        x['mode'] = plan_mode(text) if rc == 0 else ''
        cold, rc, err = timed(base + ['-thread-num=4', name, line], args.compile_timeout)
        if rc != 0:
            x['error'] = 'compilation %s: %s' % (rc, last_line(err))
            return x
        if own:
            x['cold'] = cold
        x['warm'], _, _ = timed(base + ['-thread-num=4', name, line], args.compile_timeout)
        if '--nested-transforms' in cargs:
            r = subprocess.run(base + ['-thread-num=1', '--nested-transforms-trace', name, line],
                               capture_output=True, timeout=args.compile_timeout)
            trace = [l[len('nested transforms: '):] for l in r.stderr.decode('utf-8', 'replace').splitlines()
                     if l.startswith('nested transforms: ')]
            x['nested'] = sorted(set(l.split(':')[0] for l in trace if ': nested' in l))
            x['inline'] = sorted(set(l for l in trace if ': inline' in l))
        for threads in args.threads:
            cmd = base + ['-thread-num=%d' % threads, name]
            # (Compiles what -thread-num=1 needs beyond -thread-num=4, then the warm time.)
            timed(cmd + [line], args.compile_timeout)
            w, _, _ = timed(cmd + [line], args.compile_timeout)
            m = measure(cmd + [corpus], args.run_timeout, scratch, best_of_two=True, ref=ref.get('sha'),
                        keep='%s.t%d' % (keep, threads), hold=ref.get('hold') if 'sha' not in ref else None)
            if 'time' in m:
                m['warm'] = w
                m['run'] = max(m['time'] - w, 0.0)
                if 'sha' not in ref:
                    ref['sha'] = m['sha']
            x['t%d' % threads] = m
    finally:
        if own:
            shutil.rmtree(cache, ignore_errors=True)
    return x


def run(args):
    entries = list_transforms(args.xlit)
    inputs = load_inputs(args.inputs)
    path = os.path.join(args.out, 'results.jsonl')
    done = {r['name'] for r in load_jsonl(path)}
    scratch = os.path.join(args.out, 'scratch')
    os.makedirs(scratch, exist_ok=True)
    configs = [c for c in CONFIGS if not args.configs or c[0] in args.configs]
    names = args.only or list(entries)
    for i, name in enumerate(names):
        if name in done:
            continue
        if name not in inputs:
            print('%s: no input in %s; skipped' % (name, args.inputs), file=sys.stderr, flush=True)
            continue
        inp = inputs[name]
        corpus = inp['path']
        r = dict(name=name, input=inp['desc'], path=corpus, bytes_in=os.path.getsize(corpus))
        rc, _ = plan_text(args.xlit, name)
        if rc != 0:
            r['skipped'] = 'not implemented by xlit'
        else:
            keep = os.path.join(args.out, 'mismatches', name.replace('/', '_'))
            hold = os.path.join(scratch, 'output-ref')
            ref = dict(hold=hold)
            r['configs'] = {}
            for cname, cargs in configs:
                r['configs'][cname] = survey_config(args, name, cargs, corpus, corpus + '.line', scratch, ref,
                                                    keep + '.' + cname)
            differs = any(m.get('differ') for x in r['configs'].values() for m in (x.get('t1') or {}, x.get('t4') or {}))
            if differs and os.path.exists(hold):
                shutil.move(hold, keep + '.ref.out')
            if os.path.exists(hold):
                os.remove(hold)
        r['when'] = time.strftime('%Y-%m-%d %H:%M:%S')
        with open(path, 'a') as f:
            f.write(json.dumps(r, ensure_ascii=False) + '\n')
        if 'skipped' in r:
            print('[%d/%d] %s skipped' % (i + 1, len(names), name), flush=True)
            continue
        cells = []
        for cname, x in r['configs'].items():
            if 'error' in x:
                cells.append('%s=%s' % (cname, x['error']))
                continue
            t1, t4 = x.get('t1') or {}, x.get('t4') or {}
            same = '' if not (t1.get('differ') or t4.get('differ')) else ' DIFFERS'
            cells.append('%s=%s/%.3f/%s/%s%s' % (cname, fmt(x.get('cold')), x['warm'], fmt(t1.get('run'), t1.get('error')),
                                                    fmt(t4.get('run'), t4.get('error')), same))
        print('[%d/%d] %s %s' % (i + 1, len(names), name, ' '.join(cells)), flush=True)


def fmt(v, err=None):
    return '%.3f' % v if v is not None else (err or '')


def output_code(x):
    if 'error' in x:
        return 'error'
    codes = []
    for t in ('t1', 't4'):
        m = x.get(t) or {}
        if 'error' in m:
            codes.append('%s error' % t.upper())
        elif m.get('differ'):
            codes.append('%s differs' % t.upper())
    return ', '.join(codes) or 'identical'


def report(args):
    rows = [r for r in load_jsonl(os.path.join(args.out, 'results.jsonl')) if 'skipped' not in r]
    names = [c[0] for c in CONFIGS if any(c[0] in r['configs'] for r in rows)]
    # (The thread counts measured, see run --threads.)
    tks = [t for t in ('t1', 't4') if any(t in x for r in rows for x in r['configs'].values())]
    tlabel = {'t1': '1T', 't4': '4T'}
    # (Cold times, unless measured with run --cache.)
    hot = [k for k in ('cold', 'warm') if any(k in x for r in rows for x in r['configs'].values())]
    header = ['transform', 'data file', 'input MB', 'mode (UTF-8)']
    for c in names:
        header += ['%s %s s' % (c, k) for k in hot] + ['%s run s (%s)' % (c, tlabel[t]) for t in tks]
    header += ['%s vs utf8-inline' % c for c in names[1:]]
    header += ['nested transforms', 'applied inline']
    with open(args.csv, 'w', newline='', encoding='utf-8') as f:
        w = csv.writer(f)
        w.writerow(header)
        for r in sorted(rows, key=lambda r: r['name'].lower()):
            cs = r['configs']
            row = [r['name'], os.path.basename(r['path']), '%.1f' % (r['bytes_in'] / 1e6),
                   (cs.get('utf8-inline') or {}).get('mode', '')]
            for c in names:
                x = cs.get(c) or {}
                row += [fmt(x.get(k), x.get('error') if k == hot[0] else None) for k in hot]
                row += [fmt((x.get(t) or {}).get('run'), (x.get(t) or {}).get('error')) for t in tks]
            row += [output_code(cs.get(c) or {'error': 'not run'}) for c in names[1:]]
            nested = sorted(set(n for c in names for n in (cs.get(c) or {}).get('nested', [])))
            inline = sorted(set(n for c in names for n in (cs.get(c) or {}).get('inline', [])))
            row += ['; '.join(nested), '; '.join(inline)]
            w.writerow(row)
    lines = ['%d transforms; configurations: %s' % (len(rows), ', '.join(names)), '']

    def stats(label, v, digits):
        v = sorted(x for x in v if x is not None)
        if v:
            lines.append('  %-10s median %.*f  90%% %.*f  max %.*f  (%d transforms)' % (
                label, digits, v[len(v) // 2], digits, v[int(len(v) * .9)], digits, v[-1], len(v)))

    def val(r, c, k):
        x = r['configs'].get(c) or {}
        if k in ('cold', 'warm'):
            return x.get(k)
        return (x.get(k) or {}).get('run')
    for c in names:
        lines.append(c + ':')
        for k, d in [(k, 2 if k == 'cold' else 3) for k in hot] + [(t, 3) for t in tks]:
            stats({'t1': 'run 1T', 't4': 'run 4T'}.get(k, k), [val(r, c, k) for r in rows], d)
        bad = [r['name'] for r in rows if output_code(r['configs'].get(c) or {'error': 1}) != 'identical']
        if c != names[0]:
            lines.append('  output against utf8-inline: %d identical, %d not%s' % (
                len(rows) - len(bad), len(bad), (': ' + ', '.join(bad[:20])) if bad else ''))
    lines += ['', 'Geometric mean of the ratio to utf8-inline (transforms with both; run times over 0.01 s):']
    for c in names[1:]:
        cells = []
        for k, label in [(k, k) for k in hot] + [(t, tlabel[t]) for t in tks]:
            ratios = [val(r, c, k) / val(r, names[0], k) for r in rows
                      if val(r, c, k) is not None and val(r, names[0], k) is not None
                      and (k in ('cold', 'warm') or min(val(r, c, k), val(r, names[0], k)) > 0.01)]
            cells.append('%s %.2f (%d)' % (label, geomean(ratios), len(ratios)) if ratios else '%s -' % label)
        lines.append('  %-15s %s' % (c, '  '.join(cells)))
    nested_rows = [r for r in rows if any((r['configs'].get(c) or {}).get('nested') for c in names)]
    lines += ['', 'Transforms with at least one nested transform: %d' % len(nested_rows)]
    for c in names[1:]:
        if 'nested' not in c:
            continue
        base = c.replace('nested', 'inline')
        cells = []
        for k, label in [(k, k) for k in hot] + [(t, tlabel[t]) for t in tks]:
            ratios = [val(r, c, k) / val(r, base, k) for r in nested_rows
                      if val(r, c, k) is not None and val(r, base, k) is not None
                      and (k in ('cold', 'warm') or min(val(r, c, k), val(r, base, k)) > 0.01)]
            cells.append('%s %.2f (%d)' % (label, geomean(ratios), len(ratios)) if ratios else '%s -' % label)
        lines.append('  %s / %s, geometric mean: %s' % (c, base, '  '.join(cells)))
    summary = os.path.splitext(args.csv)[0] + '-summary.txt'
    with open(summary, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    print('%d transforms written to %s; summary in %s' % (len(rows), args.csv, summary))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('command', choices=['run', 'report'])
    ap.add_argument('--xlit', default=os.path.join(ROOT, 'build23/bin/xlit'))
    ap.add_argument('--inputs', default=INPUTS)
    ap.add_argument('--out', required=True)
    ap.add_argument('--only', nargs='+')
    ap.add_argument('--configs', nargs='+', choices=[c[0] for c in CONFIGS])
    ap.add_argument('--compile-timeout', type=int, default=900)
    ap.add_argument('--run-timeout', type=int, default=300)
    ap.add_argument('--threads', nargs='+', type=int, choices=[1, 4], default=[1, 4])
    ap.add_argument('--cache', help='an object cache to use and keep (no cold times)')
    ap.add_argument('--csv')
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    if args.command == 'report' and not args.csv:
        sys.exit('report: --csv PATH')
    {'run': run, 'report': report}[args.command](args)


if __name__ == '__main__':
    main()
