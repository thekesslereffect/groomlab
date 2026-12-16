// SPDX-License-Identifier: Apache-2.0
#pragma once

// A groom set down by hand on another mesh (what the Groom Library does with a patch, every host's):
// eyebrows, a beard, a tail, a patch of fur. The host moves the groom's own scalp, hair on it, by
// the placer's pose() while the pointer moves, so what is seen is the groom itself; setting it down
// is then a transfer by the closest point from that scalp where it lies (transfer.h), its hair kept
// to the patch by TransferOptions::reach and patchMap. The other side of a face is a mirrored copy
// of the groom (mirrorGroomFile), placed by mirroredPose.

#include <array>
#include <set>
#include <string>
#include <vector>

#include "groomlab/groom_file.h"
#include "groomlab/math.h"
#include "groomlab/scalp_maps.h"
#include "groomlab/scalp_mesh.h"
#include "groomlab/scalp_paint.h"
#include "groomlab/transfer.h"

namespace groomlab {

// Where a groom is held while it is placed: the middle of its hair on its scalp.
struct PatchAnchor {
    Vec3f point;         // on the scalp
    Vec3f normal;        // the scalp's way out there, averaged over the patch (unit)
    float radius = 0.0f;  // half the guides' size (the scalp's without any): what the way it faces is averaged over
    bool patch = false;  // a patch, not a head of hair: the hair covers a part of the scalp, well
                         // short of it all, or the scalp is itself a piece of skin (a sheet)
    float beyond = 0.0f;  // how far past them its hair grows (its Scatters' guideRadius)
    float reach() const { return radius + beyond; }  // all its hair: what is kept when it is set down
};
// The way out of the mesh over a patch of `radius` round `at`: its faces' there, by their areas. Not the
// normal at the one point, which a wrinkle or the hollow of an eye tips, and the whole patch with it.
// The anchor's own, and what PatchPlacer::hover and drag take on the mesh it is placed on.
Vec3f facingOverPatch(const ScalpMesh& mesh, const SurfacePoint& at, float radius);
// From the hair's bounds: the scalp met from outside toward their middle; hair all round the scalp
// (a head of hair) is held at its top. Throws std::invalid_argument for a scalp without faces.
PatchAnchor patchAnchor(const ScalpMesh& scalp, const Vec3f& hairLo, const Vec3f& hairHi, const std::string& upAxis);
// The grooms of one file together, by their guides and how far round them their Scatters grow hair
// (guideRadius); none: the scalp.
PatchAnchor groomAssetAnchor(const std::vector<GroomFile>& grooms, const std::string& upAxis);

// The placing, gesture by gesture (pixels with y up). Until it is set down the groom follows the
// pointer; a press sets it down there. After that a drag moves it, a turning one turns it about
// the skin's normal and a sizing one sizes it (right: more).
class PatchPlacer {
public:
    enum class Drag { Move, Turn, Size };
    static constexpr float kMinSize = 0.1f, kMaxSize = 10.0f;

    PatchPlacer() = default;
    explicit PatchPlacer(const PatchAnchor& anchor) : anchor_(anchor) {}

    // The pointer over the mesh at `point`. True when the groom moved.
    bool hover(const Vec3f& point, const Vec3f& normal);
    void press(Drag drag, float x, float y);
    // `point`: the mesh under the pointer, null when it is off it. True when the groom moved.
    bool drag(float x, float y, const Vec3f* point, const Vec3f* normal);
    void release() { dragging_ = false; }

    bool onMesh() const { return onMesh_; }  // it was over the mesh once: there is a pose
    bool down() const { return down_; }
    void setDown(bool down) { down_ = down && onMesh_; }
    float turn() const { return turn_; }  // degrees, -180 to 180, counter-clockwise seen from outside
    void setTurn(float degrees);
    float size() const { return size_; }  // times the groom's own size
    void setSize(float size);
    const PatchAnchor& anchor() const { return anchor_; }
    // Set down at `point`, facing `normal`, turned so its pose turns as `rotation` does.
    void lay(const Vec3f& point, const Vec3f& normal, const Mat3f& rotation);

    // The groom's own space to where it is placed: its anchor on the mesh, the patch's way out the
    // mesh's, turned the least to get there (upright stays upright round a head) and then by turn().
    Similarity pose() const;

private:
    PatchAnchor anchor_;
    bool onMesh_ = false, down_ = false, dragging_ = false;
    Drag drag_ = Drag::Move;
    Vec3f point_, normal_{0, 1, 0};
    float turn_ = 0.0f, size_ = 1.0f;
    float x_ = 0.0f, y_ = 0.0f, startTurn_ = 0.0f, startSize_ = 1.0f;
};

// The pose of the groom's mirrored copy (mirrorGroomFile) on the other side of `mesh`, across its
// own surface (ScalpMirror: a turned or posed head too), for the groom at `pose`.
Similarity mirroredPose(const Similarity& pose, const PatchAnchor& anchor, const ScalpMesh& mesh);

// A similarity as a 4x4 matrix for row vectors (p * M), row by row: what Maya's xform takes.
std::array<double, 16> similarityMatrix(const Similarity& s);

// ---- The mirrored copy ----
// The groom mirrored across x = 0: its scalps, guides (their groups, children and IDs kept), parts,
// flow, colliders and the graph's world directions; its maps stay on their vertices and UVs. What
// is tied to a pose or a shot is left out: correctives, sculpts, drivers, caches, photos (the first
// two said in `warnings`). Throws GroomFileError.
void mirrorGroomFile(GroomFile& file, std::vector<std::string>* warnings = nullptr);
// Every groom of the file at `path` mirrored into `mirrored`, named mirroredSideName; its images
// are read where they are. Returns the warnings. Throws GroomFileError.
std::vector<std::string> writeMirroredGroomFile(const std::string& path, const std::string& mirrored);
// A name for the other side: brow_L -> brow_R, leftBrow -> rightBrow, brow -> brow_mirrored.
std::string mirroredSideName(const std::string& name);

// ---- Hair kept to the patch ----
// The map a placed groom is kept to its patch by: 1 under its own scalp, 0 everywhere else.
constexpr const char* kPatchMap = "patch";
// How a placed patch is transferred, its hair of `radius` there: by the closest method, laid straight
// down along `facing` (the patch's way out where it lies; zero, for a
// whole head of hair: to the skin nearest it, the new mesh all its own), no farther than its radius.
TransferOptions patchTransferOptions(float radius, const Vec3f& facing);
// What a transfer by `mapping` (with a reach) leaves to do for a groom set down on a part of a
// mesh, its maps projected (`projected`: their names): the graph returned grows hair on the patch
// alone, and as many clumps to the patch as it had. A Scatter whose density reads a projected map
// is kept by that map; the others read a new one added to `maps` (kPatchMap), per vertex, or an
// image (written by `files`) where the mesh's faces are too big for that and it has UVs. No map
// when the whole mesh is under the patch.
std::string keepGroomToPatch(const std::string& graphJson, ScalpMaps& maps, const std::set<std::string>& projected,
                             const ScalpMapping& mapping, float radius, const MapProjectionFiles& files,
                             std::vector<std::string>* warnings = nullptr);
// The graph with every Scatter's density read through map `map`: multiplied into a Scatter's own
// density, or, where something else drives that already, a Cull after the Scatter; a density that
// reads one of `kept` is left. The same text when no Scatter needs it.
std::string graphKeptToMap(const std::string& graphJson, const std::string& map, const std::set<std::string>& kept = {});
// The graph for a scalp `ratio` times the area, its hair as it was: the Clumps that share out a
// count over the whole scalp take `ratio` times it (their clumps keep their size), and the Scatters
// are told what share of the new scalp is theirs (scalpShare).
std::string graphForScalpArea(const std::string& graphJson, double ratio);

}  // namespace groomlab
