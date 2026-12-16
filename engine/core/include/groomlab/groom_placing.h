// SPDX-License-Identifier: Apache-2.0
#pragma once

// A library groom brought onto a mesh, every host's: which of its grooms goes on which mesh and how
// (planGroomAsset), and the session of setting one down by hand (GroomPlacing). A host gives the
// mesh as it lies in its world (in the groom files' centimeters) and the pointer as a ray, shows
// the groom where the poses say, and puts it there for good when the artist is done: no host works
// out where a groom goes by itself.

#include <optional>
#include <string>
#include <vector>

#include "groomlab/groom_file.h"
#include "groomlab/patch_placement.h"
#include "groomlab/scalp_mesh.h"

namespace groomlab {

// ---- Adding -------------------------------------------------------------------------------------

struct GroomAssetPart {
    int index = 0;         // the groom's, in the file
    std::string name;      // what the scene calls it: its own name, names safe, no two alike
    int scalp = 0;         // the first of the file's grooms on the same scalp: one mesh made for them
    std::string way;       // "own", "same", "bounds" or "markers"
};
struct GroomAssetPlan {
    std::vector<GroomAssetPart> grooms;
    // How the asset goes on the target as a whole:
    //   "own"      no target: each groom on a mesh made from its own scalp
    //   "same"     the target is the mesh it was made on: as saved
    //   "bounds"   a mesh of about the same proportions: fitted to it, the size too
    //   "markers"  a mesh of another shape: matching points have to be clicked
    //   "hand"     with a pointer, instead of any of these but a head of hair on another shape: it
    //              starts where it would go by itself (a patch on another shape: at the pointer), and
    //              the artist moves, turns and sizes it from there (GroomPlacing)
    std::string way = "own";
    PatchAnchor anchor;  // "hand": where it is held
};
// `grooms` as read (readGroomFiles) for `target` (null: none), a mesh in a world whose up axis is
// `upAxis`. A groom with no name is called `fallback`. `byHand` false never answers "hand" (a
// script adding without a pointer): how it goes there by itself.
GroomAssetPlan planGroomAsset(const std::vector<GroomFile>& grooms, const ScalpMesh* target, const std::string& upAxis,
                              const std::string& fallback, bool byHand = true);

// Names for `names` in a scene or an asset: letters, digits and _ alone, "groom" for an empty one,
// _2, _3 after one that is there already.
std::vector<std::string> groomAssetNames(const std::vector<std::string>& names, const std::string& fallback = "groom");

// ---- Setting one down by hand ---------------------------------------------------------------------

class GroomPlacing {
public:
    // `target`: the mesh as posed, with its rest pose when it has one (the other side of a posed face
    // is found on that). The grooms are the asset's, as read.
    GroomPlacing(const std::vector<GroomFile>& grooms, MeshPtr target, const std::string& upAxis);

    // Where it starts: on the mesh it was made on (moved or posed since, too) where it lay, on one of
    // about the same proportions (another head) at the same place and size, to adjust from there.
    // False: it waits for the pointer.
    bool fit();
    // How the groom itself (not its mirrored copy) goes on the mesh when the artist is done: "same" or
    // "bounds" while it lies where fit() put it, added as planGroomAsset says without a pointer: strand
    // for strand, or fitted. "hand" once it was moved, turned or sized, and for a patch on another
    // mesh: put on from its spot.
    std::string way() const;
    // Set down at the target's point nearest `point`, facing `normal` (none: the target's way out there).
    void put(const Vec3f& point, const std::optional<Vec3f>& normal = {});

    // The pointer at (x, y) pixels (x to the right, y up), its ray into the target's world. Each
    // returns whether the groom moved. A press beside the mesh sets nothing down. A drag takes it along
    // by where it was pressed (a press well beside a patch fetches it there); a head of hair slides
    // round the head as one.
    bool hover(const Vec3f& origin, const Vec3f& direction);
    bool press(PatchPlacer::Drag drag, float x, float y, const Vec3f& origin, const Vec3f& direction);
    bool drag(float x, float y, const Vec3f& origin, const Vec3f& direction);
    void release();

    PatchPlacer& placer() { return placer_; }
    const PatchPlacer& placer() const { return placer_; }
    void setMirror(bool on) { mirror_ = on; }
    bool mirror() const { return mirror_; }

    // Where the asset lies, and with mirror() its mirrored copy (writeMirroredGroomFile's): what
    // takes the file's points into the target's world, and the ring the host draws round it.
    struct Spot {
        Similarity pose;
        Vec3f point, normal;  // its middle on the target, and the way out there
        float radius = 0.0f;  // the hair's reach round it (patchTransferOptions' and keepGroomToPatch's)
        Vec3f facing;         // patchTransferOptions': a patch's normal; zero for a head of hair, whose
                              // sides would be pressed flat along any one way
    };
    std::vector<Spot> spots() const;

private:
    struct Held {
        Vec3f point, normal;
    };
    // Where a drag took hold of it.
    struct Grab {
        SurfacePoint at;
        Similarity pose;
        Vec3f point;
    };
    std::optional<SurfacePoint> under(const Vec3f& origin, const Vec3f& direction) const;
    Held held(const SurfacePoint& at) const;
    void grab(const SurfacePoint& at);
    void layAsOnItsOwn();  // (on the mesh it was made on)

    MeshPtr target_, own_;  // own_: the asset's own scalp
    PatchPlacer placer_;
    std::string planned_;  // how it goes on target_ by itself (planGroomAsset's)
    Vec3f lo_, hi_;  // the asset's own scalps
    std::optional<Similarity> start_;  // where fit() put it
    std::optional<Grab> grab_;
    bool moving_ = false;  // the drag under way moves it
    bool mirror_ = false;
};

// How one drag is read from the keys held: Ctrl turns, Shift sizes, none moves.
PatchPlacer::Drag placingDrag(bool ctrl, bool shift);
// "move", "turn" or "size"; throws std::invalid_argument for another.
PatchPlacer::Drag placingDragFromName(const std::string& name);

}  // namespace groomlab
