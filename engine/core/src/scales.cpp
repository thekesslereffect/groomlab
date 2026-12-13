// SPDX-License-Identifier: Apache-2.0
#include "groomlab/portable_math.h"
#include "groomlab/scales.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <queue>
#include <set>

#include <nlohmann/json.hpp>

#include "groomlab/curve.h"
#include "groomlab/distance_field.h"
#include "groomlab/export_view.h"
#include "groomlab/frames.h"
#include "groomlab/hair_color.h"
#include "groomlab/parallel.h"
#include "groomlab/plate_uvs.h"
#include "groomlab/random.h"
#include "groomlab/scalp_mesh.h"
#include "groomlab/strand_set.h"
#include "groomlab/voronoi_scales.h"

namespace groomlab {

std::vector<std::uint32_t> ScaleMesh::triangleOwners() const {
    const std::size_t faces = triangleCount();
    std::vector<std::uint32_t> owner(faces, 0);
    for (std::size_t k = 0; k < scales.size(); ++k) {
        const Scale& sc = scales[k];
        for (std::uint32_t f = sc.firstTriangle; f < sc.firstTriangle + sc.triangleCount && f < faces; ++f) owner[f] = static_cast<std::uint32_t>(k);
    }
    return owner;
}

namespace {

constexpr float kPi = 3.14159265f;

// ---- Built-in plates ----

// Half the plate's width at t along it (0 base, 1 tip): from the base's width up to the widest,
// then down to the tip, pointed (a cosine, straight into the tip) or rounded (a quarter circle).
float halfWidthAt(const ScalePlateShape& shape, float t) {
    const float half = 0.5f * shape.width;
    const float widest = std::clamp(shape.widest, 0.05f, 0.95f);
    if (t <= widest) return half * (shape.base + (1.0f - shape.base) * pm::sin(0.5f * kPi * t / widest));
    const float u = std::min((t - widest) / (1.0f - widest), 1.0f);
    const float pointed = pm::cos(0.5f * kPi * u), rounded = std::sqrt(std::max(0.0f, 1.0f - u * u));
    return std::max(half * (rounded + (pointed - rounded) * std::clamp(shape.tip, 0.0f, 1.0f)), 0.01f * half);
}

}  // namespace

InstancePrototype scalePlate(const ScalePlateShape& shape) {
    // All quads, one closed piece (for subdivision), the top and the underside alike: loops of the
    // same N vertices, each the outline scaled toward a point on the axis (from the rim's middle, a
    // crease loop at the edge, a support loop holding it when subdivided, an inner loop), the inner
    // ones filled with a columns x rows grid of quads (a Coons patch of their four sides). Each loop's
    // sides match the grid's: the base `columns` segments (its middle vertex on the axis), each long
    // side `rows`, the tip end `columns` (its middle vertex the tip).
    const int columns = std::max(2, shape.columns + (shape.columns & 1));  // even: a column of vertices on the axis
    const int rows = std::max(shape.rows, 2);
    const int half = columns / 2;
    const int n = 2 * (columns + rows);
    InstancePrototype out;
    out.found = true;
    const float rimHeight = shape.height * std::clamp(shape.rim, 0.0f, 1.0f);
    const float widthUv = std::max(shape.width, 1e-6f);
    auto add = [&](const Vec3f& p) {
        out.points.push_back(p);
        out.uvs.push_back({0.5f + p.x / widthUv, p.y});
        return static_cast<std::uint32_t>(out.points.size() - 1);
    };
    // Two triangles a quad, one after the other (a, b, c) (a, c, d): ToMesh and the exports read
    // them back as the quad (strand_geometry quadOf).
    auto quad = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
        out.triangles.insert(out.triangles.end(), {a, b, c, a, c, d});
    };

    // The outline, counterclockwise seen from +Z from the base's middle (index 0) to the tip
    // (n / 2) and back: the right half's n / 2 segments evenly by arc length along the base to its
    // corner and up the side (even edges: even quads, a smooth subdivision); the left its mirror.
    std::vector<Vec3f> outline(static_cast<std::size_t>(n));
    {
        std::vector<Vec3f> path{{0.0f, 0.0f, 0.0f}};
        constexpr int kDense = 256;
        for (int k = 0; k <= kDense; ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(kDense);
            path.push_back({halfWidthAt(shape, t), t, 0.0f});
        }
        path.push_back({0.0f, 1.0f, 0.0f});  // the tip on the axis (a rounded tip ends a hair off it)
        std::vector<float> along(path.size(), 0.0f);
        for (std::size_t k = 1; k < path.size(); ++k) along[k] = along[k - 1] + (path[k] - path[k - 1]).length();
        for (int k = 0; k <= n / 2; ++k) {
            const float target = along.back() * static_cast<float>(k) / static_cast<float>(n / 2);
            const std::size_t i = static_cast<std::size_t>(std::upper_bound(along.begin(), along.end(), target) - along.begin());
            const std::size_t j = std::clamp<std::size_t>(i, 1, path.size() - 1);
            const float span = along[j] - along[j - 1];
            const float f = span > 0.0f ? std::clamp((target - along[j - 1]) / span, 0.0f, 1.0f) : 0.0f;
            outline[static_cast<std::size_t>(k)] = path[j - 1] + (path[j] - path[j - 1]) * f;
        }
        outline[0] = {0.0f, 0.0f, 0.0f};
        outline[static_cast<std::size_t>(n / 2)] = {0.0f, 1.0f, 0.0f};
        for (int k = 1; k < n / 2; ++k) {
            const Vec3f& m = outline[static_cast<std::size_t>(k)];
            outline[static_cast<std::size_t>(n - k)] = {-m.x, m.y, 0.0f};
        }
    }

    // The loops: the outline scaled by `scale` toward (0, kCenter) on the axis, at a height.
    constexpr float kCenter = 0.45f;
    auto loopAt = [&](float scale, const std::function<float(const Vec3f&)>& height) {
        std::vector<std::uint32_t> loop(static_cast<std::size_t>(n));
        for (int k = 0; k < n; ++k) {
            const Vec3f& o = outline[static_cast<std::size_t>(k)];
            Vec3f q{o.x * scale, kCenter + (o.y - kCenter) * scale, 0.0f};
            q.z = height(q);
            loop[static_cast<std::size_t>(k)] = add(q);
        }
        return loop;
    };
    // The top's height: the rim, domed toward the axis and the middle of the length, a keel down it.
    auto top = [&](const Vec3f& q) {
        const float t = std::clamp(q.y, 0.0f, 1.0f);
        const float w = std::max(halfWidthAt(shape, t), 1e-6f);
        const float s = std::clamp(q.x / w, -1.0f, 1.0f);
        const float bump = pm::pow(4.0f * t * (1.0f - t), 0.6f);
        const float keel = shape.keel * std::max(0.0f, 1.0f - 2.5f * std::abs(s)) * std::sqrt(4.0f * t * (1.0f - t));
        return rimHeight + (shape.height - rimHeight) * (1.0f - s * s) * bump + keel;
    };
    auto flat = [](const Vec3f&) { return 0.0f; };
    auto rim = [&](const Vec3f&) { return rimHeight; };
    auto middle = [&](const Vec3f&) { return 0.5f * rimHeight; };
    // The top and the underside the same: from the loop round the rim's middle (the full outline),
    // a crease loop at the rim's edge, a support loop holding it, the inner loop the grid fills.
    const std::vector<std::uint32_t> edge = loopAt(1.0f, middle);
    const std::vector<std::uint32_t> topCrease = loopAt(0.985f, rim);
    const std::vector<std::uint32_t> topSupport = loopAt(0.9f, top);
    const std::vector<std::uint32_t> topInner = loopAt(0.62f, top);
    const std::vector<std::uint32_t> underCrease = loopAt(0.985f, flat);
    const std::vector<std::uint32_t> underSupport = loopAt(0.9f, flat);
    const std::vector<std::uint32_t> underInner = loopAt(0.62f, flat);
    auto band = [&](const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b, bool up) {
        // a the loop nearer the rim's middle, b the next one in: the quads face up (the top, the
        // rim's upper half) or down (the underside, its lower half); both loops counterclockwise
        // from +Z.
        for (int k = 0; k < n; ++k) {
            const std::size_t i = static_cast<std::size_t>(k), j = static_cast<std::size_t>((k + 1) % n);
            if (up) quad(a[i], a[j], b[j], b[i]);
            else quad(a[i], b[i], b[j], a[j]);
        }
    };
    band(edge, topCrease, true);
    band(topCrease, topSupport, true);
    band(topSupport, topInner, true);
    band(edge, underCrease, false);
    band(underCrease, underSupport, false);
    band(underSupport, underInner, false);
    // A loop's grid: corner (c, r) for c 0..columns (left to right), r 0..rows (base to tip), its
    // edge the loop's vertices, the inside a Coons patch of them.
    auto fill = [&](const std::vector<std::uint32_t>& loop, bool up, const std::function<float(const Vec3f&)>& height) {
        auto edgeAt = [&](int c, int r) -> int {  // the loop index of an edge corner, or -1 inside
            if (r == 0) return (c - half + n) % n;
            if (c == columns) return half + r;
            if (r == rows) return half + rows + (columns - c);
            if (c == 0) return (n - half - r + n) % n;
            return -1;
        };
        std::vector<std::uint32_t> grid(static_cast<std::size_t>((columns + 1) * (rows + 1)));
        auto at = [&](int c, int r) -> std::uint32_t& { return grid[static_cast<std::size_t>(r * (columns + 1) + c)]; };
        auto pos = [&](int c, int r) { return out.points[loop[static_cast<std::size_t>(edgeAt(c, r))]]; };
        for (int r = 0; r <= rows; ++r) {
            for (int c = 0; c <= columns; ++c) {
                const int e = edgeAt(c, r);
                if (e >= 0) {
                    at(c, r) = loop[static_cast<std::size_t>(e)];
                    continue;
                }
                const float u = static_cast<float>(c) / static_cast<float>(columns), v = static_cast<float>(r) / static_cast<float>(rows);
                const Vec3f q = pos(c, 0) * (1.0f - v) + pos(c, rows) * v + pos(0, r) * (1.0f - u) + pos(columns, r) * u -
                                (pos(0, 0) * ((1.0f - u) * (1.0f - v)) + pos(columns, 0) * (u * (1.0f - v)) +
                                 pos(0, rows) * ((1.0f - u) * v) + pos(columns, rows) * (u * v));
                at(c, r) = add({q.x, q.y, height(q)});
            }
        }
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < columns; ++c) {
                if (up) quad(at(c, r), at(c + 1, r), at(c + 1, r + 1), at(c, r + 1));
                else quad(at(c, r), at(c, r + 1), at(c + 1, r + 1), at(c + 1, r));
            }
        }
    };
    fill(topInner, true, top);
    fill(underInner, false, flat);

    // Smooth normals over the whole closed piece (the crease and support loops keep the edges).
    out.normals.assign(out.points.size(), Vec3f{});
    for (std::size_t k = 0; k + 2 < out.triangles.size(); k += 3) {
        const Vec3f& a = out.points[out.triangles[k]];
        const Vec3f face = (out.points[out.triangles[k + 1]] - a).cross(out.points[out.triangles[k + 2]] - a);
        for (int c = 0; c < 3; ++c) out.normals[out.triangles[k + static_cast<std::size_t>(c)]] += face;
    }
    for (Vec3f& v : out.normals) v = v.length() > 1e-20f ? v.normalized() : Vec3f{0, 0, 1};
    std::uint64_t signature = hash64(0x5CA1E);
    for (const Vec3f& p : out.points) signature = hashFloat(hashFloat(hashFloat(signature, p.x), p.y), p.z);
    out.signature = signature ? signature : 1;
    return out;
}

namespace {

// A ring turned about +Y from a closed profile (radius, height) going round counterclockwise as
// seen with +Y up and the radius to the right (outward normals): all quads, one closed piece,
// `segments` round. U goes round, V along the profile.
InstancePrototype lathe(const std::vector<std::array<float, 2>>& profile, int segments) {
    InstancePrototype out;
    out.found = true;
    const int m = static_cast<int>(profile.size());
    for (int k = 0; k < segments; ++k) {
        const float a = 6.2831853f * static_cast<float>(k) / static_cast<float>(segments);
        for (int j = 0; j < m; ++j) {
            const auto& q = profile[static_cast<std::size_t>(j)];
            out.points.push_back({q[0] * pm::cos(a), q[1], -q[0] * pm::sin(a)});
            out.uvs.push_back({static_cast<float>(k) / static_cast<float>(segments), static_cast<float>(j) / static_cast<float>(m)});
        }
    }
    auto at = [&](int k, int j) { return static_cast<std::uint32_t>(((k % segments) * m) + (j % m)); };
    for (int k = 0; k < segments; ++k) {
        for (int j = 0; j < m; ++j) {
            const std::uint32_t a = at(k, j), b = at(k + 1, j), c = at(k + 1, j + 1), d = at(k, j + 1);
            out.triangles.insert(out.triangles.end(), {a, b, c, a, c, d});
        }
    }
    out.normals.assign(out.points.size(), Vec3f{});
    for (std::size_t k = 0; k + 2 < out.triangles.size(); k += 3) {
        const Vec3f& a = out.points[out.triangles[k]];
        const Vec3f face = (out.points[out.triangles[k + 1]] - a).cross(out.points[out.triangles[k + 2]] - a);
        for (int c = 0; c < 3; ++c) out.normals[out.triangles[k + static_cast<std::size_t>(c)]] += face;
    }
    for (Vec3f& v : out.normals) v = v.length() > 1e-20f ? v.normalized() : Vec3f{0, 1, 0};
    std::uint64_t signature = hash64(0xB3AD5);
    for (const Vec3f& p : out.points) signature = hashFloat(hashFloat(hashFloat(signature, p.x), p.y), p.z);
    out.signature = signature ? signature : 1;
    return out;
}

// The braid accessories, each round a bore of radius 0.5 (a tie as wide as its braid: the Braid
// node's ties, the Instance node's fitWidth) from +Y 0 to 1: a barrel bead, a metal cuff with
// lipped ends, an elastic hair tie (a thin band round the middle).
InstancePrototype bead() {
    std::vector<std::array<float, 2>> p;
    const int n = 10;
    for (int i = 0; i <= n; ++i) {  // the barrel, bottom to top
        const float y = 0.04f + 0.92f * static_cast<float>(i) / static_cast<float>(n);
        p.push_back({0.56f + 0.1f * pm::sin(3.14159265f * y), y});
    }
    p.push_back({0.54f, 0.995f});
    p.push_back({0.51f, 1.0f});
    p.push_back({0.5f, 0.97f});  // the bore, top to bottom
    p.push_back({0.5f, 0.03f});
    p.push_back({0.51f, 0.0f});
    p.push_back({0.54f, 0.005f});
    return lathe(p, 24);
}

InstancePrototype cuff() {
    return lathe({{0.56f, 0.0f}, {0.58f, 0.04f}, {0.54f, 0.1f}, {0.54f, 0.9f}, {0.58f, 0.96f}, {0.56f, 1.0f},
                  {0.5f, 1.0f}, {0.5f, 0.0f}},
                 28);
}

InstancePrototype hairTie() {
    std::vector<std::array<float, 2>> p;
    for (int i = 0; i < 10; ++i) {  // a round band, tube 0.07 thick, at the middle
        const float a = 6.2831853f * static_cast<float>(i) / 10.0f;
        p.push_back({0.55f + 0.05f * pm::cos(a), 0.5f + 0.3f * pm::sin(a)});
    }
    return lathe(p, 24);
}

struct Builtin {
    const char* name;
    ScalePlateShape shape;
};

ScalePlateShape roundShape() {
    ScalePlateShape s;
    s.base = 0.6f;
    s.widest = 0.45f;
    s.tip = 0.0f;
    s.keel = 0.0f;
    return s;
}

ScalePlateShape shieldShape() {
    ScalePlateShape s;
    s.base = 0.85f;
    s.widest = 0.5f;
    s.tip = 0.3f;
    s.height = 0.07f;
    s.rim = 0.5f;
    s.keel = 0.0f;
    return s;
}

const std::map<std::string, InstancePrototype>& builtins() {
    static const std::map<std::string, InstancePrototype> made = [] {
        std::map<std::string, InstancePrototype> m;
        m["groomlab:scale"] = scalePlate(ScalePlateShape{});
        m["groomlab:scaleRound"] = scalePlate(roundShape());
        m["groomlab:scaleShield"] = scalePlate(shieldShape());
        m["groomlab:bead"] = bead();
        m["groomlab:cuff"] = cuff();
        m["groomlab:hairTie"] = hairTie();
        return m;
    }();
    return made;
}

}  // namespace

const InstancePrototype* builtinPrototype(const std::string& name) {
    if (name.rfind("groomlab:", 0) != 0) return nullptr;
    const auto& all = builtins();
    auto it = all.find(name);
    return it == all.end() ? nullptr : &it->second;
}

std::vector<std::string> builtinPrototypeNames() { return {"groomlab:scale", "groomlab:scaleRound", "groomlab:scaleShield"}; }

std::vector<std::string> graphMeshPrototypes(const std::string& graphJson) {
    std::set<std::string> names;
    nlohmann::json root;
    try {
        root = nlohmann::json::parse(graphJson.empty() ? std::string("{}") : graphJson);
    } catch (const nlohmann::json::exception&) {
        return {};
    }
    // Every object of type Instance, however deep (a compound keeps its graph inside its node).
    std::function<void(const nlohmann::json&)> walk = [&](const nlohmann::json& j) {
        if (j.is_object()) {
            const auto type = j.find("type");
            const auto params = j.find("params");
            if (type != j.end() && type->is_string() && (type->get<std::string>() == "Instance" || type->get<std::string>() == "Scales") && params != j.end() &&
                params->is_object()) {
                const auto prototype = params->find("prototype");
                if (prototype != params->end() && prototype->is_string()) {
                    for (const std::string& name : instancePrototypeNames(prototype->get<std::string>())) {
                        if (!name.empty() && !builtinPrototype(name)) names.insert(name);
                    }
                }
            }
            for (const auto& item : j) walk(item);
        } else if (j.is_array()) {
            for (const auto& item : j) walk(item);
        }
    };
    walk(root);
    return {names.begin(), names.end()};
}

std::vector<std::string> missingInstancePrototypes(const std::string& prototypeParam,
                                                   const std::function<bool(const std::string&)>& has) {
    std::vector<std::string> missing;
    for (const std::string& name : instancePrototypeNames(prototypeParam)) {
        if (name.empty() || builtinPrototype(name) || (has && has(name))) continue;
        if (std::find(missing.begin(), missing.end(), name) == missing.end()) missing.push_back(name);
    }
    return missing;
}

void ScaleMesh::Scale::matrix(float out[16]) const {
    InstanceSet::Placed p;
    p.x = x;
    p.y = y;
    p.z = z;
    p.origin = origin;
    p.matrix(out);
}

// ---- The scales' mesh ----

namespace {

// What the bend needs of a prototype, worked out once per build.
struct Proto {
    const InstancePrototype* mesh = nullptr;
    // Its base: the lowest +Y (its root) and the lowest +Z (its underside), the point on the skin
    // at a scale's root. A scene's mesh modelled about the origin (half of it behind its root,
    // half under the skin) lies as one modelled from it: tipped up by lift, its back half no
    // longer turned into the skin and crushed flat onto it.
    Vec3f base;
    float minY = 0.0f, length = 1.0f, height = 0.1f;
    std::uint64_t signature = 0;
    bool host = false;  // a host's mesh (not a built-in plate)
};

// A prototype's point (or normal) in the roles a deformed instance gives its axes: the long axis
// (deformAxis) along the strand as +Y, the next two cyclically as +Z and +X (a turn, not a mirror:
// axis y keeps x, y, z as they are).
Vec3f deformRoles(const Vec3f& v, std::uint8_t axis) {
    switch (axis) {
        case 0: return {v.z, v.x, v.y};  // x along: y up, z across
        case 2: return {v.y, v.z, v.x};  // z along: x up, y across
        default: return v;
    }
}

Proto protoOf(const InstancePrototype* mesh) {
    Proto p;
    p.mesh = mesh;
    if (!mesh || mesh->points.empty() || mesh->triangles.empty()) {
        p.mesh = nullptr;
        return p;
    }
    float lo = mesh->points[0].y, hi = lo, bottom = mesh->points[0].z, top = bottom;
    for (const Vec3f& q : mesh->points) {
        lo = std::min(lo, q.y);
        hi = std::max(hi, q.y);
        bottom = std::min(bottom, q.z);
        top = std::max(top, q.z);
    }
    p.base = {0.0f, lo, bottom};
    p.minY = lo;
    p.length = hi > lo ? hi - lo : 1.0f;
    p.height = top > bottom ? top - bottom : 0.1f * p.length;  // a flat prototype tiles as a thin plate would
    // The host's fingerprint (its points, or points and triangles) and the normals the bend turns.
    std::uint64_t signature = hash64(mesh->signature);
    for (const Vec3f& n : mesh->normals) signature = hashFloat(hashFloat(hashFloat(signature, n.x), n.y), n.z);
    p.signature = signature;
    return p;
}

// The rotation taking unit vector a onto unit vector b, applied to v.
Vec3f rotateOnto(const Vec3f& a, const Vec3f& b, const Vec3f& v) {
    const float c = a.dot(b);
    if (c > 1.0f - 1e-7f) return v;
    if (c < -1.0f + 1e-6f) {  // opposite (never on a skin a scale lies on): half a turn about an axis across a
        const Vec3f k = anyPerpendicular(a).normalized();
        return k * (2.0f * k.dot(v)) - v;
    }
    const Vec3f k = a.cross(b);
    return v * c + k.cross(v) + k * (k.dot(v) / (1.0f + c));
}

// The share of a plate's length (from its base) over which a scale following its strand leaves the
// skin: its base flat on the skin, past this all along the strand.
constexpr float kStrandBase = 0.25f;

// A strand as a scale following it reads it (follow strand): positions and frames by the distance
// from the root, the width axis carried along from the scale's (parallel transport: no twist).
struct StrandSpine {
    std::vector<Vec3f> points, tangents, across;
    std::vector<float> distances;  // from the root, at each point

    // `across`: the scale's +X at the root.
    StrandSpine(const Vec3f* pts, std::size_t n, const Vec3f& acrossAtRoot) {
        points.assign(pts, pts + n);
        distances.resize(n, 0.0f);
        tangents.resize(n);
        across.resize(n);
        for (std::size_t i = 1; i < n; ++i) distances[i] = distances[i - 1] + (pts[i] - pts[i - 1]).length();
        // Each point's tangent: its segments' directions together (the ends: their one segment).
        for (std::size_t i = 0; i < n; ++i) {
            const Vec3f in = i > 0 ? pts[i] - pts[i - 1] : Vec3f{};
            const Vec3f out = i + 1 < n ? pts[i + 1] - pts[i] : Vec3f{};
            const Vec3f t = (in.length() > 0.0f ? in.normalized() : in) + (out.length() > 0.0f ? out.normalized() : out);
            tangents[i] = t.length() > 1e-12f ? t.normalized() : (i > 0 ? tangents[i - 1] : Vec3f{0, 1, 0});
        }
        Vec3f x = acrossAtRoot - tangents[0] * acrossAtRoot.dot(tangents[0]);
        x = x.length() > 1e-12f ? x.normalized() : anyPerpendicular(tangents[0]).normalized();
        for (std::size_t i = 0; i < n; ++i) {
            if (i > 0) {
                x = rotateOnto(tangents[i - 1], tangents[i], x);
                x = x - tangents[i] * x.dot(tangents[i]);
                x = x.length() > 1e-12f ? x.normalized() : anyPerpendicular(tangents[i]).normalized();
            }
            across[i] = x;
        }
    }
    // At `d` from the root: the point, the tangent and the width axis (past the tip, straight on;
    // before the root, with `back`, straight back, else at the root).
    void at(float d, Vec3f* p, Vec3f* t, Vec3f* x, bool back = false) const {
        const std::size_t n = points.size();
        if (back && d < 0.0f) {
            *t = tangents[0];
            *x = across[0];
            *p = points[0] + *t * d;
            return;
        }
        if (d >= distances[n - 1]) {
            *t = tangents[n - 1];
            *x = across[n - 1];
            *p = points[n - 1] + *t * (d - distances[n - 1]);
            return;
        }
        const std::size_t i = static_cast<std::size_t>(std::upper_bound(distances.begin(), distances.end(), std::max(d, 0.0f)) -
                                                       distances.begin());
        const std::size_t a = std::clamp<std::size_t>(i, 1, n - 1) - 1, b = a + 1;
        const float span = distances[b] - distances[a];
        const float u = span > 0.0f ? std::clamp((std::max(d, 0.0f) - distances[a]) / span, 0.0f, 1.0f) : 0.0f;
        *p = points[a] + (points[b] - points[a]) * u;
        const Vec3f tt = tangents[a] * (1.0f - u) + tangents[b] * u;
        *t = tt.length() > 1e-12f ? tt.normalized() : tangents[a];
        Vec3f xx = across[a] * (1.0f - u) + across[b] * u;
        xx = xx - *t * xx.dot(*t);
        *x = xx.length() > 1e-12f ? xx.normalized() : across[a];
    }
};

// A strand's color for its scale: HairColor's RGB per point (at `t` along it) or per strand, else
// its melanin's, else the default hair color.
struct StrandColorReader {
    std::array<const std::vector<float>*, 3> points{}, strands{};
    const std::vector<float>* melanin = nullptr;
    const std::vector<float>* redness = nullptr;
    const StrandSet* set = nullptr;

    explicit StrandColorReader(const StrandSet& s) : set(&s) {
        bool perPoint = true, perStrand = true;
        for (int k = 0; k < 3; ++k) {
            points[static_cast<std::size_t>(k)] = s.pointChannel(kColorChannels[k]);
            strands[static_cast<std::size_t>(k)] = s.strandChannel(kColorChannels[k]);
            perPoint = perPoint && points[static_cast<std::size_t>(k)] && points[static_cast<std::size_t>(k)]->size() == s.pointCount();
            perStrand = perStrand && strands[static_cast<std::size_t>(k)] &&
                        strands[static_cast<std::size_t>(k)]->size() == s.strandCount();
        }
        if (!perPoint) points = {};
        if (!perStrand) strands = {};
        melanin = s.strandChannel(kMelaninChannel);
        if (melanin && melanin->size() != s.strandCount()) melanin = nullptr;
        redness = s.strandChannel(kMelaninRednessChannel);
        if (redness && redness->size() != s.strandCount()) redness = nullptr;
    }
    std::array<float, 3> at(std::size_t s, float t) const {
        if (points[0]) {
            const std::size_t n = set->strandPointCount(s), begin = set->strandBegin(s);
            if (n > 0) {
                const float f = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(n - 1);
                const auto i = std::min(static_cast<std::size_t>(f), n - 1);
                const std::size_t j = std::min(i + 1, n - 1);
                const float u = f - static_cast<float>(i);
                std::array<float, 3> c;
                for (std::size_t k = 0; k < 3; ++k) c[k] = (*points[k])[begin + i] * (1.0f - u) + (*points[k])[begin + j] * u;
                return c;
            }
        }
        if (strands[0]) return {(*strands[0])[s], (*strands[1])[s], (*strands[2])[s]};
        if (melanin) return melaninColor((*melanin)[s], redness ? (*redness)[s] : kDefaultMelaninRedness);
        return defaultHairColor();
    }
};

// The skin's distance field's direction is taken for the skin's normal under a point when within
// 45 degrees of the root's (the bend); else the mesh's closest point answers.
constexpr float kFieldTrust = 0.7071f;

// ---- Stacking ----
//
// Each scale bends onto the skin on its own, so two that overlap sit at about the same height and
// cut through each other. The stacking orders them as shingles: of two overlapping scales the one
// upstream along their flow (its tip over the other's base) lies on top, however little (level, the
// larger hashed ID). From the bottom up, each scale settles over those under it as one rigid plate
// (turned about its root, which never leaves the skin, the least on average that clears their tops:
// settle), so it keeps its shape; its own footprint and heights are then what the scales over it settle on.

// A scale lying on the skin, as the stacking sees it: its root, the skin's normal there, its frame
// on the skin (across, along) and its plate's height and length.
struct StackScale {
    bool stacks = false;
    Vec3f root, normal, across, along;
    float plateHeight = 0.0f, plateLength = 0.0f;
    float floor = 0.0f;  // the least it stands off the skin (its offset)
    float lift = 0.0f;   // radians its tip turns up over how it rests (the same for every scale, whatever its size)
    float maxTilt = 0.7f;  // the steepest rise per unit along its settling may take (InstanceSet::Instance::maxTilt)
    // Placed by hand: lies at this angle (radians, its lift in it), not settled (NaN: settles).
    float fixedTilt = std::numeric_limits<float>::quiet_NaN();
    bool handPlaced = false;
    float placedTilt = 0.0f;  // (InstanceSet::Instance::placedTilt)
};

// A scale's footprint over its frame on the skin: a grid over its extent, each cell's middle the
// height of its top above the skin there (-infinity: none of it), read between the middles (a
// tipped plate's slope read as it is, not rounded up to each cell's highest: rounded up, every
// scale over it would tip further, and every one over those).
constexpr int kStackColumns = 12, kStackRows = 20;
constexpr float kNoTop = -std::numeric_limits<float>::infinity();
// What a scale settling over others (stackOverlapping's settle) weighs a unit of cutting into them
// against a unit of rise on average, per unit of its reach: clearing them comes first, then the
// least tilt.
constexpr float kClearWeight = 4.0f;

struct StackGrid {
    float x0 = 0.0f, y0 = 0.0f, dx = 1.0f, dy = 1.0f;
    std::array<float, kStackColumns * kStackRows> cells;

    void frame(const std::vector<std::array<float, 2>>& local) {
        float x1 = kNoTop, y1 = kNoTop;
        x0 = y0 = std::numeric_limits<float>::infinity();
        for (const auto& q : local) {
            x0 = std::min(x0, q[0]);
            y0 = std::min(y0, q[1]);
            x1 = std::max(x1, q[0]);
            y1 = std::max(y1, q[1]);
        }
        const float pad = 1e-4f * std::max(x1 - x0, y1 - y0) + 1e-12f;
        x0 -= pad;
        y0 -= pad;
        dx = (x1 + pad - x0) / static_cast<float>(kStackColumns);
        dy = (y1 + pad - y0) / static_cast<float>(kStackRows);
        cells.fill(kNoTop);
    }
    int column(float x) const { return static_cast<int>(std::floor((x - x0) / dx)); }
    int row(float y) const { return static_cast<int>(std::floor((y - y0) / dy)); }
    float& at(int c, int r) { return cells[static_cast<std::size_t>(r * kStackColumns + c)]; }
    float at(int c, int r) const { return cells[static_cast<std::size_t>(r * kStackColumns + c)]; }
    // Its top at (x, y): bilinear between the four middles round it; where some of them are off it
    // (its rim), the highest of the others; none off it altogether.
    float lookup(float x, float y) const {
        const float fx = (x - x0) / dx - 0.5f, fy = (y - y0) / dy - 0.5f;
        if (fx < -1.0f || fy < -1.0f || fx > static_cast<float>(kStackColumns) || fy > static_cast<float>(kStackRows)) return kNoTop;
        const int c = static_cast<int>(std::floor(fx)), r = static_cast<int>(std::floor(fy));
        const float u = fx - static_cast<float>(c), v = fy - static_cast<float>(r);
        auto val = [&](int cc, int rr) {
            return cc < 0 || rr < 0 || cc >= kStackColumns || rr >= kStackRows ? kNoTop : at(cc, rr);
        };
        const float a = val(c, r), b = val(c + 1, r), d = val(c, r + 1), e = val(c + 1, r + 1);
        if (a > kNoTop && b > kNoTop && d > kNoTop && e > kNoTop) return (a * (1.0f - u) + b * u) * (1.0f - v) + (d * (1.0f - u) + e * u) * v;
        return std::max({a, b, d, e});
    }
    // The top of a triangle (its corners in the frame and heights) at the middles it covers.
    void raster(const std::array<float, 2>& p0, const std::array<float, 2>& p1, const std::array<float, 2>& p2, float h0, float h1, float h2) {
        const float det = (p1[0] - p0[0]) * (p2[1] - p0[1]) - (p2[0] - p0[0]) * (p1[1] - p0[1]);
        if (std::abs(det) < 1e-20f) return;
        const int c0 = std::max(static_cast<int>(std::ceil((std::min({p0[0], p1[0], p2[0]}) - x0) / dx - 0.5f)), 0);
        const int c1 = std::min(static_cast<int>(std::floor((std::max({p0[0], p1[0], p2[0]}) - x0) / dx - 0.5f)), kStackColumns - 1);
        const int r0 = std::max(static_cast<int>(std::ceil((std::min({p0[1], p1[1], p2[1]}) - y0) / dy - 0.5f)), 0);
        const int r1 = std::min(static_cast<int>(std::floor((std::max({p0[1], p1[1], p2[1]}) - y0) / dy - 0.5f)), kStackRows - 1);
        for (int r = r0; r <= r1; ++r) {
            const float y = y0 + (static_cast<float>(r) + 0.5f) * dy;
            for (int c = c0; c <= c1; ++c) {
                const float x = x0 + (static_cast<float>(c) + 0.5f) * dx;
                const float w1 = ((x - p0[0]) * (p2[1] - p0[1]) - (p2[0] - p0[0]) * (y - p0[1])) / det;
                const float w2 = ((p1[0] - p0[0]) * (y - p0[1]) - (x - p0[0]) * (p1[1] - p0[1])) / det;
                if (w1 < -1e-5f || w2 < -1e-5f || w1 + w2 > 1.0f + 1e-5f) continue;
                at(c, r) = std::max(at(c, r), h0 * (1.0f - w1 - w2) + h1 * w1 + h2 * w2);
            }
        }
    }
};

// `angles` (when given) gets each stacking scale's tilt along it as it came to lie (radians).
void stackOverlapping(ScaleMesh& mesh, const std::vector<StackScale>& info, std::vector<float> lift, std::vector<float>* angles = nullptr) {
    if (angles) angles->assign(mesh.scales.size(), 0.0f);
    const std::size_t count = mesh.scales.size();
    std::vector<std::uint32_t> stackers;
    for (std::size_t k = 0; k < count; ++k) {
        if (info[k].stacks && mesh.scales[k].vertexCount > 0) stackers.push_back(static_cast<std::uint32_t>(k));
    }
    // Each one's footprint: the rectangle its vertices span in its frame on the skin (its corners),
    // and how far that reaches from its root.
    std::vector<std::array<Vec3f, 4>> corners(count);
    std::vector<float> radius(count, 0.0f);
    parallelFor(0, stackers.size(), [&](std::size_t i) {
        const std::size_t k = stackers[i];
        const StackScale& st = info[k];
        const ScaleMesh::Scale& sc = mesh.scales[k];
        float x0 = std::numeric_limits<float>::infinity(), y0 = x0, x1 = -x0, y1 = -x0;
        for (std::uint32_t v = sc.firstVertex; v < sc.firstVertex + sc.vertexCount; ++v) {
            const Vec3f d = mesh.points[v] - st.root;
            x0 = std::min(x0, d.dot(st.across));
            x1 = std::max(x1, d.dot(st.across));
            y0 = std::min(y0, d.dot(st.along));
            y1 = std::max(y1, d.dot(st.along));
        }
        corners[k] = {st.root + st.across * x0 + st.along * y0, st.root + st.across * x1 + st.along * y0,
                      st.root + st.across * x1 + st.along * y1, st.root + st.across * x0 + st.along * y1};
        float r = 0.0f;
        for (const Vec3f& c : corners[k]) r = std::max(r, (c - st.root).length());
        radius[k] = r;
    }, 256);
    // Whether two footprints overlap: no axis of either rectangle separates them.
    auto overlap = [&](std::size_t a, std::size_t b) {
        for (const Vec3f* axis : {&info[a].across, &info[a].along, &info[b].across, &info[b].along}) {
            float lo = std::numeric_limits<float>::infinity(), hi = -lo, lo2 = lo, hi2 = -lo;
            for (int c = 0; c < 4; ++c) {
                const float pa = corners[a][static_cast<std::size_t>(c)].dot(*axis), pb = corners[b][static_cast<std::size_t>(c)].dot(*axis);
                lo = std::min(lo, pa);
                hi = std::max(hi, pa);
                lo2 = std::min(lo2, pb);
                hi2 = std::max(hi2, pb);
            }
            if (hi <= lo2 || hi2 <= lo) return false;
        }
        return true;
    };
    float reach = 0.0f;
    for (const std::uint32_t k : stackers) reach = std::max(reach, radius[k]);
    if (!(reach > 0.0f)) return;
    // Roots by cell (twice the farthest reach: every overlapping pair in neighbouring cells).
    const float cell = 2.0f * reach;
    auto cellOf = [&](const Vec3f& p) {
        return std::array<std::int64_t, 3>{static_cast<std::int64_t>(std::floor(p.x / cell)), static_cast<std::int64_t>(std::floor(p.y / cell)),
                                           static_cast<std::int64_t>(std::floor(p.z / cell))};
    };
    auto cellKey = [](std::int64_t x, std::int64_t y, std::int64_t z) {
        return hashCombine(hashCombine(hash64(static_cast<std::uint64_t>(x)), static_cast<std::uint64_t>(y)), static_cast<std::uint64_t>(z));
    };
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells;
    for (const std::uint32_t k : stackers) {
        const auto c = cellOf(info[k].root);
        cells[cellKey(c[0], c[1], c[2])].push_back(k);
    }
    // Which of two overlapping scales lies on top (decided the same way from either side): the one
    // upstream along their flow, however little (its tip over the other's base, as shingles; scales
    // all one way are then in one order, no ring of them each over the next); level, the larger
    // hashed ID.
    auto onTop = [&](std::size_t a, std::size_t b) {
        const Vec3f d = info[b].root - info[a].root;
        const Vec3f f = info[a].along + info[b].along;
        const float s = d.dot(f);
        if (std::abs(s) > 1e-6f * (d.length() * f.length()) && f.length() > 1e-6f) return s > 0.0f;  // b downstream: a's tip over its base
        const std::uint64_t ha = hash64(mesh.scales[a].id ^ 0x57AC5ull), hb = hash64(mesh.scales[b].id ^ 0x57AC5ull);
        return ha != hb ? ha > hb : a > b;
    };
    std::vector<std::vector<std::uint32_t>> below(count);
    parallelFor(0, stackers.size(), [&](std::size_t i) {
        const std::size_t k = stackers[i];
        const auto c = cellOf(info[k].root);
        for (std::int64_t x = c[0] - 1; x <= c[0] + 1; ++x) {
            for (std::int64_t y = c[1] - 1; y <= c[1] + 1; ++y) {
                for (std::int64_t z = c[2] - 1; z <= c[2] + 1; ++z) {
                    const auto it = cells.find(cellKey(x, y, z));
                    if (it == cells.end()) continue;
                    for (const std::uint32_t j : it->second) {
                        if (j == k || (info[j].root - info[k].root).length() >= radius[k] + radius[j] || !overlap(k, j)) continue;
                        if (onTop(k, j)) below[k].push_back(j);
                    }
                }
            }
        }
        std::sort(below[k].begin(), below[k].end());
    }, 64);
    std::vector<std::vector<std::uint32_t>> above(count);
    for (const std::uint32_t k : stackers) {
        for (const std::uint32_t j : below[k]) above[j].push_back(k);
    }
    // In layers from the bottom up (a scale after everything under it; a ring of scales each over
    // the next, which no order satisfies where the flow turns, turned round at the one with fewest
    // left under it).
    std::vector<std::size_t> remaining(count, 0);
    std::vector<char> placed(count, 0);
    std::vector<std::uint32_t> frontier;
    for (const std::uint32_t k : stackers) {
        remaining[k] = below[k].size();
        if (remaining[k] == 0) frontier.push_back(k);
    }
    // Every count each scale waiting has had, fewest first (a count no longer its own is passed over).
    using Waiting = std::pair<std::size_t, std::uint32_t>;
    std::priority_queue<Waiting, std::vector<Waiting>, std::greater<Waiting>> waiting;
    for (const std::uint32_t k : stackers) {
        if (remaining[k] > 0) waiting.push({remaining[k], k});
    }
    std::vector<StackGrid> grids(count);
    // Lifted (any of them): each one's grid as it rests as if none were (restGrids), what the lift
    // is added over.
    bool anyLifted = false;
    for (const std::uint32_t k : stackers) anyLifted = anyLifted || info[k].lift != 0.0f;
    std::vector<StackGrid> restGrids(anyLifted ? count : 0);
    std::vector<char> touched(count, 0);  // a ring turned round this round, or next to one

    // Settles scale k over those under it (already settled), as one rigid plate turned about its
    // root, which stays where it is on the skin (a plane of rise over its frame, none at its root: so
    // much more per unit across and along): the tilt that clears their tops a little everywhere it
    // lies over them and keeps it off the skin, rising least on average (a shingle over the next
    // one's base tips its tip up). Where no tilt it may take clears them all (roots nearer together
    // than the plates are thick over the steepest tilt), the one that cuts into them least: never
    // lifted off its root (each lifted whole, every scale over it with it a little more, a crowd of
    // them rose off the skin, a closed skin's rings most of all). Checked at its vertices and over
    // its underside between them (an underside's quads are large: a dome under one, between its
    // corners). Its normals and tangents turn with it.
    auto settle = [&](std::size_t k) {
        const StackScale& st = info[k];
        // The steepest rise per unit along (the node's max tilt; 0.7 by default, about 35 degrees):
        // steeper than that, it cuts into those under it instead.
        const float maxTilt = std::clamp(st.maxTilt, 0.0f, 5.7f);
        ScaleMesh::Scale& sc = mesh.scales[k];
        const std::size_t first = sc.firstVertex, n = sc.vertexCount;
        const float gap = 0.12f * std::max(st.plateHeight, 1e-3f * st.plateLength);
        auto inFrame = [&](const Vec3f& w) { return Vec3f{w.dot(st.across), w.dot(st.along), w.dot(st.normal)}; };
        auto toWorld = [&](const Vec3f& f) { return st.across * f.x + st.along * f.y + st.normal * f.z; };
        std::vector<Vec3f> q(n);
        for (std::size_t v = 0; v < n; ++v) q[v] = inFrame(mesh.points[first + v] - st.root);
        // How it rests over the tops under it (tops: their grids), the tilt along it: none over
        // none of them.
        auto restOn = [&](const std::vector<StackGrid>& tops) {
            // The highest top under a point of it (in its frame), -infinity over none.
            auto topUnder = [&](float x, float y) {
                const Vec3f p = st.root + st.across * x + st.along * y;
                float top = kNoTop;
                for (const std::uint32_t j : below[k]) {
                    const Vec3f d = p - info[j].root;
                    top = std::max(top, tops[j].lookup(d.dot(info[j].across), d.dot(info[j].along)));
                }
                return top;
            };
            // What it must rise by where: over the tops under it (and a little), and never under the
            // skin (nor its offset off it), at its vertices and at the middles of a grid over its
            // underside.
            struct Need {
                float x, y, rise;
            };
            std::vector<Need> needs, skin;  // skin: what keeps each vertex off the skin (never given up)
            skin.reserve(n);
            needs.reserve(n + static_cast<std::size_t>(kStackColumns * kStackRows));
            bool held = false;
            std::vector<std::array<float, 2>> local(n);
            float mx = 0.0f, my = 0.0f, reach = 1e-6f;
            for (std::size_t v = 0; v < n; ++v) {
                local[v] = {q[v].x, q[v].y};
                mx += q[v].x;
                my += q[v].y;
                reach = std::max({reach, std::abs(q[v].x), std::abs(q[v].y)});
                const float l = lift[first + v], top = topUnder(q[v].x, q[v].y);
                skin.push_back({q[v].x, q[v].y, std::min(st.floor - l, 0.0f)});  // no lower than the skin, or than it lies
                if (top > kNoTop) {
                    needs.push_back({q[v].x, q[v].y, std::max(st.floor - l, top + gap - l)});
                    held = held || top + gap - l > 0.0f;
                } else if (l < st.floor + st.plateHeight) {  // near the skin (its top's vertices never are)
                    needs.push_back({q[v].x, q[v].y, st.floor - l});
                }
            }
            mx /= static_cast<float>(std::max<std::size_t>(n, 1));
            my /= static_cast<float>(std::max<std::size_t>(n, 1));
            StackGrid under;
            under.frame(local);
            for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
                const std::uint32_t* tri = &mesh.triangles[static_cast<std::size_t>(t) * 3];
                under.raster(local[tri[0] - first], local[tri[1] - first], local[tri[2] - first], -lift[tri[0]], -lift[tri[1]], -lift[tri[2]]);
            }
            for (int r = 0; r < kStackRows; ++r) {
                for (int c = 0; c < kStackColumns; ++c) {
                    const float low = -under.at(c, r);  // its underside there
                    if (!(low < std::numeric_limits<float>::infinity())) continue;  // off it
                    const float x = under.x0 + (static_cast<float>(c) + 0.5f) * under.dx, y = under.y0 + (static_cast<float>(r) + 0.5f) * under.dy;
                    const float top = topUnder(x, y);
                    if (!(top > kNoTop)) continue;  // over the skin alone: its vertices keep it off that
                    held = held || top + gap - low > 0.0f;
                    needs.push_back({x, y, top + gap - low});
                }
            }
            // The tilt along it (c) of least cost, by a search narrowing in on it (the cost is
            // convex in the tilt); the rise at its root, the least that meets every need: none, its root
            // stays.
            auto riseAt = [&](float b, float c) {
                float a = kNoTop;
                for (const Need& nd : needs) a = std::max(a, nd.rise - b * nd.x - c * nd.y);
                return a;
            };
            // Its average rise, a little for tilting at all, much for cutting in (the rise its root
            // would need to clear everything under it).
            auto skinAt = [&](float b, float c) {
                float a = kNoTop;
                for (const Need& nd : skin) a = std::max(a, nd.rise - b * nd.x - c * nd.y);
                return a;
            };
            auto cost = [&](float b, float c) {
                return kClearWeight * reach * std::max(riseAt(b, c), 0.0f) + 1000.0f * reach * std::max(skinAt(b, c), 0.0f) + b * mx + c * my +
                       0.02f * reach * (std::abs(b) + std::abs(c));
            };
            // Along it only (c: its tip up or down about the line across its root), never rolled
            // across (b): rolled, each scale leaned its own way, and the rows came out at random.
            float bestC = 0.0f, best = cost(0.0f, 0.0f);
            float step = maxTilt / 6.0f;
            int span = 6;
            for (int pass = 0; pass < 4 && held && maxTilt > 0.0f; ++pass) {
                const float c0 = bestC;
                for (int j = -span; j <= span; ++j) {
                    const float c = std::clamp(c0 + step * static_cast<float>(j), -maxTilt, maxTilt);
                    const float e = cost(0.0f, c);
                    if (e < best - 1e-7f) {
                        best = e;
                        bestC = c;
                    }
                }
                step /= 4.0f;
                span = 4;
            }
            return bestC;
        };
        // Then its lift on top of how it rests, the same angle for every scale whatever its size:
        // how it rests as if nothing were lifted (over those under it as they rest), turned up by
        // its lift, and as much more as clears them as they lie, lifted (a lift mapped lower than
        // theirs). Lifted first, the settling tipped it back down onto the one under it, by as much
        // as that one is thick; settled over them lifted, it took their lift and its own again.
        // Turned down into the skin (a negative lift), it rests as it settled.
        const bool fixed = std::isfinite(st.fixedTilt);
        // Placed by hand: at its angle; it rests (for the scales over it) as at that angle unlifted.
        const float rest = fixed ? pm::tan(std::clamp(st.fixedTilt - st.lift, -1.45f, 1.45f)) : restOn(anyLifted ? restGrids : grids);
        float bestC = rest;
        const float bestB = 0.0f;
        if (anyLifted) {
            float lifted = pm::tan(std::clamp(pm::atan(rest) + st.lift, -1.45f, 1.45f));
            if (st.lift < 0.0f) {
                float cut = kNoTop;
                for (std::size_t v = 0; v < n; ++v) cut = std::max(cut, std::min(st.floor - lift[first + v], 0.0f) - lifted * q[v].y);
                if (cut > 0.0f) lifted = rest;
            }
            bestC = std::max(lifted, below[k].empty() ? lifted : restOn(grids));
        }
        if (fixed) bestC = pm::tan(std::clamp(st.fixedTilt, -1.45f, 1.45f));
        if (angles) (*angles)[k] = pm::atan(bestC);
        // Its rest (as if nothing were lifted), for the scales over it.
        auto turnBy = [](float c) {
            // Turned so its normal is the plane's (z up to (0, -c, 1)) about its root.
            std::array<Vec3f, 3> r{Vec3f{1, 0, 0}, Vec3f{0, 1, 0}, Vec3f{0, 0, 1}};
            if (std::abs(c) > 1e-9f) {
                const float cs = 1.0f / std::sqrt(1.0f + c * c), sn = std::abs(c) * cs, t = 1.0f - cs;
                const Vec3f u{c > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f};
                r[0] = {cs + t * u.x * u.x, t * u.x * u.y - sn * u.z, t * u.x * u.z + sn * u.y};
                r[1] = {t * u.x * u.y + sn * u.z, cs + t * u.y * u.y, t * u.y * u.z - sn * u.x};
                r[2] = {t * u.x * u.z - sn * u.y, t * u.y * u.z + sn * u.x, cs + t * u.z * u.z};
            }
            return r;
        };
        if (anyLifted) {
            const auto r = turnBy(rest);
            std::vector<std::array<float, 2>> at(n);
            std::vector<float> high(n);
            for (std::size_t v = 0; v < n; ++v) {
                const Vec3f f{r[0].dot(q[v]), r[1].dot(q[v]), r[2].dot(q[v])};
                at[v] = {f.x, f.y};
                high[v] = lift[first + v] + f.z - q[v].z;
            }
            StackGrid& g = restGrids[k];
            g.frame(at);
            for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
                const std::uint32_t* tri = &mesh.triangles[static_cast<std::size_t>(t) * 3];
                g.raster(at[tri[0] - first], at[tri[1] - first], at[tri[2] - first], high[tri[0] - first], high[tri[1] - first], high[tri[2] - first]);
            }
        }
        if (bestC == 0.0f) return;
        // Turned so its normal is the plane's (z up to (-b, -c, 1)) about its root.
        const Vec3f m = Vec3f{-bestB, -bestC, 1.0f}.normalized();
        Vec3f u{bestC, -bestB, 0.0f};
        const float su = u.length();
        Vec3f r0{1, 0, 0}, r1{0, 1, 0}, r2{0, 0, 1};
        if (su > 1e-9f) {
            u = u / su;
            const float cs = m.z, sn = std::sqrt(std::max(0.0f, 1.0f - cs * cs)), t = 1.0f - cs;
            r0 = {cs + t * u.x * u.x, t * u.x * u.y - sn * u.z, t * u.x * u.z + sn * u.y};
            r1 = {t * u.x * u.y + sn * u.z, cs + t * u.y * u.y, t * u.y * u.z - sn * u.x};
            r2 = {t * u.x * u.z - sn * u.y, t * u.y * u.z + sn * u.x, cs + t * u.z * u.z};
        }
        auto turn = [&](const Vec3f& f) { return Vec3f{r0.dot(f), r1.dot(f), r2.dot(f)}; };
        std::vector<Vec3f> moved(n);
        for (std::size_t v = 0; v < n; ++v) moved[v] = turn(q[v]);
        for (std::size_t v = 0; v < n; ++v) {
            const Vec3f& f = moved[v];
            mesh.points[first + v] = st.root + toWorld(f);
            lift[first + v] += f.z - q[v].z;
            mesh.normals[first + v] = toWorld(turn(inFrame(mesh.normals[first + v])));
            mesh.tangents[first + v] = toWorld(turn(inFrame(mesh.tangents[first + v])));
        }
        sc.x = toWorld(turn(inFrame(sc.x)));
        sc.y = toWorld(turn(inFrame(sc.y)));
        sc.z = toWorld(turn(inFrame(sc.z)));
        sc.origin = st.root + toWorld(turn(inFrame(sc.origin - st.root)));
    };

    std::size_t done = 0;
    while (done < stackers.size()) {
        if (frontier.empty()) {
            // Every ring left turned round at once: as many as wait on the fewest, none next to
            // another picked this round (they settle side by side). One a round, a closed skin (the
            // flow converging at a pole, turning round a whorl: rings everywhere) settled nearly one
            // scale at a time.
            std::size_t fewest = 0;
            std::vector<Waiting> later;
            while (!waiting.empty()) {
                const Waiting top = waiting.top();
                if (placed[top.second] || remaining[top.second] != top.first) {
                    waiting.pop();
                    continue;
                }
                if (!frontier.empty() && top.first > fewest) break;
                waiting.pop();
                fewest = top.first;
                const std::uint32_t pick = top.second;
                if (touched[pick]) {
                    later.push_back(top);
                    continue;
                }
                // The ring turned round at it: those it waited for lie over it instead (every
                // overlapping pair still one over the other).
                auto& under = below[pick];
                for (const std::uint32_t j : under) {
                    if (placed[j]) continue;
                    below[j].push_back(pick);
                    above[pick].push_back(j);
                    waiting.push({++remaining[j], j});
                }
                under.erase(std::remove_if(under.begin(), under.end(), [&](std::uint32_t j) { return !placed[j]; }), under.end());
                remaining[pick] = 0;
                frontier.push_back(pick);
                placed[pick] = 1;
                touched[pick] = 1;
                for (const std::uint32_t j : above[pick]) touched[j] = 1;
                for (const std::uint32_t j : below[pick]) touched[j] = 1;
            }
            for (const Waiting& w : later) waiting.push(w);
            for (const std::uint32_t k : frontier) {
                touched[k] = 0;
                for (const std::uint32_t j : above[k]) touched[j] = 0;
                for (const std::uint32_t j : below[k]) touched[j] = 0;
            }
        }
        for (const std::uint32_t k : frontier) placed[k] = 1;
        parallelFor(0, frontier.size(), [&](std::size_t i) {
            const std::size_t k = frontier[i];
            const StackScale& st = info[k];
            const ScaleMesh::Scale& sc = mesh.scales[k];
            const std::size_t first = sc.firstVertex, n = sc.vertexCount;
            const bool settled = !below[k].empty() || st.lift != 0.0f || std::isfinite(st.fixedTilt);
            if (settled) settle(k);
            // Its own footprint and heights (where it now lies), for the scales over it.
            std::vector<std::array<float, 2>> local(n);
            for (std::size_t v = 0; v < n; ++v) {
                const Vec3f d = mesh.points[first + v] - st.root;
                local[v] = {d.dot(st.across), d.dot(st.along)};
            }
            StackGrid& grid = grids[k];
            grid.frame(local);
            for (std::uint32_t t = sc.firstTriangle; t < sc.firstTriangle + sc.triangleCount; ++t) {
                const std::uint32_t* tri = &mesh.triangles[static_cast<std::size_t>(t) * 3];
                grid.raster(local[tri[0] - first], local[tri[1] - first], local[tri[2] - first], lift[tri[0]], lift[tri[1]], lift[tri[2]]);
            }
            if (anyLifted && !settled) restGrids[k] = grid;  // (unlifted, over nothing: as it lies)
        }, 1);  // a scale a task: a round is often a few scales (a long flow: each over the next)
        done += frontier.size();
        std::vector<std::uint32_t> next;
        for (const std::uint32_t k : frontier) {
            for (const std::uint32_t a : above[k]) {
                if (placed[a] || remaining[a] == 0) continue;
                if (--remaining[a] == 0) {
                    next.push_back(a);
                } else {
                    waiting.push({remaining[a], a});
                }
            }
        }
        std::sort(next.begin(), next.end());
        frontier = std::move(next);
    }
}

}  // namespace

void ScaleMeshBuilder::clear() {
    last_.reset();
    kept_.clear();
    bent_.clear();
    bentNormals_.clear();
    bentTangents_.clear();
    lift_.clear();
    layout_ = 0;
    cells_.reset();
    cellsKey_ = 0;
    stats_ = {};
}

namespace {

// `extra`'s scales after `mesh`'s (their vertices and triangles renumbered).
// The mesh without the scales `drop` marks (their vertices and triangles left out).
ScaleMesh withoutScales(const ScaleMesh& mesh, const std::vector<char>& drop) {
    ScaleMesh out;
    for (std::size_t k = 0; k < mesh.scales.size(); ++k) {
        if (k < drop.size() && drop[k]) continue;
        ScaleMesh::Scale sc = mesh.scales[k];
        const auto v0 = static_cast<std::uint32_t>(out.points.size());
        const auto t0 = static_cast<std::uint32_t>(out.triangles.size() / 3);
        const auto from = static_cast<std::ptrdiff_t>(sc.firstVertex), to = from + static_cast<std::ptrdiff_t>(sc.vertexCount);
        out.points.insert(out.points.end(), mesh.points.begin() + from, mesh.points.begin() + to);
        if (mesh.normals.size() == mesh.points.size()) out.normals.insert(out.normals.end(), mesh.normals.begin() + from, mesh.normals.begin() + to);
        if (mesh.tangents.size() == mesh.points.size()) out.tangents.insert(out.tangents.end(), mesh.tangents.begin() + from, mesh.tangents.begin() + to);
        if (mesh.uvs.size() == mesh.points.size()) out.uvs.insert(out.uvs.end(), mesh.uvs.begin() + from, mesh.uvs.begin() + to);
        if (mesh.colors.size() == mesh.points.size()) out.colors.insert(out.colors.end(), mesh.colors.begin() + from, mesh.colors.begin() + to);
        for (std::size_t t = std::size_t{sc.firstTriangle} * 3; t < (std::size_t{sc.firstTriangle} + sc.triangleCount) * 3; ++t) {
            out.triangles.push_back(mesh.triangles[t] - sc.firstVertex + v0);
        }
        sc.firstVertex = v0;
        sc.firstTriangle = t0;
        out.scales.push_back(sc);
    }
    return out;
}

void appendScales(ScaleMesh& mesh, const ScaleMesh& extra) {
    const auto v0 = static_cast<std::uint32_t>(mesh.points.size());
    const auto t0 = static_cast<std::uint32_t>(mesh.triangles.size() / 3);
    mesh.points.insert(mesh.points.end(), extra.points.begin(), extra.points.end());
    mesh.normals.insert(mesh.normals.end(), extra.normals.begin(), extra.normals.end());
    mesh.tangents.insert(mesh.tangents.end(), extra.tangents.begin(), extra.tangents.end());
    mesh.uvs.insert(mesh.uvs.end(), extra.uvs.begin(), extra.uvs.end());
    mesh.colors.insert(mesh.colors.end(), extra.colors.begin(), extra.colors.end());
    mesh.triangles.reserve(mesh.triangles.size() + extra.triangles.size());
    for (const std::uint32_t v : extra.triangles) mesh.triangles.push_back(v0 + v);
    for (ScaleMesh::Scale sc : extra.scales) {
        sc.firstVertex += v0;
        sc.firstTriangle += t0;
        mesh.scales.push_back(sc);
    }
}

}  // namespace

std::shared_ptr<const ScaleMesh> ScaleMeshBuilder::buildCells(const StrandSet& strands, const InstanceSet& set,
                                                              const std::vector<InstanceSet::Placed>& cells,
                                                              const std::shared_ptr<const ScalpMesh>& scalp,
                                                              const ScaleMeshOptions& options) {
    if (cells.empty()) {
        cells_.reset();
        cellsKey_ = 0;
        return nullptr;
    }
    const ScalpMesh* skin = scalp && scalp->triangleCount() > 0 ? scalp.get() : nullptr;
    // The viewport's flat cells: preview quads, or auto past the budget (a cell's plate about
    // kCellTriangles triangles).
    constexpr std::size_t kCellTriangles = 360;
    const std::uint8_t preview = set.instances[cells.front().index].preview;
    const bool flat = options.preview && (preview == 2 || (preview == 0 && options.triangleBudget > 0 &&
                                                           cells.size() * kCellTriangles > options.triangleBudget));
    // What the cells are made from: their instances, where they sit, the skin and the strands'
    // colors (the cells' colors are theirs).
    std::uint64_t key = hashCombine(hash64(cells.size()), flat ? 1u : 0u);
    key = hashCombine(key, plateUvsGeneration());  // (a host's unfold of the plates since: plate_uvs.h)
    if (skin) key = hashCombine(key, skin->surfaceHash());
    for (const InstanceSet::Placed& p : cells) {
        key = InstanceSet::hashInstance(key, set.instances[p.index]);
        for (const Vec3f& v : {p.origin, p.y, p.z}) key = hashFloat(hashFloat(hashFloat(key, v.x), v.y), v.z);
    }
    for (const std::vector<Vec3f>& line : set.cellWalls) {  // the parts they stop at
        key = hashCombine(key, 0xA115u + line.size());
        for (const Vec3f& v : line) key = hashFloat(hashFloat(hashFloat(key, v.x), v.y), v.z);
    }
    for (const char* channel : {kColorChannels[0], kColorChannels[1], kColorChannels[2], kMelaninChannel, kMelaninRednessChannel}) {
        for (const std::vector<float>* values : {strands.pointChannel(channel), strands.strandChannel(channel)}) {
            if (!values) continue;
            for (const float f : *values) key = hashFloat(key, f);
        }
    }
    if (cells_ && key == cellsKey_) return cells_;
    std::unordered_map<std::uint64_t, std::size_t> strandIndex;
    strandIndex.reserve(strands.strandCount());
    for (std::size_t s = 0; s < strands.strandCount(); ++s) strandIndex.emplace(strands.ids()[s], s);
    const StrandColorReader colors(strands);
    VoronoiScaleSources sources;
    sources.colorAt = [&](std::uint64_t strand, float t) {
        const auto found = strandIndex.find(strand);
        return colors.at(found != strandIndex.end() ? found->second : 0, t);
    };
    sources.rootUv = [&](std::uint64_t strand) -> std::array<float, 2> {
        const auto found = strandIndex.find(strand);
        if (!skin || found == strandIndex.end()) return {0.0f, 0.0f};
        const StrandRoot root = strands.roots()[found->second];
        return skin->contains(root) ? skin->uvAt(root) : std::array<float, 2>{0.0f, 0.0f};
    };
    cells_ = std::make_shared<const ScaleMesh>(voronoiScaleMesh(cells, set, skin, flat, sources));
    cellsKey_ = key;
    return cells_;
}

std::shared_ptr<const ScaleMesh> ScaleMeshBuilder::build(const StrandSet& strands, const std::shared_ptr<const ScalpMesh>& scalp,
                                                         const PrototypeLookup& prototypes, const ScaleMeshOptions& options) {
    stats_ = {};
    const InstanceSet* set = strands.instances().get();
    if (!set || !set->hasMeshes()) {
        clear();
        return nullptr;
    }
    const ScalpMesh* skin = scalp && scalp->triangleCount() > 0 ? scalp.get() : nullptr;
    std::vector<InstanceSet::Placed> placed = set->resolve(strands, skin);
    placed.erase(std::remove_if(placed.begin(), placed.end(), [](const InstanceSet::Placed& p) { return !p.meshed; }), placed.end());
    // The Voronoi cells, made together (voronoi_scales.h); the plates below.
    std::vector<InstanceSet::Placed> cellsPlaced;
    for (const InstanceSet::Placed& p : placed) {
        if (set->instances[p.index].voronoi) cellsPlaced.push_back(p);
    }
    if (!cellsPlaced.empty()) {
        placed.erase(std::remove_if(placed.begin(), placed.end(),
                                    [&](const InstanceSet::Placed& p) { return set->instances[p.index].voronoi; }),
                     placed.end());
    }
    const std::shared_ptr<const ScaleMesh> cells = buildCells(strands, *set, cellsPlaced, scalp, options);
    if (placed.empty()) {
        // Cells alone: the plates' kept state let go, the cells' kept.
        const std::shared_ptr<const ScaleMesh> keptCells = cells_;
        const std::uint64_t keptKey = cellsKey_;
        clear();
        cells_ = keptCells;
        cellsKey_ = keptKey;
        if (cells) stats_.scales = cells->scales.size();
        return cells && !cells->scales.empty() ? cells : nullptr;
    }
    // Each prototype once: the built-in plates, else the host's.
    std::vector<Proto> protos(set->prototypes.size());
    for (std::size_t p = 0; p < protos.size(); ++p) {
        const InstancePrototype* mesh = builtinPrototype(set->prototypes[p]);
        const bool host = !mesh;
        if (!mesh && prototypes) {
            mesh = prototypes(set->prototypes[p]);
            if (mesh && !mesh->found) mesh = nullptr;
        }
        protos[p] = protoOf(mesh);
        protos[p].host = host && protos[p].mesh;
    }
    auto protoFor = [&](const InstanceSet::Placed& p) -> const Proto& {
        static const Proto kNone;
        return p.prototype < protos.size() ? protos[p.prototype] : kNone;
    };
    // Meshes or quads: a render takes meshes; the viewport quads for preview quads, and for auto
    // when the meshes would pass the budget.
    const std::size_t count = placed.size();
    std::vector<char> quad(count, 0);
    std::size_t autoTriangles = 0;
    for (std::size_t k = 0; k < count; ++k) {
        const InstanceSet::Instance& inst = set->instances[placed[k].index];
        const Proto& proto = protoFor(placed[k]);
        if (!proto.mesh || (options.preview && inst.preview == 2)) {
            quad[k] = 1;
        } else if (options.preview && inst.preview == 0) {
            autoTriangles += proto.mesh->triangles.size() / 3;
        }
    }
    if (options.preview && options.triangleBudget > 0 && autoTriangles > options.triangleBudget) {
        for (std::size_t k = 0; k < count; ++k) {
            if (set->instances[placed[k].index].preview == 0) quad[k] = 1;
        }
    }
    // Where each scale's vertices and triangles go.
    auto mesh = std::make_shared<ScaleMesh>();
    mesh->scales.resize(count);
    std::size_t vertices = 0, triangles = 0;
    for (std::size_t k = 0; k < count; ++k) {
        ScaleMesh::Scale& sc = mesh->scales[k];
        const Proto& proto = protoFor(placed[k]);
        sc.firstVertex = static_cast<std::uint32_t>(vertices);
        sc.firstTriangle = static_cast<std::uint32_t>(triangles);
        sc.vertexCount = quad[k] ? 4u : static_cast<std::uint32_t>(proto.mesh->points.size());
        sc.triangleCount = quad[k] ? 2u : static_cast<std::uint32_t>(proto.mesh->triangles.size() / 3);
        sc.quad = quad[k] != 0;
        sc.hostMesh = !sc.quad && proto.host;
        vertices += sc.vertexCount;
        triangles += sc.triangleCount;
    }
    mesh->points.resize(vertices);
    mesh->normals.resize(vertices);
    mesh->tangents.resize(vertices);
    mesh->uvs.resize(vertices);
    mesh->colors.resize(vertices);
    mesh->triangles.resize(triangles * 3);
    // Strands by ID (colors, root uvs) and the skin's field for the bend, made for the largest scale.
    std::unordered_map<std::uint64_t, std::size_t> strandIndex;
    strandIndex.reserve(strands.strandCount());
    for (std::size_t s = 0; s < strands.strandCount(); ++s) strandIndex.emplace(strands.ids()[s], s);
    // The anchors' roots (scales placed by hand sit on strands of their own: scale_placement.h).
    std::unordered_map<std::uint64_t, StrandRoot> anchorRoots;
    if (set->anchors) {
        for (std::size_t s = 0; s < set->anchors->strandCount(); ++s) anchorRoots.emplace(set->anchors->ids()[s], set->anchors->roots()[s]);
    }
    float reach = 0.0f, lowest = 0.0f;
    bool bends = false;
    for (std::size_t k = 0; k < count; ++k) {
        const InstanceSet::Instance& inst = set->instances[placed[k].index];
        if (quad[k] || !inst.onSkin || !inst.conform) continue;
        reach = std::max({reach, placed[k].y.length(), placed[k].x.length()});
        lowest = bends ? std::min(lowest, inst.offset) : inst.offset;
        bends = true;
    }
    const DistanceFieldPtr field = bends && skin ? collisionField(scalp, std::max(lowest, 0.0f), 2.0f * reach) : nullptr;
    // The skin and the field the bend samples (its offset and reach are every scale's: another
    // scale's change makes another field, and a kept scale bent on the last one is not this one's).
    const std::uint64_t skinKey = skin ? hashFloat(hashFloat(skin->surfaceHash(), std::max(lowest, 0.0f)), 2.0f * reach) : 0;
    const StrandColorReader colors(strands);
    const ScaleMesh* last = last_.get();
    std::vector<std::uint64_t> keys(count, 0);
    std::vector<char> made(count, 0);  // 1 kept from the last build, 2 bent now
    // For the stacking: each vertex's height above the skin, and each scale lying on the skin.
    std::vector<float> lift(vertices, 0.0f);
    std::vector<StackScale> stackScales(count);
    // What `tile` counts in: the typical plate's height over its length (the median of the scales
    // on the skin), the same for every scale, so tile turns them all by one angle. Each by its own,
    // a narrow scale (its height follows its breadth) rose a few degrees where a broad one rose
    // twenty. In steps of 1% (a dab that moves the median a little turns none of them).
    float tileRatio = -1.0f;
    {
        std::vector<float> ratios;
        ratios.reserve(count);
        for (std::size_t k = 0; k < count; ++k) {
            const InstanceSet::Instance& inst = set->instances[placed[k].index];
            if (!inst.onSkin) continue;
            const Proto& proto = protoFor(placed[k]);
            const float length = proto.length * placed[k].y.length(), height = proto.height * placed[k].z.length();
            if (length > 0.0f && height > 0.0f && std::isfinite(height / length)) ratios.push_back(height / length);
        }
        if (!ratios.empty()) {
            auto middle = ratios.begin() + static_cast<std::ptrdiff_t>(ratios.size() / 2);
            std::nth_element(ratios.begin(), middle, ratios.end());
            tileRatio = pm::exp(std::round(pm::log(*middle) * 100.0f) / 100.0f);
        }
    }
    const bool keptBent = last && bent_.size() == last->points.size() && lift_.size() == last->points.size() &&
                          bentNormals_.size() == last->points.size() && bentTangents_.size() == last->points.size();

    parallelFor(0, count, [&](std::size_t k) {
        const InstanceSet::Placed& p = placed[k];
        const InstanceSet::Instance& inst = set->instances[p.index];
        const Proto& proto = protoFor(p);
        ScaleMesh::Scale& sc = mesh->scales[k];
        sc.id = p.id;
        sc.strand = inst.strand;
        sc.index = p.index;
        sc.prototype = p.prototype;
        sc.variant = inst.variant;
        sc.material = inst.material;
        sc.random = unitFloat(hash64(p.id ^ 0x5CA1E5EEDull));
        const auto found = strandIndex.find(inst.strand);
        const std::size_t s = found != strandIndex.end() ? found->second : 0;
        StrandRoot root = found != strandIndex.end() ? strands.roots()[s] : StrandRoot{};
        if (found == strandIndex.end()) {
            const auto anchored = anchorRoots.find(inst.strand);
            if (anchored != anchorRoots.end()) root = anchored->second;
        }
        if (skin && skin->contains(root)) sc.rootUv = skin->uvAt(root);
        // Bent along its strand (not a scale): its frame where it sits, no tilt, raise or bend
        // onto the skin; its vertices laid along the strand below.
        const bool deformed = !inst.onSkin && inst.deform;
        const float strandLength =
            found != strandIndex.end() && strands.strandPointCount(s) > 1 ? arcLength(strands.strandPoints(s), strands.strandPointCount(s)) : 0.0f;
        sc.color = colors.at(s, deformed && strandLength > 0.0f ? p.distance / strandLength : 0.0f);
        // The frame: the tip turned up about +X at the base by the lift, and by as much again as
        // raises it `tile` of the plate's height (onto the next scale's base); raised off the skin
        // by the offset and a little of its own (stack: its own height, so overlapping scales
        // never share a depth).
        const float yLength = p.y.length(), zLength = p.z.length();
        const Vec3f normal = zLength > 0.0f ? p.z / zLength : Vec3f{0, 0, 1};
        const Vec3f along = yLength > 0.0f ? p.y / yLength : Vec3f{0, 1, 0};
        const float plateLength = proto.length * yLength, plateHeight = proto.height * zLength;
        const float tileAngle = tileRatio > 0.0f     ? pm::atan(std::max(inst.tile, 0.0f) * tileRatio)
                                : plateLength > 0.0f ? pm::atan2(std::max(inst.tile, 0.0f) * plateHeight, plateLength)
                                                     : 0.0f;
        // (A scale that stacks takes its lift after it settles over those under it: stackOverlapping.)
        const bool stacks = !sc.quad && inst.onSkin && !deformed && proto.mesh;
        const float angle = deformed ? 0.0f : (stacks ? 0.0f : inst.lift) + tileAngle;
        const float ca = pm::cos(angle), sa = pm::sin(angle);
        const Vec3f yDir = along * ca + normal * sa, zDir = normal * ca - along * sa;
        // (A deformed instance's offset is in its origin already: off the strand along +X.)
        const float raise =
            deformed ? 0.0f : inst.offset + std::max(inst.stack, 0.0f) * plateHeight * unitFloat(hash64(p.id ^ 0x57AC4ull));
        sc.x = p.x;
        sc.y = yDir * yLength;
        sc.z = zDir * zLength;
        sc.origin = p.origin + normal * raise;
        {
            StackScale& st = stackScales[k];
            st.stacks = stacks;
            st.lift = stacks ? inst.lift : 0.0f;
            st.maxTilt = inst.maxTilt;
            st.handPlaced = inst.handPlaced;
            st.placedTilt = inst.placedTilt;
            st.root = p.origin;
            st.normal = normal;
            const Vec3f across = p.x - normal * p.x.dot(normal);
            st.across = across.length() > 1e-12f ? across.normalized() : anyPerpendicular(normal).normalized();
            st.along = normal.cross(st.across);
            st.plateHeight = plateHeight;
            st.plateLength = plateLength;
            st.floor = std::max(inst.offset, 0.0f);
        }
        const bool bend = !sc.quad && inst.onSkin && inst.conform && skin;
        const bool follow = !sc.quad && inst.onSkin && inst.followStrand && found != strandIndex.end() && strands.strandPointCount(s) > 1;
        const bool alongStrand = !sc.quad && deformed && found != strandIndex.end() && strands.strandPointCount(s) > 1;
        // What the bent vertices come from: kept from the last build when it is all the same (and,
        // following the strand, the strand the same).
        std::uint64_t key = hashCombine(hashCombine(hash64(proto.signature), skinKey),
                                        (sc.quad ? 1u : 0u) | (bend ? 2u : 0u) | (follow ? 4u : 0u) |
                                            (alongStrand ? 8u + 16u * inst.deformAxis : 0u));
        for (const Vec3f& v : {sc.x, sc.y, sc.z, sc.origin, normal}) key = hashFloat(hashFloat(hashFloat(key, v.x), v.y), v.z);
        key = hashFloat(hashFloat(key, inst.offset), stacks ? inst.lift : 0.0f);
        if (stacks && inst.maxTilt != 0.7f) key = hashFloat(key, inst.maxTilt);
        if (stacks && inst.handPlaced) key = hashFloat(hashCombine(key, 0x4A9Du), inst.placedTilt);
        if (alongStrand) key = hashFloat(key, p.distance);
        if (follow || alongStrand) {
            const Vec3f* pts = strands.strandPoints(s);
            for (std::size_t i = 0; i < strands.strandPointCount(s); ++i) {
                key = hashFloat(hashFloat(hashFloat(key, pts[i].x), pts[i].y), pts[i].z);
            }
        }
        keys[k] = key;
        const std::size_t v0 = sc.firstVertex;
        // Triangles and uvs (their prototype's, offset to the scale's first vertex).
        if (sc.quad) {
            const std::uint32_t b = sc.firstVertex;
            const std::uint32_t quadTriangles[6] = {b, b + 1, b + 2, b, b + 2, b + 3};
            std::copy(quadTriangles, quadTriangles + 6, mesh->triangles.begin() + static_cast<std::ptrdiff_t>(sc.firstTriangle) * 3);
            const std::array<float, 2> quadUvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            for (std::size_t v = 0; v < 4; ++v) mesh->uvs[v0 + v] = quadUvs[v];
        } else {
            const std::vector<std::uint32_t>& tris = proto.mesh->triangles;
            for (std::size_t t = 0; t < tris.size(); ++t) mesh->triangles[sc.firstTriangle * 3 + t] = sc.firstVertex + tris[t];
            const bool uvs = proto.mesh->uvs.size() == proto.mesh->points.size();
            for (std::size_t v = 0; v < sc.vertexCount; ++v) mesh->uvs[v0 + v] = uvs ? proto.mesh->uvs[v] : std::array<float, 2>{0, 0};
        }
        // Colors along the strand, base to tip (bent along it: where each vertex lies on it).
        for (std::size_t v = 0; v < sc.vertexCount; ++v) {
            float t = sc.quad ? (v < 2 ? 0.0f : 1.0f) : (proto.mesh->points[v].y - proto.minY) / proto.length;
            if (deformed && strandLength > 0.0f) {
                const float along = sc.quad ? (v < 2 ? 0.0f : 1.0f) : deformRoles(proto.mesh->points[v], inst.deformAxis).y;
                t = (p.distance + along * yLength) / strandLength;
            }
            mesh->colors[v0 + v] = colors.at(s, t);
        }
        if (keptBent) {
            auto it = kept_.find(p.id);
            if (it != kept_.end() && it->second.key == key && it->second.vertexCount == sc.vertexCount) {
                const std::size_t from = it->second.firstVertex;
                // As bent, before the stacking (which every build does again: a neighbour may have moved).
                std::copy_n(bent_.begin() + static_cast<std::ptrdiff_t>(from), sc.vertexCount, mesh->points.begin() + static_cast<std::ptrdiff_t>(v0));
                std::copy_n(lift_.begin() + static_cast<std::ptrdiff_t>(from), sc.vertexCount, lift.begin() + static_cast<std::ptrdiff_t>(v0));
                std::copy_n(bentNormals_.begin() + static_cast<std::ptrdiff_t>(from), sc.vertexCount, mesh->normals.begin() + static_cast<std::ptrdiff_t>(v0));
                std::copy_n(bentTangents_.begin() + static_cast<std::ptrdiff_t>(from), sc.vertexCount, mesh->tangents.begin() + static_cast<std::ptrdiff_t>(v0));
                made[k] = 1;
                return;
            }
        }
        if (sc.quad) {
            const Vec3f corners[4] = {sc.x * -0.5f, sc.x * 0.5f, sc.x * 0.5f + sc.y, sc.x * -0.5f + sc.y};
            for (std::size_t v = 0; v < 4; ++v) {
                mesh->points[v0 + v] = sc.origin + corners[v];
                mesh->normals[v0 + v] = zDir;
                mesh->tangents[v0 + v] = yDir;
            }
            return;
        }
        // Normals through the inverse transpose of the (right-angled, scaled) frame.
        auto inverseSquared = [](const Vec3f& a) {
            const float l2 = a.dot(a);
            return l2 > 1e-30f ? a / l2 : a;
        };
        const Vec3f nx = inverseSquared(sc.x), ny = inverseSquared(sc.y), nz = inverseSquared(sc.z);
        const float searchRadius = 2.0f * std::max(plateLength, sc.x.length()) + raise;
        if (bend || follow || alongStrand) made[k] = 2;
        // Following the strand: its curve over the plate's length, the width axis carried along.
        std::unique_ptr<StrandSpine> spine;
        if (follow) spine = std::make_unique<StrandSpine>(strands.strandPoints(s), strands.strandPointCount(s), p.x);
        const float xLength = std::max(sc.x.length(), 1e-12f), yScale = std::max(yLength, 1e-12f),
                    zScale = std::max(zLength, 1e-12f);
        if (alongStrand) {
            // Each vertex at its place along the prototype's long axis laid onto the strand from
            // where the instance sits, across it in the strand's frame there: the width axis
            // carried along the strand (no twist), turned to the instance's +X where it sits.
            const StrandSpine spine(strands.strandPoints(s), strands.strandPointCount(s), p.x);
            Vec3f c0, t0, x0;
            spine.at(p.distance, &c0, &t0, &x0, true);
            const Vec3f want = (p.x - t0 * p.x.dot(t0)).length() > 1e-12f ? (p.x - t0 * p.x.dot(t0)).normalized() : x0;
            const float twist = pm::atan2(x0.cross(want).dot(t0), x0.dot(want));
            const float offsetAcross = inst.offset;
            for (std::size_t v = 0; v < sc.vertexCount; ++v) {
                const Vec3f q = deformRoles(proto.mesh->points[v], inst.deformAxis);
                const Vec3f m = deformRoles(proto.mesh->normals[v], inst.deformAxis);
                Vec3f c, t, bx;
                spine.at(p.distance + q.y * yLength, &c, &t, &bx, true);
                bx = rotateAxisAngle(bx, t, twist);
                const Vec3f up = bx.cross(t);
                mesh->points[v0 + v] = c + bx * (q.x * xLength + offsetAcross) + up * (q.z * zLength);
                Vec3f n = bx * (m.x / xLength) + t * (m.y / yScale) + up * (m.z / zScale);
                mesh->normals[v0 + v] = n.length() > 1e-12f ? n.normalized() : up;
                mesh->tangents[v0 + v] = t;
            }
            return;
        }
        // The skin at a point on the root's tangent plane, along the normal (false: none found).
        // The field's direction is the skin's normal where the point is over the skin; off an open
        // edge it points away from the edge, across (a point laid along it lands on the edge: the
        // plate crushed onto it), so the mesh answers there.
        auto skinUnder = [&](const Vec3f& onPlane, Vec3f* surface, Vec3f* surfaceNormal) {
            float height = 0.0f;
            if (field && field->sample(onPlane, &height, surfaceNormal) && surfaceNormal->length() > 1e-6f &&
                surfaceNormal->normalized().dot(normal) > kFieldTrust) {
                *surface = onPlane - *surfaceNormal * height;
                *surfaceNormal = surfaceNormal->normalized();
                return true;
            }
            const SurfacePoint sp = skin->closestPoint(onPlane, searchRadius);
            if (sp.root.face < 0 || !(sp.normal.length() > 1e-6f)) return false;
            // Past an open edge the closest point is on the edge: the skin carried on along its
            // slope there (the part of the point across it kept), so the plate hangs over the edge
            // whole. Over the skin that part is nothing.
            *surfaceNormal = sp.normal.normalized();
            const Vec3f d = onPlane - sp.position;
            *surface = sp.position + (d - *surfaceNormal * d.dot(*surfaceNormal));
            return true;
        };
        // The skin under the plate smoothed: its height over the root's tangent plane a quadratic
        // (the body's curve under it), fitted to the skin at a grid over the plate's footprint. Laid
        // onto the skin point by point, a plate took every crease and vein of a sculpted skin and
        // came out crumpled; on the smooth skin under it, it bends with the body only (a bump
        // standing out of it still pushes it out: pushOutOf).
        const Vec3f e1 = anyPerpendicular(normal).normalized(), e2 = normal.cross(e1);
        double fit[6] = {0, 0, 0, 0, 0, 0};
        float fitU = 0.0f, fitV = 0.0f, fitSize = 1.0f;
        bool smooth = false;
        if (bend) {
            float u0 = std::numeric_limits<float>::infinity(), u1 = -u0, w0 = u0, w1 = -u0;
            for (std::size_t v = 0; v < sc.vertexCount; ++v) {
                const Vec3f q = proto.mesh->points[v] - proto.base;
                const Vec3f d = sc.origin + sc.x * q.x + sc.y * q.y + sc.z * q.z - p.origin;
                u0 = std::min(u0, d.dot(e1));
                u1 = std::max(u1, d.dot(e1));
                w0 = std::min(w0, d.dot(e2));
                w1 = std::max(w1, d.dot(e2));
            }
            fitU = 0.5f * (u0 + u1);
            fitV = 0.5f * (w0 + w1);
            fitSize = std::max({0.5f * (u1 - u0), 0.5f * (w1 - w0), 1e-6f});
            constexpr int kFitGrid = 7;
            double ata[6][7] = {};
            int samples = 0;
            for (int i = 0; i < kFitGrid; ++i) {
                for (int j = 0; j < kFitGrid; ++j) {
                    const float a = -1.0f + 2.0f * static_cast<float>(i) / (kFitGrid - 1), b = -1.0f + 2.0f * static_cast<float>(j) / (kFitGrid - 1);
                    const Vec3f onPlane = p.origin + e1 * (fitU + a * fitSize) + e2 * (fitV + b * fitSize);
                    Vec3f surface, surfaceNormal;
                    if (!skinUnder(onPlane, &surface, &surfaceNormal)) continue;
                    const double row[6] = {1.0, a, b, double(a) * a, double(a) * b, double(b) * b};
                    const double h = (surface - p.origin).dot(normal);
                    for (int r = 0; r < 6; ++r) {
                        for (int c = 0; c < 6; ++c) ata[r][c] += row[r] * row[c];
                        ata[r][6] += row[r] * h;
                    }
                    ++samples;
                }
            }
            // Solved (Gaussian elimination, partial pivoting); too few samples: point by point.
            smooth = samples >= 12;
            for (int c = 0; c < 6 && smooth; ++c) {
                int pivot = c;
                for (int r = c + 1; r < 6; ++r) {
                    if (std::abs(ata[r][c]) > std::abs(ata[pivot][c])) pivot = r;
                }
                if (std::abs(ata[pivot][c]) < 1e-12) {
                    smooth = false;
                    break;
                }
                for (int k2 = 0; k2 < 7; ++k2) std::swap(ata[c][k2], ata[pivot][k2]);
                for (int r = 0; r < 6; ++r) {
                    if (r == c) continue;
                    const double f = ata[r][c] / ata[c][c];
                    for (int k2 = c; k2 < 7; ++k2) ata[r][k2] -= f * ata[c][k2];
                }
            }
            if (smooth) {
                for (int c = 0; c < 6; ++c) fit[c] = ata[c][6] / ata[c][c];
            }
        }
        for (std::size_t v = 0; v < sc.vertexCount; ++v) {
            const Vec3f q = proto.mesh->points[v] - proto.base;  // from its base
            const Vec3f& m = proto.mesh->normals[v];
            Vec3f w = sc.origin + sc.x * q.x + sc.y * q.y + sc.z * q.z;
            Vec3f n = nx * m.x + ny * m.y + nz * m.z;
            n = n.length() > 1e-12f ? n.normalized() : zDir;
            Vec3f tangent = yDir;
            float lifted = (w - p.origin).dot(normal);  // its height above the skin (the stacking's)
            if (bend) {
                // Its height above the root's tangent plane (the skin under the base), kept above
                // the skin under it: the point on the plane laid onto the surface along the normal,
                // raised as high again, never below the offset.
                const Vec3f base = p.origin;
                const float h = (w - base).dot(normal);
                const Vec3f onPlane = w - normal * h;
                Vec3f surfaceNormal;
                Vec3f surface;
                bool hit = false;
                if (smooth) {
                    const Vec3f d = onPlane - base;
                    const double a = (d.dot(e1) - fitU) / fitSize, b = (d.dot(e2) - fitV) / fitSize;
                    const double f = fit[0] + fit[1] * a + fit[2] * b + fit[3] * a * a + fit[4] * a * b + fit[5] * b * b;
                    const double fa = (fit[1] + 2.0 * fit[3] * a + fit[4] * b) / fitSize, fb = (fit[2] + fit[4] * a + 2.0 * fit[5] * b) / fitSize;
                    surface = onPlane + normal * static_cast<float>(f);
                    surfaceNormal = normal - e1 * static_cast<float>(fa) - e2 * static_cast<float>(fb);
                    hit = true;
                } else {
                    hit = skinUnder(onPlane, &surface, &surfaceNormal);
                }
                if (hit && surfaceNormal.length() > 1e-6f) {
                    surfaceNormal = surfaceNormal.normalized();
                    // (h counts the raise already: the offset and stack above the root.)
                    w = surface + surfaceNormal * std::max(h, inst.offset);
                    n = rotateOnto(normal, surfaceNormal, n);
                    tangent = rotateOnto(normal, surfaceNormal, tangent);
                    lifted = std::max(h, inst.offset);
                }
            }
            if (follow) {
                // The same vertex about the strand's curve where it is along the plate (tangent for
                // +Y, the carried width axis for +X, their normal for +Z, raised as on the skin),
                // blended in from the base: flat on the skin there, all the strand's past kStrandBase.
                Vec3f c, t, bx;
                spine->at(q.y * yLength, &c, &t, &bx);
                const Vec3f up = bx.cross(t);
                const Vec3f onStrand = c + bx * (q.x * xLength) + up * (q.z * zLength + raise);
                Vec3f strandNormal = bx * (m.x / xLength) + t * (m.y / yScale) + up * (m.z / zScale);
                strandNormal = strandNormal.length() > 1e-12f ? strandNormal.normalized() : up;
                const float f = std::clamp(q.y / (proto.length * kStrandBase), 0.0f, 1.0f);
                const float b = f * f * (3.0f - 2.0f * f);
                w = w * (1.0f - b) + onStrand * b;
                const Vec3f nb = n * (1.0f - b) + strandNormal * b, tb = tangent * (1.0f - b) + t * b;
                n = nb.length() > 1e-12f ? nb.normalized() : strandNormal;
                tangent = tb.length() > 1e-12f ? tb.normalized() : t;
                lifted = lifted * (1.0f - b) + (onStrand - p.origin).dot(normal) * b;
            }
            if (bend) {
                // Never inside: a point the bend left under the offset (a fold, a crease) is pushed out.
                pushOutOf(*skin, field.get(), w, std::max(inst.offset, 0.0f), std::max(plateLength, 1e-6f), searchRadius);
                lifted = std::max(lifted, std::max(inst.offset, 0.0f));
            }
            lift[v0 + v] = lifted;
            mesh->points[v0 + v] = w;
            mesh->normals[v0 + v] = n;
            mesh->tangents[v0 + v] = tangent;
        }
    }, 16);

    // The scales as bent (before the stacking), what the next build keeps them from; then stacked:
    // overlapping scales one over another, never through. The same scales the same as the last
    // build (every one kept, in the same order) stack the same: the last build's points.
    std::uint64_t layout = hash64(count);
    for (std::size_t k = 0; k < count; ++k) layout = hashCombine(hashCombine(layout, mesh->scales[k].id), keys[k]);
    std::vector<Vec3f> bent = mesh->points, bentNormals = mesh->normals, bentTangents = mesh->tangents;
    const bool sameLayout = last && layout == layout_ && last->points.size() == mesh->points.size() &&
                            std::all_of(made.begin(), made.end(), [](char m) { return m == 1; });
    if (sameLayout) {
        mesh->points = last->points;
        mesh->normals = last->normals;
        mesh->tangents = last->tangents;
        for (std::size_t k = 0; k < count; ++k) {
            ScaleMesh::Scale& sc = mesh->scales[k];
            const ScaleMesh::Scale& was = last->scales[k];
            sc.x = was.x;
            sc.y = was.y;
            sc.z = was.z;
            sc.origin = was.origin;
        }
    } else {
        // Scales placed by hand: the scattered ones stacked as they lie without them (every one,
        // those that make room for them too: none moves for them), then each placed one laid at
        // the angle those around it took (within its length of its root), turned up by its own
        // tilt, where those that make room for it were. Stacked among them (over and under them),
        // a placed scale disturbed those over it, and they the ones over them, far up the flow.
        std::vector<std::size_t> hand;
        for (std::size_t k = 0; k < count; ++k) {
            if (stackScales[k].stacks && stackScales[k].handPlaced) hand.push_back(k);
        }
        if (hand.empty()) {
            stackOverlapping(*mesh, stackScales, lift);
        } else {
            std::vector<StackScale> scattered = stackScales, placedOnes = stackScales;
            for (const std::size_t k : hand) scattered[k].stacks = false;
            for (std::size_t k = 0; k < count; ++k) placedOnes[k].stacks = placedOnes[k].stacks && placedOnes[k].handPlaced;
            std::vector<float> angles;
            stackOverlapping(*mesh, scattered, lift, &angles);
            for (const std::size_t k : hand) {
                StackScale& st = placedOnes[k];
                const float reach = std::max(st.plateLength, 1e-6f);
                double sum = 0.0;
                int around = 0;
                for (std::size_t j = 0; j < count; ++j) {
                    if (!scattered[j].stacks || (scattered[j].root - st.root).length() > reach) continue;
                    sum += angles[j];
                    ++around;
                }
                st.fixedTilt = around > 0 ? static_cast<float>(sum / around) + st.placedTilt : st.lift;
            }
            stackOverlapping(*mesh, placedOnes, lift);
        }
    }
    bent_ = std::move(bent);
    bentNormals_ = std::move(bentNormals);
    bentTangents_ = std::move(bentTangents);
    lift_ = std::move(lift);
    layout_ = layout;

    // Keep each scale's vertices for the next build.
    kept_.clear();
    kept_.reserve(count);
    for (std::size_t k = 0; k < count; ++k) {
        const ScaleMesh::Scale& sc = mesh->scales[k];
        kept_[sc.id] = Kept{keys[k], sc.firstVertex, sc.vertexCount};
        stats_.quads += sc.quad ? 1 : 0;
        stats_.kept += made[k] == 1 ? 1 : 0;
        stats_.bent += made[k] == 2 ? 1 : 0;
    }
    stats_.scales = count;
    last_ = mesh;
    // The scattered scales that made room for placed ones left out (last_ keeps them: what the
    // next build keeps its scales from).
    std::shared_ptr<ScaleMesh> shown = mesh;
    {
        std::vector<char> drop(count, 0);
        bool any = false;
        for (std::size_t k = 0; k < count; ++k) {
            const std::size_t index = mesh->scales[k].index;
            drop[k] = index < set->instances.size() && set->instances[index].makesRoom ? 1 : 0;
            any = any || drop[k];
        }
        if (any) shown = std::make_shared<ScaleMesh>(withoutScales(*mesh, drop));
    }
    if (cells && !cells->scales.empty()) {
        // (last_ holds the plates alone: what the next build keeps them from.)
        auto both = shown == mesh ? std::make_shared<ScaleMesh>(*mesh) : shown;
        appendScales(*both, *cells);
        stats_.scales += cells->scales.size();
        return both;
    }
    return shown;
}

std::shared_ptr<const ScaleMesh> buildScaleMesh(const StrandSet& strands, const std::shared_ptr<const ScalpMesh>& scalp,
                                                const PrototypeLookup& prototypes, const ScaleMeshOptions& options) {
    ScaleMeshBuilder builder;
    return builder.build(strands, scalp, prototypes, options);
}

}  // namespace groomlab
