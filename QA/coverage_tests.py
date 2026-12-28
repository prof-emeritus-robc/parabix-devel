#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# What each ctest test covers, as a whole, for the tests whose drivers don't have cases of
# their own by testcase.py (doc/coverage.md).  All the programs that a test runs write to
# the same files, in the same form as those of a case.  A test already in the directory is
# not run again.
#
# With PARABIX_TEST_TIER=core in the environment, only the tests of the core tier.
#
# usage: coverage_tests.py <PARABIX_COVERAGE build> <directory>

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

# Tests with cases of their own
BY_CASE = {'greptest', 'replace_test', 'reversed_lookahead_test', 'reversed_lookahead_multiplexed_test', 'regex_doc_test',
           'grep_output_test', 'filter_spread_merge_test', 'masked_replace_test', 'normalization_test',
           'nested_pipeline_outputs_test', 'nested_repetitions_test', 'minimal_test'}


def main():
    build, directory = map(os.path.abspath, sys.argv[1:])
    os.makedirs(directory, exist_ok=True)
    listing = subprocess.run(['ctest', '--test-dir', build, '--show-only=json-v1'], stdout=subprocess.PIPE, check=True,
                             env=dict(os.environ, PARABIX_TEST_TIER=os.environ.get('PARABIX_TEST_TIER') or 'all'))
    for test in json.loads(listing.stdout)['tests']:
        name = test['name']
        properties = {p['name']: p['value'] for p in test.get('properties', [])}
        case = 'ctest:' + name
        stem = os.path.join(directory, hashlib.sha1(case.encode('utf-8')).hexdigest()[:16])
        if properties.get('DISABLED') or name in BY_CASE or os.path.exists(stem + '.json'):
            continue
        cache = tempfile.mkdtemp(prefix='parabix-coverage-')
        env = dict(os.environ, LLVM_PROFILE_FILE=stem.replace('%', '%%') + '-%m.profraw',
                   PARABIX_JIT_COVERAGE_FILE=stem + '.jit', PARABIX_OBJECT_CACHE_DIR=cache,
                   PARABIX_SYSTEM_OBJECT_CACHE_DIR='', PARABIX_TEST_TIER='all')
        env.update(e.split('=', 1) for e in properties.get('ENVIRONMENT', []))
        start = time.monotonic()
        try:
            status = subprocess.run(test['command'], cwd=properties.get('WORKING_DIRECTORY', build), env=env,
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3600).returncode
        except subprocess.TimeoutExpired:
            status = 'timeout'
        record = {'id': case, 'whole': True, 'argv': test['command'], 'runs': 1, 'seconds': round(time.monotonic() - start, 2),
                  'exit_status': status, 'input_size': 0}
        shutil.rmtree(cache, ignore_errors=True)
        with open(stem + '.json', 'w', encoding='utf-8') as f:
            json.dump(record, f, indent=1)
        print('%7.1f s  %s%s' % (record['seconds'], name, '' if status == 0 else '  (exit status %s)' % status), flush=True)


if __name__ == '__main__':
    main()
