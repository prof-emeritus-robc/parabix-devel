#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: kernel.unicode.names
#
# Name-Any: the escapes \N{name} of a UTF-8 text replaced by the characters
# named.  Split out of kernel.unicode because it finds the escapes with the
# regular expression engine (kernel.re, which depends on kernel.unicode).

parabix_add_module(
NAME
    kernel.unicode.names
SRC
    name_any.cpp
DEPS
    kernel.re
    kernel.unicode
    unicode.algo
# kernel.re and kernel.unicode are used to build pipelines from their kernels;
# these are the modules the Name-Any kernels' generation uses.
CODEGEN_DEPS
    re.adt
    re.cc
    re.parse
    pablo.compiler
    pablo.bixnum
    unicode.algo
)
