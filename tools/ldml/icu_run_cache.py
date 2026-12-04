#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

#  icu_run_cache.py: the results of runs of uconv, ICU4C (xlit
#  --use-ICU=<transform>) and ICU4J (ICU4JRun.java) on an input, cached by
#  transform and input, so that the surveys run each of them once.
#
#  One file per transform, <dir>/<standard name>.json ('/' in the name written
#  as '%', as icu4j_compare.file_name does), default tools/ldml/cache:
#      {"name": <standard name>,
#       "uconv_id": <the name by which uconv knows the transform, or null>,
#       "runs": [<run>, ...]}
#  a run being
#      {"tool": "uconv" | "icu4c" | "icu4j",
#       "args": the arguments that select the run, beyond the transform and the
#               input: uconv ["-x", <uconv ID>]; icu4c [] or ["--lines"];
#               icu4j [<ICU4JRun mode: "lines" | "pieces">] and, for ICU's own
#               data for the transform rather than the rules of the source
#               tree, "data=<ID>";
#       "input": the digest of the input file, "input_bytes", "input_file" (its
#               path, for information),
#       "sha", "bytes": the digest and size of the output (the digest of
#               xlit_icu_survey.py compare: SHA-256, first 16 hex digits),
#       "min_time": the least wall time (s) of the timed runs that gave this
#               output (absent if no run of it was timed),
#       "timings": the number of those runs,
#       "tool_path", "when": the program that made it, and when}
#  or, for a run that failed, {"tool", "args", "input", ..., "error": <text>}
#  and, for a timeout, "timeout": <s> (reused only with a timeout no longer).
#
#  The cache does not know what the runs depend on beyond the transform and the
#  input (the ICU version; for icu4c and icu4j the CLDR rules of the source
#  tree): after a change to these, refresh the transforms affected
#  (xlit_icu_survey.py update --only NAME ...).

import fcntl
import hashlib
import json
import os
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CACHE_DIR = os.path.join(HERE, 'cache')
TOOLS = ('uconv', 'icu4c', 'icu4j')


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
    #  refresh: the transforms whose runs are not taken from the cache (each
    #  made again once, by this process, then cached as usual).
    def __init__(self, directory=CACHE_DIR, refresh=()):
        self.dir = directory
        self.refresh = set(refresh)
        self.refreshed = set()
        os.makedirs(self.dir, exist_ok=True)

    def path(self, name):
        return os.path.join(self.dir, file_name(name) + '.json')

    def load(self, name):
        p = self.path(name)
        if not os.path.exists(p):
            return dict(name=name, runs=[])
        with open(p, encoding='utf-8') as f:
            return json.load(f)

    #  Reads, changes (change(data) -> value) and writes a transform's file, locked.
    def _modify(self, name, change):
        with open(os.path.join(self.dir, '.lock'), 'w') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            data = self.load(name)
            value = change(data)
            tmp = self.path(name) + '.tmp'
            with open(tmp, 'w', encoding='utf-8') as f:
                json.dump(data, f, ensure_ascii=False, indent=1)
                f.write('\n')
            os.replace(tmp, self.path(name))
            return value

    def _forced(self, name, key):
        return name in self.refresh and (name, key) not in self.refreshed

    @staticmethod
    def _find(data, tool, args, input_sha):
        for e in data['runs']:
            if e['tool'] == tool and e['args'] == list(args) and e['input'] == input_sha:
                return e
        return None

    #  The uconv ID of a transform: (known, ID or None).
    def uconv_id(self, name):
        if self._forced(name, 'uconv_id'):
            return False, None
        data = self.load(name)
        return ('uconv_id' in data), data.get('uconv_id')

    def set_uconv_id(self, name, uid):
        self.refreshed.add((name, 'uconv_id'))

        def change(data):
            data['uconv_id'] = uid
        self._modify(name, change)

    #  The cached run, as a measurement ({'time', 'sha', 'bytes', 'cached'} or
    #  {'error', 'cached'}), or None.  timed: a run without a time does not do;
    #  timeout: a timeout under a shorter limit does not do.
    def lookup(self, name, tool, args, input_path, timed=True, timeout=None):
        key = (tool, tuple(args), input_digest(input_path)[0])
        if self._forced(name, key):
            return None
        e = self._find(self.load(name), tool, args, key[2])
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
                       input_file=os.path.abspath(input_path))
            if 'error' in m:
                new['error'] = m['error']
                if m['error'].startswith('timeout') and timeout is not None:
                    new['timeout'] = timeout
            else:
                new.update(sha=m['sha'], bytes=m['bytes'], timings=0)
                if e is not None and e.get('sha') == m['sha']:
                    if 'min_time' in e:
                        new['min_time'] = e['min_time']
                    new['timings'] = e.get('timings', 0)
                elif e is not None and 'sha' in e:
                    print('  cache: %s %s %s: output changed (%s -> %s); earlier times dropped' % (
                        name, tool, ' '.join(args), e['sha'], m['sha']), flush=True)
                if timed and m.get('time') is not None:
                    new['min_time'] = min(m['time'], new.get('min_time', m['time']))
                    new['timings'] += 1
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
        return self._modify(name, change)

    #  The runs of a transform cached for input files that still exist unchanged.
    def runs(self, name):
        found = []
        for e in self.load(name)['runs']:
            p = e.get('input_file')
            if p and os.path.exists(p) and input_digest(p)[0] == e['input']:
                found.append(e)
        return found
