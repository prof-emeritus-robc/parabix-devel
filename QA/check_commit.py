#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Checks what is about to be committed (what is staged), as a commit-msg hook of git
# (QA/git-hooks), or by hand:
#
#   1. A change of the code in lib, include, tools or runtime comes with a change of the tests
#      (in QA or tests), or a line "Tests: <why none is needed, or which tests cover it>".
#   2. The core tests have passed with the code as it is now, by the records of ctest
#      (QA/test_keys.py), or there is a line "Untested: <why>".
#
# It sees that there is a test, not that it is a good one: QA/check_fix.py shows that a case
# fails without the fix.  Merges, rebases and the like are not checked, nor are changes of
# comments and documents only.
#
# The build directory is $PARABIX_BUILD, or else the one in the source directory (*build*)
# whose tests ran last.
#
# usage: check_commit.py [<file with the message>]

import glob
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.realpath(__file__))
SOURCE = os.path.dirname(HERE)
CODE = re.compile(r'(lib|include|tools|runtime)/.*\.(c|cc|cpp|h|hpp|inc)$')
TESTS = re.compile(r'(QA|tests)/(?!git-hooks/|check_)')
TESTED = re.compile(r'(lib|include|tools|runtime|tests|QA|cmake)/(?!git-hooks/|check_).*(?<!\.md)$|CMakeLists\.txt$')
UNDER_WAY = ('MERGE_HEAD', 'CHERRY_PICK_HEAD', 'REVERT_HEAD', 'rebase-merge', 'rebase-apply')


def git(*args):
    return subprocess.run(['git', *args], cwd=SOURCE, stdout=subprocess.PIPE, encoding='utf-8', errors='replace').stdout


def only_comments(path):
    """Whether the lines changed are blank or // comments (or inside a /* */ with a * on each line)."""
    lines = [l[1:].strip() for l in git('diff', '--cached', '-U0', '--', path).splitlines()
             if l[:1] in '+-' and not l.startswith(('+++', '---'))]
    return all(l == '' or l.startswith(('//', '/*', '* ', '*/')) or l == '*' for l in lines)


def reason(message, name):
    """What the line "<name>: ..." says, if it says something."""
    m = re.search(r'^%s:[ \t]*(\S.*)$' % name, message, re.M | re.I)
    return m is not None and len(m[1]) >= 10


def build_directory():
    if os.environ.get('PARABIX_BUILD'):
        return os.path.abspath(os.environ['PARABIX_BUILD'])
    records = glob.glob(os.path.join(SOURCE, '*build*', 'Testing', 'parabix-passed.json'))
    return os.path.dirname(os.path.dirname(max(records, key=os.path.getmtime))) if records else None


def not_tested(changed):
    """Why the core tests are not known to have passed with this code, or None."""
    build = build_directory()
    record = build and os.path.join(build, 'Testing', 'parabix-passed.json')
    if not build or not os.path.exists(record):
        return 'no record of tests that passed was found (set PARABIX_BUILD to the build directory)'
    ran = os.path.getmtime(record)
    newer = [p for p in changed if os.path.exists(os.path.join(SOURCE, p)) and os.path.getmtime(os.path.join(SOURCE, p)) > ran]
    if newer:
        return 'changed since the tests ran in %s: %s' % (build, ', '.join(newer[:5]) + (', ...' if len(newer) > 5 else ''))
    sys.path.insert(0, HERE)
    import test_keys
    passed = test_keys.Passed(build)
    tests = test_keys.Keys(build).tests()
    # (A test without a key always runs, and can't be told here.)
    failing = sorted(t for t, parts in tests.items() if parts and not passed.has(t, test_keys.key_of(parts)))
    if not tests:
        return 'the tests of %s could not be listed' % build
    if failing:
        return '%d core tests have not passed with this code in %s: %s' % (
            len(failing), build, ', '.join(failing[:5]) + (', ...' if len(failing) > 5 else ''))
    return None


def main():
    message = ''
    if len(sys.argv) > 1:
        with open(sys.argv[1], encoding='utf-8', errors='replace') as f:
            message = ''.join(l for l in f if not l.startswith('#'))
    directory = os.path.join(SOURCE, git('rev-parse', '--git-dir').strip())
    if any(os.path.exists(os.path.join(directory, name)) for name in UNDER_WAY):
        return 0
    changed = [p for p in git('diff', '--cached', '--name-only', '-z').split('\0') if p]
    code = [p for p in changed if CODE.match(p) and not only_comments(p)]
    problems = []
    if code and not any(TESTS.match(p) for p in changed) and not reason(message, 'Tests'):
        problems.append('The code changes (%s), but no test does.\n'
                        '  Add a case that fails without the change (the skill write-tests; QA/minimal/README.md),\n'
                        '  or say in the message why none is needed:  Tests: <reason, or the tests that cover it>'
                        % (', '.join(code[:4]) + (', ...' if len(code) > 4 else '')))
    tested = [p for p in changed if TESTED.match(p) and (not CODE.match(p) or p in code)]
    if tested and not reason(message, 'Untested'):
        why = not_tested(tested)
        if why:
            problems.append('The core tests: %s.\n'
                            '  Build and run them (make check, or ctest -j4),\n'
                            '  or say in the message why not:  Untested: <reason>' % why)
    for p in problems:
        print('check_commit: ' + p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
