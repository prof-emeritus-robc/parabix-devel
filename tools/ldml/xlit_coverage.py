#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

#  xlit_coverage.py: assess which LDML transforms xlit implements.
#
#  xlit_coverage.py --xlit <xlit binary> --transforms-dir <CLDR common/transforms>
#                    [--test-data <CLDR common/testData/transforms>] [--jobs N]
#                    [--xlit-threads N]
#                    [--out <directory>]
#
#  Runs xlit --plan on every transform xlit knows (built-in and defined by
#  the CLDR files), classifies the problems it reports by the kind of work
#  needed to implement them, and propagates the classes through the transform
#  rules (:: X) that invoke other transforms.  With --test-data, each CLDR test
#  file of an implementable transform is run through xlit and compared with
#  its expected results.  A case whose result differs from the expected one
#  but is ICU's (xlit --use-ICU, the transform made by ICU from the same
#  rules) is a discrepancy, where the test data disagrees with the rules, xlit
#  and ICU, not a failure.
#
#  Writes to the output directory (default ./xlit-coverage):
#      plans/<name>.txt     the --plan output of each transform ('/' as '%')
#      kernels/<name>.txt   the --kernel-counts output of each transform
#      kernels-regular/<name>.txt   the same with --apply-shape-groups=0
#      coverage.json        per transform: status, own problem classes,
#                           transforms used, transitive work items
#      coverage.md          summary tables and the per-transform table
#      coverage-meta.json   where the results come from: the xlit commit, the
#                           transforms and test data directories, and the runs
#      changes.md           (with --update) what changed from the previous results
#
#  Incremental runs: with --update, the previous results in the output directory
#  are kept, and only the selected transforms (--only, --builtins, --blocked,
#  and transforms xlit now knows that the results do not have) are planned and
#  tested again, with the transforms that use one whose status changed (and so
#  on), whose status depends on theirs.  The kernels of the transforms planned
#  are counted again, with those of all the transforms that use them, directly
#  or not (whose total kernels include theirs).  The classes, totals and tables
#  are then computed again for all.  --update refuses directories other than those of the
#  previous results (unless --force).
#
#  Kernel counts (xlit --kernel-counts, which builds the pipeline of a transform
#  without compiling it): the conversion groups of each transform's own rules,
#  their rules, and their kernels, and the kernels of the whole transform,
#  including those of its filters and of the transforms it uses, transitively
#  (not those decoding the input and encoding the result).  --no-kernel-counts
#  keeps the previous counts (with --update) or leaves them out; --update also
#  counts the transforms that the previous results have no counts for.
#
#  Transforms whose analysis exceeds the memory available are reported as
#  "analysis failed".
#
#  Interrupted runs: the results of each transform (its plan, kernel counts and
#  test files) are saved as they are computed, in <out>/progress.jsonl; run again
#  with the same arguments (and the same xlit binary), a run interrupted takes
#  them from there and computes only the rest (see Progress).  --no-resume starts
#  it afresh.

import argparse
import collections
import concurrent.futures
import datetime
import hashlib
import json
import os
import re
import subprocess
import sys
import threading

#  Work items: the problem classes of xlit --plan, grouped by the kind of
#  work needed in xlit / the Parabix framework (doc/xlit.md describes how each
#  kind is implemented).  A string rule that may match within the text of
#  another (a string rule overlap) is classed by
#  the overlaps of the string rules of its conversion group (see
#  ldml::StringRuleOverlaps): all one-way, with an acyclic precedence graph
#  (applicable sequentially in a single pass), or not (self-overlaps, longer
#  cycles, two-way overlaps).
WORK_ITEMS = collections.OrderedDict([
    ('filters', ['F-transform-in-filtered', 'F-filtered-transform-rule']),
    ('one-way string overlaps', ['S-overlap-single-pass']),
    ('cyclic/two-way string overlaps', ['S-overlap-self', 'S-overlap-cycle', 'S-overlap-two-way', 'S-match-within-string-rule']),
    ('expanded non-final', ['S-expanded-nonfinal']),
    ('variable-length text', ['T-repetition', 'T-setstrings', 'T-variable', 'T-boundary', 'T-capture-overlap',
                                 'T-capture-pattern']),
    ('insertion', ['T-insertion']),
    ('captures/functions', ['R-backref', 'R-funcall', 'R-other']),
    ('revisit', ['C-revisit']),
    ('parser semantics', ['P-parse/semantic']),
    ('built-ins', ['B-builtin']),
    ('engine lookaheads', ['E-engine-lookahead']),
    ('analysis scale', ['X-analysis-failed', 'X-unknown-transform', 'X-recursive',
                           'O-order-dependent', 'Z-other']),
])
CLASS_TO_ITEM = {c: w for w, cs in WORK_ITEMS.items() for c in cs}


#  The results of a run as they are computed (plans, kernel counts, test files),
#  appended to <out>/progress.jsonl, so that a run interrupted (by a reboot, or
#  killed) does not compute them again: run again with the same arguments, it
#  takes them from the file and computes only the others.  The first line of the
#  file identifies the run (the xlit binary by its digest, the directories and
#  the selection), and the results are used only by a run that it identifies
#  the same way (otherwise, or with --no-resume, the file is started afresh).
#  The file is removed once the run's results are written.
class Progress:
    def __init__(self, args):
        self.path = os.path.join(args.out, 'progress.jsonl')
        digest = hashlib.sha256()
        with open(args.xlit, 'rb') as f:
            for block in iter(lambda: f.read(1 << 20), b''):
                digest.update(block)
        self.header = dict(xlit=digest.hexdigest(), transforms_dir=os.path.abspath(args.transforms_dir),
                           test_data=args.test_data and os.path.abspath(args.test_data), update=args.update,
                           only=args.only, builtins=args.builtins, blocked=args.blocked,
                           kernel_counts=not args.no_kernel_counts)
        self.records = {}
        self.lock = threading.Lock()
        lines = []
        if not args.no_resume and os.path.exists(self.path):
            with open(self.path, encoding='utf-8') as f:
                lines = f.read().split('\n')
            try:
                same = json.loads(lines[0]) == self.header
            except ValueError:
                same = False
            if not same:
                print('xlit_coverage.py: %s is of another run (xlit, directories or selection): started afresh'
                      % self.path, file=sys.stderr)
                lines = []
        for line in lines[1:]:
            try:
                r = json.loads(line)
            except ValueError:      # (the last line, if the run was interrupted while writing it)
                continue
            self.records[self.key(r['phase'], r['name'], r.get('file'))] = r['value']
        if self.records:
            phases = collections.Counter(k[0] for k in self.records)
            print('xlit_coverage.py: resuming from %s: %s' % (self.path, ', '.join(
                '%d %s' % (phases[p], p) for p in ('plan', 'kernels', 'test') if phases[p])), file=sys.stderr)
        with open(self.path, 'w', encoding='utf-8') as f:
            f.write(json.dumps(self.header) + '\n')
            for (phase, name, test), value in self.records.items():
                f.write(json.dumps(dict(phase=phase, name=name, file=test, value=value), ensure_ascii=False) + '\n')

    @staticmethod
    def key(phase, name, test=None):
        return (phase, name, test)

    def get(self, phase, name, test=None):
        return self.records.get(self.key(phase, name, test))

    def has(self, phase, name, test=None):
        return self.key(phase, name, test) in self.records

    def put(self, phase, name, value, test=None):
        with self.lock:
            self.records[self.key(phase, name, test)] = value
            with open(self.path, 'a', encoding='utf-8') as f:
                f.write(json.dumps(dict(phase=phase, name=name, file=test, value=value), ensure_ascii=False) + '\n')
                f.flush()
                os.fsync(f.fileno())

    def finish(self):
        if os.path.exists(self.path):
            os.remove(self.path)


#  The xlit command (with --xlit-threads, at most that many threads for the
#  pipelines and for their compilation).
def xlit_command(args):
    command = [args.xlit, '--transforms-dir=' + args.transforms_dir]
    if args.xlit_threads:
        command += ['--thread-num=%d' % args.xlit_threads, '--compile-threads=%d' % args.xlit_threads]
    return command


def file_name(name):
    return name.replace('/', '%') + '.txt'


def list_transforms(args):
    out = subprocess.run(xlit_command(args) + ['--list-transforms'],
                         capture_output=True, text=True, check=True).stdout
    entries = collections.OrderedDict()
    for line in out.splitlines():
        if not line.strip():
            continue
        fields = [f.strip() for f in line.split('  ')]
        name, rest = fields[0], fields[1:]
        info = [f for f in rest if f.startswith('[') and f not in ('[built-in]', '[internal]')]
        entries[name] = dict(
            name=name,
            builtin='[built-in]' in rest,
            internal='[internal]' in rest,
            file=os.path.basename(info[0][1:-1].split(',')[0]) if info else '',
            backward=bool(info) and 'backward' in info[0],
            aliases=[f for f in rest if not f.startswith('[')])
    return entries


#  The transforms of entries to plan again (all, without previous results): the
#  selected ones, and the ones the previous results do not have (or whose plan is
#  missing).  (The transforms that use them are planned again only where their
#  status changes: see plan_with_users.)
def select(args, entries, previous):
    if previous is None:
        return list(entries)
    index = {}
    for name, e in entries.items():
        for n in [name] + e['aliases']:
            index.setdefault(n.lower(), name)
    chosen = set()
    for n in args.only or []:
        if n.lower() not in index:
            sys.exit('xlit_coverage.py: unknown transform ' + n)
        chosen.add(index[n.lower()])
    if args.builtins:
        chosen |= {name for name, e in entries.items() if e['builtin']}
    if args.blocked:
        chosen |= {name for name, e in previous.items() if name in entries and not e['implementable']}
    plans = os.path.join(args.out, 'plans')
    chosen |= {name for name in entries
               if name not in previous or not os.path.exists(os.path.join(plans, file_name(name)))}
    return [name for name in entries if name in chosen]


#  Plan the transforms of names; with previous results, also the transforms that
#  use (directly) one whose exit status of xlit --plan changed, whose own status
#  depends on it, and so on.  Returns all the transforms planned.
def plan_with_users(args, entries, names, previous):
    run_plans(args, entries, names)
    if previous is None:
        return names
    users = collections.defaultdict(set)
    for name, e in previous.items():
        for u in e.get('uses', []):
            users[u].add(name)
    planned, batch = list(names), names
    while batch:
        changed = [n for n in batch if n not in previous or entries[n]['rc'] != previous[n].get('rc')]
        batch = [u for u in entries if u not in planned and any(u in users[n] for n in changed)]
        if batch:
            print('xlit_coverage.py: planning %d transforms using ones whose status changed' % len(batch),
                  file=sys.stderr)
            run_plans(args, entries, batch)
            planned += batch
    return planned


def run_plans(args, entries, names):
    plans = os.path.join(args.out, 'plans')
    os.makedirs(plans, exist_ok=True)

    def run(name):
        path = os.path.join(plans, file_name(name))
        if args.progress.has('plan', name) and os.path.exists(path):
            return name, args.progress.get('plan', name)
        try:
            r = subprocess.run(xlit_command(args) + ['--plan', name],
                               capture_output=True, timeout=args.timeout)
            text, rc = (r.stdout + r.stderr).decode('utf-8', 'replace'), r.returncode
        except subprocess.TimeoutExpired:
            text, rc = 'timeout\n', None
        with open(path, 'w', encoding='utf-8') as f:
            f.write(text)
        args.progress.put('plan', name, rc)
        return name, rc

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as ex:
        for name, rc in ex.map(run, names):
            entries[name]['rc'] = rc


#  The kernel counts of the transforms of names (see xlit --kernel-counts):
#  with xlit's default plans (with shape groups, where they take fewer
#  kernels, see doc/xlit.md §5.6), and with the regular plans
#  only (--apply-shape-groups=0, in kernels-regular/).
def run_kernel_counts(args, entries, names, regular=False):
    key = 'kernels_regular' if regular else 'kernels'
    kernels = os.path.join(args.out, 'kernels-regular' if regular else 'kernels')
    os.makedirs(kernels, exist_ok=True)

    def run(name):
        path = os.path.join(kernels, file_name(name))
        if args.progress.has(key, name) and os.path.exists(path):
            return name, args.progress.get(key, name)
        try:
            r = subprocess.run(xlit_command(args) + (['--apply-shape-groups=0'] if regular else []) + ['--kernel-counts', name],
                               capture_output=True, timeout=args.timeout)
            text = (r.stdout + r.stderr).decode('utf-8', 'replace')
        except subprocess.TimeoutExpired:
            text = 'timeout\n'
        with open(path, 'w', encoding='utf-8') as f:
            f.write(text)
        counts = parse_kernel_counts(text)
        args.progress.put(key, name, counts)
        return name, counts

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as ex:
        for name, counts in ex.map(run, names):
            entries[name][key] = counts


#  groups, rules, group_kernels, kernels (the last two None if the pipeline
#  was not built), and the rules and kernels of each group; None if xlit
#  reported no counts.
def parse_kernel_counts(text):
    counts = None
    per_group = []
    for line in text.splitlines():
        m = re.match(r'group \d+: (\d+) rules, (\d+) kernels$', line)
        if m:
            per_group.append([int(m.group(1)), int(m.group(2))])
        m = re.match(r'total: (\d+) groups, (\d+) rules(?:, (\d+) group kernels, (\d+) kernels)?(?: \(direct pipeline\))?$', line)
        if m:
            counts = dict(groups=int(m.group(1)), rules=int(m.group(2)),
                          group_kernels=int(m.group(3)) if m.group(3) else None,
                          kernels=int(m.group(4)) if m.group(4) else None)
    if counts is not None:
        counts['per_group'] = per_group
    return counts


#  The transforms whose kernels are counted again: those of names, and the
#  transforms that use them, directly or not.
def with_users(entries, names):
    users = collections.defaultdict(set)
    for name, e in entries.items():
        for u in e.get('uses', []):
            users[u].add(name)
    result, todo = set(names), list(names)
    while todo:
        for u in users[todo.pop()]:
            if u not in result:
                result.add(u)
                todo.append(u)
    return [n for n in entries if n in result]


#  The text to replace of a printed conversion rule (without contexts).
def rule_text(rule):
    lhs = rule.split('→')[0]
    parts = re.split(r' \{ ', lhs, maxsplit=1)
    text = parts[-1]
    if len(parts) > 1 or ' } ' in text:
        text = re.split(r'(?:^| )\} ', text)[0]
    return text.strip()


def classify_problem(p):
    if p.startswith('built-in transform'):
        return 'B-builtin'
    if p.startswith('filtered transform'):
        return 'F-filtered-transform-rule'
    if 'within a filtered transform' in p:
        return 'F-transform-in-filtered'
    if p.startswith('rules not loaded'):
        return 'P-parse/semantic'
    if p.startswith('recursive'):
        return 'X-recursive'
    if 'order dependent' in p:
        return 'O-order-dependent'
    if '(may match within the text of' in p:
        return 'S-match-within-string-rule'
    if 'ends with a repetition followed by an after context' in p:
        return 'T-repetition'
    if ('may overlap this SingleCaptureDoubleReplacement rule' in p or 'may overlap this capture rule' in p
            or 'may overlap this MultipleCaptureMultipleReplacement rule' in p):
        return 'T-capture-overlap'
    if '(a MultipleCaptureMultipleReplacement rule, but' in p:
        return 'T-capture-pattern'
    if '(an insertion rule, but' in p:
        return 'T-insertion'
    if 'does not support in lookaheads' in p:
        return 'E-engine-lookahead'
    if 'is expanded for a longer replacement' in p:
        return 'S-expanded-nonfinal'
    if '(the result has text to revisit)' in p:
        return 'C-revisit'
    if '(a rule deferred after the BeforeCaptureCopy rules of its group, but' in p:
        return 'R-backref'
    if '(the result is not a fixed string)' in p:
        rhs = p.split('→')[-1]
        if '&' in rhs:
            return 'R-funcall'
        if re.search(r'\$[0-9]', rhs):
            return 'R-backref'
        return 'R-other'
    if 'includes the text boundary' in p:
        return 'T-boundary'
    if '(the text to replace is not a fixed-length' in p:
        text = rule_text(p)
        if text == '':
            return 'T-insertion'
        if re.search(r'\[[^\]]*\{', text):
            return 'T-setstrings'
        if re.search(r'(?<!\\)[+*?]', text):
            return 'T-repetition'
        return 'T-variable'
    return 'Z-other'


def classify(args, entries):
    index = {}
    for name, e in entries.items():
        for n in [name] + e['aliases']:
            index.setdefault(n.lower(), name)
    #  Names may mix the forms of the scripts of the names of a transform (as
    #  ::Hira-Latin ; for Hira-Latn, also Hiragana-Latin), which xlit resolves:
    #  the components of the names of each transform with the same form (source,
    #  target, variant) are taken as equivalent.
    equivalent = {}
    def representative(c):
        while equivalent.get(c, c) != c:
            c = equivalent[c]
        return c
    def parts(n):
        return re.split(r'([-/])', n.lower())
    for name, e in entries.items():
        names = [parts(n) for n in [name] + e['aliases']]
        for other in names[1:]:
            if len(other) != len(names[0]) or other[1::2] != names[0][1::2]:
                continue
            for a, b in zip(names[0][0::2], other[0::2]):
                ra, rb = representative(a), representative(b)
                if ra != rb:
                    equivalent[rb] = ra
    def normalized(n):
        return ''.join(c if i % 2 else representative(c) for i, c in enumerate(parts(n)))
    for name, e in entries.items():
        for n in [name] + e['aliases']:
            index.setdefault(normalized(n), name)

    def resolve(tid):
        k = re.sub(r'\(\s*\)$', '', tid.strip().lower())
        for key in (k, normalized(k)):
            if key in index:
                return index[key]
        if '-' not in k.split('/')[0]:
            return index.get('any-' + k)
        return None

    for name, e in entries.items():
        with open(os.path.join(args.out, 'plans', file_name(name)), encoding='utf-8') as f:
            lines = f.read().splitlines()
        own, uses = collections.Counter(), set()
        if e['rc'] not in (0, 2):
            own['X-analysis-failed'] += 1
        #  The string rule overlaps of each conversion group.
        groups = []
        for line in lines:
            m = re.match(r'    string rule overlaps: (\d+) pairs \((\d+) one-way, (\d+) two-way, (\d+) self\); (.*)$', line)
            if m:
                verdict = m.group(5)
                g = dict(pairs=int(m.group(1)), one_way=int(m.group(2)), two_way=int(m.group(3)), self=int(m.group(4)))
                if verdict.startswith('single pass'):
                    g['verdict'] = 'single-pass'
                    g['stages'] = int(re.search(r'in (\d+) stages', verdict).group(1))
                elif g['two_way']:
                    g['verdict'] = 'two-way'
                elif re.match(r'(not single pass|selected sequentially): self-overlaps', verdict):
                    g['verdict'] = 'self'
                    g['stages'] = int(re.search(r'in (\d+) stages', verdict).group(1))
                else:
                    g['verdict'] = 'cycle'
                    m = re.search(r'cycle of (\d+)', verdict)
                    g['cycle'] = int(m.group(1)) if m else 0
                groups.append(g)
        e['overlap_groups'] = groups
        w2b = {'two-way': 'S-overlap-two-way', 'self': 'S-overlap-self', 'cycle': 'S-overlap-cycle', 'single-pass': 'S-overlap-single-pass'}
        verdicts = {g['verdict'] for g in groups}
        w2b_class = next((w2b[v] for v in ('two-way', 'self', 'cycle', 'single-pass') if v in verdicts),
                         'S-match-within-string-rule')
        for line in lines:
            if line.startswith('  transform '):
                #  (The name is last, but for a note in parentheses: a built-in
                #  applied by ICU, or the segments of the transform applied by
                #  its shape groups.)
                used = resolve(re.sub(r' \([^()]*\)$', '', line).split()[-1])
                if used:
                    uses.add(used)
                else:
                    own['X-unknown-transform'] += 1
            elif line.startswith('  problem: '):
                p = line[len('  problem: '):]
                if not p.startswith(('unimplemented transform', 'unknown transform')):
                    c = classify_problem(p)
                    own[w2b_class if c == 'S-match-within-string-rule' else c] += 1
        e['own'] = dict(own)
        e['uses'] = sorted(uses)
        e['warnings'] = sum(1 for line in lines if line.startswith('    warning:'))

    memo = {}

    def closure(name, stack=()):
        if name in memo:
            return memo[name]
        if name in stack:
            return set()
        classes = set(entries[name]['own'])
        for u in entries[name]['uses']:
            classes |= closure(u, stack + (name,))
        memo[name] = classes
        return classes

    for name, e in entries.items():
        e['classes'] = sorted(closure(name))
        e['work'] = sorted({CLASS_TO_ITEM.get(c, 'analysis scale') for c in e['classes']})
        e['implementable'] = e['rc'] == 0


#  The test files of all the transforms are listed; those of the transforms of
#  names (all, by default) are run, and the results of the others are those of
#  previous (if they are still implementable).
def run_tests(args, entries, names=None, previous=None):
    index = {}
    for name, e in entries.items():
        for n in [name] + e['aliases']:
            index.setdefault(n.lower(), name)
    names = set(entries) if names is None else set(names)
    tests = os.path.join(args.out, 'tests')
    os.makedirs(tests, exist_ok=True)
    for f in sorted(os.listdir(args.test_data)):
        if not f.endswith('.txt'):
            continue
        name = index.get(f[:-4].lower())
        if name is None:
            continue
        e = entries[name]
        e.setdefault('tests', []).append(f)
        if not e['implementable']:
            continue
        if name not in names:
            old = (previous or {}).get(name, {}).get('test_results', {}).get(f)
            if old is not None:
                e.setdefault('test_results', {})[f] = old
                continue
        if args.progress.has('test', name, f):
            e.setdefault('test_results', {})[f] = args.progress.get('test', name, f)
            continue
        with open(os.path.join(args.test_data, f), encoding='utf-8') as t:
            pairs = [l.rstrip('\n').split('\t') for l in t if '\t' in l and not l.startswith('#')]
        src = os.path.join(tests, f)
        with open(src, 'w', encoding='utf-8') as t:
            t.write(''.join(p[0] + '\n' for p in pairs))
        try:
            r = subprocess.run(xlit_command(args) + [name, src],
                               capture_output=True, timeout=args.timeout)
        except subprocess.TimeoutExpired:
            e.setdefault('test_results', {})[f] = dict(total=len(pairs), failed=len(pairs), timeout=True)
            args.progress.put('test', name, e['test_results'][f], f)
            continue
        out = r.stdout.decode('utf-8', 'replace').split('\n')
        failing = [i for i, p in enumerate(pairs) if i >= len(out) or out[i] != p[1]]
        results = {i: out[i] if i < len(out) else None for i in failing}
        # Each case is a text of its own: in the text of all the cases, one per
        # line, a context may see the line break instead of the text boundary.
        # The failing cases are run again, each as a text (xlit --lines, which
        # runs the pipeline once per line, too slowly for all the cases).
        if failing:
            retry = src + '.failing'
            with open(retry, 'w', encoding='utf-8') as t:
                t.write(''.join(pairs[i][0] + '\n' for i in failing))
            try:
                r = subprocess.run(xlit_command(args) + ['--lines', name, retry],
                                   capture_output=True, timeout=args.timeout)
                out = r.stdout.decode('utf-8', 'replace').split('\n')
                results = {i: out[k] if k < len(out) else None for k, i in enumerate(failing)}
                failing = [i for i in failing if results[i] != pairs[i][1]]
            except subprocess.TimeoutExpired:
                pass
        # A case that fails where xlit gives ICU's result (the transform made
        # by ICU from the same rules, xlit --use-ICU) is a discrepancy: the
        # test data disagrees with the rules, xlit and ICU.
        discrepant = discrepancies(args, name, src, pairs, failing, results)
        e.setdefault('test_results', {})[f] = dict(total=len(pairs), failed=len(failing) - len(discrepant),
                                                   discrepant=len(discrepant))
        args.progress.put('test', name, e['test_results'][f], f)


#  The failing cases (indexes in pairs) whose results by xlit (results) are
#  ICU's, each case run as a text (xlit --use-ICU --lines); none if xlit is
#  built without ICU.
def discrepancies(args, name, src, pairs, failing, results):
    if not failing:
        return []
    cases = src + '.icu'
    with open(cases, 'w', encoding='utf-8') as t:
        t.write(''.join(pairs[i][0] + '\n' for i in failing))
    try:
        r = subprocess.run(xlit_command(args) + ['--use-ICU=.*', '--lines', name, cases],
                           capture_output=True, timeout=args.timeout)
    except subprocess.TimeoutExpired:
        return []
    if r.returncode != 0:
        return []
    out = r.stdout.decode('utf-8', 'replace').split('\n')
    return [i for k, i in enumerate(failing) if k < len(out) and results.get(i) == out[k]]


#  A test file's results: failed/total, and the discrepancies (see run_tests).
def test_result(f, r):
    return '%s %d/%d%s' % (f, r['failed'], r['total'], ', %d discrepant' % r['discrepant'] if r.get('discrepant') else '')


def summary(entries):
    md = []
    pops = populations(entries)
    builtins = [e for e in entries.values() if e['builtin']]
    md.append('## Built-in transforms\n')
    md.append('%d built-in names, %d implemented: %s\n' % (
        len(builtins), sum(e['implementable'] for e in builtins),
        ', '.join(e['name'] for e in builtins if e['implementable'])))
    md.append('Not implemented: %s\n' % (', '.join(e['name'] for e in builtins if not e['implementable']) or 'none'))
    for label, pop in pops:
        md.append('## %s transforms: %d\n' % (label.capitalize(), len(pop)))
        md.append('Implementable now: %d\n' % sum(e['implementable'] for e in pop))
        md.append('| Work item | needed by (transitively) | the only blocker of | cumulative implementable (greedy order) |')
        md.append('|---|---:|---:|---:|')
        for w, cum in greedy_order(pop):
            md.append('| %s | %d | %d | %d |' % (w, sum(1 for e in pop if w in e['work']),
                                                sum(1 for e in pop if e['work'] == [w]), cum))
        md.append('')
    md.append('## Problem classes (all CLDR-defined transforms)\n')
    md.append('| Class | work item | transforms with own problems | transforms needing (transitively) | problem rules |')
    md.append('|---|---|---:|---:|---:|')
    pop = pops[0][1]
    classes = sorted({c for e in pop for c in e['classes']}, key=lambda c: (list(WORK_ITEMS).index(CLASS_TO_ITEM.get(c, 'analysis scale')), c))
    for c in classes:
        md.append('| %s | %s | %d | %d | %d |' % (c, CLASS_TO_ITEM.get(c, 'analysis scale'),
                                                sum(1 for e in pop if c in e['own']),
                                                sum(1 for e in pop if c in e['classes']),
                                                sum(e['own'].get(c, 0) for e in pop)))
    md.append('')
    md.append('## String rule overlaps\n')
    md.append('The conversion groups (of all CLDR-defined transforms, each group counted once per transform) '
              'whose string rules overlap, by verdict (see ldml::StringRuleOverlaps).\n')
    groups = [(e['name'], g) for e in pop for g in e.get('overlap_groups', [])]
    md.append('| verdict | groups | transforms | one-way pairs | two-way pairs | self-overlaps |')
    md.append('|---|---:|---:|---:|---:|---:|')
    for v in ('single-pass', 'cycle', 'self', 'two-way'):
        gs = [g for _, g in groups if g['verdict'] == v]
        md.append('| %s | %d | %d | %d | %d | %d |' % (v, len(gs), len({n for n, g in groups if g['verdict'] == v}),
                                                      sum(g['one_way'] for g in gs), sum(g['two_way'] for g in gs),
                                                      sum(g['self'] for g in gs)))
    for v, label in (('single-pass', 'the single-pass groups'), ('self', 'the self-overlap groups, apart from their self-overlaps')):
        stages = collections.Counter(g['stages'] for _, g in groups if g['verdict'] == v)
        md.append('\nStages of %s: %s\n' % (label, ', '.join('%d stages: %d groups' % kv for kv in sorted(stages.items()))))
    cycles = collections.Counter(g['cycle'] for _, g in groups if g['verdict'] == 'cycle')
    if cycles:
        md.append('Cycles of the cyclic groups (one-way, not only self-overlaps): %s\n' %
                  ', '.join('%d rules: %d groups' % kv for kv in sorted(cycles.items())))
    md.append('## Transforms\n')
    md.append('Status: **ok** implementable; otherwise the work items needed (own problems and those of the '
              'transforms used).  Tests: CLDR test files (failed/total cases for implementable transforms, and the '
              'discrepant cases: those where the test data disagrees with the rules, xlit and ICU).  '
              'Groups, rules: the conversion groups of the transform\'s own rules (not of the transforms it uses), '
              'and their rules (as planned: without the rules reported as problems).  Group kernels: the kernels '
              'of these groups; kernels: of the whole transform, including its filters and the transforms it '
              'uses, transitively (xlit --kernel-counts; implementable transforms only).  These are counted '
              'with xlit\'s default plans (--apply-shape-groups=1: each segment by its shape groups where they '
              'take fewer kernels, see [xlit.md](xlit.md) §5.6); '
              'regular kernels: of the whole transform with the regular plans only (--apply-shape-groups=0), '
              'where they differ.  The tests are run with the default plans.\n')
    md.append('| Transform | file | status | own problem classes (rules) | uses | tests | groups | rules | group kernels | kernels | regular kernels |')
    md.append('|---|---|---|---|---|---|---:|---:|---:|---:|---:|')
    for e in sorted(entries.values(), key=lambda e: (e['builtin'], e['name'].lower())):
        status = '**ok**' if e['implementable'] else ', '.join(e['work']) or '?'
        own = ', '.join('%s (%d)' % (c, n) for c, n in sorted(e['own'].items()))
        tests = ', '.join(test_result(f, r) for f, r in e.get('test_results', {}).items()) \
            or ', '.join(e.get('tests', []))
        k = e.get('kernels') or {}
        regular = (e.get('kernels_regular') or {}).get('kernels')
        cell = lambda v: '' if v is None else str(v)
        md.append('| %s%s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s |' % (
            e['name'], ' (internal)' if e['internal'] else '', e['file'] or 'built-in', status, own,
            ', '.join(e['uses']), tests, cell(k.get('groups')), cell(k.get('rules')),
            cell(k.get('group_kernels')), cell(k.get('kernels')),
            cell(regular) if regular != k.get('kernels') else ''))
    return '\n'.join(md) + '\n'


def git_info(path, ignore=()):
    def git(*a):
        r = subprocess.run(['git', '-C', path] + list(a), capture_output=True, text=True)
        return r.stdout.strip() if r.returncode == 0 else None
    commit = git('rev-parse', '--short=9', 'HEAD')
    if commit is None:
        return None
    return dict(commit=commit, branch=git('rev-parse', '--abbrev-ref', 'HEAD'),
                dirty=bool(git('status', '--porcelain', '--untracked-files=no', '--', '.',
                               *[':!' + p for p in ignore])))


#  The xlit source (the repository of this script), and the CLDR data.
def source_info(args):
    def directory(d):
        if not d:
            return None
        d = os.path.realpath(os.path.expanduser(d))
        return dict(path=d, git=git_info(d))
    #  The documentation and this script do not change xlit.
    here = os.path.dirname(os.path.realpath(__file__))
    root = git_info(here) and subprocess.run(['git', '-C', here, 'rev-parse', '--show-toplevel'],
                                             capture_output=True, text=True).stdout.strip()
    ignore = ['doc', os.path.relpath(os.path.realpath(__file__), root)] if root else []
    return dict(xlit=git_info(root or here, ignore),
                transforms_dir=directory(args.transforms_dir), test_data=directory(args.test_data))


def describe_commit(g):
    if not g:
        return 'unknown commit'
    return '`%s`%s' % (g['commit'], ' (with uncommitted changes)' if g['dirty'] else '')


#  The populations of the summary, and the greedy order of the work items for one.
def populations(entries):
    return [('all CLDR-defined', [e for e in entries.values() if not e['builtin']]),
            ('public CLDR-defined (not internal)', [e for e in entries.values() if not e['builtin'] and not e['internal']])]


def greedy_order(pop):
    solved, remaining, order = set(), set(WORK_ITEMS), []
    while remaining:
        best = max(sorted(remaining), key=lambda w: sum(1 for e in pop if set(e['work']) <= solved | {w}))
        solved.add(best)
        remaining.remove(best)
        order.append((best, sum(1 for e in pop if set(e['work']) <= solved)))
    return order


def totals(entries):
    t = collections.OrderedDict()
    t['built-in'] = sum(e['implementable'] for e in entries.values() if e['builtin'])
    for label, pop in populations(entries):
        t[label] = sum(e['implementable'] for e in pop)
    pop = populations(entries)[0][1]
    for w in WORK_ITEMS:
        t[w + ': needed by'] = sum(1 for e in pop if w in e['work'])
        t[w + ': only blocker of'] = sum(1 for e in pop if e['work'] == [w])
    t['failing test cases'] = sum(r['failed'] for e in entries.values() for r in e.get('test_results', {}).values())
    t['discrepant test cases'] = sum(r.get('discrepant', 0) for e in entries.values() for r in e.get('test_results', {}).values())
    return t


def status_of(e):
    return 'ok' if e['implementable'] else ', '.join(e['work']) or '?'


#  What changed from the previous results: transforms added and removed, status,
#  own problem classes and test results, and the totals.
def changes(previous, entries, names, meta):
    md = ['# Coverage changes\n',
          'Run of %s: xlit %s; %d transforms planned again: %s\n' % (
              meta['runs'][-1]['date'], describe_commit(meta['source']['xlit']), len(names), ', '.join(names) or 'none')]
    added = [n for n in entries if n not in previous]
    removed = [n for n in previous if n not in entries]
    if added:
        md.append('New transforms: %s\n' % ', '.join(added))
    if removed:
        md.append('Transforms no longer known: %s\n' % ', '.join(removed))
    rows = []
    for name, e in entries.items():
        old = previous.get(name)
        if old is None:
            continue
        diffs = []
        if status_of(old) != status_of(e):
            diffs.append('status %s → %s' % (status_of(old), status_of(e)))
        if old.get('own', {}) != e['own']:
            fmt = lambda own: ', '.join('%s (%d)' % kv for kv in sorted(own.items())) or 'none'
            diffs.append('own problems %s → %s' % (fmt(old.get('own', {})), fmt(e['own'])))
        ko, kn = (old.get('kernels') or {}).get('kernels'), (e.get('kernels') or {}).get('kernels')
        if ko != kn and (ko is not None or kn is not None):
            diffs.append('kernels %s → %s' % (ko if ko is not None else 'none', kn if kn is not None else 'none'))
        for f in sorted(set(old.get('test_results', {})) | set(e.get('test_results', {}))):
            a, b = old.get('test_results', {}).get(f), e.get('test_results', {}).get(f)
            fmt = lambda r: '%d/%d failed%s' % (r['failed'], r['total'], ', %d discrepant' % r['discrepant']
                                                 if r.get('discrepant') else '') if r else 'not run'
            if a != b:
                diffs.append('%s %s → %s' % (f, fmt(a), fmt(b)))
        if diffs:
            rows.append('| %s | %s |' % (name, '; '.join(diffs)))
    md.append('## Transforms\n')
    md += (['| Transform | changes |', '|---|---|'] + rows) if rows else ['No changes.']
    md.append('\n## Totals\n')
    md += ['| | before | after |', '|---|---:|---:|']
    before, after = totals(previous), totals(entries)
    for k in after:
        if before.get(k) != after[k] or not k.endswith((': needed by', ': only blocker of')):
            md.append('| %s | %s | %s |' % (k, before.get(k, ''), after[k]))
    return '\n'.join(md) + '\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--xlit', required=True)
    ap.add_argument('--transforms-dir', required=True)
    ap.add_argument('--test-data')
    ap.add_argument('--jobs', type=int, default=2)
    ap.add_argument('--timeout', type=int, default=1200)
    ap.add_argument('--xlit-threads', type=int, metavar='N',
                    help='at most N threads for each xlit run (its pipelines and their compilation)')
    ap.add_argument('--out', default='xlit-coverage')
    ap.add_argument('--update', action='store_true', help='keep the previous results in --out; plan and test only the selected transforms')
    ap.add_argument('--only', nargs='+', metavar='NAME', help='with --update: these transforms')
    ap.add_argument('--builtins', action='store_true', help='with --update: all the built-in transforms')
    ap.add_argument('--blocked', action='store_true', help='with --update: all the transforms not implementable before')
    ap.add_argument('--force', action='store_true', help='with --update: accept directories other than those of the previous results')
    ap.add_argument('--no-kernel-counts', action='store_true',
                    help='do not count kernels (keep the previous counts with --update)')
    ap.add_argument('--no-resume', action='store_true',
                    help='do not resume an interrupted run from <out>/progress.jsonl (start it afresh)')
    args = ap.parse_args()
    if (args.only or args.builtins or args.blocked or args.force) and not args.update:
        ap.error('--only, --builtins, --blocked and --force apply to --update')
    os.makedirs(args.out, exist_ok=True)
    meta_path = os.path.join(args.out, 'coverage-meta.json')
    source = source_info(args)
    previous, meta = None, None
    if args.update:
        with open(os.path.join(args.out, 'coverage.json'), encoding='utf-8') as f:
            previous = json.load(f, object_pairs_hook=collections.OrderedDict)
        if os.path.exists(meta_path):
            with open(meta_path, encoding='utf-8') as f:
                meta = json.load(f)
            for key in ('transforms_dir', 'test_data'):
                old, new = meta['source'].get(key), source[key]
                if (old and old['path']) != (new and new['path']) and not args.force:
                    sys.exit('xlit_coverage.py: --%s %s differs from %s of the previous results (use --force)'
                             % (key.replace('_', '-'), new and new['path'], old and old['path']))
        else:
            print('xlit_coverage.py: no %s; assuming the previous results used these directories' % meta_path,
                  file=sys.stderr)
    args.progress = Progress(args)
    entries = list_transforms(args)
    names = select(args, entries, previous)
    print('xlit_coverage.py: planning %d transforms' % len(names), file=sys.stderr)
    if previous is not None:
        for name in entries:
            if name not in names:
                entries[name]['rc'] = previous[name]['rc']
    names = plan_with_users(args, entries, names, previous)
    classify(args, entries)
    today = datetime.date.today().isoformat()
    checked = dict(xlit=source['xlit'] and source['xlit']['commit'], date=today)
    for name, e in entries.items():
        if name in names:
            e['checked'] = checked
        elif 'checked' in previous[name]:
            e['checked'] = previous[name]['checked']
    #  (With --update, also the transforms the previous results have no counts for.)
    counted = [] if args.no_kernel_counts else list(entries) if previous is None else \
        with_users(entries, list(names) + [n for n in entries if 'kernels' not in previous.get(n, {})])
    if previous is not None:
        for name, e in entries.items():
            for key in ('kernels', 'kernels_regular'):
                if name not in counted and name in previous and key in previous[name]:
                    e[key] = previous[name][key]
    if counted:
        print('xlit_coverage.py: counting the kernels of %d transforms' % len(counted), file=sys.stderr)
        run_kernel_counts(args, entries, counted)
        run_kernel_counts(args, entries, counted, regular=True)
    if args.test_data:
        run_tests(args, entries, names, previous)
    elif previous is not None:
        for name, e in entries.items():
            for key in ('tests', 'test_results'):
                if key in previous[name] and (key == 'tests' or (name not in names and e['implementable'])):
                    e[key] = previous[name][key]
    run = dict(date=today, xlit=source['xlit'], mode='update' if args.update else 'full',
               planned=len(names), selected=names if args.update else 'all', kernel_counts=len(counted))
    meta = dict(source=source, runs=(meta['runs'] if meta else []) + [run])
    with open(os.path.join(args.out, 'coverage.json'), 'w', encoding='utf-8') as f:
        json.dump(entries, f, indent=1, ensure_ascii=False)
    with open(os.path.join(args.out, 'coverage.md'), 'w', encoding='utf-8') as f:
        f.write(summary(entries))
    with open(meta_path, 'w', encoding='utf-8') as f:
        json.dump(meta, f, indent=1, ensure_ascii=False)
    if previous is not None:
        with open(os.path.join(args.out, 'changes.md'), 'w', encoding='utf-8') as f:
            f.write(changes(previous, entries, names, meta))
    args.progress.finish()


if __name__ == '__main__':
    main()
