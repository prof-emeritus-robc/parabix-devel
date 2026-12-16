#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: re.abnf

parabix_add_module(
NAME
    re.abnf
SRC
    abnf_analysis.cpp
    abnf_parser.cpp
DEPS
    re.adt
)
