// SPDX-License-Identifier: Apache-2.0
#include "groomlab/ramp.h"

#include <algorithm>
#include <cstdint>
#include <vector>

#include "groomlab/shared/groom_math.h"

namespace groomlab {

namespace shared {

namespace {

// The halvings a table answers: the first kTableSteps of rampBezierU's kRampBezierSteps.
constexpr uint kTableSteps = 12u;
constexpr std::size_t kTableNodes = (std::size_t{1} << kTableSteps) - 1;
constexpr std::size_t kTablesKept = 8;  // a thread's spans (a few profiles' keys)

// A span's halvings: the Bezier's x at every u the first kTableSteps halvings may try, in the
// order they try them (node k's children 2k + 1 and 2k + 2: x below f takes the upper half), each
// the very sum rampBezierU makes there (rampBezierX) at the very u (the middle of the same lo and
// hi, halved the same way), so walking it takes each halving's way exactly as the halving does.
struct BezierTable {
    std::uint32_t x1 = 0, x2 = 0;  // the span's inner points' x, as bits (the key)
    bool made = false;
    std::vector<float> x;  // kTableNodes
};

void makeTable(BezierTable& table, float x1, float x2) {
    table.x.resize(kTableNodes);
    // Each node's lo and hi, level by level (u = 0.5 (lo + hi), as rampBezierU).
    std::vector<float> lo(kTableNodes), hi(kTableNodes);
    lo[0] = 0.0f;
    hi[0] = 1.0f;
    for (std::size_t k = 0; k < kTableNodes; ++k) {
        const float u = 0.5f * (lo[k] + hi[k]);
        table.x[k] = rampBezierX(u, x1, x2);
        const std::size_t below = 2 * k + 1, above = 2 * k + 2;
        if (above < kTableNodes) {
            lo[below] = lo[k];
            hi[below] = u;
            lo[above] = u;
            hi[above] = hi[k];
        }
    }
    table.x1 = asuint(x1);
    table.x2 = asuint(x2);
    table.made = true;
}

const BezierTable& tableFor(float x1, float x2) {
    thread_local BezierTable tables[kTablesKept];
    thread_local std::size_t next = 0;
    const std::uint32_t a = asuint(x1), b = asuint(x2);
    for (const BezierTable& t : tables) {
        if (t.made && t.x1 == a && t.x2 == b) return t;
    }
    BezierTable& t = tables[next];
    next = (next + 1) % kTablesKept;
    makeTable(t, x1, x2);
    return t;
}

}  // namespace

float rampBezierUTable(float f, float x1, float x2) {
    const BezierTable& table = tableFor(x1, x2);
    float lo = 0.0f, hi = 1.0f;
    std::size_t k = 0;
    for (uint i = 0u; i < kTableSteps; ++i) {
        const float u = 0.5f * (lo + hi);
        if (table.x[k] < f) {
            lo = u;
            k = 2 * k + 2;
        } else {
            hi = u;
            k = 2 * k + 1;
        }
    }
    for (uint i = kTableSteps; i < kRampBezierSteps; ++i) {
        const float u = 0.5f * (lo + hi);
        const float x = rampBezierX(u, x1, x2);
        if (x < f) {
            lo = u;
        } else {
            hi = u;
        }
    }
    return 0.5f * (lo + hi);
}

}  // namespace shared

void Ramp::sort() {
    if (!hasHandles()) {
        handles.clear();
        std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        return;
    }
    // The handles go with their keys.
    std::vector<std::size_t> order(keys.size());
    for (std::size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return keys[a].first < keys[b].first; });
    std::vector<std::pair<float, float>> sortedKeys(keys.size());
    std::vector<RampHandle> sortedHandles(keys.size());
    for (std::size_t k = 0; k < order.size(); ++k) {
        sortedKeys[k] = keys[order[k]];
        sortedHandles[k] = handle(order[k]);
    }
    keys = std::move(sortedKeys);
    handles = std::move(sortedHandles);
}

bool Ramp::hasHandles() const {
    for (std::size_t k = 0; k < handles.size() && k < keys.size(); ++k) {
        if (handles[k].set) return true;
    }
    return false;
}

void Ramp::setHandle(std::size_t k, const RampHandle& h) {
    if (k >= keys.size()) return;
    if (handles.size() < keys.size()) handles.resize(keys.size());
    handles[k] = h;
    if (!hasHandles()) handles.clear();
}

bool Ramp::operator==(const Ramp& o) const {
    if (keys != o.keys || straight != o.straight) return false;
    for (std::size_t k = 0; k < keys.size(); ++k) {
        if (handle(k) != o.handle(k)) return false;
    }
    return true;
}

namespace {

// The ramp at t, `in(k)` and `out(k)` key k's slopes into it and out of it, `inLength(k)` and
// `outLength(k)` its handles' lengths (operator(), at).
template <class In, class Out, class InLength, class OutLength>
float rampAt(const Ramp& ramp, float t, const In& in, const Out& out, const InLength& inLength, const OutLength& outLength) {
    const auto& keys = ramp.keys;
    if (keys.empty()) return 1.0f;
    if (!(t > keys.front().first)) return keys.front().second;  // also NaN
    if (t >= keys.back().first) return keys.back().second;
    const auto hi = std::upper_bound(keys.begin(), keys.end(), t, [](float x, const auto& k) { return x < k.first; });
    const auto lo = hi - 1;
    const float span = hi->first - lo->first;
    if (span <= 0.0f) return hi->second;
    const float f = (t - lo->first) / span;
    if (ramp.straight) return lo->second + (hi->second - lo->second) * f;

    // Cubic Hermite: out of the lower key, into the upper one; a Bezier where a handle there has
    // another length.
    const std::size_t i = static_cast<std::size_t>(lo - keys.begin());
    const float m0 = out(i) * span, m1 = in(i + 1) * span;
    const float w0 = outLength(i), w1 = inLength(i + 1);
    if (w0 == shared::kRampHandleLength && w1 == shared::kRampHandleLength) return shared::rampHermite(f, lo->second, m0, hi->second, m1);
    return shared::rampWeighted(f, lo->second, m0, w0, hi->second, m1, w1);
}

}  // namespace

float Ramp::operator()(float t) const {
    return rampAt(
        *this, t, [&](std::size_t k) { return tangentIn(k); }, [&](std::size_t k) { return tangentOut(k); },
        [&](std::size_t k) { return lengthIn(k); }, [&](std::size_t k) { return lengthOut(k); });
}

std::vector<float> Ramp::tangents() const {
    std::vector<float> out(keys.size() * 4);
    for (std::size_t k = 0; k < keys.size(); ++k) {
        out[4 * k] = tangentIn(k);
        out[4 * k + 1] = tangentOut(k);
        out[4 * k + 2] = lengthIn(k);
        out[4 * k + 3] = lengthOut(k);
    }
    return out;
}

float Ramp::at(float t, const float* tangents) const {
    return rampAt(
        *this, t, [&](std::size_t k) { return tangents[4 * k]; }, [&](std::size_t k) { return tangents[4 * k + 1]; },
        [&](std::size_t k) { return tangents[4 * k + 2]; }, [&](std::size_t k) { return tangents[4 * k + 3]; });
}

float Ramp::lengthIn(std::size_t k) const {
    const RampHandle h = handle(k);
    return h.set ? h.inLength : shared::kRampHandleLength;
}

float Ramp::lengthOut(std::size_t k) const {
    const RampHandle h = handle(k);
    return h.set ? h.outLength : shared::kRampHandleLength;
}

float Ramp::tangentIn(std::size_t k) const {
    const RampHandle h = handle(k);
    return h.set ? h.in : tangent(k);
}

float Ramp::tangentOut(std::size_t k) const {
    const RampHandle h = handle(k);
    return h.set ? h.out : tangent(k);
}

bool Ramp::hasEnds() const { return keys.size() >= 2 && keys.front().first == 0.0f && keys.back().first == 1.0f; }

Ramp Ramp::withEnds() const {
    if (hasEnds()) return *this;
    Ramp out;
    out.straight = straight;
    if (keys.size() < 2) {
        const float v = keys.empty() ? 1.0f : keys.front().second;
        out.keys = {{0.0f, v}, {1.0f, v}};
        return out;
    }
    // The keys within 0..1 (where each came from), their handles with them.
    std::vector<std::size_t> from;
    for (std::size_t k = 0; k < keys.size(); ++k) {
        if (keys[k].first >= 0.0f && keys[k].first <= 1.0f) from.push_back(k);
    }
    const float at0 = (*this)(0.0f), at1 = (*this)(1.0f);
    if (from.empty()) {
        out.keys = {{0.0f, at0}, {1.0f, at1}};
        return out;
    }
    for (std::size_t k : from) out.keys.push_back(keys[k]);
    if (hasHandles()) {
        for (std::size_t k : from) out.handles.push_back(handle(k));
    }
    const std::size_t first = from.front(), last = from.back();
    const bool addFirst = out.keys.front().first > 0.0f, addLast = out.keys.back().first < 1.0f;
    if (addFirst) {
        out.keys.insert(out.keys.begin(), {0.0f, at0});
        if (!out.handles.empty()) out.handles.insert(out.handles.begin(), RampHandle{});
    }
    if (addLast) {
        out.keys.emplace_back(1.0f, at1);
        if (!out.handles.empty()) out.handles.emplace_back();
    }
    // The curve kept: flat out to a new end (the ramp held its value past the key), the key's
    // slope on its other side the one it had. Only where nothing was dropped beside it (a key past
    // 0..1 bent the curve there) and the key is not both ends' neighbor alone.
    if (!straight && from.size() >= 2) {
        const auto keep = [&](std::size_t k, std::size_t was, bool left) {
            RampHandle h{true, tangentIn(was), tangentOut(was), lengthIn(was), lengthOut(was)};
            if (left) {
                h.in = 0.0f;
                h.inLength = 1.0f / 3.0f;
            } else {
                h.out = 0.0f;
                h.outLength = 1.0f / 3.0f;
            }
            const bool same = out.tangentIn(k) == h.in && out.tangentOut(k) == h.out && out.lengthIn(k) == h.inLength &&
                              out.lengthOut(k) == h.outLength;
            if (!same) out.setHandle(k, h);
        };
        // (Both worked out before either is set: a key's automatic slope never reads a handle.)
        const bool keepFirst = addFirst && first == 0, keepLast = addLast && last + 1 == keys.size();
        const std::size_t firstAt = addFirst ? 1 : 0, lastAt = out.keys.size() - (addLast ? 2 : 1);
        if (keepFirst) keep(firstAt, first, true);
        if (keepLast) keep(lastAt, last, false);
    }
    return out;
}

std::size_t Ramp::addKey(float t, float v) {
    if (!keys.empty()) t = std::clamp(t, keys.front().first, keys.back().first);
    const auto it = std::upper_bound(keys.begin(), keys.end(), t, [](float x, const auto& k) { return x < k.first; });
    std::size_t k = static_cast<std::size_t>(it - keys.begin());
    if (keys.size() >= 2) k = std::clamp<std::size_t>(k, 1, keys.size() - 1);
    const bool handled = hasHandles();
    if (handled) handles.resize(keys.size());
    keys.insert(keys.begin() + static_cast<std::ptrdiff_t>(k), {t, v});
    if (handled) handles.insert(handles.begin() + static_cast<std::ptrdiff_t>(k), RampHandle{});
    return k;
}

bool Ramp::removeKey(std::size_t k) {
    if (k >= keys.size() || isEnd(k) || keys.size() < 2) return false;
    if (k < handles.size()) handles.erase(handles.begin() + static_cast<std::ptrdiff_t>(k));
    keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(k));
    if (!hasHandles()) handles.clear();
    return true;
}

float Ramp::tangent(std::size_t k) const {
    auto secant = [&](std::size_t s) {  // slope of span s (keys s to s + 1)
        return shared::rampSecant(keys[s].first, keys[s].second, keys[s + 1].first, keys[s + 1].second);
    };
    if (keys.size() < 2) return 0.0f;
    if (k == 0) return secant(0);
    if (k + 1 == keys.size()) return secant(k - 1);
    const float h0 = keys[k].first - keys[k - 1].first, h1 = keys[k + 1].first - keys[k].first;
    return shared::rampInnerTangent(h0, h1, secant(k - 1), secant(k));
}

}  // namespace groomlab
