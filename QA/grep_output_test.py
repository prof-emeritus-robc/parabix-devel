#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  icgrep: the output of -o (only matching), -b (byte offsets) and context
#  lines (-A, -B, -C), compared with outputs and exit statuses of GNU grep
#  3.12 (-E, or -P for \p{Greek}).  Where icgrep differs by design, the case
#  says so:
#   - -o writes each maximal span covered by nonempty matches (the union of
#     the matches, as --colors colors them): adjacent matches are written
#     together (foofoo, where GNU grep writes foo twice).
#
#  grep_output_test.py <icgrep binary>

import os
import re
import subprocess
import sys
import tempfile

import testcase

FILES = {
 'a.txt': 'foo bar foo\nnone\nx foo\nnone\nnone\nnone\nfoofoo end\nlast foo',
 'b.txt': 'b foo\n',
 'c.txt': 'alpha beta gamma\nnothing here\nβeta Ωmega ünïcode beta\nx\ny\nz\nw\nbeta at start and end beta\nplain\ngamma gamma\n',
 'z.txt': 'one\0beta two beta\0three\0gamma\0',
 # Lines longer than a scan stride (512 to 2048 bytes, by SIMD width): -o
 # marks the ends of spans, which may lie in a stride with no line break.
 'long.txt': 'SEG' + 'x' * 4200 + '\n' + 'x' * 2100 + 'SEG' + 'x' * 2100 + 'SEG\nshort SEG\n',
 # Overlapping matches of a fixed-length RE.
 'zz.txt': 'zzzz\n' + 'z' * 3000 + '\n',
 'run.txt': 'b' * 1100 + '\n' + 'b' * 1500 + 'y\n' + 'b' * 100 + 'y\n',
 # No final line feed, and the end of the last line (one past the end of the text) is the last
 # position of a scan stride, or the first of the next.
 'end1.txt': 'a',
 'end511.txt': 'a' * 511,
 'end512.txt': 'a' * 512,
 'end1023.txt': 'b\n' + 'a' * 1021,
 'end4095.txt': 'b\n' + 'a' * 4093,
 # A nullable, prefix-closed extension of a string (B[^"]{0,200}): a quote
 # right after B, a match of B within the extension of another.
 'ext.txt': 'a EnableCycleCounter xyz" b\nEnableCycleCounter"q EnableCycleCounter z\n'
            + 'EnableCycleCounter' + 'x' * 190 + 'EnableCycleCounter' + 'y' * 300 + '"z\nnone\n',
 # A star followed by a fixed-length rest with lookbehinds (a lookahead chain):
 # a permutation \A{...} is expanded with lookbehinds; a lookbehind may reach
 # back into the star run or before the match.
 'perm.txt': 'zxxxabcq zxbcaq xxbcq\nxxaxbcq yxxabcq\nxxxbcq xxxbcxq abcq xq\nxxbcaaq\n',
 # Alternatives sharing a star, with rests of several lengths (one chain).
 'star.txt': 'zxxxaq yybq xbcdq\nxxbbq xbq ybcdq\n',
 # A leading star before a rest with spans of its own (doc/re-modes.md §4,
 # strategy 9: x*k[a-c]{1,40}z, a unique prefix after the star): starts of the
 # rest within the runs of the class ([ak]*k...), a lower bound, a class of
 # several UTF-8 lengths (the UTF-8 indexed mode), a run crossing a scan stride.
 'lstar.txt': 'zxxkabz xkcz kbz\nakakabz kkbz aakbz\nxéxkbcz ékaz\n' + 'x' * 2500 + 'kabz\nnone\n',
 # An RE with no span algorithm (RFC 3986 host=reg-name;).
 'host.txt': 'x host=ab%41c; y\nnone\n',
 # A match, then 3 MB of lines with no prefix (::) of a unique-prefix span:
 # the shifted ends must not lag the colorizer by more than a line.
 'gap.txt': '1\n' + ('b' * 127 + '\n') * 24000,
 # A partial span (the minimum length, 5 code units) that in byte mode would
 # begin within a character: byte mode is not used.
 'split.txt': 'x\xe9b\xe9a\xe9ay\n',
 # Large bounded repetitions R{n} filtered by their characteristic class
 # (doc/re-modes.md §1.1): the spans from the first and last occurrences of
 # the class in each match; a line crossing a scan stride; the last line
 # ending with a match (its last occurrences are the last of the file).
 # A prefix unique before a bounded suffix (P Y S, P unique in P Y: c[ab]{3,9}c,
 # P = c, S = c): matches sharing a c, a run crossing a scan stride, a
 # suffix of two lengths, a prefix of two code units (UTF-8 indexed mode).
 'pre.txt': 'cababcbabac cbac\n' + 'c' + 'ab' * 1200 + 'c' + 'ba' * 3 + 'cd\n' + 'xcabcababbac cqqabcq\n'
            + '\u0436\u00e9a\u0061\u00e9\u0436a\u00e9\u0436\u0436\n',
 # ^ as a unique prefix of the starts (search and replace): lines whose
 # match is of one character (c), at its own prefix.
 'start.txt': 'c\nac\nabc\nbabac\nabababababc\nabd\nb\ncab\nabcabc\nxababc\ncababc\n',
 # Search and replace, and lookaheads, of P Y S with P unique in P Y (a prefix
 # unique before a bounded suffix): the starts from the matches of P reached
 # from the ends of P Y; a lookahead over a run of more than the reversal limit.
 'pys.txt': 'cababcd cabqcd\ncqcd cabqqcd xcababababcdcabcd\nnone\n' + 'xc' + 'ab' * 700 + 'c\n',
 # Search and replace and spans in the UTF-8 indexed mode: starts of fixed
 # length and length classes counted in characters, a unique prefix extended
 # to a whole character (é, whose first code unit is unique on the code units).
 'u8sr.txt': 'aébéxabyé€aa\nжqжxbqжé€yd\nxéaxd€€жd q€éж\nnone\n',
 'rep.txt': 'x' + 'bbd' * 12 + 'y\n' + 'acb' * 30 + 'q' + 'b' * 80 + '\n' + 'z' * 1500 + 'ac' * 700 + 'zz\n'
            + 'q' + 'abc' * 40 + 'ab' * 30 + 'q' + 'bc' * 10 + '\n'
            + 'x' + 'b' * 25 + 'y ' + 'b' * 40 + 'y x' + 'ac' * 35 + 'y x' + 'ac' * 30 + 'y\n' + 'bdb' * 9 + '\n',
}

# (arguments, standard output, exit status)
CASES = [
    (['-o', 'foo', 'a.txt'], b'foo\nfoo\nfoo\nfoofoo\nfoo\n', 0),  # union: foofoo
    (['-o', '-n', '-b', 'foo', 'a.txt'], b'1:0:foo\n1:8:foo\n3:19:foo\n7:38:foofoo\n8:54:foo\n', 0),  # union: foofoo
    (['-o', '-C1', '-n', 'foo', 'a.txt'], b'1:foo\n1:foo\n3:foo\n--\n7:foofoo\n8:foo\n', 0),  # union: foofoo
    (['-o', '-A1', 'foo', 'a.txt'], b'foo\nfoo\nfoo\n--\nfoofoo\nfoo\n', 0),  # union: foofoo
    (['-o', '-B2', '-n', 'foo', 'a.txt'], b'1:foo\n1:foo\n3:foo\n--\n7:foofoo\n8:foo\n', 0),  # union: foofoo
    (['-o', '-v', 'foo', 'a.txt'], b'', 0),
    (['-o', '-c', 'foo', 'a.txt'], b'4\n', 0),
    (['-o', '-m1', '-n', 'foo', 'a.txt'], b'1:foo\n1:foo\n', 0),
    (['-o', '-m2', '-n', 'foo', 'a.txt', 'b.txt'], b'a.txt:1:foo\na.txt:1:foo\na.txt:3:foo\nb.txt:1:foo\n', 0),
    (['-o', '-n', 'foo', 'a.txt', 'b.txt'], b'a.txt:1:foo\na.txt:1:foo\na.txt:3:foo\na.txt:7:foofoo\na.txt:8:foo\nb.txt:1:foo\n', 0),  # union: foofoo
    (['-o', '-C1', 'foo', 'a.txt', 'b.txt'], b'a.txt:foo\na.txt:foo\na.txt:foo\n--\na.txt:foofoo\na.txt:foo\n--\nb.txt:foo\n', 0),  # union: foofoo
    (['-o', '-b', 'foo', 'a.txt', 'b.txt'], b'a.txt:0:foo\na.txt:8:foo\na.txt:19:foo\na.txt:38:foofoo\na.txt:54:foo\nb.txt:2:foo\n', 0),  # union: foofoo
    (['-o', '-l', 'foo', 'c.txt', 'a.txt'], b'a.txt\n', 0),
    (['-o', '-n', '-b', 'beta', 'c.txt'], b'1:6:beta\n3:53:beta\n8:66:beta\n8:88:beta\n', 0),
    (['-o', '-b', '[βΩü][a-z]+', 'c.txt'], b'30:\xce\xb2eta\n36:\xce\xa9mega\n43:\xc3\xbcn\n', 0),
    (['-o', '-n', '[βΩü]\\w+|\\p{Greek}', 'c.txt'], b'3:\xce\xb2eta\n3:\xce\xa9mega\n3:\xc3\xbcn\xc3\xafcode\n', 0),
    (['-o', '-i', 'BETA', 'c.txt'], b'beta\nbeta\nbeta\nbeta\n', 0),
    (['-o', '-n', '-m2', 'beta', 'c.txt'], b'1:beta\n3:beta\n', 0),
    (['-o', '-A1', '-n', 'gamma', 'c.txt'], b'1:gamma\n--\n10:gamma\n10:gamma\n', 0),
    (['-o', '-n', '[a-z]{5,15}', 'c.txt'], b'1:alpha\n1:gamma\n2:nothing\n8:start\n9:plain\n10:gamma\n10:gamma\n', 0),
    (['-o', '-n', 'e[a-z]*', 'c.txt'], b'1:eta\n2:ere\n3:eta\n3:ega\n3:e\n3:eta\n8:eta\n8:end\n8:eta\n', 0),
    (['-o', '-n', '\\w+', 'c.txt'], b'1:alpha\n1:beta\n1:gamma\n2:nothing\n2:here\n3:\xce\xb2eta\n3:\xce\xa9mega\n3:\xc3\xbcn\xc3\xafcode\n3:beta\n4:x\n5:y\n6:z\n7:w\n8:beta\n8:at\n8:start\n8:and\n8:end\n8:beta\n9:plain\n10:gamma\n10:gamma\n', 0),
    (['-o', '^', 'c.txt'], b'', 0),
    (['-o', '-v', 'zzz', 'c.txt'], b'', 0),
    (['-o', 'zzz', 'c.txt'], b'', 1),
    (['-o', '-z', '-n', 'beta', 'z.txt'], b'2:beta\x002:beta\x00', 0),
    (['-o', '-z', '-b', 'beta|gamma', 'z.txt'], b'4:beta\x0013:beta\x0024:gamma\x00', 0),
    (['-o', '-n', '-b', 'SEG', 'long.txt'], b'1:0:SEG\n2:6304:SEG\n2:8407:SEG\n3:8417:SEG\n', 0),
    (['-o', '-b', 'x+S', 'long.txt'], b'4204:' + b'x' * 2100 + b'S\n6307:' + b'x' * 2100 + b'S\n', 0),
    (['-o', '-b', 'z{3}', 'zz.txt'], b'0:zzzz\n5:' + b'z' * 3000 + b'\n', 0),  # union of overlapping matches
    (['--colors=always', 'z{3}', 'zz.txt'], b'\x1b[01;31m\x1b[Kzzzz\x1b[m\n\x1b[01;31m\x1b[K' + b'z' * 3000 + b'\x1b[m\n', 0),
    # Coloring accepts partial spans: the minimum match length (7) before each end.
    (['--colors=always', 'host=(%[0-9A-Fa-f]{2}|[!$&-.0-9;=A-Z_a-z~])+;', 'host.txt'],
     b'x host=\x1b[01;31m\x1b[Kab%41c;\x1b[m y\n', 0),
    (['-filtered-rep-threshold=0', '--colors=always', '\xe9(\xe9a|b){3,17}', 'split.txt'],
     'x\xe9b\x1b[01;31m\x1b[K\xe9a\xe9a\x1b[my\n'.encode('utf-8'), 0),
    (['--colors=always', '::([0-9a-f]{1,4}:){5}|1', 'gap.txt'], b'\x1b[01;31m\x1b[K1\x1b[m\n', 0),
    (['-o', '-n', '-b', 'EnableCycleCounter[^"]{0,200}', 'ext.txt'],
     b'1:2:EnableCycleCounter xyz\n2:28:EnableCycleCounter\n2:49:EnableCycleCounter z\n3:70:EnableCycleCounter'
     + b'x' * 190 + b'EnableCycleCounter' + b'y' * 200 + b'\n', 0),  # union: the second extension continues the first
    (['-o', 'Counter[ xyz]{0,9}[^y]{0,30}', 'ext.txt'], b'Counter xyz" b\nCounter"q EnableC\nCounter z\nCounterxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\nCounteryyyyyyyyy\n', 0),
    (['-o', '-n', 'x+\\A{a|bc}q', 'perm.txt'], b'1:xxxabcq\n1:xbcaq\n2:xxabcq\n', 0),  # -P: x+(?:abc|bca)q
    (['-o', '-n', 'x+\\A{x|bc}q', 'perm.txt'], b'1:xxbcq\n3:xxxbcq\n3:xxxbcxq\n', 0),  # -P: x+(?:xbc|bcx)q
    (['-o', '-n', 'x+a(?<=xa)bcq', 'perm.txt'], b'1:xxxabcq\n2:xxabcq\n', 0),
    (['-o', '-n', 'x+(?<=yxx)abcq', 'perm.txt'], b'2:xxabcq\n', 0),
    (['-o', '-n', 'x+(a|bcd|b{1,2})q', 'star.txt'], b'1:xxxaq\n1:xbcdq\n2:xxbbq\n2:xbq\n', 0),
    (['-o', '-n', 'x+aq|y+bq|x+bcdq', 'star.txt'], b'1:xxxaq\n1:yybq\n1:xbcdq\n', 0),
    (['-o', '-n', 'x*k[a-c]{1,40}z', 'lstar.txt'],
     b'1:xxkabz\n1:xkcz\n1:kbz\n2:kabz\n2:kbz\n2:kbz\n3:xkbcz\n3:kaz\n4:' + b'x' * 2500 + b'kabz\n', 0),
    (['-o', '-n', '[ak]*k[a-c]{1,9}z', 'lstar.txt'],
     b'1:kabz\n1:kcz\n1:kbz\n2:akakabz\n2:kkbz\n2:aakbz\n3:kbcz\n3:kaz\n4:kabz\n', 0),
    (['-o', '-n', 'x{2,}k[a-c]{1,9}z', 'lstar.txt'], b'1:xxkabz\n4:' + b'x' * 2500 + b'kabz\n', 0),
    (['-o', '-n', '[a-zé]*k[a-c]{1,9}z', 'lstar.txt'],
     b'1:zxxkabz\n1:xkcz\n1:kbz\n2:akakabz\n2:kkbz\n2:aakbz\n3:x\xc3\xa9xkbcz\n3:\xc3\xa9kaz\n4:' + b'x' * 2500 + b'kabz\n', 0),
    (['-o', '-n', '\\w*k[ab]{1,2}z', 'lstar.txt'],
     b'1:zxxkabz\n1:kbz\n2:akakabz\n2:kkbz\n2:aakbz\n3:\xc3\xa9kaz\n4:' + b'x' * 2500 + b'kabz\n', 0),
    (['-filtered-rep-threshold=16', '-o', '-n', '(b|bd){17}', 'rep.txt'],
     b'1:' + b'bbd' * 12 + b'\n2:' + b'b' * 80 + b'\n5:' + b'b' * 25 + b'\n5:' + b'b' * 40 + b'\n6:' + b'bdb' * 9 + b'\n', 0),
    # R{m,n}: the counts of the matches in sub-ranges [a,b], b <= 2a - 1.
    (['-filtered-rep-threshold=16', '-o', '-n', 'x(b|ac){20,30}y', 'rep.txt'],
     b'5:x' + b'b' * 25 + b'y\n5:x' + b'ac' * 30 + b'y\n', 0),
    (['-filtered-rep-threshold=16', '-o', '-n', '(b|ac){20,30}y', 'rep.txt'],
     b'5:' + b'b' * 25 + b'y\n5:' + b'b' * 30 + b'y\n5:' + b'ac' * 30 + b'y\n5:' + b'ac' * 30 + b'y\n', 0),
    (['-filtered-rep-threshold=16', '-o', '-n', '(b|bd){10,40}', 'rep.txt'],
     b'1:' + b'bbd' * 12 + b'\n2:' + b'b' * 80 + b'\n5:' + b'b' * 25 + b'\n5:' + b'b' * 40 + b'\n6:' + b'bdb' * 9 + b'\n', 0),
    (['-o', '-n', '(b|ac){64,100}', 'rep.txt'], b'2:' + b'b' * 80 + b'\n3:' + b'ac' * 700 + b'\n', 0),
    # The starts of the matches from the first occurrences of C: search and
    # replace, and lookaheads (in place of reversal).
    (['-filtered-rep-threshold=16', '--replace=<>', '(b|ac){20,30}y', 'rep.txt'],
     b'x<> ' + b'b' * 10 + b'<> x' + b'ac' * 5 + b'<> x<>\n', 0),
    (['-filtered-rep-threshold=16', '-o', '-n', '-b', 'x(?=(?:b|ac){20,30}y)', 'rep.txt'], b'5:3317:x\n5:3460:x\n', 0),
    (['-filtered-rep-threshold=16', '-o', '-n', '-b', 'x(?!(?:b|ac){20,30}y)', 'rep.txt'], b'1:0:x\n5:3387:x\n', 0),
    # R{m,}: the occurrences reaching a last occurrence, through any number.
    (['-o', '-n', '(b|ac){64,}z', 'rep.txt'], b'3:' + b'ac' * 700 + b'z\n', 0),
    (['-filtered-rep-threshold=16', '-o', '-n', '(b|ac){20,}y', 'rep.txt'],
     b'5:' + b'b' * 25 + b'y\n5:' + b'b' * 40 + b'y\n5:' + b'ac' * 35 + b'y\n5:' + b'ac' * 30 + b'y\n', 0),
    (['-filtered-rep-threshold=16', '--replace=<>', '(b|ac){20,}y', 'rep.txt'], b'x<> <> x<> x<>\n', 0),
    (['-filtered-rep-threshold=16', '-o', '-n', '-b', 'x(?=(?:b|ac){20,}y)', 'rep.txt'],
     b'5:3317:x\n5:3387:x\n5:3460:x\n', 0),
    # R{m,} with a run of 1500 linked occurrences (there is no limit); a run
    # with no last is not a match.
    (['-o', '(b|ac){64,}y', 'run.txt'], b'b' * 1500 + b'y\n' + b'b' * 100 + b'y\n', 0),
    (['--colors=always', '(b|ac){64,}y', 'run.txt'],
     b'\x1b[01;31m\x1b[K' + b'b' * 1500 + b'y\x1b[m\n\x1b[01;31m\x1b[K' + b'b' * 100 + b'y\x1b[m\n', 0),
    (['-o', '-n', '(b|ac){70}', 'rep.txt'], b'2:' + b'b' * 80 + b'\n3:' + b'ac' * 700 + b'\n', 0),
    (['-o', '-n', '(a?bc?){64}', 'rep.txt'], b'2:' + b'b' * 80 + b'\n4:' + b'abc' * 40 + b'ab' * 30 + b'\n', 0),
    (['--colors=always', '(a?bc?){64}q', 'rep.txt'],
     b'q' + b'abc' * 6 + b'\x1b[01;31m\x1b[K' + b'abc' * 34 + b'ab' * 30 + b'q\x1b[m' + b'bc' * 10 + b'\n', 0),
    (['-o', '-n', 'c[ab]{3,9}c', 'pre.txt'], b'1:cababcbabac\n2:cbababac\n3:cababbac\n', 0),  # union: cababcbabac
    (['-o', '-n', 'c(ab|ba){2,3}c', 'pre.txt'], b'1:cababcbabac\n2:cbababac\n3:cababbac\n', 0),  # union: cababcbabac
    (['-o', '-n', 'c(ab|q){2,40}c', 'pre.txt'], b'1:cababc\n3:cqqabc\n', 0),
    (['-o', '-n', 'c[ab]{3,}cd?', 'pre.txt'],
     b'1:cababcbabac\n2:c' + b'ab' * 1200 + b'cbababacd\n3:cababbac\n', 0),  # union: the two matches of line 2
    (['-UnicodeIndexing', '-o', '-n', '\u0436(\u00e9a|a\u00e9){2,6}\u0436', 'pre.txt'],
     '4:\u0436\u00e9aa\u00e9\u0436\n'.encode('utf-8'), 0),
    (['--replace=<>', '^[ab]{0,70}c', 'start.txt'], b'<>\n<>\n<>\n<>\n<>\n<>ab\n<>abc\n<>ababc\n', 0),
    (['--replace=<>', '^(ab|ba){0,9}c', 'start.txt'], b'<>\n<>\n<>\n<>\n<>ab\n<>abc\n<>ababc\n', 0),
    (['-UnicodeIndexing', '--replace=<>', '^[ab]{0,70}c', 'start.txt'],
     b'<>\n<>\n<>\n<>\n<>\n<>ab\n<>abc\n<>ababc\n', 0),
    (['--replace=<>', 'c(ab|q){2,40}cd', 'pys.txt'], b'<> <>\ncqcd <> x<>cabcd\n', 0),
    (['--replace=<>', 'xc[ab]{2,30}cd', 'pys.txt'], b'cqcd cabqqcd <>cabcd\n', 0),
    (['-o', '-n', '-b', 'x(?=c[ab]{3,7000}c)', 'pys.txt'], b'2:28:x\n4:51:x\n', 0),
    (['--replace=<>', '[aé](?![bé])', 'u8sr.txt'], b'a\xc3\xa9b<>xaby<>\xe2\x82\xac<><>\n\xd0\xb6q\xd0\xb6xbq\xd0\xb6<>\xe2\x82\xacyd\nx<><>xd\xe2\x82\xac\xe2\x82\xac\xd0\xb6d q\xe2\x82\xac<>\xd0\xb6\n', 0),
    (['-UnicodeIndexing', '--replace=<>', '[aé](?![bé])', 'u8sr.txt'], b'a\xc3\xa9b<>xaby<>\xe2\x82\xac<><>\n\xd0\xb6q\xd0\xb6xbq\xd0\xb6<>\xe2\x82\xacyd\nx<><>xd\xe2\x82\xac\xe2\x82\xac\xd0\xb6d q\xe2\x82\xac<>\xd0\xb6\n', 0),
    (['--replace=<>', '€[aé]{2}|ж[bx€]{1,2}q', 'u8sr.txt'], b'a\xc3\xa9b\xc3\xa9xaby\xc3\xa9<>\n\xd0\xb6q<>\xd0\xb6\xc3\xa9\xe2\x82\xacyd\n', 0),
    (['-UnicodeIndexing', '--replace=<>', '€[aé]{2}|ж[bx€]{1,2}q', 'u8sr.txt'], b'a\xc3\xa9b\xc3\xa9xaby\xc3\xa9<>\n\xd0\xb6q<>\xd0\xb6\xc3\xa9\xe2\x82\xacyd\n', 0),
    (['--replace=<>', 'éx[ab]*y', 'u8sr.txt'], b'a\xc3\xa9b<>\xc3\xa9\xe2\x82\xacaa\n', 0),
    (['-UnicodeIndexing', '--replace=<>', 'éx[ab]*y', 'u8sr.txt'], b'a\xc3\xa9b<>\xc3\xa9\xe2\x82\xacaa\n', 0),
    (['--replace=<>', '(?:[aé]|€€)[xж]{0,2}d', 'u8sr.txt'], b'x\xc3\xa9<><> q\xe2\x82\xac\xc3\xa9\xd0\xb6\n', 0),
    (['-UnicodeIndexing', '--replace=<>', '(?:[aé]|€€)[xж]{0,2}d', 'u8sr.txt'], b'x\xc3\xa9<><> q\xe2\x82\xac\xc3\xa9\xd0\xb6\n', 0),
    (['-o', 'éx[ab]*y', 'u8sr.txt'], b'\xc3\xa9xaby\n', 0),
    (['-UnicodeIndexing', '-o', 'éx[ab]*y', 'u8sr.txt'], b'\xc3\xa9xaby\n', 0),
    (['-o', 'q[éж€]{2}', 'u8sr.txt'], b'q\xd0\xb6\xc3\xa9\nq\xe2\x82\xac\xc3\xa9\n', 0),
    (['-UnicodeIndexing', '-o', 'q[éж€]{2}', 'u8sr.txt'], b'q\xd0\xb6\xc3\xa9\nq\xe2\x82\xac\xc3\xa9\n', 0),
    (['-o', '--colors=always', 'beta', 'c.txt'], b'\x1b[01;31m\x1b[Kbeta\x1b[m\x1b[K\n\x1b[01;31m\x1b[Kbeta\x1b[m\x1b[K\n\x1b[01;31m\x1b[Kbeta\x1b[m\x1b[K\n\x1b[01;31m\x1b[Kbeta\x1b[m\x1b[K\n', 0),
    # The escapes, merged from a repeating template or (=0) inserted one string at a time: spans
    # at both ends of a line and of the file, one after another and with context lines.
    (['--colors=always', 'foo', 'a.txt'], b'\x1b[01;31m\x1b[Kfoo\x1b[m bar \x1b[01;31m\x1b[Kfoo\x1b[m\nx \x1b[01;31m\x1b[Kfoo\x1b[m\n\x1b[01;31m\x1b[Kfoofoo\x1b[m end\nlast \x1b[01;31m\x1b[Kfoo\x1b[m\n', 0),
    (['--ColourizeByTemplate=0', '--colors=always', 'foo', 'a.txt'], b'\x1b[01;31m\x1b[Kfoo\x1b[m bar \x1b[01;31m\x1b[Kfoo\x1b[m\nx \x1b[01;31m\x1b[Kfoo\x1b[m\n\x1b[01;31m\x1b[Kfoofoo\x1b[m end\nlast \x1b[01;31m\x1b[Kfoo\x1b[m\n', 0),
    (['--colors=always', '-n', '[a-z]+', 'a.txt', 'b.txt'], b'a.txt:1:\x1b[01;31m\x1b[Kfoo\x1b[m \x1b[01;31m\x1b[Kbar\x1b[m \x1b[01;31m\x1b[Kfoo\x1b[m\na.txt:2:\x1b[01;31m\x1b[Knone\x1b[m\na.txt:3:\x1b[01;31m\x1b[Kx\x1b[m \x1b[01;31m\x1b[Kfoo\x1b[m\na.txt:4:\x1b[01;31m\x1b[Knone\x1b[m\na.txt:5:\x1b[01;31m\x1b[Knone\x1b[m\na.txt:6:\x1b[01;31m\x1b[Knone\x1b[m\na.txt:7:\x1b[01;31m\x1b[Kfoofoo\x1b[m \x1b[01;31m\x1b[Kend\x1b[m\na.txt:8:\x1b[01;31m\x1b[Klast\x1b[m \x1b[01;31m\x1b[Kfoo\x1b[m\nb.txt:1:\x1b[01;31m\x1b[Kb\x1b[m \x1b[01;31m\x1b[Kfoo\x1b[m\n', 0),
    (['--ColourizeByTemplate=0', '--colors=always', '-n', '[a-z]+', 'a.txt', 'b.txt'], b'a.txt:1:\x1b[01;31m\x1b[Kfoo\x1b[m \x1b[01;31m\x1b[Kbar\x1b[m \x1b[01;31m\x1b[Kfoo\x1b[m\na.txt:2:\x1b[01;31m\x1b[Knone\x1b[m\na.txt:3:\x1b[01;31m\x1b[Kx\x1b[m \x1b[01;31m\x1b[Kfoo\x1b[m\na.txt:4:\x1b[01;31m\x1b[Knone\x1b[m\na.txt:5:\x1b[01;31m\x1b[Knone\x1b[m\na.txt:6:\x1b[01;31m\x1b[Knone\x1b[m\na.txt:7:\x1b[01;31m\x1b[Kfoofoo\x1b[m \x1b[01;31m\x1b[Kend\x1b[m\na.txt:8:\x1b[01;31m\x1b[Klast\x1b[m \x1b[01;31m\x1b[Kfoo\x1b[m\nb.txt:1:\x1b[01;31m\x1b[Kb\x1b[m \x1b[01;31m\x1b[Kfoo\x1b[m\n', 0),
    (['--colors=always', '-z', 'beta', 'z.txt'], b'\x1b[01;31m\x1b[Kbeta\x1b[m two \x1b[01;31m\x1b[Kbeta\x1b[m\x00', 0),
    (['--ColourizeByTemplate=0', '--colors=always', '-z', 'beta', 'z.txt'], b'\x1b[01;31m\x1b[Kbeta\x1b[m two \x1b[01;31m\x1b[Kbeta\x1b[m\x00', 0),
    (['--colors=always', '-C1', 'x', 'a.txt'], b'none\n\x1b[01;31m\x1b[Kx\x1b[m foo\nnone\n', 0),
    (['--ColourizeByTemplate=0', '--colors=always', '-C1', 'x', 'a.txt'], b'none\n\x1b[01;31m\x1b[Kx\x1b[m foo\nnone\n', 0),
    (['-b', 'foo', 'a.txt'], b'0:foo bar foo\n17:x foo\n38:foofoo end\n49:last foo\n', 0),  # union: foofoo
    (['-b', '-n', 'beta', 'c.txt'], b'1:0:alpha beta gamma\n3:30:\xce\xb2eta \xce\xa9mega \xc3\xbcn\xc3\xafcode beta\n8:66:beta at start and end beta\n', 0),
    (['-b', 'foo', 'a.txt', 'b.txt'], b'a.txt:0:foo bar foo\na.txt:17:x foo\na.txt:38:foofoo end\na.txt:49:last foo\nb.txt:0:b foo\n', 0),  # union: foofoo
    (['-b', '-z', 'gamma', 'z.txt'], b'24:gamma\x00', 0),
    (['-b', '-v', 'beta', 'c.txt'], b'17:nothing here\n58:x\n60:y\n62:z\n64:w\n93:plain\n99:gamma gamma\n', 0),
    (['-C1', '-n', 'foo', 'a.txt'], b'1:foo bar foo\n2-none\n3:x foo\n4-none\n--\n6-none\n7:foofoo end\n8:last foo\n', 0),  # union: foofoo
    (['-A1', '-B1', 'foo', 'a.txt', 'b.txt'], b'a.txt:foo bar foo\na.txt-none\na.txt:x foo\na.txt-none\n--\na.txt-none\na.txt:foofoo end\na.txt:last foo\n--\nb.txt:b foo\n', 0),  # union: foofoo
    (['-m1', '-A2', '-n', 'beta', 'c.txt'], b'1:alpha beta gamma\n2-nothing here\n3-\xce\xb2eta \xce\xa9mega \xc3\xbcn\xc3\xafcode beta\n', 0),
    (['-B3', '-n', 'plain', 'c.txt'], b'6-z\n7-w\n8-beta at start and end beta\n9:plain\n', 0),
    (['-C1', '-n', '-b', 'gamma', 'c.txt'], b'1:0:alpha beta gamma\n2-17-nothing here\n--\n9-93-plain\n10:99:gamma gamma\n', 0),
    (['-A1', '-z', 'beta', 'z.txt'], b'beta two beta\x00three\x00', 0),
    # The last line has no line feed: nothing is added to it but that.
    (['$', 'end1.txt'], b'a\n', 0),
    (['-scanmatch-blocks=1', '-segment-size=1', '', 'end511.txt'], b'a' * 511 + b'\n', 0),
    (['-scanmatch-blocks=1', '-segment-size=1', '$', 'end512.txt'], b'a' * 512 + b'\n', 0),
    (['-scanmatch-blocks=1', '-segment-size=1', '-n', '^', 'end1023.txt'], b'1:b\n2:' + b'a' * 1021 + b'\n', 0),
    (['-scanmatch-blocks=1', '-segment-size=1', '-A1', 'b', 'end1023.txt'], b'b\n' + b'a' * 1021 + b'\n', 0),
    (['-scanmatch-blocks=1', '-segment-size=1', '-Unicode-lines', 'a$', 'end1023.txt'], b'a' * 1021 + b'\n', 0),
    (['-segment-size=1', '-m2', 'a*', 'end4095.txt'], b'b\n' + b'a' * 4093 + b'\n', 0),
]

# The pipeline does not hold the text from one occurrence of the class of a filtered
# repetition to the next (gap.txt has none): the RE, and the file.  No buffer may grow to
# BUFFER_LIMIT positions, as -TraceDynamicBuffers reports them.
BOUNDED_BUFFERS = [('(?:cd|ef){64,200}', 'gap.txt')]
BUFFER_LIMIT = 1 << 20


def largest_buffer(trace):
    # A line for each size of a buffer: the kernel, its output port, the name of the stream
    # set, its number, the segment and the capacity.
    return max((int(n) for n in re.findall(r'\sO\d+\s+\S+\s+\d+\s+\d+\s+(\d+)\s*$', trace, re.M)), default=None)


def main():
    icgrep = os.path.abspath(sys.argv[1])
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name, text in FILES.items():
            with open(os.path.join(tmp, name), 'wb') as f:
                f.write(text.encode('utf-8'))
        for args, want, status in CASES:
            case = testcase.case_id('grep_output', args)
            if not testcase.selected(case):
                continue
            try:
                run = testcase.run(case, [icgrep] + args, capture_output=True, cwd=tmp, timeout=60)
            except subprocess.TimeoutExpired:
                failures += 1
                print('FAIL icgrep %s: no result in 60 s' % ' '.join(args))
                continue
            if (run.stdout, run.returncode) != (want, status):
                failures += 1
                print('FAIL icgrep %s:\n  want %r (exit %d)\n  got  %r (exit %d)\n%s'
                      % (' '.join(args), want, status, run.stdout, run.returncode,
                         run.stderr.decode('utf-8', 'replace')))
        for pattern, name in BOUNDED_BUFFERS:
            args = ['-TraceDynamicBuffers', '-thread-num=1', '-c', pattern, name]
            case = testcase.case_id('grep_output', args)
            if not testcase.selected(case):
                continue
            run = testcase.run(case, [icgrep] + args, capture_output=True, cwd=tmp, timeout=60)
            largest = largest_buffer(run.stderr.decode('utf-8', 'replace'))
            if (run.stdout != b'0\n') or (largest is None) or (largest >= BUFFER_LIMIT):
                failures += 1
                print('FAIL icgrep %s: output %r, exit %d, largest buffer %s positions (limit %d)'
                      % (' '.join(args), run.stdout, run.returncode, largest, BUFFER_LIMIT))
    print('%d cases, %d failures%s' % (len(CASES) + len(BOUNDED_BUFFERS), failures, testcase.left_out()))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
