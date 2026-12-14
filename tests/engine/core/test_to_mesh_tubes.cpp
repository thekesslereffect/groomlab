// SPDX-License-Identifier: Apache-2.0
// A ToMesh node's tubes (make "tubes", strand_geometry.h buildTubeMesh): the tubes of the guides
// plugged into it, plain and root-first, as one closed quad mesh facing out.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "groomlab/display.h"
#include "groomlab/follow_scalp.h"
#include "groomlab/groom.h"
#include "groomlab/groom_session.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/root_tubes.h"
#include "groomlab/strand_geometry.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

constexpr float kPi = 3.14159265f;

std::shared_ptr<const ScalpMesh> head() {
    static const std::shared_ptr<const ScalpMesh> sphere = test::makeSphere(48, 96, 1.0f);
    return sphere;
}

// `count` CVs round `center` (on the unit sphere), `radius` away.
std::vector<Vec3f> ring(const Vec3f& center, float radius, int count = 6) {
    const Vec3f up = center.normalized();
    const Vec3f a = up.cross({0, 0, 1}).normalized();
    const Vec3f b = up.cross(a);
    std::vector<Vec3f> out;
    for (int k = 0; k < count; ++k) {
        const float t = 2.0f * kPi * static_cast<float>(k) / static_cast<float>(count) + 0.3f;
        out.push_back((up + a * (radius * std::cos(t)) + b * (radius * std::sin(t))).normalized());
    }
    return out;
}

// Every edge of `m` used by exactly two faces, once each way (closed, wound one way), and the
// mesh's signed volume (above 0: facing out).
struct Closed {
    bool closed = true;
    double volume = 0.0;
    std::size_t quads = 0, triangles = 0;
};
Closed closedMesh(const RachisMesh& m) {
    Closed out;
    std::map<std::pair<int, int>, int> edges;
    std::size_t corner = 0;
    for (const int n : m.faceCounts) {
        (n == 4 ? out.quads : out.triangles) += 1;
        for (int k = 0; k < n; ++k) {
            const int a = m.faceVertices[corner + static_cast<std::size_t>(k)];
            const int b = m.faceVertices[corner + static_cast<std::size_t>((k + 1) % n)];
            ++edges[{a, b}];
        }
        const Vec3f& a = m.points[static_cast<std::size_t>(m.faceVertices[corner])];
        for (int k = 1; k + 1 < n; ++k) {
            const Vec3f& b = m.points[static_cast<std::size_t>(m.faceVertices[corner + static_cast<std::size_t>(k)])];
            const Vec3f& c = m.points[static_cast<std::size_t>(m.faceVertices[corner + static_cast<std::size_t>(k) + 1])];
            out.volume += static_cast<double>(a.dot(b.cross(c))) / 6.0;
        }
        corner += static_cast<std::size_t>(n);
    }
    for (const auto& [edge, count] : edges) {
        if (count != 1 || edges.count({edge.second, edge.first}) == 0) out.closed = false;
    }
    return out;
}

// The faces of `m` made from guide `index` (faceFeather), as a mesh of their own (the same points).
RachisMesh tubeOf(const RachisMesh& m, int index) {
    RachisMesh out;
    out.points = m.points;
    std::size_t corner = 0;
    for (std::size_t f = 0; f < m.faceCounts.size(); ++f) {
        const int n = m.faceCounts[f];
        if (m.faceFeather[f] == index) {
            out.faceCounts.push_back(n);
            for (int k = 0; k < n; ++k) out.faceVertices.push_back(m.faceVertices[corner + static_cast<std::size_t>(k)]);
        }
        corner += static_cast<std::size_t>(n);
    }
    return out;
}

// A hierarchy on the unit sphere: a root tube drawn round (0, 1, 0), and a plain round tube in a
// group of its own off to the side.
GuideHierarchy tubesOnHead() {
    GuideHierarchy h;
    RootTubeOptions o;
    o.length = 0.8f;
    makeRootTube(h, *head(), ring({0, 1, 0}, 0.15f), {}, o);
    const GroupId plain = h.addGroup("plain");
    const Vec3f root = Vec3f(1, 1, 0).normalized();
    std::vector<Vec3f> points;
    for (int i = 0; i < 6; ++i) points.push_back(root * (1.0f + 0.12f * static_cast<float>(i)));
    TubeProfile round;
    round.width = {0.1f};
    h.addGuide(plain, points, round);
    h.evaluate(head().get());
    return h;
}

}  // namespace

TEST(ToMeshTubes, APlainTubeIsClosedQuadsFacingOut) {
    GuideSet guides;
    guides.add(7, {{0, 0, 0}, {0, 1, 0}});  // no tube: left out
    Guide& g = guides.add(8, {{0, 0, 0}, {0, 0.25f, 0}, {0, 0.5f, 0}, {0, 0.75f, 0}, {0, 1, 0}});
    g.hasTube = true;
    g.tube.width = {0.2f};
    const RachisMesh m = buildTubeMesh(guides, nullptr);
    // 4 spans, 6 rings each (about 24 along): 25 rings of 16 (a round tube), and the caps' middles.
    ASSERT_EQ(m.points.size(), 25u * 16u + 2u);
    EXPECT_EQ(m.featherCount, 1u);
    for (const float f : m.featherIndex) EXPECT_EQ(f, 1.0f) << "the guide's index in the set";
    const Closed c = closedMesh(m);
    EXPECT_TRUE(c.closed);
    EXPECT_GT(c.volume, 0.0) << "facing out";
    EXPECT_EQ(c.triangles, 0u) << "16 round a ring: every cap face a quad";
    EXPECT_EQ(c.quads, 24u * 16u + 2u * 8u);
    // A round tube: every ring point as far off the guide (a tube a little over its width across).
    const float r = std::hypot(m.points[0].x, m.points[0].z);
    EXPECT_GT(r, 0.01f);
    for (std::size_t i = 0; i < 25u * 16u; ++i) EXPECT_NEAR(std::hypot(m.points[i].x, m.points[i].z), r, 1e-4f) << i;
    EXPECT_NEAR(m.points[25u * 16u].y, 0.0f, 1e-5f);  // the root cap's middle
    EXPECT_NEAR(m.points[25u * 16u + 1u].y, 1.0f, 1e-5f);  // the tip's
    // UVs: v root (0) to tip (1), a seam column round each ring.
    EXPECT_EQ(m.u.size(), 25u * 17u + 2u);
    EXPECT_FLOAT_EQ(*std::min_element(m.v.begin(), m.v.end()), 0.0f);
    EXPECT_FLOAT_EQ(*std::max_element(m.v.begin(), m.v.end()), 1.0f);
    EXPECT_EQ(m.faceUVs.size(), m.faceVertices.size());
    EXPECT_TRUE(buildTubeMesh(GuideSet{}, nullptr).points.empty());
}

TEST(ToMeshTubes, ARootTubeRisesFromItsDrawnLoopAndAPlainOneFromTheScalp) {
    const GuideHierarchy h = tubesOnHead();
    const GuideSet guides = h.flatten();
    ASSERT_EQ(guides.size(), 2u);
    int rooted = -1, plain = -1;
    for (std::size_t i = 0; i < guides.size(); ++i) {
        ASSERT_TRUE(guides.guides()[i].hasTube);
        (guides.guides()[i].rootRing.empty() ? plain : rooted) = static_cast<int>(i);
    }
    ASSERT_GE(rooted, 0) << "the root tube's loop on the scalp";
    ASSERT_GE(plain, 0);
    const RachisMesh m = buildTubeMesh(guides, head().get());
    EXPECT_EQ(m.featherCount, 2u);
    for (const int index : {rooted, plain}) {
        SCOPED_TRACE(index == rooted ? "root tube" : "plain tube");
        const Closed c = closedMesh(tubeOf(m, index));
        EXPECT_TRUE(c.closed);
        EXPECT_GT(c.volume, 0.0);
        EXPECT_LE(c.triangles, 2u) << "quads but an odd cap's one";
        EXPECT_GT(c.quads, 100u);
    }
    // Each tube's first ring on the scalp (the unit sphere): the root tube's on its loop as drawn,
    // the plain one's on its footprint (flat under its root: a hair's breadth off the sphere).
    // (The first ring: the corners at v 0 of faces along the tube, those reaching past v 0.)
    std::map<int, std::vector<Vec3f>> firstRing;
    std::size_t corner = 0;
    for (std::size_t f = 0; f < m.faceCounts.size(); ++f) {
        const auto n = static_cast<std::size_t>(m.faceCounts[f]);
        bool along = false;
        for (std::size_t k = 0; k < n; ++k) along = along || m.v[static_cast<std::size_t>(m.faceUVs[corner + k])] > 0.0f;
        for (std::size_t k = 0; along && k < n; ++k) {
            if (m.v[static_cast<std::size_t>(m.faceUVs[corner + k])] == 0.0f) {
                firstRing[m.faceFeather[f]].push_back(m.points[static_cast<std::size_t>(m.faceVertices[corner + k])]);
            }
        }
        corner += n;
    }
    const std::vector<Vec3f>& loop = guides.guides()[static_cast<std::size_t>(rooted)].rootRing;
    ASSERT_FALSE(firstRing[rooted].empty());
    for (const Vec3f& p : firstRing[rooted]) {
        float nearest = 1e30f;
        for (const Vec3f& q : loop) nearest = std::min(nearest, (p - q).length());
        EXPECT_LT(nearest, 1e-4f) << "on the drawn loop";
        EXPECT_NEAR(p.length(), 1.0f, 0.01f);
    }
    ASSERT_FALSE(firstRing[plain].empty());
    for (const Vec3f& p : firstRing[plain]) EXPECT_NEAR(p.length(), 1.0f, 0.01f);
}

TEST(ToMeshTubes, ANodeMakesTheTubesOfTheGuidesPluggedIn) {
    // Its make and its guides input go through the graph's JSON; the session hands the guides on
    // with the options (evaluateStrandMeshes), and every host makes the mesh of them.
    EXPECT_EQ(strandMeshOptionsFrom("tubes").make, StrandMeshOptions::Make::Tubes);
    const GuideHierarchy h = tubesOnHead();
    GroomData data;
    data.scalp = head();
    data.hierarchyJson = h.toJson();
    data.graphJson = R"({
      "version": 1,
      "nodes": [
        {"name": "scalp", "type": "Scalp"},
        {"name": "guides", "type": "Guides"},
        {"name": "scatter", "type": "Scatter", "params": {"density": 50.0}},
        {"name": "interpolate", "type": "Interpolate"},
        {"name": "toMesh", "type": "ToMesh", "params": {"make": "tubes"}},
        {"name": "output", "type": "Output"}
      ],
      "connections": [
        {"from": "scalp", "to": "scatter", "input": "scalp"},
        {"from": "scatter", "to": "interpolate", "input": "strands"},
        {"from": "guides", "to": "interpolate", "input": "guides"},
        {"from": "scalp", "to": "interpolate", "input": "scalp"},
        {"from": "interpolate", "to": "toMesh", "input": "strands"},
        {"from": "guides", "to": "toMesh", "input": "guides"},
        {"from": "toMesh", "to": "output", "input": "strands"}
      ],
      "output": "output"
    })";
    GroomSession session(data);
    session.evaluate(ViewRequest{});
    const auto sources = session.evaluateStrandMeshes(0.0);
    ASSERT_EQ(sources.size(), 1u);
    EXPECT_EQ(sources[0].options.make, StrandMeshOptions::Make::Tubes);
    ASSERT_TRUE(sources[0].options.tubes);
    EXPECT_EQ(sources[0].options.tubes->size(), 2u);
    ASSERT_TRUE(sources[0].strands);
    const StrandMesh mesh = buildStrandMesh(*sources[0].strands, session.scalp().get(), sources[0].options);
    EXPECT_EQ(mesh.mesh.featherCount, 2u);
    EXPECT_TRUE(closedMesh(mesh.mesh).closed);
    ASSERT_EQ(mesh.faceParts.size(), mesh.mesh.faceCount());
    for (const int part : mesh.faceParts) EXPECT_EQ(part, static_cast<int>(MeshPart::Tubes));
    EXPECT_EQ(strandMeshPointCount(*sources[0].strands, sources[0].options), mesh.mesh.points.size());
    // Nothing changed: the same guides (the same topology key: a host sets the points alone).
    const auto again = session.evaluateStrandMeshes(0.0);
    EXPECT_EQ(again[0].options.tubes, sources[0].options.tubes);
    EXPECT_EQ(strandMeshTopologyKey(*again[0].strands, again[0].options),
              strandMeshTopologyKey(*sources[0].strands, sources[0].options));
    EXPECT_TRUE(sameStrandMeshes(sources, again));
    // Shown in the viewport as every host draws a ToMesh node's mesh (its faces whole).
    const DisplayGeometry shown = strandMeshGeometry(sources, session.scalp().get(), {0.5f, 0.5f, 0.5f});
    EXPECT_EQ(shown.positions.size(), 3 * mesh.mesh.points.size());

    // Nothing plugged into guides: no mesh, said.
    std::string graph = data.graphJson;
    const std::string link = R"({"from": "guides", "to": "toMesh", "input": "guides"},)";
    graph.erase(graph.find(link), link.size());
    session.setGraphJson(graph);
    session.evaluate(ViewRequest{});
    const auto none = session.evaluateStrandMeshes(0.0);
    ASSERT_EQ(none.size(), 1u);
    EXPECT_FALSE(none[0].options.tubes);
    EXPECT_TRUE(buildStrandMesh(*none[0].strands, nullptr, none[0].options).mesh.points.empty());
}

TEST(ToMeshTubes, TheTubesFollowAStrokeTheHostPreviews) {
    // A stroke whose strands the host previews (the GPU: ViewRequest::stopAt keeps the view's
    // strands): the tubes follow the brush still, the mesh made again on every dab; the strands of
    // the ToMesh node are never evaluated for it (its mesh is its guides').
    const GuideHierarchy h = tubesOnHead();
    GroomData data;
    data.scalp = head();
    data.hierarchyJson = h.toJson();
    data.graphJson = R"({
      "version": 1,
      "nodes": [
        {"name": "scalp", "type": "Scalp"},
        {"name": "guides", "type": "Guides"},
        {"name": "scatter", "type": "Scatter", "params": {"density": 50.0}},
        {"name": "interpolate", "type": "Interpolate"},
        {"name": "toMesh", "type": "ToMesh", "params": {"make": "tubes"}},
        {"name": "output", "type": "Output"}
      ],
      "connections": [
        {"from": "scalp", "to": "scatter", "input": "scalp"},
        {"from": "scatter", "to": "interpolate", "input": "strands"},
        {"from": "guides", "to": "interpolate", "input": "guides"},
        {"from": "scalp", "to": "interpolate", "input": "scalp"},
        {"from": "interpolate", "to": "toMesh", "input": "strands"},
        {"from": "guides", "to": "toMesh", "input": "guides"},
        {"from": "toMesh", "to": "output", "input": "strands"}
      ],
      "output": "output"
    })";
    GroomSession session(data);
    ViewRequest request;
    request.wantStrandMeshes = true;
    const ViewResult before = session.evaluate(request);
    ASSERT_EQ(before.strandMeshes.size(), 1u);
    ASSERT_TRUE(before.strandMeshes[0].options.tubes);
    EXPECT_EQ(before.strandMeshes[0].strands->strandCount(), 0u) << "no strands evaluated for its mesh";
    const RachisMesh was = buildTubeMesh(*before.strandMeshes[0].options.tubes, session.scalp().get());
    // A dab: every tube twice as wide, the view's strands kept (the host draws the stroke).
    auto preview = std::make_shared<GuideHierarchy>(*session.authoredHierarchy());
    for (const HierarchyGuide& g : session.authoredHierarchy()->guides()) {
        TubeProfile wider = g.tube;
        for (float& w : wider.width) w *= 2.0f;
        preview->setTube(g.id, wider);
    }
    preview->evaluate(session.scalp().get());
    session.setPreviewHierarchy(preview);
    ViewRequest dab = request;
    dab.stopAt = "interpolate";
    const ViewResult during = session.evaluate(dab);
    EXPECT_EQ(during.strands, before.strands);  // the view keeps its strands
    EXPECT_GT(during.versions.strandMeshes, before.versions.strandMeshes);
    ASSERT_EQ(during.strandMeshes.size(), 1u);
    ASSERT_TRUE(during.strandMeshes[0].options.tubes);
    EXPECT_NE(during.strandMeshes[0].options.tubes, before.strandMeshes[0].options.tubes);
    const RachisMesh now = buildTubeMesh(*during.strandMeshes[0].options.tubes, session.scalp().get());
    ASSERT_EQ(now.points.size(), was.points.size());
    float moved = 0.0f;
    for (std::size_t i = 0; i < now.points.size(); ++i) moved = std::max(moved, (now.points[i] - was.points[i]).length());
    EXPECT_GT(moved, 0.01f) << "the wider tubes";
    // The same dab again: nothing new.
    EXPECT_EQ(session.evaluate(dab).versions.strandMeshes, during.versions.strandMeshes);
}

TEST(ToMeshTubes, CarriedGuidesKeepTheirTubesOnTheMovedScalp) {
    // A following groom's tubes (carryGuides): each guide, its frame up and its root loop moved
    // with its root, as its strands are.
    const auto rest = head();
    std::vector<Vec3f> turned = rest->points();
    const float c = std::cos(0.5f), s = std::sin(0.5f);
    auto turn = [&](const Vec3f& p) { return Vec3f(p.x * c - p.y * s, p.x * s + p.y * c, p.z) + Vec3f(0.3f, 0.0f, 0.1f); };
    for (Vec3f& p : turned) p = turn(p);
    const ScalpMesh moved = rest->withPoints(turned);
    auto guides = std::make_shared<GuideSet>(tubesOnHead().flatten());
    guides->rootOnMesh(*rest);
    const GuidesPtr carried = carryGuides(guides, *rest, moved);
    ASSERT_NE(carried, GuidesPtr(guides));
    for (std::size_t i = 0; i < guides->size(); ++i) {
        const Guide& a = guides->guides()[i];
        const Guide& b = carried->guides()[i];
        for (std::size_t p = 0; p < a.points.size(); ++p) EXPECT_LT((b.points[p] - turn(a.points[p])).length(), 1e-3f);
        ASSERT_EQ(a.rootRing.size(), b.rootRing.size());
        for (std::size_t p = 0; p < a.rootRing.size(); ++p) EXPECT_LT((b.rootRing[p] - turn(a.rootRing[p])).length(), 1e-3f);
        const Vec3f up = turn(a.frameUp) - turn(Vec3f{});
        EXPECT_LT((b.frameUp - up).length(), 1e-3f);
    }
    EXPECT_EQ(carryGuides(guides, *rest, *rest), GuidesPtr(guides)) << "nothing moved: the same guides";
}

}  // namespace groomlab
