# CSV tools

Tools for comma-separated values (RFC 4180), built on Parabix bit streams.

| Tool | Purpose |
|---|---|
| `cutcsv [options] <input file>` | Select columns |
| `grepcsv [options] <input file>` | Select the rows matching a pattern |
| `csv2json [options] <input file>` | Convert CSV to JSON |
| `check_csv --patterns=<pattern file> [options] <input file>` | Check the syntax, the number of fields and the values |

`cutcsv` and `grepcsv` are named so as not to clash with csvkit's `csvcut` and `csvgrep`.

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

`cutcsv` and `csv2json` read UTF-8 and always write well-formed output: each
ill-formed sequence of the input, the header line included, is replaced by
U+FFFD unless `--input-errors=drop` (removed) or `--input-errors=abort` is
given. With `abort`, the tool processes the text before the first ill-formed
byte, reports its offset and exits with status 4. `--report-input-errors` and
`--check-input` report the ill-formed sequences of the input (see
[doc/command-line-options.md](doc/command-line-options.md) §2.4).

## Column selection

Both `cutcsv` and `grepcsv` support column selection options:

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

## cutcsv

`cutcsv` is normally used with the `--columns` option to select the specified
columns for output, that is, selecting the corresponding fields of each row and
emitting only those fields. The output is normally standardized to CSV output
format: `,` delimiters, `"` quotes and LF line ends. Spaces (and tabs) outside
the quotes of a quoted field, as in `  "a, b"  `, which RFC 4180 does not
allow, are deleted; the spaces of an unquoted field are part of its data and
are kept.

Examples:

| Command | Output |
|---|---|
| `cutcsv --columns=1,3,6 data.csv` | The first, third and sixth fields of every row, written to the standard output as a new CSV file |
| `cutcsv --columns=6,1,3 data.csv` | The same columns, but with the fields of each row in the order sixth, first, third |
| `cutcsv "--columns=City,Postal Code,Province" data.csv` | Columns selected by name (quote the option for the shell when a name contains a space) |
| `cutcsv --columns=4 data.csv` | Only the fourth field of each row |
| `cutcsv --columns=2-5,8 data.csv` | The second through fifth columns, as well as the eighth |

`--standardize=0` keeps the delimiters, quotes and line ends of the input.

`cutcsv` with no `--columns` option simply serves to standardize its input;
for example, `cutcsv --tabs data.tsv` converts tab-separated values to CSV.

## grepcsv

`grepcsv --regex=<string>` (or `-r`) is used to filter the rows of the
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

Each selected field of each row is searched on its own: a match never crosses
from one field to another, and `^` and `$` match at the start and end of the
field. A quoted field can hold line breaks, which are characters like any other:
in the field `"ab⏎cd"`, `b.c` and `b\nc` match, and `^cd` does not.

The regular expressions are those of PXRE, the syntax of the Parabix regular
expression engine: many features of PCRE, those of
[Unicode Technical Standard #18](https://www.unicode.org/reports/tr18/), and
the PXRE extensions for permutations, property references, radical wildcards
and named RFC regexes; see [doc/pxre.md](doc/pxre.md).

## csv2json

The `csv2json` application produces a JSON equivalent of a given
`<input file>`, as an array of objects. Each object is a sequence of
fieldname-value tuples, with the field names taken from the header line.
Spaces outside the quotes of a quoted field are ignored, as in cutcsv. A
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

Field names are limited to 15 characters, or as given by the option

```
  --field-name-max-length=<uint>  - Maximum length in characters of JSON field names
```

The length is counted in Unicode characters, before any JSON escapes. A longer
name is truncated. The names of an object are always distinct: a name equal to
another field's is followed by the first of the numbers 1, 2, 3, ... that makes
it distinct, which replaces the final character or characters of the name if
there is no room for it within the limit. This applies to names repeated in the
header line as well as to truncated names. A name within the limit is otherwise
kept as it is. For example, with `--field-name-max-length=6` the header line
`Region East,Region West,City,City` gives the field names `Region`, `Regio1`,
`City` and `City1`. It is an error if the length is 0, or too small
for the names to be distinct.

## check_csv

`check_csv --patterns=<pattern file> <input file>` (or `-p`) checks a CSV file:

1. its syntax: every quoted field is closed, and no field has text outside its
   quotes (as `"a" x`, `"b"z` or `x "c"`; the spaces around a quoted field are
   allowed);
2. the number of fields of each record, which must be that of the header line
   (a blank line is a record of one empty field);
3. the values of its columns, against the regular expressions of the pattern file.

The pattern file is a CSV file (RFC 4180: commas and double quotes, whatever
the options for the input) of two columns.  Its header line is
`FieldName,Value_RE` or `FieldName_RE,Value_RE`.  With `FieldName`, each row
names a column; with `FieldName_RE`, each row gives a regular expression,
and the columns it names are those whose whole name it matches.  Every value
of such a column must then be matched, as a whole, by the row's `Value_RE`.
For example, with the pattern file

```
FieldName,Value_RE
id,[0-9]+
price,"[0-9]+\.[0-9]{2}"
```

every `id` is a number and every `price` has two decimals.  A column is checked
by the first row that names it, and the columns that no row names are not
checked; a row that names no column is reported on the standard error as a
warning.  With `FieldName_RE`, a column name with a line break is matched by no row.

The values are matched as by `grepcsv --field-match`: a value is the data of
its field, without the quotes of a quoted field or the spaces outside them; a
quote character in a `Value_RE` matches the doubled quote that stands for it
within quotes; and the regular expressions are those of PXRE
([doc/pxre.md](doc/pxre.md)).  The values of the header line, and of a record
whose fields are not all in place (too few or too many, or an unclosed quoted
field), are not checked, and a field with text outside its quotes is reported
as such rather than checked.

Each error is reported on the standard output, in the order of the input, with
the line on which it is found (the line of a field's start, or of the end of a
record with too few fields, or of the opening quote of an unclosed field):

```
data.csv:3: field 2 (name): bob does not match Value_RE [A-Z][a-z]+ (patterns.csv:4)
data.csv:5: 3 fields, expected 4
data.csv:6: 5 fields, expected 4
data.csv:7: field 2 (name): text outside the quotes of a quoted field: "Fay"x
data.csv:8: a quoted field is not closed
```

A value is shown as written in the input (with its quotes), cut at 60 bytes.
At most 100 errors are reported, then the number of the others, unless
`--max-errors=<n>` gives another limit (0: all).  The exit status is 0 if no
error was found, 1 if one was, and 3 for a usage error (such as a pattern file
that is not of two columns, or a regular expression that does not parse,
reported with its line).  `--delimiter`, `--quotechar`, `--tabs`, `--headers`
and `--headers-from-file` apply to the input as for the other tools.

## Speed

The tools were compared with their [csvkit](https://csvkit.readthedocs.io)
2.2.0 equivalents (`csvcut`, `csvgrep`, `csvjson`; Python 3.14) on the New York Times
[COVID-19 county data for 2020](https://raw.githubusercontent.com/nytimes/covid-19-data/master/us-counties-2020.csv):
884,737 lines of `date,county,state,fips,cases,deaths`, 35.9 MB, as
published (unquoted, with no line end after the last record). The times are
wall-clock seconds, the median of three runs (csvjson with type inference: one
run), on an Apple M3 (4 performance cores) under macOS 14.6. The Parabix tools
(as installed, revision `8e70c9913`) were run with 1 and 4 threads
(`-thread-num=`), after one run that compiled their kernels into the object
cache. The speedup is csvkit's time over Parabix's with 4 threads. All outputs
were checked against csvkit's.

| Task | csvkit | Parabix, 1 thread | Parabix, 4 threads | Speedup (4 threads) |
|---|---|---|---|---|
| `cutcsv --columns=date,county,cases` | 1.02 | 0.093 | 0.057 | 18× |
| `grepcsv --columns=state --regex=Wash --keep-header` | 0.68 | 0.062 | 0.029 | 23× |
| `csv2json` vs `csvjson -I` | 6.52 | 0.271 | 0.097 | 67× |
| `csv2json` vs `csvjson` (type inference) | 102.5 | 0.271 | 0.097 | 1057× |

`csvjson -I` writes every value as a string. `csv2json` writes unquoted
numerals as JSON numbers and other fields as strings, so its values equal
those of `csvjson -I`, as strings. `csvjson` with type inference
writes numbers as floating point (`53061.0`) and also converts numerals with
leading zeros, which JSON numbers cannot have: the FIPS code `06059` becomes
`6059.0`, while `csv2json` keeps it as the string `"06059"`.

## Building and installing

Each tool is built with `make <tool>` and installed with `make install-<tool>`;
see the [README](README.md) and [doc/install.md](doc/install.md).
