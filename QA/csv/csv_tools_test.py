#!/usr/bin/env python3
#
# Part of the Parabix Project, under the Open Software License 3.0.
# SPDX-License-Identifier: OSL-3.0
#
# Regression cases of cutcsv, grepcsv and csv2json: header records and
# --columns lists by the CSV rules (quoted names, doubled quotes, line breaks
# within quotes), the options of each tool, grepcsv's header line
# (--keep-header), and the spaces outside the quotes of quoted fields
# (README-csv.md).
#
# Usage: python3 csv_tools_test.py [--flags='...'] <bin directory>
#
# Each case names a tool, its arguments, its input files (written to a
# temporary directory; the first is the input file of the tool, and {dir} in
# an argument is that directory) and its expected standard output, or that it
# fails (a usage error).
#

import argparse
import concurrent.futures
import os
import shlex
import subprocess
import sys
import tempfile

#  A header record with a quoted name containing a comma (and spaces outside
#  its quotes), doubled quotes, a line break, spaces within quotes, and a name
#  longer than 24 bytes.
QUOTED_HEADERS = ('Id, "Last, First" ,"Say ""hi""","Two\nLines","  pad  ",A very long column name over 24 bytes\n'
                  '1,"Smith, Ann",yes,x,p,long1\n'
                  '2,"Jones, Bob",no,y,q,long2\n')
NO_HEADER = '1,"Smith, Ann",yes\n2,"Jones, Bob",no\n'
ADDRESSES = ('Name,Street,City,Province\n'
             'Ann,"1 Main St, Apt 2",Burnaby,BC\n'
             'Bob,2 Oak Ave,Toronto,ON\n')

#  Spaces outside quotes: around quoted fields (deleted), in unquoted fields
#  (data), within quotes (data), and around a field with something else outside
#  its quotes (kept: not a quoted field); tabs as spaces.
OUTER_SPACES = ('a,b,c\n'
                '  "x, y" , plain ,"q"  \n'
                '1, "" ,"  in  "\n'
                '2,"a" x, "b"z\n'
                '3,\t"t"\t,x\n')
OUTER_SPACES_STD = ('a,b,c\n'
                    '"x, y", plain ,"q"\n'
                    '1,"","  in  "\n'
                    '2,"a" x,"b"z\n'
                    '3,"t",x\n')
WELL_FORMED = 'a,b,c\n  "x, y" , plain ,"q"  \n1, "" ,"  in  "\n'
WELL_FORMED_JSON = '[\n{"a":"x, y","b":" plain ","c":"q"},\n{"a":1,"b":"","c":"  in  "}]\n'
ATOMIC = 'c,d\né,1\n"a""b",2\nab,3\n"éa""",a\n4,"a""c"\n'
MULTIBYTE = 'a→b\n «p« →1\n«x« → «y« \n'


def crlf(text):
    return text.replace('\n', '\r\n')


#  (name, tool, args, inputs (name -> text, the first the tool's input), expected output or None for failure)
CASES = [
    # Header records and --columns by the CSV rules.
    ('cut quoted names', 'cutcsv',
     ['--columns="Last, First",Id,"Say ""hi""",Two\nLines,"  pad  ",A very long column name over 24 bytes'],
     {'q.csv': QUOTED_HEADERS},
     '"Last, First",Id,"Say ""hi""","Two\nLines","  pad  ",A very long column name over 24 bytes\n'
     '"Smith, Ann",1,yes,x,p,long1\n"Jones, Bob",2,no,y,q,long2\n'),
    ('cut range with quoted ends', 'cutcsv', ['--columns="Last, First"-"Two\nLines"'], {'q.csv': QUOTED_HEADERS},
     '"Last, First","Say ""hi""","Two\nLines"\n"Smith, Ann",yes,x\n"Jones, Bob",no,y\n'),
    ('cut --headers with quoted name', 'cutcsv', ['--headers=Id,"Last, First",S', '--columns="Last, First"'],
     {'n.csv': NO_HEADER}, '"Smith, Ann"\n"Jones, Bob"\n'),
    ('cut --headers-from-file with quoted name', 'cutcsv',
     ['--headers={dir}/hdr.txt', '--headers-from-file', '--columns="a, b"'],
     {'two.csv': '1,2\n', 'hdr.txt': '"a, b",c\n'}, '1\n'),
    ('json names escaped', 'csv2json', ['--field-name-max-length=40'], {'q.csv': QUOTED_HEADERS},
     '[\n{"Id":1,"Last, First":"Smith, Ann","Say \\"hi\\"":"yes","Two\\nLines":"x","  pad  ":"p",'
     '"A very long column name over 24 bytes":"long1"},\n'
     '{"Id":2,"Last, First":"Jones, Bob","Say \\"hi\\"":"no","Two\\nLines":"y","  pad  ":"q",'
     '"A very long column name over 24 bytes":"long2"}]\n'),
    ('json rejects --columns', 'csv2json', ['--columns=1'], {'a.csv': ADDRESSES}, None),
    ('json rejects --zero', 'csv2json', ['--zero'], {'a.csv': ADDRESSES}, None),

    # grepcsv: the header line is never a matching row; --keep-header.
    ('grep header record not searched', 'grepcsv', ['--regex=Lines'], {'q.csv': QUOTED_HEADERS}, ''),
    ('grep --keep-header, no match', 'grepcsv', ['--keep-header', '--regex=Zebra'], {'a.csv': ADDRESSES},
     'Name,Street,City,Province\n'),
    ('grep --keep-header, header of two lines', 'grepcsv', ['--keep-header', '--regex=Smith'],
     {'q.csv': QUOTED_HEADERS},
     'Id, "Last, First" ,"Say ""hi""","Two\nLines","  pad  ",A very long column name over 24 bytes\n'
     '1,"Smith, Ann",yes,x,p,long1\n'),
    ('grep --keep-header with --headers', 'grepcsv',
     ['--keep-header', '--headers=Id,"Last, First","q""x"', '--regex=Bob'], {'n.csv': NO_HEADER},
     'Id,"Last, First","q""x"\n2,"Jones, Bob",no\n'),
    # Spaces outside the quotes of quoted fields: cutcsv.
    ('cut outer spaces', 'cutcsv', [], {'s.csv': OUTER_SPACES}, OUTER_SPACES_STD),
    ('cut outer spaces, columns reordered', 'cutcsv', ['--columns=3,1'], {'s.csv': OUTER_SPACES},
     'c,a\n"q","x, y"\n"  in  ",1\n"b"z,2\nx,3\n'),
    ('cut --standardize=0 keeps outer spaces', 'cutcsv', ['--standardize=0'], {'s.csv': OUTER_SPACES}, OUTER_SPACES),
    #  (more than a stride of the kernel that rearranges the fields: a record goes on into the next)
    ('cut --standardize=0, records over a stride', 'cutcsv', ['--standardize=0', '--columns=1'],
     {'r.csv': 'abcdefghij,x\n' * 1500}, 'abcdefghij\n' * 1500),
    ("cut outer spaces, -q'", 'cutcsv', ['-q', "'"], {'s.csv': OUTER_SPACES.replace('"', "'")}, OUTER_SPACES_STD),
    ('cut outer spaces, CRLF', 'cutcsv', [], {'s.csv': crlf(OUTER_SPACES)}, OUTER_SPACES_STD),
    ('cut outer spaces, --tabs', 'cutcsv', ['--tabs'], {'s.tsv': 'a\tb\n "t" \t1\n'}, 'a,b\n"t",1\n'),
    ('cut outer spaces, multibyte delimiter and quote', 'cutcsv', ['-d', '→', '-q', '«'], {'m.csv': MULTIBYTE},
     'a,b\n"p",1\n"x","y"\n'),
    ('cut leading outer spaces, unterminated record', 'cutcsv', [], {'s.csv': 'a,b\n1, "x"'}, 'a,b\n1,"x"'),

    # csv2json.
    ('json outer spaces', 'csv2json', [], {'s.csv': WELL_FORMED}, WELL_FORMED_JSON),
    ('json final record ending with CR', 'csv2json', [], {'u.csv': 'a,b\r\n1,2\r'}, '[\n{"a":1,"b":2}]\n'),
    ('json blank lines', 'csv2json', [], {'b.csv': 'a,b\r\n\r\n1,"x\n\ny"\n\n3,4\n\n'},
     '[\n{"a":1,"b":"x\\n\\ny"},\n{"a":3,"b":4}]\n'),
    ('json no data records', 'csv2json', [], {'h.csv': '"a\nb",c\n\n'}, '[]\n'),
    ('json final record without a line end: quotes, outer spaces, malformed', 'csv2json', [],
     {'u.csv': 'a,b,c\n"q\nr", "x" ,"a" y'}, '[\n{"a":"q\\nr","b":"x","c":"a y"}]\n'),
    ('json outer spaces and malformed fields, multibyte delimiter and quote', 'csv2json', ['-d', '→', '-q', '«'],
     {'m.csv': MULTIBYTE + '«d→e« f→«1«2\n'},
     '[\n{"a":"p","b":1},\n{"a":"x","b":"y"},\n{"a":"d→e f","b":"12"}]\n'),

    # csv2json: --field-name-max-length, and distinct field names.
    ('json names truncated to 15 characters by default', 'csv2json', [],
     {'n.csv': 'exactly15 chars,sixteen chars ab,A very long column name\n1,2,3\n'},
     '[\n{"exactly15 chars":1,"sixteen chars a":2,"A very long col":3}]\n'),
    ('json truncated names made distinct', 'csv2json', ['--field-name-max-length=6'],
     {'n.csv': 'Region East,Region West,Region North\n1,2,3\n4,5,6\n'},
     '[\n{"Region":1,"Regio1":2,"Regio2":3},\n{"Region":4,"Regio1":5,"Regio2":6}]\n'),
    ('json short names kept, digits already in use skipped', 'csv2json', ['--field-name-max-length=4'],
     {'n.csv': 'abcde,abcdf,abc1,abcd\n1,2,3,4\n'}, '[\n{"abc2":1,"abc3":2,"abc1":3,"abcd":4}]\n'),
    ('json more than nine truncated names', 'csv2json', ['--field-name-max-length=4'],
     {'n.csv': ','.join('name%c' % c for c in range(97, 109)) + '\n' + ','.join('1' * 12) + '\n'},
     '[\n{' + ','.join('"%s":1' % n for n in ['name'] + ['nam%d' % i for i in range(1, 10)] + ['na10', 'na11'])
     + '}]\n'),
    ('json repeated and empty names', 'csv2json', [], {'n.csv': 'year,year,,,a,a\n1,2,3,4,5,6\n'},
     '[\n{"year":1,"year1":2,"":3,"1":4,"a":5,"a1":6}]\n'),
    ('json repeated names: digits appended up to the length, then replacing', 'csv2json',
     ['--field-name-max-length=4'], {'n.csv': ','.join(['abc'] * 11 + ['abc1']) + '\n' + ','.join('1' * 12) + '\n'},
     '[\n{' + ','.join('"%s":1' % n for n in ['abc'] + ['abc%d' % i for i in range(2, 10)]
                       + ['ab10', 'ab11', 'abc1']) + '}]\n'),
    ('json name length in characters, before escaping', 'csv2json', ['--field-name-max-length=3'],
     {'n.csv': 'été long,日本語名,"""""""q"\n1,2,3\n'}, '[\n{"été":1,"日本語":2,"\\"\\"\\"":3}]\n'),
    ('json --headers names truncated', 'csv2json', ['--headers=abcd,abce', '--field-name-max-length=3'],
     {'n.csv': '1,2\n'}, '[\n{"abc":1,"ab1":2}]\n'),
    ('json --field-name-max-length=0', 'csv2json', ['--field-name-max-length=0'], {'a.csv': ADDRESSES}, None),
    ('json too many names for the length', 'csv2json', ['--field-name-max-length=1'],
     {'n.csv': ','.join('a%d' % i for i in range(11)) + '\n' + ','.join('1' * 11) + '\n'}, None),

    # grepcsv: the search regions skip the quotes and the spaces outside them.
    ('grep -x quoted field with outer spaces', 'grepcsv', ['-x', '--columns=a', '--regex=x, y'],
     {'s.csv': OUTER_SPACES}, '  "x, y" , plain ,"q"  \n'),
    ('grep -x last field with outer spaces, CRLF', 'grepcsv', ['-x', '--columns=c', '--regex=q'],
     {'s.csv': crlf(OUTER_SPACES)}, '  "x, y" , plain ,"q"  \r\n'),
    ('grep -x spaces within quotes', 'grepcsv', ['-x', '--regex=  in  '], {'s.csv': OUTER_SPACES},
     '1, "" ,"  in  "\n'),
    ('grep -x unquoted field keeps its spaces', 'grepcsv', ['-x', '--regex=plain'], {'s.csv': OUTER_SPACES}, ''),
    ('grep -x outer spaces, multibyte delimiter and quote', 'grepcsv',
     ['-x', '-d', '→', '-q', '«', '--columns=b', '--regex=y'], {'m.csv': MULTIBYTE}, '«x« → «y« \n'),
    # A last record without a line end, written as it is in the input.
    ('grep last record without a line end', 'grepcsv', ['--keep-header', '--columns=2', '--regex=x'],
     {'u.csv': 'id,t\n1,ab\n2,xabc'}, 'id,t\n2,xabc'),
    ('grep last record without a line end, no match', 'grepcsv', ['--regex=ab'], {'u.csv': 'id,t\n1,ab\n2,x'}, '1,ab\n'),
    ('grep -x last record without a line end: quotes, outer spaces', 'grepcsv', ['-x', '--columns=2', '--regex=x, y'],
     {'u.csv': 'a,b\n1,z\n2, "x, y" '}, '2, "x, y" '),
    ('grep last record without a line end, multibyte', 'grepcsv',
     ['-x', '-d', '→', '-q', '«', '--columns=b', '--regex=é'], {'u.csv': 'a→b\n1→«é«'}, '1→«é«'),
    ('grep last record ending with CR', 'grepcsv', ['-x', '--columns=2', '--regex=x'], {'u.csv': 'a,b\r\n1,x\r'}, '1,x\r'),
    ('grep header without a line end', 'grepcsv', ['--keep-header', '--regex=a'], {'u.csv': 'a,b'}, 'a,b'),
    ('grep empty match, nothing after the final line feed', 'grepcsv', ['--columns=1', '--regex=^$'],
     {'u.csv': 'a,b\n,x\n1,y\n'}, ',x\n'),
    ('grep -x after an unselected quoted field', 'grepcsv', ['-x', '--columns=b', '--regex=x'],
     {'s.csv': 'a,b\n"q",x\n"x",y\n'}, '"q",x\n'),
    # Atomic groups: the lookaheads for them have the quotes doubled as well.
    ('grep atomic group, the first alternative taken', 'grepcsv', ['--regex=(?>a|a")b'], {'t.csv': ATOMIC}, 'ab,3\n'),
    ('grep atomic group, a quote preferred, --u21', 'grepcsv', ['--u21', '--regex=(?>a"|a)b'], {'t.csv': ATOMIC},
     '"a""b",2\nab,3\n'),
    ('grep -x atomic group', 'grepcsv', ['-x', '--columns=d', '--regex=(?>a|a"c)'], {'t.csv': ATOMIC}, '"éa""",a\n'),
    ('grep atomic group by whole-text reversal', 'grepcsv', ['--reversal=whole', '--regex=(?>.*,|.*")b'],
     {'t.csv': ATOMIC}, '"a""b",2\n'),
]


def run_case(bindir, flags, tmp, case):
    name, tool, args, inputs, expected = case
    for file_name, text in inputs.items():
        with open(os.path.join(tmp, file_name), 'w', encoding='utf-8', newline='') as f:
            f.write(text)
    input_file = os.path.join(tmp, next(iter(inputs)))
    cmd = [os.path.join(bindir, tool)] + flags + [a.replace('{dir}', tmp) for a in args] + [input_file]
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if expected is None:
        if result.returncode == 0:
            return 'expected a usage error, but exit code 0'
        return None
    if result.returncode != 0:
        return 'exit code %d: %s' % (result.returncode, result.stderr.decode('utf-8', 'replace').strip())
    actual = result.stdout.decode('utf-8', 'replace')
    if actual != expected:
        return 'expected %r\n      got %r' % (expected, actual)
    return None


def main():
    parser = argparse.ArgumentParser(description='Regression cases of cutcsv, grepcsv and csv2json.')
    parser.add_argument('bindir', help='directory of the cutcsv, grepcsv and csv2json executables')
    parser.add_argument('--flags', default='', help='extra flags for every tool invocation')
    args = parser.parse_args()
    flags = shlex.split(args.flags)

    def run(case):
        with tempfile.TemporaryDirectory() as tmp:
            return run_case(args.bindir, flags, tmp, case)

    failures = 0
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for case, error in zip(CASES, pool.map(run, CASES)):
            if error:
                failures += 1
                print('FAIL %s (%s %s)\n      %s' % (case[0], case[1], ' '.join(shlex.quote(a) for a in case[2]), error))
    print('%d cases, %d failures' % (len(CASES), failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
