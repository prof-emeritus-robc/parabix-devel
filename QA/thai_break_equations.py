#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  thai_break_equations.py: the bitstream formulation of Any-BreakInternal
#  under Thai-Latin's filter (doc/thai-break-plan.md §3, step 2), executed
#  in Python and checked against the reference model QA/thai_break_ref.py.
#
#  A text is its UTF-8 bytes; a stream is a Python integer, bit i for byte
#  i, with one more position (the byte after the text) for range ends.
#  Characters are marked at their first bytes.  Every Thai character is 3
#  bytes, so k characters within a Thai range are 3k bytes.  Only the
#  operations of the planned Pablo kernels are used: Advance, Lookahead,
#  And/Or/Not, ScanThru, ScanTo, MatchStar, and a While loop whose variable
#  only accumulates.  The character classes stand for the CC compiler's
#  streams, and the dictionary streams D_k and Ext2 for the planned lookup
#  kernel (ThaiDictionary): those two are computed character by character.
#
#  Usage: thai_break_equations.py [--random N] [--seed S] [--corpus FILE]...
#  Compares the insertions of the equations with the reference model's
#  (ICU4C mode) on the edge cases of thai_break_check.py, N random lines and
#  the corpus lines, and prints each difference.

import argparse
import os
import sys
import unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import thai_break_ref  # noqa: E402

MAX_WORD = 20       # the longest word of thaidict.txt (dictbe.cpp allows 20 candidates)


class Bits:
    """The bitstream operations over a text of n bytes (positions 0..n)."""

    def __init__(self, n):
        self.mask = (1 << (n + 1)) - 1

    def adv(self, x, k):            # Advance: bit i moves to i + k
        return (x << k) & self.mask

    def la(self, x, k):             # Lookahead: bit i + k seen at i
        return x >> k

    def neg(self, x):
        return ~x & self.mask

    def scan_thru(self, m, c):      # ScanThru(m, c) = (m + c) ∧ ¬c
        return ((m + c) & self.neg(c)) & self.mask

    def scan_to(self, m, s):        # ScanTo(m, s) = ScanThru(m, ¬s)
        return self.scan_thru(m, self.neg(s))

    def match_star(self, m, c):     # MatchStar(m, c) = (((m ∧ c) + c) ⊕ c) ∨ m
        return ((((m & c) + c) ^ c) | m) & self.mask


class ThaiBreakEquations:
    def __init__(self, breaker):
        self.br = breaker
        self.ucd = breaker.ucd
        self.sets = breaker.sets

    #  The character classes (first bytes, or all bytes) and the dictionary
    #  streams: what the CC compiler and the lookup kernel provide.
    def classes(self, text):
        ucd, sets = self.ucd, self.sets
        c = {name: 0 for name in ('start', 'cont', 'sa', 'sa_exfm_bytes', 'exfm_bytes', 'join_base', 'ahletter',
                                  'mid', 'lm', 'mark_bytes', 'end_word', 'begin_word', 'pai', 'mai', 'ext2')}
        d = [0] * (MAX_WORD + 1)
        offsets = []
        pos = 0
        for ch in text:
            offsets.append(pos)
            cp = ord(ch)
            size = len(ch.encode('utf-8'))
            bit = 1 << pos
            all_bytes = ((1 << size) - 1) << pos
            c['start'] |= bit
            c['cont'] |= all_bytes & ~bit
            wb = ucd.word_break(cp)
            exfm = ucd.is_exfm(cp)
            if cp in sets.word:
                c['sa'] |= bit
                if exfm:
                    c['sa_exfm_bytes'] |= all_bytes
            if exfm:
                c['exfm_bytes'] |= all_bytes
            ah = ucd.is_ahletter(cp)
            if ah:
                c['ahletter'] |= bit
            if ah or wb in ('Numeric', 'ExtendNumLet'):
                c['join_base'] |= bit
            if wb in ('MidLetter', 'MidNumLet', 'Single_Quote'):
                c['mid'] |= bit
            if thai_break_ref.is_letter_or_mark(ch):
                c['lm'] |= bit
            if cp in sets.mark:
                c['mark_bytes'] |= all_bytes
            if cp in sets.end_word:
                c['end_word'] |= bit
            if cp in sets.begin_word:
                c['begin_word'] |= bit
            if cp == thai_break_ref.PAIYANNOI:
                c['pai'] |= bit
            if cp == thai_break_ref.MAIYAMOK:
                c['mai'] |= bit
            pos += size
        n = pos
        #  ThaiDictionary: D_k at p: the k characters from p are a word (all
        #  Thai SA, so within p's run); Ext2 at q: the 2 characters from q are
        #  a prefix of a word of 3 or more.
        dictionary = self.br.dictionary
        for i in range(len(text)):
            if ord(text[i]) not in sets.word:
                continue
            node = ''
            for j in range(i, min(len(text), i + MAX_WORD)):
                node += text[j]
                if node not in dictionary.prefixes:
                    break
                k = j - i + 1
                if node in dictionary.words:
                    d[k] |= 1 << offsets[i]
                if k == 2 and node in dictionary.extendable:
                    c['ext2'] |= 1 << offsets[i]
        return n, offsets, c, d

    def insertions(self, text):
        """The byte positions where a space is inserted."""
        n, offsets, c, d = self.classes(text)
        B = Bits(n)
        adv, la, neg = B.adv, B.la, B.neg
        start = c['start'] | (1 << n)                       # with the position after the text
        sa = c['sa']

        def next_char(x):                                   # the starts of the characters after x
            return B.scan_thru(adv(x, 1), c['cont']) & start

        #  ThaiClasses: runs, rule boundaries, ranges.
        run_start = sa & neg(adv(sa, 3))                    # a Thai SA character not after one
        run_end = adv(sa, 3) & neg(sa) & start              # the position after a run
        first_letter = B.scan_thru(run_start, c['sa_exfm_bytes']) & sa
        mid_ok = c['mid'] & B.match_star(next_char(c['ahletter']), c['exfm_bytes'])
        join_reach = (B.match_star(next_char(c['join_base']), c['exfm_bytes'])
                      | B.match_star(next_char(mid_ok), c['exfm_bytes']))
        rule_break = first_letter & neg(join_reach)
        range_start = (run_start & join_reach) | rule_break
        E = run_end
        valid_start = range_start
        for j in range(1, 5):
            valid_start &= neg(la(E, 3 * j))
        #  The characters of the ranges: a run's characters less the leading
        #  marks of a run that does not join.
        lead = B.match_star(run_start & neg(join_reach), c['sa_exfm_bytes']) & sa & neg(first_letter)
        in_range = sa & neg(lead)

        #  ThaiSegment: per-position selection (§2.3).
        D = [x & in_range for x in d]
        W = 0
        for k in range(2, MAX_WORD + 1):
            W |= D[k]
        longer = [0] * (MAX_WORD + 2)                       # longer[k]: a word longer than k starts here
        for k in range(MAX_WORD - 1, -1, -1):
            longer[k] = longer[k + 1] | D[k + 1]
        kmax = [D[k] & neg(longer[k]) for k in range(MAX_WORD + 1)]
        good = 0
        for k in range(2, MAX_WORD + 1):
            good |= (kmax[k] & la(E, 3 * k)) | (D[k] & la(W, 3 * k))
        good &= W
        lp3 = c['ext2'] & neg(la(E, 6))
        G = [D[k] & la(good, 3 * k) for k in range(MAX_WORD + 1)]
        Wf = [D[k] & la(W, 3 * k) for k in range(MAX_WORD + 1)]
        any_end = any_good = any_wf = 0
        for k in range(2, MAX_WORD + 1):
            any_end |= kmax[k] & la(E, 3 * k)
            any_good |= G[k]
            any_wf |= Wf[k]
        sel = [0] * (MAX_WORD + 1)
        longer_good = 0
        for k in range(MAX_WORD, 1, -1):
            sel[k] |= G[k] & neg(longer_good)               # the longest k followed by Good
            longer_good |= G[k]
        shorter_wf = 0
        for k in range(2, MAX_WORD + 1):
            by_wf = Wf[k] & neg(shorter_wf)                 # the shortest k followed by a word
            shorter_wf |= Wf[k]
            sel[k] = ((kmax[k] & la(E, 3 * k))
                      | (neg(any_end) & (sel[k] | (neg(any_good) & (by_wf | (neg(any_wf) & kmax[k]))))))
        sel[0] = in_range & neg(W)
        resync = sel[0] | (sel[2] & la(neg(E) & neg(W) & neg(lp3), 6))
        stop = (adv(c['end_word'], 3) & c['begin_word'] & W) | E
        mark_bytes = c['mark_bytes'] & self.bytes_of(in_range, n)
        suffix = c['pai'] | c['mai']

        def succ(R):
            e1 = 0
            resync_from = 0
            for k in [0] + list(range(2, MAX_WORD + 1)):
                e1 |= adv(R & sel[k] & neg(resync), 3 * k)
                resync_from |= adv(R & sel[k] & resync, 3 * k)
            e2 = e1 | B.scan_to(adv(resync_from, 3), stop)
            e3 = B.scan_thru(e2, mark_bytes)
            open3 = e3 & neg(E) & neg(W)
            p1 = open3 & c['pai'] & neg(adv(suffix, 3))     # take ฯ
            p1_mai = adv(p1, 3) & c['mai']                  # then ๆ
            p2 = open3 & c['mai'] & neg(adv(c['mai'], 3))   # take ๆ
            return ((e3 & neg(p1) & neg(p2)) | (adv(p1, 3) & neg(c['mai'])) | adv(p1_mai, 3) | adv(p2, 3))

        R = valid_start
        while True:                                         # the While closure: R only accumulates
            N = succ(R) & neg(E)
            if N & neg(R) == 0:
                break
            R |= N
        breaks = R & neg(valid_start)
        lm = c['lm']
        return (breaks | rule_break) & next_char(lm) & lm

    @staticmethod
    def bytes_of(first_bytes, n):
        """The 3 bytes of each Thai character marked at its first byte."""
        return first_bytes | (first_bytes << 1) | (first_bytes << 2)

    def insertion_indexes(self, text):
        """The insertions as character indexes (as the reference model gives them)."""
        bits = self.insertions(text)
        result = []
        pos = 0
        for i, ch in enumerate(text):
            if bits >> pos & 1:
                result.append(i)
            pos += len(ch.encode('utf-8'))
        return result


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--random', type=int, default=20000)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--corpus', action='append', default=[])
    args = ap.parse_args()
    import thai_break_check
    breaker = thai_break_ref.ThaiBreaker()
    eq = ThaiBreakEquations(breaker)
    inputs = [unicodedata.normalize('NFD', l) for l in thai_break_check.EDGE_CASES]
    inputs += thai_break_check.random_lines(breaker, args.random, args.seed)
    for path in args.corpus:
        with open(path, encoding='utf-8') as f:
            inputs += [unicodedata.normalize('NFD', l.rstrip('\r\n')) for l in f if l.strip()]
    diffs = 0
    for i, line in enumerate(inputs):
        ref = breaker.insertions(line)
        got = eq.insertion_indexes(line)
        if ref != got:
            diffs += 1
            if diffs <= 20:
                print('line %d: %s' % (i + 1, ascii(line)))
                print('  model     %s' % breaker.transliterate(line).replace(' ', '·'))
                out = list(line)
                for j in reversed(got):
                    out.insert(j, ' ')
                print('  equations %s' % ''.join(out).replace(' ', '·'))
    print('%d lines, %d differ' % (len(inputs), diffs))
    sys.exit(1 if diffs else 0)


if __name__ == '__main__':
    main()
