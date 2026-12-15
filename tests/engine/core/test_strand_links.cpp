// SPDX-License-Identifier: Apache-2.0
// Strands grown along others (Scatter Along) stay on them through every node after it that moves
// strands (strand_links.h, riding.cpp).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "groomlab/graph.h"
#include "groomlab/map_ref.h"
#include "groomlab/operators.h"
#include "groomlab/scalp_history.h"
#include "groomlab/strand_links.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

using Params = std::map<std::string, ParamValue>;

std::unique_ptr<Operator> make(const std::string& type, const Params& params = {}) {
    auto op = OperatorRegistry::instance().create(type);
    for (const auto& [k, v] : params) op->params().set(k, v);
    return op;
}

// A value as a node's input.
class HeldOp : public Operator {
public:
    HeldOp(Value value, PortType type) : value_(std::move(value)), type_(type) {}
    std::string typeName() const override { return "TestHeld"; }
    std::vector<PortSpec> inputs() const override { return {}; }
    PortSpec output() const override { return {"out", type_}; }
    Value evaluate(const EvalContext&, const std::vector<Value>&) const override { return value_; }

private:
    Value value_;
    PortType type_;
};

struct Scene {
    MeshPtr scalp = test::makePlane(4);
    ExternalInputs ext;
    EvalContext ctx;
    Scene() {
        ext.set("scalp", scalp, 1);
        ctx.externals = &ext;
    }
};

// `op` on `in` through a graph, as a groom runs it.
StrandsPtr through(std::unique_ptr<Operator> op, const StrandsPtr& in, const EvalContext& ctx, const std::map<int, std::pair<Value, PortType>>& more = {}) {
    Graph graph;
    const NodeId source = graph.addNode(std::make_unique<HeldOp>(Value(in), PortType::Strands));
    const NodeId id = graph.addNode(std::move(op));
    graph.connect(source, id, 0);
    for (const auto& [slot, held] : more) {
        graph.connect(graph.addNode(std::make_unique<HeldOp>(held.first, held.second)), id, static_cast<std::size_t>(slot));
    }
    return graph.evaluateStrands(id, ctx);
}

// Crooked branches on the plane, twigs along them, and sprigs along the twigs and branches.
StrandsPtr branched(const Scene& scene, int scatters = 2) {
    auto branches = std::make_shared<StrandSet>();
    for (int i = 0; i < 12; ++i) {
        const StrandRoot root{(5 * i) % static_cast<int>(scene.scalp->triangleCount()), 0.25f + 0.01f * static_cast<float>(i % 7), 0.3f};
        std::vector<Vec3f> points = test::straightCurve(scene.scalp->position(root), {0.1f, 1.0f, 0.05f}, 10);
        for (std::size_t k = 1; k < points.size(); ++k) {
            points[k].x += 0.06f * std::sin(1.3f * static_cast<float>(k) + static_cast<float>(i));
            points[k].z += 0.05f * std::cos(0.9f * static_cast<float>(k));
        }
        branches->addStrand(static_cast<StrandId>(i + 1), points, std::vector<float>(points.size(), 0.02f), root);
    }
    StrandsPtr strands = branches;
    for (int k = 0; k < scatters; ++k) {
        strands = through(make(op::kScatterAlong, {{"count", std::int64_t{5}}, {"seed", std::int64_t{k}}, {"length", k == 0 ? 0.5 : 0.2}}),
                          strands, scene.ctx);
    }
    return strands;
}

Vec3f pointAlong(const StrandSet& s, std::size_t strand, float u) {
    const Vec3f* p = s.strandPoints(strand);
    const std::size_t n = s.strandPointCount(strand);
    float total = 0.0f, before = 0.0f;
    for (std::size_t i = 1; i < n; ++i) total += (p[i] - p[i - 1]).length();
    for (std::size_t i = 1; i < n; ++i) {
        const float length = (p[i] - p[i - 1]).length();
        if (length > 0.0f && (before + length >= u * total || i + 1 == n)) return p[i - 1] + (p[i] - p[i - 1]) * ((u * total - before) / length);
        before += length;
    }
    return p[0];
}

// The farthest a strand starts from where it grows on its parent, and the most each level's tips moved.
struct Seen {
    float off = 0.0f;
    std::vector<float> moved;
};
Seen look(const StrandSet& in, const StrandSet& out) {
    const StrandLinks links = strandLinks(in);
    Seen seen;
    seen.moved.assign(links.levels.size(), 0.0f);
    for (std::size_t l = 0; l < links.levels.size(); ++l) {
        for (const std::uint32_t s : links.levels[l]) {
            const std::size_t tip = in.strandPointCount(s) - 1;
            seen.moved[l] = std::max(seen.moved[l], (out.strandPoints(s)[tip] - in.strandPoints(s)[tip]).length());
            if (l > 0) seen.off = std::max(seen.off, (out.strandPoints(s)[0] - pointAlong(out, links.parent[s], links.place[s])).length());
        }
    }
    return seen;
}

constexpr float kOn = 5e-4f;  // (on it: float lengths of a strand of 1)

TEST(StrandLinks, AChainOfScatterAlongsKeepsEveryLevel) {
    const Scene scene;
    const StrandsPtr in = branched(scene);
    const StrandLinks links = strandLinks(*in);
    ASSERT_EQ(links.levels.size(), 3u);
    EXPECT_EQ(links.levels[0].size(), 12u);             // the branches
    EXPECT_EQ(links.levels[1].size(), 12u * 5u * 2u);   // twigs and sprigs on them
    EXPECT_EQ(links.levels[2].size(), 12u * 5u * 5u);   // sprigs on the twigs
    for (std::size_t l = 1; l < 3; ++l) {
        for (const std::uint32_t s : links.levels[l]) {
            EXPECT_LT((in->strandPoints(s)[0] - pointAlong(*in, links.parent[s], links.place[s])).length(), 1e-4f);
        }
    }
    // Two of them merged: each strand on its own set's (the second's numbers moved on alike).
    const auto merge = make(op::kMerge, {});
    for (const StrandsPtr& first : {in, branched(scene, 0)}) {
        const StrandsPtr merged = valueAs<StrandsPtr>(merge->evaluate(scene.ctx, {first, in}));
        const StrandLinks both = strandLinks(*merged);
        ASSERT_EQ(both.levels.size(), 3u);
        const std::size_t offset = first->strandCount();
        for (std::size_t s = 0; s < in->strandCount(); ++s) {
            EXPECT_EQ(both.parent[offset + s], links.parent[s] == StrandLinks::kNone ? StrandLinks::kNone : offset + links.parent[s]);
        }
    }
}

// The nodes that move strands, set to move these.
struct Case {
    std::string type;
    Params params;
    enum class Second { None, Mesh, Guides, Strands } second = Second::None;  // its second input
};
std::vector<Case> movingNodes() {
    return {
        {op::kWind, {{"strength", 1.0}, {"hairScale", 20.0}}},
        {op::kGravity, {{"strength", 1.0}, {"hairScale", 20.0}}},
        {op::kBend, {{"angle", 60.0}}},
        {op::kLay, {}},
        {op::kNoise, {{"amplitude", 0.2}, {"frequency", 2.0}}},
        {op::kCurl, {{"radius", 0.1}, {"frequency", 2.0}}},
        {op::kLength, {{"length", 0.6}, {"randomness", 0.3}}},
        {op::kTwist, {{"turns", 0.5}}, Case::Second::Guides},
        {op::kRoll, {{"length", 0.5}, {"radius", 0.1}}},
        {op::kSmooth, {{"strength", 1.0}, {"scale", 1.0}}},
        {op::kSpectrum, {{"lowGain", 0.0}, {"midGain", 0.0}, {"lowWavelength", 0.5}, {"highWavelength", 0.1}}},
        {op::kDisplace, {{"distance", 0.2}}},
        {op::kFlyaway, {{"distance", 0.3}, {"fraction", 1.0}}},
        {op::kStatic, {{"strength", 1.0}}},
        {op::kSelfCollide, {{"packing", 0.02}, {"distance", 4.0}}},
        {op::kMeshCut, {}, Case::Second::Mesh},
        {op::kCollide, {}, Case::Second::Mesh},
        {op::kRepel, {}, Case::Second::Guides},
        {op::kRestoreLength, {}, Case::Second::Strands},
        {op::kDirection, {{"lift", 20.0}}},
        {op::kPart, {}},
        {op::kWet, {{"wetness", 1.0}, {"clumpSize", 0.3}, {"hairScale", 200.0}}},
        {op::kTangle, {{"strength", 1.0}}},
        {op::kBlendNeighbors, {{"strength", 1.0}}},
        {op::kTransform, {{"rotate", Vec3f{30.0f, 40.0f, 0.0f}}, {"translate", Vec3f{0.2f, 0.3f, 0.0f}}, {"scale", 1.3}}},
    };
}

MeshPtr planeAt(float y) {
    const MeshPtr plane = test::makePlane(4, 2.0f);
    std::vector<Vec3f> points = plane->points();
    for (Vec3f& p : points) p.y = y;
    return std::make_shared<const ScalpMesh>(std::move(points), plane->triangles());
}

TEST(Riding, EveryNodeKeepsStrandsOnTheOnesTheyGrowOn) {
    const Scene scene;
    const StrandsPtr in = branched(scene);
    ASSERT_LT(look(*in, *in).off, kOn);
    const Value guides = make(op::kToGuides)->evaluate(scene.ctx, {branched(scene, 0)});
    const StrandsPtr shorter = through(make(op::kLength, {{"length", 0.6}}), in, scene.ctx);
    for (const Case& c : movingNodes()) {
        for (const std::string affect : {"all", "grown", "half", "parents"}) {
            SCOPED_TRACE(c.type + ", affect " + affect);
            auto op = make(c.type, c.params);
            MapRef map;
            map.source = MapRef::Source::Attribute;
            map.name = "grown";
            if (affect == "parents") std::swap(map.min, map.max);
            if (affect == "half") op->params().set("affect", 0.5);
            else if (affect != "all") op->params().set("affect", map);
            std::map<int, std::pair<Value, PortType>> more;
            if (c.second == Case::Second::Mesh) more[1] = {Value(planeAt(0.7f)), PortType::Mesh};
            if (c.second == Case::Second::Guides) more[1] = {guides, PortType::Guides};
            if (c.second == Case::Second::Strands) more[1] = {Value(shorter), PortType::Strands};
            const StrandsPtr out = through(std::move(op), in, scene.ctx, more);
            ASSERT_TRUE(out);
            ASSERT_EQ(out->ids(), in->ids());
            const Seen seen = look(*in, *out);
            EXPECT_LT(seen.off, kOn);
            // (Clump's own, Wet, moves the strands grown on others alone; a Part needs a part.)
            const bool still = c.type == op::kPart, grownOnly = c.type == op::kWet;
            if (!still && affect != "grown" && !grownOnly) EXPECT_GT(seen.moved[0], 1e-3f);
            if (affect == "grown") EXPECT_EQ(seen.moved[0], 0.0f);
            if (!still && affect != "grown" && !(grownOnly && affect == "parents")) EXPECT_GT(seen.moved[1] + seen.moved[2], 1e-3f);
            for (const Vec3f& p : out->positions()) ASSERT_TRUE(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z));
        }
    }
}

TEST(Riding, ANodeOnItsOwnTakesThemOff) {
    // (What the graph's rule mends: without it these strands come off their branches.)
    const Scene scene;
    const StrandsPtr in = branched(scene);
    for (const char* type : {op::kGravity, op::kNoise, op::kTransform}) {
        const std::vector<Case> cases = movingNodes();
        const auto c = std::find_if(cases.begin(), cases.end(), [&](const Case& k) { return k.type == type; });
        const StrandsPtr alone = valueAs<StrandsPtr>(make(type, c->params)->evaluate(scene.ctx, {in}));
        EXPECT_GT(look(*in, *alone).off, 0.02f) << type;
    }
}

TEST(Riding, EveryNodeThatMovesStrandsSaysHow) {
    // A node that hands on the strands it took says in strand_links.cpp (ridingOf) how it treats the
    // ones grown along others, or is listed here: it moves no strand, or is meant to move each alone.
    const std::set<std::string> none = {
        op::kWidth, op::kHairColor, op::kBands, op::kFeatherColor, op::kRenderData, op::kAttribute, op::kGroup, op::kSmoothChannel,
        op::kDebug, op::kPickDesign, op::kBlendShading,  // widths, colors and channels
        op::kClump, op::kWet,    // gather the strands along each parent, the parents still
        op::kBraid, op::kPlume,  // lay strands along paths and feathers of their own
        op::kSculptStrands, op::kScript,  // each strand as the artist moves it
    };
    const OperatorRegistry& registry = OperatorRegistry::instance();
    for (const std::string& type : registry.typeNames()) {
        if (type.rfind("Test", 0) == 0) continue;
        const auto op = registry.create(type);
        const std::vector<PortSpec> inputs = op->inputs();
        const std::vector<ParamSpec> common = commonParamSpecs(*op);
        const bool affect = std::any_of(common.begin(), common.end(), [](const ParamSpec& s) { return s.name == kAffectParam; });
        if (!affect) continue;
        EXPECT_NE(ridingOf(type) == Riding::None, none.count(type) == 0) << type;
    }
}

TEST(Riding, GravityTurnsNothingPastDown) {
    // Carried down with its branch and then pulled itself, a twig hangs; pulled first and then
    // turned over with its branch, it would point up again.
    const Scene scene;
    const StrandsPtr in = branched(scene);
    const StrandsPtr out = through(make(op::kGravity, {{"hairScale", 100.0}}), in, scene.ctx);
    const StrandLinks links = strandLinks(*in);
    for (std::size_t l = 0; l < links.levels.size(); ++l) {
        float mean = 0.0f;
        for (const std::uint32_t s : links.levels[l]) {
            const std::size_t n = out->strandPointCount(s);
            mean += (out->strandPoints(s)[n - 1] - out->strandPoints(s)[n - 2]).normalized().y;
        }
        EXPECT_LT(mean / static_cast<float>(links.levels[l].size()), -0.6f) << "level " << l;
    }
}

TEST(Riding, AnAimedBranchTakesItsTwigsAsTheyStand) {
    const Scene scene;
    const StrandsPtr in = branched(scene, 1);
    const StrandsPtr out = through(make(op::kDirection, {{"lift", 20.0}}), in, scene.ctx);
    const StrandLinks links = strandLinks(*in);
    const auto shapeOf = [&](const StrandSet& s, std::uint32_t k) {  // how far its tip is from its branch's root and tip
        const std::uint32_t p = links.parent[k];
        const Vec3f tip = s.strandPoints(k)[s.strandPointCount(k) - 1];
        return Vec3f{(tip - s.strandPoints(p)[0]).length(), (tip - s.strandPoints(p)[s.strandPointCount(p) - 1]).length(), 0.0f};
    };
    ASSERT_EQ(links.levels.size(), 2u);
    for (const std::uint32_t k : links.levels[1]) EXPECT_LT((shapeOf(*in, k) - shapeOf(*out, k)).length(), 1e-3f);
}

TEST(Riding, JiggleTakesTheWholeBranch) {
    Scene scene;
    std::vector<std::vector<Vec3f>> past;
    for (int k = 1; k <= 8; ++k) {
        std::vector<Vec3f> points = scene.scalp->points();
        for (Vec3f& p : points) p.x -= 0.1f * static_cast<float>(std::min(k, 5));
        past.push_back(std::move(points));
    }
    const ScalpHistoryPtr history = ScalpHistory::make(1.0 / 24.0, std::move(past));
    scene.ext.set("scalpHistory", history, history->hash);
    const StrandsPtr in = branched(scene);
    const Seen seen = look(*in, *through(make(op::kJiggle, {{"hairScale", 30.0}}), in, scene.ctx));
    EXPECT_LT(seen.off, kOn);
    for (const float moved : seen.moved) EXPECT_GT(moved, 0.01f);
}

TEST(Riding, NothingToDoHandsTheStrandsOn) {
    const Scene scene;
    const StrandsPtr in = branched(scene);
    EXPECT_EQ(through(make(op::kWind, {{"strength", 0.0}}), in, scene.ctx).get(), in.get());
}

}  // namespace
}  // namespace groomlab
