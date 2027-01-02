#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Which tests are unchanged since they last passed (the level core-changed, doc/coverage.md).
#
# The key of a test is a hash over everything its result depends on:
#   - the programs it runs, each by the source hashes in it and in all the Parabix libraries
#     it links (cmake/ParabixSourceHash.cmake).  They are read from the files built, so that
#     the key is that of what is tested, whether or not the build is up to date.  (The source
#     hash of one image is not enough: it is the key of the kernels defined there, and has no
#     need of the pipeline compiler, say, which has a hash of its own in its library.)
#   - its command, the scripts, and the files of QA and tests that these name;
#   - the data in the source tree that the libraries read (DATA);
#   - the processor, and the options in the environment.
# A program or a file is taken to be used if its name is anywhere in the scripts.  What can't
# be told (a program that is not built, or not known to CMake) gives no key, and a test
# without a key is always run.
#
# <build>/Testing/parabix-passed.json has the keys with which each test passed, the last few,
# so that going back to an earlier state (another branch) runs nothing again.
#
# usage: test_keys.py <build directory> --unchanged     the tests that need not run (at the
#                                                       start of ctest: cmake/test-tiers)
#        test_keys.py <build directory> --record        after ctest: those that passed
#        test_keys.py <build directory> --explain TEST  what the key of a test is made of

import hashlib
import json
import os
import platform
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.dirname(HERE)
KEPT = 8        # keys of each test
# Data that a library reads from the source tree, by the name of its file
DATA = {'parabix_re_abnf': 'third_party/ietf-abnf', 'parabix_ldml_transforms': 'third_party/cldr',
        'parabix_kernel_unicode_thai': 'third_party/icu'}
ALL_DATA = sorted(set(DATA.values()))
# Variables of the environment that don't change what a test does
OTHER_VARIABLES = {'PARABIX_TEST_TIER', 'PARABIX_OBJECT_CACHE_DIR', 'PARABIX_SYSTEM_OBJECT_CACHE_DIR', 'PARABIX_COVERAGE_DIR',
                   'PARABIX_TEST_KEYS', 'PARABIX_TEST_LISTING', 'PARABIX_TESTS_UNCHANGED',
                   'PARABIX_TESTS_CHANGED', 'PARABIX_BUILD'}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def source_hashes(data):
    hashes = sorted(set(re.findall(rb'(?<![0-9a-f])[0-9a-f]{64}(?=\0)', data)))
    return b' '.join(hashes).decode() or 'file ' + sha(data)


def named_by_cmake(build):
    """The path of the build directory as CMake has it, and so the commands of the tests: the one
    given may be by way of a symbolic link, or that of CMake may."""
    build = os.path.abspath(build)
    try:
        with open(os.path.join(build, 'CMakeCache.txt'), encoding='utf-8', errors='replace') as f:
            m = re.search(r'^CMAKE_CACHEFILE_DIR:INTERNAL=(.+)$', f.read(), re.M)
        if m and os.path.samefile(m[1], build):
            return os.path.normpath(m[1])
    except OSError:
        pass
    return build


class Keys:
    def __init__(self, build):
        self.build = named_by_cmake(build)
        self.files = {}         # path -> hash of a file or directory
        self.images = {}        # path -> hash of a program or library
        self.programs = {}      # name -> [its file, those of its libraries]
        try:
            with open(os.path.join(self.build, 'srchash', 'images.txt'), encoding='utf-8') as f:
                for line in f:
                    name, *paths = line.rstrip('\n').split('|')
                    self.programs[name] = [p for p in paths if p]
        except OSError:
            pass
        # What files held when they had this size and time: the libraries take seconds to read
        self.cache_path = os.path.join(self.build, 'Testing', 'parabix-files.json')
        try:
            with open(self.cache_path, encoding='utf-8') as f:
                self.cache = json.load(f)
        except (OSError, ValueError):
            self.cache = {}
        self.cached = {}
        self.names = {name: re.compile(r'(?<![\w.-])%s(?![\w-])' % re.escape(name)) for name in self.programs}
        self.sources = self._source_files()
        self.parts_of_paths = {part for parts in self.sources.values() for part in parts}
        self.uses = {}          # script -> (its text, the files it uses)
        self.environment = self._environment()

    @staticmethod
    def _source_files():
        """The files of QA, tests and doc, each with the parts of its path, by which scripts name it.
        Not those that git ignores: the outputs of tests."""
        try:
            r = subprocess.run(['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard', 'QA', 'tests', 'doc'],
                               cwd=SOURCE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            listed = r.stdout if r.returncode == 0 else None
        except OSError:
            listed = None   # no git here (e.g. in the FreeBSD VM of CI)
        if listed is not None:
            names = [os.fsdecode(n) for n in listed.split(b'\0') if n]
        else:
            names = [os.path.relpath(os.path.join(d, n), SOURCE) for top in ('QA', 'tests', 'doc')
                     for d, _, files in os.walk(os.path.join(SOURCE, top)) for n in files
                     if 'TestOutput' not in d or os.path.join('QA', 'xlit', 'TestOutput') in d]   # (as .gitignore)
        # (Scripts and documents go by their own name, others also by that of a directory they are in.)
        return {os.path.join(SOURCE, n): n.split('/')[-1:] if n.startswith('doc/') or n.endswith('.py') else n.split('/')[1:]
                for n in names if not n.endswith(('.pyc', '.cpp', '.h', 'README.md', 'CMakeLists.txt', '.gitignore'))}

    @staticmethod
    def _environment():
        cpu = platform.machine()
        try:
            with open('/proc/cpuinfo', encoding='utf-8', errors='replace') as f:
                cpu += ' '.join(sorted({l for l in f.read().split('\n') if re.match(r'(model name|flags|Features|CPU part)\s*:', l)}))
        except OSError:
            r = subprocess.run(['sysctl', '-n', 'hw.model', 'machdep.cpu.brand_string'], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            cpu += r.stdout.decode('utf-8', 'replace')
        options = sorted('%s=%s' % (k, v) for k, v in os.environ.items()
                         if (k.startswith('PARABIX_') and k not in OTHER_VARIABLES) or k == 'TEST_FLAGS')
        return [sha(cpu.encode('utf-8')), platform.python_version()] + options

    def read(self, path, what):
        """what(the bytes of the file), from the cache if the file has not changed, or None."""
        try:
            s = os.stat(path)
            stamp = [s.st_size, s.st_mtime_ns]
            key = what.__name__ + ' ' + path
            if self.cache.get(key, [None])[0] != stamp:
                with open(path, 'rb') as f:
                    self.cache[key] = [stamp, what(f.read())]
            self.cached[key] = self.cache[key]
            return self.cache[key][1]
        except OSError:
            return None

    def save_cache(self):
        os.makedirs(os.path.dirname(self.cache_path), exist_ok=True)
        with open(self.cache_path + '.%d' % os.getpid(), 'w', encoding='utf-8') as f:
            json.dump(self.cached, f)
        os.replace(self.cache_path + '.%d' % os.getpid(), self.cache_path)

    def file(self, path):
        if path not in self.files:
            if os.path.isdir(path):
                parts = []
                for directory, folders, files in os.walk(path):
                    folders.sort()
                    for name in sorted(files):
                        p = os.path.join(directory, name)
                        parts.append(os.path.relpath(p, path) + ' ' + (self.file(p) or ''))
                self.files[path] = sha('\n'.join(parts).encode('utf-8', 'surrogateescape'))
            else:
                self.files[path] = self.read(path, sha)
        return self.files[path]

    def image(self, path):
        """The source hashes in a program or library, or the hash of the whole file if it has none."""
        if path not in self.images:
            self.images[path] = self.read(path, source_hashes)
        return self.images[path]

    def program(self, name):
        """What the program is made of, as lines, or None if that is not known."""
        paths = self.programs.get(name)
        if not paths:
            return None
        parts = []
        for p in paths:
            image = self.image(p)
            if image is None:
                return None
            # A program that contains its libraries is to be newer than they are
            if p.endswith('.a') and os.path.getmtime(p) > os.path.getmtime(paths[0]):
                return None
            library = re.sub(r'^lib|\.(so|dylib|a)\b.*$|\.[0-9.]+dylib$', '', os.path.basename(p))
            parts.append('image %s %s' % (os.path.basename(p), image))
            for data in ALL_DATA if library == 'parabix' else [DATA[library]] if library in DATA else []:
                parts.append('data %s %s' % (data, self.file(os.path.join(SOURCE, data))))
        return sorted(set(parts))

    def scripts(self, start):
        """The scripts, the modules of QA and tests they import, and the files they name; and
        all the text of these scripts, with that of the tables of cases (.json, .xml)."""
        used, pending, text = {}, [os.path.realpath(p) for p in start], []
        while pending:
            path = pending.pop()
            if path not in used:
                used[path] = self.file(path)
                source, uses = self._uses(path)
                text.append(source)
                pending += uses
        return used, '\n'.join(text)

    def _uses(self, path):
        """The text of a script and the files it uses."""
        if path in self.uses:
            return self.uses[path]
        source, uses = '', []
        table = path.endswith(('.json', '.xml')) and os.path.dirname(path) in (HERE, os.path.join(HERE, 'minimal'))
        if path.endswith('.py') or table:
            with open(path, encoding='utf-8', errors='replace') as f:
                source = f.read()
        if path.endswith('.py'):
            source = re.sub(r'^\s*#.*$', '', source, flags=re.M)
            for module in re.findall(r'^\s*(?:import|from)\s+([\w.]+)', source, re.M):
                for directory in (os.path.dirname(path), HERE, os.path.join(SOURCE, 'tests')):
                    p = os.path.join(directory, module.split('.')[0] + '.py')
                    if os.path.exists(p):
                        uses.append(os.path.realpath(p))
        if path.endswith('.py') or path.endswith('.xml') and table:
            named = {part for part in self.parts_of_paths if self._named(part, source)}
            for p, parts in self.sources.items():
                if not named.isdisjoint(parts[-1:] if table else parts):
                    uses.append(p)
        self.uses[path] = source, uses
        return self.uses[path]

    @staticmethod
    def _named(part, source):
        """Whether the name is in a string or a path of the source: next to a quote or a slash."""
        i = source.find(part)
        while i >= 0:
            before, after = source[max(i - 1, 0):i], source[i + len(part):i + len(part) + 1]
            if (before in ('"', "'", '/') and not (after.isalnum() or after in ('_', '-'))
                    or after in ('"', "'", '/') and not (before.isalnum() or before in ('_', '-'))):
                return True
            i = source.find(part, i + 1)
        return False

    def parts(self, command, properties):
        """What the key of a test is a hash of, as lines, or None if that is not known."""
        if not command:
            return None
        directory = properties.get('WORKING_DIRECTORY', self.build)
        parts = ['environment ' + e for e in self.environment]
        parts += ['property %s %s' % (k, v) for k, v in sorted(properties.items()) if k in ('ENVIRONMENT', 'WILL_FAIL')]
        parts.append('command ' + ' '.join(command).replace(self.build, '<build>').replace(SOURCE, '<source>'))
        scripts, programs, whole = [], set(), False
        for a in command:
            path = os.path.normpath(os.path.join(directory, a))
            if a.endswith('.py') or a.endswith('.xml') and os.path.dirname(path) == HERE:
                scripts.append(path)
            elif os.path.isdir(path) and (path + os.sep).startswith(self.build + os.sep):
                whole = True        # the directory of the programs
            elif path.startswith(self.build + os.sep) and (os.path.isabs(a) or os.path.exists(path)):
                programs.add(os.path.basename(path))
            elif os.path.isdir(path) and path.startswith((os.path.join(SOURCE, 'QA'), os.path.join(SOURCE, 'tests'))):
                parts += ['file %s %s' % (os.path.relpath(p, SOURCE), self.file(p)) for p in self.sources if p.startswith(path + os.sep)]
            elif os.path.exists(path) and path.startswith(SOURCE + os.sep):
                parts.append('file %s %s' % (os.path.relpath(path, SOURCE), self.file(path)))
        used, text = self.scripts(scripts)
        parts += ['file %s %s' % (os.path.relpath(p, SOURCE), h) for p, h in used.items()]
        if whole:
            if re.search(r'\b(listdir|scandir|glob|iterdir)\b', text):
                programs |= {n for n in self.programs if os.path.exists(self.programs[n][0])}
            else:
                programs |= {n for n, name in self.names.items() if name.search(text)}
        else:       # others next to it
            programs |= {n for n in self.programs if '"%s"' % n in text or "'%s'" % n in text}
        if not programs:
            return None
        for name in sorted(programs):
            made = self.program(name)
            if made is None:
                if name in self.programs and not os.path.exists(self.programs[name][0]):
                    parts.append('program %s is not built' % name)
                    continue
                return None
            parts += made
        return sorted(set(parts))

    def tests(self):
        """The parts of the key of each test of the core tier."""
        # From another directory: this ctest would write over the log of the one that called it.
        listing = os.path.join(self.build, 'Testing', 'parabix-listing')
        os.makedirs(listing, exist_ok=True)
        with open(os.path.join(listing, 'CTestTestfile.cmake'), 'w', encoding='utf-8') as f:
            f.write('subdirs("%s")\n' % self.build.replace(os.sep, '/'))
        r = subprocess.run(['ctest', '--show-only=json-v1'], cwd=listing, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                           env=dict(os.environ, PARABIX_TEST_TIER='core-all', PARABIX_TEST_KEYS='listing'))
        try:
            listed = json.loads(r.stdout.decode('utf-8', 'replace'))['tests']
        except ValueError:
            return {}
        made = {t['name']: self.parts(t.get('command'), {p['name']: p['value'] for p in t.get('properties', [])}) for t in listed}
        self.save_cache()
        return made


def key_of(parts):
    return sha('\n'.join(parts).encode('utf-8', 'surrogateescape')) if parts else None


class Passed:
    """The keys with which each test, or case, passed."""

    def __init__(self, build, name='parabix-passed.json'):
        self.path = os.path.join(build, 'Testing', name)
        try:
            with open(self.path, encoding='utf-8') as f:
                self.keys = json.load(f)
        except (OSError, ValueError):
            self.keys = {}

    def has(self, test, key):
        return key is not None and key in self.keys.get(test, [])

    def add(self, test, key):
        self.keys[test] = ([key] + [k for k in self.keys.get(test, []) if k != key])[:KEPT]

    def remove(self, test, key):
        self.keys[test] = [k for k in self.keys.get(test, []) if k != key]

    def save(self):
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        with open(self.path + '.new', 'w', encoding='utf-8') as f:
            json.dump(self.keys, f, indent=1, sort_keys=True)
        os.replace(self.path + '.new', self.path)


def results(build):
    """The tests of the ctest run just ended that passed, and those that did not."""
    log = os.path.join(build, 'Testing', 'Temporary', 'LastTest.log')
    # (ctest renames it only after its last command.)
    path = log + '.tmp' if os.path.exists(log + '.tmp') else log
    with open(path, encoding='utf-8', errors='replace') as f:
        text = f.read()
    passed, failed = set(), set()
    for m in re.finditer(r'^-{20,}\n(Test [^\n]*)\n"([^"\n]+)" end time:', text, re.M):
        (passed if m[1] == 'Test Passed.' else failed).add(m[2])
    return passed, failed


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__ or 'usage: test_keys.py <build directory> --unchanged | --record | --explain TEST')
    build, action = os.path.abspath(sys.argv[1]), sys.argv[2]
    start = os.path.join(build, 'Testing', 'parabix-keys.json')
    if action == '--explain':
        print('\n'.join(Keys(build).tests().get(sys.argv[3]) or ['no key: always run']))
    elif action == '--unchanged':
        keys = {t: key_of(p) for t, p in Keys(build).tests().items()}
        os.makedirs(os.path.dirname(start), exist_ok=True)
        with open(start, 'w', encoding='utf-8') as f:
            json.dump(keys, f, indent=1, sort_keys=True)
        passed = Passed(build)
        print('\n'.join(sorted(t for t, k in keys.items() if passed.has(t, k))))
    elif action == '--record':
        done, failed = results(build)
        if not done and not failed:
            return
        with open(start, encoding='utf-8') as f:
            before = json.load(f)
        # A test passed with its key only if that did not change while it ran
        now = {t: key_of(p) for t, p in Keys(build).tests().items()}
        passed = Passed(build)
        for t in done | failed:
            key = before.get(t)
            if key and t in failed:
                passed.remove(t, key)
            elif key and key == now.get(t):
                passed.add(t, key)
        passed.save()


if __name__ == '__main__':
    main()
