// SPDX-License-Identifier: Apache-2.0
// Scales (scales.h): the Instance node's mode scales, the built-in plates, the bend onto the skin,
// the roof-tile lift, the per-scale data and the timings at 50k scales.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "groomlab/curve.h"
#include "groomlab/export_view.h"
#include "groomlab/flow.h"
#include "groomlab/frames.h"
#include "groomlab/graph.h"
#include "groomlab/graph_io.h"
#include "groomlab/groom.h"
#include "groomlab/groom_session.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/operators.h"
#include "groomlab/param_conditions.h"
#include "groomlab/presets.h"
#include "groomlab/random.h"
#include "groomlab/scale_placement.h"
#include "groomlab/scales.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

// A sphere with uvs (longitude, latitude), as a body's skin.
std::shared_ptr<const ScalpMesh> uvSphere(float radius, int rings = 48, int segments = 96) {
    auto mesh = std::make_shared<ScalpMesh>(*test::makeSphere(rings, segments, radius));
    std::vector<ScalpMesh::UV> uvs;
    for (const auto& tri : mesh->triangles()) {
        for (const std::int32_t v : tri) {
            const Vec3f& p = mesh->points()[static_cast<std::size_t>(v)];
            uvs.push_back({0.5f + std::atan2(p.z, p.x) / 6.2831853f, std::acos(std::clamp(p.y / radius, -1.0f, 1.0f)) / 3.14159265f});
        }
    }
    mesh->setCornerUVs(std::move(uvs));
    return mesh;
}

// Scatter on `skin`, combed down along it, a Width, then Scales.
struct ScaleGraph {
    Graph g;
    ExternalInputs ext;
    MeshPtr skin;
    NodeId scalp = 0, scatter = 0, comb = 0, width = 0, color = 0, scales = 0;

    explicit ScaleGraph(MeshPtr mesh, double density, double length = 1.0, double strandWidth = 0.6) : skin(std::move(mesh)) {
        ext.set("scalp", skin, skin->surfaceHash());
        scalp = g.addNode(op::kScalp);
        scatter = g.addNode(op::kScatter);
        g.node(scatter).params().set("density", density);
        g.node(scatter).params().set("length", length);
        comb = g.addNode(op::kBend);  // laid down the body (-y on the skin)
        g.node(comb).params().set("angle", 180.0);
        g.node(comb).params().set("end", 0.0);
        g.node(comb).params().set("along", std::string("direction"));
        g.node(comb).params().set("direction", Vec3f{0, -1, 0});
        width = g.addNode(op::kWidth);
        g.node(width).params().set("width", strandWidth);
        color = g.addNode(op::kHairColor);
        g.node(color).params().set("melaninRandom", 0.3);
        scales = g.addNode(op::kScales);
        auto& p = g.node(scales).params();
        p.set("prototype", std::string("groomlab:scale"));
        p.set("sizeBy", std::string("strands"));  // the strands' lengths and widths (the tests below)
        p.set("scaleRandom", 0.0);
        p.set("spinRandom", 0.0);
        g.connect(scalp, scatter, 0);
        g.connect(scatter, comb, 0);
        g.connect(comb, width, 0);
        g.connect(width, color, 0);
        g.connect(color, scales, 0);
    }
    ParamSet& params() { return g.node(scales).params(); }
    StrandsPtr eval(NodeId id) {
        EvalContext ctx;
        ctx.externals = &ext;
        return g.evaluateStrands(id, ctx);
    }
    StrandsPtr eval() { return eval(scales); }
};

std::map<std::uint64_t, std::size_t> strandIndex(const StrandSet& s) {
    std::map<std::uint64_t, std::size_t> out;
    for (std::size_t i = 0; i < s.strandCount(); ++i) out[s.ids()[i]] = i;
    return out;
}

TEST(Scales, OneAtEachRootLyingOnTheSkinAlongTheStrand) {
    ScaleGraph sg(uvSphere(5.0f), 2.0);
    const StrandsPtr s = sg.eval();
    ASSERT_TRUE(s->instances());
    ASSERT_GT(s->strandCount(), 300u);
    EXPECT_EQ(s->instances()->size(), s->strandCount());  // one each, whatever the probability
    EXPECT_TRUE(s->instances()->hasScales());
    EXPECT_TRUE(s->instances()->needsRestPose());  // sized from the rest length, as fitted instances
    EXPECT_TRUE(s->instances()->hidesStrands);     // the strands only lay them out
    const auto placed = s->instances()->resolve(*s, sg.skin.get());
    ASSERT_EQ(placed.size(), s->strandCount());
    const auto index = strandIndex(*s);
    std::size_t checked = 0;
    for (const auto& p : placed) {
        ASSERT_TRUE(p.onSkin);
        const std::size_t i = index.at(s->instances()->instances[p.index].strand);
        const Vec3f* pts = s->strandPoints(i);
        const std::size_t n = s->strandPointCount(i);
        const Vec3f normal = sg.skin->normal(s->roots()[i]);
        EXPECT_LT((p.origin - pts[0]).length(), 1e-5f);                // at the root
        EXPECT_GT(p.z.normalized().dot(normal), 0.9999f);              // +Z the skin's normal
        EXPECT_NEAR(p.y.normalized().dot(normal), 0.0f, 1e-4f);        // +Y on the skin
        EXPECT_NEAR(p.x.normalized().dot(p.y.normalized()), 0.0f, 1e-4f);
        EXPECT_GT(p.x.cross(p.y).dot(p.z), 0.0f);                      // right-handed
        Vec3f chord = pts[n - 1] - pts[0];
        chord = chord - normal * chord.dot(normal);
        if (chord.length() > 0.1f) {
            EXPECT_GT(p.y.normalized().dot(chord.normalized()), 0.999f);  // along the strand
            ++checked;
        }
        EXPECT_NEAR(p.y.length(), arcLength(pts, n), 1e-3f);          // the strand's length (no rest pose here)
        EXPECT_NEAR(p.x.length(), s->widths()[s->strandBegin(i)], 1e-4f);  // its root width across
        EXPECT_NEAR(p.z.length(), p.x.length(), 1e-6f);
    }
    EXPECT_GT(checked, placed.size() / 2);

    // size scales both; scaleRandom varies them per scale, from the ID.
    sg.params().set("size", 0.5);
    sg.params().set("scaleRandom", 0.3);
    const StrandsPtr jittered = sg.eval();
    const auto smaller = jittered->instances()->resolve(*jittered, sg.skin.get());
    float lo = 1e9f, hi = 0.0f;
    for (std::size_t k = 0; k < smaller.size(); ++k) {
        const float r = smaller[k].y.length() / placed[k].y.length();
        lo = std::min(lo, r);
        hi = std::max(hi, r);
        EXPECT_NEAR(smaller[k].x.length() / placed[k].x.length(), r, 1e-3f);
    }
    EXPECT_GT(lo, 0.5f * 0.7f - 1e-3f);
    EXPECT_LT(hi, 0.5f * 1.3f + 1e-3f);
    EXPECT_GT(hi - lo, 0.15f);

    // showStrands: the strands draw and render too.
    sg.params().set("showStrands", true);
    EXPECT_FALSE(sg.eval()->instances()->hidesStrands);
    sg.params().set("showStrands", false);

    // Without the scalp, the normal the node saw.
    const auto unrooted = s->instances()->resolve(*s);
    for (std::size_t k = 0; k < placed.size(); ++k) EXPECT_GT(unrooted[k].z.normalized().dot(placed[k].z.normalized()), 0.9999f);
}

TEST(Scales, VariantsByIdAndByMap) {
    ScaleGraph sg(uvSphere(5.0f), 2.0);
    sg.params().set("prototype", std::string("groomlab:scale groomlab:scaleRound, groomlab:scaleShield"));
    const StrandsPtr s = sg.eval();
    const InstanceSet& set = *s->instances();
    EXPECT_EQ(set.prototypes, (std::vector<std::string>{"groomlab:scale", "groomlab:scaleRound", "groomlab:scaleShield"}));
    std::map<int, std::size_t> counts;
    for (const auto& i : set.instances) {
        EXPECT_EQ(i.prototype, i.variant);  // the first node: its list is the set's
        ++counts[i.variant];
    }
    ASSERT_EQ(counts.size(), 3u);
    for (const auto& [variant, n] : counts) EXPECT_GT(n, set.size() / 5) << variant;
    // The same seed, the same picks; another seed, others.
    EXPECT_EQ(sg.eval()->instances()->contentHash(), set.contentHash());
    sg.params().set("seed", std::int64_t{7});
    const StrandsPtr reseeded = sg.eval();
    std::size_t moved = 0;
    for (std::size_t k = 0; k < set.size(); ++k) moved += reseeded->instances()->instances[k].variant != set.instances[k].variant;
    EXPECT_GT(moved, set.size() / 3);

    // By a map: the top half of the body the first plate, the bottom half the last.
    sg.params().set("seed", std::int64_t{0});
    sg.params().set("variantBy", std::string("map"));
    MapRef byHeight;
    byHeight.source = MapRef::Source::Expression;
    byHeight.name = "$y > 0 ? 0 : 1";
    sg.params().set("variant", byHeight);
    const StrandsPtr mapped = sg.eval();
    const auto index = strandIndex(*mapped);
    for (const auto& i : mapped->instances()->instances) {
        const float y = mapped->strandPoints(index.at(i.strand))[0].y;
        if (std::abs(y) > 1e-3f) EXPECT_EQ(i.variant, y > 0.0f ? 0 : 2) << y;
    }

    // By a channel (an attribute map), on strands made by hand.
    auto strands = std::make_shared<StrandSet>();
    const MeshPtr plane = test::makePlane(4, 4.0f);
    for (int k = 0; k < 40; ++k) {
        const Vec3f root{0.1f * static_cast<float>(k), 0.0f, 1.0f};
        strands->addStrand(static_cast<StrandId>(k + 1), {root, root + Vec3f{0, 0, 0.5f}}, {0.2f, 0.2f}, plane->closestPoint(root).root);
    }
    auto& zone = strands->addStrandChannel("zone");
    for (int k = 0; k < 40; ++k) zone[static_cast<std::size_t>(k)] = k < 20 ? 0.2f : 0.9f;
    auto op = OperatorRegistry::instance().create(op::kScales);
    op->params().set("sizeBy", std::string("strands"));
    op->params().set("prototype", std::string("small big"));
    op->params().set("variantBy", std::string("map"));
    MapRef channel;
    channel.source = MapRef::Source::Attribute;
    channel.name = "zone";
    op->params().set("variant", channel);
    ExternalInputs ext;
    ext.set("scalp", plane, plane->surfaceHash());
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr byChannel = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(StrandsPtr(strands))}));
    for (const auto& i : byChannel->instances()->instances) EXPECT_EQ(i.variant, i.strand <= 20 ? 0 : 1);
}

// Each prototype's share (share1, share2...): the odds a scale picks it, painted per strand; all
// the same, the picks as without them. Shown, and labelled, by the list.
TEST(Scales, SharesWeighTheVariants) {
    ScaleGraph sg(uvSphere(5.0f), 2.0);
    sg.params().set("prototype", std::string("groomlab:scale groomlab:scaleRound, groomlab:scaleShield"));
    const std::uint64_t even = sg.eval()->instances()->contentHash();
    for (const char* share : {"share1", "share2", "share3"}) sg.params().set(share, 0.4);
    EXPECT_EQ(sg.eval()->instances()->contentHash(), even);  // (the same odds)
    auto counts = [&]() {
        std::map<int, std::size_t> n;
        for (const auto& i : sg.eval()->instances()->instances) ++n[i.variant];
        return n;
    };
    // 3 : 1 : 0.
    sg.params().set("share1", 1.0);
    sg.params().set("share2", 1.0 / 3.0);
    sg.params().set("share3", 0.0);
    auto n = counts();
    const std::size_t total = sg.eval()->instances()->size();
    EXPECT_EQ(n[2], 0u);
    EXPECT_NEAR(static_cast<double>(n[0]) / static_cast<double>(total), 0.75, 0.08);
    // Painted: the top half all the first plate, the bottom half all the last.
    MapRef top, bottom;
    top.source = bottom.source = MapRef::Source::Expression;
    top.name = "$y > 0 ? 1 : 0";
    bottom.name = "$y > 0 ? 0 : 1";
    sg.params().set("share1", top);
    sg.params().set("share2", 0.0);
    sg.params().set("share3", bottom);
    const StrandsPtr painted = sg.eval();
    const auto index = strandIndex(*painted);
    for (const auto& i : painted->instances()->instances) {
        const float y = painted->strandPoints(index.at(i.strand))[0].y;
        if (std::abs(y) > 1e-3f) EXPECT_EQ(i.variant, y > 0.0f ? 0 : 2) << y;
    }

    // A row for each the list names (two at least), by its name.
    const nlohmann::json specs = nlohmann::json::parse(operatorSpecsJson());
    nlohmann::json share2, share3;
    for (const nlohmann::json& op : specs) {
        if (op.value("type", std::string()) != op::kScales) continue;
        for (const nlohmann::json& p : op["params"]) {
            if (p["name"] == "share2") share2 = p;
            if (p["name"] == "share3") share3 = p;
        }
    }
    ASSERT_TRUE(share3.is_object());
    EXPECT_TRUE(share3.value("mappable", false));
    const nlohmann::json two = "groomlab:scale, myScale", three = "groomlab:scale myScale \"My Plate\"";
    EXPECT_FALSE(conditionHolds(share3["showWhen"], two));
    EXPECT_TRUE(conditionHolds(share3["showWhen"], three));
    EXPECT_TRUE(conditionHolds(share2["showWhen"], two));
    EXPECT_EQ(paramListLabel(share2, two), "myScale");
    EXPECT_EQ(paramListLabel(share3, three), "My Plate");
    EXPECT_EQ(paramListLabel(share3, two), "");
}

// Each vertex's height above the skin: along the closest point's normal.
float heightAbove(const ScalpMesh& skin, const Vec3f& p) {
    const SurfacePoint sp = skin.closestPoint(p);
    return (p - sp.position).dot(sp.normal);
}

TEST(Scales, ConformKeepsEveryVertexAboveTheSkin) {
    // Big plates on a small sphere (each about a third of its radius long): flat, their tips
    // would stand well off it.
    ScaleGraph sg(uvSphere(3.0f), 0.5, 1.2, 0.8);
    sg.params().set("offset", 0.02);
    sg.params().set("tile", 0.0);
    sg.params().set("stack", 0.0);
    const StrandsPtr s = sg.eval();
    const auto bent = buildScaleMesh(*s, sg.skin);
    ASSERT_TRUE(bent);
    ASSERT_GT(bent->scales.size(), 20u);
    EXPECT_EQ(bent->vertexCount(), bent->scales.size() * builtinPrototype("groomlab:scale")->points.size());
    float lowest = 1e9f, highestBent = 0.0f;
    for (const Vec3f& p : bent->points) {
        const float h = heightAbove(*sg.skin, p);
        lowest = std::min(lowest, h);
        highestBent = std::max(highestBent, h);
    }
    EXPECT_GT(lowest, 0.02f - 2e-3f);  // never inside, at least the offset off it
    // Rigid (conform off): the same plates stand off the curve.
    sg.params().set("conform", false);
    const auto rigid = buildScaleMesh(*sg.eval(), sg.skin);
    float highestRigid = 0.0f;
    for (const Vec3f& p : rigid->points) highestRigid = std::max(highestRigid, heightAbove(*sg.skin, p));
    const float plate = 0.8f * 0.14f;  // the plate's height at its root width (the dome and keel)
    EXPECT_LT(highestBent, 0.02f + 4.5f * plate);  // (where plates overlap, tipped up over a few)
    EXPECT_GT(highestRigid, highestBent + 0.05f);
    // Normals still face out.
    std::size_t outward = 0;
    for (std::size_t v = 0; v < bent->vertexCount(); ++v) {
        outward += bent->normals[v].dot(sg.skin->closestPoint(bent->points[v]).normal) > -0.2f ? 1 : 0;
    }
    EXPECT_GT(outward, bent->vertexCount() * 55 / 100);  // (the undersides and their edge, two fifths of the plate, face in)
}

TEST(Scales, TileAndLiftRaiseTheTips) {
    // One strand on a plane, along +X: the tip vertex is the one farthest along.
    const MeshPtr plane = test::makePlane(4, 4.0f);
    auto strands = std::make_shared<StrandSet>();
    const Vec3f root{1.0f, 0.0f, 2.0f};
    strands->addStrand(1, {root, root + Vec3f{0.5f, 0, 0}, root + Vec3f{1.0f, 0, 0}}, {0.5f, 0.5f, 0.5f}, plane->closestPoint(root).root);
    auto tipHeight = [&](double tile, double lift) {
        auto op = OperatorRegistry::instance().create(op::kScales);
        op->params().set("sizeBy", std::string("strands"));
        op->params().set("prototype", std::string("groomlab:scale"));
        op->params().set("scaleRandom", 0.0);
        op->params().set("spinRandom", 0.0);
        op->params().set("stack", 0.0);
        op->params().set("tile", tile);
        op->params().set("lift", lift);
        ExternalInputs ext;
        ext.set("scalp", plane, plane->surfaceHash());
        EvalContext ctx;
        ctx.externals = &ext;
        const StrandsPtr out = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(StrandsPtr(strands))}));
        const auto mesh = buildScaleMesh(*out, plane);
        float farthest = -1e9f, height = 0.0f;
        for (const Vec3f& p : mesh->points) {
            if (p.x > farthest + 1e-6f) {
                farthest = p.x;
                height = p.y;
            }
        }
        return std::make_pair(height, mesh->scales[0].y.normalized().y);
    };
    const auto flat = tipHeight(0.0, 0.0);
    const auto tiled = tipHeight(1.0, 0.0);
    const auto lifted = tipHeight(1.0, 10.0);
    EXPECT_NEAR(flat.second, 0.0f, 1e-5f);  // flat on the plane
    EXPECT_GT(tiled.second, 0.0f);
    // Tile 1 raises the tip by about the plate's height (0.1 of the plate's 0.5 breadth... times
    // its root width 0.5): the dome's top, 0.1 + the keel, at Z's scale 0.5.
    const float plateHeight = 0.5f * 0.14f;
    EXPECT_NEAR(tiled.first - flat.first, plateHeight, 0.4f * plateHeight);
    EXPECT_GT(lifted.first, tiled.first + 0.1f);  // 10 degrees more over a length of 1
}

// The Scales node on strands made by hand (on `skin`), flat (no tile, lift, stack or randomness).
std::shared_ptr<const ScaleMesh> scalesOn(const MeshPtr& skin, const StrandsPtr& strands, double tile = 0.0, double lift = 0.0,
                                          double maxTilt = 35.0) {
    auto op = OperatorRegistry::instance().create(op::kScales);
    op->params().set("maxTilt", maxTilt);
    op->params().set("sizeBy", std::string("strands"));
    op->params().set("prototype", std::string("groomlab:scale"));
    op->params().set("scaleRandom", 0.0);
    op->params().set("spinRandom", 0.0);
    op->params().set("stack", 0.0);
    op->params().set("tile", tile);
    op->params().set("lift", lift);
    ExternalInputs ext;
    ext.set("scalp", skin, skin->surfaceHash());
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr out = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(strands)}));
    return buildScaleMesh(*out, skin);
}

// Straight strands along `dir` on the plane (normal +Y), each `length` long and `width` wide.
StrandsPtr strandsOnPlane(const ScalpMesh& plane, const std::vector<Vec3f>& roots, Vec3f dir, float length, float width) {
    auto strands = std::make_shared<StrandSet>();
    StrandId id = 1;
    for (const Vec3f& root : roots) {
        strands->addStrand(id++, {root, root + dir * (0.5f * length), root + dir * length}, {width, width, width}, plane.closestPoint(root).root);
    }
    return strands;
}

TEST(Scales, APlateOverTheSkinsEdgeKeepsItsShape) {
    // The same plate in the middle of a plane and hanging off its edge (x 4): past the edge it
    // carries on flat, as long and as high as in the middle, not crushed onto the edge.
    const MeshPtr plane = test::makePlane(8, 4.0f);
    const float length = 1.5f;
    auto extent = [&](const Vec3f& root) {
        const auto mesh = scalesOn(plane, strandsOnPlane(*plane, {root}, {1, 0, 0}, length, 0.6f));
        float far = -1e9f, high = -1e9f, low = 1e9f;
        for (const Vec3f& p : mesh->points) {
            far = std::max(far, p.x - root.x);
            high = std::max(high, p.y);
            low = std::min(low, p.y);
        }
        return std::array<float, 3>{far, high, low};
    };
    const auto inside = extent({1.0f, 0.0f, 2.0f});
    const auto overEdge = extent({3.3f, 0.0f, 2.0f});
    EXPECT_NEAR(inside[0], length, 0.02f);
    EXPECT_NEAR(overEdge[0], inside[0], 1e-3f);  // as long
    EXPECT_NEAR(overEdge[1], inside[1], 1e-3f);  // as high
    EXPECT_GT(overEdge[2], -1e-4f);              // never under the skin's plane
}

// Each scale's bounding sphere (middle, radius), for rays to pass the scales they miss.
std::vector<std::pair<Vec3f, float>> scaleBounds(const ScaleMesh& mesh) {
    std::vector<std::pair<Vec3f, float>> out;
    for (const ScaleMesh::Scale& sc : mesh.scales) {
        Vec3f lo = mesh.points[sc.firstVertex], hi = lo;
        for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) {
            const Vec3f& p = mesh.points[v];
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        out.push_back({(lo + hi) * 0.5f, 0.5f * (hi - lo).length() + 1e-5f});
    }
    return out;
}

// Where a ray from `origin` along unit `dir` passes through each scale: the scale's first and last hit.
std::map<std::uint32_t, std::pair<float, float>> throughScales(const ScaleMesh& mesh, const std::vector<std::pair<Vec3f, float>>& bounds,
                                                               const Vec3f& origin, const Vec3f& dir) {
    std::map<std::uint32_t, std::pair<float, float>> out;
    for (std::uint32_t k = 0; k < mesh.scales.size(); ++k) {
        const Vec3f m = bounds[k].first - origin;
        if ((m - dir * m.dot(dir)).length() > bounds[k].second) continue;
        const ScaleMesh::Scale& sc = mesh.scales[k];
        for (std::size_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
            const Vec3f& a = mesh.points[mesh.triangles[3 * t]];
            const Vec3f e1 = mesh.points[mesh.triangles[3 * t + 1]] - a, e2 = mesh.points[mesh.triangles[3 * t + 2]] - a;
            const Vec3f pv = dir.cross(e2);
            const float det = e1.dot(pv);
            if (std::abs(det) < 1e-14f) continue;
            const Vec3f tv = origin - a;
            const float u = tv.dot(pv) / det;
            if (u < 0.0f || u > 1.0f) continue;
            const Vec3f qv = tv.cross(e1);
            const float v = dir.dot(qv) / det;
            if (v < 0.0f || u + v > 1.0f) continue;
            const float d = e2.dot(qv) / det;
            auto [it, fresh] = out.try_emplace(k, d, d);
            if (!fresh) {
                it->second.first = std::min(it->second.first, d);
                it->second.second = std::max(it->second.second, d);
            }
        }
    }
    return out;
}

// The deepest any two scales pass into each other along the rays (0: none do).
float deepestOverlap(const ScaleMesh& mesh, const std::vector<std::pair<Vec3f, Vec3f>>& rays, std::size_t* crossing = nullptr) {
    const auto bounds = scaleBounds(mesh);
    float deepest = 0.0f;
    if (crossing) *crossing = 0;
    for (const auto& [origin, dir] : rays) {
        const auto hits = throughScales(mesh, bounds, origin, dir);
        bool crossed = false;
        for (auto a = hits.begin(); a != hits.end(); ++a) {
            for (auto b = std::next(a); b != hits.end(); ++b) {
                const float depth = std::min(a->second.second - b->second.first, b->second.second - a->second.first);
                if (depth > 0.0f) {
                    deepest = std::max(deepest, depth);
                    crossed = true;
                }
            }
        }
        if (crossing && crossed) ++*crossing;
    }
    return deepest;
}

// The lowest point of every scale of `mesh` above a plane at y = 0: each root on it (0), never
// lifted off it whole.
float highestBase(const ScaleMesh& mesh) {
    float base = 0.0f;
    for (const ScaleMesh::Scale& sc : mesh.scales) {
        float low = std::numeric_limits<float>::infinity();
        for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) low = std::min(low, mesh.points[v].y);
        base = std::max(base, low);
    }
    return base;
}

// Lift turns every scale up by the same angle over how it rests, whatever its size and whatever
// lies under it (lifted before the stacking, the stacking tipped it back down onto the one under it:
// by that one's thickness, not the lift).
TEST(Scales, LiftTurnsEveryScaleByTheSameAngle) {
    const MeshPtr plane = test::makePlane(8, 4.0f);
    auto pitches = [&](float length, double lift) {
        // One behind the other (the upstream one over the other's base) and one alone.
        const auto mesh = scalesOn(plane, strandsOnPlane(*plane, {{0.4f, 0, 1.0f}, {0.4f + 0.6f * length, 0, 1.05f}, {0.4f, 0, 3.0f}}, {1, 0, 0},
                                                         length, 0.5f * length),
                                   0.0, lift);
        std::map<std::uint64_t, float> byStrand;
        for (const ScaleMesh::Scale& sc : mesh->scales) byStrand[sc.strand] = std::asin(std::clamp(sc.y.normalized().y, -1.0f, 1.0f));
        return byStrand;
    };
    for (const float length : {0.5f, 1.5f}) {
        const auto flat = pitches(length, 0.0), lifted = pitches(length, 10.0);
        ASSERT_EQ(flat.size(), 3u);
        ASSERT_EQ(lifted.size(), 3u);
        for (const auto& [strand, pitch] : flat) {
            const float turned = (lifted.at(strand) - pitch) * 57.29578f;
            EXPECT_NEAR(turned, 10.0f, 1.0f) << "length " << length << ", strand " << strand;
        }
    }
}

// Tile turns every scale by one angle, whatever its breadth (a scale's height follows its breadth:
// tile counted in each one's own height tipped a narrow one up a few degrees, a broad one twenty).
TEST(Scales, TileTurnsNarrowAndBroadScalesAlike) {
    const MeshPtr plane = test::makePlane(8, 6.0f);
    std::vector<Vec3f> roots;
    for (int k = 0; k < 6; ++k) roots.push_back({1.0f, 0.0f, 0.5f + 0.9f * static_cast<float>(k)});  // apart: nothing stacks
    auto op = OperatorRegistry::instance().create(op::kScales);
    op->params().set("sizeBy", std::string("node"));
    op->params().set("plateLength", 1.0);
    MapRef breadth;
    breadth.source = MapRef::Source::Expression;
    breadth.name = "index % 2 == 0 ? 0.15 : 0.6";
    op->params().set("breadth", breadth);
    op->params().set("prototype", std::string("groomlab:scale"));
    op->params().set("scaleRandom", 0.0);
    op->params().set("spinRandom", 0.0);
    op->params().set("stack", 0.0);
    op->params().set("tile", 3.0);
    op->params().set("lift", 0.0);
    ExternalInputs ext;
    ext.set("scalp", plane, plane->surfaceHash());
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr out = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(strandsOnPlane(*plane, roots, {1, 0, 0}, 1.0f, 0.3f))}));
    const auto mesh = buildScaleMesh(*out, plane);
    ASSERT_TRUE(mesh);
    ASSERT_EQ(mesh->scales.size(), roots.size());
    float low = 90.0f, high = 0.0f, narrowest = 1e9f, broadest = 0.0f;
    for (const ScaleMesh::Scale& sc : mesh->scales) {
        const float pitch = std::asin(std::clamp(sc.y.normalized().y, -1.0f, 1.0f)) * 57.29578f;
        low = std::min(low, pitch);
        high = std::max(high, pitch);
        narrowest = std::min(narrowest, sc.x.length());
        broadest = std::max(broadest, sc.x.length());
    }
    EXPECT_GT(broadest, 3.0f * narrowest);  // (the breadths came through)
    EXPECT_GT(low, 1.0f);                   // tipped up
    EXPECT_NEAR(low, high, 0.1f);
}

TEST(Scales, OverlappingScalesTipUpFromTheirRoots) {
    const MeshPtr plane = test::makePlane(8, 4.0f);
    std::vector<std::pair<Vec3f, Vec3f>> rays;  // straight down through the plane's middle
    for (int i = 0; i < 80; ++i) {
        for (int j = 0; j < 80; ++j) rays.push_back({Vec3f{0.5f + 0.0375f * static_cast<float>(i), 1.0f, 0.5f + 0.0375f * static_cast<float>(j)}, Vec3f{0, -1, 0}});
    }
    const float plateHeight = 0.8f * 0.14f;
    // Side by side, half overlapping: one rolls up over the other, both roots on the plane (the
    // upper's root, on the lower's edge, cuts into it a little: never lifted off the skin).
    const auto beside = scalesOn(plane, strandsOnPlane(*plane, {{1.0f, 0, 2.0f}, {1.0f, 0, 2.35f}}, {1, 0, 0}, 1.5f, 0.8f));
    EXPECT_LT(deepestOverlap(*beside, rays), 0.3f * plateHeight);
    EXPECT_LT(highestBase(*beside), 0.15f * plateHeight);
    float highest = 0.0f;
    for (const Vec3f& p : beside->points) highest = std::max(highest, p.y);
    EXPECT_LT(highest, 4.0f * plateHeight);  // rolled up over the other, no higher
    // One behind the other: the one upstream (nearer the roots along the flow) lies on top, its
    // tip over the other's base.
    const auto inLine = scalesOn(plane, strandsOnPlane(*plane, {{1.0f, 0, 2.0f}, {2.0f, 0, 2.1f}}, {1, 0, 0}, 1.5f, 0.8f));
    EXPECT_LT(deepestOverlap(*inLine, rays), 0.02f * plateHeight);
    const auto over = throughScales(*inLine, scaleBounds(*inLine), {2.3f, 1.0f, 2.05f}, {0, -1, 0});
    ASSERT_EQ(over.size(), 2u);
    const auto upstream = inLine->scales[0].strand == 1 ? 0u : 1u;
    EXPECT_LT(over.at(upstream).second, over.at(1u - upstream).first);  // hit first from above
    // Many, crowded at random on the plane, in a few directions: every root on the plane, each tipped
    // up over those under it; where no tilt clears them all (roots nearer together than the plates
    // are thick), cut into them a little, never lifted.
    std::vector<Vec3f> roots;
    for (int k = 0; k < 60; ++k) {
        roots.push_back({0.4f + 2.4f * unitFloat(hash64(static_cast<std::uint64_t>(k))), 0.0f,
                         0.4f + 3.2f * unitFloat(hash64(static_cast<std::uint64_t>(k) + 1000))});
    }
    const Vec3f along = Vec3f{1.0f, 0.0f, 0.2f}.normalized();
    const auto crowd = scalesOn(plane, strandsOnPlane(*plane, roots, along, 1.2f, 0.6f), 1.0, 4.0);
    std::size_t crossing = 0;
    const float deepest = deepestOverlap(*crowd, rays, &crossing);
    EXPECT_LT(crossing, rays.size() / 5) << "deepest " << deepest;  // (mostly at roots, under the scales over them)
    EXPECT_LT(deepest, 1.5f * 0.6f * 0.14f);
    EXPECT_LT(highestBase(*crowd), 0.15f * 0.6f * 0.14f);
    // Each keeps its shape (moved as one plate: on a plane, the same distances between its
    // vertices as it has alone), so none warps.
    float warp = 0.0f;
    for (std::size_t k = 0; k < 12; ++k) {
        const ScaleMesh::Scale& sc = crowd->scales[k];
        const auto alone = scalesOn(plane, strandsOnPlane(*plane, {roots[sc.strand - 1]}, along, 1.2f, 0.6f), 1.0, 4.0);
        ASSERT_EQ(alone->vertexCount(), sc.vertexCount);
        for (std::uint32_t v = 1; v < sc.vertexCount; v += 3) {
            const float stacked = (crowd->points[sc.firstVertex + v] - crowd->points[sc.firstVertex]).length();
            const float own = (alone->points[v] - alone->points[0]).length();
            warp = std::max(warp, std::abs(stacked - own));
        }
    }
    EXPECT_LT(warp, 1e-3f);
}

// Max tilt: broad scales crowded side by side climb over one another, each tipped further than the
// one under it, up to 35 degrees; a lower max tilt holds every one at most that far over tile.
TEST(Scales, MaxTiltHoldsCrowdedScalesLevel) {
    const MeshPtr plane = test::makePlane(8, 4.0f);
    std::vector<Vec3f> roots;
    for (int k = 0; k < 60; ++k) {
        roots.push_back({0.4f + 2.4f * unitFloat(hash64(static_cast<std::uint64_t>(k))), 0.0f,
                         0.4f + 3.2f * unitFloat(hash64(static_cast<std::uint64_t>(k) + 1000))});
    }
    auto steepest = [&](double maxTilt) {
        const auto mesh = scalesOn(plane, strandsOnPlane(*plane, roots, {1, 0, 0}, 1.2f, 0.9f), 0.0, 0.0, maxTilt);
        float high = 0.0f;
        for (const ScaleMesh::Scale& sc : mesh->scales) high = std::max(high, std::asin(std::clamp(sc.y.normalized().y, -1.0f, 1.0f)) * 57.29578f);
        return high;
    };
    EXPECT_GT(steepest(35.0), 20.0f);  // (they do climb)
    EXPECT_LT(steepest(5.0), 5.0f + 0.2f);
    EXPECT_LT(steepest(0.0), 0.2f);    // flat on the skin, cutting into one another
}

// Scales placed by hand (issue 181): each lies where it was drawn, as long as the drag, its
// breadth in the node's proportions, pointing the way it was drawn; the strands' own beside them.
TEST(Scales, PlacedByHandLieWhereTheyWereDrawn) {
    const MeshPtr plane = test::makePlane(8, 4.0f);
    const StrandRoot at = plane->closestPoint({2.0f, 0.0f, 2.0f}).root;
    PlacedScale placed;
    placed.root = at;
    placed.angle = placedScaleAngle(*plane, at, {0, 0, 1});
    placed.length = 1.5f;
    placed.id = 7;
    auto op = OperatorRegistry::instance().create(op::kScales);
    op->params().set("prototype", std::string("groomlab:scale"));
    op->params().set("plateLength", 1.0);
    op->params().set("breadth", 0.6);
    op->params().set("stack", 0.0);
    op->params().set("tile", 0.0);
    placed.position = {2.0f, 0.0f, 2.0f};
    op->params().set("placed", placedScalesJson({placed}, plane->topologyHash()));
    ExternalInputs ext;
    ext.set("scalp", plane, plane->surfaceHash());
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr strands = strandsOnPlane(*plane, {{0.5f, 0, 0.5f}}, {1, 0, 0}, 1.0f, 0.5f);
    const StrandsPtr out = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(strands)}));
    ASSERT_TRUE(out->instances());
    EXPECT_EQ(out->instances()->size(), 2u);  // the strand's and the placed one
    const auto mesh = buildScaleMesh(*out, plane);
    ASSERT_TRUE(mesh);
    ASSERT_EQ(mesh->scales.size(), 2u);
    const ScaleMesh::Scale* drawn = nullptr;
    for (const ScaleMesh::Scale& sc : mesh->scales) {
        if ((sc.origin - Vec3f{2.0f, 0.0f, 2.0f}).length() < 1e-3f) drawn = &sc;
    }
    ASSERT_NE(drawn, nullptr);
    EXPECT_NEAR(drawn->y.length(), 1.5f, 1e-3f);
    EXPECT_NEAR(drawn->x.length(), 0.9f, 1e-3f);  // 0.6 of its length, as the node's breadth over length
    EXPECT_GT(drawn->y.normalized().z, 0.999f);
    // Saved and read back as the same scale.
    const std::vector<PlacedScale> back = placedScalesFromJson(op->params().getString("placed"));
    ASSERT_EQ(back.size(), 1u);
    EXPECT_EQ(back[0].id, 7u);
    EXPECT_EQ(back[0].root.face, at.face);
    EXPECT_FLOAT_EQ(back[0].length, 1.5f);
    EXPECT_TRUE(placedScalesFromJson("not json").empty());
    // On another mesh (the plane subdivided another way): rooted where it was placed.
    const MeshPtr finer = test::makePlane(16, 4.0f);
    const std::vector<PlacedScale> moved = placedScalesOn(*finer, back, plane->topologyHash());
    ASSERT_EQ(moved.size(), 1u);
    EXPECT_LT((finer->position(moved[0].root) - Vec3f{2.0f, 0.0f, 2.0f}).length(), 1e-4f);
    EXPECT_EQ(placedScalesOn(*plane, back, plane->topologyHash())[0].root.face, at.face);
    // No placing meshes: the node's own prototypes, picked by its shares as the scattered ones are.
    op->params().set("prototype", std::string("groomlab:scale groomlab:scaleRound"));
    op->params().set("share1", 0.0);
    const StrandsPtr again = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(strands)}));
    const InstanceSet& set = *again->instances();
    EXPECT_EQ(set.prototypes[set.instances.back().prototype], "groomlab:scaleRound");
    for (const std::string& name : set.prototypes) EXPECT_FALSE(name.empty());  // (none named "" for an empty Meshes)
    op->params().set("placeMeshes", std::string("groomlab:scaleShield"));
    const StrandsPtr own = valueAs<StrandsPtr>(op->evaluate(ctx, {Value(strands)}));
    EXPECT_EQ(own->instances()->prototypes[own->instances()->instances.back().prototype], "groomlab:scaleShield");
}

// The placing tool on a plane seen from above (a pixel a hundredth of a unit, the screen's right +X,
// its up -Z, so its down +Z): a scale points down the screen, the drag's run (either way) its length,
// its rise the turn; a click repeats the last drag; Ctrl+click takes the nearest away, Ctrl+drag
// every one along its path.
TEST(Scales, ThePlacingToolDrawsClicksAndRemoves) {
    const MeshPtr plane = test::makePlane(8, 4.0f);
    ToolView view;
    view.hostRay = [](float x, float y, Vec3f& origin, Vec3f& direction) {
        origin = {x / 100.0f, 10.0f, 4.0f - y / 100.0f};
        direction = {0, -1, 0};
        return true;
    };
    view.hostCamera = [](Vec3f& eye, Vec3f& look, bool& ortho) {
        eye = {2, 10, 2};
        look = {0, -1, 0};
        ortho = true;
        return true;
    };
    PlacingSettings settings;
    settings.meshes = 2;
    settings.random = true;
    settings.shares = {0.0f, 1.0f};  // only the second
    settings.firstLength = 0.7f;
    ScalePlacingTool tool;
    std::string placed = "[]";
    // Pressed: the preview points down the screen (+Z), the node's length.
    ASSERT_TRUE(tool.press(view, *plane, 200, 300, false));
    EXPECT_GT(placedScaleDirection(*plane, tool.preview(*plane, settings)).z, 0.999f);
    EXPECT_NEAR(tool.preview(*plane, settings).length, 0.7f, 1e-4f);
    // A drag right: 1.5 long, still down the screen.
    tool.drag(view, *plane, 280, 300);
    tool.drag(view, *plane, 350, 300);
    EXPECT_EQ(tool.previewOutline(*plane, settings).size(), 4u);
    placed = tool.release(*plane, placed, settings);
    std::vector<PlacedScale> scales = placedScalesFromJson(placed);
    ASSERT_EQ(scales.size(), 1u);
    EXPECT_NEAR(scales[0].length, 1.5f, 1e-3f);
    EXPECT_GT(placedScaleDirection(*plane, scales[0]).z, 0.999f);
    EXPECT_EQ(scales[0].mesh, 1);
    // A drag left and up 180 pixels: 1 long, turned a quarter counter-clockwise from down (to +X).
    ASSERT_TRUE(tool.press(view, *plane, 300, 100, false));
    tool.drag(view, *plane, 200, 280);
    placed = tool.release(*plane, placed, settings);
    scales = placedScalesFromJson(placed);
    ASSERT_EQ(scales.size(), 2u);
    EXPECT_NEAR(scales[1].length, 1.0f, 1e-3f);
    EXPECT_GT(placedScaleDirection(*plane, scales[1]).x, 0.999f);
    EXPECT_NE(scales[1].id, scales[0].id);
    // A click: the last drag's like.
    ASSERT_TRUE(tool.press(view, *plane, 100, 300, false));
    tool.drag(view, *plane, 101, 301);
    placed = tool.release(*plane, placed, settings);
    scales = placedScalesFromJson(placed);
    ASSERT_EQ(scales.size(), 3u);
    EXPECT_NEAR(scales[2].length, 1.0f, 1e-3f);
    EXPECT_GT(placedScaleDirection(*plane, scales[2]).x, 0.999f);
    // Ctrl+click by the first one's base: it goes; on nothing: no change.
    ASSERT_TRUE(tool.press(view, *plane, 205, 298, true));
    placed = tool.release(*plane, placed, settings);
    scales = placedScalesFromJson(placed);
    ASSERT_EQ(scales.size(), 2u);
    EXPECT_NEAR(scales[0].length, 1.0f, 1e-3f);
    ASSERT_TRUE(tool.press(view, *plane, 390, 390, true));
    EXPECT_TRUE(tool.release(*plane, placed, settings).empty());
    // Ctrl+drag from one base to the other (300,100 to 100,300): both go, marked before the release.
    ASSERT_TRUE(tool.press(view, *plane, 300, 100, true));
    for (int k = 1; k <= 20; ++k) tool.drag(view, *plane, 300.0f - 10.0f * k, 100.0f + 10.0f * k);
    EXPECT_EQ(tool.removing(*plane, placedScalesOn(*plane, scales, plane->topologyHash())).size(), 2u);
    placed = tool.release(*plane, placed, settings);
    EXPECT_TRUE(placedScalesFromJson(placed).empty());
    // Off the skin: nothing starts.
    EXPECT_FALSE(tool.press(view, *plane, 900, 200, false));
}

TEST(Scales, PlacingMeshPickedByShares) {
    EXPECT_EQ(pickPlacingMesh(3, false, {}, 0.9f, 2), 2);
    EXPECT_EQ(pickPlacingMesh(3, false, {}, 0.9f, 7), 2);
    std::array<int, 3> counts{};
    for (int k = 0; k < 1000; ++k) ++counts[static_cast<std::size_t>(pickPlacingMesh(3, true, {1.0f, 3.0f, 0.0f}, unitFloat(hash64(static_cast<std::uint64_t>(k)))))];
    EXPECT_EQ(counts[2], 0);
    EXPECT_NEAR(counts[1] / 1000.0, 0.75, 0.05);
    EXPECT_EQ(pickPlacingMesh(1, true, {0.0f}, 0.5f), 0);
}

// Cycle (the Order's default): each scale placed takes the list's next mesh, round it.
TEST(Scales, PlacingCyclesTheMeshes) {
    const MeshPtr plane = test::makePlane(8, 4.0f);
    ToolView view;
    view.hostRay = [](float x, float y, Vec3f& origin, Vec3f& direction) {
        origin = {x / 100.0f, 10.0f, 4.0f - y / 100.0f};
        direction = {0, -1, 0};
        return true;
    };
    PlacingSettings settings;
    settings.meshes = 3;
    ScalePlacingTool tool;
    std::string placed = "[]";
    for (int k = 0; k < 4; ++k) {
        ASSERT_TRUE(tool.press(view, *plane, 50.0f + 60.0f * static_cast<float>(k), 200, false));
        placed = tool.release(*plane, placed, settings);
    }
    const std::vector<PlacedScale> scales = placedScalesFromJson(placed);
    ASSERT_EQ(scales.size(), 4u);
    EXPECT_EQ(scales[0].mesh, 0);
    EXPECT_EQ(scales[1].mesh, 1);
    EXPECT_EQ(scales[2].mesh, 2);
    EXPECT_EQ(scales[3].mesh, 0);
}

// The nodeActions conditions a node's own params give (every host's): Clear Placed Scales once scales
// are placed, ToMesh's Add Attribute while it lays out UDIMs and has an attribute row left.
TEST(Scales, NodeParamStatesGateTheNodesActions) {
    using nlohmann::json;
    EXPECT_TRUE(nodeParamStates(op::kScales, json::object()).empty());
    EXPECT_TRUE(nodeParamStates(op::kScales, json{{"placed", "[]"}}).empty());
    EXPECT_EQ(nodeParamStates(op::kScales, json{{"placed", "[[0, 0.2, 0.3, 0.5, 2.0, 0, 1, 0, 0, 0]]"}}),
              (std::vector<std::string>{"scales.placed"}));
    EXPECT_TRUE(nodeParamStates(op::kToMesh, json::object()).empty());  // (keep: no UDIMs)
    EXPECT_EQ(nodeParamStates(op::kToMesh, json{{"uvMode", "udim"}}), (std::vector<std::string>{"mesh.udim"}));
    EXPECT_EQ(addedUdimAttributes(json{{"uvMode", "udim"}}), 3);
    EXPECT_EQ(addedUdimAttributes(json{{"uvMode", "udim"}, {"udimAttributes", 8}}), 0);
    EXPECT_EQ(nodeParamStates(op::kToMesh, json{{"uvMode", "udim"}, {"udimAttributes", 8}}),
              (std::vector<std::string>{"mesh.udim", "mesh.udimFull"}));
}

// What every host's placing tool reads of its Scales node (placingSettingsOf): saved params, else
// the spec defaults; the placing meshes, else the prototypes; none for a node not there.
TEST(Scales, PlacingSettingsReadTheNodeAsSaved) {
    const std::string graph = R"({"nodes": [
        {"name": "scales1", "type": "Scales", "params": {"placed": "[[0, 0.2, 0.3, 0.5, 2.0, 0, 1, 0, 0, 0]]",
            "placeMeshes": "a.obj, b.obj, c.obj", "placeOrder": "random", "placeShare2": 3.0,
            "sizeBy": "node", "plateLength": 2.0, "breadth": 1.0, "seed": 7}},
        {"name": "other", "type": "Scales", "params": {}}]})";
    std::string placed;
    PlacingSettings s;
    ASSERT_TRUE(placingSettingsOf(graph, "scales1", &placed, &s));
    EXPECT_EQ(placedScalesFromJson(placed).size(), 1u);
    EXPECT_EQ(s.meshes, 3);
    EXPECT_TRUE(s.random);
    ASSERT_EQ(s.shares.size(), 8u);
    EXPECT_FLOAT_EQ(s.shares[1], 3.0f);
    EXPECT_FLOAT_EQ(s.breadthRatio, 0.5f);
    EXPECT_FLOAT_EQ(s.firstLength, 2.0f);
    EXPECT_EQ(s.seed, 7u);
    PlacingSettings d;
    ASSERT_TRUE(placingSettingsOf(graph, "other", &placed, &d));
    EXPECT_FALSE(d.random);  // (the spec's default order: cycle)
    EXPECT_GE(d.meshes, 1);
    EXPECT_FALSE(placingSettingsOf(graph, "missing", &placed, &d));
    EXPECT_FALSE(placingSettingsOf("not json", "scales1", &placed, &d));
}

// A placing mesh's share shows only while the order is random (two conditions: "and").
TEST(Scales, PlacingSharesShowWhenRandom) {
    auto op = OperatorRegistry::instance().create(op::kScales);
    nlohmann::json params = nlohmann::json::array();
    for (const ParamSpec& spec : op->paramSpecs()) params.push_back(nlohmann::json::parse(paramSpecJson(spec)));
    nlohmann::json values = {{"shape", "plates"}, {"placeMeshes", "a b"}, {"placeOrder", "cycle"}};
    auto valueOf = [&](const std::string& n) { return values.contains(n) ? values[n] : nlohmann::json(); };
    EXPECT_TRUE(paramShown(params, "placeOrder", valueOf));
    EXPECT_TRUE(paramShown(params, "placeTilt", valueOf));
    EXPECT_FALSE(paramShown(params, "placeShare1", valueOf));
    values["placeOrder"] = "random";
    EXPECT_TRUE(paramShown(params, "placeShare1", valueOf));
    EXPECT_FALSE(paramShown(params, "placeShare3", valueOf));
}

// The Scales node's Manual Placement shows last, after Advanced, its placed scales no row.
TEST(Scales, ManualPlacementIsTheLastSection) {
    auto op = OperatorRegistry::instance().create(op::kScales);
    nlohmann::json params = nlohmann::json::array();
    for (const ParamSpec& spec : op->paramSpecs()) params.push_back(nlohmann::json::parse(paramSpecJson(spec)));
    const std::vector<std::string> order = paramSectionOrder(params);
    ASSERT_GE(order.size(), 2u);
    EXPECT_EQ(order.back(), "Manual Placement");
    EXPECT_EQ(order[order.size() - 2], kAdvancedSection);
    for (const nlohmann::json& p : params) {
        if (p["name"] == "placed") {
            EXPECT_TRUE(p.value("stored", false));
            EXPECT_FALSE(p.contains("port"));
        }
    }
}

// Omar_Test_014_scales (issue 161): a sheet 76 units square standing up (Y), bowed out along X
// across Z, scales scattered at random down it, randomness off: every root on the skin, each tipped
// up over those under it, cutting into them only a little where no tilt clears them.
TEST(Scales, TheIssueSceneStacksCleanly) {
    const float xs[11] = {-2.737f, -1.55f, -0.49f, 0.34f, 0.85f, 1.041f, 0.85f, 0.34f, -0.49f, -1.55f, -2.737f};
    std::vector<Vec3f> points;
    std::vector<ScalpMesh::Triangle> tris;
    for (int r = 0; r <= 10; ++r) {  // r across (z), c down (y)
        for (int c = 0; c <= 10; ++c) points.push_back({xs[r], 171.496f - 7.6353f * static_cast<float>(c), 38.176f - 7.6353f * static_cast<float>(r)});
    }
    auto at = [](int r, int c) { return r * 11 + c; };
    for (int r = 0; r < 10; ++r) {
        for (int c = 0; c < 10; ++c) {
            tris.push_back({at(r, c), at(r, c + 1), at(r + 1, c)});
            tris.push_back({at(r + 1, c), at(r, c + 1), at(r + 1, c + 1)});
        }
    }
    MeshPtr sheet = std::make_shared<const ScalpMesh>(std::move(points), std::move(tris));
    if (sheet->normal(sheet->closestPoint({1.0f, 133.0f, 0.0f}).root).x < 0.0f) {  // facing out (+X)
        std::vector<ScalpMesh::Triangle> flipped(sheet->triangles().begin(), sheet->triangles().end());
        for (auto& t : flipped) std::swap(t[1], t[2]);
        sheet = std::make_shared<const ScalpMesh>(std::vector<Vec3f>(sheet->points().begin(), sheet->points().end()), std::move(flipped));
    }
    Graph g;
    ExternalInputs ext;
    ext.set("scalp", sheet, sheet->surfaceHash());
    const NodeId scalp = g.addNode(op::kScalp), scatter = g.addNode(op::kScatter), bend = g.addNode(op::kBend),
                 flow = g.addNode(op::kFlow), transform = g.addNode(op::kTransform), width = g.addNode(op::kWidth),
                 scales = g.addNode(op::kScales);
    g.node(scatter).params().set("density", 0.5);
    g.node(scatter).params().set("length", 6.2);
    g.node(bend).params().set("angle", 180.0);
    g.node(bend).params().set("end", 0.0);
    g.node(bend).params().set("along", std::string("direction"));
    g.node(bend).params().set("direction", Vec3f{0, -1, 0});
    g.node(flow).params().set("lift", 2.0);
    g.node(flow).params().set("rollRandom", 0.0);
    g.node(transform).params().set("scale", 0.62);
    g.node(transform).params().set("scaleRandom", 0.0);
    g.node(width).params().set("width", 1.8);
    auto& p = g.node(scales).params();
    p.set("prototype", std::string("groomlab:scaleRound"));
    p.set("sizeBy", std::string("strands"));
    p.set("lift", 4.0);
    p.set("tile", 1.0);
    p.set("stack", 0.0);
    p.set("scaleRandom", 0.0);
    p.set("spinRandom", 0.0);
    g.connect(scalp, scatter, 0);
    g.connect(scatter, bend, 0);
    g.connect(bend, flow, 0);
    g.connect(flow, transform, 0);
    g.connect(transform, width, 0);
    g.connect(width, scales, 0);
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr s = g.evaluateStrands(scales, ctx);
    ASSERT_TRUE(s->instances());
    const auto t0 = std::chrono::steady_clock::now();
    const auto mesh = buildScaleMesh(*s, sheet);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ASSERT_TRUE(mesh);
    // Rays at the sheet over its middle, along its normal there.
    std::vector<std::pair<Vec3f, Vec3f>> rays;
    for (int i = 0; i < 60; ++i) {
        for (int j = 0; j < 60; ++j) {
            const Vec3f onSheet{0.0f, 160.0f - 0.9f * static_cast<float>(i), -27.0f + 0.9f * static_cast<float>(j)};
            const SurfacePoint sp = sheet->closestPoint(onSheet + Vec3f{2.0f, 0.0f, 0.0f});
            rays.push_back({sp.position + sp.normal * 20.0f, sp.normal * -1.0f});
        }
    }
    std::size_t crossing = 0;
    const float deepest = deepestOverlap(*mesh, rays, &crossing);
    const float plate = 1.8f * 0.1f;  // the round plate's height at its width
    float highest = 0.0f, base = 0.0f;
    for (const ScaleMesh::Scale& sc : mesh->scales) {
        float top = 0.0f, low = std::numeric_limits<float>::infinity();
        for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) {
            const Vec3f& q = mesh->points[v];
            const SurfacePoint sp = sheet->closestPoint(q);
            const float h = (q - sp.position).dot(sp.normal);
            top = std::max(top, h);
            low = std::min(low, h);
        }
        highest = std::max(highest, top);
        base = std::max(base, low);
    }
    std::printf("[ issue161 ] %zu scales, %.0f ms, %zu of %zu rays through two, deepest %.3f, highest %.2f (%.1f plates), highest base %.3f\n",
                mesh->scales.size(), ms, crossing, rays.size(), deepest, highest, highest / plate, base);
    EXPECT_LT(base, 0.15f * plate);  // every root on the skin
    EXPECT_LT(crossing, rays.size() / 7);  // (mostly at roots, under the scales over them; tipped up by the lift)
    EXPECT_LT(deepest, 2.0f * plate);
    EXPECT_LT(highest, 22.0f * plate);  // shingles a few deep, tipped up over the ones under each, not piled up
}

// Omar_Test_014_scales with scales placed by hand twice as long as the scattered ones (issue 181):
// each planted, the scattered ones rooted in its base gone and no others; stacked in with them at
// their angle, cutting into them no deeper than they cut into each other.
TEST(Scales, PlacedScalesArePlantedAmongTheScattered) {
    const float xs[11] = {-2.737f, -1.55f, -0.49f, 0.34f, 0.85f, 1.041f, 0.85f, 0.34f, -0.49f, -1.55f, -2.737f};
    std::vector<Vec3f> points;
    std::vector<ScalpMesh::Triangle> tris;
    for (int r = 0; r <= 10; ++r) {  // r across (z), c down (y)
        for (int c = 0; c <= 10; ++c) points.push_back({xs[r], 171.496f - 7.6353f * static_cast<float>(c), 38.176f - 7.6353f * static_cast<float>(r)});
    }
    auto at = [](int r, int c) { return r * 11 + c; };
    for (int r = 0; r < 10; ++r) {
        for (int c = 0; c < 10; ++c) {
            tris.push_back({at(r, c), at(r, c + 1), at(r + 1, c)});
            tris.push_back({at(r + 1, c), at(r, c + 1), at(r + 1, c + 1)});
        }
    }
    MeshPtr sheet = std::make_shared<const ScalpMesh>(std::move(points), std::move(tris));
    if (sheet->normal(sheet->closestPoint({1.0f, 133.0f, 0.0f}).root).x < 0.0f) {  // facing out (+X)
        std::vector<ScalpMesh::Triangle> flipped(sheet->triangles().begin(), sheet->triangles().end());
        for (auto& t : flipped) std::swap(t[1], t[2]);
        sheet = std::make_shared<const ScalpMesh>(std::vector<Vec3f>(sheet->points().begin(), sheet->points().end()), std::move(flipped));
    }
    Graph g;
    ExternalInputs ext;
    ext.set("scalp", sheet, sheet->surfaceHash());
    const NodeId scalp = g.addNode(op::kScalp), scatter = g.addNode(op::kScatter), bend = g.addNode(op::kBend),
                 flow = g.addNode(op::kFlow), scales = g.addNode(op::kScales);
    g.node(scatter).params().set("density", 0.5);
    g.node(scatter).params().set("length", 6.2);
    g.node(bend).params().set("angle", 180.0);
    g.node(bend).params().set("end", 0.0);
    g.node(bend).params().set("along", std::string("direction"));
    g.node(bend).params().set("direction", Vec3f{0, -1, 0});
    g.node(flow).params().set("lift", 2.0);
    g.node(flow).params().set("rollRandom", 0.0);
    auto& p = g.node(scales).params();  // the scene's Scales node
    p.set("prototype", std::string("groomlab:scaleRound"));
    p.set("sizeBy", std::string("node"));
    p.set("size", 2.5);
    p.set("plateLength", 1.0);
    p.set("breadth", 0.6);
    p.set("lift", 11.0);
    p.set("tile", 1.0);
    p.set("stack", 0.0);
    p.set("scaleRandom", 0.0);
    p.set("spinRandom", 0.0);
    g.connect(scalp, scatter, 0);
    g.connect(scatter, bend, 0);
    g.connect(bend, flow, 0);
    g.connect(flow, scales, 0);
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr before = g.evaluateStrands(scales, ctx);
    ASSERT_TRUE(before->instances());
    // Placed down the sheet (its flow), 5.2 long (the scattered: 2.5).
    std::vector<PlacedScale> placed;
    std::vector<Vec3f> bases;
    for (int k = 0; k < 6; ++k) {
        PlacedScale ps;
        const SurfacePoint sp = sheet->closestPoint({3.0f, 145.0f - 6.0f * static_cast<float>(k), -12.0f + 5.0f * static_cast<float>(k)});
        ps.root = sp.root;
        ps.angle = placedScaleAngle(*sheet, sp.root, {0.0f, -1.0f, 0.0f});
        ps.length = 5.18f;
        ps.id = static_cast<std::uint64_t>(k + 1);
        ps.position = sp.position;
        placed.push_back(ps);
        bases.push_back(sp.position);
    }
    p.set("placed", placedScalesJson(placed, sheet->topologyHash()));
    const StrandsPtr after = g.evaluateStrands(scales, ctx);
    ASSERT_TRUE(after->instances());
    // Planted: the scattered ones rooted within half its breadth (1.55) of a base gone, no others.
    const float reach = 0.5f * 5.18f * 0.6f;
    auto inPlot = [&](const Vec3f& q) {
        for (const Vec3f& b : bases) {
            if ((q - b).length() < reach) return true;
        }
        return false;
    };
    std::size_t planted = 0;
    for (std::size_t s = 0; s < before->strandCount(); ++s) planted += inPlot(sheet->position(before->roots()[s])) ? 1 : 0;
    const std::size_t scattered = before->instances()->instances.size();
    EXPECT_GT(planted, 0u);
    std::size_t makingRoom = 0;
    for (const auto& i : after->instances()->instances) makingRoom += i.makesRoom ? 1 : 0;
    EXPECT_EQ(makingRoom, planted);
    EXPECT_EQ(after->instances()->instances.size(), scattered + placed.size());
    const auto mesh = buildScaleMesh(*after, sheet);
    const auto plain = buildScaleMesh(*before, sheet);
    ASSERT_TRUE(mesh && plain);
    // Each one's tilt along it off the skin at its root.
    auto tiltOf = [&](const ScaleMesh::Scale& sc, const ScaleMesh& m) {
        Vec3f root = sc.origin;
        const SurfacePoint sp = sheet->closestPoint(root);
        (void)m;
        return std::asin(std::clamp(sc.y.normalized().dot(sp.normal), -1.0f, 1.0f)) * 57.2957795f;
    };
    std::vector<float> theirs, ours;
    for (const ScaleMesh::Scale& sc : mesh->scales) {
        const SurfacePoint sp = sheet->closestPoint(sc.origin);
        if (inPlot(sp.position) || sc.y.length() > 4.0f) {
            if (sc.y.length() > 4.0f) ours.push_back(tiltOf(sc, *mesh));
            continue;
        }
        if (std::abs(sp.position.y - 130.0f) < 25.0f) theirs.push_back(tiltOf(sc, *mesh));
    }
    ASSERT_EQ(ours.size(), placed.size());
    std::sort(theirs.begin(), theirs.end());
    const float median = theirs[theirs.size() / 2];
    // Rays over the placed ones' reach.
    std::vector<std::pair<Vec3f, Vec3f>> rays;
    for (int i = 0; i < 50; ++i) {
        for (int j = 0; j < 40; ++j) {
            const Vec3f onSheet{0.0f, 150.0f - 0.8f * static_cast<float>(i), -16.0f + 1.0f * static_cast<float>(j)};
            const SurfacePoint sp = sheet->closestPoint(onSheet + Vec3f{3.0f, 0.0f, 0.0f});
            rays.push_back({sp.position + sp.normal * 20.0f, sp.normal * -1.0f});
        }
    }
    const float deepest = deepestOverlap(*mesh, rays), deepestBefore = deepestOverlap(*plain, rays);
    std::printf("[ planted ] %zu gone of %zu; placed tilts", planted, scattered);
    for (const float t : ours) std::printf(" %.1f", t);
    std::printf(" (scattered median %.1f, %zu); deepest %.3f (before %.3f)\n", median, theirs.size(), deepest, deepestBefore);
    for (const float t : ours) EXPECT_NEAR(t, median, 8.0f);
    EXPECT_LT(deepest, std::max(1.5f * deepestBefore, 0.1f));
}

TEST(Scales, PlacedScalesLeaveTheScatteredBehindThemAlone) {
    const float xs[11] = {-2.737f, -1.55f, -0.49f, 0.34f, 0.85f, 1.041f, 0.85f, 0.34f, -0.49f, -1.55f, -2.737f};
    std::vector<Vec3f> points;
    std::vector<ScalpMesh::Triangle> tris;
    for (int r = 0; r <= 10; ++r) {  // r across (z), c down (y)
        for (int c = 0; c <= 10; ++c) points.push_back({xs[r], 171.496f - 7.6353f * static_cast<float>(c), 38.176f - 7.6353f * static_cast<float>(r)});
    }
    auto at = [](int r, int c) { return r * 11 + c; };
    for (int r = 0; r < 10; ++r) {
        for (int c = 0; c < 10; ++c) {
            tris.push_back({at(r, c), at(r, c + 1), at(r + 1, c)});
            tris.push_back({at(r + 1, c), at(r, c + 1), at(r + 1, c + 1)});
        }
    }
    MeshPtr sheet = std::make_shared<const ScalpMesh>(std::move(points), std::move(tris));
    if (sheet->normal(sheet->closestPoint({1.0f, 133.0f, 0.0f}).root).x < 0.0f) {  // facing out (+X)
        std::vector<ScalpMesh::Triangle> flipped(sheet->triangles().begin(), sheet->triangles().end());
        for (auto& t : flipped) std::swap(t[1], t[2]);
        sheet = std::make_shared<const ScalpMesh>(std::vector<Vec3f>(sheet->points().begin(), sheet->points().end()), std::move(flipped));
    }
    Graph g;
    ExternalInputs ext;
    ext.set("scalp", sheet, sheet->surfaceHash());
    const NodeId scalp = g.addNode(op::kScalp), scatter = g.addNode(op::kScatter), bend = g.addNode(op::kBend),
                 flow = g.addNode(op::kFlow), scales = g.addNode(op::kScales);
    g.node(scatter).params().set("density", 0.5);
    g.node(scatter).params().set("length", 6.2);
    g.node(bend).params().set("angle", 180.0);
    g.node(bend).params().set("end", 0.0);
    g.node(bend).params().set("along", std::string("direction"));
    g.node(bend).params().set("direction", Vec3f{0, -1, 0});
    g.node(flow).params().set("lift", 2.0);
    g.node(flow).params().set("rollRandom", 0.0);
    auto& p = g.node(scales).params();  // the scene's Scales node
    p.set("prototype", std::string("groomlab:scaleRound"));
    p.set("sizeBy", std::string("node"));
    p.set("size", 2.5);
    p.set("plateLength", 1.0);
    p.set("breadth", 0.6);
    p.set("lift", 11.0);
    p.set("tile", 1.0);
    p.set("stack", 0.0);
    p.set("scaleRandom", 0.0);
    p.set("spinRandom", 0.0);
    g.connect(scalp, scatter, 0);
    g.connect(scatter, bend, 0);
    g.connect(bend, flow, 0);
    g.connect(flow, scales, 0);
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr before = g.evaluateStrands(scales, ctx);
    ASSERT_TRUE(before->instances());
    // The scene's four, short (1.9 to 2.4), close together.
    std::vector<PlacedScale> placed;
    std::vector<Vec3f> bases;
    const Vec3f where[4] = {{0.957f, 129.598f, 3.315f}, {1.006f, 127.998f, 1.372f}, {1.012f, 130.075f, -1.142f}, {1.014f, 129.169f, 1.048f}};
    const float lengths[4] = {2.385f, 1.887f, 1.887f, 1.887f};
    for (int k = 0; k < 4; ++k) {
        PlacedScale ps;
        const SurfacePoint sp = sheet->closestPoint(where[k]);
        ps.root = sp.root;
        ps.angle = placedScaleAngle(*sheet, sp.root, {0.0f, -1.0f, 0.0f});
        ps.length = lengths[k];
        ps.id = static_cast<std::uint64_t>(k + 1);
        ps.position = sp.position;
        placed.push_back(ps);
        bases.push_back(sp.position);
    }
    p.set("placed", placedScalesJson(placed, sheet->topologyHash()));
    const StrandsPtr after = g.evaluateStrands(scales, ctx);
    ASSERT_TRUE(after->instances());
    // Planted: the scattered ones rooted within half its breadth (1.55) of a base gone, no others.
    auto inPlot = [&](const Vec3f& q) {
        for (std::size_t k = 0; k < bases.size(); ++k) {
            if ((q - bases[k]).length() < 0.5f * lengths[k] * 0.6f) return true;
        }
        return false;
    };
    std::size_t planted = 0;
    for (std::size_t s = 0; s < before->strandCount(); ++s) planted += inPlot(sheet->position(before->roots()[s])) ? 1 : 0;
    const std::size_t scattered = before->instances()->instances.size();
    EXPECT_GT(planted, 0u);
    std::size_t makingRoom = 0;
    for (const auto& i : after->instances()->instances) makingRoom += i.makesRoom ? 1 : 0;
    EXPECT_EQ(makingRoom, planted);
    EXPECT_EQ(after->instances()->instances.size(), scattered + placed.size());
    const auto mesh = buildScaleMesh(*after, sheet);
    const auto plain = buildScaleMesh(*before, sheet);
    ASSERT_TRUE(mesh && plain);
    // Each scattered scale near them: its tilt before and after, by its root.
    auto tiltOf = [&](const ScaleMesh::Scale& sc) {
        const SurfacePoint sp = sheet->closestPoint(sc.origin);
        return std::asin(std::clamp(sc.y.normalized().dot(sp.normal), -1.0f, 1.0f)) * 57.2957795f;
    };
    std::map<std::uint64_t, float> was;
    for (const ScaleMesh::Scale& sc : plain->scales) was[sc.id] = tiltOf(sc);
    float worst = 0.0f;
    for (const ScaleMesh::Scale& sc : mesh->scales) {
        const auto w = was.find(sc.id);
        if (w == was.end()) {
            std::printf("[ placed ] at y %.2f z %.2f tilt %.1f len %.2f\n", sc.origin.y, sc.origin.z, tiltOf(sc), sc.y.length());
            continue;
        }
        const float d = tiltOf(sc) - w->second;
        if (std::abs(d) > 0.01f) std::printf("[ moved ] at y %.2f z %.2f tilt %.1f -> %.1f\n", sc.origin.y, sc.origin.z, w->second, tiltOf(sc));
        worst = std::max(worst, std::abs(d));
    }
    std::printf("[ near ] %zu planted; worst change %.3f\n", planted, worst);
    EXPECT_LT(worst, 0.01f);  // the scattered ones lie as they did without them
    EXPECT_EQ(mesh->scales.size(), plain->scales.size() - planted + placed.size());
}

// Scales from flow on a unit sphere, fitted to it: its scales overlap about five deep and every
// row of the flow runs round the body. Each one's root is held near the skin, so the stack stands
// as high as the scales are deep; raised whole without a bound, each stood on the one behind it and
// the rise added up along the rows (half its points stood 0.84 off the sphere, scales 0.15 long).
TEST(Scales, OnAClosedBodyTheStackIsAsHighAsTheScalesAreDeep) {
    std::ifstream in(std::filesystem::u8path(presetPath("scales_from_flow", {GROOMLAB_SHIPPED_PRESETS})));
    ASSERT_TRUE(in);
    std::stringstream text;
    text << in.rdbuf();
    const auto sphere = test::makeSphere(30, 60, 1.0f);
    GraphDocument doc = loadGraphJson(fitPresetJson(text.str(), 2.0));
    ExternalInputs ext;
    ext.set("scalp", sphere, sphere->surfaceHash());
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr s = doc.graph.evaluateStrands(doc.output, ctx);
    ASSERT_TRUE(s->instances());
    const auto mesh = buildScaleMesh(*s, sphere);
    ASSERT_TRUE(mesh);
    ASSERT_GT(mesh->scales.size(), 3000u);
    std::vector<float> off;
    for (const Vec3f& p : mesh->points) off.push_back(p.length() - 1.0f);
    std::sort(off.begin(), off.end());
    const float length = 0.15f;  // the scales' length, fitted
    std::printf("[ closed body ] %zu scales: off the skin median %.3f, highest %.3f (scales %.2f long)\n", mesh->scales.size(),
                off[off.size() / 2], off.back(), length);
    EXPECT_LT(off[off.size() / 2], 0.6f * length);
    EXPECT_LT(off.back(), 2.5f * length);
}

TEST(Scales, PerScaleShaderData) {
    ScaleGraph sg(uvSphere(5.0f), 1.0);
    sg.g.node(sg.color).params().set("tipStrength", 1.0);
    sg.g.node(sg.color).params().set("tipColor", Vec3f{0.0f, 0.0f, 0.0f});
    sg.params().set("prototype", std::string("groomlab:scale groomlab:scaleRound"));
    const StrandsPtr s = sg.eval();
    const auto mesh = buildScaleMesh(*s, sg.skin);
    ASSERT_TRUE(mesh);
    EXPECT_EQ(mesh->colors.size(), mesh->vertexCount());
    EXPECT_EQ(mesh->uvs.size(), mesh->vertexCount());
    const auto index = strandIndex(*s);
    const std::vector<float>* red = s->pointChannel(kColorChannels[0]);
    ASSERT_TRUE(red);
    std::set<float> randoms;
    std::set<int> variants;
    for (const auto& sc : mesh->scales) {
        const std::size_t i = index.at(sc.strand);
        EXPECT_NEAR(sc.color[0], (*red)[s->strandBegin(i)], 1e-5f);  // HairColor's at the root
        const auto uv = sg.skin->uvAt(s->roots()[i]);
        EXPECT_FLOAT_EQ(sc.rootUv[0], uv[0]);
        EXPECT_FLOAT_EQ(sc.rootUv[1], uv[1]);
        EXPECT_GE(sc.random, 0.0f);
        EXPECT_LT(sc.random, 1.0f);
        randoms.insert(sc.random);
        variants.insert(sc.variant);
        EXPECT_EQ(sc.variant, s->instances()->instances[sc.index].variant);
        // The vertices' colors follow the strand base to tip: the tip's toward the dark tip color.
        float base = 1e9f, tip = 1e9f, lowY = 1e9f, highY = -1e9f;
        const InstancePrototype& proto = *builtinPrototype(s->instances()->prototypes[sc.prototype]);
        for (std::uint32_t v = 0; v < sc.vertexCount; ++v) {
            const float y = proto.points[v].y;
            if (y < lowY) { lowY = y; base = mesh->colors[sc.firstVertex + v][0]; }
            if (y > highY) { highY = y; tip = mesh->colors[sc.firstVertex + v][0]; }
        }
        EXPECT_LT(tip, base);
    }
    EXPECT_GT(randoms.size(), mesh->scales.size() * 9 / 10);
    EXPECT_EQ(variants, (std::set<int>{0, 1}));
}

TEST(Scales, KeptPerScaleAndQuadsForThePreview) {
    ScaleGraph sg(uvSphere(5.0f), 2.0);
    const StrandsPtr s = sg.eval();
    ScaleMeshBuilder builder;
    const auto first = builder.build(*s, sg.skin);
    EXPECT_EQ(builder.stats().bent, first->scales.size());
    EXPECT_EQ(builder.stats().kept, 0u);
    const auto again = builder.build(*s, sg.skin);
    EXPECT_EQ(builder.stats().kept, first->scales.size());  // nothing changed: nothing bent again
    EXPECT_EQ(again->points, first->points);
    EXPECT_EQ(again->normals, first->normals);
    // A changed offset bends them all again, to what a fresh build makes.
    sg.params().set("offset", 0.05);
    const StrandsPtr raised = sg.eval();
    const auto moved = builder.build(*raised, sg.skin);
    EXPECT_EQ(builder.stats().bent, first->scales.size());
    EXPECT_EQ(moved->points, buildScaleMesh(*raised, sg.skin)->points);

    // The viewport's preview: quads past the budget (auto), or always (quads); a render, meshes.
    ScaleMeshOptions preview;
    preview.preview = true;
    preview.triangleBudget = 10;
    const auto quads = buildScaleMesh(*s, sg.skin, {}, preview);
    EXPECT_EQ(quads->vertexCount(), 4 * quads->scales.size());
    for (const auto& sc : quads->scales) EXPECT_TRUE(sc.quad);
    preview.triangleBudget = 0;
    EXPECT_EQ(buildScaleMesh(*s, sg.skin, {}, preview)->vertexCount(), first->vertexCount());
    sg.params().set("offset", 0.0);
    sg.params().set("preview", std::string("quads"));
    const StrandsPtr quadded = sg.eval();
    EXPECT_EQ(buildScaleMesh(*quadded, sg.skin, {}, preview)->vertexCount(), 4 * first->scales.size());
    EXPECT_EQ(buildScaleMesh(*quadded, sg.skin)->vertexCount(), first->vertexCount());  // a render
    // A prototype the host has (or none: a quad).
    sg.params().set("prototype", std::string("myPlate"));
    const StrandsPtr own = sg.eval();
    EXPECT_EQ(buildScaleMesh(*own, sg.skin)->vertexCount(), 4 * first->scales.size());
    InstancePrototype triangle;
    triangle.points = {{-0.5f, 0, 0}, {0.5f, 0, 0}, {0, 1, 0.05f}};
    triangle.normals = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    triangle.triangles = {0, 1, 2};
    triangle.found = true;
    const auto hosted = buildScaleMesh(*own, sg.skin, [&](const std::string& name) { return name == "myPlate" ? &triangle : nullptr; });
    EXPECT_EQ(hosted->vertexCount(), 3 * first->scales.size());
}

// A scene's prototype modelled about the origin (centred along +Y, half its thickness under it)
// lies as the same mesh modelled from its base: tipped up 40 degrees, none of it turned into the
// skin and crushed flat (the back half of each scale, crushed, lay flat under its front).
TEST(Scales, AMeshModelledAboutTheOriginLiesFromItsBase) {
    ScaleGraph sg(uvSphere(5.0f), 1.0);
    sg.params().set("prototype", std::string("fromBase"));
    sg.params().set("lift", 40.0);
    const StrandsPtr fromBase = sg.eval();
    sg.params().set("prototype", std::string("centred"));
    const StrandsPtr centred = sg.eval();
    InstancePrototype base = *builtinPrototype("groomlab:scale"), about = base;
    for (Vec3f& q : about.points) q = q - Vec3f{0.0f, 0.5f, 0.07f};
    auto lookup = [&](const std::string& name) -> const InstancePrototype* {
        return name == "fromBase" ? &base : name == "centred" ? &about : nullptr;
    };
    const auto a = buildScaleMesh(*fromBase, sg.skin, lookup), b = buildScaleMesh(*centred, sg.skin, lookup);
    ASSERT_TRUE(a && b);
    ASSERT_GT(a->scales.size(), 10u);
    ASSERT_EQ(a->points.size(), b->points.size());
    float apart = 0.0f;
    for (std::size_t v = 0; v < a->points.size(); ++v) apart = std::max(apart, (a->points[v] - b->points[v]).length());
    EXPECT_LT(apart, 1e-4f);
}

TEST(Scales, BuiltinPlates) {
    for (const std::string& name : builtinPrototypeNames()) {
        const InstancePrototype* plate = builtinPrototype(name);
        ASSERT_TRUE(plate) << name;
        EXPECT_TRUE(plate->found);
        EXPECT_EQ(plate->normals.size(), plate->points.size());
        EXPECT_EQ(plate->uvs.size(), plate->points.size());
        float lowY = 1e9f, highY = -1e9f, lowZ = 1e9f, highZ = -1e9f, wide = 0.0f;
        for (const Vec3f& p : plate->points) {
            lowY = std::min(lowY, p.y);
            highY = std::max(highY, p.y);
            lowZ = std::min(lowZ, p.z);
            highZ = std::max(highZ, p.z);
            wide = std::max(wide, std::abs(p.x));
        }
        EXPECT_NEAR(lowY, 0.0f, 1e-5f) << name;  // the base at the origin, the tip at +Y 1
        EXPECT_NEAR(highY, 1.0f, 1e-5f) << name;
        EXPECT_NEAR(lowZ, 0.0f, 1e-5f) << name;  // flat underneath, domed above
        EXPECT_GT(highZ, 0.05f) << name;
        EXPECT_NEAR(wide, 0.5f, 0.02f) << name;  // a unit wide: as wide as its strand
        // One closed piece by its vertices (for subdivision: no split edges), every edge in two
        // triangles; and by position, every edge met the other way round by a neighbouring one.
        std::map<std::pair<std::uint32_t, std::uint32_t>, int> byIndex;
        for (std::size_t t = 0; t + 2 < plate->triangles.size(); t += 3) {
            for (std::size_t c = 0; c < 3; ++c) {
                const std::uint32_t a = plate->triangles[t + c], b = plate->triangles[t + (c + 1) % 3];
                ++byIndex[{std::min(a, b), std::max(a, b)}];
            }
        }
        for (const auto& [e, count] : byIndex) EXPECT_EQ(count, 2) << name << " edge " << e.first << "-" << e.second;
        EXPECT_EQ(plate->triangles.size() % 6, 0u) << name;  // quads: two triangles each
        using Key = std::array<long, 3>;
        auto key = [](const Vec3f& v) { return Key{std::lround(v.x * 1e4f), std::lround(v.y * 1e4f), std::lround(v.z * 1e4f)}; };
        std::set<std::pair<Key, Key>> edges;
        for (std::size_t t = 0; t + 2 < plate->triangles.size(); t += 3) {
            for (std::size_t c = 0; c < 3; ++c) {
                const Key a = key(plate->points[plate->triangles[t + c]]), b = key(plate->points[plate->triangles[t + (c + 1) % 3]]);
                if (a != b) edges.emplace(a, b);  // (the rounded tip's few degenerate ones aside)
            }
        }
        std::size_t open = 0;
        for (const auto& edge : edges) open += edges.count(std::make_pair(edge.second, edge.first)) == 0 ? 1 : 0;
        EXPECT_EQ(open, 0u) << name;
    }
    EXPECT_EQ(builtinPrototype("leaf"), nullptr);
}

TEST(Scales, AnInstanceNodeInstancesAlongTheStrands) {
    // Instance (not Scales): instances along the strands, none on the skin, no materials; a single
    // prototype name as ever.
    ScaleGraph sg(uvSphere(5.0f), 2.0);
    const NodeId instance = sg.g.addNode(op::kInstance);
    sg.g.connect(sg.color, instance, 0);
    sg.g.node(instance).params().set("prototype", std::string("snowflake"));
    sg.g.node(instance).params().set("probability", 1.0);
    const StrandsPtr s = sg.eval(instance);
    EXPECT_FALSE(s->instances()->hasScales());
    EXPECT_FALSE(s->instances()->hidesStrands);
    EXPECT_TRUE(s->instances()->materials.empty());
    EXPECT_EQ(s->instances()->prototypes, std::vector<std::string>{"snowflake"});
    for (const auto& i : s->instances()->instances) {
        EXPECT_FALSE(i.onSkin);
        EXPECT_EQ(i.variant, 0);
    }
    EXPECT_EQ(buildScaleMesh(*s, sg.skin), nullptr);
}

// A groom's graph: Scalp, Scatter, `shaping` (nodes JSON, the last named "shaped"), a Width and
// Scales.
std::string scaleGroomGraph(const std::string& shaping, const std::string& connections, const std::string& instanceParams = "") {
    return R"({"version": 1, "nodes": [
        {"name": "scalp", "type": "Scalp"},
        {"name": "scatter", "type": "Scatter", "params": {"density": 30.0, "length": 0.4}},
        )" + shaping + R"(,
        {"name": "width", "type": "Width", "params": {"width": 0.12, "profile": [[0, 1], [1, 1]]}},
        {"name": "scales", "type": "Scales", "params": {"prototype": "groomlab:scale", "sizeBy": "strands",
         "scaleRandom": 0.0, "spinRandom": 0.0)" + instanceParams + R"(}},
        {"name": "output", "type": "Output"}],
      "connections": [
        {"from": "scalp", "to": "scatter", "input": "scalp"},
        )" + connections + R"(,
        {"from": "shaped", "to": "width", "input": "strands"},
        {"from": "width", "to": "scales", "input": "strands"},
        {"from": "scales", "to": "output", "input": "strands"}],
      "output": "output"})";
}

// Guides on a unit sphere's upper half, each lying along the skin toward `toward` (laid onto it).
std::shared_ptr<GuideHierarchy> guidesToward(const ScalpMesh& skin, Vec3f toward) {
    auto h = std::make_shared<GuideHierarchy>();
    const GroupId primary = h->addGroup("primary");
    for (int ring = 0; ring < 3; ++ring) {
        for (int i = 0; i < 8; ++i) {
            const float a = 6.2831853f * (static_cast<float>(i) + 0.5f * static_cast<float>(ring)) / 8.0f;
            const float polar = 0.3f + 0.35f * static_cast<float>(ring);
            const Vec3f n{std::sin(polar) * std::cos(a), std::cos(polar), std::sin(polar) * std::sin(a)};
            Vec3f along = toward - n * toward.dot(n);
            along = along.length() > 1e-3f ? along.normalized() : anyPerpendicular(n).normalized();
            h->addGuide(primary, test::straightCurve(n, along * 0.4f + n * 0.04f, 6));
        }
    }
    h->evaluate(&skin);
    return h;
}

// Every scale of `mesh` points (laid on the skin) along its strand's root-to-tip chord; the
// scales' mean direction on the skin, for comparing one groom with another.
Vec3f expectScalesAlongTheirStrands(const ScaleMesh& mesh, const StrandSet& strands, const ScalpMesh& skin) {
    const auto index = strandIndex(strands);
    std::size_t checked = 0;
    Vec3f mean;
    for (const auto& sc : mesh.scales) {
        const std::size_t s = index.at(sc.strand);
        const Vec3f* pts = strands.strandPoints(s);
        const std::size_t n = strands.strandPointCount(s);
        const Vec3f normal = skin.normal(strands.roots()[s]).normalized();
        Vec3f chord = pts[n - 1] - pts[0];
        chord = chord - normal * chord.dot(normal);
        const Vec3f dir = sc.y - normal * sc.y.dot(normal);  // (tilted up by the tile: laid back onto the skin)
        if (chord.length() < 0.05f) continue;
        EXPECT_GT(dir.normalized().dot(chord.normalized()), 0.995f) << "scale " << sc.id;
        mean = mean + dir.normalized();
        ++checked;
    }
    EXPECT_GT(checked, mesh.scales.size() * 3 / 4);
    return mean / static_cast<float>(std::max<std::size_t>(checked, 1));
}

TEST(Scales, TurnWithTheGuidesTheirBrushStrokesAndTheFlow) {
    // Through the session (what every host evaluates, the rest pose included): guides driving the
    // strands through Interpolate, then a stroke's working copy of them turned a quarter turn, then
    // committed; the viewport's builder keeps nothing of the old directions. Then Flow's arrows.
    const auto skin = test::makeSphere(32, 64);
    GroomData d;
    d.graphJson = scaleGroomGraph(
        R"({"name": "guides", "type": "Guides"}, {"name": "shaped", "type": "Interpolate"})",
        R"({"from": "scatter", "to": "shaped", "input": "strands"}, {"from": "guides", "to": "shaped", "input": "guides"},
           {"from": "scalp", "to": "shaped", "input": "scalp"})");
    d.hierarchyJson = guidesToward(*skin, {0, 0, 1})->toJson();
    d.scalp = skin;
    GroomSession session(d);
    ScaleMeshBuilder viewport;
    const ViewResult& combed = session.evaluate(ViewRequest{});
    ASSERT_TRUE(combed.strands) << (combed.errors.empty() ? "" : combed.errors[0]);
    const StrandsPtr before = combed.strands;
    const auto first = viewport.build(*before, skin);
    ASSERT_TRUE(first);
    EXPECT_GT(expectScalesAlongTheirStrands(*first, *before, *skin).z, 0.5f);

    // A stroke: the working copy of the guides, turned toward +X.
    const auto stroke = guidesToward(*skin, {1, 0, 0});
    const auto authored = session.authoredHierarchy();
    ASSERT_EQ(authored->guides().size(), stroke->guides().size());
    auto preview = std::make_shared<GuideHierarchy>(*authored);
    for (std::size_t g = 0; g < authored->guides().size(); ++g) preview->setPoints(authored->guides()[g].id, stroke->guides()[g].points);
    session.setPreviewHierarchy(preview);
    const StrandsPtr during = session.evaluate(ViewRequest{}).strands;
    const auto dab = viewport.build(*during, skin);
    EXPECT_GT(expectScalesAlongTheirStrands(*dab, *during, *skin).x, 0.5f);
    EXPECT_LT(viewport.stats().kept, dab->scales.size() / 10);  // turned: bent again, not kept
    EXPECT_EQ(dab->points, buildScaleMesh(*during, skin)->points);
    // Released: the guides as brushed.
    session.setPreviewHierarchy(nullptr);
    session.setHierarchy(preview);
    const StrandsPtr after = session.evaluate(ViewRequest{}).strands;
    const auto released = viewport.build(*after, skin);
    EXPECT_GT(expectScalesAlongTheirStrands(*released, *after, *skin).x, 0.5f);
    EXPECT_EQ(released->points, buildScaleMesh(*after, skin)->points);

    // Flow: the arrows turn the strands and the scales with them.
    FlowSet south, east;
    for (const Vec3f at : {Vec3f{0, 0.8f, 0.6f}, Vec3f{0.6f, 0.8f, 0}, Vec3f{-0.6f, 0.8f, 0}, Vec3f{0, 0.8f, -0.6f}}) {
        south.pins.push_back(FlowSet::makePin(*skin, skin->closestPoint(at), {0, 0, 1}));
        east.pins.push_back(FlowSet::makePin(*skin, skin->closestPoint(at), {1, 0, 0}));
    }
    GroomData f;
    f.graphJson = scaleGroomGraph(R"({"name": "shaped", "type": "Flow"})", R"({"from": "scatter", "to": "shaped", "input": "strands"})");
    f.flowJson = south.toJson();
    f.scalp = skin;
    GroomSession flowed(f);
    ScaleMeshBuilder flowView;
    const StrandsPtr alongZ = flowed.evaluate(ViewRequest{}).strands;
    ASSERT_TRUE(alongZ);
    EXPECT_GT(expectScalesAlongTheirStrands(*flowView.build(*alongZ, skin), *alongZ, *skin).z, 0.5f);
    flowed.setFlowJson(east.toJson());
    const StrandsPtr alongX = flowed.evaluate(ViewRequest{}).strands;
    const auto turned = flowView.build(*alongX, skin);
    EXPECT_GT(expectScalesAlongTheirStrands(*turned, *alongX, *skin).x, 0.5f);
    EXPECT_EQ(turned->points, buildScaleMesh(*alongX, skin)->points);
}

// Past this share of a plate's length a scale following its strand is all the strand's (scales.cpp
// kStrandBase, and a little).
constexpr float kStrandBaseForTests = 0.26f;

// The shortest distance from p to a polyline.
float distanceToPolyline(const Vec3f& p, const Vec3f* pts, std::size_t n) {
    float best = 1e30f;
    for (std::size_t i = 1; i < n; ++i) {
        const Vec3f seg = pts[i] - pts[i - 1];
        const float t = std::clamp((p - pts[i - 1]).dot(seg) / std::max(seg.dot(seg), 1e-12f), 0.0f, 1.0f);
        best = std::min(best, (p - (pts[i - 1] + seg * t)).length());
    }
    return best;
}

TEST(Scales, AimByTheRootAndFollowTheStrandsCurve) {
    // A strand that leaves the root along +X and curls back over it: its chord points along -X,
    // its root along +X. No skin: flat on the plane the node saw (+Y up).
    StrandSet strands;
    const std::vector<Vec3f> curl = {{0, 0, 0}, {0.3f, 0.05f, 0}, {0.5f, 0.3f, 0}, {0.3f, 0.55f, 0}, {-0.4f, 0.6f, 0}};
    strands.addStrand(7, curl, std::vector<float>(curl.size(), 0.1f));
    auto set = std::make_shared<InstanceSet>();
    set->prototypes = {"groomlab:scale"};
    InstanceSet::Instance inst;
    inst.strand = 7;
    inst.id = 70;
    inst.onSkin = true;
    inst.t = 0.0f;
    inst.tile = 0.0f;
    set->instances = {inst};
    strands.setInstances(set);
    EXPECT_LT(set->resolve(strands)[0].y.normalized().x, -0.99f);  // aim tip: back along the chord
    set->instances[0].aimRoot = true;
    EXPECT_GT(set->resolve(strands)[0].y.normalized().x, 0.99f);  // aim root: the way it leaves
    const std::uint64_t aimed = set->contentHash();
    set->instances[0].aimRoot = false;
    EXPECT_NE(set->contentHash(), aimed);

    // Following it: the base flat on the plane, the rest about the strand's curve (no farther
    // from it than the plate's half width and height), the tip at the strand's tip.
    set->instances[0].followStrand = true;
    const auto mesh = buildScaleMesh(strands, nullptr);
    ASSERT_TRUE(mesh);
    const InstancePrototype& plate = *builtinPrototype("groomlab:scale");
    const ScaleMesh::Scale& sc = mesh->scales[0];
    EXPECT_GT(sc.y.normalized().x, 0.99f);  // follow strand aims by the root
    const float across = sc.x.length(), up = sc.z.length(), length = arcLength(curl.data(), curl.size());
    float tipY = -1.0f;
    std::size_t tip = 0;
    for (std::size_t v = 0; v < sc.vertexCount; ++v) {
        const Vec3f& q = plate.points[v];
        const Vec3f& w = mesh->points[sc.firstVertex + v];
        if (q.y > tipY) tipY = q.y, tip = v;
        if (q.y <= 1e-4f) EXPECT_NEAR(w.y, q.z * up, 1e-4f) << v;  // the base: as flat on the plane
        if (q.y >= kStrandBaseForTests) {
            const float reach = std::sqrt(q.x * q.x * across * across + q.z * q.z * up * up);
            EXPECT_LT(distanceToPolyline(w, curl.data(), curl.size()), reach + 1e-3f * length) << v;
        }
    }
    EXPECT_LT((mesh->points[sc.firstVertex + tip] - curl.back()).length(), 0.05f * length);
    // Flat, the same plate reaches nowhere near the curl's top.
    set->instances[0].followStrand = false;
    const auto flat = buildScaleMesh(strands, nullptr);
    float highest = 0.0f;
    for (const Vec3f& w : flat->points) highest = std::max(highest, w.y);
    EXPECT_LT(highest, 0.1f);
}

TEST(Scales, FollowTheStrandOffTheSkinKeptPerScale) {
    // Strands standing straight off a sphere (no bend): flat on the skin, the scales lie
    // low; following the strands, they stand up as spikes, their bases on the skin and nothing
    // inside it. The per-scale cache keeps a scale while its strand stays, bends it again when the
    // strand moves.
    ScaleGraph sg(uvSphere(5.0f), 1.0, 1.0, 0.3);
    sg.g.node(sg.comb).params().set("angle", 0.0);
    sg.params().set("tile", 0.0);
    auto highest = [&](const ScaleMesh& mesh) {
        float h = 0.0f;
        for (const Vec3f& w : mesh.points) h = std::max(h, w.length() - 5.0f);
        return h;
    };
    const StrandsPtr flat = sg.eval();
    EXPECT_LT(highest(*buildScaleMesh(*flat, sg.skin)), 0.2f);
    sg.params().set("follow", std::string("strand"));
    const StrandsPtr spiky = sg.eval();
    ScaleMeshBuilder builder;
    const auto spikes = builder.build(*spiky, sg.skin);
    EXPECT_EQ(builder.stats().bent, spikes->scales.size());
    EXPECT_GT(highest(*spikes), 0.9f);
    float lowest = 1e9f;
    for (const Vec3f& w : spikes->points) lowest = std::min(lowest, w.length() - 5.0f);
    EXPECT_GT(lowest, -0.02f);  // (the sphere's facets: a little under the true sphere)
    builder.build(*spiky, sg.skin);
    EXPECT_EQ(builder.stats().kept, spikes->scales.size());
    // Combed a little: every strand moved, every scale bent again, as a fresh build.
    sg.g.node(sg.comb).params().set("angle", 23.0);
    const StrandsPtr leaning = sg.eval();
    const auto leaned = builder.build(*leaning, sg.skin);
    EXPECT_EQ(builder.stats().kept, 0u);
    EXPECT_EQ(leaned->points, buildScaleMesh(*leaning, sg.skin)->points);
    EXPECT_NE(leaned->points, spikes->points);
    sg.params().set("follow", std::string("hair"));
    EXPECT_THROW(sg.eval(), GraphError);
    sg.params().set("follow", std::string("strand"));
    sg.params().set("aim", std::string("middle"));
    EXPECT_THROW(sg.eval(), GraphError);
}

TEST(Budget, Scales50k) {
    // About 50k scales on a sphere of radius 10 (area 1257): the graph to the Instance node, then
    // the bend (each scale ~100 vertices), then a rebuild that keeps them all.
    ScaleGraph sg(uvSphere(10.0f, 96, 192), 40.0, 0.5, 0.35);
    auto ms = [](std::chrono::steady_clock::time_point t0) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    auto t0 = std::chrono::steady_clock::now();
    const StrandsPtr s = sg.eval();
    const double evaluate = ms(t0);
    ASSERT_GT(s->instances()->size(), 40000u);
    ScaleMeshBuilder builder;
    t0 = std::chrono::steady_clock::now();
    const auto mesh = builder.build(*s, sg.skin);
    const double bend = ms(t0);
    t0 = std::chrono::steady_clock::now();
    builder.build(*s, sg.skin);
    const double kept = ms(t0);
    EXPECT_EQ(builder.stats().kept, mesh->scales.size());
    ScaleMeshOptions preview;
    preview.preview = true;
    preview.triangleBudget = 2000000;
    t0 = std::chrono::steady_clock::now();
    const auto quads = buildScaleMesh(*s, sg.skin, {}, preview);
    const double quadMs = ms(t0);
    std::printf("[ budget ] %zu scales: graph %.0f ms, bend %.0f ms (%zu vertices, %zu triangles), kept %.0f ms, "
                "preview quads %.0f ms\n",
                mesh->scales.size(), evaluate, bend, mesh->vertexCount(), mesh->triangleCount(), kept, quadMs);
    EXPECT_TRUE(quads->scales.front().quad);  // past the viewport's budget
    EXPECT_LT(bend, 5000.0);
}

}  // namespace
}  // namespace groomlab
