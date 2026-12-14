#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: wcount

parabix_add_executable(
NAME
    wcount
SRC
    wcount.cpp
DEPS
    fileselect
    kernel.basis
    kernel.io
    re.cc
)
