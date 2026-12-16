// SPDX-License-Identifier: Apache-2.0
// A groom set down by hand on another mesh (patch_placement.h): where it is held, the placer's
// gestures and pose, the mirrored copy of a groom, and its hair kept to the patch.

#include <cmath>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "groomlab/flow.h"
#include "groomlab/graph_io.h"
#include "groomlab/groom.h"
#include "groomlab/groom_placing.h"
#include "groomlab/groom_transfer.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/parts.h"
#include "groomlab/patch_placement.h"
#include "groomlab/scalp_paint.h"
#include "groomlab/subdivision.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

using json = nlohmann::json;

void expectNear(const Vec3f& a, const Vec3f& b, float tolerance) {
    EXPECT_NEAR(a.x, b.x, tolerance);
    EXPECT_NEAR(a.y, b.y, tolerance);
    EXPECT_NEAR(a.z, b.z, tolerance);
}

// A ball of radius 10 and a brow's hair on its front (+Z), a little up and to +X.
const MeshPtr& ball() {
    static const MeshPtr mesh = test::makeSphere(32, 64, 10.0f);
    return mesh;
}
PatchAnchor browAnchor() { return patchAnchor(*ball(), {2, 2, 8.8f}, {5, 3.5f, 10}, "Y"); }

// ---- The anchor ----

TEST(PatchPlacement, AnchorIsHeldOnTheSkinUnderTheHair) {
    const PatchAnchor a = browAnchor();
    EXPECT_TRUE(a.patch);
    EXPECT_NEAR(a.point.length(), 10.0f, 0.1f);
    EXPECT_NEAR(a.normal.length(), 1.0f, 1e-4f);
    EXPECT_GT(a.normal.dot(a.point.normalized()), 0.99f);
    EXPECT_GT(a.point.z, 8.0f);
    EXPECT_GT(a.point.x, 2.0f);
}

TEST(PatchPlacement, HairAllRoundIsHeldAtTheTop) {
    const PatchAnchor y = patchAnchor(*ball(), {-11, -5, -11}, {11, 12, 11}, "Y");
    EXPECT_FALSE(y.patch);
    EXPECT_GT(y.normal.y, 0.95f);
    const PatchAnchor z = patchAnchor(*ball(), {-11, -11, -5}, {11, 11, 12}, "Z");
    EXPECT_GT(z.normal.z, 0.95f);
    EXPECT_THROW(patchAnchor(ScalpMesh(), {0, 0, 0}, {1, 1, 1}, "Y"), std::invalid_argument);
}

// ---- The placer ----

TEST(PatchPlacement, FollowsThePointerUntilItIsSetDown) {
    PatchPlacer p(browAnchor());
    EXPECT_FALSE(p.onMesh());
    p.press(PatchPlacer::Drag::Move, 0, 0);  // off the mesh still: nothing to set down
    EXPECT_FALSE(p.down());
    EXPECT_TRUE(p.hover({0, 0, 20}, {0, 0, 1}));
    expectNear(p.pose().apply(p.anchor().point), {0, 0, 20}, 1e-4f);
    p.press(PatchPlacer::Drag::Turn, 0, 0);  // the first press only sets it down
    EXPECT_TRUE(p.down());
    EXPECT_FALSE(p.drag(50, 0, nullptr, nullptr));
    EXPECT_EQ(p.turn(), 0.0f);
    p.release();
    EXPECT_FALSE(p.hover({5, 0, 20}, {0, 0, 1}));
    expectNear(p.pose().apply(p.anchor().point), {0, 0, 20}, 1e-4f);
}

TEST(PatchPlacement, DragsMoveTurnAndSize) {
    PatchPlacer p(browAnchor());
    p.hover({0, 0, 20}, {0, 0, 1});
    p.press(PatchPlacer::Drag::Move, 0, 0);
    const Vec3f point{20, 0, 0}, normal{2, 0, 0};
    EXPECT_TRUE(p.drag(10, 0, &point, &normal));
    p.release();
    expectNear(p.pose().apply(p.anchor().point), point, 1e-4f);
    expectNear(p.pose().rotation * p.anchor().normal, {1, 0, 0}, 1e-4f);
    p.press(PatchPlacer::Drag::Turn, 0, 0);
    p.drag(-40, 0, nullptr, nullptr);
    p.release();
    EXPECT_NEAR(p.turn(), 20.0f, 1e-3f);
    expectNear(p.pose().rotation * p.anchor().normal, {1, 0, 0}, 1e-4f);  // about the skin's normal
    p.press(PatchPlacer::Drag::Size, 0, 0);
    p.drag(100, 0, nullptr, nullptr);
    EXPECT_GT(p.size(), 1.5f);
    p.drag(1e6f, 0, nullptr, nullptr);
    EXPECT_EQ(p.size(), PatchPlacer::kMaxSize);
    p.release();
    expectNear(p.pose().apply(p.anchor().point), point, 1e-3f);
    p.setTurn(270.0f);
    EXPECT_NEAR(p.turn(), -90.0f, 1e-3f);
}

TEST(PatchPlacement, MatrixIsThePose) {
    PatchPlacer p(browAnchor());
    p.hover({3, 4, 5}, {1, 2, 3});
    p.setTurn(35.0f);
    p.setSize(1.7f);
    const Similarity s = p.pose();
    const std::array<double, 16> m = similarityMatrix(s);
    const Vec3f v{1, -2, 0.5f};
    Vec3f out;
    for (std::size_t c = 0; c < 3; ++c) {
        const double value = v.x * m[c] + v.y * m[4 + c] + v.z * m[8 + c] + m[12 + c];
        (c == 0 ? out.x : c == 1 ? out.y : out.z) = static_cast<float>(value);
    }
    expectNear(out, s.apply(v), 1e-3f);
}

TEST(PatchPlacement, MirroredPoseIsTheMirrorImage) {
    PatchPlacer p(browAnchor());
    const Vec3f at = Vec3f{4, 2, 8}.normalized() * 10.0f;
    p.hover(at, at);
    p.setTurn(25.0f);
    p.setSize(1.3f);
    const Similarity pose = p.pose(), other = mirroredPose(pose, p.anchor(), *ball());
    EXPECT_EQ(other.scale, pose.scale);
    // Every point of the mirrored copy lands where the groom's own point does, mirrored.
    for (const Vec3f& v : {p.anchor().point, p.anchor().point + Vec3f{1, 0, 0}, p.anchor().point + Vec3f{0, 1, 1}}) {
        expectNear(other.apply(mirrorPoint(v, 0, 0.0f)), mirrorPoint(pose.apply(v), 0, 0.0f), 0.1f);
    }
    // A turn, not a reflection.
    const Mat3f& r = other.rotation;
    EXPECT_NEAR(r.rows[0].cross(r.rows[1]).dot(r.rows[2]), 1.0f, 1e-3f);
}

// ---- The mirrored copy ----

GroomFile browFile() {
    GroomFile file;
    file.data.scalp = ball();
    GuideHierarchy h;
    const GroupId root = h.addGroup("brow");
    const GroupId locks = h.addGroup("locks", root);
    for (int i = 0; i < 4; ++i) {
        const Vec3f base = Vec3f{2.0f + i, 3.0f, 8.0f}.normalized() * 10.0f;
        std::vector<Vec3f> points;
        for (int k = 0; k < 5; ++k) points.push_back(base + base.normalized() * (0.2f * k) + Vec3f{0.15f * k * k, 0.05f * k, 0});
        const GuideId id = h.addGuide(root, points);
        std::vector<Vec3f> child = points;
        for (Vec3f& q : child) q = q + Vec3f{0.1f, 0.1f, 0.0f};
        h.addChildGuide(locks, id, child);
    }
    h.evaluate(ball().get());
    file.data.hierarchyJson = h.toJson();
    FlowSet flow;
    FlowPin pin;
    pin.root = ball()->closestPoint({3, 3, 9}).root;
    pin.local = Vec3f{0.6f, 0.8f, 0.0f};
    flow.pins.push_back(pin);
    FlowSink sink;
    sink.root = pin.root;
    sink.angle = 70.0f;
    flow.sinks.push_back(sink);
    file.data.flowJson = flow.toJson();
    file.data.graphJson = R"({"version": 1, "nodes": [
        {"name": "scalp", "type": "Scalp"}, {"name": "scatter", "type": "Scatter"},
        {"name": "bend", "type": "Gravity", "params": {"direction": [0.5, -1.0, 0.25]}}, {"name": "output", "type": "Output"}],
        "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"}, {"from": "scatter", "to": "bend", "input": "strands"},
        {"from": "bend", "to": "output", "input": "strands"}]})";
    return file;
}

Vec3f pinDirection(const ScalpMesh& mesh, const FlowPin& pin) {
    const auto& t = mesh.triangles()[static_cast<std::size_t>(pin.root.face)];
    const Vec3f &a = mesh.points()[t[0]], &b = mesh.points()[t[1]], &c = mesh.points()[t[2]];
    const Vec3f x = (b - a).normalized(), n = (b - a).cross(c - a).normalized();
    return x * pin.local.x + n.cross(x) * pin.local.y + n * pin.local.z;
}

TEST(PatchPlacement, MirroredCopyIsTheMirrorImage) {
    const GroomFile from = browFile();
    GroomFile to = from;
    mirrorGroomFile(to);
    ASSERT_EQ(to.data.scalp->triangleCount(), ball()->triangleCount());
    const SurfacePoint front = to.data.scalp->closestPoint({-3, 3, 9});
    EXPECT_GT(front.normal.dot(front.position), 0.0f);  // it faces out still

    GuideHierarchy a = GuideHierarchy::fromJson(from.data.hierarchyJson), b = GuideHierarchy::fromJson(to.data.hierarchyJson);
    a.evaluate(from.data.scalp.get());
    b.evaluate(to.data.scalp.get());
    ASSERT_EQ(a.guides().size(), b.guides().size());
    for (const HierarchyGuide& g : a.guides()) {
        const HierarchyGuide* m = b.guide(g.id);
        ASSERT_NE(m, nullptr);
        EXPECT_EQ(m->group, g.group);
        EXPECT_EQ(m->parent, g.parent);
        ASSERT_EQ(m->points.size(), g.points.size());
        for (std::size_t i = 0; i < g.points.size(); ++i) expectNear(m->points[i], mirrorPoint(g.points[i], 0, 0.0f), 2e-3f);
    }
    const FlowSet fa = FlowSet::fromJson(from.data.flowJson), fb = FlowSet::fromJson(to.data.flowJson);
    expectNear(to.data.scalp->position(fb.pins[0].root), mirrorPoint(ball()->position(fa.pins[0].root), 0, 0.0f), 1e-4f);
    expectNear(pinDirection(*to.data.scalp, fb.pins[0]), mirrorVector(pinDirection(*ball(), fa.pins[0]), 0), 1e-4f);
    EXPECT_EQ(fb.sinks[0].angle, -fa.sinks[0].angle);
    const json graph = json::parse(to.data.graphJson);
    EXPECT_FLOAT_EQ(graph["nodes"][2]["params"]["direction"][0].get<float>(), -0.5f);
    EXPECT_FLOAT_EQ(graph["nodes"][2]["params"]["direction"][1].get<float>(), -1.0f);
}

// A scalp drawn smooth: the guides are rooted on it refined, whose faces are not the file's scalp's.
// Wherever the groom is set down they come along, read on the scalp refined or as it is.
TEST(PatchPlacement, GuidesOnASmoothedScalpComeAlong) {
    GroomFile file = browFile();
    GuideHierarchy smooth = GuideHierarchy::fromJson(file.data.hierarchyJson);
    smooth.evaluate(subdivideScalp(ball(), 2).get());
    file.data.hierarchyJson = smooth.toJson();
    EXPECT_EQ(rootedSubdivision(smooth, *ball()), 2);

    Similarity pose;
    pose.scale = 1.5f;
    pose.translation = {3, 60, -4};
    GroomFile there = file;
    poseGroomFile(there, pose);
    for (const int levels : {0, 2}) {
        GuideHierarchy h = GuideHierarchy::fromJson(there.data.hierarchyJson);
        h.setScale(static_cast<float>(groomFileScale(there.data)));
        h.evaluate(subdivideScalp(there.data.scalp, levels).get());
        for (const HierarchyGuide& g : smooth.guides()) {
            const HierarchyGuide* m = h.guide(g.id);
            ASSERT_NE(m, nullptr);
            expectNear(m->points.front(), pose.apply(g.points.front()), 0.1f);
            expectNear(m->points.back(), pose.apply(g.points.back()), 0.1f);
        }
    }

    // The scalp alone moved (Maya's transform on it), the text as it was: the move starts where they are now.
    std::vector<Vec3f> points = ball()->points();
    for (Vec3f& p : points) p = p + Vec3f{0, 60, 0};
    const ScalpMesh lifted = ball()->withPoints(points);
    const GroomTransferTexts moved = transferGroomTexts(file.data.hierarchyJson, {}, {}, ScalpMapping(lifted, lifted, TransferOptions{}), 1.0);
    GuideHierarchy h = GuideHierarchy::fromJson(moved.hierarchyJson);
    h.evaluate(&lifted);
    for (const HierarchyGuide& g : smooth.guides()) expectNear(h.guide(g.id)->points.front(), g.points.front() + Vec3f{0, 60, 0}, 0.1f);

    GroomFile mirrored = file;
    auto drawn = std::make_shared<ScalpMesh>(*ball());
    drawn->setRenderSubdivision(2, "smooth mesh preview");
    drawn->setPolygons(std::vector<std::int32_t>(ball()->triangleCount(), 1));
    mirrored.data.scalp = drawn;
    mirrorGroomFile(mirrored);
    EXPECT_EQ(mirrored.data.scalp->renderSubdivision(), 2);  // (drawn smooth as well, or they would be left behind)
    EXPECT_EQ(mirrored.data.scalp->polygons(), drawn->polygons());
    h = GuideHierarchy::fromJson(mirrored.data.hierarchyJson);
    EXPECT_EQ(rootedSubdivision(h, *mirrored.data.scalp), 2);
    h.evaluate(subdivideScalp(mirrored.data.scalp, 2).get());
    for (const HierarchyGuide& g : smooth.guides()) {
        expectNear(h.guide(g.id)->points.back(), mirrorPoint(g.points.back(), 0, 0.0f), 0.02f);
    }
}

TEST(PatchPlacement, MirroredTwiceIsTheGroom) {
    const GroomFile from = browFile();
    GroomFile to = from;
    mirrorGroomFile(to);
    mirrorGroomFile(to);
    EXPECT_EQ(to.data.scalp->triangles(), ball()->triangles());
    GuideHierarchy a = GuideHierarchy::fromJson(from.data.hierarchyJson), b = GuideHierarchy::fromJson(to.data.hierarchyJson);
    a.evaluate(from.data.scalp.get());
    b.evaluate(to.data.scalp.get());
    for (const HierarchyGuide& g : a.guides()) {
        const HierarchyGuide* m = b.guide(g.id);
        ASSERT_NE(m, nullptr);
        for (std::size_t i = 0; i < g.points.size(); ++i) expectNear(m->points[i], g.points[i], 4e-3f);
    }
}

TEST(PatchPlacement, MirrorSaysWhatItLeavesOut) {
    GroomFile file = browFile();
    file.data.correctivesJson = R"({"frames": [1]})";
    std::vector<std::string> warnings;
    mirrorGroomFile(file, &warnings);
    EXPECT_EQ(warnings.size(), 1u);
    EXPECT_TRUE(file.data.correctivesJson.empty());
    GroomFile none;
    EXPECT_THROW(mirrorGroomFile(none), GroomFileError);
}

// ---- Hair kept to the patch ----

TEST(PatchPlacement, ReachKeepsMapsToThePatch) {
    // A small plane set down on a bigger one, its map 1 all over: 1 under it, 0 far from it.
    const MeshPtr small = test::makePlane(4, 1.0f), big = test::makePlane(40, 10.0f);
    TransferOptions options;
    options.method = TransferMethod::Closest;
    options.reach = 0.3f;
    const ScalpMapping mapping(*small, *big, options);
    const std::vector<float> ones(small->pointCount(), 1.0f);
    const std::vector<float> out = projectVertexMap(ones, 1, mapping);
    ASSERT_EQ(out.size(), big->pointCount());
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Vec3f& p = big->points()[i];
        const float dx = std::max(0.0f, p.x - 1.0f), dz = std::max(0.0f, p.z - 1.0f);
        const float d = std::sqrt(dx * dx + dz * dz);
        if (d < 0.29f) EXPECT_FLOAT_EQ(out[i], 1.0f) << p.x << " " << p.z;
        if (d > 0.31f) EXPECT_FLOAT_EQ(out[i], 0.0f) << p.x << " " << p.z;
    }
}

TEST(PatchPlacement, GraphKeptToAMap) {
    // A free density takes the map; one something drives already is thinned after its Scatter.
    const json free = json::parse(graphKeptToMap("", kPatchMap));
    bool fed = false;
    for (const json& c : free["connections"]) fed = fed || (c["to"] == "scatter" && c["input"] == "density" && c["from"] == "patch");
    EXPECT_TRUE(fed);
    const json driven = json::parse(graphKeptToMap(free.dump(), "other"));
    int culls = 0, fromCull = 0;
    for (const json& n : driven["nodes"]) culls += n["type"] == "Cull";
    for (const json& c : driven["connections"]) fromCull += c["from"] == "otherEdge";
    EXPECT_EQ(culls, 1);
    EXPECT_EQ(fromCull, 1);
    EXPECT_NO_THROW(loadGraphJson(driven.dump()));
    // One that reads a projected map is kept by it.
    EXPECT_EQ(graphKeptToMap(free.dump(), "other", {kPatchMap}), free.dump());
    const std::string none = R"({"version":1,"nodes":[{"name":"output","type":"Output"}],"connections":[]})";
    EXPECT_EQ(graphKeptToMap(none, kPatchMap), none);
}

TEST(PatchPlacement, ClumpsKeepTheirSizeOnABiggerScalp) {
    const std::string graph = R"({"version":1,"nodes":[{"name":"a","type":"Clump","params":{"count":100}},
        {"name":"b","type":"Clump","params":{"clumpBy":"size","count":100}}],"connections":[]})";
    const json out = json::parse(graphForScalpArea(graph, 4.0));
    EXPECT_EQ(out["nodes"][0]["params"]["count"], 400);
    EXPECT_EQ(out["nodes"][1]["params"]["count"], 100);
    EXPECT_EQ(graphForScalpArea(graph, 1.0), graph);
    const json scattered = json::parse(graphForScalpArea("", 4.0));
    for (const json& n : scattered["nodes"]) {
        if (n["type"] == "Scatter") EXPECT_DOUBLE_EQ(n["params"]["scalpShare"].get<double>(), 0.25);
    }
}

TEST(PatchPlacement, PlacedGroomIsKeptToThePatch) {
    const MeshPtr small = test::makePlane(4, 1.0f), fine = test::makePlane(40, 10.0f);
    const TransferOptions options = patchTransferOptions(0.5f, {0, 1, 0});
    ScalpMaps maps;
    const json graph = json::parse(keepGroomToPatch("", maps, {}, ScalpMapping(*small, *fine, options), 0.5f, {}));
    ASSERT_EQ(maps.maps.count(kPatchMap), 1u);
    EXPECT_EQ(maps.maps[kPatchMap].kind, "vertices");
    EXPECT_EQ(maps.maps[kPatchMap].values.size(), fine->pointCount());
    EXPECT_EQ(graph["nodes"].back()["type"], "Map");
    for (const json& n : graph["nodes"]) {
        if (n["type"] == "Scatter") EXPECT_NEAR(n["params"]["scalpShare"].get<double>(), 0.01, 1e-6);
    }

    // Faces bigger than the patch: an image, where there are UVs; said where there are none.
    const MeshPtr coarse = test::makePlane(2, 10.0f);
    auto unwrapped = std::make_shared<ScalpMesh>(coarse->points(), coarse->triangles());
    std::vector<ScalpMesh::UV> uvs;
    for (const auto& t : coarse->triangles()) {
        for (const std::int32_t v : t) uvs.push_back({coarse->points()[static_cast<std::size_t>(v)].x / 10.0f, coarse->points()[static_cast<std::size_t>(v)].z / 10.0f});
    }
    unwrapped->setCornerUVs(uvs);
    std::vector<Vec3f> moved = small->points();
    for (Vec3f& p : moved) p = p + Vec3f{2, 0, 2};
    const ScalpMesh patch = small->withPoints(moved);
    MapProjectionFiles files;
    int written = 0;
    files.write = [&](const std::string&, const TexturePaint&) { return ++written, std::string("patch.png"); };
    maps = {};
    std::vector<std::string> warnings;
    keepGroomToPatch("", maps, {}, ScalpMapping(patch, *unwrapped, options), 0.5f, files, &warnings);
    EXPECT_EQ(written, 1);
    EXPECT_EQ(maps.maps[kPatchMap].kind, "texture");
    EXPECT_TRUE(warnings.empty());
    maps = {};
    keepGroomToPatch("", maps, {}, ScalpMapping(patch, *coarse, options), 0.5f, files, &warnings);
    EXPECT_EQ(warnings.size(), 1u);

    // The same mesh all over: nothing to keep it from.
    maps = {};
    EXPECT_EQ(keepGroomToPatch("", maps, {}, ScalpMapping(*small, *small, options), 0.5f, files), "");
    EXPECT_TRUE(maps.maps.empty());
}

TEST(PatchPlacement, ReachStopsAtTheOtherSide) {
    const MeshPtr top = test::makePlane(4, 1.0f);
    std::vector<ScalpMesh::Triangle> turned = top->triangles();
    for (ScalpMesh::Triangle& t : turned) std::swap(t[0], t[1]);
    std::vector<Vec3f> lower = top->points();
    for (Vec3f& p : lower) p.y = -0.05f;
    const ScalpMesh under(lower, turned);
    TransferOptions options;
    options.reach = 0.2f;
    for (const float v : projectVertexMap(std::vector<float>(top->pointCount(), 1.0f), 1, ScalpMapping(*top, under, options))) EXPECT_EQ(v, 0.0f);
}

TEST(PatchPlacement, AHollowDoesNotTipThePatch) {
    // A small dent beside the middle of a flat sheet: steep at the one point, the patch faces up still.
    const MeshPtr flat = test::makePlane(40, 10.0f);
    std::vector<Vec3f> points = flat->points();
    for (Vec3f& p : points) {
        const float d = (p - Vec3f{5.5f, 0, 5}).length();
        if (d < 1.0f) p.y -= 1.0f - d;
    }
    const ScalpMesh dented = flat->withPoints(points);
    const SurfacePoint at = dented.closestPoint({5, -0.5f, 5});
    ASSERT_LT(at.normal.normalized().y, 0.85f);
    EXPECT_GT(facingOverPatch(dented, at, 3.0f).y, 0.99f);
}

TEST(PatchPlacement, LaidStraightDown) {
    // A patch above a steep slope: each point lands under itself, not at the closest point beside it.
    const MeshPtr flat = test::makePlane(4, 1.0f);
    const MeshPtr base = test::makePlane(8, 4.0f);
    std::vector<Vec3f> slope = base->points();
    for (Vec3f& p : slope) p = Vec3f{p.x - 1.5f, (p.x - 2.0f) * 1.5f, p.z - 1.5f};
    const ScalpMesh hill = base->withPoints(slope);
    const TransferOptions options = patchTransferOptions(1.5f, {0, 1, 0});
    const ScalpMapping mapping(*flat, hill, options);
    for (const Vec3f& p : flat->points()) {
        const SurfacePoint at = mapping.onto(p);
        EXPECT_NEAR(at.position.x, p.x, 1e-3f);
        EXPECT_NEAR(at.position.z, p.z, 1e-3f);
        EXPECT_NEAR(at.position.y, (p.x - 0.5f) * 1.5f, 1e-3f);
    }
    // ... and the maps come down the same way: 1 right under the patch, 0 beside it.
    const std::vector<float> under = projectVertexMap(std::vector<float>(flat->pointCount(), 1.0f), 1, mapping);
    for (std::size_t i = 0; i < under.size(); ++i) {
        const Vec3f& p = hill.points()[i];
        if (p.x > 0.01f && p.x < 0.99f && p.z > 0.01f && p.z < 0.99f) EXPECT_FLOAT_EQ(under[i], 1.0f);
        if (p.x < -0.01f || p.x > 1.01f || p.z < -0.01f || p.z > 1.01f) EXPECT_FLOAT_EQ(under[i], 0.0f);
    }
}

TEST(PatchPlacement, AssetAnchorReadsTheGuides) {
    const PatchAnchor a = groomAssetAnchor({browFile()}, "Y");
    EXPECT_TRUE(a.patch);
    EXPECT_GT(a.point.x, 2.0f);
    EXPECT_GT(a.point.z, 6.0f);
    // ... and how far round them its hair grows: all of it lies in the patch's reach.
    GroomFile wide = browFile();
    wide.data.graphJson = R"({"nodes":[{"name":"scatter","type":"Scatter","params":{"guideRadius":0.75}}],"connections":[],"output":"scatter"})";
    GroomFile near = wide;
    near.data.graphJson = R"({"nodes":[{"name":"scatter","type":"Scatter","params":{}}],"connections":[],"output":"scatter"})";
    const PatchAnchor more = groomAssetAnchor({wide}, "Y"), less = groomAssetAnchor({near}, "Y");
    EXPECT_NEAR(more.reach() - less.reach(), 0.75f, 1e-4f);
    expectNear(more.normal, less.normal, 0.0f);  // it faces as its guides lie, however far the hair goes
    EXPECT_FLOAT_EQ(more.radius, less.radius);
    GroomFile sheet;
    sheet.data.scalp = test::makePlane(4, 1.0f);
    const PatchAnchor s = groomAssetAnchor({sheet}, "Y");
    EXPECT_TRUE(s.patch);  // a piece of skin, whatever grows on it
    EXPECT_GT(s.normal.y, 0.99f);
    GroomFile head;
    head.data.scalp = ball();
    EXPECT_FALSE(groomAssetAnchor({head}, "Y").patch);
    EXPECT_THROW(groomAssetAnchor({GroomFile()}, "Y"), std::invalid_argument);
}

// ---- Bringing an asset in (groom_placing.h) ----

GroomFile headFile(const std::string& name, const MeshPtr& scalp) {
    GroomFile file;
    file.name = name;
    file.data.scalp = scalp;
    return file;
}

MeshPtr scaledBall(const Vec3f& by) {
    std::vector<Vec3f> points = ball()->points();
    for (Vec3f& p : points) p = {p.x * by.x, p.y * by.y, p.z * by.z};
    return std::make_shared<ScalpMesh>(ball()->withPoints(points));
}

TEST(PatchPlacement, PlanSaysWhichGroomGoesWhere) {
    const MeshPtr other = test::makeSphere(20, 30, 14.0f);
    const std::vector<GroomFile> two = {headFile("hair", ball()), headFile("hair", ball()), headFile("", other)};
    const GroomAssetPlan own = planGroomAsset(two, nullptr, "Y", "Long Curls");
    ASSERT_EQ(own.grooms.size(), 3u);
    EXPECT_EQ(own.way, "own");
    EXPECT_EQ(own.grooms[0].name, "hair");
    EXPECT_EQ(own.grooms[1].name, "hair_2");
    EXPECT_EQ(own.grooms[2].name, "Long_Curls");
    EXPECT_EQ(own.grooms[1].scalp, 0);
    EXPECT_EQ(own.grooms[2].scalp, 2);

    const std::vector<GroomFile> head = {headFile("hair", ball())};
    EXPECT_EQ(planGroomAsset(head, ball().get(), "Y", "", false).way, "same");
    EXPECT_EQ(planGroomAsset(head, other.get(), "Y", "", false).way, "bounds");
    const MeshPtr body = scaledBall({1, 6, 1});
    auto longer = std::make_shared<ScalpMesh>(other->points(), other->triangles());
    std::vector<Vec3f> stretched = other->points();
    for (Vec3f& p : stretched) p.y *= 6.0f;
    const auto shaped = std::make_shared<ScalpMesh>(longer->withPoints(stretched));
    EXPECT_EQ(planGroomAsset(head, shaped.get(), "Y", "").way, "markers");
    EXPECT_EQ(planGroomAsset(head, body.get(), "Y", "", false).way, "same");  // the same mesh, posed

    // By hand wherever there is a pointer, the mesh it was made on too.
    EXPECT_EQ(planGroomAsset(head, ball().get(), "Y", "").way, "hand");
    EXPECT_EQ(planGroomAsset(head, other.get(), "Y", "").way, "hand");
    EXPECT_EQ(planGroomAsset(head, nullptr, "Y", "").way, "own");
    const std::vector<GroomFile> brow = {browFile()};
    const GroomAssetPlan hand = planGroomAsset(brow, other.get(), "Y", "brow");
    EXPECT_EQ(hand.way, "hand");
    EXPECT_TRUE(hand.anchor.patch);
    EXPECT_EQ(planGroomAsset(brow, other.get(), "Y", "brow", false).way, "bounds");
    EXPECT_EQ(planGroomAsset(brow, shaped.get(), "Y", "brow").way, "hand");
    EXPECT_EQ(planGroomAsset(brow, brow[0].data.scalp.get(), "Y", "brow").way, "hand");
    EXPECT_EQ(planGroomAsset(brow, brow[0].data.scalp.get(), "Y", "brow", false).way, "same");
}

TEST(PatchPlacement, PlacingFollowsTheRay) {
    const MeshPtr target = test::makeSphere(40, 60, 20.0f);
    GroomPlacing placing({browFile()}, target, "Y");
    EXPECT_TRUE(placing.spots().empty());
    const Vec3f in{0, 0, -1};
    EXPECT_FALSE(placing.hover({50, 0, 100}, in));  // beside it
    EXPECT_FALSE(placing.press(PatchPlacer::Drag::Move, 0, 0, {50, 0, 100}, in));
    EXPECT_FALSE(placing.placer().down());
    EXPECT_TRUE(placing.hover({6, 4, 100}, in));
    ASSERT_EQ(placing.spots().size(), 1u);
    GroomPlacing::Spot spot = placing.spots()[0];
    EXPECT_NEAR(spot.point.x, 6.0f, 1e-3f);
    EXPECT_NEAR(spot.point.y, 4.0f, 1e-3f);
    EXPECT_GT(spot.normal.dot(spot.point.normalized()), 0.99f);
    EXPECT_FLOAT_EQ(spot.radius, placing.placer().anchor().reach());

    EXPECT_TRUE(placing.press(PatchPlacer::Drag::Move, 0, 0, {6, 4, 100}, in));
    placing.release();
    EXPECT_FALSE(placing.hover({0, 0, 100}, in));  // set down: the pointer lets it be
    EXPECT_TRUE(placing.press(placingDrag(false, true), 0, 0, {50, 0, 100}, in));  // sized from anywhere
    EXPECT_TRUE(placing.drag(50, 0, {50, 0, 100}, in));
    EXPECT_GT(placing.placer().size(), 1.0f);
    EXPECT_FLOAT_EQ(placing.spots()[0].radius, placing.placer().anchor().reach() * placing.placer().size());
    placing.release();

    placing.setMirror(true);
    ASSERT_EQ(placing.spots().size(), 2u);
    spot = placing.spots()[1];
    expectNear(spot.point, mirrorPoint(placing.spots()[0].point, 0, 0.0f), 0.05f);
    expectNear(spot.normal, mirrorVector(placing.spots()[0].normal, 0), 0.02f);
    EXPECT_THROW(GroomPlacing({browFile()}, nullptr, "Y"), std::invalid_argument);
    EXPECT_THROW(placingDragFromName("lift"), std::invalid_argument);
}

// The pointer right along an edge (the middle of a symmetric face): a ray slips between its two faces
// now and then. The groom stays on the side seen, not on the back.
TEST(PatchPlacement, PlacingDoesNotSlipThroughAnEdge) {
    const MeshPtr target = test::makeSphere(40, 60, 20.0f);
    GroomPlacing placing({browFile()}, target, "Y");
    const std::vector<Vec3f>& points = target->points();
    int slipped = 0, tried = 0;
    for (const Vec3f& eye : {Vec3f{0, 0, 70}, Vec3f{0, 7.3f, 64.1f}, Vec3f{13.7f, 3.1f, 58.9f}}) {
        for (std::size_t i = 1; i < points.size(); ++i) {
            const Vec3f at = (points[i - 1] + points[i]) * 0.5f;
            if (!((eye - at).normalized().dot(at.normalized()) > 0.3f) || (points[i - 1] - points[i]).length() > 3.0f) continue;
            for (const Vec3f& aim : {at, points[i]}) {
                SurfacePoint raw;
                slipped += !target->intersectRay(eye, (aim - eye).normalized(), &raw) || (raw.position - aim).length() > 1.0f;
                ASSERT_TRUE(placing.hover(eye, aim - eye));
                ASSERT_LT((placing.spots()[0].point - aim).length(), 0.1f) << aim.x << " " << aim.y << " " << aim.z;
                ++tried;
            }
        }
    }
    EXPECT_GT(tried, 1000);
    RecordProperty("slipped", slipped);
    std::printf("%d of %d rays slip through alone\n", slipped, tried);
}

TEST(PatchPlacement, PlacingStartsWhereItLayOnAMeshAlike) {
    GroomPlacing onHead({browFile()}, test::makeSphere(40, 60, 20.0f), "Y");
    ASSERT_TRUE(onHead.fit());
    EXPECT_TRUE(onHead.placer().down());
    EXPECT_NEAR(onHead.placer().size(), 2.0f, 0.02f);
    expectNear(onHead.spots()[0].point, onHead.placer().anchor().point * 2.0f, 0.2f);
    GroomPlacing onFloor({browFile()}, test::makePlane(4, 100.0f), "Y");
    EXPECT_FALSE(onFloor.fit());
    EXPECT_TRUE(onFloor.spots().empty());
    EXPECT_EQ(onHead.way(), "hand");  // (a patch, on another mesh: put on from where it lies)
}

// On the mesh it was made on it starts where it lay, and goes back strand for strand unless it is moved.
TEST(PatchPlacement, PlacingStartsInItsPlaceOnItsOwnMesh) {
    const GroomFile brow = browFile();
    const ScalpMesh& own = *brow.data.scalp;
    GroomPlacing placing({brow}, brow.data.scalp, "Y");
    ASSERT_TRUE(placing.fit());
    EXPECT_FLOAT_EQ(placing.placer().size(), 1.0f);
    EXPECT_FLOAT_EQ(placing.placer().turn(), 0.0f);
    for (const Vec3f& p : own.points()) expectNear(placing.spots()[0].pose.apply(p), p, 1e-3f);
    EXPECT_EQ(placing.way(), "same");
    placing.setMirror(true);  // (the copy is put on from its spot, the groom itself stays as it was)
    EXPECT_EQ(placing.way(), "same");
    const float turn = placing.placer().turn();
    placing.placer().setTurn(turn + 10.0f);
    EXPECT_EQ(placing.way(), "hand");
    placing.placer().setTurn(turn);
    EXPECT_EQ(placing.way(), "same");
    placing.placer().setSize(1.2f);
    EXPECT_EQ(placing.way(), "hand");

    // The mesh carried off, turned and grown since: in its place there.
    Similarity moved;
    const Vec3f axis = Vec3f{1, 2, 0.5f}.normalized();
    const Vec3f x = rotateAxisAngle({1, 0, 0}, axis, 1.1f), y = rotateAxisAngle({0, 1, 0}, axis, 1.1f), z = rotateAxisAngle({0, 0, 1}, axis, 1.1f);
    moved.rotation = Mat3f{{Vec3f{x.x, y.x, z.x}, Vec3f{x.y, y.y, z.y}, Vec3f{x.z, y.z, z.z}}};
    moved.scale = 1.5f;
    moved.translation = {40, 180, -7};
    std::vector<Vec3f> points = own.points();
    for (Vec3f& p : points) p = moved.apply(p);
    GroomPlacing there({brow}, std::make_shared<ScalpMesh>(own.withPoints(points)), "Y");
    ASSERT_TRUE(there.fit());
    EXPECT_NEAR(there.placer().size(), 1.5f, 1e-3f);
    const Similarity pose = there.spots()[0].pose;
    for (const Vec3f& p : own.points()) expectNear(pose.apply(p), moved.apply(p), 0.02f);
    EXPECT_EQ(there.way(), "same");
}

// A drag takes the groom along by where it was pressed: it does not jump to the pointer.
TEST(PatchPlacement, ADragTakesItAlong) {
    const Vec3f in{0, 0, -1};
    const MeshPtr target = test::makeSphere(40, 60, 20.0f);
    GroomPlacing placing({browFile()}, target, "Y");
    ASSERT_TRUE(placing.press(PatchPlacer::Drag::Move, 0, 0, {4, 3, 100}, in));
    placing.release();
    const Vec3f was = placing.spots()[0].point;
    const float beside = 0.5f * placing.spots()[0].radius;
    ASSERT_TRUE(placing.press(PatchPlacer::Drag::Move, 0, 0, {4 + beside, 3, 100}, in));
    ASSERT_TRUE(placing.drag(1, 0, {4 + beside, 3, 100}, in));
    expectNear(placing.spots()[0].point, was, 0.05f);
    ASSERT_TRUE(placing.drag(2, 0, {4 + beside, 5, 100}, in));
    EXPECT_NEAR(placing.spots()[0].point.x, was.x, 0.3f);
    EXPECT_NEAR(placing.spots()[0].point.y, was.y + 2.0f, 0.3f);
    placing.release();
    // Pressed well beside it: fetched there.
    ASSERT_TRUE(placing.press(PatchPlacer::Drag::Move, 0, 0, {-12, -6, 100}, in));
    ASSERT_TRUE(placing.drag(1, 0, {-12, -6, 100}, in));
    EXPECT_NEAR(placing.spots()[0].point.x, -12.0f, 1e-2f);
    EXPECT_NEAR(placing.spots()[0].point.y, -6.0f, 1e-2f);
}

// ... and set down turned, it is all there: no part of the mesh is left bald, whatever way it faces.
TEST(PatchPlacement, AHeadOfHairIsSetDownWhole) {
    GroomPlacing placing({headFile("hair", ball())}, ball(), "Y");
    ASSERT_TRUE(placing.fit());
    placing.placer().setTurn(30.0f);
    const GroomPlacing::Spot spot = placing.spots()[0];
    const TransferOptions options = patchTransferOptions(spot.radius, spot.facing);
    EXPECT_TRUE(options.whole);
    EXPECT_FALSE(patchTransferOptions(1.0f, {0, 1, 0}).whole);
    // A shell within the ball, its faces turned in, as the wall of an ear: the nearest skin faces away.
    std::vector<Vec3f> points = ball()->points();
    for (Vec3f& p : points) p = p * 0.97f;
    std::vector<ScalpMesh::Triangle> triangles = ball()->triangles();
    for (ScalpMesh::Triangle& t : triangles) std::swap(t[0], t[1]);
    const ScalpMesh in(points, triangles);
    for (const float v : projectVertexMap(std::vector<float>(ball()->pointCount(), 1.0f), 1, ScalpMapping(*ball(), in, options))) EXPECT_FLOAT_EQ(v, 1.0f);
}

// A whole head of hair: held at its top, and slid round the head by wherever it is taken hold of.
TEST(PatchPlacement, AHeadOfHairSlidesRoundTheHead) {
    const Vec3f in{0, 0, -1};
    const MeshPtr target = test::makeSphere(40, 60, 20.0f);
    GroomPlacing placing({headFile("hair", ball())}, target, "Y");
    ASSERT_TRUE(placing.fit());
    EXPECT_EQ(placing.way(), "bounds");
    expectNear(placing.spots()[0].facing, {0, 0, 0}, 0.0f);
    const float size = placing.placer().size();
    ASSERT_TRUE(placing.press(PatchPlacer::Drag::Move, 0, 0, {0, 0, 100}, in));
    EXPECT_EQ(placing.way(), "bounds");  // (a click moves nothing)
    const float up = 20.0f * std::sin(0.2f);
    ASSERT_TRUE(placing.drag(0, 9, {0, up, 100}, in));  // its front up by 0.2 radians: its top goes back
    const Vec3f top = placing.spots()[0].point;
    expectNear(top, {0, 20.0f * std::cos(0.2f), -20.0f * std::sin(0.2f)}, 0.1f);
    EXPECT_FLOAT_EQ(placing.placer().size(), size);
    EXPECT_EQ(placing.way(), "hand");
    placing.release();
    ASSERT_TRUE(placing.press(PatchPlacer::Drag::Move, 0, 0, {0, 0, 100}, in));
    ASSERT_TRUE(placing.drag(9, 0, {20.0f * std::sin(0.3f), 0, 100}, in));  // ... sideways: round the head's own axis
    expectNear(placing.spots()[0].pose.rotation * Vec3f{1, 0, 0}, {std::cos(0.3f), 0, -std::sin(0.3f)}, 0.01f);
}

TEST(PatchPlacement, OtherSidesNames) {
    EXPECT_EQ(mirroredSideName("brow_L"), "brow_R");
    EXPECT_EQ(mirroredSideName("R_brow"), "L_brow");
    EXPECT_EQ(mirroredSideName("leftBrow"), "rightBrow");
    EXPECT_EQ(mirroredSideName("browRight"), "browLeft");
    EXPECT_EQ(mirroredSideName("brow"), "brow_mirrored");
}

}  // namespace
}  // namespace groomlab
