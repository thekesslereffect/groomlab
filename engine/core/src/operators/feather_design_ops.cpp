// SPDX-License-Identifier: Apache-2.0
// Feather designs (feather_designs.h, issue 178): PickDesign gives every shaft the ID of the design
// it grows (featherDesign), KeepDesign passes on the shafts of one design. A Feather Designs
// compound wires them before each design's chain; they work as plain nodes anywhere too.

#include <algorithm>
#include <cmath>
#include <memory>

#include "groomlab/feather_designs.h"
#include "groomlab/field.h"
#include "groomlab/graph.h"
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

class PickDesignOp : public Operator {
public:
    std::string typeName() const override { return op::kPickDesign; }
    std::string category() const override { return "feathers"; }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Strands}; }
    std::vector<ChannelWrite> channelWrites() const override {
        return {{kFeatherDesignChannel, ""}, {kFeatherMorphToChannel, ""}, {kFeatherMorphChannel, ""}};
    }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            notAnimatable({"pickBy", std::string("random"),
                           "random: each shaft's design picked by its ID, by the shares; map: by select; channel: the "
                           "design ID a channel of the shafts holds",
                           "",
                           {"random", "map", "channel"}}),
            notAnimatable({"designs", std::string("1:1"),
                           "The designs to pick from and their shares, id:share each (1:3 2:1: design 1 on three "
                           "shafts of four)"})
                .when("pickBy", {"random", "map"}),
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
                           "How wide the change from one design to the next (map: of select's 0-1; channel: of the "
                           "way from one ID to the next, a painted 1.5 halfway). Within it the shafts mix the two "
                           "and their drawn shapes morph from one to the other (0: a sharp border)"})
                .range(0, 1)
                .when("pickBy", {"map", "channel"}),
            notAnimatable({"seed", std::int64_t{0}, "Random seed"}).adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = curvesOf(inputs, op::kPickDesign);
        const std::string pickBy = params().getString("pickBy");
        auto out = std::make_shared<StrandSet>(*in);
        const std::size_t n = in->strandCount();
        const double blend = std::clamp(params().getDouble("blend"), 0.0, 1.0);
        const auto seed = static_cast<std::uint64_t>(params().getInt("seed"));
        const std::vector<StrandId>& ids = in->ids();
        // Each shaft's own random (its design's pick, and its side of a transition).
        auto random = [&](std::size_t s, std::uint64_t salt) { return unitFloat(hashCombine(ids[s], seed ^ salt)); };
        std::vector<Pick> picks(n);
        if (pickBy == "channel") {
            const std::string name = params().getString("channel");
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
            if (pickBy != "random" && pickBy != "map") throw GraphError("PickDesign: pickBy must be random, map or channel");
            std::vector<std::pair<int, double>> shares;
            try {
                shares = parseDesignWeights(params().getString("designs"));
            } catch (const GraphError& e) {
                throw GraphError(std::string("PickDesign: ") + e.what());
            }
            double total = 0.0;
            for (const auto& [id, weight] : shares) total += weight;
            if (!(total > 0.0)) ctx.note("No design has a share: none grows");
            if (pickBy == "random") {
                parallelFor(0, n, [&](std::size_t s) { picks[s].id = pickShare(shares, total, random(s, 0xDE5161ull)); }, 4096);
            } else {
                const ScalarField select(params(), "select", scalpOf(ctx));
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
        // The transitions (with a blend, or to clear an earlier pick's).
        if (blend > 0.0 || in->strandChannel(kFeatherMorphToChannel) || in->strandChannel(kFeatherMorphChannel)) {
            std::vector<float>& toward = *channel(kFeatherMorphToChannel);
            std::vector<float>& morph = *channel(kFeatherMorphChannel);
            for (std::size_t s = 0; s < n; ++s) {
                toward[s] = static_cast<float>(std::max(picks[s].toward, 0));
                morph[s] = picks[s].toward > 0 ? picks[s].morph : 0.0f;
            }
        }
        return StrandsPtr(out);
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
                    .soft(1, 16)};
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = curvesOf(inputs, op::kKeepDesign);
        const auto id = static_cast<float>(params().getInt("id"));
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

}  // namespace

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

}  // namespace groomlab
