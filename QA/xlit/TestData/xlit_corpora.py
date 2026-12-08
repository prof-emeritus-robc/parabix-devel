#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

#  xlit_corpora.py: the 20 MB inputs of the xlit performance surveys
#  (tools/ldml/xlit_perf_survey.py, xlit_icu_survey.py, icu4j_compare.py).
#
#  xlit_corpora.py --xlit <xlit> [--out <dir>]
#      Builds a 20 MB input in the source of each transform xlit knows (see
#      Corpora) in <dir>/corpora (default: the directory of this script,
#      QA/xlit/TestData), with <corpus>.line, its first line (the input of
#      the cold and warm runs), and records which input each transform uses in
#      <dir>/inputs.json; its paths are relative to <dir>.  A corpus already
#      there is kept, so a run after new transforms only adds their inputs.
#      The corpora are not in git (only inputs.json and the .line files are):
#      building them again needs the Wikibooks dumps of ~/Wikibooks.
#
#  Corpora: the input of a transform is text in its source (the part of its
#  canonical name before the first '-'), chosen in this order:
#    1. natural text in that language or script: Twain (see --twain) for
#       Latin and English, the Wikibooks dumps of ~/Wikibooks (the text of
#       the articles, without the lines of templates, tables and links) for
#       de, es, fi, fr, id, tr, vi, ar, fa, el, ru, ja, ko, th, zh, and a mix of
#       all of them for Any;
#    2. the sources of the CLDR test files of the transforms with that source,
#       shuffled and joined into lines of about 70 characters;
#    3. natural text of a related language (Cyrillic languages: ru; ...);
#    4. text produced by a transform into that source from an input of these
#       kinds (Latn-Deva on English, Any-NFD on Korean for Jamo, Any-Hex/Java
#       for Hex-Any, ...);
#    5. English.
#  Each input is repeated or cut (at a line end) to 20,000,000 bytes.

import argparse
import html
import json
import os
import random
import re
import subprocess
import sys

SIZE = 20000000
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
#  Twain.txt left the tree with 1dbe92564; it is read from the commit before
#  unless --twain names a copy.
TWAIN_COMMIT = '1dbe92564^'
TWAIN_PATH = 'QA/TestCorpora/Twain.txt'
WIKI = os.path.expanduser('~/Wikibooks')
NATURAL = {
    'en': 'Twain',
    'de': 'dewikibooks-20141216-pages-articles.xml', 'es': 'eswikibooks-20141223-pages-articles.xml',
    'fi': 'fiwikibooks-20141221-pages-articles.xml', 'fr': 'frwikibooks-20150106-pages-articles.xml',
    'id': 'idwikibooks-20141221-pages-articles.xml', 'tr': 'trwikibooks-20141227-pages-articles.xml',
    'vi': 'viwikibooks-20141221-pages-articles.xml', 'ar': 'arwikibooks-20150102-pages-articles.xml',
    'fa': 'fawikibooks-20141217-pages-articles.xml', 'el': 'elwikibooks-20141226-pages-articles.xml',
    'ru': 'ruwikibooks-20150123-pages-articles.xml', 'ja': 'jawikibooks-20150103-pages-articles.xml',
    'ko': 'kowikibooks-20141223-pages-articles.xml', 'th': 'thwikibooks-20150104-pages-articles.xml',
    'zh': 'zhwikibooks-20141225-pages-articles.xml',
}
#  Source tags written in natural text of one of the corpora.
EXACT = {
    'Latn': 'en', 'Latin': 'en', 'en': 'en', 'ASCII': 'en', 'Publishing': 'en', 'Accents': 'en',
    'de': 'de', 'es': 'es', 'es_419': 'es', 'fi': 'fi', 'fr': 'fr', 'id': 'id', 'tr': 'tr', 'vi': 'vi',
    'ar': 'ar', 'Arab': 'ar', 'fa': 'fa', 'el': 'el', 'Grek': 'el', 'ru': 'ru', 'Cyrl': 'ru',
    'ja': 'ja', 'Jpan': 'ja', 'Hira': 'ja', 'Kana': 'ja', 'Hrkt': 'ja', 'ja_Hrkt': 'ja',
    'Halfwidth': 'ja', 'Fullwidth': 'ja',
    'ko': 'ko', 'Hang': 'ko', 'th': 'th', 'Thai': 'th',
    'zh': 'zh', 'Han': 'zh', 'Hani': 'zh', 'Hans': 'zh', 'Hant': 'zh', 'Any': 'mix',
}
#  Source tags with natural text of a related language (after the test data).
APPROX = {
    'uk': 'ru', 'be': 'ru', 'bg': 'ru', 'mk': 'ru', 'sr': 'ru', 'kk': 'ru', 'ky': 'ru', 'mn': 'ru',
    'tk_Cyrl': 'ru', 'uz_Cyrl': 'ru', 'az_Cyrl': 'ru', 'az': 'tr', 'ps': 'ar', 'ug': 'ar',
    'uz_Latn': 'tr', 'lt': 'en', 'nl': 'de',
}
LONG_SCRIPT = {'Bengali': 'Beng', 'Devanagari': 'Deva', 'Gujarati': 'Gujr', 'Gurmukhi': 'Guru',
               'Kannada': 'Knda', 'Malayalam': 'Mlym', 'Oriya': 'Orya', 'Tamil': 'Taml', 'Telugu': 'Telu'}
#  Source tags produced by a transform from the input of another tag.
GENERATE = {
    'InterIndic': ('Deva-InterIndic', 'Deva'),
    'Jamo': ('Any-NFD', 'ko'), 'ConjoiningJamo': ('Any-NFD', 'ko'),
    'Spacedhan': ('Han-Spacedhan', 'zh'),
    'ThaiLogical': ('Thai-ThaiLogical', 'th'), 'ThaiSemi': ('Thai-ThaiSemi', 'th'),
    'Pinyin': ('Han-Latin', 'zh'), 'zh_Latn_PINYIN': ('Han-Latin', 'zh'),
    'NumericPinyin': ('Latin-NumericPinyin', 'Pinyin'),
    'Name': ('Any-Name', 'mix1'),
    'ru_Latn': ('ru-ru_Latn/BGN', 'ru'), 'ja_Latn': ('Jpan-Latn', 'ja'),
    'und_FONIPA': ('es-es_FONIPA', 'es'), 'es_FONIPA': ('es-es_FONIPA', 'es'),
    'Ethi': ('Latn-Ethi', 'en'), 'am': ('Latn-Ethi', 'en'), 'am_Ethi': ('Latn-Ethi', 'en'),
    'byn_Ethi': ('Latn-Ethi', 'en'), 'gz_Ethi': ('Latn-Ethi', 'en'), 'sgw_Ethi': ('Latn-Ethi', 'en'),
    'hy': ('Latn-Armn', 'en'), 'hy_AREVMDA': ('Latn-Armn', 'en'), 'he': ('Latn-Hebr', 'en'),
    'ka': ('Latn-Geor', 'en'), 'dv': ('Latn-Thaa', 'en'),
}


def tag_of(name):
    t = name.split('-')[0]
    return LONG_SCRIPT.get(t, t)


def list_transforms(xlit):
    out = subprocess.run([xlit, '--list-transforms'], capture_output=True, text=True, check=True).stdout
    entries = {}
    for line in out.splitlines():
        if not line.strip():
            continue
        fields = [f.strip() for f in line.split('  ')]
        entries[fields[0]] = dict(builtin='[built-in]' in fields[1:], internal='[internal]' in fields[1:],
                                  aliases=[f for f in fields[1:] if not f.startswith('[')])
    return entries


def write_sized(path, lines):
    #  lines repeated or cut (at a line end) to SIZE bytes.
    lines = [l for l in lines if l.strip()]
    if not lines:
        raise RuntimeError('no text for ' + path)
    data = [(l.rstrip('\n') + '\n').encode('utf-8') if isinstance(l, str) else l.rstrip(b'\n') + b'\n'
            for l in lines]
    total = 0
    with open(path, 'wb') as f:
        while True:
            for b in data:
                if total + len(b) > SIZE:
                    return
                f.write(b)
                total += len(b)


def wiki_lines(path, limit=80 << 20):
    with open(path, encoding='utf-8', errors='replace') as f:
        text = f.read(limit)
    lines = []
    for m in re.finditer(r'<text[^>]*>(.*?)</text>', text, re.S):
        for l in html.unescape(m.group(1)).split('\n'):
            s = l.strip()
            if not s or s[0] in '{|!<=_#:;' or (s.startswith('[[') and s.endswith(']]')):
                continue
            #  The text of the wiki markup: templates and tags removed, links
            #  replaced by their text, no quote marks.
            for _ in range(3):
                s = re.sub(r'\{\{[^{}]*\}\}', '', s)
            s = re.sub(r'\[\[(?:[^\[\]|]*\|)?([^\[\]]*)\]\]', r'\1', s)
            s = re.sub(r'\[https?://\S*\s?([^\]]*)\]', r'\1', s)
            s = re.sub(r'<[^>]*>', '', s)
            s = re.sub(r"'{2,}", '', s).strip(' *')
            if len(s) >= 20:
                lines.append(s)
    return lines


def twain_lines(args):
    if args.twain:
        with open(args.twain, 'rb') as f:
            return f.read().split(b'\n')
    return subprocess.run(['git', '-C', ROOT, 'show', TWAIN_COMMIT + ':' + TWAIN_PATH],
                          capture_output=True, check=True).stdout.split(b'\n')


class Corpora:
    def __init__(self, args, entries):
        self.args, self.entries = args, entries
        self.dir = os.path.join(args.out, 'corpora')
        os.makedirs(self.dir, exist_ok=True)
        self.pools = self.test_pools()
        self.made = {}

    def test_pools(self):
        index = {}
        for name, e in self.entries.items():
            for n in [name] + e['aliases']:
                index.setdefault(n.lower(), name)
        pools = {}
        d = self.args.test_data
        for f in sorted(os.listdir(d)):
            name = index.get(f[:-4].lower()) if f.endswith('.txt') else None
            if name is None:
                continue
            with open(os.path.join(d, f), encoding='utf-8') as t:
                src = [l.split('\t')[0] for l in t if '\t' in l and not l.startswith('#')]
            pools.setdefault(tag_of(name), []).extend(s for s in src if s.strip())
        return pools

    def path(self, key):
        return os.path.join(self.dir, key.replace('/', '%') + '.txt')

    #  The corpus of a source tag: (key, description).
    def resolve(self, tag):
        if tag in EXACT:
            return self.natural(EXACT[tag])
        if len(set(self.pools.get(tag, []))) >= 10:
            return self.pool(tag)
        if tag in APPROX:
            return self.natural(APPROX[tag])
        gen = GENERATE.get(tag)
        if gen is None and 'Latn-' + tag in self.entries:
            gen = ('Latn-' + tag, 'en')
        if gen is None and tag.endswith('_FONIPA'):
            base = tag[:-len('_FONIPA')]
            if base + '-' + tag in self.entries:
                gen = (base + '-' + tag, base)
        if gen is None and tag == 'Hex':
            gen = ('Any-Hex/Java', 'mix1')
        if gen is not None:
            return self.generated(*gen)
        return self.natural('en')

    def natural(self, lang):
        key = 'nat-' + lang
        if key not in self.made:
            p = self.path(key)
            if not os.path.exists(p):
                if lang in ('mix', 'mix1'):
                    #  1/16 of each natural corpus, in blocks of 200 lines (mix1: 1/20 of the size).
                    parts = []
                    for l in NATURAL:
                        with open(self.natural(l)[0] and self.path('nat-' + l), 'rb') as f:
                            parts.append(f.read(SIZE // len(NATURAL) // (20 if lang == 'mix1' else 1)).split(b'\n')[:-1])
                    lines = []
                    for i in range(0, max(len(x) for x in parts), 200):
                        for x in parts:
                            lines.extend(x[i:i + 200])
                    if lang == 'mix1':
                        with open(p, 'wb') as f:
                            f.write(b''.join(l + b'\n' for l in lines))
                    else:
                        write_sized(p, lines)
                elif lang == 'en':
                    write_sized(p, twain_lines(self.args))
                else:
                    write_sized(p, wiki_lines(os.path.join(WIKI, NATURAL[lang])))
            self.made[key] = 'natural ' + ({'en': 'English (Twain)', 'mix': 'mix of all the natural corpora',
                                             'mix1': 'mix (1 MB)'}.get(lang, lang + ' Wikibooks'))
        return key, self.made[key]

    def pool(self, tag):
        key = 'pool-' + tag
        if key not in self.made:
            p = self.path(key)
            if not os.path.exists(p):
                words = sorted(set(self.pools[tag]))
                rng = random.Random(1)
                lines, cur = [], []
                n = 0
                while n < SIZE + 1000:
                    w = rng.choice(words)
                    cur.append(w)
                    if sum(len(x) + 1 for x in cur) >= 70:
                        l = ' '.join(cur)
                        lines.append(l)
                        n += len(l.encode('utf-8')) + 1
                        cur = []
                write_sized(p, lines)
            self.made[key] = 'CLDR test sources of %s (%d distinct)' % (tag, len(set(self.pools[tag])))
        return key, self.made[key]

    def generated(self, transform, base):
        bkey, bdesc = self.resolve(base) if base not in ('mix1',) else self.natural('mix1')
        key = 'gen-%s-from-%s' % (transform, bkey)
        if key not in self.made:
            p = self.path(key)
            if not os.path.exists(p):
                tmp = p + '.tmp'
                with open(tmp, 'wb') as out:
                    r = subprocess.run([self.args.xlit, '-object-cache-dir=' + os.path.join(self.args.out, 'gencache'),
                                        transform, self.path(bkey)], stdout=out, stderr=subprocess.PIPE)
                if r.returncode != 0:
                    raise RuntimeError('%s failed: %s' % (transform, r.stderr.decode()[:500]))
                with open(tmp, 'rb') as f:
                    data = f.read()
                #  Any-Hex and Any-Name encode the line ends too: lines again.
                for nl in (b'\\u000A', b'\\x{A}', b'\\x{000A}', b'&#xA;', b'&#10;', b'U+000A', b'\\N{<control-000A>}'):
                    if data.count(b'\n') < 100 and nl in data:
                        data = data.replace(nl, nl + b'\n')
                write_sized(p, data.split(b'\n'))
                os.remove(tmp)
            self.made[key] = '%s of %s' % (transform, bdesc)
        return key, self.made[key]


def build_corpora(args):
    entries = list_transforms(args.xlit)
    c = Corpora(args, entries)
    inputs = {}
    for name in entries:
        tag = tag_of(name)
        try:
            if name.startswith('Hex-Any'):
                #  Each variant of Hex-Any on the escapes of its Any-Hex.
                key, desc = c.generated('Any-Hex/' + (name.split('/')[1] if '/' in name else 'Java'), 'mix1')
            else:
                key, desc = c.resolve(tag)
        except RuntimeError as e:
            print('%s: %s; English instead' % (name, e), file=sys.stderr)
            key, desc = c.natural('en')
        inputs[name] = dict(corpus=key, path=os.path.relpath(c.path(key), args.out), desc=desc)
        print(name, '->', desc, flush=True)
    for key in set(i['corpus'] for i in inputs.values()):
        with open(c.path(key), 'rb') as f:
            first = b''
            for l in f:
                if l.strip():
                    first = l
                    break
        with open(c.path(key) + '.line', 'wb') as f:
            f.write(first)
    with open(os.path.join(args.out, 'inputs.json'), 'w') as f:
        json.dump(inputs, f, indent=1, ensure_ascii=False)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--xlit', required=True)
    ap.add_argument('--out', default=HERE)
    ap.add_argument('--test-data', default=os.path.join(ROOT, 'third_party/cldr/common/testData/transforms'))
    ap.add_argument('--twain', help='Twain.txt (default: from git, %s:%s)' % (TWAIN_COMMIT, TWAIN_PATH))
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    build_corpora(args)


if __name__ == '__main__':
    main()
