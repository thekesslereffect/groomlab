// SPDX-License-Identifier: Apache-2.0
// Tube guides (tube.h): the shapes and the section mapping, children following a tube's width,
// aspect, twist and shape, the stored form.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>

#include "groomlab/brush.h"
#include "groomlab/curve.h"
#include "groomlab/display.h"
#include "groomlab/graph.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/look/look_cpu.h"
#include "groomlab/operator_state.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/tube.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

constexpr float kPi = 3.14159265f;

std::vector<Vec3f> straightGuide(const Vec3f& root, float length = 1.0f, int segments = 16) {
    std::vector<Vec3f> pts;
    for (int i = 0; i <= segments; ++i) pts.push_back(root + Vec3f(0.0f, length * static_cast<float>(i) / segments, 0.0f));
    return pts;
}

TubeShape shapeAt(std::size_t k) { return static_cast<TubeShape>(k); }

// ---------------------------------------------------------------------------
// Shapes

TEST(TubeShapes, OutlinesFillTheUnitDomainCounterClockwise) {
    ASSERT_EQ(tubeShapeNames().size(), 4u);
    for (std::size_t k = 0; k < 4; ++k) {
        const TubeShape shape = shapeAt(k);
        const std::vector<SectionPoint>& outline = tubeOutline(shape);
        ASSERT_GE(outline.size(), 32u) << tubeShapeName(shape);
        float lu = 9, hu = -9, lv = 9, hv = -9, area = 0;
        for (std::size_t i = 0; i < outline.size(); ++i) {
            const SectionPoint& a = outline[i];
            const SectionPoint& b = outline[(i + 1) % outline.size()];
            lu = std::min(lu, a.u), hu = std::max(hu, a.u), lv = std::min(lv, a.v), hv = std::max(hv, a.v);
            area += a.u * b.v - b.u * a.v;
        }
        EXPECT_NEAR(lu, -1.0f, 0.02f) << tubeShapeName(shape);
        EXPECT_NEAR(hu, 1.0f, 0.02f) << tubeShapeName(shape);
        EXPECT_NEAR(lv, -1.0f, 0.02f) << tubeShapeName(shape);
        EXPECT_NEAR(hv, 1.0f, 0.02f) << tubeShapeName(shape);
        EXPECT_GT(area, 0.0f) << tubeShapeName(shape) << " runs counter-clockwise";
        TubeShape parsed = TubeShape::Round;
        EXPECT_TRUE(parseTubeShape(tubeShapeName(shape), &parsed));
        EXPECT_EQ(parsed, shape);
        EXPECT_FALSE(insideTubeShape(shape, 1.2f, 0.0f));
        EXPECT_FALSE(insideTubeShape(shape, 0.0f, -1.2f));
        EXPECT_FALSE(insideTubeShape(shape, 5.0f, 5.0f));
        EXPECT_LT(tubeShapeDepth(shape, 3.0f, 0.0f), 0.0f);
    }
    TubeShape untouched = TubeShape::Blade;
    EXPECT_FALSE(parseTubeShape("square", &untouched));
    EXPECT_EQ(untouched, TubeShape::Blade);
}

TEST(TubeShapes, InsideAndDepthFollowEachShape) {
    // Round: one minus the normalized radius.
    EXPECT_NEAR(tubeShapeDepth(TubeShape::Round, 0.0f, 0.0f), 1.0f, 1e-6f);
    EXPECT_NEAR(tubeShapeDepth(TubeShape::Round, 0.6f, 0.0f), 0.4f, 1e-6f);
    EXPECT_TRUE(insideTubeShape(TubeShape::Round, 0.7f, 0.7f));
    EXPECT_FALSE(insideTubeShape(TubeShape::Round, 0.75f, 0.75f));
    // Ribbon: a rounded square, so its corners are cut but its sides reach the domain's edge.
    EXPECT_TRUE(insideTubeShape(TubeShape::Ribbon, 0.95f, 0.0f));
    EXPECT_TRUE(insideTubeShape(TubeShape::Ribbon, 0.8f, 0.8f));
    EXPECT_FALSE(insideTubeShape(TubeShape::Ribbon, 0.97f, 0.97f));
    // Teardrop: round at the bottom (against the scalp), pointed at the top (away from it).
    EXPECT_TRUE(insideTubeShape(TubeShape::Teardrop, 0.0f, 0.9f));
    EXPECT_FALSE(insideTubeShape(TubeShape::Teardrop, 0.5f, 0.85f));
    EXPECT_TRUE(insideTubeShape(TubeShape::Teardrop, 0.5f, -0.4f));
    // Blade: pointed at both ends of u.
    EXPECT_TRUE(insideTubeShape(TubeShape::Blade, 0.0f, 0.9f));
    EXPECT_TRUE(insideTubeShape(TubeShape::Blade, 0.9f, 0.0f));
    EXPECT_FALSE(insideTubeShape(TubeShape::Blade, 0.9f, 0.5f));
    // Corners (what the wire draws lines along the tube through): a blade's points and crests,
    // a ribbon's corners, a teardrop's point, none for round.
    auto corner = [](TubeShape shape, std::size_t k) { return tubeOutline(shape)[tubeOutlineCorners(shape)[k]]; };
    EXPECT_TRUE(tubeOutlineCorners(TubeShape::Round).empty());
    ASSERT_EQ(tubeOutlineCorners(TubeShape::Blade).size(), 4u);
    EXPECT_NEAR(corner(TubeShape::Blade, 0).u, 1.0f, 1e-4f);
    EXPECT_NEAR(corner(TubeShape::Blade, 1).v, 1.0f, 1e-4f);
    EXPECT_NEAR(corner(TubeShape::Blade, 2).u, -1.0f, 1e-4f);
    EXPECT_NEAR(corner(TubeShape::Blade, 3).v, -1.0f, 1e-4f);
    ASSERT_EQ(tubeOutlineCorners(TubeShape::Teardrop).size(), 1u);
    EXPECT_NEAR(corner(TubeShape::Teardrop, 0).v, 1.0f, 1e-4f);
    EXPECT_NEAR(corner(TubeShape::Teardrop, 0).u, 0.0f, 1e-4f);
    ASSERT_EQ(tubeOutlineCorners(TubeShape::Ribbon).size(), 4u);
    EXPECT_GT(corner(TubeShape::Ribbon, 0).u, 0.85f);
    EXPECT_GT(corner(TubeShape::Ribbon, 0).v, 0.85f);
    // Depth: 0 on the outline, highest inside.
    for (std::size_t k = 0; k < 4; ++k) {
        const TubeShape shape = shapeAt(k);
        for (const SectionPoint& p : tubeOutline(shape)) EXPECT_NEAR(tubeShapeDepth(shape, p.u, p.v), 0.0f, 1e-4f);
    }
}

TEST(TubeShapes, RandomPointsLieInsideAndRepeat) {
    for (std::size_t k = 0; k < 4; ++k) {
        const TubeShape shape = shapeAt(k);
        double su = 0, sv = 0;
        for (std::uint64_t seed = 0; seed < 400; ++seed) {
            const SectionPoint p = randomPointInTubeShape(shape, seed);
            EXPECT_TRUE(insideTubeShape(shape, p.u, p.v)) << tubeShapeName(shape) << " " << p.u << " " << p.v;
            const SectionPoint again = randomPointInTubeShape(shape, seed);
            EXPECT_EQ(p.u, again.u);
            EXPECT_EQ(p.v, again.v);
            su += p.u, sv += p.v;
        }
        // Symmetric across v: points spread on both sides of u = 0.
        EXPECT_NEAR(su / 400.0, 0.0, 0.12) << tubeShapeName(shape);
    }
}

// ---------------------------------------------------------------------------
// The section mapping

TEST(TubeSections, OffsetAndCoordsAreInverses) {
    const TubeSection s{0.3f, 0.25f, 0.7f};
    for (const SectionPoint p : {SectionPoint{0.5f, -0.4f}, SectionPoint{-1.0f, 1.0f}, SectionPoint{0.0f, 0.0f}}) {
        const Vec3f o = sectionOffset(s, p.u, p.v, 2.0f);
        const SectionPoint back = sectionCoords(s, o.x, o.y, 2.0f);
        EXPECT_NEAR(back.u, p.u, 1e-5f);
        EXPECT_NEAR(back.v, p.v, 1e-5f);
    }
    // Without twist: u across by the width, v up by width times aspect.
    const Vec3f o = sectionOffset({0.3f, 0.25f, 0.0f}, 1.0f, 1.0f);
    EXPECT_NEAR(o.x, 0.3f, 1e-6f);
    EXPECT_NEAR(o.y, 0.075f, 1e-6f);
    // A quarter turn: u now runs along y.
    const Vec3f q = sectionOffset({0.3f, 1.0f, kPi / 2}, 1.0f, 0.0f);
    EXPECT_NEAR(q.x, 0.0f, 1e-6f);
    EXPECT_NEAR(q.y, 0.3f, 1e-6f);
}

TEST(TubeSections, ProfileListsSampleEvenlyAndClampTheAspect) {
    TubeProfile t;
    EXPECT_FALSE(t.shaped());
    t.width = {0.2f, 0.1f};
    t.aspect = {1.0f, 0.0f};
    t.twist = {0.0f, 1.0f, 3.0f};
    EXPECT_TRUE(t.shaped());
    EXPECT_NEAR(t.widthAt(0.5f), 0.15f, 1e-6f);
    EXPECT_NEAR(t.aspectAt(1.0f), kMinTubeAspect, 1e-7f);
    // Along a smooth curve through the values (a monotone cubic: through each, between its
    // neighbours, no kink at one): what follows a tube bends smoothly through its sections.
    EXPECT_NEAR(t.twistAt(0.5f), 1.0f, 1e-6f);
    EXPECT_NEAR(t.twistAt(0.75f), 1.9375f, 1e-5f);
    EXPECT_GT(t.twistAt(0.75f), 1.0f);
    EXPECT_LT(t.twistAt(0.75f), 3.0f);
    const float h = 1e-3f;
    const float before = (t.twistAt(0.5f) - t.twistAt(0.5f - h)) / h, after = (t.twistAt(0.5f + h) - t.twistAt(0.5f)) / h;
    EXPECT_NEAR(before, after, 0.05f * std::abs(after)) << "no kink at a value";
    EXPECT_NEAR(t.twistAt(2.0f), 3.0f, 1e-6f);  // clamped to the tip
    TubeProfile ribbon;
    ribbon.shape = TubeShape::Ribbon;
    EXPECT_TRUE(ribbon.shaped());
}

TEST(TubeSections, SpinePlacesPointsThroughTheSections) {
    const std::vector<Vec3f> pts = straightGuide({0, 0, 0}, 2.0f);
    TubeProfile tube;
    tube.width = {0.2f, 0.1f};
    tube.aspect = {0.5f};
    tube.twist = {0.0f, kPi / 2};
    const TubeSpine spine(pts.data(), pts.size(), {1, 0, 0}, tube, 2.0f);  // shown twice the size
    ASSERT_EQ(spine.samples(), pts.size());
    // Root: u along the frame's normal (x), v along its binormal (tangent y cross normal x: -z).
    const Vec3f u0 = spine.at(0.0f, 1.0f, 0.0f), v0 = spine.at(0.0f, 0.0f, 1.0f);
    EXPECT_NEAR(u0.x, 0.4f, 1e-5f);
    EXPECT_NEAR((v0 - pts[0]).length(), 0.2f, 1e-5f);  // width 0.4 shown, aspect 0.5
    EXPECT_NEAR(std::abs(v0.z), 0.2f, 1e-5f);
    // Tip: a quarter turn, half as wide; u now along the binormal.
    const Vec3f u1 = spine.at(1.0f, 1.0f, 0.0f) - pts.back();
    EXPECT_NEAR(u1.x, 0.0f, 1e-5f);
    EXPECT_NEAR(std::abs(u1.z), 0.2f, 1e-5f);
    // Between samples: linear.
    const Vec3f mid = spine.at(0.5f, 0.0f, 0.0f);
    EXPECT_NEAR(mid.y, 1.0f, 1e-5f);
    // Back to section coordinates at the root, and how far along.
    float along = 0.0f;
    const SectionPoint back = spine.rootCoords(spine.at(0.0f, 0.3f, -0.6f) + Vec3f(0, 0.05f, 0), &along);
    EXPECT_NEAR(back.u, 0.3f, 1e-5f);
    EXPECT_NEAR(back.v, -0.6f, 1e-5f);
    EXPECT_NEAR(along, 0.05f, 1e-6f);
}

TEST(TubeSections, JsonScalesTheWidthsAsAWhole) {
    TubeProfile tube;
    tube.width = {0.2f, 0.1f};
    tube.aspect = {0.5f};
    const TubeProfile scaled = editedTube(tube, R"({"scaleWidth": 1.5})");
    EXPECT_NEAR(scaled.width[0], 0.3f, 1e-6f);
    EXPECT_NEAR(scaled.width[1], 0.15f, 1e-6f);  // the taper kept
    EXPECT_EQ(scaled.aspect, tube.aspect);
    EXPECT_THROW(editedTube(tube, R"({"scaleWidth": -1})"), std::invalid_argument);
}

TEST(TubeSections, JsonFitsTheWidestSectionToAWidth) {
    // The Tube tool's Fill (issue #135): each tube scaled to the width at its widest, taper kept.
    TubeProfile tube;
    tube.width = {0.2f, 0.1f};
    const TubeProfile fitted = editedTube(tube, R"({"fitWidth": 0.5})");
    EXPECT_NEAR(fitted.width[0], 0.5f, 1e-6f);
    EXPECT_NEAR(fitted.width[1], 0.25f, 1e-6f);
    EXPECT_NEAR(editedTube(tube, R"({"fitWidth": 0.5})", 2.0f).width[0], 0.25f, 1e-6f);  // shown over stored
    EXPECT_THROW(editedTube(tube, R"({"fitWidth": -1})"), std::invalid_argument);
    // Fill's edit, every host's: one channel each.
    EXPECT_NEAR(editedTube(tube, tubeFillEdit("width", 0.5f)).width[0], 0.5f, 1e-6f);
    const TubeProfile flat = editedTube(tube, tubeFillEdit("flatness", 0.75f));
    ASSERT_FALSE(flat.aspect.empty());
    EXPECT_NEAR(flat.aspect[0], tubeAspectOfFlatness(0.75f), 1e-6f);
    EXPECT_EQ(flat.width, tube.width);
    EXPECT_NEAR(editedTube(tube, tubeFillEdit("twist", 0.3f)).twist.at(0), 0.3f, 1e-6f);
    EXPECT_THROW(tubeFillEdit("shape", 1.0f), std::invalid_argument);
    EXPECT_THROW(tubeFillEdit("width", -1.0f), std::invalid_argument);
}

TEST(TubeSections, JsonEditsAndRoundTrips) {
    TubeProfile base;
    TubeProfile t = editedTube(base, R"({"width": 0.4, "aspect": [1, 0.2], "shape": "blade"})", 2.0f);
    EXPECT_EQ(t.shape, TubeShape::Blade);
    ASSERT_EQ(t.width.size(), 1u);
    EXPECT_NEAR(t.width[0], 0.2f, 1e-7f);  // divided by the size shown
    EXPECT_EQ(t.aspect, (std::vector<float>{1.0f, 0.2f}));
    EXPECT_EQ(t.twist, base.twist);  // left alone
    t = editedTube(t, R"({"twist": [0, 1], "samples": 3})");
    EXPECT_EQ(t.width.size(), 3u);
    EXPECT_EQ(t.aspect, (std::vector<float>{1.0f, 0.6f, 0.2f}));
    EXPECT_NEAR(t.twist[1], 0.5f, 1e-6f);
    const TubeProfile again = editedTube(TubeProfile{}, tubeToJson(t));
    EXPECT_EQ(again, t);
    for (const char* bad : {R"({"shape": "square"})", R"({"width": -1})", R"({"width": []})", R"({"aspect": 0})",
                            R"({"samples": 1})", R"([1])", "{"}) {
        EXPECT_THROW(editedTube(base, bad), std::invalid_argument) << bad;
    }
}

// ---------------------------------------------------------------------------
// Children follow the tube

// A primary guide standing straight up out of the plane, with `tube`, and its children.
struct TubeHierarchy {
    std::shared_ptr<const ScalpMesh> scalp = test::makePlane(8);
    GuideHierarchy h;
    GroupId primary = kNoGroup, children = kNoGroup;
    GuideId parent = kNoGuide;

    explicit TubeHierarchy(const TubeProfile& tube, ChildGenerationParams params = {}) {
        primary = h.addGroup("primary");
        parent = h.addGuide(primary, straightGuide({0.5f, 0, 0.5f}), tube);
        h.evaluate(scalp.get());
        params.count = 40;
        children = h.generateChildren(primary, "children", params);
        h.evaluate(scalp.get());
    }
    // A child's point i in the parent's frame there (x along its normal, y along its binormal).
    Vec3f local(const HierarchyGuide& child, std::size_t i) const {
        const HierarchyGuide& p = *h.guide(parent);
        return p.frames()[i].toLocal(child.points[i] - p.points[i]);
    }
};

TEST(TubeChildren, FollowTheTubesAspectAndTwist) {
    TubeProfile tube;
    tube.width = {0.2f};
    tube.aspect = {0.2f};
    tube.twist = {0.0f, kPi / 2};
    ChildGenerationParams params;
    params.jitter = 0.0f;
    TubeHierarchy t(tube, params);
    float rootX = 0, rootY = 0, tipX = 0, tipY = 0;
    for (const GuideId id : t.h.guidesInGroup(t.children)) {
        const HierarchyGuide& c = *t.h.guide(id);
        EXPECT_EQ(c.tube.aspect, tube.aspect);  // the parent's tube, narrower
        EXPECT_NEAR(c.tube.widthAt(0.0f), 0.2f * params.childTubeScale, 1e-6f);
        const Vec3f root = t.local(c, 0);  // (the root section lies in the scalp's plane: no snap)
        rootX = std::max(rootX, std::abs(root.x));
        rootY = std::max(rootY, std::abs(root.y));
        const Vec3f tip = t.local(c, c.points.size() - 1);
        tipX = std::max(tipX, std::abs(tip.x));
        tipY = std::max(tipY, std::abs(tip.y));
    }
    // Low on the guide the bundle is flat across y (aspect 0.2); at the tip, a quarter turn
    // later, flat across x.
    EXPECT_GT(rootX, 0.1f);
    EXPECT_LT(rootY, 0.2f * 0.2f * params.rootSpread + 1e-4f);
    EXPECT_LT(tipX, 0.041f);
    EXPECT_GT(tipY, 0.15f);
    // Reshaping the parent's tube moves the children with it.
    const HierarchyGuide child = *t.h.guide(t.h.guidesInGroup(t.children).front());
    TubeProfile wider = tube;
    wider.width = {0.4f};
    t.h.setTube(t.parent, wider);
    t.h.evaluate(t.scalp.get());
    const Vec3f before = t.local(child, 16), after = t.local(*t.h.guide(child.id), 16);
    EXPECT_NEAR(after.x, before.x * 2.0f, 1e-4f);
    EXPECT_NEAR(after.y, before.y * 2.0f, 1e-4f);
}

TEST(TubeChildren, AreMadeInsideTheShape) {
    for (const TubeShape shape : {TubeShape::Ribbon, TubeShape::Teardrop, TubeShape::Blade}) {
        TubeProfile tube;
        tube.shape = shape;
        tube.width = {0.2f};
        ChildGenerationParams params;
        params.rootSpread = 1.0f;
        params.tipSpread = 1.0f;
        params.jitter = 0.0f;
        TubeHierarchy t(tube, params);
        for (const GuideId id : t.h.guidesInGroup(t.children)) {
            const HierarchyGuide& c = *t.h.guide(id);
            EXPECT_EQ(c.tube.shape, shape);
            for (const Vec3f& o : c.offsets) EXPECT_TRUE(insideTubeShape(shape, o.x, o.y)) << tubeShapeName(shape);
            // A shaped tube's children start their frames from the parent's root.
            const Frame parentRoot = t.h.guide(t.parent)->frames().front();
            EXPECT_NEAR(c.frameUp.dot(parentRoot.normal), 1.0f, 1e-4f);
        }
    }
}

TEST(TubeChildren, SectionsSurviveSavingAndLoading) {
    TubeProfile tube;
    tube.shape = TubeShape::Teardrop;
    tube.width = {0.2f, 0.15f, 0.05f};
    tube.aspect = {0.5f};
    tube.twist = {0.0f, 1.0f};
    TubeHierarchy t(tube);
    const GuideHierarchy loaded = GuideHierarchy::fromJson(t.h.toJson());
    EXPECT_EQ(loaded.guide(t.parent)->tube, tube);
    EXPECT_EQ(loaded.toJson(), t.h.toJson());
    // A tube saved before sections (its old radius) loads with the default tube.
    const std::string old = R"({"version": 1, "groups": [{"id": 1, "name": "primary", "parent": 0}],
        "guides": [{"id": 5, "group": 1, "root": [-1, 0, 0], "frameUp": [1, 0, 0],
                    "tube": {"radius": [0.4, 0.2], "twist": 0.0}, "points": [0, 0, 0, 0, 1, 0]}]})";
    const GuideHierarchy before = GuideHierarchy::fromJson(old);
    EXPECT_EQ(before.guide(5)->tube, TubeProfile{});
    // A shape neither built in nor in the groom's library (a missing library shape) loads round,
    // with a warning.
    const GuideHierarchy missing = GuideHierarchy::fromJson(R"({"guides": [{"id": 5, "group": 1, "root": [-1, 0, 0], "frameUp": [1, 0, 0],
        "tube": {"shape": "star"}, "points": [0, 0, 0, 0, 1, 0]}]})");
    EXPECT_TRUE(missing.guide(5)->tube.roundShape());
    ASSERT_EQ(missing.loadWarnings().size(), 1u);
    EXPECT_NE(missing.loadWarnings()[0].find("'star'"), std::string::npos);
}

TEST(TubeDisplay, WireRingsSitAtEveryGuidePoint) {
    // The Shape brush's view of a tube: an outline at each guide point (where the sections it
    // paints sit) and lines along the tube.
    TubeProfile tube;
    tube.shape = TubeShape::Ribbon;
    tube.width = {0.2f, 0.1f};
    tube.aspect = {0.5f};
    TubeHierarchy t(tube);
    const HierarchyGuide& g = *t.h.guide(t.parent);
    ASSERT_EQ(g.points.size(), 17u);
    std::vector<Vec3f> wire;
    appendTubeWire(wire, g, 1.0f, 8);
    EXPECT_EQ(wire.size(), 2u * (17u * 32u + 8u * 16u));
    float rootReach = 0.0f;
    for (std::size_t k = 0; k < 2 * 32; ++k) {  // the root's ring: in the root's plane, as wide as the root section
        EXPECT_NEAR(wire[k].y, g.points[0].y, 1e-5f);
        rootReach = std::max(rootReach, (wire[k] - g.points[0]).length());
    }
    EXPECT_GE(rootReach, 0.2f - 1e-4f);  // past the half-width only at the corners, by the half-height at most
    EXPECT_LE(rootReach, 0.2f * std::sqrt(1.25f));
    std::vector<Vec3f> sparse;
    appendTubeWire(sparse, g, 2.0f, 4, 4);  // every fourth point's ring (the tip's too), twice as wide
    EXPECT_EQ(sparse.size(), 2u * (5u * 32u + 4u * 16u));
    float sparseReach = 0.0f;
    for (std::size_t k = 0; k < 2 * 32; ++k) sparseReach = std::max(sparseReach, (sparse[k] - g.points[0]).length());
    EXPECT_NEAR(sparseReach, 2.0f * rootReach, 1e-4f);
}

// The wire's lines along a tube go through its shape's corners first (a blade's points and crests,
// so its silhouette reads), then fill in evenly; its rings keep the corners.
TEST(TubeDisplay, WireLinesRunAlongTheCorners) {
    TubeProfile tube;
    tube.shape = TubeShape::Blade;
    tube.width = {0.2f};
    TubeHierarchy t(tube);
    const HierarchyGuide& g = *t.h.guide(t.parent);
    const std::size_t n = g.points.size();
    std::vector<Vec3f> wire;
    appendTubeWire(wire, g, 1.0f, 8);
    const std::size_t rings = 2 * n * 32;
    ASSERT_EQ(wire.size(), rings + 2 * 8 * (n - 1));
    const TubeSpine spine(g.points.data(), n, g.frameUp, g.tube);
    // The first four lines start at the blade's two points and two crests.
    for (std::size_t k = 0; k < 4; ++k) {
        const SectionPoint c = tubeOutline(TubeShape::Blade)[tubeOutlineCorners(TubeShape::Blade)[k]];
        const Vec3f start = wire[rings + 2 * k * (n - 1)];
        EXPECT_NEAR((start - spine.atSample(0, c.u, c.v)).length(), 0.0f, 1e-5f) << k;
    }
    // The root's ring reaches the blade's points: as wide as the section.
    float reach = 0.0f;
    for (std::size_t k = 0; k < 2 * 32; ++k) reach = std::max(reach, (wire[k] - g.points[0]).length());
    EXPECT_NEAR(reach, 0.2f, 1e-4f);
}

// Smoothing a tube's lists along the guide (the Shape brush's Shift, the Smooth button), blending
// tubes (a new guide's from its neighbours') and the JSON edit's "smooth".
TEST(TubeSections, SmoothAndBlend) {
    TubeProfile tube;
    tube.width = {0.1f, 0.3f, 0.1f, 0.3f, 0.1f};
    tube.twist = {0.0f, 2.0f};
    const TubeProfile smooth = smoothedTube(tube, kTubeWidthList, 9, 3);
    ASSERT_EQ(smooth.width.size(), 9u);
    EXPECT_FLOAT_EQ(smooth.width.front(), 0.1f);  // the root's and tip's kept
    EXPECT_FLOAT_EQ(smooth.width.back(), 0.1f);
    float spread = 0.0f;
    for (std::size_t i = 1; i + 1 < 9; ++i) spread = std::max(spread, std::abs(smooth.width[i] - smooth.width[i - 1]));
    EXPECT_LT(spread, 0.08f);  // was 0.1 a step
    EXPECT_EQ(smooth.twist, tube.twist);  // not asked for
    // Weighted: only where the weights let it.
    std::vector<float> weights(9, 0.0f);
    weights[4] = 1.0f;
    const TubeProfile local = smoothedTube(tube, kTubeAllLists, 9, 1, 1.0f, &weights);
    EXPECT_FLOAT_EQ(local.width[2], tube.widthAt(0.25f));
    EXPECT_NE(local.width[4], tube.widthAt(0.5f));
    // Blended: the first's shape, each list the weighted mean, said in as few values as it takes.
    TubeProfile a, b;
    a.shape = TubeShape::Teardrop;
    a.width = {0.2f, 0.1f};
    b.width = {0.4f};
    b.aspect = {0.5f};
    const TubeProfile mix = blendedTube({&a, &b}, {3.0f, 1.0f}, 12);
    EXPECT_EQ(mix.shape, TubeShape::Teardrop);
    ASSERT_EQ(mix.width.size(), 2u);
    EXPECT_NEAR(mix.width[0], 0.25f, 1e-5f);
    EXPECT_NEAR(mix.width[1], 0.175f, 1e-5f);
    ASSERT_EQ(mix.aspect.size(), 1u);
    EXPECT_NEAR(mix.aspect[0], 0.875f, 1e-5f);
    EXPECT_EQ(blendedTube({}, {}, 4), TubeProfile{});
    // The JSON edit: "smooth" at the guide's point count.
    const TubeProfile edited = editedTube(tube, R"({"smooth": "width", "passes": 2})", 1.0f, 9);
    EXPECT_EQ(edited.width.size(), 9u);
    EXPECT_THROW(editedTube(tube, R"({"smooth": "radius"})"), std::invalid_argument);
}

// What the Shape brush's wire shows: the guides it can shape, not hidden groups' nor frozen ones.
TEST(TubeDisplay, ActiveGuidesLeaveOutHiddenAndFrozen) {
    GuideHierarchy h;
    const GroupId shown = h.addGroup("shown"), hidden = h.addGroup("hidden");
    const GuideId a = h.addGuide(shown, straightGuide({0.2f, 0, 0.2f}));
    const GuideId frozen = h.addGuide(shown, straightGuide({0.4f, 0, 0.2f}));
    h.addGuide(hidden, straightGuide({0.6f, 0, 0.2f}));
    h.setAttribute(frozen, "freeze", 1.0f);
    const std::vector<const HierarchyGuide*> active = activeTubeGuides(h, "hidden");
    ASSERT_EQ(active.size(), 1u);
    EXPECT_EQ(active[0]->id, a);
    EXPECT_EQ(activeTubeGuides(h, "").size(), 2u);
}

TEST(TubeChildren, FlattenedGuidesCarryTheirTubes) {
    TubeProfile tube;
    tube.shape = TubeShape::Ribbon;
    tube.width = {0.2f};
    TubeHierarchy t(tube);
    t.h.setScale(2.0f);
    t.h.evaluate(t.scalp.get());
    const GuideSet primaries = t.h.flatten(0);
    ASSERT_EQ(primaries.size(), 1u);
    EXPECT_TRUE(primaries.guides()[0].hasTube);
    EXPECT_EQ(primaries.guides()[0].tube.shape, TubeShape::Ribbon);
    EXPECT_NEAR(primaries.guides()[0].tube.width[0], 0.4f, 1e-6f);  // at the size shown
    // A tube's change changes the set's hash (Interpolate's key).
    const std::uint64_t h0 = primaries.contentHash();
    TubeProfile flatter = tube;
    flatter.aspect = {0.3f};
    t.h.setTube(t.parent, flatter);
    EXPECT_NE(t.h.flatten(0).contentHash(), h0);
}

// ---------------------------------------------------------------------------
// Interpolate's fillTubes and Clump's followTubes

// Strands on the unit plane (normal +y) and two guides: one standing straight up at the middle,
// 1 long, carrying a tube (a ribbon, flat, a quarter turn root to tip, tapering), and a plain one
// off to the side (no tube).
struct TubeGraph {
    Graph g;
    ExternalInputs ext;
    NodeId scatter = 0, interp = 0, clump = 0, resample = 0;
    TubeProfile tube;
    static constexpr float kLength = 1.0f;

    explicit TubeGraph(double density = 6000.0) {
        tube.shape = TubeShape::Ribbon;
        tube.width = {0.15f, 0.08f};
        tube.aspect = {0.25f};
        tube.twist = {0.0f, kPi / 2};
        ext.set("scalp", test::makePlane(8), 1);
        setGuides(tube);
        const NodeId scalp = g.addNode(op::kScalp);
        scatter = g.addNode(op::kScatter);
        g.node(scatter).params().set("density", density);
        g.connect(scalp, scatter, 0);
        resample = g.addNode(op::kResample);  // unconnected: the strands' segments
        g.node(resample).params().set("segments", std::int64_t{15});
        const NodeId guides = g.addNode(op::kGuides);
        interp = g.addNode(op::kInterpolate);
        g.connect(scatter, interp, 0);
        g.connect(guides, interp, 1);
        g.node(interp).params().set("fillTubes", true);
        clump = g.addNode(op::kClump);
        g.connect(interp, clump, 0);
        g.node(clump).params().set("clumpBy", std::string("size"));
        g.node(clump).params().set("size", 0.06);
        g.node(clump).params().set("strength", 1.0);
    }
    void setGuides(const TubeProfile& t, bool withTube = true, std::uint64_t version = 7) {
        auto set = std::make_shared<GuideSet>();
        Guide& a = set->add(1, straightGuide({0.5f, 0, 0.5f}, kLength));
        a.hasTube = withTube;
        a.tube = t;
        a.frameUp = {1, 0, 0};
        set->add(2, straightGuide({0.12f, 0, 0.12f}, 0.6f));
        ext.set("guides", GuidesPtr(set), version);
    }
    StrandsPtr eval(NodeId id) {
        EvalContext ctx;
        ctx.externals = &ext;
        return g.evaluateStrands(id, ctx);
    }
    // Point p of a strand in the tube's section coordinates at t (the guide stands straight up:
    // its frame's normal is x, its binormal -z).
    SectionPoint sectionOf(const Vec3f& p, float t) const {
        return sectionCoords(tube.sectionAt(t), p.x - 0.5f, -(p.z - 0.5f));
    }
};

TEST(FillTubes, ACurlOnTheGuidesCoilsTheirTubes) {
    // Tonic's ringlets: a Curl on the guides (between the Guides node and the Interpolate) curls
    // each guide's spine, and the guides keep their tubes (and the other levels' tubes take the same
    // Curl), so fillTubes fills the coiled tubes: every strand in a thin tube coils with its guide.
    TubeGraph f(3000.0);
    TubeProfile thin;
    thin.width = {0.03f};
    auto set = std::make_shared<GuideSet>();
    Guide& parent = set->add(1, straightGuide({0.5f, 0, 0.5f}, 1.0f));
    parent.hasTube = true;
    parent.tube = thin;
    parent.tube.width = {0.12f};
    set->add(2, straightGuide({0.12f, 0, 0.12f}, 0.6f));
    std::vector<Guide> levels(1);  // a tube of the level below, inside the parent's
    levels[0].id = 3;
    levels[0].points = straightGuide({0.5f, 0, 0.5f}, 1.0f);
    levels[0].hasTube = true;
    levels[0].tube = thin;
    levels[0].depth = 1;
    levels[0].baseId = 1;
    set->setLevelTubes(std::make_shared<const std::vector<Guide>>(levels));
    f.ext.set("guides", GuidesPtr(set), 11);
    NodeId guides = 0;
    ASSERT_TRUE(f.g.inputSource(f.interp, 1, &guides));
    const NodeId curl = f.g.addNode(op::kCurl);
    f.g.node(curl).params().set("frequency", 2.0);
    f.g.node(curl).params().set("radius", 0.15);
    f.g.node(curl).params().set("profile", Ramp::constant(1.0f));
    f.g.node(curl).params().set("keepLength", false);  // (a curl this wide for its turns needs more hair)
    f.g.connect(guides, curl, 0);
    f.g.connect(curl, f.interp, 1);

    EvalContext ctx;
    ctx.externals = &f.ext;
    const GuidesPtr curled = valueAs<GuidesPtr>(f.g.evaluate(curl, ctx));
    ASSERT_TRUE(curled);
    ASSERT_EQ(curled->size(), 2u);
    EXPECT_TRUE(curled->guides()[0].hasTube) << "the guide keeps its tube";
    EXPECT_TRUE(curled->guides()[0].tube == set->guides()[0].tube);
    EXPECT_FALSE(curled->guides()[1].hasTube);
    ASSERT_TRUE(curled->levelTubes());
    ASSERT_EQ(curled->levelTubes()->size(), 1u) << "the levels' tubes stay the levels'";
    const Guide& child = curled->levelTubes()->front();
    EXPECT_TRUE(child.hasTube);
    EXPECT_EQ(child.depth, 1);
    EXPECT_EQ(child.baseId, 1u);
    float offAxis = 0.0f;
    for (const Vec3f& p : child.points) offAxis = std::max(offAxis, std::hypot(p.x - 0.5f, p.z - 0.5f));
    EXPECT_GT(offAxis, 0.1f) << "the levels' tubes curled too";

    // Every strand of the child's tube rides it, coiled: at each point within the tube's width of
    // the curled guide at the same share of its length (the root's join left out).
    const StrandsPtr out = f.eval(f.interp);
    const std::vector<float>* ids = out->strandChannel("tubeId");
    ASSERT_TRUE(ids);
    const std::vector<Vec3f> spine = resampleByArcLength(child.points.data(), child.points.size(), 201);
    std::size_t inChild = 0;
    float farthest = 0.0f, widest = 0.0f;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        if ((*ids)[s] < 0.0f) continue;
        const Vec3f* p = out->strandPoints(s);
        const std::size_t n = out->strandPointCount(s);
        if (std::hypot(p[0].x - 0.5f, p[0].z - 0.5f) > 0.025f) continue;  // (rooted well inside the child's tube)
        ++inChild;
        for (std::size_t j = 0; j < n; ++j) {
            const float t = static_cast<float>(j) / static_cast<float>(n - 1);
            widest = std::max(widest, std::hypot(p[j].x - 0.5f, p[j].z - 0.5f));
            if (t < 0.25f) continue;
            farthest = std::max(farthest, (p[j] - pointAlong(spine.data(), spine.size(), t)).length());
        }
    }
    EXPECT_GT(inChild, 3u);
    EXPECT_LT(farthest, 0.03f + 0.015f) << "inside the coiled tube";
    EXPECT_GT(widest, 0.1f) << "coiled with it, not straight up";
}

TEST(FillTubes, StrandsRideTheirTubeToTheTip) {
    TubeGraph f;
    const StrandsPtr out = f.eval(f.interp);
    const std::vector<float>* ids = out->strandChannel("tubeId");
    const std::vector<float>* us = out->strandChannel("tubeU");
    const std::vector<float>* vs = out->strandChannel("tubeV");
    ASSERT_TRUE(ids && us && vs);
    std::size_t inTube = 0;
    float rootX = 0, rootZ = 0, tipX = 0, tipZ = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        if ((*ids)[s] < 0.0f) continue;
        ++inTube;
        const float u = (*us)[s], v = (*vs)[s];
        EXPECT_TRUE(insideTubeShape(TubeShape::Ribbon, u, v));
        const Vec3f* p = out->strandPoints(s);
        const std::size_t n = out->strandPointCount(s);
        for (std::size_t j = 0; j < n; ++j) {
            const float t = static_cast<float>(j) / static_cast<float>(n - 1);
            EXPECT_NEAR(p[j].y, t * TubeGraph::kLength, 2e-3f);  // as long as the guide, evenly along it
            const SectionPoint at = f.sectionOf(p[j], t);         // the same place in every section
            EXPECT_NEAR(at.u, u, 2e-3f) << s << " " << j;
            EXPECT_NEAR(at.v, v, 2e-3f) << s << " " << j;
        }
        rootX = std::max(rootX, std::abs(p[0].x - 0.5f)), rootZ = std::max(rootZ, std::abs(p[0].z - 0.5f));
        tipX = std::max(tipX, std::abs(p[n - 1].x - 0.5f)), tipZ = std::max(tipZ, std::abs(p[n - 1].z - 0.5f));
    }
    EXPECT_GT(inTube, 100u);  // about the ribbon's area (3.9 w^2 aspect) times the density
    // A flat bundle across x at the root (aspect 0.25), across z at the tip (a quarter turn), and narrower.
    EXPECT_NEAR(rootX, 0.15f, 0.01f);
    EXPECT_LT(rootZ, 0.15f * 0.25f + 1e-3f);
    EXPECT_LT(tipX, 0.08f * 0.25f + 1e-3f);
    EXPECT_NEAR(tipZ, 0.08f, 0.01f);
}

TEST(FillTubes, RidingTheTubesRunsAlikeTwice) {
    // Interpolate filling tubes (look.slang rideTubeAt) in two graphs of its own, bit for bit:
    // riders, strands in a soft edge, the rest blending; keeping clearance and not, with a radius's
    // fall-off.
    for (const bool keep : {true, false}) {
        TubeGraph f;
        f.g.node(f.interp).params().set("tubeBlend", 0.5);
        f.g.node(f.interp).params().set("keepClearance", keep);
        f.g.node(f.interp).params().set("limitDistance", 0.5);
        const StrandsPtr engine = f.eval(f.interp);
        TubeGraph g;  // (a graph of its own: evaluated afresh)
        g.g.node(g.interp).params().set("tubeBlend", 0.5);
        g.g.node(g.interp).params().set("keepClearance", keep);
        g.g.node(g.interp).params().set("limitDistance", 0.5);
        const StrandsPtr cpp = g.eval(g.interp);
        ASSERT_EQ(engine->pointCount(), cpp->pointCount());
        std::size_t riders = 0;
        const std::vector<float>& ids = *cpp->strandChannel("tubeId");
        for (std::size_t s = 0; s < cpp->strandCount(); ++s) riders += ids[s] >= 0.0f ? 1 : 0;
        for (std::size_t s = 0; s < cpp->strandCount(); ++s) {
            ASSERT_EQ(std::memcmp(engine->strandPoints(s), cpp->strandPoints(s), cpp->strandPointCount(s) * sizeof(Vec3f)), 0)
                << "strand " << s << (keep ? " keeping clearance" : "");
        }
        EXPECT_EQ(engine->contentHash(), cpp->contentHash()) << keep;
        EXPECT_GT(riders, 100u);
    }
}

TEST(FillTubes, LayersAndLengthRunAlikeTwice) {
    // Interpolate in two graphs of its own, bit for bit: guides' painted layers read along the
    // strands' final points, and take length; tubes filled and not (and take length with tubes:
    // riders scaled to their guides' length).
    auto run = [](bool tubes, bool length, std::int64_t segments) {
        TubeGraph f;
        f.g.node(f.resample).params().set("segments", segments);
        auto set = std::make_shared<GuideSet>();
        Guide& a = set->add(1, straightGuide({0.5f, 0, 0.5f}, TubeGraph::kLength));
        a.hasTube = true;
        a.tube = f.tube;
        a.frameUp = {1, 0, 0};
        set->add(2, straightGuide({0.12f, 0, 0.12f}, 0.6f));
        for (Guide& g : set->guides()) {
            std::vector<float> layer(g.points.size());
            for (std::size_t i = 0; i < layer.size(); ++i) layer[i] = 0.1f * static_cast<float>(i) + static_cast<float>(g.id);
            g.pointAttributes["paint"] = layer;
        }
        f.ext.set("guides", GuidesPtr(set), 9);
        f.g.node(f.interp).params().set("fillTubes", tubes);
        f.g.node(f.interp).params().set("tubeBlend", 0.5);
        if (length) f.g.node(f.interp).params().set("take", std::string("length"));
        return f.eval(f.interp);
    };
    // (99: more samples than the GPU's 64; 600: more than the CPU engine holds, streamed.)
    for (const std::int64_t segments : {std::int64_t{15}, std::int64_t{99}, std::int64_t{600}}) {
    for (const bool tubes : {false, true}) {
        for (const bool length : {false, true}) {
            const StrandsPtr on = run(tubes, length, segments), off = run(tubes, length, segments);
            ASSERT_EQ(on->pointCount(), off->pointCount());
            EXPECT_EQ(std::memcmp(on->positions().data(), off->positions().data(), on->pointCount() * sizeof(Vec3f)), 0)
                << tubes << length;
            const std::vector<float>* a = on->pointChannel("paint");
            const std::vector<float>* b = off->pointChannel("paint");
            ASSERT_TRUE(a && b);
            EXPECT_EQ(std::memcmp(a->data(), b->data(), a->size() * sizeof(float)), 0) << tubes << length;
            EXPECT_EQ(on->contentHash(), off->contentHash()) << tubes << length << segments;
        }
    }
    }
}

TEST(FillTubes, ClumpingInsideTubesRunsAlikeTwice) {
    // A Clump following the tubes (each tube's centers its own) in two graphs of its own, bit for bit.
    auto run = [] {
        TubeGraph f;
        f.g.node(f.clump).params().set("strength", ParamValue(MapRef{MapRef::Source::Expression, "1 - 0.4 * rand"}));
        return f.eval(f.clump);
    };
    const StrandsPtr on = run(), off = run();
    ASSERT_EQ(on->pointCount(), off->pointCount());
    EXPECT_EQ(std::memcmp(on->positions().data(), off->positions().data(), on->pointCount() * sizeof(Vec3f)), 0);
    EXPECT_EQ(on->contentHash(), off->contentHash());
}

TEST(FillTubes, LeavesStrandsOutsideTubesAsTheyWere) {
    TubeGraph f;
    f.g.node(f.interp).params().set("tubeBlend", 0.0);  // a hard edge: every strand outside as it was
    const StrandsPtr filled = f.eval(f.interp);
    f.g.node(f.interp).params().set("fillTubes", false);
    const StrandsPtr plain = f.eval(f.interp);
    EXPECT_EQ(plain->strandChannel("tubeId"), nullptr);
    const std::vector<float>& ids = *filled->strandChannel("tubeId");
    std::size_t outside = 0;
    for (std::size_t s = 0; s < plain->strandCount(); ++s) {
        if (ids[s] >= 0.0f) continue;
        ++outside;
        const std::size_t n = plain->strandPointCount(s);
        EXPECT_EQ(std::memcmp(plain->strandPoints(s), filled->strandPoints(s), n * sizeof(Vec3f)), 0) << s;
        EXPECT_EQ((*filled->strandChannel("tubeU"))[s], 0.0f);
    }
    EXPECT_GT(outside, 1000u);
    // Off, a guide's tube changes nothing: the same strands as guides without tubes, to the bit.
    f.setGuides(f.tube, false, 8);
    const StrandsPtr untubed = f.eval(f.interp);
    ASSERT_EQ(untubed->pointCount(), plain->pointCount());
    EXPECT_EQ(std::memcmp(untubed->positions().data(), plain->positions().data(), plain->pointCount() * sizeof(Vec3f)), 0);
    // On, guides without tubes fill nothing.
    f.g.node(f.interp).params().set("fillTubes", true);
    const StrandsPtr none = f.eval(f.interp);
    for (const float id : *none->strandChannel("tubeId")) EXPECT_EQ(id, -1.0f);
    EXPECT_EQ(std::memcmp(none->positions().data(), plain->positions().data(), plain->pointCount() * sizeof(Vec3f)), 0);
}

// tubeBlend: strands rooted just outside a tube's outline lean toward riding it, all of the way at
// the outline (no jump between the strands inside and those just outside), none at the band's
// edge; strands past the band are exactly what fillTubes off makes.
TEST(FillTubes, TubeBlendSoftensTheEdge) {
    TubeGraph f;
    f.g.node(f.interp).params().set("fillTubes", false);
    const StrandsPtr plain = f.eval(f.interp);
    f.g.node(f.interp).params().set("fillTubes", true);
    const double blend = 0.25;
    f.g.node(f.interp).params().set("tubeBlend", blend);
    const StrandsPtr soft = f.eval(f.interp);
    f.g.node(f.interp).params().set("tubeBlend", 0.0);
    const StrandsPtr hard = f.eval(f.interp);
    const float aspect = f.tube.aspectAt(0.0f);
    // How far a strand's tip lies from where riding the tube at its root's section coordinates
    // puts it, in the tip section's coordinates.
    auto offRide = [&](const StrandSet& out, std::size_t s) {
        const Vec3f* p = out.strandPoints(s);
        const SectionPoint root = f.sectionOf(p[0], 0.0f), tip = f.sectionOf(p[out.strandPointCount(s) - 1], 1.0f);
        return std::hypot(tip.u - root.u, tip.v - root.v);
    };
    std::size_t nearOutline = 0, nearEdge = 0, beyond = 0;
    float softJump = 0.0f, hardJump = 0.0f;
    for (std::size_t s = 0; s < plain->strandCount(); ++s) {
        const Vec3f* p = soft->strandPoints(s);
        const std::size_t n = soft->strandPointCount(s);
        const SectionPoint at = f.sectionOf(p[0], 0.0f);
        if (insideTubeShape(TubeShape::Ribbon, at.u, at.v)) continue;
        const float d = tubeOutsideDistance(TubeShape::Ribbon, aspect, at.u, at.v);
        if (d < 0.02f) {  // just outside: riding the tube, as the strands just inside do
            ++nearOutline;
            softJump = std::max(softJump, offRide(*soft, s));
            hardJump = std::max(hardJump, offRide(*hard, s));
        } else if (d >= static_cast<float>(blend)) {  // past the band: as without fillTubes, to the bit
            ++beyond;
            EXPECT_EQ(std::memcmp(plain->strandPoints(s), p, n * sizeof(Vec3f)), 0) << s;
        } else if (d > 0.9f * static_cast<float>(blend)) {  // the band's edge: all but as without fillTubes
            ++nearEdge;
            EXPECT_LT((p[n - 1] - plain->strandPoints(s)[n - 1]).length(), 0.01f) << s;
        }
        EXPECT_EQ((*soft->strandChannel("tubeId"))[s], -1.0f) << "outside the tube: not in it";
    }
    EXPECT_GT(nearOutline, 5u);
    EXPECT_GT(nearEdge, 5u);
    EXPECT_GT(beyond, 1000u);
    EXPECT_LT(softJump, 0.1f);   // soft: the strands just outside ride the tube too
    EXPECT_GT(hardJump, 0.5f);   // hard: they blend the guides, a seam at the outline
}

// Fill Tubes takes the tubes of every level of the hierarchy, whatever level the Guides node
// hands Interpolate: a child's tube inside its parent's takes the strands rooted in it, the
// parent's tube the rest of its footprint, the deepest winning.
TEST(FillTubes, TubesOfEveryLevelFill) {
    auto hierarchy = std::make_shared<GuideHierarchy>();
    const GroupId primary = hierarchy->addGroup("primary");
    TubeProfile wide;
    wide.width = {0.2f};
    const GuideId parent = hierarchy->addGuide(primary, straightGuide({0.5f, 0, 0.5f}), wide);
    const GroupId kids = hierarchy->addGroup("children", primary);
    TubeProfile narrow;
    narrow.width = {0.05f};
    const GuideId child = hierarchy->addChildGuide(kids, parent, straightGuide({0.58f, 0, 0.5f}), narrow);
    const auto scalp = test::makePlane(8);
    hierarchy->evaluate(scalp.get());
    ASSERT_NE(child, kNoGuide);

    Graph g;
    ExternalInputs ext;
    ext.set("scalp", scalp, 1);
    ext.set("hierarchy", HierarchyPtr(hierarchy), hierarchy->contentHash());
    const NodeId scalpNode = g.addNode(op::kScalp);
    const NodeId scatter = g.addNode(op::kScatter);
    g.node(scatter).params().set("density", 6000.0);
    g.connect(scalpNode, scatter, 0);
    const NodeId guides = g.addNode(op::kGuides);  // level -1: the children
    const NodeId interp = g.addNode(op::kInterpolate);
    g.connect(scatter, interp, 0);
    g.connect(guides, interp, 1);
    g.node(interp).params().set("fillTubes", true);
    g.node(interp).params().set("tubeBlend", 0.0);
    auto eval = [&] {
        EvalContext ctx;
        ctx.externals = &ext;
        return g.evaluateStrands(interp, ctx);
    };
    // Each strand's tube by where its root lies: the child's, the parent's around it, or none.
    auto check = [&](const StrandsPtr& out) {
        const std::vector<float>& ids = *out->strandChannel("tubeId");
        float childId = -1.0f, parentId = -1.0f;
        std::size_t inChild = 0, inParent = 0;
        const Vec3f childRoot = hierarchy->guide(child)->points.front();
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const Vec3f r = out->strandPoints(s)[0];
            const float dc = std::hypot(r.x - childRoot.x, r.z - childRoot.z), dp = std::hypot(r.x - 0.5f, r.z - 0.5f);
            if (dc < 0.049f) {
                ASSERT_GE(ids[s], 0.0f) << s;
                if (childId < 0.0f) childId = ids[s];
                EXPECT_EQ(ids[s], childId) << "the child's tube, the deepest";
                ++inChild;
            } else if (dc > 0.051f && dp < 0.199f) {
                ASSERT_GE(ids[s], 0.0f) << s;
                if (parentId < 0.0f) parentId = ids[s];
                EXPECT_EQ(ids[s], parentId) << "the parent's tube round the child's";
                ++inParent;
            } else if (dp > 0.201f) {
                EXPECT_EQ(ids[s], -1.0f) << s;
            }
        }
        EXPECT_GT(inChild, 10u);
        EXPECT_GT(inParent, 100u);
        EXPECT_NE(childId, parentId);
    };
    check(eval());
    // The primary level handed over instead: the child's tube still fills (no Guides change needed).
    g.node(guides).params().set("level", std::int64_t{0});
    check(eval());
    // A Guides node that excludes the children leaves their tubes out.
    g.node(guides).params().set("exclude", std::string("children"));
    const StrandsPtr without = eval();
    std::set<float> ids;
    for (const float id : *without->strandChannel("tubeId")) {
        if (id >= 0.0f) ids.insert(id);
    }
    EXPECT_EQ(ids.size(), 1u) << "only the parent's tube";
}

TEST(FillTubes, OutsideDistanceIsInHalfWidthsAllRound) {
    // A round tube: the radius past 1. A flattened one: the same band thickness above as beside it.
    EXPECT_FLOAT_EQ(tubeOutsideDistance(TubeShape::Round, 1.0f, 1.5f, 0.0f), 0.5f);
    EXPECT_FLOAT_EQ(tubeOutsideDistance(TubeShape::Round, 1.0f, 0.2f, 0.3f), 0.0f);
    EXPECT_NEAR(tubeOutsideDistance(TubeShape::Ribbon, 0.25f, 1.2f, 0.0f), 0.2f, 1e-4f);
    EXPECT_NEAR(tubeOutsideDistance(TubeShape::Ribbon, 0.25f, 0.0f, 1.0f + 0.2f / 0.25f), 0.2f, 1e-4f);
    EXPECT_GT(tubeOutsideDistance(TubeShape::Blade, 1.0f, 3.0f, 3.0f, 0.5f), 0.5f);  // past the limit: above it
}

TEST(FillTubes, OverlappingTubesTakeTheMostCentral) {
    TubeGraph f;
    auto set = std::make_shared<GuideSet>();
    TubeProfile round;
    round.width = {0.2f};
    for (std::uint64_t id : {1u, 2u}) {
        Guide& g = set->add(id, straightGuide({id == 1 ? 0.45f : 0.6f, 0, 0.5f}));
        g.hasTube = true;
        g.tube = round;
    }
    f.ext.set("guides", GuidesPtr(set), 9);
    const StrandsPtr out = f.eval(f.interp);
    const std::vector<float>& ids = *out->strandChannel("tubeId");
    float first = -1, second = -1;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const Vec3f r = out->strandPoints(s)[0];
        const float d1 = std::hypot(r.x - 0.45f, r.z - 0.5f), d2 = std::hypot(r.x - 0.6f, r.z - 0.5f);
        if (std::min(d1, d2) > 0.199f || std::abs(d1 - d2) < 1e-3f) continue;
        ASSERT_GE(ids[s], 0.0f);
        float& mine = d1 < d2 ? first : second;
        if (mine < 0.0f) mine = ids[s];
        EXPECT_EQ(ids[s], mine) << "the nearer guide's tube";
    }
    EXPECT_GE(first, 0.0f);
    EXPECT_GE(second, 0.0f);
    EXPECT_NE(first, second);
}

TEST(FillTubes, OverlappingTubesOfDifferentSizesSplitByDistanceOnTheScalp) {
    // A big tube and a small one overlapping: a root in both goes to the one whose edge lies
    // farther from it (as lengths on the scalp), not to the one it lies in by a larger share of the
    // tube's own size (which hands the small tube roots that lie deeper in the big one).
    TubeGraph f;
    auto set = std::make_shared<GuideSet>();
    const float bigX = 0.3f, bigR = 0.2f, smallX = 0.54f, smallR = 0.08f;
    for (std::uint64_t id : {1u, 2u}) {
        Guide& g = set->add(id, straightGuide({id == 1 ? bigX : smallX, 0, 0.5f}));
        g.hasTube = true;
        g.tube.width = {id == 1 ? bigR : smallR};
    }
    f.ext.set("guides", GuidesPtr(set), 9);
    const StrandsPtr out = f.eval(f.interp);
    const std::vector<float>& ids = *out->strandChannel("tubeId");
    float big = -1, small = -1;
    std::size_t overlap = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const Vec3f r = out->strandPoints(s)[0];
        const float inBig = bigR - std::hypot(r.x - bigX, r.z - 0.5f), inSmall = smallR - std::hypot(r.x - smallX, r.z - 0.5f);
        if (inBig < 1e-3f || inSmall < 1e-3f || std::abs(inBig - inSmall) < 1e-3f) continue;
        ++overlap;
        ASSERT_GE(ids[s], 0.0f);
        float& mine = inBig > inSmall ? big : small;
        if (mine < 0.0f) mine = ids[s];
        EXPECT_EQ(ids[s], mine) << "the tube whose edge lies farther";
    }
    EXPECT_GT(overlap, 4u);
    EXPECT_GE(big, 0.0f);
    EXPECT_GE(small, 0.0f);
    EXPECT_NE(big, small);
}

TEST(FillTubes, ClumpsStayInsideTheTubeAndFlattenWithIt) {
    TubeGraph f;
    f.tube.twist = {0.0f};  // flat across x all along
    f.setGuides(f.tube);
    const StrandsPtr filled = f.eval(f.interp);
    const StrandsPtr clumped = f.eval(f.clump);
    const std::vector<float>& tubes = *filled->strandChannel("tubeId");
    const std::vector<float>& clumps = *clumped->strandChannel("clumpId");
    std::map<float, float> tubeOfClump;
    std::set<float> tubeClumps;
    float tipZ = 0.0f;
    for (std::size_t s = 0; s < clumped->strandCount(); ++s) {
        if (clumps[s] < 0.0f) continue;
        // No clump holds strands of a tube and strands outside it.
        const auto it = tubeOfClump.emplace(clumps[s], tubes[s]).first;
        EXPECT_EQ(it->second, tubes[s]) << "clump " << clumps[s];
        if (tubes[s] < 0.0f) continue;
        tubeClumps.insert(clumps[s]);
        const std::size_t n = clumped->strandPointCount(s);
        const Vec3f tip = clumped->strandPoints(s)[n - 1];
        // Gathered toward strands of the tube at the same t: still inside its (convex) section.
        const SectionPoint at = f.sectionOf(tip, 1.0f);
        EXPECT_GE(tubeShapeDepth(TubeShape::Ribbon, at.u, at.v), -0.02f) << s;
        tipZ = std::max(tipZ, std::abs(tip.z - 0.5f));
    }
    EXPECT_GE(tubeClumps.size(), 3u);  // the tube's own clumps, about the size apart across it
    EXPECT_LT(tipZ, 0.08f * 0.25f + 2e-3f);  // flat as the tube
    // Each tube's centers are its own strands (inside its shape).
    ClumpState state;
    ASSERT_TRUE(clumpState(f.g.node(f.clump), clumped, &state));
    std::size_t inside = 0;
    for (const std::size_t g : state.centerGuides) {
        const std::size_t s = state.picked[g];
        if (tubes[s] < 0.0f) continue;
        EXPECT_TRUE(insideTubeShape(TubeShape::Ribbon, (*filled->strandChannel("tubeU"))[s], (*filled->strandChannel("tubeV"))[s]));
        ++inside;
    }
    EXPECT_EQ(inside, tubeClumps.size());
    // Off: clumps by root, across the tube's edge.
    f.g.node(f.clump).params().set("followTubes", false);
    const StrandsPtr across = f.eval(f.clump);
    const std::vector<float>& acrossClumps = *across->strandChannel("clumpId");
    tubeOfClump.clear();
    bool mixed = false;
    for (std::size_t s = 0; s < across->strandCount(); ++s) {
        if (acrossClumps[s] < 0.0f) continue;
        const auto it = tubeOfClump.emplace(acrossClumps[s], tubes[s]).first;
        mixed = mixed || it->second != tubes[s];
    }
    EXPECT_TRUE(mixed);
}

TEST(FillTubes, TheSameOnAnyThreadCount) {
    auto run = [](std::size_t threads) {
        setParallelThreads(threads);
        TubeGraph f;
        const StrandsPtr out = f.eval(f.clump);
        setParallelThreads(0);
        return out;
    };
    const StrandsPtr one = run(1), many = run(0);
    ASSERT_EQ(one->pointCount(), many->pointCount());
    EXPECT_EQ(one->contentHash(), many->contentHash());
    EXPECT_EQ(*one->strandChannel("tubeId"), *many->strandChannel("tubeId"));
    EXPECT_EQ(*one->strandChannel("clumpId"), *many->strandChannel("clumpId"));
}

// A straight guide leaving the unit plane (normal +y) `degrees` above it toward +x, 0.6 long, its
// tube's frame started across the plane (twist 0: lying flat on it), filled by strands scattered
// `density` per unit area; no tube blend, no clearance (a guide this low has the lower half of its
// tube under the plane: clearance would lift those strands, which is not what is measured).
struct SlantGraph {
    Graph g;
    ExternalInputs ext;
    NodeId interp = 0;
    TubeProfile tube;
    std::vector<Vec3f> guide;
    double density;

    SlantGraph(float degrees, const TubeProfile& t, double perArea = 20000.0) : tube(t), density(perArea) {
        const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(16);
        ext.set("scalp", scalp, 1);
        const float a = degrees * kPi / 180.0f;
        const Vec3f way(std::cos(a), std::sin(a), 0.0f);
        for (int i = 0; i <= 16; ++i) guide.push_back(Vec3f(0.3f, 0.0f, 0.5f) + way * (0.6f * static_cast<float>(i) / 16.0f));
        auto set = std::make_shared<GuideSet>();
        Guide& gd = set->add(1, guide);
        gd.hasTube = true;
        gd.tube = t;
        gd.frameUp = {0, 0, -1};
        set->rootOnMesh(*scalp);
        ext.set("guides", GuidesPtr(set), 1);
        const NodeId scalpNode = g.addNode(op::kScalp);
        const NodeId scatter = g.addNode(op::kScatter);
        g.node(scatter).params().set("density", density);
        g.connect(scalpNode, scatter, 0);
        const NodeId resample = g.addNode(op::kResample);  // unconnected: the strands' segments
        g.node(resample).params().set("segments", std::int64_t{15});
        const NodeId guides = g.addNode(op::kGuides);
        interp = g.addNode(op::kInterpolate);
        g.connect(scatter, interp, 0);
        g.connect(guides, interp, 1);
        g.connect(scalpNode, interp, 2);
        g.node(interp).params().set("fillTubes", true);
        g.node(interp).params().set("tubeBlend", 0.0);
        g.node(interp).params().set("keepClearance", false);
    }
    StrandsPtr eval() {
        EvalContext ctx;
        ctx.externals = &ext;
        return g.evaluateStrands(interp, ctx);
    }
};

// How the strands filling a tube sit in its section near the guide's middle.
struct MidFill {
    std::size_t strands = 0;   // in the tube
    float footprint = 0.0f;    // their count over the density: the area they were rooted on
    float section = 0.0f;      // the root section's area
    float occupied = 0.0f;     // share of the cells well inside the outline holding a strand
    float outside = 0.0f;      // the farthest any lies outside the outline, in half-widths
    float thickness = 0.0f;    // the bundle's largest distance off the guide along the section's v axis (scene units)
    float spreadV = 0.0f;      // its largest |v|
};

MidFill measureMidFill(const SlantGraph& f, const StrandSet& out) {
    MidFill m;
    const std::vector<float>* ids = out.strandChannel("tubeId");
    if (!ids) return m;
    const TubeSpine spine(f.guide.data(), f.guide.size(), {0, 0, -1}, f.tube);
    constexpr int kCells = 10;
    std::vector<int> hits(kCells * kCells, 0);
    float aspect = f.tube.aspectAt(0.5f);
    for (std::size_t s = 0; s < out.strandCount(); ++s) {
        if ((*ids)[s] < 0.0f) continue;
        ++m.strands;
        const std::size_t n = out.strandPointCount(s);
        const std::size_t j = (n - 1) / 2;
        const float t = static_cast<float>(j) / static_cast<float>(n - 1);
        const Vec3f c = spine.at(t, 0, 0), au = spine.at(t, 1, 0) - c, av = spine.at(t, 0, 1) - c;
        const Vec3f d = out.strandPoints(s)[j] - c;
        const float u = d.dot(au) / au.dot(au), v = d.dot(av) / av.dot(av);
        m.outside = std::max(m.outside, tubeOutsideDistance(f.tube, aspect, u, v));
        m.thickness = std::max(m.thickness, std::abs(d.dot(av.normalized())));
        m.spreadV = std::max(m.spreadV, std::abs(v));
        const int cu = std::clamp(static_cast<int>((u + 1.0f) * 0.5f * kCells), 0, kCells - 1);
        const int cv = std::clamp(static_cast<int>((v + 1.0f) * 0.5f * kCells), 0, kCells - 1);
        ++hits[cv * kCells + cu];
    }
    int inner = 0, held = 0;
    for (int cv = 0; cv < kCells; ++cv) {
        for (int cu = 0; cu < kCells; ++cu) {
            const float u = -1.0f + (cu + 0.5f) * 2.0f / kCells, v = -1.0f + (cv + 0.5f) * 2.0f / kCells;
            if (tubeShapeDepth(f.tube, u, v) < 0.3f) continue;  // well inside only
            ++inner;
            held += hits[cv * kCells + cu] > 0;
        }
    }
    m.occupied = inner > 0 ? static_cast<float>(held) / static_cast<float>(inner) : 0.0f;
    // The section's area: the outline's (shoelace) times the half-width and half-height.
    const std::vector<SectionPoint>& outline = tubeOutline(f.tube);
    float area = 0.0f;
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const SectionPoint& a = outline[i];
        const SectionPoint& b = outline[(i + 1) % outline.size()];
        area += 0.5f * (a.u * b.v - b.u * a.v);
    }
    const TubeSection root = f.tube.sectionAt(0.0f);
    m.section = area * root.width * root.width * root.aspect;
    m.footprint = static_cast<float>(static_cast<double>(m.strands) / f.density);
    return m;
}

// The collapse the user found: a guide leaving the head at a shallow angle had its root section
// standing up off the scalp, so the roots' footprint (taken along the guide onto that section)
// was a thin line and every strand crowded into a band of the section. The footprint is now the
// section laid flat on the scalp: whatever the angle, the strands fill the outline at mid-length,
// none outside it, rooted on an area the section's.
TEST(FillTubes, StrandsFillTheOutlineAtAnyAngle) {
    TubeProfile blade;
    blade.shape = TubeShape::Blade;
    blade.width = {0.1f};
    TubeProfile ribbon;
    ribbon.shape = TubeShape::Ribbon;
    ribbon.width = {0.1f};
    ribbon.aspect = {0.3f};
    for (const TubeProfile& tube : {blade, ribbon}) {
        for (const float degrees : {90.0f, 30.0f, 5.0f}) {
            SlantGraph f(degrees, tube, 20000.0 / tube.aspectAt(0.0f));  // as many strands across a flat tube
            const MidFill m = measureMidFill(f, *f.eval());
            const std::string what = std::string(tubeShapeName(tube.shape)) + " at " + std::to_string(degrees) + " degrees";
            EXPECT_GT(m.strands, 100u) << what;
            EXPECT_NEAR(m.footprint / m.section, 1.0f, 0.2f) << what;
            EXPECT_GT(m.occupied, 0.95f) << what;
            EXPECT_LT(m.outside, 0.03f) << what;
            EXPECT_GT(m.spreadV, 0.8f) << what << ": no collapse into a band";
            EXPECT_LT(m.thickness, 0.1f * tube.aspectAt(0.5f) * 1.03f) << what << ": as thick as the section";
        }
    }
}

// Every shape, round to flattened, holds its strands at mid-length: they fill its outline (in the
// section's frame) and none lies outside it; a flattened one is a flat bundle.
TEST(FillTubes, EveryShapeIsFilledAndRespected) {
    for (std::size_t k = 0; k < tubeShapeNames().size(); ++k) {
        for (const float aspect : {1.0f, 0.4f}) {
            for (const float degrees : {90.0f, 20.0f}) {
                TubeProfile tube;
                tube.shape = shapeAt(k);
                tube.width = {0.1f};
                tube.aspect = {aspect};
                SlantGraph f(degrees, tube, 20000.0 / aspect);
                const MidFill m = measureMidFill(f, *f.eval());
                const std::string what = std::string(tubeShapeName(tube.shape)) + " aspect " + std::to_string(aspect) + " at " +
                                         std::to_string(degrees);
                EXPECT_GT(m.occupied, 0.95f) << what;
                EXPECT_LT(m.outside, 0.03f) << what;
                EXPECT_NEAR(m.footprint / m.section, 1.0f, 0.2f) << what;
                EXPECT_LT(m.thickness, 0.1f * aspect * 1.03f) << what;
                EXPECT_GT(m.thickness, 0.1f * aspect * 0.8f) << what;
            }
        }
    }
}

// Giving a primary's tube a shape lays its frame across the scalp, so at twist 0 the tube lies
// flat on the head (its width along the scalp, its height off it), however the guide lies.
TEST(TubeChildren, AShapeLiesFlatOnTheScalp) {
    const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(8);
    GuideHierarchy h;
    const GroupId primary = h.addGroup("primary");
    std::vector<Vec3f> lying;
    for (int i = 0; i <= 8; ++i) lying.push_back(Vec3f(0.2f + 0.07f * i, 0.02f + 0.01f * i, 0.5f));
    const GuideId id = h.addGuide(primary, lying);
    h.evaluate(scalp.get());
    TubeProfile ribbon;
    ribbon.shape = TubeShape::Ribbon;
    ribbon.aspect = {0.2f};
    h.setTube(id, ribbon);
    h.evaluate(scalp.get());
    const Frame root = h.guide(id)->frames().front();
    EXPECT_NEAR(std::abs(root.normal.z), 1.0f, 1e-3f) << "u across the guide, along the scalp";
    EXPECT_GT(root.binormal.y, 0.95f) << "v off the scalp";
    // Kept through saving and loading.
    const GuideHierarchy loaded = GuideHierarchy::fromJson(h.toJson());
    EXPECT_NEAR(loaded.guide(id)->frameUp.dot(h.guide(id)->frameUp), 1.0f, 1e-5f);
}


// ---------------------------------------------------------------------------
// The shape library: custom outlines

// A five-pointed star (concave, round its center): its points 1 out, its notches `inner` out.
std::vector<SectionPoint> starPoints(float inner = 0.45f) {
    std::vector<SectionPoint> pts;
    for (int i = 0; i < 10; ++i) {
        const float a = kPi / 2 + kPi * static_cast<float>(i) / 5.0f;
        const float r = i % 2 == 0 ? 1.0f : inner;
        pts.push_back({r * std::cos(a), r * std::sin(a)});
    }
    return pts;
}

float signedArea(const std::vector<SectionPoint>& p) {
    float a = 0.0f;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const SectionPoint& x = p[i];
        const SectionPoint& y = p[(i + 1) % p.size()];
        a += 0.5f * (x.u * y.v - y.u * x.v);
    }
    return a;
}

TEST(TubeShapeLibrary, OutlinesAreCheckedAndFitted) {
    // Given clockwise, off center and small: fitted into the domain, counter-clockwise.
    std::vector<SectionPoint> given = starPoints();
    std::reverse(given.begin(), given.end());
    for (SectionPoint& p : given) p = {0.3f + 0.2f * p.u, -2.0f + 0.2f * p.v};
    const CustomTubeShapePtr star = makeCustomTubeShape("star", given, false);
    ASSERT_TRUE(star);
    EXPECT_EQ(star->points.size(), 10u);
    EXPECT_EQ(star->outline.points.size(), kTubeOutlinePoints);
    EXPECT_GT(signedArea(star->outline.points), 0.0f);
    float lu = 9, hu = -9, lv = 9, hv = -9;
    for (const SectionPoint& q : star->outline.points) lu = std::min(lu, q.u), hu = std::max(hu, q.u), lv = std::min(lv, q.v), hv = std::max(hv, q.v);
    EXPECT_NEAR(lu, -1.0f, 0.02f);
    EXPECT_NEAR(hu, 1.0f, 0.02f);
    EXPECT_NEAR(lv, -1.0f, 0.02f);
    EXPECT_NEAR(hv, 1.0f, 0.02f);
    EXPECT_EQ(star->outline.corners.size(), 10u) << "straight edges: every point a corner";
    TubeProfile tube;
    tube.custom = star;
    EXPECT_TRUE(tube.shaped());
    EXPECT_EQ(tube.shapeName(), "star");
    EXPECT_TRUE(insideTubeShape(tube, 0.0f, 0.0f));
    EXPECT_FALSE(insideTubeShape(tube, 0.75f, 0.75f)) << "between two points of the star";
    for (int k = 0; k < 50; ++k) {
        const SectionPoint q = randomPointInTubeShape(tube, static_cast<std::uint64_t>(k));
        EXPECT_GE(tubeShapeDepth(tube, q.u, q.v), 0.0f);
    }
    // Smooth: a curve through the same points, no corners at a star's gentle notches... but its points.
    const CustomTubeShapePtr round = makeCustomTubeShape("soft", starPoints(0.9f), true);
    EXPECT_TRUE(round->outline.corners.empty());
    // What is refused, saying why.
    auto refused = [](const std::string& name, const std::vector<SectionPoint>& pts, const std::string& says) {
        try {
            makeCustomTubeShape(name, pts, false);
            ADD_FAILURE() << name << ": accepted";
        } catch (const std::invalid_argument& e) {
            EXPECT_NE(std::string(e.what()).find(says), std::string::npos) << e.what();
        }
    };
    refused("bowtie", {{-1, -1}, {1, 1}, {1, -1}, {-1, 1}}, "crosses itself");
    refused("cup", {{-1, 1}, {-1, -1}, {1, -1}, {1, 1}, {0.8f, 1}, {0.8f, -0.8f}, {-0.8f, -0.8f}, {-0.8f, 1}}, "center");
    refused("line", {{-1, 0}, {0, 0}, {1, 0}}, "line");
    refused("two", {{-1, 0}, {1, 0}}, "at least 3");
    refused("round", starPoints(), "built-in");
    refused("bad/name", starPoints(), "letters");
    // The editor's curve: through the points, unfitted.
    const std::vector<SectionPoint> curve = sampleTubeShapeCurve(starPoints(), true);
    EXPECT_GE(curve.size(), 40u);
    EXPECT_NEAR(curve.front().u, starPoints().front().u, 1e-5f);
    // Built-ins as editable points make the same shape closely.
    for (const TubeShape shape : {TubeShape::Round, TubeShape::Ribbon, TubeShape::Teardrop, TubeShape::Blade}) {
        bool smooth = true;
        const CustomTubeShapePtr copy = makeCustomTubeShape("copy", builtinTubeShapePoints(shape, &smooth), smooth);
        TubeProfile own;
        own.custom = copy;
        int agree = 0, total = 0;
        for (int i = 0; i <= 20; ++i) {
            for (int j = 0; j <= 20; ++j) {
                const float u = -0.98f + 0.098f * i, v = -0.98f + 0.098f * j;  // (off the ribbon's flat sides)
                agree += insideTubeShape(shape, u, v) == insideTubeShape(own, u, v);
                ++total;
            }
        }
        EXPECT_GT(static_cast<float>(agree) / total, 0.95f) << tubeShapeName(shape) << ": " << agree << " of " << total;
    }
}

TEST(TubeShapeLibrary, SavedEditedRenamedAndRemoved) {
    TubeHierarchy t(TubeProfile{});  // a parent with 40 children
    GuideHierarchy& h = t.h;
    const GuideId other = h.addGuide(t.primary, straightGuide({0.2f, 0, 0.2f}));
    h.setTubeShape("star", starPoints(), false);
    ASSERT_TRUE(h.tubeShape("star"));
    TubeProfile tube;
    tube.width = {0.2f};
    tube.custom = h.tubeShape("star");
    h.setTube(t.parent, tube);
    h.setTube(other, tube);
    for (const GuideId id : h.guidesInGroup(t.children)) {
        TubeProfile c = h.guide(id)->tube;
        c.custom = h.tubeShape("star");
        h.setTube(id, c);
    }
    h.evaluate(t.scalp.get());
    const std::size_t users = 2 + h.guidesInGroup(t.children).size();
    EXPECT_EQ(h.tubeShapeUsers("star"), users);
    // Saved with the guides and loaded back the same.
    const std::string saved = h.toJson();
    EXPECT_NE(saved.find("\"tubeShapes\""), std::string::npos);
    const GuideHierarchy loaded = GuideHierarchy::fromJson(saved);
    EXPECT_TRUE(loaded.loadWarnings().empty());
    ASSERT_TRUE(loaded.tubeShape("star"));
    EXPECT_EQ(loaded.guide(t.parent)->tube.custom, loaded.tubeShape("star")) << "the library's own entry";
    EXPECT_EQ(loaded.guide(t.parent)->tube, h.guide(t.parent)->tube);
    EXPECT_EQ(loaded.toJson(), saved);
    // A hierarchy without shapes writes no library (its text as before).
    EXPECT_EQ(GuideHierarchy().toJson().find("tubeShapes"), std::string::npos);
    // Editing the shape: every guide taking it takes the new outline, the hash changes.
    const std::uint64_t before = h.contentHash();
    const std::vector<Vec3f> tipBefore = h.guide(other)->points;
    h.setTubeShape("star", starPoints(0.7f), true);
    for (const HierarchyGuide& g : h.guides()) {
        if (g.tube.custom) EXPECT_EQ(g.tube.custom, h.tubeShape("star"));
    }
    EXPECT_NE(h.contentHash(), before);
    EXPECT_TRUE(h.tubeShape("star")->smooth);
    // A bad edit changes nothing.
    EXPECT_THROW(h.setTubeShape("star", {{-1, -1}, {1, 1}, {1, -1}, {-1, 1}}), std::invalid_argument);
    EXPECT_TRUE(h.tubeShape("star")->smooth);
    // Renamed: its guides keep it.
    h.renameTubeShape("star", "spiky");
    EXPECT_FALSE(h.tubeShape("star"));
    EXPECT_EQ(h.tubeShapeUsers("spiky"), users);
    EXPECT_EQ(h.guide(other)->tube.shapeName(), "spiky");
    EXPECT_THROW(h.renameTubeShape("spiky", "blade"), std::invalid_argument);
    // A tube taking a shape the library lacks brings it along (a guide from another groom).
    TubeProfile foreign;
    foreign.custom = makeCustomTubeShape("leaf", builtinTubeShapePoints(TubeShape::Teardrop, nullptr), true);
    h.setTube(other, foreign);
    ASSERT_TRUE(h.tubeShape("leaf"));
    // Removed: its guides go round.
    EXPECT_EQ(h.removeTubeShape("spiky"), users - 1);
    EXPECT_TRUE(h.guide(t.parent)->tube.roundShape());
    EXPECT_THROW(h.removeTubeShape("spiky"), std::invalid_argument);
    // set_tube by name (editedTube with the library).
    const TubeProfile named = editedTube(TubeProfile{}, R"({"shape": "leaf"})", 1.0f, 0, &h.tubeShapes());
    EXPECT_EQ(named.custom, h.tubeShape("leaf"));
    EXPECT_THROW(editedTube(TubeProfile{}, R"({"shape": "nope"})", 1.0f, 0, &h.tubeShapes()), std::invalid_argument);
    EXPECT_NE(tubeToJson(named).find("\"leaf\""), std::string::npos);
}

// A concave custom outline (a star) holds its strands as a built-in does: at mid-length they fill
// it (in the section's frame) and none lies outside it, upright and slanted.
TEST(FillTubes, ACustomConcaveOutlineIsFilled) {
    TubeProfile tube;
    tube.width = {0.12f};
    tube.custom = makeCustomTubeShape("star", starPoints(0.55f), false);
    for (const float degrees : {90.0f, 20.0f}) {
        SlantGraph f(degrees, tube, 30000.0);
        const MidFill m = measureMidFill(f, *f.eval());
        const std::string what = "star at " + std::to_string(degrees) + " degrees";
        EXPECT_GT(m.strands, 100u) << what;
        EXPECT_GT(m.occupied, 0.9f) << what;
        EXPECT_LT(m.outside, 0.03f) << what;
        EXPECT_NEAR(m.footprint / m.section, 1.0f, 0.2f) << what;
    }
}

// The leftover the user found: children of a guide leaving the head at a shallow angle had their
// roots snapped straight down from the root section standing off the scalp, so they bunched on a
// line across the guide. A shaped tube's children now root on its footprint (the section laid on
// the scalp), spread along the guide as across it, the way its strands are; an upright guide's
// are where they were; a lock and unlock leaves a child where it was.
TEST(TubeChildren, ChildrenOfASlantedTubeSpreadOverItsFootprint) {
    auto spreads = [](float degrees, bool shaped, float* along, float* across) {
        const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(16, 2.0f);
        GuideHierarchy h;
        const GroupId primary = h.addGroup("primary");
        const float a = degrees * kPi / 180.0f;
        std::vector<Vec3f> pts;
        for (int i = 0; i <= 16; ++i) pts.push_back(Vec3f(0.6f, 0.0f, 1.0f) + Vec3f(std::cos(a), std::sin(a), 0.0f) * (0.8f * i / 16.0f));
        TubeProfile tube;
        tube.width = {0.15f};
        if (shaped) tube.shape = TubeShape::Blade;
        const GuideId parent = h.addGuide(primary, pts, tube);
        h.evaluate(scalp.get());
        ChildGenerationParams params;
        params.count = 60;
        const GroupId kids = h.generateChildren(primary, "children", params);
        h.evaluate(scalp.get());
        // The roots' spread along the guide (x) and across it (z), as standard deviations.
        double sx = 0, sz = 0, sxx = 0, szz = 0;
        const std::vector<GuideId> ids = h.guidesInGroup(kids);
        for (const GuideId id : ids) {
            const Vec3f r = h.guide(id)->points.front();
            sx += r.x, sz += r.z, sxx += r.x * r.x, szz += r.z * r.z;
        }
        const double n = static_cast<double>(ids.size());
        *along = static_cast<float>(std::sqrt(std::max(sxx / n - (sx / n) * (sx / n), 0.0)));
        *across = static_cast<float>(std::sqrt(std::max(szz / n - (sz / n) * (sz / n), 0.0)));
        // Lock and unlock: no jump (the footprint taken back out of the offsets).
        const GuideId child = ids.front();
        const std::vector<Vec3f> shape = h.guide(child)->points;
        h.lock(child);
        h.unlock(child);
        h.evaluate(scalp.get());
        for (std::size_t i = 0; i < shape.size(); ++i) EXPECT_NEAR((h.guide(child)->points[i] - shape[i]).length(), 0.0f, 2e-3f) << i;
        (void)parent;
    };
    float along = 0, across = 0;
    spreads(10.0f, true, &along, &across);
    std::printf("shaped tube at 10 degrees: children's roots spread %.4f along, %.4f across\n", along, across);
    EXPECT_GT(along, 0.3f * across) << "not on a line";
    float roundAlong = 0, roundAcross = 0;
    spreads(10.0f, false, &roundAlong, &roundAcross);
    std::printf("round tube at 10 degrees: %.4f along, %.4f across\n", roundAlong, roundAcross);
    // A round tube's children root round its root as it stands on the scalp too (rootAnchor): spread
    // over a disc, not squashed onto a line across a parent lying low.
    EXPECT_GT(roundAlong, 0.6f * roundAcross) << "on a line";
    EXPECT_LT(roundAlong, 1.6f * roundAcross);
    float upAlong = 0, upAcross = 0;
    spreads(90.0f, true, &upAlong, &upAcross);
    EXPECT_GT(upAlong, 0.2f * upAcross);
}

TEST(TubeChildren, CombingAParentLeavesItsChildrensRootsWhereTheyAre) {
    // A parent bent at its root (a comb dab: setPoints) reshapes its children, but their roots stay put
    // on the scalp to the bit: Interpolate binds no strand again for them (its binding follows
    // guide roots). A parent standing up or lying low alike.
    for (const float degrees : {80.0f, 25.0f}) {
        const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(16, 2.0f);
        GuideHierarchy h;
        const GroupId primary = h.addGroup("primary");
        const float a = degrees * kPi / 180.0f;
        std::vector<Vec3f> pts;
        for (int i = 0; i <= 8; ++i) pts.push_back(Vec3f(0.6f, 0.0f, 1.0f) + Vec3f(std::cos(a), std::sin(a), 0.0f) * (0.8f * i / 8.0f));
        TubeProfile tube;
        tube.width = {0.15f};
        const GuideId parent = h.addGuide(primary, pts, tube);
        h.evaluate(scalp.get());
        ChildGenerationParams params;
        params.count = 12;
        const GroupId kids = h.generateChildren(primary, "children", params);
        h.evaluate(scalp.get());
        const std::vector<GuideId> ids = h.guidesInGroup(kids);
        std::vector<std::vector<Vec3f>> before;
        for (const GuideId id : ids) before.push_back(h.guide(id)->points);
        // Bent at the root a little more each dab, turned about the scalp's normal too.
        for (int dab = 1; dab <= 4; ++dab) {
            std::vector<Vec3f> bent = h.guide(parent)->points;
            const float turn = 0.15f * static_cast<float>(dab);
            for (std::size_t i = 1; i < bent.size(); ++i) {
                const Vec3f d = bent[i] - bent[0];
                bent[i] = bent[0] + Vec3f(d.x * std::cos(turn) - d.z * std::sin(turn), d.y * std::cos(0.3f * turn) + 0.02f * i,
                                          d.x * std::sin(turn) + d.z * std::cos(turn));
            }
            h.setPoints(parent, bent);  // (as a brush's stamp sets them)
            h.evaluate(scalp.get());
            for (std::size_t k = 0; k < ids.size(); ++k) {
                const std::vector<Vec3f>& now = h.guide(ids[k])->points;
                EXPECT_EQ(now.front(), before[k].front()) << degrees << " degrees, dab " << dab << ", child " << k;
                EXPECT_GT((now.back() - before[k].back()).length(), 1e-3f) << "the child follows its parent's shape";
            }
        }
    }
}

// The sections roll to lie as the scalp does: a ribbon's height points off the head all along a
// guide curving round it (not only at its root, where its frame starts), and twist turns it from
// there; a guide's tube far off the scalp carries on as it left it.
TEST(TubeSections, ShapedSectionsFollowTheScalp) {
    const std::shared_ptr<const ScalpMesh> scalp = test::makeSphere(48, 96, 1.0f);
    GuideHierarchy h;
    const GroupId primary = h.addGroup("primary");
    // Spiralling up round it (a curve that twists out of any plane: its rotation-minimizing frames
    // drift off the sphere's normal), just above the surface.
    std::vector<Vec3f> pts;
    for (int i = 0; i <= 48; ++i) {
        const float lon = 5.0f * static_cast<float>(i) / 48.0f;
        const float lat = -1.0f + 2.2f * static_cast<float>(i) / 48.0f;
        pts.push_back(Vec3f(std::cos(lat) * std::cos(lon), std::sin(lat), std::cos(lat) * std::sin(lon)) * 1.02f);
    }
    TubeProfile ribbon;
    ribbon.shape = TubeShape::Ribbon;
    ribbon.width = {0.05f};
    ribbon.aspect = {0.3f};
    const GuideId id = h.addGuide(primary, pts, ribbon);
    h.evaluate(scalp.get());
    const HierarchyGuide& g = *h.guide(id);
    ASSERT_FALSE(g.tube.roll.empty());
    auto worstOf = [&](const HierarchyGuide& guide, const TubeProfile& tube) {
        const TubeSpine spine(guide.points.data(), guide.points.size(), guide.frameUp, tube);
        float least = 1.0f;
        for (std::size_t i = 0; i < guide.points.size(); ++i) {
            const Vec3f up = (spine.atSample(i, 0, 1) - spine.atSample(i, 0, 0)).normalized();
            least = std::min(least, up.dot(guide.points[i].normalized()));
        }
        return least;
    };
    auto worst = [&](const TubeProfile& tube) { return worstOf(g, tube); };
    // (The frames alone: an unpinned guide's, as saved before issue 116, from its first frame up.)
    GuideHierarchy plain;
    const GuideId plainId = plain.addGuide(plain.addGroup("primary"), pts, ribbon);
    plain.setRootPinned({plainId}, false);
    plain.evaluate(scalp.get());
    TubeProfile unrolled = plain.guide(plainId)->tube;
    unrolled.roll.clear();
    const float with = worst(g.tube), without = worstOf(*plain.guide(plainId), unrolled);
    std::printf("section height against the scalp's normal: worst %.3f rolled, %.3f unrolled\n", with, without);
    EXPECT_GT(with, 0.97f);
    EXPECT_LT(without, 0.9f) << "the frames alone drift (else this measures nothing)";
    // A twist turns it from there.
    TubeProfile twisted = g.tube;
    twisted.twist = {kPi / 2};
    EXPECT_LT(std::abs(worst(twisted)), 0.2f);
    // Not saved, not compared.
    EXPECT_EQ(GuideHierarchy::fromJson(h.toJson()).guide(id)->tube, g.tube);
    EXPECT_EQ(h.toJson().find("roll"), std::string::npos);
    // A round tube does not roll on the scalp: its sections keep its pinned root's one angle all
    // along (issue 116), none at all unpinned (its children and strands as they always were).
    h.setTube(id, TubeProfile{});
    h.evaluate(scalp.get());
    EXPECT_LE(h.guide(id)->tube.roll.size(), 1u);
    h.setRootPinned({id}, false);
    h.evaluate(scalp.get());
    EXPECT_TRUE(h.guide(id)->tube.roll.empty());
}

// Scatter's guideRadius round a guide with a shaped tube fills the tube's footprint (its outline
// laid on the scalp, plus tubeMargin), not a disc round its root: a wide flat blade, upright and
// lying low, gets roots all over its footprint at the scatter's density, and none far outside. So
// does a sized round tube (it once got the small disc: only shaped tubes counted).
TEST(FillTubes, ScatterGuideRadiusFillsTheFootprint) {
    for (const bool round : {false, true})
    for (const float degrees : {90.0f, 15.0f}) {
        SCOPED_TRACE(std::string(round ? "round" : "blade") + " at " + std::to_string(degrees));
        Graph g;
        ExternalInputs ext;
        const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(16, 2.0f);
        ext.set("scalp", scalp, 1);
        const float a = degrees * kPi / 180.0f;
        std::vector<Vec3f> pts;
        for (int i = 0; i <= 16; ++i) pts.push_back(Vec3f(1.0f, 0.0f, 1.0f) + Vec3f(std::cos(a), std::sin(a), 0.0f) * (0.6f * i / 16.0f));
        TubeProfile blade;
        blade.shape = round ? TubeShape::Round : TubeShape::Blade;
        blade.width = {0.4f};
        blade.aspect = {round ? 1.0f : 0.6f};
        auto set = std::make_shared<GuideSet>();
        Guide& gd = set->add(1, pts);
        gd.hasTube = true;
        gd.tube = blade;
        gd.frameUp = {0, 0, -1};
        set->rootOnMesh(*scalp);
        ext.set("guides", GuidesPtr(set), 1);
        const NodeId scalpNode = g.addNode(op::kScalp);
        const NodeId guides = g.addNode(op::kGuides);
        const NodeId scatter = g.addNode(op::kScatter);
        const double density = 20000.0;
        g.node(scatter).params().set("density", density);
        g.node(scatter).params().set("guideRadius", 0.05);  // a disc this small would hold almost nothing
        g.node(scatter).params().set("tubeMargin", 0.0);
        g.connect(scalpNode, scatter, 0);
        g.connect(guides, scatter, 1);
        EvalContext ctx;
        ctx.externals = &ext;
        const StrandsPtr out = g.evaluateStrands(scatter, ctx);
        TubeSpine spine(pts.data(), pts.size(), gd.frameUp, blade);
        spine.setRootSurface({0, 1, 0});
        const float aspect = spine.rootHeight() / spine.rootWidth();
        constexpr int kCells = 10;
        std::vector<int> hits(kCells * kCells, 0);
        float outside = 0.0f;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const SectionPoint at = spine.rootCoords(out->strandPoints(s)[0]);
            outside = std::max(outside, tubeOutsideDistance(blade, aspect, at.u, at.v));
            const int cu = std::clamp(static_cast<int>((at.u + 1.0f) * 0.5f * kCells), 0, kCells - 1);
            const int cv = std::clamp(static_cast<int>((at.v + 1.0f) * 0.5f * kCells), 0, kCells - 1);
            ++hits[cv * kCells + cu];
        }
        int inner = 0, held = 0;
        for (int cv = 0; cv < kCells; ++cv) {
            for (int cu = 0; cu < kCells; ++cu) {
                const float u = -1.0f + (cu + 0.5f) * 2.0f / kCells, v = -1.0f + (cv + 0.5f) * 2.0f / kCells;
                if (tubeShapeDepth(blade.shape, u, v) < 0.3f) continue;
                ++inner;
                held += hits[cv * kCells + cu] > 0;
            }
        }
        float area = 0.0f;
        const std::vector<SectionPoint>& outline = tubeOutline(blade.shape);
        for (std::size_t i = 0; i < outline.size(); ++i) {
            area += 0.5f * (outline[i].u * outline[(i + 1) % outline.size()].v - outline[(i + 1) % outline.size()].u * outline[i].v);
        }
        const double expected = area * spine.rootWidth() * spine.rootHeight() * density;
        const std::string what = "blade at " + std::to_string(degrees) + " degrees";
        std::printf("%s: %zu roots for %.0f expected, %.0f%% of the footprint covered, farthest %.3f out\n", what.c_str(),
                    out->strandCount(), expected, 100.0f * held / std::max(inner, 1), outside);
        EXPECT_NEAR(static_cast<double>(out->strandCount()) / expected, 1.0, 0.15) << what;
        EXPECT_GT(static_cast<float>(held) / inner, 0.95f) << what;
        EXPECT_LT(outside, 0.03f) << what;
    }
}

// A braid path's tube is drawn as its braid, and the Tube brush inflating it sizes the braid there,
// not the footprint of a tube: the Scatter feeding the braid keeps its guideRadius disc (it once took
// the edited tube's small root footprint instead, and the braid kept a handful of its strands), the
// Braid keeps every strand, and they spread to fill the inflated part. With the Braid bypassed the
// same tube is a sized round tube again: Scatter fills its footprint.
TEST(FillTubes, InflatingABraidsTubeKeepsItsScatter) {
    Graph g;
    ExternalInputs ext;
    const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(16, 4.0f);
    ext.set("scalp", scalp, 1);
    const Vec3f root(2.0f, 0.0f, 2.0f);
    std::vector<Vec3f> pts;
    for (int i = 0; i <= 12; ++i) pts.push_back(root + Vec3f(0.0f, 0.25f * i, 0.0f));
    auto guidesWith = [&](const std::vector<float>& widths) {
        auto set = std::make_shared<GuideSet>();
        Guide& gd = set->add(1, pts);
        gd.hasTube = true;
        gd.tube.width = widths;
        gd.frameUp = {1, 0, 0};
        set->rootOnMesh(*scalp);
        return GuidesPtr(set);
    };
    const std::vector<float> plain{0.1f, 0.1f};
    // Inflated in the middle by the brush, the root nudged a little (as a dab's falloff leaves it).
    const std::vector<float> inflated{0.107f, 0.11f, 0.11f, 0.12f, 0.15f, 0.18f, 0.18f, 0.18f, 0.15f, 0.12f, 0.1f, 0.1f, 0.1f};
    const NodeId scalpNode = g.addNode(op::kScalp);
    const NodeId guides = g.addNode(op::kGuides);
    const NodeId scatter = g.addNode(op::kScatter);
    const NodeId interpolate = g.addNode(op::kInterpolate);
    const NodeId braid = g.addNode(op::kBraid);
    g.node(scatter).params().set("density", 400.0);
    g.node(scatter).params().set("guideRadius", 0.5);
    g.node(braid).params().set("width", 0.6);
    g.node(braid).params().set("region", 0.8);
    g.connect(scalpNode, scatter, 0);
    g.connect(guides, scatter, 1);
    g.connect(scatter, interpolate, 0);
    g.connect(guides, interpolate, 1);
    g.connect(scalpNode, interpolate, 2);
    g.connect(interpolate, braid, 0);
    g.connect(guides, braid, 1);
    EvalContext ctx;
    ctx.externals = &ext;
    EXPECT_TRUE(g.guidesBraided(scatter, ctx.viewport));
    EXPECT_FALSE(g.guidesBraided(interpolate, ctx.viewport));
    // The braid's spread at its middle (y = 1.5, where the tube is inflated most): the RMS distance
    // of its strands from the path there.
    auto spreadAtMiddle = [&](const StrandSet& s) {
        double sum = 0.0;
        std::size_t n = 0;
        for (std::size_t k = 0; k < s.strandCount(); ++k) {
            const Vec3f* p = s.strandPoints(k);
            for (std::size_t i = 0; i + 1 < s.strandPointCount(k); ++i) {
                if ((p[i].y - 1.5f) * (p[i + 1].y - 1.5f) > 0.0f) continue;
                const float t = (1.5f - p[i].y) / (p[i + 1].y - p[i].y);
                const Vec3f q = p[i] + (p[i + 1] - p[i]) * t;
                sum += static_cast<double>((q.x - root.x) * (q.x - root.x) + (q.z - root.z) * (q.z - root.z));
                ++n;
                break;
            }
        }
        return n ? std::sqrt(sum / static_cast<double>(n)) : 0.0;
    };
    ext.set("guides", guidesWith(plain), 1);
    const StrandsPtr plainScatter = g.evaluateStrands(scatter, ctx);
    const StrandsPtr plainBraid = g.evaluateStrands(braid, ctx);
    ext.set("guides", guidesWith(inflated), 2);
    const StrandsPtr inflatedScatter = g.evaluateStrands(scatter, ctx);
    const StrandsPtr inflatedBraid = g.evaluateStrands(braid, ctx);
    ASSERT_GT(plainScatter->strandCount(), 200u);
    EXPECT_EQ(inflatedScatter->strandCount(), plainScatter->strandCount());
    EXPECT_EQ(inflatedBraid->strandCount(), plainBraid->strandCount());
    EXPECT_EQ(inflatedBraid->strandCount(), inflatedScatter->strandCount());
    const double before = spreadAtMiddle(*plainBraid), after = spreadAtMiddle(*inflatedBraid);
    std::printf("braid: %zu strands; spread at the middle %.3f plain, %.3f inflated\n", inflatedBraid->strandCount(), before,
                after);
    EXPECT_GT(after, 1.4 * before);  // (inflated 1.8 times there)

    // Not braided: the edited tube's footprint (a disc of radius 0.107, not 0.5).
    g.setBypass(braid, true);
    EXPECT_FALSE(g.guidesBraided(scatter, ctx.viewport));
    const StrandsPtr footprint = g.evaluateStrands(scatter, ctx);
    EXPECT_LT(footprint->strandCount(), plainScatter->strandCount() / 5);
    // A Braid joining by tube braids the hair of its marked tubes' footprints: not a braid path's disc.
    g.setBypass(braid, false);
    g.node(braid).params().set("join", std::string("tube"));
    EXPECT_FALSE(g.guidesBraided(scatter, ctx.viewport));
}

// A guide map painted along the guides (per point, as every host's Paint does) drives Scatter's
// density by its root points, and painting it again scatters again (the Scatter's kept roots and
// strands are keyed on it: they once read only one value a guide, and painting showed nothing).
TEST(FillTubes, ScatterDensityReadsAGuideMapPaintedAlongTheGuides) {
    Graph g;
    ExternalInputs ext;
    const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(16, 2.0f);
    ext.set("scalp", scalp, 1);
    auto guidesWith = [&](float rootValue) {
        auto set = std::make_shared<GuideSet>();
        for (int k = 0; k < 4; ++k) {
            std::vector<Vec3f> pts;
            const Vec3f root(0.4f + 0.4f * k, 0.0f, 1.0f);
            for (int i = 0; i <= 4; ++i) pts.push_back(root + Vec3f(0.0f, 0.1f * i, 0.0f));
            Guide& gd = set->add(static_cast<std::uint64_t>(k + 1), pts);
            gd.pointAttributes["fur"] = {rootValue, 1.0f, 1.0f, 1.0f, 1.0f};  // the tips painted alike
        }
        set->rootOnMesh(*scalp);
        return GuidesPtr(set);
    };
    const NodeId scalpNode = g.addNode(op::kScalp);
    const NodeId guides = g.addNode(op::kGuides);
    const NodeId scatter = g.addNode(op::kScatter);
    MapRef fur{MapRef::Source::Guide, "fur"};
    fur.min = 0.0f;
    fur.max = 500.0f;
    g.node(scatter).params().set("density", fur);
    g.connect(scalpNode, scatter, 0);
    g.connect(guides, scatter, 1);
    EvalContext ctx;
    ctx.externals = &ext;
    ext.set("guides", guidesWith(0.0f), 1);
    EXPECT_EQ(g.evaluateStrands(scatter, ctx)->strandCount(), 0u);  // the roots unpainted
    ext.set("guides", guidesWith(1.0f), 2);
    const std::size_t painted = g.evaluateStrands(scatter, ctx)->strandCount();
    EXPECT_NEAR(static_cast<double>(painted), 500.0 * 4.0, 400.0);  // the plane's 2x2, all of it
    ext.set("guides", guidesWith(0.5f), 3);
    EXPECT_NEAR(static_cast<double>(g.evaluateStrands(scatter, ctx)->strandCount()), 0.5 * painted, 0.1 * painted);
}

// A plain round tube whose width is the default's give or take a rounding (a hierarchy's tube
// scaled out to its guides and back: 0.1 as 0.099999994) is not a sized tube: Scatter's guideRadius
// grows its disc round that guide as round every other (it once took the tiny tube footprint: a
// bald patch round one guide). A tube sized on purpose still has its footprint filled.
TEST(FillTubes, ScatterGuideRadiusTakesARoundingOffTheDefaultAsTheDefault) {
    const float plain = TubeProfile{}.width.front();
    TubeProfile rounded;
    rounded.width = {std::nextafter(plain, 0.0f)};
    EXPECT_FALSE(rounded.edited());
    rounded.width = {std::nextafter(plain, 1.0f)};
    EXPECT_FALSE(rounded.edited());
    rounded.aspect = {std::nextafter(1.0f, 0.0f)};
    rounded.twist = {std::nextafter(0.0f, 1.0f)};
    EXPECT_FALSE(rounded.shaped());
    rounded.width = {0.3f};
    EXPECT_TRUE(rounded.edited());

    const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(16, 2.0f);
    const std::vector<Vec3f> roots = {{0.4f, 0, 0.6f}, {1.0f, 0, 0.6f}, {1.6f, 0, 0.6f},
                                      {0.4f, 0, 1.4f}, {1.0f, 0, 1.4f}, {1.6f, 0, 1.4f}};
    const float radius = 0.25f;  // well past the default tube (0.1 round its root)
    constexpr std::size_t kOdd = 3;
    // The roots round each guide (within 0.3 of its root: no other guide's) and the farthest of them.
    auto scatter = [&](float oddWidth, std::vector<int>* counts, std::vector<float>* farthest) {
        Graph g;
        ExternalInputs ext;
        ext.set("scalp", scalp, 1);
        auto set = std::make_shared<GuideSet>();
        for (std::size_t i = 0; i < roots.size(); ++i) {
            Guide& gd = set->add(static_cast<std::uint64_t>(i + 1), straightGuide(roots[i], 0.5f, 8));
            gd.hasTube = true;
            gd.tube.width = {i == kOdd ? oddWidth : plain};
        }
        set->rootOnMesh(*scalp);
        ext.set("guides", GuidesPtr(set), 1);
        const NodeId scalpNode = g.addNode(op::kScalp);
        const NodeId guides = g.addNode(op::kGuides);
        const NodeId node = g.addNode(op::kScatter);
        g.node(node).params().set("density", 20000.0);
        g.node(node).params().set("guideRadius", static_cast<double>(radius));
        g.connect(scalpNode, node, 0);
        g.connect(guides, node, 1);
        EvalContext ctx;
        ctx.externals = &ext;
        const StrandsPtr out = g.evaluateStrands(node, ctx);
        counts->assign(roots.size(), 0);
        farthest->assign(roots.size(), 0.0f);
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const Vec3f at = out->strandPoints(s)[0];
            for (std::size_t i = 0; i < roots.size(); ++i) {
                const float d = (at - roots[i]).length();
                if (d > 0.3f) continue;
                ++(*counts)[i];
                (*farthest)[i] = std::max((*farthest)[i], d);
            }
        }
    };
    std::vector<int> exact, nudged, sized;
    std::vector<float> exactFar, nudgedFar, sizedFar;
    scatter(plain, &exact, &exactFar);
    scatter(std::nextafter(plain, 0.0f), &nudged, &nudgedFar);
    scatter(0.15f, &sized, &sizedFar);
    const double disc = kPi * radius * radius * 20000.0;
    for (std::size_t i = 0; i < roots.size(); ++i) {
        SCOPED_TRACE("guide " + std::to_string(i));
        EXPECT_NEAR(exact[i] / disc, 1.0, 0.2);
        EXPECT_EQ(nudged[i], exact[i]);
        EXPECT_LE(nudgedFar[i], radius * 1.01f);
    }
    // The sized tube (0.15 round its root) has its footprint, well inside the 0.25 disc.
    EXPECT_GT(sizedFar[kOdd], 0.13f);
    EXPECT_LT(sizedFar[kOdd], 0.17f);
    EXPECT_LT(sized[kOdd], exact[kOdd] * 3 / 5);
    EXPECT_GT(sized[kOdd], exact[kOdd] / 5);
}

// A groom shown at another scale (GuideHierarchy::setScale: a groom scaled with its scalp) hands
// its tubes on at that size (flatten: Guide::tubeScale), so an untouched tube reaches Scatter
// twice as wide at 2: still not a sized tube, its guideRadius disc grows round it (it once took
// every tube of a scaled groom as sized). A tube sized on purpose fills its footprint, at the size
// shown.
TEST(FillTubes, ScatterGuideRadiusMeasuresTubesAtTheGroomsScale) {
    TubeProfile tube;
    tube.width = {0.2f};
    EXPECT_TRUE(tube.edited());
    EXPECT_FALSE(tube.editedAt(2.0f));
    tube.width = {std::nextafter(0.2f, 0.0f)};
    EXPECT_FALSE(tube.editedAt(2.0f));
    tube.width = {0.6f};
    EXPECT_TRUE(tube.editedAt(2.0f));

    const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(16, 2.0f);
    const std::vector<Vec3f> roots = {{0.4f, 0, 0.6f}, {1.0f, 0, 0.6f}, {1.6f, 0, 0.6f},
                                      {0.4f, 0, 1.4f}, {1.0f, 0, 1.4f}, {1.6f, 0, 1.4f}};
    constexpr std::size_t kOdd = 3;
    GuideHierarchy h;
    const GroupId group = h.addGroup("primary");
    for (std::size_t i = 0; i < roots.size(); ++i) {
        TubeProfile own;
        if (i == kOdd) own.width = {0.075f};  // 0.15 round its root as shown at 2
        h.addGuide(group, straightGuide(roots[i], 0.25f, 8), own);
    }
    h.setScale(2.0f);
    h.evaluate(scalp.get());
    const GuideSet flat = h.flatten(-1);
    ASSERT_EQ(flat.size(), roots.size());
    for (const Guide& g : flat.guides()) EXPECT_EQ(g.tubeScale, 2.0f);

    Graph g;
    ExternalInputs ext;
    ext.set("scalp", scalp, 1);
    ext.set("guides", GuidesPtr(std::make_shared<GuideSet>(flat)), 1);
    const NodeId scalpNode = g.addNode(op::kScalp);
    const NodeId guides = g.addNode(op::kGuides);
    const NodeId node = g.addNode(op::kScatter);
    const float radius = 0.25f;  // past an untouched tube shown at 2 (0.2 round its root)
    g.node(node).params().set("density", 20000.0);
    g.node(node).params().set("guideRadius", static_cast<double>(radius));
    g.connect(scalpNode, node, 0);
    g.connect(guides, node, 1);
    EvalContext ctx;
    ctx.externals = &ext;
    const StrandsPtr out = g.evaluateStrands(node, ctx);
    std::vector<int> counts(roots.size(), 0);
    std::vector<float> farthest(roots.size(), 0.0f);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const Vec3f at = out->strandPoints(s)[0];
        for (std::size_t i = 0; i < roots.size(); ++i) {
            const float d = (at - roots[i]).length();
            if (d > 0.3f) continue;
            ++counts[i];
            farthest[i] = std::max(farthest[i], d);
        }
    }
    const double disc = kPi * radius * radius * 20000.0;
    for (std::size_t i = 0; i < roots.size(); ++i) {
        if (i == kOdd) continue;
        SCOPED_TRACE("guide " + std::to_string(i));
        EXPECT_NEAR(counts[i] / disc, 1.0, 0.2);
        EXPECT_GT(farthest[i], 0.23f);  // the disc, not the 0.2 footprint
        EXPECT_LE(farthest[i], radius * 1.01f);
    }
    EXPECT_GT(farthest[kOdd], 0.13f);
    EXPECT_LT(farthest[kOdd], 0.17f);
}

// Place and Draw take the placement tube's shape (Groom Tools' Tubes panel: a built-in, or a
// library shape by name), and blend the width, flatness and twist from the two nearest guides;
// with no guides near, the placement's own.
TEST(TubeChildren, PlacedGuidesTakeThePlacementShape) {
    const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(8);
    GuideHierarchy h;
    const GroupId primary = h.addGroup("primary");
    h.setTubeShape("star", starPoints(), false);
    PlaceSettings s;
    setPlacementTube(s, R"({"shape": "ribbon", "width": 0.05, "aspect": 0.5})");
    EXPECT_EQ(s.tube.shape, TubeShape::Ribbon);
    EXPECT_NE(placementTubeJson(s).find("\"ribbon\""), std::string::npos);
    const GuideId first = placeGuide(h, *scalp, s, scalp->closestPoint({0.3f, 0, 0.3f}));
    EXPECT_EQ(h.guide(first)->tube.shape, TubeShape::Ribbon);
    EXPECT_NEAR(h.guide(first)->tube.widthAt(0.0f), 0.05f, 1e-5f) << "no guides near: the placement's width";
    TubeProfile wide = h.guide(first)->tube;
    wide.shape = TubeShape::Blade;
    wide.width = {0.2f};
    wide.aspect = {0.3f};
    h.setTube(first, wide);
    setPlacementTube(s, R"({"shape": "star"})");
    EXPECT_EQ(s.tubeShape, "star");
    const GuideId second = placeGuide(h, *scalp, s, scalp->closestPoint({0.35f, 0, 0.3f}));
    const TubeProfile& placed = h.guide(second)->tube;
    EXPECT_EQ(placed.custom, h.tubeShape("star")) << "the placement's shape, not the neighbour's blade";
    EXPECT_NEAR(placed.widthAt(0.5f), 0.2f, 1e-4f) << "the neighbour's width";
    EXPECT_NEAR(placed.aspectAt(0.5f), 0.3f, 1e-4f);
    EXPECT_THROW(setPlacementTube(s, R"({"shape": "no/such"})"), std::invalid_argument);
}


// ---------------------------------------------------------------------------
// Profiles along the tube (GH-59): root, mid and tip shapes, the outline blended between them

TubeShapeRef builtinRef(TubeShape shape) { return {shape, nullptr}; }

TEST(TubeProfiles, WeightsChangeSmoothlyBetweenKeys) {
    TubeProfile tube;
    tube.midShape = builtinRef(TubeShape::Blade);
    tube.tipShape = builtinRef(TubeShape::Ribbon);
    const TubeBlendTiming m = tube.blendTiming();
    ASSERT_FALSE(m.none());
    EXPECT_TRUE(m.hasMid());
    // Each profile wholly itself at its key, a smooth change between.
    EXPECT_FLOAT_EQ(tubeBlendWeights(m, 0.0f).root, 1.0f);
    EXPECT_FLOAT_EQ(tubeBlendWeights(m, 0.5f).mid, 1.0f);
    EXPECT_FLOAT_EQ(tubeBlendWeights(m, 1.0f).tip, 1.0f);
    float last = 0.0f;
    for (int i = 0; i <= 200; ++i) {
        const float t = static_cast<float>(i) / 200.0f;
        const TubeBlendWeights w = tubeBlendWeights(m, t);
        EXPECT_NEAR(w.root + w.mid + w.tip, 1.0f, 1e-6f);
        const float along = w.mid + 2.0f * w.tip;  // 0 root .. 1 mid .. 2 tip
        EXPECT_GE(along, last - 1e-6f);
        EXPECT_LT(along - last, 0.05f);
        last = along;
    }
    // One profile: no timing, every point where it is.
    TubeProfile plain;
    EXPECT_TRUE(plain.blendTiming().none());
    const SectionPoint same = tubeBlendAt(plain.blendPoint(0.3f, -0.2f), 0.3f, -0.2f, 0.7f);
    EXPECT_EQ(same.u, 0.3f);
    EXPECT_EQ(same.v, -0.2f);
}

TEST(TubeProfiles, ProfilesAreMatchedAlongTheirPerimeters) {
    // Every outline walked evenly round from the +u ray's crossing.
    for (std::size_t k = 0; k < 4; ++k) {
        const TubeOutline& outline = tubeShapeOutline(builtinRef(shapeAt(k)));
        ASSERT_EQ(outline.perimeter.size(), kTubePerimeterPoints);
        EXPECT_NEAR(outline.perimeter.front().v, 0.0f, 1e-3f) << tubeShapeName(shapeAt(k));
        EXPECT_GT(outline.perimeter.front().u, 0.0f);
        // Each perimeter point's ray finds it again (round and convex shapes: one crossing).
        if (shapeAt(k) == TubeShape::Teardrop) continue;
        for (std::size_t i = 0; i < kTubePerimeterPoints; i += 7) {
            const SectionPoint& q = outline.perimeter[i];
            const float s = outline.perimeterParam(q.u, q.v);
            const float d = std::abs(s - static_cast<float>(i) / kTubePerimeterPoints);
            EXPECT_LT(std::min(d, 1.0f - d), 0.01f) << tubeShapeName(shapeAt(k)) << " " << i;
        }
    }
    // A round root, a ribbon tip: the circle's points land on the ribbon's outline at the tip,
    // corners included (some reach past the circle), and stay where they are at the root.
    TubeProfile tube;
    tube.tipShape = builtinRef(TubeShape::Ribbon);
    float reach = 0.0f;
    for (const SectionPoint& p : tubeOutline(TubeShape::Round)) {
        const TubeBlendPoint b = tube.blendPoint(p.u, p.v);
        const SectionPoint root = tubeBlendAt(b, p.u, p.v, 0.0f), tip = tubeBlendAt(b, p.u, p.v, 1.0f);
        EXPECT_FLOAT_EQ(root.u, p.u);
        EXPECT_NEAR(tubeShapeDepth(TubeShape::Ribbon, tip.u, tip.v), 0.0f, 0.02f);
        reach = std::max(reach, std::hypot(tip.u, tip.v));
        // Back from the tip into the root's outline.
        const SectionPoint back = tube.unblend(tip.u, tip.v, 1.0f);
        EXPECT_NEAR(back.u, p.u, 0.02f);
        EXPECT_NEAR(back.v, p.v, 0.02f);
    }
    EXPECT_GT(reach, 1.25f) << "the ribbon's corners";
    // A point halfway in stays halfway in.
    const SectionPoint half = tubeBlendAt(tube.blendPoint(0.0f, 0.5f), 0.0f, 0.5f, 1.0f);
    EXPECT_NEAR(half.v, 0.5f, 0.02f);
}

TEST(TubeProfiles, SpineCarriesThePointsToEachProfile) {
    const std::vector<Vec3f> pts = straightGuide({0, 0, 0}, 1.0f, 20);
    TubeProfile tube;
    tube.width = {0.2f};
    tube.midShape = builtinRef(TubeShape::Blade);
    tube.tipShape = builtinRef(TubeShape::Ribbon);
    TubeProfile plain = tube;
    plain.midShape.reset();
    plain.tipShape.reset();
    const TubeSpine spine(pts.data(), pts.size(), {1, 0, 0}, tube);
    const TubeSpine one(pts.data(), pts.size(), {1, 0, 0}, plain);
    EXPECT_TRUE(spine.blended());
    EXPECT_FALSE(one.blended());
    // The root's outline at the root, the blade's at the middle, the ribbon's at the tip.
    const std::vector<SectionPoint>& circle = tubeOutline(TubeShape::Round);
    for (std::size_t k = 0; k < circle.size(); k += 3) {
        const SectionPoint& p = circle[k];
        EXPECT_NEAR((spine.at(0.0f, p.u, p.v) - one.at(0.0f, p.u, p.v)).length(), 0.0f, 1e-6f);
        for (const auto& [t, shape] : {std::pair<float, TubeShape>{0.5f, TubeShape::Blade}, {1.0f, TubeShape::Ribbon}}) {
            const Vec3f o = spine.at(t, p.u, p.v) - one.at(t, 0.0f, 0.0f);
            // (The guide stands up along y: u along x, v along -z.)
            const SectionPoint at{o.x / 0.2f, -o.z / 0.2f};
            EXPECT_NEAR(tubeShapeDepth(shape, at.u, at.v), 0.0f, 0.03f) << tubeShapeName(shape) << " " << k;
        }
    }
    // The center stays on the guide.
    EXPECT_NEAR((spine.at(0.7f, 0.0f, 0.0f) - one.at(0.7f, 0.0f, 0.0f)).length(), 0.0f, 1e-6f);
}

TEST(TubeProfiles, JsonEditsSavesAndTheLibraryKeepThem) {
    TubeProfile t = editedTube(TubeProfile{}, R"({"midShape": "blade", "tipShape": "ribbon"})");
    ASSERT_TRUE(t.midShape && t.tipShape);
    EXPECT_EQ(t.midShape->name(), "blade");
    EXPECT_EQ(t.tipShape->name(), "ribbon");
    EXPECT_EQ(editedTube(TubeProfile{}, tubeToJson(t)), t);
    EXPECT_NE(hashTube(0, t), hashTube(0, TubeProfile{}));
    EXPECT_EQ(tubeToJson(TubeProfile{}).find("midShape"), std::string::npos) << "one profile: as before";
    const TubeProfile unset = editedTube(t, R"({"midShape": null, "tipShape": ""})");
    EXPECT_FALSE(unset.midShape || unset.tipShape);
    EXPECT_THROW(editedTube(t, R"({"tipShape": "nope"})"), std::invalid_argument);

    // In a hierarchy: a library shape as the tip's, saved and loaded, renamed and removed.
    TubeHierarchy th(TubeProfile{});
    GuideHierarchy& h = th.h;
    h.setTubeShape("star", starPoints(), false);
    const TubeProfile given = editedTube(h.guide(th.parent)->tube, R"({"midShape": "teardrop", "tipShape": "star"})", 1.0f,
                                         0, &h.tubeShapes());
    h.setTube(th.parent, given);
    h.evaluate(th.scalp.get());
    EXPECT_EQ(h.guide(th.parent)->tube.tipShape->custom, h.tubeShape("star"));
    EXPECT_EQ(h.tubeShapeUsers("star"), 1u);
    const std::string saved = h.toJson();
    const GuideHierarchy loaded = GuideHierarchy::fromJson(saved);
    EXPECT_TRUE(loaded.loadWarnings().empty());
    EXPECT_EQ(loaded.guide(th.parent)->tube, h.guide(th.parent)->tube);
    EXPECT_EQ(loaded.guide(th.parent)->tube.tipShape->custom, loaded.tubeShape("star")) << "the library's own entry";
    EXPECT_EQ(loaded.toJson(), saved);
    // Editing the library shape: the tip's profile follows (the guide's hash with it).
    const std::uint64_t before = h.contentHash();
    h.setTubeShape("star", starPoints(0.7f), true);
    EXPECT_EQ(h.guide(th.parent)->tube.tipShape->custom, h.tubeShape("star"));
    EXPECT_NE(h.contentHash(), before);
    h.renameTubeShape("star", "spiky");
    EXPECT_EQ(h.guide(th.parent)->tube.tipShape->name(), "spiky");
    EXPECT_EQ(h.removeTubeShape("spiky"), 1u);
    EXPECT_FALSE(h.guide(th.parent)->tube.tipShape) << "a removed tip profile is unset";
    EXPECT_EQ(h.guide(th.parent)->tube.midShape->name(), "teardrop");
}

TEST(TubeProfiles, ChildrenFollowTheBlendedOutline) {
    TubeProfile tube;
    tube.width = {0.2f};
    tube.tipShape = builtinRef(TubeShape::Ribbon);
    ChildGenerationParams params;
    params.rootSpread = 1.0f;
    params.tipSpread = 1.0f;
    params.jitter = 0.0f;
    TubeHierarchy t(tube, params);
    float beyond = 0.0f;
    const std::size_t n = t.h.guide(t.parent)->points.size();
    for (const GuideId id : t.h.guidesInGroup(t.children)) {
        const HierarchyGuide& c = *t.h.guide(id);
        EXPECT_TRUE(c.tube.blended()) << "a child takes its parent's profiles";
        // At the tip, inside the ribbon (the circle's points carried out to its corners).
        const Vec3f tip = t.local(c, n - 1);
        EXPECT_GE(tubeShapeDepth(TubeShape::Ribbon, tip.x / 0.2f, tip.y / 0.2f), -0.02f);
        beyond = std::max(beyond, std::hypot(tip.x, tip.y) / 0.2f);
    }
    // A child added where one lies binds the same offsets (read back into the root's coordinates)
    // and so stays there.
    const HierarchyGuide first = *t.h.guide(t.h.guidesInGroup(t.children).front());
    const GuideId copy = t.h.addChildGuide(t.children, t.parent, first.points, first.tube);
    for (std::size_t i = 0; i < n; ++i) {
        EXPECT_NEAR(t.h.guide(copy)->offsets[i].x, first.offsets[i].x, 1e-3f) << i;
        EXPECT_NEAR(t.h.guide(copy)->offsets[i].y, first.offsets[i].y, 1e-3f) << i;
    }
    EXPECT_GT(beyond, 1.05f) << "some children lie out toward the ribbon's corners, past the circle";
}

TEST(FillTubes, StrandsFollowTheProfilesToTheTip) {
    TubeGraph f;
    f.tube = TubeProfile{};
    f.tube.width = {0.15f};
    f.tube.tipShape = builtinRef(TubeShape::Ribbon);
    f.setGuides(f.tube, true, 8);
    const StrandsPtr out = f.eval(f.interp);
    const std::vector<float>* ids = out->strandChannel("tubeId");
    const std::vector<float>* us = out->strandChannel("tubeU");
    const std::vector<float>* vs = out->strandChannel("tubeV");
    ASSERT_TRUE(ids && us && vs);
    std::size_t inTube = 0;
    float tipReach = 0.0f;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        if ((*ids)[s] < 0.0f) continue;
        ++inTube;
        const float u = (*us)[s], v = (*vs)[s];
        const TubeBlendPoint blend = f.tube.blendPoint(u, v);
        const Vec3f* p = out->strandPoints(s);
        const std::size_t n = out->strandPointCount(s);
        for (std::size_t j = 0; j < n; ++j) {
            const float t = static_cast<float>(j) / static_cast<float>(n - 1);
            const SectionPoint want = tubeBlendAt(blend, u, v, t);  // carried along the profiles
            const SectionPoint at = f.sectionOf(p[j], t);
            EXPECT_NEAR(at.u, want.u, 5e-3f) << s << " " << j;
            EXPECT_NEAR(at.v, want.v, 5e-3f) << s << " " << j;
        }
        const SectionPoint tip = f.sectionOf(p[n - 1], 1.0f);
        EXPECT_GE(tubeShapeDepth(TubeShape::Ribbon, tip.u, tip.v), -0.02f) << "inside the tip's ribbon";
        tipReach = std::max(tipReach, std::hypot(tip.u, tip.v));
    }
    EXPECT_GT(inTube, 100u);
    EXPECT_GT(tipReach, 1.1f) << "strands reach out toward the ribbon's corners at the tip";
}


TEST(TubeProfiles, HoldsKeepEachProfileExactly) {
    TubeProfile tube;
    tube.midShape = builtinRef(TubeShape::Blade);
    tube.tipShape = builtinRef(TubeShape::Ribbon);
    tube.rootHold = 0.2f;
    tube.midHold = 0.2f;
    tube.tipHold = 0.1f;
    const TubeBlendTiming m = tube.blendTiming();
    EXPECT_FLOAT_EQ(m.rootEnd, 0.2f);
    EXPECT_FLOAT_EQ(m.midStart, 0.4f);
    EXPECT_FLOAT_EQ(m.midEnd, 0.6f);
    EXPECT_FLOAT_EQ(m.tipStart, 0.9f);
    EXPECT_FLOAT_EQ(tubeBlendWeights(m, 0.15f).root, 1.0f);
    EXPECT_GT(tubeBlendWeights(m, 0.3f).mid, 0.0f);
    EXPECT_LT(tubeBlendWeights(m, 0.3f).mid, 1.0f);
    EXPECT_FLOAT_EQ(tubeBlendWeights(m, 0.45f).mid, 1.0f);
    EXPECT_FLOAT_EQ(tubeBlendWeights(m, 0.55f).mid, 1.0f);
    EXPECT_FLOAT_EQ(tubeBlendWeights(m, 0.95f).tip, 1.0f);
    // Holds that meet: a change at once.
    tube.rootHold = 0.5f;
    const TubeBlendTiming met = tube.blendTiming();
    EXPECT_FLOAT_EQ(met.rootEnd, 0.5f);
    EXPECT_FLOAT_EQ(tubeBlendWeights(met, 0.49f).root, 1.0f);
    EXPECT_FLOAT_EQ(tubeBlendWeights(met, 0.5f).mid, 1.0f);
    // The mid elsewhere; no mid: one change root to tip between the holds.
    tube.rootHold = 0.0f;
    tube.midAt = 0.7f;
    EXPECT_FLOAT_EQ(tubeBlendWeights(tube.blendTiming(), 0.7f).mid, 1.0f);
    tube.midShape.reset();
    tube.rootHold = 0.3f;
    const TubeBlendTiming direct = tube.blendTiming();
    EXPECT_FALSE(direct.hasMid());
    EXPECT_FLOAT_EQ(tubeBlendWeights(direct, 0.3f).root, 1.0f);
    EXPECT_GT(tubeBlendWeights(direct, 0.6f).tip, 0.0f);
    EXPECT_FLOAT_EQ(tubeBlendWeights(direct, 0.9f).tip, 1.0f);
    // Edited, saved and compared.
    TubeProfile edited = editedTube(TubeProfile{}, R"({"tipShape": "ribbon", "rootHold": 0.25, "midHold": 0.1, "tipHold": 0.3, "midAt": 0.6})");
    EXPECT_FLOAT_EQ(edited.rootHold, 0.25f);
    EXPECT_FLOAT_EQ(edited.midAt, 0.6f);
    EXPECT_EQ(editedTube(TubeProfile{}, tubeToJson(edited)), edited);
    EXPECT_NE(hashTube(0, edited), hashTube(0, editedTube(edited, R"({"rootHold": 0})")));
    EXPECT_THROW(editedTube(edited, R"({"tipHold": 2})"), std::invalid_argument);
    TubeHierarchy th(TubeProfile{});
    th.h.setTube(th.parent, edited);
    th.h.evaluate(th.scalp.get());
    const GuideHierarchy loaded = GuideHierarchy::fromJson(th.h.toJson());
    EXPECT_EQ(loaded.guide(th.parent)->tube, edited);
}

// tubeTargetsOf (every host's Tubes section): the selected guides, else the soloed ones, else a
// groom's only guide; the profiles among them and in the groom.
TEST(TubeTargets, TheSelectionElseTheSoloAndTheirProfiles) {
    const std::shared_ptr<const ScalpMesh> scalp = test::makePlane(8);
    GuideHierarchy h;
    const GroupId primary = h.addGroup("primary");
    std::vector<GuideId> ids;
    for (int k = 0; k < 3; ++k) {
        const float x = 0.2f + 0.3f * k;
        ids.push_back(h.addGuide(primary, {Vec3f(x, 0.0f, 0.5f), Vec3f(x, 0.5f, 0.5f), Vec3f(x, 1.0f, 0.5f)}));
    }
    h.evaluate(scalp.get());
    h.setTube(ids[0], editedTube(h.guide(ids[0])->tube, R"({"shape": "ribbon", "tipShape": "blade"})", h.scale(), 3,
                                 &h.tubeShapes()));
    h.setTube(ids[1], editedTube(h.guide(ids[1])->tube, R"({"shape": "ribbon", "midShape": "teardrop"})", h.scale(), 3,
                                 &h.tubeShapes()));
    TubeTargets t = tubeTargetsOf(h, {ids[1], ids[0], 999});
    EXPECT_EQ(t.source, "selection");
    EXPECT_EQ(t.guides, (std::vector<GuideId>{ids[1], ids[0]}));
    EXPECT_EQ(t.shapes, (std::vector<std::string>{"ribbon"}));
    EXPECT_EQ(t.midShapes, (std::vector<std::string>{"teardrop", ""}));
    EXPECT_EQ(t.tipShapes, (std::vector<std::string>{"", "blade"}));
    // The groom's profiles: ribbon on two guides, round on one, blade and teardrop on one each.
    std::map<std::string, int> uses(t.inUse.begin(), t.inUse.end());
    EXPECT_EQ(uses["ribbon"], 2);
    EXPECT_EQ(uses["round"], 1);
    EXPECT_EQ(uses["blade"], 1);
    EXPECT_EQ(uses["teardrop"], 1);
    // Nothing selected, one guide soloed (the others frozen).
    h.setAttribute(ids[0], "freeze", 1.0f);
    h.setAttribute(ids[1], "freeze", 1.0f);
    t = tubeTargetsOf(h, {});
    EXPECT_EQ(t.source, "solo");
    EXPECT_EQ(t.guides, (std::vector<GuideId>{ids[2]}));
}

// The Tube hierarchy's Add (ChildGenerationParams::split): the children cut the parent's section
// into equal slices across its longer side, side by side, each a slice's tube, following it.
TEST(Tubes, SplitChildrenSliceTheParentAcrossItsLongerSide) {
    for (const float aspect : {0.5f, 2.0f}) {
        GuideHierarchy h;
        const GroupId g = h.addGroup("tubes");
        TubeProfile tube;
        tube.shape = TubeShape::Ribbon;
        tube.width = {0.2f};
        tube.aspect = {aspect};
        const GuideId parent = h.addGuide(g, straightGuide({0, 0, 0}), tube);
        h.evaluate(nullptr);
        ChildGenerationParams p;
        p.count = 2;
        p.split = true;
        const GroupId kids = h.generateChildren(g, "tubes_L2", p);
        h.evaluate(nullptr);
        const std::vector<GuideId> ids = h.guidesInGroup(kids);
        ASSERT_EQ(ids.size(), 2u);
        const HierarchyGuide& a = *h.guide(ids[0]);
        const HierarchyGuide& b = *h.guide(ids[1]);
        const Vec3f root = h.guide(parent)->points.front();
        // Side by side across the longer side, half of it apart, about the parent's guide.
        const float longer = aspect <= 1.0f ? 0.2f : 0.2f * aspect;
        EXPECT_NEAR((a.points.front() - b.points.front()).length(), longer, 1e-4f) << "aspect " << aspect;
        EXPECT_NEAR(((a.points.front() + b.points.front()) * 0.5f - root).length(), 0.0f, 1e-4f);
        EXPECT_NEAR((a.points.back() - b.points.back()).length(), longer, 1e-4f);
        // Each child's tube is its slice: the same shape, half the longer side.
        for (const HierarchyGuide* c : {&a, &b}) {
            EXPECT_EQ(c->tube.shape, TubeShape::Ribbon);
            EXPECT_NEAR(c->tube.widthAt(0.0f), aspect <= 1.0f ? 0.1f : 0.2f, 1e-5f);
            EXPECT_NEAR(c->tube.widthAt(0.0f) * c->tube.aspectAt(0.0f), aspect <= 1.0f ? 0.1f : 0.2f, 1e-5f);
        }
        // Splitting again cuts each slice in two: four tubes under the two.
        const GroupId grand = h.generateChildren(kids, "tubes_L3", p);
        h.evaluate(nullptr);
        EXPECT_EQ(h.guidesInGroup(grand).size(), 4u);
        // The parent moved: its slices go with it.
        std::vector<Vec3f> moved = h.guide(parent)->points;
        for (Vec3f& q : moved) q += Vec3f(0.0f, 0.0f, 0.5f);
        h.setPoints(parent, moved);
        h.evaluate(nullptr);
        EXPECT_NEAR(((h.guide(ids[0])->points.front() + h.guide(ids[1])->points.front()) * 0.5f - moved.front()).length(),
                    0.0f, 1e-4f);
    }
}

// Every guide of a tube hierarchy carries its base tube's root (Guide::baseRoot): where an
// Interpolate reads its region on a region map, so tubes split from a tube keep its region.
TEST(Tubes, SplitTubesCarryTheirBaseTubesRoot) {
    const std::shared_ptr<const ScalpMesh> scalp = test::makeSphere(48, 96, 1.0f);
    GuideHierarchy h;
    const GroupId g = h.addGroup("tubes");
    TubeProfile tube;
    tube.shape = TubeShape::Ribbon;
    tube.width = {0.2f};
    tube.aspect = {0.5f};
    const GuideId parent = h.addGuide(g, straightGuide({0.0f, 1.0f, 0.0f}), tube);
    h.evaluate(scalp.get());
    ChildGenerationParams p;
    p.count = 2;
    p.split = true;
    const GroupId kids = h.generateChildren(g, "tubes_L2", p);
    const GroupId grand = h.generateChildren(kids, "tubes_L3", p);
    h.evaluate(scalp.get());
    const StrandRoot base = h.guide(parent)->root;
    ASSERT_GE(base.face, 0);
    for (const int level : {0, 1, 2}) {
        const GuideSet set = h.flatten(level);
        ASSERT_FALSE(set.guides().empty()) << "level " << level;
        for (const Guide& c : set.guides()) {
            EXPECT_EQ(c.baseRoot.face, base.face) << "level " << level;
            EXPECT_FLOAT_EQ(c.baseRoot.u, base.u);
            EXPECT_FLOAT_EQ(c.baseRoot.v, base.v);
        }
    }
    EXPECT_EQ(h.flattenGroup(grand).guides().front().baseRoot.face, base.face);
}

// A guide tipped over by a brush (setPoints) carries its tube round with it, not twisted about the
// guide: its root frame turns as its root direction does (as pose turns it). With rollOnScalp off
// the sections follow those frames alone (a root-first tube, swept from its root), and the flag is
// saved, read back and set by a tube edit.
TEST(TubeSections, TippedGuidesCarryTheirTubeUntwisted) {
    const std::shared_ptr<const ScalpMesh> scalp = test::makeSphere(48, 96, 1.0f);
    GuideHierarchy h;
    const GroupId primary = h.addGroup("primary");
    TubeProfile ribbon;
    ribbon.shape = TubeShape::Ribbon;
    ribbon.width = {0.15f};
    ribbon.aspect = {0.3f};
    ribbon.rollOnScalp = false;
    const GuideId id = h.addGuide(primary, straightGuide({0.0f, 1.0f, 0.0f}), ribbon);
    h.setRootPinned({id}, false);  // (unpinned, as a tube saved before issue 116: its frames carried with its root)
    h.evaluate(scalp.get());
    const Frame before = h.guide(id)->frames().front();
    // Tipped 60 degrees about its root, sideways.
    const float a = 1.0471976f, c = std::cos(a), s = std::sin(a);
    std::vector<Vec3f> tipped;
    for (const Vec3f& q : h.guide(id)->points) {
        const Vec3f d = q - Vec3f(0.0f, 1.0f, 0.0f);
        tipped.push_back(Vec3f(0.0f, 1.0f, 0.0f) + Vec3f(d.x * c - d.y * s, d.x * s + d.y * c, d.z));
    }
    h.setPoints(id, tipped);
    h.evaluate(scalp.get());
    const HierarchyGuide& g = *h.guide(id);
    const Frame after = g.frames().front();
    const Vec3f carried = rotateBetween(before.normal, before.tangent, after.tangent);
    EXPECT_GT(after.normal.dot(carried), 0.9999f) << "the root frame turned with the root";
    EXPECT_TRUE(g.tube.roll.empty()) << "no roll on the scalp with rollOnScalp off";
    // Saved only when off, read back, and set by an edit.
    const std::string text = h.toJson();
    EXPECT_NE(text.find("\"rollOnScalp\":false"), std::string::npos);
    EXPECT_FALSE(GuideHierarchy::fromJson(text).guide(id)->tube.rollOnScalp);
    EXPECT_TRUE(editedTube(g.tube, "{\"rollOnScalp\": true}").rollOnScalp);
    EXPECT_THROW(editedTube(g.tube, "{\"rollOnScalp\": 1}"), std::invalid_argument);
    TubeProfile on = g.tube;
    on.rollOnScalp = true;
    EXPECT_NE(on, g.tube);
    EXPECT_NE(hashTube(0, on), hashTube(0, g.tube));
    EXPECT_EQ(tubeToJson(on).find("rollOnScalp"), std::string::npos);
}

// The roll on the scalp holds where the guide lies on the head, not where it stands off it: a
// ribbon combed over in its upper half, far from the scalp there, keeps its sections as its frames
// carry them.
TEST(TubeSections, NoRollWhereTheGuideStandsOffTheScalp) {
    const std::shared_ptr<const ScalpMesh> scalp = test::makeSphere(48, 96, 1.0f);
    GuideHierarchy h;
    const GroupId primary = h.addGroup("primary");
    TubeProfile ribbon;
    ribbon.shape = TubeShape::Ribbon;
    ribbon.width = {0.15f};
    ribbon.aspect = {0.3f};
    // Standing off the equator (+x; not a pole, where a mesh sphere's normals lean), bent over
    // sideways from its middle.
    std::vector<Vec3f> pts;
    for (int i = 0; i <= 16; ++i) {
        const float x = 1.0f + std::min(i, 8) / 16.0f;
        const float k = std::max(i - 8, 0) / 8.0f;
        pts.push_back(Vec3f(x + 0.4f * k - 0.3f * k * k, 0.0f, 0.5f * k));
    }
    const GuideId id = h.addGuide(primary, pts, ribbon);
    h.evaluate(scalp.get());
    // Off the scalp the sections carry on as they left the root (whatever the root's few degrees
    // on a faceted sphere): no turn where the guide bends over, far from the head.
    const std::vector<float>& roll = h.guide(id)->tube.roll;
    for (std::size_t i = 6; i < roll.size(); ++i) EXPECT_NEAR(roll[i], roll[5], 1e-3f) << "point " << i;
    EXPECT_LT(std::abs(roll.empty() ? 0.0f : roll[5]), 0.1f);
}

// Issue 116: a plain tube's root pinned to the scalp. Combed round a loop of tilts and back to its
// first shape, a pinned tube's root section lies where it did (its turn is the scalp's, not the
// brush's history); an unpinned one (a groom saved before) comes back turned, the frames carried
// stroke by stroke. Pinning and unpinning turn nothing; the pin is saved and read back.
TEST(TubeSections, PinnedRootKeepsItsWayOnTheScalp) {
    const std::shared_ptr<const ScalpMesh> scalp = test::makeSphere(48, 96, 1.0f);
    const Vec3f root(1.0f, 0.0f, 0.0f);
    std::vector<Vec3f> start;
    for (int i = 0; i <= 12; ++i) start.push_back(root + Vec3f(1.0f, 0.0f, 0.3f).normalized() * (0.6f * i / 12.0f));
    // Its points turned about the root, about `axis` by `a` radians.
    auto tilted = [&](const std::vector<Vec3f>& pts, Vec3f axis, float a) {
        axis = axis.normalized();
        std::vector<Vec3f> out;
        for (const Vec3f& q : pts) {
            const Vec3f d = q - pts.front();
            out.push_back(pts.front() + d * std::cos(a) + axis.cross(d) * std::sin(a) + axis * axis.dot(d) * (1.0f - std::cos(a)));
        }
        return out;
    };
    TubeProfile tube;
    tube.width = {0.1f};
    tube.aspect = {0.5f};  // (an oval: a round tube's turn shows only in the hair inside it)
    // The root section's width direction, as placed.
    auto across = [&](const GuideHierarchy& h, GuideId id) {
        const HierarchyGuide& g = *h.guide(id);
        const TubeSpine spine(g.points.data(), g.points.size(), g.frameUp, g.tube);
        return (spine.atSample(0, 1, 0) - spine.atSample(0, 0, 0)).normalized();
    };
    auto combed = [&](GuideHierarchy& h, GuideId id) {
        const std::vector<Vec3f> a = tilted(start, {0, 0, 1}, 1.2f);
        h.setPoints(id, a);
        h.evaluate(scalp.get());
        h.setPoints(id, tilted(a, {0, 1, 0}, 1.2f));
        h.evaluate(scalp.get());
        h.setPoints(id, start);
        h.evaluate(scalp.get());
    };
    for (const bool pinned : {true, false}) {
        GuideHierarchy h;
        const GroupId primary = h.addGroup("primary");
        const GuideId id = h.addGuide(primary, start, tube);
        EXPECT_TRUE(h.guide(id)->rootPinned) << "new tubes are pinned";
        h.evaluate(scalp.get());
        if (!pinned) {
            const Vec3f was = across(h, id);
            EXPECT_EQ(h.setRootPinned({id}, false), 1u);
            h.evaluate(scalp.get());
            EXPECT_GT(across(h, id).dot(was), 0.9999f) << "unpinning turns nothing";
        }
        const Vec3f before = across(h, id);
        for (int loop = 0; loop < 3; ++loop) combed(h, id);  // (three strokes round, as an artist combs back and forth)
        const float kept = across(h, id).dot(before);
        std::printf("%s: root section back to %.5f of its way\n", pinned ? "pinned" : "unpinned", kept);
        if (pinned) {
            EXPECT_GT(kept, 0.9999f);
            // Saved with its turn and read back as it was.
            const std::string text = h.toJson();
            EXPECT_NE(text.find("\"rootPinned\":true"), std::string::npos);
            GuideHierarchy back = GuideHierarchy::fromJson(text);
            back.evaluate(scalp.get());
            EXPECT_GT(across(back, id).dot(before), 0.9999f);
            EXPECT_EQ(back.guide(id)->rootTurn, h.guide(id)->rootTurn);
        } else {
            EXPECT_LT(kept, 0.95f) << "the frames carried stroke by stroke (else this measures nothing)";
            EXPECT_EQ(h.toJson().find("rootPinned"), std::string::npos) << "unpinned: as a groom saved before";
            // Pinned again where it lies now: nothing turns.
            const Vec3f now = across(h, id);
            EXPECT_EQ(h.setRootPinned({id}, true), 1u);
            h.evaluate(scalp.get());
            EXPECT_GT(across(h, id).dot(now), 0.9999f) << "pinning turns nothing";
        }
    }
}

// A library shape named kOwnedTubeShapePrefix... belongs to its guides: removed with the last of
// them (removeGuides, removeGroup); other shapes stay.
TEST(TubeShapes, OwnedShapesGoWithTheirLastGuide) {
    GuideHierarchy h;
    const GroupId g = h.addGroup("tubes");
    const std::vector<SectionPoint> square{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    h.setOwnedTubeShape(std::string(kOwnedTubeShapePrefix) + "1", square, false);
    h.setOwnedTubeShape(std::string(kOwnedTubeShapePrefix) + "2", square, false);
    h.setTubeShape("keep", square, false);
    TubeProfile owned;
    owned.custom = h.tubeShape(std::string(kOwnedTubeShapePrefix) + "1");
    const GuideId a = h.addGuide(g, straightGuide({0, 0, 0}), owned);
    const GuideId b = h.addGuide(g, straightGuide({1, 0, 0}), owned);
    TubeProfile other = owned;
    other.custom = h.tubeShape(std::string(kOwnedTubeShapePrefix) + "2");
    const GroupId g2 = h.addGroup("more");
    h.addGuide(g2, straightGuide({2, 0, 0}), other);
    h.removeGuides({a});
    EXPECT_TRUE(h.tubeShape(std::string(kOwnedTubeShapePrefix) + "1")) << "b still takes it";
    h.removeGuides({b});
    EXPECT_FALSE(h.tubeShape(std::string(kOwnedTubeShapePrefix) + "1"));
    EXPECT_TRUE(h.tubeShape(std::string(kOwnedTubeShapePrefix) + "2"));
    h.removeGroup(g2);
    EXPECT_FALSE(h.tubeShape(std::string(kOwnedTubeShapePrefix) + "2"));
    EXPECT_TRUE(h.tubeShape("keep")) << "a shape not owned stays";
}

}  // namespace
}  // namespace groomlab
