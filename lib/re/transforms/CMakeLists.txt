#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: re.transforms

parabix_add_module(
NAME
    re.transforms
SRC
    inline_grammar_rules.cpp
    name_intro.cpp
    name_lookaheads.cpp
    re_minimizer.cpp
    re_multiplex.cpp
    re_reverse.cpp
    re_simplifier.cpp
    re_star_normal.cpp
    re_memoizing_transformer.cpp
    re_transformer.cpp
    reference_transform.cpp
    relax_lookaheads.cpp
    remove_nullable.cpp
    resolve_atomic.cpp
    resolve_diffs.cpp
    resolve_possessive.cpp
    resolve_ranges.cpp
    to_utf8.cpp
    expand_permutes.cpp
    variable_alt_promotion.cpp
    assertion_transformations.cpp
    capture_removal.cpp
DEPS
    re.analysis
    re.printer
    unicode.utf
    unicode.data
)
