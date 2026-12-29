# icgrep

icgrep is a very fast regular expression search program, particularly for complex regular expressions. Its default syntax is PXRE (Parabix RE): regular expressions in the Perl style, matched by bitwise data parallelism without backtracking, with many of the features of PCRE and modern Unicode regular expressions and many useful command line options.

### Usage
icgrep offers substantial Unicode support: it meets the Level 1 requirements of UTS #18, the Unicode Technical Standard for regular expressions, and nearly all of Level 2 ([doc/pxre.md](doc/pxre.md) §6.7). Matching time is linear in the input: no expression can make it exponential, so PXRE is not open to ReDoS attacks. [doc/pxre.md](doc/pxre.md) describes the PXRE syntax and its design choices, the conformance to UTS #18 requirement by requirement, the PXRE extensions (radical wildcards, permutation expressions, property references, named RFC regexes) and the limitations. `-E`, `-G` and `-F` select the POSIX syntaxes and fixed strings instead.

##### Regex matching

Normal usage to find lines in a file `f` matching a regular expression `r` is:
`icgrep r f`

##### Lines and records

A match never crosses the end of a line, and `^` and `$` match at the start and end of each line.

- By default, lines end at LF. Any other character, CR included, is part of a line, as in GNU grep: in a file with CRLF line ends, `b$` does not match a line that ends in `b`, but `b\r?$` does.
- With `--unicode-lines`, lines end at any of LF, VT, FF, CR, NEL, LS, PS and CRLF (one line break), which meets UTS #18 RL1.6.
- With `-z`, the input is divided into records that end at NUL, in place of lines. A record can hold LF, which `.`, `\n` and `\s` then match, while `^` and `$` match only at the start and end of the record.

##### Counting matching lines
To produce a count of matching lines only, use the flag `-c` such as below:
`icgrep -c r f`


To read the regular expression to be matched from file `regexpf` use the flag `-f` such as below:
`icgrep -f regexpf f`

##### Output of matched lines

The output options follow GNU grep, with the differences noted here.

- `-n` numbers the lines, `-b` gives the byte offset of each line within its file, and `-H` names the file.
- `-A n`, `-B n` and `-C n` add n lines of context after, before or around each matching line. `--` separates groups of lines that are not adjacent, as in GNU grep.
- `-o` writes only the matched text. Each maximal span covered by nonempty matches goes on its own output line, after the usual prefixes. With `-b`, the prefix gives the offset of the span, not of its line. `--colors` colors the same spans.
  - Adjacent or overlapping matches form one span. For example, `icgrep -o foo` writes `foofoo` for the line `foofoo end`, where GNU grep writes `foo` twice.
  - With `-v`, or for an expression that matches only the empty string, `-o` writes nothing. The exit status still reports whether any line was selected.
  - With `-A`, `-B` or `-C`, no context lines are written, only the `--` separators.
  - `-m n` writes all the matches of the first n matching lines of each file.
  - `-o` cannot be combined with `--replace`.
  - For some expressions, the engine has no exact way to find where matches start, such as `\w+a\b`. For those, `-o` stops with an error rather than writing wrong text.

### Build

`icgrep` is one of the tools available on `Parabix`. See the quick start in [README.md](README.md); `make -j8 install-icgrep` builds and installs it alone.

### License

LLVM files are governed by the LLVM Release License in [LLVM-LICENSE.txt](LLVM-LICENSE.txt). `icgrep` is governed by the Open Software License 3.0, in [LICENSE](LICENSE).

