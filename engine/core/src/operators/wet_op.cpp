// SPDX-License-Identifier: Apache-2.0
// Wet: wet hair's clumping as an elastocapillary cascade (Bico et al., "Elastocapillary
// coalescence in wet hair", Nature 2004; Py et al. 2007). Surface tension pulls wet fibres into
// bundles against their bending stiffness; a bundle of N fibres forms only where the free length
// past the point they join is long enough, a length set by the elastocapillary length
// L_ec = sqrt(B / gamma), longer for bigger bundles. So near the root only small clumps form, and
// toward the tip they merge into larger and larger ones: a hierarchy of clumps, small ones nested
// in big ones, their size growing along the strand.
//
// The node is a chain of Clumps (look_ops.cpp), one per level, run largest first:
//   level k = 0 .. levels-1 (0 the smallest), clump size r_k = clumpSize * 2^(k - (levels-1)),
//   each Clump picking its own centers about r_k apart (clumpBy size) and writing its clump IDs;
//   every smaller level clumps only within the clumps of the level above it (its regionChannel is
//   that level's clump channel), so the strands of one small clump are always in one big clump.
// The largest level pulls first, so the smaller levels' axes (strands too) have already moved
// toward it: each level's centers pull toward the next level's, small to large, and a strand's
// point ends up at p + w_0 (D_0 - p), D_k = C_k + w_{k+1} (D_{k+1} - C_k), C_k its level-k axis.
//
// Where level k engages (its Clump's profile, t the share of the strand from root to tip, as every
// Clump profile reads it):
//   a_k = sqrt(r_k / clumpSize)                    bigger bundles need a longer free length
//   start_k = a_k * lerp(kDryStart, kWetStart, wetness)
//                                                  more water: a shorter effective L_ec, so every
//                                                  level forms closer to the root
//   width_k = kBlend * start_k                     a smoothstep from start_k to start_k + width_k
//   tight(t) = wetness (2 - wetness) * (kRootTight + (kTipTight - kRootTight) t)
//                                                  wet clumps are tight: more so wetter, and toward the tip
//   profile_k(t) = tight(t) * smoothstep((t - start_k) / width_k)
// Version 2 (the owner's decision of 2026-11-30: physical lengths are absolute): where a level
// engages is a length along the hair, not a share of it, as the elastocapillary length is: a
// bundle of fibres d apart forms past L_c = sqrt(d L_ec) of free length, L_ec about 3 cm for hair
// (EI 4.7e-9 N m2, surface tension 0.072 N/m), so neighbours join half a centimetre out and
// bundles a few centimetres apart a few centimetres out, on short hair and long alike:
//   start_k = sqrt(r_k L_ec) * lerp(kDampFactor, 1, wetness)   (r_k and the lengths in cm: the
//                                                  scene's times hairScale), width_k as above
//   tight(x) as above with t = x / kWetSpanCm      (x the arc length from the root, cm)
// each level's profile over kWetSpanCm of hair from the root (its Clump's profileSpan: look.slang
// profileAbsolute), so short wet hair barely bundles and long wet hair bundles close to the root.
// At wetness 0 the strands pass through as they came (no channel either): drying out is
// animating wetness from 1 to 0. Each point gets a `wetness` channel (the wetness) for a shader to
// darken or shine wet hair. Each result keeps what its levels' Clumps made (operator_state.h
// WetState): the GPU preview runs the levels as Clump stages from it (look_chain.h).

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "groomlab/export_view.h"
#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/operator_state.h"
#include "groomlab/operators.h"
#include "groomlab/portable_math.h"
#include "groomlab/preview_core.h"
#include "groomlab/random.h"
#include "internal.h"

namespace groomlab {

namespace {

constexpr std::int64_t kMaxLevels = 5;
// Where the largest level starts, as a share of the strand: barely damp (the curve's dry end) and
// soaked (wetness 1). Each smaller level starts sqrt(its size / clumpSize) of that.
constexpr float kDryStart = 0.9f;
constexpr float kWetStart = 0.3f;
constexpr float kBlend = 0.6f;     // a level's blend from nothing to all, as a share of its start
constexpr float kRootTight = 0.6f; // how tight a clump is (its pull) at the root and at the tip, soaked
constexpr float kTipTight = 0.92f;
constexpr std::size_t kProfileKeys = 32;  // the profile's keys, evenly along it (with its start and end)
// Version 2: hair's elastocapillary length (cm), how much farther out levels form barely damp than
// soaked, and the length of hair from the root (cm) each level's profile runs over (1 past it).
constexpr float kElastocapillaryCm = 3.0f;
constexpr float kDampFactor = 3.0f;
constexpr float kWetSpanCm = 30.0f;

// The clump channels' base when clumpChannel is empty: the levels need them to nest, removed after.
constexpr const char* kHiddenChannel = "__wetClump";

// Level k's (0 the smallest) of `levels`: the Clump's profile at `wetness`.
Ramp levelProfile(std::int64_t k, std::int64_t levels, float wetness) {
    const float a = pm::pow(2.0f, 0.5f * static_cast<float>(k - (levels - 1)));
    const float start = a * (kDryStart + (kWetStart - kDryStart) * wetness);
    const float width = kBlend * start;
    const float tight = wetness * (2.0f - wetness);
    auto at = [&](float t) {
        return tight * (kRootTight + (kTipTight - kRootTight) * t) * smoothstep(0.0f, 1.0f, (t - start) / width);
    };
    std::vector<float> ts;
    for (std::size_t i = 0; i < kProfileKeys; ++i) ts.push_back(static_cast<float>(i) / static_cast<float>(kProfileKeys - 1));
    if (start < 1.0f) ts.push_back(start);
    if (start + width < 1.0f) ts.push_back(start + width);
    std::sort(ts.begin(), ts.end());
    Ramp ramp;
    for (const float t : ts) {
        if (!ramp.keys.empty() && t - ramp.keys.back().first < 1e-4f) continue;
        ramp.keys.emplace_back(t, at(t));
    }
    return ramp;
}

// Version 2: a level of clumps `sizeCm` apart (real centimetres)'s profile at `wetness`, over
// kWetSpanCm from the root (its position x / kWetSpanCm): engaging from sqrt(sizeCm L_ec), farther
// out the less wet.
float absolutePull(float sizeCm, float wetness, float x) {
    const float start = std::sqrt(std::max(sizeCm, 0.0f) * kElastocapillaryCm) * (kDampFactor + (1.0f - kDampFactor) * wetness);
    const float width = kBlend * start;
    const float tight = wetness * (2.0f - wetness);
    const float t = std::min(x / kWetSpanCm, 1.0f);
    return tight * (kRootTight + (kTipTight - kRootTight) * t) * (width > 0.0f ? smoothstep(0.0f, 1.0f, (x - start) / width) : 1.0f);
}

Ramp levelProfileAbsolute(float sizeCm, float wetness) {
    const float start = std::sqrt(std::max(sizeCm, 0.0f) * kElastocapillaryCm) * (kDampFactor + (1.0f - kDampFactor) * wetness);
    const float width = kBlend * start;
    std::vector<float> xs;
    for (std::size_t i = 0; i < kProfileKeys; ++i) xs.push_back(kWetSpanCm * static_cast<float>(i) / static_cast<float>(kProfileKeys - 1));
    if (start < kWetSpanCm) xs.push_back(start);
    if (start + width < kWetSpanCm) xs.push_back(start + width);
    std::sort(xs.begin(), xs.end());
    Ramp ramp;
    for (const float x : xs) {
        const float t = x / kWetSpanCm;
        if (!ramp.keys.empty() && t - ramp.keys.back().first < 1e-4f) continue;
        ramp.keys.emplace_back(t, absolutePull(sizeCm, wetness, x));
    }
    return ramp;
}

// Each level takes the curve left by the preceding Clump. Walk it once, carrying
// the arc length forward, even if a field is later sampled out of order.
class WetLevelPull : public FieldValue {
public:
    WetLevelPull(const StrandSet& in, const std::vector<float>& wetness, bool points, std::int64_t k, std::int64_t levels,
                 bool local, float sizeCm, float hairScale, bool absolute)
        : local_(local), pull_(in.pointCount()) {
        parallelFor(0, in.strandCount(), [&](std::size_t s) {
            const std::size_t begin = in.strandBegin(s), n = in.strandPointCount(s);
            const Vec3f* p = in.strandPoints(s);
            // Preserve the interpolated ramp for a strand-wide value. Varying wetness
            // uses the analytic curve to avoid building a ramp at every point.
            const float w = points ? 0.0f : wetness[s];
            if (!points && !(w > 0.0f)) return;
            thread_local Ramp profile;
            thread_local float lastW = -1, lastSize = -1;
            thread_local std::int64_t lastK = -1, lastLevels = -1;
            const float sizeKey = absolute ? sizeCm : -1.0f;
            if (!points && (lastW != w || lastSize != sizeKey || lastK != k || lastLevels != levels)) {
                profile = absolute ? levelProfileAbsolute(sizeCm, w) : levelProfile(k, levels, w);
                lastW = w;
                lastSize = sizeKey;
                lastK = k;
                lastLevels = levels;
            }
            float arc = 0.0f;
            for (std::size_t j = 0; j < n; ++j) {
                if (absolute && j) arc += (p[j] - p[j - 1]).length();
                const float t = absolute ? std::min(arc * hairScale / kWetSpanCm, 1.0f) : paramAt(j, n);
                pull_[begin + j] = points ? absolutePull(sizeCm, wetness[begin + j], t * kWetSpanCm) : profile(t);
            }
        }, 128);
    }
    float atRoot(const StrandRoot&) const override { return 0.0f; }
    float at(const StrandSet& strands, std::size_t s) const override { return atPoint(strands, s, 0); }
    float atPoint(const StrandSet& strands, std::size_t s, std::size_t point) const override {
        return pull_[strands.strandBegin(s) + point];
    }
    bool perPoint() const override { return true; }
    float maximum() const override { return 1.0f; }
    bool readsPositions() const override { return false; }
    bool strandLocal() const override { return local_; }

private:
    bool local_;
    std::vector<float> pull_;
};

class WetOp : public Operator {
public:
    // The Clumps' rest scalp (where roots are for the nearest center) and parts.
    std::vector<std::string> externalInputs() const override { return {"scalp", "parts"}; }
    std::string typeName() const override { return op::kWet; }
    // 2: where each level of clumps forms a length along the hair in centimetres (the elastocapillary
    // length's), not a share of it (version 1): short wet hair barely bundles, long wet hair bundles
    // close to the root. `hairScale`: real centimetres a scene unit holds.
    // Version 3 keeps wet tips on dry strands and vice versa.
    int version() const override { return 3; }
    // clumpChannel's name for the biggest clumps, with each smaller level's halvings after it
    // (clumpId, clumpId1, clumpId2...), and the wetness per point.
    std::vector<ChannelWrite> channelWrites() const override {
        std::vector<ChannelWrite> out;
        const std::string base = params().getString("clumpChannel");
        if (!base.empty()) {
            const std::int64_t levels = wetLevelCount(params());
            for (std::int64_t j = 0; j < levels; ++j) out.push_back({j == 0 ? base : base + std::to_string(j), "clumpChannel"});
        }
        out.push_back({kWetnessChannel, ""});
        return out;
    }
    std::string category() const override { return "look"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Strands}}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"wetness", 0.7,
                      "How wet the hair is, 0-1: small clumps near the root merging into bigger ones toward the tip, "
                      "forming closer to the root and tighter the wetter it is. 0: dry, the strands as they came "
                      "(animate it from 1 to 0 to dry the hair out; mappable along each hair, older nodes use the root)",
                      "fraction"}
                .range(0, 1),
            notAnimatable({"clumpSize", 1.5,
                           "The biggest clumps' size (at the tips): about how far apart their centers are, as Clump's "
                           "size; each smaller level is half the one above", "length"})
                .atLeast(0)
                .soft(0, 5),
            notAnimatable({"levels", std::int64_t{3},
                           "How many sizes of clump nest inside one another, each half the size of the one above, "
                           "the smallest forming nearest the root"})
                .range(1, kMaxLevels).adv(),
            notAnimatable({"randomness", 0.3,
                           "How random the clumps' centers are: 0 evenly spread, 1 at random (some side by side), "
                           "up to 2. As Clump's", "fraction"})
                .range(0, 2)
                .soft(0, 1).adv(),
            ParamSpec{"clumpChannel", std::string("clumpId"),
                      "Per-strand channel receiving the biggest clumps' numbers (what a Cards, Twist or HairColor's "
                      "clumpShare after it follows); each smaller level writes it with the level's halvings after "
                      "it (clumpId1, clumpId2...). Empty: none"}
                .writesChannel(),
            notAnimatable({"seed", std::int64_t{0}, "Random seed for the clumps' centers"}).adv(),
            notAnimatable({"hairScale", 1.0, "Real centimetres of hair a scene unit holds: 1 for a groom made in centimetres "
                                             "(where the clumps form is a real length along the hair)"})
                .range(1e-4, 1e4)
                .soft(0.1, 10)
                .adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = requireStrands(inputs, op::kWet);
        const auto wetness = static_cast<float>(params().getDouble("wetness"));
        // A mapped wetness: each strand's (0-1), its levels' pull by it (WetLevelPull).
        const ScalarField wetnessField(params(), "wetness", scalpOf(ctx));
        wetnessField.validate(*in);
        const bool points = nodeVersion() >= 3 && wetnessField.perPoint();
        std::vector<float> wetnessOf;
        if (!wetnessField.isConstant() && !in->empty()) {
            wetnessOf.resize(points ? in->pointCount() : in->strandCount());
            parallelFor(0, in->strandCount(), [&](std::size_t s) {
                const std::size_t start = points ? in->strandBegin(s) : s;
                const std::size_t count = points ? in->strandPointCount(s) : 1;
                for (std::size_t j = 0; j < count; ++j) {
                    const float w = points ? wetnessField.atPoint(*in, s, j) : wetnessField.at(*in, s);
                    wetnessOf[start + j] = std::isfinite(w) ? std::clamp(w, 0.0f, 1.0f) : 0.0f;
                }
            });
        }
        if ((wetnessOf.empty() && !(wetness > 0.0f)) || in->empty()) return in;  // dry: as it came
        const std::int64_t levels = wetLevelCount(params());
        const double size = params().getDouble("clumpSize");
        const double randomness = params().getDouble("randomness");
        const double hairScale = std::max(params().getDouble("hairScale"), 1e-4);
        const std::string named = params().getString("clumpChannel");
        const std::string base = named.empty() ? std::string(kHiddenChannel) : named;
        const auto seed = static_cast<std::uint64_t>(params().getInt("seed"));
        auto channelOf = [&](std::int64_t halvings) { return halvings == 0 ? base : base + std::to_string(halvings); };

        StrandsPtr strands = in;
        // What each level's Clump made (operator_state.h WetState): a host running the levels as
        // Clumps (the GPU preview) takes their centers from it.
        auto kept = std::make_shared<WetState>();
        kept->wetness = wetness;
        // A mapped pull runs on the CPU. Release each level's per-point scratch as soon
        // as the Clump has read it, and offer no scalar-only state to the GPU.
        bool keeps = wetnessOf.empty();
        {
            // The levels' Clumps, kept from one evaluation to the next (each keeps its pick of
            // centers, so a change of the wetness alone picks none again); one evaluation at a time.
            const std::lock_guard<std::mutex> lock(mutex_);
            ensureLevels(static_cast<std::size_t>(levels));
            for (std::int64_t j = 0; j < levels; ++j) {  // j halvings: the largest first
                Operator& clump = *levels_[static_cast<std::size_t>(j)];
                ParamSet& p = clump.params();
                const std::int64_t k = levels - 1 - j;
                p.set("strength", 1.0);
                // Version 2: the level's clumps' spacing in real centimetres, its profile over a
                // length of hair from the root (profileSpan, scene units).
                const bool absolute = nodeVersion() >= 2;
                const auto sizeCm = static_cast<float>(size * pm::pow(2.0, -static_cast<double>(j)) * hairScale);
                p.set("profileSpan", 0.0);
                if (!wetnessOf.empty()) {
                    p.setField("strength", std::make_shared<WetLevelPull>(*strands, wetnessOf, points, k, levels, wetnessField.strandLocal(),
                                                                          sizeCm, static_cast<float>(hairScale), absolute && (points || sizeCm > 0)));
                    p.set("profile", Ramp::constant(1.0f));
                } else {
                    p.setField("strength", nullptr);
                    p.set("profile", absolute ? levelProfileAbsolute(sizeCm, wetness) : levelProfile(k, levels, wetness));
                    if (absolute) p.set("profileSpan", static_cast<double>(kWetSpanCm) / hairScale);
                }
                p.set("centersFrom", std::string("pick"));
                p.set("clumpBy", std::string("size"));
                p.set("size", size * pm::pow(2.0, -static_cast<double>(j)));
                p.set("randomness", randomness);
                p.set("pastTip", std::string("extend"));  // long hair keeps its length past a shorter axis
                p.set("keepLength", false);               // (Wet's look as it was made; a Clump's version 3 keeps length)
                p.set("clumpChannel", channelOf(j));
                // Within the clumps of the level above; the largest within the strands' own regions.
                p.set("regionChannel", j == 0 ? std::string("region") : channelOf(j - 1));
                p.set("seed", static_cast<std::int64_t>(hashCombine(hash64(seed ^ 0x3E7C1u), static_cast<std::uint64_t>(j)) >> 1));
                strands = valueAs<StrandsPtr>(clump.evaluate(ctx, {Value(strands), Value{}}));
                if (!strands) throw GraphError("Wet: a level made no strands");
                if (!wetnessOf.empty()) {
                    p.setField("strength", nullptr);
                    continue;
                }
                kept->params.push_back(p);
                kept->levels.emplace_back();
                keeps = keeps && clumpState(clump, strands, &kept->levels.back());
            }
        }
        auto out = std::make_shared<StrandSet>(*strands);
        if (named.empty()) {
            for (std::int64_t j = 0; j < levels; ++j) out->removeStrandChannel(channelOf(j));
        }
        std::vector<float>& wet = out->addPointChannel(kWetnessChannel, wetness);
        if (points) {
            wet = std::move(wetnessOf);
        } else if (!wetnessOf.empty()) {
            parallelFor(0, out->strandCount(), [&](std::size_t s) {
                const std::size_t begin = out->strandBegin(s), n = out->strandPointCount(s);
                std::fill(wet.begin() + static_cast<std::ptrdiff_t>(begin), wet.begin() + static_cast<std::ptrdiff_t>(begin + n), wetnessOf[s]);
            });
        }
        StrandsPtr result(out);
        {
            const std::lock_guard<std::mutex> lock(keptMutex_);
            kept_.output = result;
            kept_.state = keeps ? std::shared_ptr<const WetState>(std::move(kept)) : nullptr;
        }
        return result;
    }

    // What made `output` (operator_state.h).
    bool state(const StrandsPtr& output, std::shared_ptr<const WetState>* state) const {
        const std::lock_guard<std::mutex> lock(keptMutex_);
        if (!output || !kept_.state || !sameOrShown(kept_.output.lock(), output)) return false;
        *state = kept_.state;
        return true;
    }
    // Masked: its state answers for the mixed result the graph keeps (Operator::resultMixed).
    void resultMixed(const StrandsPtr& made, const StrandsPtr& mixed) const override {
        const std::lock_guard<std::mutex> lock(keptMutex_);
        if (made && kept_.output.lock() == made) kept_.output = mixed;
    }

    // The levels' center picks another copy of the node made (Operator::adoptKeptWork).
    void adoptKeptWork(const Operator& previous) override {
        const auto* from = dynamic_cast<const WetOp*>(&previous);
        if (!from || from == this) return;
        std::scoped_lock lock(mutex_, from->mutex_);
        ensureLevels(from->levels_.size());
        for (std::size_t j = 0; j < from->levels_.size(); ++j) levels_[j]->adoptKeptWork(*from->levels_[j]);
    }

private:
    // At least `count` levels' Clumps (the mutex held).
    void ensureLevels(std::size_t count) const {
        while (levels_.size() < count) {
            std::unique_ptr<Operator> clump = OperatorRegistry::instance().create(op::kClump);
            // Its levels pick their centers among the strands, as Clump's version 1 (a Wet's look
            // stays the one it was saved with; centers on the scalp are Clump's version 2).
            clump->setNodeVersion(1);
            levels_.push_back(std::move(clump));
        }
    }

    mutable std::mutex mutex_;
    mutable std::vector<std::unique_ptr<Operator>> levels_;  // the Clump of each level, by halvings
    // The last result (by identity) and what its levels made (null: a level kept nothing).
    struct Kept {
        std::weak_ptr<const StrandSet> output;
        std::shared_ptr<const WetState> state;
    };
    mutable std::mutex keptMutex_;
    mutable Kept kept_;
};

}  // namespace

bool wetState(const Operator& op, const StrandsPtr& output, std::shared_ptr<const WetState>* state) {
    const auto* wet = dynamic_cast<const WetOp*>(&op);
    return wet && wet->state(output, state);
}

std::int64_t wetLevelCount(const ParamSet& wet) { return std::clamp<std::int64_t>(wet.getInt("levels"), 1, kMaxLevels); }

Ramp wetLevelProfile(std::int64_t j, std::int64_t levels, float wetness) { return levelProfile(levels - 1 - j, levels, wetness); }
Ramp wetLevelProfile(std::int64_t j, std::int64_t levels, float wetness, const ParamSet& level) {
    const double span = level.has("profileSpan") ? level.getDouble("profileSpan") : 0.0;
    if (!(span > 0.0)) return wetLevelProfile(j, levels, wetness);
    // (profileSpan is kWetSpanCm over the hair scale: the level's size in real centimetres by it.)
    return levelProfileAbsolute(static_cast<float>(level.getDouble("size") * kWetSpanCm / span), wetness);
}

void registerWetOperator(OperatorRegistry& registry) {
    registry.registerType(op::kWet,
                          {"look",
                           "Wet hair: small clumps near the root merging into bigger ones toward the tip, from one wetness slider.",
                           "water damp clumps"},
                          [] { return std::make_unique<WetOp>(); });
}

}  // namespace groomlab
