// SPDX-License-Identifier: Apache-2.0
// Scatter Along: grows new strands along the strands (or guides) it is fed, their parents: fuzz on
// locks, twigs on a branch, needles, frayed yarn. Scatter's counterpart, with strands for a scalp.
// The new strands are plain hair (Propagate grows feathers: barbs in a vane, in their own order).
//
// Stability: a parent's k-th strand always has the same ID and, whatever the count, the same spot, so a
// higher count only adds strands. Its even spot is the k-th term of a golden ratio sequence (every
// prefix of it spreads evenly along the parent), moved up to `randomness` of the parent's length either way and
// reflected at the ends, which keeps the spread even at every randomness. Spots are laid out by the
// parent's `densityProfile` summed from tMin to tMax.
//
// How many, times `amount` (a map of where on the groom they grow): `count` on each parent (the same on every frame, however the parents move), or with
// countBy length `density` per unit of the parent's length. That length is the one now, so parents
// that stretch would gain and lose strands from frame to frame; with the parents at rest on the
// `rest` input (the strands before the motion) the lengths are theirs, matched by ID.
//
// Like a barb, each strand keeps its parent's root on the scalp (maps read at the root sample the
// skin under the parent) and its parent's channels, but for those that say what the parent is in a
// braid, a tube or a feather. parentId and parentU (strand_set.h) say which parent it grows on and
// where; Clump gathers by them, as every strand of one parent shares its root. A parent that grows on
// another strand keeps that in stemId and stemU, so the nodes after a chain of these keep
// each level on the one under it, however they move it (strand_links.h). `group` is the same
// for the nodes after it: a channel 1 on the new strands and 0 on the parents, for their affect.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "groomlab/curve.h"
#include "groomlab/feathers.h"
#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/portable_math.h"
#include "groomlab/random.h"
#include "groomlab/strand_links.h"
#include "incremental.h"
#include "internal.h"
#include "shaft_walker.h"

namespace groomlab {

namespace {

constexpr float kDegrees = 0.0174532925f;
constexpr float kTwoPi = 6.2831853f;
constexpr double kGoldenRatio = 0.6180339887498949;  // its fraction: the even spots' step
constexpr double kMaxPoints = 400.0e6;               // past this, memory runs out (as Scatter's limit)
constexpr std::int64_t kMaxPerParent = 100000;
constexpr std::size_t kProfileSteps = 256;

// What a parent is in a braid, a tube or a feather, which the strands growing on it are not: they
// take these channels' defaults.
bool parentsAlone(const std::string& name) {
    for (const char* c : {"isShaft", kRachisChannel, "braidId", "braidFlat", "braidSection", "braidTail", "braidWoven",
                          "braidPress", "braidIntersection", "tubeId", "tubeU", "tubeV"}) {
        if (name == c) return true;
    }
    return false;
}

// A profile along the parent summed from its root: how much of the strands grow before each place.
class ProfileSum {
public:
    explicit ProfileSum(const Ramp& profile) : sum_(kProfileSteps + 1, 0.0) {
        auto at = [&](std::size_t k) {
            const float v = profile(static_cast<float>(k) / static_cast<float>(kProfileSteps));
            return std::isfinite(v) ? std::max(static_cast<double>(v), 0.0) : 0.0;
        };
        double before = at(0);
        for (std::size_t k = 1; k <= kProfileSteps; ++k) {
            const double here = at(k);
            sum_[k] = sum_[k - 1] + 0.5 * (before + here) / static_cast<double>(kProfileSteps);
            before = here;
        }
    }
    double to(float u) const {
        const double x = std::clamp(static_cast<double>(u), 0.0, 1.0) * static_cast<double>(kProfileSteps);
        const std::size_t k = std::min(static_cast<std::size_t>(x), kProfileSteps - 1);
        return sum_[k] + (sum_[k + 1] - sum_[k]) * (x - static_cast<double>(k));
    }
    // Where along the parent the sum reaches `sum`.
    float placeOf(double sum) const {
        const auto it = std::lower_bound(sum_.begin(), sum_.end(), sum);
        if (it == sum_.begin()) return 0.0f;
        if (it == sum_.end()) return 1.0f;
        const std::size_t k = static_cast<std::size_t>(it - sum_.begin()) - 1;
        const double span = sum_[k + 1] - sum_[k];
        const double f = span > 0.0 ? (sum - sum_[k]) / span : 0.0;
        return static_cast<float>((static_cast<double>(k) + f) / static_cast<double>(kProfileSteps));
    }

private:
    std::vector<double> sum_;
};

// One new strand: its ID, its place along the parent (0 root .. 1 tip) and its length.
struct Child {
    StrandId id = 0;
    float u = 0.0f;
    float length = 0.0f;
};

class ScatterAlongOp : public Operator {
public:
    std::string typeName() const override { return op::kScatterAlong; }
    // Its role in a chain: a look on the strands it takes, not where a look starts (as Scatter), so
    // an inserted preset keeps it. (The menu's category is the registration's: Grow.)
    std::string category() const override { return "look"; }
    std::vector<ChannelWrite> channelWrites() const override {
        std::vector<ChannelWrite> out = Operator::channelWrites();  // the group
        out.push_back({kParentIdChannel, ""});
        out.push_back({kParentUChannel, ""});
        return out;
    }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }
    std::vector<PortSpec> inputs() const override {
        return {{"strands", PortType::Curves}, {"rest", PortType::Curves, true}};
    }
    PortSpec output() const override { return {"out", PortType::Strands}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            notAnimatable({"countBy", std::string("strand"),
                           "strand: count new strands on every parent, the same on every frame; length: density per unit "
                           "of the parent's length, so long parents carry more (parents that stretch: connect them as they "
                           "are before the motion to rest, or the count changes from frame to frame)",
                           "", {"strand", "length"}}),
            notAnimatable({"count", std::int64_t{10}, "New strands on each parent. Raising it only adds strands"})
                .range(0, kMaxPerParent)
                .soft(0, 100)
                .when("countBy", {"strand"}),
            notAnimatable({"density", 1.0, "New strands per unit of the parent's length (mappable, per parent). Raising it "
                                           "only adds strands", "perLength"})
                .atLeast(0)
                .soft(0, 20)
                .when("countBy", {"length"}),
            notAnimatable({"amount", 1.0, "How many of them grow on each parent, 0-1 (mappable, per parent: paint where they "
                                          "grow, or read a group)", "fraction"})
                .range(0, 1),
            ParamSpec{"tMin", 0.0, "Nearest the parent's root they grow, 0 root to 1 tip (mappable, per parent)"}.range(0, 1),
            ParamSpec{"tMax", 1.0, "Nearest the parent's tip they grow (mappable, per parent)"}.range(0, 1),
            ParamSpec{"densityProfile", Ramp::constant(1.0f),
                      "Where along the parent they grow, root to tip: more where it is high, none where it is 0"}
                .adv(),
            ParamSpec{"length", 0.5, "Length of the new strands (mappable, per parent)", "length"}.atLeast(0).soft(0, 5),
            {"lengthProfile", Ramp::constant(1.0f), "Their length along the parent, root to tip (times length)"},
            notAnimatable({"segments", std::int64_t{6}, "Segments per new strand"}).range(1, 256).soft(1, 20),
            ParamSpec{"widthScale", 0.5, "Their width over their parent's where they grow (mappable, per parent). Needs a "
                                         "Width node before this one; one after sets its own", "fraction"}
                .atLeast(0)
                .soft(0, 1),
            ParamSpec{"taper", 0.7, "How much thinner their tips are than their roots: 0 one width, 1 to a point (mappable, "
                                    "per parent)", "fraction"}
                .range(0, 1),
            ParamSpec{"angle", 50.0, "Degrees they lean away from the parent's direction: 0 along it toward its tip, 90 "
                                     "straight out (mappable, per parent)", "angle"}
                .soft(0, 180)
                .in("Direction"),
            ParamSpec{"bend", 0.0, "Degrees each one turns from its root to its tip: up toward the parent's tip, or below 0 "
                                   "back toward its root (mappable, per parent)", "angle"}
                .soft(-180, 180)
                .in("Direction"),
            ParamSpec{"roll", 0.0, "Which way round the parent they grow, degrees: 0 the side away from the skin, 180 the "
                                   "side toward it (mappable, per parent)", "angle"}
                .soft(-180, 180)
                .in("Direction"),
            ParamSpec{"rollRandom", 1.0, "How much of the way round the parent they spread at random about roll: 1 all "
                                         "around, 0 one row (mappable, per parent)", "fraction"}
                .range(0, 1)
                .in("Direction"),
            ParamSpec{"randomness", 1.0, "How random their places along the parent are: 0 evenly spread, 1 at random "
                                         "(mappable, per parent)", "fraction"}
                .range(0, 1)
                .in("Random"),
            ParamSpec{"lengthRandom", 0.3, "Each one up to this share shorter, at random (mappable, per parent)", "fraction"}
                .range(0, 1)
                .in("Random"),
            ParamSpec{"angleRandom", 15.0, "Up to this many degrees more or less angle each, at random (mappable, per parent)",
                      "angle"}
                .atLeast(0)
                .soft(0, 90)
                .in("Random"),
            notAnimatable({"keepStrands", true, "Keep the parents in the output. Off: the new strands alone, to shape and color "
                                                "apart and then Merge with the parents"}),
            ParamSpec{"group", std::string("grown"),
                      "A group of the new strands: a strand channel, 1 on them and 0 on the parents. Set a later node's affect "
                      "to an attribute map of this name and it works on them alone. Empty: none"}
                .writesChannel(),
            notAnimatable({"seed", std::int64_t{0}, "Random seed"}).in("Random").adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = parentsOf(inputs);
        const Growth growth(*this, ctx, inputs, *in);
        const std::size_t count = in->strandCount();
        std::vector<std::uint32_t> all(count);
        for (std::size_t s = 0; s < count; ++s) all[s] = static_cast<std::uint32_t>(s);
        std::vector<std::vector<Child>> plans = growth.plan(*in, all);

        Made made;
        made.planned.resize(count);
        double points = 0.0, children = 0.0;
        for (std::size_t s = 0; s < count; ++s) {
            made.planned[s] = plans[s].size();
            children += static_cast<double>(plans[s].size());
            points += growth.keepStrands ? static_cast<double>(in->strandPointCount(s)) : 0.0;
        }
        const double childPoints = children * static_cast<double>(growth.segments + 1);
        if (children == 0.0 && count > 0) {
            ctx.note("grows no strands: count (or density), amount, length and the profiles above 0 between tMin and tMax grow some");
        }
        // The viewport's point budget: the new strands thinned (by ID, stable) to fit.
        if (ctx.maxPoints > 0.0 && points + childPoints > ctx.maxPoints) {
            made.keep = static_cast<float>(ctx.maxPoints / (points + childPoints));
            thin(plans, made.keep);
        }
        if (points + childPoints * static_cast<double>(made.keep) > kMaxPoints) {
            char message[256];
            std::snprintf(message, sizeof message,
                          "Scatter Along: %.0fM points is more than memory holds: fewer strands (%s), fewer segments or fewer "
                          "parents", (points + childPoints) / 1e6, growth.byLength ? "density" : "count");
            throw GraphError(message);
        }
        // Each parent's number, from its ID: an edit elsewhere renumbers none.
        made.numbers = std::make_shared<const std::vector<float>>(stableGroupNumbers({in->ids().begin(), in->ids().end()}));
        made.first = firstStrands(plans, growth.keepStrands);
        made.widthsSet = in->widthsSet();
        if (children > 0.0 && !made.widthsSet) {
            ctx.note("widthScale and taper do nothing yet: no Width node before this one sets the parents' widths");
        }
        auto out = growth.grow(*in, all, plans, *made.numbers);
        if (growth.keepStrands) out->setInstances(in->instances());  // (they sit on the parents, which stay)
        for (const auto& layer : in->cardLayers()) out->addCardLayer(layer);
        for (const auto& layer : in->featherLayers()) out->addFeatherLayer(layer);
        made.output = out;
        {
            const std::lock_guard<std::mutex> lock(madeMutex_);
            made_ = std::move(made);
        }
        return StrandsPtr(out);
    }

    // A dab moves some parents: their strands are grown again and written over their places in the
    // last result. In full when a parent's strands are other ones than they were (its length by
    // countBy length, a map it reads), or when a param reads more than its own parent.
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        const StrandsPtr in = inputs.empty() ? nullptr : valueAs<StrandsPtr>(inputs[0]);  // (guides: in full)
        const StrandChanges* changes = someStrandsChanged(incremental, 0);
        const StrandsPtr last = valueAs<StrandsPtr>(incremental.previous);
        if (!in || !changes || changes->instancesChanged || !last) return false;
        if (inputs.size() > 1 && inputs[1].index() != 0 && !inputUnchanged(incremental, 1)) return false;
        Made made;
        {
            const std::lock_guard<std::mutex> lock(madeMutex_);
            made = made_;
        }
        if (made.output.lock() != last || made.planned.size() != in->strandCount() || made.widthsSet != in->widthsSet()) return false;
        const Growth growth(*this, ctx, inputs, *in);
        if (!growth.strandLocal()) return false;
        const std::vector<std::uint32_t>& parents = changes->strands;
        std::vector<std::vector<Child>> plans = growth.plan(*in, parents);
        for (std::size_t k = 0; k < parents.size(); ++k) {
            if (plans[k].size() != made.planned[parents[k]]) return false;
        }
        if (made.keep < 1.0f) thin(plans, made.keep);
        std::vector<std::uint32_t> at;  // the places of their strands in the last result
        for (std::size_t k = 0; k < parents.size(); ++k) {
            std::size_t o = made.first[parents[k]];
            const std::size_t end = made.first[parents[k] + 1];
            if (growth.keepStrands) at.push_back(static_cast<std::uint32_t>(o++));
            if (end - o != plans[k].size()) return false;
            for (const Child& c : plans[k]) {
                if (last->ids()[o] != c.id) return false;
                at.push_back(static_cast<std::uint32_t>(o++));
            }
        }
        const auto part = growth.grow(*in, parents, plans, *made.numbers);
        auto result = copyOfLast(last, incremental);
        writeStrands(*result, *part, at);
        made.output = result;
        {
            const std::lock_guard<std::mutex> lock(madeMutex_);
            made_ = std::move(made);
        }
        *out = StrandsPtr(result);
        *changed = StrandChanges::listed(std::move(at));
        return true;
    }

private:
    // The last result (by identity) and how it was laid out: each parent's strands planned, the
    // share of them the point budget kept, where its strands start, and its number.
    struct Made {
        std::weak_ptr<const StrandSet> output;
        std::vector<std::size_t> planned, first;
        std::shared_ptr<const std::vector<float>> numbers;
        float keep = 1.0f;
        bool widthsSet = false;
    };
    mutable std::mutex madeMutex_;
    mutable Made made_;

    // Strands, or guides taken as strands, on input 0.
    static StrandsPtr parentsOf(const std::vector<Value>& inputs) {
        if (!inputs.empty()) {
            if (StrandsPtr s = valueAs<StrandsPtr>(inputs[0])) return s;
            if (GuidesPtr g = valueAs<GuidesPtr>(inputs[0])) return guidesAsStrands(*g);
        }
        throw GraphError("Scatter Along: strands input not connected");
    }

    static void thin(std::vector<std::vector<Child>>& plans, float keep) {
        parallelFor(0, plans.size(), [&](std::size_t k) {
            auto& plan = plans[k];
            plan.erase(std::remove_if(plan.begin(), plan.end(), [&](const Child& c) { return !keepAtDensity(c.id, keep); }), plan.end());
        }, 64);
    }

    // Where each parent's strands start (itself first when kept), and their end.
    static std::vector<std::size_t> firstStrands(const std::vector<std::vector<Child>>& plans, bool keepStrands) {
        std::vector<std::size_t> first(plans.size() + 1, 0);
        for (std::size_t k = 0; k < plans.size(); ++k) first[k + 1] = first[k] + (keepStrands ? 1 : 0) + plans[k].size();
        return first;
    }

    // The node's params, read once for an evaluation, and what they grow on a parent.
    struct Growth {
        const ScalpMesh* scalp;
        ScalarField density, amount, tMin, tMax, length, angle, roll, rollRandom, randomness, lengthRandom, angleRandom,
            widthScale, taper, bend;
        std::string group;  // the channel that marks the new strands (empty: none)
        Ramp lengthProfile;
        ProfileSum places;
        std::size_t count, segments;
        std::uint64_t seed;
        bool byLength, keepStrands;
        bool hasRest = false;
        std::unordered_map<StrandId, float> restLengths;  // countBy length: the parents' at rest

        Growth(const ScatterAlongOp& node, const EvalContext& ctx, const std::vector<Value>& inputs, const StrandSet& in)
            : scalp(scalpOf(ctx)), density(node.params(), "density", scalp),
              amount(node.params(), "amount", scalp), tMin(node.params(), "tMin", scalp),
              tMax(node.params(), "tMax", scalp), length(node.params(), "length", scalp), angle(node.params(), "angle", scalp),
              roll(node.params(), "roll", scalp), rollRandom(node.params(), "rollRandom", scalp),
              randomness(node.params(), "randomness", scalp), lengthRandom(node.params(), "lengthRandom", scalp),
              angleRandom(node.params(), "angleRandom", scalp), widthScale(node.params(), "widthScale", scalp),
              taper(node.params(), "taper", scalp), bend(node.params(), "bend", scalp), group(node.params().getString("group")),
              lengthProfile(node.params().getRamp("lengthProfile")),
              places(node.params().getRamp("densityProfile")), count(static_cast<std::size_t>(node.params().getInt("count"))),
              segments(static_cast<std::size_t>(node.params().getInt("segments"))),
              seed(static_cast<std::uint64_t>(node.params().getInt("seed"))),
              keepStrands(node.params().getBool("keepStrands")) {
            const std::string countBy = node.params().getString("countBy");
            if (countBy != "strand" && countBy != "length") throw GraphError("Scatter Along: countBy must be strand or length");
            byLength = countBy == "length";
            const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
            if (!group.empty() && (std::isdigit(static_cast<unsigned char>(group[0])) || !std::all_of(group.begin(), group.end(), word))) {
                throw GraphError("Scatter Along: '" + group + "' is not a group name (letters, digits and _)");
            }
            for (const ScalarField* f : fields()) f->validate(in);
            if (inputs.size() < 2 || inputs[1].index() == 0) return;
            if (!byLength) {
                ctx.note("rest is connected but not read: only countBy length needs the parents' lengths");
                return;
            }
            hasRest = true;
            StrandsPtr rest = valueAs<StrandsPtr>(inputs[1]);
            if (!rest) {
                if (const GuidesPtr g = valueAs<GuidesPtr>(inputs[1])) rest = guidesAsStrands(*g);
            }
            if (!rest) return;
            restLengths.reserve(rest->strandCount());
            for (std::size_t s = 0; s < rest->strandCount(); ++s) {
                restLengths.emplace(rest->ids()[s], arcLength(rest->strandPoints(s), rest->strandPointCount(s)));
            }
        }

        std::vector<const ScalarField*> fields() const {
            std::vector<const ScalarField*> all = {&amount, &tMin, &tMax, &length, &angle, &roll, &rollRandom, &randomness,
                                                   &lengthRandom, &angleRandom, &widthScale, &taper, &bend};
            if (byLength) all.push_back(&density);
            return all;
        }
        bool strandLocal() const {
            for (const ScalarField* f : fields()) {
                if (!f->strandLocal()) return false;
            }
            return true;
        }
        // Field `f` at parent s, 0 for a value not finite.
        static float read(const ScalarField& f, const StrandSet& in, std::size_t s) {
            const float v = f.at(in, s);
            return std::isfinite(v) ? v : 0.0f;
        }

        // The strands that grow on each of `parents` (indices into `in`), in the order of their IDs' k.
        std::vector<std::vector<Child>> plan(const StrandSet& in, const std::vector<std::uint32_t>& parents) const {
            std::vector<std::vector<Child>> plans(parents.size());
            parallelFor(0, parents.size(), [&](std::size_t p) {
                const std::size_t s = parents[p], n = in.strandPointCount(s);
                if (n < 2) return;
                const float parentLength = arcLength(in.strandPoints(s), n);
                if (!(parentLength > 0.0f) || !std::isfinite(parentLength)) return;
                const float full = read(length, in, s);
                if (!(full > 0.0f)) return;
                const StrandId key = hashCombine(hashCombine(in.ids()[s], 0x5CA7A106ull), seed);
                const float from = std::clamp(read(tMin, in, s), 0.0f, 1.0f);
                const float to = std::max(from, std::clamp(read(tMax, in, s), 0.0f, 1.0f));
                const double low = places.to(from), share = places.to(to) - low;
                const bool oneSpot = !(to > from);  // (tMin at tMax: all of a count grow there, a tassel)
                if (!oneSpot && !(share > 0.0)) return;
                double wanted = static_cast<double>(count);
                if (byLength) {
                    float measured = parentLength;
                    if (hasRest) {
                        const auto it = restLengths.find(in.ids()[s]);
                        if (it != restLengths.end() && std::isfinite(it->second)) measured = it->second;
                    }
                    wanted = std::max(static_cast<double>(read(density, in, s)), 0.0) * static_cast<double>(measured) * share;
                }
                // Rounded up or down by the parent's own chance: the right number over many parents
                // (a whole count stays as it is).
                wanted = wanted * static_cast<double>(std::clamp(read(amount, in, s), 0.0f, 1.0f)) +
                         static_cast<double>(unitFloat(hashCombine(key, 0xC0A7ull)));
                const auto grown = static_cast<std::size_t>(std::min(wanted, static_cast<double>(kMaxPerParent)));
                const float random = std::clamp(read(randomness, in, s), 0.0f, 1.0f);
                const float shorter = std::clamp(read(lengthRandom, in, s), 0.0f, 1.0f);
                const double phase = static_cast<double>(unitFloat(hashCombine(key, 0x9A5Eull)));
                std::vector<Child>& plan = plans[p];
                plan.reserve(grown);
                for (std::size_t k = 0; k < grown; ++k) {
                    Child c;
                    c.id = hashCombine(key, k);
                    const double spiral = phase + static_cast<double>(k) * kGoldenRatio;
                    double x = spiral - std::floor(spiral) + static_cast<double>(random * (2.0f * unitFloat(hashCombine(c.id, 1)) - 1.0f));
                    if (x < 0.0) x = -x;  // reflected at the ends: spread as evenly as the spots it moves
                    if (x > 1.0) x = 2.0 - x;
                    c.u = oneSpot ? from : std::clamp(places.placeOf(low + x * share), from, to);
                    c.length = full * std::max(lengthProfile(c.u), 0.0f) * (1.0f - shorter * unitFloat(hashCombine(c.id, 2)));
                    if (c.length > 0.0f && std::isfinite(c.length)) plan.push_back(c);
                }
            }, 64);
            return plans;
        }

        // The strands of `parents` (with keepStrands each parent, then its new ones), as planned;
        // `numbers`: every parent's of `in`.
        std::shared_ptr<StrandSet> grow(const StrandSet& in, const std::vector<std::uint32_t>& parents,
                                        const std::vector<std::vector<Child>>& plans, const std::vector<float>& numbers) const {
            const std::vector<std::size_t> first = firstStrands(plans, keepStrands);
            std::vector<std::size_t> pointCounts(first.back(), segments + 1);
            if (keepStrands) {
                for (std::size_t p = 0; p < parents.size(); ++p) pointCounts[first[p]] = in.strandPointCount(parents[p]);
            }
            auto out = std::make_shared<StrandSet>();
            struct Copy {
                const std::vector<float>* from;
                std::vector<float>* to;
                bool parentsOnly;
            };
            std::vector<Copy> strandCopies, pointCopies;
            auto own = [&](const std::string& name) { return name == kParentIdChannel || name == kParentUChannel || name == kStemIdChannel ||
                                                              name == kStemUChannel || name == group; };
            const std::vector<std::string> strandNames = in.strandChannelNames(), pointNames = in.pointChannelNames();
            for (const std::string& name : strandNames) {
                if (!own(name)) out->addStrandChannel(name, in.strandChannelDefault(name));
            }
            for (const std::string& name : pointNames) out->addPointChannel(name, in.pointChannelDefault(name));
            out->addStrandChannel(kParentIdChannel, -1.0f);
            out->addStrandChannel(kParentUChannel, -1.0f);
            // Parents that grow on strands of their own (a Scatter Along before this one) keep that.
            const StrandLinks links = strandLinks(in);
            if (links.any()) {
                out->addStrandChannel(kStemIdChannel, -1.0f);
                out->addStrandChannel(kStemUChannel, -1.0f);
            }
            if (!group.empty()) out->addStrandChannel(group, 0.0f);
            out->resize(pointCounts);
            for (const std::string& name : strandNames) {
                if (!own(name)) strandCopies.push_back({in.strandChannel(name), out->mutableStrandChannel(name), parentsAlone(name)});
            }
            for (const std::string& name : pointNames) {
                pointCopies.push_back({in.pointChannel(name), out->mutablePointChannel(name), parentsAlone(name)});
            }
            std::vector<float>& parentIds = *out->mutableStrandChannel(kParentIdChannel);
            std::vector<float>& parentUs = *out->mutableStrandChannel(kParentUChannel);
            std::vector<float>* const stemIds = links.any() ? out->mutableStrandChannel(kStemIdChannel) : nullptr;
            std::vector<float>* const stemUs = links.any() ? out->mutableStrandChannel(kStemUChannel) : nullptr;
            std::vector<float>* const grown = group.empty() ? nullptr : out->mutableStrandChannel(group);
            std::vector<StrandId>& ids = out->mutableIds();
            std::vector<StrandRoot>& roots = out->mutableRoots();
            std::vector<Vec3f>& positions = out->mutablePositions();
            std::vector<float>& widths = out->mutableWidths();
            // (Widths no Width node has set stay so, on the new strands too: hosts draw those at a default.)
            const bool hasWidths = in.widthsSet() && in.widths().size() == in.pointCount();

            parallelFor(0, parents.size(), [&](std::size_t p) {
                const std::size_t s = parents[p], n = in.strandPointCount(s), begin = in.strandBegin(s);
                const Vec3f* points = in.strandPoints(s);
                std::size_t o = first[p];
                if (keepStrands) {
                    ids[o] = in.ids()[s];
                    roots[o] = in.roots()[s];
                    const std::size_t dst = out->strandBegin(o);
                    std::copy_n(points, n, positions.data() + dst);
                    if (hasWidths) std::copy_n(in.widths().data() + begin, n, widths.data() + dst);
                    for (const Copy& c : strandCopies) (*c.to)[o] = (*c.from)[s];
                    for (const Copy& c : pointCopies) std::copy_n(c.from->data() + begin, n, c.to->data() + dst);
                    parentIds[o] = numbers[s];  // (its parentU stays -1: a parent)
                    if (stemIds && links.parent[s] != StrandLinks::kNone) {
                        (*stemIds)[o] = numbers[links.parent[s]];
                        (*stemUs)[o] = links.place[s];
                    }
                    ++o;
                }
                if (plans[p].empty()) return;
                const ShaftWalker walker(points, n, rootUp(scalp, in.roots()[s], points, n));
                const float lean = read(angle, in, s), leanRandom = std::max(read(angleRandom, in, s), 0.0f);
                const float turn = read(roll, in, s) * kDegrees;
                const float around = kTwoPi * std::clamp(read(rollRandom, in, s), 0.0f, 1.0f);
                const float curve = read(bend, in, s) * kDegrees;
                const float thick = std::max(read(widthScale, in, s), 0.0f), thinner = std::clamp(read(taper, in, s), 0.0f, 1.0f);
                for (const Child& child : plans[p]) {
                    ids[o] = child.id;
                    roots[o] = in.roots()[s];
                    const ShaftFrame f = walker.at(child.u);
                    const float theta = (lean + leanRandom * (2.0f * unitFloat(hashCombine(child.id, 3)) - 1.0f)) * kDegrees;
                    const float phi = turn + around * (unitFloat(hashCombine(child.id, 4)) - 0.5f);
                    const Vec3f out1 = f.normal * pm::cos(phi) + f.side * pm::sin(phi);
                    const std::size_t dst = out->strandBegin(o);
                    const auto along = [&](float i) { return i / static_cast<float>(segments); };  // (its share of the length)
                    if (curve == 0.0f) {
                        const Vec3f way = f.tangent * pm::cos(theta) + out1 * pm::sin(theta);
                        for (std::size_t i = 0; i <= segments; ++i) {
                            positions[dst + i] = f.point + way * (child.length * along(static_cast<float>(i)));
                        }
                    } else {  // an arc in the plane it leans in, each segment as long as the next
                        positions[dst] = f.point;
                        const float step = along(child.length);
                        for (std::size_t i = 1; i <= segments; ++i) {
                            const float a = theta - curve * along(static_cast<float>(i) - 0.5f);
                            positions[dst + i] = positions[dst + i - 1] + (f.tangent * pm::cos(a) + out1 * pm::sin(a)) * step;
                        }
                    }
                    // Its parent's width and per-point values where it grows.
                    std::size_t segment = 0;
                    float share = 0.0f;
                    walker.locate(child.u, &segment, &share);
                    auto there = [&](const std::vector<float>& values) {
                        const float a = values[begin + segment], b = values[begin + segment + 1];
                        return a + (b - a) * share;
                    };
                    if (hasWidths) {
                        const float width = there(in.widths()) * thick;
                        for (std::size_t i = 0; i <= segments; ++i) {
                            widths[dst + i] = width * (1.0f - thinner * along(static_cast<float>(i)));
                        }
                    }
                    for (const Copy& c : strandCopies) {
                        if (!c.parentsOnly) (*c.to)[o] = (*c.from)[s];
                    }
                    for (const Copy& c : pointCopies) {
                        if (!c.parentsOnly) std::fill_n(c.to->data() + dst, segments + 1, there(*c.from));
                    }
                    parentIds[o] = numbers[s];
                    parentUs[o] = child.u;
                    if (grown) (*grown)[o] = 1.0f;
                    ++o;
                }
            }, 16);
            return out;
        }
    };
};

}  // namespace

void registerScatterAlongOperator(OperatorRegistry& registry) {
    registry.registerType(op::kScatterAlong,
                          {"grow", "Grows new strands along strands: fuzz on locks, twigs on branches, needles, frayed yarn.",
                           "strands from strands on curves branch twigs fuzz needles fray along"},
                          [] { return std::make_unique<ScatterAlongOp>(); });
}

}  // namespace groomlab
