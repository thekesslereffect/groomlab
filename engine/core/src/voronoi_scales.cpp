// SPDX-License-Identifier: Apache-2.0
#include "groomlab/voronoi_scales.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <tuple>
#include <unordered_map>

#include "groomlab/frames.h"
#include "groomlab/noise.h"
#include "groomlab/parallel.h"
#include "groomlab/plate_uvs.h"
#include "groomlab/point_index.h"
#include "groomlab/random.h"
#include "groomlab/scalp_mesh.h"

namespace groomlab {

namespace {

constexpr float kPi = 3.14159265f;
// Neighbours each cell is cut against: enough for a cell among others of very different sizes.
constexpr std::size_t kNeighbors = 24;
// A neighbour whose normal turns from the site's more than this (its cosine) is across a thin part
// of the skin (an ear, a fin), never sharing an edge.
constexpr float kFacing = 0.3f;
// Corners: an edge shorter than this of the cell's radius (times the corners) is merged into a corner.
constexpr float kShortEdge = 0.35f;
// bulgeLean 1 tilts a scale this far (radians) down the flow, about its foot: nearly lying on the skin.
constexpr float kMostTilt = 80.0f * 3.14159265f / 180.0f;
// The underside's inset loop: this share of the way in from its edge.
constexpr float kUnderInset = 0.05f;

using P2 = std::array<float, 2>;
using Poly = std::vector<P2>;

// The rotation taking unit vector a onto unit vector b, applied to v.
Vec3f turnOnto(const Vec3f& a, const Vec3f& b, const Vec3f& v) {
    const float c = a.dot(b);
    if (c > 1.0f - 1e-7f) return v;
    if (c < -1.0f + 1e-6f) {
        const Vec3f k = anyPerpendicular(a).normalized();
        return k * (2.0f * k.dot(v)) - v;
    }
    const Vec3f k = a.cross(b);
    return v * c + k.cross(v) + k * (k.dot(v) / (1.0f + c));
}

float& component(Vec3f& v, int axis) { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }
float component(const Vec3f& v, int axis) { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }
Vec3f mirror(Vec3f v, int axis) {
    component(v, axis) = -component(v, axis);
    return v;
}

// A cell's site: where it is, the skin's normal there, the flow on the skin (unit), and which input
// (cells[cell]) it takes its strand and settings from. A mirrored site follows its partner.
struct Site {
    Vec3f p, n, along;
    std::size_t cell = 0;
    std::uint64_t id = 0;
    float spacing = 1.0f;  // the distance to its neighbours it asks for (its size times the strands')
    std::int64_t partner = -1;
    bool centered = false;
    bool row = false;  // one of a row along a part (kept however near its row's others)
    std::int32_t line = -1;  // a row's part (in InstanceSet::cellWalls)
    Vec3f across() const { return along.cross(n); }
};

// The flow laid onto the plane of normal n (another direction on it when it lies along n).
Vec3f onPlane(const Vec3f& v, const Vec3f& n) {
    const Vec3f t = v - n * v.dot(n);
    return t.length() > 1e-12f ? t.normalized() : anyPerpendicular(n).normalized();
}

// Keeps the part of convex polygon `poly` where a . x <= c.
void clip(Poly& poly, float ax, float ay, float c, Poly& scratch) {
    scratch.clear();
    const std::size_t n = poly.size();
    for (std::size_t k = 0; k < n; ++k) {
        const P2& a = poly[k];
        const P2& b = poly[(k + 1) % n];
        const float da = ax * a[0] + ay * a[1] - c, db = ax * b[0] + ay * b[1] - c;
        if (da <= 0.0f) scratch.push_back(a);
        if ((da < 0.0f && db > 0.0f) || (da > 0.0f && db < 0.0f)) {
            const float u = da / (da - db);
            scratch.push_back({a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u});
        }
    }
    poly.swap(scratch);
}

// Whether the segment from the origin to q crosses segment a-b.
bool crosses(const P2& q, const P2& a, const P2& b) {
    auto orient = [](const P2& p, const P2& r, const P2& s) { return (r[0] - p[0]) * (s[1] - p[1]) - (r[1] - p[1]) * (s[0] - p[0]); };
    const P2 o{0.0f, 0.0f};
    return ((orient(a, b, o) > 0.0f) != (orient(a, b, q) > 0.0f)) && ((orient(o, q, a) > 0.0f) != (orient(o, q, b) > 0.0f));
}

// Whether segments p0-p1 and a-b cross (touching at an end: no).
bool segmentsCross(const P2& p0, const P2& p1, const P2& a, const P2& b) {
    auto orient = [](const P2& p, const P2& r, const P2& s) { return (r[0] - p[0]) * (s[1] - p[1]) - (r[1] - p[1]) * (s[0] - p[0]); };
    const float d1 = orient(a, b, p0), d2 = orient(a, b, p1), d3 = orient(p0, p1, a), d4 = orient(p0, p1, b);
    return d1 != 0.0f && d2 != 0.0f && d3 != 0.0f && d4 != 0.0f && ((d1 > 0.0f) != (d2 > 0.0f)) && ((d3 > 0.0f) != (d4 > 0.0f));
}

// Where the ray from the origin along u crosses segment a-b (its distance), if it does.
bool rayHits(const P2& u, const P2& a, const P2& b, float* at) {
    const float ex = b[0] - a[0], ey = b[1] - a[1];
    const float den = u[0] * ey - u[1] * ex;
    if (std::abs(den) < 1e-20f) return false;
    const float r = (a[0] * ey - a[1] * ex) / den;
    const float w = (a[0] * u[1] - a[1] * u[0]) / den;
    if (!(r > 0.0f) || w < 0.0f || w > 1.0f) return false;
    *at = r;
    return true;
}

// What of convex polygon `poly` (holding the origin) the origin sees past the segments `walls`:
// along every direction out of it, up to the nearer of the polygon's edge and the first wall. Exact:
// between the directions of the polygon's corners and the walls' ends, each piece of the outline is
// one edge's or one wall's. Walls through the origin (nearer it than `least`) are left out.
void seenFromOrigin(Poly& poly, const std::vector<std::array<P2, 2>>& walls, float least, Poly& scratch) {
    const std::size_t n = poly.size();
    if (n < 3 || walls.empty()) return;
    auto cross = [](float ax, float ay, float bx, float by) { return ax * by - ay * bx; };
    // Walls that reach into the polygon (nearer the origin than its farthest corner).
    float far2 = 0.0f;
    for (const P2& p : poly) far2 = std::max(far2, p[0] * p[0] + p[1] * p[1]);
    std::vector<std::array<P2, 2>> near;
    for (const auto& w : walls) {
        const float ex = w[1][0] - w[0][0], ey = w[1][1] - w[0][1];
        const float e2 = ex * ex + ey * ey;
        if (e2 <= 0.0f) continue;
        const float u = std::clamp(-(w[0][0] * ex + w[0][1] * ey) / e2, 0.0f, 1.0f);
        const float fx = w[0][0] + ex * u, fy = w[0][1] + ey * u;
        const float d2 = fx * fx + fy * fy;
        if (d2 >= far2 || d2 < least * least) continue;
        near.push_back(w);
    }
    if (near.empty()) return;
    std::vector<float> angles;
    angles.reserve(n + 2 * near.size());
    for (const P2& p : poly) angles.push_back(std::atan2(p[1], p[0]));
    for (const auto& w : near) {
        angles.push_back(std::atan2(w[0][1], w[0][0]));
        angles.push_back(std::atan2(w[1][1], w[1][0]));
    }
    // Where a wall crosses an edge or another wall, the nearer one changes: there too.
    auto crossing = [&](const P2& a, const P2& b, const P2& c, const P2& d) {
        const float rx = b[0] - a[0], ry = b[1] - a[1], sx = d[0] - c[0], sy = d[1] - c[1];
        const float den = cross(rx, ry, sx, sy);
        if (std::abs(den) < 1e-20f) return;
        const float t = cross(c[0] - a[0], c[1] - a[1], sx, sy) / den, u = cross(c[0] - a[0], c[1] - a[1], rx, ry) / den;
        if (t <= 0.0f || t >= 1.0f || u <= 0.0f || u >= 1.0f) return;
        angles.push_back(std::atan2(a[1] + ry * t, a[0] + rx * t));
    };
    for (std::size_t w = 0; w < near.size(); ++w) {
        for (std::size_t e = 0; e < n; ++e) crossing(near[w][0], near[w][1], poly[e], poly[(e + 1) % n]);
        for (std::size_t o = w + 1; o < near.size(); ++o) crossing(near[w][0], near[w][1], near[o][0], near[o][1]);
    }
    std::sort(angles.begin(), angles.end());
    std::vector<float> events;
    for (const float a : angles) {
        if (events.empty() || a - events.back() > 1e-6f) events.push_back(a);
    }
    if (events.size() > 1 && events.front() + 2.0f * kPi - events.back() <= 1e-6f) events.pop_back();
    // Along direction (dx, dy): the distance to segment a-b (`within`: only on it) or its line.
    auto along = [&](const P2& a, const P2& b, float dx, float dy, bool within, float* t) {
        const float ex = b[0] - a[0], ey = b[1] - a[1];
        const float den = cross(dx, dy, ex, ey);
        if (std::abs(den) < 1e-20f) return false;
        *t = cross(a[0], a[1], ex, ey) / den;
        if (*t <= 0.0f) return false;
        if (!within) return true;
        const float s = cross(a[0], a[1], dx, dy) / den;
        return s >= -1e-5f && s <= 1.0f + 1e-5f;
    };
    scratch.clear();
    const std::size_t m = events.size();
    for (std::size_t k = 0; k < m; ++k) {
        const float a0 = events[k];
        const float a1 = k + 1 < m ? events[k + 1] : events[0] + 2.0f * kPi;
        const float mid = 0.5f * (a0 + a1);
        const float mx = std::cos(mid), my = std::sin(mid);
        // The nearest of the polygon's edges and the walls in the middle of this span.
        float best = std::numeric_limits<float>::max();
        P2 a{}, b{};
        float t = 0.0f;
        for (std::size_t e = 0; e < n; ++e) {
            if (along(poly[e], poly[(e + 1) % n], mx, my, true, &t) && t < best) {
                best = t;
                a = poly[e];
                b = poly[(e + 1) % n];
            }
        }
        for (const auto& w : near) {
            if (along(w[0], w[1], mx, my, true, &t) && t < best) {
                best = t;
                a = w[0];
                b = w[1];
            }
        }
        if (best == std::numeric_limits<float>::max()) continue;
        for (const float at : {a0, a1}) {
            const float dx = std::cos(at), dy = std::sin(at);
            float r = best;
            if (!along(a, b, dx, dy, false, &r)) r = best;
            const P2 p{dx * r, dy * r};
            if (!scratch.empty()) {
                const P2& q = scratch.back();
                if (std::abs(q[0] - p[0]) + std::abs(q[1] - p[1]) <= least) continue;
            }
            scratch.push_back(p);
        }
    }
    while (scratch.size() > 1 && std::abs(scratch.front()[0] - scratch.back()[0]) + std::abs(scratch.front()[1] - scratch.back()[1]) <= least) {
        scratch.pop_back();
    }
    poly.swap(scratch);
}

// The polygon's area and centroid (counter-clockwise: area > 0).
float areaOf(const Poly& poly, P2* centroid) {
    double a = 0.0, cx = 0.0, cy = 0.0;
    const std::size_t n = poly.size();
    for (std::size_t k = 0; k < n; ++k) {
        const P2& p = poly[k];
        const P2& q = poly[(k + 1) % n];
        const double cross = static_cast<double>(p[0]) * q[1] - static_cast<double>(q[0]) * p[1];
        a += cross;
        cx += (p[0] + q[0]) * cross;
        cy += (p[1] + q[1]) * cross;
    }
    a *= 0.5;
    if (centroid) {
        if (std::abs(a) > 1e-30) {
            *centroid = {static_cast<float>(cx / (6.0 * a)), static_cast<float>(cy / (6.0 * a))};
        } else {
            P2 m{0, 0};
            for (const P2& p : poly) {
                m[0] += p[0];
                m[1] += p[1];
            }
            if (n) *centroid = {m[0] / static_cast<float>(n), m[1] / static_cast<float>(n)};
        }
    }
    return static_cast<float>(a);
}

// The node's settings every cell of one node holds (cells of nodes alike tile together).
struct Settings {
    std::uint8_t type = 0;
    int axis = -1;
    float relax = 0.0f, stretch = 1.0f, wobble = 0.0f, centerLine = 0.0f;
    auto key() const { return std::make_tuple(type, axis, relax, stretch, wobble, centerLine); }
    bool operator<(const Settings& o) const { return key() < o.key(); }
};

class Tiling {
public:
    Tiling(const std::vector<InstanceSet::Placed>& cells, const InstanceSet& set, const ScalpMesh* skin, Settings settings,
           std::vector<std::size_t> members)
        : cells_(cells), set_(set), skin_(skin), settings_(settings) {
        // The strands' roots first: their spacing is size 1's.
        sites_.reserve(members.size());
        for (const std::size_t c : members) {
            const InstanceSet::Placed& p = cells[c];
            Site s;
            s.p = p.origin;
            s.n = p.z.length() > 0.0f ? p.z.normalized() : Vec3f{0, 0, 1};
            s.along = onPlane(p.y, s.n);
            s.cell = c;
            s.id = p.id;
            sites_.push_back(s);
        }
        measureSpacing();
        findBorder();
        findWalls();
        seed();
    }

    const std::vector<Site>& sites() const { return sites_; }
    const InstanceSet::Instance& instanceOf(const Site& s) const { return set_.instances[cells_[s.cell].index]; }
    float spacing() const { return spacing_; }

    // The cells' sites from the strands' roots, each strand's size its cells' spacing: candidates about
    // each root (more for a smaller size: about two per cell it asks for), on the skin and inside its
    // border, kept in a random order unless one kept is nearer than its spacing (a blue-noise sample:
    // size 2 makes a quarter of the cells, 0.5 four times as many, everywhere).
    void seed() {
        std::vector<Site> roots = std::move(sites_);
        sites_.clear();
        std::vector<Site> candidates;
        for (const Site& root : roots) {
            const float size = std::clamp(instanceOf(root).scale, kLeastSize, kMostSize);
            const int count = std::clamp(static_cast<int>(std::ceil(2.0f / (size * size))), 1, kMostCandidates);
            const float reach = 0.6f * spacing_;  // about a root's own share of the skin
            for (int j = 0; j < count; ++j) {
                Site c = root;
                c.spacing = size * spacing_;
                if (j > 0) {
                    c.id = hashCombine(root.id, static_cast<std::uint64_t>(j));
                    Rng rng(c.id ^ 0x5EED5ull);
                    const float r = reach * std::sqrt(rng.nextFloat()), a = 2.0f * kPi * rng.nextFloat();
                    c.p = root.p + root.across() * (r * std::cos(a)) + root.along * (r * std::sin(a));
                    if (!snapInside(c)) continue;  // off the skin's open edge
                }
                candidates.push_back(c);
            }
        }
        std::vector<std::size_t> order(candidates.size());
        for (std::size_t k = 0; k < order.size(); ++k) order[k] = k;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            const std::uint64_t ha = hash64(candidates[a].id ^ 0x0D3Dull), hb = hash64(candidates[b].id ^ 0x0D3Dull);
            return ha != hb ? ha < hb : a < b;
        });
        // The rows along the parts first (kept wherever they fit), then the candidates.
        const std::vector<Site> rows = partRows(roots);
        std::vector<const Site*> queue;
        queue.reserve(rows.size() + order.size());
        for (const Site& r : rows) queue.push_back(&r);
        for (const std::size_t k : order) queue.push_back(&candidates[k]);
        float most = 0.0f;
        for (const Site* c : queue) most = std::max(most, c->spacing);
        const float cell = std::max(kKeep * most * 0.5f, 1e-9f);
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> grid;
        auto keyOf = [&](std::int64_t x, std::int64_t y, std::int64_t z) {
            return hashCombine(hashCombine(hash64(static_cast<std::uint64_t>(x)), static_cast<std::uint64_t>(y)), static_cast<std::uint64_t>(z));
        };
        for (const Site* queued : queue) {
            const Site& c = *queued;
            const std::int64_t gx = static_cast<std::int64_t>(std::floor(c.p.x / cell)), gy = static_cast<std::int64_t>(std::floor(c.p.y / cell)),
                               gz = static_cast<std::int64_t>(std::floor(c.p.z / cell));
            bool clear = true;
            for (std::int64_t x = gx - 2; clear && x <= gx + 2; ++x) {
                for (std::int64_t y = gy - 2; clear && y <= gy + 2; ++y) {
                    for (std::int64_t z = gz - 2; clear && z <= gz + 2; ++z) {
                        const auto it = grid.find(keyOf(x, y, z));
                        if (it == grid.end()) continue;
                        for (const std::uint32_t o : it->second) {
                            const Site& kept = sites_[o];
                            const float apart = (c.row && kept.row ? kKeepRows : kKeep) * 0.5f * (c.spacing + kept.spacing);
                            if ((kept.p - c.p).dot(kept.p - c.p) < apart * apart && kept.n.dot(c.n) > kFacing) {
                                clear = false;
                                break;
                            }
                        }
                    }
                }
            }
            if (!clear) continue;
            grid[keyOf(gx, gy, gz)].push_back(static_cast<std::uint32_t>(sites_.size()));
            sites_.push_back(c);
        }
        // Back in a fixed order (the strands', then the candidates'): the same tiling every time.
        std::sort(sites_.begin(), sites_.end(), [](const Site& a, const Site& b) { return a.cell != b.cell ? a.cell < b.cell : a.id < b.id; });
        double sum = 0.0;
        for (const Site& c : sites_) sum += c.spacing;
        typicalSpacing_ = sites_.empty() ? spacing_ : static_cast<float>(sum / static_cast<double>(sites_.size()));
    }

    void symmetrize() {
        const int axis = settings_.axis;
        if (axis < 0 || axis > 2) return;
        std::vector<Site> out;
        out.reserve(sites_.size() * 2);
        std::vector<Site> sitting;  // the cells sitting on the plane so far
        auto symmetric = [&](const Site& s) {
            return unitFloat(hash64(s.id ^ 0x5E3317ull)) < std::clamp(instanceOf(s).affect, 0.0f, 1.0f);
        };
        // Site s moved onto the plane, unless one sitting there is too near it (false).
        auto sit = [&](Site& s) {
            component(s.p, axis) = 0.0f;
            snap(s);
            component(s.p, axis) = 0.0f;
            for (const Site& o : sitting) {
                const float apart = kKeep * 0.5f * (s.spacing + o.spacing);
                if ((o.p - s.p).dot(o.p - s.p) < apart * apart) return false;
            }
            s.centered = true;
            sitting.push_back(s);
            return true;
        };
        // centerLine 1: the line is cells sitting on it and nothing else, whatever their size. Every
        // cell near enough to the plane that its cell would reach it (within kLineReach of its
        // spacing) sits on it, nearest first, unless one sitting there already crowds it; then it
        // goes (within one spacing: it would squeeze in against the line), else it pairs across, a
        // spacing or more off the plane (a sitting cell between the two).
        whole_ = settings_.centerLine >= 1.0f - 1e-4f;
        std::vector<char> sits(sites_.size(), 0), drop(sites_.size(), 0);
        std::vector<Site> fillers;  // cells made to fill gaps in the row
        if (whole_) {
            std::vector<std::size_t> near;
            for (std::size_t i = 0; i < sites_.size(); ++i) {
                const Site& s = sites_[i];
                if (symmetric(s) && std::abs(component(s.p, axis)) < kLineReach * s.spacing) near.push_back(i);
            }
            std::sort(near.begin(), near.end(), [&](std::size_t a, std::size_t b) {
                const float da = std::abs(component(sites_[a].p, axis)) / sites_[a].spacing;
                const float db = std::abs(component(sites_[b].p, axis)) / sites_[b].spacing;
                return da != db ? da < db : sites_[a].id < sites_[b].id;
            });
            for (const std::size_t i : near) {
                Site moved = sites_[i];
                if (sit(moved)) {
                    sites_[i] = moved;
                    sits[i] = 1;
                } else if (std::abs(component(sites_[i].p, axis)) < kLinePairApart * sites_[i].spacing) {
                    drop[i] = 1;
                }
            }
            // Gaps left in the row (no cell happened near the plane there): a cell farther off whose
            // place on the line is nearer it than any sitting cell (it and its mirror would meet
            // there) sits on the line instead, nearest first.
            std::vector<std::size_t> rest;
            for (std::size_t i = 0; i < sites_.size(); ++i) {
                const Site& s = sites_[i];
                if (!sits[i] && !drop[i] && symmetric(s) && std::abs(component(s.p, axis)) < kLineFill * s.spacing) rest.push_back(i);
            }
            std::sort(rest.begin(), rest.end(), [&](std::size_t a, std::size_t b) {
                const float da = std::abs(component(sites_[a].p, axis)) / sites_[a].spacing;
                const float db = std::abs(component(sites_[b].p, axis)) / sites_[b].spacing;
                return da != db ? da < db : sites_[a].id < sites_[b].id;
            });
            Vec3f axisDir{0.0f, 0.0f, 0.0f};
            component(axisDir, axis) = 1.0f;
            for (const std::size_t i : rest) {
                const Site& s = sites_[i];
                const float off = std::max(std::abs(component(s.p, axis)), kLinePairApart * s.spacing);
                // The line about the place across from it (along the line on the skin), each point
                // looked at a little off the plane (kLineMargin of its spacing, toward it): nearer it
                // (as a pair would be, off the plane by `off`) than any sitting cell? Then the pair
                // would meet across the line there, or nearly (the row pinched to a sliver between).
                const float margin = std::min(kLineMargin * s.spacing, off);
                Vec3f q = s.p;
                component(q, axis) = 0.0f;
                Vec3f along = axisDir.cross(s.n);
                along = along.length() > 1e-6f ? along.normalized() : s.along;
                // Where one is: the cell itself sits there if it can (across from it), else a new
                // cell of its own fills that place.
                std::uint64_t made = 0;
                for (const float t : {0.0f, -0.5f, 0.5f, -1.0f, 1.0f}) {
                    const Vec3f w = q + along * (t * off);
                    const float mine = (w - q).dot(w - q) + (off - margin) * (off - margin);  // squared, from it
                    bool nearest = true;
                    for (const Site& o : sitting) nearest = nearest && (o.p - w).dot(o.p - w) + margin * margin > mine;
                    if (!nearest) continue;
                    if (!sits[i]) {
                        Site moved = s;
                        moved.p = w;
                        if (sit(moved)) {
                            sites_[i] = moved;
                            sits[i] = 1;
                            continue;
                        }
                    }
                    Site filler = s;
                    filler.p = w;
                    filler.id = hashCombine(s.id, 0x7111ull + made++);
                    if (sit(filler)) fillers.push_back(filler);
                }
            }
        }
        // The band along the plane whose cells may sit on it, in the cells' own spacings: half of
        // one up to a centerLine of 0.5, a whole one at 1.
        const float bandShare = 0.5f + std::max(0.0f, std::min(settings_.centerLine, 1.0f) - 0.5f);
        const float pairApart = whole_ ? kLinePairApart : kPairApart;
        for (std::size_t i = 0; i < sites_.size(); ++i) {
            Site s = sites_[i];
            if (!symmetric(s)) {
                out.push_back(s);
                continue;
            }
            if (sits[i]) {
                out.push_back(s);
                continue;
            }
            if (drop[i]) continue;
            const float a = component(s.p, axis);
            // Along the plane, either side: on it (centerLine of them; one where two would crowd),
            // else a pair across it far enough apart to make two whole cells, never two slivers.
            if (!whole_ && std::abs(a) < bandShare * s.spacing && unitFloat(hash64(s.id ^ 0xCE47E5ull)) < settings_.centerLine) {
                if (sit(s)) out.push_back(s);
                continue;
            }
            if (a < 0.0f) continue;  // its place taken by a mirror of the other side's
            if (a < pairApart * s.spacing) {
                component(s.p, axis) = pairApart * s.spacing;
                snap(s);
            }
            out.push_back(s);
            out.push_back(mirrorOf(s, static_cast<std::int64_t>(out.size() - 1)));
        }
        out.insert(out.end(), fillers.begin(), fillers.end());
        sites_ = std::move(out);
    }

    void relax() {
        const int iterations = static_cast<int>(std::lround(std::clamp(settings_.relax, 0.0f, 1.0f) * kRelaxSteps));
        for (int it = 0; it < iterations; ++it) {
            buildIndex();
            std::vector<Vec3f> moved(sites_.size());
            parallelFor(0, sites_.size(), [&](std::size_t i) {
                const Site& s = sites_[i];
                moved[i] = s.p;
                if (s.partner >= 0 || s.row) return;  // the parts' rows stay along them
                Poly poly;
                if (!polygon(i, false, &poly)) return;
                P2 c;
                areaOf(poly, &c);
                moved[i] = s.p + s.across() * c[0] + s.along * c[1];
            }, 64);
            const int axis = settings_.axis;
            for (std::size_t i = 0; i < sites_.size(); ++i) {
                Site& s = sites_[i];
                if (s.partner >= 0) continue;
                s.p = moved[i];
                if (axis >= 0 && s.centered) component(s.p, axis) = 0.0f;
                if (axis >= 0 && hasMirror(i)) component(s.p, axis) = std::max(component(s.p, axis), (whole_ ? kLinePairApart : kPairApart) * s.spacing);
                snap(s);
                if (axis >= 0 && s.centered) component(s.p, axis) = 0.0f;
            }
            for (std::size_t i = 0; i < sites_.size(); ++i) {
                if (sites_[i].partner >= 0) sites_[i] = mirrorOf(sites_[static_cast<std::size_t>(sites_[i].partner)], sites_[i].partner);
            }
        }
    }

    // Every cell as first made (Site i's polygon, unstretched): where each cell may grow (grow).
    void finish() {
        buildIndex();
        std::vector<Poly> first(sites_.size());
        std::vector<std::vector<std::array<P2, 2>>> seen(sites_.size());
        parallelFor(0, sites_.size(), [&](std::size_t i) {
            if (!polygon(i, true, &first[i], &seen[i])) first[i].clear();
        }, 16);
        first_ = std::move(first);
        seen_ = std::move(seen);
    }

    // Site i's cell on its tangent plane (x across, y along), with the gaps (`gaps`) or without.
    bool polygon(std::size_t i, bool gaps, Poly* out, std::vector<std::array<P2, 2>>* seenOut = nullptr) const {
        const Site& s = sites_[i];
        const InstanceSet::Instance& inst = instanceOf(s);
        const Vec3f e1 = s.across(), e2 = s.along;
        const float stretch = settings_.type == 1 ? std::max(settings_.stretch, 0.05f) : 1.0f;
        const float gap = gaps ? std::clamp(inst.gap, 0.0f, 0.95f) : 0.0f;
        // Bounded where no neighbour bounds it: a disc about a cell's size.
        const float bound = kBound * s.spacing;
        Poly& poly = *out;
        poly.clear();
        for (int k = 0; k < kBoundSides; ++k) {
            const float a = 2.0f * kPi * static_cast<float>(k) / static_cast<float>(kBoundSides);
            poly.push_back({bound * std::cos(a), bound * std::sin(a)});
        }
        const std::size_t want = std::min(kNeighbors + 1, sites_.size());
        std::array<std::size_t, kNeighbors + 1> idx{};
        std::array<float, kNeighbors + 1> d2{};
        const std::size_t found = index_.kNearest(s.p, want, idx.data(), d2.data());
        Poly scratch;
        scratch.reserve(poly.size() + 8);
        std::vector<Cut> cuts;
        std::vector<P2> pastEnds;
        wallsNear(s, stretch, &cuts, &pastEnds);
        std::vector<Bisector> bisectors;  // the neighbours it meets (not across a part)
        for (std::size_t k = 0; k < found && !poly.empty(); ++k) {
            const std::size_t j = idx[k];
            if (j == i) continue;
            const Site& t = sites_[j];
            if (t.n.dot(s.n) < kFacing) continue;
            const Vec3f d = t.p - s.p;
            const float qx = d.dot(e1), qy = d.dot(e2) / stretch;
            const float l2 = qx * qx + qy * qy;
            if (l2 < 1e-20f) continue;
            // Across a part: not a neighbour (the part is the cell's edge there). But for a
            // neighbour past the part's end, which sees none of it (cut square to the end instead):
            // the two cells share the place past the end, so each clips the other there (else this
            // one would spread over the other's corner, the other clipping only itself).
            // A cell near another across a line near its end (the way between them crossing it
            // within kNearEnd of the end), not one of the line's rows (crowded out by another part:
            // issue 183's test scene), would spread past the end over the other: it sees the line
            // carried on past its end, as the line's rows do, and the two meet along that.
            bool across = false;
            const bool near = qx * qx + qy * qy < kNearPair * kNearPair * s.spacing * s.spacing;
            std::vector<std::size_t> carry;  // the crossed cuts to carry on
            for (std::size_t ci = 0; ci < cuts.size(); ++ci) {
                const Cut& cut = cuts[ci];
                if (!cut.drawn || cut.bare || !crosses({qx, qy}, cut.a, cut.b) || pastEndOf(t, cut.line)) continue;
                across = true;
                const auto line = static_cast<std::int32_t>(cut.line);
                if (near && s.line != line && nearEndOf(s, cut, {qx, qy}, stretch)) carry.push_back(ci);
            }
            for (const std::size_t ci : carry) {
                const Cut crossed = cuts[ci];  // (a copy: carryOn adds to cuts)
                carryOn(s, stretch, crossed, {qx, qy}, &cuts);
            }
            if (across) continue;
            const float l = std::sqrt(l2);
            const float c = 0.5f * l - 0.5f * gap * l;
            clip(poly, qx / l, qy / l, c, scratch);
            bisectors.push_back({P2{qx, qy}, c, j});
        }
        clipToBorder(s, stretch, gap, poly, scratch);
        // The parts: the cell is what its site sees past them (on either side of a curve; round a
        // line's end, but for the line's own rows, which see its line carried on straight past
        // it, so the two rows' last cells meet along that), partsGap of the way to them off them, as a neighbour's gap (a share of the
        // distance between the two cells across it: twice this one's to the part).
        const float partsGap = gaps ? std::clamp(inst.partsGap, 0.0f, 1.0f) : 0.0f;
        // Uniform Gap: the gap one width all along the part, whatever the cells' sizes either side:
        // each side off it by half of partsGap of the cells' typical spacing (most of the way to the
        // site at most), as a part between two cells of that spacing has it without.
        const float even = inst.partsGapEven ? 0.5f * partsGap * typicalSpacing_ : -1.0f;
        auto keepAt = [&](float l) {  // the share of distance l to a part the cell keeps
            if (even < 0.0f) return 1.0f - partsGap;
            return l > 0.0f ? std::max(1.0f - even / l, 0.05f) : 1.0f;
        };
        // Past a line's end: the line left behind, the cell met by its neighbours as anywhere (no
        // cut square to the end: that left holes round every end, the line's rows stopping short
        // of it).
        (void)pastEnds;
        std::vector<std::array<P2, 2>> seen;
        if (!cuts.empty() && !poly.empty()) {
            seen.reserve(cuts.size());
            if (even < 0.0f) {
                for (const Cut& cut : cuts) {
                    const float keep = cut.bare ? 1.0f : keepAt(1.0f);
                    seen.push_back({P2{cut.a[0] * keep, cut.a[1] * keep}, P2{cut.b[0] * keep, cut.b[1] * keep}});
                }
            } else {
                // Each piece moved square to itself toward the site by `even`. Two pieces of one line
                // meeting (one's end the other's start) meet again where their moved lines cross (a
                // mitre): carried on past their ends and overlapping instead, the nearer of the two
                // would switch at each joint, a stair the plate's outline takes for corners (a kink
                // in its dome there, issue 183's test scene). A piece's free end is carried on past
                // it by `even` (the pieces of a curve still meet where it turns).
                struct Moved {
                    P2 a, b, t;  // moved ends; along it
                    float h = 0.0f;
                    bool ok = false;
                };
                std::vector<Moved> moved(cuts.size());
                for (std::size_t k = 0; k < cuts.size(); ++k) {
                    const Cut& cut = cuts[k];
                    const float ex = cut.b[0] - cut.a[0], ey = cut.b[1] - cut.a[1], l = std::hypot(ex, ey);
                    if (l <= 1e-12f) continue;
                    const float tx = ex / l, ty = ey / l;
                    const float line = cut.a[0] * ty - cut.a[1] * tx;  // the site's side: the line's distance, signed
                    const float h = cut.bare ? 0.0f : std::min(even, 0.95f * std::abs(line));
                    const float nx = line > 0.0f ? -ty : ty, ny = line > 0.0f ? tx : -tx;  // toward the site
                    Moved& m = moved[k];
                    m.a = {cut.a[0] + nx * h, cut.a[1] + ny * h};
                    m.b = {cut.b[0] + nx * h, cut.b[1] + ny * h};
                    m.t = {tx, ty};
                    m.h = h;
                    m.ok = true;
                }
                // Where two moved lines cross, near the joint (else the free ends carried on).
                auto mitre = [](const Moved& p, const Moved& q, P2* at) {
                    const float den = p.t[0] * q.t[1] - p.t[1] * q.t[0];
                    if (std::abs(den) < 1e-4f) {  // (all but straight on: their ends meet half way)
                        *at = {0.5f * (p.b[0] + q.a[0]), 0.5f * (p.b[1] + q.a[1])};
                        return true;
                    }
                    const float dx = q.a[0] - p.b[0], dy = q.a[1] - p.b[1];
                    const float u = (dx * q.t[1] - dy * q.t[0]) / den;
                    *at = {p.b[0] + p.t[0] * u, p.b[1] + p.t[1] * u};
                    return std::abs(u) <= 4.0f * std::max(p.h, q.h) + 1e-6f;
                };
                std::vector<char> joinedA(cuts.size(), 0), joinedB(cuts.size(), 0);
                for (std::size_t k = 0; k < cuts.size(); ++k) {
                    if (!moved[k].ok) continue;
                    for (std::size_t j = 0; j < cuts.size(); ++j) {
                        if (j == k || !moved[j].ok || joinedA[j] || cuts[j].drawn != cuts[k].drawn) continue;
                        if (cuts[j].a[0] != cuts[k].b[0] || cuts[j].a[1] != cuts[k].b[1]) continue;
                        P2 at;
                        if (!mitre(moved[k], moved[j], &at)) continue;
                        moved[k].b = at;
                        moved[j].a = at;
                        joinedB[k] = joinedA[j] = 1;
                        break;
                    }
                }
                for (std::size_t k = 0; k < cuts.size(); ++k) {
                    const Moved& m = moved[k];
                    if (!m.ok) continue;
                    const float ha = joinedA[k] ? 0.0f : m.h, hb = joinedB[k] ? 0.0f : m.h;
                    seen.push_back({P2{m.a[0] - m.t[0] * ha, m.a[1] - m.t[1] * ha}, P2{m.b[0] + m.t[0] * hb, m.b[1] + m.t[1] * hb}});
                }
            }
            seenFromOrigin(poly, seen, 1e-6f * s.spacing, scratch);
            if (seenOut) *seenOut = seen;
            // Where no cell took the place round it (a neighbour hidden from it by a part), it grows.
            if (gaps && grow(i, stretch, gap, cuts, seen, bisectors, idx.data(), found, bound, poly)) clipToBorder(s, stretch, gap, poly, scratch);
        }
        if (poly.size() < 3) return false;
        for (P2& p : poly) p[1] *= stretch;
        if (settings_.type == 2 && settings_.wobble > 0.0f) waver(s, poly);
        return areaOf(poly, nullptr) > 1e-12f;
    }

    // Lays a point of site s's tangent plane (x, y) onto the skin: the surface point under it and the
    // skin's normal there (past an open edge, the skin carried on along its slope).
    void lay(const Site& s, float x, float y, float reach, Vec3f* surface, Vec3f* normal) const {
        const Vec3f w = s.p + s.across() * x + s.along * y;
        *surface = w;
        *normal = s.n;
        if (!skin_) return;
        const SurfacePoint sp = skin_->closestPoint(w, reach);
        if (sp.root.face < 0 || sp.normal.length() <= 1e-6f) return;
        const Vec3f sn = sp.normal.normalized();
        if (sn.dot(s.n) < kFacing) return;  // the other side of a thin part: stay on the plane
        const Vec3f d = w - sp.position;
        *surface = sp.position + (d - sn * d.dot(sn));
        *normal = sn;
    }

private:
    static constexpr float kPairApart = 0.3f;  // a mirrored pair's least distance from the plane, in spacings
    static constexpr float kLineReach = 1.5f;      // centerLine 1: cells this near the plane (in spacings) sit on it
    static constexpr float kLinePairApart = 1.0f;  // centerLine 1: a pair's least distance from the plane
    static constexpr float kLineFill = 3.0f;       // centerLine 1: cells this near may fill a gap in the row
    static constexpr float kLineMargin = 0.25f;    // centerLine 1: how near the line (in spacings) a pair may come
    bool whole_ = false;  // centerLine 1: the line all cells sitting on it
    static constexpr float kRelaxSteps = 8.0f;
    static constexpr float kBound = 1.2f;
    static constexpr float kNearEnd = 1.0f;  // (in spacings) two cells across a line this near its end see it carried on
    static constexpr float kNearPair = 1.5f;  // ... and they are this near (in spacings)
    static constexpr float kCap = 0.15f;  // a cell past a line's end: cut square to it this far either side (in spacings)
    static constexpr int kBoundSides = 16;

    const std::vector<InstanceSet::Placed>& cells_;
    const InstanceSet& set_;
    const ScalpMesh* skin_;
    Settings settings_;
    std::vector<Site> sites_;
    PointIndex index_;
    float spacing_ = 1.0f;  // the sites' typical distance to their nearest neighbours
    float typicalSpacing_ = 1.0f;  // the cells' mean spacing (their sizes times spacing_)
    std::vector<Poly> first_;      // every cell as first made (finish): where each may grow
    std::vector<std::vector<std::array<P2, 2>>> seen_;  // ... and the parts each sees (its plane, unstretched y)

    static constexpr float kLeastSize = 0.2f;     // sizes are held between these
    static constexpr float kMostSize = 20.0f;
    static constexpr int kMostCandidates = 50;
    static constexpr float kKeep = 0.8f;          // two sites closer than this of their spacings: one goes
    static constexpr float kKeepRows = 0.4f;      // two of the parts' rows (where parts meet)

    // The skin's open edges (each with its triangle on one side): the cells stay inside them.
    struct Edge {
        Vec3f a, b, outward;
    };
    std::vector<Edge> border_;
    PointIndex borderIndex_;

    void findBorder() {
        if (!skin_) return;
        const std::vector<Vec3f>& pts = skin_->points();
        // Points at one place are one (a mesh split along its uv seams is still closed there).
        std::vector<std::int32_t> same(pts.size());
        {
            Vec3f lo = pts.empty() ? Vec3f{} : pts[0], hi = lo;
            for (const Vec3f& q : pts) {
                lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
                hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
            }
            const float tolerance = 1e-6f * std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1e-12f});
            std::map<std::array<std::int64_t, 3>, std::int32_t> at;
            for (std::size_t v = 0; v < pts.size(); ++v) {
                const std::array<std::int64_t, 3> key{std::llround(pts[v].x / tolerance), std::llround(pts[v].y / tolerance),
                                                      std::llround(pts[v].z / tolerance)};
                same[v] = at.emplace(key, static_cast<std::int32_t>(v)).first->second;
            }
        }
        std::map<std::pair<std::int32_t, std::int32_t>, std::pair<int, std::int32_t>> edges;  // count, the third corner
        for (const ScalpMesh::Triangle& t : skin_->triangles()) {
            for (int k = 0; k < 3; ++k) {
                const std::int32_t a = same[static_cast<std::size_t>(t[static_cast<std::size_t>(k)])];
                const std::int32_t b = same[static_cast<std::size_t>(t[static_cast<std::size_t>((k + 1) % 3)])];
                if (a == b) continue;  // a degenerate triangle's (a pole's)
                auto& e = edges[std::minmax(a, b)];
                ++e.first;
                e.second = t[static_cast<std::size_t>((k + 2) % 3)];
            }
        }
        std::vector<Vec3f> middles;
        for (const auto& [ab, e] : edges) {
            if (e.first != 1) continue;
            const Vec3f a = pts[static_cast<std::size_t>(ab.first)], b = pts[static_cast<std::size_t>(ab.second)];
            const Vec3f c = pts[static_cast<std::size_t>(e.second)];
            const Vec3f dir = (b - a).length() > 0.0f ? (b - a).normalized() : Vec3f{1, 0, 0};
            Vec3f in = (c - a) - dir * (c - a).dot(dir);
            if (in.length() <= 1e-12f) continue;
            border_.push_back({a, b, in.normalized() * -1.0f});
            middles.push_back((a + b) * 0.5f);
        }
        if (!middles.empty()) borderIndex_ = PointIndex(std::move(middles));
    }

    // A site's cell cut where it crosses the skin's open edges near it (each edge's line on the
    // site's plane, `gap` of a cell inside it).
    void clipToBorder(const Site& s, float stretch, float gap, Poly& poly, Poly& scratch) const {
        if (border_.empty() || poly.empty()) return;
        constexpr std::size_t kEdges = 24;
        std::array<std::size_t, kEdges> idx{};
        std::array<float, kEdges> d2{};
        const std::size_t found = borderIndex_.kNearest(s.p, std::min(kEdges, border_.size()), idx.data(), d2.data());
        const Vec3f e1 = s.across(), e2 = s.along;
        const float reach = 1.5f * kBound * s.spacing;
        for (std::size_t k = 0; k < found && !poly.empty(); ++k) {
            const Edge& e = border_[idx[k]];
            // Near enough: the segment within reach.
            const Vec3f ab = e.b - e.a;
            const float t = ab.dot(ab) > 0.0f ? std::clamp((s.p - e.a).dot(ab) / ab.dot(ab), 0.0f, 1.0f) : 0.0f;
            if ((e.a + ab * t - s.p).length() > reach) continue;
            if (e.outward.dot(s.n) > 0.9f || e.outward.dot(s.n) < -0.9f) continue;  // (an edge seen end on)
            const P2 a{(e.a - s.p).dot(e1), (e.a - s.p).dot(e2) / stretch};
            const P2 b{(e.b - s.p).dot(e1), (e.b - s.p).dot(e2) / stretch};
            P2 nrm{-(b[1] - a[1]), b[0] - a[0]};
            const P2 out{e.outward.dot(e1), e.outward.dot(e2) * stretch};
            if (nrm[0] * out[0] + nrm[1] * out[1] < 0.0f) nrm = {-nrm[0], -nrm[1]};
            const float l = std::hypot(nrm[0], nrm[1]);
            if (l <= 1e-12f) continue;
            nrm = {nrm[0] / l, nrm[1] / l};
            const float c = nrm[0] * a[0] + nrm[1] * a[1];
            if (c < -1e-6f * s.spacing) continue;  // the site beyond this edge's line (a concave border seen from behind)
            clip(poly, nrm[0], nrm[1], c - 0.25f * gap * s.spacing, scratch);
        }
    }

    // The drawn parts (InstanceSet::cellWalls), segment by segment: borders no cell sees past.
    struct Wall {
        Vec3f a, b;
        std::size_t line = 0;
    };
    // A part drawn round to its start (its ends nearer than most of a cell): a loop, no ends.
    bool closedLine(const std::vector<Vec3f>& line) const {
        return line.size() > 3 && (line.back() - line.front()).length() < 0.75f * spacing_;
    }
    std::vector<Wall> walls_;
    PointIndex wallIndex_;
    // The open lines' ends, each with the way the line runs out of it (its rows' walls carry on so).
    struct End {
        Vec3f at, out;
        std::size_t line = 0;
    };
    std::vector<End> ends_;
    // A part's segment on a site's plane (the site at the origin).
    struct Cut {
        P2 a, b;
        bool drawn = true;  // false: a row's line carried on past its end (no border between neighbours)
        bool bare = false;  // seen as drawn, no gap off it (a line the site is past an end of)
        std::size_t line = 0;
    };
    // A neighbour as a cell's outline meets it: where it is on the site's plane, and the bisector's
    // distance (its gap's share taken off) along the way to it.
    struct Bisector {
        P2 q;
        float c = 0.0f;
        std::size_t j = 0;
    };
    // The cell grown into the place round it no cell took (first_: every cell as made without this),
    // along each direction out of the site (sampled round it) while each step on is (a) seen by it
    // (`seen`: the parts, their gaps off; across no part) and inside its bounding disc, (b) more than
    // its gap from every other cell, and (c) not nearer (its gap taken off: past their bisector) a
    // neighbour that sees it past the parts and reaches it straight through no other cell. So a place
    // a part hides from the cell nearest it (by a part's end, where that cell would reach it only
    // round another) goes to the next nearest that can reach it: no hole, no overlap. The outline as
    // it was but where it grows (each run of grown directions spliced in where its two bounding
    // directions leave the outline). True if it grew.
    bool grow(std::size_t i, float stretch, float gap, const std::vector<Cut>& cuts, const std::vector<std::array<P2, 2>>& seen,
              const std::vector<Bisector>& bisectors, const std::size_t* near, std::size_t nearCount, float bound, Poly& poly) const {
        const Site& s = sites_[i];
        if (first_.size() != sites_.size() || poly.size() < 3 || bisectors.empty()) return false;
        const Vec3f e1 = s.across(), e2 = s.along;
        auto world = [&](const P2& p) { return s.p + e1 * p[0] + e2 * (p[1] * stretch); };
        // Whether w is in cell j as first made (its own plane, as its cell is) or within `within` of it.
        auto byCell = [&](std::size_t j, const Vec3f& w, float within) {
            const Poly& c = first_[j];
            if (c.size() < 3) return false;
            const Site& t = sites_[j];
            const Vec3f d = w - t.p;
            const float x = d.dot(t.across()), y = d.dot(t.along);
            bool in = false;
            float least = within * within;
            for (std::size_t k = 0, q = c.size() - 1; k < c.size(); q = k++) {
                if ((c[k][1] > y) != (c[q][1] > y) && x < (c[q][0] - c[k][0]) * (y - c[k][1]) / (c[q][1] - c[k][1]) + c[k][0]) in = !in;
                if (within > 0.0f) {
                    const float ex = c[k][0] - c[q][0], ey = c[k][1] - c[q][1], l2 = ex * ex + ey * ey;
                    const float u = l2 > 0.0f ? std::clamp(((x - c[q][0]) * ex + (y - c[q][1]) * ey) / l2, 0.0f, 1.0f) : 0.0f;
                    const float dx = x - c[q][0] - ex * u, dy = y - c[q][1] - ey * u;
                    least = std::min(least, dx * dx + dy * dy);
                }
            }
            return in || least < within * within;
        };
        auto taken = [&](const Vec3f& w, std::size_t except, float within) {
            for (std::size_t n = 0; n < nearCount; ++n) {
                if (near[n] != except && near[n] != i && byCell(near[n], w, within)) return true;
            }
            return false;
        };
        // Whether neighbour b could grow to p itself: p inside its bounding disc and not past the
        // parts it sees (as its own cell grows: the same test both ways, so a place one leaves to
        // the other the other takes).
        auto sees = [&](std::size_t b, const P2& p) {
            const std::size_t j = bisectors[b].j;
            const Site& t = sites_[j];
            const Vec3f d = world(p) - t.p;
            const P2 q{d.dot(t.across()), d.dot(t.along) / stretch};
            if (std::hypot(q[0], q[1]) > kBound * t.spacing * std::cos(kPi / static_cast<float>(kBoundSides))) return false;
            for (const auto& w : seen_[j]) {
                if (segmentsCross(P2{0.0f, 0.0f}, q, w[0], w[1])) return false;
            }
            return true;
        };
        // Whether neighbour b's own growth reaches p: its way there from where it leaves its cell
        // more than its gap from every other cell (this one's too) all along, as it grows (byCell).
        auto local = [&](std::size_t m, const Vec3f& w) {
            const Site& t = sites_[m];
            const Vec3f d = w - t.p;
            return P2{d.dot(t.across()), d.dot(t.along)};
        };
        auto reaches = [&](std::size_t b, const P2& p) {
            const std::size_t j = bisectors[b].j;
            const Site& t = sites_[j];
            const float within = std::max(gap * t.spacing, 0.02f * t.spacing);
            const Vec3f end = world(p);
            // Where the way leaves j's cell (its last crossing of the outline).
            const P2 b1 = local(j, end);
            float leave = 0.0f;
            const Poly& own = first_[j];
            for (std::size_t k = 0, q = own.size() - 1; k < own.size(); q = k++) {
                const float ex = own[k][0] - own[q][0], ey = own[k][1] - own[q][1];
                const float den = b1[0] * ey - b1[1] * ex;
                if (std::abs(den) < 1e-12f) continue;
                const float u = (own[q][0] * ey - own[q][1] * ex) / den;
                const float v = (own[q][0] * b1[1] - own[q][1] * b1[0]) / den;
                if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f) leave = std::max(leave, u);
            }
            const Vec3f start = t.p + (end - t.p) * std::min(leave + 1e-4f, 1.0f);
            for (std::size_t n = 0; n < nearCount; ++n) {
                const std::size_t m = near[n];
                if (m == j || first_[m].size() < 3) continue;
                const Poly& c = first_[m];
                const P2 a0 = local(m, start), a1 = local(m, end);
                if (byCell(m, start, within) || byCell(m, end, within)) return false;
                auto pointSeg = [](const P2& pt, const P2& s0, const P2& s1) {
                    const float ex = s1[0] - s0[0], ey = s1[1] - s0[1], l2 = ex * ex + ey * ey;
                    const float u = l2 > 0.0f ? std::clamp(((pt[0] - s0[0]) * ex + (pt[1] - s0[1]) * ey) / l2, 0.0f, 1.0f) : 0.0f;
                    return std::hypot(pt[0] - s0[0] - ex * u, pt[1] - s0[1] - ey * u);
                };
                for (std::size_t k = 0, q = c.size() - 1; k < c.size(); q = k++) {
                    if (segmentsCross(a0, a1, c[q], c[k])) return false;
                    if (pointSeg(c[k], a0, a1) < within) return false;
                }
            }
            return true;
        };
        constexpr int kRays = 120;
        const float turn = 2.0f * kPi / static_cast<float>(kRays);
        const float disc = bound * std::cos(kPi / static_cast<float>(kBoundSides));
        const float step = 0.02f * s.spacing, apart = std::max(gap * s.spacing, step);
        // Counter-clockwise (directions in turn).
        float twice = 0.0f;
        for (std::size_t k = 0, q = poly.size() - 1; k < poly.size(); q = k++) twice += poly[q][0] * poly[k][1] - poly[k][0] * poly[q][1];
        if (twice < 0.0f) std::reverse(poly.begin(), poly.end());
        // Where direction u leaves the outline (its farthest crossing): the edge and the distance.
        auto leaves = [&](const P2& u, std::size_t* edge, float* at) {
            bool hit = false;
            float t = 0.0f;
            for (std::size_t e = 0; e < poly.size(); ++e) {
                if (rayHits(u, poly[e], poly[(e + 1) % poly.size()], &t) && (!hit || t > *at)) {
                    hit = true;
                    *at = t;
                    *edge = e;
                }
            }
            return hit;
        };
        std::vector<float> grown(kRays, 0.0f);
        std::vector<char> more(kRays, 0);
        bool any = false, all = true;
        for (int k = 0; k < kRays; ++k) {
            const float a = turn * static_cast<float>(k);
            const P2 u{std::cos(a), std::sin(a)};
            std::size_t edge = 0;
            float r0 = 0.0f, t = 0.0f;
            if (!leaves(u, &edge, &r0)) return false;
            float limit = disc;
            for (const auto& w : seen) {
                if (rayHits(u, w[0], w[1], &t)) limit = std::min(limit, t);
            }
            for (const Cut& cut : cuts) {
                if (cut.drawn && rayHits(u, cut.a, cut.b, &t)) limit = std::min(limit, t);
            }
            auto free = [&](float x) {
                const P2 p{u[0] * x, u[1] * x};
                if (taken(world(p), i, apart)) return false;
                for (std::size_t b = 0; b < bisectors.size(); ++b) {
                    const P2& q = bisectors[b].q;
                    if ((p[0] * q[0] + p[1] * q[1]) / std::hypot(q[0], q[1]) <= bisectors[b].c) continue;
                    if (sees(b, p) && reaches(b, p)) return false;
                }
                return true;
            };
            float r = r0;
            bool stopped = false;
            for (float x = r0 + step; x <= limit; x += step) {
                if (!free(x)) {
                    stopped = true;
                    break;
                }
                r = x;
            }
            // Where it stopped, exactly (a step's ends else: a saw along a neighbour's edge).
            float out = stopped ? r + step : limit;
            if (!stopped && free(limit)) out = r = limit;
            for (int n = 0; n < 8 && out - r > 1e-5f * s.spacing; ++n) {
                const float mid = 0.5f * (r + out);
                (free(mid) ? r : out) = mid;
            }
            grown[static_cast<std::size_t>(k)] = r;
            if (r > r0 + 0.01f * s.spacing) {
                more[static_cast<std::size_t>(k)] = 1;
                any = true;
            } else {
                all = false;
            }
        }
        if (!any) return false;
        auto at = [&](int k) {
            const float a = turn * static_cast<float>(k);
            return P2{std::cos(a) * grown[static_cast<std::size_t>(k)], std::sin(a) * grown[static_cast<std::size_t>(k)]};
        };
        if (all) {
            poly.clear();
            for (int k = 0; k < kRays; ++k) poly.push_back(at(k));
            return true;
        }
        int start = 0;
        while (more[static_cast<std::size_t>(start)]) ++start;
        for (int n = 1; n <= kRays; ++n) {
            const int k0 = (start + n) % kRays;
            if (!more[static_cast<std::size_t>(k0)] || more[static_cast<std::size_t>((k0 + kRays - 1) % kRays)]) continue;
            int k1 = k0;
            while (more[static_cast<std::size_t>((k1 + 1) % kRays)]) k1 = (k1 + 1) % kRays;
            const int ka = (k0 + kRays - 1) % kRays, kb = (k1 + 1) % kRays;
            const float aa = turn * static_cast<float>(ka), ab = turn * static_cast<float>(kb);
            const P2 ua{std::cos(aa), std::sin(aa)}, ub{std::cos(ab), std::sin(ab)};
            std::size_t ea = 0, eb = 0;
            float ta = 0.0f, tb = 0.0f;
            if (!leaves(ua, &ea, &ta) || !leaves(ub, &eb, &tb)) continue;
            Poly spliced;
            spliced.push_back({ub[0] * tb, ub[1] * tb});
            for (std::size_t v = (eb + 1) % poly.size();; v = (v + 1) % poly.size()) {
                spliced.push_back(poly[v]);
                if (v == ea) break;
            }
            spliced.push_back({ua[0] * ta, ua[1] * ta});
            for (int k = k0;; k = (k + 1) % kRays) {
                spliced.push_back(at(k));
                if (k == k1) break;
            }
            poly = std::move(spliced);
        }
        return true;
    }

    // Whether the way from site s to q (on its plane) crosses `cut` within kNearEnd of an end of
    // its line.
    bool nearEndOf(const Site& s, const Cut& cut, const P2& q, float stretch) const {
        const float ex = cut.b[0] - cut.a[0], ey = cut.b[1] - cut.a[1];
        const float den = q[0] * ey - q[1] * ex;
        if (std::abs(den) < 1e-20f) return false;
        const float u = (cut.a[0] * ey - cut.a[1] * ex) / den;  // along the way to q
        const P2 at{q[0] * u, q[1] * u};
        const Vec3f e1 = s.across(), e2 = s.along;
        for (const End& e : ends_) {
            if (e.line != cut.line) continue;
            const P2 end{(e.at - s.p).dot(e1), (e.at - s.p).dot(e2) / stretch};
            if (std::hypot(end[0] - at[0], end[1] - at[1]) < kNearEnd * s.spacing) return true;
        }
        return false;
    }
    // Line `cut.line` carried on straight past its end nearest where the way to q crosses it, on
    // site s's plane (not drawn: no border between neighbours there), added to `cuts` once.
    void carryOn(const Site& s, float stretch, const Cut& cut, const P2& q, std::vector<Cut>* cuts) const {
        const float ex = cut.b[0] - cut.a[0], ey = cut.b[1] - cut.a[1];
        const float den = q[0] * ey - q[1] * ex;
        if (std::abs(den) < 1e-20f) return;
        const float u = (cut.a[0] * ey - cut.a[1] * ex) / den;
        const P2 at{q[0] * u, q[1] * u};
        const Vec3f e1 = s.across(), e2 = s.along;
        const End* nearest = nullptr;
        float best = std::numeric_limits<float>::max();
        for (const End& e : ends_) {
            if (e.line != cut.line) continue;
            const P2 end{(e.at - s.p).dot(e1), (e.at - s.p).dot(e2) / stretch};
            const float d = std::hypot(end[0] - at[0], end[1] - at[1]);
            if (d < best) {
                best = d;
                nearest = &e;
            }
        }
        if (!nearest) return;
        const Vec3f a = nearest->at, b = nearest->at + nearest->out * (3.0f * kBound * s.spacing);
        Cut extra;
        extra.a = {(a - s.p).dot(e1), (a - s.p).dot(e2) / stretch};
        extra.b = {(b - s.p).dot(e1), (b - s.p).dot(e2) / stretch};
        extra.drawn = false;
        extra.line = cut.line;
        for (const Cut& c : *cuts) {
            if (!c.drawn && c.line == extra.line && c.a[0] == extra.a[0] && c.a[1] == extra.a[1]) return;
        }
        cuts->push_back(extra);
    }
    // Whether site t is past an end of line `line` (it sees none of it, wallsNear's `pastEnds`).
    bool pastEndOf(const Site& t, std::size_t line) const {
        if (static_cast<std::int32_t>(line) == t.line) return false;
        const float reach = 1.5f * kBound * t.spacing;
        for (const End& e : ends_) {
            if (e.line == line && (e.at - t.p).length() <= reach && (t.p - e.at).dot(e.out) > 0.0f) return true;
        }
        return false;
    }

    void findWalls() {
        std::vector<Vec3f> middles;
        const float least = 0.15f * spacing_;  // a densely drawn line's points thinned to this apart
        for (std::size_t w = 0; w < set_.cellWalls.size(); ++w) {
            const std::vector<Vec3f>& drawn = set_.cellWalls[w];
            if (drawn.size() < 2) continue;
            std::vector<Vec3f> line{drawn.front()};
            for (std::size_t k = 1; k + 1 < drawn.size(); ++k) {
                if ((drawn[k] - line.back()).length() >= least) line.push_back(drawn[k]);
            }
            if ((drawn.back() - line.back()).length() > 0.0f) line.push_back(drawn.back());
            const bool closed = closedLine(drawn);
            if (closed) {
                line.push_back(line.front());
            } else if (line.size() >= 2) {
                const Vec3f first = line.front() - line[1], last = line.back() - line[line.size() - 2];
                if (first.length() > 0.0f) ends_.push_back({line.front(), first.normalized(), w});
                if (last.length() > 0.0f) ends_.push_back({line.back(), last.normalized(), w});
            }
            for (std::size_t k = 0; k + 1 < line.size(); ++k) {
                if ((line[k + 1] - line[k]).length() <= 0.0f) continue;
                walls_.push_back({line[k], line[k + 1], w});
                middles.push_back((line[k] + line[k + 1]) * 0.5f);
            }
        }
        if (!middles.empty()) wallIndex_ = PointIndex(std::move(middles));
    }

    // The parts' segments near site s, on its plane (stretched as its cell is): what its cell sees
    // no further than. A row's own line carries on straight past its ends. A site past another
    // line's end (`pastEnds`: those ends on its plane) sees that line bare (Cut::bare: no gap off
    // it, so the end, drawn nearer by the parts' gap, cuts no notch in it; never "across" it).
    void wallsNear(const Site& s, float stretch, std::vector<Cut>* out, std::vector<P2>* pastEnds) const {
        out->clear();
        pastEnds->clear();
        if (walls_.empty()) return;
        const Vec3f e1 = s.across(), e2 = s.along;
        const float reach = 1.5f * kBound * s.spacing;
        std::vector<std::size_t> behind;  // the lines the site is past an end of
        std::vector<const End*> square;   // ... and those ends
        for (const End& e : ends_) {
            if (static_cast<std::int32_t>(e.line) == s.line) continue;
            if ((e.at - s.p).length() > reach || (s.p - e.at).dot(e.out) <= 0.0f) continue;
            if (std::find(behind.begin(), behind.end(), e.line) != behind.end()) continue;
            behind.push_back(e.line);
            square.push_back(&e);
            pastEnds->push_back({(e.at - s.p).dot(e1), (e.at - s.p).dot(e2) / stretch});
        }
        auto add = [&](const Vec3f& a, const Vec3f& b, bool drawn, std::size_t line, bool bare = false) {
            const Vec3f ab = b - a;
            const float u = std::clamp((s.p - a).dot(ab) / ab.dot(ab), 0.0f, 1.0f);
            if ((a + ab * u - s.p).length() > reach) return;
            Cut cut;
            cut.a = {(a - s.p).dot(e1), (a - s.p).dot(e2) / stretch};
            cut.b = {(b - s.p).dot(e1), (b - s.p).dot(e2) / stretch};
            cut.drawn = drawn;
            cut.bare = bare;
            cut.line = line;
            out->push_back(cut);
        };
        // All segments within reach: as many nearest as it takes to pass it.
        std::vector<std::size_t> idx;
        std::vector<float> d2;
        for (std::size_t want = std::min<std::size_t>(64, walls_.size());; want = std::min(2 * want, walls_.size())) {
            idx.resize(want);
            d2.resize(want);
            const std::size_t found = wallIndex_.kNearest(s.p, want, idx.data(), d2.data());
            idx.resize(found);
            if (found < want || want == walls_.size() || d2[found - 1] > 4.0f * reach * reach) break;
        }
        // A line the site is past an end of: seen with no gap off it, so the cell reaches its end
        // (no notch, no hole beyond it) but never covers the line.
        for (const std::size_t k : idx) {
            const bool past = std::find(behind.begin(), behind.end(), walls_[k].line) != behind.end();
            add(walls_[k].a, walls_[k].b, true, walls_[k].line, past);
        }
        // ... and cut square to that end (kCap of a spacing either side), its parts' gap off it (as a carried-on line: no border
        // between neighbours): seeing the line end on, the cell would wrap round its tip, the line
        // a slit into the scale. The cells beside the line take the place by its end instead (grow).
        for (const End* e : square) {
            const Vec3f across = s.n.cross(e->out).normalized() * (kCap * s.spacing);
            add(e->at - across, e->at + across, false, e->line);
        }
        if (s.line < 0) return;
        for (const End& e : ends_) {
            if (e.line == static_cast<std::size_t>(s.line)) add(e.at, e.at + e.out * (2.0f * reach), false, e.line);
        }
    }

    // The rows along each part: on both sides, a cell's spacing apart (the nearest strand's size)
    // and half of it off the line, so the two rows' cells share their edges with it.
    std::vector<Site> partRows(const std::vector<Site>& roots) const {
        std::vector<Site> rows;
        if (roots.empty()) return rows;
        for (std::size_t w = 0; w < set_.cellWalls.size(); ++w) {
            std::vector<Vec3f> line = set_.cellWalls[w];
            if (line.size() < 2) continue;
            if (closedLine(line)) line.push_back(line.front());
            std::vector<float> at(line.size(), 0.0f);
            for (std::size_t k = 1; k < line.size(); ++k) at[k] = at[k - 1] + (line[k] - line[k - 1]).length();
            const float length = at.back();
            if (length <= 0.0f) continue;
            auto pointAt = [&](float d, Vec3f* p, Vec3f* tangent) {
                const auto it = std::upper_bound(at.begin(), at.end(), d);
                const std::size_t k = std::min<std::size_t>(it == at.begin() ? 0 : static_cast<std::size_t>(it - at.begin()) - 1, line.size() - 2);
                const float span = at[k + 1] - at[k];
                const float u = span > 0.0f ? std::clamp((d - at[k]) / span, 0.0f, 1.0f) : 0.0f;
                *p = line[k] + (line[k + 1] - line[k]) * u;
                *tangent = (line[k + 1] - line[k]).normalized();
            };
            // Walked in small steps; on each side the line half a cell off it, a cell placed every
            // cell's spacing along that (so a curve's inside row is as full as its outside's).
            // The row's cell at distance d along the line on side `sign`: half its spacing off the
            // line (the nearest strand's size); false where the line has no side (along the normal).
            auto rowCell = [&](float d, int sign, Site* out) {
                Vec3f p, tangent;
                pointAt(d, &p, &tangent);
                std::size_t nearest = 0;
                float dist2 = 0.0f;
                if (index_.kNearest(p, 1, &nearest, &dist2) == 0) return false;
                const Site& root = roots[nearest];
                const float step = std::clamp(instanceOf(root).scale, kLeastSize, kMostSize) * spacing_;
                Vec3f normal = root.n;
                if (skin_) {
                    const SurfacePoint sp = skin_->closestPoint(p, 4.0f * spacing_);
                    if (sp.root.face >= 0 && sp.normal.length() > 1e-6f) normal = sp.normal.normalized();
                }
                const Vec3f across = tangent.cross(normal);
                if (across.length() <= 1e-12f) return false;
                *out = root;
                out->p = p + across.normalized() * (static_cast<float>(sign) * 0.5f * step);
                out->spacing = step;
                out->partner = -1;
                out->centered = false;
                out->row = true;
                out->line = static_cast<std::int32_t>(w);
                return true;
            };
            const float stride = 0.1f * spacing_;
            for (const int sign : {1, -1}) {
                Vec3f before;
                bool started = false;
                float travelled = 0.0f, next = -1.0f;
                std::uint64_t n = 0;
                for (float d = 0.0f;; d += stride) {
                    const float dd = std::min(d, length);
                    Site c;
                    if (rowCell(dd, sign, &c)) {
                        if (started) travelled += (c.p - before).length();
                        before = c.p;
                        started = true;
                        if (next < 0.0f) next = 0.5f * c.spacing;
                        if (travelled >= next) {
                            c.id = hashCombine(hashCombine(hash64(0x9A27ull + w), n), sign > 0 ? 1u : 2u);
                            if (snapInside(c)) rows.push_back(c);
                            ++n;
                            next = travelled + c.spacing;
                        }
                    }
                    if (dd >= length) break;
                }
                Site c;
                if (n == 0 && rowCell(0.5f * length, sign, &c)) {  // a part shorter than half a cell
                    c.id = hashCombine(hashCombine(hash64(0x9A27ull + w), 0u), sign > 0 ? 1u : 2u);
                    if (snapInside(c)) rows.push_back(c);
                }
            }
        }
        return rows;
    }

    // A candidate laid onto the skin; false when it lay past an open edge (the skin's closest point
    // on the edge, away across the skin from it).
    bool snapInside(Site& s) const {
        if (!skin_) return true;
        const SurfacePoint sp = skin_->closestPoint(s.p, 4.0f * spacing_);
        if (sp.root.face < 0 || sp.normal.length() <= 1e-6f) return false;
        const Vec3f sn = sp.normal.normalized();
        const Vec3f d = s.p - sp.position;
        if ((d - sn * d.dot(sn)).length() > 1e-3f * spacing_) return false;
        s.p = sp.position;
        s.n = sn;
        s.along = onPlane(s.along, s.n);
        return true;
    }

    bool hasMirror(std::size_t i) const {
        return i + 1 < sites_.size() && sites_[i + 1].partner == static_cast<std::int64_t>(i);
    }

    Site mirrorOf(const Site& s, std::int64_t partner) const {
        const int axis = settings_.axis;
        Site m = s;
        m.p = mirror(s.p, axis);
        m.n = mirror(s.n, axis);
        m.along = mirror(s.along, axis);
        m.id = hashCombine(s.id, 0x313A0F5ull);
        m.partner = partner;
        m.centered = false;
        snap(m);
        return m;
    }

    void snap(Site& s) const {
        if (!skin_) return;
        const SurfacePoint sp = skin_->closestPoint(s.p, 4.0f * spacing_);
        if (sp.root.face < 0 || sp.normal.length() <= 1e-6f) return;
        s.p = sp.position;
        s.n = sp.normal.normalized();
        s.along = onPlane(s.along, s.n);
    }

    void buildIndex() {
        std::vector<Vec3f> points(sites_.size());
        for (std::size_t i = 0; i < sites_.size(); ++i) points[i] = sites_[i].p;
        index_ = PointIndex(std::move(points));
    }

    void measureSpacing() {
        buildIndex();
        const std::size_t n = sites_.size();
        if (n < 2) return;
        std::vector<float> mean(n, 0.0f);
        parallelFor(0, n, [&](std::size_t i) {
            std::array<std::size_t, 7> idx{};
            std::array<float, 7> d2{};
            const std::size_t found = index_.kNearest(sites_[i].p, std::min<std::size_t>(7, n), idx.data(), d2.data());
            float sum = 0.0f;
            int count = 0;
            for (std::size_t k = 0; k < found; ++k) {
                if (idx[k] == i || d2[k] <= 0.0f) continue;
                sum += std::sqrt(d2[k]);
                ++count;
            }
            mean[i] = count ? sum / static_cast<float>(count) : 0.0f;
        }, 256);
        std::nth_element(mean.begin(), mean.begin() + static_cast<std::ptrdiff_t>(n / 2), mean.end());
        spacing_ = mean[n / 2] > 0.0f ? mean[n / 2] : 1.0f;
    }

    // Organic cells: each edge in a few pieces, every point moved by a noise of where it is on the
    // skin (the same move for the neighbour's side of the edge: the cells still fit).
    void waver(const Site& s, Poly& poly) const {
        constexpr int kPieces = 4;
        const Vec3f e1 = s.across(), e2 = s.along;
        const float frequency = 1.0f / (0.6f * spacing_), amount = 0.22f * std::clamp(settings_.wobble, 0.0f, 1.0f) * spacing_;
        Poly out;
        out.reserve(poly.size() * kPieces);
        for (std::size_t k = 0; k < poly.size(); ++k) {
            const P2& a = poly[k];
            const P2& b = poly[(k + 1) % poly.size()];
            for (int j = 0; j < kPieces; ++j) {
                const float u = static_cast<float>(j) / kPieces;
                const P2 q{a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u};
                const Vec3f w = s.p + e1 * q[0] + e2 * q[1];
                const Vec3f v = vectorNoise(w * frequency, 0x0D6A11Cull, 2);
                out.push_back({q[0] + v.dot(e1) * amount, q[1] + v.dot(e2) * amount});
            }
        }
        poly.swap(out);
    }
};

// One cell's plate, before its vertices join the mesh.
struct Plate {
    std::vector<Vec3f> points, normals, tangents;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::array<float, 3>> colors;  // the strand's, from the middle (its root) to the rim (its tip)
    std::vector<std::uint32_t> triangles;
    ScaleMesh::Scale scale;
    bool made = false;
};

// The outline with its corners rounded: edges much shorter than the cell first merged into a corner
// (a sliver of an edge would keep the corners either side of it sharp), then every corner cut back
// along each of its two edges by `corners` of half that edge (1: the cuts meet at the edges'
// middles, the outline all curves) and the cut bridged by a quadratic curve through the corner
// (`steps` pieces).
Poly rounded(const Poly& poly, float corners, int steps) {
    corners = std::clamp(corners, 0.0f, 1.0f);
    if (corners <= 0.0f || steps < 1) return poly;
    Poly merged = poly;
    const float radius = std::sqrt(std::max(areaOf(poly, nullptr), 0.0f) / kPi);
    const float shortest = kShortEdge * corners * radius;
    for (bool again = true; again && merged.size() > 3;) {
        again = false;
        for (std::size_t k = 0; k < merged.size() && merged.size() > 3; ++k) {
            const std::size_t k1 = (k + 1) % merged.size();
            const P2 a = merged[k], b = merged[k1];
            if (std::hypot(b[0] - a[0], b[1] - a[1]) >= shortest) continue;
            merged[k] = {0.5f * (a[0] + b[0]), 0.5f * (a[1] + b[1])};
            merged.erase(merged.begin() + static_cast<std::ptrdiff_t>(k1));
            again = true;
        }
    }
    const std::size_t n = merged.size();
    Poly out;
    out.reserve(n * static_cast<std::size_t>(steps + 1));
    for (std::size_t k = 0; k < n; ++k) {
        const P2& v = merged[k];
        const P2& a = merged[(k + n - 1) % n];
        const P2& b = merged[(k + 1) % n];
        const float la = std::hypot(a[0] - v[0], a[1] - v[1]), lb = std::hypot(b[0] - v[0], b[1] - v[1]);
        if (la <= 1e-12f || lb <= 1e-12f) {
            out.push_back(v);
            continue;
        }
        const float ca = corners * 0.5f * la, cb = corners * 0.5f * lb;
        const P2 p0{v[0] + (a[0] - v[0]) * ca / la, v[1] + (a[1] - v[1]) * ca / la};
        const P2 p2{v[0] + (b[0] - v[0]) * cb / lb, v[1] + (b[1] - v[1]) * cb / lb};
        // The curve's tangent turns from A (into the corner) to B (out of it). Sampled at even turns of
        // the tangent rather than even t (with arms of unequal length an even t bunches the whole turn
        // at the short arm's end), and more samples on a sharper corner: no step turns more than
        // about 20 degrees.
        const float ax = v[0] - p0[0], ay = v[1] - p0[1], bx = p2[0] - v[0], by = p2[1] - v[1];
        const float turn = std::abs(std::atan2(ax * by - ay * bx, ax * bx + ay * by));
        const int pieces = std::clamp(static_cast<int>(std::ceil(turn / 0.35f)), steps, 12);
        const float angleA = std::atan2(ay, ax);
        const float sign = ax * by - ay * bx >= 0.0f ? 1.0f : -1.0f;
        // (At 1 the next corner's curve starts where this one ends: once.)
        const int last = corners >= 1.0f ? pieces - 1 : pieces;
        for (int j = 0; j <= last; ++j) {
            float u = static_cast<float>(j) / static_cast<float>(pieces);
            if (j > 0 && j < pieces) {
                const float phi = angleA + sign * turn * u;
                const float dx = std::cos(phi), dy = std::sin(phi);
                const float crossA = ax * dy - ay * dx, crossB = bx * dy - by * dx;
                if (std::abs(crossA - crossB) > 1e-20f) u = std::clamp(crossA / (crossA - crossB), 0.0f, 1.0f);
            }
            const float w = 1.0f - u;
            out.push_back({w * w * p0[0] + 2.0f * w * u * v[0] + u * u * p2[0], w * w * p0[1] + 2.0f * w * u * v[1] + u * u * p2[1]});
        }
    }
    return out;
}

// The outline as 4n points (n from its perimeter: about a quarter of its radius apart), its corners
// (turning more than 25 degrees) where they are and the other points even along it between them: the
// rings and the peak's patch (n x n quads) of a domed top, without loops crowding where the
// rounded corners had many points.
Poly evenOutline(const Poly& input, float rho, int* side) {
    *side = 0;
    if (input.size() < 3 || !(rho > 0.0f)) return input;
    // Points nearer the last kept than a hundredth of the radius are one (a cut's or a rounded
    // corner's sliver of an edge would make two corners at one place, and quads of no size).
    Poly poly;
    poly.reserve(input.size());
    const float least = 0.01f * rho;
    for (const P2& q : input) {
        if (poly.empty() || std::hypot(q[0] - poly.back()[0], q[1] - poly.back()[1]) >= least) poly.push_back(q);
    }
    while (poly.size() > 3 && std::hypot(poly.front()[0] - poly.back()[0], poly.front()[1] - poly.back()[1]) < least) poly.pop_back();
    const std::size_t count = poly.size();
    if (count < 3) return input;
    std::vector<float> lengths(count);
    float perimeter = 0.0f;
    for (std::size_t k = 0; k < count; ++k) {
        const P2& a = poly[k];
        const P2& b = poly[(k + 1) % count];
        lengths[k] = std::hypot(b[0] - a[0], b[1] - a[1]);
        perimeter += lengths[k];
    }
    if (!(perimeter > 0.0f)) return poly;
    std::vector<std::size_t> corners;
    for (std::size_t k = 0; k < count; ++k) {
        const P2& a = poly[(k + count - 1) % count];
        const P2& v = poly[k];
        const P2& b = poly[(k + 1) % count];
        const float ux = v[0] - a[0], uy = v[1] - a[1], wx = b[0] - v[0], wy = b[1] - v[1];
        if (std::abs(std::atan2(ux * wy - uy * wx, ux * wx + uy * wy)) > 0.44f) corners.push_back(k);
    }
    int n = std::clamp(static_cast<int>(std::lround(perimeter / (4.0f * 0.26f * rho))), 3, 10);
    while (static_cast<std::size_t>(4 * n) < corners.size()) ++n;
    n += n % 2;  // (even: the patch's middle rows run straight from a side's middle to the peak, a seam's way)
    *side = n;
    const std::size_t total = static_cast<std::size_t>(4 * n);
    if (corners.empty()) corners.push_back(0);
    // The spans from corner to corner, each its corner and points by its length (largest remainders).
    const std::size_t spans = corners.size();
    std::vector<float> spanLength(spans, 0.0f);
    for (std::size_t c = 0; c < spans; ++c) {
        std::size_t edges = (corners[(c + 1) % spans] + count - corners[c]) % count;
        if (edges == 0) edges = count;  // one corner: the whole outline
        for (std::size_t e = 0; e < edges; ++e) spanLength[c] += lengths[(corners[c] + e) % count];
    }
    const std::size_t extra = total - spans;
    std::vector<std::size_t> points(spans, 1);
    std::vector<std::pair<float, std::size_t>> remainders;
    std::size_t given = 0;
    for (std::size_t c = 0; c < spans; ++c) {
        const float share = static_cast<float>(extra) * spanLength[c] / perimeter;
        const auto whole = static_cast<std::size_t>(std::floor(share));
        points[c] += whole;
        given += whole;
        remainders.emplace_back(-(share - static_cast<float>(whole)), c);
    }
    std::sort(remainders.begin(), remainders.end());
    for (std::size_t r = 0; given < extra && r < remainders.size(); ++r, ++given) ++points[remainders[r].second];
    Poly out;
    out.reserve(total);
    for (std::size_t c = 0; c < spans; ++c) {
        // Along the outline from the corner, every spanLength / points.
        std::size_t k = corners[c];
        float along = 0.0f;  // the outline's length from the corner to vertex k
        for (std::size_t j = 0; j < points[c]; ++j) {
            const float want = spanLength[c] * static_cast<float>(j) / static_cast<float>(points[c]);
            while (along + lengths[k] < want) {
                along += lengths[k];
                k = (k + 1) % count;
            }
            const P2& a = poly[k];
            const P2& b = poly[(k + 1) % count];
            const float u = lengths[k] > 0.0f ? std::clamp((want - along) / lengths[k], 0.0f, 1.0f) : 0.0f;
            out.push_back({a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u});
        }
    }
    return out;
}

// A plate vertex as the UV unfolding reads it: its part (0 the top, 1 the wall, 2 the underside),
// its place on the cell's plane before any lean (`plane`), where it is on the plate (`at`, local
// units, the lean in), how high up the wall (`z`), the ring it is on (-1 none: the peak's patch, a
// placed point), its place round the outline (`k`) and whether it is on the seam's spoke.
struct UvVertex {
    int part = 0;
    P2 plane{};
    Vec3f at{};
    float z = 0.0f;
    int ring = -1;
    int k = -1;
    bool onSeam = false;  // on the spoke the seam runs up (its angle round the middle 0)
};

// Above this much surface over its footprint the top is cut from its rim to its peak on its side
// facing down (away from UV Up) and opens like a cone; with less it unfolds whole.
constexpr float kSeamAbove = 1.35f;
// A wall taller than this share of the plate's radius (on a top not cut) is a shell of its own: two
// strips round it, cut where the top would be (down) and across from there.
constexpr float kOwnWallAbove = 0.3f;

// The plate's UVs, in its 0-1 square, as a hand-made layout has them:
//  - the front shell: the top (and a thin wall, unfolded round it as a skirt) at its own lengths,
//    upright (`down`, a unit direction on the plane: the world's down there, its UVs' -v); a tall
//    dome cut from its rim up to its peak on its down side and opened round its peak (peak up);
//  - the back shell: the underside as it lies, seen from below (never mirrored) and never cut, at
//    the same texel density, its middle on the front's (the two overlap);
//  - a tall wall (on a top not cut): two strips, the wall's height up each, below the front.
// The vertices along a seam are made twice (each side its own UV; To Mesh welds them back).
void unfoldPlateUvs(Plate* plate, std::vector<UvVertex> info, P2 c, float rho, P2 down, P2 seamWay, float wallTop) {
    std::vector<std::uint32_t>& tris = plate->triangles;
    if (info.size() != plate->points.size() || tris.empty() || !(rho > 0.0f)) return;
    const std::size_t triCount = tris.size() / 3;
    // Turned so `down` is +y, about the middle (lengths kept).
    {
        const float dl = std::hypot(down[0], down[1]);
        if (!(dl > 1e-6f)) down = {0.0f, 1.0f};
        else down = {down[0] / dl, down[1] / dl};
        auto turned = [&](float x, float y) {
            x -= c[0];
            y -= c[1];
            return P2{x * down[1] - y * down[0], x * down[0] + y * down[1]};
        };
        for (UvVertex& u : info) {
            u.plane = turned(u.plane[0], u.plane[1]);
            const P2 q = turned(u.at.x, u.at.y);
            u.at = {q[0], q[1], u.at.z};
        }
        seamWay = turned(seamWay[0] + c[0], seamWay[1] + c[1]);
        c = {0.0f, 0.0f};
    }
    // A copy of vertex v (a seam's other side): every per-vertex array, and its info.
    auto copyOf = [&](std::uint32_t v) {
        const auto n = static_cast<std::uint32_t>(plate->points.size());
        plate->points.push_back(plate->points[v]);
        plate->normals.push_back(plate->normals[v]);
        plate->tangents.push_back(plate->tangents[v]);
        plate->uvs.push_back(plate->uvs[v]);
        plate->colors.push_back(plate->colors[v]);
        info.push_back(info[v]);
        return n;
    };
    // The quads: two triangles in a row sharing an edge (wound opposite ways), as To Mesh pairs
    // them. A quad is cut, split and given a part whole, so it stays one face.
    std::vector<std::int64_t> mate(triCount, -1);
    for (std::size_t t = 0; t + 1 < triCount;) {
        const std::uint32_t* a = &tris[3 * t];
        const std::uint32_t* b = &tris[3 * (t + 1)];
        bool shares = false;
        for (int i = 0; i < 3 && !shares; ++i) {
            for (int j = 0; j < 3 && !shares; ++j) shares = b[j] == a[(i + 1) % 3] && b[(j + 1) % 3] == a[i];
        }
        if (shares) {
            mate[t] = static_cast<std::int64_t>(t + 1);
            mate[t + 1] = static_cast<std::int64_t>(t);
            t += 2;
        } else {
            t += 1;
        }
    }
    // The triangles of t's face (itself, and its quad's other half).
    auto faceOf = [&](std::size_t t) {
        std::vector<std::size_t> f{t};
        if (mate[t] >= 0) f.push_back(static_cast<std::size_t>(mate[t]));
        return f;
    };
    // A face's part: the underside's if any of its points is (it is all of them), else the wall's if
    // any is, else the top's.
    auto partOf = [&](std::size_t t) {
        int part = 0;
        for (const std::size_t q : faceOf(t)) {
            for (int j = 0; j < 3; ++j) part = std::max(part, info[tris[3 * q + static_cast<std::size_t>(j)]].part);
        }
        return part;
    };
    // The top's surface over its footprint, and the wall's height.
    double surface = 0.0, footprint = 0.0;
    float wall = 0.0f;
    for (std::size_t t = 0; t < triCount; ++t) {
        const std::uint32_t a = tris[3 * t], b = tris[3 * t + 1], d = tris[3 * t + 2];
        for (const std::uint32_t v : {a, b, d}) {
            if (info[v].part == 1) wall = std::max(wall, info[v].z);
        }
        if (partOf(t) != 0) continue;
        surface += 0.5 * static_cast<double>((info[b].at - info[a].at).cross(info[d].at - info[a].at).length());
        const P2 &pa = info[a].plane, &pb = info[b].plane, &pd = info[d].plane;
        footprint += 0.5 * std::abs(static_cast<double>((pb[0] - pa[0]) * (pd[1] - pa[1]) - (pb[1] - pa[1]) * (pd[0] - pa[0])));
    }
    if (!(footprint > 0.0)) return;
    if (wall > 0.0f) wall = std::max(wall, wallTop);  // (its top: the rim's height)
    const float ratio = static_cast<float>(surface / footprint);
    const bool seam = ratio > kSeamAbove;
    const bool ownWall = !seam && wall > kOwnWallAbove * rho;
    // A wall not a shell of its own is the front's (its skirt).
    if (!ownWall) {
        for (UvVertex& u : info) {
            if (u.part == 1) u.part = 0;
        }
    }

    // Each vertex's angle round the middle from the seam's spoke (about down; toward +x, 0 to 2 pi),
    // the spoke's own 0 (so the seam runs straight up it, from the rim to the peak, never zigzagging
    // round it from face to face); the middle has none.
    const float seamAt = std::hypot(seamWay[0], seamWay[1]) > 1e-12f ? std::atan2(seamWay[0], seamWay[1]) : 0.0f;
    std::vector<float> angle(info.size(), -1.0f);
    for (std::size_t v = 0; v < info.size(); ++v) {
        const float dx = info[v].plane[0], dy = info[v].plane[1];
        if (std::hypot(dx, dy) < 1e-3f * rho) continue;
        if (info[v].onSeam) {
            angle[v] = 0.0f;
            continue;
        }
        float a = std::atan2(dx, dy) - seamAt;
        while (a < 0.0f) a += 2.0f * kPi;
        while (a >= 2.0f * kPi) a -= 2.0f * kPi;
        angle[v] = a;
    }
    // The cut down +y: a triangle across it (its angles more than half a turn apart) takes copies
    // of its vertices just past it, a turn on (the front where it is cut, a wall of its own where its
    // first strip starts). Never the underside.
    std::vector<std::int64_t> wrapped(info.size(), -1);  // v -> its copy a turn on
    std::vector<char> isCopy(info.size(), 0);
    std::vector<std::uint32_t> originalOf(info.size());
    for (std::size_t v = 0; v < originalOf.size(); ++v) originalOf[v] = static_cast<std::uint32_t>(v);
    for (std::size_t t = 0; t < triCount; ++t) {
        const int part = partOf(t);
        if (!(part == 0 ? seam : part == 1)) continue;
        float lo = 1e9f, hi = -1e9f;
        for (const std::size_t q : faceOf(t)) {
            for (int j = 0; j < 3; ++j) {
                const float a = angle[originalOf[tris[3 * q + static_cast<std::size_t>(j)]]];
                if (a < 0.0f) continue;
                lo = std::min(lo, a);
                hi = std::max(hi, a);
            }
        }
        if (!(hi - lo > kPi)) continue;
        for (int j = 0; j < 3; ++j) {
            std::uint32_t& v = tris[3 * t + static_cast<std::size_t>(j)];
            if (angle[v] < 0.0f || angle[v] >= kPi || isCopy[v]) continue;
            if (wrapped[v] < 0) {
                const std::uint32_t n = copyOf(v);
                wrapped.resize(info.size(), -1);
                isCopy.resize(info.size(), 0);
                angle.push_back(angle[v] + 2.0f * kPi);
                originalOf.push_back(v);
                isCopy[n] = 1;
                wrapped[v] = n;
            }
            v = static_cast<std::uint32_t>(wrapped[v]);
        }
    }

    // The front: its points, their edges, and its peak (the point nearest the middle on the plane).
    std::vector<P2> uv(info.size(), P2{0.0f, 0.0f});
    std::vector<char> onFront(info.size(), 0);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (std::size_t t = 0; t < triCount; ++t) {
        if (partOf(t) != 0) continue;
        for (int j = 0; j < 3; ++j) {
            const std::uint32_t a = tris[3 * t + static_cast<std::size_t>(j)], b = tris[3 * t + static_cast<std::size_t>((j + 1) % 3)];
            onFront[a] = 1;
            edges.push_back({std::min(a, b), std::max(a, b)});
        }
    }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    std::size_t peak = 0;
    float nearest = std::numeric_limits<float>::max();
    for (std::size_t v = 0; v < info.size(); ++v) {
        if (!onFront[v] || isCopy[v]) continue;
        const float d = std::hypot(info[v].plane[0], info[v].plane[1]) - 1e-3f * info[v].at.z;  // (the higher of equals)
        if (d < nearest) {
            nearest = d;
            peak = v;
        }
    }
    // The front's points at one place (the plate's own twins: a wall's ring met by the top's, a
    // crease's two sides), one UV: the shell never torn where no seam is cut.
    std::vector<std::vector<std::uint32_t>> twins;
    {
        std::map<std::tuple<long, long, long>, std::vector<std::uint32_t>> at;
        const float q = 1e5f / std::max(rho, 1e-12f);
        for (std::size_t v = 0; v < info.size(); ++v) {
            if (!onFront[v] || isCopy[v]) continue;
            const Vec3f& p = info[v].at;
            at[{std::lround(p.x * q), std::lround(p.y * q), std::lround(p.z * q)}].push_back(static_cast<std::uint32_t>(v));
        }
        for (auto& [key, list] : at) {
            if (list.size() > 1) twins.push_back(std::move(list));
        }
    }
    auto weld = [&] {
        for (const auto& list : twins) {
            P2 m{0.0f, 0.0f};
            for (const std::uint32_t v : list) m = {m[0] + uv[v][0], m[1] + uv[v][1]};
            const float n = static_cast<float>(list.size());
            for (const std::uint32_t v : list) uv[v] = {m[0] / n, m[1] / n};
        }
    };
    // Each edge pulled toward its length on the plate, from `uv`; kept unless it folds the front.
    auto relaxed = [&](int rounds) {
        weld();
        const std::vector<P2> start = uv;
        for (int it = 0; it < rounds; ++it) {
            for (const auto& [a, b] : edges) {
                const float want = (info[b].at - info[a].at).length();
                const float dx = uv[b][0] - uv[a][0], dy = uv[b][1] - uv[a][1], l = std::hypot(dx, dy);
                if (!(l > 1e-12f)) continue;
                const float k = 0.5f * (l - want) / l;
                uv[a] = {uv[a][0] + dx * k, uv[a][1] + dy * k};
                uv[b] = {uv[b][0] - dx * k, uv[b][1] - dy * k};
            }
            weld();
        }
        std::size_t folded = 0, counted = 0;
        for (std::size_t t = 0; t < triCount; ++t) {
            if (partOf(t) != 0) continue;
            const P2 &a = uv[tris[3 * t]], &b = uv[tris[3 * t + 1]], &d = uv[tris[3 * t + 2]];
            const P2 &sa = start[tris[3 * t]], &sb = start[tris[3 * t + 1]], &sd = start[tris[3 * t + 2]];
            const float now = (b[0] - a[0]) * (d[1] - a[1]) - (b[1] - a[1]) * (d[0] - a[0]);
            const float was = (sb[0] - sa[0]) * (sd[1] - sa[1]) - (sb[1] - sa[1]) * (sd[0] - sa[0]);
            ++counted;
            folded += now * was < 0.0f;
        }
        if (folded * 100 > counted) uv = start;  // (folded: as it was)
    };
    if (!seam) {
        // Whole: from where it lies on the plane (a skirt's point out from the rim by its depth
        // down the wall), its edges pulled to their lengths; upright (down to -v: turned half round).
        for (std::size_t v = 0; v < info.size(); ++v) {
            if (!onFront[v]) continue;
            P2 q = info[v].plane;
            if (info[v].ring >= 0 && wall > 0.0f && info[v].z < wall) {
                const float l = std::hypot(q[0], q[1]);
                if (l > 0.0f) {
                    const float out = (wall - info[v].z) / l;
                    q = {q[0] * (1.0f + out), q[1] * (1.0f + out)};
                }
            }
            uv[v] = {-q[0], -q[1]};
        }
        if (ratio > 1.0005f || wall > 0.0f) relaxed(40);
    } else {
        // Cut: opened round its peak (the peak up, the rim's side across from the cut down). Each
        // ring's points as far from the peak as up their own line of the dome (ring to ring at their
        // place on the outline; the peak's patch straight to the peak), spread round by their length
        // along the ring from the cut: a share of the turn, the ring's length over the circle's at
        // that distance. The wall's rings carry on below the top's.
        std::map<int, std::vector<std::uint32_t>> rings;  // ring -> its points (originals)
        for (std::size_t v = 0; v < info.size(); ++v) {
            if (onFront[v] && !isCopy[v] && info[v].ring >= 0) rings[info[v].ring].push_back(static_cast<std::uint32_t>(v));
        }
        std::vector<float> far(info.size(), -1.0f);
        for (std::size_t v = 0; v < info.size(); ++v) {
            if (onFront[v] && info[v].ring < 0) far[v] = (info[v].at - info[peak].at).length();
        }
        // The rings from the peak out (by their mean straight distance from it).
        std::vector<std::pair<float, int>> order;
        for (const auto& [id, list] : rings) {
            float mean = 0.0f;
            for (const std::uint32_t v : list) mean += (info[v].at - info[peak].at).length();
            order.push_back({mean / static_cast<float>(std::max<std::size_t>(list.size(), 1)), id});
        }
        std::sort(order.begin(), order.end());
        std::map<int, std::uint32_t> inner;  // outline place -> its point on the ring inside
        for (const auto& [unused, id] : order) {
            std::map<int, std::uint32_t> here;
            for (const std::uint32_t v : rings[id]) {
                const auto it = inner.find(info[v].k);
                far[v] = it == inner.end() ? (info[v].at - info[peak].at).length() : far[it->second] + (info[v].at - info[it->second].at).length();
                here[info[v].k] = v;
            }
            inner.swap(here);
        }
        std::vector<float> turn(info.size(), -1.0f);
        float innermost = 1.0f, innermostAt = std::numeric_limits<float>::max();  // the ring nearest the peak's share
        for (auto& [id, list] : rings) {
            if (list.size() < 3) continue;
            std::sort(list.begin(), list.end(), [&](std::uint32_t a, std::uint32_t b) { return angle[a] < angle[b]; });
            // Round the ring from the cut, each step its length over its distance from the peak (so
            // its length in UVs is its own, however far each point is: a leaning dome's).
            const auto n = list.size();
            auto distance = [&](std::uint32_t v) { return std::max(far[v], 1e-6f * rho); };
            const float closing = (info[list.front()].at - info[list.back()].at).length();
            const float closingTurn = closing / (0.5f * (distance(list.front()) + distance(list.back())));
            std::vector<float> at(n, 0.5f * closingTurn);  // (the first half a step past the cut)
            for (std::size_t q = 1; q < n; ++q) {
                const float l = (info[list[q]].at - info[list[q - 1]].at).length();
                at[q] = at[q - 1] + l / (0.5f * (distance(list[q]) + distance(list[q - 1])));
            }
            float total = at.back() + 0.5f * closingTurn;
            const float most = 2.0f * kPi * 0.999f;  // (never round past itself)
            const float squeeze = total > most ? most / total : 1.0f;
            total *= squeeze;
            float mean = 0.0f;
            for (const std::uint32_t v : list) mean += far[v];
            mean /= static_cast<float>(n);
            if (mean < innermostAt) {
                innermostAt = mean;
                innermost = total / (2.0f * kPi);
            }
            for (std::size_t q = 0; q < n; ++q) {
                const float a = kPi - 0.5f * total + at[q] * squeeze;
                turn[list[q]] = a;
                if (wrapped[list[q]] >= 0) turn[static_cast<std::size_t>(wrapped[list[q]])] = a + total;
            }
        }
        for (std::size_t v = 0; v < info.size(); ++v) {
            if (!onFront[v]) continue;
            const std::uint32_t o = originalOf[v];
            const float r = far[o] >= 0.0f ? far[o] : (info[v].at - info[peak].at).length();
            float a = turn[v];
            if (a < 0.0f) a = angle[v] < 0.0f ? kPi : kPi + innermost * (angle[v] - kPi);  // (the peak's patch)
            uv[v] = {r * std::sin(a), r * std::cos(a)};
        }
        relaxed(20);
    }
    float u0 = std::numeric_limits<float>::max(), v0 = u0, u1 = -u0, v1 = -u0;
    for (std::size_t v = 0; v < info.size(); ++v) {
        if (!onFront[v]) continue;
        u0 = std::min(u0, uv[v][0]);
        v0 = std::min(v0, uv[v][1]);
        u1 = std::max(u1, uv[v][0]);
        v1 = std::max(v1, uv[v][1]);
    }
    if (!(u1 >= u0)) return;

    // The back: the underside as it lies seen from below (the front's planar view, mirrored left to
    // right), its middle on the front's. Its rim's points (shared with the wall's foot or the
    // front's skirt) take copies of their own.
    {
        std::map<std::uint32_t, std::uint32_t> own;  // vertex -> the back's
        std::vector<char> shared(info.size(), 0);    // on a front or wall triangle too
        for (std::size_t q = 0; q < triCount; ++q) {
            if (partOf(q) == 2) continue;
            for (int j = 0; j < 3; ++j) shared[tris[3 * q + static_cast<std::size_t>(j)]] = 1;
        }
        float b0 = std::numeric_limits<float>::max(), b1 = -b0, c0 = b0, c1 = -b0;
        std::vector<std::uint32_t> backs;
        for (std::size_t t = 0; t < triCount; ++t) {
            if (partOf(t) != 2) continue;
            for (int j = 0; j < 3; ++j) {
                std::uint32_t& v = tris[3 * t + static_cast<std::size_t>(j)];
                auto it = own.find(v);
                if (it == own.end()) {
                    std::uint32_t w = v;
                    if (v < shared.size() && shared[v]) {
                        w = copyOf(v);
                        uv.push_back(uv[v]);
                        angle.push_back(angle[v]);
                        wrapped.push_back(-1);
                        isCopy.push_back(1);
                        originalOf.push_back(originalOf[v]);
                        onFront.push_back(0);
                    }
                    uv[w] = {info[w].plane[0], -info[w].plane[1]};
                    b0 = std::min(b0, uv[w][0]);
                    b1 = std::max(b1, uv[w][0]);
                    c0 = std::min(c0, uv[w][1]);
                    c1 = std::max(c1, uv[w][1]);
                    backs.push_back(w);
                    it = own.emplace(v, w).first;
                }
                v = it->second;
            }
        }
        const float du = 0.5f * (u0 + u1) - 0.5f * (b0 + b1), dv = 0.5f * (v0 + v1) - 0.5f * (c0 + c1);
        for (const std::uint32_t w : backs) uv[w] = {uv[w][0] + du, uv[w][1] + dv};
        // Within the front's outline, always (shrunk if it must be, never grown): its middle at the
        // front's deepest place.
        std::vector<Uv> outer;
        for (std::size_t t = 0; t < triCount; ++t) {
            const std::uint32_t* q = &tris[3 * t];
            if (!onFront[q[0]] || !onFront[q[1]] || !onFront[q[2]]) continue;
            for (int j = 0; j < 3; ++j) outer.push_back(uv[q[j]]);
        }
        std::map<std::uint32_t, std::uint32_t> slot;
        std::vector<Uv> shell;
        for (const std::uint32_t w : backs) {
            slot[w] = static_cast<std::uint32_t>(shell.size());
            shell.push_back(uv[w]);
        }
        std::vector<std::array<std::uint32_t, 2>> backEdges;
        for (std::size_t t = 0; t < triCount; ++t) {
            if (partOf(t) != 2) continue;
            for (int j = 0; j < 3; ++j) {
                const auto a = slot.find(tris[3 * t + static_cast<std::size_t>(j)]), b = slot.find(tris[3 * t + static_cast<std::size_t>((j + 1) % 3)]);
                if (a != slot.end() && b != slot.end()) backEdges.push_back({a->second, b->second});
            }
        }
        fitShellInside(outer, shell, backEdges);
        for (const std::uint32_t w : backs) uv[w] = shell[slot[w]];
    }

    // A tall wall: its own shell, two strips (from the cut down +y round to across from it, and on
    // round back to the cut), each its length round the outline along u and the wall's height up v
    // (the top's edge up), below the front. A wall triangle on the top's rim (a bevel shares it)
    // takes its own copies of those vertices; the second strip's start, copies of its own.
    if (ownWall) {
        std::vector<std::pair<float, P2>> round;  // each place round the outline (by angle)
        for (std::size_t v = 0; v < info.size(); ++v) {
            if (info[v].part == 1 && !isCopy[v] && angle[v] >= 0.0f) round.push_back({angle[v], info[v].plane});
        }
        std::sort(round.begin(), round.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        round.erase(std::unique(round.begin(), round.end(), [](const auto& a, const auto& b) { return std::abs(a.first - b.first) < 1e-6f; }),
                    round.end());
        std::vector<float> lengthAt(round.size(), 0.0f);
        for (std::size_t k = 1; k < round.size(); ++k) {
            lengthAt[k] = lengthAt[k - 1] + std::hypot(round[k].second[0] - round[k - 1].second[0], round[k].second[1] - round[k - 1].second[1]);
        }
        const float total = round.empty() ? 0.0f
                                          : lengthAt.back() + std::hypot(round.front().second[0] - round.back().second[0],
                                                                         round.front().second[1] - round.back().second[1]);
        auto lengthOf = [&](float a) {
            if (a < 0.0f || round.empty()) return 0.0f;
            const bool past = a >= 2.0f * kPi - 1e-6f;
            if (past) a -= 2.0f * kPi;
            const auto it = std::lower_bound(round.begin(), round.end(), a - 1e-6f, [](const auto& e, float x) { return e.first < x; });
            const std::size_t k = std::min<std::size_t>(static_cast<std::size_t>(it - round.begin()), round.size() - 1);
            return lengthAt[k] + (past ? total : 0.0f);
        };
        // The second strip starts at the outline's place nearest across from the cut.
        float half = total * 0.5f;
        for (std::size_t k = 0; k < round.size(); ++k) {
            if (round[k].first >= kPi - 1e-6f) {
                half = lengthAt[k];
                break;
            }
        }
        const float gap = 0.04f * std::max(u1 - u0, v1 - v0);
        std::map<std::pair<std::uint32_t, int>, std::uint32_t> inStrip;  // (vertex, strip) -> its vertex there
        std::vector<std::uint32_t> inEach[2];
        for (std::size_t t = 0; t < triCount; ++t) {
            if (partOf(t) != 1) continue;
            float mean = 0.0f;
            int counted = 0;
            for (const std::size_t q : faceOf(t)) {
                for (int j = 0; j < 3; ++j) {
                    const float a = angle[tris[3 * q + static_cast<std::size_t>(j)]];
                    if (a < 0.0f) continue;
                    mean += lengthOf(a);
                    ++counted;
                }
            }
            mean /= static_cast<float>(std::max(counted, 1));
            const int strip = mean < half ? 0 : 1;
            for (int j = 0; j < 3; ++j) {
                std::uint32_t& v = tris[3 * t + static_cast<std::size_t>(j)];
                const auto key = std::make_pair(v, strip);
                auto it = inStrip.find(key);
                if (it == inStrip.end()) {
                    // The first strip a wall vertex is on keeps it (a top's rim vertex: a copy).
                    const bool claimed = info[v].part != 1 || inStrip.count({v, 1 - strip}) != 0;
                    const std::uint32_t w = claimed ? copyOf(v) : v;
                    if (w != v) {
                        uv.push_back(uv[v]);
                        angle.push_back(angle[v]);
                        wrapped.push_back(-1);
                        isCopy.push_back(1);
                        originalOf.push_back(originalOf[v]);
                        onFront.push_back(0);
                    }
                    float along = lengthOf(angle[v]);
                    if (strip == 1 && along < half - 1e-6f) along += total;  // (round past the cut)
                    if (strip == 0 && along > half + 1e-6f) along -= total;
                    const float up = info[v].part == 1 ? info[v].z : wall;  // (a rim vertex: the wall's top)
                    uv[w] = {along - (strip == 1 ? half : 0.0f), up};
                    inEach[strip].push_back(w);
                    it = inStrip.emplace(key, w).first;
                }
                v = it->second;
            }
        }
        // Each strip read from outside (u along the outline as seen from out there, its top up),
        // under the front, one below the other.
        float below = v0 - gap;
        for (int strip = 0; strip < 2; ++strip) {
            if (inEach[strip].empty()) continue;
            std::vector<char> mine(info.size(), 0);
            for (const std::uint32_t w : inEach[strip]) mine[w] = 1;
            double signedArea = 0.0;
            for (std::size_t t = 0; t < triCount; ++t) {
                const std::uint32_t a = tris[3 * t], b = tris[3 * t + 1], d = tris[3 * t + 2];
                if (!mine[a] || !mine[b] || !mine[d]) continue;
                signedArea += static_cast<double>((uv[b][0] - uv[a][0]) * (uv[d][1] - uv[a][1]) - (uv[b][1] - uv[a][1]) * (uv[d][0] - uv[a][0]));
            }
            float lo = std::numeric_limits<float>::max(), hi = -lo;
            for (const std::uint32_t w : inEach[strip]) {
                lo = std::min(lo, uv[w][0]);
                hi = std::max(hi, uv[w][0]);
            }
            const bool flip = signedArea < 0.0;
            for (const std::uint32_t w : inEach[strip]) {
                const float u = flip ? hi - uv[w][0] : uv[w][0] - lo;
                uv[w] = {u0 + u, below - wall + uv[w][1]};
            }
            below -= wall + gap;
        }
    }

    // Into the plate's 0-1 square, one scale for all its shells (one texel density): the box of
    // every UV a triangle uses.
    float lo0 = std::numeric_limits<float>::max(), lo1 = lo0, hi0 = -lo0, hi1 = -lo0;
    for (const std::uint32_t v : tris) {
        lo0 = std::min(lo0, uv[v][0]);
        lo1 = std::min(lo1, uv[v][1]);
        hi0 = std::max(hi0, uv[v][0]);
        hi1 = std::max(hi1, uv[v][1]);
    }
    const float size = std::max({hi0 - lo0, hi1 - lo1, 1e-12f});
    plate->uvs.resize(info.size());
    for (std::size_t v = 0; v < info.size(); ++v) {
        plate->uvs[v] = {std::clamp((uv[v][0] - lo0) / size, 0.0f, 1.0f), std::clamp((uv[v][1] - lo1) / size, 0.0f, 1.0f)};
    }
}

void makePlate(const Tiling& tiling, std::size_t i, const InstanceSet::Placed& placed, bool flat, const VoronoiScaleSources& sources,
               Plate* plate) {
    const Site& s = tiling.sites()[i];
    const InstanceSet::Instance& inst = tiling.instanceOf(s);
    Poly cell;
    if (!tiling.polygon(i, true, &cell)) return;
    const int steps = inst.cellType == 2 ? 2 : 5;
    Poly outline;
    int side = 0;
    P2 c{0.0f, 0.0f};
    float area = 0.0f;
    std::size_t m = 0;
    bool bent = false;
    // The outline (corners rounded by `corners`) and the middle its rings shrink to. Each ring is the
    // outline scaled about the middle, so the middle must see the whole outline from inside it (a
    // star's centre): else the rings cross each other and the outline. The centroid, or for a cell
    // bent round a part (not seen whole from its centroid) the nearest point to it on the way from
    // the site; where that still misses some of it, the middle of the outline's kernel (the points
    // that see all of it). False: no middle sees all of it.
    auto shape = [&](float corners) {
        outline = rounded(cell, corners, steps);
        // A mesh's top: the outline even (4 x side points), for its rings and the peak's patch.
        side = 0;
        if (!flat && outline.size() >= 3) {
            const float area0 = areaOf(outline, nullptr);
            if (area0 <= 0.0f) return false;
            outline = evenOutline(outline, std::sqrt(area0 / kPi), &side);
        }
        area = areaOf(outline, &c);
        m = outline.size();
        if (area <= 0.0f || m < 3) return false;
        // A cell bent round a part (its outline turning back somewhere): its rings no rounder than it.
        bent = false;
        for (std::size_t k = 0; k < m && !bent; ++k) {
            const P2& a = outline[k];
            const P2& b = outline[(k + 1) % m];
            const P2& d = outline[(k + 2) % m];
            const float ux = b[0] - a[0], uy = b[1] - a[1], vx = d[0] - b[0], vy = d[1] - b[1];
            const float lengths = std::hypot(ux, uy) * std::hypot(vx, vy);
            bent = lengths > 0.0f && (ux * vy - uy * vx) < -0.17f * lengths;  // turning back more than ~10 degrees
        }
        {
            float most = 1.0f;
            for (std::size_t k = 0; k < m && most >= 0.0f; ++k) {
                const P2& a = outline[k];
                const P2& b = outline[(k + 1) % m];
                const float ex = b[0] - a[0], ey = b[1] - a[1];
                if (ex * ex + ey * ey <= 0.0f) continue;
                const float f0 = ex * (-a[1]) - ey * (-a[0]), f1 = ex * (c[1] - a[1]) - ey * (c[0] - a[0]);
                if (f1 >= 0.0f) continue;
                most = f0 > 0.0f ? std::min(most, f0 / (f0 - f1)) : -1.0f;
            }
            if (most >= 0.0f && most < 1.0f) c = {c[0] * 0.9f * most, c[1] * 0.9f * most};
        }
        const float least = 1e-4f * std::sqrt(area / kPi);  // (a point on an edge's line: not inside)
        auto sees = [&](const P2& q) {
            for (std::size_t k = 0; k < m; ++k) {
                const P2& a = outline[k];
                const P2& b = outline[(k + 1) % m];
                const float ex = b[0] - a[0], ey = b[1] - a[1], l = std::hypot(ex, ey);
                if (l <= 0.0f) continue;
                if ((ex * (q[1] - a[1]) - ey * (q[0] - a[0])) / l < least) return false;
            }
            return true;
        };
        if (sees(c)) return true;
        Poly kernel = outline, scratch;
        for (std::size_t k = 0; k < m && kernel.size() >= 3; ++k) {
            const P2& a = outline[k];
            const P2& b = outline[(k + 1) % m];
            const float ex = b[0] - a[0], ey = b[1] - a[1], l = std::hypot(ex, ey);
            if (l <= 0.0f) continue;
            // Left of each edge (the outline runs counter-clockwise), a little in.
            clip(kernel, ey / l, -ex / l, (ey * a[0] - ex * a[1]) / l - 2.0f * least, scratch);
        }
        P2 middle;
        if (kernel.size() < 3 || areaOf(kernel, &middle) <= 0.0f || !sees(middle)) return false;
        c = middle;
        return true;
    };
    // A rounded outline no middle sees whole (its corners' curves cutting in where a cell is bent
    // round a part): the cell's own outline, which its site sees whole.
    if (!shape(inst.corners) && !(inst.corners > 0.0f && shape(0.0f)) && (area <= 0.0f || m < 3)) return;
    // A scrap (a cell cut to a sliver at a part or the skin's edge): no plate.
    if (area < 0.1f * kPi * 0.25f * s.spacing * s.spacing) return;
    const float rho = std::sqrt(area / kPi);
    // The dome's rings: the outline at its rim, rounder toward its peak (there an ellipse of the
    // cell's own spread), so no crease runs up the dome from a corner.
    std::vector<P2> toward(m);
    std::vector<float> radius(m), oval(m);
    {
        double sxx = 0.0, syy = 0.0, sxy = 0.0, twice = 0.0;
        for (std::size_t k = 0; k < m; ++k) {
            const double x0 = outline[k][0] - c[0], y0 = outline[k][1] - c[1];
            const double x1 = outline[(k + 1) % m][0] - c[0], y1 = outline[(k + 1) % m][1] - c[1];
            const double cr = x0 * y1 - x1 * y0;
            twice += cr;
            sxx += cr * (x0 * x0 + x0 * x1 + x1 * x1);
            syy += cr * (y0 * y0 + y0 * y1 + y1 * y1);
            sxy += cr * (x0 * y1 + 2.0 * x0 * y0 + 2.0 * x1 * y1 + x1 * y0);
        }
        // The second moments over the area: x^2 sxx / 12, y^2 syy / 12, xy sxy / 24 (area twice / 2).
        const double half = 0.5 * twice;
        const bool known = std::abs(half) > 1e-30;
        const double cxx = known ? sxx / (12.0 * half) : 0.0, cyy = known ? syy / (12.0 * half) : 0.0;
        const double cxy = known ? sxy / (24.0 * half) : 0.0;
        const double det = cxx * cyy - cxy * cxy;
        for (std::size_t k = 0; k < m; ++k) {
            const float dx = outline[k][0] - c[0], dy = outline[k][1] - c[1];
            radius[k] = std::hypot(dx, dy);
            toward[k] = radius[k] > 1e-20f ? P2{dx / radius[k], dy / radius[k]} : P2{0.0f, 0.0f};
            // The ellipse of the same moments (a disc of radius r has r^2 / 4 on each axis): its
            // radius toward u is 2 / sqrt(u . C^-1 u).
            const double ux = toward[k][0], uy = toward[k][1];
            const double q = det > 0.0 ? (cyy * ux * ux - 2.0 * cxy * ux * uy + cxx * uy * uy) / det : 0.0;
            oval[k] = q > 0.0 ? static_cast<float>(2.0 / std::sqrt(q)) : radius[k];
            if (bent) oval[k] = std::min(oval[k], radius[k]);  // each ring inside the one round it
        }
    }
    const float thickness = std::max(inst.thickness, 0.0f) * rho;
    const float bevel = thickness > 0.0f ? std::clamp(inst.bevel, 0.0f, 1.0f) * std::min(thickness, 0.5f * rho) : 0.0f;
    const float bulge = std::max(inst.bulge, 0.0f) * 0.5f * rho;
    const float inner = rho > 0.0f ? std::max(1.0f - bevel / rho, 0.05f) : 1.0f;  // the bevel's inner ring
    const float domeTop = !flat && bevel > 0.0f ? inner : 1.0f;                       // the dome's outer ring
    // The top's height at ring s (1 the rim, 0 the peak): the bulge's dome over the whole cell.
    auto domeAt = [&](float ringScale) { return thickness + bulge * (1.0f - ringScale * ringScale); };
    // A ring's point: the outline scaled about the middle (rounder toward the peak).
    auto ringAt = [&](float s, std::size_t k) {
        float w = s < domeTop ? std::clamp(1.0f - s / domeTop, 0.0f, 1.0f) : 0.0f;
        w = w * w * (3.0f - 2.0f * w);
        const float r = s * (radius[k] + (oval[k] - radius[k]) * w);
        return P2{c[0] + toward[k][0] * r, c[1] + toward[k][1] * r};
    };

    // The layers (each a ring of the outline scaled about its middle by `s`, at height z; or the
    // middle point), and which group (top, wall, bottom: hard edges between) each vertex is in.
    struct Vertex {
        float s;
        int k;  // its place on the outline, -1 the middle
        float z;
        int group;
        float t;
        float f = 0.0f;  // (the peak's patch) that share of the way on to the outline's next place
        bool placed = false;  // (the peak's patch, evened out) at `xy`, not by s, k and f
        P2 xy{};
    };
    std::vector<Vertex> verts;
    std::vector<std::uint32_t>& tris = plate->triangles;
    std::size_t patchOffset = m;  // the peak's patch as laid: its corner's place on the ring (m: none)
    auto ring = [&](float s, float z, int group) {
        const auto first = static_cast<std::uint32_t>(verts.size());
        for (std::size_t k = 0; k < m; ++k) verts.push_back({s, static_cast<int>(k), z, group, 1.0f - s});
        return first;
    };
    auto middle = [&](float z, int group) {
        verts.push_back({0.0f, -1, z, group, 0.0f});
        return static_cast<std::uint32_t>(verts.size() - 1);
    };
    // Quads between rings a (outer, or lower) and b; a fan from a ring to its middle (`down`: facing down).
    auto band = [&](std::uint32_t a, std::uint32_t b) {
        for (std::uint32_t k = 0; k < m; ++k) {
            const std::uint32_t k1 = (k + 1) % static_cast<std::uint32_t>(m);
            tris.insert(tris.end(), {a + k, a + k1, b + k1, a + k, b + k1, b + k});
        }
    };
    auto fan = [&](std::uint32_t a, std::uint32_t mid, bool down) {
        for (std::uint32_t k = 0; k < m; ++k) {
            const std::uint32_t k1 = (k + 1) % static_cast<std::uint32_t>(m);
            if (down) {
                tris.insert(tris.end(), {a + k1, a + k, mid});
            } else {
                tris.insert(tris.end(), {a + k, a + k1, mid});
            }
        }
    };
    // The peak: side x side quads inside ring `edge` (at sEdge), a square laid onto the disc by the
    // elliptical grid mapping, its boundary that ring's vertices; four three-edge corners round it.
    auto patch = [&](std::uint32_t edge, float sEdge) {
        const int n = side;
        // The square's corners at the ring's own (where it turns most over a third of a side
        // either way, a rounded corner's whole turn): no seam running from a corner of the cell to
        // one of the patch's beside it. A corner's quad holds three of the ring's vertices: where the
        // ring turns back there (a cell bent round a part) it would fold, so those places come last.
        auto ringPoint = [&](std::size_t k) {
            float w = sEdge < domeTop ? std::clamp(1.0f - sEdge / domeTop, 0.0f, 1.0f) : 0.0f;
            w = w * w * (3.0f - 2.0f * w);
            const float r = sEdge * (radius[k] + (oval[k] - radius[k]) * w);
            return P2{toward[k][0] * r, toward[k][1] * r};
        };
        auto turnOver = [&](std::size_t k, std::size_t h) {
            const P2 a = ringPoint((k + m - h) % m), v = ringPoint(k), b = ringPoint((k + h) % m);
            const float ux = v[0] - a[0], uy = v[1] - a[1], wx = b[0] - v[0], wy = b[1] - v[1];
            return std::atan2(ux * wy - uy * wx, ux * wx + uy * wy);
        };
        const std::size_t reach = std::max<std::size_t>(1, static_cast<std::size_t>(n) / 3);
        std::size_t first = 0;
        float best = -1e30f;
        for (std::size_t k = 0; k < static_cast<std::size_t>(n); ++k) {
            float score = 0.0f, least = 1.0f;
            for (int q = 0; q < 4; ++q) {
                const std::size_t at = (k + static_cast<std::size_t>(q * n)) % m;
                score += turnOver(at, reach);
                least = std::min(least, turnOver(at, 1));
            }
            if (least < 0.0f) score -= 100.0f;
            if (score > best) {
                best = score;
                first = k;
            }
        }
        auto boundaryOf = [&](int i, int j) {  // counter-clockwise from (0, 0); -1 inside
            if (j == 0) return i;
            if (i == n) return n + j;
            if (j == n) return 3 * n - i;
            if (i == 0) return 4 * n - j;
            return -1;
        };
        auto disc = [&](int i, int j) {
            const float a = 2.0f * static_cast<float>(i) / static_cast<float>(n) - 1.0f;
            const float b = 2.0f * static_cast<float>(j) / static_cast<float>(n) - 1.0f;
            return P2{a * std::sqrt(std::max(0.0f, 1.0f - 0.5f * b * b)), b * std::sqrt(std::max(0.0f, 1.0f - 0.5f * a * a))};
        };
        const int around = 4 * n;
        std::vector<float> angle(static_cast<std::size_t>(around));
        for (int j = 0; j <= n; ++j) {
            for (int i = 0; i <= n; ++i) {
                const int b = boundaryOf(i, j);
                if (b < 0) continue;
                const P2 d = disc(i, j);
                angle[static_cast<std::size_t>(b)] = std::atan2(d[1], d[0]);
            }
        }
        for (std::size_t b = 1; b < angle.size(); ++b) {
            while (angle[b] < angle[b - 1]) angle[b] += 2.0f * kPi;
        }
        // Lays the grid with its corner (-1, -1) at the ring's vertex `offset`: pushes its inner
        // points, and its quads where none folds (or `always`); how many fold.
        const std::size_t saved = verts.size();
        auto lay = [&](std::size_t offset, bool always) {
            patchOffset = offset;  // (the last laid is kept)
            std::vector<std::uint32_t> id(static_cast<std::size_t>((n + 1) * (n + 1)));
            for (int j = 0; j <= n; ++j) {
                for (int i = 0; i <= n; ++i) {
                    const int b = boundaryOf(i, j);
                    std::uint32_t& v = id[static_cast<std::size_t>(j * (n + 1) + i)];
                    if (b >= 0) {
                        v = edge + static_cast<std::uint32_t>((static_cast<std::size_t>(b) + offset) % m);
                        continue;
                    }
                    const P2 d = disc(i, j);
                    const float r = std::min(std::hypot(d[0], d[1]), 1.0f);
                    float phi = std::atan2(d[1], d[0]);
                    while (phi < angle[0]) phi += 2.0f * kPi;
                    while (phi >= angle[0] + 2.0f * kPi) phi -= 2.0f * kPi;
                    std::size_t at = 0;
                    while (at + 1 < angle.size() && angle[at + 1] <= phi) ++at;
                    const float next = at + 1 < angle.size() ? angle[at + 1] : angle[0] + 2.0f * kPi;
                    const float f = next > angle[at] ? std::clamp((phi - angle[at]) / (next - angle[at]), 0.0f, 1.0f) : 0.0f;
                    const float sv = r * sEdge;
                    verts.push_back({sv, static_cast<int>((at + offset) % m), domeAt(sv), 0, 1.0f - sv, f});
                    v = static_cast<std::uint32_t>(verts.size() - 1);
                }
            }
            // Where that grid folds a quad over (its corner where the ring runs nearly straight, a cell
            // bent round a part), its inner points evened out, each the mean of its four neighbours
            // with the ring held, until none does (Tutte's: a convex ring's never fold).
                const std::size_t side1 = static_cast<std::size_t>(n + 1);
                std::vector<P2> pos(side1 * side1);
                std::vector<float> sv(side1 * side1);
                for (std::size_t g = 0; g < pos.size(); ++g) {
                    const Vertex& v = verts[id[g]];
                    const auto k = static_cast<std::size_t>(v.k);
                    const P2 a = ringAt(v.s, k), b = ringAt(v.s, (k + 1) % m);
                    pos[g] = {a[0] + (b[0] - a[0]) * v.f, a[1] + (b[1] - a[1]) * v.f};
                    sv[g] = v.s;
                }
                auto lifted = [&](std::size_t g) { return pos[g]; };
                // A quad's split: 0 along p00-p11, 1 along p10-p01 (a corner where the ring turns back
                // has only that one), whichever leaves both halves facing up; -1 neither (folded).
                auto split = [&](std::size_t i, std::size_t j) {
                    const P2 p00 = lifted(j * side1 + i), p10 = lifted(j * side1 + i + 1);
                    const P2 p11 = lifted((j + 1) * side1 + i + 1), p01 = lifted((j + 1) * side1 + i);
                    auto turn = [](const P2& o, const P2& u, const P2& w) {
                        return (u[0] - o[0]) * (w[1] - o[1]) - (u[1] - o[1]) * (w[0] - o[0]);
                    };
                    if (turn(p00, p10, p11) > 0.0f && turn(p00, p11, p01) > 0.0f) return 0;
                    if (turn(p10, p11, p01) > 0.0f && turn(p10, p01, p00) > 0.0f) return 1;
                    return -1;
                };
                auto folds = [&] {
                    for (std::size_t j = 0; j + 1 < side1; ++j) {
                        for (std::size_t i = 0; i + 1 < side1; ++i) {
                            if (split(i, j) < 0) return true;
                        }
                    }
                    return false;
                };
                // How far a point is in: its share of the way out to the ring (at sEdge) along its
                // direction from the middle, times sEdge (its dome's height by it).
                std::vector<P2> rim(static_cast<std::size_t>(4 * n));
                for (std::size_t b = 0; b < rim.size(); ++b) rim[b] = ringAt(sEdge, (b + offset) % m);
                auto depth = [&](const P2& p, float was) {
                    const float dx = p[0] - c[0], dy = p[1] - c[1];
                    const float d = std::hypot(dx, dy);
                    if (d <= 0.0f) return 0.0f;
                    float nearest = -1.0f;
                    for (std::size_t b = 0; b < rim.size(); ++b) {
                        const P2& a = rim[b];
                        const P2& e = rim[(b + 1) % rim.size()];
                        const float ex = e[0] - a[0], ey = e[1] - a[1];
                        const float den = dx * ey - dy * ex;
                        if (std::abs(den) <= 0.0f) continue;
                        const float ax = a[0] - c[0], ay = a[1] - c[1];
                        const float t = (ax * ey - ay * ex) / den;  // along the ray, in its lengths
                        const float u = (ax * dy - ay * dx) / den;  // along the ring's edge
                        if (t > 0.0f && u >= 0.0f && u <= 1.0f && (nearest < 0.0f || t < nearest)) nearest = t;
                    }
                    return nearest > 0.0f ? std::min(sEdge / nearest, sEdge) : was;
                };
                if (folds()) {
                    for (int round = 0; round < 8 && folds(); ++round) {
                        for (int sweep = 0; sweep < 8; ++sweep) {
                            for (std::size_t j = 1; j + 1 < side1; ++j) {
                                for (std::size_t i = 1; i + 1 < side1; ++i) {
                                    const std::size_t g = j * side1 + i;
                                    const P2 &l = pos[g - 1], &r = pos[g + 1], &d = pos[g - side1], &u = pos[g + side1];
                                    pos[g] = {0.25f * (l[0] + r[0] + d[0] + u[0]), 0.25f * (l[1] + r[1] + d[1] + u[1])};
                                }
                            }
                        }
                        for (std::size_t j = 1; j + 1 < side1; ++j) {
                            for (std::size_t i = 1; i + 1 < side1; ++i) sv[j * side1 + i] = depth(pos[j * side1 + i], sv[j * side1 + i]);
                        }
                    }
                    // Still folded (a ring turned back on itself, a crescent round a part): each point
                    // of a folded quad tried at its neighbours' mean, half way to each, and each of
                    // its quads' other corners' middle; the spot folding fewest of its quads kept.
                    auto around = [&](std::size_t g) {
                        const std::size_t i = g % side1, j = g / side1;
                        int bad = 0;
                        for (std::size_t dj = 0; dj < 2; ++dj) {
                            for (std::size_t di = 0; di < 2; ++di) bad += split(i - di, j - dj) < 0 ? 1 : 0;
                        }
                        return bad;
                    };
                    for (int round = 0; round < 16 && folds(); ++round) {
                        for (std::size_t j = 1; j + 1 < side1; ++j) {
                            for (std::size_t i = 1; i + 1 < side1; ++i) {
                                const std::size_t g = j * side1 + i;
                                int fewest = around(g);
                                if (fewest == 0) continue;
                                const P2 was = pos[g];
                                const float wasDepth = sv[g];
                                P2 best = was;
                                float bestDepth = wasDepth;
                                const std::array<std::size_t, 4> next{g - 1, g + 1, g - side1, g + side1};
                                std::vector<P2> tries;
                                P2 mean{0.0f, 0.0f};
                                for (std::size_t q : next) mean = {mean[0] + 0.25f * pos[q][0], mean[1] + 0.25f * pos[q][1]};
                                tries.push_back(mean);
                                for (std::size_t q : next) tries.push_back({0.5f * (was[0] + pos[q][0]), 0.5f * (was[1] + pos[q][1])});
                                for (std::size_t dj = 0; dj < 2; ++dj) {
                                    for (std::size_t di = 0; di < 2; ++di) {
                                        const std::size_t ci = i - di, cj = j - dj;  // the quad's (0, 0) corner
                                        P2 sum{0.0f, 0.0f};
                                        for (std::size_t corner : {cj * side1 + ci, cj * side1 + ci + 1, (cj + 1) * side1 + ci + 1, (cj + 1) * side1 + ci}) {
                                            if (corner == g) continue;
                                            sum = {sum[0] + pos[corner][0] / 3.0f, sum[1] + pos[corner][1] / 3.0f};
                                        }
                                        tries.push_back(sum);
                                    }
                                }
                                for (const P2& t : tries) {
                                    pos[g] = t;
                                    sv[g] = depth(t, wasDepth);
                                    const int bad = around(g);
                                    if (bad < fewest) {
                                        fewest = bad;
                                        best = t;
                                        bestDepth = sv[g];
                                    }
                                }
                                pos[g] = best;
                                sv[g] = bestDepth;
                            }
                        }
                    }
                    int unique = -2;  // (each its own place where the skin lays it: `local`'s key)
                    for (std::size_t j = 1; j + 1 < side1; ++j) {
                        for (std::size_t i = 1; i + 1 < side1; ++i) {
                            const std::size_t g = j * side1 + i;
                            Vertex& v = verts[id[g]];
                            v.placed = true;
                            v.xy = pos[g];
                            v.s = sv[g];
                            v.z = domeAt(sv[g]);
                            v.t = 1.0f - sv[g];
                            v.k = unique--;
                        }
                    }
                }
            int folded = 0;
            for (std::size_t j = 0; j + 1 < side1; ++j) {
                for (std::size_t i = 0; i + 1 < side1; ++i) folded += split(i, j) < 0 ? 1 : 0;
            }
            if (folded > 0 && !always) return folded;
            for (std::size_t j = 0; j + 1 < side1; ++j) {
                for (std::size_t i = 0; i + 1 < side1; ++i) {
                    const std::uint32_t p00 = id[j * side1 + i], p10 = id[j * side1 + i + 1];
                    const std::uint32_t p11 = id[(j + 1) * side1 + i + 1], p01 = id[(j + 1) * side1 + i];
                    if (split(i, j) == 1) {
                        tris.insert(tris.end(), {p10, p11, p01, p10, p01, p00});
                    } else {
                        tris.insert(tris.end(), {p00, p10, p11, p00, p11, p01});
                    }
                }
            }
            return folded;
        };
        // Where the ring turns back so that no evening out unfolds it (a crescent round a part),
        // the corners tried round the ring instead (a quarter of its way: every other place
        // repeats): the fewest folded kept.
        int least = lay(first, false);
        if (least > 0) {
            std::size_t chosen = first;
            for (std::size_t k = 0; k < static_cast<std::size_t>(n) && least > 0; ++k) {
                if (k == first) continue;
                verts.resize(saved);
                const int folded = lay(k, false);
                if (folded < least) {
                    least = folded;
                    chosen = k;
                }
            }
            if (least > 0) {  // (else the last laid it, with its quads)
                verts.resize(saved);
                lay(chosen, true);
            }
        }
    };
    // (Each ring and middle made in its own statement: the vertices' order is the same on every
    // compiler.)
    if (flat) {
        const std::uint32_t rimFlat = ring(1.0f, thickness, 0);
        fan(rimFlat, middle(thickness, 0), false);
    } else {
        // Top: the bulge's dome over the cell, then the bevel cut into its edge: the rim lowered by
        // the bevel, the bevel's inner ring on the dome; then the dome's rings and its peak.
        const float rim = thickness - bevel;
        const std::uint32_t rimRing = ring(1.0f, rim, 0);
        std::uint32_t last = rimRing;
        const float top = bevel > 0.0f ? inner : 1.0f;  // the dome's outer ring (inside the bevel)
        const bool quads = side >= 3 && m == static_cast<std::size_t>(4 * side);
        // The dome's profile: its length up the slope from its edge (s = top) to its peak (s = 0),
        // at even steps of s, the height it climbs counted.
        constexpr int kSteps = 128;
        std::array<float, kSteps + 1> slope{};
        auto sAt = [&](int j) { return top * (1.0f - static_cast<float>(j) / kSteps); };
        for (int j = 1; j <= kSteps; ++j) {
            slope[static_cast<std::size_t>(j)] =
                slope[static_cast<std::size_t>(j - 1)] + std::hypot((sAt(j - 1) - sAt(j)) * rho, domeAt(sAt(j)) - domeAt(sAt(j - 1)));
        }
        auto sAlong = [&](float want) {  // the s that far up the slope
            int j = 1;
            while (j < kSteps && slope[static_cast<std::size_t>(j)] < want) ++j;
            const float a = slope[static_cast<std::size_t>(j - 1)], b = slope[static_cast<std::size_t>(j)];
            const float u = (static_cast<float>(j - 1) + (b > a ? std::clamp((want - a) / (b - a), 0.0f, 1.0f) : 0.0f)) / kSteps;
            return top * (1.0f - u);
        };
        // The loops from the dome's edge to its peak: as many as a flat top of its size has (rings
        // half way in, then the patch's half rows: about square quads) plus more as the dome's
        // slope from its edge to half way in grows, all of them spread evenly up the whole slope. A
        // dome bulging high so keeps its density everywhere: its rings run on up toward the peak
        // and the peak's patch shrinks to its apex, rather than a broad patch of sparse quads.
        const float halfRows = 0.5f * static_cast<float>(std::max(side, 1));
        float pitch = slope[kSteps];  // the distance between loops up the slope
        int rings = 0;                // the dome's rings between its edge and the patch
        if (quads) {
            const float row = top * rho / static_cast<float>(side);  // a flat top's: its patch's rows
            const float outer = slope[kSteps / 2];  // the slope from the edge half way in
            const int loops = std::max(1, static_cast<int>(std::ceil(outer / row - 1e-3f)));
            pitch = slope[kSteps] / (static_cast<float>(loops) + halfRows);
            rings = loops - 1;
        }
        // The bevel: its band cut as often as the loops' pitch has it (no wide band at the base).
        if (bevel > 0.0f) {
            const float zIn = domeAt(inner);
            const float across = std::hypot((1.0f - inner) * rho, zIn - rim);
            const int pieces = std::clamp(static_cast<int>(std::lround(across / std::max(pitch, 1e-6f * rho))), 1, 16);
            for (int j = 1; j <= pieces; ++j) {
                const float u = static_cast<float>(j) / static_cast<float>(pieces);
                const std::uint32_t next = ring(1.0f + (inner - 1.0f) * u, rim + (zIn - rim) * u, 0);
                band(last, next);
                last = next;
            }
        }
        if (quads) {
            for (int r = 1; r <= rings; ++r) {
                const float sr = sAlong(pitch * static_cast<float>(r));
                const std::uint32_t next = ring(sr, domeAt(sr), 0);
                band(last, next);
                last = next;
            }
            const float sEdge = sAlong(pitch * static_cast<float>(rings + 1));
            const std::uint32_t edge = ring(sEdge, domeAt(sEdge), 0);
            band(last, edge);
            patch(edge, sEdge);
        } else {
            fan(last, middle(thickness + bulge, 0), false);
        }
        // The wall. Without a bevel its own vertices: a sharp edge round the top. With one it shares
        // the rim's, so the edge's normals soften with the bevel. Loops round it evenly, about as far
        // apart as the outline's points (at least one: a taller wall, more of them).
        if (rim > 1e-6f * rho) {
            float perimeter = 0.0f;
            for (std::size_t k = 0; k < m; ++k) {
                perimeter += std::hypot(outline[(k + 1) % m][0] - outline[k][0], outline[(k + 1) % m][1] - outline[k][1]);
            }
            const float spacing = std::max(perimeter / static_cast<float>(m), 1e-6f * rho);
            const int pieces = std::clamp(static_cast<int>(std::lround(rim / spacing)), 2, 64);
            const int group = bevel > 0.0f ? 0 : 1;
            std::uint32_t below = ring(1.0f, 0.0f, group);
            for (int j = 1; j < pieces; ++j) {
                const std::uint32_t loop = ring(1.0f, rim * static_cast<float>(j) / static_cast<float>(pieces), group);
                band(below, loop);
                below = loop;
            }
            band(below, bevel > 0.0f ? rimRing : ring(1.0f, rim, 1));
        }
        // The underside: its edge, a loop inset a little inside it (holding the edge where the
        // scale meets the skin), then a fan to its middle.
        const std::uint32_t under = ring(1.0f, 0.0f, 2);
        const std::uint32_t inset = ring(1.0f - kUnderInset, 0.0f, 2);
        for (std::uint32_t k = 0; k < m; ++k) {  // (facing down)
            const std::uint32_t k1 = (k + 1) % static_cast<std::uint32_t>(m);
            tris.insert(tris.end(), {under + k, inset + k1, under + k1, under + k, inset + k, inset + k1});
        }
        fan(inset, middle(0.0f, 2), true);
    }

    // bulgeLean: the whole scale tilted down the flow (local +y) about its foot, as a column leans:
    // each point at height z moved along the flow by z sin(tilt), its height z cos(tilt) (a linear
    // map, so nothing folds), the underside where it was. At 1 nearly lying on the skin, still
    // rooted where it stands.
    const float tilt = bulge > 0.0f ? std::clamp(inst.bulgeLean, 0.0f, 1.0f) * kMostTilt : 0.0f;
    const float tiltSin = std::sin(tilt), tiltCos = std::cos(tilt);
    // Normals on the plane (area-weighted, per group: each vertex its own group's faces).
    auto local = [&](const Vertex& v) {
        P2 base = c;
        if (v.placed) {
            base = v.xy;
        } else if (v.k >= 0) {
            const auto k = static_cast<std::size_t>(v.k);
            // (The underside's loops: the outline itself scaled, never rounded off.)
            auto placeOf = [&](std::size_t j) {
                return v.group == 2 ? P2{c[0] + toward[j][0] * radius[j] * v.s, c[1] + toward[j][1] * radius[j] * v.s} : ringAt(v.s, j);
            };
            base = placeOf(k);
            if (v.f > 0.0f) {
                const P2 on = placeOf((k + 1) % m);
                base = {base[0] + (on[0] - base[0]) * v.f, base[1] + (on[1] - base[1]) * v.f};
            }
        }
        return Vec3f{base[0], base[1] + v.z * tiltSin, v.z * tiltCos};
    };
    const std::size_t count = verts.size();
    std::vector<Vec3f> at(count), flatNormals(count, Vec3f{0, 0, 0});
    for (std::size_t v = 0; v < count; ++v) at[v] = local(verts[v]);
    for (std::size_t f = 0; f + 2 < tris.size(); f += 3) {
        const Vec3f fn = (at[tris[f + 1]] - at[tris[f]]).cross(at[tris[f + 2]] - at[tris[f]]);
        for (int j = 0; j < 3; ++j) flatNormals[tris[f + static_cast<std::size_t>(j)]] = flatNormals[tris[f + static_cast<std::size_t>(j)]] + fn;
    }

    // Laid onto the skin: each place on the plane once (the rings at the outline share theirs).
    const Vec3f e1 = s.across(), e2 = s.along;
    const float reach = 2.0f * rho + tiling.spacing() + std::abs(inst.offset);
    std::map<std::tuple<float, int, float, bool, float>, std::pair<Vec3f, Vec3f>> laid;
    plate->points.resize(count);
    plate->normals.resize(count);
    plate->tangents.resize(count);
    plate->uvs.resize(count);
    plate->colors.resize(count);
    float extent = 0.0f;
    for (const P2& q : outline) extent = std::max({extent, std::abs(q[0] - c[0]), std::abs(q[1] - c[1])});
    extent = std::max(extent, 1e-12f);
    for (std::size_t v = 0; v < count; ++v) {
        const Vertex& vx = verts[v];
        const Vec3f q = at[v];
        Vec3f surface, normal;
        if (inst.conform) {
            const auto key = std::make_tuple(vx.s, vx.k, vx.f, vx.group == 2 && vx.s < 1.0f, tilt > 0.0f ? vx.z : 0.0f);
            auto it = laid.find(key);
            if (it == laid.end()) {
                Vec3f sp, sn;
                tiling.lay(s, q.x, q.y, reach, &sp, &sn);
                it = laid.emplace(key, std::make_pair(sp, sn)).first;
            }
            surface = it->second.first;
            normal = it->second.second;
        } else {
            surface = s.p + e1 * q.x + e2 * q.y;
            normal = s.n;
        }
        plate->points[v] = surface + normal * (q.z + inst.offset);
        const Vec3f fn = flatNormals[v].length() > 1e-30f ? flatNormals[v].normalized() : Vec3f{0, 0, 1};
        plate->normals[v] = turnOnto(s.n, normal, e1 * fn.x + e2 * fn.y + s.n * fn.z).normalized();
        plate->tangents[v] = turnOnto(s.n, normal, e2);
        plate->uvs[v] = {0.5f + 0.5f * (q.x - c[0]) / extent, 0.5f + 0.5f * (q.y - c[1]) / extent};
        plate->colors[v] = sources.colorAt ? sources.colorAt(inst.strand, vx.t) : std::array<float, 3>{};
    }
    // Its UVs unfolded (the front shell, the back under it, a tall wall's strips).
    {
        const float wallTop = flat ? 0.0f : thickness - bevel;
        std::vector<UvVertex> info(count);
        std::map<std::tuple<long, long, int>, int> rings;
        for (std::size_t v = 0; v < count; ++v) {
            const Vertex& vx = verts[v];
            UvVertex& u = info[v];
            const bool wall = vx.group == 1 || (vx.group == 0 && vx.k >= 0 && !vx.placed && vx.s >= 1.0f - 1e-6f &&
                                                vx.z < wallTop - 1e-5f * rho);
            u.part = vx.group == 2 ? 2 : wall ? 1 : 0;
            u.at = at[v];
            u.plane = {at[v].x, at[v].y - vx.z * tiltSin};
            u.z = vx.z;
            // (a ring: its scale, height and part; the peak's patch none)
            if (vx.k >= 0 && !vx.placed && vx.f == 0.0f && u.part != 2) {
                const auto key = std::make_tuple(std::lround(vx.s * 1e5f), std::lround(vx.z / rho * 1e5f), vx.group);
                u.ring = rings.emplace(key, static_cast<int>(rings.size())).first->second;
            }
            u.k = vx.k;
        }
        // The world's down on the plane (UV Up's other way); none (a plate facing up): down the flow.
        const Vec3f up = inst.uvUp;
        P2 down{-up.dot(e1), -up.dot(e2)};
        if (!(std::hypot(down[0], down[1]) > 0.25f * up.length())) down = {0.0f, 1.0f};
        // The seam's spoke: the place round the outline whose spoke runs straight from the rim to the
        // peak (the rings' and, through the patch, a side's middle row: an even side), the one
        // facing down most; none on the patch (a fan, a flat top): any.
        std::vector<std::size_t> spokes;
        if (patchOffset < m && side % 2 == 0) {
            for (int q = 0; q < 4; ++q) spokes.push_back((patchOffset + static_cast<std::size_t>(side / 2 + q * side)) % m);
        } else {
            for (std::size_t k = 0; k < m; ++k) spokes.push_back(k);
        }
        std::size_t seamK = spokes.front();
        float facing = -2.0f;
        const float dl = std::max(std::hypot(down[0], down[1]), 1e-12f);
        for (const std::size_t k : spokes) {
            const float d = (toward[k][0] * down[0] + toward[k][1] * down[1]) / dl;
            if (d > facing) {
                facing = d;
                seamK = k;
            }
        }
        for (std::size_t v = 0; v < count; ++v) {
            const Vertex& vx = verts[v];
            info[v].onSeam = vx.k == static_cast<int>(seamK) && !vx.placed && vx.f == 0.0f && info[v].part != 2;
        }
        unfoldPlateUvs(plate, std::move(info), c, rho, down, toward[seamK], wallTop);
    }

    ScaleMesh::Scale& sc = plate->scale;
    sc.id = s.id;
    sc.strand = inst.strand;
    sc.index = placed.index;
    sc.prototype = placed.prototype;
    sc.variant = 0;
    sc.material = inst.material;
    sc.random = unitFloat(hash64(s.id ^ 0x5CA1E5EEDull));
    if (sources.rootUv) sc.rootUv = sources.rootUv(inst.strand);
    if (sources.colorAt) sc.color = sources.colorAt(inst.strand, 0.0f);
    const Vec3f middleAt = s.p + e1 * c[0] + e2 * c[1];
    sc.x = e1 * rho;
    sc.y = e2 * rho;
    sc.z = s.n * std::max(thickness, 1e-6f * std::max(rho, 1e-6f));
    sc.origin = middleAt + s.n * inst.offset;
    sc.quad = false;
    // Its geometry and UVs as made: what a host's own unfold of it is kept by (plate_uvs.h).
    std::uint64_t key = hashCombine(hash64(0x9A7Eu), plate->points.size());
    for (const Vec3f& p : plate->points) key = hashFloat(hashFloat(hashFloat(key, p.x), p.y), p.z);
    for (const std::uint32_t v : plate->triangles) key = hashCombine(key, v);
    for (const auto& uv : plate->uvs) key = hashFloat(hashFloat(key, uv[0]), uv[1]);
    sc.uvKey = key ? key : 1u;
    plate->made = true;
}

}  // namespace

ScaleMesh voronoiScaleMesh(const std::vector<InstanceSet::Placed>& cells, const InstanceSet& set, const ScalpMesh* skin, bool flat,
                           const VoronoiScaleSources& sources) {
    ScaleMesh mesh;
    // The cells of each node's settings tile together.
    std::map<Settings, std::vector<std::size_t>> groups;
    for (std::size_t k = 0; k < cells.size(); ++k) {
        const InstanceSet::Instance& inst = set.instances[cells[k].index];
        Settings st;
        st.type = inst.cellType;
        st.axis = inst.symmetryAxis;
        st.relax = inst.relax;
        st.stretch = inst.stretch;
        st.wobble = inst.wobble;
        st.centerLine = inst.centerLine;
        groups[st].push_back(k);
    }
    for (auto& [settings, members] : groups) {
        Tiling tiling(cells, set, skin, settings, std::move(members));
        tiling.symmetrize();
        tiling.relax();
        tiling.finish();
        const std::size_t n = tiling.sites().size();
        std::vector<Plate> plates(n);
        parallelFor(0, n, [&](std::size_t i) { makePlate(tiling, i, cells[tiling.sites()[i].cell], flat, sources, &plates[i]); }, 16);
        for (Plate& plate : plates) {
            if (!plate.made) continue;
            ScaleMesh::Scale sc = plate.scale;
            // A host's own unfold of it (plate_uvs.h), where it made one.
            std::vector<Uv> unfolded;
            if (findPlateUvs(sc.uvKey, &unfolded) && unfolded.size() == plate.uvs.size()) {
                for (std::size_t v = 0; v < unfolded.size(); ++v) plate.uvs[v] = {unfolded[v][0], unfolded[v][1]};
            }
            sc.firstVertex = static_cast<std::uint32_t>(mesh.points.size());
            sc.vertexCount = static_cast<std::uint32_t>(plate.points.size());
            sc.firstTriangle = static_cast<std::uint32_t>(mesh.triangles.size() / 3);
            sc.triangleCount = static_cast<std::uint32_t>(plate.triangles.size() / 3);
            for (const std::uint32_t v : plate.triangles) mesh.triangles.push_back(sc.firstVertex + v);
            mesh.points.insert(mesh.points.end(), plate.points.begin(), plate.points.end());
            mesh.normals.insert(mesh.normals.end(), plate.normals.begin(), plate.normals.end());
            mesh.tangents.insert(mesh.tangents.end(), plate.tangents.begin(), plate.tangents.end());
            mesh.uvs.insert(mesh.uvs.end(), plate.uvs.begin(), plate.uvs.end());
            mesh.colors.insert(mesh.colors.end(), plate.colors.begin(), plate.colors.end());
            mesh.scales.push_back(sc);
        }
    }
    return mesh;
}

}  // namespace groomlab
