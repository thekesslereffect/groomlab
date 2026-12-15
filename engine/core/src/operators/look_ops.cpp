// SPDX-License-Identifier: Apache-2.0
// Procedural look operators (M3): Clump, ToGuides, Noise,
// Attribute, Merge, Switch, Blend (Curl: curl_op.cpp).
//
// "Along the length" parameters are Ramps over t = point index / (n - 1),
// root (0) to tip (1). Random choices hash the stable strand ID with the seed,
// so results never depend on thread order or strand order.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "groomlab/curve.h"
#include "groomlab/export_view.h"
#include "groomlab/field.h"
#include "groomlab/frames.h"
#include "groomlab/graph.h"
#include "groomlab/look/look_cpu.h"
#include "groomlab/hair_color.h"
#include "groomlab/noise.h"
#include "groomlab/operator_state.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/point_index.h"
#include "groomlab/portable_math.h"
#include "groomlab/preview_core.h"
#include "groomlab/profile.h"
#include "groomlab/random.h"
#include "incremental.h"
#include "internal.h"

namespace groomlab {

namespace {

constexpr float kTwoPi = 6.28318530718f;
// The randomness default of a Clump picking its own centers (and Braid its paths).
constexpr double kCenterRandomness = 0.3;
// The randomness's hard maximum (past 1 each center goes on beyond its random spot: twice as far
// from its even one at 2; farther, centers would cross most of their neighbours').
constexpr double kMaxCenterRandomness = 2.0;
// The even centers are kept this share of the spacing apart (planClumpCenters): below hexagonal
// packing's 1.07 and what darts thrown at random fill before jamming (about 0.83), so about one
// center per spacing squared still fits (kDartsPerClump).
constexpr float kEvenShare = 0.7f;
// How far (in spacings) a center's random spot lies from its even one at most: a spot anywhere in
// the disc that far around it, so at randomness 1 two neighbours may land side by side.
constexpr float kRandomReach = 1.0f;

// A hash of a strand channel's values, chunk by chunk side by side and the chunks combined in
// order: the same whichever threads ran.
std::uint64_t hashChannel(const std::vector<float>& values) {
    constexpr std::size_t kChunk = 4096;
    const std::size_t chunks = (values.size() + kChunk - 1) / kChunk;
    std::vector<std::uint64_t> hashes(chunks);
    parallelFor(0, chunks, [&](std::size_t c) {
        std::uint64_t h = hash64(c + 1);
        const std::size_t end = std::min(values.size(), (c + 1) * kChunk);
        for (std::size_t i = c * kChunk; i < end; ++i) h = hashFloat(h, values[i]);
        hashes[c] = h;
    }, 1);
    std::uint64_t h = hashCombine(hash64(0x2E610u), values.size());
    for (const std::uint64_t c : hashes) h = hashCombine(h, c);
    return h;
}

// The number a group's key asks for (stableGroupNumbers: the one it gets unless another key of
// the set took it first; a key on its own always).
std::uint64_t wantedGroupNumber(std::uint64_t key) { return hash64(key ^ 0xC1D5ull) % static_cast<std::uint64_t>(kGroupNumbers); }

// The scalp's normal at a root on it; zero without a scalp or for a root off it.
Vec3f rootNormalOr(const ScalpMesh* scalp, const StrandRoot& root) {
    return scalp && scalp->contains(root) ? scalp->normal(root) : Vec3f{};
}

// ---------------------------------------------------------------------------

// Feathers: Propagate's barbs carry featherId and side (and isShaft on the shafts). Every barb of
// a feather starts at its shaft's root on the scalp, and both sides of a shaft start at the same
// points on it, so clumping by root would gather whole feathers, across the shaft. Barbs clump
// within their own vane instead, by where they start on the shaft, toward centers that carry the
// same featherId and side (a Clump's own on barbs, or ToGuides of barbs); shafts do not clump.
constexpr const char* kFeatherChannel = "featherId";
constexpr const char* kSideChannel = "side";
constexpr const char* kIsShaftChannel = "isShaft";
constexpr const char* kBarbIndexChannel = "barbIndex";

using VaneKey = std::pair<std::int64_t, std::int64_t>;  // (featherId, side)

// Strands a Scatter Along grew share their parent's root the same way: each parent's are a vane of
// their own (parentId, kAlongParent), placed along it by parentU; the parents do not clump.
constexpr std::int64_t kAlongParent = 2;  // (a vane's side is -1, 0 or 1)
constexpr std::int64_t kParentItself = 3;

// The vane each strand is on, from its channels.
class VaneKeys {
public:
    explicit VaneKeys(const StrandSet& s)
        : feathers_(s.strandChannel(kFeatherChannel)), sides_(s.strandChannel(kSideChannel)),
          shafts_(s.strandChannel(kIsShaftChannel)), parents_(s.strandChannel(kParentIdChannel)),
          places_(s.strandChannel(kParentUChannel)) {
        if (!feathers_ || !sides_) feathers_ = sides_ = nullptr;
        if (!parents_ || !places_) parents_ = places_ = nullptr;
    }
    bool any() const { return feathers_ || parents_; }
    // Whether strand s was grown on a parent, or is one (its parent's number and side then its key).
    bool grown(std::size_t s) const { return parents_ && (*parents_)[s] >= 0.0f; }
    VaneKey of(std::size_t s) const {
        if (grown(s)) return {std::llround((*parents_)[s]), (*places_)[s] < 0.0f ? kParentItself : kAlongParent};
        if (feathers_) return {std::llround((*feathers_)[s]), std::llround((*sides_)[s])};
        return {-1, 0};  // (merged with strands that were)
    }
    // Whether strand s clumps: not a shaft, not a parent.
    bool clumps(std::size_t s) const {
        if (grown(s)) return (*places_)[s] >= 0.0f;
        return !(shafts_ && (*shafts_)[s] > 0.5f);
    }
    float place(std::size_t s) const { return (*places_)[s]; }  // (grown: along its parent)

private:
    const std::vector<float>* feathers_;
    const std::vector<float>* sides_;
    const std::vector<float>* shafts_;
    const std::vector<float>* parents_;
    const std::vector<float>* places_;
};

bool hasVanes(const StrandSet& s) { return VaneKeys(s).any(); }

// A center as Clump reads it: a guide, or a strand (its points read in place, never copied).
// Its region (the regionChannel's value), feather and side: its attributes or channels of those
// names (NaN: it has none).
struct ClumpCenter {
    StrandId id = 0;
    StrandRoot root;
    const Vec3f* points = nullptr;
    std::size_t count = 0;
    float region = std::numeric_limits<float>::quiet_NaN();
    float feather = std::numeric_limits<float>::quiet_NaN();
    float side = std::numeric_limits<float>::quiet_NaN();
};

// A Clump after a Braid (alongBraid): each section keeps its tube's thickness as its locks gather.
// At each station along a section (a share of its strands' points), every clumped point's offset
// from the section's middle there (its strands' mean as they came) becomes its lock center's
// offset times k plus its own offset from that center as clumped (tightened: (1 - w)^4 of what it
// came with, w the strength's share there): k (one a station, eased along
// the section) gives the offsets the mean square they had, the tube as thick; then, direction by
// direction round the section, the points reach as far as its strands did (its outline: the
// Braid's bulge, flatness and pressed faces) and never past it. The locks spread out to fill the tube as they
// gather, gaps opening between them, instead of the tube shrinking onto its centers. `regions`:
// each strand's section; `centerStrand(c)`: the strand that is center c (its points as they came).
template <class CenterStrand>
void keepTubeThickness(const StrandSet& in, StrandSet& out, const std::vector<float>& regions,
                       const std::vector<std::uint32_t>& assigned, const CenterStrand& centerStrand) {
    std::unordered_map<float, std::vector<std::uint32_t>> bySection;
    for (std::size_t s = 0; s < assigned.size(); ++s) {
        if (assigned[s] == kNoClumpCenter || in.strandPointCount(s) < 2 || !(regions[s] == regions[s])) continue;
        bySection[regions[s]].push_back(static_cast<std::uint32_t>(s));
    }
    std::vector<const std::vector<std::uint32_t>*> sections;
    for (const auto& entry : bySection) sections.push_back(&entry.second);
    auto pointAt = [](const Vec3f* p, std::size_t n, float u) {
        const float x = u * static_cast<float>(n - 1);
        const std::size_t a = std::min(static_cast<std::size_t>(std::max(x, 0.0f)), n - 2);
        const float f = std::clamp(x - static_cast<float>(a), 0.0f, 1.0f);
        return p[a] * (1.0f - f) + p[a + 1] * f;
    };
    // What a section's tube measures (its middle, its spread, its farthest point) is read off its
    // core strands only, the ones every preview holds: a preview spreads its strands exactly as
    // the render does.
    const PreviewCore core(in);
    parallelFor(0, sections.size(), [&](std::size_t g) {
        const std::vector<std::uint32_t>& list = *sections[g];
        std::vector<std::uint32_t> measured;
        for (const std::uint32_t s : list) {
            if (core.core(s)) measured.push_back(s);
        }
        if (measured.empty()) return;  // (no strand to measure the tube by: the locks as clumped)
        std::size_t stations = 2;
        for (const std::uint32_t s : measured) stations = std::max<std::size_t>(stations, in.strandPointCount(s));
        std::vector<Vec3f> middle(stations, Vec3f());
        for (std::size_t j = 0; j < stations; ++j) {
            const float u = static_cast<float>(j) / static_cast<float>(stations - 1);
            for (const std::uint32_t s : measured) middle[j] = middle[j] + pointAt(in.strandPoints(s), in.strandPointCount(s), u);
            middle[j] = middle[j] / static_cast<float>(measured.size());
        }
        // Each clumped point (not its root): its station, its lock center's offset A and its own
        // offset from that center B (as clumped); the offsets D as they came, summed a station.
        struct Sample {
            std::uint32_t s, i, j;
            Vec3f m, a, b;  // the section's middle there, A, B
        };
        std::vector<Sample> samples;
        std::vector<double> aa(stations, 0.0), ab(stations, 0.0), bb(stations, 0.0), dd(stations, 0.0);
        std::vector<float> farthest(stations, 0.0f);
        for (const std::uint32_t s : list) {
            const std::size_t n = in.strandPointCount(s);
            const std::size_t cs = centerStrand(assigned[s]);
            if (cs >= in.strandCount() || in.strandPointCount(cs) < 2) continue;
            const Vec3f* before = in.strandPoints(s);
            const Vec3f* after = out.strandPoints(s);
            for (std::size_t i = 1; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n - 1);
                const float x = u * static_cast<float>(stations - 1);
                const auto j = static_cast<std::uint32_t>(std::min<std::size_t>(static_cast<std::size_t>(x + 0.5f), stations - 1));
                const Vec3f m = pointAt(middle.data(), stations, u);
                const Vec3f c = pointAt(in.strandPoints(cs), in.strandPointCount(cs), u);
                const Vec3f a = c - m, d = before[i] - m;
                // Its offset from its lock's center as clumped (1 - w of what it came with), that
                // share taken three times more: a lock (1 - w)^4 as wide, not 1 - w. Small locks side
                // by side fill a tube whatever their width until they are thin: narrowed evenly
                // they only thin the tube out, so they narrow fast from the slider's start (0.66 as
                // wide at 0.1, 0.41 at 0.2, 0.06 at 0.5) and the gaps between them open at once.
                const Vec3f came = before[i] - c;
                Vec3f b = after[i] - c;
                const float c2 = came.dot(came);
                if (c2 > 1e-20f) {
                    const float kept = std::clamp(b.dot(came) / c2, 0.0f, 1.0f);
                    b = b * (kept * kept * kept);
                }
                if (core.core(s)) {
                    aa[j] += a.dot(a);
                    ab[j] += a.dot(b);
                    bb[j] += b.dot(b);
                    dd[j] += d.dot(d);
                    farthest[j] = std::max(farthest[j], d.length());
                }
                samples.push_back({s, static_cast<std::uint32_t>(i), j, m, a, b});
            }
        }
        // k at each station: the mean of |kA + B|^2 that of |D|^2 (k at least 1, at most 4).
        std::vector<float> k(stations, 1.0f);
        for (std::size_t j = 0; j < stations; ++j) {
            if (!(aa[j] > 1e-20)) continue;
            const double disc = ab[j] * ab[j] - aa[j] * (bb[j] - dd[j]);
            const double root = (-ab[j] + std::sqrt(std::max(disc, 0.0))) / aa[j];
            k[j] = static_cast<float>(std::clamp(root, 1.0, 4.0));
        }
        // Eased along the section (its neighbours' mean).
        std::vector<float> eased(stations);
        for (std::size_t j = 0; j < stations; ++j) {
            float sum = 0.0f;
            int count = 0;
            for (std::size_t o = j >= 2 ? j - 2 : 0; o <= std::min(j + 2, stations - 1); ++o, ++count) sum += k[o];
            eased[j] = sum / static_cast<float>(count);
        }
        // The section's outline, direction by direction (issue 148: the shape its Braid gave it, the
        // bulge's lobes, its flatness, the faces pressed against the other sections): at each
        // station, round its middle in the plane square to the section there, kWedges wedges, each
        // the farthest its strands reached as they came. The clumped points are scaled wedge by
        // wedge to reach as far again (eased between wedges and along the section), and none lies
        // past the outline in its own direction: the locks gather inside the section's shape, never
        // eroding it to a rounder, thinner one.
        constexpr std::size_t kWedges = 16;
        std::vector<Vec3f> across(stations), through(stations);
        for (std::size_t j = 0; j < stations; ++j) {
            Vec3f t = middle[std::min(j + 1, stations - 1)] - middle[j > 0 ? j - 1 : 0];
            if (t.length() < 1e-12f) t = Vec3f{0.0f, 1.0f, 0.0f};
            t = t.normalized();
            Vec3f u = j > 0 ? across[j - 1] - t * across[j - 1].dot(t) : anyPerpendicular(t);  // (carried along: no flips)
            if (u.length() < 1e-6f) u = anyPerpendicular(t);
            across[j] = u.normalized();
            through[j] = t.cross(across[j]);
        }
        auto wedgeOf = [&](std::size_t j, const Vec3f& o, float* r) {
            const float x = o.dot(across[j]), y = o.dot(through[j]);
            *r = std::sqrt(x * x + y * y);
            constexpr float kHalfTurn = 3.14159265358979f;
            const float turn = (pm::atan2(y, x) + kHalfTurn) / (2.0f * kHalfTurn);  // 0-1 round the section
            return turn * static_cast<float>(kWedges);
        };
        std::vector<float> wasOut(stations * kWedges, 0.0f), nowOut(stations * kWedges, 0.0f);
        std::vector<Vec3f> placed(samples.size());
        for (std::size_t k = 0; k < samples.size(); ++k) {
            const Sample& q = samples[k];
            placed[k] = q.a * eased[q.j] + q.b;
            // (Its core strands alone, as every preview holds them: the scale, the outline over the
            // reach now, is the same at any density. A hair out past the core's outline keeps its own
            // reach as its wall, below.)
            if (!core.core(q.s)) continue;
            float r = 0.0f;
            const auto w = static_cast<std::size_t>(wedgeOf(q.j, in.strandPoints(q.s)[q.i] - q.m, &r)) % kWedges;
            wasOut[q.j * kWedges + w] = std::max(wasOut[q.j * kWedges + w], r);
            float r2 = 0.0f;
            const auto w2 = static_cast<std::size_t>(wedgeOf(q.j, placed[k], &r2)) % kWedges;
            nowOut[q.j * kWedges + w2] = std::max(nowOut[q.j * kWedges + w2], r2);
        }
        // A wedge no strand reached (a thin section's ends): its neighbours' reach, round and along.
        auto filled = [&](std::vector<float>& reach) {
            for (std::size_t j = 0; j < stations; ++j) {
                float* row = reach.data() + j * kWedges;
                const float most = *std::max_element(row, row + kWedges);
                if (!(most > 0.0f)) {
                    std::fill(row, row + kWedges, farthest[j]);
                    continue;
                }
                for (int pass = 0; pass < static_cast<int>(kWedges); ++pass) {
                    bool empty = false;
                    for (std::size_t w = 0; w < kWedges; ++w) {
                        if (row[w] > 0.0f) continue;
                        empty = true;
                        row[w] = std::max(row[(w + 1) % kWedges], row[(w + kWedges - 1) % kWedges]);
                    }
                    if (!empty) break;
                }
            }
        };
        filled(wasOut);
        filled(nowOut);
        // Each wedge's scale (its outline over its reach now), eased round the section and along it.
        std::vector<float> scale(stations * kWedges, 1.0f), eased2(stations * kWedges, 1.0f);
        for (std::size_t i = 0; i < scale.size(); ++i) {
            scale[i] = nowOut[i] > 1e-12f ? std::clamp(wasOut[i] / nowOut[i], 0.25f, 4.0f) : 1.0f;
        }
        for (std::size_t j = 0; j < stations; ++j) {
            for (std::size_t w = 0; w < kWedges; ++w) {
                float sum = 0.0f;
                int count = 0;
                for (std::size_t o = j >= 2 ? j - 2 : 0; o <= std::min(j + 2, stations - 1); ++o) {
                    for (int dw = -1; dw <= 1; ++dw) {
                        sum += scale[o * kWedges + (w + kWedges + static_cast<std::size_t>(dw + static_cast<int>(kWedges))) % kWedges];
                        ++count;
                    }
                }
                eased2[j * kWedges + w] = sum / static_cast<float>(count);
            }
        }
        // Between two wedges' values, by where round the section a point lies.
        auto between = [&](const std::vector<float>& v, std::size_t j, float at) {
            const float x = at - 0.5f;  // (a wedge's value at its middle)
            const float fl = std::floor(x);
            const float f = x - fl;
            const auto w0 = static_cast<std::size_t>(static_cast<long long>(fl) + static_cast<long long>(kWedges)) % kWedges;
            const std::size_t w1 = (w0 + 1) % kWedges;
            return v[j * kWedges + w0] * (1.0f - f) + v[j * kWedges + w1] * f;
        };
        // Each point spread with its lock, scaled to its section's outline in its direction, and
        // never past it (a lock at the edge lies against the wall): the core's outline there, or the
        // point's own reach as it came where that is farther (the section's farthest hair, which the
        // core's fewer strands fall short of, so the locks do not stop inside it).
        for (std::size_t k = 0; k < samples.size(); ++k) {
            const Sample& q = samples[k];
            Vec3f* after = out.strandPoints(q.s);
            Vec3f offset = placed[k];
            float r = 0.0f;
            const float at = wedgeOf(q.j, offset, &r);
            if (r > 0.0f) {
                offset = offset * between(eased2, q.j, at);
                const float wall = std::max(between(wasOut, q.j, at), (in.strandPoints(q.s)[q.i] - q.m).length());
                const float now = offset.length();
                if (wall > 0.0f && now > wall) offset = offset * (wall / now);
            }
            after[q.i] = q.m + offset;
        }
    }, 1);
}

// The points each of a run's `count` centers' curves takes (clumpCenterSamples): the most any of
// them does. `curveOf(c)`: center c's points and their count (none: no curve of its own).
template <class CurveOf>
std::size_t runCenterSamples(std::size_t count, const CurveOf& curveOf) {
    std::vector<std::size_t> each(count, kClumpCenterSamples);
    parallelFor(0, count, [&](std::size_t c) {
        const std::pair<const Vec3f*, std::size_t> curve = curveOf(c);
        each[c] = clumpCenterSamples(curve.first, curve.second);
    }, 64);
    return each.empty() ? kClumpCenterSamples : *std::max_element(each.begin(), each.end());
}

// Clump's centers grouped by vane, when the strands are barbs and every center names its vane.
class FeatherVanes {
public:
    // `starts`: per center, its first point.
    FeatherVanes(const StrandSet& strands, const std::vector<const ClumpCenter*>& centers, const std::vector<Vec3f>& starts)
        : keys_(strands) {
        if (!keys_.any() || centers.empty()) return;
        std::vector<std::vector<Vec3f>> byVane;
        for (std::size_t c = 0; c < centers.size(); ++c) {
            const float f = centers[c]->feather, side = centers[c]->side;
            if (f != f || side != side) return;  // not vane centers
            const auto [it, fresh] = index_.emplace(VaneKey{std::llround(f), std::llround(side)},
                                                    members_.size());
            if (fresh) {
                members_.emplace_back();
                byVane.emplace_back();
            }
            members_[it->second].push_back(c);
            byVane[it->second].push_back(starts[c]);
        }
        for (std::vector<Vec3f>& s : byVane) trees_.emplace_back(std::move(s));
        active_ = true;
    }
    bool active() const { return active_; }
    // The center barb s clumps toward: the nearest start on its vane; SIZE_MAX for a shaft or a
    // vane without centers.
    std::size_t nearest(std::size_t s, const Vec3f& start) const {
        if (!keys_.clumps(s)) return SIZE_MAX;
        const auto it = index_.find(keys_.of(s));
        if (it == index_.end()) return SIZE_MAX;
        const std::size_t k = trees_[it->second].nearest(start);
        return k == SIZE_MAX ? SIZE_MAX : members_[it->second][k];
    }

private:
    VaneKeys keys_;  // the strands' (their channels looked up once)
    bool active_ = false;
    std::map<VaneKey, std::size_t> index_;
    std::vector<std::vector<std::size_t>> members_;
    std::vector<PointIndex> trees_;
};

// How a Clump picking centers of its own sizes its clumps: clumpBy "count": about
// `count` clumps over the strands; "size": clumps about `size` apart (a length), as many as fit.
// The other is 0 (planClumpCenters, vaneCenters); both 0: no clumps.
struct ClumpSizing {
    std::size_t count = 0;
    float size = 0.0f;
    float randomness = static_cast<float>(kCenterRandomness);  // 0 evenly spread, 1 anywhere
    bool none() const { return count == 0 && !(size > 0.0f && std::isfinite(size)); }
};
ClumpSizing clumpSizing(const ParamSet& params) {
    ClumpSizing s;
    if (params.getString("clumpBy") == "size") s.size = static_cast<float>(params.getDouble("size"));
    else s.count = static_cast<std::size_t>(params.getInt("count"));
    s.randomness = std::clamp(static_cast<float>(params.getDouble("randomness")), 0.0f, static_cast<float>(kMaxCenterRandomness));
    return s;
}

// A Clump's own centers on barbs: by count, about `count` centers shared out over the vanes by their barbs (at
// least one each); by size, as many on each vane as fit `size` apart along it (its first barb's
// root to its last's; at least one). Spread evenly along each vane by barb index with a little
// jitter, among the vane's core barbs (preview_core.h), so every preview picks the render's
// centers. Each center names its vane (featherId, side) for Clump.
GuidesPtr vaneCenters(const StrandSet& in, ClumpSizing sizing, const ScalarField& weight, std::uint64_t seed) {
    const std::size_t count = std::max<std::size_t>(sizing.count, 1);
    auto centers = std::make_shared<GuideSet>();
    std::map<VaneKey, std::size_t> index;
    std::vector<VaneKey> keys;
    std::vector<std::vector<std::size_t>> vanes;  // barbs per vane, in input order
    const std::vector<float>* barbIndex = in.strandChannel(kBarbIndexChannel);
    std::size_t barbs = 0;
    const PreviewCore core(in);  // the barbs every preview holds (preview_core.h)
    const VaneKeys vaneOf(in);
    for (std::size_t s = 0; s < in.strandCount(); ++s) {
        if (!vaneOf.clumps(s) || in.strandPointCount(s) < 2 || !core.core(s)) continue;  // (a shaft: no barb)
        const VaneKey key = vaneOf.of(s);
        const auto [it, fresh] = index.emplace(key, vanes.size());
        if (fresh) {
            vanes.emplace_back();
            keys.push_back(key);
        }
        vanes[it->second].push_back(s);
        ++barbs;
    }
    const bool weighted = !weight.isConstant() || weight.maximum() < 1.0f;
    for (std::size_t v = 0; v < vanes.size(); ++v) {
        std::vector<std::size_t>& members = vanes[v];
        // Each barb's place along the vane: its barbIndex (the same whether or not the preview
        // thinned its neighbours), else its order.
        // Along a parent: its order by parentU.
        const bool alongParent = keys[v].second == kAlongParent;
        const bool byIndex = barbIndex && !alongParent;
        std::vector<float> places(members.size());
        for (std::size_t m = 0; m < members.size(); ++m) {
            places[m] = alongParent ? vaneOf.place(members[m]) : byIndex ? (*barbIndex)[members[m]] : static_cast<float>(m);
        }
        if (byIndex || alongParent) {
            std::vector<std::size_t> order(members.size());
            for (std::size_t m = 0; m < order.size(); ++m) order[m] = m;
            std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return places[a] < places[b]; });
            std::vector<std::size_t> sortedMembers(members.size());
            std::vector<float> sortedPlaces(members.size());
            for (std::size_t m = 0; m < order.size(); ++m) {
                sortedMembers[m] = members[order[m]];
                sortedPlaces[m] = alongParent ? static_cast<float>(m) : places[order[m]];
            }
            members.swap(sortedMembers);
            places.swap(sortedPlaces);
        }
        const float span = byIndex ? places.back() + 1.0f : static_cast<float>(members.size());
        std::size_t wanted = 1;
        if (sizing.size > 0.0f) {
            const Vec3f first = in.strandPoints(members.front())[0], last = in.strandPoints(members.back())[0];
            const double along = static_cast<double>((last - first).length());
            if (std::isfinite(along)) {
                wanted = static_cast<std::size_t>(std::clamp(std::llround(along / static_cast<double>(sizing.size)), 1LL, 1000000LL));
            }
        } else {
            wanted = std::max<std::size_t>(
                1, static_cast<std::size_t>(std::llround(static_cast<double>(count) * static_cast<double>(members.size()) /
                                                         static_cast<double>(barbs))));
        }
        const std::uint64_t vaneHash = hashCombine(hashCombine(hash64(static_cast<std::uint64_t>(keys[v].first)),
                                                               static_cast<std::uint64_t>(keys[v].second + 2)),
                                                   seed ^ 0xFEA7C);
        std::size_t previous = SIZE_MAX;
        for (std::size_t j = 0; j < wanted; ++j) {
            const float jitter = 0.8f * (unitFloat(hashCombine(vaneHash, j)) - 0.5f);
            const float target = (static_cast<float>(j) + 0.5f + jitter) * span / static_cast<float>(wanted);
            // The member whose place is nearest the target (places are sorted).
            const auto above = std::lower_bound(places.begin(), places.end(), target);
            std::size_t best = std::min(static_cast<std::size_t>(above - places.begin()), members.size() - 1);
            if (best > 0 && std::abs(places[best - 1] - target) <= std::abs(places[best] - target)) --best;
            if (best == previous) continue;
            previous = best;
            const std::size_t s = members[best];
            if (weighted && unitFloat(hashCombine(in.ids()[s], seed ^ 0xC3E7ull)) >= weight.at(in, s)) continue;
            const Vec3f* pts = in.strandPoints(s);
            Guide& g = centers->add(in.ids()[s], std::vector<Vec3f>(pts, pts + in.strandPointCount(s)));
            g.root = in.roots()[s];
            g.attributes[kFeatherChannel] = static_cast<float>(keys[v].first);
            g.attributes[kSideChannel] = static_cast<float>(keys[v].second);
        }
    }
    return GuidesPtr(centers);
}

// A Clump's choice (without a centers input) of clump centers among the strands of `in`, about
// `spacing` apart, in two parts, so that a change of the randomness moves the same centers a
// little instead of picking others: planClumpCenters works out (without the randomness) the even
// centers and each one's way to its random spot, placeClumpCenters moves each center `randomness`
// of its way (past its random spot above 1) and takes the strand rooted nearest there. A center
// keeps its ID (its even strand's) wherever it lands, so its clump keeps its number, and a small
// change moves only the borders between clumps a little. Local, so an edit of the scalp (or of the
// strands) in one place changes the centers only near it. Only the preview core's strands
// (preview_core.h: those every preview holds) may be centers, so preview and render pick the same,
// and strands of fewer than 2 points never are; the count's box off a scalp is the core's too. Positions are the roots on the rest scalp (CageBinding:
// the same whatever the subdivision; without a scalp, the first points).
// 1. Darts, kDartsPerClump per spacing squared: on a scalp, points on its rest surface, each
//    face's from its own area and a hash of the face and the seed, each landing on the candidate
//    rooted nearest (within the spacing; none: no strands grow there); off one, the candidates
//    themselves, each one with that many over the candidates within the spacing of it (on a pi
//    spacing^2 patch), by a hash of its ID and the seed. Either way a dart depends only on what lies
//    around it. `weight` (centerWeight) lets only some candidates through (by ID).
// 2. Each dart in turn by its priority (a hash) makes its candidate an even center unless a center
//    already taken lies within kEvenShare spacings. Whether a dart is taken depends only on the
//    darts within that of higher priority (and theirs on theirs): the same as a search of the
//    neighborhood would decide, so an edit's effect fades within a few spacings. The darts'
//    density is fitted (by simulation) so that about one center falls per spacing squared.
// 3. Each even center's random spot: anywhere within kRandomReach spacings of it, along the scalp,
//    by a hash of its ID (a disc around it: at randomness 1 neighbours may land side by side).
// clumpBy size: the spacing is the size, wherever the scalp and however big. clumpBy count: about
// `count` clumps over the scalp, so the spacing is its rest area (without a scalp, the roots' box)
// over the count, square-rooted: global by nature; it is rounded to 1% steps so that an edit
// that changes the area a little keeps it (and the centers away from the edit).
struct CenterPlan {
    std::vector<std::size_t> even;  // per center: the strand of `in` it is at randomness 0
    std::vector<StrandId> ids;      // its ID (its even strand's)
    std::vector<Vec3f> evenAt, way; // its root there (rest) and the way to its random spot
    std::vector<std::size_t> allowed;          // the strands a moved center may land on
    std::shared_ptr<const PointIndex> index;   // their roots
    // The choice depends on the strands' roots and IDs alone (every strand rooted on the scalp, no
    // weight left out): the same strands while no root moves.
    bool byRoots = false;
    float spacing = 0.0f;  // how far apart the centers were planned (the size, or the count's spacing)
    // Centers on the scalp (Clump's version 2, on a scalp): placed as a Scatter places roots (its
    // seeded spots at one per spacing squared, relaxed apart for the even ones: scatterSpots,
    // relaxSpots), each even center a spot on the rest scalp itself, not the root of the strand
    // nearest it (`even` that strand), so the count is the scalp's, never the preview core's: a
    // center takes the shape of the core strand rooted nearest its spot, moved there
    // (clumpAxisOffsets).
    bool onSpots = false;
};
// A scalp in a frame of its own, the same to the bit however the scalp is turned (a groom read in
// another up axis: a quarter turn swaps and negates coordinates, which floats round alike only per
// operation): the frame of its first face that is no sliver (its first corner, the edge from it and
// its normal, in doubles), each point's coordinates there on a lattice of a millionth of that
// edge. Relaxing on it (relaxSpots: many steps, each rounding fed into the next) gives the same
// roots (faces and barycentrics, the same topology) in any orientation; and from that one face
// alone, an edit of the scalp elsewhere leaves every coordinate far from it as it was (local).
struct CanonicalScalp {
    std::unique_ptr<ScalpMesh> mesh;
    double origin[3] = {0, 0, 0}, axes[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, step = 0.0;
    Vec3f to(const Vec3f& p) const {
        const double d[3] = {p.x - origin[0], p.y - origin[1], p.z - origin[2]};
        float out[3];
        for (int a = 0; a < 3; ++a) {
            const double c = d[0] * axes[a][0] + d[1] * axes[a][1] + d[2] * axes[a][2];
            out[a] = static_cast<float>(step > 0.0 ? std::round(c / step) * step : c);
        }
        return {out[0], out[1], out[2]};
    }
};
CanonicalScalp canonicalScalp(const ScalpMesh& rest) {
    CanonicalScalp c;
    const std::vector<Vec3f>& pts = rest.points();
    if (pts.empty()) return c;
    double longest = 0.0;  // the longest edge of the first faces: what a sliver is next to
    for (std::size_t f = 0; f < std::min<std::size_t>(rest.triangleCount(), 64); ++f) {
        const auto& tri = rest.triangles()[f];
        for (int k = 0; k < 3; ++k) {
            const Vec3f& a = pts[static_cast<std::size_t>(tri[static_cast<std::size_t>(k)])];
            const Vec3f& b = pts[static_cast<std::size_t>(tri[static_cast<std::size_t>((k + 1) % 3)])];
            const double e[3] = {double(b.x) - a.x, double(b.y) - a.y, double(b.z) - a.z};
            longest = std::max(longest, std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]));
        }
    }
    for (const auto& tri : rest.triangles()) {
        const Vec3f& a = pts[static_cast<std::size_t>(tri[0])];
        const Vec3f& b = pts[static_cast<std::size_t>(tri[1])];
        const Vec3f& d = pts[static_cast<std::size_t>(tri[2])];
        const double e[3] = {double(b.x) - a.x, double(b.y) - a.y, double(b.z) - a.z};
        const double g[3] = {double(d.x) - a.x, double(d.y) - a.y, double(d.z) - a.z};
        const double n[3] = {e[1] * g[2] - e[2] * g[1], e[2] * g[0] - e[0] * g[2], e[0] * g[1] - e[1] * g[0]};
        const double nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        const double el = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
        if (!(nl > 1e-3 * longest * longest) || !(el > 0.0)) continue;
        c.origin[0] = a.x;
        c.origin[1] = a.y;
        c.origin[2] = a.z;
        c.step = el * 1e-6;
        for (int k = 0; k < 3; ++k) {
            c.axes[0][k] = e[k] / el;
            c.axes[2][k] = n[k] / nl;
        }
        const double* x = c.axes[0];
        const double* z = c.axes[2];
        c.axes[1][0] = z[1] * x[2] - z[2] * x[1];
        c.axes[1][1] = z[2] * x[0] - z[0] * x[2];
        c.axes[1][2] = z[0] * x[1] - z[1] * x[0];
        break;
    }
    std::vector<Vec3f> moved(pts.size());
    for (std::size_t i = 0; i < pts.size(); ++i) moved[i] = c.to(pts[i]);
    c.mesh = std::make_unique<ScalpMesh>(std::move(moved), rest.triangles());
    return c;
}

// Darts per clump (per spacing squared) for kEvenShare 0.7: the density of darts whose priority
// pick, kept kEvenShare apart, leaves one center per spacing squared (random sequential
// adsorption, measured on a plane).
constexpr float kDartsPerClump = 4.98f;

// `scale`: the groom's (EvalContext::scale), the spacing by count rounds at.
// `spots`: centers on the scalp (CenterPlan::onSpots), where there is one.
CenterPlan planClumpCenters(const StrandSet& in, const ScalpMesh* scalp, std::size_t count, float size,
                            const ScalarField& weight, std::uint64_t seed, double scale = 1.0, bool spots = false) {
    CenterPlan plan;
    const bool bySize = size > 0.0f && std::isfinite(size);
    if (in.empty() || (count == 0 && !bySize)) return plan;
    // Roots on the rest scalp when it has one, so centers stay put while it deforms; on a refined
    // scalp, on its cage (CageBinding), so the same centers whatever the subdivision.
    const CageBinding binding(scalp);
    std::vector<Vec3f> rootPositions(in.strandCount());
    // The strands in chunks side by side, each chunk's counts, candidates and box merged in
    // chunk order after (a count and a box are the same in any order; the candidates keep the
    // strands' order): the same whatever the thread count. Only the preview core counts
    // (preview_core.h: the strands every preview holds), so the centers, and with them every
    // clump, are the same at every preview density.
    const PreviewCore core(in);
    constexpr std::size_t kChunk = 4096;
    const std::size_t chunks = (in.strandCount() + kChunk - 1) / kChunk;
    struct Chunk {
        std::size_t rooted = 0, counted = 0;
        std::vector<std::size_t> candidates;  // the core strands with a curve
        Vec3f lo, hi;                         // the box of the roots of its core strands with points
        bool any = false;
    };
    std::vector<Chunk> parts(chunks);
    parallelFor(0, chunks, [&](std::size_t c) {
        Chunk& part = parts[c];
        const std::size_t end = std::min(in.strandCount(), (c + 1) * kChunk);
        for (std::size_t s = c * kChunk; s < end; ++s) {
            const StrandRoot& root = in.roots()[s];
            const std::size_t n = in.strandPointCount(s);
            const Vec3f r = binding.stablePosition(root, n ? in.strandPoints(s)[0] : Vec3f{});
            rootPositions[s] = r;
            if (!core.core(s)) continue;
            ++part.counted;
            part.rooted += scalp && scalp->contains(root) ? 1 : 0;
            if (n >= 2) part.candidates.push_back(s);
            if (n == 0) continue;  // where no strand grows
            if (!part.any) {
                part.lo = part.hi = r;
                part.any = true;
            } else {
                part.lo = minPerAxis(part.lo, r);
                part.hi = maxPerAxis(part.hi, r);
            }
        }
    }, 1);
    std::size_t rootedCount = 0, coreCount = 0;
    std::vector<std::size_t> candidateStrands;
    candidateStrands.reserve(in.strandCount());
    Vec3f lo, hi;
    bool anyRoot = false;
    for (const Chunk& part : parts) {
        rootedCount += part.rooted;
        coreCount += part.counted;
        candidateStrands.insert(candidateStrands.end(), part.candidates.begin(), part.candidates.end());
        if (!part.any) continue;
        if (!anyRoot) {
            lo = part.lo;
            hi = part.hi;
            anyRoot = true;
        } else {
            lo = minPerAxis(lo, part.lo);
            hi = maxPerAxis(hi, part.hi);
        }
    }
    if (candidateStrands.empty()) return plan;  // no core strand with a curve
    const ScalpMesh* cage = binding.cage();
    const bool onScalp = scalp && scalp->triangleCount() > 0 && rootedCount == coreCount &&
                         std::isfinite(cage->restTotalArea()) && cage->restTotalArea() > 0.0f;

    // The spacing: the size, or the scalp's rest area (without one, the roots' box: its largest
    // two extents) over the count, in 1% steps.
    float spacing = size;
    if (!bySize) {
        float area = 0.0f;
        if (onScalp) {
            area = cage->restTotalArea();
        } else {
            const Vec3f ext = hi - lo;
            const float e[3] = {ext.x, ext.y, ext.z};
            float a = std::max({e[0], e[1], e[2]}), b = 0.0f;
            for (const float v : e) {
                if (v < a) b = std::max(b, v);
            }
            area = std::max(a * std::max(b, a * 0.1f), 1e-12f);
        }
        spacing = roundToPercentStep(std::sqrt(area / static_cast<float>(count)), scale);
    }
    if (!(spacing > 0.0f) || !std::isfinite(spacing)) return plan;
    plan.spacing = spacing;
    const float apart = kEvenShare * spacing;

    // 1. The darts, each with its priority and the candidate it lands on.
    const std::size_t n = candidateStrands.size();
    std::vector<Vec3f> positions(n);
    for (std::size_t i = 0; i < n; ++i) positions[i] = rootPositions[candidateStrands[i]];
    const float spacing2 = spacing * spacing;
    const bool weighted = !weight.isConstant() || weight.maximum() < 1.0f;
    // centerWeight's chance, by the strand's ID: each candidate's worked out once (weighted only).
    std::vector<char> through;
    if (weighted) {
        through.resize(n);
        parallelFor(0, n, [&](std::size_t i) {
            const std::size_t s = candidateStrands[i];
            through[i] = unitFloat(hashCombine(in.ids()[s], seed ^ 0xC3E7ull)) < weight.at(in, s) ? 1 : 0;
        }, 1024);
    }
    auto letThrough = [&](std::size_t i) { return !weighted || through[i] != 0; };
    struct Dart {
        std::uint64_t priority;
        std::uint32_t candidate;
    };
    std::vector<Dart> darts;
    plan.onSpots = spots && onScalp;
    std::shared_ptr<const PointIndex> rooted;  // the candidates' roots (on the scalp)
    if (plan.onSpots) {
        // Centers on the scalp, placed as a Scatter places roots (scatter.cpp: the same spots for
        // the same density and seed, relaxed the same way): spots at one per spacing squared on the
        // rest scalp where strands grow (within twice the core strands' spacing of one: farther is
        // bald scalp), each center's even spot its spot relaxed apart (blue noise), its random spot
        // the spot itself, `randomness` of the way between them (placeClumpCenters), as Scatter
        // mixes a root's. Its axis: the core strand rooted nearest its spot, moved there.
        rooted = std::make_shared<const PointIndex>(positions);
        std::unique_ptr<ScalpMesh> restMesh;
        if (cage->hasRest()) restMesh = std::make_unique<ScalpMesh>(cage->restPoints(), cage->triangles());
        const ScalpMesh& rest = restMesh ? *restMesh : *cage;
        // Placed and relaxed on the scalp in a frame of its own (the same in any up axis), the core
        // strands' roots taken there too; the centers' spots on the rest scalp after (by face).
        const CanonicalScalp frame = canonicalScalp(rest);
        const ScalpMesh& placeOn = *frame.mesh;
        std::vector<Vec3f> framed(n);
        for (std::size_t i = 0; i < n; ++i) framed[i] = frame.to(positions[i]);
        const PointIndex nearest(std::move(framed));
        const float area = cage->restTotalArea();
        const float coreSpacing = std::sqrt(area / static_cast<float>(n));
        const float land2 = std::max(spacing2, 4.0f * coreSpacing * coreSpacing);
        auto grows = [&](const StrandRoot& root, std::size_t* at) {
            float d2 = 0.0f;
            const std::size_t c = nearest.nearest(placeOn.position(root), &d2);
            if (at) *at = c;
            return c != SIZE_MAX && d2 <= land2 && letThrough(c);
        };
        constexpr double kMostSpots = 2e6;  // clumps finer than this are below any strand spacing
        const double density = std::min(1.0 / static_cast<double>(spacing2), kMostSpots / static_cast<double>(area));
        ScatteredSpots spotsOn = scatterSpots(placeOn, density, seed ^ 0xA07C1u, [&](const StrandRoot& r) { return grows(r, nullptr); });
        std::vector<StrandRoot> even = spotsOn.roots;
        constexpr float kHexSpacing = 1.0746f;  // sqrt(2 / sqrt(3)): Scatter's spacing for one per unit area
        relaxSpots(even, placeOn, kHexSpacing / static_cast<float>(std::sqrt(density)),
                   [&](const StrandRoot& r) { return grows(r, nullptr); });
        const std::size_t centers = even.size();
        plan.even.resize(centers);
        plan.ids.resize(centers);
        plan.evenAt.resize(centers);
        plan.way.resize(centers);
        parallelFor(0, centers, [&](std::size_t c) {
            const Vec3f at = rest.position(even[c]);
            std::size_t nearestStrand = SIZE_MAX;
            grows(even[c], &nearestStrand);
            plan.even[c] = candidateStrands[nearestStrand == SIZE_MAX ? 0 : nearestStrand];
            plan.ids[c] = hashCombine(spotsOn.ids[c], 0x5B07ull) | 1u;  // apart from the strands' IDs
            plan.evenAt[c] = at;
            plan.way[c] = rest.position(spotsOn.roots[c]) - at;
        }, 64);
        if (!weighted) {
            plan.allowed = candidateStrands;
            plan.index = rooted;
        } else {
            std::vector<Vec3f> allowedAt;
            for (std::size_t i = 0; i < n; ++i) {
                if (!letThrough(i)) continue;
                plan.allowed.push_back(candidateStrands[i]);
                allowedAt.push_back(positions[i]);
            }
            plan.index = std::make_shared<const PointIndex>(std::move(allowedAt));
        }
        plan.byRoots = weight.isConstant() && weight.maximum() >= 1.0f;
        return plan;
    }
    if (onScalp) {
        // On the scalp: points on its rest surface, kDartsPerClump per spacing squared, each face's
        // from its own area and hash (at most kMostDarts on the scalp: clumps finer than that are
        // below any strand spacing); each lands on the candidate rooted nearest, when one is within
        // the spacing (none: no strands grow there).
        constexpr double kMostDarts = 2e6;
        const double area = cage->restTotalArea();
        const double density = std::min(static_cast<double>(kDartsPerClump) / static_cast<double>(spacing2), kMostDarts / area);
        const std::uint64_t seedHash = hash64(seed ^ 0xA07C1u);
        const std::size_t faces = cage->triangleCount();
        std::vector<std::size_t> first(faces + 1, 0);
        for (std::size_t f = 0; f < faces; ++f) {
            const double expected = static_cast<double>(cage->restTriangleArea(f)) * density;
            std::size_t k = 0;
            if (expected > 0.0) {
                k = static_cast<std::size_t>(std::min(expected, 1e7));
                if (unitFloat(hash64(hashCombine(seedHash, f))) < static_cast<float>(expected - static_cast<double>(k))) ++k;
            }
            first[f + 1] = first[f] + k;
        }
        rooted = std::make_shared<const PointIndex>(positions);
        const PointIndex& nearest = *rooted;
        // Where strands grow: a dart within the spacing of a candidate.
        const float land2 = spacing2;
        darts.resize(first[faces]);
        parallelFor(0, faces, [&](std::size_t f) {
            const std::uint64_t faceHash = hashCombine(seedHash, f);
            for (std::size_t at = first[f]; at < first[f + 1]; ++at) {
                const std::uint64_t id = hashCombine(faceHash, at - first[f]);
                Rng rng(id);
                const float su = std::sqrt(rng.nextFloat());
                const float r2 = rng.nextFloat();
                const StrandRoot root{static_cast<std::int32_t>(f), su * (1.0f - r2), su * r2};
                float d2 = 0.0f;
                const Vec3f spot = cage->restPositionOr(root, cage->position(root));
                const std::size_t c = nearest.nearest(spot, &d2);
                const bool lands = c != SIZE_MAX && d2 <= land2 && letThrough(c);
                darts[at] = {hash64(id), lands ? static_cast<std::uint32_t>(c) : std::numeric_limits<std::uint32_t>::max()};
            }
        }, 64);
    } else {
        // Off a scalp: the candidates themselves, each one with the chance that makes about as many
        // per spacing squared: pi kDartsPerClump over the candidates within the spacing of it (itself
        // among them; counted only as far as decides it), by a hash of its ID and the seed.
        const CellGrid cells(positions, spacing);
        const float wanted = 3.14159265f * kDartsPerClump;
        std::vector<char> dart(n, 0);
        parallelFor(0, n, [&](std::size_t i) {
            const float u = unitFloat(hash64(hashCombine(in.ids()[candidateStrands[i]] ^ 0xDA27Full, seed)));
            std::size_t found = 0;
            bool is = true;
            const Vec3f& p = positions[i];
            cells.around(p, [&](std::uint32_t j) {
                const Vec3f d = positions[j] - p;
                if (d.dot(d) > spacing2) return true;
                ++found;
                is = static_cast<float>(found) * u < wanted;
                return is;
            });
            dart[i] = is && letThrough(i) ? 1 : 0;
        }, 256);
        for (std::size_t i = 0; i < n; ++i) {
            if (dart[i]) darts.push_back({hash64(hashCombine(in.ids()[candidateStrands[i]], seed ^ 0xA07C1ull)), static_cast<std::uint32_t>(i)});
        }
    }

    // 2. The darts by priority (then by the candidate, for equals), each making its candidate a
    // center unless it is one already or one lies within `apart`.
    std::sort(darts.begin(), darts.end(),
              [](const Dart& a, const Dart& b) { return a.priority != b.priority ? a.priority < b.priority : a.candidate < b.candidate; });
    std::vector<char> taken(n, 0);
    GrowingCellGrid centersNear(apart);
    // A hair under `apart`: strands laid out on a lattice (a uvGrid) can sit exactly that far
    // apart, and a distance at the very edge would go either way with the rounding of the scene's
    // scale; this keeps such a pair on one side at every scale.
    const float barred = apart * (1.0f - 1e-4f);
    for (const Dart& dart : darts) {
        const std::uint32_t i = dart.candidate;
        if (i >= n) continue;  // no strands grow here
        if (taken[i]) continue;  // (the strand's root, once)
        const Vec3f& r = positions[i];
        bool tooClose = false;
        centersNear.around(r, [&](const Vec3f& q, std::uint32_t) {
            tooClose = (q - r).length() < barred;
            return !tooClose;
        });
        if (tooClose) continue;
        centersNear.add(r, i);
        taken[i] = 1;
        plan.even.push_back(candidateStrands[i]);
        plan.ids.push_back(in.ids()[candidateStrands[i]]);
        plan.evenAt.push_back(r);
    }
    // 3. Each center's way to its random spot: anywhere in the disc kRandomReach spacings around it
    // on the scalp (square to its rest face's normal; off one, in the ball), by a hash of its ID.
    plan.way.resize(plan.even.size());
    parallelFor(0, plan.even.size(), [&](std::size_t c) {
        const std::uint64_t h = hashCombine(plan.ids[c], seed ^ 0x5A7D0Full);
        const float reach = kRandomReach * spacing;
        // In the plane of its rest face, from the face's first edge: the same spot however the
        // scalp is turned (a groom read in another up axis grows the same clumps, turned).
        Vec3f normal{}, edge{};
        if (onScalp) {
            const std::int32_t face = binding.toCage(in.roots()[plan.even[c]]).face;
            const auto& tri = cage->triangles()[static_cast<std::size_t>(face)];
            const std::vector<Vec3f>& pts = cage->hasRest() ? cage->restPoints() : cage->points();
            const Vec3f a = pts[static_cast<std::size_t>(tri[0])];
            edge = pts[static_cast<std::size_t>(tri[1])] - a;
            normal = edge.cross(pts[static_cast<std::size_t>(tri[2])] - a);
        }
        if (normal.dot(normal) > 0.0f && edge.dot(edge) > 0.0f) {
            normal = normal.normalized();
            const Vec3f side = edge.normalized(), other = normal.cross(side);
            const float angle = kTwoPi * unitFloat(hashCombine(h, 1)), radius = std::sqrt(unitFloat(hashCombine(h, 2)));
            plan.way[c] = (side * pm::cos(angle) + other * pm::sin(angle)) * (radius * reach);
        } else {
            const float z = 2.0f * unitFloat(hashCombine(h, 3)) - 1.0f, angle = kTwoPi * unitFloat(hashCombine(h, 1));
            const float across = std::sqrt(std::max(0.0f, 1.0f - z * z));
            const float radius = pm::cbrt(unitFloat(hashCombine(h, 2)));
            plan.way[c] = Vec3f{across * pm::cos(angle), across * pm::sin(angle), z} * (radius * reach);
        }
    });
    // The strands a moved center may land on: the candidates centerWeight lets through (all of
    // them without a weight: the darts' index over their roots again).
    if (!weighted && rooted) {
        plan.allowed = candidateStrands;
        plan.index = rooted;
    } else {
        std::vector<Vec3f> allowedAt;
        for (std::size_t i = 0; i < n; ++i) {
            if (!letThrough(i)) continue;
            plan.allowed.push_back(candidateStrands[i]);
            allowedAt.push_back(positions[i]);
        }
        plan.index = std::make_shared<const PointIndex>(std::move(allowedAt));
    }
    plan.byRoots = onScalp && weight.isConstant() && weight.maximum() >= 1.0f;
    return plan;
}

// The strand each center of `plan` is at `randomness`: the one rooted nearest its spot there, and
// (with `at`) the spot itself, `randomness` of its way from its even one (on the rest scalp), which
// moves smoothly where the strand taken steps from one to the next.
std::vector<std::size_t> placeClumpCenters(const CenterPlan& plan, float randomness, std::vector<Vec3f>* at = nullptr) {
    std::vector<std::size_t> chosen(plan.even.size());
    if (at) at->resize(plan.even.size());
    const float r = std::clamp(randomness, 0.0f, static_cast<float>(kMaxCenterRandomness));
    parallelFor(0, chosen.size(), [&](std::size_t c) {
        const Vec3f spot = plan.evenAt[c] + plan.way[c] * r;
        if (at) (*at)[c] = r == 0.0f ? plan.evenAt[c] : spot;
        if (r == 0.0f || !plan.index || plan.index->empty()) {
            chosen[c] = plan.even[c];
            return;
        }
        const std::size_t k = plan.index->nearest(spot);
        chosen[c] = k == SIZE_MAX ? plan.even[c] : plan.allowed[k];
    }, 64);
    return chosen;
}

// Centers on the scalp (CenterPlan::onSpots): per center c below `count` (its axis strand
// `strands[c]` of `in`, its spot `at[c]` on the rest scalp), how far its axis moves from its
// strand's root to its spot on the scalp as it is now: the spot's way from that root on the rest
// scalp, turned as the root's face of the cage turned from its rest pose (its first edge and its
// normal), so the clumps move with a moving head (a stretch of the scalp left out: the ways are a
// core strand's spacing or so). Zero from `count` on (centers that are their strands: a tube's).
std::vector<Vec3f> clumpAxisOffsets(const StrandSet& in, const ScalpMesh* scalp, const std::vector<std::size_t>& strands,
                                    const std::vector<Vec3f>& at, std::size_t count) {
    std::vector<Vec3f> out(strands.size());
    const CageBinding binding(scalp);
    const ScalpMesh* cage = binding.cage();
    if (!cage) return out;
    const std::vector<Vec3f>& now = cage->points();
    const std::vector<Vec3f>& rest = cage->hasRest() ? cage->restPoints() : now;
    parallelFor(0, std::min({count, strands.size(), at.size()}), [&](std::size_t c) {
        const std::size_t s = strands[c];
        const std::size_t points = in.strandPointCount(s);
        const Vec3f way = at[c] - binding.stablePosition(in.roots()[s], points ? in.strandPoints(s)[0] : Vec3f{});
        out[c] = way;
        const StrandRoot root = binding.toCage(in.roots()[s]);
        if (&rest == &now || root.face < 0 || static_cast<std::size_t>(root.face) >= cage->triangleCount()) return;
        const auto& tri = cage->triangles()[static_cast<std::size_t>(root.face)];
        auto frame = [&](const std::vector<Vec3f>& p, Vec3f* e, Vec3f* o, Vec3f* n) {
            const Vec3f a = p[static_cast<std::size_t>(tri[0])];
            const Vec3f edge = p[static_cast<std::size_t>(tri[1])] - a;
            const Vec3f normal = edge.cross(p[static_cast<std::size_t>(tri[2])] - a);
            if (!(edge.dot(edge) > 0.0f) || !(normal.dot(normal) > 0.0f)) return false;
            *e = edge.normalized();
            *n = normal.normalized();
            *o = n->cross(*e);
            return true;
        };
        Vec3f e0, o0, n0, e1, o1, n1;
        if (!frame(rest, &e0, &o0, &n0) || !frame(now, &e1, &o1, &n1)) return;
        out[c] = e1 * way.dot(e0) + o1 * way.dot(o0) + n1 * way.dot(n0);
    }, 256);
    // The axis's root back on the scalp drawn (a spot moved by the randomness went along its
    // face's plane, a chord off a curved scalp): the scalp's point nearest where it moved to.
    if (scalp && scalp->triangleCount() > 0) {
        parallelFor(0, std::min({count, strands.size(), at.size()}), [&](std::size_t c) {
            const std::size_t s = strands[c];
            if (in.strandPointCount(s) == 0) return;
            const Vec3f root = in.strandPoints(s)[0];
            const SurfacePoint near = scalp->closestPoint(root + out[c]);
            if (near.root.face >= 0) out[c] = near.position - root;
        }, 256);
    }
    return out;
}

// Clump's followTubes: the centers of its own for strands filling tube guides (an Interpolate's
// fillTubes: tubeId, tubeU, tubeV). Of the centers `strands` (their IDs `ids`, their spots `at`)
// picked over the whole scalp, those on a strand in a tube give way; then each tube picks its own
// among its core strands (those `weight` lets through, by ID as planClumpCenters lets them),
// `spacing` apart (the whole scalp's: clumpBy size's size or count's spacing), as planClumpCenters
// picks off a scalp (their roots on the rest scalp, CageBinding), moved `randomness` of their way
// as ever, appended. Each tube's centers are its own strands, so they lie inside its shape, and
// since a strand in a tube is the tube's point of its section coordinates at every t (fillTubes),
// gathering it toward one at the same distance along gathers it in section space: the clumps
// flatten, twist and taper with the tube. Tubes in their numbers' order, each picked on its own:
// the same whatever the thread count.
// Clump's within picks each group's centers the same way (groups: each strand's group number, all
// of them 0 or more), with `atLeastOne`: a group too small for one at the spacing takes its core
// strand rooted nearest the middle of its roots, so every group clumps.
// Returns how many of the centers given stay (the first ones, in their order).
std::size_t addGroupCenters(const StrandSet& in, const std::vector<float>& tubeIds, const ScalpMesh* scalp, float spacing,
                    float randomness, const ScalarField& weight, std::uint64_t seed, double scale,
                    std::vector<std::size_t>& strands, std::vector<StrandId>& ids, std::vector<Vec3f>& at,
                    bool atLeastOne = false) {
    std::size_t kept = 0;
    for (std::size_t c = 0; c < strands.size(); ++c) {
        if (tubeIds[strands[c]] >= 0.0f) continue;
        strands[kept] = strands[c];
        ids[kept] = ids[c];
        if (c < at.size()) at[kept] = at[c];
        ++kept;
    }
    strands.resize(kept);
    ids.resize(kept);
    at.resize(kept);
    if (!(spacing > 0.0f) || !std::isfinite(spacing)) return kept;
    const PreviewCore core(in);
    const bool weighted = !weight.isConstant() || weight.maximum() < 1.0f;
    std::map<float, std::vector<std::size_t>> byTube;
    for (std::size_t s = 0; s < in.strandCount(); ++s) {
        if (!(tubeIds[s] >= 0.0f) || !core.core(s) || in.strandPointCount(s) < 2) continue;
        if (weighted && !(unitFloat(hashCombine(in.ids()[s], seed ^ 0xC3E7ull)) < weight.at(in, s))) continue;
        byTube[tubeIds[s]].push_back(s);
    }
    std::vector<const std::vector<std::size_t>*> tubes;
    for (const auto& [number, members] : byTube) tubes.push_back(&members);
    ParamSet every;
    every.set("weight", 1.0);
    const ScalarField all(every, "weight", nullptr);
    const CageBinding binding(scalp);
    struct Picked {
        std::vector<std::size_t> strands;
        std::vector<StrandId> ids;
        std::vector<Vec3f> at;
    };
    std::vector<Picked> picked(tubes.size());
    parallelFor(0, tubes.size(), [&](std::size_t t) {
        const std::vector<std::size_t>& members = *tubes[t];
        StrandSet sub;
        sub.reserve(members.size(), 2 * members.size());
        for (const std::size_t s : members) {
            const Vec3f q = binding.stablePosition(in.roots()[s], in.strandPoints(s)[0]);
            sub.addStrand(in.ids()[s], {q, q});
        }
        const CenterPlan plan = planClumpCenters(sub, nullptr, 0, spacing, all, seed, scale);
        std::vector<Vec3f> spots;
        const std::vector<std::size_t> chosen = placeClumpCenters(plan, randomness, &spots);
        for (std::size_t c = 0; c < chosen.size(); ++c) {
            picked[t].strands.push_back(members[chosen[c]]);
            picked[t].ids.push_back(plan.ids[c]);
            picked[t].at.push_back(spots[c]);
        }
        if (atLeastOne && chosen.empty() && !members.empty()) {
            Vec3f middle{};
            for (std::size_t m = 0; m < sub.strandCount(); ++m) middle = middle + sub.strandPoints(m)[0];
            middle = middle * (1.0f / static_cast<float>(sub.strandCount()));
            std::size_t best = 0;
            float nearest = std::numeric_limits<float>::max();
            for (std::size_t m = 0; m < sub.strandCount(); ++m) {
                const Vec3f d = sub.strandPoints(m)[0] - middle;
                if (d.dot(d) < nearest) {
                    nearest = d.dot(d);
                    best = m;
                }
            }
            picked[t].strands.push_back(members[best]);
            picked[t].ids.push_back(in.ids()[members[best]]);
            picked[t].at.push_back(sub.strandPoints(best)[0]);
        }
    }, 1);
    for (const Picked& p : picked) {
        strands.insert(strands.end(), p.strands.begin(), p.strands.end());
        ids.insert(ids.end(), p.ids.begin(), p.ids.end());
        at.insert(at.end(), p.at.begin(), p.at.end());
    }
    return kept;
}

}  // namespace

ClumpChoices clumpChoices(const ParamSet& params) {
    ClumpChoices c;
    auto text = [&](const char* name) { return params.has(name) ? params.getString(name) : std::string(); };
    const std::string from = params.has("centersFrom") ? params.getString("centersFrom") : std::string("pick");
    if (from == "inputPoints") {
        c.pick = false;
        c.axesFromCenters = false;
    } else if (from == "upstreamClump" || from == "upstreamClumpCurves") {
        c.pick = from == "upstreamClump";
        c.within = params.has("upstreamChannel") ? params.getString("upstreamChannel") : std::string("clumpId");
    } else {
        c.pick = from == "pick";
        c.known = from == "pick" || from == "inputCurves";
    }
    // Version 4: clumpBy centers, one at each center; within the groups it clumps inside.
    if (c.pick && text("clumpBy") == "centers") c.pick = false;
    const std::string within = text("within");
    if (!within.empty()) c.within = within;
    return c;
}

namespace {

// Clump's within: each strand's group, numbered in order of first appearance (the same strands,
// the same groups) by its region in `base` (none: all one) and its value of channel `name`: on
// `in`, else on `linked` when those are these strands as an earlier node left them (the same IDs);
// a Braid's braidSection read with its braidId (sections are numbered within their braid). A
// strand without a value (below 0) is a group of its own region's. Empty without such a channel.
std::vector<float> withinGroups(const StrandSet& in, const StrandSet* linked, const std::string& name, const std::vector<float>* base) {
    if (name.empty()) return {};
    const bool sameStrands = linked && linked->strandCount() == in.strandCount() && linked->ids() == in.ids();
    const std::vector<float>* up = in.strandChannel(name);
    const bool fromLinked = !up && sameStrands;
    if (fromLinked) up = linked->strandChannel(name);
    if (!up || up->size() != in.strandCount()) return {};
    const std::vector<float>* braid = nullptr;
    if (name == "braidSection") {
        braid = fromLinked ? linked->strandChannel("braidId") : in.strandChannel("braidId");
        if (braid && braid->size() != up->size()) braid = nullptr;
    }
    std::unordered_map<std::uint64_t, float> numberOf;
    std::vector<float> out(in.strandCount());
    for (std::size_t s = 0; s < out.size(); ++s) {
        const float region = base ? (*base)[s] : 0.0f;
        const float group = (*up)[s];
        std::uint64_t key = hashFloat(hashFloat(hash64(0x5CB1u), region), group >= 0.0f ? group : -1.0f);
        if (braid) key = hashFloat(key, (*braid)[s] >= 0.0f ? (*braid)[s] : -1.0f);
        out[s] = numberOf.emplace(key, static_cast<float>(numberOf.size())).first->second;
    }
    return out;
}

// Clump's within: the earlier Clump's edge channel (`name`Edge, Clump version 6: how far in from
// its clump's border each strand is rooted, 1 on its center, 0 on the border), on `in`, else on
// `linked` when those are these strands as an earlier node left them. Null without one.
const std::vector<float>* withinEdges(const StrandSet& in, const StrandSet* linked, const std::string& name) {
    if (name.empty()) return nullptr;
    const std::vector<float>* edges = in.strandChannel(name + "Edge");
    if (!edges && linked && linked->strandCount() == in.strandCount() && linked->ids() == in.ids()) {
        edges = linked->strandChannel(name + "Edge");
    }
    return edges && edges->size() == in.strandCount() ? edges : nullptr;
}

// A center curve with a shape: two points or more, apart (a point, or a Scatter of length 0, only
// places a clump: Clump version 4 then follows the hair there).
bool curveHasShape(const Vec3f* points, std::size_t count) {
    for (std::size_t i = 1; i < count; ++i) {
        const Vec3f d = points[i] - points[0];
        if (d.dot(d) > 1e-12f) return true;
    }
    return false;
}

// Whether every curve of a Clump's centers input is a point (curveHasShape: none), so the centers
// only place the clumps. None linked, or no curve: false.
bool centersAreSpots(const Value& centers) {
    std::size_t seen = 0;
    if (const GuidesPtr guides = valueAs<GuidesPtr>(centers)) {
        for (const Guide& g : guides->guides()) {
            if (curveHasShape(g.points.data(), g.points.size())) return false;
            ++seen;
        }
    } else if (const StrandsPtr set = valueAs<StrandsPtr>(centers)) {
        for (std::size_t s = 0; s < set->strandCount(); ++s) {
            if (curveHasShape(set->strandPoints(s), set->strandPointCount(s))) return false;
            ++seen;
        }
    }
    return seen > 0;
}

// Clump's picked centers following linked curves (version 4): each picked center's axis the curve of the
// centers input (guides, or the core strands of strands: what input takes) rooted nearest its spot
// on the rest scalp, moved there (`offsets`: from that curve's root to the spot where the scalp is
// now), so where the clumps are is the Clump's choice and their shape the centers'. `strands`: each
// center's strand of `in`, `at` its spot (on the rest scalp); a note when the input has no curve.
void takeAxesFromCenters(const EvalContext& ctx, const StrandSet& in, const Value& centers, const std::vector<std::size_t>& strands,
                         const std::vector<Vec3f>& at, std::vector<ClumpCenter>& given, std::vector<Vec3f>& offsets) {
    struct Curve {
        Vec3f rest;
        const Vec3f* points;
        std::size_t count;
    };
    std::vector<Curve> curves;
    const CageBinding binding(scalpOf(ctx));
    if (const GuidesPtr guides = valueAs<GuidesPtr>(centers)) {
        for (const Guide& g : guides->guides()) {
            if (curveHasShape(g.points.data(), g.points.size())) {
                curves.push_back({binding.stablePosition(g.root, g.points[0]), g.points.data(), g.points.size()});
            }
        }
    } else if (const StrandsPtr set = valueAs<StrandsPtr>(centers)) {
        for (const std::size_t s : coreStrands(*set)) {
            if (!curveHasShape(set->strandPoints(s), set->strandPointCount(s))) continue;
            curves.push_back({binding.stablePosition(set->roots()[s], set->strandPoints(s)[0]), set->strandPoints(s), set->strandPointCount(s)});
        }
    }
    if (curves.empty()) {
        ctx.note("the centers are points: they shape no clump, each follows the hair");
        return;
    }
    std::vector<Vec3f> roots(curves.size());
    for (std::size_t c = 0; c < curves.size(); ++c) roots[c] = curves[c].rest;
    const PointIndex index(std::move(roots));
    offsets.resize(given.size());
    parallelFor(0, std::min(given.size(), strands.size()), [&](std::size_t k) {
        const std::size_t s = strands[k];
        if (in.strandPointCount(s) == 0) return;
        const Vec3f rootNow = in.strandPoints(s)[0];
        const Vec3f spotNow = rootNow + offsets[k];
        const Vec3f spotRest = k < at.size() ? at[k] : binding.stablePosition(in.roots()[s], rootNow);
        const std::size_t j = index.nearest(spotRest);
        if (j == SIZE_MAX) return;
        given[k].points = curves[j].points;
        given[k].count = curves[j].count;
        offsets[k] = spotNow - curves[j].points[0];
    }, 256);
}

// The region number followTubes gives a strand in tube n (kTubeRegionBase + n): apart from any
// region an Interpolate's regionMap numbers (small whole numbers), and whole in a float (tube
// numbers are below kGroupNumbers).
constexpr float kTubeRegionBase = static_cast<float>(std::int64_t{1} << 23);

// Each center's number for the clump channel (clumpId): from its ID (stableGroupNumbers), so an
// edit (or a center picked anew) in one place renumbers no clump elsewhere.
std::vector<float> clumpNumbers(const std::vector<const ClumpCenter*>& centers) {
    std::vector<std::uint64_t> ids(centers.size());
    for (std::size_t c = 0; c < centers.size(); ++c) ids[c] = centers[c]->id;
    return stableGroupNumbers(ids);
}

// Pulls each strand toward the nearest clump center (by root), more strongly
// toward the tip as the profile ramp says, onto the clump's axis at the same
// arc length from the root. Chain Clumps (with different sizes, or guide levels
// as centers) for multi-level clumping. Version 4 asks two things:
// - clumpBy, where the clumps are: count or size picks them on the scalp where its strands grow
//   (about `count`, or `size` apart, near the strands `centerWeight` lets through;
//   planClumpCenters, placeClumpCenters), so a Clump alone clumps, as many clumps as asked
//   (version 1, saved before: the centers are strands of the preview core themselves, at most a few
//   thousand); centers takes one at each curve of the centers input, guides or strands (guide
//   levels, a Scatter and Interpolate, ToGuides); with nothing linked the strands pass as they came.
// - within, a channel: each strand clumps only toward the centers inside its own group of it (an
//   earlier Clump's clumps, a Braid's sections: withinGroups), and picking, each group picks its
//   own (addGroupCenters, at least one).
// The shape each clump follows is the data's: the centers input's curve (taken: the curve itself,
// groomed clump curves, a Noise on them, Yeti's clump input; picked: the one rooted nearest each
// spot, moved there, takeAxesFromCenters), else, nothing linked or centers that are points
// (centersAreSpots: they place, XGen's clump guides), the hair: the core strand rooted nearest the
// spot, moved there (clumpAxisOffsets), or the one a taken center gathers nearest its root. It
// never clumps across a part, a region or out of a tube. Clumps saved before version 4 keep
// centersFrom (pick, inputPoints: the centers' roots and the hair, inputCurves: the curves,
// upstreamClump and upstreamClumpCurves: within upstreamChannel; clumpChoices), respectParts,
// regionChannel and followTubes. keepLength (on) keeps each strand's length; off, pastTip says how a
// strand lies along its axis: fit, by its share of its length (tip to tip, Yeti's and XGen's way: the strand takes the axis's length as
// much as it clumps), or extend, by its length from the root and on past a shorter axis's tip (the
// strand keeps its own length). Past the tip (keepLength or extend) it goes on as the axis turned
// toward its tip, bending and twisting on (version 5; before, straight on along its last segment). With `volumize` the strands gather into a round lock that thick
// (volumizeProfile along it) instead of onto the center (dreads, wet strings). With `flatness` each clump is squashed across into a ribbon
// (wet hair). What primitive nodes do is theirs: a Twist after it spirals the
// clumps (ropes, locs), a Noise on guides as its centers waves each clump as one, a
// RestoreLength after it keeps the strands' lengths, a strength that varies per
// strand (an expression of rand) lets some strands escape their clump. A negative strength
// pushes the strands within `repelRadius` of their center away from it instead (repelled):
// fur parting around whiskers, horns or eyes, the guides of those as the centers. With regions (the
// `regionChannel` an Interpolate's regionMap writes) a strand clumps only toward a center of its own
// region, as it never clumps across a part. With followTubes (the default) and strands filling tube
// guides (an Interpolate's fillTubes writes tubeId, tubeU and tubeV), a Clump picking its own
// centers picks each tube's among its strands (addGroupCenters) and a strand in a tube clumps only
// toward its tube's centers, as toward its region's, so clumps keep inside the tube and flatten,
// twist and taper with it; strands in no tube clump as ever among the centers off the tubes.
class ClumpOp : public Operator {
public:
    // The rest scalp places roots for the nearest-center search; parts limit it.
    std::vector<std::string> externalInputs() const override { return {"scalp", "parts"}; }
    std::string typeName() const override { return op::kClump; }
    // 2: centers it picks lie on the scalp, as many as the count asks (CenterPlan::onSpots); nodes
    // saved before keep 1, their centers among the strands' preview core (at most a few thousand).
    // 3: keepLength on by default (nodes saved before keep each strand pulled point by point), and
    // its profiles by arc length, each point's share of its strand's length (before: by point index).
    // 4: clumpBy centers and within for centersFrom (retired, with upstreamChannel, respectParts,
    // regionChannel and followTubes, kept as they were); picking with centers
    // connected, each axis the curve rooted nearest (before: the centers input was ignored); centers
    // that are points follow the hair; within picks each group's clumps in it (before: picked over
    // the whole scalp, a group without one left unclumped).
    // 5: a strand longer than its center (keepLength, pastTip extend) goes on past the center's tip
    // along its bend and twist, coils coiling on and waves keeping their phase (look.slang
    // tipWalkTo; before: straight on along its last segment, issue #170), as much of it as
    // tipContinuity says (mappable; saved before version 5: 0, the reading gated on the version).
    // 6: soft borders, a strand's pull fading from its clump's core to the border with the next
    // clump (borderSoftness, mappable; 0, and before version 6: the whole pull up to the border),
    // within an earlier Clump's groups at that Clump's borders too (its clumpChannel's Edge
    // channel, which it writes); and tipContinuity 0.5 by default (saved at version 5: 1).
    int version() const override { return 6; }
    std::string category() const override { return "look"; }
    // clumpChannel, and from version 6 its Edge beside it (named by the same param; never an
    // overwrite warning of its own: the clumpChannel's says it).
    std::vector<ChannelWrite> channelWrites() const override {
        std::vector<ChannelWrite> out = Operator::channelWrites();
        if (nodeVersion() >= 6) {
            for (std::size_t k = 0, n = out.size(); k < n; ++k)
                if (out[k].param == "clumpChannel") out.push_back({out[k].name + "Edge", "clumpChannel", true});
        }
        return out;
    }
    std::vector<PortSpec> inputs() const override {
        return {{"strands", PortType::Strands}, {"centers", PortType::Curves, true}};  // guides or strands
    }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"strength", 0.7, "Overall pull toward the clump center, 0-1 (mappable, per point). Parting hair "
                                       "around centers is the Repel node's (a Clump saved with a negative strength still "
                                       "pushes the strands within repelRadius away from its centers)"}
                .soft(0, 1),
            {"profile", Ramp{{0.0f, 0.0f}, {0.4f, 0.5f}, {1.0f, 1.0f}}, "Pull along the length, root to tip"},
            // Retired in 4 (clumpBy centers, within): Clumps saved before keep it, shown with its
            // choices of then.
            ParamSpec{"centersFrom", std::string("pick"),
                      "Where the clumps' centers come from: pick: it picks them on the scalp where strands grow "
                      "(clumpBy: as many as it asks), each axis the shape of the hair grown nearest, moved there, and "
                      "a centers input is ignored; inputPoints: the centers input (guides or "
                      "strands: a Scatter, guides, single points) only says where the clumps are (their roots), each "
                      "axis the strand it gathers nearest its center's root (the hair as grown there); inputCurves: each "
                      "axis is the center curve itself (groomed clump curves, a Noise on the centers waving each clump "
                      "as one); upstreamClump: smaller clumps inside an earlier Clump's: it picks its own "
                      "centers as pick does, and each strand gathers only toward the centers inside its own upstream "
                      "clump (upstreamChannel, the clump number that Clump writes), so the big clumps keep their shape "
                      "and split into smaller ones, a big clump with no center of its own left as it is; after a "
                      "Braid, its sections (upstreamChannel braidSection): clumps along each section of each braid, "
                      "never across braids; upstreamClumpCurves: the centers input's curves as inputCurves takes them, "
                      "each strand gathering only toward the curves inside its own upstream clump (a curve belongs to "
                      "the upstream clump of the strand rooted nearest it), so groomed curves shape the clumps within "
                      "each big clump or braid section and never pull across them. Connecting centers in the Graph "
                      "Editor sets inputPoints (a Guides node: inputCurves; a Clump: upstreamClump; to an "
                      "upstreamClump one: upstreamClumpCurves); wiring it after a Clump or a Braid sets upstreamClump",
                      "", {"pick", "inputPoints", "inputCurves", "upstreamClump", "upstreamClumpCurves"}}
                .retiredIn(4),
            ParamSpec{"upstreamChannel", std::string("clumpId"),
                      "centersFrom upstreamClump: the per-strand channel numbering the upstream Clump's clumps (its "
                      "clumpChannel; any Clump before this one in the chain, or the one linked to centers), or a "
                      "Braid's braidSection (each section of each braid: read with its braidId, as sections are "
                      "numbered within their braid; braidId alone: clumps across a whole braid). Give this Clump's own "
                      "clumpChannel another name (subClumpId) to keep both"}
                .readsChannel(true)
                .when("centersFrom", {"upstreamClump", "upstreamClumpCurves"})
                .retiredIn(4),
            ParamSpec{"clumpBy", std::string("count"),
                      "How many clumps and where: count: about `count` of them, picked on the scalp where strands grow "
                      "(re-fitted to the scalp's area: an edit that changes it by more than 1% moves every clump); "
                      "size: clumps about `size` apart, as many as the scalp holds (a whole body gets more than a head, "
                      "of the same size; an edit of the scalp changes the clumps only near it); centers: one clump at "
                      "each curve of the centers input (guides, a Scatter and Interpolate; nothing connected: none). "
                      "Curves connected to centers shape the clumps: each follows the curve rooted nearest it (with "
                      "count or size, moved to the clump); centers that are points (single points, a Scatter of length "
                      "0) only place them, and each clump follows the hair grown there. Nothing connected: the hair. "
                      "Connecting guides or curves to centers in the Graph Editor sets centers",
                      "", {"count", "size", "centers"}}
                .when("centersFrom", {"pick", "upstreamClump"}),
            ParamSpec{"within", std::string(),
                      "Clumps only inside the groups this channel numbers (empty: anywhere): an earlier Clump's "
                      "clumpChannel (clumpId: smaller clumps inside its clumps, which keep their shape), a Braid's "
                      "braidSection (clumps along each section of each braid, read with its braidId; braidId: across "
                      "a whole braid). Picking, each group gets clumps of its own, at least one, the count shared "
                      "out by area. Wiring a Clump after a Clump or a Braid sets it. Give this Clump's own "
                      "clumpChannel another name (subClumpId) to keep both"}
                .readsChannel(true)
                .addedIn(4),
            notAnimatable({"count", std::int64_t{300}, "About how many clumps (clumpBy count); 0: none (the strands as they "
                                                       "came)"})
                .atLeast(0)
                .soft(0, 1000)
                .when("clumpBy", {"count"}),
            notAnimatable({"size", 1.0, "Clump size (clumpBy size): about how far apart the centers are, so the count "
                                        "follows the scalp's area; 0: none", "length"})
                .atLeast(0)
                .soft(0, 5)
                .when("clumpBy", {"size"}),
            notAnimatable({"randomness", kCenterRandomness,
                           "How random the centers it picks are: 0 evenly spread (blue noise, every one about the average "
                           "spacing from its neighbors), 1 at random (some side by side); in between each center moves "
                           "smoothly from its even spot toward its random one (the same clumps, their borders shifting), "
                           "past 1 on beyond it, up to 2. As Scatter's", "fraction"})
                .range(0, kMaxCenterRandomness)
                .soft(0, 1)
                .when("clumpBy", {"count", "size"}),
            ParamSpec{"centerWeight", 1.0, "Chance each strand can be a center it picks, 0-1 (mappable: e.g. an Expression "
                                           "favoring long strands, or guideInfluence)", "fraction"}
                .soft(0, 1)
                .when("clumpBy", {"count", "size"})
                .adv(),
            ParamSpec{"keepLength", true, "Keep each hair's length: each segment rebuilt from the root with the length it came with, "
                                          "along the way the clump pulls it, so a strand gathers into its lock without stretching "
                                          "or shrinking and uneven ends stay uneven; a strand longer than its axis goes on past "
                                          "the axis's tip as it bends and twists there. Off: the points pulled alone, each strand "
                                          "taking the length of the way to its center (Yeti's and XGen's clumping: tighter, "
                                          "pointier tips), as pastTip says"}
                .formerDefault(3, false),
            ParamSpec{"pastTip", std::string("fit"),
                      "With keepLength off, how a strand lies along its clump's axis. fit: tip to tip, each point at the "
                      "same share of the axis's length as of its own, so the strand takes the axis's length as much as it "
                      "clumps; extend: each point as far along the axis as along the strand, and past a shorter axis's tip "
                      "on as the axis turned toward its tip (a coil coiling on, a wave keeping its waves), so the strand "
                      "keeps its own length; nearest: each point toward the "
                      "axis's nearest point, walking along the axis with the strand, so strands winding with their axis "
                      "(a rope's plies, coils) stay with the same stretch of it however long each is. After a Braid "
                      "(within braidSection) fit takes each point toward its center's point at the same spot along the "
                      "braid, so the clumps gather across each section and keep inside its tube",
                      "", {"fit", "extend", "nearest"}}
                .when("keepLength", {"false"})
                .adv(),
            ParamSpec{"tipContinuity", 0.5, "How much of its clump axis's bend and twist a strand longer than the axis "
                                            "carries on past the axis's tip (keepLength, or pastTip extend): 1 all of it, "
                                            "coils coiling on and waves keeping their phase; 0 none, straight on along the "
                                            "axis's last way (as Clumps before version 5); between, that share of its "
                                            "turning (mappable: paint where tips curl on and where they run straight)",
                      "fraction"}
                .range(0, 1)
                .addedIn(5)
                .formerDefault(6, 1.0),
            // Never shown (retired from version 1 on): the real hair's width in scene units, kept so
            // fitting a groom to a scalp scales it with the groom (a width unit).
            ParamSpec{"borderSoftness", 0.0,
                      "How softly neighbouring clumps meet, 0-1: a strand's pull fades from its clump's core to the "
                      "border with the next clump, so the strands there stay loose between the clumps instead of "
                      "splitting along a hard line; the share of the way in from the border it fades over (0.3: the "
                      "outer 30%, the core pulled whole); 0 the whole pull up to the border (as Clumps before version "
                      "6), 1 only a clump's middle pulled whole. A Clump clumping within an earlier one's clumps (within "
                      "its clumpChannel) loosens at that Clump's borders too (mappable: paint where clumps split sharply "
                      "and where they melt together)",
                      "fraction"}
                .range(0, 1)
                .addedIn(6),
            ParamSpec{"hairWidth", 0.007, "The hair width packing takes where the strands carry none (no Width before the "
                                          "Clump), scene units: 70 microns at a head's scale", "width"}
                .atLeast(0)
                .soft(0, 0.05)
                .adv()
                .retiredIn(1),
            ParamSpec{"packing", 1.0, "How tight a lock can get, 0-1: at 1 no tighter than its hairs pack (its strands, at "
                                      "full density and of the widths they carry, 70 microns at a head's scale without a Width before it, filling "
                                      "60% of the lock's cross-section), so strength 1 gathers a lock as thick as its hair, "
                                      "never a line; 0: every strand onto the axis at strength 1", "fraction"}
                .range(0, 1)
                .formerDefault(3, 0.0),
            ParamSpec{"clumpChannel", std::string("clumpId"),
                      "Per-strand channel receiving the clump's number, from its center's ID (the same while that center "
                      "is; empty: none). Chained Clumps each want their own (lockId, then clumpId), for a Twist, Cards or "
                      "HairColor's clumpShare to follow the one it names"}
                .writesChannel(),
            ParamSpec{"distChannel", std::string(),
                      "Per-strand channel receiving how far across its clump the strand is rooted: 0 at its center, 1 "
                      "halfway to the next center and past it (along the scalp, by root). Name it (clumpDist) and a Length's keep of "
                      "1 - $clumpDist^2 trims each clump to a rounded tip, 1 - $clumpDist to a point: fur shaped into "
                      "feathers or tufts (empty: none)"}
                .writesChannel(),
            ParamSpec{"sideChannel", std::string(),
                      "Per-strand channel receiving which side of its clump the strand is rooted on, -1 to 1, 0 down its "
                      "middle, scaled as distChannel: with guides as centers, left and right of the way its guide points; "
                      "otherwise across the scalp's U at the center (lopsided feathers, a notch with abs(clumpSide); name "
                      "it clumpSide, say; empty: none)"}
                .writesChannel(),
            notAnimatable({"seed", std::int64_t{0}, "Random seed for the centers it picks and the per-clump variation"}).adv(),
            // Retired in 4, with regionChannel and followTubes: a Clump never clumps across a part, a
            // region or out of a tube (Clumps saved before keep their settings).
            ParamSpec{"respectParts", true, "Never clump toward a center on the other side of a part"}.adv().retiredIn(4),
            ParamSpec{"regionChannel", std::string("region"),
                      "Channel numbering each strand's region (an Interpolate's regionMap writes region): strands clump "
                      "only toward centers of their own region (a center's region is its strand's, its own value of the "
                      "channel, or else the nearest strand's), and a region without a center stays unclumped; empty, or "
                      "a channel the strands lack: across regions"}
                .readsChannel(true)
                .retiredIn(4),
            ParamSpec{"followTubes", true,
                      "Strands filling tube guides (an Interpolate's fillTubes: tubeId, tubeU and tubeV) clump inside "
                      "their own tube: each tube's centers are picked among its strands (as far apart as clumpBy says "
                      "for the whole scalp) and a strand gathers toward its tube's nearest, so the clumps flatten, "
                      "twist and taper with the tube; with centers given (curves, points) each belongs to the tube it is "
                      "rooted in and a strand gathers toward its own tube's; strands in no tube clump as ever. Off: by "
                      "root across tubes. "
                      "Strands without those channels clump as ever either way"}
                .when("centersFrom", {"pick", "upstreamClump"})
                .adv()
                .retiredIn(4),
            ParamSpec{"repelRadius", 0.5, "With a negative strength: how far from its center a strand is pushed out to at "
                                          "least (the part's half width): those within twice it move out, the nearest "
                                          "to it, keeping their order; those farther away stay as they are (mappable: "
                                          "each strand's own; Clumps saved before version 3: new ones part hair with "
                                          "the Repel node, which sets it)", "length"}
                .atLeast(0)
                .soft(0, 2)
                .adv()
                .retiredIn(3),
            ParamSpec{"flatness", 0.0, "Squashes each clump across into a ribbon, 0-1, as much as it clumps there (wet hair; "
                                       "mappable: read at each strand, so a clump flattens by its strands' own)",
                      "fraction"}
                .range(0, 1),
            ParamSpec{"flatAlong", std::string("surface"),
             "Which way a flat clump lies: surface: flat along the scalp; random: turned at random per clump; direction: "
             "its width along flatDirection", "", {"surface", "random", "direction"}}.adv(),
            ParamSpec{"flatDirection", Vec3f{1.0f, 0.0f, 0.0f}, "Flatten direction: the way a ribbon's width runs (world space)"}
                .world()
                .when("flatAlong", {"direction"}).adv(),
            // XGen's and Yeti's clump controls, each per clump (by its center's ID), 0: none.
            ParamSpec{"volumize", 0.0, "Each clump's volume: its strands gather into a round lock this thick round its "
                                       "center, each keeping its place round it so none cross (dreads, wet strings, "
                                       "stylized locks; a Twist after it turns them into ropes); 0: onto the center "
                                       "(mappable: per strand)", "length"}
                .atLeast(0)
                .soft(0, 1)
                .in("Shape"),
            ParamSpec{"volumizeProfile", Ramp::constant(1.0f),
                      "The volume along the length, root to tip, times volumize: a lock fuller at the root tapering to "
                      "its tip, or swelling midway"}
                .in("Shape"),
            ParamSpec{"strengthRandom", 0.0, "Each clump's strength scaled down by up to this share, at random per clump "
                                             "(mappable: the clump's draw times each strand's own share)",
                      "fraction"}
                .range(0, 1)
                .in("Random").adv(),
            ParamSpec{"borderSoftnessRandom", 0.0,
                      "Each clump's borderSoftness scaled down by up to this share, at random per clump, so some clumps "
                      "keep crisp edges and others loosen (mappable: the clump's draw times each strand's own share)",
                      "fraction"}
                .range(0, 1)
                .addedIn(6)
                .in("Random")
                .adv(),
            ParamSpec{"volumizeRandom", 0.0, "Each clump's volume up to this share bigger or smaller, at random per clump "
                                             "(mappable: the clump's draw times each strand's own share)",
                      "fraction"}
                .range(0, 1)
                .in("Random")
                .adv(),
            ParamSpec{"copyAmount", 0.0, "Each clump takes on this share of its neighbouring clumps' shape (their center "
                                         "curves, from their roots), so clumps share one flow", "fraction"}
                .range(0, 1)
                .in("Shape").adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        Value out;
        run(ctx, inputs, nullptr, &out, nullptr);
        return out;
    }
    // A dab moves some strands, and with them some centers (guides made from strands): the strands
    // that moved and the members of the centers that moved are clumped again; the rest keep the
    // last result's points. The nearest center is by root, so it stays while no center's root moves.
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        return run(ctx, inputs, &incremental, out, changed);
    }

    // The center choice the same node made in another copy of the graph (Operator::adoptKeptWork).
    void adoptKeptWork(const Operator& previous) override {
        const auto* from = dynamic_cast<const ClumpOp*>(&previous);
        if (!from || from == this) return;
        Made made;
        {
            const std::lock_guard<std::mutex> lock(from->madeMutex_);
            made = from->made_;
        }
        {
            const std::lock_guard<std::mutex> lock(madeMutex_);
            if (!made_.assigned) made_ = std::move(made);
        }
        std::vector<std::pair<std::uint64_t, std::shared_ptr<const Pick>>> picks;
        {
            const std::lock_guard<std::mutex> lock(from->pickMutex_);
            picks = from->pickMemo_;
        }
        const std::lock_guard<std::mutex> lock(pickMutex_);
        if (pickMemo_.empty()) pickMemo_ = std::move(picks);
    }

    // What the last result was made from, when it is `output` (operator_state.h).
    bool state(const StrandsPtr& output, ClumpState* state) const {
        const std::lock_guard<std::mutex> lock(madeMutex_);
        if (!output || !sameOrShown(made_.output.lock(), output) || !made_.assigned || !made_.curves) return false;
        state->samples = made_.samples;
        state->curves = *made_.curves;
        state->centerNormals = *made_.centerNormals;
        state->assigned = made_.assigned;
        state->borders = made_.borders;
        state->centerGuides = made_.centerGuides;
        state->chosen = made_.chosen;
        state->axes = made_.axes;
        state->centerIds = made_.ids;
        state->centerRoots = made_.roots;
        state->picked = made_.picked;
        state->offsets = made_.offsets;
        state->lockRadius = made_.lockRadius;
        return true;
    }
    // Masked: its state answers for the mixed result the graph keeps (Operator::resultMixed).
    void resultMixed(const StrandsPtr& made, const StrandsPtr& mixed) const override {
        const std::lock_guard<std::mutex> lock(madeMutex_);
        if (made && made_.output.lock() == made) made_.output = mixed;
    }

private:
    static constexpr std::uint32_t kNoCenter = kNoClumpCenter;
    // What the last result was made from (evaluateIncremental): the result (by identity), the
    // centers' search roots and curves, and each strand's center (kNoCenter: not clumped).
    struct Made {
        std::weak_ptr<const StrandSet> output;
        std::vector<Vec3f> roots;
        std::shared_ptr<const PointIndex> index;  // over `roots`
        std::size_t samples = kClumpCenterSamples;  // points a center's curve (ClumpState::samples)
        std::shared_ptr<const std::vector<Vec3f>> curves, centerNormals;  // (shared with the run's ClumpInputs)
        std::shared_ptr<const std::vector<std::uint32_t>> assigned;
        // Soft borders (ClumpInputs::borders; null: none), and each strand's edge (how far in from its
        // clump's border, its own alone) with what it was found from besides the assignment's
        // queries and parts (edgesKey: 0, found again each run).
        std::shared_ptr<const std::vector<std::uint32_t>> borders;
        std::shared_ptr<const std::vector<float>> edges;
        std::uint64_t edgesKey = 0;
        // What the assignment was searched from besides the centers' roots: each strand's query
        // (its root on the rest scalp, else its first point; NaN without points) and the parts'
        // sides (0: none). A full run with the same reuses it (a tweak of anything but these).
        std::shared_ptr<const std::vector<Vec3f>> queries;
        std::uint64_t partsKey = 0;
        std::vector<std::size_t> centerGuides;  // per center: its guide's index in the centers input
        std::vector<std::size_t> chosen;        // centers of its own: the strand each guide is (ClumpState)
        std::vector<std::uint32_t> axes;        // centers taken as points: each center's axis strand (ClumpState)
        std::vector<StrandId> ids;              // per center: its ID (ClumpState::centerIds)
        std::shared_ptr<const std::vector<float>> numbers;  // per center: its number (clumpNumbers; none without a channel)
        std::vector<std::size_t> picked;        // centers of its own: the strand each guide is (ClumpState)
        std::vector<Vec3f> offsets;             // centers on the scalp: per guide, its axis's offset (ClumpState)
        std::vector<float> lockRadius;          // per center: how thin its hair packs (ClumpState)
        // Regions (regionChannel): the strands' regions' hash (0: none), each center's region, and
        // whether some center's is its nearest strand's.
        std::uint64_t regionHash = 0;
        std::vector<float> centerRegions;
        bool regionsFromStrands = false;
        // Per center: the way across it its strands' sideChannel was measured by (a dab turning a
        // guide places all its strands again).
        std::vector<Vec3f> across;
        // within (version 4, picking): the groups' hash (hashChannel; 0: none) its centers were picked by.
        std::uint64_t groupsHash = 0;
    };
    // A plan of its own centers (planClumpCenters: the even centers and their ways to their random
    // spots). Kept by pickKey, so a run that reads the same picks nothing again (three passes over
    // every strand and the darts, for a strength or randomness tweak).
    using Pick = CenterPlan;
    static constexpr std::size_t kPickMemo = 2;  // picks kept (a preview and a render, say)

    // Everything a plan of its own centers depends on: the scalp's rest surface (and whether there
    // is one; a deforming scalp keeps it), the strands' IDs, roots, point counts and first points
    // (all planClumpCenters reads of them: a stroke moves no root), the sizing (not its randomness:
    // only where the centers are moved to) and the seed. The strands' part is hashed in chunks side
    // by side, the chunks' hashes combined in order: the same whatever the thread count.
    static std::uint64_t pickKey(const StrandSet& in, const ScalpMesh* scalp, const ClumpSizing& sizing, float weight,
                                 std::uint64_t seed) {
        constexpr std::size_t kChunk = 4096;
        const std::size_t count = in.strandCount();
        std::vector<std::uint64_t> parts((count + kChunk - 1) / kChunk);
        parallelFor(0, parts.size(), [&](std::size_t c) {
            std::uint64_t h = hash64(c);
            const std::size_t end = std::min(count, (c + 1) * kChunk);
            for (std::size_t s = c * kChunk; s < end; ++s) {
                const StrandRoot& r = in.roots()[s];
                h = hashCombine(h, in.ids()[s]);
                h = hashCombine(h, static_cast<std::uint32_t>(r.face));
                h = hashFloat(hashFloat(h, r.u), r.v);
                const std::size_t n = in.strandPointCount(s);
                h = hashCombine(h, n);
                if (n == 0) continue;
                const Vec3f& p = in.strandPoints(s)[0];
                h = hashFloat(hashFloat(hashFloat(h, p.x), p.y), p.z);
            }
            parts[c] = h;
        }, 1);
        std::uint64_t key = hashCombine(hash64(0xC1A7Cu), scalp ? scalp->restSurfaceHash() : 0);
        key = hashCombine(key, scalp ? 1u : 0u);
        key = hashFloat(hashCombine(key, sizing.count), sizing.size);
        key = hashFloat(key, weight);
        key = hashCombine(hashCombine(key, seed), count);
        for (const std::uint64_t h : parts) key = hashCombine(key, h);
        return key;
    }
    std::shared_ptr<const Pick> findPick(std::uint64_t key) const {
        const std::lock_guard<std::mutex> lock(pickMutex_);
        for (const auto& [k, pick] : pickMemo_) {
            if (k == key) return pick;
        }
        return nullptr;
    }
    void keepPick(std::uint64_t key, std::shared_ptr<const Pick> pick) const {
        const std::lock_guard<std::mutex> lock(pickMutex_);
        pickMemo_.insert(pickMemo_.begin(), {key, std::move(pick)});
        if (pickMemo_.size() > kPickMemo) pickMemo_.resize(kPickMemo);
    }

    // In full, or (with `incremental`) only the strands that moved and the members of the centers
    // that moved, into the last result's copy; false when that cannot be done.
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        const StrandsPtr in = requireStrands(inputs, 0, op::kClump);
        ProfilePhases phase("clump.centers");
        const ClumpChoices choices = clumpChoices(params());
        if (!choices.known) {
            throw GraphError("Clump: unknown centersFrom '" + params().getString("centersFrom") +
                             "' (pick, inputPoints, inputCurves, upstreamClump or upstreamClumpCurves)");
        }
        // pick: centers of its own; input: the centers input's.
        const bool own = choices.pick;
        const bool linked = inputs.at(1).index() != 0;
        // within: each strand clumps only toward the centers inside its own group of that channel
        // (an earlier Clump's clumps, a Braid's sections: below, by regions); picking, from version
        // 4, each group picks its own (addGroupCenters).
        const std::string within = choices.within;
        const bool upstream = !within.empty();
        // Each axis: the centers input's curve (taken: the curve itself; picked, from version 4 with
        // centers connected: the curve rooted nearest each center, moved there); the hair, with
        // nothing connected, centers that are points (version 4: centersAreSpots) or centersFrom
        // inputPoints (taken: the core strand it gathers nearest the center's root; picked: the
        // strand rooted nearest its spot, moved there).
        const bool axesFromCenters = choices.axesFromCenters && !(nodeVersion() >= 4 && linked && centersAreSpots(inputs.at(1)));
        const bool fromStrands = !own && !axesFromCenters;
        // Clumps along a Braid's sections (within braidSection, its centers its own
        // strands, pastTip fit): a braided strand's points lie where its index share says along the
        // braid (Braider::braidAlong: the same station for the same share, whatever its length), so
        // each point gathers toward its center's point at the same share of its points (look.slang
        // ClumpCS byPoint), the centers' curves resampled evenly over their points and never moved
        // off them: a strand moves only across its section there, never along the braid or out of
        // the section's tube.
        const bool pickedAxes = own && linked && axesFromCenters && nodeVersion() >= 4 && within != "braidSection";
        const bool alongBraid = own && !pickedAxes && within == "braidSection" && params().getString("pastTip") == "fit" &&
                                in->strandChannel("braidSection") && in->strandChannel("braidId");
        if (alongBraid && incremental) return false;  // (keepTubeThickness: a section at a time, in full)
        const std::string regionName = params().getString("regionChannel");
        // The centers, in order (each guide; each core strand of strands; its own picks), and what
        // holds their points.
        std::vector<ClumpCenter> given;
        GuidesPtr centerGuideSet;
        StrandsPtr centerStrands;
        std::vector<std::size_t> centerIndices;  // (strands as centers) each center's strand
        // Centers on the scalp (CenterPlan::onSpots): per center its axis's offset from its strand
        // (clumpAxisOffsets), its curve that strand's resampled, moved by it.
        std::vector<Vec3f> axisOffsets;
        auto guideCenters = [&](const GuidesPtr& guides) {
            centerGuideSet = guides;
            given.resize(guides->guides().size());
            for (std::size_t k = 0; k < given.size(); ++k) {
                const Guide& g = guides->guides()[k];
                ClumpCenter& c = given[k];
                c.id = g.id;
                c.root = g.root;
                c.points = g.points.data();
                c.count = g.points.size();
                auto read = [&](const std::string& name, float* to) {
                    const auto it = g.attributes.find(name);
                    if (it != g.attributes.end()) *to = it->second;
                };
                if (!regionName.empty()) read(regionName, &c.region);
                read(kFeatherChannel, &c.feather);
                read(kSideChannel, &c.side);
                float parent = -1.0f, place = -1.0f;  // (ToGuides of strands grown along strands)
                read(kParentIdChannel, &parent);
                read(kParentUChannel, &place);
                if (parent >= 0.0f) {
                    c.feather = parent;
                    c.side = static_cast<float>(place < 0.0f ? kParentItself : kAlongParent);
                }
            }
        };
        // Strands of `strands` as centers, by index (with these IDs, else their own).
        auto strandCenters = [&](const StrandsPtr& strands, const std::vector<std::size_t>& which, const std::vector<StrandId>* ids) {
            centerStrands = strands;
            centerIndices = which;
            const std::vector<float>* region = regionName.empty() ? nullptr : strands->strandChannel(regionName);
            const std::vector<float>* feather = strands->strandChannel(kFeatherChannel);
            const std::vector<float>* side = strands->strandChannel(kSideChannel);
            const VaneKeys vaneOf(*strands);
            given.resize(which.size());
            parallelFor(0, which.size(), [&](std::size_t k) {
                const std::size_t s = which[k];
                ClumpCenter& c = given[k];
                c.id = ids ? (*ids)[k] : strands->ids()[s];
                c.root = strands->roots()[s];
                c.points = strands->strandPoints(s);
                c.count = strands->strandPointCount(s);
                if (region) c.region = (*region)[s];
                if (feather) c.feather = (*feather)[s];
                if (side) c.side = (*side)[s];
                if (vaneOf.grown(s)) {
                    const VaneKey key = vaneOf.of(s);
                    c.feather = static_cast<float>(key.first);
                    c.side = static_cast<float>(key.second);
                }
            }, 1024);
        };
        if (own && linked && !upstream && nodeVersion() < 4) {
            ctx.note("centers are connected but this Clump, saved before version 4, picks its own and leaves them: "
                     "upgrade it to shape its clumps by them, or set centersFrom to inputCurves");
        } else if (!own) {
            if (const GuidesPtr guides = valueAs<GuidesPtr>(inputs.at(1))) guideCenters(guides);
            // Strands as centers: their preview core (preview_core.h), the same at every preview density.
            if (const StrandsPtr strands = valueAs<StrandsPtr>(inputs.at(1))) strandCenters(strands, coreStrands(*strands), nullptr);
            if (!linked) {
                ctx.note(nodeVersion() >= 4 ? "no clumps: connect centers (guides or strands) or set clumpBy to count or size; the strands pass through"
                                            : "no clumps: connect centers (guides or strands) or set centersFrom to pick; the strands pass through");
            }
        }
        // centersFrom pick: centers of its own, picked among the strands (the ones centerWeight
        // lets through), each the strand `chosen` names (kept when the choice is by roots).
        std::vector<std::size_t> chosen;
        std::vector<std::size_t> picked;  // centers of its own: the strand each is (whether by roots or not)
        std::vector<Vec3f> pickedAt;      // and where each is (its spot on the rest scalp): what strands clump by
        const ClumpSizing sizing = own ? clumpSizing(params()) : ClumpSizing{};
        // followTubes: strands filling tube guides clump inside their own tube (addGroupCenters,
        // their tubes as regions below); not on barbs.
        const std::vector<float>* tubeIds = nullptr;
        // (Centers given as curves or points too: each tube a region of its own, below, so a strand gathers
        // toward the center lying in its own tube, never a neighbour tube's.)
        if (params().getBool("followTubes") && in->strandChannel("tubeU") && in->strandChannel("tubeV") && !hasVanes(*in)) {
            tubeIds = in->strandChannel("tubeId");
            if (tubeIds && (tubeIds->size() != in->strandCount() ||
                            std::none_of(tubeIds->begin(), tubeIds->end(), [](float t) { return t >= 0.0f; }))) {
                tubeIds = nullptr;
            }
            // Each tube's centers picked anew; during a live brush stroke the strands keep their tubes
            // (an Interpolate's fillTubes, EvalContext::liveStroke), so a dab's are the same.
            if (tubeIds && own && incremental && !(ctx.viewport && ctx.liveStroke)) return false;
        }
        // within (version 4): each group picks centers of its own (addGroupCenters), at least one,
        // the whole scalp's spacing apart, so the count is shared out by area and no group is left
        // unclumped; the groups within the regions below (regionChannel, tubes).
        std::vector<float> pickGroups;
        std::uint64_t groupsHash = 0;
        if (own && upstream && nodeVersion() >= 4 && !hasVanes(*in)) {
            const std::vector<float>* base = regionsOf(*in, regionName);
            std::vector<float> withTubes;
            if (tubeIds) {
                withTubes.resize(in->strandCount());
                for (std::size_t s = 0; s < withTubes.size(); ++s) {
                    const float t = (*tubeIds)[s];
                    withTubes[s] = t >= 0.0f ? kTubeRegionBase + t : base ? (*base)[s] : 0.0f;
                }
                base = &withTubes;
            }
            const ProfileScope groupsScope("clump.groups");
            pickGroups = withinGroups(*in, valueAs<StrandsPtr>(inputs.at(1)).get(), within, base);
            // Incrementally, only by the groups the last run picked by: a dab moves no root and renumbers
            // no group, and addGroupCenters reads only the rest roots, IDs, groups and seed, so the
            // same groups pick the same centers (each center's curve compared below).
            if (!pickGroups.empty()) {
                groupsHash = hashChannel(pickGroups);
                if (incremental) {
                    const std::lock_guard<std::mutex> lock(madeMutex_);
                    if (made_.groupsHash != groupsHash) return false;
                }
            }
        }
        if (own && !in->empty() && !sizing.none()) {
            const auto seed = static_cast<std::uint64_t>(params().getInt("seed"));
            const ScalarField weight(params(), "centerWeight", scalpOf(ctx));
            weight.validate(*in);
            if (hasVanes(*in)) {
                if (incremental) return false;
                guideCenters(vaneCenters(*in, sizing, weight, seed));
            } else {
                // The choice kept from the last run that read the same (a tweak of the strength,
                // profile, radius... picks again from nothing new); the centers are the chosen
                // strands as they come now. A weight that varies per strand picks anew.
                const bool keyed = weight.isConstant();
                // Version 2: centers on the scalp (CenterPlan::onSpots); 1 (saved before, a Wet's
                // levels): among the strands, as many as the preview core holds at most.
                const bool spots = nodeVersion() >= 2;
                std::uint64_t key = 0;
                if (keyed) {
                    const ProfileScope keyScope("clump.pickKey");
                    key = hashCombine(pickKey(*in, scalpOf(ctx), sizing, weight.maximum(), seed), spots ? 2u : 1u);
                }
                std::shared_ptr<const Pick> pick = keyed ? findPick(key) : nullptr;
                // A dab moves no root: incrementally, only a kept pick by roots (the same centers,
                // as they come now); anything else picks in full.
                if (incremental && !(pick && pick->byRoots)) return false;
                if (!pick) {
                    pick = std::make_shared<const Pick>(
                        planClumpCenters(*in, scalpOf(ctx), sizing.count, sizing.size, weight, seed, ctx.scale, spots));
                    if (keyed) keepPick(key, pick);
                }
                // Each center moved `randomness` of its way to its random spot, the strand rooted
                // nearest there its axis; it keeps its ID (its even strand's) whichever strand it
                // lands on, and the strands nearest its spot clump to it, so a small change of the
                // randomness moves the borders between clumps only a little.
                std::vector<std::size_t> now = placeClumpCenters(*pick, sizing.randomness, &pickedAt);
                std::vector<StrandId> nowIds = pick->ids;
                std::size_t planned = now.size();  // the plan's (the rest a tube's, followTubes)
                if (!pickGroups.empty()) {
                    const ProfileScope groupScope("clump.groupCenters");
                    addGroupCenters(*in, pickGroups, scalpOf(ctx), pick->spacing, sizing.randomness, weight, seed, ctx.scale, now,
                                    nowIds, pickedAt, true);
                    planned = now.size();  // (each axis moved to its spot, as the plan's)
                } else if (tubeIds) {
                    planned = addGroupCenters(*in, *tubeIds, scalpOf(ctx), pick->spacing, sizing.randomness, weight, seed,
                                              ctx.scale, now, nowIds, pickedAt);
                }
                strandCenters(in, now, &nowIds);
                // Each axis its strand moved from the strand's root to the center's spot (its curve
                // resampled, then moved: as look.slang CentersCS makes it).
                const ProfileScope axesScope("clump.axes");
                if (pick->onSpots && !alongBraid) axisOffsets = clumpAxisOffsets(*in, scalpOf(ctx), now, pickedAt, planned);
                for (ClumpCenter& c : given) c.region = c.feather = c.side = std::numeric_limits<float>::quiet_NaN();  // (a pick's carry none)
                if (pick->byRoots && !tubeIds && pickGroups.empty()) chosen = now;
                picked = now;
                if (pickedAxes) {
                    // (Incrementally too: the curve each center takes is the one rooted nearest its spot
                    // on the rest scalp, the same while no root moves; the centers whose curves the
                    // centers input moved, and their strands, are made again below.)
                    takeAxesFromCenters(ctx, *in, inputs.at(1), now, pickedAt, given, axisOffsets);
                }
            }
        }
        if (given.empty() || in->empty()) {
            if (incremental) return false;
            if (own && sizing.none()) {
                ctx.note("no clumps: set a count or size above 0 (or clumpBy centers with centers connected); the "
                         "strands pass through");
            }
            *result = unclumped(in);
            return true;
        }

        const ScalarField strength(params(), "strength", scalpOf(ctx));
        strength.validate(*in);
        // (Writing the channel `within` reads: left as the Clump before numbered it.)
        const bool keepsUpstream = upstream && params().getString("clumpChannel") == within;
        const std::string channel = keepsUpstream ? std::string() : params().getString("clumpChannel");
        const auto seed = static_cast<std::uint64_t>(params().getInt("seed"));
        // Each clump's axis: the core strand it gathers nearest its center's root (centers taken as
        // points: fromStrands), else the center's own curve (a center of its own is a strand, or the
        // centers input's curve nearest it: pickedAxes).
        if (fromStrands && strength.isConstant() && strength.maximum() < 0.0f) {
            ctx.note("parts the strands around the strands nearest its centers (they are points); curves as "
                     "centers part them around the curves themselves (whiskers, horns)");
        }

        // Nearest center by root, on the rest scalp when it has one (stable while it deforms), on
        // a refined scalp's cage (CageBinding: each strand the same center whatever the subdivision).
        phase.next("clump.centerCurves");
        const ScalpMesh* scalp = scalpOf(ctx);
        const CageBinding binding(scalp);
        std::vector<Vec3f> roots;
        std::vector<Vec3f> starts;  // per center: its first point (what vanes search from)
        // Center c occupies [c * samples, (c + 1) * samples); from the strands, made once the
        // strands are assigned (axisCurves).
        std::vector<Vec3f> curves;
        std::vector<const ClumpCenter*> used;  // the centers, in `roots` order
        std::vector<std::size_t> centerGuides;
        // From the strands, a center gives only its root: a single point will do. (The centers
        // listed first, then each made on its own.)
        for (std::size_t k = 0; k < given.size(); ++k) {
            if (given[k].count >= (fromStrands ? 1u : 2u)) centerGuides.push_back(k);
        }
        // The points a center's curve takes: more where the centers curl (clumpCenterSamples), so
        // the strands follow each turn. From the strands, by their axis strands (axisCurves).
        std::size_t samples = kClumpCenterSamples;
        if (!fromStrands) {
            samples = runCenterSamples(centerGuides.size(), [&](std::size_t c) {
                const ClumpCenter& g = given[centerGuides[c]];
                return std::make_pair(g.points, g.count);
            });
        }
        if (alongBraid) {  // (a sample a point at least: the centers' points themselves)
            for (const std::size_t k : centerGuides) samples = std::max(samples, given[k].count);
            samples = std::min(samples, kClumpCenterSamplesMost);
        }
        // Incrementally, what the last run made (its result checked below), and the centers (strands)
        // the centers input left as they were: their search roots and curves as it made them (when
        // no copyAmount shares the curves out).
        Made made;
        std::vector<Vec3f> spare;  // the curves' array before last (its pages kept: written again, not faulted in)
        if (incremental) {
            const std::lock_guard<std::mutex> lock(madeMutex_);
            made = made_;
            spare = std::move(spareCurves_);
        }
        std::vector<char> centerMoved;
        if (incremental && !own && centerStrands && !fromStrands && !(params().getDouble("copyAmount") > 0.0) &&
            made.centerGuides == centerGuides && made.roots.size() == centerGuides.size() && made.curves &&
            made.samples == samples && made.curves->size() == centerGuides.size() * samples) {
            if (const StrandChanges* moved = someStrandsChanged(*incremental, 1)) {
                centerMoved.assign(centerStrands->strandCount(), 0);
                for (const std::uint32_t c : moved->strands) centerMoved[c] = 1;
            }
        }
        starts.resize(centerGuides.size());
        used.resize(centerGuides.size());
        if (!centerMoved.empty()) {  // (the moved centers' made again below)
            roots = made.roots;
            curves = std::move(spare);
            curves.assign(made.curves->begin(), made.curves->end());
        } else {
            roots.resize(centerGuides.size());
            if (!fromStrands) curves.resize(centerGuides.size() * samples);
        }
        parallelFor(0, centerGuides.size(), [&](std::size_t c) {
            const std::size_t guide = centerGuides[c];
            const ClumpCenter& g = given[guide];
            used[c] = &g;
            if (!centerMoved.empty() && !centerMoved[centerIndices[guide]]) {  // as the last run made it
                starts[c] = curves[c * samples];
                return;
            }
            if (fromStrands) {
                starts[c] = g.points[0];
            } else {
                thread_local std::vector<Vec3f> resampled;
                resampled.resize(samples);
                if (!centerStrands) {
                    clumpGuideCurve(g.points, g.count, resampled.data(), samples);  // (a guide: its smooth curve)
                } else if (alongBraid) {  // evenly over its points (ClumpCS byPoint)
                    for (std::size_t j = 0; j < samples; ++j) {
                        const double x = static_cast<double>(j) * static_cast<double>(g.count - 1) / static_cast<double>(samples - 1);
                        const std::size_t a = std::min(static_cast<std::size_t>(x), g.count - 2);
                        const float f = static_cast<float>(x - static_cast<double>(a));
                        resampled[j] = g.points[a] * (1.0f - f) + g.points[a + 1] * f;
                    }
                } else {
                    resampleByArcLengthInto(g.points, g.count, resampled.data(), samples);
                }
                if (guide < axisOffsets.size()) {
                    for (Vec3f& q : resampled) q = q + axisOffsets[guide];
                }
                starts[c] = resampled.front();
                std::copy(resampled.begin(), resampled.end(), curves.begin() + static_cast<std::ptrdiff_t>(c * samples));
            }
            roots[c] = guide < pickedAt.size() ? pickedAt[guide] : binding.stablePosition(g.root, starts[c]);
        }, 256);
        if (roots.empty()) {
            if (incremental) return false;
            *result = unclumped(in);
            return true;
        }
        if (!fromStrands) shareCenters(roots, curves, samples, nullptr);
        // From the strands: each center's axis strand (kNoCenter: it gathers none; its curve is its
        // first point), resampled as its curve, then shared (copyAmount) among those with one.
        std::vector<std::uint32_t> axes;
        auto axisCurves = [&] {
            samples = runCenterSamples(roots.size(), [&](std::size_t c) {
                if (axes[c] == kNoCenter) return std::make_pair(static_cast<const Vec3f*>(nullptr), std::size_t{0});
                return std::make_pair(in->strandPoints(axes[c]), static_cast<std::size_t>(in->strandPointCount(axes[c])));
            });
            curves.resize(roots.size() * samples);
            parallelFor(0, roots.size(), [&](std::size_t c) {
                Vec3f* curve = curves.data() + c * samples;
                if (axes[c] == kNoCenter) {
                    std::fill(curve, curve + samples, starts[c]);
                    return;
                }
                resampleByArcLengthInto(in->strandPoints(axes[c]), in->strandPointCount(axes[c]), curve, samples);
            }, 64);
            shareCenters(roots, curves, samples, &axes);
        };
        phase.next("clump.regions");
        const ScalarField volumize(params(), "volumize", scalp);
        volumize.validate(*in);
        const FeatherVanes vanes(*in, used, starts);
        // Regions (regionChannel, which Interpolate's regionMap writes): a strand clumps only toward
        // a center of its own region. A center's region: a center of its own, its strand's; else its
        // own value of the channel (centers that are strands carry it); else the region of the
        // strand rooted nearest it. A region without a center leaves its strands unclumped.
        const std::vector<float>* strandRegions = vanes.active() ? nullptr : regionsOf(*in, regionName);
        // followTubes: each tube a region of its own (kTubeRegionBase + its number), the strands in
        // no tube in theirs (the channel's, else one region), so a strand clumps toward its tube's
        // centers and the others toward the centers off the tubes. Centers given (curves, points):
        // each in the tube of the strand rooted nearest it (the region rule above), so a strand
        // gathers toward the center curve of its own tube.
        std::vector<float> tubeRegions;
        const std::vector<float>* channelRegions = strandRegions;  // (the regionChannel's own, before the tubes')
        if (tubeIds) {
            tubeRegions.resize(in->strandCount());
            parallelFor(0, tubeRegions.size(), [&](std::size_t s) {
                const float t = (*tubeIds)[s];
                tubeRegions[s] = t >= 0.0f ? kTubeRegionBase + t : channelRegions ? (*channelRegions)[s] : 0.0f;
            }, 4096);
            strandRegions = &tubeRegions;
        }
        // within: each group (its number in the channel `within` names, on these strands, else on
        // the strands linked as centers when they are these strands as that node left them) a region
        // of its own within the regions above, so a strand clumps only toward the centers inside its
        // own group (an earlier Clump's clump: its shape kept, its axes its own strands).
        std::vector<float> upstreamRegions;
        const bool softBorders = nodeVersion() >= 6 && !vanes.active() && !alongBraid && params().has("borderSoftness");
        // Version 6 writes each strand's edge (clumpChannel's Edge) for a Clump within its clumps.
        const bool writesEdges = nodeVersion() >= 6 && !vanes.active() && !alongBraid && !channel.empty();
        const std::vector<float>* parentEdges = nullptr;  // within: the earlier Clump's
        std::optional<ScalarField> softness;
        if (softBorders) {
            softness.emplace(params(), "borderSoftness", scalp);
            softness->validate(*in);
            if (!(softness->maximum() > 0.0f)) softness.reset();
        }
        if (upstream && !vanes.active()) {
            const StrandsPtr linkedStrands = valueAs<StrandsPtr>(inputs.at(1));
            upstreamRegions = withinGroups(*in, linkedStrands.get(), within, strandRegions);
            if (!upstreamRegions.empty() && (softBorders || writesEdges)) parentEdges = withinEdges(*in, linkedStrands.get(), within);
            if (upstreamRegions.empty()) {
                ctx.note("no groups to clump within: nothing before this Clump writes " + within +
                         " (an earlier Clump's clumpChannel): it clumps across them");
            } else {
                if (keepsUpstream) {
                    ctx.note("its clumpChannel is the one it clumps within (" + within + "): it is kept as that Clump "
                             "numbered it; name this one's another (subClumpId) to have both");
                }
                strandRegions = &upstreamRegions;
            }
        }
        const PreviewCore core(*in);  // what a center's region and axis come from (preview_core.h)
        std::uint64_t regionHash = strandRegions ? hashChannel(*strandRegions) : 0;
        if (parentEdges) regionHash = hashCombine(regionHash, hashChannel(*parentEdges));
        std::vector<float> centerRegions;
        bool regionsFromStrands = false;  // some center's region is its nearest strand's
        // Each clump's number in the clump channel (clumpNumbers; incrementally the last run's for
        // the same centers).
        std::shared_ptr<const std::vector<float>> numbers;
        if (!channel.empty()) {
            bool same = incremental && made.numbers && made.ids.size() == used.size();
            for (std::size_t c = 0; same && c < used.size(); ++c) same = made.ids[c] == used[c]->id;
            numbers = same ? made.numbers : std::make_shared<const std::vector<float>>(clumpNumbers(used));
        }
        // Incrementally: the last result made here, from centers rooted where these are (each
        // strand's center the same), with a strength that reads each strand alone and no vanes.
        const StrandChanges* changes = nullptr;
        StrandsPtr last;
        std::vector<std::uint32_t> dirty;
        if (incremental) {
            changes = someStrandsChanged(*incremental, 0);
            last = changes ? previousStrandsFor(*incremental, *in) : nullptr;
            auto sameBits = [](const std::vector<Vec3f>& a, const std::vector<Vec3f>& b) {
                return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(Vec3f)) == 0);
            };
            if (!last || made.output.lock() != last || !made.assigned || made.assigned->size() != in->strandCount() ||
                !sameBits(made.roots, roots) || vanes.active() || !strength.strandLocal() || !volumize.strandLocal() ||
                !paramsStrandLocal(params(), {"flatness", "repelRadius", "strengthRandom", "volumizeRandom", "tipContinuity", "borderSoftness", "borderSoftnessRandom"}, scalp, *in) ||
                made.regionHash != regionHash || made.centerRegions.size() != (strandRegions ? roots.size() : 0) ||
                (softness ? !made.borders || made.borders->size() != in->strandCount() : made.borders != nullptr) ||
                ((softness || writesEdges) && (!made.edges || made.edges->size() != in->strandCount()))) {
                return false;
            }
            centerRegions = made.centerRegions;  // the same centers and strands' regions: the same
            regionsFromStrands = made.regionsFromStrands;
            if (fromStrands) {
                // The same assignment (no root moves), so the same axis strands, as they come now.
                if (made.axes.size() != roots.size()) return false;
                for (const std::uint32_t a : made.axes) {
                    if (a != kNoCenter && (a >= in->strandCount() || in->strandPointCount(a) < 2)) return false;
                }
                axes = made.axes;
                axisCurves();
            }
            if (!made.curves || made.samples != samples || made.curves->size() != curves.size()) return false;
            // The centers whose curves moved, then the strands to clump again: those that moved and
            // those clumped toward a center that did.
            std::vector<char> movedCenter(roots.size(), 0);
            bool anyMoved = false;
            for (std::size_t c = 0; c < roots.size(); ++c) {
                if (!centerMoved.empty() && !centerMoved[centerIndices[centerGuides[c]]]) continue;  // (its curve kept)
                movedCenter[c] = std::memcmp(curves.data() + c * samples, made.curves->data() + c * samples,
                                             samples * sizeof(Vec3f)) != 0;
                anyMoved = anyMoved || movedCenter[c];
            }
            std::vector<char> again(in->strandCount(), 0);
            for (const std::uint32_t s : changes->strands) again[s] = 1;
            if (anyMoved) {
                const std::vector<std::uint32_t>& assigned = *made.assigned;
                parallelFor(0, again.size(), [&](std::size_t s) {
                    if (assigned[s] != kNoCenter && movedCenter[assigned[s]]) again[s] = 1;
                }, 4096);
            }
            for (std::size_t s = 0; s < again.size(); ++s) {
                if (again[s]) dirty.push_back(static_cast<std::uint32_t>(s));
            }
            if (dirty.empty()) {  // the same strands and centers: the same result
                *result = last;
                *changed = StrandChanges::listed({});
                return true;
            }
        }
        // (Incrementally the last run's: the centers rooted where they were.)
        const std::shared_ptr<const PointIndex> index = last && made.index ? made.index : std::make_shared<const PointIndex>(roots);
        const PartsPtr parts = params().getBool("respectParts") ? valueAs<PartsPtr>(ctx.external("parts")) : nullptr;
        // Parts lie on the scalp drawn: sides are found from the roots there (the queries are on
        // the cage when it is refined).
        std::vector<PartLines::Side> centerSides;
        if (parts) {
            for (std::size_t c = 0; c < roots.size(); ++c) {
                centerSides.push_back(binding.refined() ? parts->sideOf(restRootOr(scalp, used[c]->root, starts[c]))
                                                        : parts->sideOf(roots[c]));
            }
        }

        // Each strand's query for the nearest center: its root on the rest scalp, else its first
        // point (NaN without points).
        auto queryOf = [&](std::size_t s) {
            if (in->strandPointCount(s) == 0) return Vec3f(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
            return binding.stablePosition(in->roots()[s], in->strandPoints(s)[0]);
        };
        // The core strands with points (the core's nearest: preview_core.h) and an index over their
        // queries, made when first asked for (null: no such strand).
        std::vector<std::uint32_t> coreRooted;
        std::optional<PointIndex> coreNearest;
        bool coreIndexed = false;
        auto nearestCoreStrand = [&]() -> const PointIndex* {
            if (!coreIndexed) {
                coreIndexed = true;
                for (std::size_t s = 0; s < in->strandCount(); ++s) {
                    if (in->strandPointCount(s) == 0 || !core.core(s)) continue;
                    coreRooted.push_back(static_cast<std::uint32_t>(s));
                }
                if (!coreRooted.empty()) {
                    std::vector<Vec3f> at(coreRooted.size());
                    parallelFor(0, at.size(), [&](std::size_t k) { at[k] = queryOf(coreRooted[k]); }, 4096);
                    coreNearest.emplace(std::move(at));
                }
            }
            return coreNearest ? &*coreNearest : nullptr;
        };
        // The centers' regions (kept incrementally), then each region's centers and an index over them.
        if (strandRegions && !last) {
            const float none = std::numeric_limits<float>::quiet_NaN();
            centerRegions.assign(roots.size(), none);
            std::vector<std::size_t> unknown;
            // followTubes, guides as centers: a guide that is a tube's own (its ID numbers the tube,
            // as Interpolate's tubeId: stableGroupNumbers) is that tube's center wherever its root
            // lies (slid off the middle, into a smaller tube of its own), not the tube of the strand
            // rooted nearest it. One whose tube holds no strand (all of it in smaller tubes) then
            // joins no tube a guide of its own already leads.
            std::unordered_set<float> heldTubes;
            if (tubeIds && strandRegions == &tubeRegions && picked.empty() && !centerStrands) {
                for (const float t : *tubeIds) {
                    if (t >= 0.0f) heldTubes.insert(t);
                }
            }
            std::vector<char> ownTube(roots.size(), 0);
            for (std::size_t c = 0; c < roots.size(); ++c) {
                if (!picked.empty()) {
                    centerRegions[c] = (*strandRegions)[picked[centerGuides[c]]];
                    continue;
                }
                if (!heldTubes.empty()) {
                    // (stableGroupNumbers of the ID on its own.)
                    const float number = static_cast<float>(wantedGroupNumber(static_cast<std::uint64_t>(used[c]->id)));
                    if (heldTubes.count(number)) {
                        centerRegions[c] = kTubeRegionBase + number;
                        ownTube[c] = 1;
                        continue;
                    }
                }
                if (used[c]->region == used[c]->region) {
                    centerRegions[c] = used[c]->region;
                } else {
                    unknown.push_back(c);
                }
            }
            if (!unknown.empty()) {
                regionsFromStrands = true;
                if (const PointIndex* nearestStrand = nearestCoreStrand()) {
                    parallelFor(0, unknown.size(), [&](std::size_t k) {
                        const std::size_t c = unknown[k];
                        centerRegions[c] = (*strandRegions)[coreRooted[nearestStrand->nearest(roots[c])]];
                    });
                }
            }
            if (std::find(ownTube.begin(), ownTube.end(), 1) != ownTube.end()) {
                std::unordered_set<float> led;
                for (std::size_t c = 0; c < roots.size(); ++c) {
                    if (ownTube[c]) led.insert(centerRegions[c]);
                }
                for (std::size_t c = 0; c < roots.size(); ++c) {
                    if (!ownTube[c] && led.count(centerRegions[c])) centerRegions[c] = none;
                }
            }
        }
        struct RegionCenters {
            std::vector<std::uint32_t> centers;
            std::optional<PointIndex> index;
        };
        std::map<float, RegionCenters> regionCenters;  // by region (a center in none, NaN, in no entry)
        if (strandRegions) {
            for (std::size_t c = 0; c < centerRegions.size(); ++c) {
                if (centerRegions[c] == centerRegions[c]) regionCenters[centerRegions[c]].centers.push_back(static_cast<std::uint32_t>(c));
            }
            for (auto& [region, group] : regionCenters) {
                std::vector<Vec3f> at;
                for (const std::uint32_t c : group.centers) at.push_back(roots[c]);
                group.index.emplace(std::move(at));
            }
        }
        // followTubes with centers given: a strand whose tube holds no center (a part of a tube that
        // none of the centers' smaller tubes covers, or no tube: a seam) clumps toward the centers of
        // its level-0 tube (Interpolate's tubeBase: the one holding its root, else the nearest), each
        // center in the one of the strand rooted nearest it. The regionChannel (a painted map,
        // blurred between a coarse scalp's vertices) only without tubeBase.
        std::map<float, RegionCenters> fallbackCenters;
        const std::vector<float>* tubeBases = tubeIds ? in->strandChannel("tubeBase") : nullptr;
        if (tubeBases && tubeBases->size() != in->strandCount()) tubeBases = nullptr;
        auto fallbackOf = [&](std::size_t s) {
            if (tubeBases) return (*tubeBases)[s] >= 0.0f ? kTubeRegionBase + (*tubeBases)[s] : std::numeric_limits<float>::quiet_NaN();
            return channelRegions ? (*channelRegions)[s] : std::numeric_limits<float>::quiet_NaN();
        };
        if (tubeIds && picked.empty() && (tubeBases || channelRegions) && strandRegions == &tubeRegions && !roots.empty()) {
            if (const PointIndex* nearestStrand = nearestCoreStrand()) {
                std::vector<float> fallbacks(roots.size());
                parallelFor(0, roots.size(), [&](std::size_t c) {
                    fallbacks[c] = fallbackOf(coreRooted[nearestStrand->nearest(roots[c])]);
                });
                for (std::size_t c = 0; c < roots.size(); ++c) {
                    const float r = fallbacks[c];
                    if (r == r) fallbackCenters[r].centers.push_back(static_cast<std::uint32_t>(c));
                }
                for (auto& [region, group] : fallbackCenters) {
                    std::vector<Vec3f> where;
                    for (const std::uint32_t c : group.centers) where.push_back(roots[c]);
                    group.index.emplace(std::move(where));
                }
            }
        }
        // What the assignment is searched from besides the queries and the centers' roots.
        std::uint64_t partsKey = parts ? hashCombine(parts->sideHash(), 1) : 0;
        if (strandRegions) {
            partsKey = hashCombine(hashCombine(partsKey, regionHash), centerRegions.size());
            for (const float r : centerRegions) partsKey = hashFloat(partsKey, r);
            if (!fallbackCenters.empty()) {
                partsKey = hashCombine(partsKey, tubeBases ? hashChannel(*tubeBases) : hashChannel(*channelRegions));
            }
        }
        // In full: the last full run's assignment when it was searched from these queries, centers'
        // roots and parts (a tweak of the strength, profile, flatness...), else searched again.
        phase.next("clump.queries");
        std::shared_ptr<const std::vector<Vec3f>> queries;
        std::shared_ptr<const std::vector<std::uint32_t>> reuse;
        if (!last && !vanes.active()) {
            auto mine = std::make_shared<std::vector<Vec3f>>(in->strandCount());
            parallelFor(0, mine->size(), [&](std::size_t s) { (*mine)[s] = queryOf(s); }, 4096);
            queries = mine;
            const std::lock_guard<std::mutex> lock(madeMutex_);
            if (made_.assigned && made_.queries && made_.partsKey == partsKey && made_.assigned->size() == mine->size() &&
                made_.queries->size() == mine->size() && made_.roots.size() == roots.size() &&
                (roots.empty() || std::memcmp(made_.roots.data(), roots.data(), roots.size() * sizeof(Vec3f)) == 0) &&
                (mine->empty() || std::memcmp(made_.queries->data(), mine->data(), mine->size() * sizeof(Vec3f)) == 0)) {
                reuse = made_.assigned;
                queries = made_.queries;
            }
        } else if (last && made.queries && made.partsKey == partsKey && made.queries->size() == in->strandCount()) {
            // The queries of the strands made again: the kept ones unless one moved.
            queries = made.queries;
            std::vector<Vec3f> now(dirty.size());
            parallelFor(0, dirty.size(), [&](std::size_t k) { now[k] = queryOf(dirty[k]); }, 256);
            std::shared_ptr<std::vector<Vec3f>> moved;
            for (std::size_t k = 0; k < dirty.size(); ++k) {
                const std::uint32_t s = dirty[k];
                if (std::memcmp(&now[k], &(*queries)[s], sizeof(Vec3f)) == 0) continue;
                if (!moved) moved = std::make_shared<std::vector<Vec3f>>(*queries);
                (*moved)[s] = now[k];
            }
            if (moved) queries = moved;
            if (moved && fromStrands) return false;  // a strand moved center: the axes in full
            if (moved && regionsFromStrands) return false;  // a center's nearest strand may be another
        }
        if (last && fromStrands && !queries) return false;

        phase.next("clump.copyStrands");
        auto out = std::make_shared<StrandSet>(*in);
        std::vector<float>* clumpIds = nullptr;
        // Where across its clump each strand is rooted (distChannel, sideChannel).
        const std::string distName = params().getString("distChannel"), sideName = params().getString("sideChannel");
        std::vector<float>* distValues = nullptr;
        std::vector<float>* sideValues = nullptr;
        std::shared_ptr<std::vector<std::uint32_t>> assigned;
        if (last) {
            // The strands left alone as the last result made them: its points, clump IDs and centers.
            positionsOfLast(*out, last, *incremental);
            if (!channel.empty()) {
                clumpIds = out->copyStrandChannelFrom(channel, *last);
                if (!clumpIds) return false;
            }
            if (!distName.empty() && !(distValues = out->copyStrandChannelFrom(distName, *last))) return false;
            if (!sideName.empty() && !(sideValues = out->copyStrandChannelFrom(sideName, *last))) return false;
            assigned = std::make_shared<std::vector<std::uint32_t>>(*made.assigned);
        } else {
            // Every point written: each strand's copied in from the input before it is clumped.
            out->overwritePositions();
            clumpIds = channel.empty() ? nullptr : &out->addStrandChannel(channel, -1.0f);
            if (!distName.empty()) distValues = &out->addStrandChannel(distName, 0.0f);
            if (!sideName.empty()) sideValues = &out->addStrandChannel(sideName, 0.0f);
            assigned = std::make_shared<std::vector<std::uint32_t>>(out->strandCount(), kNoCenter);
        }

        // Each strand's center (kNoCenter: not clumped), searched from these queries, centers and
        // parts before (reuse), or now.
        // The centers strand s may clump toward: an index over them and, of a region's, which
        // centers they are (null: all). False: none (its region has no center: not clumped).
        auto searchOf = [&](std::size_t s, const PointIndex** search, const std::vector<std::uint32_t>** region) {
            *search = index.get();
            *region = nullptr;
            if (!strandRegions) return true;
            const float mine = (*strandRegions)[s];
            auto it = mine == mine ? regionCenters.find(mine) : regionCenters.end();
            bool anywhere = false;  // (no center of its own anywhere: the nearest of all)
            if (it == regionCenters.end() && !fallbackCenters.empty()) {  // (its tube has no center)
                const float own = fallbackOf(s);
                it = own == own ? fallbackCenters.find(own) : fallbackCenters.end();
                // followTubes, centers given: none of its own tube's (a strand rooted in no tube,
                // at a seam): the nearest center of all, so no strand is left unclumped.
                if (it == fallbackCenters.end()) anywhere = true;
            } else if (it == regionCenters.end()) {
                return false;
            }
            if (!anywhere) {
                *search = &*it->second.index;
                *region = &it->second.centers;
            }
            return true;
        };
        auto centerOf = [&](std::size_t s) -> std::uint32_t {
            if (in->strandPointCount(s) == 0) return kNoCenter;
            if (reuse) return (*reuse)[s];
            const Vec3f* pts = in->strandPoints(s);
            if (vanes.active()) {
                const std::size_t c = vanes.nearest(s, pts[0]);
                return c == SIZE_MAX ? kNoCenter : static_cast<std::uint32_t>(c);  // a shaft, or a vane without a center
            }
            const Vec3f query = queries ? (*queries)[s] : binding.stablePosition(in->roots()[s], pts[0]);
            // The centers it may clump toward: all, or its region's (none: not clumped).
            const PointIndex* search = nullptr;
            const std::vector<std::uint32_t>* region = nullptr;
            if (!searchOf(s, &search, &region)) return kNoCenter;
            auto centerAt = [&](std::size_t i) { return region ? static_cast<std::size_t>((*region)[i]) : i; };
            if (!parts) return static_cast<std::uint32_t>(centerAt(search->nearest(query)));
            // The nearest center on this strand's side of any part.
            std::array<std::size_t, 16> near{};
            std::array<float, 16> d2{};
            const std::size_t found = search->kNearest(query, near.size(), near.data(), d2.data());
            std::size_t c = centerAt(near[0]);  // everything across: the nearest
            const PartLines::Side side = parts->sideOf(binding.refined() ? restRootOr(scalp, in->roots()[s], pts[0]) : query);
            // The nearest by its distance over how much it counts across (a soft part's 1 -
            // strength: as many times as far; across a hard part never).
            float best = std::numeric_limits<float>::infinity();
            for (std::size_t i = 0; i < found; ++i) {
                const float share = parts->crossing(side, centerSides[centerAt(near[i])]);
                if (!(share > 0.0f)) continue;
                const float far2 = share < 1.0f ? d2[i] / (share * share) : d2[i];
                if (far2 < best) {
                    best = far2;
                    c = centerAt(near[i]);
                }
            }
            return static_cast<std::uint32_t>(c);
        };
        phase.next("clump.assign");
        if (last) {
            forEachListed(dirty, [&](std::size_t s) { (*assigned)[s] = centerOf(s); });
            // From the strands, the axes hold while no strand changes its center.
            for (const std::uint32_t s : dirty) {
                if (fromStrands && (*assigned)[s] != (*made.assigned)[s]) return false;
            }
        } else {
            parallelFor(0, assigned->size(), [&](std::size_t s) { (*assigned)[s] = centerOf(s); }, 1024);
            if (fromStrands) {
                // Each center's axis: of the core strands (of 2 points or more) it gathers, the one
                // whose query lies nearest its root (with vanes: whose start nearest its start), the
                // lowest index of equals; packed (squared distance's bits, strand) to take the least.
                // A center gathering no core strand takes the core strand rooted nearest it.
                std::unique_ptr<std::atomic<std::uint64_t>[]> best(new std::atomic<std::uint64_t>[roots.size()]);
                for (std::size_t c = 0; c < roots.size(); ++c) best[c].store(~std::uint64_t{0}, std::memory_order_relaxed);
                parallelFor(0, assigned->size(), [&](std::size_t s) {
                    const std::uint32_t c = (*assigned)[s];
                    if (c == kNoCenter || in->strandPointCount(s) < 2 || !core.core(s)) return;
                    const Vec3f d = vanes.active() ? in->strandPoints(s)[0] - starts[c] : (*queries)[s] - roots[c];
                    const float d2 = d.dot(d);
                    std::uint32_t bits = 0;
                    std::memcpy(&bits, &d2, sizeof bits);
                    const std::uint64_t key = (static_cast<std::uint64_t>(bits) << 32) | static_cast<std::uint64_t>(s);
                    std::uint64_t seen = best[c].load(std::memory_order_relaxed);
                    while (key < seen && !best[c].compare_exchange_weak(seen, key, std::memory_order_relaxed)) {
                    }
                }, 4096);
                axes.resize(roots.size());
                std::vector<std::size_t> lacking;
                for (std::size_t c = 0; c < roots.size(); ++c) {
                    const std::uint64_t b = best[c].load(std::memory_order_relaxed);
                    axes[c] = b == ~std::uint64_t{0} ? kNoCenter : static_cast<std::uint32_t>(b & 0xffffffffu);
                    if (axes[c] == kNoCenter && !vanes.active()) lacking.push_back(c);
                }
                if (!lacking.empty()) {
                    std::vector<std::uint32_t> curved;
                    std::vector<Vec3f> at;
                    for (std::size_t s = 0; s < in->strandCount(); ++s) {
                        if (in->strandPointCount(s) < 2 || !core.core(s)) continue;
                        curved.push_back(static_cast<std::uint32_t>(s));
                        at.push_back((*queries)[s]);
                    }
                    if (!curved.empty()) {
                        const PointIndex nearestCore(std::move(at));
                        for (const std::size_t c : lacking) {
                            const std::size_t k = nearestCore.nearest(roots[c]);
                            if (k != SIZE_MAX) axes[c] = curved[k];
                        }
                    }
                }
                axisCurves();
            }
        }

        // Each strand's edge (version 6): how far in from its clump's border it is rooted, e = (far -
        // near) / (far + near), its own center `near` away and the next it may clump toward (its
        // region's, on its side of any part, as the assignment weighs them) `far`: 1 on its center
        // (or with no other), 0 on the border, falling evenly between. Within an earlier Clump's
        // groups, the least of its own and that Clump's (its Edge channel): its group's border is a
        // border too. Kept with the assignment while it is searched from the same. Soft borders
        // (borderSoftness): each strand's share of its pull, smoothstep(0, softness, edge) (a
        // float's bits, ClumpInputs::borders, look.slang clumpStrand): whole in its clump's core,
        // fading out over the outer softness of the way to the border, so strands there stay loose
        // between the clumps; as the softness goes to 0, ever fewer strands, so it never jumps.
        std::shared_ptr<const std::vector<float>> edges;
        std::uint64_t edgesKey = 0;
        std::shared_ptr<const std::vector<std::uint32_t>> borders;
        if (softness || writesEdges) {
            phase.next("clump.edges");
            const std::size_t count = in->strandCount();
            edgesKey = hashCombine(partsKey, 0xED6Eu) | 1u;
            if (!last && reuse) {
                const std::lock_guard<std::mutex> lock(madeMutex_);
                if (made_.edges && made_.edgesKey == edgesKey && made_.assigned == reuse && made_.edges->size() == count) {
                    edges = made_.edges;
                }
            }
            if (!edges) {
                auto found = last ? std::make_shared<std::vector<float>>(*made.edges) : std::make_shared<std::vector<float>>(count, 1.0f);
                const float inf = std::numeric_limits<float>::infinity();
                auto edgeOf = [&](std::size_t s) {
                    (*found)[s] = 1.0f;
                    const std::uint32_t mine = (*assigned)[s];
                    if (mine == kNoCenter || in->strandPointCount(s) == 0) return;
                    const Vec3f* pts = in->strandPoints(s);
                    const Vec3f query = queries ? (*queries)[s] : binding.stablePosition(in->roots()[s], pts[0]);
                    PartLines::Side side{};
                    if (parts) side = parts->sideOf(binding.refined() ? restRootOr(scalp, in->roots()[s], pts[0]) : query);
                    // How far center c is as the assignment weighs it (across a soft part as many
                    // times farther as it counts less; across a hard one never).
                    auto far = [&](std::uint32_t c, float d2) {
                        if (!parts) return std::sqrt(d2);
                        const float share = parts->crossing(side, centerSides[c]);
                        if (!(share > 0.0f)) return inf;
                        return share < 1.0f ? std::sqrt(d2) / share : std::sqrt(d2);
                    };
                    const Vec3f toMine = query - roots[mine];
                    const float near = far(mine, toMine.dot(toMine));
                    if (!(near < inf)) return;
                    float next = inf;
                    std::array<std::size_t, 8> nearest{};
                    std::array<float, 8> d2{};
                    const PointIndex* search = nullptr;
                    const std::vector<std::uint32_t>* region = nullptr;
                    if (searchOf(s, &search, &region)) {
                        const std::size_t n = search->kNearest(query, nearest.size(), nearest.data(), d2.data());
                        for (std::size_t i = 0; i < n; ++i) {
                            const auto c = static_cast<std::uint32_t>(region ? (*region)[nearest[i]] : nearest[i]);
                            if (c != mine) next = std::min(next, far(c, d2[i]));
                        }
                    }
                    if (!(next < inf)) return;
                    const float sum = near + next;
                    (*found)[s] = sum > 0.0f ? std::max(0.0f, next - near) / sum : 0.0f;
                };
                if (last) {
                    forEachListed(dirty, edgeOf);
                } else {
                    parallelFor(0, count, edgeOf, 1024);
                }
                edges = std::move(found);
            }
            if (softness) {
                phase.next("clump.borders");
                // borderSoftnessRandom: each clump's softness scaled down by up to it, by its center's ID.
                std::optional<ScalarField> softRandom;
                if (params().has("borderSoftnessRandom")) {
                    softRandom.emplace(params(), "borderSoftnessRandom", scalp);
                    softRandom->validate(*in);
                    if (!(softRandom->maximum() > 0.0f)) softRandom.reset();
                }
                const float one = 1.0f;
                std::uint32_t whole = 0;
                std::memcpy(&whole, &one, sizeof whole);
                auto found = last ? std::make_shared<std::vector<std::uint32_t>>(*made.borders)
                                  : std::make_shared<std::vector<std::uint32_t>>(count, whole);
                auto pullOf = [&](std::size_t s) {
                    (*found)[s] = whole;
                    if ((*assigned)[s] == kNoCenter || in->strandPointCount(s) == 0) return;
                    float soft = std::clamp(softness->at(*in, s), 0.0f, 1.0f);
                    if (softRandom && soft > 0.0f) {
                        const float share = std::clamp(softRandom->at(*in, s), 0.0f, 1.0f);
                        const StrandId center = used[(*assigned)[s]]->id;
                        soft *= 1.0f - share * unitFloat(hashCombine(hashCombine(center, seed), 0xB0D5A11Du));
                    }
                    if (!(soft > 0.0f)) return;
                    const float edge = parentEdges ? std::min((*edges)[s], (*parentEdges)[s]) : (*edges)[s];
                    const float t = std::clamp(edge / soft, 0.0f, 1.0f);
                    const float pull = t * t * (3.0f - 2.0f * t);
                    std::memcpy(&(*found)[s], &pull, sizeof pull);
                };
                if (last) {
                    forEachListed(dirty, pullOf);
                } else {
                    parallelFor(0, count, pullOf, 4096);
                }
                borders = std::move(found);
            }
        }

        // Round locks and ribbons: each center's cross-section frames, from the scalp's normal at
        // its root (look.slang frameSeed), so the locks turn with the scalp.
        phase.next("clump.inputs");
        auto centerNormals = std::make_shared<std::vector<Vec3f>>(roots.size());
        parallelFor(0, roots.size(), [&](std::size_t c) { (*centerNormals)[c] = rootNormalOr(scalp, used[c]->root); }, 256);
        const auto curvesMade = std::make_shared<const std::vector<Vec3f>>(std::move(curves));
        const std::shared_ptr<const std::vector<Vec3f>> normalsMade = std::move(centerNormals);
        // Packing (version 3; a Wet's levels and a braid's sections none): each lock no thinner than
        // its hair packs, its radius from its strands counted at full density.
        const float packing = nodeVersion() >= 3 && !alongBraid && params().has("packing")
                                  ? static_cast<float>(std::clamp(params().getDouble("packing"), 0.0, 1.0))
                                  : 0.0f;
        const std::vector<float> lockRadius =
            packing > 0.0f ? clumpLockRadii(*in, *assigned, used.size(), std::max(params().getDouble("hairWidth"), 0.0), tubeIds)
                           : std::vector<float>();
        // What it keeps for the GPU preview (operator_state.h clumpState).
        made.curves.reset();
        auto keep = [&] {
            const std::lock_guard<std::mutex> lock(madeMutex_);
            made_.output = out;
            made_.roots = std::move(roots);
            made_.index = index;
            // The last curves' array kept for the next run's when nothing else reads it.
            std::shared_ptr<const std::vector<Vec3f>> before = std::move(made_.curves);
            if (before && before.use_count() == 1) spareCurves_ = std::move(const_cast<std::vector<Vec3f>&>(*before));
            made_.samples = samples;
            made_.curves = curvesMade;
            made_.centerNormals = normalsMade;
            made_.assigned = std::move(assigned);
            made_.borders = borders;
            made_.edges = edges;
            made_.edgesKey = edgesKey;
            made_.centerGuides = std::move(centerGuides);
            made_.chosen = std::move(chosen);
            made_.axes = std::move(axes);
            made_.ids.resize(used.size());
            for (std::size_t c = 0; c < used.size(); ++c) made_.ids[c] = used[c]->id;
            made_.numbers = numbers;
            made_.picked = std::move(picked);
            made_.offsets = std::move(axisOffsets);
            made_.lockRadius = lockRadius;
            made_.queries = std::move(queries);
            made_.partsKey = partsKey;
            made_.regionHash = regionHash;
            made_.centerRegions = std::move(centerRegions);
            made_.regionsFromStrands = regionsFromStrands;
            made_.groupsHash = groupsHash;
        };
        // look.slang's ClumpCS, the GPU preview's own (look_cpu.h), on the centers chosen here
        // (following tubes: each tube's own, picked here): in full, or the strands to make again
        // (each from its incoming points and no clump ID, as in a full run) on a view of them.
        std::vector<StrandId> ids(used.size());
        for (std::size_t c = 0; c < used.size(); ++c) ids[c] = used[c]->id;
        gpu::StageInputs taken;
        ParamSet paired;  // (along a braid: ClumpCS's byPoint)
        if (alongBraid) {
            paired = params();
            paired.set("pastTip", std::string("byPoint"));
            // (Each strand as long as the Braid laid it along its section already: kept by point, its
            // length's walk would slide it back along the braid and shrink the section's outline.)
            paired.set("keepLength", false);
        }
        const ParamSet& stageParams = alongBraid ? paired : params();
        gpu::StageParamReader reader(stageParams, "");
        reader.nodeVersion = nodeVersion();  // (version 3: its profiles by arc length)
        if (!last) {
            auto inputs = gpu::clumpInputs(assigned, curvesMade, normalsMade, ids, seed, &lockRadius, packing);
            inputs->spots = !axisOffsets.empty();  // centers on the scalp (ClumpInputs::spots)
            inputs->samples = samples;
            inputs->borders = borders;
            taken.clump = std::move(inputs);
            phase.next("clump.run");
            gpu::runStageInto(gpu::StageKind::Clump, reader, in, scalp, *out, std::move(taken));
            phase.next("clump.channel");
            if (clumpIds) {
                parallelFor(0, assigned->size(), [&](std::size_t s) {
                    const std::uint32_t c = (*assigned)[s];
                    if (c != kNoCenter) (*clumpIds)[s] = (*numbers)[c];
                }, 4096);
            }
            if (alongBraid && strandRegions && !picked.empty()) {  // (each section as thick as it came)
                phase.next("clump.tubes");
                keepTubeThickness(*in, *out, *strandRegions, *assigned, [&](std::uint32_t c) { return picked[centerGuides[c]]; });
            }
        } else {
            auto theirs = std::make_shared<std::vector<std::uint32_t>>(dirty.size());
            for (std::size_t k = 0; k < dirty.size(); ++k) (*theirs)[k] = (*assigned)[dirty[k]];
            auto inputs = gpu::clumpInputs(theirs, curvesMade, normalsMade, ids, seed, &lockRadius, packing);
            inputs->spots = !axisOffsets.empty();  // centers on the scalp (ClumpInputs::spots)
            inputs->samples = samples;
            if (borders) {  // (the strands made again's)
                auto mine = std::make_shared<std::vector<std::uint32_t>>(dirty.size());
                for (std::size_t k = 0; k < dirty.size(); ++k) (*mine)[k] = (*borders)[dirty[k]];
                inputs->borders = std::move(mine);
            }
            taken.clump = std::move(inputs);
            gpu::runStageOnStrands(gpu::StageKind::Clump, reader, in, dirty, scalp, *out, std::move(taken));
            if (clumpIds) {
                for (const std::uint32_t s : dirty) (*clumpIds)[s] = (*assigned)[s] != kNoCenter ? (*numbers)[(*assigned)[s]] : -1.0f;
            }
        }
        // Each strand's edge (clumpChannel's Edge, the least with an earlier Clump's it clumps within):
        // what a Clump within this one's clumps loosens at.
        if (edges && writesEdges) {
            std::vector<float>* edgeValues = nullptr;
            if (last) {
                if (!(edgeValues = out->copyStrandChannelFrom(channel + "Edge", *last))) return false;
            } else {
                edgeValues = &out->addStrandChannel(channel + "Edge", 1.0f);
            }
            auto write = [&](std::size_t s) { (*edgeValues)[s] = parentEdges ? std::min((*edges)[s], (*parentEdges)[s]) : (*edges)[s]; };
            if (last) {
                for (const std::uint32_t s : dirty) write(s);
            } else {
                parallelFor(0, in->strandCount(), write, 4096);
            }
        }
        if (last) *changed = StrandChanges::listed(std::move(dirty));
        // Where across its clump each strand is rooted: its root's offset from its center's root along
        // the scalp (the normal there taken out), over the clump's reach (its farthest strand's), and
        // which side of the way the center leaves the scalp. In full each clump's reach and across
        // are found and kept; a dab places the strands it makes again by the kept ones.
        std::vector<float> reach;
        std::vector<Vec3f> acrossOf;
        if ((distValues || sideValues) && !vanes.active()) {
            phase.next("clump.place");
            const std::vector<Vec3f>& normalsOf = *normalsMade;
            auto offsetOf = [&](std::size_t s, std::uint32_t c) {
                const Vec3f q = queries ? (*queries)[s] : queryOf(s);
                const Vec3f n = normalsOf[c].length() > 0.0f ? normalsOf[c].normalized() : Vec3f{0.0f, 1.0f, 0.0f};
                const Vec3f d = q - roots[c];
                return d - n * d.dot(n);
            };
            // The way across each center. Guides as centers (taken as curves): across the way its guide
            // points (root to tip, laid on the scalp), so a feather's sides are its guide's left and
            // right (a dab moving a guide makes all its strands again). Otherwise across the scalp's U
            // there (its UV layout; none, any way along the scalp): the surface's, so a brush moving
            // an axis strand never turns it.
            const ClumpChoices choices = clumpChoices(params());
            const bool alongGuides = !choices.pick && choices.axesFromCenters;
            const std::vector<Vec3f>& centerCurves = *curvesMade;
            acrossOf.assign(roots.size(), Vec3f());
            for (std::size_t c = 0; c < roots.size(); ++c) {
                const Vec3f n = normalsOf[c].length() > 0.0f ? normalsOf[c].normalized() : Vec3f{0.0f, 1.0f, 0.0f};
                Vec3f u;
                if (alongGuides && samples >= 2) {
                    u = centerCurves[c * samples + samples - 1] - centerCurves[c * samples];
                } else {
                    const StrandRoot& at = used[c]->root;
                    if (scalp && at.face >= 0 && static_cast<std::size_t>(at.face) < scalp->triangleCount()) u = scalp->uvTangent(at.face);
                }
                u = u - n * u.dot(n);
                acrossOf[c] = u.length() > 1e-8f ? n.cross(u).normalized() : anyPerpendicular(n);
            }
            // Each clump's reach: half the way to the nearest other center (by roots), so it is the
            // centers' alone: a thinned preview, a render and a dab all place a strand alike. With
            // one center, its farthest strand's.
            reach.assign(roots.size(), 0.0f);
            if (roots.size() >= 2 && index) {
                parallelFor(0, roots.size(), [&](std::size_t c) {
                    std::array<std::size_t, 2> near{};
                    std::array<float, 2> d2{};
                    if (index->kNearest(roots[c], 2, near.data(), d2.data()) >= 2) reach[c] = 0.5f * std::sqrt(d2[1]);
                }, 256);
            } else if (roots.size() == 1) {
                for (std::size_t s = 0; s < assigned->size(); ++s) {
                    if ((*assigned)[s] == 0 && in->strandPointCount(s) > 0) reach[0] = std::max(reach[0], offsetOf(s, 0).length());
                }
            }
            auto place = [&](std::size_t s) {
                const std::uint32_t c = (*assigned)[s];
                if (c == kNoCenter || c >= reach.size() || in->strandPointCount(s) == 0) {
                    if (distValues) (*distValues)[s] = 0.0f;
                    if (sideValues) (*sideValues)[s] = 0.0f;
                    return;
                }
                const Vec3f d = offsetOf(s, c);
                const float r = reach[c] > 1e-8f ? reach[c] : 1.0f;
                if (distValues) (*distValues)[s] = std::min(1.0f, d.length() / r);
                if (sideValues) (*sideValues)[s] = std::clamp(d.dot(acrossOf[c]) / r, -1.0f, 1.0f);
            };
            if (last) {
                for (const std::uint32_t s : changed->strands) place(s);
                // A center turned (a guide combed): its strands' sides again, every one of them.
                if (sideValues) {
                    if (made.across.size() != acrossOf.size()) return false;
                    std::vector<char> turned(acrossOf.size(), 0);
                    bool any = false;
                    for (std::size_t c = 0; c < acrossOf.size(); ++c) {
                        if (std::memcmp(&acrossOf[c], &made.across[c], sizeof(Vec3f)) != 0) turned[c] = any = true;
                    }
                    if (any) {
                        std::vector<char> listed(assigned->size(), 0);
                        for (const std::uint32_t s : changed->strands) listed[s] = 1;
                        std::vector<std::uint32_t> more;
                        for (std::size_t s = 0; s < assigned->size(); ++s) {
                            const std::uint32_t c = (*assigned)[s];
                            if (!listed[s] && c != kNoCenter && turned[c]) {
                                place(s);
                                more.push_back(static_cast<std::uint32_t>(s));
                            }
                        }
                        if (!more.empty()) {
                            std::vector<std::uint32_t> all = changed->strands;
                            all.insert(all.end(), more.begin(), more.end());
                            std::sort(all.begin(), all.end());
                            *changed = StrandChanges::listed(std::move(all));
                        }
                    }
                }
            } else {
                parallelFor(0, assigned->size(), place, 4096);
            }
        }
        phase.next("clump.keep");
        keep();
        {
            const std::lock_guard<std::mutex> lock(madeMutex_);
            made_.across = std::move(acrossOf);
        }
        *result = StrandsPtr(out);
        return true;
    }

    // Copy (XGen's and Yeti's), on the centers' curves (`samples` points each, root first)
    // before any strand clumps toward them: each curve takes on `copyAmount` of the shape (its
    // points less its root) of its nearest centers by root, weighed by distance (clumpCopyNeighbors).
    // Roots stay; nothing changes at the default (0). (Clump noise: a Noise node on the centers
    // before the Clump.)
    // With `axes` (centers taken as points), a center without an axis strand neither gives nor takes.
    void shareCenters(const std::vector<Vec3f>& roots, std::vector<Vec3f>& curves, std::size_t samples,
                      const std::vector<std::uint32_t>* axes) const {
        const std::size_t count = roots.size();
        const auto copyAmount = static_cast<float>(params().getDouble("copyAmount"));
        if (copyAmount > 0.0f && count > 1) {
            const PointIndex index(roots);
            const std::vector<Vec3f> own = curves;
            const std::function<bool(std::size_t)> shapeless = [&](std::size_t c) { return axes && (*axes)[c] == kNoCenter; };
            parallelFor(0, count, [&](std::size_t c) {
                if (shapeless(c)) return;
                std::array<std::uint32_t, kClumpCopyWords> near{};
                clumpCopyNeighbors(index, roots, c, shapeless, near.data());
                if (near[0] == 0) return;
                thread_local std::vector<Vec3f> shape;
                shape.assign(samples, Vec3f());
                for (std::uint32_t j = 0; j < near[0]; ++j) {
                    const Vec3f* other = own.data() + static_cast<std::size_t>(near[1 + j]) * samples;
                    float w = 0.0f;
                    std::memcpy(&w, &near[5 + j], sizeof w);
                    for (std::size_t i = 0; i < samples; ++i) shape[i] += (other[i] - other[0]) * w;
                }
                const Vec3f* mine = own.data() + c * samples;
                Vec3f* curve = curves.data() + c * samples;
                for (std::size_t i = 1; i < samples; ++i) {
                    const Vec3f offset = mine[i] - mine[0];
                    curve[i] = mine[0] + offset + (shape[i] - offset) * copyAmount;
                }
            }, 16);
        }
    }

    // The strands as they came, every one in no clump (the channel's -1), when there is nothing
    // to clump toward (no guides yet): what reads the channels after (Curl by clump, Merge, a
    // Length keeping 1 - $clumpDist^2) finds them either way, distChannel and sideChannel 0 (every
    // strand down a clump's middle: full length).
    StrandsPtr unclumped(const StrandsPtr& in) const {
        const std::string channel = params().getString("clumpChannel");
        const std::string dist = params().getString("distChannel"), side = params().getString("sideChannel");
        if (channel.empty() && dist.empty() && side.empty()) return in;
        auto out = std::make_shared<StrandSet>(*in);
        if (!channel.empty()) out->addStrandChannel(channel, -1.0f);
        if (!dist.empty()) out->addStrandChannel(dist, 0.0f);
        if (!side.empty()) out->addStrandChannel(side, 0.0f);
        return StrandsPtr(out);
    }

    mutable std::mutex madeMutex_;
    mutable Made made_;
    mutable std::vector<Vec3f> spareCurves_;  // (made_'s lock)
    mutable std::mutex pickMutex_;
    mutable std::vector<std::pair<std::uint64_t, std::shared_ptr<const Pick>>> pickMemo_;  // newest first
};

// `want` of the core strands of two points or more, each the one least like those picked before
// it (farthest-point sampling): a strand's likeness its eight points by arc length, the mean of
// their squared distances apart (so both where it grows and how it lies), the first the one of the
// lowest hash by `seed`. Where the hair's shape changes most, the most guides (Houdini's Guide
// Reduce): a dense groom simulated by a few.
std::vector<std::size_t> pickByShape(const StrandSet& in, const PreviewCore& core, std::size_t want, std::uint64_t seed) {
    constexpr std::size_t kSamples = 8;
    std::vector<std::size_t> candidates;
    for (std::size_t s = 0; s < in.strandCount(); ++s) {
        if (core.core(s) && in.strandPointCount(s) >= 2) candidates.push_back(s);
    }
    std::vector<std::size_t> chosen;
    if (candidates.empty() || want == 0) return chosen;
    std::vector<Vec3f> shapes(candidates.size() * kSamples);
    parallelFor(0, candidates.size(), [&](std::size_t k) {
        const std::size_t s = candidates[k];
        resampleByArcLengthInto(in.strandPoints(s), in.strandPointCount(s), shapes.data() + k * kSamples, kSamples);
    }, 256);
    std::size_t first = 0;
    for (std::size_t k = 1; k < candidates.size(); ++k) {
        if (hashCombine(in.ids()[candidates[k]], seed ^ 0x5A9E) < hashCombine(in.ids()[candidates[first]], seed ^ 0x5A9E)) first = k;
    }
    std::vector<float> nearest(candidates.size(), std::numeric_limits<float>::max());
    std::size_t next = first;
    while (chosen.size() < std::min(want, candidates.size())) {
        chosen.push_back(candidates[next]);
        const Vec3f* to = shapes.data() + next * kSamples;
        parallelFor(0, candidates.size(), [&](std::size_t k) {
            const Vec3f* mine = shapes.data() + k * kSamples;
            float sum = 0.0f;
            for (std::size_t i = 0; i < kSamples; ++i) {
                const Vec3f d = mine[i] - to[i];
                sum += d.dot(d);
            }
            nearest[k] = std::min(nearest[k], sum * (1.0f / kSamples));
        }, 1024);
        nearest[next] = -1.0f;
        next = 0;
        for (std::size_t k = 1; k < candidates.size(); ++k) {
            if (nearest[k] > nearest[next]) next = k;
        }
        if (!(nearest[next] >= 0.0f)) break;
    }
    return chosen;
}

// Procedural guide curves (Yeti-style): strands grown and shaped in the graph
// become guides, for Clump centers (secondary clumping), Interpolate or
// anything else taking guides. Keeps a stable fraction of the core strands (preview_core.h: the
// strands every preview holds, so the guides are the same at every preview density; all of a
// small scatter's, or of one never thinned); their channels come along as guide attributes (point
// channels as per-point layers).
class ToGuidesOp : public Operator {
public:
    std::string typeName() const override { return op::kToGuides; }
    // 2: a fraction below 1 picks its guides evenly over the scalp (pickSpreadCount: Clump's even
    // spots, a little random), so they cover it as a groomer's would; before, by ID hash (patchy).
    int version() const override { return 2; }
    std::string category() const override { return "grow"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Strands}}; }
    PortSpec output() const override { return {"guides", PortType::Guides}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            notAnimatable({"by", std::string("fraction"),
                           "fraction: a share of the strands become guides; count: that many guides", "", {"fraction", "count"}}),
            notAnimatable({"fraction", 1.0, "Fraction of the strands that become guides, spread evenly over the scalp (stable), "
                                            "of those every preview holds (all of a small or unthinned set)", "fraction"})
                .range(0, 1)
                .when("by", {"fraction"}),
            notAnimatable(ParamSpec{"count", std::int64_t{200}, "How many guides, spread evenly over the scalp (stable): of the "
                                                                 "strands every preview holds, all of them where there are fewer"}
                              .range(1, 1000000)
                              .soft(10, 2000))
                .when("by", {"count"}),
            notAnimatable({"spread", std::string("scalp"),
                           "scalp: the guides spread evenly over the scalp; shape: most where the hair's shapes differ most, "
                           "each guide the strand least like those picked (where it grows and how it lies): few guides "
                           "standing for a dense groom, as for simulating it", "", {"scalp", "shape"}}),
            notAnimatable({"seed", std::int64_t{0}, "Random seed for the choice"}).adv(),
            ParamSpec{"channels", true, "Carry strand channels over as guide attributes (point channels as per-point layers)"}.adv(),
            ParamSpec{"color", Vec3f(0.25f, 0.85f, 0.55f), "The color these guides draw in when they are shown as guides "
                                                          "(a Sculpt node after this one), linear RGB", "color"}.adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = requireStrands(inputs, 0, op::kToGuides);
        auto out = std::make_shared<GuideSet>();
        out->setDisplayColor(params().getVec3("color"));
        const bool byCount = params().getString("by") == "count";
        const float fraction = byCount ? 0.0f : static_cast<float>(params().getDouble("fraction"));
        const auto seed = static_cast<std::uint64_t>(params().getInt("seed"));
        const bool channels = params().getBool("channels");
        std::vector<std::string> names = channels ? in->strandChannelNames() : std::vector<std::string>{};
        names.erase(std::remove(names.begin(), names.end(), std::string(kPreviewChannel)), names.end());
        const std::vector<std::string> layers = channels ? in->pointChannelNames() : std::vector<std::string>{};
        // Guides of the core strands (preview_core.h): the same guides at every preview density.
        const PreviewCore core(*in);
        std::vector<const std::vector<float>*> strandValues, pointValues;  // the channels of `names` and `layers`
        for (const std::string& name : names) strandValues.push_back(in->strandChannel(name));
        for (const std::string& name : layers) pointValues.push_back(in->pointChannel(name));
        // Version 2, a fraction below 1 (or a count): that share of the core strands (that many),
        // spread evenly over the scalp.
        std::vector<char> picked;
        if (byCount || nodeVersion() >= 2 && fraction < 1.0f) {
            picked.assign(in->strandCount(), 0);
            std::size_t cores = 0;
            for (std::size_t s = 0; s < in->strandCount(); ++s) cores += core.core(s) && in->strandPointCount(s) >= 2 ? 1 : 0;
            const auto want = byCount ? std::min(cores, static_cast<std::size_t>(std::max<std::int64_t>(1, params().getInt("count"))))
                                      : static_cast<std::size_t>(std::lround(static_cast<double>(std::max(fraction, 0.0f)) * static_cast<double>(cores)));
            if (byCount && want >= cores) {
                for (std::size_t s = 0; s < in->strandCount(); ++s) picked[s] = core.core(s) ? 1 : 0;
            } else if (params().getString("spread") == "shape") {
                for (const std::size_t s : pickByShape(*in, core, want, seed)) picked[s] = 1;
            } else if (byCount && want > 0) {
                // Exactly that many: the even spots (about as many as asked) asked for more until
                // there are enough core strands among them, the extra ones dropped at random.
                std::vector<std::size_t> spots;
                std::size_t ask = want;
                for (int tries = 0; tries < 8; ++tries) {
                    spots.clear();
                    for (const std::size_t s : pickSpreadCount(*in, scalpOf(ctx), ask, seed)) {
                        if (s < picked.size() && core.core(s) && in->strandPointCount(s) >= 2) spots.push_back(s);
                    }
                    std::sort(spots.begin(), spots.end());  // (two spots can find one strand)
                    spots.erase(std::unique(spots.begin(), spots.end()), spots.end());
                    if (spots.size() >= want) break;
                    ask = std::max(ask + 1, static_cast<std::size_t>(std::ceil(1.05 * static_cast<double>(ask) * static_cast<double>(want) /
                                                                                 static_cast<double>(std::max<std::size_t>(spots.size(), 1)))));
                }
                std::sort(spots.begin(), spots.end(), [&](std::size_t a, std::size_t b) {
                    return hashCombine(in->ids()[a], seed ^ 0x7C07) < hashCombine(in->ids()[b], seed ^ 0x7C07);
                });
                if (spots.size() > want) spots.resize(want);
                for (const std::size_t s : spots) picked[s] = 1;
                // Still short (the spots no denser): the core strands farthest from the guides so far.
                if (spots.size() < want) {
                    std::vector<std::size_t> rest;
                    for (std::size_t s = 0; s < in->strandCount(); ++s) {
                        if (!picked[s] && core.core(s) && in->strandPointCount(s) >= 2) rest.push_back(s);
                    }
                    std::vector<float> nearest(rest.size(), std::numeric_limits<float>::max());
                    auto closer = [&](std::size_t to) {
                        const Vec3f at = in->strandPoints(to)[0];
                        parallelFor(0, rest.size(), [&](std::size_t k) {
                            const Vec3f d = in->strandPoints(rest[k])[0] - at;
                            nearest[k] = std::min(nearest[k], d.dot(d));
                        }, 1024);
                    };
                    for (const std::size_t s : spots) closer(s);
                    for (std::size_t added = spots.size(); added < want && !rest.empty(); ++added) {
                        std::size_t far = 0;
                        for (std::size_t k = 1; k < rest.size(); ++k) {
                            if (nearest[k] > nearest[far]) far = k;
                        }
                        picked[rest[far]] = 1;
                        nearest[far] = -1.0f;
                        closer(rest[far]);
                    }
                }
            } else if (want > 0) {
                for (const std::size_t s : pickSpreadCount(*in, scalpOf(ctx), want, seed)) {
                    if (s < picked.size()) picked[s] = 1;
                }
            }
        }
        for (std::size_t s = 0; s < in->strandCount(); ++s) {
            if (!core.core(s)) continue;
            if (!picked.empty() ? !picked[s] : fraction < 1.0f && unitFloat(hashCombine(in->ids()[s], seed ^ 0x70C0)) >= fraction) {
                continue;
            }
            const Vec3f* pts = in->strandPoints(s);
            const std::size_t begin = in->strandBegin(s), n = in->strandPointCount(s);
            Guide& g = out->add(in->ids()[s], std::vector<Vec3f>(pts, pts + n));
            g.root = in->roots()[s];
            for (std::size_t k = 0; k < names.size(); ++k) g.attributes[names[k]] = (*strandValues[k])[s];
            // The guide has the strand's points: a point channel is its layer as it is.
            for (std::size_t k = 0; k < layers.size(); ++k) {
                const std::vector<float>& values = *pointValues[k];
                g.pointAttributes[layers[k]].assign(values.begin() + static_cast<std::ptrdiff_t>(begin),
                                               values.begin() + static_cast<std::ptrdiff_t>(begin + n));
            }
        }
        return GuidesPtr(out);
    }
};

// How far smooth noise at `frequency` fades on `strands` (octaveWeights): its base octave read
// at each strand's point spacing in the noise's cells, per length (frequency per scene unit: world
// space, and strand space from Noise 3: each segment's mean length times it) or per strand (strand
// space before: the strand `frequency` cells long whatever its length). `faded`: the strands whose
// waves lost a quarter or more; `segmentsNeeded`: the segments that draw every strand's in full
// (half a cell a segment at most).
struct NoiseFade {
    std::size_t strands = 0, faded = 0, segmentsNeeded = 0;
};
NoiseFade noiseFade(const StrandSet& strands, float frequency, bool perLength) {
    // In parallel blocks (every evaluation asks): each its counts and longest strand.
    constexpr std::size_t kBlock = 4096;
    struct Block {
        std::size_t strands = 0, faded = 0;
        double longest = 0.0;  // in cells
    };
    const std::size_t count = strands.strandCount();
    std::vector<Block> blocks((count + kBlock - 1) / kBlock);
    parallelFor(0, blocks.size(), [&](std::size_t b) {
        Block& block = blocks[b];
        for (std::size_t s = b * kBlock, end = std::min(count, s + kBlock); s < end; ++s) {
            const std::size_t n = strands.strandPointCount(s);
            if (n < 2) continue;
            const double cells = static_cast<double>(frequency) * (perLength ? arcLength(strands.strandPoints(s), n) : 1.0);
            float base = 1.0f;
            octaveWeights(static_cast<float>(cells / static_cast<double>(n - 1)), 1, &base);
            ++block.strands;
            if (base < 0.75f) ++block.faded;
            block.longest = std::max(block.longest, cells);
        }
    }, 1);
    NoiseFade fade;
    double longest = 0.0;
    for (const Block& block : blocks) {
        fade.strands += block.strands;
        fade.faded += block.faded;
        longest = std::max(longest, block.longest);
    }
    fade.segmentsNeeded = static_cast<std::size_t>(std::ceil(2.0 * longest));
    return fade;
}

// Smooth random displacement. "world" space is coherent between neighbors
// (waves through the groom); "strand" space is independent per strand. On a
// fraction of the strands, with a high frequency, it is frizz. In `kinky` mode
// the displacement is jagged instead: random offsets at knots `frequency` to
// the strand's length (strand space) or to a unit of length (world space),
// straight between them, so the strand breaks into sharp kinks (Yeti's
// Scraggle, Ornatrix's Frizz); in world space the knots' offsets come from the
// noise at the root, so neighbours kink alike.
class NoiseOp : public Operator {
public:
    std::string typeName() const override { return op::kNoise; }
    // 2: one octave by default (nodes saved before keep 2: ParamSpec::formerDefault). 3: keepLength
    // on by default (nodes saved before keep the hair the noise lengthened), and its profile by arc
    // length, each point's share of its strand's length (before: by point index); in strand space its
    // frequency per scene unit along the hair, by arc length (before: per strand length, by point
    // index: every strand the same number of waves whatever its length; frequencyPer strand keeps
    // that count, by arc length: what Upgrade Node sets on an older node, issue 164).
    int version() const override { return 3; }
    std::string category() const override { return "look"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"amplitude", 0.2, "Displacement size, scene units (mappable, per point)", "length"}.soft(0, 1),
            ParamSpec{"frequency", 0.5, "Features per scene unit, along the hair (strand) or through space (world) "
                                        "(mappable); per strand with frequencyPer strand. Nodes saved before version 3: "
                                        "per strand in strand space",
                      "perLength"}
                .unitsWhenBefore(3, "coherence", {"world"})
                .unitsWhen("frequencyPer", {"unit"})
                .soft(0, 2)
                .formerDefault(3, 3.0),
            ParamSpec{"frequencyPer", std::string("unit"),
                      "Along the hair (strand, clump coherence): unit, frequency waves per scene unit (longer hair, "
                      "more waves); strand, frequency waves on every strand whatever its length (how nodes saved "
                      "before version 3 read it: Upgrade Node keeps their look with it)", "",
                      {"unit", "strand"}}
                .addedIn(3)
                .when("coherence", {"strand", "clump"})
                .adv(),
            ParamSpec{"octaves", std::int64_t{1}, "Fractal octaves"}.range(1, 8).adv().formerDefault(2, std::int64_t{2}),
            {"profile", Ramp::linear(0.0f, 1.0f), "Amplitude along the length, root to tip"},
            ParamSpec{"coherence", std::string("strand"), "strand: each strand its own noise; world: one noise through "
                                                       "space, coherent across strands; clump: the strands of a clump "
                                                       "one noise, so each clump waves as one (after a Clump)", "",
             {"strand", "world", "clump"}}.renamed("space"),
            ParamSpec{"clumpChannel", std::string("clumpId"),
                      "Coherence clump: the channel naming each strand's clump (Clump writes clumpId)"}
                .when("coherence", {"clump"})
                .readsChannel(),
            ParamSpec{"fraction", 1.0, "Share of the strands that get it, 0-1 (mappable): a few, at a high frequency, "
                                       "for frizz", "fraction"}
                .soft(0, 1),
            notAnimatable({"seed", std::int64_t{0}, "Random seed"}).adv(),
            {"mode", std::string("smooth"),
             "smooth: waves; kinky: sharp kinks, straight between random offsets frequency apart (scraggle, frizz)", "",
             {"smooth", "kinky"}},
            ParamSpec{"keepLength", true, "Keep each hair's length: the strand rebuilt from its root, each segment the length it came "
                                          "with along the way the noise moved it, so frizz and waves pull the tip in as real hair "
                                          "does. Off: the points moved alone, lengthening the hair"}
                .formerDefault(3, false),
            ParamSpec{"holdAtBraidSeams", false,
                      "After a Braid: less noise where the braid's sections meet (its braidIntersection mask), so big "
                      "noise lifts the free lobes and leaves the seams tight"},
            ParamSpec{"seamHold", 1.0, "How much less noise at the braid's seams: 1 none there, 0 as much as anywhere",
                      "fraction"}
                .range(0, 1)
                .when("holdAtBraidSeams", {"true"}),
            ParamSpec{"seamFalloff", 1.0, "How far from the seams the hold reaches, on the braidIntersection mask: "
                                          "low, only right at the seams; 1, as far as the Braid's intersectionFalloff; "
                                          "above 1, softer still (not all of it even at a seam)"}
                .atLeast(0.01)
                .soft(0.01, 2)
                .when("holdAtBraidSeams", {"true"}),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        Value out;
        run(ctx, inputs, nullptr, &out, nullptr);
        return out;
    }
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        return run(ctx, inputs, &incremental, out, changed);
    }
    void resultMixed(const StrandsPtr& made, const StrandsPtr& mixed) const override { longest_.mixed(made, mixed); }

private:
    LongestKept longest_;  // the longest strand its fields read for the last result

    // In full, or (with `incremental`) only the strands the input changed in, into the last
    // result's copy; false when that cannot be done.
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        const StrandsPtr in = requireStrands(inputs, 0, op::kNoise);
        // An amplitude of 0 (a number: a field plugged in multiplies it) moves nothing: the strands go
        // on as they came (a feather design's ruffle, off).
        if (params().has("amplitude")) {
            const ParamValue amplitude = params().get("amplitude");
            if (std::holds_alternative<double>(amplitude) && std::get<double>(amplitude) == 0.0) {
                if (incremental) return false;  // (in full: as cheap)
                *result = Value(in);
                return true;
            }
        }
        const ScalarField amplitudeField(params(), "amplitude", scalpOf(ctx));
        amplitudeField.validate(*in);
        const ScalarField fractionField(params(), "fraction", scalpOf(ctx));
        fractionField.validate(*in);
        const ScalarField frequencyField(params(), "frequency", scalpOf(ctx));
        frequencyField.validate(*in);
        const float frequency = static_cast<float>(params().getDouble("frequency"));
        const bool strandSpace = params().getString("coherence") != "world";
        const bool kinky = params().getString("mode") == "kinky";

        const StrandChanges* changes = nullptr;
        StrandsPtr last;  // the last result, to make again only the strands the input changed in
        if (incremental) {
            // (Some strands recounted before it: the last result's points laid out as the input is now.)
            changes = someStrandsChangedOrRecounted(*incremental, 0);
            last = changes ? previousStrandsFor(*incremental, *in, *changes) : nullptr;
            if (!last || !longest_.local(last, {&amplitudeField, &fractionField, &frequencyField})) return false;
            if (changes->none()) {  // the same strands in: the same result
                *result = last;
                *changed = *changes;
                return true;
            }
        }
        // Smooth noise is read at the strand's points: the octaves finer than they draw fade out, so
        // a frequency too high for the segments straightens the hair (look.slang noiseStrand). Say so,
        // and how many segments draw it, once the base octave has lost a quarter of its waves on a
        // strand. (Kinky noise draws its knots `frequency` apart itself: nothing to fade.)
        if (!kinky && !last && !gpu::mappedParam(params(), "frequency") && frequency > 0.0f &&
            !(amplitudeField.isConstant() && amplitudeField.maximum() == 0.0f)) {
            const NoiseFade fade = noiseFade(*in, frequency, !strandSpace || (nodeVersion() >= 3 && !gpu::noisePerStrand(params())));
            if (fade.faded > 0) {
                char text[320];
                std::snprintf(text, sizeof text,
                              "frequency %g is finer than the segments draw on %zu of %zu strands: the noise fades there "
                              "and the hair straightens; give Resample %zu segments or more, or lower the frequency",
                              static_cast<double>(frequency), fade.faded, fade.strands, fade.segmentsNeeded);
                ctx.note(text);
            }
        }
        // look.slang's NoiseCS, the GPU preview's own (look_cpu.h): in full, or the strands the input
        // changed in, into the last result's copy.
        StrandsPtr out;
        gpu::StageParamReader reader(params(), "");
        reader.nodeVersion = nodeVersion();  // (its profiles by arc length from its version on)
        // Coherence clump: each strand draws by its clump's key (strand space, the clumps' own noise).
        std::shared_ptr<const std::vector<std::uint64_t>> keys;
        if (params().getString("coherence") == "clump") {
            const std::string channel = params().getString("clumpChannel");
            keys = gpu::clumpDrawKeys(*in, channel);
            if (!keys) ctx.note("no '" + channel + "' channel to find the clumps (a Clump before it writes one): each strand its own noise");
        }
        auto inputsFor = [&](const std::vector<std::uint32_t>* which) {
            gpu::StageInputs inputs;
            if (keys && !which) inputs.drawKeys = keys;
            if (keys && which) {
                auto listed = std::make_shared<std::vector<std::uint64_t>>(which->size());
                for (std::size_t k = 0; k < which->size(); ++k) (*listed)[k] = (*keys)[(*which)[k]];
                inputs.drawKeys = std::move(listed);
            }
            return inputs;
        };
        if (!last) {
            out = gpu::runStage(gpu::StageKind::Noise, reader, in, scalpOf(ctx), inputsFor(nullptr));
        } else {
            auto made = std::make_shared<StrandSet>(*in);
            if (!pointsOfLast(*made, last, *incremental, *changes)) return false;  // the strands left alone, as they were made
            gpu::runStageOnStrands(gpu::StageKind::Noise, reader, in, changes->strands, scalpOf(ctx), *made,
                                   inputsFor(&changes->strands));
            *changed = *changes;
            out = made;
        }
        longest_.made(out, {&amplitudeField, &fractionField, &frequencyField});
        *result = out;
        return true;
    }
};

// Writes a per-strand channel, read downstream through attribute maps (and by
// renderers): a number, or any map read once (texture, painted color set, painted
// guide map, an expression: fit(rand, 0.2, 0.8) for a random value per strand): paint
// one mask, drive clump, length and noise from it.
class AttributeOp : public Operator {
public:
    std::string typeName() const override { return op::kAttribute; }
    std::string category() const override { return "utility"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Strands}}; }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"name", std::string("attr"),
                      "The attribute's name: the per-strand channel this node writes (an attribute map, an expression, "
                      "a renderer reads it by name; a name made upstream is overwritten)"}
                .writesChannel(),
            ParamSpec{"value", 1.0,
                      "The value per strand (mappable: a number, a map, or an expression such as fit(rand, 0.2, 0.8) for "
                      "a random value per strand)"}
                .soft(0, 1),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        Value out;
        run(ctx, inputs, nullptr, &out, nullptr);
        return out;
    }
    // Each strand's value comes from that strand alone: read again for the strands the input
    // changed in (their channels or points may have), the last result's for every other strand.
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        return run(ctx, inputs, &incremental, out, changed);
    }

private:
    // In full, or (with `incremental`) only the strands the input changed in, into the last
    // result's copy; false when that cannot be done.
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        const StrandsPtr in = requireStrands(inputs, 0, op::kAttribute);
        const std::string name = params().getString("name");
        if (name.empty()) throw GraphError("Attribute: channel name is empty");
        const StrandChanges* changes = nullptr;
        StrandsPtr last;  // the last result, to make again only the strands the input changed in
        if (incremental) {
            changes = someStrandsChanged(*incremental, 0);
            last = changes ? previousStrandsFor(*incremental, *in) : nullptr;
            if (!last) return false;
        }
        const ScalarField field(params(), "value", scalpOf(ctx));
        field.validate(*in);
        if (last && !field.strandLocal()) return false;
        if (last && changes->none()) {  // the same strands in: the same result
            *result = last;
            *changed = *changes;
            return true;
        }
        auto out = std::make_shared<StrandSet>(*in);
        if (field.isConstant()) {
            out->addStrandChannel(name, field.at(*in, 0));
            if (last) *changed = *changes;
            *result = StrandsPtr(out);
            return true;
        }
        std::vector<float>& channel = out->addStrandChannel(name, 0.0f);
        if (last) {
            // Each strand made again reads the set a full evaluation reads (its own entry of
            // the channel not written yet); then the last result's values for the rest.
            const std::vector<std::uint32_t>& strands = changes->strands;
            std::vector<float> made(strands.size());
            parallelFor(0, strands.size(), [&](std::size_t k) { made[k] = field.at(*out, strands[k]); }, 128);
            std::vector<float>* kept = out->copyStrandChannelFrom(name, *last);
            if (!kept) return false;
            for (std::size_t k = 0; k < strands.size(); ++k) (*kept)[strands[k]] = made[k];
            *changed = *changes;
        } else {
            parallelFor(0, out->strandCount(), [&](std::size_t s) { channel[s] = field.at(*out, s); });
        }
        *result = StrandsPtr(out);
        return true;
    }
};

// Where two sub-grooms meet, each strand within `blend` of the other side's
// roots leans toward the shape of its nearest strands there (of the other side's core strands,
// preview_core.h: the same at every preview density; root-relative, resampled to its own point
// count): halfway at the seam, so both sides meet in the same shape, fading to its own shape at
// `blend`. Writes into `out`. `keep` (Merge's version 2): each strand keeps its length, the other
// side's shape scaled to it and the blended strand walked again from its root at its own segments'
// lengths; and the strands are matched where their roots sit on the rest scalp (CageBinding; a
// scalp deforming moves no match). Before: toward the other's shape at its length (a short strand
// beside long ones stretched), matched by where the roots are now.
// Whether every strand of `set` grows on `scalp`: its first point where the scalp puts its root now
// (a strand grown on another scalp, an add_scalp piece's, names a face of its own mesh: its root
// read on this one lands elsewhere).
static bool rootedOn(const StrandSet& set, const ScalpMesh& scalp) {
    for (std::size_t s = 0; s < set.strandCount(); ++s) {
        if (set.strandPointCount(s) == 0) continue;
        const StrandRoot& root = set.roots()[s];
        if (!scalp.contains(root)) return false;
        const Vec3f at = set.strandPoints(s)[0], here = scalp.position(root);
        const float scale = 1.0f + std::max({std::abs(at.x), std::abs(at.y), std::abs(at.z)});
        if (!((here - at).length() <= 1e-3f * scale)) return false;
    }
    return true;
}

void matchAcrossSeam(const StrandSet& own, const StrandSet& other, float blend, float match, StrandSet& out,
                     const ScalpMesh* scalp = nullptr, bool keep = false) {
    // At rest only when both sides grow on the scalp (both matched the same way); else by where the
    // roots are now, as before version 2.
    const bool atRest = keep && scalp && rootedOn(own, *scalp) && rootedOn(other, *scalp);
    const CageBinding binding(atRest ? scalp : nullptr);
    auto rootOf = [&](const StrandSet& set, std::size_t s) {
        const Vec3f at = set.strandPoints(s)[0];
        return atRest ? binding.stablePosition(set.roots()[s], at) : at;
    };
    // The other side's core strands with a shape to lean toward (2 points or more), by their roots.
    std::vector<Vec3f> otherRoots;
    std::vector<std::size_t> shaped;
    const PreviewCore core(other);
    for (std::size_t s = 0; s < other.strandCount(); ++s) {
        if (other.strandPointCount(s) < 2 || !core.core(s)) continue;
        otherRoots.push_back(rootOf(other, s));
        shaped.push_back(s);
    }
    const PointIndex index(otherRoots);
    constexpr std::size_t kNear = 4;
    parallelFor(0, own.strandCount(), [&](std::size_t s) {
        const std::size_t n = own.strandPointCount(s);
        if (n < 2) return;
        const Vec3f* pts = own.strandPoints(s);
        std::size_t near[kNear];
        float d2[kNear];
        const std::size_t found = index.kNearest(rootOf(own, s), kNear, near, d2);
        if (found == 0) return;
        const float d = std::sqrt(d2[0]);
        if (d >= blend) return;
        const float t = 1.0f - d / blend;
        const float w = 0.5f * match * t * t * (3.0f - 2.0f * t);  // smooth: half at the seam
        thread_local std::vector<Vec3f> shape, resampled;  // scratch, reused across strands
        shape.assign(n, Vec3f{});
        resampled.resize(n);
        float total = 0.0f;
        const float ownLength = keep ? arcLength(pts, n) : 0.0f;
        for (std::size_t k = 0; k < found; ++k) {
            const std::size_t j = shaped[near[k]];
            const std::size_t m = other.strandPointCount(j);
            const float wk = 1.0f / (d2[k] + 1e-4f * blend * blend);
            resampleByArcLengthInto(other.strandPoints(j), m, resampled.data(), n);
            // (keep: its shape at this strand's length)
            const float otherLength = keep ? arcLength(other.strandPoints(j), m) : 0.0f;
            const float scale = keep && otherLength > 0.0f ? ownLength / otherLength : 1.0f;
            for (std::size_t p = 0; p < n; ++p) shape[p] += (resampled[p] - resampled[0]) * (wk * scale);
            total += wk;
        }
        if (total <= 0.0f) return;
        Vec3f* dst = out.strandPoints(s);
        for (std::size_t p = 1; p < n; ++p) {
            const Vec3f target = pts[0] + shape[p] / total;
            dst[p] = pts[p] + (target - pts[p]) * w;
        }
        if (keep) {  // walked again from the root, each segment its own length along its blended way
            Vec3f at = pts[0], before = pts[0];
            for (std::size_t p = 1; p < n; ++p) {
                const Vec3f way = dst[p] - before;
                before = dst[p];
                const float len = (pts[p] - pts[p - 1]).length(), l = way.length();
                at = at + (l > 1e-12f ? way * (len / l) : (pts[p] - pts[p - 1]));
                dst[p] = at;
            }
        }
    });
}

// Channels numbering groups of strands (-1: none), which every Clump, Braid and
// Propagate (its feathers) in parallel branches counts from 0: Merge numbers b's
// groups on from a's, so two merged looks' clumps, braids and feathers stay apart.
constexpr const char* kGroupIdChannels[] = {kClumpIdChannel, "braidId", kFeatherChannel, kParentIdChannel};

// Makes b's strand IDs unique against a's (and b's own earlier ones): an ID
// already taken is rehashed until it is new, deterministically, so two
// Scatters with the same seed still give strands of their own. IDs that do
// not collide stay as they are. Returns old -> new for the IDs changed.
std::unordered_map<StrandId, StrandId> makeIdsUnique(const StrandSet& a, StrandSet& b) {
    // The IDs taken, in one flat table (open addressing, at most half full: every ID either side
    // adds fits), 0 apart as the empty slot's mark; a node per ID cost most of a Merge's time.
    class Taken {
    public:
        explicit Taken(std::size_t most) {
            std::size_t size = 16;
            while (size < 2 * most) size <<= 1;
            slots_.assign(size, 0);
            mask_ = size - 1;
        }
        bool insert(StrandId id) {
            if (id == 0) return !std::exchange(zero_, true);
            for (std::size_t i = static_cast<std::size_t>(hash64(id)) & mask_;; i = (i + 1) & mask_) {
                if (slots_[i] == id) return false;
                if (slots_[i] == 0) {
                    slots_[i] = id;
                    return true;
                }
            }
        }

    private:
        std::vector<StrandId> slots_;
        std::size_t mask_ = 0;
        bool zero_ = false;
    };
    std::unordered_map<StrandId, StrandId> renamed;
    Taken taken(a.strandCount() + b.strandCount());
    for (const StrandId id : a.ids()) taken.insert(id);
    for (std::size_t s = 0; s < b.strandCount(); ++s) {
        const StrandId id = b.ids()[s];
        if (taken.insert(id)) continue;
        StrandId fresh = id;
        do {
            fresh = hashCombine(fresh, 0x9E3779B97F4A7C15ull);
        } while (!taken.insert(fresh));
        b.mutableIds()[s] = fresh;
        renamed.emplace(id, fresh);
    }
    return renamed;
}


bool hasAll(const StrandSet& s, bool perPoint) {
    for (const char* name : kColorChannels) {
        if (!(perPoint ? s.pointChannel(name) : s.strandChannel(name))) return false;
    }
    return true;
}

// A strand's color on a side of a Merge or Blend: its HairColor RGB, else its melanin's
// color, else HairColor's default look.
// Its channels are looked up once, then read per strand.
class SideColor {
public:
    SideColor() = default;
    explicit SideColor(const StrandSet& side) {
        if (hasAll(side, false)) {
            for (int k = 0; k < 3; ++k) rgb_[k] = side.strandChannel(kColorChannels[k]);
            return;
        }
        melanin_ = side.strandChannel(kMelaninChannel);
        redness_ = side.strandChannel(kMelaninRednessChannel);
    }
    std::array<float, 3> operator()(std::size_t s) const {
        if (rgb_[0]) return {(*rgb_[0])[s], (*rgb_[1])[s], (*rgb_[2])[s]};
        if (!melanin_) return defaultHairColor();
        return melaninColor((*melanin_)[s], redness_ ? (*redness_)[s] : kDefaultMelaninRedness);
    }

private:
    std::array<const std::vector<float>*, 3> rgb_{};
    const std::vector<float>* melanin_ = nullptr;
    const std::vector<float>* redness_ = nullptr;
};

// HairColor's pigment channels with the values of HairColor's default look.
constexpr std::pair<const char*, float> kPigmentDefaults[] = {{kMelaninChannel, kDefaultMelanin},
                                                              {kMelaninRednessChannel, kDefaultMelaninRedness}};

// The value of look channel `name` (kLookChannels) on a strand of a side that lacks it, when
// `other` has it: HairColor's default pigment, else the value `other` added it with (what
// strands without it take when merged in).
float missingLookValue(const std::string& name, const StrandSet& other) {
    for (const auto& [pigment, value] : kPigmentDefaults) {
        if (name == pigment) return value;
    }
    return other.strandChannelDefault(name);
}

// Where only one side of a Merge has HairColor's channels, the other side's
// strands get HairColor's default look (or their own melanin's color), not
// the zero that would export as black; per-point colors on one side only get
// each of the other side's strands' color along it (StrandSet::append already
// spreads a side's own per-strand RGB along its points; this also covers a
// side colored by melanin alone). `out` is a then b.
void fillMissingColor(const StrandSet& a, const StrandSet& b, StrandSet& out) {
    const std::size_t strands[2] = {0, a.strandCount()}, points[2] = {0, a.pointCount()};
    const StrandSet* sides[2] = {&a, &b};
    for (int side = 0; side < 2; ++side) {
        const StrandSet& own = *sides[side];
        const StrandSet& other = *sides[1 - side];
        const std::size_t first = strands[side], count = own.strandCount();
        for (const auto& [name, value] : kPigmentDefaults) {
            if (own.strandChannel(name) || !other.strandChannel(name)) continue;
            std::vector<float>& values = *out.mutableStrandChannel(name);
            std::fill(values.begin() + first, values.begin() + first + count, value);
        }
        const SideColor sideColor(own);
        if (!hasAll(own, false) && hasAll(other, false)) {
            std::array<std::vector<float>*, 3> rgb{};
            for (int k = 0; k < 3; ++k) rgb[k] = out.mutableStrandChannel(kColorChannels[k]);
            for (std::size_t s = 0; s < count; ++s) {
                const std::array<float, 3> c = sideColor(s);
                for (int k = 0; k < 3; ++k) (*rgb[k])[first + s] = c[k];
            }
        }
        if (!hasAll(own, true) && hasAll(other, true)) {
            std::array<std::vector<float>*, 3> rgb{};
            for (int k = 0; k < 3; ++k) rgb[k] = out.mutablePointChannel(kColorChannels[k]);
            for (std::size_t s = 0; s < count; ++s) {
                const std::array<float, 3> c = sideColor(s);
                const std::size_t begin = points[side] + own.strandBegin(s), end = begin + own.strandPointCount(s);
                for (int k = 0; k < 3; ++k) std::fill(rgb[k]->begin() + begin, rgb[k]->begin() + end, c[k]);
            }
        }
    }
}

bool sameInstance(const InstanceSet& x, const InstanceSet::Instance& i, const InstanceSet& y,
                  const InstanceSet::Instance& j) {
    auto name = [](const InstanceSet& set, std::uint32_t p) {
        return p < set.prototypes.size() ? set.prototypes[p] : std::string();
    };
    return i.id == j.id && i.strand == j.strand && name(x, i.prototype) == name(y, j.prototype) && i.t == j.t &&
           i.orient == j.orient && i.direction == j.direction && i.spin == j.spin && i.tiltX == j.tiltX &&
           i.tiltZ == j.tiltZ && i.scale == j.scale &&
           i.offset == j.offset;
}

// Both sides' instances, once: an Instance node upstream of both sides (its
// instances the same set, or the start of both, as each Instance node adds
// to the ones before it) is not doubled. b's instances follow its renamed strands.
std::shared_ptr<const InstanceSet> mergeInstances(const std::shared_ptr<const InstanceSet>& a,
                                                  const std::shared_ptr<const InstanceSet>& b,
                                                  const std::unordered_map<StrandId, StrandId>& renamed) {
    if (!b || b == a) return a;
    std::size_t shared = 0;
    if (a) {
        const std::size_t most = std::min(a->size(), b->size());
        while (shared < most && sameInstance(*a, a->instances[shared], *b, b->instances[shared])) ++shared;
    }
    InstanceSet added;
    added.prototypes = b->prototypes;
    added.instances.assign(b->instances.begin() + static_cast<std::ptrdiff_t>(shared), b->instances.end());
    for (InstanceSet::Instance& i : added.instances) {
        auto it = renamed.find(i.strand);
        if (it != renamed.end()) i.strand = it->second;
    }
    if (added.empty()) return a;
    auto merged = std::make_shared<InstanceSet>(a ? *a : InstanceSet{});
    merged->append(added);
    return merged;
}

// Concatenates two strand sets with their channels (a channel only one side
// has takes its default on the other side's strands), optionally blending
// their shapes where they meet so there is no seam. b's strands get IDs of
// their own where a has them already, its clumps and braids are numbered
// after a's, and HairColor's channels on one side only get HairColor's
// default look on the other. Instances and cards both sides have from one
// node upstream are kept once.
class MergeOp : public Operator {
public:
    std::string typeName() const override { return op::kMerge; }
    // 2: blended at the seam, each strand keeps its length and strands match where their roots sit
    // on the rest scalp (matchAcrossSeam's keep); before, they took the other side's length.
    int version() const override { return 2; }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }  // (the seam's roots at rest)
    bool carriesChannels(std::size_t) const override { return true; }
    std::string category() const override { return "utility"; }
    // a and b, and more sides on c and d, each merged on in turn (the seam's blend between the
    // strands so far and the next side).
    std::vector<PortSpec> inputs() const override {
        return {{"a", PortType::Strands}, {"b", PortType::Strands, true}, {"c", PortType::Strands, true}, {"d", PortType::Strands, true}};
    }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"seamWidth", 0.0, "Where a and b meet, strands this close to the other side take on its shape, "
                                    "meeting halfway at the seam (0: no blending; nothing on b: a passes through)", "length"}
                .soft(0, 2)
                .renamed("blend"),
            ParamSpec{"strength", 1.0, "How far the shapes meet at the seam, 0-1", "fraction"}.range(0, 1).adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        StrandsPtr merged = requireStrands(inputs, 0, op::kMerge);
        for (std::size_t side = 1; side < inputs.size() && side < 4; ++side) merged = mergeTwo(ctx, merged, valueAs<StrandsPtr>(inputs[side]));
        return merged;
    }
    // a with b merged on (nothing on b: a as it came).
    StrandsPtr mergeTwo(const EvalContext& ctx, const StrandsPtr& a, const StrandsPtr& b) const {
        if (!b || b->empty()) return a;
        const bool keep = nodeVersion() >= 2;
        const ScalpMesh* scalp = keep ? scalpOf(ctx) : nullptr;
        const float blend = static_cast<float>(params().getDouble("seamWidth"));
        const float match = static_cast<float>(params().getDouble("strength"));
        auto out = std::make_shared<StrandSet>(*a);
        auto bOut = std::make_shared<StrandSet>(*b);  // shares b's arrays until written
        if (blend > 0.0f && match > 0.0f && !a->empty()) {
            // Both sides lean toward the other as it was (not as already blended).
            matchAcrossSeam(*a, *b, blend, match, *out, scalp, keep);
            matchAcrossSeam(*b, *a, blend, match, *bOut, scalp, keep);
        }
        const auto renamed = makeIdsUnique(*a, *bOut);
        offsetGroupIds(*a, *bOut);
        out->append(*bOut);  // both sides' channels
        fillMissingColor(*a, *bOut, *out);
        out->setInstances(mergeInstances(a->instances(), b->instances(), renamed));
        for (const auto& layer : b->cardLayers()) {  // a Cards node upstream of both sides: once
            const auto& have = out->cardLayers();
            if (std::find(have.begin(), have.end(), layer) == have.end()) out->addCardLayer(layer);
        }
        for (const auto& layer : b->featherLayers()) {  // likewise a Propagate node upstream of both
            const auto& have = out->featherLayers();
            if (std::find(have.begin(), have.end(), layer) == have.end()) out->addFeatherLayer(layer);
        }
        return StrandsPtr(out);
    }
    // Without a seam to blend each merged strand is its side's strand alone (its IDs, renamed or
    // not, stay with the IDs; b's groups numbered on from a's highest, which stays while a's
    // changed strands keep their groups): a's changed strands and b's after a's count, merged
    // again on their own and written over the last result's.
    bool evaluateIncremental(const EvalContext&, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* result, StrandChanges* changed) const override {
        const StrandsPtr a = requireStrands(inputs, 0, op::kMerge);
        const StrandsPtr b = valueAs<StrandsPtr>(inputs.at(1));
        // (More sides on c or d: in full.)
        for (std::size_t side = 2; side < inputs.size(); ++side) {
            if (const StrandsPtr more = valueAs<StrandsPtr>(inputs[side]); more && !more->empty()) return false;
        }
        if (!b || b->empty() || a->empty()) return false;  // a handed on: the graph passes its changes on
        const float blend = static_cast<float>(params().getDouble("seamWidth"));
        const float match = static_cast<float>(params().getDouble("strength"));
        if (blend > 0.0f && match > 0.0f) return false;
        const StrandChanges* changesA = someStrandsChanged(incremental, 0);
        const StrandChanges* changesB = someStrandsChanged(incremental, 1);
        const StrandsPtr last = valueAs<StrandsPtr>(incremental.previous);
        if (!last || last->strandCount() != a->strandCount() + b->strandCount() ||
            last->pointCount() != a->pointCount() + b->pointCount()) {
            return false;
        }
        // Only widths or channels changed on a side (a Width or HairColor edit on a branch), the
        // other as it was or so too: the last result's points, each changed side's widths and
        // channels written over its range.
        if (inputPointsKept(incremental, 0) && inputPointsKept(incremental, 1) &&
            (!inputUnchanged(incremental, 0) || !inputUnchanged(incremental, 1))) {
            if (StrandsPtr made = attributesOver(*a, *b, last, !inputUnchanged(incremental, 0), !inputUnchanged(incremental, 1))) {
                *result = std::move(made);
                *changed = StrandChanges{};
                return true;
            }
        }
        // One side made anew (a branch evaluated in full: a whisker group's guides edited) while the
        // other's changes are known: that side's every strand, when it holds the strands it held
        // (each strand's IDs, roots and point count, its channels and their defaults, no instances,
        // cards or feathers of its own), so the nodes after go on incrementally.
        StrandChanges wholeA, wholeB;
        if (!changesA && changesB && sameLayoutAs(*a, *last, 0, 0, true)) {
            wholeA = everyStrand(a->strandCount());
            changesA = &wholeA;
        } else if (changesA && !changesB && sameLayoutAs(*b, *last, a->strandCount(), a->pointCount(), false)) {
            wholeB = everyStrand(b->strandCount());
            changesB = &wholeB;
        }
        if (!changesA || !changesB) return false;
        // A side made anew holding most strands: no faster than the full merge.
        if ((changesA == &wholeA || changesB == &wholeB) &&
            2 * (changesA->strands.size() + changesB->strands.size()) > last->strandCount()) {
            return false;
        }
        if (changesA->none() && changesB->none()) {
            *result = last;
            *changed = StrandChanges::listed({});
            return true;
        }
        std::vector<std::size_t> pickA(changesA->strands.begin(), changesA->strands.end());
        std::vector<std::size_t> pickB(changesB->strands.begin(), changesB->strands.end());
        // b's groups go on from a's highest: a's changed strands keep their groups as merged before.
        for (const char* name : kGroupIdChannels) {
            const std::vector<float>* mine = a->strandChannel(name);
            const std::vector<float>* before = last->strandChannel(name);
            if (!mine || !b->strandChannel(name)) continue;
            if (!before) return false;
            for (const std::size_t s : pickA) {
                if (std::memcmp(&(*mine)[s], &(*before)[s], sizeof(float)) != 0) return false;
            }
        }
        // The changed strands merged as the full merge merges them: b's groups numbered on from
        // all of a's, the colors one side lacks filled in the same way.
        const StrandSet someA = a->subset(pickA);
        StrandSet someB = b->subset(pickB);
        offsetGroupIds(*a, someB);
        StrandSet merged = someA;
        merged.append(someB);
        fillMissingColor(someA, someB, merged);
        std::vector<std::uint32_t> at;
        at.reserve(pickA.size() + pickB.size());
        at.insert(at.end(), changesA->strands.begin(), changesA->strands.end());
        for (const std::uint32_t s : changesB->strands) at.push_back(static_cast<std::uint32_t>(a->strandCount() + s));
        if (merged.strandChannelNames() != last->strandChannelNames() || merged.pointChannelNames() != last->pointChannelNames()) {
            return false;
        }
        auto out = copyOfLast(last, incremental);
        writeStrands(*out, merged, at);
        *result = StrandsPtr(out);
        *changed = StrandChanges::listed(std::move(at));
        return true;
    }

private:
    // The merge of a and b where each side holds the points it held when `last` was made
    // (StrandChanges::pointsKept), `changedA`/`changedB` its widths or channels changed: `last`'s
    // arrays, the changed sides' widths and channel values written over their ranges, as the full
    // merge lays them (a side's own values; b's groups numbered on from a's). Null where a changed
    // side lacks a channel the merge has (filled in from the other side's: the full merge's), or a's
    // groups changed (b's numbering would).
    static StrandsPtr attributesOver(const StrandSet& a, const StrandSet& b, const StrandsPtr& last, bool changedA, bool changedB) {
        const bool perPoint = a.widths().size() == a.pointCount() && b.widths().size() == b.pointCount() &&
                              last->widths().size() == last->pointCount();
        if (!perPoint) return nullptr;
        const std::vector<std::string> strandNames = last->strandChannelNames(), pointNames = last->pointChannelNames();
        auto holdsAll = [&](const StrandSet& side) {
            if (side.strandChannelNames() != strandNames || side.pointChannelNames() != pointNames) return false;
            for (const std::string& name : strandNames) {
                if (side.strandChannelDefault(name) != last->strandChannelDefault(name)) return false;
            }
            for (const std::string& name : pointNames) {
                if (side.pointChannelDefault(name) != last->pointChannelDefault(name)) return false;
            }
            return true;
        };
        if ((changedA && !holdsAll(a)) || (changedB && !holdsAll(b))) return nullptr;
        if (changedA) {
            for (const char* name : kGroupIdChannels) {
                const std::vector<float>* now = a.strandChannel(name);
                const std::vector<float>* before = last->strandChannel(name);
                if (now && (!before || std::memcmp(now->data(), before->data(), now->size() * sizeof(float)) != 0)) return nullptr;
            }
        }
        // b as the full merge appends it: its groups numbered on from a's.
        StrandSet bOut = b;
        if (changedB) offsetGroupIds(a, bOut);
        auto out = std::make_shared<StrandSet>(*last);
        std::vector<float>* widths = nullptr;
        std::map<std::string, std::vector<float>*> strandWritten, pointWritten;
        // `from` over `to` from element `at`, where it differs (each array taken for writing once).
        auto over = [](const std::vector<float>& from, std::size_t at, const std::vector<float>& before, const auto& writable) {
            if (from.empty() || std::memcmp(from.data(), before.data() + at, from.size() * sizeof(float)) == 0) return;
            std::vector<float>& to = writable();
            detail::copyBytesParallel(to.data() + at, from.data(), from.size() * sizeof(float));
        };
        const StrandSet* sides[2] = {&a, &bOut};
        const bool changedSide[2] = {changedA, changedB};
        const std::size_t firstStrand[2] = {0, a.strandCount()}, firstPoint[2] = {0, a.pointCount()};
        for (int side = 0; side < 2; ++side) {
            if (!changedSide[side]) continue;
            const StrandSet& own = *sides[side];
            over(own.widths(), firstPoint[side], last->widths(), [&]() -> std::vector<float>& {
                if (!widths) widths = &out->copyWidthsFrom(*last);
                return *widths;
            });
            for (const std::string& name : strandNames) {
                over(*own.strandChannel(name), firstStrand[side], *last->strandChannel(name), [&]() -> std::vector<float>& {
                    std::vector<float>*& to = strandWritten[name];
                    if (!to) to = out->copyStrandChannelFrom(name, *last);
                    return *to;
                });
            }
            for (const std::string& name : pointNames) {
                over(*own.pointChannel(name), firstPoint[side], *last->pointChannel(name), [&]() -> std::vector<float>& {
                    std::vector<float>*& to = pointWritten[name];
                    if (!to) to = out->copyPointChannelFrom(name, *last);
                    return *to;
                });
            }
        }
        return out;
    }
    static StrandChanges everyStrand(std::size_t count) {
        std::vector<std::uint32_t> all(count);
        for (std::size_t s = 0; s < count; ++s) all[s] = static_cast<std::uint32_t>(s);
        return StrandChanges::listed(std::move(all));
    }
    // Whether `side` holds the strands `last` holds from strand `first` (point `firstPoint`) on, as
    // a merge of it would: the same IDs (b's: kept as they come, none renamed), roots and point
    // counts, the channels' defaults `last` has, no instances, card or feather layers of its own;
    // a's groups (kGroupIdChannels) as before, so b's numbered on from them stay.
    static bool sameLayoutAs(const StrandSet& side, const StrandSet& last, std::size_t first, std::size_t firstPoint, bool isA) {
        const std::size_t n = side.strandCount();
        if (first + n > last.strandCount() || (side.instances() && !side.instances()->empty()) || !side.cardLayers().empty() ||
            !side.featherLayers().empty()) {
            return false;
        }
        if (n == 0) return true;
        if (std::memcmp(side.ids().data(), last.ids().data() + first, n * sizeof(StrandId)) != 0 ||
            std::memcmp(side.roots().data(), last.roots().data() + first, n * sizeof(StrandRoot)) != 0) {
            return false;
        }
        const std::vector<std::size_t>& mine = side.offsets();
        const std::vector<std::size_t>& theirs = last.offsets();
        for (std::size_t s = 0; s <= n; ++s) {
            if (theirs[first + s] - firstPoint != mine[s]) return false;
        }
        for (const std::string& name : side.strandChannelNames()) {
            if (!last.strandChannel(name) || last.strandChannelDefault(name) != side.strandChannelDefault(name)) return false;
        }
        for (const std::string& name : side.pointChannelNames()) {
            if (!last.pointChannel(name) || last.pointChannelDefault(name) != side.pointChannelDefault(name)) return false;
        }
        if (isA) {
            for (const char* name : kGroupIdChannels) {
                const std::vector<float>* now = side.strandChannel(name);
                const std::vector<float>* before = last.strandChannel(name);
                if (!now) continue;
                if (!before || std::memcmp(now->data(), before->data(), n * sizeof(float)) != 0) return false;
            }
        }
        return true;
    }
};

// Passes one of two strand sets through, by index (variants, A/B looks).
class SwitchOp : public Operator {
public:
    std::string typeName() const override { return op::kSwitch; }
    bool carriesChannels(std::size_t slot) const override { return inputActive(slot); }
    std::string category() const override { return "utility"; }
    std::vector<PortSpec> inputs() const override {
        return {{"a", PortType::Strands, true}, {"b", PortType::Strands, true}};
    }
    std::vector<ParamSpec> paramSpecs() const override {
        return {ParamSpec{"index", std::int64_t{0}, "0: pass a, 1: pass b"}.soft(0, 1)};
    }
    bool inputActive(std::size_t slot) const override {
        return slot == (params().getInt("index") == 0 ? 0u : 1u);
    }

    Value evaluate(const EvalContext&, const std::vector<Value>& inputs) const override {
        const std::size_t slot = params().getInt("index") == 0 ? 0 : 1;
        StrandsPtr picked = valueAs<StrandsPtr>(inputs.at(slot));
        if (!picked) throw GraphError(std::string("Switch: input ") + (slot == 0 ? "a" : "b") + " not connected");
        return picked;
    }
    // The same index as for the last result (the node's own key): the picked input, changed as
    // it changed.
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* result, StrandChanges* changed) const override {
        const std::size_t slot = params().getInt("index") == 0 ? 0 : 1;
        if (slot >= incremental.inputs.size() || !incremental.inputs[slot]) return false;
        *result = evaluate(ctx, inputs);
        *changed = *incremental.inputs[slot];
        return true;
    }
};

// Two looks of the same strands mixed, e.g. dry (a) and wet (b): each point
// moves from a toward b by `mix` (mappable, per point, or a Control node for
// a keyable slider) times profile (along the length: wet ends, dry roots).
// Widths blend too, and with `include` shapeAndLook (the default) so does the
// look, as a lerp by the same weights: HairColor's RGB per point (whenever a
// side has per-point colors or the weight varies along the strands, so a
// painted per-point amount or a profile shows in the color), its per-strand
// RGB and the other look channels (kLookChannels) by the strand's mean weight
// along it. A side without HairColor's channels counts as its melanin's color
// or HairColor's default look, as in Merge. IDs and every other channel come
// from a. Both inputs must hold the same strands, so branch them after one
// Interpolate (or any shared node).
class BlendOp : public Operator {
public:
    std::string typeName() const override { return op::kBlend; }
    std::string category() const override { return "utility"; }
    // 2: keepLength on by default (nodes saved before keep blending points: ParamSpec::formerDefault).
    // 3: keepLength gives a look back to the bit only where the whole strand is at 0 or at 1, not
    // point by point (a profile reaching 0 or 1 partway jumped there: look.slang BlendCS); and its
    // profile by arc length, each point's share of its strand's length (before: by point index).
    int version() const override { return 3; }
    std::vector<PortSpec> inputs() const override { return {{"a", PortType::Strands}, {"b", PortType::Strands}}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            // 1 by default: a plugged mask multiplies it, so the mask alone is the mix (0.5 halved it)
            ParamSpec{"mix", 1.0, "0: a, 1: b (mappable, per point; in chance mode each strand's chance of being b)",
                      "fraction"}
                .soft(0, 1),
            {"mode", std::string("mix"),
             "mix: every strand between a and b by the mix; chance: each strand all a or all b, the mix (at its "
             "root) its chance of being b, e.g. strands of another color scattered in by a map",
             "", {"mix", "chance"}},
            notAnimatable({"seed", std::int64_t{0}, "Which strands chance mode picks"}).adv().when("mode", {"chance"}),
            {"profile", Ramp::constant(1.0f), "Mix along the length, root to tip (chance mode: along the strands picked)"},
            ParamSpec{"keepLength", true, "Blend each segment's way and length from the root, so a strand midway between a "
                                          "curly look and a straight one keeps its length (off: its points blended, "
                                          "which pulls such a strand in)"}
                .adv()
                .formerDefault(2, false),
            ParamSpec{"include", std::string("shapeAndLook"),
             "What moves toward b: the shape (points, widths) and the look (HairColor's color, melanin, redness, "
             "roughness), or the shape alone; IDs and other channels always stay a's",
             "", {"shapeAndLook", "shape"}}.adv(),
            ParamSpec{"mixChannel", std::string("blend"), "Per-strand channel receiving the mix, e.g. for the shader (empty: "
                                                          "none)"}
                .writesChannel(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        Value out;
        run(ctx, inputs, nullptr, &out, nullptr);
        return out;
    }
    // Each strand is mixed from its own a and b strands: the strands either side changed in are
    // mixed again (with a mix that reads each strand alone), the rest keep the last result's.
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        return run(ctx, inputs, &incremental, out, changed);
    }

private:
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        StrandsPtr a = requireStrands(inputs, 0, op::kBlend);
        StrandsPtr b = requireStrands(inputs, 1, op::kBlend);
        if (a->strandCount() != b->strandCount() || a->ids() != b->ids()) {
            throw GraphError("Blend: a and b must be the same strands (branch both from one node, e.g. Interpolate; "
                             "no Scatter, Length cut or Merge in between)");
        }
        // The same strands with points of their own (a Curl adding points to tight curls on one
        // side): each strand resampled by arc length to the more points either side has.
        bool layoutsDiffer = false;
        for (std::size_t s = 0; s < a->strandCount() && !layoutsDiffer; ++s) {
            layoutsDiffer = a->strandPointCount(s) != b->strandPointCount(s);
        }
        if (layoutsDiffer) {
            if (incremental) return false;
            std::vector<std::size_t> points(a->strandCount());
            for (std::size_t s = 0; s < points.size(); ++s) points[s] = std::max(a->strandPointCount(s), b->strandPointCount(s));
            a = resampleStrands(*a, points);
            b = resampleStrands(*b, points);
        }
        const ScalarField amount(params(), "mix", scalpOf(ctx));
        amount.validate(*a);
        // Chance: each strand a or b whole, b where its roll (by its ID) is under the mix at its root.
        const bool chance = params().getString("mode") == "chance";
        const bool perPoint = !chance && amount.perPoint();
        const std::uint64_t seed = static_cast<std::uint64_t>(params().getInt("seed"));
        const auto picked = [&](std::size_t s) {
            return unitFloat(hashCombine(a->ids()[s], seed ^ 0xB1E4Dull)) < std::clamp(amount.at(*a, s), 0.0f, 1.0f) ? 1.0f : 0.0f;
        };
        const Ramp ramp = params().getRamp("profile");
        const RampAlong profile(ramp, *a);
        const std::string channel = params().getString("mixChannel");
        const bool look = params().getString("include") != "shape";

        // Incrementally: the strands either side changed in, into the last result's copy.
        StrandsPtr last;
        std::vector<std::uint32_t> remade;
        if (incremental) {
            const StrandChanges* changesA = someStrandsChanged(*incremental, 0);
            const StrandChanges* changesB = someStrandsChanged(*incremental, 1);
            last = changesA && changesB ? previousStrandsFor(*incremental, *a) : nullptr;
            if (!last || !amount.strandLocal()) return false;
            std::set_union(changesA->strands.begin(), changesA->strands.end(), changesB->strands.begin(),
                           changesB->strands.end(), std::back_inserter(remade));
            if (remade.empty()) {
                *result = last;
                *changed = StrandChanges::listed({});
                return true;
            }
        }

        auto out = std::make_shared<StrandSet>(*a);
        // An array the mix writes: a's own copy (`own`: a has it) or a new one of `fallback`;
        // incrementally the last result's copy (null when it has none).
        auto writable = [&](bool point, const char* name, bool own, float fallback) -> std::vector<float>* {
            if (last) return point ? out->copyPointChannelFrom(name, *last) : out->copyStrandChannelFrom(name, *last);
            if (own) return point ? out->mutablePointChannel(name) : out->mutableStrandChannel(name);
            return point ? &out->addPointChannel(name, fallback) : &out->addStrandChannel(name, fallback);
        };
        std::vector<float>* amounts = channel.empty() ? nullptr : writable(false, channel.c_str(), false, 0.0f);
        if (last && !channel.empty() && !amounts) return false;
        const bool widths = a->widths().size() == a->pointCount() && b->widths().size() == b->pointCount();
        std::vector<float>& outWidths = last ? widthsOfLast(*out, last, *incremental) : out->mutableWidths();
        if (last) positionsOfLast(*out, last, *incremental);
        const bool flat = std::all_of(ramp.keys.begin(), ramp.keys.end(),
                                      [&](const auto& key) { return key.second == ramp.keys.front().second; });
        const LookMix mix = look ? LookMix(*a, *b, perPoint || !flat, writable) : LookMix();
        if (!mix.complete) return false;
        // The points on the CPU engine (look.slang BlendCS, look b handed in); the widths and the
        // look mixed below by the same weights.
        gpu::StageInputs with;
        with.blendWith = b;
        // Chance: the stage mixes by each strand's pick (0 or 1), handed in as a channel of a's copy.
        StrandsPtr stageIn = a;
        ParamSet stageParams = params();
        if (chance) {
            static const char* kPick = "_blendPick";
            auto withPicks = std::make_shared<StrandSet>(*a);
            std::vector<float>& picks = withPicks->addStrandChannel(kPick, 0.0f);
            parallelFor(0, a->strandCount(), [&](std::size_t s) { picks[s] = picked(s); });
            MapRef ref;
            ref.source = MapRef::Source::Attribute;
            ref.name = kPick;
            stageParams.set("mode", std::string("mix"));
            stageParams.set("mix", ref);
            stageParams.setField("mix", nullptr);
            stageIn = withPicks;
        }
        gpu::StageParamReader reader(stageParams, "");
        reader.nodeVersion = nodeVersion();  // (version 2: keepLength snaps each point at 0 or 1)
        if (last) {
            gpu::runStageOnStrands(gpu::StageKind::Blend, reader, stageIn, remade, scalpOf(ctx), *out, std::move(with));
        } else {
            gpu::runStageInto(gpu::StageKind::Blend, reader, stageIn, scalpOf(ctx), *out, std::move(with));
        }
        auto blendStrand = [&](std::size_t s) {
            if (last) {  // made again from a's strand, as a full evaluation's copy of a starts it
                if (outWidths.size() == a->widths().size()) {
                    const auto begin = static_cast<std::ptrdiff_t>(a->strandBegin(s));
                    const auto end = begin + static_cast<std::ptrdiff_t>(a->strandPointCount(s));
                    std::copy(a->widths().begin() + begin, a->widths().begin() + end, outWidths.begin() + begin);
                }
            }
            const float w = chance ? picked(s) : std::clamp(amount.at(*a, s), 0.0f, 1.0f);  // per point: the root's, for the channel
            if (amounts) (*amounts)[s] = w;
            const std::size_t begin = out->strandBegin(s), n = out->strandPointCount(s);
            // Same totals, different split: the strand stays a's (shape and look).
            const bool same = begin == b->strandBegin(s) && n == b->strandPointCount(s);
            // (Version 3: the profile by the share of a's strand's length, as BlendCS reads it.)
            std::vector<float> shares;
            if (same && nodeVersion() >= 3) arcSharesOf(*a, s, shares);
            const auto weightAt = [&](std::size_t k) {
                if (!same) return 0.0f;
                const float along = shares.empty() ? profile(k, n) : ramp(shares[k]);
                return (perPoint ? std::clamp(amount.atPoint(*a, s, k), 0.0f, 1.0f) : w) * along;
            };
            float sum = 0.0f;
            if (same) {
                for (std::size_t k = 0; k < n; ++k) {
                    const float f = weightAt(k);
                    sum += f;
                    if (widths) {
                        float& width = outWidths[begin + k];
                        width += (b->widths()[begin + k] - width) * f;
                    }
                }
            }
            if (look) mix.strand(s, n > 0 ? sum / static_cast<float>(n) : 0.0f, begin, n, weightAt);
        };
        if (last) {
            forEachListed(remade, blendStrand);
            *changed = StrandChanges::listed(std::move(remade));
        } else {
            parallelFor(0, out->strandCount(), blendStrand);
        }
        *result = StrandsPtr(out);
        return true;
    }

    // Blend's look: where the mixed channels go in the output and where they come from.
    struct LookMix {
        bool rgb = false;                                // HairColor's per-strand RGB is mixed
        std::array<std::vector<float>*, 3> outRgb{};     // the output's per-strand RGB
        std::array<std::vector<float>*, 3> outPoints{};  // its per-point RGB (null: none)
        std::array<const std::vector<float>*, 3> aPoints{}, bPoints{};  // a side's own (null: its strand color)
        struct Channel {
            std::vector<float>* out;
            const std::vector<float>* a;  // null: the side lacks it and takes `aMissing`
            const std::vector<float>* b;
            float aMissing, bMissing;
        };
        std::vector<Channel> channels;  // the kLookChannels either side has
        SideColor aColor, bColor;       // each side's strand colors
        bool complete = true;           // every array to write was had (incrementally: the last result has each)

        LookMix() = default;
        // Sets up the output (a copy of a) to receive the mix, each array taken by
        // writable(point, name, own, fallback) (Blend::run): channels only b has are added with
        // b's default; per-point RGB when a side has it or `varies` (the weight changes along
        // the strands) and there is RGB to mix.
        template <class Writable>
        LookMix(const StrandSet& a, const StrandSet& b, bool varies, const Writable& writable) : aColor(a), bColor(b) {
            auto take = [&](bool point, const char* name, bool own, float fallback) {
                std::vector<float>* to = writable(point, name, own, fallback);
                complete = complete && to;
                return to;
            };
            const bool aRgb = hasAll(a, false), bRgb = hasAll(b, false);
            rgb = aRgb || bRgb;
            if (rgb) {
                for (int k = 0; k < 3; ++k) {
                    const char* name = kColorChannels[k];
                    outRgb[k] = take(false, name, aRgb, b.strandChannelDefault(name));
                }
                const bool aPts = hasAll(a, true), bPts = hasAll(b, true);
                if (aPts || bPts || varies) {
                    for (int k = 0; k < 3; ++k) {
                        const char* name = kColorChannels[k];
                        aPoints[k] = aPts ? a.pointChannel(name) : nullptr;
                        bPoints[k] = bPts ? b.pointChannel(name) : nullptr;
                        // Without b's point channel: the output's strand channel's default (a's,
                        // else b's, added just above).
                        const float strandDefault = aRgb ? a.strandChannelDefault(name) : b.strandChannelDefault(name);
                        outPoints[k] = take(true, name, aPts, bPts ? b.pointChannelDefault(name) : strandDefault);
                    }
                }
            }
            for (const char* name : kLookChannels) {
                const std::vector<float>* fromA = a.strandChannel(name);
                const std::vector<float>* fromB = b.strandChannel(name);
                if (!fromA && !fromB) continue;
                std::vector<float>* to = take(false, name, fromA != nullptr, b.strandChannelDefault(name));
                channels.push_back({to, fromA, fromB, missingLookValue(name, b), missingLookValue(name, a)});
            }
        }

        // Strand s mixed: its per-strand channels by `mean` (its mean weight along it), its
        // per-point colors by weightAt(i) at point i (of n, from `begin`, the same on both sides
        // wherever the weight is above 0).
        template <class Weight>
        void strand(std::size_t s, float mean, std::size_t begin, std::size_t n, const Weight& weightAt) const {
            for (const Channel& c : channels) {
                const float from = c.a ? (*c.a)[s] : c.aMissing, to = c.b ? (*c.b)[s] : c.bMissing;
                (*c.out)[s] = from + (to - from) * mean;
            }
            if (!rgb) return;
            const std::array<float, 3> from = aColor(s), to = bColor(s);
            for (int k = 0; k < 3; ++k) (*outRgb[k])[s] = from[k] + (to[k] - from[k]) * mean;
            if (!outPoints[0]) return;
            for (std::size_t i = 0; i < n; ++i) {
                const float f = weightAt(i);
                for (int k = 0; k < 3; ++k) {
                    const float x = aPoints[k] ? (*aPoints[k])[begin + i] : from[k];
                    if (f == 0.0f) {
                        (*outPoints[k])[begin + i] = x;
                        continue;
                    }
                    const float y = bPoints[k] ? (*bPoints[k])[begin + i] : to[k];
                    (*outPoints[k])[begin + i] = x + (y - x) * f;
                }
            }
        }
    };
};

}  // namespace

// (internal.h.)
void fillMissingLook(const StrandSet& a, const StrandSet& b, StrandSet& out) { fillMissingColor(a, b, out); }

// Numbers b's groups (clumpId, braidId, featherId, parentId) after a's highest; -1 stays -1 (internal.h).
void offsetGroupIds(const StrandSet& a, StrandSet& b) {
    const PreviewCore core(a);  // the highest of a's core strands: the same at every preview density
    for (const char* name : kGroupIdChannels) {
        const std::vector<float>* mine = a.strandChannel(name);
        if (!mine || !b.strandChannel(name)) continue;
        float top = -1.0f;
        for (std::size_t s = 0; s < mine->size(); ++s) {
            if (core.core(s)) top = std::max(top, std::floor((*mine)[s]));
        }
        if (top < 0.0f) continue;
        const auto base = static_cast<float>(groupNumberBase(static_cast<std::int64_t>(top)));
        for (float& v : *b.mutableStrandChannel(name)) {
            if (v >= 0.0f) v += base;
        }
        // (A parent's stem is named by its number: stemId goes with parentId.)
        if (std::strcmp(name, kParentIdChannel) != 0 || !b.strandChannel(kStemIdChannel)) continue;
        for (float& v : *b.mutableStrandChannel(kStemIdChannel)) {
            if (v >= 0.0f) v += base;
        }
    }
}
std::vector<float> stableGroupNumbers(const std::vector<std::uint64_t>& keys) {
    std::vector<std::tuple<std::uint64_t, std::uint64_t, std::size_t>> order(keys.size());
    for (std::size_t k = 0; k < keys.size(); ++k) order[k] = {wantedGroupNumber(keys[k]), keys[k], k};
    std::sort(order.begin(), order.end());
    std::vector<float> numbers(keys.size());
    std::unordered_set<std::uint64_t> used;
    used.reserve(keys.size());
    for (const auto& [wanted, key, k] : order) {
        std::uint64_t n = wanted;
        while (!used.insert(n).second) n = (n + 1) % static_cast<std::uint64_t>(kGroupNumbers);
        numbers[k] = static_cast<float>(n);
    }
    return numbers;
}

std::vector<std::size_t> pickSpreadCount(const StrandSet& in, const ScalpMesh* scalp, std::size_t count, std::uint64_t seed) {
    ParamSet everyStrand;
    everyStrand.set("weight", 1.0);
    const ScalarField weight(everyStrand, "weight", nullptr);
    return placeClumpCenters(planClumpCenters(in, scalp, count, 0.0f, weight, seed), static_cast<float>(kCenterRandomness));
}

std::vector<std::size_t> pickSpreadStrands(const StrandSet& in, const ScalpMesh* scalp, float spacing, std::uint64_t seed) {
    ParamSet everyStrand;
    everyStrand.set("weight", 1.0);
    const ScalarField weight(everyStrand, "weight", nullptr);
    return placeClumpCenters(planClumpCenters(in, scalp, 0, spacing, weight, seed),
                             static_cast<float>(kCenterRandomness));
}

std::vector<float> clumpLockRadii(const StrandSet& in, const std::vector<std::uint32_t>& assigned, std::size_t centers,
                                  double hairWidth, const std::vector<float>* tubeIds) {
    // N strands of mean width w filling kClumpHairPacking of a disk: pi R^2 phi = N pi w^2 / 4. Read
    // on the core strands alone (every preview holds them, the render too), each standing for 1 /
    // its core share of the render's: the same radii in every preview.
    std::vector<double> count(centers, 0.0), widths(centers, 0.0);
    const std::vector<float>& w = in.widths();
    const bool hasWidths = in.widthsSet() && w.size() == in.pointCount();  // (else every one the 1 a Scatter leaves)
    const PreviewCore roles(in);
    const std::vector<std::size_t> core = coreStrands(in);
    for (const std::size_t s : core) {
        if (s >= assigned.size() || (tubeIds && s < tubeIds->size() && (*tubeIds)[s] >= 0.0f)) continue;
        const std::uint32_t c = assigned[s];
        if (c >= centers || in.strandPointCount(s) == 0) continue;
        count[c] += 1.0;
        widths[c] += hasWidths ? static_cast<double>(w[in.strandBegin(s)]) : hairWidth;
    }
    const double share = coreShareOf(in, roles, core);
    std::vector<float> radius(centers, 0.0f);
    for (std::size_t c = 0; c < centers; ++c) {
        if (count[c] <= 0.0) continue;
        const double width = std::max(widths[c] / count[c], 0.0);
        radius[c] = static_cast<float>(0.5 * width * std::sqrt(count[c] / share / kClumpHairPacking));
    }
    return radius;
}

bool clumpState(const Operator& op, const StrandsPtr& output, ClumpState* state) {
    const auto* clump = dynamic_cast<const ClumpOp*>(&op);
    return clump && clump->state(output, state);
}

// Repel: the hair parted around centers (whiskers, horns, eyes): the strands within `radius` of a
// center pushed out away from it, the nearest the most, keeping their order and each strand's
// length. Clump's repel (a negative strength) as a node of its own: an inner Clump the node drives
// with the strength negated (a map's range negated too; a field plugged in multiplies the number,
// so the number's sign carries).
class RepelOp : public Operator {
public:
    std::vector<std::string> externalInputs() const override { return {"scalp", "parts"}; }
    std::string typeName() const override { return op::kRepel; }
    std::string category() const override { return "look"; }
    std::vector<PortSpec> inputs() const override {
        return {{"strands", PortType::Strands}, {"centers", PortType::Curves, true}};  // guides or strands
    }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"strength", 1.0, "How far the strands near a center are pushed out, 0-1 (mappable, per point)", "fraction"}
                .soft(0, 1),
            ParamSpec{"radius", 0.5, "How far from its center a strand is pushed out to at least (the part's half width): "
                                     "those within twice it move out, the nearest to it, keeping their order; those "
                                     "farther away stay (mappable: each strand's own)", "length"}
                .atLeast(0)
                .soft(0, 3),
            {"profile", Ramp::constant(1.0f), "The push along the length, root to tip"},
            ParamSpec{"centersFrom", std::string("inputCurves"),
                      "inputCurves: the curves on the centers input (whiskers, horns, guides); inputPoints: the strands "
                      "nearest the centers input's points; pick: centers of its own among the strands", "",
                      {"inputCurves", "inputPoints", "pick"}},
            notAnimatable({"count", std::int64_t{50}, "centersFrom pick: about how many centers"})
                .atLeast(1)
                .soft(1, 500)
                .when("centersFrom", {"pick"}),
            notAnimatable({"seed", std::int64_t{0}, "Random seed for the centers it picks"}).adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!clump_) {
            clump_ = OperatorRegistry::instance().create(op::kClump);
            clump_->setNodeVersion(3);  // (its centersFrom choices, as Repel has them)
        }
        ParamSet& p = clump_->params();
        // The strength negated: a number's sign, a map's range; a field's product with it carries.
        const ParamValue& strength = params().get("strength");
        if (const MapRef* map = std::get_if<MapRef>(&strength)) {
            MapRef negated = *map;
            negated.min = -map->min;
            negated.max = -map->max;
            p.set("strength", negated);
        } else {
            p.set("strength", -params().getDouble("strength"));
        }
        p.setField("strength", params().field("strength"));
        p.set("repelRadius", params().get("radius"));
        p.setField("repelRadius", params().field("radius"));
        p.set("profile", params().getRamp("profile"));
        p.set("centersFrom", params().getString("centersFrom"));
        p.set("clumpBy", std::string("count"));
        p.set("count", params().getInt("count"));
        p.set("seed", params().getInt("seed"));
        p.set("clumpChannel", std::string());  // (no clumps: no channel)
        p.set("packing", 0.0);
        return clump_->evaluate(ctx, inputs);
    }

private:
    mutable std::mutex mutex_;
    mutable std::unique_ptr<Operator> clump_;  // the inner Clump, kept (its pick of centers too)
};

void registerRepelOperator(OperatorRegistry& registry) {
    registry.registerType(op::kRepel,
                          {"look",
                           "Parts the hair around centers (whiskers, horns, eyes): strands near a center pushed out away "
                           "from it, keeping their order and length.",
                           "repel part push away whiskers horns eyes avoid"},
                          [] { return std::make_unique<RepelOp>(); });
}

void registerClumpOperator(OperatorRegistry& registry) {
    registry.registerType(op::kClump,
                          {"look",
                           "Pulls strands toward their clump's center (or into round locks; Twist after it for ropes).",
                           "clumps groups locks"},
                          [] { return std::make_unique<ClumpOp>(); });
}

void registerToGuidesOperator(OperatorRegistry& registry) {
    registry.registerType(op::kToGuides,
                          {"convert", "Strands become guides, for nodes that follow guides.", "strands to guides"},
                          [] { return std::make_unique<ToGuidesOp>(); });
}

void registerNoiseOperator(OperatorRegistry& registry) {
    registry.registerType(op::kNoise,
                          {"look",
                           "Random displacement; on a fraction of the strands at a high frequency, frizz.",
                           "frizz random jitter"},
                          [] { return std::make_unique<NoiseOp>(); });
}

void registerAttributeOperator(OperatorRegistry& registry) {
    registry.registerType(op::kAttribute,
                          {"utility",
                           "Writes a per-strand channel for later nodes or the shader: a number, a map or an expression.",
                           "channel primvar data"},
                          [] { return std::make_unique<AttributeOp>(); });
}

void registerMergeOperator(OperatorRegistry& registry) {
    registry.registerType(op::kMerge,
                          {"utility", "Combines two sets of strands.", "combine join"},
                          [] { return std::make_unique<MergeOp>(); });
}

void registerSwitchOperator(OperatorRegistry& registry) {
    registry.registerType(op::kSwitch,
                          {"utility", "Picks one of two inputs: look variants.", "variant choose pick"},
                          [] { return std::make_unique<SwitchOp>(); });
}

void registerBlendOperator(OperatorRegistry& registry) {
    registry.registerType(op::kBlend,
                          {"utility", "Mixes two looks of the same strands (dry to wet).", "mix looks wet dry"},
                          [] { return std::make_unique<BlendOp>(); });
}


void clumpCopyNeighbors(const PointIndex& index, const std::vector<Vec3f>& roots, std::size_t c,
                        const std::function<bool(std::size_t)>& shapeless, std::uint32_t* out) {
    std::fill(out, out + kClumpCopyWords, 0u);
    constexpr std::size_t kTake = 4;
    std::array<std::size_t, 12> near{};
    std::array<float, 12> d2{};
    const std::size_t found = index.kNearest(roots[c], near.size(), near.data(), d2.data());
    // The candidates in order, nearest first: the four it takes, then the next one out (the ring).
    std::array<std::size_t, kTake> taken{};
    std::array<float, kTake> distance{};
    std::size_t count = 0;
    float ring = std::numeric_limits<float>::infinity();
    for (std::size_t j = 0; j < found; ++j) {
        if (near[j] == c || shapeless(near[j])) continue;
        const float d = std::max(std::sqrt(d2[j]), 1e-6f);
        if (count < kTake) {
            taken[count] = near[j];
            distance[count++] = d;
        } else {
            ring = d;
            break;
        }
    }
    float weights[kTake] = {};
    float sum = 0.0f;
    for (std::size_t j = 0; j < count; ++j) {
        const float base = std::isfinite(ring) ? std::max(ring - distance[j], 0.0f) / (ring * distance[j]) : 1.0f / distance[j];
        weights[j] = base * base;
        sum += weights[j];
    }
    if (!(sum > 0.0f)) return;
    out[0] = static_cast<std::uint32_t>(count);
    for (std::size_t j = 0; j < count; ++j) {
        out[1 + j] = static_cast<std::uint32_t>(taken[j]);
        const float w = weights[j] / sum;
        std::memcpy(&out[5 + j], &w, sizeof w);
    }
}

std::size_t clumpCenterSamples(const Vec3f* points, std::size_t count) {
    // A sample every 15 degrees of turning (in radians): a coil keeps some 24 a turn.
    constexpr double kTurnPerSample = 15.0 * 3.14159265358979323846 / 180.0;
    if (!points || count < 3) return kClumpCenterSamples;
    double turned = 0.0;
    Vec3f before;
    bool first = true;
    for (std::size_t i = 1; i < count; ++i) {
        const Vec3f way = points[i] - points[i - 1];
        const float length = way.length();
        if (!(length > 0.0f)) continue;  // (a repeated point turns nothing)
        const Vec3f along = way / length;
        if (!first) turned += std::acos(std::clamp(static_cast<double>(before.dot(along)), -1.0, 1.0));
        before = along;
        first = false;
    }
    const double wanted = std::ceil(turned / kTurnPerSample) + 1.0;
    if (!(wanted > static_cast<double>(kClumpCenterSamples))) return kClumpCenterSamples;
    if (!(wanted < static_cast<double>(kClumpCenterSamplesMost))) return kClumpCenterSamplesMost;
    const auto steps = static_cast<std::size_t>(std::ceil(wanted / static_cast<double>(kClumpCenterSamples)));
    return std::min(steps * kClumpCenterSamples, kClumpCenterSamplesMost);
}

void clumpGuideCurve(const Vec3f* points, std::size_t count, Vec3f* out, std::size_t samples) {
    if (count >= 3 && count < samples) {
        thread_local std::vector<Vec3f> smooth;
        const int perSpan = std::max(4, static_cast<int>((2 * samples + count - 2) / (count - 1)));
        smooth = smoothPolyline(points, count, perSpan);
        resampleByArcLengthInto(smooth.data(), smooth.size(), out, samples);
        return;
    }
    resampleByArcLengthInto(points, count, out, samples);
}

bool clumpCentersAreSpots(const Value& centers) { return centersAreSpots(centers); }

}  // namespace groomlab
