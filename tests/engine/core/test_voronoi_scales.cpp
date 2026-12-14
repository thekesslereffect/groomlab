// SPDX-License-Identifier: Apache-2.0
// Voronoi scales (voronoi_scales.h, the Scales node's shape voronoi) and plates sized by the node
// (sizeBy node: its own length and breadth, no Width or Transform upstream).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <tuple>

#include <nlohmann/json.hpp>

#include "groomlab/graph.h"
#include "groomlab/groom.h"
#include "groomlab/groom_session.h"
#include "groomlab/map_ref.h"
#include "groomlab/operators.h"
#include "groomlab/parts.h"
#include "groomlab/plate_uvs.h"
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

TEST(VoronoiScales, CellsAtPartsThatEndBesideOthersStayApartAndOffThem) {
    // A test scene's groom (issues 183, 186; tests/data/scales/parts_ends_plane.json): Voronoi
    // scales on a plane, large cells, parts closer together than a cell, some ending beside
    // another, Uniform Gap. Once cells were cut by the parts and left holes or slits at their ends;
    // now the parts are the cells' edges: no cell over one, none overlapping another.
    std::ifstream in(std::string(GROOMLAB_TEST_DATA) + "/scales/parts_ends_plane.json");
    ASSERT_TRUE(in.good());
    const nlohmann::json fx = nlohmann::json::parse(in);
    std::vector<Vec3f> points;
    for (const auto& q : fx["points"]) points.push_back({q[0].get<float>(), q[1].get<float>(), q[2].get<float>()});
    std::vector<ScalpMesh::Triangle> triangles;
    for (int r = 0; r < 10; ++r) {
        for (int c = 0; c < 10; ++c) {
            const int i = r * 11 + c;
            triangles.push_back({i, i + 1, i + 11});
            triangles.push_back({i + 11, i + 1, i + 12});
        }
    }
    auto skin = std::make_shared<ScalpMesh>(points, triangles);
    skin->setPolygons(std::vector<std::int32_t>(100, 2));
    for (const auto& [name, perPoint] : fx["colorSets"].items()) {
        std::vector<ScalpMesh::Color> corners;
        for (const auto& t : triangles) {
            for (const auto v : {t[0], t[1], t[2]}) {
                const auto& c = perPoint[static_cast<std::size_t>(v)];
                corners.push_back({c[0].get<float>(), c[1].get<float>(), c[2].get<float>(), c[3].get<float>()});
            }
        }
        skin->setCornerColors(name, std::move(corners));
    }
    GroomData d;
    d.graphJson = fx["graph"].dump();
    d.partsJson = fx["parts"].dump();
    d.flowJson = fx["flow"].dump();
    d.scalp = skin;
    GroomSession session(d);
    session.setScalpMapsJson(fx["maps"].dump());
    const ViewResult& view = session.evaluate(ViewRequest{});
    ASSERT_TRUE(view.strands) << (view.errors.empty() ? "" : view.errors[0]);
    const auto mesh = buildScaleMesh(*view.strands, skin);
    ASSERT_TRUE(mesh);
    ASSERT_GT(mesh->scales.size(), 100u);
    const PartLines lines(PartSet::fromJson(d.partsJson), *skin);
    // The plane lies across y and z (+x up): each cell's underside, sampled every 0.1 there.
    constexpr float kStep = 0.1f, kY0 = 95.0f, kZ0 = -45.0f;
    constexpr int kNy = 900, kNz = 900;
    std::vector<int> owner(static_cast<std::size_t>(kNy) * kNz, -1);
    std::size_t shared = 0;
    for (std::size_t k = 0; k < mesh->scales.size(); ++k) {
        const ScaleMesh::Scale& sc = mesh->scales[k];
        const Vec3f up = sc.z.normalized();
        std::vector<std::size_t> mine;
        for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
            const Vec3f& A = mesh->points[mesh->triangles[3 * t]];
            const Vec3f& B = mesh->points[mesh->triangles[3 * t + 1]];
            const Vec3f& C = mesh->points[mesh->triangles[3 * t + 2]];
            const Vec3f n = (B - A).cross(C - A);
            if (!(n.length() > 0.0f) || n.normalized().dot(up) > -0.7f) continue;  // (its underside only)
            const float den = (B.z - C.z) * (A.y - C.y) + (C.y - B.y) * (A.z - C.z);
            if (std::abs(den) < 1e-12f) continue;
            const int y0 = std::max(0, static_cast<int>((std::min({A.y, B.y, C.y}) - kY0) / kStep));
            const int y1 = std::min(kNy - 1, static_cast<int>((std::max({A.y, B.y, C.y}) - kY0) / kStep) + 1);
            const int z0 = std::max(0, static_cast<int>((std::min({A.z, B.z, C.z}) - kZ0) / kStep));
            const int z1 = std::min(kNz - 1, static_cast<int>((std::max({A.z, B.z, C.z}) - kZ0) / kStep) + 1);
            for (int zi = z0; zi <= z1; ++zi) {
                for (int yi = y0; yi <= y1; ++yi) {
                    const float y = kY0 + (static_cast<float>(yi) + 0.5f) * kStep, z = kZ0 + (static_cast<float>(zi) + 0.5f) * kStep;
                    const float w1 = ((B.z - C.z) * (y - C.y) + (C.y - B.y) * (z - C.z)) / den;
                    const float w2 = ((C.z - A.z) * (y - C.y) + (A.y - C.y) * (z - C.z)) / den;
                    if (w1 >= 0.0f && w2 >= 0.0f && w1 + w2 <= 1.0f) mine.push_back(static_cast<std::size_t>(zi) * kNy + yi);
                }
            }
        }
        std::sort(mine.begin(), mine.end());
        mine.erase(std::unique(mine.begin(), mine.end()), mine.end());
        for (const std::size_t q : mine) {
            if (owner[q] >= 0) ++shared;
            owner[q] = static_cast<int>(k);
        }
    }
    EXPECT_LT(shared, 30u) << "cells overlap (a hundredth of a unit square each)";
    // Never over a part, all its length, tips too: the parts run along the cells' edges (their
    // sites in pairs mirrored across them) and end where three cells meet.
    std::size_t onParts = 0;
    auto ownerAt = [&](float y, float z) {
        const int yi = static_cast<int>((y - kY0) / kStep), zi = static_cast<int>((z - kZ0) / kStep);
        if (yi < 0 || zi < 0 || yi >= kNy || zi >= kNz) return -1;
        return owner[static_cast<std::size_t>(zi) * kNy + static_cast<std::size_t>(yi)];
    };
    for (const auto& line : lines.lines()) {
        for (std::size_t k = 0; k + 1 < line.size(); ++k) {
            const Vec3f a = line[k], b = line[k + 1];
            const float ey = b.y - a.y, ez = b.z - a.z, l = std::hypot(ey, ez);
            if (!(l > 0.0f)) continue;
            const float ny = -ez / l, nz = ey / l;
            for (float u = 0.0f; u < l; u += 0.05f) {
                const float y = a.y + ey * u / l, z = a.z + ez * u / l;
                const int one = ownerAt(y + 0.2f * ny, z + 0.2f * nz), other = ownerAt(y - 0.2f * ny, z - 0.2f * nz);
                onParts += one >= 0 && one == other;
            }
        }
    }
    EXPECT_LT(onParts, 5u) << "cells over a part";
}

// A plate's UVs as made (unfoldPlateUvs): how many of its points sit where another does with
// another UV (a seam, or a wall's own strips); the spread of its top's edges' UV length over their
// length (the 5th to the 95th percentile: 1 an even unfold); whether its underside's UVs lie in its
// top's; all in 0-1.
struct PlateUvs {
    std::size_t seamPoints = 0;
    float spread = 1.0f;
    bool backUnderFront = true, inSquare = true;
};
PlateUvs plateUvs(const ScaleMesh& mesh, const ScaleMesh::Scale& sc, float wallTop) {
    PlateUvs out;
    const float above = wallTop * sc.x.length() + 1e-3f;  // (the top's surface: over the wall)
    // (the underside its own shell: its points' copies no seam)
    std::set<std::uint32_t> upper;
    for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
        const std::uint32_t* v = &mesh.triangles[3 * t];
        const Vec3f n = (mesh.points[v[1]] - mesh.points[v[0]]).cross(mesh.points[v[2]] - mesh.points[v[0]]);
        const bool under = n.length() > 0.0f && n.normalized().y < -0.7f && mesh.points[v[0]].y < 1e-3f && mesh.points[v[1]].y < 1e-3f &&
                           mesh.points[v[2]].y < 1e-3f;
        if (!under) upper.insert({v[0], v[1], v[2]});
    }
    std::map<std::tuple<int, int, int>, std::vector<std::uint32_t>> at;
    for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) {
        const Vec3f& q = mesh.points[v];
        out.inSquare = out.inSquare && mesh.uvs[v][0] >= -1e-4f && mesh.uvs[v][0] <= 1.0001f && mesh.uvs[v][1] >= -1e-4f && mesh.uvs[v][1] <= 1.0001f;
        if (!upper.count(v)) continue;
        at[{static_cast<int>(std::lround(q.x * 1e4f)), static_cast<int>(std::lround(q.y * 1e4f)), static_cast<int>(std::lround(q.z * 1e4f))}].push_back(v);
    }
    for (const auto& [key, list] : at) {
        for (std::size_t a = 0; a < list.size(); ++a) {
            for (std::size_t b = a + 1; b < list.size(); ++b) {
                const auto &ua = mesh.uvs[list[a]], &ub = mesh.uvs[list[b]];
                if (std::hypot(ua[0] - ub[0], ua[1] - ub[1]) > 1e-3f) ++out.seamPoints;
            }
        }
    }
    std::vector<float> ratios;
    float fu0 = 1e9f, fv0 = 1e9f, fu1 = -1e9f, fv1 = -1e9f, bu0 = 1e9f, bv0 = 1e9f, bu1 = -1e9f, bv1 = -1e9f;
    for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
        const std::uint32_t* v = &mesh.triangles[3 * t];
        const Vec3f n = (mesh.points[v[1]] - mesh.points[v[0]]).cross(mesh.points[v[2]] - mesh.points[v[0]]);
        if (!(n.length() > 0.0f)) continue;
        const float up = n.normalized().y;
        const bool under = up < -0.7f && mesh.points[v[0]].y < 1e-3f && mesh.points[v[1]].y < 1e-3f && mesh.points[v[2]].y < 1e-3f;
        const bool top = !under;
        for (int j = 0; j < 3; ++j) {
            const auto& uv = mesh.uvs[v[j]];
            if (under) {
                bu0 = std::min(bu0, uv[0]); bv0 = std::min(bv0, uv[1]); bu1 = std::max(bu1, uv[0]); bv1 = std::max(bv1, uv[1]);
            } else {
                if (top) {
                    fu0 = std::min(fu0, uv[0]); fv0 = std::min(fv0, uv[1]); fu1 = std::max(fu1, uv[0]); fv1 = std::max(fv1, uv[1]);
                }
                const std::uint32_t a = v[j], b = v[(j + 1) % 3];
                if (mesh.points[a].y < above || mesh.points[b].y < above) continue;
                const float l = (mesh.points[b] - mesh.points[a]).length();
                const float lu = std::hypot(mesh.uvs[b][0] - mesh.uvs[a][0], mesh.uvs[b][1] - mesh.uvs[a][1]);
                if (l > 1e-6f) ratios.push_back(lu / l);
            }
        }
    }
    if (ratios.size() > 10) {
        std::sort(ratios.begin(), ratios.end());
        out.spread = ratios[ratios.size() * 95 / 100] / std::max(ratios[ratios.size() * 5 / 100], 1e-12f);
    }
    const float tol = 0.02f;
    out.backUnderFront = bu0 >= fu0 - tol && bv0 >= fv0 - tol && bu1 <= fu1 + tol && bv1 <= fv1 + tol;
    // ... and within the front's own outline, not only its box (issue 186): each of its points in
    // one of the triangles above it.
    auto isUnder = [&](std::uint32_t t) {
        const std::uint32_t* v = &mesh.triangles[3 * t];
        const Vec3f n = (mesh.points[v[1]] - mesh.points[v[0]]).cross(mesh.points[v[2]] - mesh.points[v[0]]);
        return n.length() > 0.0f && n.normalized().y < -0.7f && mesh.points[v[0]].y < 1e-3f && mesh.points[v[1]].y < 1e-3f && mesh.points[v[2]].y < 1e-3f;
    };
    for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount && out.backUnderFront; ++t) {
        const std::uint32_t* v = &mesh.triangles[3 * t];
        if (!isUnder(t)) continue;
        for (int j = 0; j < 3 && out.backUnderFront; ++j) {
            const auto& p = mesh.uvs[v[j]];
            bool in = false;
            for (std::uint32_t q = sc.firstTriangle; q < sc.firstTriangle + sc.triangleCount && !in; ++q) {
                const std::uint32_t* f = &mesh.triangles[3 * q];
                if (isUnder(q)) continue;
                const auto &a = mesh.uvs[f[0]], &b = mesh.uvs[f[1]], &c = mesh.uvs[f[2]];
                const float den = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1]);
                if (std::abs(den) < 1e-14f) continue;
                const float l1 = ((b[1] - c[1]) * (p[0] - c[0]) + (c[0] - b[0]) * (p[1] - c[1])) / den;
                const float l2 = ((c[1] - a[1]) * (p[0] - c[0]) + (a[0] - c[0]) * (p[1] - c[1])) / den;
                in = l1 >= -1e-3f && l2 >= -1e-3f && l1 + l2 <= 1.0f + 1e-3f;
            }
            out.backUnderFront = in;
        }
    }
    return out;
}

TEST(VoronoiScales, PlatesUnfoldTheirTopsTheBackUnderTheFrontTallBulgesSeamedThickWallsOwnShells) {
    struct Case {
        double bulge, lean, thickness;
        bool seam;  // seam points expected
        float spread;
    };
    // A low dome: whole, no seam, all but evenly unfolded. A tall leaning one: cut down the flow,
    // unfolded far more evenly than seen from above (its steep sides there squeezed to 2.8 times
    // its peak's), its rings and lines up it their own lengths. A thick wall: its own strips
    // (points shared with the top's rim, other UVs).
    for (const Case& k : {Case{0.4, 0.0, 0.1, false, 1.6f}, Case{3.0, 0.4, 0.1, true, 1.8f}, Case{0.4, 0.0, 0.6, true, 1.6f}}) {
        CellGraph cg(1.0, test::makePlane(8, 10.0f), Vec3f{0, 0, -1});
        cg.params().set("bulge", k.bulge);
        cg.params().set("bulgeLean", k.lean);
        cg.params().set("thickness", k.thickness);
        cg.params().set("bevel", 0.0);
        const auto mesh = cg.mesh();
        ASSERT_TRUE(mesh);
        std::size_t seamed = 0, checked = 0;
        std::vector<float> spreads;
        for (const ScaleMesh::Scale& sc : mesh->scales) {
            if (sc.origin.x < 2.0f || sc.origin.x > 8.0f || sc.origin.z < 2.0f || sc.origin.z > 8.0f) continue;  // (whole cells)
            const PlateUvs p = plateUvs(*mesh, sc, static_cast<float>(k.thickness));
            ++checked;
            seamed += p.seamPoints > 0;
            spreads.push_back(p.spread);
            EXPECT_TRUE(p.inSquare) << "bulge " << k.bulge << " thickness " << k.thickness;
            EXPECT_TRUE(p.backUnderFront) << "bulge " << k.bulge << " thickness " << k.thickness;
        }
        ASSERT_GT(checked, 3u);
        if (k.seam) {
            EXPECT_EQ(seamed, checked) << "bulge " << k.bulge << " thickness " << k.thickness;
        } else {
            EXPECT_EQ(seamed, 0u) << "bulge " << k.bulge;
        }
        std::sort(spreads.begin(), spreads.end());
        EXPECT_LT(spreads[spreads.size() / 2], k.spread) << "bulge " << k.bulge << " thickness " << k.thickness;
    }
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

// A host's own unfold of a plate (issue 186: Maya's Unfold3D): its shells, each turned, scaled and
// moved as an unfold leaves them, put back on the core's layout (the front where it was), the back
// within the front; kept by plate and put in by every mesh made after.
TEST(VoronoiScales, AHostsUnfoldOfAPlateIsLaidAsTheCoresAndKept) {
    CellGraph cg(1.0, test::makePlane(8, 10.0f), Vec3f{0, 0, -1});
    cg.params().set("bulge", 3.0);
    cg.params().set("thickness", 0.1);
    cg.params().set("bevel", 0.0);
    const auto mesh = cg.mesh();
    ASSERT_TRUE(mesh);
    const ScaleMesh::Scale* chosen = nullptr;
    for (const ScaleMesh::Scale& sc : mesh->scales) {
        if (sc.origin.x > 3.0f && sc.origin.x < 7.0f && sc.origin.z > 3.0f && sc.origin.z < 7.0f) chosen = &sc;
    }
    ASSERT_TRUE(chosen);
    const ScaleMesh::Scale& sc = *chosen;
    EXPECT_NE(sc.uvKey, 0u);
    std::vector<std::uint32_t> tris;
    for (std::uint32_t t = sc.firstTriangle * 3; t < (sc.firstTriangle + sc.triangleCount) * 3; ++t) tris.push_back(mesh->triangles[t] - sc.firstVertex);
    std::vector<Vec3f> points(mesh->points.begin() + sc.firstVertex, mesh->points.begin() + sc.firstVertex + sc.vertexCount);
    std::vector<Uv> laid(mesh->uvs.begin() + sc.firstVertex, mesh->uvs.begin() + sc.firstVertex + sc.vertexCount);
    // An unfold's: every point turned a third of a turn, three times the size, moved.
    std::vector<Uv> unfolded(laid.size());
    for (std::size_t v = 0; v < laid.size(); ++v) {
        const float x = laid[v][0], y = laid[v][1];
        unfolded[v] = {3.0f * (x * 0.5f - y * 0.866f) + 7.0f, 3.0f * (x * 0.866f + y * 0.5f) - 2.0f};
    }
    const std::vector<Uv> made = finishPlateUvs(tris, points, sc.z, laid, unfolded);
    ASSERT_EQ(made.size(), laid.size());
    // The top's points where the core laid them (the back moved within the front).
    std::size_t same = 0, top = 0;
    for (std::size_t v = 0; v < laid.size(); ++v) {
        if ((points[v] - sc.origin).dot(sc.z.normalized()) < 0.05f) continue;  // (the underside's)
        ++top;
        same += std::hypot(made[v][0] - laid[v][0], made[v][1] - laid[v][1]) < 2e-3f;
    }
    ASSERT_GT(top, 10u);
    EXPECT_EQ(same, top);
    // Kept, and put in by a mesh made after.
    std::vector<Uv> kept = made;
    for (Uv& p : kept) p = {0.5f * p[0], 0.5f * p[1]};
    storePlateUvs(sc.uvKey, kept);
    cg.params().set("bevel", 0.0);  // (the same scales made again)
    const auto again = buildScaleMesh(*cg.eval(), cg.skin);
    ASSERT_TRUE(again);
    bool found = false;
    for (const ScaleMesh::Scale& other : again->scales) {
        if (other.uvKey != sc.uvKey) continue;
        found = true;
        for (std::size_t v = 0; v < kept.size(); ++v) {
            EXPECT_FLOAT_EQ(again->uvs[other.firstVertex + v][0], kept[v][0]);
            EXPECT_FLOAT_EQ(again->uvs[other.firstVertex + v][1], kept[v][1]);
        }
    }
    EXPECT_TRUE(found);
}

// Two parts drawn to meet end to end are one line (issue 186): the cells along them pass the meeting
// as anywhere, as along one part drawn through (each once took the other's end for a part beside it
// and crowded the cells there down to scraps).
TEST(VoronoiScales, PartsMeetingEndToEndAreOneLine) {
    auto tiling = [](bool split, std::size_t* nearMeeting, std::size_t* crossing) {
        CellGraph cg(3.0, test::makePlane(8, 10.0f), Vec3f{0, 0, -1});
        cg.params().set("gap", 0.1);
        std::vector<Vec3f> first, second;
        for (int k = 0; k <= 20; ++k) first.push_back({5.0f, 0.0f, -0.5f + 5.5f * static_cast<float>(k) / 20.0f});
        for (int k = 0; k <= 20; ++k) second.push_back({5.0f, 0.0f, 5.05f + 5.45f * static_cast<float>(k) / 20.0f});
        PartSet set;
        if (split) {
            std::reverse(second.begin(), second.end());  // (drawn the other way)
            set.parts.push_back(PartSet::fromPoints("a", first, *cg.skin));
            set.parts.push_back(PartSet::fromPoints("b", second, *cg.skin));
        } else {
            first.insert(first.end(), second.begin(), second.end());
            set.parts.push_back(PartSet::fromPoints("a", first, *cg.skin));
        }
        const auto lines = std::make_shared<const PartLines>(set, *cg.skin);
        cg.ext.set("parts", PartsPtr(lines), lines->contentHash());
        const auto mesh = cg.mesh();
        ASSERT_TRUE(mesh);
        *nearMeeting = *crossing = 0;
        for (const ScaleMesh::Scale& sc : mesh->scales) {
            float lo = 1e9f, hi = -1e9f;
            for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) {
                lo = std::min(lo, mesh->points[v].x);
                hi = std::max(hi, mesh->points[v].x);
            }
            *crossing += lo < 5.0f - 1e-3f && hi > 5.0f + 1e-3f;
            *nearMeeting += (sc.origin - Vec3f{5.0f, 0.0f, 5.0f}).length() < 1.5f;
        }
    };
    std::size_t oneNear = 0, oneCrossing = 0, twoNear = 0, twoCrossing = 0;
    tiling(false, &oneNear, &oneCrossing);
    tiling(true, &twoNear, &twoCrossing);
    EXPECT_EQ(oneCrossing, 0u);
    EXPECT_EQ(twoCrossing, 0u);
    EXPECT_GT(oneNear, 0u);
    EXPECT_LE(twoNear, oneNear + 1) << "scraps where the two parts meet";
}

// A part ending on another's side (issue 186: a line drawn to a loop): the place is a corner of
// both, its cells whole (no fan of slivers where each part crowded its cells down near the other:
// 48 within 1.5 of it then, 17 now), and no cell over the line.
TEST(VoronoiScales, APartEndingOnAnotherMeetsItAtACorner) {
    CellGraph cg(3.0, test::makePlane(8, 10.0f), Vec3f{0, 0, -1});
    cg.params().set("gap", 0.1);
    std::vector<Vec3f> loop, line;
    for (int k = 0; k <= 64; ++k) {
        const float a = 2.0f * 3.14159265f * static_cast<float>(k) / 64.0f;
        loop.push_back({5.0f + 2.5f * std::sin(a), 0.0f, 6.0f - 2.5f * std::cos(a)});
    }
    for (int k = 0; k <= 20; ++k) line.push_back({5.0f, 0.0f, -0.5f + 3.9f * static_cast<float>(k) / 20.0f});  // (ends 0.1 short of the loop)
    PartSet set;
    set.parts.push_back(PartSet::fromPoints("loop", loop, *cg.skin));
    set.parts.push_back(PartSet::fromPoints("line", line, *cg.skin));
    const auto lines = std::make_shared<const PartLines>(set, *cg.skin);
    cg.ext.set("parts", PartsPtr(lines), lines->contentHash());
    const auto mesh = cg.mesh();
    ASSERT_TRUE(mesh);
    ASSERT_GT(mesh->scales.size(), 20u);
    std::size_t crossing = 0, nearCorner = 0;
    for (const ScaleMesh::Scale& sc : mesh->scales) {
        nearCorner += (sc.origin - Vec3f{5.0f, 0.0f, 3.5f}).length() < 1.5f;
        float lo = 1e9f, hi = -1e9f, zLo = 1e9f;
        for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) {
            lo = std::min(lo, mesh->points[v].x);
            hi = std::max(hi, mesh->points[v].x);
            zLo = std::min(zLo, mesh->points[v].z);
        }
        crossing += zLo < 3.0f && lo < 5.0f - 1e-3f && hi > 5.0f + 1e-3f;  // (over the line, below the loop)
    }
    EXPECT_LT(nearCorner, 25u) << "cells crowded at the corner (48 before: a fan of slivers)";
    EXPECT_EQ(crossing, 0u) << "cells over the line";
}

}  // namespace
}  // namespace groomlab
