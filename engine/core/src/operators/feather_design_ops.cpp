// SPDX-License-Identifier: Apache-2.0
// Feather designs (feather_designs.h, issue 178): Grow Feathers grows the Feather Design nodes
// wired into it on its shafts. Inside it PickDesign gives every shaft the ID of the design it grows
// (featherDesign), KeepDesign passes on the shafts of one design to its chain and BlendShading
// mixes the shading across transitions; they work as plain nodes anywhere too.

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>

#include "groomlab/feather_designs.h"
#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/graph_io.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/random.h"
#include "internal.h"

namespace groomlab {

namespace {

// Strands, or guides taken as strands, on input 0.
StrandsPtr curvesOf(const std::vector<Value>& inputs, const char* opName) {
    if (!inputs.empty()) {
        if (StrandsPtr s = valueAs<StrandsPtr>(inputs[0])) return s;
        if (GuidesPtr g = valueAs<GuidesPtr>(inputs[0])) return guidesAsStrands(*g);
    }
    throw GraphError(std::string(opName) + ": strands input not connected");
}

// The design a 0-1 value falls in among the shares (0: none, all shares 0).
int pickShare(const std::vector<std::pair<int, double>>& designs, double total, double x) {
    if (!(total > 0.0)) return 0;
    double at = std::clamp(x, 0.0, 1.0) * total;
    int last = 0;
    for (const auto& [id, weight] : designs) {
        if (weight <= 0.0) continue;
        last = id;
        if (at < weight) return id;
        at -= weight;
    }
    return last;  // (x 1: the last with a share)
}

// A shaft's pick on a transition: the design it grows, the other design (0: none) and how far its
// shape morphs toward it.
struct Pick {
    int id = 0, toward = 0;
    float morph = 0.0f;
};

// Between designs `a` (below) and `b`, `t` of the way across their transition (0..1): b with
// chance t (by the shaft's own random `r`), each morphing toward the other as far as it is across.
Pick across(int a, int b, double t, double r) {
    if (t <= 0.0) return {a, 0, 0.0f};
    if (t >= 1.0) return {b, 0, 0.0f};
    if (r < t) return {b, a, static_cast<float>(1.0 - t)};
    return {a, b, static_cast<float>(t)};
}

// pickBy map: where `x` falls among the shares, a transition `blend` wide (of the whole 0-1, at
// most each side's share) at each border between two designs.
Pick pickMap(const std::vector<std::pair<int, double>>& designs, double total, double x, double blend, double r) {
    const int id = pickShare(designs, total, x);
    if (!(blend > 0.0) || !(total > 0.0)) return {id, 0, 0.0f};
    // The borders (as 0-1) and the designs either side, with their shares.
    const double at = std::clamp(x, 0.0, 1.0);
    double edge = 0.0, before = 0.0;
    int below = 0;
    for (const auto& [design, weight] : designs) {
        if (weight <= 0.0) continue;
        const double share = weight / total;
        if (below != 0) {
            const double half = std::min({0.5 * blend, 0.5 * before, 0.5 * share});
            if (half > 0.0 && std::abs(at - edge) < half) return across(below, design, (at - (edge - half)) / (2.0 * half), r);
        }
        below = design;
        before = share;
        edge += share;
    }
    return {id, 0, 0.0f};
}

// Every shaft's design (featherDesign) and transition (the morph channels), by `params` (pickBy,
// select, channel, blend, the parts' blend amounts, seed, and map<id> for each design: PickDesign's
// and a Grow Feathers node's) among `shares` (id, share), in their order.
StrandsPtr pickDesigns(const ParamSet& params, const std::vector<std::pair<int, double>>& shares, const EvalContext& ctx,
                       const StrandsPtr& in, const char* opName) {
    const std::string pickBy = params.getString("pickBy");
    auto out = std::make_shared<StrandSet>(*in);
    const std::size_t n = in->strandCount();
    const double blend = std::clamp(params.getDouble("blend"), 0.0, 1.0);
    const auto seed = static_cast<std::uint64_t>(params.getInt("seed"));
    const std::vector<StrandId>& ids = in->ids();
    // Each shaft's own random (its design's pick, and its side of a transition).
    auto random = [&](std::size_t s, std::uint64_t salt) { return unitFloat(hashCombine(ids[s], seed ^ salt)); };
    std::vector<Pick> picks(n);
    if (pickBy == "channel") {
        const std::string name = params.getString("channel");
        const std::vector<float>* from = in->strandChannel(name);
        if (!from) ctx.note("No channel '" + name + "' on the shafts: none grows a design");
        for (std::size_t s = 0; s < n && from; ++s) {
            const float v = (*from)[s];
            if (!std::isfinite(v) || v <= 0.0f) continue;
            // A whole ID; between two, the nearer (blend: a transition across the middle).
            const double below = std::floor(v), f = v - below;
            const double t = blend > 0.0 ? std::clamp((f - (0.5 - 0.5 * blend)) / blend, 0.0, 1.0) : (f < 0.5 ? 0.0 : 1.0);
            picks[s] = across(static_cast<int>(below), static_cast<int>(below) + 1, t, random(s, 0xB1E9Dull));
        }
    } else {
        if (pickBy != "random" && pickBy != "map" && pickBy != "maps") {
            throw GraphError(std::string(opName) + ": pickBy must be random, map, maps or channel");
        }
        double total = 0.0;
        for (const auto& [id, weight] : shares) total += weight;
        if (!(total > 0.0)) ctx.note("No design has a share: none grows");
        if (pickBy == "random") {
            parallelFor(0, n, [&](std::size_t s) { picks[s].id = pickShare(shares, total, random(s, 0xDE5161ull)); }, 4096);
        } else if (pickBy == "maps") {
            // Each design's map a layer, in the designs' order, the last on top: a design covers
            // the ones under it as far as its map is white there (unset: the first, the base,
            // everywhere, the others nowhere; the shares not read). The two that cover the most
            // at a shaft share it out: the stronger alone, or with a blend a transition where the
            // other comes close (halfway across where both cover as much).
            std::vector<std::unique_ptr<ScalarField>> maps;
            for (const auto& [id, weight] : shares) {
                const std::string name = designMapParam(id);
                if (!params.has(name) && !params.field(name)) {
                    maps.push_back(nullptr);  // (its default: designMapDefault)
                    continue;
                }
                maps.push_back(std::make_unique<ScalarField>(params, name, scalpOf(ctx)));
                maps.back()->validate(*in);
            }
            parallelFor(0, n, [&](std::size_t s) {
                int first = 0, second = 0;
                double a = 0.0, b = 0.0, uncovered = 1.0;
                auto candidate = [&](int id, double w) {
                    if (w > a) {
                        second = first;
                        b = a;
                        first = id;
                        a = w;
                    } else if (w > b) {
                        second = id;
                        b = w;
                    }
                };
                for (std::size_t k = shares.size(); k-- > 0;) {  // the top layer first
                    const float m = maps[k] ? maps[k]->at(*in, s) : (k == 0 ? 1.0f : 0.0f);
                    const double w = (std::isfinite(m) ? std::clamp(static_cast<double>(m), 0.0, 1.0) : 0.0) * uncovered;
                    uncovered -= w;
                    candidate(shares[k].first, w);
                }
                // What no layer covers grows none (design 0): a soft edge thins the feathers out.
                candidate(0, std::max(uncovered, 0.0));
                if (!(a > 0.0) || (first == 0 && !(blend > 0.0))) return;  // no layer here: no design
                const double f = b / (a + b);  // 0 (the first alone) to 0.5 (as strong)
                // (Toward no design, 0: a soft edge thins the feathers out, none morphing.)
                const double t = blend > 0.0 && b > 0.0 ? std::clamp((f - (0.5 - 0.5 * blend)) / blend, 0.0, 1.0) : 0.0;
                picks[s] = across(first, second, t, random(s, 0xB1E9Dull));
            }, 4096);
        } else {
            const ScalarField select(params, "select", scalpOf(ctx));
            select.validate(*in);
            parallelFor(0, n, [&](std::size_t s) {
                const float x = select.at(*in, s);
                picks[s] = pickMap(shares, total, std::isfinite(x) ? x : 0.0, blend, random(s, 0xB1E9Dull));
            }, 4096);
        }
    }
    auto channel = [&](const char* name) {
        std::vector<float>* c = out->mutableStrandChannel(name);
        return c ? c : &out->addStrandChannel(name, 0.0f);
    };
    std::vector<float>& designs = *channel(kFeatherDesignChannel);
    for (std::size_t s = 0; s < n; ++s) designs[s] = static_cast<float>(std::max(picks[s].id, 0));
    // The transitions: the other design, and how far each part morphs toward it (with a blend
    // and the part's amount; or to clear an earlier pick's).
    const std::pair<const char*, const char*> parts[] = {{kFeatherMorphShapeChannel, "shapeBlend"},
                                                         {kFeatherMorphPlumageChannel, "plumageBlend"},
                                                         {kFeatherMorphShadingChannel, "shadingBlend"}};
    bool any = in->strandChannel(kFeatherMorphToChannel) != nullptr;
    for (const auto& [name, amountParam] : parts) {
        const double amount = blend > 0.0 ? std::clamp(params.getDouble(amountParam), 0.0, 1.0) : 0.0;
        if (!(amount > 0.0) && !in->strandChannel(name)) continue;
        any = true;
        std::vector<float>& morph = *channel(name);
        for (std::size_t s = 0; s < n; ++s) morph[s] = picks[s].toward > 0 ? static_cast<float>(amount) * picks[s].morph : 0.0f;
    }
    if (any) {
        std::vector<float>& toward = *channel(kFeatherMorphToChannel);
        for (std::size_t s = 0; s < n; ++s) toward[s] = static_cast<float>(std::max(picks[s].toward, 0));
    }
    return StrandsPtr(out);
}

// The pick's params (PickDesign's and a Grow Feathers node's), but its designs.
std::vector<ParamSpec> pickParamSpecs() {
    return {
            notAnimatable({"pickBy", std::string("random"),
                           "random: each shaft's design picked by its ID, by the shares; map: by select; maps: by each "
                           "design's own map (where it grows); channel: the design ID a channel of the shafts holds",
                           "",
                           {"random", "map", "maps", "channel"}}),
            notAnimatable({"select", 0.0,
                           "pickBy map: a 0-1 value per shaft, where it falls among the shares picks its design "
                           "(mappable: a painted map)"})
                .range(0, 1)
                .when("pickBy", {"map"}),
            notAnimatable({"channel", std::string(kFeatherDesignChannel),
                           "pickBy channel: the channel holding each shaft's design ID (rounded; a guide attribute, a "
                           "painted value)"})
                .readsChannel()
                .when("pickBy", {"channel"}),
            notAnimatable({"blend", 0.0,
                           "How wide the change from one design to the next (map: of select's 0-1; maps: where two "
                           "designs' maps overlap, 1 the whole overlap; channel: of the way from one ID to the next, "
                           "a painted 1.5 halfway). Within it the shafts mix the two and their drawn shapes morph "
                           "from one to the other (0: a sharp border)"})
                .range(0, 1)
                .when("pickBy", {"map", "maps", "channel"}),
            notAnimatable({"shapeBlend", 1.0,
                           "How far a transition morphs the feathers' drawn shapes toward the other design's (0: "
                           "each keeps its own)"})
                .range(0, 1)
                .when("pickBy", {"map", "maps", "channel"}),
            notAnimatable({"plumageBlend", 1.0,
                           "How far a transition morphs the feathers' plumage toward the other design's: its vane's "
                           "barbs (how many, how long, their angle and curl, the down) (0: each keeps its own)"})
                .range(0, 1)
                .when("pickBy", {"map", "maps", "channel"}),
            notAnimatable({"shadingBlend", 1.0,
                           "How far a transition mixes the feathers' shading with the other design's: the channels "
                           "its color nodes write (color, melanin, roughness...) (0: each keeps its own)"})
                .range(0, 1)
                .when("pickBy", {"map", "maps", "channel"}),
            notAnimatable({"seed", std::int64_t{0}, "Random seed"}).adv(),
    };
}

class PickDesignOp : public Operator {
public:
    std::string typeName() const override { return op::kPickDesign; }
    std::string category() const override { return "feathers"; }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Strands}; }
    std::vector<ChannelWrite> channelWrites() const override {
        return {{kFeatherDesignChannel, ""},
                {kFeatherMorphToChannel, ""},
                {kFeatherMorphShapeChannel, ""},
                {kFeatherMorphPlumageChannel, ""},
                {kFeatherMorphShadingChannel, ""}};
    }
    std::vector<ParamSpec> paramSpecs() const override {
        std::vector<ParamSpec> specs = pickParamSpecs();
        specs.insert(specs.begin() + 1, notAnimatable({"designs", std::string("1:1"),
                           "The designs to pick from and their shares, id:share each (1:3 2:1: design 1 on three "
                           "shafts of four)"})
                .when("pickBy", {"random", "map", "maps"}));
        return specs;
    }

    // pickBy maps: one map a design, map<id> (where design id grows), as many as `designs` has.
    std::vector<ParamSpec> extraParamSpecs() const override {
        std::vector<ParamSpec> out;
        std::vector<std::pair<int, double>> shares;
        try {
            shares = parseDesignWeights(params().getString("designs"));
        } catch (const GraphError&) {
            return out;
        }
        for (std::size_t k = 0; k < shares.size(); ++k) {
            const int id = shares[k].first;
            out.push_back(notAnimatable({designMapParam(id), k == 0 ? 1.0 : 0.0,
                                         "pickBy maps: where design " + std::to_string(id) +
                                             " grows, 0-1 per shaft (mappable: a painted map, white where it grows). "
                                             "The designs are layers in their order, the last on top: each covers the "
                                             "ones under it where its map is white (the first, the base, everywhere "
                                             "unless painted); where two meet, blend mixes and morphs them"})
                              .range(0, 1)
                              .when("pickBy", {"maps"}));
        }
        return out;
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        std::vector<std::pair<int, double>> shares;
        if (params().getString("pickBy") != "channel") {
            try {
                shares = parseDesignWeights(params().getString("designs"));
            } catch (const GraphError& e) {
                throw GraphError(std::string("PickDesign: ") + e.what());
            }
        }
        return pickDesigns(params(), shares, ctx, curvesOf(inputs, op::kPickDesign), op::kPickDesign);
    }
};

class KeepDesignOp : public Operator {
public:
    std::string typeName() const override { return op::kKeepDesign; }
    std::string category() const override { return "feathers"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Strands}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {notAnimatable({"id", std::int64_t{1}, "The design whose shafts it keeps: their featherDesign (PickDesign's)"})
                    .range(1, 1 << 20)
                    .soft(1, 16),
                notAnimatable({"keep", std::string("design"),
                               "design: the shafts (and anything grown off them) of design id; shading: the "
                               "strands whose shading morphs toward design id on a transition "
                               "(featherMorphTo, featherMorphShading), for its shading to be mixed in",
                               "",
                               {"design", "shading"}})
                    .adv(),
                notAnimatable({"strip", std::string(""),
                               "keep shading: the channels taken off the strands kept (their own shading's), "
                               "space-separated"})
                    .adv()
                    .when("keep", {"shading"})};
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = curvesOf(inputs, op::kKeepDesign);
        const auto id = static_cast<float>(params().getInt("id"));
        if (params().getString("keep") == "shading") {
            const std::vector<float>* to = in->strandChannel(kFeatherMorphToChannel);
            const std::vector<float>* by = in->strandChannel(kFeatherMorphShadingChannel);
            std::vector<std::size_t> kept;
            for (std::size_t s = 0; to && by && s < in->strandCount(); ++s) {
                if (std::round((*to)[s]) == id && (*by)[s] > 0.0f) kept.push_back(s);
            }
            auto out = std::make_shared<StrandSet>(in->subset(kept));
            std::istringstream names(params().getString("strip"));
            for (std::string name; names >> name;) {
                out->removeStrandChannel(name);
                out->removePointChannel(name);
            }
            return StrandsPtr(out);
        }
        const std::vector<float>* designs = in->strandChannel(kFeatherDesignChannel);
        if (!designs) {
            if (in->strandCount() > 0) ctx.note("No featherDesign channel (a PickDesign before it gives one): nothing kept");
            return StrandsPtr(std::make_shared<StrandSet>(in->subset({})));
        }
        std::vector<std::size_t> kept;
        for (std::size_t s = 0; s < in->strandCount(); ++s) {
            if (std::round((*designs)[s]) == id) kept.push_back(s);
        }
        if (kept.size() == in->strandCount()) return in;
        return StrandsPtr(std::make_shared<StrandSet>(in->subset(kept)));
    }
};

// The feathers on a transition given the other design's shading: each strand whose shading morphs
// toward design id (featherMorphTo, featherMorphShading) mixed that far toward its own strand (by
// ID) in `shading` (the same strands through that design's color nodes, KeepDesign keep shading).
// A look one side lacks is the default look (as a Merge gives it).
class BlendShadingOp : public Operator {
public:
    std::string typeName() const override { return op::kBlendShading; }
    std::string category() const override { return "feathers"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Strands}, {"shading", PortType::Strands}}; }
    PortSpec output() const override { return {"out", PortType::Strands}; }
    bool carriesChannels(std::size_t) const override { return true; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {notAnimatable({"id", std::int64_t{1}, "The design whose shading `shading` carries"}).range(1, 1 << 20).soft(1, 16)};
    }

    Value evaluate(const EvalContext&, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = curvesOf(inputs, op::kBlendShading);
        const StrandsPtr shading = inputs.size() > 1 ? valueAs<StrandsPtr>(inputs[1]) : nullptr;
        const std::vector<float>* to = in->strandChannel(kFeatherMorphToChannel);
        const std::vector<float>* by = in->strandChannel(kFeatherMorphShadingChannel);
        const auto id = static_cast<float>(params().getInt("id"));
        if (!shading || shading->strandCount() == 0 || !to || !by) return in;
        // Both sides' looks whole (a side's missing one its default), the shading's after the strands'.
        StrandSet merged(*in);
        merged.append(*shading);
        fillMissingLook(*in, *shading, merged);
        const std::size_t n = in->strandCount();
        std::unordered_map<StrandId, std::size_t> look;
        for (std::size_t j = 0; j < shading->strandCount(); ++j) look.emplace(shading->ids()[j], n + j);
        const std::vector<std::string> strandNames = merged.strandChannelNames(), pointNames = merged.pointChannelNames();
        for (std::size_t s = 0; s < n; ++s) {
            const float w = std::clamp((*by)[s], 0.0f, 1.0f);
            if (std::round((*to)[s]) != id || !(w > 0.0f)) continue;
            const auto other = look.find(in->ids()[s]);
            if (other == look.end()) continue;
            const std::size_t j = other->second;
            for (const std::string& name : strandNames) {
                if (name == kFeatherMorphToChannel || name == kFeatherMorphShadingChannel) continue;
                std::vector<float>& v = *merged.mutableStrandChannel(name);
                v[s] += w * (v[j] - v[s]);
            }
            const std::size_t count = merged.strandPointCount(s);
            if (merged.strandPointCount(j) != count) continue;
            const std::size_t a = merged.strandBegin(s), b = merged.strandBegin(j);
            for (const std::string& name : pointNames) {
                std::vector<float>& v = *merged.mutablePointChannel(name);
                for (std::size_t i = 0; i < count; ++i) v[a + i] += w * (v[b + i] - v[a + i]);
            }
        }
        std::vector<std::size_t> own(n);
        for (std::size_t s = 0; s < n; ++s) own[s] = s;
        return StrandsPtr(std::make_shared<StrandSet>(merged.subset(own)));
    }
};


class GrowFeathersOp : public Operator {
public:
    std::string typeName() const override { return op::kGrowFeathers; }
    std::string category() const override { return "feathers"; }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }
    std::vector<PortSpec> inputs() const override {
        std::vector<PortSpec> out{{"shafts", PortType::Curves}};
        for (int id = 1; id <= designCount(); ++id) out.push_back({designInput(id), PortType::FeatherDesign, true});
        return out;
    }
    PortSpec output() const override { return {"out", PortType::Strands}; }
    std::vector<ChannelWrite> channelWrites() const override {
        return {{kFeatherDesignChannel, ""},
                {kFeatherMorphToChannel, ""},
                {kFeatherMorphShapeChannel, ""},
                {kFeatherMorphPlumageChannel, ""},
                {kFeatherMorphShadingChannel, ""}};
    }
    std::vector<ParamSpec> paramSpecs() const override {
        std::vector<ParamSpec> specs = pickParamSpecs();
        specs.insert(specs.begin(), notAnimatable({"designs", std::int64_t{2},
                                                   "How many designs it grows: one design input each (design1, "
                                                   "design2...), a Feather Design node wired into each"})
                                        .range(1, kMaxFeatherDesigns)
                                        .soft(1, 8)
                                        .noInput());
        return specs;
    }
    // Each design's share (pickBy random and map) and map (pickBy maps), as many as its inputs.
    std::vector<ParamSpec> extraParamSpecs() const override {
        std::vector<ParamSpec> out;
        for (int id = 1; id <= designCount(); ++id) {
            out.push_back(notAnimatable({designShareParam(id), 1.0,
                                         "Design " + std::to_string(id) + "'s share of the shafts (pickBy random: of "
                                         "every shaft; map: of select's 0-1)"})
                              .range(0, 1000)
                              .soft(0, 10)
                              .when("pickBy", {"random", "map"}));
            out.push_back(notAnimatable({designMapParam(id), id == 1 ? 1.0 : 0.0,
                                         "pickBy maps: where design " + std::to_string(id) +
                                             " grows, 0-1 per shaft (mappable: a painted map, white where it grows, in "
                                             "a Map node wired in). The designs are layers in their order, the last on top: each "
                                             "covers the ones under it where its map is white (the first, the base, "
                                             "everywhere unless painted); where two meet, blend mixes and morphs them"})
                              .range(0, 1)
                              .when("pickBy", {"maps"}));
        }
        return out;
    }

    // The inner growth's salts (its designs' maps' files, their context), as a Compound's.
    std::uint64_t cacheSalt() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return grow_ ? grow_->cacheSalt() : 0;
    }
    std::uint64_t contextSalt(const EvalContext& ctx) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return grow_ ? grow_->contextSalt(ctx) : 0;
    }
    void adoptKeptWork(const Operator& previous) override {
        const auto* other = dynamic_cast<const GrowFeathersOp*>(&previous);
        if (!other || other == this) return;
        std::scoped_lock lock(mutex_, other->mutex_);
        if (!grow_ && other->grow_) {
            growText_ = other->growText_;
            grow_ = operatorFromJson(op::kCompound, growText_);
            grow_->adoptKeptWork(*other->grow_);
        }
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr shafts = curvesOf(inputs, op::kGrowFeathers);
        // The designs wired in, each by its input's number.
        const std::string pickBy = params().getString("pickBy");
        std::vector<FeatherDesignSlot> designs;
        std::vector<std::pair<int, double>> shares;
        for (int id = 1; id <= designCount() && static_cast<std::size_t>(id) < inputs.size(); ++id) {
            const FeatherDesignPtr design = valueAs<FeatherDesignPtr>(inputs[static_cast<std::size_t>(id)]);
            if (!design) continue;
            FeatherDesignSlot slot;
            slot.name = designInput(id);
            slot.id = id;
            slot.params = design->params;
            designs.push_back(std::move(slot));
            const double share = params().getDouble(designShareParam(id), 1.0);
            shares.emplace_back(id, pickBy == "maps" ? 1.0 : std::max(share, 0.0));  // (maps: the maps decide)
        }
        if (designs.empty()) {
            ctx.note("No Feather Design wired in: no feathers grow");
            return StrandsPtr(std::make_shared<StrandSet>());
        }
        const StrandsPtr picked = pickDesigns(params(), shares, ctx, shafts, op::kGrowFeathers);
        // Each design's chain on its own shafts (featherGrowParams), made again when a design changes
        // (its inner nodes' results carried over: only what changed runs again).
        std::lock_guard<std::mutex> lock(mutex_);
        const std::string text = featherGrowParams(designs);
        if (text != growText_ || !grow_) {
            std::unique_ptr<Operator> made = operatorFromJson(op::kCompound, text);
            if (grow_) made->adoptKeptWork(*grow_);
            grow_ = std::move(made);
            growText_ = text;
        }
        grow_->setNodePath(nodePath());
        return grow_->evaluate(ctx, {Value(picked)});
    }

private:
    int designCount() const {
        return static_cast<int>(std::clamp<std::int64_t>(params().getInt("designs"), 1, kMaxFeatherDesigns));
    }

    mutable std::mutex mutex_;
    mutable std::string growText_;               // the inner growth's params (featherGrowParams)
    mutable std::unique_ptr<Operator> grow_;     // that Compound
};
}  // namespace

void registerBlendShadingOperator(OperatorRegistry& registry) {
    registry.registerType(op::kBlendShading,
                          {"feathers", "Mixes another feather design's shading into the feathers on a transition toward it.",
                           "feather design shading blend transition"},
                          [] { return std::make_unique<BlendShadingOp>(); });
}

void registerPickDesignOperator(OperatorRegistry& registry) {
    registry.registerType(op::kPickDesign,
                          {"feathers", "Gives every shaft the design it grows (featherDesign): by shares, a map or a channel.",
                           "feather design id pick share"},
                          [] { return std::make_unique<PickDesignOp>(); });
}

void registerKeepDesignOperator(OperatorRegistry& registry) {
    registry.registerType(op::kKeepDesign,
                          {"feathers", "Keeps the shafts of one feather design (their featherDesign), for its chain.",
                           "feather design id filter"},
                          [] { return std::make_unique<KeepDesignOp>(); });
}

void registerGrowFeathersOperator(OperatorRegistry& registry) {
    registry.registerType(op::kGrowFeathers,
                          {"feathers",
                           "Grows feathers on shafts: each shaft one of the Feather Design nodes wired in, picked by shares, "
                           "their maps or a channel, morphing across the transitions between them.",
                           "feather design grow shaft plumage blend transition map"},
                          [] { return std::make_unique<GrowFeathersOp>(); });
}

}  // namespace groomlab
