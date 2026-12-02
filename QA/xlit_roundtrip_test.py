#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit_roundtrip_test.py: each X-Any built-in of xlit inverts Any-X, whoever
#  wrote the Any-X output.  For each pair (Any-Hex/F with Hex-Any/F for the
#  forms F, Any-Hex/F with the bare Hex-Any, Any-Name with Name-Any), a sample
#  text is escaped by Any-X of xlit, of uconv and of ICU4J (where they are
#  available), and xlit X-Any must give back the sample exactly.  The other
#  implementations' Any-X differ from xlit's (ICU writes <private use area-...>
#  and <unassigned-...> for Any-Name, ICU 78 does not know the names of
#  Unicode 18.0, uconv escapes text in pieces), and xlit's X-Any reads them all
#  (loose input, strict output).
#
#  The sample: ASCII, Latin-1, mixed scripts, combining marks, CJK, Hangul,
#  supplementary characters, private use (BMP, planes 15 and 16),
#  noncharacters, controls, unassigned code points and characters new in
#  Unicode 18.0, over several lines.
#
#  xlit_roundtrip_test.py <xlit binary> [--extended-testing]
#      By default Any-Name (of uconv and ICU4J) with Name-Any and Any-Hex/Java
#      with the bare Hex-Any, xlit X-Any in UTF-8 mode; --extended-testing adds
#      xlit's own Any-Name, the other Any-Hex forms (with the bare Hex-Any and
#      with Hex-Any/F), Unicode mode (--utf8-mode=0) and --lines.
#  Environment: UCONV (default: uconv on the PATH, else ICU 78's of Homebrew),
#  ICU4J_JAR (default: ~/icu4j/icu4j-78.3.jar), JAVA and JAVAC (default: those
#  of Homebrew's openjdk, else on the PATH).  A missing one is skipped.

import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ICU4JRUN = os.path.join(HERE, '..', 'tools', 'ldml', 'ICU4JRun.java')
SEPARATOR = '=====ROUNDTRIP====='

FORMS = ['Java', 'C', 'Perl', 'Unicode', 'XML', 'XML10']

#  (Any-X, X-Any) pairs: by default Any-Name through Name-Any and Any-Hex/Java
#  through the bare Hex-Any (surrogate pairs, the code point labels, the
#  characters of Unicode 18.0); with --extended-testing also the other forms
#  F through the bare Hex-Any, and every Any-Hex/F through Hex-Any/F.
PAIRS = [('Any-Name', 'Name-Any'), ('Any-Hex/Java', 'Hex-Any')]
#  The Any-X that xlit writes only with --extended-testing: Any-Name takes
#  about 12 s to compile cold, so by default its outputs are uconv's and
#  ICU4J's (ICU's label forms, the names of another Unicode version).
EXTENDED_XLIT_PRODUCERS = {'Any-Name'}
EXTENDED_PAIRS = ([('Any-Hex/' + f, 'Hex-Any') for f in FORMS if f != 'Java'] +
                  [('Any-Hex/' + f, 'Hex-Any/' + f) for f in FORMS])


def sample():
    lines = [
        'The quick brown fox jumps over the lazy dog. 0123456789 !"#$%&()*+,-./:;<=>?@[]^_`{|}~',
        'caf' + chr(0xE9) + ' na' + chr(0xEF) + 've ' + chr(0xC5) + 'ngstr' + chr(0xF6) + 'm ' + chr(0xDF) + chr(0xFF),
        'e' + chr(0x301) + ' a' + chr(0x308) + chr(0x323) + ' ' + chr(0x3B1) + chr(0x3B2) + chr(0x3B3) + ' ' +
        chr(0x43F) + chr(0x440) + chr(0x438) + ' ' + chr(0x5D0) + chr(0x5D1) + ' ' + chr(0x627) + chr(0x644) + ' ' +
        chr(0x915) + chr(0x94D) + chr(0x937) + ' ' + chr(0xE01) + chr(0xE34),
        chr(0x4E2D) + chr(0x6587) + ' ' + chr(0x3042) + chr(0x30A2) + ' ' + chr(0xAC00) + chr(0xD7A3) + ' ' +
        chr(0x1100) + chr(0x1161) + ' ' + chr(0xF900) + ' ' + chr(0x2F800),
        chr(0x1F600) + chr(0x1F600) + ' ' + chr(0x10348) + ' ' + chr(0x20000) + chr(0x2A6D6) + ' ' +
        chr(0x13000) + ' ' + chr(0x17000) + ' ' + chr(0x1D11E) + chr(0x10000) + chr(0x10FFFD),
        'private ' + chr(0xE000) + chr(0xF02D) + chr(0xF8FF) + ' ' + chr(0xF0000) + chr(0xFFFFD) + ' ' +
        chr(0x100000) + chr(0x100084),
        'nonchar ' + chr(0xFDD0) + chr(0xFDEF) + chr(0xFFFE) + chr(0xFFFF) + chr(0x1FFFE) + chr(0x10FFFF),
        'controls ' + chr(9) + chr(1) + chr(0x1F) + chr(0x7F) + chr(0x85) + chr(0x9F) + ' end',
        'unassigned ' + chr(0x378) + chr(0x5FF) + chr(0xE0080) + chr(0x2FFFF),
        'Unicode 18.0 ' + chr(0x558) + chr(0x58B) + chr(0x12675),
        'format ' + chr(0x200B) + chr(0x200D) + chr(0xFEFF) + chr(0xAD) + chr(0x2028) + 'x',
        '',
        'last line',
    ]
    return '\n'.join(lines) + '\n'


def find_uconv():
    u = os.environ.get('UCONV') or shutil.which('uconv') or '/opt/homebrew/opt/icu4c@78/bin/uconv'
    return u if os.path.exists(u) else None


def find_java():
    jar = os.environ.get('ICU4J_JAR', os.path.expanduser('~/icu4j/icu4j-78.3.jar'))
    java = os.environ.get('JAVA') or ('/opt/homebrew/opt/openjdk/bin/java' if os.path.exists('/opt/homebrew/opt/openjdk/bin/java') else shutil.which('java'))
    javac = os.environ.get('JAVAC') or ('/opt/homebrew/opt/openjdk/bin/javac' if os.path.exists('/opt/homebrew/opt/openjdk/bin/javac') else shutil.which('javac'))
    if not (jar and java and javac and os.path.exists(jar) and os.path.exists(ICU4JRUN)):
        return None
    return jar, java, javac


def run(cmd, path=None):
    r = subprocess.run(cmd + ([path] if path else []), capture_output=True)
    return r.returncode, r.stdout.decode('utf-8', 'surrogateescape'), r.stderr.decode('utf-8', 'replace')


def first_difference(a, b):
    n = next((i for i in range(min(len(a), len(b))) if a[i] != b[i]), min(len(a), len(b)))
    return 'at character %d: want %s, got %s' % (n, ascii(a[n:n + 12]), ascii(b[n:n + 12]))


def main():
    xlit = sys.argv[1]
    extended = '--extended-testing' in sys.argv[2:]
    modes = [[]] + ([['--utf8-mode=0'], ['--lines']] if extended else [])
    failures = 0
    text = sample()
    uconv = find_uconv()
    java = find_java()
    if uconv is None:
        print('uconv not found: skipped')
    if java is None:
        print('ICU4J (jar, java, javac) not found: skipped')
    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, 'sample.txt')
        with open(src, 'w', encoding='utf-8') as f:
            f.write(text)
        pairs = PAIRS + (EXTENDED_PAIRS if extended else [])
        anyx = sorted(set(p[0] for p in pairs))
        #  The Any-X outputs: {(producer, Any-X): text}.
        made = {}
        for t in anyx:
            if extended or t not in EXTENDED_XLIT_PRODUCERS:
                code, out, err = run([xlit, t], src)
                if code != 0:
                    failures += 1
                    print('FAIL xlit %s: %s' % (t, err.strip()[-300:]))
                else:
                    made[('xlit', t)] = out
            if uconv:
                code, out, err = run([uconv, '-f', 'utf-8', '-t', 'utf-8', '-x', t], src)
                if code == 0:
                    made[('uconv', t)] = out
                else:
                    print('note: uconv %s failed: %s' % (t, err.strip()[-200:]))
        if java:
            jar, javabin, javac = java
            classes = os.path.join(tmp, 'classes')
            os.makedirs(classes)
            r = subprocess.run([javac, '-cp', jar, '-d', classes, ICU4JRUN], capture_output=True)
            if r.returncode != 0:
                print('note: ICU4JRun does not compile: skipped (%s)' % r.stderr.decode()[-200:])
            else:
                cmds = os.path.join(tmp, 'icu4j.cmds')
                with open(cmds, 'w', encoding='utf-8') as f:
                    for i, t in enumerate(anyx):
                        f.write('NAME\t%s\t%s\t%s\n' % (t, src, os.path.join(tmp, 'icu4j%d.txt' % i)))
                subprocess.run([javabin, '-cp', jar + os.pathsep + classes, 'ICU4JRun', cmds], capture_output=True)
                for i, t in enumerate(anyx):
                    p = os.path.join(tmp, 'icu4j%d.txt' % i)
                    if os.path.exists(p):
                        with open(p, encoding='utf-8') as f:
                            made[('ICU4J', t)] = f.read()
                    else:
                        print('note: ICU4J %s failed' % t)
        #  Each X-Any on the outputs of every producer of its Any-X, in one file.
        for anyX, xAny in pairs:
            producers = [(p, out) for (p, t), out in sorted(made.items()) if t == anyX]
            if not producers:
                continue
            path = os.path.join(tmp, 'escaped.txt')
            with open(path, 'w', encoding='utf-8') as f:
                f.write(''.join(out + SEPARATOR + '\n' for _, out in producers))
            for mode in modes:
                code, got, err = run([xlit] + mode + [xAny], path)
                if code != 0:
                    failures += 1
                    print('FAIL %s %s: %s' % (xAny, ' '.join(mode), err.strip()[-300:]))
                    continue
                parts = got.split(SEPARATOR + '\n')
                for (producer, _), part in zip(producers, parts):
                    if part != text:
                        failures += 1
                        print('FAIL %s of %s %s %s: %s' % (anyX, producer, xAny, ' '.join(mode), first_difference(text, part)))
                if len(parts) != len(producers) + 1 or parts[-1] != '':
                    failures += 1
                    print('FAIL %s %s %s: the separators do not come back' % (anyX, xAny, ' '.join(mode)))
        print('producers: %s' % ', '.join(sorted(set(p for p, _ in made))))
    print('%d failures' % failures)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
