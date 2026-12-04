// SPDX-License-Identifier: Apache-2.0
#pragma once

// A stage's params as its kernel takes them (StageParams), read from its node's: one reading for an
// operator running its own stage on the CPU engine (look_cpu.h runStage) and the GPU preview
// (engine/gpu look_chain.cpp readLookParams: a drag's values in place of the node's own).

#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "groomlab/look/look_run.h"

namespace groomlab::gpu {

// How a node's params are read: as they are (an operator's own), or (the preview's) with a drag's
// values.
class StageParamReader {
public:
    StageParamReader(const ParamSet& params, std::string name) : params_(params), name_(std::move(name)) {}
    virtual ~StageParamReader() = default;
    // As the node's evaluation reads them (a plugged field: ParamSet::field).
    const ParamSet& params() const { return params_; }
    // The node's name, what a *why starts with ("" an operator's own).
    const std::string& name() const { return name_; }
    virtual double number(const std::string& param) const { return params_.getDouble(param); }
    virtual Ramp ramp(const std::string& param) const { return params_.getRamp(param); }
    virtual Vec3f vector(const std::string& param) const { return params_.getVec3(param); }
    // A vector param that is one world vector for every strand (a VectorField without an
    // expression); false for one per strand.
    virtual bool constantVector(const std::string& param, Vec3f* out) const;
    // A mappable param's number, the multiplier of its values (StageFields::field): an operator's
    // own reads its values whole (readFieldValues: 1 where mapped). False with *why where the
    // kernel cannot take it.
    virtual bool mappable(const std::string& param, float* value, std::string* why) const;
    // The time the stage runs at (seconds) and its frame rate: Wind's (an operator's evaluation's,
    // the preview's the one its cached result was made at).
    double time = 0.0;
    double framesPerSecond = 24.0;
    // The node's version (Operator::nodeVersion) where a stage keeps an older one's behaviour
    // (Wind's flutter); 0: the operator's newest.
    int nodeVersion = 0;
    // Interpolate's guide samples (interpolateSamples of the strands it takes).
    std::size_t samples = 0;
    // Interpolate filling tubes: the caller hands their spines in (InterpolateInputs::tubes, the CPU
    // engine's); else a fillTubes Interpolate is the CPU's.
    bool tubes = false;
    // Interpolate taking the guides' length alone (take length): the caller runs it on the CPU
    // engine; else the CPU's.
    bool lengthAlone = false;
    // Interpolate keeping curls (keepCurls): the caller keeps them after it (the CPU engine); else
    // the CPU's.
    bool curls = false;
    // Gravity, Bend and Displace given their direction per strand (StageInputs::directions): the
    // caller's; else one varying is the CPU's. (Direction's mapped params are its fields.)
    bool directions = false;
    // Collide's method exact asked through the host (CollideHost, null rests: the mesh itself): the
    // caller's, on the CPU engine; else the CPU's.
    bool exactHost = false;

private:
    const ParamSet& params_;
    std::string name_;
};

// A stage of `kind`'s params (Interpolate (its samples, flag[0], the caller's), Length, Clump (not a Wet's level), Noise, Curl, Width, Part, Gravity, Flyaway, Wind, Collide, the shapers working on
// each strand alone, Smooth, BlendNeighbors, Tangle, Flow, RestoreLength (its reference's place the
// preview's: flag[1]), MeshCut) into *s: its numbers, flags and ramps, not its stage, seed or mask (the reader's).
// False with *why where the kernel does not run it so (the CPU's). (Width's feathers' shafts with a
// rachis, an auto Part's lines: the caller's to refuse.)
bool readStageParams(StageKind kind, const StageParamReader& r, StageParams* s, std::string* why);
// The first version of a node of `kind` reading its profiles (and its start, end and span along
// the strand) by arc length (StageParams::rampByArc); 0: none does.
int profileByArcSince(StageKind kind);

// A Clump's (or a Wet's level's) numbers and choices but its strength, volumize and profiles into
// *s, `get` reading a number of `clump` (the preview's: a drag's).
template <class Get>
void clumpShape(const ParamSet& clump, const Get& get, StageParams* s) {
    s->value[2] = static_cast<float>(get("flatness"));
    // keepLength (look.slang ClumpCS, 1; version 4's walk along the pull, 2, readStageParams; a Wet's
    // levels and saved version 1-2 nodes: off).
    s->value[3] = clump.has("keepLength") && clump.getBool("keepLength") ? 1.0f : 0.0f;
    // A Wet's level (version 2): its profiles over an absolute length (StageParams::rampSpan).
    if (clump.has("profileSpan") && clump.getDouble("profileSpan") > 0.0) {
        s->rampByArc = true;
        s->rampSpan = static_cast<float>(clump.getDouble("profileSpan"));
    }
    const float repelRadius = static_cast<float>(get("repelRadius"));
    std::memcpy(&s->flag[0], &repelRadius, sizeof(float));  // the kernel reads its bits as a float
    const std::string pastTip = clump.getString("pastTip");
    s->flag[1] = pastTip == "extend" ? 1 : pastTip == "nearest" ? 2 : pastTip == "byPoint" ? 3 : 0;  // (look.slang ClumpCS)
    const std::string flatten = clump.getString("flatAlong");
    s->flag[2] = flatten == "random" ? 1 : flatten == "direction" ? 2 : 0;
    // The per-clump variation (by each center's ID: ClumpInputs::variation) and copy.
    s->value2[0] = static_cast<float>(get("strengthRandom"));
    s->value2[1] = static_cast<float>(get("volumizeRandom"));
    s->value2[2] = static_cast<float>(get("copyAmount"));
    const Vec3f direction = clump.getVec3("flatDirection");
    std::memcpy(&s->flag2[0], &direction.x, sizeof(float));
    std::memcpy(&s->flag2[1], &direction.y, sizeof(float));
    std::memcpy(&s->flag2[2], &direction.z, sizeof(float));
    s->tabled = true;
    s->hasRamp2 = true;
}
// Clump's centers as the kernel takes them (ClumpInputs) from its operator's: each strand's center,
// the centers' curves as made (their copy shared), their roots' normals, their variation by `ids`
// and `seed` (clumpVariation: the strength's, the volume's and a random flatten's draws).
std::shared_ptr<ClumpInputs> clumpInputs(std::shared_ptr<const std::vector<std::uint32_t>> assigned, std::vector<Vec3f> curves,
                                         std::vector<Vec3f> normals, const std::vector<StrandId>& ids, std::uint64_t seed);
// The same of curves and normals already shared (a Clump's kept ones: no copies); with each
// center's `lockRadius` (ClumpState::lockRadius) and the packing scaling it.
std::shared_ptr<ClumpInputs> clumpInputs(std::shared_ptr<const std::vector<std::uint32_t>> assigned,
                                         std::shared_ptr<const std::vector<Vec3f>> curves, std::shared_ptr<const std::vector<Vec3f>> normals,
                                         const std::vector<StrandId>& ids, std::uint64_t seed,
                                         const std::vector<float>* lockRadius = nullptr, float packing = 0.0f);
// Per center 4 floats: the strength's draw, the volume's, a random flatten's turn, and the radius its
// lock packs to at the tightest (packing times its lockRadius; 0: none).
std::shared_ptr<const std::vector<float>> clumpVariation(const std::vector<StrandId>& ids, std::uint64_t seed,
                                                         const std::vector<float>* lockRadius = nullptr, float packing = 0.0f);

// Each strand's wetness (0-1) as a Wet before it wrote it (its `wetness` channel, per strand or at
// the root per point); null without the channel: the hair dry.
std::shared_ptr<const std::vector<float>> strandWetness(const StrandSet& in);

// Each strand's draw key by its clump (Noise's coherence clump, StageInputs::drawKeys): the clump
// number in the strand channel `channel` (a Clump's clumpId) made a key apart from every strand ID's
// draws, so the strands of a clump draw alike; a strand in no clump (below 0) its own ID. Null
// without the channel.
std::shared_ptr<const std::vector<std::uint64_t>> clumpDrawKeys(const StrandSet& in, const std::string& channel);
// Each strand's clump's spot (Wind's coherence clump, StageInputs::drawSpots): the mean root of the
// strands of its key (`keys`, clumpDrawKeys'), of its core strands where it has any (the same at
// every preview density).
std::shared_ptr<const std::vector<Vec3f>> clumpSpots(const StrandSet& in, const std::vector<std::uint64_t>& keys);
// Each strand's bending length over a 70 micron hair's, by its width at its root (Gravity's, Wind's
// and Jiggle's byWidth; StageInputs::bendScales): a round fibre's (EI / rho A g)^(1/3) goes as its
// width to the two thirds; its width in real centimetres (times hairScale) over 0.007, the scale
// held to 0.1-10. Null when the strands carry no widths of their own (every one a 70 micron hair).
std::shared_ptr<const std::vector<float>> widthBendScales(const StrandSet& in, double hairScale);

// A param holding a map of its own, or that or a field plugged in (as its node's evaluation reads it).
bool ownMap(const ParamSet& params, const std::string& name);
bool mappedParam(const ParamSet& params, const std::string& name);
// A Noise counting its frequency per strand (frequencyPer strand), not per scene unit, along the
// hair: each strand `frequency` waves whatever its length (look.slang noisePerLength off).
bool noisePerStrand(const ParamSet& params);
// Direction's mapped params of inclination, roll, strength, inclinationRandom and rollRandom (its
// fields holding their values, in this order); a param of none: kDirectionNumber (look.slang
// directionParam).
std::vector<std::string> directionMapped(const ParamSet& params);
constexpr int kDirectionNumber = 12;
// The params a stage's two mapped fields are read for (StageFields::field; look_stages.inc, a
// Direction's the ones it maps), "" none.
std::array<std::string, kMappedFields> mappedParams(StageKind kind, const ParamSet& params);
// The params stage `kind`'s mapped fields are read for, in order (look_stages.inc's `mapped`;
// a Direction's: directionMapped).
std::vector<std::string> stageMappedNames(StageKind kind);
// Whether field `i`'s values may vary along the strands (read per point where they do).
bool mappedPerPoint(StageKind kind, int i);
// Noise's Hold at Braid Seams (holdAtBraidSeams on: seamHold, seamFalloff; issue 148): its
// amplitude's values as read (field 0; a plain number: none) times
// 1 - seamHold * smoothstep(braidIntersection, 0, seamFalloff) at each point of `in` (the strands
// `which` alone, a view's: by the whole set's points), the channel a Braid before it writes, per
// point. Any other stage, the hold off, or no such channel: as read. Every engine takes the field
// so (the CPU's run, the GPU preview's chain): the kernels see one more mapped amplitude.
void holdAtBraidSeams(StageKind kind, const ParamSet& params, const StrandSet& in, const std::vector<std::uint32_t>* which,
                      FieldValues* amplitude);

// The frames Bend, Direction, Transform and Displace take (RootInputs): each strand's scalp normal
// and U direction at its root (none off the scalp), 8 floats a strand into `to` (every one written).
// The CPU engine writes them into its own memory where a run gives none (look_engine.cpp).
void writeRootFrames(const StrandSet& in, const ScalpMesh* scalp, float* to, const std::vector<std::uint32_t>* which = nullptr);  // which: those strands alone, in that order
std::shared_ptr<const RootInputs> rootInputs(const StrandSet& in, const ScalpMesh* scalp);
// Twist's axes (TwistInputs, as TwistOp makes them): around the curves of `axes` (two points or more,
// resampled by arc length) each strand's nearest by its root (`nearestByKernel`: left to TwistCS, its
// root words other than any root); else around each clump's middle (by `channel`: its core
// strands, preview_core.h). Null with *why where the strands carry no such channel. `which` (around
// axes, not by kernel): those strands alone, a strand's words at its place in the list (an engine's
// view, LookEngine::setBaseView).
std::shared_ptr<TwistInputs> twistInputs(const StrandSet& in, const GuideSet* axes, const std::string& channel, bool nearestByKernel,
                                         std::string* why, const std::vector<std::uint32_t>* which = nullptr);
// Tangle's partners as the kernel takes them (TangleInputs) from its operator's (operator_state.h
// TangleState, on `in`).
std::shared_ptr<TangleInputs> tangleInputs(const StrandSet& in, const TangleState& state);
// Collide's surfaces' fields as tables (CollideInputs): `meshes` (the scalp, then the collider: two at
// most), their fields at the offset (collisionField), `colliders` a bit each for the collider input's;
// tables for offsets up to the most the fields' cells settle (a dragged offset the kernel's number).
// Null with *why where a surface has no field or tables the kernel reads (the CPU's). `rests` (the
// CPU engine's: per mesh, RestPoseCollision for a deformed one, its field null; empty: none) with
// `maxDepth` and `searchRadius`: those asked through the host (CollideHost; its roots: the caller's,
// collideHostRoots); with `exact` (method exact) every mesh without a field or rest pose too, asked
// of the mesh itself.
std::shared_ptr<CollideInputs> collideInputs(const std::vector<MeshPtr>& meshes, std::uint32_t colliders,
                                             const std::vector<DistanceFieldPtr>& fields, float offset, std::string* why,
                                             const std::vector<std::shared_ptr<const RestPoseCollision>>& rests = {}, float maxDepth = 0.0f,
                                             float searchRadius = 0.0f, bool exact = false);
// `inputs` with its host's roots: the strands `in`'s (`which`: those alone, in that order).
std::shared_ptr<CollideInputs> collideHostRoots(const CollideInputs& inputs, const StrandSet& in,
                                                const std::vector<std::uint32_t>* which = nullptr);
// RestoreLength's reference (RestoreInputs) for the strands `in`: each strand's reference curve by
// its ID (`refStrands`', else `refGuides`'), resampled to its point count, its segments' lengths and
// first segment (a strand without one: -1, left as it is); `longest` the longest reference, `found`
// whether there is any (null: not asked). `which`: those strands alone (an engine's view), their
// first segments at their places in the list, their lengths at their points (the rest 0).
std::shared_ptr<RestoreInputs> restoreInputs(const StrandSet& in, const StrandSet* refStrands, const GuideSet* refGuides, float* longest,
                                             bool* found = nullptr, const std::vector<std::uint32_t>* which = nullptr);
// Smooth's window ends (SmoothOp's, the same for every strand: its three boxes `smoothWidth` cells
// wide over the reflected period of 2 x `cells` cells), each cell's upper end, then each one's
// lower: whole periods before it, how far into its cell, and the cell (24 bytes each: the CPU
// engine hands them to look.slang SmoothCS as they are).
struct SmoothEnd {
    double turns = 0.0;
    double into = 0.0;
    std::uint32_t cell = 0, unused = 0;
};
double smoothWidth(float scale, std::size_t cells);
std::vector<SmoothEnd> smoothEnds(float scale, std::size_t cells);
// Flow's field and roots as the kernel takes them (FlowInputs, its tables the caller's) for the
// strands `in` traced over `scalp` (null: none) along `field` (null: no arrows), as FlowOp reads them.
std::shared_ptr<FlowInputs> flowInputs(const StrandSet& in, const ScalpMesh* scalp, std::shared_ptr<const FlowField> field,
                                       const std::vector<std::uint32_t>* which = nullptr);  // which: those strands alone, in that order
// Jiggle's lags as the kernel takes them (JiggleInputs) from its operator's (operator_state.h
// jiggleLags, over `scalp`) for the strands `in`.
// With `lags`' bands (a Jiggle's version 2): each strand's lag and turn at its own frequency
// (hairFrequencyHz of its length times `hairScale` in centimetres, at `stiffness`), between the two
// bands it falls between; its turn a record of its own, after the faces'.
// `bendScales` (null: none): each strand's of `in` (widthBendScales), its stiffness times its cube.
std::shared_ptr<JiggleInputs> jiggleInputs(const StrandSet& in, const ScalpMesh& scalp, const JiggleLags& lags,
                                           const std::vector<std::uint32_t>* which = nullptr,  // which: those strands alone, in that order
                                           double stiffness = 1.0, double hairScale = 1.0,
                                           const std::vector<float>* bendScales = nullptr);
// Curl's clumps as the kernel takes them (CurlInputs, coherence clump), found on the strands `in` by
// the channel `channel` as CurlOp finds them, their frames from `scalp`'s normals (null: none), their
// draws by `seed`; null without the channel.
std::shared_ptr<CurlInputs> curlInputs(const StrandSet& in, const ScalpMesh* scalp, const std::string& channel, std::uint64_t seed);
// MeshCut's mesh as the kernel takes it (its ray tree; none for no mesh).
std::shared_ptr<MeshCutInputs> meshCutInputs(const MeshPtr& mesh);
// Part's sides (PartInputs, its reach 0: the caller's): each strand's side of `lines` (only the part
// `only` where named) from its root on the rest scalp, the way away from it and how far; none `within`
// or farther (an operator's own width: the strands it leaves; the preview's every one, a width dragged).
std::shared_ptr<PartInputs> partInputs(const StrandSet& in, const PartLines* lines, const ScalpMesh* scalp, const std::string& only,
                                       float within = std::numeric_limits<float>::infinity(),
                                       const std::vector<std::uint32_t>* which = nullptr);  // which: those strands alone, in that order

}  // namespace groomlab::gpu
