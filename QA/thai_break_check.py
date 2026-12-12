#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  thai_break_check.py: the test texts of the Thai word breaks (Thai-Latin's
#  Any-BreakInternal, under its global filter
#
#      ::[[:Thai:] ก-ฺเ-๛]; ::Any-BreakInternal;
#
#  ), one per line: hand-written edge cases (EDGE_CASES), random texts of
#  dictionary words, typos, unknown syllables, ฯ/ๆ, marks and neighbouring
#  scripts (random_lines, seeded), and the lines of --corpus files; used by
#  xlit_thai_break_test.py and thai_break_equations.py.  Run by itself, it
#  compares the bitstream implementation (--native: thai_break, built from
#  tools/ldml/thai_break.cpp) with the reference model QA/thai_break_ref.py
#  on them.
#
#  Usage: thai_break_check.py --native BIN [--out DIR] [--random N] [--seed S] [--corpus FILE]...
#  Prints the number of lines compared and each difference (the line number,
#  the input, and the outputs, spaces shown as ·); the test files stay in DIR.

import argparse
import os
import random
import subprocess
import sys
import tempfile
import unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import thai_break_ref  # noqa: E402

RULES = '::[[:Thai:] ก-ฺเ-๛];\n::Any-BreakInternal;\n'

EDGE_CASES = [
    'ภาษาไทยง่ายนิดเดียว',
    'ก', 'กก', 'กกก', 'กกกก', 'กกกกก', 'กกกกกก',
    'กฎหมาย', 'กฎหมายไทย',
    'เด็กๆเล่นกัน', 'เด็กๆๆเล่น', 'ภาษาไทยๆๆ', 'ภาษาไทยฯฯ', 'ภาษาไทยฯๆ', 'ภาษาไทยๆฯ',
    'กรุงเทพฯเป็นเมืองหลวง', 'ฯลฯภาษาไทย', 'ภาษาไทยฯลฯ', 'ฯพณฯนายกรัฐมนตรี',
    'ก ั่งกงการ', 'ั่กงการกงจักร', 'aั่กงการกงจักร', '1ั่กงการกงจักร',
    'abcภาษาไทย', 'ภาษาไทยabc', 'abc ภาษาไทย', '漢ภาษาไทย', 'ภาษาไทย漢字', 'ひらがなภาษาไทย',
    'カタカナภาษาไทย', '한국어ภาษาไทย', 'ລາວภาษาไทย', 'ภาษาไทยລາວ', 'ไทย๑๒๓ภาษา', '123ภาษาไทย',
    "can'tภาษาไทย", "a'ภาษาไทย", '_ภาษาไทย', 'a_ภาษาไทย', 'é́ภาษาไทย', '漢́ภาษาไทย',
    'ภาษาไทย ภาษาไทย', 'ภาษาไทย; ภาษาไทย', 'ภาษาไทย, ภาษาไทย', '(ภาษาไทย)', '"ภาษาไทย"',
    'ภาษา​ไทย', 'ภาษา‍ไทย', 'ภาษา­ไทย',
    'กขฃคฅฆงจฉชซฌญฎฏฐฑฒณดตถทธนบปผฝพฟภมยรลวศษสหฬอฮ',
    'สวัสดีครับยินดีต้อนรับสู่ประเทศไทย',
    'ข้าวผัดกุ้งอร่อยมาก', 'ผมชื่อสมชายครับ', 'ฉันรักเมืองไทย',
    'ทดสอบการตัดคำภาษาไทยด้วยพจนานุกรม',
    'คอมพิวเตอร์โน้ตบุ๊กรุ่นใหม่ล่าสุด',
    'เกเรเกเรเกเร', 'ฤๅษีฤๅษี', 'ฦๅฦๅฦๅ',
    '่่่่่', 'ก่่่่่ก',
]


def random_lines(breaker, n, seed):
    rng = random.Random(seed)
    words = sorted(breaker.dictionary.words)
    sa = sorted(breaker.sets.word)
    consonants = list(range(0x0E01, 0x0E2F))
    marks = sorted(cp for cp in breaker.sets.mark if cp != 0x20)
    neighbours = [' ', 'abc', 'x', '漢', 'かな', 'カナ', '한', 'ລາວ', '๑๒', '12', ',', "'", '_', '(', ')',
                  'é', '​', '‍', '. ']
    lines = []
    for _ in range(n):
        parts = []
        for _ in range(rng.randint(1, 10)):
            r = rng.random()
            if r < 0.62:
                parts.append(rng.choice(words))
            elif r < 0.72:          # an unknown syllable of consonants and marks
                parts.append(''.join(chr(rng.choice(consonants if i % 2 == 0 else marks))
                                     for i in range(rng.randint(1, 4))))
            elif r < 0.80:          # a typo: a random Thai SA character
                parts.append(chr(rng.choice(sa)))
            elif r < 0.85:
                parts.append(rng.choice(['ฯ', 'ๆ', 'ฯๆ', 'ๆๆ', 'ฯฯ', 'ฯลฯ']))
            elif r < 0.88:          # leading marks
                parts.append(''.join(chr(rng.choice(marks)) for _ in range(rng.randint(1, 2))))
            else:
                parts.append(rng.choice(neighbours))
        lines.append(unicodedata.normalize('NFD', ''.join(parts)))
    return lines


def read_lines(path):
    with open(path, encoding='utf-8', newline='') as f:
        return [l.rstrip('\n') for l in f]


def compare(name, inputs, expected, model):
    diffs = [i for i in range(len(inputs)) if expected[i] != model[i]]
    print('%s: %d lines, %d differ' % (name, len(inputs), len(diffs)))
    for i in diffs[:20]:
        print('  line %d: %s' % (i + 1, ascii(inputs[i])))
        print('    got   %s' % expected[i].replace(' ', '·'))
        print('    model %s' % model[i].replace(' ', '·'))
    return len(diffs)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', help='directory for the test files (default: a new temporary one)')
    ap.add_argument('--random', type=int, default=20000, help='random lines (default %(default)s)')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--corpus', action='append', default=[], help='a file whose lines are added to the tests')
    ap.add_argument('--native', required=True, help='thai_break, the bitstream implementation, to compare with the model')
    args = ap.parse_args()
    out = args.out or tempfile.mkdtemp(prefix='thai_break_')
    os.makedirs(out, exist_ok=True)
    breaker = thai_break_ref.ThaiBreaker()

    inputs = [unicodedata.normalize('NFD', l) for l in EDGE_CASES] + random_lines(breaker, args.random, args.seed)
    for path in args.corpus:
        with open(path, encoding='utf-8') as f:
            inputs += [unicodedata.normalize('NFD', l.rstrip('\r\n')) for l in f if l.strip()]
    inp = os.path.join(out, 'input.txt')
    with open(inp, 'w', encoding='utf-8', newline='') as f:
        f.write(''.join(l + '\n' for l in inputs))
    print('test files in', out)

    failures = 0
    model4c = [breaker.transliterate(l) for l in inputs]
    native_out = os.path.join(out, 'native.txt')
    with open(native_out, 'wb') as f:
        subprocess.run([args.native, '-object-cache-salt=thai-break-check', inp], stdout=f, check=True)
    failures += compare('native (thai_break) vs model', inputs, read_lines(native_out), model4c)
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
