// SPDX-License-Identifier: Apache-2.0
// ImportCurves: guides from an Alembic file (GH-8) or from curves in the host's scene.
//
// Reads every curve in the file (or under one object) at the evaluation time, or
// the scene curves of one name (the external "curves:<name>", GroomData::sceneCurves:
// Maya's sceneCurves, Blender's picked curve objects, a groom file's copy),
// resamples each by arc length, and, when a scalp is connected, flips curves
// drawn tip-first and roots them on the scalp. The cache key includes the
// file's size and modification time so rewriting the file re-reads it.

#include <algorithm>

#include "groomlab/alembic_io.h"
#include "groomlab/alembic_operators.h"
#include "groomlab/curve.h"
#include "groomlab/graph.h"
#include "groomlab/groom.h"
#include "groomlab/paths.h"
#include "groomlab/random.h"
#include "groomlab/scalp_pieces.h"
#include "groomlab/texture.h"

namespace groomlab {

namespace {

class ImportCurvesOp : public Operator {
public:
    std::string typeName() const override { return op::kImportCurves; }
    std::string category() const override { return "source"; }
    std::vector<PortSpec> inputs() const override { return {{"scalp", PortType::Mesh, true}}; }
    PortSpec output() const override { return {"guides", PortType::Guides}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            notAnimatable({"source", std::string("file"),
                           "Where the curves come from: an Alembic file, or curves in the scene (picked in this "
                           "node's panel, kept live: reshape them and the guides follow)",
                           "", {"file", "scene"}}),
            {"path", std::string(), "Alembic file with guide curves"},
            {"object", std::string(), "Only curves under this object name (empty: all)"},
            notAnimatable({"curves", std::string("curves"),
                           "The scene curves' name, as picked for this groom (source scene; groom files keep a copy)"}),
            notAnimatable({"samples", std::int64_t{24}, "Points per guide after resampling (0: keep as read)"})
                .range(0, 1024)
                .soft(0, 64),
        };
    }

    std::vector<std::string> externalInputs() const override {
        if (!fromScene()) return {};
        return {sceneCurvesExternal(params().getString("curves"))};
    }
    // The file's curves are read at the evaluation time: the one context field this operator
    // depends on (the scene's come as an external, hashed as they are).
    std::uint64_t contextSalt(const EvalContext& ctx) const override {
        return fromScene() ? 0 : hashFloat(hash64(0x71), static_cast<float>(ctx.time));
    }
    std::uint64_t cacheSalt() const override {
        if (fromScene()) return 0;
        const std::string path = resolvePath(params().getString("path"));
        return path.empty() ? 0 : fileStamp(path);
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const auto samples = static_cast<std::size_t>(params().getInt("samples"));
        auto guides = std::make_shared<GuideSet>();
        auto add = [&](std::uint64_t id, const Vec3f* pts, std::size_t n) {
            if (n < 2) return;
            guides->add(id, samples >= 2 ? resampleByArcLength(pts, n, samples) : std::vector<Vec3f>(pts, pts + n));
        };
        if (fromScene()) {
            const GuidesPtr scene = valueAs<GuidesPtr>(ctx.external(sceneCurvesExternal(params().getString("curves"))));
            if (!scene || scene->empty()) return GuidesPtr{};  // none picked yet: behaves like no guides
            for (const Guide& g : scene->guides()) add(g.id, g.points.data(), g.points.size());
        } else {
            const std::string path = resolvePath(params().getString("path"));
            if (path.empty()) return GuidesPtr{};  // unset: behaves like no guides
            StrandSet curves;
            try {
                curves = readAlembicCurvesAt(path, ctx.time, params().getString("object"));
            } catch (const AlembicError& e) {
                throw GraphError(std::string("ImportCurves: ") + e.what());
            }
            for (std::size_t s = 0; s < curves.strandCount(); ++s) {
                add(curves.ids()[s], curves.strandPoints(s), curves.strandPointCount(s));
            }
        }

        if (const MeshPtr scalp = valueAs<MeshPtr>(inputs.at(0))) {
            guides->orientAndRoot(*scalp);
            // Rooted on one of several scalps (scalp_pieces.h): roots on the whole mesh, as every root.
            for (Guide& g : guides->guides()) g.root = toWholeRoot(*scalp, g.root);
        }
        return GuidesPtr(guides);
    }

    std::string note(const EvalContext& ctx) const override {
        if (!fromScene()) return {};
        const std::string name = params().getString("curves");
        const GuidesPtr scene = valueAs<GuidesPtr>(ctx.external(sceneCurvesExternal(name)));
        if (!scene || scene->empty()) return "No scene curves named '" + name + "' yet: Use Selected in this node's settings (Blender: Curves from Selection)";
        const std::size_t n = scene->size();
        return std::to_string(n) + (n == 1 ? " scene curve" : " scene curves") + " ('" + name + "')";
    }

private:
    bool fromScene() const { return params().getString("source") == "scene"; }
};

}  // namespace

void registerAlembicOperators(OperatorRegistry& registry) {
    registry.registerType(op::kImportCurves,
                          {"source", "Curves from an Alembic file, as strands or guides.", "alembic abc curves file"},
                          [] { return std::make_unique<ImportCurvesOp>(); });
    registerGuideCacheOperator(registry);
}

}  // namespace groomlab
