// SPDX-License-Identifier: Apache-2.0
#include "groomlab/patch_placement.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "groomlab/flow.h"
#include "groomlab/frames.h"
#include "groomlab/graph_edit.h"
#include "groomlab/graph_io.h"
#include "groomlab/groom_transfer.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/parts.h"
#include "groomlab/scalp_mirror.h"
#include "groomlab/subdivision.h"

namespace groomlab {

using json = nlohmann::json;

namespace {

constexpr float kDegree = 3.14159265f / 180.0f;

Mat3f columns(const Vec3f& x, const Vec3f& y, const Vec3f& z) {
    return Mat3f{{Vec3f{x.x, y.x, z.x}, Vec3f{x.y, y.y, z.y}, Vec3f{x.z, y.z, z.z}}};
}

// `up` square to the unit `normal`; any direction across when they lie along each other.
Vec3f across(const Vec3f& up, const Vec3f& normal) {
    const Vec3f flat = up - normal * up.dot(normal);
    return flat.length() > 1e-4f * up.length() && flat.length() > 0.0f ? flat.normalized() : anyPerpendicular(normal);
}

}  // namespace

// ---- The anchor ----

Vec3f facingOverPatch(const ScalpMesh& mesh, const SurfacePoint& at, float radius) {
    const Vec3f here = (at.root.face >= 0 ? mesh.normal(at.root) : at.normal).normalized();
    const std::vector<Vec3f>& points = mesh.points();
    Vec3f sum;
    for (const ScalpMesh::Triangle& t : mesh.triangles()) {
        const Vec3f &a = points[static_cast<std::size_t>(t[0])], &b = points[static_cast<std::size_t>(t[1])],
                    &c = points[static_cast<std::size_t>(t[2])];
        if (((a + b + c) / 3.0f - at.position).length() > radius) continue;
        const Vec3f n = (b - a).cross(c - a);  // (as long as twice its area)
        if (n.dot(here) > 0.0f) sum = sum + n;  // (the other side of an ear or a thin wall is not under it)
    }
    return sum.length() > 0.0f ? sum.normalized() : here;
}

PatchAnchor patchAnchor(const ScalpMesh& scalp, const Vec3f& hairLo, const Vec3f& hairHi, const std::string& upAxis) {
    if (scalp.triangleCount() == 0) throw std::invalid_argument("the groom's scalp has no faces");
    Aabb box;
    for (const Vec3f& p : scalp.points()) box.expand(p);
    const Vec3f center = box.center();
    const float size = std::max(box.diagonal() * 0.5f, 1e-20f);
    const bool hair = hairLo.x <= hairHi.x && hairLo.y <= hairHi.y && hairLo.z <= hairHi.z;
    const Vec3f middle = hair ? (hairLo + hairHi) * 0.5f : center;
    PatchAnchor out;
    out.radius = hair ? (hairHi - hairLo).length() * 0.5f : size;
    // A piece of skin: its faces look one way, so their areas add up instead of cancelling out.
    Vec3f facing;
    double area = 0.0;
    for (const ScalpMesh::Triangle& t : scalp.triangles()) {
        const Vec3f &a = scalp.points()[static_cast<std::size_t>(t[0])], &b = scalp.points()[static_cast<std::size_t>(t[1])],
                    &c = scalp.points()[static_cast<std::size_t>(t[2])];
        const Vec3f n = (b - a).cross(c - a);
        facing = facing + n;
        area += n.length();
    }
    const bool sheet = area > 0.0 && facing.length() > 0.6 * area;
    out.patch = sheet || (hair && out.radius < 0.6f * size);

    const Vec3f up = upAxis == "Z" || upAxis == "z" ? Vec3f{0, 0, 1} : Vec3f{0, 1, 0};
    const Vec3f off = middle - center;
    const Vec3f way = sheet ? facing.normalized() : out.patch && off.length() > 0.1f * size ? off.normalized() : up;
    SurfacePoint at;
    // A patch near the skin is held at the skin nearest it; else the skin met from outside.
    const SurfacePoint near = scalp.closestPoint(middle);
    if (out.patch && near.root.face >= 0 && (near.position - middle).length() < out.radius) {
        at = near;
    } else if (!scalp.intersectRay(center + way * (4.0f * size), -way, &at) || !(at.normal.dot(way) > 0.0f)) {
        at = scalp.closestPoint(center + way * (4.0f * size));  // (missed, or met from inside through a gap)
    }
    out.point = at.position;
    out.normal = facingOverPatch(scalp, at, std::min(out.radius, size));
    return out;
}

namespace {
float growsRoundGuides(const std::string& graphJson);  // (below, with the other readers of a graph)
}  // namespace

PatchAnchor groomAssetAnchor(const std::vector<GroomFile>& grooms, const std::string& upAxis) {
    Aabb hair;
    float round = 0.0f;
    MeshPtr scalp;
    for (const GroomFile& given : grooms) {
        GroomFile file = given;
        convertUpAxis(file, upAxis == "Z" || upAxis == "z" ? "Z" : "Y");
        if (!file.data.scalp) continue;
        if (!scalp) scalp = file.data.scalp;
        round = std::max(round, growsRoundGuides(file.data.graphJson));
        if (!file.data.hierarchyJson.empty()) {
            GuideHierarchy h = GuideHierarchy::fromJson(file.data.hierarchyJson);
            h.evaluate(file.data.scalp.get());
            for (const HierarchyGuide& g : h.guides()) {
                for (const Vec3f& p : g.points) hair.expand(p);
            }
        }
        if (file.data.guides) {
            for (const Guide& g : file.data.guides->guides()) {
                for (const Vec3f& p : g.points) hair.expand(p);
            }
        }
    }
    if (!scalp) throw std::invalid_argument("the groom has no scalp");
    PatchAnchor out = patchAnchor(*scalp, hair.lo, hair.hi, upAxis);
    if (out.patch && hair.lo.x <= hair.hi.x) out.beyond = round;
    return out;
}

// ---- The placer ----

bool PatchPlacer::hover(const Vec3f& point, const Vec3f& normal) {
    if (down_ || !(normal.length() > 0.0f)) return false;
    point_ = point;
    normal_ = normal.normalized();
    onMesh_ = true;
    return true;
}

void PatchPlacer::press(Drag drag, float x, float y) {
    if (!onMesh_) return;
    // The first press sets it down, whatever is held: a turn starts from a groom that is there.
    drag_ = down_ ? drag : Drag::Move;
    down_ = true;
    dragging_ = true;
    x_ = x;
    y_ = y;
    startTurn_ = turn_;
    startSize_ = size_;
}

bool PatchPlacer::drag(float x, float y, const Vec3f* point, const Vec3f* normal) {
    if (!dragging_) return false;
    switch (drag_) {
        case Drag::Move:
            if (!point || !normal || !(normal->length() > 0.0f)) return false;
            point_ = *point;
            normal_ = normal->normalized();
            return true;
        case Drag::Turn: setTurn(startTurn_ - (x - x_) * 0.5f); return true;
        case Drag::Size: setSize(startSize_ * std::exp(std::clamp((x - x_) * 0.005f, -10.0f, 10.0f))); return true;
    }
    return false;
}

void PatchPlacer::setTurn(float degrees) {
    if (!std::isfinite(degrees)) return;
    turn_ = std::remainder(degrees, 360.0f);
}

void PatchPlacer::setSize(float size) {
    if (std::isfinite(size)) size_ = std::clamp(size, kMinSize, kMaxSize);
}

void PatchPlacer::lay(const Vec3f& point, const Vec3f& normal, const Mat3f& rotation) {
    if (!(normal.length() > 0.0f)) return;
    point_ = point;
    normal_ = normal.normalized();
    onMesh_ = down_ = true;
    const Vec3f side = anyPerpendicular(anchor_.normal);
    const Vec3f from = rotateBetween(side, anchor_.normal, normal_), to = across(rotation * side, normal_);
    const float turn = std::atan2(normal_.dot(from.cross(to)), from.dot(to)) / kDegree;
    setTurn(std::abs(turn) < 0.05f ? 0.0f : turn);  // (none, but for the rounding)
}

Similarity PatchPlacer::pose() const {
    auto turned = [&](const Vec3f& v) {
        return rotateAxisAngle(rotateBetween(v, anchor_.normal, normal_), normal_, turn_ * kDegree);
    };
    Similarity s;
    s.rotation = columns(turned({1, 0, 0}), turned({0, 1, 0}), turned({0, 0, 1}));
    s.scale = size_;
    s.translation = point_ - s.rotation * anchor_.point * s.scale;
    return s;
}

Similarity mirroredPose(const Similarity& pose, const PatchAnchor& anchor, const ScalpMesh& mesh) {
    const std::shared_ptr<const ScalpMirror> mirror = ScalpMirror::of(mesh);
    const Vec3f at = pose.apply(anchor.point);
    const Vec3f there = mirror->point(mesh, at);
    // The patch's frame (out, across) carried to the other side, and its mirror image's own.
    const Vec3f side = across({0, 1, 0}, anchor.normal);
    const Vec3f n1 = mirror->vector(mesh, at, pose.rotation * anchor.normal).normalized();
    const Vec3f u1 = across(mirror->vector(mesh, at, pose.rotation * side), n1);
    const Vec3f n0 = mirrorVector(anchor.normal, 0), u0 = mirrorVector(side, 0);
    const Mat3f to = columns(n1, u1, n1.cross(u1));
    const std::array<Vec3f, 3> from = {n0, u0, n0.cross(u0)};  // (rows: the inverse of its columns)
    Similarity s;
    for (int r = 0; r < 3; ++r) {
        const Vec3f& row = to.rows[static_cast<std::size_t>(r)];
        s.rotation.rows[static_cast<std::size_t>(r)] = from[0] * row.x + from[1] * row.y + from[2] * row.z;
    }
    s.scale = pose.scale;
    s.translation = there - s.rotation * mirrorPoint(anchor.point, 0, 0.0f) * s.scale;
    return s;
}

std::array<double, 16> similarityMatrix(const Similarity& s) {
    std::array<double, 16> m{};
    for (std::size_t r = 0; r < 3; ++r) {  // (a row of the matrix is where an axis goes: a column of the rotation)
        const Vec3f& row = s.rotation.rows[r];
        m[0 * 4 + r] = double(row.x) * s.scale;
        m[1 * 4 + r] = double(row.y) * s.scale;
        m[2 * 4 + r] = double(row.z) * s.scale;
    }
    m[12] = s.translation.x;
    m[13] = s.translation.y;
    m[14] = s.translation.z;
    m[15] = 1.0;
    return m;
}

// ---- The mirrored copy ----

namespace {

std::vector<Vec3f> mirroredAll(std::vector<Vec3f> points) {
    for (Vec3f& p : points) p = mirrorPoint(p, 0, 0.0f);
    return points;
}

// A mesh's mirror image, each triangle's first two corners swapped so it faces out (mirrorRoot).
// Its polygons and render subdivision with it, so it is refined to the mirror image of the same surface.
std::shared_ptr<ScalpMesh> mirroredMesh(const ScalpMesh& mesh) {
    std::vector<ScalpMesh::Triangle> triangles = mesh.triangles();
    for (ScalpMesh::Triangle& t : triangles) std::swap(t[0], t[1]);
    auto swapped = [](auto corners) {
        for (std::size_t i = 0; i + 2 < corners.size(); i += 3) std::swap(corners[i], corners[i + 1]);
        return corners;
    };
    auto out = std::make_shared<ScalpMesh>(mirroredAll(mesh.points()), std::move(triangles));
    out->setPolygons(mesh.polygons());
    out->setRenderSubdivision(mesh.renderSubdivision(), mesh.renderSubdivisionFrom());
    if (mesh.hasUVs()) out->setCornerUVs(swapped(mesh.cornerUVs()));
    for (const std::string& name : mesh.colorSetNames()) out->setCornerColors(name, swapped(*mesh.cornerColors(name)));
    if (mesh.hasRest()) out->setRestPoints(mirroredAll(mesh.restPoints()));
    return out;
}

GuidesPtr mirroredCurves(const GuidesPtr& curves) {
    if (!curves) return curves;
    auto out = std::make_shared<GuideSet>(*curves);
    for (Guide& g : out->guides()) {
        g.points = mirroredAll(std::move(g.points));
        if (g.root.face >= 0) g.root = mirrorRoot(g.root);
    }
    return out;
}

// Every node of a graph, inside compounds' definitions too: `visit` gets the node, its params'
// specs and what a param is set to (else its default).
using NodeVisit = std::function<void(json& node, const json& specs, const std::function<json(const std::string&)>& valueOf)>;
void forEachNode(json& graph, const NodeVisit& visit, int depth = 0) {
    if (!graph.is_object() || depth > 16) return;
    const auto nodes = graph.find("nodes");
    if (nodes == graph.end() || !nodes->is_array()) return;
    for (json& node : *nodes) {
        if (!node.is_object()) continue;
        json specs;
        try {
            specs = json::parse(nodeSpecJson(node.dump())).value("params", json::array());
        } catch (const std::exception&) {
            continue;  // (an unknown node: as it is)
        }
        visit(node, specs, [&](const std::string& name) -> json {
            const auto params = node.find("params");
            if (params != node.end() && params->is_object() && params->contains(name)) return params->at(name);
            for (const json& p : specs) {
                if (p.value("name", std::string()) == name) return p.value("default", json());
            }
            return json();
        });
        if (node.value("type", std::string()) != "Compound" || !node.contains("params") || !node["params"].contains("definition")) continue;
        json& definition = node["params"]["definition"];
        if (definition.is_string()) {
            json d = json::parse(definition.get<std::string>(), nullptr, false);
            if (d.is_object() && d.contains("graph")) {
                forEachNode(d["graph"], visit, depth + 1);
                definition = d.dump();
            }
        } else if (definition.is_object() && definition.contains("graph")) {
            forEachNode(definition["graph"], visit, depth + 1);
        }
    }
}

// The graph's world directions (ParamSpec::worldDirection) mirrored in x: a vector's x flipped; a
// plane across x (Mirror's axis) on the other side of the world.
void mirrorGraphDirections(json& graph) {
    forEachNode(graph, [](json& node, const json& specs, const std::function<json(const std::string&)>& valueOf) {
        for (const json& p : specs) {
            if (!p.value("worldDirection", false)) continue;
            const std::string name = p.value("name", std::string());
            const json value = valueOf(name);
            if (value.is_array() && value.size() == 3 && value[0].is_number()) {
                if (value[0].get<double>() != 0.0) node["params"][name] = json::array({-value[0].get<double>(), value[1], value[2]});
            } else if (value == "x") {
                const json offset = valueOf("offset");
                if (offset.is_number() && offset.get<double>() != 0.0) node["params"]["offset"] = -offset.get<double>();
                const json side = valueOf("side");
                if (side == "positive" || side == "negative") node["params"]["side"] = side == "positive" ? "negative" : "positive";
            }
        }
    });
}

bool holdsSomething(const std::string& text) { return text.find_first_not_of(" \t\r\n{}[]") != std::string::npos; }

// How far from its guides' roots a graph grows hair: its Scatters' largest guideRadius (0: none sets one).
float growsRoundGuides(const std::string& graphJson) {
    if (!holdsSomething(graphJson)) return 0.0f;
    json graph = json::parse(graphJson, nullptr, false);
    float out = 0.0f;
    forEachNode(graph, [&out](json& node, const json&, const std::function<json(const std::string&)>& valueOf) {
        if (node.value("type", std::string()) != "Scatter") return;
        if (const json radius = valueOf("guideRadius"); radius.is_number()) out = std::max(out, radius.get<float>());
    });
    return out;
}

}  // namespace

void mirrorGroomFile(GroomFile& file, std::vector<std::string>* warnings) {
    GroomData& d = file.data;
    if (!d.scalp || d.scalp->triangleCount() == 0) throw GroomFileError("the groom has no scalp to mirror");
    try {
        const MeshPtr from = d.scalp;
        const MeshPtr onto = mirroredMesh(*from);
        if (!d.hierarchyJson.empty()) {
            GuideHierarchy h = GuideHierarchy::fromJson(d.hierarchyJson);
            if (const int levels = rootedSubdivision(h, *from)) {
                // Rooted on the scalp refined: mirrored there, then rooted on the mirrored scalp refined
                // the same (the same surface, its faces in another order).
                const MeshPtr refined = subdivideScalp(from, levels);
                h.mirrorOnto(*refined, *mirroredMesh(*refined), 0);
                h.evaluate(subdivideScalp(onto, levels).get());
            } else {
                h.mirrorOnto(*from, *onto, 0);
            }
            d.hierarchyJson = h.toJson();
        }
        if (!d.partsJson.empty()) {
            PartSet parts = PartSet::fromJson(d.partsJson);
            for (Part& part : parts.parts) {
                for (StrandRoot& r : part.points) r = mirrorRoot(r);
            }
            d.partsJson = parts.toJson();
        }
        if (!d.flowJson.empty()) {
            FlowSet flow = FlowSet::fromJson(d.flowJson);
            for (FlowPin& pin : flow.pins) {  // (its frame's first edge runs the other way on the mirror image)
                pin.root = mirrorRoot(pin.root);
                pin.local.x = -pin.local.x;
            }
            for (FlowSink& sink : flow.sinks) {
                sink.root = mirrorRoot(sink.root);
                sink.angle = -sink.angle;  // a whorl becomes the other one
            }
            d.flowJson = flow.toJson();
        }
        d.scalp = onto;
        d.scalpFingerprint = onto->topologyFingerprint();
        for (auto& [name, mesh] : d.scalps) {
            if (mesh) mesh = mirroredMesh(*mesh);
        }
        for (auto& [name, mesh] : d.meshes) {
            if (mesh) mesh = mirroredMesh(*mesh);
        }
        d.guides = mirroredCurves(d.guides);
        for (auto& [name, curves] : d.sceneCurves) curves = mirroredCurves(curves);
        if (holdsSomething(d.graphJson)) {
            json graph = json::parse(d.graphJson);
            mirrorGraphDirections(graph);
            d.graphJson = graph.dump();
        }
    } catch (const GroomFileError&) {
        throw;
    } catch (const std::exception& e) {
        throw GroomFileError(std::string("the groom could not be mirrored: ") + e.what());
    }
    if (warnings && holdsSomething(d.correctivesJson)) warnings->push_back("the mirrored side has no correctives");
    if (warnings && holdsSomething(d.sculptsJson)) warnings->push_back("the mirrored side has no sculpts");
    d.correctivesJson.clear();
    d.sculptsJson.clear();
    d.drivers = nullptr;
    d.driverBindJson.clear();
    file.scalpCache = {};
    file.guideCache = {};
    file.driverCache = {};
    file.simCaches.clear();
    file.referencePhotos.clear();
    file.transferMarkers.clear();
}

std::string mirroredSideName(const std::string& name) {
    static const std::pair<const char*, const char*> kEnds[] = {{"_L", "_R"}, {"_l", "_r"}, {"Left", "Right"}, {"left", "right"}};
    static const std::pair<const char*, const char*> kStarts[] = {{"L_", "R_"}, {"l_", "r_"}, {"Left", "Right"}, {"left", "right"}};
    auto swapped = [&](const std::string& from, const std::string& to, bool end) -> std::string {
        if (name.size() <= from.size() || name.compare(end ? name.size() - from.size() : 0, from.size(), from) != 0) return {};
        return end ? name.substr(0, name.size() - from.size()) + to : to + name.substr(from.size());
    };
    for (const bool end : {true, false}) {
        for (const auto& [a, b] : end ? kEnds : kStarts) {
            for (const std::string& out : {swapped(a, b, end), swapped(b, a, end)}) {
                if (!out.empty()) return out;
            }
        }
    }
    return name + "_mirrored";
}

std::vector<std::string> writeMirroredGroomFile(const std::string& path, const std::string& mirrored) {
    std::vector<GroomFile> grooms = readGroomFiles(path);
    std::vector<std::string> warnings;
    for (GroomFile& file : grooms) {
        mirrorGroomFile(file, &warnings);
        if (!file.name.empty()) file.name = mirroredSideName(file.name);
        if (!file.directory.empty()) file.searchPaths.insert(file.searchPaths.begin(), file.directory);
    }
    writeGroomFiles(mirrored, grooms);
    return warnings;
}

// ---- Hair kept to the patch ----

TransferOptions patchTransferOptions(float radius, const Vec3f& facing) {
    TransferOptions options;
    options.method = TransferMethod::Closest;
    options.reach = radius;
    options.along = facing;
    options.whole = !(facing.length() > 0.0f);
    return options;
}

std::string graphForScalpArea(const std::string& graphJson, double ratio) {
    if (!(ratio > 0.0) || !std::isfinite(ratio) || std::abs(ratio - 1.0) < 0.05) return graphJson;
    json graph = json::parse(holdsSomething(graphJson) ? graphJson : defaultGraphJson());
    bool changed = false;
    forEachNode(graph, [&](json& node, const json&, const std::function<json(const std::string&)>& valueOf) {
        const std::string type = node.value("type", std::string());
        if (type == "Scatter") {
            const json share = valueOf("scalpShare");
            const double was = share.is_number() ? share.get<double>() : 1.0, now = std::clamp(was / ratio, 0.0, 1.0);
            if (now == was) return;
            node["params"]["scalpShare"] = now;
            changed = true;
            return;
        }
        if (type != "Clump" || valueOf("clumpBy") != "count") return;
        const json count = valueOf("count");
        if (!count.is_number() || !(count.get<double>() > 0.0)) return;
        node["params"]["count"] = static_cast<std::int64_t>(std::llround(std::clamp(count.get<double>() * ratio, 1.0, 1.0e9)));
        changed = true;
    });
    return changed ? graph.dump() : graphJson;
}

std::string keepGroomToPatch(const std::string& graphJson, ScalpMaps& maps, const std::set<std::string>& projected,
                             const ScalpMapping& mapping, float radius, const MapProjectionFiles& files,
                             std::vector<std::string>* warnings) {
    const ScalpMesh &from = mapping.from(), &to = mapping.to();
    const double area = surfaceArea(from.points(), from.triangles());
    const std::string sized = graphForScalpArea(graphJson, area > 0.0 ? surfaceArea(to.points(), to.triangles()) / area : 1.0);
    std::string name = kPatchMap;
    for (int k = 2; maps.maps.count(name); ++k) name = kPatchMap + std::to_string(k);
    const std::string graph = graphKeptToMap(sized, name, projected);
    if (graph == sized) return sized;

    ScalpMapEntry entry;
    entry.kind = "vertices";
    entry.values = projectVertexMap(std::vector<float>(from.pointCount(), 1.0f), 1, mapping);
    const auto under = [&](std::int32_t v) { return entry.values[static_cast<std::size_t>(v)] > 0.0f; };
    if (std::all_of(entry.values.begin(), entry.values.end(), [](float v) { return v > 0.0f; })) return sized;
    // The faces the patch lies over: too big beside it, a value per vertex cannot draw its edge.
    float edge = 0.0f;
    std::size_t over = 0;
    for (const ScalpMesh::Triangle& t : to.triangles()) {
        if (!under(t[0]) && !under(t[1]) && !under(t[2])) continue;
        const auto& p = to.points();
        edge += (p[static_cast<std::size_t>(t[0])] - p[static_cast<std::size_t>(t[1])]).length();
        ++over;
    }
    const bool coarse = over == 0 || edge / static_cast<float>(over) > 0.35f * radius;
    if (coarse && to.hasUVs() && files.write) {
        try {
            ScalpMesh source(from.points(), from.triangles());  // (any UVs: the image is white all over)
            source.setCornerUVs(std::vector<ScalpMesh::UV>(from.triangleCount() * 3, ScalpMesh::UV{0.5f, 0.5f}));
            const Texture white(1, 1, std::vector<float>(4, 1.0f));
            constexpr int kPixels = 2048;
            ScalpMapEntry image;
            image.kind = "texture";
            image.texture = files.write(name, projectTexture(white, 1, mapping.onMeshes(source, to), kPixels, kPixels));
            maps.maps[name] = image;
            return graph;
        } catch (const std::exception& e) {
            if (warnings) warnings->push_back(std::string("the patch's edge is kept per vertex: ") + e.what());
        }
    }
    if (over == 0 && warnings) warnings->push_back("the mesh's faces are bigger than the patch: no hair grows there. Subdivide the mesh, or give it UVs");
    maps.maps[name] = entry;
    return graph;
}

std::string graphKeptToMap(const std::string& graphJson, const std::string& map, const std::set<std::string>& kept) {
    json graph = json::parse(holdsSomething(graphJson) ? graphJson : defaultGraphJson());
    if (!graph.contains("nodes") || !graph.at("nodes").is_array()) return graphJson;
    if (!graph.contains("connections") || !graph.at("connections").is_array()) graph["connections"] = json::array();
    std::set<std::string> names, keptBy;  // (keptBy: the Map nodes reading one of `kept`)
    for (const json& node : graph.at("nodes")) {
        const std::string name = node.value("name", std::string());
        names.insert(name);
        const std::string read = node.value("type", std::string()) != "Map" ? std::string()
                                                                            : node.value("params", json::object()).value("name", std::string("mask"));
        if (kept.count(read)) keptBy.insert(name);
    }
    std::vector<std::string> scatters;
    for (const json& node : graph.at("nodes")) {
        if (node.value("type", std::string()) != "Scatter") continue;
        const std::string name = node.value("name", std::string());
        const json density = node.value("params", json::object()).value("density", json());
        bool has = density.is_object() && density.contains("colorSet") && density["colorSet"].is_string() &&
                   kept.count(density["colorSet"].get<std::string>()) != 0;
        for (const json& c : graph.at("connections")) {
            has = has || (c.value("to", std::string()) == name && c.value("input", std::string()) == "density" &&
                          keptBy.count(c.value("from", std::string())) != 0);
        }
        if (!has) scatters.push_back(name);
    }
    if (scatters.empty()) return graphJson;
    auto freeName = [&](const std::string& base) {
        std::string name = base;
        for (int k = 2; names.count(name); ++k) name = base + std::to_string(k);
        names.insert(name);
        return name;
    };
    auto nodeNamed = [&](const std::string& name) -> json& {
        for (json& node : graph.at("nodes")) {
            if (node.value("name", std::string()) == name) return node;
        }
        throw std::invalid_argument("graphKeptToMap: no node " + name);
    };
    auto beside = [&](const std::string& name, double dx, double dy) {
        const json ui = nodeNamed(name).value("ui", json::object());
        return json{{"x", ui.value("x", 0.0) + dx}, {"y", ui.value("y", 0.0) + dy}};
    };
    auto expose = [&](const std::string& name, const char* param) {
        json& node = nodeNamed(name);
        json inputs = node.value("paramInputs", json::array());
        if (std::find(inputs.begin(), inputs.end(), json(param)) == inputs.end()) inputs.push_back(param);
        node["paramInputs"] = inputs;
    };
    const std::string mapNode = freeName(map);
    graph["nodes"].push_back({{"name", mapNode}, {"type", "Map"}, {"params", {{"name", map}}}, {"ui", beside(scatters.front(), -260.0, 160.0)}});
    for (const std::string& scatter : scatters) {
        const json density = nodeNamed(scatter).value("params", json::object()).value("density", json());
        bool driven = density.is_object() || density.is_string();
        for (const json& c : graph.at("connections")) {
            driven = driven || (c.value("to", std::string()) == scatter && c.value("input", std::string()) == "density");
        }
        if (!driven) {
            expose(scatter, "density");
            graph["connections"].push_back({{"from", mapNode}, {"to", scatter}, {"input", "density"}});
            continue;
        }
        const std::string cull = freeName(map + "Edge");
        graph["nodes"].push_back({{"name", cull}, {"type", "Cull"}, {"paramInputs", {"keep"}}, {"ui", beside(scatter, 120.0, 90.0)}});
        for (json& c : graph["connections"]) {
            if (c.value("from", std::string()) == scatter) c["from"] = cull;
        }
        if (graph.value("output", std::string()) == scatter) graph["output"] = cull;
        graph["connections"].push_back({{"from", scatter}, {"to", cull}, {"input", "strands"}});
        graph["connections"].push_back({{"from", mapNode}, {"to", cull}, {"input", "keep"}});
    }
    return graph.dump();
}

}  // namespace groomlab
