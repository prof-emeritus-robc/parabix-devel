#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Shows that a test finds the bug that a fix is for: undoes the fix, builds, and sees that the
# command fails; then puts the fix back, builds, and sees that it passes.
#
# The fix is the uncommitted changes of lib, include, tools and runtime, or those of a commit.
# It is undone in the source tree, for the time of the build and the run (a few minutes): change
# nothing there meanwhile.  If the script is killed, the fix is in <build>/check_fix.patch.
#
# usage: check_fix.py <build directory> [--commit <commit>] [--target <target>]... [-j N] -- <command>...
#
#   python3 QA/check_fix.py build -- python3 QA/minimal/minimal_test.py build -k issue51
#   python3 QA/check_fix.py build --commit 81d2c817 --target icgrep -- python3 QA/minimal/minimal_test.py build -k 81d2c817

import argparse
import os
import signal
import subprocess
import sys

SOURCE = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
CODE = ['lib', 'include', 'tools', 'runtime']


def main():
    if '--' not in sys.argv:
        sys.exit('usage: check_fix.py <build directory> [--commit <commit>] [--target <target>]... [-j N] -- <command>...')
    at = sys.argv.index('--')
    command = sys.argv[at + 1:]
    parser = argparse.ArgumentParser()
    parser.add_argument('build')
    parser.add_argument('--commit')
    parser.add_argument('--target', action='append', default=[])
    parser.add_argument('-j', type=int, default=2)
    options = parser.parse_args(sys.argv[1:at])
    build = os.path.abspath(options.build)

    def git(*args):
        return subprocess.run(['git', *args], cwd=SOURCE, stdout=subprocess.PIPE, check=True).stdout

    if options.commit:
        fix = git('show', '--format=', '--binary', options.commit, '--', *CODE)
    else:
        new = git('ls-files', '--others', '--exclude-standard', '--', *CODE).decode().split()
        if new:
            sys.exit('check_fix: add the new files first (git add -N): ' + ' '.join(new))
        fix = git('diff', 'HEAD', '--binary', '--', *CODE)
    if not fix.strip():
        sys.exit('check_fix: no change of ' + ', '.join(CODE))
    patch = os.path.join(build, 'check_fix.patch')
    with open(patch, 'wb') as f:
        f.write(fix)

    def apply(*args):
        return subprocess.run(['git', 'apply', *args, patch], cwd=SOURCE).returncode == 0

    def make():
        targets = [a for t in options.target for a in ('--target', t)]
        r = subprocess.run(['cmake', '--build', build, '-j', str(options.j), *targets], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, encoding='utf-8', errors='replace')
        if r.returncode != 0:
            print(r.stdout[-3000:])
        return r.returncode == 0

    def stop(*_):
        sys.exit('check_fix: stopped')

    signal.signal(signal.SIGTERM, stop)     # (so that the fix is put back)
    if not apply('--check', '-R'):
        sys.exit('check_fix: the fix cannot be undone in the source as it is now')
    without = None
    print('Without the fix:', flush=True)
    apply('-R')
    try:
        if make():
            without = subprocess.run(command).returncode
    finally:
        if not apply():
            sys.exit('check_fix: the fix could not be put back: it is in ' + patch)
    os.remove(patch)
    print('With the fix:', flush=True)
    if not make():
        sys.exit('check_fix: the build fails with the fix')
    with_fix = subprocess.run(command).returncode
    if without is None:
        sys.exit('check_fix: the build fails without the fix, so nothing is shown')
    if without == 0:
        sys.exit('check_fix: NO CASE: the command passes without the fix')
    if with_fix != 0:
        sys.exit('check_fix: the command fails with the fix too')
    print('check_fix: the command fails without the fix, and passes with it')


if __name__ == '__main__':
    main()
