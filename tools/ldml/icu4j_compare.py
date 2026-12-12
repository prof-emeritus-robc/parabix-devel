#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

#  icu4j_compare.py: apply every transform xlit knows with ICU4J, with ICU4C
#  and with xlit, each line of an input a text of its own (--lines), and
#  compare the results.  (xlit_survey.py compares them on the 20 MB corpora;
#  this compares them on the CLDR test data and the first lines of those.)
#
#  icu4j_compare.py --xlit <xlit> --out <dir> plan [--lines-per-input N]
#      The inputs (the sources of the transform's CLDR test files, and the
#      first N lines, default 500, of its input of the compile and run time
#      survey, QA/xlit/TestData/inputs.json), the rules files and
#      the commands for ICU4JRun: for each transform, the CLDR transforms its
#      rules invoke registered first (depth first, under the names by which
#      they are invoked, from the transform steps of xlit --plan), then the
#      transform made from its rules (createFromRules), or a built-in by its
#      name.
#  icu4j_compare.py --out <dir> icu4j --java <java> --javac <javac> --jar <icu4j jar>
#  icu4j_compare.py --out <dir> icu4c [--icu4c-prefix <ICU installation>] [--cxx <c++>]
#      The same commands with ICU4C (ICU4CRun.cpp, compiled against the ICU of
#      --icu4c-prefix, default ~/icu-79.1/install).
#  icu4j_compare.py --xlit <xlit> --out <dir> xlit
#      xlit --lines (in the default object cache).
#  icu4j_compare.py --out <dir> report [--md PATH]
#      The differences, per transform, between the three.
#
#  The rules text is that of xlit_survey_lib.rule_text.

import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PERF_INPUTS = os.path.join(ROOT, 'QA', 'xlit', 'TestData', 'inputs.json')
TEST_DATA = os.path.join(ROOT, 'third_party', 'cldr', 'common', 'testData', 'transforms')

sys.path.insert(0, HERE)
from xlit_survey_lib import file_name, list_transforms, rule_text, plan_steps, build_icu4c_runner  # noqa: E402


def make_plan(args):
    entries = list_transforms(args.xlit)
    for d in ('plans', 'rules', 'inputs', 'icu4j', 'icu4c', 'xlit'):
        os.makedirs(os.path.join(args.out, d), exist_ok=True)
    index = {}
    for name, e in entries.items():
        for n in [name] + e['aliases']:
            index.setdefault(n.lower(), name)

    def lookup(id):
        k = id.lower()
        if k in index:
            return index[k]
        if '-' not in k and ('any-' + k) in index:
            return index['any-' + k]
        return None

    rules_files = {}

    def rules_of(name):
        e = entries[name]
        key = (e['file'], e['backward'])
        if key not in rules_files:
            p = os.path.join(args.out, 'rules', os.path.basename(e['file'])[:-4] + ('.backward' if e['backward'] else '') + '.txt')
            with open(p, 'w', encoding='utf-8') as f:
                f.write(rule_text(e['file']))
            rules_files[key] = p
        return rules_files[key]

    #  The inputs.
    perf = json.load(open(PERF_INPUTS))
    tests = {}
    for f in sorted(os.listdir(TEST_DATA)):
        n = lookup(f[:-4]) if f.endswith('.txt') else None
        if n:
            with open(os.path.join(TEST_DATA, f), encoding='utf-8') as t:
                tests.setdefault(n, []).extend(l.split('\t')[0] for l in t if '\t' in l and not l.startswith('#'))
    commands, meta = [], {}
    for name, e in entries.items():
        lines = list(dict.fromkeys(tests.get(name, [])))
        with open(os.path.join(os.path.dirname(PERF_INPUTS), perf[name]['path']),
                  encoding='utf-8', errors='replace') as f:
            for i, l in enumerate(f):
                if i >= args.lines_per_input:
                    break
                lines.append(l.rstrip('\n'))
        lines = [l.replace('\r', '') for l in lines]
        inp = os.path.join(args.out, 'inputs', file_name(name) + '.txt')
        with open(inp, 'w', encoding='utf-8') as f:
            f.write(''.join(l + '\n' for l in lines))
        out = os.path.join(args.out, 'icu4j', file_name(name) + '.txt')
        meta[name] = dict(builtin=e['builtin'], input=inp, lines=len(lines), tests=len(tests.get(name, [])),
                          corpus=perf[name]['desc'])
        if e['builtin']:
            commands.append('\t'.join(['NAME', name, inp, out]))
            continue
        registered = set()

        def register(entry_name):
            for id in plan_steps(args.xlit, args.out, entry_name):
                used = lookup(id)
                if used is None or entries[used]['builtin'] or id in registered:
                    continue
                registered.add(id)
                register(used)
                commands.append('\t'.join(['REG', id, '1' if entries[used]['backward'] else '0', rules_of(used)]))

        register(name)
        commands.append('\t'.join(['RULES', name, '1' if e['backward'] else '0', rules_of(name), inp, out]))
        print(name, len(lines), flush=True)
    with open(os.path.join(args.out, 'icu4j.cmds'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(commands) + '\n')
    json.dump(meta, open(os.path.join(args.out, 'meta.json'), 'w'), indent=1, ensure_ascii=False)


def run_icu4j(args):
    classes = os.path.join(args.out, 'classes')
    os.makedirs(classes, exist_ok=True)
    subprocess.run([args.javac, '-cp', args.jar, '-d', classes, os.path.join(HERE, 'ICU4JRun.java')], check=True)
    subprocess.run([args.java, '-Xss64m', '-cp', args.jar + os.pathsep + classes, 'ICU4JRun',
                    os.path.join(args.out, 'icu4j.cmds')], check=True)


#  The commands of plan with ICU4C, their outputs in <dir>/icu4c.
def run_icu4c(args):
    classes = os.path.join(args.out, 'classes')
    runner = build_icu4c_runner(args.icu4c_prefix, args.cxx, classes)
    cmds = []
    for c in open(os.path.join(args.out, 'icu4j.cmds'), encoding='utf-8').read().splitlines():
        f = c.split('\t')
        o = {'RULES': 5, 'NAME': 3}.get(f[0])
        if o is not None:
            f[o] = os.path.join(args.out, 'icu4c', os.path.basename(f[o]))
        cmds.append('\t'.join(f))
    path = os.path.join(args.out, 'icu4c.cmds')
    with open(path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(cmds) + '\n')
    subprocess.run([runner, path], check=True)


def run_xlit(args):
    meta = json.load(open(os.path.join(args.out, 'meta.json')))
    sub = 'xlit'
    for name, m in meta.items():
        out = os.path.join(args.out, sub, file_name(name) + '.txt')
        if os.path.exists(out) or os.path.exists(out + '.err'):
            continue
        #  (In the default object cache: nothing here is timed.)
        cmd = [args.xlit, '--lines']
        try:
            with open(out + '.tmp', 'wb') as f:
                r = subprocess.run(cmd + [name, m['input']], stdout=f, stderr=subprocess.PIPE, timeout=args.timeout)
            rc, err = r.returncode, r.stderr.decode('utf-8', 'replace')
        except subprocess.TimeoutExpired:
            rc, err = 'timeout', ''
        if rc == 0:
            os.rename(out + '.tmp', out)
        else:
            os.remove(out + '.tmp')
            with open(out + '.err', 'w') as f:
                f.write('%s: %s\n' % (rc, err.strip()[-500:]))
        print(sub, name, rc, flush=True)


def read_out(path):
    if not os.path.exists(path):
        err = path + '.err'
        return None, (open(err).read().strip() if os.path.exists(err) else 'missing')
    return open(path, encoding='utf-8', errors='replace').read().split('\n')[:-1], None


def report(args):
    meta = json.load(open(os.path.join(args.out, 'meta.json')))
    rows = []
    for name, m in meta.items():
        src, _ = read_out(m['input'])
        outs = {k: read_out(os.path.join(args.out, k, file_name(name) + '.txt')) for k in ('icu4j', 'icu4c', 'xlit')}
        r = dict(name=name, builtin=m['builtin'], lines=m['lines'], errors={k: v[1] for k, v in outs.items() if v[1]})
        for a, b in (('icu4j', 'icu4c'), ('xlit', 'icu4c'), ('xlit', 'icu4j')):
            x, y = outs[a][0], outs[b][0]
            if x is None or y is None:
                r[a + '/' + b] = None
                continue
            d = [i for i in range(max(len(x), len(y))) if i >= len(x) or i >= len(y) or x[i] != y[i]]
            r[a + '/' + b] = len(d)
            r[a + '/' + b + ' examples'] = [(src[i] if i < len(src) else '', x[i] if i < len(x) else None,
                                             y[i] if i < len(y) else None) for i in d[:3]]
        rows.append(r)
    json.dump(rows, open(os.path.join(args.out, 'report.json'), 'w'), indent=1, ensure_ascii=False)
    for key in ('icu4j/icu4c', 'xlit/icu4c', 'xlit/icu4j'):
        diff = [r for r in rows if r.get(key)]
        print('%s: %d transforms differ, %d lines; not compared: %d' % (
            key, len(diff), sum(r[key] for r in diff), sum(1 for r in rows if r.get(key) is None)))
    for r in rows:
        if r['errors']:
            print('errors', r['name'], r['errors'])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--xlit')
    ap.add_argument('--out', required=True)
    ap.add_argument('--java')
    ap.add_argument('--javac')
    ap.add_argument('--jar')
    ap.add_argument('--lines-per-input', type=int, default=500)
    ap.add_argument('--timeout', type=int, default=1800)
    ap.add_argument('--icu4c-prefix', default=os.path.expanduser('~/icu-79.1/install'))
    ap.add_argument('--cxx', default='c++')
    ap.add_argument('command', choices=['plan', 'icu4j', 'icu4c', 'xlit', 'report'])
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    if args.command == 'plan':
        make_plan(args)
    elif args.command == 'icu4j':
        run_icu4j(args)
    elif args.command == 'icu4c':
        run_icu4c(args)
    elif args.command == 'xlit':
        run_xlit(args)
    else:
        report(args)


if __name__ == '__main__':
    main()
