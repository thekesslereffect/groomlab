// SPDX-License-Identifier: Apache-2.0
#pragma once

// The groom library: grooms and scalps kept to bring into any scene, every host's (Maya, Blender
// and the app list the same folders through this). An asset is a groom file (groom_file.h) as any
// other, in a folder of its own, with a small file of what the library shows beside it:
//
//   <library folder>/<stem>/<stem>.groom        the groom, or several (hair, brows, lashes)
//   <library folder>/<stem>/<stem>.asset.json   {"groomlabAsset": 1, "name", "kind", "tags", "grooms", "version"}
//   <library folder>/<stem>/<stem>.png          its picture
//   <library folder>/<stem>/groomlab/<stem>/    the files it reads (groom_package.h), all of them
//
// A groom file put in a library folder by hand is listed too, by its file name. Folders inside a
// library folder are looked into (kFolderDepth deep); hidden ones (.previous, .removed, .saving_*)
// and groomlab ones are not.
//
// A "scalp" asset is a groom file read for its scalp only: a mesh to start a groom on.
//
// Saving: beginGroomAssetSave gives the path to write the groom file (and its picture) to, in a
// hidden folder beside where it goes; finishGroomAssetSave makes it whole and moves it into place;
// so a save that fails leaves the library as it was. An asset saved over is kept as its previous
// version (restorePreviousGroomAsset).

#include <cstdint>
#include <string>
#include <vector>

#include "groomlab/groom_file.h"
#include "groomlab/math.h"

namespace groomlab {

struct GroomAsset {
    std::string path;                 // the groom file (absolute, forward slashes)
    std::string name;                 // as shown
    std::string kind = "groom";       // "groom" or "scalp"
    std::vector<std::string> tags;    // lower case, sorted
    std::vector<std::string> grooms;  // the names of the grooms in the file ({}: not known, a file put there by hand)
    std::string picture;              // its picture's file ("" none)
    std::string folder;               // the library folder it was found in
    bool ownFolder = false;           // in a folder of its own: it can be saved over
    bool previous = false;            // a version before the last save is kept
    bool favorite = false;
    std::int64_t modified = 0;        // when the groom file was written: a number that grows with time
    // Another one after every save, the same wherever the library is copied: what a linked groom
    // compares (groom_link.h). Its name, tags and picture are not in it.
    std::string version;
};

// ---- Where assets are ----
// The user's library folder: $GROOMLAB_USER_GROOMS when set, else Documents/GroomLab/grooms
// (Windows: the profile's; elsewhere $HOME's). "" when no home is known. Made by the first save.
std::string groomLibraryUserDir();
// The folders the user added (a studio's share, a synced folder), kept with the favorites in the
// user folder's library.json.
std::vector<std::string> groomLibraryFolders();
void setGroomLibraryFolders(const std::vector<std::string>& folders);
// The user's folder, the folders added, then GROOMLAB_LIBRARY_PATH's; each once.
std::vector<std::string> groomLibraryDirs();

// ---- Looking ----
// Every asset of `dirs`, by name. A folder that is not there is passed over.
std::vector<GroomAsset> listGroomAssets(const std::vector<std::string>& dirs);
GroomAsset readGroomAsset(const std::string& path);  // one, by its groom file; throws std::runtime_error

struct GroomAssetFilter {
    std::string text;  // words, each in the name, a tag or a groom's name (any case)
    std::string kind;  // "" both
    std::string tag;   // "" any
    bool favorites = false;
    bool newestFirst = false;  // else by name
};
std::vector<GroomAsset> filterGroomAssets(std::vector<GroomAsset> assets, const GroomAssetFilter& filter);
// The assets' tags, the most used first.
std::vector<std::string> groomAssetTags(const std::vector<GroomAsset>& assets);
// Tags as typed ("Short, curly hair; Female") as they are kept: split at commas and semicolons,
// trimmed, lower case, sorted, each once.
std::vector<std::string> parseGroomAssetTags(const std::string& text);

// ---- Saving ----
struct GroomAssetInfo {
    std::string name;
    std::string kind = "groom";
    std::vector<std::string> tags;
};
// Where to write the groom file of an asset to be named `name` in library folder `dir` ("": the
// user's), or, with `over` (an asset's groom file), of the one to take its place. The picture goes
// beside it: groomAssetPicturePath. Throws std::runtime_error.
std::string beginGroomAssetSave(const std::string& name, const std::string& dir = {}, const std::string& over = {});
std::string groomAssetPicturePath(const std::string& groomFile);
// The groom file written at `staged` made whole (every file its graph reads copied into its folder;
// what belongs to the scene it came from taken out: the scene's path, search paths, reference
// photos, link to the library, and the animation caches) and moved into the library. `over` as it was begun: the asset
// there becomes the previous version; its name, tags and picture stay where `info` and `staged`
// have none. `warnings`: the files that were not there. Throws std::runtime_error, the library
// left as it was.
GroomAsset finishGroomAssetSave(const std::string& staged, const GroomAssetInfo& info, const std::string& over = {},
                                std::vector<std::string>* warnings = nullptr);
void cancelGroomAssetSave(const std::string& staged);

// ---- Changing ----
// Its name and tags (its files keep theirs). Throws std::runtime_error.
GroomAsset editGroomAsset(const std::string& path, const std::string& name, const std::vector<std::string>& tags);
void setGroomAssetFavorite(const std::string& path, bool favorite);
// The asset and the version before its last save change places.
GroomAsset restorePreviousGroomAsset(const std::string& path);
// Out of the library, not deleted: into .removed beside it. Returns the folder it is in now.
std::string removeGroomAsset(const std::string& path);

// ---- Bringing in ----
// For each groom of a file, the first one on the same scalp (the same points and faces): the hair,
// brows and lashes of one head come in on one mesh.
std::vector<int> sharedGroomScalps(const std::vector<GroomFile>& grooms);
// How a groom made on one scalp goes on another, from their bounds: "same" (`sameFaces`: the
// groom's own topology: its roots are used as they are), "bounds" (a mesh of about the same
// proportions: the bounds transfer), or "markers" (another shape, such as a whole body for a head:
// fitting the bounds would miss, so matching points are asked for).
std::string groomAssetPlacement(bool sameFaces, const Vec3f& fromLo, const Vec3f& fromHi, const Vec3f& toLo, const Vec3f& toHi);

// The files a groom brought in reads, made its scene's own, so it stands without the library and
// nothing painted there reaches the asset: its maps' and its graph's images copied into `mapsDir`,
// any other file its graph reads into `filesDir`. They are stored as paths from `base` when it is
// not "" and holds them, else whole. What belongs to the scene the groom came from goes, as it does
// in a save (finishGroomAssetSave). `file` as read (readGroomFiles: its `directory` is where its own
// paths start); `warnings`: the files that were not there.
void takeGroomFiles(GroomFile& file, const std::string& mapsDir, const std::string& filesDir, const std::string& base,
                    std::vector<std::string>* warnings = nullptr);

// ---- The picture ----
// The picture's recipe, every host's: square, this many pixels wide, drawn at twice that and filtered
// down; the camera's field of view (degrees); and its lights, turned from the camera (degrees about
// its x, then its y), each as strong as a light of 1 from the camera lights a white wall white: a
// key over its shoulder, a fill from the other side, one from overhead and one from behind that give
// dark hair its shine. The scene's own lights are in no picture: every asset is lit alike.
constexpr int kGroomAssetPictureSize = 512;
constexpr float kGroomAssetPictureFov = 35.0f;
struct GroomAssetLight {
    float turnX, turnY, intensity;
};
std::vector<GroomAssetLight> groomAssetLights();

// The camera of an asset's picture (square, `fov` degrees), so every host's look alike: the hair
// filling it, seen from the front and a little to the side and above; a patch (brows, a tail) from
// the side of the scalp it is on. Without hair (hairLo > hairHi): the scalp.
struct GroomAssetView {
    Vec3f eye, target, up;
};
GroomAssetView groomAssetView(const Vec3f& hairLo, const Vec3f& hairHi, const Vec3f& scalpLo, const Vec3f& scalpHi,
                              const std::string& upAxis, float fov);

}  // namespace groomlab
