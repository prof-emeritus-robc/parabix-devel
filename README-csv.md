# CSV tools

Tools for comma-separated values (RFC 4180), built on Parabix bit streams.

| Tool | Purpose |
|---|---|
| `csvcut [options] <input file>` | Select columns |
| `csvgrep [options] <input file>` | Select the rows matching a pattern |
| `csv2json [options] <input file>` | Convert CSV to JSON |

## CSV syntax

All tools normally expect `<input file>` to be a file formatted according to
the comma-separated-value conventions of
[RFC 4180](https://www.rfc-editor.org/rfc/rfc4180).
However, each tool allows alternative delimiters and/or quote characters to be
specified with the following options:

```
  --delimiter=<Unicode character> - Delimiter to separate fields (default comma)
  --quotechar=<Unicode character> - Quote character (default double quote)
  --tabs                          - Use tabs as delimiter (overrides --delimiter)
  -d                              - Alias for --delimiter
  -q                              - Alias for --quotechar
  -t                              - Alias for --tabs
```

## Ill-formed input

`csvcut` and `csv2json` read UTF-8 and always write well-formed output: each
ill-formed sequence of the input, the header line included, is replaced by
U+FFFD unless `--input-errors=drop` (removed) or `--input-errors=abort` is
given. With `abort`, the tool processes the text before the first ill-formed
byte, reports its offset and exits with status 4. `--report-input-errors` and
`--check-input` report the ill-formed sequences of the input (see
[doc/command-line-options.md](doc/command-line-options.md) §2.4).

## Column selection

Both `csvcut` and `csvgrep` support column selection options:

```
  --columns=<string>              - A comma-separated list of column names or indices
```

(`csv2json` has no column selection, and rejects these options.)
Columns are specified by names taken from a column header line (normally the
first line of the CSV input), or by numeric indices `1`, `2`, `3` selecting the
first, second and third columns respectively. Ranges of columns may be
specified with two column names or indices separated by a hyphen (`-`), as in
`--columns=2-5` or `--columns=Street-Province`.

Header lines follow the CSV rules: a column name may be quoted, and must be
quoted if it contains the delimiter, the quote character or a line break (a
quoted header line may span lines). The quotes are removed and doubled quotes
within them become single quotes. Spaces around a name are ignored, while
spaces within quotes are part of the name. The `--headers` string and the
`--columns` list are CSV records too, written with commas and double quotes,
so a name containing a comma is selected with, for example,
`'--columns="Last, First",City'`. The ends of a range may also be quoted:
`'--columns="Last, First"-City'`.

Column selection may be varied according to the following options (all tools
take `--headers` and `--headers-from-file`; when either is given, the first
line of the input is data rather than a header line):

```
  --headers=<string>              - CSV column headers (explicit string or filename)
  --headers-from-file             - Interpret headers parameter as file name with header line
  --zero                          - Use 0-based rather than 1-based indices for column numbers
```

## csvcut

`csvcut` is normally used with the `--columns` option to select the specified
columns for output, that is, selecting the corresponding fields of each row and
emitting only those fields. The output is normally standardized to CSV output
format: `,` delimiters, `"` quotes and LF line ends. Spaces (and tabs) outside
the quotes of a quoted field, as in `  "a, b"  `, which RFC 4180 does not
allow, are deleted; the spaces of an unquoted field are part of its data and
are kept.

Examples:

| Command | Output |
|---|---|
| `csvcut --columns=1,3,6 data.csv` | The first, third and sixth fields of every row, written to the standard output as a new CSV file |
| `csvcut --columns=6,1,3 data.csv` | The same columns, but with the fields of each row in the order sixth, first, third |
| `csvcut "--columns=City,Postal Code,Province" data.csv` | Columns selected by name (quote the option for the shell when a name contains a space) |
| `csvcut --columns=4 data.csv` | Only the fourth field of each row |
| `csvcut --columns=2-5,8 data.csv` | The second through fifth columns, as well as the eighth |

`--standardize=0` keeps the delimiters, quotes and line ends of the input.

`csvcut` with no `--columns` option simply serves to standardize its input;
for example, `csvcut --tabs data.tsv` converts tab-separated values to CSV.

## csvgrep

`csvgrep --regex=<string>` (or `-r`) is used to filter the rows of the
`<input file>`, selecting only those rows containing fields within which a
match to the given regular expression is found.

When the `--columns` option is specified, the regular expression search is
confined to the specified columns.

The `--field-match` option (or `-x`) requires that the entire field be matched.

The header line of the input is never selected as a matching row. With
`--keep-header`, it is written first, followed by the matching rows; when the
column names are given with `--headers`, `--keep-header` writes them as the
header line, using the delimiter and quote character of the input.

Searches are by field contents: enclosing quote characters, the spaces outside
them and internal quote escapes are ignored. For example, `--regex='"hi"'` matches the field
`"says ""hi"""`, whose contents are `says "hi"`.

The regular expression support includes an extensive set of features of the
Parabix regular expression engine, based on those of PCRE, together with those
of [Unicode Technical Standard #18](https://www.unicode.org/reports/tr18/) and
Parabix extended regular expressions for permutations, property reference and
radical wildcards; see [README-icgrep.md](README-icgrep.md).

## csv2json

The `csv2json` application produces a JSON equivalent of a given
`<input file>`, as an array of objects. Each object is a sequence of
fieldname-value tuples, with the field names taken from the header line.
Spaces outside the quotes of a quoted field are ignored, as in csvcut. A
malformed field, with text outside its quotes (`"a" x`, `"b"z`, `x "c"`),
gives a string of its data: the text inside and outside the quotes, with each
doubled quote a single quote (`"a x"`, `"bz"`, `"x c"`; `"1"2` gives the
string `"12"`).
For example, the input

```
Name,City,Notes
Ann,Burnaby,"says ""hi"""
```

gives

```
[
{"Name":"Ann","City":"Burnaby","Notes":"says \"hi\""}]
```

## Speed

The tools were compared with their [csvkit](https://csvkit.readthedocs.io)
2.2.0 equivalents (Python 3.14) on the New York Times
[COVID-19 county data for 2020](https://raw.githubusercontent.com/nytimes/covid-19-data/master/us-counties-2020.csv):
884,737 lines of `date,county,state,fips,cases,deaths`, 35.9 MB, as
published (unquoted, with no line end after the last record), and a copy with
every field quoted (`csvformat -U 1`, 46.5 MB). The times are wall-clock
seconds, the median of three runs (csvjson with type inference: one run), on
an Apple M3 (4 performance cores) under macOS 14.6. The Parabix tools were run
with 1 and 4 threads (`-thread-num=`), after one run that compiled their
kernels into the object cache. All outputs were checked against csvkit's.

| Task | File | csvkit | Parabix, 1 thread | Parabix, 4 threads |
|---|---|---|---|---|
| `csvcut --columns=date,county,cases` | unquoted | 1.02 | 0.092 | 0.062 |
| | quoted | 1.06 | 0.111 | 0.065 |
| `csvgrep --columns=state --regex=Wash --keep-header` | unquoted | 0.68 | 0.072 | 0.055 |
| | quoted | 0.71 | 0.085 | 0.042 |
| `csv2json` vs `csvjson -I` | unquoted | 6.52 | 0.280 | 0.109 |
| | quoted | 6.69 | 0.279 | 0.110 |
| `csv2json` vs `csvjson` (type inference) | unquoted | 102.5 | 0.280 | 0.109 |
| | quoted | 107.5 | 0.279 | 0.110 |

`csvjson -I` writes every value as a string. `csv2json` writes unquoted
numerals as JSON numbers and other fields as strings, so its values equal
those of `csvjson -I`, as strings, on both files. `csvjson` with type inference
writes numbers as floating point (`53061.0`) and also converts numerals with
leading zeros, which JSON numbers cannot have: the FIPS code `06059` becomes
`6059.0`, while `csv2json` keeps it as the string `"06059"`.

## Building and installing

Each tool is built with `make <tool>` and installed with `make install-<tool>`;
see the [README](README.md) and [doc/install.md](doc/install.md).
