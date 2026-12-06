// SPDX-License-Identifier: Apache-2.0
// Mirror: guides or strands mirrored across a plane, procedurally (symmetry): one side mirrored
// onto the other, or the mirror added to what is there. Each mirrored strand is rooted again on
// the scalp where its mirrored root lands.

#include <algorithm>
#include <cmath>
#include <unordered_set>

#include "groomlab/color_patterns.h"
#include "groomlab/field.h"
#include "groomlab/graph.h"
#include "groomlab/noise.h"
#include "groomlab/operators.h"
#include "groomlab/parallel.h"
#include "groomlab/random.h"
#include "internal.h"

namespace groomlab {

namespace {

// Mirrors strands or guides across the plane where coordinate `axis` equals `offset`.
//   replace  the strands rooted on `side` of the plane are kept and mirrored onto the other side,
//            which loses its own: a symmetric groom from one half (Ornatrix's Symmetry)
//   add      every strand is kept and its mirror added
// A strand rooted on the plane (within a rounding) is kept once, not mirrored. The side is read at each root on the
// rest scalp (stable while the scalp deforms). A mirrored strand is the mirror of its points,
// rooted again where its mirrored root lands on the scalp (the closest point: its face and
// barycentrics, so UVs and maps read there) and moved onto it; without a scalp it stays unrooted.
// It keeps the strand's widths and channels, under a new ID of its own (derived from the
// strand's, never one the input has), its clumpId, braidId and featherId numbered after the kept
// strands' (as Merge numbers its second input's). On guides (Guides -> Mirror -> Interpolate's guides) the
// whole groom grows from the mirrored guides and each side gets its own random look; on strands
// after the look, the look itself is mirrored exactly. In full on every evaluation (a dab on
// guides: the Interpolate after it tells which guides changed by itself).
//
// asymmetry (version 2; 0 and before: the mirror exact) breaks the symmetry: each mirrored strand
// is turned about its root, around the scalp's normal there, by up to asymmetryAngle and made
// longer or shorter by up to asymmetryLength of its length (along itself, its points spread over
// the new length, so its curls keep their size). Both follow a smooth noise over the rest scalp,
// patches about asymmetrySize across, so neighbouring strands vary together: the mirrored side
// falls a little differently, as real hair does, instead of a reflection. Mappable: paint where
// the sides may differ (a parting, the face) and where they match.
class MirrorOp : public Operator {
public:
    std::string typeName() const override { return op::kMirror; }
    std::string category() const override { return "shape"; }
    int version() const override { return 2; }
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Curves}}; }
    PortSpec output() const override { return {"out", PortType::Curves}; }  // strands or guides, as fed
    std::vector<ParamSpec> paramSpecs() const override {
        return {
            ParamSpec{"axis", std::string("x"), "The plane's normal: x, y or z", "", {"x", "y", "z"}}.world(),
            ParamSpec{"offset", 0.0, "Where the plane crosses that axis (scene units)", "length"}.soft(-10, 10),
            {"mode", std::string("replace"),
             "replace: the side's strands mirrored onto the other side, which loses its own; add: every strand's mirror "
             "added", "", {"replace", "add"}},
            ParamSpec{"side", std::string("positive"), "Replace: the side kept and mirrored (by the roots)", "", {"positive", "negative"}}
                .when("mode", {"replace"}),
            {"reattach", true, "Root each mirrored strand again on the scalp where its mirrored root lands"},
            ParamSpec{"asymmetry", 0.0,
                      "How differently the mirrored side falls, 0-1: each mirrored strand turned about its root by up to "
                      "asymmetryAngle and made longer or shorter by up to asymmetryLength, varying smoothly over the scalp "
                      "(patches asymmetrySize across) so the two sides match in style but not strand for strand; 0 an exact "
                      "mirror (mappable: paint where the sides may differ)",
                      "fraction"}
                .range(0, 1)
                .addedIn(2),
            ParamSpec{"asymmetryAngle", 10.0, "Asymmetry: the most a mirrored strand turns about its root, around the scalp's normal, degrees",
                      "angle"}
                .range(0, 90)
                .soft(0, 30)
                .addedIn(2)
                .adv(),
            ParamSpec{"asymmetryLength", 0.1, "Asymmetry: the most a mirrored strand grows or shrinks, a fraction of its length",
                      "fraction"}
                .range(0, 0.9)
                .soft(0, 0.3)
                .addedIn(2)
                .adv(),
            ParamSpec{"asymmetrySize", 4.0,
                      "Asymmetry: how far apart the turns and lengths change, the noise's patches across (scene units): small, "
                      "strand by strand; large, the whole side together",
                      "length"}
                .range(0.001, 1e6)
                .soft(0.5, 20)
                .addedIn(2)
                .adv(),
            notAnimatable(ParamSpec{"seed", std::int64_t{0}, "Asymmetry: random seed"}).addedIn(2).adv(),
        };
    }
    std::vector<std::string> externalInputs() const override { return {"scalp"}; }

    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        const StrandsPtr in = requireStrands(inputs, op::kMirror);
        const ScalpMesh* scalp = scalpOf(ctx);
        const std::string axisName = params().getString("axis");
        const int axis = axisName == "y" ? 1 : axisName == "z" ? 2 : 0;
        const auto offset = static_cast<float>(params().getDouble("offset"));
        const bool replace = params().getString("mode") != "add";
        const float sign = params().getString("side") == "negative" ? -1.0f : 1.0f;
        const bool reattach = params().getBool("reattach") && scalp && scalp->triangleCount() > 0;

        // Which side of the plane each root is on (the rest scalp's root, else the first point).
        auto sideOf = [&](std::size_t s) {
            const std::size_t n = in->strandPointCount(s);
            const Vec3f root = restRootOr(scalp, in->roots()[s], n ? in->strandPoints(s)[0] : Vec3f{});
            const float c = axis == 0 ? root.x : axis == 1 ? root.y : root.z;
            const float d = c - offset;
            // On the plane within a rounding (a root rooted on a mesh lands a little off it): 0.
            if (std::fabs(d) <= 1e-5f * (1.0f + std::fabs(c) + std::fabs(offset))) return 0.0f;
            return d * sign;  // above 0: the kept side's
        };
        std::vector<std::size_t> kept, mirrored;
        for (std::size_t s = 0; s < in->strandCount(); ++s) {
            const float side = sideOf(s);
            if (replace && side < 0.0f) continue;  // the other side's own: replaced by the mirror
            kept.push_back(s);
            if (in->strandPointCount(s) > 0 && side != 0.0f) mirrored.push_back(s);
        }
        auto out = std::make_shared<StrandSet>(kept.size() == in->strandCount() ? *in : in->subset(kept));
        if (mirrored.empty()) return StrandsPtr(out);
        StrandSet mirror = in->subset(mirrored);
        // New IDs, derived from the strands' own and apart from every ID the input has.
        std::unordered_set<StrandId> taken(in->ids().begin(), in->ids().end());
        std::vector<StrandId>& ids = mirror.mutableIds();
        const std::uint64_t salt = 0x4D1AAC0Full + static_cast<std::uint64_t>(axis);
        for (StrandId& id : ids) {
            StrandId fresh = hashCombine(id, salt);
            while (taken.count(fresh)) fresh = hash64(fresh + 1);
            taken.insert(fresh);
            id = fresh;
        }
        std::vector<StrandRoot>& roots = mirror.mutableRoots();
        mirror.mutablePositions();  // cloned once here, not by whichever thread writes first
        parallelFor(0, mirror.strandCount(), [&](std::size_t s) {
            const std::size_t n = mirror.strandPointCount(s);
            Vec3f* pts = mirror.strandPoints(s);
            for (std::size_t i = 0; i < n; ++i) pts[i] = mirrorPoint(pts[i], axis, offset);
            if (!reattach) {
                roots[s] = StrandRoot{};
                return;
            }
            const SurfacePoint at = scalp->closestPoint(pts[0]);
            if (at.root.face < 0) {
                roots[s] = StrandRoot{};
                return;
            }
            roots[s] = at.root;
            const Vec3f onto = at.position - pts[0];
            for (std::size_t i = 0; i < n; ++i) pts[i] += onto;
        });
        if (nodeVersion() >= 2) breakSymmetry(mirror, scalp, reattach);
        // A feather's vane normal (Propagate's vaneNormalX/Y/Z: Instance's alongStrand and Plume read
        // it) reflected with its strand.
        if (std::vector<float>* normal = mirror.mutableStrandChannel(kVaneNormalChannels[axis])) {
            for (float& v : *normal) v = -v;
        }
        offsetGroupIds(*out, mirror);  // its clumps, braids and feathers its own, apart from the kept side's
        out->append(mirror);
        return StrandsPtr(out);
    }

private:
    // The mirrored strands turned and grown or shrunk by asymmetry (above).
    void breakSymmetry(StrandSet& mirror, const ScalpMesh* scalp, bool reattach) const {
        const ScalarField amount(params(), "asymmetry", scalp);
        if (amount.maximum() <= 0.0f) return;
        amount.validate(mirror);
        const float maxAngle = static_cast<float>(params().getDouble("asymmetryAngle")) * (3.14159265f / 180.0f);
        const auto maxLength = static_cast<float>(params().getDouble("asymmetryLength"));
        const float size = std::max(1e-6f, static_cast<float>(params().getDouble("asymmetrySize")));
        const auto seed = static_cast<std::uint64_t>(params().getInt("seed"));
        const std::uint64_t angleSeed = hashCombine(seed, 0xA5717E01ull), lengthSeed = hashCombine(seed, 0xA5717E02ull);
        std::vector<float>* vane[3] = {};
        for (int a = 0; a < 3; ++a) vane[a] = mirror.mutableStrandChannel(kVaneNormalChannels[a]);
        const bool vanes = vane[0] && vane[1] && vane[2];
        const std::vector<StrandRoot>& roots = mirror.roots();
        parallelFor(0, mirror.strandCount(), [&](std::size_t s) {
            const std::size_t n = mirror.strandPointCount(s);
            const float a = std::clamp(amount.at(mirror, s), 0.0f, 1.0f);
            if (n < 2 || a <= 0.0f) return;
            Vec3f* pts = mirror.strandPoints(s);
            const Vec3f root = pts[0];
            // Read where the root rests (the pattern stays on the scalp as it moves); about 1.5x a
            // gradient noise's typical swing, so the most is reached in places.
            const Vec3f at = restRootOr(scalp, roots[s], root) * (1.0f / size);
            const float turn = std::clamp(1.5f * fractalNoise(at, angleSeed, 2), -1.0f, 1.0f);
            const float grow = std::clamp(1.5f * fractalNoise(at, lengthSeed, 2), -1.0f, 1.0f);
            // Grown or shrunk along itself: each point where its share of the length lands on the
            // strand as it was, past the tip straight on along the last segment.
            const float k = std::max(0.05f, 1.0f + a * maxLength * grow);
            if (k != 1.0f) {
                std::vector<Vec3f> was(pts, pts + n);
                std::vector<float> arc(n, 0.0f);
                for (std::size_t i = 1; i < n; ++i) arc[i] = arc[i - 1] + (was[i] - was[i - 1]).length();
                std::size_t seg = 1;
                for (std::size_t i = 1; i < n; ++i) {
                    const float want = arc[i] * k;
                    while (seg + 1 < n && arc[seg] < want) ++seg;
                    const float span = arc[seg] - arc[seg - 1];
                    const float f = span > 0.0f ? (want - arc[seg - 1]) / span : 0.0f;
                    pts[i] = was[seg - 1] + (was[seg] - was[seg - 1]) * f;
                }
            }
            // Turned about the root around the scalp's normal there (no scalp: the strand's first way).
            const float angle = a * maxAngle * turn;
            if (angle == 0.0f) return;
            Vec3f axis;
            if (reattach && roots[s].face >= 0) axis = scalp->closestPoint(root).normal;
            if (axis.length() < 1e-6f) axis = pts[1] - pts[0];
            if (axis.length() < 1e-12f) return;
            axis = axis.normalized();
            for (std::size_t i = 1; i < n; ++i) pts[i] = root + rotateAxisAngle(pts[i] - root, axis, angle);
            if (vanes) {
                const Vec3f v = rotateAxisAngle(Vec3f((*vane[0])[s], (*vane[1])[s], (*vane[2])[s]), axis, angle);
                (*vane[0])[s] = v.x, (*vane[1])[s] = v.y, (*vane[2])[s] = v.z;
            }
        });
    }
};

}  // namespace

void registerMirrorOperator(OperatorRegistry& registry) {
    registry.registerType(op::kMirror,
                          {"shape",
                           "Mirrors guides or strands across a plane: groom one half, get both.",
                           "symmetry symmetric flip half"},
                          [] { return std::make_unique<MirrorOp>(); });
}

}  // namespace groomlab
