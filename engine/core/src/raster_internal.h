// SPDX-License-Identifier: Apache-2.0
#pragma once

// Pixel rasterizing shared by the core's checks that draw strands and surfaces into masks
// (reference_guides.cpp's compareToPhoto and its depth maps, card_coverage.cpp's coverage error):
// one way to draw a strand's segment and a triangle, so their pictures agree.

#include <algorithm>
#include <cmath>

namespace groomlab::detail {

// A segment from (u0, v0) to (u1, v1) in pixels, a disc `radius` pixels across its middle, stepped
// a pixel at a time: fn(x, y, t) for each pixel inside the image (w x h) the disc covers at each
// step (t along the segment, 0-1; a pixel can come more than once).
template <typename Fn>
void rasterThickSegment(float u0, float v0, float u1, float v1, float radius, int w, int h, Fn&& fn) {
    const float len = std::max(std::abs(u1 - u0), std::abs(v1 - v0));
    const int steps = std::max(1, static_cast<int>(std::ceil(len)));
    const int r = static_cast<int>(std::ceil(radius));
    for (int k = 0; k <= steps; ++k) {
        const float t = static_cast<float>(k) / static_cast<float>(steps);
        const float u = u0 + (u1 - u0) * t, v = v0 + (v1 - v0) * t;
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (static_cast<float>(dx * dx + dy * dy) > radius * radius + 0.25f) continue;
                const int x = static_cast<int>(u) + dx, y = static_cast<int>(v) + dy;
                if (x < 0 || y < 0 || x >= w || y >= h) continue;
                fn(x, y, t);
            }
    }
}

// A triangle in pixels, (x0, y0) (x1, y1) (x2, y2), over the rows [ylo, yhi) of an image `w` wide:
// fn(x, y, b0, b1, b2) for each pixel whose middle lies inside it (its barycentric weights; a hair's
// tolerance on the edges). Degenerate triangles draw nothing.
template <typename Fn>
void rasterTriangle(float x0, float y0, float x1, float y1, float x2, float y2, int w, int ylo, int yhi, Fn&& fn) {
    const float minY = std::min({y0, y1, y2}), maxY = std::max({y0, y1, y2});
    if (maxY < static_cast<float>(ylo) - 0.5f || minY > static_cast<float>(yhi) + 0.5f) return;
    const float minX = std::min({x0, x1, x2}), maxX = std::max({x0, x1, x2});
    if (maxX < 0.0f || minX > static_cast<float>(w)) return;
    const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (std::abs(area) < 1e-12f) return;
    const int px0 = std::max(0, static_cast<int>(std::floor(minX))), px1 = std::min(w - 1, static_cast<int>(std::ceil(maxX)));
    const int py0 = std::max(ylo, static_cast<int>(std::floor(minY))), py1 = std::min(yhi - 1, static_cast<int>(std::ceil(maxY)));
    for (int y = py0; y <= py1; ++y) {
        const float cy = static_cast<float>(y) + 0.5f;
        for (int x = px0; x <= px1; ++x) {
            const float cx = static_cast<float>(x) + 0.5f;
            const float w0 = ((x1 - cx) * (y2 - cy) - (x2 - cx) * (y1 - cy)) / area;
            const float w1 = ((x2 - cx) * (y0 - cy) - (x0 - cx) * (y2 - cy)) / area;
            const float w2 = 1.0f - w0 - w1;
            if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
            fn(x, y, w0, w1, w2);
        }
    }
}

}  // namespace groomlab::detail
