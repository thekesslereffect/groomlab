// SPDX-License-Identifier: Apache-2.0
// MeshDistance: a field of how near a mesh is (a ColliderMesh: a shoulder, a collar, a hat, a hand):
// `max` (1) at `near` or closer, `min` (0) at `far` and beyond, a smooth step between (min 1 and
// max 0: the other way round; version 1's invert), read at each strand's root or at each of its points. Plugged into any mappable param it
// shortens hair under a hat, thins it against a collar, wets or tangles it where a hand passes,
// clumps it where it rests on the shoulders (Yeti's Geometry sampler, Houdini's Guide Mask by
// geometry, XGen's force fields). Its outputs nx, ny and nz: the mesh's normal at the point of it
// nearest (each component, -1 to 1), at whatever distance.

#include <algorithm>
#include <memory>
#include <vector>

#include "groomlab/graph.h"
#include "groomlab/operators.h"
#include "groomlab/scalp_mesh.h"
#include "internal.h"

namespace groomlab {

namespace {

class MeshDistanceFieldValue : public FieldValue {
public:
    // `component`: -1 the distance's value; 0, 1, 2 the nearest normal's x, y, z.
    // `low`, `high`: the value far from the mesh and at it (version 1's invert: 1 and 0).
    MeshDistanceFieldValue(MeshPtr mesh, MeshPtr scalp, bool perPoint, float nearDistance, float farDistance, float low,
                           float high, int component = -1)
        : mesh_(std::move(mesh)), scalp_(std::move(scalp)), perPoint_(perPoint), near_(nearDistance),
          far_(std::max(farDistance, nearDistance)), low_(low), high_(high), component_(component) {}

    // The value at p: `high` within near of the mesh, `low` past far, a smooth step between; or a
    // component of the mesh's normal at its point nearest p.
    float valueAt(const Vec3f& p) const {
        if (component_ >= 0) {
            if (!mesh_ || mesh_->triangleCount() == 0) return 0.0f;
            const SurfacePoint hit = mesh_->closestPoint(p);
            if (hit.root.face < 0) return 0.0f;
            const Vec3f n = mesh_->normal(hit.root);
            return component_ == 0 ? n.x : component_ == 1 ? n.y : n.z;
        }
        float v = 0.0f;
        if (mesh_ && mesh_->triangleCount() > 0) {
            const SurfacePoint hit = mesh_->closestPoint(p, far_);
            if (hit.root.face >= 0) {
                const float d = (hit.position - p).length();
                if (!(d > near_)) {
                    v = 1.0f;
                } else if (far_ > near_ && d < far_) {
                    const float t = (d - near_) / (far_ - near_);
                    v = 1.0f - t * t * (3.0f - 2.0f * t);
                }
            }
        }
        return low_ + (high_ - low_) * v;
    }
    float atRoot(const StrandRoot& root) const override {
        return valueAt(scalp_ && scalp_->contains(root) ? scalp_->position(root) : Vec3f{});
    }
    // At its root on the scalp where it has one (where it grows, however it lies), else its first point.
    float at(const StrandSet& strands, std::size_t s) const override {
        const StrandRoot root = s < strands.roots().size() ? strands.roots()[s] : StrandRoot{};
        if (scalp_ && scalp_->contains(root)) return valueAt(scalp_->position(root));
        return strands.strandPointCount(s) ? valueAt(strands.strandPoints(s)[0]) : valueAt(Vec3f{});
    }
    float atPoint(const StrandSet& strands, std::size_t s, std::size_t point) const override {
        if (!perPoint_ || point >= strands.strandPointCount(s)) return at(strands, s);
        return valueAt(strands.strandPoints(s)[point]);
    }
    bool perPoint() const override { return perPoint_; }
    float maximum() const override { return component_ >= 0 ? 1.0f : std::max(low_, high_); }
    bool readsPositions() const override { return perPoint_; }
    bool strandLocal() const override { return true; }

private:
    MeshPtr mesh_, scalp_;
    bool perPoint_;
    float near_, far_;
    float low_, high_;
    int component_;
};

class MeshDistanceOp : public Operator {
public:
    std::string typeName() const override { return op::kMeshDistance; }
    std::string category() const override { return "field"; }
    std::vector<PortSpec> inputs() const override { return {{"mesh", PortType::Mesh}}; }
    PortSpec output() const override { return {"field", PortType::Field}; }
    // The field, then the nearest normal's x, y and z.
    std::vector<PortSpec> outputs() const override {
        return {output(), {"nx", PortType::Field}, {"ny", PortType::Field}, {"nz", PortType::Field}};
    }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }
    // 2: its output range `min` (far from the mesh) to `max` (at it), every field's; version 1
    // nodes (saved before) keep `invert`.
    int version() const override { return 2; }

    std::vector<ParamSpec> paramSpecs() const override {
        return {
            {"from", std::string("root"),
             "root: each strand at its root (where it grows); point: each point where it lies (a value along the "
             "strand: the hair touching a shoulder, not the hair growing near it)",
             "", {"root", "point"}},
            ParamSpec{"near", 0.0, "Within this distance of the mesh the value is 1, scene units", "length"}.atLeast(0).soft(0, 5),
            ParamSpec{"far", 2.0, "From this distance on the value is 0 (a smooth step from near), scene units", "length"}
                .atLeast(0)
                .soft(0, 10),
            ParamSpec{"min", 0.0, "The value far from the mesh (from `far` on)"}.soft(0, 1).addedIn(2),
            ParamSpec{"max", 1.0, "The value at the mesh (within `near`)"}.soft(0, 1).addedIn(2),
            ParamSpec{"invert", false, "MeshDistances saved at version 1: 0 near the mesh and 1 far from it (new ones: "
                                       "min 1 and max 0)"}
                .retiredIn(2),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        return evaluateOutputs(ctx, inputs).front();
    }
    std::vector<Value> evaluateOutputs(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const MeshPtr mesh = !inputs.empty() ? valueAs<MeshPtr>(inputs[0]) : nullptr;
        if (!mesh) throw GraphError("MeshDistance: connect a mesh (a ColliderMesh node) to 'mesh'");
        const MeshPtr scalp = valueAs<MeshPtr>(ctx.external("scalp"));
        const bool perPoint = params().getString("from") == "point";
        const auto nearDistance = static_cast<float>(params().getDouble("near"));
        const auto farDistance = static_cast<float>(params().getDouble("far"));
        float low = 0.0f, high = 1.0f;
        if (nodeVersion() < 2) {
            if (params().getBool("invert")) std::swap(low, high);
        } else {
            low = static_cast<float>(params().getDouble("min"));
            high = static_cast<float>(params().getDouble("max"));
        }
        std::vector<Value> out;
        for (int component = -1; component < 3; ++component) {
            out.push_back(FieldPtr(std::make_shared<MeshDistanceFieldValue>(mesh, scalp, perPoint, nearDistance, farDistance,
                                                                           low, high, component)));
        }
        return out;
    }
};

}  // namespace

void registerMeshDistanceOperator(OperatorRegistry& registry) {
    registry.registerType(op::kMeshDistance,
                          {"field", "How near a mesh is (a collider: shoulders, a collar, a hat), 1 near it to 0 far, at each root or point.",
                           "distance proximity collider geometry mask near shoulder"},
                          [] { return std::make_unique<MeshDistanceOp>(); });
}

}  // namespace groomlab
