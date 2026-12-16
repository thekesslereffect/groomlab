// SPDX-License-Identifier: Apache-2.0
#pragma once

// Transfer Groom to Scalp, every host's (Maya's groomLabTransfer, the Blender helper's transfer,
// the app's transferToScalp): the options prepared the one way, then the groom's guides, parts and
// flow moved through the mapping. Each host keeps its own undo and how it stores the texts; the
// maps go through projectScalpMaps (scalp_paint.h).

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "groomlab/graph.h"
#include "groomlab/groom_file.h"
#include "groomlab/scalp_maps.h"
#include "groomlab/scalp_mesh.h"
#include "groomlab/scalp_paint.h"
#include "groomlab/transfer.h"

namespace groomlab {

class GuideHierarchy;

// The options as every host prepares them: fitting the size while the groom scales with its scalp
// keeps the guides' lengths (the groom's scale grows them; the mapping only turns them); the
// markers snapped onto both scalps; the method's need of markers checked (markerRequirement).
// Throws std::invalid_argument with the reason.
TransferOptions preparedTransferOptions(TransferOptions options, bool fitSize, bool scaleWithScalp, const ScalpMesh& from,
                                        const ScalpMesh& to);

// The Catmull-Clark levels the guides' roots are on: they may be rooted on `scalp` refined (a Scalp
// node's subdivision, subdivision.h), whose faces are not the scalp's. 0: the scalp itself, or a mesh
// that is neither.
int rootedSubdivision(const GuideHierarchy& hierarchy, const ScalpMesh& scalp);

// A guide hierarchy's text with every guide rooted on `scalp`, the mesh it was made on: guides drawn
// or given as curves are bound to the scalp when they are first evaluated, and until then the text
// keeps points alone, which stay behind when the scalp is moved. The same text when they all are.
std::string boundHierarchyJson(const std::string& hierarchyJson, const ScalpMesh& scalp);

// A groom's scalp moved by `moved` (a point to where it goes) and everything that lies on it with it:
// where a library groom stands before its transfer (set down by hand, or from another object's
// space). The guides of `hierarchyJson` are bound where they were made, on the scalp as they are
// rooted on it (rootedSubdivision), and follow it, their points too; the flat guides' points are
// moved as well. The scalp's rest pose goes: its size is the size it lies at. `groomScale`: the scale
// the groom is shown at before; `scaling`: it grows with the scalp.
struct MovedScalp {
    MeshPtr scalp;
    std::string hierarchyJson;
    GuidesPtr guides;
};
MovedScalp movedScalp(const ScalpMesh& scalp, const std::string& hierarchyJson, const GuidesPtr& guides,
                      const std::function<Vec3f(const Vec3f&)>& moved, double groomScale = 1.0, bool scaling = false);

// The groom's texts after the move (empty in, empty out).
struct GroomTransferTexts {
    std::string hierarchyJson, partsJson, flowJson;
    std::size_t guidesMoved = 0;
};
// The guides (moved as shown: at the groom's scale `groomScale`), the parts and the flow through
// `mapping`; what fell off the new scalp, and the roots that found no matching UV, in `warnings`.
GroomTransferTexts transferGroomTexts(const std::string& hierarchyJson, const std::string& partsJson, const std::string& flowJson,
                                      const ScalpMapping& mapping, double groomScale, std::vector<std::string>* warnings = nullptr);

// The groom's scale after a transfer, every host's: a groom scaled with its scalp (`scaling`, at
// scale `groomScale` k) keeps the size shown (the new scalp k times its 1x), or with `fitSize` grows
// with the area (k * sqrt(newArea / oldArea): the new scalp the old one resized). `scale` is that
// target, `reference` the scale reference it gives on the new scalp (newArea / scale^2). None: the
// reference stays as it is (a groom not scaled with its scalp, no area to measure).
struct TransferredScale {
    double scale = 1.0;
    double reference = 0.0;
};
std::optional<TransferredScale> transferredScale(bool scaling, double groomScale, double oldArea, double newArea, bool fitSize);

// A transfer that does not project the maps, every host's: vertex maps cannot fit another scalp,
// so they go (their names back, sorted); texture maps keep their image on the new scalp's UVs.
std::vector<std::string> dropVertexMaps(ScalpMaps& maps);

// ---- A whole groom file ----
// A library groom set down by hand, with its own scalp (the hair on it as it is, as big as the
// pose makes it): movedScalp's.
void poseGroomFile(GroomFile& file, const Similarity& pose);
// The scale a groom of a file is shown at on the scalp it has (GroomSession::groomScale).
double groomFileScale(const GroomData& data);
// The groom of `file` moved to `scalp`, shown at `groomScale` before: guides, parts, flow, maps
// (`maps`: projected through `files`, else the vertex maps go), its hair kept to the patch when the
// options have a reach, its scale. What cannot follow to other faces goes: the animation caches and
// the simulation's bakes. The app's transfer and a linked groom's update (groom_link.h). Throws
// std::exception with the reason, `file` then unchanged.
void moveGroomFile(GroomFile& file, const ScalpMesh& scalp, const TransferOptions& options, double groomScale, bool maps,
                   const MapProjectionFiles& files, std::vector<std::string>* warnings = nullptr);

}  // namespace groomlab
