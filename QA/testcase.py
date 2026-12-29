#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# The cases of a test driver: which to run, and what they cover.  A case is one run of a
# tool, or several that are compared.  A driver has an id for each, and calls
#
#     case = testcase.case_id('nfc', flags, 'focus_text')
#     if testcase.selected(case):
#         result = testcase.run(case, cmd, stdout=subprocess.PIPE)
#
# Tiers.  With $PARABIX_TEST_TIER core-all or core-changed (the default), the cases listed in
# QA/test-tiers.json are left out: those that add little to what the others cover, found by
# QA/coverage_select.py.  With extended, every case is run, as in the daily run of CI.
#
# Coverage.  run is subprocess.run, unless $PARABIX_COVERAGE_DIR is set.  Then the tool is
# run with an empty object cache, and leaves in that directory, for coverage_report.py (see
# doc/coverage.md), together with the other runs of the case:
#
#     <hash of the id>.json           id, argv, input size, exit status, time
#     <hash of the id>-*.profraw      the counts of a PARABIX_COVERAGE build, one file for
#                                     each image (the tool, and libparabix)
#     <hash of the id>.jit            the edges taken in the generated code
#
# The id is to be the same in every run, on every machine: it has no paths.

import glob
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import threading
import time

TIERS = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'test-tiers.json')

_extended = None            # the ids in TIERS, once read
_records = {}               # the record of each case run with coverage
_lock = threading.Lock()    # (some drivers run cases in several threads)
_left_out = 0


def case_id(driver, flags, tag=''):
    """The id of a case: the test driver, the flags of the tool, and a name for the input."""
    return '%s:%s:%s' % (driver, ' '.join(flags), tag)


# The levels, and the tier whose cases each runs: core-changed differs from core-all in the
# tests that ctest runs (cmake/test-tiers).
LEVELS = {'core-changed': 'core', 'core-all': 'core', 'core': 'core', 'extended': 'all', 'all': 'all'}


def tier():
    name = os.environ.get('PARABIX_TEST_TIER') or 'core-changed'
    if name not in LEVELS:
        raise ValueError('PARABIX_TEST_TIER is to be core-changed, core-all or extended, not ' + name)
    return LEVELS[name]


def selected(case):
    """Whether the case is in the tier to be run."""
    global _extended, _left_out
    if tier() == 'all' or os.environ.get('PARABIX_COVERAGE_DIR') and not os.environ.get('PARABIX_TEST_TIER'):
        return True
    if _extended is None:
        _extended = set()
        if os.path.exists(TIERS):
            with open(TIERS, encoding='utf-8') as f:
                _extended = {c for cases in json.load(f)['cases'].values() for c in cases}
    if case in _extended:
        _left_out += 1
        return False
    return True


def left_out():
    """For the last line of a driver's output: how many cases were not selected."""
    return ' (%d of the extended tier not run)' % _left_out if _left_out else ''


def run(case, cmd, pin=None, **kwargs):
    """subprocess.run(cmd, **kwargs), for the case with the given id.  pin: the reason, if
    any, for the case to be in the core tier whatever it covers."""
    directory = os.environ.get('PARABIX_COVERAGE_DIR')
    if not directory:
        return subprocess.run(cmd, **kwargs)
    return _run_with_coverage(os.path.abspath(directory), case, cmd, pin, kwargs)


def _run_with_coverage(directory, case, cmd, pin, kwargs):
    os.makedirs(directory, exist_ok=True)
    stem = os.path.join(directory, hashlib.sha1(case.encode('utf-8', 'surrogateescape')).hexdigest()[:16])
    cwd = kwargs.get('cwd') or '.'
    files = [os.path.join(cwd, os.fsdecode(a)) for a in cmd[1:]]
    with _lock:
        record = _records.get(case)
        if record is None:
            # An earlier run's: the runs of a case add to the same files
            for old in glob.glob(glob.escape(stem) + '[-.]*'):
                os.remove(old)
            record = _records[case] = {'id': case, 'argv': [os.fsdecode(a) for a in cmd], 'runs': 0, 'seconds': 0,
                                       'input_size': sum(os.path.getsize(f) for f in files if os.path.isfile(f))}
            if pin:
                record['pin'] = pin
    cache = tempfile.mkdtemp(prefix='parabix-coverage-')
    env = dict(os.environ if kwargs.get('env') is None else kwargs['env'])
    # %m: the signature of the image, since each writes a file of its own
    env['LLVM_PROFILE_FILE'] = stem.replace('%', '%%') + '-%m.profraw'
    env['PARABIX_JIT_COVERAGE_FILE'] = stem + '.jit'
    env['PARABIX_OBJECT_CACHE_DIR'] = cache
    env['PARABIX_SYSTEM_OBJECT_CACHE_DIR'] = ''
    start = time.monotonic()
    status = None
    try:
        result = subprocess.run(cmd, **dict(kwargs, env=env))
        status = result.returncode
        return result
    except subprocess.TimeoutExpired:
        status = 'timeout'
        raise
    finally:
        seconds = time.monotonic() - start
        shutil.rmtree(cache, ignore_errors=True)
        with _lock:
            record['runs'] += 1
            record['seconds'] = round(record['seconds'] + seconds, 4)
            if record.get('exit_status', 0) == 0:
                record['exit_status'] = status
            with open(stem + '.json', 'w', encoding='utf-8', errors='surrogateescape') as f:
                json.dump(record, f, indent=1)
