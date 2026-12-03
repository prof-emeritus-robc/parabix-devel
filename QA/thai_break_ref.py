#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  thai_break_ref.py: a reference model of ICU's Any-BreakInternal applied
#  under Thai-Latin's global filter ([[:Thai:] ก-ฺเ-๛]), for the bitstream
#  implementation planned in doc/thai-break-plan.md (step 1).
#
#  It is a direct port of ICU4C:
#    - i18n/brktrans.cpp: BreakTransliterator inserts U+0020 at each word
#      boundary b of the whole text with start <= b < limit of a filtered run,
#      b > 0, and a letter or mark (gc L or M) on both sides;
#    - data/brkitr/rules/word.txt and common/rbbi_cache.cpp: the rule
#      boundaries at the edges of Thai runs, and the dictionary ranges;
#    - common/dictbe.cpp: ThaiBreakEngine::divideUpDictionaryRange;
#    - common/dictionarydata.cpp: BytesDictionaryMatcher::matches over the
#      word list data/brkitr/dictionaries/thaidict.txt.
#  See doc/thai-break-plan.md §2 for what each part does.
#
#  With --icu4j, ICU4J's behaviour instead: its BreakTransliterator's break
#  iterator sees only the filtered run (so each run start is a boundary,
#  where ICU4C's joins a run with a preceding letter: abcภาษา), and its
#  ThaiBreakEngine divides ranges of 4 code points, where ICU4C's needs 5.
#
#  Usage: thai_break_ref.py [--icu4j] [--dict FILE] [FILE]
#  Each line of the input (default stdin) is a text of its own, as uconv and
#  xlit's ICU stage take it; the output has the spaces inserted.

import argparse
import bisect
import os
import sys
import unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
#  ICU 77 implements Unicode 16 (as Python's unicodedata here); the Thai
#  properties used are the same in later versions.
UCD_DIR = os.path.join(ROOT, 'scripts', 'UCD', 'UCD-16.0.0')
DEFAULT_DICT = os.path.join(ROOT, 'third_party', 'icu', 'icu4c', 'source', 'data', 'brkitr',
                            'dictionaries', 'thaidict.txt')


class RangeMap:
    """A UCD property file (cp or lo..hi ; value) as sorted ranges."""

    def __init__(self, path, field=1):
        ranges = []
        with open(path, encoding='utf-8') as f:
            for line in f:
                line = line.split('#', 1)[0].strip()
                if not line:
                    continue
                parts = [p.strip() for p in line.split(';')]
                cps = parts[0].split('..')
                lo = int(cps[0], 16)
                hi = int(cps[-1], 16)
                ranges.append((lo, hi, parts[field]))
        ranges.sort()
        self.los = [r[0] for r in ranges]
        self.ranges = ranges

    def get(self, cp, default=None):
        i = bisect.bisect_right(self.los, cp) - 1
        if i >= 0 and self.ranges[i][0] <= cp <= self.ranges[i][1]:
            return self.ranges[i][2]
        return default


class UCD:
    def __init__(self, ucd_dir=UCD_DIR):
        self.wb = RangeMap(os.path.join(ucd_dir, 'auxiliary', 'WordBreakProperty.txt'))
        self.lb = RangeMap(os.path.join(ucd_dir, 'LineBreak.txt'))
        self.sc = RangeMap(os.path.join(ucd_dir, 'Scripts.txt'))
        self.gcb = RangeMap(os.path.join(ucd_dir, 'auxiliary', 'GraphemeBreakProperty.txt'))

    def word_break(self, cp):
        return self.wb.get(cp, 'Other')

    def is_sa(self, cp):
        return self.lb.get(cp) == 'SA'

    def script(self, cp):
        return self.sc.get(cp, 'Unknown')

    #  The classes of ICU's word.txt.
    def is_exfm(self, cp):          # $ExFm = [$Extend $Format $ZWJ], $Extend less Han
        wb = self.word_break(cp)
        return (wb == 'Extend' and self.script(cp) != 'Han') or wb in ('Format', 'ZWJ')

    def is_dictionary_cjk(self, cp):
        return (self.script(cp) in ('Han', 'Hiragana') or self.word_break(cp) == 'Katakana'
                or 0xAC00 <= cp <= 0xD7A3)

    def is_aletter_plus(self, cp):  # [$ALetter-$dictionaryCJK [$ComplexContext-$Extend-$Control]]
        if self.word_break(cp) == 'ALetter' and not self.is_dictionary_cjk(cp):
            return True
        return (self.is_sa(cp) and not (self.word_break(cp) == 'Extend' and self.script(cp) != 'Han')
                and self.gcb.get(cp) != 'Control')

    def is_ahletter(self, cp):
        return self.is_aletter_plus(cp) or self.word_break(cp) == 'Hebrew_Letter'


def is_letter_or_mark(ch):
    return unicodedata.category(ch)[0] in 'LM'


#  The sets of ThaiBreakEngine (dictbe.cpp).
PAIYANNOI = 0x0E2F
MAIYAMOK = 0x0E46


class ThaiSets:
    def __init__(self, ucd):
        thai = [cp for cp in range(0x0E00, 0x0E80) if ucd.script(cp) == 'Thai']
        #  [[:Thai:] ก-ฺเ-๛]
        self.filter = set(thai) | set(range(0x0E01, 0x0E3B)) | set(range(0x0E40, 0x0E5C))
        #  [[:Thai:]&[:LineBreak=SA:]]
        self.word = {cp for cp in thai if ucd.is_sa(cp)}
        #  [[:Thai:]&[:LineBreak=SA:]&[:M:]] and U+0020
        self.mark = {cp for cp in self.word if unicodedata.category(chr(cp))[0] == 'M'} | {0x20}
        self.end_word = self.word - {0x0E31} - set(range(0x0E40, 0x0E45))
        self.begin_word = set(range(0x0E01, 0x0E2F)) | set(range(0x0E40, 0x0E45))
        self.suffix = {PAIYANNOI, MAIYAMOK}


class Dictionary:
    """thaidict.txt as ICU's gendict reads it: a word per line, '#' comments."""

    def __init__(self, path=DEFAULT_DICT):
        self.words = set()
        with open(path, encoding='utf-8') as f:
            for line in f:
                line = line.lstrip('﻿').split('#', 1)[0].strip()
                if line:
                    self.words.add(line.split()[0])
        self.prefixes = set()       # every prefix of a word (words included)
        self.extendable = set()     # the proper prefixes of words
        for w in self.words:
            for k in range(1, len(w) + 1):
                self.prefixes.add(w[:k])
                if k < len(w):
                    self.extendable.add(w[:k])

    def matches(self, text, start, max_length, limit=20):
        """BytesDictionaryMatcher::matches: the lengths of the words at start
        (at most limit), and the prefix count: the characters read, the one
        that fails to match included.  (Characters outside U+0E00..U+0EFD
        transform to the byte of ZWJ, which no Thai word has: no match.)"""
        lengths = []
        count = 0
        node = ''
        i = start
        while i < len(text):
            node += text[i]
            i += 1
            length_matched = i - start
            count += 1
            if node in self.words:                      # USTRINGTRIE_HAS_VALUE
                if len(lengths) < limit:
                    lengths.append(length_matched)
                if node not in self.extendable:         # USTRINGTRIE_FINAL_VALUE
                    break
            elif node not in self.prefixes:             # USTRINGTRIE_NO_MATCH
                break
            if length_matched >= max_length:
                break
        return lengths, count


class UText:
    """The few UText operations divideUpDictionaryRange uses, by code point
    (every character of a Thai range is in the BMP)."""

    def __init__(self, s):
        self.s = s
        self.i = 0

    def set(self, i):
        self.i = max(0, min(i, len(self.s)))

    def get(self):
        return self.i

    def next32(self):
        if self.i >= len(self.s):
            return -1
        c = ord(self.s[self.i])
        self.i += 1
        return c

    def current32(self):
        return ord(self.s[self.i]) if self.i < len(self.s) else -1

    def previous32(self):
        if self.i <= 0:
            return -1
        self.i -= 1
        return ord(self.s[self.i])

    def move32(self, n):
        self.i = min(len(self.s), self.i + n)


class PossibleWord:
    def __init__(self, dictionary):
        self.dictionary = dictionary
        self.count = 0
        self.prefix = 0
        self.offset = -1
        self.mark = 0
        self.current = 0
        self.lengths = []

    def candidates(self, ut, range_end):
        start = ut.get()
        if start != self.offset:
            self.offset = start
            self.lengths, self.prefix = self.dictionary.matches(ut.s, start, range_end - start)
            self.count = len(self.lengths)
            if self.count <= 0:
                ut.set(start)
        if self.count > 0:
            ut.set(start + self.lengths[self.count - 1])
        self.current = self.count - 1
        self.mark = self.current
        return self.count

    def accept_marked(self, ut):
        ut.set(self.offset + self.lengths[self.mark])
        return self.lengths[self.mark]

    def back_up(self, ut):
        if self.current > 0:
            self.current -= 1
            ut.set(self.offset + self.lengths[self.current])
            return True
        return False

    def longest_prefix(self):
        return self.prefix

    def mark_current(self):
        self.mark = self.current

    def marked_cp_length(self):
        return self.lengths[self.mark]


THAI_LOOKAHEAD = 3
THAI_ROOT_COMBINE_THRESHOLD = 3
THAI_PREFIX_COMBINE_THRESHOLD = 3
THAI_MIN_WORD_SPAN = 4


def divide_up_dictionary_range(text, range_start, range_end, sets, dictionary, icu4j=False):
    """ThaiBreakEngine::divideUpDictionaryRange, line for line.  ICU4C
    divides only ranges of at least 5 code points (it moves 4 code points
    and requires to be still before the end); ICU4J's port divides ranges of
    4 (rangeEnd - rangeStart < THAI_MIN_WORD_SPAN)."""
    ut = UText(text)
    if icu4j:
        if range_end - range_start < THAI_MIN_WORD_SPAN:
            return []
    else:
        ut.set(range_start)
        ut.move32(THAI_MIN_WORD_SPAN)
        if ut.get() >= range_end:
            return []
    ut.set(range_start)
    found = []
    words_found = 0
    words = [PossibleWord(dictionary) for _ in range(THAI_LOOKAHEAD)]
    W = lambda k: words[(words_found + k) % THAI_LOOKAHEAD]
    while True:
        current = ut.get()
        if current >= range_end:
            break
        cp_word_length = 0
        cu_word_length = 0
        candidates = W(0).candidates(ut, range_end)
        if candidates == 1:
            cu_word_length = W(0).accept_marked(ut)
            cp_word_length = W(0).marked_cp_length()
            words_found += 1
        elif candidates > 1:
            found_best = ut.get() >= range_end
            while not found_best:
                if W(1).candidates(ut, range_end) > 0:
                    W(0).mark_current()
                    if ut.get() >= range_end:
                        break
                    while True:
                        if W(2).candidates(ut, range_end):
                            W(0).mark_current()
                            found_best = True
                            break
                        if not W(1).back_up(ut):
                            break
                    if found_best:
                        break
                if not W(0).back_up(ut):
                    break
            cu_word_length = W(0).accept_marked(ut)
            cp_word_length = W(0).marked_cp_length()
            words_found += 1

        uc = 0
        if ut.get() < range_end and cp_word_length < THAI_ROOT_COMBINE_THRESHOLD:
            if (W(0).candidates(ut, range_end) <= 0
                    and (cu_word_length == 0 or W(0).longest_prefix() < THAI_PREFIX_COMBINE_THRESHOLD)):
                remaining = range_end - (current + cu_word_length)
                chars = 0
                while True:
                    pc_index = ut.get()
                    pc = ut.next32()
                    pc_size = ut.get() - pc_index
                    chars += pc_size
                    remaining -= pc_size
                    if remaining <= 0:
                        break
                    uc = ut.current32()
                    if pc in sets.end_word and uc in sets.begin_word:
                        num_candidates = W(1).candidates(ut, range_end)
                        ut.set(current + cu_word_length + chars)
                        if num_candidates > 0:
                            break
                if cu_word_length <= 0:
                    words_found += 1
                cu_word_length += chars
            else:
                ut.set(current + cu_word_length)

        while True:
            curr_pos = ut.get()
            if curr_pos < range_end and ut.current32() in sets.mark:
                ut.next32()
                cu_word_length += ut.get() - curr_pos
            else:
                break

        if ut.get() < range_end and cu_word_length > 0:
            if W(0).candidates(ut, range_end) <= 0 and ut.current32() in sets.suffix:
                uc = ut.current32()
                if uc == PAIYANNOI:
                    if ut.previous32() not in sets.suffix:
                        ut.next32()
                        paiyannoi_index = ut.get()
                        ut.next32()
                        cu_word_length += ut.get() - paiyannoi_index
                        uc = ut.current32()
                    else:
                        ut.next32()
                if uc == MAIYAMOK:
                    if ut.previous32() != MAIYAMOK:
                        ut.next32()
                        maiyamok_index = ut.get()
                        ut.next32()
                        cu_word_length += ut.get() - maiyamok_index
                    else:
                        ut.next32()
            else:
                ut.set(current + cu_word_length)

        if cu_word_length > 0:
            found.append(current + cu_word_length)

    if found and found[-1] >= range_end:
        found.pop()
    return found


class ThaiBreaker:
    def __init__(self, dict_path=DEFAULT_DICT, ucd_dir=UCD_DIR):
        self.ucd = UCD(ucd_dir)
        self.sets = ThaiSets(self.ucd)
        self.dictionary = Dictionary(dict_path)

    def joins_back(self, text, pos, lo=0):
        """Whether ICU's word rules join the letter at pos with what precedes
        it (from lo on): the last base before pos, skipping $ExFm, is
        AHLetter, Numeric or ExtendNumLet (WB5, WB10, WB13b), or a MidLetter,
        MidNumLet or Single_Quote after an AHLetter (WB7)."""
        ucd = self.ucd

        def base_before(i):
            i -= 1
            while i >= lo and ucd.is_exfm(ord(text[i])):
                i -= 1
            return i

        i = base_before(pos)
        if i < lo:
            return False
        cp = ord(text[i])
        if ucd.is_ahletter(cp) or ucd.word_break(cp) in ('Numeric', 'ExtendNumLet'):
            return True
        if ucd.word_break(cp) in ('MidLetter', 'MidNumLet', 'Single_Quote'):
            j = base_before(i)
            return j >= lo and ucd.is_ahletter(ord(text[j]))
        return False

    def boundaries(self, text, lo=0, hi=None, icu4j=False):
        """The word boundaries within the Thai word runs of text[lo:hi] and at
        their starts, as ICU4C's break iterator gives them over text[lo:hi]:
        the dictionary breaks of each range, and the rule boundary before a
        run's first letter where it does not join what precedes it."""
        hi = len(text) if hi is None else hi
        sets = self.sets
        result = set()
        i = lo
        while i < hi:
            if ord(text[i]) not in sets.word:
                i += 1
                continue
            s = i
            while i < hi and ord(text[i]) in sets.word:
                i += 1
            e = i
            f = s
            while f < e and self.ucd.is_exfm(ord(text[f])):
                f += 1
            if f == e:
                continue                        # marks only: no letter, no breaks
            if self.joins_back(text, f, lo):
                range_start = s
            else:
                range_start = f
                result.add(f)
            #  (The break iterator's text ends at hi.)
            result.update(divide_up_dictionary_range(text[:hi], range_start, e, sets, self.dictionary, icu4j))
        return result

    def filtered_runs(self, text):
        runs = []
        i = 0
        while i < len(text):
            if ord(text[i]) not in self.sets.filter:
                i += 1
                continue
            s = i
            while i < len(text) and ord(text[i]) in self.sets.filter:
                i += 1
            runs.append((s, i))
        return runs

    def insertions(self, text, icu4j=False):
        """The positions where Any-BreakInternal, under Thai-Latin's filter,
        inserts a space."""
        result = []
        whole = None if icu4j else self.boundaries(text)
        for start, limit in self.filtered_runs(text):
            if icu4j:
                bounds = self.boundaries(text, start, limit, icu4j=True) | {start}
            else:
                bounds = {b for b in whole if start <= b < limit}
            for b in sorted(bounds):
                if b == 0 or b >= limit:
                    continue
                if is_letter_or_mark(text[b - 1]) and is_letter_or_mark(text[b]):
                    result.append(b)
        return result

    def transliterate(self, text, icu4j=False):
        out = []
        last = 0
        for b in self.insertions(text, icu4j):
            out.append(text[last:b])
            out.append(' ')
            last = b
        out.append(text[last:])
        return ''.join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0] if __doc__ else None)
    ap.add_argument('input', nargs='?', help='input file (default stdin)')
    ap.add_argument('--icu4j', action='store_true', help="ICU4J's behaviour: the break iterator sees only the filtered run")
    ap.add_argument('--dict', default=DEFAULT_DICT, help='the Thai word list (default: %(default)s)')
    args = ap.parse_args()
    breaker = ThaiBreaker(args.dict)
    src = open(args.input, encoding='utf-8', newline='') if args.input else sys.stdin
    for line in src:
        body = line.rstrip('\r\n')
        sys.stdout.write(breaker.transliterate(body, args.icu4j) + line[len(body):])


if __name__ == '__main__':
    main()
