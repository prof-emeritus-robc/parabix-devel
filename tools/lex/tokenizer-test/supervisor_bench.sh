#!/usr/bin/env bash
# Parabix BPE tokenizer: performance + -EnableCycleCounter report.
#
# Usage (from anywhere):
#   tools/lex/tokenizer-test/supervisor_bench.sh [--build] [--tokenizer PATH] [--rounds N] [--iters N]
#                                   [--threads LIST] [--inputs LIST]
#
#   --build           configure + build the tokenizer in ./build-bench first (Release)
#   --tokenizer PATH  use an existing binary (default: <repo>/build-bench/bin/tokenizer,
#                     then <repo>/build19/bin/tokenizer)
#   --rounds N        separate process launches per input/thread config (default 3)
#   --threads LIST    comma list of thread counts, e.g. 1,4,16,32 (default 1,4)
#   --inputs LIST     comma list of files: paths, or names in tokenizer_files/
#                     (default val_4MB.txt,code_4MB.txt,multi_4MB.txt)
#   --iters N         timed runs inside each launch, --bench-loop=N (default 5)
#
# Needs only bash + a built tokenizer. No Python, no HuggingFace, no tiktoken.
# Output: results-<host>-<date>/  (summary.txt, machine.txt, raw logs, cycle-counter logs)
# Send back the whole results-* folder (or the .tar.gz this script makes).

set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$HERE/../../.." && pwd)"
FILES="$REPO/tools/lex/tokenizer_files"
MERGES="$FILES/merges.txt"
ROUNDS=3
ITERS=5
TOK=""
DO_BUILD=0
THREADS_ARG=""
INPUTS_ARG=""

while [ $# -gt 0 ]; do
  case "$1" in
    --build) DO_BUILD=1 ;;
    --tokenizer) TOK="$2"; shift ;;
    --rounds) ROUNDS="$2"; shift ;;
    --iters) ITERS="$2"; shift ;;
    --threads) THREADS_ARG="$2"; shift ;;
    --inputs) INPUTS_ARG="$2"; shift ;;
    -h|--help) sed -n 2,21p "${BASH_SOURCE[0]}"; exit 0 ;;
    *) echo "unknown option $1"; exit 1 ;;
  esac
  shift
done

NCPU=$( (nproc 2>/dev/null) || sysctl -n hw.logicalcpu 2>/dev/null || echo 1)

if [ "$DO_BUILD" = 1 ]; then
  mkdir -p "$REPO/build-bench" && cd "$REPO/build-bench" || exit 1
  cmake -DCMAKE_BUILD_TYPE=Release .. || exit 1
  make -j"$NCPU" tokenizer || exit 1
  cd "$REPO"
fi

if [ -z "$TOK" ]; then
  for c in "$REPO/build-bench/bin/tokenizer" "$REPO/build19/bin/tokenizer" "$REPO/build/bin/tokenizer"; do
    [ -x "$c" ] && { TOK="$c"; break; }
  done
fi
[ -x "$TOK" ] || { echo "No tokenizer binary. Re-run with --build or --tokenizer PATH."; exit 1; }

OUT="$REPO/results-$(hostname -s)-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$OUT"
SUM="$OUT/summary.txt"

# Machine description
{
  echo "date: $(date)"
  echo "host: $(hostname)"
  echo "uname: $(uname -a)"
  echo "logical CPUs: $NCPU"
  if [ "$(uname)" = Darwin ]; then
    sysctl -n machdep.cpu.brand_string 2>/dev/null
    echo "mem bytes: $(sysctl -n hw.memsize 2>/dev/null)"
  else
    lscpu 2>/dev/null
    grep -m1 -o 'avx512[a-z]*\|avx2' /proc/cpuinfo 2>/dev/null | sort -u | tr '\n' ' '; echo
    free -h 2>/dev/null
  fi
  echo "git: $(cd "$REPO" && git rev-parse HEAD 2>/dev/null) $(cd "$REPO" && git status --short 2>/dev/null | wc -l) modified files"
  echo "binary: $TOK"
} > "$OUT/machine.txt" 2>&1

# The recommended configuration (tools/lex/README.md "Quick start").
BEST="--pretokenizer=bytelevel --tail-from-bytes --tail-vocab-table --tail-cache-pool \
--tail-scan-kernel --tail-emit-from-segs --tail-long-cache --tail-batch-bpe --tail-hard-split \
--tail-simd-emit --skip-identity-normalize --pretok-compress-classes --pretok-class-code \
--fast-emit --memsource-in-place --pretok-byte-domain --pretok-utf8-classes \
--tail-unit-seed --pair-cuts=3 --len-scan=15"

INPUTS="val_4MB.txt code_4MB.txt multi_4MB.txt"
[ -n "$INPUTS_ARG" ] && INPUTS="$(echo "$INPUTS_ARG" | tr , ' ')"
# Resolve each input to a path (bare names live in tokenizer_files/) and check it.
resolve() { if [ -f "$1" ]; then echo "$1"; else echo "$FILES/$1"; fi; }
for f in $INPUTS; do
  [ -f "$(resolve "$f")" ] || { echo "Input not found: $f"; exit 1; }
done
THREADS="1 4"
[ "$NCPU" -lt 4 ] && THREADS="1"
[ -n "$THREADS_ARG" ] && THREADS="$(echo "$THREADS_ARG" | tr , ' ')"

echo "Parabix BPE tokenizer benchmark" | tee "$SUM"
cat "$OUT/machine.txt" | tee -a "$SUM"
echo "rounds=$ROUNDS  iters/launch=$ITERS  (cold segment caches each run: --bench-cold-cache)" | tee -a "$SUM"
echo | tee -a "$SUM"

# ---------------------------------------------------------------- Part 1: timing
# Each launch: first run includes JIT (or object-cache load); we warm up with one
# untimed launch per config so the JIT cache is populated, then time the rounds.
echo "== PART 1: throughput (--bench-loop, token output suppressed) ==" | tee -a "$SUM"
printf "%-16s %-7s %-6s %12s %12s %12s\n" input threads round min_ms median_ms MB/s | tee -a "$SUM"
for f in $INPUTS; do
  for t in $THREADS; do
    # warm-up launch (fills ~/.parabix/objcache)
    "$TOK" $BEST --thread-num="$t" --merges="$MERGES" --bench-loop=1 "$(resolve "$f")" >/dev/null 2>&1
    for r in $(seq 1 "$ROUNDS"); do
      log="$OUT/bench_$(basename "${f%.txt}")_t${t}_r${r}.log"
      "$TOK" $BEST --thread-num="$t" --merges="$MERGES" \
             --bench-loop="$ITERS" --bench-cold-cache "$(resolve "$f")" >/dev/null 2>"$log"
      line=$(grep '^BENCH_RESULT' "$log" | tail -1)
      mn=$(echo "$line" | sed -n 's/.*min_ms=\([0-9.]*\).*/\1/p')
      md=$(echo "$line" | sed -n 's/.*median_ms=\([0-9.]*\).*/\1/p')
      mb=$(echo "$line" | sed -n 's/.*mbps=\([0-9.]*\).*/\1/p')
      printf "%-16s %-7s %-6s %12s %12s %12s\n" "$(basename "$f")" "$t" "$r" "${mn:-FAIL}" "${md:-FAIL}" "${mb:-FAIL}" | tee -a "$SUM"
    done
  done
done

# ---------------------------------------------------------------- Part 2: cycle counter
# -EnableCycleCounter makes Parabix report CPU cycles per kernel. It adds
# overhead, so these runs are NOT used for the timing above.
echo | tee -a "$SUM"
echo "== PART 2: -EnableCycleCounter (per-kernel cycles; one normal run per input and thread count) ==" | tee -a "$SUM"
for f in $INPUTS; do
  for t in $THREADS; do
    log="$OUT/cycles_$(basename "${f%.txt}")_t${t}.log"
    "$TOK" $BEST --thread-num="$t" --merges="$MERGES" -EnableCycleCounter \
           "$(resolve "$f")" >/dev/null 2>"$log"
    rc=$?
    echo "$f threads=$t exit=$rc  log: $(basename "$log")  ($(wc -l < "$log") lines)" | tee -a "$SUM"
  done
done
echo | tee -a "$SUM"
set -- $INPUTS; F1="$1"; set -- $THREADS; T1="$1"
CLOG="$OUT/cycles_$(basename "${F1%.txt}")_t${T1}.log"
echo "Cycle-counter report ($(basename "$F1"), $T1 thread(s)), first 60 lines:" | tee -a "$SUM"
head -60 "$CLOG" | tee -a "$SUM"

tar -czf "$OUT.tar.gz" -C "$(dirname "$OUT")" "$(basename "$OUT")" 2>/dev/null
echo
echo "DONE. Send back: $OUT.tar.gz   (or the folder $OUT)"
