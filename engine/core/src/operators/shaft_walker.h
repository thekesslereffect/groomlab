// SPDX-License-Identifier: Apache-2.0
#pragma once

// A strand walked by arc length with a frame that does not twist along it: where Propagate's barbs
// leave their shaft and Scatter Along's strands the strand they grow on.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "groomlab/curve.h"
#include "groomlab/frames.h"
#include "groomlab/math.h"
#include "groomlab/scalp_mesh.h"
#include "groomlab/strand_set.h"

namespace groomlab {

// The frame along a shaft at arc position u (0-1): point, tangent, vane normal and side.
struct ShaftFrame {
    Vec3f point, tangent, normal, side;  // side = tangent x normal: the right-hand vane
};

class ShaftWalker {
public:
    // `up`: the vane's normal at the root (the scalp normal there, else a guess from the curve).
    ShaftWalker(const Vec3f* pts, std::size_t n, const Vec3f& up) : pts_(pts), n_(n), cumulative_(n) {
        cumulativeArcLength(pts, n, cumulative_.data());
        const Vec3f t0 = (pts[1] - pts[0]).normalized();
        rotationMinimizingFramesInto(pts, n, facing(t0, up), frames_);
    }
    float length() const { return cumulative_.back(); }
    // The rotation-minimizing frame at shaft point k (binormal = tangent x normal: the side).
    const Frame& frame(std::size_t k) const { return frames_[k]; }
    // Shaft point k's arc position, 0 root .. 1 tip.
    float along(std::size_t k) const { return length() > 0.0f ? cumulative_[k] / length() : 0.0f; }

    ShaftFrame at(float u) const {
        const float s = std::clamp(u, 0.0f, 1.0f) * length();
        const auto it = std::upper_bound(cumulative_.begin(), cumulative_.end(), s);
        std::size_t k = static_cast<std::size_t>(std::max<std::ptrdiff_t>(it - cumulative_.begin() - 1, 0));
        k = std::min(k, n_ - 2);
        const float span = cumulative_[k + 1] - cumulative_[k];
        const float f = span > 0.0f ? std::clamp((s - cumulative_[k]) / span, 0.0f, 1.0f) : 0.0f;
        ShaftFrame out;
        out.point = pts_[k] + (pts_[k + 1] - pts_[k]) * f;
        const Frame& a = frames_[k];
        const Frame& b = frames_[k + 1];
        Vec3f t = (a.tangent + (b.tangent - a.tangent) * f).normalized();
        if (t.length() < 0.5f) t = (pts_[k + 1] - pts_[k]).normalized();
        Vec3f nrm = a.normal + (b.normal - a.normal) * f;
        nrm = (nrm - t * nrm.dot(t)).normalized();
        if (nrm.length() < 0.5f) nrm = anyPerpendicular(t);
        out.tangent = t;
        out.normal = nrm;
        out.side = t.cross(nrm);
        return out;
    }
    // Where along the shaft (segment k, fraction f) arc position u falls: for per-point values.
    void locate(float u, std::size_t* k, float* f) const {
        const float s = std::clamp(u, 0.0f, 1.0f) * length();
        const auto it = std::upper_bound(cumulative_.begin(), cumulative_.end(), s);
        *k = std::min(static_cast<std::size_t>(std::max<std::ptrdiff_t>(it - cumulative_.begin() - 1, 0)), n_ - 2);
        const float span = cumulative_[*k + 1] - cumulative_[*k];
        *f = span > 0.0f ? std::clamp((s - cumulative_[*k]) / span, 0.0f, 1.0f) : 0.0f;
    }

private:
    // `up` made perpendicular to the shaft; a shaft standing along it faces world up, else +Z.
    static Vec3f facing(const Vec3f& t, const Vec3f& up) {
        for (const Vec3f& c : {up, Vec3f{0.0f, 1.0f, 0.0f}, Vec3f{0.0f, 0.0f, 1.0f}}) {
            const Vec3f p = c - t * c.dot(t);
            if (p.length() > 0.2f * std::max(c.length(), 1e-12f)) return p.normalized();
        }
        return anyPerpendicular(t);
    }

    const Vec3f* pts_;
    std::size_t n_;
    std::vector<float> cumulative_;
    std::vector<Frame> frames_;
};

// The vane's normal at a shaft's root: the scalp normal under a rooted shaft; for a free curve,
// away from the way it bends (a feather drooping onto the body faces up), else world up.
inline Vec3f rootUp(const ScalpMesh* scalp, const StrandRoot& root, const Vec3f* pts, std::size_t n) {
    if (scalp && scalp->contains(root)) return scalp->normal(root);
    const Vec3f t0 = (pts[1] - pts[0]).normalized();
    const Vec3f chord = pts[n - 1] - pts[0];
    const Vec3f bend = chord - t0 * chord.dot(t0);
    if (bend.length() > 1e-3f * std::max(chord.length(), 1e-12f)) return -bend.normalized();
    return {0.0f, 1.0f, 0.0f};
}

}  // namespace groomlab
