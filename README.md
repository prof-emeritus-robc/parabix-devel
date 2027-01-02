# Parabix

[![CI](https://github.com/prof-emeritus-robc/parabix-devel/actions/workflows/ci.yml/badge.svg)](https://github.com/prof-emeritus-robc/parabix-devel/actions/workflows/ci.yml)
[![License: OSL-3.0](https://img.shields.io/badge/license-OSL--3.0-blue.svg)](LICENSE)
[![Release](https://img.shields.io/github/v/release/prof-emeritus-robc/parabix-devel)](https://github.com/prof-emeritus-robc/parabix-devel/releases/latest)

Parabix is a framework for high-performance streaming text processing.  It transposes
text into *parallel bit streams*, one bit per input character, processes them with SIMD
instructions over several threads, and compiles each program into machine code with LLVM
when it runs.  Its tools include `icgrep`, a fast Unicode regular expression search using
PXRE, the Parabix regular expressions ([doc/pxre.md](doc/pxre.md)), and
`xlit`, which applies the Unicode CLDR transforms with results that agree with ICU's,
usually many times faster.

## Tools

| Group | Tools | Documentation |
|---|---|---|
| Regular expression search | `icgrep` | [README-icgrep.md](README-icgrep.md) |
| CLDR transforms | `xlit` | [README-xlit.md](README-xlit.md) |
| CSV | `cutcsv`, `grepcsv`, `csv2json`, `check_csv` | [README-csv.md](README-csv.md) |
| Transcoding and normalization | `u8u16`, `u32u8`, `u32u16`, `x8u16`, `gb18030`, `nfc`, `nfd`, `nfkd` | [README-transcoding.md](README-transcoding.md) |
| Utilities | `wcount`, `hexlines` | [README-utilities.md](README-utilities.md) |
| Research and experimental | `research/tools` | [doc/research_tools.md](doc/research_tools.md) |

All the documentation is listed in [doc/README.md](doc/README.md).

## Installing

### Ubuntu 24.04: packages

Each [release](https://github.com/prof-emeritus-robc/parabix-devel/releases/latest) has
DEB packages for Ubuntu 24.04, for `amd64` and `arm64`:

```
curl -LO https://github.com/prof-emeritus-robc/parabix-devel/releases/download/v0.9.0/parabix_0.9.0_ubuntu24.04_amd64.deb
sudo apt install ./parabix_0.9.0_ubuntu24.04_amd64.deb
```

The package installs the tools in `/usr/local/bin` for all users, with their LLVM 18
libraries as dependencies, and compiles the tools' kernels into a system-wide cache
(`/var/cache/parabix`) as it is installed.  `sudo apt remove parabix` uninstalls it, cache
included.

### macOS: Homebrew

```
brew install prof-emeritus-robc/parabix/parabix
```

Homebrew builds the tools from source, with its own LLVM, and installs them for your own
use; their kernels are compiled when each tool first runs, and cached in
`~/.parabix/objcache`.  `brew uninstall parabix` removes them.

### Other systems: from source

Install the dependencies (a C++17 compiler, CMake ≥ 3.14, Boost ≥ 1.61 (headers only),
LLVM 18 to 23):

| System | Command | `LLVM` |
|---|---|---|
| macOS (Homebrew) | `brew install cmake llvm boost` | `$(brew --prefix llvm)` |
| Debian, Ubuntu | `sudo apt install cmake g++ llvm-18-dev libpolly-18-dev libboost-dev zlib1g-dev libzstd-dev` | `/usr/lib/llvm-18` |
| FreeBSD | `pkg install cmake llvm18 boost-libs python3` | `/usr/local/llvm18` |

Then build and install one tool, here `xlit`, under `~/.local` (put `~/.local/bin` on
your `PATH`):

```
git clone https://github.com/prof-emeritus-robc/parabix-devel.git
mkdir parabix-devel/build && cd parabix-devel/build
cmake -DCMAKE_BUILD_TYPE=Release -DARTIFACT_MODE=Single -DPARABIX_BUILD_TESTS=OFF -DLLVM_PATH=<LLVM> .. && make -j8 install-xlit
```

`make install-<tool>` builds only what that tool needs: from a clean tree, `xlit` takes
about 3 minutes on an 8-core Apple M3 (172 s for `make -j8 xlit`, 2026-12-09).  `make -j8
install-tools` builds and installs the default set of tools ([doc/install.md](doc/install.md) lists the sets).  The first run of a tool compiles its
kernels, which takes some seconds; they are cached for later runs.

[doc/install.md](doc/install.md) covers installing for all users, the system-wide object
cache and binary packages; [doc/using-the-tools.md](doc/using-the-tools.md) the input and
output conventions of the tools and the object cache.

## Contributing and development

A development build makes a shared library of each module and runs the tools where they
are built (in `build/bin`); it is not meant to be installed:

```
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release -DLLVM_PATH=<LLVM> ..
make -j8              # or make -j8 <tool>
make check            # builds everything and runs the core tests affected by what changed
                      # since they passed (needs Python 3; doc/coverage.md has the other levels)
```

`-DPARABIX_BUILD_TESTS=OFF` leaves out the kernel and unit test programs.  Linux, the
BSDs and macOS are supported.  The design documents (the regular expression engine,
normalization, xlit) are listed in [doc/README.md](doc/README.md).

## Papers

[Bitwise Data Parallelism with LLVM: The ICgrep Case Study](https://link.springer.com/chapter/10.1007%2F978-3-319-27122-4_26). Robert D. Cameron, Nigel Medforth, Dan Lin, Dale Denis, William N. Sumner. ICA3PP (2) 2015: 373-387

[Bitwise data parallelism in regular expression matching](https://dl.acm.org/doi/10.1145/2628071.2628079). Robert D. Cameron, Thomas C. Shermer, Arrvindh Shriraman, Kenneth S. Herdy, Dan Lin, Benjamin R. Hull, Meng Lin. PACT 2014: 139-150

[icXML: Accelerating a Commercial XML Parser Using SIMD and Multicore Technologies](http://www.balisage.net/Proceedings/vol10/html/Cameron01/BalisageVol10-Cameron01.html). Presented at Balisage: The Markup Conference 2013, Montréal, Canada, August 6 - 9, 2013.

[Parabix: Boosting the Efficiency of Text Processing on Commodity Processors](http://www.cs.sfu.ca/~ashriram/publications/2012_HPCA_Parabix.pdf), 18th International Symposium on High Performance Computer Architecture in New Orleans, Louisiana, February 2012

[Parallel Scanning with Bitstream Addition: An XML Case Study](http://parabix.costar.sfu.ca/export/901/docs/EuroPar2011/europar-cameron.pdf), Euro-Par 2011 Conference, Bordeaux, France, September 2011.

[Parallel Bit Stream Technology as a Foundation for XML Parsing Performance](http://www.balisage.net/Proceedings/vol4/html/Cameron01/BalisageVol4-Cameron01.html), 2009 International Symposium on Processing XML Efficiently: Overcoming Limits on Space, Time, or Bandwidth, Montreal, Canada, August 2009.

[Architectural Support for SIMD Text Processing with Parallel Bit Streams: The Inductive Doubling Principle](http://parabix.costar.sfu.ca/export/901/docs/ASPLOS09/asplos094-cameron.pdf), Fourteenth International Conference on Architectural Support for Programming Languages and Operating Systems (ASPLOS '09), Washington, DC, March 2009.

## License
Parabix is governed by the Open Software License 3.0, in [LICENSE](LICENSE).
LLVM files are governed by the LLVM Release License, in [LLVM-LICENSE.txt](LLVM-LICENSE.txt).
The CLDR data in [third_party/cldr](third_party/cldr) (the transforms used by `xlit`, and their
test data) is from the [Unicode CLDR project](https://cldr.unicode.org), under the Unicode
License v3, in [third_party/cldr/LICENSE](third_party/cldr/LICENSE); it is installed with the
tools, its license as `share/doc/parabix/CLDR-LICENSE`.
