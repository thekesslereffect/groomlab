// SPDX-License-Identifier: Apache-2.0
#pragma once

// Linked grooms: a groom of a scene that follows its asset in the library (groom_library.h), every
// host's. A host keeps the link's text with the groom (GroomFile::link in a groom file) and asks here
// for the rest.
//
//   - A linked groom remembers which groom of which asset it is, the asset's version it has, and how
//     it was put on its mesh. Its hair is not edited in the scene: it is changed in the library (Edit
//     Original) or the link is cut (Make Local: the host drops the text). Its Controls are the
//     scene's to set: an update keeps one that was set here, and brings the others.
//   - When the asset was saved since, groomLinkState says Update. Nothing changes until the artist
//     asks; then the host puts the asset's groom on the same mesh again as placeLinkedGroom says,
//     in the groom that is there (its name, materials and view stay).
//   - A groom opened to change its asset carries a link too, with `editing`: Save to Library saves the
//     grooms of one editing over the asset they came from.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "groomlab/groom_file.h"
#include "groomlab/groom_library.h"
#include "groomlab/groom_placing.h"
#include "groomlab/transfer.h"

namespace groomlab {

struct GroomLink {
    // The asset's groom file: from its library folder ("Long_Curls/Long_Curls.groom": found in the
    // library of whoever opens the scene), or whole when it is in none.
    std::string asset;
    std::string name;     // the asset's, as shown (kept here for an asset that is gone)
    std::string groom;    // which groom of it, by name ("": its first)
    std::string version;  // the asset's (GroomAsset::version) this groom has
    bool editing = false;

    // How it was put on its mesh.
    enum class Way {
        Own,       // the mesh it was made on (or one made from it)
        Transfer,  // moved to another by `transfer`
        Hand,      // set down by hand
    };
    Way way = Way::Own;
    TransferOptions transfer;  // Transfer: its method, markers, keepLengths, fitSize
    // Transfer: how the mesh it was moved to lay then, as a few far apart points of it (Y up), so an
    // update moves the groom onto it as it did then, whatever way the mesh is turned or posed now.
    struct Mark {
        std::int32_t point = 0;
        Vec3f at;
    };
    std::vector<Mark> lay;
    std::string layMesh;  // that mesh's faces (scalpFingerprintText)
    // Hand: where it lies, kept on the mesh itself, so it follows the mesh, posed or moved: the face
    // under its middle, and what takes the asset's points (Y up, whatever the scene is: the groom
    // goes from host to host) into that face's frame.
    StrandRoot at;
    Similarity pose;
    bool mirrored = false;  // the mirrored copy
    // The faces (scalpFingerprintText) of the mesh `at` is on; Transfer: of the asset's own scalp its
    // markers were picked on.
    std::string mesh;

    std::map<std::string, float> controls;  // the Controls' values in the asset, at that version

    bool linked() const { return !asset.empty() && !editing; }
};
// The text a host keeps, and back: blank text is no link (asset empty). Throws
// std::invalid_argument for text that is not one.
std::string groomLinkToJson(const GroomLink& link);
GroomLink groomLinkFromJson(const std::string& text);

// A link to groom `index` of the asset (grooms: its file as read), for a groom brought in as `way`
// (planGroomAsset's: "own", "same", "bounds"; "markers" is brought in on its own scalp). `target`: for
// "bounds" the mesh it was fitted to, as it lay, in a world of `upAxis`.
GroomLink groomLinkTo(const GroomAsset& asset, const std::vector<GroomFile>& grooms, int index, const std::string& way,
                      const ScalpMesh* target = nullptr, const std::string& upAxis = "Y");
// The same for one set down by hand on `target`, at `spot` (`mirrored`: its mirrored copy's), in a
// world of `upAxis`.
GroomLink groomLinkTo(const GroomAsset& asset, const std::vector<GroomFile>& grooms, int index, const GroomPlacing::Spot& spot,
                      const ScalpMesh& target, bool mirrored, const std::string& upAxis);
// The link of a groom moved from `from` (its scalp in the scene) to another mesh (Transfer Groom) with
// `options`, onto `to` (null: how that lies is not kept): each update moves it again. `grooms`: the asset's file as read. Throws
// std::invalid_argument, saying what to do instead, for a move that cannot be done again: the groom was
// on another mesh than the asset's own already, or (the methods going by position) that was moved.
GroomLink movedGroomLink(const GroomLink& link, const TransferOptions& options, const ScalpMesh& from,
                         const std::vector<GroomFile>& grooms, const std::string& upAxis, const ScalpMesh* to = nullptr);

// The asset a link names, in the library folders `dirs` (groomLibraryDirs); none: it is gone.
std::optional<GroomAsset> findLinkedAsset(const GroomLink& link, const std::vector<std::string>& dirs);

enum class GroomLinkState {
    None,     // no link
    Current,  // as the asset is now
    Update,   // the asset was saved since
    Missing,  // the asset is not in the library: the groom stays as it is
    Editing,  // opened to change the asset
};
GroomLinkState groomLinkState(const GroomLink& link, const std::optional<GroomAsset>& asset);
const char* groomLinkStateName(GroomLinkState state);  // "", "current", "update", "missing", "editing"

// How to bring the asset's groom in again for an update, onto `mesh`, the one the groom is on now
// (as it lies in the world).
struct LinkedPlacement {
    int index = 0;         // the groom, in the asset's file
    bool mirrored = false;  // of its mirrored copy (writeMirroredGroomFile)
    std::string way;       // "same": its data as it is; "transfer": from its own scalp with `options`
    TransferOptions options;
    // Set down by hand: its own scalp is moved by `pose` first (options has the reach and the facing).
    std::optional<Similarity> pose;
    // What takes the mesh as it lies now to how it lay when the groom was moved to it (GroomLink::lay);
    // none: it lies so. The groom is moved onto the mesh so taken, and comes back with it.
    std::optional<Similarity> laid;
};
// Throws std::runtime_error, for the artist to read: the groom is not in the asset any more, the mesh
// it was set down on has other faces now, the mesh is of another shape than the asset's new scalp.
LinkedPlacement placeLinkedGroom(const GroomLink& link, const std::vector<GroomFile>& grooms, const MeshPtr& mesh,
                                 const std::string& upAxis);

// The whole update: `now`, the linked groom as its host has it (what it writes to a groom file: its
// mesh, its link, its Controls), with the asset's groom on its mesh as placeLinkedGroom says. The
// host loads the result into the groom that is there. What is the scene's stays: the name, the mesh
// with its animation cache and the colliders, the Controls set here. Painted maps and images are
// copied where the scene keeps its own (as takeGroomFiles); the link has the asset's version now.
// Throws std::exception with the reason.
GroomFile updatedLinkedGroom(const GroomFile& now, const GroomAsset& asset, const std::string& mapsDir, const std::string& filesDir,
                             const std::string& base, std::vector<std::string>* warnings = nullptr);

// What is said when an edit is tried on a linked groom.
std::string linkedGroomRefusal(const GroomLink& link);

}  // namespace groomlab
