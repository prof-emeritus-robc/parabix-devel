#!/usr/bin/env python3
#
# Part of the Parabix Project, under the Open Software License 3.0.
# SPDX-License-Identifier: OSL-3.0
#
# Quick combined test of the normalization tools (nfd, nfc, nfkd), covering a
# few critical combinations of tool, input and pipeline mode:
#
#  - reference: a normalization form of the conformance text in Normalization,
#    checked against the reference file for the tool's form, in the default mode
#    and in one alternative pipeline mode per tool (-SeparatedPipelineStages=4,
#    -MultiStage, -NoFocus);
#  - regression: the small cases in nfd/TestFiles and nfc/TestFiles, concatenated
#    into one input per tool (each ends in a newline, so nothing composes across
#    them), checked against the concatenated ExpectedOutput files;
#  - masked: nfc with --mask (NFC_Masked, in place and focused, and NFC_U21
#    with --u21, focused and in place, with the output mask's selections), and
#    likewise nfd and nfkd with --mask (NFD_Masked, and NFD_U21 with
#    --u21), each run of the characters of a set normalized by itself and the
#    others unchanged, on the ranges text, checked against unicodedata.normalize
#    of each run;
#  - focus: a generated text mixing sparse and dense work, run with a small
#    --segment-size so that segment boundaries fall inside work regions, checked
#    against Python's unicodedata.normalize.  The default focus mode runs for nfd
#    and nfc, and the alternative focus modes are spread over the two.
#    The text, from focus/focus_modes_test.py (which runs every focus mode), uses
#    only characters whose normalization is stable across Unicode versions.
#  - flush: a generated text of over 3 MiB with sparse work, so that the focused
#    stream is flushed with ballast (-focus-flush-MiB, by default 1 for nfc
#    and xlit's Any-NFC), in several focus modes, checked against unicodedata.normalize.
#  - ranges: a text generated from the Unicode data (normalization_data.py), to enter
#    and skip the Ifs of the kernels, with the focus text after it, unfocused and
#    focused, and with --u21, checked against unicodedata.normalize.  With small
#    segments, only its dense part.
#
# The fuller tests remain available to run by hand: `make nfd_test`, `make nfc_test`
# and focus/focus_modes_test.py.
#
# Usage: python3 normalization_test.py <bin directory>

import os
import random
import re
import subprocess
import sys
import tempfile
import unicodedata

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'focus'))
from focus_modes_test import text as focus_text
import normalization_data
import testcase

NORMALIZATION_DIR = 'Normalization'

REFERENCE_CASES = [
    ('nfd', [], 'NF-source', 'NFD'),
    ('nfd', ['-SeparatedPipelineStages=4'], 'NFKC', 'NFKD'),
    ('nfc', [], 'NF-source', 'NFC'),
    ('nfc', ['-MultiStage'], 'NFD', 'NFC'),
    ('nfkd', [], 'NF-source', 'NFKD'),
    ('nfkd', ['-NoFocus'], 'NFC', 'NFKD'),
]

# hangul_lines comes first, at the same offsets as when run on its own.
REGRESSION_CASES = [
    ('nfd', [('nfd/TestFiles', 'hangul_lines'), ('nfd/TestFiles', 'ccc_tests1'),
             ('nfd/TestFiles', 'singletons'), ('nfd/TestFiles', 'x212b_323'),
             (NORMALIZATION_DIR, 'lv_t')], 'nfd/ExpectedOutput'),
    ('nfc', [('nfc/TestFiles', 'self_composable_test'), ('nfc/TestFiles', 'x212b_323'),
             (NORMALIZATION_DIR, 'lv_t'), ('nfc/TestFiles', 'composition_regressions')], 'nfc/ExpectedOutput'),
]

FOCUS_COMMON = ['--thread-num=3', '--segment-size=1024']

FOCUS_CASES = [
    ('nfd', []),
    ('nfc', []),
    ('nfd', ['-focus-filter=bit', '-reintegrate=bit']),
    ('nfc', ['-focus-filter=byte', '-reintegrate=byte-replace', '-unmodified-filter=byte']),
    ('nfc', ['-focus-layers=filter,transform']),
    # (The defaults are -focus-filter=bit and -reintegrate=byte.)
    ('nfd', ['-focus-filter=run']),
    ('nfd', ['-focus-filter=run', '-reintegrate=run']),
    ('nfc', ['-focus-filter=run', '-reintegrate=run']),
    ('nfc', ['-reintegrate=bit']),
]

# (The flush is off by default for nfd.  Its case is the only one of a flush with the
# placement from the source, and its masks cross phase boundaries.)
NFD_FLUSH = ['-focus-flush-MiB=1', '-focus-layers=placement,transform'] + FOCUS_COMMON
FLUSH_CASES = [
    ('nfc', ['--thread-num=1']),
    ('nfc', ['--thread-num=4']),
    ('nfc', FOCUS_COMMON),
    ('nfc', ['-focus-flush-MiB=0']),
    ('nfc', ['-focus-filter=run', '-reintegrate=run']),
    ('nfc', ['-focus-flush-MiB=2', '-focus-filter=bit', '-reintegrate=bit']),
    ('nfc', ['-focus-filter=byte', '-reintegrate=byte-replace', '-unmodified-filter=byte']),
    ('nfc', ['-reintegrate=byte-spread', '-fill-run-gaps=3', '-focus-layers=filter,transform']),
    ('nfd', NFD_FLUSH),
    ('xlit', ['Any-NFC', '--thread-num=4']),
    ('xlit', ['Any-NFC'] + FOCUS_COMMON),
]


def flush_text():
    """Sparse work in unchanged characters of 1 to 4 bytes, with work next to and
    across the multiples of 1 MiB, where the flushes start."""
    rng = random.Random(1)
    work = ['e\u0301', 'A\u030A\u0323', '\u212B', '\u1100\u1161\u11A8', '\uAC00\u11A8', '\u00E9\u0316',
            '\u0915\u093C', '\u1112\u1161' * 40]
    fill = ['plain text, ', '\u6F22\u5B57', '\u4E2D\u6587\u3002', '\u0436\u0434\u0430 ', '\U00020000', '\n']
    MiB = 1 << 20
    parts = []
    size = 0
    while size < 3 * MiB + 100000:
        to_boundary = MiB - size % MiB
        piece = ''.join(rng.choice(fill) for _ in range(rng.randrange(1, 400)))
        if len(piece.encode('utf-8')) >= to_boundary:
            # up to a boundary, with work that ends before it, crosses it, or starts at it
            piece = 'x' * max(0, to_boundary - rng.choice((0, 1, 2, 3, 5))) + rng.choice(work) + 'y' * rng.randrange(4)
        piece += rng.choice(work)
        parts.append(piece)
        size += len(piece.encode('utf-8'))
    return ''.join(parts)


RANGES_CASES = [
    ('nfc', ['-NoFocus']),
    ('nfc', []),
    ('nfd', ['-NoFocus']),
    ('nfd', []),
    ('nfkd', ['-NoFocus']),
    ('nfkd', FOCUS_COMMON + ['-reintegrate=byte-spread', '-fill-run-gaps=3']),
]


FORM = {'nfd': 'NFD', 'nfc': 'NFC', 'nfkd': 'NFKD', 'xlit': 'NFC'}

# (--mask ranges, the characters outside the set): everything but the marks of
# class 220 (U+0316..U+0333), or but the Latin capitals.
MASK_CASES = [
    ('0-315,334-10ffff', '\u0316-\u0333'),
    ('0-40,5b-10ffff', 'A-Z'),
]


def masked(form, text, outside, select='all'):
    """The runs within the mask normalized, and those outside it, or either."""
    runs = re.split('([%s]+)' % outside, text)     # (by turns within and outside)
    if select != 'outside':
        runs[::2] = [unicodedata.normalize(form, run) for run in runs[::2]]
    return ''.join(runs if select == 'all' else runs[::2] if select == 'inside' else runs[1::2])

# (flags, --mask-select) of the masked cases: in place, and focused.
MASK_MODES = [
    (['-NoFocus'], 'all'),
    ([], 'all'),
    (['-thread-num=3', '-segment-size=1'], 'inside'),
    (['-focus-filter=byte', '-reintegrate=byte-replace'], 'outside'),
    (['--u21'], 'all'),
    (['--u21', '-NoFocus'], 'outside'),
    (['--u21', '-thread-num=3', '-segment-size=1'], 'inside'),
]

# (tool, flags, --mask-select, mask case) of the masked decompositions.
DECOMPOSITION_MASK_MODES = [
    ('nfd', [], 'all', 0),
    ('nfd', ['-NoFocus'], 'inside', 1),
    ('nfd', ['--u21'], 'outside', 0),
    ('nfd', ['--u21', '-NoFocus', '-thread-num=3', '-segment-size=1'], 'all', 1),
    ('nfkd', ['-thread-num=3', '-segment-size=1'], 'all', 1),
    ('nfkd', ['--u21'], 'inside', 0),
]


def read(path):
    with open(path, 'rb') as f:
        return f.read()


def write(path, data):
    with open(path, 'wb') as f:
        f.write(data)


def main():
    bin_dir = sys.argv[1]
    cases = []
    for tool, flags, source, form in REFERENCE_CASES:
        cases.append((tool, flags, os.path.join(NORMALIZATION_DIR, source),
                      read(os.path.join(NORMALIZATION_DIR, form)), source))
    with tempfile.TemporaryDirectory() as tmp:
        for tool, files, expected_dir in REGRESSION_CASES:
            path = os.path.join(tmp, tool + '_regression')
            write(path, b''.join(read(os.path.join(d, f)) for d, f in files))
            expected = b''.join(read(os.path.join(expected_dir, f + '.' + tool)) for _, f in files)
            cases.append((tool, [], path, expected, 'regression files'))
            if tool == 'nfc':
                cases.append((tool, ['--u21'], path, expected, 'regression files, U21'))
            if tool == 'nfd':
                cases.append((tool, ['--u21'], path, expected, 'regression files, U21'))
        text = focus_text()
        focus_path = os.path.join(tmp, 'focus_text')
        write(focus_path, text.encode('utf-8'))
        for tool, flags in FOCUS_CASES:
            expected = unicodedata.normalize(FORM[tool], text).encode('utf-8')
            cases.append((tool, FOCUS_COMMON + flags, focus_path, expected, 'focus text'))
        text2 = flush_text()
        flush_path = os.path.join(tmp, 'flush_text')
        write(flush_path, text2.encode('utf-8'))
        for tool, flags in FLUSH_CASES:
            cases.append((tool, flags, flush_path, unicodedata.normalize(FORM[tool], text2).encode('utf-8'), 'flush text'))
        sparse, dense = normalization_data.texts()
        generated = {'ranges text': sparse + dense + text, 'dense text': dense + text}
        for label, contents in generated.items():
            write(os.path.join(tmp, label.replace(' ', '_')), contents.encode('utf-8'))

        def add_generated(tool, flags, normalize, suffix):
            label = 'dense text' if any('segment-size' in f for f in flags) else 'ranges text'
            cases.append((tool, flags, os.path.join(tmp, label.replace(' ', '_')),
                          normalize(generated[label]).encode('utf-8'), label + suffix))

        for tool, flags in RANGES_CASES:
            add_generated(tool, flags, lambda t: unicodedata.normalize(FORM[tool], t), '')
        # NFC on the 21-bit basis (nfc --u21), unmasked.
        for flags in (['--u21'], ['--u21', '-NoFocus']):
            add_generated('nfc', flags, lambda t: unicodedata.normalize('NFC', t), ', U21')
        # NFD and NFKD on the 21-bit basis (--u21), unmasked.
        for tool, flags in (('nfd', ['--u21']), ('nfkd', ['--u21', '-NoFocus'])):
            add_generated(tool, flags, lambda t: unicodedata.normalize(FORM[tool], t), ', U21')
        for spec, outside in MASK_CASES:
            for flags, select in MASK_MODES:
                add_generated('nfc', flags + ['--mask=' + spec, '--mask-select=' + select],
                              lambda t: masked('NFC', t, outside, select), ', masked')
        for tool, flags, select, m in DECOMPOSITION_MASK_MODES:
            spec, outside = MASK_CASES[m]
            add_generated(tool, flags + ['--mask=' + spec, '--mask-select=' + select],
                          lambda t: masked(FORM[tool], t, outside, select), ', masked')
        failures = []
        for tool, flags, path, expected, label in cases:
            case = testcase.case_id('normalization', [tool] + flags, label.replace(',', '').replace(' ', '_'))
            if not testcase.selected(case):
                continue
            pin = 'the only flush with the placement from the source' if flags is NFD_FLUSH else None
            result = testcase.run(case, [os.path.join(bin_dir, tool)] + flags + [path], pin=pin, stdout=subprocess.PIPE)
            if result.returncode != 0 or result.stdout != expected:
                failures.append('%s %s on %s' % (tool, ' '.join(flags) or '(default)', label))
    if failures:
        print('normalization_test failed:\n  ' + '\n  '.join(failures))
        return 1
    print('normalization_test passed (%d cases)%s' % (len(cases), testcase.left_out()))
    return 0


if __name__ == '__main__':
    sys.exit(main())
