// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "groomlab/graph.h"

namespace groomlab {

// Display-only source on Interpolate. Never adds a channel to exported hair.
inline constexpr char kGuideRegions[] = "guideRegions";
std::vector<float> guideRegions(const Operator& op, const StrandsPtr& output);

}  // namespace groomlab
