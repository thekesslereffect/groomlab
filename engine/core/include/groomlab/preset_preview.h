// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace groomlab {

// A self-contained strand preset on the same small lock in every host. No live session or edits.
// Throws for presets needing a particular scene, maps, guide groups or other geometry.
std::vector<std::uint8_t> presetPreviewPng(const std::string& presetJson);

}  // namespace groomlab
