// SPDX-License-Identifier: Apache-2.0
#include "groomlab/guide_hierarchy.h"
#include "groomlab/portable_math.h"

#include <algorithm>
#include <functional>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include <nlohmann/json.hpp>

#include "schema_internal.h"

#include "groomlab/brush.h"
#include "groomlab/curve.h"
#include "groomlab/frames.h"
#include "groomlab/math.h"
#include "groomlab/parallel.h"
#include "groomlab/random.h"
#include "groomlab/scalp_mesh.h"

namespace groomlab {

namespace {

constexpr float kTwoPi = 6.28318530718f;


float paramAt(std::size_t i, std::size_t n) { return n > 1 ? static_cast<float>(i) / static_cast<float>(n - 1) : 0.0f; }

// A per-point layer resampled along the guide to n points (the values sit
// evenly along it, as a child's points sit on its parent's).
std::vector<float> resampleLayer(const std::vector<float>& values, std::size_t n) {
    if (values.size() == n) return values;
    std::vector<float> out(n);
    for (std::size_t i = 0; i < n; ++i) out[i] = sampleEven(values, paramAt(i, n), 0.0f);
    return out;
}

// Per-point layers resampled to the guide's point count.
void fitLayers(HierarchyGuide& g) {
    for (auto& [name, values] : g.pointAttributes) {
        if (values.size() != g.points.size()) values = resampleLayer(values, g.points.size());
    }
}

// The root footprint a shaped tube's children root on (GuideHierarchy::resolveFollower): the
// parent's root section turned from its root direction toward the scalp's normal there (the
// smallest turn, as TubeSpine::setRootSurface lays it for strands), all of the way for a parent
// leaning kSlanted or more from the normal, none up to kUpright (its children snapped onto the
// scalp from the root section, as always), smoothly between. A child's shift onto it fades out
// along the parent by (1 - t / join)^2, join a few root extents (TubeSpine::rootJoin's).
struct FootprintTurn {
    bool active = false;
    Rotation turn, back;  // section to footprint, and back
    float join = 1.0f;
    float fade(float t) const {
        if (!active) return 0.0f;
        const float f = std::max(1.0f - t / join, 0.0f);
        return f * f;
    }
};

FootprintTurn footprintTurn(const HierarchyGuide& parent, const Frame& rootFrame, float scale) {
    FootprintTurn out;
    if (!parent.tube.shaped() || !(parent.rootNormal.length() > 0.0f) || parent.points.size() < 2) return out;
    constexpr float kUpright = 0.5235988f, kSlanted = 1.0471976f;  // 30 and 60 degrees
    const Vec3f normal = parent.rootNormal.normalized();
    const Vec3f tangent = rootFrame.tangent;
    const float c = std::clamp(tangent.dot(normal), -1.0f, 1.0f);
    const float w = smoothstep(0.0f, 1.0f, (std::acos(c) - kUpright) / (kSlanted - kUpright));
    if (!(w > 0.0f) || c < -1.0f + 1e-4f) return out;
    const Vec3f target = (tangent * (1.0f - w) + normal * w).normalized();
    out.turn = Rotation(tangent, target);
    out.back = Rotation(target, tangent);
    const TubeSection root = parent.tube.sectionAt(0.0f);
    const float extent = root.width * scale * std::max(1.0f, root.aspect);
    float length = 0.0f;
    for (std::size_t i = 1; i < parent.points.size(); ++i) length += (parent.points[i] - parent.points[i - 1]).length();
    constexpr float kJoinExtents = 3.0f;
    out.join = length > 0.0f ? std::clamp(kJoinExtents * extent / length, 1e-3f, 1.0f) : 1.0f;
    out.active = true;
    return out;
}

// Where a plain tube's children root (GuideHierarchy::resolveFollower): around the parent's root
// in the parent's root frame stood upright on the scalp (its frame up laid across the scalp's
// normal there), not in the frame of the way it leaves. So combing a parent, however it bends at its root, reshapes its
// children but never slides their roots across the scalp (nor binds the strands round them again:
// Interpolate's binding follows guide roots). For a parent leaving along the normal the two frames
// are one: nothing moves. A child's shift onto its anchored root fades out along it as the snap
// onto the scalp does, (1 - t)^2. Shaped tubes root on their footprint instead (footprintTurn), a
// slice of a drawn root in its root.
struct RootAnchor {
    bool active = false;
    Frame upright;  // the parent's root frame stood on the scalp
    float fade(float t) const {
        if (!active) return 0.0f;
        const float f = 1.0f - t;
        return f * f;
    }
};

RootAnchor rootAnchor(const HierarchyGuide& parent) {
    RootAnchor out;
    if (parent.tube.shaped() || !(parent.rootNormal.length() > 0.0f) || parent.points.size() < 2) return out;
    // Its frame up as a brush first found it (anchorUp: kept in the scalp's frame and saved, so it
    // stays to the bit however the parent is reshaped after; nothing of it is an earlier
    // evaluation's), laid across the scalp's normal there.
    const Vec3f normal = parent.rootNormal.normalized();
    const Vec3f frameUp = parent.anchorUp.length() > 0.0f ? parent.anchorUp : parent.frameUp;
    const Vec3f up = frameUp - normal * frameUp.dot(normal);
    out.upright.tangent = normal;
    out.upright.normal = up.length() > 1e-6f ? up.normalized() : anyPerpendicular(normal);
    out.upright.binormal = normal.cross(out.upright.normal);
    out.active = true;
    return out;
}

// A slice's points out of the scalp (resolveFollower): each point under it (belowScalpAt: across
// the surface, not off past an open border) lifted along the scalp's normal to `clearance(t)`
// above it, and the lift carried smoothly onto its neighbours, fading over `reach` along the
// guide, so the guide rises over the scalp in one smooth curve. Pressing each point onto its own closest scalp point (as it
// was) crumpled a tube's base where a combed parent's sections dip into the head (issue #110), and
// took a point hanging past the open edge of a scalp up to that edge (issue #111). The root stays.
// Only the points `counts(i)` allows are lifted from (the others left to clip, as their parent
// does). False when no point was under the scalp.
bool liftOffScalp(std::vector<Vec3f>& points, const ScalpMesh& scalp, float reach, const std::function<float(float)>& clearance,
                  const std::function<bool(std::size_t)>& counts) {
    const std::size_t n = points.size();
    if (n < 2 || !(reach > 0.0f)) return false;
    std::vector<float> depth(n, 0.0f), arc(n, 0.0f);
    std::vector<Vec3f> normal(n);
    bool any = false;
    for (std::size_t i = 1; i < n; ++i) {
        arc[i] = arc[i - 1] + (points[i] - points[i - 1]).length();
        const SurfacePoint sp = scalp.closestPoint(points[i]);
        if (sp.root.face < 0) continue;
        normal[i] = sp.normal.normalized();
        if (!belowScalpAt(points[i], sp) || (counts && !counts(i))) continue;
        const float above = clearance ? clearance(static_cast<float>(i) / static_cast<float>(n - 1)) : 0.0f;
        depth[i] = above - (points[i] - sp.position).dot(normal[i]);
        any = any || depth[i] > 0.0f;
    }
    if (!any) return false;
    for (std::size_t i = 1; i < n; ++i) {
        float lift = 0.0f;
        for (std::size_t j = 1; j < n; ++j) {
            if (depth[j] <= 0.0f) continue;
            const float k = 1.0f - std::fabs(arc[i] - arc[j]) / reach;
            if (k > 0.0f) lift = std::max(lift, depth[j] * k * k * (3.0f - 2.0f * k));  // (smoothstep)
        }
        if (lift > 0.0f && normal[i].length() > 0.5f) points[i] += normal[i] * lift;
    }
    return true;
}

// A primary about to be reshaped (setPoints, pose): its frame up as it is now, kept as the one its
// plain tube's children root round (HierarchyGuide::anchored), once. Bound guides only (its frame
// up in its root's scalp frame is known).
void anchorFrameUp(HierarchyGuide& g) {
    if (g.anchored || g.followsParent() || g.rootLocal.empty()) return;
    g.anchored = true;
    g.anchorUpLocal = g.frameUpLocal;
}

// A shaped tube's roll on the scalp (TubeProfile::roll): per guide point, the angle its sections
// turn from the guide's rotation-minimizing frames (`frames`) so that, at twist 0, the section's
// height (v) points off the scalp and its width (u) lies along it, all along the guide: the
// scalp's normal at the point nearest each guide point, taken across the guide. It holds
// where the guide lies within kNear section extents of the scalp (on it, not standing off it) and leans at least 30 degrees
// off the normal there; farther off (none past kFar extents) or more upright, the sections keep
// the roll they had before (the frames carried on), so a lock hanging off the head keeps the
// way it left it. Evened out along the guide; empty when it is 0 all along.
std::vector<float> sectionRoll(const std::vector<Vec3f>& points, const std::vector<Frame>& frames, const TubeProfile& tube,
                               const ScalpMesh& scalp, float scale) {
    constexpr float kNear = 0.75f, kFar = 1.5f;
    constexpr float kPi = 3.14159265358979f;
    const std::size_t n = points.size();
    std::vector<float> roll(n, 0.0f);
    float last = 0.0f;
    bool any = false;
    for (std::size_t i = 0; i < n; ++i) {
        const float t = paramAt(i, n);
        const float width = tube.widthAt(t) * scale;
        const float extent = std::max(width, width * tube.aspectAt(t));
        float target = last, weight = 0.0f;
        if (extent > 0.0f) {
            const SurfacePoint sp = scalp.closestPoint(points[i], kFar * extent);
            if (sp.root.face >= 0) {
                const Vec3f nrm = scalp.normal(sp.root);
                const Vec3f& tan = frames[i].tangent;
                const Vec3f across = nrm - tan * tan.dot(nrm);
                const float len = across.length();
                const float nl = std::max(nrm.length(), 1e-12f);
                if (len > 1e-4f * nl) {
                    const float d = (sp.position - points[i]).length();
                    weight = (1.0f - smoothstep(0.0f, 1.0f, (d - kNear * extent) / ((kFar - kNear) * extent))) *
                             smoothstep(0.0f, 1.0f, len / nl / 0.5f);
                    // The angle turning the binormal onto `across` about the tangent (twist's way:
                    // v = cos * binormal - sin * normal).
                    target = std::atan2(-across.dot(frames[i].normal), across.dot(frames[i].binormal));
                    while (target - last > kPi) target -= 2.0f * kPi;  // the nearest turn to the last
                    while (target - last < -kPi) target += 2.0f * kPi;
                }
            }
        }
        roll[i] = last + (target - last) * weight;
        last = roll[i];
        any = any || std::abs(roll[i]) > 1e-6f;
    }
    if (!any) return {};
    for (int pass = 0; pass < 2; ++pass) {  // evened out, the root's kept
        std::vector<float> next = roll;
        for (std::size_t i = 1; i < n; ++i) next[i] = (roll[i - 1] + 2.0f * roll[i] + roll[std::min(i + 1, n - 1)]) * 0.25f;
        roll.swap(next);
    }
    return roll;
}

// Each point's arc length along a polyline from its first.
std::vector<float> arcLengthsOf(const std::vector<Vec3f>& pts) {
    std::vector<float> arc(pts.size(), 0.0f);
    for (std::size_t i = 1; i < pts.size(); ++i) arc[i] = arc[i - 1] + (pts[i] - pts[i - 1]).length();
    return arc;
}

// The point and frame arc length `s` along a polyline (its points' frames between them, made
// orthonormal again); past either end, on along the end's tangent with the end's frame.
struct AlongCurve {
    Vec3f point;
    Frame frame;
};
AlongCurve alongCurve(const std::vector<Vec3f>& pts, const std::vector<Frame>& frames, const std::vector<float>& arc, float s) {
    const std::size_t n = pts.size();
    if (n == 0) return {};
    if (n == 1 || s <= 0.0f) return {pts.front() + frames.front().tangent * std::min(s, 0.0f), frames.front()};
    if (s >= arc.back()) return {pts.back() + frames.back().tangent * (s - arc.back()), frames.back()};
    const std::size_t k = std::min<std::size_t>(
        static_cast<std::size_t>(std::upper_bound(arc.begin(), arc.end(), s) - arc.begin()) - 1, n - 2);
    const float span = arc[k + 1] - arc[k];
    const float f = span > 0.0f ? std::clamp((s - arc[k]) / span, 0.0f, 1.0f) : 0.0f;
    AlongCurve out;
    out.point = pts[k] + (pts[k + 1] - pts[k]) * f;
    Vec3f tangent = frames[k].tangent * (1.0f - f) + frames[k + 1].tangent * f;
    tangent = tangent.length() > 1e-12f ? tangent.normalized() : frames[k].tangent;
    Vec3f normal = frames[k].normal * (1.0f - f) + frames[k + 1].normal * f;
    normal = normal - tangent * normal.dot(tangent);
    normal = normal.length() > 1e-12f ? normal.normalized() : frames[k].normal;
    out.frame.tangent = tangent;
    out.frame.normal = normal;
    out.frame.binormal = tangent.cross(normal);
    return out;
}

Vec3f rotateXY(const Vec3f& v, float angle) {
    const float c = pm::cos(angle), s = pm::sin(angle);
    return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}

Vec3f rootTangent(const std::vector<Vec3f>& pts) {
    return pts.size() >= 2 ? (pts[1] - pts[0]).normalized() : Vec3f(0, 1, 0);
}

// The way across a guide along the scalp (normal n at its root): perpendicular to n and to the
// way the guide lies over the scalp (root to tip, else its root direction, taken into the scalp's
// tangent plane), turned so a frame started from it has its binormal off the scalp. `fallback`
// for a guide standing straight off the scalp.
Vec3f acrossScalp(const std::vector<Vec3f>& pts, const Vec3f& n, const Vec3f& fallback) {
    if (pts.size() < 2 || !(n.length() > 0.0f)) return fallback;
    const Vec3f unit = n.normalized();
    for (const Vec3f& way : {pts.back() - pts.front(), pts[1] - pts[0]}) {
        const Vec3f flat = way - unit * way.dot(unit);
        if (flat.length() > 1e-3f * way.length() && flat.length() > 1e-12f) return unit.cross(flat).normalized();
    }
    return fallback;
}

// Surface frame at a root: normal = the smooth surface normal (local y),
// the root face's first edge made perpendicular to it (local x), and their
// cross product (local z).
Frame rootFrame(const ScalpMesh& scalp, const StrandRoot& root) {
    const auto& tri = scalp.triangles()[root.face];
    const Vec3f n = scalp.normal(root);
    Vec3f edge = scalp.points()[tri[1]] - scalp.points()[tri[0]];
    edge = edge - n * edge.dot(n);
    const Vec3f e1 = edge.length() > 1e-9f ? edge.normalized() : anyPerpendicular(n);
    Frame f;
    f.normal = e1;              // local x
    f.binormal = n;             // local y
    f.tangent = e1.cross(n);    // local z (so binormal = tangent x normal)
    return f;
}

bool isBound(const HierarchyGuide& g, const ScalpMesh& scalp) {
    return g.root.face >= 0 && static_cast<std::size_t>(g.root.face) < scalp.triangleCount() &&
           !g.rootLocal.empty() && g.rootLocal.size() == g.points.size();
}

// `scale`: the size shown (GuideHierarchy::setScale): the world shape is that times what is stored.
void bind(HierarchyGuide& g, const ScalpMesh& scalp, float scale) {
    const Frame f = rootFrame(scalp, g.root);
    const Vec3f origin = scalp.position(g.root);
    g.rootLocal.resize(g.points.size());
    for (std::size_t i = 0; i < g.points.size(); ++i) g.rootLocal[i] = f.toLocal(g.points[i] - origin) * (1.0f / scale);
    g.frameUpLocal = f.toLocal(g.frameUp);
}

void rebuildFromRoot(HierarchyGuide& g, const ScalpMesh& scalp, float scale) {
    const Frame f = rootFrame(scalp, g.root);
    const Vec3f origin = scalp.position(g.root);
    for (std::size_t i = 0; i < g.points.size(); ++i) g.points[i] = origin + f.toWorld(g.rootLocal[i] * scale);
    g.frameUp = f.toWorld(g.frameUpLocal);
}


std::uint64_t hashVec(std::uint64_t h, const Vec3f& v) { return hashFloat(hashFloat(hashFloat(h, v.x), v.y), v.z); }

}  // namespace

// ---------------------------------------------------------------------------


std::vector<Frame> HierarchyGuide::frames() const {
    return rotationMinimizingFrames(points.data(), points.size(), frameUp);
}

// ---------------------------------------------------------------------------
// Groups

void GuideHierarchy::setGroupColor(GroupId id, const std::array<float, 3>& linearRgb) {
    for (GuideGroup& g : groups_) {
        if (g.id == id) {
            g.hasColor = true;
            g.color = linearRgb;
            return;
        }
    }
    throw std::invalid_argument("setGroupColor: unknown group");
}

void GuideHierarchy::setGroupSegments(GroupId id, int segments) {
    if (segments < 0 || segments > 256) throw std::invalid_argument("setGroupSegments: segments are 0 to 256");
    for (GuideGroup& g : groups_) {
        if (g.id == id) {
            if (g.segments != segments) invalidateHash();
            g.segments = segments;
            return;
        }
    }
    throw std::invalid_argument("setGroupSegments: unknown group");
}

void GuideHierarchy::setGroupSegmentLength(GroupId id, float length) {
    if (!(length >= 0.0f) || !std::isfinite(length)) throw std::invalid_argument("setGroupSegmentLength: a length of 0 or more");
    for (GuideGroup& g : groups_) {
        if (g.id == id) {
            if (g.segmentLength != length) invalidateHash();
            g.segmentLength = length;
            return;
        }
    }
    throw std::invalid_argument("setGroupSegmentLength: unknown group");
}

namespace {

// Segments for a curve `length` long at `segmentLength` a segment (1 to 256).
int segmentsAlong(float length, float segmentLength) {
    if (!(segmentLength > 0.0f) || !(length > 0.0f)) return 1;
    return static_cast<int>(std::clamp(std::lround(length / segmentLength), 1L, 256L));
}

}  // namespace

int GuideHierarchy::segmentsFor(GroupId id, float length) const {
    const GuideGroup* g = group(id);
    if (!g) return 0;
    if (g->segmentLength > 0.0f) return segmentsAlong(length, g->segmentLength);
    return g->segments;
}

std::vector<Vec3f> GuideHierarchy::withGroupSegments(GroupId id, std::vector<Vec3f> points) const {
    if (points.size() < 2) return points;
    const int segments = segmentsFor(id, arcLength(points.data(), points.size()));
    if (segments < 1) return points;
    return resampleSmoothCurve(points.data(), points.size(), static_cast<std::size_t>(segments) + 1);
}

float GuideHierarchy::segmentLengthFor(const std::vector<GuideId>& ids, int segments) const {
    if (segments < 1) return 0.0f;
    double total = 0.0;
    std::size_t count = 0;
    for (const GuideId id : ids) {
        const HierarchyGuide* g = guide(id);
        float frozen = 0.0f;
        if (!g || g->points.size() < 2 || (effectiveAttribute(*g, "freeze", &frozen) && frozen >= 0.5f)) continue;
        total += arcLength(g->points.data(), g->points.size());
        ++count;
    }
    if (count == 0 || !(total > 0.0)) return 0.0f;
    return static_cast<float>(total / static_cast<double>(count) / segments);
}

std::size_t GuideHierarchy::resampleByLength(const std::vector<GuideId>& ids, float length, bool groupWide) {
    if (!(length > 0.0f)) throw std::invalid_argument("resampleByLength: a segment length above 0");
    std::size_t count = 0;
    for (const GuideId id : ids) {
        const HierarchyGuide* g = guide(id);
        if (!g) throw std::invalid_argument("resample: no guide " + std::to_string(id));
        float frozen = 0.0f;
        if (g->points.size() < 2 || (effectiveAttribute(*g, "freeze", &frozen) && frozen >= 0.5f)) continue;
        if (groupWide && g->ownSegments) continue;
        const int segments = segmentsAlong(arcLength(g->points.data(), g->points.size()), length);
        if (!groupWide) {
            // (picked guides: their own count, unless their group goes by this very length)
            const GuideGroup* grp = group(g->group);
            const bool own = !grp || grp->segmentLength != length;
            if (own != g->ownSegments) invalidateHash();
            mutableGuide(id)->ownSegments = own;
        }
        setPoints(id, resampleSmoothCurve(g->points.data(), g->points.size(), static_cast<std::size_t>(segments) + 1));
        ++count;
    }
    return count;
}

std::size_t GuideHierarchy::resample(const std::vector<GuideId>& ids, int segments, bool groupWide) {
    if (segments < 1 || segments > 256) throw std::invalid_argument("resample: segments are 1 to 256");
    std::size_t count = 0;
    for (const GuideId id : ids) {
        const HierarchyGuide* g = guide(id);
        if (!g) throw std::invalid_argument("resample: no guide " + std::to_string(id));
        float frozen = 0.0f;
        if (g->points.size() < 2 || (effectiveAttribute(*g, "freeze", &frozen) && frozen >= 0.5f)) continue;
        if (groupWide && g->ownSegments) continue;
        if (!groupWide) {
            const GuideGroup* grp = group(g->group);
            const bool own = !grp || grp->segments != segments;
            if (own != g->ownSegments) invalidateHash();
            mutableGuide(id)->ownSegments = own;
        }
        setPoints(id, resampleSmoothCurve(g->points.data(), g->points.size(), static_cast<std::size_t>(segments) + 1));
        ++count;
    }
    return count;
}

int GuideHierarchy::resetGroupSegments(GroupId id) {
    const GuideGroup* grp = group(id);
    if (!grp) throw std::invalid_argument("resetGroupSegments: unknown group");
    const std::vector<GuideId> ids = guidesInGroup(id);
    int segments = grp->segments;
    if (segments < 1) {
        // The most common count, of the guides that follow the group (else of all of them).
        std::map<int, std::size_t> counts, all;
        for (const GuideId g : ids) {
            const HierarchyGuide& guide = *this->guide(g);
            if (guide.points.size() < 2) continue;
            const int n = static_cast<int>(guide.points.size()) - 1;
            ++all[n];
            if (!guide.ownSegments) ++counts[n];
        }
        const std::map<int, std::size_t>& from = counts.empty() ? all : counts;
        if (from.empty()) return 0;
        segments = std::max_element(from.begin(), from.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
        setGroupSegments(id, std::min(segments, 256));
        segments = std::min(segments, 256);
    }
    std::vector<GuideId> follow;
    for (const GuideId g : ids) {
        float frozen = 0.0f;
        const HierarchyGuide& guide = *this->guide(g);
        if (effectiveAttribute(guide, "freeze", &frozen) && frozen >= 0.5f) continue;
        if (guide.ownSegments) {
            invalidateHash();
            mutableGuide(g)->ownSegments = false;
        }
        follow.push_back(g);
    }
    if (grp->segmentLength > 0.0f) {  // (by length: each guide its length's share)
        resampleByLength(follow, grp->segmentLength, true);
    } else {
        resample(follow, segments, true);
    }
    return segments;
}

std::string guideGroupName(const std::string& text) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; };
    std::size_t begin = 0, end = text.size();
    while (begin < end && space(text[begin])) ++begin;
    while (end > begin && space(text[end - 1])) --end;
    std::string name = text.substr(begin, end - begin);
    for (char& c : name) {
        if (space(c) || c == ',' || c == ':') c = '_';
    }
    return name;
}

GroupId GuideHierarchy::addGroup(const std::string& given, GroupId parent) {
    invalidateHash();
    const std::string name = guideGroupName(given);
    if (parent != kNoGroup && !group(parent)) throw std::invalid_argument("addGroup: unknown parent group");
    if (findGroup(name) != kNoGroup) throw std::invalid_argument("addGroup: group '" + name + "' exists");
    groups_.push_back({nextGroupId_++, name, parent});
    return groups_.back().id;
}

const GuideGroup* GuideHierarchy::group(GroupId id) const {
    for (const GuideGroup& g : groups_) {
        if (g.id == id) return &g;
    }
    return nullptr;
}

std::size_t GuideHierarchy::resampleGuides(const std::vector<GuideId>& ids, int segments, bool groupWide, GroupId group, int level,
                                           bool byLength) {
    if (segments < 1 || segments > 256) throw std::invalid_argument("resample: segments are 1 to 256");
    const float length = byLength ? segmentLengthFor(ids, segments) : 0.0f;
    if (groupWide) {
        std::vector<GroupId> targets;
        for (const GuideGroup& g : groups_) {
            if (group != kNoGroup ? g.id == group : (level < 0 || groupDepth(g.id) == level)) targets.push_back(g.id);
        }
        for (const GroupId g : targets) {
            setGroupSegments(g, segments);
            setGroupSegmentLength(g, length);  // (0: one count for every guide again)
        }
    }
    if (byLength && length > 0.0f) return resampleByLength(ids, length, groupWide);
    return resample(ids, segments, groupWide);
}

std::string GuideHierarchy::childGroupFor(GroupId parent) const {
    for (const GuideGroup& g : groups_) {
        if (g.parent == parent) return g.name;
    }
    const GuideGroup* p = group(parent);
    return freeGroupName((p ? p->name : std::string("group")) + "_children");
}

std::string GuideHierarchy::freeGroupName(const std::string& base) const {
    if (findGroup(base) == kNoGroup) return base;
    for (int k = 2;; ++k) {
        const std::string name = base + std::to_string(k);
        if (findGroup(name) == kNoGroup) return name;
    }
}

GroupId GuideHierarchy::findGroup(const std::string& name) const {
    for (const GuideGroup& g : groups_) {
        if (g.name == name) return g.id;
    }
    // A name as typed ("Left brow"): the group it made (Left_brow).
    const std::string kept = guideGroupName(name);
    if (kept == name) return kNoGroup;
    for (const GuideGroup& g : groups_) {
        if (g.name == kept) return g.id;
    }
    return kNoGroup;
}

int GuideHierarchy::groupDepth(GroupId id) const {
    int depth = -1;
    for (const GuideGroup* g = group(id); g; g = group(g->parent)) {
        ++depth;
        if (depth > static_cast<int>(groups_.size())) return -1;  // cycle guard
    }
    return depth;
}

int GuideHierarchy::maxDepth() const {
    int depth = -1;
    for (const GuideGroup& g : groups_) depth = std::max(depth, groupDepth(g.id));
    return depth;
}

std::set<GroupId> GuideHierarchy::deepestGroups() const {
    std::set<GroupId> holding, above;
    for (const HierarchyGuide& g : guides_) {
        if (g.points.size() >= 2) holding.insert(g.group);
    }
    for (const GroupId id : holding) {
        const GuideGroup* grp = group(id);
        for (int depth = 0; grp && grp->parent != kNoGroup && depth < 64; ++depth) {
            above.insert(grp->parent);
            grp = group(grp->parent);
        }
    }
    std::set<GroupId> out;
    for (const GroupId id : holding) {
        if (!above.count(id)) out.insert(id);
    }
    return out;
}

void GuideHierarchy::renameGroup(GroupId id, const std::string& given) {
    invalidateHash();
    const std::string name = guideGroupName(given);
    if (name.empty()) throw std::invalid_argument("a guide group needs a name");
    const GroupId existing = findGroup(name);
    if (existing != kNoGroup && existing != id) throw std::invalid_argument("a guide group named '" + name + "' exists");
    for (GuideGroup& g : groups_) {
        if (g.id == id) {
            g.name = name;
            return;
        }
    }
    throw std::invalid_argument("no such guide group");
}

void GuideHierarchy::removeGroup(GroupId id) {
    invalidateHash();
    std::set<GroupId> doomed{id};
    for (bool grew = true; grew;) {
        grew = false;
        for (const GuideGroup& g : groups_) {
            if (doomed.count(g.parent) && doomed.insert(g.id).second) grew = true;
        }
    }
    groups_.erase(std::remove_if(groups_.begin(), groups_.end(), [&](const GuideGroup& g) { return doomed.count(g.id) > 0; }),
                  groups_.end());
    guides_.erase(std::remove_if(guides_.begin(), guides_.end(),
                                 [&](const HierarchyGuide& g) { return doomed.count(g.group) > 0; }),
                  guides_.end());
    rebuildIndex();
    pruneOwnedTubeShapes();
}

// ---------------------------------------------------------------------------
// Guides

void GuideHierarchy::pruneOwnedTubeShapes() {
    const std::string prefix = kOwnedTubeShapePrefix;
    std::set<std::string> used;
    for (const HierarchyGuide& g : guides_) {
        if (g.tube.custom) used.insert(g.tube.custom->name);
        for (const std::optional<TubeShapeRef>* ref : {&g.tube.midShape, &g.tube.tipShape}) {  // (a mid or tip profile)
            if (*ref && (*ref)->custom) used.insert((*ref)->custom->name);
        }
    }
    for (auto it = tubeShapes_.begin(); it != tubeShapes_.end();) {
        if (it->first.compare(0, prefix.size(), prefix) == 0 && !used.count(it->first)) {
            it = tubeShapes_.erase(it);
        } else {
            ++it;
        }
    }
}

void GuideHierarchy::rebuildIndex() {
    invalidateHash();
    index_.clear();
    for (std::size_t i = 0; i < guides_.size(); ++i) index_[guides_[i].id] = i;
}

GuideId GuideHierarchy::nextGuideId() {
    invalidateHash();
    while (index_.count(nextGuideId_)) ++nextGuideId_;
    return nextGuideId_++;
}

const HierarchyGuide* GuideHierarchy::guide(GuideId id) const {
    auto it = index_.find(id);
    return it == index_.end() ? nullptr : &guides_[it->second];
}

HierarchyGuide* GuideHierarchy::mutableGuide(GuideId id) {
    invalidateHash();
    auto it = index_.find(id);
    return it == index_.end() ? nullptr : &guides_[it->second];
}

GuideId GuideHierarchy::addGuide(GroupId groupId, std::vector<Vec3f> points, TubeProfile tube, GuideId id) {
    invalidateHash();
    const GuideGroup* g = group(groupId);
    if (!g) throw std::invalid_argument("addGuide: unknown group");
    if (g->parent != kNoGroup) throw std::invalid_argument("addGuide: primary guides belong in root groups");
    if (id == kNoGuide) id = nextGuideId();
    if (index_.count(id)) throw std::invalid_argument("addGuide: duplicate guide id");

    HierarchyGuide guide;
    guide.id = id;
    guide.group = groupId;
    guide.tube = std::move(tube);
    adoptTubeShape(guide.tube);
    guide.frameUp = anyPerpendicular(rootTangent(points));
    guide.rootPinned = true;  // (issue 116: a new tube's root fixed on the scalp as it lies when first evaluated)
    guide.points = std::move(points);
    index_[id] = guides_.size();
    guides_.push_back(std::move(guide));
    return id;
}

std::vector<GuideId> GuideHierarchy::addBakedGuides(const std::string& name, const GuideSet& guides, TubeProfile tube) {
    GroupId gid = findGroup(name);
    if (gid == kNoGroup) {
        gid = addGroup(name);
    } else if (groupDepth(gid) != 0) {
        throw std::invalid_argument("'" + name + "' is a child group: bake into a root group");
    }
    const std::vector<GuideId> ids = addGuides(gid, guides, tube);
    for (const GuideId id : ids) setPoints(id, withGroupSegments(gid, guide(id)->points));  // the group's segments, if it has its own
    return ids;
}

std::vector<GuideId> GuideHierarchy::addGuides(GroupId groupId, const GuideSet& set, TubeProfile tube) {
    invalidateHash();
    std::vector<GuideId> added;
    added.reserve(set.size());
    guides_.reserve(guides_.size() + set.size());  // (a large set, a SculptStrands node's strands: no copies as it grows)
    for (const Guide& g : set.guides()) {
        if (g.points.size() < 2) continue;
        const GuideId wanted = g.id != kNoGuide && !index_.count(g.id) ? g.id : kNoGuide;
        TubeProfile own = tube;
        if (g.hasTube) {  // a hierarchy's guide carries its tube, at the size shown there
            own = g.tube;
            own.scaleWidth(1.0f / scale_);
        }
        const GuideId id = addGuide(groupId, g.points, std::move(own), wanted);
        HierarchyGuide* h = mutableGuide(id);
        h->attributes = g.attributes;
        h->pointAttributes = g.pointAttributes;
        if (g.hasTube) h->frameUp = g.frameUp;  // (its tube's twist is from that frame: a Braid's sections)
        fitLayers(*h);
        h->root = g.root;  // kept when the set was rooted on the same scalp; re-rooted otherwise
        added.push_back(id);
    }
    return added;
}

std::vector<GuideId> GuideHierarchy::guidesInGroup(GroupId groupId) const {
    std::vector<GuideId> ids;
    for (const HierarchyGuide& g : guides_) {
        if (g.group == groupId) ids.push_back(g.id);
    }
    return ids;
}

std::vector<GuideId> GuideHierarchy::childrenOf(GuideId parent) const {
    std::vector<GuideId> ids;
    for (const HierarchyGuide& g : guides_) {
        if (g.parent == parent) ids.push_back(g.id);
    }
    return ids;
}

GroupId GuideHierarchy::generateChildren(GroupId parentGroup, const std::string& childGroupName,
                                         const ChildGenerationParams& params, const std::vector<GuideId>* parents) {
    invalidateHash();
    if (!group(parentGroup)) throw std::invalid_argument("generateChildren: unknown parent group");
    std::vector<GuideId> chosen = parents ? *parents : guidesInGroup(parentGroup);
    for (const GuideId id : chosen) {
        const HierarchyGuide* g = guide(id);
        if (!g || g->group != parentGroup) {
            throw std::invalid_argument("generateChildren: guide " + std::to_string(id) + " is not in the parent group");
        }
    }
    GroupId childGroup = findGroup(childGroupName);
    if (childGroup == kNoGroup) {
        childGroup = addGroup(childGroupName, parentGroup);
    } else if (group(childGroup)->parent != parentGroup) {
        throw std::invalid_argument("generateChildren: group '" + childGroupName + "' belongs to another parent group");
    } else {
        // Regenerating: the chosen parents' current children there make way.
        const std::set<GuideId> regenerate(chosen.begin(), chosen.end());
        std::vector<GuideId> old;
        for (const HierarchyGuide& g : guides_) {
            if (g.group == childGroup && regenerate.count(g.parent)) old.push_back(g.id);
        }
        if (!old.empty()) removeGuides(old);
    }

    std::vector<GuideId> made;
    for (const GuideId parentId : chosen) {
        // The parent's frames, once for all its children (a shaped tube's children start theirs from its root's).
        const std::vector<Frame> parentFrames = guide(parentId)->frames();
        for (std::size_t k = 0; k < params.count; ++k) {
            const HierarchyGuide& parent = *guide(parentId);  // re-fetch: guides_ grows below
            const std::size_t n = parent.points.size();
            if (n < 2) break;

            GuideId id = hashCombine(hashCombine(hash64(parentId), params.seed), k);
            while (id == kNoGuide || index_.count(id)) id = hash64(id);  // keep IDs stable, unique and nonzero

            if (params.split) {
                // A slice of the parent's section: across its longer side at the root, centered.
                const TubeSection root = parent.tube.sectionAt(0.0f);
                const bool across = root.aspect <= 1.0f;  // the width is the longer side: cut it
                const float slices = static_cast<float>(params.count);
                const float center = -1.0f + (2.0f * static_cast<float>(k) + 1.0f) / slices;
                const Vec3f at = across ? Vec3f(center, 0.0f, 0.0f) : Vec3f(0.0f, center, 0.0f);
                HierarchyGuide child;
                child.id = id;
                child.group = childGroup;
                child.parent = parentId;
                child.tube = parent.tube;
                child.tube.roll.clear();
                if (across) {
                    child.tube.scaleWidth(1.0f / slices);
                    for (float& a : child.tube.aspect) a = std::clamp(a * slices, kMinTubeAspect, kMaxTubeAspect);
                } else {
                    for (float& a : child.tube.aspect) a = std::clamp(a / slices, kMinTubeAspect, kMaxTubeAspect);
                }
                child.offsets.assign(n, at);
                child.offsetsAlongCurve = followsAlongCurve(child);
                child.frameUp = parentFrames.empty() ? parent.frameUp : parentFrames.front().normal;
                resolveFollower(child, parent, nullptr, &parentFrames);
                child.frameUp = parentFrames.empty() ? parent.frameUp : parentFrames.front().normal;
                index_[id] = guides_.size();
                guides_.push_back(std::move(child));
                made.push_back(id);
                continue;
            }

            Rng rng(id);
            const float u = rng.nextFloat();
            const float angle = kTwoPi * rng.nextFloat();
            const Vec3f dir(pm::cos(angle), pm::sin(angle), 0.0f);
            Vec3f rootXY = dir * (params.rootSpread * std::sqrt(u));
            // Drawn y first, then x, one statement each: C++ leaves the order of a call's
            // arguments to the compiler, and this is the order MSVC gave, kept everywhere.
            const float jitterY = rng.uniform(-1, 1);
            const float jitterX = rng.uniform(-1, 1);
            Vec3f tipXY = dir * (params.tipSpread * std::sqrt(u)) + Vec3f(jitterX, jitterY, 0.0f) * params.jitter;
            if (!parent.tube.roundShape()) {
                // Inside the shape's outline (uniform over its area) rather than a disc.
                const SectionPoint p = randomPointInTubeShape(parent.tube, hashCombine(id, 0x7B5Eu));
                const Vec3f spot(p.u, p.v, 0.0f);
                rootXY = spot * params.rootSpread;
                tipXY = spot * params.tipSpread + Vec3f(jitterX, jitterY, 0.0f) * params.jitter;
            }

            HierarchyGuide child;
            child.id = id;
            child.group = childGroup;
            child.parent = parentId;
            child.tube = parent.tube;
            child.tube.scaleWidth(params.childTubeScale);
            child.offsets.resize(n);
            for (std::size_t i = 0; i < n; ++i) {
                const float t = paramAt(i, n);
                child.offsets[i] = rotateXY(rootXY * (1.0f - t) + tipXY * t, params.twist * t);
            }
            child.offsetsAlongCurve = followsAlongCurve(child);
            resolveFollower(child, parent, nullptr, &parentFrames);
            if (!parent.tube.shaped()) child.frameUp = anyPerpendicular(rootTangent(child.points));

            index_[id] = guides_.size();
            guides_.push_back(std::move(child));
            made.push_back(id);
        }
    }
    // A child group with segments of its own: the children rebuilt to them (their parents' count
    // otherwise).
    if (group(childGroup)->segments > 0) {
        for (const GuideId id : made) setPoints(id, withGroupSegments(childGroup, guide(id)->points));
    }
    return childGroup;
}

// ---------------------------------------------------------------------------
// Evaluation and editing

GuideId GuideHierarchy::addChildGuide(GroupId groupId, GuideId parentId, std::vector<Vec3f> points,
                                      std::optional<TubeProfile> tube) {
    invalidateHash();
    const GuideGroup* g = group(groupId);
    if (!g || g->parent == kNoGroup) throw std::invalid_argument("addChildGuide: not a child group");
    const HierarchyGuide* parent = guide(parentId);
    if (!parent || parent->group != g->parent) {
        throw std::invalid_argument("addChildGuide: the parent must be in the group's parent group");
    }
    if (points.size() < 2) throw std::invalid_argument("addChildGuide: a guide needs at least 2 points");
    HierarchyGuide child;
    child.id = nextGuideId();
    child.group = groupId;
    child.parent = parentId;
    if (tube && !tube->width.empty()) {
        child.tube = std::move(*tube);
        adoptTubeShape(child.tube);
    } else {
        child.tube = parent->tube;
        child.tube.scaleWidth(0.35f);
    }
    // A shaped parent's children start their frames from its root's (resolveFollower keeps them so).
    child.frameUp = parent->tube.shaped() ? parent->frames().front().normal : anyPerpendicular(rootTangent(points));
    child.points = std::move(points);
    bindOffsets(child, *parent);
    const GuideId id = child.id;
    index_[id] = guides_.size();
    guides_.push_back(std::move(child));
    return id;
}

const HierarchyGuide* GuideHierarchy::placeInRoot(const HierarchyGuide& g, SectionPoint* q) const {
    const HierarchyGuide* at = &g;
    std::set<GuideId> seen;
    bool any = false;
    while (at->isChild() && seen.insert(at->id).second) {
        const HierarchyGuide* parent = guide(at->parent);
        if (!parent || !isSliceOf(*at, *parent) || at->offsets.empty()) return nullptr;
        // (Its box in its parent's section: its middle, and its half-extents against the parent's.)
        const Vec3f middle = sampleEven(at->offsets, 0.0f, Vec3f{});
        const float pw = parent->tube.widthAt(0.0f), pa = parent->tube.aspectAt(0.0f);
        if (!(pw > 0.0f) || !(pa > 0.0f)) return nullptr;
        const float su = at->tube.widthAt(0.0f) / pw, sv = su * at->tube.aspectAt(0.0f) / pa;
        *q = {middle.x + su * q->u, middle.y + sv * q->v};
        at = parent;
        any = true;
    }
    return any ? at : nullptr;
}

bool GuideHierarchy::isSliceOf(const HierarchyGuide& child, const HierarchyGuide& parent) {
    // A slice of a drawn root's tube (root_tubes.h addTubeLevel): its guide in its parent's sections
    // all along, its root section its part of the parent's (not snapped onto the scalp and bent
    // there), so its tube, drawn and its hair grown joined from its root loop on the scalp as the
    // parent's are, lies exactly in its part of the parent's tube at every level.
    return isRootTube(parent.tube, 0) && isRootTube(child.tube, 0) && parent.points.size() >= 2;
}

void GuideHierarchy::resolveFollower(HierarchyGuide& child, const HierarchyGuide& parent, const ScalpMesh* scalp,
                                     const std::vector<Frame>* parentFrames) {
    invalidateHash();
    const std::size_t n = parent.points.size();
    std::vector<Frame> computed;
    if (!parentFrames || parentFrames->size() != n) computed = parent.frames();
    const std::vector<Frame>& frames = computed.empty() ? *parentFrames : computed;
    child.points.resize(n);
    const bool blended = parent.tube.blended();
    // A root tube's hierarchy: the along offset slides the point along the parent's curve (and the
    // across one sits in the frame there), not out along the parent point's tangent, so a child
    // groomed away from its parent follows the parent round a bend keeping its own shape, never
    // zig-zagging back across it (alongCurve; offsetsFromWorld's inverse).
    const bool slides = child.offsetsAlongCurve;
    const std::vector<float> arc = slides ? arcLengthsOf(parent.points) : std::vector<float>{};
    // The offsets are the parent tube's section coordinates (tube.h): across in its sections,
    // along in scene units. A plain round tube's sections (no twist, aspect 1) give the offsets
    // times the width, to the bit as before sections.
    Vec3f rootOffset;  // the root's offset (across, across, along) from the parent's root (rootAnchor)
    for (std::size_t i = 0; i < n; ++i) {
        const float t = paramAt(i, n);
        const Vec3f off = sampleEven(child.offsets, t, Vec3f{});
        // (A tube of several profiles: the offset carried along them, tube.h.)
        const SectionPoint q = blended ? tubeBlendAt(parent.tube.blendPoint(off.x, off.y), off.x, off.y, t) : SectionPoint{off.x, off.y};
        const Vec3f o = sectionOffset(parent.tube.sectionAt(t), q.u, q.v, scale_);
        if (i == 0) rootOffset = {o.x, o.y, off.z * scale_};
        if (slides) {
            const AlongCurve at = alongCurve(parent.points, frames, arc, arc[i] + off.z * scale_);
            child.points[i] = at.point + at.frame.toWorld({o.x, o.y, 0.0f});
        } else {
            child.points[i] = parent.points[i] + frames[i].toWorld({o.x, o.y, off.z * scale_});
        }
    }
    // A shaped tube's children keep their frames started from its root's, so their own tubes lie
    // as the parent's does however it turns.
    if (parent.tube.shaped() && n > 0) child.frameUp = frames[0].normal;

    // A slice of a drawn root's tube (isSliceOf): left in its parent's sections; its root the
    // scalp's point nearest its guide's first.
    const bool slice = isSliceOf(child, parent);
    if (slice && scalp && scalp->triangleCount() > 0 && n > 0) {
        // (No point of it inside the head, a parent combed down onto the scalp or a point groomed
        // so: its root taken out onto the scalp, the rest lifted over it smoothly (liftOffScalp,
        // over a few of the parent's root widths), never pressed onto it point by point nor pulled
        // to the edge of an open scalp.)
        // A root combed over (one side of its section rises off the head, the other sinks into it:
        // the slices' roots hung over it from level 2 down): each slice's root taken to its place
        // in the root's footprint, the move eased out over the root zone so the slice still lies
        // in its part of its parent's tube past it.
        {
            const SurfacePoint below = scalp->closestPoint(child.points[0]);
            const float gap = below.root.face >= 0 ? (below.position - child.points[0]).length() : 0.0f;
            const float tolerance = 0.05f * child.tube.widthAt(0.0f) * scale_;
            // (Only under a root combed over, its tube more than 45 degrees off the scalp's normal
            // there: a tube leaving at a slant keeps its slices' roots as its sections lay them.)
            const Vec3f axis = frames.empty() ? Vec3f{} : frames[0].tangent;
            const SurfacePoint under = scalp->closestPoint(parent.points[0]);
            const bool combedOver = under.root.face >= 0 && axis.length() > 0.5f && std::abs(axis.dot(under.normal)) < 0.7071f;
            if (combedOver && below.root.face >= 0 && gap > tolerance) {
                const float reach = 3.0f * parent.tube.widthAt(0.0f) * std::max(1.0f, parent.tube.aspectAt(0.0f)) * scale_;
                // To its place in its level 1 root's footprint on the scalp (as its rootFoot, where
                // its root loop is drawn: the slices tile the root there), else straight down.
                Vec3f shift = below.position - child.points[0];
                SectionPoint place{0.0f, 0.0f};
                const HierarchyGuide* top = placeInRoot(child, &place);
                if (top && top->points.size() >= 2 && top->rootNormal.length() > 0.5f && top->rootAcross.length() > 0.5f) {
                    TubeSpine laid(top->points.data(), top->points.size(), top->frameUp, top->tube, scale_);
                    laid.setRootOnScalp(top->rootNormal, top->rootAcross);
                    const SurfacePoint foot = laid.empty() ? SurfacePoint{} : scalp->closestPoint(laid.footprintAt(place.u, place.v));
                    if (foot.root.face >= 0 && (foot.position - child.points[0]).length() <= reach) shift = foot.position - child.points[0];
                }
                std::vector<float> along(n, 0.0f);
                for (std::size_t i = 1; i < n; ++i) along[i] = along[i - 1] + (child.points[i] - child.points[i - 1]).length();
                for (std::size_t i = 0; i < n; ++i) {
                    const float k = reach > 0.0f ? std::clamp(1.0f - along[i] / reach, 0.0f, 1.0f) : (i == 0 ? 1.0f : 0.0f);
                    child.points[i] += shift * (k * k * (3.0f - 2.0f * k));
                }
            }
        }
        const SurfacePoint near = scalp->closestPoint(child.points[0]);
        if (near.root.face >= 0 && belowScalpAt(child.points[0], near)) child.points[0] = near.position;
        // (Lifted clear of the scalp by its own tube's half thickness, so the tube rests on the scalp
        // rather than half in it.)
        const auto clearance = [&](float t) { return child.tube.widthAt(t) * std::min(1.0f, child.tube.aspectAt(t)) * scale_; };
        const float reach = 3.0f * parent.tube.widthAt(0.0f) * std::max(1.0f, parent.tube.aspectAt(0.0f)) * scale_;
        // (Its root zone, the first `reach` along it, always comes out clear of the scalp. Past it a
        // slice keeps clear of the scalp only where its parent does: a parent let clip the scalp
        // (Keep off scalp off) takes its slices in with it, and a slice is never pushed about by
        // a scalp its parent passes through (issue #111).)
        std::vector<float> along(n, 0.0f);
        for (std::size_t i = 1; i < n; ++i) along[i] = along[i - 1] + (child.points[i] - child.points[i - 1]).length();
        const auto rootZone = [&](std::size_t i) {
            const float k = std::clamp(1.0f - along[i] / reach, 0.0f, 1.0f);
            return k * k * (3.0f - 2.0f * k);
        };
        std::vector<char> parentClear(n, 1);
        for (std::size_t i = 1; i < n; ++i) {
            const SurfacePoint sp = scalp->closestPoint(parent.points[i]);
            parentClear[i] = !(sp.root.face >= 0 && belowScalpAt(parent.points[i], sp));
        }
        const auto counts = [&](std::size_t i) { return rootZone(i) > 0.0f || parentClear[i] != 0; };
        const auto lift = [&] {
            for (int pass = 0; pass < 3; ++pass) {  // (a lift can bring a point over another part of a curved scalp)
                if (!liftOffScalp(child.points, *scalp, reach, clearance, counts)) break;
            }
        };
        lift();  // (idempotent: a slice clear of the scalp is left as it is; root_tubes.cpp smooths a new split's roots once)
        child.root = scalp->closestPoint(child.points[0]).root;
    }
    // A plain tube's children rooted round its root as it stands on the scalp (rootAnchor), not as
    // it leaves it: the root's place in the parent's root frame laid in the upright one.
    if (!slice && scalp && scalp->triangleCount() > 0 && n >= 2) {
        const RootAnchor anchor = rootAnchor(parent);
        if (anchor.active) {
            const Vec3f shift = parent.points[0] + anchor.upright.toWorld(rootOffset) - child.points[0];
            for (std::size_t i = 0; i < n; ++i) child.points[i] += shift * anchor.fade(paramAt(i, n));
        }
    }
    // A shaped tube's parent leaving the scalp at a slant: its children's roots on its root
    // footprint (footprintTurn), not snapped straight down from its root section.
    if (!slice && scalp && scalp->triangleCount() > 0 && n >= 2) {
        const FootprintTurn foot = footprintTurn(parent, frames[0], scale_);
        if (foot.active) {
            const Vec3f rootOffset = child.points[0] - parent.points[0];
            const Vec3f shift = foot.turn(rootOffset) - rootOffset;
            for (std::size_t i = 0; i < n; ++i) child.points[i] += shift * foot.fade(paramAt(i, n));
        }
    }

    // The cross-section at the root is not the scalp surface: snap the root
    // onto the scalp and fade the correction out toward the tip.
    if (!slice && scalp && scalp->triangleCount() > 0 && n > 0) {
        // The root sits in the parent's tube, around the parent's root on the scalp: the scalp
        // is no farther than that point, so the search is bounded by it. A bounded search that
        // finds a point finds the nearest (the same as unbounded); one that finds none (the
        // bound fell short) searches again unbounded.
        SurfacePoint sp;
        if (scalp->contains(parent.root)) {
            const float d = (scalp->position(parent.root) - child.points[0]).length();
            sp = scalp->closestPoint(child.points[0], d * 1.01f + 1e-6f);
        }
        if (sp.root.face < 0) sp = scalp->closestPoint(child.points[0]);
        const Vec3f delta = sp.position - child.points[0];
        for (std::size_t i = 0; i < n; ++i) {
            const float w = 1.0f - paramAt(i, n);
            child.points[i] += delta * (w * w);
        }
        child.root = sp.root;
    }
    // Its own point count: the shape respaced along its smooth curve (the root stays where it is).
    if (child.pointCount >= 2 && child.pointCount != n && n >= 2) {
        child.points = resampleSmoothCurve(child.points.data(), n, child.pointCount);
    }
}

std::vector<Vec3f> GuideHierarchy::offsetsFromWorld(const HierarchyGuide& child, const HierarchyGuide& parent) const {
    const std::size_t n = parent.points.size();
    const std::vector<Vec3f> pts = child.points.size() == n
                                       ? child.points
                                       : resampleByArcLength(child.points.data(), child.points.size(), n);
    const std::vector<Frame> frames = parent.frames();
    const bool blended = parent.tube.blended();
    // (A slice of a drawn root's tube, isSliceOf: no footprint shift to take out.)
    const bool slice = isSliceOf(child, parent);
    const std::vector<Vec3f>& from = pts;
    // A child on its parent's root footprint (resolveFollower): the footprint's shift taken back
    // out, so the offsets give the same shape again.
    Vec3f shift;
    const FootprintTurn foot = n >= 2 && !slice ? footprintTurn(parent, frames[0], scale_) : FootprintTurn{};
    if (foot.active) {
        const Vec3f onFoot = from[0] - parent.points[0];
        shift = onFoot - foot.back(onFoot);
    }
    // ... and a plain tube's child's anchored root shift (rootAnchor) taken out the same way.
    const RootAnchor anchor = n >= 2 && !slice ? rootAnchor(parent) : RootAnchor{};
    if (anchor.active) {
        // (Where resolveFollower placed the root before anchoring it: the same offsets in the
        // parent's own frame, slid along its curve where the child follows it so.)
        const Vec3f local = anchor.upright.toLocal(from[0] - parent.points[0]);
        Vec3f placed = parent.points[0] + frames[0].toWorld(local);
        if (followsAlongCurve(child)) {
            const AlongCurve at = alongCurve(parent.points, frames, arcLengthsOf(parent.points), local.z);
            placed = at.point + at.frame.toWorld({local.x, local.y, 0.0f});
        }
        shift = from[0] - placed;
    }
    std::vector<Vec3f> offsets(n);
    const bool slides = followsAlongCurve(child);
    const std::vector<float> arc = slides ? arcLengthsOf(parent.points) : std::vector<float>{};
    for (std::size_t i = 0; i < n; ++i) {
        const float t = paramAt(i, n);
        const Vec3f p = from[i] - shift * (anchor.active ? anchor.fade(t) : foot.fade(t));
        Vec3f local = frames[i].toLocal(p - parent.points[i]);
        float along = local.z;
        if (slides) {
            // (resolveFollower's inverse: the spot along the parent's curve whose section holds it)
            // The spot along the parent (arc length arc[i] + along) whose section plane holds the
            // point, so resolveFollower gives it back exactly. Not by stepping (it runs away for a
            // point past the parent's centre of curvature: a child curled inside a tight curl):
            // the parent scanned for every spot whose plane the point crosses (the ends carried on
            // along their tangents: there is always one), the one nearest the child's own spot
            // before kept (so a stroke's dabs never jump it to another turn of a spiral), then
            // found exactly (bisection).
            const float length = std::max(arc.back(), 1e-6f);
            // The scan's range: the parent's length and, past either end (where it runs on straight
            // along its tangent), no further than the point is from that end: a crossing there lies
            // within that distance. By the parent's own size and the point's place beside it, never
            // by where the groom stands in the world or a scene unit (a range padded by the point's
            // distance from the origin made the steps longer than the parent on a groom far from it,
            // several crossings to a step).
            const float lo = -arc[i] - 0.5f * length - (p - parent.points.front()).length(),
                        hi = arc.back() - arc[i] + 0.5f * length + (p - parent.points.back()).length();
            const float before = child.offsets.empty() ? local.z : sampleEven(child.offsets, t, Vec3f{}).z * scale_;
            auto ahead = [&](float a) {  // (how far ahead of the spot's section plane the point lies)
                const AlongCurve c = alongCurve(parent.points, frames, arc, arc[i] + a);
                return (p - c.point).dot(c.frame.tangent);
            };
            const int steps = static_cast<int>(std::clamp<std::size_t>(16 * n, 64, 4096));
            const float h = (hi - lo) / static_cast<float>(steps);
            float best = local.z, bestGap = std::numeric_limits<float>::max();
            float a0 = 0.0f, a1 = 0.0f, g0 = 0.0f;
            float prevA = lo, prevG = ahead(lo);
            for (int k = 1; k <= steps; ++k) {
                const float a = lo + h * static_cast<float>(k);
                const float g = ahead(a);
                if ((prevG > 0.0f) != (g > 0.0f) || g == 0.0f) {  // the plane crossed between prevA and a
                    const float gap = std::abs(0.5f * (prevA + a) - before);
                    if (gap < bestGap) {
                        bestGap = gap;
                        a0 = prevA;
                        a1 = a;
                        g0 = prevG;
                    }
                }
                prevA = a;
                prevG = g;
            }
            if (bestGap < std::numeric_limits<float>::max()) {
                for (int pass = 0; pass < 60; ++pass) {
                    const float mid = 0.5f * (a0 + a1);
                    const bool spent = mid == a0 || mid == a1;  // no float left between them: every pass after gives the same
                    const float gm = ahead(mid);
                    if ((gm > 0.0f) == (g0 > 0.0f)) {
                        a0 = mid;
                        g0 = gm;
                    } else {
                        a1 = mid;
                    }
                    if (spent) break;
                }
                best = 0.5f * (a0 + a1);
            }
            along = best;
            const AlongCurve at = alongCurve(parent.points, frames, arc, arc[i] + along);
            local = at.frame.toLocal(p - at.point);
        }
        SectionPoint at = sectionCoords(parent.tube.sectionAt(t), local.x, local.y, scale_);
        if (blended) at = parent.tube.unblend(at.u, at.v, t);  // (back into the root's outline)
        offsets[i] = {at.u, at.v, along / scale_};
    }
    return offsets;
}

bool GuideHierarchy::followsAlongCurve(const HierarchyGuide& child) const {
    if (!child.isChild()) return false;
    // (Not a tube with a root shape of its own, a slice or a subdivision's cell: it lies in its
    // parent's tube, each point by its parent's point; sliding along the curve, a point groomed
    // away could take a place before the parent's root, carried on along its first way: into the
    // head.)
    if (isRootTube(child.tube, 0)) return false;
    const HierarchyGuide* base = guide(baseIdOf(child));
    return base && !base->isChild() && isRootTube(base->tube, 0);
}

void GuideHierarchy::bindOffsets(HierarchyGuide& child, const HierarchyGuide& parent) const {
    child.offsets = offsetsFromWorld(child, parent);
    child.offsetsAlongCurve = followsAlongCurve(child);  // (as offsetsFromWorld bound them)
    const std::size_t own = child.points.size();
    child.pointCount = own >= 2 && own != parent.points.size() ? static_cast<std::uint32_t>(own) : 0;
}

// A pinned root (HierarchyGuide::rootPinned, issue 116): its frame up set from the scalp, as a
// root-first tube meets its fixed footprint. The root section, turned flat onto the scalp by the
// least rotation from the guide's root way (as a footprint is laid), lies along the scalp's across
// turned by rootTurn, so the guide's frames start there whatever the guide's history: combing,
// posing or simulating it leaves its tube's root (and the hair inside) as it was. Its frame up in
// its root's scalp frame too (frameUpLocal), so it reads back so and unpinning turns nothing. A root
// pinned anew (rootTurnSet false) first takes rootTurn from the way its root section lies now (its
// roll on the scalp there for a shaped tube that rolls; none else, or pinFromFrame), so pinning
// turns nothing. Returns its sections' roll: a shaped tube that rolls on the scalp (rollOnScalp)
// eases into its roll on the scalp (sectionRoll) over about two root extents from the pinned root,
// so a ribbon still lies on the head where it runs along it; none for any other.
static std::vector<float> pinRoot(HierarchyGuide& g, const ScalpMesh& scalp, float scale) {
    const std::vector<Frame> frames = rotationMinimizingFrames(g.points.data(), g.points.size(), g.frameUp);
    const Vec3f n = scalp.normal(g.root).normalized();
    const Vec3f way = frames.front().tangent.normalized();
    const Vec3f across0 = scalp.acrossAt(g.root);
    const bool rolls = g.tube.shaped() && g.tube.rollOnScalp;
    auto unpinned = [&] { return rolls ? sectionRoll(g.points, frames, g.tube, scalp, scale) : std::vector<float>{}; };
    if (!(across0.length() > 0.5f) || !(way.length() > 0.5f) || !(way.dot(n) > -1.0f + 1e-4f)) return unpinned();
    const Rotation onto(way, n);
    auto angle = [&](const Vec3f& a, const Vec3f& b) { return pm::atan2(n.dot(a.cross(b)), a.dot(b)); };
    if (!g.rootTurnSet) {
        float now = 0.0f;
        if (!g.pinFromFrame && rolls) {  // (pinFromFrame: its frame up already carries the way it lay)
            const Vec3f up0 = g.rootLocal.empty() ? g.frameUp : rootFrame(scalp, g.root).toWorld(g.frameUpLocal);
            const std::vector<float> r =
                sectionRoll(g.points, rotationMinimizingFrames(g.points.data(), g.points.size(), up0), g.tube, scalp, scale);
            if (!r.empty()) now = r.front();
        }
        g.pinFromFrame = false;
        // (A bound guide measured from its frame up as its root's scalp frame keeps it, frameUpLocal:
        // the same whether this is the evaluate that bound it, its frame up as it was given, or a
        // later one, its frame up read back from there; so it pins the same to the bit either way.)
        const Vec3f up0 = g.rootLocal.empty() ? g.frameUp : rootFrame(scalp, g.root).toWorld(g.frameUpLocal);
        const std::vector<Frame> measured = rotationMinimizingFrames(g.points.data(), g.points.size(), up0);
        const Frame& f = measured.front();
        Vec3f lies = onto(f.normal * pm::cos(now) + f.binormal * pm::sin(now));
        lies = lies - n * lies.dot(n);
        if (!(lies.length() > 1e-6f)) return unpinned();
        g.rootTurn = angle(across0, lies.normalized());
        g.rootTurnSet = true;
    }
    // The across turned by rootTurn, carried back off the scalp onto the plane across the root way.
    const Vec3f across = across0 * pm::cos(g.rootTurn) + n.cross(across0) * pm::sin(g.rootTurn);
    Vec3f up = Rotation(n, way)(across);
    up = up - way * up.dot(way);
    if (up.length() > 1e-6f) {
        g.frameUp = up.normalized();
        if (!g.rootLocal.empty()) g.frameUpLocal = rootFrame(scalp, g.root).toLocal(g.frameUp);
    }
    if (!rolls) return {};
    const std::vector<Frame> pinned = rotationMinimizingFrames(g.points.data(), g.points.size(), g.frameUp);
    std::vector<float> roll = sectionRoll(g.points, pinned, g.tube, scalp, scale);
    if (roll.empty()) return roll;
    const float extent = g.tube.widthAt(0.0f) * scale * std::max(1.0f, g.tube.aspectAt(0.0f));
    const float reach = std::max(2.0f * extent, 1e-6f);
    float along = 0.0f;
    for (std::size_t i = 0; i < roll.size(); ++i) {
        if (i > 0) along += (g.points[i] - g.points[i - 1]).length();
        roll[i] *= smoothstep(0.0f, 1.0f, along / reach);
    }
    return roll;
}

// A pinned guide carried elsewhere (mirrored, transferred): its root's turn taken again on the
// scalp it lands on from its frame up alone (pinFromFrame), which carries the way its root lay.
static void carryPinnedRoot(HierarchyGuide& g) {
    if (!g.rootPinned || !g.rootTurnSet) return;
    g.rootTurnSet = false;
    g.pinFromFrame = true;
}

void GuideHierarchy::evaluateGuide(HierarchyGuide& g, const ScalpMesh* scalp, const std::vector<Frame>* parentFrames) {
    invalidateHash();
    placeGuide(g, scalp, parentFrames);
    // What its children and its tube read of the scalp: the normal at its root (footprintTurn)
    // and, for a shaped tube, its sections' roll (TubeProfile::roll).
    if (!scalp || scalp->triangleCount() == 0) return;
    if (scalp->contains(g.root)) {
        g.rootNormal = scalp->normal(g.root);
        g.anchorUp = g.anchored ? rootFrame(*scalp, g.root).toWorld(g.anchorUpLocal) : g.frameUp;  // (rootAnchor)
    }
    if (isRootTube(g.tube, 0) && g.points.size() >= 2 && scalp->contains(g.root)) {
        // A root-first tube, or a slice of one (a tube of its hierarchy with a root shape of its own:
        // root_tubes.h addTubeLevel): its footprint is fixed on the scalp (TubeSpine::setRootOnScalp), so its
        // whole tube rolls by one angle to meet it: the root section, turned flat onto the scalp by
        // the least rotation from the guide's root way (as a footprint is laid), lands on the fixed
        // one, and the hair leaving the root area keeps its place round the tube, never twisting
        // (whichever way the guide is combed).
        const std::vector<Frame> frames = rotationMinimizingFrames(g.points.data(), g.points.size(), g.frameUp);
        const Vec3f n = scalp->normal(g.root);
        // A slice lays its footprint as its parent does (the parent's across, onto the scalp here), so
        // the slices of a root lie as one with it, whichever way the scalp's own across turns
        // between their roots (an edge, a corner of the scalp); a cell of a cut as the tube it was
        // cut from (its acrossTurn): rootAcrossOf.
        const Vec3f across = rootAcrossOf(g, *scalp);
        g.rootAcross = across;
        // A slice: its footprint centered on its place in its level 1 root's (placeInRoot), so it is
        // exactly its part of the root's footprint (the hair rooted there, its).
        g.rootFootSet = false;
        {
            SectionPoint middle{0.0f, 0.0f};
            const HierarchyGuide* top = g.isChild() ? placeInRoot(g, &middle) : nullptr;
            if (top && top->points.size() >= 2 && top->rootNormal.length() > 0.5f && top->rootAcross.length() > 0.5f) {
                TubeSpine laid(top->points.data(), top->points.size(), top->frameUp, top->tube, scale_);
                laid.setRootOnScalp(top->rootNormal, top->rootAcross);
                g.rootFoot = laid.footprintAt(middle.u, middle.v);
                g.rootFootSet = true;
            }
        }
        const Vec3f way = frames.front().tangent;
        float roll = 0.0f;
        if (across.length() > 0.5f && way.length() > 0.5f && way.normalized().dot(n) > -1.0f + 1e-4f) {
            Vec3f laid = Rotation(way.normalized(), n)(frames.front().normal);
            laid = laid - n * laid.dot(n);
            if (laid.length() > 1e-6f) {
                laid = laid.normalized();
                roll = std::atan2(n.dot(laid.cross(across)), laid.dot(across));
            }
        }
        // A slice (its parent a drawn root's tube too): its sections turned as its parent's are at each
        // point (rollToMatch), so the slices fill the parent's tube side by side all along. A cell of
        // a cut: as the tube it was cut from was (its rollOffsets, per point, on its laid roll).
        const HierarchyGuide* parent = g.isChild() ? guide(g.parent) : nullptr;
        g.tube.joinScale = 1.0f;
        if (parent && isRootTube(parent->tube, 0)) {
            // (Joined from its root as its level 1 root is: over that root's size.)
            const HierarchyGuide* top = parent;
            std::set<GuideId> up;
            while (top->isChild() && up.insert(top->id).second) {
                const HierarchyGuide* next = guide(top->parent);
                if (!next) break;
                top = next;
            }
            // (The same share of the way as its level 1 root: its root's size over its root's length,
            // against its own over its own length; TubeSpine::rootJoin.)
            auto extent = [](const TubeProfile& t) { return t.widthAt(0.0f) * std::max(1.0f, t.aspectAt(0.0f)); };
            auto length = [](const std::vector<Vec3f>& pts) {
                float l = 0.0f;
                for (std::size_t i = 1; i < pts.size(); ++i) l += (pts[i] - pts[i - 1]).length();
                return l;
            };
            const float own = extent(g.tube) * length(top->points);
            if (own > 1e-12f) g.tube.joinScale = std::max(1e-3f, extent(top->tube) * length(g.points) / own);
        }
        if (parent && isRootTube(parent->tube, 0) && parent->points.size() >= 2) {
            g.tube.roll = rollToMatch(g.points, g.frameUp, parent->points, parent->frameUp, parent->tube);
        } else if (g.rollOffsets.size() >= 2) {
            // (Per point; resampled along it when the guide was resampled since.)
            const std::size_t n = g.points.size(), m = g.rollOffsets.size();
            g.tube.roll.assign(n, roll);
            for (std::size_t i = 0; i < n; ++i) {
                const float x = n > 1 ? static_cast<float>(i) / static_cast<float>(n - 1) * static_cast<float>(m - 1) : 0.0f;
                const std::size_t k = std::min(static_cast<std::size_t>(x), m - 2);
                const float f = x - static_cast<float>(k);
                g.tube.roll[i] += g.rollOffsets[k] * (1.0f - f) + g.rollOffsets[k + 1] * f;
            }
            // (Smoothed as rollToMatch smooths: offsets saved before it did, jittering point to point,
            // would twist the hair into bands.)
            for (int pass = 0; pass < 2 && n >= 3; ++pass) {
                const std::vector<float> was = g.tube.roll;
                for (std::size_t i = 1; i + 1 < n; ++i) g.tube.roll[i] = 0.25f * was[i - 1] + 0.5f * was[i] + 0.25f * was[i + 1];
            }
        } else {
            g.tube.roll = {roll};
        }
        layRootRing(g, *scalp, n, across);
    } else if (g.rootPinned && !g.followsParent() && g.points.size() >= 2 && scalp->contains(g.root)) {
        g.tube.roll = pinRoot(g, *scalp, scale_);
        invalidateHash();  // (its frame up and turn set from the scalp: a hash taken meanwhile is stale)
    } else if (g.tube.shaped() && g.tube.rollOnScalp && g.points.size() >= 2) {
        g.tube.roll = sectionRoll(g.points, rotationMinimizingFrames(g.points.data(), g.points.size(), g.frameUp), g.tube,
                                  *scalp, scale_);
    } else {
        g.tube.roll.clear();
    }
    if (!isRootTube(g.tube, 0)) g.rootRing.clear(), g.rootRingFlat.clear();
}

Vec3f cageMap(const std::vector<SectionPoint>& cage, const std::vector<Vec3f>& to, const SectionPoint& q) {
    const std::size_t m = cage.size();
    std::vector<double> dx(m), dy(m), r(m);
    double size = 0.0;
    for (std::size_t k = 0; k < m; ++k) size = std::max(size, std::hypot(static_cast<double>(cage[k].u), static_cast<double>(cage[k].v)));
    const double eps = std::max(size * 1e-6, 1e-12);
    for (std::size_t k = 0; k < m; ++k) {
        dx[k] = static_cast<double>(cage[k].u) - q.u;
        dy[k] = static_cast<double>(cage[k].v) - q.v;
        r[k] = std::hypot(dx[k], dy[k]);
        if (r[k] < eps) return to[k];  // (on a cage point)
    }
    std::vector<double> tanHalf(m);
    for (std::size_t k = 0; k < m; ++k) {
        const std::size_t j = (k + 1) % m;
        const double cross = dx[k] * dy[j] - dy[k] * dx[j], dot = dx[k] * dx[j] + dy[k] * dy[j];
        if (std::abs(cross) < eps * std::max(r[k], r[j]) && dot < 0.0) {  // (on an edge: along it)
            const double f = r[k] / (r[k] + r[j]);
            return to[k] * static_cast<float>(1.0 - f) + to[j] * static_cast<float>(f);
        }
        tanHalf[k] = cross / (r[k] * r[j] + dot);  // tan of half the angle k-q-j (signed)
    }
    Vec3f sum;
    double total = 0.0;
    for (std::size_t k = 0; k < m; ++k) {
        const double w = (tanHalf[(k + m - 1) % m] + tanHalf[k]) / r[k];
        sum = sum + to[k] * static_cast<float>(w);
        total += w;
    }
    if (std::abs(total) < 1e-300) return to.front();
    return sum * static_cast<float>(1.0 / total);
}

void GuideHierarchy::layRootRing(HierarchyGuide& g, const ScalpMesh& scalp, const Vec3f& n, const Vec3f& across) const {
    // Its root loop on the scalp (HierarchyGuide::rootRing). First its footprint's outline, each
    // point taken onto the scalp along the footprint's normal (the nearer hit either way; the
    // scalp's nearest point where the line misses it): rootRingFlat.
    g.rootRing.clear();
    g.rootRingFlat.clear();
    if (g.tube.blended() || g.points.size() < 2) return;
    TubeSpine spine(g.points.data(), g.points.size(), g.frameUp, g.tube, scale_);
    spine.setRootOnScalp(n, across);
    const std::vector<SectionPoint>& outline = tubeOutline(g.tube);
    auto onScalp = [&](const Vec3f& p) {
        const SurfacePoint near = scalp.closestPoint(p);
        Vec3f at = near.position;
        float best = std::numeric_limits<float>::infinity();
        for (const Vec3f& way : {n, n * -1.0f}) {
            SurfacePoint hit;
            float d = 0.0f;
            if (scalp.intersectRay(p, way, &hit, &d) && std::abs(d) < best) best = std::abs(d), at = hit.position;
        }
        if (!std::isinf(best) && best > 4.0f * (near.position - p).length() + 1e-6f) at = near.position;
        return at;
    };
    g.rootRingFlat.reserve(outline.size());
    for (const SectionPoint& q : outline) g.rootRingFlat.push_back(onScalp(spine.footprintAt(q.u, q.v)));
    g.rootRing = g.rootRingFlat;

    // A root drawn (its CVs kept, one a corner of its shape): its loop runs along the drawn
    // outline's edges as they lie on the scalp, CV to CV, as the outline was drawn (each outline
    // point at its place along its corners' edge, between their CVs, taken onto the scalp).
    const std::vector<SectionPoint>* corners = g.tube.custom ? &g.tube.custom->points : nullptr;
    const bool drawn = corners && g.rootOutline.size() >= 3 && g.rootOutline.size() == corners->size() &&
                       std::all_of(g.rootOutline.begin(), g.rootOutline.end(), [&](const StrandRoot& r) { return scalp.contains(r); });
    if (drawn) {
        const std::size_t m = corners->size();
        std::vector<Vec3f> cvs, at;
        for (const StrandRoot& r : g.rootOutline) cvs.push_back(scalp.position(r));
        for (const SectionPoint& c : *corners) at.push_back(spine.footprintAt(c.u, c.v));
        // Which CV is which corner: the turn and way round that fit best.
        std::size_t shift = 0;
        bool back = false;
        float best = std::numeric_limits<float>::infinity();
        for (int way = 0; way < 2; ++way) {
            for (std::size_t s = 0; s < m; ++s) {
                float sum = 0.0f;
                for (std::size_t k = 0; k < m; ++k) sum += (at[k] - cvs[way ? (s + m - k) % m : (s + k) % m]).length();
                if (sum < best) best = sum, shift = s, back = way != 0;
            }
        }
        auto cvOf = [&](std::size_t k) { return cvs[back ? (shift + m - k % m) % m : (shift + k) % m]; };
        for (std::size_t i = 0; i < outline.size(); ++i) {
            // The corners' edge the point lies on, and how far along.
            const SectionPoint& q = outline[i];
            std::size_t edge = 0;
            float along = 0.0f, nearest = std::numeric_limits<float>::infinity();
            for (std::size_t k = 0; k < m; ++k) {
                const SectionPoint& a = (*corners)[k];
                const SectionPoint& b = (*corners)[(k + 1) % m];
                const float du = b.u - a.u, dv = b.v - a.v, span = du * du + dv * dv;
                const float f = span > 0.0f ? std::clamp(((q.u - a.u) * du + (q.v - a.v) * dv) / span, 0.0f, 1.0f) : 0.0f;
                const float d = std::hypot(q.u - (a.u + du * f), q.v - (a.v + dv * f));
                if (d < nearest) nearest = d, edge = k, along = f;
            }
            const Vec3f a = cvOf(edge), b = cvOf(edge + 1);
            g.rootRing[i] = scalp.closestPoint(a + (b - a) * along).position;
        }
        return;
    }
    // A slice: a clean slice of its root's loop. Each point of its footprint taken to its place in
    // the root's section (the root's footprint laid as the root's is), then carried by the map the
    // root's section outline makes onto the root's loop (mean value coordinates: exact along the
    // outline, so where the slice meets its root's edge it runs on the root drawn, smooth inside), so
    // the slices of a root tile its root shape as one.
    const HierarchyGuide* base = &g;
    std::set<GuideId> seen;
    while (base->isChild() && seen.insert(base->id).second) {
        const HierarchyGuide* up = guide(base->parent);
        if (!up) break;
        base = up;
    }
    if (base == &g || base->rootRing.empty() || base->points.size() < 2 || !scalp.contains(base->root)) return;
    const std::vector<SectionPoint>& cage = tubeOutline(base->tube);
    if (cage.size() != base->rootRing.size() || cage.size() < 3) return;
    // (A point within the slices' gap of the root's edge goes onto it: the slices' outer edges are
    // the root drawn, the gap left only between them.)
    float size = 0.0f;
    for (const SectionPoint& c : cage) size = std::max(size, std::hypot(c.u, c.v));
    const float snap = 0.03f * size;
    for (std::size_t i = 0; i < g.rootRing.size(); ++i) {
        // (Its place in the root's section through each level's: not its own footprint projected
        // there, which a tube leaving the scalp at a slant foreshortens.)
        SectionPoint q = outline[i];
        if (placeInRoot(g, &q) != base) return;
        float nearest = snap;
        SectionPoint onEdge = q;
        for (std::size_t k = 0; k < cage.size(); ++k) {
            const SectionPoint& a = cage[k];
            const SectionPoint& b = cage[(k + 1) % cage.size()];
            const float du = b.u - a.u, dv = b.v - a.v, span = du * du + dv * dv;
            const float f = span > 0.0f ? std::clamp(((q.u - a.u) * du + (q.v - a.v) * dv) / span, 0.0f, 1.0f) : 0.0f;
            const SectionPoint e{a.u + du * f, a.v + dv * f};
            const float d = std::hypot(q.u - e.u, q.v - e.v);
            if (d < nearest) nearest = d, onEdge = e;
        }
        q = onEdge;
        g.rootRing[i] = scalp.closestPoint(cageMap(cage, base->rootRing, q)).position;
    }
}

void GuideHierarchy::placeGuide(HierarchyGuide& g, const ScalpMesh* scalp, const std::vector<Frame>* parentFrames) {
    if (g.followsParent()) {
        if (const HierarchyGuide* parent = guide(g.parent)) resolveFollower(g, *parent, scalp, parentFrames);
        return;
    }
    if (!scalp || scalp->triangleCount() == 0 || g.points.size() < 2) return;
    if (isBound(g, *scalp)) {
        rebuildFromRoot(g, *scalp, scale_);
        if (g.layFrame) {  // its tube given a shape (setTube): its frame laid across the scalp
            g.frameUp = acrossScalp(g.points, scalp->normal(g.root), g.frameUp);
            g.frameUpLocal = rootFrame(*scalp, g.root).toLocal(g.frameUp);
            g.layFrame = false;
        }
        return;
    }
    if (g.keepsPlace) {  // (a Sculpt node's guides: where the node has them)
        if (!scalp->contains(g.root)) g.root = scalp->closestPoint(g.points.front()).root;
        g.layFrame = false;
        bind(g, *scalp, scale_);
        return;
    }
    // Never-rooted primaries accept curves drawn tip-first. Edited guides
    // keep their root, so a combed guide lying on the scalp never flips; a
    // curve with both ends on the scalp (a braid path) roots where it starts.
    const bool firstRooting = !g.isChild() && g.root.face < 0;
    if (firstRooting && drawnTipFirst(g.points, *scalp)) {
        std::reverse(g.points.begin(), g.points.end());
        g.frameUp = anyPerpendicular(rootTangent(g.points));
    }
    // An edited guide whose first point is still its root's spot (a brush moved the rest of it)
    // keeps that root as it is: found again, the closest point's rounding would move the whole
    // guide by a hair each edit.
    const bool rootStays = !firstRooting && scalp->contains(g.root) && scalp->position(g.root) == g.points.front();
    if (!rootStays) g.root = rootRigidly(g.points, *scalp);
    // A new primary with a shaped tube (one it took from its neighbours) starts its frame across
    // the scalp, so the tube lies flat on the head at twist 0 (a ribbon's width along the scalp,
    // its height off it) however it leaves the scalp.
    if (firstRooting && (g.tube.shaped() || g.layFrame) && scalp->contains(g.root)) {
        g.frameUp = acrossScalp(g.points, scalp->normal(g.root), g.frameUp);
    }
    g.layFrame = false;
    bind(g, *scalp, scale_);
}

void GuideHierarchy::setScale(float scale) {
    if (!(scale > 0.0f) || !std::isfinite(scale)) scale = 1.0f;
    if (scale == scale_) return;
    invalidateHash();
    scale_ = scale;
}

std::vector<std::size_t> GuideHierarchy::depthOrder(const std::vector<std::size_t>& indices) const {
    std::unordered_map<GroupId, int> depth;
    for (const GuideGroup& g : groups_) depth[g.id] = groupDepth(g.id);
    std::vector<std::size_t> order = indices;
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return depth[guides_[a].group] < depth[guides_[b].group];
    });
    return order;
}

void GuideHierarchy::evaluate(const ScalpMesh* scalp) {
    invalidateHash();
    if (scalp && scalp->triangleCount() > 0) {
        const std::uint64_t topology = scalp->topologyHash();
        if (boundTopology_ != 0 && boundTopology_ != topology) {
            // Another mesh: the root frames mean nothing here. Bound guides keep
            // their last world shape and re-root below (their roots are not
            // cleared, so no primary is taken for a tip-first curve).
            for (HierarchyGuide& g : guides_) {
                if (!g.followsParent()) g.rootLocal.clear();
            }
        }
        boundTopology_ = topology;
    }
    // Parents before children.
    std::vector<std::size_t> all(guides_.size());
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = i;
    evaluateInOrder(depthOrder(all), scalp);
}

void GuideHierarchy::evaluateInOrder(const std::vector<std::size_t>& order, const ScalpMesh* scalp) {
    invalidateHash();
    // Parents come first, so a parent's frames are final by the time its
    // followers need them: compute them once per parent, not once per child.
    std::unordered_map<GuideId, std::vector<Frame>> frames;
    auto framesOf = [&](const HierarchyGuide& g) -> const std::vector<Frame>* {
        if (!g.followsParent()) return nullptr;
        const HierarchyGuide* parent = guide(g.parent);
        if (!parent) return nullptr;
        auto it = frames.find(parent->id);
        if (it == frames.end()) it = frames.emplace(parent->id, parent->frames()).first;
        return &it->second;
    };
    // `order` runs level by level (group depth, as depthOrder sorts it). A guide reads only its
    // parent, a level up, so a level's guides are evaluated side by side, each as it would be
    // alone; a level holding a guide's parent too (a hierarchy whose groups disagree with its
    // guides) runs one guide at a time, in order.
    constexpr std::size_t kParallelLevel = 64;
    std::unordered_map<GroupId, int> depth;
    for (const GuideGroup& g : groups_) depth[g.id] = groupDepth(g.id);
    std::size_t begin = 0;
    while (begin < order.size()) {
        const int level = depth[guides_[order[begin]].group];
        std::size_t end = begin + 1;
        while (end < order.size() && depth[guides_[order[end]].group] == level) ++end;
        bool together = end - begin >= kParallelLevel;
        if (together) {
            std::unordered_set<GuideId> inLevel;
            for (std::size_t k = begin; k < end; ++k) inLevel.insert(guides_[order[k]].id);
            for (std::size_t k = begin; k < end && together; ++k) {
                const HierarchyGuide& g = guides_[order[k]];
                together = !(g.followsParent() && inLevel.count(g.parent));
            }
        }
        if (!together) {
            for (std::size_t k = begin; k < end; ++k) {
                HierarchyGuide& g = guides_[order[k]];
                evaluateGuide(g, scalp, framesOf(g));
            }
        } else {
            // The parents' frames first (from the parents as they are now: none of them is in
            // this level), then every guide of the level.
            std::vector<const HierarchyGuide*> parents;
            std::unordered_set<GuideId> listed;
            for (std::size_t k = begin; k < end; ++k) {
                const HierarchyGuide& g = guides_[order[k]];
                if (!g.followsParent()) continue;
                const HierarchyGuide* parent = guide(g.parent);
                if (parent && !frames.count(parent->id) && listed.insert(parent->id).second) parents.push_back(parent);
            }
            std::vector<std::vector<Frame>> made(parents.size());
            parallelFor(0, parents.size(), [&](std::size_t p) { made[p] = parents[p]->frames(); }, 16);
            for (std::size_t p = 0; p < parents.size(); ++p) frames.emplace(parents[p]->id, std::move(made[p]));
            std::vector<const std::vector<Frame>*> parentFrames(end - begin);
            for (std::size_t k = begin; k < end; ++k) parentFrames[k - begin] = framesOf(guides_[order[k]]);
            parallelFor(begin, end, [&](std::size_t k) { evaluateGuide(guides_[order[k]], scalp, parentFrames[k - begin]); }, 16);
        }
        begin = end;
    }
}

std::vector<std::size_t> GuideHierarchy::subtrees(const std::vector<GuideId>& roots, bool includeRoots) const {
    // Parent -> children adjacency, then everything reachable from `roots`.
    std::unordered_map<GuideId, std::vector<std::size_t>> children;
    for (std::size_t i = 0; i < guides_.size(); ++i) {
        if (guides_[i].isChild()) children[guides_[i].parent].push_back(i);
    }
    std::vector<char> isRoot(guides_.size(), 0);
    std::vector<std::size_t> stack;
    for (const GuideId id : roots) {
        auto it = index_.find(id);
        if (it == index_.end()) continue;
        isRoot[it->second] = 1;
        stack.push_back(it->second);
    }
    std::vector<std::size_t> found;
    std::vector<char> seen(guides_.size(), 0);
    while (!stack.empty()) {
        const std::size_t i = stack.back();
        stack.pop_back();
        if (seen[i]) continue;
        seen[i] = 1;
        if (includeRoots || !isRoot[i]) found.push_back(i);
        auto it = children.find(guides_[i].id);
        if (it != children.end()) stack.insert(stack.end(), it->second.begin(), it->second.end());
    }
    return depthOrder(found);
}

void GuideHierarchy::evaluateSubtrees(const ScalpMesh* scalp, const std::vector<GuideId>& changed) {
    invalidateHash();
    evaluateInOrder(subtrees(changed, true), scalp);
}

void GuideHierarchy::pose(GuideId id, std::vector<Vec3f> points) {
    invalidateHash();
    HierarchyGuide* g = mutableGuide(id);
    if (!g || points.size() < 2) return;
    // Carry the frame's up vector along with the root direction (its children's roots anchored first).
    anchorFrameUp(*g);
    if (g->points.size() >= 2) g->frameUp = rotateBetween(g->frameUp, rootTangent(g->points), rootTangent(points));
    g->points = std::move(points);
}

void GuideHierarchy::pose(GuideId id, std::vector<Vec3f> points, const Vec3f& frameUp) {
    invalidateHash();
    HierarchyGuide* g = mutableGuide(id);
    if (!g || points.size() < 2) return;
    g->frameUp = frameUp;
    g->anchored = false;  // (its frame given anew)
    g->points = std::move(points);
}

void GuideHierarchy::evaluateDescendants(const ScalpMesh* scalp, const std::vector<GuideId>& guides) {
    invalidateHash();
    evaluateInOrder(subtrees(guides, false), scalp);
}

// ---------------------------------------------------------------------------
// Hierarchy tools

namespace {

void makeFollower(HierarchyGuide& g, GuideId parent) {
    g.parent = parent;
    g.rootLocal.clear();
}

// The side of the symmetry plane a guide's root is on: 1 above `center`, -1 below, 0 on it.
int sideOf(const HierarchyGuide& g, int axis, float center) {
    const Vec3f& r = g.points.front();
    const float c = (axis == 0 ? r.x : axis == 1 ? r.y : r.z) - center;
    // On it within a hundred-thousandth of the guide's length and of where it is (its rounding):
    // the same at any scene scale.
    const float onPlane = 1e-5f * (arcLength(g.points) + std::max({std::abs(r.x), std::abs(r.y), std::abs(r.z)}));
    return std::abs(c) <= onPlane ? 0 : (c > 0.0f ? 1 : -1);
}

// A guide's points mirrored across the plane.
std::vector<Vec3f> mirroredPoints(const HierarchyGuide& g, int axis, float center) {
    std::vector<Vec3f> pts;
    pts.reserve(g.points.size());
    for (const Vec3f& p : g.points) pts.push_back(mirrorPoint(p, axis, center));
    return pts;
}

}  // namespace

void GuideHierarchy::reparent(const std::vector<GuideId>& ids, GuideId newParent) {
    invalidateHash();
    const HierarchyGuide* parent = guide(newParent);
    if (!parent) throw std::invalid_argument("reparent: unknown parent guide");
    for (const GuideId id : ids) {
        HierarchyGuide* g = mutableGuide(id);
        if (!g) throw std::invalid_argument("reparent: unknown guide");
        const GuideGroup* grp = group(g->group);
        if (!grp || grp->parent != parent->group) {
            throw std::invalid_argument("reparent: the new parent must be in the guide's parent group");
        }
    }
    for (const GuideId id : ids) {
        HierarchyGuide* g = mutableGuide(id);
        makeFollower(*g, newParent);
        if (!g->locked) bindOffsets(*g, *guide(newParent));
    }
}

void GuideHierarchy::promoteGroup(GroupId groupId) {
    invalidateHash();
    GuideGroup* grp = nullptr;
    for (GuideGroup& g : groups_) {
        if (g.id == groupId) grp = &g;
    }
    if (!grp) throw std::invalid_argument("promoteGroup: unknown group");
    if (grp->parent == kNoGroup) throw std::invalid_argument("promoteGroup: '" + grp->name + "' is already a root group");
    const GuideGroup* parentGroup = group(grp->parent);
    const GroupId grandparent = parentGroup ? parentGroup->parent : kNoGroup;
    for (const GuideId id : guidesInGroup(groupId)) {
        HierarchyGuide* g = mutableGuide(id);
        const HierarchyGuide* parent = guide(g->parent);
        const GuideId newParent = parent ? parent->parent : kNoGuide;
        if (newParent == kNoGuide) {
            // A primary now: bound to the scalp by its current shape at the next evaluate.
            g->parent = kNoGuide;
            g->locked = false;
            g->offsets.clear();
            g->rootLocal.clear();
        } else {
            makeFollower(*g, newParent);
            if (!g->locked) bindOffsets(*g, *guide(newParent));
        }
    }
    grp->parent = grandparent;
}

void GuideHierarchy::demoteGroup(GroupId groupId, GroupId newParent) {
    invalidateHash();
    GuideGroup* grp = nullptr;
    for (GuideGroup& g : groups_) {
        if (g.id == groupId) grp = &g;
    }
    const GuideGroup* target = group(newParent);
    if (!grp || !target) throw std::invalid_argument("demoteGroup: unknown group");
    if (newParent == groupId || target->parent != grp->parent) {
        throw std::invalid_argument("demoteGroup: the new parent group must be a sibling of '" + grp->name + "'");
    }
    const std::vector<GuideId> parents = guidesInGroup(newParent);
    if (parents.empty()) throw std::invalid_argument("demoteGroup: '" + target->name + "' has no guides to follow");
    for (const GuideId id : guidesInGroup(groupId)) {
        HierarchyGuide* g = mutableGuide(id);
        GuideId nearest = parents.front();
        float best = std::numeric_limits<float>::max();
        for (const GuideId p : parents) {
            const HierarchyGuide* pg = guide(p);
            if (pg->points.empty() || g->points.empty()) continue;
            const float d = (pg->points.front() - g->points.front()).length();
            if (d < best) {
                best = d;
                nearest = p;
            }
        }
        const bool wasPrimary = !g->isChild();
        makeFollower(*g, nearest);
        if (wasPrimary) g->locked = false;
        if (!g->locked) bindOffsets(*g, *guide(nearest));
    }
    grp->parent = newParent;
}

void GuideHierarchy::removeGuides(const std::vector<GuideId>& ids, bool dropEmptiedGroups) {
    invalidateHash();
    std::set<GuideId> doomed;
    std::set<GroupId> emptied;  // (the groups the removed guides were in, and the groups above them)
    for (const std::size_t i : subtrees(ids, true)) {
        doomed.insert(guides_[i].id);
        if (dropEmptiedGroups) emptied.insert(guides_[i].group);
    }
    guides_.erase(std::remove_if(guides_.begin(), guides_.end(),
                                 [&](const HierarchyGuide& g) { return doomed.count(g.id) > 0; }),
                  guides_.end());
    rebuildIndex();
    // The root subdivisions forget the cells removed (a later guide of the same ID is not theirs).
    for (RootSubdivisionRecord& r : rootSubdivisions_) {
        for (GuideId& c : r.cells) {
            if (doomed.count(c)) c = kNoGuide;
        }
    }
    if (!emptied.empty()) {
        for (const GroupId id : std::vector<GroupId>(emptied.begin(), emptied.end())) {
            for (const GuideGroup* g = group(id); g && g->parent != kNoGroup; g = group(g->parent)) emptied.insert(g->parent);
        }
        std::set<GroupId> holding;  // groups with a guide in them or in a group under them
        for (const HierarchyGuide& g : guides_) {
            for (const GuideGroup* grp = group(g.group); grp && holding.insert(grp->id).second; grp = group(grp->parent)) {
            }
        }
        // The highest emptied child group of each emptied branch (removeGroup takes those under it).
        std::vector<GroupId> drop;
        for (const GroupId id : emptied) {
            const GuideGroup* g = group(id);
            if (!g || g->parent == kNoGroup || holding.count(id)) continue;
            const GuideGroup* up = group(g->parent);
            if (up && up->parent != kNoGroup && emptied.count(up->id) && !holding.count(up->id)) continue;
            drop.push_back(id);
        }
        for (const GroupId id : drop) {
            if (group(id)) removeGroup(id);
        }
    }
    pruneOwnedTubeShapes();
}

std::vector<GuideId> GuideHierarchy::mirrorGroup(GroupId groupId, int axis, float center, bool fromPositive) {
    invalidateHash();
    const GuideGroup* grp = group(groupId);
    if (!grp) throw std::invalid_argument("mirrorGroup: unknown group");
    if (grp->parent != kNoGroup) throw std::invalid_argument("mirrorGroup: mirror root groups (then regenerate children)");
    if (axis < 0 || axis > 2) throw std::invalid_argument("mirrorGroup: axis must be 0, 1 or 2");
    const int source = fromPositive ? 1 : -1;
    std::vector<GuideId> sources, doomed;
    for (const GuideId id : guidesInGroup(groupId)) {
        const HierarchyGuide* g = guide(id);
        if (g->points.empty()) continue;
        const int s = sideOf(*g, axis, center);
        if (s == source) sources.push_back(id);
        if (s == -source) doomed.push_back(id);
    }
    removeGuides(doomed);

    std::vector<GuideId> created;
    for (const GuideId id : sources) {
        const HierarchyGuide src = *guide(id);  // copy: addGuide grows guides_
        const GuideId copy = addGuide(groupId, mirroredPoints(src, axis, center), src.tube);
        HierarchyGuide* c = mutableGuide(copy);
        c->attributes = src.attributes;
        c->pointAttributes = src.pointAttributes;
        c->frameUp = mirrorVector(src.frameUp, axis);
        c->rootPinned = src.rootPinned;  // (its root's turn taken from that frame on its side)
        c->rootTurnSet = false;
        c->pinFromFrame = src.rootPinned && src.rootTurnSet;
        c->anchored = false;  // its frames, and its children, mirror too
        created.push_back(copy);
    }
    return created;
}

std::vector<GuideId> GuideHierarchy::mirrorAll(int axis, float center, bool fromPositive) {
    invalidateHash();
    if (axis < 0 || axis > 2) throw std::invalid_argument("mirrorAll: axis must be 0, 1 or 2");
    const int source = fromPositive ? 1 : -1;
    std::vector<GroupId> roots;
    for (const GuideGroup& g : groups_) {
        if (g.parent == kNoGroup) roots.push_back(g.id);
    }
    std::vector<GuideId> created;
    std::unordered_map<GuideId, std::vector<GuideId>> childrenById;
    // A guide and its descendants, mirrored, under `parentCopy` (none: a primary).
    std::function<void(GuideId, GuideId)> copyTree = [&](GuideId id, GuideId parentCopy) {
        const HierarchyGuide src = *guide(id);  // copy: adding guides grows guides_
        if (src.points.size() < 2) return;
        std::vector<Vec3f> pts = mirroredPoints(src, axis, center);
        const GuideId copy = parentCopy == kNoGuide ? addGuide(src.group, std::move(pts), src.tube)
                                                    : addChildGuide(src.group, parentCopy, std::move(pts), src.tube);
        HierarchyGuide* c = mutableGuide(copy);
        c->attributes = src.attributes;
        c->pointAttributes = src.pointAttributes;
        c->frameUp = mirrorVector(src.frameUp, axis);
        c->rootPinned = src.rootPinned;  // (its root's turn taken from that frame on its side)
        c->rootTurnSet = false;
        c->pinFromFrame = src.rootPinned && src.rootTurnSet;
        c->anchored = false;
        created.push_back(copy);
        if (src.locked) lock(copy);
        auto kids = childrenById.find(id);
        if (kids != childrenById.end()) {
            for (const GuideId child : kids->second) copyTree(child, copy);
        }
    };
    for (const GroupId gid : roots) {
        std::vector<GuideId> sources, doomed;
        for (const GuideId id : guidesInGroup(gid)) {
            const HierarchyGuide* g = guide(id);
            if (g->points.empty()) continue;
            const int s = sideOf(*g, axis, center);
            if (s == source) sources.push_back(id);
            if (s == -source) doomed.push_back(id);
        }
        removeGuides(doomed);
        childrenById.clear();  // the sources' subtrees, before any copy is added
        for (const HierarchyGuide& g : guides_) {
            if (g.isChild()) childrenById[g.parent].push_back(g.id);
        }
        for (const GuideId id : sources) copyTree(id, kNoGuide);
    }
    return created;
}

void GuideHierarchy::mirrorOnto(const ScalpMesh& from, const ScalpMesh& onto, int axis) {
    invalidateHash();
    if (axis < 0 || axis > 2) throw std::invalid_argument("mirrorOnto: axis must be 0, 1 or 2");
    if (from.triangleCount() != onto.triangleCount()) throw std::invalid_argument("mirrorOnto: not the scalp's mirror image");
    evaluate(&from);
    for (HierarchyGuide& g : guides_) {
        g.points = mirroredPoints(g, axis, 0.0f);
        g.frameUp = mirrorVector(g.frameUp, axis);
        carryPinnedRoot(g);  // (its root's turn taken from that frame on its side, as mirrorAll)
        g.anchored = false;
        g.rootLocal.clear();
        if (from.contains(g.root)) g.root = mirrorRoot(g.root);
        for (StrandRoot& cv : g.rootOutline) {
            if (from.contains(cv)) cv = mirrorRoot(cv);
        }
        g.acrossTurn = -g.acrossTurn;
        for (float& roll : g.rollOffsets) roll = -roll;
    }
    for (RootSubdivisionRecord& r : rootSubdivisions_) {
        for (std::vector<StrandRoot>* list : {&r.outline, &r.sites, &r.samples}) {
            for (StrandRoot& p : *list) {
                if (from.contains(p)) p = mirrorRoot(p);
            }
        }
    }
    // Parents first, each set on its scalp before its followers are bound to it: where their roots
    // go is read off the parent as it stands there (rootAnchor, footprintTurn).
    std::vector<std::size_t> all(guides_.size());
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = i;
    for (const std::size_t i : depthOrder(all)) {
        HierarchyGuide& g = guides_[i];
        const HierarchyGuide* parent = g.followsParent() ? guide(g.parent) : nullptr;
        if (parent && g.points.size() >= 2 && parent->points.size() >= 2) {
            bindOffsets(g, *parent);
            const std::vector<Frame> frames = parent->frames();
            evaluateGuide(g, &onto, &frames);
        } else {
            evaluateGuide(g, &onto, nullptr);
        }
    }
    boundTopology_ = 0;
    evaluate(&onto);
}

GuideHierarchy::MirrorShapesResult GuideHierarchy::mirrorShapes(const Mirror& mirror, const std::vector<GuideId>& sources,
                                                                int fromSide, GroupId group) {
    invalidateHash();
    MirrorShapesResult out;
    if (!mirror.point || !mirror.side) return out;
    // A root group's guides and their descendants' groups (a whole side of one group).
    std::unordered_set<GroupId> groups;
    if (group != kNoGroup) {
        groups.insert(group);
        for (bool grew = true; grew;) {
            grew = false;
            for (const GuideGroup& g : groups_) {
                if (g.parent != kNoGroup && groups.count(g.parent) && groups.insert(g.id).second) grew = true;
            }
        }
    }
    auto authored = [&](const HierarchyGuide& g) {
        return (!g.isChild() || g.locked) && g.points.size() >= 2 && (groups.empty() || groups.count(g.group));
    };
    // The guides with shapes of their own, each one's side.
    std::unordered_map<GuideId, int> sideOf;
    for (const HierarchyGuide& g : guides_) {
        if (authored(g)) sideOf[g.id] = mirror.side(g);
    }
    std::vector<GuideId> from;
    if (!sources.empty()) {
        std::unordered_set<GuideId> seen;
        for (const GuideId id : sources) {
            const auto it = sideOf.find(id);
            if (it != sideOf.end() && it->second != 0 && seen.insert(id).second) from.push_back(id);
        }
    } else {
        if (fromSide != 1 && fromSide != -1) throw std::invalid_argument("mirrorShapes: the side is 1 or -1");
        for (const HierarchyGuide& g : guides_) {
            const auto it = sideOf.find(g.id);
            if (it != sideOf.end() && it->second == fromSide) from.push_back(g.id);
        }
    }
    if (from.empty()) return out;
    const std::unordered_set<GuideId> isSource(from.begin(), from.end());

    // Each source's partner: the nearest root to its mirrored root among its group's guides on
    // the other side, within half its spacing; nearer pairs first, each guide taken once.
    struct Pair {
        float d;
        GuideId source, target;
    };
    std::vector<Pair> pairs;
    std::unordered_map<GuideId, std::vector<Vec3f>> mirrored;  // each source's mirror image
    for (const GuideId id : from) {
        const HierarchyGuide& s = *guide(id);
        std::vector<Vec3f> pts;
        pts.reserve(s.points.size());
        for (const Vec3f& p : s.points) pts.push_back(mirror.point(p));
        const Vec3f root = pts.front();
        mirrored[id] = std::move(pts);
        float spacing = std::numeric_limits<float>::infinity(), best = std::numeric_limits<float>::infinity();
        GuideId target = kNoGuide;
        for (const HierarchyGuide& g : guides_) {
            if (g.id == id || g.group != s.group || g.points.empty()) continue;
            spacing = std::min(spacing, (g.points.front() - s.points.front()).length());
            const auto it = sideOf.find(g.id);
            if (it == sideOf.end() || it->second != -sideOf.at(id) || isSource.count(g.id)) continue;
            const float d = (g.points.front() - root).length();
            if (d < best) best = d, target = g.id;
        }
        if (target != kNoGuide && best <= 0.5f * spacing) pairs.push_back({best, id, target});
    }
    std::stable_sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.d < b.d; });
    std::unordered_map<GuideId, GuideId> partner;
    std::unordered_set<GuideId> taken;
    for (const Pair& p : pairs) {
        if (partner.count(p.source) || taken.count(p.target)) continue;
        partner[p.source] = p.target;
        taken.insert(p.target);
    }

    // The source's own shape, frame, tube, segments and layers on its partner (or a new primary).
    for (const GuideId id : from) {
        const HierarchyGuide src = *guide(id);  // copy: adding guides grows guides_
        std::vector<Vec3f> pts = mirrored[id];
        const Vec3f up = mirror.vector ? mirror.vector(src.points.front(), src.frameUp) : src.frameUp;
        GuideId target = kNoGuide;
        const auto it = partner.find(id);
        if (it != partner.end()) {
            target = it->second;
            setPoints(target, std::move(pts));
            out.reshaped.push_back(target);
        } else if (!src.isChild()) {
            target = addGuide(src.group, std::move(pts), src.tube);
            out.created.push_back(target);
        } else {
            continue;  // a locked child with no partner: the other side's parent has no child to take it
        }
        HierarchyGuide* t = mutableGuide(target);
        t->attributes = src.attributes;
        t->pointAttributes = src.pointAttributes;
        t->frameUp = up;
        t->anchored = false;
        t->tube = src.tube;
        t->ownSegments = src.ownSegments;
        t->braid = src.braid;
        t->rootPinned = src.rootPinned;  // (its root's turn taken from that frame on its side)
        t->rootTurnSet = false;
        t->pinFromFrame = src.rootPinned && src.rootTurnSet;
        if (!t->isChild() || t->locked) t->rootLocal.clear();  // bound to the scalp again at the next evaluate
    }
    // A whole side: the other side's guides no source matched go.
    if (sources.empty()) {
        for (const HierarchyGuide& g : guides_) {
            const auto it = sideOf.find(g.id);
            if (it != sideOf.end() && it->second == -fromSide && !taken.count(g.id)) out.removed.push_back(g.id);
        }
        removeGuides(out.removed);
    }
    return out;
}

void GuideHierarchy::setRootFrame(GuideId id, float acrossTurn, std::vector<float> rollOffsets) {
    invalidateHash();
    if (HierarchyGuide* g = mutableGuide(id)) {
        g->acrossTurn = acrossTurn;
        g->rollOffsets = std::move(rollOffsets);
    }
}

Vec3f GuideHierarchy::rootAcrossOf(const HierarchyGuide& g, const ScalpMesh& scalp) const {
    if (!scalp.contains(g.root)) return {};
    const Vec3f n = scalp.normal(g.root);
    const HierarchyGuide* above = g.isChild() ? guide(g.parent) : nullptr;
    if (above && isRootTube(above->tube, 0) && above->rootAcross.length() > 0.5f) {
        const Vec3f flat = above->rootAcross - n * above->rootAcross.dot(n);
        if (flat.length() > 1e-4f) return flat.normalized();
    }
    const Vec3f across = scalp.acrossAt(g.root);
    if (g.acrossTurn == 0.0f || across.length() < 0.5f) return across;
    const float c = std::cos(g.acrossTurn), s = std::sin(g.acrossTurn);
    return (across * c + n.cross(across) * s).normalized();
}

void GuideHierarchy::setRootOutline(GuideId id, std::vector<StrandRoot> outline) {
    invalidateHash();
    if (HierarchyGuide* g = mutableGuide(id)) g->rootOutline = std::move(outline);
}

void GuideHierarchy::lock(GuideId id) {
    invalidateHash();
    HierarchyGuide* g = mutableGuide(id);
    if (!g || !g->isChild()) return;
    g->locked = true;
    g->offsets.clear();
    g->rootLocal.clear();  // binds to the scalp on the next evaluate
}

void GuideHierarchy::unlock(GuideId id) {
    invalidateHash();
    HierarchyGuide* g = mutableGuide(id);
    if (!g || !g->isChild() || !g->locked) return;
    const HierarchyGuide* parent = guide(g->parent);
    if (!parent) return;
    bindOffsets(*g, *parent);
    g->locked = false;
    g->rootLocal.clear();
}

void GuideHierarchy::transfer(const ScalpMesh& from, const ScalpMesh& to, const ScalpFit& fit) {
    transfer(ScalpMapping(from, to, fit));
}

void GuideHierarchy::transfer(const ScalpMapping& mapping) {
    invalidateHash();
    const ScalpMesh& from = mapping.from();
    const ScalpMesh& to = mapping.to();
    if (to.triangleCount() == 0) throw std::invalid_argument("transfer: the new scalp has no faces");
    evaluate(&from);
    // The scale each moved guide took (its subtree's tube radii and offsets follow it).
    std::unordered_map<GuideId, float> scales;
    for (HierarchyGuide& g : guides_) {
        if (g.followsParent() || g.points.empty()) continue;
        const bool rooted = g.root.face >= 0 && static_cast<std::size_t>(g.root.face) < from.triangleCount();
        const Vec3f oldRoot = g.points.front();
        carryPinnedRoot(g);  // (another scalp, another across: its root's turn taken there again)
        if (mapping.byNormals()) {
            // closest and bounds: re-rooted at the closest point, turned by the least rotation
            // between the normals, scaled by the fit (as transfers always were).
            const ScalpFit& fit = mapping.fit();
            const float scale = mapping.options().keepLengths ? 1.0f : fit.scale;
            const Vec3f oldNormal = rooted ? from.normal(g.root) : from.closestPoint(oldRoot).normal;
            const SurfacePoint target = mapping.onto(oldRoot);
            const Vec3f n0 = oldNormal.normalized();
            const Vec3f n1 = target.normal.normalized();
            for (Vec3f& p : g.points) p = target.position + rotateBetween((p - oldRoot) * scale, n0, n1);
            g.frameUp = rotateBetween(g.frameUp, n0, n1);
            g.anchored = false;  // (another scalp: its frame there as carried)
            g.root = target.root;
            // A root tube's outline carried as its guide is, its CVs set on the new scalp.
            for (StrandRoot& cv : g.rootOutline) {
                if (!from.contains(cv)) continue;
                const Vec3f p = target.position + rotateBetween((from.position(cv) - oldRoot) * scale, n0, n1);
                cv = to.closestPoint(p).root;
            }
            scales[g.id] = scale;
        } else {
            // The shape carried by the mapping's local rotation and scale at the root.
            const MappedPoint m = rooted ? mapping.map(g.root) : mapping.mapPoint(oldRoot);
            if (m.target.root.face < 0) continue;
            const float scale = mapping.shapeScale(m);
            for (Vec3f& p : g.points) p = m.target.position + m.rotation * ((p - oldRoot) * scale);
            g.frameUp = m.rotation * g.frameUp;
            g.anchored = false;
            g.root = m.target.root;
            for (StrandRoot& cv : g.rootOutline) {  // (each CV mapped as a root is)
                if (!from.contains(cv)) continue;
                const MappedPoint at = mapping.map(cv);
                if (at.target.root.face >= 0) cv = at.target.root;
            }
            scales[g.id] = scale;
        }
        g.rootLocal.clear();  // bind on `to` below
    }
    // A follower takes the scale of the nearest ancestor that moved.
    auto scaleOf = [&](const HierarchyGuide& g) {
        const HierarchyGuide* at = &g;
        for (std::size_t steps = 0; at && steps <= guides_.size(); ++steps) {
            const auto it = scales.find(at->id);
            if (it != scales.end()) return it->second;
            at = guide(at->parent);
        }
        return mapping.byNormals() && !mapping.options().keepLengths ? mapping.fit().scale : 1.0f;
    };
    // The root subdivisions' points mapped as roots are (one that lands nowhere stays: its record
    // then reads it as off the scalp and cuts that root afresh).
    for (RootSubdivisionRecord& r : rootSubdivisions_) {
        for (std::vector<StrandRoot>* list : {&r.outline, &r.sites, &r.samples}) {
            for (StrandRoot& p : *list) {
                if (!from.contains(p)) continue;
                const MappedPoint at = mapping.map(p);
                if (at.target.root.face >= 0) p = at.target.root;
            }
        }
    }
    for (HierarchyGuide& g : guides_) {
        const float scale = scaleOf(g);
        g.tube.scaleWidth(scale);
        // Child offsets are in parent tube sections across (scaled above) and scene units along.
        if (g.followsParent()) {
            for (Vec3f& o : g.offsets) o.z *= scale;
        }
    }
    evaluate(&to);
}

void GuideHierarchy::setKeepsPlace(GuideId id, bool keeps) {
    HierarchyGuide* g = mutableGuide(id);
    if (!g) throw std::invalid_argument("setKeepsPlace: unknown guide");
    if (g->keepsPlace == keeps) return;
    invalidateHash();
    g->keepsPlace = keeps;
    g->rootLocal.clear();  // (bound again at the next evaluate)
}

void GuideHierarchy::setPoints(GuideId id, std::vector<Vec3f> points) {
    invalidateHash();
    HierarchyGuide* g = mutableGuide(id);
    if (!g) throw std::invalid_argument("setPoints: unknown guide");
    // A primary's frame carried with its root's turn (as pose carries it): a brush tipping the guide
    // over moves its tube with it, not twisted round it (frameUp kept as it is would be squared
    // onto the new root direction, which turns it the more the root tips).
    anchorFrameUp(*g);  // (before its frame up turns: its children stay where they root)
    if (!g->followsParent() && g->points.size() >= 2 && points.size() >= 2) {
        const Vec3f from = rootTangent(g->points), to = rootTangent(points);
        const Vec3f up = g->frameUp - from * g->frameUp.dot(from);
        if (up.length() > 1e-6f && from.length() > 0.0f && to.length() > 0.0f) {
            g->frameUp = rotateBetween(up.normalized(), from, to);
        }
    }
    g->points = std::move(points);
    g->rootLocal.clear();  // re-bind to the scalp on the next evaluate
    if (g->followsParent()) {
        if (const HierarchyGuide* parent = guide(g->parent)) bindOffsets(*g, *parent);
    }
    fitLayers(*g);
}

std::size_t GuideHierarchy::setBraid(const std::vector<GuideId>& ids, bool braid) {
    std::size_t changed = 0;
    for (const GuideId id : ids) {
        HierarchyGuide* g = mutableGuide(id);
        if (!g || g->braid == braid) continue;
        g->braid = braid;
        ++changed;
    }
    if (changed) invalidateHash();
    return changed;
}

std::size_t GuideHierarchy::setRootPinned(const std::vector<GuideId>& ids, bool pinned) {
    std::size_t changed = 0;
    for (const GuideId id : ids) {
        HierarchyGuide* g = mutableGuide(id);
        if (!g || g->rootPinned == pinned) continue;
        // (Unpinned, its frame carries on from the frame up its pin last set: nothing turns at the root.)
        g->rootPinned = pinned;
        g->rootTurnSet = false;
        g->rootTurn = 0.0f;
        ++changed;
    }
    if (changed) invalidateHash();
    return changed;
}

void GuideHierarchy::setTube(GuideId id, TubeProfile tube) {
    invalidateHash();
    HierarchyGuide* g = mutableGuide(id);
    if (!g) return;
    // A primary given a shape (another shape, or its first: round to shaped) lays its frame across
    // the scalp at its next evaluate, so the new shape lies flat on the head at twist 0; not one
    // with children (they would turn round it).
    const bool newShape = tube.shaped() && (!g->tube.shaped() || !tube.sameShape(g->tube));
    if (newShape && !g->isChild()) {
        const bool parent = std::any_of(guides_.begin(), guides_.end(), [&](const HierarchyGuide& c) { return c.parent == id; });
        if (!parent) {
            g->layFrame = true;
            g->rootTurnSet = false;  // (a pinned root laid across the scalp anew with its new shape)
            g->pinFromFrame = false;
        }
    }
    const TubeProfile before = g->tube;
    g->tube = std::move(tube);
    adoptTubeShape(g->tube);
    if (isRootTube(g->tube, 0) &&
        (before.width != g->tube.width || before.aspect != g->tube.aspect || before.twist != g->tube.twist)) {
        const TubeProfile after = g->tube;
        carryToSlices(id, before, after);
    }
}

void GuideHierarchy::carryToSlices(GuideId id, const TubeProfile& before, const TubeProfile& after) {
    for (const GuideId k : childrenOf(id)) {
        HierarchyGuide* c = mutableGuide(k);
        if (!c || !isRootTube(c->tube, 0)) continue;
        const TubeProfile was = c->tube;
        const std::size_t n = std::max<std::size_t>(c->points.size(), 2);
        std::vector<float> width(n), aspect(n), twist(n);
        for (std::size_t i = 0; i < n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n - 1);
            width[i] = was.widthAt(t) * after.widthAt(t) / std::max(before.widthAt(t), 1e-9f);
            aspect[i] = std::clamp(was.aspectAt(t) * after.aspectAt(t) / std::max(before.aspectAt(t), 1e-6f), 0.01f, 100.0f);
            twist[i] = was.twistAt(t) + after.twistAt(t) - before.twistAt(t);
        }
        c->tube.width = std::move(width);
        c->tube.aspect = std::move(aspect);
        c->tube.twist = std::move(twist);
        invalidateHash();
        carryToSlices(k, was, c->tube);
    }
}

void GuideHierarchy::adoptTubeShape(TubeProfile& tube) {
    // Each library shape among its profiles (root, mid, tip).
    tube.forEachCustom([&](CustomTubeShapePtr& custom) {
        invalidateHash();
        const auto it = tubeShapes_.find(custom->name);
        if (it == tubeShapes_.end()) {
            tubeShapes_.emplace(custom->name, custom);
        } else {
            custom = it->second;
        }
    });
}

CustomTubeShapePtr GuideHierarchy::tubeShape(const std::string& name) const {
    const auto it = tubeShapes_.find(name);
    return it == tubeShapes_.end() ? nullptr : it->second;
}

std::vector<CustomTubeShapePtr> GuideHierarchy::libraryTubeShapes() const {
    std::vector<CustomTubeShapePtr> out;
    for (const auto& [name, shape] : tubeShapes_) {
        if (!isOwnedTubeShape(name)) out.push_back(shape);
    }
    return out;
}

namespace {
std::string ownedRefusal(const std::string& name) {
    return "'" + name + "' is a root tube's drawn root, not a library shape: the Roots brush reshapes it";
}
}  // namespace

CustomTubeShapePtr GuideHierarchy::setTubeShape(const std::string& name, const std::vector<SectionPoint>& points, bool smooth) {
    if (isOwnedTubeShape(name)) throw std::invalid_argument(ownedRefusal(name));
    return storeTubeShape(name, points, smooth);
}

CustomTubeShapePtr GuideHierarchy::setOwnedTubeShape(const std::string& name, const std::vector<SectionPoint>& points, bool smooth,
                                                     bool origin) {
    if (!isOwnedTubeShape(name)) {
        throw std::invalid_argument("'" + name + "' is not a root tube's shape (" + kOwnedTubeShapePrefix + "<n>)");
    }
    return storeTubeShape(name, points, smooth, origin);
}

CustomTubeShapePtr GuideHierarchy::storeTubeShape(const std::string& name, const std::vector<SectionPoint>& points, bool smooth,
                                                  bool origin) {
    CustomTubeShapePtr shape = makeCustomTubeShape(name, points, smooth, origin);  // throws before anything changes
    invalidateHash();
    tubeShapes_[name] = shape;
    for (HierarchyGuide& g : guides_) {
        g.tube.forEachCustom([&](CustomTubeShapePtr& custom) {
            if (custom->name == name) custom = shape;
        });
    }
    return shape;
}

void GuideHierarchy::renameTubeShape(const std::string& from, const std::string& to) {
    const auto it = tubeShapes_.find(from);
    if (it == tubeShapes_.end()) throw std::invalid_argument("no tube shape named '" + from + "'");
    if (isOwnedTubeShape(from)) throw std::invalid_argument(ownedRefusal(from));
    if (from == to) return;
    if (isOwnedTubeShape(to)) {
        throw std::invalid_argument("'" + std::string(kOwnedTubeShapePrefix) + "' names are kept for root tubes' drawn roots");
    }
    checkTubeShapeName(to);
    if (tubeShapes_.count(to)) throw std::invalid_argument("a tube shape named '" + to + "' exists");
    invalidateHash();
    auto renamed = std::make_shared<CustomTubeShape>(*it->second);
    renamed->name = to;
    tubeShapes_.erase(it);
    tubeShapes_[to] = renamed;
    for (HierarchyGuide& g : guides_) {
        g.tube.forEachCustom([&](CustomTubeShapePtr& custom) {
            if (custom->name == from) custom = renamed;
        });
    }
}

void GuideHierarchy::setLengthKeys(LengthKeySet keys) {
    lengthKeys_ = std::move(keys);
    invalidateHash();
}

namespace {
bool sameRoots(const std::vector<StrandRoot>& a, const std::vector<StrandRoot>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const StrandRoot& x, const StrandRoot& y) {
               return x.face == y.face && x.u == y.u && x.v == y.v;
           });
}
}  // namespace

bool RootSubdivisionSource::operator==(const RootSubdivisionSource& o) const {
    auto same = [](const Vec3f& a, const Vec3f& b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    if (points.size() != o.points.size()) return false;
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (!same(points[i], o.points[i])) return false;
    }
    return same(frameUp, o.frameUp) && same(normal, o.normal) && same(across, o.across) && width == o.width &&
           aspect == o.aspect && twist == o.twist && roll == o.roll && root.face == o.root.face && root.u == o.root.u &&
           root.v == o.root.v;
}

bool RootSubdivisionRecord::operator==(const RootSubdivisionRecord& o) const {
    return id == o.id && map == o.map && sameRoots(outline, o.outline) && sameRoots(sites, o.sites) && cells == o.cells &&
           sameRoots(samples, o.samples) && density == o.density && sizeAtZero == o.sizeAtZero && sizeAtOne == o.sizeAtOne &&
           multiplier == o.multiplier && seed == o.seed && source == o.source;
}

void GuideHierarchy::setRootSubdivisions(std::vector<RootSubdivisionRecord> records) {
    rootSubdivisions_ = std::move(records);
    invalidateHash();
}

std::size_t GuideHierarchy::removeTubeShape(const std::string& name) {
    if (!tubeShapes_.count(name)) throw std::invalid_argument("no tube shape named '" + name + "'");
    if (isOwnedTubeShape(name)) throw std::invalid_argument(ownedRefusal(name) + " (it goes with its last guide)");
    invalidateHash();
    tubeShapes_.erase(name);
    std::size_t reverted = 0;
    // A root profile goes round; a mid or tip profile is unset.
    for (HierarchyGuide& g : guides_) {
        if (!g.tube.usesShape(name)) continue;
        if (g.tube.custom && g.tube.custom->name == name) {
            g.tube.custom = nullptr;
            g.tube.shape = TubeShape::Round;
        }
        if (g.tube.midShape && g.tube.midShape->custom && g.tube.midShape->custom->name == name) g.tube.midShape.reset();
        if (g.tube.tipShape && g.tube.tipShape->custom && g.tube.tipShape->custom->name == name) g.tube.tipShape.reset();
        ++reverted;
    }
    return reverted;
}

std::size_t GuideHierarchy::tubeShapeUsers(const std::string& name) const {
    std::size_t users = 0;
    for (const HierarchyGuide& g : guides_) users += g.tube.usesShape(name) ? 1 : 0;
    return users;
}

void GuideHierarchy::setAttribute(GuideId id, const std::string& name, float value) {
    invalidateHash();
    if (HierarchyGuide* g = mutableGuide(id)) g->attributes[name] = value;
}

void GuideHierarchy::setPointAttribute(GuideId id, const std::string& name, std::vector<float> values) {
    invalidateHash();
    HierarchyGuide* g = mutableGuide(id);
    if (!g) return;
    if (values.empty()) {
        g->pointAttributes.erase(name);
        return;
    }
    g->pointAttributes[name] = resampleLayer(values, g->points.size());
}

// ---------------------------------------------------------------------------
// Output

std::map<std::string, float> GuideHierarchy::effectiveAttributes(const HierarchyGuide& g) const {
    // Ancestors first, so a guide's own values override what it inherits.
    std::vector<const HierarchyGuide*> chain{&g};
    for (const HierarchyGuide* p = guide(g.parent); p && chain.size() <= guides_.size(); p = guide(p->parent)) {
        chain.push_back(p);
    }
    std::map<std::string, float> out;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        for (const auto& [name, value] : (*it)->attributes) out[name] = value;
    }
    return out;
}

bool GuideHierarchy::effectiveAttribute(const HierarchyGuide& g, const std::string& name, float* value) const {
    std::size_t steps = 0;
    for (const HierarchyGuide* p = &g; p && steps <= guides_.size(); p = guide(p->parent), ++steps) {
        auto it = p->attributes.find(name);
        if (it != p->attributes.end()) {
            *value = it->second;
            return true;
        }
    }
    return false;
}

std::map<std::string, std::vector<float>> GuideHierarchy::effectivePointAttributes(const HierarchyGuide& g) const {
    // Ancestors first, so a guide's own layers override what it inherits; each
    // inherited layer is resampled along the guide to its own point count.
    std::vector<const HierarchyGuide*> chain{&g};
    for (const HierarchyGuide* p = guide(g.parent); p && chain.size() <= guides_.size(); p = guide(p->parent)) {
        chain.push_back(p);
    }
    std::map<std::string, std::vector<float>> out;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        for (const auto& [name, values] : (*it)->pointAttributes) out[name] = resampleLayer(values, g.points.size());
    }
    return out;
}

bool GuideHierarchy::effectivePointAttribute(const HierarchyGuide& g, const std::string& name,
                                             std::vector<float>* values) const {
    std::size_t steps = 0;
    for (const HierarchyGuide* p = &g; p && steps <= guides_.size(); p = guide(p->parent), ++steps) {
        auto it = p->pointAttributes.find(name);
        if (it != p->pointAttributes.end()) {
            *values = resampleLayer(it->second, g.points.size());
            return true;
        }
    }
    return false;
}

bool GuideHierarchy::hasPointAttributes() const {
    for (const HierarchyGuide& g : guides_) {
        if (!g.pointAttributes.empty()) return true;
    }
    return false;
}

std::vector<std::string> GuideHierarchy::pointAttributeNames() const {
    std::set<std::string> names;
    for (const HierarchyGuide& g : guides_) {
        for (const auto& [name, values] : g.pointAttributes) names.insert(name);
    }
    return {names.begin(), names.end()};
}

std::vector<std::string> GuideHierarchy::attributeNames() const {
    std::set<std::string> names;
    for (const HierarchyGuide& g : guides_) {
        for (const auto& [name, value] : g.attributes) names.insert(name);
        for (const auto& [name, values] : g.pointAttributes) names.insert(name);
    }
    return {names.begin(), names.end()};
}

void GuideHierarchy::removeAttribute(const std::string& name) {
    invalidateHash();
    for (HierarchyGuide& g : guides_) {
        g.attributes.erase(name);
        g.pointAttributes.erase(name);
    }
}

void GuideHierarchy::renameAttribute(const std::string& from, const std::string& to) {
    invalidateHash();
    if (from == to) return;
    const auto names = attributeNames();
    if (std::find(names.begin(), names.end(), to) != names.end()) {
        throw std::invalid_argument("a guide attribute named '" + to + "' already exists");
    }
    for (HierarchyGuide& g : guides_) {
        auto it = g.attributes.find(from);
        if (it != g.attributes.end()) {
            const float value = it->second;
            g.attributes.erase(it);
            g.attributes[to] = value;
        }
        auto pt = g.pointAttributes.find(from);
        if (pt != g.pointAttributes.end()) {
            std::vector<float> values = std::move(pt->second);
            g.pointAttributes.erase(pt);
            g.pointAttributes[to] = std::move(values);
        }
    }
}

bool GuideHierarchy::hasAttributes() const {
    for (const HierarchyGuide& g : guides_) {
        if (!g.attributes.empty()) return true;
    }
    return false;
}

namespace {
const HierarchyGuide* baseOf(const HierarchyGuide& g, const std::vector<HierarchyGuide>& guides,
                             const std::unordered_map<GuideId, std::size_t>& index) {
    const HierarchyGuide* at = &g;
    for (std::size_t steps = 0; at->parent != kNoGuide && steps < guides.size(); ++steps) {
        const auto it = index.find(at->parent);
        if (it == index.end()) break;
        at = &guides[it->second];
    }
    return at;
}
}  // namespace

StrandRoot GuideHierarchy::baseRootOf(const HierarchyGuide& g) const { return baseOf(g, guides_, index_)->root; }

GuideId GuideHierarchy::baseIdOf(const HierarchyGuide& g) const { return baseOf(g, guides_, index_)->id; }

std::vector<GuideId> GuideHierarchy::rootTubeIds() const {
    std::vector<GuideId> out;
    for (const HierarchyGuide& g : guides_) {
        if (!g.isChild() && isRootTube(g.tube, 0)) out.push_back(g.id);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::array<float, 3> rootTubeColor(std::size_t k) {
    // colorsys.hsv_to_rgb(hue, 0.8, value), as root_tubes.region_colors.
    const double hue = std::fmod(static_cast<double>(k) * 0.618033988749895, 1.0);
    const double v = std::array<double, 3>{0.95, 0.7, 0.5}[(k / 7) % 3];
    const double sat = 0.8;
    const int i = static_cast<int>(hue * 6.0);
    const double f = hue * 6.0 - i;
    const double p = v * (1.0 - sat), q = v * (1.0 - sat * f), t = v * (1.0 - sat * (1.0 - f));
    double r = v, g = t, b = p;
    switch (i % 6) {
        case 0: r = v; g = t; b = p; break;
        case 1: r = q; g = v; b = p; break;
        case 2: r = p; g = v; b = t; break;
        case 3: r = p; g = q; b = v; break;
        case 4: r = t; g = p; b = v; break;
        default: r = v; g = p; b = q; break;
    }
    return {static_cast<float>(r), static_cast<float>(g), static_cast<float>(b)};
}

GuideSet GuideHierarchy::flattenGroup(GroupId groupId) const {
    GuideSet set;
    const bool attributes = hasAttributes();
    const bool layers = hasPointAttributes();
    const int depth = groupDepth(groupId);
    for (const HierarchyGuide& g : guides_) {
        if (g.group != groupId || g.points.size() < 2) continue;
        Guide& out = set.add(g.id, g.points);
        out.root = g.root;
        out.hasTube = true;
        out.tube = g.tube;
        out.tube.scaleWidth(scale_);
        out.tubeScale = scale_;
        out.frameUp = g.frameUp;
        out.rootAcross = g.rootAcross;
        out.rootRing = g.rootRing;
        out.rootFoot = g.rootFoot;
        out.rootFootSet = g.rootFootSet;
        out.depth = depth;
        out.baseRoot = baseRootOf(g);
        out.baseId = baseIdOf(g);
        out.parentId = g.parent;
        out.braid = g.braid;
        if (attributes) out.attributes = effectiveAttributes(g);
        if (layers) out.pointAttributes = effectivePointAttributes(g);
    }
    return set;
}

GuideSet GuideHierarchy::flatten(int level) const {
    GuideSet set;
    const bool attributes = hasAttributes();
    const bool layers = hasPointAttributes();
    std::unordered_map<GroupId, int> depths;
    for (const GuideGroup& grp : groups_) depths[grp.id] = groupDepth(grp.id);
    const std::set<GroupId> deepest = level < 0 ? deepestGroups() : std::set<GroupId>{};
    for (const HierarchyGuide& g : guides_) {
        if ((level < 0 ? !deepest.count(g.group) : depths[g.group] != level) || g.points.size() < 2) continue;
        Guide& out = set.add(g.id, g.points);
        out.root = g.root;
        out.hasTube = true;
        out.tube = g.tube;
        out.tube.scaleWidth(scale_);
        out.tubeScale = scale_;
        out.frameUp = g.frameUp;
        out.rootAcross = g.rootAcross;
        out.rootRing = g.rootRing;
        out.rootFoot = g.rootFoot;
        out.rootFootSet = g.rootFootSet;
        out.depth = depths[g.group];
        out.baseRoot = baseRootOf(g);
        out.baseId = baseIdOf(g);
        out.parentId = g.parent;
        out.braid = g.braid;
        if (attributes) out.attributes = effectiveAttributes(g);
        if (layers) out.pointAttributes = effectivePointAttributes(g);
    }
    return set;
}

std::uint64_t GuideHierarchy::contentHash() const {
    if (hashMemo_.valid.load(std::memory_order_acquire)) return hashMemo_.value.load(std::memory_order_relaxed);
    const std::uint64_t h = computeContentHash();
    hashMemo_.value.store(h, std::memory_order_relaxed);
    hashMemo_.valid.store(true, std::memory_order_release);
    return h;
}

namespace {

// RootSubdivisionRecord as JSON: points on the scalp as [face, u, v], as rootOutline.
nlohmann::json rootsJson(const std::vector<StrandRoot>& roots) {
    nlohmann::json out = nlohmann::json::array();
    for (const StrandRoot& r : roots) out.push_back({r.face, r.u, r.v});
    return out;
}
std::vector<StrandRoot> rootsFromJson(const nlohmann::json& a) {
    std::vector<StrandRoot> out;
    if (!a.is_array()) return out;
    for (const nlohmann::json& r : a) {
        if (!r.is_array() || r.size() != 3) throw std::runtime_error("a point on the scalp is [face, u, v]");
        out.push_back({r.at(0).get<std::int32_t>(), r.at(1).get<float>(), r.at(2).get<float>()});
    }
    return out;
}
nlohmann::json vecJson(const Vec3f& v) { return nlohmann::json::array({v.x, v.y, v.z}); }
Vec3f vecFromJson(const nlohmann::json& j) {
    return j.is_array() && j.size() == 3 ? Vec3f{j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>()} : Vec3f{};
}
nlohmann::json rootSubdivisionsJson(const std::vector<RootSubdivisionRecord>& records) {
    nlohmann::json out = nlohmann::json::array();
    for (const RootSubdivisionRecord& r : records) {
        nlohmann::json j{{"id", r.id}, {"map", r.map}, {"outline", rootsJson(r.outline)}, {"sites", rootsJson(r.sites)},
                         {"cells", r.cells}, {"samples", rootsJson(r.samples)}, {"density", r.density},
                         {"sizeAtZero", r.sizeAtZero}, {"sizeAtOne", r.sizeAtOne}, {"multiplier", r.multiplier}, {"seed", r.seed}};
        if (!r.source.points.empty()) {
            nlohmann::json pts = nlohmann::json::array();
            for (const Vec3f& p : r.source.points) pts.push_back(vecJson(p));
            j["source"] = {{"points", pts}, {"frameUp", vecJson(r.source.frameUp)}, {"normal", vecJson(r.source.normal)},
                           {"across", vecJson(r.source.across)}, {"width", r.source.width}, {"aspect", r.source.aspect},
                           {"twist", r.source.twist}, {"roll", r.source.roll},
                           {"root", {r.source.root.face, r.source.root.u, r.source.root.v}}};
        }
        out.push_back(std::move(j));
    }
    return out;
}
std::vector<RootSubdivisionRecord> rootSubdivisionsFromJson(const nlohmann::json& a) {
    std::vector<RootSubdivisionRecord> out;
    if (!a.is_array()) throw std::runtime_error("not a list");
    for (const nlohmann::json& j : a) {
        RootSubdivisionRecord r;
        r.id = j.value("id", 0u);
        r.map = j.value("map", std::string());
        r.outline = rootsFromJson(j.value("outline", nlohmann::json::array()));
        r.sites = rootsFromJson(j.value("sites", nlohmann::json::array()));
        r.cells = j.value("cells", std::vector<GuideId>{});
        r.samples = rootsFromJson(j.value("samples", nlohmann::json::array()));
        r.density = j.value("density", std::vector<float>{});
        r.sizeAtZero = j.value("sizeAtZero", 0.0f);
        r.sizeAtOne = j.value("sizeAtOne", 0.0f);
        r.multiplier = j.value("multiplier", 1.0f);
        if (j.contains("source") && j.at("source").is_object()) {
            const nlohmann::json& s = j.at("source");
            for (const nlohmann::json& p : s.value("points", nlohmann::json::array())) r.source.points.push_back(vecFromJson(p));
            r.source.frameUp = vecFromJson(s.value("frameUp", nlohmann::json()));
            r.source.normal = vecFromJson(s.value("normal", nlohmann::json()));
            r.source.across = vecFromJson(s.value("across", nlohmann::json()));
            r.source.width = s.value("width", std::vector<float>{});
            r.source.aspect = s.value("aspect", std::vector<float>{});
            r.source.twist = s.value("twist", std::vector<float>{});
            r.source.roll = s.value("roll", std::vector<float>{});
            const nlohmann::json root = s.value("root", nlohmann::json());
            if (root.is_array() && root.size() == 3) r.source.root = {root.at(0).get<std::int32_t>(), root.at(1).get<float>(), root.at(2).get<float>()};
        }
        r.seed = j.value("seed", std::uint64_t{0});
        if (r.cells.size() != r.sites.size() || r.density.size() != r.samples.size()) {
            throw std::runtime_error("a subdivision's cells or samples do not match");
        }
        out.push_back(std::move(r));
    }
    return out;
}

}  // namespace

std::uint64_t GuideHierarchy::computeContentHash() const {
    std::uint64_t h = hashCombine(hash64(groups_.size()), boundTopology_);
    if (scale_ != 1.0f) h = hashFloat(h, scale_);  // (a hierarchy at 1 hashes as it always has)
    for (const GuideGroup& g : groups_) {
        h = hashCombine(hashCombine(h, g.id), g.parent);
        h = hashString(h, g.name);
        if (g.segments > 0) h = hashCombine(h, static_cast<std::uint64_t>(g.segments));  // (none: hashes as it always has)
    }
    if (!tubeShapes_.empty()) {  // (a hierarchy without custom shapes hashes as it always has)
        h = hashCombine(h, tubeShapes_.size());
        for (const auto& [name, shape] : tubeShapes_) h = hashCombine(hashString(h, name), shape->hash);
    }
    if (!lengthKeys_.empty()) h = hashString(hashCombine(h, 0x1E6Bu), lengthKeys_.toJson());  // (none: as it always has)
    if (!rootSubdivisions_.empty()) h = hashString(hashCombine(h, 0x5B85u), rootSubdivisionsJson(rootSubdivisions_).dump());
    h = hashCombine(h, guides_.size());
    for (const HierarchyGuide& g : guides_) {
        h = hashCombine(hashCombine(hashCombine(h, g.id), g.group), g.parent);
        h = hashCombine(h, g.locked ? 1 : 0);
        if (g.ownSegments) h = hashCombine(h, 0x05E6u);  // (none: as it always has)
        if (g.braid) h = hashCombine(h, 0xB4A1Du);
        if (g.rootPinned) h = hashFloat(hashCombine(h, g.rootTurnSet ? 0x9172u : 0x9171u), g.rootTurn);
        h = hashCombine(h, static_cast<std::uint64_t>(static_cast<std::int64_t>(g.root.face)));
        h = hashFloat(hashFloat(h, g.root.u), g.root.v);
        if (!g.rootOutline.empty()) {
            h = hashCombine(h, g.rootOutline.size() + 0x0071u);
            for (const StrandRoot& r : g.rootOutline) {
                h = hashFloat(hashFloat(hashCombine(h, static_cast<std::uint64_t>(static_cast<std::int64_t>(r.face))), r.u), r.v);
            }
        }
        if (g.acrossTurn != 0.0f || !g.rollOffsets.empty()) {
            h = hashFloat(hashCombine(h, 0xAC05u + g.rollOffsets.size()), g.acrossTurn);
            for (const float r : g.rollOffsets) h = hashFloat(h, r);
        }
        h = hashVec(h, g.frameUp);
        h = hashTube(h, g.tube);
        for (const auto& [k, v] : g.attributes) h = hashFloat(hashString(h, k), v);
        for (const auto& [k, values] : g.pointAttributes) {
            h = hashCombine(hashString(h, k), values.size());
            for (const float v : values) h = hashFloat(h, v);
        }
        h = hashCombine(h, g.points.size());
        for (const Vec3f& p : g.points) h = hashVec(h, p);
        h = hashCombine(h, g.offsets.size());
        for (const Vec3f& o : g.offsets) h = hashVec(h, o);
        if (g.offsetsAlongCurve) h = hashCombine(h, 0xA1C0u);
        if (g.pointCount > 0) h = hashCombine(h, static_cast<std::uint64_t>(g.pointCount) + 0x9C0u);  // (none: as it always has)
        h = hashCombine(h, g.rootLocal.size());
        for (const Vec3f& l : g.rootLocal) h = hashVec(h, l);
        h = hashVec(h, g.frameUpLocal);
        if (g.anchored) h = hashVec(hashCombine(h, 0xA9C4u), g.anchorUpLocal);
    }
    return h;
}

// ---------------------------------------------------------------------------
// JSON

namespace {

using json = nlohmann::json;

json vecsToJson(const std::vector<Vec3f>& v) {
    json a = json::array();
    for (const Vec3f& p : v) {
        a.push_back(p.x);
        a.push_back(p.y);
        a.push_back(p.z);
    }
    return a;
}

std::vector<Vec3f> vecsFromJson(const json& a) {
    if (a.size() % 3 != 0) throw std::runtime_error("point array length is not a multiple of 3");
    std::vector<Vec3f> v(a.size() / 3);
    for (std::size_t i = 0; i < v.size(); ++i) {
        v[i] = {a[3 * i].get<float>(), a[3 * i + 1].get<float>(), a[3 * i + 2].get<float>()};
    }
    return v;
}

json guideToJson(const HierarchyGuide& g) {
    json j = {
        {"id", g.id},
        {"group", g.group},
        {"root", {g.root.face, g.root.u, g.root.v}},
        {"frameUp", {g.frameUp.x, g.frameUp.y, g.frameUp.z}},
        {"tube", {{"shape", g.tube.shapeName()}, {"width", g.tube.width}, {"aspect", g.tube.aspect}, {"twist", g.tube.twist}}},
    };
    // The mid's and the tip's profiles where set (GH-59).
    if (g.tube.midShape) j["tube"]["midShape"] = g.tube.midShape->name();
    if (g.tube.tipShape) j["tube"]["tipShape"] = g.tube.tipShape->name();
    if (g.tube.rootHold != 0.0f) j["tube"]["rootHold"] = g.tube.rootHold;
    if (g.tube.midHold != 0.0f) j["tube"]["midHold"] = g.tube.midHold;
    if (g.tube.tipHold != 0.0f) j["tube"]["tipHold"] = g.tube.tipHold;
    if (g.tube.midAt != 0.5f) j["tube"]["midAt"] = g.tube.midAt;
    if (!g.tube.rollOnScalp) j["tube"]["rollOnScalp"] = false;
    if (g.parent != kNoGuide) j["parent"] = g.parent;
    if (g.locked) j["locked"] = true;
    if (g.ownSegments) j["ownSegments"] = true;
    if (g.braid) j["braid"] = true;
    if (g.rootPinned) {
        j["rootPinned"] = true;
        if (g.rootTurnSet) j["rootTurn"] = g.rootTurn;
    }
    if (!g.rootOutline.empty()) {
        json cvs = json::array();
        for (const StrandRoot& r : g.rootOutline) cvs.push_back({r.face, r.u, r.v});
        j["rootOutline"] = std::move(cvs);
    }
    if (g.acrossTurn != 0.0f) j["acrossTurn"] = g.acrossTurn;
    if (!g.rollOffsets.empty()) j["rollOffsets"] = g.rollOffsets;
    if (!g.attributes.empty()) j["attributes"] = g.attributes;
    if (!g.pointAttributes.empty()) j["pointAttributes"] = g.pointAttributes;
    if (g.followsParent()) {
        j["offsets"] = vecsToJson(g.offsets);
        if (g.offsetsAlongCurve) j["offsetsAlongCurve"] = true;
        if (g.pointCount > 0) j["pointCount"] = g.pointCount;
    } else {
        j["points"] = vecsToJson(g.points);
        if (!g.rootLocal.empty()) {
            j["rootLocal"] = vecsToJson(g.rootLocal);
            j["frameUpLocal"] = {g.frameUpLocal.x, g.frameUpLocal.y, g.frameUpLocal.z};
        }
        if (g.anchored) j["anchorUp"] = {g.anchorUpLocal.x, g.anchorUpLocal.y, g.anchorUpLocal.z};
    }
    return j;
}

// A guide from its JSON. Its tube's shape: a built-in's name, or one of `library`'s; another
// (a library shape that is missing) loads round, its name in `missing`.
HierarchyGuide guideFromJson(const json& j, const TubeShapeLibrary& library, std::string* missing) {
    HierarchyGuide g;
    g.id = j.at("id").get<GuideId>();
    g.group = j.at("group").get<GroupId>();
    g.parent = j.value("parent", kNoGuide);
    g.locked = j.value("locked", false);
    g.ownSegments = j.value("ownSegments", false);
    g.braid = j.value("braid", false);
    g.rootPinned = j.value("rootPinned", false);
    g.rootTurnSet = g.rootPinned && j.contains("rootTurn");
    g.rootTurn = g.rootTurnSet ? j.at("rootTurn").get<float>() : 0.0f;
    const json& r = j.at("root");
    g.root = {r.at(0).get<std::int32_t>(), r.at(1).get<float>(), r.at(2).get<float>()};
    const json& up = j.at("frameUp");
    g.frameUp = {up.at(0).get<float>(), up.at(1).get<float>(), up.at(2).get<float>()};
    // The tube's sections (tube.h); what is missing keeps its default (a groom saved before
    // sections: its tubes' old "radius" is not read, by decision: no format migrations).
    if (j.contains("tube")) {
        const json& tube = j.at("tube");
        // (A crescent, a shape there was for a while, reads as round.)
        if (tube.contains("shape")) {
            const std::string shape = tube.at("shape").get<std::string>();
            if (!parseTubeShape(shape, &g.tube.shape) && shape != "crescent") {
                const auto it = library.find(shape);
                if (it != library.end()) {
                    g.tube.custom = it->second;
                } else if (missing) {
                    *missing = shape;
                }
            }
        }
        auto list = [&](const char* key, std::vector<float>& into) {
            if (!tube.contains(key) || !tube.at(key).is_array()) return;  // (a groom saved before sections: a number)
            std::vector<float> values = tube.at(key).get<std::vector<float>>();
            if (!values.empty()) into = std::move(values);
        };
        list("width", g.tube.width);
        list("aspect", g.tube.aspect);
        list("twist", g.tube.twist);
        // The mid's and the tip's profiles (a library shape that is missing: unset, its name in `missing`).
        for (const auto& [key, into] : {std::pair<const char*, std::optional<TubeShapeRef>*>{"midShape", &g.tube.midShape},
                                        std::pair<const char*, std::optional<TubeShapeRef>*>{"tipShape", &g.tube.tipShape}}) {
            if (!tube.contains(key) || !tube.at(key).is_string()) continue;
            const std::string shape = tube.at(key).get<std::string>();
            TubeShapeRef ref;
            if (tubeShapeByName(shape, &library, &ref)) {
                *into = ref;
            } else if (missing && missing->empty()) {
                *missing = shape;
            }
        }
        for (const auto& [key, into] : {std::pair<const char*, float*>{"rootHold", &g.tube.rootHold},
                                        std::pair<const char*, float*>{"midHold", &g.tube.midHold},
                                        std::pair<const char*, float*>{"tipHold", &g.tube.tipHold},
                                        std::pair<const char*, float*>{"midAt", &g.tube.midAt}}) {
            if (tube.contains(key) && tube.at(key).is_number()) *into = std::clamp(tube.at(key).get<float>(), 0.0f, 1.0f);
        }
        if (tube.contains("rollOnScalp") && tube.at("rollOnScalp").is_boolean()) {
            g.tube.rollOnScalp = tube.at("rollOnScalp").get<bool>();
        }
    }
    if (j.contains("rootOutline") && j.at("rootOutline").is_array()) {
        for (const json& cv : j.at("rootOutline")) {
            if (!cv.is_array() || cv.size() != 3) continue;
            g.rootOutline.push_back({cv.at(0).get<std::int32_t>(), cv.at(1).get<float>(), cv.at(2).get<float>()});
        }
    }
    g.acrossTurn = j.value("acrossTurn", 0.0f);
    g.rollOffsets = j.value("rollOffsets", std::vector<float>{});
    if (j.contains("attributes")) g.attributes = j.at("attributes").get<std::map<std::string, float>>();
    if (j.contains("pointAttributes")) {
        g.pointAttributes = j.at("pointAttributes").get<std::map<std::string, std::vector<float>>>();
    }
    if (j.contains("points")) g.points = vecsFromJson(j.at("points"));
    if (j.contains("offsets")) g.offsets = vecsFromJson(j.at("offsets"));
    g.offsetsAlongCurve = j.value("offsetsAlongCurve", false);
    g.pointCount = std::min(j.value("pointCount", std::uint32_t{0}), std::uint32_t{257});
    if (j.contains("rootLocal")) g.rootLocal = vecsFromJson(j.at("rootLocal"));
    if (j.contains("frameUpLocal")) {
        const json& ul = j.at("frameUpLocal");
        g.frameUpLocal = {ul.at(0).get<float>(), ul.at(1).get<float>(), ul.at(2).get<float>()};
    }
    if (j.contains("anchorUp")) {
        const json& au = j.at("anchorUp");
        g.anchorUpLocal = {au.at(0).get<float>(), au.at(1).get<float>(), au.at(2).get<float>()};
        g.anchored = true;
    }
    return g;
}

// Where a guide data text's guides are: the byte ranges of the elements of the root object's
// "guides" array, and the array's own range ('[' to past ']'). False when the text is not shaped
// as GuideHierarchy::toJson writes it (another "guides" key, nothing found, unbalanced): the
// caller parses it whole. A scan of the bytes, strings (and their escapes) skipped.
bool findGuideElements(const std::string& text, std::vector<std::pair<std::size_t, std::size_t>>& elements,
                       std::size_t& arrayBegin, std::size_t& arrayEnd) {
    elements.clear();
    arrayBegin = arrayEnd = std::string::npos;
    int depth = 0;
    bool inGuides = false, found = false;
    std::size_t elementBegin = std::string::npos;
    auto skipSpace = [&](std::size_t i) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) ++i;
        return i;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"') {
            const std::size_t open = i;
            for (++i; i < text.size() && text[i] != '"'; ++i) {
                if (text[i] == '\\') ++i;
            }
            if (i >= text.size()) return false;
            // A key of the root object: "guides" followed by its array.
            if (depth == 1 && !inGuides && i - open - 1 == 6 && text.compare(open + 1, 6, "guides") == 0) {
                std::size_t k = skipSpace(i + 1);
                if (k >= text.size() || text[k] != ':') continue;  // a value, not a key
                if (found) return false;                            // twice: the last would win
                k = skipSpace(k + 1);
                if (k >= text.size() || text[k] != '[') return false;
                found = inGuides = true;
                arrayBegin = k;
                depth = 2;
                i = k;
                const std::size_t first = skipSpace(k + 1);
                if (first < text.size() && text[first] != ']') elementBegin = first;
            }
            continue;
        }
        if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            if (inGuides && depth == 2) {  // the guides array closes
                if (elementBegin != std::string::npos) elements.emplace_back(elementBegin, i);
                elementBegin = std::string::npos;
                inGuides = false;
                arrayEnd = i + 1;
            }
            if (--depth < 0) return false;
        } else if (c == ',' && inGuides && depth == 2) {
            if (elementBegin == std::string::npos) return false;
            elements.emplace_back(elementBegin, i);
            elementBegin = skipSpace(i + 1);
        }
    }
    return found && depth == 0 && arrayEnd != std::string::npos;
}

}  // namespace

std::string GuideHierarchy::toJson() const {
    json groups = json::array();
    for (const GuideGroup& g : groups_) {
        json group = {{"id", g.id}, {"name", g.name}, {"parent", g.parent}};
        if (g.segments > 0) group["segments"] = g.segments;
        if (g.segmentLength > 0.0f) group["segmentLength"] = g.segmentLength;
        groups.push_back(std::move(group));
    }
    // Each guide written on its own, side by side (the text of a big groom's guides took tens of
    // ms on one thread), then joined as one document's dump would join them: the root's keys in
    // their sorted order (nlohmann's objects keep them sorted), no spaces. The same bytes.
    std::vector<std::string> guides(guides_.size());
    parallelFor(0, guides_.size(), [&](std::size_t i) { guides[i] = guideToJson(guides_[i]).dump(); }, 16);
    std::size_t size = 64;
    for (const std::string& g : guides) size += g.size() + 1;
    std::string out;
    out.reserve(size);
    out += "{\"groups\":";
    out += groups.dump();
    out += ",\"guides\":[";
    for (std::size_t i = 0; i < guides.size(); ++i) {
        if (i) out += ',';
        out += guides[i];
    }
    out += ']';
    if (!lengthKeys_.empty()) out += ",\"lengthKeys\":" + lengthKeys_.toJson();
    if (!rootSubdivisions_.empty()) out += ",\"rootSubdivisions\":" + rootSubdivisionsJson(rootSubdivisions_).dump();
    if (boundTopology_ != 0) out += ",\"scalpTopology\":" + json(boundTopology_).dump();
    if (!tubeShapes_.empty()) {
        // The shape library: each shape's name, its control points (u, v, u, v, ...) and smooth.
        json shapes = json::array();
        for (const auto& [name, shape] : tubeShapes_) {
            json points = json::array();
            for (const SectionPoint& p : shape->points) {
                points.push_back(p.u);
                points.push_back(p.v);
            }
            json entry = {{"name", name}, {"points", std::move(points)}, {"smooth", shape->smooth}};
            if (shape->origin) entry["origin"] = true;  // (its origin kept: a cut's cell)
            shapes.push_back(std::move(entry));
        }
        out += ",\"tubeShapes\":" + shapes.dump();
    }
    out += ",\"version\":" + json(currentSchemaVersion(DocumentKind::GuideData)).dump() + "}";
    return out;
}

GuideHierarchy GuideHierarchy::fromJson(const std::string& text) {
    GuideHierarchy h;
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) return h;
    try {
        // The guides parsed side by side, each from its own bytes, the rest of the document
        // with an empty guides array; anything else (not shaped so, a guide or the rest that does
        // not parse) is parsed whole, which gives the same hierarchy or the same error.
        std::vector<std::pair<std::size_t, std::size_t>> elements;
        std::size_t arrayBegin = 0, arrayEnd = 0;
        json root;
        std::vector<HierarchyGuide> guides;
        std::vector<std::string> missing;  // per guide: the library shape it lacks
        // The shape library, before the guides that take its shapes.
        auto readLibrary = [&h](const json& r) {
            h.tubeShapes_.clear();
            if (!r.is_object() || !r.contains("tubeShapes")) return;
            for (const json& s : r.at("tubeShapes")) {
                const std::string name = s.at("name").get<std::string>();
                const std::vector<float> flat = s.at("points").get<std::vector<float>>();
                std::vector<SectionPoint> points(flat.size() / 2);
                for (std::size_t i = 0; i < points.size(); ++i) points[i] = {flat[2 * i], flat[2 * i + 1]};
                try {
                    h.tubeShapes_[name] = makeCustomTubeShape(name, points, s.value("smooth", true), s.value("origin", false));
                } catch (const std::invalid_argument& e) {
                    h.loadWarnings_.push_back(std::string("tube shape library: ") + e.what() + " (left out)");
                }
            }
        };
        bool split = findGuideElements(text, elements, arrayBegin, arrayEnd);
        if (split) {
            try {
                root = json::parse(text.substr(0, arrayBegin) + "[]" + text.substr(arrayEnd));
                // Another key that reads "guides" (escaped) with guides of its own: parsed whole.
                const auto other = root.is_object() ? root.find("guides") : root.end();
                if (other == root.end() || !other->is_array() || !other->empty()) throw std::runtime_error("not split");
                readLibrary(root);
                guides.resize(elements.size());
                missing.assign(elements.size(), std::string());
                parallelFor(0, elements.size(), [&](std::size_t i) {
                    const auto& [begin, end] = elements[i];
                    guides[i] = guideFromJson(json::parse(text.begin() + static_cast<std::ptrdiff_t>(begin),
                                                          text.begin() + static_cast<std::ptrdiff_t>(end)),
                                              h.tubeShapes_, &missing[i]);
                }, 4);
            } catch (const std::exception&) {
                split = false;
                h.loadWarnings_.clear();
            }
        }
        if (!split) {
            root = json::parse(text);
            guides.clear();
            missing.clear();
            readLibrary(root);
        }
        if (root.is_object() && root.empty()) return h;
        detail::checkVersion(DocumentKind::GuideData, root);  // refuses guide data from a newer GroomLab
        h.boundTopology_ = root.value("scalpTopology", std::uint64_t{0});
        if (root.contains("lengthKeys")) {
            try {
                h.lengthKeys_ = LengthKeySet::fromJson(root.at("lengthKeys").dump());
            } catch (const std::invalid_argument& e) {
                h.loadWarnings_.push_back(std::string(e.what()) + " (left out)");
            }
        }
        if (root.contains("rootSubdivisions")) {
            try {
                h.rootSubdivisions_ = rootSubdivisionsFromJson(root.at("rootSubdivisions"));
            } catch (const std::exception& e) {
                h.loadWarnings_.push_back(std::string("root subdivisions: ") + e.what() + " (left out)");
            }
        }

        for (const json& g : root.value("groups", json::array())) {
            GuideGroup group{g.at("id").get<GroupId>(), g.at("name").get<std::string>(), g.value("parent", kNoGroup)};
            group.segments = std::clamp(g.value("segments", 0), 0, 256);
            const float segmentLength = g.value("segmentLength", 0.0f);
            group.segmentLength = std::isfinite(segmentLength) && segmentLength > 0.0f ? segmentLength : 0.0f;
            h.nextGroupId_ = std::max(h.nextGroupId_, group.id + 1);
            h.groups_.push_back(std::move(group));
        }
        if (split) {
            h.guides_ = std::move(guides);
        } else {
            for (const json& j : root.value("guides", json::array())) {
                missing.emplace_back();
                h.guides_.push_back(guideFromJson(j, h.tubeShapes_, &missing.back()));
            }
        }
        // Guides whose library shape is missing load round: said once per shape.
        std::map<std::string, std::size_t> lacking;
        for (const std::string& name : missing) {
            if (!name.empty()) ++lacking[name];
        }
        for (const auto& [name, count] : lacking) {
            h.loadWarnings_.push_back("tube shape '" + name + "' is not in the groom's shape library: " + std::to_string(count) +
                                      (count == 1 ? " guide" : " guides") + " taking it loaded round");
        }
        h.rebuildIndex();
        for (const HierarchyGuide& g : h.guides_) {
            if (g.id < (GuideId{1} << 32)) h.nextGuideId_ = std::max(h.nextGuideId_, g.id + 1);
        }
    } catch (const json::exception& e) {
        throw std::runtime_error(std::string("invalid guide data: ") + e.what());
    }
    h.evaluate(nullptr);  // followers get their points back from offsets
    return h;
}

TubeTargets tubeTargetsOf(const GuideHierarchy& h, const std::vector<GuideId>& selection, const std::string& freeze) {
    TubeTargets out;
    for (const GuideId id : selection) {
        if (h.guide(id) && std::find(out.guides.begin(), out.guides.end(), id) == out.guides.end()) out.guides.push_back(id);
    }
    if (!out.guides.empty()) {
        out.source = "selection";
    } else {
        auto frozen = [&](const HierarchyGuide& g) {
            float value = 0.0f;
            return h.effectiveAttribute(g, freeze, &value) && value >= 0.5f;
        };
        bool any = false;
        for (const HierarchyGuide& g : h.guides()) any = any || frozen(g);
        if (any) {
            for (const HierarchyGuide& g : h.guides()) {
                if (frozen(g)) continue;
                const HierarchyGuide* parent = g.isChild() ? h.guide(g.parent) : nullptr;
                if (!parent || frozen(*parent)) out.guides.push_back(g.id);
            }
        }
        // A groom of one guide: that one (soloing it freezes nothing, so it shows as no solo).
        if (out.guides.empty() && h.guides().size() == 1) out.guides.push_back(h.guides().front().id);
        if (!out.guides.empty()) out.source = "solo";
    }
    auto note = [](std::vector<std::string>& into, const std::string& name) {
        if (std::find(into.begin(), into.end(), name) == into.end()) into.push_back(name);
    };
    // (The guides split into a level below: a split tube's parent.)
    std::set<GuideId> split;
    for (const HierarchyGuide& g : h.guides()) {
        if (g.isChild() && isRootTube(g.tube, 0)) split.insert(g.parent);
    }
    for (const GuideId id : out.guides) {
        const HierarchyGuide& g = *h.guide(id);
        const TubeProfile& tube = g.tube;
        note(out.shapes, tube.shapeName());
        note(out.midShapes, tube.midShape ? tube.midShape->name() : std::string());
        note(out.tipShapes, tube.tipShape ? tube.tipShape->name() : std::string());
        if (isRootTube(tube, 0)) ++out.rootTubes;
        if ((g.isChild() && isRootTube(tube, 0)) || split.count(id)) ++out.splitTubes;
    }
    for (const HierarchyGuide& g : h.guides()) {
        std::vector<std::string> own;
        if (!isOwnedTubeShape(g.tube.shapeName())) note(own, g.tube.shapeName());
        if (g.tube.midShape) note(own, g.tube.midShape->name());
        if (g.tube.tipShape) note(own, g.tube.tipShape->name());
        for (const std::string& name : own) {
            auto it = std::find_if(out.inUse.begin(), out.inUse.end(), [&](const auto& e) { return e.first == name; });
            if (it == out.inUse.end()) {
                out.inUse.emplace_back(name, 1);
            } else {
                ++it->second;
            }
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Regrouping

namespace {
constexpr const char* kGuidesClipboard = "groomlab.guides";
}  // namespace

std::vector<GroupId> GuideHierarchy::groupsBeside(const std::vector<GuideId>& ids) const {
    std::vector<GroupId> out;
    GroupId parent = kNoGroup;
    bool first = true;
    for (const GuideId id : ids) {
        const HierarchyGuide* g = guide(id);
        const GuideGroup* grp = g ? group(g->group) : nullptr;
        if (!grp) return {};
        if (!first && grp->parent != parent) return {};  // (different levels or parents)
        parent = grp->parent;
        first = false;
    }
    if (first) return {};
    for (const GuideGroup& grp : groups_) {
        if (grp.parent == parent) out.push_back(grp.id);
    }
    return out;
}

namespace {
// The selection's guides whose ancestors are not in it (the others go with them).
std::vector<GuideId> topGuides(const GuideHierarchy& h, const std::vector<GuideId>& ids) {
    const std::set<GuideId> chosen(ids.begin(), ids.end());
    std::vector<GuideId> tops;
    std::set<GuideId> seen;
    for (const GuideId id : ids) {
        if (!seen.insert(id).second) continue;
        bool under = false;
        for (const HierarchyGuide* g = h.guide(id); g && g->parent != kNoGuide && !under; g = h.guide(g->parent)) {
            under = chosen.count(g->parent) > 0;
        }
        if (!under) tops.push_back(id);
    }
    return tops;
}
}  // namespace

// A group's child groups in the hierarchy's order.
static std::vector<GroupId> childGroupsOf(const std::vector<GuideGroup>& groups, GroupId parent) {
    std::vector<GroupId> out;
    for (const GuideGroup& g : groups) {
        if (g.parent == parent) out.push_back(g.id);
    }
    return out;
}

void GuideHierarchy::moveGuidesToGroup(const std::vector<GuideId>& ids, GroupId target) {
    const GuideGroup* to = group(target);
    if (!to) throw std::invalid_argument("Move to Group: no such group");
    const std::vector<GroupId> beside = groupsBeside(ids);
    if (ids.empty()) return;
    if (std::find(beside.begin(), beside.end(), target) == beside.end()) {
        throw std::invalid_argument("Move to Group: '" + to->name +
                                    "' is not beside the guides' group (a group at their level, under the same parent group)");
    }
    invalidateHash();
    // A guide into `into`, its children into into's child group at their group's place among
    // the child groups of the one they leave (made where it has none there).
    std::function<void(GuideId, GroupId)> place = [&](GuideId id, GroupId into) {
        HierarchyGuide* g = mutableGuide(id);
        const GroupId was = g->group;
        if (was == into) return;
        g->group = into;
        const std::vector<GroupId> fromKids = childGroupsOf(groups_, was);
        for (const GuideId child : childrenOf(id)) {
            const GroupId childGroup = guide(child)->group;
            const auto at = static_cast<std::size_t>(std::find(fromKids.begin(), fromKids.end(), childGroup) - fromKids.begin());
            std::vector<GroupId> toKids = childGroupsOf(groups_, into);
            while (toKids.size() <= at) {
                const std::string base = group(into)->name + "_children";
                const GroupId made = addGroup(freeGroupName(base), into);
                if (const GuideGroup* left = group(childGroup)) setGroupSegments(made, left->segments);
                toKids.push_back(made);
            }
            place(child, toKids[at]);
        }
    };
    for (const GuideId id : topGuides(*this, ids)) place(id, target);
}

GroupId GuideHierarchy::newGroupFromGuides(const std::vector<GuideId>& ids, const std::string& base) {
    const std::vector<GroupId> beside = groupsBeside(ids);
    if (beside.empty()) throw std::invalid_argument("New Group from Selection: select guides of one level");
    const GuideGroup* from = group(guide(ids.front())->group);
    const GroupId parent = from->parent;
    const int segments = from->segments;
    const GroupId made = addGroup(freeGroupName(base.empty() ? std::string("group") : base), parent);
    setGroupSegments(made, segments);
    moveGuidesToGroup(ids, made);
    return made;
}

std::string GuideHierarchy::copyGuidesJson(const std::vector<GuideId>& ids) const {
    const std::vector<GuideId> tops = topGuides(*this, ids);
    if (tops.empty()) return {};
    std::function<json(const HierarchyGuide&)> node = [&](const HierarchyGuide& g) {
        json j = guideToJson(g);
        j["world"] = vecsToJson(g.points);
        const GuideGroup* grp = group(g.group);
        if (grp && grp->parent != kNoGroup) {
            // Its group's place among its parent group's child groups (where a paste puts it).
            const std::vector<GroupId> siblings = childGroupsOf(groups_, grp->parent);
            j["groupIndex"] = std::find(siblings.begin(), siblings.end(), g.group) - siblings.begin();
        }
        json kids = json::array();
        for (const GuideId child : childrenOf(g.id)) {
            if (const HierarchyGuide* c = guide(child)) kids.push_back(node(*c));
        }
        if (!kids.empty()) j["children"] = std::move(kids);
        return j;
    };
    json guides = json::array();
    int level = -1;
    for (const GuideId id : tops) {
        const HierarchyGuide* g = guide(id);
        if (!g) continue;
        const int depth = groupDepth(g->group);
        if (level >= 0 && depth != level) throw std::invalid_argument("Copy Guides: select guides of one level");
        level = depth;
        guides.push_back(node(*g));
    }
    return json{{"format", kGuidesClipboard}, {"version", 1}, {"level", level}, {"guides", std::move(guides)}}.dump();
}

std::vector<GuideId> GuideHierarchy::pasteGuidesJson(const std::string& text, GroupId target) {
    json doc;
    try {
        doc = json::parse(text);
    } catch (const std::exception&) {
        throw std::invalid_argument("Paste Guides: the clipboard holds no copied guides");
    }
    if (!doc.is_object() || doc.value("format", std::string()) != kGuidesClipboard || !doc.contains("guides")) {
        throw std::invalid_argument("Paste Guides: the clipboard holds no copied guides");
    }
    const GuideGroup* to = group(target);
    if (!to) throw std::invalid_argument("Paste Guides: no such group");
    const int level = doc.value("level", 0);
    if (groupDepth(target) != level) {
        throw std::invalid_argument("Paste Guides: the guides were copied from level " + std::to_string(level) + "; '" + to->name +
                                    "' is at level " + std::to_string(groupDepth(target)));
    }
    std::vector<GuideId> made;
    std::function<void(const json&, GroupId, GuideId)> add = [&](const json& j, GroupId into, GuideId parentCopy) {
        if (!j.contains("world")) return;
        std::vector<Vec3f> points = vecsFromJson(j.at("world"));
        if (points.size() < 2) return;
        HierarchyGuide src;
        try {
            json own = j;
            own["id"] = 0;
            own["group"] = into;
            src = guideFromJson(own, tubeShapes_, nullptr);
        } catch (const std::exception&) {
            return;  // (not a guide)
        }
        const GuideGroup* grp = group(into);
        GuideId copy = kNoGuide;
        if (grp->parent == kNoGroup) {
            copy = addGuide(into, points, src.tube);
        } else {
            GuideId parent = parentCopy;
            if (parent == kNoGuide) {
                // Its own parent where it is in the target's parent group (a duplicate beside its
                // source), else the guide there whose root is nearest.
                const GuideId own = j.value("parent", kNoGuide);
                const HierarchyGuide* p = guide(own);
                if (p && p->group == grp->parent) {
                    parent = own;
                } else {
                    float best = std::numeric_limits<float>::max();
                    for (const HierarchyGuide& g : guides_) {
                        if (g.group != grp->parent || g.points.empty()) continue;
                        const Vec3f gap = g.points.front() - points.front();
                        const float d = gap.dot(gap);
                        if (d < best) {
                            best = d;
                            parent = g.id;
                        }
                    }
                }
                if (parent == kNoGuide) throw std::invalid_argument("Paste Guides: '" + grp->name + "''s parent group has no guides to follow");
            }
            copy = addChildGuide(into, parent, points, src.tube);
        }
        HierarchyGuide* c = mutableGuide(copy);
        c->attributes = src.attributes;
        c->pointAttributes = src.pointAttributes;
        c->frameUp = src.frameUp;
        c->anchored = false;
        c->ownSegments = src.ownSegments;
        c->braid = src.braid;
        fitLayers(*c);
        if (src.locked) lock(copy);
        made.push_back(copy);
        if (j.contains("children") && j.at("children").is_array()) {
            for (const json& kid : j.at("children")) {
                const auto at = static_cast<std::size_t>(std::max(0, kid.value("groupIndex", 0)));
                std::vector<GroupId> toKids = childGroupsOf(groups_, into);
                while (toKids.size() <= at) {
                    toKids.push_back(addGroup(freeGroupName(group(into)->name + "_children"), into));
                }
                add(kid, toKids[at], copy);
            }
        }
    };
    invalidateHash();
    for (const json& j : doc.at("guides")) add(j, target, kNoGuide);
    return made;
}

std::vector<GuideId> GuideHierarchy::duplicateGuidesToGroup(const std::vector<GuideId>& ids, GroupId target) {
    const std::vector<GroupId> beside = groupsBeside(ids);
    if (std::find(beside.begin(), beside.end(), target) == beside.end()) {
        const GuideGroup* to = group(target);
        throw std::invalid_argument("Duplicate to Group: '" + (to ? to->name : std::string("?")) +
                                    "' is not beside the guides' group (a group at their level, under the same parent group)");
    }
    return pasteGuidesJson(copyGuidesJson(ids), target);
}

bool guideHidden(const GuideHierarchy& h, const HierarchyGuide& g) {
    if (!h.hasAttributes()) return false;
    float v = 0.0f;
    return h.effectiveAttribute(g, kHiddenLayer, &v) && v >= 0.5f;
}

bool anyGuideHidden(const GuideHierarchy& h) {
    if (!h.hasAttributes()) return false;
    for (const HierarchyGuide& g : h.guides()) {
        if (guideHidden(h, g)) return true;
    }
    return false;
}

}  // namespace groomlab
