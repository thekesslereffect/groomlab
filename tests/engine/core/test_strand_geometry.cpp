// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <unordered_map>
#include <cmath>
#include <set>

#include "groomlab/random.h"
#include "groomlab/strand_geometry.h"
#include "test_helpers.h"

using namespace groomlab;

namespace {

// `n` strands of `points` points lying along +X over the XZ plane (rooted on face 0), widths 0.1.
StrandSet flatStrands(std::size_t n, std::size_t points = 5) {
    StrandSet s;
    for (std::size_t k = 0; k < n; ++k) {
        std::vector<Vec3f> p;
        for (std::size_t i = 0; i < points; ++i) p.emplace_back(0.1f * i, 0.0f, 0.01f * k);
        StrandRoot root;
        root.face = 0;
        root.u = 0.2f;
        root.v = 0.2f;
        s.addStrand(1000 + k * 7, p, std::vector<float>(points, 0.1f), root);
    }
    return s;
}

}  // namespace

TEST(StrandGeometry, ToMeshAsEveryHostAsksForIt) {
    // strandMeshOptionsFrom / strandsForMesh: Maya's groomLabConvert, the Blender helper's
    // strand_mesh and the app's Strands to Mesh check and thin the same way.
    const StrandMeshOptions o = strandMeshOptionsFrom("strands", "ribbon", 6, 2.0, 0.01, true);
    EXPECT_EQ(o.make, StrandMeshOptions::Make::Strands);
    EXPECT_EQ(o.style, StrandMeshOptions::Style::Ribbon);
    EXPECT_EQ(o.sides, 6);
    EXPECT_TRUE(o.strandUVs);
    EXPECT_THROW(strandMeshOptionsFrom("blobs"), std::invalid_argument);
    EXPECT_THROW(strandMeshOptionsFrom("auto", "cone"), std::invalid_argument);
    EXPECT_THROW(strandMeshOptionsFrom("auto", "tube", 2), std::invalid_argument);
    EXPECT_THROW(strandMeshOptionsFrom("auto", "tube", kMaxMeshSides + 1), std::invalid_argument);
    EXPECT_THROW(strandMeshOptionsFrom("auto", "tube", 4, 0.0), std::invalid_argument);
    const StrandSet s = flatStrands(200);
    EXPECT_FALSE(strandsForMesh(s, o, 500).has_value()) << "under the budget: every strand as it is";
    const std::optional<StrandSet> fifty = strandsForMesh(s, o, 50);
    ASSERT_TRUE(fifty.has_value());
    EXPECT_EQ(fifty->strandCount(), thinStrandsById(s, 50).size());
}

TEST(StrandGeometry, ThinByIdKeepsTheLowestHashesAsASubset) {
    const StrandSet s = flatStrands(200);
    EXPECT_EQ(thinStrandsById(s, 500).size(), 200u);  // under the budget: every strand
    const std::vector<std::size_t> fifty = thinStrandsById(s, 50);
    const std::vector<std::size_t> twenty = thinStrandsById(s, 20);
    ASSERT_EQ(fifty.size(), 50u);
    ASSERT_EQ(twenty.size(), 20u);
    EXPECT_TRUE(std::is_sorted(fifty.begin(), fifty.end()));
    EXPECT_TRUE(std::includes(fifty.begin(), fifty.end(), twenty.begin(), twenty.end()));  // a smaller budget: a subset
    // The kept strands hash lower than every dropped one; the same IDs in another order keep the same strands.
    std::uint64_t highestKept = 0;
    for (const std::size_t i : fifty) highestKept = std::max(highestKept, hash64(s.ids()[i]));
    for (std::size_t i = 0; i < s.strandCount(); ++i) {
        if (!std::binary_search(fifty.begin(), fifty.end(), i)) EXPECT_GT(hash64(s.ids()[i]), highestKept);
    }
    std::vector<std::size_t> reversed(s.strandCount());
    for (std::size_t i = 0; i < reversed.size(); ++i) reversed[i] = reversed.size() - 1 - i;
    const StrandSet flipped = s.subset(reversed);
    std::set<StrandId> a, b;
    for (const std::size_t i : fifty) a.insert(s.ids()[i]);
    for (const std::size_t i : thinStrandsById(flipped, 50)) b.insert(flipped.ids()[i]);
    EXPECT_EQ(a, b);
}

TEST(StrandGeometry, TubesHaveARingPerPointAndAClosedTip) {
    const StrandSet s = flatStrands(3, 5);
    StrandMeshOptions o;
    o.sides = 4;
    const StrandMesh m = buildStrandMesh(s, nullptr, o);
    // Per strand: 5 rings of 4 vertices and a tip apex; 4 quads between each ring pair, a fan of 4 at the tip.
    EXPECT_EQ(m.mesh.points.size(), 3u * (5 * 4 + 1));
    EXPECT_EQ(m.mesh.faceCount(), 3u * (4 * 4 + 4));
    EXPECT_EQ(m.mesh.u.size(), 3u * (5 * 5 + 1));  // a seam column of its own
    EXPECT_TRUE(m.u2.empty());
    // Ring radius is half the width: every ring vertex sits 0.05 from its point.
    EXPECT_NEAR((m.mesh.points[0] - Vec3f(0, 0, 0)).length(), 0.05f, 1e-5f);
    // v runs root to tip; faces name their strand.
    EXPECT_FLOAT_EQ(*std::min_element(m.mesh.v.begin(), m.mesh.v.end()), 0.0f);
    EXPECT_FLOAT_EQ(*std::max_element(m.mesh.v.begin(), m.mesh.v.end()), 1.0f);
    EXPECT_EQ(m.mesh.faceFeather.front(), 0);
    EXPECT_EQ(m.mesh.faceFeather.back(), 2);
    // widthScale widens every ring.
    o.widthScale = 2.0f;
    EXPECT_NEAR((buildStrandMesh(s, nullptr, o).mesh.points[0]).length(), 0.1f, 1e-5f);
}

TEST(StrandGeometry, RibbonsLieFlatOnTheScalpWithStrandUVs) {
    const auto plane = test::makePlane(4);
    const StrandSet s = flatStrands(5, 4);
    StrandMeshOptions o;
    o.style = StrandMeshOptions::Style::Ribbon;
    o.strandUVs = true;
    const StrandMesh m = buildStrandMesh(s, plane.get(), o);
    EXPECT_EQ(m.mesh.points.size(), 5u * 4 * 2);  // two vertices across each point, no tip fan
    EXPECT_EQ(m.mesh.faceCount(), 5u * 3);
    // Flat along the scalp (normal +Y): both vertices of a ring at the strand's height, across it in z.
    for (const Vec3f& p : m.mesh.points) EXPECT_NEAR(p.y, 0.0f, 1e-5f);
    EXPECT_NEAR(std::abs(m.mesh.points[0].z - m.mesh.points[1].z), 0.1f, 1e-5f);
    // uv2: each strand in its own cell of a 3 x 3 grid.
    ASSERT_EQ(m.u2.size(), m.mesh.u.size());
    std::size_t corner = 0;
    for (std::size_t f = 0; f < m.mesh.faceCount(); ++f) {
        const int strand = m.mesh.faceFeather[f];
        for (int c = 0; c < m.mesh.faceCounts[f]; ++c, ++corner) {
            const auto uv = static_cast<std::size_t>(m.mesh.faceUVs[corner]);
            EXPECT_EQ(static_cast<int>(m.u2[uv] * 3.0f), strand % 3);
            EXPECT_EQ(static_cast<int>(m.v2[uv] * 3.0f), strand / 3);
        }
    }
}

TEST(StrandGeometry, ShortStrandsAreSkipped) {
    StrandSet s = flatStrands(2, 4);
    s.addStrand(5, {Vec3f(0, 0, 0)});
    StrandMeshOptions o;
    o.sides = 3;
    const StrandMesh m = buildStrandMesh(s, nullptr, o);
    EXPECT_EQ(m.mesh.points.size(), 2u * (4 * 3 + 1));
}

TEST(StrandGeometry, PointsAloneAreTheMeshesPointsAndTheKeyFollowsTheTopology) {
    const auto plane = test::makePlane(4);
    StrandSet s = flatStrands(150, 6);  // past a parallel block of strands
    s.addStrand(9, {Vec3f(0, 0, 0)});   // skipped: no vertices
    // Bent a little, so the frames turn.
    for (std::size_t k = 0; k < s.strandCount(); ++k) {
        Vec3f* p = s.strandPoints(k);
        for (std::size_t i = 0; i < s.strandPointCount(k); ++i) p[i].y += 0.02f * static_cast<float>(i * i) + 0.001f * k;
    }
    for (const auto style : {StrandMeshOptions::Style::Tube, StrandMeshOptions::Style::Ribbon}) {
        StrandMeshOptions o;
        o.style = style;
        o.sides = 5;
        o.widthScale = 1.5f;
        const StrandMesh m = buildStrandMesh(s, plane.get(), o);
        ASSERT_EQ(strandMeshPointCount(s, o), m.mesh.points.size());
        std::vector<Vec3f> points(m.mesh.points.size());
        strandMeshPoints(s, plane.get(), o, points.data());
        EXPECT_TRUE(points == m.mesh.points);  // to the bit
    }
    // The key: the same for moved points and widths; another for other sides, strands or point counts.
    StrandMeshOptions o;
    const std::uint64_t key = strandMeshTopologyKey(s, o);
    StrandSet moved = s;
    for (Vec3f& p : moved.mutablePositions()) p = p + Vec3f(0.3f, 0.1f, 0.0f);
    EXPECT_EQ(strandMeshTopologyKey(moved, o), key);
    o.widthScale = 3.0f;
    EXPECT_EQ(strandMeshTopologyKey(s, o), key);
    o.sides = 6;
    EXPECT_NE(strandMeshTopologyKey(s, o), key);
    o.sides = 4;
    EXPECT_NE(strandMeshTopologyKey(s.subset({0, 1, 2}), o), key);
    EXPECT_NE(strandMeshTopologyKey(flatStrands(150, 7), o), strandMeshTopologyKey(flatStrands(150, 6), o));
}

namespace {

// Each piece's UV box (lowest u, v; highest u, v) of a mesh (by faceFeather).
std::vector<std::array<float, 4>> pieceBoxes(const StrandMesh& m) {
    std::vector<std::array<float, 4>> boxes;
    std::size_t corner = 0;
    for (std::size_t f = 0; f < m.mesh.faceCounts.size(); ++f) {
        const auto p = static_cast<std::size_t>(m.mesh.faceFeather[f]);
        if (boxes.size() <= p) boxes.resize(p + 1, {1e9f, 1e9f, -1e9f, -1e9f});
        for (int c = 0; c < m.mesh.faceCounts[f]; ++c, ++corner) {
            const auto uv = static_cast<std::size_t>(m.mesh.faceUVs[corner]);
            auto& b = boxes[p];
            b = {std::min(b[0], m.mesh.u[uv]), std::min(b[1], m.mesh.v[uv]), std::max(b[2], m.mesh.u[uv]), std::max(b[3], m.mesh.v[uv])};
        }
    }
    return boxes;
}

// Strands of different lengths (strand k: 3 + k % 4 points), one piece each.
StrandSet mixedStrands(std::size_t n) {
    StrandSet s;
    for (std::size_t k = 0; k < n; ++k) {
        std::vector<Vec3f> p;
        const std::size_t points = 3 + k % 4;
        for (std::size_t i = 0; i < points; ++i) p.emplace_back(0.1f * i, 0.0f, 0.5f * k);
        s.addStrand(500 + k, p, std::vector<float>(points, 0.05f), StrandRoot{});
    }
    return s;
}

}  // namespace

TEST(MeshUvLayout, SingleTilePacksEveryPieceWithoutOverlapAtOneTexelDensity) {
    StrandMeshOptions o = strandMeshOptionsFrom("strands");
    o.uv = meshUvLayoutFromJson(R"({"mode": "tile", "resolution": 2048})");
    ASSERT_EQ(o.uv.mode, MeshUvLayout::Mode::Tile);
    const StrandMesh m = buildStrandMesh(mixedStrands(40), nullptr, o);
    EXPECT_EQ(m.uvReport.islands, 40u);
    EXPECT_EQ(m.uvReport.tiles, 1);
    EXPECT_GT(m.uvReport.pixelsPerUnit, 0.0f);
    const auto boxes = pieceBoxes(m);
    ASSERT_EQ(boxes.size(), 40u);
    for (std::size_t a = 0; a < boxes.size(); ++a) {
        EXPECT_GE(boxes[a][0], 0.0f);
        EXPECT_GE(boxes[a][1], 0.0f);
        EXPECT_LE(boxes[a][2], 1.0f);
        EXPECT_LE(boxes[a][3], 1.0f);
        for (std::size_t b = a + 1; b < boxes.size(); ++b) {
            const bool apart = boxes[a][2] <= boxes[b][0] || boxes[b][2] <= boxes[a][0] || boxes[a][3] <= boxes[b][1] ||
                               boxes[b][3] <= boxes[a][1];
            EXPECT_TRUE(apart) << a << " overlaps " << b;
        }
    }
    // One texel density: a strand twice as long, its island twice as tall (v runs along it).
    const float tall3 = boxes[0][3] - boxes[0][1], tall5 = boxes[2][3] - boxes[2][1];  // 3 and 5 points
    EXPECT_NEAR(tall5 / tall3, 2.0f, 0.15f);  // (each tube's closed tip: a little more area)
    // Filled: the islands take a good share of the tile.
    double used = 0.0;
    for (const auto& b : boxes) used += static_cast<double>(b[2] - b[0]) * (b[3] - b[1]);
    EXPECT_GT(used, 0.3);
}

TEST(MeshUvLayout, UdimsFollowTheAttributesOrderAcrossTheRange) {
    const StrandSet strands = mixedStrands(200);
    StrandMeshOptions o = strandMeshOptionsFrom("strands");
    o.uv = meshUvLayoutFromJson(R"({"mode": "udim", "from": 1011, "to": 1014, "by": ["scales.bulge"]})");
    ASSERT_EQ(o.uv.mode, MeshUvLayout::Mode::Udim);
    ASSERT_EQ(o.uv.by.size(), 1u);
    // The values: the strands' order reversed (the last strand first).
    auto keys = std::make_shared<std::unordered_map<std::uint64_t, std::vector<float>>>();
    for (std::size_t k = 0; k < strands.strandCount(); ++k) (*keys)[strands.ids()[k]] = {-static_cast<float>(k)};
    o.uv.keys = keys;
    const StrandMesh m = buildStrandMesh(strands, nullptr, o);
    EXPECT_GE(m.uvReport.tiles, 2);
    EXPECT_LE(m.uvReport.tiles, 4);
    const auto boxes = pieceBoxes(m);
    // Each island in one UDIM of 1011-1014 (u 0-4, v 1-2: the second row), the highest values first
    // (what the attribute raises, a bulge painted: the first UDIMs): a later strand (a lower value)
    // never in an earlier UDIM than an earlier one.
    auto udim = [&](std::size_t p) {
        const int col = static_cast<int>(std::floor(boxes[p][0])), row = static_cast<int>(std::floor(boxes[p][1]));
        EXPECT_EQ(col, static_cast<int>(std::floor(boxes[p][2] - 1e-6f)));
        return 1001 + col + 10 * row;
    };
    for (std::size_t p = 0; p < boxes.size(); ++p) {
        EXPECT_GE(udim(p), 1011);
        EXPECT_LE(udim(p), 1014);
        if (p > 0) EXPECT_GE(udim(p), udim(p - 1));
    }
    EXPECT_EQ(udim(0), 1011);
}

TEST(MeshUvLayout, PaddingSpacesUdimsAsItDoesATile) {
    // The space round each island, in UDIMs as in one tile: the padding's (in a 4K map's pixels).
    const StrandSet strands = mixedStrands(120);
    auto keys = std::make_shared<std::unordered_map<std::uint64_t, std::vector<float>>>();
    // (Two grouped attributes, three kinds in three UDIMs: a few bulged, a few of another variant.)
    for (std::size_t k = 0; k < strands.strandCount(); ++k) (*keys)[strands.ids()[k]] = {k % 9 == 0 ? 1.0f : 0.0f, k % 7 == 1 ? 1.0f : 0.0f};
    auto nearest = [&](const char* mode, int padding) {
        StrandMeshOptions o = strandMeshOptionsFrom("strands");
        o.uv = meshUvLayoutFromJson(std::string(R"({"mode": ")") + mode +
                                    R"(", "from": 1001, "to": 1003, "by": ["scales.bulge", "scales.variant"], "padding": )" + std::to_string(padding) +
                                    "}");
        o.uv.keys = keys;
        const StrandMesh m = buildStrandMesh(strands, nullptr, o);
        const auto boxes = pieceBoxes(m);
        float gap = 1.0f;  // the least space beside an island: to a tile's edge or another island
        for (std::size_t a = 0; a < boxes.size(); ++a) {
            const float tu = std::floor(boxes[a][0]), tv = std::floor(boxes[a][1]);
            gap = std::min({gap, boxes[a][0] - tu, boxes[a][1] - tv, tu + 1.0f - boxes[a][2], tv + 1.0f - boxes[a][3]});
            for (std::size_t b = 0; b < boxes.size(); ++b) {
                if (a == b) continue;
                const float du = std::max(boxes[b][0] - boxes[a][2], boxes[a][0] - boxes[b][2]);
                const float dv = std::max(boxes[b][1] - boxes[a][3], boxes[a][1] - boxes[b][3]);
                gap = std::min(gap, std::max(du, dv));
            }
        }
        return gap;
    };
    for (const char* mode : {"tile", "udim"}) {
        EXPECT_LT(nearest(mode, 0), 0.5f * 64.0f / 4096.0f) << mode;
        EXPECT_GT(nearest(mode, 64), 0.9f * 64.0f / 4096.0f) << mode;
    }
}

TEST(MeshUvLayout, AStrictAttributesScalesNeverShareAUdimWithOthers) {
    // Every third strand a bulged one (value 1, the rest 0), across four UDIMs.
    const StrandSet strands = mixedStrands(120);
    auto keys = std::make_shared<std::unordered_map<std::uint64_t, std::vector<float>>>();
    for (std::size_t k = 0; k < strands.strandCount(); ++k) (*keys)[strands.ids()[k]] = {k % 3 == 0 ? 1.0f : 0.0f};
    auto udimsOf = [&](bool strict) {
        StrandMeshOptions o = strandMeshOptionsFrom("strands");
        o.uv = meshUvLayoutFromJson(strict ? R"({"mode": "udim", "from": 1001, "to": 1004, "by": ["scales.bulge"]})"
                                           : R"({"mode": "udim", "from": 1001, "to": 1004, "by": ["scales.bulge"], "strict": [false]})");
        EXPECT_EQ(o.uv.strictAt(0), strict);
        o.uv.keys = keys;
        const StrandMesh m = buildStrandMesh(strands, nullptr, o);
        const auto boxes = pieceBoxes(m);
        EXPECT_EQ(boxes.size(), strands.strandCount());
        std::map<int, std::set<bool>> kinds;  // UDIM -> bulged or not, of its islands
        for (std::size_t p = 0; p < boxes.size(); ++p) {
            kinds[1001 + static_cast<int>(std::floor(boxes[p][0])) + 10 * static_cast<int>(std::floor(boxes[p][1]))].insert(p % 3 == 0);
        }
        return kinds;
    };
    const auto strict = udimsOf(true);
    EXPECT_GE(strict.size(), 2u);
    for (const auto& [udim, kinds] : strict) EXPECT_EQ(kinds.size(), 1u) << "UDIM " << udim << " mixes them";
    // Not strict: packed by value alone, the tile where the two meet takes both.
    std::size_t mixed = 0;
    for (const auto& [udim, kinds] : udimsOf(false)) mixed += kinds.size() > 1;
    EXPECT_GE(mixed, 1u);
    // The switch as the node keeps it (on unless turned off).
    const std::string graph = R"({"nodes": [{"name": "toMesh", "type": "ToMesh", "params": {"uvMode": "udim",
        "udimAttributes": 2, "udimBy1": "scales.bulge", "udimBy2": "scales.size", "udimStrict2": false}}], "connections": []})";
    const MeshUvLayout l = meshUvLayoutFromJson(meshUvSettingsJson(graph, "toMesh"));
    EXPECT_TRUE(l.strictAt(0));
    EXPECT_FALSE(l.strictAt(1));
}

TEST(MeshUvLayout, KeepLeavesTheUvsAndTheSettingsAreTakenAsApplied) {
    const StrandSet strands = mixedStrands(5);
    const StrandMesh kept = buildStrandMesh(strands, nullptr, strandMeshOptionsFrom("strands"));
    EXPECT_TRUE(kept.uvReport.text.empty());
    EXPECT_EQ(meshUvLayoutFromJson("").mode, MeshUvLayout::Mode::Keep);
    EXPECT_EQ(meshUvLayoutFromJson(R"({"mode": "keep"})").hash(), 0u);
    EXPECT_NE(meshUvLayoutFromJson(R"({"mode": "tile"})").hash(), meshUvLayoutFromJson(R"({"mode": "udim"})").hash());
    // A node's settings as the buttons take them: the attributes shown, in order, the To past From
    // never before it.
    const std::string graph = R"({"nodes": [{"name": "toMesh", "type": "ToMesh", "params": {"uvMode": "udim",
        "udimFrom": 1005, "udimTo": 1002, "padding": 8, "udimAttributes": 2, "udimBy1": "scales.bulge",
        "udimBy2": "scales.size", "udimBy3": "scales.gap"}}], "connections": []})";
    const MeshUvLayout l = meshUvLayoutFromJson(meshUvSettingsJson(graph, "toMesh"));
    EXPECT_EQ(l.mode, MeshUvLayout::Mode::Udim);
    EXPECT_EQ(l.from, 1005);
    EXPECT_EQ(l.to, 1005);
    EXPECT_EQ(l.resolution, 4096);  // (the padding is in a 4K map's pixels)
    EXPECT_EQ(l.padding, 8);
    EXPECT_EQ(l.by, (std::vector<std::string>{"scales.bulge", "scales.size"}));
    EXPECT_EQ(meshUvSettingsJson(graph, "gone"), "");
    // Applying a layout makes the mesh anew (its UVs), for scales too: never only its points moved.
    for (const char* make : {"strands", "scales"}) {
        StrandMeshOptions o = strandMeshOptionsFrom(make);
        const std::uint64_t before = strandMeshTopologyKey(strands, o);
        o.uv = meshUvLayoutFromJson(R"({"mode": "tile"})");
        EXPECT_NE(strandMeshTopologyKey(strands, o), before) << make;
    }
}

TEST(MeshUvLayout, TheAttributesAreTheUpstreamNodesMappableParams) {
    const std::string graph = R"({"nodes": [{"name": "scatter", "type": "Scatter", "params": {}},
        {"name": "scales", "type": "Scales", "params": {}}, {"name": "toMesh", "type": "ToMesh", "params": {}},
        {"name": "after", "type": "Width", "params": {}}],
        "connections": [{"from": "scatter", "to": "scales", "input": "strands"},
                        {"from": "scales", "to": "toMesh", "input": "strands"},
                        {"from": "toMesh", "to": "after", "input": "strands"}]})";
    const std::string text = meshUvAttributesJson(graph, "toMesh");
    EXPECT_NE(text.find(R"("key":"scales.bulge")"), std::string::npos) << text;
    EXPECT_NE(text.find(R"("label":"Scales: Bulge")"), std::string::npos) << text;
    EXPECT_NE(text.find("scatter."), std::string::npos);
    EXPECT_EQ(text.find("after."), std::string::npos);  // (downstream: not the mesh's)
    EXPECT_LT(text.find("scales."), text.find("scatter."));  // nearest first
    EXPECT_EQ(meshUvAttributesJson(graph, "nope"), "[]");
}
