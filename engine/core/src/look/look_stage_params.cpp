// SPDX-License-Identifier: Apache-2.0
#include "groomlab/look/look_stage_params.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <map>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <variant>

#include "groomlab/curve.h"
#include "groomlab/field.h"
#include "groomlab/flow.h"
#include "groomlab/guide_set.h"
#include "groomlab/map_ref.h"
#include "groomlab/parallel.h"
#include "groomlab/parts.h"
#include "groomlab/point_index.h"
#include "groomlab/preview_core.h"
#include "groomlab/random.h"

namespace groomlab::gpu {

bool StageParamReader::constantVector(const std::string& param, Vec3f* out) const {
    try {
        const VectorField field(params_, param, nullptr);
        *out = field.constant();
        return field.isConstant();
    } catch (const std::exception&) {
        return false;
    }
}

bool StageParamReader::mappable(const std::string& param, float* value, std::string*) const {
    *value = mappedParam(params_, param) ? 1.0f : static_cast<float>(number(param));
    return true;
}

// The first version of a node of `kind` reading its profiles (and its start, end and span along the
// strand) by arc length, each point's share of its strand's length; 0: none does. Before it, by
// point index: strands with points bunched along them took the profile where the points are, not
// where along the hair. (Gravity's stiffness, Width's and Displace's profiles always were by arc.)
int profileByArcSince(StageKind kind) {
    switch (kind) {
        case StageKind::Clump:
        case StageKind::Noise:
        case StageKind::Blend:
        case StageKind::Flyaway: return 3;
        case StageKind::Part:
        case StageKind::Wind:
        case StageKind::Twist:
        case StageKind::BlendNeighbors:
        case StageKind::Collide:
        case StageKind::Tangle:
        case StageKind::Jiggle:
        case StageKind::Smooth:
        case StageKind::SelfCollide:
        case StageKind::Static:
        case StageKind::Bend: return 2;
        default: return 0;
    }
}

bool readStageParams(StageKind kind, const StageParamReader& r, StageParams* s, std::string* why) {
    // (A reader without the node's version: an older one's, by point index.)
    s->rampByArc = profileByArcSince(kind) > 0 && r.nodeVersion >= profileByArcSince(kind);
    const ParamSet& params = r.params();
    auto number = [&](const char* name) { return r.number(name); };
    auto mappable = [&](const char* name, float* value) { return r.mappable(name, value, why); };
    switch (kind) {
        case StageKind::Length: {
            if (!mappable("keep", &s->value[0]) || !mappable("fraction", &s->value[1])) return false;
            s->value[2] = 0.0f;  // (the least a trimmed strand loses)
            // (randomness, field 2: clamped to 0-1 by the kernel.)
            if (!mappable("randomness", &s->value[3])) return false;
            // set (flag 0): `length` (field 3); the minimum, the new growth's share and longest; and
            // flag 1: extending past the strand's length (version 2).
            if (!mappable("length", &s->value2[0])) return false;
            s->value2[1] = static_cast<float>(std::max(params.has("minLength") ? number("minLength") : 0.0, 0.0));
            s->value2[2] = static_cast<float>(std::clamp(params.has("newGrowth") ? number("newGrowth") : 0.0, 0.0, 1.0));
            s->value2[3] = static_cast<float>(std::max(params.has("newGrowthLength") ? number("newGrowthLength") : 0.0, 0.0));
            s->flag[0] = params.has("mode") && params.getString("mode") == "set" ? 1 : 0;
            s->flag[1] = r.nodeVersion == 1 ? 0 : 1;
            return true;
        }
        case StageKind::Interpolate:
            // take length (flag2 1): each strand's own shape scaled to the guides' length (the CPU
            // engine's; the GPU preview's: the CPU's).
            if (params.getString("take") != "shape" && !r.lengthAlone) {
                *why = r.name() + " takes the guides' length alone: the CPU's";
                return false;
            }
            if (params.getBool("fillTubes") && !r.tubes) {
                *why = r.name() + " fills the guides' tubes (fillTubes): the CPU's";
                return false;
            }
            if (params.has("keepCurls") && !r.curls && params.getString("take") == "shape" &&
                (mappedParam(params, "keepCurls") || number("keepCurls") > 0.0)) {
                *why = r.name() + " keeps the guides' curls (keepCurls): the CPU's";
                return false;
            }
            // followBends (field 0; value 1 its number, the clearance's constants after it): BendsCS
            // after the blend (and its clearance walk).
            s->value[1] = 0.0f;
            if (params.has("followBends") && params.getString("take") == "shape" && !mappable("followBends", &s->value[1])) return false;
            s->value[0] = static_cast<float>(number("limitDistance"));
            s->flag[0] = static_cast<int>(r.samples);
            s->flag[1] = 1;  // (each blended strand its guides' blended length: blending guides that point apart never shortens it)
            s->flag2[1] = params.getString("take") == "length" ? 1 : 0;
            s->value2[2] = params.getString("blend") == "directions" ? 1.0f : 0.0f;  // (look.slang blendsDirections)
            s->value2[3] = 1.0f;  // (the clearance walk asks every point)
            s->ramp = r.ramp("falloff");
            return true;
        case StageKind::Clump: {
            // Its strength and volumize mapped, and (fields 2-6, read at each strand) its flatness,
            // repelRadius, strengthRandom, volumizeRandom and tipContinuity; the rest numbers
            // and choices (clumpShape).
            if (!mappable("strength", &s->value[0]) || !mappable("volumize", &s->value[1])) return false;
            clumpShape(params, [&](const char* name) { return number(name); }, s);
            // keepLength walking along the pull's shape (version 4: look.slang keepLengthAlongPull).
            if (s->value[3] != 0.0f && (r.nodeVersion == 0 || r.nodeVersion >= 4)) s->value[3] = 2.0f;  // (0: the newest)
            // Past a center's tip on along its bend and twist, tipContinuity's share of it (version 5,
            // field 6 per strand: look.slang tipWalkStart; before, straight on).
            s->value2[3] = 0.0f;
            if ((r.nodeVersion == 0 || r.nodeVersion >= 5) && params.has("tipContinuity") && !mappable("tipContinuity", &s->value2[3])) {
                return false;
            }
            float repelRadius = 0.0f;
            if (!mappable("flatness", &s->value[2]) || !mappable("repelRadius", &repelRadius) || !mappable("strengthRandom", &s->value2[0]) ||
                !mappable("volumizeRandom", &s->value2[1])) {
                return false;
            }
            std::memcpy(&s->flag[0], &repelRadius, sizeof(float));  // the kernel reads its bits as a float
            s->ramp = r.ramp("profile");
            s->ramp2 = r.ramp("volumizeProfile");
            return true;
        }
        case StageKind::Noise: {
            if (!mappable("amplitude", &s->value[0]) || !mappable("fraction", &s->value[2]) || !mappable("frequency", &s->value[1])) {
                return false;
            }
            s->flag[0] = static_cast<int>(std::floor(number("octaves")));
            s->flag[1] = params.getString("coherence") == "world" ? 1 : 0;
            s->flag[2] = params.getString("mode") == "kinky" ? 1 : 0;
            s->flag[3] = params.getBool("keepLength") ? 1 : 0;  // (look.slang keepLengthOf; saved version 2 nodes: off)
            // Strand space by arc length, per scene unit (version 3: look.slang noisePerLength), unless
            // frequencyPer strand: each strand `frequency` waves, as nodes before version 3.
            s->value[3] = r.nodeVersion == 1 || r.nodeVersion == 2 || noisePerStrand(params) ? 0.0f : 1.0f;
            s->ramp = r.ramp("profile");  // a plugged curve too
            s->tabled = true;
            return true;
        }
        case StageKind::Width: {
            if (!mappable("width", &s->value[0]) || !mappable("randomness", &s->value[1])) return false;
            // The tip's taper (a length; 0: none, as nodes saved at version 1) and the share cut blunt.
            s->value[2] = static_cast<float>(std::max(params.has("tipTaper") ? number("tipTaper") : 0.0, 0.0));
            s->value[3] = static_cast<float>(std::clamp(params.has("cut") ? number("cut") : 0.0, 0.0, 1.0));
            s->ramp = r.ramp("profile");
            return true;
        }
        case StageKind::Part: {
            if (!mappable("strength", &s->value[0]) || !mappable("width", &s->value[1])) return false;
            s->flag[0] = r.nodeVersion == 1 ? 1 : 0;  // (look.slang PartCS: each segment turned on its own)
            s->ramp = r.ramp("profile");
            s->tabled = true;
            return true;
        }
        case StageKind::Gravity: {
            // The direction a world vector (as every strand takes it, normalized as the CPU
            // does); one per strand (an expression, a painted color set) is the CPU's.
            bool constant = false;
            Vec3f down;
            try {
                const VectorField direction(params, "direction", nullptr);
                constant = direction.isConstant();
                down = direction.constant();
            } catch (const std::exception&) {
                constant = false;
            }
            if (!r.directions && !constant) {
                *why = r.name() + " takes its direction per strand (the CPU's)";
                return false;
            }
            if (r.directions) down = Vec3f{};  // (each strand's: StageInputs::directions)
            if (!mappable("strength", &s->value[0]) || !mappable("stiffness", &s->value[1])) return false;
            // Version 2 (look.slang GravityCS: by real lengths): its hair scale. (A reader without
            // the node's version: version 1's.)
            s->flag[0] = r.nodeVersion >= 2 ? 1 : 0;
            s->value[2] = static_cast<float>(std::max(number("hairScale"), 1e-4));
            if (!(down.length() < 1e-6f)) {
                const Vec3f unit = down.normalized();
                s->value2[0] = unit.x;
                s->value2[1] = unit.y;
                s->value2[2] = unit.z;
            }
            s->ramp = r.ramp("stiffnessProfile");  // by the arc's share (its keys)
            return true;
        }
        case StageKind::Flyaway: {
            if (!mappable("distance", &s->value[0]) || !mappable("fraction", &s->value[1])) return false;
            if (!mappable("frequency", &s->value[2]) || !mappable("start", &s->value[3]) || !mappable("standOut", &s->value2[0]) ||
                !mappable("lengthen", &s->value2[1])) {
                return false;
            }
            s->flag[0] = 1;  // the stray's noise: one octave
            return true;
        }
        case StageKind::Collide: {
            if (params.getString("method") != "field" && !r.exactHost) {
                *why = r.name() + " asks the mesh at every point (method exact: the CPU's)";
                return false;
            }
            const auto offset = static_cast<float>(number("offset"));
            const auto maxDepth = static_cast<float>(params.getDouble("maxDepth"));
            s->value[0] = offset;
            s->value[1] = maxDepth;
            s->value[2] = std::max(offset, maxDepth) * 1.001f + 1e-6f;  // CollideOp's search radius
            s->flag[0] = static_cast<int>(params.getInt("iterations"));
            s->value2[1] = static_cast<float>(params.getDouble("softness"));
            return true;
        }
        case StageKind::Wind: {
            // At the reader's time, as WindOp works it out: how far the gusts travelled along the
            // direction and the flutter's phase (in double, as the CPU's, then rounded to floats as
            // it rounds them).
            if (!mappable("strength", &s->value[0])) return false;
            // Version 2 (look.slang WindCS: real hair against the push): the hair scale cubed in the
            // strength (the bend goes as the lengths cubed over hair's bending length's).
            if (r.nodeVersion != 1) {
                const double hairScale = std::max(number("hairScale"), 1e-4);
                s->value[0] *= static_cast<float>(hairScale * hairScale * hairScale);
            }
            const double gustSize = number("gustSize");
            const auto frequency = static_cast<float>(gustSize > 0.0 ? 1.0 / gustSize : 0.0);  // (the gusts' noise features a unit)
            const double speed = number("speed");
            if (!mappable("gust", &s->value[1]) || !mappable("turbulence", &s->value[3])) return false;
            s->value[2] = frequency;
            const Vec3f direction = params.getVec3("direction");
            const Vec3f dir = direction.length() < 1e-6f ? Vec3f{} : direction.normalized();
            const WindPhase phase = windPhase(dir, frequency, speed, r.time, r.framesPerSecond, params.getBool("loop"),
                                              static_cast<double>(params.getInt("loopStart")), static_cast<double>(params.getInt("loopEnd")),
                                              r.nodeVersion == 0 || r.nodeVersion >= 2);
            auto bits = [](int* to, float v) { std::memcpy(to, &v, sizeof(float)); };  // the kernel reads them as floats
            if (!(direction.length() < 1e-6f)) {
                s->value2[0] = dir.x;
                s->value2[1] = dir.y;
                s->value2[2] = dir.z;
                if (phase.looped) {
                    bits(&s->flag[0], phase.angle);
                    bits(&s->flag[1], phase.turnsPer);
                    s->flag[3] = 1;
                    bits(&s->flag2[0], phase.across1.x);
                    bits(&s->flag2[1], phase.across1.y);
                    bits(&s->flag2[2], phase.across1.z);
                    bits(&s->flag2[3], phase.radius);
                } else {
                    bits(&s->flag[0], phase.shift.x);
                    bits(&s->flag[1], phase.shift.y);
                    bits(&s->flag[2], phase.shift.z);
                }
                if (r.nodeVersion == 1) s->flag[3] |= 2;  // (look.slang WindCS: each segment turned on its own)
                // Coherent by clump: the gusts read at each strand's clump's spot (its strand data).
                if (params.has("coherence") && params.getString("coherence") == "clump") s->flag[3] |= 4;
            }
            s->value2[3] = phase.flutterPhase;
            s->ramp = r.ramp("profile");
            s->tabled = true;
            return true;
        }
        // ---- The shapers working on each strand alone ----
        case StageKind::Blend: {
            // BlendOp: mix (field 0, per point allowed) and its profile by point index.
            if (params.has("mode") && params.getString("mode") == "chance") {
                *why = r.name() + " picks each strand a or b by chance (the CPU's)";
                return false;
            }
            if (!mappable("mix", &s->value[0])) return false;
            s->ramp = r.ramp("profile");
            s->tabled = true;
            s->flag[0] = params.getBool("keepLength") ? 1 : 0;
            s->flag[1] = r.nodeVersion == 1 || r.nodeVersion == 2 ? 1 : 0;  // (look.slang BlendCS: each point snapped)
            return true;
        }
        case StageKind::Roll: {
            // (look.slang RollCS.)
            if (!mappable("length", &s->value[0]) || !mappable("radius", &s->value[1]) || !mappable("randomness", &s->value[2])) {
                return false;
            }
            s->value[3] = std::clamp(static_cast<float>(number("tighten")), 0.0f, 0.95f);
            const std::string way = params.getString("way");
            s->flag[0] = way == "under" ? 0 : way == "out" ? 1 : 2;
            const Vec3f direction = r.vector("direction");
            s->value2[0] = direction.x;
            s->value2[1] = direction.y;
            s->value2[2] = direction.z;
            return true;
        }
        case StageKind::Bend:
        case StageKind::Direction:
        case StageKind::Displace: {
            // The direction one world vector (as every strand takes it); one per strand (an
            // expression) is the CPU's.
            Vec3f direction;
            if (r.directions && kind == StageKind::Direction) {
                *why = r.name() + ": its mapped params are its fields, not a direction per strand";
                return false;
            }
            if (r.directions) {
                direction = Vec3f{};  // (each strand's: StageInputs::directions)
            } else if (!r.constantVector("direction", &direction)) {
                *why = r.name() + " takes its direction per strand (the CPU's)";
                return false;
            }
            if (kind == StageKind::Bend) {
                if (!mappable("angle", &s->value[0]) || !mappable("start", &s->value[1]) || !mappable("end", &s->value[2]) ||
                    !mappable("randomness", &s->value[3])) {
                    return false;
                }
                const std::string along = params.getString("along");
                s->flag[0] = along == "normal" ? 0 : along == "direction" ? 2 : 1;
                s->value2[0] = direction.x;
                s->value2[1] = direction.y;
                s->value2[2] = direction.z;
            } else if (kind == StageKind::Direction) {
                // Its mapped params' fields, in directionMapped's order: each param's field, or
                // kDirectionNumber (look.slang directionParam's slots: flag 1-3, flag2 0-1).
                const std::vector<std::string> fields = directionMapped(params);
                const char* const names[5] = {"lift", "roll", "strength", "liftRandom", "rollRandom"};
                float* const values[5] = {&s->value[0], &s->value[1], &s->value[2], &s->value[3], &s->value2[3]};
                int* const slots[5] = {&s->flag[1], &s->flag[2], &s->flag[3], &s->flag2[0], &s->flag2[1]};
                for (int i = 0; i < 5; ++i) {
                    if (!mappable(names[i], values[i])) return false;
                    const auto at = std::find(fields.begin(), fields.end(), names[i]);
                    *slots[i] = at == fields.end() ? kDirectionNumber : static_cast<int>(at - fields.begin());
                }
                s->value2[0] = direction.x;
                s->value2[1] = direction.y;
                s->value2[2] = direction.z;
                s->flag[0] = params.getString("along") == "tangent" ? 1 : 0;
                s->flag2[2] = r.nodeVersion == 1 || r.nodeVersion == 2 ? 0 : 1;  // (version 3: at most 90 degrees)
            } else {
                if (!mappable("distance", &s->value[0])) return false;
                s->flag[0] = params.getString("along") != "direction" ? 1 : 0;
                s->flag[1] = params.getBool("keepLength") ? 1 : 0;
                const Vec3f unit = direction.length() > 1e-6f ? direction.normalized() : Vec3f{};  // (DisplaceOp's `unit`)
                s->value2[0] = unit.x;
                s->value2[1] = unit.y;
                s->value2[2] = unit.z;
                s->ramp = r.ramp("profile");
                s->tabled = true;
            }
            return true;
        }
        case StageKind::Transform: {
            if (!mappable("scale", &s->value[0])) return false;
            const Vec3f translate = r.vector("translate"), rotate = r.vector("rotate"), pivot = r.vector("pivot");
            const Vec3f translateRandom = r.vector("translateRandom"), rotateRandom = r.vector("rotateRandom");
            if (!mappable("scaleRandom", &s->value[1])) return false;
            const float scaleRandom = s->value[1];
            const Vec3f zero;
            s->flag[0] = params.getString("space") == "world" ? 1 : 0;
            s->flag[2] = translateRandom != zero ? 1 : 0;
            s->flag[3] = rotateRandom != zero ? 1 : 0;
            // Nothing to do (TransformOp's `identity`: its input handed on as it came).
            s->flag[1] = translate == zero && rotate == zero && !s->flag[2] && !s->flag[3] && scaleRandom <= 0.0f &&
                                 !mappedParam(params, "scale") && !mappedParam(params, "scaleRandom") && s->value[0] == 1.0f
                             ? 1
                             : 0;
            const Vec3f* rows[4] = {&rotate, &pivot, &translateRandom, &rotateRandom};
            for (int i = 0; i < 4; ++i) {
                s->more[i * 4] = rows[i]->x;
                s->more[i * 4 + 1] = rows[i]->y;
                s->more[i * 4 + 2] = rows[i]->z;
            }
            s->value2[0] = translate.x;
            s->value2[1] = translate.y;
            s->value2[2] = translate.z;
            return true;
        }
        case StageKind::Twist: {
            if (!mappable("turns", &s->value[0])) return false;
            s->flag[2] = params.getBool("keepLength") ? 1 : 0;  // (look.slang keepLengthOf; saved version 1 nodes: off)
            s->flag[3] = r.nodeVersion == 1 ? 1 : 0;  // (look.slang TwistCS: the profile scales the angle reached)
            s->ramp = r.ramp("profile");
            s->tabled = true;
            return true;
        }
        // ---- The shapers reading their neighbours (their neighbours their operators' own) ----
        case StageKind::Smooth: {
            if (!mappable("strength", &s->value[0])) return false;
            const float scale = std::clamp(static_cast<float>(number("scale")), 0.0f, 1.0f);
            s->value[1] = scale;
            // Its cells along a strand's length: four to the deviation (scale x its length), 8 to 128.
            s->flag[0] = static_cast<int>(std::clamp(std::ceil(4.0f / std::max(scale, 1e-3f)), 8.0f, 128.0f));
            s->ramp = r.ramp("profile");
            s->tabled = true;
            return true;
        }
        case StageKind::BlendNeighbors:
            if (!mappable("strength", &s->value[0])) return false;
            s->flag[0] = params.getBool("keepLength") ? 1 : 0;
            s->ramp = r.ramp("profile");
            s->tabled = true;
            return true;
        case StageKind::SculptStrands:
            // How much of each strand's edit (its turns and length factors that share of it).
            s->value[0] = static_cast<float>(number("strength"));  // (a drag's value)
            return true;
        case StageKind::Tangle:
            if (!mappable("strength", &s->value[0]) || !mappable("start", &s->value[1]) || !mappable("span", &s->value[2]) ||
                !mappable("reach", &s->value[3])) {
                return false;
            }
            return true;
        case StageKind::RestoreLength: {
            // Its mode; a reference a stage of the run makes (flag[1]): the preview's to say.
            const std::string mode = params.getString("mode");
            s->flag[0] = mode == "scale" ? 1 : mode == "even" ? 2 : 0;
            return true;
        }
        case StageKind::MeshCut:
            if (!mappable("offset", &s->value[0])) return false;
            s->flag[0] = params.getString("keep") == "inside" ? 1 : 0;
            return true;
        case StageKind::Jiggle: {
            // Its lags the caller's (JiggleInputs); the springs' numbers in double too, as JiggleOp
            // weighs the frames by them (more[0-1], [2-3]).
            if (!mappable("strength", &s->value[0])) return false;
            const double frequency = number("frequency"), damping = number("damping");
            s->value[1] = static_cast<float>(frequency);
            s->value[2] = static_cast<float>(damping);
            std::memcpy(&s->more[0], &frequency, sizeof frequency);
            std::memcpy(&s->more[2], &damping, sizeof damping);
            s->flag[0] = static_cast<int>(params.getInt("history"));
            s->ramp = r.ramp("profile");
            s->tabled = true;
            return true;
        }
        case StageKind::Curl: {
            const std::string shape = params.getString("shape");
            s->flag[2] = params.getString("coherence") == "clump" ? 1 : 0;  // each clump as one (CurlInputs)
            if (shape == "coil") {
                // A coil's radius: coilWidths strand widths at each point (its values: the widths).
                s->value[0] = static_cast<float>(number("coilWidths"));
            } else if (!mappable("radius", &s->value[0])) {
                return false;
            }
            // (frequency, randomness, phase, phaseRandom, spacingRandom and weight: fields 1-6, per
            // strand; by clump, its first core strand's: look.slang curlNumbersAt.)
            if (!mappable("frequency", &s->value[1]) || !mappable("randomness", &s->value[2]) || !mappable("phase", &s->value[3])) {
                return false;
            }
            s->flag[0] = shape == "wave" ? 1 : shape == "zigzag" ? 2 : shape == "coil" ? 3 : 0;
            float phaseRandom = 0.0f;
            if (!mappable("phaseRandom", &phaseRandom)) return false;
            std::memcpy(&s->flag[1], &phaseRandom, sizeof(float));  // the kernel reads its bits as a float
            s->ramp = r.ramp("profile");
            s->tabled = true;
            // The spacing: spacingRandom, and a frequencyProfile other than 1 everywhere (the angle
            // by the profiled arc: CurlOp's `profiled`).
            // (spacingRandom clamped to 0-1 by the kernel.)
            if (!mappable("spacingRandom", &s->value2[0])) return false;
            // Keeping the hair's length (look.slang curlStrandKeepingLength; saved version 1 nodes: off).
            s->value2[2] = params.getBool("keepLength") ? 1.0f : 0.0f;
            // A helix's or coil's flatness and the share winding left (look.slang curlFlatness,
            // curlHand; a wave and a zigzag read neither).
            if (shape == "helix" || shape == "coil") {
                s->more[0] = std::clamp(static_cast<float>(number("flatness")), 0.0f, 1.0f);
                s->more[1] = std::clamp(static_cast<float>(number("leftHanded")), 0.0f, 1.0f);
            }
            // Version 3 (look.slang curlMore): the lock (coherence clump), switchbacks and skips
            // (helix and coil; their shares fields 7 and 8, mapped: these their multipliers). A node
            // saved before does nothing with them until upgraded (ParamSpec::addedIn).
            float switchbacks = 0.0f, skips = 0.0f;
            if (!mappable("switchbacks", &switchbacks) || !mappable("skips", &skips)) return false;
            if (r.nodeVersion == 0 || r.nodeVersion >= 3) {  // (0: the newest)
                if (s->flag[2] != 0) {
                    s->more[2] = std::clamp(static_cast<float>(number("lockAt")), 0.0f, 1.0f);
                    s->more[3] = std::clamp(static_cast<float>(number("lockBlend")), 0.0f, 1.0f);
                    s->more[4] = std::clamp(static_cast<float>(number("lockAtRandom")), 0.0f, 1.0f);
                }
                if (shape == "helix" || shape == "coil") {
                    s->more[5] = std::clamp(static_cast<float>(number("switchbackAt")), 0.0f, 1.0f);
                    s->more[6] = std::clamp(static_cast<float>(number("switchbackAtRandom")), 0.0f, 1.0f);
                    s->more[7] = std::max(static_cast<float>(number("switchbackTurns")), 0.05f);
                    s->more[8] = std::clamp(static_cast<float>(number("doubleSwitchbacks")), 0.0f, 1.0f);
                    s->more[9] = std::max(static_cast<float>(number("skipOffset")), 0.0f);
                    s->more[10] = std::max(static_cast<float>(number("skipTurns")), 0.1f);
                    s->more[11] = std::max(switchbacks, 0.0f);
                    s->more[12] = std::max(skips, 0.0f);
                }
            }
            s->ramp2 = r.ramp("frequencyProfile");
            s->flag2[0] = std::any_of(s->ramp2.keys.begin(), s->ramp2.keys.end(), [](const auto& k) { return k.second != 1.0f; }) ? 1 : 0;
            s->hasRamp2 = s->flag2[0] != 0;
            // Weighted curls (CurlOp's weight: the turns spread where hair hangs below them) and the
            // unit weightDirection (none without a direction). Version 2, as real hair (look.slang
            // curlLoadScale, value2[3] 1): weight 1.3 / l^3, l hair's gravito-bending length in cm;
            // version 1: the weight over kWeightTurns (10). Mapped: those its values' multiplier.
            s->value2[3] = r.nodeVersion == 1 ? 0.0f : 1.0f;
            const Vec3f weightDirection = r.vector("weightDirection");
            if (weightDirection.length() > 0.0f) {
                const Vec3f down = weightDirection.normalized();
                float weight = 0.0f;
                if (!mappable("weight", &weight)) return false;
                constexpr double kLength = 4.6;  // (look.slang GRAVITY_LENGTH_CM)
                const double scale = r.nodeVersion == 1 ? 0.1 : 1.3 / (kLength * kLength * kLength);
                s->value2[1] = static_cast<float>(std::max(0.0, static_cast<double>(weight)) * scale);
                std::memcpy(&s->flag2[1], &down.x, sizeof(float));  // the kernel reads their bits as floats
                std::memcpy(&s->flag2[2], &down.y, sizeof(float));
                std::memcpy(&s->flag2[3], &down.z, sizeof(float));
            }
            return true;
        }
        case StageKind::SelfCollide: {
            if (params.has("mode") && params.getString("mode") == "locks") {
                *why = r.name() + " presses locks against each other (mode locks): the CPU's";
                return false;
            }
            if (!mappable("strength", &s->value[0])) return false;
            const double packing = std::max(number("packing"), 1e-3);  // (as SelfCollideOp reads it)
            s->value[1] = static_cast<float>(packing);
            std::memcpy(&s->more[0], &packing, sizeof packing);  // (the CPU's kernels take it in double)
            // Overpacked past it: the hair's fixed point (2^32 a unit) above ceil(packing 2^32).
            const auto limit = static_cast<std::uint64_t>(std::ceil(packing * 4294967296.0));
            s->flag2[0] = static_cast<int>(static_cast<std::uint32_t>(limit));
            s->flag2[1] = static_cast<int>(static_cast<std::uint32_t>(limit >> 32));
            s->ramp = r.ramp("profile");
            s->tabled = true;
            return true;
        }
        case StageKind::Static:
            if (!mappable("strength", &s->value[0])) return false;
            // (randomness, field 1: clamped to 0-1 by the kernel.)
            if (!mappable("randomness", &s->value[1])) return false;
            s->ramp = r.ramp("profile");
            s->tabled = true;
            return true;
        case StageKind::Flow:
            // FlowOp's numbers: the lift in degrees (its multiplier), its jitter in radians (its
            // multiplier: a map's values in degrees).
            if (!mappable("lift", &s->value[0]) || !mappable("bend", &s->value[1]) || !mappable("rollRandom", &s->value[2])) return false;
            s->value[2] *= 0.0174532925f;
            return true;
        default: *why = r.name() + ": not a stage read here"; return false;
    }
}

std::shared_ptr<ClumpInputs> clumpInputs(std::shared_ptr<const std::vector<std::uint32_t>> assigned, std::vector<Vec3f> curves,
                                         std::vector<Vec3f> normals, const std::vector<StrandId>& ids, std::uint64_t seed) {
    return clumpInputs(std::move(assigned), std::make_shared<const std::vector<Vec3f>>(std::move(curves)),
                       std::make_shared<const std::vector<Vec3f>>(std::move(normals)), ids, seed);
}

std::shared_ptr<ClumpInputs> clumpInputs(std::shared_ptr<const std::vector<std::uint32_t>> assigned,
                                         std::shared_ptr<const std::vector<Vec3f>> curves, std::shared_ptr<const std::vector<Vec3f>> normals,
                                         const std::vector<StrandId>& ids, std::uint64_t seed, const std::vector<float>* lockRadius,
                                         float packing) {
    auto made = std::make_shared<ClumpInputs>();
    made->assigned = std::move(assigned);
    made->centers = ids.size();
    made->curves = std::move(curves);
    made->normals = std::move(normals);
    made->variation = clumpVariation(ids, seed, lockRadius, packing);
    return made;
}

std::shared_ptr<const std::vector<float>> clumpVariation(const std::vector<StrandId>& ids, std::uint64_t seed,
                                                         const std::vector<float>* lockRadius, float packing) {
    const bool packs = packing > 0.0f && lockRadius && lockRadius->size() == ids.size();
    auto variation = std::make_shared<std::vector<float>>(ids.size() * 4, 0.0f);
    for (std::size_t c = 0; c < ids.size(); ++c) {
        float* v = variation->data() + c * 4;
        v[0] = unitFloat(hashCombine(ids[c], seed ^ 0x57E4Aull));
        v[1] = unitFloat(hashCombine(ids[c], seed ^ 0x2AD1Bull));
        v[2] = unitFloat(hashCombine(ids[c], seed ^ 0xF1A7));
        v[3] = packs ? packing * (*lockRadius)[c] : 0.0f;
    }
    return variation;
}

std::shared_ptr<const std::vector<float>> strandWetness(const StrandSet& in, bool alongHair) {
    const auto* perStrand = in.strandChannel("wetness");
    const auto* perPoint = in.pointChannel("wetness");
    if (!perStrand && !perPoint) return nullptr;
    auto wet = std::make_shared<std::vector<float>>(in.strandCount(), 0.0f);
    auto amount = [](float w) { return std::clamp(std::isfinite(w) ? w : 0.0f, 0.0f, 1.0f); };
    parallelFor(0, in.strandCount(), [&](std::size_t s) {
        if (perStrand && (!alongHair || !perPoint)) {
            (*wet)[s] = amount((*perStrand)[s]);
            return;
        }
        const auto begin = in.strandBegin(s), count = in.strandPointCount(s);
        if (!count) return;
        const float root = amount((*perPoint)[begin]);
        (*wet)[s] = root;
        if (!alongHair) return;
        // Uniform channels (the usual Wet) keep their exact value and cost no arc lengths.
        std::size_t i = 1;
        while (i < count && (*perPoint)[begin + i] == root) ++i;
        if (i == count) return;
        const auto* p = in.strandPoints(s);
        double integral = 0, length = 0;
        float previous = root;
        for (i = 1; i < count; ++i) {
            const float next = amount((*perPoint)[begin + i]);
            const double ds = (p[i] - p[i - 1]).length();
            integral += ds * 0.5 * (previous + next);
            length += ds;
            previous = next;
        }
        if (length > 0) (*wet)[s] = static_cast<float>(integral / length);
    }, 1024);
    return wet;
}

std::shared_ptr<const std::vector<std::uint64_t>> clumpDrawKeys(const StrandSet& in, const std::string& channel) {
    const std::vector<float>* clumps = in.strandChannel(channel);
    if (!clumps || clumps->size() != in.strandCount()) return nullptr;
    auto keys = std::make_shared<std::vector<std::uint64_t>>(in.strandCount());
    for (std::size_t s = 0; s < in.strandCount(); ++s) {
        const float c = (*clumps)[s];
        (*keys)[s] = std::isfinite(c) && c >= 0.0f ? hashCombine(static_cast<std::uint64_t>(std::llround(c)), 0xC1A3D5EEull)
                                                   : static_cast<std::uint64_t>(in.ids()[s]);
    }
    return keys;
}

std::shared_ptr<const std::vector<Vec3f>> clumpSpots(const StrandSet& in, const std::vector<std::uint64_t>& keys) {
    const std::size_t count = in.strandCount();
    auto spots = std::make_shared<std::vector<Vec3f>>(count);
    if (keys.size() != count) return spots;
    const PreviewCore core(in);
    struct Sum {
        double x = 0.0, y = 0.0, z = 0.0, n = 0.0, cx = 0.0, cy = 0.0, cz = 0.0, cn = 0.0;
    };
    std::unordered_map<std::uint64_t, Sum> sums;
    for (std::size_t s = 0; s < count; ++s) {
        if (in.strandPointCount(s) == 0) continue;
        const Vec3f p = in.strandPoints(s)[0];
        Sum& a = sums[keys[s]];
        a.x += p.x;
        a.y += p.y;
        a.z += p.z;
        a.n += 1.0;
        if (core.core(s)) {
            a.cx += p.x;
            a.cy += p.y;
            a.cz += p.z;
            a.cn += 1.0;
        }
    }
    for (std::size_t s = 0; s < count; ++s) {
        const auto it = sums.find(keys[s]);
        if (it == sums.end()) continue;
        const Sum& a = it->second;
        (*spots)[s] = a.cn > 0.0 ? Vec3f{static_cast<float>(a.cx / a.cn), static_cast<float>(a.cy / a.cn), static_cast<float>(a.cz / a.cn)}
                                 : Vec3f{static_cast<float>(a.x / a.n), static_cast<float>(a.y / a.n), static_cast<float>(a.z / a.n)};
    }
    return spots;
}

bool ownMap(const ParamSet& params, const std::string& name) {
    return params.has(name) && std::get_if<MapRef>(&params.get(name)) != nullptr;
}

bool mappedParam(const ParamSet& params, const std::string& name) { return ownMap(params, name) || params.field(name); }

bool noisePerStrand(const ParamSet& params) { return params.has("frequencyPer") && params.getString("frequencyPer") == "strand"; }

std::vector<std::string> directionMapped(const ParamSet& params) {
    std::vector<std::string> names;
    for (const char* name : {"lift", "roll", "strength", "liftRandom", "rollRandom"}) {
        if (mappedParam(params, name)) names.push_back(name);
    }
    return names;
}

std::vector<std::string> stageMappedNames(StageKind kind) {
    static const char* const kNames[kStageKinds] = {
#define GROOMLAB_STAGE(Kind, name, mapped, ramps, vectors, numbers) mapped,
#include "groomlab/look/look_stages.inc"
#undef GROOMLAB_STAGE
    };
    std::vector<std::string> names;
    std::istringstream words(kNames[static_cast<int>(kind)]);
    for (std::string w; words >> w;) names.push_back(w);
    if (names.size() > static_cast<std::size_t>(kMappedFields)) throw std::logic_error("look_stages.inc: too many mapped params");
    return names;
}

std::array<std::string, kMappedFields> mappedParams(StageKind kind, const ParamSet& params) {
    const std::vector<std::string> mapped = kind == StageKind::Direction ? directionMapped(params) : stageMappedNames(kind);
    std::array<std::string, kMappedFields> out;
    for (std::size_t i = 0; i < mapped.size() && i < out.size(); ++i) out[i] = mapped[i];
    return out;
}

bool mappedPerPoint(StageKind kind, int i) {
    return i == 0 && (kind == StageKind::Clump || kind == StageKind::Noise || kind == StageKind::Curl || kind == StageKind::Width ||
                      kind == StageKind::Blend || kind == StageKind::Displace);
}

void holdAtBraidSeams(StageKind kind, const ParamSet& params, const StrandSet& in, const std::vector<std::uint32_t>* which,
                      FieldValues* amplitude) {
    if (kind != StageKind::Noise || !params.has("holdAtBraidSeams") || !params.getBool("holdAtBraidSeams")) return;
    const std::vector<float>* cross = in.pointChannel("braidIntersection");
    if (!cross || cross->size() != in.pointCount()) return;
    const float hold = std::clamp(static_cast<float>(params.getDouble("seamHold")), 0.0f, 1.0f);
    const float falloff = std::max(static_cast<float>(params.getDouble("seamFalloff")), 1e-4f);
    if (hold <= 0.0f) return;
    const FieldValues::Mode was = amplitude->mode;
    const FieldFloats before = amplitude->values;
    const std::size_t strands = which ? which->size() : in.strandCount();
    std::vector<std::size_t> offsets;
    if (which && was == FieldValues::kPerPoint && before.size() != in.pointCount()) {
        offsets.resize(strands + 1);
        for (std::size_t k = 0; k < strands; ++k) offsets[k + 1] = offsets[k] + in.strandPointCount((*which)[k]);
    }
    amplitude->values.assign(offsets.empty() ? in.pointCount() : offsets.back(), 1.0f);
    parallelFor(0, strands, [&](std::size_t k) {
        const std::size_t s = which ? (*which)[k] : k, begin = in.strandBegin(s), n = in.strandPointCount(s);
        for (std::size_t i = 0; i < n; ++i) {
            const float m = std::clamp((*cross)[begin + i] / falloff, 0.0f, 1.0f);
            const float held = 1.0f - hold * m * m * (3.0f - 2.0f * m);
            const auto index = (offsets.empty() ? begin : offsets[k]) + i;
            const float v = was == FieldValues::kPerPoint ? before[index] : was == FieldValues::kPerStrand ? before[k] : 1.0f;
            amplitude->values[index] = v * held;
        }
    }, 1024);
    if (was == FieldValues::kNumber) amplitude->fixed = true;  // (the Braid's channel: nothing in a run writes it)
    amplitude->mode = FieldValues::kPerPoint;
    amplitude->program = nullptr;  // (per point now: the CPU's values)
}

void writeRootFrames(const StrandSet& in, const ScalpMesh* scalp, float* frames, const std::vector<std::uint32_t>* which) {
    const bool uvs = scalp && scalp->hasUVs();
    parallelFor(0, which ? which->size() : in.strandCount(), [&](std::size_t s) {
        float* to = frames + s * 8;
        const StrandRoot& root = in.roots()[which ? (*which)[s] : s];
        if (!scalp || !scalp->contains(root)) {
            std::fill_n(to, 8, 0.0f);
            return;
        }
        const Vec3f n = scalp->normal(root);
        const Vec3f u = uvs ? scalp->uvTangent(root.face) : Vec3f{};
        to[0] = n.x;
        to[1] = n.y;
        to[2] = n.z;
        to[3] = 1.0f;
        to[4] = u.x;
        to[5] = u.y;
        to[6] = u.z;
        to[7] = 0.0f;
    }, 4096);
}

std::shared_ptr<const RootInputs> rootInputs(const StrandSet& in, const ScalpMesh* scalp) {
    auto frames = std::make_shared<std::vector<float>>(in.strandCount() * 8);
    writeRootFrames(in, scalp, frames->data());
    auto made = std::make_shared<RootInputs>();
    made->frames = std::move(frames);
    return made;
}

std::shared_ptr<TwistInputs> twistInputs(const StrandSet& in, const GuideSet* axesIn, const std::string& channel, bool nearestByKernel,
                                         std::string* why, const std::vector<std::uint32_t>* which) {
    const bool aroundAxes = axesIn && !axesIn->empty();
    if (which && (!aroundAxes || nearestByKernel)) return nullptr;  // (a clump's middle is its members')
    const std::size_t strands = which ? which->size() : in.strandCount();
    auto words = std::make_shared<std::vector<std::uint32_t>>(strands * 4, 0u);
    auto made = std::make_shared<TwistInputs>();
    auto strandAt = [&](std::size_t k) { return which ? static_cast<std::size_t>((*which)[k]) : k; };
    auto rootBits = [&](std::size_t k) {
        const std::size_t s = strandAt(k);
        if (in.strandPointCount(s) == 0) return;
        std::memcpy(words->data() + k * 4 + 1, &in.strandPoints(s)[0], 12);
    };
    if (aroundAxes) {
        // TwistOp: each guide of two points or more resampled by arc length, and each strand's
        // nearest by its root.
        auto axes = std::make_shared<std::vector<float>>();
        std::vector<Vec3f> roots;
        for (const Guide& g : axesIn->guides()) {
            if (g.points.size() < 2) continue;
            const std::vector<Vec3f> pts = resampleByArcLength(g.points.data(), g.points.size(), kTwistAxisSamples);
            roots.push_back(pts.front());
            for (const Vec3f& q : pts) axes->insert(axes->end(), {q.x, q.y, q.z});
        }
        made->count = roots.size();
        for (std::size_t a = 0; a < roots.size(); ++a) {
            axes->push_back(arcLength(reinterpret_cast<const Vec3f*>(axes->data() + a * kTwistAxisSamples * 3), kTwistAxisSamples));
        }
        if (nearestByKernel) {
            std::fill(words->begin(), words->end(), 0xffffffffu);  // (no root's bits: TwistCS finds each nearest)
        } else if (!roots.empty()) {
            const PointIndex index(roots);
            parallelFor(0, strands, [&](std::size_t k) {
                const std::size_t s = strandAt(k);
                (*words)[k * 4] = in.strandPointCount(s) == 0 ? 0xffffffffu : static_cast<std::uint32_t>(index.nearest(in.strandPoints(s)[0]));
                rootBits(k);
            }, 1024);
        }
        if (axes->empty()) axes->push_back(0.0f);
        made->axes = std::move(axes);
    } else {
        // Around each clump's middle: its core strands' mean (by the channel, any key).
        const std::vector<float>* groups = in.strandChannel(channel);
        if (!groups) {
            *why = "no axes, and no '" + channel + "' channel to find the clumps (the CPU's)";
            return nullptr;
        }
        // Each key's slot in the order the keys first come (small whole numbers, as a Clump numbers
        // its clumps, by a table; others by a map).
        const PreviewCore core(in);
        std::vector<long long> keys(strands);
        std::vector<std::uint8_t> cores(strands);
        parallelFor(0, strands, [&](std::size_t s) {
            keys[s] = std::llround((*groups)[s]);
            cores[s] = core.core(s) ? 1 : 0;
        }, 4096);
        long long lowest = 0, highest = -1;
        if (strands > 0) {
            const auto [lo, hi] = std::minmax_element(keys.begin(), keys.end());
            lowest = *lo;
            highest = *hi;
        }
        const bool tabled = strands > 0 && lowest >= 0 && highest < static_cast<long long>(4 * strands + 1024);
        std::vector<std::uint32_t> table(tabled ? static_cast<std::size_t>(highest) + 1 : 0, 0xffffffffu);
        std::map<long long, std::uint32_t> slot;
        std::vector<std::uint32_t> slotOf(strands), counts;
        for (std::size_t s = 0; s < strands; ++s) {
            std::uint32_t at = 0;
            if (tabled) {
                std::uint32_t& t = table[static_cast<std::size_t>(keys[s])];
                if (t == 0xffffffffu) {
                    t = static_cast<std::uint32_t>(counts.size());
                    counts.push_back(0);
                }
                at = t;
            } else {
                auto it = slot.find(keys[s]);
                if (it == slot.end()) {
                    it = slot.emplace(keys[s], static_cast<std::uint32_t>(counts.size())).first;
                    counts.push_back(0);
                }
                at = it->second;
            }
            slotOf[s] = at;
            counts[at] += cores[s];
        }
        // The clumps' core strands (count + 1 offsets, then each clump's in strand order).
        const std::size_t clumps = counts.size();
        auto list = std::make_shared<std::vector<std::uint32_t>>(clumps + 1, 0u);
        for (std::size_t c = 0; c < clumps; ++c) (*list)[c + 1] = (*list)[c] + counts[c];
        list->resize(clumps + 1 + (*list)[clumps]);
        std::vector<std::uint32_t> next(list->begin(), list->begin() + static_cast<std::ptrdiff_t>(clumps));
        for (std::size_t s = 0; s < strands; ++s) {
            if (cores[s]) (*list)[clumps + 1 + next[slotOf[s]]++] = static_cast<std::uint32_t>(s);
        }
        // Each strand's clump (no core strand: it does not turn) and the clump's first core strand,
        // where TwistCS reads its turns (version 2: a lock twists as one).
        parallelFor(0, strands, [&](std::size_t s) {
            const std::uint32_t c = slotOf[s];
            (*words)[s * 4] = counts[c] ? c : 0xffffffffu;
            (*words)[s * 4 + 1] = counts[c] ? (*list)[clumps + 1 + (*list)[c]] : static_cast<std::uint32_t>(s);
        }, 4096);
        made->members = std::move(list);
        made->count = clumps;
    }
    made->strands = std::move(words);
    return made;
}

std::shared_ptr<TangleInputs> tangleInputs(const StrandSet& in, const TangleState& state) {
    const std::size_t count = in.strandCount();
    auto words = std::make_shared<std::vector<std::uint32_t>>(count * 4);
    parallelFor(0, count, [&](std::size_t s) {
        std::uint32_t* w = words->data() + s * 4;
        const std::uint32_t p = state.partners[s];
        w[0] = p < count ? p : kNoTanglePartner;
        w[1] = w[2] = w[3] = 0u;
        if (w[0] == kNoTanglePartner) return;
        // TangleOp: a pair that picked each other meets in the middle over the span of its lower
        // ID; a strand whose partner picked another moves all the way onto it.
        const bool mutual = state.partners[p] == s;
        const bool theirs = mutual && in.ids()[p] < in.ids()[s];
        const float draw = theirs ? state.draws[p] : state.draws[s];
        const float share = mutual ? 0.5f : 1.0f;
        std::memcpy(&w[1], &draw, 4);
        std::memcpy(&w[2], &share, 4);
        w[3] = static_cast<std::uint32_t>(theirs ? p : s);  // whose start and span (look.slang TangleCS)
    }, 4096);
    auto made = std::make_shared<TangleInputs>();
    made->strands = std::move(words);
    return made;
}

std::shared_ptr<CollideInputs> collideInputs(const std::vector<MeshPtr>& meshes, std::uint32_t colliders,
                                             const std::vector<DistanceFieldPtr>& fields, float offset, std::string* why,
                                             const std::vector<std::shared_ptr<const RestPoseCollision>>& rests, float maxDepth,
                                             float searchRadius, bool exact) {
    if (meshes.size() > 2 || fields.size() != meshes.size()) {
        *why = "more surfaces than the kernel reads (the CPU's)";
        return nullptr;
    }
    auto made = std::make_shared<CollideInputs>();
    made->colliders = colliders;
    // Each field's tables (none: asked through the host: a deformed mesh, method exact, and every
    // mesh with `rests` given, the CPU engine's caller, which asks the fields themselves: they make
    // only the bricks the strands come near, where tables are made whole).
    std::vector<MeshDistanceField::Tables> tables(meshes.size());
    for (std::size_t m = 0; m < meshes.size(); ++m) {
        if (!rests.empty()) {
            made->rests |= 1u << m;
            continue;
        }
        if (!fields[m]) {
            if (!exact && rests.empty()) {
                *why = "a surface has no field the GPU can read (deformed: the CPU's)";
                return nullptr;
            }
            made->rests |= 1u << m;
            continue;
        }
        // cellSizeFor rounds the offset's log2 to the nearest whole number: the offsets of a cell
        // are under sqrt 2 times it (any past the largest cell it takes are the largest's), and
        // those of a reach are within it.
        const MeshDistanceField& field = *fields[m];
        float upTo = field.reach();
        if (MeshDistanceField::cellSizeFor(*meshes[m], std::numeric_limits<float>::max()) > field.cellSize()) {
            upTo = std::min(upTo, field.cellSize() * 1.4143f);
        }
        tables[m] = field.tables(std::max(offset, upTo), field.reach());
        if (!tables[m]) {
            if (rests.empty()) {
                *why = "a surface has no field the GPU can read (too big for its grid: the CPU's)";
                return nullptr;
            }
            made->rests |= 1u << m;
        }
    }
    if (made->rests) {
        auto host = std::make_shared<CollideHost>();
        host->rests = rests;
        host->rests.resize(meshes.size());  // (null: the mesh itself)
        host->fields = fields;
        host->meshes = meshes;
        host->maxDepth = maxDepth;
        host->searchRadius = searchRadius;
        made->host = std::move(host);
    }
    for (std::size_t m = 0; m < meshes.size(); ++m) {
        if (!tables[m]) {
            // Asked through the host: no tables read (a placeholder of zeros, its header's size).
            made->tables.push_back(std::make_shared<const std::vector<std::uint32_t>>(MeshDistanceField::kTableHeaderWords, 0u));
            made->boxes.push_back(Vec3f{});
            made->boxes.push_back(Vec3f{});
            continue;
        }
        made->tables.push_back(std::move(tables[m]));
        const MeshPtr& mesh = meshes[m];
        Vec3f lo = mesh->points().empty() ? Vec3f{} : mesh->points().front(), hi = lo;
        for (const Vec3f& q : mesh->points()) {
            lo = minPerAxis(lo, q);
            hi = maxPerAxis(hi, q);
        }
        made->boxes.push_back(lo);
        made->boxes.push_back(hi);
    }
    return made;
}

std::shared_ptr<CollideInputs> collideHostRoots(const CollideInputs& inputs, const StrandSet& in, const std::vector<std::uint32_t>* which) {
    auto made = std::make_shared<CollideInputs>(inputs);
    if (!inputs.host) return made;
    auto host = std::make_shared<CollideHost>(*inputs.host);
    auto roots = std::make_shared<std::vector<StrandRoot>>(which ? which->size() : in.strandCount());
    for (std::size_t k = 0; k < roots->size(); ++k) {
        const std::size_t s = which ? static_cast<std::size_t>((*which)[k]) : k;
        (*roots)[k] = s < in.roots().size() ? in.roots()[s] : StrandRoot{-1, 0.0f, 0.0f};
    }
    host->roots = std::move(roots);
    made->host = std::move(host);
    return made;
}

std::shared_ptr<RestoreInputs> restoreInputs(const StrandSet& in, const StrandSet* refStrands, const GuideSet* refGuides, float* longest,
                                             bool* found, const std::vector<std::uint32_t>* which) {
    // The reference curves by ID (RestoreLengthOp: strands, or guides), each at the strand's point
    // count as the node resamples it.
    struct Ref {
        const Vec3f* points;
        std::size_t count;
    };
    std::unordered_map<StrandId, Ref> reference;
    if (refStrands) {
        reference.reserve(refStrands->strandCount());
        for (std::size_t s = 0; s < refStrands->strandCount(); ++s) {
            if (refStrands->strandPointCount(s) >= 2) reference[refStrands->ids()[s]] = {refStrands->strandPoints(s), refStrands->strandPointCount(s)};
        }
    } else if (refGuides) {
        for (const Guide& g : refGuides->guides()) {
            if (g.points.size() >= 2) reference[g.id] = {g.points.data(), g.points.size()};
        }
    }
    if (found) *found = !reference.empty();
    const std::size_t strands = which ? which->size() : in.strandCount();
    auto lengths = std::make_shared<std::vector<float>>(in.pointCount(), 0.0f);
    auto firsts = std::make_shared<std::vector<float>>(strands * 4, 0.0f);
    std::vector<float> reaches(strands, 0.0f);
    parallelFor(0, strands, [&](std::size_t k) {
        const std::size_t s = which ? static_cast<std::size_t>((*which)[k]) : k;
        const std::size_t n = in.strandPointCount(s), begin = in.strandBegin(s);
        if (n == 0) return;
        (*lengths)[begin] = -1.0f;
        if (n < 2) return;
        const auto it = reference.find(in.ids()[s]);
        if (it == reference.end()) return;
        const Ref& ref = it->second;
        thread_local std::vector<Vec3f> sampled;
        const Vec3f* pts = ref.points;
        if (ref.count != n) {
            sampled.resize(n);
            resampleByArcLengthInto(ref.points, ref.count, sampled.data(), n);
            pts = sampled.data();
        }
        const float whole = arcLength(ref.points, ref.count);
        (*lengths)[begin] = whole;
        reaches[k] = whole;
        for (std::size_t i = 1; i < n; ++i) (*lengths)[begin + i] = (pts[i] - pts[i - 1]).length();
        const Vec3f first = pts[1] - pts[0];
        float* f = firsts->data() + k * 4;
        f[0] = first.x;
        f[1] = first.y;
        f[2] = first.z;
    }, 1024);
    if (longest) {
        *longest = 0.0f;
        for (const float r : reaches) *longest = std::max(*longest, r);
    }
    auto made = std::make_shared<RestoreInputs>();
    made->lengths = std::move(lengths);
    made->firsts = std::move(firsts);
    return made;
}

double smoothWidth(float scale, std::size_t cells) {
    return std::min(2.0 * static_cast<double>(scale) * static_cast<double>(cells), static_cast<double>(2 * cells));
}

std::vector<SmoothEnd> smoothEnds(float scale, std::size_t cells) {
    const std::size_t wrap = 2 * cells;
    const double width = smoothWidth(scale, cells);
    auto end = [&](double x) {
        SmoothEnd e;
        e.turns = std::floor(x / static_cast<double>(wrap));
        const double r = x - e.turns * static_cast<double>(wrap);
        e.cell = static_cast<std::uint32_t>(std::min(static_cast<std::size_t>(r), wrap - 1));
        e.into = r - static_cast<double>(e.cell);
        return e;
    };
    std::vector<SmoothEnd> ends(2 * wrap);
    for (std::size_t k = 0; k < wrap; ++k) {
        const double center = static_cast<double>(k) + 0.5;
        ends[k] = end(center + 0.5 * width);
        ends[wrap + k] = end(center - 0.5 * width);
    }
    return ends;
}

std::shared_ptr<FlowInputs> flowInputs(const StrandSet& in, const ScalpMesh* scalp, std::shared_ptr<const FlowField> flow,
                                       const std::vector<std::uint32_t>* which) {
    auto made = std::make_shared<FlowInputs>();
    const FlowField* field = flow.get();
    made->arrows = field != nullptr;
    // Each strand's root on the scalp, its normal and the field there (FlowOp's first heading), as
    // the CPU reads them.
    const std::size_t count = which ? which->size() : in.strandCount();
    auto strands = std::make_shared<std::vector<float>>(count * 12, 0.0f);
    parallelFor(0, count, [&](std::size_t s) {
        float* to = strands->data() + s * 12;
        const StrandRoot& root = in.roots()[which ? (*which)[s] : s];
        const bool onScalp = scalp && scalp->contains(root);
        const std::uint32_t face = onScalp ? static_cast<std::uint32_t>(root.face) : 0xFFFFFFFFu;
        std::memcpy(&to[0], &face, 4);
        if (!onScalp) return;
        to[1] = root.u;
        to[2] = root.v;
        const Vec3f normal = scalp->normal(root);
        to[4] = normal.x;
        to[5] = normal.y;
        to[6] = normal.z;
        if (field) {
            const Vec3f d = field->atRoot(*scalp, root, normal);
            to[8] = d.x;
            to[9] = d.y;
            to[10] = d.z;
        }
    }, 1024);
    made->strands = std::move(strands);
    auto words = std::make_shared<std::vector<float>>();
    if (field) {
        const std::vector<Vec3f>& baked = field->vertexDirections();
        if (scalp && baked.size() == scalp->pointCount()) {
            for (const Vec3f& d : baked) words->insert(words->end(), {d.x, d.y, d.z, 0.0f});
            made->vertices = static_cast<std::uint32_t>(baked.size());
        }
        for (std::size_t p = 0; p < field->positions().size(); ++p) {
            const Vec3f& at = field->positions()[p];
            const Vec3f& d = field->directions()[p];
            words->insert(words->end(), {at.x, at.y, at.z, 0.0f, d.x, d.y, d.z, 0.0f});
        }
        made->pins = static_cast<std::uint32_t>(field->positions().size());
        for (std::size_t k = 0; k < field->sinkPositions().size(); ++k) {
            const Vec3f& at = field->sinkPositions()[k];
            const Vec3f& n = field->sinkNormals()[k];
            words->insert(words->end(), {at.x, at.y, at.z, field->sinkRadii()[k], n.x, n.y, n.z, field->sinkAngles()[k]});
        }
        made->sinks = static_cast<std::uint32_t>(field->sinkPositions().size());
    }
    if (words->empty()) words->push_back(0.0f);
    made->field = std::move(words);
    made->host.flow = std::move(flow);
    made->host.scalp = scalp;
    return made;
}

std::shared_ptr<CurlInputs> curlInputs(const StrandSet& in, const ScalpMesh* scalp, const std::string& channel, std::uint64_t seed) {
    const std::vector<float>* groups = in.strandChannel(channel);
    if (!groups) return nullptr;
    const std::size_t strands = in.strandCount();
    auto clumpOf = std::make_shared<std::vector<std::uint32_t>>(strands, 0xffffffffu);
    std::map<long long, std::size_t> slot;
    std::vector<long long> keys;
    std::vector<std::vector<std::uint32_t>> members;
    const PreviewCore core(in);
    for (std::size_t s = 0; s < strands; ++s) {
        const long long key = std::llround((*groups)[s]);
        if (key < 0 || in.strandPointCount(s) < 2) continue;
        auto it = slot.find(key);
        if (it == slot.end()) {
            it = slot.emplace(key, members.size()).first;
            members.emplace_back();
            keys.push_back(key);
        }
        (*clumpOf)[s] = static_cast<std::uint32_t>(it->second);
        if (core.core(s)) members[it->second].push_back(static_cast<std::uint32_t>(s));
    }
    for (std::uint32_t& c : *clumpOf) {
        if (c != 0xffffffffu && members[c].empty()) c = 0xffffffffu;  // no core strand: alone
    }
    auto list = std::make_shared<std::vector<std::uint32_t>>(members.size() + 1, 0u);
    for (std::size_t c = 0; c < members.size(); ++c) (*list)[c + 1] = (*list)[c] + static_cast<std::uint32_t>(members[c].size());
    for (const auto& m : members) list->insert(list->end(), m.begin(), m.end());
    auto clumps = std::make_shared<std::vector<float>>(members.size() * 8, 0.0f);
    parallelFor(0, members.size(), [&](std::size_t c) {
        float* to = clumps->data() + c * 8;
        // Its first core strand (the bits of its index): where its numbers are read (look.slang curlNumbersAt).
        const std::uint32_t first = members[c].empty() ? 0u : members[c].front();
        std::memcpy(&to[3], &first, sizeof first);
        Vec3f normal;
        for (const std::uint32_t s : members[c]) {
            const StrandRoot& root = in.roots()[s];
            normal += scalp && scalp->contains(root) ? scalp->normal(root) : Vec3f{};
        }
        normal = normal.normalized();
        to[0] = normal.x;
        to[1] = normal.y;
        to[2] = normal.z;
        // CurlOp::drawFor's four draws, from the clump's key.
        Rng rng(hashCombine(hashCombine(hash64(static_cast<std::uint64_t>(keys[c])), 0xC1D0C0E5ull), seed ^ 0xC041));
        for (int d = 0; d < 4; ++d) to[4 + d] = rng.nextFloat();
    }, 16);
    auto made = std::make_shared<CurlInputs>();
    made->clumpOf = std::move(clumpOf);
    made->members = std::move(list);
    made->clumps = std::move(clumps);
    made->count = members.size();
    return made;
}

std::shared_ptr<const std::vector<float>> widthBendScales(const StrandSet& in, double hairScale) {
    const std::vector<float>& w = in.widths();
    if (!in.widthsSet() || w.size() != in.pointCount()) return nullptr;
    auto scales = std::make_shared<std::vector<float>>(in.strandCount(), 1.0f);
    const double scale = std::max(hairScale, 1e-4) / 0.007;  // (a width in scene units over 70 microns)
    for (std::size_t s = 0; s < in.strandCount(); ++s) {
        if (in.strandPointCount(s) == 0) continue;
        const double d = static_cast<double>(w[in.strandBegin(s)]) * scale;
        (*scales)[s] = d > 0.0 && std::isfinite(d) ? static_cast<float>(std::clamp(std::cbrt(d * d), 0.1, 10.0)) : 1.0f;
    }
    return scales;
}

std::shared_ptr<JiggleInputs> jiggleInputs(const StrandSet& in, const ScalpMesh& scalp, const JiggleLags& lags,
                                           const std::vector<std::uint32_t>* which, double stiffness, double hairScale,
                                           const std::vector<float>* bendScales) {
    const auto& tris = scalp.triangles();
    const std::size_t count = which ? which->size() : in.strandCount();
    const std::size_t faceCount = std::max<std::size_t>(tris.size(), 1);
    const bool byLength = !lags.bands.empty();
    // By length: each strand's turn a record of its own after the faces' (its two bands' blended).
    const std::size_t records = faceCount + (byLength ? count : 0);
    auto strands = std::make_shared<std::vector<float>>(count * 4, 0.0f);
    auto faces = std::make_shared<std::vector<float>>(records * 12, 0.0f);
    auto turns = std::make_shared<std::vector<double>>(records * 9, 0.0);
    auto putTurn = [&](std::size_t at, const std::array<double, 9>& turn) {
        float* to = faces->data() + at * 12;
        for (int r = 0; r < 3; ++r) {
            for (int col = 0; col < 3; ++col) to[r * 4 + col] = static_cast<float>(turn[static_cast<std::size_t>(r * 3 + col)]);
        }
        to[3] = 1.0f;
        std::copy(turn.begin(), turn.end(), turns->begin() + static_cast<std::ptrdiff_t>(at * 9));
    };
    parallelFor(0, count, [&](std::size_t k) {
        const std::size_t s = which ? static_cast<std::size_t>((*which)[k]) : k;
        float* to = strands->data() + k * 4;
        std::uint32_t face = 0xFFFFFFFFu;
        const StrandRoot& root = in.roots()[s];
        const bool lagged = byLength || !lags.vertexLag.empty();
        if (in.strandPointCount(s) >= 2 && scalp.contains(root) && lagged) {
            const auto& t = tris[static_cast<std::size_t>(root.face)];
            const float wa = 1.0f - root.u - root.v;
            const auto a = static_cast<std::size_t>(t[0]), b = static_cast<std::size_t>(t[1]), c = static_cast<std::size_t>(t[2]);
            auto lagOf = [&](const std::vector<Vec3f>& v) { return v[a] * wa + v[b] * root.u + v[c] * root.v; };  // (as JiggleOp blends it)
            Vec3f lag;
            if (!byLength) {
                lag = lagOf(lags.vertexLag);
                face = static_cast<std::uint32_t>(root.face);
            } else {
                // Its frequency by its length in real centimetres, between the two bands an octave
                // apart it falls between (log2: bands are octaves).
                const double length = static_cast<double>(arcLength(in.strandPoints(s), in.strandPointCount(s))) * hairScale;
                // (byWidth: its stiffness times its bending length's scale cubed, EI / rho A.)
                const double thick = bendScales && s < bendScales->size() ? static_cast<double>((*bendScales)[s]) : 1.0;
                const double hz = hairFrequencyHz(length, stiffness * thick * thick * thick);
                const double last = static_cast<double>(lags.bands.size() - 1);
                const double x = std::clamp(std::log2(hz / lags.bands.front().hz), 0.0, last);
                const auto b0 = static_cast<std::size_t>(std::floor(x));
                const std::size_t b1 = std::min(b0 + 1, lags.bands.size() - 1);
                const double share = x - static_cast<double>(b0);
                const JiggleLags::Band &lo = lags.bands[b0], &hi = lags.bands[b1];
                lag = lagOf(lo.vertexLag) * static_cast<float>(1.0 - share) + lagOf(hi.vertexLag) * static_cast<float>(share);
                const auto f = static_cast<std::size_t>(root.face);
                face = static_cast<std::uint32_t>(faceCount + k);
                if (lo.faceTurned[f] || hi.faceTurned[f]) {
                    std::array<double, 9> turn{};
                    for (std::size_t i = 0; i < 9; ++i) turn[i] = lo.faceTurn[f][i] * (1.0 - share) + hi.faceTurn[f][i] * share;
                    putTurn(faceCount + k, turn);
                }
            }
            to[0] = lag.x;
            to[1] = lag.y;
            to[2] = lag.z;
        }
        std::memcpy(&to[3], &face, sizeof face);
    }, 4096);
    if (!byLength) {
        for (std::size_t f = 0; f < tris.size() && f < lags.faceTurned.size(); ++f) {
            if (lags.faceTurned[f]) putTurn(f, lags.faceTurn[f]);
        }
    }
    auto made = std::make_shared<JiggleInputs>();
    made->strands = std::move(strands);
    made->faces = std::move(faces);
    made->faceTurns = std::move(turns);
    return made;
}

std::shared_ptr<MeshCutInputs> meshCutInputs(const MeshPtr& mesh) {
    auto made = std::make_shared<MeshCutInputs>();
    if (mesh && mesh->triangleCount() > 0) made->tree = mesh->rayTree();
    return made;
}

std::shared_ptr<PartInputs> partInputs(const StrandSet& in, const PartLines* lines, const ScalpMesh* scalp, const std::string& only,
                                       float within, const std::vector<std::uint32_t>* which) {
    const std::size_t count = which ? which->size() : in.strandCount();
    auto sides = std::make_shared<std::vector<float>>(count * 4, 0.0f);
    const bool open = lines && !lines->empty() && scalp;
    parallelFor(0, count, [&](std::size_t k) {
        float* to = sides->data() + k * 4;
        to[3] = -1.0f;
        const std::size_t s = which ? (*which)[k] : k;
        const StrandRoot& root = in.roots()[s];
        if (!open || in.strandPointCount(s) < 2 || !scalp->contains(root)) return;
        const PartLines::Side side = lines->sideOf(scalp->restPositionOr(root, in.strandPoints(s)[0]), only);
        if (side.side == 0 || side.distance >= within) return;
        // (A soft part: the away vector as long as its strength, PartCS opening it that much.)
        const float strength = lines->strengthOf(side.part);
        const Vec3f away = lines->awayFrom(side, scalp->normal(root)) * (strength < 1.0f ? strength : 1.0f);
        to[0] = away.x;
        to[1] = away.y;
        to[2] = away.z;
        to[3] = side.distance;
    }, 1024);
    auto made = std::make_shared<PartInputs>();
    made->sides = std::move(sides);
    return made;
}

}  // namespace groomlab::gpu
