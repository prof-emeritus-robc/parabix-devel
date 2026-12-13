# icgrep

icgrep is a very fast regular expression search program, particularly for complex regular expressions. It is also a very capable engine, supporting most common regular expression syntax and many useful command line options.

### Usage
icgrep offers substantial Unicode support, aiming at the Level 1 requirements of UTS #18, the Unicode Technical Standard for regular expressions, and much of Level 2. Matching time is linear in the input: no expression can make it exponential. [doc/parabix-regex.md](doc/parabix-regex.md) describes the syntax, the conformance to UTS #18 requirement by requirement, the Parabix extensions (permutation phrases, radical wildcards, property references) and the known gaps.

##### Regex matching

Normal usage to find lines in a file `f` matching a regular expression `r` is:
`icgrep r f`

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

