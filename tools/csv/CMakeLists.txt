#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: csv

parabix_add_executable(
NAME
    csv2json
SRC
    csv2json.cpp
DEPS
    csv
    jsonlib
    pablo.compiler
    grep
    kernel.basis
    kernel.bitwise
    kernel.io
    kernel.pipeline
    kernel.re
    kernel.streamutils
    kernel.unicode
    kernel.util
    toolchain
)

parabix_add_executable(
NAME
    cutcsv
SRC
    cutcsv.cpp
DEPS
    csv
    kernel.basis
    kernel.io
    kernel.pipeline
    kernel.scan
    kernel.streamutils
    kernel.unicode
    toolchain
)

parabix_add_executable(
NAME
    grepcsv
SRC
    grepcsv.cpp
DEPS
    csv
    pablo.compiler
    grep
    kernel.basis
    kernel.io
    kernel.pipeline
    kernel.re
    kernel.streamutils
    kernel.util
    toolchain
)


parabix_add_executable(
NAME
    check_csv
SRC
    check_csv.cpp
DEPS
    csv
    pablo.compiler
    grep
    kernel.basis
    kernel.io
    kernel.pipeline
    kernel.re
    kernel.scan
    kernel.streamutils
    kernel.unicode
    kernel.util
    toolchain
)
