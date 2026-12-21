// SPDX-License-Identifier: Apache-2.0
// groomlab-helper's commands over the core: a GroomSession per host groom, its file's extras
// (caches, bakes), the host's space at the boundary (host_space.h), arrays in shared memory
// (shared_memory.h).
// docs/BLENDER.md describes every command.

#include "helper.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

#include "groomlab/editor/graph_edits.h"
#include "groomlab/stroke.h"
#include "groomlab/graph_controls.h"
#include "groomlab/asset_files.h"
#include "groomlab/brush_alpha.h"
#include "groomlab/attributes.h"
#include "groomlab/card_files.h"
#include "groomlab/card_maps.h"
#include "groomlab/shortcuts.h"
#include "groomlab/color_patterns.h"
#include "groomlab/display.h"
#include "groomlab/export_view.h"
#include "groomlab/tube.h"
#include "groomlab/expression.h"
#include "groomlab/follow_scalp.h"
#include "groomlab/frame_time.h"
#include "groomlab/graph.h"
#include "groomlab/feather_designer.h"
#include "groomlab/feather_designs.h"
#include "groomlab/graph_inserts.h"
#include "groomlab/graph_edit.h"
#include "groomlab/graph_io.h"
#include "groomlab/graph_pins.h"
#include "groomlab/param_conditions.h"
#include "groomlab/groom_file.h"
#include "groomlab/groom_package.h"
#include "groomlab/retriangulate.h"
#include "groomlab/groom_session.h"
#include "groomlab/scalp_maps.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/hair_color.h"
#include "groomlab/instances.h"
#include "groomlab/node_library.h"
#include "groomlab/paths.h"
#include "groomlab/modifier_stack.h"
#include "groomlab/preset_preview.h"
#include "groomlab/presets.h"
#include "groomlab/scales.h"
#include "groomlab/scalp_mesh.h"
#include "groomlab/strand_geometry.h"
#include "groomlab/schema.h"
#include "groomlab/subdivision.h"
#include "groomlab/usd_writer.h"
#include "groomlab/udim.h"
#include "groomlab/version.h"

#if GROOMLAB_HAS_ALEMBIC
#include "groomlab/alembic_io.h"
#include "groomlab/sim_cache.h"
#endif

#include "agent.h"
#include "arrange.h"
#include "authoring.h"
#include "host_space.h"
#include "pipeline.h"
#include "reference.h"
#include "request.h"
#include "session.h"
#include "shared_memory.h"
#include "tools.h"

namespace groomlab::helper {

using nlohmann::json;
namespace fs = std::filesystem;

namespace {

// ---- Graph text ---------------------------------------------------------------------------------

std::string graphText(const GroomSession& session) {
    return graphOrDefault(session.data().graphJson);
}

json parseGraph(const GroomSession& session) {
    json graph = json::parse(graphText(session), nullptr, false);
    if (graph.is_discarded() || !graph.is_object()) fail("graph", "the session's graph is not a JSON object");
    return graph;
}

json& nodeOf(json& graph, const std::string& name) {
    const auto nodes = graph.find("nodes");
    if (nodes != graph.end() && nodes->is_array()) {
        for (json& n : *nodes) {
            if (n.is_object() && n.value("name", std::string()) == name) return n;
        }
    }
    fail("not_found", "no node '" + name + "'");
}

json paramSpec(const json& node, const std::string& param) {
    json spec;
    try {
        spec = json::parse(nodeSpecJson(node.dump()));
    } catch (const std::exception&) {
        return nullptr;
    }
    for (const json& p : spec.value("params", json::array())) {
        if (p.is_object() && p.value("name", std::string()) == param) return p;
    }
    return nullptr;
}

// A map a param reads (map_ref.h), checked before the graph takes it: one source (texture,
// colorSet, attribute, expression, guide) naming something, a known component, numbers for min
// and max, nothing else; an expression that compiles (a vector one for a vec3 param, which
// takes an expression alone: ParamSpec::vectorExpression).
void checkMapValue(const std::string& where, const json& v, bool vector) {
    static const char* const kSources[] = {"texture", "colorSet", "attribute", "expression", "guide"};
    std::string source;
    int sources = 0;
    for (const char* k : kSources) {
        if (v.contains(k)) {
            source = k;
            ++sources;
        }
    }
    if (sources != 1) fail("type_mismatch", where + ": a map names exactly one of texture, colorSet, attribute, expression or guide");
    if (!v[source].is_string() || v[source].get<std::string>().empty()) fail("type_mismatch", where + ": the map's " + source + " is a name");
    for (const auto& [key, value] : v.items()) {
        if (key == source) continue;
        if (key == "component") {
            static const std::set<std::string> kComponents = {"r", "g", "b", "a", "luminance"};
            if (!value.is_string() || !kComponents.count(value.get<std::string>())) {
                fail("type_mismatch", where + ": component is r, g, b, a or luminance");
            }
        } else if (key == "min" || key == "max") {
            if (!value.is_number() || !std::isfinite(value.get<double>())) fail("type_mismatch", where + ": the map's " + key + " is a number");
        } else {
            fail("type_mismatch", where + ": a map has no '" + key + "' (source, component, min, max)");
        }
    }
    if (vector && source != "expression") fail("type_mismatch", where + " is a vector: it reads an expression, not a " + source);
    if (source == "expression") {
        try {
            Expression(v[source].get<std::string>(), {}, vector ? ExpressionType::Vector : ExpressionType::Number);
        } catch (const ExpressionError& e) {
            fail("expression", where + ": " + e.what());
        }
    }
}

const json& operatorSpecs() {
    static const json all = json::parse(operatorSpecsJson());
    return all;
}

// ---- Files --------------------------------------------------------------------------------------

std::string readText(const std::string& path) {
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in) fail("io", "cannot read '" + path + "'");
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

void writeAtomically(const std::string& path, const std::string& text) {
    const fs::path target = fs::u8path(path);
    const fs::path tmp = tempPathFor(target);
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) fail("io", "cannot write '" + path + "'");
        out << text;
        out.close();
        if (!out) {
            std::error_code ec;
            fs::remove(tmp, ec);
            fail("io", "cannot write '" + path + "'");
        }
    }
    try {
        replaceFile(tmp, target);
    } catch (const std::exception& e) {
        fail("io", e.what());
    }
}

// A path stored relative to a groom file read from `oldDir`, as a file saved in `newDir` stores it
// (paths.h: relative when it can be). Variables and empty paths are kept.
std::string rebase(const std::string& stored, const std::string& oldDir, const std::string& newDir) {
    if (stored.empty() || stored.find('$') != std::string::npos || stored.find('%') != std::string::npos) return stored;
    fs::path p = fs::u8path(stored);
    if (p.is_relative()) {
        if (oldDir.empty()) return stored;
        p = fs::u8path(oldDir) / p;
    }
    return pathFromGroomFolder(p.lexically_normal().generic_u8string(), newDir);
}

std::string platformName() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

// ---- Sessions -----------------------------------------------------------------------------------


void applySearchPaths(Session& s) {
    std::vector<std::string> dirs = groomFileFolders(s.file);  // every host's (groom_file.h)
    s.groom->setPathResolver(dirs.empty() ? PathResolver{} : searchPathResolver(std::move(dirs)));
}

// The groom of a file (in groom space) into the session: what GroomScene sets up, but the scalp
// stays the host's to feed.
void adopt(Session& s, GroomFile file) {
    auto session = std::make_unique<GroomSession>(file.data);  // throws for a bad graph or guides
    if (!(file.framesPerSecond > 0.0)) file.framesPerSecond = 24.0;
    session->setFramesPerSecond(file.framesPerSecond);
    std::vector<std::string> notes;
#if GROOMLAB_HAS_ALEMBIC
    for (const auto& [node, ref] : file.simCaches) {
        if (ref.file.empty()) continue;
        try {
            session->setBakedSimulation(node, readSimulationCache(ref.file, ref.object, ref.stamp));
        } catch (const std::exception& e) {
            notes.push_back("the simulation bake of " + node + " did not open: " + e.what());
        }
    }
    std::unique_ptr<AlembicCurvesReader> guideCache;
    if (!file.guideCache.empty()) {
        try {
            guideCache = std::make_unique<AlembicCurvesReader>(file.guideCache.file, file.guideCache.object);
        } catch (const std::exception& e) {
            notes.push_back("the guide cache did not open: " + std::string(e.what()));
        }
    }
    s.guideCache = std::move(guideCache);
#endif
    if (!file.scalpCache.empty()) notes.push_back("the scalp cache is the host's to play: the helper evaluates the scalp it is given");
    const GroomData data = std::move(file.data);
    file.data = GroomData{};
    s.groom = std::move(session);
    adoptMaps(s, data);  // painted maps outlive the host's scalp (no color sets)
    resetTools(s);       // the stroke host was the old groom's
    adoptGroupDisplay(s, file);  // the file's guide group colors and hidden groups
    s.restGuides = nullptr;
    s.restMesh = nullptr;
    s.file = std::move(file);
    s.last = nullptr;
    s.evaluations = s.incrementals = 0;
    s.notes = std::move(notes);
    s.exports.clear();
    s.simJob.reset();
    applySearchPaths(s);
    applyScalpFrames(s);  // the host's scalp at other frames feeds the new groom's Simulate nodes
    applyCardBake(s);     // the file's card bake: the cards keep its atlas, the view its maps
}

GroomFile currentFile(const Session& s) {
    GroomFile file = s.file;
    file.data = s.groom->data();
    file.data.scalpHistory = nullptr;
    file.data.scaleReference = s.groom->scaleReference();  // in use: the first area measured when none was set
    file.framesPerSecond = s.groom->framesPerSecond();
    writeMaps(s, file);
    writeGroupDisplay(s, file);  // the guide groups' colors, the hidden ones (every host's .groom)
    return file;
}

// The time's inputs that come with the file (a guide cache's poses).
void feedTime(Session& s) {
#if GROOMLAB_HAS_ALEMBIC
    if (s.guideCache) {
        s.groom->setGuidePoses(std::make_shared<GuideSet>(guidesOfCurves(s.guideCache->at(s.seconds))));  // (groom.h)
    }
#else
    (void)s;
#endif
}

std::optional<double> scalpSize(const Session& s) {
    // At the size the params are at: the groom's 1x when it is scaled with its scalp.
    return paramScalpSize(s.groom->rawScalp().get(), s.groom->groomScale());
}

// The scalp's rest pose as a mesh (the scalp itself without one), kept while it stays the same.
MeshPtr restMeshOf(Session& s) {
    const MeshPtr& scalp = s.groom->rawScalp();
    if (!scalp || !scalp->hasRest()) return scalp;
    const std::uint64_t key = scalp->restPoseHash();
    if (!s.restMesh || s.restMeshKey != key) {
        s.restMesh = std::make_shared<const ScalpMesh>(scalp->restPose());
        s.restMeshKey = key;
    }
    return s.restMesh;
}

// The rest guides handed to the session, carried from the rest pose to the scalp as it is (the
// same guides, bit for bit, while the scalp is at rest).
void handRestGuides(Session& s) {
    if (!s.restGuides) return;
    const MeshPtr& scalp = s.groom->rawScalp();
    const MeshPtr rest = restMeshOf(s);
    GuidesPtr now = s.restGuides;
    if (scalp && rest && rest != scalp) now = carryGuidesBack(s.restGuides, *scalp, *rest);
    if (now != s.groom->data().guides) s.groom->setGuides(now->empty() ? GuidesPtr{} : now);
}

json spaceJson(const HostSpace& space) {
    return {{"upAxis", space.upAxis}, {"metersPerUnit", space.metersPerUnit}, {"centimetersPerUnit", space.scale()}};
}

json groomInfo(Session& s) {
    const GroomData& d = s.groom->data();
    json info;
    info["units"] = "cm";
    info["upAxis"] = "Y";
    info["fps"] = s.groom->framesPerSecond();
    if (const MeshPtr& scalp = s.groom->rawScalp()) {
        info["scalp"] = {{"points", scalp->pointCount()},
                         {"triangles", scalp->triangleCount()},
                         {"polygons", scalp->polygons().size()},
                         {"uvs", scalp->hasUVs()},
                         {"rest", scalp->hasRest()},
                         {"colorSets", scalp->colorSetNames()},
                         {"topology", scalpFingerprintText(scalp->topologyFingerprint())}};
    } else {
        info["scalp"] = nullptr;
    }
    info["flatGuides"] = d.guides ? d.guides->size() : 0;
    const auto stored = s.groom->storedHierarchy();
    info["hierarchyGuides"] = stored ? stored->guides().size() : 0;
    try {
        const GraphEdit edit(graphText(*s.groom));
        info["nodes"] = edit.nodeNames().size();
        info["output"] = edit.outputNode();
    } catch (const std::exception&) {
        info["nodes"] = 0;
    }
    info["followScalp"] = d.followScalp;
    if (!s.file.scalpCache.empty()) info["scalpCache"] = {{"file", s.file.scalpCache.file}, {"object", s.file.scalpCache.object}};
    if (!s.file.guideCache.empty()) info["guideCache"] = {{"file", s.file.guideCache.file}, {"object", s.file.guideCache.object}};
    info["source"] = s.file.source;
    info["notes"] = s.notes;
    std::vector<std::string> errors = s.groom->inputErrors();
    info["inputErrors"] = errors;
    return info;
}

// ---- The scalp ----------------------------------------------------------------------------------

// The mesh made of host polygons (fans from their first corner, as the C API makes them) in groom space.
std::shared_ptr<ScalpMesh> scalpFrom(const json& args, const HostSpace& space, BlockReader& blocks) {
    const std::vector<Vec3f> points = pointsToGroom(readArray<float>(need(args, "points"), "points", 3, blocks), space);
    const std::vector<std::int32_t> counts = readArray<std::int32_t>(need(args, "faceCounts"), "faceCounts", 1, blocks);
    const std::vector<std::int32_t> indices = readArray<std::int32_t>(need(args, "faceIndices"), "faceIndices", 1, blocks);
    std::size_t corners = 0, triangleCount = 0;
    for (std::size_t f = 0; f < counts.size(); ++f) {
        if (counts[f] < 3) fail("bad_request", "face " + std::to_string(f) + " has fewer than 3 corners");
        corners += static_cast<std::size_t>(counts[f]);
        triangleCount += static_cast<std::size_t>(counts[f]) - 2;
    }
    if (corners != indices.size()) {
        fail("bad_request", "the face counts add up to " + std::to_string(corners) + " corners, not the " +
                                std::to_string(indices.size()) + " face indices");
    }
    for (const std::int32_t i : indices) {
        if (i < 0 || static_cast<std::size_t>(i) >= points.size()) {
            fail("bad_request", "face index " + std::to_string(i) + " is not one of the " + std::to_string(points.size()) + " points");
        }
    }
    std::vector<float> uvs;
    if (args.contains("uvs") && !args["uvs"].is_null()) {
        uvs = readArray<float>(args["uvs"], "uvs", 2, blocks);
        if (uvs.size() != 2 * corners) fail("bad_request", "uvs must hold 2 floats per face corner (" + std::to_string(corners) + ")");
    }
    std::map<std::string, std::vector<float>> colorSets;
    if (args.contains("colorSets") && args["colorSets"].is_object()) {
        for (const auto& [name, value] : args["colorSets"].items()) {
            std::vector<float> c = readArray<float>(value, "colorSets", 4, blocks);
            if (c.size() != 4 * corners) fail("bad_request", "color set " + name + " must hold 4 floats per face corner");
            colorSets[name] = std::move(c);
        }
    }
    std::vector<ScalpMesh::Triangle> triangles;
    std::vector<ScalpMesh::UV> cornerUVs;
    std::map<std::string, std::vector<ScalpMesh::Color>> cornerColors;
    std::vector<std::int32_t> polygons;
    triangles.reserve(triangleCount);
    polygons.reserve(counts.size());
    std::size_t start = 0;
    auto corner = [&](std::size_t c) {
        if (!uvs.empty()) cornerUVs.push_back({uvs[2 * c], uvs[2 * c + 1]});
        for (const auto& [name, values] : colorSets) {
            cornerColors[name].push_back({values[4 * c], values[4 * c + 1], values[4 * c + 2], values[4 * c + 3]});
        }
    };
    for (const std::int32_t count : counts) {
        // Split as Maya splits it (retriangulate.h polygonTriangles: a quad across its shorter
        // diagonal), so Blender, Maya and the app meet the same triangles on one mesh.
        const auto n = static_cast<std::size_t>(count);
        std::vector<Vec3f> facePoints;
        for (std::size_t i = 0; i < n; ++i) facePoints.push_back(points[static_cast<std::size_t>(indices[start + i])]);
        for (const std::array<int, 3>& tri : polygonTriangles(facePoints)) {
            triangles.push_back({indices[start + static_cast<std::size_t>(tri[0])], indices[start + static_cast<std::size_t>(tri[1])],
                                 indices[start + static_cast<std::size_t>(tri[2])]});
            for (const int k : tri) corner(start + static_cast<std::size_t>(k));
        }
        polygons.push_back(static_cast<std::int32_t>(n - 2));
        start += n;
    }
    auto mesh = std::make_shared<ScalpMesh>(points, std::move(triangles));
    if (!cornerUVs.empty()) mesh->setCornerUVs(std::move(cornerUVs));
    for (auto& [name, colors] : cornerColors) mesh->setCornerColors(name, std::move(colors));
    mesh->setPolygons(std::move(polygons));
    if (args.contains("restPoints") && !args["restPoints"].is_null()) {
        std::vector<Vec3f> rest = pointsToGroom(readArray<float>(args["restPoints"], "restPoints", 3, blocks), space);
        if (rest.size() != points.size()) fail("bad_request", "restPoints must hold as many points as points");
        mesh->setRestPoints(std::move(rest));
    }
    return mesh;
}

// The scalp's polygons again (retriangulate.h polygonLoops: each polygon's corners from its
// triangles, whatever split they are), for a host building its mesh from a groom file. `exact`:
// every polygon came back as one face (else the triangles are the faces).
void scalpFaces(const ScalpMesh& m, std::vector<std::int32_t>& counts, std::vector<std::int32_t>& indices,
                std::vector<float>& uvs, bool& exact) {
    const auto& tris = m.triangles();
    const auto& cornerUVs = m.cornerUVs();
    const bool hasUVs = m.hasUVs();
    auto corner = [&](int vertex, std::size_t triangleCorner) {
        indices.push_back(vertex);
        if (hasUVs) {
            uvs.push_back(cornerUVs[triangleCorner][0]);
            uvs.push_back(cornerUVs[triangleCorner][1]);
        }
    };
    const PolygonLoops loops = polygonLoops(m);
    exact = !loops.vertices.empty() || m.polygons().empty();
    if (loops.vertices.empty()) {
        for (std::size_t t = 0; t < tris.size(); ++t) {
            counts.push_back(3);
            for (int c = 0; c < 3; ++c) corner(tris[t][static_cast<std::size_t>(c)], 3 * t + static_cast<std::size_t>(c));
        }
        return;
    }
    for (std::size_t f = 0; f < loops.vertices.size(); ++f) {
        counts.push_back(static_cast<std::int32_t>(loops.vertices[f].size()));
        for (std::size_t k = 0; k < loops.vertices[f].size(); ++k) {
            corner(loops.vertices[f][k], static_cast<std::size_t>(loops.corners[f][k]));
        }
    }
}

// ---- Guides -------------------------------------------------------------------------------------

// Points closer than this (centimeters) are the host's round trip of the same guide, not an edit:
// the guide keeps its stored points and root, bit for bit.
constexpr float kSameGuide = 1e-4f;

bool samePoints(const std::vector<Vec3f>& a, const std::vector<Vec3f>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::abs(a[i].x - b[i].x) > kSameGuide || std::abs(a[i].y - b[i].y) > kSameGuide ||
            std::abs(a[i].z - b[i].z) > kSameGuide) {
            return false;
        }
    }
    return true;
}

struct GuideCurves {
    std::vector<std::vector<Vec3f>> points;  // groom space
    std::vector<std::uint64_t> ids;          // 0: new
};

GuideCurves guideCurves(const json& args, const HostSpace& space, BlockReader& blocks) {
    const std::vector<float> xyz = readArray<float>(need(args, "points"), "points", 3, blocks);
    const std::vector<std::int32_t> counts = readArray<std::int32_t>(need(args, "counts"), "counts", 1, blocks);
    std::vector<std::uint64_t> ids;
    if (args.contains("ids") && !args["ids"].is_null()) {
        ids = readArray<std::uint64_t>(args["ids"], "ids", 1, blocks);
        if (ids.size() != counts.size()) fail("bad_request", "ids must hold one ID per curve");
    } else {
        ids.assign(counts.size(), 0);
    }
    std::size_t total = 0;
    for (const std::int32_t n : counts) {
        if (n < 2) fail("bad_request", "a guide needs 2 points or more");
        total += static_cast<std::size_t>(n);
    }
    if (total * 3 != xyz.size()) {
        fail("bad_request", "the counts add up to " + std::to_string(total) + " points, not the " + std::to_string(xyz.size() / 3) + " given");
    }
    GuideCurves c;
    c.ids = std::move(ids);
    std::size_t at = 0;
    for (const std::int32_t n : counts) {
        std::vector<Vec3f> pts(static_cast<std::size_t>(n));
        for (auto& p : pts) {
            p = space.toGroom(xyz[3 * at], xyz[3 * at + 1], xyz[3 * at + 2]);
            ++at;
        }
        c.points.push_back(std::move(pts));
    }
    std::set<std::uint64_t> seen;
    for (const std::uint64_t id : c.ids) {
        if (id != 0 && !seen.insert(id).second) fail("bad_request", "guide ID " + std::to_string(id) + " is given twice");
    }
    return c;
}

json setFlatGuides(Session& s, GuideCurves curves, bool atRest) {
    const GuidesPtr old = atRest && s.restGuides ? s.restGuides : s.groom->data().guides;
    std::map<std::uint64_t, const Guide*> before;
    std::uint64_t next = 1;
    if (old) {
        for (const Guide& g : old->guides()) {
            before[g.id] = &g;
            next = std::max(next, g.id + 1);
        }
    }
    for (const std::uint64_t id : curves.ids) next = std::max(next, id + 1);
    auto set = std::make_shared<GuideSet>();
    GuideSet fresh;  // the new and changed ones, rooted together
    std::vector<std::size_t> freshAt;
    json added = json::array();
    std::size_t changed = 0;
    for (std::size_t i = 0; i < curves.points.size(); ++i) {
        std::uint64_t id = curves.ids[i];
        if (id == 0) {
            id = next++;
            added.push_back({{"index", i}, {"id", id}});
        }
        const auto it = before.find(id);
        Guide& g = set->add(id, {});
        if (it != before.end() && samePoints(it->second->points, curves.points[i])) {
            g = *it->second;
            continue;
        }
        if (it != before.end()) {
            g.attributes = it->second->attributes;  // painted values stay with the guide
            for (const auto& [name, values] : it->second->pointAttributes) {
                if (values.size() == curves.points[i].size()) g.pointAttributes[name] = values;
            }
            ++changed;
        }
        g.points = curves.points[i];
        freshAt.push_back(i);
        fresh.add(id, g.points);
    }
    const MeshPtr scalp = atRest ? restMeshOf(s) : s.groom->rawScalp();
    if (scalp && !fresh.empty()) {
        fresh.orientAndRoot(*scalp);  // as Maya roots its guide curves (tip-first ones turned)
        for (std::size_t k = 0; k < freshAt.size(); ++k) {
            Guide& g = set->guides()[freshAt[k]];
            g.points = fresh.guides()[k].points;
            g.root = fresh.guides()[k].root;
        }
    }
    std::size_t removed = 0;
    for (const auto& [id, g] : before) {
        if (std::none_of(set->guides().begin(), set->guides().end(), [id = id](const Guide& n) { return n.id == id; })) ++removed;
    }
    bool same = old && changed == 0 && added.empty() && removed == 0 && old->size() == set->size();
    for (std::size_t i = 0; same && i < set->size(); ++i) same = old->guides()[i].id == set->guides()[i].id;
    if (atRest) {
        if (!same || !s.restGuides) {
            s.restGuides = set;
            handRestGuides(s);
        }
    } else {
        s.restGuides = nullptr;
        if (!same) s.groom->setGuides(set->empty() ? GuidesPtr{} : GuidesPtr(set));
    }
    return {{"pose", atRest ? "rest" : "now"}, {"target", "flat"}, {"guides", set->size()}, {"changed", changed}, {"added", added}, {"removed", removed}, {"updated", !same}};
}

json setHierarchyGuides(Session& s, GuideCurves curves, bool keepMissing, const std::string& groupName = "") {
    const auto stored = s.groom->storedHierarchy();
    GuideHierarchy h = stored ? *stored : GuideHierarchy();
    const HierarchyPtr rooted = s.groom->authoredHierarchy();  // the shapes get_guides gave
    const GuideHierarchy& shapes = rooted ? *rooted : h;
    std::set<GuideId> editable;
    for (const HierarchyGuide& g : shapes.guides()) {
        if (!g.followsParent()) editable.insert(g.id);
    }
    GroupId group = kNoGroup;
    if (!groupName.empty()) {
        // New guides join this group (a root group made when missing): curves drawn in the host as a
        // braid's paths or feathers' shafts (Maya's guides_from_curves group=).
        group = h.findGroup(groupName);
        if (group == kNoGroup) group = h.addGroup(groupName);
        else if (h.groupDepth(group) != 0) fail("bad_request", "'" + groupName + "' is a child group: add guides to a root group");
    }
    for (const GuideGroup& g : h.groups()) {
        if (group != kNoGroup) break;
        if (g.parent == kNoGroup) {
            group = g.id;
            break;
        }
    }
    json added = json::array();
    std::size_t changed = 0;
    std::set<GuideId> given;
    for (std::size_t i = 0; i < curves.points.size(); ++i) {
        const std::uint64_t id = curves.ids[i];
        if (id == 0 || !h.guide(id)) {
            if (group == kNoGroup) group = h.addGroup("guides");
            // A named group's guides take its own segments, as every host's Curves to Guides
            // (Maya's -fromCurves, guide_hierarchy.h addBakedGuides).
            const GuideId made = h.addGuide(group, groupName.empty() ? curves.points[i] : h.withGroupSegments(group, curves.points[i]),
                                            TubeProfile{}, id);
            added.push_back({{"index", i}, {"id", made}});
            given.insert(made);
            continue;
        }
        given.insert(id);
        const HierarchyGuide* was = shapes.guide(id);
        if (was && samePoints(was->points, curves.points[i])) continue;
        h.setPoints(id, curves.points[i]);
        ++changed;
    }
    std::vector<GuideId> gone;
    if (!keepMissing) {
        for (const GuideId id : editable) {
            if (!given.count(id) && h.guide(id)) gone.push_back(id);
        }
        if (!gone.empty()) h.removeGuides(gone);
    }
    const bool update = changed || !added.empty() || !gone.empty();
    if (update) s.groom->setHierarchyJson(h.toJson());
    return {{"target", "hierarchy"}, {"guides", given.size()}, {"changed", changed}, {"added", added}, {"removed", gone.size()},
            {"updated", update}};
}

// ---- Strands out --------------------------------------------------------------------------------

struct AttributeOut {
    std::string name;
    int scope = 0;  // 0 per strand, 1 per point
    int components = 1;
    const float* data = nullptr;
    bool length = false;  // a length (width): scaled into the host's units
};

json writeStrands(Session& s, const ViewResult& view, const json& args, bool groomSpace, json& result) {
    static const StrandSet kEmpty;
    const StrandSet& st = view.strands ? *view.strands : kEmpty;
    const std::size_t S = st.strandCount(), P = st.pointCount();

    // Which attributes: none by default, a list of names, or "all".
    bool all = false;
    std::set<std::string> wanted;
    if (args.contains("attributes")) {
        const json& a = args["attributes"];
        if (a.is_string() && a.get<std::string>() == "all") {
            all = true;
        } else if (a.is_array()) {
            for (const json& n : a) {
                if (!n.is_string()) fail("bad_request", "attributes must name attributes");
                wanted.insert(n.get<std::string>());
            }
        } else if (!a.is_null()) {
            fail("bad_request", "attributes must be a list of names or \"all\"");
        }
    }
    const bool derived = all || wanted.count("rootUV") || wanted.count("color") || wanted.count("pointColor");
    ExportView ev;
    if (derived) ev = describeExport(st, view.scalp.get(), kExportPointColors);

    std::vector<AttributeOut> attrs;
    json available = json::array();
    std::set<std::pair<std::string, int>> taken;
    auto offer = [&](const std::string& name, int scope, int components, const float* data, bool length = false) {
        if (!taken.insert({name, scope}).second) return;
        available.push_back({{"name", name}, {"scope", scope ? "point" : "strand"}, {"components", components}});
        if (data && (all || wanted.count(name))) attrs.push_back({name, scope, components, data, length});
    };
    for (const std::string& name : st.strandChannelNames()) {
        const std::vector<float>* v = st.strandChannel(name);
        if (v && v->size() == S) offer(name, 0, 1, v->data());
    }
    for (const std::string& name : st.pointChannelNames()) {
        const std::vector<float>* v = st.pointChannel(name);
        if (v && v->size() == P) offer(name, 1, 1, v->data());
    }
    if (derived) {
        if (ev.rootUVs.size() == S && S) offer("rootUV", 0, 2, ev.rootUVs.front().data());
        if (ev.colors.size() == S && S) {
            offer("color", 0, 3, ev.colors.front().data());
            // How the hair looks as one color (hair_color.h meanHairAppearance, every host's): the
            // add-on's material viewport color (Solid shading).
            const std::array<float, 3> look = meanHairAppearance(ev.colors.front().data(), S);
            result["appearance"] = {look[0], look[1], look[2]};
        }
        if (ev.pointColors.size() == P && P) offer("pointColor", 1, 3, ev.pointColors.front().data());
    } else {
        if (view.scalp && view.scalp->hasUVs()) offer("rootUV", 0, 2, nullptr);
        offer("color", 0, 3, nullptr);
    }
    // FeatherColor's underside color per point as one RGB attribute, underColor (its mix goes
    // as the point channel underMix): what the material's underside reads (shading.py).
    std::vector<float> underColors;
    std::array<const std::vector<float>*, 3> underRgb{};
    bool under = P > 0 && st.pointChannel(kUnderMixChannel) && st.pointChannel(kUnderMixChannel)->size() == P;
    for (int k = 0; k < 3; ++k) {
        underRgb[static_cast<std::size_t>(k)] = st.pointChannel(kUnderColorChannels[k]);
        under = under && underRgb[static_cast<std::size_t>(k)] && underRgb[static_cast<std::size_t>(k)]->size() == P;
    }
    if (under) {
        if (all || wanted.count("underColor")) {
            underColors.resize(P * 3);
            for (std::size_t i = 0; i < P; ++i) {
                for (std::size_t k = 0; k < 3; ++k) underColors[i * 3 + k] = (*underRgb[k])[i];
            }
        }
        offer("underColor", 1, 3, underColors.empty() ? nullptr : underColors.data());
    }
    // With FeatherColor's iridescence or underside: each strand's root normal (a feather's vane
    // normal, else the scalp's under the root, else its first segment's direction), the normal the
    // view's angle is taken from (Arnold's root_normal user data, arnold_curves.h setStrandData).
    std::vector<float> rootNormals;
    const std::vector<float>* iridescence = st.pointChannel(kIridescenceChannel);
    if (((iridescence && iridescence->size() == P) || under) && S) {
        if (all || wanted.count("rootNormal")) {
            rootNormals.resize(S * 3);
            const VaneNormals vanes(st);
            const ScalpMesh* scalp = view.scalp.get();
            for (std::size_t i = 0; i < S; ++i) {
                const Vec3f up = iridescenceRootNormal(st, i, scalp, vanes);  // every host's (color_patterns.h)
                if (groomSpace) {
                    rootNormals[i * 3] = up.x;
                    rootNormals[i * 3 + 1] = up.y;
                    rootNormals[i * 3 + 2] = up.z;
                } else {
                    s.space.directionToHost(up, &rootNormals[i * 3]);
                }
            }
        }
        offer("rootNormal", 0, 3, rootNormals.empty() ? nullptr : rootNormals.data());
    }
    for (const std::string& name : wanted) {
        if (!taken.count({name, 0}) && !taken.count({name, 1})) result["missingAttributes"].push_back(name);
    }

    const bool wide = P > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max());
    std::size_t bytes = Arena::reserve(P * 12) + Arena::reserve(S * 4) + Arena::reserve((S + 1) * (wide ? 8 : 4)) +
                        Arena::reserve(S * 8) + Arena::reserve(P * 4);
    for (const AttributeOut& a : attrs) bytes += Arena::reserve((a.scope ? P : S) * a.components * 4);
    s.strands.begin(bytes);

    json arrays;
    arrays["positions"] = putPoints(s.strands, st.positions(), s.space, groomSpace);
    std::vector<std::int32_t> counts(S);
    for (std::size_t i = 0; i < S; ++i) counts[i] = static_cast<std::int32_t>(st.strandPointCount(i));
    arrays["pointCounts"] = put(s.strands, counts.data(), S, 1);
    if (wide) {
        std::vector<std::int64_t> offsets(S + 1, 0);
        for (std::size_t i = 0; i < S; ++i) offsets[i] = static_cast<std::int64_t>(st.strandBegin(i));
        offsets[S] = static_cast<std::int64_t>(P);
        arrays["offsets"] = put(s.strands, offsets.data(), S + 1, 1);
    } else {
        std::vector<std::int32_t> offsets(S + 1, 0);
        for (std::size_t i = 0; i < S; ++i) offsets[i] = static_cast<std::int32_t>(st.strandBegin(i));
        offsets[S] = static_cast<std::int32_t>(P);
        arrays["offsets"] = put(s.strands, offsets.data(), S + 1, 1);
    }
    static_assert(sizeof(StrandId) == 8, "strand IDs go out as <u8");
    arrays["ids"] = put(s.strands, reinterpret_cast<const std::uint64_t*>(st.ids().data()), S, 1);
    if (st.widths().size() == P) {
        if (groomSpace) {
            arrays["widths"] = put(s.strands, st.widths().data(), P, 1);
        } else {
            std::vector<float> w(P);
            for (std::size_t i = 0; i < P; ++i) w[i] = s.space.lengthToHost(st.widths()[i]);
            arrays["widths"] = put(s.strands, w.data(), P, 1);
        }
    }
    json attributes = json::object();
    for (const AttributeOut& a : attrs) {
        json ref = put(s.strands, a.data, a.scope ? P : S, static_cast<std::size_t>(a.components));
        ref["scope"] = a.scope ? "point" : "strand";
        attributes[a.name] = ref;
    }
    arrays["attributes"] = attributes;
    result["attributesAvailable"] = available;
    result["viewDensity"] = view.density;
    result["strandCount"] = S;
    result["pointCount"] = P;
    return arrays;
}

bool sameTopology(const StrandsPtr& a, const StrandsPtr& b) {
    if (!a || !b) return false;
    if (a == b) return true;
    if (a->strandCount() != b->strandCount() || a->pointCount() != b->pointCount()) return false;
    return (&a->ids() == &b->ids() || a->ids() == b->ids()) && (&a->offsets() == &b->offsets() || a->offsets() == b->offsets());
}

// ---- Exports ------------------------------------------------------------------------------------

PrototypeLookup storedPrototypes(const Session& s) {
    return [&s](const std::string& name) -> const InstancePrototype* {
        const auto it = s.file.prototypes.find(name);
        return it != s.file.prototypes.end() && it->second.found ? &it->second : nullptr;
    };
}

// A Unity point count: a whole number (its range, Unity's 3 to 128 or 0, EngineExportOptions::problem).
std::size_t unityPoints(const json& args, const char* key) {
    const double v = optNumber(args, key, 0.0);
    if (v < 0.0 || v != std::floor(v)) fail("bad_request", std::string(key) + " must be a whole number, 0 or more");
    return static_cast<std::size_t>(v);
}

#if GROOMLAB_HAS_ALEMBIC
// The engine writer's options as Maya's export_unreal_groom and export_unity_strands take them
// (groomlab/game.py): groups ("auto", a channel, "" one object), shafts, a barb lod or density
// and width, Unreal's feather guides and iridescence as AO, Unity's scale and resampling.
EngineExportOptions engineOptions(const json& args, bool unreal) {
    EngineExportOptions e;
    e.engine = unreal ? EngineExportOptions::Engine::Unreal : EngineExportOptions::Engine::Unity;
    const std::string groups = optString(args, "groups", "auto");
    e.groups = groups == "auto" ? std::string(kGroupIdChannel) : groups;
    if (args.contains("shafts") && !args["shafts"].is_null()) e.shafts = optBool(args, "shafts", true);
    // A lighter groom for heavy shots: the barbs thinned to the lod's share (by ID), each kept one
    // wider by 1/sqrt(share) so the vanes keep their look (game.py UNREAL_LODS, _barb_lod).
    // (Every host's rule: engine_export.h setBarbLod.)
    std::optional<double> density, width;
    if (args.contains("barbDensity") && !args["barbDensity"].is_null()) density = optNumber(args, "barbDensity", 1.0);
    if (args.contains("barbWidthScale") && !args["barbWidthScale"].is_null()) width = optNumber(args, "barbWidthScale", 1.0);
    try {
        setBarbLod(e, optString(args, "lod", ""), density, width);
    } catch (const std::invalid_argument& error) {
        fail("bad_request", error.what());
    }
    if (unreal) {
        e.featherGuides = optBool(args, "featherGuides", false);
        e.iridescenceAo = optBool(args, "iridescenceAo", false);
        // From groom space (Y up, centimeters: Blender's (x, y, z) meters is (x, z, -y) times 100
        // times the unit scale) into Unreal's, (x, z, y): Blender's (x, -y, z) times 100 times the
        // unit scale, as Unreal's FBX importer brings in the scene's meshes from Blender's FBX.
        e.upAxis = "Y";
        e.centimetersPerUnit = 1.0;
    } else {
        e.scale = static_cast<float>(optNumber(args, "scale", 1.0));
        if (!(e.scale > 0.0f)) fail("bad_request", "scale must be above 0");
        e.pointsPerStrand = unityPoints(args, "pointsPerStrand");
        if (!e.groups.empty()) {
            e.barbPoints = unityPoints(args, "barbPoints");
            const double most = optNumber(args, "maxStrandsPerGroup", static_cast<double>(kUnityMaxStrandsPerGroup));
            if (most < 0.0) fail("bad_request", "maxStrandsPerGroup must be 0 (no limit) or more");
            e.maxStrandsPerGroup = static_cast<std::size_t>(most);
        } else if (optNumber(args, "barbPoints", 0.0) != 0.0) {
            fail("bad_request", "barbPoints needs groups (the barbs' own curves objects)");
        }
    }
    const std::string problem = e.problem();
    if (!problem.empty()) fail("bad_request", problem);
    return e;
}
#endif

std::unique_ptr<ExportJob> openExport(Session& s, const json& args) {
    std::string format = optString(args, "format", "alembic");
    const bool engine = format == "unrealGroom" || format == "unityStrands";
    if (format != "alembic" && format != "usd" && format != "scalesUsd" && format != "vrscene" && format != "guides" && !engine) {
        fail("bad_request", "format is alembic, usd, scalesUsd, vrscene, guides, unrealGroom, unityStrands, gltfCards, "
                            "unrealCards, unityCards, unityFeathers or scalesFbx");
    }
    // The scales: Maya's export_alembic / export_usd's `scales` ("Scales Instancer (USD)" is a USD
    // export with the scales as a PointInstancer of their plates).
    const std::string scales = optString(args, "scales", format == "scalesUsd" ? "instancer" : "mesh");
    if (format == "scalesUsd") format = "usd";
    auto job = std::make_unique<ExportJob>();
    job->format = format;
    job->path = needString(args, "path");
    job->fps = s.groom->framesPerSecond();
    const std::string name = exportObjectName(optString(args, "name", "groom"));  // every host's (export_view.h)
    const double start = optNumber(args, "startFrame", 1.0);
    const double step = optNumber(args, "step", 1.0);
    if (!(step > 0.0)) fail("bad_request", "step must be above 0");
    // Points added where a strand turns more than this many degrees, so a tight coil renders round
    // (export_view.h planCurveRefinement; 0 off): the strands' curves, never the guides.
    const double refineAngle = optNumber(args, "refineAngle", kDefaultRefineAngle);
    if (!(refineAngle >= 0.0)) fail("bad_request", "refineAngle must be 0 (off) or more");
    try {
        if (format == "usd") {
            UsdCurvesWriter::Options o;
            o.framesPerSecond = job->fps;
            o.metersPerUnit = 0.01;  // groom space: centimeters, Y up
            o.upAxis = "Y";
            o.comment = s.file.source.empty() ? std::string("GroomLab for Blender") : s.file.source;
            o.prototypes = storedPrototypes(s);
            if (scales == "mesh") {
                o.scales = UsdCurvesWriter::Options::Scales::Mesh;
            } else if (scales == "instancer") {
                o.scales = UsdCurvesWriter::Options::Scales::Instancer;
            } else if (scales == "both") {
                o.scales = UsdCurvesWriter::Options::Scales::Both;
            } else if (scales == "none") {
                o.scales = UsdCurvesWriter::Options::Scales::None;
            } else {
                fail("bad_request", "scales is mesh, instancer, both or none");
            }
            o.refineAngle = static_cast<float>(refineAngle);
            job->usd = std::make_unique<UsdCurvesWriter>(job->path, name, o);
        } else if (format == "vrscene") {
            VrsceneWriter::Options o;
            o.framesPerSecond = job->fps;
            o.metersPerUnit = 0.01;  // groom space: centimeters, Y up (the Node's transform the identity)
            o.upAxis = "Y";
            // units "scene": the strands in the scene's unit, still Y up (the add-on's V-Ray Scene
            // object turns them Z up: vray.py; V-Ray does not scale hair widths with a transform),
            // times `scale` (the scalp object's own scale, which that object's transform leaves out).
            const std::string units = optString(args, "units", "groom");
            if (units == "scene") {
                o.scale = 1.0 / s.space.scale();
                o.metersPerUnit = s.space.metersPerUnit;
            } else if (units != "groom") {
                fail("bad_request", "units is groom or scene");
            }
            const double scale = optNumber(args, "scale", 1.0);
            if (!(scale > 0.0)) fail("bad_request", "scale must be above 0");
            o.scale *= scale;
            o.comment = s.file.source.empty() ? std::string("GroomLab for Blender") : s.file.source;
            job->vrscene = std::make_unique<VrsceneWriter>(job->path, name, o);
        } else if (format == "guides") {
            // Export Guides for Simulation (Maya's groomLabExportAlembic -guideGroup): a guide group's
            // curves as the groom poses them each frame, each with its guide's ID as strandId, for
            // another package to simulate (a GuideCache node reads the result back).
#if GROOMLAB_HAS_ALEMBIC
            job->guideGroup = optString(args, "group", "*");  // "*": every guide the Guides node feeds
            if (job->guideGroup != "*") {
                const HierarchyPtr h = s.groom->hierarchy();
                if (!h || h->findGroup(job->guideGroup) == kNoGroup) fail("not_found", "no guide group named " + job->guideGroup);
            }
            AlembicCurvesWriter::Options guides;
            guides.refineAngle = 0.0f;  // the guides as they are: read back as a guide cache
            job->abc = std::make_unique<AlembicCurvesWriter>(job->path, name + "Guides", frameToSeconds(start, job->fps),
                                                             frameToSeconds(step, job->fps), guides);
#else
            fail("unsupported", "this helper was built without Alembic");
#endif
        } else if (engine) {
#if GROOMLAB_HAS_ALEMBIC
            job->unreal = format == "unrealGroom";
            EngineExportOptions options = engineOptions(args, job->unreal);
            options.refineAngle = static_cast<float>(refineAngle);
            job->engine = std::make_unique<EngineGroomWriter>(job->path, name, frameToSeconds(start, job->fps),
                                                              frameToSeconds(step, job->fps), options);
#else
            fail("unsupported", "this helper was built without Alembic");
#endif
        } else {
            if (scales != "mesh" && scales != "none") fail("bad_request", "scales is mesh or none (an instancer goes to USD)");
            job->withScales = scales == "mesh";
#if GROOMLAB_HAS_ALEMBIC
            AlembicCurvesWriter::Options curves;
            curves.refineAngle = static_cast<float>(refineAngle);
            job->abc = std::make_unique<AlembicCurvesWriter>(job->path, name, frameToSeconds(start, job->fps),
                                                             frameToSeconds(step, job->fps), curves);
#else
            fail("unsupported", "this helper was built without Alembic");
#endif
        }
    } catch (const RequestError&) {
        throw;
    } catch (const std::invalid_argument& e) {
        fail("bad_request", e.what());
    } catch (const std::exception& e) {
        fail("io", e.what());
    }
    return job;
}

std::size_t exportFrame(Session& s, ExportJob& job, double frame, float density) {
    if (frame <= job.lastFrame) fail("bad_request", "export frames must increase");
    s.seconds = frameToSeconds(frame, s.groom->framesPerSecond());
    feedTime(s);
#if GROOMLAB_HAS_ALEMBIC
    if (!job.guideGroup.empty()) {  // Export Guides for Simulation: the guides at this frame
        ViewRequest at;  // (the groom evaluated at the frame: its hierarchy posed on that scalp)
        at.time = s.seconds;
        at.wantBounds = false;
        s.groom->evaluate(at);
        StrandSet curves;
        try {
            // (posed, no shot sculpts: they apply on top of the simulated guides, GroomSession::simulationGuides)
            curves = groomlab::guideCurves(s.groom->simulationGuides(job.guideGroup));
            job.abc->writeFrame(curves);
        } catch (const std::exception& e) {
            fail("io", e.what());
        }
        job.lastFrame = frame;
        ++job.frames;
        return curves.strandCount();
    }
#endif
    ViewRequest request;
    request.density = density;
    request.time = s.seconds;
    request.wantBounds = false;
#if GROOMLAB_HAS_ALEMBIC
    request.gameExport = job.engine != nullptr;  // Unreal, Unity: no Output rootDepth
#endif
    const ViewResult& view = s.groom->evaluate(request);
    if (!view.strands) {
        fail("evaluation", view.errors.empty() ? std::string("the groom gave no strands") : view.errors.front());
    }
    const StrandSet& st = *view.strands;
    const MeshPtr scalp = view.scalp ? view.scalp : s.groom->rawScalp();
    bool scaled = job.withScales && st.instances() && st.instances()->hasMeshes();
#if GROOMLAB_HAS_ALEMBIC
    scaled = scaled && !job.engine;
#endif
    const auto scaleMesh = scaled ? job.scales.build(st, scalp, storedPrototypes(s)) : nullptr;
    try {
        if (job.usd) job.usd->writeFrame(frame, st, scalp.get(), scaleMesh.get());
        if (job.vrscene) {
            if (job.frames == 0) job.vrscene->setLobes(hairLobes(s.groom->hairLook()));  // HairColor's highlight
            job.vrscene->writeFrame(frame, st, scalp.get());
        }
#if GROOMLAB_HAS_ALEMBIC
        if (job.abc) job.abc->writeFrame(st, scalp.get(), scaleMesh.get());
        if (job.engine) {
            const StrandSet primaries = job.unreal ? primaryGuideCurves(view.hierarchy) : StrandSet{};
            job.engine->writeFrame(st, job.unreal ? &primaries : nullptr, scalp.get());
        }
#endif
    } catch (const std::invalid_argument& e) {
        fail("bad_request", e.what());
    } catch (const std::exception& e) {
        fail("io", e.what());
    }
    job.lastFrame = frame;
    ++job.frames;
    return st.strandCount();
}

// What an export wrote, as its close answers: the path and frames, and for an engine's groom the
// objects its first frame decided (Unity's curves objects, Unreal's groups: Maya's -report).
json closeExport(ExportJob& job) {
    json r = {{"path", job.path}, {"frames", job.frames}};
    try {
        if (job.usd) job.usd->close();
        if (job.vrscene) job.vrscene->close();
#if GROOMLAB_HAS_ALEMBIC
        if (job.abc) job.abc->close();
        if (job.engine) {
            job.engine->close();
            json objects = json::array();
            for (const EngineGroomWriter::Object& o : job.engine->objects()) {
                objects.push_back({{"object", o.path}, {"group", o.group}, {"groupId", o.groupId}, {"feathers", o.feathers},
                                   {"strands", o.strands}, {"pointsPerStrand", o.pointsPerStrand ? json(o.pointsPerStrand) : json()},
                                   {"minPoints", o.minPoints}, {"maxPoints", o.maxPoints}});
            }
            r["objects"] = objects;
        }
#endif
    } catch (const std::exception& e) {
        fail("io", e.what());
    }
    return r;
}

// ---- Presets ------------------------------------------------------------------------------------

std::string g_executableDir;

std::string shippedPresetDir() {
    std::error_code ec;
    if (!g_executableDir.empty()) {
        for (const fs::path& p : {fs::u8path(g_executableDir) / "presets", fs::u8path(g_executableDir) / ".." / "presets"}) {
            if (fs::is_directory(p, ec)) return p.lexically_normal().generic_u8string();
        }
    }
#ifdef GROOMLAB_SHIPPED_PRESETS
    if (fs::is_directory(fs::u8path(GROOMLAB_SHIPPED_PRESETS), ec)) return GROOMLAB_SHIPPED_PRESETS;
#endif
    return {};
}

std::vector<std::string> presetDirs() { return presetSearchDirs(presetUserDir(), shippedPresetDir()); }

// The compound nodes shipped with the helper (node_library.h): bin/nodes beside it (or one up),
// else the source tree's (a build tree's helper).
std::string shippedNodesDir() {
    std::error_code ec;
    if (!g_executableDir.empty()) {
        for (const fs::path& p : {fs::u8path(g_executableDir) / "nodes", fs::u8path(g_executableDir) / ".." / "nodes"}) {
            if (fs::is_directory(p, ec)) return p.lexically_normal().generic_u8string();
        }
    }
#ifdef GROOMLAB_SHIPPED_NODES
    if (fs::is_directory(fs::u8path(GROOMLAB_SHIPPED_NODES), ec)) return GROOMLAB_SHIPPED_NODES;
#endif
    return {};
}

// The brush alphas shipped with the helper (brush_alpha.h): bin/alphas beside it (or one up), else
// the source tree's (a build tree's helper).
std::string shippedAlphasDir() {
    std::error_code ec;
    if (!g_executableDir.empty()) {
        for (const fs::path& p : {fs::u8path(g_executableDir) / "alphas", fs::u8path(g_executableDir) / ".." / "alphas"}) {
            if (fs::is_directory(p, ec)) return p.lexically_normal().generic_u8string();
        }
    }
#ifdef GROOMLAB_SHIPPED_ALPHAS
    if (fs::is_directory(fs::u8path(GROOMLAB_SHIPPED_ALPHAS), ec)) return GROOMLAB_SHIPPED_ALPHAS;
#endif
    return {};
}

// A preset's file: by "path", else by "name" in the preset folders.
std::string presetFile(const json& args, std::string* stem) {
    std::string path = optString(args, "path", "");
    if (path.empty()) {
        const std::string name = needString(args, "name");
        path = presetPath(name, presetDirs());
        if (path.empty()) fail("not_found", "no preset named '" + name + "'");
    }
    if (stem) *stem = fs::u8path(path).stem().u8string();
    return path;
}

// A preset's graph in the session, fitted to its scalp, its control values set where the graph
// holds them (as every host applies one).
json applyPreset(Session& s, const json& args) {
    std::string stem;
    const std::string path = presetFile(args, &stem);
    // Every host's checks of a preset's text (presets.h presetFromText: a pasted look, a preset
    // file, a .groom's graph): what does not fit is refused, saying why, the graph left as it is.
    std::string text;
    try {
        text = presetFromText(readText(path));
    } catch (const std::invalid_argument& e) {
        fail("bad_request", e.what());
    }
    const std::optional<double> size = scalpSize(s);
    const std::string graph = completeGraphJson(applyPresetControlsToGraph(presetGraphJson(text, size), presetControlsJson(text, size)));
    s.groom->setGraphJson(graph);
    const json preset = json::parse(text, nullptr, false);
    double factor = 1.0;
    if (size && preset.is_object() && preset.contains("size") && preset["size"].is_number() && preset["size"].get<double>() > 0.0) {
        factor = *size / preset["size"].get<double>();
    }
    json missing = json::array();
    const MapCatalog& catalog = s.groom->data().maps;
    for (const PresetMap& m : presetRequiredMaps(text)) {
        if (!catalog.count(m.name) && !s.groom->scalpMaps().catalog().count(m.name)) {
            json entry = {{"name", m.name}, {"kind", m.kind}, {"value", m.value}};
            if (!m.color.empty()) entry["color"] = m.color;  // the add-on makes it a color map filled with this
            missing.push_back(std::move(entry));
        }
    }
    // The guide groups it reads (the add-on makes the missing ones, empty; "draw": its Draw tool
    // then draws into that group).
    json groups = json::array();
    for (const PresetGroup& g : presetRequiredGroups(text)) groups.push_back({{"name", g.name}, {"draw", g.draw}});
    return {{"preset", stem},
            {"fitFactor", factor},
            {"nodes", GraphEdit(graph).nodeNames().size()},
            {"missingMaps", missing},
            {"groups", groups}};
}

// ---- State --------------------------------------------------------------------------------------

std::string base64Encode(const std::string& bytes) {
    static const char* kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        const std::uint32_t v = (std::uint32_t(std::uint8_t(bytes[i])) << 16) | (std::uint32_t(std::uint8_t(bytes[i + 1])) << 8) |
                                std::uint32_t(std::uint8_t(bytes[i + 2]));
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    if (i < bytes.size()) {
        std::uint32_t v = std::uint32_t(std::uint8_t(bytes[i])) << 16;
        if (i + 1 < bytes.size()) v |= std::uint32_t(std::uint8_t(bytes[i + 1])) << 8;
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += i + 1 < bytes.size() ? kAlphabet[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

std::string base64Decode(const std::string& text) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string out;
    std::uint32_t acc = 0;
    int bits = 0;
    for (const char c : text) {
        if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
        const int v = value(c);
        if (v < 0) fail("bad_request", "a texture's png is not base64");
        acc = (acc << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((acc >> bits) & 0xFF);
        }
    }
    return out;
}

// The groom as a .groom text (groom space) with its texture maps' images: what the host keeps in
// its own file (a .blend) and set_state takes back.
json getState(Session& s, const json& args) {
    GroomFile file = currentFile(s);
    if (file.source.empty()) file.source = "Blender";
    // "scalp": true (the default), false, or "maps": only while maps painted on the scalp's
    // vertices live in its color sets (a host that feeds its own scalp keeps the state small:
    // the scalp as JSON is most of it on a dense mesh).
    bool keepScalp = true;
    if (args.contains("scalp") && args["scalp"].is_string() && args["scalp"].get<std::string>() == "maps") {
        keepScalp = false;
        for (const auto& [name, info] : file.data.maps) keepScalp = keepScalp || info.kind == "vertices";
    } else {
        keepScalp = optBool(args, "scalp", true);
    }
    if (!keepScalp) file.data.scalp = nullptr;
    json textures = json::array();
    if (optBool(args, "textures", true)) {
        for (const auto& [name, info] : file.data.maps) {
            if (info.kind != "texture" || info.texture.empty()) continue;
            const std::string full = resolveMapFile(s, info.texture);
            std::error_code ec;
            if (full.empty()) continue;
            if (!fs::is_regular_file(fs::u8path(full), ec)) {
                // A tile set (udim.h): each tile's PNG, by its number.
                if (!isUdimPath(full)) continue;
                const std::string pattern = udimPathFor(full);
                json tiles = json::array();
                for (const int tile : Texture(pattern).udimTiles()) {
                    tiles.push_back({{"tile", tile}, {"png", base64Encode(readText(udimTilePath(pattern, tile)))}});
                }
                if (!tiles.empty()) textures.push_back({{"name", name}, {"stored", info.texture}, {"tiles", tiles}});
                continue;
            }
            textures.push_back({{"name", name}, {"stored", info.texture}, {"png", base64Encode(readText(full))}});
        }
    }
    json r;
    r["format"] = "groomlab.groom";
    r["groom"] = groomFileToJson(file);
    r["textures"] = textures;
    r["tools"] = toolStateJson(s);
    if (optBool(args, "texts", false)) {
        // The stored inputs the tools edit, as the session holds them (tests, debugging).
        const GroomData& d = s.groom->data();
        r["texts"] = {{"guideData", d.hierarchyJson},
                      {"partData", d.partsJson},
                      {"flowData", d.flowJson},
                      {"correctiveData", d.correctivesJson},
                      {"scalpMaps", s.groom->scalpMapsJson()},
                      {"graph", d.graphJson},
                      {"sculptData", d.sculptsJson}};
    }
    return r;
}

// A state from getState back into the session: the groom as load_groom adopts a file (the
// session's scalp kept with `keepScalp`, as the host feeds its own). A texture map whose file is
// still on disk reads it there (the file wins: painted since, or edited outside); one whose file
// is gone (another machine, a temp folder cleaned) gets the state's image written into the maps
// folder (the same image already there is used as it is).
json setState(Session& s, const json& args) {
    const json& g = need(args, "groom");
    const std::string text = g.is_string() ? g.get<std::string>() : g.dump();
    GroomFile file = groomFileFromJson(text);
    if (file.units != "cm") fail("unsupported", "the state's units are " + file.units + "; GroomLab keeps grooms in centimeters");
    convertUpAxis(file, "Y");
    if (args.contains("textures") && args["textures"].is_array()) {
        const fs::path folder = fs::u8path(mapsFolderOf(s));
        for (const json& t : args["textures"]) {
            const std::string name = needString(t, "name");
            const auto it = file.data.maps.find(name);
            if (it == file.data.maps.end()) continue;
            std::error_code ec;
            const std::string stored = it->second.texture;
            if (!stored.empty() && fs::u8path(stored).is_absolute() && fileStamp(stored) != 0) continue;  // (a tile set: any tile)
            if (t.contains("tiles") && t["tiles"].is_array()) {
                // A tile set: its tiles written as <name>.<tile>.png in a free name's set, the map's
                // path the plain name (texture.h finds the set from it).
                fs::create_directories(folder, ec);
                const fs::path target = fs::u8path(freeFilePath((folder / (name + ".png")).generic_u8string()));  // (a file or a tile set: taken)
                const std::string pattern = udimPathFor(target.generic_u8string());
                for (const json& tile : t["tiles"]) {
                    writeAtomically(udimTilePath(pattern, tile.value("tile", kFirstUdimTile)), base64Decode(needString(tile, "png")));
                }
                it->second.texture = target.generic_u8string();
                continue;
            }
            const std::string bytes = base64Decode(needString(t, "png"));
            fs::create_directories(folder, ec);
            fs::path target = folder / (name + ".png");
            for (int k = 2; fs::exists(target, ec) && readText(target.u8string()) != bytes; ++k) {
                target = folder / (name + "_" + std::to_string(k) + ".png");
            }
            if (!fs::exists(target, ec)) writeAtomically(target.u8string(), bytes);
            it->second.texture = target.generic_u8string();
        }
    }
    const MeshPtr scalp = s.groom->rawScalp();
    const bool keepScalp = optBool(args, "keepScalp", true) && scalp;
    const double fps = s.groom->framesPerSecond();
    if (!(file.framesPerSecond > 0.0)) file.framesPerSecond = fps;
    adopt(s, std::move(file));
    if (keepScalp) s.groom->setScalp(scalp);
    if (args.contains("tools")) restoreToolState(s, args["tools"]);
    json info = groomInfo(s);
    info["space"] = spaceJson(s.space);
    return info;
}

// The sample meshes shipped with the helper (Maya's engine/assets/meshes, CC BY 4.0): bin/meshes
// beside it (or one up), else the source tree's (a build tree's helper).
std::string shippedMeshesDir() {
    std::error_code ec;
    if (!g_executableDir.empty()) {
        for (const fs::path& p : {fs::u8path(g_executableDir) / "meshes", fs::u8path(g_executableDir) / ".." / "meshes"}) {
            if (fs::is_directory(p, ec)) return p.lexically_normal().generic_u8string();
        }
    }
#ifdef GROOMLAB_SHIPPED_MESHES
    if (fs::is_directory(fs::u8path(GROOMLAB_SHIPPED_MESHES), ec)) return GROOMLAB_SHIPPED_MESHES;
#endif
    return {};
}

}  // namespace

// ---- Shared with pipeline.cpp ---------------------------------------------------------------------

MeshPtr hostMesh(const json& args, const HostSpace& space, BlockReader& blocks) { return scalpFrom(args, space, blocks); }
void feedSessionTime(Session& s) { feedTime(s); }
PrototypeLookup sessionPrototypes(const Session& s) { return storedPrototypes(s); }
void handSessionRestGuides(Session& s) { handRestGuides(s); }
std::string sampleMeshesDir() { return shippedMeshesDir(); }
GroomFile sessionGroomFile(const Session& s) { return currentFile(s); }
std::string shippedPresetsFolder() { return shippedPresetDir(); }

// ---- The helper ---------------------------------------------------------------------------------

void setExecutableDir(const std::string& dir) {
    g_executableDir = dir;
    setShippedNodeDir(shippedNodesDir());  // what "node:<id>" adds resolve through
    setShippedBrushAlphaDir(shippedAlphasDir());
}

Helper::Helper() = default;
Helper::~Helper() = default;

json Helper::malformed(const std::string& why) {
    return {{"id", nullptr}, {"ok", false}, {"error", {{"code", "bad_request"}, {"message", why}}}};
}

json Helper::handle(const json& request) {
    json id = nullptr;
    try {
        if (!request.is_object()) return malformed("a request is a JSON object");
        if (request.contains("id")) id = request["id"];
        const auto cmd = request.find("cmd");
        if (cmd == request.end() || !cmd->is_string()) fail("bad_request", "a request needs \"cmd\"");
        json result = run(cmd->get<std::string>(), request);
        return {{"id", id}, {"ok", true}, {"result", std::move(result)}};
    } catch (const RequestError& e) {
        return {{"id", id}, {"ok", false}, {"error", {{"code", e.code()}, {"message", e.what()}}}};
    } catch (const GraphError& e) {
        return {{"id", id}, {"ok", false}, {"error", {{"code", "graph"}, {"message", e.what()}}}};
    } catch (const GroomFileError& e) {
        return {{"id", id}, {"ok", false}, {"error", {{"code", "parse"}, {"message", e.what()}}}};
    } catch (const SchemaError& e) {
        return {{"id", id}, {"ok", false}, {"error", {{"code", "parse"}, {"message", e.what()}}}};
    } catch (const json::exception& e) {
        return {{"id", id}, {"ok", false}, {"error", {{"code", "bad_request"}, {"message", e.what()}}}};
    } catch (const std::invalid_argument& e) {
        return {{"id", id}, {"ok", false}, {"error", {{"code", "bad_request"}, {"message", e.what()}}}};
    } catch (const std::bad_alloc&) {
        return {{"id", id}, {"ok", false}, {"error", {{"code", "out_of_memory"}, {"message", "out of memory"}}}};
    } catch (const std::exception& e) {
        return {{"id", id}, {"ok", false}, {"error", {{"code", "internal"}, {"message", e.what()}}}};
    } catch (...) {
        return {{"id", id}, {"ok", false}, {"error", {{"code", "internal"}, {"message", "unknown exception"}}}};
    }
}

Session& Helper::session(const json& args) {
    const json& v = need(args, "session");
    if (!v.is_number_integer()) fail("bad_request", "\"session\" must be a session's number");
    const auto it = sessions_.find(v.get<int>());
    if (it == sessions_.end()) fail("no_session", "no session " + v.dump());
    Session& s = *it->second;
    // Inside a compound (the Graph Editor's, every request saying so: none, the whole graph).
    s.scope = args.contains("scope") && args["scope"].is_string() ? args["scope"].get<std::string>() : std::string();
    return s;
}

// What changes a groom's hair: refused while it follows its asset in the library (groom_link.h).
// (Not what brings it there: load_groom, set_state, set_graph, a transfer that is part of it.)
bool changesHair(const std::string& cmd, const json& args) {
    static const std::set<std::string> kEdits = {
        "set_param", "edit_graph", "apply_preset", "insert_preset", "set_script", "import_alembic_curves", "bake_to_guides", "stroke_begin",
        "place_scales_begin", "guides_edit", "guides_preview", "guide_segments", "tube_set", "tube_scale", "tube_smooth", "tube_fill", "tube_braid",
        "tube_level_add", "tube_level_remove", "root_edit", "root_subdivide", "density_map", "length_edit", "part_add", "part_remove",
        "parts_clear", "parts_mirror", "flow_clear", "flow_mirror", "map_create", "map_remove", "map_for_param", "map_rename", "map_convert",
        "map_set_channels", "map_fill", "map_import", "map_relink", "corrective_new", "corrective_set", "corrective_rename", "corrective_move",
        "corrective_delete", "corrective_clear_keys", "sculpt_clear"};
    return kEdits.count(cmd) > 0 || (cmd == "transfer" && !optBool(args, "fresh", false) && !optBool(args, "snapMarkers", false));
}

json Helper::run(const std::string& cmd, const json& args) {
    if (args.contains("session") && changesHair(cmd, args)) {
        if (const std::string why = linkRefusal(session(args)); !why.empty()) fail("linked", why);
    }
    BlockReader blocks;

    // ---- The process ----
    if (cmd == "hello") {
        if (args.contains("protocol") && args["protocol"].is_number_integer() && args["protocol"].get<int>() != kProtocolVersion) {
            fail("protocol", "the helper speaks protocol " + std::to_string(kProtocolVersion) + ", not " + args["protocol"].dump() +
                                 ": install the GroomLab helper that comes with this add-on");
        }
        json r;
        r["protocol"] = kProtocolVersion;
        r["helper"] = "groomlab-helper";
        r["version"] = kVersionString;
        r["versionNumbers"] = {kVersionMajor, kVersionMinor, kVersionPatch};
        r["platform"] = platformName();
#ifdef _WIN32
        r["sharedMemory"] = "windows";
#else
        r["sharedMemory"] = "posix";
#endif
        r["alembic"] = static_cast<bool>(GROOMLAB_HAS_ALEMBIC);
        r["groomSpace"] = {{"upAxis", "Y"}, {"units", "cm"}};
        // What this helper offers beyond protocol 1's first commands, each with its own version
        // (raised when its commands change in a way an add-on must know): GroomLab's own tools
        // (new_groom, tool_*, stroke_*, select, guides_edit, maps, undo, display), the state, card
        // maps, authoring and the pipeline (game exports, simulation, meshes, transfer: pipeline.cpp).
        r["features"] = {{"tools", kToolsVersion}, {"state", 1}, {"cardMaps", 1}, {"authoring", 1}, {"pipeline", 1}, {"photos", 1}, {"library", 1}};
        return r;
    }
    if (cmd == "ping") return {{"pong", true}};
    if (cmd == "shutdown") {
        done_ = true;
        sessions_.clear();
        return {{"bye", true}};
    }

    // ---- Sessions ----
    if (cmd == "new_session") {
        auto s = std::make_unique<Session>(nextSession_);
        if (args.contains("space") && args["space"].is_object()) {
            const json& sp = args["space"];
            s->space = HostSpace::make(optString(sp, "upAxis", "Z"), optNumber(sp, "metersPerUnit", 1.0));
        }
        const double fps = optNumber(args, "fps", 24.0);
        if (!(fps > 0.0)) fail("bad_request", "fps must be above 0");
        s->groom->setFramesPerSecond(fps);
        s->file.framesPerSecond = fps;
        const int id = nextSession_++;
        json r = {{"session", id}, {"space", spaceJson(s->space)}};
        sessions_[id] = std::move(s);
        return r;
    }
    if (cmd == "close_session") {
        Session& s = session(args);
        sessions_.erase(s.id);
        return {{"closed", true}};
    }
    if (cmd == "set_options") {
        Session& s = session(args);
        if (args.contains("followScalp") && !args["followScalp"].is_null()) {
            if (!args["followScalp"].is_boolean()) fail("bad_request", "followScalp is true or false");
            s.groom->setFollowScalp(args["followScalp"].get<bool>());
        }
        if (args.contains("mapsDir") && !args["mapsDir"].is_null()) s.mapsDir = optString(args, "mapsDir", "");
        if (args.contains("link")) s.file.link = optString(args, "link", "");  // the library asset it follows (groom_link.h)
        return {{"followScalp", s.groom->followScalp()}, {"mapsDir", mapsFolderOf(s)}};
    }
    // Find Missing Files and the File Path Editor's checks, every host's (asset_files.h): the
    // graph's file params by label, a graph with some pointed elsewhere, which files are there, and
    // the files of a folder that stored paths name.
    auto graphArg = [](const json& a) {
        const json& g = need(a, "graph");
        return g.is_string() ? g.get<std::string>() : g.dump();
    };
    // Why a param cannot be keyed ("" when it can): the core's rule, every host's (graph_controls.h).
    if (cmd == "not_keyable") {
        Session& s = session(args);
        try {
            return {{"why", notKeyable(GraphEdit(graphText(*s.groom)), needString(args, "node"), needString(args, "param"))}};
        } catch (const GraphError& e) {
            fail("not_found", e.what());
        }
    }
    if (cmd == "tube_shape_symmetric") {  // a cross-section editor's Mirror turned on, every host's (tube.h)
        std::vector<SectionPoint> points;
        for (const json& p : need(args, "points")) {
            if (p.is_array() && p.size() >= 2) points.push_back({p[0].get<float>(), p[1].get<float>()});
        }
        json out = json::array();
        for (const SectionPoint& p : mirroredSectionPoints(points)) out.push_back({p.u, p.v});
        return {{"points", out}};
    }
    if (cmd == "preset_from_text") {
        try {
            // `paste`: a groom's whole graph pasted (every host's Paste Graph: the graph whole,
            // network paths taken out, "removed" saying which).
            if (optBool(args, "paste", false)) {
                const PastedGraph pasted = pastedGraphFromText(needString(args, "text"));
                return {{"preset", json::parse(pasted.presetJson)}, {"removed", pasted.removed}};
            }
            return {{"preset", json::parse(presetFromText(needString(args, "text")))}};
        } catch (const std::invalid_argument& e) {
            fail("bad_request", e.what());
        }
    }
    if (cmd == "make_preset") {
        // The size presets record: a session's (paramScalpSize: the groom's 1x, every host's), else "size".
        const double size = args.contains("session") ? scalpSize(session(args)).value_or(0.0) : optNumber(args, "size", 0.0);
        const json controls = args.value("controls", json::object());
        return {{"text", makePresetJson(graphArg(args), size > 0.0 ? std::optional<double>(size) : std::nullopt, optString(args, "title", ""),
                                        optString(args, "description", ""), optString(args, "category", ""),
                                        controls.is_object() && !controls.empty() ? controls.dump() : std::string())}};
    }
    if (cmd == "compound_inner_params") {
        const json definition = args.value("definition", json::object());
        return {{"inner", json::parse(compoundInnerParamsJson(definition.is_string() ? definition.get<std::string>() : definition.dump()))}};
    }
    if (cmd == "setting_targets") {
        Session& s = session(args);
        return json::parse(settingTargetsJson(graphText(*s.groom)));
    }
    if (cmd == "graph_map_names") {
        json out = json::array();
        for (const auto& [name, how] : graphMapNames(graphArg(args))) out.push_back({{"name", name}, {"how", how}});
        return {{"maps", out}};
    }
    if (cmd == "file_safe_name") return {{"name", fileSafeName(optString(args, "text", ""))}};
    // Copy Guides and the groups guides can go to (guide_hierarchy.h, every host's).
    if (cmd == "guides_copy" || cmd == "guides_groups_beside") {
        Session& s = session(args);
        const auto h = s.groom->storedHierarchy();
        if (!h) return cmd == "guides_copy" ? json{{"text", ""}} : json{{"groups", json::array()}};
        std::vector<GuideId> ids;
        for (const json& id : args.value("ids", json::array())) ids.push_back(id.get<GuideId>());
        if (cmd == "guides_copy") return {{"text", h->copyGuidesJson(ids)}};
        json groups = json::array();
        for (const GroupId g : h->groupsBeside(ids)) groups.push_back(h->group(g)->name);
        return {{"groups", groups}};
    }
    // An Instance node's Object(s) text (instances.h) and Color by Channel's source (display.h).
    if (cmd == "prototype_text") {
        return {{"text", instancePrototypeText(args.value("names", std::vector<std::string>{}))}};
    }
    if (cmd == "node_color_source") {
        return {{"source", nodeColorSource(optString(args, "channel", ""), optString(args, "node", ""))}};
    }
    if (cmd == "graph_file_params") {
        json out = json::array();
        for (const auto& [label, path] : graphFileParams(graphArg(args))) out.push_back({{"label", label}, {"path", path}});
        return {{"params", out}};
    }
    if (cmd == "with_graph_file_params") {
        const std::map<std::string, std::string> paths = args.value("paths", json::object()).get<std::map<std::string, std::string>>();
        return {{"graph", json::parse(withGraphFileParams(graphArg(args), paths))}};
    }
    if (cmd == "starter_look") {  // the first-groom card's look step, every host's (presets.h)
        Session& s = session(args);
        std::vector<std::string> types;
        for (const json& t : args.value("lookTypes", json::array())) {
            if (t.is_string()) types.push_back(t.get<std::string>());
        }
        return {{"look", starterLookGiven(graphText(*s.groom), types)}};
    }
    if (cmd == "follow_groom_file") {  // Save As: the scene's own groom file, every host's (asset_files.h)
        const FollowedGroomFile f = followSceneGroomFile(needString(args, "file"), needString(args, "old"), needString(args, "new"));
        return {{"path", f.path}, {"copied", f.copied}, {"renamed", f.renamed}};
    }
    if (cmd == "collect_file") {  // a file copied into a folder, every host's (asset_files.h collectFile)
        return {{"path", collectFile(needString(args, "path"), needString(args, "folder"))}};
    }
    if (cmd == "files_there") {
        json out = json::array();
        for (const json& p : args.value("paths", json::array())) out.push_back(p.is_string() && fileThere(p.get<std::string>()));
        return {{"there", out}};
    }
    if (cmd == "files_match") {
        const FileIndex index = indexFolder(needString(args, "folder"), optBool(args, "recursive", true));
        json out = json::array();
        for (const json& p : args.value("stored", json::array())) {
            std::vector<std::string> candidates;
            const std::string found = p.is_string() ? matchMissingFile(index, p.get<std::string>(), &candidates) : std::string();
            out.push_back({{"found", found}, {"candidates", candidates}});
        }
        return {{"matches", out}};
    }
    if (cmd == "files_follow") {
        // Save As (Maya's follow_scene_files): the files the groom names come along into the new
        // file's folders. `oldBase`/`newBase` the folders relative paths resolve against,
        // `oldRoot`/`newRoot` the files' asset folders (<base>/groomlab/<name>), `extraRoots`
        // [[from, to]] where an untitled file's went; the session's temp Simulate folder into the
        // new caches. The graph's files, the Simulate bakes, the card bake, the caches; not an
        // undo step (texture maps: maps_move_to).
        Session& s = session(args);
        const std::string newRoot = needString(args, "newRoot");
        std::vector<std::pair<std::string, std::string>> extra;
        if (args.contains("extraRoots") && args["extraRoots"].is_array()) {
            for (const json& pair : args["extraRoots"]) {
                if (pair.is_array() && pair.size() == 2 && pair[0].is_string() && pair[1].is_string()) extra.emplace_back(pair[0], pair[1]);
            }
        }
        std::error_code ec;
        extra.emplace_back((fs::temp_directory_path(ec) / blockName("s" + std::to_string(s.id) + "sim", 0)).generic_u8string(), newRoot + "/caches");
        FileFollower f(optString(args, "oldBase", ""), optString(args, "oldRoot", ""), needString(args, "newBase"), newRoot, extra);
        bool graphMoved = false;
        const std::string graph = followGraphFiles(graphText(*s.groom), [&](const std::string& p) { return f.follow(p); }, &graphMoved);
        if (graphMoved) s.groom->setGraphJson(graph);
        GroomFile& file = s.file;
        for (auto& [node, ref] : file.simCaches) ref.file = f.follow(ref.file);
        file.guideCache.file = f.follow(file.guideCache.file);
        file.driverCache.file = f.follow(file.driverCache.file);  // (a driver cache a file names goes along too)
        file.scalpCache.file = f.follow(file.scalpCache.file);
        if (!file.cardBake.prefix.empty()) {
            std::vector<std::string> suffixes = cardBakeSuffixes();
            suffixes.push_back("Preview.png");
            file.cardBake.prefix = f.followPrefix(file.cardBake.prefix, suffixes);
        }
        return {{"copied", f.copied()}, {"warnings", f.warnings()}, {"graphChanged", graphMoved}};
    }
    if (cmd == "set_space") {
        Session& s = session(args);
        s.space = HostSpace::make(optString(args, "upAxis", "Z"), optNumber(args, "metersPerUnit", 1.0));
        return {{"space", spaceJson(s.space)}};
    }

    // ---- Groom files ----
    if (cmd == "groom_file_names") {
        // The grooms of a file, in its order (a file holds one groom or several: groom_file.h).
        std::error_code ec;
        const std::string path = fs::absolute(fs::u8path(needString(args, "path")), ec).u8string();
        if (!fs::is_regular_file(fs::u8path(path), ec)) fail("io", "no groom file '" + path + "'");
        const std::vector<GroomFile> grooms = readGroomFiles(path);
        json names = json::array();
        for (const GroomFile& g : grooms) names.push_back(g.name);
        json out = {{"grooms", names}};
        // `name`: that groom's index, every host's (groom_package.h groomIndex; -1 none).
        if (args.contains("name") && args["name"].is_string()) out["index"] = groomIndex(grooms, args["name"].get<std::string>());
        return out;
    }
    if (cmd == "load_groom") {
        Session& s = session(args);
        std::error_code ec;
        const std::string path = fs::absolute(fs::u8path(needString(args, "path")), ec).u8string();
        if (!fs::is_regular_file(fs::u8path(path), ec)) fail("io", "no groom file '" + path + "'");
        // Every host's reader (groom_package.h readGroomForHost): checked, in groom space (Y up: the
        // host's axis is turned at the boundary), a card bake beside the file taken.
        std::vector<std::string> grooms;
        std::string fileAxis;
        // (A file that does not read, another unit: GroomFileError, "parse"; an index past its grooms: a bad request.)
        GroomFile file;
        try {
            file = readGroomForHost(path, static_cast<int>(optNumber(args, "index", 0.0)), "Y", &grooms, &fileAxis);
        } catch (const std::invalid_argument& e) {
            fail("bad_request", e.what());
        }
        const json names = grooms;
        const std::string name = file.name;
        const std::string link = file.link;
        const std::string braidTubes = file.braidTubes;
        const bool scalpMapShaded = file.scalpMapShaded;
        // Keyed controls ({name: [[frame, value], ...]}): the add-on keys its ctl_ properties from
        // them (Blender's keys then give the values each frame, set_controls).
        json controlKeys = json::object();
        for (const auto& [control, keys] : file.controlKeys) {
            json list = json::array();
            for (const auto& [frame, value] : keys) list.push_back(json::array({frame, value}));
            controlKeys[control] = std::move(list);
        }
        adopt(s, std::move(file));
        s.seconds = 0.0;
        json info = groomInfo(s);
        info["fileUpAxis"] = fileAxis;
        info["space"] = spaceJson(s.space);
        info["name"] = name;
        info["grooms"] = names;  // every groom's name, in the file's order
        info["braidTubes"] = braidTubes;  // Show Tubes' nodes, as saved (the add-on keeps them)
        info["link"] = link;  // the library asset it follows (groom_link.h)
        info["scalpMapShaded"] = scalpMapShaded;  // the scalp's map lit (issue #179), as saved
        info["controlKeys"] = std::move(controlKeys);
        return info;
    }
    if (cmd == "save_groom") {
        Session& s = session(args);
        const std::string path = needString(args, "path");
        const std::string axis = optString(args, "upAxis", "Y");
        if (axis != "Y" && axis != "Z") fail("bad_request", "upAxis is \"Y\" or \"Z\"");
        std::error_code ec;
        const fs::path target = fs::absolute(fs::u8path(path), ec);
        const std::string newDir = target.parent_path().generic_u8string();
        const std::string oldDir = s.file.directory;
        // The file written by the core's writer (groom_package.h, every host's): the groom under
        // `name` in the file of named grooms (with `merge`, beside its other grooms), the files it
        // owns copied into the file's own folder (groomlab/<file>/<kind>/<groom>), every path
        // relative to the file.
        GroomFile file = currentFile(s);  // (its paths as the session reads them: from oldDir)
        file.directory = oldDir;
        file.name = optString(args, "name", "");
        if (args.contains("braidTubes")) file.braidTubes = optString(args, "braidTubes", "");  // Show Tubes' nodes (the add-on's)
        if (args.contains("link")) file.link = optString(args, "link", "");  // the library asset it follows (the add-on's)
        if (args.contains("scalpMapShaded")) file.scalpMapShaded = optBool(args, "scalpMapShaded", false);  // (issue #179)
        // Keyed controls, as the add-on's ctl_ properties' keys have them ({name: [[frame, value], ...]}).
        if (args.contains("controlKeys")) {
            const json& keyed = args["controlKeys"];
            if (!keyed.is_object()) fail("bad_request", "controlKeys is {name: [[frame, value], ...]}");
            file.controlKeys.clear();
            for (const auto& [control, list] : keyed.items()) {
                ControlKeys keys;
                for (const json& k : list.is_array() ? list : json::array()) {
                    if (!k.is_array() || k.size() != 2 || !k[0].is_number() || !k[1].is_number()) {
                        fail("bad_request", "controlKeys is {name: [[frame, value], ...]}");
                    }
                    setControlKey(keys, k[0].get<double>(), k[1].get<double>());
                }
                if (!keys.empty()) file.controlKeys[control] = std::move(keys);
            }
        }
        if (file.source.empty()) file.source = "Blender";
        if (axis == "Z") convertUpAxis(file, "Z");
        GroomWriteOptions options;
        options.merge = optBool(args, "merge", false);
        GroomWriteReport report;
        try {
            report = writeGroomsToFile(target.u8string(), {file}, options);
        } catch (const std::exception& e) {
            fail("io", e.what());
        }
        // The session goes on reading its files where they are, from the new folder.
        GroomFile& f = s.file;
        f.scalpCache.file = rebase(f.scalpCache.file, oldDir, newDir);
        f.guideCache.file = rebase(f.guideCache.file, oldDir, newDir);
        f.driverCache.file = rebase(f.driverCache.file, oldDir, newDir);
        f.cardBake.prefix = rebase(f.cardBake.prefix, oldDir, newDir);
        for (auto& [node, ref] : f.simCaches) ref.file = rebase(ref.file, oldDir, newDir);
        // The graph's relative paths (texture maps, ImportCurves) still resolve where they did: the
        // folder it was read from becomes a search path of the file (after its own folder).
        if (!oldDir.empty() && fs::path(fs::u8path(oldDir)).lexically_normal() != fs::path(fs::u8path(newDir)).lexically_normal() &&
            std::find(f.searchPaths.begin(), f.searchPaths.end(), oldDir) == f.searchPaths.end()) {
            f.searchPaths.push_back(oldDir);
        }
        if (f.source.empty()) f.source = file.source;
        f.directory = newDir;
        applySearchPaths(s);
        return {{"path", target.generic_u8string()}, {"upAxis", axis}, {"units", "cm"}, {"copied", report.copied},
                {"warnings", report.warnings}};
    }
    if (cmd == "groom_info") {
        Session& s = session(args);
        json info = groomInfo(s);
        info["space"] = spaceJson(s.space);
        return info;
    }

    // ---- The scalp ----
    if (cmd == "set_scalp") {
        Session& s = session(args);
        std::shared_ptr<ScalpMesh> mesh = scalpFrom(args, s.space, blocks);
        const MeshPtr before = s.groom->rawScalp();
        // The groom's own polygons split otherwise (a groom made before the hosts split quads
        // alike, a file of another host's split): kept on its own triangles, its roots as they were.
        if (before) {
            if (auto same = withTrianglesOf(*mesh, *before)) mesh = std::move(same);
        }
        // Match render: the Catmull-Clark levels of the Subdivision Surface modifiers ending the
        // scalp's stack (the add-on's subdivision_of), which the Scalp node refines it by.
        mesh->setRenderSubdivision(std::clamp(static_cast<int>(optNumber(args, "subdivision", 0.0)), 0, kMaxSubdivisionLevels),
                                   optString(args, "subdivisionFrom", ""));
        const std::uint64_t topology = mesh->topologyFingerprint();
        const std::size_t points = mesh->pointCount(), triangles = mesh->triangleCount();
        s.groom->setScalp(std::move(mesh));
        // Flat guides keep their roots (a face and its barycentrics) while the scalp keeps its
        // triangles; on other triangles they are rooted again, as Maya roots its guide curves.
        const MeshPtr& now = s.groom->rawScalp();
        std::size_t rerooted = 0;
        const bool otherTriangles = now && (!before || before->topologyHash() != now->topologyHash());
        if (s.restGuides) {
            if (otherTriangles && !s.restGuides->empty()) {
                auto guides = std::make_shared<GuideSet>(*s.restGuides);
                guides->rootOnMesh(*restMeshOf(s));
                rerooted = guides->size();
                s.restGuides = guides;
            }
            handRestGuides(s);
        } else if (const GuidesPtr flat = s.groom->data().guides; flat && !flat->empty() && otherTriangles) {
            auto guides = std::make_shared<GuideSet>(*flat);
            guides->rootOnMesh(*now);
            rerooted = guides->size();
            s.groom->setGuides(guides);
        }
        const std::uint64_t made = s.groom->data().scalpFingerprint;
        return {{"points", points}, {"triangles", triangles}, {"topology", scalpFingerprintText(topology)},
                {"matchesGroom", made == 0 || made == topology}, {"guidesRerooted", rerooted}};
    }
    if (cmd == "update_scalp") {
        Session& s = session(args);
        const MeshPtr& scalp = s.groom->rawScalp();
        if (!scalp) fail("state", "the session has no scalp: set_scalp first");
        std::vector<Vec3f> points = pointsToGroom(readArray<float>(need(args, "points"), "points", 3, blocks), s.space);
        if (points.size() != scalp->pointCount()) {
            fail("bad_request", "the scalp has " + std::to_string(scalp->pointCount()) + " points, not " + std::to_string(points.size()));
        }
        if (args.contains("restPoints") && !args["restPoints"].is_null()) {
            const std::vector<Vec3f> rest = pointsToGroom(readArray<float>(args["restPoints"], "restPoints", 3, blocks), s.space);
            if (rest.size() != points.size()) fail("bad_request", "restPoints must hold as many points as points");
            s.groom->updateScalpPoints(std::move(points), &rest);
        } else {
            s.groom->updateScalpPoints(std::move(points));
        }
        handRestGuides(s);  // guides kept at rest follow the scalp
        return {{"points", s.groom->rawScalp()->pointCount()}};
    }
    if (cmd == "get_scalp") {
        Session& s = session(args);
        // The scalp, or one of the groom's other scalps by `name` (a file's "scalps": Add > Scalp's).
        const std::string which = optString(args, "name", "");
        MeshPtr scalp = which.empty() ? s.groom->rawScalp() : nullptr;
        for (const auto& [name, mesh] : s.groom->data().scalps) {
            if (!which.empty() && name == which) scalp = mesh;
        }
        if (!scalp) return {{"scalp", nullptr}};
        const bool groom = optString(args, "space", "host") == "groom";
        std::vector<std::int32_t> counts, indices;
        std::vector<float> uvs;
        bool exact = true;
        scalpFaces(*scalp, counts, indices, uvs, exact);
        const std::size_t n = scalp->pointCount();
        s.scalp.begin(Arena::reserve(n * 12) * 2 + Arena::reserve(counts.size() * 4) + Arena::reserve(indices.size() * 4) +
                      Arena::reserve(uvs.size() * 4));
        json arrays;
        arrays["points"] = putPoints(s.scalp, scalp->points(), s.space, groom);
        arrays["faceCounts"] = put(s.scalp, counts.data(), counts.size(), 1);
        arrays["faceIndices"] = put(s.scalp, indices.data(), indices.size(), 1);
        if (!uvs.empty()) arrays["uvs"] = put(s.scalp, uvs.data(), uvs.size() / 2, 2);
        if (scalp->hasRest()) arrays["restPoints"] = putPoints(s.scalp, scalp->restPoints(), s.space, groom);
        return {{"scalp", {{"points", n}, {"faces", counts.size()}, {"triangles", scalp->triangleCount()}, {"facesExact", exact},
                           {"colorSets", scalp->colorSetNames()}, {"topology", scalpFingerprintText(scalp->topologyFingerprint())}}},
                {"arrays", arrays}};
    }

    // ---- Guides ----
    if (cmd == "get_guides") {
        Session& s = session(args);
        std::string source = optString(args, "source", "auto");
        const GuidesPtr flat = s.groom->data().guides;
        const auto stored = s.groom->storedHierarchy();
        if (source == "auto") source = flat && !flat->empty() ? "flat" : stored && !stored->guides().empty() ? "hierarchy" : "flat";
        if (source != "flat" && source != "hierarchy") fail("bad_request", "source is \"auto\", \"flat\" or \"hierarchy\"");
        const bool groom = optString(args, "space", "host") == "groom";
        std::vector<std::uint64_t> ids;
        std::vector<std::int32_t> counts;
        std::vector<Vec3f> points;
        json groups = json::array();  // a hierarchy guide's group, by name (Guides to Curves)
        auto take = [&](std::uint64_t id, const std::vector<Vec3f>& p) {
            ids.push_back(id);
            counts.push_back(static_cast<std::int32_t>(p.size()));
            points.insert(points.end(), p.begin(), p.end());
        };
        const std::string pose = optString(args, "pose", "now");
        if (pose != "now" && pose != "rest") fail("bad_request", "pose is \"now\" or \"rest\"");
        if (source == "flat") {
            const GuidesPtr given = pose == "rest" && s.restGuides ? s.restGuides : flat;
            if (given) {
                for (const Guide& g : given->guides()) take(g.id, g.points);
            }
        } else if (stored) {
            const HierarchyPtr rooted = s.groom->authoredHierarchy();
            const GuideHierarchy& h = rooted ? *rooted : *stored;
            for (const HierarchyGuide& g : h.guides()) {
                if (g.followsParent()) continue;
                take(g.id, g.points);
                const GuideGroup* group = h.group(g.group);
                groups.push_back(group ? group->name : std::string());
            }
        }
        s.guides.begin(Arena::reserve(points.size() * 12) + Arena::reserve(counts.size() * 4) + Arena::reserve(ids.size() * 8));
        json arrays;
        arrays["points"] = putPoints(s.guides, points, s.space, groom);
        arrays["counts"] = put(s.guides, counts.data(), counts.size(), 1);
        arrays["ids"] = put(s.guides, ids.data(), ids.size(), 1);
        json out = {{"source", source}, {"pose", source == "flat" && pose == "rest" && s.restGuides ? "rest" : "now"},
                    {"guides", ids.size()}, {"points", points.size()}, {"arrays", arrays}};
        if (source == "hierarchy") out["groups"] = groups;
        return out;
    }
    if (cmd == "set_guides") {
        Session& s = session(args);
        GuideCurves curves = guideCurves(args, s.space, blocks);
        std::string target = optString(args, "target", "auto");
        if (target == "auto") {
            const GuidesPtr flat = s.groom->data().guides;
            const auto stored = s.groom->storedHierarchy();
            target = stored && !stored->guides().empty() && !(flat && !flat->empty()) ? "hierarchy" : "flat";
        }
        const std::string pose = optString(args, "pose", "now");
        if (pose != "now" && pose != "rest") fail("bad_request", "pose is \"now\" or \"rest\"");
        if (target == "flat") return setFlatGuides(s, std::move(curves), pose == "rest");
        if (target == "hierarchy") {
            return setHierarchyGuides(s, std::move(curves), optBool(args, "keepMissing", false), optString(args, "group", ""));
        }
        fail("bad_request", "target is \"auto\", \"flat\" or \"hierarchy\"");
    }

    // ---- Time and evaluation ----
    if (cmd == "set_time") {
        Session& s = session(args);
        if (args.contains("fps") && !args["fps"].is_null()) {
            const double fps = optNumber(args, "fps", 24.0);
            if (!(fps > 0.0)) fail("bad_request", "fps must be above 0");
            if (fps != s.groom->framesPerSecond()) {
                s.groom->setFramesPerSecond(fps);
                s.file.framesPerSecond = fps;
            }
        }
        const double fps = s.groom->framesPerSecond();
        if (args.contains("frame") && !args["frame"].is_null()) {
            s.seconds = frameToSeconds(optNumber(args, "frame", 1.0), fps);  // every host's rule (frame_time.h)
        } else {
            s.seconds = optNumber(args, "seconds", s.seconds);
        }
        return {{"seconds", s.seconds}, {"frame", secondsToFrame(s.seconds, fps)}, {"fps", fps}};
    }
    if (cmd == "evaluate") {
        Session& s = session(args);
        const std::string mode = optString(args, "mode", "preview");
        if (mode != "preview" && mode != "render") fail("bad_request", "mode is \"preview\" or \"render\"");
        const std::string space = optString(args, "space", "host");
        if (space != "host" && space != "groom") fail("bad_request", "space is \"host\" or \"groom\"");
        ViewRequest request;
        request.viewport = mode == "preview";  // renderOnly nodes off in the preview, viewportOnly ones in renders
        if (mode == "preview") {
            request.density = static_cast<float>(optNumber(args, "density", 1.0));
            request.pointBudget = optNumber(args, "pointBudget", 0.0);
            request.viewNode = optString(args, "viewNode", "");
            request.braidTubes = optString(args, "braidTubes", "");  // Show Tubes' nodes (ViewRequest::braidTubes)
            // While a stroke is live the strands step back to this fraction (the app's 0.35), so
            // each dab evaluates fast; the evaluation after the stroke has every strand again.
            request.sculptDensity = static_cast<float>(optNumber(args, "sculptDensity", 1.0));
            if (!(request.sculptDensity >= 0.0f && request.sculptDensity <= 1.0f)) fail("bad_request", "sculptDensity must be 0 (auto) to 1");
            // ... and each strand carries at most this many segments (0: all of them).
            const double segments = optNumber(args, "sculptSegments", kSculptSegments);
            if (!(segments >= 0.0 && segments <= 1024.0)) fail("bad_request", "sculptSegments must be between 0 and 1024");
            request.sculptSegments = static_cast<int>(segments);
            if (!(request.density >= 0.0f && request.density <= 1.0f)) fail("bad_request", "density must be between 0 and 1");
            if (request.pointBudget < 0.0) fail("bad_request", "pointBudget must be 0 or more");
        }
        request.time = s.seconds;
        request.wantBounds = optBool(args, "bounds", false);
        const auto t0 = std::chrono::steady_clock::now();
        feedTime(s);
        const ViewResult& view = s.groom->evaluate(request);
        const double evalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        json r;
        json arrays = writeStrands(s, view, args, space == "groom", r);
        r["arrays"] = std::move(arrays);
        r["space"] = space;
        r["seconds"] = s.seconds;
        r["errors"] = view.errors;
        json messages = json::array();
        for (const SessionMessage& m : view.messages) messages.push_back({{"text", m.text}, {"error", m.error}});
        r["messages"] = messages;
        json notes = json::object();
        for (const auto& [node, note] : s.groom->nodeNotes()) notes[node] = note;
        r["notes"] = notes;
        // What changed since the last answer: the add-on keeps its curves when the topology is the same.
        r["serial"] = view.strandsSerial;
        r["changesBase"] = view.changesBase;
        r["changedStrands"] = view.strandsChanges && !view.strandsChanges->all ? json(view.strandsChanges->strands.size()) : json(nullptr);
        r["sameTopology"] = sameTopology(s.last, view.strands);
        const std::size_t evaluations = s.groom->evaluationCount(), incrementals = s.groom->incrementalCount();
        r["nodesEvaluated"] = evaluations >= s.evaluations ? evaluations - s.evaluations : evaluations;
        r["nodesIncremental"] = incrementals >= s.incrementals ? incrementals - s.incrementals : incrementals;
        s.evaluations = evaluations;
        s.incrementals = incrementals;
        s.last = view.strands;
        if (request.wantBounds && view.bounds.valid) {
            float lo[3], hi[3];
            s.space.toHost(view.bounds.lo, lo);
            s.space.toHost(view.bounds.hi, hi);
            r["bounds"] = {{"lo", {std::min(lo[0], hi[0]), std::min(lo[1], hi[1]), std::min(lo[2], hi[2])}},
                           {"hi", {std::max(lo[0], hi[0]), std::max(lo[1], hi[1]), std::max(lo[2], hi[2])}}};
        }
        r["milliseconds"] = evalMs;
        r["following"] = s.groom->following();
        // A viewed Scatter: its roots, drawn as dots by the overlay (display), no hair curves.
        r["viewedRoots"] = view.viewedRoots;
        r["look"] = json::parse(s.groom->hairLookJson());
        return r;
    }
    if (cmd == "stats") {
        Session& s = session(args);
        return json::parse(s.groom->stats().toJson());
    }
    if (cmd == "node_status") {
        Session& s = session(args);
        json notes = json::object();
        for (const auto& [node, note] : s.groom->nodeNotes()) notes[node] = note;
        json times = json::object();
        for (const auto& [node, ms] : s.groom->nodeTimes()) times[node] = ms;
        // Each node's channels in its last result, per strand and per point (Color by Channel).
        const GroomStats stats = s.groom->stats();
        json channels = json::object();
        for (const auto& [node, names] : stats.channels) channels[node] = stats.colorChannels(node);
        for (const auto& [node, names] : stats.pointChannels) channels[node] = stats.colorChannels(node);
        return {{"notes", notes}, {"times", times}, {"errors", s.groom->last().errors}, {"inputErrors", s.groom->inputErrors()},
                {"graphError", s.groom->graphError()}, {"colorChannels", channels}};
    }

    // ---- The graph ----
    if (cmd == "operator_specs") return {{"operators", operatorSpecs()}};
    if (cmd == "shortcuts") {
        // Every host's keys in one table (shortcuts.h): the rows Blender's tool has.
        json rows = json::array();
        for (const Shortcut& r : shortcutsFor(kShortcutBlender)) {
            rows.push_back({{"id", r.id}, {"context", r.context}, {"keys", r.keys}, {"action", r.action}});
        }
        return {{"shortcuts", rows}};
    }
    if (cmd == "default_graph") return {{"graph", json::parse(defaultGraphJson())}};
    if (cmd == "get_graph") {
        Session& s = session(args);
        if (s.scope.empty()) return {{"graph", parseGraph(*s.groom)}};
        // Inside a compound: its graph (Input nodes, inner nodes, output, "exposed"), as Maya's ScopedModel.
        return {{"graph", json::parse(viewGraphText(s))}, {"scope", s.scope}};
    }
    if (cmd == "graph_problems") {
        // What would stop the groom from evaluating, as every host's editor says it (graph_edit.h
        // GraphEdit::problems; Maya's GraphModel.validate and unused_problems): "problems" of the nodes
        // the output is made from and the graph's own, "unused" of the other nodes (warnings).
        Session& s = session(args);
        const GraphEdit edit(viewGraphText(s));
        return {{"problems", edit.problems(true)}, {"unused", edit.problems(false)}, {"feeding", edit.feedingOutput()}};
    }
    if (cmd == "graph_layout") {
        // The auto layout every host uses for a graph without positions and for Tidy Layout
        // (graph_inserts.h layoutPositions; Maya's GraphModel.auto_layout): "positions" {node: [x, y]}
        // of the graph given here ("graph": the add-on asks for the one it is about to draw), no session.
        if (!args.contains("graph") || !args["graph"].is_object()) fail("bad_request", "graph is the graph's JSON object");
        json positions = json::object();
        for (const auto& [node, at] : layoutPositions(GraphEdit(args["graph"].dump()))) positions[node] = {at.first, at.second};
        return {{"positions", positions}};
    }
    if (cmd == "prune_pins") {
        // The pins of a graph given here ("connections", "pins": {points, routes}) that hold, in order
        // (graph_pins.h prunePins: every host's rules); oneFeed (true): only the routes a reroute, a
        // pin with one input, can draw. No session: the add-on asks for the links its tree shows.
        json g = {{"connections", args.contains("connections") ? args["connections"] : json::array()}};
        if (args.contains("pins") && args["pins"].is_object()) g["pins"] = args["pins"];
        prunePins(g, optBool(args, "oneFeed", true));
        return {{"pins", g.contains("pins") ? g["pins"] : json()}};
    }
    if (cmd == "feather_groups") {
        // The feather designs' groom groups ({name: id}) and the guide groups growing one feather
        // per guide (graph_inserts.h): Maya's feather_groups and feather_guide_groups.
        Session& s = session(args);
        const GraphEdit edit(graphText(*s.groom));
        return {{"groups", featherGroups(edit)}, {"guideGroups", featherGuideGroups(edit)}};
    }
    if (cmd == "feather_designs") {
        // The Feather Designer (issue 178): the graph's Grow Feathers nodes and node `node`'s
        // designs (the first node's without one) with their drawn shapes (graph_inserts.h).
        Session& s = session(args);
        const GraphEdit edit(graphText(*s.groom));
        const std::vector<std::string> nodes = featherDesignsNodes(edit);
        std::string node = optString(args, "node", "");
        if (std::find(nodes.begin(), nodes.end(), node) == nodes.end()) node = nodes.empty() ? std::string() : nodes.front();
        json designs = json::array();
        FeatherDesignsSettings settings;
        if (!node.empty()) {
            for (const FeatherDesignSlot& d : featherDesignsIn(edit, node, &settings)) {
                designs.push_back({{"name", d.name}, {"id", d.id}, {"weight", d.weight}, {"params", d.params},
                                   {"mapParam", designMapParam(d.id)}, {"shape", featherShapeOf(d.params)}});
            }
        }
        json growers = json::object();  // {Feather Design node: the Grow Feathers node it is wired into}
        for (const std::string& grow : nodes) {
            for (const FeatherDesignSlot& d : featherDesignsIn(edit, grow)) growers[d.name] = grow;
        }
        return {{"nodes", nodes}, {"node", node.empty() ? json() : json(node)}, {"designs", designs}, {"growers", growers},
                {"pickBy", node.empty() ? std::string() : settings.pickBy},
                {"shaftLength", node.empty() ? 1.0 : featherShaftLength(edit, node, scalpSize(s).value_or(0.0))}};
    }
    if (cmd == "feather_canvas") {
        // The Feather Designer's canvas (feather_designer.h), every host's: what a press hits, one
        // edit of a drawn shape (its text, "" none), a design grown flat, a shape traced. Places are
        // [along, x], x signed (+ the right vane).
        const std::string op = needString(args, "op");
        const std::string text = optString(args, "shape", "");
        FeatherShape shape;
        try {
            shape = featherShapeFromJson(text);
        } catch (const std::runtime_error& e) {
            fail("bad_request", std::string("not a feather shape: ") + e.what());
        }
        auto place = [&](const char* key) {
            const json& v = need(args, key);
            if (!v.is_array() || v.size() < 2 || !v[0].is_number() || !v[1].is_number()) fail("bad_request", std::string(key) + " is [along, x]");
            return CanvasPoint{v[0].get<float>(), v[1].get<float>()};
        };
        auto num = [&](const char* key) { return static_cast<float>(optNumber(args, key, 0.0)); };
        auto whole = [&](const char* key) { return static_cast<int>(std::lround(optNumber(args, key, 0.0))); };
        auto textOf = [](const FeatherShape& sh) { return sh.empty() ? std::string() : featherShapeToJson(sh); };
        if (op == "hit") {
            static const char* kParts[] = {"none", "outline_point", "outline_span", "flow_point", "notch", "down"};
            const FeatherHit hit = featherShapeHit(shape, place("at"), num("reach"));
            return {{"part", kParts[static_cast<int>(hit.part)]}, {"side", hit.side}, {"index", hit.index}, {"point", hit.point},
                    {"share", hit.share}};
        }
        if (op == "outline") {
            json out = json::array();
            const FeatherOutline outline(shape.outline(whole("side") < 0 ? -1 : 1));
            for (const FeatherPoint& p : outline.curve()) out.push_back({p[0], p[1]});
            return {{"points", out}};
        }
        if (op == "flow_curves") {  // each flow line's smooth curve, (along, out) from the shaft
            json out = json::array();
            for (const FeatherFlow& line : shape.flow) {
                json curve = json::array();
                for (const FeatherPoint& p : featherFlowCurve(line)) curve.push_back({p[0], p[1]});
                out.push_back(std::move(curve));
            }
            return {{"curves", out}};
        }
        if (op == "outline_point") {
            const FeatherPoint p = FeatherOutline(shape.outline(whole("side") < 0 ? -1 : 1)).pointAt(num("share"));
            return {{"point", {p[0], p[1]}}};
        }
        if (op == "outline_share") return {{"share", featherOutlineShare(shape, whole("side"), place("at"))}};
        if (op == "mirrored") return {{"mirrored", featherShapeMirrored(shape)}};
        if (op == "starter") return {{"shape", textOf(starterFeatherShape())}};
        if (op == "controls") {  // a standard design's controls, part by part ([] a graph of its own)
            const std::string params = needString(args, "params");
            json out = json::array();
            if (isStandardFeatherDesign(params)) {
                auto orNull = [](const std::optional<double>& v) { return v ? json(*v) : json(); };
                for (const FeatherDesignControl& c : featherDesignControls(params, optNumber(args, "length", 0.0))) {
                    out.push_back({{"group", c.group}, {"name", c.name}, {"label", c.label}, {"description", c.description},
                                   {"kind", c.kind}, {"unit", c.unit}, {"value", json::parse(c.value)}, {"choices", c.choices},
                                   {"min", orNull(c.min)}, {"max", orNull(c.max)}, {"soft_min", orNull(c.softMin)},
                                   {"soft_max", orNull(c.softMax)}});
                }
            }
            return {{"controls", out}};
        }
        if (op == "preview") {
            // (With control and value: as the design would grow with that control at that value, a
            // drag's barbs.)
            std::string params = needString(args, "params");
            if (args.contains("control")) params = withFeatherDesignValue(params, needString(args, "control"), need(args, "value").dump());
            const FeatherPreview preview =
                featherDesignPreview(params, text.empty() ? std::nullopt : std::optional<std::string>(text), num("length") > 0.0f ? num("length") : 1.0f);
            static const char* kKinds[] = {"barb", "down", "shaft"};
            json lines = json::array(), kinds = json::array(), colors = json::array();
            for (std::size_t i = 0; i < preview.lines.size(); ++i) {
                json line = json::array();
                for (const CanvasPoint& q : preview.lines[i]) line.push_back({q[0], q[1]});
                lines.push_back(std::move(line));
                kinds.push_back(kKinds[static_cast<int>(preview.kinds[i])]);
            }
            for (const auto& c : preview.colors) {
                json strand = json::array();
                for (const auto& rgb : c) strand.push_back({rgb[0], rgb[1], rgb[2]});
                colors.push_back(std::move(strand));
            }
            return {{"lines", lines}, {"kinds", kinds}, {"colors", colors}, {"error", preview.error}};
        }
        if (op == "trace") {
            const FeatherPreview preview = featherDesignPreview(needString(args, "params"), std::nullopt, num("length") > 0.0f ? num("length") : 1.0f);
            return {{"shape", textOf(traceFeatherShape(preview, args.contains("handles") ? whole("handles") : 4))}};
        }
        // The edits: the shape's new text, the index made (-1 none), whether it changed.
        int made = -1;
        bool changed = true;
        if (op == "move_outline_point") {
            moveFeatherOutlinePoint(shape, whole("side"), whole("index"), place("to"));
        } else if (op == "add_outline_point") {
            made = addFeatherOutlinePoint(shape, whole("side"), place("at"));
        } else if (op == "remove_outline_point") {
            changed = removeFeatherOutlinePoint(shape, whole("side"), whole("index"));
        } else if (op == "add_flow_line") {
            std::vector<CanvasPoint> stroke;
            for (const json& q : need(args, "stroke")) {
                if (q.is_array() && q.size() >= 2) stroke.push_back({q[0].get<float>(), q[1].get<float>()});
            }
            made = addFeatherFlowLine(shape, stroke);
            changed = made >= 0;
        } else if (op == "move_flow_point") {
            moveFeatherFlowPoint(shape, whole("line"), whole("point"), place("to"));
        } else if (op == "remove_flow_line") {
            removeFeatherFlowLine(shape, whole("line"));
        } else if (op == "add_notch") {
            made = addFeatherNotch(shape, whole("side"), num("share"));
        } else if (op == "move_notch") {
            moveFeatherNotch(shape, whole("notch"), num("share"));
        } else if (op == "set_notch_width") {
            setFeatherNotchWidth(shape, whole("notch"), num("width"));
        } else if (op == "remove_notch") {
            removeFeatherNotch(shape, whole("notch"));
        } else if (op == "set_down") {
            setFeatherDown(shape, num("along"));
        } else if (op == "set_mirrored") {
            setFeatherShapeMirrored(shape, optBool(args, "mirrored", true));
        } else {
            fail("bad_request", "no feather canvas op '" + op + "'");
        }
        return {{"shape", textOf(shape)}, {"made", made}, {"changed", changed}};
    }
    if (cmd == "graph_channels") {
        // The attributes per node as the graph is set (attributes.h), the guide layers as the
        // guides' painted maps.
        Session& s = session(args);
        std::vector<std::string> guideMaps;
        if (const HierarchyPtr h = s.groom->authoredHierarchy()) guideMaps = h->attributeNames();
        return {{"channels", json::parse(graphChannelsJson(parseGraph(*s.groom).dump(), guideMaps))}};
    }
    if (cmd == "set_graph") {
        Session& s = session(args);
        const json& g = need(args, "graph");
        const std::string text = g.is_string() ? g.get<std::string>() : g.dump();
        s.groom->setGraphJson(text);  // GraphError for a bad graph: the session keeps its own
        return {{"nodes", GraphEdit(graphText(*s.groom)).nodeNames().size()}};
    }
    if (cmd == "clump_colors") {
        // Clump Colors (issue #77): each Clump's own color source ("<channel>@<node>") and the
        // Clumps a clump color `source` shows (GraphEdit::clumpColored).
        Session& s = session(args);
        const GraphEdit edit(viewGraphText(s));
        const std::string source = optString(args, "source", "");
        json sources = json::object(), lit = json::array();
        for (const std::string& name : edit.nodeNames()) {
            if (edit.nodeType(name) != "Clump" && edit.nodeType(name) != "Interpolate") continue;
            sources[name] = edit.clumpColorSource(name);
            if (edit.clumpColored(name, source)) lit.push_back(name);
        }
        return {{"sources", sources}, {"lit", lit}};
    }
    if (cmd == "braid_tubes") {
        // Show Tubes (the core's rules, graph_edit.h): the Braid nodes showing their section tubes
        // (`shown`: names, one a line) after a rename (`old`, `new`: renamedBraidTubes), a click on a
        // node's button (`toggle`: GraphEdit::braidTubesToggled) and, with `keep`, without the names
        // that have no button now (braidTubesKept); the nodes lit, and those with the button
        // (`offered`: Braids, and nodes giving guides: braidTubesOffered).
        Session& s = session(args);
        const GraphEdit edit(viewGraphText(s));
        std::string shown = optString(args, "shown", "");
        if (args.contains("old") && args.contains("new")) shown = renamedBraidTubes(shown, needString(args, "old"), needString(args, "new"));
        if (args.contains("toggle")) shown = edit.braidTubesToggled(needString(args, "toggle"), shown);
        if (optBool(args, "keep", false)) shown = edit.braidTubesKept(shown);
        json lit = json::array();
        for (const std::string& name : braidTubeNames(shown)) {
            if (edit.braidTubesShown(name, shown)) lit.push_back(name);
        }
        json offered = json::array();
        for (const std::string& name : edit.nodeNames()) {
            if (edit.braidTubesOffered(name)) offered.push_back(name);
        }
        return {{"shown", shown}, {"lit", lit}, {"offered", offered}};
    }
    if (cmd == "map_color_sets") {
        // The groom's vertex maps as color attributes of its scalp mesh (the core's
        // vertexMapColorSets, issue #113): {hash, vertices, sets: [{name, rgba}]} (r g b a per
        // vertex of the cage), the sets left out when `have` is the maps' hash already.
        Session& s = session(args);
        const std::string hash = std::to_string(s.groom->scalpMaps().hash());
        json out = {{"hash", hash}};
        if (optString(args, "have", "") == hash) return out;
        const MeshPtr cage = s.groom->cageScalp();
        json sets = json::array();
        if (cage && cage->pointCount() > 0) {
            for (const MeshColorSet& set : vertexMapColorSets(s.groom->scalpMaps(), {{"scalp", cage->pointCount()}})) {
                sets.push_back({{"name", set.name}, {"rgba", set.rgba}});
            }
        }
        out["vertices"] = cage ? cage->pointCount() : 0;
        out["sets"] = std::move(sets);
        return out;
    }
    if (cmd == "graph_nodes") {
        // What each node of the groom's graph is to the editors (the core's rules, graph_edit.h): its
        // outputs' types as connected (outputTypes), View Up to Here (viewable), Bake Node to Guides
        // (bakeable), Show Tubes (braidTubesOffered; Show Guides, an eye: braidTubesAsGuides), Show on
        // Scalp (scalpViewOffered).
        // Also what its own params make of its panel (param_conditions.h, every host's): its actions'
        // states (nodeParamStates: scales.placed, mesh.udim, mesh.udimFull), a list label's text
        // (labels: paramListLabel, Scales' share of each prototype by its name), To Mesh's next UDIM
        // attribute (udimNext: addedUdimAttributes) and the attributes upstream to order them by
        // (meshAttributes: meshUvAttributesJson, [{key, label}]).
        Session& s = session(args);
        const std::string graphText = viewGraphText(s);
        const GraphEdit edit(graphText);
        std::map<std::string, json> paramsOf;
        {
            const json graph = json::parse(graphText, nullptr, false);
            if (graph.is_object()) {
                for (const json& n : graph.value("nodes", json::array())) {
                    if (n.is_object() && n.contains("name")) paramsOf[n.value("name", std::string())] = n.value("params", json::object());
                }
            }
        }
        json nodes = json::object();
        for (const std::string& name : edit.nodeNames()) {
            json outputs = json::array();
            try {
                for (const std::string& type : edit.outputTypes(name)) outputs.push_back(type);
            } catch (const std::exception&) {
                // (a node no operator makes: no outputs said)
            }
            json facts = {{"outputs", outputs}, {"viewable", edit.viewable(name)}, {"bakeable", edit.bakeable(name)},
                          {"tubes", edit.braidTubesOffered(name)}, {"tubesAsGuides", edit.braidTubesAsGuides(name)},
                          {"scalpView", edit.scalpViewOffered(name)}};
            try {
                const std::string type = edit.nodeType(name);
                const json& params = paramsOf[name];
                facts["states"] = nodeParamStates(type, params);
                json labels = json::object();
                const json spec = json::parse(edit.nodeSpecJson(name), nullptr, false);
                for (const json& p : spec.is_object() ? spec.value("params", json::array()) : json::array()) {
                    if (!p.is_object() || !p.contains("labelFrom") || !p["labelFrom"].is_object()) continue;
                    const std::string source = p["labelFrom"].value("param", std::string());
                    json value = params.is_object() && params.contains(source) ? params[source] : json();
                    if (value.is_null()) {
                        for (const json& q : spec.value("params", json::array())) {
                            if (q.is_object() && q.value("name", std::string()) == source) value = q.value("default", json());
                        }
                    }
                    const std::string label = paramListLabel(p, value);
                    if (!label.empty()) labels[p.value("name", std::string())] = label;
                }
                if (!labels.empty()) facts["labels"] = std::move(labels);
                if (type == "ToMesh") {
                    facts["udimNext"] = addedUdimAttributes(params);
                    facts["meshAttributes"] = json::parse(meshUvAttributesJson(graphText, name), nullptr, false);
                }
            } catch (const std::exception&) {
                // (a node no operator makes: nothing more said)
            }
            nodes[name] = std::move(facts);
        }
        return {{"nodes", nodes}};
    }
    if (cmd == "port_types") {
        // Which port types a link joins (the core's portTypesMatch, output type first): {out: [ins]}.
        static const PortType kTypes[] = {PortType::Strands, PortType::Guides, PortType::Mesh, PortType::Field,
                                          PortType::Curve,   PortType::Curves, PortType::Value, PortType::FeatherDesign};
        json table = json::object();
        for (PortType out : kTypes) {
            json ins = json::array();
            for (PortType in : kTypes) {
                if (portTypesMatch(out, in)) ins.push_back(portTypeName(in));
            }
            table[portTypeName(out)] = ins;
        }
        return {{"matches", table}};
    }
    if (cmd == "renamed_color_source") {
        // A color source naming a renamed node follows it (renamedColorSource).
        return {{"source", renamedColorSource(needString(args, "source"), needString(args, "old"), needString(args, "new"))}};
    }
    if (cmd == "list_nodes") {
        Session& s = session(args);
        const GraphEdit edit(viewGraphText(s));
        json nodes = json::array();
        const std::string output = edit.outputNode();
        for (const std::string& name : edit.nodeNames()) {
            nodes.push_back({{"name", name}, {"type", edit.nodeType(name)}, {"version", edit.nodeVersion(name)}, {"output", name == output}});
        }
        return {{"nodes", nodes}, {"output", output}};
    }
    if (cmd == "node_spec") {
        Session& s = session(args);
        const GraphEdit edit(viewGraphText(s));
        const std::string node = needString(args, "node");
        if (!edit.hasNode(node)) fail("not_found", "no node '" + node + "'");
        json spec = json::parse(edit.nodeSpecJson(node));
        // A param the node's version does not have (paramInVersion: added later, or retired there):
        // "inVersion" false, so the panels leave it out.
        const int version = spec.value("nodeVersion", 1 << 30);
        if (spec.contains("params") && spec["params"].is_array()) {
            for (json& p : spec["params"]) {
                if (!paramInVersion(p, version)) p["inVersion"] = false;
            }
        }
        return {{"spec", spec}};
    }
    if (cmd == "get_param") {
        Session& s = session(args);
        const std::string node = needString(args, "node"), param = needString(args, "param");
        json graph = json::parse(viewGraphText(s));
        const json& n = nodeOf(graph, node);
        const auto params = n.find("params");
        if (params != n.end() && params->is_object() && params->contains(param)) return {{"value", (*params)[param]}, {"set", true}};
        const json spec = paramSpec(n, param);
        if (spec.is_null()) fail("not_found", "node '" + node + "' has no param '" + param + "'");
        return {{"value", spec.value("default", json(nullptr))}, {"set", false}};
    }
    if (cmd == "set_cpu_drag") {  // a slider drag the CPU evaluates: a big groom thinned while on (GroomSession::setCpuDrag)
        Session& s = session(args);
        const bool on = optBool(args, "on", false);
        s.groom->setCpuDrag(on);
        return {{"on", on}};
    }
    if (cmd == "set_param") {
        Session& s = session(args);
        const std::string node = needString(args, "node"), param = needString(args, "param");
        const json& value = need(args, "value");
        json graph = json::parse(viewGraphText(s));
        json& n = nodeOf(graph, node);
        const json spec = paramSpec(n, param);
        if (spec.is_null()) fail("not_found", "node '" + node + "' has no param '" + param + "'");
        const std::string kind = spec.value("kind", std::string());
        const bool vectorExpression = kind == "vec3" && spec.value("vectorExpression", false);
        const bool mapped = (spec.value("mappable", false) || vectorExpression) && value.is_object();
        const bool fits = (kind == "bool" && value.is_boolean()) || (kind == "int" && (value.is_number_integer() || mapped)) ||
                          (kind == "float" && (value.is_number() || mapped)) || (kind == "string" && value.is_string()) ||
                          (kind == "vec3" && ((value.is_array() && value.size() == 3) || mapped)) || kind == "ramp" || kind == "map";
        if (!fits) {
            fail("type_mismatch", node + "." + param + " takes a " + kind +
                                      (spec.value("mappable", false) ? " or a map" : vectorExpression ? " or an expression" : "") + ", not " +
                                      value.dump());
        }
        if (mapped) checkMapValue(node + "." + param, value, vectorExpression);
        json& params = n["params"];
        if (!params.is_object()) params = json::object();
        params[param] = value;
        setViewGraph(s, graph.dump());
        return {{"value", value}};
    }
    if (cmd == "edit_graph") {
        Session& s = session(args);
        const std::string op = needString(args, "op");
        // What the 3D view's panels add (a scalp's, a collider's, a simulation's nodes, a preset's
        // parts...) goes into the whole graph, whatever compound the Graph Editor is in.
        static const std::set<std::string> kWhole = {
            "modifier_stack", "insert_scalp",  "insert_simulate", "remove_scalp_nodes", "remove_collider_nodes", "insert_part",
            "insert_cards",  "insert_motion",   "insert_drive_guides", "insert_guide_cache",   "insert_collider",
            "insert_braid",  "insert_bun",      "insert_braid_sculpt", "insert_tube_braid", "insert_feathers",      "update_library_node",
            "add_feather_design", "remove_feather_design", "rename_feather_design", "set_feather_design_weight", "set_feather_design_shape",
            "set_feather_design_value", "start_feather_design_from",
            "add_control",   "link_control",    "unlink_control"};
        if (kWhole.count(op)) s.scope.clear();
        json r;
        // The Graph Editor's authoring (Group, exposed params, a node on a link, sliders, keyed
        // params): one undo step each on the session's stack (authoring.cpp).
        if (runGraphAuthoring(s, op, args, r)) return r;
        // Arranged by hand (Align, Tidy, portals and dots, pass-through outputs...: arrange.cpp).
        if (runGraphArrange(s, op, args, r)) return r;
        const std::string before = viewGraphText(s);
        GraphEdit edit(before);
        std::map<std::string, std::string> copied;  // a duplicate's {copy: source}: its Sculpt edits copied
        if (op == "modifier_stack") {
            const std::string action = needString(args, "action"), name = optString(args, "name", "");
            const auto change = json::parse(modifierStackJson(before, action, name, optString(args, "type", ""), scalpSize(s),
                                                              optString(args, "target", "")));
            r["selected"] = change.at("selected");
            if (action == "duplicate") copied[r["selected"].get<std::string>()] = name;
            auto graph = change.at("graph");
            if (graph.contains("pins")) prunePins(graph);
            return commitGraphText(s, action + " effect", before, graph.dump(), {}, r, copied);
        }
        if (op == "add_node") {
            const json& params = args.contains("params") && args["params"].is_object() ? args["params"] : json::object();
            std::optional<double> x, y;
            if (args.contains("x") && args["x"].is_number()) x = args["x"].get<double>();
            if (args.contains("y") && args["y"].is_number()) y = args["y"].get<double>();
            r["name"] = edit.addNode(needString(args, "type"), optString(args, "name", ""), params.dump(), x, y, scalpSize(s));
            // A duplicate (the node tree's copy of a node): the copy takes its source's Sculpt edits.
            const std::string copyOf = optString(args, "copyOf", "");
            if (!copyOf.empty() && edit.hasNode(copyOf)) copied[r["name"].get<std::string>()] = copyOf;
            // Add Node after the selected node, every host's rule (graph_edits.h wireAfterNode).
            const std::string after = optString(args, "after", "");
            if (!after.empty()) r["wired"] = wireAfterNode(edit, after, r["name"].get<std::string>()) ? json(after) : json();
        } else if (op == "remove_node") {
            // keepFlow (the Graph Editor's Delete, issue #80): what fed it feeds what it fed.
            if (args.value("keepFlow", false)) {
                const GraphEdit::Detached done = edit.removeNodeKeepingFlow(needString(args, "name"));
                json relinked = json::array();
                for (const auto& [node, input] : done.relinked) relinked.push_back({{"node", node}, {"input", input}});
                r["relinked"] = relinked;
            } else {
                edit.removeNode(needString(args, "name"));
            }
        } else if (op == "rename_node") {
            edit.renameNode(needString(args, "name"), needString(args, "newName"));
            json g = json::parse(edit.toJson());  // the pins on its links follow (graph_pins.h), as in Maya and the app
            if (g.contains("pins")) {
                renamePinNode(g, needString(args, "name"), needString(args, "newName"));
                edit = GraphEdit(g.dump());
            }
        } else if (op == "connect") {
            // The add-on's links are the user's (its node tree, its chain edits): a Clump fed centers
            // takes them (GraphEdit::connectByHand).
            edit.connectByHand(needString(args, "from"), needString(args, "to"), needString(args, "input"), optString(args, "output", ""));
        } else if (op == "disconnect") {
            // The add-on's unlinks are the user's too: a Clump left clumping by centers with none
            // linked picks its own again (GraphEdit::disconnectByHand).
            r["disconnected"] = edit.disconnectByHand(needString(args, "to"), needString(args, "input"));
        } else if (op == "set_output") {
            edit.setOutputNode(needString(args, "name"));
        } else if (op == "upgrade_node") {
            r["upgraded"] = edit.upgradeNode(needString(args, "name"));
        } else if (op == "upgrade_nodes") {  // the graph's every outdated node, compounds' inner ones too
            r["upgraded"] = edit.upgradeNodes();
        } else if (op == "add_layer") {  // a Layers node's layer panel, every host's (graph_edit.h)
            r["layer"] = edit.addLayer(needString(args, "name"), static_cast<int>(optNumber(args, "above", 0.0)));
        } else if (op == "remove_layer") {
            edit.removeLayer(needString(args, "name"), static_cast<int>(optNumber(args, "layer", 0.0)));
        } else if (op == "move_layer") {
            edit.moveLayer(needString(args, "name"), static_cast<int>(optNumber(args, "layer", 0.0)),
                           static_cast<int>(optNumber(args, "to", 0.0)));
        } else if (op == "update_library_node") {  // a node from the library takes its newer copy
            r["updated"] = edit.updateLibraryNode(needString(args, "name"), scalpSize(s));
        } else if (op == "insert_between") {  // a node into the flow, every host's (graph_inserts.h)
            insertBetween(edit, needString(args, "from"), needString(args, "to"), needString(args, "node"),
                          optString(args, "nodeInput", "strands"));
        } else if (op == "insert_before") {
            insertBefore(edit, needString(args, "anchor"), needString(args, "node"), optString(args, "input", "strands"),
                         optString(args, "nodeInput", "strands"));
        } else if (op == "insert_after") {
            insertAfter(edit, needString(args, "anchor"), needString(args, "node"), optString(args, "nodeInput", ""));
        } else if (op == "insert_scalp") {  // Add > Scalp's graph, every host's
            const ScalpNodes made = insertScalp(edit, needString(args, "mesh"), scalpSize(s));
            auto orNull = [](const std::string& name) { return name.empty() ? json() : json(name); };
            r["name"] = made.scalp;
            r["scatter"] = orNull(made.scatter);
            r["interpolate"] = orNull(made.interpolate);
            r["merge"] = orNull(made.merge);
        } else if (op == "insert_simulate") {  // Add > Simulate, every host's (graph_inserts.h)
            const json& params = args.contains("params") && args["params"].is_object() ? args["params"] : json::object();
            r["name"] = insertSimulate(edit, params.dump(), scalpSize(s));
        } else if (op == "remove_scalp_nodes") {  // Remove > Scalp's graph, every host's (graph_inserts.h)
            r["changed"] = removeScalpNodes(edit, needString(args, "mesh"));
        } else if (op == "remove_collider_nodes") {  // Remove > Collider's graph, every host's (graph_inserts.h)
            r["changed"] = removeColliderNodes(edit, needString(args, "mesh"));
        } else if (op == "insert_part") {  // drawn parts open the hair, every host's (graph_inserts.h)
            const json& params = args.contains("params") && args["params"].is_object() ? args["params"] : json::object();
            bool made = false;
            r["name"] = insertPart(edit, params.dump(), optString(args, "after", ""), scalpSize(s), &made);
            r["made"] = made;
        } else if (op == "insert_cards") {  // Add > Cards, every host's (graph_inserts.h): one only when there is none
            const json& params = args.contains("params") && args["params"].is_object() ? args["params"] : json::object();
            bool made = false;
            r["name"] = insertCards(edit, params.dump(), scalpSize(s), &made);
            r["made"] = made;
        } else if (op == "insert_motion") {  // Add > Wind / Jiggle, every host's (graph_inserts.h)
            const json& params = args.contains("params") && args["params"].is_object() ? args["params"] : json::object();
            r["name"] = insertMotion(edit, needString(args, "type"), params.dump(), scalpSize(s));
        } else if (op == "insert_drive_guides") {  // Simulate > Drivers, every host's (graph_inserts.h)
            r["name"] = insertDriveGuides(edit, scalpSize(s));
        } else if (op == "insert_guide_cache") {  // Load Guide Cache, every host's
            r["name"] = insertGuideCache(edit, needString(args, "path"), optString(args, "object", ""), scalpSize(s));
        } else if (op == "insert_collider") {  // Add > Collider's graph, every host's
            std::optional<double> offset, friction;
            if (args.contains("offset") && args["offset"].is_number()) offset = args["offset"].get<double>();
            if (args.contains("friction") && args["friction"].is_number()) friction = args["friction"].get<double>();
            r["name"] = insertCollider(edit, needString(args, "mesh"), optBool(args, "wire", true), offset, friction, scalpSize(s));
        } else if (op == "insert_braid") {  // Add > Braid, every host's
            const json& params = args.contains("params") && args["params"].is_object() ? args["params"] : json::object();
            r["name"] = insertBraid(edit, optString(args, "group", "braids"), params.dump(), optString(args, "after", ""), scalpSize(s));
        } else if (op == "insert_bun") {  // Add > Bun, every host's
            const json& params = args.contains("params") && args["params"].is_object() ? args["params"] : json::object();
            const BunNodes made = insertBun(edit, optString(args, "group", "buns"), optString(args, "style", "three"), params.dump(),
                                            optString(args, "after", ""), scalpSize(s));
            r["bun"] = made.bun;
            r["braid"] = made.braid;
        } else if (op == "insert_tube_braid") {  // Make Braid's Braid joining by tube (issue 129), every host's
            const TubeBraidNode made = insertTubeBraid(edit, args.contains("params") ? args["params"].dump() : std::string(), scalpSize(s));
            r["braid"] = made.braid;
            r["made"] = made.made;
        } else if (op == "insert_braid_sculpt") {  // Sculpt Sections on a Braid, every host's
            const BraidSculptNodes made = insertBraidSculpt(edit, needString(args, "braid"), scalpSize(s));
            r["sculpt"] = made.sculpt;
            r["follow"] = made.follow;
            r["made"] = made.made;
        } else if (op == "insert_feathers") {  // Add > Feathers, every host's: designs by name (presets feathers_<name>)
            if (!args.contains("designs") || !args["designs"].is_array()) fail("bad_request", "designs is a list of feather design names");
            std::vector<FeatherDesign> designs;
            for (const json& d : args["designs"]) {
                if (!d.is_string()) fail("bad_request", "designs is a list of feather design names");
                const std::string text = readText(presetFile(json{{"name", "feathers_" + d.get<std::string>()}}, nullptr));
                designs.push_back({d.get<std::string>(), presetGraphJson(text, scalpSize(s))});
            }
            std::vector<double> weights;
            if (args.contains("weights") && args["weights"].is_array()) {
                for (const json& w : args["weights"]) {
                    if (!w.is_number()) fail("bad_request", "weights are numbers");
                    weights.push_back(w.get<double>());
                }
            }
            std::optional<double> density;
            if (args.contains("density") && args["density"].is_number()) density = args["density"].get<double>();
            const FeatherNodes made = insertFeathers(edit, designs, weights, optString(args, "source", "scatter"),
                                                     optString(args, "group", "feathers"), optBool(args, "keepHair", true), density,
                                                     scalpSize(s));
            auto orNull = [](const std::string& name) { return name.empty() ? json() : json(name); };
            r["shafts"] = made.shafts;
            r["split"] = orNull(made.split);
            r["designs"] = made.designs;
            r["merges"] = made.merges;
            r["merge"] = orNull(made.merge);
        } else if (op == "add_feather_design") {  // the Feather Designer's edits, every host's (graph_inserts.h)
            const std::string preset = needString(args, "design");
            const std::string text = readText(presetFile(json{{"name", "feathers_" + preset}}, nullptr));
            r["name"] = addFeatherDesign(edit, needString(args, "node"), {optString(args, "name", preset), presetGraphJson(text, scalpSize(s))},
                                         optNumber(args, "weight", 1.0));
        } else if (op == "remove_feather_design") {
            removeFeatherDesign(edit, needString(args, "node"), needString(args, "design"));
        } else if (op == "rename_feather_design") {
            r["name"] = renameFeatherDesign(edit, needString(args, "node"), needString(args, "design"), needString(args, "newName"));
        } else if (op == "set_feather_design_weight") {
            setFeatherDesignWeight(edit, needString(args, "node"), needString(args, "design"), optNumber(args, "weight", 1.0));
        } else if (op == "set_feather_design_shape") {
            setFeatherDesignShape(edit, needString(args, "node"), needString(args, "design"), optString(args, "shape", ""));
        } else if (op == "set_feather_design_value") {  // a part's control: its value any JSON (a number, a name, [r, g, b])
            setFeatherDesignValue(edit, needString(args, "node"), needString(args, "design"), needString(args, "control"),
                                  need(args, "value").dump());
        } else if (op == "start_feather_design_from") {
            const std::string preset = needString(args, "preset");
            const std::string text = readText(presetFile(json{{"name", "feathers_" + preset}}, nullptr));
            startFeatherDesignFrom(edit, needString(args, "node"), needString(args, "design"), {preset, presetGraphJson(text, scalpSize(s))});
        } else if (op == "set_positions" || op == "set_bypass" || op == "set_evaluation") {
            // The editors' fields of a node (graph_io.h): its "ui" position, as Maya's Graph Editor and
            // the app keep it, "bypass" (Disable) and "evaluation" (when it runs). Set here rather
            // than by set_graph so a graph that does not load yet (an input left open) takes them too.
            json g = json::parse(edit.toJson());
            if (!g.contains("nodes") || !g["nodes"].is_array()) g["nodes"] = json::array();
            if (op == "set_positions") {
                // The backdrops framing parts of the graph go with the positions (Maya's
                // GraphModel.save_layout: the graph's "backdrops", layout only): [{"title", "x",
                // "y", "w", "h", "color": [r, g, b] 0-255}], all of them each time ([] none).
                if (args.contains("backdrops") && !args["backdrops"].is_null()) {
                    const json& given = args["backdrops"];
                    if (!given.is_array()) fail("bad_request", "backdrops is [{title, x, y, w, h, color}]");
                    json backdrops = json::array();
                    for (const json& b : given) {
                        if (!b.is_object()) fail("bad_request", "a backdrop is {title, x, y, w, h, color}");
                        if (b.contains("title") && !b["title"].is_string()) fail("bad_request", "a backdrop's title is text");
                        json kept = {{"title", b.value("title", std::string())}};
                        for (const char* k : {"x", "y", "w", "h"}) {
                            if (!b.contains(k) || !b[k].is_number() || !std::isfinite(b[k].get<double>())) {
                                fail("bad_request", std::string("a backdrop's ") + k + " is a number");
                            }
                            kept[k] = b[k].get<double>();
                        }
                        if (!(kept["w"].get<double>() > 0.0) || !(kept["h"].get<double>() > 0.0)) fail("bad_request", "a backdrop's w and h are above 0");
                        if (b.contains("color") && !b["color"].is_null()) {
                            const json& c = b["color"];
                            if (!c.is_array() || c.size() != 3 || !c[0].is_number() || !c[1].is_number() || !c[2].is_number()) {
                                fail("bad_request", "a backdrop's color is [r, g, b] 0-255");
                            }
                            json rgb = json::array();
                            for (const json& x : c) rgb.push_back(static_cast<int>(std::clamp(std::lround(x.get<double>()), 0L, 255L)));
                            kept["color"] = rgb;
                        }
                        // The editors' own fields (Maya's and the app's backdrop card): its
                        // "description", its title's "fontSize", folded ("collapsed").
                        if (b.contains("description") && b["description"].is_string() && !b["description"].get<std::string>().empty()) {
                            kept["description"] = b["description"];
                        }
                        if (b.contains("fontSize") && b["fontSize"].is_number() && b["fontSize"].get<double>() > 0.0) {
                            kept["fontSize"] = b["fontSize"];
                        }
                        if (b.contains("collapsed") && b["collapsed"].is_boolean() && b["collapsed"].get<bool>()) kept["collapsed"] = true;
                        backdrops.push_back(std::move(kept));
                    }
                    if (backdrops.empty()) {
                        g.erase("backdrops");
                    } else {
                        g["backdrops"] = std::move(backdrops);
                    }
                }
                // And the pins the links are drawn through (Maya's GraphModel._pins_dict, Blender's
                // reroutes, layout only): {"points": [{"id", "x", "y"}], "routes": [{"from", "output"?,
                // "to", "input", "via": [pin ids]}]}, all of them each time (no routes: none).
                if (args.contains("pins") && !args["pins"].is_null()) {
                    const json& given = args["pins"];
                    if (!given.is_object()) fail("bad_request", "pins is {points, routes}");
                    const json noPoints = json::array(), noRoutes = json::array();
                    const json& givenPoints = given.contains("points") ? given["points"] : noPoints;
                    const json& givenRoutes = given.contains("routes") ? given["routes"] : noRoutes;
                    if (!givenPoints.is_array() || !givenRoutes.is_array()) fail("bad_request", "pins is {points: [...], routes: [...]}");
                    json points = json::array(), routes = json::array();
                    for (const json& p : givenPoints) {
                        if (!p.is_object() || !p.contains("id") || !p["id"].is_string()) fail("bad_request", "a pin is {id, x, y}");
                        json kept = {{"id", p["id"]}};
                        for (const char* k : {"x", "y"}) {
                            if (!p.contains(k) || !p[k].is_number() || !std::isfinite(p[k].get<double>())) {
                                fail("bad_request", std::string("a pin's ") + k + " is a number");
                            }
                            kept[k] = p[k].get<double>();
                        }
                        points.push_back(std::move(kept));
                    }
                    for (const json& r : givenRoutes) {
                        if (!r.is_object()) fail("bad_request", "a route is {from, output?, to, input, via}");
                        json kept = json::object();
                        for (const char* k : {"from", "to", "input"}) {
                            if (!r.contains(k) || !r[k].is_string()) fail("bad_request", std::string("a route's ") + k + " is text");
                            kept[k] = r[k];
                        }
                        if (r.contains("output") && !r["output"].is_null()) {
                            if (!r["output"].is_string()) fail("bad_request", "a route's output is text");
                            if (!r["output"].get<std::string>().empty()) kept["output"] = r["output"];
                        }
                        if (!r.contains("via") || !r["via"].is_array() || r["via"].empty()) fail("bad_request", "a route's via is [pin ids]");
                        for (const json& v : r["via"]) {
                            if (!v.is_string()) fail("bad_request", "a route's via is [pin ids]");
                        }
                        kept["via"] = r["via"];
                        routes.push_back(std::move(kept));
                    }
                    if (routes.empty()) {
                        g.erase("pins");
                    } else {
                        g["pins"] = {{"points", std::move(points)}, {"routes", std::move(routes)}};
                    }
                    prunePins(g);  // kept as every host keeps them (graph_pins.h): those that hold, in order
                }
                const json positions = args.contains("positions") && !args["positions"].is_null() ? args["positions"] : json::object();
                if (!args.contains("positions") && !args.contains("backdrops") && !args.contains("pins")) need(args, "positions");
                if (!positions.is_object()) fail("bad_request", "positions is {node: [x, y]}");
                for (const auto& [name, at] : positions.items()) {
                    if (!at.is_array() || at.size() != 2 || !at[0].is_number() || !at[1].is_number()) {
                        fail("bad_request", "the position of '" + name + "' is [x, y]");
                    }
                    if (!edit.hasNode(name)) fail("not_found", "no node '" + name + "'");
                }
                for (json& n : g["nodes"]) {
                    const std::string name = n.is_object() ? n.value("name", std::string()) : std::string();
                    if (!positions.contains(name)) continue;
                    n["ui"] = {{"x", positions[name][0].get<double>()}, {"y", positions[name][1].get<double>()}};
                }
            } else if (op == "set_evaluation") {
                // "always", "viewportOnly" (bypassed in renders and exports) or "renderOnly" (in the preview).
                const std::string name = needString(args, "name");
                if (!edit.hasNode(name)) fail("not_found", "no node '" + name + "'");
                const std::string mode = needString(args, "mode");
                try {
                    evaluationModeFromName(mode);
                } catch (const GraphError& e) {
                    fail("bad_request", e.what());
                }
                for (json& n : g["nodes"]) {
                    if (!n.is_object() || n.value("name", std::string()) != name) continue;
                    if (mode == "always") {
                        n.erase("evaluation");
                    } else {
                        n["evaluation"] = mode;
                    }
                }
            } else {
                const std::string name = needString(args, "name");
                if (!edit.hasNode(name)) fail("not_found", "no node '" + name + "'");
                const bool on = optBool(args, "bypass", true);
                for (json& n : g["nodes"]) {
                    if (!n.is_object() || n.value("name", std::string()) != name) continue;
                    if (on) {
                        n["bypass"] = true;
                    } else {
                        n.erase("bypass");
                    }
                }
            }
            edit = GraphEdit(g.dump());
        } else {
            fail("bad_request",
                 "op is add_node, remove_node, rename_node, connect, disconnect, set_output, upgrade_node, upgrade_nodes, add_layer, "
                 "remove_layer, move_layer, set_positions, set_bypass, set_evaluation or a feather design edit");
        }
        // A graph that does not load yet (an input left open) is kept: the session says why. The pins
        // of links gone, or fed from elsewhere now, go with them (graph_pins.h, as in Maya and the app).
        std::string text = edit.toJson();
        if (json g = json::parse(text); g.contains("pins")) {
            prunePins(g);
            text = g.dump();
        }
        // An edit that renames, copies or removes nodes carries their Sculpt edits and the brushes'
        // target along (the editor's followGraphEdit, every host's), one undo step on the session's
        // stack with the graph (Blender's undo puts back graph_json; the add-on keeps the helper's
        // depth); any other edit sets the graph as it is.
        GraphFollowers was;
        was.sculpts = s.groom->data().sculptsJson;
        was.sculptTarget = s.groom->sculptTarget();
        const GraphFollowers now = followGraphEdit(text, was, edit.movedNodes(), copied);
        if (now.sculpts != was.sculpts || now.sculptTarget != was.sculptTarget) {
            return commitGraphText(s, op + " " + optString(args, "name", optString(args, "type", "")), before, text,
                                   edit.movedNodes(), r, copied);
        }
        try {
            setViewGraph(s, text);
            r["graphError"] = "";
        } catch (const GraphError& e) {
            s.groom->dropGraph(wholeWithView(s, text), e.what());
            r["graphError"] = e.what();
        }
        return r;
    }

    if (cmd == "modifier_stack") return json::parse(modifierStackJson(graphArg(args)));

    // ---- Presets ----
    if (cmd == "preview_preset") return {{"png", presetPreviewPng(readText(presetFile(args, nullptr)))}};
    if (cmd == "list_presets") {
        json presets = json::array();
        for (const PresetInfo& p : listPresets(presetDirs())) {
            presets.push_back({{"name", p.name}, {"title", p.title}, {"description", p.description}, {"category", p.category}, {"path", p.path}});
        }
        return {{"presets", presets}, {"categories", presetCategories()}, {"dirs", presetDirs()}};
    }
    if (cmd == "apply_preset") return applyPreset(session(args), args);
    // ---- Compound nodes (node_library.h): the library Maya and the app share; edit_graph's
    // add_node takes a "node:<id>" type ----
    if (cmd == "library_nodes") {
        if (shippedNodeDir().empty()) setShippedNodeDir(shippedNodesDir());
        return json::parse(libraryNodesJson());
    }
    // ---- Brush alphas (brush_alpha.h): the library every host's alpha picker lists ----
    if (cmd == "brush_alphas") {
        if (shippedBrushAlphaDir().empty()) setShippedBrushAlphaDir(shippedAlphasDir());
        json alphas = json::array();
        for (const BrushAlphaFile& a : listBrushAlphas()) alphas.push_back({{"name", a.name}, {"path", a.path}, {"shipped", a.shipped}});
        return {{"alphas", alphas}, {"userDir", brushAlphaUserDir()}};
    }
    if (cmd == "add_brush_alpha") {
        try {
            return {{"path", addBrushAlpha(needString(args, "file"))}};
        } catch (const std::runtime_error& e) {
            fail("bad_request", e.what());
        }
    }
    if (cmd == "preset_graph") {
        // A preset's graph as it would apply to this scalp (fitted), nothing changed: the add-on's
        // graph inserts take nodes from it (Maya's presets.preset_for: a feather design).
        Session& s = session(args);
        std::string stem;
        const std::string text = readText(presetFile(args, &stem));
        return {{"preset", stem}, {"graph", json::parse(presetGraphJson(text, scalpSize(s)))}};
    }
    if (cmd == "insert_preset") {
        Session& s = session(args);
        std::string stem;
        const std::string path = presetFile(args, &stem);
        const std::string text = readText(path);
        std::string made;
        const std::string graph = insertPresetJson(graphText(*s.groom), text, scalpSize(s), optString(args, "after", ""),
                                                   optString(args, "nodeName", presetNodeName(stem)), &made);
        s.groom->setGraphJson(graph);
        return {{"preset", stem}, {"node", made}};
    }

    // ---- Exports ----
    if (cmd == "export_open") {
        Session& s = session(args);
        auto job = openExport(s, args);
        const int id = s.nextExport++;
        s.exports[id] = std::move(job);
        return {{"export", id}};
    }
    if (cmd == "export_frame" || cmd == "export_close") {
        Session& s = session(args);
        const json& e = need(args, "export");
        if (!e.is_number_integer() || !s.exports.count(e.get<int>())) fail("not_found", "no export " + e.dump());
        ExportJob& job = *s.exports[e.get<int>()];
        if (cmd == "export_frame") {
            const std::size_t strands =
                exportFrame(s, job, optNumber(args, "frame", secondsToFrame(s.seconds, s.groom->framesPerSecond())),
                            static_cast<float>(optNumber(args, "density", 1.0)));
            return {{"strands", strands}, {"frames", job.frames}};
        }
        const json r = closeExport(job);
        s.exports.erase(e.get<int>());
        return r;
    }
    // ---- Card maps (card_maps.h): the presets every host lists, and an export of the groom's
    // cards' maps as one packs them ----
    if (cmd == "card_map_presets") {
        json r;
        r["presets"] = json::parse(cardMapPresetsJson());
        r["sources"] = json::parse(cardMapSourcesJson());
        r["userDir"] = cardMapPresetUserDir();
        return r;
    }
    if (cmd == "save_card_map_preset") {
        const json& preset = need(args, "preset");
        try {
            return {{"path", saveCardMapPreset(cardMapPresetFromJson(preset.dump()))}};
        } catch (const std::runtime_error& e) {
            fail("bad_request", e.what());
        }
    }
    if (cmd == "delete_card_map_preset") return {{"deleted", deleteCardMapPreset(needString(args, "name"))}};
    if (cmd == "bake_card_maps") {
        Session& s = session(args);
        CardMapPreset preset;
        const json& given = args.contains("preset") ? args["preset"] : json(builtinCardMapPresets().front().name);
        try {  // every host's (card_maps.h): its JSON or its name
            preset = cardMapPresetFromText(given.is_object() ? given.dump() : given.is_string() ? given.get<std::string>() : std::string());
        } catch (const std::runtime_error& e) {
            fail(given.is_object() ? "bad_request" : "not_found", e.what());
        }
        CardMapExport settings;
        settings.resolution = static_cast<int>(optNumber(args, "resolution", 0.0));
        settings.format = optString(args, "format", "");
        settings.bitDepth = static_cast<int>(optNumber(args, "bitDepth", 0.0));
        settings.padding = static_cast<int>(optNumber(args, "padding", -1.0));
        settings.supersample = static_cast<int>(optNumber(args, "supersample", 1.0));
        settings.nameTemplate = optString(args, "nameTemplate", "{name}_{map}");
        const std::string directory = needString(args, "directory");
        const std::string name = exportObjectName(optString(args, "name", "groom"));  // every host's (export_view.h)
        // The Cards nodes building their cards at full density, at the session's time.
        ViewRequest request;
        request.density = 1.0f;
        request.time = s.seconds;
        request.wantCards = true;
        request.cardDensity = 1.0f;
        request.wantBounds = false;
        feedTime(s);
        const ViewResult& view = s.groom->evaluate(request);
        if (!view.errors.empty()) fail("evaluate", view.errors.front());
        try {
            const CardBake bake = bakeCardMapsInMemory(view.cardStrands, view.scalp ? view.scalp : s.groom->scalp(), settings,
                                                       static_cast<float>(optNumber(args, "occlusion", 1.0)));
            const std::vector<std::string> paths = writeCardMaps(*bake.maps, preset, settings, directory, name);
            return {{"paths", paths}, {"cards", bake.cards->cards.size()}, {"size", bake.maps->size}};
        } catch (const std::runtime_error& e) {
            fail("export", e.what());
        }
    }
    if (cmd == "export") {
        Session& s = session(args);
        // A game export of one frame (cards, the scales' mesh, Unity's feathers): pipeline.cpp.
        if (isPipelineExport(optString(args, "format", "alembic"))) return runPipelineExport(s, args);
        const json frames = args.contains("frames") && args["frames"].is_object() ? args["frames"] : json::object();
        const double fps = s.groom->framesPerSecond();
        const double first = optNumber(frames, "first", secondsToFrame(s.seconds, fps));
        const double last = optNumber(frames, "last", first);
        const double step = optNumber(frames, "step", 1.0);
        if (!(step > 0.0) || last < first) fail("bad_request", "frames: first <= last, step above 0");
        json open = args;
        open["startFrame"] = first;
        open["step"] = step;
        auto job = openExport(s, open);
        const auto count = static_cast<std::size_t>(std::floor((last - first) / step + 1e-6)) + 1;
        std::size_t strands = 0;
        for (std::size_t i = 0; i < count; ++i) {
            strands = exportFrame(s, *job, first + static_cast<double>(i) * step, static_cast<float>(optNumber(args, "density", 1.0)));
        }
        json r = closeExport(*job);
        r["strands"] = strands;
        return r;
    }

    // ---- Grooming in the host: a new groom, its state, GroomLab's own tools (tools.cpp) ----
    if (cmd == "new_groom") {
        // Maya's create_groom: the default graph and no guides (they live in the guide hierarchy,
        // which Place and Draw fill), on the scalp the session has; a preset's graph when named.
        Session& s = session(args);
        const MeshPtr scalp = s.groom->rawScalp();
        const bool follow = s.groom->followScalp();
        GroomFile file;
        file.framesPerSecond = s.groom->framesPerSecond();
        adopt(s, std::move(file));
        if (scalp) s.groom->setScalp(scalp);
        s.groom->setFollowScalp(optBool(args, "followScalp", follow));
        json r;
        if (args.contains("preset") && args["preset"].is_string()) {
            json preset = {{"name", args["preset"]}};
            r["preset"] = applyPreset(s, preset);
        } else if (const std::optional<double> size = scalpSize(s);
                   size && std::abs(*size / kDefaultsScalpSize - 1.0) > 1e-6) {
            // Maya's create_groom(fit=True): the default graph's lengths, widths and densities in
            // proportion to this scalp (they are authored on a 20 cm head).
            s.groom->setGraphJson(defaultGraphJsonFor(size));
        }
        r["groom"] = groomInfo(s);
        r["guides"] = "hierarchy";
        return r;
    }
    if (cmd == "get_state") return getState(session(args), args);
    if (cmd == "set_state") return setState(session(args), args);
    if (cmd == "tool_catalog") return toolCatalogJson();
    if (isAgentCommand(cmd)) return runAgentCommand(cmd, args, sessions_, agent_);
    if (isLibraryCommand(cmd)) return runLibraryCommand(cmd, args, blocks, library_);
    if (isPipelineCommand(cmd)) return runPipelineCommand(cmd, args, blocks, [&]() -> Session& { return session(args); });
    if (isReferenceCommand(cmd)) return runReferenceCommand(cmd, args, [&]() -> Session& { return session(args); });
    if (isArrangeCommand(cmd)) return runArrangeCommand(cmd, args, [&]() -> Session& { return session(args); });
    if (isAuthoringCommand(cmd)) {
        if (shippedNodeDir().empty()) setShippedNodeDir(shippedNodesDir());
        return runAuthoringCommand(cmd, args, [&]() -> Session& { return session(args); });
    }
    if (isToolCommand(cmd)) {
        json r;
        runToolCommand(session(args), cmd, args, blocks, r);
        return r;
    }

    fail("unknown_command", "no command '" + cmd + "'");
}

}  // namespace groomlab::helper
