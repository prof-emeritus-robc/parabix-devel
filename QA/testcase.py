#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Runs the cases of a test driver: one case is one run of a tool.  A driver calls
#
#     testcase.run(testcase.case_id('nfc', flags, 'focus_text'), cmd, stdout=subprocess.PIPE)
#
# where it would call subprocess.run(cmd, stdout=subprocess.PIPE).  That is all it does,
# unless $PARABIX_COVERAGE_DIR is set.  Then each case is run with an empty object cache,
# and leaves in that directory, for QA/coverage_report.py (see doc/coverage.md):
#
#     <hash of the id>.json           id, argv, input size, exit status, time
#     <hash of the id>-*.profraw      the counts of a PARABIX_COVERAGE build, one file for
#                                     each image (the tool, and libparabix)
#     <hash of the id>.jit            the edges taken in the generated code
#
# The id is to be the same in every run, on every machine: it has no paths.  A driver that
# runs a case several times has ids <id>, <id>#2, <id>#3, ...

import glob
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import time

_seen = {}


def case_id(driver, flags, tag=''):
    """The id of a case: the test driver, the flags of the tool, and a name for the input."""
    return '%s:%s:%s' % (driver, ' '.join(flags), tag)


def run(case, cmd, **kwargs):
    """subprocess.run(cmd, **kwargs), for the case with the given id."""
    directory = os.environ.get('PARABIX_COVERAGE_DIR')
    if not directory:
        return subprocess.run(cmd, **kwargs)
    return _run_with_coverage(os.path.abspath(directory), case, cmd, kwargs)


def _run_with_coverage(directory, case, cmd, kwargs):
    _seen[case] = _seen.get(case, 0) + 1
    if _seen[case] > 1:
        case += '#%d' % _seen[case]
    os.makedirs(directory, exist_ok=True)
    stem = os.path.join(directory, hashlib.sha1(case.encode('utf-8')).hexdigest()[:16])
    # An earlier run's: the profile runtime would add to its counts
    for old in glob.glob(glob.escape(stem) + '[-.]*'):
        os.remove(old)

    cwd = kwargs.get('cwd') or '.'
    files = [os.path.join(cwd, a) for a in cmd[1:]]
    record = {'id': case, 'argv': list(cmd), 'input_size': sum(os.path.getsize(f) for f in files if os.path.isfile(f))}
    cache = tempfile.mkdtemp(prefix='parabix-coverage-')
    env = dict(os.environ if kwargs.get('env') is None else kwargs['env'])
    # %m: the signature of the image, since each writes a file of its own
    env['LLVM_PROFILE_FILE'] = stem.replace('%', '%%') + '-%m.profraw'
    env['PARABIX_JIT_COVERAGE_FILE'] = stem + '.jit'
    env['PARABIX_OBJECT_CACHE_DIR'] = cache
    env['PARABIX_SYSTEM_OBJECT_CACHE_DIR'] = ''
    start = time.monotonic()
    try:
        result = subprocess.run(cmd, **dict(kwargs, env=env))
        record['exit_status'] = result.returncode
        return result
    except subprocess.TimeoutExpired:
        record['exit_status'] = 'timeout'
        raise
    finally:
        record['seconds'] = round(time.monotonic() - start, 4)
        shutil.rmtree(cache, ignore_errors=True)
        with open(stem + '.json', 'w', encoding='utf-8') as f:
            json.dump(record, f, indent=1)
