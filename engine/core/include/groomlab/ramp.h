// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <utility>
#include <vector>

namespace groomlab {

// Curve over [0, 1], used for "along the length" parameters (clump profile,
// noise falloff, ...). Keys are (position, value) sorted by position; values
// outside the first and last key are held constant.
//
// Between keys the curve is a cubic Hermite through every key. A key's slopes
// (its handles) are automatic unless set: the monotone cubic's (Fritsch-Butland
// tangents), which never overshoot and flatten at peaks and valleys, so profiles
// don't put kinks into the hair; two keys give a straight line. A key's handles
// set (`handles`, issue #102) give it slopes of the artist's: one for both sides
// (a smooth key), or one each side (a corner). `straight` switches to straight
// segments (the handles unused).
//
// A key's handles: its slopes (value per unit of position) into it from the left
// (`in`) and out of it to the right (`out`), and how long each handle is, a share of
// the span to the key on that side (`inLength`, `outLength`: a third of it, the
// default, gives the cubic Hermite; longer holds the slope further, shorter turns
// sooner); `set` false: automatic (slopes and lengths).
struct RampHandle {
    bool set = false;
    float in = 0.0f, out = 0.0f;
    float inLength = 1.0f / 3.0f, outLength = 1.0f / 3.0f;
    // Both handles the default length (a third of their spans).
    bool defaultLengths() const { return inLength == 1.0f / 3.0f && outLength == 1.0f / 3.0f; }
    bool operator==(const RampHandle& o) const {
        return set == o.set && (!set || (in == o.in && out == o.out && inLength == o.inLength && outLength == o.outLength));
    }
    bool operator!=(const RampHandle& o) const { return !(*this == o); }
};

struct Ramp {
    std::vector<std::pair<float, float>> keys;
    // Each key's handles (as keys, by index); missing ones (shorter, or empty) are automatic.
    // sort() keeps them with their keys.
    std::vector<RampHandle> handles;
    bool straight = false;  // straight segments instead of the smooth curve

    Ramp() = default;
    Ramp(std::initializer_list<std::pair<float, float>> k) : keys(k) { sort(); }

    static Ramp constant(float v) { return Ramp{{0.0f, v}}; }
    static Ramp linear(float root, float tip) { return Ramp{{0.0f, root}, {1.0f, tip}}; }

    void sort();
    float operator()(float t) const;
    // Key k's handles (automatic when none is set), any key's set, and key k's set (an automatic
    // one: RampHandle{}; past the keys: nothing).
    RampHandle handle(std::size_t k) const { return k < handles.size() ? handles[k] : RampHandle{}; }
    bool hasHandles() const;
    void setHandle(std::size_t k, const RampHandle& h);
    // The monotone cubic's tangent (slope) at key k, the automatic one (0 with fewer than two keys).
    float tangent(std::size_t k) const;
    // The slopes the curve takes into key k (from the left) and out of it (to the right): its
    // handles' when set, else its automatic tangent. The GPU preview takes them with the keys.
    float tangentIn(std::size_t k) const;
    float tangentOut(std::size_t k) const;
    // Key k's handles' lengths into it and out of it (shares of their spans; a third: the default).
    float lengthIn(std::size_t k) const;
    float lengthOut(std::size_t k) const;
    // Every key's slopes and handle lengths (4 per key: tangentIn, tangentOut, lengthIn,
    // lengthOut), and the ramp at t from them: the same value as operator(), for a ramp taken at
    // many places without working them out each time.
    std::vector<float> tangents() const;
    float at(float t, const float* tangents) const;

    // The curve editors' ends (every host's: the app, Maya and Blender): a curve is edited with
    // its first key at 0 and its last at 1, an end moved only up and down and never removed, and
    // an end shows one handle, the one into the curve (its slope out of the curve does nothing).
    //
    // withEnds(): the ramp so, the same curve over 0..1. An end missing (the first key past 0, the
    // last short of 1) is added holding the value the ramp held there, the key beside it given the
    // handles it had (flat toward the new end: a corner when it had a slope) so nothing moves; a
    // ramp of one key (or none) two ends at its value. Keys past 0..1 are dropped (the end added at
    // the value the ramp had at 0 or 1). A ramp read from a file is never changed: only an edit in
    // an editor saves it with its ends.
    Ramp withEnds() const;
    bool hasEnds() const;  // two keys or more, the first at 0 and the last at 1
    // Whether key k is an end (the first or the last of two keys or more).
    bool isEnd(std::size_t k) const { return keys.size() >= 2 && (k == 0 || k + 1 == keys.size()); }
    // An inner key at (t, v) on a ramp withEnds() gave: after any key already at t, never past an
    // end (t kept within them); automatic handles. Returns the new key's index.
    std::size_t addKey(float t, float v);
    // Key k out, with its handles; false (nothing done) for an end, or past the keys.
    bool removeKey(std::size_t k);

    bool operator==(const Ramp& o) const;
    bool operator!=(const Ramp& o) const { return !(*this == o); }
};

}  // namespace groomlab
