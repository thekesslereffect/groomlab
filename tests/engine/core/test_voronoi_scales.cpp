// SPDX-License-Identifier: Apache-2.0
// Voronoi scales (voronoi_scales.h, the Scales node's shape voronoi) and plates sized by the node
// (sizeBy node: its own length and breadth, no Width or Transform upstream).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>

#include "groomlab/graph.h"
#include "groomlab/map_ref.h"
#include "groomlab/operators.h"
#include "groomlab/parts.h"
#include "groomlab/scales.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

constexpr double kSphereArea = 4.0 * 3.14159265 * 25.0;

// Scatter on `skin` (a sphere of radius 5 unless given), combed along `comb`, a color, then Scales.
struct CellGraph {
    Graph g;
    ExternalInputs ext;
    MeshPtr skin;
    NodeId scatter = 0, scales = 0, bend = 0, color = 0;

    explicit CellGraph(double density = 3.0, MeshPtr mesh = test::makeSphere(64, 128, 5.0f), Vec3f comb = {0, -1, 0})
        : skin(std::move(mesh)) {
        ext.set("scalp", skin, skin->surfaceHash());
        const NodeId scalp = g.addNode(op::kScalp);
        scatter = g.addNode(op::kScatter);
        g.node(scatter).params().set("density", density);
        g.node(scatter).params().set("length", 0.5);
        bend = g.addNode(op::kBend);
        g.node(bend).params().set("angle", 180.0);
        g.node(bend).params().set("end", 0.0);
        g.node(bend).params().set("along", std::string("direction"));
        g.node(bend).params().set("direction", comb);
        color = g.addNode(op::kHairColor);
        scales = g.addNode(op::kScales);
        auto& p = params();
        p.set("shape", std::string("voronoi"));
        p.set("scaleRandom", 0.0);
        g.connect(scalp, scatter, 0);
        g.connect(scatter, bend, 0);
        g.connect(bend, color, 0);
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

// Whether a triangle of the mesh faces into the skin below (`up`: the skin's outward normal there).
bool facesDown(const ScaleMesh& mesh, std::uint32_t t, const std::function<Vec3f(const Vec3f&)>& up) {
    const Vec3f& a = mesh.points[mesh.triangles[3 * t]];
    const Vec3f& b = mesh.points[mesh.triangles[3 * t + 1]];
    const Vec3f& c = mesh.points[mesh.triangles[3 * t + 2]];
    const Vec3f n = (b - a).cross(c - a);
    return n.length() > 0.0f && n.normalized().dot(up((a + b + c) / 3.0f)) < -0.7f;
}

Vec3f sphereUp(const Vec3f& p) { return p.normalized(); }
Vec3f planeUp(const Vec3f&) { return {0, 1, 0}; }

// Each cell's footprint on the skin: the area of its underside.
std::vector<double> footprints(const ScaleMesh& mesh, const std::function<Vec3f(const Vec3f&)>& up = sphereUp) {
    std::vector<double> out(mesh.scales.size(), 0.0);
    for (std::size_t k = 0; k < mesh.scales.size(); ++k) {
        const ScaleMesh::Scale& sc = mesh.scales[k];
        for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
            if (!facesDown(mesh, t, up)) continue;
            const Vec3f& a = mesh.points[mesh.triangles[3 * t]];
            const Vec3f& b = mesh.points[mesh.triangles[3 * t + 1]];
            const Vec3f& c = mesh.points[mesh.triangles[3 * t + 2]];
            out[k] += 0.5 * (b - a).cross(c - a).length();
        }
    }
    return out;
}

double total(const std::vector<double>& v) {
    double sum = 0.0;
    for (const double a : v) sum += a;
    return sum;
}

TEST(VoronoiScales, CellsTileTheSkinTightWithTheirGaps) {
    CellGraph cg;
    cg.params().set("gap", 0.0);
    cg.params().set("thickness", 0.2);
    const auto mesh = cg.mesh();
    ASSERT_TRUE(mesh);
    const StrandsPtr s = cg.eval();
    // About a cell per strand at size 1.
    const double perStrand = static_cast<double>(mesh->scales.size()) / static_cast<double>(s->strandCount());
    EXPECT_GT(perStrand, 0.5);
    EXPECT_LT(perStrand, 1.5);
    const double covered = total(footprints(*mesh));
    EXPECT_NEAR(covered / kSphereArea, 1.0, 0.08);  // the cells cover the skin, none over another

    // A gap of 0.2 of the distance between neighbours leaves about (1 - 0.2)^2 of it covered.
    cg.params().set("gap", 0.2);
    const auto gapped = cg.mesh();
    EXPECT_NEAR(total(footprints(*gapped)) / covered, 0.64, 0.08);
    // Never inside the skin; standing off it by about the thickness.
    float highest = 0.0f;
    for (const Vec3f& p : gapped->points) {
        EXPECT_GT(p.length(), 5.0f - 0.02f);
        highest = std::max(highest, p.length() - 5.0f);
    }
    EXPECT_GT(highest, 0.02f);
}

TEST(VoronoiScales, SizeSetsTheCellsSpacingEverywhere) {
    CellGraph cg;
    cg.params().set("gap", 0.0);
    const std::size_t one = cg.mesh()->scales.size();
    cg.params().set("size", 2.0);
    const auto large = cg.mesh();
    const double quarter = static_cast<double>(large->scales.size()) / static_cast<double>(one);
    EXPECT_GT(quarter, 0.15);
    EXPECT_LT(quarter, 0.4);
    EXPECT_NEAR(total(footprints(*large)) / kSphereArea, 1.0, 0.1);  // still tight: larger cells
    cg.params().set("size", 0.5);
    const double four = static_cast<double>(cg.mesh()->scales.size()) / static_cast<double>(one);
    EXPECT_GT(four, 2.5);
    EXPECT_LT(four, 5.0);

    // Twice the size on the upper half (a map): larger cells there, fewer of them.
    MapRef size;
    size.source = MapRef::Source::Expression;
    size.name = "$ny > 0 ? 1 : 0";
    size.min = 1.0f;
    size.max = 2.0f;
    cg.params().set("size", size);
    const auto mapped = cg.mesh();
    ASSERT_TRUE(mapped);
    const std::vector<double> area = footprints(*mapped);
    double upper = 0.0, lower = 0.0;
    std::size_t nu = 0, nl = 0;
    for (std::size_t k = 0; k < mapped->scales.size(); ++k) {
        const float y = mapped->scales[k].origin.y;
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
    EXPECT_GT((upper / nu) / (lower / nl), 2.5);
    EXPECT_LT(nu, nl / 2);
}

TEST(VoronoiScales, CellsStayInsideTheSkinsOpenEdges) {
    // A 10 x 10 sheet (x and z from 0 to 10, +y up), combed along -z.
    CellGraph cg(3.0, test::makePlane(8, 10.0f), Vec3f{0, 0, -1});
    cg.params().set("gap", 0.1);
    for (const double size : {1.0, 2.0}) {
        cg.params().set("size", size);
        const auto mesh = cg.mesh();
        ASSERT_TRUE(mesh);
        for (const Vec3f& p : mesh->points) {
            ASSERT_GE(p.x, -1e-3f) << size;
            ASSERT_LE(p.x, 10.0f + 1e-3f) << size;
            ASSERT_GE(p.z, -1e-3f) << size;
            ASSERT_LE(p.z, 10.0f + 1e-3f) << size;
        }
        // Up to the edges: the sheet covered as tightly as the gaps leave it (no strip left bare).
        EXPECT_GT(total(footprints(*mesh, planeUp)) / 100.0, 0.7) << size;
    }
}

// The largest turn between an underside's outline edges, per cell (its ring before its middle).
std::vector<float> sharpestCorners(const ScaleMesh& mesh) {
    std::vector<float> out;
    for (const ScaleMesh::Scale& sc : mesh.scales) {
        // The underside is the cell's last fan: its triangles all hold its middle, the last vertex.
        const std::uint32_t middle = sc.firstVertex + sc.vertexCount - 1;
        std::uint32_t ringSize = 0;
        for (std::uint32_t t = sc.firstTriangle + sc.triangleCount; t-- > sc.firstTriangle;) {
            const std::uint32_t* tri = &mesh.triangles[3 * t];
            if (tri[0] != middle && tri[1] != middle && tri[2] != middle) break;
            ++ringSize;
        }
        if (ringSize < 3) continue;
        const std::uint32_t first = sc.firstVertex + sc.vertexCount - 1 - ringSize;
        float worst = 0.0f;
        for (std::uint32_t k = 0; k < ringSize; ++k) {
            const Vec3f& a = mesh.points[first + (k + ringSize - 1) % ringSize];
            const Vec3f& b = mesh.points[first + k];
            const Vec3f& c = mesh.points[first + (k + 1) % ringSize];
            const Vec3f u = b - a, v = c - b;
            if (u.length() <= 0.0f || v.length() <= 0.0f) continue;
            worst = std::max(worst, std::acos(std::clamp(u.normalized().dot(v.normalized()), -1.0f, 1.0f)) * 57.29578f);
        }
        out.push_back(worst);
    }
    return out;
}

TEST(VoronoiScales, SmoothCornersAtOneLeaveNoCornerSharp) {
    CellGraph cg;
    cg.params().set("smoothCorners", 0.0);
    float sharp = 0.0f;
    for (const float a : sharpestCorners(*cg.mesh())) sharp = std::max(sharp, a);
    EXPECT_GT(sharp, 60.0f);  // Voronoi corners
    cg.params().set("smoothCorners", 1.0);
    const std::vector<float> smooth = sharpestCorners(*cg.mesh());
    ASSERT_FALSE(smooth.empty());
    for (const float a : smooth) EXPECT_LT(a, 45.0f);  // every cell, short edges merged first
}

TEST(VoronoiScales, BulgeLeanTiltsTheWholeScaleDownTheFlow) {
    CellGraph cg;
    cg.params().set("bulge", 2.0);
    cg.params().set("bevel", 0.0);
    // Each cell's peak (its vertex farthest off the skin, a sphere of radius 5): how far along the
    // flow from its middle and how high, in cell radii (means); and how far its foot moved.
    auto leanOf = [&](double lean, double* height, double* foot) {
        cg.params().set("bulgeLean", lean);
        const auto mesh = cg.mesh();
        double along = 0.0, high = 0.0, moved = 0.0;
        for (const ScaleMesh::Scale& sc : mesh->scales) {
            Vec3f peak = mesh->points[sc.firstVertex];
            float back = 1e9f;  // the foot's farthest point against the flow (it stays put)
            for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) {
                const Vec3f& q = mesh->points[v];
                if (q.length() > peak.length()) peak = q;
                if (q.length() < 5.0f + 1e-3f) back = std::min(back, (q - sc.origin).dot(sc.y.normalized()));
            }
            along += (peak - sc.origin).dot(sc.y.normalized()) / sc.y.length();
            high += (peak.length() - 5.0f) / sc.y.length();
            moved += back / sc.y.length();
        }
        const double n = static_cast<double>(mesh->scales.size());
        *height = high / n;
        *foot = moved / n;
        return along / n;
    };
    double upright = 0.0, lying = 0.0, foot0 = 0.0, foot1 = 0.0;
    EXPECT_NEAR(leanOf(0.0, &upright, &foot0), 0.0, 0.05);
    // At 1 the whole scale tilted down the flow about its foot, nearly lying on the skin: its peak
    // far along the flow and low, its foot where it was.
    EXPECT_GT(leanOf(1.0, &lying, &foot1), 0.8);
    EXPECT_LT(lying, 0.35 * upright);
    EXPECT_NEAR(foot1, foot0, 0.05);
}

TEST(VoronoiScales, BevelSoftensTheTopEdgeNoBevelKeepsItSharp) {
    CellGraph cg;
    cg.params().set("thickness", 0.4);
    // Two vertices of a cell at one place above the skin with normals apart: a hard edge.
    auto hardEdges = [&](double bevel) {
        cg.params().set("bevel", bevel);
        const auto mesh = cg.mesh();
        std::size_t hard = 0;
        for (const ScaleMesh::Scale& sc : mesh->scales) {
            for (std::uint32_t a = sc.firstVertex; a < sc.firstVertex + sc.vertexCount; ++a) {
                if (mesh->points[a].length() < 5.0f + 1e-3f) continue;  // the underside's edge
                for (std::uint32_t b = a + 1; b < sc.firstVertex + sc.vertexCount; ++b) {
                    if ((mesh->points[a] - mesh->points[b]).length() < 1e-6f && mesh->normals[a].dot(mesh->normals[b]) < 0.9f) ++hard;
                }
            }
        }
        return hard;
    };
    EXPECT_GT(hardEdges(0.0), 0u);
    EXPECT_EQ(hardEdges(0.5), 0u);
}

TEST(VoronoiScales, PartsAreBordersTheCellsGrowAlong) {
    // A 10 x 10 sheet (x and z from 0 to 10, +y up), a part along z at x = 5 right across it.
    CellGraph cg(3.0, test::makePlane(8, 10.0f), Vec3f{0, 0, -1});
    cg.params().set("gap", 0.1);
    std::vector<Vec3f> line;
    for (int k = 0; k <= 40; ++k) line.push_back({5.0f, 0.0f, -0.5f + 11.0f * static_cast<float>(k) / 40.0f});
    PartSet set;
    set.parts.push_back(PartSet::fromPoints("mid", line, *cg.skin));
    const auto lines = std::make_shared<const PartLines>(set, *cg.skin);
    cg.ext.set("parts", PartsPtr(lines), lines->contentHash());
    // How many cells cross the line, and how many line it (within a twentieth of a unit).
    auto count = [&](std::size_t* crossing, std::size_t* lining) {
        const auto mesh = cg.mesh();
        ASSERT_TRUE(mesh);
        *crossing = *lining = 0;
        for (const ScaleMesh::Scale& sc : mesh->scales) {
            float lo = 1e9f, hi = -1e9f, nearest = 1e9f;
            for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) {
                lo = std::min(lo, mesh->points[v].x);
                hi = std::max(hi, mesh->points[v].x);
                nearest = std::min(nearest, std::abs(mesh->points[v].x - 5.0f));
            }
            *crossing += lo < 5.0f - 1e-3f && hi > 5.0f + 1e-3f;
            *lining += nearest < 0.05f;
        }
    };
    std::size_t crossing = 0, lining = 0;
    count(&crossing, &lining);
    EXPECT_EQ(crossing, 0u);  // no cell across the part
    EXPECT_GT(lining, 20u);   // a row along each side of it (about 17 cells long each at this density)
    cg.params().set("respectParts", false);
    count(&crossing, &lining);
    EXPECT_GT(crossing, 5u);  // without: cells across it
}

TEST(VoronoiScales, TheDomeHasNoCreasesFromItsCorners) {
    CellGraph cg;
    cg.params().set("thickness", 0.3);
    cg.params().set("bulge", 2.0);
    cg.params().set("bevel", 0.0);
    cg.params().set("bulgeLean", 0.0);
    cg.params().set("smoothCorners", 0.0);  // the sharpest outlines
    const auto mesh = cg.mesh();
    ASSERT_TRUE(mesh);
    // The dome's upper half (over the skin, a sphere of radius 5, more than the wall and half the
    // bulge: 0.8 of the cell's radius) turns smoothly: no two of its triangles sharing an edge
    // meet at a crease.
    float worst = 0.0f;
    for (const ScaleMesh::Scale& sc : mesh->scales) {
        const float rho = sc.x.length();
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<Vec3f>> faces;
        for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
            const std::uint32_t* tri = &mesh->triangles[3 * t];
            bool high = true;
            for (int j = 0; j < 3; ++j) high = high && mesh->points[tri[j]].length() - 5.0f > 0.8f * rho;
            if (!high) continue;
            const Vec3f n = (mesh->points[tri[1]] - mesh->points[tri[0]]).cross(mesh->points[tri[2]] - mesh->points[tri[0]]);
            if (n.length() <= 0.0f) continue;
            for (int j = 0; j < 3; ++j) faces[std::minmax(tri[j], tri[(j + 1) % 3])].push_back(n.normalized());
        }
        for (const auto& [edge, normals] : faces) {
            if (normals.size() != 2) continue;
            worst = std::max(worst, std::acos(std::clamp(normals[0].dot(normals[1]), -1.0f, 1.0f)) * 57.29578f);
        }
    }
    EXPECT_GT(worst, 0.0f);
    EXPECT_LT(worst, 25.0f);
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
    EXPECT_GT(onLine, 5u);       // the center line made of cells sitting on it
    EXPECT_EQ(mirrored, sided);  // every other cell has its mirror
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
        EXPECT_GT(total(footprints(*other)), 0.5 * kSphereArea) << type;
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

// The top's triangles facing into the skin (all three corners above it: the walls' feet and the
// underside left out): where loops of the top cross each other.
std::size_t foldedTop(const ScaleMesh& mesh, const std::function<float(const Vec3f&)>& height,
                      const std::function<Vec3f(const Vec3f&)>& up) {
    std::size_t folded = 0;
    for (std::size_t t = 0; t < mesh.triangles.size() / 3; ++t) {
        const std::uint32_t* tri = &mesh.triangles[3 * t];
        bool high = true;
        for (int j = 0; j < 3; ++j) high = high && height(mesh.points[tri[j]]) > 1e-4f;
        if (!high) continue;
        const Vec3f a = mesh.points[tri[0]], b = mesh.points[tri[1]], c = mesh.points[tri[2]];
        const Vec3f n = (b - a).cross(c - a);
        if (n.length() > 1e-12f && n.normalized().dot(up((a + b + c) / 3.0f)) < -0.05f) ++folded;
    }
    return folded;
}

TEST(VoronoiScales, NoLoopsCrossInCellsBentRoundAPart) {
    // A winding part and a short one ending in the sheet: cells bent round them, whose rounded
    // corners once left no middle seeing the whole outline (the dome's rings crossing it).
    for (const char* type : {"classic", "stretched"}) {
        for (const double corners : {0.4, 1.0}) {
            CellGraph cg(3.0, test::makePlane(8, 10.0f), Vec3f{0, 0, -1});
            std::vector<Vec3f> winding, shortLine;
            for (int k = 0; k <= 60; ++k) {
                const float t = static_cast<float>(k) / 60.0f;
                winding.push_back({5.0f + 2.5f * std::sin(6.0f * t), 0.0f, -0.5f + 11.0f * t});
            }
            for (int k = 0; k <= 30; ++k) {
                const float t = static_cast<float>(k) / 30.0f;
                shortLine.push_back({1.0f + 4.0f * t, 0.0f, 3.0f + t});
            }
            PartSet set;
            set.parts.push_back(PartSet::fromPoints("winding", winding, *cg.skin));
            set.parts.push_back(PartSet::fromPoints("short", shortLine, *cg.skin));
            const auto lines = std::make_shared<const PartLines>(set, *cg.skin);
            cg.ext.set("parts", PartsPtr(lines), lines->contentHash());
            auto& p = cg.params();
            p.set("cellType", std::string(type));
            p.set("smoothCorners", corners);
            p.set("bulge", 2.0);
            p.set("bulgeLean", 0.0);  // (a lean tilts the whole scale: its front then rightly faces down)
            p.set("bevel", 0.6);
            p.set("thickness", 0.3);
            const auto mesh = cg.mesh();
            ASSERT_TRUE(mesh);
            EXPECT_GT(mesh->scales.size(), 100u);
            EXPECT_EQ(foldedTop(*mesh, [](const Vec3f& q) { return q.y; }, planeUp), 0u) << type << " corners " << corners;
        }
    }
}

TEST(VoronoiScales, CenterLineAtOneIsOneRowOfCellsAtAnySize) {
    for (const double size : {0.5, 1.0, 2.5}) {
        CellGraph cg;
        auto& p = cg.params();
        p.set("symmetry", true);
        p.set("symmetryAxis", std::string("x"));
        p.set("centerLine", 1.0);
        p.set("size", size);
        p.set("gap", 0.0);
        p.set("smoothCorners", 0.0);
        const auto mesh = cg.mesh();
        ASSERT_TRUE(mesh);
        // Off the line, no cell reaches the plane: a mirrored pair meeting across it would.
        std::size_t onLine = 0, reaching = 0;
        for (const ScaleMesh::Scale& sc : mesh->scales) {
            if (std::abs(sc.origin.x) < 0.02f * sc.x.length()) {
                ++onLine;
                continue;
            }
            float nearest = 1e9f;
            for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) nearest = std::min(nearest, std::abs(mesh->points[v].x));
            reaching += nearest < 0.05f * sc.x.length();
        }
        EXPECT_GT(onLine, 5u) << "size " << size;
        EXPECT_EQ(reaching, 0u) << "size " << size;
    }
}

TEST(VoronoiScales, UniformGapKeepsThePartsGapOneWidth) {
    // A part along z at x = 5 across the sheet, through cells of size 1 (z below 5) and 2.5 (above).
    CellGraph cg(3.0, test::makePlane(8, 10.0f), Vec3f{0, 0, -1});
    std::vector<Vec3f> line;
    for (int k = 0; k <= 40; ++k) line.push_back({5.0f, 0.0f, -0.5f + 11.0f * static_cast<float>(k) / 40.0f});
    PartSet set;
    set.parts.push_back(PartSet::fromPoints("mid", line, *cg.skin));
    const auto lines = std::make_shared<const PartLines>(set, *cg.skin);
    cg.ext.set("parts", PartsPtr(lines), lines->contentHash());
    auto& p = cg.params();
    MapRef size;
    size.source = MapRef::Source::Expression;
    size.name = "$z > 5 ? 1 : 0";
    size.min = 1.0f;
    size.max = 2.5f;
    p.set("size", size);
    p.set("gap", 0.0);
    p.set("partsGap", 0.3);
    // The gap where the cells are small and where they are large: the median, over the cells lining
    // the part there, of their nearest to it (each side's: half the gap).
    auto gaps = [&](float* small, float* large) {
        const auto mesh = cg.mesh();
        ASSERT_TRUE(mesh);
        std::vector<float> lo, hi;
        for (const ScaleMesh::Scale& sc : mesh->scales) {
            float nearest = 1e9f;
            for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) nearest = std::min(nearest, std::abs(mesh->points[v].x - 5.0f));
            if (nearest > 0.6f) continue;  // (not lining it)
            if (sc.origin.z > 0.5f && sc.origin.z < 4.0f) lo.push_back(nearest);
            if (sc.origin.z > 6.5f && sc.origin.z < 9.5f) hi.push_back(nearest);
        }
        ASSERT_GT(lo.size(), 3u);
        ASSERT_GT(hi.size(), 1u);
        std::sort(lo.begin(), lo.end());
        std::sort(hi.begin(), hi.end());
        *small = lo[lo.size() / 2];
        *large = hi[hi.size() / 2];
    };
    float small = 0.0f, large = 0.0f;
    gaps(&small, &large);
    EXPECT_GT(small, 0.01f);
    EXPECT_NEAR(large / small, 1.0f, 0.25f) << small << " " << large;
    p.set("partsGapUniform", false);  // a share of the distance across: wider by the larger cells
    gaps(&small, &large);
    EXPECT_GT(large / small, 1.6f) << small << " " << large;
}

TEST(VoronoiScales, LoopsSpreadEvenlyOverTheTopAndUpTheWall) {
    CellGraph cg;
    auto& p = cg.params();
    p.set("bevel", 0.0);
    p.set("bulge", 0.0);
    p.set("thickness", 0.3);
    // A flat top: its edges about one length, no ring of long quads round the peak's patch.
    {
        const auto mesh = cg.mesh();
        ASSERT_TRUE(mesh);
        std::vector<float> edges;
        for (const ScaleMesh::Scale& sc : mesh->scales) {
            float top = 0.0f;
            for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) top = std::max(top, mesh->points[v].length());
            for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
                const std::uint32_t* tri = &mesh->triangles[3 * t];
                bool onTop = true;
                for (int j = 0; j < 3; ++j) onTop = onTop && mesh->points[tri[j]].length() > top - 1e-3f * sc.x.length();
                if (!onTop) continue;
                for (int j = 0; j < 3; ++j) edges.push_back((mesh->points[tri[j]] - mesh->points[tri[(j + 1) % 3]]).length() / sc.x.length());
            }
        }
        ASSERT_FALSE(edges.empty());
        std::sort(edges.begin(), edges.end());
        // (a quad's diagonal is up to about 1.5 of its sides)
        EXPECT_LT(edges[edges.size() * 99 / 100] / edges[edges.size() / 2], 2.5f);
    }
    // A dome bulging high: its quads about one size from its edge to its peak (the loops spread
    // evenly up its slope, the peak's patch shrunk to its apex), none much longer than the rest.
    {
        p.set("bulge", 4.0);
        const auto mesh = cg.mesh();
        ASSERT_TRUE(mesh);
        std::vector<float> edges;
        for (const ScaleMesh::Scale& sc : mesh->scales) {
            const float rho = sc.x.length();
            for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
                const std::uint32_t* tri = &mesh->triangles[3 * t];
                bool onTop = true;  // (above the wall: thickness 0.3)
                for (int j = 0; j < 3; ++j) onTop = onTop && mesh->points[tri[j]].length() - 5.0f > 0.31f * rho;
                if (!onTop) continue;
                // Each quad's side up the slope: the longer edges of its triangles but the diagonal.
                std::array<float, 3> l{};
                for (int j = 0; j < 3; ++j) l[static_cast<std::size_t>(j)] = (mesh->points[tri[j]] - mesh->points[tri[(j + 1) % 3]]).length() / rho;
                std::sort(l.begin(), l.end());
                edges.push_back(l[1]);
            }
        }
        ASSERT_FALSE(edges.empty());
        std::sort(edges.begin(), edges.end());
        EXPECT_LT(edges[edges.size() * 99 / 100] / edges[edges.size() / 2], 2.0f);
        p.set("bulge", 0.0);
    }
    // A thicker wall, a higher dome: more loops.
    auto vertices = [&] { return cg.mesh()->points.size(); };
    const std::size_t thin = vertices();
    p.set("thickness", 1.0);
    const std::size_t thick = vertices();
    EXPECT_GT(thick, thin);
    p.set("bulge", 4.0);
    EXPECT_GT(vertices(), thick);
}

TEST(VoronoiScales, CellsRunAlongTheFlowAtTheirRootNotTheStrandsCurl) {
    // Combed down (-y) at the root, the strands' outer half then curled hard sideways (+x), as a
    // part or a Bend turns strands away: each cell still runs down the flow where it stands.
    CellGraph cg;
    const NodeId curl = cg.g.addNode(op::kBend);
    auto& b = cg.g.node(curl).params();
    b.set("angle", 90.0);
    b.set("start", 0.4);
    b.set("along", std::string("direction"));
    b.set("direction", Vec3f{1, 0, 0});
    cg.g.disconnect(cg.color, 0);
    cg.g.connect(cg.bend, curl, 0);
    cg.g.connect(curl, cg.color, 0);
    const auto mesh = cg.mesh();
    ASSERT_TRUE(mesh);
    int counted = 0, along = 0;
    for (const ScaleMesh::Scale& pl : mesh->scales) {
        const Vec3f n = pl.origin.normalized();
        Vec3f down = Vec3f{0, -1, 0} - n * (-n.y);
        if (down.length() < 0.5f || std::abs(n.y) > 0.6f) continue;  // (the poles: the comb lies along the normal)
        ++counted;
        if (pl.y.normalized().dot(down.normalized()) > 0.9f) ++along;
    }
    ASSERT_GT(counted, 20);
    EXPECT_GT(along, counted * 9 / 10);
}

}  // namespace
}  // namespace groomlab
