#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: ldml

parabix_add_executable(
NAME
    ldml_trules
SRC
    ldml_trules.cpp
DEPS
    ldml.transforms
    re.analysis
    re.transforms
    re.unicode
)

parabix_add_executable(
NAME
    thai_break
SRC
    thai_break.cpp
DEPS
    kernel.basis
    kernel.io
    kernel.pipeline
    kernel.unicode.thai
    toolchain
)

parabix_add_executable(
NAME
    xlit
SRC
    xlit.cpp
    xlit_phases.cpp
DEPS
    ldml.transforms
    pablo.compiler
    pablo.bixnum
    kernel.basis
    kernel.bitwise
    kernel.io
    kernel.pipeline
    kernel.scan
    kernel.streamutils
    kernel.unicode
    kernel.unicode.normalization
    kernel.unicode.names
    kernel.unicode.thai
    kernel.util
    re.cc
    re.unicode
    kernel.re
    toolchain
)

# The version of xlit (xlit --version) is that of Parabix, project() in the
# top CMakeLists.txt, as are the library and the packages.
target_compile_definitions(xlit PRIVATE XLIT_VERSION="${PROJECT_VERSION}")

