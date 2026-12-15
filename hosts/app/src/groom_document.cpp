// SPDX-License-Identifier: Apache-2.0
#include "groom_document.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <variant>

#include "groomlab/alembic_io.h"
#include "groomlab/asset_files.h"
#include "groomlab/groom_package.h"
#include "groomlab/attributes.h"
#include "groomlab/flow.h"
#include "groomlab/graph_controls.h"
#include "groomlab/graph_edit.h"
#include "groomlab/graph_inserts.h"
#include "groomlab/graph_pins.h"
#include "groomlab/graph_portals.h"
#include "groomlab/graph_io.h"
#include "groomlab/node_library.h"
#include "groomlab/parts.h"
#include "groomlab/paths.h"
#include "groomlab/presets.h"
#include "groomlab/random.h"
#include "groomlab/scales.h"
#include "groomlab/operators.h"
#include "groomlab/sculpt.h"
#include "groomlab/subdivision.h"
#include "groomlab/texture.h"
#include "groomlab/transfer.h"
#include "groomlab/stroke.h"
#include "groomlab/groom_transfer.h"
#include "groomlab/patch_placement.h"
#include "graph_presets.h"

namespace groomlab::app {

using nlohmann::json;

namespace {

// Whether an image is a color one (any texel not gray, or not opaque): a texture map's channels.
int channelsOfImage(const Texture::Image& image) {
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
        if (image.rgba[i] != image.rgba[i + 1] || image.rgba[i + 1] != image.rgba[i + 2] || image.rgba[i + 3] != 1.0f) return kColorMap;
    }
    return kGrayMap;
}


std::string forwardSlashes(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
}

}  // namespace

std::unique_ptr<GroomDocument> GroomDocument::open(const std::string& path) { return open(path, 0); }

int GroomDocument::groomCount(const std::string& path) {
    try {
        return static_cast<int>(readGroomFiles(path).size());
    } catch (const std::exception& e) {
        throw std::runtime_error(e.what());
    }
}

std::unique_ptr<GroomDocument> GroomDocument::open(const std::string& path, int index) {
    try {
        std::vector<GroomFile> grooms = readGroomFiles(path);
        if (index < 0 || index >= static_cast<int>(grooms.size())) {
            throw std::runtime_error("'" + path + "' holds no groom " + std::to_string(index));
        }
        GroomFile file = std::move(grooms[static_cast<std::size_t>(index)]);
        if (!file.data.scalp) throw std::runtime_error("'" + path + "' has no scalp: make a new groom on a mesh instead");
        convertUpAxis(file, "Y");  // the app is Y-up, as Maya: a Z-up file (Blender's) turns a quarter about X
        return std::unique_ptr<GroomDocument>(new GroomDocument(std::move(file), path));
    } catch (const std::runtime_error&) {
        throw;
    } catch (const std::exception& e) {
        throw std::runtime_error(e.what());
    }
}

std::unique_ptr<GroomDocument> GroomDocument::newOnMesh(MeshPtr scalp, const std::string& meshPath) {
    if (!scalp || scalp->triangleCount() == 0) throw std::runtime_error("the mesh has no triangles");
    GroomFile file;
    file.data.scalp = std::move(scalp);
    file.data.graphJson = "{}";
    file.source = meshPath;
    return std::unique_ptr<GroomDocument>(new GroomDocument(std::move(file), {}));
}

std::unique_ptr<GroomDocument> GroomDocument::newCardBlock(const groomlab::CardBlock& block, const CardAtlasSettings& settings,
                                                           const std::string& graphJson) {
    GroomFile file;
    file.data.scalp = cardBlockScalp(block);
    file.data.graphJson = graphJson.empty() ? cardBlockGraphJson() : graphJson;
    file.data.hierarchyJson = cardBlockGuidesJson(block);
    file.cardBlock = cardBlockToJson(block, settings);
    file.source = "card atlas";
    return std::unique_ptr<GroomDocument>(new GroomDocument(std::move(file), {}));
}

std::unique_ptr<GroomDocument> GroomDocument::newOnAlembic(const std::string& abcPath, const std::string& object) {
    try {
        AlembicMeshReader reader(abcPath, object);
        double start = 0.0;
        const bool animated = reader.timeRange(&start, nullptr);
        // The scalp as the cache's first sample has it (a still cache: its one mesh).
        const MeshPtr scalp = reader.meshAt(animated ? start : 0.0);
        if (!scalp || scalp->triangleCount() == 0) throw std::runtime_error("the mesh has no triangles");
        GroomFile file;
        file.data.scalp = scalp;
        file.data.graphJson = "{}";
        file.source = abcPath;
        if (animated) {
            // The file follows the cache frame by frame (GroomScene reads the points of each
            // time on this topology); the path as given, absolute or relative to the cwd, which
            // save keeps (a groom file beside the cache would hold the same path).
            file.scalpCache.file = abcPath;
            file.scalpCache.object = object.empty() ? reader.meshName() : object;
        }
        auto document = std::unique_ptr<GroomDocument>(new GroomDocument(std::move(file), {}));
        if (animated) document->time_ = start;
        return document;
    } catch (const std::runtime_error&) {
        throw;
    } catch (const std::exception& e) {
        throw std::runtime_error(e.what());
    }
}

GroomDocument::GroomDocument(GroomFile file, std::string path) : path_(std::move(path)), name_(file.name) {
    try {
        scene_ = std::make_unique<GroomScene>(std::move(file));
    } catch (const std::exception& e) {
        throw std::runtime_error(e.what());
    }
    // Every operator's spec once: what the panels show for each node type.
    for (const json& spec : json::parse(operatorSpecsJson())) specs_[spec.at("type").get<std::string>()] = spec;
    refreshLibrary();
    // The graph as the core writes it: every node with every param (defaults filled in), so the
    // panels edit values that are there and the file saved holds the whole look.
    loadGraph(scene_->file().data.graphJson);
    loadMaps();
    controlKeys_ = scene_->file().controlKeys;
    // (The document keys its controls itself, applyControlKeys, a drag between keys showing until the
    // frame changes: the session applies none of its own, as it does for the CLI and Python.)
    session().setControlKeys({});
    // The groups' own colors and the hidden groups as the file keeps them (Maya's attributes' text).
    for (const auto& [group, color] : guideGroupColorWords(scene_->file().guideGroupColors)) groupColors_[group] = color;  // (display.h)
    hiddenGroups_ = parseHiddenGuideGroups(scene_->file().hiddenGuideGroups);
    braidTubes_ = scene_->file().braidTubes;  // Show Tubes' nodes
    scalpMapShaded_ = scene_->file().scalpMapShaded;  // the scalp's map lit (issue #179)
    // The caches' first frame is where an animated groom opens (Maya opens at the range's start).
    double first = 0.0;
    if (scene_->timeRange(&first, nullptr)) time_ = first;
    adoptBake();
    simBakes_ = scene_->file().simCaches;  // the scene's session reads them already
}

// ---- Painted maps -----------------------------------------------------------------------------

std::string GroomDocument::resolveMapPath(const std::string& stored) const {
    // As every host resolves it (core's resolveGroomPath: variables, then the groom's folder,
    // where it was read from or saved to since, and the file's search paths).
    const std::string folder = path_.empty() ? std::string() : std::filesystem::u8path(path_).parent_path().u8string();
    return forwardSlashes(resolveGroomPath(scene_->file(), stored, folder));
}

void GroomDocument::loadMaps() {
    const GroomFile& file = scene_->file();
    fileCatalog_ = file.data.maps;
    // The vertex maps from the scalp's color sets, the texture maps' files (scalpMapsFromGroomData,
    // as the Maya host imports them). The catalog says whether a map is color (files written since
    // it did); an older file's map is color when its values are (a corner not gray or not opaque,
    // a texel likewise).
    ScalpMaps maps = scalpMapsFromGroomData(file.data);
    for (auto& [name, entry] : maps.maps) {
        const auto it = file.data.maps.find(name);
        if (entry.kind != "texture" || (it != file.data.maps.end() && it->second.channels == kColorMap)) continue;
        try {
            const TexturePtr texture = loadTexture(resolveMapPath(entry.texture));
            if (texture && texture->image()) entry.channels = channelsOfImage(*texture->image());
        } catch (const std::exception&) {
        }
    }
    // Guide layers stay the hierarchy's; nothing to hand the session for them.
    if (!maps.maps.empty()) session().setScalpMaps(std::move(maps));
}

std::vector<PaintedMap> GroomDocument::maps() const {
    maps_.clear();
    const GroomSession& session = scene_->session();
    // Every host's list (core's listMaps: by name, a scalp map of a layer's name wins, as the Map node reads it).
    const HierarchyPtr h = scene_->session().authoredHierarchy();
    for (const ListedMap& m : listMaps(session.scalpMaps(), h.get())) {
        maps_.push_back({m.name, m.kind, m.channels, m.texture, m.freezeMask});
    }
    return maps_;
}

const PaintedMap* GroomDocument::map(const std::string& name) const {
    maps();  // fills maps_, which the pointer points into
    for (const PaintedMap& m : maps_) {
        if (m.name == name) return &m;
    }
    return nullptr;
}

std::string GroomDocument::newUntitledFolder() {
    static int untitled = 0;
    std::error_code ec;
    const std::filesystem::path temp = std::filesystem::temp_directory_path(ec);
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return forwardSlashes((temp / "groomlab" / ("untitled_" + std::to_string(now) + "_" + std::to_string(++untitled))).u8string());
}

std::string GroomDocument::assetFolder(const std::string& kind) const {
    if (path_.empty()) {
        // Untitled: a folder of this groom's own in the temp folder (two untitled grooms never
        // share files), taken along by the first save.
        if (untitledRoot_.empty()) untitledRoot_ = newUntitledFolder();
        return kind.empty() ? untitledRoot_ : untitledRoot_ + "/" + kind;
    }
    const std::filesystem::path groom = std::filesystem::u8path(path_);
    return groomlab::assetFolder(forwardSlashes(groom.parent_path().u8string()), groom.stem().u8string(), kind);
}

std::string GroomDocument::groomFolder(const std::string& kind) const {
    // (Saved: groom_package.h groomFileFolder, every host's; untitled: in its temp folder.)
    return path_.empty() ? assetFolder(kind) + "/" + fileSafeName(displayName()) : groomFileFolder(path_, name_, kind);
}

std::string GroomDocument::mapsDirectory() const {
    if (path_.empty()) return {};
    // The groom's own folder in masks, as Maya keeps a groom's (masks/<groom>) and Blender a
    // scalp's (masks/<scalp>): groomlab/<name>/masks/<name>.
    return groomFolder("masks");
}

std::string GroomDocument::textureMapFile(const std::string& name) const {
    const ScalpMaps& maps = scene_->session().scalpMaps();
    const auto it = maps.maps.find(name);
    if (it == maps.maps.end() || it->second.kind != "texture") return {};
    return resolveMapPath(it->second.texture);
}

void GroomDocument::commitMaps(const std::string& label, const ScalpMaps& maps) {
    StrokeEdit edit;
    edit.mode = label;
    edit.set(StrokeField::ScalpMaps, maps.toJson());
    commitStroke(std::move(edit));
    history_.last().label = label;
}

std::string GroomDocument::createMap(const std::string& name, const std::string& kind, bool color, float value, int resolution,
                                     const PaintColor& fill) {
    // Every host's New Map (the editor's createMap, map_edits.h): a guide layer, a vertex map, or a
    // texture map whose image is written now in the groom's maps folder (a free name), stored
    // relative to the groom; the image's files kept in the step so an undo takes it away.
    MapCreateRequest create;
    create.kind = kind;
    create.color = color;
    create.value = value;
    create.fill = fill;
    create.resolution = resolution;
    MapFiles files;
    files.mapsFolder = mapsDirectory();
    files.groomFolder = path_.empty() ? std::string() : std::filesystem::u8path(path_).parent_path().u8string();
    files.resolve = [this](const std::string& stored) { return resolveMapPath(stored); };
    const MeshPtr cage = session().cageScalp();  // vertex maps are stored per vertex of the cage
    MapCreate made;
    try {
        made = groomlab::createMap(session().scalpMaps(), session().authoredHierarchy().get(),
                                   cage && cage->pointCount() > 0 ? cage.get() : nullptr, name, create, files);
    } catch (const std::exception& e) {
        return e.what();
    }
    const std::string label = "create map " + name;
    if (made.guideLayer) return editGuides(label, [&](GuideHierarchy& h) { applyCreatedLayer(h, name, made); });
    const std::size_t undoBefore = history_.undoIndex();
    commitMaps(label, made.maps);
    attachSide(undoBefore, label, std::move(made.files));
    return {};
}

std::string GroomDocument::renameMap(const std::string& from, const std::string& to) {
    // Every host's rename (the editor's renameMap, map_edits.h): the readers retargeted, a texture
    // map's image following the name (moved, or copied when another map reads it; all or nothing),
    // its file's states kept in the step so an undo puts the image back too.
    MapFiles files;
    files.mapsFolder = mapsDirectory();
    files.groomFolder = path_.empty() ? std::string() : std::filesystem::u8path(path_).parent_path().u8string();
    files.resolve = [this](const std::string& stored) { return resolveMapPath(stored); };
    MapRename renamed;
    try {
        renamed = groomlab::renameMap(session().scalpMaps(), session().storedHierarchy().get(), graph_.dump(), from, to, files);
    } catch (const std::exception& e) {
        return e.what();
    }
    if (from == to) return {};
    const std::string label = "rename map " + from;
    const std::size_t undoBefore = history_.undoIndex();
    if (renamed.guideLayer) {
        const std::string error = editGuides(label, [&](GuideHierarchy& h) { h.renameAttribute(from, to); });
        if (!error.empty()) return error;
    } else {
        paints_.erase(from);
        commitMaps(label, renamed.maps);
    }
    // The graph's readers in the same undo step (the entry holds the maps' texts and the whole
    // graph before and after), so an undo puts both back; the image's files with them.
    if (!renamed.graph.empty()) {
        const json before = graph_;
        graph_ = json::parse(renamed.graph);
        const std::string error = applyGraph();
        if (!error.empty()) {
            graph_ = before;
            applyGraph();
            return error;
        }
        Edit& entry = history_.last();
        entry.whole = true;
        entry.graphBefore = before;
        entry.graphAfter = graph_;
    }
    attachSide(undoBefore, label, std::move(renamed.files));
    return {};
}

std::shared_ptr<TexturePaint> GroomDocument::texturePaint(const std::string& name, int channels, int resolution) {
    const std::string full = textureMapFile(name);
    if (full.empty()) throw std::runtime_error("this groom has no texture map named " + name);
    const MeshPtr scalp = session().scalp();
    if (!scalp) throw std::runtime_error("the scalp has no UVs to paint a texture map on");
    requirePaintablePng(full);
    // The paint the last stroke left is painted on while the file is what it wrote (and the
    // scalp and channels the same); otherwise the file is opened as it reads now, or a blank
    // map made when it is not there yet (scalp_paint.h, as the Maya host's brush keeps it).
    try {
        return paints_[name].take(*scalp, full, channels, resolution);
    } catch (...) {
        paints_.erase(name);
        throw;
    }
}

void GroomDocument::writeTexturePaint(const std::string& name) {
    auto it = paints_.find(name);
    if (it == paints_.end() || !it->second.paint) return;
    KeptTexturePaint& opened = it->second;
    std::filesystem::create_directories(std::filesystem::u8path(opened.path).parent_path());
    opened.paint->save(opened.path);
    opened.written();
    // The graph reads the file through the texture cache (by path and stamp): the Map nodes
    // see the new image on the next evaluation.
}

void GroomDocument::applyTextureEdit(const StrokeEdit& edit, bool after) {
    if (edit.textureMap.empty() || edit.texture.empty()) return;
    try {
        const std::shared_ptr<TexturePaint> paint = texturePaint(edit.textureMap, edit.texture.channels, edit.texture.width);
        paint->applyEdit(edit.texture, after);
        writeTexturePaint(edit.textureMap);
    } catch (const std::exception&) {
        // The map went (removed, or its file): nothing to put the tiles into.
    }
}

ScalpMapView GroomDocument::scalpMapView(const std::string& name, const std::string& channel) {
    ScalpMapView view = session().scalpMapView(name, channel);
    if (view.kind != "texture") return view;
    const MeshPtr scalp = session().scalp();
    if (!scalp || !scalp->hasUVs()) {
        view.kind.clear();
        return view;
    }
    // The image (the brush's live one while painting, else the file's) at each vertex's uv:
    // the viewport draws the map per vertex, which is the texture at the scalp's own resolution.
    const std::uint64_t key = hashCombine(hashCombine(view.version, scalp->contentHash()), view.channels);
    if (key != mapViewKey_ || !mapViewValues_) {
        // Every host's sampling (groom_session.h textureMapAtVertices).
        const std::shared_ptr<std::vector<float>> values = textureMapAtVertices(view, *scalp);
        if (!values) {
            view.kind.clear();
            return view;
        }
        mapViewValues_ = values;
        mapViewKey_ = key;
    }
    view.kind = "vertices";
    view.values = mapViewValues_;
    view.texture.clear();
    view.preview = nullptr;
    return view;
}

GroomDocument::~GroomDocument() = default;

// ---- Time ----------------------------------------------------------------------------------------

double GroomDocument::framesPerSecond() const {
    const double fps = scene_->framesPerSecond();
    return fps > 0.0 ? fps : 24.0;
}

bool GroomDocument::cacheFrameRange(double* first, double* last) const {
    double start = 0.0, end = 0.0;
    if (!scene_->timeRange(&start, &end)) return false;
    // Frames as Maya numbers them: a sample at 1/24 s is frame 1 (rounded: the samples sit on
    // frames up to the file's precision).
    const double fps = framesPerSecond();
    if (first) *first = std::round(secondsToFrame(start, fps));
    if (last) *last = std::round(secondsToFrame(end, fps));
    return true;
}

void GroomDocument::setFollowScalp(bool on) {
    if (session().followScalp() == on) return;
    session().setFollowScalp(on);
    dirty_ = true;
}

void GroomDocument::setScaleSource(ScaleSource source) {
    if (session().scaleSource() == source) return;
    session().setScaleSource(source);
    dirty_ = true;
}

void GroomDocument::setScaleReference() {
    if (!(session().scaleArea() > 0.0) || session().scaleReference() == session().scaleArea()) return;
    session().setScaleReference(session().scaleArea());
    dirty_ = true;
}

int GroomDocument::scalpSubdivision() const {
    const MeshPtr& scalp = scene_->file().data.scalp;
    return scalp ? std::clamp(scalp->renderSubdivision(), 0, kMaxSubdivisionLevels) : 0;
}

std::string GroomDocument::setScalpSubdivision(int levels) {
    const MeshPtr& scalp = scene_->file().data.scalp;
    if (!scalp) return "the groom has no scalp";
    if (levels < 0 || levels > kMaxSubdivisionLevels) return "Scalp Subdivision is off or 1 to " + std::to_string(kMaxSubdivisionLevels);
    const Edit::Subdivision before{scalp->renderSubdivision(), scalp->renderSubdivisionFrom()};
    const Edit::Subdivision after{levels, levels > 0 ? std::string("Scalp Subdivision") : std::string()};
    if (before.levels == after.levels) return {};
    commitPreview();
    Edit edit;
    edit.side = true;
    edit.label = "scalp subdivision";
    edit.subdivision = std::make_pair(before, after);
    applySide(edit, true);
    record(std::move(edit));
    dirty_ = true;
    return {};
}

int GroomDocument::scalpLevels() const {
    const std::map<std::string, int> levels = session().scalpSubdivisions();
    const auto it = levels.find(kMainScalpName);
    return it == levels.end() ? 0 : it->second;
}

std::size_t GroomDocument::refinedTriangleCount(const ScalpMesh& cage, int levels) {
    levels = std::clamp(levels, 0, kMaxSubdivisionLevels);
    if (levels == 0) return cage.triangleCount();
    // Level 1 makes a quad per corner of each face (a polygon of n triangles has n + 2 corners; a
    // mesh without polygons is its triangles); each further level makes four of each quad.
    std::size_t corners = 0;
    if (cage.polygons().empty()) {
        corners = 3 * cage.triangleCount();
    } else {
        for (const std::int32_t n : cage.polygons()) corners += n > 0 ? static_cast<std::size_t>(n) + 2 : 0;
    }
    std::size_t triangles = 2 * corners;
    for (int l = 1; l < levels; ++l) triangles *= 4;
    return triangles;
}

MeshPtr GroomDocument::refinedFileScalp() const {
    const MeshPtr& scalp = scene_->file().data.scalp;
    const int levels = scalpLevels();
    if (!scalp || levels == 0) return scalp;
    // Kept by the scalp's surface (its render level changes the mesh object, not the surface).
    if (!refinedFrom_ || refinedFrom_->surfaceHash() != scalp->surfaceHash() || refinedFrom_->polygonHash() != scalp->polygonHash()) {
        // The surface alone: points, triangles, polygons and UVs (the views neither show nor pick
        // the color sets).
        auto cage = std::make_shared<ScalpMesh>(scalp->points(), scalp->triangles());
        if (scalp->hasUVs()) cage->setCornerUVs(scalp->cornerUVs());
        cage->setPolygons(scalp->polygons());
        refinedFrom_ = std::move(cage);
        refinedByLevel_.clear();
    }
    MeshPtr& refined = refinedByLevel_[levels];
    if (!refined) refined = subdivideScalp(refinedFrom_, levels);
    return refined;
}

void GroomDocument::loadGraph(const std::string& text) {
    scope_.clear();  // another graph: shown whole
    try {
        // The core writes what it evaluates, with the editors' layout (each node's "ui", the
        // graph's "backdrops": graph_io.h), so positions travel with the groom between hosts.
        graph_ = json::parse(saveGraphJson(loadGraphJson(text)));
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("graph: ") + e.what());
    }
}

std::vector<GroomDocument::ConnectionInfo> GroomDocument::connections() const {
    std::vector<ConnectionInfo> out;
    if (!viewGraph().contains("connections")) return out;
    for (const json& c : viewGraph()["connections"]) {
        out.push_back({c.value("from", std::string()), c.value("output", std::string()), c.value("to", std::string()),
                       c.value("input", std::string())});
    }
    return out;
}

bool GroomDocument::nodePosition(const std::string& node, float* x, float* y) const {
    const json* n = nodeJson(node);
    if (!n || !n->contains("ui")) return false;
    const json& ui = (*n)["ui"];
    if (!ui.is_object() || !ui.contains("x") || !ui.contains("y") || !ui["x"].is_number() || !ui["y"].is_number()) return false;
    *x = ui["x"].get<float>();
    *y = ui["y"].get<float>();
    return true;
}

void GroomDocument::setNodePosition(const std::string& node, float x, float y) {
    json* n = nodeJson(node);
    if (!n) return;
    (*n)["ui"] = {{"x", x}, {"y", y}};
    dirty_ = true;
}

namespace {

// The graph inside the compound at `path` ("outer/inner") of `graph`, its definition made an
// object in place; null when the path holds no compound with a graph.
json* innerGraph(json& graph, const std::string& path) {
    json* g = &graph;
    std::size_t start = 0;
    for (;;) {
        const std::size_t slash = path.find('/', start);
        const std::string name = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        json* node = nullptr;
        if (g->is_object() && g->contains("nodes") && (*g)["nodes"].is_array()) {
            for (json& n : (*g)["nodes"]) {
                if (n.is_object() && n.value("name", std::string()) == name) node = &n;
            }
        }
        if (!node || node->value("type", std::string()) != "Compound" || !node->contains("params") || !(*node)["params"].is_object() ||
            !(*node)["params"].contains("definition")) {
            return nullptr;
        }
        json& definition = (*node)["params"]["definition"];
        if (definition.is_string()) {
            json parsed = json::parse(definition.get<std::string>(), nullptr, false);
            if (!parsed.is_object()) return nullptr;
            definition = std::move(parsed);
        }
        if (!definition.is_object() || !definition.contains("graph") || !definition["graph"].is_object()) return nullptr;
        g = &definition["graph"];
        if (slash == std::string::npos) return g;
        start = slash + 1;
    }
}

}  // namespace

json& GroomDocument::view() {
    if (scope_.empty()) return graph_;
    if (json* g = innerGraph(graph_, scope_)) return *g;
    scope_.clear();  // the compound is gone (an undo, another graph): the whole graph again
    return graph_;
}

const json& GroomDocument::viewGraph() const { return const_cast<GroomDocument*>(this)->view(); }

std::string GroomDocument::setScope(const std::string& path) {
    if (path.empty()) {
        scope_.clear();
        return {};
    }
    try {
        compoundGraphJson(graph_.dump(), path);  // (why not, in the core's words)
    } catch (const std::exception& e) {
        return e.what();
    }
    scope_ = path;
    view();
    return {};
}

std::string GroomDocument::enterCompound(const std::string& node) {
    const json* n = nodeJson(node);
    if (!n) return "no node '" + node + "'";
    if (n->value("type", std::string()) != "Compound") return node + " is not a Compound";
    return setScope(scope_.empty() ? node : scope_ + "/" + node);
}

void GroomDocument::leaveCompound() {
    const std::size_t slash = scope_.rfind('/');
    scope_ = slash == std::string::npos ? std::string() : scope_.substr(0, slash);
}

void GroomDocument::beginLayout() { layoutBefore_ = graph_; }

bool GroomDocument::endLayout(const std::string& label) {
    if (!layoutBefore_) return false;
    json before = std::move(*layoutBefore_);
    layoutBefore_.reset();
    if (before == graph_) return false;
    Edit entry;
    entry.label = label;
    entry.whole = true;
    entry.layout = true;
    entry.graphBefore = std::move(before);
    entry.graphAfter = graph_;
    record(std::move(entry));
    dirty_ = true;
    return true;
}

std::string GroomDocument::editLayout(const std::string& label, const std::function<void(json&)>& edit) {
    const json before = graph_;
    try {
        edit(view());
    } catch (const std::exception& e) {
        graph_ = before;
        return e.what();
    }
    if (graph_ == before) return {};
    Edit entry;
    entry.label = label;
    entry.whole = true;
    entry.layout = true;
    entry.graphBefore = before;
    entry.graphAfter = graph_;
    record(std::move(entry));
    dirty_ = true;
    return {};
}

std::string GroomDocument::editGraph(const std::string& label, const std::function<void(json&)>& edit,
                                     const std::vector<std::pair<std::string, std::string>>& moved,
                                     const std::map<std::string, std::string>& copied) {
    commitPreview();
    const json before = graph_;
    try {
        if (scope_.empty()) {
            edit(graph_);
            prunePins(graph_);  // the pins of links gone, or fed from elsewhere now, go with them
            prunePortals(graph_);
        } else {
            // Inside a compound: its graph edited on its own, then written back (its inputs follow
            // its Input nodes; the core's checks).
            json inner = json::parse(compoundGraphJson(graph_.dump(), scope_));
            edit(inner);
            prunePins(inner);
            prunePortals(inner);
            graph_ = json::parse(withCompoundGraph(graph_.dump(), scope_, inner.dump()));
        }
    } catch (const std::exception& e) {
        graph_ = before;
        return e.what();
    }
    const std::string error = applyGraph();
    if (!error.empty()) {
        graph_ = before;
        applyGraph();
        return error;
    }
    Edit entry;
    entry.label = label;
    entry.whole = true;
    entry.graphBefore = before;
    entry.graphAfter = graph_;
    // The Sculpt nodes' edits, the brushes' target and Show Tubes follow renames, groups, ungroups,
    // copies and removals, in the same step (the editor's rules, every host's: graph_edits.h).
    GraphFollowers was;
    was.sculpts = storedText(StrokeField::Sculpts);
    was.sculptTarget = session().sculptTarget();
    was.braidTubes = braidTubes_;
    const GraphFollowers now = followGraphEdit(graph_.dump(), was, moved, copied);
    if (now.sculpts != was.sculpts) {
        StrokeEdit stroke;
        stroke.mode = label;
        stroke.set(StrokeField::Sculpts, now.sculpts);
        stroke.text(StrokeField::Sculpts).before = was.sculpts;
        stroke.text(StrokeField::Sculpts).hasBefore = true;
        stroke.apply(session(), true);
        entry.stroke = std::make_shared<const StrokeEdit>(std::move(stroke));
    }
    if (now.sculptTarget != was.sculptTarget) session().setSculptTarget(now.sculptTarget);
    if (now.braidTubes != was.braidTubes) {
        entry.braidTubes = std::make_pair(was.braidTubes, now.braidTubes);
        braidTubes_ = now.braidTubes;
    }
    record(std::move(entry));
    dirty_ = true;
    return {};
}

std::vector<std::string> GroomDocument::sculptNodes() const {
    std::vector<std::string> names;
    if (!graph_.contains("nodes")) return names;
    for (const json& n : graph_["nodes"]) {
        const std::string type = n.value("type", std::string());
        if (type == op::kSculptGuides || type == op::kSculptStrands) names.push_back(n.value("name", std::string()));  // (what brushes can shape)
    }
    return names;
}

void GroomDocument::setSculptTarget(const std::string& node) { session().setSculptTarget(node); }

const std::string& GroomDocument::sculptTarget() const { return session().sculptTarget(); }

std::string GroomDocument::clearSculptEdits(const std::string& node) {
    return editStoredText("clear sculpt edits", StrokeField::Sculpts,
                          [&](std::string& text) { text = clearSculptNode(text, node); });
}

std::size_t GroomDocument::sculptedGuides(const std::string& node) const {
    try {
        const SculptSet set = SculptSet::fromJson(storedText(StrokeField::Sculpts));
        const SculptEdits* edits = set.node(node);
        return edits ? edits->guides.size() + edits->strands.size() : 0;  // (a SculptStrands node's: its strands)
    } catch (const std::exception&) {
        return 0;
    }
}

std::string GroomDocument::paintParam(const std::string& node, const std::string& name, std::string* mapName, const std::string& kind,
                                      bool* made, bool mapNode) {
    ParamPaintRequest paint;
    paint.kind = kind;
    paint.mapNode = mapNode;
    return paintParam(node, name, paint, mapName, made);
}

std::string GroomDocument::paintParam(const std::string& node, const std::string& name, const ParamPaintRequest& paint,
                                      std::string* mapName, bool* made, std::string* channel) {
    if (made) *made = false;
    if (channel) channel->clear();
    // Every host's Paint on a setting (the editor's paintParam, map_edits.h): the map the param
    // reads, else its own (one there already linked again), made white and linked; the map, its
    // files and the wiring one undo step.
    MapFiles files;
    files.mapsFolder = mapsDirectory();
    files.groomFolder = path_.empty() ? std::string() : std::filesystem::u8path(path_).parent_path().u8string();
    files.resolve = [this](const std::string& stored) { return resolveMapPath(stored); };
    const MeshPtr cage = session().cageScalp();
    ParamPaint painted;
    try {
        painted = groomlab::paintParam(graph_.dump(), session().scalpMaps(), session().storedHierarchy().get(),
                                       cage && cage->pointCount() > 0 ? cage.get() : nullptr, node, name, paint, files);
    } catch (const std::exception& e) {
        return e.what();
    }
    if (mapName) *mapName = painted.map;
    if (channel) *channel = painted.channel;
    if (painted.graph.empty()) return {};  // it reads the map already
    const std::string label = "map " + node + "." + name;
    if (!painted.made) return editGraph(label, [&](json& g) { g = json::parse(painted.graph); });
    const std::size_t undoBefore = history_.undoIndex();
    if (painted.created.guideLayer) {
        const std::string error = editGuides(label, [&](GuideHierarchy& h) { applyCreatedLayer(h, painted.map, painted.created); });
        if (!error.empty()) return error;
    } else {
        commitMaps(label, painted.created.maps);
    }
    attachSide(undoBefore, label, std::move(painted.created.files));
    // The wiring in the same step: undo takes the map and its link back together.
    const json before = graph_;
    graph_ = json::parse(painted.graph);
    const std::string error = applyGraph();
    if (!error.empty()) {  // the map goes with the refused wiring
        graph_ = before;
        applyGraph();
        undo();
        history_.dropRedo();
        return error;
    }
    Edit& step = history_.last();
    step.whole = true;
    step.graphBefore = before;
    step.graphAfter = graph_;
    step.label = label;
    if (made) *made = true;
    return {};
}

std::string GroomDocument::addNode(const std::string& type, float x, float y, std::string* made, const std::string& name) {
    AddOptions options;
    options.name = name;
    return addNode(type, x, y, made, options);
}

namespace {

// A node into a link, every host's (graph_inserts.h insertOnLink): Maya's GraphModel.insert_on_link
// and the Blender helper's edit_graph op make the same edit.
void insertOnLinkIn(GraphEdit& edit, const GroomDocument::NodeLink& link, const std::string& node) {
    insertOnLink(edit, link.from, link.to, link.input, node, link.output);
}

}  // namespace

std::string GroomDocument::addNode(const std::string& type, float x, float y, std::string* made, const AddOptions& options,
                                   std::string* wired, std::string* note) {
    if (wired) wired->clear();
    if (note) note->clear();
    if (!spec(type)) return "no operator '" + type + "'";
    // Named, seeded and placed as every host's editor does it (graph_edit.h): the type's name
    // with its first letter lowered, numbered past the ones there (Maya's: noise, noise1, ...); a
    // library node's after its label.
    std::string chosen = options.name;
    try {
        const std::string base = libraryNodeId(type).empty() ? type : libraryNodeName(spec(type)->value("label", type));
        if (chosen.empty()) chosen = GraphEdit(viewGraph().dump()).uniqueName(base);
        else if (nodeJson(chosen)) chosen = GraphEdit(graph_.dump()).uniqueName(chosen);
    } catch (const std::exception& e) {
        return e.what();
    }
    if (made) *made = chosen;
    // Its defaults that measure something fitted to the scalp, as a preset's are.
    const MeshPtr& scalp = file().data.scalp;
    // (At the size the params are at: the groom's 1x when it is scaled with its scalp.)
    const std::optional<double> size = paramScalpSize(scalp.get(), session().groomScale());
    std::string after, refused;
    const std::string error = editGraph("add " + chosen, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.addNode(type, chosen, options.params.is_object() ? options.params.dump() : std::string(), x, y, size);
        if (options.onLink) {
            // Tab over a wire: into it, else added unlinked (said).
            try {
                GraphEdit trial = edit;
                insertOnLinkIn(trial, *options.onLink, chosen);
                edit = std::move(trial);
                after = options.onLink->from;
            } catch (const GraphError& e) {
                refused = std::string("Not inserted: ") + e.what();
            }
        } else if (!options.after.empty() && edit.hasNode(options.after)) {
            // After the selected node, every host's rule (graph_edits.h wireAfterNode): into its
            // first link the new node fits in, else fed by it on its first input that takes it.
            if (wireAfterNode(edit, options.after, chosen)) after = options.after;
        }
        g = json::parse(edit.toJson());
    });
    if (error.empty()) {
        if (wired) *wired = after;
        if (note) *note = refused;
    }
    return error;
}

std::string GroomDocument::insertOnLink(const std::string& node, const NodeLink& link) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    return editGraph("insert " + node, [&](json& g) {
        GraphEdit edit(g.dump());
        insertOnLinkIn(edit, link, node);
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::insertNodesOnLink(const std::vector<std::string>& nodes, const NodeLink& link) {
    if (nodes.size() == 1) return insertOnLink(nodes.front(), link);
    return editGraph("insert " + std::to_string(nodes.size()) + " nodes", [&](json& g) {
        GraphEdit edit(g.dump());
        groomlab::insertNodesOnLink(edit, link.from, link.to, link.input, nodes, link.output);
        g = json::parse(edit.toJson());
    });
}

// ---- Dots (graph_portals.h: a portal's dots, free ones from the add-node search) -------------------

std::string GroomDocument::addDot(double x, double y, std::string* made, const std::string& from, const std::string& output) {
    std::string name;
    const std::string error = editGraph("add dot", [&](json& g) {
        name = groomlab::addDot(g, x, y);
        if (!from.empty() && !setPortalSource(g, name, from, output)) {
            // The output has a portal already: the dot is an exit of it.
            const std::string portal = portalOf(g, from, output);
            if (joinPortal(g, name, portal) < 0) throw std::invalid_argument(from + "'s output has a dot already");
            name = portal;
        }
    });
    if (error.empty() && made) *made = name;
    return error;
}

std::string GroomDocument::feedDot(const std::string& portal, const std::string& from, const std::string& output) {
    return editGraph("feed " + portal + " from " + from, [&](json& g) {
        // Its links (out of the entry and the exits) read the new source; then the dot names it.
        GraphEdit edit(g.dump());
        for (const auto& [to, input] : portalLinks(g, portal)) edit.connectByHand(from, to, input, output);
        json links = json::parse(edit.toJson());
        const json portals = g.value("portals", json::array());
        g = std::move(links);
        g["portals"] = portals;
        if (!setPortalSource(g, portal, from, output)) throw std::invalid_argument(from + "'s output has a dot already");
    });
}

std::string GroomDocument::setDotInput(const std::string& portal, int exit, const std::string& into) {
    return editGraph(into.empty() ? "dot input cleared" : "dot input " + into, [&](json& g) {
        std::string dot = portal;
        if (exit >= 0) {
            dot = leavePortal(g, portal, exit);  // a free dot where the exit stood (its links drawn as wires)
            if (dot.empty()) throw std::invalid_argument("no such dot");
        }
        if (into.empty()) return;
        // Into another portal: its links read that portal's source first.
        std::string from, output;
        for (const json& p : g.value("portals", json::array())) {
            if (p.value("name", std::string()) == into) {
                from = p.value("from", std::string());
                output = p.value("output", std::string());
            }
        }
        if (from.empty()) throw std::invalid_argument(into + " has nothing coming into it yet");
        GraphEdit edit(g.dump());
        const auto links = portalLinks(g, dot);
        for (const auto& [to, input] : links) edit.connectByHand(from, to, input, output);
        const json portals = g.value("portals", json::array());
        g = json::parse(edit.toJson());
        g["portals"] = portals;
        if (joinPortal(g, dot, into) < 0) throw std::invalid_argument("cannot take " + into + "'s signal");
    });
}

std::string GroomDocument::detachNodes(const std::vector<std::string>& nodes, int* detached) {
    if (detached) *detached = 0;
    int count = 0;
    for (const std::string& node : nodes) {
        if (!nodeJson(node)) return "no node '" + node + "'";
    }
    const std::string error = editGraph(nodes.size() == 1 ? "detach " + nodes.front() : "detach nodes", [&](json& g) {
        GraphEdit edit(g.dump());
        for (const std::string& node : nodes) {
            if (edit.detach(node).changed) ++count;
        }
        g = json::parse(edit.toJson());
    });
    if (error.empty() && detached) *detached = count;
    return error;
}

std::vector<std::string> GroomDocument::shownInnerParams(const std::string& compound) const {
    std::vector<std::string> out;
    const json* n = nodeJson(compound);
    if (!n || n->value("type", std::string()) != "Compound") return out;
    const json params = n->value("params", json::object());
    const json definition = params.is_object() ? params.value("definition", json::object()) : json::object();
    const json expose = definition.is_object() ? definition.value("expose", json::object()) : json::object();
    if (!expose.is_object()) return out;
    for (const auto& [name, target] : expose.items()) {
        if (target.is_string()) out.push_back(target.get<std::string>());
    }
    return out;
}

std::string GroomDocument::showInnerParam(const std::string& compound, const std::string& target, bool shown) {
    const json* n = nodeJson(compound);
    if (!n) return "no node '" + compound + "'";
    if (n->value("type", std::string()) != "Compound") return compound + " is not a Compound";
    const auto dot = target.find('.');
    if (dot == std::string::npos) return "an inner param is \"node.param\" inside the compound";
    const std::vector<std::string> now = shownInnerParams(compound);
    if ((std::find(now.begin(), now.end(), target) != now.end()) == shown) return {};
    // The core's (graph_controls.h compoundExpose, compoundUnexpose), as Maya and Blender show and
    // hide an inner param: hidden, its value goes back inside.
    return editGraph((shown ? "show " : "hide ") + target + " on " + compound, [&](json& g) {
        GraphEdit edit(g.dump());
        if (shown) compoundExpose(edit, compound, {}, target);  // (named after the param, or node + Param when taken)
        else compoundUnexpose(edit, compound, target);
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::promoteParam(const std::string& node, const std::string& param, bool promoted) {
    if (scope_.empty()) return "Promote to Compound works inside a compound";
    if (paramPromoted(node, param) == promoted) return {};
    const std::string path = scope_;
    const std::size_t slash = path.rfind('/');
    const std::string compound = slash == std::string::npos ? path : path.substr(slash + 1);
    // The whole graph edited (the compound is in the graph holding it), the compound kept open.
    scope_.clear();
    const std::string error = editGraph((promoted ? "promote " : "unpromote ") + node + "." + param + " on " + compound, [&](json& g) {
        g = json::parse(groomlab::promoteParam(g.dump(), path, node, param, promoted));
    });
    scope_ = path;
    return error;
}

bool GroomDocument::paramPromoted(const std::string& node, const std::string& param) const {
    return !scope_.empty() && groomlab::paramPromoted(graph_.dump(), scope_, node, param);
}

bool GroomDocument::paramPromotable(const std::string& node, const std::string& param) const {
    return !scope_.empty() && groomlab::paramPromotable(graph_.dump(), scope_, node, param);
}

std::string GroomDocument::addControl(const std::string& node, const std::string& param, std::string* made) {
    const json* n = nodeJson(node);
    if (!n) return "no node '" + node + "'";
    if (!spec("Control")) return "this build has no Control node";
    std::string name;
    const std::string error = editGraph("drive " + node + "." + param + " with a slider", [&](json& g) {
        // Every host's (graph_controls.h): a control named after the param (numbered until free),
        // its slider 0 to 1 widened to take the param's value in, left of and below the node.
        GraphEdit edit(g.dump());
        name = groomlab::addControl(edit, node, param);
        g = json::parse(edit.toJson());
    });
    if (error.empty() && made) *made = name;
    return error;
}

std::vector<GroomDocument::ControlSlider> GroomDocument::controlSliders() const {
    // Every slider the graph reads, compounds' too (the core's controlsJson, as Maya's ctl_
    // attributes and Blender's controls list them): Control nodes and Expression variables; keyed
    // params have their keys instead.
    std::vector<ControlSlider> out;
    const std::map<std::string, float>& values = session().data().controls;
    const json controls = json::parse(controlsJson(graph_.dump()), nullptr, false);
    if (!controls.is_object()) return out;
    for (const auto& [name, c] : controls.items()) {
        const std::string kind = c.value("kind", std::string());
        if (kind != "control" && kind != "variable") continue;
        const auto number = [&](const char* key, double fallback) {
            const auto it = c.find(key);
            return it != c.end() && it->is_number() ? it->get<double>() : fallback;
        };
        ControlSlider slider;
        slider.node = c.value("node", std::string());
        slider.name = name;
        slider.min = number("min", 0.0);
        slider.max = number("max", 1.0);
        if (!(slider.max > slider.min)) slider.max = slider.min + 1.0;
        const auto set = values.find(name);
        slider.value = set != values.end() ? static_cast<double>(set->second) : number("default", 0.0);
        out.push_back(slider);
    }
    return out;
}

void GroomDocument::setFrame(double frame) {
    time_ = frameToSeconds(frame, framesPerSecond());
    applyControlKeys();
}

void GroomDocument::applyControlKeys() {
    if (controlKeys_.empty()) return;
    std::map<std::string, float> controls = session().data().controls;
    bool changed = false;
    const double at = frame();
    for (const auto& [name, keys] : controlKeys_) {
        if (keys.empty()) continue;
        const auto value = static_cast<float>(controlKeyValue(keys, at));
        auto it = controls.find(name);
        if (it == controls.end() || it->second != value) {
            controls[name] = value;
            changed = true;
        }
    }
    if (changed) session().setControls(std::move(controls));
}

std::vector<std::string> GroomDocument::paramControlNames(const std::string& node, const std::string& param) const {
    std::vector<std::string> names;
    const json* n = nodeJson(node);
    if (!n) return names;
    // Keyed in place (graph_controls.h linkControl): its own control, or a vector's three.
    if (n->contains("paramControls") && (*n)["paramControls"].is_object() && (*n)["paramControls"].contains(param)) {
        const json& control = (*n)["paramControls"][param];
        if (control.is_string()) names.push_back(control.get<std::string>());
        for (const json& c : control.is_array() ? control : json::array()) {
            if (c.is_string()) names.push_back(c.get<std::string>());
        }
        return names;
    }
    // A Control node wired into it (Drive with a Slider).
    const json& connections = graph_.contains("connections") ? graph_["connections"] : json::array();
    for (const json& c : connections) {
        if (c.value("to", std::string()) != node || c.value("input", std::string()) != param) continue;
        const json* from = nodeJson(c.value("from", std::string()));
        if (from && from->value("type", std::string()) == "Control") {
            names.push_back(from->value("params", json::object()).value("name", std::string("control")));
        }
    }
    return names;
}

std::string GroomDocument::controlOf(const std::string& node, const std::string& param) const {
    const std::vector<std::string> names = paramControlNames(node, param);
    return names.empty() ? std::string() : names.front();
}

bool GroomDocument::paramKeyed(const std::string& node, const std::string& param) const {
    for (const std::string& name : paramControlNames(node, param)) {
        const auto it = controlKeys_.find(name);
        if (it != controlKeys_.end() && !it->second.empty()) return true;
    }
    return false;
}

bool GroomDocument::paramKeyedHere(const std::string& node, const std::string& param) const {
    for (const std::string& name : paramControlNames(node, param)) {
        const auto it = controlKeys_.find(name);
        if (it != controlKeys_.end() && hasControlKey(it->second, frame())) return true;
    }
    return false;
}

double GroomDocument::controlValue(const std::string& name) const {
    const std::map<std::string, float>& values = session().data().controls;
    const auto set = values.find(name);
    if (set != values.end()) return set->second;
    const json controls = json::parse(controlsJson(graph_.dump()), nullptr, false);
    if (controls.is_object() && controls.contains(name) && controls[name].is_object()) {
        const json d = controls[name].value("default", json());
        if (d.is_number()) return d.get<double>();
    }
    return 0.0;
}

std::string GroomDocument::setParamKey(const std::string& node, const std::string& param) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    std::vector<std::string> names = paramControlNames(node, param);
    if (names.empty()) {
        // Keyed in place, as Maya keys its ctl_ attribute and Blender its property: a control of its
        // own (never a name the file keeps keys for already).
        std::vector<std::string> taken;
        for (const auto& [name, keys] : controlKeys_) taken.push_back(name);
        const std::string error = editGraph("key " + node + "." + param, [&](json& g) {
            GraphEdit edit(g.dump());
            linkControl(edit, node, param, {}, taken);
            g = json::parse(edit.toJson());
        });
        if (!error.empty()) return error;
        names = paramControlNames(node, param);
        if (names.empty()) return "the param could not be keyed";
    }
    // Each control keyed at its value now (a new one: the param's own value).
    std::map<std::string, float> controls = session().data().controls;
    bool changed = false;
    for (const std::string& name : names) {
        const double value = controlValue(name);
        setControlKey(controlKeys_[name], frame(), value);
        if (!controls.count(name)) {
            controls[name] = static_cast<float>(value);
            changed = true;
        }
    }
    if (changed) session().setControls(std::move(controls));
    dirty_ = true;
    return {};
}

std::string GroomDocument::deleteParamKey(const std::string& node, const std::string& param) {
    bool removed = false;
    for (const std::string& name : paramControlNames(node, param)) {
        auto it = controlKeys_.find(name);
        if (it == controlKeys_.end() || !removeControlKey(it->second, frame())) continue;
        removed = true;
        if (it->second.empty()) controlKeys_.erase(it);
    }
    if (!removed) return "no key here";
    dirty_ = true;
    applyControlKeys();
    // The last key gone: a param keyed in place is plain again, at its value now (Maya's).
    if (!paramKeyed(node, param)) unlinkParam(node, param);
    return {};
}

std::string GroomDocument::removeParamAnimation(const std::string& node, const std::string& param) {
    bool erased = false;
    for (const std::string& name : paramControlNames(node, param)) erased = controlKeys_.erase(name) > 0 || erased;
    const bool unlinked = unlinkParam(node, param);
    if (!erased && !unlinked) return "the param has no keys";
    dirty_ = true;  // (a Control node's value stays the control's)
    return {};
}

bool GroomDocument::unlinkParam(const std::string& node, const std::string& param) {
    const json* n = nodeJson(node);
    if (!n || !n->contains("paramControls") || !(*n)["paramControls"].is_object() || !(*n)["paramControls"].contains(param)) return false;
    const std::map<std::string, float> values = session().data().controls;
    const std::string error = editGraph("remove animation " + node + "." + param, [&](json& g) {
        GraphEdit edit(g.dump());
        unlinkControl(edit, node, param, values);  // the param at its control's value now
        g = json::parse(edit.toJson());
    });
    return error.empty();
}

bool GroomDocument::setControlValue(const std::string& name, double value) {
    const json known = json::parse(controlsJson(graph_.dump()), nullptr, false);
    if (!known.is_object() || !known.contains(name)) return false;
    std::map<std::string, float> controls = session().data().controls;
    if (controls.count(name) && controls[name] == static_cast<float>(value)) return true;
    controls[name] = static_cast<float>(value);
    session().setControls(std::move(controls));
    dirty_ = true;
    return true;
}

std::string GroomDocument::bakeNodeToGuides(const std::string& node, const std::string& group, float density, std::size_t* count) {
    if (count) *count = 0;
    if (!nodeJson(node)) return "no node '" + node + "'";
    if (group.empty()) return "bake into a group: it needs a name";
    if (!(density > 0.0f && density <= 1.0f)) return "the density is above 0, at most 1";
    if (!session().scalp()) return "the groom has no scalp";
    // The node as it is now (the last evaluation's inputs), one guide per strand.
    std::optional<GuideSet> baked;
    try {
        baked = guidesOfValue(session().evaluateNode(node, density, time_));  // every host's (graph.h)
    } catch (const std::exception& e) {
        return e.what();
    }
    if (!baked) return node + " gives no guides or strands (nothing to bake)";
    if (baked->empty()) return node + " made no guides";
    std::size_t added = 0;
    const std::string error = editGuides("bake " + node, [&](GuideHierarchy& h) { added = h.addBakedGuides(group, *baked).size(); });
    if (error.empty() && count) *count = added;
    return error;
}

std::string GroomDocument::removeNode(const std::string& node) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    if (viewGraph().value("output", std::string()) == node) return "the output node stays";
    return editGraph("remove " + node, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.removeNodeKeepingFlow(node);  // its links go; what fed it feeds what it fed (issue #80)
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::removeNodes(const std::vector<std::string>& nodes) {
    std::vector<std::string> gone;
    for (const std::string& n : nodes) {
        if (nodeJson(n) && viewGraph().value("output", std::string()) != n && std::find(gone.begin(), gone.end(), n) == gone.end()) gone.push_back(n);
    }
    if (gone.empty()) return nodes.size() == 1 ? removeNode(nodes.front()) : std::string("the output node stays");
    if (gone.size() == 1) return removeNode(gone.front());
    return editGraph("remove " + std::to_string(gone.size()) + " nodes", [&](json& g) {
        GraphEdit edit(g.dump());
        for (const std::string& n : gone) edit.removeNodeKeepingFlow(n);  // the flow passes through (issue #80)
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::copyNodes(const std::vector<std::string>& nodes) const {
    // The core's (graph_edit.h copyNodes, Maya's copy_nodes too): in the graph's order, never the Output node.
    try {
        return GraphEdit(viewGraph().dump()).copyNodes(nodes);
    } catch (const std::exception&) {
        return {};
    }
}

std::string GroomDocument::pasteNodes(const std::string& text, float dx, float dy, std::vector<std::string>* made) {
    // The core's (graph_edit.h pasteNodes, Maya's paste_nodes too): new names, the links among them.
    const json data = json::parse(text, nullptr, false);
    const std::size_t count = data.is_object() && data.value("nodes", json()).is_array() ? data["nodes"].size() : 0;
    std::map<std::string, std::string> copiedSculpts;
    std::vector<std::string> names;
    const std::string error = editGraph("paste " + std::to_string(count) + " nodes", [&](json& g) {
        GraphEdit edit(g.dump());
        for (const auto& [name, from] : edit.pasteNodes(text, dx, dy)) {
            names.push_back(name);
            const std::string type = edit.nodeType(name);
            if ((type == op::kSculptGuides || type == op::kSculptStrands || type == "Compound") && nodeJson(from)) copiedSculpts[name] = from;
        }
        g = json::parse(edit.toJson());
    }, {}, copiedSculpts);
    if (error.empty() && made) *made = names;
    return error;
}

std::string GroomDocument::connectNodes(const std::string& from, const std::string& output, const std::string& to,
                                        const std::string& input) {
    // The core's checks (graph_edit.h, Maya's Graph Editor's too): the nodes and ports there,
    // types that fit, no cycle; what fed the input before is replaced. Drawn by the user: the node
    // set to use the input where a dropdown says (a Clump's clumpBy), in the same undo step.
    return editGraph("connect " + from + " to " + to, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.connectByHand(from, to, input, output);
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::disconnectInput(const std::string& to, const std::string& input) {
    return editGraph("disconnect " + to + "." + input, [&](json& g) {
        GraphEdit edit(g.dump());
        if (!edit.disconnectByHand(to, input)) throw std::invalid_argument("nothing feeds " + to + "." + input);
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::renameNode(const std::string& node, const std::string& newName) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    if (newName == node) return {};
    std::vector<std::pair<std::string, std::string>> moved;
    return editGraph("rename " + node, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.renameNode(node, newName);
        g = json::parse(edit.toJson());
        renamePinNode(g, node, newName);
        renamePortalNode(g, node, newName);
        moved = edit.movedNodes();  // a compound's inner nodes' edits go with it
    }, moved);
}

std::string GroomDocument::duplicateNode(const std::string& node, std::string* made) {
    const json* n = nodeJson(node);
    if (!n) return "no node '" + node + "'";
    if (n->value("type", std::string()) == "Output") return "the output node is one of a kind";
    std::vector<std::string> names;
    const std::string error = duplicateNodes({node}, 40.0f, 60.0f, &names);
    if (error.empty() && made && !names.empty()) *made = names.front();
    return error;
}

std::string GroomDocument::duplicateNodes(const std::vector<std::string>& nodes, float dx, float dy, std::vector<std::string>* made) {
    // The core's (graph_edit.h duplicateNodes, Maya's Ctrl+D too): copies beside them, reading what
    // they read, the links among them made again; a Sculpt node's copy takes its edits.
    std::vector<std::string> names;
    std::map<std::string, std::string> copied;
    std::string label = nodes.size() == 1 ? "duplicate " + nodes.front() : "duplicate " + std::to_string(nodes.size()) + " nodes";
    const std::string error = editGraph(label, [&](json& g) {
        GraphEdit edit(g.dump());
        for (const auto& [copy, source] : edit.duplicateNodes(nodes, dx, dy)) {
            names.push_back(copy);
            const std::string type = edit.nodeType(copy);
            if (type == op::kSculptGuides || type == op::kSculptStrands || type == "Compound") copied[copy] = source;
        }
        g = json::parse(edit.toJson());
    }, {}, copied);
    if (error.empty() && made) *made = names;
    return error;
}

std::string GroomDocument::moveOutputLinks(const std::string& from, const std::string& output, const std::string& to,
                                           const std::string& toOutput, int* moved) {
    int count = 0;
    const std::string error = editGraph("move " + from + "'s links to " + to, [&](json& g) {
        GraphEdit edit(g.dump());
        count = static_cast<int>(edit.moveOutputLinks(from, output, to, toOutput).size());
        if (count == 0) throw std::invalid_argument("none of " + from + "'s links can take " + to + "'s output");
        g = json::parse(edit.toJson());
    });
    if (moved) *moved = error.empty() ? count : 0;
    return error;
}

std::string GroomDocument::setPassThrough(const std::string& node, const std::string& input, bool on) {
    return editGraph((on ? "pass through " : "no pass-through ") + node + "." + input, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.setPassThrough(node, input, on);
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::setPassThroughName(const std::string& node, const std::string& input, const std::string& label) {
    return editLayout("rename output " + node + "." + GraphEdit::passThroughOutput(input), [&](json& g) {
        GraphEdit edit(g.dump());
        edit.setPassThroughName(node, input, label);
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::movePassThrough(const std::string& node, const std::string& input, int by) {
    return editLayout(std::string(by < 0 ? "move output up " : "move output down ") + node + "." + GraphEdit::passThroughOutput(input),
                      [&](json& g) {
                          GraphEdit edit(g.dump());
                          if (edit.movePassThrough(node, input, by)) g = json::parse(edit.toJson());
                      });
}

// ---- Portals (graph_portals.h) -------------------------------------------------------------------

std::string GroomDocument::teleportLink(const std::string& to, const std::string& input, double exitX, double exitY, double entryX,
                                        double entryY) {
    return editGraph("teleport " + to + "." + input, [&](json& g) {
        if (!groomlab::teleportLink(g, to, input, exitX, exitY, entryX, entryY)) throw std::invalid_argument("nothing feeds " + to + "." + input);
    });
}

std::string GroomDocument::addPortalExit(const std::string& portal, double x, double y) {
    return editGraph("portal exit " + portal, [&](json& g) {
        if (groomlab::addPortalExit(g, portal, x, y) < 0) throw std::invalid_argument("no portal '" + portal + "'");
    });
}

std::string GroomDocument::linkFromPortal(const std::string& portal, int exit, const std::string& to, const std::string& input) {
    return editGraph("connect " + portal + " to " + to, [&](json& g) {
        std::string from, output;
        for (const json& p : g.value("portals", json::array())) {
            if (p.value("name", std::string()) == portal) {
                from = p.value("from", std::string());
                output = p.value("output", std::string());
            }
        }
        if (from.empty()) throw std::invalid_argument("no portal '" + portal + "'");
        GraphEdit edit(g.dump());
        edit.connectByHand(from, to, input, output);
        g = json::parse(edit.toJson());
        prunePortals(g);
        addPortalLink(g, portal, exit, to, input);
    });
}

std::string GroomDocument::removePortal(const std::string& portal) {
    return editGraph("remove portal " + portal, [&](json& g) {
        if (!groomlab::removePortal(g, portal)) throw std::invalid_argument("no portal '" + portal + "'");
    });
}

std::string GroomDocument::removePortalExit(const std::string& portal, int exit) {
    return editGraph("remove portal exit", [&](json& g) {
        if (!groomlab::removePortalExit(g, portal, exit)) throw std::invalid_argument("no such portal exit");
    });
}

std::string GroomDocument::renamePortal(const std::string& portal, const std::string& name) {
    return editGraph("rename portal " + portal, [&](json& g) {
        if (groomlab::renamePortal(g, portal, name).empty()) throw std::invalid_argument("no portal '" + portal + "'");
    });
}

void GroomDocument::movePortal(const std::string& portal, double x, double y) {
    if (groomlab::movePortal(view(), portal, x, y)) dirty_ = true;
}

void GroomDocument::movePortalExit(const std::string& portal, int exit, double x, double y) {
    if (groomlab::movePortalExit(view(), portal, exit, x, y)) dirty_ = true;
}

std::string GroomDocument::setOutputNode(const std::string& node) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    if (viewGraph().value("output", std::string()) == node) return {};
    return editGraph("output " + node, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.setOutputNode(node);
        g = json::parse(edit.toJson());
    });
}

std::pair<int, int> GroomDocument::nodeVersion(const std::string& node) const {
    const json* n = nodeJson(node);
    if (!n) return {0, 0};
    const json* s = spec(n->value("type", std::string()));
    const int newest = s ? s->value("version", 1) : 1;
    const auto it = n->find("version");
    return {it != n->end() && it->is_number_integer() ? it->get<int>() : newest, newest};
}

std::string GroomDocument::upgradeNode(const std::string& node) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    const auto [saved, newest] = nodeVersion(node);
    if (saved >= newest) return node + " has its operator's newest behaviour";
    return editGraph("upgrade " + node, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.upgradeNode(node);
        g = json::parse(edit.toJson());
    });
}

std::vector<std::string> GroomDocument::outdatedNodes() const {
    try {
        return GraphEdit(viewGraph().dump()).outdatedNodes();
    } catch (const std::exception&) {
        return {};
    }
}

std::string GroomDocument::upgradeNodes(std::vector<std::string>* upgraded) {
    if (outdatedNodes().empty()) return {};
    std::vector<std::string> raised;
    const std::string error = editGraph("upgrade nodes", [&](json& g) {
        GraphEdit edit(g.dump());
        raised = edit.upgradeNodes();
        g = json::parse(edit.toJson());
    });
    if (error.empty() && upgraded) *upgraded = raised;
    return error;
}

std::string GroomDocument::addLayer(const std::string& node, int above, int* made) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    return editGraph("add a layer to " + node, [&](json& g) {
        GraphEdit edit(g.dump());
        const int layer = edit.addLayer(node, above);
        if (made) *made = layer;
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::removeLayer(const std::string& node, int layer) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    return editGraph("remove layer " + std::to_string(layer) + " of " + node, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.removeLayer(node, layer);
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::moveLayer(const std::string& node, int layer, int to) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    return editGraph("move layer " + std::to_string(layer) + " of " + node, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.moveLayer(node, layer, to);
        g = json::parse(edit.toJson());
    });
}

void GroomDocument::refreshLibrary() {
    static const bool shipped = [] {
        setShippedNodeDir(shippedNodeFolder());
        return true;
    }();
    (void)shipped;
    for (auto it = specs_.begin(); it != specs_.end();) {
        if (it.key().rfind("node:", 0) == 0) it = specs_.erase(it);
        else ++it;
    }
    try {
        const json library = json::parse(libraryNodesJson());
        for (json entry : library["nodes"]) {
            entry["params"] = json::array();
            entry["hidden"] = false;
            entry["outputs"] = json::array({entry.value("output", json{{"name", "out"}, {"type", "Strands"}})});
            const std::string type = entry.value("type", std::string());
            specs_[type] = std::move(entry);
        }
    } catch (const std::exception&) {  // a library that cannot be read never stops the menus
    }
}

json GroomDocument::libraryInfo(const std::string& node) const {
    const json* n = nodeJson(node);
    const std::string type = n ? n->value("type", std::string()) : std::string();
    if (type != "Compound" && type != "Script") return nullptr;
    const json params = n->value("params", json::object());
    const json definition = params.is_object() ? params.value("definition", json()) : json();
    if (!definition.is_object() || !definition.contains("glnode")) return nullptr;
    try {
        const json spec = json::parse(nodeSpecJson(json{{"type", type}, {"params", {{"definition", definition}}}}.dump()));
        json info = spec.value("library", json::object());
        info["label"] = spec.value("label", std::string());
        info["description"] = spec.value("description", std::string());
        return info;
    } catch (const std::exception&) {
        return nullptr;
    }
}

std::string GroomDocument::updateLibraryNode(const std::string& node, const std::string& id) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    const MeshPtr& scalp = file().data.scalp;
    const std::optional<double> size = paramScalpSize(scalp.get(), session().groomScale());
    bool changed = false;
    const std::string error = editGraph("update " + node, [&](json& g) {
        GraphEdit edit(g.dump());
        changed = edit.updateLibraryNode(node, size, id);
        g = json::parse(edit.toJson());
    });
    if (error.empty() && !changed) return node + " has the library's copy already";
    return error;
}

std::string GroomDocument::saveAsNode(const std::string& node, const json& header, std::string* path) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    const MeshPtr& scalp = file().data.scalp;
    const std::optional<double> size = paramScalpSize(scalp.get(), session().groomScale());
    std::string id;
    try {
        const std::string text = nodeFileFromCompound(graph_.dump(), node, header.dump(), size);
        const std::string saved = saveNodeFile(text);
        if (path) *path = saved;
        id = json::parse(text).value("id", std::string());
    } catch (const std::exception& e) {
        return e.what();
    }
    refreshLibrary();
    const std::string error = updateLibraryNode(node, id);
    return error.find("has the library's copy already") != std::string::npos ? std::string() : error;
}

std::string GroomDocument::importNode(const std::string& path, std::string* id) {
    try {
        const std::string saved = importNodeFile(path);
        if (id) *id = readNodeFile(saved).id;
    } catch (const std::exception& e) {
        return e.what();
    }
    refreshLibrary();
    return {};
}

std::string GroomDocument::addScriptNode(float x, float y, std::string* made) {
    json definition = json::parse(scriptNodeTemplate("My Script"));
    const std::string base = definition.value("id", std::string("my.my_script"));
    for (int i = 2; findLibraryNode(definition["id"].get<std::string>()); ++i) definition["id"] = base + std::to_string(i);
    std::string chosen;
    try {
        chosen = GraphEdit(graph_.dump()).uniqueName(libraryNodeName(definition.value("label", std::string("My Script"))));
    } catch (const std::exception& e) {
        return e.what();
    }
    if (made) *made = chosen;
    const MeshPtr& scalp = file().data.scalp;
    const std::optional<double> size = paramScalpSize(scalp.get(), session().groomScale());
    return editGraph("add " + chosen, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.addNode(op::kScript, chosen, json{{"definition", definition}}.dump(), x, y, size);
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::setScriptDefinition(const std::string& node, const json& definition) {
    const json* n = nodeJson(node);
    if (!n || n->value("type", std::string()) != "Script") return node + " is not a script node";
    std::string graph;
    try {
        graph = withScriptDefinition(graph_.dump(), node, definition.dump());  // every host's (node_library.h)
    } catch (const std::exception& e) {
        return e.what();
    }
    return editGraph("edit " + node, [&](json& g) { g = json::parse(graph); });
}

std::string GroomDocument::saveScriptNode(const std::string& node, bool asNew, std::string* path) {
    const json* n = nodeJson(node);
    if (!n || n->value("type", std::string()) != "Script") return node + " is not a script node";
    json definition = n->value("params", json::object()).value("definition", json::object());
    const std::string id = definition.value("id", std::string());
    const std::optional<LibraryNode> existing = findLibraryNode(id);
    if (asNew) {
        if (existing) return "the library has a node " + id + " already: give the new node another id";
        definition["version"] = 1;
    } else if (existing) {
        definition["version"] = std::max(definition.value("version", 1), existing->version + 1);
    }
    try {
        const std::string saved = saveNodeFile(definition.dump(2));
        if (path) *path = saved;
    } catch (const std::exception& e) {
        return e.what();
    }
    refreshLibrary();
    if (definition == n->value("params", json::object()).value("definition", json::object())) return {};
    return setScriptDefinition(node, definition);
}

std::string GroomDocument::tidyLayout() {
    return editGraph("tidy layout", [&](json& g) {
        GraphEdit edit(g.dump());
        edit.clearPositions();
        g = json::parse(edit.toJson());
    });
}

std::string GroomDocument::collapseNodes(const std::vector<std::string>& nodes, std::string* made) {
    if (nodes.empty()) return "select the nodes to group";
    std::string name;
    std::vector<std::pair<std::string, std::string>> moved;  // each node into the compound: its sculpt edits follow
    const std::string error = editGraph("group " + std::to_string(nodes.size()) + (nodes.size() == 1 ? " node" : " nodes"), [&](json& g) {
        GraphEdit edit(g.dump());
        name = edit.collapse(nodes);
        g = json::parse(edit.toJson());
        moved = edit.movedNodes();
    }, moved);
    if (error.empty() && made) *made = name;
    return error;
}

std::string GroomDocument::expandNodes(const std::vector<std::string>& compounds, std::vector<std::string>* made) {
    std::vector<std::string> groups;
    for (const std::string& n : compounds) {
        const json* node = nodeJson(n);
        if (node && node->value("type", std::string()) == "Compound") groups.push_back(n);
    }
    if (groups.empty()) return "select the Compound nodes to ungroup";
    std::vector<std::string> names;
    std::vector<std::pair<std::string, std::string>> moved;  // each node out of its compound: its sculpt edits follow
    const std::string error = editGraph(groups.size() == 1 ? "ungroup " + groups.front() : "ungroup " + std::to_string(groups.size()) + " compounds",
                                        [&](json& g) {
                                            GraphEdit edit(g.dump());
                                            for (const std::string& n : groups) {
                                                for (std::string& inner : edit.expand(n)) names.push_back(std::move(inner));
                                            }
                                            g = json::parse(edit.toJson());
                                            moved = edit.movedNodes();
                                        }, moved);
    if (error.empty() && made) *made = names;
    return error;
}

namespace {

json* backdropAt(json& graph, int index) {
    if (!graph.contains("backdrops") || !graph["backdrops"].is_array()) return nullptr;
    json& list = graph["backdrops"];
    if (index < 0 || index >= static_cast<int>(list.size()) || !list[index].is_object()) return nullptr;
    return &list[index];
}

}  // namespace

std::string GroomDocument::addBackdrop(const std::string& title, double x, double y, double w, double h, int* index) {
    int made = -1;
    const std::string error = editGraph("add backdrop", [&](json& g) {
        if (!g.contains("backdrops") || !g["backdrops"].is_array()) g["backdrops"] = json::array();
        g["backdrops"].push_back({{"title", title.empty() ? std::string("Backdrop") : title},
                                  {"x", x},
                                  {"y", y},
                                  {"w", std::max(120.0, w)},
                                  {"h", std::max(80.0, h)},
                                  {"color", json::array({kBackdropColor[0], kBackdropColor[1], kBackdropColor[2]})}});
        made = static_cast<int>(g["backdrops"].size()) - 1;
    });
    if (error.empty() && index) *index = made;
    return error;
}

std::string GroomDocument::setBackdropTitle(int index, const std::string& title) {
    if (!backdropAt(view(), index)) return "no backdrop " + std::to_string(index);
    return editGraph("rename backdrop", [&](json& g) { (*backdropAt(g, index))["title"] = title; });
}

std::string GroomDocument::setBackdropColor(int index, int r, int g, int b) {
    if (!backdropAt(view(), index)) return "no backdrop " + std::to_string(index);
    return editGraph("backdrop color", [&](json& graph) {
        (*backdropAt(graph, index))["color"] = json::array({std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255)});
    });
}

std::string GroomDocument::removeBackdrop(int index) {
    if (!backdropAt(view(), index)) return "no backdrop " + std::to_string(index);
    return editGraph("delete backdrop", [&](json& g) {
        g["backdrops"].erase(g["backdrops"].begin() + index);
        if (g["backdrops"].empty()) g.erase("backdrops");
    });
}

std::string GroomDocument::setBackdropDescription(int index, const std::string& text, const std::vector<LayoutBox>& boxes) {
    if (!backdropAt(view(), index)) return "no backdrop " + std::to_string(index);
    return editGraph("backdrop description", [&](json& g) {
        json& b = *backdropAt(g, index);
        if (text.empty()) b.erase("description");
        else b["description"] = text;
        if (!boxes.empty()) g = clearBackdropTitle(g, index, boxes);
    });
}

std::string GroomDocument::setBackdropFontSize(int index, int points, const std::vector<LayoutBox>& boxes) {
    if (!backdropAt(view(), index)) return "no backdrop " + std::to_string(index);
    return editGraph("backdrop font size", [&](json& g) {
        json& b = *backdropAt(g, index);
        if (points <= 0) b.erase("fontSize");
        else b["fontSize"] = std::clamp(points, 8, 96);
        if (!boxes.empty()) g = clearBackdropTitle(g, index, boxes);  // the nodes pushed clear of a bigger title
    });
}

std::string GroomDocument::setBackdropFolded(int index, bool folded) {
    if (!backdropAt(view(), index)) return "no backdrop " + std::to_string(index);
    return editGraph(folded ? "fold backdrop" : "open backdrop", [&](json& g) {
        json& b = *backdropAt(g, index);
        if (folded) b["collapsed"] = true;
        else b.erase("collapsed");
    });
}

void GroomDocument::setBackdropRect(int index, double x, double y, double w, double h) {
    json* b = backdropAt(view(), index);
    if (!b) return;
    (*b)["x"] = x;
    (*b)["y"] = y;
    (*b)["w"] = std::max(120.0, w);
    (*b)["h"] = std::max(80.0, h);
    dirty_ = true;
}

// ---- Pins (graph_pins.h) ------------------------------------------------------------------------

std::string GroomDocument::addPin(const std::string& to, const std::string& input, double x, double y, int index, std::string* made) {
    std::string pin;
    const std::string error = editGraph("add pin", [&](json& g) {
        pin = groomlab::addPin(g, to, input, x, y, index);
        if (pin.empty()) throw std::invalid_argument("nothing feeds " + to + "." + input + " to pin");
    });
    if (error.empty() && made) *made = pin;
    return error;
}

std::string GroomDocument::removePin(const std::string& pin) {
    return editGraph("remove pin", [&](json& g) {
        if (!groomlab::removePin(g, pin)) throw std::invalid_argument("no pin '" + pin + "'");
    });
}

std::string GroomDocument::mergePins(const std::string& keep, const std::string& drop) {
    return editGraph("join pins", [&](json& g) {
        if (!groomlab::mergePins(g, keep, drop)) throw std::invalid_argument("those pins carry different links' signals");
    });
}

std::string GroomDocument::linkFromPin(const std::string& pin, const std::string& to, const std::string& input) {
    const std::optional<PinSource> source = pinSource(view(), pin);
    if (!source) return "no pin '" + pin + "'";
    const std::vector<std::string> via = pinRouteTo(view(), pin);
    return editGraph("connect " + source->from + " to " + to, [&](json& g) {
        GraphEdit edit(g.dump());
        edit.connectByHand(source->from, to, input, source->output);
        g = json::parse(edit.toJson());
        setPinRoute(g, to, input, via);
    });
}

std::string GroomDocument::feedPin(const std::string& pin, const std::string& from, const std::string& output) {
    const std::vector<PinLink> links = pinLinks(view(), pin);
    if (links.empty()) return "no pin '" + pin + "'";
    return editGraph("feed pin from " + from, [&](json& g) {
        // Each link through the pin from `from` now, on through the pin and the ones after it; one
        // that can't take it throws (the core's checks): nothing changes.
        std::vector<std::pair<PinLink, std::vector<std::string>>> routes;
        for (const PinLink& link : links) {
            std::vector<std::string> via = pinRoute(g, link.to, link.input);
            via.erase(via.begin(), via.begin() + static_cast<std::ptrdiff_t>(std::min(link.index, via.size())));
            routes.emplace_back(link, std::move(via));
        }
        GraphEdit edit(g.dump());
        for (const auto& [link, via] : routes) edit.connectByHand(from, link.to, link.input, output);
        g = json::parse(edit.toJson());
        for (const auto& [link, via] : routes) setPinRoute(g, link.to, link.input, via);
    });
}

void GroomDocument::movePin(const std::string& pin, double x, double y) {
    if (groomlab::movePin(view(), pin, x, y)) dirty_ = true;
}

// ---- The stored texts (parts, flow, correctives) ------------------------------------------------

std::string GroomDocument::storedText(StrokeField field) const {
    SessionStrokeHost reader(const_cast<GroomSession&>(session()));
    return reader.storedText(field);
}

std::string GroomDocument::editStoredText(const std::string& label, StrokeField field, const std::function<void(std::string&)>& edit) {
    std::string text = storedText(field);
    const std::string before = text;
    try {
        edit(text);
    } catch (const std::exception& e) {
        return e.what();
    }
    if (text == before) return {};
    // As a stroke's edit of the field: the text before recorded, the session takes the text
    // after, one undo step named `label`.
    StrokeEdit stroke;
    stroke.mode = label;
    stroke.set(field, std::move(text));
    commitStroke(std::move(stroke));
    return {};
}

std::string GroomDocument::transferToScalp(MeshPtr scalp, bool fit, bool maps, std::vector<std::string>* warnings) {
    TransferOptions options;
    options.method = fit ? TransferMethod::Bounds : TransferMethod::Closest;
    return transferToScalp(std::move(scalp), options, maps, warnings);
}

std::string GroomDocument::transferToScalp(MeshPtr scalp, const TransferOptions& given, bool maps,
                                           std::vector<std::string>* warnings) {
    if (!scalp || scalp->triangleCount() == 0) return "the new scalp has no triangles";
    const MeshPtr from = scene_->file().data.scalp;
    if (!from || from->triangleCount() == 0) return "the groom has no scalp to move from";
    TransferOptions options = given;
    if (usesMarkers(options.method) && options.markers.empty()) options.markers = transferMarkers();
    std::unique_ptr<ScalpMapping> mapping;
    try {
        // (Every host's: groom_transfer.h; the size fitted keeps the lengths, the markers snapped.)
        options = preparedTransferOptions(options, options.fitSize, session().scaleWithScalp(), *from, *scalp);
        mapping = std::make_unique<ScalpMapping>(*from, *scalp, options, warnings);
    } catch (const std::exception& e) {
        return e.what();
    }
    commitPreview();
    GroomFile file = currentFile();
    if (!options.markers.empty()) file.transferMarkers = options.markers;
    ScalpMaps projected = session().scalpMaps();
    try {
        // The guides, parts and flow re-rooted (every host's: groom_transfer.h).
        const GroomTransferTexts moved = transferGroomTexts(file.data.hierarchyJson, file.data.partsJson, file.data.flowJson, *mapping,
                                                            session().groomScale(), warnings);
        file.data.hierarchyJson = moved.hierarchyJson;
        file.data.partsJson = moved.partsJson;
        file.data.flowJson = moved.flowJson;
        // The maps through the same mapping: a texture map's new image beside the groom (the groom saved).
        if (maps) {
            MapProjectionFiles files;
            files.resolve = [this](const std::string& stored) { return resolveMapPath(stored); };
            const std::string folder = groomFolder("masks");
            files.write = [this, folder](const std::string& name, const TexturePaint& paint) {
                std::error_code ec;
                std::filesystem::create_directories(std::filesystem::u8path(folder), ec);
                const std::string target = freeFilePath(folder + "/" + name + ".png");  // (a file or a tile set: taken)
                paint.save(target);
                // (Not saved yet: its whole path, in the folder the first save takes along.)
                return path_.empty() ? target : pathFromGroomFolder(target, std::filesystem::u8path(path_).parent_path().u8string());
            };
            const std::vector<std::string> names = projectScalpMaps(projected, {}, *mapping, files, warnings);
            // A groom set down by hand (a reach): its hair kept to where it lies (patch_placement.h, every host's).
            if (options.reach > 0.0f) {
                file.data.graphJson = keepGroomToPatch(file.data.graphJson, projected, {names.begin(), names.end()}, *mapping, options.reach,
                                                       files, warnings);
            }
        } else {
            // Not projected: the vertex maps cannot fit another scalp, so they go; textures stay (every host's).
            for (const std::string& name : dropVertexMaps(projected)) {
                if (warnings) warnings->push_back("the vertex map " + name + " was dropped (not projected)");
            }
        }
    } catch (const std::exception& e) {
        return e.what();
    }
    // The new scalp with the projected vertex maps as its color sets, as the file keeps them.
    auto mesh = std::make_shared<ScalpMesh>(scalp->points(), scalp->triangles());
    if (scalp->hasUVs()) mesh->setCornerUVs(scalp->cornerUVs());
    mesh->setPolygons(scalp->polygons());  // what Catmull-Clark refines
    // Scalp Subdivision as it was (the new scalp's own level when the old one had none).
    if (from->renderSubdivision() > 0) mesh->setRenderSubdivision(from->renderSubdivision(), from->renderSubdivisionFrom());
    else mesh->setRenderSubdivision(scalp->renderSubdivision(), scalp->renderSubdivisionFrom());
    for (const std::string& set : scalp->colorSetNames()) {
        if (const auto* colors = scalp->cornerColors(set)) mesh->setCornerColors(set, *colors);
    }
    for (const auto& [name, entry] : projected.maps) {
        if (entry.kind != "vertices") continue;
        const std::size_t per = entry.channels == kColorMap ? 4 : 1;
        if (entry.values.size() != mesh->pointCount() * per) continue;
        mesh->setCornerColors(name, cornerColorsFromVertexMap(entry.values, *mesh, static_cast<int>(per)));
    }
    MapCatalog catalog;
    for (const auto& [name, info] : file.data.maps) {
        if (info.kind == "guides") catalog[name] = info;
    }
    for (const auto& [name, info] : projected.catalog()) catalog[name] = info;
    file.data.maps = catalog;
    file.data.scalp = mesh;
    file.scalpCache = {};  // another topology: the caches cannot follow
    file.guideCache = {};
    file.simCaches.clear();  // nor the simulation's bakes (made on the other scalp)
    file.data.followScalp = false;
    // The groom keeps the scale it had (the guides moved as shown): the new scalp is k times its 1x.
    // Fitting the size: k grows with the area (the new scalp the old one resized). Not scaled with
    // its scalp: its reference stays (every host's: groom_transfer.h).
    if (const auto scale = transferredScale(session().scaleWithScalp(), session().groomScale(), restSurfaceArea(*from),
                                            restSurfaceArea(*mesh), options.fitSize)) {
        file.data.scaleReference = scale->reference;
    }
    file.data.scalpFingerprint = mesh->topologyFingerprint();  // the groom is on this scalp now
    // Flat guides (an older file's curves): where they are, rooted on the new scalp.
    if (file.data.guides && !file.data.guides->empty()) {
        auto guides = std::make_shared<GuideSet>(*file.data.guides);
        guides->rootOnMesh(*mesh);
        file.data.guides = guides;
    }
    return replaceScene(std::move(file));
}

std::string GroomDocument::replaceScene(GroomFile file) {
    try {
        scene_ = std::make_unique<GroomScene>(std::move(file));
    } catch (const std::exception& e) {
        return e.what();
    }
    transferMarkers_.reset();  // in the new scene's file
    referencePhotos_.reset();
    cardBlock_.reset();
    loadGraph(scene_->file().data.graphJson);
    loadMaps();
    controlKeys_ = scene_->file().controlKeys;
    // (The document keys its controls itself, applyControlKeys, a drag between keys showing until the
    // frame changes: the session applies none of its own, as it does for the CLI and Python.)
    session().setControlKeys({});
    paints_.clear();
    mapViewValues_.reset();
    mapViewKey_ = 0;
    selection_.clear();
    ++selectionVersion_;
    history_.clear();  // the scalp itself changed: nothing before it can come back
    dirty_ = true;
    return {};
}

const std::vector<TransferMarker>& GroomDocument::transferMarkers() const {
    return transferMarkers_ ? *transferMarkers_ : scene_->file().transferMarkers;
}

void GroomDocument::setTransferMarkers(std::vector<TransferMarker> markers) {
    transferMarkers_ = std::move(markers);
    dirty_ = true;
}

const std::string& GroomDocument::referencePhotos() const {
    return referencePhotos_ ? *referencePhotos_ : scene_->file().referencePhotos;
}

void GroomDocument::setReferencePhotos(std::string json) {
    if (json == referencePhotos()) return;
    referencePhotos_ = std::move(json);
    dirty_ = true;
}

const std::string& GroomDocument::cardBlock() const { return cardBlock_ ? *cardBlock_ : scene_->file().cardBlock; }

void GroomDocument::setCardBlock(std::string json) {
    if (json == cardBlock()) return;
    cardBlock_ = std::move(json);
    dirty_ = true;
}

StrandsPtr GroomDocument::fullDensityStrands() { return exportFrame(time(), 1.0f, nullptr, false, true); }

std::vector<GroomDocument::NodeInfo> GroomDocument::nodes() const {
    std::vector<NodeInfo> out;
    if (!viewGraph().contains("nodes")) return out;
    for (const json& node : viewGraph()["nodes"]) {
        NodeInfo info;
        info.name = node.value("name", std::string());
        info.type = node.value("type", std::string());
        info.bypass = node.value("bypass", false);
        info.evaluation = node.value("evaluation", std::string("always"));
        out.push_back(std::move(info));
    }
    return out;
}

std::size_t GroomDocument::nodeCount() const {
    return viewGraph().contains("nodes") && viewGraph()["nodes"].is_array() ? viewGraph()["nodes"].size() : 0;
}

json* GroomDocument::nodeJson(const std::string& node) {
    if (!view().contains("nodes")) return nullptr;
    for (json& n : view()["nodes"]) {
        if (n.value("name", std::string()) == node) return &n;
    }
    return nullptr;
}

const json* GroomDocument::nodeJson(const std::string& node) const {
    return const_cast<GroomDocument*>(this)->nodeJson(node);
}

json GroomDocument::param(const std::string& node, const std::string& name) const {
    if (preview_.held && preview_.node == node && preview_.name == name) return preview_.value;  // a drag's value, previewed elsewhere
    const json* n = nodeJson(node);
    if (!n || !n->contains("params")) return nullptr;
    const json& params = (*n)["params"];
    return params.contains(name) ? params[name] : json(nullptr);
}

json GroomDocument::paramOrDefault(const std::string& node, const std::string& name) const {
    json value = param(node, name);
    if (!value.is_null()) return value;
    if (const json* spec = nodeSpec(node)) {
        for (const json& p : spec->value("params", json::array())) {
            if (p.value("name", std::string()) == name) return p.value("default", json(nullptr));
        }
    }
    return nullptr;
}

const json* GroomDocument::spec(const std::string& type) const {
    const auto it = specs_.find(type);
    return it == specs_.end() ? nullptr : &*it;
}

const json* GroomDocument::nodeSpec(const std::string& node) const {
    const json* n = nodeJson(node);
    if (!n) return nullptr;
    const std::string type = n->value("type", std::string());
    const bool exposes = n->contains("paramInputs") && (*n)["paramInputs"].is_array() && !(*n)["paramInputs"].empty();
    const bool passes = n->contains("passThrough");  // (its pass-through outputs)
    if (type != "Compound" && type != "Script" && type != "Input" && type != "Value" && type != "Expression" && !exposes && !passes) {
        return spec(type);
    }
    // A Compound's params are the ones its definition exposes (an Input's output its type, a
    // Value's and an Expression's output by their params; exposed params add ports): the core
    // resolves them from the node's own JSON (graph_edit.h's nodeSpecJson), cached by that JSON,
    // so an edit of the node gives a fresh spec.
    const std::string key = n->dump();
    auto it = resolvedSpecs_.find(key);
    if (it == resolvedSpecs_.end()) {
        if (resolvedSpecs_.size() > 64) resolvedSpecs_.clear();  // a small cache: the nodes shown lately
        try {
            it = resolvedSpecs_.emplace(key, json::parse(groomlab::nodeSpecJson(key))).first;
        } catch (const std::exception&) {
            return spec(type);
        }
    }
    return &it->second;
}

std::vector<std::string> GroomDocument::operatorTypes() const {
    std::vector<std::string> types;
    for (const auto& [type, spec] : specs_.items()) types.push_back(type);
    std::sort(types.begin(), types.end());
    return types;
}

std::string GroomDocument::paramInputSource(const std::string& node, const std::string& name) const {
    for (const ConnectionInfo& c : connections()) {
        if (c.to == node && c.input == name) return c.from;
    }
    return {};
}

bool GroomDocument::paramExposed(const std::string& node, const std::string& name) const {
    const json* n = nodeJson(node);
    if (!n || !n->contains("paramInputs") || !(*n)["paramInputs"].is_array()) return false;
    for (const json& p : (*n)["paramInputs"]) {
        if (p.is_string() && p.get<std::string>() == name) return true;
    }
    return false;
}

std::string GroomDocument::exposeParam(const std::string& node, const std::string& name, bool exposed) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    if (paramExposed(node, name) == exposed) return {};
    return exposeParams(node, {name}, exposed);
}

std::string GroomDocument::exposeParams(const std::string& node, const std::vector<std::string>& names, bool exposed) {
    if (!nodeJson(node)) return "no node '" + node + "'";
    if (names.empty()) return {};
    // The core's (graph_controls.h exposeParam, unexposeParam), as Maya and Blender: a param that
    // cannot be an input is refused; a port taken away goes with what fed it.
    return editGraph((exposed ? "expose inputs on " : "collapse inputs on ") + node, [&](json& g) {
        GraphEdit edit(g.dump());
        for (const std::string& name : names) {
            if (exposed) groomlab::exposeParam(edit, node, name);
            else unexposeParam(edit, node, name);
        }
        g = json::parse(edit.toJson());
    });
}

std::vector<std::string> GroomDocument::colorSetNames() const {
    std::vector<std::string> names;
    const MeshPtr& scalp = scene_->file().data.scalp;
    if (!scalp) return names;
    const ScalpMaps& maps = scene_->session().scalpMaps();
    for (const std::string& set : scalp->colorSetNames()) {
        if (!maps.maps.count(set)) names.push_back(set);
    }
    return names;
}

std::vector<std::string> GroomDocument::strandChannelNames() const {
    const ViewResult& view = lastView();
    return view.strands ? view.strands->strandChannelNames() : std::vector<std::string>{};
}

std::string GroomDocument::applyGraph() {
    try {
        session().setGraphJson(graph_.dump());
        return {};
    } catch (const std::exception& e) {
        return e.what();
    }
}

std::string GroomDocument::replaceGraph(const std::string& graphJson) {
    commitPreview();
    const json before = graph_;
    try {
        loadGraph(graphJson);
    } catch (const std::exception& e) {
        graph_ = before;
        return e.what();
    }
    const std::string error = applyGraph();
    if (!error.empty()) {
        graph_ = before;
        applyGraph();
        return error;
    }
    history_.clear();
    dirty_ = true;
    return {};
}

std::string GroomDocument::setParam(const std::string& node, const std::string& name, const json& value, bool record) {
    json* n = nodeJson(node);
    if (!n) return "no node '" + node + "'";
    // The value's kind against the spec's: the graph's loader takes a text where a number is
    // expected (an expression map), so a panel's slip would silently turn a number into a map.
    if (const json* spec = nodeSpec(node)) {
        for (const json& p : spec->value("params", json::array())) {
            if (p.value("name", std::string()) != name) continue;
            const std::string kind = p.value("kind", std::string());
            // A mappable number may hold a map instead (an object with its source: map_ref.h).
            const bool mapped = p.value("mappable", false) && value.is_object();
            const bool fits = (kind == "bool" && value.is_boolean()) || (kind == "int" && (value.is_number_integer() || mapped)) ||
                              (kind == "float" && (value.is_number() || mapped)) || (kind == "string" && value.is_string()) ||
                              (kind == "vec3" && value.is_array() && value.size() == 3) || kind == "ramp" || kind == "map";
            if (!fits) return node + "." + name + " takes a " + kind + (p.value("mappable", false) ? " or a map" : "");
        }
    }
    // A drag's step the host previews elsewhere: held, the graph untouched. A drag of another
    // param, or an edit of this one that is not such a step, applies what was held first.
    if (preview_.held && !(!record && preview_.node == node && preview_.name == name)) commitPreview();
    if (!record && livePreview && (value.is_number() || value.is_array() || value.is_object()) && livePreview(node, name, value)) {
        preview_ = Preview{true, node, name, value};
        dirty_ = true;
        return {};
    }
    if (preview_.held) {
        // The same param, previewed until now, taken back by the host: applied on the CPU from here.
        preview_ = Preview{};
        if (livePreviewEnded) livePreviewEnded();
    }
    // A drag's step the CPU evaluates: a big groom shows thinned while the drag goes on; a recorded
    // edit (the drag's end, or a plain edit) shows every strand again (GroomSession::setCpuDrag).
    endCpuDrag();
    if (!record) session().setCpuDrag(true);
    return applyParam(node, name, value, record);
}

void GroomDocument::commitPreview() {
    if (!preview_.held) return;
    const Preview p = preview_;
    preview_ = Preview{};
    if (livePreviewEnded) livePreviewEnded();
    applyParam(p.node, p.name, p.value, false);
}

void GroomDocument::keyedParamTakes(const json& n, const std::string& param, const json& value) {
    // A param keyed in place reads its control(s) (graph_controls.h): the value goes there too, as
    // Maya's set_param_value sets the ctl_ attribute: it holds until the frame changes, and a key at
    // this frame takes it.
    if (!n.contains("paramControls") || !n["paramControls"].is_object() || !n["paramControls"].contains(param)) return;
    const json& control = n["paramControls"][param];
    std::vector<std::pair<std::string, double>> set;
    auto number = [](const json& v) { return v.is_boolean() ? (v.get<bool>() ? 1.0 : 0.0) : v.is_number() ? v.get<double>() : 0.0; };
    if (control.is_string() && (value.is_number() || value.is_boolean())) set.emplace_back(control.get<std::string>(), number(value));
    if (control.is_array() && value.is_array() && control.size() == value.size()) {
        for (std::size_t i = 0; i < control.size(); ++i) {
            if (control[i].is_string()) set.emplace_back(control[i].get<std::string>(), number(value[i]));
        }
    }
    if (set.empty()) return;
    std::map<std::string, float> controls = session().data().controls;
    for (const auto& [name, v] : set) {
        controls[name] = static_cast<float>(v);
        const auto keys = controlKeys_.find(name);
        if (keys != controlKeys_.end() && hasControlKey(keys->second, frame())) setControlKey(keys->second, frame(), v);
    }
    session().setControls(std::move(controls));
}

std::string GroomDocument::applyParam(const std::string& node, const std::string& name, const json& value, bool record) {
    json* n = nodeJson(node);
    if (!n) return "no node '" + node + "'";
    json& params = (*n)["params"];
    if (!params.is_object()) params = json::object();
    const json before = params.contains(name) ? params[name] : json(nullptr);
    if (before == value) return {};
    keyedParamTakes(*n, name, value);
    params[name] = value;
    const std::string error = applyGraph();
    if (!error.empty()) {
        if (before.is_null()) {
            params.erase(name);
        } else {
            params[name] = before;
        }
        applyGraph();
        return error;
    }
    dirty_ = true;
    if (record) recordEdit(node, name, before, value);
    return {};
}

void GroomDocument::record(Edit edit) {
    if (edit.scope.empty()) edit.scope = scope_;  // (a param's node is named in the compound open now)
    history_.record(std::move(edit));
}

void GroomDocument::endCpuDrag() {
    if (!session().cpuDrag()) return;
    session().setCpuDrag(false);
    dirty_ = true;  // every strand again, at the value the drag ended at
}

void GroomDocument::recordEdit(const std::string& node, const std::string& name, const json& before, const json& after) {
    commitPreview();  // a drag previewed elsewhere ends here: its value applied for real
    endCpuDrag();     // ... and one the CPU evaluated, thinned, shows every strand again
    if (before == after) return;
    Edit edit;
    edit.node = node;
    edit.name = name;
    edit.before = before;
    edit.after = after;
    record(std::move(edit));
}

void GroomDocument::commitStroke(StrokeEdit edit) {
    if (edit.empty()) return;
    // An edit that rewires the graph (core paintParamMap: a setting's map made and linked): the
    // document's graph takes it, the step undoing both.
    std::optional<json> graphAfter;
    if (edit.text(StrokeField::Graph).set) {
        json after = json::parse(edit.text(StrokeField::Graph).after, nullptr, false);
        edit.text(StrokeField::Graph) = StrokeEdit::Text{};
        if (!after.is_discarded() && after.is_object()) graphAfter = std::move(after);
    }
    if (graphAfter) commitPreview();
    // The texts before, read as the session's host reads them (guides handed over as a
    // hierarchy have no text of their own), so undo puts back exactly what was there.
    SessionStrokeHost reader(session());
    for (std::size_t i = 0; i < kStrokeFields; ++i) {
        StrokeEdit::Text& t = edit.texts[i];
        if (!t.set) continue;
        t.before = reader.storedText(static_cast<StrokeField>(i));
        t.hasBefore = true;
    }
    edit.apply(session(), true);
    // A texture map's stroke painted its tiles into the paint already: the file takes them now
    // (the graph reads the file, so the strands follow on the next evaluation).
    if (!edit.textureMap.empty()) writeTexturePaint(edit.textureMap);
    Edit entry;
    entry.label = edit.mode.empty() ? "stroke" : edit.mode + " stroke";
    if (graphAfter) {
        entry.whole = true;
        entry.graphBefore = graph_;
        entry.graphAfter = *graphAfter;
        graph_ = std::move(*graphAfter);
        applyGraph();
    }
    entry.stroke = std::make_shared<const StrokeEdit>(std::move(edit));
    record(std::move(entry));
    dirty_ = true;
}

std::string GroomDocument::commitAgentEdit(GroomEdit edit) {
    commitPreview();
    // The graph's text: the document's graph takes it (a whole-graph step), as commitStroke does.
    if (edit.stroke && edit.stroke->text(StrokeField::Graph).set) {
        StrokeEdit stroke = *edit.stroke;
        json after = json::parse(stroke.text(StrokeField::Graph).after, nullptr, false);
        if (after.is_discarded() || !after.is_object()) return "the agent's graph is not a JSON object";
        stroke.text(StrokeField::Graph) = StrokeEdit::Text{};
        edit.whole = true;
        edit.graphBefore = graph_;
        edit.graphAfter = std::move(after);
        edit.stroke = stroke.empty() ? nullptr : std::make_shared<const StrokeEdit>(std::move(stroke));
    }
    if (edit.label.empty()) edit.label = "agent edit";
    const std::string error = apply(edit, true);
    if (!error.empty()) {
        apply(edit, false);
        return error;
    }
    record(std::move(edit));
    dirty_ = true;
    return {};
}

std::string GroomDocument::editGuides(const std::string& label, const std::function<void(GuideHierarchy&)>& edit) {
    const HierarchyPtr authored = session().authoredHierarchy();
    GuideHierarchy h = authored ? *authored : GuideHierarchy{};
    try {
        edit(h);
        // New guides take their shapes from their parents, moved roots bind again; what was
        // untouched is rebuilt from its root frame to the same points.
        h.evaluate(session().scalp().get());
    } catch (const std::exception& e) {
        return e.what();
    }
    StrokeEdit stroke;
    stroke.mode = label;
    stroke.set(StrokeField::Guides, h.toJson());
    // Guides that went take their selection with them.
    if (!selection_.empty()) {
        std::vector<GuideId> kept;
        for (const GuideId id : selection_) {
            if (h.guide(id)) kept.push_back(id);
        }
        if (kept.size() != selection_.size()) setSelection(std::move(kept));
    }
    commitStroke(std::move(stroke));
    history_.last().label = label;
    return {};
}

void GroomDocument::setSelection(std::vector<GuideId> ids) {
    if (ids == selection_) return;
    selection_ = std::move(ids);
    ++selectionVersion_;
}

void GroomDocument::setGroupHidden(const std::string& name, bool hidden) {
    // Saved with the groom ("hiddenGuideGroups"), as Maya keeps it on the groom.
    const bool changed = hidden ? hiddenGroups_.insert(name).second : hiddenGroups_.erase(name) > 0;
    if (changed) dirty_ = true;
}

void GroomDocument::setBraidTubes(const std::string& shown) {
    if (shown == braidTubes_) return;
    braidTubes_ = shown;
    dirty_ = true;  // saved with the groom ("braidTubes")
}

void GroomDocument::setScalpMapShaded(bool on) {
    if (on == scalpMapShaded_) return;
    scalpMapShaded_ = on;
    dirty_ = true;  // saved with the groom ("scalpMapShaded")
}

void GroomDocument::toggleBraidTubes(const std::string& node) {
    try {
        setBraidTubes(GraphEdit(graph_.dump()).braidTubesToggled(node, braidTubes_));
    } catch (const std::exception&) {
    }
}

std::string GroomDocument::hiddenGroupsText() const {
    std::string text;
    for (const std::string& name : hiddenGroups_) text += (text.empty() ? "" : ",") + name;
    return text;
}

std::string GroomDocument::setBypass(const std::string& node, bool bypass) {
    commitPreview();
    json* n = nodeJson(node);
    if (!n) return "no node '" + node + "'";
    const bool before = n->value("bypass", false);
    if (before == bypass) return {};
    (*n)["bypass"] = bypass;
    const std::string error = applyGraph();
    if (!error.empty()) {
        (*n)["bypass"] = before;
        applyGraph();
        return error;
    }
    dirty_ = true;
    Edit edit;
    edit.node = node;
    edit.name = "bypass";
    edit.before = before;
    edit.after = bypass;
    edit.bypass = true;
    record(std::move(edit));  // (named in the compound open now)
    return {};
}

std::string GroomDocument::setEvaluation(const std::string& node, const std::string& mode) {
    try {
        evaluationModeFromName(mode);
    } catch (const GraphError& e) {
        return e.what();
    }
    const json* n = nodeJson(node);
    if (!n) return "no node '" + node + "'";
    if (n->value("evaluation", std::string("always")) == mode) return {};
    const char* labels[] = {"Evaluate Always", "Evaluate in the Viewport Only", "Evaluate in Renders Only"};
    const auto which = static_cast<std::size_t>(evaluationModeFromName(mode));
    return editGraph(node + ": " + labels[which], [&](json& graph) {
        for (json& entry : graph["nodes"]) {
            if (entry.value("name", std::string()) != node) continue;
            if (mode == "always") {
                entry.erase("evaluation");
            } else {
                entry["evaluation"] = mode;
            }
        }
    });
}

std::string GroomDocument::undoText() const { return history_.undoText(); }

std::string GroomDocument::redoText() const { return history_.redoText(); }

std::string GroomDocument::apply(const GroomEdit& edit, bool after) {
    // A param's or bypass's node is named in the compound open when it was made.
    const std::string openScope = scope_;
    if (!edit.whole) scope_ = edit.scope;
    std::string error;
    if (edit.stroke) {
        edit.stroke->apply(session(), after);
        applyTextureEdit(*edit.stroke, after);
    }
    if (edit.stroke && !edit.whole) {
        // nothing more: the stroke's texts are back
    } else if (edit.whole) {
        graph_ = after ? edit.graphAfter : edit.graphBefore;
        if (!edit.layout) error = applyGraph();  // (a move: nothing to evaluate)
    } else if (json* n = nodeJson(edit.node)) {
        if (edit.bypass) {
            (*n)["bypass"] = (after ? edit.after : edit.before).get<bool>();
        } else {
            json& params = (*n)["params"];
            const json& value = after ? edit.after : edit.before;
            if (!after && value.is_null()) {  // (undone: a param the node left out goes again)
                params.erase(edit.name);
            } else {
                params[edit.name] = value;
            }
        }
        error = applyGraph();
    }
    if (!edit.whole) scope_ = openScope;
    applySide(edit, after);  // its files and group colors
    if (edit.braidTubes) braidTubes_ = after ? edit.braidTubes->second : edit.braidTubes->first;
    if (edit.referencePhotos) referencePhotos_ = after ? edit.referencePhotos->second : edit.referencePhotos->first;
    return error;
}

std::string GroomDocument::undo() {
    commitPreview();
    if (!canUndo()) return {};
    std::string error = undoStep(history_, *this);
    dirty_ = true;
    return error;
}

std::string GroomDocument::redo() {
    commitPreview();
    if (!canRedo()) return {};
    std::string error = redoStep(history_, *this);
    dirty_ = true;
    return error;
}

void GroomDocument::setScalpMapDisplay(const std::string& name, const std::string& channel) {
    scalpMapChannel_ = channel.empty() ? "rgb" : channel;
    if (!scalpViewNode().empty()) return;  // a node's eye lit: the scalp stays on it
    scalpMapName_ = name;
}

void GroomDocument::showNodeOnScalp(const std::string& node) {
    scalpMapName_ = node.empty() ? std::string() : kNodeMapPrefix + node;
}

std::string GroomDocument::scalpViewNode() const {
    return scalpMapName_.compare(0, kNodeMapPrefix.size(), kNodeMapPrefix) == 0 ? scalpMapName_.substr(kNodeMapPrefix.size())
                                                                                  : std::string();
}

const DisplayFrame& GroomDocument::updateDisplay(const DisplaySettings& settings) {
    // The strand lines come as StrandLines the renderer writes straight into its buffers (whole,
    // or the changed strands' ranges), not as vectors filled here: the builder's share of a
    // dab or a tweak is then the items' bookkeeping alone.
    display_.setWriteLines(true);
    DisplayInputs inputs = DisplayInputs::fromView(lastView(), session().hasPreview());
    shownMap_ = ScalpMapView{};
    if (!scalpMapName_.empty()) {
        // A texture map as its image at the scalp's uvs (the renderer's texture of it), as Maya
        // draws it; a vertex map or guide layer per vertex.
        ScalpMapView view = session().scalpMapView(scalpMapName_, scalpMapChannel_);
        const MeshPtr scalp = session().scalp();
        const bool image = view.kind == "texture" && scalp && scalp->hasUVs() &&
                           (view.preview || (!view.texture.empty() && std::filesystem::is_regular_file(std::filesystem::u8path(view.texture))));
        if (image) {
            inputs.scalpMapTexture = true;
            // Which texture (not its texels): the geometry is built again for another.
            inputs.scalpMapTextureGeneration =
                view.preview ? hashCombine(hash64(0x9E7A), view.preview->layout())
                             : hashText(hash64(0x9E7B), view.texture + "#" + (view.channels == 4 ? view.channel : std::string("gray")));
            // (Lit: the renderer's image pipeline draws it unlit, the map's own colors; see the PR.)
            view.shaded = scalpMapShaded_;
            inputs.scalpMap = view;
            shownMap_ = std::move(view);
        } else {
            inputs.scalpMap = scalpMapView(scalpMapName_, scalpMapChannel_);
            inputs.scalpMap.shaded = scalpMapShaded_;  // lit: normals with its colors (SurfaceColored)
        }
    }
    if (!selection_.empty()) {
        // A hard selection: every selected guide weighs 1 (asked only when it changed).
        const std::vector<GuideId>& ids = selection_;
        inputs.selection = [&ids] {
            std::map<GuideId, float> weights;
            for (const GuideId id : ids) weights[id] = 1.0f;
            return weights;
        };
        inputs.selectionHash = selectionVersion_;
    }
    // Clump Colors of one Clump among chained ones writing the same channel ("<channel>@<node>",
    // issue #77): the channel as that node wrote it.
    colorChannel_.fill(settings, inputs, [this]() -> const GroomSession& { return session(); });
    // Show Tubes: the shown Braid nodes' section tubes (the session's mesh, kept while they stay).
    fillBraidTubes(settings, inputs, [this]() -> const GroomSession& { return session(); });
    // Coverage error: the cards shown measured when they are others than the last measure's (on
    // demand: the panel's switch on; never while a stroke is live, its cards drawn flat).
    if (settings.cardCoverage) {
        const ViewResult& view = lastView();
        inputs.cardCoverage = cardCoverage_.update(view.cards, view.cardStrands.get(), !inputs.stroke);
    }
    const bool ownColors = !groupColors_.empty() && settings.guideGroupColors.empty();
    const std::string seed = settings.guideColorSeed.empty() ? guideColorSeed() : std::string();
    if (ownColors || !seed.empty()) {
        // The groups' own colors (the rest automatic: their level's, from the groom's own hue).
        DisplaySettings colored = settings;
        if (ownColors) colored.guideGroupColors = groupColorsText();
        if (!seed.empty()) colored.guideColorSeed = seed;
        return display_.update(inputs, colored);
    }
    return display_.update(inputs, settings);
}

std::string GroomDocument::guideColorSeed() const {
    // The file's name without its extension: Maya's groom "hair" exported as hair.groom starts its
    // guide colors from the same hue in the app ("" untitled: the theme's own colors).
    return path_.empty() ? std::string() : std::filesystem::path(path_).stem().string();
}

Bounds GroomDocument::sceneBounds() const {
    Bounds b = lastView().bounds;
    const MeshPtr& scalp = scene_->file().data.scalp;
    if (scalp && scalp->pointCount() > 0) {
        for (const Vec3f& p : scalp->points()) {
            if (!b.valid) {
                b.lo = b.hi = p;
                b.valid = true;
            } else {
                b.lo = {std::min(b.lo.x, p.x), std::min(b.lo.y, p.y), std::min(b.lo.z, p.z)};
                b.hi = {std::max(b.hi.x, p.x), std::max(b.hi.y, p.y), std::max(b.hi.z, p.z)};
            }
        }
    }
    return b;
}

GroomFile GroomDocument::currentFile() const {
    GroomFile file = scene_->file();
    if (transferMarkers_) file.transferMarkers = *transferMarkers_;
    if (referencePhotos_) file.referencePhotos = *referencePhotos_;
    if (cardBlock_) file.cardBlock = *cardBlock_;
    // The groups' own colors and the hidden groups, in Maya's attributes' form (space separated).
    file.guideGroupColors = groupColorsText();
    file.hiddenGuideGroups.clear();
    for (const std::string& name : hiddenGroups_) file.hiddenGuideGroups += (file.hiddenGuideGroups.empty() ? "" : " ") + name;
    file.braidTubes = braidTubes_;
    file.scalpMapShaded = scalpMapShaded_;
    file.data.graphJson = graph_.dump();
    // The guides and overlays as the session holds them now: the strokes' and edits' results.
    const GroomData& data = session().data();
    file.data.controls = data.controls;  // the Controls sliders' values
    file.data.hierarchyJson = data.hierarchyJson;
    file.data.partsJson = data.partsJson;
    file.data.flowJson = data.flowJson;
    file.data.correctivesJson = data.correctivesJson;
    file.data.sculptsJson = data.sculptsJson;
    // The painted maps as the file keeps them: the catalog (the guide layers' entries as read,
    // the scalp maps as they are now) and the vertex maps as color sets of the scalp, a removed
    // map's color set gone with it (a color set that was never a map stays: the graph may read it).
    storeScalpMaps(file.data, session().scalpMaps(), fileCatalog_);  // every host's save (groom_file.h)
    file.data.followScalp = data.followScalp;
    // Scaling with the scalp: the reference in use (the first area measured when the file had none).
    file.data.scaleSource = data.scaleSource;
    file.data.scaleReference = session().scaleReference();
    file.data.scaleTransformReference = data.scaleTransformReference;
    file.simCaches = simBakes_;
    file.controlKeys = controlKeys_;
    return file;
}

void GroomDocument::setName(const std::string& name) {
    if (name == name_) return;
    name_ = name;
    dirty_ = true;
}

std::string GroomDocument::displayName() const {
    if (!name_.empty()) return name_;
    return path_.empty() ? std::string("groom") : std::filesystem::u8path(path_).stem().u8string();
}

void GroomDocument::save(const std::string& path) {
    GroomFile file = prepareSave(path);
    try {
        // The core's writer, every host's (groom_package.h): the groom's files in the file's own
        // folder (here they are already: prepareSave took them along), paths relative to the file.
        file.directory = std::filesystem::absolute(std::filesystem::u8path(path)).parent_path().generic_u8string();
        writeGroomsToFile(path, {file});
    } catch (const std::exception& e) {
        throw std::runtime_error(e.what());
    }
    savedAs(path, file);
}

GroomFile GroomDocument::prepareSave(const std::string& path) {
    savedCopies_.clear();
    saveWarnings_.clear();
    // Save As (or the first save): the files the groom names come along into the new file's
    // folders and the groom names the copies (Maya's follow_scene_files).
    const bool movesTo = path_.empty() || std::filesystem::u8path(path).lexically_normal() != std::filesystem::u8path(path_).lexically_normal();
    if (movesTo) followFiles(path);
    GroomFile file = currentFile();
    file.name = name_;
    // The last bake (written or adopted), relative to the groom when it can be: another host
    // (Maya's import) takes its atlas and stamp with the groom.
    file.cardBake = {};
    if (bake_ && !bake_->prefix.empty()) {
        // As every host stores a path relative to a groom file (paths.h; the prefix as a file's).
        file.cardBake = {pathFromGroomFolder(bake_->prefix, std::filesystem::u8path(path).parent_path().u8string()), bake_->stamp};
    }
    // The simulation bakes the same way, relative to the groom.
    for (auto& [node, ref] : file.simCaches) ref.file = pathFromGroomFolder(ref.file, std::filesystem::u8path(path).parent_path().u8string());
    return file;
}

void GroomDocument::savedAs(const std::string& path, const GroomFile& written) {
    const bool moved = path != path_;
    path_ = path;
    dirty_ = false;
    fileCatalog_ = written.data.maps;
    if (moved) {
        // Relative paths (texture maps) resolve against the new folder first, then where the
        // groom came from and its search paths.
        session().setPathResolver(searchPathResolver(groomFileFolders(scene_->file(), std::filesystem::u8path(path_).parent_path().u8string())));
        paints_.clear();
    }
}

void GroomDocument::writeRenderGroom(const std::string& path, MeshPtr* scalp) {
    // The scalp as the hair grows on it: refined as the groom refines it (Scalp Subdivision).
    if (scalp) *scalp = session().refineAsScalp(scene_->rootScalpAt(time_));
    GroomFile file = currentFile();
    const std::string folder = std::filesystem::u8path(path).parent_path().u8string();
    file.cardBake = {};
    for (auto& [node, ref] : file.simCaches) ref.file = pathFromGroomFolder(ref.file, folder);
    // Relative paths (texture maps) as the document resolves them: its folder, then the file's.
    std::vector<std::string> dirs;
    if (!path_.empty()) dirs.push_back(std::filesystem::u8path(path_).parent_path().u8string());
    if (!scene_->file().directory.empty()) dirs.push_back(scene_->file().directory);
    for (const std::string& dir : dirs) {
        if (std::find(file.searchPaths.begin(), file.searchPaths.end(), dir) == file.searchPaths.end()) file.searchPaths.push_back(dir);
    }
    writeGroomFile(path, file);
}

std::size_t GroomDocument::exportAlembic(const std::string& path) {
    ExportOptions options;
    options.frames.first = options.frames.last = frame();
    return exportAlembic(path, options).strands;
}

std::vector<std::pair<std::string, std::string>> GroomDocument::nodeNotes() const {
    std::map<std::string, std::string> notes;
    for (const auto& [name, note] : scene_->nodeNotes()) notes[name] = note;
    // An Instance or Scales naming a mesh the groom file does not hold (the built-in plates always are).
    const auto& stored = file().prototypes;
    if (graph_.contains("nodes") && graph_["nodes"].is_array()) {
        for (const json& n : graph_["nodes"]) {
            const std::string type = n.value("type", std::string());
            if (type != "Instance" && type != "Scales") continue;
            const json params = n.value("params", json::object());
            const std::vector<std::string> missing = missingInstancePrototypes(
                params.value("prototype", std::string("instance")), [&](const std::string& mesh) {
                    const auto it = stored.find(mesh);
                    return it != stored.end() && it->second.found;
                });
            if (missing.empty()) continue;
            std::string names;
            for (const std::string& m : missing) names += (names.empty() ? "" : ", ") + m;
            std::string& note = notes[n.value("name", std::string())];
            note = "no mesh named " + names + " in the groom: its instances do not draw or render" +
                   (note.empty() ? "" : "; " + note);
        }
    }
    const json attributes = channels();
    for (const auto& [name, info] : attributes.items()) {
        for (const json& read : info.value("reads", json::array())) {
            if (read.value("reaches", false) || read.value("optional", false)) continue;
            std::string& note = notes[name];
            note += (note.empty() ? "" : "; ") + std::string("reads the attribute ") + read.value("name", std::string()) + " (" +
                    read.value("param", std::string()) + "), which no node upstream writes: it is ignored";
        }
    }
    return {notes.begin(), notes.end()};
}

std::vector<std::pair<std::string, std::string>> GroomDocument::nodeErrors() const {
    // As Maya's Graph Editor reads them: "node 'name': why" (the outermost node named: a
    // compound's inner node's error is the compound's).
    std::vector<std::pair<std::string, std::string>> errors;
    for (const std::string& line : lastView().errors) {
        const std::size_t at = line.find("node '");
        if (at == std::string::npos) continue;
        const std::size_t end = line.find("': ", at + 6);
        if (end == std::string::npos) continue;
        std::string name = line.substr(at + 6, end - at - 6);
        if (std::any_of(errors.begin(), errors.end(), [&](const auto& e) { return e.first == name; })) continue;
        errors.emplace_back(std::move(name), line.substr(end + 3));
    }
    return errors;
}

json GroomDocument::channels() const {
    std::vector<std::string> guideMaps;
    if (const HierarchyPtr h = scene_->session().authoredHierarchy()) guideMaps = h->attributeNames();
    try {
        return json::parse(graphChannelsJson(graph_.dump(), guideMaps));
    } catch (const std::exception&) {
        return json::object();
    }
}

}  // namespace groomlab::app
