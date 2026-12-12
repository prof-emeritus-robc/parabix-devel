#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

#  icu_run_cache.py: the results of runs of uconv, ICU4C (xlit
#  --use-ICU=<transform>) and ICU4J (ICU4JRun.java) on an input, cached by
#  transform and input, so that the surveys run each of them once.
#
#  A directory per tool and version, <root>/<tool dir>-<version> (root default
#  QA/xlit/TestOutput): uconv-<ICU version of uconv --version>[+<tag>] (the
#  tag naming a modified uconv, e.g. uconv-79.1+ICU-22413 for the uconv of
#  ICU 79.1 with the fix of ICU-22413; --uconv-tag of the surveys),
#  ICU4C-<ICU version of xlit --version> (the ICU xlit --use-ICU loads) and
#  ICU4J-<Implementation-Version of the jar>.  In each, one file per
#  transform, <standard name>.json ('/' in the name written as '%', as
#  icu4j_compare.file_name does):
#      {"name": <standard name>,
#       "uconv_id": <the name by which uconv knows the transform, or null>
#                   (in the uconv directories),
#       "runs": [<run>, ...]}
#  a run being
#      {"tool": "uconv" | "icu4c" | "icu4j",
#       "args": the arguments that select the run, beyond the transform and the
#               input: uconv ["-x", <uconv ID>]; icu4c [] or ["--lines"];
#               icu4j [<ICU4JRun mode: "lines" | "pieces">] and, for ICU's own
#               data for the transform rather than the rules of the source
#               tree, "data=<ID>";
#       "input": the digest of the input file, "input_bytes", "input_file" (its
#               path, relative to the source tree when in it),
#       "sha", "bytes": the digest and size of the output (the digest of
#               xlit_icu_survey.py compare: SHA-256, first 16 hex digits),
#       "min_time": the least wall time (s) of the timed runs that gave this
#               output (absent if no run of it was timed),
#       "timings": the number of those runs,
#       "times": [[<wall time>, <when>], ...]: those runs (those made since
#               the cache recorded them),
#       "tool_path", "when": the program that made it, and when}
#  or, for a run that failed, {"tool", "args", "input", ..., "error": <text>}
#  and, for a timeout, "timeout": <s> (reused only with a timeout no longer).
#
#  A uconv directory records the uconv whose runs it holds, in uconv.json
#  ({"path", "sha"}: the binary and its digest); runs of another binary are
#  refused (a modified uconv reports the version of the ICU it is built on:
#  give it a tag of its own).  A directory made before uconv.json is taken to
#  be of the binary of its runs' tool_path.
#
#  Beyond the transform, the input and the version, the cache does not know
#  what the runs depend on (for icu4c and icu4j, the CLDR rules of the source
#  tree): after a change to these, refresh the transforms affected
#  (xlit_icu_survey.py update --only NAME ...).

import fcntl
import hashlib
import json
import os
import re
import subprocess
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CACHE_DIR = os.path.join(ROOT, 'QA', 'xlit', 'TestOutput')
TOOLS = ('uconv', 'icu4c', 'icu4j')
TOOL_DIRS = {'uconv': 'uconv', 'icu4c': 'ICU4C', 'icu4j': 'ICU4J'}


#  The versions of the tools.
def uconv_version(uconv, tag=None):
    out = subprocess.run([uconv, '--version'], capture_output=True, text=True).stdout
    m = re.search(r'ICU (\d+(?:\.\d+)*)', out)
    if m is None:
        raise RuntimeError('%s --version: no ICU version' % uconv)
    return m.group(1) + ('+' + tag if tag else '')


def xlit_icu_version(xlit):
    out = subprocess.run([xlit, '--version'], capture_output=True, text=True).stdout
    m = re.search(r'^ICU version (\S+)', out, re.M)
    if m is None:
        raise RuntimeError('%s --version: no ICU version (built without ICU, or before it reported it)' % xlit)
    return m.group(1)


def icu4j_version(jar):
    with zipfile.ZipFile(jar) as z:
        manifest = z.read('META-INF/MANIFEST.MF').decode('utf-8', 'replace')
    m = re.search(r'^Implementation-Version: *(\S+)', manifest, re.M)
    if m is None:
        raise RuntimeError('%s: no Implementation-Version' % jar)
    return m.group(1)


#  The directory name of a tool's runs: <tool dir>-<version>.
def version_dir(tool, version):
    return '%s-%s' % (TOOL_DIRS[tool], version)


#  An input path as recorded (relative to the source tree when in it), and back.
def recorded_path(path):
    p = os.path.abspath(path)
    return os.path.relpath(p, ROOT) if p.startswith(ROOT + os.sep) else p


def resolved_path(path):
    return os.path.join(ROOT, path)


def file_name(name):
    return name.replace('/', '%')


#  The digest of a file: SHA-256, the first 16 hex digits, and its size.
def digest(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()[:16], os.path.getsize(path)


_inputs = {}


#  The digest of an input file, computed once per process (while the file is unchanged).
def input_digest(path):
    st = os.stat(path)
    key = (os.path.abspath(path), st.st_size, st.st_mtime_ns)
    if key not in _inputs:
        _inputs[key] = digest(path)
    return _inputs[key]


class RunCache:
    #  versions: tool -> a function giving its version (called once, when the
    #  tool's runs are first wanted).  refresh: the transforms whose runs are
    #  not taken from the cache (each made again once, by this process, then
    #  cached as usual).  uconv: the path of the uconv (checked against the
    #  uconv.json of its directory).
    def __init__(self, versions, directory=CACHE_DIR, refresh=(), uconv=None):
        self.root = directory
        self.uconv = uconv
        self.versions = dict(versions)
        self.dirs = {}
        self.refresh = set(refresh)
        self.refreshed = set()
        os.makedirs(self.root, exist_ok=True)

    #  The directory of a tool's runs (of its version).
    def dir(self, tool):
        if tool not in self.dirs:
            d = os.path.join(self.root, version_dir(tool, self.versions[tool]()))
            os.makedirs(d, exist_ok=True)
            if tool == 'uconv' and self.uconv is not None:
                self._check_uconv(d)
            self.dirs[tool] = d
        return self.dirs[tool]

    #  Refuses a uconv directory of another uconv binary (see uconv.json above).
    def _check_uconv(self, d):
        path = os.path.realpath(self.uconv)
        sha = digest(path)[0]
        ident = os.path.join(d, 'uconv.json')
        if os.path.exists(ident):
            with open(ident) as f:
                known = json.load(f)
            if known['sha'] != sha:
                raise RuntimeError('%s holds the runs of %s (sha %s), not of %s (sha %s): '
                                   'give a modified uconv a tag of its own (--uconv-tag)' % (
                                       d, known['path'], known['sha'], path, sha))
            return
        made_by = set()
        for fn in os.listdir(d):
            if fn.endswith('.json'):
                with open(os.path.join(d, fn), encoding='utf-8') as f:
                    made_by |= {os.path.realpath(e['tool_path']) for e in json.load(f).get('runs', [])
                                if e.get('tool_path')}
        if made_by - {path}:
            raise RuntimeError('%s holds runs of %s, not of %s: give a modified uconv a tag of its own '
                               '(--uconv-tag), or record the binary in %s' % (
                                   d, ', '.join(sorted(made_by)), path, ident))
        with open(ident, 'w') as f:
            json.dump(dict(path=path, sha=sha), f, indent=1)
            f.write('\n')

    def path(self, name, tool):
        return os.path.join(self.dir(tool), file_name(name) + '.json')

    def load(self, name, tool):
        p = self.path(name, tool)
        if not os.path.exists(p):
            return dict(name=name, runs=[])
        with open(p, encoding='utf-8') as f:
            return json.load(f)

    #  Reads, changes (change(data) -> value) and writes a transform's file, locked.
    def _modify(self, name, tool, change):
        with open(os.path.join(self.root, '.lock'), 'w') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            data = self.load(name, tool)
            value = change(data)
            tmp = self.path(name, tool) + '.tmp'
            with open(tmp, 'w', encoding='utf-8') as f:
                json.dump(data, f, ensure_ascii=False, indent=1)
                f.write('\n')
            os.replace(tmp, self.path(name, tool))
            return value

    def _forced(self, name, key):
        return name in self.refresh and (name, key) not in self.refreshed

    @staticmethod
    def _find(data, tool, args, input_sha):
        for e in data['runs']:
            if e['tool'] == tool and e['args'] == list(args) and e['input'] == input_sha:
                return e
        return None

    #  The uconv ID of a transform (for the uconv of this version): (known, ID or None).
    def uconv_id(self, name):
        if self._forced(name, 'uconv_id'):
            return False, None
        data = self.load(name, 'uconv')
        return ('uconv_id' in data), data.get('uconv_id')

    def set_uconv_id(self, name, uid):
        self.refreshed.add((name, 'uconv_id'))

        def change(data):
            data['uconv_id'] = uid
        self._modify(name, 'uconv', change)

    #  The cached run, as a measurement ({'time', 'sha', 'bytes', 'cached'} or
    #  {'error', 'cached'}), or None.  timed: a run without a time does not do;
    #  timeout: a timeout under a shorter limit does not do.
    def lookup(self, name, tool, args, input_path, timed=True, timeout=None):
        key = (tool, tuple(args), input_digest(input_path)[0])
        if self._forced(name, key):
            return None
        e = self._find(self.load(name, tool), tool, args, key[2])
        if e is None:
            return None
        if 'error' in e:
            if 'timeout' in e and timeout is not None and timeout > e['timeout']:
                return None
            return dict(error=e['error'], cached=True)
        if timed and 'min_time' not in e:
            return None
        m = dict(sha=e['sha'], bytes=e['bytes'], cached=True)
        if 'min_time' in e:
            m['time'] = e['min_time']
        return m

    #  Records a measurement m ({'time'?, 'sha', 'bytes'} or {'error'}; its time
    #  counted only if timed) and returns it as cached now (the least time).
    def record(self, name, tool, args, input_path, m, timed=True, tool_path=None, timeout=None):
        sha_in, size_in = input_digest(input_path)
        self.refreshed.add((name, (tool, tuple(args), sha_in)))
        now = time.strftime('%Y-%m-%d %H:%M:%S')

        def change(data):
            e = self._find(data, tool, args, sha_in)
            new = dict(tool=tool, args=list(args), input=sha_in, input_bytes=size_in,
                       input_file=recorded_path(input_path))
            if 'error' in m:
                new['error'] = m['error']
                if m['error'].startswith('timeout') and timeout is not None:
                    new['timeout'] = timeout
            else:
                new.update(sha=m['sha'], bytes=m['bytes'], timings=0, times=[])
                if e is not None and e.get('sha') == m['sha']:
                    if 'min_time' in e:
                        new['min_time'] = e['min_time']
                    new['timings'] = e.get('timings', 0)
                    new['times'] = e.get('times', [])
                elif e is not None and 'sha' in e:
                    print('  cache: %s %s %s: output changed (%s -> %s); earlier times dropped' % (
                        name, tool, ' '.join(args), e['sha'], m['sha']), flush=True)
                if timed and m.get('time') is not None:
                    new['min_time'] = min(m['time'], new.get('min_time', m['time']))
                    new['timings'] += 1
                    new['times'].append([m['time'], now])
            new.update(tool_path=tool_path, when=now)
            if e is not None:
                data['runs'][data['runs'].index(e)] = new
            else:
                data['runs'].append(new)
            if 'error' in new:
                return {'error': new['error']}
            out = {'sha': new['sha'], 'bytes': new['bytes']}
            if 'min_time' in new:
                out['time'] = new['min_time']
            return out
        return self._modify(name, tool, change)

    #  The runs of a transform cached (for the tools given) for input files
    #  that still exist unchanged, their input_file paths resolved.
    def runs(self, name, tools=TOOLS):
        found = []
        for tool in tools:
            for e in self.load(name, tool)['runs']:
                p = e.get('input_file') and resolved_path(e['input_file'])
                if p and os.path.exists(p) and input_digest(p)[0] == e['input']:
                    found.append(dict(e, input_file=p))
        return found
