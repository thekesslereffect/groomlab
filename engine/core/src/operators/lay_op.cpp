// SPDX-License-Identifier: Apache-2.0
// Lay: lays hair onto a surface: the scalp (slicked-back hair, wet hair clinging to the skin) or a
// mesh (hair resting on the shoulders, against a collar). Each point within `reach` of the surface
// is pulled onto it, `offset` above it, fully up to the reach's inner part and fading to nothing at
// the reach (`softness` the share it fades over); a point inside the surface comes out onto it.
// With `keepLength` the strand is walked from its root, each point laid where its segment reaches
// and put back to its segment's length along the way to it (the hair does not stretch to reach
// the surface: it lies down from where it can). Blender's Shrinkwrap Hair Curves, Yeti's surface attraction.

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/profile.h"
#include "groomlab/scalp_mesh.h"
#include "internal.h"

namespace groomlab {

namespace {

constexpr int kLayPasses = 2;  // each point laid onto the surface's plane, then again where it lands

class LayOp : public Operator {
public:
    std::string typeName() const override { return op::kLay; }
    std::string category() const override { return "shape"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}, {"surface", PortType::Mesh, true}}; }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }

    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"strength", 1.0, "How far onto the surface the hair is pulled, 0-1 (mappable)", "fraction"}.range(0, 1),
            ParamSpec{"reach", 1.0, "How far from the surface a point is still pulled onto it, scene units", "length"}
                .atLeast(0)
                .soft(0, 5),
            ParamSpec{"softness", 0.5, "The share of the reach the pull fades over, 0-1 (0: every point within reach "
                                       "laid down fully; 1: fading from the surface out)",
                      "fraction"}
                .range(0, 1)
                .adv(),
            ParamSpec{"offset", 0.02, "How far above the surface the hair lies, scene units", "length"}.soft(0, 0.2).adv(),
            {"profile", Ramp::constant(1.0f), "Strength along the length, root to tip"},
            ParamSpec{"keepLength", true, "Keep each hair's length: rebuilt from its root after laying, so it lies down "
                                          "from where it can instead of stretching to reach the surface"}
                .adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = requireStrands(inputs, 0, op::kLay);
        const MeshPtr given = inputs.size() > 1 ? valueAs<MeshPtr>(inputs[1]) : nullptr;
        const MeshPtr scalp = valueAs<MeshPtr>(ctx.external("scalp"));
        const MeshPtr surface = given ? given : scalp;
        const ScalarField strength(params(), "strength", scalp.get());
        strength.validate(*in);
        if (!surface || surface->triangleCount() == 0) return in;  // (no surface: nothing to lay on)
        const float reach = std::max(static_cast<float>(params().getDouble("reach")), 0.0f);
        const float softness = std::clamp(static_cast<float>(params().getDouble("softness")), 0.0f, 1.0f);
        const float offset = static_cast<float>(params().getDouble("offset"));
        const Ramp profile = params().getRamp("profile");
        const bool keepLength = params().getBool("keepLength");
        const float full = reach * (1.0f - softness);  // (within it: laid fully)

        auto out = std::make_shared<StrandSet>(*in);
        out->mutablePositions();
        parallelFor(0, out->strandCount(), [&](std::size_t s) {
            const std::size_t n = in->strandPointCount(s);
            if (n < 2) return;
            const float amount = std::clamp(strength.at(*in, s), 0.0f, 1.0f);
            if (!(amount > 0.0f)) return;
            const Vec3f* from = in->strandPoints(s);
            Vec3f* p = out->strandPoints(s);
            // Each point's share of the strand's length (the profile's), and its segments' lengths.
            std::vector<float> share(n, 0.0f), lengths(n, 0.0f);
            for (std::size_t i = 1; i < n; ++i) {
                lengths[i] = (from[i] - from[i - 1]).length();
                share[i] = share[i - 1] + lengths[i];
            }
            const float total = share[n - 1];
            for (std::size_t i = 1; i < n; ++i) share[i] = total > 0.0f ? share[i] / total : static_cast<float>(i) / static_cast<float>(n - 1);
            // Where q is pulled to: the surface's point nearest it (offset above), and its weight there
            // (0: out of reach); `normal` the surface's there.
            auto pull = [&](const Vec3f& q, std::size_t i, Vec3f* target, Vec3f* normal) {
                const SurfacePoint hit = surface->closestPoint(q, reach);
                if (hit.root.face < 0) return 0.0f;
                *normal = surface->normal(hit.root);
                *target = hit.position + *normal * offset;
                const Vec3f away = q - hit.position;
                const float d = away.length();
                // Behind the surface: laid fully, out onto it; else fading over the reach.
                float w = 1.0f;
                if (away.dot(*normal) > 0.0f && d > full) {
                    const float t = reach > full ? std::clamp((d - full) / (reach - full), 0.0f, 1.0f) : 1.0f;
                    w = 1.0f - t * t * (3.0f - 2.0f * t);
                }
                return w * amount * profile(share[i]);
            };
            if (!keepLength) {
                for (std::size_t i = 1; i < n; ++i) {
                    Vec3f target, normal;
                    const float w = pull(from[i], i, &target, &normal);
                    p[i] = w > 0.0f ? from[i] + (target - from[i]) * w : from[i];
                }
                return;
            }
            // Walked from the root: each point where its segment (its way as it came) reaches from
            // the point before, then toward the point at its length from that one on the surface's
            // plane there (offset above it), along the segment's way laid onto it, by its weight,
            // and put back to its length (kLayPasses times: the surface's curve). Hair lies down from
            // where it can; a segment pointing straight off the surface has no way to lie.
            for (std::size_t i = 1; i < n; ++i) {
                const float l = lengths[i];
                Vec3f q = p[i - 1] + (from[i] - from[i - 1]);
                for (int pass = 0; pass < kLayPasses && l > 0.0f; ++pass) {
                    Vec3f target, normal;
                    const float w = pull(q, i, &target, &normal);
                    if (!(w > 0.0f)) break;
                    const Vec3f dir = q - p[i - 1];
                    Vec3f along = dir - normal * dir.dot(normal);
                    const float a = along.length();
                    if (!(a > 1e-6f * l)) break;
                    along = along * (1.0f / a);
                    const float h = (p[i - 1] - target).dot(normal);  // (the point before, above the plane)
                    const Vec3f onPlane = std::fabs(h) < l ? p[i - 1] - normal * h + along * std::sqrt(l * l - h * h)
                                                           : p[i - 1] - normal * (h > 0.0f ? l : -l);
                    const Vec3f way = q + (onPlane - q) * w - p[i - 1];
                    const float wl = way.length();
                    if (!(wl > 0.0f)) break;
                    q = p[i - 1] + way * (l / wl);
                }
                p[i] = q;
            }
        }, 64);
        return StrandsPtr(out);
    }
};

}  // namespace

void registerLayOperator(OperatorRegistry& registry) {
    registry.registerType(op::kLay,
                          {"shape", "Lays hair onto a surface: the scalp (slicked or wet hair) or a mesh (hair on the shoulders).",
                           "shrinkwrap slick flat wet skin shoulders attract surface"},
                          [] { return std::make_unique<LayOp>(); });
}

}  // namespace groomlab
