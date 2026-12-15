// SPDX-License-Identifier: Apache-2.0
// Scatter Along: new strands grown along strands (and the nodes that know them: Clump, Merge,
// Propagate). The nodes after it that move strands are in test_strand_links.cpp, its incremental evaluation in test_incremental.cpp.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "groomlab/curve.h"
#include "groomlab/graph.h"
#include "groomlab/map_ref.h"
#include "groomlab/operators.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

constexpr float kPi = 3.14159265f;

// Straight parents standing on a plane a step apart, the k-th (k + 1) x `unit` long.
std::shared_ptr<StrandSet> parents(std::size_t count, float unit = 1.0f) {
    auto out = std::make_shared<StrandSet>();
    for (std::size_t s = 0; s < count; ++s) {
        std::vector<Vec3f> points;
        const float length = unit * static_cast<float>(s + 1);
        for (int i = 0; i <= 8; ++i) points.push_back({unit * static_cast<float>(s), length * static_cast<float>(i) / 8.0f, 0.0f});
        out->addStrand(100 + s, points, std::vector<float>(points.size(), 0.02f * unit));
    }
    return out;
}

std::unique_ptr<Operator> node(std::int64_t count = 20) {
    auto op = OperatorRegistry::instance().create(op::kScatterAlong);
    op->params().set("count", count);
    return op;
}

StrandsPtr run(const Operator& op, const std::vector<Value>& inputs, double maxPoints = 0.0) {
    EvalContext ctx;
    ctx.maxPoints = maxPoints;
    return valueAs<StrandsPtr>(op.evaluate(ctx, inputs));
}
StrandsPtr run(const Operator& op, const StrandsPtr& strands) { return run(op, std::vector<Value>{strands, Value{}}); }

float channel(const StrandSet& s, const char* name, std::size_t i) { return (*s.strandChannel(name))[i]; }
bool isParent(const StrandSet& s, std::size_t i) { return channel(s, "parentU", i) < 0.0f; }

// The places along the parents of the strands grown on them, sorted.
std::vector<float> places(const StrandSet& s) {
    std::vector<float> out;
    for (std::size_t i = 0; i < s.strandCount(); ++i) {
        if (!isParent(s, i)) out.push_back(channel(s, "parentU", i));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::set<StrandId> idsOf(const StrandSet& s) { return {s.ids().begin(), s.ids().end()}; }

TEST(ScatterAlong, GrowsStrandsOffTheirParents) {
    auto in = parents(3);
    in->addStrandChannel("tint", 0.0f)[2] = 0.7f;
    in->addStrandChannel("isShaft", 0.0f)[2] = 1.0f;     // what the parent is, not what grows on it
    in->addStrandChannel("braidId", -1.0f)[2] = 4.0f;
    std::vector<float>& heat = in->addPointChannel("heat", 0.0f);
    for (std::size_t i = 0; i < heat.size(); ++i) heat[i] = static_cast<float>(i % 9) / 8.0f;
    auto op = node(20);
    op->params().set("segments", std::int64_t{4});
    op->params().set("length", 0.5);
    op->params().set("lengthRandom", 0.0);
    op->params().set("angle", 60.0);
    op->params().set("angleRandom", 0.0);
    const StrandsPtr out = run(*op, in);
    std::string error;
    ASSERT_TRUE(out->validate(&error)) << error;
    ASSERT_EQ(out->strandCount(), 3u * 21u);
    EXPECT_EQ(idsOf(*out).size(), out->strandCount());
    std::size_t parent = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const Vec3f* p = out->strandPoints(s);
        if (s % 21 == 0) {  // each parent as it came, then its strands
            parent = s / 21;
            EXPECT_EQ(out->ids()[s], in->ids()[parent]);
            EXPECT_TRUE(isParent(*out, s));
            for (std::size_t i = 0; i < 9; ++i) EXPECT_EQ((p[i] - in->strandPoints(parent)[i]).length(), 0.0f);
            EXPECT_EQ(channel(*out, "isShaft", s), channel(*in, "isShaft", parent));
            continue;
        }
        ASSERT_EQ(out->strandPointCount(s), 5u);
        const float u = channel(*out, "parentU", s);
        EXPECT_EQ(channel(*out, "parentId", s), channel(*out, "parentId", parent * 21));
        EXPECT_NEAR(p[0].x, static_cast<float>(parent), 1e-5f);
        EXPECT_NEAR(p[0].y, u * static_cast<float>(parent + 1), 1e-4f);
        EXPECT_NEAR(arcLength(p, 5), 0.5f, 1e-4f);
        const Vec3f d = (p[4] - p[0]).normalized();
        EXPECT_NEAR(std::acos(std::clamp(d.y, -1.0f, 1.0f)), 60.0f * kPi / 180.0f, 1e-3f);
        EXPECT_EQ(channel(*out, "tint", s), channel(*in, "tint", parent));
        EXPECT_EQ(channel(*out, "isShaft", s), 0.0f);
        EXPECT_EQ(channel(*out, "braidId", s), -1.0f);
        EXPECT_NEAR((*out->pointChannel("heat"))[out->strandBegin(s)], u, 1e-4f);
        EXPECT_FLOAT_EQ(out->widths()[out->strandBegin(s)], 0.01f);             // half its parent's
        EXPECT_NEAR(out->widths()[out->strandBegin(s) + 4], 0.01f * 0.3f, 1e-6f);  // tapering to its tip
    }
    op->params().set("keepStrands", false);
    const StrandsPtr alone = run(*op, in);
    EXPECT_EQ(alone->strandCount(), 60u);
    for (std::size_t s = 0; s < 60; ++s) EXPECT_FALSE(isParent(*alone, s));
}

TEST(ScatterAlong, RaisingTheCountOnlyAddsStrands) {
    const auto in = parents(4);
    for (const double randomness : {0.0, 0.4, 1.0}) {
        auto few = node(12), many = node(31);
        for (auto* op : {few.get(), many.get()}) op->params().set("randomness", randomness);
        const StrandsPtr a = run(*few, in), b = run(*many, in);
        std::map<StrandId, std::size_t> at;
        for (std::size_t s = 0; s < b->strandCount(); ++s) at[b->ids()[s]] = s;
        for (std::size_t s = 0; s < a->strandCount(); ++s) {
            ASSERT_TRUE(at.count(a->ids()[s]));
            const std::size_t t = at[a->ids()[s]];
            ASSERT_EQ(a->strandPointCount(s), b->strandPointCount(t));
            for (std::size_t i = 0; i < a->strandPointCount(s); ++i) {
                EXPECT_EQ((a->strandPoints(s)[i] - b->strandPoints(t)[i]).length(), 0.0f);
            }
        }
    }
}

TEST(ScatterAlong, SpreadsEvenlyAtEveryRandomness) {
    const auto in = parents(1);
    auto op = node(200);
    op->params().set("randomness", 0.0);
    const std::vector<float> even = places(*run(*op, in));
    ASSERT_EQ(even.size(), 200u);
    for (std::size_t i = 1; i < even.size(); ++i) EXPECT_LT(even[i] - even[i - 1], 3.0f / 200.0f);  // no gap
    op->params().set("count", std::int64_t{8000});
    for (const double randomness : {0.3, 1.0}) {
        op->params().set("randomness", randomness);
        const std::vector<float> u = places(*run(*op, in));
        ASSERT_EQ(u.size(), 8000u);
        for (int tenth = 0; tenth < 10; ++tenth) {  // none piled up at the ends
            const auto n = std::count_if(u.begin(), u.end(), [&](float v) { return v >= 0.1f * tenth && v < 0.1f * (tenth + 1); });
            EXPECT_NEAR(static_cast<double>(n), 800.0, 120.0) << randomness << " tenth " << tenth;
        }
    }
}

TEST(ScatterAlong, GrowsWhereTheRangeAndTheProfileSay) {
    const auto in = parents(1);
    auto op = node(1000);
    op->params().set("tMin", 0.25);
    op->params().set("tMax", 0.75);
    for (const float u : places(*run(*op, in))) {
        EXPECT_GE(u, 0.25f);
        EXPECT_LE(u, 0.75f);
    }
    op->params().set("tMin", 0.0);
    op->params().set("tMax", 1.0);
    op->params().set("densityProfile", Ramp{{0.0f, 0.0f}, {1.0f, 1.0f}});
    const std::vector<float> u = places(*run(*op, in));
    ASSERT_EQ(u.size(), 1000u);  // the count stays: the profile says where
    const auto low = std::count_if(u.begin(), u.end(), [](float v) { return v < 0.5f; });
    EXPECT_GT(low, 100);
    EXPECT_LT(low, 400);
    // All at the tip: a tassel.
    op->params().set("tMin", 1.0);
    const std::vector<float> tips = places(*run(*op, in));
    ASSERT_EQ(tips.size(), 1000u);
    EXPECT_EQ(tips.front(), 1.0f);
    // A profile of nothing grows nothing; the parents stay.
    op->params().set("tMin", 0.0);
    op->params().set("densityProfile", Ramp::constant(0.0f));
    EXPECT_EQ(run(*op, in)->strandCount(), 1u);
}

TEST(ScatterAlong, CountsByLengthAndHoldsTheCountWithRest) {
    const auto in = parents(40);
    auto op = node();
    op->params().set("countBy", std::string("length"));
    op->params().set("density", 5.0);
    op->params().set("keepStrands", false);
    const StrandsPtr out = run(*op, in);
    std::map<float, int> counts;
    for (std::size_t s = 0; s < out->strandCount(); ++s) ++counts[channel(*out, "parentId", s)];
    ASSERT_EQ(counts.size(), 40u);
    EXPECT_NEAR(static_cast<double>(out->strandCount()), 5.0 * 40.0 * 41.0 / 2.0, 41.0);
    // Parents stretched by the motion: other counts, unless rest has them as they were.
    auto stretched = std::make_shared<StrandSet>(*in);
    for (Vec3f& p : stretched->mutablePositions()) p.y *= 1.3f;
    EXPECT_GT(run(*op, stretched)->strandCount(), out->strandCount());
    const StrandsPtr held = run(*op, {StrandsPtr(stretched), StrandsPtr(in)});
    EXPECT_EQ(held->ids(), out->ids());
    EXPECT_GT((held->positions()[0] - out->positions()[0]).length(), 0.0f);  // and they follow the parents
}

TEST(ScatterAlong, DensityReadsAMapPerParent) {
    auto in = parents(3);
    std::vector<float>& mask = in->addStrandChannel("mask", 0.0f);
    mask[1] = 1.0f;
    auto op = node();
    op->params().set("countBy", std::string("length"));
    MapRef map;
    map.source = MapRef::Source::Attribute;
    map.name = "mask";
    map.max = 50.0f;
    op->params().set("density", map);
    const StrandsPtr out = run(*op, in);
    std::map<float, int> counts;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        if (!isParent(*out, s)) ++counts[out->strandPoints(s)[0].x];
    }
    ASSERT_EQ(counts.size(), 1u);  // on the masked parent alone
    EXPECT_NEAR(counts.begin()->first, 1.0f, 1e-5f);
    EXPECT_NEAR(static_cast<double>(counts.begin()->second), 100.0, 1.0);
}

TEST(ScatterAlong, WidthsNoWidthNodeSetStayUnset) {
    // (Every width the 1 a Scatter leaves: hosts draw those hairs at a default of their own.)
    auto in = parents(2);
    for (float& w : in->mutableWidths()) w = 1.0f;
    ASSERT_FALSE(in->widthsSet());
    EXPECT_FALSE(run(*node(5), in)->widthsSet());
    EXPECT_TRUE(run(*node(5), parents(2))->widthsSet());
}

TEST(ScatterAlong, AmountSaysWhereTheyGrow) {
    auto in = parents(400);
    std::vector<float>& mask = in->addStrandChannel("mask", 0.0f);
    for (std::size_t s = 0; s < 400; ++s) mask[s] = s < 100 ? 0.0f : s < 200 ? 1.0f : 0.25f;
    auto op = node(10);
    const std::set<StrandId> all = idsOf(*run(*op, in));
    MapRef map;
    map.source = MapRef::Source::Attribute;
    map.name = "mask";
    op->params().set("amount", map);
    const StrandsPtr out = run(*op, in);
    std::vector<int> counts(400, 0);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        EXPECT_TRUE(all.count(out->ids()[s]));  // fewer of the same strands
        if (!isParent(*out, s)) ++counts[static_cast<std::size_t>(std::lround(out->strandPoints(s)[0].x))];
    }
    int quarter = 0;
    for (std::size_t s = 0; s < 400; ++s) {
        if (s < 200) EXPECT_EQ(counts[s], s < 100 ? 0 : 10);
        else quarter += counts[s];
    }
    EXPECT_NEAR(quarter, 500, 40);  // 2.5 each: 2 or 3
}

TEST(ScatterAlong, BendTurnsThemTowardTheTipAndKeepsTheirLength) {
    const auto in = parents(2);
    for (const double bend : {60.0, -60.0}) {
        auto op = node(10);
        op->params().set("segments", std::int64_t{30});
        op->params().set("angle", 70.0);
        op->params().set("angleRandom", 0.0);
        op->params().set("lengthRandom", 0.0);
        op->params().set("bend", bend);
        op->params().set("keepStrands", false);
        const StrandsPtr out = run(*op, in);
        ASSERT_EQ(out->strandCount(), 20u);
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const Vec3f* p = out->strandPoints(s);
            auto lean = [&](std::size_t i) { return std::acos(std::clamp((p[i + 1] - p[i]).normalized().y, -1.0f, 1.0f)) * 180.0f / kPi; };
            EXPECT_NEAR(lean(0), 70.0 - bend / 60.0, 0.1);  // (the first segment's middle)
            EXPECT_NEAR(lean(29), 70.0 - bend * 59.0 / 60.0, 0.1);
            EXPECT_NEAR(arcLength(p, 31), 0.5f, 1e-4f);
        }
    }
}

TEST(ScatterAlong, TheGroupLetsTheNextNodesShapeThemAlone) {
    auto in = parents(3);
    in->addStrandChannel("grown", 1.0f);  // (an earlier node's group of the same name)
    auto op = node(10);
    const StrandsPtr out = run(*op, in);
    for (std::size_t s = 0; s < out->strandCount(); ++s) EXPECT_EQ(channel(*out, "grown", s), isParent(*out, s) ? 0.0f : 1.0f);
    // In a graph: Noise whose affect reads the group moves the new strands and not the parents.
    Graph graph;
    const NodeId held = graph.addNode(op::kGuides), along = graph.addNode(op::kScatterAlong), noise = graph.addNode(op::kNoise);
    graph.connect(held, along, 0);
    graph.connect(along, noise, 0);
    graph.node(noise).params().set("amplitude", 0.2);
    MapRef map;
    map.source = MapRef::Source::Attribute;
    map.name = "grown";
    graph.node(noise).params().set("affect", map);
    auto guides = std::make_shared<GuideSet>();
    guides->add(5, {{0, 0, 0}, {0.1f, 1, 0}, {0, 2, 0}});
    guides->add(6, {{1, 0, 0}, {1.1f, 1, 0}, {1, 2, 0}});
    ExternalInputs external;
    external.set("guides", GuidesPtr(guides), 1);
    EvalContext ctx;
    ctx.externals = &external;
    const StrandsPtr before = graph.evaluateStrands(along, ctx), after = graph.evaluateStrands(noise, ctx);
    ASSERT_EQ(before->strandCount(), 22u);
    float most = 0.0f;
    for (std::size_t s = 0; s < before->strandCount(); ++s) {
        for (std::size_t i = 0; i < before->strandPointCount(s); ++i) {
            const float change = (after->strandPoints(s)[i] - before->strandPoints(s)[i]).length();
            if (isParent(*before, s)) EXPECT_EQ(change, 0.0f);
            else most = std::max(most, change);
        }
    }
    EXPECT_GT(most, 0.01f);
    // Named, or none; not a name that no node could read.
    op->params().set("group", std::string("twigs"));
    EXPECT_NE(run(*op, parents(1))->strandChannel("twigs"), nullptr);
    op->params().set("group", std::string());
    EXPECT_EQ(run(*op, parents(1))->strandChannel("grown"), nullptr);
    op->params().set("group", std::string("my twigs"));
    EXPECT_THROW(run(*op, parents(1)), GraphError);
}

TEST(ScatterAlong, ScalesWithTheScene) {
    const auto small = parents(5), large = parents(5, 100.0f);
    auto a = node(), b = node();
    for (auto* op : {a.get(), b.get()}) op->params().set("countBy", std::string("length"));
    a->params().set("density", 4.0);
    a->params().set("length", 0.3);
    b->params().set("density", 0.04);
    b->params().set("length", 30.0);
    const StrandsPtr one = run(*a, small), hundred = run(*b, large);
    ASSERT_EQ(one->ids(), hundred->ids());
    for (std::size_t i = 0; i < one->pointCount(); ++i) {
        EXPECT_LT((one->positions()[i] * 100.0f - hundred->positions()[i]).length(), 1e-2f);
    }
}

TEST(ScatterAlong, ThePointBudgetThinsTheNewStrandsOnly) {
    const auto in = parents(10);
    auto op = node(200);
    const StrandsPtr all = run(*op, in), some = run(*op, std::vector<Value>{StrandsPtr(in), Value{}}, 4000.0);
    EXPECT_LT(some->strandCount(), all->strandCount());
    EXPECT_GT(some->strandCount(), 200u);
    const std::set<StrandId> ids = idsOf(*all), kept = idsOf(*some);
    for (const StrandId id : kept) EXPECT_TRUE(ids.count(id));
    for (const StrandId id : in->ids()) EXPECT_TRUE(kept.count(id));
}

TEST(ScatterAlong, TakesGuidesAndOddParents) {
    auto guides = std::make_shared<GuideSet>();
    guides->add(5, {{0, 0, 0}, {0, 1, 0}, {0, 2, 0}});
    auto op = node(7);
    EXPECT_EQ(run(*op, std::vector<Value>{GuidesPtr(guides), Value{}})->strandCount(), 8u);
    auto odd = std::make_shared<StrandSet>();
    odd->addStrand(1, {{0, 0, 0}});                         // a point
    odd->addStrand(2, {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}});   // no length
    const StrandsPtr out = run(*op, odd);
    EXPECT_EQ(out->strandCount(), 2u);
    EXPECT_EQ(run(*op, std::make_shared<StrandSet>())->strandCount(), 0u);
    EXPECT_THROW(run(*op, std::vector<Value>{Value{}, Value{}}), GraphError);
}

TEST(ScatterAlong, ClumpGathersAlongEachParent) {
    const auto in = parents(4);
    auto op = node(60);
    op->params().set("rollRandom", 0.2);
    const StrandsPtr grown = run(*op, in);
    auto clump = OperatorRegistry::instance().create(op::kClump);
    clump->params().set("clumpBy", std::string("count"));
    clump->params().set("count", std::int64_t{16});
    const StrandsPtr out = run(*clump, {grown, Value{}});
    ASSERT_EQ(out->strandCount(), grown->strandCount());
    std::map<float, std::set<float>> parentsOf;  // each clump's parents
    std::size_t moved = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s);
        const float change = (out->strandPoints(s)[n - 1] - grown->strandPoints(s)[n - 1]).length();
        if (isParent(*out, s)) {
            EXPECT_EQ(change, 0.0f);  // the parents stay where their strands grow
            continue;
        }
        moved += change > 1e-4f ? 1 : 0;
        ASSERT_GE(channel(*out, "clumpId", s), 0.0f);
        parentsOf[channel(*out, "clumpId", s)].insert(channel(*out, "parentId", s));
    }
    EXPECT_GT(moved, 150u);
    EXPECT_GE(parentsOf.size(), 12u);  // several to a parent, not one at its root
    for (const auto& [id, of] : parentsOf) EXPECT_EQ(of.size(), 1u);
}

TEST(ScatterAlong, MergeKeepsTwoSetsOfParentsApart) {
    const auto in = parents(3);
    const StrandsPtr grown = run(*node(5), in);
    auto merge = OperatorRegistry::instance().create(op::kMerge);
    const StrandsPtr out = run(*merge, {grown, grown});
    std::set<float> numbers((*out->strandChannel("parentId")).begin(), (*out->strandChannel("parentId")).end());
    EXPECT_EQ(numbers.size(), 6u);
}

TEST(ScatterAlong, ASecondOneGrowsOnTheFirstOnesAlone) {
    auto twigs = node(4), leaves = node(3);
    twigs->params().set("group", std::string("twigs"));
    leaves->params().set("group", std::string("leaves"));
    leaves->params().set("seed", std::int64_t{1});
    MapRef map;
    map.source = MapRef::Source::Attribute;
    map.name = "twigs";
    leaves->params().set("amount", map);
    const StrandsPtr out = run(*leaves, run(*twigs, parents(2)));
    EXPECT_EQ(out->strandCount(), 2u * (1u + 4u * 4u));  // a branch, its twigs, three leaves on each twig
}

TEST(ScatterAlong, GrowsOnWhatItGrewAndUnderFeathers) {
    auto twigs = node(4), leaves = node(3);
    leaves->params().set("seed", std::int64_t{1});
    const StrandsPtr out = run(*leaves, run(*twigs, parents(2)));
    EXPECT_EQ(out->strandCount(), 2u * 5u * 4u);
    EXPECT_EQ(idsOf(*out).size(), out->strandCount());
    // Barbs on them are their feathers', not strands grown along: Clump keeps them to their vanes.
    auto propagate = OperatorRegistry::instance().create(op::kPropagate);
    const StrandsPtr feathers = run(*propagate, std::vector<Value>{run(*twigs, parents(2))});
    EXPECT_EQ(feathers->strandChannel("parentId"), nullptr);
    EXPECT_EQ(feathers->strandChannel("parentU"), nullptr);
}

}  // namespace
}  // namespace groomlab
