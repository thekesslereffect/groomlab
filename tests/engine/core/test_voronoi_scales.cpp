// SPDX-License-Identifier: Apache-2.0
// Voronoi scales (voronoi_scales.h, the Scales node's shape voronoi) and plates sized by the node
// (sizeBy node: its own length and breadth, no Width or Transform upstream).

#include <gtest/gtest.h>

#include <cmath>
#include <map>

#include "groomlab/graph.h"
#include "groomlab/map_ref.h"
#include "groomlab/operators.h"
#include "groomlab/scales.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

// Scatter on a sphere of radius 5, combed down it, a color, then Scales.
struct CellGraph {
    Graph g;
    ExternalInputs ext;
    MeshPtr skin;
    NodeId scatter = 0, scales = 0;

    explicit CellGraph(double density = 3.0) : skin(test::makeSphere(64, 128, 5.0f)) {
        ext.set("scalp", skin, skin->surfaceHash());
        const NodeId scalp = g.addNode(op::kScalp);
        scatter = g.addNode(op::kScatter);
        g.node(scatter).params().set("density", density);
        g.node(scatter).params().set("length", 0.5);
        const NodeId comb = g.addNode(op::kBend);
        g.node(comb).params().set("angle", 180.0);
        g.node(comb).params().set("end", 0.0);
        g.node(comb).params().set("along", std::string("direction"));
        g.node(comb).params().set("direction", Vec3f{0, -1, 0});
        const NodeId color = g.addNode(op::kHairColor);
        scales = g.addNode(op::kScales);
        auto& p = params();
        p.set("shape", std::string("voronoi"));
        p.set("scaleRandom", 0.0);
        g.connect(scalp, scatter, 0);
        g.connect(scatter, comb, 0);
        g.connect(comb, color, 0);
        g.connect(color, scales, 0);
    }
    ParamSet& params() { return g.node(scales).params(); }
    StrandsPtr eval() {
        EvalContext ctx;
        ctx.externals = &ext;
        return g.evaluateStrands(scales, ctx);
    }
    std::shared_ptr<const ScaleMesh> mesh() {
        const StrandsPtr s = eval();
        return buildScaleMesh(*s, skin);
    }
};

// Each cell's footprint on the skin: the area of its underside (the triangles facing into the skin).
std::vector<double> footprints(const ScaleMesh& mesh) {
    std::vector<double> out(mesh.scales.size(), 0.0);
    for (std::size_t k = 0; k < mesh.scales.size(); ++k) {
        const ScaleMesh::Scale& sc = mesh.scales[k];
        for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
            const Vec3f& a = mesh.points[mesh.triangles[3 * t]];
            const Vec3f& b = mesh.points[mesh.triangles[3 * t + 1]];
            const Vec3f& c = mesh.points[mesh.triangles[3 * t + 2]];
            const Vec3f n = (b - a).cross(c - a);
            const Vec3f up = (a + b + c) / 3.0f;
            if (n.length() > 0.0f && n.normalized().dot(up.normalized()) < -0.7f) out[k] += 0.5 * n.length();
        }
    }
    return out;
}

TEST(VoronoiScales, CellsTileTheSkinTightWithTheirGaps) {
    CellGraph cg;
    cg.params().set("gap", 0.0);
    cg.params().set("thickness", 0.2);
    const auto mesh = cg.mesh();
    ASSERT_TRUE(mesh);
    const StrandsPtr s = cg.eval();
    // One cell per strand (none outweighed: sizes all alike).
    EXPECT_EQ(mesh->scales.size(), s->strandCount());
    double covered = 0.0;
    for (const double a : footprints(*mesh)) covered += a;
    const double sphere = 4.0 * 3.14159265 * 25.0;
    EXPECT_NEAR(covered / sphere, 1.0, 0.08);  // the cells cover the skin, none over another

    // A gap of 0.2 of the distance between neighbours leaves about (1 - 0.2)^2 of it covered.
    cg.params().set("gap", 0.2);
    const auto gapped = cg.mesh();
    double less = 0.0;
    for (const double a : footprints(*gapped)) less += a;
    EXPECT_NEAR(less / covered, 0.64, 0.08);
    // Never inside the skin; standing off it by about the thickness.
    float highest = 0.0f;
    for (const Vec3f& p : gapped->points) {
        EXPECT_GT(p.length(), 5.0f - 0.02f);
        highest = std::max(highest, p.length() - 5.0f);
    }
    EXPECT_GT(highest, 0.02f);
}

TEST(VoronoiScales, LargerCellsTakeRoomFromSmallerOnes) {
    CellGraph cg;
    cg.params().set("gap", 0.0);
    // Twice the size on the upper half: their cells larger, the lower half's smaller.
    MapRef size;
    size.source = MapRef::Source::Expression;
    size.name = "$ny > 0 ? 1 : 0";
    size.min = 1.0f;
    size.max = 2.0f;
    cg.params().set("size", size);
    const auto mesh = cg.mesh();
    ASSERT_TRUE(mesh);
    const std::vector<double> area = footprints(*mesh);
    double upper = 0.0, lower = 0.0;
    std::size_t nu = 0, nl = 0;
    for (std::size_t k = 0; k < mesh->scales.size(); ++k) {
        const float y = mesh->scales[k].origin.y;
        if (y > 1.0f) {
            upper += area[k];
            ++nu;
        } else if (y < -1.0f) {
            lower += area[k];
            ++nl;
        }
    }
    ASSERT_GT(nu, 20u);
    ASSERT_GT(nl, 20u);
    EXPECT_GT((upper / nu) / (lower / nl), 1.0);  // (both halves' cells as many per area: the sizes alone)
}

TEST(VoronoiScales, SymmetryMirrorsOneSideOntoTheOther) {
    CellGraph cg;
    cg.params().set("symmetry", true);
    cg.params().set("symmetryAxis", std::string("x"));
    cg.params().set("centerLine", 1.0);
    const auto mesh = cg.mesh();
    ASSERT_TRUE(mesh);
    std::size_t mirrored = 0, onLine = 0, sided = 0;
    for (const ScaleMesh::Scale& a : mesh->scales) {
        if (std::abs(a.origin.x) < 0.05f) {
            ++onLine;
            continue;
        }
        ++sided;
        const Vec3f want{-a.origin.x, a.origin.y, a.origin.z};
        float nearest = 1e9f;
        for (const ScaleMesh::Scale& b : mesh->scales) nearest = std::min(nearest, (b.origin - want).length());
        if (nearest < 0.01f) {
            ++mirrored;
        } else {
            ADD_FAILURE() << "no mirror for the cell at " << a.origin.x << " " << a.origin.y << " " << a.origin.z << ": the nearest "
                          << nearest << " away";
        }
    }
    EXPECT_GT(onLine, 5u);                   // the center line made of cells sitting on it
    EXPECT_EQ(mirrored, sided);              // every other cell has its mirror
    // Affect 0: no symmetry, as scattered.
    cg.params().set("symmetryAffect", 0.0);
    const auto random = cg.mesh();
    std::size_t paired = 0;
    for (const ScaleMesh::Scale& a : random->scales) {
        const Vec3f want{-a.origin.x, a.origin.y, a.origin.z};
        for (const ScaleMesh::Scale& b : random->scales) {
            if (&a != &b && (b.origin - want).length() < 0.01f) ++paired;
        }
    }
    EXPECT_LT(paired, random->scales.size() / 20);
}

TEST(VoronoiScales, CellTypesAndRelaxMakeTilingsOfTheirOwnTheSameEveryTime) {
    CellGraph cg;
    const auto classic = cg.mesh();
    ASSERT_TRUE(classic);
    const auto again = cg.mesh();
    EXPECT_EQ(classic->points.size(), again->points.size());
    EXPECT_TRUE(classic->points == again->points);
    for (const char* type : {"stretched", "organic"}) {
        cg.params().set("cellType", std::string(type));
        const auto other = cg.mesh();
        ASSERT_TRUE(other) << type;
        EXPECT_FALSE(other->points == classic->points) << type;
        double covered = 0.0;
        for (const double a : footprints(*other)) covered += a;
        EXPECT_GT(covered, 0.5 * 4.0 * 3.14159265 * 25.0) << type;
    }
    cg.params().set("cellType", std::string("classic"));
    cg.params().set("relax", 1.0);
    const auto relaxed = cg.mesh();
    // Relaxed cells are more alike in size.
    auto spread = [](const std::vector<double>& a) {
        double mean = 0.0, var = 0.0;
        for (const double v : a) mean += v;
        mean /= static_cast<double>(a.size());
        for (const double v : a) var += (v - mean) * (v - mean);
        return std::sqrt(var / static_cast<double>(a.size())) / mean;
    };
    EXPECT_LT(spread(footprints(*relaxed)), 0.7 * spread(footprints(*classic)));
}

TEST(Scales, SizedByTheNodeAlone) {
    CellGraph cg;
    auto& p = cg.params();
    p.set("shape", std::string("plates"));
    p.set("sizeBy", std::string("node"));
    p.set("plateLength", 0.8);
    p.set("breadth", 0.3);
    p.set("size", 1.5);
    const StrandsPtr s = cg.eval();
    const auto placed = s->instances()->resolve(*s, cg.skin.get());
    ASSERT_FALSE(placed.empty());
    for (const auto& pl : placed) {
        EXPECT_NEAR(pl.y.length(), 1.2f, 1e-4f);   // size times the length, whatever the strand's
        EXPECT_NEAR(pl.x.length(), 0.45f, 1e-4f);  // and times the breadth, whatever its width
    }
}

}  // namespace
}  // namespace groomlab
