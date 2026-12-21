// SPDX-License-Identifier: Apache-2.0
// Whole-groom deformers: Collide (push strands out of the scalp and any other
// mesh), Part (open the parts), Gravity (bend strands under their weight) and
// Displace (offset them along the scalp's normal).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <vector>

#include "groomlab/distance_field.h"
#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/look/look_cpu.h"
#include "groomlab/operator_state.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/portable_math.h"
#include "groomlab/preview_core.h"
#include "groomlab/profile.h"
#include "incremental.h"
#include "internal.h"

namespace groomlab {

namespace {

// The parts found in `strands`' flow with a Part node's params (findAutoParts, parts.h; from
// version 4 at the roots, so dense hair on a coarse scalp is seen, and along each strand's whole
// length, so hair combed apart past its roots splits); null when none.
PartsPtr autoPartLines(const ParamSet& params, const StrandSet& strands, const ScalpMesh& scalp, int version) {
    const PartSet found = findAutoParts(strands, scalp, static_cast<float>(params.getDouble("splitAngle")),
                                        static_cast<float>(params.getDouble("minPartLength")),
                                        static_cast<float>(params.getDouble("smoothness")), version >= 4, version >= 4);
    return found.empty() ? nullptr : std::make_shared<const PartLines>(found, scalp);
}

// Whether p is too far from the point the mesh's closest point query was last asked at (the
// distance to a mesh changes no faster than the point moves): its answer, a miss, the same.
bool collideBeyondBound(const CollideRestState& state, const Vec3f& p, float searchRadius) {
    if (!(state.bound > searchRadius)) return false;
    const float scale = std::max({std::fabs(p.x), std::fabs(p.y), std::fabs(p.z)});
    const float room = 1e-4f * (searchRadius + state.bound + scale) + 1e-6f;
    return state.bound - (p - state.anchor).length() > searchRadius + room;
}

// Walks each strand from the root: keeps the segment length from the
// (already fixed) previous point, pushes the point out along the surface
// normal when it is less than `offset` above the surface, then re-keeps the
// length toward the pushed spot. Staying outside wins over exact length.
// Points deeper than maxDepth are left alone: on an open scalp (a head cap)
// they are on its far side, not inside it. The scalp and the optional
// `collider` (any mesh: a ColliderMesh node) are pushed against in turn at
// every point of the walk. With `method` field (the default) each mesh's question at a point (how
// far above the surface along the closest point's normal) is a lookup in its signed distance
// field (distance_field.h: made once per mesh and kept across evaluations), answered by the field
// alone (MeshDistanceField::Probe::fieldOnly): where its blend cannot tell (deep under the surface,
// across a crease, the search's edge) the closest point among the triangles around the closest
// faces it holds there, the mesh's own almost everywhere. Points land within a few percent of the
// offset of where the mesh's closest point puts them, and the GPU's Collide (look.slang, from the
// field's tables) walks the same. `exact` asks the mesh's closest-point tree at every point, the
// reference. A mesh deformed away from its rest pose (an animated scalp; a collider given one) is
// asked through its rest pose's field, made once for every frame: each point taken to rest space by
// its nearest vertex's frame (RestPoseCollision), the deformed mesh asked where that field cannot
// tell (the GPU leaves such a Collide to the CPU). A deforming collider without a rest pose gets a
// field per frame. `softness` spreads the collider's pushes toward the root over that length along
// the strand (look.slang smoothStrand), faded in from the root, then walks again so no point stays
// inside; with it the walk carries each segment along its own heading once a point moved (a strand
// meeting a surface slides along it), 0 the walk above, as it always was.
class CollideOp : public Operator {
public:
    std::string typeName() const override { return op::kCollide; }
    // 2: its profile by arc length, each point's share of its strand's length (version 1: by point index,
    // so points bunched along a strand bunched it).
    int version() const override { return 2; }
    std::string category() const override { return "shape"; }
    std::vector<PortSpec> inputs() const override {
        return {{"strands", PortType::Curves}, {"scalp", PortType::Mesh, true}, {"collider", PortType::Mesh, true}};
    }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"offset", 0.05, "Distance kept between strands and the surfaces", "length"}.soft(0, 0.5),
            ParamSpec{"maxDepth", 3.0, "Points deeper under a surface than this are not pushed", "length"}.soft(0, 10).adv(),
            ParamSpec{"softness", 0.0, "Length along the strand, before it meets the collider, over which it curves onto "
                                       "it and then slides along it, its segments' lengths kept, instead of folding flat "
                                       "where it touches (0: a hard push; the scalp's always is)", "length"}
                .atLeast(0)
                .soft(0, 5),
            ParamSpec{"iterations", std::int64_t{2}, "Root-to-tip passes"}.range(1, 16).soft(1, 8).adv(),
            ParamSpec{"method", std::string("field"), "field: each surface's signed distance field alone, made once and kept "
                                                      "(fast, within a small fraction of the offset of exact; what the GPU "
                                                      "preview runs); exact: the closest point on the mesh at every point "
                                                      "(the CPU's alone)", "", {"field", "exact"}}
                .adv(),
        };
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        Value out;
        run(ctx, inputs, nullptr, &out, nullptr);
        return out;
    }
    // Each strand is pushed against the meshes alone, never against other strands: with the same
    // meshes in (the scalp's and the collider's inputs unchanged: the same surfaces, as the Scalp
    // node's key is its surface), only the strands the input changed in are walked again, also
    // when some of them hold another number of points than they did (a Resample by curvature
    // before it, after a comb dab: StrandChanges::recounted).
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        return run(ctx, inputs, &incremental, out, changed);
    }

private:
    // In full, or (with `incremental`) only the strands the input changed in, into the last
    // result's copy; false when that cannot be done.
    bool run(const EvalContext&, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        const StrandsPtr in = requireStrands(inputs, op::kCollide);
        // The surfaces to stay out of: the scalp, then the collider.
        std::vector<MeshPtr> meshes;
        std::vector<char> colliders;  // per mesh: the collider input's (softness acts on it)
        for (std::size_t slot = 1; slot < 3 && slot < inputs.size(); ++slot) {
            const MeshPtr mesh = valueAs<MeshPtr>(inputs[slot]);
            if (mesh && mesh->triangleCount() > 0) {
                meshes.push_back(mesh);
                colliders.push_back(slot == 2 ? 1 : 0);
            }
        }
        if (meshes.empty()) {
            if (incremental) return false;  // the input handed on: the graph passes its changes on
            *result = in;
            return true;
        }
        // Only widths or channels changed (a Width or HairColor edit before it): each strand is
        // walked by its points alone, never its widths or channels, so its last points stand.
        if (incremental && incremental->inputs.size() > 0 && incremental->inputs[0] && incremental->inputs[0]->pointsKept &&
            inputUnchanged(*incremental, 1) && inputUnchanged(*incremental, 2)) {
            if (const StrandsPtr last = previousStrandsFor(*incremental, *in)) {
                *result = withPointsOf(*in, *last);
                *changed = *incremental->inputs[0];
                return true;
            }
        }
        ProfilePhases phase("collide.fields");
        const auto offset = static_cast<float>(params().getDouble("offset"));
        const auto maxDepth = static_cast<float>(params().getDouble("maxDepth"));
        // Only points this close to the surface can need a push; the bound keeps far points cheap.
        const float searchRadius = std::max(offset, maxDepth) * 1.001f + 1e-6f;
        // The meshes' fields (shared across evaluations, by surface): the cell size from the mesh
        // and the offset, reaching past the search radius. A mesh deformed away from its rest
        // pose (an animated scalp, a collider with a rest pose) is a new mesh on every frame,
        // whose own field would be made for one evaluation: it is asked through its rest pose's
        // field, kept across frames (RestPoseCollision; the tree alone for a maxDepth too shallow
        // for that field's cells, where it would only ask). A deforming collider without a rest
        // pose has nothing to keep: each frame's mesh gets a field of its own.
        std::vector<DistanceFieldPtr> fields(meshes.size());
        std::vector<std::shared_ptr<const RestPoseCollision>> rests(meshes.size());
        if (params().getString("method") != "exact") {
            for (std::size_t m = 0; m < meshes.size(); ++m) {
                fields[m] = collisionField(meshes[m], offset, searchRadius);
                if (!fields[m]) rests[m] = RestPoseCollision::of(meshes[m], offset, maxDepth, searchRadius);
            }
        }

        // look.slang's CollideCS, the GPU preview's own (look_cpu.h), on its surfaces' fields (a
        // deformed mesh through the host, its rest pose's walk; method exact or a field without a grid:
        // the mesh itself; collideRestPush): in full, or the strands the input changed in.
        phase.next("collide.inputs");
        const bool exact = params().getString("method") == "exact";
        gpu::StageParamReader reader(params(), "");
        reader.exactHost = exact;
        reader.nodeVersion = nodeVersion();  // (version 2: its profile by arc length)
        std::uint32_t colliderBits = 0;
        for (std::size_t m = 0; m < colliders.size(); ++m) colliderBits |= colliders[m] ? 1u << m : 0u;
        std::string whyNot;
        const std::shared_ptr<gpu::CollideInputs> surfaces =
            gpu::collideInputs(meshes, colliderBits, fields, offset, &whyNot, rests, maxDepth, searchRadius, exact);
        if (!surfaces) throw GraphError("Collide: " + whyNot);
        if (!incremental) {
            gpu::StageInputs all;
            all.collide = gpu::collideHostRoots(*surfaces, *in);
            phase.next("collide.run");
            *result = gpu::runStage(gpu::StageKind::Collide, reader, in, nullptr, std::move(all));
            return true;
        }
        const StrandChanges* changes = someStrandsChangedOrRecounted(*incremental, 0);
        const StrandsPtr last = changes ? previousStrandsFor(*incremental, *in, *changes) : nullptr;
        if (!last || !inputUnchanged(*incremental, 1) || !inputUnchanged(*incremental, 2)) return false;
        if (changes->none()) {  // the same strands in: the same result
            *result = last;
            *changed = *changes;
            return true;
        }
        phase.next("collide.lastPoints");
        auto out = std::make_shared<StrandSet>(*in);
        if (!pointsOfLast(*out, last, *incremental, *changes)) return false;  // the strands left alone, as they were made
        phase.next("collide.run");
        gpu::StageInputs listed;  // (each strand's root: those listed, in that order)
        listed.collide = gpu::collideHostRoots(*surfaces, *in, &changes->strands);
        gpu::runStageOnStrands(gpu::StageKind::Collide, reader, in, changes->strands, nullptr, *out, std::move(listed));
        *changed = *changes;
        *result = StrandsPtr(out);
        return true;
    }
};

// Opens the parts: strands (or guides) near a part lean away from it, on their own side,
// fading out over `width` (rest-pose distance from the line), keeping lengths.
// The parts are the groom's painted ones (the "parts" external), or with partsFrom auto the ones
// found where the strands it takes split on the scalp (findAutoParts, parts.h), opened the same
// way. Auto parts are found anew from the whole input on every evaluation (no incremental run): a
// brushed strand can move them. From version 3 the nodes after it read the parts it finds as
// theirs too (Graph::handOnFoundParts): on the guides, before Interpolate, it finds the parting
// combed into them and Interpolate, Clump and BlendNeighbors keep to it, and a Part after them on
// the strands opens it; strength 0 then finds alone (its input handed on as it came). Nodes before
// it never see what it finds (version 3; from 4 they keep to it as to a drawn part). Every host draws the lines found (Operator::partsFound). The lines
// found are kept with the result (operator_state.h autoPartState): the GPU preview opens those
// while a drag or a stroke upstream moves the strands, until the release evaluates here and finds
// them again.
class PartOp : public Operator {
public:
    std::string typeName() const override { return op::kPart; }
    // 2: each strand turns away from its part as a whole (its way, root to tip, turned and each
    // segment with it), so its curls and waves turn with it (version 1 turned each segment on its
    // own toward the way away, flattening them); its profile by arc length (version 1: by point
    // index); and, with painted parts, its strength sets how firm they are where it reads it
    // (Graph::softenedParts: Interpolate, Clump and BlendNeighbors before it blend across a part
    // that much; version 1 left every drawn part hard). 3: with partsFrom auto the nodes after it
    // read the parts it finds (handsOnParts), and strength 0 hands its input on as it came (version
    // 2: the nodes after it saw only the painted parts). 4: with partsFrom auto the parts it finds
    // act as painted ones (findsFirst): found where the strands it takes split, the nodes before it
    // (Interpolate, Clump, BlendNeighbors) make them again keeping to them as firmly as its strength
    // says, and it opens them (version 3 opened the lines in strands the nodes before it had blended
    // across: a softer part than the same lines drawn, issue 168); and it takes strands only
    // (leaning the guides by a part parted nothing: the strands pick their guides on their own side;
    // a Part 3 on the guides stays one).
    int version() const override { return 4; }
    std::string category() const override { return "shape"; }
    // Strands only from version 4 (the parts it finds act as drawn ones in the nodes before it);
    // before, the strands or the guides, as fed (a Part 3 on the guides, before Interpolate).
    std::vector<PortSpec> inputs() const override {
        return {{"strands", nodeVersion() >= 4 ? PortType::Strands : PortType::Curves}};
    }
    PortSpec output() const override { return {"out", nodeVersion() >= 4 ? PortType::Strands : PortType::Curves}; }
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"partsFrom", std::string("painted"),
                      "Where the parts come from: painted: the lines drawn with the Part tool; auto: found where the "
                      "hair it takes splits on the scalp, flowing away to both sides of a line, and kept to as drawn "
                      "parts by the nodes before it (Interpolate, Clump)",
                      "", {"painted", "auto"}},
            ParamSpec{"width", 1.5, "Distance from the part over which strands lean away (scene units; mappable)", "length"}
                .atLeast(1e-6)
                .soft(0.1, 5),
            ParamSpec{"strength", 1.0, "How strongly the hair parts, 0-1 (mappable: paint where the part is soft): the "
                                     "strands beside a part turn away from it that much, and with painted parts the "
                                     "hair blends across it the rest (Interpolate, Clump and BlendNeighbors before it): "
                                     "1 a hard part, 0 none", "fraction"}
                .range(0, 1),
            {"profile", Ramp::linear(0.0f, 1.0f), "Turn along the length, root to tip"},
            ParamSpec{"part", std::string(), "Only this part (empty: every part)"}.when("partsFrom", {"painted"}).adv(),
            ParamSpec{"splitAngle", 90.0, "How sharply the hair must split to make a part: the angle between its flow "
                                          "on the two sides of the line, degrees (lower finds softer partings)", "angle"}
                .range(1, 180)
                .when("partsFrom", {"auto"}),
            ParamSpec{"minPartLength", 0.15, "The shortest part kept, as a share of the scalp's size (the square root of "
                                             "its area): shorter splits, like a whorl's center, are left alone (saved "
                                             "before as minLength)", "fraction"}
                .range(0, 1)
                .renamed("minLength")
                .when("partsFrom", {"auto"}),
            ParamSpec{"smoothness", 0.25, "How smooth the parts found are, 0-1: 0 as the hair splits from root to root, "
                                          "higher evens out their wiggles (1 four times as smooth as the default)", "fraction"}
                .range(0, 1)
                .when("partsFrom", {"auto"}),
        };
    }
    std::vector<std::string> externalInputs() const override {
        if (params().getString("partsFrom") == "auto") {
            if (findsFirst()) return {"scalp", "foundParts"};
            return {"scalp"};
        }
        return {"scalp", "parts"};
    }
    void softParts(const EvalContext&, std::vector<SoftPart>* out) const override {
        const bool flow = params().getString("partsFrom") == "auto";
        if (nodeVersion() < 2 || (flow && !findsFirst())) return;
        SoftPart soft;
        if (!flow) soft.part = params().getString("part");
        soft.strength.set("strength", params().get("strength"));
        soft.found = flow;  // (its own: the parts it finds)
        out->push_back(std::move(soft));
    }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        Value out;
        run(ctx, inputs, nullptr, &out, nullptr);
        return out;
    }
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        return run(ctx, inputs, &incremental, out, changed);
    }

    PartsPtr partsFound() const override {
        const std::lock_guard<std::mutex> lock(keptMutex_);
        return kept_.found ? kept_.lines : nullptr;
    }
    bool handsOnParts() const override { return nodeVersion() >= 3 && params().getString("partsFrom") == "auto"; }
    bool findsFirst() const override { return nodeVersion() >= 4 && params().getString("partsFrom") == "auto"; }
    PartsPtr findParts(const StrandSet& strands, const ScalpMesh& scalp) const override {
        return autoPartLines(params(), strands, scalp, nodeVersion());
    }

    // operator_state.h autoPartState.
    bool autoLines(const StrandsPtr& output, PartsPtr* lines) const {
        const std::lock_guard<std::mutex> lock(keptMutex_);
        if (!output || !kept_.found || !sameOrShown(kept_.output.lock(), output)) return false;
        *lines = kept_.lines;
        return true;
    }
    // Masked: its lines answer for the mixed result the graph keeps (Operator::resultMixed).
    void resultMixed(const StrandsPtr& made, const StrandsPtr& mixed) const override {
        const std::lock_guard<std::mutex> lock(keptMutex_);
        if (made && kept_.output.lock() == made) kept_.output = mixed;
    }

private:
    // The last result (by identity) and, made with partsFrom auto (`found`), the lines it found
    // (null: none), for a host opening them elsewhere (the GPU preview).
    struct Kept {
        std::weak_ptr<const StrandSet> output;
        PartsPtr lines;
        bool found = false;
    };
    void remember(const Value& out, bool found, const PartsPtr& lines) const {
        const std::lock_guard<std::mutex> lock(keptMutex_);
        kept_.output = valueAs<StrandsPtr>(out);
        kept_.lines = found ? lines : nullptr;
        kept_.found = found;
    }
    mutable std::mutex keptMutex_;
    mutable Kept kept_;

    // In full, or (with `incremental`) only the strands the input changed in, into the last
    // result's copy; false when that cannot be done. (The parts and the scalp are externals: the
    // same ones as the last result's, or the node's key would differ.)
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        const StrandsPtr in = requireStrands(inputs, op::kPart);
        const ScalpMesh* scalp = scalpOf(ctx);
        const bool flow = params().getString("partsFrom") == "auto";
        // Version 4 in a graph: the parts the graph found in the strands it takes as made before
        // the nodes before it kept to them (an empty set: none); else found here, anew.
        PartsPtr given = flow && findsFirst() ? valueAs<PartsPtr>(ctx.external("foundParts")) : nullptr;
        if (flow && incremental && !given) return false;
        const PartsPtr parts = !flow  ? valueAs<PartsPtr>(ctx.external("parts"))
                               : given ? (given->empty() ? nullptr : given)
                                          : (scalp ? autoPartLines(params(), *in, *scalp, nodeVersion()) : nullptr);
        if (!parts || parts->empty() || !scalp) {
            if (incremental) return false;  // the input handed on: the graph passes its changes on
            if (flow && scalp) {
                ctx.note("no parts found: the hair it takes splits nowhere by splitAngle over minPartLength; the strands pass through");
            } else if (!flow && (!parts || parts->empty())) {
                ctx.note("no parts drawn: draw some with the Part tool; the strands pass through");
            }
            *result = in;
            remember(*result, flow, nullptr);
            return true;
        }
        const ScalarField strength(params(), "strength", scalp);
        strength.validate(*in);
        if (flow && nodeVersion() >= 3 && strength.isConstant() && strength.maximum() <= 0.0f) {
            *result = in;  // found alone (the nodes after it read the parts): handed on as it came
            remember(*result, true, parts);
            return true;
        }
        const ScalarField widthField(params(), "width", scalp);
        widthField.validate(*in);
        // The sides found within the width (mapped: every strand's, the kernel's falloff its own).
        const float width = widthField.isConstant() ? static_cast<float>(params().getDouble("width")) : std::numeric_limits<float>::infinity();
        const std::string only = flow ? std::string() : params().getString("part");

        const StrandChanges* changes = nullptr;
        StrandsPtr last;  // the last result, to make again only the strands the input changed in
        if (incremental) {
            changes = someStrandsChanged(*incremental, 0);
            last = changes ? previousStrandsFor(*incremental, *in) : nullptr;
            if (!last || !strength.strandLocal() || !widthField.strandLocal()) return false;
            if (changes->none()) {  // the same strands in: the same result
                *result = last;
                *changed = *changes;
                remember(*result, flow, parts);  // (incremental runs are auto only with the guides' parts)
                return true;
            }
        }
        // look.slang's PartCS, the GPU preview's own (look_cpu.h), on each strand's side of the parts:
        // in full, or the strands the input changed in, into the last result's copy.
        gpu::StageInputs sides;
        gpu::StageParamReader reader(params(), "");
        reader.nodeVersion = nodeVersion();  // (version 1: each segment turned on its own)
        if (!last) {
            sides.part = gpu::partInputs(*in, parts.get(), scalp, only, width);
            *result = gpu::runStage(gpu::StageKind::Part, reader, in, scalp, std::move(sides));
            remember(*result, flow, parts);
            return true;
        }
        auto out = std::make_shared<StrandSet>(*in);
        positionsOfLast(*out, last, *incremental);  // the strands left alone, as they were made
        sides.part = gpu::partInputs(*in, parts.get(), scalp, only, width, &changes->strands);
        gpu::runStageOnStrands(gpu::StageKind::Part, reader, in, changes->strands, scalp, *out, std::move(sides));
        *changed = *changes;
        *result = StrandsPtr(out);
        remember(*result, flow, parts);
        return true;
    }
};



// Strands bend from the root under their weight, toward `direction` (world -Y, or painted per
// root in a color set). Walking from the root, each segment keeps its own shape relative to the
// one before and turns further toward gravity by a share that grows with the hair hanging beyond
// it and with how soft the strand is there (1 - stiffness x stiffnessProfile, by arc length); the
// turns made above carry down the strand, so a curl or a wave hangs as a whole, and the shape does
// not depend on the point count. Version 2 (look.slang GRAVITY_*): the load is the real length
// past the segment over hair's bending length (4.6 cm over `hairScale`, shorter wet, by the root's
// width with `byWidth`), so short fur stands and long hair hangs, as real hair does; version 1's
// load is the share of the strand's own length past the segment, the same droop at any length.
// Fully stiff at the root (the profile's 1 there), strands leave the scalp in their own direction.
// Strands bent into the scalp: a Collide after it.
// Implemented from the behaviour artists know from Ornatrix's Gravity and Yeti's Bend;
// nothing of theirs is used.
class GravityOp : public Operator {
public:
    std::string typeName() const override { return op::kGravity; }
    std::string category() const override { return "shape"; }
    // 2: real hair's weight against its stiffness, by its length in centimetres (look.slang
    // GravityCS): each segment bends as a cantilever does under the hair beyond it, so short hair
    // and fur stand and long hair hangs (the gravito-bending length 4.6 cm of a 70 micron hair);
    // `stiffness` 1 is real hair, `hairScale` the real length of a scene unit's. Version 1: the same
    // droop at any length, `stiffness` 0-1 how much a strand resisted it.
    // 3: account for wet tips even when the root is dry.
    int version() const override { return 3; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"strength", 1.0, "How heavy the hair is, times real hair's (mappable): 0 none, 1 real hair, more heavier"}
                .soft(0, 2),
            ParamSpec{"direction", Vec3f{0.0f, -1.0f, 0.0f}, "Gravity's direction (world space; or an expression "
                                                             "giving a vector per strand: a painted one, vmap(\"name\") * 2 - 1)"}
                .world()
                .vectorExpr(),
            ParamSpec{"stiffness", 1.0, "How stiff strands are, times real hair's (mappable): 1 real hair, more stands up "
                                        "more (gel, thick fur), times stiffnessProfile. Nodes saved at version 1: 0-1, how "
                                        "much strands resist the bend"}
                .range(0, 100)
                .soft(0, 4),
            ParamSpec{"stiffnessProfile", Ramp::constant(1.0f), "Stiffness along the length, root to tip"}.formerDefault(
                2, Ramp{{0.0f, 1.0f}, {0.25f, 0.5f}, {1.0f, 0.5f}}),
            ParamSpec{"byWidth", false, "Thicker hair stiffer: each strand's bending length by its width at the root (a Width "
                                        "before it), as a real fibre's (the width to the two thirds: a hair twice as thick bends "
                                        "as one 1.6 times as stiff). Off, or strands without widths: every strand a 70 micron hair"},
            ParamSpec{"hairScale", 1.0, "Real centimetres of hair a scene unit holds: 1 for a groom made in centimetres; "
                                        "10 for one made ten times too small (its hair as heavy and as stiff as real hair "
                                        "ten times longer)"}
                .range(1e-4, 1e4)
                .soft(0.1, 10)
                .adv(),
        };
    }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        Value out;
        run(ctx, inputs, nullptr, &out, nullptr);
        return out;
    }
    // Each strand bends alone (against the scalp alone): only the strands the input changed in.
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        return run(ctx, inputs, &incremental, out, changed);
    }

private:
    // In full, or (with `incremental`) only the strands the input changed in, into the last
    // result's copy; false when that cannot be done.
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        const StrandsPtr in = requireStrands(inputs, op::kGravity);
        const ScalpMesh* scalp = scalpOf(ctx);
        const ScalarField strength(params(), "strength", scalp);
        strength.validate(*in);
        const VectorField worldDirection(params(), "direction", scalp);
        worldDirection.validate(*in);

        // look.slang's GravityCS, the GPU preview's own (look_cpu.h): one way down, or each strand's
        // (its field's: unit, or zero); in full, or the strands the input changed in, into the last
        // result's copy.
        EngineStage engine{gpu::StageKind::Gravity, params(), scalp};
        engine.nodeVersion = nodeVersion();  // (version 2: real hair's weight and stiffness by its length)
        if (nodeVersion() >= 2) engine.wetness = gpu::strandWetness(*in, nodeVersion() >= 3);  // (wet hair hangs flatter)
        if (nodeVersion() >= 2 && params().getBool("byWidth")) engine.bendScales = gpu::widthBendScales(*in, params().getDouble("hairScale"));
        if (!worldDirection.isConstant()) {
            engine.direction = [&](std::size_t s) {
                const Vec3f down = worldDirection.at(*in, s);
                return down.length() < 1e-6f ? Vec3f{} : down.normalized();
            };
        }
        const bool local = strength.strandLocal() && worldDirection.strandLocal() && paramsStrandLocal(params(), {"stiffness"}, scalp, *in);
        return rerunChanged(in, local, incremental, result, changed, engine);
    }
};

// Offsets strands along the scalp's normal at their root (or a world direction) by `distance`
// (mappable, per point) times `profile` along the length; the root stays. Lifts hair off the
// scalp for volume, or pushes a region in. Version 2: keepLength on for new nodes (each segment
// rebuilt at its length along the way the displacement turned it); version 1 nodes keep the points
// moved alone, lengthening the hair.
class DisplaceOp : public Operator {
public:
    std::string typeName() const override { return op::kDisplace; }
    int version() const override { return 2; }
    std::string category() const override { return "shape"; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"distance", 0.1, "How far each point moves, scene units (mappable, per point; negative: the other way)",
                      "length"}
                .soft(-1, 1),
            {"profile", Ramp{{0.0f, 0.0f}, {0.2f, 1.0f}, {1.0f, 1.0f}}, "Distance along the length, root to tip"},
            {"along", std::string("normal"), "normal: along the scalp's normal at the root; direction: along `direction`", "",
             {"normal", "direction"}},
            ParamSpec{"direction", Vec3f{0.0f, 1.0f, 0.0f}, "The way strands move (world space; unrooted strands too; or an "
                                                            "expression giving a vector per strand)"}
                .world()
                .vectorExpr(),
            ParamSpec{"keepLength", true, "Keep each hair's length: the strand rebuilt from its root, each segment the length it "
                                          "came with along the way the displacement turned it, so lifting hair pulls its "
                                          "tips in. Off: the points moved alone, lengthening the hair"}
                .formerDefault(2, false),
        };
    }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        Value out;
        run(ctx, inputs, nullptr, &out, nullptr);
        return out;
    }
    bool evaluateIncremental(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs& incremental,
                             Value* out, StrandChanges* changed) const override {
        return run(ctx, inputs, &incremental, out, changed);
    }

private:
    // In full, or (with `incremental`) only the strands the input changed in, into the last
    // result's copy; false when that cannot be done.
    bool run(const EvalContext& ctx, const std::vector<Value>& inputs, const IncrementalInputs* incremental, Value* result,
             StrandChanges* changed) const {
        const StrandsPtr in = requireStrands(inputs, op::kDisplace);
        const ScalpMesh* scalp = scalpOf(ctx);
        const ScalarField amount(params(), "distance", scalp);
        amount.validate(*in);
        const VectorField directionField(params(), "direction", scalp);
        directionField.validate(*in);
        auto unit = [](Vec3f d) { return d.length() > 1e-6f ? d.normalized() : Vec3f{}; };

        // look.slang's DisplaceCS, the GPU preview's own (look_cpu.h): one direction, or each
        // strand's unit one; in full, or the strands the input changed in, into the last result's copy.
        EngineStage engine{gpu::StageKind::Displace, params(), scalp};
        if (!directionField.isConstant()) engine.direction = [&](std::size_t s) { return unit(directionField.at(*in, s)); };
        return rerunChanged(in, amount.strandLocal() && directionField.strandLocal(), incremental, result, changed, engine);
    }
};

}  // namespace

PartsPtr partLinesFor(const ParamSet& part, const StrandSet& strands, const ScalpMesh& scalp, const PartsPtr& painted,
                      int version) {
    if (part.getString("partsFrom") == "auto") return autoPartLines(part, strands, scalp, version);
    return painted && !painted->empty() ? painted : nullptr;
}

bool autoPartState(const Operator& op, const StrandsPtr& output, PartsPtr* lines) {
    const auto* part = dynamic_cast<const PartOp*>(&op);
    return part && part->autoLines(output, lines);
}

void registerPartOperator(OperatorRegistry& registry) {
    registry.registerType(op::kPart,
                          {"shape", "Opens a gap along the parts drawn on the scalp.", "parting gap line"},
                          [] { return std::make_unique<PartOp>(); });
}

void registerCollideOperator(OperatorRegistry& registry) {
    registry.registerType(op::kCollide,
                          {"collide",
                           "Pushes strands out of the scalp and any collider. Best last.",
                           "collision penetration body scalp"},
                          [] { return std::make_unique<CollideOp>(); });
}

void registerGravityOperator(OperatorRegistry& registry) {
    registry.registerType(op::kGravity,
                          {"deform",
                           "Bends strands from the root under their weight; stiff at the root (a Collide after it keeps them off the scalp).",
                           "weight droop sag fall"},
                          [] { return std::make_unique<GravityOp>(); });
}

void registerDisplaceOperator(OperatorRegistry& registry) {
    registry.registerType(op::kDisplace,
                          {"deform",
                           "Moves strands along the scalp's normal (or a direction): volume off the scalp.",
                           "volume push offset normal"},
                          [] { return std::make_unique<DisplaceOp>(); });
}

bool collideRestPush(const RestPoseCollision* rest, const MeshDistanceField* field, const ScalpMesh& mesh, Vec3f& p, float to,
                     float maxDepth, float searchRadius, CollideRestState& state) {
    if (!rest && field) {
        // A still mesh's field answers alone (never Ask, but for a field without a grid: the
        // mesh's), as the GPU's Collide does from its tables.
        Vec3f delta;
        MeshDistanceField::Probe alone;
        alone.fieldOnly = true;
        switch (field->push(p, to, maxDepth, searchRadius, &delta, &alone)) {
            case MeshDistanceField::Push::Kept: return false;
            case MeshDistanceField::Push::Moved:
                p += delta;
                return true;
            case MeshDistanceField::Push::Ask: break;  // the mesh's answer, below
        }
    }
    if (rest) {
        // The mesh's bound first: it costs less than the walk to the point's vertex, and the answer
        // (a miss) is the mesh's own.
        if (collideBeyondBound(state, p, searchRadius)) return false;
        Vec3f delta;
        switch (rest->push(p, to, maxDepth, searchRadius, &delta, state.cursor)) {
            case MeshDistanceField::Push::Kept: return false;
            case MeshDistanceField::Push::Moved:
                p += delta;
                return true;
            case MeshDistanceField::Push::Ask: break;  // the deformed mesh's own answer, below
        }
    }
    // Where the rest field cannot tell: the deformed mesh itself (which the rest field alone would
    // miss by how the mesh bends); method exact: always.
    return collideMeshPush(mesh, p, to, maxDepth, searchRadius, state);
}

bool collideMeshPush(const ScalpMesh& mesh, Vec3f& p, float to, float maxDepth, float searchRadius, CollideRestState& state) {
    if (collideBeyondBound(state, p, searchRadius)) return false;
    Vec3f delta;
    float lowerBound = 0.0f;
    const SurfacePoint sp = mesh.closestPointBounded(p, searchRadius, &lowerBound);
    state.anchor = p;
    state.bound = lowerBound;
    if (sp.root.face < 0) return false;
    const float height = (p - sp.position).dot(sp.normal);
    if (height >= to || height <= -maxDepth) return false;
    delta = sp.normal * (to - height);
    p += delta;
    return true;
}

}  // namespace groomlab
