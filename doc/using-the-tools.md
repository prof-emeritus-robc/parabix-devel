# Using the Parabix tools

The conventions shared by the Parabix tools (`icgrep`, `xlit`, the CSV tools, the
transcoders and the utilities), and the object cache in which they keep their
compiled kernels. Each tool's own options are given by `<tool> --help`, and its
developer options by `--help-hidden`.

## Input and output

- An input file named `-`, or none, is the standard input.  Tools that take several files
  (`icgrep`, `wcount`) accept `-` among them.
- The results go to the standard output, or to a file with `--output=<file>`.  The file is
  written under a temporary name and put in place only when the tool succeeds, so a failed
  run leaves an existing file as it was (`/dev/null` and other files that are not regular
  are written in place).
- Messages (errors, warnings, timings, traces) go to the standard error.  An input that cannot
  be read is reported as `tool: file: reason`, with a nonzero exit status.
- `icgrep` colors its output (`--colors=auto`, the default) only on a terminal, and not when
  `NO_COLOR` is set or `TERM=dumb`; `--colors=always` and `--colors=never` override this.
- `--mmap` maps input files into memory instead of reading them.
- A tool compiles its kernels when it starts, so an input from a pipe or a terminal is read
  by a separate thread meanwhile (at most 64 MiB ahead), and `icgrep` asks the system to read
  its files into the cache (the first 256 MB); `-read-ahead=false` turns this off.  `icgrep -q`
  does not read the standard input ahead, as it may stop before needing it.

## The object cache

Parabix tools compile their kernels at run time.  The compiled kernels are cached, so that
later runs start quickly: in `~/.parabix/objcache` of the user running a tool (created when
first needed), or in `$PARABIX_OBJECT_CACHE_DIR` if that is set.  `-object-cache-dir=<dir>`
uses another directory for one run, `-enable-object-cache=0` turns the cache off, and
`-trace-object-cache` reports what is read and written.  A background process
(`cachejanitord`) removes the entries not used for a week, by their modification times.  A
tool updates the times of an entry it uses only if they are an hour old or more
(`-object-cache-touch-threshold=<seconds>`; 0 updates them on every use).

A cached kernel is two files: `parabix-host-<hash>_<kernel name>_..._<source tag>.kernel`,
and its object code, `parabix-host-<hash>_obj-<hash>.o`. The first hash is of the processor
and its features, with any changes to them by `-cpu-features`, so that machines sharing a cache directory each have their own entries, and
never run code made for another. The object is named by a hash of the kernel's unoptimized IR (and of all else that
shapes the code made of it: the compiler's own source, the processor, the passes).  When a
library is rebuilt from changed source, its kernels have new tags, but the IR of most is as
it was: it is generated again, and the object then found by its hash rather than compiled.

An object is kept at the highest optimization levels asked for so far
(`-optimization-level`, `-backend-optimization-level`): a run at higher levels replaces it,
for all the `.kernel` files that name it, and a run at lower levels uses it as it is.

`-object-cache-salt=<string>` gives a run cache entries of its own, so that an
experimental build or setting neither reuses nor overwrites the normal ones.  A
system-wide cache, shared by the users of an installation, is described in
[install.md](install.md).
