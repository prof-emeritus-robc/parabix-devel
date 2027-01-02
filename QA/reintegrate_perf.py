#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Times of nfd and nfc by the way they put the text back (--reintegrate), on texts that this
#  makes: French, Vietnamese, Korean, and English with a few accents.  Writes a Markdown table.
#
#      python3 QA/reintegrate_perf.py build/bin > results.md
#
#  The ways take turns.  A figure is the CPU time in ms (1 thread), the mean of the quicker half
#  of the runs.  It stops if the output of two ways differs.

import argparse
import os
import platform
import random
import resource
import subprocess
import tempfile
import unicodedata

parser = argparse.ArgumentParser()
parser.add_argument('bin', help='the directory of nfd and nfc')
parser.add_argument('--size', type=int, default=12000000, help='bytes of each text (default: 12000000)')
parser.add_argument('--repeat', type=int, default=16, help='runs of each case (default: 16)')
parser.add_argument('options', nargs='*', help='more options for the tools, after --')
args = parser.parse_args()

MODES = {
    'bit': ['--reintegrate=bit'],
    'copied runs': ['--reintegrate=run', '--byte-merge-mode=runs'],
    'run': ['--reintegrate=run'],
    'byte': ['--reintegrate=byte'],
    # (and the work taken out of the basis bits, not copied as runs of bytes)
    'byte, focus bit': ['--reintegrate=byte', '--focus-filter=bit'],
}

rng = random.Random(1)
WORDS = {
    'English': ('all human beings are born free and equal in dignity and rights they are endowed with reason and conscience '
                'and should act towards one another in a spirit of brotherhood ' * 3 + 'café naïve').split(),
    'French': ('tous les êtres humains naissent libres et égaux en dignité et en droits ils sont doués de raison et de '
               'conscience et doivent agir les uns envers les autres dans un esprit de fraternité').split(),
    'Vietnamese': ('tất cả mọi người sinh ra đều được tự do và bình đẳng về nhân phẩm và quyền lợi mọi con người đều được '
                   'tạo hoá ban cho lý trí và lương tâm').split(),
    'Korean': ('모든 인간은 태어날 때부터 자유로우며 그 존엄과 권리에 있어 동등하다 인간은 천부적으로 이성과 양심을 '
               '부여받았으며 서로 형제애의 정신으로 행동하여야 한다').split(),
}


def text(words):
    lines = []
    size = 0
    while size < args.size:
        lines.append(' '.join(rng.choice(words) for _ in range(12)) + '\n')
        size += len(lines[-1].encode())
    return unicodedata.normalize('NFC', ''.join(lines))


def run(command):
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    output = subprocess.run(command, stdout=subprocess.PIPE, check=True).stdout
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    return 1000 * (after.ru_utime - before.ru_utime + after.ru_stime - before.ru_stime), output


print('# Reintegration on %s: CPU time in ms\n' % platform.machine())
print('| Case | %s |\n|---%s|' % (' | '.join(MODES), '|---:' * len(MODES)))
totals = dict.fromkeys(MODES, 0)
with tempfile.TemporaryDirectory() as tmp:
    for tool, form, other in (('nfd', 'NFD', 'NFC'), ('nfc', 'NFC', 'NFD')):
        for name, words in WORDS.items():
            source = text(words)
            path = os.path.join(tmp, 'text')
            with open(path, 'wb') as f:
                f.write(unicodedata.normalize(other, source).encode())
            expected = unicodedata.normalize(form, source).encode()
            times = {mode: [] for mode in MODES}
            for turn in range(args.repeat + 1):
                order = list(MODES)
                for mode in order if turn % 2 else reversed(order):
                    time, output = run([os.path.join(args.bin, tool), '--thread-num=1'] + MODES[mode] + args.options + [path])
                    if output != expected:
                        raise SystemExit('%s, %s, %s: wrong output' % (tool, name, mode))
                    if turn > 0:    # (the first may compile the kernels)
                        times[mode].append(time)
            figures = {}
            for mode in MODES:
                quicker = sorted(times[mode])[:max(1, args.repeat // 2)]
                figures[mode] = sum(quicker) / len(quicker)
                totals[mode] += figures[mode]
            print('| %s, %s | %s |' % (tool, name, ' | '.join('%.1f' % figures[mode] for mode in MODES)), flush=True)
print('| All | %s |' % ' | '.join('%.1f' % totals[mode] for mode in MODES))
