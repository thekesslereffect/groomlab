// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "groomlab/math.h"

namespace groomlab {

using Uv = std::array<float, 2>;

// Moves and shrinks (never grows) a UV shell, `points` (the edges between them `edges`), so all of
// it lies inside the triangles `outer` (three corners each): its middle (its box's) at the place
// deepest inside them, then as large as fits, up to as it was. A scale's back shell kept within its
// front's outline (issue 186). Nothing done with no triangles or no points.
void fitShellInside(const std::vector<Uv>& outer, std::vector<Uv>& points, const std::vector<std::array<std::uint32_t, 2>>& edges);

// ---- A host's own unfold of the Voronoi plates (issue 186) --------------------------------------
// Maya unfolds each plate's shells with its Unfold3D (groomLabUnfoldPlates, run by Mesh in Scene and
// Export Mesh); Blender is to use its own (a minimum-stretch unwrap) the same way; the app keeps the
// core's (voronoi_scales.cpp unfoldPlateUvs). What a host made is kept here by plate (its
// ScaleMesh::Scale::uvKey: its geometry and its UVs as the core made them), and voronoiScaleMesh puts
// it in for the core's: every mesh made after (the live mesh, an export) lays out those. Kept while
// the library is loaded (made again from the scene: not the groom's data). Thread safe.
bool findPlateUvs(std::uint64_t key, std::vector<Uv>* uvs);
void storePlateUvs(std::uint64_t key, std::vector<Uv> uvs);
// Changes with each store: a mesh made before it may lack them (a host's mesh key takes it in).
std::uint64_t plateUvsGeneration();

// A host's unfold of one plate (`unfolded`, per vertex: each shell its own scale and place) made its
// layout as the core's (`laid`, per vertex, 0-1): each shell (triangles joined by their vertices)
// turned and moved onto the core's (one scale for all, the core's total area: one texel density);
// the back (the shell facing away from `up`, the plate's own up, by `points`) within the front (the
// largest other), as fitShellInside; into 0-1 as the core does. `laid` back for anything amiss.
std::vector<Uv> finishPlateUvs(const std::vector<std::uint32_t>& triangles, const std::vector<Vec3f>& points, const Vec3f& up,
                               const std::vector<Uv>& laid, const std::vector<Uv>& unfolded);

}  // namespace groomlab
