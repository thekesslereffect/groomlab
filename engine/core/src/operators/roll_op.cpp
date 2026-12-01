// SPDX-License-Identifier: Apache-2.0
// Roll: rolls the end of each strand into a flat curl about an axis across it: pin curls, ends
// flipped under or out (a bob's, a flip), rag-rolled tips. The last `length` of the strand winds
// around a circle of `radius`, tightening by `tighten` toward the tip (a spiral, so its turns do not
// lie on each other), toward the scalp (`under`), away from it (`out`) or toward a direction. Each
// segment keeps its length and its own shape (a wave or a Curl before the Roll turns with it): the
// strand is rebuilt from where the roll starts, each segment turned about the axis by the angle the
// roll has reached at its middle (its arc over the radius there, integrated). Pure Curl's job is a
// helix around the strand; this one winds the strand itself.

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/random.h"
#include "internal.h"

namespace groomlab {

namespace {

// v turned about the unit axis k by `angle` (Rodrigues).
Vec3f turnedAbout(const Vec3f& v, const Vec3f& k, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return v * c + k.cross(v) * s + k * (k.dot(v) * (1.0f - c));
}

class RollOp : public Operator {
public:
    std::string typeName() const override { return op::kRoll; }
    std::string category() const override { return "look"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }

    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"length", 5.0, "How much of each strand rolls up, from its tip, scene units (mappable; at most the "
                                     "strand: a strand shorter rolls whole)",
                      "length"}
                .atLeast(0)
                .soft(0, 20),
            ParamSpec{"radius", 1.5, "The roll's radius where it starts, scene units (mappable): a roll of length 2 pi "
                                     "radius makes one turn",
                      "length"}
                .atLeast(1e-4)
                .soft(0.1, 5),
            ParamSpec{"tighten", 0.3, "How much the radius shrinks toward the tip, 0-1 (0: a circle, each turn on the "
                                      "last; 0.5: half as wide at the tip)",
                      "fraction"}
                .range(0, 0.95),
            {"way", std::string("under"),
             "Which way the ends roll: under, toward the scalp (a bob's ends turned under); out, away from it (a "
             "flip); direction, toward the direction below", "", {"under", "out", "direction"}},
            ParamSpec{"direction", Vec3f{0.0f, 0.0f, 1.0f}, "Way direction: where the ends roll toward (world space)"}
                .world()
                .when("way", {"direction"}),
            ParamSpec{"randomness", 0.0, "Each strand's length and radius up to this share less, at random (mappable)", "fraction"}
                .range(0, 1),
            notAnimatable({"seed", std::int64_t{0}, "Random seed"}).adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = requireStrands(inputs, op::kRoll);
        const ScalpMesh* scalp = scalpOf(ctx);
        const ScalarField lengthField(params(), "length", scalp), radiusField(params(), "radius", scalp),
            randomField(params(), "randomness", scalp);
        for (const ScalarField* f : {&lengthField, &radiusField, &randomField}) f->validate(*in);
        const float tighten = std::clamp(static_cast<float>(params().getDouble("tighten")), 0.0f, 0.95f);
        const std::string way = params().getString("way");
        const Vec3f direction = params().getVec3("direction");
        const auto seed = static_cast<std::uint64_t>(params().getInt("seed"));

        auto out = std::make_shared<StrandSet>(*in);
        out->mutablePositions();
        parallelFor(0, out->strandCount(), [&](std::size_t s) {
            const std::size_t n = in->strandPointCount(s);
            if (n < 2) return;
            const Vec3f* from = in->strandPoints(s);
            Vec3f* points = out->strandPoints(s);
            // Its arc lengths, and how much of it rolls (at random, up to `randomness` less).
            std::vector<float> arc(n, 0.0f);
            for (std::size_t i = 1; i < n; ++i) arc[i] = arc[i - 1] + (from[i] - from[i - 1]).length();
            const float total = arc[n - 1];
            const float random = std::clamp(randomField.at(*in, s), 0.0f, 1.0f);
            const float less = random > 0.0f ? 1.0f - random * unitFloat(hashCombine(in->ids()[s], seed ^ 0x2011ull)) : 1.0f;
            const float rolled = std::min(std::max(lengthField.at(*in, s), 0.0f) * less, total);
            const float radius = std::max(radiusField.at(*in, s), 1e-6f) * less;
            if (!(rolled > 0.0f) || !(total > 0.0f)) return;
            const float start = total - rolled;
            // The strand's way where the roll starts, and the axis it rolls about: across it, so it
            // turns toward the scalp (under), away (out) or the direction, each laid across the way.
            std::size_t j = 1;
            while (j + 1 < n && arc[j] <= start) ++j;
            Vec3f t = from[j] - from[j - 1];
            if (!(t.length() > 0.0f)) return;
            t = t.normalized();
            const StrandRoot& root = in->roots()[s];
            const Vec3f normal = scalp && scalp->contains(root) ? scalp->normal(root) : Vec3f{0.0f, 1.0f, 0.0f};
            Vec3f toward = way == "under" ? normal * -1.0f : way == "out" ? normal : direction;
            toward = toward - t * t.dot(toward);
            if (!(toward.length() > 1e-6f)) {  // (along the strand: any way across it)
                toward = std::fabs(t.x) < 0.9f ? Vec3f{1.0f, 0.0f, 0.0f} : Vec3f{0.0f, 1.0f, 0.0f};
                toward = toward - t * t.dot(toward);
            }
            const Vec3f axis = t.cross(toward.normalized()).normalized();
            // The angle reached a along the roll: the integral of 1 / r, r shrinking linearly from
            // the radius to (1 - tighten) of it at the tip.
            auto angleAt = [&](float a) {
                a = std::clamp(a, 0.0f, rolled);
                if (!(tighten > 0.0f)) return a / radius;
                return -(rolled / (radius * tighten)) * std::log(1.0f - tighten * a / rolled);
            };
            // Rebuilt from the roll's start, each segment its length and shape, turned there.
            for (std::size_t i = j; i < n; ++i) {
                // (The segment the roll starts in: by the middle of its part past the start.)
                const float middle = 0.5f * (std::max(arc[i - 1], start) + arc[i]) - start;
                points[i] = points[i - 1] + turnedAbout(from[i] - from[i - 1], axis, angleAt(middle));
            }
        });
        return StrandsPtr(out);
    }
};

}  // namespace

void registerRollOperator(OperatorRegistry& registry) {
    registry.registerType(op::kRoll,
                          {"look", "Rolls the end of each strand into a flat curl: pin curls, ends turned under or flipped out.",
                           "pin curl flip roller rag tips under bob"},
                          [] { return std::make_unique<RollOp>(); });
}

}  // namespace groomlab
