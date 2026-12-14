// SPDX-License-Identifier: Apache-2.0
// Curl: wraps strands into curls around their current shape.
//
// The curl itself is look.slang's (CurlCS, CurlAxesCS: the curve, frames, spacing and weighted
// curls described there), run on the CPU engine (look_cpu.h). Here: where the points coming in are
// too few a turn for the tolerance (a coil over a strand of 40 segments), Curl first cuts each of the
// strand's segments into as many as its longest needs at the most the curl turns there (its
// frequency, randomness, frequencyProfile and spacingRandom at their most; a zigzag enough to keep
// its kinks' peaks), up to maxSegments, on the strand taken as a smooth curve (each point keeping
// its share of the strand: each segment a cubic Hermite curve between its points, the slope at a
// point the derivative there of the parabola through it and its neighbours, spaced by their
// distances), then the stage curls those points as its own.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/look/look_cpu.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/portable_math.h"
#include "groomlab/profile.h"
#include "incremental.h"
#include "internal.h"

namespace groomlab {

namespace {

constexpr float kPi = 3.14159265359f;

// ---- A polyline as a smooth curve (look.slang secantOf, slopeFrom, hermiteAt), the points Curl
// adds placed on it

// The unit direction from a to b, its length into h (zero: none).
Vec3f secantOf(const Vec3f& a, const Vec3f& b, float* h) {
    const Vec3f d = b - a;
    *h = d.length();
    return *h > 0.0f ? d * (1.0f / *h) : Vec3f{};
}

// The slope (d point / d arc) of the parabola through three points spaced h0 and h1 apart, the
// unit directions between them s0 and s1: at the first (`which` 0, a curve's root), the middle
// (1) or the last (2, its tip).
Vec3f slopeFrom(const Vec3f& s0, float h0, const Vec3f& s1, float h1, int which) {
    const float w = h0 + h1;
    if (which == 1) return w > 0.0f ? (s0 * h1 + s1 * h0) * (1.0f / w) : Vec3f{};
    if (which == 0) return w > 0.0f ? s0 + (s0 - s1) * (h0 / w) : s0;
    return w > 0.0f ? s1 + (s1 - s0) * (h1 / w) : s1;
}
// Which three points (from `first`) and which of them the slope at point i of n is taken at.
void slopeSpan(std::size_t i, std::size_t n, std::size_t* first, int* which) {
    *first = i == 0 ? 0 : i + 1 == n ? n - 3 : i - 1;
    *which = i == 0 ? 0 : i + 1 == n ? 2 : 1;
}

// The segment from p0 (slope d0) to p1 (slope d1), h long, at u (0 to 1): its point, and its
// derivative in u.
Vec3f hermiteAt(const Vec3f& p0, const Vec3f& p1, const Vec3f& d0, const Vec3f& d1, float h, float u) {
    const Vec3f dd = p1 - p0, a = d0 * h, b = d1 * h;
    const float u2 = u * u;
    return p0 + dd * (u2 * (3.0f - 2.0f * u)) + a * (u * (1.0f - u) * (1.0f - u)) + b * (u2 * (u - 1.0f));
}
struct Curve {
    const Vec3f* p = nullptr;
    std::size_t n = 0;
    std::vector<Vec3f> s, d;
    std::vector<float> h;
    void make(const Vec3f* points, std::size_t count) {
        size(points, count);
        for (std::size_t j = 0; j + 1 < n; ++j) s[j] = secantOf(p[j], p[j + 1], &h[j]);
        for (std::size_t i = 0; i < n; ++i) {
            if (n == 2) {
                d[i] = s[0];
            } else if (n > 2) {
                std::size_t a = 0;
                int which = 0;
                slopeSpan(i, n, &a, &which);
                d[i] = slopeFrom(s[a], h[a], s[a + 1], h[a + 1], which);
            }
        }
    }
    // Its points, and room for the rest (make's, or makeFour's).
    void size(const Vec3f* points, std::size_t count) {
        p = points;
        n = count;
        s.resize(n > 1 ? n - 1 : 0);
        h.resize(s.size());
        d.resize(n);
    }
    // Segment j at u (0 < u < 1).
    Vec3f at(std::size_t j, float u) const { return hermiteAt(p[j], p[j + 1], d[j], d[j + 1], h[j], u); }
};

}  // namespace

// Wraps strands into curls around their current shape: a helix (the default), a planar wave or
// zigzag (kinky hair), or a coil, a tight helix a few strand widths across (coily hair). Each
// strand curls on its own, from a phase of its own; with `coherence` clump the strands of a clump
// (Clump's clumpId) curl as one around the clump's middle, with one phase, frequency and plane
// (ringlets).
class CurlOp : public Operator {
public:
    // 2: keepLength on by default (the hair keeps its length and the curl pulls its reach in), and
    // frequency counted along the hair, 0.25 by default (the curl 0.4 a unit of reach made at
    // radius 0.5); nodes saved before keep both as they were (ParamSpec::formerDefault). Its weight
    // as real hair's (by the hair below times the radius squared; version 1: by the turns below).
    // 3: coily hair's lock, switchbacks and skips (Pernin, Davison and Andrus, "Practical Methods for
    // Kinky-Coily Hair in Animation Production", SIGGRAPH Talks 2026, after Curly-Cue, Wu et al.
    // 2024): by clump, strands curl on their own near the root and lock into their clump's curl by
    // lockAt (new nodes 0.35; saved nodes 0, locked from the root as before); the hand flips along
    // the hair (switchbacks); a strand leaves its curl for a turn and rejoins (skips). look.slang
    // says how.
    int version() const override { return 3; }
    // The scalp's normal at each root seeds the frames the curls turn in.
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }
    std::string typeName() const override { return op::kCurl; }
    std::string category() const override { return "look"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"radius", 0.5, "Curl radius, scene units (mappable, per point); a coil's is coilWidths", "length"}
                .soft(0, 2)
                .when("shape", {"helix", "wave", "zigzag"}),
            ParamSpec{"frequency", 0.25, "Turns per unit of length: of the hair with keepLength, else of the strand's reach (mappable; "
                                         "coherence clump: its first core strand's)", "perLength"}
                .soft(0, 2)
                .formerDefault(2, 0.4),
            ParamSpec{"keepLength", true, "Keep each hair's length: the curl pulls the strand's reach in, as curly hair hangs shorter "
                                          "than straight hair of the same length, and a curl is no wider than its hair allows. Off: "
                                          "the curl winds around the strand where it lies, lengthening the hair"}
                .formerDefault(2, false),
            {"frequencyProfile", Ramp::constant(1.0f),
             "Frequency along the length, root to tip, a share of frequency (the tightest): curls loosening or tightening "
             "toward the tip"},
            ParamSpec{"randomness", 0.3, "Per-strand variation of radius and frequency, 0-1 (mappable)", "fraction"}.range(0, 1),
            ParamSpec{"spacingRandom", 0.0,
                      "Smooth random variation of the spacing along each strand (each clump's with coherence clump), 0-1 "
                      "(mappable): the frequency varies by up to this share every turn or two",
                      "fraction"}
                .range(0, 1).adv(),
            {"profile", Ramp{{0.0f, 0.0f}, {0.25f, 1.0f}, {1.0f, 1.0f}},
             "Radius along the length, root to tip (eased in from 0 at the root over the first quarter turn)"},
            {"shape", std::string("helix"),
             "helix: around the strand; wave: a planar sine; zigzag: sharp planar kinks (kinky hair); coil: a tight helix "
             "coilWidths strand widths across (coily hair)", "", {"helix", "wave", "zigzag", "coil"}},
            ParamSpec{"coilWidths", 3.0, "Coil: its radius in strand widths at each point (the widths the strands carry: put "
                                         "a Width node before it)"}
                .soft(0, 10)
                .when("shape", {"coil"}),
            ParamSpec{"flatness", 0.0, "Helix and coil: how flat each turn is, 0 round to 1 flat (a wave in each strand's plane): "
                                       "hair between curly and wavy, its turns ellipses",
                      "fraction"}
                .range(0, 1)
                .when("shape", {"helix", "coil"}),
            ParamSpec{"leftHanded", 0.0, "Helix and coil: the share of the strands winding the other way round, picked at random "
                                         "(each clump's with coherence clump); 0: all one way, 0.5: half each way, as real "
                                         "curly hair winds both ways",
                      "fraction"}
                .range(0, 1)
                .adv()
                .when("shape", {"helix", "coil"}),
            ParamSpec{"phase", 0.0, "Where along a turn every curl starts, in turns (0-1; mappable)", "turns"}.soft(0, 1)
                .adv(),
            ParamSpec{"phaseRandom", 1.0, "How much of a turn each strand's (or clump's) start varies at random, 0-1 (mappable)",
                      "fraction"}
                .range(0, 1)
                .adv(),
            {"coherence", std::string("strand"),
             "strand: each strand curls on its own; clump: the strands of a clump curl together around its middle, with "
             "one phase, frequency and plane (ringlets; after a Clump)", "", {"strand", "clump"}},
            ParamSpec{"lockAt", 0.35,
                      "Coherence clump: how far along the hair, a share of its length, each strand locks into its clump's curl. "
                      "Before it each strand curls on its own (its own phase, radius and frequency), as coily hair's strands "
                      "leave the scalp out of step and fall into one ringlet further out; 0: locked from the root",
                      "fraction"}
                .range(0, 1)
                .addedIn(3)
                .formerDefault(3, 0.0)
                .when("coherence", {"clump"}),
            ParamSpec{"lockBlend", 0.25, "Coherence clump: over how much of the length before lockAt each strand blends into its clump's curl",
                      "fraction"}
                .range(0, 1)
                .addedIn(3)
                .adv()
                .when("coherence", {"clump"}),
            ParamSpec{"lockAtRandom", 0.3, "Coherence clump: how much each strand's lockAt varies, a share of it, 0-1", "fraction"}
                .range(0, 1)
                .addedIn(3)
                .adv()
                .when("coherence", {"clump"}),
            ParamSpec{"switchbacks", 0.0,
                      "Helix and coil: the share of the strands (each clump's with coherence clump) whose curl changes hand along "
                      "the hair, 0-1 (mappable): it runs straight a moment and winds the other way, as coily hair does",
                      "fraction"}
                .range(0, 1)
                .addedIn(3)
                .when("shape", {"helix", "coil"}),
            ParamSpec{"switchbackAt", 0.5, "Helix and coil: where along the hair a switchback comes, a share of its length", "fraction"}
                .range(0, 1)
                .addedIn(3)
                .adv()
                .when("shape", {"helix", "coil"}),
            ParamSpec{"switchbackAtRandom", 0.3, "Helix and coil: how far each switchback's place varies, a share of the length either way",
                      "fraction"}
                .range(0, 1)
                .addedIn(3)
                .adv()
                .when("shape", {"helix", "coil"}),
            ParamSpec{"switchbackTurns", 0.75, "Helix and coil: how many turns a switchback takes to change hand (its straight run)", "turns"}
                .atLeast(0.05)
                .soft(0.1, 3)
                .addedIn(3)
                .adv()
                .when("shape", {"helix", "coil"}),
            ParamSpec{"doubleSwitchbacks", 0.3,
                      "Helix and coil: the share of switchbacks that change hand back again, one to three turns later",
                      "fraction"}
                .range(0, 1)
                .addedIn(3)
                .adv()
                .when("shape", {"helix", "coil"}),
            ParamSpec{"skips", 0.0,
                      "Helix and coil: the chance each turn that a strand leaves its curl (its clump's ringlet with coherence "
                      "clump) for a turn, bowing out, and rejoins it, 0-1 (mappable)",
                      "fraction"}
                .range(0, 1)
                .soft(0, 0.3)
                .addedIn(3)
                .when("shape", {"helix", "coil"}),
            ParamSpec{"skipOffset", 1.0, "Helix and coil: how far a skipping strand bows out, a share of its curl's radius"}
                .atLeast(0)
                .soft(0, 3)
                .addedIn(3)
                .adv()
                .when("shape", {"helix", "coil"}),
            ParamSpec{"skipTurns", 1.0, "Helix and coil: how many turns a skip leaves the curl for", "turns"}
                .atLeast(0.1)
                .soft(0.5, 3)
                .addedIn(3)
                .adv()
                .when("shape", {"helix", "coil"}),
            ParamSpec{"clumpChannel", std::string("clumpId"),
                      "Coherence clump: the channel naming each strand's clump (Clump writes clumpId)"}
                .when("coherence", {"clump"})
                .readsChannel(),
            ParamSpec{"weight", 0.0,
                      "How much each part of a curl stretches under the hair hanging below it, 0 or more; 1: as real hair "
                      "(centimetre units). Its turns spread apart where more hair hangs below them along weightDirection "
                      "(loose at the root, tight at the tip; long ringlets more than short curls, hair lying across it or "
                      "pointing up barely), by the hair below times the radius squared, so tight coils hold and loose waves "
                      "fall out; each turn keeps its length, so the radius narrows (an overstretched curl goes straight). "
                      "0: none (mappable). Nodes saved at version 1: 1 makes 10 turns hanging straight below a point double "
                      "its spacing"}
                .range(0, 10)
                .soft(0, 2),
            ParamSpec{"weightDirection", Vec3f{0.0f, -1.0f, 0.0f},
                      "The way the weight pulls (world space): curls stretch where the strands hang along it"}
                .world()
                .adv(),
            notAnimatable(ParamSpec{"tolerance", 0.5,
                                    "How far a straight segment may stray from the round curl, a share of its radius: where the "
                                    "points coming in are too few a turn for it, Curl cuts each segment evenly along the smooth "
                                    "strand first (0.5: 3 a turn, so no curl aliases into another; 0.3: 4; 0.1: 7; 0.03: 13; a "
                                    "zigzag more than 2 / tolerance, keeping its kinks' peaks). 0: only the points coming in. "
                                    "Points added take the GPU preview off this node: more Resample segments keep it",
                                    "fraction"}
                              .range(0, 1)
                              .soft(0, 0.5))
                .adv(),
            notAnimatable(ParamSpec{"maxSegments", std::int64_t{256}, "The most segments a strand may have with the points Curl adds"}
                              .range(1, 4096)
                              .soft(16, 1024))
                .adv(),
            notAnimatable({"seed", std::int64_t{0}, "Random seed"}).adv(),
        };
    }
    // A coil on strands that carry no widths of their own (every width 1, as before any Width); and
    // strands Curl added points to.
    std::string note(const EvalContext&) const override {
        std::string text;
        if (unitWidths_.load(std::memory_order_relaxed)) {
            text = "coil reads the strands' widths, and these have none set (1 everywhere): put a Width node before it";
        }
        if (const std::size_t added = added_.load(std::memory_order_relaxed)) {
            if (!text.empty()) text += "; ";
            text += "added points to " + std::to_string(added) + (added == 1 ? " strand" : " strands") +
                    " too few a turn for the tolerance (more Resample segments keep the GPU preview)";
        }
        return text;
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        Value out;
        run(ctx, inputs, nullptr, &out, nullptr);
        return out;
    }
    // Each strand curls alone: only the strands the input changed in curl again. Coherent by clump,
    // a strand's curl follows its clump's middle, which any member moves: every strand of the
    // clumps a changed strand is in (or was in) curls again, the other clumps stay. Where Curl
    // gives a changed strand another number of points than it had (its longest segment another
    // length), the last result is laid out anew around it (StrandChanges::recounted).
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        return run(ctx, inputs, &incremental, out, changed);
    }

private:
    // In full, or (with `incremental`) only the strands the input changed in, into the last
    // result's copy; false when that cannot be done. The points it adds first (pointsFor,
    // curlDensified), then each strand curled at its own points (runOwn).
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const;
    bool runOwn(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
                StrandChanges* changed) const;
    // What pointsFor reads of the params, once a run: the tolerance, the most segments a strand may
    // have and, with a tolerance, the points a turn takes and the most the curl turns per unit of
    // length.
    struct PointsPlan {
        float tolerance = 0.0f;
        std::size_t most = 1;
        int perTurn = 0;
        float turns = 0.0f;
        // With frequency, randomness or spacingRandom mapped: the most each strand's own curl turns
        // (by its values there; profileMost the frequencyProfile's most).
        std::shared_ptr<const ScalarField> frequency, randomness, spacing;
        float profileMost = 0.0f;
        float turnsAt(const StrandSet& in, std::size_t s) const;
    };
    PointsPlan pointsPlan(const ScalpMesh* scalp, const StrandSet& in) const;
    // The points strand s of `in` is curled at: its own, or with the tolerance, each segment cut
    // into as many as its longest needs at the most the curl turns (at most maxSegments).
    static std::size_t pointsFor(const PointsPlan& plan, const StrandSet& in, std::size_t s);

    mutable std::atomic<bool> unitWidths_{false};
    mutable std::atomic<std::size_t> added_{0};  // strands the last evaluation added points to
};

// Whether `field` reads a strand by what it carries alone (its root, ID, channels and points), so
// alike on a set of some strands (curlDensified's): a number, or a texture, color set, attribute
// or guide map, its own or a Map node's. Not an expression (`index`, `longest`: of the whole set).
bool readsStrandAlone(const ScalarField& field) {
    const ScalarField* own = &field;
    if (const FieldPtr& plugged = field.plugged()) {
        own = plugged->scalarField();
        if (!own || own->plugged()) return false;
    }
    const MapRef* map = own->map();
    return !map || map->source != MapRef::Source::Expression;
}

// The strands `which` of `in` (all: null), each at `counts[k]` points: its segments each cut into
// as many (counts[k] - 1 over its own segments) on the strand taken as a smooth curve (Curve), its
// own points kept; widths and point channels taken linearly along each segment there.
StrandsPtr curlDensified(const StrandSet& in, const std::vector<std::size_t>& counts, const std::vector<std::uint32_t>* which) {
    const std::size_t made = counts.size();
    auto out = std::make_shared<StrandSet>();
    out->resize(counts, StrandSet::kLeavePositions);
    auto source = [&](std::size_t k) { return which ? static_cast<std::size_t>((*which)[k]) : k; };
    std::vector<StrandId>& ids = out->mutableIds();
    std::vector<StrandRoot>& roots = out->mutableRoots();
    for (std::size_t k = 0; k < made; ++k) {
        ids[k] = in.ids()[source(k)];
        roots[k] = in.roots()[source(k)];
    }
    std::vector<std::vector<float>*> outPoint;
    std::vector<const std::vector<float>*> inPoint;
    for (const std::string& name : in.pointChannelNames()) {
        outPoint.push_back(&out->addPointChannel(name, in.pointChannelDefault(name)));
        inPoint.push_back(in.pointChannel(name));
    }
    for (const std::string& name : in.strandChannelNames()) {
        std::vector<float>& to = out->addStrandChannel(name, in.strandChannelDefault(name));
        const std::vector<float>& from = *in.strandChannel(name);
        for (std::size_t k = 0; k < made; ++k) to[k] = from[source(k)];
    }
    const bool hasWidths = in.widths().size() == in.pointCount();
    std::vector<float>& outWidths = out->mutableWidths();
    parallelFor(0, made, [&](std::size_t k) {
        const std::size_t s = source(k), n = in.strandPointCount(s), m = counts[k];
        const std::size_t begin = in.strandBegin(s), to = out->strandBegin(k);
        const Vec3f* pts = in.strandPoints(s);
        Vec3f* dst = out->strandPoints(k);
        const std::size_t q = m == n || n < 2 ? 1 : (m - 1) / (n - 1);
        auto values = [&](const float* from, float* into) {
            if (q == 1) {
                std::copy_n(from, n, into);
                return;
            }
            for (std::size_t j = 0; j + 1 < n; ++j) {
                for (std::size_t r = 0; r < q; ++r) {
                    const float u = static_cast<float>(r) / static_cast<float>(q);
                    into[j * q + r] = r == 0 ? from[j] : from[j] + (from[j + 1] - from[j]) * u;
                }
            }
            into[m - 1] = from[n - 1];
        };
        if (q == 1) {
            std::copy_n(pts, n, dst);
        } else {
            thread_local Curve curve;
            curve.make(pts, n);
            for (std::size_t j = 0; j + 1 < n; ++j) {
                for (std::size_t r = 0; r < q; ++r) dst[j * q + r] = r == 0 ? pts[j] : curve.at(j, static_cast<float>(r) / static_cast<float>(q));
            }
            dst[m - 1] = pts[n - 1];
        }
        if (hasWidths) values(in.widths().data() + begin, outWidths.data() + to);
        for (std::size_t c = 0; c < outPoint.size(); ++c) values(inPoint[c]->data() + begin, outPoint[c]->data() + to);
    }, 16);
    out->setInstances(in.instances());
    for (const auto& layer : in.cardLayers()) out->addCardLayer(layer);
    for (const auto& layer : in.featherLayers()) out->addFeatherLayer(layer);
    return out;
}

// The params Curl reads per strand besides its radius (look.slang curlNumbersAt).
constexpr const char* kCurlMapped[] = {"frequency", "randomness", "phase", "phaseRandom", "spacingRandom", "weight", "switchbacks", "skips"};

float CurlOp::PointsPlan::turnsAt(const StrandSet& in, std::size_t s) const {
    if (!frequency) return turns;
    const float randomnessAt = std::clamp(randomness->at(in, s), 0.0f, 1.0f), spacingAt = std::clamp(spacing->at(in, s), 0.0f, 1.0f);
    return std::fabs(frequency->at(in, s)) * (1.0f + 0.5f * randomnessAt) * profileMost * (1.0f + spacingAt);
}

CurlOp::PointsPlan CurlOp::pointsPlan(const ScalpMesh* scalp, const StrandSet& in) const {
    PointsPlan plan;
    const float tolerance = std::clamp(static_cast<float>(params().getDouble("tolerance")), 0.0f, 1.0f);
    plan.tolerance = tolerance;
    plan.most = static_cast<std::size_t>(std::max<std::int64_t>(1, params().getInt("maxSegments")));
    if (!(tolerance > 0.0f)) return plan;  // (no strand takes points: pointsFor reads no more)
    // A chord strays r (1 - cos(pi / m)) from a turn of m points: within tolerance r at
    // m = pi / acos(1 - tolerance) a turn. A zigzag's kinks: the point nearest one at most half a
    // spacing off loses about 2 / m of its peak, so more than 2 / tolerance a turn.
    int perTurn = std::max(3, static_cast<int>(std::ceil(kPi / pm::acos(1.0f - tolerance) - 1e-4f)));
    if (params().getString("shape") == "zigzag") perTurn = std::max(perTurn, static_cast<int>(std::ceil(2.0f / tolerance)) + 1);
    // The most the curl turns per unit of length: its frequency at its randomness's most, times the
    // profile's most and the spacing noise's.
    float profileMost = 0.0f;
    for (const auto& key : params().getRamp("frequencyProfile").keys) profileMost = std::max(profileMost, key.second);
    const float randomness = static_cast<float>(params().getDouble("randomness"));
    const float spacing = std::clamp(static_cast<float>(params().getDouble("spacingRandom")), 0.0f, 1.0f);
    const float turns = std::fabs(static_cast<float>(params().getDouble("frequency"))) * (1.0f + 0.5f * std::fabs(randomness)) * profileMost *
                        (1.0f + spacing);
    plan.perTurn = perTurn;
    plan.turns = turns;
    if (gpu::mappedParam(params(), "frequency") || gpu::mappedParam(params(), "randomness") || gpu::mappedParam(params(), "spacingRandom")) {
        auto field = [&](const char* name) {
            auto made = std::make_shared<const ScalarField>(params(), name, scalp);
            made->validate(in);
            return made;
        };
        plan.frequency = field("frequency");
        plan.randomness = field("randomness");
        plan.spacing = field("spacingRandom");
        plan.profileMost = profileMost;
    }
    return plan;
}

std::size_t CurlOp::pointsFor(const PointsPlan& plan, const StrandSet& in, std::size_t s) {
    const Vec3f* p = in.strandPoints(s);
    const std::size_t n = in.strandPointCount(s);
    if (!(plan.tolerance > 0.0f) || n < 2 || plan.most <= n - 1) return n;
    float longest = 0.0f;
    for (std::size_t j = 1; j < n; ++j) longest = std::max(longest, (p[j] - p[j - 1]).length());
    const float wanted = std::ceil(longest * plan.turnsAt(in, s) * static_cast<float>(plan.perTurn) - 1e-3f);
    if (!(wanted > 1.0f)) return n;
    const std::size_t q = std::min(static_cast<std::size_t>(std::min(wanted, 1e6f)), plan.most / (n - 1));
    return q <= 1 ? n : n + (n - 1) * (q - 1);
}

bool CurlOp::run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
                 StrandChanges* changed) const {
    const StrandsPtr in = requireStrands(inputs, 0, op::kCurl);
    // A radius of 0 (a number: a field plugged in multiplies it) curls nothing: the strands go on as
    // they came (a feather design's frizz and unzip, off). A coil's size is its coilWidths; a
    // weight still pulls.
    auto zeroNumber = [&](const char* name) {
        if (!params().has(name)) return false;
        const ParamValue v = params().get(name);
        return std::holds_alternative<double>(v) && std::get<double>(v) == 0.0;
    };
    if (zeroNumber("radius") && params().getString("shape") != "coil" && (!params().has("weight") || zeroNumber("weight"))) {
        if (incremental) return false;  // (in full: as cheap)
        *result = Value(in);
        unitWidths_.store(false, std::memory_order_relaxed);
        added_.store(0, std::memory_order_relaxed);
        return true;
    }
    const std::size_t strands = in->strandCount();
    auto withStrands = [&](StrandsPtr given) {
        std::vector<Value> again = inputs;
        again[0] = Value(std::move(given));
        return again;
    };
    if (incremental) {
        const StrandChanges* changes = someStrandsChangedOrRecounted(*incremental, 0);
        const StrandsPtr last = changes ? valueAs<StrandsPtr>(incremental->previous) : nullptr;
        if (!last || last->strandCount() != strands || last->positions().size() != last->offsets().back()) return false;
        const bool byClump = params().getString("coherence") == "clump";
        // The strands to curl again: those the input changed in; by clump, every strand of a clump
        // one of them is in now or was in before (the last result carries the input's channels).
        ProfilePhases phase("curl.changed");
        std::vector<std::uint32_t> clumped;
        if (byClump && !changes->strands.empty()) {
            const std::string channel = params().getString("clumpChannel");
            const std::vector<float>* now = in->strandChannel(channel);
            const std::vector<float>* before = last->strandChannel(channel);
            if (!now || !before) return false;
            // The clumps touched (their keys, sorted), then their strands, found in parallel blocks.
            std::vector<long long> touched;
            std::vector<char> listed(strands, 0);
            for (const std::uint32_t s : changes->strands) {
                listed[s] = 1;
                for (const float key : {(*now)[s], (*before)[s]}) {
                    if (std::llround(key) >= 0) touched.push_back(std::llround(key));
                }
            }
            std::sort(touched.begin(), touched.end());
            touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
            constexpr std::size_t kBlock = 4096;
            std::vector<std::vector<std::uint32_t>> found((strands + kBlock - 1) / kBlock);
            parallelFor(0, found.size(), [&](std::size_t b) {
                for (std::size_t s = b * kBlock, end = std::min(strands, s + kBlock); s < end; ++s) {
                    if (listed[s] || std::binary_search(touched.begin(), touched.end(), std::llround((*now)[s]))) {
                        found[b].push_back(static_cast<std::uint32_t>(s));
                    }
                }
            }, 1);
            for (const auto& list : found) clumped.insert(clumped.end(), list.begin(), list.end());
        }
        const std::vector<std::uint32_t>& again = byClump ? clumped : changes->strands;
        std::atomic<bool> other{false};
        std::vector<std::size_t> counts(again.size());
        const PointsPlan plan = pointsPlan(scalpOf(ctx), *in);
        parallelFor(0, counts.size(), [&](std::size_t k) {
            const std::size_t s = again[k];
            counts[k] = pointsFor(plan, *in, s);
            if (counts[k] != last->strandPointCount(s)) other = true;  // (another layout: the last result's laid out anew)
        }, 256);
        const bool recount = other;
        phase.stop();
        if (!byClump && !recount && !changes->recounted && last->pointCount() == in->pointCount()) {
            return runOwn(ctx, inputs, incremental, result, changed);  // (none added)
        }
        // With the points it added, or by clump: those strands made apart (as in full), written
        // over the last result's, while each strand's curl reads it alone (or its clump: alone,
        // its radius read alike on a set of some strands).
        if (!readsStrandAlone(ScalarField(params(), "radius", scalpOf(ctx)))) return false;
        for (const char* name : kCurlMapped) {
            if (!readsStrandAlone(ScalarField(params(), name, scalpOf(ctx)))) return false;
        }
        if (again.empty()) {  // the same strands in: the same result
            *result = last;
            *changed = StrandChanges::listed({});
            return true;
        }
        Value curled;
        phase.next("curl.addPoints");
        const StrandsPtr densified = curlDensified(*in, counts, &again);
        phase.stop();
        if (!runOwn(ctx, withStrands(densified), nullptr, &curled, nullptr)) return false;
        phase.next("curl.lastArrays");
        const StrandsPtr made = valueAs<StrandsPtr>(curled);
        if (!made || made->strandCount() != again.size() || made->pointChannelNames() != last->pointChannelNames()) return false;
        if (!changes->recounted) {
            // (The note's count: the strands it adds points to now, against those it added them to.)
            std::size_t now = 0, before = 0;
            for (std::size_t k = 0; k < again.size(); ++k) {
                now += counts[k] != in->strandPointCount(again[k]) ? 1 : 0;
                before += last->strandPointCount(again[k]) != in->strandPointCount(again[k]) ? 1 : 0;
            }
            const std::size_t added = added_.load(std::memory_order_relaxed);
            added_.store(added + now >= before ? added + now - before : 0, std::memory_order_relaxed);
        }
        std::shared_ptr<StrandSet> out;
        if (recount) {
            // Laid out anew: each strand left alone copied to its new place.
            std::vector<std::size_t> points(strands);
            for (std::size_t s = 0; s < strands; ++s) points[s] = last->strandPointCount(s);
            for (std::size_t k = 0; k < again.size(); ++k) points[again[k]] = counts[k];
            if (last->widths().size() != last->pointCount()) return false;
            out = std::make_shared<StrandSet>(*last);
            out->relayout(points);
            relayUnlisted(out->overwritePositions().data(), *out, last->positions().data(), *last, again);
            relayUnlisted(out->overwriteWidths().data(), *out, last->widths().data(), *last, again);
            for (const std::string& name : last->pointChannelNames()) {
                relayUnlisted(out->mutablePointChannel(name)->data(), *out, last->pointChannel(name)->data(), *last, again);
            }
        } else {
            out = copyOfLast(last, *incremental);
        }
        writeStrands(*out, *made, again);
        *result = StrandsPtr(out);
        *changed = recount ? StrandChanges::recountedIn(again) : StrandChanges::listed(again);
        return true;
    }
    ProfilePhases phase("curl.countPoints");
    std::vector<std::size_t> counts(strands);
    std::atomic<std::size_t> added{0};
    const PointsPlan plan = pointsPlan(scalpOf(ctx), *in);
    parallelFor(0, strands, [&](std::size_t s) {
        counts[s] = pointsFor(plan, *in, s);
        if (counts[s] != in->strandPointCount(s)) added.fetch_add(1, std::memory_order_relaxed);
    }, 256);
    if (added == 0) {
        phase.stop();
        added_.store(0, std::memory_order_relaxed);
        return runOwn(ctx, inputs, nullptr, result, nullptr);
    }
    phase.next("curl.addPoints");
    const StrandsPtr densified = curlDensified(*in, counts, nullptr);
    phase.stop();
    if (!runOwn(ctx, withStrands(densified), nullptr, result, nullptr)) return false;
    added_.store(added, std::memory_order_relaxed);
    return true;
}

bool CurlOp::runOwn(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
                    StrandChanges* changed) const {
    const StrandsPtr in = requireStrands(inputs, 0, op::kCurl);
    ProfilePhases phase("curl.setup");
    const ScalpMesh* scalp = scalpOf(ctx);
    const ScalarField radiusField(params(), "radius", scalp);
    radiusField.validate(*in);
    const bool byClump = params().getString("coherence") == "clump";
    if (params().getString("shape") == "coil") {
        const std::vector<float>& w = in->widths();
        unitWidths_.store(!w.empty() && std::all_of(w.begin(), w.end(), [](float v) { return v == 1.0f; }), std::memory_order_relaxed);
    } else {
        unitWidths_.store(false, std::memory_order_relaxed);
    }

    const StrandChanges* changes = nullptr;
    StrandsPtr last;  // the last result, to make again only the strands the input changed in
    if (incremental) {
        changes = someStrandsChanged(*incremental, 0);
        // (Laid out as its input, or with the points Curl added to some strands.)
        last = changes ? valueAs<StrandsPtr>(incremental->previous) : nullptr;
        if (!last || last->strandCount() != in->strandCount() || last->pointCount() < in->pointCount() || byClump ||
            !radiusField.strandLocal()) {
            return false;
        }
        for (const char* name : kCurlMapped) {
            if (!paramsStrandLocal(params(), {name}, scalp, *in)) return false;
        }
        if (changes->none()) {  // the same strands in: the same result
            *result = last;
            *changed = *changes;
            return true;
        }
    }
    // look.slang's CurlCS, the GPU preview's own (look_cpu.h): in full (coherent by clump: the
    // clumps' middles made first, CurlAxesCS), or the strands the input changed in, into the last
    // result's copy (laid out as the input).
    gpu::StageParamReader reader(params(), "");
    reader.nodeVersion = nodeVersion();  // (version 2: its weight as real hair's)
    if (!last) {
        gpu::StageInputs inputs;
        phase.next("curl.clumpInputs");
        if (byClump) {
            const std::string channel = params().getString("clumpChannel");
            inputs.curl = gpu::curlInputs(*in, scalp, channel, static_cast<std::uint64_t>(params().getInt("seed")));
            if (!inputs.curl) throw GraphError("Curl: coherence clump needs a Clump before it (no '" + channel + "' channel to find the clumps)");
        }
        phase.next("curl.run");
        *result = gpu::runStage(gpu::StageKind::Curl, reader, in, scalp, std::move(inputs));
        return true;
    }
    auto out = std::make_shared<StrandSet>(*in);
    positionsOfLast(*out, last, *incremental);  // the strands left alone, as they were made
    gpu::runStageOnStrands(gpu::StageKind::Curl, reader, in, changes->strands, scalp, *out);
    *result = StrandsPtr(out);
    *changed = *changes;
    return true;
}

void registerCurlOperator(OperatorRegistry& registry) {
    registry.registerType(op::kCurl,
                          {"look", "Helical curls around each strand.", "coil wave helix kinky afro"},
                          [] { return std::make_unique<CurlOp>(); });
}

}  // namespace groomlab
