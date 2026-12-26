#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# A text for the normalization tools that enters and skips the Ifs of their kernels.
#
# The kernels for Unicode data test ranges of code points: an If is entered for a block
# with a character of its range, and skipped for one without.  To take both ways out of
# each of a nest of Ifs, each needs a block with a character of the range around it, but
# none of its own.  So:
#
#  - sparse_text has short items, each alone in its block (of up to 512 positions) but for
#    ASCII: characters of each range, the sequences that compose or reorder, and marks of
#    each range after a starter of each prefix (the kernels finding composable marks test
#    the ranges of the marks again for each prefix of the starters).
#  - dense_text has the same sequences together, and every character assigned.
#
# The sparse text is to be run without focusing (-NoFocus), which would bring the items
# together again, and with it.  With small segments, where the time is that of handing them
# over, the dense text will do.
#
# The characters are those that Python's unicodedata has, which gives the output expected.
# (Normalization is stable for assigned characters.)  Those of later versions of Unicode
# are in Normalization/NF-source, with reference files.

import unicodedata

ISOLATION = 520     # bytes: more than the largest block, so that no block has two items


def nfc(s):
    return unicodedata.normalize('NFC', s)


def nfd(s):
    return unicodedata.normalize('NFD', s)


def is_hangul_syllable(c):
    return '\uAC00' <= c <= '\uD7A3'


def range_of(c):
    """The 64 code points that share all but the last byte of the UTF-8 sequence."""
    return ord(c) >> 6


def prefix_of(c):
    """The groups of starters that the composition kernels have an If for
    (NFC_Tables::prefixCode): by the first byte, in fours for the 2-byte sequences."""
    b = c.encode('utf-8')[0]
    return 0 if b < 0x80 else b & 0xFC if b < 0xE0 else b


def first_of_each(items, key):
    """One item for each value of key."""
    chosen = {}
    for item in items:
        chosen.setdefault(key(item), item)
    return list(chosen.values())


def starter_range_and_marks(s):
    return range_of(s[0]), s[1:]


def sequences():
    """(items for sparse_text, sequences for dense_text)"""
    assigned = [chr(c) for c in range(0x80, 0x110000)
                if not 0xD800 <= c < 0xE000 and unicodedata.category(chr(c)) not in ('Cn', 'Co')]
    decomposable = [c for c in assigned if nfd(c) != c and not is_hangul_syllable(c)]
    decomposed = [nfd(c) for c in decomposable]
    composites = [c for c in decomposable if nfc(c) == c]
    starters = sorted({s[0] for s in decomposed} | set(composites))
    seconds = sorted({c for s in decomposed for c in s[1:]})

    # A starter, or a composite, and what it composes with; also after a mark that does
    # not block it.
    pairs = [s + m for s in starters for m in seconds if nfc(s + m) != s + m]
    behind = [p[0] + '\u0316' + p[1] for p in pairs if unicodedata.combining(p[1])]

    # Marks of each range and combining class, after a starter of each prefix.
    marks = first_of_each((c for c in assigned if unicodedata.combining(c)),
                          lambda c: (ord(c) >> 5, unicodedata.combining(c)))
    marked = [s + m for s in first_of_each((p[0] for p in pairs), prefix_of) for m in marks]

    # Hangul: a syllable without and with a final of each range, with and without a final
    # to compose with, and the syllables decomposed.
    syllables = first_of_each((chr(c) for c in range(0xAC00, 0xD7A4, 28)), range_of)
    syllables += first_of_each((chr(c) for c in range(0xAC01, 0xD7A4)), range_of)
    hangul = [s + t for s in syllables for t in ('', '\u11A8')]
    jamo = [chr(0x1100 + l) + chr(0x1161 + v) + t for l in range(19) for v in range(21) for t in ('', '\u11A7', '\u11C2')]

    # A character of each range, and a mark of each (fewer of the large, uniform scripts).
    def page(c):
        uniform = '\u3400' <= c <= '\u9FFF' or '\U00017000' <= c <= '\U0001AFFF' or c >= '\U00020000'
        return ord(c) >> (9 if uniform else 5), unicodedata.combining(c) > 0

    sparse = (first_of_each(assigned, page)
              + first_of_each(decomposable, lambda c: ord(c) >> 4)
              + first_of_each(decomposed + pairs + behind, starter_range_and_marks) + hangul + first_of_each(jamo, lambda s: (s[0], len(s)))
              + marked)
    return sparse, pairs + behind + decomposed + hangul + jamo + assigned


def sparse_text(sparse):
    return ''.join(s + '.' * (ISOLATION - len(s.encode('utf-8')) - 1) + '\n' for s in sparse)


def dense_text(dense):
    return ''.join(''.join(dense[i:i + 6]) + '\n' for i in range(0, len(dense), 6))


def texts():
    """The sparse text and the dense text."""
    sparse, dense = sequences()
    return sparse_text(sparse), dense_text(dense)
