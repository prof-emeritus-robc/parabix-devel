#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

#  xlit_survey_lib.py: what the xlit surveys share (xlit_survey.py,
#  icu4j_compare.py): the inputs (QA/xlit/TestData), the transforms and their
#  plans, timed runs and their outputs, the passes and their results, and the
#  ICU runners (ICU4CRun.cpp, ICU4JRun.java).

import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import time

from icu_run_cache import digest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
INPUTS = os.path.join(ROOT, 'QA/xlit/TestData/inputs.json')


def file_name(name):
    return name.replace('/', '%')


def list_transforms(xlit):
    out = subprocess.run([xlit, '--list-transforms'], capture_output=True, text=True, check=True).stdout
    entries = {}
    for line in out.splitlines():
        if not line.strip():
            continue
        fields = [f.strip() for f in line.split('  ')]
        info = [f for f in fields[1:] if f.startswith('[') and f not in ('[built-in]', '[internal]')]
        entries[fields[0]] = dict(builtin='[built-in]' in fields[1:],
                                  file=info[0][1:-1].split(',')[0] if info else '',
                                  backward=bool(info) and 'backward' in info[0],
                                  aliases=[f for f in fields[1:] if not f.startswith('[')])
    return entries


def decode_xml_text(s):
    #  As ldml::decodeXMLText: CDATA verbatim, comments dropped, five entities.
    out, i = [], 0
    ent = dict(lt='<', gt='>', amp='&', quot='"', apos="'")
    while i < len(s):
        if s.startswith('<![CDATA[', i):
            end = s.index(']]>', i + 9)
            out.append(s[i + 9:end])
            i = end + 3
        elif s.startswith('<!--', i):
            i = s.index('-->', i + 4) + 3
        elif s[i] == '&':
            semi = s.index(';', i)
            out.append(ent[s[i + 1:semi]])
            i = semi + 1
        else:
            out.append(s[i])
            i += 1
    return ''.join(out)


def rule_text(path):
    #  The rules text of a CLDR file, as xlit's ruleText makes it (the <tRule>
    #  elements decoded and joined, each followed by a line end; see
    #  ldml::extractTRules), with ::Null ; written ::Null (Null) ; (which ICU
    #  can invert, in a transform made in reverse).
    xml = open(path, encoding='utf-8').read()
    parts, pos = [], 0
    while True:
        o = xml.find('<tRule', pos)
        if o < 0:
            break
        start = xml.find('>', o)
        if xml[start - 1] == '/':
            pos = start + 1
            continue
        end = xml.find('</tRule>', start)
        parts.append(decode_xml_text(xml[start + 1:end]))
        pos = end + 8
    text = ''.join(p + '\n' for p in parts)
    return re.sub(r'(^|\n)(\s*)::\s*[Nn]ull\s*;', r'\1\2::Null (Null);', text)


ANNOTATION = re.compile(r' \((segment|by|see|applied)[^()]*\)$')


def plan_steps(xlit, out, name):
    path = os.path.join(out, 'plans', file_name(name) + '.txt')
    if not os.path.exists(path):
        r = subprocess.run([xlit, '--plan', name], capture_output=True, timeout=1200)
        with open(path, 'wb') as f:
            f.write(r.stdout + r.stderr)
    ids = []
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r'^  transform (.+)$', line.rstrip('\n'))
        if m:
            ids.append(ANNOTATION.sub('', m.group(1)).strip())
    return ids


def ecma_escape(name):
    return re.sub(r'([.^$|?*+()\[\]{}\\/])', r'\\\1', name)


#  The inputs of an inputs.json, their paths made absolute (relative to its
#  directory).
def load_inputs(path):
    with open(path) as f:
        inputs = json.load(f)
    d = os.path.dirname(os.path.abspath(path))
    for i in inputs.values():
        i['path'] = os.path.join(d, i['path'])
    return inputs


def timed(cmd, timeout, out_path=None):
    #  (seconds, returncode or 'timeout', stderr tail); stdout to out_path or discarded.
    out = open(out_path, 'wb') if out_path else subprocess.DEVNULL
    t = time.perf_counter()
    try:
        r = subprocess.run(cmd, stdout=out, stderr=subprocess.PIPE, timeout=timeout)
        rc, err = r.returncode, r.stderr.decode('utf-8', 'replace')[-400:]
    except subprocess.TimeoutExpired:
        rc, err = 'timeout', ''
    dt = time.perf_counter() - t
    if out_path:
        out.close()
    return dt, rc, err


def last_line(err):
    lines = [l for l in err.strip().splitlines() if l.strip()]
    return lines[-1] if lines else ''


#  A measured run of the whole input: its time, output digest and size, or the error.
#  With keep (a path prefix), the output of each run (both, for best of two) is
#  checked against the digest ref, or without ref against the first run's: an
#  output that differs is kept as keep + '.run<N>.out' and listed in
#  m['differ'].  With hold (a path), the first output, unless kept, is moved
#  there rather than deleted (the caller deletes or keeps it).
def measure(cmd, timeout, scratch, best_of_two=False, ref=None, keep=None, hold=None):
    path = os.path.join(scratch, 'output')
    path2 = path + '.2'
    t, rc, err = timed(cmd, timeout, path)
    if rc != 0:
        if os.path.exists(path):
            os.remove(path)
        return {'error': 'timeout > %d s' % timeout if rc == 'timeout' else '%s: %s' % (rc, last_line(err))}
    m = {'time': t}
    m['sha'], m['bytes'] = digest(path)
    expect = ref or m['sha']

    def check(run, out):
        sha, size = digest(out)
        if keep and sha != expect:
            os.makedirs(os.path.dirname(keep), exist_ok=True)
            dest = '%s.run%d.out' % (keep, run)
            shutil.move(out, dest)
            m.setdefault('differ', []).append({'run': run, 'sha': sha, 'bytes': size, 'file': dest})
    check(1, path)
    if best_of_two and t < 10:
        t2, rc2, _ = timed(cmd, timeout, path2 if keep else None)
        if rc2 == 0:
            m['time'] = min(t, t2)
            if keep:
                check(2, path2)
    for p in (path, path2):
        if os.path.exists(p):
            if p == path and hold:
                shutil.move(p, hold)
            else:
                os.remove(p)
    return m


def load_jsonl(path):
    if not os.path.exists(path):
        return []
    with open(path) as f:
        return [json.loads(l) for l in f if l.strip()]


def write_jsonl(path, rows):
    tmp = path + '.tmp'
    with open(tmp, 'w') as f:
        for r in rows:
            f.write(json.dumps(r, ensure_ascii=False) + '\n')
    os.replace(tmp, path)


def surveyed(r):
    return 'skipped' not in r and r['plan_rc'] == 0 and not r.get('icu_steps')


#  The files of the passes (xlit_survey.py pass) of a directory, in order.
def pass_files(out):
    found = []
    for fn in os.listdir(out):
        m = re.fullmatch(r'pass(\d+)\.jsonl', fn)
        if m:
            found.append((int(m.group(1)), os.path.join(out, fn)))
    return [p for _, p in sorted(found)]


#  The passes of a transform combined into one result: the result of the first
#  pass, with the least time of each measurement over the passes that gave its
#  output ('passes': their number; 'pass_differ': the measurements whose
#  output differs between passes).  An xlit run's 'run' is its least wall time
#  less its least warm time.
def combine_passes(rows):
    r = json.loads(json.dumps(rows[0]))
    r['passes'] = len(rows)
    if not surveyed(r):
        return r
    differ = []

    def least(ms, key):
        ms = [m for m in ms if isinstance(m, dict) and 'time' in m]
        if not ms:
            return None
        if any(m.get('sha') != ms[0].get('sha') for m in ms):
            differ.append(key)
        return min(m['time'] for m in ms if m.get('sha') == ms[0].get('sha'))

    t = least([x.get('uconv') for x in rows], 'uconv')
    if t is not None:
        r['uconv']['time'] = t
    xs = [x.get('xlit') or {} for x in rows]
    x = r.get('xlit') or {}
    for k in ('cold', 'warm'):
        v = [y[k] for y in xs if y.get(k) is not None]
        if v:
            x[k] = min(v)
    for k in ('t1', 't4'):
        if not isinstance(x.get(k), dict) or 'time' not in x[k]:
            continue
        ms = [y.get(k) for y in xs]
        x[k]['time'] = least(ms, 'xlit ' + k)
        x[k]['warm'] = min(m['warm'] for m in ms if isinstance(m, dict) and 'warm' in m)
        x[k]['run'] = max(x[k]['time'] - x[k]['warm'], 0.0)
        for m in ms[1:]:
            if isinstance(m, dict) and m.get('differ'):
                x[k].setdefault('differ', []).extend(m['differ'])
    if differ:
        r['pass_differ'] = differ
    return r


def geomean(v):
    return math.exp(sum(math.log(x) for x in v) / len(v)) if v else None


#  xlit --plan of a transform: (returncode, text).
def plan_text(xlit, name, extra=()):
    p = subprocess.run([xlit, '--plan'] + list(extra) + [name], capture_output=True, timeout=1200)
    return p.returncode, (p.stdout + p.stderr).decode('utf-8', 'replace')


#  The mode of a plan (its 'mode: ' line).
def plan_mode(text):
    return next((l.strip()[len('mode: '):] for l in text.splitlines() if l.strip().startswith('mode: ')), None)


#  The digest of a plan: of its text with the paths (of the rules files)
#  reduced to their file names, which do not depend on where the data is.
def plan_digest(text):
    norm = re.sub(r'/[^\s()]*/([^/\s()]+)', r'\1', text)
    return hashlib.sha256(norm.encode('utf-8')).hexdigest()[:16]


#  The plan text of a transform kept in <out>/plans/<name>.txt ('/' as '%'),
#  where plan_steps reads it.
def save_plan(out, name, text):
    d = os.path.join(out, 'plans')
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, name.replace('/', '%') + '.txt'), 'w', encoding='utf-8') as f:
        f.write(text)


#  The number of kernels of a transform (xlit --kernel-counts), or None.
def kernel_count(xlit, name):
    k = subprocess.run([xlit, '--kernel-counts', name], capture_output=True, timeout=1200)
    m = re.search(r'total: \d+ groups, \d+ rules(?:, \d+ group kernels, (\d+) kernels)?',
                  (k.stdout + k.stderr).decode('utf-8', 'replace'))
    return int(m.group(1)) if m and m.group(1) else None


#  ICU4CRun (ICU4CRun.cpp), compiled with cxx against the ICU installation of
#  prefix (<prefix>/include, <prefix>/lib) into directory, again when the
#  source is newer or the prefix is another: its path.
def build_icu4c_runner(prefix, cxx, directory):
    prefix = os.path.abspath(os.path.expanduser(prefix))
    os.makedirs(directory, exist_ok=True)
    src = os.path.join(HERE, 'ICU4CRun.cpp')
    binary = os.path.join(directory, 'ICU4CRun')
    stamp = binary + '.prefix'
    if (not os.path.exists(binary) or os.path.getmtime(binary) < os.path.getmtime(src)
            or not os.path.exists(stamp) or open(stamp).read() != prefix):
        lib = os.path.join(prefix, 'lib')
        subprocess.run([cxx, '-std=c++17', '-O2', '-I' + os.path.join(prefix, 'include'), src, '-L' + lib,
                        '-licui18n', '-licuuc', '-licudata', '-Wl,-rpath,' + lib, '-o', binary], check=True)
        with open(stamp, 'w') as f:
            f.write(prefix)
    return binary



#  The ICU runners: the commands of ICU4CRun and ICU4JRun applying a transform
#  made from its rules (the transforms its rules invoke registered from their
#  rules first, depth first, under the names by which they are invoked), or
#  ICU's own transform of a name (by_name); and the runs of the commands with
#  ICU4C or ICU4J.  args: xlit (for the transforms and their plans), out (the
#  rules files, plans and the compiled runners go there), java, javac,
#  icu4j_jar, cxx, icu4c_prefix.
class ICURunners:
    def __init__(self, args):
        self.args = args
        self.entries = list_transforms(args.xlit)
        self.index = {}
        #  The spellings of a source or target (Hira, Hiragana; Latn, Latin), learnt
        #  from the names of a transform of the form Source-Target.
        self.spellings = {}
        for name, e in self.entries.items():
            for n in [name] + e['aliases']:
                self.index.setdefault(n.lower(), name)
            for a in e['aliases']:
                if not (re.fullmatch(r'[A-Za-z_]+-[A-Za-z_]+', name) and re.fullmatch(r'[A-Za-z_]+-[A-Za-z_]+', a)):
                    continue    # (not BCP 47 IDs, variants)
                for u, v in zip(name.lower().split('-'), a.lower().split('-')):
                    if u != v:
                        self.spellings.setdefault(u, {u}).add(v)
                        self.spellings.setdefault(v, {v}).add(u)
        for d in ('plans', 'rules'):
            os.makedirs(os.path.join(args.out, d), exist_ok=True)
        self.rules_files = {}
        self.classes = os.path.join(args.out, 'classes')
        self.icu4j_ready = False
        self.icu4c_binary = None

    def lookup(self, id):
        k = id.lower()
        if k in self.index:
            return self.index[k]
        if '-' not in k and ('any-' + k) in self.index:
            return self.index['any-' + k]
        #  An ID mixing spellings (Hira-Latin): each side in each of its spellings.
        parts = k.split('-', 1)
        if len(parts) == 2:
            for a in self.spellings.get(parts[0], {parts[0]}):
                for b in self.spellings.get(parts[1], {parts[1]}):
                    if a + '-' + b in self.index:
                        return self.index[a + '-' + b]
        return None

    def rules_of(self, name):
        e = self.entries[name]
        key = (e['file'], e['backward'])
        if key not in self.rules_files:
            p = os.path.join(self.args.out, 'rules', os.path.basename(e['file'])[:-4] +
                             ('.backward' if e['backward'] else '') + '.txt')
            with open(p, 'w', encoding='utf-8') as f:
                f.write(rule_text(e['file']))
            self.rules_files[key] = p
        return self.rules_files[key]

    def steps(self, name):
        return plan_steps(self.args.xlit, self.args.out, name)

    #  The transforms a transform's rules invoke, directly or not (canonical names).
    def invoked(self, name, seen=None):
        seen = set() if seen is None else seen
        for id in self.steps(name):
            used = self.lookup(id)
            if used is not None and used not in seen:
                seen.add(used)
                if not self.entries[used]['builtin']:
                    self.invoked(used, seen)
        return seen

    def commands(self, name, inp, out, mode, by_name=None):
        if by_name is not None:
            return ['\t'.join(['NAME', by_name, inp, out, mode])]
        e = self.entries[name]
        if e['builtin']:
            return ['\t'.join(['NAME', name, inp, out, mode])]
        cmds, registered = [], set()

        def register(entry_name):
            for id in self.steps(entry_name):
                used = self.lookup(id)
                if used is None or self.entries[used]['builtin'] or id in registered:
                    continue
                registered.add(id)
                register(used)
                cmds.append('\t'.join(['REG', id, '1' if self.entries[used]['backward'] else '0', self.rules_of(used)]))

        register(name)
        cmds.append('\t'.join(['RULES', name, '1' if e['backward'] else '0', self.rules_of(name), inp, out, mode]))
        return cmds

    #  ICU4CRun, compiled when first needed (see build_icu4c_runner).
    def icu4c(self):
        if self.icu4c_binary is None:
            self.icu4c_binary = build_icu4c_runner(self.args.icu4c_prefix, self.args.cxx, self.classes)
        return self.icu4c_binary

    #  The command line of a tool running the commands (written to a file in
    #  scratch); single: the JVM on one processor (ICU4CRun is single-threaded).
    def command(self, tool, cmds, scratch, single):
        path = os.path.join(scratch, tool + '.cmds')
        with open(path, 'w', encoding='utf-8') as f:
            f.write('\n'.join(cmds) + '\n')
        if tool == 'icu4c':
            return [self.icu4c(), path]
        if not self.icu4j_ready:
            src = os.path.join(HERE, 'ICU4JRun.java')
            cls = os.path.join(self.classes, 'ICU4JRun.class')
            if not os.path.exists(cls) or os.path.getmtime(cls) < os.path.getmtime(src):
                os.makedirs(self.classes, exist_ok=True)
                subprocess.run([self.args.javac, '-cp', self.args.icu4j_jar, '-d', self.classes, src], check=True)
            self.icu4j_ready = True
        flags = ['-XX:ActiveProcessorCount=1', '-XX:+UseSerialGC'] if single else []
        return [self.args.java] + flags + ['-Xss64m', '-cp', self.args.icu4j_jar + os.pathsep + self.classes,
                                           'ICU4JRun', path]

    #  Runs the commands with ICU4C or ICU4J: (seconds, error or None).
    def run(self, tool, cmds, out, scratch, timeout, single=False):
        for p in (out, out + '.err'):
            if os.path.exists(p):
                os.remove(p)
        t, rc, err = timed(self.command(tool, cmds, scratch, single), timeout)
        if rc != 0:
            return t, 'timeout > %d s' % timeout if rc == 'timeout' else '%s %s: %s' % (tool, rc, last_line(err))
        if os.path.exists(out + '.err'):
            e = open(out + '.err').read().strip()
            os.remove(out + '.err')
            return t, e
        return t, None
