/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

namespace re {

class RE;

//  Eliminate atomic groups (?>...), restating each with negative lookaheads (and
//  possessive repetitions, for resolvePossessiveQuantifiers).  As in PCRE, a
//  group matches the first way in the order of its alternatives and of its
//  greedy or lazy repetitions, and gives no other way back to what follows it.
//  The groups within the bodies of groups and of lookarounds are included.
RE * resolveAtomicGroups(RE * re);

//  e, matching only the first way in which it can be followed by K, as e does in
//  (?>e K): what an atomic group with the body e K would match before K.
RE * firstWayBefore(RE * e, RE * K);

}
