// SPDX-License-Identifier: Apache-2.0
#include "groomlab/groom_link.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

#include "groomlab/asset_files.h"
#include "groomlab/groom_package.h"
#include "groomlab/groom_transfer.h"
#include "groomlab/patch_placement.h"
#include "groomlab/paths.h"

namespace groomlab {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

json vec(const Vec3f& v) { return {v.x, v.y, v.z}; }
Vec3f vecFrom(const json& j) { return {j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>()}; }

const char* wayName(GroomLink::Way way) {
    return way == GroomLink::Way::Hand ? "hand" : way == GroomLink::Way::Transfer ? "transfer" : "own";
}

// The face's frame: its way out, its first edge, the third across them; as columns.
struct Frame {
    Vec3f origin;
    Mat3f axes;  // rows: the axes (what takes the world into the frame)
};
Frame frameAt(const ScalpMesh& mesh, const StrandRoot& at) {
    const ScalpMesh::Triangle& t = mesh.triangles().at(static_cast<std::size_t>(at.face));
    const std::vector<Vec3f>& p = mesh.points();
    const Vec3f a = p[static_cast<std::size_t>(t[0])], b = p[static_cast<std::size_t>(t[1])], c = p[static_cast<std::size_t>(t[2])];
    const Vec3f n = (b - a).cross(c - a).normalized(), u = (b - a).normalized();
    return {mesh.position(at), Mat3f{{n, u, n.cross(u)}}};
}
Mat3f transposed(const Mat3f& m) {
    return Mat3f{{Vec3f{m.rows[0].x, m.rows[1].x, m.rows[2].x}, Vec3f{m.rows[0].y, m.rows[1].y, m.rows[2].y},
                  Vec3f{m.rows[0].z, m.rows[1].z, m.rows[2].z}}};
}
Mat3f times(const Mat3f& a, const Mat3f& b) {
    const Mat3f columns = transposed(b);  // (its rows: b's columns)
    Mat3f out;
    for (std::size_t r = 0; r < 3; ++r) {
        out.rows[r] = {a.rows[r].dot(columns.rows[0]), a.rows[r].dot(columns.rows[1]), a.rows[r].dot(columns.rows[2])};
    }
    return out;
}
Similarity intoFrame(const Similarity& s, const Frame& f) {
    Similarity out = s;
    out.rotation = times(f.axes, s.rotation);
    out.translation = f.axes * (s.translation - f.origin);
    return out;
}
Similarity outOfFrame(const Similarity& s, const Frame& f) {
    const Mat3f back = transposed(f.axes);
    Similarity out = s;
    out.rotation = times(back, s.rotation);
    out.translation = back * s.translation + f.origin;
    return out;
}

bool zUp(const std::string& upAxis) { return upAxis == "Z" || upAxis == "z"; }
// What turns a Y-up point Z up (convertUpAxis's).
const Mat3f kYToZ{{Vec3f{1, 0, 0}, Vec3f{0, 0, -1}, Vec3f{0, 1, 0}}};

// A link's markers from one world's axis into another's: their points (their roots are the meshes').
void turnMarkers(std::vector<TransferMarker>& markers, const Mat3f& turn) {
    for (TransferMarker& m : markers) {
        m.oldPoint = turn * m.oldPoint;
        m.newPoint = turn * m.newPoint;
    }
}

// The asset's file from its library folder, the same for everyone who has that library.
std::string storedPath(const GroomAsset& asset) {
    std::vector<std::string> dirs = groomLibraryDirs();
    if (!asset.folder.empty()) dirs.insert(dirs.begin(), asset.folder);
    for (const std::string& dir : dirs) {
        if (dir.empty() || !insideFolder(asset.path, dir)) continue;
        const std::string from = fs::u8path(asset.path).lexically_normal().lexically_relative(fs::u8path(dir).lexically_normal()).generic_u8string();
        if (!from.empty() && from != "." && from.rfind("..", 0) != 0) return from;
    }
    return asset.path;
}

MeshPtr scalpIn(const GroomFile& given, const std::string& upAxis) {
    GroomFile file = given;
    convertUpAxis(file, zUp(upAxis) ? "Z" : "Y");
    return file.data.scalp;
}

Aabb boxOf(const ScalpMesh& mesh) {
    Aabb box;
    for (const Vec3f& p : mesh.points()) box.expand(p);
    return box;
}

// A mesh's far apart points, where they are (in a world of `upAxis`).
void keepLay(GroomLink& link, const ScalpMesh* mesh, const std::string& upAxis) {
    if (!mesh || mesh->pointCount() == 0) return;
    const std::vector<Vec3f>& p = mesh->points();
    std::set<std::size_t> picked;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            for (int z = -1; z <= 1; ++z) {
                const int on = std::abs(x) + std::abs(y) + std::abs(z);
                if (on != 1 && on != 3) continue;  // (the box's sides and corners)
                const Vec3f way{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
                std::size_t far = 0;
                for (std::size_t i = 1; i < p.size(); ++i) {
                    if (p[i].dot(way) > p[far].dot(way)) far = i;
                }
                picked.insert(far);
            }
        }
    }
    const Mat3f toY = transposed(kYToZ);
    for (const std::size_t i : picked) link.lay.push_back({static_cast<std::int32_t>(i), zUp(upAxis) ? toY * p[i] : p[i]});
    link.layMesh = scalpFingerprintText(mesh->topologyFingerprint());
}

// What takes `mesh` as it lies to how it lay for the link; none: it lies so, or that is not known.
std::optional<Similarity> laidAsThen(const GroomLink& link, const ScalpMesh& mesh, const std::string& upAxis) {
    if (link.lay.size() < 3 || scalpFingerprintText(mesh.topologyFingerprint()) != link.layMesh) return {};
    std::vector<Vec3f> now, then;
    for (const GroomLink::Mark& m : link.lay) {
        if (m.point < 0 || static_cast<std::size_t>(m.point) >= mesh.pointCount()) return {};
        now.push_back(mesh.points()[static_cast<std::size_t>(m.point)]);
        then.push_back(zUp(upAxis) ? kYToZ * m.at : m.at);
    }
    const float near = 1e-4f * std::max(boxOf(mesh).diagonal(), 1e-20f);
    bool same = true;
    for (std::size_t i = 0; i < now.size(); ++i) same = same && (now[i] - then[i]).length() <= near;
    if (same) return {};
    try {
        return fitSimilarity(now, then);
    } catch (const std::invalid_argument&) {  // (a mesh flattened to a line)
        return {};
    }
}

GroomLink linkTo(const GroomAsset& asset, const std::vector<GroomFile>& grooms, int index) {
    if (index < 0 || index >= static_cast<int>(grooms.size())) throw std::invalid_argument(asset.name + " has no groom " + std::to_string(index));
    GroomLink link;
    link.asset = storedPath(asset);
    link.name = asset.name;
    link.groom = grooms[static_cast<std::size_t>(index)].name;
    link.version = asset.version;
    link.controls = grooms[static_cast<std::size_t>(index)].data.controls;
    return link;
}

}  // namespace

// ---- The text ----

std::string groomLinkToJson(const GroomLink& link) {
    if (link.asset.empty()) return {};
    json out = {{"asset", link.asset}, {"name", link.name}, {"groom", link.groom}, {"version", link.version}};
    if (link.editing) out["editing"] = true;
    if (!link.controls.empty()) out["controls"] = link.controls;
    if (link.way == GroomLink::Way::Own) return out.dump();
    json& on = out["on"];
    on = {{"way", wayName(link.way)}, {"mesh", link.mesh}};
    if (link.way == GroomLink::Way::Transfer) {
        on["method"] = transferMethodName(link.transfer.method);
        if (!link.transfer.markers.empty()) on["markers"] = json::parse(transferMarkersToJson(link.transfer.markers));
        if (link.transfer.keepLengths) on["keepLengths"] = true;
        if (link.transfer.fitSize) on["fitSize"] = true;
        if (!link.lay.empty()) {
            json& lay = on["lay"];
            lay = {{"mesh", link.layMesh}, {"points", json::array()}};
            for (const GroomLink::Mark& m : link.lay) lay["points"].push_back({m.point, m.at.x, m.at.y, m.at.z});
        }
    } else {
        on["at"] = {link.at.face, link.at.u, link.at.v};
        on["turn"] = {vec(link.pose.rotation.rows[0]), vec(link.pose.rotation.rows[1]), vec(link.pose.rotation.rows[2])};
        on["size"] = link.pose.scale;
        on["move"] = vec(link.pose.translation);
        if (link.mirrored) on["mirrored"] = true;
    }
    return out.dump();
}

GroomLink groomLinkFromJson(const std::string& text) {
    GroomLink link;
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) return link;
    try {
        const json in = json::parse(text);
        link.asset = in.at("asset").get<std::string>();
        link.name = in.value("name", std::string());
        link.groom = in.value("groom", std::string());
        link.version = in.value("version", std::string());
        link.editing = in.value("editing", false);
        if (in.contains("controls")) link.controls = in.at("controls").get<std::map<std::string, float>>();
        if (!in.contains("on")) return link;
        const json& on = in.at("on");
        const std::string way = on.at("way").get<std::string>();
        link.mesh = on.value("mesh", std::string());
        if (way == "transfer") {
            link.way = GroomLink::Way::Transfer;
            link.transfer.method = transferMethodFromName(on.at("method").get<std::string>());
            if (on.contains("markers")) link.transfer.markers = transferMarkersFromJson(on.at("markers").dump());
            link.transfer.keepLengths = on.value("keepLengths", false);
            link.transfer.fitSize = on.value("fitSize", false);
            if (on.contains("lay")) {
                link.layMesh = on.at("lay").at("mesh").get<std::string>();
                for (const json& m : on.at("lay").at("points")) {
                    link.lay.push_back({m.at(0).get<std::int32_t>(), {m.at(1).get<float>(), m.at(2).get<float>(), m.at(3).get<float>()}});
                }
            }
        } else if (way == "hand") {
            link.way = GroomLink::Way::Hand;
            link.at = {on.at("at").at(0).get<std::int32_t>(), on.at("at").at(1).get<float>(), on.at("at").at(2).get<float>()};
            for (std::size_t r = 0; r < 3; ++r) link.pose.rotation.rows[r] = vecFrom(on.at("turn").at(r));
            link.pose.scale = on.at("size").get<float>();
            link.pose.translation = vecFrom(on.at("move"));
            link.mirrored = on.value("mirrored", false);
        } else if (way != "own") {
            throw std::invalid_argument("no way called " + way);
        }
        return link;
    } catch (const std::exception& e) {
        throw std::invalid_argument(std::string("not a link to the library: ") + e.what());
    }
}

// ---- Made ----

GroomLink groomLinkTo(const GroomAsset& asset, const std::vector<GroomFile>& grooms, int index, const std::string& way,
                      const ScalpMesh* target, const std::string& upAxis) {
    GroomLink link = linkTo(asset, grooms, index);
    if (way == "bounds") {
        link.way = GroomLink::Way::Transfer;
        link.transfer.method = TransferMethod::Bounds;
        link.transfer.fitSize = true;
        keepLay(link, target, upAxis);
    }
    return link;
}

GroomLink groomLinkTo(const GroomAsset& asset, const std::vector<GroomFile>& grooms, int index, const GroomPlacing::Spot& spot,
                      const ScalpMesh& target, bool mirrored, const std::string& upAxis) {
    GroomLink link = linkTo(asset, grooms, index);
    const SurfacePoint under = target.closestPoint(spot.point);
    if (under.root.face < 0) throw std::invalid_argument("the mesh to put the groom on has no faces");
    link.way = GroomLink::Way::Hand;
    link.at = under.root;
    link.mesh = scalpFingerprintText(target.topologyFingerprint());
    link.pose = intoFrame(spot.pose, frameAt(target, link.at));
    if (zUp(upAxis)) link.pose.rotation = times(link.pose.rotation, kYToZ);
    link.mirrored = mirrored;
    return link;
}

GroomLink movedGroomLink(const GroomLink& link, const TransferOptions& options, const ScalpMesh& from, const std::vector<GroomFile>& grooms,
                         const std::string& upAxis, const ScalpMesh* to) {
    const std::string instead = ". Make it local first (right-click it, Make Local), or add it again on the new mesh";
    if (link.way != GroomLink::Way::Own) {
        throw std::invalid_argument("the groom follows " + link.name + " in the library, on the mesh it was put on" + instead);
    }
    const auto groom = std::find_if(grooms.begin(), grooms.end(), [&](const GroomFile& g) { return g.name == link.groom; });
    const MeshPtr own = groom == grooms.end() ? nullptr : scalpIn(*groom, upAxis);
    const bool same = own && own->topologyFingerprint() == from.topologyFingerprint();
    if (!same) throw std::invalid_argument("the groom is on another mesh than " + link.name + "'s own in the library" + instead);
    if (options.method == TransferMethod::Closest) {
        const float near = 1e-3f * std::max(boxOf(*own).diagonal(), 1e-20f);
        for (std::size_t i = 0; i < own->pointCount(); ++i) {
            if ((own->points()[i] - from.points()[i]).length() > near) {
                throw std::invalid_argument("the groom's mesh was moved since it was added, and a linked groom is put on the new mesh from "
                                            "where the library has it: pick another method, as Match the Bounds" + instead);
            }
        }
    }
    GroomLink out = link;
    out.way = GroomLink::Way::Transfer;
    out.transfer = options;
    if (zUp(upAxis)) turnMarkers(out.transfer.markers, transposed(kYToZ));
    out.mesh = scalpFingerprintText(from.topologyFingerprint());
    keepLay(out, to, upAxis);
    return out;
}

// ---- Followed ----

std::optional<GroomAsset> findLinkedAsset(const GroomLink& link, const std::vector<std::string>& dirs) {
    if (link.asset.empty()) return {};
    std::error_code ec;
    const fs::path stored = fs::u8path(link.asset);
    if (stored.is_absolute()) {
        if (!fs::is_regular_file(stored, ec)) return {};
        return readGroomAsset(link.asset);
    }
    for (const std::string& dir : dirs) {
        const fs::path file = fs::u8path(dir) / stored;
        if (fs::is_regular_file(file, ec)) return readGroomAsset(file.generic_u8string());
    }
    return {};
}

GroomLinkState groomLinkState(const GroomLink& link, const std::optional<GroomAsset>& asset) {
    if (link.asset.empty()) return GroomLinkState::None;
    if (link.editing) return GroomLinkState::Editing;
    if (!asset) return GroomLinkState::Missing;
    return asset->version == link.version ? GroomLinkState::Current : GroomLinkState::Update;
}

const char* groomLinkStateName(GroomLinkState state) {
    switch (state) {
        case GroomLinkState::Current: return "current";
        case GroomLinkState::Update: return "update";
        case GroomLinkState::Missing: return "missing";
        case GroomLinkState::Editing: return "editing";
        case GroomLinkState::None: break;
    }
    return "";
}

LinkedPlacement placeLinkedGroom(const GroomLink& link, const std::vector<GroomFile>& grooms, const MeshPtr& mesh, const std::string& upAxis) {
    if (!mesh || mesh->triangleCount() == 0) throw std::runtime_error("the groom has no scalp");
    LinkedPlacement out;
    // By its name; a groom renamed in an asset of one is that one.
    const auto named = std::find_if(grooms.begin(), grooms.end(), [&](const GroomFile& g) { return g.name == link.groom; });
    if (named == grooms.end() && grooms.size() != 1) {
        throw std::runtime_error(link.name + " in the library has no groom named " + link.groom + " any more: make this one local, or remove it");
    }
    out.index = named == grooms.end() ? 0 : static_cast<int>(named - grooms.begin());
    const MeshPtr own = scalpIn(grooms[static_cast<std::size_t>(out.index)], upAxis);
    if (!own) throw std::runtime_error(link.name + " in the library has no scalp");

    if (link.way == GroomLink::Way::Hand) {
        if (scalpFingerprintText(mesh->topologyFingerprint()) != link.mesh || link.at.face < 0 ||
            static_cast<std::size_t>(link.at.face) >= mesh->triangleCount()) {
            throw std::runtime_error("the mesh " + link.name + " was placed on has other faces now: place it again from the library, or make it local");
        }
        const PatchAnchor anchor = groomAssetAnchor(grooms, upAxis);
        out.mirrored = link.mirrored;
        out.way = "transfer";
        out.pose = outOfFrame(link.pose, frameAt(*mesh, link.at));
        if (zUp(upAxis)) out.pose->rotation = times(out.pose->rotation, transposed(kYToZ));
        const Vec3f facing = !anchor.patch ? Vec3f{} : link.mirrored ? Vec3f{-anchor.normal.x, anchor.normal.y, anchor.normal.z} : anchor.normal;
        out.options = patchTransferOptions(anchor.reach() * out.pose->scale, (out.pose->rotation * facing).normalized());
        return out;
    }
    if (scalpMismatch(mesh.get(), own.get()).empty()) {
        out.way = "same";
        return out;
    }
    out.way = "transfer";
    if (link.way == GroomLink::Way::Transfer) {
        out.options = link.transfer;
        out.laid = laidAsThen(link, *mesh, upAxis);
        if (zUp(upAxis)) turnMarkers(out.options.markers, kYToZ);
        if (scalpFingerprintText(own->topologyFingerprint()) != link.mesh) {
            for (TransferMarker& m : out.options.markers) m.oldRoot = {};  // (read at their points: the asset has another scalp now)
        }
        return out;
    }
    // Its own mesh in the scene, and the asset has another one now.
    const Aabb from = boxOf(*own), to = boxOf(*mesh);
    if (groomAssetPlacement(false, from.lo, from.hi, to.lo, to.hi) != "bounds") {
        throw std::runtime_error(link.name + " is on a mesh of another shape in the library now: add it again, or make this one local");
    }
    out.options.method = TransferMethod::Bounds;
    out.options.fitSize = true;
    return out;
}

GroomFile updatedLinkedGroom(const GroomFile& now, const GroomAsset& asset, const std::string& mapsDir, const std::string& filesDir,
                             const std::string& base, std::vector<std::string>* warnings) {
    GroomLink link = groomLinkFromJson(now.link);
    if (!link.linked()) throw std::runtime_error("the groom is not linked to the library");
    const MeshPtr mesh = now.data.scalp;
    const std::vector<GroomFile> grooms = readGroomFiles(asset.path);
    const LinkedPlacement place = placeLinkedGroom(link, grooms, mesh, now.upAxis);
    GroomFile file = grooms[static_cast<std::size_t>(place.index)];
    link.name = asset.name;
    link.groom = file.name;
    link.version = asset.version;
    if (place.mirrored) mirrorGroomFile(file, warnings);
    convertUpAxis(file, now.upAxis);
    takeGroomFiles(file, mapsDir, filesDir, base, warnings);
    if (place.pose) poseGroomFile(file, *place.pose);
    if (place.way == "transfer") {
        MapProjectionFiles files;
        files.resolve = [&file, &base](const std::string& stored) { return resolveGroomPath(file, stored, base); };
        files.write = [&mapsDir, &base](const std::string& name, const TexturePaint& paint) {
            std::error_code ec;
            fs::create_directories(fs::u8path(mapsDir), ec);
            const std::string target = freeFilePath(mapsDir + "/" + name + ".png");
            paint.save(target);
            return base.empty() ? target : pathFromGroomFolder(target, base);
        };
        // (The mesh as the scene has it: what the maps of the version before left on it goes.)
        ScalpMesh plain = *mesh;
        for (const auto& [name, map] : now.data.maps) {
            if (map.kind == "vertices") plain.removeColorSet(name);
        }
        if (place.laid) {
            std::vector<Vec3f> points = plain.points();
            for (Vec3f& p : points) p = place.laid->apply(p);
            moveGroomFile(file, plain.withPoints(points), place.options, groomFileScale(file.data), true, files, warnings);
            poseGroomFile(file, place.laid->inverse());
            // Back on the mesh itself, posed as it is now, with what was painted.
            auto scalp = std::make_shared<ScalpMesh>(std::move(plain));
            for (const std::string& set : file.data.scalp->colorSetNames()) scalp->setCornerColors(set, *file.data.scalp->cornerColors(set));
            scalp->setRenderSubdivision(file.data.scalp->renderSubdivision(), file.data.scalp->renderSubdivisionFrom());
            file.data.scalp = scalp;
        } else {
            moveGroomFile(file, plain, place.options, groomFileScale(file.data), true, files, warnings);
        }
    } else {
        // The same points and faces: on the scene's mesh, the asset's painted vertex maps on it.
        auto scalp = std::make_shared<ScalpMesh>(*mesh);
        for (const auto& [name, map] : now.data.maps) {
            if (map.kind == "vertices") scalp->removeColorSet(name);
        }
        for (const std::string& set : file.data.scalp->colorSetNames()) scalp->setCornerColors(set, *file.data.scalp->cornerColors(set));
        const ScalpMesh& smooth = scalp->renderSubdivision() > 0 ? *mesh : *file.data.scalp;
        scalp->setRenderSubdivision(smooth.renderSubdivision(), smooth.renderSubdivisionFrom());
        file.data.scalp = scalp;
        file.data.scalpFingerprint = scalp->topologyFingerprint();
    }
    // Its size follows the mesh's area here: the transform it was scaled by is in the scene it came from.
    if (file.data.scaleSource == ScaleSource::Transform) file.data.scaleSource = ScaleSource::Area;
    // The Controls set in the scene stay so.
    const std::map<std::string, float> was = std::exchange(link.controls, file.data.controls);
    for (auto& [name, value] : file.data.controls) {
        const auto set = now.data.controls.find(name), brought = was.find(name);
        if (set != now.data.controls.end() && brought != was.end() && set->second != brought->second) value = set->second;
    }
    for (const auto& [name, keys] : now.controlKeys) {
        if (file.data.controls.count(name) > 0) file.controlKeys[name] = keys;
    }
    // The scene's own.
    file.name = now.name;
    file.source = now.source;
    file.scalpCache = now.scalpCache;
    file.data.followScalp = now.data.followScalp;
    for (const auto& [name, collider] : now.data.meshes) file.data.meshes[name] = collider;
    file.link = groomLinkToJson(link);
    return file;
}

std::string linkedGroomRefusal(const GroomLink& link) {
    return "This groom follows " + (link.name.empty() ? std::string("its asset") : link.name) +
           " in the library. In the Groom Library, Edit Original changes it everywhere; Make Local lets you change it here only";
}

}  // namespace groomlab
