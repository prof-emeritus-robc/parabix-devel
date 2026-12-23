/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <testing/testing.h>
#include <kernel/scan/region_rearrangement.h>
#include <kernel/pipeline/program_builder.h>
#include <stdexcept>
#include <string>
#include <vector>

using namespace kernel;
using namespace testing;

//  A rearrangement case, as a sequence of parts of the text: regions and the
//  text outside them.  Adjacent regions share a position (the follow of one is
//  the start of the next); an empty region follows text outside the regions (or
//  starts the text); a region at the end of the text has no follow (it ends at
//  the end of the input).  The expected output, and that in place, are computed
//  as specified for RegionRearrangementKernel.
struct Part {
    std::string text;
    bool region;
};

struct Rearrangement {
    std::string text, starts, follows, expected, inPlace;
    Rearrangement(const unsigned N, const std::vector<unsigned> & V, const std::vector<Part> & parts) {
        std::vector<std::string> regions;
        bool after = false;                 // just after a region
        for (const Part & p : parts) {
            if (p.region) {
                if (after && p.text.empty()) throw std::logic_error("an empty region after a region");
                regions.push_back(p.text);
            }
            const size_t at = text.size();
            text += p.text;
            starts.resize(text.size() + 1, '.');
            follows.resize(text.size() + 1, '.');
            if (p.region) {
                starts[at] = '1';
                follows[text.size()] = '1';
            }
            after = p.region;
        }
        //  (A follow at the end of the text is past the input.)
        starts.resize(text.size());
        follows.resize(text.size());
        for (size_t r = 0; r < regions.size(); r += N) {
            for (const unsigned v : V) {
                if (r + v - 1 < regions.size()) expected += regions[r + v - 1];
            }
        }
        //  In place: the text before a record as it is, then the record's regions
        //  in the order of V, then the text between them.
        std::vector<std::string> record;
        std::string between;
        auto write = [&]() {
            for (const unsigned v : V) {
                if (v - 1 < record.size()) inPlace += record[v - 1];
            }
            inPlace += between;
            record.clear();
            between.clear();
        };
        for (const Part & p : parts) {
            if (p.region) {
                record.push_back(p.text);
                if (record.size() == N) write();
            } else if (record.empty()) {
                inPlace += p.text;
            } else {
                between += p.text;
            }
        }
        if (!record.empty()) write();
    }
};

static std::vector<Part> manyRecords(const unsigned n, const bool longRegions) {
    std::vector<Part> parts;
    for (unsigned r = 0; r < n; ++r) {
        parts.push_back({std::string((r * 17) % 83, '-'), false});
        parts.push_back({"a" + std::to_string(r), true});
        // (Adjacent to the first region in every third record.)
        if (r % 3 != 0) parts.push_back({std::string((r * 5) % 7, '.'), false});
        // (Nonempty, as it may follow a region.)
        const size_t len = (longRegions && (r % 7 == 3)) ? 100000 + r : 1 + (r * 13) % 71;
        parts.push_back({std::string(len, char('c' + (r % 20))), true});
        parts.push_back({std::string(r % 4, '+'), false});
        parts.push_back({"d" + std::to_string(r * r), true});
    }
    parts.push_back({"\n", false});
    return parts;
}

static const Rearrangement reorder(3, {3, 1, 2}, {{"<", false}, {"a", true}, {"bb", true}, {"-", false}, {"ccc", true},
                                                  {"><", false}, {"x", true}, {"y", true}, {"z", true}, {">\n", false}});
static const Rearrangement subset(2, {2}, {{"ab", true}, {"..", false}, {"cd", true}, {"ef", true}, {"gh", true},
                                           {"\n", false}});
static const Rearrangement emptyRegions(3, {2, 3, 1}, {{"", true}, {"-", false}, {"ab", true}, {"-", false}, {"", true},
                                                       {"-", false}, {"cd", true}, {"", false}});
static const Rearrangement unterminated(3, {3, 1, 2}, {{"<", false}, {"a", true}, {"b", true}, {"c", true},
                                                       {"><", false}, {"x", true}, {"-", false}, {"yy", true}});
static const Rearrangement missingRegions(3, {2, 1, 3}, {{"a", true}, {"b", true}, {"c", true}, {"-", false},
                                                         {"x", true}, {"--", false}});
static const Rearrangement boundaries(3, {3, 1, 2}, manyRecords(500, false));
static const Rearrangement longRegions(3, {2, 3, 1}, manyRecords(40, true));

#define REARRANGEMENT_INPUTS(R) \
auto R##_s_i = BinaryStream(R.starts.c_str()); \
auto R##_f_i = BinaryStream(R.follows.c_str()); \
auto R##_text_i = TextStream(R.text.c_str()); \
auto R##_e = TextStream(R.expected.c_str()); \
auto R##_ip = TextStream(R.inPlace.c_str());

REARRANGEMENT_INPUTS(reorder)
REARRANGEMENT_INPUTS(subset)
REARRANGEMENT_INPUTS(emptyRegions)
REARRANGEMENT_INPUTS(unterminated)
REARRANGEMENT_INPUTS(missingRegions)
REARRANGEMENT_INPUTS(boundaries)
REARRANGEMENT_INPUTS(longRegions)

#define REARRANGEMENT_CASE(name, R, N, ...) \
TEST_CASE(name, R##_s_i, R##_f_i, R##_text_i, R##_e) { \
    auto Result = P.CreateStreamSet(1, 8); \
    P.CreateKernelCall<RegionRearrangementKernel>(N, std::vector<unsigned>{__VA_ARGS__}, Input<0>(T), Input<1>(T), \
                                                  Input<2>(T), Result); \
    AssertEQ(P, Result, Input<3>(T)); \
}

REARRANGEMENT_CASE(region_reorder, reorder, 3, 3, 1, 2)
REARRANGEMENT_CASE(region_subset, subset, 2, 2)
REARRANGEMENT_CASE(region_empty, emptyRegions, 3, 2, 3, 1)
REARRANGEMENT_CASE(region_unterminated, unterminated, 3, 3, 1, 2)
REARRANGEMENT_CASE(region_missing, missingRegions, 3, 2, 1, 3)
//  Regions at varied offsets, across scan word, block and stride boundaries.
REARRANGEMENT_CASE(region_boundaries, boundaries, 3, 3, 1, 2)
//  Regions longer than a segment: their output is written in a later invocation than
//  most of their input, in the space the pipeline provides for held-back deferred input.
REARRANGEMENT_CASE(region_long, longRegions, 3, 2, 3, 1)

//  In place: the text outside the regions written too.
#define IN_PLACE_CASE(name, R, N, ...) \
TEST_CASE(name, R##_s_i, R##_f_i, R##_text_i, R##_ip) { \
    auto Result = P.CreateStreamSet(1, 8); \
    P.CreateKernelCall<RegionRearrangementKernel>(N, std::vector<unsigned>{__VA_ARGS__}, Input<0>(T), Input<1>(T), \
                                                  Input<2>(T), Result, true); \
    AssertEQ(P, Result, Input<3>(T)); \
}

IN_PLACE_CASE(in_place_reorder, reorder, 3, 3, 1, 2)
IN_PLACE_CASE(in_place_subset, subset, 2, 2)
IN_PLACE_CASE(in_place_empty, emptyRegions, 3, 2, 3, 1)
IN_PLACE_CASE(in_place_unterminated, unterminated, 3, 3, 1, 2)
IN_PLACE_CASE(in_place_missing, missingRegions, 3, 2, 1, 3)
IN_PLACE_CASE(in_place_boundaries, boundaries, 3, 3, 1, 2)
IN_PLACE_CASE(in_place_long, longRegions, 3, 2, 3, 1)

RUN_TESTS(
    CASE(region_reorder),
    CASE(region_subset),
    CASE(region_empty),
    CASE(region_unterminated),
    CASE(region_missing),
    CASE(region_boundaries),
    CASE(region_long),
    CASE(in_place_reorder),
    CASE(in_place_subset),
    CASE(in_place_empty),
    CASE(in_place_unterminated),
    CASE(in_place_missing),
    CASE(in_place_boundaries),
    CASE(in_place_long)
)
