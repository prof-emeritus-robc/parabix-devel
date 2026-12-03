#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  thai_break_check.py: checks the reference model QA/thai_break_ref.py
#  against ICU: uconv (ICU4C) and ICU4J, applying
#
#      ::[[:Thai:] ก-ฺเ-๛]; ::Any-BreakInternal;
#
#  (Any-BreakInternal under Thai-Latin's global filter) to test texts, one per
#  line: hand-written edge cases, random texts of dictionary words, typos,
#  unknown syllables, ฯ/ๆ, marks and neighbouring scripts (seeded), and the
#  lines of --corpus files.  The model runs in ICU4C mode against ICU4C (xlit
#  --use-ICU, with the rules as a transform of a CLDR directory of their own)
#  and in ICU4J mode against ICU4J.  uconv is compared with ICU4C for
#  information: uconv 77.1 omits the boundary after some CJK dictionary words
#  (かなภาษา, かなabc) that ICU4C 78's break iterator and transliterator have.
#
#  With --native BIN, the bitstream implementation (thai_break, built from
#  tools/ldml/thai_break.cpp) is compared with the model as well; --no-icu
#  skips the ICU runs.
#
#  Usage: thai_break_check.py [--out DIR] [--random N] [--seed S] [--corpus FILE]...
#             [--native BIN] [--no-icu]
#             [--xlit XLIT] [--java JAVA --javac JAVAC --icu4j-jar JAR] [--no-icu4j]
#  Prints the number of lines compared and each difference (the line number,
#  the input, and the outputs, spaces shown as ·); the test files stay in DIR.

import argparse
import os
import random
import shutil
import subprocess
import sys
import tempfile
import unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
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


CLDR_XML = '''<?xml version="1.0" encoding="UTF-8" ?>
<supplementalData>
\t<transforms>
\t\t<transform source="Thai" target="Break" direction="forward">
\t\t\t<tRule>
%s\t\t\t</tRule>
\t\t</transform>
\t</transforms>
</supplementalData>
'''


def run_icu4c(xlit, rules, inp, out, workdir):
    cldr = os.path.join(workdir, 'cldr')
    os.makedirs(os.path.join(cldr, 'common', 'transforms'), exist_ok=True)
    with open(os.path.join(cldr, 'common', 'transforms', 'Thai-Break.xml'), 'w', encoding='utf-8') as f:
        f.write(CLDR_XML % rules)
    env = dict(os.environ, PARABIX_CLDR_DIR=cldr)
    with open(out, 'wb') as f:
        subprocess.run([xlit, '-object-cache-salt=thai-break-check', '--use-ICU=.*', 'Thai-Break', inp],
                       stdout=f, check=True, env=env)


def run_uconv(rules, inp, out):
    with open(out, 'wb') as f:
        subprocess.run(['uconv', '-f', 'utf-8', '-t', 'utf-8', '-x', rules, inp], stdout=f, check=True)


def run_icu4j(args, rules_file, inp, out, workdir):
    classes = os.path.join(workdir, 'classes')
    os.makedirs(classes, exist_ok=True)
    subprocess.run([args.javac, '-cp', args.icu4j_jar, '-d', classes,
                    os.path.join(ROOT, 'tools', 'ldml', 'ICU4JRun.java')], check=True)
    cmds = os.path.join(workdir, 'icu4j.cmds')
    with open(cmds, 'w', encoding='utf-8') as f:
        f.write('RULES\tThaiBreak\t0\t%s\t%s\t%s\n' % (rules_file, inp, out))
    subprocess.run([args.java, '-Xss64m', '-cp', args.icu4j_jar + os.pathsep + classes, 'ICU4JRun', cmds],
                   check=True, stdout=subprocess.DEVNULL)
    if os.path.exists(out + '.err'):
        raise RuntimeError(open(out + '.err', encoding='utf-8').read())


def read_lines(path):
    with open(path, encoding='utf-8', newline='') as f:
        return [l.rstrip('\n') for l in f]


def compare(name, inputs, expected, model):
    diffs = [i for i in range(len(inputs)) if expected[i] != model[i]]
    print('%s: %d lines, %d differ' % (name, len(inputs), len(diffs)))
    for i in diffs[:20]:
        print('  line %d: %s' % (i + 1, ascii(inputs[i])))
        print('    ICU   %s' % expected[i].replace(' ', '·'))
        print('    model %s' % model[i].replace(' ', '·'))
    return len(diffs)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', help='directory for the test files (default: a new temporary one)')
    ap.add_argument('--random', type=int, default=20000, help='random lines (default %(default)s)')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--java', default=shutil.which('java') or 'java')
    ap.add_argument('--javac', default=shutil.which('javac') or 'javac')
    ap.add_argument('--icu4j-jar', default=os.path.expanduser('~/icu4j/icu4j-78.3.jar'))
    ap.add_argument('--no-icu4j', action='store_true')
    ap.add_argument('--corpus', action='append', default=[], help='a file whose lines are added to the tests')
    ap.add_argument('--native', help='thai_break, the bitstream implementation, to compare with the model')
    ap.add_argument('--no-icu', action='store_true', help='skip the ICU runs')
    ap.add_argument('--xlit', default=os.path.join(ROOT, 'build', 'bin', 'xlit'), help='xlit built with ICU (default: %(default)s)')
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
    rules_file = os.path.join(out, 'rules.txt')
    with open(rules_file, 'w', encoding='utf-8') as f:
        f.write(RULES)
    print('test files in', out)

    failures = 0
    model4c = [breaker.transliterate(l) for l in inputs]
    if args.native:
        native_out = os.path.join(out, 'native.txt')
        with open(native_out, 'wb') as f:
            subprocess.run([args.native, '-object-cache-salt=thai-break-check', inp], stdout=f, check=True)
        failures += compare('native (thai_break) vs model', inputs, read_lines(native_out), model4c)
    if args.no_icu:
        sys.exit(1 if failures else 0)
    run_icu4c(args.xlit, RULES, inp, os.path.join(out, 'icu4c.txt'), out)
    icu4c = read_lines(os.path.join(out, 'icu4c.txt'))
    failures += compare('ICU4C (xlit --use-ICU) vs model', inputs, icu4c, model4c)
    run_uconv(RULES, inp, os.path.join(out, 'uconv.txt'))
    uconv = read_lines(os.path.join(out, 'uconv.txt'))
    print('uconv vs ICU4C: %d lines differ' % sum(a != b for a, b in zip(uconv, icu4c)))
    if not args.no_icu4j:
        run_icu4j(args, rules_file, inp, os.path.join(out, 'icu4j.txt'), out)
        model4j = [breaker.transliterate(l, icu4j=True) for l in inputs]
        failures += compare('ICU4J vs model --icu4j', inputs, read_lines(os.path.join(out, 'icu4j.txt')), model4j)
        icu4j = read_lines(os.path.join(out, 'icu4j.txt'))
        print('ICU4C vs ICU4J: %d lines differ' % sum(a != b for a, b in zip(icu4c, icu4j)))
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
