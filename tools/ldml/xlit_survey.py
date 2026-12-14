#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

#  xlit_survey.py: xlit over every CLDR transform: its plans, compile and run
#  times, and its outputs compared with those of uconv, ICU4C and ICU4J
#  (doc/xlit-ICU-comparison.md).  What it shares with icu4j_compare.py is in
#  xlit_survey_lib.py.
#
#  ICU4C and ICU4J apply the CLDR rules of the source tree with ICU4CRun.cpp
#  and ICU4JRun.java (the same commands: the transforms the rules invoke
#  registered from their rules first, then the transform made from its rules,
#  or a built-in by its name).  ICU4CRun is compiled when first needed against
#  the ICU of --icu4c-prefix (default ~/icu-79.1/install), with --cxx; ICU4JRun
#  with --javac, against --icu4j-jar; both into <dir>/classes.
#
#  The runs of uconv, ICU4C and ICU4J (their times and output digests) are
#  cached by transform and input in QA/xlit/TestOutput (--cache-dir), a
#  directory per tool and version (uconv-79.1+ICU-22413, ICU4C-79.1,
#  ICU4J-79.1, ...: the versions of --uconv with --uconv-tag, of the ICU of
#  ICU4CRun and of --icu4j-jar; see icu_run_cache.py): each command takes them
#  from there when there, and runs them (recording the result) only when not.
#  The time reported for them is the least time cached.
#
#  xlit_survey.py run --out <dir> [--only NAME ...] [--icu-whole-text]
#      Timed.  For each transform xlit lists (--list-transforms), on its 20 MB
#      input of the perf survey (--inputs, default
#      QA/xlit/TestData/inputs.json, made by QA/xlit/TestData/xlit_corpora.py):
#        uconv     uconv -x <name> (UTF-8 in and out, uconv's default encoding on
#                  macOS and in UTF-8 locales; the first of the transform's names that
#                  uconv knows: ICU's own data for it), wall time;
#        icu       ICU4C (ICU4CRun) applying the CLDR rules of the source tree
#                  to each line (a text of its own), wall time; with
#                  --icu-whole-text, to the whole 20 MB text as one string
#                  (minutes for some transforms, past --icu-timeout for
#                  Any-Hex/*, Any-Name and Name-Any);
#        icu4j     ICU4J (ICU4JRun) applying the same rules to each line, one
#                  JVM, wall time;
#        cold      xlit on the first line of the input, with an empty object
#                  cache of its own (--compile-threads=0, automatic, and
#                  -thread-num=4);
#        warm      the same again, the kernels now cached;
#        run_1t    xlit -thread-num=1 on the input less the warm time of
#                  -thread-num=1 (best of two when under 10 s);
#        run_4t    the same with -thread-num=4.
#      Transforms xlit does not implement (Any-BreakInternal: xlit --plan says
#      ICU applies it) are skipped.  The outputs are recorded by SHA-256.
#      Each result records the digest of the transform's xlit --plan (its text
#      kept in <dir>/plans/<name>.txt, '/' as '%'), and its mode.
#      Each output of run_1t and run_4t (both runs, for best of two) is checked
#      against the first output of run_1t: one that differs is kept in
#      <dir>/mismatches as <name>.t<threads>.run<N>.out, with that 1-thread
#      output as <name>.t1.ref.out ('/' of the name as '_'), and listed in the
#      result's "differ"; the report's "xlit 1T vs 4T" is then "differ".
#      The object cache is emptied before and deleted after each transform.
#      Results are appended to <dir>/results.jsonl as each transform is done;
#      a run interrupted resumes from there (the transform that was
#      interrupted is surveyed again).
#      Options of run (with or without --pass):
#        --kernel-counts         record the kernels of each transform
#                                (xlit --kernel-counts);
#        --update-changed-plans  survey again only the transforms whose plan
#                                digest is not that of the result (and the
#                                transforms without a result), replacing
#                                their results; a result without a digest
#                                whose plan return code and mode are those of
#                                the plan now gets the digest, unsurveyed;
#        --reference-args ARGS   also the output of xlit with ARGS added
#                                (untimed, -thread-num=1, in an object cache
#                                of its own), recorded as xlit.reference with
#                                "same": whether it is the output of the runs
#                                (e.g. --reference-args=--utf8-mode=0: the
#                                features of a change turned off).
#  xlit_survey.py run --out <dir> --pass N [--only NAME ...]
#      Timed: one pass of the measurements of a comparison of xlit with uconv
#      (doc/xlit-ICU-comparison.md), into <dir>/pass<N>.jsonl (resumed the
#      same way).  For each transform, back to back: uconv run again whatever
#      is cached (its time added to the cache's), then xlit: in pass 1 only,
#      cold (as above, in an emptied object cache of its own); then in the
#      default object cache, an untimed run on the first line with each of
#      -thread-num=1 and 4 (compiling what the cache lacks), warm, and one run
#      each of -thread-num=1 and 4 (no best of two; the 4-thread output checked
#      against the 1-thread one as above).  ICU4C and ICU4J are not
#      run (compare makes them, untimed, where it needs them).  Passes made at
#      different times are combined by compare and report: the least time of
#      each measurement over the passes, and an output that differs between
#      passes reported.
#  xlit_survey.py update --out <dir> --only NAME ... [--tools T ...] [--icu-whole-text]
#      Timed: runs again, whatever is cached, the uconv, icu (as run makes it)
#      and icu4j measurements of the transforms named on their inputs of
#      --inputs, and every other run cached for them whose input file is still
#      there unchanged (the variants of compare among them, now timed); --tools
#      limits this to some of uconv, icu4c, icu4j.  A run giving the output
#      cached keeps the least time; one giving another output replaces it
#      (reported).  For use after a change to the rules or to ICU.
#  xlit_survey.py fill-icu4j --out <dir>
#      Timed: the icu4j measurement of the results made without it (into
#      <dir>/icu4j.jsonl; resumes the same way).
#  xlit_survey.py compare --out <dir>
#      Not timed, single-threaded by default (xlit -thread-num=1
#      --compile-threads=1, in the default object cache; the JVM with one
#      processor), so it can run in the background; --compare-threads N for
#      xlit -thread-num=N (--compile-threads=0, automatic) and the JVM on all
#      processors, when it runs alone: for each transform whose
#      outputs differ, the outputs of the variants that explain the
#      difference (see Codes), tried in order until one makes the two
#      outputs match (cached, untimed, as the runs of uconv and the ICUs), and for a difference none explains, the number of
#      lines that differ and the first of them.  Into <dir>/compare.jsonl,
#      rewritten after each transform; resumes from there.
#  xlit_survey.py prefill --out <dir> --from <earlier dir> [--stop-at HH:MM]
#      Not timed, single-threaded (as compare): makes ahead of compare, in the
#      cache, the runs compare will likely need: ICU4J on each line for each
#      transform surveyed in <earlier dir>, then the variants of ICU4J that
#      the compare of <earlier dir> made (icu4j-pieces, icu4j-data,
#      icu4j-data-pieces; with --uconv-tag, their paragraphs form).  Starts no
#      run after --stop-at (e.g. before a timed run is due).
#  xlit_survey.py report --out <dir> [--csv PATH] [--doc PATH]
#      The distribution of xlit's times (median, 90th percentile, maximum:
#      cold, warm, the runs of 1 and 4 threads; kernels where recorded).  With
#      --csv, the spreadsheet, one transform per row, and PATH less .csv +
#      '-codes.txt', the legend of the codes.  With --doc, the generated parts
#      of doc/xlit-ICU-comparison.md written into PATH, each between
#      <!-- comparison:NAME --> and <!-- /comparison:NAME -->: summary (the
#      passes and the speedups by mode), correctness (the transforms by the
#      cause of their differences from uconv) and table (one row per
#      transform).
#
#  run, update and fill-icu4j measure times: run them one at a time, with nothing else
#  running (they refuse to start while compare runs).
#
#  Codes.  A comparison of two outputs A vs B is "identical", or the
#  adjustment that makes them match:
#      eq--lines        xlit with --lines (each line a text of its own, as
#                         the ICU outputs are made) instead of on the whole text;
#      eq-icu4j             ICU4J instead of ICU4C;
#      uconv=pieces       uconv is ICU applied to the pieces uconv cuts the text
#                         into (its line feeds included; doc/ICU-uconv-CLDR-issues.md,
#                         "uconv"), ICU4J standing for ICU;
#      uconv=data         uconv is ICU's own data for the transform (ICU4J's
#                         getInstance of the uconv ID) on each line, not the
#                         rules of the source tree;
#      uconv=data+pieces  both;
#      uconv=paragraphs   with --uconv-tag (a uconv with the fix of
#                         ICU-22413) in place of uconv=pieces: uconv is ICU
#                         applied to the pieces that uconv cuts the text into,
#                         each ending after a paragraph end (CR, LF, CR LF,
#                         U+0085, U+2028, U+2029) included;
#      uconv=data+paragraphs  with --uconv-tag, in place of uconv=data+pieces;
#  several joined by ', ' when all are needed, and for xlit vs uconv, the codes
#  of xlit vs ICU4C and uconv vs ICU4C joined by '; ' where these explain it.
#  Otherwise "differ (N lines, first line L)" (the lines of the outputs closest
#  to each other: xlit --lines for xlit), or "differ" before compare has run.
#  A difference that an issue of doc/ICU-uconv-CLDR-issues.md accounts for, in
#  the transform or in one its rules invoke (by xlit --plan), is followed by
#  '#' and the issue's code (see ISSUES).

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
from icu_run_cache import (RunCache, CACHE_DIR, TOOLS, digest, input_digest,  # noqa: E402
                           uconv_version, icu4c_version, icu4j_version)
from xlit_survey_lib import (ROOT, INPUTS, ICURunners, build_icu4c_runner, combine_passes,  # noqa: E402
                             geomean, kernel_count, last_line, list_transforms, load_inputs, load_jsonl,
                             measure, pass_files, plan_digest, plan_mode, plan_text, save_plan, surveyed,
                             timed, write_jsonl)

#  The compile threads of xlit's timed runs: automatic, the usable CPUs at most 8
#  (doc/command-line-options.md §2.5).  (Surveys before 2026-12-14 used 3.)
COMPILE_THREADS = '--compile-threads=0'

ISSUES_DOC = os.path.join(ROOT, 'doc', 'ICU-uconv-CLDR-issues.md')
#  The issues of ISSUES_DOC that make ICU differ from the rules: the start of
#  its item, the transforms it names, and the implementations it affects (the
#  transforms invoking these are affected too).
ISSUES = {
    'icu-filter-carry': dict(label='the filter of a `::` transform also applies to the `::` transforms after it',
        heading='The filter of a `::` transform also applies to the `::` transforms',
                             names=['Han-Latin/Names', 'Hani-Latn', 'Hant-Latn', 'Han-Spacedhan', 'Jpan-Latn'],
                             impl={'icu4c', 'icu4j', 'uconv'}),
    'icu-backward-order': dict(label='backward order of `::` transforms',
        heading='In the backward direction, ICU puts a `::` transform',
                               names=['Spacedhan-Han', 'Bopo-Latn'], impl={'icu4c', 'icu4j', 'uconv'}),
    'icu4c-global-filter': dict(label='ICU4C ignores the global filter of a single rule set',
        heading='ICU4C ignores a global filter when the rules make a single rule set',
                                names=['Latn-Ethi/SERA'], impl={'icu4c', 'uconv'}),
    'icu-title': dict(label='Any-Title not at word boundaries',
        heading='Any-Title is not applied at word boundaries',
                      names=['Any-Title', 'nl-Title'], impl={'icu4c', 'icu4j', 'uconv'}),
    'icu-name-labels': dict(label="two of Any-Name's code point labels",
        heading='ICU writes two of the code point labels of Any-Name differently from the Unicode Standard',
                            names=['Any-Name'], impl={'icu4c', 'icu4j', 'uconv'}),
    'icu-surrogate-pair-skip': dict(label='an escape after a surrogate pair skipped',
        heading='After an escape that completes a surrogate pair, ICU skips the next escape',
                                    names=['Hex-Any/Java', 'Hex-Any/C', 'Hex-Any'], impl={'icu4c', 'icu4j', 'uconv'}),
    'icu4c-clone-segments': dict(label="ICU4C's copies of transliterators keep stale segment positions",
        heading='In ICU4C, a copy of a transliterator made from rules keeps stale segment positions',
                                 names=['Kana-Latn'], impl={'icu4c'}),
    'icu-thai-segmentation': dict(label='ICU4J segments Thai text differently',
        heading='ICU4J and ICU4C segment Thai text differently',
                                  names=['Thai-Latn'], impl={'icu4j'}),
}
#  The comparisons of the report: (column, left, right).
PAIRS = [('xlit vs ICU4C', 'xlit', 'icu4c'), ('xlit vs ICU4J', 'xlit', 'icu4j'), ('xlit vs uconv', 'xlit', 'uconv'),
         ('ICU4J vs ICU4C', 'icu4j', 'icu4c'), ('uconv vs ICU4C', 'uconv', 'icu4c')]


def uconv_id(uconv, names, line_file):
    for n in names:
        r = subprocess.run([uconv, '-x', n, line_file],
                           capture_output=True, timeout=60)
        if r.returncode == 0:
            return n
    return None


#  The lock of a running compare: timed commands do not start while it runs.
def compare_running(args):
    path = os.path.join(args.out, 'compare.lock')
    if not os.path.exists(path):
        return None
    try:
        pid = int(open(path).read().strip())
        os.kill(pid, 0)
        return pid
    except (ValueError, ProcessLookupError, PermissionError):
        return None


#  The ICU runners of a command, made when first needed.
def runners_of(args):
    if getattr(args, 'runners', None) is None:
        args.runners = ICURunners(args)
    return args.runners


#  The arguments of the runs of ICU4C (see icu_run_cache.py), and ICU4CRun's
#  mode.
def icu4c_args(lines):
    return ['--lines'] if lines else []


def icu4c_mode(targs):
    return 'lines' if '--lines' in targs else 'text'


#  The run of uconv, ICU4C or ICU4J for an output of compare (a variant, see
#  Outputs): (tool, args), or None for a variant needing a uconv ID there is not.
#  The pieces of uconv are cut at paragraph ends where it has the fix of
#  ICU-22413 (fixed: --uconv-tag given), else as uconv 79.1 and earlier cut them.
def variant_run(variant, uid, fixed=False):
    pieces = 'paragraphs' if fixed else 'pieces'
    runs = {'icu4c': ('icu4c', ['--lines']), 'icu4j': ('icu4j', ['lines']), 'icu4j-pieces': ('icu4j', [pieces])}
    if uid is not None:
        runs.update({'uconv': ('uconv', ['-x', uid]), 'icu4j-data': ('icu4j', ['lines', 'data=' + uid]),
                     'icu4j-data-pieces': ('icu4j', [pieces, 'data=' + uid])})
    return runs.get(variant)


#  A run of uconv, ICU4C (ICU4CRun) or ICU4J (ICU4JRun; single: on one
#  processor): its time, output digest and size, or the error; the output kept
#  at keep, else removed.
def run_tool(args, name, tool, targs, corpus, scratch, timeout, single=False, keep=None):
    out = keep or os.path.join(scratch, 'output')
    if tool in ('icu4c', 'icu4j'):
        runners = runners_of(args)
        if tool == 'icu4c':
            cmds = runners.commands(name, corpus, out, icu4c_mode(targs))
        else:
            by_name = targs[1][len('data='):] if len(targs) > 1 else None
            cmds = runners.commands(name, corpus, out, targs[0], by_name)
        t, err = runners.run(tool, cmds, out, scratch, timeout, single)
    else:
        cmd = [args.uconv] + targs + [corpus]   # (UTF-8 in and out: uconv's default here)
        t, rc, e = timed(cmd, timeout, out)
        err = None if rc == 0 else ('timeout > %d s' % timeout if rc == 'timeout' else '%s: %s' % (rc, last_line(e)))
    if err:
        if os.path.exists(out):
            os.remove(out)
        return {'error': err}
    m = {'time': t}
    m['sha'], m['bytes'] = digest(out)
    if keep is None:
        os.remove(out)
    return m


#  A run as run_tool makes it, taken from the cache when there (unless its
#  output is to be kept) and recorded there when not: the measurement with the
#  least time cached ('cached' if taken from the cache).  timed: the run is
#  timed (its time counts; a cached run without a time does not do).
def cached_run(args, name, tool, targs, corpus, scratch, timeout, timed_run=True, single=False, keep=None):
    if keep is None:
        m = args.cache.lookup(name, tool, targs, corpus, timed_run, timeout)
        if m is not None:
            return m
    m = run_tool(args, name, tool, targs, corpus, scratch, timeout, single, keep)
    program = {'uconv': args.uconv, 'icu4c': args.icu4c_runner, 'icu4j': args.icu4j_jar}[tool]
    return args.cache.record(name, tool, targs, corpus, m, timed_run, program, timeout)


#  The uconv ID of a transform, from the cache or found (and cached).
def cached_uconv_id(args, name, names, line_file):
    known, uid = args.cache.uconv_id(name)
    if not known:
        uid = uconv_id(args.uconv, names, line_file)
        args.cache.set_uconv_id(name, uid)
    return uid


def measure_icu4j(args, name, corpus, scratch):
    return cached_run(args, name, 'icu4j', ['lines'], corpus, scratch, args.icu_timeout)


#  The survey of a transform (with its xlit --plan, if already made).
def survey_one(args, name, entry, inp, scratch, plan=None):
    passing = args.pass_number is not None
    corpus = inp['path']
    line = corpus + '.line'
    r = dict(name=name, input=inp['desc'], path=corpus, bytes_in=os.path.getsize(corpus))
    rc, text = plan if plan is not None else plan_text(args.xlit, name)
    save_plan(args.out, name, text)
    r['plan_rc'] = rc
    r['plan_digest'] = plan_digest(text)
    r['mode'] = plan_mode(text)
    if args.kernel_counts:
        r['kernels'] = kernel_count(args.xlit, name)
    if rc != 0:
        r['skipped'] = 'not implemented by xlit'
        return r
    #  uconv
    uid = cached_uconv_id(args, name, [name] + entry['aliases'], line)
    r['uconv_id'] = uid
    if uid is None:
        r['uconv'] = {'error': 'unknown to uconv'}
    elif passing:
        #  This pass's time (the cache keeps the least).
        m = run_tool(args, name, 'uconv', ['-x', uid], corpus, scratch, args.icu_timeout)
        args.cache.record(name, 'uconv', ['-x', uid], corpus, m, True, args.uconv, args.icu_timeout)
        r['uconv'] = m
    else:
        r['uconv'] = cached_run(args, name, 'uconv', ['-x', uid], corpus, scratch, args.icu_timeout)
    if not passing:
        #  ICU4C through xlit, and ICU4J
        r['icu'] = cached_run(args, name, 'icu4c', icu4c_args(args.icu_lines), corpus, scratch, args.icu_timeout)
        r['icu4j'] = measure_icu4j(args, name, corpus, scratch)
    #  xlit: the cold run in an object cache of its own (emptied); in a pass, the
    #  cold run only in pass 1, and the other runs in the default object cache,
    #  after an untimed run of each thread count compiling what it lacks.
    cache = os.path.join(scratch, 'cache')
    shutil.rmtree(cache, ignore_errors=True)
    os.makedirs(cache)
    cold = not passing or args.pass_number == 1
    #  The 1-thread output, held until the 4-thread runs are checked against it.
    ref_out = os.path.join(scratch, 'output-1t')
    keep = os.path.join(args.out, 'mismatches', name.replace('/', '_'))
    try:
        own = [args.xlit, '-object-cache-dir=' + cache]
        base = [args.xlit] if passing else own
        comp = base + [COMPILE_THREADS, '-thread-num=4', name]
        x = {}
        rc = 0
        if cold:
            x['cold'], rc, err = timed(own + [COMPILE_THREADS, '-thread-num=4', name, line],
                                       args.compile_timeout)
        if rc == 0 and passing:
            for threads in (1, 4):
                _, rc, err = timed(base + [COMPILE_THREADS, '-thread-num=%d' % threads, name, line],
                                   args.compile_timeout)
                if rc != 0:
                    break
        if rc != 0:
            x['error'] = 'compilation %s: %s' % (rc, last_line(err))
        else:
            x['warm'], _, _ = timed(comp + [line], args.compile_timeout)
            for threads in (1, 4):
                cmd = base + [COMPILE_THREADS, '-thread-num=%d' % threads, name]
                w, _, _ = timed(cmd + [line], args.compile_timeout)
                ref = x['t1'].get('sha') if threads == 4 else None
                m = measure(cmd + [corpus], args.run_timeout, scratch, best_of_two=not passing, ref=ref,
                            keep='%s.t%d' % (keep, threads), hold=ref_out if threads == 1 else None)
                if 'time' in m:
                    m['warm'] = w
                    m['run'] = max(m['time'] - w, 0.0)
                x['t%d' % threads] = m
            if any(x[t].get('differ') for t in ('t1', 't4')) and os.path.exists(ref_out):
                shutil.move(ref_out, keep + '.t1.ref.out')
            if args.reference_args and 'sha' in x['t1']:
                x['reference'] = reference_run(args, name, corpus, scratch, x['t1']['sha'])
        r['xlit'] = x
    finally:
        shutil.rmtree(cache, ignore_errors=True)
        if os.path.exists(ref_out):
            os.remove(ref_out)
    return r


#  With --reference-args: the output of xlit with these arguments added (in an
#  object cache of its own, untimed, -thread-num=1), its digest and whether it
#  is the output of the survey's runs (sha).
def reference_run(args, name, corpus, scratch, sha):
    cache = os.path.join(scratch, 'refcache')
    shutil.rmtree(cache, ignore_errors=True)
    os.makedirs(cache)
    try:
        cmd = ([args.xlit, '-object-cache-dir=' + cache, COMPILE_THREADS, '-thread-num=1']
               + args.reference_args.split() + [name, corpus])
        m = measure(cmd, args.compile_timeout + args.run_timeout, scratch)
    finally:
        shutil.rmtree(cache, ignore_errors=True)
    m.pop('time', None)
    if 'sha' in m:
        m['same'] = m['sha'] == sha
    return m


def refuse_if_comparing(args):
    pid = compare_running(args)
    if pid is not None:
        sys.exit('compare is running (pid %d): timed commands would share the processor with it' % pid)


def run(args):
    refuse_if_comparing(args)
    entries = list_transforms(args.xlit)
    inputs = load_inputs(args.inputs)
    path = os.path.join(args.out, 'results.jsonl' if args.pass_number is None else 'pass%d.jsonl' % args.pass_number)
    rows = load_jsonl(path)
    index = {r['name']: i for i, r in enumerate(rows)}
    scratch = os.path.join(args.out, 'scratch')
    os.makedirs(scratch, exist_ok=True)
    names = args.only or list(entries)
    counts = dict(unchanged=0, recorded=0, changed=0, new=0)
    for i, name in enumerate(names):
        if name in index and not args.update_changed_plans:
            continue
        if name not in inputs:
            print('%s: no input in %s; skipped' % (name, args.inputs), file=sys.stderr, flush=True)
            continue
        plan = None
        if args.update_changed_plans:
            #  Only the transforms whose plan changed, and new ones.
            plan = plan_text(args.xlit, name)
            old = rows[index[name]] if name in index else None
            if old is not None:
                if old.get('plan_digest') == plan_digest(plan[1]):
                    counts['unchanged'] += 1
                    continue
                if 'plan_digest' not in old and (old['plan_rc'], old.get('mode')) == (plan[0], plan_mode(plan[1])):
                    #  (A result from before the digests: its digest recorded.)
                    old['plan_digest'] = plan_digest(plan[1])
                    save_plan(args.out, name, plan[1])
                    write_jsonl(path, rows)
                    counts['recorded'] += 1
                    continue
                print('%s: plan changed' % name, flush=True)
        r = survey_one(args, name, entries[name], inputs[name], scratch, plan)
        r['when'] = time.strftime('%Y-%m-%d %H:%M:%S')
        if name in index:
            rows[index[name]] = r
            write_jsonl(path, rows)
            counts['changed'] += 1
        else:
            index[name] = len(rows)
            rows.append(r)
            with open(path, 'a') as f:
                f.write(json.dumps(r, ensure_ascii=False) + '\n')
            counts['new'] += 1
        if 'skipped' in r:
            print('[%d/%d] %s skipped: %s' % (i + 1, len(names), name, r['skipped']), flush=True)
            continue
        x = r['xlit']
        def val(m, k='time'):
            if m is None:
                return None
            v = m.get(k, m.get('error'))
            return '%s(cached)' % v if m.get('cached') else v
        print('[%d/%d] %s uconv=%s icu=%s icu4j=%s cold=%s warm=%s 1t=%s 4t=%s' % (
            i + 1, len(names), name, val(r['uconv']), val(r.get('icu')), val(r.get('icu4j')), x.get('cold'), x.get('warm'),
            val(x.get('t1'), 'run'), val(x.get('t4'), 'run')), flush=True)
        for t in ('t1', 't4'):
            for d in (x.get(t) or {}).get('differ', []):
                print('    %s run %d: output differs from the 1-thread output (sha %s, %d bytes): kept as %s' % (
                    t, d['run'], d['sha'], d['bytes'], d['file']), flush=True)
        ref = x.get('reference')
        if ref is not None and not ref.get('same'):
            print('    with %s: %s' % (args.reference_args, ref.get('error') or 'output differs (sha %s)' % ref['sha']),
                  flush=True)
    if args.update_changed_plans:
        print('plans: %(changed)d changed, %(new)d new, %(unchanged)d unchanged, '
              '%(recorded)d unchanged by what was recorded (digest now recorded)' % counts)


def update(args):
    if not args.only:
        sys.exit('update: name the transforms with --only')
    refuse_if_comparing(args)
    entries = list_transforms(args.xlit)
    inputs = load_inputs(args.inputs)
    scratch = os.path.join(args.out, 'scratch')
    os.makedirs(scratch, exist_ok=True)
    tools = args.tools or TOOLS
    for name in args.only:
        if name not in entries:
            print('%s: not a transform xlit lists; skipped' % name, file=sys.stderr, flush=True)
            continue
        todo = []
        if name in inputs:
            corpus = inputs[name]['path']
            if 'uconv' in tools:
                uid = cached_uconv_id(args, name, [name] + entries[name]['aliases'], corpus + '.line')
                if uid is not None:
                    todo.append(('uconv', ['-x', uid], corpus))
            if 'icu4c' in tools:
                todo.append(('icu4c', icu4c_args(args.icu_lines), corpus))
            if 'icu4j' in tools:
                todo.append(('icu4j', ['lines'], corpus))
        else:
            print('%s: no input in %s; only the runs cached are made again' % (name, args.inputs),
                  file=sys.stderr, flush=True)
        for e in args.cache.runs(name, tools):
            todo.append((e['tool'], e['args'], e['input_file']))
        done = set()
        for tool, targs, corpus in todo:
            key = (tool, tuple(targs), input_digest(corpus)[0])
            if key in done:
                continue
            done.add(key)
            m = cached_run(args, name, tool, targs, corpus, scratch, args.icu_timeout)
            print('%s %s %s on %s: %s' % (name, tool, ' '.join(targs), os.path.basename(corpus),
                                          'min %.3f s, %s' % (m['time'], m['sha']) if 'sha' in m else m['error']),
                  flush=True)


def fill_icu4j(args):
    refuse_if_comparing(args)
    path = os.path.join(args.out, 'icu4j.jsonl')
    done = {r['name'] for r in load_jsonl(path)}
    scratch = os.path.join(args.out, 'scratch')
    os.makedirs(scratch, exist_ok=True)
    rows = [r for r in load_jsonl(os.path.join(args.out, 'results.jsonl'))
            if surveyed(r) and 'icu4j' not in r and r['name'] not in done and (not args.only or r['name'] in args.only)]
    for i, r in enumerate(rows):
        m = measure_icu4j(args, r['name'], r['path'], scratch)
        with open(path, 'a') as f:
            f.write(json.dumps(dict(name=r['name'], icu4j=m, when=time.strftime('%Y-%m-%d %H:%M:%S')),
                               ensure_ascii=False) + '\n')
        print('[%d/%d] %s icu4j=%s%s' % (i + 1, len(rows), r['name'], m.get('time', m.get('error')),
                                         ' (cached)' if m.get('cached') else ''), flush=True)


#  The results: those of the passes of run --pass combined (when there are
#  any), else those of results.jsonl with the icu4j measurements of fill-icu4j
#  merged in.
def load_results(args):
    passes = pass_files(args.out)
    if passes:
        by_name = {}
        for p in passes:
            for r in load_jsonl(p):
                by_name.setdefault(r['name'], []).append(r)
        return [combine_passes(rows) for rows in by_name.values()]
    rows = load_jsonl(os.path.join(args.out, 'results.jsonl'))
    fill = {r['name']: r['icu4j'] for r in load_jsonl(os.path.join(args.out, 'icu4j.jsonl'))}
    for r in rows:
        if 'icu4j' not in r and r['name'] in fill:
            r['icu4j'] = fill[r['name']]
    return rows


#  The outputs of a transform: those the survey recorded (xlit: xlit -thread-num=4,
#  icu4c, icu4j, uconv) and the variants that compare makes.  With compute, a
#  variant not yet made is made (in scratch, for the time of the transform);
#  without, it is unknown (None).
class Outputs:
    def __init__(self, args, r, rec, scratch=None):
        self.args, self.r, self.rec = args, r, rec
        self.scratch = scratch
        self.compute = scratch is not None
        self.files = {}
        x = r.get('xlit', {})
        self.base = {'xlit': x.get('t4'), 'icu4c': r.get('icu'), 'icu4j': r.get('icu4j'), 'uconv': r.get('uconv')}

    def info(self, name):
        if self.base.get(name) is not None and ('sha' in self.base[name] or 'error' in self.base[name]):
            return self.base[name]
        v = self.rec['variants'].get(name)
        if v is None:
            v = self.cached(name)
            if v is None and self.compute:
                v = self.make(name)
            if v is not None and self.compute:
                self.rec['variants'][name] = {k: x for k, x in v.items() if k in ('sha', 'bytes', 'error')}
        return v

    #  A variant made by uconv or an ICU, as cached (untimed runs do), or None.
    def cached(self, name):
        if name == 'uconv' or name.startswith('icu4j-data'):
            if self.r.get('uconv_id') is None:
                return {'error': 'unknown to uconv'}
        run = variant_run(name, self.r.get('uconv_id'), bool(self.args.uconv_tag))
        if run is None or not os.path.exists(self.r['path']):
            return None
        return self.args.cache.lookup(self.r['name'], run[0], run[1], self.r['path'], timed=False)

    def sha(self, name):
        v = self.info(name)
        return None if v is None else v.get('sha')

    #  The file of an output (made again for a recorded one), or None.
    def file(self, name):
        if not self.compute:
            return None
        if name not in self.files:
            self.make(name)
        return self.files.get(name)

    def make(self, name):
        a, r = self.args, self.r
        out = os.path.join(self.scratch, name + '.out')
        corpus, uid = r['path'], r.get('uconv_id')
        n = a.compare_threads
        #  (One compile thread too when single-threaded, to run in the background.)
        one = ['-thread-num=%d' % n, '--compile-threads=1' if n == 1 else COMPILE_THREADS]
        xlit = {'xlit': [a.xlit] + one + [r['name'], corpus],
                'xlit-lines': [a.xlit] + one + ['--lines', r['name'], corpus]}
        if name not in xlit:
            #  uconv, ICU4C or ICU4J: untimed (the JVM on one processor), cached.
            if (name == 'uconv' or name.startswith('icu4j-data')) and uid is None:
                return {'error': 'unknown to uconv'}
            tool, targs = variant_run(name, uid, bool(a.uconv_tag))
            m = cached_run(a, r['name'], tool, targs, corpus, self.scratch, a.compare_timeout,
                           timed_run=False, single=a.compare_threads == 1, keep=out)
            if 'error' in m:
                print('  %s: %s' % (name, m['error']), flush=True)
                return m
            self.files[name] = out
            print('  %s: %s' % (name, m['sha']), flush=True)
            return m
        _, rc, err = timed(xlit[name], a.compare_timeout, out)
        err = None if rc == 0 else ('timeout' if rc == 'timeout' else '%s: %s' % (rc, last_line(err)))
        if err:
            if os.path.exists(out):
                os.remove(out)
            print('  %s: %s' % (name, err), flush=True)
            return {'error': err}
        self.files[name] = out
        sha, size = digest(out)
        print('  %s: %s' % (name, sha), flush=True)
        return {'sha': sha, 'bytes': size}

    def cleanup(self):
        for p in self.files.values():
            if os.path.exists(p):
                os.remove(p)
        self.files = {}


def same(o, a, b):
    x, y = o.sha(a), o.sha(b)
    return x is not None and x == y


#  The codes of a transform's comparisons: {column: (code, (a, b) or None)},
#  the pair given where the difference is not explained (the outputs whose
#  lines to compare).  Only the variants needed are looked at (made, with
#  compute), in the order of the adjustments tried.
def comparisons(o):
    res = {}
    pieces = 'paragraphs' if o.args.uconv_tag else 'pieces'

    def first(left, right, tries, closest):
        if o.sha(left) is None or o.sha(right) is None:
            return '', None
        if same(o, left, right):
            return 'identical', None
        for code, a, b in tries:
            if same(o, a, b):
                return code, None
        return 'differ', closest

    res['xlit vs ICU4C'] = first('xlit', 'icu4c', [('eq--lines', 'xlit-lines', 'icu4c'), ('eq-icu4j', 'xlit', 'icu4j'),
                                                   ('eq--lines, icu4j', 'xlit-lines', 'icu4j')], ('xlit-lines', 'icu4c'))
    res['xlit vs ICU4J'] = first('xlit', 'icu4j', [('eq--lines', 'xlit-lines', 'icu4j')], ('xlit-lines', 'icu4j'))
    res['ICU4J vs ICU4C'] = first('icu4j', 'icu4c', [], ('icu4j', 'icu4c'))
    res['uconv vs ICU4C'] = first('uconv', 'icu4c', [('uconv=' + pieces, 'uconv', 'icu4j-pieces'),
                                                     ('uconv=data', 'uconv', 'icu4j-data'),
                                                     ('uconv=data+' + pieces, 'uconv', 'icu4j-data-pieces')],
                                  ('uconv', 'icu4c'))
    code, pair = first('xlit', 'uconv', [('eq--lines', 'xlit-lines', 'uconv')], ('xlit', 'uconv'))
    if code == 'differ':
        a, b = res['xlit vs ICU4C'][0], res['uconv vs ICU4C'][0]
        if not a.startswith('differ') and not b.startswith('differ'):
            code, pair = '; '.join(c for c in (a, b) if c != 'identical'), None
    res['xlit vs uconv'] = (code, pair)
    return res


def line_diff(pa, pb):
    with open(pa, 'rb') as f:
        a = f.read().split(b'\n')
    with open(pb, 'rb') as f:
        b = f.read().split(b'\n')
    diff = [i for i in range(max(len(a), len(b))) if i >= len(a) or i >= len(b) or a[i] != b[i]]
    return dict(lines=len(diff), first=diff[0] + 1 if diff else None)


#  The issues of ISSUES that account for the differences of a transform: by
#  implementation, those whose transforms are the transform or invoked by it.
def issues_of(runners, name):
    involved = {name} | runners.invoked(name)
    found = []
    for code, issue in ISSUES.items():
        names = {runners.lookup(n) or n for n in issue['names']}
        if names & involved:
            found.append(code)
    return found


def compare(args):
    path = os.path.join(args.out, 'compare.jsonl')
    lock = os.path.join(args.out, 'compare.lock')
    pid = compare_running(args)
    if pid is not None:
        sys.exit('compare is already running (pid %d)' % pid)
    with open(lock, 'w') as f:
        f.write(str(os.getpid()))
    try:
        recs = load_jsonl(path)
        index = {r['name']: r for r in recs}
        scratch = os.path.join(args.out, 'compare-scratch')
        os.makedirs(scratch, exist_ok=True)
        rows = [r for r in load_results(args) if surveyed(r) and (not args.only or r['name'] in args.only)]
        for i, r in enumerate(rows):
            rec = index.get(r['name'])
            if rec is not None and rec.get('done'):
                continue
            if rec is None:
                rec = dict(name=r['name'], variants={})
                index[r['name']] = rec
                recs.append(rec)
            print('[%d/%d] %s' % (i + 1, len(rows), r['name']), flush=True)
            rec['issues'] = issues_of(runners_of(args), r['name'])
            o = Outputs(args, r, rec, scratch)
            try:
                rec['diffs'] = {}
                for col, (code, pair) in comparisons(o).items():
                    if pair is not None:
                        fa, fb = o.file(pair[0]), o.file(pair[1])
                        if fa and fb:
                            rec['diffs'][col] = dict(line_diff(fa, fb), outputs=list(pair))
                    print('  %s: %s' % (col, code), flush=True)
            finally:
                o.cleanup()
            rec['done'] = True
            rec['when'] = time.strftime('%Y-%m-%d %H:%M:%S')
            write_jsonl(path, recs)
    finally:
        os.remove(lock)


def prefill(args):
    if not args.from_dir:
        sys.exit('prefill: give the earlier survey with --from')
    refuse_if_comparing(args)
    stop = None
    if args.stop_at:
        h, m = map(int, args.stop_at.split(':'))
        now = time.localtime()
        stop = time.mktime(now[:3] + (h, m, 0) + now[6:])
        if stop <= time.time():
            stop += 86400
    entries = list_transforms(args.xlit)
    rows = [r for r in load_jsonl(os.path.join(args.from_dir, 'results.jsonl'))
            if surveyed(r) and r['name'] in entries and os.path.exists(r['path'])
            and (not args.only or r['name'] in args.only)]
    earlier = {r['name']: r for r in load_jsonl(os.path.join(args.from_dir, 'compare.jsonl'))}
    todo = [(r, 'icu4j') for r in rows]
    for r in rows:
        for v in ('icu4j-pieces', 'icu4j-data', 'icu4j-data-pieces'):
            if v in earlier.get(r['name'], {}).get('variants', {}):
                todo.append((r, v))
    scratch = os.path.join(args.out, 'prefill-scratch')
    os.makedirs(scratch, exist_ok=True)
    for i, (r, v) in enumerate(todo):
        if stop is not None and time.time() >= stop:
            print('stopped at %s: %d of %d runs left' % (args.stop_at, len(todo) - i, len(todo)), flush=True)
            return
        name = r['name']
        uid = None
        if 'data' in v:
            uid = cached_uconv_id(args, name, [name] + entries[name]['aliases'], r['path'] + '.line')
            if uid is None:
                continue
        tool, targs = variant_run(v, uid, bool(args.uconv_tag))
        if args.cache.lookup(name, tool, targs, r['path'], timed=False) is not None:
            continue
        t = time.perf_counter()
        m = cached_run(args, name, tool, targs, r['path'], scratch, args.compare_timeout,
                       timed_run=False, single=True)
        print('[%d/%d] %s %s: %s (%.1f s)' % (i + 1, len(todo), name, ' '.join(targs),
                                              m.get('sha', m.get('error')), time.perf_counter() - t), flush=True)


def report(args):
    rows = load_results(args)
    recs = {r['name']: r for r in load_jsonl(os.path.join(args.out, 'compare.jsonl'))}
    runners = runners_of(args)
    with open(ISSUES_DOC, encoding='utf-8') as f:
        doc = ' '.join(f.read().split())
    for code, issue in ISSUES.items():
        if issue['heading'] not in doc:
            print('warning: issue %s ("%s") not found in %s' % (code, issue['heading'], ISSUES_DOC), file=sys.stderr)

    def t(m, k='time'):
        if m is None:
            return ''
        return '%.3f' % m[k] if m.get(k) is not None else m.get('error', '')

    def tags(issues, left, right):
        out = []
        for c in issues:
            impl = ISSUES[c]['impl']
            if (left in impl) != (right in impl):
                out.append('#' + c)
        return out

    done = []
    with open(args.csv or os.devnull, 'w', newline='', encoding='utf-8') as f:
        w = csv.writer(f)
        w.writerow(['transform', 'data file', 'uconv s', 'ICU4C s', 'ICU4J s', 'xlit cold s',
                    'xlit warm s', 'xlit run s (1T)', 'xlit run s (4T)',
                    'input MB', 'uconv ID'] + [p[0] for p in PAIRS] + ['xlit 1T vs 4T', 'xlit mode', 'kernels'])
        skipped = []
        for r in sorted(rows, key=lambda r: r['name'].lower()):
            if not surveyed(r):
                skipped.append(r['name'])
                continue
            rec = recs.get(r['name'], dict(variants={}))
            #  The issues as ISSUES says now (the plans cached by compare).
            rec['issues'] = issues_of(runners, r['name'])
            o = Outputs(args, r, rec)
            res = comparisons(o)
            cells = []
            for col, left, right in PAIRS:
                code, _ = res[col]
                if code == 'differ':
                    d = rec.get('diffs', {}).get(col)
                    if d:
                        code = 'differ (%d lines, first line %s)' % (d['lines'], d['first'])
                if code and code != 'identical':
                    code = ' '.join([code] + tags(rec.get('issues', []), left, right))
                cells.append(code)
            done.append((r, dict(zip([p[0] for p in PAIRS], cells))))
            x = r.get('xlit', {})
            t1, t4 = x.get('t1'), x.get('t4')
            one_four = '' if not t1 or not t4 or 'sha' not in t1 or 'sha' not in t4 else (
                'identical' if t1['sha'] == t4['sha'] and not t1.get('differ') and not t4.get('differ')
                else 'differ')
            w.writerow([r['name'], os.path.basename(r['path']), t(r.get('uconv')), t(r.get('icu')), t(r.get('icu4j')),
                        '%.3f' % x['cold'] if x.get('cold') is not None else x.get('error', ''),
                        '%.3f' % x['warm'] if x.get('warm') is not None else '',
                        t(t1, 'run'), t(t4, 'run'), '%.1f' % (r['bytes_in'] / 1e6),
                        r.get('uconv_id') or ''] + cells + [one_four] + [r.get('mode') or '', r.get('kernels', '')])
    timing_summary([r for r, _ in done])
    if args.doc:
        write_doc(args, done, skipped)
        print('the generated parts of %s written' % args.doc)
    if not args.csv:
        return
    legend = os.path.splitext(args.csv)[0] + '-codes.txt'
    with open(legend, 'w', encoding='utf-8') as f:
        text = open(os.path.abspath(__file__), encoding='utf-8').read()
        start = text.index('#  Codes.')
        f.write(''.join(l[3:] + '\n' for l in text[start:text.index('\n\n', start)].split('\n')))
        f.write('\nIssues (doc/ICU-uconv-CLDR-issues.md):\n')
        for code, issue in ISSUES.items():
            f.write('  #%s  "%s..."  (%s)\n' % (code, issue['heading'], ', '.join(issue['names'])))
    print('%d transforms written to %s (codes: %s); compared: %d; skipped (not implemented by xlit): %s' % (
        len(rows) - len(skipped), args.csv, legend, sum(1 for r in recs.values() if r.get('done')),
        ', '.join(skipped) or 'none'))


#  The distribution of xlit's times (and kernel counts, where recorded) over
#  the transforms surveyed, as doc/xlit.md "Compile and run times" quotes it.
def timing_summary(rows):
    def stats(label, v, digits):
        v = sorted(x for x in v if x is not None)
        if v:
            print('  %-12s median %.*f  90%% %.*f  max %.*f  (%d transforms)' % (
                label, digits, v[len(v) // 2], digits, v[int(len(v) * .9)], digits, v[-1], len(v)))
    xs = [r.get('xlit') or {} for r in rows]
    print('xlit over %d transforms:' % len(rows))
    stats('cold s', [x.get('cold') for x in xs], 2)
    stats('warm s', [x.get('warm') for x in xs], 3)
    for k in ('t1', 't4'):
        stats('run s (%s)' % k, [(x.get(k) or {}).get('run') for x in xs], 3)
    stats('kernels', [r.get('kernels') for r in rows], 0)


#  The cause of a difference between xlit and uconv, from the code of the
#  comparison 'xlit vs uconv': (class, issue codes).
CLASSES = [('identical', 'identical'),
           ('lines', "lines mode: uconv transliterates each line, ended by any of Unicode's line ends, with its line end"),
           ('data', "ICU's own data for the transform, not the CLDR rules"),
           ('data+lines', 'both of these'),
           ('issue', 'a known ICU issue (doc/ICU-uconv-CLDR-issues.md)'),
           ('unknown', 'unknown to uconv'),
           ('unexplained', 'unexplained')]


def difference_class(r, code):
    if code == '':
        return ('unknown' if 'error' in (r.get('uconv') or {}) else 'unexplained'), []
    if code == 'identical':
        return 'identical', []
    issues = [w[1:] for w in code.split() if w.startswith('#')]
    if issues:
        return 'issue', issues
    if code.startswith('differ'):
        return 'unexplained', []
    data = 'uconv=data' in code
    lines = 'eq--lines' in code or 'paragraphs' in code
    if data and lines:
        return 'data+lines', []
    if data:
        return 'data', []
    if lines:
        return 'lines', []
    return 'unexplained', []


def coarse_mode(r):
    return (r.get('mode') or '?').split(':')[0]


#  The speed of a transform: uconv, cold, warm, 1t, 4t (s), speedup 4t, and
#  the speedup limit where 4t exceeds twice the warm time of 4 threads.
def speed(r):
    x = r.get('xlit') or {}
    u = (r.get('uconv') or {}).get('time')
    t1, t4 = (x.get('t1') or {}).get('time'), (x.get('t4') or {}).get('time')
    w4 = (x.get('t4') or {}).get('warm')
    sp = u / t4 if u and t4 else None
    limit = u / (t4 - w4) if u and t4 and w4 is not None and t4 > 2 * w4 else None
    return dict(uconv=u, cold=x.get('cold'), warm=x.get('warm'), t1=t1, t4=t4, speedup=sp, limit=limit)


def replace_section(text, name, body):
    start, end = '<!-- comparison:%s -->' % name, '<!-- /comparison:%s -->' % name
    i, j = text.find(start), text.find(end)
    if i < 0 or j < i:
        sys.exit('%s: no %s ... %s' % (name, start, end))
    return text[:i + len(start)] + '\n' + body.rstrip('\n') + '\n' + text[j:]


def write_doc(args, done, skipped):
    f3 = lambda v: '' if v is None else '%.3f' % v
    f1 = lambda v: '' if v is None else '%.1f' % v
    speeds = [(r, speed(r)) for r, _ in done]
    #  summary
    out = []
    for i, p in enumerate(pass_files(args.out)):
        when = sorted(r['when'] for r in load_jsonl(p) if 'when' in r)
        out.append('- pass %d: %s to %s' % (i + 1, when[0], when[-1][11:16]))
    out.append('')
    out.append('| mode | transforms | speedup 4t (geometric mean) | median | least | greatest '
               '| speedup limit (geometric mean, transforms) | cold (median) | warm (median) |')
    out.append('|---|---|---|---|---|---|---|---|---|')
    groups = [('all', speeds)] + [(m, [(r, s) for r, s in speeds if coarse_mode(r) == m])
                                  for m in sorted({coarse_mode(r) for r, _ in speeds})]
    for m, g in groups:
        sp = [s['speedup'] for _, s in g if s['speedup']]
        lim = [s['limit'] for _, s in g if s['limit']]
        cold = [s['cold'] for _, s in g if s['cold'] is not None]
        warm = [s['warm'] for _, s in g if s['warm'] is not None]
        out.append('| %s | %d | %s | %s | %s | %s | %s (%d) | %s s | %s s |' % (
            m, len(sp), f1(geomean(sp)), f1(statistics.median(sp)), '%.2f' % min(sp), f1(max(sp)),
            f1(geomean(lim)), len(lim), '%.2f' % statistics.median(cold), f3(statistics.median(warm))))
    both = [s for _, s in speeds if s['speedup']]
    out.append('')
    out.append('All the transforms both run, one after another: uconv %.0f s, xlit 4t %.0f s (%.1f times as fast).' % (
        sum(s['uconv'] for s in both), sum(s['t4'] for s in both),
        sum(s['uconv'] for s in both) / sum(s['t4'] for s in both)))
    if skipped:
        out.append('Not measured: %s (§2.1).' % ', '.join(skipped))
    text = open(args.doc, encoding='utf-8').read()
    text = replace_section(text, 'summary', '\n'.join(out))
    #  correctness: each comparison by class, then the issues
    order = ['identical', 'lines', 'data', 'data+lines', 'issue', 'unknown', 'unexplained']
    heads = {'identical': 'identical', 'lines': 'lines mode (§2.1.1)', 'data': "ICU's own data",
             'data+lines': 'both', 'issue': 'ICU issue', 'unknown': 'not available', 'unexplained': 'unexplained'}
    seen = {}
    lines = []
    for col, left, right in PAIRS:
        counts = dict.fromkeys(order, 0)
        for r, cells in done:
            code = cells.get(col, '')
            c, issues = difference_class(r, code)
            if code == '' and c == 'unexplained':
                c = 'unknown'    # (an output one of the two does not have)
            counts[c] += 1
            for i in issues:
                d = seen.setdefault(i, {})
                d.setdefault(r['name'], set()).update({left, right} - {'xlit'})
        lines.append((col.replace(' vs ', ' – '), counts))
    #  (the classes no comparison has left out)
    order = [c for c in order if any(counts[c] for _, counts in lines)]
    out = ['| comparison | ' + ' | '.join(heads[c] for c in order) + ' |', '|---' * (len(order) + 1) + '|']
    out += ['| %s | ' % col + ' | '.join(str(counts[c]) for c in order) + ' |' for col, counts in lines]
    out += ['', '| ICU issue (doc/ICU-uconv-CLDR-issues.md) | transforms | affects |', '|---|---|---|']
    impl_names = {'icu4c': 'ICU4C', 'icu4j': 'ICU4J', 'uconv': 'uconv'}
    for code, issue in ISSUES.items():
        if code not in seen:
            continue
        out.append('| %s | %s | %s |' % (issue['label'], ', '.join(sorted(seen[code], key=str.lower)),
                                         ', '.join(impl_names[i] for i in ('icu4c', 'icu4j', 'uconv')
                                                   if i in issue['impl'])))
    text = replace_section(text, 'correctness', '\n'.join(out))
    #  table
    out = ['| transform | input | mode | uconv s | cold s | warm s | 1t s | 4t s | speedup 4t | speedup limit |',
           '|---|---|---|---|---|---|---|---|---|---|']
    for r, s in speeds:
        out.append('| %s | %s | %s | %s | %s | %s | %s | %s | %s | %s |' % (
            r['name'], os.path.splitext(os.path.basename(r['path']))[0], coarse_mode(r),
            f3(s['uconv']) or '–', f1(s['cold']), f3(s['warm']), f3(s['t1']), f3(s['t4']),
            f1(s['speedup']), f1(s['limit'])))
    text = replace_section(text, 'table', '\n'.join(out))
    with open(args.doc, 'w', encoding='utf-8') as f:
        f.write(text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('command', choices=['run', 'update', 'fill-icu4j', 'compare', 'prefill', 'report'])
    ap.add_argument('--xlit', default=os.path.join(ROOT, 'build22/bin/xlit'))
    ap.add_argument('--uconv', default='/opt/homebrew/opt/icu4c@78/bin/uconv')
    ap.add_argument('--java', default='/opt/homebrew/opt/openjdk/bin/java')
    ap.add_argument('--javac', default='/opt/homebrew/opt/openjdk/bin/javac')
    ap.add_argument('--icu4j-jar', default=os.path.expanduser('~/icu4j/icu4j-78.3.jar'))
    ap.add_argument('--inputs', default=INPUTS)
    ap.add_argument('--out', required=True)
    ap.add_argument('--only', nargs='+')
    ap.add_argument('--icu-whole-text', dest='icu_lines', action='store_false',
                    help='run, update: ICU4C on the whole input as one text (default: line by line, --lines)')
    ap.add_argument('--icu-lines', dest='icu_lines', action='store_true', help=argparse.SUPPRESS)  # (the default)
    ap.set_defaults(icu_lines=True)
    ap.add_argument('--icu-timeout', type=int, default=300)
    ap.add_argument('--compile-timeout', type=int, default=900)
    ap.add_argument('--run-timeout', type=int, default=300)
    ap.add_argument('--compare-timeout', type=int, default=1800)
    ap.add_argument('--csv')
    ap.add_argument('--doc', help='report: the document whose generated parts to write')
    ap.add_argument('--cache-dir', default=CACHE_DIR,
                    help='the caches of the runs of uconv, ICU4C and ICU4J, a directory per tool and version')
    ap.add_argument('--tools', nargs='+', choices=TOOLS, help='update: the tools whose runs to make again')
    ap.add_argument('--compare-threads', type=int, default=1,
                    help='compare: the threads of xlit (-thread-num; --compile-threads automatic, 1 when N is 1) and, '
                    'when 1, the JVM on one processor (default 1, to run in the background)')
    ap.add_argument('--from', dest='from_dir', help='prefill: the earlier survey whose needs to follow')
    ap.add_argument('--stop-at', help='prefill: start no run after this time (HH:MM)')
    ap.add_argument('--pass', dest='pass_number', type=int, help='run: one pass of the comparison with uconv')
    ap.add_argument('--icu4c-prefix', default=os.path.expanduser('~/icu-79.1/install'),
                    help='the ICU installation ICU4CRun is built against (<prefix>/include, <prefix>/lib)')
    ap.add_argument('--cxx', default='c++', help='the C++ compiler of ICU4CRun')
    ap.add_argument('--kernel-counts', action='store_true', help='run: record the kernels of each transform')
    ap.add_argument('--update-changed-plans', action='store_true',
                    help='run: survey again only the transforms whose xlit --plan changed (and new ones)')
    ap.add_argument('--reference-args',
                    help='run: also the output with these xlit arguments added (untimed), checked against the runs')
    ap.add_argument('--uconv-tag', help='a tag naming a modified --uconv (e.g. ICU-22413 for a uconv with the fix '
                    'of ICU-22413; also selects its pieces for compare): its runs cached apart from those of the '
                    'uconv of its ICU version')
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    if args.pass_number is not None and args.command != 'run':
        sys.exit('--pass: for run only')
    args.icu4c_runner = os.path.join(args.out, 'classes', 'ICU4CRun')

    def icu4c():
        args.icu4c_runner = build_icu4c_runner(args.icu4c_prefix, args.cxx, os.path.join(args.out, 'classes'))
        return icu4c_version(args.icu4c_runner)
    versions = {'uconv': lambda: uconv_version(args.uconv, args.uconv_tag),
                'icu4c': icu4c, 'icu4j': lambda: icu4j_version(args.icu4j_jar)}
    args.cache = RunCache(versions, args.cache_dir, refresh=args.only if args.command == 'update' else (),
                          uconv=args.uconv)
    {'run': run, 'update': update, 'fill-icu4j': fill_icu4j, 'compare': compare,
     'prefill': prefill, 'report': report}[args.command](args)


if __name__ == '__main__':
    main()
