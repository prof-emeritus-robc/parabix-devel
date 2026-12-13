# Research tools

The programs in `research/tools` are experiments and demonstrations built on the Parabix
framework.  Unlike the tools in `tools/`, they are not built by default and are not installed.
Each is a CMake target of its own, built by name from the build directory:

```
make editd            # or: make tokenizer, make json, make ztf-runs, ...
```

The binaries go to `<build>/bin` with the other tools.  Their options are listed in
[command-line-reference.md](command-line-reference.md) when they have been built before it is
generated.

| Directory | Tools | What they do |
|---|---|---|
| `research/tools/audio` | `audioamplifier`, `discontinuity`, `stereo2mono` | Process the samples of a WAV file (a file without a WAV header is read as text): `audioamplifier --factor=N` amplifies them, `stereo2mono` mixes two channels into one, and the modified WAV file goes to the standard output or the file of `--output`.  `discontinuity --threshold=N` marks the samples that differ from the previous one by more than the threshold (the marks are shown with `-enable-illustrator`). |
| `research/tools/base64` | `base64` | Base64 encoding of its input files (no decoding).  Kept as a small example of a pipeline with a radix-64 expansion kernel (`kernel/util/radix64`). |
| `research/tools/editd` | `editd` | Approximate matching: finds the occurrences of one or more patterns (`-e`, or `-f` for a file of patterns) within edit distance `--edit-dist` (default 2). |
| `research/tools/hashdemo` | `hashdemo` | Computes bit-stream hashes of the six-byte words of its input and enters them in a hash table, which it prints. |
| `research/tools/json` | `json` | Validates JSON, reporting the errors found (`--show-lines` gives their line numbers); `--to-csv` prints equivalent CSV.  Reads `json.pablo` at run time. |
| `research/tools/lex` | `tokenizer` | A GPT-2 byte-level BPE tokenizer, with HuggingFace-style normalizers and pre-tokenizers.  Requires ICU (without it, `tokenizer` is not configured).  Its design, validation and benchmarks are described in `research/tools/lex/README.md` and `research/tools/lex/tokenizer-test/README.md`. |
| `research/tools/xml` | `xml` | Checks the well-formedness of an XML document; the errors found are its only output, on the standard error.  Reads `xml.pablo` at run time. |
| `research/tools/ztf8` | `ztf-runs`, `ztf-hash`, `ztf1` | Experimental compression of UTF-8 text by replacing repeated words with codes (ZTF); `-d` decompresses.  `ztf1` reads `ztf1.pablo` at run time. |

## Tests

None of the research tools is in `make check` (ctest).  Their test suites are make targets that
build the tool first and then run the Python driver in `QA/`:

| Target | Tool | Driver |
|---|---|---|
| `make base64_test` | `base64` | `QA/base64/base64test.py` |
| `make editd_test` | `editd` | `QA/editd/run_all.py` |
| `make json_test` | `json` | `QA/json/json_test.py` |
| `make json_perf` | `json` | `QA/json_perf/json_perf_test.py` |
| `make xml_test` | `xml` | `QA/xml/run_test_suite.py` |

The tokenizer's correctness and benchmark scripts are in `research/tools/lex/tokenizer-test`.

## Related

The IDISA test programs `idisa_test` and `idisa_exerciser` (`QA/IDISA_test/tools`) are handled
the same way: built only by name (`make idisa_test`, `make idisa_exerciser`) and not installed.
