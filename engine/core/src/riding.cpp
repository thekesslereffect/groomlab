// SPDX-License-Identifier: Apache-2.0
// Strands grown along others (Scatter Along) through the nodes after it: kept on the strands they
// grow on, whatever moves those (strand_links.h).

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/strand_links.h"
#include "operators/incremental.h"
#include "operators/internal.h"

namespace groomlab {
namespace {

bool sameLayout(const StrandSet& a, const StrandSet& b) {
    return a.strandCount() == b.strandCount() && a.pointCount() == b.pointCount() && a.ids() == b.ids() && a.offsets() == b.offsets();
}

// `made` mixed back toward `in` by the node's affect, when it has one.
StrandsPtr affected(const Operator& op, const EvalContext& ctx, const StrandsPtr& in, const StrandsPtr& made, bool masked) {
    if (!masked || made == in) return made;
    return applyAffect(*in, made, ScalarField(op.params(), kAffectParam, scalpOf(ctx)));
}

// A level at a time (Riding::Force): the level's strands alone, where their parents went, through the
// node. Null when the node makes other strands of them.
StrandsPtr pushedByLevels(const Operator& op, const EvalContext& ctx, std::vector<Value> inputs, const StrandsPtr& in,
                          const StrandLinks& links, bool masked) {
    auto out = std::make_shared<StrandSet>(*in);
    std::vector<Vec3f> carried(in->pointCount());
    bool moved = false;
    for (std::size_t l = 0; l < links.levels.size(); ++l) {
        const std::vector<std::uint32_t>& level = links.levels[l];
        if (level.empty()) continue;
        auto part = std::make_shared<StrandSet>(in->subset({level.begin(), level.end()}));
        if (l > 0 && moved) {
            rideParents(links, level, *in, *out, *in, Riding::Force, carried.data());
            std::vector<Vec3f>& points = part->mutablePositions();
            for (std::size_t k = 0; k < level.size(); ++k) {
                std::copy_n(carried.data() + in->strandBegin(level[k]), part->strandPointCount(k), points.data() + part->strandBegin(k));
            }
        }
        const StrandsPtr came = part;
        inputs[0] = came;
        StrandsPtr made = valueAs<StrandsPtr>(op.evaluate(ctx, inputs));
        if (!made || !sameLayout(*came, *made)) return nullptr;
        made = affected(op, ctx, came, made, masked);
        if (made == came && !(l > 0 && moved)) continue;
        // (What moved its root moved it off its parent: back.)
        if (l > 0 && made != came) {
            auto pinned = std::make_shared<StrandSet>(*made);
            std::vector<Vec3f>& points = pinned->mutablePositions();
            for (std::size_t k = 0; k < level.size(); ++k) {
                const std::size_t begin = pinned->strandBegin(k), n = pinned->strandPointCount(k);
                if (n == 0) continue;
                const Vec3f back = came->strandPoints(k)[0] - points[begin];
                if (back == Vec3f{}) continue;
                for (std::size_t i = 0; i < n; ++i) points[begin + i] += back;
            }
            made = pinned;
        }
        for (const std::string& name : made->strandChannelNames()) {
            if (!out->strandChannel(name)) out->addStrandChannel(name, made->strandChannelDefault(name));
        }
        for (const std::string& name : made->pointChannelNames()) {
            if (!out->pointChannel(name)) out->addPointChannel(name, made->pointChannelDefault(name));
        }
        writeStrands(*out, *made, level);
        moved = true;
    }
    return moved ? StrandsPtr(out) : in;
}

}  // namespace

bool ridesOnParents(const Operator& op, const std::vector<Value>& inputs) {
    if (ridingOf(op.typeName()) == Riding::None || inputs.empty()) return false;
    const StrandsPtr in = valueAs<StrandsPtr>(inputs[0]);
    return in && hasStrandLinks(*in);
}

StrandsPtr evaluateRiding(const Operator& op, const EvalContext& ctx, const std::vector<Value>& inputs, bool masked) {
    const StrandsPtr in = valueAs<StrandsPtr>(inputs[0]);
    const Riding riding = ridingOf(op.typeName());
    const StrandLinks links = strandLinks(*in);
    if (riding == Riding::Force && links.any()) {
        if (StrandsPtr out = pushedByLevels(op, ctx, inputs, in, links, masked)) return out;
    }
    const StrandsPtr made = valueAs<StrandsPtr>(op.evaluate(ctx, inputs));
    if (!made || made == in) return made;
    const StrandsPtr mixed = affected(op, ctx, in, made, masked);
    if (!mixed || !sameLayout(*in, *made)) {
        if (!mixed) ctx.note("affect is not applied: this node changes how many strands or points there are");
        return made;
    }
    StrandsPtr result = mixed;
    if (links.any() && riding != Riding::Force && &mixed->positions() != &in->positions()) {
        // (Each level after the one it grows on: `out` holds where those went.)
        auto out = std::make_shared<StrandSet>(*mixed);
        Vec3f* points = out->mutablePositions().data();
        for (std::size_t l = 1; l < links.levels.size(); ++l) rideParents(links, links.levels[l], *in, *out, *mixed, riding, points);
        result = out;
    }
    if (result != made) op.resultMixed(made, result);
    return result;
}

}  // namespace groomlab
