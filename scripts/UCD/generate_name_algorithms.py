#
# generate_name_algorithms.py (python3)
#
# Generates include/ucd/algo/name_algorithms.h and lib/ucd/algo/name_algorithms.cpp,
# the kinds of algorithmically determined names and code point labels
# (Unicode Standard, section 4.8) and the codepoints of each kind, from the UCD:
#
#  - Name pattern kinds: the patterns "PREFIX-*" of extracted/DerivedName.txt, where *
#    stands for the codepoint in 4 to 6 hexadecimal digits.  Each distinct prefix is a
#    kind, with the ranges of its patterns; the kinds are ordered by first codepoint.
#  - Hangul: HANGUL SYLLABLE + the Jamo short names (Jamo.txt) of the L, V and T parts
#    of each precomposed syllable.  The Hangul names of DerivedName.txt are checked
#    against this derivation.
#  - Code point labels (<control-XXXX>, ...): Control (General_Category Cc), Noncharacter
#    (PropList.txt Noncharacter_Code_Point), PrivateUse (Co), Surrogate (Cs), and
#    Reserved (Cn but not noncharacters), which the generated code computes at run time
#    from the General_Category property.
#
# Usage (from scripts/UCD, as the other UCD scripts):
#     python3 generate_name_algorithms.py [--ucd-dir DIR] [--root DIR] [--check]
# --ucd-dir: the UCD source directory (default: UCD_config.UCD_src_dir).
# --root:    the Parabix source tree to update (default: the tree of this script).
# --check:   report whether the files are up to date (exit status 1 if not), without
#            writing them.
#
# Licensed under Open Software License 3.0.
#
import argparse, difflib, os, re, sys
import UCD_config

script_dir = os.path.dirname(os.path.abspath(__file__))

# Enum names of the known name pattern prefixes; a new prefix gets a name derived
# from its words (reported, so that it can be added here).
KnownKindNames = {
    "CJK UNIFIED IDEOGRAPH-": "CJK_Unified",
    "CJK COMPATIBILITY IDEOGRAPH-": "CJK_Compat",
    "EGYPTIAN HIEROGLYPH-": "Hieroglyph",
    "TANGUT IDEOGRAPH-": "Tangut",
    "KHITAN SMALL SCRIPT CHARACTER-": "Khitan",
    "JURCHEN CHARACTER-": "Jurchen",
    "NUSHU CHARACTER-": "Nushu",
    "SMALL SEAL CHARACTER-": "SmallSeal",
}

HangulPrefix = "HANGUL SYLLABLE "
SBase, LBase, VBase, TBase = 0xAC00, 0x1100, 0x1161, 0x11A7
LCount, VCount, TCount = 19, 21, 28
SCount = LCount * VCount * TCount

# Hand-added kinds, not derived from the UCD (UnicodeData.txt gives these codepoints
# individual names).  They let the xlit Any-Name kernel name common ASCII characters
# with a two-level scan (AlgorithmicCodepointSet / AlgorithmicName) instead of a Name
# property lookup.  The final byte of each name is the source byte (equivalently, the
# codepoint) itself, except for ASCII_Small_Letter, whose upper case letter is the
# source byte ANDed with 0x5F.  (The digits are not a kind: their names are words,
# DIGIT ZERO to DIGIT NINE.)  check_ascii_kinds verifies the names of these kinds
# against UnicodeData.txt.
AsciiSmallLetterKind = ("ASCII_Small_Letter", "LATIN SMALL LETTER ", [(0x61, 0x7A)])
AsciiCapitalLetterKind = ("ASCII_Capital_Letter", "LATIN CAPITAL LETTER ", [(0x41, 0x5A)])

LabelKinds = [
    # (enum name, label prefix, comment)
    ("Control", "<control-", "General_Category Cc"),
    ("Noncharacter", "<noncharacter-", "Noncharacter_Code_Point (PropList.txt)"),
    ("PrivateUse", "<private-use-", "General_Category Co"),
    ("Surrogate", "<surrogate-", "General_Category Cs"),
    ("Reserved", "<reserved-", "computed at run time: General_Category Cn, excluding noncharacters"),
]

def parse_ranges_file(path):
    """Yield (lo, hi, fields) for each data line 'lo[..hi] ; field ; ...' of a UCD file."""
    with open(path, encoding='utf-8') as f:
        for line in f:
            line = line.split('#', 1)[0].strip()
            if not line:
                continue
            fields = [x.strip() for x in line.split(';')]
            cps = fields[0].split('..')
            lo = int(cps[0], 16)
            hi = int(cps[1], 16) if len(cps) > 1 else lo
            yield lo, hi, fields[1:]

def merge(ranges):
    """Sorted, merged list of (lo, hi) ranges (adjacent ranges are joined)."""
    merged = []
    for lo, hi in sorted(ranges):
        if merged and lo <= merged[-1][1] + 1:
            merged[-1] = (merged[-1][0], max(merged[-1][1], hi))
        else:
            merged.append((lo, hi))
    return merged

def derived_kind_name(prefix):
    words = [w for w in re.split(r'[^A-Z0-9]+', prefix) if w and w not in ("CHARACTER", "IDEOGRAPH")]
    return ''.join(w.capitalize() for w in words) or "Kind"

def name_patterns(ucd_dir):
    """The name pattern kinds of DerivedName.txt: [(enum name, prefix, ranges)], by first codepoint,
    and the explicit names of the Hangul syllables."""
    patterns = {}
    hangul_names = {}
    for lo, hi, fields in parse_ranges_file(os.path.join(ucd_dir, 'extracted', 'DerivedName.txt')):
        value = fields[0]
        if '*' in value:
            if not value.endswith('*') or value.count('*') != 1:
                sys.exit("unsupported name pattern: %s" % value)
            patterns.setdefault(value[:-1], []).append((lo, hi))
        elif value.startswith(HangulPrefix):
            for cp in range(lo, hi + 1):
                hangul_names[cp] = value
    kinds = []
    for prefix, ranges in patterns.items():
        name = KnownKindNames.get(prefix)
        if name is None:
            name = derived_kind_name(prefix)
            print("warning: new name pattern prefix %r: enum name %s (add it to KnownKindNames)" % (prefix, name),
                  file=sys.stderr)
        kinds.append((name, prefix, merge(ranges)))
    kinds.sort(key=lambda k: k[2][0][0])
    return kinds, hangul_names

def jamo_short_names(ucd_dir):
    short = {}
    for lo, hi, fields in parse_ranges_file(os.path.join(ucd_dir, 'Jamo.txt')):
        for cp in range(lo, hi + 1):
            short[cp] = fields[0]
    L = [short[LBase + i] for i in range(LCount)]
    V = [short[VBase + i] for i in range(VCount)]
    T = [""] + [short[TBase + i] for i in range(1, TCount)]
    return L, V, T

def check_hangul(hangul_names, L, V, T):
    if len(hangul_names) != SCount:
        sys.exit("DerivedName.txt has %d Hangul syllable names, expected %d" % (len(hangul_names), SCount))
    for s in range(SCount):
        name = HangulPrefix + L[s // (VCount * TCount)] + V[(s % (VCount * TCount)) // TCount] + T[s % TCount]
        if hangul_names.get(SBase + s) != name:
            sys.exit("Hangul name mismatch at U+%04X: %r vs %r" % (SBase + s, hangul_names.get(SBase + s), name))

def ascii_kind_name(prefix, cp):
    return prefix + chr(cp & 0x5F if cp >= 0x61 else cp)

def check_ascii_kinds(ucd_dir, kinds):
    names = {}
    with open(os.path.join(ucd_dir, 'UnicodeData.txt'), encoding='utf-8') as f:
        for line in f:
            fields = line.split(';')
            if len(fields) > 1:
                names[int(fields[0], 16)] = fields[1]
    for kind, prefix, ranges in kinds:
        for lo, hi in ranges:
            for cp in range(lo, hi + 1):
                if names.get(cp) != ascii_kind_name(prefix, cp):
                    sys.exit("%s name mismatch at U+%04X: %r vs %r" % (kind, cp, names.get(cp), ascii_kind_name(prefix, cp)))

def general_category_ranges(ucd_dir, categories):
    """Ranges of the given General_Category values, from UnicodeData.txt (with First/Last ranges)."""
    ranges = {c: [] for c in categories}
    first = None
    with open(os.path.join(ucd_dir, 'UnicodeData.txt'), encoding='utf-8') as f:
        for line in f:
            fields = line.split(';')
            if len(fields) < 3:
                continue
            cp, name, gc = int(fields[0], 16), fields[1], fields[2]
            if name.endswith(', First>'):
                first = cp
                continue
            lo = first if name.endswith(', Last>') else cp
            first = None
            if gc in ranges:
                ranges[gc].append((lo, cp))
    return {c: merge(r) for c, r in ranges.items()}

def noncharacter_ranges(ucd_dir):
    return merge([(lo, hi) for lo, hi, fields in parse_ranges_file(os.path.join(ucd_dir, 'PropList.txt'))
                  if fields[0] == 'Noncharacter_Code_Point'])

def check_disjoint(kinds):
    seen = []
    for name, _, ranges in kinds:
        for lo, hi in ranges:
            for other, olo, ohi in seen:
                if lo <= ohi and olo <= hi:
                    sys.exit("kinds %s and %s overlap: %04X..%04X, %04X..%04X" % (other, name, olo, ohi, lo, hi))
        seen += [(name, lo, hi) for lo, hi in ranges]

def format_ranges(ranges, indent="    ", per_line=4):
    items = ["{0x%04X, 0x%04X}" % r for r in ranges]
    lines = [", ".join(items[i:i + per_line]) for i in range(0, len(items), per_line)]
    return "{" + (",\n" + indent + " ").join(lines) + "}"

def format_strings(strings, indent="    ", per_line=12):
    items = ['"%s"' % s for s in strings]
    lines = [", ".join(items[i:i + per_line]) for i in range(0, len(items), per_line)]
    return ("{\n" + indent + (",\n" + indent).join(lines) + "}")

License = """/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
"""

def generated_note(version):
    return ("//  Generated by scripts/UCD/generate_name_algorithms.py from UCD %s\n"
            "//  (extracted/DerivedName.txt, Jamo.txt, UnicodeData.txt, PropList.txt).  Do not edit.\n" % version)

def header_text(kind_names, version):
    names = ", ".join(kind_names)
    # wrap the enum list
    words, lines, line = names.split(" "), [], ""
    for w in words:
        if len(line) + len(w) + 1 > 70:
            lines.append(line.rstrip())
            line = ""
        line += w + " "
    lines.append(line.rstrip())
    enum_body = ("\n" + " " * 15).join(lines)
    return License + "\n" + generated_note(version) + """
#pragma once
#include <string>
#include <vector>
#include <ucd/core/UCD_Config.h>
#include <ucd/core/unicode_set.h>
namespace UnicodeNames {

// Unicode Standard section 4.8.1 specifies algorithms for determining
// names or code point labels associated with particular codepoints.

// The different kinds of names that can be algorithmically determined.
enum NameKind {""" + enum_body + """};

// The name prefix that applies to all codepoints of a given NameKind.
const std::string & NamePrefix(NameKind k);

// The set of codepoints whose names are derived according to NameKind.
UCD::UnicodeSet & AlgorithmicCodepointSet(NameKind k);

// The 1 to 3 character suffix components for Hangul names
const std::string & Hangul_L_suffix(unsigned Lindex);
const std::string & Hangul_V_suffix(unsigned Vindex);
const std::string & Hangul_T_suffix(unsigned Tindex);

// Determine the name or codepoint label algorithmically specified by
// the Unicode Standard, returning an empty string if the name must
// be determined from the UnicodeData.txt data table.

std::string AlgorithmicName(UCD::codepoint_t cp);

}
"""

def cpp_text(all_kinds, L, V, T, version):
    prefixes = ",\n    ".join('"%s"' % prefix for _, prefix, _, _ in all_kinds)
    data = []
    for name, _, ranges, comment in all_kinds:
        data.append("    // %s%s\n    %s" % (name, (" - " + comment) if comment else "", format_ranges(ranges)))
    return License + "\n" + generated_note(version) + """
#include <ucd/algo/name_algorithms.h>
#include <ucd/algo/normalization.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <initializer_list>
#include <iomanip>
#include <sstream>

namespace UnicodeNames {

const std::vector<std::string> AlgorithmicNamePrefix = {
    """ + prefixes + """};

const std::string & NamePrefix(NameKind k) {
    return AlgorithmicNamePrefix[k];
}

// The Jamo short names (Jamo.txt) of the L, V and T parts of Hangul syllables.
const std::vector<std::string> LSuffix = """ + format_strings(L) + """;

const std::vector<std::string> VSuffix = """ + format_strings(V) + """;

const std::vector<std::string> TSuffix = """ + format_strings(T) + """;

const std::string & Hangul_L_suffix(unsigned Lindex) {
    return LSuffix[Lindex];
}

const std::string & Hangul_V_suffix(unsigned Vindex) {
    return VSuffix[Vindex];
}

const std::string & Hangul_T_suffix(unsigned Tindex) {
    return TSuffix[Tindex];
}

static std::vector<std::vector<UCD::interval_t>> AlgorithmicNameData = {
""" + ",\n".join(data) + """};

std::vector<UCD::UnicodeSet> AlgorithmicNameSets(AlgorithmicNameData.size());

UCD::UnicodeSet & AlgorithmicCodepointSet(NameKind k) {
    if (AlgorithmicNameSets[k].empty()) {
        if (k == Reserved) {
            AlgorithmicNameSets[Reserved] =
                UCD::getPropertyObject(UCD::gc)->GetCodepointSet("Cn")
                - AlgorithmicCodepointSet(Noncharacter);
        } else {
            AlgorithmicNameSets[k] = UCD::UnicodeSet(AlgorithmicNameData[k].begin(), AlgorithmicNameData[k].end());
        }
    }
    return AlgorithmicNameSets[k];
}

std::string AlgorithmicName(UCD::codepoint_t cp) {
    std::ostringstream oss;
    if (AlgorithmicCodepointSet(ASCII_Small_Letter).contains(cp)) {
        // The upper case letter: bitwise AND of the codepoint (= the ASCII byte) with 0x5F.
        oss << AlgorithmicNamePrefix[ASCII_Small_Letter] << static_cast<char>(cp & 0x5F);
        return oss.str();
    }
    if (AlgorithmicCodepointSet(ASCII_Capital_Letter).contains(cp)) {
        oss << AlgorithmicNamePrefix[ASCII_Capital_Letter] << static_cast<char>(cp);
        return oss.str();
    }
    for (unsigned k = static_cast<unsigned>(ASCII_Capital_Letter) + 1; k <= static_cast<unsigned>(Reserved); k++) {
        if (AlgorithmicCodepointSet(static_cast<NameKind>(k)).contains(cp)) {
            oss << AlgorithmicNamePrefix[k] << std::uppercase << std::hex << std::setw(4) << std::setfill('0') << cp;
            if (AlgorithmicNamePrefix[k][0] == '<') {
                oss << ">";
            }
            return oss.str();
        }
    }
    if (AlgorithmicCodepointSet(Hangul).contains(cp)) {
        oss << AlgorithmicNamePrefix[Hangul];
        unsigned SIndex = cp - Hangul::SBase;
        unsigned LIndex = SIndex / Hangul::NCount;
        unsigned VIndex = (SIndex % Hangul::NCount) / Hangul::TCount;
        unsigned TIndex = SIndex % Hangul::TCount;
        oss << Hangul_L_suffix(LIndex) << Hangul_V_suffix(VIndex) << Hangul_T_suffix(TIndex);
        return oss.str();
    }
    return oss.str();
}

}
"""

def main():
    parser = argparse.ArgumentParser(description="Generate name_algorithms.{h,cpp} from the UCD.")
    parser.add_argument("--ucd-dir", default=os.path.join(script_dir, UCD_config.UCD_src_dir))
    parser.add_argument("--root", default=os.path.normpath(os.path.join(script_dir, "..", "..")))
    parser.add_argument("--check", action="store_true", help="report differences without writing")
    args = parser.parse_args()

    version = UCD_config.UCD_version_string
    m = re.search(r'UCD-(\d+\.\d+\.\d+)', os.path.abspath(args.ucd_dir))
    if m:
        version = m.group(1)

    pattern_kinds, hangul_names = name_patterns(args.ucd_dir)
    L, V, T = jamo_short_names(args.ucd_dir)
    check_hangul(hangul_names, L, V, T)
    check_ascii_kinds(args.ucd_dir, [AsciiSmallLetterKind, AsciiCapitalLetterKind])
    gc = general_category_ranges(args.ucd_dir, ["Cc", "Co", "Cs"])
    label_ranges = {"Control": gc["Cc"], "Noncharacter": noncharacter_ranges(args.ucd_dir),
                    "PrivateUse": gc["Co"], "Surrogate": gc["Cs"], "Reserved": []}

    all_kinds = [("Hangul", HangulPrefix, [(SBase, SBase + SCount - 1)], ""),
                 (AsciiSmallLetterKind[0], AsciiSmallLetterKind[1], AsciiSmallLetterKind[2],
                  "hand-added, not from UCD data: ASCII lower case letters a-z"),
                 (AsciiCapitalLetterKind[0], AsciiCapitalLetterKind[1], AsciiCapitalLetterKind[2],
                  "hand-added, not from UCD data: ASCII upper case letters A-Z")]
    all_kinds += [(name, prefix, ranges, "") for name, prefix, ranges in pattern_kinds]
    all_kinds += [(name, prefix, label_ranges[name], comment) for name, prefix, comment in LabelKinds]
    check_disjoint([(name, prefix, ranges) for name, prefix, ranges, _ in all_kinds])

    outputs = {
        os.path.join(args.root, "include", "ucd", "algo", "name_algorithms.h"):
            header_text([k[0] for k in all_kinds], version),
        os.path.join(args.root, "lib", "ucd", "algo", "name_algorithms.cpp"):
            cpp_text(all_kinds, L, V, T, version),
    }
    changed = False
    for path, text in outputs.items():
        old = open(path, encoding='utf-8').read() if os.path.exists(path) else ""
        if old == text:
            print("%s: up to date" % path)
            continue
        changed = True
        if args.check:
            print("%s: would change" % path)
            sys.stdout.writelines(difflib.unified_diff(old.splitlines(True), text.splitlines(True), path, path + " (generated)"))
        else:
            with open(path, "w", encoding='utf-8') as f:
                f.write(text)
            print("%s: written" % path)
    for name, prefix, ranges, _ in all_kinds:
        print("  %-12s %-32s %d range(s)" % (name, '"%s"' % prefix, len(ranges)))
    if args.check and changed:
        sys.exit(1)

if __name__ == "__main__":
    main()
