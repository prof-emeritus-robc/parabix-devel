# Transcoding and normalization

Tools that convert between Unicode encodings, convert GB 18030, and normalize Unicode text.

| Tool | Purpose |
|---|---|
| `u8u16 [options] <input file>` | UTF-8 to UTF-16 |
| `u32u8 [options] <input file>` | UTF-32 to UTF-8 |
| `u32u16 [options] <input file>` | UTF-32 to UTF-16 |
| `x8u16 [options] <input file>` | ISO 8859-5 to UTF-16 |
| `gb18030 [options] <input file>` | GB 18030 to UTF-8 |
| `nfc [options] <input file>` | Normalization Form C |
| `nfd [options] <input file>` | Normalization Form D |
| `nfkd [options] <input file>` | Normalization Form KD |

## Transcoding

Each of the transcoders `u8u16`, `u32u8`, `u32u16`, `x8u16`, `gb18030` takes its
input from `<input file>` and produces output in the specified encoding on stdout by default.

Output may alternatively written directly to a file using the 
`--output=<file>` option.

The `u8u16` and `u32u16` transcoders produce UTF-16BE output by default, but
can produce UTF-16LE output by specifying `--output-encoding=UTF-16LE`.

## Normalization

Each of the Unicode normalizers `nfc`, `nfd` and `nfkd` read UTF-8 input
and produce normalized output according to the specified Unicode form on stdout by default.
The output encoding is UTF-8.

Output may alternatively written directly to a file using the 
`--output=<file>` option.

## Ill-formed input

`u8u16`, `nfc`, `nfd` and `nfkd` read UTF-8 and always write well-formed
output. Each ill-formed sequence of the input (a maximal ill-formed subpart,
Unicode Standard §3.9) is replaced by U+FFFD unless `--input-errors=drop`
(removed) or `--input-errors=abort` is given. With `abort`, the tool processes
the text before the first ill-formed byte, reports its offset and exits with
status 4. `--report-input-errors` also reports, on the standard error, how many
ill-formed subparts the input had and where the first is; `<tool> --check-input
[<file>]` only checks the input (exit status 0 if it is well-formed, 4 if not).
See [doc/command-line-options.md](doc/command-line-options.md) §2.4.

## Building and installing

Each tool is built with `make <tool>` and installed with `make install-<tool>`;
see the [README](README.md) and [doc/install.md](doc/install.md).
