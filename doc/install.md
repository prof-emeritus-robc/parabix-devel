# Installing Parabix

The [README](../README.md) gives the dependencies and the shortest way to install one
tool.  This page has the other ways: the tool sets, installing for all users with a
system-wide object cache, and binary packages.

## Installing for your own use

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
  [doc/research_tools.md](research_tools.md)).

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

## Installing for all users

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

## Packages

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
