#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: kernel.unicode.thai
#
# Thai word breaks by bitstreams: ICU's Any-BreakInternal as Thai-Latin
# applies it (doc/thai-break-plan.md), with the Thai word list of
# third_party/icu.

parabix_add_module(
NAME
    kernel.unicode.thai
SRC
    thai_break.cpp
DEPS
    kernel.pipeline
    kernel.streamutils
    kernel.unicode
    unicode.data
CODEGEN_DEPS
    pablo.compiler
    re.adt
    unicode.data
)

#  The ICU data of the source tree (third_party/icu): the default location of
#  the Thai word list.
target_compile_definitions(kernel.unicode.thai PRIVATE
    PARABIX_SOURCE_ICU_DIR="${PROJECT_SOURCE_DIR}/third_party/icu")
