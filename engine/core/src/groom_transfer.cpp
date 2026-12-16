// SPDX-License-Identifier: Apache-2.0
#include "groomlab/groom_transfer.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "groomlab/flow.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/guide_set.h"
#include "groomlab/parts.h"
#include "groomlab/patch_placement.h"
#include "groomlab/subdivision.h"
#include "groomlab/transfer_markers_edit.h"

namespace groomlab {

TransferOptions preparedTransferOptions(TransferOptions options, bool fitSize, bool scaleWithScalp, const ScalpMesh& from,
                                        const ScalpMesh& to) {
    if (fitSize && scaleWithScalp) options.keepLengths = true;
    if (!options.markers.empty()) options.markers = snapTransferMarkers(options.markers, from, to);
    const std::string requirement = markerRequirement(options.method, options.markers.size());
    if (!requirement.empty()) throw std::invalid_argument(requirement);
    return options;
}

int rootedSubdivision(const GuideHierarchy& hierarchy, const ScalpMesh& scalp) {
    const std::uint64_t bound = hierarchy.boundTopology();
    if (bound == 0 || scalp.triangleCount() == 0 || bound == scalp.topologyHash()) return 0;
    const MeshPtr cage(MeshPtr(), &scalp);  // (not owned: read here alone)
    std::size_t triangles = scalp.triangleCount();
    for (int levels = 1; levels <= kMaxSubdivisionLevels; ++levels) {
        triangles *= 4;
        if (triangles > 8000000) break;  // (no scalp is refined so far)
        if (subdivideScalp(cage, levels)->topologyHash() == bound) return levels;
    }
    return 0;
}

namespace {
// The guides where they stand on `scalp`, refined as they are rooted (`levels`, rootedSubdivision).
void evaluateAsRooted(GuideHierarchy& hierarchy, const ScalpMesh& scalp, int levels) {
    if (levels > 0) {
        hierarchy.evaluate(subdivideScalp(MeshPtr(MeshPtr(), &scalp), levels).get());
    } else {
        hierarchy.evaluate(&scalp);
    }
}
}  // namespace

std::string boundHierarchyJson(const std::string& hierarchyJson, const ScalpMesh& scalp) {
    if (hierarchyJson.empty() || scalp.triangleCount() == 0) return hierarchyJson;
    GuideHierarchy h = GuideHierarchy::fromJson(hierarchyJson);
    const bool bound = std::all_of(h.guides().begin(), h.guides().end(),
                                   [](const HierarchyGuide& g) { return g.followsParent() || !g.rootLocal.empty(); });
    if (bound) return hierarchyJson;
    h.evaluate(&scalp);
    return h.toJson();
}

MovedScalp movedScalp(const ScalpMesh& scalp, const std::string& hierarchyJson, const GuidesPtr& guides,
                      const std::function<Vec3f(const Vec3f&)>& moved, double groomScale, bool scaling) {
    MovedScalp out;
    std::vector<Vec3f> points = scalp.points();
    for (Vec3f& p : points) p = moved(p);
    auto mesh = std::make_shared<ScalpMesh>(scalp.withPoints(std::move(points)));
    mesh->setRestPoints({});
    out.scalp = mesh;
    if (!hierarchyJson.empty() && scalp.triangleCount() > 0) {
        // The guides bound where they were made, then read again where the scalp lies now: their points
        // come along too, for a host that reads the scalp at another subdivision than they are rooted
        // on (it keeps the points and roots them anew).
        GuideHierarchy h = GuideHierarchy::fromJson(hierarchyJson);
        const int levels = rootedSubdivision(h, scalp);
        h.setScale(static_cast<float>(groomScale));
        evaluateAsRooted(h, scalp, levels);
        const double was = restSurfaceArea(scalp), is = restSurfaceArea(*mesh);
        if (scaling && was > 0.0 && is > 0.0) h.setScale(static_cast<float>(groomScale * std::sqrt(is / was)));
        evaluateAsRooted(h, *mesh, levels);
        out.hierarchyJson = h.toJson();
    } else {
        out.hierarchyJson = hierarchyJson;
    }
    out.guides = guides;
    if (guides && !guides->empty()) {
        auto there = std::make_shared<GuideSet>(*guides);
        for (Guide& g : there->guides()) {
            for (Vec3f& p : g.points) p = moved(p);
        }
        out.guides = there;
    }
    return out;
}

GroomTransferTexts transferGroomTexts(const std::string& hierarchyJson, const std::string& partsJson, const std::string& flowJson,
                                      const ScalpMapping& mapping, double groomScale, std::vector<std::string>* warnings) {
    GroomTransferTexts out;
    if (!hierarchyJson.empty()) {
        GuideHierarchy h = GuideHierarchy::fromJson(hierarchyJson);
        h.setScale(static_cast<float>(groomScale));  // moved as shown: the groom keeps its scale
        // Rooted on the scalp refined: read there first, so they leave from where they stand on it now.
        if (const int levels = rootedSubdivision(h, mapping.from())) evaluateAsRooted(h, mapping.from(), levels);
        h.transfer(mapping);
        out.guidesMoved = h.guides().size();
        out.hierarchyJson = h.toJson();
    }
    if (!partsJson.empty()) {
        const PartSet parts = PartSet::fromJson(partsJson);
        const PartSet moved = parts.transferred(mapping);
        if (moved.parts.size() < parts.parts.size() && warnings) warnings->push_back("some parts fell apart on the new scalp and were dropped");
        out.partsJson = moved.empty() ? std::string() : moved.toJson();
    }
    if (!flowJson.empty()) {
        const FlowSet flow = FlowSet::fromJson(flowJson);
        const FlowSet moved = flow.transferred(mapping);
        if ((moved.pins.size() < flow.pins.size() || moved.sinks.size() < flow.sinks.size()) && warnings) {
            warnings->push_back("some flow arrows did not fit the new scalp and were dropped");
        }
        out.flowJson = moved.empty() ? std::string() : moved.toJson();
    }
    if (mapping.uvMisses() > 0 && warnings) {
        warnings->push_back(std::to_string(mapping.uvMisses()) + " roots found no matching UV on the new scalp and went to the closest point");
    }
    return out;
}

std::optional<TransferredScale> transferredScale(bool scaling, double groomScale, double oldArea, double newArea, bool fitSize) {
    if (!scaling || !(groomScale > 0.0) || !(newArea > 0.0)) return std::nullopt;
    TransferredScale out;
    out.scale = groomScale;
    if (fitSize && oldArea > 0.0) out.scale *= std::sqrt(newArea / oldArea);
    out.reference = newArea / (out.scale * out.scale);
    return out;
}

std::vector<std::string> dropVertexMaps(ScalpMaps& maps) {
    std::vector<std::string> dropped;
    for (auto it = maps.maps.begin(); it != maps.maps.end();) {
        if (it->second.kind == "vertices") {
            dropped.push_back(it->first);
            it = maps.maps.erase(it);
        } else {
            ++it;
        }
    }
    return dropped;  // (the maps' order: by name)
}

void poseGroomFile(GroomFile& file, const Similarity& pose) {
    // 1x on the scalp as it was: a file that names no area is read so, and the pose's size is then its scale.
    if (!(file.data.scaleReference > 0.0)) file.data.scaleReference = restSurfaceArea(*file.data.scalp);
    const MovedScalp there = movedScalp(*file.data.scalp, file.data.hierarchyJson, file.data.guides, [&pose](const Vec3f& p) { return pose.apply(p); },
                                        groomFileScale(file.data), file.data.scaleSource != ScaleSource::Off);
    file.data.scalp = there.scalp;
    file.data.hierarchyJson = there.hierarchyJson;
    file.data.guides = there.guides;
}

double groomFileScale(const GroomData& data) {
    const double area = data.scalp ? restSurfaceArea(*data.scalp) : 0.0;
    if (data.scaleSource == ScaleSource::Off || !(area > 0.0) || !(data.scaleReference > 0.0)) return 1.0;
    const double k = std::sqrt(area / data.scaleReference);
    return std::abs(k - 1.0) < 1e-4 ? 1.0 : k;  // (as the session measures it)
}

void moveGroomFile(GroomFile& given, const ScalpMesh& scalp, const TransferOptions& asked, double groomScale, bool maps,
                   const MapProjectionFiles& files, std::vector<std::string>* warnings) {
    GroomFile file = given;
    const MeshPtr from = file.data.scalp;
    if (!from || from->triangleCount() == 0) throw std::invalid_argument("the groom has no scalp to move from");
    if (scalp.triangleCount() == 0) throw std::invalid_argument("the new scalp has no triangles");
    const bool scaling = file.data.scaleSource != ScaleSource::Off;
    const TransferOptions options = preparedTransferOptions(asked, asked.fitSize, scaling, *from, scalp);
    const ScalpMapping mapping(*from, scalp, options, warnings);
    if (!options.markers.empty()) file.transferMarkers = options.markers;
    const GroomTransferTexts moved = transferGroomTexts(file.data.hierarchyJson, file.data.partsJson, file.data.flowJson, mapping, groomScale, warnings);
    file.data.hierarchyJson = moved.hierarchyJson;
    file.data.partsJson = moved.partsJson;
    file.data.flowJson = moved.flowJson;

    // The maps through the same mapping.
    ScalpMaps projected = scalpMapsFromGroomData(file.data);
    if (maps) {
        const std::vector<std::string> names = projectScalpMaps(projected, {}, mapping, files, warnings);
        // A groom set down by hand (a reach): its hair kept to where it lies (patch_placement.h).
        if (options.reach > 0.0f) {
            file.data.graphJson = keepGroomToPatch(file.data.graphJson, projected, {names.begin(), names.end()}, mapping, options.reach, files, warnings);
        }
    } else {
        for (const std::string& name : dropVertexMaps(projected)) {
            if (warnings) warnings->push_back("the vertex map " + name + " was dropped (not projected)");
        }
    }

    // The new scalp with the projected vertex maps as its color sets, as a file keeps them.
    auto mesh = std::make_shared<ScalpMesh>(scalp.points(), scalp.triangles());
    if (scalp.hasUVs()) mesh->setCornerUVs(scalp.cornerUVs());
    mesh->setPolygons(scalp.polygons());  // what Catmull-Clark refines
    // Scalp Subdivision as it was (the new scalp's own level when the old one had none).
    const ScalpMesh& smooth = from->renderSubdivision() > 0 ? *from : scalp;
    mesh->setRenderSubdivision(smooth.renderSubdivision(), smooth.renderSubdivisionFrom());
    for (const std::string& set : scalp.colorSetNames()) {
        if (const auto* colors = scalp.cornerColors(set)) mesh->setCornerColors(set, *colors);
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
    file.data.scalpFingerprint = mesh->topologyFingerprint();
    file.scalpCache = {};
    file.guideCache = {};
    file.simCaches.clear();
    file.data.followScalp = false;
    if (const auto scale = transferredScale(scaling, groomScale, restSurfaceArea(*from), restSurfaceArea(*mesh), options.fitSize)) {
        file.data.scaleReference = scale->reference;
    }
    // Flat guides (an older file's curves): where they are, rooted on the new scalp.
    if (file.data.guides && !file.data.guides->empty()) {
        auto guides = std::make_shared<GuideSet>(*file.data.guides);
        guides->rootOnMesh(*mesh);
        file.data.guides = guides;
    }
    given = std::move(file);
}

}  // namespace groomlab
