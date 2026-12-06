// SPDX-License-Identifier: Apache-2.0
// The textured-hair and shaping nodes: Curl's shapes, phase and clump coherence; Clump's twist
// and flatness; Gravity, Displace and Mirror; Noise's kinky mode and its upgrade; Width's randomness.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "groomlab/curl_phase.h"
#include "groomlab/curve.h"
#include "groomlab/distance_field.h"
#include "groomlab/graph.h"
#include "groomlab/graph_edit.h"
#include "groomlab/graph_io.h"
#include "groomlab/groom.h"
#include "groomlab/groom_session.h"
#include "groomlab/guide_set.h"
#include "groomlab/map_ref.h"
#include "groomlab/operators.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

constexpr float kTwoPi = 6.28318530718f;

// A Curl's params as a node saved before version 2 has them where a test leaves them out: the
// curl wound about the strand where it lies (keepLength off) at 0.4 turns a unit of reach, which
// these tests measure against the strands they curl. The tests of keepLength set it.
// Version 3's lock likewise (by clump, locked from the root): the tests of the lock set it.
std::map<std::string, ParamValue> curlAsBefore(std::map<std::string, ParamValue> params) {
    params.emplace("keepLength", false);
    params.emplace("frequency", 0.4);
    params.emplace("lockAt", 0.0);
    return params;
}

// Straight strands grown up from a plane scalp (+Y), and nodes after them.
struct ShapeGraph {
    Graph g;
    ExternalInputs ext;
    NodeId scalp = 0, scatter = 0, segmentsNode = 0;

    explicit ShapeGraph(double density = 200.0) {
        ext.set("scalp", test::makePlane(8), 1);
        scalp = g.addNode(op::kScalp);
        scatter = g.addNode(op::kScatter);
        g.node(scatter).params().set("density", density);
        segmentsNode = g.addNode(op::kResample);  // unconnected: it only holds the strands' segments
        g.node(segmentsNode).params().set("segments", std::int64_t{31});
        g.connect(scalp, scatter, 0);
    }
    NodeId add(const char* type, NodeId input, const std::map<std::string, ParamValue>& params = {}) {
        const NodeId id = g.addNode(type);
        g.connect(input, id, 0);
        for (const auto& [k, v] : std::string(type) == op::kCurl ? curlAsBefore(params) : params) g.node(id).params().set(k, v);
        return id;
    }
    StrandsPtr eval(NodeId id) {
        EvalContext ctx;
        ctx.externals = &ext;
        return g.evaluateStrands(id, ctx);
    }
    std::string note(NodeId id) {
        eval(id);
        for (const auto& [node, text] : g.lastNotes()) {
            if (node == id) return text;
        }
        return {};
    }
};

// Point i of strand s moved by the node: after minus before.
Vec3f moved(const StrandSet& after, const StrandSet& before, std::size_t s, std::size_t i) {
    return after.strandPoints(s)[i] - before.strandPoints(s)[i];
}

// Eight strands along one curved shape (bent in two planes), sampled at `n` points evenly by
// parameter (not by arc length, as nodes upstream leave them), in two clumps of four, curled.
std::shared_ptr<StrandSet> bends(std::size_t n) {
    auto strands = std::make_shared<StrandSet>();
    std::vector<float>& ids = strands->addStrandChannel("clumpId", -1.0f);
    for (int k = 0; k < 8; ++k) {
        std::vector<Vec3f> pts(n);
        for (std::size_t i = 0; i < n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n - 1);
            const float lean = 0.05f * static_cast<float>(k);
            pts[i] = Vec3f(0.4f * std::sin(1.5f * t) + 0.3f * static_cast<float>(k), 2.0f * t, (0.3f + lean) * (1.0f - std::cos(2.0f * t * t)));
        }
        strands->addStrand(static_cast<StrandId>(k + 1), pts);
        ids.push_back(static_cast<float>(k / 4));
    }
    return strands;
}
StrandsPtr curledBends(std::size_t n, const std::map<std::string, ParamValue>& params) {
    auto curl = OperatorRegistry::instance().create(op::kCurl);
    for (const auto& [k, v] : curlAsBefore(params)) curl->params().set(k, v);
    EvalContext ctx;
    return valueAs<StrandsPtr>(curl->evaluate(ctx, {Value(StrandsPtr(bends(n)))}));
}

TEST(Curl, ChangedStrandsCurlAgainWithThePointsTheyHad) {
    // Points added (1.8 points a turn coming in): strands moved a little curl again into the last
    // result, as a full evaluation makes them; a strand whose count changes, into the last result
    // laid out anew, said as recounted (StrandChanges::recounted). Evenly spaced, and tightening
    // toward the tip at random spacing.
    for (const bool spaced : {false, true}) {
        SCOPED_TRACE(spaced ? "spaced" : "even");
        auto curl = OperatorRegistry::instance().create(op::kCurl);
        curl->params().set("radius", 0.1);
        curl->params().set("frequency", 4.0);
        if (spaced) {
            curl->params().set("frequencyProfile", Ramp{{0.0f, 0.3f}, {1.0f, 1.0f}});
            curl->params().set("spacingRandom", 0.6);
        }
        EvalContext ctx;
        const std::shared_ptr<StrandSet> before = bends(17);
        const StrandsPtr last = valueAs<StrandsPtr>(curl->evaluate(ctx, {Value(StrandsPtr(before))}));
        ASSERT_GT(last->pointCount(), before->pointCount());
        for (const float push : {0.001f, 0.5f}) {
            auto moved = std::make_shared<StrandSet>(*before);
            for (const std::size_t s : {1u, 5u}) {
                Vec3f* p = moved->strandPoints(s);
                for (std::size_t i = 1; i < 17; ++i) p[i] = p[i] + Vec3f(push, 0.0f, 0.0f) * static_cast<float>(i) * (1.0f + p[i].y);
            }
            IncrementalInputs incremental;
            incremental.previous = Value(last);
            incremental.inputs.push_back(std::make_shared<const StrandChanges>(StrandChanges::listed({1, 5})));
            Value got;
            StrandChanges changed;
            const bool done = curl->evaluateIncremental(ctx, {Value(StrandsPtr(moved))}, incremental, &got, &changed);
            const StrandsPtr fresh = valueAs<StrandsPtr>(curl->evaluate(ctx, {Value(StrandsPtr(moved))}));
            ASSERT_TRUE(done);
            const StrandsPtr out = valueAs<StrandsPtr>(got);
            ASSERT_EQ(out->offsets(), fresh->offsets());
            EXPECT_EQ(out->positions(), fresh->positions());
            EXPECT_EQ(out->widths(), fresh->widths());
            EXPECT_EQ(out->contentHash(), fresh->contentHash());
            EXPECT_EQ(changed.strands, (std::vector<std::uint32_t>{1, 5}));
            if (push < 0.01f) {
                EXPECT_FALSE(changed.all);
                EXPECT_EQ(fresh->pointCount(), last->pointCount());
            } else {
                // Stretched to many more turns: more points, another layout.
                EXPECT_NE(fresh->pointCount(), last->pointCount());
                EXPECT_TRUE(changed.all && changed.recounted);
            }
        }
    }
}

TEST(Curl, ConvergesToOneCurveAtAnyPointCount) {
    // The curl is a curve of the strand's own shape, not of its points: at 17 to 129 points each
    // point lies on the curl made at 257 (its point at the same share), off it by the smooth
    // curve's own approximation alone, far below the chords of a turn at that count, and from 33
    // points on (an axis of 32 samples on the strand's curve, as at 257) falling about threefold
    // or more with each doubling (as fast as a polyline's chords close in on the curve, O(1/n²),
    // give or take; the curl before halved, O(1/n), from a kink at the root and frames of the
    // points).
    for (const char* coherence : {"strand", "clump"}) {
        for (const char* shape : {"helix", "wave", "zigzag"}) {
            const std::map<std::string, ParamValue> params{{"radius", 0.1},           {"frequency", 2.0},
                                                           {"shape", std::string(shape)}, {"coherence", std::string(coherence)},
                                                           {"tolerance", 0.0},        {"profile", Ramp{{0.0f, 0.2f}, {0.3f, 1.0f}}}};
            const StrandsPtr dense = curledBends(257, params);
            double previous = 0.0;
            for (const std::size_t n : {17u, 33u, 65u, 129u}) {
                const StrandsPtr coarse = curledBends(n, params);
                const std::size_t step = 256 / (n - 1);
                double worst = 0.0;
                for (std::size_t s = 0; s < coarse->strandCount(); ++s) {
                    for (std::size_t i = 0; i < n; ++i) {
                        worst = std::max(worst, double((coarse->strandPoints(s)[i] - dense->strandPoints(s)[i * step]).length()));
                    }
                }
                // The chord of a turn sampled at this many points (about 4.4 turns along the strand).
                const double chord = 0.1 * (1.0 - std::cos(3.14159265 * 4.4 / double(n - 1)));
                std::printf("%s %s n %zu: off the dense curl %.2e (chord %.2e)\n", coherence, shape, n, worst, chord);
                EXPECT_LT(worst, 0.25 * chord) << coherence << " " << shape << " at " << n << " points";
                if (n > 33) EXPECT_LT(worst, 0.45 * previous) << coherence << " " << shape << " at " << n << " points";
                previous = worst;
            }
        }
    }
}

// The farthest any point of `dense` is from the polyline q.
float farthestFrom(const Vec3f* dense, std::size_t n, const Vec3f* q, std::size_t m) {
    float worst = 0.0f;
    for (std::size_t i = 0; i < n; ++i) {
        float best = 1e30f;
        for (std::size_t s = 0; s + 1 < m; ++s) {
            const Vec3f ab = q[s + 1] - q[s];
            const float len2 = ab.dot(ab);
            const float u = len2 > 0.0f ? std::clamp((dense[i] - q[s]).dot(ab) / len2, 0.0f, 1.0f) : 0.0f;
            best = std::min(best, (dense[i] - (q[s] + ab * u)).length());
        }
        worst = std::max(worst, best);
    }
    return worst;
}

TEST(Curl, AddsPointsWhereATurnHasTooFew) {
    // About 9 turns over 16 segments (1.8 points a turn: a polyline of them is no curl at all):
    // by default Curl adds points to keep 4 a turn (tolerance 0.3: no curl aliases into another),
    // with tolerance 0.1 to keep 7 (a segment strays at most a tenth of the radius from the
    // curl), each on the curl the strands make at 256 segments.
    for (const char* coherence : {"strand", "clump"}) {
        const std::map<std::string, ParamValue> params{{"radius", 0.1}, {"frequency", 4.0}, {"coherence", std::string(coherence)},
                                                       {"randomness", 0.0}, {"tolerance", 0.1}};
        auto with = [&](std::map<std::string, ParamValue> more) {
            for (const auto& [k, v] : params) more.emplace(k, v);
            return more;
        };
        const StrandsPtr dense = curledBends(257, with({{"tolerance", 0.0}}));
        const StrandsPtr own = curledBends(17, with({{"tolerance", 0.0}}));
        const StrandsPtr added = curledBends(17, with({}));
        const StrandsPtr fewer = curledBends(17, with({{"tolerance", 0.3}}));
        const StrandsPtr capped = curledBends(17, with({{"maxSegments", std::int64_t{40}}}));
        for (std::size_t s = 0; s < added->strandCount(); ++s) {
            ASSERT_EQ(own->strandPointCount(s), 17u);
            const std::size_t n = added->strandPointCount(s);
            EXPECT_GE(n, 17u * 3) << coherence;
            EXPECT_LT(fewer->strandPointCount(s), n) << coherence;
            EXPECT_GE(fewer->strandPointCount(s), 17u * 2) << coherence;
            // At 4 a turn, within the chord a square leaves (r (1 - cos(pi / 4)) = 0.029).
            EXPECT_LT(farthestFrom(dense->strandPoints(s), 257, fewer->strandPoints(s), fewer->strandPointCount(s)), 0.032f);
            EXPECT_LE(capped->strandPointCount(s), 41u) << coherence;
            EXPECT_GT(capped->strandPointCount(s), 17u) << coherence;
            EXPECT_EQ(added->strandPoints(s)[0], own->strandPoints(s)[0]);  // the root stays
            // The curl the dense strands make, within the chord a 7-gon leaves (r (1 - cos(pi / 7))
            // = 0.0099): the added points lie on it.
            const float off = farthestFrom(dense->strandPoints(s), 257, added->strandPoints(s), n);
            const float aliased = farthestFrom(dense->strandPoints(s), 257, own->strandPoints(s), 17);
            EXPECT_LT(off, 0.012f) << coherence << " strand " << s;
            EXPECT_GT(aliased, 0.05f) << coherence << " strand " << s;
            // Each point the dense curl's own, off it by its chords alone.
            EXPECT_LT(farthestFrom(added->strandPoints(s), n, dense->strandPoints(s), 257), 2e-3f) << coherence << " strand " << s;
        }
    }
}

TEST(Curl, AddedPointsCarryTheStrandsWidthsAndChannels) {
    auto strands = std::make_shared<StrandSet>();
    std::vector<Vec3f> pts;
    std::vector<float> widths;
    for (int i = 0; i <= 8; ++i) {
        pts.emplace_back(0.0f, 0.25f * static_cast<float>(i), 0.0f);
        widths.push_back(0.01f + 0.001f * static_cast<float>(i));
    }
    strands->addStrand(1, pts, widths);
    std::vector<float>& shade = strands->addPointChannel("shade");
    for (int i = 0; i <= 8; ++i) shade[static_cast<std::size_t>(i)] = static_cast<float>(i);
    strands->addStrandChannel("tag", 0.0f)[0] = 7.0f;
    auto curl = OperatorRegistry::instance().create(op::kCurl);
    curl->params().set("frequency", 6.0);
    curl->params().set("radius", 0.05);
    EvalContext ctx;
    const StrandsPtr out = valueAs<StrandsPtr>(curl->evaluate(ctx, {Value(StrandsPtr(strands))}));
    const std::size_t n = out->strandPointCount(0);
    ASSERT_GT(n, 9u);
    ASSERT_TRUE(out->validate());
    EXPECT_NE(curl->note(ctx).find("added points to 1 strand"), std::string::npos) << curl->note(ctx);
    EXPECT_EQ((*out->strandChannel("tag"))[0], 7.0f);
    const std::vector<float>& outShade = *out->pointChannel("shade");
    for (std::size_t k = 1; k < n; ++k) {
        // Along the strand, as the channel and the widths are: each the same share between its two
        // incoming points.
        EXPECT_GE(outShade[k], outShade[k - 1]);
        EXPECT_NEAR(out->widths()[k], 0.01f + 0.001f * outShade[k], 1e-6f);
    }
    EXPECT_EQ(outShade.front(), 0.0f);
    EXPECT_EQ(outShade.back(), 8.0f);
}

TEST(Curl, AZigzagKeepsItsKinks) {
    // Straight strands, a zigzag of 3 turns a unit over 31 segments (about 10 points a turn, so
    // the segments cut its kinks, by up to a fifth of its radius): with the tolerance (0.1) Curl
    // adds a point at each kink cut by more, so every kink past the ease keeps 90% of its peak;
    // with the strands' own points alone some fall short.
    ShapeGraph sg;
    const StrandsPtr before = sg.eval(sg.scatter);
    const std::map<std::string, ParamValue> common{{"shape", std::string("zigzag")}, {"radius", 0.05}, {"randomness", 0.0},
                                                   {"phaseRandom", 0.0}, {"phase", 0.1}, {"frequency", 3.0},
                                                   {"profile", Ramp::constant(1.0f)}, {"tolerance", 0.1}};
    // The farthest strand s reaches from its straight base line near `arc` along it.
    auto reach = [&](const StrandSet& out, std::size_t s, float arc) {
        const Vec3f root = before->strandPoints(s)[0];
        const Vec3f axis = (before->strandPoints(s)[before->strandPointCount(s) - 1] - root).normalized();
        float most = 0.0f;
        for (std::size_t i = 0; i < out.strandPointCount(s); ++i) {
            const Vec3f d = out.strandPoints(s)[i] - root;
            if (std::fabs(d.dot(axis) - arc) < 0.04f) most = std::max(most, (d - axis * d.dot(axis)).length());
        }
        return most;
    };
    auto kinked = common;
    const StrandsPtr withKinks = sg.eval(sg.add(op::kCurl, sg.scatter, kinked));
    kinked["tolerance"] = 0.0;
    const StrandsPtr without = sg.eval(sg.add(op::kCurl, sg.scatter, kinked));
    std::size_t fallShort = 0;
    for (std::size_t s = 0; s < before->strandCount(); ++s) {
        const float total = arcLength(before->strandPoints(s), before->strandPointCount(s));
        // Kinks past the ease (a quarter turn), at 0.1 + k/2 turns.
        for (int k = 0; k < 64; ++k) {
            const float arc = (0.25f - 0.1f + 0.5f * static_cast<float>(k)) / 3.0f;
            if (!(arc > 0.25f / 3.0f + 1e-3f && arc < total - 0.04f)) continue;
            EXPECT_GE(reach(*withKinks, s, arc), 0.9f * 0.05f - 1e-4f) << "strand " << s << " kink " << k;
            fallShort += reach(*without, s, arc) < 0.9f * 0.05f - 1e-4f;
        }
        EXPECT_GT(withKinks->strandPointCount(s), before->strandPointCount(s)) << "strand " << s;
        EXPECT_EQ(without->strandPointCount(s), before->strandPointCount(s)) << "strand " << s;
    }
    EXPECT_GT(fallShort, 0u);
}

// ---- The spacing: frequencyProfile and spacingRandom (curl_phase.h) ----------------------------

TEST(Curl, SpacingConvergesToOneCurveAtAnyPointCount) {
    // Curls tightening toward the tip (frequencyProfile: smooth, and straight with a key between
    // the axis's samples) and spaced at random along each strand (spacingRandom): the angle is the
    // integral of the local frequency along the axis, so, as Curl.ConvergesToOneCurveAtAnyPointCount,
    // each point at 17 to 129 points lies on the curl made at 257 (its point at the same share), off
    // it by the smooth curve's own approximation alone, falling twofold or more with each doubling
    // from 33 on (the turns here up to 4 a unit). Weighted too (weight 1.5 along +Y, the way
    // these strands run: the stretch joins the profiled arc, so the same holds).
    Ramp straight{{0.0f, 0.3f}, {0.37f, 1.0f}, {1.0f, 0.6f}};
    straight.straight = true;
    const Ramp profiles[] = {Ramp{{0.0f, 0.2f}, {0.5f, 0.55f}, {1.0f, 1.0f}}, straight};
    double length = 0.0;  // the longest strand
    const std::shared_ptr<StrandSet> shape257 = bends(257);
    for (std::size_t s = 0; s < shape257->strandCount(); ++s) length = std::max(length, double(arcLength(shape257->strandPoints(s), 257)));
    for (const char* coherence : {"strand", "clump"}) {
        for (const char* shape : {"helix", "wave", "zigzag", "coil"}) {
            for (std::size_t p = 0; p < 3; ++p) {
                std::map<std::string, ParamValue> params{
                    {"radius", 0.1},           {"coilWidths", 0.1},       {"frequency", 2.0},
                    {"spacingRandom", 0.8},    {"shape", std::string(shape)}, {"coherence", std::string(coherence)},
                    {"tolerance", 0.0},        {"profile", Ramp{{0.0f, 0.2f}, {0.3f, 1.0f}}}, {"frequencyProfile", profiles[p % 2]}};
                if (p == 2) {  // weighted
                    params["weight"] = 1.5;
                    params["weightDirection"] = Vec3f{0.0f, 1.0f, 0.0f};
                }
                const StrandsPtr dense = curledBends(257, params);
                double previous = 0.0;
                for (const std::size_t n : {17u, 33u, 65u, 129u}) {
                    const StrandsPtr coarse = curledBends(n, params);
                    const std::size_t step = 256 / (n - 1);
                    double worst = 0.0;
                    for (std::size_t s = 0; s < coarse->strandCount(); ++s) {
                        for (std::size_t i = 0; i < n; ++i) {
                            worst = std::max(worst, double((coarse->strandPoints(s)[i] - dense->strandPoints(s)[i * step]).length()));
                        }
                    }
                    // The chord of a turn at the tightest (the frequency at most varied by
                    // randomness, times the profile's peak, 1, times 1 + spacingRandom).
                    const double perSegment = 2.0 * 1.15 * 1.8 * length / double(n - 1);
                    const double chord = 0.1 * (1.0 - std::cos(3.14159265 * std::min(perSegment, 1.0)));
                    std::printf("%s %s profile %zu n %zu: off the dense curl %.2e (chord %.2e)\n", coherence, shape, p, n, worst, chord);
                    EXPECT_LT(worst, 0.25 * chord) << coherence << " " << shape << " profile " << p << " at " << n << " points";
                    if (n > 33) EXPECT_LT(worst, 0.5 * previous) << coherence << " " << shape << " profile " << p << " at " << n << " points";
                    previous = worst;
                }
            }
        }
    }
}

TEST(Curl, PhaseNeverTurnsBack) {
    // The spacing's closed form (curl_phase.h): the turns are the integral of the local frequency
    // (their slope is it, to a central difference), keep the frequency's sign and never turn back
    // (|n| < 1 at spacingRandom 1).
    for (const std::uint32_t key : {1u, 77u, 0xDEADBEEFu, curlSpacingKey(0.1f, 0.7f, 0.3f, 0.9f)}) {
        for (const float frequency : {2.5f, -1.7f}) {
            for (const float spacing : {0.3f, 1.0f}) {
                const float sign = frequency < 0.0f ? -1.0f : 1.0f;
                const float step = 0.01f / std::fabs(frequency);  // a hundredth of a turn
                float last = 0.0f;
                for (int k = 1; k < 20000; ++k) {  // 200 turns
                    const float w = step * static_cast<float>(k);
                    const float turns = curlTurns(frequency, w, spacing, key);
                    ASSERT_GE(sign * (turns - last), -1e-5f) << "key " << key << " at " << w;
                    last = turns;
                    const float n = curlSpacingRate(key, std::fabs(frequency) * w);
                    ASSERT_LT(std::fabs(n), 1.0f);
                    if (k < 400 && k % 7 == 0) {
                        const double slope = (double(curlTurns(frequency, w + step, spacing, key)) - double(curlTurns(frequency, w - step, spacing, key))) /
                                             (2.0 * double(step));
                        EXPECT_NEAR(slope, curlLocalFrequency(frequency, 1.0f, w, spacing, key), 2e-3 * std::fabs(frequency)) << "key " << key << " at " << w;
                        EXPECT_NEAR(curlAngle(frequency, w, 0.3f, spacing, key), 0.3f + kTwoPi * turns, 1e-4f);
                    }
                }
            }
        }
    }
    // A helix about straight strands (constant frames: its angle read off each offset), tightening
    // past a stretch of no turns at all (frequencyProfile 0) at the most random spacing: each step
    // along the strand turns it on, or not at all, never back.
    ShapeGraph sg;
    const StrandsPtr before = sg.eval(sg.scatter);
    Ramp stops{{0.0f, 0.5f}, {0.4f, 0.0f}, {0.6f, 0.0f}, {1.0f, 1.0f}};
    stops.straight = true;
    const NodeId curl = sg.add(op::kCurl, sg.scatter,
                               {{"radius", 0.05}, {"randomness", 0.0}, {"phaseRandom", 0.0}, {"frequency", 4.0},
                                {"spacingRandom", 1.0}, {"frequencyProfile", stops}, {"tolerance", 0.0}});
    const StrandsPtr out = sg.eval(curl);
    std::size_t stopped = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s);
        const Vec3f along = (before->strandPoints(s)[n - 1] - before->strandPoints(s)[0]).normalized();
        const Vec3f a = moved(*out, *before, s, n - 1).normalized(), b = along.cross(a);
        float previous = 0.0f;
        bool first = true;
        for (std::size_t i = 1; i < n; ++i) {
            const Vec3f d = moved(*out, *before, s, i);
            if (d.length() < 1e-4f) continue;  // (at the root: no radius yet)
            const float angle = std::atan2(d.dot(b), d.dot(a));
            if (!first) {
                float turn = angle - previous;
                while (turn <= -kTwoPi / 2.0f) turn += kTwoPi;
                while (turn > kTwoPi / 2.0f) turn -= kTwoPi;
                EXPECT_GE(turn, -1e-4f) << "strand " << s << " point " << i;
                const float t0 = static_cast<float>(i - 1) / static_cast<float>(n - 1), t1 = static_cast<float>(i) / static_cast<float>(n - 1);
                if (t0 >= 0.4f && t1 <= 0.6f) {
                    EXPECT_NEAR(turn, 0.0f, 1e-3f) << "strand " << s << " point " << i;  // no turns where the profile is 0
                    ++stopped;
                }
            }
            previous = angle;
            first = false;
        }
    }
    EXPECT_GT(stopped, 0u);
}

TEST(Curl, FrequencyProfileTightensTowardTheTip) {
    // About straight strands of evenly spaced points (length L), frequency 3f and frequencyProfile
    // rising from a third at the root to all of it at the tip: the angle at share t is
    // 2 pi f L (t + t²) + phase, the integral of the local frequency f (1 + 2t). A zigzag's kinks
    // there (where the angle is pi/2 + k pi) keep their peaks with the tolerance's points, however
    // tight they get.
    ShapeGraph sg;
    const StrandsPtr before = sg.eval(sg.scatter);
    const Ramp rising{{0.0f, 1.0f / 3.0f}, {1.0f, 1.0f}};
    const float f = 2.0f, phase = 0.1f;
    const NodeId helix = sg.add(op::kCurl, sg.scatter,
                                {{"radius", 0.05}, {"randomness", 0.0}, {"phaseRandom", 0.0}, {"phase", double(phase)},
                                 {"frequency", 3.0 * f}, {"frequencyProfile", rising}, {"tolerance", 0.0}});
    const StrandsPtr out = sg.eval(helix);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s);
        const float length = arcLength(before->strandPoints(s), n);
        const Vec3f along = (before->strandPoints(s)[n - 1] - before->strandPoints(s)[0]).normalized();
        // From a point past the ease (the profile's radius full from a quarter of the strand on).
        const std::size_t from = (n - 1) / 3;
        const Vec3f a = moved(*out, *before, s, from).normalized(), b = along.cross(a);
        auto expected = [&](std::size_t i) {
            const float t = static_cast<float>(i) / static_cast<float>(n - 1);
            return kTwoPi * f * length * (t + t * t);
        };
        float unwrapped = 0.0f, previous = 0.0f;
        for (std::size_t i = from + 1; i < n; ++i) {
            const Vec3f d = moved(*out, *before, s, i);
            const float angle = std::atan2(d.dot(b), d.dot(a));
            float turn = angle - previous;
            while (turn <= -kTwoPi / 2.0f) turn += kTwoPi;
            while (turn > kTwoPi / 2.0f) turn -= kTwoPi;
            unwrapped += turn;
            previous = angle;
            EXPECT_NEAR(unwrapped, expected(i) - expected(from), 2e-3f) << "strand " << s << " point " << i;
        }
    }
    // The zigzag's kinks.
    auto reach = [&](const StrandSet& curled, std::size_t s, float arc) {
        const Vec3f root = before->strandPoints(s)[0];
        const Vec3f axis = (before->strandPoints(s)[before->strandPointCount(s) - 1] - root).normalized();
        float most = 0.0f;
        for (std::size_t i = 0; i < curled.strandPointCount(s); ++i) {
            const Vec3f d = curled.strandPoints(s)[i] - root;
            if (std::fabs(d.dot(axis) - arc) < 0.01f) most = std::max(most, (d - axis * d.dot(axis)).length());
        }
        return most;
    };
    std::map<std::string, ParamValue> zigzag{{"shape", std::string("zigzag")}, {"radius", 0.05}, {"randomness", 0.0},
                                             {"phaseRandom", 0.0}, {"phase", double(phase)}, {"frequency", 3.0 * f},
                                             {"profile", Ramp::constant(1.0f)}, {"frequencyProfile", rising}, {"tolerance", 0.1}};
    const StrandsPtr withKinks = sg.eval(sg.add(op::kCurl, sg.scatter, zigzag));
    zigzag["tolerance"] = 0.0;
    const StrandsPtr without = sg.eval(sg.add(op::kCurl, sg.scatter, zigzag));
    std::size_t kinks = 0, fallShort = 0;
    for (std::size_t s = 0; s < before->strandCount(); ++s) {
        const std::size_t n = before->strandPointCount(s);
        const float length = arcLength(before->strandPoints(s), n);
        // Kink k at angle pi/2 + k pi: the turns 2 f L (t + t²) + 2 phase = k + 1/2.
        for (int k = 0; k < 64; ++k) {
            const float c = (static_cast<float>(k) + 0.5f) / 2.0f - phase;  // in turns from the start
            const float t = 0.5f * (-1.0f + std::sqrt(1.0f + 4.0f * c / (f * length)));
            if (!(c > 0.0f) || !(t * f * length * (1.0f + t) > 0.25f + 1e-3f) || t > 1.0f - 0.04f) continue;  // past the ease, before the tip
            ++kinks;
            EXPECT_GE(reach(*withKinks, s, t * length), 0.9f * 0.05f - 1e-4f) << "strand " << s << " kink " << k;
            fallShort += reach(*without, s, t * length) < 0.9f * 0.05f - 1e-4f;
        }
    }
    EXPECT_GT(kinks, before->strandCount() * 4);
    EXPECT_GT(fallShort, 0u);
}

TEST(Curl, AddsPointsWhereTheTurnsAreTighter) {
    // Curls tightening toward the tip (and spaced at random): the points a turn the tolerance asks
    // for follow the local frequency, so a strand gets the points its tightest turns need (more
    // than at its root's frequency, no more than at its tip's everywhere), and each lies on the
    // curl the strands make at 256 segments.
    for (const char* coherence : {"strand", "clump"}) {
        for (const double spacing : {0.0, 0.7}) {
            SCOPED_TRACE(std::string(coherence) + " spacing " + std::to_string(spacing));
            const std::map<std::string, ParamValue> params{{"radius", 0.1},      {"frequency", 5.0},
                                                           {"coherence", std::string(coherence)},
                                                           {"randomness", 0.0},  {"tolerance", 0.1},
                                                           {"spacingRandom", spacing},
                                                           {"frequencyProfile", Ramp{{0.0f, 0.1f}, {1.0f, 1.0f}}}};
            auto with = [&](std::map<std::string, ParamValue> more) {
                for (const auto& [k, v] : params) more.emplace(k, v);
                return more;
            };
            const StrandsPtr dense = curledBends(257, with({{"tolerance", 0.0}}));
            const StrandsPtr tight = curledBends(17, with({}));
            const StrandsPtr loose = curledBends(17, with({{"frequencyProfile", Ramp::constant(0.1f)}, {"spacingRandom", 0.0}}));
            const StrandsPtr everywhere =
                curledBends(17, with({{"frequency", 5.0 * (1.0 + spacing)}, {"frequencyProfile", Ramp::constant(1.0f)}, {"spacingRandom", 0.0}}));
            for (std::size_t s = 0; s < tight->strandCount(); ++s) {
                const std::size_t n = tight->strandPointCount(s);
                EXPECT_GT(n, loose->strandPointCount(s)) << "strand " << s;
                EXPECT_LE(n, everywhere->strandPointCount(s)) << "strand " << s;
                // Within the chord a 7-gon leaves (r (1 - cos(pi / 7)) = 0.0099).
                EXPECT_LT(farthestFrom(dense->strandPoints(s), 257, tight->strandPoints(s), n), 0.012f) << "strand " << s;
                // Each point the dense curl's own, off it by the dense polyline's chords alone (at
                // its tightest, 8.5 turns a unit with the spacing's noise: r (1 - cos(pi 8.5 L / 256)),
                // up to 2.6e-3).
                EXPECT_LT(farthestFrom(tight->strandPoints(s), n, dense->strandPoints(s), 257), spacing > 0.0 ? 3.5e-3f : 2e-3f) << "strand " << s;
            }
        }
    }
}

TEST(Curl, ClumpCoherenceSharesTheSpacing) {
    // Curling coherently, every member of a clump takes the same offset at the same point with the
    // spacing tightening and varying at random too (one noise a clump); on their own they differ,
    // and the spacing's noise changes the curls.
    ShapeGraph sg;
    const NodeId clump = sg.g.addNode(op::kClump);
    sg.g.connect(sg.scatter, clump, 0);
    sg.g.node(clump).params().set("count", std::int64_t{6});
    sg.g.node(clump).params().set("strength", 0.0);
    const std::map<std::string, ParamValue> common{{"radius", 0.05},
                                                   {"profile", Ramp::constant(1.0f)},
                                                   {"frequency", 3.0},
                                                   {"spacingRandom", 1.0},
                                                   {"frequencyProfile", Ramp{{0.0f, 0.33f}, {1.0f, 1.0f}}}};
    auto coherent = common;
    coherent["coherence"] = std::string("clump");
    auto even = coherent;
    even["spacingRandom"] = 0.0;
    const NodeId together = sg.add(op::kCurl, clump, coherent), alone = sg.add(op::kCurl, clump, common),
                 evenly = sg.add(op::kCurl, clump, even);
    const StrandsPtr before = sg.eval(clump), out = sg.eval(together), own = sg.eval(alone), plain = sg.eval(evenly);
    const std::vector<float>& ids = *before->strandChannel("clumpId");
    std::map<long long, std::size_t> first;
    std::size_t members = 0, apartAlone = 0, respaced = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        float noise = 0.0f;
        for (std::size_t i = 1; i < out->strandPointCount(s); ++i) noise = std::max(noise, (out->strandPoints(s)[i] - plain->strandPoints(s)[i]).length());
        respaced += noise > 1e-2f;
        const auto [it, fresh] = first.emplace(std::llround(ids[s]), s);
        if (fresh) continue;
        ++members;
        const std::size_t m = it->second;
        float worst = 0.0f, worstAlone = 0.0f;
        for (std::size_t i = 1; i < out->strandPointCount(s); ++i) {
            worst = std::max(worst, (moved(*out, *before, s, i) - moved(*out, *before, m, i)).length());
            worstAlone = std::max(worstAlone, (moved(*own, *before, s, i) - moved(*own, *before, m, i)).length());
        }
        EXPECT_LT(worst, 1e-5f) << "strand " << s << " and " << m;
        apartAlone += worstAlone > 1e-2f;
    }
    EXPECT_GT(members, out->strandCount() / 2);
    EXPECT_GT(apartAlone, members / 2);
    EXPECT_GT(respaced, out->strandCount() / 2);
}

TEST(Curl, SpacingIsScaleInvariant) {
    // The spacing's noise runs in turns, the profile by the share of the strand: the strands k times
    // larger, with k times the radius and a k-th of the frequency, curl k times larger.
    const float k = 2.5f;
    for (const char* coherence : {"strand", "clump"}) {
        std::map<std::string, ParamValue> params{{"radius", 0.1},
                                                 {"frequency", 1.5},
                                                 {"spacingRandom", 0.8},
                                                 {"coherence", std::string(coherence)},
                                                 {"frequencyProfile", Ramp{{0.0f, 0.2f}, {0.5f, 0.55f}, {1.0f, 1.0f}}}};
        auto curl = OperatorRegistry::instance().create(op::kCurl);
        for (const auto& [name, v] : params) curl->params().set(name, v);
        EvalContext ctx;
        const std::shared_ptr<StrandSet> small = bends(33);
        const StrandsPtr base = valueAs<StrandsPtr>(curl->evaluate(ctx, {Value(StrandsPtr(small))}));
        auto large = std::make_shared<StrandSet>(*small);
        for (Vec3f& p : large->mutablePositions()) p = p * k;
        curl->params().set("radius", 0.1 * k);
        curl->params().set("frequency", 1.5 / k);
        const StrandsPtr scaled = valueAs<StrandsPtr>(curl->evaluate(ctx, {Value(StrandsPtr(large))}));
        ASSERT_EQ(scaled->offsets(), base->offsets());
        float worst = 0.0f;
        for (std::size_t p = 0; p < base->pointCount(); ++p) worst = std::max(worst, (scaled->positions()[p] - base->positions()[p] * k).length());
        EXPECT_LT(worst, 2e-5f * k) << coherence;
    }
}

// Six strands `length` long hanging from roots on a plane at y = 0, `n` points each: straight down
// (`sway` 0) or swaying in x and z, in two clumps of three (clumpId); with `up`, pointing up instead.
std::shared_ptr<StrandSet> hanging(std::size_t n, float length, float sway = 0.0f, bool up = false) {
    auto strands = std::make_shared<StrandSet>();
    std::vector<float>& ids = strands->addStrandChannel("clumpId", -1.0f);
    for (int k = 0; k < 6; ++k) {
        std::vector<Vec3f> pts(n);
        for (std::size_t i = 0; i < n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n - 1);
            const float lean = sway > 0.0f ? 0.05f * static_cast<float>(k) : 0.0f;
            pts[i] = Vec3f(0.5f * static_cast<float>(k) + sway * std::sin(1.5f * t), (up ? 1.0f : -1.0f) * length * t,
                           (sway + lean) * (1.0f - std::cos(2.0f * t * t)));
        }
        strands->addStrand(static_cast<StrandId>(k + 1), pts);
        ids.back() = static_cast<float>(k / 3);
    }
    return strands;
}
StrandsPtr curled(const StrandsPtr& in, const std::map<std::string, ParamValue>& params, int version = 0) {
    auto curl = OperatorRegistry::instance().create(op::kCurl);
    if (version > 0) curl->setNodeVersion(version);  // (0: the newest)
    for (const auto& [k, v] : curlAsBefore(params)) curl->params().set(k, v);
    EvalContext ctx;
    return valueAs<StrandsPtr>(curl->evaluate(ctx, {Value(in)}));
}

// Strand s's length along its points, and its reach (root to tip).
float lengthOf(const StrandSet& c, std::size_t s) {
    const Vec3f* p = c.strandPoints(s);
    float total = 0.0f;
    for (std::size_t i = 1; i < c.strandPointCount(s); ++i) total += (p[i] - p[i - 1]).length();
    return total;
}
float reachOf(const StrandSet& c, std::size_t s) {
    const Vec3f* p = c.strandPoints(s);
    return (p[c.strandPointCount(s) - 1] - p[0]).length();
}

TEST(Curl, KeepLengthKeepsEachHairsLengthAndPullsItsReachIn) {
    // Hair 10 long, hanging straight or swaying, sampled densely (its chords short of the curve by
    // a thousandth): with keepLength (a new node's default) each curl keeps the hair's length, by
    // strand and by clump, for each shape, and pulls its reach in; a helix of radius 0.5 at 0.25
    // turns a unit of hair to sqrt(1 - (2 pi r f)^2) = 0.62 of it, a little more where it eases in
    // at the root. Off, as before: the hair grows, the reach stays.
    const float length = 10.0f;
    for (const float sway : {0.0f, 1.0f}) {
        const StrandsPtr in = hanging(401, length, sway);
        for (const char* coherence : {"strand", "clump"}) {
            for (const char* shape : {"helix", "wave", "zigzag"}) {
                SCOPED_TRACE(std::string(coherence) + " " + shape + (sway > 0.0f ? " swaying" : " straight"));
                const std::map<std::string, ParamValue> params{{"radius", 0.5},         {"frequency", 0.25},
                                                               {"randomness", 0.0},     {"tolerance", 0.0},
                                                               {"keepLength", true},
                                                               {"shape", std::string(shape)}, {"coherence", std::string(coherence)}};
                const StrandsPtr out = curled(in, params);
                for (std::size_t s = 0; s < out->strandCount(); ++s) {
                    EXPECT_NEAR(lengthOf(*out, s) / lengthOf(*in, s), 1.0f, 0.01f) << "strand " << s;
                    const float pulled = reachOf(*out, s) / reachOf(*in, s);
                    EXPECT_LT(pulled, 0.92f) << "strand " << s;
                    if (std::string(shape) == "helix" && sway == 0.0f) EXPECT_NEAR(pulled, 0.65f, 0.04f) << "strand " << s;
                }
                if (std::string(shape) == "helix" && std::string(coherence) == "strand") {
                    auto off = params;
                    off["keepLength"] = false;
                    off["frequency"] = 0.4;  // (the same curl, 0.4 turns a unit of reach)
                    const StrandsPtr before = curled(in, off);
                    for (std::size_t s = 0; s < out->strandCount(); ++s) {
                        EXPECT_GT(lengthOf(*before, s) / lengthOf(*in, s), 1.45f) << "strand " << s;
                        if (sway == 0.0f) EXPECT_NEAR(reachOf(*before, s), reachOf(*in, s), 0.02f) << "strand " << s;
                    }
                }
            }
        }
    }
}

TEST(Curl, KeepLengthHoldsACurlNoWiderThanItsHairAllows) {
    // Radius 2 at 0.25 turns a unit of hair would need a turn 12.6 around from 4 of hair: the
    // radius is held to what the hair allows (0.95 / (2 pi f) = 0.60), the length kept.
    const StrandsPtr in = hanging(401, 10.0f);
    const StrandsPtr out = curled(in, {{"radius", 2.0}, {"frequency", 0.25}, {"randomness", 0.0}, {"tolerance", 0.0}, {"keepLength", true}});
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        EXPECT_NEAR(lengthOf(*out, s) / lengthOf(*in, s), 1.0f, 0.01f) << "strand " << s;
        float widest = 0.0f;
        const Vec3f* p = out->strandPoints(s);
        for (std::size_t i = 0; i < out->strandPointCount(s); ++i) {
            widest = std::max(widest, Vec3f(p[i].x - p[0].x, 0.0f, p[i].z - p[0].z).length());
        }
        EXPECT_LT(widest, 0.95f / (kTwoPi * 0.25f) + 0.02f) << "strand " << s;
        EXPECT_GT(widest, 0.5f) << "strand " << s;
    }
}

TEST(Curl, KeepLengthReachesAlikeAtAnyPointCount) {
    // The same hair at 33 to 257 points reaches alike (each segment's reach integrated along the
    // curl, not from its chords): its tip within a hundredth of the hair's length of the densest.
    for (const char* shape : {"helix", "wave", "zigzag"}) {
        const std::map<std::string, ParamValue> params{{"radius", 0.3}, {"frequency", 0.5}, {"shape", std::string(shape)}, {"keepLength", true}};
        const StrandsPtr dense = curled(hanging(257, 10.0f, 0.5f), params);
        for (const std::size_t n : {33u, 65u, 129u}) {
            const StrandsPtr coarse = curled(hanging(n, 10.0f, 0.5f), params);
            for (std::size_t s = 0; s < coarse->strandCount(); ++s) {
                EXPECT_NEAR(reachOf(*coarse, s), reachOf(*dense, s), 0.1f) << shape << " at " << n << " points, strand " << s;
            }
        }
    }
}

TEST(Curl, KeepLengthFourSideBySideIsEachAlone) {
    // The CPU's four strands side by side (look.slang curlFourKeeping): what a strand gets alone
    // (curlStrandKeepingLength), to the bit, on its own points as the axis, on more points than
    // the axis has samples, and past the points it takes. By clump: strands 4 to 6 are 0 to 2
    // again, left over from the first four.
    for (const std::size_t n : {3u, 17u, 32u, 33u, 90u, 140u}) {
        for (const char* shape : {"helix", "wave", "zigzag"}) {
            SCOPED_TRACE(std::string(shape) + " at " + std::to_string(n) + " points");
            std::map<std::string, ParamValue> params{{"radius", 0.5}, {"frequency", 0.4}, {"randomness", 0.5}, {"tolerance", 0.0},
                                                     {"keepLength", true}, {"shape", std::string(shape)}};
            const StrandsPtr sway = hanging(n, 10.0f, 1.0f);
            auto four = std::make_shared<StrandSet>();
            for (std::size_t s = 0; s < 4; ++s) four->addStrand(static_cast<StrandId>(s + 1), {sway->strandPoints(s), sway->strandPoints(s) + n});
            const StrandsPtr together = curled(four, params);
            for (std::size_t s = 0; s < 4; ++s) {
                auto one = std::make_shared<StrandSet>();
                one->addStrand(static_cast<StrandId>(s + 1), {sway->strandPoints(s), sway->strandPoints(s) + n});
                const StrandsPtr alone = curled(one, params);
                for (std::size_t i = 0; i < n; ++i) ASSERT_EQ(together->strandPoints(s)[i], alone->strandPoints(0)[i]) << s << " at " << i;
            }
            auto clump = std::make_shared<StrandSet>();
            std::vector<float>& ids = clump->addStrandChannel("clumpId", -1.0f);
            for (std::size_t k = 0; k < 7; ++k) {
                clump->addStrand(static_cast<StrandId>(k + 1), {sway->strandPoints(k % 4), sway->strandPoints(k % 4) + n});
                ids.back() = 0.0f;
            }
            params["coherence"] = std::string("clump");
            const StrandsPtr locks = curled(clump, params);
            for (std::size_t k = 0; k < 3; ++k) {
                for (std::size_t i = 0; i < n; ++i) ASSERT_EQ(locks->strandPoints(k)[i], locks->strandPoints(k + 4)[i]) << k << " at " << i;
            }
        }
    }
}

TEST(Curl, SavedNodesKeepTheCurlTheyMade) {
    // A Curl saved before version 2 keeps its curl: keepLength off and 0.4 turns a unit of reach
    // by default (ParamSpec::formerDefault), as a new node with those set makes it.
    GraphDocument doc = loadGraphJson(R"({"nodes": [{"name": "old", "type": "Curl", "version": 1, "params": {}},
                                                    {"name": "new", "type": "Curl", "params": {}}], "output": "old"})");
    const ParamSet& old = doc.graph.node(doc.node("old")).params();
    const ParamSet& fresh = doc.graph.node(doc.node("new")).params();
    EXPECT_FALSE(old.getBool("keepLength"));
    EXPECT_DOUBLE_EQ(old.getDouble("frequency"), 0.4);
    EXPECT_TRUE(fresh.getBool("keepLength"));
    EXPECT_DOUBLE_EQ(fresh.getDouble("frequency"), 0.25);
    // Off, the curl exactly as version 1 made it (its own code path, curlStrand).
    const StrandsPtr in = hanging(129, 6.0f, 0.4f);
    auto saved = OperatorRegistry::instance().create(op::kCurl);
    saved->params() = old;
    EvalContext ctx;
    const StrandsPtr made = valueAs<StrandsPtr>(saved->evaluate(ctx, {Value(in)}));
    EXPECT_EQ(made->positions(), curled(in, {{"keepLength", false}, {"frequency", 0.4}})->positions());
    EXPECT_NE(curled(in, {{"keepLength", true}, {"frequency", 0.25}})->positions(), made->positions());
}

TEST(KeepLength, NoiseTwistAndClumpKeepEachHairsLength) {
    // Straight strands frizzed, clumped tight and twisted: with keepLength (new nodes' default)
    // every strand keeps the length it grew with, each segment its own; off, as before, the noise
    // and the twist lengthen the hair and the clump pulls it to its center's length.
    ShapeGraph sg;
    const StrandsPtr grown = sg.eval(sg.scatter);
    auto check = [&](const char* what, NodeId node, bool kept) {
        const StrandsPtr out = sg.eval(node);
        ASSERT_EQ(out->strandCount(), grown->strandCount()) << what;
        float worst = 0.0f, most = 0.0f;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            const float ratio = lengthOf(*out, s) / lengthOf(*grown, s);
            worst = std::max(worst, std::fabs(ratio - 1.0f));
            most = std::max(most, ratio);
        }
        if (kept) {
            EXPECT_LT(worst, 1e-4f) << what;
        } else {
            EXPECT_GT(worst, 0.01f) << what << ": as before, the hair's length changed";
        }
    };
    for (const bool keep : {true, false}) {
        SCOPED_TRACE(keep ? "keepLength" : "off");
        const NodeId noise = sg.add(op::kNoise, sg.scatter, {{"amplitude", 0.15}, {"frequency", 6.0}, {"keepLength", keep}});
        check("Noise", noise, keep);
        const NodeId clump = sg.add(op::kClump, sg.scatter, {{"strength", 1.0}, {"clumpBy", std::string("size")}, {"size", 1.0},
                                                             {"profile", Ramp::constant(1.0f)}, {"keepLength", keep}});
        check("Clump", clump, keep);
        const NodeId twist = sg.add(op::kTwist, sg.add(op::kClump, sg.scatter, {{"strength", 0.6}, {"keepLength", true}}),
                                    {{"turns", 2.0}, {"keepLength", keep}});
        check("Twist", twist, keep);
    }
}

TEST(KeepLength, SavedNodesKeepWhatTheyMade) {
    // Noise, Twist and Clump saved before keepLength (Noise 2, Twist 1, Clump 2) keep it off, so a
    // saved groom looks as it did; new ones have it on.
    GraphDocument doc = loadGraphJson(R"({"nodes": [{"name": "noise", "type": "Noise", "version": 2, "params": {}},
                                                    {"name": "twist", "type": "Twist", "version": 1, "params": {}},
                                                    {"name": "clump", "type": "Clump", "version": 2, "params": {}},
                                                    {"name": "newNoise", "type": "Noise", "params": {}},
                                                    {"name": "newTwist", "type": "Twist", "params": {}},
                                                    {"name": "newClump", "type": "Clump", "params": {}}], "output": "noise"})");
    for (const char* name : {"noise", "twist", "clump"}) EXPECT_FALSE(doc.graph.node(doc.node(name)).params().getBool("keepLength")) << name;
    for (const char* name : {"newNoise", "newTwist", "newClump"}) EXPECT_TRUE(doc.graph.node(doc.node(name)).params().getBool("keepLength")) << name;
}

TEST(Curl, WeightZeroIsTheCurlAsBefore) {
    // Weight 0 (the default), or no weightDirection: exactly the curl Curl always made, by strand
    // and by clump, spaced and profiled or not, for every shape.
    for (const char* coherence : {"strand", "clump"}) {
        for (const char* shape : {"helix", "zigzag", "coil"}) {
            for (const double spacing : {0.0, 0.6}) {
                SCOPED_TRACE(std::string(coherence) + " " + shape + " " + std::to_string(spacing));
                std::map<std::string, ParamValue> params{{"radius", 0.1},
                                                         {"frequency", 3.0},
                                                         {"coilWidths", 0.1},
                                                         {"shape", std::string(shape)},
                                                         {"coherence", std::string(coherence)},
                                                         {"spacingRandom", spacing}};
                if (spacing > 0.0) params["frequencyProfile"] = Ramp{{0.0f, 0.3f}, {1.0f, 1.0f}};
                const StrandsPtr in = hanging(17, 3.0f, 0.4f);
                const StrandsPtr plain = curled(in, params);
                auto zero = params;
                zero["weight"] = 0.0;
                zero["weightDirection"] = Vec3f{1.0f, 0.0f, 0.0f};
                auto nowhere = params;
                nowhere["weight"] = 1.0;
                nowhere["weightDirection"] = Vec3f{0.0f, 0.0f, 0.0f};
                EXPECT_EQ(curled(in, zero)->positions(), plain->positions());
                EXPECT_EQ(curled(in, nowhere)->positions(), plain->positions());
            }
        }
    }
}

TEST(Curl, Version1WeightSpreadsTheTurnsWhereHairHangsBelowThem) {
    // (Curl's version 1 weight: the turns below, scale-invariant.)
    auto curled1 = [](const StrandsPtr& in, const std::map<std::string, ParamValue>& params) { return curled(in, params, 1); };
    // Straight strands hanging down (length L, f turns a unit): with weight w the local pitch at
    // arc s is (1 + (w / 10) f (L - s)) times the plain one (all the turns below it hang straight
    // down), so the angle is 2 pi f W(s), W = ln((1 + k f L) / (1 + k f (L - s))) / (k f) with k =
    // w / 10: loose near the root, the plain spacing at the tip. The radius keeps a turn's wire
    // length: r' = sqrt(r² - (q² - 1) / (2 pi f)²) at the stretch q, narrowing toward the root
    // (here never below half of r, where it would ease to straight).
    const float length = 10.0f, f = 1.0f, r = 0.3f, w = 1.0f, k = w / 10.0f;
    const StrandsPtr in = hanging(257, length);
    const std::map<std::string, ParamValue> common{{"radius", double(r)},       {"frequency", double(f)},     {"randomness", 0.0},
                                                   {"phaseRandom", 0.0},        {"profile", Ramp::constant(1.0f)},
                                                   {"tolerance", 0.0}};
    auto weighted = common;
    weighted["weight"] = double(w);
    const StrandsPtr out = curled1(in, weighted), plain = curled1(in, common);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s);
        auto angleAt = [&](const StrandSet& c, std::size_t i) {
            const Vec3f d = c.strandPoints(s)[i] - in->strandPoints(s)[i];
            return std::atan2(d.z, d.x);
        };
        auto expected = [&](float arc) { return kTwoPi / k * std::log((1.0f + k * f * length) / (1.0f + k * f * (length - arc))); };
        const std::size_t from = (n - 1) / 10;
        float unwrapped = 0.0f, previous = angleAt(*out, from);
        float rootTurns = 0.0f, plainRootTurns = 0.0f;
        for (std::size_t i = from + 1; i < n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n - 1), arc = t * length;
            const float angle = angleAt(*out, i);
            float turn = angle - previous;
            while (turn <= -kTwoPi / 2.0f) turn += kTwoPi;
            while (turn > kTwoPi / 2.0f) turn -= kTwoPi;
            unwrapped += turn;
            previous = angle;
            EXPECT_NEAR(std::fabs(unwrapped), expected(arc) - expected(static_cast<float>(from) / static_cast<float>(n - 1) * length), 2e-3f) << "strand " << s << " point " << i;
            // The radius (past the ease) a turn's wire keeps at the stretch.
            const float q = 1.0f + k * f * (length - arc);
            const float want = std::sqrt(std::max(0.0f, r * r - (q * q - 1.0f) / (kTwoPi * f * kTwoPi * f)));
            const Vec3f d = out->strandPoints(s)[i] - in->strandPoints(s)[i];
            if (t >= 0.25f) EXPECT_NEAR(d.length(), want, 1e-4f) << "strand " << s << " point " << i;
            if (t <= 0.3f) rootTurns = std::fabs(unwrapped) / kTwoPi;
        }
        // Near the root, about half the turns of the plain curl (twice the pitch) and a narrower
        // radius; at the tip the plain spacing and radius.
        plainRootTurns = 0.2f * length * f;
        EXPECT_LT(rootTurns, 0.65f * plainRootTurns) << "strand " << s;
        const Vec3f nearRoot = out->strandPoints(s)[64] - in->strandPoints(s)[64];
        const Vec3f nearTip = out->strandPoints(s)[256] - in->strandPoints(s)[256];
        EXPECT_LT(nearRoot.length(), 0.7f * r) << "strand " << s;
        EXPECT_NEAR(nearTip.length(), (plain->strandPoints(s)[256] - in->strandPoints(s)[256]).length(), 1e-4f) << "strand " << s;
    }
    // Overstretched (weight 5: at a quarter of the way down the pitch 4.75 times the plain one, past
    // a turn's wire length): straight there.
    auto heavy = common;
    heavy["weight"] = 5.0;
    const StrandsPtr taut = curled1(in, heavy);
    for (std::size_t s = 0; s < taut->strandCount(); ++s) EXPECT_EQ(taut->strandPoints(s)[64], in->strandPoints(s)[64]) << "strand " << s;
    // Long ringlets stretch more than short curls: twice the length carries twice the turns.
    const StrandsPtr shortIn = hanging(129, 0.5f * length);
    const StrandsPtr shortOut = curled1(shortIn, weighted);
    auto rootRadius = [&](const StrandSet& c, const StrandSet& before, std::size_t i) { return (c.strandPoints(0)[i] - before.strandPoints(0)[i]).length(); };
    EXPECT_LT(rootRadius(*out, *in, 77), rootRadius(*shortOut, *shortIn, 39));  // both at 30% of their length
    // Every shape, by clump too, with randomness and phases at random: fewer turns near the root
    // than unweighted.
    for (const char* coherence : {"strand", "clump"}) {
        for (const char* shape : {"helix", "wave", "zigzag", "coil"}) {
            SCOPED_TRACE(std::string(coherence) + " " + shape);
            std::map<std::string, ParamValue> params{{"radius", 0.2},
                                                     {"frequency", 1.0},
                                                     {"coilWidths", 0.2},
                                                     {"shape", std::string(shape)},
                                                     {"coherence", std::string(coherence)},
                                                     {"phase", 0.3},
                                                     {"tolerance", 0.0},
                                                     {"spacingRandom", 0.4}};
            const StrandsPtr loose = hanging(65, length, 0.4f);
            const StrandsPtr a = curled1(loose, params);
            params["weight"] = 1.0;
            const StrandsPtr b = curled1(loose, params);
            // How far the curl wanders over the strand's first third: its path's length less the
            // axis's (tighter turns, more path).
            auto path = [&](const StrandSet& c, std::size_t s) {
                float sum = 0.0f;
                for (std::size_t i = 1; i <= c.strandPointCount(s) / 3; ++i) sum += (c.strandPoints(s)[i] - c.strandPoints(s)[i - 1]).length();
                return sum;
            };
            for (std::size_t s = 0; s < a->strandCount(); ++s) {
                ASSERT_EQ(a->strandPointCount(s), b->strandPointCount(s));
                EXPECT_LT(path(*b, s) - path(*loose, s), 0.8f * (path(*a, s) - path(*loose, s))) << "strand " << s;
            }
        }
    }
}

TEST(Curl, WeightStretchesAsRealHairTightCoilsHoldLooseWavesFallOut) {
    // Version 2: a helix of radius R at f turns a unit of hair carrying the hair below it (L - s of
    // it, hanging straight down) stretches along its wire by e = 1.3 (L - s) R^2 / l^3 (l 4.6 cm),
    // its pitch's share of the wire, sin a = 1 / sqrt(1 + (2 pi f R)^2), growing by that: the local
    // pitch q = 1 + K (L - s) times the plain one, K = w 1.3 R^2 / (l^3 sin a). So the angle is
    // 2 pi f W(s), W = ln((1 + K L) / (1 + K (L - s))) / K, as version 1's with K for its k f.
    const float length = 30.0f, f = 0.2f, r = 0.5f, w = 1.0f;
    const float ell = 4.6f, rise = 1.0f / std::sqrt(1.0f + (kTwoPi * f * r) * (kTwoPi * f * r));
    const float K = w * 1.3f * r * r / (ell * ell * ell * rise);
    const StrandsPtr in = hanging(513, length);
    const std::map<std::string, ParamValue> common{{"radius", double(r)},  {"frequency", double(f)}, {"randomness", 0.0},
                                                   {"phaseRandom", 0.0},   {"profile", Ramp::constant(1.0f)},
                                                   {"tolerance", 0.0},     {"keepLength", false}};
    auto weighted = common;
    weighted["weight"] = double(w);
    const StrandsPtr out = curled(in, weighted);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s);
        auto angleAt = [&](std::size_t i) {
            const Vec3f d = out->strandPoints(s)[i] - in->strandPoints(s)[i];
            return std::atan2(d.z, d.x);
        };
        auto expected = [&](float arc) { return kTwoPi * f / K * std::log((1.0f + K * length) / (1.0f + K * (length - arc))); };
        const std::size_t from = (n - 1) / 10;
        float unwrapped = 0.0f, previous = angleAt(from);
        for (std::size_t i = from + 1; i < n; ++i) {
            const float arc = static_cast<float>(i) / static_cast<float>(n - 1) * length;
            float turn = angleAt(i) - previous;
            while (turn <= -kTwoPi / 2.0f) turn += kTwoPi;
            while (turn > kTwoPi / 2.0f) turn -= kTwoPi;
            unwrapped += turn;
            previous = angleAt(i);
            EXPECT_NEAR(std::fabs(unwrapped), expected(arc) - expected(static_cast<float>(from) / static_cast<float>(n - 1) * length), 5e-3f)
                << "strand " << s << " point " << i;
        }
    }
    // The same curl a tenth the size (a tight coil, R 0.5 mm, 2 turns a centimetre) under the same hair
    // stretches a hundred times less: its turns near the root as the plain curl's.
    auto turnsNearRoot = [&](const StrandsPtr& c, std::size_t to) {
        float sum = 0.0f, previous = 0.0f;
        for (std::size_t i = 1; i <= to; ++i) {
            const Vec3f d = c->strandPoints(0)[i] - in->strandPoints(0)[i];
            const float angle = std::atan2(d.z, d.x);
            float turn = i > 1 ? angle - previous : 0.0f;
            while (turn <= -kTwoPi / 2.0f) turn += kTwoPi;
            while (turn > kTwoPi / 2.0f) turn -= kTwoPi;
            sum += turn;
            previous = angle;
        }
        return std::fabs(sum) / kTwoPi;
    };
    auto tight = weighted;
    tight["radius"] = double(r) / 10.0;
    tight["frequency"] = double(f) * 10.0;
    auto tightPlain = common;
    tightPlain["radius"] = double(r) / 10.0;
    tightPlain["frequency"] = double(f) * 10.0;
    const float loose = turnsNearRoot(out, 128), loosePlain = turnsNearRoot(curled(in, common), 128);
    const float coil = turnsNearRoot(curled(in, tight), 128), coilPlain = turnsNearRoot(curled(in, tightPlain), 128);
    EXPECT_LT(loose, 0.93f * loosePlain);          // the loose wave opens near the root
    EXPECT_GT(coil, 0.99f * coilPlain);            // the coil holds
    EXPECT_LT(coil, coilPlain + 0.02f);
}

TEST(Curl, WeightLeavesStrandsPointingUpOrAcross) {
    // Strands pointing against weightDirection, or lying across it, carry no weight: the curl
    // unchanged.
    const std::map<std::string, ParamValue> common{{"radius", 0.2}, {"frequency", 2.0}, {"spacingRandom", 0.3}};
    auto weighted = common;
    weighted["weight"] = 2.0;
    const StrandsPtr up = hanging(33, 4.0f, 0.0f, true);
    const StrandsPtr a = curled(up, common), b = curled(up, weighted);
    ASSERT_EQ(a->offsets(), b->offsets());
    for (std::size_t p = 0; p < a->pointCount(); ++p) EXPECT_NEAR((a->positions()[p] - b->positions()[p]).length(), 0.0f, 1e-6f);
    weighted["weightDirection"] = Vec3f{0.0f, 0.0f, 1.0f};  // across the strands hanging down
    const StrandsPtr down = hanging(33, 4.0f);
    const StrandsPtr c = curled(down, common), d = curled(down, weighted);
    ASSERT_EQ(c->offsets(), d->offsets());
    for (std::size_t p = 0; p < c->pointCount(); ++p) EXPECT_NEAR((c->positions()[p] - d->positions()[p]).length(), 0.0f, 1e-6f);
}

TEST(Curl, Version1WeightIsScaleInvariantAndDeterministic) {
    // (Curl's version 1 weight: the turns below, scale-invariant.)
    auto curled1 = [](const StrandsPtr& in, const std::map<std::string, ParamValue>& params) { return curled(in, params, 1); };
    // The load counts turns, not length: strands 100 times larger, with 100 times the radius and a
    // hundredth of the frequency, curl 100 times larger. Two evaluations make the same strands.
    const float k = 100.0f;
    for (const char* coherence : {"strand", "clump"}) {
        SCOPED_TRACE(coherence);
        std::map<std::string, ParamValue> params{{"radius", 0.2},
                                                 {"frequency", 1.5},
                                                 {"weight", 1.5},
                                                 {"spacingRandom", 0.5},
                                                 {"coherence", std::string(coherence)},
                                                 {"frequencyProfile", Ramp{{0.0f, 0.5f}, {1.0f, 1.0f}}}};
        const std::shared_ptr<StrandSet> small = hanging(33, 4.0f, 0.5f);
        const StrandsPtr base = curled1(small, params);
        EXPECT_EQ(curled1(small, params)->positions(), base->positions());
        auto large = std::make_shared<StrandSet>(*small);
        for (Vec3f& p : large->mutablePositions()) p = p * k;
        params["radius"] = 0.2 * k;
        params["frequency"] = 1.5 / k;
        const StrandsPtr scaled = curled1(large, params);
        ASSERT_EQ(scaled->offsets(), base->offsets());
        float worst = 0.0f;
        for (std::size_t p = 0; p < base->pointCount(); ++p) worst = std::max(worst, (scaled->positions()[p] - base->positions()[p] * k).length());
        EXPECT_LT(worst, 2e-5f * k);
    }
}

TEST(Curl, DefaultsAreTheHelixEachStrandOnItsOwn) {
    // (frequencyProfile 1 everywhere, however many keys say so, and spacingRandom 0: the spacing
    // as it always was.)
    ShapeGraph sg;
    const NodeId plain = sg.add(op::kCurl, sg.scatter);
    const NodeId spelled = sg.add(op::kCurl, sg.scatter,
                                  {{"shape", std::string("helix")}, {"phase", 0.0}, {"phaseRandom", 1.0},
                                   {"coherence", std::string("strand")}, {"coilWidths", 3.0}, {"spacingRandom", 0.0},
                                   {"frequencyProfile", Ramp{{0.0f, 1.0f}, {0.5f, 1.0f}, {1.0f, 1.0f}}}});
    EXPECT_EQ(sg.eval(plain)->positions(), sg.eval(spelled)->positions());
}

TEST(Curl, WavesAndZigzagsLieInAPlane) {
    // Straight strands, every curl starting at the same phase: a wave's offsets are r sin(angle)
    // along one direction across the strand, a zigzag's the triangle wave with sin's peaks (the
    // strand's frames are its rotation-minimizing ones: constant along a straight strand), eased
    // in from the root. (Tolerance 0: the strands' own points alone, no kinks added.)
    ShapeGraph sg;
    const StrandsPtr before = sg.eval(sg.scatter);
    for (const char* shape : {"wave", "zigzag"}) {
        const NodeId curl = sg.add(op::kCurl, sg.scatter,
                                   {{"shape", std::string(shape)}, {"radius", 0.05}, {"randomness", 0.0}, {"phaseRandom", 0.0},
                                    {"frequency", 3.0}, {"profile", Ramp::constant(1.0f)}, {"tolerance", 0.0}});
        const StrandsPtr out = sg.eval(curl);
        float peak = 0.0f;
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            Vec3f across;
            float arc = 0.0f;
            for (std::size_t i = 1; i < out->strandPointCount(s); ++i) {
                arc += (before->strandPoints(s)[i] - before->strandPoints(s)[i - 1]).length();
                const Vec3f d = moved(*out, *before, s, i);
                const float angle = kTwoPi * 3.0f * arc;
                const float u = angle / kTwoPi + 0.25f;
                const float want = (std::string(shape) == "wave" ? std::sin(angle) : 1.0f - 4.0f * std::fabs(u - std::floor(u) - 0.5f)) *
                                   test::curlEase(arc, static_cast<float>(i) / static_cast<float>(out->strandPointCount(s) - 1), 3.0f);
                EXPECT_NEAR(d.length(), 0.05f * std::fabs(want), 1e-5f) << shape << " strand " << s << " point " << i;
                EXPECT_NEAR(d.dot(before->strandPoints(s)[i] - before->strandPoints(s)[0]), 0.0f, 1e-5f);  // across the strand
                if (d.length() > 1e-3f) {
                    if (across.length() == 0.0f) across = d.normalized();
                    EXPECT_GT(std::fabs(d.normalized().dot(across)), 0.9999f) << shape << ": out of its plane";
                }
                peak = std::max(peak, d.length());
            }
        }
        EXPECT_NEAR(peak, 0.05f, 2e-3f) << shape;
    }
    // Planes differ from strand to strand (a draw of each one's own).
    const NodeId wave = sg.add(op::kCurl, sg.scatter, {{"shape", std::string("wave")}, {"phaseRandom", 0.0}});
    const StrandsPtr out = sg.eval(wave);
    std::size_t turned = 0;
    for (std::size_t s = 1; s < out->strandCount(); ++s) {
        const Vec3f a = moved(*out, *before, 0, 20), b = moved(*out, *before, s, 20);
        turned += std::fabs(a.normalized().dot(b.normalized())) < 0.95f;
    }
    EXPECT_GT(turned, out->strandCount() / 2);
}

TEST(Curl, FlatnessFlattensEachTurnAndLeftHandedWindsTheOtherWay) {
    // Straight strands, every helix starting at the same phase, the strands' own points.
    ShapeGraph sg;
    const StrandsPtr before = sg.eval(sg.scatter);
    auto curl = [&](double flatness, double left) {
        return sg.eval(sg.add(op::kCurl, sg.scatter,
                              {{"radius", 0.05}, {"randomness", 0.0}, {"phaseRandom", 0.0}, {"frequency", 3.0},
                               {"profile", Ramp::constant(1.0f)}, {"tolerance", 0.0}, {"keepLength", false},
                               {"flatness", flatness}, {"leftHanded", left}}));
    };
    // Which way strand s winds about its own line: +1 or -1 (most of its turns), 0 if flat.
    auto winding = [&](const StrandSet& out, std::size_t s) {
        const std::size_t n = out.strandPointCount(s);
        const Vec3f way = (before->strandPoints(s)[n - 1] - before->strandPoints(s)[0]).normalized();
        float sum = 0.0f;
        for (std::size_t i = 2; i < n; ++i) sum += moved(out, *before, s, i - 1).cross(moved(out, *before, s, i)).dot(way);
        return sum > 1e-6f ? 1 : sum < -1e-6f ? -1 : 0;
    };
    const StrandsPtr round = curl(0.0, 0.0), flat = curl(1.0, 0.0), half = curl(0.5, 0.0);
    const StrandsPtr left = curl(0.0, 1.0), mixed = curl(0.0, 0.5);
    std::size_t lefts = 0;
    for (std::size_t s = 0; s < round->strandCount(); ++s) {
        const int hand = winding(*round, s);
        ASSERT_NE(hand, 0);
        EXPECT_EQ(winding(*left, s), -hand) << "strand " << s;
        EXPECT_EQ(winding(*flat, s), 0) << "flat: a wave in one plane";
        lefts += winding(*mixed, s) == -hand ? 1 : 0;
        Vec3f across;
        float shortest = 1.0f, longest = 0.0f;
        for (std::size_t i = 1; i < round->strandPointCount(s); ++i) {
            // Wound left: the same distance from the line, the mirror image of the helix.
            EXPECT_NEAR(moved(*left, *before, s, i).length(), moved(*round, *before, s, i).length(), 1e-5f);
            const Vec3f d = moved(*flat, *before, s, i);
            if (d.length() > 1e-3f) {
                if (across.length() == 0.0f) across = d.normalized();
                EXPECT_GT(std::fabs(d.normalized().dot(across)), 0.9999f) << "flat: out of its plane";
            }
            if (i > round->strandPointCount(s) / 2) {  // (past the ease)
                const float r = moved(*half, *before, s, i).length();
                shortest = std::min(shortest, r);
                longest = std::max(longest, r);
            }
        }
        EXPECT_NEAR(longest, 0.05f, 3e-3f);
        EXPECT_NEAR(shortest, 0.025f, 3e-3f) << "half flat: an ellipse half as wide as long";
    }
    const float share = static_cast<float>(lefts) / static_cast<float>(round->strandCount());
    EXPECT_NEAR(share, 0.5f, 0.2f) << lefts << " of " << round->strandCount();
    // None of either: the helix as it was.
    EXPECT_EQ(round->positions(), sg.eval(sg.add(op::kCurl, sg.scatter,
                                                 {{"radius", 0.05}, {"randomness", 0.0}, {"phaseRandom", 0.0}, {"frequency", 3.0},
                                                  {"profile", Ramp::constant(1.0f)}, {"tolerance", 0.0}, {"keepLength", false}}))
                                       ->positions());
}

TEST(Lay, LaysCombedHairFlatOntoTheScalpKeepingItsLength) {
    // Strands combed over toward +x (a Bend), then laid onto the plane: every point over it at the
    // offset, each segment its length, the roots where they were, the hair lying on toward +x.
    // Strength 0: as they came.
    ShapeGraph sg;
    const NodeId bend = sg.add(op::kBend, sg.scatter,
                               {{"angle", 60.0}, {"along", std::string("direction")}, {"direction", Vec3f{1.0f, 0.0f, 0.0f}}});
    const StrandsPtr combed = sg.eval(bend);
    const NodeId lay = sg.add(op::kLay, bend, {{"reach", 5.0}, {"softness", 0.0}, {"offset", 0.01}});
    const StrandsPtr laid = sg.eval(lay);
    for (std::size_t s = 0; s < laid->strandCount(); ++s) {
        const Vec3f* a = combed->strandPoints(s);
        const Vec3f* b = laid->strandPoints(s);
        const std::size_t n = laid->strandPointCount(s);
        EXPECT_EQ(b[0], a[0]);
        for (std::size_t i = 1; i < n; ++i) {
            EXPECT_NEAR((b[i] - b[i - 1]).length(), (a[i] - a[i - 1]).length(), 1e-4f) << "strand " << s << " segment " << i;
            // (Over the plane: past its edge the hair lies on the edge's plane as far as it reaches.)
            if (i > 2 && b[i].x < 0.98f) EXPECT_NEAR(b[i].y, 0.01f, 0.005f) << "strand " << s << " point " << i << ": on the plane";
            if (b[i].x < 0.98f) EXPECT_GT(b[i].x, b[i - 1].x) << "lying toward +x";
        }
    }
    sg.g.node(lay).params().set("strength", 0.0);
    EXPECT_EQ(sg.eval(lay)->positions(), combed->positions());
}

TEST(Roll, RollsTheEndIntoAFlatCurlKeepingTheHair) {
    // Straight strands up from the plane: the last half rolled toward +z, one turn (length 2 pi
    // radius, no tightening): the strand below it as it was, every segment its length, the roll in
    // the plane of the strand and z, starting toward +z, and its tip back near where it started.
    ShapeGraph sg;
    const StrandsPtr before = sg.eval(sg.scatter);
    const std::size_t n = before->strandPointCount(0);
    const float length = (before->strandPoints(0)[n - 1] - before->strandPoints(0)[0]).length();
    const float rolled = 0.5f * length, radius = rolled / 6.2831853f;
    const NodeId roll = sg.add(op::kRoll, sg.scatter,
                               {{"length", static_cast<double>(rolled)}, {"radius", static_cast<double>(radius)}, {"tighten", 0.0},
                                {"way", std::string("direction")}, {"direction", Vec3f{0.0f, 0.0f, 1.0f}}});
    const StrandsPtr out = sg.eval(roll);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const Vec3f* a = before->strandPoints(s);
        const Vec3f* b = out->strandPoints(s);
        const std::size_t half = n / 2;
        for (std::size_t i = 0; i < n; ++i) {
            if (i < half) EXPECT_EQ(b[i], a[i]) << "strand " << s << " point " << i << ": below the roll";
            if (i > 0) EXPECT_NEAR((b[i] - b[i - 1]).length(), (a[i] - a[i - 1]).length(), 1e-5f);
            EXPECT_NEAR(b[i].x, a[i].x, 1e-5f) << "in the strand's plane with z";
        }
        EXPECT_GT(b[half + 2].z, a[half + 2].z) << "toward +z";
        const Vec3f start = (a[half - 1] + a[half]) * 0.5f;  // (where the roll starts: half the length)
        EXPECT_LT((b[n - 1] - start).length(), 0.15f * rolled) << "one turn: back near its start";
        float most = 0.0f;  // the roll's height above its start
        for (std::size_t i = half; i < n; ++i) most = std::max(most, b[i].y - start.y);
        EXPECT_NEAR(most, radius, 0.2f * radius) << "a circle's top is a radius above where it starts turning";
    }
    // Under, on a plane whose normal is the strands' own way: rolled some way across them still.
    const NodeId under = sg.add(op::kRoll, sg.scatter, {{"length", static_cast<double>(rolled)}, {"radius", static_cast<double>(radius)}});
    const StrandsPtr rolledUnder = sg.eval(under);
    EXPECT_GT((rolledUnder->strandPoints(0)[n - 1] - before->strandPoints(0)[n - 1]).length(), radius);
}

TEST(Curl, PhaseStartsEveryCurlAtTheSamePlace) {
    // No randomness of phase: every strand starts its helix at `phase`; half a turn further,
    // each offset is the opposite one.
    ShapeGraph sg;
    const StrandsPtr before = sg.eval(sg.scatter);
    const std::map<std::string, ParamValue> common{{"radius", 0.05}, {"randomness", 0.0}, {"phaseRandom", 0.0}};
    auto with = [&](double phase) {
        auto params = common;
        params["phase"] = phase;
        return sg.eval(sg.add(op::kCurl, sg.scatter, params));
    };
    const StrandsPtr zero = with(0.0), half = with(0.5);
    for (std::size_t s = 0; s < zero->strandCount(); ++s) {
        for (std::size_t i = 1; i < zero->strandPointCount(s); ++i) {
            const Vec3f a = moved(*zero, *before, s, i), b = moved(*half, *before, s, i);
            EXPECT_NEAR((a + b).length(), 0.0f, 1e-5f);
        }
    }
}

TEST(Curl, CoilsAFewStrandWidthsAcross) {
    ShapeGraph sg;
    const NodeId width = sg.add(op::kWidth, sg.scatter,
                                {{"width", 0.01}, {"profile", Ramp::constant(1.0f)}, {"randomness", 0.0}, {"tipTaper", 0.0}});
    const NodeId coil = sg.add(op::kCurl, width,
                               {{"shape", std::string("coil")}, {"coilWidths", 4.0}, {"randomness", 0.0}, {"frequency", 20.0},
                                {"profile", Ramp::constant(1.0f)}, {"radius", 5.0}, {"tolerance", 0.0}});  // the radius is not a coil's
    const StrandsPtr before = sg.eval(width), out = sg.eval(coil);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        float arc = 0.0f;
        for (std::size_t i = 1; i < out->strandPointCount(s); ++i) {
            arc += (before->strandPoints(s)[i] - before->strandPoints(s)[i - 1]).length();
            EXPECT_NEAR(moved(*out, *before, s, i).length(), 0.04f * test::curlEase(arc, static_cast<float>(i) / static_cast<float>(out->strandPointCount(s) - 1), 20.0f), 1e-5f);
        }
    }
    EXPECT_TRUE(sg.note(coil).empty());
    // On strands without widths of their own (1, before any Width), a note says so.
    const NodeId bare = sg.add(op::kCurl, sg.scatter, {{"shape", std::string("coil")}});
    EXPECT_NE(sg.note(bare).find("Width"), std::string::npos);
}

TEST(Curl, ClumpCoherenceCurlsAClumpAsOne) {
    // Clumped strands (Clump at strength 0 only names their clumps): curling coherently, every
    // member of a clump takes the same offset at the same point; on their own they differ.
    ShapeGraph sg;
    const NodeId clump = sg.g.addNode(op::kClump);
    sg.g.connect(sg.scatter, clump, 0);
    sg.g.node(clump).params().set("count", std::int64_t{6});
    sg.g.node(clump).params().set("strength", 0.0);
    const std::map<std::string, ParamValue> common{{"radius", 0.05}, {"profile", Ramp::constant(1.0f)}};
    auto coherent = common;
    coherent["coherence"] = std::string("clump");
    const NodeId together = sg.add(op::kCurl, clump, coherent), alone = sg.add(op::kCurl, clump, common);
    const StrandsPtr before = sg.eval(clump), out = sg.eval(together), own = sg.eval(alone);
    const std::vector<float>& ids = *before->strandChannel("clumpId");
    std::map<long long, std::size_t> first;
    std::size_t members = 0, apartAlone = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const auto [it, fresh] = first.emplace(std::llround(ids[s]), s);
        if (fresh) continue;
        ++members;
        const std::size_t m = it->second;
        float worst = 0.0f, worstAlone = 0.0f;
        for (std::size_t i = 1; i < out->strandPointCount(s); ++i) {
            worst = std::max(worst, (moved(*out, *before, s, i) - moved(*out, *before, m, i)).length());
            worstAlone = std::max(worstAlone, (moved(*own, *before, s, i) - moved(*own, *before, m, i)).length());
        }
        EXPECT_LT(worst, 1e-5f) << "strand " << s << " and " << m;
        apartAlone += worstAlone > 1e-2f;
    }
    EXPECT_GT(members, out->strandCount() / 2);
    EXPECT_GT(apartAlone, members / 2);
    // No clumps to curl with: an error naming what to do.
    const NodeId lost = sg.add(op::kCurl, sg.scatter, coherent);
    EXPECT_THROW(sg.eval(lost), GraphError);
}

// ---- Curl version 3: the lock, switchbacks and skips (coily hair) ----------------------------------

// FNV-1a over a set's positions, as hex.
std::string positionsDigest(const StrandSet& s) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    const auto* bytes = reinterpret_cast<const unsigned char*>(s.positions().data());
    for (std::size_t k = 0; k < s.positions().size() * sizeof(Vec3f); ++k) {
        h ^= bytes[k];
        h *= 0x100000001b3ull;
    }
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(h));
    return text;
}

// Strands frizzed, clumped and given widths on an 8-cell plane, then six Curls saved at version 2
// (each shape; by strand and by clump; keeping the length or not; spaced, profiled, weighted). The
// Clump at version 4, as it was recorded (version 5 carries strands on round a center's bend).
constexpr const char* kVersion2Curls = R"({"version": 1, "output": "a", "nodes": [
 {"name": "scalp", "type": "Scalp"},
 {"name": "scatter", "type": "Scatter", "params": {"density": 120.0}},
 {"name": "noise", "type": "Noise", "params": {"amplitude": 0.08, "frequency": 2.0}},
 {"name": "clump", "type": "Clump", "version": 4, "params": {"strength": 0.7}},
 {"name": "width", "type": "Width", "params": {"width": 0.004}},
 {"name": "a", "type": "Curl", "version": 2, "params": {"radius": 0.05, "frequency": 3.0}},
 {"name": "b", "type": "Curl", "version": 2, "params": {"radius": 0.05, "frequency": 3.0, "randomness": 0.4, "coherence": "clump"}},
 {"name": "c", "type": "Curl", "version": 2, "params": {"shape": "wave", "radius": 0.04, "frequency": 2.5, "coherence": "clump", "keepLength": false, "spacingRandom": 0.5}},
 {"name": "d", "type": "Curl", "version": 2, "params": {"shape": "coil", "coilWidths": 3.0, "frequency": 8.0, "flatness": 0.3, "leftHanded": 0.5, "coherence": "clump"}},
 {"name": "e", "type": "Curl", "version": 2, "params": {"shape": "zigzag", "radius": 0.03, "frequency": 4.0, "weight": 1.0}},
 {"name": "f", "type": "Curl", "version": 2, "params": {"radius": 0.05, "frequency": 3.0, "coherence": "clump", "weight": 0.5, "frequencyProfile": [[0, 0.4], [1, 1]]}}],
 "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"}, {"from": "scatter", "to": "noise", "input": "strands"},
  {"from": "noise", "to": "clump", "input": "strands"}, {"from": "clump", "to": "width", "input": "strands"},
  {"from": "width", "to": "a", "input": "strands"}, {"from": "width", "to": "b", "input": "strands"}, {"from": "width", "to": "c", "input": "strands"},
  {"from": "width", "to": "d", "input": "strands"}, {"from": "width", "to": "e", "input": "strands"}, {"from": "width", "to": "f", "input": "strands"}]})";

std::map<std::string, std::string> curlDigests(const std::string& graph) {
    GraphDocument doc = loadGraphJson(graph);
    ExternalInputs ext;
    ext.set("scalp", test::makePlane(8), 1);
    EvalContext ctx;
    ctx.externals = &ext;
    std::map<std::string, std::string> out;
    for (const char* name : {"a", "b", "c", "d", "e", "f"}) out[name] = positionsDigest(*doc.graph.evaluateStrands(doc.node(name), ctx));
    return out;
}

TEST(Curl, Version2MakesTheBitsItMadeAndLockAtZeroIsTheClumpCurlAsBefore) {
    // Curls saved at version 2 make the bits they made before version 3 (recorded from dev
    // be5848f4 through the Python bindings, the same graph): the lock, switchbacks and skips do
    // nothing on them, even set. Version 3 with lockAt 0 (and no switchbacks or skips) is the curl
    // as before, by strand and by clump.
    const std::map<std::string, std::string> recorded{{"a", "4cf73ebd595d1e32"}, {"b", "721372ff6233bc40"}, {"c", "29bede99e8fe34c9"},
                                                      {"d", "afcc93277e8c8380"}, {"e", "f3af2aad0fa1f4e7"}, {"f", "0adc33e92298c2e2"}};
    EXPECT_EQ(curlDigests(kVersion2Curls), recorded);
    auto replaced = [](std::string text, const std::string& from, const std::string& to) {
        for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) text.replace(at, from.size(), to);
        return text;
    };
    const std::string base = kVersion2Curls;
    EXPECT_EQ(curlDigests(replaced(base, R"("version": 2, "params": {)", R"("version": 2, "params": {"lockAt": 0.6, "switchbacks": 1.0, "skips": 0.5, )")),
              recorded);
    EXPECT_EQ(curlDigests(replaced(base, R"("version": 2, "params": {)", R"("version": 3, "params": {"lockAt": 0.0, )")), recorded);
    // A new node locks by 0.35 of the length; one saved before, from the root.
    GraphDocument doc = loadGraphJson(base);
    EXPECT_DOUBLE_EQ(doc.graph.node(doc.node("b")).params().getDouble("lockAt"), 0.0);
    EXPECT_DOUBLE_EQ(OperatorRegistry::instance().create(op::kCurl)->params().getDouble("lockAt"), 0.35);
}

// Strand s's turning about the axis -y at point i: the sign of the turn its offset (from `before`)
// makes from point i to i + 1.
float handAt(const StrandSet& out, const StrandSet& before, std::size_t s, std::size_t i) {
    const Vec3f a = moved(out, before, s, i), b = moved(out, before, s, i + 1);
    return a.cross(b).dot(Vec3f(0.0f, -1.0f, 0.0f)) > 0.0f ? 1.0f : -1.0f;
}
// The mean hand of strand s over the shares [from, to] of its n points.
float meanHand(const StrandSet& out, const StrandSet& before, std::size_t s, float from, float to) {
    const std::size_t n = out.strandPointCount(s);
    float sum = 0.0f;
    int count = 0;
    for (std::size_t i = static_cast<std::size_t>(from * (n - 1)); i < static_cast<std::size_t>(to * (n - 1)); ++i, ++count) sum += handAt(out, before, s, i);
    return sum / static_cast<float>(count);
}

TEST(Curl, SwitchbacksFlipTheHandOnceOrTwice) {
    // Twenty turns down a straight hair, every strand switching back halfway: wound one way before
    // the flip, the other way after; a double switchback winds back again within four turns.
    const StrandsPtr in = hanging(801, 10.0f);
    std::map<std::string, ParamValue> params{{"radius", 0.3},       {"frequency", 2.0},       {"randomness", 0.0}, {"tolerance", 0.0},
                                             {"switchbacks", 1.0},  {"switchbackAt", 0.5},    {"switchbackAtRandom", 0.0},
                                             {"doubleSwitchbacks", 0.0}, {"switchbackTurns", 0.75}};
    for (const bool keep : {false, true}) {
        SCOPED_TRACE(keep ? "keeping the length" : "off");
        params["keepLength"] = keep;
        params["doubleSwitchbacks"] = 0.0;
        const StrandsPtr once = curled(in, params);
        params["doubleSwitchbacks"] = 1.0;
        const StrandsPtr twice = curled(in, params);
        params["switchbacks"] = 0.0;
        const StrandsPtr never = curled(in, params);
        params["switchbacks"] = 1.0;
        for (std::size_t s = 0; s < in->strandCount(); ++s) {
            const float before = meanHand(*once, *in, s, 0.1f, 0.4f), after = meanHand(*once, *in, s, 0.6f, 0.95f);
            EXPECT_GT(std::fabs(before), 0.95f) << s;
            EXPECT_LT(before * after, -0.9f) << "strand " << s << ": the hand flips";
            EXPECT_GT(meanHand(*never, *in, s, 0.1f, 0.4f) * meanHand(*never, *in, s, 0.6f, 0.95f), 0.9f) << "strand " << s << ": none";
            EXPECT_GT(meanHand(*twice, *in, s, 0.1f, 0.4f) * meanHand(*twice, *in, s, keep ? 0.85f : 0.75f, 0.98f), 0.9f) << "strand " << s
                                                                                                                             << ": back again";
            // Before the flip, the curl as without one, to the bit (keeping the length: its reach too).
            for (std::size_t i = 0; i < 300; ++i) ASSERT_EQ(once->strandPoints(s)[i], never->strandPoints(s)[i]) << s << " at " << i;
            if (keep) EXPECT_NEAR(lengthOf(*once, s) / lengthOf(*in, s), 1.0f, 0.01f) << s;
        }
    }
}

TEST(Curl, TheLockLetsStrandsCurlOnTheirOwnNearTheRoot) {
    // By clump, lockAt 0.5 over a blend of 0.2: past half the length every member of a clump
    // takes its clump's curl to the bit (as lockAt 0 does everywhere); near the root each curls on
    // its own; across the blend no point jumps (no segment longer than the curl's own).
    const StrandsPtr in = hanging(401, 10.0f);
    std::map<std::string, ParamValue> params{{"radius", 0.3},       {"frequency", 1.2},   {"randomness", 0.4}, {"tolerance", 0.0},
                                             {"coherence", std::string("clump")}, {"keepLength", false}};
    const StrandsPtr locked = curled(in, params);  // (lockAt 0: curlAsBefore)
    params["lockAt"] = 0.5;
    params["lockBlend"] = 0.2;
    params["lockAtRandom"] = 0.0;
    const StrandsPtr loose = curled(in, params);
    float longest = 0.0f, longestLocked = 0.0f;
    for (std::size_t s = 0; s < in->strandCount(); ++s) {
        for (std::size_t i = 1; i < 401; ++i) {
            longest = std::max(longest, (loose->strandPoints(s)[i] - loose->strandPoints(s)[i - 1]).length());
            longestLocked = std::max(longestLocked, (locked->strandPoints(s)[i] - locked->strandPoints(s)[i - 1]).length());
        }
        for (std::size_t i = 200; i < 401; ++i) ASSERT_EQ(loose->strandPoints(s)[i], locked->strandPoints(s)[i]) << s << " at " << i;
    }
    for (const std::size_t first : {0u, 3u}) {  // (each clump: strands 0-2 and 3-5)
        float apart = 0.0f;
        for (std::size_t i = 10; i < 100; ++i) apart = std::max(apart, (moved(*loose, *in, first, i) - moved(*loose, *in, first + 1, i)).length());
        EXPECT_GT(apart, 0.15f) << "clump of " << first << ": its strands curl on their own near the root";
    }
    EXPECT_LT(longest, 1.3f * longestLocked);
    // Keeping the length too: below the lock each hair reaches as its own curl does (its radius at
    // its clump's pitch), past it as its clump's (where its clump-mates lie: as lockAt 0 keeping the
    // length), the reach blended across the lock (where the unwinding turns the hair more): each
    // hair's length within a few hundredths.
    params["keepLength"] = true;
    const StrandsPtr kept = curled(in, params);
    params["lockAt"] = 0.0;
    const StrandsPtr keptLocked = curled(in, params);
    for (std::size_t s = 0; s < in->strandCount(); ++s) {
        EXPECT_NEAR(lengthOf(*kept, s) / lengthOf(*in, s), 1.0f, 0.05f) << s;
        float worst = 0.0f;
        for (std::size_t i = 240; i < 401; ++i) worst = std::max(worst, (kept->strandPoints(s)[i] - keptLocked->strandPoints(s)[i]).length());
        EXPECT_LT(worst, 2e-3f) << s << ": past the lock where its clump-mates lie";
    }
}

TEST(Curl, SkipsLeaveTheCurlAndRejoinItKeepingTheLength) {
    // A fifth of the turns skipped (each strand's own; by clump out of its clump's curl): off the
    // curl in whole-turn windows only (every other point the curl's own, to the bit, without
    // keepLength), back on it after. Keeping the length: each strand's own, its hair's length kept;
    // by clump the reach its clump's ringlet's (so it rejoins the ringlet where its clump-mates
    // are): every point outside the windows as without skips, to the bit, the hair shorter by its
    // chords.
    const StrandsPtr in = hanging(801, 10.0f, 0.5f);
    for (const char* coherence : {"strand", "clump"}) {
        SCOPED_TRACE(coherence);
        std::map<std::string, ParamValue> params{{"radius", 0.25}, {"frequency", 1.5}, {"tolerance", 0.0}, {"keepLength", false},
                                                 {"coherence", std::string(coherence)}};
        const StrandsPtr plain = curled(in, params);
        params["skips"] = 0.2;
        const StrandsPtr skipping = curled(in, params);
        std::size_t off = 0, total = 0;
        for (std::size_t s = 0; s < in->strandCount(); ++s) {
            for (std::size_t i = 0; i < 801; ++i, ++total) {
                const float d = (skipping->strandPoints(s)[i] - plain->strandPoints(s)[i]).length();
                off += d > 0.0f;
                EXPECT_LT(d, 2.0f * 2.0f * 0.25f * 1.3f) << s << " at " << i;  // (chord and bow, at most two radii each)
            }
        }
        EXPECT_GT(off, total / 20) << "some turns skip";
        EXPECT_LT(off, total / 2) << "most do not";
        params["keepLength"] = true;
        const StrandsPtr kept = curled(in, params);
        if (std::string(coherence) == "strand") {
            for (std::size_t s = 0; s < in->strandCount(); ++s) EXPECT_NEAR(lengthOf(*kept, s) / lengthOf(*in, s), 1.0f, 0.01f) << s;
            continue;
        }
        params["skips"] = 0.0;
        const StrandsPtr keptPlain = curled(in, params);
        for (std::size_t s = 0; s < in->strandCount(); ++s) {
            for (std::size_t i = 0; i < 801; ++i) {
                if (skipping->strandPoints(s)[i] == plain->strandPoints(s)[i]) ASSERT_EQ(kept->strandPoints(s)[i], keptPlain->strandPoints(s)[i]) << s << " at " << i;
            }
            const float share = lengthOf(*kept, s) / lengthOf(*keptPlain, s);
            EXPECT_LE(share, 1.0f) << s;
            EXPECT_GT(share, 0.8f) << s;
        }
    }
}

TEST(Curl, SwitchbacksSkipsAndTheLockConvergeAtAnyPointCount) {
    // As every curl (ConvergesToOneCurveAtAnyPointCount): the same strands at 65 or 129 points lie
    // on the curl made at 257, switching back, skipping and locking alike; keeping the length, their
    // tips reach alike.
    for (const char* coherence : {"strand", "clump"}) {
        const std::map<std::string, ParamValue> params{{"radius", 0.1},      {"frequency", 2.0},       {"coherence", std::string(coherence)},
                                                       {"tolerance", 0.0},   {"switchbacks", 1.0},     {"doubleSwitchbacks", 0.5},
                                                       {"skips", 0.3},       {"lockAt", 0.4},          {"profile", Ramp{{0.0f, 0.2f}, {0.3f, 1.0f}}}};
        const StrandsPtr dense = curledBends(257, params);
        for (const std::size_t n : {65u, 129u}) {
            const StrandsPtr coarse = curledBends(n, params);
            const std::size_t step = 256 / (n - 1);
            double worst = 0.0;
            for (std::size_t s = 0; s < coarse->strandCount(); ++s) {
                for (std::size_t i = 0; i < n; ++i) worst = std::max(worst, double((coarse->strandPoints(s)[i] - dense->strandPoints(s)[i * step]).length()));
            }
            const double chord = 0.1 * (1.0 - std::cos(3.14159265 * 4.4 / double(n - 1)));
            EXPECT_LT(worst, 0.25 * chord) << coherence << " at " << n << " points";
        }
        auto keep = params;
        keep["keepLength"] = true;
        keep["radius"] = 0.3;
        keep["frequency"] = 0.5;
        const StrandsPtr far = curled(hanging(257, 10.0f, 0.5f), keep);
        for (const std::size_t n : {65u, 129u}) {
            const StrandsPtr near = curled(hanging(n, 10.0f, 0.5f), keep);
            for (std::size_t s = 0; s < near->strandCount(); ++s) EXPECT_NEAR(reachOf(*near, s), reachOf(*far, s), 0.1f) << coherence << " " << n << " " << s;
        }
    }
}


// Clumps of the strands (about 8 centers of the Clump's own) into round locks: strength 1 along the whole length,
// so every point sits in its lock's disk around the center. `extra`: Clump's other params;
// `combed`: the strands combed along the plane (+x) first.
struct Locks {
    ShapeGraph sg;
    NodeId clump = 0;
    explicit Locks(const std::map<std::string, ParamValue>& extra, bool combed = false) {
        const NodeId in = combed ? sg.add(op::kBend, sg.scatter, {{"angle", 180.0}, {"end", 0.0}, {"along", std::string("direction")},
                                                                   {"direction", Vec3f{1, 0, 0}}})
                                 : sg.scatter;
        clump = sg.g.addNode(op::kClump);
        sg.g.connect(in, clump, 0);
        ParamSet& p = sg.g.node(clump).params();
        p.set("count", std::int64_t{8});
        p.set("strength", 1.0);
        p.set("profile", Ramp::constant(1.0f));
        p.set("volumize", 0.1);
        for (const auto& [k, v] : extra) p.set(k, v);
    }
    // Each strand's offset at point i from its clump's center there: the mean of its clump's strands.
    std::vector<Vec3f> offsets(const StrandSet& out, std::size_t i) {
        const std::vector<float>& ids = *out.strandChannel("clumpId");
        std::map<long long, std::pair<Vec3f, int>> sums;
        for (std::size_t s = 0; s < out.strandCount(); ++s) {
            auto& [sum, count] = sums[std::llround(ids[s])];
            sum += out.strandPoints(s)[i];
            ++count;
        }
        std::vector<Vec3f> result(out.strandCount());
        for (std::size_t s = 0; s < out.strandCount(); ++s) {
            const auto& [sum, count] = sums[std::llround(ids[s])];
            result[s] = out.strandPoints(s)[i] - sum / static_cast<float>(count);
        }
        return result;
    }
};

TEST(Clump, DefaultsDoNotFlatten) {
    Locks plain({}), spelled({{"flatness", 0.0}, {"flatAlong", std::string("surface")}, {"flatDirection", Vec3f{1, 0, 0}}});
    EXPECT_EQ(plain.sg.eval(plain.clump)->positions(), spelled.sg.eval(spelled.clump)->positions());
}

TEST(Clump, FlatnessSquashesClumpsIntoRibbons) {
    // Upright locks flattened with their width along x: no thickness left along z, the width kept.
    // (As saved before keepLength: the ribbon exactly flat, no segment walked back to its length.)
    Locks round({{"keepLength", false}}),
        ribbon({{"flatness", 1.0}, {"flatAlong", std::string("direction")}, {"flatDirection", Vec3f{1, 0, 0}}, {"keepLength", false}});
    const StrandsPtr a = round.sg.eval(round.clump), b = ribbon.sg.eval(ribbon.clump);
    const std::size_t tip = a->strandPointCount(0) - 1;
    const std::vector<Vec3f> oa = round.offsets(*a, tip), ob = ribbon.offsets(*b, tip);
    float thick = 0.0f, wide = 0.0f, wideBefore = 0.0f;
    for (std::size_t s = 0; s < b->strandCount(); ++s) {
        thick = std::max(thick, std::fabs(ob[s].z));
        wide = std::max(wide, std::fabs(ob[s].x));
        wideBefore = std::max(wideBefore, std::fabs(oa[s].x));
    }
    EXPECT_LT(thick, 1e-4f);
    EXPECT_NEAR(wide, wideBefore, 0.02f);
    // Half flat: half the thickness.
    Locks half({{"flatness", 0.5}, {"flatAlong", std::string("direction")}, {"flatDirection", Vec3f{1, 0, 0}}, {"keepLength", false}});
    const std::vector<Vec3f> oh = half.offsets(*half.sg.eval(half.clump), tip);
    for (std::size_t s = 0; s < b->strandCount(); ++s) EXPECT_NEAR(oh[s].z, 0.5f * oa[s].z, 2e-3f);
}

TEST(Clump, FlatClumpsLieAlongTheScalpOrTurnAtRandom) {
    // Strands combed along the plane (+x): flattened along the surface, the ribbons lie flat on it
    // (no thickness along its normal, +y); turned at random, clumps lie every which way.
    auto flatOn = [&](const std::string& way) {
        Locks l({{"flatness", 1.0}, {"flatAlong", way}}, true);
        const StrandsPtr out = l.sg.eval(l.clump);
        return l.offsets(*out, out->strandPointCount(0) - 1);
    };
    float lying = 0.0f;
    for (const Vec3f& o : flatOn("surface")) lying = std::max(lying, std::fabs(o.y));
    EXPECT_LT(lying, 1e-4f);
    float standing = 0.0f;
    for (const Vec3f& o : flatOn("random")) standing = std::max(standing, std::fabs(o.y));
    EXPECT_GT(standing, 0.02f);
}


// A param's map: an expression, read 0-1.
MapRef expressionMap(const std::string& text) {
    MapRef map;
    map.source = MapRef::Source::Expression;
    map.name = text;
    return map;
}

// Segment i's length of strand s.
float segment(const StrandSet& set, std::size_t s, std::size_t i) {
    return (set.strandPoints(s)[i] - set.strandPoints(s)[i - 1]).length();
}

TEST(Gravity, StrandsHangFromTheRootKeepingTheirLengths) {
    // Strands combed out flat along +x over a plane: under gravity (-y) they hang, tips lowest; the
    // root segment keeps its own direction (stiff at the root), every segment its length.
    ShapeGraph sg;
    const NodeId combed = sg.add(op::kBend, sg.scatter, {{"angle", 180.0}, {"end", 0.0}, {"along", std::string("direction")},
                                                          {"direction", Vec3f{1, 0, 0}}});
    const StrandsPtr before = sg.eval(combed);
    auto tipDrop = [&](const StrandSet& out) {
        double drop = 0.0;
        for (std::size_t s = 0; s < out.strandCount(); ++s) {
            const std::size_t n = out.strandPointCount(s);
            drop += before->strandPoints(s)[n - 1].y - out.strandPoints(s)[n - 1].y;
        }
        return drop / static_cast<double>(out.strandCount());
    };
    const NodeId gravity = sg.add(op::kGravity, combed);
    // (Version 1: the same droop at any length, stiff at the root by its profile's default then.)
    sg.g.node(gravity).setNodeVersion(1);
    sg.g.node(gravity).params().set("stiffnessProfile", Ramp{{0.0f, 1.0f}, {0.25f, 0.5f}, {1.0f, 0.5f}});
    const StrandsPtr out = sg.eval(gravity);
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t n = out->strandPointCount(s);
        EXPECT_EQ(out->strandPoints(s)[0], before->strandPoints(s)[0]);
        EXPECT_EQ(out->strandPoints(s)[1], before->strandPoints(s)[1]);  // the root's segment: fully stiff there
        for (std::size_t i = 1; i < n; ++i) EXPECT_NEAR(segment(*out, s, i), segment(*before, s, i), 1e-5f);
        for (std::size_t i = 2; i < n; ++i) EXPECT_LE(out->strandPoints(s)[i].y, out->strandPoints(s)[i - 1].y + 1e-6f);
    }
    const double hanging = tipDrop(*out);
    EXPECT_GT(hanging, 0.3 * before->extent().longestStrand);
    // Stronger, lower; stiffer, higher; fully stiff, not at all.
    sg.g.node(gravity).params().set("strength", 3.0);
    EXPECT_GT(tipDrop(*sg.eval(gravity)), hanging);
    sg.g.node(gravity).params().set("strength", 1.0);
    sg.g.node(gravity).params().set("stiffnessProfile", Ramp{{0.0f, 1.0f}, {0.25f, 0.8f}, {1.0f, 0.8f}});
    EXPECT_LT(tipDrop(*sg.eval(gravity)), hanging);
    sg.g.node(gravity).params().set("stiffnessProfile", Ramp::constant(1.0f));
    EXPECT_EQ(sg.eval(gravity)->positions(), before->positions());
}

// The level strands' tips, each less its root, over the longest strand's length.
std::vector<Vec3f> tipsOverLength(const StrandSet& out) {
    std::vector<Vec3f> tips;
    const float length = out.extent().longestStrand;
    for (std::size_t s = 0; s < out.strandCount(); ++s) {
        tips.push_back((out.strandPoints(s)[out.strandPointCount(s) - 1] - out.strandPoints(s)[0]) * (1.0f / length));
    }
    return tips;
}

TEST(Gravity, RealHairStandsShortAndHangsLong) {
    // Strands combed out level (+x), a centimetre long: real fur barely droops, its tip about L G / 8
    // below level (a cantilever under its own weight, G = (L / 4.6 cm)^3); the same strands at
    // 30 cm (hairScale 30) hang, their tips most of their length below the root; and strands 10 cm
    // long in the scene take, scaled, the shape these take at hairScale 10.
    auto levelTips = [](double length, double hairScale) {
        ShapeGraph sg;
        sg.g.node(sg.scatter).params().set("length", length);
        const NodeId combed = sg.add(op::kBend, sg.scatter, {{"angle", 180.0}, {"end", 0.0}, {"along", std::string("direction")},
                                                              {"direction", Vec3f{1, 0, 0}}});
        const StrandsPtr level = sg.eval(combed);
        const StrandsPtr out = sg.eval(sg.add(op::kGravity, combed, {{"hairScale", hairScale}}));
        for (std::size_t s = 0; s < out->strandCount(); ++s) {
            for (std::size_t i = 1; i < out->strandPointCount(s); ++i) EXPECT_NEAR(segment(*out, s, i), segment(*level, s, i), 1e-5f * length);
        }
        return std::make_pair(tipsOverLength(*level), tipsOverLength(*out));
    };
    const auto [level, fur] = levelTips(1.0, 1.0);
    const double g = std::pow(1.0 / 4.6, 3.0);
    for (std::size_t s = 0; s < fur.size(); ++s) {
        const double drop = level[s].y - fur[s].y;
        EXPECT_GT(drop, 0.5 * g / 8.0) << s;
        EXPECT_LT(drop, 1.5 * g / 8.0) << s;
    }
    const auto hanging = levelTips(1.0, 30.0).second;
    for (std::size_t s = 0; s < hanging.size(); ++s) EXPECT_GT(level[s].y - hanging[s].y, 0.6) << s;
    const auto scaled = levelTips(1.0, 10.0).second, tall = levelTips(10.0, 1.0).second;
    ASSERT_EQ(scaled.size(), tall.size());
    for (std::size_t s = 0; s < scaled.size(); ++s) EXPECT_LT((scaled[s] - tall[s]).length(), 1e-3f) << s;
}

TEST(Gravity, WetHairHangsFlatter) {
    // A Wet before it writes each strand's wetness: at 1 the gravito-bending length is 30% shorter
    // (keratin half as stiff, the hair 30% heavier), so a level strand of fur droops (1 / 0.7)^3,
    // about 2.9 times as far; at 0, or with no wetness channel, as dry.
    auto drops = [](double wetness, bool channel) {
        ShapeGraph sg;
        sg.g.node(sg.scatter).params().set("length", 1.0);
        NodeId combed = sg.add(op::kBend, sg.scatter, {{"angle", 180.0}, {"end", 0.0}, {"along", std::string("direction")},
                                                         {"direction", Vec3f{1, 0, 0}}});
        if (channel) combed = sg.add(op::kAttribute, combed, {{"name", std::string("wetness")}, {"value", wetness}});
        const StrandsPtr level = sg.eval(combed);
        const StrandsPtr out = sg.eval(sg.add(op::kGravity, combed, {}));
        std::vector<double> d;
        const auto a = tipsOverLength(*level), b = tipsOverLength(*out);
        for (std::size_t s = 0; s < a.size(); ++s) d.push_back(a[s].y - b[s].y);
        return d;
    };
    const auto dry = drops(0.0, false), dryChannel = drops(0.0, true), wet = drops(1.0, true);
    ASSERT_EQ(dry.size(), wet.size());
    for (std::size_t s = 0; s < dry.size(); ++s) {
        EXPECT_NEAR(dryChannel[s], dry[s], 1e-6) << s;
        EXPECT_NEAR(wet[s] / dry[s], std::pow(1.0 / 0.7, 3.0), 0.25) << s;
    }
}

TEST(Gravity, ByWidthThickerHairDroopsLess) {
    // byWidth: a level strand of fur droops (l0 / l)^3, l going as the width to the two thirds: a
    // hair twice the 70 microns (0.014 cm, hairScale 1) droops a quarter as far (2^-2), one half as
    // thick four times as far; 70 microns as without it; off, the widths change nothing.
    auto drops = [](double width, bool byWidth) {
        ShapeGraph sg;
        sg.g.node(sg.scatter).params().set("length", 1.0);
        NodeId combed = sg.add(op::kBend, sg.scatter, {{"angle", 180.0}, {"end", 0.0}, {"along", std::string("direction")},
                                                         {"direction", Vec3f{1, 0, 0}}});
        if (width > 0.0) combed = sg.add(op::kWidth, combed, {{"width", width}, {"randomness", 0.0}, {"tipTaper", 0.0}});
        const StrandsPtr level = sg.eval(combed);
        const StrandsPtr out = sg.eval(sg.add(op::kGravity, combed, {{"byWidth", byWidth}}));
        std::vector<double> d;
        const auto a = tipsOverLength(*level), b = tipsOverLength(*out);
        for (std::size_t s = 0; s < a.size(); ++s) d.push_back(a[s].y - b[s].y);
        return d;
    };
    const auto plain = drops(0.0, true), reference = drops(0.007, true), thick = drops(0.014, true), thin = drops(0.0035, true),
               off = drops(0.014, false);
    ASSERT_EQ(plain.size(), thick.size());
    for (std::size_t s = 0; s < plain.size(); ++s) {
        EXPECT_NEAR(reference[s], plain[s], 1e-4 * std::max(plain[s], 1e-3)) << s;
        EXPECT_NEAR(off[s], plain[s], 1e-6) << s;
        EXPECT_NEAR(thick[s] / plain[s], 0.25, 0.05) << s;
        EXPECT_NEAR(thin[s] / plain[s], 4.0, 0.8) << s;
    }
}

TEST(Gravity, TheShapeDoesNotDependOnThePointCount) {
    // The same strands at 16 and 64 points: their tips hang to within a few percent of the length.
    auto tips = [](std::int64_t segments) {
        ShapeGraph sg;
        sg.g.node(sg.segmentsNode).params().set("segments", segments);
        const NodeId combed = sg.add(op::kBend, sg.scatter, {{"angle", 180.0}, {"end", 0.0}, {"along", std::string("direction")},
                                                              {"direction", Vec3f{1, 0, 0}}});
        const StrandsPtr out = sg.eval(sg.add(op::kGravity, combed, {{"hairScale", 30.0}}));  // (30 cm: hanging)
        std::vector<Vec3f> result;
        for (std::size_t s = 0; s < out->strandCount(); ++s) result.push_back(out->strandPoints(s)[out->strandPointCount(s) - 1]);
        return std::make_pair(result, out->extent().longestStrand);
    };
    const auto [coarse, length] = tips(15);
    const auto fine = tips(63).first;
    ASSERT_EQ(coarse.size(), fine.size());
    for (std::size_t s = 0; s < coarse.size(); ++s) EXPECT_LT((coarse[s] - fine[s]).length(), 0.05f * length) << "strand " << s;
}

TEST(Displace, MovesStrandsAlongTheNormalOrADirection) {
    // keepLength off (version 1's way): each point moved alone.
    ShapeGraph sg;
    const StrandsPtr before = sg.eval(sg.scatter);
    const NodeId lift =
        sg.add(op::kDisplace, sg.scatter, {{"distance", 0.1}, {"profile", Ramp::constant(1.0f)}, {"keepLength", false}});
    const NodeId side = sg.add(op::kDisplace, sg.scatter, {{"distance", 0.1}, {"profile", Ramp::constant(1.0f)},
                                                           {"along", std::string("direction")}, {"direction", Vec3f{2, 0, 0}},
                                                           {"keepLength", false}});
    const NodeId ramped = sg.add(op::kDisplace, sg.scatter,
                                 {{"distance", expressionMap("0.2 * t")}, {"profile", Ramp::constant(1.0f)}, {"keepLength", false}});
    const StrandsPtr up = sg.eval(lift), across = sg.eval(side), byT = sg.eval(ramped);
    for (std::size_t s = 0; s < before->strandCount(); ++s) {
        const std::size_t n = before->strandPointCount(s);
        EXPECT_EQ(up->strandPoints(s)[0], before->strandPoints(s)[0]);
        for (std::size_t i = 1; i < n; ++i) {
            EXPECT_NEAR((moved(*up, *before, s, i) - Vec3f(0, 0.1f, 0)).length(), 0.0f, 1e-6f);      // the plane's normal: +y
            EXPECT_NEAR((moved(*across, *before, s, i) - Vec3f(0.1f, 0, 0)).length(), 0.0f, 1e-6f);  // the direction, unit
            const float t = static_cast<float>(i) / static_cast<float>(n - 1);
            EXPECT_NEAR(moved(*byT, *before, s, i).y, 0.2f * t, 1e-3f);  // per point: t by arc length
        }
    }
}

TEST(Displace, KeepsEachHairsLengthByDefault) {
    // keepLength (version 2, on for new nodes): the displaced strand rebuilt from its root at the
    // lengths it came with, so a sideways push turns the hair over instead of stretching it; a
    // version 1 node keeps the points moved alone.
    ShapeGraph sg;
    const StrandsPtr before = sg.eval(sg.scatter);
    const std::map<std::string, ParamValue> push = {{"distance", 0.3}, {"along", std::string("direction")}, {"direction", Vec3f{1, 0, 0}}};
    const NodeId kept = sg.add(op::kDisplace, sg.scatter, push);
    const StrandsPtr out = sg.eval(kept);
    float most = 0.0f;
    for (std::size_t s = 0; s < before->strandCount(); ++s) {
        const std::size_t n = before->strandPointCount(s);
        EXPECT_EQ(out->strandPoints(s)[0], before->strandPoints(s)[0]);
        for (std::size_t i = 1; i < n; ++i) {
            const float was = (before->strandPoints(s)[i] - before->strandPoints(s)[i - 1]).length();
            const float now = (out->strandPoints(s)[i] - out->strandPoints(s)[i - 1]).length();
            EXPECT_NEAR(now, was, 1e-4f * (1.0f + was)) << s << " " << i;
        }
        most = std::max(most, out->strandPoints(s)[n - 1].x - before->strandPoints(s)[n - 1].x);
    }
    EXPECT_GT(most, 0.1f) << "the tips still move the push's way";
    // Saved at version 1: the former default, off (points moved alone, the hair longer).
    const GraphDocument old = loadGraphJson(R"({"version": 1, "output": "d", "nodes": [{"name": "d", "type": "Displace", "version": 1}]})");
    EXPECT_FALSE(old.graph.node(old.node("d")).params().getBool("keepLength"));
}


// A sphere's strands (symmetric about x = 0), mirrored by `params`.
struct Mirrored {
    Graph g;
    ExternalInputs ext;
    MeshPtr scalp = test::makeSphere(24, 48, 1.0f);
    NodeId scatter = 0, mirror = 0;
    explicit Mirrored(const std::map<std::string, ParamValue>& params) {
        ext.set("scalp", scalp, scalp->contentHash());
        const NodeId scalpNode = g.addNode(op::kScalp);
        scatter = g.addNode(op::kScatter);
        g.node(scatter).params().set("density", 40.0);
        g.connect(scalpNode, scatter, 0);
        mirror = g.addNode(op::kMirror);
        g.connect(scatter, mirror, 0);
        for (const auto& [k, v] : params) g.node(mirror).params().set(k, v);
    }
    StrandsPtr eval(NodeId id) {
        EvalContext ctx;
        ctx.externals = &ext;
        return g.evaluateStrands(id, ctx);
    }
};

TEST(Mirror, OneSideMirroredOntoTheOther) {
    // Replace: the strands rooted at x > 0 (and those on the plane) kept, the others replaced by
    // the mirrors of the kept, rooted on the sphere where they land (it is symmetric: right there).
    Mirrored m({});
    const StrandsPtr in = m.eval(m.scatter), out = m.eval(m.mirror);
    std::size_t positive = 0, onPlane = 0;
    auto planar = [](float x) { return std::fabs(x) <= 1e-5f * (1.0f + std::fabs(x)); };
    for (std::size_t s = 0; s < in->strandCount(); ++s) {
        const float x = in->strandPoints(s)[0].x;
        positive += x > 0.0f && !planar(x);
        onPlane += planar(x);
    }
    ASSERT_EQ(out->strandCount(), 2 * positive + onPlane);
    std::set<StrandId> ids(out->ids().begin(), out->ids().end());
    EXPECT_EQ(ids.size(), out->strandCount());  // every ID its own
    const std::size_t kept = positive + onPlane;
    for (std::size_t s = 0; s < kept; ++s) EXPECT_GE(out->strandPoints(s)[0].x, -1e-5f);
    std::map<StrandId, std::size_t> byId;
    for (std::size_t s = 0; s < in->strandCount(); ++s) byId[in->ids()[s]] = s;
    std::size_t k = kept;
    for (std::size_t s = 0; s < kept; ++s) {
        const std::size_t source = byId.at(out->ids()[s]);
        if (planar(in->strandPoints(source)[0].x)) continue;
        // Its mirror: the points mirrored across x = 0, rooted where they start.
        ASSERT_LT(k, out->strandCount());
        for (std::size_t i = 0; i < out->strandPointCount(k); ++i) {
            const Vec3f p = in->strandPoints(source)[i];
            EXPECT_NEAR((out->strandPoints(k)[i] - Vec3f(-p.x, p.y, p.z)).length(), 0.0f, 1e-4f);
        }
        ASSERT_GE(out->roots()[k].face, 0);
        EXPECT_NEAR((m.scalp->position(out->roots()[k]) - out->strandPoints(k)[0]).length(), 0.0f, 1e-4f);
        ++k;
    }
    // The other side kept instead, and every strand's mirror added.
    Mirrored negative({{"side", std::string("negative")}});
    for (const Vec3f& p : {negative.eval(negative.mirror)->strandPoints(0)[0]}) EXPECT_LE(p.x, 0.0f);
    Mirrored add({{"mode", std::string("add")}});
    EXPECT_EQ(add.eval(add.mirror)->strandCount(), 2 * in->strandCount() - onPlane);
    // Across another plane (z = 0.3), the mirrors start where the sphere is: moved onto it.
    Mirrored off({{"axis", std::string("z")}, {"offset", 0.3}});
    const StrandsPtr moved = off.eval(off.mirror);
    for (std::size_t s = 0; s < moved->strandCount(); ++s) {
        ASSERT_GE(moved->roots()[s].face, 0);
        EXPECT_NEAR((off.scalp->position(moved->roots()[s]) - moved->strandPoints(s)[0]).length(), 0.0f, 1e-4f);
    }
}

TEST(Mirror, GuidesInGuidesOut) {
    // Fed guides, it gives guides (a Curves node): Guides -> Mirror -> Interpolate's guides.
    GroomData data;
    data.scalp = test::makeSphere(24, 48, 1.0f);
    auto guides = std::make_shared<GuideSet>();
    guides->add(1, test::straightCurve({0.6f, 0.8f, 0.0f}, {0.6f, 0.8f, 0.0f}, 4));
    guides->add(2, test::straightCurve({0.0f, 0.8f, 0.6f}, {0.0f, 0.8f, 0.6f}, 4));
    guides->rootOnMesh(*data.scalp);
    data.guides = guides;
    data.graphJson = R"({"version": 1, "output": "out", "nodes": [
        {"name": "guides", "type": "Guides"}, {"name": "mirror", "type": "Mirror"},
        {"name": "scalp", "type": "Scalp"}, {"name": "scatter", "type": "Scatter", "params": {"density": 20.0}},
        {"name": "interpolate", "type": "Interpolate"}, {"name": "out", "type": "Output"}],
      "connections": [{"from": "guides", "to": "mirror", "input": "strands"}, {"from": "scalp", "to": "scatter", "input": "scalp"},
        {"from": "scatter", "to": "interpolate", "input": "strands"}, {"from": "mirror", "to": "interpolate", "input": "guides"},
        {"from": "scalp", "to": "interpolate", "input": "scalp"}, {"from": "interpolate", "to": "out", "input": "strands"}]})";
    GroomSession session(data);
    const ViewResult& view = session.evaluate(ViewRequest{});
    ASSERT_TRUE(view.errors.empty()) << view.errors.front();
    const GraphDocument& doc = *session.viewDocument();
    const GuidesPtr mirrored = valueAs<GuidesPtr>(doc.graph.cachedValue(doc.nodesByName.at("mirror")));
    ASSERT_TRUE(mirrored);
    ASSERT_EQ(mirrored->guides().size(), 3u);  // the one at x = 0.6, its mirror, the one on the plane
    const Guide& made = mirrored->guides().back();
    EXPECT_NEAR(made.points.back().x, -1.2f, 1e-3f);
    EXPECT_GE(made.root.face, 0);
}

TEST(Mirror, AsymmetryTurnsAndGrowsTheMirroredSideSmoothly) {
    // Bent strands on a sphere (Noise), every one's mirror added. asymmetry (Mirror 2) turns each
    // mirror about its root around the normal and grows or shrinks it, by a smooth noise over the
    // scalp: the kept strands and every root as they were, each mirror within the limits, nearby
    // mirrors alike. 0, or a node saved at version 1, the exact mirror.
    const MeshPtr scalp = test::makeSphere(24, 48, 1.0f);
    ExternalInputs ext;
    ext.set("scalp", scalp, scalp->contentHash());
    auto run = [&](const std::string& mirrorParams, int version) {
        GraphDocument doc = loadGraphJson(R"({"version": 1, "output": "mirror", "nodes": [
            {"name": "scalp", "type": "Scalp"}, {"name": "scatter", "type": "Scatter", "params": {"density": 60.0}},
            {"name": "noise", "type": "Noise", "params": {"amplitude": 0.15, "frequency": 2.0}},
            {"name": "mirror", "type": "Mirror", "version": )" + std::to_string(version) +
                                          R"(, "params": {"mode": "add", )" + mirrorParams + R"(}}],
          "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"}, {"from": "scatter", "to": "noise", "input": "strands"},
            {"from": "noise", "to": "mirror", "input": "strands"}]})");
        EvalContext ctx;
        ctx.externals = &ext;
        return doc.graph.evaluateStrands(doc.node("mirror"), ctx);
    };
    const StrandsPtr exact = run(R"("asymmetry": 0.0)", 2);
    EXPECT_EQ(positionsDigest(*exact), positionsDigest(*run(R"("asymmetry": 1.0)", 1))) << "version 1: no asymmetry";
    const StrandsPtr varied = run(R"("asymmetry": 1.0, "asymmetryAngle": 20.0, "asymmetryLength": 0.2, "asymmetrySize": 1.0)", 2);
    ASSERT_EQ(varied->strandCount(), exact->strandCount());
    ASSERT_EQ(varied->ids(), exact->ids());
    // Turned alone (no length change: that slides the tip along a bent strand).
    const StrandsPtr turned = run(R"("asymmetry": 1.0, "asymmetryAngle": 20.0, "asymmetryLength": 0.0, "asymmetrySize": 1.0)", 2);
    auto arc = [](const StrandSet& set, std::size_t s) {
        float a = 0.0f;
        for (std::size_t i = 1; i < set.strandPointCount(s); ++i) a += (set.strandPoints(s)[i] - set.strandPoints(s)[i - 1]).length();
        return a;
    };
    // Kept strands first (Mirror's layout), then the mirrors: tell them by their points moving.
    std::size_t changed = 0, longer = 0, shorter = 0;
    float mostTurn = 0.0f;
    for (std::size_t s = 0; s < exact->strandCount(); ++s) {
        const std::size_t n = exact->strandPointCount(s);
        ASSERT_EQ(varied->strandPointCount(s), n);
        EXPECT_EQ(exact->strandPoints(s)[0], varied->strandPoints(s)[0]) << "roots stay";
        bool same = true;
        for (std::size_t i = 0; i < n; ++i) same = same && exact->strandPoints(s)[i] == varied->strandPoints(s)[i];
        if (same) continue;
        ++changed;
        const float k = arc(*varied, s) / arc(*exact, s);
        EXPECT_GE(k, 0.8f - 1e-3f);
        EXPECT_LE(k, 1.2f + 1e-3f);
        longer += k > 1.03f;
        shorter += k < 0.97f;
        // Turned about the normal: the tip's way from the root, projected off the normal.
        const Vec3f root = exact->strandPoints(s)[0], normal = root.normalized();
        auto flat = [&](const Vec3f& v) { return v - normal * v.dot(normal); };
        EXPECT_NEAR(arc(*turned, s), arc(*exact, s), 1e-3f * arc(*exact, s)) << "a turn keeps the length";
        const Vec3f a = flat(exact->strandPoints(s)[n - 1] - root), b = flat(turned->strandPoints(s)[n - 1] - root);
        if (a.length() > 0.05f && b.length() > 0.05f) {
            const float c = std::clamp(a.normalized().dot(b.normalized()), -1.0f, 1.0f);
            mostTurn = std::max(mostTurn, std::acos(c) * 180.0f / 3.14159265f);
        }
    }
    EXPECT_GT(changed, exact->strandCount() / 4) << "most mirrors vary";
    EXPECT_LT(changed, exact->strandCount() * 2 / 3) << "the kept side as it was";
    EXPECT_GT(longer, 0u);
    EXPECT_GT(shorter, 0u);
    EXPECT_GT(mostTurn, 5.0f);
    EXPECT_LT(mostTurn, 22.0f);
    // Another seed, another pattern; the same seed, the same result.
    EXPECT_NE(positionsDigest(*varied), positionsDigest(*run(R"("asymmetry": 1.0, "asymmetryAngle": 20.0, "asymmetryLength": 0.2, "asymmetrySize": 1.0, "seed": 3)", 2)));
    EXPECT_EQ(positionsDigest(*varied), positionsDigest(*run(R"("asymmetry": 1.0, "asymmetryAngle": 20.0, "asymmetryLength": 0.2, "asymmetrySize": 1.0)", 2)));
}

TEST(Noise, ANoteSaysWhenTheFrequencyOutrunsTheSegments) {
    // Frequency per scene unit (Noise 3): a strand L long at frequency f spans f L cells, and its
    // 31 segments draw the noise in full up to half a cell each. Past that it fades and the hair
    // straightens: the node says so, and how many segments draw it (2 f L), on the strands' own
    // lengths, not as if each were one unit long (the note's check before).
    ShapeGraph sg;
    const StrandsPtr strands = sg.eval(sg.scatter);
    float longest = 0.0f;
    for (std::size_t s = 0; s < strands->strandCount(); ++s) {
        float arc = 0.0f;
        for (std::size_t i = 1; i < strands->strandPointCount(s); ++i) arc += (strands->strandPoints(s)[i] - strands->strandPoints(s)[i - 1]).length();
        longest = std::max(longest, arc);
    }
    ASSERT_GT(longest, 0.0f);
    ASSERT_EQ(strands->uniformPointCount(), 32u);
    const NodeId drawn = sg.add(op::kNoise, sg.scatter, {{"frequency", 10.0 / longest}});
    EXPECT_TRUE(sg.note(drawn).empty()) << sg.note(drawn);  // 10 cells: a third of a cell a segment
    const NodeId faded = sg.add(op::kNoise, sg.scatter, {{"frequency", 40.0 / longest}});
    const std::string note = sg.note(faded);  // 40 cells: more than one a segment
    EXPECT_NE(note.find("the hair straightens"), std::string::npos) << note;
    unsigned segments = 0;
    const std::size_t at = note.find("give Resample ");
    ASSERT_NE(at, std::string::npos) << note;
    ASSERT_EQ(std::sscanf(note.c_str() + at, "give Resample %u", &segments), 1) << note;
    EXPECT_GE(segments, 80u);
    EXPECT_LE(segments, 81u);
    // Kinky noise draws its own knots: nothing fades, no note.
    const NodeId kinky = sg.add(op::kNoise, sg.scatter, {{"frequency", 40.0 / longest}, {"mode", std::string("kinky")}});
    EXPECT_TRUE(sg.note(kinky).empty()) << sg.note(kinky);
}

// A Noise saved at version 1 (as a groom from before Noise 2 holds it: "space", two octaves by
// default, no keepLength), fed strands `length` long (a number, or a map as JSON) on a plane
// `size` across, and the strands it makes before and after Upgrade Node; also what the upgrade
// did before issue 164 (the frequency's number kept, as waves per unit, and the params at their
// former defaults moved to the new ones: one octave, keepLength on), and the upgraded node's params.
// Also a new Noise's strands with the same params (frequencyPer left out, and set to unit).
struct UpgradedNoise {
    StrandsPtr old, upgraded, before164, fresh, freshUnit;
    nlohmann::json params;
};
UpgradedNoise upgradeOldNoise(const nlohmann::json& length, float size) {
    nlohmann::json graph = nlohmann::json::parse(R"({"output": "out", "nodes": [
        {"name": "scalp", "type": "Scalp"},
        {"name": "scatter", "type": "Scatter", "params": {"density": 60.0, "segments": 31}},
        {"name": "noise", "type": "Noise", "version": 1, "params": {"amplitude": 0.3, "frequency": 2.22, "seed": 3,
            "space": "strand", "profile": [[0.0, 0.0], [0.12, 0.48], [0.43, 0.88], [1.0, 1.0]]}},
        {"name": "out", "type": "Output"}],
      "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"}, {"from": "scatter", "to": "noise", "input": "strands"},
        {"from": "noise", "to": "out", "input": "strands"}]})");
    graph["nodes"][1]["params"]["length"] = length;
    GroomData data;
    data.scalp = test::makePlane(8);
    data.graphJson = graph.dump();
    GroomSession session(data);
    if (size != 1.0f) {  // (the groom grows with its scalp: k from the size it was first measured at)
        session.evaluate(ViewRequest{});
        session.setScalp(test::makePlane(8, size));
    }
    auto evaluated = [&](const std::string& text) {
        session.setGraphJson(text);
        const ViewResult& view = session.evaluate(ViewRequest{});
        EXPECT_TRUE(view.errors.empty()) << view.errors.front();
        return view.strands;
    };
    UpgradedNoise out;
    out.old = evaluated(data.graphJson);
    EXPECT_NEAR(session.groomScale(), size, 1e-4) << "the groom at k times its size";
    GraphEdit edit(data.graphJson);
    EXPECT_TRUE(edit.upgradeNode("noise"));
    EXPECT_FALSE(edit.upgradeNode("noise"));
    EXPECT_EQ(edit.nodeVersion("noise"), 3);
    nlohmann::json upgraded = nlohmann::json::parse(edit.toJson());
    for (nlohmann::json& n : upgraded["nodes"]) {
        if (n["name"] == "noise") out.params = n["params"];
    }
    out.upgraded = evaluated(upgraded.dump());
    for (nlohmann::json& n : upgraded["nodes"]) {
        if (n["name"] != "noise") continue;
        n["params"]["frequencyPer"] = "unit";
        n["params"]["octaves"] = 1;
        n["params"]["keepLength"] = true;
    }
    out.before164 = evaluated(upgraded.dump());
    for (nlohmann::json& n : upgraded["nodes"]) {
        if (n["name"] == "noise") n["params"].erase("frequencyPer");
    }
    out.fresh = evaluated(upgraded.dump());
    for (nlohmann::json& n : upgraded["nodes"]) {
        if (n["name"] == "noise") n["params"]["frequencyPer"] = "unit";
    }
    out.freshUnit = evaluated(upgraded.dump());
    return out;
}

// The largest and the mean distance between the points of two sets of the same strands.
std::pair<float, float> pointDistances(const StrandSet& a, const StrandSet& b) {
    EXPECT_EQ(a.pointCount(), b.pointCount());
    float most = 0.0f;
    double sum = 0.0;
    const std::size_t n = std::min(a.pointCount(), b.pointCount());
    for (std::size_t i = 0; i < n; ++i) {
        const float d = (a.positions()[i] - b.positions()[i]).length();
        most = std::max(most, d);
        sum += d;
    }
    return {most, n ? static_cast<float>(sum / static_cast<double>(n)) : 0.0f};
}

TEST(Noise, UpgradeKeepsAnOldNodesLook) {
    // Issue 164: an old Noise upgraded changed its look completely. Before version 3 its strand
    // space frequency was waves per strand (each strand `frequency` waves whatever its length);
    // from 3, waves per scene unit. Upgrade sets frequencyPer strand and keeps the number, every
    // strand its own waves again, and keeps what its other params meant (two octaves, keepLength
    // off: only new nodes' defaults changed). Strands of one length or of many, the groom at its
    // size or grown with a scalp twice as big: the same strands, to float rounding (the profile
    // read by arc length where the old node counted points: the same on evenly spaced points).
    for (const float size : {1.0f, 2.0f}) {
        for (const nlohmann::json& length : {nlohmann::json(3.0), nlohmann::json{{"expression", "2 + 2 * rand"}}}) {
            const UpgradedNoise noise = upgradeOldNoise(length, size);
            EXPECT_DOUBLE_EQ(noise.params["frequency"].get<double>(), 2.22);
            EXPECT_EQ(noise.params["frequencyPer"].get<std::string>(), "strand");
            EXPECT_EQ(noise.params["octaves"].get<int>(), 2);
            EXPECT_FALSE(noise.params["keepLength"].get<bool>());
            EXPECT_EQ(noise.params["coherence"].get<std::string>(), "strand");
            const auto [most, mean] = pointDistances(*noise.old, *noise.upgraded);
            const float before = pointDistances(*noise.old, *noise.before164).second;
            std::printf("  plane %g, strands %s long: upgraded within %.2e (mean %.2e); before the fix, mean %.3f\n", size,
                        length.dump().c_str(), most, mean, before);
            EXPECT_LT(most, 1e-5f * size) << length.dump();
            EXPECT_GT(before, 0.1f * 0.3f * size) << "the look changed before the fix";
            // A new Noise counts per scene unit, as before frequencyPer: left out or set to unit.
            EXPECT_EQ(noise.fresh->contentHash(), noise.freshUnit->contentHash());
            EXPECT_EQ(noise.fresh->contentHash(), noise.before164->contentHash());
        }
    }
    // World space was per unit already: upgraded, it stays so. Version 2's octaves (1) stay.
    const std::string saved = R"({"nodes": [{"name": "world", "type": "Noise", "version": 2, "params": {"coherence": "world", "frequency": 1.5}},
        {"name": "clump", "type": "Noise", "version": 2, "params": {"coherence": "clump", "frequency": 4.0}}], "output": "world"})";
    GraphEdit edit(saved);
    EXPECT_EQ(edit.upgradeNodes(), (std::vector<std::string>{"world", "clump"}));
    const nlohmann::json upgraded = nlohmann::json::parse(edit.toJson());
    for (const nlohmann::json& n : upgraded["nodes"]) {
        EXPECT_EQ(n["params"]["frequencyPer"].get<std::string>(), n["name"] == "world" ? "unit" : "strand") << n["name"];
        EXPECT_DOUBLE_EQ(n["params"]["frequency"].get<double>(), n["name"] == "world" ? 1.5 : 4.0) << n["name"];
        EXPECT_EQ(n["params"]["octaves"].get<int>(), 1) << n["name"];
        EXPECT_FALSE(n["params"]["keepLength"].get<bool>()) << n["name"];
    }
    // A new node: per unit, an advanced param, not on a node saved before version 3.
    const nlohmann::json spec = nlohmann::json::parse(GraphEdit(saved).nodeSpecJson("world"));
    for (const nlohmann::json& p : spec["params"]) {
        if (p["name"] != "frequencyPer") continue;
        EXPECT_EQ(p["default"].get<std::string>(), "unit");
        EXPECT_TRUE(p.value("advanced", false));
        EXPECT_EQ(p.value("addedIn", 0), 3);
    }
}

TEST(Noise, KinkyIsStraightBetweenRandomKnots) {
    // Strands of 33 points, kinks 4 to the length: between knots (every 8 points) each point's
    // offset is the straight blend of the knots' (no bend), at the knots the strand kinks.
    ShapeGraph sg;
    sg.g.node(sg.segmentsNode).params().set("segments", std::int64_t{32});
    const StrandsPtr before = sg.eval(sg.scatter);
    const NodeId smooth = sg.add(op::kNoise, sg.scatter);
    sg.g.node(smooth).params().set("keepLength", false);  // (as saved before keepLength)
    const NodeId spelled = sg.add(op::kNoise, sg.scatter, {{"mode", std::string("smooth")}});
    sg.g.node(spelled).params().set("keepLength", false);  // (as saved before keepLength)
    EXPECT_EQ(sg.eval(smooth)->positions(), sg.eval(spelled)->positions());  // the default: as before
    const NodeId kinky = sg.add(op::kNoise, sg.scatter, {{"keepLength", false}, {"mode", std::string("kinky")}, {"frequency", 4.0}, {"amplitude", 0.1},
                                                         {"profile", Ramp::constant(1.0f)}, {"octaves", std::int64_t{1}}});
    const StrandsPtr out = sg.eval(kinky);
    std::size_t kinks = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        ASSERT_EQ(out->strandPointCount(s), 33u);
        for (std::size_t i = 2; i + 1 < 33; ++i) {
            const Vec3f bend = moved(*out, *before, s, i + 1) - moved(*out, *before, s, i) * 2.0f + moved(*out, *before, s, i - 1);
            if (i % 8 != 0) {
                EXPECT_LT(bend.length(), 1e-5f) << "strand " << s << " point " << i;  // straight between knots
            } else {
                kinks += bend.length() > 1e-3f;
            }
        }
    }
    EXPECT_GT(kinks, out->strandCount() * 2);  // sharp at the knots
    // World space: neighbours kink alike (their knots from the noise at their roots); strand
    // space: each its own.
    auto spread = [&](const std::string& space) {
        const NodeId n = sg.add(op::kNoise, sg.scatter, {{"keepLength", false}, {"mode", std::string("kinky")}, {"coherence", space}, {"frequency", 2.0},
                                                         {"amplitude", 0.1}, {"profile", Ramp::constant(1.0f)}});
        const StrandsPtr k = sg.eval(n);
        double sum = 0.0;
        for (std::size_t s = 1; s < k->strandCount(); ++s) {
            if ((before->strandPoints(s)[0] - before->strandPoints(s - 1)[0]).length() > 0.05f) continue;
            sum += (moved(*k, *before, s, 16) - moved(*k, *before, s - 1, 16)).length();
        }
        return sum;
    };
    EXPECT_LT(spread("world") * 3.0, spread("strand"));
}

TEST(Width, RandomnessVariesEachStrandsWidth) {
    // Each strand's widths times one factor of its own, within the randomness either way; none
    // without it (the widths as before), others with another seed.
    ShapeGraph sg;
    const NodeId plain = sg.add(op::kWidth, sg.scatter, {{"width", 0.01}, {"randomness", 0.0}});
    const NodeId none = sg.add(op::kWidth, sg.scatter, {{"width", 0.01}, {"randomness", 0.0}, {"seed", std::int64_t{4}}});
    EXPECT_EQ(sg.eval(plain)->widths(), sg.eval(none)->widths());
    const NodeId varied = sg.add(op::kWidth, sg.scatter, {{"width", 0.01}, {"randomness", 0.4}});
    const NodeId reseeded = sg.add(op::kWidth, sg.scatter, {{"width", 0.01}, {"randomness", 0.4}, {"seed", std::int64_t{9}}});
    const StrandsPtr base = sg.eval(plain), out = sg.eval(varied), other = sg.eval(reseeded);
    float lo = 2.0f, hi = 0.0f;
    std::size_t differ = 0;
    for (std::size_t s = 0; s < out->strandCount(); ++s) {
        const std::size_t begin = out->strandBegin(s), n = out->strandPointCount(s);
        const float factor = out->widths()[begin] / base->widths()[begin];
        for (std::size_t k = 0; k < n; ++k) EXPECT_NEAR(out->widths()[begin + k], base->widths()[begin + k] * factor, 1e-8f);
        lo = std::min(lo, factor);
        hi = std::max(hi, factor);
        differ += std::fabs(other->widths()[begin] / base->widths()[begin] - factor) > 1e-3f;
    }
    EXPECT_GE(lo, 0.6f - 1e-5f);
    EXPECT_LE(hi, 1.4f + 1e-5f);
    EXPECT_LT(lo, 0.7f);
    EXPECT_GT(hi, 1.3f);
    EXPECT_GT(differ, out->strandCount() / 2);
}

TEST(Performance, GravityAndDisplaceAt100kStrands) {
    // Not in the spec's budget; printed so the docs can quote it (as CombAndCollideAt100kStrands).
    auto scalp = test::makeSphere(60, 120, 1.0f);
    ExternalInputs ext;
    ext.set("scalp", MeshPtr(scalp), scalp->contentHash());
    EvalContext ctx;
    ctx.externals = &ext;
    ctx.strandSegments = 15;
    auto scatter = OperatorRegistry::instance().create(op::kScatter);
    scatter->params().set("density", 8000.0);
    const StrandsPtr strands = valueAs<StrandsPtr>(scatter->evaluate(ctx, {MeshPtr(scalp)}));
    ASSERT_GT(strands->strandCount(), 90000u);
    auto timed = [&](Operator& op) {
        const auto t0 = std::chrono::steady_clock::now();
        const StrandsPtr out = valueAs<StrandsPtr>(op.evaluate(ctx, {strands}));
        EXPECT_TRUE(out);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    auto gravity = OperatorRegistry::instance().create(op::kGravity);
    auto displace = OperatorRegistry::instance().create(op::kDisplace);
    const double gravityMs = timed(*gravity), displaceMs = timed(*displace);
    std::printf("[ perf ] %zu strands x 16: Gravity %.1f ms, Displace %.1f ms\n", strands->strandCount(), gravityMs, displaceMs);
    EXPECT_LT(gravityMs, 2000.0);
}

}  // namespace
}  // namespace groomlab
