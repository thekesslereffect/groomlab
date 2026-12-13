// SPDX-License-Identifier: Apache-2.0
#include "groomlab/plate_uvs.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>
#include <unordered_map>

namespace groomlab {

void fitShellInside(const std::vector<Uv>& outer, std::vector<Uv>& points, const std::vector<std::array<std::uint32_t, 2>>& edges) {
    if (outer.size() < 3 || points.empty()) return;
    // The triangles drawn on a grid (each cell inside if its middle is), kGrid cells along the
    // box's longer side.
    constexpr int kGrid = 128;
    float x0 = std::numeric_limits<float>::max(), y0 = x0, x1 = -x0, y1 = -x0;
    for (const Uv& p : outer) {
        x0 = std::min(x0, p[0]);
        y0 = std::min(y0, p[1]);
        x1 = std::max(x1, p[0]);
        y1 = std::max(y1, p[1]);
    }
    const float cell = std::max(x1 - x0, y1 - y0) / static_cast<float>(kGrid - 2);
    if (!(cell > 0.0f)) return;
    x0 -= cell;
    y0 -= cell;
    const int w = std::min(kGrid, static_cast<int>(std::ceil((x1 - x0) / cell)) + 2), h = std::min(kGrid, static_cast<int>(std::ceil((y1 - y0) / cell)) + 2);
    std::vector<char> inside(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
    for (std::size_t t = 0; t + 2 < outer.size(); t += 3) {
        const Uv &a = outer[t], &b = outer[t + 1], &c = outer[t + 2];
        const float den = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1]);
        if (std::abs(den) < 1e-20f) continue;
        const int i0 = std::max(0, static_cast<int>((std::min({a[0], b[0], c[0]}) - x0) / cell)), i1 = std::min(w - 1, static_cast<int>((std::max({a[0], b[0], c[0]}) - x0) / cell) + 1);
        const int j0 = std::max(0, static_cast<int>((std::min({a[1], b[1], c[1]}) - y0) / cell)), j1 = std::min(h - 1, static_cast<int>((std::max({a[1], b[1], c[1]}) - y0) / cell) + 1);
        for (int j = j0; j <= j1; ++j) {
            for (int i = i0; i <= i1; ++i) {
                const float x = x0 + (static_cast<float>(i) + 0.5f) * cell, y = y0 + (static_cast<float>(j) + 0.5f) * cell;
                const float l1 = ((b[1] - c[1]) * (x - c[0]) + (c[0] - b[0]) * (y - c[1])) / den;
                const float l2 = ((c[1] - a[1]) * (x - c[0]) + (a[0] - c[0]) * (y - c[1])) / den;
                if (l1 >= -1e-4f && l2 >= -1e-4f && l1 + l2 <= 1.0f + 1e-4f) inside[static_cast<std::size_t>(j) * w + i] = 1;
            }
        }
    }
    // Each inside cell's distance (in cells) to the nearest outside one: two chamfer passes.
    const float far = 1e9f;
    std::vector<float> depth(inside.size());
    for (std::size_t k = 0; k < inside.size(); ++k) depth[k] = inside[k] ? far : 0.0f;
    auto at = [&](int i, int j) -> float {
        if (i < 0 || j < 0 || i >= w || j >= h) return 0.0f;
        return depth[static_cast<std::size_t>(j) * w + i];
    };
    for (int j = 0; j < h; ++j) {
        for (int i = 0; i < w; ++i) {
            float& d = depth[static_cast<std::size_t>(j) * w + i];
            if (d == 0.0f) continue;
            d = std::min({d, at(i - 1, j) + 1.0f, at(i, j - 1) + 1.0f, at(i - 1, j - 1) + 1.4142f, at(i + 1, j - 1) + 1.4142f});
        }
    }
    for (int j = h - 1; j >= 0; --j) {
        for (int i = w - 1; i >= 0; --i) {
            float& d = depth[static_cast<std::size_t>(j) * w + i];
            if (d == 0.0f) continue;
            d = std::min({d, at(i + 1, j) + 1.0f, at(i, j + 1) + 1.0f, at(i + 1, j + 1) + 1.4142f, at(i - 1, j + 1) + 1.4142f});
        }
    }
    std::size_t deepest = 0;
    for (std::size_t k = 1; k < depth.size(); ++k) {
        if (depth[k] > depth[deepest]) deepest = k;
    }
    if (!(depth[deepest] > 1.0f)) return;  // (no room)
    const Uv pole{x0 + (static_cast<float>(deepest % static_cast<std::size_t>(w)) + 0.5f) * cell,
                  y0 + (static_cast<float>(deepest / static_cast<std::size_t>(w)) + 0.5f) * cell};
    // The shell's middle (its box's) and its points and edges' quarter points, from it.
    float a0 = std::numeric_limits<float>::max(), b0 = a0, a1 = -a0, b1 = -a0;
    for (const Uv& p : points) {
        a0 = std::min(a0, p[0]);
        b0 = std::min(b0, p[1]);
        a1 = std::max(a1, p[0]);
        b1 = std::max(b1, p[1]);
    }
    const Uv mid{0.5f * (a0 + a1), 0.5f * (b0 + b1)};
    std::vector<Uv> probes;
    probes.reserve(points.size() + 3 * edges.size());
    for (const Uv& p : points) probes.push_back({p[0] - mid[0], p[1] - mid[1]});
    for (const auto& e : edges) {
        if (e[0] >= points.size() || e[1] >= points.size()) continue;
        const Uv &p = points[e[0]], &q = points[e[1]];
        for (const float f : {0.25f, 0.5f, 0.75f}) probes.push_back({p[0] + (q[0] - p[0]) * f - mid[0], p[1] + (q[1] - p[1]) * f - mid[1]});
    }
    // Inside, a cell clear of the outline (the grid's error).
    auto fits = [&](float scale) {
        for (const Uv& d : probes) {
            const float x = pole[0] + d[0] * scale, y = pole[1] + d[1] * scale;
            const int i = static_cast<int>(std::floor((x - x0) / cell)), j = static_cast<int>(std::floor((y - y0) / cell));
            if (at(i, j) < 1.5f) return false;
        }
        return true;
    };
    float scale = 1.0f;
    if (!fits(1.0f)) {
        float lo = 0.0f, hi = 1.0f;
        for (int n = 0; n < 24; ++n) {
            const float m = 0.5f * (lo + hi);
            (fits(m) ? lo : hi) = m;
        }
        scale = lo;
    }
    for (Uv& p : points) p = {pole[0] + (p[0] - mid[0]) * scale, pole[1] + (p[1] - mid[1]) * scale};
}

namespace {

struct PlateUvStore {
    std::mutex lock;
    std::unordered_map<std::uint64_t, std::vector<Uv>> byKey;
    std::uint64_t generation = 0;
};
PlateUvStore& store() {
    static PlateUvStore s;
    return s;
}
constexpr std::size_t kMostPlates = 1u << 20;  // (past this many kept, the oldest generation's dropped: all)

float twiceArea(const Uv& a, const Uv& b, const Uv& c) { return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]); }

}  // namespace

bool findPlateUvs(std::uint64_t key, std::vector<Uv>* uvs) {
    PlateUvStore& s = store();
    std::lock_guard<std::mutex> guard(s.lock);
    const auto it = s.byKey.find(key);
    if (it == s.byKey.end()) return false;
    *uvs = it->second;
    return true;
}

void storePlateUvs(std::uint64_t key, std::vector<Uv> uvs) {
    PlateUvStore& s = store();
    std::lock_guard<std::mutex> guard(s.lock);
    if (s.byKey.size() >= kMostPlates) s.byKey.clear();
    s.byKey[key] = std::move(uvs);
    ++s.generation;
}

std::uint64_t plateUvsGeneration() {
    PlateUvStore& s = store();
    std::lock_guard<std::mutex> guard(s.lock);
    return s.generation;
}

std::vector<Uv> finishPlateUvs(const std::vector<std::uint32_t>& triangles, const std::vector<Vec3f>& points, const Vec3f& up,
                               const std::vector<Uv>& laid, const std::vector<Uv>& unfolded) {
    const std::size_t n = laid.size();
    if (unfolded.size() != n || points.size() != n || triangles.size() < 3) return laid;
    for (const std::uint32_t v : triangles) {
        if (v >= n) return laid;
    }
    // The shells: vertices joined by triangles.
    std::vector<std::uint32_t> root(n);
    std::iota(root.begin(), root.end(), 0u);
    auto find = [&](std::uint32_t v) {
        while (root[v] != v) v = root[v] = root[root[v]];
        return v;
    };
    for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
        for (int j = 1; j < 3; ++j) {
            const std::uint32_t a = find(triangles[t]), b = find(triangles[t + static_cast<std::size_t>(j)]);
            if (a != b) root[a] = b;
        }
    }
    std::map<std::uint32_t, std::vector<std::uint32_t>> shells;  // root -> its vertices
    std::vector<char> used(n, 0);
    for (const std::uint32_t v : triangles) used[v] = 1;
    for (std::uint32_t v = 0; v < n; ++v) {
        if (used[v]) shells[find(v)].push_back(v);
    }
    // One scale: the core's total area over the unfold's.
    double laidArea = 0.0, unfoldedArea = 0.0;
    std::map<std::uint32_t, double> signLaid, signUnfolded, shellArea, facing;
    for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
        const std::uint32_t a = triangles[t], b = triangles[t + 1], c = triangles[t + 2];
        const double l = twiceArea(laid[a], laid[b], laid[c]), u = twiceArea(unfolded[a], unfolded[b], unfolded[c]);
        laidArea += std::abs(l);
        unfoldedArea += std::abs(u);
        const std::uint32_t r = find(a);
        signLaid[r] += l;
        signUnfolded[r] += u;
        shellArea[r] += std::abs(l);
        const Vec3f normal = (points[b] - points[a]).cross(points[c] - points[a]);
        facing[r] += static_cast<double>(normal.dot(up));
    }
    if (!(laidArea > 0.0) || !(unfoldedArea > 0.0)) return laid;
    const float scale = static_cast<float>(std::sqrt(laidArea / unfoldedArea));
    std::vector<Uv> out = laid;
    for (const auto& [r, vertices] : shells) {
        // Mirrored by the unfold (its triangles wound the other way): turned over first.
        const float flip = (signLaid[r] < 0.0) != (signUnfolded[r] < 0.0) ? -1.0f : 1.0f;
        Uv ml{0.0f, 0.0f}, mu{0.0f, 0.0f};
        for (const std::uint32_t v : vertices) {
            ml = {ml[0] + laid[v][0], ml[1] + laid[v][1]};
            mu = {mu[0] + flip * unfolded[v][0], mu[1] + unfolded[v][1]};
        }
        const float k = 1.0f / static_cast<float>(vertices.size());
        ml = {ml[0] * k, ml[1] * k};
        mu = {mu[0] * k, mu[1] * k};
        // The turn onto the core's (least squares).
        double dot = 0.0, cross = 0.0;
        for (const std::uint32_t v : vertices) {
            const double ux = flip * unfolded[v][0] - mu[0], uy = unfolded[v][1] - mu[1];
            const double lx = laid[v][0] - ml[0], ly = laid[v][1] - ml[1];
            dot += ux * lx + uy * ly;
            cross += ux * ly - uy * lx;
        }
        const float angle = static_cast<float>(std::atan2(cross, dot));
        const float cs = std::cos(angle) * scale, sn = std::sin(angle) * scale;
        for (const std::uint32_t v : vertices) {
            const float ux = flip * unfolded[v][0] - mu[0], uy = unfolded[v][1] - mu[1];
            out[v] = {ml[0] + ux * cs - uy * sn, ml[1] + ux * sn + uy * cs};
        }
    }
    // The back within the front.
    std::uint32_t back = 0, front = 0;
    bool hasBack = false, hasFront = false;
    for (const auto& [r, vertices] : shells) {
        if (facing[r] < 0.0 && (!hasBack || shellArea[r] > shellArea[back])) {
            back = r;
            hasBack = true;
        }
    }
    for (const auto& [r, vertices] : shells) {
        if ((!hasBack || r != back) && (!hasFront || shellArea[r] > shellArea[front])) {
            front = r;
            hasFront = true;
        }
    }
    if (hasBack && hasFront) {
        std::vector<Uv> outer;
        std::map<std::uint32_t, std::uint32_t> slot;
        std::vector<Uv> shell;
        for (const std::uint32_t v : shells[back]) {
            slot[v] = static_cast<std::uint32_t>(shell.size());
            shell.push_back(out[v]);
        }
        std::vector<std::array<std::uint32_t, 2>> edges;
        for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
            const std::uint32_t r = find(triangles[t]);
            if (r == front) {
                for (int j = 0; j < 3; ++j) outer.push_back(out[triangles[t + static_cast<std::size_t>(j)]]);
            } else if (r == back) {
                for (int j = 0; j < 3; ++j) edges.push_back({slot[triangles[t + static_cast<std::size_t>(j)]], slot[triangles[t + static_cast<std::size_t>((j + 1) % 3)]]});
            }
        }
        fitShellInside(outer, shell, edges);
        for (const auto& [v, k] : slot) out[v] = shell[k];
    }
    // Into 0-1, one scale for all.
    float lo0 = std::numeric_limits<float>::max(), lo1 = lo0, hi0 = -lo0, hi1 = -lo0;
    for (const std::uint32_t v : triangles) {
        lo0 = std::min(lo0, out[v][0]);
        lo1 = std::min(lo1, out[v][1]);
        hi0 = std::max(hi0, out[v][0]);
        hi1 = std::max(hi1, out[v][1]);
    }
    const float size = std::max({hi0 - lo0, hi1 - lo1, 1e-12f});
    for (Uv& p : out) p = {std::clamp((p[0] - lo0) / size, 0.0f, 1.0f), std::clamp((p[1] - lo1) / size, 0.0f, 1.0f)};
    return out;
}

}  // namespace groomlab
