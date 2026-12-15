// SPDX-License-Identifier: Apache-2.0
#include "groomlab/strand_links.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include "groomlab/frames.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/strand_set.h"

namespace groomlab {
namespace {

const std::vector<float>* strandValues(const StrandSet& s, const char* name) {
    const std::vector<float>* values = s.strandChannel(name);
    return values && values->size() == s.strandCount() ? values : nullptr;
}

// A spot along a strand by arc length, and its way there (smooth along it: each point's way that of
// the two segments it joins).
struct Spot {
    Vec3f point, way;
    std::size_t segment = 0;
};

Vec3f wayAt(const Vec3f* p, std::size_t n, std::size_t i) { return (p[std::min(i + 1, n - 1)] - p[i ? i - 1 : 0]).normalized(); }

Spot spotAlong(const Vec3f* p, std::size_t n, float u) {
    if (n < 2) return {n ? p[0] : Vec3f{}, {}, 0};
    float total = 0.0f;
    for (std::size_t i = 1; i < n; ++i) total += (p[i] - p[i - 1]).length();
    const float want = std::clamp(u, 0.0f, 1.0f) * total;
    std::size_t k = 0;
    float before = 0.0f, length = (p[1] - p[0]).length();
    while (k + 2 < n && before + length < want) {
        before += length;
        ++k;
        length = (p[k + 1] - p[k]).length();
    }
    const float f = length > 0.0f ? std::clamp((want - before) / length, 0.0f, 1.0f) : 0.0f;
    const Vec3f a = wayAt(p, n, k), b = wayAt(p, n, k + 1);
    return {p[k] + (p[k + 1] - p[k]) * f, (a + (b - a) * f).normalized(), k};
}

// How a strand turned at a spot along it, from `from` to `to` (as many points): its root's least turn
// from its way there onto its way now, then at each point on to the spot the least turn more. A
// strand turned as a whole turns all along it alike, and one bent right over (a branch hanging
// down) turns steadily, where each spot's own least turn would spin about it.
struct CarriedTurn {
    Vec3f x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};  // where the axes go
    Vec3f operator()(const Vec3f& v) const { return (x * v.x + y * v.y) + z * v.z; }

    CarriedTurn(const Vec3f* from, const Vec3f* to, std::size_t n, const Spot& a, const Spot& b) {
        for (std::size_t i = 0; i <= a.segment; ++i) onto(wayAt(from, n, i), wayAt(to, n, i));
        onto(a.way, b.way);
    }

private:
    void onto(const Vec3f& was, const Vec3f& now) {
        if (was.length() < 0.5f || now.length() < 0.5f) return;  // (points on one another: no way there)
        const Vec3f turned = (*this)(was).normalized();
        x = rotateBetween(x, turned, now);
        y = rotateBetween(y, turned, now);
        z = rotateBetween(z, turned, now);
    }
};

}  // namespace

bool hasStrandLinks(const StrandSet& strands) {
    const std::vector<float>* places = strandValues(strands, kParentUChannel);
    const std::vector<float>* ids = strandValues(strands, kParentIdChannel);
    if (!places || !ids) return false;
    bool parents = false, grown = false;
    for (std::size_t s = 0; s < places->size() && !(parents && grown); ++s) {
        if ((*ids)[s] >= 0.0f) ((*places)[s] < 0.0f ? parents : grown) = true;
    }
    return parents && grown;
}

StrandLinks strandLinks(const StrandSet& strands) {
    StrandLinks links;
    const std::size_t count = strands.strandCount();
    links.parent.assign(count, StrandLinks::kNone);
    links.place.assign(count, 0.0f);
    const std::vector<float>* ids = strandValues(strands, kParentIdChannel);
    const std::vector<float>* places = strandValues(strands, kParentUChannel);
    const std::vector<float>* stems = strandValues(strands, kStemIdChannel);
    const std::vector<float>* stemPlaces = strandValues(strands, kStemUChannel);
    if (ids && places) {
        // The parents by their number, then each strand's.
        std::unordered_map<std::int64_t, std::uint32_t> numbered;
        for (std::size_t s = 0; s < count; ++s) {
            if ((*ids)[s] >= 0.0f && (*places)[s] < 0.0f) numbered.emplace(std::llround((*ids)[s]), static_cast<std::uint32_t>(s));
        }
        for (std::size_t s = 0; s < count; ++s) {
            if (!((*ids)[s] >= 0.0f)) continue;
            const bool parent = (*places)[s] < 0.0f;  // (its own number: what it grows on is its stem)
            if (parent && !(stems && stemPlaces && (*stems)[s] >= 0.0f)) continue;
            const auto it = numbered.find(std::llround(parent ? (*stems)[s] : (*ids)[s]));
            if (it == numbered.end() || it->second == s) continue;
            links.parent[s] = it->second;
            links.place[s] = parent ? (*stemPlaces)[s] : (*places)[s];
        }
    }
    std::vector<char> placed(count, 0);
    std::vector<std::uint32_t> left;
    links.levels.emplace_back();
    for (std::size_t s = 0; s < count; ++s) {
        const bool grows = links.parent[s] != StrandLinks::kNone;
        (grows ? left : links.levels[0]).push_back(static_cast<std::uint32_t>(s));
        placed[s] = grows ? 0 : 1;
    }
    while (!left.empty()) {
        std::vector<std::uint32_t> level, rest;
        for (const std::uint32_t s : left) (placed[links.parent[s]] ? level : rest).push_back(s);
        if (level.empty()) {  // (channels edited into a ring: no parent to start from)
            for (const std::uint32_t s : rest) links.parent[s] = StrandLinks::kNone;
            links.levels[0].insert(links.levels[0].end(), rest.begin(), rest.end());
            std::sort(links.levels[0].begin(), links.levels[0].end());
            break;
        }
        for (const std::uint32_t s : level) placed[s] = 1;
        links.levels.push_back(std::move(level));
        left = std::move(rest);
    }
    return links;
}

Riding ridingOf(const std::string& nodeType) {
    static const std::unordered_map<std::string, Riding> kRiding = {
        {op::kWind, Riding::Force},         {op::kJiggle, Riding::Force},         {op::kGravity, Riding::Force},
        {op::kCollide, Riding::Force},      {op::kBend, Riding::Force},           {op::kLay, Riding::Force},
        {op::kNoise, Riding::Shape},        {op::kCurl, Riding::Shape},           {op::kLength, Riding::Shape},
        {op::kTwist, Riding::Shape},        {op::kRoll, Riding::Shape},           {op::kSmooth, Riding::Shape},
        {op::kSpectrum, Riding::Shape},     {op::kDisplace, Riding::Shape},       {op::kFlyaway, Riding::Shape},
        {op::kStatic, Riding::Shape},       {op::kSelfCollide, Riding::Shape},    {op::kRestoreLength, Riding::Shape},
        {op::kMeshCut, Riding::Shape},      {op::kDirection, Riding::Aim},        {op::kFlow, Riding::Aim},
        {op::kPart, Riding::Aim},           {op::kRepel, Riding::Aim},
        {op::kTangle, Riding::Aim},         {op::kBlendNeighbors, Riding::Aim},   {op::kPressLocks, Riding::Aim},
        {op::kFollowGuides, Riding::Aim},   {op::kDriveGuides, Riding::Aim},      {op::kSkinResponse, Riding::Aim},
        {op::kTransform, Riding::Place},
    };
    const auto it = kRiding.find(nodeType);
    return it == kRiding.end() ? Riding::None : it->second;
}

void rideParents(const StrandLinks& links, const std::vector<std::uint32_t>& which, const StrandSet& from, const StrandSet& to,
                 const StrandSet& made, Riding riding, Vec3f* points) {
    parallelFor(0, which.size(), [&](std::size_t k) {
        const std::size_t s = which[k], n = from.strandPointCount(s);
        if (n == 0) return;
        Vec3f* out = points + from.strandBegin(s);
        const std::uint32_t parent = links.parent[s];
        const std::size_t count = parent == StrandLinks::kNone ? 0 : from.strandPointCount(parent);
        const bool carried = count && std::memcmp(from.strandPoints(parent), to.strandPoints(parent), count * sizeof(Vec3f)) != 0;
        const Vec3f* shape = riding == Riding::Aim && carried ? from.strandPoints(s) : made.strandPoints(s);
        // (What moved its root moved it off its parent: back.)
        const Vec3f back = from.strandPoints(s)[0] - shape[0];
        if (!carried) {
            for (std::size_t i = 0; i < n; ++i) out[i] = back == Vec3f{} ? shape[i] : shape[i] + back;
            return;
        }
        const Spot a = spotAlong(from.strandPoints(parent), count, links.place[s]);
        const Spot b = spotAlong(to.strandPoints(parent), count, links.place[s]);
        if (riding == Riding::Place) {
            for (std::size_t i = 0; i < n; ++i) out[i] = b.point + (shape[i] + back - a.point);
            return;
        }
        const CarriedTurn turn(from.strandPoints(parent), to.strandPoints(parent), count, a, b);
        for (std::size_t i = 0; i < n; ++i) out[i] = b.point + turn(shape[i] + back - a.point);
    }, 256);
}

}  // namespace groomlab
