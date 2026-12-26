#!/bin/bash
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Measures what each case of normalization_test covers (doc/coverage.md): makes a coverage
# build, runs the cases in it, and packs the results.  For macOS and Linux.
#
# usage: normalization_coverage.sh <parabix-devel checkout> [<runs, by default 1>]
#
# It writes only to $COVERAGE_DIR (by default ~/parabix-coverage): the build, a directory for
# each run, normalization-cases.tsv and normalization-coverage.tar.gz.  Run again, it keeps
# the complete runs of the same commit.  Set LLVM_PATH if LLVM is not Homebrew's, and CC and
# CXX to use a compiler other than the default (it must be Clang).
#
# It uses the coverage_report.py beside it.

set -euo pipefail

die() { echo "$(basename "$0"): $*" >&2; exit 1; }

[ $# -ge 1 ] || die "usage: $(basename "$0") <parabix-devel checkout> [<runs>]"
here=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$1" && pwd)
runs=${2:-1}
out=${COVERAGE_DIR:-$HOME/parabix-coverage}
build=$out/build
report=$here/coverage_report.py

[ -f "$src/QA/normalization_data.py" ] || die "$src is not on coverage-measure: git fetch && git switch coverage-measure && git pull"
[ -f "$report" ] || die "coverage_report.py must be in $here"
if [ -z "${LLVM_PATH:-}" ] && command -v brew > /dev/null; then
    LLVM_PATH=$(brew --prefix llvm)
fi
[ -d "${LLVM_PATH:-}" ] || die "set LLVM_PATH to the LLVM to build with"

# (Asleep, the Mac would stretch the times.)
if command -v caffeinate > /dev/null; then caffeinate -i -w $$ & fi

mkdir -p "$out"
jobs=$(getconf _NPROCESSORS_ONLN)
echo "== building in $build"
cmake -S "$src" -B "$build" -DCMAKE_BUILD_TYPE=Release -DPARABIX_COVERAGE=ON -DLLVM_PATH="$LLVM_PATH" > "$out/cmake.log" 2>&1 \
    || die "cmake failed: see $out/cmake.log"
cmake --build "$build" --target nfc nfd nfkd xlit -j "$jobs" > "$out/build.log" 2>&1 \
    || die "the build failed: see $out/build.log"

echo "== checking one case"
rm -rf "$out/check"
printf 'e\314\201 \341\204\200\341\205\241\n' > "$out/check.txt"
PARABIX_COVERAGE_DIR=$out/check python3 - "$src/QA" "$build/bin/nfc" "$out/check.txt" <<'EOF' || die "nfc failed in the coverage build"
import subprocess, sys
sys.path.insert(0, sys.argv[1])
import testcase
r = testcase.run('check', sys.argv[2:], stdout=subprocess.PIPE)
sys.exit(r.returncode != 0 or r.stdout != b'\xc3\xa9 \xea\xb0\x80\n')
EOF
python3 "$report" --build "$build" "$out/check" | tee "$out/check.log" || die "no coverage data: please send $out/check.log and the output of: ls -l $out/check"
for layer in host jit kernel; do
    grep -Eq "^$layer +[1-9]" "$out/check.log" || die "nothing covered on the $layer layer: please send $out/check.log"
done

commit=$(git -C "$src" rev-parse HEAD)
dirs=()
for i in $(seq "$runs"); do
    dir=$out/run$i
    dirs+=("$dir")
    if [ "$(cat "$dir/complete" 2> /dev/null)" != "$commit" ]; then
        echo "== run $i of $runs, from $(date +%H:%M)"
        rm -rf "$dir"
        start=$(date +%s)
        (cd "$src/QA" && PARABIX_COVERAGE_DIR=$dir python3 normalization_test.py "$build/bin") || die "a case failed in run $i"
        echo "   $(($(date +%s) - start)) s"
        # Reduced after each run: the raw profiles take over 1 GB
        python3 "$report" --build "$build" "$dir" > "$dir/report.log" || die "see $dir/report.log"
        echo "$commit" > "$dir/complete"
    fi
done

echo "== report"
python3 "$report" --build "$build" --tsv "$out/normalization-cases.tsv" "${dirs[@]}" | tee "$out/report.log"
{
    uname -msr
    echo "$commit"
    grep -E '^(CMAKE_CXX_COMPILER|LLVM_DIR):' "$build/CMakeCache.txt"
    python3 -c 'import unicodedata; print("Unicode", unicodedata.unidata_version)'
} > "$out/system.txt"
(cd "$out" && tar czf normalization-coverage.tar.gz system.txt report.log normalization-cases.tsv run[0-9]*/*.json run[0-9]*/*.elements.gz)
echo "== results: $out/normalization-coverage.tar.gz"
