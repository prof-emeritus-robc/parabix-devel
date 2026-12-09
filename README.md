# Parabix
> Parabix technology is a high-performance programming framework for streaming text processing applications, leveraging both SIMD and multicore parallel processing features.

### Documentation
For more information about Parabix, please check our [documentation](https://github.com/prof-emeritus-robc/parabix-devel/tree/master/doc).

### Tools
Parabix includes a set of built-in [tools](https://github.com/prof-emeritus-robc/parabix-devel/tree/master/tools), such as [`icgrep`](README-icgrep.md), which is a very fast regular expression search program.
Experimental programs (approximate matching, JSON and XML validation, a BPE tokenizer, text
compression, audio processing) are in `research/tools`; they are built only on request, as
described in [doc/research_tools.md](doc/research_tools.md).

The tools follow the usual conventions for input and output:

- An input file named `-`, or none, is the standard input.  Tools that take several files
  (`icgrep`, `wc`, `base64`) accept `-` among them.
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

### Requirements

To build Parabix, you need a development environment that meets a few requirements.

-  Standard C++ development tools including git, C++, etc.
-  A modern C++ compiler supporting at least C++17.
-  The [`cmake`](https://cmake.org/download/) build system version 3.12 or better (3.14 or better to install).
-  [`Boost`](https://www.boost.org/users/download/) libraries version `1.61` or better (Ubuntu `libboost-all-dev`).
-  [`LLVM`](https://releases.llvm.org/download.html) version `17` or later (built in Release mode).
-  [`ICU`](https://icu.unicode.org/) (Ubuntu `libicu-dev`, Homebrew `icu4c`): required by the `tokenizer` research tool, and used by `xlit` if found.
-  Python 3, to run the test suite.

Linux, the BSDs and macOS are supported.

### Building for development

- Clone parabix-devel from the repository:
  `git clone https://github.com/prof-emeritus-robc/parabix-devel.git`
- Create a build directory and the makefiles:
  ```
  cd parabix-devel
  mkdir build
  cd build
  cmake -DCMAKE_BUILD_TYPE=Release ..
  ```
  If you have built or installed LLVM somewhere CMake does not search, give its location:
  `cmake -DCMAKE_PREFIX_PATH=/path/to/llvm -DCMAKE_BUILD_TYPE=Release ..` (or `-DLLVM_PATH=/path/to/llvm`).
- `make -j8` builds everything; `make -j8 icgrep` builds just one tool (and the libraries it needs).
- `make check` builds everything and runs the test suite.  `-DPARABIX_BUILD_TESTS=OFF` leaves
  the kernel and unit test programs out of the build.

The tools are then in `build/bin`.  A development build makes a shared library of each
framework module (in `build/lib`), which the tools in `build/bin` use where they are: it is
not meant to be installed (see below).

### Object cache

Parabix tools compile their kernels at run time.  The compiled kernels are cached, so that
later runs start quickly: in `~/.parabix/objcache` of the user running a tool (created when
first needed), or in `$PARABIX_OBJECT_CACHE_DIR` if that is set.  `-object-cache-dir=<dir>`
uses another directory for one run, `-enable-object-cache=0` turns the cache off, and
`-trace-object-cache` reports what is read and written.  A background process
(`cachejanitord`) removes the entries not used for a week, by their modification times.  A
tool updates the times of an entry it uses only if they are an hour old or more
(`-object-cache-touch-threshold=<seconds>`; 0 updates them on every use).

### Installing

Installations are made from a build configured with `-DARTIFACT_MODE=Single`, which puts
the whole framework in one shared library, `libparabix`:

```
mkdir build-install
cd build-install
cmake -DCMAKE_BUILD_TYPE=Release -DARTIFACT_MODE=Single -DPARABIX_BUILD_TESTS=OFF ..
make -j8 install-tools
```

By default this installs the tools for your own use, under `~/.local` (make sure that
`~/.local/bin` is on your `PATH`).  The configuration options:

| Option | Values |
|---|---|
| `PARABIX_INSTALL_SCOPE` | `User` (default prefix `~/.local`), or `System` for all users (default prefix `/usr/local`) |
| `CMAKE_INSTALL_PREFIX` | Another installation prefix |
| `PARABIX_INSTALL_TOOLS` | The tools to install: `default`, `dev`, `all` (both), and tool names, e.g. `"default;xch"` |

The tool sets:

- `default`: `icgrep`, `wc`, `base64`, `csvcut`, `csvgrep`, `csv2json`, `xlit`, `hexlines`,
  the transcoders `gb18030`, `u32u16`, `u32u8`, `u8u16`, `x8u16`, and the Unicode normalizers
  `nfc`, `nfd`, `nfkd`.
- `dev`: developer tools (`ldml_trules`, `xch`).

The tools are installed under their own names, except `wc` and `base64`, which are installed
as `pwc` and `pbase64` so as not to hide the system commands.  `make install-<tool>` and
`make uninstall-<tool>` use the tool's own name (`make install-wc`).
- The research tools and the IDISA test tools are not installed (see
  [doc/research_tools.md](doc/research_tools.md)).

The make targets:

| Target | Effect |
|---|---|
| `make install-tools` | Builds and installs the tools of `PARABIX_INSTALL_TOOLS` |
| `make install-<tool>` | Builds and installs one tool, of any set |
| `make install` | Builds everything, and installs the tools of `PARABIX_INSTALL_TOOLS` |
| `make installcheck` | Runs the test suite on the installed tools (the tests of tools that are installed) |
| `make uninstall-<tool>` | Uninstalls one tool; the library goes with the last tool |
| `make uninstall` | Uninstalls everything |

`DESTDIR=<dir>` stages any installation in another directory.  Uninstalling does not need
the build directory: `cmake [-DTOOL=<tool>] -P <prefix>/share/parabix/uninstall.cmake`.

The installed files:

| Path (below the prefix) | Contents |
|---|---|
| `bin/<tool>`, `bin/pwc`, `bin/pbase64` | The tools |
| `lib/libparabix.so.0.9` (`libparabix.0.9.dylib` on macOS) | The Parabix library |
| `libexec/parabix/cachejanitord` | The object cache cleanup process |
| `libexec/parabix/bin/` | Links `wc` and `base64` to `pwc` and `pbase64`, for those who put this directory on their `PATH` |
| `share/parabix/` | Pablo sources, the records of the installed files, and the uninstall script |
| `share/parabix/cldr/` | The CLDR transforms `xlit` applies (`common/transforms`, with CLDR's `LICENSE` and `UPSTREAM.md`) |
| `share/doc/parabix/` | READMEs and licenses (`CLDR-LICENSE` for the CLDR data) |

An installation can be moved: the tools find the library and their other files relative to
their own location.  Boost is linked into `libparabix`, so the tools do not depend on the
Boost libraries of the machine that built them.  The static Boost libraries need some
libraries of their own when linked: the development packages of bzip2, xz (lzma) and zstd
(Debian and Ubuntu `libbz2-dev liblzma-dev libzstd-dev`, Fedora `bzip2-devel xz-devel
libzstd-devel`; Homebrew's Boost also needs `icu4c`).  Without them, configure with
`-DPARABIX_STATIC_BOOST=OFF` to link Boost dynamically instead (the installed tools then use
the Boost libraries of the machine).  Static libraries can be part of `libparabix` only if they
were compiled to be position-independent (`-fPIC`), which the x86-64 Boost packages of Debian
and Ubuntu are not: configuring checks this, and links Boost dynamically when they are not.

### Installing for all users

```
cmake -DCMAKE_BUILD_TYPE=Release -DARTIFACT_MODE=Single -DPARABIX_BUILD_TESTS=OFF \
      -DPARABIX_INSTALL_SCOPE=System ..
make -j8
sudo make install-tools
```

A system installation also has a system-wide object cache: `/var/cache/parabix`
(`/Library/Caches/parabix` on macOS), or `-DPARABIX_SYSTEM_OBJECT_CACHE_DIR=<dir>`
(`none` for no system-wide cache).  Installing fills it by running each installed tool once
(`share/parabix/prewarm.sh`), with the kernels that do not depend on what a run asks for.
The tools read it after the user's own cache and never write to it; what neither cache has
is compiled into the user's cache.  The system-wide cache is used only if it belongs to root
(or to the user running the tool) and no one else can write to it.  Uninstalling removes it.

Kernels are compiled for the processor of the machine compiling them, so the system-wide
cache is not filled by staged installations (`DESTDIR`, or packages); run
`sudo sh <prefix>/share/parabix/prewarm.sh` on the machine where the tools are installed.

### Packages

CPack makes binary packages for installing for all users, from a build configured as above
(with `-DPARABIX_INSTALL_SCOPE=System`):

```
make -j8
cpack                # TGZ, and DEB and RPM where dpkg-deb and rpmbuild are available
cpack -G DEB         # one kind
```

The DEB and RPM packages install at the configured prefix, fill the system-wide object cache
when installed, and empty it when removed.  Set the maintainer named in them with
`-DPARABIX_PACKAGE_MAINTAINER="Name <address>"`.  A TGZ package is unpacked at the prefix it
was configured for, after which the cache is filled by hand:

```
sudo tar xzf parabix-0.9.0-<system>.tar.gz -C <prefix> --strip-components=1
sudo sh <prefix>/share/parabix/prewarm.sh
```

### Papers

[Bitwise Data Parallelism with LLVM: The ICgrep Case Study](https://link.springer.com/chapter/10.1007%2F978-3-319-27122-4_26). Robert D. Cameron, Nigel Medforth, Dan Lin, Dale Denis, William N. Sumner. ICA3PP (2) 2015: 373-387

[Bitwise data parallelism in regular expression matching](https://dl.acm.org/doi/10.1145/2628071.2628079). Robert D. Cameron, Thomas C. Shermer, Arrvindh Shriraman, Kenneth S. Herdy, Dan Lin, Benjamin R. Hull, Meng Lin. PACT 2014: 139-150

[icXML: Accelerating a Commercial XML Parser Using SIMD and Multicore Technologies](http://www.balisage.net/Proceedings/vol10/html/Cameron01/BalisageVol10-Cameron01.html). Presented at Balisage: The Markup Conference 2013, Montréal, Canada, August 6 - 9, 2013.

[Parabix: Boosting the Efficiency of Text Processing on Commodity Processors](http://www.cs.sfu.ca/~ashriram/publications/2012_HPCA_Parabix.pdf), 18th International Symposium on High Performance Computer Architecture in New Orleans, Louisiana, February 2012

[Parallel Scanning with Bitstream Addition: An XML Case Study](http://parabix.costar.sfu.ca/export/901/docs/EuroPar2011/europar-cameron.pdf), Euro-Par 2011 Conference, Bordeaux, France, September 2011.

[Parallel Bit Stream Technology as a Foundation for XML Parsing Performance](http://www.balisage.net/Proceedings/vol4/html/Cameron01/BalisageVol4-Cameron01.html), 2009 International Symposium on Processing XML Efficiently: Overcoming Limits on Space, Time, or Bandwidth, Montreal, Canada, August 2009.

[Architectural Support for SIMD Text Processing with Parallel Bit Streams: The Inductive Doubling Principle](http://parabix.costar.sfu.ca/export/901/docs/ASPLOS09/asplos094-cameron.pdf), Fourteenth International Conference on Architectural Support for Programming Languages and Operating Systems (ASPLOS '09), Washington, DC, March 2009.

### License
Parabix is governed by the Open Software License 3.0, in [LICENSE](LICENSE).
LLVM files are governed by the LLVM Release License, in [LLVM-LICENSE.txt](LLVM-LICENSE.txt).
The CLDR data in [third_party/cldr](third_party/cldr) (the transforms used by `xlit`, and their
test data) is from the [Unicode CLDR project](https://cldr.unicode.org), under the Unicode
License v3, in [third_party/cldr/LICENSE](third_party/cldr/LICENSE); it is installed with the
tools, its license as `share/doc/parabix/CLDR-LICENSE`.
