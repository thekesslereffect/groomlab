// SPDX-License-Identifier: Apache-2.0
#include "groomlab/groom_transfer.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "groomlab/flow.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/guide_set.h"
#include "groomlab/parts.h"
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
                      const std::function<Vec3f(const Vec3f&)>& moved) {
    MovedScalp out;
    out.hierarchyJson = boundHierarchyJson(hierarchyJson, scalp);  // (guides never evaluated yet: they come along)
    std::vector<Vec3f> points = scalp.points();
    for (Vec3f& p : points) p = moved(p);
    auto mesh = std::make_shared<ScalpMesh>(scalp.withPoints(std::move(points)));
    mesh->setRestPoints({});
    out.scalp = mesh;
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

}  // namespace groomlab
