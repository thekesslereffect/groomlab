// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <maya/MArgList.h>
#include <maya/MPxCommand.h>
#include <maya/MSyntax.h>

namespace groomlab::maya {

// groomLabUnfoldPlates [groomLabShape]: the groom's Voronoi scale plates' shells unfolded by Maya's
// own Unfold3D (u3dUnfold), each laid back as the core lays its own (finishPlateUvs: the back within
// the front) and kept (plate_uvs.h), so the ToMesh nodes' meshes made after (outMesh, Export Mesh)
// lay out those. Mesh in Scene and Export Mesh run it first. Plates already unfolded are skipped.
// Returns how many it unfolded.
class UnfoldPlatesCmd : public MPxCommand {
public:
    static const char* kName;
    static void* creator();
    static MSyntax newSyntax();

    MStatus doIt(const MArgList& args) override;
    bool isUndoable() const override { return false; }
};

}  // namespace groomlab::maya
