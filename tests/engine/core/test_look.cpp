// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <array>
#include <functional>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#if GROOMLAB_HAS_TBB
#include <tbb/task_arena.h>
#endif

#include "groomlab/param_conditions.h"
#include "groomlab/strand_geometry.h"
#include "groomlab/braid_tubes.h"
#include "groomlab/brush.h"
#include "groomlab/cards.h"
#include "groomlab/curve.h"
#include "groomlab/export_view.h"
#include "groomlab/expression.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/hair_color.h"
#include "groomlab/map_ref.h"
#include "groomlab/graph_edit.h"
#include "groomlab/graph_io.h"
#include "groomlab/groom.h"
#include "groomlab/noise.h"
#include "groomlab/shared/groom_math.h"
#include "groomlab/operator_state.h"
#include "groomlab/operators.h"
#include "groomlab/point_index.h"
#include "groomlab/random.h"
#include "groomlab/sculpt.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

// A graph fed by a plane scalp; helpers add nodes and evaluate.
struct LookGraph {
    Graph g;
    ExternalInputs ext;
    NodeId scalp = 0, scatter = 0, output = 0;

    explicit LookGraph(double density = 400.0, int cells = 8) {
        ext.set("scalp", test::makePlane(cells), 1);
        scalp = g.addNode(op::kScalp);
        scatter = g.addNode(op::kScatter);
        g.node(scatter).params().set("density", density);
        output = g.addNode(op::kResample);  // unconnected: it only holds the strands' segments
        segments(15);
        g.connect(scalp, scatter, 0);
    }
    void segments(std::int64_t n) { g.node(output).params().set("segments", n); }
    NodeId add(const char* type, NodeId input) {
        const NodeId id = g.addNode(type);
        g.connect(input, id, 0);
        return id;
    }
    StrandsPtr eval(NodeId id) {
        EvalContext ctx;
        ctx.externals = &ext;
        return g.evaluateStrands(id, ctx);
    }
    Value evalValue(NodeId id) {
        EvalContext ctx;
        ctx.externals = &ext;
        return g.evaluate(id, ctx);
    }
};

// The centers a Clump without a centers input picked (its kept state, operator_state.h): a guide
// for each, the strand it is (its ID, root and points as they came in), in the order picked; none
// when it kept no choice by roots.
GuidesPtr ownCenters(LookGraph& lg, NodeId clump) {
    const StrandsPtr out = lg.eval(clump);
    NodeId source = 0;
    std::size_t output = 0;
    auto centers = std::make_shared<GuideSet>();
    if (!lg.g.inputSource(clump, 0, &source, &output)) return centers;
    const StrandsPtr in = lg.eval(source);
    ClumpState state;
    if (!clumpState(lg.g.node(clump), out, &state)) return centers;
    // Each center's ID (its strand's, or with its centers on the scalp its spot's), and its axis:
    // its strand, moved to its spot (ClumpState::offsets).
    std::vector<std::uint64_t> ids(state.chosen.size());
    for (std::size_t g = 0; g < ids.size(); ++g) ids[g] = in->ids()[state.chosen[g]];
    for (std::size_t c = 0; c < state.centerGuides.size() && c < state.centerIds.size(); ++c) {
        if (state.centerGuides[c] < ids.size()) ids[state.centerGuides[c]] = state.centerIds[c];
    }
    for (std::size_t g = 0; g < state.chosen.size(); ++g) {
        const std::size_t s = state.chosen[g];
        const Vec3f* pts = in->strandPoints(s);
        std::vector<Vec3f> axis(pts, pts + in->strandPointCount(s));
        if (g < state.offsets.size()) {
            for (Vec3f& p : axis) p = p + state.offsets[g];
        }
        centers->add(ids[g], std::move(axis)).root = in->roots()[s];
    }
    return centers;
}

// Each strand's center as the Clump `clump` made `out`: its index among the centers input's guides (its
// kept state; -1: none). The clumpId channel numbers the clumps from their centers' IDs instead.
std::vector<int> centerIndices(LookGraph& lg, NodeId clump, const StrandsPtr& out) {
    std::vector<int> c(out->strandCount(), -1);
    ClumpState state;
    if (!clumpState(lg.g.node(clump), out, &state)) return c;
    for (std::size_t s = 0; s < c.size(); ++s) {
        const std::uint32_t at = (*state.assigned)[s];
        if (at != kNoClumpCenter) c[s] = static_cast<int>(state.centerGuides[at]);
    }
    return c;
}

float maxDisplacement(const StrandSet& a, const StrandSet& b) {
    float m = 0.0f;
    for (std::size_t i = 0; i < a.pointCount(); ++i) m = std::max(m, (a.positions()[i] - b.positions()[i]).length());
    return m;
}

// ---------------------------------------------------------------------------

TEST(Ramp, EvaluatesAndRoundTripsThroughJson) {
    Ramp r{{0.0f, 0.0f}, {0.5f, 1.0f}, {1.0f, 0.5f}};
    EXPECT_FLOAT_EQ(r(-1.0f), 0.0f);
    EXPECT_FLOAT_EQ(r(0.25f), 0.625f);   // smooth (monotone cubic) through the keys
    EXPECT_FLOAT_EQ(r(0.75f), 0.8125f);
    EXPECT_FLOAT_EQ(r(0.5f), 1.0f);
    EXPECT_FLOAT_EQ(r(2.0f), 0.5f);
    // Flat at the peak, no overshoot anywhere, no kink: slopes match across the key.
    for (float t = 0.0f; t <= 1.0f; t += 0.01f) EXPECT_LE(r(t), 1.0f + 1e-6f);
    EXPECT_NEAR((r(0.5f) - r(0.49f)) / 0.01f, (r(0.51f) - r(0.5f)) / 0.01f, 0.2f);
    EXPECT_FLOAT_EQ(Ramp::linear(0.0f, 1.0f)(0.3f), 0.3f);  // two keys: a straight line
    r.straight = true;
    EXPECT_FLOAT_EQ(r(0.25f), 0.5f);
    EXPECT_FLOAT_EQ(r(0.75f), 0.75f);
    EXPECT_FLOAT_EQ(Ramp{}(0.3f), 1.0f);

    GraphDocument doc = loadGraphJson(R"({
        "nodes": [{"name": "c", "type": "Clump", "params": {"profile": [[1, 1], [0, 0.2]], "strength": 0.5}},
                  {"name": "o", "type": "Output"}],
        "connections": [{"from": "c", "to": "o", "input": "strands"}], "output": "o"})");
    const Ramp loaded = doc.graph.node(doc.node("c")).params().getRamp("profile");
    EXPECT_FLOAT_EQ(loaded(0.0f), 0.2f);  // keys sorted on load
    EXPECT_FLOAT_EQ(loaded(0.5f), 0.6f);
    EXPECT_FLOAT_EQ(doc.graph.node(doc.node("c")).params().getRamp("strength")(0.3f), 0.5f);  // number -> constant

    const GraphDocument again = loadGraphJson(saveGraphJson(doc));
    EXPECT_EQ(again.graph.node(again.node("c")).params().getRamp("profile"), loaded);

    // Straight segments survive a save and load.
    GraphDocument lin = loadGraphJson(R"({
        "nodes": [{"name": "c", "type": "Clump", "params": {"profile": {"keys": [[0, 0], [0.5, 1], [1, 0.5]], "linear": true}}},
                  {"name": "o", "type": "Output"}],
        "connections": [{"from": "c", "to": "o", "input": "strands"}], "output": "o"})");
    const Ramp straight = lin.graph.node(lin.node("c")).params().getRamp("profile");
    EXPECT_TRUE(straight.straight);
    EXPECT_FLOAT_EQ(straight(0.25f), 0.5f);
    const GraphDocument linAgain = loadGraphJson(saveGraphJson(lin));
    EXPECT_EQ(linAgain.graph.node(linAgain.node("c")).params().getRamp("profile"), straight);
}

TEST(Ramp, HandlesSetAKeysSlopesAndMakeCorners) {
    // Issue #102: a key's handles set its slopes; one each side makes a corner; the keys without
    // handles keep their automatic ones.
    Ramp r{{0.0f, 0.0f}, {0.5f, 1.0f}, {1.0f, 1.0f}};
    const float autoMid = r(0.25f);
    EXPECT_FLOAT_EQ(r.tangentIn(1), 0.0f);  // automatic: flat between a rise and a level stretch
    r.setHandle(1, RampHandle{true, 2.0f, 0.0f});  // straight in (the secant 0 to 0.5), level out
    EXPECT_TRUE(r.hasHandles());
    EXPECT_FLOAT_EQ(r.tangentIn(1), 2.0f);
    EXPECT_FLOAT_EQ(r.tangentOut(1), 0.0f);
    EXPECT_FLOAT_EQ(r.tangentIn(0), r.tangent(0));  // the other keys as they were
    // The first span is the secant's straight line now (both its ends at slope 2): a corner at 0.5.
    EXPECT_NEAR(r(0.25f), 0.5f, 1e-6f);
    EXPECT_NE(r(0.25f), autoMid);
    EXPECT_FLOAT_EQ(r(0.75f), 1.0f);
    // at() from tangents(): the same curve.
    const std::vector<float> slopes = r.tangents();
    ASSERT_EQ(slopes.size(), 12u);  // (slopes and lengths, in and out, per key)
    for (float t = 0.0f; t <= 1.0f; t += 0.05f) EXPECT_FLOAT_EQ(r.at(t, slopes.data()), r(t));
    // Sorting keeps a key's handles with it.
    Ramp unsorted;
    unsorted.keys = {{1.0f, 1.0f}, {0.5f, 1.0f}, {0.0f, 0.0f}};
    unsorted.setHandle(1, RampHandle{true, 2.0f, 0.0f});
    unsorted.sort();
    EXPECT_EQ(unsorted, r);
    // Cleared, the handles are automatic again (and none are kept).
    Ramp cleared = r;
    cleared.setHandle(1, RampHandle{});
    EXPECT_FALSE(cleared.hasHandles());
    EXPECT_TRUE(cleared.handles.empty());
    EXPECT_FLOAT_EQ(cleared(0.25f), autoMid);

    // JSON: [position, value] automatic, [position, value, slope] both sides, [position, value,
    // in, out] a corner; saved as read.
    const Ramp read = rampFromJson("[[0, 0], [0.5, 1, 2, 0], [1, 1, 0.5]]");
    EXPECT_EQ(read.handle(0), RampHandle{});
    EXPECT_EQ(read.handle(1), (RampHandle{true, 2.0f, 0.0f}));
    EXPECT_EQ(read.handle(2), (RampHandle{true, 0.5f, 0.5f}));
    EXPECT_EQ(rampFromJson(rampToJson(read)), read);
    EXPECT_EQ(rampToJson(read), "[[0.0,0.0],[0.5,1.0,2.0,0.0],[1.0,1.0,0.5]]");
    // A graph's ramp param keeps them through a save and a load; another handle is another value.
    GraphDocument doc = loadGraphJson(R"({
        "nodes": [{"name": "c", "type": "Clump", "params": {"profile": [[0, 0], [0.5, 1, 2, 0], [1, 1]]}},
                  {"name": "o", "type": "Output"}],
        "connections": [{"from": "c", "to": "o", "input": "strands"}], "output": "o"})");
    const Ramp loaded = doc.graph.node(doc.node("c")).params().getRamp("profile");
    EXPECT_EQ(loaded, r);
    const GraphDocument again = loadGraphJson(saveGraphJson(doc));
    EXPECT_EQ(again.graph.node(again.node("c")).params().getRamp("profile"), r);
    const GraphDocument without = loadGraphJson(R"({
        "nodes": [{"name": "c", "type": "Clump", "params": {"profile": [[0, 0], [0.5, 1], [1, 1]]}},
                  {"name": "o", "type": "Output"}],
        "connections": [{"from": "c", "to": "o", "input": "strands"}], "output": "o"})");
    EXPECT_NE(doc.graph.node(doc.node("c")).params().hash(), without.graph.node(without.node("c")).params().hash());
}

TEST(Ramp, AHandlesLengthHoldsItsSlopeFurtherOrTurnsSooner) {
    // Issue #102: a handle's length (a share of its span; a third by default, the cubic Hermite's).
    Ramp base{{0.0f, 0.0f}, {1.0f, 1.0f}};
    base.setHandle(0, RampHandle{true, 0.0f, 0.0f});  // flat out of the first key
    Ramp longer = base, shorter = base;
    longer.setHandle(0, RampHandle{true, 0.0f, 0.0f, 1.0f / 3.0f, 0.9f});
    shorter.setHandle(0, RampHandle{true, 0.0f, 0.0f, 1.0f / 3.0f, 0.05f});
    EXPECT_FLOAT_EQ(base.lengthOut(0), 1.0f / 3.0f);
    EXPECT_FLOAT_EQ(longer.lengthOut(0), 0.9f);
    // Longer: flat further along (lower early on); shorter: turns up sooner (higher).
    for (const float t : {0.2f, 0.35f, 0.5f}) {
        EXPECT_LT(longer(t), base(t)) << t;
        EXPECT_GT(shorter(t), base(t)) << t;
    }
    // The ends stay put, and the curve keeps rising (no loops back).
    EXPECT_FLOAT_EQ(longer(0.0f), 0.0f);
    EXPECT_FLOAT_EQ(longer(1.0f), 1.0f);
    float last = -1.0f;
    for (float t = 0.0f; t <= 1.0f; t += 0.02f) {
        EXPECT_GE(longer(t), last - 1e-6f) << t;
        last = longer(t);
    }
    // The default length is the Hermite exactly; set to it, nothing changes.
    Ramp same = base;
    same.setHandle(0, RampHandle{true, 0.0f, 0.0f, 1.0f / 3.0f, 1.0f / 3.0f});
    for (float t = 0.0f; t <= 1.0f; t += 0.05f) EXPECT_EQ(same(t), base(t));
    // at() from tangents() gives the same curve.
    const std::vector<float> slopes = longer.tangents();
    for (float t = 0.0f; t <= 1.0f; t += 0.05f) EXPECT_FLOAT_EQ(longer.at(t, slopes.data()), longer(t));
    // JSON: [position, value, in, out, inLength, outLength], read back the same.
    const std::string text = rampToJson(longer);
    EXPECT_NE(text.find(",0.3333"), std::string::npos) << text;  // (both lengths written: the six-number form)
    EXPECT_EQ(rampFromJson(text), longer);
    EXPECT_EQ(rampToJson(same), "[[0.0,0.0,0.0],[1.0,1.0]]");  // (default lengths: the short form)
}

TEST(Ramp, AHandlesBezierFromItsTableIsTheHalvingsToTheBit) {
    // Issue 163: rampBezierU on the CPU walks a table of the first halvings' x (made of the same
    // sums at the same u) and halves the rest: the very parameter the plain halving finds, for any
    // handles (each span its own table, more spans than a thread keeps) and any f, NaN included.
    auto halved = [](float f, float x1, float x2) {
        float lo = 0.0f, hi = 1.0f;
        for (std::uint32_t i = 0; i < shared::kRampBezierSteps; ++i) {
            const float u = 0.5f * (lo + hi);
            if (shared::rampBezierX(u, x1, x2) < f) {
                lo = u;
            } else {
                hi = u;
            }
        }
        return 0.5f * (lo + hi);
    };
    std::uint32_t state = 12345u;
    auto next = [&] {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / 16777216.0f;
    };
    for (int span = 0; span < 24; ++span) {
        const float x1 = next(), x2 = 1.0f - next() * (1.0f - x1);
        for (int k = 0; k < 4000; ++k) {
            const float f = k < 3990 ? next() : std::array<float, 10>{0.0f, 1.0f, -0.5f, 1.5f, 1e-9f, 1.0f - 1e-7f, 0.5f,
                                                                          std::nanf(""), 0.25f, 0.75f}[k - 3990];
            const float a = shared::rampBezierU(f, x1, x2), b = halved(f, x1, x2);
            ASSERT_EQ(std::memcmp(&a, &b, sizeof a), 0) << "span " << span << " f " << f;
        }
    }
}

TEST(Ramp, EditorsKeepAnEndAtZeroAndOneWithTheCurveUnchanged) {
    // The curve editors' ends: withEnds() adds a key at 0 and at 1 where a ramp has none, the
    // curve the same over 0..1 (smooth or straight, handles or not).
    const auto sameCurve = [](const Ramp& a, const Ramp& b) {
        for (int i = 0; i <= 200; ++i) {
            const float t = i / 200.0f;
            EXPECT_NEAR(a(t), b(t), 1e-5f) << t;
        }
    };
    const auto fromJson = [](const char* text) { return rampFromJson(text); };
    for (const char* text : {"[[0, 1], [0.2, 0]]", "[[0.3, 0.2], [0.6, 1], [0.8, 0.4]]", "[[0.25, 0.5], [0.75, 0.1]]",
                             "[[0.2, 0], [0.5, 1, 2, -1], [0.9, 0.3, 0.5, 0.5, 0.2, 0.7]]", "[[0.1, 0.5, 3], [1, 1]]",
                             R"({"keys": [[0.2, 0], [0.7, 1]], "linear": true})", "[[0, 0.5], [0.5, 0.5], [0.7, 0.5]]",
                             "[[0, 0], [0.5, 1], [1, 0.2]]"}) {
        const Ramp ramp = fromJson(text);
        const Ramp ends = ramp.withEnds();
        EXPECT_TRUE(ends.hasEnds()) << text;
        EXPECT_EQ(ends.straight, ramp.straight) << text;
        sameCurve(ends, ramp);
        EXPECT_EQ(ends.withEnds(), ends) << text;  // (once is enough)
    }
    // A ramp with its ends already is itself; a key added at an end holds the value there.
    const Ramp full = fromJson("[[0, 0], [0.5, 1], [1, 0.2]]");
    EXPECT_EQ(full.withEnds(), full);
    const Ramp cut = fromJson("[[0, 1], [0.2, 0]]").withEnds();  // (a core default: no key at 1)
    ASSERT_EQ(cut.keys.size(), 3u);
    EXPECT_EQ(cut.keys[2], std::make_pair(1.0f, 0.0f));
    // The key beside the new end: flat toward it, its slope on the other side the one it had.
    EXPECT_TRUE(cut.handle(1).set);
    EXPECT_NEAR(cut.tangentIn(1), -5.0f, 1e-4f);
    EXPECT_EQ(cut.tangentOut(1), 0.0f);
    EXPECT_FALSE(cut.handle(0).set);
    EXPECT_FALSE(cut.handle(2).set);
    // A flat key beside a new end needs no handle (its automatic slope is the same).
    const Ramp flat = fromJson("[[0, 0.5], [0.5, 0.5], [0.7, 0.5]]").withEnds();
    EXPECT_FALSE(flat.hasHandles());
    // One key (a constant), or none: two ends at its value.
    EXPECT_EQ(rampToJson(fromJson("[[0, 0.5]]").withEnds()), "[[0.0,0.5],[1.0,0.5]]");
    EXPECT_EQ(fromJson("[[0.4, 0.3]]").withEnds(), (Ramp{{0.0f, 0.3f}, {1.0f, 0.3f}}));
    EXPECT_EQ(Ramp{}.withEnds(), Ramp::linear(1.0f, 1.0f));
    // Keys past 0..1 dropped, the ends at the values the ramp had there.
    const Ramp past = Ramp{{-0.5f, 0.0f}, {0.5f, 1.0f}, {1.5f, 0.0f}};
    const Ramp clipped = past.withEnds();
    ASSERT_EQ(clipped.keys.size(), 3u);
    EXPECT_FLOAT_EQ(clipped.keys[0].second, past(0.0f));
    EXPECT_FLOAT_EQ(clipped.keys[2].second, past(1.0f));
    // Read from a file, a ramp is as saved: an end off 0 or 1 holds its value past it.
    EXPECT_EQ(fromJson("[[0, 1], [0.2, 0]]").keys.size(), 2u);

    // Editing: a key added between the ends (never past one, even at 0 or 1); an end never removed.
    Ramp edit = fromJson("[[0, 0], [1, 1]]");
    EXPECT_EQ(edit.addKey(0.5f, 0.2f), 1u);
    EXPECT_EQ(edit.addKey(0.0f, 0.4f), 1u);  // (at 0: after the end there)
    EXPECT_EQ(edit.addKey(1.0f, 0.6f), 3u);  // (at 1: before the end there)
    EXPECT_EQ(edit.addKey(2.0f, 0.6f), 4u);  // (past 1: at 1, before the end)
    ASSERT_EQ(edit.keys.size(), 6u);
    EXPECT_EQ(edit.keys.front(), std::make_pair(0.0f, 0.0f));
    EXPECT_EQ(edit.keys.back(), std::make_pair(1.0f, 1.0f));
    EXPECT_TRUE(edit.isEnd(0));
    EXPECT_TRUE(edit.isEnd(5));
    EXPECT_FALSE(edit.isEnd(2));
    EXPECT_FALSE(edit.removeKey(0));
    EXPECT_FALSE(edit.removeKey(5));
    EXPECT_FALSE(edit.removeKey(6));
    EXPECT_TRUE(edit.removeKey(1));
    EXPECT_EQ(edit.keys.size(), 5u);
    // Handles stay with their keys when keys come and go.
    Ramp handled = fromJson("[[0, 0], [0.5, 1, 2, 0], [1, 1]]");
    EXPECT_EQ(handled.addKey(0.25f, 0.5f), 1u);
    EXPECT_FALSE(handled.handle(1).set);
    EXPECT_EQ(handled.handle(2), (RampHandle{true, 2.0f, 0.0f}));
    EXPECT_TRUE(handled.removeKey(2));
    EXPECT_FALSE(handled.hasHandles());
    EXPECT_TRUE(handled.handles.empty());
    Ramp two = Ramp::linear(0.0f, 1.0f);
    EXPECT_FALSE(two.removeKey(0));
    EXPECT_FALSE(two.removeKey(1));
}

TEST(PointIndex, MatchesBruteForce) {
    Rng rng(5);
    std::vector<Vec3f> pts;
    for (int i = 0; i < 2000; ++i) pts.emplace_back(rng.uniform(-1, 1), 0.0f, rng.uniform(-1, 1));  // flat set
    const PointIndex index(pts);
    for (int q = 0; q < 500; ++q) {
        const Vec3f p(rng.uniform(-1.2f, 1.2f), rng.uniform(-0.2f, 0.2f), rng.uniform(-1.2f, 1.2f));
        std::vector<std::pair<float, std::size_t>> all;
        for (std::size_t i = 0; i < pts.size(); ++i) all.emplace_back((pts[i] - p).dot(pts[i] - p), i);
        std::sort(all.begin(), all.end());

        std::size_t idx[5];
        float d2[5];
        ASSERT_EQ(index.kNearest(p, 5, idx, d2), 5u);
        for (int k = 0; k < 5; ++k) EXPECT_FLOAT_EQ(d2[k], all[k].first);
        EXPECT_EQ(index.nearest(p), all[0].second);
    }
    EXPECT_EQ(PointIndex().nearest({0, 0, 0}), SIZE_MAX);
}

TEST(PointIndex, NearestWithinIsNearestsPointWhenThatIsInReach) {
    // A lattice (a query between its points has several equally near, a point doubled too) and
    // points at random: nearestWithin gives the very point and distance nearest() gives when that
    // is within the reach (at the reach counts), and none when it is not, whatever the reach.
    Rng rng(11);
    std::vector<Vec3f> pts;
    for (int x = 0; x < 12; ++x) {
        for (int y = 0; y < 12; ++y) {
            for (int z = 0; z < 3; ++z) pts.emplace_back(0.25f * static_cast<float>(x), 0.25f * static_cast<float>(y), 0.25f * static_cast<float>(z));
        }
    }
    pts.push_back(pts[40]);
    for (int i = 0; i < 300; ++i) pts.emplace_back(rng.uniform(-1, 4), rng.uniform(-1, 4), rng.uniform(-1, 2));
    const PointIndex index(pts);
    const float inf = std::numeric_limits<float>::infinity(), most = std::numeric_limits<float>::max();
    for (int q = 0; q < 600; ++q) {
        Vec3f p(rng.uniform(-2, 5), rng.uniform(-2, 5), rng.uniform(-2, 3));
        if (q % 3 == 0) {  // midway between lattice points: ties
            p = Vec3f(0.125f + 0.25f * static_cast<float>(q % 11), 0.125f + 0.25f * static_cast<float>(q % 7), 0.25f * static_cast<float>(q % 3));
        } else if (q % 3 == 1 && q % 2 == 0) {  // on a point
            p = pts[static_cast<std::size_t>(q) % pts.size()];
        }
        float d2 = -1.0f;
        const std::size_t nearest = index.nearest(p, &d2);
        ASSERT_NE(nearest, SIZE_MAX);
        for (const float within : {d2, std::nextafter(d2, inf), 4.0f * d2 + 0.1f, most, inf}) {
            float found2 = -1.0f;
            ASSERT_EQ(index.nearestWithin(p, within, &found2), nearest) << "query " << q << " within " << within;
            ASSERT_EQ(found2, d2);
        }
        for (const float within : {std::nextafter(d2, -inf), 0.5f * d2, -1.0f, std::numeric_limits<float>::quiet_NaN()}) {
            if (within == d2) continue;  // (a query on a point: half of 0)
            float found2 = -1.0f;
            ASSERT_EQ(index.nearestWithin(p, within, &found2), SIZE_MAX) << "query " << q << " within " << within;
            ASSERT_EQ(found2, -1.0f);
        }
    }
    EXPECT_EQ(PointIndex().nearestWithin({0, 0, 0}, 1.0f), SIZE_MAX);
    EXPECT_EQ(PointIndex().nearestWithin({0, 0, 0}, inf), SIZE_MAX);
}

// The kd-tree as it was built before the implicit layout (nodes with child links), to check the
// implicit one gives the same answers, equally distant points in the same order.
class LinkedTree {
public:
    explicit LinkedTree(std::vector<Vec3f> points) : points_(std::move(points)) {
        std::vector<std::uint32_t> order(points_.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<std::uint32_t>(i);
        root_ = build(order, 0, order.size());
    }
    std::size_t kNearest(const Vec3f& p, std::size_t k, std::size_t* indices, float* distances2) const {
        if (root_ == kNone || k == 0) return 0;
        std::size_t found = 0;
        auto consider = [&](std::uint32_t i) {
            const Vec3f d = points_[i] - p;
            const float d2 = d.dot(d);
            if (found == k && d2 >= distances2[k - 1]) return;
            std::size_t pos = std::min(found, k - 1);
            while (pos > 0 && distances2[pos - 1] > d2) {
                distances2[pos] = distances2[pos - 1];
                indices[pos] = indices[pos - 1];
                --pos;
            }
            distances2[pos] = d2;
            indices[pos] = i;
            if (found < k) ++found;
        };
        std::vector<std::pair<std::uint32_t, float>> stack{{root_, 0.0f}};
        while (!stack.empty()) {
            const auto [node, plane] = stack.back();
            stack.pop_back();
            if (found == k && plane >= distances2[k - 1]) continue;
            const Node& n = nodes_[node];
            consider(n.point);
            const float diff = coord(p, n.axis) - coord(points_[n.point], n.axis);
            const std::uint32_t nearChild = diff < 0 ? n.left : n.right, farChild = diff < 0 ? n.right : n.left;
            if (farChild != kNone) stack.emplace_back(farChild, diff * diff);
            if (nearChild != kNone) stack.emplace_back(nearChild, 0.0f);
        }
        return found;
    }

private:
    struct Node {
        std::uint32_t point, left, right;
        int axis;
    };
    static constexpr std::uint32_t kNone = 0xffffffffu;
    static float coord(const Vec3f& p, int axis) { return axis == 0 ? p.x : axis == 1 ? p.y : p.z; }
    std::uint32_t build(std::vector<std::uint32_t>& order, std::size_t begin, std::size_t end) {
        if (begin >= end) return kNone;
        Vec3f lo = points_[order[begin]], hi = lo;
        for (std::size_t i = begin + 1; i < end; ++i) {
            const Vec3f& p = points_[order[i]];
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        const Vec3f ext = hi - lo;
        const int axis = ext.x >= ext.y && ext.x >= ext.z ? 0 : ext.y >= ext.z ? 1 : 2;
        const std::size_t mid = begin + (end - begin) / 2;
        std::nth_element(order.begin() + begin, order.begin() + mid, order.begin() + end, [&](std::uint32_t a, std::uint32_t b) {
            const float ca = coord(points_[a], axis), cb = coord(points_[b], axis);
            return ca < cb || (ca == cb && a < b);  // ties by index: the same tree under any standard library
        });
        const auto index = static_cast<std::uint32_t>(nodes_.size());
        nodes_.push_back({order[mid], kNone, kNone, axis});
        const std::uint32_t left = build(order, begin, mid);
        const std::uint32_t right = build(order, mid + 1, end);
        nodes_[index].left = left;
        nodes_[index].right = right;
        return index;
    }
    std::vector<Vec3f> points_;
    std::vector<Node> nodes_;
    std::uint32_t root_ = kNone;
};

TEST(PointIndex, AnswersAsTheLinkedTreeDidTiesIncluded) {
    // A coarse grid (many equally distant points, duplicates too) and random points, large enough
    // for the parallel build.
    Rng rng(11);
    std::vector<Vec3f> pts;
    for (int i = 0; i < 30000; ++i) {
        pts.emplace_back(static_cast<float>(i % 40) * 0.05f, static_cast<float>((i / 40) % 30) * 0.05f,
                         static_cast<float>(i % 7) * 0.05f);
    }
    for (int i = 0; i < 20000; ++i) pts.emplace_back(rng.uniform(0, 2), rng.uniform(0, 1.5f), rng.uniform(0, 0.3f));
    const PointIndex index(pts);
    const LinkedTree reference(pts);
    for (int q = 0; q < 4000; ++q) {
        // On the grid (ties) for half the queries, anywhere for the rest.
        const Vec3f p = q % 2 ? Vec3f(rng.uniform(-0.1f, 2.1f), rng.uniform(-0.1f, 1.6f), rng.uniform(-0.1f, 0.4f))
                              : Vec3f(static_cast<float>(q % 40) * 0.05f + 0.025f, static_cast<float>(q % 30) * 0.05f,
                                      0.025f);
        for (const std::size_t k : {std::size_t{1}, std::size_t{8}, std::size_t{13}}) {
            std::size_t a[13], b[13];
            float da[13], db[13];
            const std::size_t na = index.kNearest(p, k, a, da), nb = reference.kNearest(p, k, b, db);
            ASSERT_EQ(na, nb);
            for (std::size_t i = 0; i < na; ++i) {
                ASSERT_EQ(a[i], b[i]) << "query " << q << " k " << k << " rank " << i;
                ASSERT_EQ(da[i], db[i]);
            }
        }
    }
}

TEST(Noise, IsDeterministicSmoothAndBounded) {
    EXPECT_FLOAT_EQ(gradientNoise({0.3f, 1.7f, -2.2f}, 9), gradientNoise({0.3f, 1.7f, -2.2f}, 9));
    EXPECT_NE(gradientNoise({0.3f, 1.7f, -2.2f}, 9), gradientNoise({0.3f, 1.7f, -2.2f}, 10));
    EXPECT_FLOAT_EQ(gradientNoise({2.0f, -3.0f, 5.0f}, 1), 0.0f);  // zero on the lattice
    Rng rng(2);
    for (int i = 0; i < 2000; ++i) {
        const Vec3f p(rng.uniform(-50, 50), rng.uniform(-50, 50), rng.uniform(-50, 50));
        const float v = fractalNoise(p, 3, 3);
        EXPECT_LE(std::fabs(v), 1.2f);
        EXPECT_NEAR(v, fractalNoise(p + Vec3f(1e-3f, 0, 0), 3, 3), 0.02f);  // continuous
    }
}

TEST(Noise, VectorNoiseGivesWhatVectorNoiseGivesBitForBit) {
    // Walks along z (strand space: x and y kept, cells reused), walks through every axis, and
    // random jumps (every cell new), over each octave count; negative coordinates and lattice
    // points included.
    Rng rng(8);
    auto same = [](const Vec3f& a, const Vec3f& b) { return std::memcmp(&a, &b, sizeof(Vec3f)) == 0; };
    for (int octaves = 1; octaves <= VectorNoise::kMaxOctaves; ++octaves) {
        for (int walk = 0; walk < 40; ++walk) {
            const std::uint64_t seed = hash64(static_cast<std::uint64_t>(octaves * 100 + walk));
            VectorNoise noise(seed, octaves);
            Vec3f p(rng.uniform(-500, 500), rng.uniform(-500, 500), rng.uniform(-500, 500));
            if (walk == 0) p = Vec3f(-2.0f, 3.0f, -1.0f);
            const Vec3f step = walk % 3 == 0 ? Vec3f(0, 0, 0.13f)
                                             : Vec3f(rng.uniform(-0.4f, 0.4f), rng.uniform(-0.4f, 0.4f), rng.uniform(-0.4f, 0.4f));
            for (int i = 0; i < 64; ++i) {
                const Vec3f q = walk % 3 == 2 ? Vec3f(rng.uniform(-50, 50), rng.uniform(-50, 50), rng.uniform(-50, 50)) : p;
                ASSERT_TRUE(same(noise(q), vectorNoise(q, seed, octaves))) << "octaves " << octaves << " walk " << walk << " i " << i;
                p += step;
            }
        }
    }
}

TEST(Noise, OctaveWeightsFadeBetweenHalfACellAndACellOfTheSpacing) {
    // Octave o's cells are 2^-o across: a point spacing of 0.3 cells is 0.6 of octave 1's cells
    // (fading) and 1.2 of octave 2's (gone); no spacing keeps every octave.
    float w[8];
    octaveWeights(0.0f, 8, w);
    for (const float v : w) EXPECT_EQ(v, 1.0f);
    octaveWeights(0.3f, 8, w);
    EXPECT_EQ(w[0], 1.0f);                // 0.3 cells: below half a cell
    EXPECT_GT(w[1], 0.0f);                // 0.6 cells: fading
    EXPECT_LT(w[1], 1.0f);
    EXPECT_EQ(w[2], 0.0f);                // 1.2 cells: a point a bump, gone
    for (int o = 3; o < 8; ++o) EXPECT_EQ(w[o], 0.0f);
    octaveWeights(0.5f, 2, w);
    EXPECT_EQ(w[0], 1.0f);
    EXPECT_EQ(w[1], 0.0f);
    // The weights scale the octaves (the sum normalized as without them): weights of 1 give the
    // plain sum to the bit, a weight of 0 on every octave gives nothing.
    const float ones[3] = {1.0f, 1.0f, 1.0f}, none[3] = {0.0f, 0.0f, 0.0f};
    const Vec3f p(3.7f, -1.2f, 8.9f);
    const Vec3f plain = vectorNoise(p, 5, 3), weighted = vectorNoise(p, 5, 3, ones);
    EXPECT_EQ(std::memcmp(&weighted, &plain, sizeof(Vec3f)), 0);
    EXPECT_EQ(vectorNoise(p, 5, 3, none), Vec3f{});
    VectorNoise cached(5, 3, ones);
    const Vec3f fromCache = cached(p);
    EXPECT_EQ(std::memcmp(&fromCache, &plain, sizeof(Vec3f)), 0);
}

TEST(Noise, OctavesFinerThanTheStrandsPointsFadeOut) {
    // The same bent strands at 8, 9, 10 and 11 points under a Noise of many octaves at a high
    // frequency, in strand space and in world space. A strand cannot draw the octaves finer than
    // its points: read in full they alias, each point taking what amounts to a random offset, so
    // the look changes with Resample's segments and shimmers (the results at one point count and
    // the next, compared as curves at the same shares of the length, far apart). Faded out by
    // octaveWeights, the strands draw the octaves they can and the results agree from one count
    // to the next; and a strand with fewer points never carries more noise than one with more.
    // The unfaded sum, what the noise gave before, is read through vectorNoise to show the miss.
    constexpr std::size_t kStrands = 48, kFine = 64;
    constexpr float kAmplitude = 0.1f;
    constexpr int kOctaves = 8;
    constexpr std::uint64_t kSeed = 3;
    auto resampled = [&](std::size_t count) {
        auto set = std::make_shared<StrandSet>();
        for (std::size_t s = 0; s < kStrands; ++s) {
            std::vector<Vec3f> fine;
            const float x = 0.3f * static_cast<float>(s);
            for (int i = 0; i <= 200; ++i) {
                const float t = static_cast<float>(i) / 200.0f;
                fine.emplace_back(x + 0.4f * std::sin(2.0f * t), 1.2f * t, 0.3f * t * t);
            }
            set->addStrand(static_cast<StrandId>(s + 1), resampleByArcLength(fine.data(), fine.size(), count));
        }
        return set;
    };
    // A frequency the coarse points draw (2 features over 7 segments), then ones past their limit.
    for (const float frequency : {2.0f, 10.0f, 15.0f, 20.0f}) {
        const bool aliased = frequency > 7.0f;  // more features than segments: nothing to draw
        for (const bool world : {false, true}) {
            const char* space = world ? "world" : "strand";
            auto noised = [&](const std::shared_ptr<StrandSet>& in) {
                auto noise = OperatorRegistry::instance().create(op::kNoise);
                noise->params().set("amplitude", static_cast<double>(kAmplitude));
                noise->params().set("frequency", static_cast<double>(frequency));
                noise->params().set("octaves", std::int64_t{kOctaves});
                noise->params().set("profile", Ramp::constant(1.0f));
                noise->params().set("coherence", std::string(space));
                noise->params().set("seed", std::int64_t{kSeed});
                EvalContext ctx;
                return valueAs<StrandsPtr>(noise->evaluate(ctx, {Value(StrandsPtr(in))}));
            };
            // Each strand's displacement at point i of n: the operator's (faded), and every
            // octave in full as the noise read before (unfaded).
            struct Drawn {
                std::vector<Vec3f> faded, unfaded;  // per strand, per point
                std::size_t n = 0;
            };
            auto drawn = [&](std::size_t n) {
                const std::shared_ptr<StrandSet> in = resampled(n);
                const StrandsPtr out = noised(in);
                Drawn d;
                d.n = n;
                for (std::size_t s = 0; s < kStrands; ++s) {
                    Rng rng(hashCombine(static_cast<StrandId>(s + 1), kSeed));
                    const Vec3f offset = randomOffsetZYX(rng);
                    for (std::size_t i = 0; i < n; ++i) {
                        const Vec3f p = in->strandPoints(s)[i];
                        d.faded.push_back(out->strandPoints(s)[i] - p);
                        const Vec3f q = world ? p * frequency : offset + Vec3f(0, 0, static_cast<float>(i) / static_cast<float>(n - 1) * frequency);
                        d.unfaded.push_back(i == 0 ? Vec3f{} : vectorNoise(q, kSeed, kOctaves) * kAmplitude);
                    }
                }
                return d;
            };
            auto rms = [&](const std::vector<Vec3f>& v) {
                double sum = 0.0;
                for (const Vec3f& d : v) sum += d.dot(d);
                return std::sqrt(sum / static_cast<double>(v.size())) / kAmplitude;
            };
            // The displacement at share t of the length of a strand of n points, straight between
            // its points as the strand is drawn.
            auto at = [](const std::vector<Vec3f>& d, std::size_t s, std::size_t n, float t) {
                const float x = t * static_cast<float>(n - 1);
                const std::size_t k = std::min(static_cast<std::size_t>(x), n - 2);
                const float f = x - static_cast<float>(k);
                return d[s * n + k] * (1.0f - f) + d[s * n + k + 1] * f;
            };
            double shimmerFaded = 0.0, shimmerUnfaded = 0.0;
            std::size_t samples = 0;
            Drawn previous = drawn(8);
            for (std::size_t n = 9; n <= 11; ++n) {
                const Drawn next = drawn(n);
                for (std::size_t s = 0; s < kStrands; ++s) {
                    for (std::size_t i = 1; i < n; ++i) {
                        const float t = static_cast<float>(i) / static_cast<float>(n - 1);
                        const Vec3f f = next.faded[s * n + i] - at(previous.faded, s, previous.n, t);
                        const Vec3f u = next.unfaded[s * n + i] - at(previous.unfaded, s, previous.n, t);
                        shimmerFaded += f.dot(f);
                        shimmerUnfaded += u.dot(u);
                        ++samples;
                    }
                }
                EXPECT_LE(rms(previous.faded), rms(next.faded) + 1e-6) << space << " " << frequency << ": " << previous.n << " vs " << n
                                                                      << " points: fewer points never carry more noise";
                previous = next;
            }
            shimmerFaded = std::sqrt(shimmerFaded / static_cast<double>(samples)) / kAmplitude;
            shimmerUnfaded = std::sqrt(shimmerUnfaded / static_cast<double>(samples)) / kAmplitude;
            const double fine = rms(drawn(kFine).faded);
            std::printf("[ noise  ] %s space, frequency %.0f: from one point count to the next the strands change by %.3f of the "
                        "amplitude (every octave in full: %.3f); 8 points carry %.3f, 64 points %.3f\n",
                        space, frequency, shimmerFaded, shimmerUnfaded, rms(drawn(8).faded), fine);
            EXPECT_GT(fine, 0.15) << "the 64-point strands carry the noise";
            if (!aliased) {
                EXPECT_GT(rms(drawn(8).faded), 0.1) << "8 points draw 2 features";
                continue;
            }
            EXPECT_LT(shimmerFaded, 0.05) << space << " " << frequency;
            EXPECT_GT(shimmerUnfaded, 0.2) << space << " " << frequency;
            EXPECT_LT(shimmerFaded * 3.0, shimmerUnfaded) << space << " " << frequency;
        }
    }
}

// ---------------------------------------------------------------------------

TEST(Clump, PullsTipsOntoTheirCenter) {
    LookGraph lg;
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, test::straightCurve({0.25f, 0, 0.5f}, {0, 1, 0}, 8));
    centers->add(2, test::straightCurve({0.75f, 0, 0.5f}, {0.3f, 1, 0}, 8));
    lg.ext.set("centers", GuidesPtr(centers), 7);
    const NodeId src = lg.g.addNode(op::kGuides);
    lg.g.node(src).params().set("input", std::string("centers"));
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.node(clump).params().set("keepLength", false);  // (as saved before keepLength)
    lg.g.connect(src, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputCurves"));  // onto the center curves themselves
    lg.g.node(clump).params().set("strength", 1.0);  // all the way onto the center at the tip
    lg.g.node(clump).params().set("packing", 0.0);   // (onto the axis itself: no lock's thickness)

    const StrandsPtr before = lg.eval(lg.scatter);
    const StrandsPtr out = lg.eval(clump);
    const auto* ids = out->strandChannel("clumpId");
    ASSERT_NE(ids, nullptr);
    const std::vector<int> centerOf = centerIndices(lg, clump, out);
    std::map<int, float> numbers;  // each center's clump number: one per center, none shared
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const Vec3f* p = out->strandPoints(s);
        const std::size_t n = out->strandPointCount(s);
        const int c = centerOf[s];
        EXPECT_EQ(c, p[0].x < 0.5f ? 0 : 1);
        EXPECT_EQ(numbers.emplace(c, (*ids)[s]).first->second, (*ids)[s]);
        EXPECT_EQ(p[0], before->strandPoints(s)[0]);  // roots stay
        // Full strength at the tip: on the center's tip (pastTip fit: tip to tip; the second center
        // is longer than the strands, which take its length).
        const std::vector<Vec3f>& center = centers->guides()[c].points;
        EXPECT_NEAR((p[n - 1] - center.back()).length(), 0.0f, 1e-4f);
    }
    ASSERT_EQ(numbers.size(), 2u);
    EXPECT_NE(numbers[0], numbers[1]);

    // Strands that escape their clump (Yeti's and XGen's flyaways): a strength varying per strand.
    // Every strand free: nothing moves.
    lg.g.node(clump).params().set("strength", ParamValue(MapRef{MapRef::Source::Expression, "rand(1) < 2 ? 0 : 1"}));
    EXPECT_NEAR(maxDisplacement(*lg.eval(clump), *before), 0.0f, 1e-6f);
}

TEST(Clump, PackingKeepsALockAsThickAsItsHair) {
    // At strength 1 a lock of N hairs of width w is no thinner than they pack: radius
    // (w / 2) sqrt(N / 0.6) (70 microns without a Width), its strands filling the disk; packing scales
    // it, 0 onto the axis.
    LookGraph lg;
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, test::straightCurve({0.25f, 0, 0.5f}, {0, 1, 0}, 8));
    centers->add(2, test::straightCurve({0.75f, 0, 0.5f}, {0.3f, 1, 0}, 8));
    lg.ext.set("centers", GuidesPtr(centers), 7);
    const NodeId src = lg.g.addNode(op::kGuides);
    lg.g.node(src).params().set("input", std::string("centers"));
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.connect(src, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputCurves"));
    lg.g.node(clump).params().set("strength", 1.0);
    lg.g.node(clump).params().set("keepLength", false);  // (the tips where the pull lays them)
    for (const double packing : {1.0, 0.5, 0.0}) {
        lg.g.node(clump).params().set("packing", packing);
        const StrandsPtr out = lg.eval(clump);
        const std::vector<int> centerOf = centerIndices(lg, clump, out);
        std::map<int, int> count;
        for (std::size_t s = 0; s < out->strandCount(); ++s) ++count[centerOf[s]];
        std::map<int, double> sum, most;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const int c = centerOf[s];
            const Vec3f* p = out->strandPoints(s);
            const double r = (p[out->strandPointCount(s) - 1] - centers->guides()[c].points.back()).length();
            sum[c] += r;
            most[c] = std::max(most[c], r);
        }
        for (const auto& [c, n] : count) {
            ASSERT_GT(n, 4) << c;
            const double radius = packing * 0.5 * 0.007 * std::sqrt(n / 0.6);
            EXPECT_LE(most[c], radius * 1.001 + 1e-5) << packing << " " << c;
            if (packing > 0.0) {
                // Filling the disk (a spot drawn uniform over its area: on average 2/3 of the radius out).
                EXPECT_NEAR(sum[c] / n, radius * 2.0 / 3.0, radius * 0.25) << packing << " " << c;
            }
        }
    }
    // A Clump saved before version 3 gathers onto the axis.
    lg.g.node(clump).setNodeVersion(2);
    lg.g.node(clump).params().set("packing", 1.0);
    const StrandsPtr old = lg.eval(clump);
    const std::vector<int> centerOf = centerIndices(lg, clump, old);
    for (std::size_t s = 0; s < old->strandCount(); ++s) {
        const Vec3f* p = old->strandPoints(s);
        EXPECT_NEAR((p[old->strandPointCount(s) - 1] - centers->guides()[centerOf[s]].points.back()).length(), 0.0f, 1e-4f);
    }
}

TEST(Clump, SaysWhereAcrossItsClumpEachStrandGrowsSoALengthCanShapeFeathers) {
    // clumpDist: 0 at the center, 1 at the clump's farthest root (along the scalp); clumpSide: the
    // same signed across the clump. A Length keeping 1 - clumpDist^2 of each strand trims every
    // clump to a rounded tip: fur shaped into feathers.
    LookGraph lg;
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, test::straightCurve({0.25f, 0, 0.5f}, {0.2f, 1, 0}, 8));
    centers->add(2, test::straightCurve({0.75f, 0, 0.5f}, {-0.2f, 1, 0}, 8));
    lg.ext.set("centers", GuidesPtr(centers), 7);
    const NodeId src = lg.g.addNode(op::kGuides);
    lg.g.node(src).params().set("input", std::string("centers"));
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.connect(src, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputCurves"));
    EXPECT_EQ(lg.eval(clump)->strandChannel("clumpDist"), nullptr);  // (none unless named)
    lg.g.node(clump).params().set("distChannel", std::string("clumpDist"));
    lg.g.node(clump).params().set("sideChannel", std::string("clumpSide"));
    const StrandsPtr out = lg.eval(clump);
    const auto* dist = out->strandChannel("clumpDist");
    const auto* side = out->strandChannel("clumpSide");
    ASSERT_NE(dist, nullptr);
    ASSERT_NE(side, nullptr);
    const std::vector<int> centerOf = centerIndices(lg, clump, out);
    std::map<int, float> least, most;
    bool left = false, right = false;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const int c = centerOf[s];
        const float d = (*dist)[s], sd = (*side)[s];
        EXPECT_GE(d, 0.0f);
        EXPECT_LE(d, 1.0f);
        EXPECT_LE(std::abs(sd), d + 1e-5f);  // (a share of the same offset)
        left = left || sd < -0.2f;
        right = right || sd > 0.2f;
        least[c] = least.count(c) ? std::min(least[c], d) : d;
        most[c] = most.count(c) ? std::max(most[c], d) : d;
    }
    ASSERT_EQ(most.size(), 2u);
    for (const auto& [c, d] : most) {
        EXPECT_NEAR(d, 1.0f, 1e-5f) << c;  // each clump's farthest strand
        EXPECT_LT(least[c], 0.3f) << c;    // and some near its middle
    }
    EXPECT_TRUE(left && right);  // both sides of the clumps

    // The feather: trimmed by how far across, the middle longest.
    const NodeId trim = lg.add(op::kLength, clump);
    lg.g.node(trim).params().set("keep", ParamValue(MapRef{MapRef::Source::Expression, "1 - $clumpDist ^ 2"}));
    const StrandsPtr shaped = lg.eval(trim);
    auto lengthOf = [&](const StrandSet& set, std::size_t s) {
        float l = 0.0f;
        const Vec3f* p = set.strandPoints(s);
        for (std::size_t i = 1; i < set.strandPointCount(s); ++i) l += (p[i] - p[i - 1]).length();
        return l;
    };
    std::size_t middle = SIZE_MAX, edge = SIZE_MAX;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        if (middle == SIZE_MAX || (*dist)[s] < (*dist)[middle]) middle = s;
        if (edge == SIZE_MAX || (*dist)[s] > (*dist)[edge]) edge = s;
    }
    EXPECT_LT(lengthOf(*shaped, edge), 0.2f * lengthOf(*out, edge) + 1e-4f);
    EXPECT_GT(lengthOf(*shaped, middle), 0.85f * lengthOf(*out, middle));

    // No guides yet (nothing to clump toward): the channels there all the same, 0 (every strand down
    // a clump's middle), so the Length after reads them and keeps every strand whole.
    lg.ext.set("centers", GuidesPtr(std::make_shared<GuideSet>()), 8);
    const StrandsPtr empty = lg.eval(trim);
    const StrandsPtr passed = lg.eval(clump);
    ASSERT_NE(passed->strandChannel("clumpDist"), nullptr);
    ASSERT_NE(passed->strandChannel("clumpSide"), nullptr);
    for (std::size_t s = 0; s < passed->strandCount(); ++s) {
        EXPECT_EQ((*passed->strandChannel("clumpDist"))[s], 0.0f);
        EXPECT_EQ((*passed->strandChannel("clumpSide"))[s], 0.0f);
        EXPECT_NEAR(lengthOf(*empty, s), lengthOf(*passed, s), 1e-5f);
    }
    lg.ext.set("centers", GuidesPtr(centers), 9);

    // Empty names: no channels.
    lg.g.node(clump).params().set("distChannel", std::string());
    lg.g.node(clump).params().set("sideChannel", std::string());
    const StrandsPtr bare = lg.eval(clump);
    EXPECT_EQ(bare->strandChannel("clumpDist"), nullptr);
    EXPECT_EQ(bare->strandChannel("clumpSide"), nullptr);
}

TEST(Clump, AStrengthOfRandLetsEachStrandHangLooseItsOwnWay) {
    // One center; at strength 1 every tip lands on it. With a strength of 1 - 0.6 rand each strand's
    // pull is scaled down by its own random share: tips spread off the center, each strand the same
    // every evaluation, and the strands of one clump differ (unlike strengthRandom, per clump).
    LookGraph lg;
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, test::straightCurve({0.5f, 0, 0.5f}, {0, 1, 0}, 8));
    lg.ext.set("centers", GuidesPtr(centers), 7);
    const NodeId src = lg.g.addNode(op::kGuides);
    lg.g.node(src).params().set("input", std::string("centers"));
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.node(clump).params().set("packing", 0.0);  // (onto the axis itself: no lock's thickness)
    lg.g.node(clump).params().set("keepLength", false);  // (as saved before keepLength)
    lg.g.connect(src, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputCurves"));
    lg.g.node(clump).params().set("strength", 1.0);
    const StrandsPtr before = lg.eval(lg.scatter);
    auto tipOff = [&](const StrandSet& s, std::size_t k) {
        const Vec3f tip = s.strandPoints(k)[s.strandPointCount(k) - 1];
        return std::hypot(tip.x - 0.5f, tip.z - 0.5f);  // across the center (straight up y)
    };
    const StrandsPtr tight = lg.eval(clump);
    for (std::size_t k = 0; k < tight->strandCount(); ++k) EXPECT_LT(tipOff(*tight, k), 1e-4f);

    const ParamValue random(MapRef{MapRef::Source::Expression, "1 - 0.6 * rand"});
    lg.g.node(clump).params().set("strength", random);
    const StrandsPtr loose = lg.eval(clump);
    std::vector<float> share;  // how much of its root's distance each tip keeps
    for (std::size_t k = 0; k < loose->strandCount(); ++k) {
        const float from = tipOff(*before, k);
        if (from < 0.05f) continue;
        share.push_back(tipOff(*loose, k) / from);
    }
    ASSERT_GT(share.size(), 10u);
    const auto [lo, hi] = std::minmax_element(share.begin(), share.end());
    EXPECT_LE(*hi, 0.6f + 1e-3f);   // at most 60% left loose
    EXPECT_GT(*hi - *lo, 0.2f);     // and each strand its own way
    lg.g.node(clump).params().set("strength", 1.0);
    EXPECT_NEAR(maxDisplacement(*lg.eval(clump), *tight), 0.0f, 1e-6f);
    lg.g.node(clump).params().set("strength", random);
    EXPECT_NEAR(maxDisplacement(*lg.eval(clump), *loose), 0.0f, 1e-6f);  // the same every time (by each strand's ID)
}

TEST(Clump, VolumizeProfileShapesTheLockAlongItsLength) {
    // A lock of radius 0.1 round a straight center, every strand all the way in (strength 1 along
    // it): its strands fill a disk that wide at every point (volumizeProfile 1, the default); with a
    // volumizeProfile tapering from 1 to 0.25 the disk narrows with it, root to tip.
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, test::straightCurve({0, 0, 0}, {0, 1, 0}, 8));
    auto strands = std::make_shared<StrandSet>();
    for (int k = 0; k < 300; ++k) {
        const float a = 6.2831853f * static_cast<float>(k) * 0.618034f, r = 0.2f * std::sqrt(static_cast<float>(k % 50) / 50.0f);
        strands->addStrand(static_cast<StrandId>(k + 1), test::straightCurve({r * std::cos(a), 0, r * std::sin(a)}, {0, 1, 0}, 8));
    }
    auto clump = OperatorRegistry::instance().create(op::kClump);
    clump->params().set("packing", 0.0);  // (onto the axis itself: no lock's thickness)
    clump->params().set("keepLength", false);  // (as saved before keepLength)
    clump->params().set("strength", 1.0);
    clump->params().set("profile", Ramp::constant(1.0f));
    clump->params().set("centersFrom", std::string("inputCurves"));
    clump->params().set("volumize", 0.1);
    EvalContext ctx;
    // The farthest a strand's point i lies from the center (straight up y).
    auto widest = [&](std::size_t i) {
        const StrandsPtr out = valueAs<StrandsPtr>(clump->evaluate(ctx, {Value(StrandsPtr(strands)), Value(GuidesPtr(centers))}));
        float most = 0.0f;
        for (std::size_t s = 0; s < out->strandCount(); ++s) most = std::max(most, std::hypot(out->strandPoints(s)[i].x, out->strandPoints(s)[i].z));
        return most;
    };
    for (const std::size_t i : {1u, 4u, 8u}) EXPECT_NEAR(widest(i), 0.1f, 0.01f) << "point " << i << ": the lock's radius";
    clump->params().set("volumizeProfile", Ramp::linear(1.0f, 0.25f));
    EXPECT_NEAR(widest(4), 0.1f * 0.625f, 0.008f) << "halfway";
    EXPECT_NEAR(widest(8), 0.1f * 0.25f, 0.004f) << "the tip";
    EXPECT_GT(widest(1), widest(4));
}

TEST(Clump, StrandsFollowCoiledCentersTurnByTurn) {
    // A center coiled 12 times round y (radius 0.05, 2 long, 200 points: some 17 a turn), as a guide
    // a Curl coiled (Tonic's ringlets: hair clumped onto curled guides), and strands of 300 points
    // pulled all the way onto it (strength 1 along them). Clump samples such a center finer than
    // its 32 points (clumpCenterSamples: a sample every 15 degrees of turning), so the strands keep
    // the coil round instead of cutting across its turns (32 samples: under 3 a turn).
    constexpr float kRadius = 0.05f, kHeight = 2.0f, kTurns = 12.0f;
    auto coilAt = [&](float t) {
        const float a = 6.2831853f * kTurns * t;
        return Vec3f(kRadius * std::cos(a), kHeight * t, kRadius * std::sin(a));
    };
    std::vector<Vec3f> coil;
    for (int k = 0; k < 200; ++k) coil.push_back(coilAt(static_cast<float>(k) / 199.0f));
    const std::size_t samples = clumpCenterSamples(coil.data(), coil.size());
    EXPECT_GT(samples, 7 * kClumpCenterSamples) << "some 20 samples a turn";
    EXPECT_LE(samples, kClumpCenterSamplesMost);
    const std::vector<Vec3f> straight = test::straightCurve({0, 0, 0}, {0, 1, 0}, 200);
    EXPECT_EQ(clumpCenterSamples(straight.data(), straight.size()), kClumpCenterSamples) << "a straight center as before";
    std::vector<Vec3f> arc;  // a quarter turn: as before
    for (int k = 0; k < 40; ++k) arc.push_back(Vec3f(1.0f - std::cos(0.04f * k), std::sin(0.04f * k), 0.0f));
    EXPECT_EQ(clumpCenterSamples(arc.data(), arc.size()), kClumpCenterSamples);

    auto centers = std::make_shared<GuideSet>();
    centers->add(1, coil);
    auto strands = std::make_shared<StrandSet>();
    for (int k = 0; k < 6; ++k) {
        const float a = 1.0471976f * static_cast<float>(k);
        strands->addStrand(static_cast<StrandId>(k + 1),
                           test::straightCurve({0.12f * std::cos(a), 0, 0.12f * std::sin(a)}, {0, kHeight, 0}, 300));
    }
    auto clump = OperatorRegistry::instance().create(op::kClump);
    clump->params().set("packing", 0.0);  // (onto the axis itself: no lock's thickness)
    clump->params().set("keepLength", false);  // (as saved before keepLength)
    clump->params().set("strength", 1.0);
    clump->params().set("profile", Ramp::constant(1.0f));
    clump->params().set("centersFrom", std::string("inputCurves"));
    EvalContext ctx;
    const StrandsPtr out = valueAs<StrandsPtr>(clump->evaluate(ctx, {Value(StrandsPtr(strands)), Value(GuidesPtr(centers))}));
    ASSERT_TRUE(out);
    ClumpState state;
    ASSERT_TRUE(clumpState(*clump, out, &state));
    EXPECT_EQ(state.samples, samples);
    EXPECT_EQ(state.curves.size(), samples);
    // The densely sampled coil, to measure how far the clumped points lie from it.
    std::vector<Vec3f> fine;
    for (int k = 0; k <= 24000; ++k) fine.push_back(coilAt(static_cast<float>(k) / 24000.0f));
    float farthest = 0.0f, sharpest = 0.0f;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const Vec3f* p = out->strandPoints(s);
        const std::size_t n = out->strandPointCount(s);
        for (std::size_t i = 1; i < n; ++i) {
            float nearest = std::numeric_limits<float>::max();
            for (const Vec3f& q : fine) nearest = std::min(nearest, (p[i] - q).length());
            farthest = std::max(farthest, nearest);
            if (i + 1 < n && i > 1) {
                const Vec3f a = (p[i] - p[i - 1]).normalized(), b = (p[i + 1] - p[i]).normalized();
                sharpest = std::max(sharpest, std::acos(std::clamp(a.dot(b), -1.0f, 1.0f)) * 57.29578f);
            }
        }
    }
    EXPECT_LT(farthest, 0.05f * kRadius) << "on the coil, not across its turns";
    EXPECT_LT(sharpest, 30.0f) << "no corners where the samples were";
    std::printf("[ clump  ] coiled center: %zu samples, the strands within %.5f of the coil, turning %.1f degrees at most\n",
                samples, farthest, sharpest);
}

TEST(Clump, FitLaysEachStrandAlongItsCenterTipToTipAndExtendByItsOwnLength) {
    // A long, a short and a longer strand beside a straight center 1 long up y, at strength 1 all
    // along. pastTip fit (the default, Yeti's and XGen's clumping): each point lands on the
    // center's point at the same share of the center's length as it is of its strand's, so every
    // strand takes the center's length, tip on its tip (nothing bunches past a shorter center's
    // tip). extend: each point on the center's point as far from the root as the point is along
    // its strand, and past the center's tip on up along it: each strand keeps its own length.
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, test::straightCurve({0, 0, 0}, {0, 1, 0}, 8));
    auto strands = std::make_shared<StrandSet>();
    strands->addStrand(1, test::straightCurve({0.1f, 0, 0}, {0, 1, 0}, 8));
    strands->addStrand(2, test::straightCurve({-0.1f, 0, 0.05f}, {0, 0.4f, 0}, 8));
    strands->addStrand(3, test::straightCurve({0, 0, -0.1f}, {0.2f, 1.5f, 0}, 8));
    auto clump = OperatorRegistry::instance().create(op::kClump);
    clump->params().set("packing", 0.0);  // (onto the axis itself: no lock's thickness)
    clump->params().set("keepLength", false);  // (as saved before keepLength)
    clump->params().set("strength", 1.0);
    clump->params().set("profile", Ramp::constant(1.0f));
    clump->params().set("centersFrom", std::string("inputCurves"));
    EvalContext ctx;
    for (const std::string mode : {"fit", "extend"}) {
        clump->params().set("pastTip", mode);
        const StrandsPtr out = valueAs<StrandsPtr>(clump->evaluate(ctx, {Value(StrandsPtr(strands)), Value(GuidesPtr(centers))}));
        ASSERT_TRUE(out);
        for (std::size_t s = 0; s < 3; ++s) {
            const Vec3f* src = strands->strandPoints(s);
            const Vec3f* p = out->strandPoints(s);
            EXPECT_EQ(p[0], src[0]) << "roots stay";
            const float length = arcLength(src, 9);
            float arc = 0.0f;
            for (std::size_t i = 1; i < 9; ++i) {
                arc += (src[i] - src[i - 1]).length();
                const Vec3f expected(0.0f, mode == "fit" ? arc / length : arc, 0.0f);
                EXPECT_NEAR((p[i] - expected).length(), 0.0f, 1e-5f) << mode << " strand " << s << " point " << i;
            }
        }
        const float tip = mode == "fit" ? 1.0f : arcLength(strands->strandPoints(2), 9);
        EXPECT_NEAR(out->strandPoints(1)[8].y, mode == "fit" ? 1.0f : 0.4f, 1e-5f) << mode << ": the short strand's tip";
        EXPECT_NEAR(out->strandPoints(2)[8].y, tip, 1e-5f) << mode << ": the longer strand's tip";
    }
}

TEST(Clump, PastAShorterCentersTipStrandsGoOnAsTheCenterTurned) {
    // Issue #170: a strand longer than its center (keepLength, or pastTip extend) goes on past the
    // center's tip as the center turned toward it (version 5), not straight on along its last
    // segment (version 4). Centers of known shape, each a strand rooted on it 1.6 times as long,
    // pulled onto it all along: a straight center stays straight, an arc goes on round its circle,
    // a coil goes on coiling (curvature and twist), a gentle wave and a steep one (sharp crests,
    // straight flanks) go on waving in phase. Each point past the tip is measured against the shape
    // itself carried on to the same arc length (beside how far the strand lies off it before the
    // tip: the center's samples' chords), and the strand turns no more where the continuation
    // begins than it does before.
    constexpr float kPi = 3.14159265f;
    struct Shape {
        const char* name;
        std::function<Vec3f(float)> at;  // the shape by a parameter 0-1 over 1.6 times the center
        float size;                      // how far off past the tip it may lie, beyond its error before
    };
    const float r = 0.5f;                                 // the arc's radius
    const float coilR = 0.1f, pitch = 0.15f;              // the coil's (about 4 turns on the center)
    const float waveLength = 0.45f;                       // the waves' (about 3 on the center)
    auto wave = [&](float height) {
        return [=](float t) { const float y = 1.6f * 1.4f * t; return Vec3f(height * std::sin(2.0f * kPi * y / waveLength), y, 0.0f); };
    };
    const std::vector<Shape> shapes = {
        {"straight", [](float t) { return Vec3f(0.0f, 1.6f * t, 0.0f); }, 0.002f},
        {"arc", [&](float t) { const float a = 1.6f * 1.2f * t / r; return Vec3f(r - r * std::cos(a), r * std::sin(a), 0.0f); }, 0.005f},
        {"coil", [&](float t) {
             const float a = 1.6f * 4.0f * 2.0f * kPi * t;
             return Vec3f(coilR * std::cos(a) - coilR, pitch * a / (2.0f * kPi), coilR * std::sin(a));
         }, 0.2f * coilR},
        {"wave", wave(0.05f), 0.2f * 0.05f},
        {"steep wave", wave(0.12f), 0.2f * 0.12f},
    };
    for (const Shape& shape : shapes) {
        // The shape densely, its arc lengths: the reference, and the center its first 1/1.6 of it.
        constexpr int kFine = 20000;
        std::vector<Vec3f> fine(kFine + 1);
        std::vector<float> fineArc(kFine + 1, 0.0f);
        for (int k = 0; k <= kFine; ++k) {
            fine[k] = shape.at(static_cast<float>(k) / kFine);
            if (k > 0) fineArc[k] = fineArc[k - 1] + (fine[k] - fine[k - 1]).length();
        }
        auto atArc = [&](float s) {
            const auto it = std::lower_bound(fineArc.begin(), fineArc.end(), s);
            const std::size_t k = std::clamp<std::size_t>(static_cast<std::size_t>(it - fineArc.begin()), 1, kFine);
            const float span = fineArc[k] - fineArc[k - 1];
            const float f = span > 0.0f ? std::clamp((s - fineArc[k - 1]) / span, 0.0f, 1.0f) : 0.0f;
            return fine[k - 1] + (fine[k] - fine[k - 1]) * f;
        };
        std::vector<Vec3f> center;
        for (int k = 0; k * 16 <= kFine * 10 / 16; ++k) center.push_back(fine[k * 16]);  // (1/1.6 of it, 782 points)
        const float centerLength = arcLength(center.data(), center.size());
        const float strandLength = fineArc[kFine] * 0.98f;
        auto centers = std::make_shared<GuideSet>();
        centers->add(1, center);
        auto strands = std::make_shared<StrandSet>();
        strands->addStrand(1, test::straightCurve({0, 0, 0}, {0, strandLength, 0}, 240));
        for (const bool keepLength : {true, false}) {
            for (const int version : {5, 4}) {
                auto clump = OperatorRegistry::instance().create(op::kClump);
                clump->setNodeVersion(version);
                clump->params().set("packing", 0.0);  // (onto the axis itself: no lock's thickness)
                clump->params().set("strength", 1.0);
                clump->params().set("profile", Ramp::constant(1.0f));
                clump->params().set("clumpBy", std::string("centers"));
                clump->params().set("keepLength", keepLength);
                clump->params().set("pastTip", std::string("extend"));
                clump->params().set("tipContinuity", 1.0);  // (all of the turning: 0.5 by default)
                EvalContext ctx;
                const StrandsPtr out = valueAs<StrandsPtr>(clump->evaluate(ctx, {Value(StrandsPtr(strands)), Value(GuidesPtr(centers))}));
                ASSERT_TRUE(out);
                const Vec3f* p = out->strandPoints(0);
                const std::size_t n = out->strandPointCount(0);
                // Off the shape carried on (at each point's own length along the strand), past the
                // tip and before it; the turning between segments, before the tip and across it.
                float worstPast = 0.0f, worstBefore = 0.0f, turnBefore = 0.0f, turnAcross = 0.0f;
                float arc = 0.0f;
                for (std::size_t i = 1; i < n; ++i) {
                    arc += (p[i] - p[i - 1]).length();
                    const float off = (p[i] - atArc(arc)).length();
                    (arc > centerLength ? worstPast : worstBefore) = std::max(arc > centerLength ? worstPast : worstBefore, off);
                    if (i + 1 < n) {
                        const Vec3f a = (p[i] - p[i - 1]).normalized(), b = (p[i + 1] - p[i]).normalized();
                        const float turn = std::acos(std::clamp(a.dot(b), -1.0f, 1.0f));
                        if (arc > 0.6f * centerLength && arc < 0.95f * centerLength) turnBefore = std::max(turnBefore, turn);
                        if (arc > 0.95f * centerLength && arc < 1.1f * centerLength) turnAcross = std::max(turnAcross, turn);
                    }
                }
                const std::string what = std::string(shape.name) + (keepLength ? " keepLength" : " extend") + " v" + std::to_string(version);
                std::printf("[ clump  ] past the tip, %s: %.4f off the shape past it (%.4f before), turning %.2f/%.2f degrees "
                            "across/before\n",
                            what.c_str(), worstPast, worstBefore, turnAcross * 57.29578f, turnBefore * 57.29578f);
                EXPECT_LT(worstBefore, 0.025f) << what << ": on the center (its samples' chords)";
                if (version == 4) {
                    // Straight on past the tip: off any shape that turns.
                    if (std::string(shape.name) != "straight") EXPECT_GT(worstPast, 0.05f) << what;
                    continue;
                }
                // Carried on for half again the center's length (a few turns and waves): the coil and
                // the waves within a fifth of the coil's radius and of the wave's height more than
                // before the tip.
                EXPECT_LT(worstPast, worstBefore + shape.size) << what << ": on as the center turned";
                EXPECT_LT(turnAcross, 1.5f * turnBefore + 0.01f) << what << ": no kink where it begins";
            }
        }
    }
}

TEST(Clump, TipContinuityTakesAShareOfTheTurningAndIsReadPerStrand) {
    // tipContinuity (version 5): past a shorter coiled center's tip, 1 carries on all of its bend
    // (coiling on), 0 none (straight on, the bits of version 4), 0.5 half of it (a looser coil). Mapped
    // (a strand channel of 0 and 1), each strand takes its own share: the bits of that constant.
    constexpr float kPi = 3.14159265f;
    std::vector<Vec3f> center;
    for (int k = 0; k <= 400; ++k) {
        const float a = 3.0f * 2.0f * kPi * static_cast<float>(k) / 400.0f;  // (three turns)
        center.push_back(Vec3f(0.1f * std::cos(a) - 0.1f, 0.15f * a / (2.0f * kPi), 0.1f * std::sin(a)));
    }
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, center);
    auto strands = std::make_shared<StrandSet>();
    const float centerLength = arcLength(center.data(), center.size());
    for (StrandId id : {StrandId{1}, StrandId{2}}) strands->addStrand(id, test::straightCurve({0, 0, 0}, {0, 1.6f * centerLength, 0}, 200));
    strands->addStrandChannel("share", 0.0f) = {0.0f, 1.0f};
    auto run = [&](int version, const ParamValue& continuity) {
        auto clump = OperatorRegistry::instance().create(op::kClump);
        clump->setNodeVersion(version);
        clump->params().set("packing", 0.0);
        clump->params().set("strength", 1.0);
        clump->params().set("profile", Ramp::constant(1.0f));
        clump->params().set("clumpBy", std::string("centers"));
        clump->params().set("tipContinuity", continuity);
        EvalContext ctx;
        return valueAs<StrandsPtr>(clump->evaluate(ctx, {Value(StrandsPtr(strands)), Value(GuidesPtr(centers))}));
    };
    // Turning (radians a unit of length) past the center's tip.
    auto turningPast = [&](const StrandsPtr& out, std::size_t s) {
        const Vec3f* p = out->strandPoints(s);
        const std::size_t n = out->strandPointCount(s);
        float arc = 0.0f, total = 0.0f, length = 0.0f;
        for (std::size_t i = 1; i + 1 < n; ++i) {
            arc += (p[i] - p[i - 1]).length();
            if (arc < centerLength * 1.05f) continue;
            const Vec3f a = (p[i] - p[i - 1]).normalized(), b = (p[i + 1] - p[i]).normalized();
            total += std::acos(std::clamp(a.dot(b), -1.0f, 1.0f));
            length += (p[i] - p[i - 1]).length();
        }
        return length > 0.0f ? total / length : 0.0f;
    };
    const StrandsPtr none = run(5, 0.0), half = run(5, 0.5), all = run(5, 1.0), before = run(4, 1.0);
    ASSERT_TRUE(none && half && all && before);
    EXPECT_EQ(none->positions(), before->positions()) << "0: straight on, as version 4";
    const float t0 = turningPast(none, 0), tHalf = turningPast(half, 0), t1 = turningPast(all, 0);
    std::printf("[ clump  ] tipContinuity 0 / 0.5 / 1: past the tip %.2f / %.2f / %.2f radians a unit\n", t0, tHalf, t1);
    EXPECT_LT(t0, 0.05f);
    EXPECT_GT(t1, 8.0f) << "coiling on (the coil turns 9.5 a unit)";
    EXPECT_NEAR(tHalf, 0.5f * t1, 0.15f * t1) << "half the turning";
    MapRef share;
    share.source = MapRef::Source::Attribute;
    share.name = "share";
    const StrandsPtr mapped = run(5, share);
    ASSERT_TRUE(mapped);
    const std::size_t n = mapped->strandPointCount(0);
    for (std::size_t i = 0; i < n; ++i) {
        EXPECT_EQ(mapped->strandPoints(0)[i], none->strandPoints(0)[i]) << "strand 0 (share 0), point " << i;
        EXPECT_EQ(mapped->strandPoints(1)[i], all->strandPoints(1)[i]) << "strand 1 (share 1), point " << i;
    }
}

TEST(Clump, SoftBordersLoosenTheStrandsNearAClumpsBorder) {
    // borderSoftness (version 6): a strand's pull scaled by smoothstep(0, softness, e), e = (far -
    // near) / (far + near) of its root from its own center's root and the next one's: 1 on its
    // center, 0 on the border, so the strands there stay loose between the clumps. 0: the bits of
    // version 5. Mapped, each strand takes its own. Version 6 writes e (clumpChannel's Edge); a
    // Clump within its clumps takes the least of its own and that: it loosens at their borders.
    // 21 straight strands rooted along x from 0 to 1, pulled all the way (fit: tip to tip).
    auto strands = std::make_shared<StrandSet>();
    for (int k = 0; k <= 20; ++k) strands->addStrand(StrandId(k + 1), test::straightCurve({0.05f * k, 0, 0}, {0, 1, 0}, 15));
    std::vector<float>& own = strands->addStrandChannel("soft", 0.0f);
    for (std::size_t s = 0; s < own.size(); ++s) own[s] = s % 2 ? 0.4f : 0.0f;
    // Two clumps, their centers at x 0.25 and 0.75 leaning apart: tips at x 0 and 1.
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, test::straightCurve({0.25f, 0, 0}, {-0.25f, 1, 0}, 15));
    centers->add(2, test::straightCurve({0.75f, 0, 0}, {0.25f, 1, 0}, 15));
    auto clumpOf = [&](int version, const ParamValue& softness, const StrandsPtr& in, const GuidesPtr& at, const std::string& channel,
                       const std::string& within) {
        auto clump = OperatorRegistry::instance().create(op::kClump);
        clump->setNodeVersion(version);
        clump->params().set("packing", 0.0);
        clump->params().set("strength", 1.0);
        clump->params().set("profile", Ramp::constant(1.0f));
        clump->params().set("keepLength", false);
        clump->params().set("clumpBy", std::string("centers"));
        clump->params().set("clumpChannel", channel);
        clump->params().set("within", within);
        clump->params().set("borderSoftness", softness);
        EvalContext ctx;
        return valueAs<StrandsPtr>(clump->evaluate(ctx, {Value(in), Value(at)}));
    };
    auto tipOf = [](const StrandsPtr& out, std::size_t s) { return out->strandPoints(s)[out->strandPointCount(s) - 1]; };
    const StrandsPtr hard = clumpOf(6, 0.0, strands, centers, "clumpId", "");
    const StrandsPtr before = clumpOf(5, 0.4, strands, centers, "clumpId", "");
    const StrandsPtr soft = clumpOf(6, 0.4, strands, centers, "clumpId", "");
    ASSERT_TRUE(hard && before && soft);
    EXPECT_EQ(hard->positions(), before->positions()) << "0: the bits of version 5";
    const Vec3f tipA(0, 1, 0), tipB(1, 1, 0);
    auto ownTip = [](float x) { return Vec3f(x, 1, 0); };
    // On its center, and as far in from the border as the softness reaches: on its center's tip.
    EXPECT_NEAR((tipOf(soft, 5) - tipA).length(), 0.0f, 1e-5f);
    EXPECT_NEAR((tipOf(soft, 3) - tipA).length(), 0.0f, 1e-5f) << "x 0.15: (0.6 - 0.1) / 0.7 past 0.4";
    EXPECT_NEAR((tipOf(soft, 8) - tipA).length(), 0.0f, 1e-4f) << "x 0.4: (0.35 - 0.15) / 0.5, the softness";
    // x 0.45: (0.3 - 0.2) / 0.5 = 0.2, half the softness: smoothstep 0.5, half its pull.
    EXPECT_NEAR((tipOf(soft, 9) - (ownTip(0.45f) + (tipA - ownTip(0.45f)) * 0.5f)).length(), 0.0f, 1e-4f);
    EXPECT_NEAR((tipOf(soft, 11) - (ownTip(0.55f) + (tipB - ownTip(0.55f)) * 0.5f)).length(), 0.0f, 1e-4f);
    // On the border: not pulled.
    EXPECT_NEAR((tipOf(soft, 10) - ownTip(0.5f)).length(), 0.0f, 1e-5f);
    const auto* edge = hard->strandChannel("clumpIdEdge");
    ASSERT_TRUE(edge) << "written at softness 0 too";
    EXPECT_NEAR((*edge)[5], 1.0f, 1e-6f);
    EXPECT_NEAR((*edge)[9], 0.2f, 1e-5f);
    EXPECT_NEAR((*edge)[10], 0.0f, 1e-6f);
    EXPECT_FALSE(before->strandChannel("clumpIdEdge")) << "version 5: none";
    // borderSoftnessRandom: each clump's softness scaled down at random (by its center), so a
    // strand half the softness in pulls more, never less; on the border still none.
    auto randomized = [&](double share) {
        auto clump = OperatorRegistry::instance().create(op::kClump);
        clump->params().set("packing", 0.0);
        clump->params().set("strength", 1.0);
        clump->params().set("profile", Ramp::constant(1.0f));
        clump->params().set("keepLength", false);
        clump->params().set("clumpBy", std::string("centers"));
        clump->params().set("borderSoftness", 0.4);
        clump->params().set("borderSoftnessRandom", share);
        EvalContext ctx;
        return valueAs<StrandsPtr>(clump->evaluate(ctx, {Value(strands), Value(centers)}));
    };
    const StrandsPtr drawn = randomized(1.0);
    ASSERT_TRUE(drawn);
    EXPECT_EQ(randomized(0.0)->positions(), soft->positions()) << "0: as without";
    auto pulled = [&](const StrandsPtr& out, std::size_t s, const Vec3f& to, float x) {
        return (tipOf(out, s) - ownTip(x)).length() / (to - ownTip(x)).length();
    };
    EXPECT_GE(pulled(drawn, 9, tipA, 0.45f), 0.5f - 1e-4f);
    EXPECT_GE(pulled(drawn, 11, tipB, 0.55f), 0.5f - 1e-4f);
    EXPECT_GT(pulled(drawn, 9, tipA, 0.45f) + pulled(drawn, 11, tipB, 0.55f), 1.0f + 1e-3f) << "some clump softer";
    EXPECT_NEAR((tipOf(drawn, 10) - ownTip(0.5f)).length(), 0.0f, 1e-5f);
    // Mapped (a channel of 0.4 on the odd strands, 0 on the even): each strand its own softness.
    MapRef map;
    map.source = MapRef::Source::Attribute;
    map.name = "soft";
    const StrandsPtr mapped = clumpOf(6, map, strands, centers, "clumpId", "");
    ASSERT_TRUE(mapped);
    for (std::size_t s = 0; s < strands->strandCount(); ++s) {
        EXPECT_EQ(tipOf(mapped, s), tipOf(s % 2 ? soft : hard, s)) << "strand " << s;
    }

    // Within its clumps (clumpChannel clumpId): four smaller clumps, two in each, their tips apart.
    auto smaller = std::make_shared<GuideSet>();
    const float xs[4] = {0.1f, 0.4f, 0.6f, 0.9f};
    for (int k = 0; k < 4; ++k) smaller->add(StrandId(11 + k), test::straightCurve({xs[k], 0, 0}, {0, 1, 0.1f * (k + 1)}, 15));
    auto at = [&](int k) { return Vec3f(xs[k], 1, 0.1f * (k + 1)); };
    const StrandsPtr inside = clumpOf(6, 0.4, hard, smaller, "subClumpId", "clumpId");
    const StrandsPtr insideHard = clumpOf(6, 0.0, hard, smaller, "subClumpId", "clumpId");
    ASSERT_TRUE(inside && insideHard);
    // x 0.5, on the bigger clumps' border (its edge there 0): not pulled, though its own group's
    // centers alone (0.1 and 0.4 away: 0.6) would pull it whole.
    EXPECT_NEAR((tipOf(inside, 10) - tipOf(hard, 10)).length(), 0.0f, 1e-5f);
    EXPECT_GT((tipOf(insideHard, 10) - tipOf(hard, 10)).length(), 0.1f) << "softness 0: pulled whole";
    // x 0.45: its own edge 0.75 (0.05 and 0.35 away), the bigger clump's 0.2: half the softness,
    // half its pull.
    EXPECT_NEAR((tipOf(inside, 9) - (tipOf(hard, 9) + (at(1) - tipOf(hard, 9)) * 0.5f)).length(), 0.0f, 1e-4f);
    const auto* subEdge = inside->strandChannel("subClumpIdEdge");
    ASSERT_TRUE(subEdge);
    EXPECT_NEAR((*subEdge)[9], 0.2f, 1e-5f) << "the least of both, for a Clump within these";
    // Rooted on a smaller clump's center (x 0.1), far from every border: its own center alone.
    EXPECT_NEAR((tipOf(inside, 2) - at(0)).length(), 0.0f, 1e-4f);
}

TEST(Clump, KeepingLengthPastAShortenedPullStrandsGoOnAsThePullTurned) {
    // Issue #170: a pull blends the strand's own shape into its center's by the profile; where the
    // two run different ways the blend is shorter than the strand, and keepLength's walk along it
    // runs past its end. Version 4 went on straight there; version 5 goes on as the pulled shape
    // bent toward its end. A straight strand pulled (profile 0 at the root to 1 at the tip) onto a
    // longer center winding away from it, a wave and a coil (the blend of a straight way and a winding
    // one is shorter than either). Past the pulled shape's end the strand
    // turns about as much a unit of length as it did just before, and no more where it begins.
    constexpr float kPi = 3.14159265f;
    struct Shape {
        const char* name;
        std::function<Vec3f(float)> at;  // the center by arc-ish parameter 0-1 (3 long)
    };
    const std::vector<Shape> shapes = {
        {"wave", [&](float t) { const float y = 3.0f * t; return Vec3f(0.08f * std::sin(2.0f * kPi * y / 0.45f), y, 0.0f); }},
        {"coil", [&](float t) {
             const float a = 3.0f * t / 0.18f;  // (radius 0.1, pitch 0.15 a turn: about 0.18 a radian)
             return Vec3f(0.1f * std::cos(a) - 0.1f, 0.15f * a / (2.0f * kPi), 0.1f * std::sin(a));
         }},
    };
    for (const Shape& shape : shapes) {
        std::vector<Vec3f> center;
        for (int k = 0; k <= 600; ++k) center.push_back(shape.at(static_cast<float>(k) / 600.0f));
        auto centers = std::make_shared<GuideSet>();
        centers->add(1, center);
        auto strands = std::make_shared<StrandSet>();
        strands->addStrand(1, test::straightCurve({0, 0, 0}, {0, 1.4f, 0.4f}, 120));
        const float length = arcLength(strands->strandPoints(0), strands->strandPointCount(0));
        float tipTurn[2] = {0.0f, 0.0f};
        for (const int version : {5, 4}) {
            auto clump = OperatorRegistry::instance().create(op::kClump);
            clump->setNodeVersion(version);
            clump->params().set("packing", 0.0);
            clump->params().set("strength", 1.0);
            clump->params().set("profile", Ramp::linear(0.0f, 1.0f));
            clump->params().set("clumpBy", std::string("centers"));
            clump->params().set("keepLength", true);
            EvalContext ctx;
            const StrandsPtr out = valueAs<StrandsPtr>(clump->evaluate(ctx, {Value(StrandsPtr(strands)), Value(GuidesPtr(centers))}));
            ASSERT_TRUE(out);
            const Vec3f* p = out->strandPoints(0);
            const std::size_t n = out->strandPointCount(0);
            // Turning a unit of length over a share of the strand; the most at one joint.
            auto turning = [&](float lo, float hi, float& most) {
                float total = 0.0f, length = 0.0f, arc = 0.0f;
                const float all = arcLength(p, n);
                most = 0.0f;
                for (std::size_t i = 1; i + 1 < n; ++i) {
                    arc += (p[i] - p[i - 1]).length();
                    if (arc < lo * all || arc > hi * all) continue;
                    const Vec3f a = (p[i] - p[i - 1]).normalized(), b = (p[i + 1] - p[i]).normalized();
                    const float turn = std::acos(std::clamp(a.dot(b), -1.0f, 1.0f));
                    total += turn;
                    most = std::max(most, turn);
                    length += (p[i] - p[i - 1]).length();
                }
                return length > 0.0f ? total / length : 0.0f;
            };
            float mostBefore = 0.0f, mostTip = 0.0f;
            const float before = turning(0.6f, 0.8f, mostBefore), tip = turning(0.88f, 1.0f, mostTip);
            tipTurn[version == 5 ? 0 : 1] = tip / before;
            const std::string what = std::string(shape.name) + " v" + std::to_string(version);
            std::printf("[ clump  ] keepLength past a shortened pull, %s: %.2f/%.2f radians a unit tip/before, most %.2f/%.2f "
                        "degrees, %.4f long (strand %.4f)\n",
                        what.c_str(), tip, before, mostTip * 57.29578f, mostBefore * 57.29578f, arcLength(p, n), length);
            EXPECT_NEAR(arcLength(p, n), length, 1e-3f) << what << ": its length kept";
            if (version == 5) {
                EXPECT_GT(tip, 0.6f * before) << what << ": on as the pull turned";
                EXPECT_LT(mostTip, 1.5f * mostBefore + 0.01f) << what << ": no kink";
            }
        }
        EXPECT_LT(tipTurn[1], 0.25f) << shape.name << ": version 4 went on straight";
    }
}

TEST(Clump, OwnCentersAreKeptAcrossAStrengthTweakAndTheSameOnOneThread) {
    // A Clump picking its own centers (no centers input), by count and by size on a scalp (the
    // darts thrown on it): a strength tweak keeps the same centers (its pick is kept, keyed on
    // what the pick reads), the result is what a fresh node makes, and one thread and many agree
    // to the bit.
    for (const bool bySize : {false, true}) {
        LookGraph lg(1500.0);
        const NodeId clump = lg.add(op::kClump, lg.scatter);
        lg.g.node(clump).params().set("clumpBy", std::string(bySize ? "size" : "count"));
        lg.g.node(clump).params().set("count", std::int64_t{40});
        lg.g.node(clump).params().set("size", 0.15);
        lg.g.node(clump).params().set("strength", 0.7);
        const StrandsPtr first = lg.eval(clump);
        const std::vector<float> ids = *first->strandChannel("clumpId");
        std::size_t clumps = 0;
        for (const float id : ids) clumps = std::max(clumps, static_cast<std::size_t>(id) + 1);
        EXPECT_GT(clumps, 20u) << (bySize ? "size" : "count");
        lg.g.node(clump).params().set("strength", 0.75);
        const StrandsPtr tweaked = lg.eval(clump);
        EXPECT_EQ(*tweaked->strandChannel("clumpId"), ids) << "the same centers after a strength tweak";
        EXPECT_NE(tweaked->positions(), first->positions());

        LookGraph fresh(1500.0);
        const NodeId again = fresh.add(op::kClump, fresh.scatter);
        fresh.g.node(again).params() = lg.g.node(clump).params();
        const StrandsPtr made = fresh.eval(again);
        EXPECT_EQ(made->positions(), tweaked->positions()) << "a fresh node makes the same";
#if GROOMLAB_HAS_TBB
        StrandsPtr serial;
        tbb::task_arena single(1);
        single.execute([&] {
            LookGraph one(1500.0);
            const NodeId node = one.add(op::kClump, one.scatter);
            one.g.node(node).params() = lg.g.node(clump).params();
            serial = one.eval(node);
        });
        EXPECT_EQ(serial->positions(), tweaked->positions()) << "one thread and many agree";
        EXPECT_EQ(*serial->strandChannel("clumpId"), ids);
#endif
    }
}

TEST(Noise, ClumpCoherenceWavesEachClumpAsOne) {
    // coherence clump: the strands of a clump (their clumpId) draw one noise, so straight strands
    // alike in length move alike point by point; another clump waves its own way; a strand in no
    // clump (-1) its own. Without the channel: each strand its own noise, and a note.
    auto s = std::make_shared<StrandSet>();
    std::vector<float>* clumps = nullptr;
    for (int k = 0; k < 6; ++k) {
        s->addStrand(static_cast<StrandId>(100 + k), test::straightCurve({0.1f * static_cast<float>(k), 0, 0}, {0, 1, 0}, 17));
    }
    clumps = &s->addStrandChannel("clumpId", -1.0f);
    *clumps = {3, 3, 3, 8, 8, -1};
    auto noise = OperatorRegistry::instance().create(op::kNoise);
    noise->params().set("amplitude", 0.1);
    noise->params().set("frequency", 3.0);
    noise->params().set("keepLength", false);
    noise->params().set("coherence", std::string("clump"));
    EvalContext ctx;
    const StrandsPtr out = valueAs<StrandsPtr>(noise->evaluate(ctx, {Value(StrandsPtr(s))}));
    auto moved = [&](std::size_t strand, std::size_t i) { return out->strandPoints(strand)[i] - s->strandPoints(strand)[i]; };
    float within = 0.0f, across = 0.0f, alone = 0.0f;
    for (std::size_t i = 1; i < 17; ++i) {
        within = std::max({within, (moved(0, i) - moved(1, i)).length(), (moved(0, i) - moved(2, i)).length(),
                           (moved(3, i) - moved(4, i)).length()});
        across = std::max(across, (moved(0, i) - moved(3, i)).length());
        alone = std::max(alone, (moved(5, i) - moved(0, i)).length());
    }
    EXPECT_LT(within, 1e-6f) << "a clump's strands wave as one";
    EXPECT_GT(across, 0.01f) << "another clump waves its own way";
    EXPECT_GT(alone, 0.01f) << "a strand in no clump has its own noise";
    // No such channel: each strand its own.
    noise->params().set("clumpChannel", std::string("none"));
    const StrandsPtr own = valueAs<StrandsPtr>(noise->evaluate(ctx, {Value(StrandsPtr(s))}));
    noise->params().set("coherence", std::string("strand"));
    EXPECT_EQ(own->positions(), valueAs<StrandsPtr>(noise->evaluate(ctx, {Value(StrandsPtr(s))}))->positions());
}

TEST(Repel, PartsTheHairAsANegativeClumpDid) {
    // The Repel node: the strands near its centers (whiskers) pushed out, as a Clump of that
    // strength negated pushes them, to the bit; a mapped strength too (its range negated). The
    // strands far from every center stay as they came.
    LookGraph lg(3000.0);
    const StrandsPtr before = lg.eval(lg.scatter);
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, test::straightCurve({0.5f, 0, 0.5f}, {0, 2, 0}, 8));
    centers->add(2, test::straightCurve({0.1f, 0, 0.15f}, {0.8f, 0.15f, 0}, 8));
    lg.ext.set("centers", GuidesPtr(centers), 7);
    const NodeId src = lg.g.addNode(op::kGuides);
    lg.g.node(src).params().set("input", std::string("centers"));
    const NodeId repel = lg.add(op::kRepel, lg.scatter);
    lg.g.connect(src, repel, 1);
    lg.g.node(repel).params().set("strength", 0.8);
    lg.g.node(repel).params().set("radius", 0.12);
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.connect(src, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputCurves"));
    lg.g.node(clump).params().set("strength", -0.8);
    lg.g.node(clump).params().set("profile", Ramp::constant(1.0f));
    lg.g.node(clump).params().set("repelRadius", 0.12);
    lg.g.node(clump).params().set("packing", 0.0);
    const StrandsPtr parted = lg.eval(repel), negative = lg.eval(clump);
    ASSERT_EQ(parted->pointCount(), negative->pointCount());
    EXPECT_EQ(parted->positions(), negative->positions());
    EXPECT_GT(maxDisplacement(*parted, *before), 0.01f) << "some strands parted";
    // Mapped: a range of 0.2 to 0.8, as a Clump's of -0.2 to -0.8.
    MapRef map;
    map.source = MapRef::Source::Expression;
    map.name = "rand";
    map.min = 0.2f;
    map.max = 0.8f;
    lg.g.node(repel).params().set("strength", map);
    MapRef negated = map;
    negated.min = -0.2f;
    negated.max = -0.8f;
    lg.g.node(clump).params().set("strength", negated);
    EXPECT_EQ(lg.eval(repel)->positions(), lg.eval(clump)->positions());
}

TEST(Clump, NegativeStrengthPartsTheStrandsAroundTheirCenters) {
    // Fur standing up from the plane; a long whisker standing at (0.5, 0.5), one lying low along
    // the skin, and one exactly on a strand: a negative strength pushes the fur within the repel
    // radius away from them, roots and lengths kept, never into the skin; the rest stays bit for bit.
    LookGraph lg(3000.0);
    const StrandsPtr before = lg.eval(lg.scatter);
    ASSERT_GT(before->strandCount(), 1000u);
    const Vec3f onStrand = before->strandPoints(0)[0];
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, test::straightCurve({0.5f, 0, 0.5f}, {0, 2, 0}, 8));
    centers->add(2, test::straightCurve({0.1f, 0, 0.15f}, {0.8f, 0.15f, 0}, 8));
    centers->add(3, test::straightCurve(onStrand, {0, 1, 0}, 8));
    lg.ext.set("centers", GuidesPtr(centers), 7);
    const NodeId src = lg.g.addNode(op::kGuides);
    lg.g.node(src).params().set("input", std::string("centers"));
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.connect(src, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputCurves"));  // part around the whiskers themselves
    lg.g.node(clump).params().set("strength", -0.8);
    lg.g.node(clump).params().set("profile", Ramp::linear(1.0f, 1.0f));
    const float radius = 0.12f;
    lg.g.node(clump).params().set("repelRadius", static_cast<double>(radius));
    const StrandsPtr out = lg.eval(clump);
    ASSERT_EQ(out->pointCount(), before->pointCount());
    const std::vector<int> centerOf = centerIndices(lg, clump, out);

    // Distance across the upright whisker (it is straight up: in the plane).
    auto across = [](const Vec3f& p) { return std::hypot(p.x - 0.5f, p.z - 0.5f); };
    std::size_t parted = 0, untouched = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const Vec3f* a = before->strandPoints(s);
        const Vec3f* b = out->strandPoints(s);
        const std::size_t n = out->strandPointCount(s);
        EXPECT_EQ(b[0], a[0]);  // roots stay
        for (std::size_t i = 1; i < n; ++i) {
            EXPECT_NEAR((b[i] - b[i - 1]).length(), (a[i] - a[i - 1]).length(), 1e-5f) << "lengths kept";
            EXPECT_GE(b[i].y, -1e-6f) << "never into the skin";
        }
        const int clumpId = centerOf[s];
        if (clumpId == 0 && across(a[0]) < 0.8f * radius && across(a[0]) > 1e-3f) {
            ++parted;
            for (std::size_t i = 1; i < n; ++i) EXPECT_GT(across(b[i]), across(a[i]) + 1e-3f) << "pushed away";
        }
        // Beyond the radius of its center (straight strands: every point as far as the root).
        const Vec3f* c = centers->guides()[static_cast<std::size_t>(clumpId)].points.data();
        const float rootDistance = clumpId == 1 ? 1.0f : std::hypot(a[0].x - c[0].x, a[0].z - c[0].z);
        if (clumpId != 1 && rootDistance > 2.0f * radius * 1.01f) {
            ++untouched;
            EXPECT_EQ(std::memcmp(a, b, n * sizeof(Vec3f)), 0) << "beyond twice the radius: as it came";
        }
    }
    EXPECT_GT(parted, 10u);
    EXPECT_GT(untouched, before->strandCount() / 2);
    // The strand the third center sits on goes some way of its own (its root's offset is none).
    EXPECT_GT(maxDisplacement(*out, *before), 0.05f);
    const Vec3f* onIt = out->strandPoints(0);
    EXPECT_GT(std::hypot(onIt[out->strandPointCount(0) - 1].x - onStrand.x, onIt[out->strandPointCount(0) - 1].z - onStrand.z),
              0.05f);

    // A weaker push moves less; strength 0 moves nothing.
    lg.g.node(clump).params().set("strength", -0.3);
    const StrandsPtr weaker = lg.eval(clump);
    EXPECT_LT(maxDisplacement(*weaker, *before), maxDisplacement(*out, *before));
    lg.g.node(clump).params().set("strength", 0.0);
    EXPECT_EQ(maxDisplacement(*lg.eval(clump), *before), 0.0f);
}

TEST(Clump, ScatteredPointsAsCentersPlaceClumpsTheStrandsShape) {
    // Long strands bending over (Interpolate from guides 3 long), clumped toward a sparse Scatter's
    // straight spikes 1 long, fed straight in (strands as centers, no ToGuides). centersFrom
    // inputPoints: the spikes only place the clumps, each clump's axis is the strand it gathers
    // nearest its spike, so the strands keep their length and their tips stay where they grew.
    // inputCurves pulls them onto the spikes themselves: past a spike's tip every point
    // gathers at it, the strands' lengths lost.
    LookGraph lg(1500.0);
    auto guides = std::make_shared<GuideSet>();
    std::uint64_t id = 1;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            const Vec3f root(0.15f + 0.35f * static_cast<float>(i), 0.0f, 0.15f + 0.35f * static_cast<float>(j));
            std::vector<Vec3f> pts;  // an arc of radius 2 over 1.5 radians: 3 long, up then over along x
            for (int k = 0; k < 16; ++k) {
                const float a = 1.5f * static_cast<float>(k) / 15.0f;
                pts.push_back(root + Vec3f(2.0f * (1.0f - std::cos(a)), 2.0f * std::sin(a), 0.0f));
            }
            guides->add(id++, pts);
        }
    }
    lg.ext.set("guides", GuidesPtr(guides), 17);
    const NodeId guideNode = lg.g.addNode(op::kGuides);
    const NodeId interp = lg.add(op::kInterpolate, lg.scatter);
    lg.g.connect(guideNode, interp, 1);
    const NodeId spots = lg.add(op::kScatter, lg.scalp);
    lg.g.node(spots).params().set("density", 25.0);
    lg.g.node(spots).params().set("seed", std::int64_t{4});
    const NodeId clump = lg.add(op::kClump, interp);
    lg.g.node(clump).params().set("keepLength", false);  // (as saved before keepLength)
    lg.g.connect(spots, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputPoints"));
    lg.g.node(clump).params().set("strength", 0.8);

    const StrandsPtr before = lg.eval(interp);
    const StrandsPtr centers = lg.eval(spots);
    ASSERT_GT(centers->strandCount(), 12u);
    ASSERT_LT(centers->strandCount(), 50u);
    struct Look {
        float worstLength = 0.0f;  // the largest share of its length a strand gained or lost
        float meanTipMove = 0.0f;  // how far the tips moved, on average
        std::size_t clumps = 0;    // distinct clump IDs
        bool allClumped = true;
    };
    auto look = [&](const StrandsPtr& out) {
        Look l;
        const std::vector<float>* ids = out->strandChannel("clumpId");
        EXPECT_TRUE(ids);
        std::set<int> seen;
        double moved = 0.0;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const std::size_t n = out->strandPointCount(s);
            const float was = arcLength(before->strandPoints(s), n), now = arcLength(out->strandPoints(s), n);
            l.worstLength = std::max(l.worstLength, std::abs(now / was - 1.0f));
            moved += (out->strandPoints(s)[n - 1] - before->strandPoints(s)[n - 1]).length();
            const int c = ids ? static_cast<int>((*ids)[s]) : -1;
            l.allClumped = l.allClumped && c >= 0;
            seen.insert(c);
        }
        l.meanTipMove = static_cast<float>(moved / static_cast<double>(out->strandCount()));
        l.clumps = seen.size();
        return l;
    };

    const StrandsPtr fromStrands = lg.eval(clump);
    const Look strands = look(fromStrands);
    EXPECT_TRUE(strands.allClumped);
    EXPECT_GT(strands.clumps, centers->strandCount() * 3 / 4) << "about a clump a spike";
    EXPECT_LT(strands.worstLength, 0.1f) << "the strands keep their length";
    EXPECT_LT(strands.meanTipMove, 0.2f) << "the tips stay by where they grew, gathered into clumps";
    EXPECT_GT(strands.meanTipMove, 0.01f) << "they clump";
    ClumpState state;
    ASSERT_TRUE(clumpState(lg.g.node(clump), fromStrands, &state));
    ASSERT_EQ(state.axes.size(), state.centerGuides.size());
    for (std::size_t c = 0; c < state.axes.size(); ++c) {
        if (state.axes[c] == kNoClumpCenter) continue;
        const std::uint32_t a = state.axes[c];
        EXPECT_EQ((*state.assigned)[a], c) << "an axis is a strand of its own clump";
        const Vec3f tip = before->strandPoints(a)[before->strandPointCount(a) - 1];
        EXPECT_NEAR((state.curves[(c + 1) * state.samples - 1] - tip).length(), 0.0f, 1e-4f) << "its curve is the axis strand";
    }
    // The spikes' own shape (inputCurves): onto 1-long spikes, the strands lose their
    // length and their tips move to the spikes' tips, every point to the bit as before.
    lg.g.node(clump).params().set("centersFrom", std::string("inputCurves"));
    const StrandsPtr fromCenters = lg.eval(clump);
    const Look spikes = look(fromCenters);
    EXPECT_TRUE(spikes.allClumped);
    EXPECT_GT(spikes.worstLength, 0.3f);
    EXPECT_GT(spikes.meanTipMove, 1.0f);
    std::printf("[ clump  ] scattered centers: from strands, lengths within %.3f, tips moved %.3f; from the spikes, %.3f and "
                "%.3f\n",
                strands.worstLength, strands.meanTipMove, spikes.worstLength, spikes.meanTipMove);
    // How far apart two results' points lie at most (the same strands).
    auto apart = [](const StrandSet& a, const StrandSet& b) {
        float worst = 0.0f;
        for (std::size_t s = 0; s < a.strandCount(); ++s) {
            for (std::size_t k = 0; k < a.strandPointCount(s); ++k) {
                worst = std::max(worst, (a.strandPoints(s)[k] - b.strandPoints(s)[k]).length());
            }
        }
        return worst;
    };
    // The spikes as guides (ToGuides, the only way in before strands were taken): as from the
    // curves (a guide's few points followed along the smooth curve through them, straight here).
    const NodeId asGuides = lg.add(op::kToGuides, spots);
    lg.g.connect(asGuides, clump, 1);
    const StrandsPtr fromGuides = lg.eval(clump);
    ASSERT_EQ(fromGuides->strandCount(), fromCenters->strandCount());
    EXPECT_LT(apart(*fromGuides, *fromCenters), 1e-3f);
    // pastTip extend: past a spike's tip the strands go on along it, keeping their length.
    lg.g.node(clump).params().set("pastTip", std::string("extend"));
    const Look extended = look(lg.eval(clump));
    EXPECT_LT(extended.worstLength, 0.5f * spikes.worstLength);
    lg.g.node(clump).params().set("pastTip", std::string("fit"));

    // Centers that are strands of its own (ToGuides of them): either way alike (as guides, the
    // smooth curve through each one's points; as points, its axis strand itself).
    const NodeId own = lg.add(op::kToGuides, interp);
    lg.g.node(own).params().set("fraction", 0.03);
    lg.g.connect(own, clump, 1);
    const StrandsPtr ownCurves = lg.eval(clump);
    lg.g.node(clump).params().set("centersFrom", std::string("inputPoints"));
    const StrandsPtr ownPoints = lg.eval(clump);
    ASSERT_EQ(ownPoints->strandCount(), ownCurves->strandCount());
    std::printf("[ clump  ] own strands as guides vs as points: %.5f apart at most\n", apart(*ownPoints, *ownCurves));
    EXPECT_LT(apart(*ownPoints, *ownCurves), 0.02f);

    // Centers of a single point (a root, no curve): placed clumps from the strands; nothing from
    // the centers' own shape (none).
    auto points = std::make_shared<GuideSet>();
    for (std::size_t s = 0; s < centers->strandCount(); ++s) points->add(100 + s, {centers->strandPoints(s)[0]});
    lg.ext.set("points", GuidesPtr(points), 23);
    const NodeId pointNode = lg.g.addNode(op::kGuides);
    lg.g.node(pointNode).params().set("input", std::string("points"));
    lg.g.connect(pointNode, clump, 1);
    const Look single = look(lg.eval(clump));
    EXPECT_TRUE(single.allClumped);
    EXPECT_GT(single.clumps, centers->strandCount() * 3 / 4);
    EXPECT_LT(single.worstLength, 0.1f);
    lg.g.node(clump).params().set("centersFrom", std::string("inputCurves"));
    // Points shape no clump: version 4 places them and each follows the hair (as inputPoints);
    // a Clump saved before version 4 has no curves to follow.
    const Look spotted = look(lg.eval(clump));
    EXPECT_TRUE(spotted.allClumped);
    EXPECT_LT(spotted.worstLength, 0.1f);
    lg.g.node(clump).setNodeVersion(3);
    EXPECT_FALSE(look(lg.eval(clump)).allClumped) << "no curves to follow";
}

TEST(ClumpCenters, PicksSpreadStableCenters) {
    LookGraph lg(2000.0);
    const NodeId auto1 = lg.add(op::kClump, lg.scatter);
    lg.g.node(auto1).params().set("count", std::int64_t{40});
    lg.g.node(auto1).params().set("randomness", 0.0);  // the even centers
    const GuidesPtr a = ownCenters(lg, auto1);
    ASSERT_TRUE(a);
    EXPECT_GE(a->size(), 34u);  // about the count
    EXPECT_LE(a->size(), 50u);

    const float spacing = 0.45f * std::sqrt(1.0f / 40.0f);  // relaxed apart as Scatter's even roots (none much closer)
    for (std::size_t i = 0; i < a->size(); ++i) {
        for (std::size_t j = i + 1; j < a->size(); ++j) {
            EXPECT_GE((a->guides()[i].points[0] - a->guides()[j].points[0]).length(), spacing * 0.99f * 0.99f);  // (1% steps)
        }
    }
    lg.g.clearCache();
    const GuidesPtr b = ownCenters(lg, auto1);
    ASSERT_EQ(a->size(), b->size());
    for (std::size_t i = 0; i < a->size(); ++i) EXPECT_EQ(a->guides()[i].id, b->guides()[i].id);
}

TEST(ClumpCenters, RandomnessSpreadsOrScattersTheCentersAsScatterDoes) {
    // randomness 0: the centers are kept apart, relaxed as Scatter's even roots (every one about the
    // average spacing from its nearest, none closer than half of it), about the count; 1: each moved to a random spot
    // up to a spacing from its even one, so some sit side by side; in between, in between; past 1
    // farther still. The same centers (count and IDs) at every randomness. On a sphere the spacing
    // comes from the scalp's own area, so 0 spreads as evenly there as on a plane.
    auto nearest = [](const GuideSet& g) {
        std::vector<float> d(g.size(), 1e30f);
        for (std::size_t i = 0; i < g.size(); ++i) {
            for (std::size_t j = 0; j < g.size(); ++j) {
                if (i != j) d[i] = std::min(d[i], (g.guides()[i].points[0] - g.guides()[j].points[0]).length());
            }
        }
        return d;
    };
    auto centers = [](double randomness, MeshPtr scalp) {
        LookGraph lg(20000.0);
        lg.ext.set("scalp", scalp, scalp->surfaceHash());
        const NodeId auto1 = lg.add(op::kClump, lg.scatter);
        lg.g.node(auto1).params().set("count", std::int64_t{60});
        lg.g.node(auto1).params().set("randomness", randomness);
        return ownCenters(lg, auto1);
    };
    for (const MeshPtr& scalp : {test::makePlane(8, 1.0f), test::makeSphere(24, 48, 0.5f)}) {
        const float average = std::sqrt(scalp->restTotalArea() / 60.0f);
        const GuidesPtr even = centers(0.0, scalp), half = centers(0.5, scalp), random = centers(1.0, scalp),
                        over = centers(1.8, scalp);
        ASSERT_TRUE(even && half && random && over);
        std::printf("[ centers  ] %zu triangles: %zu of 60\n", scalp->triangleCount(), even->size());
        EXPECT_GE(even->size(), 51u);  // about the count
        EXPECT_LE(even->size(), 69u);
        // The same centers whatever the randomness (ownCenters names each by the strand it lands
        // on: the count stays).
        for (const GuidesPtr& c : {half, random, over}) EXPECT_EQ(c->size(), even->size());
        auto stats = [](const std::vector<float>& d, float* least, float* mean) {
            *least = 1e30f;
            *mean = 0.0f;
            for (const float x : d) *least = std::min(*least, x), *mean += x / static_cast<float>(d.size());
        };
        float minEven = 0, meanEven = 0, minHalf = 0, meanHalf = 0, minRandom = 0, meanRandom = 0, minOver = 0, meanOver = 0;
        stats(nearest(*even), &minEven, &meanEven);
        stats(nearest(*half), &minHalf, &meanHalf);
        stats(nearest(*random), &minRandom, &meanRandom);
        stats(nearest(*over), &minOver, &meanOver);
        std::printf("[ centers  ] nearest, of the average spacing: even %.2f (closest %.2f), half %.2f (%.2f), random "
                    "%.2f (%.2f), 1.8 %.2f (%.2f)\n", meanEven / average, minEven / average, meanHalf / average,
                    minHalf / average, meanRandom / average, minRandom / average, meanOver / average, minOver / average);
        EXPECT_GE(minEven, 0.5f * average * 0.98f);  // (the spacing in 1% steps)
        EXPECT_LT(minHalf, minEven);
        EXPECT_LT(meanHalf, meanEven);
        EXPECT_LT(meanRandom, meanHalf);
        EXPECT_LT(meanOver, meanHalf);  // past 1 random still (as white noise: about half the spacing)
        EXPECT_LT(minRandom, 0.3f * average);  // some side by side
    }
}

TEST(ClumpCenters, ASizeGivesClumpsThatFarApartHoweverBigTheScalp) {
    // size (a length): the count is the area strands cover over size squared, the spacing the
    // size's share: on the unit plane, size 0.1 asks for about 100 clumps, 0.2 for about 25.
    auto centers = [](double size, double randomness = 0.3) {
        LookGraph lg(4000.0);
        const NodeId auto1 = lg.add(op::kClump, lg.scatter);
        lg.g.node(auto1).params().set("clumpBy", std::string("size"));
        lg.g.node(auto1).params().set("count", std::int64_t{3});  // not read: clumpBy size
        lg.g.node(auto1).params().set("size", size);
        lg.g.node(auto1).params().set("randomness", randomness);
        return ownCenters(lg, auto1);
    };
    const GuidesPtr small = centers(0.1), big = centers(0.2);
    ASSERT_TRUE(small && big);
    EXPECT_GE(small->size(), 60u);
    EXPECT_LE(small->size(), 115u);  // (the plane's edges hold a few more)
    const double ratio = static_cast<double>(small->size()) / static_cast<double>(big->size());
    EXPECT_GT(ratio, 2.5);  // (4 but for the plane's edges, which the bigger clumps reach more of)
    EXPECT_LT(ratio, 5.0);
    // At randomness 0 kept kEvenShare of the size apart.
    const GuidesPtr even = centers(0.1, 0.0);
    for (std::size_t i = 0; i < even->size(); ++i) {
        for (std::size_t j = i + 1; j < even->size(); ++j) {
            EXPECT_GE((even->guides()[i].points[0] - even->guides()[j].points[0]).length(), 0.7f * 0.1f * 0.99f);
        }
    }
    // The clumps the strands are in: as many.
    LookGraph lg(4000.0);
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.node(clump).params().set("clumpBy", std::string("size"));
    lg.g.node(clump).params().set("size", 0.1);
    const StrandsPtr out = lg.eval(clump);
    const std::vector<float>* ids = out->strandChannel("clumpId");
    ASSERT_NE(ids, nullptr);
    std::set<long> clumps;
    for (const float c : *ids) clumps.insert(std::lround(c));
    EXPECT_GE(clumps.size(), 60u);
    EXPECT_LE(clumps.size(), 115u);
}

TEST(ClumpCenters, ClumpByReadsOnlyTheOneItPicks) {
    // clumpBy count: the size does nothing; clumpBy size: the count does nothing (the catalog shows
    // each only with its clumpBy, and clumpBy only with centersFrom pick).
    auto centers = [](const std::string& by, std::int64_t count, double size) {
        LookGraph lg(4000.0);
        const NodeId auto1 = lg.add(op::kClump, lg.scatter);
        lg.g.node(auto1).params().set("clumpBy", by);
        lg.g.node(auto1).params().set("count", count);
        lg.g.node(auto1).params().set("size", size);
        const GuidesPtr out = ownCenters(lg, auto1);
        std::vector<std::uint64_t> ids;
        for (const Guide& g : out->guides()) ids.push_back(g.id);
        return ids;
    };
    EXPECT_EQ(centers("count", 40, 0.05), centers("count", 40, 0.3));
    EXPECT_EQ(centers("size", 10, 0.2), centers("size", 90, 0.2));
    EXPECT_NE(centers("count", 40, 0.2), centers("size", 40, 0.2));
    EXPECT_TRUE(centers("size", 40, 0.0).empty());  // size 0: no clumps
    for (const nlohmann::json& op : nlohmann::json::parse(operatorSpecsJson())) {
        if (op["type"] != "Clump") continue;
        for (const nlohmann::json& p : op["params"]) {
            if (p["name"] == "count") EXPECT_EQ(p["showWhen"], (nlohmann::json{{"param", "clumpBy"}, {"in", {"count"}}}));
            // (Its own centers: pick, and upstreamClump's inside an upstream Clump's, issue #115.)
            if (p["name"] == "clumpBy") {
                EXPECT_EQ(p["showWhen"], (nlohmann::json{{"param", "centersFrom"}, {"in", {"pick", "upstreamClump"}}}));
            }
        }
    }
}

TEST(ClumpCenters, CentersStayPutWhenTheScatterDensityChanges) {
    // More strands: every ID changes, but the centers are placed on the scalp first and take the
    // nearest root, so each clump stays about where it was instead of rerolling.
    auto centersAt = [](double density) {
        LookGraph lg(density);
        const NodeId centers = lg.add(op::kClump, lg.scatter);
        lg.g.node(centers).params().set("count", std::int64_t{40});
        std::vector<Vec3f> roots;
        const GuidesPtr picked = ownCenters(lg, centers);
        for (const Guide& g : picked->guides()) roots.push_back(g.points[0]);
        return roots;
    };
    const std::vector<Vec3f> a = centersAt(2000.0), b = centersAt(3000.0);
    ASSERT_GE(a.size(), 25u);
    EXPECT_NEAR(static_cast<double>(a.size()), static_cast<double>(b.size()), 6.0);
    const float spacing = 0.7f * std::sqrt(1.0f / 40.0f);
    std::size_t stayed = 0;
    for (const Vec3f& r : a) {
        float nearest = 1e9f;
        for (const Vec3f& q : b) nearest = std::min(nearest, (q - r).length());
        if (nearest < spacing * 0.5f) ++stayed;
    }
    EXPECT_GE(stayed, a.size() * 7 / 10);  // most centers within half a spacing of where they were
}

TEST(ClumpCenters, AsManyClumpsAsTheCountAsksOnTheScalp) {
    // Version 2 picks its centers on the scalp: 20000 clumps of 100000 strands (5 a clump), far
    // more than the 6250 strands of the preview core every center of version 1 had to be; each
    // clump with an axis of its own (its tips gathered apart from the others'). The same clumps in
    // a preview as in the render. Version 1 (saved before) keeps its centers among the core.
    LookGraph lg(100000.0);
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.node(clump).params().set("count", std::int64_t{20000});
    lg.g.node(clump).params().set("strength", 1.0);
    auto clumps = [&](float preview, std::map<std::uint64_t, long>* byStrand, std::size_t* tips) {
        EvalContext ctx;
        ctx.externals = &lg.ext;
        ctx.previewDensity = preview;
        const StrandsPtr out = lg.g.evaluateStrands(clump, ctx);
        const std::vector<float>* ids = out->strandChannel("clumpId");
        EXPECT_NE(ids, nullptr);
        std::set<long> numbers;
        std::set<std::array<long, 3>> ends;
        for (std::size_t s = 0; ids && s < out->strandCount(); ++s) {
            numbers.insert(std::lround((*ids)[s]));
            if (byStrand) (*byStrand)[out->ids()[s]] = std::lround((*ids)[s]);
            const Vec3f tip = out->strandPoints(s)[out->strandPointCount(s) - 1];
            ends.insert({std::lround(tip.x * 1e4f), std::lround(tip.y * 1e4f), std::lround(tip.z * 1e4f)});
        }
        if (tips) *tips = ends.size();
        return numbers.size();
    };
    std::map<std::uint64_t, long> render, preview;
    std::size_t tips = 0;
    const std::size_t made = clumps(1.0f, &render, &tips);
    std::printf("[ clumps   ] count 20000 on 100000 strands: %zu clumps, %zu tips apart\n", made, tips);
    EXPECT_GE(made, 16000u);
    EXPECT_LE(made, 24000u);
    EXPECT_GE(tips, made * 9 / 10);  // an axis each
    clumps(0.2f, &preview, nullptr);
    std::size_t same = 0;
    for (const auto& [id, number] : preview) same += render.count(id) && render.at(id) == number ? 1 : 0;
    EXPECT_EQ(same, preview.size()) << "a preview's strands in the render's clumps";

    lg.g.node(clump).setNodeVersion(1);
    lg.g.clearCache();
    const std::size_t before = clumps(1.0f, nullptr, nullptr);
    std::printf("[ clumps   ] version 1: %zu clumps\n", before);
    EXPECT_LE(before, 6250u);  // at most the preview core's strands
}

TEST(NoiseOp, WorldIsCoherentStrandIsIndependent) {
    LookGraph lg;
    const NodeId noise = lg.add(op::kNoise, lg.scatter);
    lg.g.node(noise).params().set("amplitude", 0.1);
    lg.g.node(noise).params().set("coherence", std::string("world"));
    const StrandsPtr before = lg.eval(lg.scatter);
    const StrandsPtr world = lg.eval(noise);
    EXPECT_GT(maxDisplacement(*world, *before), 0.01f);
    EXPECT_LE(maxDisplacement(*world, *before), 0.1f * 1.2f * std::sqrt(3.0f));
    for (std::size_t s = 0; s < world->strandCount(); ++s) EXPECT_EQ(world->strandPoints(s)[0], before->strandPoints(s)[0]);

    // Neighbouring strands move alike in world space, not in strand space.
    auto neighbourSpread = [&](const StrandSet& out) {
        float spread = 0.0f;
        int pairs = 0;
        for (std::size_t s = 0; s + 1 < out.strandCount() && pairs < 200; ++s) {
            const Vec3f& r0 = before->strandPoints(s)[0];
            for (std::size_t t = s + 1; t < out.strandCount(); ++t) {
                if ((before->strandPoints(t)[0] - r0).length() > 0.02f) continue;
                const std::size_t n = out.strandPointCount(s);
                const Vec3f d0 = out.strandPoints(s)[n - 1] - before->strandPoints(s)[n - 1];
                const Vec3f d1 = out.strandPoints(t)[n - 1] - before->strandPoints(t)[n - 1];
                spread += (d0 - d1).length();
                ++pairs;
                break;
            }
        }
        return pairs ? spread / pairs : 0.0f;
    };
    const float worldSpread = neighbourSpread(*world);
    lg.g.node(noise).params().set("coherence", std::string("strand"));
    const float strandSpread = neighbourSpread(*lg.eval(noise));
    EXPECT_LT(worldSpread * 3.0f, strandSpread);
}

TEST(Curl, WrapsAtTheGivenRadius) {
    LookGraph lg;
    const NodeId curl = lg.add(op::kCurl, lg.scatter);
    lg.g.node(curl).params().set("radius", 0.05);
    lg.g.node(curl).params().set("randomness", 0.0);
    lg.g.node(curl).params().set("profile", Ramp::constant(1.0f));
    lg.g.node(curl).params().set("keepLength", false);  // (about the strand where it lies, as version 1 curls)
    lg.g.node(curl).params().set("frequency", 0.4);
    const StrandsPtr before = lg.eval(lg.scatter);
    const StrandsPtr out = lg.eval(curl);
    // The radius everywhere past the first quarter turn (the root stays: the curl eases in from it).
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        ASSERT_EQ(out->strandPointCount(s), before->strandPointCount(s));
        EXPECT_EQ(out->strandPoints(s)[0], before->strandPoints(s)[0]);
        float arc = 0.0f;
        for (std::size_t i = 1; i < out->strandPointCount(s); ++i) {
            arc += (before->strandPoints(s)[i] - before->strandPoints(s)[i - 1]).length();
            EXPECT_NEAR((out->strandPoints(s)[i] - before->strandPoints(s)[i]).length(), 0.05f * test::curlEase(arc, static_cast<float>(i) / static_cast<float>(out->strandPointCount(s) - 1), 0.4f), 1e-4f);
        }
    }
}

TEST(Curl, CurlsTurnWithTheScalp) {
    // Strands rooted on a sphere, leaning off their normals, their first segments about the
    // diagonal where two world axes are equally aligned with them (where anyPerpendicular's
    // choice of axis, the frames' old seed, flips): the scene turned rigidly by a few degrees
    // across it, the curls turn with it (their offsets, turned back, the same), as a head
    // turning keeps its curls, rather than some strands curling in another plane.
    const std::shared_ptr<const ScalpMesh> scalp = test::makeSphere(24, 48, 1.0f);
    const float angle = 0.0873f;  // 5 degrees about x
    auto turned = [](const Vec3f& p, float a) { return rotateAxisAngle(p, Vec3f(1, 0, 0), a); };
    struct Scene {
        MeshPtr mesh;
        std::shared_ptr<StrandSet> strands;
    };
    auto scene = [&](float a) {
        std::vector<Vec3f> points = scalp->points();
        for (Vec3f& p : points) p = turned(p, a);
        Scene s{std::make_shared<const ScalpMesh>(std::move(points), scalp->triangles()), std::make_shared<StrandSet>()};
        for (int k = 0; k < 8; ++k) {
            const Vec3f d = Vec3f(0.75f, 0.435f + 0.01f * static_cast<float>(k), 0.46f).normalized();  // y about z
            const Vec3f n = (d + Vec3f(-0.3f, 0.1f, 0.2f)).normalized();  // the root's way: 20 degrees off d
            const StrandRoot root = scalp->closestPoint(n).root;         // the same root in both scenes
            std::vector<Vec3f> pts;
            for (int i = 0; i <= 8; ++i) pts.push_back(s.mesh->position(root) + turned(d, a) * (0.6f * static_cast<float>(i) / 8.0f));
            s.strands->addStrand(static_cast<StrandId>(k + 1), pts, {}, root);
        }
        return s;
    };
    auto curled = [&](const Scene& s) {
        auto curl = OperatorRegistry::instance().create(op::kCurl);
        curl->params().set("radius", 0.05);
        curl->params().set("randomness", 0.0);
        curl->params().set("phaseRandom", 0.0);
        curl->params().set("profile", Ramp::constant(1.0f));
        curl->params().set("keepLength", false);  // (its offsets from the strand where it lies)
        curl->params().set("frequency", 0.4);
        ExternalInputs ext;
        ext.set("scalp", s.mesh, s.mesh->contentHash());
        EvalContext ctx;
        ctx.externals = &ext;
        return valueAs<StrandsPtr>(curl->evaluate(ctx, {Value(StrandsPtr(s.strands))}));
    };
    const Scene a = scene(0.0f), b = scene(angle);
    const StrandsPtr ca = curled(a), cb = curled(b);
    ASSERT_TRUE(ca && cb);
    for (std::size_t s = 0; s < 8; ++s) {
        for (std::size_t i = 1; i < 9; ++i) {
            const Vec3f offsetA = ca->strandPoints(s)[i] - a.strands->strandPoints(s)[i];
            const Vec3f offsetB = turned(cb->strandPoints(s)[i] - b.strands->strandPoints(s)[i], -angle);
            // (Eased in over the first quarter of the strand.)
            EXPECT_NEAR(offsetA.length(), 0.05f * test::curlEase(0.6f * static_cast<float>(i) / 8.0f, static_cast<float>(i) / 8.0f, 0.4f), 1e-3f)
                << "strand " << s << " point " << i;
            EXPECT_NEAR(offsetA.x, offsetB.x, 1e-4f) << "strand " << s << " point " << i;
            EXPECT_NEAR(offsetA.y, offsetB.y, 1e-4f) << "strand " << s << " point " << i;
            EXPECT_NEAR(offsetA.z, offsetB.z, 1e-4f) << "strand " << s << " point " << i;
        }
    }
}

TEST(Noise, AFractionOfTheStrandsFrizz) {
    LookGraph lg;
    const NodeId frizz = lg.add(op::kNoise, lg.scatter);
    lg.g.node(frizz).params().set("frequency", 8.0);
    lg.g.node(frizz).params().set("octaves", std::int64_t{1});
    const StrandsPtr before = lg.eval(lg.scatter);
    lg.g.node(frizz).params().set("fraction", 0.0);
    EXPECT_NEAR(maxDisplacement(*lg.eval(frizz), *before), 0.0f, 1e-7f);

    lg.g.node(frizz).params().set("fraction", 0.3);
    const StrandsPtr out = lg.eval(frizz);
    std::size_t moved = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s);
        if ((out->strandPoints(s)[n - 1] - before->strandPoints(s)[n - 1]).length() > 1e-6f) ++moved;
    }
    EXPECT_NEAR(static_cast<double>(moved) / out->strandCount(), 0.3, 0.07);
}

TEST(Attribute, RandomAndConstantChannels) {
    LookGraph lg;
    const NodeId attr = lg.add(op::kAttribute, lg.scatter);
    lg.g.node(attr).params().set("name", std::string("melanin"));
    // A random value per strand: an expression of rand, in [0.2, 0.4].
    MapRef random;
    random.source = MapRef::Source::Expression;
    random.name = "rand";
    random.min = 0.2f;
    random.max = 0.4f;
    lg.g.node(attr).params().set("value", random);
    const auto* ch = lg.eval(attr)->strandChannel("melanin");
    ASSERT_NE(ch, nullptr);
    std::set<float> distinct;
    for (float v : *ch) {
        EXPECT_GE(v, 0.2f);
        EXPECT_LE(v, 0.4f);
        distinct.insert(v);
    }
    EXPECT_GT(distinct.size(), ch->size() / 2);

    const std::vector<float> first = *ch;
    // So does mix(0.2, 0.4, rand), alike.
    random.name = "mix(0.2, 0.4, rand)";
    random.min = 0.0f;
    random.max = 1.0f;
    lg.g.node(attr).params().set("value", random);
    const std::vector<float> mixed = *lg.eval(attr)->strandChannel("melanin");
    ASSERT_EQ(mixed.size(), first.size());
    for (std::size_t s = 0; s < mixed.size(); ++s) EXPECT_NEAR(mixed[s], first[s], 1e-5f);
    // A number: the same on every strand.
    lg.g.node(attr).params().set("value", 0.7);
    for (float v : *lg.eval(attr)->strandChannel("melanin")) EXPECT_FLOAT_EQ(v, 0.7f);
}

TEST(MergeSwitch, CombineAndChoose) {
    LookGraph lg;
    const NodeId curl = lg.add(op::kCurl, lg.scatter);
    const NodeId merge = lg.add(op::kMerge, lg.scatter);
    lg.g.connect(curl, merge, 1);
    const std::size_t n = lg.eval(lg.scatter)->strandCount();
    EXPECT_EQ(lg.eval(merge)->strandCount(), 2 * n);
    EXPECT_TRUE(lg.eval(merge)->validate());

    const NodeId sw = lg.add(op::kSwitch, lg.scatter);
    lg.g.connect(curl, sw, 1);
    EXPECT_EQ(lg.eval(sw)->contentHash(), lg.eval(lg.scatter)->contentHash());
    lg.g.node(sw).params().set("index", std::int64_t{1});
    EXPECT_EQ(lg.eval(sw)->contentHash(), lg.eval(curl)->contentHash());
}

TEST(Scatter, APreviewTooBigForMemoryStopsWithAMessage) {
    // 100 units² x 400k/unit² x 0.5 preview x 257 points = 5G points: an error, not an allocation.
    LookGraph lg(400000.0);
    lg.ext.set("scalp", test::makePlane(8, 10.0f), 2);
    lg.segments(256);
    EvalContext ctx;
    ctx.externals = &lg.ext;
    ctx.previewDensity = 0.5f;
    try {
        lg.g.evaluateStrands(lg.scatter, ctx);
        FAIL() << "expected a GraphError";
    } catch (const GraphError& e) {
        EXPECT_NE(std::string(e.what()).find("lower the preview density"), std::string::npos) << e.what();
    }
}

TEST(Scatter, AViewportPointBudgetThinsThePreview) {
    // 100 units² x 4000/unit² x 51 points = 20M points at full preview; a 2M budget keeps a tenth.
    LookGraph lg(4000.0);
    lg.ext.set("scalp", test::makePlane(8, 10.0f), 2);
    lg.segments(50);
    EvalContext ctx;
    ctx.externals = &lg.ext;
    ctx.previewDensity = 1.0f;
    ctx.maxPoints = 2.0e6;
    const StrandsPtr thin = lg.g.evaluateStrands(lg.scatter, ctx);
    EXPECT_LE(thin->pointCount(), 2.1e6);
    EXPECT_GE(thin->pointCount(), 1.8e6);
    // The same strands as a plain 10% preview: stable IDs, no pop when the budget kicks in.
    EvalContext tenth;
    tenth.externals = &lg.ext;
    tenth.previewDensity = static_cast<float>(2.0e6 / (100.0 * 4000.0 * 51.0));
    EXPECT_EQ(lg.g.evaluateStrands(lg.scatter, tenth)->strandCount(), thin->strandCount());
}

TEST(Blend, MixesTwoLooksOfTheSameStrands) {
    LookGraph lg;
    const NodeId curl = lg.add(op::kCurl, lg.scatter);
    const NodeId blend = lg.add(op::kBlend, lg.scatter);
    lg.g.connect(curl, blend, 1);
    const StrandsPtr dry = lg.eval(lg.scatter), wet = lg.eval(curl);

    // keepLength (the default): midway between straight and curled, each strand as long as both
    // (the points blended pull it in); a mix of 0 or 1 gives back that look to the bit.
    auto lengthOf = [](const StrandsPtr& s, std::size_t i) { return arcLength(s->strandPoints(i), s->strandPointCount(i)); };
    lg.g.node(blend).params().set("mix", 0.5);
    const StrandsPtr kept = lg.eval(blend);
    for (std::size_t i = 0; i < kept->strandCount(); i += 9) {
        EXPECT_NEAR(lengthOf(kept, i), 0.5f * (lengthOf(dry, i) + lengthOf(wet, i)), 1e-3f * lengthOf(dry, i)) << i;
    }
    for (const double mix : {0.0, 1.0}) {
        lg.g.node(blend).params().set("mix", mix);
        EXPECT_EQ(lg.eval(blend)->positions(), (mix == 0.0 ? dry : wet)->positions()) << mix;
    }
    // Off: the points blended (at 1, dry + (wet - dry): wet to a rounding, a curl that keeps its
    // length being no offset of the dry points).
    lg.g.node(blend).params().set("keepLength", false);
    lg.g.node(blend).params().set("mix", 0.0);
    EXPECT_EQ(lg.eval(blend)->positions(), dry->positions());
    lg.g.node(blend).params().set("mix", 1.0);
    const StrandsPtr all = lg.eval(blend);
    for (std::size_t i = 0; i < all->pointCount(); ++i) EXPECT_LT((all->positions()[i] - wet->positions()[i]).length(), 1e-5f) << i;
    lg.g.node(blend).params().set("mix", 0.5);
    const StrandsPtr half = lg.eval(blend);
    for (std::size_t i = 0; i < half->pointCount(); i += 7) {
        const Vec3f mid = (dry->positions()[i] + wet->positions()[i]) * 0.5f;
        EXPECT_LT((half->positions()[i] - mid).length(), 1e-5f);
    }
    ASSERT_NE(half->strandChannel("blend"), nullptr);
    EXPECT_FLOAT_EQ(half->strandChannel("blend")->front(), 0.5f);

    // A profile of 0 at the root keeps roots on a.
    Ramp tips = Ramp::linear(0.0f, 1.0f);
    lg.g.node(blend).params().set("profile", tips);
    const StrandsPtr ends = lg.eval(blend);
    EXPECT_EQ(ends->strandPoints(3)[0], dry->strandPoints(3)[0]);

    // Different strands: a clear error.
    const NodeId merge = lg.add(op::kMerge, lg.scatter);
    lg.g.connect(lg.scatter, merge, 1);
    lg.g.connect(merge, blend, 1);
    EXPECT_THROW(lg.eval(blend), GraphError);
}

TEST(Length, CutsTheWidthsAndPointChannelsWithTheStrand) {
    // A taper (1 at the root to 0 at the tip) cut at half the length: the cut strand ends as wide
    // as the strand was halfway, and a point channel running 0 to 1 ends at 0.5. A node saved at
    // version 1 squeezed both onto the shorter strand: its tip as thin as the uncut tip.
    LookGraph lg;
    const NodeId width = lg.add(op::kWidth, lg.scatter);
    lg.g.node(width).params().set("width", 0.01);
    lg.g.node(width).params().set("randomness", 0.0);
    lg.g.node(width).params().set("profile", Ramp::linear(1.0f, 0.0f));
    auto full = std::make_shared<StrandSet>(*lg.eval(width));
    std::vector<float>& along = full->addPointChannel("along");
    for (std::size_t s = 0; s < full->strandCount(); ++s) {
        const std::size_t n = full->strandPointCount(s);
        for (std::size_t i = 0; i < n; ++i) along[full->offsets()[s] + i] = n > 1 ? static_cast<float>(i) / static_cast<float>(n - 1) : 0.0f;
    }
    auto length = OperatorRegistry::instance().create(op::kLength);
    length->params().set("keep", 0.5);
    const EvalContext ctx;
    const StrandsPtr cut = valueAs<StrandsPtr>(length->evaluate(ctx, {Value(StrandsPtr(full))}));
    const std::vector<float>* channel = cut->pointChannel("along");
    ASSERT_NE(channel, nullptr);
    for (std::size_t s = 0; s < cut->strandCount(); s += 11) {
        const std::size_t n = cut->strandPointCount(s), tip = cut->offsets()[s] + n - 1;
        EXPECT_FLOAT_EQ(cut->widths()[cut->offsets()[s]], full->widths()[full->offsets()[s]]) << s;
        EXPECT_NEAR(cut->widths()[tip], 0.005f, 3e-4f) << s;
        EXPECT_NEAR((*channel)[tip], 0.5f, 0.03f) << s;
    }
    length->setNodeVersion(1);
    const StrandsPtr squeezed = valueAs<StrandsPtr>(length->evaluate(ctx, {Value(StrandsPtr(full))}));
    const std::size_t tip = squeezed->offsets()[0] + squeezed->strandPointCount(0) - 1;
    EXPECT_NEAR(squeezed->widths()[tip], full->widths()[tip], 1e-6f);
}

TEST(Blend, KeepingLengthAProfileReachingZeroPartwayDoesNotJump) {
    // keepLength, b curled, the profile all b at the root and all a from halfway: past halfway the
    // strand goes on a's way from where the walk got to, each segment its own length (a node
    // saved at version 2 jumped onto a's own points there, a segment as long as the gap).
    LookGraph lg;
    const NodeId curl = lg.add(op::kCurl, lg.scatter);
    const NodeId blend = lg.add(op::kBlend, lg.scatter);
    lg.g.connect(curl, blend, 1);
    lg.g.node(curl).params().set("radius", 0.2);
    const Ramp half{{0.0f, 1.0f}, {0.5f, 0.0f}, {1.0f, 0.0f}};
    lg.g.node(blend).params().set("profile", half);
    const StrandsPtr dry = lg.eval(lg.scatter), wet = lg.eval(curl);
    auto worstStretch = [&](const StrandsPtr& s) {
        float worst = 0.0f;
        for (std::size_t i = 0; i < s->strandCount(); ++i) {
            const Vec3f *p = s->strandPoints(i), *a = dry->strandPoints(i), *b = wet->strandPoints(i);
            for (std::size_t k = 1; k < s->strandPointCount(i); ++k) {
                const float longest = std::max((a[k] - a[k - 1]).length(), (b[k] - b[k - 1]).length());
                worst = std::max(worst, (p[k] - p[k - 1]).length() / longest);
            }
        }
        return worst;
    };
    EXPECT_LT(worstStretch(lg.eval(blend)), 1.0f + 1e-4f);
    lg.g.node(blend).setNodeVersion(2);
    EXPECT_GT(worstStretch(lg.eval(blend)), 1.5f);
}

TEST(Blend, MixesASideWhoseCurlAddedPoints) {
    // A tight Curl adds points to its strands (blend_two_looks on a small creature): the same
    // strands with points of their own, each resampled to the more points either side has.
    LookGraph lg;
    const NodeId curl = lg.add(op::kCurl, lg.scatter);
    lg.g.node(curl).params().set("frequency", 12.0);
    lg.g.node(curl).params().set("radius", 0.02);
    const NodeId blend = lg.add(op::kBlend, lg.scatter);
    lg.g.connect(curl, blend, 1);
    const StrandsPtr plain = lg.eval(lg.scatter), curled = lg.eval(curl);
    ASSERT_GT(curled->pointCount(), plain->pointCount()) << "the curl adds points";

    lg.g.node(blend).params().set("mix", 1.0);
    const StrandsPtr all = lg.eval(blend);
    ASSERT_EQ(all->strandCount(), plain->strandCount());
    for (std::size_t s = 0; s < all->strandCount(); s += 5) {
        ASSERT_EQ(all->strandPointCount(s), std::max(plain->strandPointCount(s), curled->strandPointCount(s)));
        // The curled side's shape: its root and tip, and as long.
        const std::size_t n = all->strandPointCount(s), m = curled->strandPointCount(s);
        EXPECT_LT((all->strandPoints(s)[0] - curled->strandPoints(s)[0]).length(), 1e-5f);
        EXPECT_LT((all->strandPoints(s)[n - 1] - curled->strandPoints(s)[m - 1]).length(), 1e-4f);
        EXPECT_NEAR(arcLength(all->strandPoints(s), n), arcLength(curled->strandPoints(s), m),
                    1e-3f * arcLength(curled->strandPoints(s), m));
    }
    lg.g.node(blend).params().set("mix", 0.0);
    const StrandsPtr none = lg.eval(blend);
    for (std::size_t s = 0; s < none->strandCount(); s += 5) {
        const std::size_t n = none->strandPointCount(s), m = plain->strandPointCount(s);
        EXPECT_LT((none->strandPoints(s)[n - 1] - plain->strandPoints(s)[m - 1]).length(), 1e-4f);
    }
}

// ---------------------------------------------------------------------------

TEST(Performance, FullLookGraphAt100kStrands) {
    // Spec budget: 100k strands x 16 points through 6 operators in < 100 ms
    // (16-core reference machine). Asserted loosely here; the number is printed.
    auto scalp = test::makeSphere(60, 120, 1.0f);
    auto guides = std::make_shared<GuideSet>();
    Rng rng(4);
    for (int i = 0; i < 300; ++i) {
        const Vec3f n = Vec3f(rng.uniform(-1, 1), rng.uniform(-1, 1), rng.uniform(-1, 1)).normalized();
        guides->add(static_cast<std::uint64_t>(i + 1), test::straightCurve(n, n * 0.8f + Vec3f(0.2f, -0.3f, 0), 12));
    }
    guides->rootOnMesh(*scalp);

    GraphDocument doc = loadGraphJson(R"({
      "nodes": [
        {"name": "scalp", "type": "Scalp"}, {"name": "guides", "type": "Guides"},
        {"name": "scatter", "type": "Scatter", "params": {"density": 8000}},
        {"name": "interp", "type": "Interpolate"},
        {"name": "clump", "type": "Clump", "params": {"strength": 0.7, "count": 400}},
        {"name": "noise", "type": "Noise", "params": {"amplitude": 0.02}},
        {"name": "curl", "type": "Curl"},
        {"name": "width", "type": "Width"},
        {"name": "out", "type": "Output"}, {"name": "resolution", "type": "Resample", "params": {"segments": 15}}],
      "connections": [
        {"from": "scalp", "to": "scatter", "input": "scalp"},
        {"from": "scatter", "to": "interp", "input": "strands"},
        {"from": "guides", "to": "interp", "input": "guides"},
        {"from": "scalp", "to": "interp", "input": "scalp"},
        {"from": "interp", "to": "clump", "input": "strands"},
        {"from": "clump", "to": "noise", "input": "strands"},
        {"from": "noise", "to": "curl", "input": "strands"},
        {"from": "curl", "to": "width", "input": "strands"},
        {"from": "width", "to": "out", "input": "strands"}],
      "output": "out"})");
    ExternalInputs ext;
    ext.set("scalp", MeshPtr(scalp), 1);
    ext.set("guides", GuidesPtr(guides), 2);
    EvalContext ctx;
    ctx.externals = &ext;

    const auto t0 = std::chrono::steady_clock::now();
    const StrandsPtr out = doc.graph.evaluateStrands(doc.output, ctx);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[ perf ] %zu strands x 16 points, 7 operators: %.1f ms\n", out->strandCount(), ms);

    // Per-operator breakdown: evaluate the chain node by node from a cold cache,
    // so each step times only the newly evaluated node.
    doc.graph.clearCache();
    for (const char* name : {"scatter", "interp", "clump", "noise", "curl", "width", "out"}) {
        const auto s0 = std::chrono::steady_clock::now();
        doc.graph.evaluate(doc.node(name), ctx);
        std::printf("[ perf ]   %-8s %6.1f ms\n", name,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s0).count());
    }
    RecordProperty("full_graph_ms", std::to_string(ms));
    EXPECT_GT(out->strandCount(), 90000u);
    EXPECT_LT(ms, 400.0);  // loose (measured ~90 ms here, 24 cores): machines and build types vary
}

}  // namespace
}  // namespace groomlab

namespace groomlab {
namespace {

TEST(ToGuides, StrandsBecomeGuidesForClumping) {
    LookGraph lg(400.0);
    const NodeId attr = lg.add(op::kAttribute, lg.scatter);
    lg.g.node(attr).params().set("name", std::string("tag"));
    const NodeId toGuides = lg.add(op::kToGuides, attr);
    lg.g.node(toGuides).params().set("fraction", 0.1);
    const StrandsPtr strands = lg.eval(attr);
    const GuidesPtr guides = std::get<GuidesPtr>(lg.evalValue(toGuides));
    ASSERT_TRUE(guides);
    EXPECT_GT(guides->size(), strands->strandCount() / 20);  // about a tenth, by ID
    EXPECT_LT(guides->size(), strands->strandCount() / 5);
    std::set<std::uint64_t> ids(strands->ids().begin(), strands->ids().end());
    for (const Guide& g : guides->guides()) {
        EXPECT_TRUE(ids.count(g.id));
        EXPECT_EQ(g.points.size(), 16u);
        EXPECT_EQ(g.attributes.count("tag"), 1u);  // channels come along
    }

    // Procedural guides as clump centers: strands pull toward them.
    const NodeId clump = lg.g.addNode(op::kClump);
    lg.g.connect(lg.scatter, clump, 0);
    lg.g.connect(toGuides, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputPoints"));
    const StrandsPtr clumped = lg.eval(clump);
    EXPECT_EQ(clumped->strandCount(), strands->strandCount());
    EXPECT_GT(maxDisplacement(*lg.eval(lg.scatter), *clumped), 0.0f);
}

TEST(ToGuides, AFractionIsSpreadEvenlyOverTheScalp) {
    // Version 2: a fraction's guides spread over the scalp, each about as far from its nearest as
    // the spacing allows; version 1 picked by ID hash, clustered and gapped.
    LookGraph lg(400.0);
    const NodeId toGuides = lg.add(op::kToGuides, lg.scatter);
    lg.g.node(toGuides).params().set("fraction", 0.1);
    const std::size_t strands = lg.eval(lg.scatter)->strandCount();
    auto closest = [&](int version) {
        lg.g.node(toGuides).setNodeVersion(version);
        lg.g.node(toGuides).params().set("seed", std::int64_t{version});  // (a new evaluation each)
        const GuidesPtr guides = std::get<GuidesPtr>(lg.evalValue(toGuides));
        EXPECT_GT(guides->size(), strands / 20) << "version " << version;
        EXPECT_LT(guides->size(), strands / 5) << "version " << version;
        double sum = 0.0;  // each guide's nearest other's distance, on average
        for (std::size_t a = 0; a < guides->size(); ++a) {
            float nearest = 1e30f;
            for (std::size_t b = 0; b < guides->size(); ++b) {
                if (b != a) nearest = std::min(nearest, (guides->guides()[a].points[0] - guides->guides()[b].points[0]).length());
            }
            sum += nearest;
        }
        return static_cast<float>(sum / static_cast<double>(guides->size()));
    };
    const float even = closest(2), hashed = closest(1);
    // (Picked at random they lie nearer each other, the Scatter's roots below them near-even
    // already: about 1.3 times as near here.)
    EXPECT_GT(even, 1.2f * hashed) << "even " << even << ", by ID " << hashed;
}

TEST(MeshDistance, OneNearTheMeshZeroFarFromItAtRootsOrPoints) {
    // A ball of radius 0.2 over the plane at (0.2, 0.4, 0.2): 1 within near (0.3) of it, 0 past far
    // (0.6), between them in between; min 1 and max 0 the other way round (a version 1 node, by
    // invert, alike); from points, the hair passing
    // the ball reads near it where its root is not.
    LookGraph lg(400.0);
    const auto unit = test::makeSphere(12, 24, 0.2f);
    std::vector<Vec3f> points = unit->points();
    for (Vec3f& q : points) q += Vec3f{0.2f, 0.4f, 0.2f};
    const MeshPtr ballMesh = std::make_shared<const ScalpMesh>(std::move(points), unit->triangles());
    setMeshExternals(lg.ext, {{"ball", ballMesh}});
    const NodeId ball = lg.g.addNode(op::kColliderMesh);
    lg.g.node(ball).params().set("name", std::string("ball"));
    const NodeId near = lg.g.addNode(op::kMeshDistance);
    lg.g.connect(ball, near, 0);
    ParamSet& p = lg.g.node(near).params();
    p.set("near", 0.3);
    p.set("far", 0.6);
    const StrandsPtr strands = lg.eval(lg.scatter);
    auto fieldNow = [&] { return std::get<FieldPtr>(lg.evalValue(near)); };
    const FieldPtr byRoot = fieldNow();
    EXPECT_FALSE(byRoot->perPoint());
    std::size_t ones = 0, zeros = 0;
    std::vector<float> rootValues(strands->strandCount());
    for (std::size_t s = 0; s < strands->strandCount(); ++s) {
        const float d = (strands->strandPoints(s)[0] - Vec3f{0.2f, 0.4f, 0.2f}).length() - 0.2f;  // (the ball's facets: a little nearer)
        const float v = byRoot->at(*strands, s);
        rootValues[s] = v;
        EXPECT_GE(v, 0.0f);
        EXPECT_LE(v, 1.0f);
        if (d < 0.28f) EXPECT_EQ(v, 1.0f) << "strand " << s << " at " << d;
        if (d > 0.62f) EXPECT_EQ(v, 0.0f) << "strand " << s << " at " << d;
        ones += v == 1.0f;
        zeros += v == 0.0f;
    }
    EXPECT_GT(ones, 0u);
    EXPECT_GT(zeros, 0u);
    p.set("min", 1.0);
    p.set("max", 0.0);
    const FieldPtr inverted = fieldNow();
    for (std::size_t s = 0; s < strands->strandCount(); s += 7) EXPECT_FLOAT_EQ(inverted->at(*strands, s), 1.0f - rootValues[s]);
    p.set("min", 0.0);
    p.set("max", 1.0);
    lg.g.node(near).setNodeVersion(1);  // (saved before: invert)
    p.set("invert", true);
    const FieldPtr saved = fieldNow();
    for (std::size_t s = 0; s < strands->strandCount(); s += 7) EXPECT_FLOAT_EQ(saved->at(*strands, s), 1.0f - rootValues[s]);
    p.set("invert", false);
    lg.g.node(near).setNodeVersion(2);
    p.set("from", std::string("point"));
    const FieldPtr byPoint = fieldNow();
    EXPECT_TRUE(byPoint->perPoint());
    float most = 0.0f;  // the most a strand's nearest point reads above its root
    for (std::size_t s = 0; s < strands->strandCount(); ++s) {
        for (std::size_t i = 0; i < strands->strandPointCount(s); ++i) most = std::max(most, byPoint->atPoint(*strands, s, i) - rootValues[s]);
    }
    EXPECT_GT(most, 0.5f);
    // Group by mesh: a Group by map, MeshDistance on its value: the strands near the ball in it.
    p.set("from", std::string("root"));
    const NodeId group = lg.add(op::kGroup, lg.scatter);
    lg.g.node(group).params().set("by", std::string("map"));
    lg.g.setParamInputs(group, {"value"});
    lg.g.connect(near, group, 1);
    const StrandsPtr grouped = lg.eval(group);
    const std::vector<float>* members = grouped->strandChannel("group1");
    ASSERT_TRUE(members);
    for (std::size_t s = 0; s < grouped->strandCount(); ++s) {
        EXPECT_EQ((*members)[s], rootValues[s] >= 0.5f ? 1.0f : 0.0f) << "strand " << s;
    }
    // Its outputs nx, ny, nz: the ball's normal at its point nearest each root (under the ball,
    // facing down), at any distance.
    const auto distance = OperatorRegistry::instance().create(op::kMeshDistance);
    EvalContext ctx;
    ctx.externals = &lg.ext;
    const std::vector<Value> outputs = distance->evaluateOutputs(ctx, {Value(ballMesh)});
    ASSERT_EQ(outputs.size(), 4u);
    std::size_t under = 0;
    for (std::size_t s = 0; s < strands->strandCount(); ++s) {
        const Vec3f root = strands->strandPoints(s)[0];
        const Vec3f n{std::get<FieldPtr>(outputs[1])->at(*strands, s), std::get<FieldPtr>(outputs[2])->at(*strands, s),
                      std::get<FieldPtr>(outputs[3])->at(*strands, s)};
        EXPECT_NEAR(n.length(), 1.0f, 1e-3f);
        const Vec3f out = (root - Vec3f{0.2f, 0.4f, 0.2f}).normalized();  // (a ball's normal points out from its center)
        EXPECT_GT(n.dot(out), 0.97f) << "strand " << s;
        under += std::fabs(root.x - 0.2f) < 0.05f && std::fabs(root.z - 0.2f) < 0.05f ? 1 : 0;
    }
    EXPECT_GT(under, 0u);
}

TEST(ToGuides, SpreadByShapePicksMostWhereShapesDiffer) {
    // A tenth of the strands bent over (at random over the plane): spread by shape, many more of the
    // guides are bent ones than their tenth, each guide the strand least like those before it;
    // spread over the scalp, about their tenth. Either way exactly the count.
    LookGraph lg(1000.0);
    const NodeId bend = lg.add(op::kBend, lg.scatter);
    ParamSet& b = lg.g.node(bend).params();
    b.set("angle", ParamValue(MapRef{MapRef::Source::Expression, "rand < 0.1 ? 90 : 0"}));
    b.set("along", std::string("direction"));
    b.set("direction", Vec3f{1.0f, 0.0f, 0.0f});
    const NodeId toGuides = lg.add(op::kToGuides, bend);
    ParamSet& p = lg.g.node(toGuides).params();
    p.set("by", std::string("count"));
    p.set("count", std::int64_t{30});
    auto bentShare = [&](const char* spread) {
        p.set("spread", std::string(spread));
        const GuidesPtr guides = std::get<GuidesPtr>(lg.evalValue(toGuides));
        EXPECT_EQ(guides->size(), 30u) << spread;
        std::size_t bent = 0;
        for (const Guide& g : guides->guides()) {
            const Vec3f span = g.points.back() - g.points.front();
            bent += std::fabs(span.x) > 0.3f * span.length() ? 1 : 0;
        }
        return static_cast<float>(bent) / static_cast<float>(guides->size());
    };
    const float byShape = bentShare("shape"), byScalp = bentShare("scalp");
    EXPECT_GT(byShape, 0.25f);
    EXPECT_GT(byShape, 2.0f * byScalp) << "shape " << byShape << ", scalp " << byScalp;
}

TEST(ToGuides, ACountMakesThatManyGuides) {
    // by count: exactly that many guides (spread as a fraction's are), all of them where there are fewer.
    LookGraph lg(400.0);
    const NodeId toGuides = lg.add(op::kToGuides, lg.scatter);
    ParamSet& p = lg.g.node(toGuides).params();
    p.set("by", std::string("count"));
    p.set("count", std::int64_t{37});
    EXPECT_EQ(std::get<GuidesPtr>(lg.evalValue(toGuides))->size(), 37u);
    p.set("count", std::int64_t{120});
    EXPECT_EQ(std::get<GuidesPtr>(lg.evalValue(toGuides))->size(), 120u);
    // (All of them: every strand a preview holds, as fraction 1 takes.)
    p.set("by", std::string("fraction"));
    const std::size_t all = std::get<GuidesPtr>(lg.evalValue(toGuides))->size();
    p.set("by", std::string("count"));
    p.set("count", static_cast<std::int64_t>(all + 50));
    EXPECT_EQ(std::get<GuidesPtr>(lg.evalValue(toGuides))->size(), all);
}

}  // namespace
}  // namespace groomlab

namespace groomlab {
namespace {

TEST(Instances, ToMeshMakesEveryInstancesMeshWhereItSits) {
    // An Instance node's instances: auto makes their prototypes' meshes, each moved to where it
    // sits (the matrix's rows); a host's prototype (a square of two triangles) comes out a quad,
    // one without a mesh is left out.
    LookGraph lg(200.0);
    const NodeId inst = lg.add(op::kInstance, lg.scatter);
    lg.g.node(inst).params().set("probability", 1.0);
    lg.g.node(inst).params().set("exposure", std::string("both"));
    lg.g.node(inst).params().set("spinRandom", 0.0);  // (+Y kept: no tumble)
    lg.g.node(inst).params().set("orient", std::string("up"));
    lg.g.node(inst).params().set("prototype", std::string("square"));
    const StrandsPtr s = lg.eval(inst);
    ASSERT_TRUE(s->instances() && !s->instances()->empty());
    StrandMeshOptions o;
    EXPECT_EQ(resolveMeshMake(*s, o), StrandMeshOptions::Make::Instances);
    EXPECT_EQ(buildStrandMesh(*s, nullptr, o).mesh.faceCount(), 0u) << "no mesh for 'square': none made";
    InstancePrototype square;
    square.found = true;
    square.points = {{-0.5f, 0, 0}, {0.5f, 0, 0}, {0.5f, 1, 0}, {-0.5f, 1, 0}};
    square.triangles = {0, 1, 2, 0, 2, 3};
    square.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const PrototypeLookup lookup = [&square](const std::string& name) { return name == "square" ? &square : nullptr; };
    const StrandMesh mesh = buildStrandMesh(*s, nullptr, o, lookup);
    const auto placed = s->instances()->resolve(*s);
    ASSERT_EQ(mesh.mesh.faceCount(), placed.size());
    EXPECT_TRUE(std::all_of(mesh.mesh.faceCounts.begin(), mesh.mesh.faceCounts.end(), [](int n) { return n == 4; }));
    EXPECT_EQ(mesh.faceParts.front(), static_cast<int>(MeshPart::Instances));
    ASSERT_EQ(mesh.mesh.points.size(), 4 * placed.size());
    const InstanceSet::Placed& p = placed[3];
    const Vec3f corner = p.origin + p.x * 0.5f + p.y * 1.0f;  // the square's (0.5, 1, 0)
    EXPECT_LT((mesh.mesh.points[4 * 3 + 2] - corner).length(), 1e-5f);
    EXPECT_FLOAT_EQ(mesh.mesh.u[4 * 3 + 2], 1.0f);
}

TEST(Instances, PlacedOnTheStrandsAndCarriedDownstream) {
    LookGraph lg(200.0);
    const NodeId inst = lg.add(op::kInstance, lg.scatter);
    lg.g.node(inst).params().set("probability", 1.0);
    lg.g.node(inst).params().set("exposure", std::string("both"));
    lg.g.node(inst).params().set("spinRandom", 0.0);  // (+Y kept: no tumble)
    lg.g.node(inst).params().set("count", std::int64_t{2});
    lg.g.node(inst).params().set("tMin", 0.8);
    lg.g.node(inst).params().set("orient", std::string("up"));
    lg.g.node(inst).params().set("prototype", std::string("snowflake"));
    const StrandsPtr s = lg.eval(inst);
    ASSERT_TRUE(s->instances());
    EXPECT_EQ(s->instances()->size(), 2 * s->strandCount());
    EXPECT_EQ(s->instances()->prototypes, std::vector<std::string>{"snowflake"});
    const auto placed = s->instances()->resolve(*s);
    ASSERT_EQ(placed.size(), 2 * s->strandCount());
    for (const auto& p : placed) {
        EXPECT_GE(p.origin.y, 0.8f - 1e-4f);  // scatter strands stand up 1 unit: t in [0.8, 1]
        EXPECT_LE(p.origin.y, 1.0f + 1e-4f);
        EXPECT_NEAR(p.y.normalized().y, 1.0f, 1e-4f);  // orient up
    }

    // A node after Instance (Curl) moves the strands: the instances follow.
    const NodeId curl = lg.add(op::kCurl, inst);
    lg.g.node(curl).params().set("radius", 0.2);
    const StrandsPtr curled = lg.eval(curl);
    ASSERT_TRUE(curled->instances());
    const auto moved = curled->instances()->resolve(*curled);
    ASSERT_EQ(moved.size(), placed.size());
    float shift = 0.0f;
    for (std::size_t i = 0; i < moved.size(); ++i) shift = std::max(shift, (moved[i].origin - placed[i].origin).length());
    EXPECT_GT(shift, 0.05f);

    // Preview density drops the instances of the dropped strands.
    const StrandSet preview = curled->withDensity(0.25f);
    EXPECT_LT(curled->instances()->resolve(preview).size(), moved.size() / 2);

    // Merge keeps both sides' instances.
    const NodeId other = lg.add(op::kInstance, lg.scatter);
    lg.g.node(other).params().set("probability", 1.0);
    lg.g.node(other).params().set("exposure", std::string("both"));
    lg.g.node(other).params().set("spinRandom", 0.0);
    lg.g.node(other).params().set("prototype", std::string("bead"));
    const NodeId merge = lg.g.addNode(op::kMerge);
    lg.g.connect(inst, merge, 0);
    lg.g.connect(other, merge, 1);
    const StrandsPtr merged = lg.eval(merge);
    EXPECT_EQ(merged->instances()->prototypes, (std::vector<std::string>{"snowflake", "bead"}));
    EXPECT_EQ(merged->instances()->size(), 3 * s->strandCount());
}

// One strand up the y axis, 2 long, widths 1 -> 0.5 -> 0.25, with an instance at t.
StrandSet taperedStrand(float t, bool scaleByWidth, std::vector<float> widths = {1.0f, 0.5f, 0.25f}) {
    StrandSet s;
    s.addStrand(5, {{0, 0, 0}, {0, 1, 0}, {0, 2, 0}}, widths);
    auto instances = std::make_shared<InstanceSet>();
    InstanceSet::Instance i;
    i.strand = 5;
    i.id = 9;
    i.t = t;
    i.scale = 2.0f;
    i.orient = InstanceOrient::Up;
    i.scaleByWidth = scaleByWidth;
    instances->instances.push_back(i);
    s.setInstances(instances);
    return s;
}

TEST(Instances, ScaleByWidthFollowsTheWidthProfile) {
    // On: the width where it sits over the root width.
    auto placed = taperedStrand(0.5f, true).instances()->resolve(taperedStrand(0.5f, true));
    ASSERT_EQ(placed.size(), 1u);
    EXPECT_NEAR(placed[0].origin.y, 1.0f, 1e-5f);
    EXPECT_NEAR(placed[0].x.length(), 2.0f * 0.5f, 1e-5f);
    EXPECT_NEAR(placed[0].y.length(), 2.0f * 0.5f, 1e-5f);
    const StrandSet at75 = taperedStrand(0.75f, true);
    EXPECT_NEAR(at75.instances()->resolve(at75)[0].x.length(), 2.0f * 0.375f, 1e-5f);  // between points: interpolated
    const StrandSet atRoot = taperedStrand(0.0f, true);
    EXPECT_NEAR(atRoot.instances()->resolve(atRoot)[0].x.length(), 2.0f, 1e-5f);
    // Off: the scale as it is, wherever it sits.
    const StrandSet off = taperedStrand(0.75f, false);
    EXPECT_NEAR(off.instances()->resolve(off)[0].x.length(), 2.0f, 1e-5f);
    // A zero root width: no factor.
    const StrandSet zeroRoot = taperedStrand(0.75f, true, {0.0f, 0.5f, 0.25f});
    EXPECT_NEAR(zeroRoot.instances()->resolve(zeroRoot)[0].x.length(), 2.0f, 1e-5f);
}

TEST(Instances, PinnedToRestSitAtTheirRestDistance) {
    StrandSet s = taperedStrand(0.5f, false);
    auto instances = std::make_shared<InstanceSet>(*s.instances());
    instances->instances[0].pinToRest = true;
    s.setInstances(instances);
    // No rest distance yet: at t, as unpinned.
    EXPECT_NEAR(s.instances()->resolve(s)[0].origin.y, 1.0f, 1e-5f);
    instances->instances[0].restDistance = 0.4f;
    EXPECT_NEAR(s.instances()->resolve(s)[0].origin.y, 0.4f, 1e-5f);
    instances->instances[0].restDistance = 5.0f;  // longer than the strand is now: at the tip
    EXPECT_NEAR(s.instances()->resolve(s)[0].origin.y, 2.0f, 1e-5f);
    EXPECT_TRUE(s.instances()->needsRestPose());

    // pinRestDistances: t times the rest strand's length, matched by strand ID.
    StrandSet rest;
    rest.addStrand(5, {{0, 0, 0}, {0, 0.6f, 0}});
    instances->instances[0].restDistance = -1.0f;
    const StrandsPtr pinned = pinRestDistances(std::make_shared<StrandSet>(s), rest);
    EXPECT_NEAR(pinned->instances()->instances[0].restDistance, 0.3f, 1e-6f);
    EXPECT_NEAR(pinned->instances()->resolve(*pinned)[0].origin.y, 0.3f, 1e-5f);
    StrandSet other;
    other.addStrand(6, {{0, 0, 0}, {0, 0.6f, 0}});  // not the strand: stays at its fraction
    EXPECT_LT(pinRestDistances(std::make_shared<StrandSet>(s), other)->instances()->instances[0].restDistance, 0.0f);
}

TEST(Instances, FittedToTheStrandSpanItsRestLength) {
    // The tapered strand is 2 long up +Y. Fitted, scale 0.5, aspect 0.25, at the root.
    auto fitted = [](float t, bool scaleByWidth, float restLength) {
        StrandSet s = taperedStrand(t, scaleByWidth);
        auto instances = std::make_shared<InstanceSet>(*s.instances());
        InstanceSet::Instance& i = instances->instances[0];
        i.orient = InstanceOrient::Strand;
        i.scale = 0.5f;
        i.fitStrand = true;
        i.aspect = 0.25f;
        i.restLength = restLength;
        s.setInstances(instances);
        return s;
    };
    // No rest length yet: the length now (2), half of it along +Y (the strand), a quarter of that across.
    StrandSet s = fitted(0.0f, true, -1.0f);
    auto p = s.instances()->resolve(s)[0];
    EXPECT_TRUE(s.instances()->needsRestPose());  // the host fills the rest length
    EXPECT_NEAR(p.y.length(), 1.0f, 1e-5f);
    EXPECT_NEAR(p.y.normalized().y, 1.0f, 1e-5f);  // +Y along the strand
    EXPECT_NEAR(p.x.length(), 0.25f, 1e-5f);
    EXPECT_NEAR(p.z.length(), 0.25f, 1e-5f);
    EXPECT_NEAR(p.x.dot(p.y), 0.0f, 1e-6f);  // at right angles, however stretched
    EXPECT_NEAR(p.y.dot(p.z), 0.0f, 1e-6f);
    EXPECT_NEAR(p.z.dot(p.x), 0.0f, 1e-6f);
    // A rest length: from it, whatever the strand's length now.
    s = fitted(0.0f, true, 3.0f);
    p = s.instances()->resolve(s)[0];
    EXPECT_NEAR(p.y.length(), 1.5f, 1e-5f);
    EXPECT_NEAR(p.x.length(), 0.375f, 1e-5f);
    // The width factor narrows it across only (half the root width at t 0.5).
    s = fitted(0.5f, true, 3.0f);
    p = s.instances()->resolve(s)[0];
    EXPECT_NEAR(p.y.length(), 1.5f, 1e-5f);
    EXPECT_NEAR(p.x.length(), 0.375f * 0.5f, 1e-5f);
    EXPECT_NEAR(p.z.length(), 0.375f * 0.5f, 1e-5f);
    s = fitted(0.5f, false, 3.0f);
    EXPECT_NEAR(s.instances()->resolve(s)[0].x.length(), 0.375f, 1e-5f);
    // Fixed (not fitted): the aspect and rest length do nothing.
    StrandSet fixed = fitted(0.5f, true, 3.0f);
    auto instances = std::make_shared<InstanceSet>(*fixed.instances());
    instances->instances[0].fitStrand = false;
    fixed.setInstances(instances);
    EXPECT_FALSE(fixed.instances()->needsRestPose());
    p = fixed.instances()->resolve(fixed)[0];
    EXPECT_NEAR(p.x.length(), 0.25f, 1e-5f);  // 0.5 times the width factor 0.5
    EXPECT_NEAR(p.y.length(), 0.25f, 1e-5f);

    // pinRestDistances fills the fitted instance's rest length (and no rest distance: not pinned).
    StrandSet rest;
    rest.addStrand(5, {{0, 0, 0}, {0, 0.6f, 0}, {0, 1.2f, 0}});
    const StrandsPtr filled = pinRestDistances(std::make_shared<StrandSet>(fitted(0.0f, true, -1.0f)), rest);
    EXPECT_NEAR(filled->instances()->instances[0].restLength, 1.2f, 1e-6f);
    EXPECT_LT(filled->instances()->instances[0].restDistance, 0.0f);
    EXPECT_NEAR(filled->instances()->resolve(*filled)[0].y.length(), 0.6f, 1e-5f);
}

TEST(Instances, NodeSizeModeFitStrand) {
    LookGraph lg(200.0);
    const NodeId inst = lg.add(op::kInstance, lg.scatter);
    lg.g.node(inst).params().set("probability", 1.0);
    lg.g.node(inst).params().set("exposure", std::string("both"));
    lg.g.node(inst).params().set("spinRandom", 0.0);  // (+Y kept: no tumble)
    lg.g.node(inst).params().set("scaleRandom", 0.0);
    lg.g.node(inst).params().set("aspect", 0.3);
    lg.g.node(inst).params().set("fitScale", 0.5);
    const StrandsPtr fixed = lg.eval(inst);
    for (const auto& i : fixed->instances()->instances) {
        EXPECT_FALSE(i.fitStrand);  // fixed by default: aspect and fitScale unused
        EXPECT_FLOAT_EQ(i.scale, 0.02f);
    }
    EXPECT_TRUE(fixed->instances()->needsRestPose());  // (pinned to the rest pose, Instance 2 on)
    lg.g.node(inst).params().set("sizeMode", std::string("fitStrand"));
    const StrandsPtr fitted = lg.eval(inst);
    EXPECT_NE(fitted->instances()->contentHash(), fixed->instances()->contentHash());
    EXPECT_TRUE(fitted->instances()->needsRestPose());
    for (const auto& i : fitted->instances()->instances) {
        EXPECT_TRUE(i.fitStrand);
        EXPECT_FLOAT_EQ(i.scale, 0.5f);  // fitScale, a fraction
        EXPECT_FLOAT_EQ(i.aspect, 0.3f);
    }
    // Scatter strands stand up 1 unit: resolved without a rest pose, the length now.
    const auto placed = fitted->instances()->resolve(*fitted);
    ASSERT_FALSE(placed.empty());
    for (const auto& p : placed) {
        EXPECT_NEAR(p.y.length(), 0.5f, 1e-4f);
        EXPECT_NEAR(p.x.length(), 0.5f * 0.3f, 1e-4f);  // scatter strands have no width profile
    }
    lg.g.node(inst).params().set("sizeMode", std::string("stretchy"));
    EXPECT_THROW(lg.eval(inst), GraphError);
}

TEST(Instances, NodeSetsScaleByWidthAndPinToRest) {
    LookGraph lg(200.0);
    const NodeId inst = lg.add(op::kInstance, lg.scatter);
    lg.g.node(inst).params().set("probability", 1.0);
    lg.g.node(inst).params().set("exposure", std::string("both"));
    lg.g.node(inst).params().set("spinRandom", 0.0);  // (+Y kept: no tumble)
    const StrandsPtr defaults = lg.eval(inst);
    ASSERT_TRUE(defaults->instances() && !defaults->instances()->empty());
    for (const auto& i : defaults->instances()->instances) {
        EXPECT_TRUE(i.scaleByWidth);  // on by default
        EXPECT_TRUE(i.pinToRest);     // pinned to the rest pose (Instance 2 on: no param)
    }
    lg.g.node(inst).params().set("scaleByWidth", false);
    const StrandsPtr set = lg.eval(inst);
    EXPECT_NE(set->instances()->contentHash(), defaults->instances()->contentHash());
    for (const auto& i : set->instances()->instances) EXPECT_FALSE(i.scaleByWidth);
    GraphDocument doc = loadGraphJson(
        R"({"nodes": [{"name": "old", "type": "Instance", "version": 1, "params": {}},
                      {"name": "new", "type": "Instance", "params": {}}], "output": "old"})");
    // Instance 3: placed externally by default; nodes saved before keep both.
    for (const char* name : {"old", "new"}) {
        const ParamSet& p = doc.graph.node(doc.node(name)).params();
        EXPECT_EQ(p.getString("exposure"), std::string(name) == "new" ? "external" : "both") << name;
    }
}

TEST(Instances, SpinRandomTurnsThemOnAllThreeAxes) {
    LookGraph lg(200.0);
    const NodeId inst = lg.add(op::kInstance, lg.scatter);
    ParamSet& p = lg.g.node(inst).params();
    p.set("probability", 1.0);
    p.set("exposure", std::string("both"));
    p.set("orient", std::string("up"));
    // Every node, saved before or not: on all three axes, +Y every way, the frame still square
    // and the size kept.
    lg.g.node(inst).setNodeVersion(2);
    StrandsPtr s = lg.eval(inst);
    std::vector<InstanceSet::Placed> placed = s->instances()->resolve(*s);
    ASSERT_GT(placed.size(), 20u);
    float lowest = 1.0f;
    for (const auto& q : placed) {
        lowest = std::min(lowest, q.y.normalized().y);
        EXPECT_NEAR(q.x.normalized().dot(q.y.normalized()), 0.0f, 1e-4f);
        EXPECT_NEAR(q.y.normalized().dot(q.z.normalized()), 0.0f, 1e-4f);
        EXPECT_NEAR(q.x.length(), q.y.length(), 1e-4f);
    }
    EXPECT_LT(lowest, 0.0f);  // some turned past sideways
    // Fitted round their strand (beads round a braid's tie): about it only.
    p.set("sizeMode", std::string("fitStrand"));
    p.set("fitWidth", true);
    s = lg.eval(inst);
    for (const auto& q : s->instances()->resolve(*s)) EXPECT_NEAR(q.y.normalized().y, 1.0f, 1e-4f);
    p.set("fitWidth", false);
    p.set("sizeMode", std::string("fixed"));
    // No spin: none tumbled either.
    p.set("spinRandom", 0.0);
    s = lg.eval(inst);
    for (const auto& q : s->instances()->resolve(*s)) EXPECT_NEAR(q.y.normalized().y, 1.0f, 1e-4f);
}

// Instances on a unit cube of hair (the plane's strands stand up 1 unit), anywhere along them.
struct CubeOfHair {
    LookGraph lg{900.0};
    NodeId inst = 0;
    CubeOfHair() {
        inst = lg.add(op::kInstance, lg.scatter);
        ParamSet& p = lg.g.node(inst).params();
        p.set("probability", 1.0);
        p.set("count", std::int64_t{8});
        p.set("tMin", 0.0);
        p.set("tMax", 1.0);
        p.set("exposure", std::string("both"));  // (external by default)
    }
    // Where each instance sits.
    std::vector<Vec3f> placed() {
        const StrandsPtr s = lg.eval(inst);
        std::vector<Vec3f> at;
        if (!s->instances()) return at;
        for (const auto& p : s->instances()->resolve(*s)) at.push_back(p.origin);
        return at;
    }
};

// How far inside the unit cube of hair a point is (its floor too: the hair's surface under it).
float insideCube(const Vec3f& p) {
    return std::min({p.x, 1.0f - p.x, p.z, 1.0f - p.z, p.y, 1.0f - p.y});
}

TEST(Instances, AxisFacingPutsThemOnTheHairsSideFacingTheAxis) {
    CubeOfHair cube;
    const std::vector<Vec3f> everywhere = cube.placed();
    ASSERT_GT(everywhere.size(), 1000u);
    ParamSet& p = cube.lg.g.node(cube.inst).params();
    p.set("axisFacing", true);  // +y by default: the top
    p.set("axisFalloff", 0.1);
    const std::vector<Vec3f> top = cube.placed();
    ASSERT_GT(top.size(), 50u);
    EXPECT_LT(top.size(), everywhere.size() / 3);
    for (const Vec3f& v : top) EXPECT_GT(v.y, 0.75f);
    // -x: the side at x = 0.
    p.set("axis", std::string("-x"));
    const std::vector<Vec3f> side = cube.placed();
    ASSERT_GT(side.size(), 50u);
    for (const Vec3f& v : side) EXPECT_LT(v.x, 0.25f);
    // A wider falloff reaches deeper: more of them.
    p.set("axisFalloff", 0.4);
    EXPECT_GT(cube.placed().size(), side.size());
    p.set("axis", std::string("up"));
    EXPECT_THROW(cube.lg.eval(cube.inst), GraphError);
}

TEST(Instances, ExposureKeepsThemOutsideOrInsideTheHair) {
    CubeOfHair cube;
    const std::vector<Vec3f> all = cube.placed();
    const std::size_t everywhere = all.size();
    // The share of `at` within `d` of the hair's surface.
    auto nearSurface = [](const std::vector<Vec3f>& at, float d) {
        std::size_t n = 0;
        for (const Vec3f& v : at) n += insideCube(v) < d ? 1 : 0;
        return static_cast<double>(n) / static_cast<double>(std::max<std::size_t>(at.size(), 1));
    };
    ParamSet& p = cube.lg.g.node(cube.inst).params();
    p.set("exposure", std::string("external"));
    p.set("exposureFalloff", 0.1);
    const std::vector<Vec3f> outer = cube.placed();
    ASSERT_GT(outer.size(), 50u);
    EXPECT_LT(outer.size(), everywhere);
    for (const Vec3f& v : outer) EXPECT_LT(insideCube(v), 0.25f);
    p.set("exposure", std::string("internal"));
    const std::vector<Vec3f> inner = cube.placed();
    ASSERT_GT(inner.size(), 50u);
    // None but a few within a grid cell (about 0.03 here) of the surface, where a tenth of all are.
    EXPECT_GT(nearSurface(all, 0.03f), 0.1);
    EXPECT_LT(nearSurface(inner, 0.03f), 0.02);
    for (const Vec3f& v : inner) EXPECT_GT(insideCube(v), 0.0f);
    // Together about all of them (each kept by its share of either).
    EXPECT_NEAR(static_cast<double>(outer.size() + inner.size()), static_cast<double>(everywhere), 0.15 * everywhere);
    p.set("exposure", std::string("somewhere"));
    EXPECT_THROW(cube.lg.eval(cube.inst), GraphError);
}

TEST(Instances, ParamsCarryTheirUiLabels) {
    const nlohmann::json ops = nlohmann::json::parse(operatorSpecsJson());
    for (const nlohmann::json& o : ops) {
        if (o["type"] != op::kInstance) continue;
        std::map<std::string, nlohmann::json> by;
        for (const nlohmann::json& q : o["params"]) by[q["name"].get<std::string>()] = q;
        EXPECT_EQ(by["prototype"]["label"], "Object(s)");
        EXPECT_EQ(by["exposure"]["choiceLabels"].size(), by["exposure"]["choices"].size());
        EXPECT_EQ(by["exposureFalloff"]["row"], "exposure");
        EXPECT_EQ(by["axis"]["default"], "+y");
        EXPECT_EQ(by["axisFalloff"]["row"], "axis");
        EXPECT_EQ(by["exposure"]["default"], "external");
        EXPECT_EQ(by["exposure"]["choiceLabels"][0], "Instance externally");
        EXPECT_EQ(by.count("spinAllAxes"), 0u);  // (always on all axes: no switch)
        EXPECT_FALSE(by["axisFacing"]["default"].get<bool>());
        return;
    }
    FAIL() << "no Instance in the operator specs";
}

}  // namespace
}  // namespace groomlab

namespace groomlab {
namespace {

// Strands on a plane with one braid path standing up from (0.5, 0, 0.5).
struct BraidScene {
    LookGraph lg{3000.0, 16};
    NodeId braid = 0, guides = 0;
    std::shared_ptr<GuideSet> paths = std::make_shared<GuideSet>();
    std::uint64_t version = 5;
    explicit BraidScene(const std::string& style, std::vector<Vec3f> path = {{0.5f, 0, 0.5f}, {0.5f, 1.0f, 0.5f}}) {
        addPath(std::move(path));
        lg.segments(24);
        guides = lg.g.addNode(op::kGuides);
        braid = lg.add(op::kBraid, lg.scatter);
        lg.g.connect(guides, braid, 1);
        lg.g.node(braid).params().set("style", style);
    }
    void addPath(std::vector<Vec3f> path) {
        paths->add(paths->size() + 1, std::move(path));
        lg.ext.set("guides", GuidesPtr(std::make_shared<GuideSet>(*paths)), ++version);
    }
    void setParam(const char* name, ParamValue value) { lg.g.node(braid).params().set(name, std::move(value)); }
    // A unit sphere head instead of the plane, with one path standing up from its top.
    void sphere() {
        lg.ext.set("scalp", test::makeSphere(24, 48, 1.0f), 2);
        lg.g.node(lg.scatter).params().set("density", 400.0);
        paths = std::make_shared<GuideSet>();
        addPath({{0.0f, 1.0f, 0.0f}, {0.0f, 2.0f, 0.0f}});
    }
};

bool strandMoved(const StrandSet& before, const StrandSet& after, std::size_t s) {
    if (after.strandPointCount(s) != before.strandPointCount(s)) return true;  // points added
    for (std::size_t i = 0; i < after.strandPointCount(s); ++i) {
        if (!(after.strandPoints(s)[i] == before.strandPoints(s)[i])) return true;
    }
    return false;
}

TEST(Braid, GathersTheRegionIntoLobesAroundThePath) {
    BraidScene scene("three");
    const StrandsPtr before = scene.lg.eval(scene.lg.scatter);
    const StrandsPtr after = scene.lg.eval(scene.braid);
    ASSERT_EQ(after->strandCount(), before->strandCount());
    std::size_t braided = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const Vec3f r = before->strandPoints(s)[0];
        const float d = std::hypot(r.x - 0.5f, r.z - 0.5f);
        const Vec3f mid = after->strandPoints(s)[12];  // half way up
        if (d > 0.26f) {
            EXPECT_EQ(mid, before->strandPoints(s)[12]);  // outside the region: untouched
            continue;
        }
        if (d > 0.24f) continue;  // at the region's edge
        ++braided;
        EXPECT_EQ(after->strandPoints(s)[0], r);  // roots stay
        EXPECT_LT(std::hypot(mid.x - 0.5f, mid.z - 0.5f), 0.16f);  // within the braid (0.25 wide)
    }
    EXPECT_GT(braided, 200u);
}

TEST(Braid, KeepLengthEndsShortHairInsideTheBraid) {
    // keepLength (on for new nodes): a strand runs along its braid as far as its length is of the
    // longest hair braided along it, its tip there (the path stands straight up, 1 long): short hairs
    // end inside the braid. Off (nodes saved before version 3): every tip at the braid's end.
    BraidScene scene("three");
    const NodeId trim = scene.lg.add(op::kLength, scene.lg.scatter);
    scene.lg.g.node(trim).params().set("fraction", 1.0);
    scene.lg.g.node(trim).params().set("randomness", 0.6);
    scene.lg.g.connect(trim, scene.braid, 0);
    const StrandsPtr in = scene.lg.eval(trim);
    for (const bool keep : {true, false}) {
        SCOPED_TRACE(keep);
        scene.setParam("keepLength", keep);
        const StrandsPtr out = scene.lg.eval(scene.braid);
        const std::vector<float>* ids = out->strandChannel("braidId");
        ASSERT_TRUE(ids);
        ASSERT_EQ(out->strandCount(), in->strandCount());
        float longest = 0.0f;
        for (std::size_t s = 0; s < in->strandCount(); ++s) {
            if ((*ids)[s] >= 0.0f) longest = std::max(longest, arcLength(in->strandPoints(s), in->strandPointCount(s)));
        }
        ASSERT_GT(longest, 0.9f);
        std::size_t braided = 0, shortOnes = 0;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            if ((*ids)[s] < 0.0f) continue;
            ++braided;
            const float reach = arcLength(in->strandPoints(s), in->strandPointCount(s)) / longest;
            if (reach < 0.8f) ++shortOnes;
            const Vec3f tip = out->strandPoints(s)[out->strandPointCount(s) - 1];
            EXPECT_NEAR(tip.y, keep ? reach : 1.0f, 0.06f) << "strand " << s << " of reach " << reach;
        }
        EXPECT_GT(braided, 200u);
        EXPECT_GT(shortOnes, 50u);
    }
}

TEST(Braid, EveryStyleAndCornrowsStayAboveTheScalp) {
    for (const char* style : {"three", "four", "five", "fishtail", "rope"}) {
        BraidScene scene(style);
        const StrandsPtr out = scene.lg.eval(scene.braid);
        EXPECT_TRUE(out->validate()) << style;
    }
    // A cornrow along the scalp: braided strands stay above it.
    BraidScene row("cornrow", {{0.2f, 0.01f, 0.5f}, {0.8f, 0.01f, 0.5f}});
    row.lg.g.node(row.braid).params().set("region", 0.12);
    row.lg.g.node(row.braid).params().set("tail", 0.0);
    const StrandsPtr before = row.lg.eval(row.lg.scatter);
    const StrandsPtr after = row.lg.eval(row.braid);
    std::size_t checked = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        if (after->strandPoints(s)[12] == before->strandPoints(s)[12]) continue;  // not in the row
        for (std::size_t i = 6; i < after->strandPointCount(s); ++i) EXPECT_GT(after->strandPoints(s)[i].y, -1e-3f);
        ++checked;
    }
    EXPECT_GT(checked, 20u);
    BraidScene bad("zigzag");
    EXPECT_THROW(bad.lg.eval(bad.braid), GraphError);
}

TEST(Braid, ABraidHangingPastTheScalpsOpenEdgeFollowsItsPath) {
    // A braid laid over the edge of an open scalp (the plane's, as a neck's cut) and hanging down
    // past it, well below its level: there it is not sunk into the scalp (its closest point is on the
    // scalp's open edge), so it is not lifted off its path but follows it.
    std::vector<Vec3f> path;
    auto add = [&](Vec3f a, Vec3f b, int n) {
        for (int k = 0; k < n; ++k) path.push_back(a + (b - a) * (static_cast<float>(k) / static_cast<float>(n)));
    };
    add({0.5f, 0.0f, 0.5f}, {0.5f, 0.4f, 0.5f}, 8);
    add({0.5f, 0.4f, 0.5f}, {1.2f, 0.4f, 0.5f}, 14);
    add({1.2f, 0.4f, 0.5f}, {1.35f, -1.2f, 0.5f}, 30);  // (hanging down past the edge, well below its level)
    path.push_back({1.35f, -1.2f, 0.5f});
    BraidScene scene("three", path);
    const StrandsPtr out = scene.lg.eval(scene.braid);
    ASSERT_TRUE(out);
    const std::vector<float>& braid = *out->strandChannel("braidId");
    const std::vector<float>& woven = *out->pointChannel("braidWoven");
    const std::vector<float>& tail = *out->pointChannel("braidTail");
    const float width = static_cast<float>(scene.lg.g.node(scene.braid).params().getDouble("width"));
    auto fromPath = [&](const Vec3f& q) {
        float best = 1e30f;
        for (std::size_t k = 0; k + 1 < path.size(); ++k) {
            const Vec3f a = path[k], ab = path[k + 1] - a;
            const float t = std::clamp((q - a).dot(ab) / std::max(ab.dot(ab), 1e-12f), 0.0f, 1.0f);
            best = std::min(best, (q - (a + ab * t)).length());
        }
        return best;
    };
    // The braid's middle at each share along its strands (their woven points' mean there: the
    // Braider places a point by its share along the path, whatever the strand's length).
    constexpr std::size_t kBins = 40;
    std::vector<Vec3f> sum(kBins);
    std::vector<std::size_t> count(kBins, 0);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s);
        if (braid[s] < 0.0f || n < 2) continue;
        for (std::size_t i = 1; i < n; ++i) {
            const std::size_t at = out->strandBegin(s) + i;
            if (woven[at] < 0.99f || tail[at] > 0.01f) continue;
            const auto bin = std::min<std::size_t>(kBins - 1, i * kBins / n);
            sum[bin] = sum[bin] + out->strandPoints(s)[i];
            ++count[bin];
        }
    }
    float worst = 0.0f;
    std::size_t below = 0;
    for (std::size_t k = 0; k < kBins; ++k) {
        if (count[k] < 20) continue;
        const Vec3f middle = sum[k] / static_cast<float>(count[k]);
        if (middle.x < 1.1f || middle.y > -0.1f) continue;  // (out past the edge and below the scalp)
        ++below;
        worst = std::max(worst, fromPath(middle));
    }
    ASSERT_GT(below, 3u);
    EXPECT_LT(worst, 0.25f * width) << "the braid leaves its path below the scalp's open edge (braid width " << width << ")";
}

TEST(Braid, ABraidPassingOverTheScalpsOpenEdgeHasNoKinkThere) {
    // A braid laid along the scalp, a little into it, and on out past its open edge (a neck's cut): the
    // lift that keeps it out of the scalp eases off toward the edge, so the braid crosses it with no
    // kink (its offset from its path changes smoothly, never jumps where the scalp ends).
    std::vector<Vec3f> path;
    auto add = [&](Vec3f a, Vec3f b, int n) {
        for (int k = 0; k < n; ++k) path.push_back(a + (b - a) * (static_cast<float>(k) / static_cast<float>(n)));
    };
    add({0.5f, 0.0f, 0.5f}, {0.55f, -0.03f, 0.5f}, 4);
    add({0.55f, -0.03f, 0.5f}, {1.8f, -0.03f, 0.5f}, 60);
    path.push_back({1.8f, -0.03f, 0.5f});
    BraidScene scene("three", path);
    const StrandsPtr out = scene.lg.eval(scene.braid);
    ASSERT_TRUE(out);
    const std::vector<float>& braid = *out->strandChannel("braidId");
    const std::vector<float>& woven = *out->pointChannel("braidWoven");
    const std::vector<float>& tail = *out->pointChannel("braidTail");
    const float width = static_cast<float>(scene.lg.g.node(scene.braid).params().getDouble("width"));
    constexpr std::size_t kBins = 60;
    std::vector<Vec3f> sum(kBins);
    std::vector<std::size_t> count(kBins, 0);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s);
        if (braid[s] < 0.0f || n < 2) continue;
        for (std::size_t i = 1; i < n; ++i) {
            const std::size_t at = out->strandBegin(s) + i;
            if (woven[at] < 0.99f || tail[at] > 0.01f) continue;
            const auto bin = std::min<std::size_t>(kBins - 1, i * kBins / n);
            sum[bin] = sum[bin] + out->strandPoints(s)[i];
            ++count[bin];
        }
    }
    // The braid's middle's offset from the path (the straight run at y -0.03), bin to bin.
    float jump = 0.0f, lastLift = 0.0f;
    bool first = true;
    std::size_t over = 0, past = 0;
    for (std::size_t k = 0; k < kBins; ++k) {
        if (count[k] < 20) continue;
        const Vec3f middle = sum[k] / static_cast<float>(count[k]);
        if (middle.x < 0.7f || middle.x > 1.6f) continue;
        (middle.x < 1.0f ? over : past) += 1;
        const float lift = std::sqrt((middle.y + 0.03f) * (middle.y + 0.03f) + (middle.z - 0.5f) * (middle.z - 0.5f));
        if (!first) jump = std::max(jump, std::abs(lift - lastLift));
        first = false;
        lastLift = lift;
    }
    ASSERT_GT(over, 3u);
    ASSERT_GT(past, 3u);
    EXPECT_LT(jump, 0.08f * width) << "the braid jumps where the scalp's open edge ends it (braid width " << width << ")";
}

TEST(Braid, FlatnessTightnessRollAndSectionsShapeTheWeave) {
    // The braid's cross-section half way up: its extent across x and z (one is depth, one side to side).
    auto spread = [](BraidScene& scene) {
        const StrandsPtr before = scene.lg.eval(scene.lg.scatter);
        const StrandsPtr after = scene.lg.eval(scene.braid);
        float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
        for (std::size_t s = 0; s < after->strandCount(); ++s) {
            if (after->strandPoints(s)[12] == before->strandPoints(s)[12]) continue;
            const Vec3f m = after->strandPoints(s)[12];
            lo[0] = std::min(lo[0], m.x), hi[0] = std::max(hi[0], m.x);
            lo[1] = std::min(lo[1], m.z), hi[1] = std::max(hi[1], m.z);
        }
        const float a = hi[0] - lo[0], b = hi[1] - lo[1];
        return std::min(a, b) / std::max(a, b);
    };
    auto hashWith = [](const char* name, ParamValue value) {
        BraidScene scene("three");
        scene.lg.g.node(scene.braid).params().set(name, value);
        return scene.lg.eval(scene.braid)->contentHash();
    };
    BraidScene round("three"), flat("three");
    round.setParam("flatness", 0.0);
    flat.setParam("flatness", 1.0);
    EXPECT_LT(spread(flat), 0.9f * spread(round));  // flatter across

    const std::uint64_t plain = hashWith("seed", std::int64_t{0});
    EXPECT_NE(hashWith("style", std::string("four")), plain);
    EXPECT_NE(hashWith("style", std::string("five")), plain);
    EXPECT_NE(hashWith("frequency", 1.5), plain);
    EXPECT_NE(hashWith("roll", 90.0), plain);
    EXPECT_NE(hashWith("dutch", true), plain);
    EXPECT_EQ(hashWith("sections", std::int64_t{5}), plain);  // a three-strand braid has three
    for (const char* style : {"rope", "fishtail"}) {          // a rope's plies, a fishtail's strips
        BraidScene base(style), more(style);
        more.setParam("sections", std::int64_t{4});
        EXPECT_NE(base.lg.eval(base.braid)->contentHash(), more.lg.eval(more.braid)->contentHash()) << style;
        EXPECT_TRUE(more.lg.eval(more.braid)->validate()) << style;
    }
}

TEST(Braid, SectionsPassOverAndUnderEachOtherNotThrough) {
    // The sections' center curves of a three-strand braid standing up: wherever two pass each
    // other side to side, they are apart in depth by most of a section's thickness.
    BraidScene scene("three");
    scene.setParam("display", std::string("paths"));
    scene.setParam("tail", 0.0);
    scene.setParam("widthProfile", Ramp::constant(1.0f));
    const StrandsPtr curves = scene.lg.eval(scene.braid);
    ASSERT_EQ(curves->strandCount(), 4u);
    const std::size_t n = curves->strandPointCount(1);
    std::size_t close = 0;
    for (std::size_t i = n / 10; i < n * 9 / 10; ++i) {
        for (std::size_t a = 1; a < 4; ++a) {
            for (std::size_t b = a + 1; b < 4; ++b) {
                const Vec3f pa = curves->strandPoints(a)[i], pb = curves->strandPoints(b)[i];
                if ((pa - pb).length() < 0.25f * 0.12f) ++close;  // closer than a section is thick
            }
        }
    }
    EXPECT_EQ(close, 0u);
}

TEST(Braid, FeedUntilZeroIsAPonytailBraidThatGathers) {
    // feed with feedUntil 0 picks up nothing along the path: a ponytail braid, its hair gathered in
    // over `gather` as without feed (not every strand run straight from its root to the path's).
    const auto braided = [](bool feed, double feedUntil, double gather) {
        BraidScene scene("three");
        scene.setParam("feed", feed);
        scene.setParam("feedUntil", feedUntil);
        scene.setParam("gather", gather);
        return scene.lg.eval(scene.braid)->contentHash();
    };
    EXPECT_EQ(braided(true, 0.0, 0.4), braided(false, 0.0, 0.4));
    EXPECT_NE(braided(true, 0.0, 0.4), braided(true, 0.0, 0.1)) << "gather counts";
}

TEST(Braid, FedStrandsEndWhereThePathEnds) {
    // A 0.6 long row picking up strands 1.0 long: fitted, none runs past the row's end.
    BraidScene row("cornrow", {{0.2f, 0.01f, 0.5f}, {0.8f, 0.01f, 0.5f}});
    row.setParam("feed", true);
    row.setParam("region", 0.1);
    const StrandsPtr before = row.lg.eval(row.lg.scatter);
    const StrandsPtr after = row.lg.eval(row.braid);
    float tip = 0.0f;
    std::size_t fed = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const std::size_t n = after->strandPointCount(s);
        if (!strandMoved(*before, *after, s)) continue;  // not in the row
        tip = std::max(tip, after->strandPoints(s)[n - 1].x);
        ++fed;
    }
    EXPECT_GT(fed, 100u);
    EXPECT_LT(tip, 0.8f + 0.25f);  // within the braid's width of its end
}

// A cornrow row along z = 0.5 from x = 0.2 to 0.8, fed.
BraidScene fedRow() {
    BraidScene row("cornrow", {{0.2f, 0.01f, 0.5f}, {0.8f, 0.01f, 0.5f}});
    row.setParam("feed", true);
    return row;
}

TEST(Braid, RegionIsTheFeedsPickUpReach) {
    // With feed, strands rooted within region of the row (anywhere along it, or round its root)
    // join it; the rest stay as they are.
    BraidScene row = fedRow();
    row.setParam("region", 0.1);
    const StrandsPtr before = row.lg.eval(row.lg.scatter);
    const StrandsPtr after = row.lg.eval(row.braid);
    std::size_t joined = 0, left = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const Vec3f r = before->strandPoints(s)[0];
        const float dz = std::abs(r.z - 0.5f), dRoot = std::hypot(r.x - 0.2f, r.z - 0.5f);
        if (dz > 0.12f && dRoot > 0.12f) {  // beyond region of the row and of its root
            EXPECT_FALSE(strandMoved(*before, *after, s)) << s;
            ++left;
        } else if (dz < 0.08f && r.x > 0.25f && r.x < 0.75f) {
            EXPECT_TRUE(strandMoved(*before, *after, s)) << s;
            ++joined;
        }
    }
    EXPECT_GT(joined, 100u);
    EXPECT_GT(left, 1000u);
}

TEST(Braid, FedHairSweepsOnAlongTheScalpIntoTheRow) {
    // Hair picked up along a cornrow is drawn from its root along the scalp and swept on, into a
    // crossing further along (about as far on as it lies off the row): it reaches the row ahead of
    // its root, never looping up on its way in.
    BraidScene row = fedRow();
    row.setParam("region", 0.25);
    const StrandsPtr before = row.lg.eval(row.lg.scatter);
    const StrandsPtr after = row.lg.eval(row.braid);
    std::size_t swept = 0, ahead = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const Vec3f r = before->strandPoints(s)[0];
        const float dz = std::abs(r.z - 0.5f);
        if (!strandMoved(*before, *after, s) || r.x < 0.25f || r.x > 0.45f || dz < 0.15f) continue;  // (joining well before the end)
        const std::size_t n = after->strandPointCount(s);
        std::size_t in = n;
        for (std::size_t i = 1; i < n && in == n; ++i) {
            if (std::abs(after->strandPoints(s)[i].z - 0.5f) < 0.11f) in = i;  // the row's edge (0.25 wide)
        }
        ASSERT_LT(in, n) << s;  // it reaches the row
        for (std::size_t i = 1; i < in; ++i) EXPECT_LT(after->strandPoints(s)[i].y, 0.2f) << s << " " << i;  // no higher than the row
        // Leaving its root along the scalp (under 30 degrees off it), not straight up out of it.
        const Vec3f first = after->strandPoints(s)[1] - after->strandPoints(s)[0];
        EXPECT_LT(first.y, 0.5f * first.length()) << s;
        ++swept;
        ahead += after->strandPoints(s)[in].x > r.x + 0.4f * dz ? 1 : 0;
    }
    EXPECT_GT(swept, 50u);
    EXPECT_GT(ahead, swept * 9 / 10);
}

TEST(Braid, FeedUntilStopsThePickUpPartWayAlongThePath) {
    BraidScene row = fedRow();
    row.setParam("region", 0.1);
    row.setParam("feedUntil", 0.5);  // picked up along x <= 0.5 only
    const StrandsPtr before = row.lg.eval(row.lg.scatter);
    const StrandsPtr after = row.lg.eval(row.braid);
    std::size_t firstHalf = 0, secondHalf = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const Vec3f r = before->strandPoints(s)[0];
        const float dz = std::abs(r.z - 0.5f);
        if (dz < 0.08f && r.x > 0.25f && r.x < 0.48f) {
            EXPECT_TRUE(strandMoved(*before, *after, s)) << s;
            ++firstHalf;
        } else if (r.x > 0.62f && r.x < 0.9f) {  // beyond region of the pick-up stretch's end
            EXPECT_FALSE(strandMoved(*before, *after, s)) << s;
            ++secondHalf;
        }
    }
    EXPECT_GT(firstHalf, 50u);
    EXPECT_GT(secondHalf, 300u);

    // feedUntil 0: only the root region joins (a ponytail braid along the path).
    BraidScene tail = fedRow();
    tail.setParam("feedUntil", 0.0);
    tail.setParam("region", 0.05);
    const StrandsPtr tailAfter = tail.lg.eval(tail.braid);
    std::size_t moved = 0;
    for (std::size_t s = 0; s < tailAfter->strandCount(); ++s) {
        const Vec3f r = before->strandPoints(s)[0];
        const float dRoot = std::hypot(r.x - 0.2f, r.z - 0.5f);
        if (dRoot > 0.07f) EXPECT_FALSE(strandMoved(*before, *tailAfter, s)) << s;
        moved += strandMoved(*before, *tailAfter, s) ? 1 : 0;
    }
    EXPECT_GT(moved, 5u);
}

TEST(Braid, PonytailSweepsOverTheScalpIntoTheBraid) {
    // A standing path in the middle of the plane gathering hair from far around it. (Version 1:
    // the points below are counted along its strands of four points a weave step.)
    {
        BraidScene scene("three");
        scene.lg.g.node(scene.braid).setNodeVersion(1);
        scene.setParam("region", 0.45);
        const StrandsPtr before = scene.lg.eval(scene.lg.scatter);
        const StrandsPtr after = scene.lg.eval(scene.braid);
        std::size_t gathered = 0;
        for (std::size_t s = 0; s < after->strandCount(); ++s) {
            const Vec3f r = before->strandPoints(s)[0];
            const float d = std::hypot(r.x - 0.5f, r.z - 0.5f);
            if (d < 0.3f || d > 0.44f) continue;
            ++gathered;
            const std::size_t n = after->strandPointCount(s);
            for (std::size_t i = 1; i < n; ++i) EXPECT_GT(after->strandPoints(s)[i].y, -1e-3f) << s << " " << i;
            // Leaving its root along the scalp, not straight up out of it...
            EXPECT_LT(after->strandPoints(s)[1].y, 0.5f * 0.0625f) << s;
            // ...rising off it steadily, past the clearance (0.0625: a quarter of the width) a few points on...
            for (std::size_t i = 1; i < 10; ++i) EXPECT_GT(after->strandPoints(s)[i].y, after->strandPoints(s)[i - 1].y - 1e-3f) << s << " " << i;
            EXPECT_GT(after->strandPoints(s)[4].y, 0.0625f) << s;
            // ...and in the braid half way up all the same.
            const Vec3f mid = after->strandPoints(s)[12];
            EXPECT_LT(std::hypot(mid.x - 0.5f, mid.z - 0.5f), 0.16f) << s;
        }
        EXPECT_GT(gathered, 300u);
    }
    // On a head: hair from far down the sphere would cut through it on its way to the top.
    auto inside = [] {
        BraidScene scene("three");
        scene.sphere();
        scene.setParam("region", 1.2);
        const StrandsPtr before = scene.lg.eval(scene.lg.scatter);
        const StrandsPtr after = scene.lg.eval(scene.braid);
        std::size_t cut = 0, gathered = 0;
        for (std::size_t s = 0; s < after->strandCount(); ++s) {
            const Vec3f r = before->strandPoints(s)[0];
            const float d = (r - Vec3f{0.0f, 1.0f, 0.0f}).length();
            if (d < 0.7f || d > 1.1f) continue;
            ++gathered;
            const std::size_t n = after->strandPointCount(s);
            bool dips = false;
            for (std::size_t i = 1; i < n; ++i) dips = dips || after->strandPoints(s)[i].length() < 1.0f - 1e-3f;
            cut += dips ? 1 : 0;
            const Vec3f mid = after->strandPoints(s)[12];
            EXPECT_LT(std::hypot(mid.x, mid.z), 0.16f) << s;  // gathered into the braid either way
        }
        EXPECT_GT(gathered, 100u);
        return cut;
    };
    EXPECT_EQ(inside(), 0u);
}

TEST(Braid, TwoCornrowsEachTakeTheirOwnStrandsAndWriteTheChannels) {
    BraidScene rows("cornrow", {{0.2f, 0.01f, 0.35f}, {0.8f, 0.01f, 0.35f}});
    rows.addPath({{0.2f, 0.01f, 0.65f}, {0.8f, 0.01f, 0.65f}});
    rows.setParam("feed", true);
    rows.setParam("region", 0.1);
    const StrandsPtr before = rows.lg.eval(rows.lg.scatter);
    const StrandsPtr after = rows.lg.eval(rows.braid);
    const std::vector<float>* ids = after->strandChannel("braidId");
    const std::vector<float>* flat = after->strandChannel("braidFlat");
    ASSERT_TRUE(ids && flat);
    ASSERT_EQ(ids->size(), after->strandCount());
    std::size_t braided = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const bool moved = strandMoved(*before, *after, s);
        EXPECT_EQ(moved, (*ids)[s] >= 0.0f) << s;
        if (!moved) {
            EXPECT_FLOAT_EQ((*ids)[s], -1.0f) << s;
            continue;
        }
        ++braided;
        const Vec3f r = before->strandPoints(s)[0];
        const float own = r.z < 0.5f ? 0.35f : 0.65f, other = 1.0f - own;
        EXPECT_FLOAT_EQ((*ids)[s], r.z < 0.5f ? 0.0f : 1.0f) << s;  // the nearer row, in the guides' order
        EXPECT_FLOAT_EQ((*flat)[s], 1.0f) << s;                     // a cornrow lies on the scalp
        const Vec3f mid = after->strandPoints(s)[12];
        EXPECT_LT(std::abs(mid.z - own), std::abs(mid.z - other)) << s;
    }
    EXPECT_GT(braided, 200u);

    BraidScene round("three");
    const StrandsPtr braid = round.lg.eval(round.braid);
    const std::vector<float>* roundIds = braid->strandChannel("braidId");
    const std::vector<float>* roundFlat = braid->strandChannel("braidFlat");
    ASSERT_TRUE(roundIds && roundFlat);
    std::size_t inBraid = 0;
    for (std::size_t s = 0; s < braid->strandCount(); ++s) {
        if ((*roundIds)[s] < 0.0f) continue;
        ++inBraid;
        EXPECT_FLOAT_EQ((*roundFlat)[s], 0.0f) << s;
    }
    EXPECT_GT(inBraid, 200u);
}

TEST(Braid, EveryBraidedStrandHasItsSectionAndIsWovenOnFromItsWayIn) {
    // braidSection: the section a braided strand runs in (0 to sections - 1), -1 when loose;
    // braidWoven: 0 at its root, rising to 1 in the braid (a fed strand's way in along the
    // scalp stays 0). Cards make a tube per section of the woven part.
    for (const bool feed : {false, true}) {
        BraidScene scene(feed ? "cornrow" : "three");
        if (feed) {
            scene.setParam("feed", true);
            scene.setParam("region", 0.1);
        }
        const StrandsPtr after = scene.lg.eval(scene.braid);
        const std::vector<float>* ids = after->strandChannel("braidId");
        const std::vector<float>* sections = after->strandChannel("braidSection");
        const std::vector<float>* woven = after->pointChannel("braidWoven");
        ASSERT_TRUE(ids && sections && woven);
        std::set<int> seen;
        std::size_t braided = 0, wayIn = 0;
        for (std::size_t s = 0; s < after->strandCount(); ++s) {
            const std::size_t begin = after->strandBegin(s), n = after->strandPointCount(s);
            if ((*ids)[s] < 0.0f) {
                EXPECT_FLOAT_EQ((*sections)[s], -1.0f) << s;
                for (std::size_t i = 0; i < n; ++i) EXPECT_FLOAT_EQ((*woven)[begin + i], 0.0f) << s;
                continue;
            }
            ++braided;
            const int section = static_cast<int>((*sections)[s]);
            EXPECT_GE(section, 0) << s;
            EXPECT_LT(section, 3) << s;  // three sections
            seen.insert(section);
            EXPECT_FLOAT_EQ((*woven)[begin], 0.0f) << s;      // its root, on the scalp
            EXPECT_GT((*woven)[begin + n - 1], 0.99f) << s;   // in the braid by its end
            for (std::size_t i = 1; i < n; ++i) {
                EXPECT_GE((*woven)[begin + i], 0.0f);
                EXPECT_LE((*woven)[begin + i], 1.0f);
            }
            // A fed strand lies along the scalp a way before it joins: woven 0 there.
            if (feed && n > 4 && (*woven)[begin + 2] < 0.5f) ++wayIn;
        }
        EXPECT_GT(braided, 50u) << feed;
        // (Fed hair joins the outer section on its side: the middle one holds only the root region's.)
        EXPECT_TRUE(seen.count(0) && seen.count(2)) << feed;
        if (!feed) EXPECT_EQ(seen, (std::set<int>{0, 1, 2}));
        if (feed) EXPECT_GT(wayIn, braided / 4);
    }
}

TEST(Braid, ClumpsMadeBeforeTheBraidStayTogetherInItsSections) {
    // A Clump before the Braid: with clumpChannel (clumpId, the default) each clump's strands go
    // in one section and lie together in the braid (mid-braid, near their clump's middle, as tight
    // as the clump came in); with it empty each strand takes its own spot and the clumps scatter
    // across their sections.
    auto spreadOf = [](const std::string& channel, std::size_t* split) {
        BraidScene scene("three");
        scene.setParam("widthProfile", Ramp::constant(1.0f));
        const NodeId clump = scene.lg.add(op::kClump, scene.lg.scatter);
        scene.lg.g.node(clump).params().set("count", std::int64_t{30});
        scene.lg.g.disconnect(scene.braid, 0);
        scene.lg.g.connect(clump, scene.braid, 0);
        scene.setParam("clumpChannel", channel);
        const StrandsPtr out = scene.lg.eval(scene.braid);
        const std::vector<float>* ids = out->strandChannel("braidId");
        const std::vector<float>* sections = out->strandChannel("braidSection");
        const std::vector<float>* clumpIds = out->strandChannel("clumpId");
        EXPECT_TRUE(ids && sections && clumpIds);
        if (!ids || !sections || !clumpIds) return 0.0;
        // Each clump's points halfway along (the braided strands have one point count), and the
        // sections it went in.
        std::map<std::int64_t, std::vector<Vec3f>> middles;
        std::map<std::int64_t, std::set<int>> inSections;
        std::size_t n = 0;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            if ((*ids)[s] < 0.0f) continue;
            if (!n) n = out->strandPointCount(s);
            if (out->strandPointCount(s) != n) continue;
            const auto key = static_cast<std::int64_t>((*clumpIds)[s]);
            middles[key].push_back(out->strandPoints(s)[n / 2]);
            inSections[key].insert(static_cast<int>((*sections)[s]));
        }
        double spread = 0.0;
        std::size_t counted = 0;
        *split = 0;
        for (const auto& [key, points] : middles) {
            if (points.size() < 4) continue;
            Vec3f mean;
            for (const Vec3f& p : points) mean = mean + p;
            mean = mean / static_cast<float>(points.size());
            for (const Vec3f& p : points) spread += (p - mean).length(), ++counted;
            *split += inSections[key].size() > 1 ? 1 : 0;
        }
        return counted ? spread / static_cast<double>(counted) : 0.0;
    };
    std::size_t splitKept = 0, splitLoose = 0;
    const double kept = spreadOf("clumpId", &splitKept), loose = spreadOf("", &splitLoose);
    std::printf("  a clump's strands from its middle, mid-braid: kept %.4f, each its own spot %.4f; clumps split %zu, %zu\n", kept,
                loose, splitKept, splitLoose);
    ASSERT_GT(loose, 0.0);
    EXPECT_LT(kept, 0.4 * loose);
    EXPECT_EQ(splitKept, 0u);  // every clump in one section
}

TEST(Braid, TheSectionsOutputGivesEachSectionsWovenCurve) {
    // The sections output (4th): a guide per section of each braid, its center curve as it weaves
    // (over and under the others: side to side across the braid's path), braidId and braidSection
    // attributes set; the paths output stays the one curve per braid along its middle.
    BraidScene scene("three");
    scene.setParam("widthProfile", Ramp::constant(1.0f));
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    const GuidesPtr paths = valueAs<GuidesPtr>(scene.lg.g.evaluateOutput(scene.braid, 1, ctx));
    const GuidesPtr sections = valueAs<GuidesPtr>(scene.lg.g.evaluateOutput(scene.braid, 3, ctx));
    ASSERT_TRUE(paths && sections);
    ASSERT_EQ(paths->size(), 1u);
    ASSERT_EQ(sections->size(), 3u);  // three sections
    std::set<float> numbers;
    for (const Guide& g : sections->guides()) {
        ASSERT_TRUE(g.attributes.count("braidId") && g.attributes.count("braidSection"));
        EXPECT_EQ(g.attributes.at("braidId"), 0.0f);
        numbers.insert(g.attributes.at("braidSection"));
        // Off the path (it stands along y at x = z = 0.5), side to side or in depth: within the
        // weave (from the gather to the tail) each section crosses over to the path's other side,
        // where the path is one straight curve.
        std::array<float, 2> least{1e9f, 1e9f}, most{-1e9f, -1e9f};
        for (const Vec3f& p : g.points) {
            if (p.y < 0.25f || p.y > 0.8f) continue;
            const float off[2] = {p.x - 0.5f, p.z - 0.5f};
            for (int a = 0; a < 2; ++a) least[a] = std::min(least[a], off[a]), most[a] = std::max(most[a], off[a]);
        }
        const bool crosses = (least[0] < -0.01f && most[0] > 0.01f) || (least[1] < -0.01f && most[1] > 0.01f);
        EXPECT_TRUE(crosses) << "section " << g.attributes.at("braidSection") << ": x " << least[0] << ".." << most[0] << ", z "
                             << least[1] << ".." << most[1];
        EXPECT_GT(std::max(most[0] - least[0], most[1] - least[1]), 0.04f);
        EXPECT_GT(g.points.size(), 20u);
    }
    EXPECT_EQ(numbers, (std::set<float>{0.0f, 1.0f, 2.0f}));
}

TEST(Braid, TheSectionsOutputRunsThroughItsSectionsHair) {
    // Each section guide runs where its section's hair is: in each band along the standing path,
    // the guide's points lie at the mean of that section's braided hair there. It starts where the
    // weave does (the gather), not at the path's root where the hair has not come in yet: the
    // guides read back as the braid (To Strands, To Guides, clump centers).
    for (const char* style : {"three", "four", "rope"}) {
        BraidScene scene(style);
        scene.setParam("region", 0.45);  // a ponytail: hair sweeping in from far around
        scene.setParam("end", std::string("bound"));
        EvalContext ctx;
        ctx.externals = &scene.lg.ext;
        const StrandsPtr hair = scene.lg.eval(scene.braid);
        const GuidesPtr sections = valueAs<GuidesPtr>(scene.lg.g.evaluateOutput(scene.braid, 3, ctx));
        ASSERT_TRUE(hair && sections);
        const std::vector<float>* section = hair->strandChannel("braidSection");
        const std::vector<float>* woven = hair->pointChannel("braidWoven");
        ASSERT_TRUE(section && woven);
        constexpr float kBand = 0.02f, kWidth = 0.25f;
        std::map<std::pair<int, int>, std::array<double, 3>> means;  // (section, band): x, z, count
        for (std::size_t s = 0; s < hair->strandCount(); ++s) {
            const int k = static_cast<int>((*section)[s]);
            if (k < 0) continue;
            const std::size_t begin = hair->strandBegin(s);
            for (std::size_t i = 0; i < hair->strandPointCount(s); ++i) {
                if ((*woven)[begin + i] < 0.999f) continue;  // (on its way in)
                const Vec3f q = hair->strandPoints(s)[i];
                auto& m = means[{k, static_cast<int>(std::floor(q.y / kBand))}];
                m[0] += q.x, m[1] += q.z, m[2] += 1.0;
            }
        }
        float lowest = 1e9f, worst = 0.0f;
        std::size_t compared = 0;
        for (const Guide& g : sections->guides()) {
            const int k = static_cast<int>(g.attributes.at("braidSection"));
            lowest = std::min(lowest, g.points.front().y);
            for (const Vec3f& p : g.points) {
                // (Past the weave's first band, where the last hair is still coming in; before the
                // tail, where the ends let go.)
                if (p.y < g.points.front().y + 2.0f * kBand || p.y > 0.85f) continue;
                const auto it = means.find({k, static_cast<int>(std::floor(p.y / kBand))});
                if (it == means.end() || it->second[2] < 20.0) continue;
                const float off = std::hypot(static_cast<float>(it->second[0] / it->second[2]) - p.x,
                                             static_cast<float>(it->second[1] / it->second[2]) - p.z);
                if (off > worst) std::printf("%s k%d y%.3f off%.4f n%.0f\n", style, k, p.y, off, it->second[2]);
                worst = std::max(worst, off);
                ++compared;
            }
        }
        EXPECT_GT(compared, 50u) << style;
        EXPECT_LT(worst, 0.1f * kWidth) << style;
        EXPECT_GT(lowest, 0.1f) << style << ": a section guide starts below the gather";
    }
}

TEST(Braid, FollowGuidesCarriesASculptedSectionsHair) {
    // The sections output as rest, the same with one section moved (as a Sculpt node brushing it
    // gives): FollowGuides carries that section's woven hair with it, the others' stay, and hair on
    // its way in from the scalp follows only as it comes in (braidWoven), its root never.
    BraidScene scene("three");
    scene.setParam("region", 0.45);
    scene.setParam("end", std::string("bound"));
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    const StrandsPtr hair = scene.lg.eval(scene.braid);
    const GuidesPtr rest = valueAs<GuidesPtr>(scene.lg.g.evaluateOutput(scene.braid, 3, ctx));
    ASSERT_TRUE(hair && rest && rest->size() == 3u);
    auto moved = std::make_shared<GuideSet>(*rest);
    const Vec3f push{0.1f, 0.0f, 0.0f};
    for (Guide& g : moved->guides()) {
        if (g.attributes.at("braidSection") != 1.0f) continue;
        for (Vec3f& p : g.points) p += push;
    }
    auto follow = OperatorRegistry::instance().create(op::kFollowGuides);
    const StrandsPtr out =
        valueAs<StrandsPtr>(follow->evaluate(ctx, {Value(hair), Value(GuidesPtr(rest)), Value(GuidesPtr(moved))}));
    ASSERT_TRUE(out && out->strandCount() == hair->strandCount());
    const std::vector<float>* section = hair->strandChannel("braidSection");
    const std::vector<float>* woven = hair->pointChannel("braidWoven");
    ASSERT_TRUE(section && woven);
    std::size_t carried = 0;
    for (std::size_t s = 0; s < hair->strandCount(); ++s) {
        const std::size_t begin = hair->strandBegin(s), n = hair->strandPointCount(s);
        EXPECT_EQ(out->strandPoints(s)[0], hair->strandPoints(s)[0]) << s;  // roots stay
        for (std::size_t i = 1; i < n; ++i) {
            const Vec3f d = out->strandPoints(s)[i] - hair->strandPoints(s)[i];
            if ((*section)[s] != 1.0f) {
                EXPECT_EQ(d.length(), 0.0f) << s << " " << i;  // the other sections' hair stays
                continue;
            }
            const float w = (*woven)[begin + i];
            // As far as the section moved, that share of it: within a hundredth.
            EXPECT_NEAR(d.x, push.x * w, 0.01f) << s << " " << i;
            EXPECT_NEAR(d.y, 0.0f, 0.01f) << s << " " << i;
            EXPECT_NEAR(d.z, 0.0f, 0.01f) << s << " " << i;
            carried += w > 0.999f ? 1 : 0;
        }
    }
    EXPECT_GT(carried, 1000u);

    // The guides as they were: nothing moves.
    const StrandsPtr same =
        valueAs<StrandsPtr>(follow->evaluate(ctx, {Value(hair), Value(GuidesPtr(rest)), Value(GuidesPtr(rest))}));
    for (std::size_t p = 0; p < hair->positions().size(); ++p) {
        ASSERT_LT((same->positions()[p] - hair->positions()[p]).length(), 1e-5f) << p;
    }
}

TEST(Braid, ResampleSetsBraidedStrandsOwnSegments) {
    // Issue 133: a Resample after a Braid resamples the woven hair by a mode and controls of its
    // own (braidMode: keep the weave's points; even, braidSegments each; curvature thins the
    // straight runs, never past them), whatever the other strands' mode.
    BraidScene scene("three");
    scene.setParam("region", 0.45);
    const StrandsPtr hair = scene.lg.eval(scene.braid);
    ASSERT_TRUE(hair && hair->strandCount() > 0);
    const std::vector<float>* braid = hair->strandChannel("braidId");
    ASSERT_TRUE(braid);
    auto resampled = [&](std::int64_t braidSegments, const std::string& braidMode, std::int64_t segments = 8,
                         int version = 0) {
        auto op = OperatorRegistry::instance().create(op::kResample);
        if (version) op->setNodeVersion(version);
        op->params().set("segments", segments);
        op->params().set("braidMode", braidMode);
        op->params().set("braidSegments", braidSegments);
        op->params().set("braidMaxAngle", 30.0);
        EvalContext ctx;
        return valueAs<StrandsPtr>(op->evaluate(ctx, {Value(hair)}));
    };
    const StrandsPtr kept = resampled(0, "keep");
    const StrandsPtr set = resampled(40, "even");
    const StrandsPtr curved = resampled(0, "curvature");
    // A version 1 node (saved before issue 133) keeps its old rule whatever braidMode says: a
    // braided strand gets at least the points it has, more when `segments` asks for more.
    std::size_t mostPoints = 0;
    for (std::size_t s = 0; s < hair->strandCount(); ++s) mostPoints = std::max(mostPoints, hair->strandPointCount(s));
    const auto more = static_cast<std::int64_t>(mostPoints) + 10;
    const StrandsPtr old = resampled(0, "keep", more, 1);
    ASSERT_TRUE(kept && set && curved && old);
    std::size_t braided = 0;
    for (std::size_t s = 0; s < hair->strandCount(); ++s) {
        if ((*braid)[s] < 0.0f) {
            EXPECT_EQ(set->strandPointCount(s), 9u);
            continue;
        }
        ++braided;
        EXPECT_EQ(kept->strandPointCount(s), hair->strandPointCount(s)) << s;
        EXPECT_EQ(set->strandPointCount(s), 41u) << s;
        EXPECT_LE(curved->strandPointCount(s), hair->strandPointCount(s)) << s;
        EXPECT_EQ(old->strandPointCount(s), static_cast<std::size_t>(more) + 1) << s;
    }
    EXPECT_GT(braided, 0u);
}

TEST(Resample, MorePointsLieOnTheSmoothCurveThroughTheStrand) {
    // A coarse strand (a quarter circle in 4 spans) resampled to 33 points: a version 2 Resample
    // lays them on the smooth curve through its points (round, close to the circle), not on the
    // straight spans (whose middles sit well inside it); a version 1 node keeps the spans.
    auto strands = std::make_shared<StrandSet>();
    std::vector<Vec3f> coarse;
    for (int k = 0; k <= 4; ++k) {
        const float a = 0.5f * 3.14159265f * static_cast<float>(k) / 4.0f;
        coarse.push_back({1.0f - std::cos(a), std::sin(a), 0.0f});  // (center (1, 0, 0), radius 1)
    }
    strands->addStrand(1, coarse);
    auto run = [&](int version) {
        auto op = OperatorRegistry::instance().create(op::kResample);
        op->params().set("segments", std::int64_t{32});
        if (version) op->setNodeVersion(version);
        EvalContext ctx;
        return valueAs<StrandsPtr>(op->evaluate(ctx, {Value(StrandsPtr(strands))}));
    };
    auto worst = [](const StrandsPtr& out) {
        float most = 0.0f;
        for (std::size_t i = 0; i < out->strandPointCount(0); ++i) {
            most = std::max(most, std::abs((out->strandPoints(0)[i] - Vec3f{1.0f, 0.0f, 0.0f}).length() - 1.0f));
        }
        return most;
    };
    const StrandsPtr smooth = run(0), straight = run(1);
    ASSERT_EQ(smooth->strandPointCount(0), 33u);
    ASSERT_EQ(straight->strandPointCount(0), 33u);
    EXPECT_EQ(smooth->strandPoints(0)[0], coarse.front()) << "the root stays";
    EXPECT_GT(worst(straight), 0.015f) << "the straight spans' middles, inside the circle";
    EXPECT_LT(worst(smooth), 0.004f) << "on the smooth curve: round";
}

TEST(Braid, SectionGuidesCarryTheirSectionsTubes) {
    // Issue 129: each section guide carries its section's tube (the ellipse the weave lays it in),
    // so the Tube tool shows it and a Sculpt node keeps its width, flatness and twist.
    BraidScene scene("three");
    scene.setParam("region", 0.45);
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    const GuidesPtr sections = valueAs<GuidesPtr>(scene.lg.g.evaluateOutput(scene.braid, 3, ctx));
    ASSERT_TRUE(sections && sections->size() == 3u);
    for (const Guide& g : sections->guides()) {
        EXPECT_TRUE(g.hasTube);
        EXPECT_FALSE(g.tube.rollOnScalp) << "its sections turn with the weave, not with the scalp";
        ASSERT_GE(g.tube.width.size(), 2u);
        float widest = 0.0f;
        for (const float w : g.tube.width) widest = std::max(widest, w);
        EXPECT_GT(widest, 0.0f);
        EXPECT_LT(widest, 0.25f) << "a section is narrower than the braid";
        for (const float a : g.tube.aspect) EXPECT_GT(a, 0.0f);
    }
}

TEST(Braid, FollowGuidesSpreadsAWidenedSectionsHair) {
    // A section's tube made twice as wide (a Sculpt node's tube edit): its woven hair lies about
    // twice as far across the section from its curve; the other sections' hair stays.
    BraidScene scene("three");
    scene.setParam("region", 0.45);
    scene.setParam("end", std::string("bound"));
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    const StrandsPtr hair = scene.lg.eval(scene.braid);
    const GuidesPtr rest = valueAs<GuidesPtr>(scene.lg.g.evaluateOutput(scene.braid, 3, ctx));
    ASSERT_TRUE(hair && rest && rest->size() == 3u);
    auto wider = std::make_shared<GuideSet>(*rest);
    const Guide* widened = nullptr;
    for (Guide& g : wider->guides()) {
        if (g.attributes.at("braidSection") != 1.0f) continue;
        for (float& w : g.tube.width) w *= 2.0f;
        widened = &g;
    }
    ASSERT_TRUE(widened);
    auto follow = OperatorRegistry::instance().create(op::kFollowGuides);
    const StrandsPtr out =
        valueAs<StrandsPtr>(follow->evaluate(ctx, {Value(hair), Value(GuidesPtr(rest)), Value(GuidesPtr(wider))}));
    ASSERT_TRUE(out && out->strandCount() == hair->strandCount());
    const std::vector<float>* section = hair->strandChannel("braidSection");
    const std::vector<float>* woven = hair->pointChannel("braidWoven");
    ASSERT_TRUE(section && woven);
    auto off = [&](const Vec3f& p) {  // how far from the section's curve
        float best = 1e30f;
        for (std::size_t k = 0; k + 1 < widened->points.size(); ++k) {
            const Vec3f a = widened->points[k], ab = widened->points[k + 1] - a;
            const float t = std::clamp((p - a).dot(ab) / std::max(ab.dot(ab), 1e-20f), 0.0f, 1.0f);
            best = std::min(best, (p - (a + ab * t)).length());
        }
        return best;
    };
    double before = 0.0, after = 0.0;
    for (std::size_t s = 0; s < hair->strandCount(); ++s) {
        const std::size_t begin = hair->strandBegin(s), n = hair->strandPointCount(s);
        for (std::size_t i = 1; i < n; ++i) {
            if ((*section)[s] != 1.0f) {
                EXPECT_EQ((out->strandPoints(s)[i] - hair->strandPoints(s)[i]).length(), 0.0f) << s << " " << i;
                continue;
            }
            if ((*woven)[begin + i] < 0.999f) continue;
            before += off(hair->strandPoints(s)[i]);
            after += off(out->strandPoints(s)[i]);
        }
    }
    ASSERT_GT(before, 0.0);
    EXPECT_GT(after / before, 1.6) << "spread across the wider section";
    EXPECT_LT(after / before, 2.4);
}

TEST(Braid, SculptSectionsShowsACurvedBraidsSectionsWhereTheyAre) {
    // A path rising from the plane and bending over to +x (an arc): the sections output weaves
    // round it all along, and Sculpt Sections shows and brushes them where the Braid has them
    // (sculptHierarchy on the scalp). They start where the weave does, off the scalp: rooted
    // rigidly onto it they slid down to the scalp, along a straight path (unseen) but off a bending
    // one, the sections offset from the braid and its hair.
    std::vector<Vec3f> arc;
    for (int i = 0; i <= 24; ++i) {
        const float a = 2.1f * static_cast<float>(i) / 24.0f;  // (up to 120 degrees round)
        arc.push_back({1.0f - 0.5f * std::cos(a), 0.5f * std::sin(a), 0.5f});
    }
    BraidScene scene("three", arc);
    scene.setParam("region", 0.3);
    scene.setParam("end", std::string("bound"));
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    const GuidesPtr sections = valueAs<GuidesPtr>(scene.lg.g.evaluateOutput(scene.braid, 3, ctx));
    ASSERT_TRUE(sections && sections->size() == 3u);
    const double width = scene.lg.g.node(scene.braid).params().getDouble("width");
    const auto offPath = [&](const Vec3f& p) {
        float best = 1e9f;
        for (std::size_t i = 1; i < arc.size(); ++i) {
            const Vec3f d = arc[i] - arc[i - 1];
            const float t = std::clamp((p - arc[i - 1]).dot(d) / d.dot(d), 0.0f, 1.0f);
            best = std::min(best, (p - (arc[i - 1] + d * t)).length());
        }
        return best;
    };
    for (const Guide& g : sections->guides()) {
        EXPECT_GT(g.points.front().y, 0.05f);  // (off the scalp: where the weave starts)
        for (const Vec3f& p : g.points) ASSERT_LT(offPath(p), 0.75f * width) << p.x << " " << p.y << " " << p.z;
    }
    const MeshPtr scalp = valueAs<MeshPtr>(scene.lg.ext.find("scalp")->value);
    ASSERT_TRUE(scalp);
    const auto h = sculptHierarchy(*sections, "braidSculpt", scalp.get());
    const auto samePlace = [&](const GuideHierarchy& shown, const GuideSet& want, const char* when) {
        for (const Guide& g : want.guides()) {
            const HierarchyGuide* s = shown.guide(g.id);
            ASSERT_TRUE(s && s->points.size() == g.points.size()) << when;
            for (std::size_t i = 0; i < g.points.size(); ++i) {
                ASSERT_LT((s->points[i] - g.points[i]).length(), 1e-4f) << when << ": guide " << g.id << " point " << i;
            }
        }
    };
    samePlace(*h, *sections, "shown");
    // Brushed (its points set, the root's stay) and evaluated on the scalp again, as a stroke does:
    // it stays where the brush left it, bound to the scalp where it is.
    GuideSet brushed = *sections;
    Guide& first = brushed.guides().front();
    for (std::size_t i = first.points.size() / 2; i < first.points.size(); ++i) first.points[i] += Vec3f{0.0f, 0.0f, 0.05f};
    h->setPoints(first.id, first.points);
    h->evaluateSubtrees(scalp.get(), {first.id});
    samePlace(*h, brushed, "brushed");
    h->evaluate(scalp.get());
    samePlace(*h, brushed, "evaluated again");
}

TEST(Braid, SculptedSectionsRideAlongWhenThePathBends) {
    // A section brushed aside (across the braid in the path's frame, over the middle of the braid),
    // then the braid's path bent from standing straight to an arc of the same length (Sculpt
    // Sections left, the main guide moved): the stroke rides along with the path, the sculpted
    // section the bent braid's own with the same push in its frame. Kept as turns along the section
    // alone (its own frames, no path), the stroke lands elsewhere once the section twists another way.
    const auto sectionsOf = [](std::vector<Vec3f> path) {
        BraidScene scene("three", std::move(path));
        scene.setParam("region", 0.3);
        scene.setParam("end", std::string("bound"));
        EvalContext ctx;
        ctx.externals = &scene.lg.ext;
        return valueAs<GuidesPtr>(scene.lg.g.evaluateOutput(scene.braid, 3, ctx));
    };
    constexpr int kSegments = 48;
    constexpr float kRadius = 0.8f, kAngle = 1.25f;  // (an arc 1 long)
    std::vector<Vec3f> straight, arc;
    for (int i = 0; i <= kSegments; ++i) {
        const float u = static_cast<float>(i) / kSegments;
        straight.push_back({0.5f, u, 0.5f});
        arc.push_back({0.5f + kRadius * (1.0f - std::cos(u * kAngle)), kRadius * std::sin(u * kAngle), 0.5f});
    }
    const GuidesPtr before = sectionsOf(straight), after = sectionsOf(arc);
    ASSERT_TRUE(before && after && before->size() == 3u && after->size() == 3u);
    const Guide& was = before->guides()[1];
    const Guide* now = nullptr;
    for (const Guide& g : after->guides()) now = g.id == was.id ? &g : now;
    ASSERT_TRUE(now);
    ASSERT_EQ(now->points.size(), was.points.size());
    const auto frameAt = [](const Guide& g, std::size_t j) {
        const auto v = [&](std::size_t k) {
            return Vec3f{g.pointAttributes.at(kPathFrameLayers[k])[j], g.pointAttributes.at(kPathFrameLayers[k + 1])[j],
                         g.pointAttributes.at(kPathFrameLayers[k + 2])[j]};
        };
        Frame f;
        f.normal = v(4);
        f.tangent = v(7);
        f.binormal = f.tangent.cross(f.normal);
        return f;
    };
    // The push: up to 0.04 across the braid (the frame's binormal), eased in and out over the middle.
    const std::size_t m = was.points.size();
    const auto push = [&](std::size_t j) {
        const float u = static_cast<float>(j) / static_cast<float>(m - 1);
        const float s = u < 0.3f || u > 0.7f ? 0.0f : std::sin(3.14159265f * (u - 0.3f) / 0.4f);
        return Vec3f{0.0f, 0.04f * s * s, 0.0f};
    };
    std::vector<Vec3f> brushed = was.points;
    for (std::size_t j = 0; j < m; ++j) brushed[j] += frameAt(was, j).toWorld(push(j));
    const GuideSculpt edit = recordSculpt(was, brushed, 1.0f, nullptr);
    // As brushed, on the path it was brushed on.
    const std::vector<Vec3f> same = applySculpt(was, edit, 1.0f, nullptr);
    for (std::size_t j = 0; j < m; ++j) ASSERT_LT((same[j] - brushed[j]).length(), 1e-3f) << j;
    // On the bent path: the bent section with the same push in the bent path's frame.
    const auto worst = [&](const Guide& fed, const GuideSculpt& e) {
        const std::vector<Vec3f> out = applySculpt(fed, e, 1.0f, nullptr);
        float most = 0.0f;
        for (std::size_t j = 0; j < m; ++j) {
            most = std::max(most, (out[j] - (now->points[j] + frameAt(*now, j).toWorld(push(j)))).length());
        }
        return most;
    };
    const float riding = worst(*now, edit);
    EXPECT_LT(riding, 0.006f);
    // Without the path's frames (the section's own form, recorded and applied so): off by far more.
    Guide plainWas = was, plainNow = *now;
    plainWas.pointAttributes.clear();
    plainNow.pointAttributes.clear();
    const float plain = worst(plainNow, recordSculpt(plainWas, brushed, 1.0f, nullptr));
    EXPECT_GT(plain, 3.0f * riding + 0.01f) << riding;
}

TEST(Bun, EachGuideBecomesAPathWindingRoundItsStem) {
    // A guide standing up at the origin: the path rises `lift` up the middle, winds `turns` times
    // round it at `radius` (shrinking to `shrink` of it), `rise` higher a turn, then tucks in.
    auto guides = std::make_shared<GuideSet>();
    guides->add(7, {{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}});
    auto bun = OperatorRegistry::instance().create(op::kBun);
    bun->params().set("radius", 0.5);
    bun->params().set("turns", 2.0);
    bun->params().set("rise", 0.2);
    bun->params().set("lift", 0.3);
    bun->params().set("shrink", 1.0);
    bun->params().set("tuck", false);
    EvalContext ctx;
    const GuidesPtr paths = valueAs<GuidesPtr>(bun->evaluate(ctx, {Value(GuidesPtr(guides))}));
    ASSERT_TRUE(paths && paths->size() == 1u);
    const Guide& p = paths->guides()[0];
    EXPECT_NE(p.id, 7u);  // an ID of its own, from the guide's
    EXPECT_EQ(p.points.front(), (Vec3f{0.0f, 0.0f, 0.0f}));
    // Up the stem, then round: the angle travelled about the axis is two turns.
    float travelled = 0.0f, lowest = 1e9f, highest = -1e9f;
    for (std::size_t i = 1; i < p.points.size(); ++i) {
        const Vec3f a = p.points[i - 1], b = p.points[i];
        if (std::hypot(a.x, a.z) > 1e-4f && std::hypot(b.x, b.z) > 1e-4f) {
            float d = std::atan2(b.z, b.x) - std::atan2(a.z, a.x);
            while (d > 3.14159f) d -= 6.28318f;
            while (d < -3.14159f) d += 6.28318f;
            travelled += d;
        }
        if (std::hypot(b.x, b.z) > 0.45f) lowest = std::min(lowest, b.y), highest = std::max(highest, b.y);
    }
    EXPECT_NEAR(std::abs(travelled), 2.0f * 6.28318f, 0.15f);  // (less the step out of the middle)
    const Vec3f end = p.points.back();
    EXPECT_NEAR(std::hypot(end.x, end.z), 0.5f, 1e-3f);
    EXPECT_NEAR(end.y, 0.3f + 2.0f * 0.2f, 1e-3f);  // two turns up from the stem's top
    EXPECT_GT(lowest, 0.3f - 1e-3f);
    // Clockwise winds the other way; tucked, the end comes back in toward the middle.
    bun->params().set("clockwise", true);
    bun->params().set("tuck", true);
    const GuidesPtr other = valueAs<GuidesPtr>(bun->evaluate(ctx, {Value(GuidesPtr(guides))}));
    const Guide& q = other->guides()[0];
    EXPECT_LT(std::hypot(q.points.back().x, q.points.back().z), 0.2f);
    EXPECT_LT(q.points.back().y, 0.3f + 2.0f * 0.2f);
    const Vec3f a = p.points[10], b = q.points[10];  // a little way round: mirrored about the start
    EXPECT_NEAR(a.y, b.y, 1e-4f);
    EXPECT_GT((a - b).length(), 1e-3f);
    // Flat: a spiral lying at the stem's top, out to the radius.
    bun->params().set("style", std::string("flat"));
    bun->params().set("tuck", false);
    const GuidesPtr flat = valueAs<GuidesPtr>(bun->evaluate(ctx, {Value(GuidesPtr(guides))}));
    for (std::size_t i = 6; i < flat->guides()[0].points.size(); ++i) EXPECT_NEAR(flat->guides()[0].points[i].y, 0.3f, 1e-4f);
    EXPECT_NEAR(std::hypot(flat->guides()[0].points.back().x, flat->guides()[0].points.back().z), 0.5f, 1e-3f);
}

TEST(Bun, ItsStartTurnsSmoothlyWithItsAxis) {
    // Version 2: a guide's axis swept round (across the axes' diagonals, where version 1's frame
    // switched world axes) and up to straight up: where the winding starts turns a little each step,
    // never jumps. Version 1's jumped.
    auto startOf = [](const Vec3f& axis, int version) {
        auto guides = std::make_shared<GuideSet>();
        guides->add(1, {{0.0f, 0.0f, 0.0f}, axis});
        auto bun = OperatorRegistry::instance().create(op::kBun);
        if (version) bun->setNodeVersion(version);
        bun->params().set("lift", 0.0);
        EvalContext ctx;
        const GuidesPtr paths = valueAs<GuidesPtr>(bun->evaluate(ctx, {Value(GuidesPtr(guides))}));
        const Vec3f at = paths->guides()[0].points[20];  // a little way into the winding
        return (at - axis.normalized() * at.dot(axis.normalized())).normalized();
    };
    auto worstStep = [&](int version) {
        float worst = 0.0f;
        Vec3f before;
        for (int k = 0; k <= 200; ++k) {
            const float t = static_cast<float>(k) / 200.0f;
            // Round from +x to +z through the diagonal, rising to nearly straight up.
            const float around = 1.5707963f * t, up = 1.5f * t;
            const Vec3f axis{std::cos(around) * std::cos(up), std::sin(up), std::sin(around) * std::cos(up)};
            const Vec3f start = startOf(axis, version);
            if (k > 0) worst = std::max(worst, std::acos(std::clamp(start.dot(before), -1.0f, 1.0f)));
            before = start;
        }
        return worst;
    };
    EXPECT_LT(worstStep(0), 0.1f) << "version 2: no jump";
    EXPECT_GT(worstStep(1), 0.5f) << "version 1: jumps where its frame switched axes";
}

TEST(Bun, ABraidGathersTheHairIntoTheBun) {
    // On a head: a bun at its top, the hair from all round gathered up into its stem and braided
    // round the coil; none passes through the head.
    BraidScene scene("three");
    scene.sphere();
    scene.setParam("region", 1.2);
    scene.setParam("width", 0.12);
    scene.setParam("end", std::string("bound"));
    const NodeId bun = scene.lg.g.addNode(op::kBun);
    scene.lg.g.node(bun).params().set("radius", 0.2);
    scene.lg.g.node(bun).params().set("rise", 0.1);
    scene.lg.g.node(bun).params().set("lift", 0.1);
    scene.lg.g.connect(scene.guides, bun, 0);
    scene.lg.g.connect(bun, scene.braid, 1);
    const StrandsPtr out = scene.lg.eval(scene.braid);
    const std::vector<float>* woven = out->pointChannel("braidWoven");
    ASSERT_TRUE(woven);
    std::size_t inBun = 0, braided = 0, cut = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t begin = out->strandBegin(s), n = out->strandPointCount(s);
        bool dips = false, any = false;
        for (std::size_t i = 1; i < n; ++i) {
            const Vec3f q = out->strandPoints(s)[i];
            dips = dips || q.length() < 1.0f - 0.01f;  // (past the polygon sphere's sag between its points)
            if ((*woven)[begin + i] < 0.999f) continue;
            any = true;
            // In the bun: above the head's top, within its radius and a braid's width of the middle.
            inBun += q.y > 1.0f && std::hypot(q.x, q.z) < 0.2f + 0.12f ? 1 : 0;
        }
        braided += any ? 1 : 0;
        cut += dips ? 1 : 0;
    }
    EXPECT_GT(braided, 100u);
    EXPECT_GT(inBun, 20u * braided);
    EXPECT_EQ(cut, 0u);
}

TEST(Braid, BraidPressMarksTheHairLyingAgainstAnotherSection) {
    // braidPress, per point: 0 where a strand lies free in its section, up to 1 where it lies on a
    // contact's facet against another section (the sections pressed: separate), for a Clump's
    // strength mapped by 1 - $braidPress to leave the crossings as the Braid pressed them. Hair it
    // marks lies nearer the other sections' hair than hair it leaves; 0 at the root, on the way in
    // and in a free tail; 0 everywhere when the sections pass through each other (separate 0).
    for (const char* style : {"three", "five", "fishtail", "rope"}) {
        for (const bool feed : {false, true}) {
            BraidScene scene(style);
            scene.setParam("end", std::string("free"));
            scene.setParam("tail", 0.25);
            if (feed) {
                scene.setParam("feed", true);
                scene.setParam("region", 0.1);
            }
            const StrandsPtr after = scene.lg.eval(scene.braid);
            const std::vector<float>* sections = after->strandChannel("braidSection");
            const std::vector<float>* press = after->pointChannel("braidPress");
            const std::vector<float>* woven = after->pointChannel("braidWoven");
            const std::vector<float>* tail = after->pointChannel("braidTail");
            ASSERT_TRUE(sections && press && woven && tail) << style;
            // The braided hair's points by section, the woven part's.
            std::vector<std::vector<Vec3f>> of(16);
            for (std::size_t s = 0; s < after->strandCount(); ++s) {
                const int k = static_cast<int>((*sections)[s]);
                const std::size_t begin = after->strandBegin(s), n = after->strandPointCount(s);
                EXPECT_FLOAT_EQ((*press)[begin], 0.0f) << style << " " << s;  // the root
                for (std::size_t i = 0; i < n; ++i) {
                    const float p = (*press)[begin + i];
                    EXPECT_GE(p, 0.0f);
                    EXPECT_LE(p, 1.0f);
                    if ((*woven)[begin + i] <= 0.0f || (*tail)[begin + i] >= 1.0f) EXPECT_FLOAT_EQ(p, 0.0f) << style << " " << s << " " << i;
                    if (k >= 0 && (*woven)[begin + i] >= 1.0f && (*tail)[begin + i] <= 0.0f) {
                        of[static_cast<std::size_t>(k)].push_back(after->strandPoints(s)[i]);
                    }
                }
            }
            // How near a point lies to another section's hair, by braidPress: pressed hair nearer.
            std::vector<PointIndex> indices;
            std::vector<std::vector<Vec3f>> others(of.size());
            for (std::size_t k = 0; k < of.size(); ++k) {
                for (std::size_t o = 0; o < of.size(); ++o) {
                    if (o != k) others[k].insert(others[k].end(), of[o].begin(), of[o].end());
                }
                indices.emplace_back(others[k]);
            }
            double nearPressed = 0.0, nearFree = 0.0;
            std::size_t pressed = 0, free = 0;
            for (std::size_t s = 0; s < after->strandCount(); ++s) {
                const int k = static_cast<int>((*sections)[s]);
                if (k < 0 || others[static_cast<std::size_t>(k)].empty()) continue;
                const std::size_t begin = after->strandBegin(s);
                for (std::size_t i = 0; i < after->strandPointCount(s); ++i) {
                    if ((*woven)[begin + i] < 1.0f || (*tail)[begin + i] > 0.0f) continue;
                    const float p = (*press)[begin + i];
                    if (p > 0.5f || p < 0.02f) {
                        float d2 = 0.0f;
                        indices[static_cast<std::size_t>(k)].nearest(after->strandPoints(s)[i], &d2);
                        (p > 0.5f ? nearPressed : nearFree) += std::sqrt(d2);
                        ++(p > 0.5f ? pressed : free);
                    }
                }
            }
            EXPECT_GT(pressed, 100u) << style << " feed " << feed;
            EXPECT_GT(free, 100u) << style << " feed " << feed;
            if (pressed && free) {
                // (a fed braid's few strands lie further apart: nearer by less)
                EXPECT_LT(nearPressed / pressed, (feed ? 0.75 : 0.6) * nearFree / free) << style << " feed " << feed;
                std::printf("  %s%s: %zu pressed, %zu free; to another section %.4f vs %.4f\n", style, feed ? " fed" : "", pressed, free,
                            nearPressed / pressed, nearFree / free);
            }
            scene.lg.g.node(scene.braid).setNodeVersion(2);  // (separate: version 2's; 3 always presses)
            scene.setParam("separate", 0.0);
            const StrandsPtr plain = scene.lg.eval(scene.braid);
            const std::vector<float>* none = plain->pointChannel("braidPress");
            ASSERT_TRUE(none) << style;
            EXPECT_EQ(*std::max_element(none->begin(), none->end()), 0.0f) << style;
        }
    }
}

// Issue 148: the braid's own along-the-length controls and its seams.

// How far a point lies from BraidScene's path (the line x 0.5, z 0.5 up y).
float offPath(const Vec3f& p) { return std::hypot(p.x - 0.5f, p.z - 0.5f); }

// The braided points (woven, not in the tail) of `out` whose height lies in [lo, hi): their mean
// distance off the path.
double meanOffPath(const StrandSet& out, float lo, float hi) {
    const std::vector<float>* woven = out.pointChannel("braidWoven");
    const std::vector<float>* tail = out.pointChannel("braidTail");
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t s = 0; s < out.strandCount(); ++s) {
        const std::size_t begin = out.strandBegin(s);
        for (std::size_t i = 0; i < out.strandPointCount(s); ++i) {
            const Vec3f& p = out.strandPoints(s)[i];
            if ((*woven)[begin + i] < 1.0f || (*tail)[begin + i] > 0.0f || p.y < lo || p.y >= hi) continue;
            sum += offPath(p);
            ++count;
        }
    }
    return count ? sum / static_cast<double>(count) : 0.0;
}

// The braided strands' mean length.
double meanLength(const StrandSet& out) {
    const std::vector<float>* id = out.strandChannel("braidId");
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t s = 0; s < out.strandCount(); ++s) {
        if ((*id)[s] < 0.0f) continue;
        sum += arcLength(out.strandPoints(s), out.strandPointCount(s));
        ++count;
    }
    return count ? sum / static_cast<double>(count) : 0.0;
}

TEST(Braid, BraidIntersectionMarksTheSeamsBetweenSections) {
    // braidIntersection, per point: 1 where a strand lies at or inside another section (a seam), 0
    // intersectionFalloff braid widths from every other section (the free bulk of a lobe), 0 at the
    // root and on the way in. Hair it marks lies nearer the other sections' hair than hair it leaves.
    for (const char* style : {"three", "five", "rope"}) {
        for (const bool feed : {false, true}) {
            BraidScene scene(style);
            if (feed) {
                scene.setParam("feed", true);
                scene.setParam("region", 0.1);
            }
            const StrandsPtr after = scene.lg.eval(scene.braid);
            const std::vector<float>* sections = after->strandChannel("braidSection");
            const std::vector<float>* cross = after->pointChannel("braidIntersection");
            const std::vector<float>* woven = after->pointChannel("braidWoven");
            const std::vector<float>* tail = after->pointChannel("braidTail");
            ASSERT_TRUE(sections && cross && woven && tail) << style;
            std::vector<std::vector<Vec3f>> of(16);
            for (std::size_t s = 0; s < after->strandCount(); ++s) {
                const int k = static_cast<int>((*sections)[s]);
                const std::size_t begin = after->strandBegin(s);
                EXPECT_FLOAT_EQ((*cross)[begin], 0.0f) << style << " " << s;
                for (std::size_t i = 0; i < after->strandPointCount(s); ++i) {
                    const float c = (*cross)[begin + i];
                    EXPECT_GE(c, 0.0f);
                    EXPECT_LE(c, 1.0f);
                    if ((*woven)[begin + i] <= 0.0f) EXPECT_FLOAT_EQ(c, 0.0f) << style << " " << s << " " << i;
                    if (k >= 0 && (*woven)[begin + i] >= 1.0f && (*tail)[begin + i] <= 0.0f) {
                        of[static_cast<std::size_t>(k)].push_back(after->strandPoints(s)[i]);
                    }
                }
            }
            std::vector<PointIndex> indices;
            std::vector<std::vector<Vec3f>> others(of.size());
            for (std::size_t k = 0; k < of.size(); ++k) {
                for (std::size_t o = 0; o < of.size(); ++o) {
                    if (o != k) others[k].insert(others[k].end(), of[o].begin(), of[o].end());
                }
                indices.emplace_back(others[k]);
            }
            double nearSeam = 0.0, nearFree = 0.0;
            std::size_t seam = 0, free = 0;
            for (std::size_t s = 0; s < after->strandCount(); ++s) {
                const int k = static_cast<int>((*sections)[s]);
                if (k < 0 || others[static_cast<std::size_t>(k)].empty()) continue;
                const std::size_t begin = after->strandBegin(s);
                for (std::size_t i = 0; i < after->strandPointCount(s); ++i) {
                    if ((*woven)[begin + i] < 1.0f || (*tail)[begin + i] > 0.0f) continue;
                    const float c = (*cross)[begin + i];
                    if (c > 0.8f || c < 0.05f) {
                        float d2 = 0.0f;
                        indices[static_cast<std::size_t>(k)].nearest(after->strandPoints(s)[i], &d2);
                        (c > 0.8f ? nearSeam : nearFree) += std::sqrt(d2);
                        ++(c > 0.8f ? seam : free);
                    }
                }
            }
            EXPECT_GT(seam, 50u) << style << " feed " << feed;
            EXPECT_GT(free, 50u) << style << " feed " << feed;
            if (seam && free) {
                EXPECT_LT(nearSeam / seam, 0.75 * nearFree / free) << style << " feed " << feed;
                std::printf("  %s%s: %zu at seams, %zu free; to another section %.4f vs %.4f\n", style, feed ? " fed" : "", seam, free,
                            nearSeam / seam, nearFree / free);
            }
            // A wider falloff marks more of the hair.
            const auto marked = [](const std::vector<float>& v) {
                return std::count_if(v.begin(), v.end(), [](float c) { return c > 0.5f; });
            };
            const auto narrow = marked(*cross);
            scene.setParam("intersectionFalloff", 0.6);
            const StrandsPtr wide = scene.lg.eval(scene.braid);
            EXPECT_GT(marked(*wide->pointChannel("braidIntersection")), narrow) << style << " feed " << feed;
        }
    }
}

TEST(Braid, BulgeSwellsTheLobesNotTheSeams) {
    // Bulge swells each section where it lies free of the others (braidIntersection low), not at
    // the seams: the free hair moves out from the path more than the hair at a seam does.
    BraidScene scene("three");
    const StrandsPtr flat = scene.lg.eval(scene.braid);
    scene.setParam("bulge", 0.8);
    const StrandsPtr puffed = scene.lg.eval(scene.braid);
    ASSERT_EQ(flat->pointCount(), puffed->pointCount());
    const std::vector<float>& cross = *flat->pointChannel("braidIntersection");
    const std::vector<float>& woven = *flat->pointChannel("braidWoven");
    const std::vector<float>& tail = *flat->pointChannel("braidTail");
    double freeGrew = 0.0, seamGrew = 0.0;
    std::size_t free = 0, seam = 0;
    for (std::size_t p = 0; p < flat->pointCount(); ++p) {
        if (woven[p] < 1.0f || tail[p] > 0.0f) continue;
        const double grew = offPath(puffed->positions()[p]) - offPath(flat->positions()[p]);
        if (cross[p] < 0.05f) freeGrew += grew, ++free;
        if (cross[p] > 0.95f) seamGrew += grew, ++seam;
    }
    ASSERT_GT(free, 50u);
    ASSERT_GT(seam, 50u);
    EXPECT_GT(freeGrew / free, 0.0);
    EXPECT_GT(freeGrew / free, 2.0 * std::abs(seamGrew / seam)) << "free " << freeGrew / free << " seam " << seamGrew / seam;
    // None: as before (the default changes nothing).
    scene.setParam("bulge", 0.0);
    const StrandsPtr again = scene.lg.eval(scene.braid);
    EXPECT_EQ(again->positions(), flat->positions());
}

TEST(Braid, FrequencyProfileSetsHowCloseTheCrossingsAreAlongTheBraid) {
    // 0.5 (the default): tightness as set; 1 twice the crossings (a braided strand runs longer, its
    // weave tighter), 0 half.
    BraidScene scene("three");
    const double asSet = meanLength(*scene.lg.eval(scene.braid));
    scene.setParam("frequencyProfile", Ramp::constant(1.0f));
    const double more = meanLength(*scene.lg.eval(scene.braid));
    scene.setParam("frequencyProfile", Ramp::constant(0.0f));
    const double fewer = meanLength(*scene.lg.eval(scene.braid));
    EXPECT_GT(more, asSet * 1.01);
    EXPECT_LT(fewer, asSet * 0.99);
}

TEST(Braid, TwistTurnsTheBraidMoreTowardItsEnd) {
    // twist (degrees, start to end) by twistProfile (0 to 1 by default): the braid turned about its
    // path, little near its start and the most near its end; 0 changes nothing.
    BraidScene scene("three");
    const StrandsPtr straight = scene.lg.eval(scene.braid);
    scene.setParam("twist", 0.0);
    EXPECT_EQ(scene.lg.eval(scene.braid)->positions(), straight->positions());
    scene.setParam("twist", 180.0);
    const StrandsPtr twisted = scene.lg.eval(scene.braid);
    ASSERT_EQ(twisted->pointCount(), straight->pointCount());
    const std::vector<float>& woven = *straight->pointChannel("braidWoven");
    const std::vector<float>& tail = *straight->pointChannel("braidTail");
    double low = 0.0, high = 0.0;
    std::size_t lows = 0, highs = 0;
    for (std::size_t p = 0; p < straight->pointCount(); ++p) {
        if (woven[p] < 1.0f || tail[p] > 0.0f) continue;
        const float y = straight->positions()[p].y;
        const double moved = (twisted->positions()[p] - straight->positions()[p]).length();
        if (y < 0.35f) low += moved, ++lows;
        if (y > 0.65f) high += moved, ++highs;
    }
    ASSERT_GT(lows, 20u);
    ASSERT_GT(highs, 20u);
    // (the weave's lobes sit off the path at different distances, so a point moves by more than its
    // turn's chord alone: about 1.8 times as far near the end as near the start)
    EXPECT_GT(high / highs, 1.5 * low / lows) << "low " << low / lows << " high " << high / highs;
}

TEST(Braid, LayersPaintedOnItsGuideScaleTheBraidAlongIt) {
    // A guide layer named as widthLayer (braidWidth) narrows the braid where it is darker; one named
    // as thicknessLayer (braidThickness) flattens it; none of those names: no change.
    BraidScene scene("three");
    const StrandsPtr plain = scene.lg.eval(scene.braid);
    const double plainTop = meanOffPath(*plain, 0.6f, 0.8f), plainLow = meanOffPath(*plain, 0.25f, 0.4f);
    auto painted = [&](const char* layer, std::vector<float> values) {
        auto set = std::make_shared<GuideSet>();
        Guide& g = set->add(1, {{0.5f, 0, 0.5f}, {0.5f, 0.5f, 0.5f}, {0.5f, 1.0f, 0.5f}});
        g.pointAttributes[layer] = std::move(values);
        scene.lg.ext.set("guides", GuidesPtr(set), ++scene.version);
        return scene.lg.eval(scene.braid);
    };
    const StrandsPtr narrowed = painted("braidWidth", {1.0f, 1.0f, 0.4f});
    EXPECT_LT(meanOffPath(*narrowed, 0.6f, 0.8f), 0.85 * plainTop);
    EXPECT_NEAR(meanOffPath(*narrowed, 0.25f, 0.4f), plainLow, 0.15 * plainLow);
    const StrandsPtr other = painted("someLayer", {1.0f, 1.0f, 0.4f});
    EXPECT_NEAR(meanOffPath(*other, 0.6f, 0.8f), plainTop, 0.02 * plainTop);
    const StrandsPtr thin = painted("braidThickness", {0.3f, 0.3f, 0.3f});
    EXPECT_LT(meanOffPath(*thin, 0.3f, 0.8f), meanOffPath(*plain, 0.3f, 0.8f));
}

TEST(Braid, ItsParentTubeShowsTheBraidAndShapesIt) {
    // Joining by region along a guide with a tube (the guide workflow): braidPathTubes gives the
    // guide's tube as the braid is (its width): an untouched tube, the node's width; one brushed or
    // filled, the node's width times the tube's over an untouched one's (tubeFollow).
    BraidScene scene("three");
    auto tubed = [&](std::vector<float> widths) {
        auto set = std::make_shared<GuideSet>();
        Guide& g = set->add(1, {{0.5f, 0, 0.5f}, {0.5f, 0.5f, 0.5f}, {0.5f, 1.0f, 0.5f}});
        g.hasTube = true;
        g.tube.width = std::move(widths);
        scene.lg.ext.set("guides", GuidesPtr(set), ++scene.version);
        EvalContext ctx;
        ctx.externals = &scene.lg.ext;
        const std::vector<Value> inputs{scene.lg.evalValue(scene.lg.scatter), scene.lg.evalValue(scene.guides)};
        return braidPathTubes(scene.lg.g.node(scene.braid), ctx, inputs);
    };
    const BraidPathTubes even = tubed({0.1f, 0.1f});
    ASSERT_EQ(even.count(1), 1u);
    const BraidPathTube& plain = even.at(1);
    ASSERT_EQ(plain.width.size(), BraidPathTube::kSamples);
    const double width = scene.lg.g.node(scene.braid).params().getDouble("width");
    EXPECT_NEAR(plain.width[BraidPathTube::kSamples / 3], width, 0.25 * width) << "the braid's own width";
    for (const float a : plain.aspect) EXPECT_LT(a, 1.0f);  // a braid is flatter than round
    // Filled twice as wide as an untouched tube: the braid twice as wide; wider toward the tip, too.
    const BraidPathTubes filled = tubed({0.2f, 0.2f});
    const std::size_t third = BraidPathTube::kSamples / 3;
    EXPECT_NEAR(filled.at(1).width[third], 2.0f * plain.width[third], 0.1f * plain.width[third]) << "Fill scales the braid";
    const BraidPathTubes wide = tubed({0.2f, 0.4f});
    const std::size_t tip = BraidPathTube::kSamples * 3 / 4;
    EXPECT_GT(wide.at(1).width[tip], 1.3f * filled.at(1).width[tip]) << "brushed wider toward the tip: the braid too";
    scene.setParam("join", std::string("tube"));
    EXPECT_TRUE(tubed({0.1f, 0.2f}).empty()) << "join tube: its tubes are the braids";
}

TEST(Braid, HandsTheMapsPaintedOnItsGuideToItsHair) {
    // A guide map painted on a braid's guide (the hair never blended from it by Interpolate) reaches
    // the hair braided along it: a point channel, black where the guide is painted black along it.
    BraidScene scene("three");
    auto set = std::make_shared<GuideSet>();
    Guide& g = set->add(1, {{0.5f, 0, 0.5f}, {0.5f, 0.5f, 0.5f}, {0.5f, 1.0f, 0.5f}});
    g.attributes["amp"] = 1.0f;
    g.pointAttributes["amp"] = {1.0f, 1.0f, 0.0f};
    scene.lg.ext.set("guides", GuidesPtr(set), ++scene.version);
    const StrandsPtr hair = scene.lg.eval(scene.braid);
    const std::vector<float>* amp = hair->pointChannel("amp");
    ASSERT_TRUE(amp);
    const std::vector<float>& id = *hair->strandChannel("braidId");
    std::size_t braided = 0;
    for (std::size_t s = 0; s < hair->strandCount(); ++s) {
        if (id[s] < 0.0f || hair->strandPointCount(s) < 4) continue;
        ++braided;
        const std::size_t b = hair->strandBegin(s), n = hair->strandPointCount(s);
        EXPECT_NEAR((*amp)[b], 1.0f, 1e-4f);
        EXPECT_LT((*amp)[b + n - 1], 0.05f);
    }
    EXPECT_GT(braided, 10u);
}

TEST(Braid, AClumpAlongItsSectionsKeepsTheirOutline) {
    // A Clump after the Braid, by its sections (upstreamClump by braidSection): its locks gather
    // inside each section and the section keeps its outline (keepTubeThickness, direction by
    // direction round it: the bulge's lobes, the flatness), however strongly it clumps.
    BraidScene scene("three");
    scene.setParam("bulge", 1.5);
    scene.setParam("flatness", 0.7);
    const NodeId clump = scene.lg.add(op::kClump, scene.braid);
    ParamSet& c = scene.lg.g.node(clump).params();
    c.set("centersFrom", std::string("upstreamClump"));
    c.set("upstreamChannel", std::string("braidSection"));
    c.set("count", std::int64_t{600});
    c.set("strength", 0.9);
    const StrandsPtr before = scene.lg.eval(scene.braid);
    const StrandsPtr after = scene.lg.eval(clump);
    ASSERT_EQ(after->pointCount(), before->pointCount());
    // Each section's reach at each share along it, four ways across the path (it runs along y):
    // +x, -x, +z, -z from the section's middle there.
    auto reach = [&](const StrandSet& set) {
        std::map<std::pair<int, int>, std::array<double, 4>> most;
        std::map<std::pair<int, int>, std::pair<Vec3f, int>> middle;
        const std::vector<float>& sec = *set.strandChannel("braidSection");
        for (int pass = 0; pass < 2; ++pass) {
            for (std::size_t s = 0; s < set.strandCount(); ++s) {
                if (sec[s] < 0.0f || set.strandPointCount(s) < 10) continue;
                const std::size_t n = set.strandPointCount(s);
                for (int b = 3; b < 8; ++b) {
                    const std::size_t i = static_cast<std::size_t>(b) * (n - 1) / 10;
                    const Vec3f p = set.strandPoints(s)[i];
                    const auto key = std::make_pair(static_cast<int>(sec[s]), b);
                    if (pass == 0) {
                        auto& m = middle[key];
                        m.first = m.first + p;
                        ++m.second;
                    } else {
                        const Vec3f d = p - middle[key].first / static_cast<float>(middle[key].second);
                        auto& r = most[key];
                        r[0] = std::max(r[0], static_cast<double>(d.x));
                        r[1] = std::max(r[1], static_cast<double>(-d.x));
                        r[2] = std::max(r[2], static_cast<double>(d.z));
                        r[3] = std::max(r[3], static_cast<double>(-d.z));
                    }
                }
            }
        }
        return most;
    };
    const auto was = reach(*before), now = reach(*after);
    ASSERT_GT(was.size(), 6u);
    // The farthest hair each way: one stray lock moves it, so each way holds loosely, and all of
    // them together, on average, closely.
    double ratios = 0.0;
    int ways = 0;
    for (const auto& [key, r] : was) {
        ASSERT_TRUE(now.count(key));
        for (int k = 0; k < 4; ++k) {
            if (r[k] < 1e-4) continue;
            const double ratio = now.at(key)[k] / r[k];
            EXPECT_GT(ratio, 0.7) << "section " << key.first << " at " << key.second << ", way " << k;
            EXPECT_LT(ratio, 1.5) << "section " << key.first << " at " << key.second << ", way " << k;
            ratios += ratio;
            ++ways;
        }
    }
    ASSERT_GT(ways, 12);
    std::printf("  clumped section reach / braid's: %.3f on average over %d ways\n", ratios / ways, ways);
    EXPECT_GT(ratios / ways, 0.9);
    EXPECT_LT(ratios / ways, 1.1);
}

TEST(Braid, NoiseHeldAtBraidSeamsMovesTheLobesMore) {
    // Noise's holdAtBraidSeams: its amplitude times 1 - seamHold x smoothstep(braidIntersection, 0,
    // seamFalloff) at each point (look_stage_params.h holdAtBraidSeams), as loud free of the seams.
    BraidScene scene("three");
    const NodeId noise = scene.lg.add(op::kNoise, scene.braid);
    scene.lg.g.node(noise).params().set("amplitude", 0.05);
    // (Each point moved by its own noise alone: keeping length, a point at a seam moves with the
    // hair above it however quiet its own noise.)
    scene.lg.g.node(noise).params().set("keepLength", false);
    const StrandsPtr braided = scene.lg.eval(scene.braid);
    const StrandsPtr loud = scene.lg.eval(noise);
    scene.lg.g.node(noise).params().set("holdAtBraidSeams", true);
    const StrandsPtr quiet = scene.lg.eval(noise);
    ASSERT_EQ(quiet->pointCount(), braided->pointCount());
    const std::vector<float>& cross = *braided->pointChannel("braidIntersection");
    double seamLoud = 0.0, seamQuiet = 0.0, freeLoud = 0.0, freeQuiet = 0.0;
    for (std::size_t p = 0; p < braided->pointCount(); ++p) {
        const double a = (loud->positions()[p] - braided->positions()[p]).length(), b = (quiet->positions()[p] - braided->positions()[p]).length();
        if (cross[p] > 0.95f) seamLoud += a, seamQuiet += b;
        if (cross[p] < 0.02f) freeLoud += a, freeQuiet += b;
    }
    ASSERT_GT(seamLoud, 0.0);
    ASSERT_GT(freeLoud, 0.0);
    EXPECT_LT(seamQuiet, 0.2 * seamLoud) << "the seams held";
    EXPECT_GT(freeQuiet, 0.8 * freeLoud) << "the lobes as loud";
}

TEST(Braid, SmoothChannelSoftensBraidPressAlongEachStrand) {
    // A SmoothChannel after the Braid: braidPress changes less from point to point (its contacts
    // fade in and out over a longer stretch), stays within 0-1 and spreads, no more, over the strand
    // (its mean about kept); strength 0, length 0, a strand channel or a channel the strands lack:
    // handed on as they are.
    BraidScene scene("three");
    const NodeId smooth = scene.lg.add(op::kSmoothChannel, scene.braid);
    auto set = [&](const char* name, ParamValue value) { scene.lg.g.node(smooth).params().set(name, std::move(value)); };
    set("length", 0.2);
    const StrandsPtr before = scene.lg.eval(scene.braid);
    const StrandsPtr after = scene.lg.eval(smooth);
    const std::vector<float>* was = before->pointChannel("braidPress");
    const std::vector<float>* now = after->pointChannel("braidPress");
    ASSERT_TRUE(was && now);
    ASSERT_EQ(was->size(), now->size());
    double stepsWas = 0.0, stepsNow = 0.0, sumWas = 0.0, sumNow = 0.0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const std::size_t begin = after->strandBegin(s), n = after->strandPointCount(s);
        for (std::size_t i = 0; i < n; ++i) {
            EXPECT_GE((*now)[begin + i], -1e-6f);
            EXPECT_LE((*now)[begin + i], 1.0f + 1e-6f);
            sumWas += (*was)[begin + i];
            sumNow += (*now)[begin + i];
            if (i > 0) {
                stepsWas += std::abs((*was)[begin + i] - (*was)[begin + i - 1]);
                stepsNow += std::abs((*now)[begin + i] - (*now)[begin + i - 1]);
            }
        }
    }
    ASSERT_GT(stepsWas, 0.0);
    EXPECT_LT(stepsNow, 0.6 * stepsWas) << "smoother along the strands";
    EXPECT_NEAR(sumNow, sumWas, 0.15 * sumWas) << "spread, not lost";
    std::printf("  braidPress steps along the strands %.1f -> %.1f\n", stepsWas, stepsNow);
    EXPECT_EQ(after->positions(), before->positions());  // the shape untouched

    for (const auto& [name, value] : std::vector<std::pair<const char*, ParamValue>>{
             {"affect", 0.0}, {"length", 0.0}, {"channel", std::string("braidSection")}, {"channel", std::string("noSuch")}}) {
        BraidScene same("three");
        const NodeId node = same.lg.add(op::kSmoothChannel, same.braid);
        same.lg.g.node(node).params().set(name, value);
        const StrandsPtr in = same.lg.eval(same.braid);
        const StrandsPtr out = same.lg.eval(node);
        EXPECT_EQ(*out->pointChannel("braidPress"), *in->pointChannel("braidPress")) << name;
    }
}

TEST(Braid, FedHairGetsFeedCardsFromTheScalpIntoTheBraid) {
    // Cards of a fed cornrow (braidCards sections, the default): its section tubes, and the hair's
    // way in (from the roots along the scalp to where it joins) on feed cards lying on the scalp,
    // each of strands the braid fed, ending where they join it.
    BraidScene row("cornrow", {{0.2f, 0.01f, 0.5f}, {0.8f, 0.01f, 0.5f}});
    row.setParam("feed", true);
    row.setParam("region", 0.15);
    const StrandsPtr braided = row.lg.eval(row.braid);
    const auto plane = test::makePlane(16);
    const CardMesh mesh = buildCards(*braided, plane.get(), {});
    const std::vector<float>* ids = braided->strandChannel("braidId");
    std::size_t tubes = 0, feeds = 0, inward = 0;
    for (const CardMesh::Card& c : mesh.cards) {
        if (c.braid < 0) continue;
        if (c.tubeArc > 0.0f) {
            ++tubes;
            EXPECT_FALSE(c.braidFeed);
            continue;
        }
        ASSERT_TRUE(c.braidFeed) << "a cornrow's flat card is a feed card";
        ++feeds;
        for (const std::size_t i : c.strands) EXPECT_GE((*ids)[i], 0.0f);
        const std::size_t mid = c.refCenter.size() / 2;
        EXPECT_LT(c.refCenter[mid].y, 0.06f);                     // on the scalp
        EXPECT_GT(c.refNormal[mid].dot(Vec3f{0, 1, 0}), 0.8f);   // facing out of it
        // From the roots (away from the row) to the row (the region's, about the row's start, may
        // gather from both sides).
        if (std::abs(c.refCenter.front().z - 0.5f) > std::abs(c.refCenter.back().z - 0.5f)) ++inward;
    }
    EXPECT_GE(tubes, 2u);
    EXPECT_GE(feeds, 2u);
    EXPECT_GE(2 * inward, feeds);
}

TEST(Braid, BoxBraidsPickTheirOwnPaths) {
    // No braids input: paths picked among the strands about `region` apart, each taking the strands
    // around it.
    LookGraph lg{3000.0, 16};
    lg.segments(24);
    const NodeId braid = lg.add(op::kBraid, lg.scatter);
    lg.g.node(braid).params().set("region", 0.25);  // about 16 braids over the unit plane
    const StrandsPtr before = lg.eval(lg.scatter);
    const StrandsPtr after = lg.eval(braid);
    const std::vector<float>* ids = after->strandChannel("braidId");
    ASSERT_TRUE(ids);
    std::set<float> distinct;
    std::size_t moved = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        if ((*ids)[s] < 0.0f) continue;
        distinct.insert((*ids)[s]);
        moved += strandMoved(*before, *after, s) ? 1 : 0;
    }
    EXPECT_GE(distinct.size(), 6u);
    EXPECT_GT(moved, 300u);
}

TEST(Braid, BraidIdIsMinusOneForLooseStrands) {
    // Every strand rooted within the region is braided (moved, its braidId set); the rest stay as
    // they were, braidId -1.
    BraidScene scene("three");
    const StrandsPtr before = scene.lg.eval(scene.lg.scatter);
    const StrandsPtr after = scene.lg.eval(scene.braid);
    const std::vector<float>* ids = after->strandChannel("braidId");
    ASSERT_TRUE(ids);
    std::size_t inRegion = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const Vec3f r = before->strandPoints(s)[0];
        const float d = std::hypot(r.x - 0.5f, r.z - 0.5f);
        const bool moved = strandMoved(*before, *after, s);
        EXPECT_EQ(moved, (*ids)[s] >= 0.0f) << s;  // loose (out of the region): -1
        if (d > 0.25f) {
            EXPECT_FALSE(moved) << s;
            continue;
        }
        ++inRegion;
        EXPECT_TRUE(moved) << s;  // no strays: every strand in the region braided
    }
    EXPECT_GT(inRegion, 400u);
}

TEST(Braid, AddsPointsSoEveryWeaveRepeatIsDrawn) {
    // A path 1 long, 0.25 wide narrowing to 0.55 of that, at tightness 1: a step 0.6 widths long,
    // about 8.9 steps of 4 points each (36 segments), on strands of 24 segments: a version 1 node's
    // and a version 2 node's alike.
    {
        BraidScene plain("three");
        plain.lg.g.node(plain.braid).setNodeVersion(1);
        const StrandsPtr braided = plain.lg.eval(plain.braid);
        for (std::size_t s = 0; s < braided->strandCount(); ++s) {
            if ((*braided->strandChannel("braidId"))[s] < 0.0f) continue;
            EXPECT_GE(braided->strandPointCount(s), 37u) << s;
            EXPECT_LE(braided->strandPointCount(s), 38u) << s;
        }
    }
    BraidScene scene("three");
    const StrandsPtr before = scene.lg.eval(scene.lg.scatter);
    const StrandsPtr after = scene.lg.eval(scene.braid);
    ASSERT_TRUE(after->validate());
    const std::vector<float>* ids = after->strandChannel("braidId");
    ASSERT_TRUE(ids);
    std::size_t braided = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const std::size_t n = after->strandPointCount(s);
        if ((*ids)[s] < 0.0f) {
            EXPECT_EQ(n, before->strandPointCount(s)) << s;  // loose: as it came
            continue;
        }
        ++braided;
        EXPECT_GE(n, 37u) << s;
        EXPECT_LE(n, 38u) << s;
        EXPECT_EQ(after->strandPoints(s)[0], before->strandPoints(s)[0]) << s;  // the root stays
    }
    EXPECT_GT(braided, 200u);
    // Tighter, more points.
    scene.setParam("frequency", 2.0);
    const StrandsPtr tighter = scene.lg.eval(scene.braid);
    for (std::size_t s = 0; s < tighter->strandCount(); ++s) {
        if ((*tighter->strandChannel("braidId"))[s] >= 0.0f) EXPECT_GE(tighter->strandPointCount(s), 70u) << s;
    }
}

TEST(Braid, AResampleAfterItKeepsTheWeavesPoints) {
    // The default graph's Resample (16 segments) after a Braid: the loose strands take its count,
    // the braided keep theirs.
    BraidScene scene("three");
    const NodeId resample = scene.lg.add(op::kResample, scene.braid);
    scene.lg.g.node(resample).params().set("segments", std::int64_t{8});
    const StrandsPtr out = scene.lg.eval(resample);
    const std::vector<float>* ids = out->strandChannel("braidId");
    ASSERT_TRUE(ids);
    std::size_t braided = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        if ((*ids)[s] >= 0.0f) {
            ++braided;
            EXPECT_GE(out->strandPointCount(s), 37u) << s;
        } else {
            EXPECT_EQ(out->strandPointCount(s), 9u) << s;
        }
    }
    EXPECT_GT(braided, 200u);
}

TEST(Braid, SectionsArePartedByTheSideTheHairLiesOn) {
    // A path along x over the plane: hair rooted to one side of it (z) goes into the section on that
    // side, so the sections leave the scalp without crossing each other.
    BraidScene scene("three", {{0.5f, 0.01f, 0.5f}, {1.5f, 0.01f, 0.5f}});
    scene.setParam("frequency", 0.3);
    const StrandsPtr before = scene.lg.eval(scene.lg.scatter);
    const StrandsPtr after = scene.lg.eval(scene.braid);
    const std::vector<float>* ids = after->strandChannel("braidId");
    ASSERT_TRUE(ids);
    std::size_t sided = 0, agree = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        if ((*ids)[s] < 0.0f) continue;
        const Vec3f d = before->strandPoints(s)[0] - Vec3f{0.5f, 0.01f, 0.5f};
        if (std::abs(d.z) < 0.6f * d.length()) continue;  // in the middle section's wedges
        const std::size_t n = after->strandPointCount(s);
        const Vec3f joined = after->strandPoints(s)[(n - 1) / 6];  // just past the gather
        ++sided;
        agree += (joined.z - 0.5f) * d.z > 0.0f ? 1 : 0;
    }
    EXPECT_GT(sided, 50u);
    EXPECT_GT(agree, sided * 95 / 100);
}

TEST(Braid, FeedThickensTheBraidWithTheHairItPicksUp) {
    // The sections' center curves along a fed row: narrow where it has picked up little, wide
    // where it holds most of its hair.
    auto spread = [](float from, float to) {
        BraidScene row = fedRow();
        row.setParam("region", 0.05);
        row.setParam("widthProfile", Ramp::constant(1.0f));
        row.setParam("tail", 0.0);
        row.setParam("display", std::string("paths"));
        const StrandsPtr curves = row.lg.eval(row.braid);
        const std::vector<float>* section = curves->strandChannel("braidSection");
        EXPECT_TRUE(section);
        float most = 0.0f;
        for (std::size_t s = 0; s < curves->strandCount(); ++s) {
            if (!section || (*section)[s] < 0.0f) continue;
            for (std::size_t i = 0; i < curves->strandPointCount(s); ++i) {
                const Vec3f p = curves->strandPoints(s)[i];
                if (p.x >= from && p.x <= to) most = std::max(most, std::abs(p.z - 0.5f));
            }
        }
        return most;
    };
    EXPECT_LT(spread(0.22f, 0.42f), 0.75f * spread(0.58f, 0.78f));
}

TEST(Braid, ThePathsOutputHandsOnThePathsItBraidsAlong) {
    // Its braids input's paths, evenly resampled, in their order with their IDs.
    BraidScene scene("three");
    scene.addPath({{0.2f, 0, 0.2f}, {0.2f, 1.0f, 0.2f}});
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    const GuidesPtr paths = valueAs<GuidesPtr>(scene.lg.g.evaluateOutput(scene.braid, 1, ctx));
    ASSERT_TRUE(paths);
    ASSERT_EQ(paths->guides().size(), 2u);
    for (std::size_t b = 0; b < 2; ++b) {
        const Guide& g = paths->guides()[b];
        EXPECT_EQ(g.id, b + 1);
        ASSERT_GE(g.points.size(), 64u);
        const Vec3f axis = b == 0 ? Vec3f{0.5f, 0.0f, 0.5f} : Vec3f{0.2f, 0.0f, 0.2f};
        for (const Vec3f& p : g.points) EXPECT_LT(std::hypot(p.x - axis.x, p.z - axis.z), 1e-5f) << b;
        EXPECT_NEAR(g.points.back().y, 1.0f, 1e-5f);
    }
    // Without a braids input: the paths it picked among the strands, each a strand's (its ID).
    LookGraph lg{3000.0, 16};
    const NodeId braid = lg.add(op::kBraid, lg.scatter);
    lg.g.node(braid).params().set("region", 0.3);
    EvalContext own;
    own.externals = &lg.ext;
    const GuidesPtr picked = valueAs<GuidesPtr>(lg.g.evaluateOutput(braid, 1, own));
    const StrandsPtr strands = lg.eval(lg.scatter);
    ASSERT_TRUE(picked);
    EXPECT_GE(picked->guides().size(), 4u);
    const std::set<StrandId> ids(strands->ids().begin(), strands->ids().end());
    for (const Guide& g : picked->guides()) EXPECT_TRUE(ids.count(g.id)) << g.id;
}

TEST(Braid, DisplayPathsShowsEachPathAndItsSections) {
    BraidScene scene("three");
    scene.addPath({{0.2f, 0, 0.2f}, {0.2f, 1.0f, 0.2f}});
    scene.setParam("display", std::string("paths"));
    const StrandsPtr curves = scene.lg.eval(scene.braid);
    ASSERT_EQ(curves->strandCount(), 8u);  // two paths, each with its three sections
    ASSERT_TRUE(curves->validate());
    const std::vector<float>* ids = curves->strandChannel("braidId");
    const std::vector<float>* section = curves->strandChannel("braidSection");
    ASSERT_TRUE(ids && section);
    std::set<StrandId> distinct(curves->ids().begin(), curves->ids().end());
    EXPECT_EQ(distinct.size(), 8u);
    for (std::size_t s = 0; s < 8; ++s) {
        const float braid = static_cast<float>(s / 4);
        EXPECT_FLOAT_EQ((*ids)[s], braid) << s;
        EXPECT_FLOAT_EQ((*section)[s], static_cast<float>(s % 4) - 1.0f) << s;
        const Vec3f axis = s < 4 ? Vec3f{0.5f, 0.0f, 0.5f} : Vec3f{0.2f, 0.0f, 0.2f};
        for (std::size_t i = 0; i < curves->strandPointCount(s); ++i) {
            const Vec3f p = curves->strandPoints(s)[i];
            const float off = std::hypot(p.x - axis.x, p.z - axis.z);
            if (s % 4 == 0) EXPECT_LT(off, 1e-5f) << s;    // the path itself
            else EXPECT_LT(off, 0.5f * 0.25f) << s;         // a section's center, within the braid
        }
    }
}

// How much the sections move across the braid between heights `from` and `to` of a standing braid:
// each section's mean (x, z) in bands 0.02 high, the distance its mean travels from band to band,
// summed over the sections. Woven, the sections cross from side to side; as one bundle, each keeps
// its place.
float sectionMotion(const StrandSet& out, float from, float to) {
    const std::vector<float>* sections = out.strandChannel("braidSection");
    constexpr float kBand = 0.02f;
    const int bands = static_cast<int>(std::ceil((to - from) / kBand));
    std::vector<std::array<double, 3>> sums(static_cast<std::size_t>(3 * bands), {0.0, 0.0, 0.0});
    for (std::size_t s = 0; s < out.strandCount(); ++s) {
        const int k = sections ? static_cast<int>((*sections)[s]) : -1;
        if (k < 0 || k > 2) continue;
        for (std::size_t i = 0; i < out.strandPointCount(s); ++i) {
            const Vec3f q = out.strandPoints(s)[i];
            const int b = static_cast<int>(std::floor((q.y - from) / kBand));
            if (b < 0 || b >= bands) continue;
            std::array<double, 3>& sum = sums[static_cast<std::size_t>(k * bands + b)];
            sum[0] += q.x, sum[1] += q.z, sum[2] += 1.0;
        }
    }
    double motion = 0.0;
    for (int k = 0; k < 3; ++k) {
        for (int b = 0; b + 1 < bands; ++b) {
            const auto& p = sums[static_cast<std::size_t>(k * bands + b)];
            const auto& q = sums[static_cast<std::size_t>(k * bands + b + 1)];
            if (p[2] < 1.0 || q[2] < 1.0) continue;
            motion += std::hypot(q[0] / q[2] - p[0] / p[2], q[1] / q[2] - p[1] / p[2]);
        }
    }
    return static_cast<float>(motion);
}

TEST(Braid, SmoothnessFadesTheWeaveInAfterTheGatherAndOutBeforeTheTail) {
    // gatherSmoothness: just after the gather the sections lie as one bundle, crossing far less than
    // a plain start's; tailSmoothness: so just before the tail. The weave between is as it was.
    // 0 (the default) is the braid as ever.
    BraidScene plain("three");
    plain.setParam("widthProfile", Ramp::constant(1.0f));
    const StrandsPtr sharp = plain.lg.eval(plain.braid);
    BraidScene smooth("three");
    smooth.setParam("widthProfile", Ramp::constant(1.0f));
    smooth.setParam("gatherSmoothness", 1.0);
    smooth.setParam("tailSmoothness", 1.0);
    const StrandsPtr soft = smooth.lg.eval(smooth.braid);
    // (gather 0.15 and tail 0.12 of a braid 1 high: the weave from about 0.15 to 0.88)
    const float startSharp = sectionMotion(*sharp, 0.16f, 0.24f), startSoft = sectionMotion(*soft, 0.16f, 0.24f);
    const float endSharp = sectionMotion(*sharp, 0.80f, 0.87f), endSoft = sectionMotion(*soft, 0.80f, 0.87f);
    const float middleSharp = sectionMotion(*sharp, 0.45f, 0.6f), middleSoft = sectionMotion(*soft, 0.45f, 0.6f);
    std::printf("  section motion: start %.3f -> %.3f, middle %.3f -> %.3f, end %.3f -> %.3f\n", startSharp, startSoft, middleSharp,
                middleSoft, endSharp, endSoft);
    EXPECT_LT(startSoft, 0.5f * startSharp);
    EXPECT_LT(endSoft, 0.5f * endSharp);
    EXPECT_NEAR(middleSoft, middleSharp, 0.15f * middleSharp);
    // Every braided strand still braided, its root where it was.
    const std::vector<float>* ids = soft->strandChannel("braidId");
    ASSERT_TRUE(ids);
    for (std::size_t s = 0; s < soft->strandCount(); ++s) {
        EXPECT_EQ((*ids)[s] >= 0.0f, (*sharp->strandChannel("braidId"))[s] >= 0.0f) << s;
        EXPECT_EQ(soft->strandPoints(s)[0], sharp->strandPoints(s)[0]) << s;
    }
    // Off 0 the braid changes a little, not at once (no pop as the slider leaves 0): at 0.03 the
    // hair moves a small share of what it moves at 0.5, the farthest point too.
    const auto moved = [&](double smoothness, double* most) {
        BraidScene scene("three");
        scene.setParam("widthProfile", Ramp::constant(1.0f));
        scene.setParam("gatherSmoothness", smoothness);
        scene.setParam("tailSmoothness", smoothness);
        const StrandsPtr out = scene.lg.eval(scene.braid);
        double sum = 0.0;
        std::size_t count = 0;
        *most = 0.0;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            if (out->strandPointCount(s) != sharp->strandPointCount(s)) continue;
            for (std::size_t i = 0; i < out->strandPointCount(s); ++i) {
                const double d = (out->strandPoints(s)[i] - sharp->strandPoints(s)[i]).length();
                sum += d;
                *most = std::max(*most, d);
                ++count;
            }
        }
        return count ? sum / static_cast<double>(count) : 0.0;
    };
    double mostSmall = 0.0, mostHalf = 0.0;
    const double small = moved(0.03, &mostSmall), half = moved(0.5, &mostHalf);
    std::printf("  moved from 0: at 0.03 %.5f (most %.4f), at 0.5 %.5f (most %.4f)\n", small, mostSmall, half, mostHalf);
    ASSERT_GT(half, 0.0);
    EXPECT_LT(small, 0.05 * half);
    EXPECT_LT(mostSmall, 0.1 * mostHalf);
}

// The braid's spread across (x, z) about its axis at height y (+-0.02), over the braided strands.
float braidSpreadAt(const StrandSet& out, float y) {
    const std::vector<float>* ids = out.strandChannel("braidId");
    float most = 0.0f;
    for (std::size_t s = 0; s < out.strandCount(); ++s) {
        if (!ids || (*ids)[s] < 0.0f) continue;
        for (std::size_t i = 0; i < out.strandPointCount(s); ++i) {
            const Vec3f q = out.strandPoints(s)[i];
            if (std::abs(q.y - y) < 0.02f) most = std::max(most, std::hypot(q.x - 0.5f, q.z - 0.5f));
        }
    }
    return most;
}

TEST(Braid, TiesTightenTheBraidAndAreHandedOnAsStrands) {
    // Two ties along a standing braid 1 long: the last where the weave ends (the tail's start),
    // the braid narrower inside each; the ties output a short strand at each, as wide as the braid.
    BraidScene scene("three");
    scene.setParam("widthProfile", Ramp::constant(1.0f));
    scene.setParam("ties", std::int64_t{2});
    scene.setParam("cinch", 0.5);
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    const StrandsPtr ties = valueAs<StrandsPtr>(scene.lg.g.evaluateOutput(scene.braid, 2, ctx));
    ASSERT_TRUE(ties);
    ASSERT_EQ(ties->strandCount(), 2u);
    ASSERT_TRUE(ties->validate());
    const std::vector<float>* tieIds = ties->strandChannel("braidId");
    ASSERT_TRUE(tieIds);
    float lastMiddle = 0.0f;
    for (std::size_t t = 0; t < 2; ++t) {
        EXPECT_FLOAT_EQ((*tieIds)[t], 0.0f);
        const std::size_t n = ties->strandPointCount(t);
        const Vec3f middle = ties->strandPoints(t)[n / 2];
        EXPECT_LT(std::hypot(middle.x - 0.5f, middle.z - 0.5f), 0.02f);  // on the braid's axis
        for (std::size_t i = 0; i < n; ++i) {
            EXPECT_NEAR(ties->widths()[ties->strandBegin(t) + i], 0.25f * 0.5f, 0.02f);  // the braid's width, cinched
        }
        lastMiddle = std::max(lastMiddle, middle.y);
    }
    const float tieHalf = 0.5f * 0.5f * 0.25f;  // tieLength 0.5 widths of 0.25
    EXPECT_NEAR(lastMiddle, (1.0f - 0.12f) - tieHalf, 0.02f);  // ends where the tail starts
    // The braid narrower there than between the ties, and inside each tie the hair held within its
    // bore (half the tie's width round its middle): none pokes out through a bead.
    const StrandsPtr out = scene.lg.eval(scene.braid);
    EXPECT_LT(braidSpreadAt(*out, lastMiddle), 0.75f * braidSpreadAt(*out, lastMiddle - 0.25f));
    scene.setParam("cinch", 0.0);  // (held in all the same)
    const StrandsPtr uncinched = scene.lg.eval(scene.braid);
    const StrandsPtr uncinchedTies = valueAs<StrandsPtr>(scene.lg.g.evaluateOutput(scene.braid, 2, ctx));
    std::size_t inside = 0;
    for (std::size_t t = 0; t < uncinchedTies->strandCount(); ++t) {
        const std::size_t n = uncinchedTies->strandPointCount(t);
        const Vec3f* tie = uncinchedTies->strandPoints(t);
        const float bore = 0.5f * uncinchedTies->widths()[uncinchedTies->strandBegin(t) + n / 2];
        for (std::size_t s = 0; s < uncinched->strandCount(); ++s) {
            if ((*uncinched->strandChannel("braidId"))[s] < 0.0f) continue;
            for (std::size_t i = 0; i < uncinched->strandPointCount(s); ++i) {
                const Vec3f q = uncinched->strandPoints(s)[i];
                if (q.y < tie[1].y || q.y > tie[n - 2].y) continue;  // (the tie's middle part)
                ++inside;
                EXPECT_LT(std::hypot(q.x - tie[n / 2].x, q.z - tie[n / 2].z), bore) << s << " " << i;
            }
        }
    }
    EXPECT_GT(inside, 100u);
    // No ties, none handed on.
    scene.setParam("ties", std::int64_t{0});
    const StrandsPtr none = valueAs<StrandsPtr>(scene.lg.g.evaluateOutput(scene.braid, 2, ctx));
    ASSERT_TRUE(none);
    EXPECT_EQ(none->strandCount(), 0u);
}

TEST(Braid, EndsFanGatherIntoATuftOrAreBound) {
    // The spread at the very tip: a fan's widest, a tuft's gathered, a bound end woven to a point;
    // braidTail rises from 0 in the braid to 1 at the tip (fan, tuft), 0 all along a bound end.
    auto tip = [](const char* end) {
        BraidScene scene("three");
        scene.setParam("end", std::string(end));
        scene.setParam("tail", 0.2);
        const StrandsPtr out = scene.lg.eval(scene.braid);
        const std::vector<float>* ids = out->strandChannel("braidId");
        const std::vector<float>* tail = out->pointChannel("braidTail");
        EXPECT_TRUE(ids && tail) << end;
        float spread = 0.0f, tailTip = 0.0f, tailMid = 1.0f;
        for (std::size_t s = 0; ids && tail && s < out->strandCount(); ++s) {
            if ((*ids)[s] < 0.0f) continue;
            const std::size_t n = out->strandPointCount(s), begin = out->strandBegin(s);
            const Vec3f q = out->strandPoints(s)[n - 1];
            spread = std::max(spread, std::hypot(q.x - 0.5f, q.z - 0.5f));
            tailTip = std::max(tailTip, (*tail)[begin + n - 1]);
            tailMid = std::min(tailMid, (*tail)[begin + n / 2]);
            EXPECT_FLOAT_EQ((*tail)[begin], 0.0f);
        }
        return std::array<float, 3>{spread, tailTip, tailMid};
    };
    const auto fan = tip("fan"), tuft = tip("tuft"), bound = tip("bound");
    EXPECT_GT(fan[0], 1.4f * tuft[0]);
    EXPECT_LT(bound[0], tuft[0]);
    EXPECT_NEAR(fan[1], 1.0f, 1e-3f);
    EXPECT_NEAR(tuft[1], 1.0f, 1e-3f);
    EXPECT_FLOAT_EQ(fan[2], 0.0f);  // half way: in the braid
    EXPECT_FLOAT_EQ(bound[1], 0.0f);
    BraidScene bad("three");
    bad.setParam("end", std::string("frayed"));
    EXPECT_THROW(bad.lg.eval(bad.braid), GraphError);
}

TEST(Braid, BeadsGoOnTheTiesWithAnInstanceNode) {
    // An Instance node on the braided strands, its along input the Braid's ties: one bead a tie,
    // the strands passing through as they were (none added), the ties carried as anchors that place
    // the beads round the braid, as wide as it is there (fitWidth).
    BraidScene scene("three");
    scene.setParam("ties", std::int64_t{3});
    const NodeId beads = scene.lg.add(op::kInstance, scene.braid);
    scene.lg.g.connect(scene.braid, beads, 1, 2);
    ParamSet& p = scene.lg.g.node(beads).params();
    p.set("prototype", std::string("groomlab:bead"));
    p.set("exposure", std::string("both"));
    scene.lg.g.node(beads).params().set("spinRandom", 0.0);
    p.set("probability", 1.0);
    p.set("tMin", 0.0);
    p.set("tMax", 0.0);
    p.set("sizeMode", std::string("fitStrand"));
    p.set("fitWidth", true);
    p.set("aspect", 1.0);
    p.set("scaleRandom", 0.0);
    const StrandsPtr braided = scene.lg.eval(scene.braid);
    const StrandsPtr out = scene.lg.eval(beads);
    ASSERT_EQ(out->strandCount(), braided->strandCount());
    EXPECT_EQ(out->pointCount(), braided->pointCount());
    ASSERT_TRUE(out->instances());
    const InstanceSet& set = *out->instances();
    ASSERT_EQ(set.size(), 3u);
    ASSERT_TRUE(set.anchors);
    EXPECT_EQ(set.anchors->strandCount(), 3u);
    const std::vector<InstanceSet::Placed> placed = set.resolve(*out);
    ASSERT_EQ(placed.size(), 3u);
    for (const InstanceSet::Placed& b : placed) {
        EXPECT_LT(std::hypot(b.origin.x - 0.5f, b.origin.z - 0.5f), 0.02f);  // on the braid's axis
        EXPECT_GT(b.y.y, 0.0f);                                              // along it
        const float across = b.x.length();
        EXPECT_GT(across, 0.25f * (1.0f - 0.35f) * 0.4f);  // the braid's width there (narrowing, cinched)
        EXPECT_LT(across, 0.25f * 1.05f);
        EXPECT_NEAR(b.z.length(), across, 1e-4f);
    }
}

TEST(Braid, NoHairPassesThroughABeadOnACurvingBraid) {
    // A braid curving over (a quarter circle), beads on its ties (rigid, straight): every braided
    // point inside a bead's length lies within its bore, none in its wall.
    std::vector<Vec3f> arc;
    for (int k = 0; k <= 16; ++k) {
        const float a = 1.5707963f * static_cast<float>(k) / 16.0f;
        arc.push_back({0.5f + 0.8f * (1.0f - std::cos(a)), 0.8f * std::sin(a), 0.5f});
    }
    for (const bool bound : {false, true}) {  // (bound: the last near a sealed end, as the beaded preset)
    BraidScene scene("three", arc);
    scene.setParam("ties", std::int64_t{bound ? 3 : 4});
    scene.setParam("tieLength", bound ? 0.5 : 1.0);
    if (bound) {
        scene.setParam("end", std::string("bound"));
        scene.setParam("tieSpacing", 2.0);
        scene.setParam("frequency", 2.5);
        scene.setParam("cinch", 0.3);
    }
    const NodeId beads = scene.lg.add(op::kInstance, scene.braid);
    scene.lg.g.connect(scene.braid, beads, 1, 2);
    ParamSet& p = scene.lg.g.node(beads).params();
    p.set("prototype", std::string("groomlab:bead"));
    p.set("exposure", std::string("both"));
    scene.lg.g.node(beads).params().set("spinRandom", 0.0);
    p.set("probability", 1.0);
    p.set("tMin", 0.0);
    p.set("tMax", 0.0);
    p.set("sizeMode", std::string("fitStrand"));
    p.set("fitWidth", true);
    p.set("aspect", 1.0);
    p.set("scaleRandom", 0.0);
    p.set("spinRandom", 0.0);
    const StrandsPtr out = scene.lg.eval(beads);
    const std::vector<InstanceSet::Placed> placed = out->instances()->resolve(*out);
    ASSERT_EQ(placed.size(), bound ? 2u : 4u);  // (bound: two fit, 2 widths apart on this short braid)
    const std::vector<float>* ids = out->strandChannel("braidId");
    std::size_t inside = 0, through = 0;
    for (const InstanceSet::Placed& b : placed) {
        const Vec3f ax = b.y * (1.0f / b.y.length()), ux = b.x * (1.0f / b.x.length()), uz = b.z * (1.0f / b.z.length());
        const float length = b.y.length(), bore = 0.5f * b.x.length();
        // Along every segment (the hair as drawn between its points), over the bead's whole length:
        // nothing in its wall (from the bore out to the barrel's widest, 0.66 of its width).
        const float wall = 0.66f * b.x.length();
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            if ((*ids)[s] < 0.0f) continue;
            const Vec3f* pts = out->strandPoints(s);
            for (std::size_t i = 1; i < out->strandPointCount(s); ++i) {
                for (int k = 0; k < 8; ++k) {
                    const Vec3f q = pts[i - 1] + (pts[i] - pts[i - 1]) * (static_cast<float>(k) / 8.0f);
                    const Vec3f d = q - b.origin;
                    const float along = d.dot(ax);
                    if (along < 0.0f || along > length) continue;
                    const float r = std::hypot(d.dot(ux), d.dot(uz));
                    if (r > 1.5f * wall) continue;  // (another part of the braid)
                    ++inside;
                    through += r > bore && r < wall ? 1 : 0;
                }
            }
        }
    }
    EXPECT_GT(inside, 200u) << bound;
    EXPECT_EQ(through, 0u) << bound;
    }
}

// ---- Version 2: the sections pressed against each other (separate, inflate) ----

const char* const kBraidStyles[] = {"three", "four", "five", "fishtail", "rope", "cornrow"};

BraidSections sectionsOf(const char* style, float inflate, int version = 2, int perStep = 16) {
    BraidWeaveSettings settings;
    settings.style = style;
    settings.inflate = inflate;
    settings.version = version;
    return braidSections(settings, perStep);
}

// A point's distance to a closed polygon's boundary in the plane, and whether it lies inside.
float distanceToPolygon(const std::array<float, 2>& p, const std::array<float, 2>* poly, std::size_t count, bool* inside = nullptr) {
    float least = 1e30f;
    bool in = false;
    for (std::size_t i = 0; i < count; ++i) {
        const std::array<float, 2>& a = poly[i];
        const std::array<float, 2>& b = poly[(i + 1) % count];
        const float abx = b[0] - a[0], aby = b[1] - a[1], apx = p[0] - a[0], apy = p[1] - a[1];
        const float length2 = abx * abx + aby * aby;
        const float t = length2 > 0.0f ? std::clamp((apx * abx + apy * aby) / length2, 0.0f, 1.0f) : 0.0f;
        least = std::min(least, std::hypot(apx - t * abx, apy - t * aby));
        if ((a[1] > p[1]) != (b[1] > p[1]) && p[0] < abx * (p[1] - a[1]) / aby + a[0]) in = !in;
    }
    if (inside) *inside = in;
    return least;
}

// How a weave's sections lie against each other over the cycle: each section's distance to its
// nearest neighbour's outline (the mean and the widest over every sample and section: 0 where they
// touch), and the share of all outline points that lie on another section's outline (within `tol`).
struct Contact {
    float meanGap = 0.0f, widestGap = 0.0f, share = 0.0f;
};
Contact contactOf(const BraidSections& s, float tol = 0.004f) {
    Contact out;
    const std::size_t around = static_cast<std::size_t>(s.around);
    std::size_t touching = 0, points = 0, count = 0;
    for (std::size_t i = 0; i < s.samples(); ++i) {
        for (int k = 0; k < s.sections; ++k) {
            float nearest = 1e30f;
            for (std::size_t r = 0; r < around; ++r) {
                float least = 1e30f;
                for (int o = 0; o < s.sections; ++o) {
                    if (o != k) least = std::min(least, distanceToPolygon(s.outline(k, i)[r], s.outline(o, i), around));
                }
                touching += least <= tol;
                ++points;
                nearest = std::min(nearest, least);
            }
            out.meanGap += nearest;
            out.widestGap = std::max(out.widestGap, nearest);
            ++count;
        }
    }
    out.meanGap /= static_cast<float>(count);
    out.share = static_cast<float>(touching) / static_cast<float>(points);
    return out;
}

TEST(Braid, SeparateAndInflateCameWithVersionTwo) {
    // ParamSpec::added: the version of the operator that added a param. A node saved before it does
    // nothing with the param, so every panel leaves it out there (param_conditions.h paramInVersion,
    // the spec JSON's "addedIn"; the attributes' listing too).
    const std::unique_ptr<Operator> braid = OperatorRegistry::instance().create("Braid");
    std::size_t found = 0;
    for (const ParamSpec& spec : braid->paramSpecs()) {
        const bool later = spec.name == "separate" || spec.name == "inflate";
        // (tubeFollow came with version 3, issue 148)
        EXPECT_EQ(spec.added, later ? 2 : spec.name == "tubeFollow" ? 3 : 0) << spec.name;
        found += later ? 1 : 0;
    }
    EXPECT_EQ(found, 2u);
    EXPECT_FALSE(paramInVersion(nlohmann::json{{"name", "inflate"}, {"addedIn", 2}}, 1));
    EXPECT_TRUE(paramInVersion(nlohmann::json{{"name", "inflate"}, {"addedIn", 2}}, 2));
    EXPECT_TRUE(paramInVersion(nlohmann::json{{"name", "width"}}, 1));
}

TEST(ParamVersions, ARetiredParamShowsOnOlderNodesAlone) {
    // A param whose job went elsewhere (retiredIn: Jiggle's frequency to stiffness at version 2,
    // Interpolate's take=length to GuideLength at 3, Clump's repelRadius to Repel at 3) is left out
    // of the panels of a node that new, and shown on one saved before, which still uses it
    // (param_conditions.h paramInVersion, the spec JSON's "retiredIn").
    const nlohmann::json frequency{{"name", "frequency"}, {"retiredIn", 2}};
    EXPECT_TRUE(paramInVersion(frequency, 1));
    EXPECT_FALSE(paramInVersion(frequency, 2));
    EXPECT_FALSE(paramInVersion(frequency, 3));
    const nlohmann::json both{{"name", "x"}, {"addedIn", 2}, {"retiredIn", 3}};
    EXPECT_FALSE(paramInVersion(both, 1));
    EXPECT_TRUE(paramInVersion(both, 2));
    EXPECT_FALSE(paramInVersion(both, 3));
    // The catalog says so, for every host's panel.
    std::map<std::string, std::map<std::string, int>> retired;  // type -> param -> retiredIn
    for (const nlohmann::json& s : nlohmann::json::parse(operatorSpecsJson())) {
        for (const nlohmann::json& p : s["params"]) {
            if (p.contains("retiredIn")) retired[s["type"]][p["name"]] = p["retiredIn"].get<int>();
        }
    }
    EXPECT_EQ(retired["Jiggle"]["frequency"], 2);
    EXPECT_EQ(retired["Interpolate"]["take"], 3);
    EXPECT_EQ(retired["Clump"]["repelRadius"], 3);
}

TEST(Braid, AVersionOneNodeBraidsAsBeforeWhateverSeparateAndInflateHold) {
    // Version 2 presses the sections against each other. A node saved before (version 1) braids as
    // it did, to the bit, whatever separate and inflate hold; a new node (version 2) differs.
    for (const char* style : kBraidStyles) {
        BraidScene plain(style);
        plain.lg.g.node(plain.braid).setNodeVersion(1);
        const StrandsPtr was = plain.lg.eval(plain.braid);
        ASSERT_TRUE(was->validate()) << style;
        for (const std::array<double, 2> held : {std::array<double, 2>{0.0, 0.5}, {1.0, 0.0}, {1.0, 1.0}, {0.4, 0.7}}) {
            BraidScene scene(style);
            scene.lg.g.node(scene.braid).setNodeVersion(1);
            scene.setParam("separate", held[0]);
            scene.setParam("inflate", held[1]);
            const StrandsPtr out = scene.lg.eval(scene.braid);
            ASSERT_EQ(out->pointCount(), was->pointCount()) << style;
            EXPECT_EQ(out->contentHash(), was->contentHash()) << style << " separate " << held[0] << " inflate " << held[1];
            std::size_t moved = 0;
            for (std::size_t s = 0; s < out->strandCount(); ++s) moved += strandMoved(*was, *out, s) ? 1 : 0;
            EXPECT_EQ(moved, 0u) << style;
        }
        BraidScene pressed(style);
        EXPECT_EQ(pressed.lg.g.node(pressed.braid).nodeVersion(), 3) << "a new node is the newest";
        const StrandsPtr out = pressed.lg.eval(pressed.braid);
        ASSERT_TRUE(out->validate()) << style;
        ASSERT_EQ(out->strandCount(), was->strandCount()) << style;
        EXPECT_NE(out->contentHash(), was->contentHash()) << style;
        std::size_t moved = 0;
        for (std::size_t s = 0; s < out->strandCount(); ++s) moved += strandMoved(*was, *out, s) ? 1 : 0;
        EXPECT_GT(moved, 100u) << style;
        EXPECT_EQ(*out->strandChannel("braidId"), *was->strandChannel("braidId")) << style;
        // The same strands, of as many points (twice the points a weave step for a four- and a
        // five-strand braid and a rope), in the same sections where version 2 keeps the courses: it
        // plaits a four- and a five-strand braid anew and lets a fishtail's halves take turns.
        const std::string name = style;
        if (name == "four" || name == "five" || name == "rope") {
            EXPECT_GT(out->pointCount(), was->pointCount()) << style;
            EXPECT_LE(out->pointCount(), 2 * was->pointCount()) << style;
        } else {
            EXPECT_EQ(out->pointCount(), was->pointCount()) << style;
        }
        if (name == "three" || name == "rope" || name == "cornrow") {
            EXPECT_EQ(*out->strandChannel("braidSection"), *was->strandChannel("braidSection")) << style;
        }
        // separate 0 on a version 2 node: its sections plain ellipses again (not version 1's points:
        // its hair is laid in the braid's cross-section), another braid than pressed. Version 3
        // always presses: there separate changes nothing.
        BraidScene off(style);
        off.lg.g.node(off.braid).setNodeVersion(2);
        off.setParam("separate", 0.0);
        BraidScene pressedTwo(style);
        pressedTwo.lg.g.node(pressedTwo.braid).setNodeVersion(2);
        EXPECT_NE(off.lg.eval(off.braid)->contentHash(), pressedTwo.lg.eval(pressedTwo.braid)->contentHash()) << style;
        BraidScene ignored(style);
        ignored.setParam("separate", 0.0);
        EXPECT_EQ(ignored.lg.eval(ignored.braid)->contentHash(), out->contentHash()) << style;
    }
}

TEST(Braid, APressedCornrowStaysOnTheScalp) {
    // Pressed, the sections' undersides lie elsewhere than the ellipses': the row is raised to
    // them, so it lies on the scalp, not in it (and with feed, a braid along the scalp).
    for (const bool feed : {false, true}) {
        for (const double inflate : {0.0, 0.5, 1.0}) {
            BraidScene row(feed ? "three" : "cornrow", {{0.2f, 0.01f, 0.5f}, {0.8f, 0.01f, 0.5f}});
            row.setParam("region", 0.12);
            row.setParam("tail", 0.0);
            row.setParam("feed", feed);
            row.setParam("inflate", inflate);
            const StrandsPtr out = row.lg.eval(row.braid);
            const std::vector<float>* ids = out->strandChannel("braidId");
            const std::vector<float>* woven = out->pointChannel("braidWoven");
            std::size_t checked = 0;
            float lowest = 1e9f;
            for (std::size_t s = 0; s < out->strandCount(); ++s) {
                if ((*ids)[s] < 0.0f) continue;
                for (std::size_t i = 0; i < out->strandPointCount(s); ++i) {
                    if ((*woven)[out->strandBegin(s) + i] < 1.0f) continue;
                    lowest = std::min(lowest, out->strandPoints(s)[i].y);
                    ++checked;
                }
            }
            EXPECT_GT(checked, 200u) << feed;
            EXPECT_GT(lowest, -2e-3f) << feed << " inflate " << inflate;
            EXPECT_LT(lowest, 0.03f) << feed << " inflate " << inflate;
        }
    }
}

// A braid's section tubes as triangles, for telling whether a point lies inside one: a ray cast
// from the point square to the braid (along `aside`; the braid runs along y) crosses a tube's wall
// an odd number of times from inside it.
struct TubeWalls {
    struct Triangle {
        Vec3f a, b, c;
    };
    std::vector<std::vector<Triangle>> ofTube;       // each tube's triangles
    std::vector<std::vector<std::size_t>> firstOfRing;  // each tube's first triangle per ring of quads
    std::vector<std::vector<std::array<float, 2>>> spanOfRing;  // the y each ring of quads spans

    explicit TubeWalls(const BraidTubes& tubes) {
        const std::size_t around = static_cast<std::size_t>(tubes.around);
        ofTube.resize(tubes.tubes.size());
        firstOfRing.resize(tubes.tubes.size());
        spanOfRing.resize(tubes.tubes.size());
        for (std::size_t t = 0; t < tubes.tubes.size(); ++t) {
            const BraidTubes::Tube& tube = tubes.tubes[t];
            const std::size_t rings = tube.centers.size();
            for (std::size_t j = 0; j + 1 < rings; ++j) {
                firstOfRing[t].push_back(ofTube[t].size());
                std::array<float, 2> span{1e30f, -1e30f};
                for (std::size_t k = 0; k < around; ++k) {
                    const std::array<std::uint32_t, 4>& q = tubes.quads[tube.firstQuad + j * around + k];
                    const Vec3f p0 = tubes.points[q[0]], p1 = tubes.points[q[1]], p2 = tubes.points[q[2]], p3 = tubes.points[q[3]];
                    ofTube[t].push_back({p0, p1, p2});
                    ofTube[t].push_back({p0, p2, p3});
                    for (const Vec3f& p : {p0, p1, p2, p3}) span = {std::min(span[0], p.y), std::max(span[1], p.y)};
                }
                spanOfRing[t].push_back(span);
            }
            firstOfRing[t].push_back(ofTube[t].size());
        }
    }
    static float distanceTo(const Triangle& t, const Vec3f& p) {  // (Ericson's closest point on a triangle)
        const Vec3f ab = t.b - t.a, ac = t.c - t.a, ap = p - t.a;
        const float d1 = ab.dot(ap), d2 = ac.dot(ap);
        if (d1 <= 0.0f && d2 <= 0.0f) return ap.length();
        const Vec3f bp = p - t.b;
        const float d3 = ab.dot(bp), d4 = ac.dot(bp);
        if (d3 >= 0.0f && d4 <= d3) return bp.length();
        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return (ap - ab * (d1 / (d1 - d3))).length();
        const Vec3f cp = p - t.c;
        const float d5 = ab.dot(cp), d6 = ac.dot(cp);
        if (d6 >= 0.0f && d5 <= d6) return cp.length();
        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return (ap - ac * (d2 / (d2 - d6))).length();
        const float va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) return (bp - (t.c - t.b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)))).length();
        const float denom = 1.0f / (va + vb + vc);
        return (ap - ab * (vb * denom) - ac * (vc * denom)).length();
    }
    // How deep `p` lies inside tube `t` (its distance to the tube's wall), 0 outside it. (Two rays,
    // and inside only when both say so: one that grazes an edge may count it twice or not at all.)
    float depthIn(std::size_t t, const Vec3f& p) const {
        const Vec3f asides[2] = {Vec3f{0.9285f, 0.0f, 0.3714f}, Vec3f{-0.3162f, 0.0f, 0.9487f}};
        std::size_t crossings[2] = {0, 0};
        float nearest = 1e30f;
        for (std::size_t j = 0; j + 1 < firstOfRing[t].size(); ++j) {
            if (p.y < spanOfRing[t][j][0] || p.y > spanOfRing[t][j][1]) continue;
            for (std::size_t i = firstOfRing[t][j]; i < firstOfRing[t][j + 1]; ++i) {
                const Triangle& tri = ofTube[t][i];
                nearest = std::min(nearest, distanceTo(tri, p));
                for (std::size_t ray = 0; ray < 2; ++ray) {  // (Moller and Trumbore)
                    const Vec3f& aside = asides[ray];
                    const Vec3f e1 = tri.b - tri.a, e2 = tri.c - tri.a, h = aside.cross(e2);
                    const float det = e1.dot(h);
                    if (std::abs(det) < 1e-12f) continue;
                    const Vec3f s = p - tri.a;
                    const float u = s.dot(h) / det;
                    if (u < 0.0f || u >= 1.0f) continue;
                    const Vec3f q = s.cross(e1);
                    const float v = aside.dot(q) / det;
                    if (v < 0.0f || u + v >= 1.0f) continue;
                    crossings[ray] += e2.dot(q) / det > 0.0f;
                }
            }
        }
        return crossings[0] % 2 == 1 && crossings[1] % 2 == 1 ? nearest : 0.0f;
    }
    // How far `p` lies from tube `t`'s wall, inside or out (among the rings of quads it lies beside).
    float nearest(std::size_t t, const Vec3f& p) const {
        float least = 1e30f;
        for (std::size_t j = 0; j + 1 < firstOfRing[t].size(); ++j) {
            if (p.y < spanOfRing[t][j][0] || p.y > spanOfRing[t][j][1]) continue;
            for (std::size_t i = firstOfRing[t][j]; i < firstOfRing[t][j + 1]; ++i) least = std::min(least, distanceTo(ofTube[t][i], p));
        }
        return least;
    }
};

// The deepest any point of a tube's wall lies inside another tube of its braid (the tubes' ends left
// out: open, a ray may leave through them; every other ring and point round it).
float deepestInAnother(const BraidTubes& tubes, const TubeWalls& walls) {
    float most = 0.0f;
    const std::size_t around = static_cast<std::size_t>(tubes.around);
    for (std::size_t a = 0; a < tubes.tubes.size(); ++a) {
        const BraidTubes::Tube& tube = tubes.tubes[a];
        const std::size_t rings = tube.centers.size();
        // (a fishtail's twelve long tubes: every fifth ring)
        for (std::size_t j = 2; j + 3 < rings; j += tubes.tubes.size() > 8 ? 5 : 2) {
            for (std::size_t k = 0; k < around; k += 2) {
                // (a point of the wall between two rings: a ray from a ring's own point runs along
                // the other tubes' rings there)
                const std::size_t at = tube.firstPoint + j * around + k;
                const Vec3f p = tubes.points[at] * 0.63f + tubes.points[at + around] * 0.37f;
                for (std::size_t b = 0; b < tubes.tubes.size(); ++b) {
                    if (b != a && tubes.tubes[b].path == tube.path) most = std::max(most, walls.depthIn(b, p));
                }
            }
        }
    }
    return most;
}

// A braid's tubes ring by ring: how far a ring leans off square to its section's course (degrees,
// the most), each tube's smallest and largest ring area against its mean (the least and most over
// the tubes), and the mean radius of a disc of a ring's area.
struct RingStats {
    float lean = 0.0f, least = 1.0f, most = 1.0f, radius = 0.0f;
};
RingStats ringsOf(const BraidTubes& tubes) {
    RingStats out;
    const std::size_t around = static_cast<std::size_t>(tubes.around);
    double radii = 0.0;
    std::size_t counted = 0;
    for (const BraidTubes::Tube& tube : tubes.tubes) {
        const std::size_t rings = tube.centers.size();
        std::vector<float> areas;
        for (std::size_t j = 2; j + 2 < rings; ++j) {
            const Vec3f c = tube.centers[j];
            Vec3f normal;
            for (std::size_t k = 0; k < around; ++k) {
                normal += (tubes.points[tube.firstPoint + j * around + k] - c).cross(tubes.points[tube.firstPoint + j * around + (k + 1) % around] - c);
            }
            const float area = 0.5f * normal.length();
            areas.push_back(area);
            const Vec3f course = (tube.centers[j + 1] - tube.centers[j - 1]).normalized();
            const float cosine = std::min(std::abs(normal.normalized().dot(course)), 1.0f);
            out.lean = std::max(out.lean, std::acos(cosine) * 57.29578f);
            radii += std::sqrt(area / 3.14159265f);
            ++counted;
        }
        if (areas.empty()) continue;
        double mean = 0.0;
        for (const float a : areas) mean += a;
        mean /= static_cast<double>(areas.size());
        out.least = std::min(out.least, static_cast<float>(*std::min_element(areas.begin(), areas.end()) / mean));
        out.most = std::max(out.most, static_cast<float>(*std::max_element(areas.begin(), areas.end()) / mean));
    }
    out.radius = counted ? static_cast<float>(radii / static_cast<double>(counted)) : 0.0f;
    return out;
}

TEST(Braid, PressedSectionsAreTubesAlongTheirOwnCourses) {
    // A version 2 node's sections as tubes (braid_tubes.h, read off the node's own stations): each
    // swept along its own course, its rings square to it. In 3D: no tube's wall lies inside another
    // tube of its braid (as plain ellipses, version 1, they pass a tenth of the braid's width
    // through each other), a tube's ring holds about the same area all along (the same hair), the
    // hair of a section lies in its tube and in no other, and `inflate` makes the tubes fatter. (The
    // tubes as fine meshes: 48 points a ring, 16 rings a weave step; flat quads cut a tube's
    // corners, by less the finer the mesh.)
    const float width = 0.25f;
    for (const char* style : kBraidStyles) {
        const std::string name = style;
        float radius[3] = {0.0f, 0.0f, 0.0f};
        std::size_t at = 0;
        for (const float inflate : {0.0f, 0.5f, 1.0f}) {
            BraidScene scene(style);
            scene.setParam("widthProfile", Ramp::constant(1.0f));
            scene.setParam("tail", 0.2);
            scene.setParam("inflate", static_cast<double>(inflate));
            EvalContext ctx;
            ctx.externals = &scene.lg.ext;
            BraidTubeDetail detail;
            detail.around = 48;
            detail.perStep = 16.0f;
            const BraidTubes tubes = braidTubes(scene.lg.g, scene.braid, ctx, detail);
            ASSERT_TRUE(tubes.pressed) << style;
            ASSERT_EQ(tubes.around, 48);
            ASSERT_EQ(tubes.tubes.size(), static_cast<std::size_t>(sectionsOf(style, 0.5f).sections)) << style;
            const TubeWalls walls(tubes);
            const float through = deepestInAnother(tubes, walls) / width;
            const RingStats rings = ringsOf(tubes);
            radius[at++] = rings.radius / width;
            EXPECT_LE(through, 0.01f) << style << " inflate " << inflate;
            // (a fishtail's thin fast strips are pressed in the braid's cross-section, pressAcross: its rings lie in that plane)
            if (name != "fishtail") EXPECT_LE(rings.lean, 5.0f) << style << " inflate " << inflate << ": rings square to their courses";
            float outOfOwn = 0.0f, inAnother = 0.0f, sharpest = 0.0f;
            std::size_t checked = 0;
            if (inflate == 0.5f) {
                const StrandsPtr hair = scene.lg.eval(scene.braid);
                const std::vector<float>* ids = hair->strandChannel("braidId");
                const std::vector<float>* section = hair->strandChannel("braidSection");
                const std::vector<float>* woven = hair->pointChannel("braidWoven");
                const std::vector<float>* tail = hair->pointChannel("braidTail");
                for (std::size_t s = 0; s < hair->strandCount(); s += 3) {
                    if ((*ids)[s] < 0.0f) continue;
                    const std::size_t own = static_cast<std::size_t>((*section)[s]);
                    const Vec3f* points = hair->strandPoints(s);
                    for (std::size_t i = 1; i + 1 < hair->strandPointCount(s); ++i) {
                        const std::size_t point = hair->strandBegin(s) + i;
                        if ((*woven)[point] < 1.0f || (*tail)[point] > 0.0f || (*woven)[point - 1] < 1.0f || (*woven)[point + 1] < 1.0f) continue;
                        const Vec3f p = points[i];
                        const float turn = std::acos(std::clamp((p - points[i - 1]).normalized().dot((points[i + 1] - p).normalized()), -1.0f, 1.0f));
                        sharpest = std::max(sharpest, turn * 57.29578f);
                        if (p.y < 0.22f || p.y > 0.73f) continue;  // (within the tubes: they run from 0.15 to 0.8 of the path)
                        ++checked;
                        if (walls.depthIn(own, p) == 0.0f) outOfOwn = std::max(outOfOwn, walls.nearest(own, p) / width);
                        for (std::size_t t = 0; t < tubes.tubes.size(); ++t) {
                            if (t != own) inAnother = std::max(inAnother, walls.depthIn(t, p) / width);
                        }
                    }
                }
                EXPECT_GT(checked, 1000u) << style;
                EXPECT_LE(outOfOwn, 0.01f) << style << ": hair out of its section's tube";
                EXPECT_LE(inAnother, 0.01f) << style << ": hair in another section's tube";
            }
            std::printf("  %-8s inflate %.1f: tubes deepest in another %.4f of the braid's width; rings lean %.1f deg, area %.2f..%.2f of a tube's mean, "
                        "mean radius %.4f; hair out of its tube %.4f, in another %.4f, sharpest turn %.1f deg\n",
                        style, inflate, through, rings.lean, rings.least, rings.most, rings.radius / width, outOfOwn, inAnother, sharpest);
            // The same hair all along: a tube's ring area within a band of its mean (wider the fatter
            // the sections are made: where three lie side by side there is less room than where two do).
            if (name != "fishtail") {
                EXPECT_GT(rings.least, inflate == 0.0f ? 0.9f : inflate == 0.5f ? 0.7f : 0.5f) << style << " inflate " << inflate;
                EXPECT_LT(rings.most, inflate == 0.0f ? 1.05f : inflate == 0.5f ? 1.15f : 1.3f) << style << " inflate " << inflate;
            }
        }
        // Fatter with inflate, by an amount one sees.
        EXPECT_GT(radius[1], 1.04f * radius[0]) << style;
        EXPECT_GT(radius[2], 1.02f * radius[1]) << style;
    }
    // Asked of a node that is not a Braid: an error; of a bypassed one: nothing.
    BraidScene scene("three");
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    EXPECT_THROW(braidTubes(scene.lg.g, scene.lg.scatter, ctx), GraphError);
    EXPECT_EQ(braidTubesAround(scene.lg.g.node(scene.braid)), BraidTubeDetail::kPressedAround);
    scene.lg.g.node(scene.braid).setNodeVersion(1);
    EXPECT_EQ(braidTubesAround(scene.lg.g.node(scene.braid)), BraidTubeDetail::kAround);
    scene.lg.g.setBypass(scene.braid, true);
    EXPECT_TRUE(braidTubes(scene.lg.g, scene.braid, ctx).tubes.empty());
}

TEST(Braid, APressedBraidIsAsWideAndDeepAsVersionOnes) {
    // The tubes are solved at the reach the weave has with plain sections: `inflate` makes the
    // sections fat for their spacing, not the braid wider or deeper. And separate 0 leaves the
    // sections plain: they pass through each other as version 1's do.
    for (const char* style : kBraidStyles) {
        float reach[3][2];
        std::size_t at = 0;
        for (const int version : {1, 2, 2}) {
            BraidScene scene(style);
            scene.lg.g.node(scene.braid).setNodeVersion(version);
            scene.setParam("widthProfile", Ramp::constant(1.0f));
            scene.setParam("inflate", at == 2 ? 1.0 : 0.5);
            const StrandsPtr hair = scene.lg.eval(scene.braid);
            const std::vector<float>* woven = hair->pointChannel("braidWoven");
            Vec3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            for (std::size_t p = 0; p < hair->positions().size(); ++p) {
                const Vec3f& q = hair->positions()[p];
                if ((*woven)[p] < 1.0f || q.y < 0.3f || q.y > 0.7f) continue;
                lo = minPerAxis(lo, q), hi = maxPerAxis(hi, q);
            }
            reach[at][0] = hi.x - lo.x, reach[at][1] = hi.z - lo.z;
            ++at;
        }
        std::printf("  %-8s reach side to side, in depth: version 1 %.4f %.4f; pressed %.4f %.4f; inflate 1 %.4f %.4f\n", style, reach[0][0],
                    reach[0][1], reach[1][0], reach[1][1], reach[2][0], reach[2][1]);
        for (std::size_t k = 1; k < 3; ++k) {
            EXPECT_NEAR(reach[k][0], reach[0][0], 0.06f * reach[0][0]) << style;
            // (a fishtail's bundle of strips is pressed flatter than its plain strips pile up)
            EXPECT_NEAR(reach[k][1], reach[0][1], (std::string(style) == "fishtail" ? 0.25f : 0.10f) * reach[0][1]) << style;
        }
    }
    BraidScene scene("three");
    scene.lg.g.node(scene.braid).setNodeVersion(2);  // (separate: version 2's; 3 always presses)
    scene.setParam("widthProfile", Ramp::constant(1.0f));
    scene.setParam("separate", 0.0);
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    BraidTubeDetail detail;
    detail.around = 48;
    detail.perStep = 16.0f;
    const BraidTubes plain = braidTubes(scene.lg.g, scene.braid, ctx, detail);
    EXPECT_GT(deepestInAnother(plain, TubeWalls(plain)) / 0.25f, 0.08f);
    std::printf("  separate 0: rings lean %.1f deg\n", ringsOf(plain).lean);
    scene.setParam("separate", 0.5);
    const BraidTubes half = braidTubes(scene.lg.g, scene.braid, ctx, detail);
    const float between = deepestInAnother(half, TubeWalls(half)) / 0.25f;
    EXPECT_GT(between, 0.01f);
    EXPECT_LT(between, deepestInAnother(plain, TubeWalls(plain)) / 0.25f);
}

TEST(Braid, ACurvingTaperingFedBraidsPressedTubesKeepApartToo) {
    // The same along curving paths, with a taper, two braids, fed and not: the tubes are the
    // weave's, laid by each station's own frame and width.
    for (const bool feed : {false, true}) {
        BraidScene scene("three", {{0.3f, 0.0f, 0.5f}, {0.32f, 0.4f, 0.5f}, {0.5f, 0.8f, 0.55f}, {0.8f, 1.0f, 0.6f}});
        scene.addPath({{0.7f, 0.0f, 0.3f}, {0.72f, 0.5f, 0.32f}, {0.6f, 0.9f, 0.2f}});
        scene.setParam("feed", feed);
        scene.setParam("region", 0.2);
        EvalContext ctx;
        ctx.externals = &scene.lg.ext;
        BraidTubeDetail detail;
        detail.around = 32;
        detail.perStep = 12.0f;
        const BraidTubes tubes = braidTubes(scene.lg.g, scene.braid, ctx, detail);
        ASSERT_EQ(tubes.tubes.size(), 6u);
        const float through = deepestInAnother(tubes, TubeWalls(tubes));
        float width = 0.0f;  // (about a section's own width, at its widest)
        for (const BraidTubes::Tube& tube : tubes.tubes) {
            for (const Vec3f& across : tube.across) width = std::max(width, 2.0f * across.length());
        }
        std::printf("  curving, %s: tubes deepest in another %.4f of a section's width\n", feed ? "fed" : "not fed", through / width);
        // (a taper and a feed stretch the weave's steps: the tubes worked out for its own tilt lie a
        // little in each other, a tenth of a section's width or so, where plain ones lie half of it)
        EXPECT_LE(through, (feed ? 0.18f : 0.12f) * width) << (feed ? "fed" : "not fed");
    }
}

TEST(Braid, UpgradeTurnsAVersionOneNodeIntoVersionTwo) {
    // A graph saved before version 2 keeps its Braid at version 1 (separate off, as it loads) until
    // the node is upgraded: then it presses its sections (separate takes its new default, a value
    // the user set stays), and is not outdated. Saving and loading keep the version.
    const std::string saved = R"({"nodes": [{"name": "old", "type": "Braid", "version": 1, "params": {"style": "five"}},
                                            {"name": "set", "type": "Braid", "version": 1, "params": {"separate": 0.25}},
                                            {"name": "new", "type": "Braid", "params": {}}], "output": "old"})";
    GraphDocument doc = loadGraphJson(saved);
    auto separateOf = [](const GraphDocument& d, const char* name) { return d.graph.node(d.node(name)).params().getDouble("separate"); };
    EXPECT_EQ(doc.graph.node(doc.node("old")).nodeVersion(), 1);
    EXPECT_EQ(doc.graph.node(doc.node("new")).nodeVersion(), 3) << "none stored: the newest";
    EXPECT_EQ(separateOf(doc, "old"), 0.0);
    EXPECT_EQ(separateOf(doc, "set"), 0.25);
    EXPECT_EQ(separateOf(doc, "new"), 1.0);
    const nlohmann::json written = nlohmann::json::parse(saveGraphJson(doc));
    for (const nlohmann::json& n : written["nodes"]) {
        EXPECT_EQ(n["version"].get<int>(), n["name"] == "new" ? 3 : 1) << n["name"];
        EXPECT_TRUE(n["params"].contains("inflate")) << n["name"];
    }
    GraphDocument again = loadGraphJson(written.dump());
    EXPECT_EQ(again.graph.node(again.node("old")).nodeVersion(), 1);
    EXPECT_EQ(separateOf(again, "old"), 0.0);

    GraphEdit edit(saved);
    const nlohmann::json spec = nlohmann::json::parse(edit.nodeSpecJson("old"));
    EXPECT_EQ(spec["version"].get<int>(), 3);
    EXPECT_EQ(spec["nodeVersion"].get<int>(), 1);
    EXPECT_TRUE(spec["outdated"].get<bool>());
    EXPECT_FALSE(nlohmann::json::parse(edit.nodeSpecJson("new"))["outdated"].get<bool>());
    edit.completeParams();
    EXPECT_TRUE(edit.upgradeNode("old"));
    EXPECT_TRUE(edit.upgradeNode("set"));
    EXPECT_FALSE(edit.upgradeNode("old"));
    EXPECT_FALSE(edit.upgradeNode("new"));
    EXPECT_EQ(edit.nodeVersion("old"), 3);
    EXPECT_FALSE(nlohmann::json::parse(edit.nodeSpecJson("old"))["outdated"].get<bool>());
    GraphDocument upgraded = loadGraphJson(edit.toJson());
    EXPECT_EQ(upgraded.graph.node(upgraded.node("old")).nodeVersion(), 3);
    EXPECT_EQ(separateOf(upgraded, "old"), 1.0);
    EXPECT_EQ(separateOf(upgraded, "set"), 0.25);

    // On hair: the loaded version 1 node braids as a node set to version 1 does, the upgraded one
    // as a new node.
    auto braided = [](const std::string& graph, const char* name) {
        BraidScene scene("three");
        GraphDocument d = loadGraphJson(graph);
        const Operator& from = d.graph.node(d.node(name));
        Operator& to = scene.lg.g.node(scene.braid);
        to.setNodeVersion(from.nodeVersion());
        to.params().set("style", from.params().getString("style"));
        to.params().set("separate", from.params().getDouble("separate"));
        return scene.lg.eval(scene.braid)->contentHash();
    };
    BraidScene one("five"), two("five");
    one.lg.g.node(one.braid).setNodeVersion(1);
    EXPECT_EQ(braided(saved, "old"), one.lg.eval(one.braid)->contentHash());
    EXPECT_EQ(braided(edit.toJson(), "old"), two.lg.eval(two.braid)->contentHash());
    EXPECT_NE(braided(saved, "old"), braided(edit.toJson(), "old"));
}

TEST(Braid, AFreeEndLeavesTheSectionsForOneBundleAlongThePath) {
    // end free: past the weave the sections let go over `release` braid widths (the weave flattens
    // out), and from there the hair runs along the path as one round bundle, each strand at its
    // own place in it: no weave left, no shape of the Braid's own. braidTail is 0 in the weave,
    // rises over the release and is 1 in the free tail. Every style, version 1 and 2, fed too.
    const float width = 0.25f;
    struct Case {
        const char* style;
        int version;
        bool feed;
    };
    std::vector<Case> cases;
    for (const char* style : kBraidStyles) {
        cases.push_back({style, 2, false});
        cases.push_back({style, 1, false});
    }
    cases.push_back({"three", 2, true});
    for (const Case& c : cases) {
        BraidScene scene(c.style);
        scene.lg.g.node(scene.braid).setNodeVersion(c.version);
        scene.setParam("widthProfile", Ramp::constant(1.0f));
        scene.setParam("end", std::string("free"));
        scene.setParam("tail", 0.6);     // the weave ends at y = 0.4 of the path
        scene.setParam("release", 1.4);  // let go over 1.4 braid widths: to y = 0.75
        if (c.feed) scene.setParam("feed", true);
        const StrandsPtr hair = scene.lg.eval(scene.braid);
        const std::string what = std::string(c.style) + " version " + std::to_string(c.version) + (c.feed ? " fed" : "");
        const std::vector<float>* ids = hair->strandChannel("braidId");
        const std::vector<float>* tail = hair->pointChannel("braidTail");
        ASSERT_TRUE(ids && tail) << what;
        const BraidSections sections = sectionsOf(c.style, 0.5f, c.version);
        const float bundle = width * std::sqrt(static_cast<float>(sections.sections) * sections.halfWidth * sections.halfThick);
        float farthest = 0.0f, nearest = 1e30f, wander = 0.0f, inWeave = 0.0f, acrossRelease = 0.0f;
        std::vector<float> radii;
        std::size_t freePoints = 0;
        for (std::size_t s = 0; s < hair->strandCount(); ++s) {
            if ((*ids)[s] < 0.0f) continue;
            const Vec3f* points = hair->strandPoints(s);
            const std::size_t n = hair->strandPointCount(s), begin = hair->strandBegin(s);
            Vec3f first;
            bool any = false;
            for (std::size_t i = 0; i < n; ++i) {
                const float t = (*tail)[begin + i];
                if (i > 0) EXPECT_GE(t, (*tail)[begin + i - 1]) << what << ": braidTail never falls along a strand";
                if (points[i].y < 0.33f) EXPECT_EQ(t, 0.0f) << what << ": 0 in the weave";  // (a ring leans along the braid by up to its radius)
                if (points[i].y > 0.76f) EXPECT_EQ(t, 1.0f) << what << ": 1 in the free tail";
                if (i > 0 && i + 1 < n) {
                    const float turn = std::acos(std::clamp((points[i] - points[i - 1]).normalized().dot((points[i + 1] - points[i]).normalized()), -1.0f, 1.0f)) * 57.29578f;
                    if (t == 0.0f && points[i].y > 0.22f) inWeave = std::max(inWeave, turn);
                    else if (t > 0.0f) acrossRelease = std::max(acrossRelease, turn);
                }
                if (t < 1.0f) continue;
                // In the free tail: within the bundle of the path (x 0.5, z 0.5), at one place all along.
                const Vec3f off{points[i].x - 0.5f, 0.0f, points[i].z - 0.5f};
                farthest = std::max(farthest, off.length());
                nearest = std::min(nearest, off.length());
                radii.push_back(off.length());
                if (any) wander = std::max(wander, (off - first).length());
                first = any ? first : off;
                any = true;
                ++freePoints;
            }
        }
        ASSERT_GT(freePoints, 500u) << what;
        std::sort(radii.begin(), radii.end());
        const float median = radii[radii.size() / 2];
        std::printf("  %-8s v%d%s: free tail within %.3f of the path (bundle %.3f), nearest %.3f, median %.3f; a strand wanders %.5f; "
                    "sharpest turn in the weave %.1f deg, across the release and tail %.1f\n",
                    c.style, c.version, c.feed ? " fed" : "", farthest, bundle, nearest, median, wander, inWeave, acrossRelease);
        EXPECT_LE(farthest, 1.02f * bundle + 1e-4f) << what << ": inside the one bundle";
        EXPECT_LT(nearest, 0.35f * bundle) << what << ": no hole down its middle";
        EXPECT_GT(median, 0.35f * bundle) << what;
        EXPECT_LT(median, 0.85f * bundle) << what << ": one body, filled";
        EXPECT_LT(wander, 2e-3f * width) << what << ": no weave left";
        // Letting go bends the hair about as the weave does: a few degrees more where the weave is
        // gentle (a version 1 three-strand: 12 degrees a point in the weave, 18 letting go; a rope:
        // 20 and 31), less where it is not (four, five, a fishtail, a fed braid).
        EXPECT_LE(acrossRelease, std::max(inWeave + 14.0f, 26.0f)) << what;
    }
    // No tail: nothing let go. No release: the weave stops at once (as under a hair tie). A long
    // one ends with the path.
    for (const double release : {0.0, 8.0}) {
        BraidScene scene("three");
        scene.setParam("end", std::string("free"));
        scene.setParam("tail", 0.5);
        scene.setParam("release", release);
        const StrandsPtr hair = scene.lg.eval(scene.braid);
        const std::vector<float>* tail = hair->pointChannel("braidTail");
        ASSERT_TRUE(tail);
        float between = 0.0f, most = 0.0f;
        for (std::size_t i = 0; i < tail->size(); ++i) {
            ASSERT_TRUE(std::isfinite(hair->positions()[i].x + hair->positions()[i].y + hair->positions()[i].z));
            most = std::max(most, (*tail)[i]);
            if ((*tail)[i] > 0.0f && (*tail)[i] < 1.0f) between += 1.0f;
        }
        if (release == 0.0) EXPECT_EQ(between, 0.0f) << "at once: in the weave or free";
        else EXPECT_GT(between, 100.0f) << "letting go all the way to the path's end";
        EXPECT_GT(most, 0.9f);
    }
    BraidScene none("three");
    none.setParam("end", std::string("free"));
    none.setParam("tail", 0.0);
    const StrandsPtr whole = none.lg.eval(none.braid);
    for (const float t : *whole->pointChannel("braidTail")) ASSERT_EQ(t, 0.0f);
}

TEST(Braid, ReleaseIsTheFreeEndsAloneAndAClumpByBraidTailStylesTheTailAlone) {
    // The other ends are as they were whatever `release` holds.
    for (const char* end : {"fan", "tuft", "bound"}) {
        BraidScene a("three"), b("three");
        for (BraidScene* scene : {&a, &b}) {
            scene->setParam("end", std::string(end));
            scene->setParam("tail", 0.3);
        }
        b.setParam("release", 5.0);
        const StrandsPtr one = a.lg.eval(a.braid), other = b.lg.eval(b.braid);
        ASSERT_EQ(one->positions().size(), other->positions().size()) << end;
        EXPECT_EQ(std::memcmp(one->positions().data(), other->positions().data(), one->positions().size() * sizeof(Vec3f)), 0) << end;
    }
    // A Clump after the Braid, its strength mapped by $braidTail (per point): the weave stays as it
    // was, the free tail gathers into clumps.
    BraidScene scene("three");
    scene.setParam("end", std::string("free"));
    scene.setParam("tail", 0.5);
    scene.setParam("release", 1.0);
    const NodeId clump = scene.lg.add(op::kClump, scene.braid);
    MapRef map;
    map.source = MapRef::Source::Expression;
    map.name = "$braidTail * 0.9";
    scene.lg.g.node(clump).params().set("strength", map);
    scene.lg.g.node(clump).params().set("clumpBy", std::string("count"));
    scene.lg.g.node(clump).params().set("count", std::int64_t{40});
    const StrandsPtr braided = scene.lg.eval(scene.braid);
    const StrandsPtr clumped = scene.lg.eval(clump);
    const std::vector<float>* tail = braided->pointChannel("braidTail");
    ASSERT_TRUE(tail);
    ASSERT_EQ(braided->positions().size(), clumped->positions().size());
    float weave = 0.0f, ends = 0.0f;
    for (std::size_t i = 0; i < tail->size(); ++i) {
        const float moved = (clumped->positions()[i] - braided->positions()[i]).length();
        if ((*tail)[i] == 0.0f) weave = std::max(weave, moved);
        if ((*tail)[i] == 1.0f) ends = std::max(ends, moved);
    }
    std::printf("  a Clump by $braidTail: a weave point moves at most %.6f, a tail point up to %.4f\n", weave, ends);
    EXPECT_LT(weave, 1e-5f);
    EXPECT_GT(ends, 0.01f);
    // Show Tubes: the section tubes run to the end of the release (y 0.75) and close onto the path
    // there; another release, other tubes.
    EvalContext ctx;
    ctx.externals = &scene.lg.ext;
    BraidTubeDetail detail;
    const BraidTubes tubes = braidTubes(scene.lg.g, scene.braid, ctx, detail);
    ASSERT_FALSE(tubes.tubes.empty());
    EXPECT_NEAR(tubes.tubes.front().at.back(), 0.75f, 1e-3f);
    const BraidTubes::Tube& tube = tubes.tubes.front();
    const std::size_t last = tube.firstPoint + (tube.centers.size() - 1) * static_cast<std::size_t>(tubes.around);
    for (int k = 0; k < tubes.around; ++k) {
        EXPECT_LT((tubes.points[last + static_cast<std::size_t>(k)] - Vec3f{0.5f, tubes.points[last].y, 0.5f}).length(), 1e-3f) << "closed onto the path";
    }
    scene.setParam("release", 0.4);
    const BraidTubes shorter = braidTubes(scene.lg.g, scene.braid, ctx, detail);
    EXPECT_NEAR(shorter.tubes.front().at.back(), 0.6f, 1e-3f);
}

TEST(Braid, BraidTailMasksANodeAfterItToTheEnds) {
    // A Curl after the Braid, its radius mapped by $braidTail (per point): the braid stays as it
    // was, the tail curls.
    BraidScene scene("three");
    scene.setParam("end", std::string("tuft"));
    scene.setParam("tail", 0.3);
    const NodeId curl = scene.lg.add(op::kCurl, scene.braid);
    MapRef map;
    map.source = MapRef::Source::Expression;
    map.name = "$braidTail * 0.05";
    scene.lg.g.node(curl).params().set("radius", map);
    const StrandsPtr braided = scene.lg.eval(scene.braid);
    const StrandsPtr curled = scene.lg.eval(curl);
    const std::vector<float>* ids = braided->strandChannel("braidId");
    ASSERT_TRUE(ids);
    float body = 0.0f, ends = 0.0f;
    for (std::size_t s = 0; s < braided->strandCount(); ++s) {
        if ((*ids)[s] < 0.0f) continue;
        const std::size_t n = braided->strandPointCount(s), m = curled->strandPointCount(s);
        // Half way up and at the tip, by the share along each.
        const Vec3f a = braided->strandPoints(s)[n / 2], b = curled->strandPoints(s)[m / 2];
        const Vec3f c = braided->strandPoints(s)[n - 1], d = curled->strandPoints(s)[m - 1];
        body = std::max(body, (a - b).length());
        ends = std::max(ends, (c - d).length());
    }
    EXPECT_LT(body, 0.02f);
    EXPECT_GT(ends, 0.03f);
}

}  // namespace
}  // namespace groomlab

namespace groomlab {
namespace {

TEST(Twist, TurnsStrandsAroundTheirAxis) {
    // Half a turn around an upright axis over its unit length: tips end up across it.
    BraidScene scene("three");
    const NodeId twist = scene.lg.add(op::kTwist, scene.lg.scatter);
    scene.lg.g.node(twist).params().set("keepLength", false);  // (as saved before keepLength)
    scene.lg.g.connect(scene.guides, twist, 1);
    scene.lg.g.node(twist).params().set("turns", 0.5);
    const StrandsPtr before = scene.lg.eval(scene.lg.scatter);
    const StrandsPtr after = scene.lg.eval(twist);
    ASSERT_EQ(after->strandCount(), before->strandCount());
    for (std::size_t s = 0; s < after->strandCount(); s += 37) {
        const std::size_t n = after->strandPointCount(s);
        const Vec3f b = before->strandPoints(s)[n - 1], a = after->strandPoints(s)[n - 1];
        EXPECT_EQ(after->strandPoints(s)[0], before->strandPoints(s)[0]);  // roots stay
        EXPECT_NEAR(a.x - 0.5f, -(b.x - 0.5f), 1e-3f);
        EXPECT_NEAR(a.z - 0.5f, -(b.z - 0.5f), 1e-3f);
    }
    // No axes and no clumps to turn around: a clear error.
    const NodeId alone = scene.lg.add(op::kTwist, scene.lg.scatter);
    scene.lg.g.node(alone).params().set("keepLength", false);  // (as saved before keepLength)
    EXPECT_THROW(scene.lg.eval(alone), GraphError);
}

TEST(Twist, AProfileFallingToTheTipSlowsTheTurningWithoutUndoingIt) {
    // One turn a unit, its profile falling from 1 at the root to 0 at the tip: the turning slows
    // to nothing at the tip, having added up to half a turn, so tips end across the axis. A node
    // saved at version 1 scaled the angle reached by the profile: its tips came back untwisted.
    BraidScene scene("three");
    const NodeId twist = scene.lg.add(op::kTwist, scene.lg.scatter);
    scene.lg.g.node(twist).params().set("keepLength", false);  // (around the axis alone)
    scene.lg.g.connect(scene.guides, twist, 1);
    scene.lg.g.node(twist).params().set("turns", 1.0);
    scene.lg.g.node(twist).params().set("profile", Ramp::linear(1.0f, 0.0f));
    const StrandsPtr before = scene.lg.eval(scene.lg.scatter);
    const StrandsPtr after = scene.lg.eval(twist);
    scene.lg.g.node(twist).setNodeVersion(1);
    const StrandsPtr saved = scene.lg.eval(twist);
    for (std::size_t s = 0; s < after->strandCount(); s += 37) {
        const std::size_t n = after->strandPointCount(s);
        const Vec3f b = before->strandPoints(s)[n - 1], a = after->strandPoints(s)[n - 1], v1 = saved->strandPoints(s)[n - 1];
        EXPECT_NEAR(a.x - 0.5f, -(b.x - 0.5f), 2e-3f) << s;
        EXPECT_NEAR(a.z - 0.5f, -(b.z - 0.5f), 2e-3f) << s;
        EXPECT_LT((v1 - b).length(), 1e-4f) << s;
    }
}

TEST(Twist, WithoutAxesTurnsEachClumpAroundItsMiddle) {
    LookGraph lg(2000.0);
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    const NodeId centers = lg.add(op::kToGuides, lg.scatter);
    lg.g.node(centers).params().set("fraction", 0.02);
    lg.g.connect(centers, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputPoints"));
    lg.g.node(clump).params().set("strength", 0.5);
    const NodeId twist = lg.add(op::kTwist, clump);
    lg.g.node(twist).params().set("turns", 1.0);
    const StrandsPtr clumped = lg.eval(clump), twisted = lg.eval(twist);
    EXPECT_GT(maxDisplacement(*clumped, *twisted), 0.01f);
    for (std::size_t s = 0; s < twisted->strandCount(); ++s) EXPECT_EQ(twisted->strandPoints(s)[0], clumped->strandPoints(s)[0]);
}

TEST(Twist, AroundClumpsAPaintedTurnsTwistsEachLockAsOne) {
    // turns differing strand by strand: version 2 reads each clump's at its first core strand, so
    // every strand of a lock turns its tip by the same angle about the lock's middle; version 1 read
    // each strand's own, tearing the lock.
    LookGraph lg(2000.0);
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    const NodeId centers = lg.add(op::kToGuides, lg.scatter);
    lg.g.node(centers).params().set("fraction", 0.02);
    lg.g.connect(centers, clump, 1);
    lg.g.node(clump).params().set("centersFrom", std::string("inputPoints"));
    lg.g.node(clump).params().set("strength", 0.5);
    const NodeId twist = lg.add(op::kTwist, clump);
    ParamSet& p = lg.g.node(twist).params();
    p.set("turns", ParamValue(MapRef{MapRef::Source::Expression, "fract($rand * 7) * 0.4"}));
    p.set("keepLength", false);
    const StrandsPtr clumped = lg.eval(clump);
    const std::vector<float>& ids = *clumped->strandChannel("clumpId");
    // Each clump's members, its tips' and roots' means (the middle's tip and way, near enough).
    std::map<long long, std::vector<std::size_t>> members;
    for (std::size_t s = 0; s < clumped->strandCount(); ++s) members[std::llround(ids[s])].push_back(s);
    // The most two strands of one lock differ in the angle their tips turned (radians).
    auto tear = [&](const StrandSet& twisted) {
        float most = 0.0f;
        for (const auto& [id, list] : members) {
            if (list.size() < 6) continue;
            Vec3f tip, root;
            for (const std::size_t s : list) {
                const std::size_t n = clumped->strandPointCount(s);
                tip += clumped->strandPoints(s)[n - 1] * (1.0f / static_cast<float>(list.size()));
                root += clumped->strandPoints(s)[0] * (1.0f / static_cast<float>(list.size()));
            }
            const Vec3f way = (tip - root).normalized();
            std::vector<float> angles;
            for (const std::size_t s : list) {
                const std::size_t n = clumped->strandPointCount(s);
                Vec3f a = clumped->strandPoints(s)[n - 1] - tip, b = twisted.strandPoints(s)[n - 1] - tip;
                a = a - way * a.dot(way);
                b = b - way * b.dot(way);
                if (a.length() < 0.01f || b.length() < 0.01f) continue;
                angles.push_back(std::atan2(a.cross(b).dot(way), a.dot(b)));
            }
            for (std::size_t i = 1; i < angles.size(); ++i) {
                float d = std::fabs(angles[i] - angles[0]);
                d = std::min(d, 6.2831853f - d);
                most = std::max(most, d);
            }
        }
        return most;
    };
    const float whole = tear(*lg.eval(twist));
    lg.g.node(twist).setNodeVersion(1);
    const float torn = tear(*lg.eval(twist));
    EXPECT_LT(whole, 0.15f);
    EXPECT_GT(torn, 0.5f);
}

TEST(Smooth, TakesOutKinksAndKeepsLengths) {
    LookGraph lg;
    const NodeId frizz = lg.add(op::kNoise, lg.scatter);  // frizz: fine noise
    lg.g.node(frizz).params().set("amplitude", 0.05);
    lg.g.node(frizz).params().set("frequency", 8.0);
    lg.g.node(frizz).params().set("octaves", std::int64_t{1});
    const NodeId smooth = lg.add(op::kSmooth, frizz);
    lg.g.node(smooth).params().set("scale", 0.2);
    const StrandsPtr frizzy = lg.eval(frizz), smoothed = lg.eval(smooth);
    auto bending = [](const StrandSet& set) {  // total turning along every strand
        double total = 0.0;
        for (std::size_t s = 0; s < set.strandCount(); ++s) {
            const Vec3f* p = set.strandPoints(s);
            for (std::size_t i = 1; i + 1 < set.strandPointCount(s); ++i) {
                total += std::acos(std::clamp((p[i] - p[i - 1]).normalized().dot((p[i + 1] - p[i]).normalized()), -1.0f, 1.0f));
            }
        }
        return total;
    };
    EXPECT_LT(bending(*smoothed), 0.5 * bending(*frizzy));
    for (std::size_t s = 0; s < smoothed->strandCount(); s += 17) {
        const std::size_t n = smoothed->strandPointCount(s);
        EXPECT_NEAR(arcLength(smoothed->strandPoints(s), n), arcLength(frizzy->strandPoints(s), n), 1e-3f);
        EXPECT_EQ(smoothed->strandPoints(s)[0], frizzy->strandPoints(s)[0]);
    }
}

// A wavy strand about 1.2 long, n points evenly in its parameter, scaled by k and moved by `at`.
std::vector<Vec3f> wavyStrand(std::size_t n, float k = 1.0f, Vec3f at = {}) {
    std::vector<Vec3f> pts;
    for (std::size_t i = 0; i < n; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(n - 1);
        const Vec3f p{0.06f * std::sin(15.0f * u) + 0.2f * std::sin(4.1f * u), u, 0.05f * std::cos(11.0f * u) + 0.1f * u * u};
        pts.push_back(at + p * k);
    }
    return pts;
}

StrandsPtr strandOf(const std::vector<Vec3f>& pts) {
    auto set = std::make_shared<StrandSet>();
    set->addStrand(1, pts, {}, StrandRoot{});
    return set;
}

StrandsPtr smoothed(const std::vector<Vec3f>& pts, double scale, double strength = 1.0, const Ramp& profile = Ramp::constant(1.0f),
                    int version = 0) {
    auto smooth = OperatorRegistry::instance().create(op::kSmooth);
    if (version) smooth->setNodeVersion(version);
    smooth->params().set("scale", scale);
    smooth->params().set("strength", strength);
    smooth->params().set("profile", profile);
    EvalContext ctx;
    return valueAs<StrandsPtr>(smooth->evaluate(ctx, {strandOf(pts)}));
}

// Roots where they were and every segment its old length.
void expectRootAndLengthsKept(const StrandSet& out, const std::vector<Vec3f>& in, float tolerance) {
    ASSERT_EQ(out.strandPointCount(0), in.size());
    const Vec3f* p = out.strandPoints(0);
    EXPECT_EQ(p[0], in[0]);
    for (std::size_t i = 1; i < in.size(); ++i) EXPECT_NEAR((p[i] - p[i - 1]).length(), (in[i] - in[i - 1]).length(), tolerance) << i;
}

// The Straighten node Smooth replaced (its line toward the tip): each point blended toward the
// line from the root toward the tip, at its own distance along the strand, by strength x the
// profile, then the segment lengths put back from the root.
std::vector<Vec3f> oldStraighten(std::vector<Vec3f> p, float k, const Ramp& profile) {
    const std::size_t n = p.size();
    const Vec3f dir = (p[n - 1] - p[0]).normalized();
    std::vector<float> lengths(n, 0.0f);
    for (std::size_t i = 1; i < n; ++i) lengths[i] = (p[i] - p[i - 1]).length();
    float arc = 0.0f;
    for (std::size_t i = 1; i < n; ++i) {
        arc += lengths[i];
        const float w = k * std::clamp(profile(static_cast<float>(i) / static_cast<float>(n - 1)), 0.0f, 1.0f);
        p[i] = p[i] + (p[0] + dir * arc - p[i]) * w;
    }
    Vec3f previous = p[0];
    for (std::size_t i = 1; i < n; ++i) {
        const Vec3f d = p[i] - previous;
        previous = previous + d * (lengths[i] / d.length());
        p[i] = previous;
    }
    return p;
}

// The Smooth it had before `scale`: `iterations` passes of each point toward its neighbors'
// midpoint by `strength`, then the lengths put back from the root.
std::vector<Vec3f> oldSmooth(std::vector<Vec3f> p, float strength, int iterations) {
    const std::size_t n = p.size();
    std::vector<float> lengths(n, 0.0f);
    for (std::size_t i = 1; i < n; ++i) lengths[i] = (p[i] - p[i - 1]).length();
    for (int pass = 0; pass < iterations; ++pass) {
        std::vector<Vec3f> next = p;
        for (std::size_t i = 1; i + 1 < n; ++i) next[i] = p[i] + ((p[i - 1] + p[i + 1]) * 0.5f - p[i]) * strength;
        p = next;
    }
    Vec3f previous = p[0];
    for (std::size_t i = 1; i < n; ++i) {
        const Vec3f d = p[i] - previous;
        previous = previous + d * (lengths[i] / d.length());
        p[i] = previous;
    }
    return p;
}

float largestGap(const Vec3f* a, const std::vector<Vec3f>& b) {
    float gap = 0.0f;
    for (std::size_t i = 0; i < b.size(); ++i) gap = std::max(gap, (a[i] - b[i]).length());
    return gap;
}

TEST(Smooth, ScaleOneStraightensAsStraightenDid) {
    const std::vector<Vec3f> in = wavyStrand(25);
    const float length = arcLength(in);
    // Fully: every point on the line from the root toward the old tip, lengths kept.
    const StrandsPtr straight = smoothed(in, 1.0);
    expectRootAndLengthsKept(*straight, in, 1e-5f * length);
    const Vec3f dir = (in.back() - in.front()).normalized();
    for (std::size_t i = 1; i < in.size(); ++i) {
        const Vec3f d = straight->strandPoints(0)[i] - in[0];
        EXPECT_NEAR((d - dir * d.dot(dir)).length(), 0.0f, 1e-5f * length) << i;
    }
    EXPECT_LT(largestGap(straight->strandPoints(0), oldStraighten(in, 1.0f, Ramp::constant(1.0f))), 1e-5f * length);
    // Partly, growing toward the tip: Straighten's strength and profile, the same (its profile by
    // point index, as a Smooth saved at version 1 reads it).
    const Ramp toTheTip = Ramp::linear(0.0f, 1.0f);
    const StrandsPtr half = smoothed(in, 1.0, 0.5, toTheTip, 1);
    expectRootAndLengthsKept(*half, in, 1e-5f * length);
    EXPECT_LT(largestGap(half->strandPoints(0), oldStraighten(in, 0.5f, toTheTip)), 1e-5f * length);
    EXPECT_GT(largestGap(half->strandPoints(0), in), 0.02f * length);
}

TEST(Profiles, AreReadByTheShareOfTheHairsLengthNotItsPoints) {
    // A strand whose points crowd its first tenth (21 there, 5 over the rest), bent from halfway
    // up: its lower half stays as it was, wherever its points are. A Bend saved at version 1 read
    // `start` by point index, so it bent from the 13th point, a twentieth of the way up.
    std::vector<Vec3f> pts;
    for (int i = 0; i <= 20; ++i) pts.push_back({0.0f, 0.1f * static_cast<float>(i) / 20.0f, 0.0f});
    for (int k = 1; k <= 5; ++k) pts.push_back({0.0f, 0.1f + 0.9f * static_cast<float>(k) / 5.0f, 0.0f});
    auto bent = [&](int version) {
        auto bend = OperatorRegistry::instance().create(op::kBend);
        if (version) bend->setNodeVersion(version);
        bend->params().set("angle", 60.0);
        bend->params().set("start", 0.5);
        bend->params().set("along", std::string("direction"));  // (sideways: +x)
        bend->params().set("direction", Vec3f{1.0f, 0.0f, 0.0f});
        EvalContext ctx;
        return valueAs<StrandsPtr>(bend->evaluate(ctx, {strandOf(pts)}));
    };
    auto lowestMoved = [&](const StrandsPtr& s) {
        for (std::size_t i = 0; i < pts.size(); ++i) {
            if ((s->strandPoints(0)[i] - pts[i]).length() > 1e-5f) return pts[i].y;
        }
        return 2.0f;
    };
    EXPECT_GT(lowestMoved(bent(0)), 0.5f);
    EXPECT_LT(lowestMoved(bent(1)), 0.1f);
}

TEST(Smooth, SameShapeAtAnyResolution) {
    for (const double scale : {0.05, 0.1, 0.3, 0.7}) {
        // The same polyline with a point added in the middle of every segment: the same shape.
        const std::vector<Vec3f> coarse = wavyStrand(33);
        std::vector<Vec3f> fine;
        for (std::size_t i = 0; i < coarse.size(); ++i) {
            if (i > 0) fine.push_back((coarse[i - 1] + coarse[i]) * 0.5f);
            fine.push_back(coarse[i]);
        }
        const float length = arcLength(coarse);
        const StrandsPtr a = smoothed(coarse, scale), b = smoothed(fine, scale);
        expectRootAndLengthsKept(*a, coarse, 1e-5f * length);
        expectRootAndLengthsKept(*b, fine, 1e-5f * length);
        float gap = 0.0f;
        for (std::size_t i = 0; i < coarse.size(); ++i) gap = std::max(gap, (a->strandPoints(0)[i] - b->strandPoints(0)[2 * i]).length());
        EXPECT_LT(gap, 2e-3f * length) << scale;
        EXPECT_GT(largestGap(a->strandPoints(0), coarse), 0.01f * length) << scale;  // it did smooth
        // The curve itself sampled twice as finely: the same within the sampling's own difference.
        const std::vector<Vec3f> dense = wavyStrand(65);
        const StrandsPtr c = smoothed(dense, scale);
        float apart = 0.0f;
        for (std::size_t i = 0; i < coarse.size(); ++i) apart = std::max(apart, (a->strandPoints(0)[i] - c->strandPoints(0)[2 * i]).length());
        EXPECT_LT(apart, 1e-2f * length) << scale;
    }
}

TEST(Smooth, ScaleInvariantAndDeterministic) {
    const std::vector<Vec3f> in = wavyStrand(40);
    const Vec3f at{3.0f, -2.0f, 7.0f};
    const std::vector<Vec3f> big = wavyStrand(40, 100.0f, at * 100.0f);
    for (const double scale : {0.08, 0.4}) {
        const StrandsPtr a = smoothed(in, scale, 0.8), b = smoothed(big, scale, 0.8);
        const float length = arcLength(in);
        for (std::size_t i = 0; i < in.size(); ++i) {
            const Vec3f shrunk = b->strandPoints(0)[i] * 0.01f - at;
            EXPECT_NEAR((shrunk - a->strandPoints(0)[i]).length(), 0.0f, 1e-4f * length) << i;
        }
        EXPECT_EQ(smoothed(in, scale, 0.8)->positions(), a->positions());  // the same every time
    }
}

// The turning along a strand: the angles between its segments, summed.
double turning(const Vec3f* p, std::size_t n) {
    double total = 0.0;
    for (std::size_t i = 1; i + 1 < n; ++i) {
        total += std::acos(std::clamp((p[i] - p[i - 1]).normalized().dot((p[i + 1] - p[i]).normalized()), -1.0f, 1.0f));
    }
    return total;
}

TEST(Smooth, DefaultLooksAsTheOldDefault) {
    // The old default (strength 0.5, 4 passes) took out as much of a frizz's turning, on strands
    // of 16 points (the usual count), as the default scale does: within 15%, fine or coarse.
    for (const double frequency : {3.0, 5.0, 8.0, 12.0}) {
        LookGraph lg;
        const NodeId frizz = lg.add(op::kNoise, lg.scatter);
        lg.g.node(frizz).params().set("amplitude", 0.05);
        lg.g.node(frizz).params().set("frequency", frequency);
        const StrandsPtr in = lg.eval(frizz), out = lg.eval(lg.add(op::kSmooth, frizz));
        double before = 0.0, old = 0.0, now = 0.0;
        for (std::size_t s = 0; s < in->strandCount(); ++s) {
            const std::size_t n = in->strandPointCount(s);
            ASSERT_EQ(n, 16u);
            before += turning(in->strandPoints(s), n);
            old += turning(oldSmooth(std::vector<Vec3f>(in->strandPoints(s), in->strandPoints(s) + n), 0.5f, 4).data(), n);
            now += turning(out->strandPoints(s), n);
        }
        EXPECT_NEAR(now / before, old / before, 0.15 * old / before) << frequency;
    }
}

TEST(Bend, AtTheRootRaisesCombedStrandsAboutTheirRoots) {
    // Along the normal with start and end 0: each strand turned whole about its root.
    LookGraph lg;
    const NodeId comb = lg.add(op::kBend, lg.scatter);
    lg.g.node(comb).params().set("along", std::string("direction"));
    lg.g.node(comb).params().set("direction", Vec3f{1, 0, 0});
    lg.g.node(comb).params().set("angle", 90.0);
    const NodeId lift = lg.add(op::kBend, comb);
    lg.g.node(lift).params().set("end", 0.0);
    lg.g.node(lift).params().set("angle", 30.0);
    const StrandsPtr flat = lg.eval(comb), lifted = lg.eval(lift);
    for (std::size_t s = 0; s < lifted->strandCount(); s += 23) {
        const std::size_t n = lifted->strandPointCount(s);
        const Vec3f* a = lifted->strandPoints(s);
        const Vec3f* b = flat->strandPoints(s);
        EXPECT_EQ(a[0], b[0]);
        EXPECT_GT(a[n - 1].y, b[n - 1].y);                                              // higher off the scalp
        EXPECT_NEAR(arcLength(a, n), arcLength(b, n), 1e-3f);                           // same shape, turned
        EXPECT_NEAR((a[n - 1] - a[0]).length(), (b[n - 1] - b[0]).length(), 1e-3f);
    }
    lg.g.node(lift).params().set("angle", 170.0);  // never past standing up
    const StrandsPtr up = lg.eval(lift);
    for (std::size_t s = 0; s < up->strandCount(); s += 23) {
        const Vec3f* a = up->strandPoints(s);
        EXPECT_GT((a[up->strandPointCount(s) - 1] - a[0]).normalized().y, 0.0f);
    }
}

TEST(Cull, KeepsAStableShare) {
    LookGraph lg(4000.0);
    const NodeId cull = lg.add(op::kCull, lg.scatter);
    lg.g.node(cull).params().set("keep", 0.25);
    const StrandsPtr all = lg.eval(lg.scatter), quarter = lg.eval(cull);
    EXPECT_NEAR(static_cast<double>(quarter->strandCount()) / all->strandCount(), 0.25, 0.03);
    lg.g.node(cull).params().set("keep", 0.5);
    const StrandsPtr half = lg.eval(cull);
    std::set<std::uint64_t> halfIds(half->ids().begin(), half->ids().end());
    for (const std::uint64_t id : quarter->ids()) EXPECT_TRUE(halfIds.count(id));  // more keep: only additions
}

}  // namespace
}  // namespace groomlab

namespace groomlab {
namespace {

// Strands combed flat along +x (a stand-in for Flow), and one upright guide 1.5 long at (0.5, 0, 0.5).
struct GuidedFlow {
    LookGraph lg{3000.0, 16};
    NodeId comb = 0, interp = 0;
    GuidedFlow() {
        auto set = std::make_shared<GuideSet>();
        set->add(1, std::vector<Vec3f>{{0.5f, 0, 0.5f}, {0.5f, 0.75f, 0.5f}, {0.5f, 1.5f, 0.5f}});
        lg.ext.set("guides", GuidesPtr(set), 7);
        comb = lg.add(op::kBend, lg.scatter);
        lg.g.node(comb).params().set("along", std::string("direction"));
        lg.g.node(comb).params().set("direction", Vec3f{1, 0, 0});
        lg.g.node(comb).params().set("angle", 90.0);
        const NodeId guides = lg.g.addNode(op::kGuides);
        interp = lg.add(op::kInterpolate, comb);
        lg.g.connect(guides, interp, 1);
        lg.g.node(interp).params().set("limitDistance", 0.2);
    }
    static float distance(const StrandSet& s, std::size_t i) {
        const Vec3f r = s.strandPoints(i)[0];
        return std::hypot(r.x - 0.5f, r.z - 0.5f);
    }
};

TEST(Interpolate, ARadiusKeepsTheFlowAwayFromTheGuides) {
    GuidedFlow f;
    const StrandsPtr flow = f.lg.eval(f.comb), guided = f.lg.eval(f.interp);
    const std::vector<float>* influence = guided->strandChannel("guideInfluence");
    ASSERT_NE(influence, nullptr);
    std::size_t near = 0, far = 0;
    for (std::size_t s = 0; s < guided->strandCount(); ++s) {
        const std::size_t n = guided->strandPointCount(s);
        const float d = GuidedFlow::distance(*guided, s);
        if (d > 0.21f) {  // out of reach: the flow, untouched
            for (std::size_t i = 0; i < n; ++i) EXPECT_EQ(guided->strandPoints(s)[i], flow->strandPoints(s)[i]);
            EXPECT_EQ((*influence)[s], 0.0f);
            ++far;
        } else if (d < 0.02f) {  // at the guide: its shape
            EXPECT_GT((*influence)[s], 0.85f);
            EXPECT_GT(guided->strandPoints(s)[n - 1].y, 1.2f);
            ++near;
        }
    }
    EXPECT_GT(far, 100u);
    EXPECT_GT(near, 0u);
}

TEST(Interpolate, TakingLengthKeepsTheFlowShape) {
    GuidedFlow f;
    f.lg.g.node(f.interp).params().set("take", std::string("length"));
    const StrandsPtr flow = f.lg.eval(f.comb), guided = f.lg.eval(f.interp);
    for (std::size_t s = 0; s < guided->strandCount(); ++s) {
        if (GuidedFlow::distance(*guided, s) > 0.02f) continue;
        const std::size_t n = guided->strandPointCount(s);
        const Vec3f* a = guided->strandPoints(s);
        const Vec3f* b = flow->strandPoints(s);
        EXPECT_GT((a[n - 1] - a[0]).normalized().dot((b[n - 1] - b[0]).normalized()), 0.999f);  // still combed along x
        EXPECT_GT(arcLength(a, n), 1.3f);  // toward the guide's 1.5 (the flow was 1.0)
    }
    f.lg.g.node(f.interp).params().set("take", std::string("sideways"));
    EXPECT_THROW(f.lg.eval(f.interp), GraphError);
}

TEST(GuideLength, TakesTheGuidesLengthAsInterpolatesTakeLengthDid) {
    // The GuideLength node: Interpolate's take length as a node of its own, the same strands to the
    // bit (its binding params passed on: the limit's influence channel too); a mapped smoothness as
    // well. It shows none of the shape's params.
    GuidedFlow f;
    f.lg.g.node(f.interp).params().set("take", std::string("length"));
    const NodeId guides = f.lg.g.addNode(op::kGuides);
    const NodeId length = f.lg.add(op::kGuideLength, f.comb);
    f.lg.g.connect(guides, length, 1);
    f.lg.g.node(length).params().set("limitDistance", 0.2);
    const StrandsPtr taken = f.lg.eval(f.interp), own = f.lg.eval(length);
    ASSERT_EQ(own->pointCount(), taken->pointCount());
    EXPECT_EQ(own->positions(), taken->positions());
    ASSERT_TRUE(own->strandChannel("guideInfluence"));
    EXPECT_EQ(*own->strandChannel("guideInfluence"), *taken->strandChannel("guideInfluence"));
    MapRef map;
    map.source = MapRef::Source::Expression;
    map.name = "rand";
    f.lg.g.node(f.interp).params().set("smoothness", map);
    f.lg.g.node(length).params().set("smoothness", map);
    EXPECT_EQ(f.lg.eval(length)->positions(), f.lg.eval(f.interp)->positions());
    for (const ParamSpec& s : f.lg.g.node(length).paramSpecs()) {
        for (const char* shapes : {"take", "blend", "followBends", "keepClearance", "keepCurls", "fillTubes", "tubeBlend"}) {
            EXPECT_NE(s.name, shapes);
        }
    }
}

TEST(Interpolate, StrandsFollowTheSmoothCurveThroughAGuidesPoints) {
    // A hook drawn with few points: the hair follows the curve the viewport draws through them,
    // not the corners between them.
    LookGraph lg{3000.0, 48};
    lg.segments(100);  // strands grown with 101 points, as a Resample of 100 segments gives them
    auto set = std::make_shared<GuideSet>();
    set->add(1, std::vector<Vec3f>{{0.5f, 0, 0.5f}, {0.5f, 1.0f, 0.5f}, {0.7f, 1.35f, 0.5f}, {1.0f, 1.4f, 0.5f},
                                    {1.2f, 1.1f, 0.5f}, {1.2f, 0.7f, 0.5f}});
    lg.ext.set("guides", GuidesPtr(set), 11);
    const NodeId guides = lg.g.addNode(op::kGuides);
    const NodeId interp = lg.add(op::kInterpolate, lg.scatter);
    lg.g.connect(guides, interp, 1);
    auto sharpest = [&] {
        const StrandsPtr out = lg.eval(interp);
        float worst = 0.0f;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const Vec3f* p = out->strandPoints(s);
            const std::size_t n = out->strandPointCount(s);
            for (std::size_t k = 1; k + 1 < n; ++k) {
                const Vec3f a = (p[k] - p[k - 1]).normalized(), b = (p[k + 1] - p[k]).normalized();
                worst = std::max(worst, std::acos(std::clamp(a.dot(b), -1.0f, 1.0f)) * 57.2957795f);
            }
        }
        return worst;
    };
    EXPECT_LT(sharpest(), 15.0f);  // a round bend, a few degrees a segment (straight spans: about 19 at the points)
}

TEST(Interpolate, FollowBendsKeepsALocksSectionThroughAnArc) {
    // A guide up from the plane, arcing over (a half turn) and down: the strands rooted round it are
    // copies of it moved over to their roots (followBends 0), so at the top of the arc, where the guide
    // runs along x, those rooted beside it along x lie on it, seen across it (the lock flattens into a
    // ribbon). followBends 1: each one's offset carried along the guide's frames, so across the guide
    // it lies as far from it at the top as at the root; between, part of the way.
    LookGraph lg{6000.0, 48};
    std::vector<Vec3f> guide;
    for (int i = 0; i <= 12; ++i) guide.push_back({0.5f, 0.05f * static_cast<float>(i), 0.5f});
    for (int i = 1; i <= 24; ++i) {
        const float a = 3.14159265f * static_cast<float>(i) / 24.0f;
        guide.push_back({0.8f - 0.3f * std::cos(a), 0.6f + 0.3f * std::sin(a), 0.5f});
    }
    for (int i = 1; i <= 6; ++i) guide.push_back({1.1f, 0.6f - 0.05f * static_cast<float>(i), 0.5f});
    auto set = std::make_shared<GuideSet>();
    set->add(1, guide);
    lg.ext.set("guides", GuidesPtr(set), 11);
    const NodeId guides = lg.g.addNode(op::kGuides);
    const NodeId interp = lg.add(op::kInterpolate, lg.scatter);
    lg.g.connect(guides, interp, 1);
    // The guide's point and way at share u of its length.
    const float total = arcLength(guide.data(), guide.size());
    auto onGuide = [&](float u, Vec3f* way) {
        float at = 0.0f;
        for (std::size_t k = 1; k < guide.size(); ++k) {
            const float l = (guide[k] - guide[k - 1]).length();
            if (at + l >= u * total || k + 1 == guide.size()) {
                *way = (guide[k] - guide[k - 1]).normalized();
                return guide[k - 1] + *way * std::clamp(u * total - at, 0.0f, l);
            }
            at += l;
        }
        return guide.back();
    };
    // Across the guide at the top of the arc, the nearest of the strands rooted 0.03 to 0.06 from it.
    const float top = (0.6f + 3.14159265f * 0.3f * 0.5f) / total;
    auto nearestAcross = [&](double follow) {
        lg.g.node(interp).params().set("followBends", follow);
        const StrandsPtr out = lg.eval(interp);
        float nearest = 1e9f;
        std::size_t counted = 0;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const Vec3f* p = out->strandPoints(s);
            const std::size_t n = out->strandPointCount(s);
            const Vec3f off = p[0] - guide[0];
            const float r = std::hypot(off.x, off.z);
            if (r < 0.03f || r > 0.06f || n < 3) continue;
            Vec3f way;
            const Vec3f g = onGuide(top, &way);
            const Vec3f d = p[static_cast<std::size_t>(std::lround(top * static_cast<float>(n - 1)))] - g;
            nearest = std::min(nearest, (d - way * d.dot(way)).length());
            ++counted;
        }
        EXPECT_GT(counted, 10u);
        return nearest;
    };
    const float copies = nearestAcross(0.0), carried = nearestAcross(1.0), half = nearestAcross(0.5);
    std::printf("[ bends  ] nearest across the guide at the top: copies %.4f, carried %.4f, half %.4f\n", copies, carried, half);
    EXPECT_LT(copies, 0.01f) << "a copy rooted beside it along x lies on it";
    EXPECT_GT(carried, 0.024f) << "carried: as far across as at the root (0.03 at least), give or take the samples";
    EXPECT_GT(half, copies);
    EXPECT_LT(half, carried);
}

}  // namespace
}  // namespace groomlab

namespace groomlab {
namespace {

TEST(Expression, StrandShapeVariables) {
    StrandSet s;
    s.resizeUniform(2, 3);
    Vec3f* a = s.strandPoints(0);  // standing: straight up, 2 long
    a[0] = {0, 0, 0}; a[1] = {0, 1, 0}; a[2] = {0, 2, 0};
    Vec3f* b = s.strandPoints(1);  // bent along the scalp, 2 long, reach sqrt(2)
    b[0] = {1, 0, 0}; b[1] = {2, 0, 0}; b[2] = {2, 0, 1};
    auto eval = [&](const char* text, std::size_t i) {
        const Expression e(text);
        const Expression::Bound bound = e.bind(s);
        return e.evaluate(s, i, nullptr, &bound);
    };
    EXPECT_FLOAT_EQ(eval("length", 0), 2.0f);
    EXPECT_FLOAT_EQ(eval("longest", 1), 2.0f);
    EXPECT_FLOAT_EQ(eval("straightness", 0), 1.0f);
    EXPECT_NEAR(eval("straightness", 1), std::sqrt(2.0f) / 2.0f, 1e-5f);
    EXPECT_FLOAT_EQ(eval("tipy", 0), 2.0f);
    EXPECT_FLOAT_EQ(eval("length / longest > 0.5 ? 1 : 0", 1), 1.0f);
    // Before strands exist (Scatter density): the shape reads 0.
    EXPECT_FLOAT_EQ(Expression("length + 1").evaluateAt(StrandRoot{}, nullptr), 1.0f);
}

TEST(Expression, ClumpsOnlyTheLongStrands) {
    // Lengths vary; an Expression node drives Clump's strength, and its centerWeight has it pick
    // its centers only among the long strands.
    LookGraph lg(3000.0);
    const NodeId length = lg.add(op::kLength, lg.scatter);
    lg.g.node(length).params().set("randomness", 1.0);
    MapRef longOnly;
    longOnly.source = MapRef::Source::Expression;
    longOnly.name = "length / longest > 0.7 ? 1 : 0";
    const NodeId clump = lg.add(op::kClump, length);
    lg.g.node(clump).params().set("count", std::int64_t{30});
    lg.g.node(clump).params().set("centerWeight", longOnly);
    const NodeId expr = lg.g.addNode(op::kExpression);
    lg.g.node(expr).params().set("expression", std::string("length / longest > 0.7 ? 1 : 0"));
    lg.g.setParamInputs(clump, {"strength"});
    lg.g.connect(expr, clump, 2);

    const StrandsPtr before = lg.eval(length);
    float longest = 0.0f;
    for (std::size_t s = 0; s < before->strandCount(); ++s) {
        longest = std::max(longest, arcLength(before->strandPoints(s), before->strandPointCount(s)));
    }
    const StrandsPtr after = lg.eval(clump);
    ClumpState state;
    ASSERT_TRUE(clumpState(lg.g.node(clump), after, &state));
    const std::size_t picked = state.curves.size() / state.samples;
    ASSERT_GT(picked, 5u);
    for (std::size_t c = 0; c < picked; ++c) {
        EXPECT_GT(arcLength(state.curves.data() + c * state.samples, state.samples), 0.7f * longest * 0.999f);
    }

    std::size_t moved = 0;
    for (std::size_t s = 0; s < after->strandCount(); ++s) {
        const std::size_t n = after->strandPointCount(s);
        const bool isLong = arcLength(before->strandPoints(s), n) > 0.7f * longest;
        const bool same = after->strandPoints(s)[n - 1] == before->strandPoints(s)[n - 1];
        if (!isLong) EXPECT_TRUE(same);  // short strands: strength 0, untouched
        if (isLong && !same) ++moved;
    }
    EXPECT_GT(moved, 20u);
}

}  // namespace
}  // namespace groomlab

namespace groomlab {
namespace {

TEST(ToStrands, EachGuideBecomesAStrand) {
    auto set = std::make_shared<GuideSet>();
    Guide& a = set->add(1, std::vector<Vec3f>{{0, 0, 0}, {0, 1, 0}, {0, 2, 0}});
    a.attributes["density"] = 0.5f;
    set->add(2, std::vector<Vec3f>{{1, 0, 0}, {1, 1, 0}});
    set->add(3, std::vector<Vec3f>{{2, 0, 0}});  // one point: not a strand
    ExternalInputs ext;
    ext.set("guides", GuidesPtr(set), 1);
    Graph g;
    const NodeId guides = g.addNode(op::kGuides);
    const NodeId strands = g.addNode(op::kToStrands);
    g.connect(guides, strands, 0);
    EvalContext ctx;
    ctx.externals = &ext;
    StrandsPtr out = g.evaluateStrands(strands, ctx);
    ASSERT_EQ(out->strandCount(), 2u);
    EXPECT_EQ(out->strandPointCount(0), 3u);  // the guide's own points
    EXPECT_EQ(out->strandPoints(0)[2], Vec3f(0, 2, 0));
    EXPECT_FLOAT_EQ((*out->strandChannel("density"))[0], 0.5f);
    EXPECT_FLOAT_EQ((*out->strandChannel("density"))[1], 0.0f);
    EXPECT_FLOAT_EQ(out->widths()[0], 0.005f);
    EXPECT_NE(out->ids()[0], 1u);  // apart from scattered strands' IDs
    g.node(strands).params().set("segments", std::int64_t{8});
    out = g.evaluateStrands(strands, ctx);
    EXPECT_EQ(out->strandPointCount(1), 9u);
    EXPECT_TRUE(out->validate());
    // And back: ToGuides round-trips the shape.
    const NodeId back = g.addNode(op::kToGuides);
    g.connect(strands, back, 0);
    const GuidesPtr round = valueAs<GuidesPtr>(g.evaluate(back, ctx));
    ASSERT_EQ(round->size(), 2u);
    EXPECT_EQ(round->guides()[0].points.back(), Vec3f(0, 2, 0));
}

}  // namespace
}  // namespace groomlab

namespace groomlab {
namespace {

TEST(Curves, ShapingNodesWorkOnGuidesToo) {
    // ToGuides -> Noise -> Clump's centers: the noise reshapes the guides, which stay guides.
    LookGraph lg(2000.0);
    const NodeId centers = lg.add(op::kToGuides, lg.scatter);
    lg.g.node(centers).params().set("fraction", 0.01);
    const NodeId frizz = lg.g.addNode(op::kNoise);
    lg.g.connect(centers, frizz, 0);
    lg.g.node(frizz).params().set("fraction", 1.0);
    lg.g.node(frizz).params().set("amplitude", 0.05);
    EXPECT_EQ(lg.g.outputType(frizz), PortType::Guides);
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.connect(frizz, clump, 1);  // Guides into Clump's centers
    lg.g.node(clump).params().set("centersFrom", std::string("inputPoints"));

    const GuidesPtr plain = valueAs<GuidesPtr>(lg.evalValue(centers));
    const GuidesPtr frizzed = valueAs<GuidesPtr>(lg.evalValue(frizz));
    ASSERT_TRUE(frizzed);
    ASSERT_EQ(frizzed->size(), plain->size());
    bool moved = false;
    for (std::size_t i = 0; i < plain->size(); ++i) {
        const Guide& a = plain->guides()[i];
        const Guide& b = frizzed->guides()[i];
        EXPECT_EQ(a.id, b.id);
        EXPECT_EQ(a.root.face, b.root.face);
        EXPECT_EQ(a.points.front(), b.points.front());
        moved = moved || a.points.back() != b.points.back();
    }
    EXPECT_TRUE(moved);
    EXPECT_NO_THROW(lg.eval(clump));

    // Fed strands, the same node gives strands.
    const NodeId strandFrizz = lg.add(op::kNoise, lg.scatter);
    EXPECT_EQ(lg.g.outputType(strandFrizz), PortType::Strands);
    EXPECT_TRUE(lg.eval(strandFrizz));

    // A guides output can't feed a strands-only input.
    const NodeId width = lg.g.addNode(op::kWidth);
    EXPECT_THROW(lg.g.connect(frizz, width, 0), GraphError);

    // Disabled, it passes the guides straight through.
    lg.g.setBypass(frizz, true);
    const GuidesPtr through = valueAs<GuidesPtr>(lg.evalValue(frizz));
    ASSERT_TRUE(through);
    EXPECT_EQ(through->guides().front().points, plain->guides().front().points);
}

TEST(Curves, GuidesKeepTheirPaintedMapsThroughAShapingNode) {
    auto set = std::make_shared<GuideSet>();
    Guide& g = set->add(5, std::vector<Vec3f>{{0, 0, 0}, {0, 1, 0}, {0, 2, 0}});
    g.attributes["density"] = 0.25f;
    ExternalInputs ext;
    ext.set("guides", GuidesPtr(set), 1);
    Graph graph;
    const NodeId guides = graph.addNode(op::kGuides);
    const NodeId length = graph.addNode(op::kLength);
    const NodeId smooth = graph.addNode(op::kSmooth);
    graph.connect(guides, length, 0);
    graph.connect(length, smooth, 0);  // a chain of Curves nodes resolves all the way
    EXPECT_EQ(graph.outputType(smooth), PortType::Guides);
    graph.node(length).params().set("keep", 0.5);
    EvalContext ctx;
    ctx.externals = &ext;
    const GuidesPtr out = valueAs<GuidesPtr>(graph.evaluate(smooth, ctx));
    ASSERT_TRUE(out);
    ASSERT_EQ(out->size(), 1u);
    EXPECT_EQ(out->guides()[0].id, 5u);
    EXPECT_FLOAT_EQ(out->guides()[0].attributes.at("density"), 0.25f);
    EXPECT_NEAR(out->guides()[0].points.back().y, 1.0f, 1e-4f);  // halved
    // Unconnected, a Curves node's output is either.
    EXPECT_EQ(graph.outputType(graph.addNode(op::kNoise)), PortType::Curves);
}

TEST(Curves, GuidesKeepTheirPerPointLayersThroughAShapingNode) {
    // A layer painted along a guide rides through Smooth as a point channel and comes
    // back a layer, so Interpolate after it still blends it into the strands.
    LookGraph lg(200.0);
    lg.segments(4);  // 5 points per strand
    auto guides = std::make_shared<GuideSet>();
    for (std::uint64_t id = 1; id <= 4; ++id) {
        const float x = 0.2f * static_cast<float>(id);
        guides->add(id, test::straightCurve({x, 0, 0.5f}, {0, 1, 0}, 4)).pointAttributes["band"] = {0, 0.25f, 0.5f, 0.75f, 1};
    }
    guides->guides()[1].pointAttributes["band"] = {1, 2};  // the wrong length: reads 0 along it
    lg.ext.set("guides", GuidesPtr(guides), guides->contentHash());
    const NodeId guideNode = lg.g.addNode(op::kGuides);
    const NodeId smooth = lg.g.addNode(op::kSmooth);
    lg.g.connect(guideNode, smooth, 0);
    const GuidesPtr smoothed = valueAs<GuidesPtr>(lg.evalValue(smooth));
    ASSERT_TRUE(smoothed);
    ASSERT_EQ(smoothed->size(), 4u);
    EXPECT_EQ(smoothed->guides()[0].pointAttributes.at("band"), (std::vector<float>{0, 0.25f, 0.5f, 0.75f, 1}));
    EXPECT_EQ(smoothed->guides()[1].pointAttributes.at("band"), (std::vector<float>(5, 0.0f)));

    const NodeId interp = lg.add(op::kInterpolate, lg.scatter);
    lg.g.node(interp).params().set("neighbors", std::int64_t{1});
    lg.g.connect(smooth, interp, 1);
    const StrandsPtr out = lg.eval(interp);
    const std::vector<float>* band = out->pointChannel("band");
    ASSERT_TRUE(band);
    bool ramped = false;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const float* v = band->data() + out->strandBegin(s);
        ramped = ramped || (v[0] < 0.1f && v[out->strandPointCount(s) - 1] > 0.9f);
    }
    EXPECT_TRUE(ramped);
}

}  // namespace
}  // namespace groomlab

namespace groomlab {
namespace {

// A row of strands along x in [x0, x1), each 3 points, all leaning by `tip`.
StrandsPtr strandRow(float x0, float x1, int count, const Vec3f& tip, std::uint64_t firstId) {
    auto s = std::make_shared<StrandSet>();
    s->resizeUniform(static_cast<std::size_t>(count), 3);
    for (int i = 0; i < count; ++i) {
        const float x = x0 + (x1 - x0) * (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
        Vec3f* p = s->strandPoints(static_cast<std::size_t>(i));
        p[0] = {x, 0, 0};
        p[1] = p[0] + tip * 0.5f;
        p[2] = p[0] + tip;
        s->mutableIds()[static_cast<std::size_t>(i)] = firstId + static_cast<std::uint64_t>(i);
    }
    return s;
}

TEST(Merge, BlendMeetsTheShapesAtTheSeam) {
    // a stands up on the left, b leans over on the right; they meet at x = 0.5.
    const StrandsPtr a = strandRow(0.0f, 0.5f, 50, {0, 1, 0}, 0);
    const StrandsPtr b = strandRow(0.5f, 1.0f, 50, {1, 0, 0}, 1000);
    auto merge = OperatorRegistry::instance().create(op::kMerge);
    EvalContext ctx;
    const auto plain = valueAs<StrandsPtr>(merge->evaluate(ctx, {a, b}));
    ASSERT_EQ(plain->strandCount(), 100u);
    EXPECT_NEAR(plain->strandPoints(49)[2].y, 1.0f, 1e-6f);  // no blending by default

    merge->params().set("seamWidth", 0.2);
    const auto blended = valueAs<StrandsPtr>(merge->evaluate(ctx, {a, b}));
    ASSERT_EQ(blended->strandCount(), 100u);
    const Vec3f seamA = blended->strandPoints(49)[2] - blended->strandPoints(49)[0];  // a's last, at the seam
    const Vec3f seamB = blended->strandPoints(50)[2] - blended->strandPoints(50)[0];  // b's first
    EXPECT_LT((seamA - seamB).length(), 0.15f);   // nearly the same shape across the seam
    EXPECT_GT(seamA.x, 0.3f);                     // a leans toward b ...
    EXPECT_GT(seamB.y, 0.3f);                     // ... and b stands toward a
    EXPECT_NEAR(blended->strandPoints(0)[2].y, 1.0f, 1e-6f);   // far from the seam: untouched
    EXPECT_NEAR(blended->strandPoints(99)[2].x, 1.995f, 1e-5f);
    for (std::size_t s = 0; s < 100; ++s) {  // roots never move
        EXPECT_EQ(blended->strandPoints(s)[0], plain->strandPoints(s)[0]);
    }
}

TEST(Merge, AStrandMeetingLongerHairAtTheSeamKeepsItsLength) {
    // b's strands twice as long as a's: at the seam a takes on b's shape at its own length (version
    // 2), not b's length (version 1 stretched it).
    const StrandsPtr a = strandRow(0.0f, 0.5f, 50, {0, 1, 0}, 0);
    auto longB = std::make_shared<StrandSet>(*strandRow(0.5f, 1.0f, 50, {1, 0, 0}, 1000));
    for (std::size_t s = 0; s < longB->strandCount(); ++s) {
        Vec3f* q = longB->strandPoints(s);
        for (std::size_t i = 1; i < longB->strandPointCount(s); ++i) q[i] = q[0] + (q[i] - q[0]) * 2.0f;
    }
    const StrandsPtr b = longB;
    for (const int version : {2, 1}) {
        auto merge = OperatorRegistry::instance().create(op::kMerge);
        merge->setNodeVersion(version);
        merge->params().set("seamWidth", 0.2);
        EvalContext ctx;
        const auto blended = valueAs<StrandsPtr>(merge->evaluate(ctx, {a, b}));
        const float was = arcLength(a->strandPoints(49), a->strandPointCount(49));
        const float now = arcLength(blended->strandPoints(49), blended->strandPointCount(49));
        if (version == 2) {
            EXPECT_NEAR(now, was, 1e-4f * was) << "its own length";
            const float bWas = arcLength(b->strandPoints(0), b->strandPointCount(0));
            EXPECT_NEAR(arcLength(blended->strandPoints(50), blended->strandPointCount(50)), bWas, 1e-4f * bWas);
        } else {
            EXPECT_GT(now, 1.1f * was) << "version 1: stretched toward b's length";
        }
    }
}

TEST(Merge, AStrandFromAnotherScalpMatchesWhereItGrows) {
    // a grows on the scalp; b on another one (an add_scalp piece's): its roots name faces of that
    // mesh, here faces of this scalp far from where b grows. Read on this scalp they would match
    // b's strands at the wrong places; the seam is matched by where the roots are, as without one.
    auto rested = std::make_shared<ScalpMesh>(*test::makePlane(4, 1.0f));
    rested->setRestPoints(rested->points());  // (a rest pose: Merge 2 matches its own scalp's strands there)
    const std::shared_ptr<const ScalpMesh> scalp = rested;
    auto a = std::make_shared<StrandSet>(*strandRow(0.0f, 0.5f, 50, {0, 1, 0}, 0));
    auto b = std::make_shared<StrandSet>(*strandRow(0.5f, 1.0f, 50, {1, 0, 0}, 1000));
    for (std::size_t s = 0; s < a->strandCount(); ++s) a->mutableRoots()[s] = scalp->closestPoint(a->strandPoints(s)[0]).root;
    for (std::size_t s = 0; s < b->strandCount(); ++s) {
        const Vec3f p = b->strandPoints(s)[0];
        b->mutableRoots()[s] = scalp->closestPoint({1.0f - p.x, 0.0f, 0.9f}).root;  // (another mesh's face)
    }
    auto merge = OperatorRegistry::instance().create(op::kMerge);
    merge->params().set("seamWidth", 0.2);
    EvalContext plain;
    const auto without = valueAs<StrandsPtr>(merge->evaluate(plain, {StrandsPtr(a), StrandsPtr(b)}));
    ExternalInputs ext;
    ext.set("scalp", MeshPtr(scalp), 1);
    EvalContext withScalp;
    withScalp.externals = &ext;
    const auto with = valueAs<StrandsPtr>(merge->evaluate(withScalp, {StrandsPtr(a), StrandsPtr(b)}));
    ASSERT_EQ(with->pointCount(), without->pointCount());
    EXPECT_EQ(with->positions(), without->positions());
}

// ---------------------------------------------------------------------------

// The preview must show the render: a strand kept at a lower preview density
// has the same shape and clump as at full density, through every look node
// that could depend on which other strands exist (Clump's own centers,
// Tangle's partners), as long as the preview keeps their candidate shares.
TEST(Look, PreviewDensityKeepsEveryStrandsShapeAndClump) {
    LookGraph lg(3000.0);
    auto guides = std::make_shared<GuideSet>();
    guides->add(1, test::straightCurve({0.2f, 0, 0.3f}, {-0.4f, 0.9f, 0.1f}, 8));
    guides->add(2, test::straightCurve({0.8f, 0, 0.4f}, {0.4f, 0.9f, -0.2f}, 8));
    guides->add(3, test::straightCurve({0.5f, 0, 0.8f}, {0.1f, 0.8f, 0.5f}, 8));
    lg.ext.set("guides", GuidesPtr(guides), guides->contentHash());
    const NodeId guideNode = lg.g.addNode(op::kGuides);
    const NodeId interp = lg.add(op::kInterpolate, lg.scatter);
    lg.g.connect(guideNode, interp, 1);
    const NodeId clump = lg.add(op::kClump, interp);
    lg.g.node(clump).params().set("count", std::int64_t{40});
    lg.g.node(clump).params().set("strength", 0.8);
    const NodeId noise = lg.add(op::kNoise, clump);
    const NodeId curl = lg.add(op::kCurl, noise);
    const NodeId frizz = lg.add(op::kNoise, curl);  // frizz: fine noise on some strands
    lg.g.node(frizz).params().set("fraction", 0.3);
    lg.g.node(frizz).params().set("frequency", 8.0);
    const NodeId tangle = lg.add(op::kTangle, frizz);
    lg.g.node(tangle).params().set("fraction", 0.8);
    lg.g.node(tangle).params().set("radius", 0.08);
    const NodeId flyaway = lg.add(op::kFlyaway, tangle);
    const NodeId width = lg.add(op::kWidth, flyaway);

    auto evalAt = [&](NodeId node, float density) {
        EvalContext ctx;
        ctx.externals = &lg.ext;
        ctx.previewDensity = density;
        return lg.g.evaluateStrands(node, ctx);
    };
    // Node by node, so a failure names the first one that depends on the density.
    const std::pair<const char*, NodeId> stages[] = {{"Scatter", lg.scatter}, {"Interpolate", interp}, {"Clump", clump},
                                                     {"Noise", noise},        {"Curl", curl},          {"Noise (frizz)", frizz},
                                                     {"Tangle", tangle},      {"Flyaway", flyaway},    {"Width", width}};
    for (const auto& [name, node] : stages) {
        const StrandsPtr full = evalAt(node, 1.0f);
        const StrandsPtr preview = evalAt(node, 0.2f);
        ASSERT_TRUE(full && preview) << name;
        EXPECT_GT(full->strandCount(), 2000u);
        EXPECT_LT(preview->strandCount(), full->strandCount() / 3);

        std::map<StrandId, std::size_t> byId;
        for (std::size_t s = 0; s < full->strandCount(); ++s) byId[full->ids()[s]] = s;
        const std::vector<float>* fullClump = full->strandChannel("clumpId");
        const std::vector<float>* previewClump = preview->strandChannel("clumpId");
        float worst = 0.0f;
        std::size_t clumpMismatches = 0;
        for (std::size_t s = 0; s < preview->strandCount(); ++s) {
            auto it = byId.find(preview->ids()[s]);
            ASSERT_TRUE(it != byId.end()) << name << ": a preview strand missing from the render";
            const std::size_t f = it->second;
            ASSERT_EQ(preview->strandPointCount(s), full->strandPointCount(f)) << name;
            for (std::size_t i = 0; i < preview->strandPointCount(s); ++i) {
                worst = std::max(worst, (preview->strandPoints(s)[i] - full->strandPoints(f)[i]).length());
            }
            if (fullClump && previewClump && (*previewClump)[s] != (*fullClump)[f]) ++clumpMismatches;
            EXPECT_FLOAT_EQ(preview->widths()[preview->strandBegin(s)], full->widths()[full->strandBegin(f)]) << name;
        }
        EXPECT_EQ(clumpMismatches, 0u) << name;
        EXPECT_LT(worst, 1e-5f) << name << ": a preview strand differs from its render shape by " << worst;
    }
}

// ---------------------------------------------------------------------------
// Per-point guide layers and per-point fields

TEST(Interpolate, CarriesPerPointGuideLayersIntoPointChannels) {
    LookGraph lg(200.0);
    lg.segments(8);  // 9 points per strand
    auto guides = std::make_shared<GuideSet>();
    // Two straight guides of 5 points: "band" peaks half way up the left one;
    // the right one carries only a scalar, which stands in as a flat layer.
    guides->add(1, test::straightCurve({0.25f, 0, 0.5f}, {0, 1, 0}, 4)).pointAttributes["band"] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    guides->add(2, test::straightCurve({0.75f, 0, 0.5f}, {0, 1, 0}, 4)).attributes["band"] = 0.2f;
    lg.ext.set("guides", GuidesPtr(guides), guides->contentHash());
    const NodeId guideNode = lg.g.addNode(op::kGuides);
    const NodeId interp = lg.add(op::kInterpolate, lg.scatter);
    lg.g.node(interp).params().set("neighbors", std::int64_t{1});
    lg.g.connect(guideNode, interp, 1);

    const StrandsPtr out = lg.eval(interp);
    const std::vector<float>* band = out->pointChannel("band");
    ASSERT_TRUE(band);
    ASSERT_EQ(band->size(), out->pointCount());
    std::size_t left = 0, right = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s), begin = out->strandBegin(s);
        ASSERT_EQ(n, 9u);
        const float x = out->strandPoints(s)[0].x;
        const float* v = band->data() + begin;
        if (x < 0.45f) {  // the left guide's band, read at each point's arc-length position
            ++left;
            EXPECT_NEAR(v[0], 0.0f, 1e-3f);
            EXPECT_NEAR(v[2], 0.0f, 0.05f);  // t 0.25: still at the guide's second value (grid-softened)
            EXPECT_NEAR(v[3], 0.5f, 0.05f);  // t 0.375: half way up the ramp to the peak
            EXPECT_GT(v[4], 0.9f);           // t 0.5: the peak (softened by the common resolution)
            EXPECT_NEAR(v[5], 0.5f, 0.05f);
            EXPECT_NEAR(v[8], 0.0f, 1e-3f);
        } else if (x > 0.55f) {  // the scalar, flat along the strand
            ++right;
            for (std::size_t k = 0; k < n; ++k) EXPECT_NEAR(v[k], 0.2f, 1e-4f);
        }
    }
    EXPECT_GT(left, 20u);
    EXPECT_GT(right, 20u);

    // Downstream, an attribute map of the name reads the point channel per point: Width follows the band.
    const NodeId width = lg.add(op::kWidth, interp);
    MapRef map;
    map.source = MapRef::Source::Attribute;
    map.name = "band";
    map.max = 0.1f;
    lg.g.node(width).params().set("width", map);
    lg.g.node(width).params().set("profile", Ramp::constant(1.0f));
    lg.g.node(width).params().set("randomness", 0.0);  // (the band alone)
    lg.g.node(width).params().set("tipTaper", 0.0);
    const StrandsPtr wide = lg.eval(width);
    for (std::size_t s = 0; s < wide->strandCount(); ++s) {
        const std::size_t begin = wide->strandBegin(s);
        for (std::size_t k = 0; k < 9; ++k) EXPECT_NEAR(wide->widths()[begin + k], 0.1f * (*band)[begin + k], 1e-5f);
    }
}

TEST(Layers, PerPointLayersFlowFromParentsToChildrenAndRoundTrip) {
    const auto plane = test::makePlane(8);
    GuideHierarchy h;
    const GroupId primary = h.addGroup("primary");
    const GuideId parent = h.addGuide(primary, test::straightCurve({0.5f, 0, 0.5f}, {0, 1, 0}, 4));  // 5 points
    const GuideId other = h.addGuide(primary, test::straightCurve({0.7f, 0, 0.5f}, {0, 1, 0}, 4));
    h.setPointAttribute(parent, "band", {0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
    h.setPointAttribute(other, "band", {1.0f, 1.0f, 1.0f, 1.0f, 1.0f});
    h.evaluate(plane.get());
    EXPECT_TRUE(h.hasPointAttributes());
    EXPECT_FALSE(h.hasAttributes());
    EXPECT_EQ(h.attributeNames(), (std::vector<std::string>{"band"}));
    EXPECT_EQ(h.pointAttributeNames(), (std::vector<std::string>{"band"}));

    // Children inherit the parent's layer, resampled along them (they follow it point for point).
    ChildGenerationParams p;
    p.count = 3;
    const std::vector<GuideId> parents{parent};
    h.generateChildren(primary, "children", p, &parents);
    h.evaluate(plane.get());
    const std::vector<GuideId> children = h.childrenOf(parent);
    ASSERT_EQ(children.size(), 3u);
    for (const GuideId child : children) {
        const HierarchyGuide& g = *h.guide(child);
        EXPECT_TRUE(g.pointAttributes.empty());  // nothing of its own
        std::vector<float> layer;
        ASSERT_TRUE(h.effectivePointAttribute(g, "band", &layer));
        ASSERT_EQ(layer.size(), g.points.size());
        EXPECT_FLOAT_EQ(layer[2], 1.0f);
        EXPECT_FLOAT_EQ(layer[1], 0.0f);
        EXPECT_EQ(h.effectivePointAttributes(g).at("band"), layer);
    }
    // A child's own layer overrides, resampled to its points (3 values over 5 points).
    h.setPointAttribute(children[0], "band", {0.5f, 0.5f, 0.5f});
    EXPECT_EQ(h.guide(children[0])->pointAttributes.at("band"), (std::vector<float>{0.5f, 0.5f, 0.5f, 0.5f, 0.5f}));
    // Reshaping a guide to another point count resamples its layers.
    h.setPoints(parent, test::straightCurve({0.5f, 0, 0.5f}, {0, 1, 0}, 8));
    const std::vector<float> reshaped = h.guide(parent)->pointAttributes.at("band");
    ASSERT_EQ(reshaped.size(), 9u);
    EXPECT_FLOAT_EQ(reshaped[4], 1.0f);
    EXPECT_FLOAT_EQ(reshaped[0], 0.0f);
    h.evaluate(plane.get());

    // flatten carries the effective layers onto the guides; JSON keeps them.
    const GuideSet flat = h.flatten(-1);  // the children
    ASSERT_EQ(flat.size(), 3u);
    for (const Guide& g : flat.guides()) {
        ASSERT_EQ(g.pointAttributes.count("band"), 1u);
        EXPECT_EQ(g.pointAttributes.at("band").size(), g.points.size());
    }
    const GuideSet top = h.flatten(0);
    ASSERT_EQ(top.size(), 2u);
    for (const Guide& g : top.guides()) EXPECT_EQ(g.pointAttributes.at("band").size(), g.points.size());
    const GuideHierarchy again = GuideHierarchy::fromJson(h.toJson());
    EXPECT_EQ(again.guide(parent)->pointAttributes.at("band"), reshaped);
    EXPECT_EQ(again.contentHash(), h.contentHash());
    h.setPointAttribute(children[1], "band", {0.1f, 0.2f, 0.3f, 0.4f, 0.5f});
    EXPECT_NE(again.contentHash(), h.contentHash());  // a layer edit changes the hash (re-evaluates the groom)

    // Mirroring copies the layers; rename and remove cover both kinds.
    const std::vector<GuideId> mirrored = h.mirrorGroup(primary, 0, 0.5f, true);
    ASSERT_EQ(mirrored.size(), 1u);
    EXPECT_EQ(h.guide(mirrored[0])->pointAttributes.at("band"), (std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f, 1.0f}));
    h.renameAttribute("band", "stripe");
    EXPECT_EQ(h.pointAttributeNames(), (std::vector<std::string>{"stripe"}));
    EXPECT_EQ(h.guide(parent)->pointAttributes.count("band"), 0u);
    h.setAttribute(parent, "other", 1.0f);
    EXPECT_THROW(h.renameAttribute("stripe", "other"), std::invalid_argument);
    EXPECT_EQ(h.attributeNames(), (std::vector<std::string>{"other", "stripe"}));
    h.removeAttribute("stripe");
    EXPECT_FALSE(h.hasPointAttributes());
    h.setPointAttribute(parent, "stripe", {0.5f});
    EXPECT_TRUE(h.hasPointAttributes());
    h.setPointAttribute(parent, "stripe", {});  // empty removes
    EXPECT_FALSE(h.hasPointAttributes());
}

TEST(Brush, PointwiseAttributePaintsABandAlongAGuide) {
    const auto scalp = test::makePlane(8);
    GuideHierarchy h;
    const GroupId primary = h.addGroup("primary");
    const GuideId id = h.addGuide(primary, test::straightCurve({0.5f, 0, 0.5f}, {0, 1, 0}, 8));  // 9 points, y 0 to 1
    h.setAttribute(id, "tint", 0.2f);
    h.evaluate(scalp.get());

    BrushSettings s;
    s.mode = BrushMode::Attribute;
    s.attribute = "tint";
    s.value = 1.0f;
    s.radius = 0.2f;
    s.pointwise = true;
    EXPECT_EQ(applyBrushStamp(h, scalp.get(), s, {0.5f, 0.5f, 0.5f}, Vec3f{}), 1u);
    const std::vector<float> layer = h.guide(id)->pointAttributes.at("tint");
    ASSERT_EQ(layer.size(), 9u);
    EXPECT_FLOAT_EQ(layer[4], 1.0f);  // under the brush center: all the way to the value
    for (const std::size_t k : {0u, 1u, 2u, 6u, 7u, 8u}) EXPECT_FLOAT_EQ(layer[k], 0.2f) << k;  // out of reach: the scalar it started from
    EXPECT_GT(layer[3], 0.3f);  // the falloff: part of the way
    EXPECT_LT(layer[3], 0.9f);
    EXPECT_FLOAT_EQ(layer[3], layer[5]);
    EXPECT_FLOAT_EQ(h.guide(id)->attributes.at("tint"), 0.2f);  // the scalar is left alone

    // Painting again builds up; a stamp away from the guide changes nothing.
    applyBrushStamp(h, scalp.get(), s, {0.5f, 0.5f, 0.5f}, Vec3f{});
    EXPECT_GT(h.guide(id)->pointAttributes.at("tint")[3], layer[3]);
    EXPECT_EQ(applyBrushStamp(h, scalp.get(), s, {0.5f, 3.0f, 0.5f}, Vec3f{}), 0u);

    // Not pointwise: one value per guide, as before.
    s.pointwise = false;
    applyBrushStamp(h, scalp.get(), s, {0.5f, 0.5f, 0.5f}, Vec3f{});
    EXPECT_FLOAT_EQ(h.guide(id)->attributes.at("tint"), 1.0f);

    // The layer reaches the strands: Interpolate writes it as a point channel.
    LookGraph lg(100.0);
    lg.segments(8);
    lg.ext.set("hierarchy", HierarchyPtr(std::make_shared<GuideHierarchy>(h)), h.contentHash());
    const NodeId guideNode = lg.g.addNode(op::kGuides);
    const NodeId interp = lg.add(op::kInterpolate, lg.scatter);
    lg.g.connect(guideNode, interp, 1);
    const StrandsPtr out = lg.eval(interp);
    const std::vector<float>* tint = out->pointChannel("tint");
    ASSERT_TRUE(tint);
    ASSERT_GT(out->strandCount(), 0u);
    EXPECT_NEAR((*tint)[4], 1.0f, 0.05f);
    EXPECT_NEAR((*tint)[0], 0.2f, 1e-3f);
}

TEST(HairColor, TipStrengthPaintsColorAlongTheStrands) {
    LookGraph lg(100.0);
    lg.segments(10);  // 11 points: t = 0, 0.1, ... 1
    const NodeId color = lg.add(op::kHairColor, lg.scatter);
    ParamSet& params = lg.g.node(color).params();
    params.set("melanin", 0.0);
    params.set("melaninRandom", 0.0);
    params.set("dye", Vec3f(0.0f, 0.0f, 0.0f));
    params.set("tipColor", Vec3f(1.0f, 1.0f, 1.0f));
    params.set("tipProfile", Ramp::constant(1.0f));
    MapRef band;
    band.source = MapRef::Source::Expression;
    band.name = "(t > 0.35) * (t < 0.65)";  // a band in the middle of every strand
    params.set("tipStrength", band);
    const StrandsPtr out = lg.eval(color);
    const std::vector<float>* r = out->pointChannel("colorR");
    ASSERT_TRUE(r);
    ASSERT_GT(out->strandCount(), 0u);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t begin = out->strandBegin(s);
        ASSERT_EQ(out->strandPointCount(s), 11u);
        for (std::size_t k = 0; k < 11; ++k) {
            const bool inBand = k >= 4 && k <= 6;
            EXPECT_FLOAT_EQ((*r)[begin + k], inBand ? 1.0f : 0.0f) << k;
        }
        EXPECT_FLOAT_EQ((*out->strandChannel("colorR"))[s], 0.0f);  // the per-strand color stays the base
    }

    // A number scales the blend the profile shapes.
    params.set("tipStrength", 0.5);
    params.set("tipProfile", Ramp::linear(0.0f, 1.0f));
    const StrandsPtr half = lg.eval(color);
    const std::vector<float>* hr = half->pointChannel("colorR");
    ASSERT_TRUE(hr);
    EXPECT_FLOAT_EQ((*hr)[10], 0.5f);
    EXPECT_NEAR((*hr)[5], 0.25f, 1e-5f);
}

// One operator evaluated on the given inputs, its params set by `set`; `scalp`, when
// given, is the scalp external.
Value applyOp(const char* type, const std::vector<Value>& inputs, const std::function<void(ParamSet&)>& set = {},
              std::shared_ptr<const ScalpMesh> scalp = nullptr) {
    auto node = OperatorRegistry::instance().create(type);
    if (set) set(node->params());
    ExternalInputs ext;
    if (scalp) ext.set("scalp", scalp, 1);
    EvalContext ctx;
    ctx.externals = &ext;
    return node->evaluate(ctx, inputs);
}

MapRef attributeMap(const std::string& name, float lo = 0.0f, float hi = 1.0f) {
    MapRef map;
    map.source = MapRef::Source::Attribute;
    map.name = name;
    map.min = lo;
    map.max = hi;
    return map;
}

// Straight strands up from (x, 0, 0.5), `points` points each, length 1.
std::shared_ptr<StrandSet> uprights(const std::vector<float>& xs, int points = 5) {
    auto s = std::make_shared<StrandSet>();
    for (std::size_t i = 0; i < xs.size(); ++i) {
        s->addStrand(100 + i, test::straightCurve({xs[i], 0.0f, 0.5f}, {0, 1, 0}, points - 1));
    }
    return s;
}

TEST(Attribute, RemappingAChannelInPlaceReadsTheIncomingValues) {
    auto in = uprights({0.1f, 0.2f, 0.3f, 0.4f});
    in->addStrandChannel("attr") = {0.1f, 0.2f, 0.3f, 0.4f};
    const StrandsPtr out = valueAs<StrandsPtr>(applyOp(op::kAttribute, {StrandsPtr(in)}, [](ParamSet& p) {
        p.set("name", std::string("attr"));
        p.set("value", attributeMap("attr", 0.0f, 2.0f));  // doubled
    }));
    const std::vector<float>& attr = *out->strandChannel("attr");
    for (std::size_t s = 0; s < 4; ++s) EXPECT_NEAR(attr[s], 0.2f * static_cast<float>(s + 1), 1e-6f);
    EXPECT_NEAR((*in->strandChannel("attr"))[3], 0.4f, 1e-6f);  // the input is left alone
}

TEST(HairColor, MelaninMappedToTheMelaninUpstreamKeepsIt) {
    auto in = uprights({0.1f, 0.2f});
    in->addStrandChannel("melanin") = {0.8f, 0.6f};
    const StrandsPtr out = valueAs<StrandsPtr>(applyOp(op::kHairColor, {StrandsPtr(in)}, [](ParamSet& p) {
        p.set("melanin", attributeMap("melanin"));
        p.set("melaninRandom", 0.0);
        p.set("greys", 0.0);
    }));
    EXPECT_NEAR((*out->strandChannel("melanin"))[0], 0.8f, 1e-6f);
    EXPECT_NEAR((*out->strandChannel("melanin"))[1], 0.6f, 1e-6f);
}

TEST(Merge, KeepsBothSidesChannels) {
    auto a = uprights({0.1f, 0.2f});
    a->addStrandChannel("colorR") = {0.2f, 0.3f};
    a->addPointChannel("band", 0.0f).assign(a->pointCount(), 0.5f);
    auto b = uprights({0.7f, 0.8f, 0.9f});
    b->addStrandChannel("colorR") = {0.7f, 0.8f, 0.9f};
    b->addStrandChannel("braidId", -1.0f) = {3.0f, 3.0f, 4.0f};
    const StrandsPtr out = valueAs<StrandsPtr>(applyOp(op::kMerge, {StrandsPtr(a), StrandsPtr(b)}));
    ASSERT_EQ(out->strandCount(), 5u);
    EXPECT_TRUE(out->validate());
    EXPECT_EQ(*out->strandChannel("colorR"), (std::vector<float>{0.2f, 0.3f, 0.7f, 0.8f, 0.9f}));
    // Only on b: a's strands take its default; only on a: b's points take its default.
    EXPECT_EQ(*out->strandChannel("braidId"), (std::vector<float>{-1.0f, -1.0f, 3.0f, 3.0f, 4.0f}));
    const std::vector<float>& band = *out->pointChannel("band");
    ASSERT_EQ(band.size(), out->pointCount());
    EXPECT_FLOAT_EQ(band[a->pointCount() - 1], 0.5f);
    EXPECT_FLOAT_EQ(band[a->pointCount()], 0.0f);
}

TEST(Merge, MoreSidesOnCAndDMergeOnInTurn) {
    // c and d merged on after a and b, as chained Merges would: the strands in order, every ID
    // unique, each side's channels kept; nothing on c with d set: d merged on all the same.
    auto a = uprights({0.1f, 0.2f}), b = uprights({0.3f}), c = uprights({0.5f, 0.6f}), d = uprights({0.8f});
    c->addStrandChannel("colorR") = {0.4f, 0.6f};
    const StrandsPtr four = valueAs<StrandsPtr>(applyOp(op::kMerge, {StrandsPtr(a), StrandsPtr(b), StrandsPtr(c), StrandsPtr(d)}));
    ASSERT_EQ(four->strandCount(), 6u);
    EXPECT_TRUE(four->validate());
    const StrandsPtr chained = valueAs<StrandsPtr>(applyOp(
        op::kMerge, {valueAs<StrandsPtr>(applyOp(op::kMerge, {valueAs<StrandsPtr>(applyOp(op::kMerge, {StrandsPtr(a), StrandsPtr(b)})), StrandsPtr(c)})),
                     StrandsPtr(d)}));
    EXPECT_EQ(four->positions(), chained->positions());
    EXPECT_EQ(four->ids(), chained->ids());
    std::set<StrandId> ids(four->ids().begin(), four->ids().end());
    EXPECT_EQ(ids.size(), 6u);
    EXPECT_FLOAT_EQ((*four->strandChannel("colorR"))[3], 0.4f);
    const StrandsPtr skipping = valueAs<StrandsPtr>(applyOp(op::kMerge, {StrandsPtr(a), StrandsPtr(b), Value{}, StrandsPtr(d)}));
    EXPECT_EQ(skipping->strandCount(), 4u);
}

StrandsPtr merged(const StrandsPtr& a, const StrandsPtr& b) {
    return valueAs<StrandsPtr>(applyOp(op::kMerge, {a, b}));
}

TEST(Merge, NumbersBsClumpsAndBraidsAfterAs) {
    auto a = uprights({0.1f, 0.2f, 0.3f});
    a->addStrandChannel("clumpId", -1.0f) = {0.0f, 1.0f, -1.0f};
    a->addStrandChannel("braidId", -1.0f) = {-1.0f, 0.0f, -1.0f};
    auto b = uprights({0.6f, 0.7f, 0.8f});
    b->addStrandChannel("clumpId", -1.0f) = {0.0f, -1.0f, 2.0f};
    b->addStrandChannel("braidId", -1.0f) = {0.0f, 0.0f, 1.0f};
    b->addStrandChannel("groupId", 0.0f) = {1.0f, 1.0f, 1.0f};  // the user's groups: left alone
    const StrandsPtr out = merged(a, b);
    // b's from the next block of group numbers past a's highest (groupNumberBase): where they start
    // never moves with which groups a has.
    const auto base = static_cast<float>(kGroupNumbers);
    EXPECT_EQ(*out->strandChannel("clumpId"), (std::vector<float>{0, 1, -1, base, -1, base + 2}));
    EXPECT_EQ(*out->strandChannel("braidId"), (std::vector<float>{-1, 0, -1, base, base, base + 1}));
    EXPECT_EQ(*out->strandChannel("groupId"), (std::vector<float>{0, 0, 0, 1, 1, 1}));
    EXPECT_EQ(*b->strandChannel("clumpId"), (std::vector<float>{0.0f, -1.0f, 2.0f}));  // the input is left alone

    // Only one side clumped (or a with no clump): nothing renumbered.
    auto plain = uprights({0.5f});
    EXPECT_EQ(*merged(plain, b)->strandChannel("clumpId"), (std::vector<float>{-1, 0, -1, 2}));
    EXPECT_EQ(*merged(a, plain)->strandChannel("clumpId"), (std::vector<float>{0, 1, -1, -1}));
}

TEST(Merge, TwoClumpedLooksMakeCardsOfOneLookEach) {
    LookGraph lg(1500.0);
    auto clumped = [&](NodeId scatter) {
        const NodeId clump = lg.add(op::kClump, scatter);
        lg.g.node(clump).params().set("count", std::int64_t{12});
        return clump;
    };
    const NodeId other = lg.g.addNode(op::kScatter);
    lg.g.node(other).params().set("density", 1500.0);
    lg.g.node(other).params().set("seed", std::int64_t{3});
    lg.g.connect(lg.scalp, other, 0);
    const NodeId merge = lg.g.addNode(op::kMerge);
    lg.g.connect(clumped(lg.scatter), merge, 0);
    lg.g.connect(clumped(other), merge, 1);
    const StrandsPtr out = lg.eval(merge);
    const std::size_t na = lg.eval(lg.scatter)->strandCount();
    ASSERT_GT(na, 100u);
    ASSERT_GT(out->strandCount(), na + 100u);
    std::set<float> clumpsA, clumpsB;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const float c = (*out->strandChannel("clumpId"))[s];
        if (c >= 0.0f) (s < na ? clumpsA : clumpsB).insert(c);
    }
    EXPECT_GE(clumpsA.size(), 8u);
    EXPECT_GE(clumpsB.size(), 8u);
    for (const float c : clumpsB) EXPECT_EQ(clumpsA.count(c), 0u) << c;

    // One Cards pass over the merged groom: every clump card holds one look's strands.
    CardSettings settings;
    settings.crossStyle = CardSettings::CrossStyle::Single;
    const auto plane = test::makePlane(8);
    const CardMesh cards = buildCards(*out, plane.get(), settings);
    std::size_t checked = 0;
    for (const CardMesh::Card& card : cards.cards) {
        if (card.clump < 0 || card.strands.empty()) continue;
        const bool fromA = card.strands.front() < na;
        for (const std::size_t s : card.strands) EXPECT_EQ(s < na, fromA);
        ++checked;
    }
    EXPECT_GE(checked, 24u);
}

TEST(Merge, GivesBsStrandsNewIdsOnlyWhereAHasThem) {
    auto a = uprights({0.1f, 0.2f});  // IDs 100, 101
    auto b = std::make_shared<StrandSet>();
    b->addStrand(101, test::straightCurve({0.5f, 0, 0.5f}, {0, 1, 0}, 4));
    b->addStrand(7, test::straightCurve({0.6f, 0, 0.5f}, {0, 1, 0}, 4));
    b->addStrand(100, test::straightCurve({0.7f, 0, 0.5f}, {0, 1, 0}, 4));
    const StrandsPtr out = merged(a, b);
    const std::vector<StrandId>& ids = out->ids();
    ASSERT_EQ(ids.size(), 5u);
    EXPECT_EQ(ids[0], 100u);  // a's stay
    EXPECT_EQ(ids[1], 101u);
    EXPECT_EQ(ids[3], 7u);  // no collision: kept
    EXPECT_EQ(std::set<StrandId>(ids.begin(), ids.end()).size(), 5u);
    EXPECT_EQ(ids[2], hashCombine(101, 0x9E3779B97F4A7C15ull));  // deterministic
    EXPECT_EQ(merged(a, b)->ids(), ids);
    EXPECT_EQ(b->ids()[0], 101u);  // the input is left alone

    // No collision: plain concatenation.
    auto c = uprights({0.1f});
    c->mutableIds()[0] = 55;
    EXPECT_EQ(merged(a, c)->ids(), (std::vector<StrandId>{100, 101, 55}));
}

TEST(Merge, TwoScattersWithOneSeedGiveUniqueIds) {
    LookGraph lg(800.0);
    const NodeId other = lg.g.addNode(op::kScatter);
    lg.g.node(other).params().set("density", 800.0);
    lg.g.connect(lg.scalp, other, 0);
    const NodeId merge = lg.g.addNode(op::kMerge);
    lg.g.connect(lg.scatter, merge, 0);
    lg.g.connect(other, merge, 1);
    const StrandsPtr a = lg.eval(lg.scatter);
    ASSERT_EQ(lg.eval(other)->ids(), a->ids());  // the same seed: the same strands
    const StrandsPtr out = lg.eval(merge);
    ASSERT_EQ(out->strandCount(), 2 * a->strandCount());
    EXPECT_EQ(std::set<StrandId>(out->ids().begin(), out->ids().end()).size(), out->strandCount());
}

TEST(Resample, KeepsEveryChannelsDefault) {
    auto in = uprights({0.1f, 0.2f});
    in->addStrandChannel("clumpId", -1.0f) = {3.0f, -1.0f};
    in->addPointChannel("band", 0.5f);
    const StrandsPtr out = valueAs<StrandsPtr>(applyOp(op::kResample, {StrandsPtr(in)}, [](ParamSet& p) {
        p.set("segments", std::int64_t{9});
        p.set("mode", std::string("even"));
    }));
    ASSERT_EQ(out->strandPointCount(0), 10u);
    EXPECT_EQ(*out->strandChannel("clumpId"), (std::vector<float>{3.0f, -1.0f}));
    EXPECT_FLOAT_EQ(out->strandChannelDefault("clumpId"), -1.0f);
    EXPECT_FLOAT_EQ(out->pointChannelDefault("band"), 0.5f);
    // So unclumped strands merged in after it are in no clump (not clump 0).
    const StrandsPtr both = merged(uprights({0.8f}), out);
    EXPECT_EQ(*both->strandChannel("clumpId"), (std::vector<float>{-1.0f, 3.0f, -1.0f}));
}

TEST(Merge, ASideWithoutHairColorGetsItsDefaultLookNotBlack) {
    auto colored = valueAs<StrandsPtr>(applyOp(op::kHairColor, {StrandsPtr(uprights({0.1f, 0.2f}))}, [](ParamSet& p) {
        p.set("melanin", 0.9);
        p.set("tipStrength", 0.5);
    }));
    const std::array<float, 3> fallback = defaultHairColor();
    EXPECT_GT(fallback[0], 0.02f);
    for (int k = 0; k < 3; ++k) EXPECT_FLOAT_EQ(colored->strandChannelDefault(kColorChannels[k]), fallback[k]);
    auto plain = uprights({0.5f, 0.6f, 0.7f});
    auto pigmented = uprights({0.8f});
    pigmented->addStrandChannel("melanin") = {0.8f};  // melanin but no RGB: its own color

    for (const bool coloredFirst : {true, false}) {
        const StrandsPtr out = coloredFirst ? merged(colored, plain) : merged(plain, colored);
        const std::size_t first = coloredFirst ? 2 : 0;  // plain's strands
        for (std::size_t s = first; s < first + 3; ++s) {
            for (int k = 0; k < 3; ++k) EXPECT_FLOAT_EQ((*out->strandChannel(kColorChannels[k]))[s], fallback[k]);
            EXPECT_FLOAT_EQ((*out->strandChannel(kMelaninChannel))[s], kDefaultMelanin);
            EXPECT_FLOAT_EQ((*out->strandChannel(kMelaninRednessChannel))[s], kDefaultMelaninRedness);
            // Per point too (Unreal's writer prefers the per-point colors).
            for (std::size_t i = 0; i < out->strandPointCount(s); ++i) {
                for (int k = 0; k < 3; ++k) {
                    EXPECT_FLOAT_EQ((*out->pointChannel(kColorChannels[k]))[out->strandBegin(s) + i], fallback[k]);
                }
            }
        }
        for (const auto& c : strandColors(*out)) EXPECT_GT(c[0] + c[1] + c[2], 1e-5f);  // nothing black
        // The colored side is as it was.
        const std::size_t own = coloredFirst ? 0 : 3;
        EXPECT_FLOAT_EQ((*out->strandChannel("colorR"))[own], (*colored->strandChannel("colorR"))[0]);
        EXPECT_FLOAT_EQ((*out->pointChannel("colorR"))[out->strandBegin(own) + 4], (*colored->pointChannel("colorR"))[4]);
    }

    const StrandsPtr withMelanin = merged(colored, pigmented);
    const std::array<float, 3> dark = melaninColor(0.8f, kDefaultMelaninRedness);
    for (int k = 0; k < 3; ++k) EXPECT_FLOAT_EQ((*withMelanin->strandChannel(kColorChannels[k]))[2], dark[k]);
    EXPECT_FLOAT_EQ((*withMelanin->strandChannel(kMelaninChannel))[2], 0.8f);
}

TEST(Merge, StrandsWithoutATipBlendKeepTheirOwnColorPerPoint) {
    // Two HairColor branches: one blends to a tip color (per-point RGB), the other is one color
    // per strand. The plain branch's points carry its own color, not HairColor's default.
    auto tipped = valueAs<StrandsPtr>(applyOp(op::kHairColor, {StrandsPtr(uprights({0.1f, 0.2f}))}, [](ParamSet& p) {
        p.set("melanin", 0.95);
        p.set("tipColor", Vec3f(0.9f, 0.9f, 0.9f));
        p.set("tipStrength", 1.0);
    }));
    auto plain = valueAs<StrandsPtr>(applyOp(op::kHairColor, {StrandsPtr(uprights({0.5f, 0.6f, 0.7f}))}, [](ParamSet& p) {
        p.set("melanin", 0.1);
        p.set("redness", 0.9);
    }));
    ASSERT_TRUE(tipped->pointChannel("colorR"));
    ASSERT_EQ(plain->pointChannel("colorR"), nullptr);
    const std::array<float, 3> fallback = defaultHairColor();
    for (const bool tippedFirst : {true, false}) {
        const StrandsPtr out = tippedFirst ? merged(tipped, plain) : merged(plain, tipped);
        const std::size_t first = tippedFirst ? 2 : 0;  // plain's strands
        const std::vector<std::array<float, 3>> points = pointColors(*out);
        ASSERT_EQ(points.size(), out->pointCount());
        for (std::size_t s = 0; s < 3; ++s) {
            const std::array<float, 3> own = strandColors(*plain)[s];
            EXPECT_GT(std::abs(own[0] - fallback[0]) + std::abs(own[2] - fallback[2]), 0.05f);  // tells them apart
            for (std::size_t i = 0; i < out->strandPointCount(first + s); ++i) {
                for (int k = 0; k < 3; ++k) EXPECT_FLOAT_EQ(points[out->strandBegin(first + s) + i][k], own[k]);
            }
        }
        // The tipped side still blends toward its tip.
        const std::size_t t = tippedFirst ? 0 : 3;
        const std::size_t root = out->strandBegin(t), tip = root + out->strandPointCount(t) - 1;
        EXPECT_GT(points[tip][0], points[root][0] + 0.3f);
    }
}

TEST(HairColor, WithoutATipBlendRemovesEarlierPointColors) {
    const StrandsPtr tipped = valueAs<StrandsPtr>(applyOp(op::kHairColor, {StrandsPtr(uprights({0.1f, 0.2f}))},
                                                          [](ParamSet& p) { p.set("tipStrength", 0.7); }));
    ASSERT_TRUE(tipped->pointChannel("colorR"));
    const StrandsPtr again = valueAs<StrandsPtr>(applyOp(op::kHairColor, {tipped}, [](ParamSet& p) {
        p.set("melanin", 0.9);
    }));
    for (const char* name : kColorChannels) EXPECT_EQ(again->pointChannel(name), nullptr) << name;
    EXPECT_TRUE(again->strandChannel("colorR"));
    EXPECT_TRUE(tipped->pointChannel("colorR"));  // the input is left alone
}

// ---------------------------------------------------------------------------
// Blend's look: two looks of the same strands, a dark and straight, b light, bent and wider.

struct TwoLooks {
    StrandsPtr a, b;
};

TwoLooks twoLooks(const std::vector<float>& xs, bool aTipped = false, bool bTipped = false, bool aColored = true) {
    auto base = uprights(xs, 6);
    auto bent = std::make_shared<StrandSet>(*base);
    for (std::size_t i = 0; i < bent->pointCount(); ++i) {
        bent->mutablePositions()[i] += Vec3f(0.05f * static_cast<float>(i % 6), 0.0f, 0.02f);
        bent->mutableWidths()[i] = 3.0f;
    }
    auto color = [](StrandsPtr in, double melanin, double redness, bool tipped) {
        return valueAs<StrandsPtr>(applyOp(op::kHairColor, {std::move(in)}, [&](ParamSet& p) {
            p.set("melanin", melanin);
            p.set("redness", redness);
            p.set("melaninRandom", 0.0);
            p.set("tipColor", Vec3f(0.9f, 0.9f, 0.9f));
            if (tipped) p.set("tipStrength", 1.0);
        }));
    };
    auto a = std::make_shared<StrandSet>(*(aColored ? color(base, 0.9, 0.1, aTipped) : StrandsPtr(base)));
    auto b = std::make_shared<StrandSet>(*color(bent, 0.1, 0.8, bTipped));
    // IDs: never mixed. A roughness only b has.
    std::vector<float>& clumpA = a->addStrandChannel(kClumpIdChannel, -1.0f);
    std::vector<float>& clumpB = b->addStrandChannel(kClumpIdChannel, -1.0f);
    std::vector<float>& rough = b->addStrandChannel(kRoughnessChannel, 0.25f);
    for (std::size_t s = 0; s < xs.size(); ++s) {
        clumpA[s] = static_cast<float>(s);
        clumpB[s] = static_cast<float>(s + 10);
        rough[s] = 0.1f * static_cast<float>(s % 7);
    }
    return {a, b};
}

StrandsPtr blended(const TwoLooks& looks, const std::function<void(ParamSet&)>& set) {
    return valueAs<StrandsPtr>(applyOp(op::kBlend, {looks.a, looks.b}, set));
}

float channelAt(const StrandSet& s, const char* name, std::size_t i, bool perPoint = false) {
    const std::vector<float>* values = perPoint ? s.pointChannel(name) : s.strandChannel(name);
    return values ? (*values)[i] : -100.0f;
}

TEST(Blend, ShapeModeMovesOnlyPointsAndWidths) {
    const TwoLooks looks = twoLooks({0.1f, 0.2f, 0.3f}, false, true);
    const StrandsPtr out = blended(looks, [](ParamSet& p) {
        p.set("include", std::string("shape"));
        p.set("keepLength", false);  // (the points blended)
        p.set("mix", 0.3);
        p.set("profile", Ramp::linear(0.2f, 1.0f));
    });
    // Points and widths as the shape-only Blend always moved them, to the bit.
    const StrandSet& a = *looks.a;
    const StrandSet& b = *looks.b;
    const Ramp profile = Ramp::linear(0.2f, 1.0f);
    for (std::size_t s = 0; s < a.strandCount(); ++s) {
        const std::size_t n = a.strandPointCount(s), begin = a.strandBegin(s);
        for (std::size_t k = 0; k < n; ++k) {
            const float f = 0.3f * profile(static_cast<float>(k) / static_cast<float>(n - 1));
            const Vec3f p = a.positions()[begin + k] + (b.positions()[begin + k] - a.positions()[begin + k]) * f;
            EXPECT_EQ(out->positions()[begin + k], p) << s << " " << k;
            const float w = a.widths()[begin + k] + (b.widths()[begin + k] - a.widths()[begin + k]) * f;
            EXPECT_EQ(out->widths()[begin + k], w);
        }
    }
    // Every channel is a's, and a's only (b's tip colors and roughness do not come over).
    std::vector<std::string> names = a.strandChannelNames();
    names.push_back("blend");
    std::sort(names.begin(), names.end());
    EXPECT_EQ(out->strandChannelNames(), names);
    EXPECT_TRUE(out->pointChannelNames().empty());
    for (const std::string& name : a.strandChannelNames()) EXPECT_EQ(*out->strandChannel(name), *a.strandChannel(name)) << name;
}

TEST(Blend, MixesStrandColorAndPigmentByTheAmount) {
    const TwoLooks looks = twoLooks({0.1f, 0.2f, 0.3f});
    const StrandSet& a = *looks.a;
    const StrandSet& b = *looks.b;
    ASSERT_GT(std::abs(channelAt(a, "colorR", 0) - channelAt(b, "colorR", 0)), 0.2f);
    for (const double amount : {0.0, 0.5, 1.0}) {
        const StrandsPtr out = blended(looks, [&](ParamSet& p) { p.set("mix", amount); });
        const auto t = static_cast<float>(amount);
        for (std::size_t s = 0; s < 3; ++s) {
            for (const char* name : {"colorR", "colorG", "colorB", kMelaninChannel, kMelaninRednessChannel}) {
                const float x = channelAt(a, name, s), y = channelAt(b, name, s);
                EXPECT_FLOAT_EQ(channelAt(*out, name, s), x + (y - x) * t) << name << " at " << amount;
            }
            // Only b has a roughness: a's strands count as its default.
            EXPECT_FLOAT_EQ(channelAt(*out, kRoughnessChannel, s), 0.25f + (channelAt(b, kRoughnessChannel, s) - 0.25f) * t);
            EXPECT_EQ(channelAt(*out, kClumpIdChannel, s), static_cast<float>(s));  // IDs: a's
        }
        // One color per strand on both sides, an even weight: no per-point colors.
        EXPECT_EQ(out->pointChannel("colorR"), nullptr);
        EXPECT_FLOAT_EQ(out->strandChannelDefault(kRoughnessChannel), 0.25f);
    }
    // The default mode is the look's.
    EXPECT_EQ(OperatorRegistry::instance().create(op::kBlend)->params().getString("include"), "shapeAndLook");
}

// Chance mode: each strand all a or all b, b with the mix's chance (a natural change of color: a
// map's share of the strands another color, not every strand in between).
TEST(Blend, ChanceModePicksWholeStrandsByTheMix) {
    std::vector<float> xs;
    for (int i = 0; i < 400; ++i) xs.push_back(0.01f * static_cast<float>(i));
    const TwoLooks looks = twoLooks(xs);
    const StrandSet& a = *looks.a;
    const StrandSet& b = *looks.b;
    auto picks = [&](double mix, std::int64_t seed) {
        const StrandsPtr out = blended(looks, [&](ParamSet& p) {
            p.set("mode", std::string("chance"));
            p.set("mix", mix);
            p.set("seed", seed);
        });
        std::vector<bool> isB;
        for (std::size_t s = 0; s < a.strandCount(); ++s) {
            const float pick = channelAt(*out, "blend", s);
            EXPECT_TRUE(pick == 0.0f || pick == 1.0f) << s;
            const StrandSet& side = pick == 1.0f ? b : a;
            // The look and the shape of that side, whole.
            for (const char* name : {"colorR", "colorG", "colorB", kMelaninChannel, kMelaninRednessChannel}) {
                EXPECT_FLOAT_EQ(channelAt(*out, name, s), channelAt(side, name, s)) << name << " " << s;
            }
            for (std::size_t k = 0; k < out->strandPointCount(s); ++k) {
                const std::size_t i = out->strandBegin(s) + k;
                EXPECT_LT((out->positions()[i] - side.positions()[i]).length(), 1e-4f) << s << " " << k;
                EXPECT_FLOAT_EQ(out->widths()[i], side.widths()[i]);
            }
            EXPECT_EQ(channelAt(*out, kClumpIdChannel, s), static_cast<float>(s));  // IDs: a's
            isB.push_back(pick == 1.0f);
        }
        EXPECT_EQ(out->pointChannel("colorR"), nullptr);  // a whole strand each: no per-point colors
        return isB;
    };
    const std::vector<bool> some = picks(0.3, 0);
    const auto count = static_cast<double>(std::count(some.begin(), some.end(), true));
    EXPECT_NEAR(count / 400.0, 0.3, 0.06);
    EXPECT_EQ(picks(0.3, 0), some);   // the same strands every time
    EXPECT_NE(picks(0.3, 7), some);   // another seed, others
    const std::vector<bool> more = picks(0.6, 0);
    for (std::size_t s = 0; s < some.size(); ++s) EXPECT_TRUE(!some[s] || more[s]) << s;  // a higher chance keeps those
    for (const bool x : picks(0.0, 0)) EXPECT_FALSE(x);
    for (const bool x : picks(1.0, 0)) EXPECT_TRUE(x);
}

TEST(Blend, APerPointAmountMixesTheColorPerPoint) {
    TwoLooks looks = twoLooks({0.1f, 0.2f});
    auto a = std::make_shared<StrandSet>(*looks.a);
    std::vector<float>& wet = a->addPointChannel("wet");
    for (std::size_t s = 0; s < a->strandCount(); ++s) {
        const std::size_t n = a->strandPointCount(s);
        for (std::size_t k = 0; k < n; ++k) wet[a->strandBegin(s) + k] = static_cast<float>(k) / static_cast<float>(n - 1);
    }
    looks.a = a;
    const StrandsPtr out = blended(looks, [](ParamSet& p) { p.set("mix", attributeMap("wet")); });
    ASSERT_NE(out->pointChannel("colorG"), nullptr);
    const std::array<float, 3> from = strandColors(*looks.a)[1], to = strandColors(*looks.b)[1];
    const std::size_t n = out->strandPointCount(1), begin = out->strandBegin(1);
    float mean = 0.0f;
    for (std::size_t k = 0; k < n; ++k) {
        const float w = wet[begin + k];
        mean += w;
        for (int c = 0; c < 3; ++c) {
            EXPECT_FLOAT_EQ(channelAt(*out, kColorChannels[c], begin + k, true), from[c] + (to[c] - from[c]) * w) << k;
        }
    }
    mean /= static_cast<float>(n);
    // The strand's own color: by its mean weight along it.
    for (int c = 0; c < 3; ++c) EXPECT_NEAR(channelAt(*out, kColorChannels[c], 1), from[c] + (to[c] - from[c]) * mean, 1e-6f);
    EXPECT_NEAR(channelAt(*out, kMelaninChannel, 1),
                channelAt(*looks.a, kMelaninChannel, 1) + (channelAt(*looks.b, kMelaninChannel, 1) - channelAt(*looks.a, kMelaninChannel, 1)) * mean,
                1e-6f);
}

TEST(Blend, TheProfileShowsInTheColorAlongTheStrands) {
    const TwoLooks looks = twoLooks({0.1f, 0.2f});
    const StrandsPtr out = blended(looks, [](ParamSet& p) {
        p.set("mix", 1.0);
        p.set("profile", Ramp::linear(0.0f, 1.0f));
    });
    const std::vector<std::array<float, 3>> points = pointColors(*out);
    ASSERT_EQ(points.size(), out->pointCount());
    const std::size_t root = out->strandBegin(0), tip = root + out->strandPointCount(0) - 1;
    for (int c = 0; c < 3; ++c) {
        EXPECT_FLOAT_EQ(points[root][c], strandColors(*looks.a)[0][c]);  // dry roots
        EXPECT_FLOAT_EQ(points[tip][c], strandColors(*looks.b)[0][c]);   // wet ends
        // Per strand: halfway (the profile's mean along it).
        const float x = strandColors(*looks.a)[0][c], y = strandColors(*looks.b)[0][c];
        EXPECT_NEAR(channelAt(*out, kColorChannels[c], 0), x + (y - x) * 0.5f, 1e-6f);
    }
    EXPECT_EQ(out->strandPoints(0)[0], looks.a->strandPoints(0)[0]);
}

TEST(Blend, ASideWithOnlyStrandColorsSpreadsThemAlongItsPoints) {
    for (const bool aTipped : {true, false}) {
        const TwoLooks looks = twoLooks({0.1f, 0.2f}, aTipped, !aTipped);
        const StrandSet& tipped = aTipped ? *looks.a : *looks.b;
        const StrandSet& plain = aTipped ? *looks.b : *looks.a;
        ASSERT_NE(tipped.pointChannel("colorR"), nullptr);
        ASSERT_EQ(plain.pointChannel("colorR"), nullptr);
        const StrandsPtr out = blended(looks, [](ParamSet& p) { p.set("mix", 0.5); });
        ASSERT_NE(out->pointChannel("colorR"), nullptr);
        for (std::size_t s = 0; s < 2; ++s) {
            const std::array<float, 3> own = strandColors(plain)[s];
            for (std::size_t k = 0; k < out->strandPointCount(s); ++k) {
                const std::size_t i = out->strandBegin(s) + k;
                for (int c = 0; c < 3; ++c) {
                    const float t = channelAt(tipped, kColorChannels[c], i, true);
                    EXPECT_FLOAT_EQ(channelAt(*out, kColorChannels[c], i, true), aTipped ? t + (own[c] - t) * 0.5f : own[c] + (t - own[c]) * 0.5f);
                }
            }
        }
    }
}

TEST(Blend, ASideWithoutHairColorCountsAsItsDefaultLook) {
    const TwoLooks looks = twoLooks({0.1f, 0.2f}, false, false, false);
    ASSERT_EQ(looks.a->strandChannel("colorR"), nullptr);
    const std::array<float, 3> fallback = defaultHairColor();
    const StrandsPtr dry = blended(looks, [](ParamSet& p) { p.set("mix", 0.0); });
    const StrandsPtr wet = blended(looks, [](ParamSet& p) { p.set("mix", 1.0); });
    for (std::size_t s = 0; s < 2; ++s) {
        for (int c = 0; c < 3; ++c) {
            EXPECT_FLOAT_EQ(channelAt(*dry, kColorChannels[c], s), fallback[c]);
            EXPECT_FLOAT_EQ(channelAt(*wet, kColorChannels[c], s), channelAt(*looks.b, kColorChannels[c], s));
        }
        EXPECT_FLOAT_EQ(channelAt(*dry, kMelaninChannel, s), kDefaultMelanin);
        EXPECT_FLOAT_EQ(channelAt(*dry, kMelaninRednessChannel, s), kDefaultMelaninRedness);
        EXPECT_FLOAT_EQ(channelAt(*wet, kMelaninChannel, s), channelAt(*looks.b, kMelaninChannel, s));
    }
    // Neither side colored: no color appears.
    const TwoLooks plain{looks.a, looks.a};
    EXPECT_EQ(blended(plain, [](ParamSet& p) { p.set("mix", 0.5); })->strandChannel("colorR"), nullptr);
}

#if GROOMLAB_HAS_TBB
TEST(Blend, OneThreadAndManyMixTheSameLook) {
    std::vector<float> xs;
    for (int i = 0; i < 3000; ++i) xs.push_back(0.001f * static_cast<float>(i));
    const TwoLooks looks = twoLooks(xs, false, true);
    auto run = [&] {
        return blended(looks, [](ParamSet& p) {
            p.set("mix", 0.7);
            p.set("profile", Ramp::linear(0.0f, 1.0f));
        });
    };
    const StrandsPtr many = run();
    StrandsPtr one;
    tbb::task_arena single(1);
    single.execute([&] { one = run(); });
    EXPECT_EQ(one->positions(), many->positions());
    EXPECT_EQ(one->widths(), many->widths());
    for (const std::string& name : many->strandChannelNames()) EXPECT_EQ(*one->strandChannel(name), *many->strandChannel(name)) << name;
    for (const std::string& name : many->pointChannelNames()) EXPECT_EQ(*one->pointChannel(name), *many->pointChannel(name)) << name;
}
#endif

#if GROOMLAB_HAS_TBB
TEST(Look, OneThreadAndManyGiveTheSameKeptWork) {
    // What is kept between evaluations and what is built side by side (a relaxed Scatter's roots,
    // Interpolate's binding and its rebinding after a dab, the guide hierarchy level by level, the
    // kd-trees): one thread and many make the same strands, frame after frame.
    const auto sphere = test::makeSphere(30, 60, 1.0f);
    auto rest = std::make_shared<ScalpMesh>(*sphere);
    rest->setRestPoints(sphere->points());
    PartSet parts;
    parts.parts.push_back(PartSet::fromPoints("p", {Vec3f(-0.6f, 0.8f, 0.0f).normalized(), Vec3f(0, 1, 0),
                                                    Vec3f(0.6f, 0.8f, 0.1f).normalized()}, *sphere));
    GuideHierarchy base;
    const GroupId primary = base.addGroup("primary");
    Rng rng(3);
    for (int i = 0; i < 150; ++i) {
        const Vec3f n = Vec3f(rng.uniform(-1, 1), rng.uniform(0, 1), rng.uniform(-1, 1)).normalized();
        base.addGuide(primary, test::straightCurve(n, n * 0.6f + Vec3f(0.1f, -0.2f, 0), 10));
    }
    base.evaluate(sphere.get());
    ChildGenerationParams children;
    children.count = 4;
    base.generateChildren(primary, "children", children);
    const std::string graph = R"({"version": 1, "output": "clump", "nodes": [
        {"name": "scalp", "type": "Scalp"}, {"name": "guides", "type": "Guides"},
        {"name": "scatter", "type": "Scatter", "params": {"density": 1500.0, "randomness": 0.3}},
        {"name": "interp", "type": "Interpolate"},
        {"name": "clump", "type": "Clump", "params": {"strength": 0.6, "count": 60}}],
      "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"},
                      {"from": "scatter", "to": "interp", "input": "strands"},
                      {"from": "guides", "to": "interp", "input": "guides"},
                      {"from": "scalp", "to": "interp", "input": "scalp"},
                      {"from": "interp", "to": "clump", "input": "strands"}]})";
    auto run = [&] {
        GraphDocument doc = loadGraphJson(graph);
        GuideHierarchy h = base;
        std::vector<StrandsPtr> frames;
        BrushSettings brush;
        brush.radius = 0.3f;
        brush.level = 0;
        brush.propagate = true;
        for (int frame = 0; frame < 3; ++frame) {
            std::vector<Vec3f> points = sphere->points();
            for (Vec3f& p : points) p = Vec3f(p.x * (1.0f + 0.03f * static_cast<float>(frame)), p.y, p.z);
            const auto scalp = std::make_shared<const ScalpMesh>(rest->withPoints(std::move(points)));
            if (frame == 2) applyBrushStroke(h, scalp.get(), brush, {{0.0f, 1.2f, 0.0f}, {0.1f, 1.2f, 0.0f}});
            auto evaluated = std::make_shared<GuideHierarchy>(h);
            evaluated->evaluate(scalp.get());
            ExternalInputs ext;
            setGroomExternals(ext, scalp, nullptr, evaluated, std::make_shared<const PartLines>(parts, *scalp));
            EvalContext ctx;
            ctx.previewDensity = 0.5f;
            ctx.externals = &ext;
            frames.push_back(doc.graph.evaluateStrands(doc.output, ctx));
        }
        return frames;
    };
    const std::vector<StrandsPtr> many = run();
    std::vector<StrandsPtr> one;
    tbb::task_arena single(1);
    single.execute([&] { one = run(); });
    ASSERT_EQ(one.size(), many.size());
    for (std::size_t f = 0; f < many.size(); ++f) {
        ASSERT_TRUE(one[f] && many[f]);
        ASSERT_GT(many[f]->strandCount(), 5000u);
        EXPECT_EQ(one[f]->ids(), many[f]->ids()) << "frame " << f;
        EXPECT_EQ(one[f]->positions(), many[f]->positions()) << "frame " << f;
        for (const std::string& name : many[f]->strandChannelNames()) {
            EXPECT_EQ(*one[f]->strandChannel(name), *many[f]->strandChannel(name)) << name;
        }
    }
}
#endif

TEST(Flyaway, ASecondKeepsTheFirstsStrays) {
    std::vector<float> xs;
    for (int i = 0; i < 300; ++i) xs.push_back(0.003f * static_cast<float>(i));
    const StrandsPtr once = valueAs<StrandsPtr>(applyOp(op::kFlyaway, {StrandsPtr(uprights(xs))}, [](ParamSet& p) {
        p.set("fraction", 0.2);
        p.set("seed", std::int64_t{1});
    }));
    const StrandsPtr twice = valueAs<StrandsPtr>(applyOp(op::kFlyaway, {once}, [](ParamSet& p) {
        p.set("fraction", 0.2);
        p.set("seed", std::int64_t{2});
    }));
    const std::vector<float>& first = *once->strandChannel("flyaway");
    const std::vector<float>& both = *twice->strandChannel("flyaway");
    std::size_t before = 0, after = 0;
    for (std::size_t s = 0; s < xs.size(); ++s) {
        if (first[s] > 0.0f) EXPECT_EQ(both[s], 1.0f) << s;
        before += first[s] > 0.0f;
        after += both[s] > 0.0f;
    }
    EXPECT_GT(before, 20u);
    EXPECT_GT(after, before + 20u);
}

TEST(Merge, CardsAndInstancesFromANodeUpstreamOfBothSidesAreKeptOnce) {
    auto base = std::make_shared<StrandSet>(*uprights({0.1f, 0.2f}));
    base->addCardLayer(std::make_shared<CardMesh>());
    auto upstream = std::make_shared<InstanceSet>();
    const std::uint32_t bead = upstream->prototypeIndex("bead");
    upstream->instances.push_back({bead, 100, 1});
    upstream->instances.push_back({bead, 101, 2});
    base->setInstances(upstream);
    // Two branches of it: b moved, and with an Instance node of its own after the shared one.
    auto b = std::make_shared<StrandSet>(*base);
    for (Vec3f& p : b->mutablePositions()) p.x += 1.0f;
    auto more = std::make_shared<InstanceSet>(*upstream);
    more->instances.push_back({more->prototypeIndex("burr"), 101, 3});
    b->setInstances(more);

    const StrandsPtr out = merged(base, b);
    ASSERT_EQ(out->strandCount(), 4u);
    EXPECT_EQ(out->cardLayers().size(), 1u);
    ASSERT_TRUE(out->instances());
    ASSERT_EQ(out->instances()->size(), 3u);  // the shared two once, and b's own
    EXPECT_EQ(out->instances()->prototypes, (std::vector<std::string>{"bead", "burr"}));
    // b's own sits on b's strand 101, which Merge renamed: it follows.
    const auto& own = out->instances()->instances.back();
    EXPECT_EQ(own.strand, out->ids()[3]);
    EXPECT_NE(own.strand, 101u);
    const auto placed = out->instances()->resolve(*out);
    ASSERT_EQ(placed.size(), 3u);
    EXPECT_GT(placed.back().origin.x, 1.0f);  // on b's (moved) strand

    // The very same set on both sides: once.
    auto same = std::make_shared<StrandSet>(*base);
    EXPECT_EQ(merged(base, same)->instances(), base->instances());
    // Separate cards and instances on each side: both kept.
    auto separate = std::make_shared<StrandSet>(*uprights({0.5f}));
    separate->addCardLayer(std::make_shared<CardMesh>());
    auto own2 = std::make_shared<InstanceSet>();
    own2->instances.push_back({own2->prototypeIndex("bead"), 100, 9});
    separate->setInstances(own2);
    const StrandsPtr both = merged(base, separate);
    EXPECT_EQ(both->cardLayers().size(), 2u);
    EXPECT_EQ(both->instances()->size(), 3u);
}

TEST(ToGuides, PointChannelsBecomeLayersAndToStrandsBringsThemBack) {
    auto in = uprights({0.1f, 0.3f}, 5);
    in->addPointChannel("band") = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f};
    const GuidesPtr guides = valueAs<GuidesPtr>(applyOp(op::kToGuides, {StrandsPtr(in)}));
    ASSERT_EQ(guides->size(), 2u);
    EXPECT_EQ(guides->guides()[1].pointAttributes.at("band"), (std::vector<float>{1.0f, 0.0f, 1.0f, 0.0f, 1.0f}));

    // Back at the guides' own points: the same values.
    const StrandsPtr back = valueAs<StrandsPtr>(applyOp(op::kToStrands, {guides}));
    ASSERT_TRUE(back->pointChannel("band"));
    EXPECT_EQ(*back->pointChannel("band"), *in->pointChannel("band"));

    // Resampled to 8 segments: the layer follows by arc length (the first guide's ramp stays a ramp).
    const StrandsPtr fine = valueAs<StrandsPtr>(
        applyOp(op::kToStrands, {guides}, [](ParamSet& p) { p.set("segments", std::int64_t{8}); }));
    const std::vector<float>& band = *fine->pointChannel("band");
    ASSERT_EQ(band.size(), 18u);
    for (std::size_t k = 0; k < 9; ++k) EXPECT_NEAR(band[k], static_cast<float>(k) / 8.0f, 1e-5f);
}

TEST(Width, LeavesThePointsShared) {
    auto in = uprights({0.1f, 0.2f});
    const StrandsPtr out = valueAs<StrandsPtr>(applyOp(op::kWidth, {StrandsPtr(in)}));
    EXPECT_EQ(out->positions().data(), in->positions().data());  // widths written, points not cloned
    EXPECT_NEAR(out->widths()[0], 0.007f, 0.2f * 0.007f + 1e-6f);  // (the default width, varied up to a fifth)
}

TEST(Bend, AlongTheNormalNegativeAnglesStopAtTheScalp) {
    const auto plane = test::makePlane(4);
    auto in = std::make_shared<StrandSet>();
    const StrandRoot root{0, 0.3f, 0.3f};
    const Vec3f base = plane->position(root);
    in->addStrand(1, test::straightCurve(base, Vec3f(0.3f, 1.0f, 0.0f).normalized(), 4), {}, root);
    const StrandsPtr down = valueAs<StrandsPtr>(
        applyOp(op::kBend, {StrandsPtr(in)}, [](ParamSet& p) {
            p.set("angle", -120.0);
            p.set("end", 0.0);
        }, plane));
    const Vec3f* pts = down->strandPoints(0);
    for (std::size_t k = 0; k < 5; ++k) EXPECT_GE(pts[k].y, -1e-5f) << k;  // never through the plane
    EXPECT_NEAR(pts[4].y, 0.0f, 1e-4f);                                     // laid onto it
    EXPECT_NEAR((pts[4] - pts[0]).length(), 1.0f, 1e-4f);                   // shape kept
    // Up still stops at standing straight.
    const StrandsPtr up = valueAs<StrandsPtr>(
        applyOp(op::kBend, {StrandsPtr(in)}, [](ParamSet& p) {
            p.set("angle", 90.0);
            p.set("end", 0.0);
        }, plane));
    EXPECT_NEAR(up->strandPoints(0)[4].x - base.x, 0.0f, 1e-4f);
}

TEST(Interpolate, PowerZeroLeavesOutGuidesOutOfReach) {
    // Three guides close together pointing up, one far off pointing sideways; a strand
    // among the three is out of the far one's reach and follows the three alone.
    auto guides = std::make_shared<GuideSet>();
    std::uint64_t id = 1;
    for (float x : {0.1f, 0.15f, 0.2f}) guides->add(id++, test::straightCurve({x, 0, 0.5f}, {0, 1, 0}));
    guides->add(id++, test::straightCurve({0.9f, 0, 0.5f}, {1, 0, 0}));
    const StrandsPtr out = valueAs<StrandsPtr>(
        applyOp(op::kInterpolate, {StrandsPtr(uprights({0.12f})), GuidesPtr(guides), Value{}}, [](ParamSet& p) {
            p.set("power", 0.0);
            p.set("neighbors", std::int64_t{2});
            p.set("reach", 1.0);
        }));
    const Vec3f* pts = out->strandPoints(0);
    EXPECT_NEAR(pts[4].x, 0.12f, 1e-4f);
    EXPECT_NEAR(pts[4].y, 1.0f, 1e-4f);
}


TEST(Clump, WithoutCentersPicksItsOwn) {
    // No centers input: about `count` centers picked among the strands, so a Clump alone clumps;
    // clumpId written either way (-1 for every strand with count 0).
    LookGraph lg;
    const NodeId clump = lg.add(op::kClump, lg.scatter);
    lg.g.node(clump).params().set("packing", 0.0);  // (onto the axis itself: no lock's thickness)
    lg.g.node(clump).params().set("count", std::int64_t{12});
    const StrandsPtr before = lg.eval(lg.scatter);
    const StrandsPtr out = lg.eval(clump);
    const auto* ids = out->strandChannel("clumpId");
    ASSERT_NE(ids, nullptr);
    std::set<int> clumps;
    for (const float id : *ids) clumps.insert(static_cast<int>(id));
    EXPECT_GE(clumps.size(), 6u);
    EXPECT_LE(clumps.size(), 17u);  // (a few more than the count on a small plane: its edges)
    EXPECT_EQ(clumps.count(-1), 0u);  // every strand in a clump
    EXPECT_GT(maxDisplacement(*before, *out), 0.01f);
    // The tips of one clump's strands drew together: closer than they were.
    float was = 0.0f, now = 0.0f;
    for (std::size_t s = 1; s < out->strandCount(); ++s) {
        if ((*ids)[s] != (*ids)[0]) continue;
        const std::size_t n = out->strandPointCount(s);
        was += (before->strandPoints(s)[n - 1] - before->strandPoints(0)[n - 1]).length();
        now += (out->strandPoints(s)[n - 1] - out->strandPoints(0)[n - 1]).length();
    }
    EXPECT_LT(now, 0.6f * was);
    // Version 1 (its centers among the strands, as saved before), at randomness 0 (each center its
    // even strand, by its ID, the strands clumping by its root): the same strands as guides on its
    // centers input, the same clumps. (Version 2's centers lie on the scalp between the strands:
    // ClumpCenters.AsManyClumpsAsTheCountAsksOnTheScalp.)
    lg.g.node(clump).setNodeVersion(1);
    lg.g.node(clump).params().set("randomness", 0.0);
    const StrandsPtr evenOut = lg.eval(clump);
    ids = evenOut->strandChannel("clumpId");
    const GuidesPtr picked = ownCenters(lg, clump);
    ASSERT_GT(picked->size(), 0u);
    lg.ext.set("guides", picked, picked->contentHash());
    const NodeId guides = lg.g.addNode(op::kGuides);
    const NodeId fed = lg.add(op::kClump, lg.scatter);
    lg.g.node(fed).params().set("packing", 0.0);  // (onto the axis itself: no lock's thickness)
    lg.g.connect(guides, fed, 1);
    lg.g.node(fed).params().set("centersFrom", std::string("inputPoints"));
    lg.g.node(fed).setNodeVersion(3);  // (the length kept as the version 1 node keeps it: version 4 walks along the pull)
    const StrandsPtr same = lg.eval(fed);
    EXPECT_EQ(maxDisplacement(*same, *evenOut), 0.0f);
    EXPECT_EQ(*same->strandChannel("clumpId"), *ids);
    lg.g.node(clump).setNodeVersion(2);
    // centersFrom decides, never the link: a Clump saved before version 4 picking leaves linked
    // centers (a note says how to use them), and an input mode with nothing linked clumps nothing
    // (a note says what to change).
    lg.g.node(clump).params().set("count", std::int64_t{5});
    lg.g.node(fed).params() = lg.g.node(clump).params();  // centersFrom pick, as the clump's
    lg.g.node(fed).setNodeVersion(2);  // (version 4 shapes its clumps by linked centers)
    EXPECT_EQ(lg.eval(fed)->contentHash(), lg.eval(clump)->contentHash());
    const auto noteOf = [&](NodeId node) {
        const auto it = lg.g.lastNotes().find(node);
        return it == lg.g.lastNotes().end() ? std::string() : it->second;
    };
    EXPECT_NE(noteOf(fed).find("saved before version 4"), std::string::npos) << noteOf(fed);
    lg.g.disconnect(fed, 1);
    lg.g.node(fed).params().set("centersFrom", std::string("inputCurves"));
    EXPECT_EQ(maxDisplacement(*before, *lg.eval(fed)), 0.0f);
    EXPECT_NE(noteOf(fed).find("connect centers"), std::string::npos) << noteOf(fed);
    lg.g.node(clump).params().set("count", std::int64_t{12});
    // None picked: the strands as they came, each in no clump.
    lg.g.node(clump).params().set("count", std::int64_t{0});
    const StrandsPtr none = lg.eval(clump);
    EXPECT_EQ(maxDisplacement(*before, *none), 0.0f);
    ASSERT_NE(none->strandChannel("clumpId"), nullptr);
    for (const float id : *none->strandChannel("clumpId")) EXPECT_EQ(id, -1.0f);
}

TEST(Clump, UpstreamClumpMakesSmallerClumpsInsideTheBigOnes) {
    // Issue #115: a big Clump, then a small one of centersFrom upstreamClump: the small clumps lie
    // inside the big ones (never two big clumps' strands in one small clump), more of them, the big
    // clumps' numbers kept, and each small clump draws its strands closer together still.
    LookGraph lg;
    const NodeId big = lg.add(op::kClump, lg.scatter);
    lg.g.node(big).params().set("count", std::int64_t{6});
    const NodeId small = lg.add(op::kClump, big);
    lg.g.node(small).params().set("count", std::int64_t{40});
    lg.g.node(small).params().set("clumpChannel", std::string("subClumpId"));
    lg.g.node(small).params().set("centersFrom", std::string("upstreamClump"));
    const StrandsPtr bigOut = lg.eval(big);
    const StrandsPtr out = lg.eval(small);
    const auto* bigIds = out->strandChannel("clumpId");
    const auto* subIds = out->strandChannel("subClumpId");
    ASSERT_NE(bigIds, nullptr);
    ASSERT_NE(subIds, nullptr);
    EXPECT_EQ(*bigIds, *bigOut->strandChannel("clumpId")) << "the big clumps' numbers kept";
    auto crossing = [&](const std::vector<float>& sub) {
        std::map<int, std::set<int>> bigsOf;
        for (std::size_t s = 0; s < sub.size(); ++s) {
            if (sub[s] >= 0.0f) bigsOf[static_cast<int>(sub[s])].insert(static_cast<int>((*bigIds)[s]));
        }
        std::size_t across = 0;
        for (const auto& [id, bigs] : bigsOf) across += bigs.size() > 1;
        return std::make_pair(across, bigsOf.size());
    };
    const auto [across, subs] = crossing(*subIds);
    EXPECT_EQ(across, 0u) << "a small clump takes strands of two big clumps";
    std::set<int> bigs(bigIds->begin(), bigIds->end());
    EXPECT_GT(subs, bigs.size()) << "no more clumps than the big ones";
    EXPECT_GT(maxDisplacement(*bigOut, *out), 0.001f);
    // Plain pick (the same count) clumps across the big clumps: the mode is what keeps them inside.
    lg.g.node(small).params().set("centersFrom", std::string("pick"));
    EXPECT_GT(crossing(*lg.eval(small)->strandChannel("subClumpId")).first, 0u);
    // Its clumpChannel the upstream's own: that one's numbers stay (a note says to name another).
    lg.g.node(small).params().set("centersFrom", std::string("upstreamClump"));
    lg.g.node(small).params().set("clumpChannel", std::string("clumpId"));
    EXPECT_EQ(*lg.eval(small)->strandChannel("clumpId"), *bigOut->strandChannel("clumpId"));
    const auto note = lg.g.lastNotes().find(small);
    ASSERT_NE(note, lg.g.lastNotes().end());
    EXPECT_NE(note->second.find("subClumpId"), std::string::npos) << note->second;
}

TEST(Clump, AfterABraidItClumpsAlongEachSectionOfEachBraid) {
    // A Clump after a Braid (centersFrom upstreamClump, upstreamChannel braidSection): clumps
    // along each section of each braid, never two braids' (nor two sections') strands in one clump,
    // though sections are numbered within their braid (braidSection read with braidId).
    std::vector<float> xs;
    for (int i = 0; i < 72; ++i) xs.push_back((static_cast<float>(i) + 0.5f) / 72.0f);
    auto in = uprights(xs);
    std::vector<float>& braidIds = in->addStrandChannel("braidId", -1.0f);
    std::vector<float>& sections = in->addStrandChannel("braidSection", -1.0f);
    for (std::size_t i = 0; i < xs.size(); ++i) {
        braidIds[i] = static_cast<float>((i / 2) % 2);  // the two braids' strands side by side
        sections[i] = static_cast<float>(i % 3);
    }
    auto op = OperatorRegistry::instance().create(op::kClump);
    op->params().set("count", std::int64_t{8});
    op->params().set("centersFrom", std::string("upstreamClump"));
    op->params().set("upstreamChannel", std::string("braidSection"));
    auto mixed = [&](const StrandsPtr& out) {
        std::map<int, std::set<std::pair<int, int>>> groupsOf;
        const std::vector<float>& ids = *out->strandChannel("clumpId");
        for (std::size_t s = 0; s < ids.size(); ++s) {
            if (ids[s] >= 0.0f) groupsOf[static_cast<int>(ids[s])].insert({static_cast<int>(braidIds[s]), static_cast<int>(sections[s])});
        }
        std::size_t across = 0;
        for (const auto& [id, groups] : groupsOf) across += groups.size() > 1;
        return std::make_pair(across, groupsOf.size());
    };
    const StrandsPtr out = valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value{}}));
    ASSERT_TRUE(out);
    const auto [across, clumps] = mixed(out);
    EXPECT_EQ(across, 0u) << "a clump takes strands of two braids' sections";
    EXPECT_GE(clumps, 6u) << "every section of each braid clumped";
    // The section number alone would join the two braids' sections of the same number.
    op->params().set("upstreamChannel", std::string("braidId"));
    const StrandsPtr byBraid = valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value{}}));
    EXPECT_GT(mixed(byBraid).first, 0u) << "braidId alone: across a braid's sections";
    op->params().set("centersFrom", std::string("pick"));
    const StrandsPtr picked = valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value{}}));
    EXPECT_GT(mixed(picked).first, 0u) << "pick clumps across the braids";
}

TEST(Clump, AfterABraidItsClumpsGatherAcrossEachSectionAndKeepInsideItsTube) {
    // A Clump after a Braid (upstreamClump by braidSection, pastTip fit): a braided strand's point
    // gathers toward its center's point at the same spot along the braid (the same share of its
    // points), so every woven point stays inside its section's tube there (no farther from the
    // section's middle than its farthest strand was) and the clumps gather across it, the locks
    // spreading out to keep the tube as thick as it came (keepTubeThickness).
    BraidScene scene("three");
    const NodeId clump = scene.lg.add(op::kClump, scene.braid);
    ParamSet& p = scene.lg.g.node(clump).params();
    p.set("centersFrom", std::string("upstreamClump"));
    p.set("upstreamChannel", std::string("braidSection"));
    p.set("count", std::int64_t{400});
    p.set("strength", 1.0);
    p.set("profile", Ramp::constant(0.9f));
    const StrandsPtr before = scene.lg.eval(scene.braid);
    auto inTube = [&](const std::string& pastTip, float* gathered, float* thick = nullptr) {
        p.set("pastTip", pastTip);
        const StrandsPtr after = scene.lg.eval(clump);
        const std::vector<float>& braid = *before->strandChannel("braidId");
        const std::vector<float>& section = *before->strandChannel("braidSection");
        const std::vector<float>& woven = *before->pointChannel("braidWoven");
        const std::vector<float>& tail = *before->pointChannel("braidTail");
        const std::vector<float>& ids = *after->strandChannel("clumpId");
        std::map<std::pair<int, int>, std::vector<std::size_t>> groups;
        for (std::size_t s = 0; s < before->strandCount(); ++s) {
            if (braid[s] >= 0.0f) groups[{static_cast<int>(braid[s]), static_cast<int>(section[s])}].push_back(s);
        }
        std::size_t points = 0, outside = 0;
        double spreadBefore = 0.0, spreadAfter = 0.0;
        double thickBefore = 0.0, thickAfter = 0.0;  // woven points' squared offsets from their section's middle
        for (const auto& [key, members] : groups) {
            const std::size_t n = before->strandPointCount(members.front());
            for (std::size_t i = 1; i < n; ++i) {
                Vec3f middle;
                for (const std::size_t s : members) middle = middle + before->strandPoints(s)[i] / static_cast<float>(members.size());
                float radius = 0.0f;
                for (const std::size_t s : members) radius = std::max(radius, (before->strandPoints(s)[i] - middle).length());
                std::map<float, std::pair<Vec3f, Vec3f>> clumpMiddles;  // per clump: its points' sums before and after
                for (const std::size_t s : members) {
                    if (before->strandPointCount(s) != n) continue;
                    const std::size_t at = before->strandBegin(s) + i;
                    if (woven[at] < 0.99f || tail[at] > 0.01f) continue;
                    ++points;
                    if ((after->strandPoints(s)[i] - middle).length() > 1.02f * radius + 1e-5f) ++outside;
                    thickBefore += (before->strandPoints(s)[i] - middle).dot(before->strandPoints(s)[i] - middle);
                    thickAfter += (after->strandPoints(s)[i] - middle).dot(after->strandPoints(s)[i] - middle);
                    auto& m = clumpMiddles[ids[s]];
                    m.first = m.first + before->strandPoints(s)[i];
                    m.second = m.second + after->strandPoints(s)[i];
                }
                for (const std::size_t s : members) {
                    const std::size_t at = before->strandBegin(s) + i;
                    if (before->strandPointCount(s) != n || woven[at] < 0.99f || tail[at] > 0.01f) continue;
                    std::size_t count = 0;
                    for (const std::size_t o : members) count += ids[o] == ids[s];
                    const auto& m = clumpMiddles[ids[s]];
                    spreadBefore += (before->strandPoints(s)[i] - m.first / static_cast<float>(count)).length();
                    spreadAfter += (after->strandPoints(s)[i] - m.second / static_cast<float>(count)).length();
                }
            }
        }
        EXPECT_GT(points, 1000u);
        if (gathered) *gathered = static_cast<float>(spreadAfter / std::max(spreadBefore, 1e-12));
        if (thick) *thick = static_cast<float>(std::sqrt(thickAfter / std::max(thickBefore, 1e-12)));
        return static_cast<float>(outside) / static_cast<float>(std::max<std::size_t>(points, 1));
    };
    float gathered = 1.0f, thick = 0.0f;
    EXPECT_LT(inTube("fit", &gathered, &thick), 0.002f) << "woven points out of their section's tube";
    EXPECT_LT(gathered, 0.3f) << "the clumps gather across their section";
    EXPECT_GT(thick, 0.9f) << "the tubes shrink onto their locks";
    EXPECT_GT(inTube("extend", nullptr), 0.02f) << "by length from the root, strands leave their tube";
}

TEST(Clump, PastTipNearestKeepsAStrandWithTheStretchOfItsCenterItWindsWith) {
    // A strand winding with its center (a braid's section, a rope's ply) but longer before it
    // joins it (gathered from farther out): by its share of its length (fit) its points are pulled
    // to stretches of the center turns away (across the braid); pastTip nearest walks along the
    // center with the strand, each point pulled to the center's nearest point beside it.
    constexpr float kTurns = 6.0f, kHeight = 2.0f;
    auto helix = [&](float r, float y) {
        const float a = 6.2831853f * kTurns * y / kHeight;
        return Vec3f(r * std::cos(a), y, r * std::sin(a));
    };
    std::vector<Vec3f> center;
    for (int k = 0; k <= 240; ++k) center.push_back(helix(0.05f, kHeight * static_cast<float>(k) / 240.0f));
    auto centers = std::make_shared<GuideSet>();
    centers->add(1, center);
    std::vector<Vec3f> strand;
    for (int k = 0; k < 30; ++k) strand.push_back(Vec3f(0.15f + 0.03f * static_cast<float>(k), 0.0f, 0.0f));  // out
    for (int k = 30; k > 0; --k) strand.push_back(Vec3f(0.15f + 0.03f * static_cast<float>(k), 0.0f, 0.001f));  // and back
    for (int k = 0; k <= 300; ++k) strand.push_back(helix(0.15f, kHeight * static_cast<float>(k) / 300.0f));
    auto strands = std::make_shared<StrandSet>();
    strands->addStrand(1, strand);
    auto clump = OperatorRegistry::instance().create(op::kClump);
    clump->params().set("keepLength", false);  // (as saved before keepLength)
    clump->params().set("strength", 1.0);
    clump->params().set("profile", Ramp::constant(1.0f));
    clump->params().set("centersFrom", std::string("inputCurves"));
    auto worstSlide = [&](const std::string& pastTip) {
        clump->params().set("pastTip", pastTip);
        const StrandsPtr out = valueAs<StrandsPtr>(clump->evaluate(EvalContext{}, {Value(StrandsPtr(strands)), Value(GuidesPtr(centers))}));
        float worst = 0.0f;
        for (std::size_t i = 60; i < strand.size(); ++i) {  // (the winding part)
            const Vec3f q = out->strandPoints(0)[i];
            EXPECT_LT(std::hypot(q.x, q.z), 0.06f) << pastTip << ": onto the center";
            worst = std::max(worst, std::abs(q.y - strand[i].y));
        }
        return worst;
    };
    EXPECT_LT(worstSlide("nearest"), 0.06f) << "nearest: beside where it was (a turn is 0.33 high)";
    EXPECT_GT(worstSlide("fit"), 0.2f) << "fit: pulled turns along the center";
}

TEST(Clump, UpstreamClumpCurvesShapesClumpsInsideEachUpstreamClump) {
    // centersFrom upstreamClumpCurves: the curves linked to centers shape the clumps, each strand
    // gathering only toward a curve inside its own upstream clump (here a braid's section), never
    // across; inputCurves alone pulls across them.
    std::vector<float> xs;
    for (int i = 0; i < 72; ++i) xs.push_back((static_cast<float>(i) + 0.5f) / 72.0f);
    auto in = uprights(xs);
    std::vector<float>& braidIds = in->addStrandChannel("braidId", -1.0f);
    std::vector<float>& sections = in->addStrandChannel("braidSection", -1.0f);
    for (std::size_t i = 0; i < xs.size(); ++i) {
        braidIds[i] = static_cast<float>((i / 2) % 2);
        sections[i] = static_cast<float>(i % 3);
    }
    auto centers = std::make_shared<GuideSet>();
    for (int c = 0; c < 18; ++c) {
        const float x = (static_cast<float>(c) + 0.5f) / 18.0f;
        centers->add(static_cast<GuideId>(c + 1), test::straightCurve({x, 0.0f, 0.5f}, {0, 1, 0}, 4));
    }
    auto op = OperatorRegistry::instance().create(op::kClump);
    op->params().set("centersFrom", std::string("upstreamClumpCurves"));
    op->params().set("upstreamChannel", std::string("braidSection"));
    auto mixed = [&](const StrandsPtr& out) {
        std::map<int, std::set<std::pair<int, int>>> groupsOf;
        const std::vector<float>& ids = *out->strandChannel("clumpId");
        for (std::size_t s = 0; s < ids.size(); ++s) {
            if (ids[s] >= 0.0f) groupsOf[static_cast<int>(ids[s])].insert({static_cast<int>(braidIds[s]), static_cast<int>(sections[s])});
        }
        std::size_t across = 0;
        for (const auto& [id, groups] : groupsOf) across += groups.size() > 1;
        return std::make_pair(across, groupsOf.size());
    };
    const StrandsPtr out = valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value(GuidesPtr(centers))}));
    ASSERT_TRUE(out);
    const auto [across, clumps] = mixed(out);
    EXPECT_EQ(across, 0u) << "a curve's clump takes strands of two braids' sections";
    EXPECT_GE(clumps, 6u);
    op->params().set("centersFrom", std::string("inputCurves"));
    EXPECT_GT(mixed(valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value(GuidesPtr(centers))}))).first, 0u);
}

TEST(Clump, PickingTakesEachAxisFromTheCurveRootedNearest) {
    // Picking with centers linked (version 4): as many clumps as it picks, each along the centers
    // input's curve rooted nearest, moved to it: two leaning curves lean every clump. A Clump
    // saved before version 4: upright, the hair's own.
    std::vector<float> xs;
    for (int i = 0; i < 60; ++i) xs.push_back((static_cast<float>(i) + 0.5f) / 60.0f);
    auto in = uprights(xs);
    auto centers = std::make_shared<GuideSet>();
    const Vec3f lean = Vec3f(0.6f, 0.8f, 0.0f);
    centers->add(1, test::straightCurve({0.25f, 0.0f, 0.5f}, lean, 4));
    centers->add(2, test::straightCurve({0.75f, 0.0f, 0.5f}, lean, 4));
    auto op = OperatorRegistry::instance().create(op::kClump);
    op->params().set("count", std::int64_t{8});
    op->params().set("strength", 1.0);
    op->params().set("profile", Ramp::constant(1.0f));
    op->params().set("packing", 0.0);
    auto run = [&] { return valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value(GuidesPtr(centers))})); };
    auto meanLean = [&](const StrandsPtr& out) {
        double sum = 0.0;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            sum += out->strandPoints(s)[out->strandPointCount(s) - 1].x - out->strandPoints(s)[0].x;
        }
        return sum / static_cast<double>(out->strandCount());
    };
    const StrandsPtr leaned = run();
    ASSERT_TRUE(leaned);
    EXPECT_GT(meanLean(leaned), 0.45) << "each clump along a leaning curve";
    const std::vector<float>& ids = *leaned->strandChannel("clumpId");
    EXPECT_GT(std::set<float>(ids.begin(), ids.end()).size(), 4u) << "as many clumps as it picks, not one per curve";
    op->setNodeVersion(3);
    EXPECT_LT(std::abs(meanLean(run())), 0.05) << "saved before version 4: the centers input left";
}

TEST(Clump, WithinEveryGroupPicksClumpsOfItsOwn) {
    // within (version 4): each group picks its own clumps, at least one, so a group too small for
    // one at the spacing still clumps, and no clump takes two groups' strands.
    std::vector<float> xs;
    for (int i = 0; i < 60; ++i) xs.push_back((static_cast<float>(i) + 0.5f) / 60.0f);
    auto in = uprights(xs);
    std::vector<float>& locks = in->addStrandChannel("lockId", -1.0f);
    for (std::size_t i = 0; i < xs.size(); ++i) locks[i] = i >= 58 ? 3.0f : static_cast<float>(i / 20);
    auto op = OperatorRegistry::instance().create(op::kClump);
    op->params().set("count", std::int64_t{6});
    op->params().set("within", std::string("lockId"));
    const StrandsPtr out = valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value{}}));
    ASSERT_TRUE(out);
    const std::vector<float>& ids = *out->strandChannel("clumpId");
    std::map<float, std::set<float>> locksOf;
    for (std::size_t s = 0; s < ids.size(); ++s) {
        EXPECT_GE(ids[s], 0.0f) << "strand " << s << " in no clump";
        locksOf[ids[s]].insert(locks[s]);
    }
    for (const auto& [id, inLocks] : locksOf) EXPECT_EQ(inLocks.size(), 1u) << "clump " << id << " across groups";
    EXPECT_EQ(ids[58], ids[59]) << "the two-strand group one clump";
}

TEST(Clump, ClumpByCentersShapesAClumpAtEachCurveAndPointsFollowTheHair) {
    // clumpBy centers (version 4): a clump at each center. Curves shape their clumps (as
    // inputCurves); within keeps each inside its group (as upstreamClumpCurves). Centers that are
    // points (no two points apart: a Scatter of length 0) only place clumps, each following the
    // hair (as inputPoints), whatever their length was.
    std::vector<float> xs;
    for (int i = 0; i < 72; ++i) xs.push_back((static_cast<float>(i) + 0.5f) / 72.0f);
    auto in = uprights(xs);
    std::vector<float>& sections = in->addStrandChannel("braidSection", -1.0f);
    for (std::size_t i = 0; i < xs.size(); ++i) sections[i] = static_cast<float>(i % 3);
    auto curves = std::make_shared<GuideSet>();
    auto points = std::make_shared<GuideSet>();
    for (int c = 0; c < 18; ++c) {
        const float x = (static_cast<float>(c) + 0.5f) / 18.0f;
        curves->add(static_cast<GuideId>(c + 1), test::straightCurve({x, 0.0f, 0.5f}, Vec3f(0.5f, 0.8f, 0.0f), 4));
        points->add(static_cast<GuideId>(c + 1), std::vector<Vec3f>(4, Vec3f(x, 0.0f, 0.5f)));
    }
    auto run = [&](const std::map<std::string, std::string>& choices, const GuidesPtr& centers) {
        auto op = OperatorRegistry::instance().create(op::kClump);
        op->params().set("strength", 0.8);
        for (const auto& [name, value] : choices) op->params().set(name, value);
        return valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value(centers)}))->contentHash();
    };
    EXPECT_EQ(run({{"clumpBy", "centers"}}, curves), run({{"centersFrom", "inputCurves"}}, curves));
    EXPECT_EQ(run({{"clumpBy", "centers"}, {"within", "braidSection"}}, curves),
              run({{"centersFrom", "upstreamClumpCurves"}, {"upstreamChannel", "braidSection"}}, curves));
    EXPECT_NE(run({{"clumpBy", "centers"}}, curves), run({{"centersFrom", "inputPoints"}}, curves));
    EXPECT_EQ(run({{"clumpBy", "centers"}}, points), run({{"centersFrom", "inputPoints"}}, points));
    EXPECT_EQ(run({{"centersFrom", "inputCurves"}}, points), run({{"centersFrom", "inputPoints"}}, points));
    EXPECT_TRUE(clumpCentersAreSpots(Value(GuidesPtr(points))));
    EXPECT_FALSE(clumpCentersAreSpots(Value(GuidesPtr(curves))));
}

TEST(Clump, KeepingLengthItGathersAsTightlyAsItsProfileSaysAlongABend) {
    // Strands bending over (arcs of radius 2), each rooted up to 0.6 from one center of the same
    // bend, of lengths 2.4 to 3.6, pulled in by 0.2 of their length (strength 1, a steep profile),
    // keepLength on. Version 4 walks each along the pull's shape: every tip on the clump's axis
    // (or on along its last way, past a shorter axis), each segment its length; version 5 the same,
    // past the axis's tip on round its bend (issue #170). Version 3 lays each
    // segment the pull's way by its index: lagging along the clump where the pull lengthened the
    // strand, it runs beside the bent axis, the tips off it.
    auto arc = [](const Vec3f& root, float span) {
        std::vector<Vec3f> pts;
        for (int k = 0; k < 24; ++k) {
            const float a = span * static_cast<float>(k) / 23.0f;
            pts.push_back(root + Vec3f(2.0f * (1.0f - std::cos(a)), 2.0f * std::sin(a), 0.0f));
        }
        return pts;
    };
    auto in = std::make_shared<StrandSet>();
    std::uint64_t id = 1;
    for (int i = 0; i < 6; ++i) {
        for (int j = 0; j < 6; ++j) {
            const Vec3f root(-0.6f + 0.24f * static_cast<float>(i), 0.0f, -0.6f + 0.24f * static_cast<float>(j));
            in->addStrand(id++, arc(root, 1.2f + 0.6f * static_cast<float>((i * 7 + j * 3) % 6) / 5.0f));
        }
    }
    auto centers = std::make_shared<GuideSet>();
    const std::vector<Vec3f> axis = arc(Vec3f(0.0f, 0.0f, 0.0f), 1.5f);
    centers->add(1, axis);
    auto op = OperatorRegistry::instance().create(op::kClump);
    op->params().set("clumpBy", std::string("centers"));
    op->params().set("strength", 1.0);
    op->params().set("packing", 0.0);
    op->params().set("profile", Ramp{{0.0f, 0.0f}, {0.2f, 1.0f}, {1.0f, 1.0f}});
    op->params().set("tipContinuity", 1.0);  // (all of the bend past its tip: 0.5 by default)
    auto run = [&] { return valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value(GuidesPtr(centers))})); };
    // How far a point lies from the axis (past its tip: on along its last way, or on round its bend).
    bool roundPast = true;
    auto offAxis = [&](const Vec3f& p) {
        std::vector<Vec3f> line = axis;
        if (roundPast) {
            for (int k = 1; k <= 200; ++k) {
                const float a = 1.5f + 0.005f * static_cast<float>(k);
                line.push_back(Vec3f(2.0f * (1.0f - std::cos(a)), 2.0f * std::sin(a), 0.0f));
            }
        } else {
            line.push_back(axis.back() + (axis.back() - axis[axis.size() - 2]).normalized() * 3.0f);
        }
        float best = 1e9f;
        for (std::size_t k = 0; k + 1 < line.size(); ++k) {
            const Vec3f d = line[k + 1] - line[k];
            const float u = std::clamp((p - line[k]).dot(d) / d.dot(d), 0.0f, 1.0f);
            best = std::min(best, (p - (line[k] + d * u)).length());
        }
        return best;
    };
    struct Look {
        float worstTip = 0.0f, worstLength = 0.0f;
    };
    auto look = [&](const StrandsPtr& out) {
        Look l;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const std::size_t n = out->strandPointCount(s);
            l.worstTip = std::max(l.worstTip, offAxis(out->strandPoints(s)[n - 1]));
            const float was = arcLength(in->strandPoints(s), n), now = arcLength(out->strandPoints(s), n);
            l.worstLength = std::max(l.worstLength, std::abs(now / was - 1.0f));
        }
        return l;
    };
    const Look walked = look(run());
    EXPECT_LT(walked.worstTip, 0.03f) << "every tip on the clump's axis, on round its bend past its tip";
    EXPECT_LT(walked.worstLength, 1e-3f) << "each strand its length";
    op->setNodeVersion(4);
    roundPast = false;
    const Look straightPast = look(run());
    EXPECT_LT(straightPast.worstTip, 0.03f) << "version 4: on along the axis's last way past its tip";
    EXPECT_LT(straightPast.worstLength, 1e-3f);
    op->setNodeVersion(3);
    const Look byIndex = look(run());
    EXPECT_LT(byIndex.worstLength, 1e-3f);
    EXPECT_GT(byIndex.worstTip, 3.0f * walked.worstTip) << "version 3: beside the bent axis";
    std::printf("[ clump  ] keeping length along a bend: tips off the axis %.4f (version 3: %.4f)\n", walked.worstTip, byIndex.worstTip);
}

TEST(ClumpCenters, StrandsWithoutPointsAreNeverCentersNorRead) {
    // Strands of no points (an empty guide's, a cut to nothing) among the rest: no read past their
    // points, never a center; Merge's seam blend skips them the same way.
    auto in = uprights({0.1f, 0.3f, 0.5f, 0.7f, 0.9f});
    in->addStrand(900, {});
    in->addStrand(901, {});
    auto op = OperatorRegistry::instance().create(op::kClump);
    op->params().set("count", std::int64_t{10});
    const StrandsPtr clumped = valueAs<StrandsPtr>(op->evaluate(EvalContext{}, {StrandsPtr(in), Value{}}));
    ASSERT_TRUE(clumped);
    EXPECT_EQ(clumped->strandCount(), in->strandCount());
    ClumpState state;
    ASSERT_TRUE(clumpState(*op, clumped, &state));
    EXPECT_GT(state.curves.size(), 0u);
    const std::vector<float>& ids = *clumped->strandChannel("clumpId");
    EXPECT_EQ(ids[ids.size() - 1], -1.0f);  // the empty strands: in no clump
    EXPECT_EQ(ids[ids.size() - 2], -1.0f);
    auto other = uprights({0.15f, 0.35f});
    other->addStrand(902, {});
    const StrandsPtr merged = valueAs<StrandsPtr>(applyOp(op::kMerge, {StrandsPtr(in), StrandsPtr(other)}, [](ParamSet& p) {
        p.set("blend", 0.5);
    }));
    ASSERT_TRUE(merged);
    EXPECT_EQ(merged->strandCount(), in->strandCount() + other->strandCount());
}

TEST(Mirror, TheMirroredCopysGroupsAreItsOwn) {
    // Clumps, braids and feathers numbered on the kept side are numbered again on the mirror (as
    // Merge numbers its second input's: from the next block of group numbers), so the two sides
    // never share a clump.
    auto in = uprights({0.2f, 0.4f, 0.6f, 0.8f});
    for (const char* name : {"clumpId", "braidId", "featherId"}) in->addStrandChannel(name, -1.0f) = {0.0f, 0.0f, 1.0f, -1.0f};
    const StrandsPtr out = valueAs<StrandsPtr>(applyOp(op::kMirror, {StrandsPtr(in)}, [](ParamSet& p) {
        p.set("mode", std::string("add"));
    }));
    ASSERT_EQ(out->strandCount(), 8u);
    for (const char* name : {"clumpId", "braidId", "featherId"}) {
        const std::vector<float>& ids = *out->strandChannel(name);
        const auto base = static_cast<float>(kGroupNumbers);
        const std::vector<float> want = {0.0f, 0.0f, 1.0f, -1.0f, base, base, base + 1.0f, -1.0f};
        EXPECT_EQ(ids, want) << name;
    }
}

}  // namespace
}  // namespace groomlab
