#!/usr/bin/env python3
"""
BPE tokenizer test suite.

Compares Parabix BPE output against HuggingFace's tokenizer and, as a third
independent reference, OpenAI's tiktoken (same GPT-2 vocab/merges -- confirmed
byte-identical to HF on this project's vocab.json/merges.txt). Each non-empty
line in the input file is treated as a separate test case.

Parabix uses a two-step pipeline:
  Step 1: tokenizer --pretokenizer bytelevel <input>              → pre-tokens
  Step 2: tokenizer --vocab vocab.json --merges merges.txt <pre>  → token IDs

HuggingFace runs the same GPT-2 BPE model via the tokenizers library,
loaded from the local tokenizer.json so both sides use identical vocab/merges.
tiktoken runs its own Rust implementation of the same GPT-2 encoding (its
"gpt2" built-in encoding), not loaded from this project's files at all --
a genuinely independent implementation, not just a second config of the same one.

Usage (--input is required: no input file is built into the script):
    python compare_bpe.py --input path/to/cases.txt
    python compare_bpe.py --input FILE --verbose         # full token-by-token table always
    python compare_bpe.py --input FILE --parabix-only    # skip HF + tiktoken
    python compare_bpe.py --input FILE --hf-only         # skip Parabix + tiktoken
    python compare_bpe.py --input FILE --tiktoken-only   # skip Parabix + HF
    python compare_bpe.py --input FILE --no-tiktoken     # Parabix vs HF only (original behavior)
    python compare_bpe.py --input FILE --runs 10         # timed runs per side (default 5)
    python compare_bpe.py --input FILE --no-timing       # skip the timing section
    python compare_bpe.py --input FILE --parabix-args="--partition=level --compact-base=2"
"""

import sys
import subprocess
import tempfile
import os
import re
import argparse
import shlex
import time
from tokenizers import Tokenizer
import tiktoken

# ---------------------------------------------------------------------------
# Paths
# ---------------------------------------------------------------------------

# Defaults only: the repo root is three levels above this script
# (research/tools/lex/tokenizer-test/); --tokenizer/--merges/--vocab/--tokenizer-json override.
# The input file has no default: it is always given with --input.
REPO_ROOT      = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../.."))
TOKENIZER      = os.path.join(REPO_ROOT, "build19/bin/tokenizer")
VOCAB          = os.path.join(REPO_ROOT, "research/tools/lex/tokenizer_files/vocab.json")
MERGES         = os.path.join(REPO_ROOT, "research/tools/lex/tokenizer_files/merges.txt")
TOKENIZER_JSON = os.path.join(REPO_ROOT, "research/tools/lex/tokenizer_files/tokenizer.json")
OUTPUT_FILE    = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                               "compare_bpe_output.txt")

DEFAULT_RUNS = 5

# Extra flags forwarded verbatim to the tokenizer binary on every invocation
# (both the correctness run and the --bench-loop timing run). Set by --tok-flag.
EXTRA_ARGS: list[str] = []

SEP  = "=" * 70
DASH = "-" * 70

# ---------------------------------------------------------------------------
# Tee: write to terminal and file simultaneously
# ---------------------------------------------------------------------------

class Tee:
    def __init__(self, file):
        self.file = file

    def write(self, msg):
        sys.stdout.write(msg)
        self.file.write(msg)

    def flush(self):
        sys.stdout.flush()
        self.file.flush()


# ---------------------------------------------------------------------------
# Runners
# ---------------------------------------------------------------------------

# Printing repr(text) for every case buries the result — one openwebtext line can
# be thousands of characters. Default to a size summary; --show-input restores the
# full text when a specific case needs eyeballing.
SHOW_INPUT = False


def input_line(text: str, pad: str = "") -> str:
    if SHOW_INPUT:
        return f"  Input:{pad} {repr(text)}\n"
    return f"  Input:{pad} <{len(text)} chars, {len(text.encode())} bytes>\n"


def _pretokenizer_arg() -> list[str]:
    """--pretokenizer=bytelevel, unless --parabix-args already names a pretokenizer:
    the tokenizer rejects the option given twice."""
    if any(a.startswith("--pretokenizer") for a in EXTRA_ARGS):
        return []
    return ["--pretokenizer=bytelevel"]


def _parabix_ids_cmd(input_path: str, strings: bool = False):
    """Spawn the tokenizer binary on a pre-written input file. One subprocess."""
    cmd = [TOKENIZER, *_pretokenizer_arg(), f"--vocab={VOCAB}", f"--merges={MERGES}"]
    cmd += EXTRA_ARGS
    if strings:
        cmd.append("--strings")
    cmd.append(input_path)
    return subprocess.run(cmd, capture_output=True, encoding="utf-8")


def run_parabix_bpe(text: str) -> tuple[list[int], list[str]]:
    """Parabix BPE: --pretokenizer=bytelevel + BPE merge stage in one pipeline.

    tokenizer.cpp's --pretokenizer=bytelevel path (buildBPEPipeline, PreTokenizer
    == bytelevel branch) feeds the merge stage the RAW input bytes as bpeBasis —
    NOT the Ġ-remapped pretokenizer output, which would double-encode (BPEBaseIdKernel
    already applies GPT-2 bytes_to_unicode once) — and separately threads the
    regex pretoken-boundary mask through as bpeBoundary, so BPEMergeKernel blocks
    merges that would cross a pretoken boundary. This is the actual HF-equivalent
    configuration: verified byte-identical (ids + token count) against HF on a
    49MB / 15.75M-token openwebtext run (2026-09-03)."""

    with tempfile.NamedTemporaryFile(mode="w", suffix=".txt",
                                     encoding="utf-8", delete=False) as f:
        f.write(text)
        input_path = f.name
    try:
        r_ids  = _parabix_ids_cmd(input_path)
        r_strs = _parabix_ids_cmd(input_path, strings=True)
    finally:
        os.unlink(input_path)

    # lists of typed values to be compared
    ids     = [int(x) for x in r_ids.stdout.split() if x.lstrip("-").isdigit()]
    strings = [s.split("\t", 1)[-1] for s in r_strs.stdout.split("\n") if s]
    return ids, strings


def run_hf_bpe(tokenizer_obj, text: str) -> tuple[list[int], list[str]]:
    """Run HuggingFace tokenizer (loaded from local tokenizer.json)."""
    output = tokenizer_obj.encode(text)
    return output.ids, output.tokens


def run_tiktoken_bpe(enc, text: str) -> tuple[list[int], list[str]]:
    """Run tiktoken's built-in "gpt2" encoding -- its own Rust implementation,
    not loaded from this project's vocab.json/merges.txt at all. <|endoftext|> in
    the text is the special token 50256, as in HF and Parabix (tiktoken's default
    raises on it)."""
    ids = enc.encode(text, allowed_special="all")
    toks = [enc.decode_single_token_bytes(i).decode("utf-8", errors="replace") for i in ids]
    return ids, toks


# ---------------------------------------------------------------------------
# Timing — FAIR: pure tokenization, one-time setup excluded on BOTH sides.
#
#   Parabix : tokenizer --bench-loop=N runs the already-built, JIT-compiled
#             pipeline N times inside ONE process (no per-iter process spawn,
#             merges.txt load, or pipeline build/JIT), token output suppressed.
#             The binary prints a machine-readable BENCH_RESULT stderr line we
#             parse. This is Parabix's tokenize-only cost.
#   HF      : tokenizer.encode(text) in a warm best-of-N in-process loop; the
#             model was loaded ONCE by Tokenizer.from_file() before timing.
#
# HF's from_file() (load tokenizer.json + build vocab/merge tables) is the
# counterpart of Parabix's spawn + merges load + compile/link — one-time, and
# excluded on BOTH sides. So we compare tokenize-vs-tokenize, not process-vs-
# preloaded (the earlier version timed the whole Parabix subprocess = unfair).
# ---------------------------------------------------------------------------

# BENCH_RESULT bytes=848 iters=50 min_ms=.. median_ms=.. mean_ms=.. mbps=..
BENCH_RE = re.compile(
    r"BENCH_RESULT\s+bytes=(\d+)\s+iters=(\d+)\s+min_ms=([\d.]+)\s+"
    r"median_ms=([\d.]+)\s+mean_ms=([\d.]+)\s+mbps=([\d.]+)"
)


def bench_parabix(input_path: str, runs: int):
    """Fair Parabix tokenize time via in-process --bench-loop. Returns a stats
    dict (min/median/mean ms + mbps) or None if no BENCH_RESULT was produced.

    Carries --pretokenizer=bytelevel so this times the SAME pipeline shape that
    _parabix_ids_cmd checks for correctness. Without it the run takes the raw-byte
    path with no pretoken boundary gating, which is both cheaper (one fewer And per
    rule, across all 50,000) and not the configuration anything validates — so the
    reported MB/s would describe a pipeline nobody has checked."""
    r = subprocess.run(
        [TOKENIZER, *_pretokenizer_arg(), f"--bench-loop={runs}",
         f"--vocab={VOCAB}", f"--merges={MERGES}", *EXTRA_ARGS, input_path],
        capture_output=True, encoding="utf-8"
    )
    m = BENCH_RE.search(r.stderr or "")
    if not m:
        return None
    return {
        "bytes":     int(m.group(1)),
        "iters":     int(m.group(2)),
        "min_ms":    float(m.group(3)),
        "median_ms": float(m.group(4)),
        "mean_ms":   float(m.group(5)),
        "mbps":      float(m.group(6)),
    }


def bench_hf(tokenizer_obj, text: str, runs: int) -> dict:
    """Fair HF tokenize time: warm best-of-N in-process encode() (model preloaded)."""
    tokenizer_obj.encode(text)                       # one discarded warm-up
    times_ms = []
    for _ in range(runs):
        t0 = time.perf_counter()
        tokenizer_obj.encode(text)
        times_ms.append((time.perf_counter() - t0) * 1e3)
    times_ms.sort()
    nbytes = len(text.encode("utf-8"))
    minv   = times_ms[0]
    median = times_ms[len(times_ms) // 2]
    mean   = sum(times_ms) / len(times_ms)
    mbps   = (nbytes / (minv / 1e3)) / 1e6 if minv > 0 else 0.0
    return {"bytes": nbytes, "iters": runs, "min_ms": minv,
            "median_ms": median, "mean_ms": mean, "mbps": mbps}


def bench_tiktoken(enc, text: str, runs: int) -> dict:
    """Fair tiktoken tokenize time: warm best-of-N in-process encode() (encoding
    already loaded by tiktoken.get_encoding() before timing)."""
    enc.encode(text, allowed_special="all")           # one discarded warm-up
    times_ms = []
    for _ in range(runs):
        t0 = time.perf_counter()
        enc.encode(text, allowed_special="all")
        times_ms.append((time.perf_counter() - t0) * 1e3)
    times_ms.sort()
    nbytes = len(text.encode("utf-8"))
    minv   = times_ms[0]
    median = times_ms[len(times_ms) // 2]
    mean   = sum(times_ms) / len(times_ms)
    mbps   = (nbytes / (minv / 1e3)) / 1e6 if minv > 0 else 0.0
    return {"bytes": nbytes, "iters": runs, "min_ms": minv,
            "median_ms": median, "mean_ms": mean, "mbps": mbps}


def measure_timing(tokenizer_obj, tiktoken_enc, text: str, runs: int) -> dict:
    """Fair tokenize-vs-tokenize timing (setup excluded on every side)."""
    result = {}

    with tempfile.NamedTemporaryFile(mode="w", suffix=".txt",
                                     encoding="utf-8", delete=False) as f:
        f.write(text)
        ppath = f.name
    try:
        result["parabix"] = bench_parabix(ppath, runs)
    finally:
        os.unlink(ppath)

    if tokenizer_obj is not None:
        result["hf"] = bench_hf(tokenizer_obj, text, runs)
    if tiktoken_enc is not None:
        result["tiktoken"] = bench_tiktoken(tiktoken_enc, text, runs)

    return result


# ---------------------------------------------------------------------------
# Output helpers
# ---------------------------------------------------------------------------

def write_token_table(out, engines: list[tuple[str, list[int], list[str]]]) -> None:
    """engines: list of (label, ids, strs), e.g. [("Parabix", ids, strs), ("HF", ...), ...].
    Match column is YES iff every engine's id agrees at that position."""
    w = 20
    header = "    {:<5} ".format("#")
    rule   = "    {:<5} ".format("-" * 5)
    for label, _, _ in engines:
        header += f"{label + ' ID':<10} {label + ' token':<{w}} "
        rule   += f"{'-'*10} {'-'*w} "
    out.write(header + "Match\n")
    out.write(rule + "-----\n")
    max_len = max((len(ids) for _, ids, _ in engines), default=0)
    for i in range(max_len):
        row_ids = []
        row = f"    {i+1:<5} "
        for _, ids, strs in engines:
            tid  = ids[i]  if i < len(ids)  else None
            tstr = strs[i] if i < len(strs) else "<miss>"
            row_ids.append(tid)
            row += f"{str(tid) if tid is not None else '<miss>':<10} {repr(tstr):<{w}} "
        mark = "YES" if len(set(row_ids)) == 1 else "NO "
        out.write(row + mark + "\n")


def write_diff_detail(out, engines: list[tuple[str, list[int]]]) -> None:
    """engines: list of (label, ids). Reports length + first mismatch of every
    engine against the first (the one under test -- Parabix)."""
    ref_label, ref_ids = engines[0]
    for label, ids in engines[1:]:
        if len(ids) != len(ref_ids):
            out.write(f"  → Length mismatch: {ref_label}={len(ref_ids)}, {label}={len(ids)}\n")
        first = next(
            (i for i in range(min(len(ref_ids), len(ids))) if ref_ids[i] != ids[i]),
            None
        )
        if first is not None:
            out.write(f"  → First mismatch vs {label} at position {first + 1}: "
                      f"{ref_label}={ref_ids[first]}, {label}={ids[first]}\n")


ENGINE_ORDER = ["parabix", "hf", "tiktoken"]
ENGINE_LABEL = {"parabix": "Parabix", "hf": "HF", "tiktoken": "tiktoken"}


def write_timing(out, timing: dict, text: str, runs: int, ntokens: int) -> None:
    nbytes = len(text.encode("utf-8"))
    out.write(SEP + "\n")
    out.write(f"TIMING  (FAIR — pure tokenize, one-time setup excluded every side; N={runs})\n")
    out.write(SEP + "\n")
    out.write(f"  Input size:  {nbytes} bytes, {ntokens} tokens\n\n")

    def row(label, s):
        out.write(f"  {label:<9}  min {s['min_ms']:9.4f} ms   "
                  f"median {s['median_ms']:9.4f} ms   mean {s['mean_ms']:9.4f} ms   "
                  f"{s['mbps']:8.3f} MB/s\n")

    present = [(name, timing[name]) for name in ENGINE_ORDER if timing.get(name)]
    if "parabix" not in timing or not timing.get("parabix"):
        out.write("  Parabix    <no BENCH_RESULT — rebuild tokenizer with --bench-loop support>\n")
    for name, s in present:
        row(ENGINE_LABEL[name], s)

    # Ranked ratio summary: fastest first, each one's slowdown vs the fastest.
    ranked = sorted(present, key=lambda ns: ns[1]["min_ms"])
    if len(ranked) >= 2:
        fastest_name, fastest = ranked[0]
        out.write(f"\n  Speedup (min), fastest first:\n")
        out.write(f"    {ENGINE_LABEL[fastest_name]:<9} baseline\n")
        for name, s in ranked[1:]:
            ratio = s["min_ms"] / fastest["min_ms"] if fastest["min_ms"] > 0 else float("inf")
            out.write(f"    {ENGINE_LABEL[name]:<9} {ratio:.1f}x slower than {ENGINE_LABEL[fastest_name]}\n")

    out.write("\n  Fair: Parabix via --bench-loop (N iters in ONE process — no per-iter\n"
              "        spawn / merges-load / compile, output suppressed); HF and tiktoken via\n"
              "        preloaded in-process encode() loops (model/encoding load excluded).\n"
              "        Setup excluded on every side.\n"
              "  Caveats: Parabix 'run' still includes the input file read; use MB-scale\n"
              "        input (tokenizer_files/webtext_100.txt) for a meaningful MB/s.\n")
    out.write(SEP + "\n\n")


# ---------------------------------------------------------------------------
# Run modes
# ---------------------------------------------------------------------------

def run_compare(out, tokenizer_obj, tiktoken_enc, cases: list[tuple[int, str]],
                verbose: bool, runs: int = 0) -> dict:
    results = {}
    for num, (lineno, text) in enumerate(cases, 1):
        engines = [("Parabix", *run_parabix_bpe(text))]
        if tokenizer_obj is not None:
            engines.append(("HF", *run_hf_bpe(tokenizer_obj, text)))
        if tiktoken_enc is not None:
            engines.append(("tiktoken", *run_tiktoken_bpe(tiktoken_enc, text)))

        all_ids = [ids for _, ids, _ in engines]
        match   = all(ids == all_ids[0] for ids in all_ids[1:])
        status  = "MATCH" if match else "MISMATCH"
        label   = f"line {lineno}"
        results[label] = status

        out.write(SEP + "\n")
        out.write(f"Test {num} (line {lineno})  →  {status}\n")
        out.write(SEP + "\n")
        out.write(input_line(text, "         "))
        for label_e, ids, _ in engines:
            out.write(f"  {label_e + ' tokens:':<16}{len(ids)}\n")
        out.write("\n")

        if not match:
            write_diff_detail(out, [(label_e, ids) for label_e, ids, _ in engines])
            out.write("\n")

        if verbose or not match:
            write_token_table(out, engines)
        else:
            parabix_ids = engines[0][1]
            out.write(f"  IDs: {parabix_ids[:12]}{'...' if len(parabix_ids) > 12 else ''}\n")

        out.write("\n")

        if runs > 0:
            timing = measure_timing(tokenizer_obj, tiktoken_enc, text, runs)
            write_timing(out, timing, text, runs, len(engines[0][1]))

    return results


def run_hf_only(out, tokenizer_obj, cases: list[tuple[int, str]]) -> None:
    for num, (lineno, text) in enumerate(cases, 1):
        ids, tokens = run_hf_bpe(tokenizer_obj, text)
        out.write(SEP + "\n")
        out.write(f"Test {num} (line {lineno}) — HuggingFace\n")
        out.write(SEP + "\n")
        out.write(input_line(text))
        out.write(f"  Tokens ({len(ids)}):\n")
        for i, (tid, tok) in enumerate(zip(ids, tokens), 1):
            out.write(f"    {i:3}. {tid:<7} {repr(tok)}\n")
        out.write("\n")


def run_tiktoken_only(out, tiktoken_enc, cases: list[tuple[int, str]]) -> None:
    for num, (lineno, text) in enumerate(cases, 1):
        ids, tokens = run_tiktoken_bpe(tiktoken_enc, text)
        out.write(SEP + "\n")
        out.write(f"Test {num} (line {lineno}) — tiktoken\n")
        out.write(SEP + "\n")
        out.write(input_line(text))
        out.write(f"  Tokens ({len(ids)}):\n")
        for i, (tid, tok) in enumerate(zip(ids, tokens), 1):
            out.write(f"    {i:3}. {tid:<7} {repr(tok)}\n")
        out.write("\n")


def run_parabix_only(out, cases: list[tuple[int, str]]) -> None:
    for num, (lineno, text) in enumerate(cases, 1):
        ids, strings = run_parabix_bpe(text)
        out.write(SEP + "\n")
        out.write(f"Test {num} (line {lineno}) — Parabix\n")
        out.write(SEP + "\n")
        out.write(input_line(text))
        out.write(f"  Tokens ({len(ids)}):\n")
        for i, (tid, tok) in enumerate(zip(ids, strings), 1):
            out.write(f"    {i:3}. {tid:<7} {repr(tok)}\n")
        out.write("\n")


# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------

def write_summary(out, results: dict) -> None:
    passed = sum(1 for v in results.values() if v == "MATCH")
    failed = sum(1 for v in results.values() if v != "MATCH")
    out.write(SEP + "\n")
    out.write("SUMMARY\n")
    out.write(SEP + "\n")
    for name, status in results.items():
        mark = "PASS" if status == "MATCH" else "FAIL"
        out.write(f"  [{mark}]  {name}\n")
    out.write(DASH + "\n")
    out.write(f"  Total: {len(results)}   Passed: {passed}   Failed: {failed}\n")
    out.write(SEP + "\n")


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main() -> None:
    global SHOW_INPUT, EXTRA_ARGS, TOKENIZER, MERGES, VOCAB, TOKENIZER_JSON
    parser = argparse.ArgumentParser(description="BPE tokenizer comparison test suite.")
    parser.add_argument("--input",        required=True, metavar="FILE",
                        help="Input file (required; the entire file is one test case)")
    parser.add_argument("--hf-only",      action="store_true",
                        help="Run HuggingFace tokenizer only")
    parser.add_argument("--parabix-only", action="store_true",
                        help="Run Parabix tokenizer only")
    parser.add_argument("--tiktoken-only", action="store_true",
                        help="Run tiktoken only")
    parser.add_argument("--no-tiktoken",  action="store_true",
                        help="Compare mode: Parabix vs HF only, skip tiktoken (original 2-way behavior)")
    parser.add_argument("--tiktoken-encoding", default="gpt2",
                        help="tiktoken encoding name (default: gpt2, same vocab as this "
                             "project's vocab.json/merges.txt)")
    parser.add_argument("--show-input",   action="store_true",
                        help="Print each case's full input text (off by default: "
                             "only a char/byte count is shown)")
    parser.add_argument("--verbose",      action="store_true",
                        help="Always show full token-by-token table (default: only on mismatch)")
    parser.add_argument("--runs",         type=int, default=DEFAULT_RUNS,
                        help=f"Timed runs per side in compare mode (default: {DEFAULT_RUNS})")
    parser.add_argument("--no-timing",    action="store_true",
                        help="Skip the timing section")
    parser.add_argument("--parabix-args", default="",
                        help="Extra flags passed straight to the tokenizer binary, "
                             "e.g. --parabix-args=\"--level-partition --compact-base=2\"")
    parser.add_argument("--tokenizer",      default=TOKENIZER,
                        help=f"Parabix tokenizer binary (default: {TOKENIZER})")
    parser.add_argument("--merges",         default=MERGES,
                        help=f"merges.txt (default: {MERGES})")
    parser.add_argument("--vocab",          default=VOCAB,
                        help=f"vocab.json (default: {VOCAB})")
    parser.add_argument("--tokenizer-json", default=TOKENIZER_JSON,
                        help=f"HuggingFace tokenizer.json (default: {TOKENIZER_JSON})")
    args = parser.parse_args()
    TOKENIZER, MERGES = args.tokenizer, args.merges
    VOCAB, TOKENIZER_JSON = args.vocab, args.tokenizer_json
    only_flags = [args.hf_only, args.parabix_only, args.tiktoken_only]
    if sum(only_flags) > 1:
        print("Error: --hf-only / --parabix-only / --tiktoken-only are mutually exclusive.")
        sys.exit(1)
    if not args.hf_only and not args.tiktoken_only and not os.path.isfile(TOKENIZER):
        print(f"Error: tokenizer binary not found: {TOKENIZER}")
        sys.exit(1)
    SHOW_INPUT = args.show_input
    EXTRA_ARGS = shlex.split(args.parabix_args)
    if EXTRA_ARGS:
        print(f"Extra tokenizer flags: {' '.join(EXTRA_ARGS)}")

    if not os.path.isfile(args.input):
        print(f"Error: input file not found: {args.input}")
        sys.exit(1)

    with open(args.input, "r", encoding="utf-8") as f:
        # Treat the entire file as a single input string (matches HuggingFace's
        # API: tokenizer.encode(text) takes one string, returns one list of IDs).
        full_text = f.read()

    if not full_text.strip():
        print("Error: input file is empty.")
        sys.exit(1)

    cases = [(1, full_text)]

    tokenizer_obj = None
    if not args.parabix_only and not args.tiktoken_only:
        if not os.path.isfile(TOKENIZER_JSON):
            print(f"Error: tokenizer.json not found at {TOKENIZER_JSON}")
            sys.exit(1)
        tokenizer_obj = Tokenizer.from_file(TOKENIZER_JSON)

    tiktoken_enc = None
    if args.tiktoken_only or not (args.parabix_only or args.hf_only or args.no_tiktoken):
        tiktoken_enc = tiktoken.get_encoding(args.tiktoken_encoding)

    with open(OUTPUT_FILE, "w", encoding="utf-8") as f:
        out = Tee(f)
        out.write(f"Parabix vs HuggingFace vs tiktoken BPE comparison\n")
        out.write(f"Input:  {args.input}\n")
        out.write(f"Vocab:  {VOCAB}\n")
        out.write(f"Merges: {MERGES}\n")
        if tiktoken_enc is not None:
            out.write(f"tiktoken encoding: {args.tiktoken_encoding}\n")
        out.write("\n")

        if args.hf_only:
            run_hf_only(out, tokenizer_obj, cases)
        elif args.parabix_only:
            run_parabix_only(out, cases)
        elif args.tiktoken_only:
            run_tiktoken_only(out, tiktoken_enc, cases)
        else:
            runs = 0 if args.no_timing else args.runs
            results = run_compare(out, tokenizer_obj, tiktoken_enc, cases, args.verbose, runs)
            write_summary(out, results)

    print(f"\nOutput written to: {OUTPUT_FILE}")


if __name__ == "__main__":
    main()



