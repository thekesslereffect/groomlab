// SPDX-License-Identifier: Apache-2.0
#include "library.h"

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <vector>

#include "groomlab/groom_library.h"
#include "groomlab/groom_link.h"
#include "groomlab/groom_package.h"
#include "groomlab/groom_placing.h"
#include "groomlab/patch_placement.h"
#include "pipeline.h"
#include "request.h"
#include "session.h"

namespace groomlab::helper {

struct Placing {
    HostSpace space;
    GroomPlacing core;
};

LibraryState::LibraryState() = default;
LibraryState::~LibraryState() = default;

namespace {

HostSpace spaceFrom(const json& args) {
    if (!args.contains("space") || !args["space"].is_object()) return HostSpace::make("Z", 1.0);
    return HostSpace::make(optString(args["space"], "upAxis", "Z"), optNumber(args["space"], "metersPerUnit", 1.0));
}

json assetJson(const GroomAsset& a) {
    return {{"path", a.path}, {"name", a.name}, {"kind", a.kind}, {"tags", a.tags}, {"grooms", a.grooms}, {"picture", a.picture},
            {"folder", a.folder}, {"ownFolder", a.ownFolder}, {"previous", a.previous}, {"favorite", a.favorite}, {"modified", a.modified}, {"version", a.version}};
}

std::vector<std::string> strings(const json& args, const char* key) {
    std::vector<std::string> out;
    if (!args.contains(key) || args[key].is_null()) return out;
    if (!args[key].is_array()) fail("bad_request", std::string("\"") + key + "\" must be a list");
    for (const json& v : args[key]) {
        if (!v.is_string()) fail("bad_request", std::string("\"") + key + "\" must hold strings");
        out.push_back(v.get<std::string>());
    }
    return out;
}

// A list of three numbers; nullopt when it is not given.
std::optional<std::array<double, 3>> three(const json& args, const char* key) {
    if (!args.contains(key) || args[key].is_null()) return {};
    std::vector<double> v;
    flatten(args[key], v, key);
    if (v.size() != 3) fail("bad_request", std::string("\"") + key + "\" must hold 3 numbers");
    return std::array<double, 3>{v[0], v[1], v[2]};
}

std::optional<Vec3f> pointIn(const json& args, const char* key, const HostSpace& space) {
    const auto v = three(args, key);
    if (!v) return {};
    return space.toGroom(static_cast<float>((*v)[0]), static_cast<float>((*v)[1]), static_cast<float>((*v)[2]));
}

std::optional<Vec3f> directionIn(const json& args, const char* key, const HostSpace& space) {
    const std::optional<Vec3f> p = pointIn(args, key, space);
    return p ? std::optional<Vec3f>(p->normalized()) : p;
}

template <class T>
T needed(std::optional<T> value, const char* key) {
    if (!value) fail("bad_request", std::string("missing \"") + key + "\"");
    return *value;
}

json pointOut(const Vec3f& p, const HostSpace& space) {
    float out[3];
    space.toHost(p, out);
    return {out[0], out[1], out[2]};
}

json directionOut(const Vec3f& d, const HostSpace& space) {
    float out[3];
    space.directionToHost(d, out);
    return {out[0], out[1], out[2]};
}

// The similarity as the host's matrix (library.h), from the host's points to the host's points.
json matrixOut(const Similarity& pose, const HostSpace& space) {
    const auto image = [&](float x, float y, float z) {
        std::array<float, 3> out{};
        space.toHost(pose.apply(space.toGroom(x, y, z)), out.data());
        return out;
    };
    const std::array<float, 3> o = image(0, 0, 0), x = image(1, 0, 0), y = image(0, 1, 0), z = image(0, 0, 1);
    json rows = json::array();
    for (std::size_t k = 0; k < 3; ++k) rows.push_back({x[k] - o[k], y[k] - o[k], z[k] - o[k], o[k]});
    rows.push_back({0.0, 0.0, 0.0, 1.0});
    return rows;
}

json placingJson(const Placing& p) {
    json spots = json::array();
    for (const GroomPlacing::Spot& s : p.core.spots()) {
        spots.push_back({{"matrix", matrixOut(s.pose, p.space)},
                         {"point", pointOut(s.point, p.space)},
                         {"normal", directionOut(s.normal, p.space)},
                         {"facing", directionOut(s.facing, p.space)},
                         {"radius", p.space.lengthToHost(s.radius)}});
    }
    const PatchPlacer& placer = p.core.placer();
    return {{"down", placer.down()}, {"turn", placer.turn()}, {"size", placer.size()}, {"mirror", p.core.mirror()},
            {"patch", placer.anchor().patch}, {"way", p.core.way()}, {"spots", spots}};
}

// The host's matrix (a similarity: 16 numbers in rows) as what it does to the groom's points.
Similarity poseIn(const json& args, const char* key, const HostSpace& space) {
    std::vector<double> m;
    flatten(need(args, key), m, key);
    if (m.size() != 16) fail("bad_request", std::string("\"") + key + "\" must hold 16 numbers");
    const auto image = [&](const Vec3f& p) {
        float h[3];
        space.toHost(p, h);
        float out[3];
        for (std::size_t r = 0; r < 3; ++r) out[r] = static_cast<float>(m[4 * r] * h[0] + m[4 * r + 1] * h[1] + m[4 * r + 2] * h[2] + m[4 * r + 3]);
        return space.toGroom(out[0], out[1], out[2]);
    };
    // (Far apart: the points are float.)
    const float far = 100.0f;
    return fitSimilarity({{0, 0, 0}, {far, 0, 0}, {0, far, 0}, {0, 0, far}}, {image({0, 0, 0}), image({far, 0, 0}), image({0, far, 0}), image({0, 0, far})});
}

json linkJson(const std::string& text, const std::vector<std::string>& dirs) {
    const GroomLink link = groomLinkFromJson(text);
    const std::optional<GroomAsset> asset = findLinkedAsset(link, dirs);
    return {{"state", groomLinkStateName(groomLinkState(link, asset))}, {"name", asset ? asset->name : link.name},
            {"asset", asset ? asset->path : std::string()}, {"groom", link.groom},
            {"refusal", link.linked() ? linkedGroomRefusal(link) : std::string()}};
}

Placing& placingOf(const json& args, LibraryState& state) {
    const int id = static_cast<int>(optNumber(args, "placing", 0.0));
    const auto it = state.placings.find(id);
    if (it == state.placings.end()) fail("not_found", "no placing " + std::to_string(id));
    return *it->second;
}

std::pair<Vec3f, Vec3f> boxIn(const json& args, const char* lo, const char* hi, const HostSpace& space) {
    const std::optional<Vec3f> a = pointIn(args, lo, space), b = pointIn(args, hi, space);
    if (!a || !b) return {{1, 1, 1}, {-1, -1, -1}};  // none (groomAssetView)
    return {{std::min(a->x, b->x), std::min(a->y, b->y), std::min(a->z, b->z)},
            {std::max(a->x, b->x), std::max(a->y, b->y), std::max(a->z, b->z)}};
}

json run(const std::string& cmd, const json& args, BlockReader& blocks, LibraryState& state) {
    // ---- Looking ----
    if (cmd == "library_list") {
        const std::vector<GroomAsset> all = listGroomAssets(groomLibraryDirs());
        GroomAssetFilter filter;
        filter.text = optString(args, "text", "");
        filter.kind = optString(args, "kind", "");
        filter.tag = optString(args, "tag", "");
        filter.favorites = optBool(args, "favorites", false);
        filter.newestFirst = optBool(args, "newest", false);
        json assets = json::array();
        for (const GroomAsset& a : filterGroomAssets(all, filter)) assets.push_back(assetJson(a));
        return {{"assets", assets}, {"count", all.size()}, {"tags", groomAssetTags(all)}, {"dirs", groomLibraryDirs()}, {"folders", groomLibraryFolders()}};
    }
    if (cmd == "library_asset") return assetJson(readGroomAsset(needString(args, "path")));
    if (cmd == "library_folders") {  // the folders the user added, replaced
        setGroomLibraryFolders(strings(args, "folders"));
        return {{"folders", groomLibraryFolders()}, {"dirs", groomLibraryDirs()}};
    }
    if (cmd == "library_tags") return {{"tags", parseGroomAssetTags(needString(args, "text"))}};  // as typed -> as kept

    // ---- Saving and changing ----
    if (cmd == "library_save_begin") {
        const std::string staged = beginGroomAssetSave(needString(args, "name"), optString(args, "folder", ""), optString(args, "over", ""));
        return {{"staged", staged}, {"picture", groomAssetPicturePath(staged)},
                {"names", groomAssetNames(strings(args, "grooms"))}};
    }
    if (cmd == "library_save_finish") {
        GroomAssetInfo info;
        info.name = optString(args, "name", "");
        info.kind = optString(args, "kind", "groom");
        info.tags = strings(args, "tags");
        std::vector<std::string> warnings;
        json r = assetJson(finishGroomAssetSave(needString(args, "staged"), info, optString(args, "over", ""), &warnings));
        r["warnings"] = warnings;
        return r;
    }
    if (cmd == "library_save_cancel") {
        cancelGroomAssetSave(needString(args, "staged"));
        return json::object();
    }
    if (cmd == "library_edit") return assetJson(editGroomAsset(needString(args, "path"), needString(args, "name"), strings(args, "tags")));
    if (cmd == "library_favorite") {
        setGroomAssetFavorite(needString(args, "path"), optBool(args, "favorite", true));
        return assetJson(readGroomAsset(needString(args, "path")));
    }
    if (cmd == "library_previous") return assetJson(restorePreviousGroomAsset(needString(args, "path")));
    if (cmd == "library_remove") return {{"folder", removeGroomAsset(needString(args, "path"))}};
    if (cmd == "library_picture_path") return {{"picture", groomAssetPicturePath(needString(args, "path"))}};

    // ---- The picture ----
    if (cmd == "library_view") {
        const HostSpace space = spaceFrom(args);
        const auto [hairLo, hairHi] = boxIn(args, "hairLo", "hairHi", space);
        const auto [scalpLo, scalpHi] = boxIn(args, "scalpLo", "scalpHi", space);
        const GroomAssetView view = groomAssetView(hairLo, hairHi, scalpLo, scalpHi, "Y", kGroomAssetPictureFov);
        json lights = json::array();
        for (const GroomAssetLight& l : groomAssetLights()) lights.push_back({{"turnX", l.turnX}, {"turnY", l.turnY}, {"intensity", l.intensity}});
        return {{"eye", pointOut(view.eye, space)}, {"target", pointOut(view.target, space)}, {"up", directionOut(view.up, space)},
                {"fov", kGroomAssetPictureFov}, {"size", kGroomAssetPictureSize}, {"lights", lights}};
    }

    // ---- Bringing in ----
    if (cmd == "library_plan") {
        const HostSpace space = spaceFrom(args);
        const GroomAsset asset = readGroomAsset(needString(args, "path"));
        const MeshPtr target = args.contains("points") ? hostMesh(args, space, blocks) : nullptr;
        const GroomAssetPlan plan = planGroomAsset(readGroomFiles(asset.path), target.get(), "Y", asset.name, optBool(args, "byHand", true));
        json grooms = json::array();
        for (const GroomAssetPart& p : plan.grooms) {
            grooms.push_back({{"index", p.index}, {"name", p.name}, {"scalp", p.scalp}, {"way", p.way}, {"mirroredName", mirroredSideName(p.name)}});
        }
        return {{"way", plan.way}, {"grooms", grooms}};
    }
    if (cmd == "library_mirrored") {  // the asset's mirrored copy, written to `to`
        return {{"warnings", writeMirroredGroomFile(needString(args, "path"), needString(args, "to"))}};
    }
    // ---- Linked grooms (groom_link.h): the link is its text, kept by the host with the groom ----
    if (cmd == "library_link") {
        // {path, index, way, editing}; with `pose` (the asset's points into the mesh's own space) a groom
        // set down by hand on the mesh given (points, triangles...), `mirrored`: its mirrored copy.
        const GroomAsset asset = readGroomAsset(needString(args, "path"));
        const std::vector<GroomFile> grooms = readGroomFiles(asset.path);
        const int index = static_cast<int>(optNumber(args, "index", 0.0));
        GroomLink link;
        if (args.contains("pose") && !args["pose"].is_null()) {
            const HostSpace space = spaceFrom(args);
            const bool mirrored = optBool(args, "mirrored", false);
            Vec3f middle = groomAssetAnchor(grooms, "Y").point;
            if (mirrored) middle.x = -middle.x;
            GroomPlacing::Spot spot;
            spot.pose = poseIn(args, "pose", space);
            spot.point = spot.pose.apply(middle);
            link = groomLinkTo(asset, grooms, index, spot, *hostMesh(args, space, blocks), mirrored, "Y");
        } else {
            // (The mesh a "bounds" one was fitted to, as it lay: its points given.)
            const MeshPtr target = args.contains("points") ? hostMesh(args, spaceFrom(args), blocks) : nullptr;
            link = groomLinkTo(asset, grooms, index, optString(args, "way", "own"), target.get(), "Y");
            link.editing = optBool(args, "editing", false);
        }
        return {{"link", groomLinkToJson(link)}};
    }
    if (cmd == "library_link_info") {  // {links: [text...]} -> {links: [{state, name, asset, groom, refusal}...]}
        const std::vector<std::string> dirs = groomLibraryDirs();
        json links = json::array();
        for (const std::string& text : strings(args, "links")) links.push_back(linkJson(text, dirs));
        return {{"links", links}};
    }
    if (cmd == "library_link_update" || cmd == "library_link_moved") {  // the linked groom saved at `path`
        const std::vector<GroomFile> now = readGroomFiles(needString(args, "path"));
        const GroomLink link = groomLinkFromJson(now.at(0).link);
        const std::optional<GroomAsset> asset = findLinkedAsset(link, groomLibraryDirs());
        if (!asset) fail("not_found", link.name + " is not in the library");
        if (cmd == "library_link_moved") {
            // ... once it is moved to the mesh given by `method` (markers: the groom's last transfer's).
            TransferOptions options;
            options.method = transferMethodFromName(needString(args, "method"));
            const HostSpace space = spaceFrom(args);
            if (args.contains("markers") && !args["markers"].is_null()) {
                options.markers = transferMarkersIn(args["markers"], space);
            } else if (usesMarkers(options.method)) {
                options.markers = now.at(0).transferMarkers;
            }
            const MeshPtr to = args.contains("points") ? hostMesh(args, space, blocks) : nullptr;
            options.keepLengths = optBool(args, "keepLengths", false);
            options.fitSize = optBool(args, "fitSize", false);
            return {{"link", groomLinkToJson(movedGroomLink(link, options, *now.at(0).data.scalp, readGroomFiles(asset->path), now.at(0).upAxis, to.get()))}};
        }
        // ... as its asset has it now, written to `to`, its images into `masks`, other files into `files`.
        std::vector<std::string> warnings;
        const GroomFile updated = updatedLinkedGroom(now.at(0), *asset, needString(args, "masks"), needString(args, "files"), {}, &warnings);
        writeGroomFiles(needString(args, "to"), {updated});
        return {{"link", updated.link}, {"warnings", warnings}};
    }
    if (cmd == "place_begin") {
        const HostSpace space = spaceFrom(args);
        auto placing = std::unique_ptr<Placing>(
            new Placing{space, GroomPlacing(readGroomFiles(needString(args, "path")), hostMesh(args, space, blocks), "Y")});
        if (optBool(args, "fit", true)) placing->core.fit();
        json r = placingJson(*placing);
        r["placing"] = state.next;
        state.placings[state.next++] = std::move(placing);
        return r;
    }
    if (cmd == "place_event") {
        // {placing, kind hover|press|drag|release, x, y, origin, direction, ctrl, shift} -> {moved, ...}
        Placing& p = placingOf(args, state);
        const std::string kind = needString(args, "kind");
        bool moved = false;
        if (kind == "release") {
            p.core.release();
        } else {
            const Vec3f origin = needed(pointIn(args, "origin", p.space), "origin");
            const Vec3f direction = needed(directionIn(args, "direction", p.space), "direction");
            const auto x = static_cast<float>(optNumber(args, "x", 0.0)), y = static_cast<float>(optNumber(args, "y", 0.0));
            if (kind == "hover") {
                moved = p.core.hover(origin, direction);
            } else if (kind == "press") {
                moved = p.core.press(placingDrag(optBool(args, "ctrl", false), optBool(args, "shift", false)), x, y, origin, direction);
            } else if (kind == "drag") {
                moved = p.core.drag(x, y, origin, direction);
            } else {
                fail("bad_request", "kind is hover, press, drag or release");
            }
        }
        json r = placingJson(p);
        r["moved"] = moved;
        return r;
    }
    if (cmd == "place_set") {  // {placing, turn, size, mirror, point, normal}: those given
        Placing& p = placingOf(args, state);
        if (args.contains("turn")) p.core.placer().setTurn(static_cast<float>(optNumber(args, "turn", 0.0)));
        if (args.contains("size")) p.core.placer().setSize(static_cast<float>(optNumber(args, "size", 1.0)));
        if (args.contains("mirror")) p.core.setMirror(optBool(args, "mirror", false));
        if (const std::optional<Vec3f> point = pointIn(args, "point", p.space)) p.core.put(*point, directionIn(args, "normal", p.space));
        return placingJson(p);
    }
    if (cmd == "place_end") {
        state.placings.erase(static_cast<int>(optNumber(args, "placing", 0.0)));
        return json::object();
    }
    fail("unknown_command", "no command '" + cmd + "'");
}

}  // namespace

std::string linkRefusal(const Session& s) {
    if (s.file.link.empty()) return {};
    try {
        const GroomLink link = groomLinkFromJson(s.file.link);
        return link.linked() ? linkedGroomRefusal(link) : std::string();
    } catch (const std::invalid_argument&) {  // (no link this GroomLab reads)
        return {};
    }
}

bool isLibraryCommand(const std::string& cmd) {
    static const std::set<std::string> kCommands = {
        "library_list", "library_asset", "library_folders", "library_tags", "library_save_begin", "library_save_finish",
        "library_save_cancel", "library_edit", "library_favorite", "library_previous", "library_remove", "library_picture_path",
        "library_view", "library_plan", "library_mirrored", "library_link", "library_link_info", "library_link_update",
        "library_link_moved", "place_begin", "place_event", "place_set", "place_end"};
    return kCommands.count(cmd) > 0;
}

json runLibraryCommand(const std::string& cmd, const json& args, BlockReader& blocks, LibraryState& state) {
    try {
        return run(cmd, args, blocks, state);
    } catch (const RequestError&) {
        throw;
    } catch (const std::invalid_argument& e) {
        fail("bad_request", e.what());
    } catch (const std::exception& e) {
        fail("io", e.what());
    }
}

}  // namespace groomlab::helper
