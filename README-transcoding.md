# Transcoding and normalization

Tools that convert between Unicode encodings, convert GB 18030, and normalize Unicode text.

| Tool | Purpose |
|---|---|
| `u8u16` | UTF-8 to UTF-16 |
| `u32u8` | UTF-32 to UTF-8 |
| `u32u16` | UTF-32 to UTF-16 |
| `x8u16` | ISO 8859-5 to UTF-16 |
| `gb18030` | GB 18030 to UTF-8 |
| `nfc` | Normalization Form C |
| `nfd` | Normalization Form D |
| `nfkd` | Normalization Form KD |

## Usage

<!-- To be written. -->

## Transcoding

<!-- To be written. -->

## Normalization

<!-- To be written. -->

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

## Speed

<!-- To be written. -->

## Building and installing

Each tool is built with `make <tool>` and installed with `make install-<tool>`;
see the [README](README.md) and [doc/install.md](doc/install.md).
