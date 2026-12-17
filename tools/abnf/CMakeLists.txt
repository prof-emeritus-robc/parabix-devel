#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: abnf

parabix_add_executable(
NAME
    abnf_re
SRC
    abnf_re.cpp
DEPS
    re.abnf
    re.parse
    re.printer
    re.transforms
    re.unicode
    toolchain
)
