// SPDX-License-Identifier: Apache-2.0
// Feathers: Propagate (barbs grown off shafts) and Split (strands routed into shares), and the
// look nodes after Propagate.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <set>

#if GROOMLAB_HAS_TBB
#include <tbb/task_arena.h>
#endif

#include "groomlab/cards.h"
#include "groomlab/curve.h"
#include "groomlab/feather_designs.h"
#include "groomlab/feather_designer.h"
#include "groomlab/feather_shape.h"
#include "groomlab/graph_io.h"
#include "groomlab/groom.h"
#include "groomlab/operators.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

constexpr float kPi = 3.14159265f;

// A 2 x 2 plane scalp (normal +Y) with UVs, and one shaft lying on it along +X from (0.5, 0, 1):
// its vane should lie in the plane, the right side toward +Z.
struct OneShaft {
    MeshPtr scalp;
    StrandsPtr shaft;
    ExternalInputs ext;

    OneShaft() {
        auto plane = std::make_shared<ScalpMesh>(*test::makePlane(8, 2.0f));
        std::vector<ScalpMesh::UV> uvs;
        for (const ScalpMesh::Triangle& t : plane->triangles()) {
            for (const std::int32_t v : t) {
                const Vec3f& p = plane->points()[static_cast<std::size_t>(v)];
                uvs.push_back({p.x * 0.5f, p.z * 0.5f});
            }
        }
        plane->setCornerUVs(std::move(uvs));
        scalp = plane;
        auto s = std::make_shared<StrandSet>();
        std::vector<Vec3f> pts;
        for (int i = 0; i <= 10; ++i) pts.push_back({0.5f + 0.1f * static_cast<float>(i), 0.0f, 1.0f});
        s->addStrand(77, pts, std::vector<float>(pts.size(), 0.02f), scalp->closestPoint(pts[0]).root);
        s->addStrandChannel("colorR", 0.5f)[0] = 0.25f;
        s->addStrandChannel("clumpId", -1.0f)[0] = 3.0f;  // replaced: a barb's clump is its vane
        std::vector<float>& tint = s->addPointChannel("tint", 0.0f);
        for (std::size_t i = 0; i < tint.size(); ++i) tint[i] = static_cast<float>(i) / 10.0f;
        shaft = s;
        ext.set("scalp", scalp, 1);
    }

    std::unique_ptr<Operator> propagate() const {
        auto op = OperatorRegistry::instance().create(op::kPropagate);
        op->params().set("count", std::int64_t{10});
        op->params().set("lengthRandom", 0.0);
        op->params().set("angleRandom", 0.0);
        op->params().set("curl", 0.0);
        op->params().set("droop", 0.0);
        return op;
    }
    StrandsPtr run(const Operator& op, const Value& input) const {
        EvalContext ctx;
        ctx.externals = &ext;
        return valueAs<StrandsPtr>(op.evaluate(ctx, {input}));
    }
    StrandsPtr run(const Operator& op) const { return run(op, shaft); }
};

float channel(const StrandSet& s, const char* name, std::size_t i) { return (*s.strandChannel(name))[i]; }

bool allFinite(const StrandSet& s) {
    for (const Vec3f& p : s.positions()) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    }
    for (const float w : s.widths()) {
        if (!std::isfinite(w)) return false;
    }
    return true;
}

TEST(Propagate, BarbsFollowTheProfilesInTheVanePlane) {
    OneShaft f;
    auto op = f.propagate();
    const Ramp outline{{0.0f, 0.5f}, {0.5f, 1.0f}, {1.0f, 0.2f}};
    op->params().set("lengthProfile", outline);
    op->params().set("length", 0.4);
    op->params().set("angle", 60.0);
    op->params().set("start", 0.2);
    op->params().set("end", 0.9);
    const StrandsPtr out = f.run(*op);
    std::string error;
    ASSERT_TRUE(out->validate(&error)) << error;
    ASSERT_EQ(out->strandCount(), 1u + 20u);  // the shaft, then 10 barbs a side
    EXPECT_EQ(out->ids()[0], 77u);
    EXPECT_EQ(channel(*out, "isShaft", 0), 1.0f);
    EXPECT_EQ(channel(*out, "barbIndex", 0), -1.0f);
    EXPECT_FLOAT_EQ(channel(*out, "colorR", 0), 0.25f);

    int left = 0, right = 0;
    for (std::size_t s = 1; s < out->strandCount(); ++s) {
        const Vec3f* pts = out->strandPoints(s);
        const std::size_t n = out->strandPointCount(s);
        ASSERT_EQ(n, 7u);  // 6 segments
        const float u = channel(*out, "shaftU", s);
        const float side = channel(*out, "side", s);
        EXPECT_GT(u, 0.2f);
        EXPECT_LT(u, 0.9f);
        EXPECT_EQ(channel(*out, "featherId", s), channel(*out, "featherId", 0));  // the shaft's feather
        EXPECT_EQ(channel(*out, "isShaft", s), 0.0f);
        EXPECT_FLOAT_EQ(channel(*out, "colorR", s), 0.25f);  // the shaft's channels come along
        EXPECT_NE(channel(*out, "clumpId", s), 3.0f);        // but a barb's clump is its vane
        EXPECT_NEAR((*out->pointChannel("tint"))[out->strandBegin(s)], u, 1e-4f);  // the shaft's tint where it grows
        EXPECT_FLOAT_EQ(out->widths()[out->strandBegin(s)], 0.02f);  // the shaft's width there
        EXPECT_EQ(out->roots()[s].face, f.shaft->roots()[0].face);   // the shaft's root: maps read the feather's base
        // Rooted on the shaft where shaftU says, lying in the scalp's plane, on its side.
        EXPECT_NEAR(pts[0].x, 0.5f + u, 1e-4f);
        EXPECT_NEAR(pts[0].z, 1.0f, 1e-5f);
        for (std::size_t i = 0; i < n; ++i) EXPECT_NEAR(pts[i].y, 0.0f, 1e-5f);
        EXPECT_GT((pts[n - 1].z - 1.0f) * side, 0.0f);
        (side > 0 ? right : left) += 1;
        // Length from the profile, angle from the shaft (+X) as set.
        EXPECT_NEAR(arcLength(pts, n), 0.4f * outline(u), 1e-4f);
        const Vec3f d = (pts[1] - pts[0]).normalized();
        EXPECT_NEAR(std::acos(std::clamp(d.x, -1.0f, 1.0f)), 60.0f * kPi / 180.0f, 1e-3f);
    }
    EXPECT_EQ(left, 10);
    EXPECT_EQ(right, 10);
}

TEST(Propagate, MapsAtTheRootReadTheFeathersBase) {
    // A color painted on the scalp reaches every barb as its shaft's: HairColor samples the root,
    // and the barbs carry the shaft's.
    OneShaft f;
    auto painted = std::make_shared<ScalpMesh>(*f.scalp);
    std::vector<ScalpMesh::Color> colors;
    for (const ScalpMesh::Triangle& t : painted->triangles()) {
        for (const std::int32_t v : t) {
            const float x = painted->points()[static_cast<std::size_t>(v)].x * 0.5f;
            colors.push_back({x, 1.0f - x, 0.2f, 1.0f});
        }
    }
    painted->setCornerColors("paint", std::move(colors));
    ExternalInputs ext;
    ext.set("scalp", MeshPtr(painted), 2);
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr barbs = valueAs<StrandsPtr>(f.propagate()->evaluate(ctx, {Value(f.shaft)}));
    auto color = OperatorRegistry::instance().create(op::kHairColor);
    color->applyDefaults();
    color->params().set("mode", std::string("color"));
    color->params().set("map", std::string("paint"));
    const StrandsPtr out = valueAs<StrandsPtr>(color->evaluate(ctx, {Value(barbs)}));
    ASSERT_EQ(out->strandCount(), 21u);
    const float shaftRed = channel(*out, "colorR", 0);
    for (std::size_t s = 1; s < out->strandCount(); ++s) EXPECT_FLOAT_EQ(channel(*out, "colorR", s), shaftRed);
    // The barbs reach well past where the color changes: it is the base's, not theirs.
    EXPECT_GT(out->strandPoints(20)[0].x - out->strandPoints(0)[0].x, 0.5f);
}

TEST(Propagate, IdsAreUniqueAndDeterministic) {
    // Many shafts from a scatter: every barb ID differs from every other and from the shafts'.
    const GraphDocument doc = loadGraphJson(R"({"version": 1, "nodes": [
      {"name": "scalp", "type": "Scalp"},
      {"name": "scatter", "type": "Scatter", "params": {"density": 60.0}},
      {"name": "comb", "type": "Bend", "params": {"angle": 90.0, "along": "direction", "direction": [1, 0, 0]}},
      {"name": "feathers", "type": "Propagate", "params": {"count": 30, "sides": "both"}},
      {"name": "out", "type": "Output"}],
      "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"},
        {"from": "scatter", "to": "comb", "input": "strands"}, {"from": "comb", "to": "feathers", "input": "shafts"},
        {"from": "feathers", "to": "out", "input": "strands"}], "output": "out"})");
    ExternalInputs ext;
    setGroomExternals(ext, test::makePlane(8, 2.0f), nullptr, nullptr);
    EvalContext ctx;
    ctx.externals = &ext;
    GraphDocument a = loadGraphJson(saveGraphJson(doc));
    GraphDocument b = loadGraphJson(saveGraphJson(doc));
    const StrandsPtr x = a.graph.evaluateStrands(a.output, ctx);
    const StrandsPtr y = b.graph.evaluateStrands(b.output, ctx);
    ASSERT_GT(x->strandCount(), 1000u);
    EXPECT_EQ(x->ids(), y->ids());
    EXPECT_EQ(x->positions(), y->positions());
    const std::set<StrandId> unique(x->ids().begin(), x->ids().end());
    EXPECT_EQ(unique.size(), x->strandCount());
    // Shafts number the feathers 0, 1, 2... in input order; each feather has its 60 barbs.
    std::map<int, int> barbs;
    for (std::size_t s = 0; s < x->strandCount(); ++s) {
        if (channel(*x, "isShaft", s) == 0.0f) ++barbs[static_cast<int>(channel(*x, "featherId", s))];
    }
    for (const auto& [feather, count] : barbs) EXPECT_EQ(count, 60) << feather;

#if GROOMLAB_HAS_TBB
    StrandsPtr serial;
    tbb::task_arena single(1);
    GraphDocument c = loadGraphJson(saveGraphJson(doc));
    single.execute([&] { serial = c.graph.evaluateStrands(c.output, ctx); });
    EXPECT_EQ(serial->ids(), x->ids());
    EXPECT_EQ(serial->positions(), x->positions()) << "thread count changes the barbs";
    EXPECT_EQ(serial->widths(), x->widths());
#endif
}

TEST(Propagate, LiftDroopCurlAndSides) {
    OneShaft f;
    {
        auto op = f.propagate();
        op->params().set("droop", 40.0);
        const StrandsPtr out = f.run(*op);
        for (std::size_t s = 1; s < out->strandCount(); ++s) {
            const Vec3f* pts = out->strandPoints(s);
            EXPECT_LT(pts[out->strandPointCount(s) - 1].y, -1e-3f);  // bent down toward the body: a cupped vane
        }
    }
    {
        auto op = f.propagate();
        op->params().set("lift", 20.0);
        const StrandsPtr out = f.run(*op);
        for (std::size_t s = 1; s < out->strandCount(); ++s) {
            const Vec3f* pts = out->strandPoints(s);
            EXPECT_GT(pts[1].y, 1e-4f);  // raised off the body at the shaft
        }
    }
    {
        // Curl turns each barb toward the tip (+X) along its length.
        auto op = f.propagate();
        op->params().set("curl", 60.0);
        op->params().set("angle", 80.0);
        const StrandsPtr out = f.run(*op);
        for (std::size_t s = 1; s < out->strandCount(); ++s) {
            const Vec3f* pts = out->strandPoints(s);
            const std::size_t n = out->strandPointCount(s);
            const Vec3f first = (pts[1] - pts[0]).normalized(), last = (pts[n - 1] - pts[n - 2]).normalized();
            EXPECT_GT(last.x, first.x + 0.3f);
        }
    }
    {
        auto op = f.propagate();
        op->params().set("sides", std::string("right"));
        op->params().set("keepShaft", false);
        const StrandsPtr out = f.run(*op);
        ASSERT_EQ(out->strandCount(), 10u);
        for (std::size_t s = 0; s < out->strandCount(); ++s) EXPECT_EQ(channel(*out, "side", s), 1.0f);
    }
    {
        // Around: twice the count, spiralling round the shaft (above and below the vane plane).
        auto op = f.propagate();
        op->params().set("sides", std::string("around"));
        const StrandsPtr out = f.run(*op);
        ASSERT_EQ(out->strandCount(), 1u + 20u);
        int above = 0, below = 0;
        for (std::size_t s = 1; s < out->strandCount(); ++s) {
            EXPECT_EQ(channel(*out, "side", s), 0.0f);
            const float y = out->strandPoints(s)[out->strandPointCount(s) - 1].y;
            above += y > 1e-3f ? 1 : 0;
            below += y < -1e-3f ? 1 : 0;
        }
        EXPECT_GT(above, 3);
        EXPECT_GT(below, 3);
    }
    {
        // Asymmetry: the left vane shorter than the right.
        auto op = f.propagate();
        op->params().set("asymmetry", 0.5);
        const StrandsPtr out = f.run(*op);
        float leftLength = 0.0f, rightLength = 0.0f;
        for (std::size_t s = 1; s < out->strandCount(); ++s) {
            const float l = arcLength(out->strandPoints(s), out->strandPointCount(s));
            (channel(*out, "side", s) < 0 ? leftLength : rightLength) += l;
        }
        EXPECT_NEAR(leftLength * 3.0f, rightLength, 1e-3f * rightLength);
    }
}

TEST(Propagate, SplitsGatherNeighbouringBarbs) {
    OneShaft f;
    auto plain = f.propagate();
    plain->params().set("count", std::int64_t{40});
    auto split = f.propagate();
    split->params().set("count", std::int64_t{40});
    split->params().set("splits", 6.0);
    split->params().set("splitAmount", 0.8);
    const StrandsPtr a = f.run(*plain);
    const StrandsPtr b = f.run(*split);
    ASSERT_EQ(a->strandCount(), b->strandCount());
    EXPECT_EQ(a->ids(), b->ids());
    std::set<float> vanes, groups;
    for (std::size_t s = 1; s < a->strandCount(); ++s) {
        vanes.insert(channel(*a, "clumpId", s));
        groups.insert(channel(*b, "clumpId", s));
    }
    EXPECT_EQ(vanes.size(), 2u);  // without splits: one clump per vane
    EXPECT_GE(groups.size(), 6u);
    EXPECT_LE(groups.size(), 24u);
    // Split members' tips sit closer together than their unsplit neighbours'.
    auto tipSpread = [](const StrandSet& s) {
        float total = 0.0f;
        for (std::size_t i = 2; i < s.strandCount(); ++i) {
            if (channel(s, "side", i) != channel(s, "side", i - 1)) continue;
            total += (s.strandPoints(i)[s.strandPointCount(i) - 1] - s.strandPoints(i - 1)[s.strandPointCount(i - 1) - 1]).length();
        }
        return total;
    };
    EXPECT_LT(tipSpread(*b), tipSpread(*a));
    EXPECT_TRUE(allFinite(*b));
}

TEST(Propagate, SplitsKeepTheirBarbsWayAwayFromTheCuts) {
    // Few splits on many barbs (random cuts: long splits): a barb's tip gathers no farther than
    // toward the barb half a usual split in from its cut, so the barbs of a long split keep their
    // way instead of turning toward its far middle barb.
    OneShaft f;
    auto plain = f.propagate();
    plain->params().set("count", std::int64_t{60});
    auto split = f.propagate();
    split->params().set("count", std::int64_t{60});
    split->params().set("splits", 2.0);
    split->params().set("splitAmount", 1.0);
    const std::size_t reach = 15;  // half of 60 barbs / 2 splits
    for (const std::int64_t seed : {0, 1, 2, 3, 4, 5, 6, 7}) {
        plain->params().set("seed", seed);
        split->params().set("seed", seed);
        const StrandsPtr a = f.run(*plain);
        const StrandsPtr b = f.run(*split);
        ASSERT_EQ(a->strandCount(), b->strandCount());
        auto tip = [](const StrandSet& s, std::size_t i) { return s.strandPoints(i)[s.strandPointCount(i) - 1]; };
        for (std::size_t i = 1; i < a->strandCount(); ++i) {
            float farthest = 0.0f;
            for (const std::size_t k : {i >= reach ? i - reach : 0, i + reach}) {
                if (k < 1 || k >= a->strandCount() || channel(*a, "side", k) != channel(*a, "side", i)) continue;
                farthest = std::max(farthest, (tip(*a, k) - tip(*a, i)).length());
            }
            const float moved = (tip(*b, i) - tip(*a, i)).length();
            EXPECT_LE(moved, farthest + 1e-5f) << seed << " " << i;
        }
        EXPECT_TRUE(allFinite(*b));
    }
}

TEST(Propagate, WorksFromGuidesAndFreeCurves) {
    // Hand-placed guides as shafts, through a Guides node: rooted, their maps come along.
    auto scalp = test::makePlane(8, 2.0f);
    auto guides = std::make_shared<GuideSet>();
    Guide& g = guides->add(5, test::straightCurve({1.0f, 0.0f, 1.0f}, {0.0f, 0.2f, 0.8f}, 8));
    g.attributes["featherColor"] = 0.7f;
    guides->add(6, test::straightCurve({0.4f, 0.0f, 0.4f}, {0.6f, 0.3f, 0.0f}, 8));
    guides->rootOnMesh(*scalp);
    ExternalInputs ext;
    setGroomExternals(ext, scalp, guides, nullptr);
    GraphDocument doc = loadGraphJson(R"({"version": 1, "nodes": [
      {"name": "guides", "type": "Guides"},
      {"name": "feathers", "type": "Propagate", "params": {"count": 12}},
      {"name": "out", "type": "Output"}],
      "connections": [{"from": "guides", "to": "feathers", "input": "shafts"},
        {"from": "feathers", "to": "out", "input": "strands"}], "output": "out"})");
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr out = doc.graph.evaluateStrands(doc.output, ctx);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->strandCount(), 2u * (1u + 24u));
    EXPECT_FLOAT_EQ(channel(*out, "featherColor", 1), 0.7f);
    EXPECT_TRUE(allFinite(*out));
    EXPECT_EQ(doc.graph.outputType(doc.node("feathers")), PortType::Strands);

    // A curve rooted nowhere, with no scalp at all: the vane faces away from the way it bends.
    OneShaft f;
    auto free = std::make_shared<StrandSet>();
    std::vector<Vec3f> arc;
    for (int i = 0; i <= 10; ++i) {
        const float t = static_cast<float>(i) / 10.0f;
        arc.push_back({t, 1.0f - 0.3f * t * t, 0.0f});  // drooping down along +X
    }
    free->addStrand(9, arc);
    auto op = f.propagate();
    EvalContext bare;
    const StrandsPtr barbs = valueAs<StrandsPtr>(op->evaluate(bare, {Value(StrandsPtr(free))}));
    ASSERT_EQ(barbs->strandCount(), 21u);
    EXPECT_TRUE(allFinite(*barbs));
    for (std::size_t s = 1; s < barbs->strandCount(); ++s) {
        const Vec3f* pts = barbs->strandPoints(s);
        EXPECT_NEAR(std::abs(pts[barbs->strandPointCount(s) - 1].z), arcLength(pts, barbs->strandPointCount(s)) *
                                                                         std::sin(50.0f * kPi / 180.0f), 0.02f);
    }
}

TEST(Propagate, PreviewBudgetThinsBarbsByTheirIds) {
    OneShaft f;
    auto op = f.propagate();
    op->params().set("count", std::int64_t{200});
    const StrandsPtr full = f.run(*op);
    EvalContext ctx;
    ctx.externals = &f.ext;
    ctx.maxPoints = 700.0;  // about a quarter of the 2811 points
    const StrandsPtr thin = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(f.shaft)}));
    EXPECT_LT(thin->pointCount(), 1000u);
    EXPECT_GT(thin->pointCount(), 300u);
    const std::set<StrandId> all(full->ids().begin(), full->ids().end());
    for (const StrandId id : thin->ids()) EXPECT_TRUE(all.count(id));
}

// Shafts from a scatter laid along +X, feathered, then every common node after Propagate.
struct FeatherGraph {
    ExternalInputs ext;
    std::string head = R"({"version": 1, "nodes": [
      {"name": "scalp", "type": "Scalp"},
      {"name": "segments", "type": "Resample", "params": {"segments": 8}},
      {"name": "scatter", "type": "Scatter", "params": {"density": 12.0, "length": 0.8}},
      {"name": "comb", "type": "Bend", "params": {"angle": 180.0, "end": 0.0, "along": "direction", "direction": [1, 0, 0]}},
      {"name": "feathers", "type": "Propagate", "params": {"count": 25, "length": 0.25}})";
    std::string links = R"({"from": "scalp", "to": "scatter", "input": "scalp"},
        {"from": "scatter", "to": "comb", "input": "strands"}, {"from": "comb", "to": "feathers", "input": "shafts"})";

    FeatherGraph() { setGroomExternals(ext, test::makePlane(8, 2.0f), nullptr, nullptr); }
    StrandsPtr run(const std::string& nodes, const std::string& connections, const char* output, bool cards = false) {
        const std::string text = head + (nodes.empty() ? "" : ",\n" + nodes) + R"(], "connections": [)" + links +
                                 (connections.empty() ? "" : ",\n" + connections) + R"(], "output": ")" + output + "\"}";
        GraphDocument doc = loadGraphJson(text);
        EvalContext ctx;
        ctx.externals = &ext;
        ctx.buildCards = cards;
        return doc.graph.evaluateStrands(doc.node(output), ctx);
    }
};

std::string link(const char* from, const char* to, const char* input) {
    return std::string(R"({"from": ")") + from + R"(", "to": ")" + to + R"(", "input": ")" + input + R"("})";
}

TEST(Propagate, EveryCommonNodeWorksOnBarbs) {
    FeatherGraph g;
    const StrandsPtr barbs = g.run("", "", "feathers");
    ASSERT_GT(barbs->strandCount(), 200u);
    const std::size_t count = barbs->strandCount();
    struct Node {
        const char* type;
        const char* params;
    };
    const Node sameCount[] = {
        {"Noise", R"({"amplitude": 0.02, "frequency": 6.0})"},
        {"Curl", R"({"radius": 0.01})"},
        {"Bend", R"({"angle": 20.0, "along": "direction", "direction": [0, 0, 1]})"},
        {"Length", R"({"keep": 0.7, "randomness": 0.2})"},
        {"Width", R"({"width": 0.004, "profile": [[0, 1], [1, 0.2]]})"},
        {"HairColor", R"({"melanin": 0.3, "melaninRandom": 0.2, "clumpShare": 0.8})"},
        {"Bend", R"({"angle": 15.0, "end": 0.0})"},
        {"Smooth", R"({"strength": 0.5})"},
        {"Resample", R"({"segments": 4})"},
        {"Flyaway", R"({"fraction": 0.1})"},
    };
    for (const Node& n : sameCount) {
        const std::string node = std::string(R"({"name": "op", "type": ")") + n.type + R"(", "params": )" + n.params + "}";
        const StrandsPtr out = g.run(node, link("feathers", "op", "strands"), "op");
        std::string error;
        ASSERT_TRUE(out->validate(&error)) << n.type << ": " << error;
        EXPECT_EQ(out->strandCount(), count) << n.type;
        EXPECT_TRUE(allFinite(*out)) << n.type;
        EXPECT_EQ(out->ids(), barbs->ids()) << n.type;
    }
    // Cull thins, Merge adds, Collide keeps them out of the scalp.
    const StrandsPtr culled = g.run(R"({"name": "op", "type": "Cull", "params": {"keep": 0.5}})",
                                    link("feathers", "op", "strands"), "op");
    EXPECT_LT(culled->strandCount(), count * 3 / 4);
    EXPECT_GT(culled->strandCount(), count / 4);
    const StrandsPtr merged = g.run(R"({"name": "more", "type": "Scatter", "params": {"density": 50.0, "seed": 4}},
                                       {"name": "op", "type": "Merge"})",
                                    link("scalp", "more", "scalp") + "," + link("more", "op", "a") + "," +
                                        link("feathers", "op", "b"),
                                    "op");
    EXPECT_GT(merged->strandCount(), count);
    const std::set<StrandId> unique(merged->ids().begin(), merged->ids().end());
    EXPECT_EQ(unique.size(), merged->strandCount());
    const StrandsPtr collided = g.run(R"({"name": "op", "type": "Collide", "params": {"offset": 0.01}})",
                                      link("feathers", "op", "strands") + "," + link("scalp", "op", "scalp"), "op");
    EXPECT_EQ(collided->strandCount(), count);
    EXPECT_TRUE(allFinite(*collided));
    // Cards: a card per vane (clumpId), built from the barbs.
    const StrandsPtr carded = g.run(R"({"name": "op", "type": "Cards", "params": {"segments": 4}})",
                                    link("feathers", "op", "strands"), "op", true);
    ASSERT_EQ(carded->cardLayers().size(), 1u);
    const CardMesh& cards = *carded->cardLayers().front();
    EXPECT_GT(cards.cards.size(), 10u);
    for (const Vec3f& p : cards.positions) ASSERT_TRUE(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z));
}

TEST(Propagate, ClumpGathersBarbsWithinTheirOwnVane) {
    FeatherGraph g;
    const StrandsPtr out = g.run(R"({"name": "op", "type": "Clump", "params": {"count": 60, "strength": 1.0, "profile": [[0, 0], [1, 1]]}})",
                                 link("feathers", "op", "strands"), "op");
    const StrandsPtr before = g.run("", "", "feathers");
    ASSERT_EQ(out->strandCount(), before->strandCount());
    EXPECT_TRUE(allFinite(*out));
    // Every barb keeps to its side of its shaft (clumping across the shaft would flip some), and
    // every barb is in a clump; shafts are not.
    std::set<float> clumps;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const float clump = channel(*out, "clumpId", s);
        if (channel(*out, "isShaft", s) > 0.5f) {
            EXPECT_EQ(clump, -1.0f);
            EXPECT_EQ(out->strandPoints(s)[1], before->strandPoints(s)[1]);  // untouched
            continue;
        }
        EXPECT_GE(clump, 0.0f);
        clumps.insert(clump);
        const std::size_t n = out->strandPointCount(s);
        const Vec3f tipBefore = before->strandPoints(s)[n - 1] - before->strandPoints(s)[0];
        const Vec3f tipAfter = out->strandPoints(s)[n - 1] - out->strandPoints(s)[0];
        EXPECT_GT(tipBefore.z * tipAfter.z, 0.0f) << "barb " << s << " crossed its shaft";
    }
    EXPECT_GE(clumps.size(), 40u);  // about 60 spread over the vanes, at least one each
}

TEST(Propagate, ClumpBySizeSpacesCentersAlongEachVane) {
    // clumpBy size on barbs: as many centers on each vane as fit `size` apart along it, so half
    // the size gives about twice the centers; the count is not read.
    FeatherGraph g;
    auto centers = [&](double size) {
        const std::string node = R"({"name": "op", "type": "Clump", "params": {"strength": 1.0, "clumpBy": "size", "count": 1, "size": )" +
                                 std::to_string(size) + "}}";
        const StrandsPtr out = g.run(node, link("feathers", "op", "strands"), "op");
        std::set<float> clumps;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            if (channel(*out, "clumpId", s) >= 0.0f) clumps.insert(channel(*out, "clumpId", s));
        }
        return clumps.size();
    };
    const std::size_t coarse = centers(0.2), fine = centers(0.1);
    EXPECT_GT(coarse, 4u);
    EXPECT_GT(static_cast<double>(fine), 1.5 * static_cast<double>(coarse));
}

// ---------------------------------------------------------------------------

TEST(Split, WeightsPartitionEveryStrandOnceAndStably) {
    FeatherGraph g;
    const std::string node = R"({"name": "split", "type": "Split", "params": {"weightA": 3.0, "weightB": 1.0, "weightC": 0.0, "weightD": 1.0, "seed": 2}})";
    GraphDocument doc = loadGraphJson(R"({"version": 1, "nodes": [
      {"name": "scalp", "type": "Scalp"},
      {"name": "scatter", "type": "Scatter", "params": {"density": 800.0}},
      )" + node + R"(], "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"},
      {"from": "scatter", "to": "split", "input": "strands"}], "output": "split"})");
    EvalContext ctx;
    ctx.externals = &g.ext;
    const NodeId split = doc.node("split");
    const StrandsPtr all = doc.graph.evaluateStrands(doc.node("scatter"), ctx);
    const std::vector<Value> outs = doc.graph.evaluateOutputs(split, ctx);
    ASSERT_EQ(outs.size(), 4u);
    std::set<StrandId> seen;
    std::size_t sizes[4] = {};
    for (std::size_t k = 0; k < 4; ++k) {
        const StrandsPtr s = valueAs<StrandsPtr>(outs[k]);
        ASSERT_TRUE(s) << k;
        sizes[k] = s->strandCount();
        for (const StrandId id : s->ids()) EXPECT_TRUE(seen.insert(id).second) << "a strand went to two outputs";
    }
    EXPECT_EQ(seen.size(), all->strandCount());  // and every strand went somewhere
    EXPECT_EQ(sizes[2], 0u);
    const double total = static_cast<double>(all->strandCount());
    EXPECT_NEAR(sizes[0] / total, 0.6, 0.05);
    EXPECT_NEAR(sizes[1] / total, 0.2, 0.05);
    EXPECT_NEAR(sizes[3] / total, 0.2, 0.05);
    EXPECT_EQ(doc.graph.outputIndex(split, "d"), 3u);
    // The same strands every time, and a strand's output depends on it alone: fewer strands
    // (a thinner preview) keep their outputs.
    GraphDocument again = loadGraphJson(saveGraphJson(doc));
    EvalContext thin = ctx;
    thin.previewDensity = 0.5f;
    const StrandsPtr b = valueAs<StrandsPtr>(again.graph.evaluateOutput(again.node("split"), 1, thin));
    const StrandsPtr fullB = valueAs<StrandsPtr>(outs[1]);
    const std::set<StrandId> full(fullB->ids().begin(), fullB->ids().end());
    for (const StrandId id : b->ids()) EXPECT_TRUE(full.count(id));
}

TEST(Split, MapModeAndGuides) {
    // By a map: values under the first share go to a.
    FeatherGraph g;
    GraphDocument doc = loadGraphJson(R"({"version": 1, "nodes": [
      {"name": "scalp", "type": "Scalp"},
      {"name": "scatter", "type": "Scatter", "params": {"density": 400.0}},
      {"name": "split", "type": "Split", "params": {"mode": "map", "select": {"expression": "u"}}}],
      "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"},
      {"from": "scatter", "to": "split", "input": "strands"}], "output": "split"})");
    auto plane = std::make_shared<ScalpMesh>(*test::makePlane(8, 2.0f));
    std::vector<ScalpMesh::UV> uvs;
    for (const ScalpMesh::Triangle& t : plane->triangles()) {
        for (const std::int32_t v : t) uvs.push_back({plane->points()[static_cast<std::size_t>(v)].x * 0.5f, 0.0f});
    }
    plane->setCornerUVs(std::move(uvs));
    ExternalInputs ext;
    setGroomExternals(ext, plane, nullptr, nullptr);
    EvalContext ctx;
    ctx.externals = &ext;
    const std::vector<Value> outs = doc.graph.evaluateOutputs(doc.node("split"), ctx);
    const StrandsPtr a = valueAs<StrandsPtr>(outs[0]), b = valueAs<StrandsPtr>(outs[1]);
    ASSERT_GT(a->strandCount(), 50u);
    ASSERT_GT(b->strandCount(), 50u);
    for (std::size_t s = 0; s < a->strandCount(); ++s) EXPECT_LT(a->strandPoints(s)[0].x, 1.0f + 1e-4f);
    for (std::size_t s = 0; s < b->strandCount(); ++s) EXPECT_GT(b->strandPoints(s)[0].x, 1.0f - 1e-4f);
    EXPECT_TRUE(valueAs<StrandsPtr>(outs[2])->empty());

    // Guides in, guides out: each output a share of the guides, still guides (Curves).
    auto guides = std::make_shared<GuideSet>();
    for (int i = 0; i < 40; ++i) {
        guides->add(100 + i, test::straightCurve({0.05f * static_cast<float>(i), 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}));
    }
    guides->rootOnMesh(*plane);
    ExternalInputs withGuides;
    setGroomExternals(withGuides, plane, guides, nullptr);
    GraphDocument gd = loadGraphJson(R"({"version": 1, "nodes": [
      {"name": "guides", "type": "Guides"},
      {"name": "split", "type": "Split"},
      {"name": "feathers", "type": "Propagate", "params": {"count": 5}}],
      "connections": [{"from": "guides", "to": "split", "input": "strands"},
        {"from": "split", "to": "feathers", "input": "shafts", "output": "b"}], "output": "feathers"})");
    EvalContext gctx;
    gctx.externals = &withGuides;
    EXPECT_EQ(gd.graph.outputType(gd.node("split"), 1), PortType::Guides);
    const std::vector<Value> gouts = gd.graph.evaluateOutputs(gd.node("split"), gctx);
    const GuidesPtr ga = valueAs<GuidesPtr>(gouts[0]), gb = valueAs<GuidesPtr>(gouts[1]);
    ASSERT_TRUE(ga && gb);
    EXPECT_EQ(ga->size() + gb->size(), 40u);
    const StrandsPtr feathers = gd.graph.evaluateStrands(gd.output, gctx);
    EXPECT_EQ(feathers->strandCount(), gb->size() * (1u + 10u));
}

// Wind after Propagate is the barbs' own flutter: they blow about their roots on the shaft, and
// the shaft (isShaft 1) holds where Propagate laid it, as its rachis tube does.
TEST(Propagate, WindAfterTheFeatherBlowsTheBarbsAndHoldsTheShaft) {
    OneShaft f;
    const auto prop = f.propagate();
    const StrandsPtr feather = f.run(*prop);
    const std::vector<float>* isShaft = feather->strandChannel("isShaft");
    ASSERT_NE(isShaft, nullptr);

    auto wind = OperatorRegistry::instance().create(op::kWind);
    wind->params().set("strength", 1.0);
    wind->params().set("direction", Vec3f{0.0f, 1.0f, 0.0f});
    wind->params().set("hairScale", 30.0);  // (the barbs read as long hair: real hair against the push, they stream)
    EvalContext ctx;
    ctx.externals = &f.ext;
    ctx.time = 0.5;
    const StrandsPtr blown = valueAs<StrandsPtr>(wind->evaluate(ctx, {feather}));
    ASSERT_EQ(blown->strandCount(), feather->strandCount());

    std::size_t shafts = 0, barbsMoved = 0;
    for (std::size_t s = 0; s < feather->strandCount(); ++s) {
        const std::size_t n = feather->strandPointCount(s);
        float moved = 0.0f;
        for (std::size_t i = 0; i < n; ++i) {
            moved = std::max(moved, (blown->strandPoints(s)[i] - feather->strandPoints(s)[i]).length());
        }
        if ((*isShaft)[s] > 0.5f) {
            ++shafts;
            EXPECT_EQ(moved, 0.0f) << "the shaft holds";
        } else if (moved > 1e-3f) {
            ++barbsMoved;
        }
        EXPECT_EQ(blown->strandPoints(s)[0], feather->strandPoints(s)[0]) << "roots never move";
    }
    EXPECT_EQ(shafts, 1u);
    EXPECT_GT(barbsMoved, 10u);
}

// ---- A drawn shape (issue 178: the Feather Designer) ---------------------------------------------

// The distance from (a, b) to a polyline.
float distanceToCurve(const std::vector<FeatherPoint>& curve, float a, float b) {
    float best = std::numeric_limits<float>::infinity();
    for (std::size_t i = 1; i < curve.size(); ++i) {
        const float ex = curve[i][0] - curve[i - 1][0], ey = curve[i][1] - curve[i - 1][1];
        const float len2 = ex * ex + ey * ey;
        float t = len2 > 0.0f ? ((a - curve[i - 1][0]) * ex + (b - curve[i - 1][1]) * ey) / len2 : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        const float dx = curve[i - 1][0] + t * ex - a, dy = curve[i - 1][1] + t * ey - b;
        best = std::min(best, std::sqrt(dx * dx + dy * dy));
    }
    return best;
}

// A rounded right vane and a narrower left one.
FeatherShape twoVanes() {
    FeatherShape shape;
    shape.right = {{0.1f, 0.0f}, {0.3f, 0.25f}, {0.7f, 0.3f}, {1.05f, 0.0f}};
    shape.left = {{0.1f, 0.0f}, {0.4f, 0.12f}, {1.0f, 0.0f}};
    return shape;
}

TEST(FeatherShape, TextRoundTrips) {
    FeatherShape shape = twoVanes();
    shape.flow.push_back({-1, {{0.3f, 0.0f}, {0.45f, 0.1f}}});
    shape.notches.push_back({1, 0.4f, 0.06f});
    shape.down = 0.2f;
    const std::string text = featherShapeToJson(shape);
    EXPECT_EQ(featherShapeFromJson(text), shape);
    EXPECT_EQ(featherShapeToJson(FeatherShape{}), "");
    EXPECT_TRUE(featherShapeFromJson("").empty());
    EXPECT_TRUE(featherShapeFromJson("  \n").empty());
    // Clamped: out and down never below 0, a notch on its outline, a side's sign.
    const FeatherShape clamped =
        featherShapeFromJson(R"({"right": [[0, -1], [1, 0.5]], "notches": [{"side": -3, "at": 2}], "down": -1})");
    EXPECT_EQ(clamped.right[0][1], 0.0f);
    EXPECT_EQ(clamped.notches[0].side, -1);
    EXPECT_EQ(clamped.notches[0].at, 1.0f);
    EXPECT_EQ(clamped.down, 0.0f);
    // A side without an outline takes the other's.
    EXPECT_EQ(clamped.outline(-1), clamped.right);
    EXPECT_THROW(featherShapeFromJson("{"), std::runtime_error);
    EXPECT_THROW(featherShapeFromJson("[1, 2]"), std::runtime_error);
    EXPECT_THROW(featherShapeFromJson(R"({"left": [[0, 1, 2]]})"), std::runtime_error);
}

TEST(FeatherShape, OutlineHitsAlongARay) {
    const FeatherOutline line({{0.0f, 0.5f}, {1.0f, 0.5f}});
    ASSERT_TRUE(line.valid());
    float distance = 0.0f, at = 0.0f;
    ASSERT_TRUE(line.hit(0.5f, 0.0f, 1.0f, &distance, &at));
    EXPECT_NEAR(distance, 0.5f, 1e-5f);
    EXPECT_NEAR(at, 0.5f, 1e-5f);
    ASSERT_TRUE(line.hit(0.2f, 1.0f, 1.0f, &distance, &at));  // (in the direction's lengths)
    EXPECT_NEAR(distance, 0.5f, 1e-5f);
    EXPECT_NEAR(at, 0.7f, 1e-5f);
    EXPECT_FALSE(line.hit(0.5f, 1.0f, 0.0f, &distance, &at));  // along the shaft: never out to it
    // Drawn tip first: turned round.
    const FeatherOutline reversed({{1.0f, 0.0f}, {0.5f, 0.3f}, {0.2f, 0.0f}});
    EXPECT_NEAR(reversed.from(), 0.2f, 1e-6f);
    EXPECT_NEAR(reversed.to(), 1.0f, 1e-6f);
}

TEST(Propagate, ShapeBarbsEndOnTheOutline) {
    // Curled, drooping barbs, each as long as puts its tip on its vane's outline (laid flat), the
    // right vane wider than the left, from where each outline leaves the shaft.
    OneShaft f;
    auto op = f.propagate();
    const FeatherShape shape = twoVanes();
    op->params().set("shape", featherShapeToJson(shape));
    op->params().set("curl", 25.0);
    op->params().set("droop", 15.0);
    op->params().set("length", 5.0);  // (not read: the outline sets every length)
    const StrandsPtr out = f.run(*op);
    std::string error;
    ASSERT_TRUE(out->validate(&error)) << error;
    ASSERT_EQ(out->strandCount(), 1u + 20u);
    const FeatherOutline left(shape.left), right(shape.right);
    float widest[2] = {0.0f, 0.0f};
    for (std::size_t s = 1; s < out->strandCount(); ++s) {
        const Vec3f* pts = out->strandPoints(s);
        const std::size_t n = out->strandPointCount(s);
        const float side = channel(*out, "side", s);
        const float u = channel(*out, "shaftU", s);
        EXPECT_GT(u, 0.1f);
        EXPECT_LT(u, 1.0f);
        const Vec3f tip = pts[n - 1];
        EXPECT_GT(std::abs(tip.y), 1e-3f) << "droop bends it out of the vane";
        const float along = tip.x - 0.5f, outward = (tip.z - 1.0f) * side;
        EXPECT_GT(outward, 0.0f);
        const FeatherOutline& outline = side > 0 ? right : left;
        EXPECT_LT(distanceToCurve(outline.curve(), along, outward), 1e-4f) << "barb " << s << " at " << u;
        float& w = widest[side > 0 ? 1 : 0];
        w = std::max(w, outward);
    }
    EXPECT_GT(widest[1], 0.25f);
    EXPECT_LT(widest[0], 0.13f);
}

TEST(Propagate, ShapeScalesWithTheShaft) {
    OneShaft f;
    auto op = f.propagate();
    op->params().set("shape", featherShapeToJson(twoVanes()));
    const StrandsPtr full = f.run(*op);
    auto half = std::make_shared<StrandSet>();
    std::vector<Vec3f> pts;
    for (int i = 0; i <= 10; ++i) pts.push_back({0.5f + 0.05f * static_cast<float>(i), 0.0f, 1.0f});
    half->addStrand(77, pts, std::vector<float>(pts.size(), 0.02f), f.scalp->closestPoint(pts[0]).root);
    const StrandsPtr small = f.run(*op, StrandsPtr(half));
    ASSERT_EQ(small->strandCount(), full->strandCount());
    for (std::size_t s = 1; s < full->strandCount(); ++s) {
        ASSERT_EQ(small->ids()[s], full->ids()[s]);
        const float a = arcLength(full->strandPoints(s), full->strandPointCount(s));
        const float b = arcLength(small->strandPoints(s), small->strandPointCount(s));
        EXPECT_NEAR(b, 0.5f * a, 1e-4f * a);
    }
}

TEST(Propagate, ShapeFlowLinesSetTheAngle) {
    // Two straight flow lines on the right vane, 30 degrees at 0.3 along, 60 at 0.7: the barbs
    // leave the shaft at 30 before the first, 60 past the last and in between linearly; the left
    // vane has none and takes the right's.
    OneShaft f;
    auto op = f.propagate();
    FeatherShape shape;
    shape.right = {{0.0f, 0.0f}, {0.2f, 0.4f}, {0.8f, 0.4f}, {1.2f, 0.0f}};
    const float a30 = 30.0f * kPi / 180.0f, a60 = 60.0f * kPi / 180.0f;
    shape.flow.push_back({1, {{0.7f, 0.0f}, {0.7f + 0.2f * std::cos(a60), 0.2f * std::sin(a60)}}});
    shape.flow.push_back({1, {{0.3f, 0.0f}, {0.3f + 0.2f * std::cos(a30), 0.2f * std::sin(a30)}}});
    op->params().set("shape", featherShapeToJson(shape));
    op->params().set("angle", 80.0);  // (not read: the flow lines set it)
    const StrandsPtr out = f.run(*op);
    ASSERT_EQ(out->strandCount(), 1u + 20u);
    for (std::size_t s = 1; s < out->strandCount(); ++s) {
        const Vec3f* pts = out->strandPoints(s);
        const float u = channel(*out, "shaftU", s);
        const float side = channel(*out, "side", s);
        const Vec3f d = (pts[1] - pts[0]).normalized();
        const float angle = std::atan2((d.z) * side, d.x);
        const float expected = u <= 0.3f ? a30 : u >= 0.7f ? a60 : a30 + (a60 - a30) * (u - 0.3f) / 0.4f;
        EXPECT_NEAR(angle, expected, 1e-3f) << "at " << u;
        const Vec3f e = (pts[out->strandPointCount(s) - 1] - pts[out->strandPointCount(s) - 2]).normalized();
        EXPECT_NEAR(std::atan2(e.z * side, e.x), expected, 1e-3f) << "straight lines: no curl";
    }
    // A line bending toward the shaft's tip curls the barbs that way.
    shape.flow = {{1, {{0.5f, 0.0f}, {0.55f, 0.1f}, {0.7f, 0.18f}}}};
    op->params().set("shape", featherShapeToJson(shape));
    const StrandsPtr curled = f.run(*op);
    for (std::size_t s = 1; s < curled->strandCount(); ++s) {
        const Vec3f* pts = curled->strandPoints(s);
        const std::size_t n = curled->strandPointCount(s);
        const float side = channel(*curled, "side", s);
        const Vec3f d0 = pts[1] - pts[0], d1 = pts[n - 1] - pts[n - 2];
        EXPECT_GT(std::atan2(d0.z * side, d0.x), std::atan2(d1.z * side, d1.x) + 0.2f);
    }
}

TEST(Propagate, ShapeFlowLinesBendTheParamsAngle) {
    // The params turn the barbs from 60 degrees at the root to 20 at the tip. One straight line at
    // 0.5 along, at 25 degrees (the params give 40 there): every barb turns 15 degrees toward the
    // tip, still changing root to tip as the params have it. Two more lines, at 0.2 and 0.8, set
    // the barbs there and blend what they move between.
    OneShaft f;
    auto op = f.propagate();
    FeatherShape shape;
    shape.right = {{0.0f, 0.0f}, {0.2f, 0.4f}, {0.8f, 0.4f}, {1.2f, 0.0f}};
    const float deg = kPi / 180.0f;
    auto straight = [&](float along, float degrees) {
        return FeatherFlow{1, {{along, 0.0f}, {along + 0.2f * std::cos(degrees * deg), 0.2f * std::sin(degrees * deg)}}};
    };
    shape.flow = {straight(0.5f, 25.0f)};
    op->params().set("shape", featherShapeToJson(shape));
    op->params().set("angle", 60.0);
    op->params().set("angleProfile", Ramp::linear(1.0f, 1.0f / 3.0f));
    op->params().set("curl", 0.0);
    auto angles = [&](const StrandSet& out, const std::function<float(float)>& expected) {
        for (std::size_t s = 1; s < out.strandCount(); ++s) {
            const Vec3f* pts = out.strandPoints(s);
            const float u = channel(out, "shaftU", s);
            const float side = channel(out, "side", s);
            const Vec3f d = (pts[1] - pts[0]).normalized();
            EXPECT_NEAR(std::atan2(d.z * side, d.x), expected(u), 2e-3f) << "at " << u;
        }
    };
    auto params = [&](float u) { return (60.0f - 40.0f * u) * deg; };
    angles(*f.run(*op), [&](float u) { return params(u) - 15.0f * deg; });
    // Three lines: 0.2 at 60 (the params' 52: +8), 0.5 at 25 (-15), 0.8 at 28 (the params' 28: 0).
    shape.flow = {straight(0.8f, 28.0f), straight(0.2f, 60.0f), straight(0.5f, 25.0f)};
    op->params().set("shape", featherShapeToJson(shape));
    angles(*f.run(*op), [&](float u) {
        const float by = u <= 0.2f ? 8.0f : u <= 0.5f ? 8.0f - 23.0f * (u - 0.2f) / 0.3f : u <= 0.8f ? -15.0f + 15.0f * (u - 0.5f) / 0.3f : 0.0f;
        return params(u) + by * deg;
    });
}

TEST(Propagate, ShapeBarbsRunAlongAFlowLine) {
    // A line that leaves the shaft steeply and sweeps toward the tip: the barb leaving the shaft
    // where it does runs along it (the params' own even curl none here, so every barb does), and
    // on straight past its end to the outline.
    OneShaft f;
    auto op = f.propagate();
    op->params().set("count", std::int64_t{40});
    op->params().set("segments", std::int64_t{24});
    op->params().set("lift", 0.0);
    FeatherShape shape;
    shape.right = {{0.0f, 0.0f}, {0.2f, 0.5f}, {0.9f, 0.5f}, {1.2f, 0.0f}};
    const FeatherFlow drawn{1, {{0.4f, 0.0f}, {0.42f, 0.1f}, {0.5f, 0.2f}, {0.65f, 0.26f}}};
    shape.flow = {drawn};
    op->params().set("shape", featherShapeToJson(shape));
    const StrandsPtr out = f.run(*op);
    const FeatherOutline curve(drawn.points);  // (the smooth curve through its points)
    const std::vector<FeatherPoint>& line = curve.curve();
    float lineLength = 0.0f;
    for (std::size_t i = 1; i < line.size(); ++i) lineLength += std::hypot(line[i][0] - line[i - 1][0], line[i][1] - line[i - 1][1]);
    std::size_t near = 0;
    for (std::size_t s = 1; s < out->strandCount(); ++s) {
        if (channel(*out, "side", s) < 0) continue;
        if (near == 0 || std::abs(channel(*out, "shaftU", s) - 0.4f) < std::abs(channel(*out, "shaftU", near) - 0.4f)) near = s;
    }
    ASSERT_GT(near, 0u);
    const Vec3f* pts = out->strandPoints(near);
    float walked = 0.0f;
    for (std::size_t i = 1; i < out->strandPointCount(near) && walked < lineLength; ++i) {
        walked += (pts[i] - pts[i - 1]).length();
        const FeatherPoint p{0.4f + (pts[i].x - pts[0].x), pts[i].z - pts[0].z};
        float closest = std::numeric_limits<float>::infinity();
        for (const FeatherPoint& q : line) closest = std::min(closest, std::hypot(p[0] - q[0], p[1] - q[1]));
        EXPECT_LT(closest, 0.012f) << "point " << i << " of the barb";
    }
    const Vec3f& tip = pts[out->strandPointCount(near) - 1];
    EXPECT_GT(tip.z - pts[0].z, 0.3f) << "on past the line's end, to the outline";
}

TEST(Propagate, ShapeMorphsTowardAnotherDesign) {
    // A shaft on a transition (featherMorphTo 2, featherMorphShape 0.5) grows its shape halfway to
    // design 2's (morphDesigns): the vane's width between the two.
    FeatherShape wide;
    wide.right = {{0.1f, 0.0f}, {0.4f, 0.4f}, {0.8f, 0.3f}, {1.0f, 0.0f}};
    FeatherShape slim;
    slim.right = {{0.1f, 0.0f}, {0.5f, 0.1f}, {1.0f, 0.0f}};
    slim.notches = {{1, 0.5f, 0.1f}};
    slim.down = 0.3f;
    const FeatherShape half = featherShapeBlend(wide, slim, 0.5f);
    EXPECT_EQ(featherShapeBlend(wide, slim, 0.0f), wide);
    EXPECT_EQ(featherShapeBlend(wide, slim, 1.0f), slim);
    EXPECT_TRUE(half.left.empty()) << "both mirrored: so is the blend";
    ASSERT_EQ(half.notches.size(), 1u);
    EXPECT_NEAR(half.notches[0].width, 0.05f, 1e-6f);
    EXPECT_NEAR(half.down, 0.15f, 1e-6f);
    auto widest = [](const StrandSet& out) {
        float most = 0.0f;
        for (std::size_t s = 0; s < out.strandCount(); ++s) {
            const Vec3f* pts = out.strandPoints(s);
            for (std::size_t i = 0; i < out.strandPointCount(s); ++i) most = std::max(most, std::abs(pts[i].z - pts[0].z));
        }
        return most;
    };
    OneShaft f;
    auto op = f.propagate();
    op->params().set("count", std::int64_t{30});
    op->params().set("shape", featherShapeToJson(wide));
    op->params().set("morphDesigns", nlohmann::json{{"2", {{"shape", featherShapeToJson(slim)}}}}.dump());
    const float wideWidth = widest(*f.run(*op));
    auto morphed = [&](float by) {
        auto shaft = std::make_shared<StrandSet>(*f.shaft);
        shaft->addStrandChannel(kFeatherMorphToChannel, 2.0f);
        shaft->addStrandChannel(kFeatherMorphShapeChannel, by);
        return widest(*f.run(*op, StrandsPtr(shaft)));
    };
    EXPECT_NEAR(morphed(0.0f), wideWidth, 1e-6f);
    const float halfWidth = morphed(0.5f), slimWidth = morphed(1.0f);
    EXPECT_LT(slimWidth, 0.6f * wideWidth);
    EXPECT_GT(halfWidth, slimWidth + 0.2f * (wideWidth - slimWidth));
    EXPECT_LT(halfWidth, wideWidth - 0.2f * (wideWidth - slimWidth));
}

TEST(Propagate, PlumageMorphsTowardAnotherDesign) {
    // A shaft on a transition (featherMorphTo 2, featherMorphPlumage) grows barbs part way to
    // design 2's: as many as between the two counts, as long as between the two lengths.
    OneShaft f;
    auto op = f.propagate();
    op->params().set("count", std::int64_t{10});
    op->params().set("length", 0.2);
    op->params().set("morphDesigns", nlohmann::json{{"2", {{"count", 30}, {"length", 0.6}}}}.dump());
    auto grown = [&](float by, int* barbs, float* longest) {
        auto shaft = std::make_shared<StrandSet>(*f.shaft);
        shaft->addStrandChannel(kFeatherMorphToChannel, 2.0f);
        shaft->addStrandChannel(kFeatherMorphPlumageChannel, by);
        const StrandsPtr out = f.run(*op, StrandsPtr(shaft));
        *barbs = 0;
        *longest = 0.0f;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            if (channel(*out, "isShaft", s) > 0.5f) continue;
            ++*barbs;
            *longest = std::max(*longest, arcLength(out->strandPoints(s), out->strandPointCount(s)));
        }
    };
    int none = 0, half = 0, all = 0;
    float shortest = 0.0f, middle = 0.0f, longest = 0.0f;
    grown(0.0f, &none, &shortest);
    grown(0.5f, &half, &middle);
    grown(1.0f, &all, &longest);
    EXPECT_EQ(none, 2 * 10);
    EXPECT_EQ(half, 2 * 20);
    EXPECT_EQ(all, 2 * 30);
    EXPECT_NEAR(middle / shortest, 2.0f, 0.15f);
    EXPECT_NEAR(longest / shortest, 3.0f, 0.4f);  // (more barbs: one nearer the profile's peak)
    // The shape channel alone leaves the plumage be.
    auto shaft = std::make_shared<StrandSet>(*f.shaft);
    shaft->addStrandChannel(kFeatherMorphToChannel, 2.0f);
    shaft->addStrandChannel(kFeatherMorphShapeChannel, 1.0f);
    EXPECT_EQ(f.run(*op, StrandsPtr(shaft))->strandCount(), f.run(*op)->strandCount());
}

TEST(BlendShading, MixesAnotherDesignsShadingIn) {
    // Three strands on a transition toward design 2 (none, half, all the way), blue; their
    // shading as design 2 gives it, red: mixed that far. Design 2's side without a look (no color
    // channels): the default look's.
    auto strands = std::make_shared<StrandSet>();
    for (StrandId id = 1; id <= 3; ++id) {
        const Vec3f root{static_cast<float>(id), 0.0f, 0.0f};
        strands->addStrand(id, {root, root + Vec3f{0, 1, 0}}, {0.01f, 0.01f}, StrandRoot{});
    }
    strands->addStrandChannel(kFeatherMorphToChannel, 2.0f);
    strands->addStrandChannel(kFeatherMorphShadingChannel, 0.0f) = {0.0f, 0.5f, 1.0f};
    for (const char* c : {"colorR", "colorG"}) strands->addStrandChannel(c, 0.0f);
    strands->addStrandChannel("colorB", 1.0f);
    auto red = std::make_shared<StrandSet>(*strands);
    *red->mutableStrandChannel("colorR") = {1.0f, 1.0f, 1.0f};
    *red->mutableStrandChannel("colorB") = {0.0f, 0.0f, 0.0f};
    auto op = OperatorRegistry::instance().create(op::kBlendShading);
    op->params().set("id", std::int64_t{2});
    EvalContext ctx;
    StrandsPtr out = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(StrandsPtr(strands)), Value(StrandsPtr(red))}));
    ASSERT_EQ(out->strandCount(), 3u);
    for (std::size_t s = 0; s < 3; ++s) {
        const float w = static_cast<float>(s) * 0.5f;
        EXPECT_NEAR(channel(*out, "colorR", s), w, 1e-6f);
        EXPECT_NEAR(channel(*out, "colorB", s), 1.0f - w, 1e-6f);
    }
    // Toward another design: as it was.
    op->params().set("id", std::int64_t{3});
    out = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(StrandsPtr(strands)), Value(StrandsPtr(red))}));
    EXPECT_EQ(channel(*out, "colorR", 2), 0.0f);
    // Design 2 without a look: toward the default one (not black).
    op->params().set("id", std::int64_t{2});
    auto plain = std::make_shared<StrandSet>(*strands);
    for (const char* c : {"colorR", "colorG", "colorB"}) plain->removeStrandChannel(c);
    out = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(StrandsPtr(strands)), Value(StrandsPtr(plain))}));
    EXPECT_GT(channel(*out, "colorR", 2) + channel(*out, "colorG", 2), 0.05f);
    EXPECT_LT(channel(*out, "colorB", 2), 0.9f);
}

TEST(Propagate, ShapeNotchesPartTheVane) {
    // A notch halfway along the right outline: a gap of its width opens there, the tips on the
    // outline but for the notch's own gather (its barbs drawn a little in, away from it), and the
    // vane is two splits (clumpId); no splits asked for, so nothing else gathers.
    OneShaft f;
    auto op = f.propagate();
    op->params().set("count", std::int64_t{40});
    FeatherShape shape = twoVanes();
    shape.notches.push_back({1, 0.5f, 0.1f});
    op->params().set("shape", featherShapeToJson(shape));
    const FeatherOutline right(shape.right);
    const FeatherPoint notch = right.pointAt(0.5f);
    float outlineLength = 0.0f;
    for (std::size_t i = 1; i < right.curve().size(); ++i) {
        outlineLength += std::hypot(right.curve()[i][0] - right.curve()[i - 1][0], right.curve()[i][1] - right.curve()[i - 1][1]);
    }
    auto nearest = [&](const StrandSet& out, std::set<float>* rightClumps, std::set<float>* leftClumps, float offOutline = 1e-4f) {
        float closest = std::numeric_limits<float>::infinity();
        for (std::size_t s = 1; s < out.strandCount(); ++s) {
            const bool onRight = channel(out, "side", s) > 0;
            (onRight ? rightClumps : leftClumps)->insert(channel(out, "clumpId", s));
            if (!onRight) continue;
            const Vec3f tip = out.strandPoints(s)[out.strandPointCount(s) - 1];
            EXPECT_LT(distanceToCurve(right.curve(), tip.x - 0.5f, tip.z - 1.0f), offOutline) << "tips stay on the outline";
            closest = std::min(closest, std::hypot(tip.x - 0.5f - notch[0], tip.z - 1.0f - notch[1]));
        }
        return closest;
    };
    std::set<float> leftClumps, rightClumps;
    const float gap = nearest(*f.run(*op), &rightClumps, &leftClumps, 0.01f);
    EXPECT_GT(gap, 0.9f * 0.5f * 0.1f * outlineLength);
    EXPECT_EQ(leftClumps.size(), 1u);
    EXPECT_EQ(rightClumps.size(), 2u);
    // Without the notch: a tip near where it was, one split a vane.
    op->params().set("shape", featherShapeToJson(twoVanes()));
    std::set<float> plainLeft, plainRight;
    EXPECT_LT(nearest(*f.run(*op), &plainRight, &plainLeft), 0.5f * 0.5f * 0.1f * outlineLength);
    EXPECT_EQ(plainRight.size(), 1u);
    // Closed (width 0, as the designer's slider or wheel steps down to it): no gap, no split, the
    // vane as without it.
    FeatherShape closed = twoVanes();
    closed.notches.push_back({1, 0.5f, 0.1f});
    setFeatherNotchWidth(closed, 0, 0.0004f);
    EXPECT_EQ(closed.notches[0].width, 0.0f) << "a hair's width snaps closed";
    op->params().set("shape", featherShapeToJson(closed));
    std::set<float> closedLeft, closedRight;
    EXPECT_LT(nearest(*f.run(*op), &closedRight, &closedLeft), 0.5f * 0.5f * 0.1f * outlineLength);
    EXPECT_EQ(closedRight.size(), 1u);
}

TEST(Propagate, ShapeNotchesOpenWithTheirWidth) {
    // A notch's V opens as its width grows from 0, never all at once: with random splits too (whose
    // gathering once jumped as the notch cut the vane) and without.
    OneShaft f;
    auto op = f.propagate();
    op->params().set("count", std::int64_t{40});
    for (const double splits : {0.0, 2.0}) {
        op->params().set("splits", splits);
        op->params().set("splitAmount", 0.5);
        op->params().set("shape", featherShapeToJson(twoVanes()));
        const StrandSet plain = *f.run(*op);
        auto moved = [&](float width) {
            FeatherShape shape = twoVanes();
            shape.notches.push_back({1, 0.5f, width});
            op->params().set("shape", featherShapeToJson(shape));
            const StrandSet out = *f.run(*op);
            EXPECT_EQ(out.strandCount(), plain.strandCount());
            float most = 0.0f;
            for (std::size_t s = 0; s < std::min(out.strandCount(), plain.strandCount()); ++s) {
                const std::size_t n = out.strandPointCount(s);
                most = std::max(most, (out.strandPoints(s)[n - 1] - plain.strandPoints(s)[n - 1]).length());
            }
            return most;
        };
        const float hair = moved(0.001f), some = moved(0.01f), open = moved(0.05f);
        EXPECT_GT(open, 0.01f) << "splits " << splits << ": a V opens";
        EXPECT_LT(hair, 0.06f * open) << "splits " << splits << ": a hair's width barely opens it";
        EXPECT_GT(some, hair) << "splits " << splits;
        EXPECT_LT(some, open) << "splits " << splits;
    }
}

TEST(Propagate, ShapeDownZone) {
    OneShaft f;
    auto op = f.propagate();
    FeatherShape shape = twoVanes();
    shape.down = 0.4f;
    op->params().set("shape", featherShapeToJson(shape));
    op->params().set("downCount", std::int64_t{6});
    op->params().set("down", 0.0);  // (not read: the shape's)
    const StrandsPtr out = f.run(*op);
    const std::vector<float>* isDown = out->strandChannel("isDown");
    ASSERT_NE(isDown, nullptr);
    int down = 0, vane = 0;
    for (std::size_t s = 1; s < out->strandCount(); ++s) {
        const float u = channel(*out, "shaftU", s);
        if ((*isDown)[s] > 0.5f) {
            ++down;
            EXPECT_GT(u, 0.1f);
            EXPECT_LT(u, 0.4f);
        } else {
            ++vane;
            EXPECT_GT(u, 0.4f);
        }
    }
    EXPECT_EQ(down, 12);
    EXPECT_EQ(vane, 20);
    bool declared = false;
    for (const ChannelWrite& w : op->channelWrites()) declared = declared || w.name == "isDown";
    EXPECT_TRUE(declared);
}

TEST(Propagate, ShapeThatIsNotAShapeIsAnError) {
    OneShaft f;
    auto op = f.propagate();
    op->params().set("shape", std::string(R"({"left": 3})"));
    EXPECT_THROW(f.run(*op), GraphError);
}

}  // namespace
}  // namespace groomlab
