// SPDX-License-Identifier: Apache-2.0
#pragma once

// Voronoi scales (the Scales node's shape voronoi): non-directional plates fitted tight to their
// neighbours, as on a lizard's head or a crocodile's back. Each strand's root is a cell's site; the
// cells tile the skin (a power diagram on each site's tangent plane: a larger cell, by its size,
// takes room from the smaller ones round it, their shared edges still meeting), `gap` apart. Each
// cell is then a plate: its outline with rounded corners, a wall `thickness` high, a bevelled top
// edge and a domed top (bulge), laid onto the skin (each vertex at its height above the surface
// under it). Cell types: classic (straight edges), stretched (long along the flow) and organic
// (edges wavering, both sides of an edge alike so the cells still fit); relax evens them toward a
// honeycomb. With symmetry the cells on one side of an axis' plane mirror the other side's (where
// `affect` has them), and along the plane some sit on it (centerLine) instead of pairing across it.
// Every host draws and renders the result as it does the plates (ScaleMesh, scales.h).

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "groomlab/instances.h"
#include "groomlab/scales.h"

namespace groomlab {

class ScalpMesh;

struct VoronoiScaleSources {
    // A strand's color at `t` (0 at the cell's middle, 1 at its rim: HairColor's root to tip).
    std::function<std::array<float, 3>(std::uint64_t strand, float t)> colorAt;
    // The scalp's uv at a strand's root.
    std::function<std::array<float, 2>(std::uint64_t strand)> rootUv;
};

// The cells' mesh: `cells` the placed Voronoi instances of `set` (InstanceSet::resolve, on `skin`:
// the mesh the strands are rooted on; null: each cell flat on its site's tangent plane). `flat`:
// each cell one flat polygon at its top's height (the viewport's quick preview). A cell with no
// room left (its neighbours outweigh it) is left out. Parallel inside, the same output as serial.
ScaleMesh voronoiScaleMesh(const std::vector<InstanceSet::Placed>& cells, const InstanceSet& set, const ScalpMesh* skin,
                           bool flat, const VoronoiScaleSources& sources = {});

}  // namespace groomlab
