#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Input files of wcount: standard input (by default and
#  as "-"), no row for a file that cannot be read (with an error message,
#  silent with -s) and exit status 1, a total whenever more than one file is
#  selected (also with -r), .gitignore files applied only when asked for,
#  and the file selection options shown by --help.
#
#  wcount_files_test.py <bin directory>

import os
import subprocess
import sys
import tempfile


def run(binary, args, cwd, stdin=b""):
    proc = subprocess.run([binary] + args, cwd=cwd, input=stdin, capture_output=True, timeout=20)
    rows = [line.split() for line in proc.stdout.decode().splitlines()]
    return rows, proc.stderr.decode(), proc.returncode


def main():
    bindir = os.path.abspath(sys.argv[1])
    wcount = os.path.join(bindir, "wcount")
    failures = []
    def check(condition, message):
        if not condition:
            failures.append(message)
    with tempfile.TemporaryDirectory() as d:
        os.makedirs(os.path.join(d, "dir/sub"))
        with open(os.path.join(d, "x.txt"), "w") as out:
            out.write("a b\n")
        with open(os.path.join(d, "dir/y.txt"), "w") as out:
            out.write("c\n")
        with open(os.path.join(d, "dir/sub/z.txt"), "w") as out:
            out.write("d e\n")

        rows, err, status = run(wcount, [], d, b"a b\nc\n")
        check(rows == [["2", "3", "6"]] and status == 0, "wcount on standard input: %s %d" % (rows, status))
        rows, err, status = run(wcount, ["-", "x.txt"], d, b"a b\nc\n")
        check(rows == [["2", "3", "6", "-"], ["1", "2", "4", "x.txt"], ["3", "5", "10", "total"]],
              "wcount - x.txt: %s" % rows)
        rows, err, status = run(wcount, ["nosuch", "x.txt"], d)
        check(rows == [["1", "2", "4", "x.txt"], ["1", "2", "4", "total"]], "wcount nosuch x.txt: %s" % rows)
        check(err == "wcount: nosuch: No such file.\n" and status == 1, "wcount nosuch x.txt: %r %d" % (err, status))
        rows, err, status = run(wcount, ["-s", "nosuch", "x.txt"], d)
        check(err == "" and status == 1, "wcount -s nosuch x.txt: %r %d" % (err, status))
        rows, err, status = run(wcount, ["dir"], d)
        check(rows == [] and "Is a directory" in err and status == 1, "wcount dir: %s %r %d" % (rows, err, status))
        os.makedirs(os.path.join(d, "ign"))
        for name, text in ((".gitignore", "skip.txt\n"), ("keep.txt", "k\n"), ("skip.txt", "s\n")):
            with open(os.path.join(d, "ign", name), "w") as out:
                out.write(text)
        rows, err, status = run(wcount, ["-r", "ign"], d)
        check(sorted(r[-1] for r in rows) == ["ign/.gitignore", "ign/keep.txt", "ign/skip.txt", "total"],
              "wcount -r applied .gitignore: %s" % rows)
        rows, err, status = run(wcount, ["-r", "--exclude-per-directory=.gitignore", "ign"], d)
        check(sorted(r[-1] for r in rows) == ["ign/.gitignore", "ign/keep.txt", "total"],
              "wcount -r --exclude-per-directory=.gitignore: %s" % rows)
        help_text = subprocess.run([wcount, "--help"], capture_output=True).stdout.decode()
        check(" -r " in help_text and "--include" in help_text,
              "%s --help does not show the file selection options" % os.path.basename("wcount"))
    for f in failures:
        print("FAIL:", f)
    if failures:
        sys.exit(1)
    print("wcount_files_test: all checks passed")


if __name__ == "__main__":
    main()
