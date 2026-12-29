#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: the fallback of transform names (--name-fallback, --explain-name;
#  ldml::TransformRegistry::resolve).  Each ID is resolved with
#  --explain-name in the spec mode (UTS #35 Part 2, Inheritance: the variant
#  outermost, then the target's chain, then the source's) and in the icu mode
#  (ICU 79.1's order), and the transform it finds is checked, with the one
#  line on stderr that a name found by fallback gives (none for a name found
#  as written).  A source or target may be the English name of a language
#  (CLDR's en.xml: Russian for ru), in the spec mode.  The expected results of the spec mode are those of the
#  prototype of the plan (doc/xlit.md, "Naming a transform"); those of the icu
#  mode are uconv 79.1's (uconv -x, Dec 29, 2026), where the plan ran it.  A
#  few cases apply the transform: a :: reference in a rules file, and text
#  compared with uconv 79.1's output.
#
#  xlit_name_fallback_test.py <xlit binary>

import os
import subprocess
import sys
import tempfile

import testcase

UNKNOWN = None

# (ID, spec mode, icu mode, what it checks); "exact" is also checked for a name found as written.
CASES = [
    ("Greek-Latin", "Grek-Latn", "Grek-Latn", "an alias, as written"),
    ("Hant-Latn", "Hant-Latn", "Hant-Latn", "a canonical name, as written"),
    ("Russian-Latin/BGN", "ru-ru_Latn/BGN", "ru-ru_Latn/BGN", "an alias with a variant, as written"),
    ("ru-Latn", "Cyrl-Latn", "Cyrl-Latn", "the source's chain to its script"),
    ("RU_ru-LATN", "Cyrl-Latn", "Cyrl-Latn", "case of the subtags"),
    ("ru_RU-ru_Latn/BGN", "ru-ru_Latn/BGN", "Cyrl-Latn", "the variant kept across the source's chain"),
    ("ru-Latn/BGN", "Cyrl-Latn", "Cyrl-Latn", "the variant dropped when no chain has it"),
    ("Cyrillic-Latin/Foo", "Cyrl-Latn", "Cyrl-Latn", "an unknown variant of script names"),
    ("el-Latn", "Grek-Latn", "Grek-Latn/UNGEGN", "ICU's legacy el bundle"),
    ("el-Latn/BGN", "el-el_Latn/BGN", "Grek-Latn/UNGEGN", "the variant at the language step"),
    ("ja_JP-Latn", "Jpan-Latn", "Kana-Latn", "a combined script first"),
    ("zh_TW-Latn", "Hant-Latn", "Hani-Latn", "the maximized script of a region"),
    ("zh_Hant-Latn", "Hant-Latn", "Hani-Latn", "a script subtag"),
    ("ko-Latn", "Hang-Latn", "Hang-Latn", "Kore expanded"),
    ("az_IR-Latn", "Arab-Latn", "Arab-Latn", "the spec's own example"),
    ("az_Latn_AZ-Lower", "az-Lower", UNKNOWN, "truncation to the language, a special target"),
    ("tr_TR-Lower", "tr-Lower", UNKNOWN, "truncation from the region"),
    ("es_MX-ja", "es_419-ja", "Latn-Kana", "parent locales"),
    ("cs_CZ_FONIPA-ja", "cs_FONIPA-ja", "Latn-Kana", "variant subtags kept, then the region dropped"),
    ("Latn-ru_RU", "Latn-Cyrl", "Latn-Cyrl", "the target's chain"),
    ("ru_Latn-ru_RU/BGN", "ru_Latn-ru/BGN", "Latn-Cyrl", "the target's chain with a variant"),
    ("Latn-ja", "Latn-Kana", "Latn-Kana", "the order of combined scripts as a target"),
    ("sr-Latn", "Cyrl-Latn", "Cyrl-Latn", "a language of two scripts"),
    ("ru-Lower", UNKNOWN, UNKNOWN, "no root, no Any"),
    ("ja-ru", UNKNOWN, UNKNOWN, "every candidate missed"),
    ("Cyrl-Cyrl", UNKNOWN, UNKNOWN, "source and target the same"),
    ("Russian-Latin", "Cyrl-Latn", UNKNOWN, "an English language name (not in ICU)"),
    ("japanese-LATIN", "Jpan-Latn", UNKNOWN, "an English name in any case"),
    ("Latin-Russian", "Latn-Cyrl", UNKNOWN, "an English name as the target"),
    ("Simplified Chinese-Latin", "Hani-Latn", UNKNOWN, "an English name of a locale (zh_Hans), with a space"),
    ("Azerbaijani-Lower", "az-Lower", UNKNOWN, "an English name to a language step"),
    ("ru-Latn-t-ru-RU", "Cyrl-Latn", UNKNOWN, "a BCP 47 ID, through the ladder (not in ICU)"),
    ("ru-Latn-t-ru-RU-m0-bgn", "ru-ru_Latn/BGN", UNKNOWN, "a BCP 47 ID with an m0 variant"),
]

# Names found as written: no line on stderr in either mode.
EXACT = {"Greek-Latin", "Hant-Latn", "Russian-Latin/BGN"}

# (ID, mode, input, the output of uconv 79.1 for the mode's transform)
TEXTS = [
    ("ru-Latn", "spec", "\u0429\u0443\u043a\u0430", "\u015cuka"),
    ("Russian-Latin", "spec", "\u0429\u0443\u043a\u0430", "\u015cuka"),
    ("el-Latn/BGN", "spec", "\u0391\u03b8\u03ae\u03bd\u03b1", "Athi\u0301na"),
    ("el-Latn/BGN", "icu", "\u0391\u03b8\u03ae\u03bd\u03b1", "Ath\u00ed\u0331na"),
    ("ja-Latn", "icu", "\u3072\u3089\u304c\u306a \u30ab\u30bf\u30ab\u30ca", "\u3072\u3089\u304c\u306a katakana"),
]


def explain(xlit, name, mode, failures):
    """The transform that --explain-name reports for the name (None if unknown), and the stderr lines."""
    case = testcase.case_id("xlit_name_fallback", ["--explain-name", "--name-fallback=" + mode], name)
    if not testcase.selected(case):
        return False, None, None
    r = testcase.run(case, [xlit, "--name-fallback=" + mode, "--explain-name=" + name], capture_output=True)
    out = r.stdout.decode("utf-8", "replace").strip().split("\n")
    err = [l for l in r.stderr.decode("utf-8", "replace").split("\n") if l]
    last = out[-1] if out else ""
    if last.startswith("unknown") and r.returncode == 1:
        return True, None, err
    if r.returncode != 0 or not (last.startswith("exact: ") or last.startswith("fallback: ")):
        failures.append("%s (%s): exit status %d, last line %r" % (name, mode, r.returncode, last))
        return False, None, None
    return True, last.split(": ", 1)[1].split(" (as ")[0], err


def main():
    xlit = sys.argv[1]
    failures = []
    for name, spec, icu, what in CASES:
        for mode, want in (("spec", spec), ("icu", icu)):
            ok, got, err = explain(xlit, name, mode, failures)
            if not ok:
                continue
            if got != want:
                failures.append("%s (%s, %s): want %s, got %s" % (name, mode, what, want, got))
                continue
            note = ["xlit: %s resolved as %s by fallback" % (name, want)] if want and name not in EXACT else []
            if err != note:
                failures.append("%s (%s): stderr %r, want %r" % (name, mode, err, note))
    # The ladder of the spec's own example: the variant outermost, then the target, then the source.
    case = testcase.case_id("xlit_name_fallback", ["--explain-name"], "ladder")
    if testcase.selected(case):
        r = testcase.run(case, [xlit, "--explain-name=ru_RU-el_GR/BGN"], capture_output=True)
        got = [l.split()[1] for l in r.stdout.decode("utf-8", "replace").split("\n") if l.startswith("  ")]
        sources = ["ru_Cyrl_RU", "ru_Cyrl", "ru_RU", "ru", "Cyrl"]
        targets = ["el_Grek_GR", "el_Grek", "el_GR", "el", "Grek"]
        want = ["%s-%s%s" % (s, t, v) for v in ("/BGN", "") for t in targets for s in sources]
        if r.returncode != 1 or got != want:
            failures.append("ru_RU-el_GR/BGN: exit status %d, candidates %r" % (r.returncode, got))
    # Off: today's behaviour, names found as written only.
    for name, found in (("ru-Latn", None), ("Greek-Latin", "Grek-Latn")):
        ok, got, err = explain(xlit, name, "off", failures)
        if ok and (got != found or err):
            failures.append("%s (off): want %s, got %s, stderr %r" % (name, found, got, err))
    case = testcase.case_id("xlit_name_fallback", ["--name-fallback=x"], "ru-Latn")
    if testcase.selected(case):
        r = testcase.run(case, [xlit, "--name-fallback=x", "--explain-name=ru-Latn"], capture_output=True)
        if r.returncode != 1 or b"expected spec, icu or off" not in r.stderr:
            failures.append("--name-fallback=x: exit status %d, %r" % (r.returncode, r.stderr))
    with tempfile.TemporaryDirectory() as tmp:
        # The unknown name on the command line: the candidates counted.
        case = testcase.case_id("xlit_name_fallback", [], "ja-ru")
        if testcase.selected(case):
            r = testcase.run(case, [xlit, "ja-ru"], capture_output=True, stdin=subprocess.DEVNULL)
            if r.returncode != 1 or b"fallback names tried; see --explain-name" not in r.stderr:
                failures.append("ja-ru: exit status %d, %r" % (r.returncode, r.stderr))
        # A :: reference in rules resolved by the same path.
        rules = os.path.join(tmp, "rules.txt")
        with open(rules, "w", encoding="utf-8") as f:
            f.write(":: ru-Latn ;\n")
        text = os.path.join(tmp, "in.txt")
        for name, mode, inp, want in [("--rules-file", "spec", "\u0429\u0443\u043a\u0430", "\u015cuka")] + TEXTS:
            with open(text, "w", encoding="utf-8") as f:
                f.write(inp + "\n")
            args = ["--rules-file=" + rules] if name == "--rules-file" else [name]
            case = testcase.case_id("xlit_name_fallback", ["--name-fallback=" + mode, name], "text")
            if not testcase.selected(case):
                continue
            r = testcase.run(case, [xlit, "--name-fallback=" + mode] + args + [text], capture_output=True)
            got = r.stdout.decode("utf-8", "replace")
            if r.returncode != 0 or got != want + "\n":
                failures.append("%s (%s) on %r: exit status %d, want %r, got %r %s"
                                % (name, mode, inp, r.returncode, want, got, r.stderr.decode("utf-8", "replace")))
            elif b"by fallback" not in r.stderr:
                failures.append("%s (%s): no line on stderr for the fallback" % (name, mode))
    for f in failures:
        print("FAIL " + f)
    print("%d failures%s" % (len(failures), testcase.left_out()))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
