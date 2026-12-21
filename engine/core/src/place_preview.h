// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "groomlab/brush.h"

namespace groomlab {

struct BrushToolSettings;

// Internal to placement. Read the neighbors from the groom but bind the preview
// to the scalp on a temporary hierarchy with a single primary guide.
std::vector<Vec3f> previewPrimary(const GuideHierarchy& source, GroupId group, const ScalpMesh& scalp,
                                  const PlaceSettings& settings, const SurfacePoint& at);
std::vector<std::vector<Vec3f>> previewPlacement(const GuideHierarchy& source, const ScalpMesh& scalp,
                                                 const BrushToolSettings& settings, const SurfacePoint& at);

}  // namespace groomlab
