// SPDX-License-Identifier: Apache-2.0
// Roll: rolls the end of each strand into a flat curl about an axis across it: pin curls, ends
// flipped under or out (a bob's, a flip), rag-rolled tips. The last `length` of the strand winds
// around a circle of `radius`, tightening by `tighten` toward the tip (a spiral, so its turns do not
// lie on each other), toward the scalp (`under`), away from it (`out`) or toward a direction. Each
// segment keeps its length and its own shape (a wave or a Curl before the Roll turns with it): the
// strand is rebuilt from where the roll starts, each segment turned about the axis by the angle the
// roll has reached at its middle (its arc over the radius there, integrated). Curl's job is a
// helix around the strand; this one winds the strand itself. The roll is look.slang's RollCS, the
// GPU preview's own, run on the CPU engine (look_cpu.h).

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/look/look_cpu.h"
#include "groomlab/operators.h"
#include "internal.h"

namespace groomlab {

namespace {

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
        for (const char* name : {"length", "radius", "randomness"}) ScalarField(params(), name, scalp).validate(*in);
        // look.slang's RollCS (its draw: look_engine.cpp's, RollOp's salt).
        gpu::StageParamReader reader(params(), "");
        reader.nodeVersion = nodeVersion();
        return gpu::runStage(gpu::StageKind::Roll, reader, in, scalp);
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
