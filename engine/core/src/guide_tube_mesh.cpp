// SPDX-License-Identifier: Apache-2.0
// A ToMesh node's tubes (make "tubes", strand_geometry.h buildTubeMesh): the guides' tubes, plain and
// root-first, as one closed quad mesh, each laid out as the Tube brush draws its surface
// (display.cpp appendTubeSurface) and its hair fills it (Interpolate's fillTubes: layGuideFootprint).

#include <algorithm>
#include <cstdint>
#include <vector>

#include "groomlab/guide_set.h"
#include "groomlab/scalp_mesh.h"
#include "groomlab/strand_geometry.h"
#include "groomlab/tube.h"

namespace groomlab {

namespace {

constexpr int kTubeMeshAlong = 24;  // about this many spans along a tube (appendTubeSurface's)

// Which outline points go round a ring (appendTubeSurface's): a plain round tube 16, evenly; a
// shaped one every other point and each of its shape's corners.
std::vector<std::size_t> ringColumns(const TubeProfile& tube, std::size_t outlineSize) {
    std::vector<std::size_t> cols;
    const bool round = !tube.shaped();
    const std::size_t stride = round ? std::max<std::size_t>(outlineSize / 16, 1) : 2;
    for (std::size_t k = 0; k < outlineSize; k += stride) cols.push_back(k);
    if (!round && !tube.blended()) {
        for (const std::size_t c : tubeOutlineCorners(tube)) {
            if (c < outlineSize) cols.push_back(c);
        }
    }
    std::sort(cols.begin(), cols.end());
    cols.erase(std::unique(cols.begin(), cols.end()), cols.end());
    return cols;
}

// The scalp's normal under a guide's root (its root on the scalp, else the nearest point to its
// first point); zero with neither.
Vec3f normalUnder(const ScalpMesh& scalp, const Guide& g) {
    if (scalp.contains(g.root)) return scalp.normal(g.root);
    const SurfacePoint sp = scalp.closestPoint(g.points.front());
    return sp.root.face >= 0 ? sp.normal : Vec3f{};
}

// One guide's tube appended to `m`: rings root to tip, then a cap at each end. Faces wound so the
// tube's normals face out (its signed volume above 0).
void appendGuideTube(RachisMesh& m, const Guide& g, std::size_t index, const ScalpMesh* scalp) {
    const std::size_t n = g.points.size();
    const bool blended = g.tube.blended();
    // (Several profiles: the root's perimeter, evenly round, the profiles matched along it: tube.h.)
    const std::vector<SectionPoint>& outline = blended ? tubeShapeOutline(g.tube).perimeter : tubeOutline(g.tube);
    if (outline.size() < 3) return;
    TubeSpine spine(g.points.data(), n, g.frameUp, g.tube);
    if (spine.empty()) return;
    // Its root: a root-first tube's loop as drawn on the scalp, else its footprint on the scalp (as
    // its hair fills it), joined into the sections over the first root widths.
    std::vector<Vec3f> starts;
    if (!blended) {
        if (isRootTube(g.tube, 0) && g.rootRing.size() == outline.size()) {
            starts = g.rootRing;
        } else if (scalp) {
            layGuideFootprint(spine, g, *scalp, normalUnder(*scalp, g));
            starts.resize(outline.size());
            for (std::size_t k = 0; k < outline.size(); ++k) starts[k] = spine.footprintAt(outline[k].u, outline[k].v);
        }
    }
    const float join = spine.rootJoin();
    std::vector<TubeBlendPoint> blends;
    if (spine.blended()) {
        blends.reserve(outline.size());
        for (const SectionPoint& p : outline) blends.push_back(g.tube.blendPoint(p.u, p.v));
    }
    auto placed = [&](std::size_t k, float t) {
        const SectionPoint& p = outline[k];
        return blends.empty() ? p : tubeBlendAt(blends[k], p.u, p.v, t);
    };
    const std::vector<std::size_t> cols = ringColumns(g.tube, outline.size());
    const std::size_t sides = cols.size();
    if (sides < 3) return;
    const std::size_t spans = n - 1;
    const std::size_t per = spans <= static_cast<std::size_t>(kTubeMeshAlong) ? std::max<std::size_t>(1, kTubeMeshAlong / spans) : 1;
    const std::size_t along = spans * per;

    const int base = static_cast<int>(m.points.size()), uvBase = static_cast<int>(m.u.size());
    const TubeBlendPoint plain;
    for (std::size_t j = 0; j <= along; ++j) {
        const float t = static_cast<float>(j) / static_cast<float>(along);
        const Vec3f center = spine.at(t, 0.0f, 0.0f, plain);
        const Vec3f axisU = spine.at(t, 1.0f, 0.0f, plain) - center, axisV = spine.at(t, 0.0f, 1.0f, plain) - center;
        for (std::size_t k = 0; k < sides; ++k) {
            const std::size_t c = cols[k];
            const SectionPoint p = placed(c, t);
            Vec3f at = center + axisU * p.u + axisV * p.v;
            if (!starts.empty() && t < join) {
                const float w = 1.0f - t / join;
                at = at + (starts[c] - spine.at(0.0f, p.u, p.v, plain)) * (w * w);
            }
            m.points.push_back(at);
        }
        // UVs: u round the ring (a seam column of its own), v root to tip.
        for (std::size_t k = 0; k <= sides; ++k) {
            m.u.push_back(static_cast<float>(k) / static_cast<float>(sides));
            m.v.push_back(t);
        }
    }
    // The caps' middles: each end ring's mean point.
    for (const std::size_t j : {std::size_t{0}, along}) {
        Vec3f mid;
        for (std::size_t k = 0; k < sides; ++k) mid += m.points[static_cast<std::size_t>(base) + j * sides + k];
        m.points.push_back(mid * (1.0f / static_cast<float>(sides)));
        m.u.push_back(0.5f);
        m.v.push_back(j == 0 ? 0.0f : 1.0f);
    }
    const int rootMid = base + static_cast<int>((along + 1) * sides), tipMid = rootMid + 1;
    const int rootMidUv = uvBase + static_cast<int>((along + 1) * (sides + 1)), tipMidUv = rootMidUv + 1;
    auto vertex = [&](std::size_t j, std::size_t k) { return base + static_cast<int>(j * sides + k % sides); };
    auto uv = [&](std::size_t j, std::size_t k) { return uvBase + static_cast<int>(j * (sides + 1) + k); };

    const std::size_t firstFace = m.faceCounts.size(), firstCorner = m.faceVertices.size();
    auto face = [&](std::initializer_list<int> vs, std::initializer_list<int> uvs) {
        m.faceCounts.push_back(static_cast<int>(vs.size()));
        m.faceVertices.insert(m.faceVertices.end(), vs);
        m.faceUVs.insert(m.faceUVs.end(), uvs);
        m.faceFeather.push_back(static_cast<int>(index));
    };
    // Along the tube: a quad between each two rings, each two columns.
    for (std::size_t j = 0; j < along; ++j) {
        for (std::size_t k = 0; k < sides; ++k) {
            face({vertex(j, k), vertex(j, k + 1), vertex(j + 1, k + 1), vertex(j + 1, k)},
                 {uv(j, k), uv(j, k + 1), uv(j + 1, k + 1), uv(j + 1, k)});
        }
    }
    // The caps: quads round the middle, two ring edges each (a triangle for an odd one out), wound
    // against the ring's side faces (the root's back from the tube, the tip's on along it).
    for (const bool root : {true, false}) {
        const std::size_t j = root ? 0 : along;
        const int mid = root ? rootMid : tipMid, midUv = root ? rootMidUv : tipMidUv;
        std::size_t k = 0;
        for (; k + 2 <= sides && (k + 2 < sides || sides % 2 == 0); k += 2) {
            if (root) {
                face({mid, vertex(j, k + 2), vertex(j, k + 1), vertex(j, k)}, {midUv, uv(j, k + 2), uv(j, k + 1), uv(j, k)});
            } else {
                face({mid, vertex(j, k), vertex(j, k + 1), vertex(j, k + 2)}, {midUv, uv(j, k), uv(j, k + 1), uv(j, k + 2)});
            }
        }
        if (k < sides) {  // (an odd count: the last edge a triangle)
            if (root) {
                face({mid, vertex(j, k + 1), vertex(j, k)}, {midUv, uv(j, k + 1), uv(j, k)});
            } else {
                face({mid, vertex(j, k), vertex(j, k + 1)}, {midUv, uv(j, k), uv(j, k + 1)});
            }
        }
    }
    // Facing out: the closed tube's signed volume above 0, else every face turned over.
    double volume = 0.0;
    std::size_t corner = firstCorner;
    for (std::size_t f = firstFace; f < m.faceCounts.size(); ++f) {
        const auto count = static_cast<std::size_t>(m.faceCounts[f]);
        const Vec3f& a = m.points[static_cast<std::size_t>(m.faceVertices[corner])];
        for (std::size_t i = 1; i + 1 < count; ++i) {
            const Vec3f& b = m.points[static_cast<std::size_t>(m.faceVertices[corner + i])];
            const Vec3f& c = m.points[static_cast<std::size_t>(m.faceVertices[corner + i + 1])];
            volume += static_cast<double>(a.dot(b.cross(c)));
        }
        corner += count;
    }
    if (volume < 0.0) {
        corner = firstCorner;
        for (std::size_t f = firstFace; f < m.faceCounts.size(); ++f) {
            const auto count = static_cast<std::ptrdiff_t>(m.faceCounts[f]);
            const auto at = static_cast<std::ptrdiff_t>(corner);
            // (the first corner kept: the same face, wound the other way)
            std::reverse(m.faceVertices.begin() + at + 1, m.faceVertices.begin() + at + count);
            std::reverse(m.faceUVs.begin() + at + 1, m.faceUVs.begin() + at + count);
            corner += static_cast<std::size_t>(count);
        }
    }
    m.featherIndex.resize(m.points.size(), static_cast<float>(index));
    m.groupIds.resize(m.points.size(), 0.0f);
    ++m.featherCount;
}

}  // namespace

RachisMesh buildTubeMesh(const GuideSet& guides, const ScalpMesh* scalp) {
    RachisMesh m;
    const std::vector<Guide>& all = guides.guides();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Guide& g = all[i];
        if (g.hasTube && g.points.size() >= 2) appendGuideTube(m, g, i, scalp);
    }
    return m;
}

}  // namespace groomlab
