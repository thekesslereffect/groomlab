// SPDX-License-Identifier: Apache-2.0
// Per-strand shaping operators: Length, Width, Resample, Output.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "groomlab/curve.h"
#include "groomlab/feathers.h"
#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/look/look_cpu.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/portable_math.h"
#include "groomlab/profile.h"
#include "groomlab/random.h"
#include "incremental.h"
#include "internal.h"

namespace groomlab {

namespace {

// How much of the curvature placement is curvature (the rest is arc length,
// so straight runs between bends still get points).
constexpr float kBendShare = 0.6f;

// Each strand's turning: the angle (radians) at every point between the
// segments on either side of it (0 at the ends).
void turning(const Vec3f* p, std::size_t n, std::vector<float>& angle) {
    angle.assign(n, 0.0f);
    for (std::size_t k = 1; k + 1 < n; ++k) {
        const Vec3f a = p[k] - p[k - 1], b = p[k + 1] - p[k];
        const float la = a.length(), lb = b.length();
        if (la > 0.0f && lb > 0.0f) angle[k] = pm::acos(std::clamp(a.dot(b) / (la * lb), -1.0f, 1.0f));
    }
}

// Each strand's segments for Resample's curvature mode: about one per `perSegment` radians it
// turns, `least` to `most`.
std::size_t curvaturePoints(const Vec3f* p, std::size_t n, float perSegment, int least, int most) {
    thread_local std::vector<float> angle;  // scratch, reused across strands
    turning(p, n, angle);
    float need = 0.0f;
    for (const float a : angle) need += a;
    const float wanted = std::ceil(need / perSegment);
    return static_cast<std::size_t>(std::clamp(static_cast<int>(std::min(wanted, 1e6f)), least, most)) + 1;
}

}  // namespace

// Strand s of `in` resampled into `out`'s points for it (as many as `out` has), widths
// (`widths`: `in` has them) and point channels (`inPoint`, `outPoint`) following. Points are
// spaced evenly by arc length, or with `byCurvature` closer together where the strand bends (by a
// measure mixing arc length and turning angle, kBendShare of it turning).
void resampleStrand(const StrandSet& source, StrandSet& out, std::size_t s, bool byCurvature, bool widths,
                    const std::vector<const std::vector<float>*>& inPoint, const std::vector<std::vector<float>*>& outPoint,
                    std::vector<float>& outWidths, bool smooth) {
    const StrandSet* in = &source;
    {
        const std::size_t n = in->strandPointCount(s), m = out.strandPointCount(s);
        const Vec3f* src = in->strandPoints(s);
        Vec3f* dst = out.strandPoints(s);
        if (n < 2 || m < 2) {
            std::fill(dst, dst + m, n > 0 ? src[0] : Vec3f{});
            return;
        }
        // Evenly, a strand at its count already stays as it is, as every strand does when all are
        // (ResampleOp hands the input on): one strand's count elsewhere never re-spaces it.
        if (!byCurvature && n == m) {
            std::copy(src, src + n, dst);
            auto copy = [&](const float* values, float* to) { std::copy(values, values + n, to); };
            if (widths) copy(in->widths().data() + in->strandBegin(s), outWidths.data() + out.strandBegin(s));
            for (std::size_t c = 0; c < outPoint.size(); ++c) {
                copy(inPoint[c]->data() + in->strandBegin(s), outPoint[c]->data() + out.strandBegin(s));
            }
            return;
        }
        // The measure along the strand at each point, 0 at the root to 1 at the tip.
        thread_local std::vector<float> along, angle, bend;
        thread_local std::vector<std::size_t> seg;
        thread_local std::vector<float> at;
        along.resize(n);
        arcParams(src, n, along.data());
        if (byCurvature) {
            turning(src, n, angle);
            bend.assign(n, 0.0f);  // half of each point's turn on the segment either side
            for (std::size_t k = 1; k < n; ++k) bend[k] = bend[k - 1] + 0.5f * (angle[k - 1] + angle[k]);
            if (bend.back() > 1e-4f) {
                for (std::size_t k = 0; k < n; ++k) {
                    along[k] = (1.0f - kBendShare) * along[k] + kBendShare * bend[k] / bend.back();
                }
            }
        }
        // Where each new point falls: a segment of the old strand and how far along it.
        seg.resize(m);
        at.resize(m);
        std::size_t k = 0;
        for (std::size_t j = 0; j < m; ++j) {
            const float want = static_cast<float>(j) / static_cast<float>(m - 1);
            while (k + 2 < n && along[k + 1] < want) ++k;
            const float span = along[k + 1] - along[k];
            seg[j] = k;
            at[j] = span > 0.0f ? std::clamp((want - along[k]) / span, 0.0f, 1.0f) : 0.0f;
        }
        if (smooth && n >= 3) {
            // On the smooth curve through the strand's points, each span cut finely enough for the
            // new points (the span and the share of it each falls at, as on the straight spans).
            thread_local std::vector<Vec3f> curve;
            const int per = static_cast<int>(std::clamp<std::size_t>((2 * m + n - 2) / (n - 1), 2, 32));
            curve = smoothPolyline(src, n, per);
            for (std::size_t j = 0; j < m; ++j) {
                const float x = (static_cast<float>(seg[j]) + at[j]) * static_cast<float>(per);
                const std::size_t i = std::min(static_cast<std::size_t>(x), curve.size() - 2);
                const float f = x - static_cast<float>(i);
                dst[j] = curve[i] + (curve[i + 1] - curve[i]) * f;
            }
            dst[0] = src[0];  // (its root exactly where it was)
        } else {
            for (std::size_t j = 0; j < m; ++j) dst[j] = src[seg[j]] + (src[seg[j] + 1] - src[seg[j]]) * at[j];
        }
        auto sample = [&](const float* values, float* to) {
            for (std::size_t j = 0; j < m; ++j) to[j] = values[seg[j]] * (1.0f - at[j]) + values[seg[j] + 1] * at[j];
        };
        if (widths) sample(in->widths().data() + in->strandBegin(s), outWidths.data() + out.strandBegin(s));
        for (std::size_t c = 0; c < outPoint.size(); ++c) {
            sample(inPoint[c]->data() + in->strandBegin(s), outPoint[c]->data() + out.strandBegin(s));
        }
    }
}

// Every strand resampled to points[s] points, widths and per-point channels following; IDs, roots
// and per-strand channels stay (resampleStrand).
StrandsPtr resampleStrands(const StrandSet& source, const std::vector<std::size_t>& points, bool byCurvature, bool smooth,
                           const std::vector<char>* curvedEach) {
    const StrandSet* in = &source;
    const std::size_t count = in->strandCount();
    // The new layout, then every strand resampled into it in parallel.
    auto out = std::make_shared<StrandSet>();
    // The layout; IDs and roots copied below, every point written by resampleStrand in parallel
    // (so the positions come as they are; the widths not: a strand of one point keeps the default).
    out->resize(points, StrandSet::kLeavePositions);
    out->mutableIds() = in->ids();
    out->mutableRoots() = in->roots();
    const std::vector<std::string> pointChannels = in->pointChannelNames();
    std::vector<std::vector<float>*> outPoint;
    std::vector<const std::vector<float>*> inPoint;  // looked up once, not per strand
    // Each channel keeps its default (Clump's -1 "no clump", say), so a later Merge fills with it.
    for (const std::string& name : pointChannels) {
        outPoint.push_back(&out->addPointChannel(name, in->pointChannelDefault(name)));
        inPoint.push_back(in->pointChannel(name));
    }
    for (const std::string& name : in->strandChannelNames()) {
        out->addStrandChannel(name, in->strandChannelDefault(name)) = *in->strandChannel(name);
    }
    const bool widths = in->widths().size() == in->pointCount();
    std::vector<float>& outWidths = out->mutableWidths();
    parallelFor(0, count, [&](std::size_t s) {
        const bool curved = curvedEach && s < curvedEach->size() ? (*curvedEach)[s] != 0 : byCurvature;
        resampleStrand(*in, *out, s, curved, widths, inPoint, outPoint, outWidths, smooth);
    });
    out->setInstances(in->instances());
    for (const auto& layer : in->cardLayers()) out->addCardLayer(layer);
    for (const auto& layer : in->featherLayers()) out->addFeatherLayer(layer);
    return StrandsPtr(out);
}

namespace {

// Sets strands' lengths: each keeps `keep` of its length from the root (mappable; above 1, version
// 2: extended straight on from its tip), or (`mode` set) is made `length` long (mappable, scene
// units). A `fraction` of the strands (mappable; picked by ID, so raising it only adds strands) are
// trimmed at random, each losing a share of its length drawn up to `randomness` (its own draw:
// raising it scales the trim smoothly). None is trimmed below `minLength` (one already shorter
// stays as it is); then a `newGrowth` share of the strands, new hair growing in, are at most a
// length drawn up to `newGrowthLength` (a tenth of it at the least): the halo of short hair on a head.
class LengthOp : public Operator {
public:
    std::string typeName() const override { return op::kLength; }
    std::string category() const override { return "shape"; }
    // 2: the widths and point channels cut with the strand (withChannelsCut), not squeezed onto it;
    // `keep` above 1 extends the strand (version 1: at most its length).
    int version() const override { return 2; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            {"mode", std::string("keep"), "keep: each strand keeps `keep` of its length; set: each strand made `length` long", "",
             {"keep", "set"}},
            ParamSpec{"keep", 1.0, "Share of each strand's length kept from the root (mappable); above 1 the strand is "
                                   "extended straight on from its tip", "fraction"}
                .atLeast(0)
                .soft(0, 1)
                .when("mode", {"keep"}),
            ParamSpec{"length", 10.0, "With set: each strand's length, scene units (mappable: paint where hair is long); "
                                      "longer than a strand is, it is extended straight on from its tip", "length"}
                .atLeast(0)
                .soft(0, 50)
                .when("mode", {"set"}),
            ParamSpec{"minLength", 0.0, "No strand is trimmed shorter than this, scene units (one already shorter stays as "
                                        "it is); 0: no minimum", "length"}
                .atLeast(0)
                .soft(0, 20)
                .adv(),
            ParamSpec{"newGrowth", 0.0, "Share of the strands that are new hair growing in, 0-1: each at most a length drawn "
                                        "up to newGrowthLength (on a head about a tenth of the hair, under about 6 cm: the "
                                        "short halo above the hair and its thinning ends)", "fraction"}
                .range(0, 1)
                .adv(),
            ParamSpec{"newGrowthLength", 6.0, "The longest new hair, scene units (newGrowth's)", "length"}
                .atLeast(0)
                .soft(0, 20)
                .adv(),
            ParamSpec{"fraction", 1.0, "Share of the strands trimmed at random, 0-1 (mappable)", "fraction"}.soft(0, 1),
            ParamSpec{"randomness", 0.0, "The most share of its kept length a strand trimmed at random loses, 0-1 (mappable): "
                                         "each loses up to this (0: no random trim)", "fraction"}
                .range(0, 1),
            notAnimatable({"seed", std::int64_t{0}, "Random seed"}).adv(),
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

private:
    // In full, or (with `incremental`) only the strands the input changed in, into the last
    // result's copy; false when that cannot be done.
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        const StrandsPtr in = requireStrands(inputs, op::kLength);
        const ScalarField lengthField(params(), "keep", scalpOf(ctx));
        // Keeping all of every strand (keep 1, no random trim, no new growth): the strands go on as
        // they came (a feather design's shaft length, left as drawn).
        auto plainly = [&](const ScalarField& f, float value) { return !f.plugged() && f.isConstant() && f.maximum() == value; };
        if (params().getString("mode") == "keep" && plainly(lengthField, 1.0f) &&
            plainly(ScalarField(params(), "randomness", scalpOf(ctx)), 0.0f) && params().getDouble("newGrowth") == 0.0) {
            if (incremental) return false;  // (in full: as cheap)
            *result = Value(in);
            return true;
        }
        lengthField.validate(*in);
        const ScalarField fractionField(params(), "fraction", scalpOf(ctx));
        fractionField.validate(*in);
        const ScalarField setField(params(), "length", scalpOf(ctx));
        setField.validate(*in);
        // look.slang's LengthCS, the GPU preview's own (look_cpu.h): in full, or the strands the input
        // changed in, into the last result's copy.
        const bool local = lengthField.strandLocal() && fractionField.strandLocal() && setField.strandLocal() &&
                           paramsStrandLocal(params(), {"randomness"}, scalpOf(ctx), *in);
        EngineStage engine{gpu::StageKind::Length, params(), scalpOf(ctx)};
        engine.nodeVersion = nodeVersion();  // (version 1: at most its length)
        if (!rerunChanged(in, local, incremental, result, changed, engine)) return false;
        if (nodeVersion() >= 2) *result = withChannelsCut(in, valueAs<StrandsPtr>(*result));
        return true;
    }

    // Version 2: the widths and point channels cut with the strand. Each point of `made` lies on
    // its strand as it came (LengthCS walks the strand's polyline), at or past the one before: found
    // there, walking on from the segment the one before was on, it takes the widths and channels
    // of the strand as they came at that spot. So a taper or a painted channel is cut where the
    // strand is (version 1 left each point its own: squeezed onto the shorter strand).
    static StrandsPtr withChannelsCut(const StrandsPtr& in, const StrandsPtr& made) {
        const bool widths = in->widthsSet() && in->widths().size() == in->pointCount();
        const std::vector<std::string> names = in->pointChannelNames();
        if (!widths && names.empty()) return made;
        auto out = std::make_shared<StrandSet>(*made);  // (its arrays shared until written)
        std::vector<float>* outWidths = widths ? &out->mutableWidths() : nullptr;
        std::vector<std::pair<const std::vector<float>*, std::vector<float>*>> channels;
        for (const std::string& name : names) {
            const std::vector<float>* from = in->pointChannel(name);
            std::vector<float>* to = out->mutablePointChannel(name);
            if (from && to && from->size() == in->pointCount() && to->size() == from->size()) channels.push_back({from, to});
        }
        parallelFor(0, in->strandCount(), [&](std::size_t s) {
            const std::size_t n = in->strandPointCount(s), begin = in->offsets()[s];
            if (n < 2 || out->strandPointCount(s) != n) return;
            const Vec3f* a = in->strandPoints(s);
            const Vec3f* b = out->strandPoints(s);
            std::size_t seg = 0;
            for (std::size_t i = 0; i < n; ++i) {
                // The spot on the polyline as it came: the first segment from `seg` on that holds
                // the point (to a rounding of its coordinates), else the nearest.
                std::size_t best = seg;
                float bestT = 0.0f, bestD = std::numeric_limits<float>::max();
                for (std::size_t j = seg; j + 1 < n; ++j) {
                    const Vec3f d = a[j + 1] - a[j];
                    const float ll = d.dot(d);
                    const float t = ll > 0.0f ? std::clamp((b[i] - a[j]).dot(d) / ll, 0.0f, 1.0f) : 0.0f;
                    const float dist = (a[j] + d * t - b[i]).length();
                    if (dist < bestD) best = j, bestT = t, bestD = dist;
                    const float scale = 1.0f + std::max({std::abs(a[j].x), std::abs(a[j].y), std::abs(a[j].z)});
                    if (dist <= 1e-5f * scale) break;
                }
                seg = best;
                const std::size_t k = begin + best;
                auto at = [&](const std::vector<float>& v) { return v[k] + (v[k + 1] - v[k]) * bestT; };
                if (outWidths) (*outWidths)[begin + i] = at(in->widths());
                for (const auto& [from, to] : channels) (*to)[begin + i] = at(*from);
            }
        }, 256);
        return out;
    }
};

// Sets widths (diameters, scene units): `width` times `profile` along the
// length (t by arc length, root 0 to tip 1). `width` is mappable per strand
// or per point (an expression of t, a point channel), so a painted per-point
// layer or an expression can shape the width along each strand directly. With
// `randomness` each strand's width varies by up to that share either way (a
// draw from its ID and `seed`), as real hair's does.
class WidthOp : public Operator {
public:
    std::string typeName() const override { return op::kWidth; }
    std::string category() const override { return "shape"; }
    // 2: as real hair, a shaft of one width tapering over its last `tipTaper` (a length, half a
    // centimetre) unless it was `cut` blunt, varying a fifth from hair to hair (version 1's defaults:
    // thinning to 0.3 over the whole strand, no variation: mid-lengths rendered a third too thin).
    int version() const override { return 2; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Strands}}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"width", 0.007, "Width, scene units (mappable, per point: e.g. an expression of t or a point channel)",
                      "width"}
                .soft(0, 0.05),
            ParamSpec{"profile", Ramp::constant(1.0f), "Width along the length, root to tip, times width"}.formerDefault(
                2, Ramp::linear(1.0f, 0.3f)),
            ParamSpec{"randomness", 0.2, "Per-strand variation of the width, 0-1 (mappable): up to that share thinner or thicker",
                      "fraction"}
                .range(0, 1)
                .formerDefault(2, 0.0),
            ParamSpec{"tipTaper", 0.5, "How long each hair's tip tapers to a point, scene units (an uncut hair's: about half "
                                       "a centimetre); 0: no taper", "length"}
                .atLeast(0)
                .soft(0, 3)
                .formerDefault(2, 0.0),
            ParamSpec{"cut", 0.0, "Share of the hairs cut blunt, 0-1: their tips keep the shaft's width (scalp hair is "
                                  "mostly cut; fur and uncut hair taper)", "fraction"}
                .range(0, 1),
            notAnimatable({"seed", std::int64_t{0}, "Random seed"}).adv(),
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

private:
    // In full, or (with `incremental`) only the strands the input changed in, into the last
    // result's copy; false when that cannot be done.
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        const StrandsPtr in = requireStrands(inputs, op::kWidth);
        const ScalarField widthField(params(), "width", scalpOf(ctx));
        widthField.validate(*in);

        const StrandChanges* changes = nullptr;
        StrandsPtr last;  // the last result, to make again only the strands the input changed in
        if (incremental) {
            // (Some strands recounted before it: the last result's widths laid out as the input is now.)
            changes = someStrandsChangedOrRecounted(*incremental, 0);
            last = changes ? previousStrandsFor(*incremental, *in, *changes) : nullptr;
            if (!last || !widthField.strandLocal() || !paramsStrandLocal(params(), {"randomness"}, scalpOf(ctx), *in)) return false;
            if (changes->none()) {  // the same strands in: the same result
                *result = last;
                *changed = *changes;
                return true;
            }
        }
        auto out = std::make_shared<StrandSet>(*in);
        // Feathers' shafts with a rachis (Propagate's shaftWidth: kRachisChannel) are as wide as
        // it: they keep their widths (a barb width set after the feathers is the barbs').
        const std::vector<float>* isShaft = in->strandChannel(kRachisChannel);
        const bool inWidths = in->widths().size() == in->pointCount();
        // The shafts' widths as they came (after the engine's WidthCS, which widens every strand).
        auto keepShaft = [&](std::size_t s) {
            if (!isShaft || !((*isShaft)[s] >= 0.5f)) return;
            const std::size_t begin = in->strandBegin(s), n = in->strandPointCount(s);
            std::vector<float>& w = out->mutableWidths();
            for (std::size_t k = 0; k < n; ++k) w[begin + k] = inWidths ? in->widths()[begin + k] : 1.0f;
        };
        // look.slang's WidthCS, the GPU preview's own (look_cpu.h): in full, or the strands the input
        // changed in (the rest keep the last result's widths).
        if (!last) {
            gpu::runStageInto(gpu::StageKind::Width, params(), in, scalpOf(ctx), *out);
            if (isShaft) parallelFor(0, out->strandCount(), keepShaft, 4096);
        } else {
            if (!widthsOfLast(*out, last, *incremental, *changes)) return false;
            gpu::runStageOnStrands(gpu::StageKind::Width, params(), in, changes->strands, scalpOf(ctx), *out);
            if (isShaft) forEachListed(changes->strands, keepShaft);
            *changed = *changes;
        }
        *result = StrandsPtr(out);
        return true;
    }
};

// Braided strands (a braidId of 0 or more): their own resolution, by a mode and controls of their
// own (issue #133), whatever the other strands' mode:
//   keep       the points their weave is drawn with (Braid adds them, by its resolution: Resample's
//              `segments` would draw the weave as a few flat zigzags)
//   even       braidSegments each, evenly spaced (0: as many as they have)
//   curvature  as many as each needs to hold its shape, about one per braidMaxAngle it turns (at
//              least braidMinSegments, at most braidSegments; 0: as many as it has), closer where
//              it bends: the weave kept, a straight tail thinned
//   length     braidSegments for the longest braided strand, the rest in proportion (at least
//              braidMinSegments)
// Before issue #133 a braided strand always kept its points, and a Resample after a Braid did
// nothing to it. A version 1 node still does that (`legacy`): a braided strand gets at least the
// points it has, placed by the node's own mode, whatever braidMode says.
struct BraidPoints {
    const std::vector<float>* braid = nullptr;
    bool legacy = false;        // node version 1
    std::string mode = "keep";  // braidMode
    int segments = 0;           // braidSegments
    float perSegment = 0.0f;    // curvature: braidMaxAngle in radians
    int least = 1;              // curvature, length: braidMinSegments
    float longest = 0.0f;       // length: the longest braided strand's length

    bool braided(std::size_t s) const { return braid && (*braid)[s] >= 0.0f; }
    // Whether braided strands are resampled at all (keep: as they are).
    bool active() const { return braid && mode != "keep"; }
    bool byCurvature() const { return mode == "curvature"; }
    // Strand s's points: its own resolution when braided, else `points` (the other strands' count).
    std::size_t of(const StrandSet& in, std::size_t s, std::size_t points) const {
        if (!braided(s)) return points;
        const std::size_t own = in.strandPointCount(s);
        if (legacy) return std::max(points, own);
        if (mode == "keep" || own < 2) return own;
        const int most = segments > 0 ? segments : static_cast<int>(own - 1);
        const int fewest = std::clamp(least, 1, most);
        if (mode == "curvature") return curvaturePoints(in.strandPoints(s), own, perSegment, fewest, most);
        if (mode == "length") {
            const float length = arcLength(in.strandPoints(s), own);
            const float share = longest > 0.0f ? length / longest : 1.0f;
            return static_cast<std::size_t>(std::clamp(static_cast<int>(std::lround(static_cast<float>(most) * share)), fewest, most)) + 1;
        }
        return static_cast<std::size_t>(most) + 1;  // even
    }
};

// Sets the strands' resolution, best after Interpolate: strands (or guides)
// through it are resampled to `segments`, and every Scatter before it grows its
// strands with them in the first place (the most any Resample after the Scatter
// asks for on the way to the Output: each branch its own, EvalContext::strandSegments; one
// fed nothing, or reaching no Output, sets none), so nodes before it, like Interpolate, already
// work at that resolution. `mode` (even by default: what the GPU look preview hands
// on, look_chain.h) or fewer points where they aren't needed, for render and export:
//   even       every strand gets `segments`, evenly spaced
//   length     segments in proportion to each strand's length (the longest get
//              `segments`, at least minSegments): short hair stops carrying the
//              points long hair needs
//   curvature  as many segments as each strand needs to hold its shape: about
//              one per maxAngle it turns (straight ones minSegments, at most
//              `segments`), placed closer together where it bends and farther
//              apart on straight runs. `segments` stays the working resolution
//              (Scatter grows with it), so curls are shaped in full detail first
// Braided strands: their own resolution, braidSegments (BraidPoints).
// Version 2: the new points lie on the smooth curve through each strand's points (resampleStrands'
// `smooth`), so more points round a coarse strand (a braid's weave, braidSegments) instead of
// keeping its straight spans; version 1 nodes (saved before) keep the straight spans.
class ResampleOp : public Operator {
public:
    std::string typeName() const override { return op::kResample; }
    int version() const override { return 2; }
    std::string category() const override { return "shape"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            notAnimatable({"segments", std::int64_t{16}, "Segments per strand (points = segments + 1); every Scatter before it "
                                                        "grows its strands with them (the most any Resample after it, on "
                                                        "the way to the Output, asks for). 0: keep each strand's. Braided strands keep "
                                                        "the points their weave is drawn with (Braid's resolution)"})
                .range(0, 1024)
                .soft(0, 64)
                .when("mode", {"even", "curvature", "length"}),
            {"mode", std::string("even"), "even: segments for every strand; curvature: fewer points for render and export, "
                                          "fewer for straighter strands, placed where they bend; length: fewer for "
                                          "shorter strands; subdivide: smooth strands from few points, each level "
                                          "doubling the segments along a smooth curve through them (asking the Scatters "
                                          "for nothing: put it last)",
             "", {"even", "curvature", "length", "subdivide"}},
            notAnimatable({"levels", std::int64_t{2}, "With subdivide, renders and exports: each level doubles the segments, a "
                                                      "smooth curve through the points (0: as they come)"})
                .range(0, kMaxSubdivideLevels)
                .when("mode", {"subdivide"}),
            notAnimatable({"viewportLevels", std::int64_t{1}, "With subdivide, the viewport's levels (fewer draws faster; while a "
                                                              "param is dragged none, so the GPU previews the nodes before it)"})
                .range(0, kMaxSubdivideLevels)
                .when("mode", {"subdivide"}),
            notAnimatable({"minSegments", std::int64_t{3}, "With length or curvature: the fewest segments a strand gets"})
                .atLeast(1)
                .soft(1, 16)
                .when("mode", {"length", "curvature"}),
            notAnimatable({"maxAngle", 15.0, "With curvature: about how far (degrees) a strand may turn per segment; smaller keeps "
                                             "curls rounder with more points", "angle"})
                .atLeast(0.5)
                .soft(1, 45)
                .when("mode", {"curvature"}),
            // Braided strands (a Braid's woven hair): a mode and controls of their own (BraidPoints).
            ParamSpec{"braidMode", std::string("keep"), "Braided strands (a Braid's woven hair), whatever the others' mode: keep: the "
                                               "points the Braid weaves them with (its resolution); even: braidSegments each; "
                                               "curvature: fewer on their straight runs, placed where they bend; length: "
                                               "fewer for shorter braided strands",
             "", {"keep", "even", "curvature", "length"}}
                .adv()
                .when("mode", {"even", "curvature", "length"}),
            notAnimatable({"braidSegments", std::int64_t{0}, "Segments per braided strand: even, that many; curvature, at "
                                                             "most that many; length, the longest braided strand's. 0: as "
                                                             "many as each has"})
                .range(0, 4096)
                .soft(0, 256)
                .when("braidMode", {"even", "curvature", "length"}),
            notAnimatable({"braidMinSegments", std::int64_t{3}, "With curvature or length: the fewest segments a braided "
                                                                "strand gets"})
                .atLeast(1)
                .soft(1, 64)
                .when("braidMode", {"curvature", "length"}),
            notAnimatable({"braidMaxAngle", 15.0, "With curvature: about how far (degrees) a braided strand may turn per "
                                                  "segment; smaller keeps the weave rounder with more points", "angle"})
                .atLeast(0.5)
                .soft(1, 45)
                .when("braidMode", {"curvature"}),
        };
    }

    BraidPoints braidPoints(const StrandSet& in) const {
        BraidPoints b;
        b.braid = in.strandChannel("braidId");
        b.mode = params().getString("braidMode");
        b.legacy = nodeVersion() < 2;
        if (b.mode != "keep" && b.mode != "even" && b.mode != "curvature" && b.mode != "length") {
            throw GraphError("Resample: braidMode must be keep, even, curvature or length");
        }
        b.segments = static_cast<int>(params().getInt("braidSegments"));
        b.perSegment = static_cast<float>(params().getDouble("braidMaxAngle")) * 0.0174532925f;
        b.least = std::max(1, static_cast<int>(params().getInt("braidMinSegments")));
        if (b.braid && b.mode == "length") {
            for (std::size_t s = 0; s < in.strandCount(); ++s) {
                if (b.braided(s)) b.longest = std::max(b.longest, arcLength(in.strandPoints(s), in.strandPointCount(s)));
            }
        }
        return b;
    }

    // Even or by curvature: only the changed strands are resampled again. Each keeping its point
    // count, into a copy of the last result (the same layout); with some at another count (by
    // curvature, a combed strand turning more or less; the input's own strands recounted), into
    // the last result laid out anew: the strands left alone copied to their new places, the
    // changes handed on as recounted (StrandChanges::recounted). By length, each strand's count
    // depends on every strand's length: in full.
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        const StrandsPtr in = requireStrands(inputs, op::kResample);
        const int segments = segmentsFor(ctx);
        const std::string mode = params().getString("mode");
        const StrandChanges* changes = someStrandsChangedOrRecounted(incremental, 0);
        const StrandsPtr last = valueAs<StrandsPtr>(incremental.previous);
        if ((mode != "even" && mode != "curvature") || !changes || !last || last == in || in->empty() ||
            last->strandCount() != in->strandCount() || (segments == 0 && mode == "even")) {
            return false;
        }
        const std::size_t count = in->strandCount();
        const BraidPoints braids = braidPoints(*in);
        if (braids.braid) return false;  // (braided strands by their own mode: in full)
        // Each changed strand's count, as a full evaluation finds it.
        ProfilePhases phase("resample.counts");
        std::vector<std::size_t> counts(changes->strands.size());
        if (mode == "even") {
            // Every strand at its count already: a full evaluation hands the input on as it is.
            bool same = true;
            for (std::size_t s = 0; s < count && same; ++s) {
                same = in->strandPointCount(s) == braids.of(*in, s, static_cast<std::size_t>(segments) + 1);
            }
            if (same) return false;
            for (std::size_t k = 0; k < counts.size(); ++k) {
                counts[k] = braids.of(*in, changes->strands[k], static_cast<std::size_t>(segments) + 1);
            }
        } else {
            // By its turning. (Without `segments` the most any strand gets is the input's most
            // points: with strands recounted before it, every strand's count may be another.)
            if (segments == 0 && changes->recounted) return false;
            std::size_t mostPoints = 2;
            const PreviewCore core(*in);
            for (std::size_t s = 0; s < count; ++s) {
                if (core.core(s)) mostPoints = std::max(mostPoints, in->strandPointCount(s));
            }
            const int most = segments > 0 ? segments : static_cast<int>(std::min<std::size_t>(mostPoints - 1, 1024));
            const int least = std::clamp(static_cast<int>(params().getInt("minSegments")), 1, most);
            const float perSegment = static_cast<float>(params().getDouble("maxAngle")) * 0.0174532925f;
            parallelFor(0, counts.size(), [&](std::size_t k) {
                const std::size_t s = changes->strands[k];
                counts[k] = braids.braided(s) ? braids.of(*in, s, 0)
                                              : curvaturePoints(in->strandPoints(s), in->strandPointCount(s), perSegment, least, most);
            }, 128);
        }
        bool recount = false;
        for (std::size_t k = 0; k < counts.size() && !recount; ++k) recount = counts[k] != last->strandPointCount(changes->strands[k]);
        if (changes->strands.empty()) {  // the same strands in: the same result
            *out = last;
            *changed = StrandChanges::listed({});
            return true;
        }
        // The last result's arrays (IDs, roots, instances and layers are the input's, unchanged),
        // each array this writes copied (or, laid out anew, made at its new size with the strands
        // left alone copied to their places), then the changed strands resampled again.
        const std::vector<std::string> pointChannels = in->pointChannelNames();
        if (pointChannels != last->pointChannelNames() || in->strandChannelNames() != last->strandChannelNames() ||
            last->positions().size() != last->offsets().back() || last->widths().size() != last->positions().size()) {
            return false;
        }
        phase.next("resample.lastArrays");
        auto made = std::make_shared<StrandSet>(*last);
        const bool widths = in->widths().size() == in->pointCount();
        if (recount) {
            std::vector<std::size_t> points(count);
            for (std::size_t s = 0; s < count; ++s) points[s] = last->strandPointCount(s);
            for (std::size_t k = 0; k < counts.size(); ++k) points[changes->strands[k]] = counts[k];
            made->relayout(points);
            relayUnlisted(made->overwritePositions().data(), *made, last->positions().data(), *last, changes->strands);
            relayUnlisted(made->overwriteWidths().data(), *made, last->widths().data(), *last, changes->strands);
        } else {
            made->copyPositionsFrom(*last);
            made->copyWidthsFrom(*last);
        }
        std::vector<float>& outWidths = made->mutableWidths();
        std::vector<std::vector<float>*> outPoint;
        std::vector<const std::vector<float>*> inPoint;
        std::vector<float> pointDefaults;
        for (const std::string& name : pointChannels) {
            const std::vector<float>* from = last->pointChannel(name);
            if (!from || from->size() != last->pointCount()) return false;
            if (recount) {
                outPoint.push_back(made->mutablePointChannel(name));
                relayUnlisted(outPoint.back()->data(), *made, from->data(), *last, changes->strands);
            } else {
                outPoint.push_back(made->copyPointChannelFrom(name, *last));
            }
            if (!outPoint.back()) return false;
            inPoint.push_back(in->pointChannel(name));
            pointDefaults.push_back(in->pointChannelDefault(name));
        }
        // The changed strands' channel values: a channel is taken for writing only where one differs
        // (the rest stay the last result's very arrays).
        for (const std::string& name : in->strandChannelNames()) {
            const std::vector<float>& from = *in->strandChannel(name);
            const std::vector<float>* have = made->strandChannel(name);
            if (!have || have->size() != count) return false;
            bool differs = false;
            for (std::size_t k = 0; k < changes->strands.size() && !differs; ++k) {
                const std::size_t s = changes->strands[k];
                differs = std::memcmp(&from[s], &(*have)[s], sizeof(float)) != 0;
            }
            if (!differs) continue;
            std::vector<float>& to = *made->mutableStrandChannel(name);
            for (const std::uint32_t s : changes->strands) to[s] = from[s];
        }
        const bool byCurvature = mode == "curvature";
        phase.next("resample.strands");
        forEachListed(changes->strands, [&](std::size_t s) {
            if (recount) {
                // (What a strand too short to resample keeps: the width and values a fresh set starts with.)
                const std::size_t begin = made->strandBegin(s), n = made->strandPointCount(s);
                std::fill_n(outWidths.begin() + static_cast<std::ptrdiff_t>(begin), n, 1.0f);
                for (std::size_t c = 0; c < outPoint.size(); ++c) {
                    std::fill_n(outPoint[c]->begin() + static_cast<std::ptrdiff_t>(begin), n, pointDefaults[c]);
                }
            }
            resampleStrand(*in, *made, s, byCurvature, widths, inPoint, outPoint, outWidths, nodeVersion() >= 2);
        });
        *out = StrandsPtr(made);
        *changed = recount ? StrandChanges::recountedIn(changes->strands) : StrandChanges::listed(changes->strands);
        return true;
    }

    // Subdivided: the levels of this evaluation (the viewport's, the render's, none while dragged);
    // otherwise a live stroke's cap, when it lowers the segments (EvalContext::strokeSegments).
    std::uint64_t contextSalt(const EvalContext& ctx) const override {
        if (params().getString("mode") != "subdivide") {
            const int segments = segmentsFor(ctx);
            return segments != params().getInt("segments") ? hash64(0x5E9Cu + static_cast<std::uint64_t>(segments)) : 0;
        }
        return hash64(0x5DB0u + static_cast<std::uint64_t>(subdivideLevels(params(), ctx)));
    }
    // Its segments, at most a live stroke's cap (EvalContext::strokeSegments; 0, keep each strand's, kept).
    int segmentsFor(const EvalContext& ctx) const {
        const auto segments = static_cast<int>(params().getInt("segments"));
        return ctx.strokeSegments > 0 && segments > ctx.strokeSegments ? ctx.strokeSegments : segments;
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = requireStrands(inputs, op::kResample);
        const int segments = segmentsFor(ctx);
        const std::string mode = params().getString("mode");
        if (mode == "subdivide") return subdivideStrands(in, subdivideLevels(params(), ctx));
        if (mode != "even" && mode != "length" && mode != "curvature") {
            throw GraphError("Resample: mode must be even, length, curvature or subdivide");
        }
        const bool adaptive = mode != "even";
        const bool byLength = mode == "length";
        const BraidPoints braids = braidPoints(*in);
        if ((segments == 0 && !adaptive && !braids.active()) || in->empty()) return in;
        const std::size_t count = in->strandCount();
        std::vector<std::size_t> points(count, static_cast<std::size_t>(segments) + 1);
        if (adaptive) {
            // Each strand's need: its length, or its total turning angle.
            std::vector<float> need(count);
            std::size_t mostPoints = 2;
            parallelFor(0, count, [&](std::size_t s) {
                const Vec3f* p = in->strandPoints(s);
                const std::size_t n = in->strandPointCount(s);
                if (byLength) {
                    need[s] = arcLength(p, n);
                } else {
                    thread_local std::vector<float> angle;  // scratch, reused across strands
                    turning(p, n, angle);
                    float sum = 0.0f;
                    for (const float a : angle) sum += a;
                    need[s] = sum;
                }
            });
            // What sizes every strand's count, from the core strands (preview_core.h): the same at
            // every preview density.
            const PreviewCore core(*in);
            for (std::size_t s = 0; s < count; ++s) {
                if (core.core(s)) mostPoints = std::max(mostPoints, in->strandPointCount(s));
            }
            const int most = segments > 0 ? segments : static_cast<int>(std::min<std::size_t>(mostPoints - 1, 1024));
            const int least = std::clamp(static_cast<int>(params().getInt("minSegments")), 1, most);
            if (mode == "length") {
                std::vector<float> sorted;
                for (std::size_t s = 0; s < count; ++s) {
                    if (core.core(s)) sorted.push_back(need[s]);
                }
                if (sorted.empty()) sorted.push_back(1.0f);
                const std::size_t at = std::min(sorted.size() - 1, static_cast<std::size_t>(0.95f * static_cast<float>(sorted.size())));
                std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(at), sorted.end());
                // The long ones (not a stray), in 1% steps: a few strands' lengths changing keeps it.
                const float reference = roundToPercentStep(std::max(sorted[at], 1e-9f), ctx.scale);
                for (std::size_t s = 0; s < count; ++s) {
                    points[s] = static_cast<std::size_t>(std::clamp(
                                    static_cast<int>(std::lround(static_cast<float>(most) * need[s] / reference)), least, most)) + 1;
                }
            } else {
                const float perSegment =
                    static_cast<float>(params().getDouble("maxAngle")) * 0.0174532925f;
                for (std::size_t s = 0; s < count; ++s) {
                    const float wanted = std::ceil(need[s] / perSegment);
                    points[s] = static_cast<std::size_t>(std::clamp(static_cast<int>(std::min(wanted, 1e6f)), least, most)) + 1;
                }
            }
        }
        if (segments == 0 && !adaptive) {  // (braided strands alone: the others as they are)
            for (std::size_t s = 0; s < count; ++s) points[s] = in->strandPointCount(s);
        }
        // Braided strands by their own mode, placed by curvature where theirs is (the others by theirs).
        std::vector<char> curved;
        if (braids.braid) {
            curved.assign(count, mode == "curvature" ? 1 : 0);
            for (std::size_t s = 0; s < count; ++s) {
                if (!braids.braided(s)) continue;
                points[s] = braids.of(*in, s, points[s]);
                if (!braids.legacy) curved[s] = braids.byCurvature() ? 1 : 0;
            }
        }
        // (Curvature moves the points even at the same count.)
        bool same = true;
        for (std::size_t s = 0; s < count && same; ++s) {
            same = in->strandPointCount(s) == points[s] && !(curved.empty() ? mode == "curvature" : curved[s] != 0);
        }
        if (same) return in;
        return resampleStrands(*in, points, mode == "curvature", nodeVersion() >= 2, curved.empty() ? nullptr : &curved);
    }
};

// Marks the graph result: what the viewport, renders and every export get.
class OutputOp : public Operator {
public:
    std::string typeName() const override { return op::kOutput; }
    std::string category() const override { return "utility"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Strands}}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"rootDepth", 0.0, "How far each strand goes on under its root, into the skin, so renders show hair "
                                        "growing out of the scalp instead of sitting on it: one point added after every "
                                        "node, carrying on the strand's own line through its root (0: none). For renders "
                                        "and render exports (Arnold, V-Ray, RenderMan, Cycles, Alembic, USD); never for "
                                        "game exports (Unreal, Unity, glTF, FBX), whose physics pins the root", "length"}
                .atLeast(0)
                .soft(0, 0.5),
            ParamSpec{"rootDepthInViewport", false, "Show rootDepth's points in the viewport too (renders always have "
                                                    "them)"},
        };
    }

    Value evaluate(const EvalContext&, const std::vector<Value>& inputs) const override {
        // (rootDepth is added after the graph, by the session: GroomSession::evaluate.)
        return requireStrands(inputs, op::kOutput);
    }
};

}  // namespace

void registerLengthOperator(OperatorRegistry& registry) {
    registry.registerType(op::kLength,
                          {"shape", "Trims strands to a share of their length.", "trim cut shorten haircut"},
                          [] { return std::make_unique<LengthOp>(); });
}

void registerWidthOperator(OperatorRegistry& registry) {
    registry.registerType(op::kWidth,
                          {"shape", "Strand thickness, root to tip.", "thickness radius taper"},
                          [] { return std::make_unique<WidthOp>(); });
}

void registerResampleOperator(OperatorRegistry& registry) {
    registry.registerType(op::kResample,
                          {"shape", "Evens out the points along each strand, or smooths few points into many (subdivide).",
                           "points segments cvs even subdivide smooth curves catmull subdivision render resolution"},
                          [] { return std::make_unique<ResampleOp>(); });
}

void registerOutputOperator(OperatorRegistry& registry) {
    registry.registerType(op::kOutput,
                          {"utility", "What the groom shows and renders.", "result render final"},
                          [] { return std::make_unique<OutputOp>(); });
}

}  // namespace groomlab
