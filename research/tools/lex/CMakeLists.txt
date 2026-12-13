#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: lex
# The tokenizer uses ICU's word boundaries (BreakIterator): ICU's uc (common)
# and i18n libraries.  Only this research tool needs ICU; without it, the
# tokenizer is not configured.  Homebrew's icu4c is keg-only, so it is found
# through brew.
if(APPLE AND NOT ICU_ROOT)
    execute_process(COMMAND brew --prefix icu4c
        OUTPUT_VARIABLE BREW_ICU_ROOT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(BREW_ICU_ROOT)
        set(ICU_ROOT "${BREW_ICU_ROOT}")
    endif()
endif()
find_package(ICU COMPONENTS uc i18n)
if(NOT ICU_FOUND)
    message(STATUS "ICU not found: the research tool tokenizer is not configured")
    return()
endif()

parabix_add_executable(
NAME
    tokenizer
SRC
    tokenizer.cpp
    normalize.cpp
    pretokenizer.cpp
    ICU_Boundaries.cpp
    bpe.cpp
DEPS
    kernel.re
    pablo.compiler
    kernel.basis
    kernel.io
    kernel.unicode
    kernel.unicode.normalization
    kernel.pipeline
    kernel.streamutils
    kernel.scan
    kernel.bitwise
    toolchain
    re.cc
    re.parse
)

target_link_libraries(tokenizer PRIVATE ICU::uc ICU::i18n)
target_include_directories(tokenizer PRIVATE ${ICU_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/third_party)