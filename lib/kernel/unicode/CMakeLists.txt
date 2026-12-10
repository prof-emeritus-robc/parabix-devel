#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: kernel.unicode

parabix_add_module(
NAME
    kernel.unicode
SRC
    charclasses.cpp
    divcode.cpp
    string_set.cpp
    char_replacement.cpp
    boundary_kernels.cpp
    UCD_property_kernel.cpp
    utf8gen.cpp
    utf8_decoder.cpp
    utf8_support.cpp
    utf16gen.cpp
    utf8_charmap.cpp
    utf8_wellformed.cpp
    naming.cpp
DEPS
    kernel.bitwise
    kernel.pipeline
    kernel.scan
    kernel.streamutils
    re.unicode
    unicode.algo
    pablo.compiler
    pablo.bixnum
# kernel.bitwise and kernel.streamutils are linked only to build pipelines from their kernels.
CODEGEN_DEPS
    re.unicode
    unicode.algo
    pablo.compiler
    pablo.bixnum
)
