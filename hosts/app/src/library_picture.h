// SPDX-License-Identifier: Apache-2.0
#pragma once

// A library asset's picture (groom_library.h "The picture"): its grooms alone, every strand, on
// their scalps, on nothing, lit and seen as every host's; drawn at twice its size in the viewport's
// own renderer, many frames together, and filtered down, so no strand is jagged.

#include <vector>

#include <QImage>

#include "camera.h"
#include "groomlab/groom_session.h"

namespace groomlab::app {

struct PictureGroom {
    StrandsPtr strands;  // null: no hair
    HairLook look;
    MeshPtr scalp;
};
// Square, with a clear background. `view`: seen through this camera, else as every asset is (the
// core's groomAssetView). Null where nothing can be drawn (no GPU).
QImage libraryPicture(const std::vector<PictureGroom>& grooms, const OrbitCamera* view = nullptr);

}  // namespace groomlab::app
