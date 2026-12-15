// SPDX-License-Identifier: Apache-2.0
// A library groom as one of the document's (groom_document.h "The Groom Library"): made from what
// the asset's file holds, its files the document's own, on its own scalp or a mesh of the scene.
#include "groom_document.h"

#include <filesystem>
#include <stdexcept>

#include "groomlab/asset_files.h"
#include "groomlab/groom_library.h"
#include "groomlab/groom_package.h"

namespace groomlab::app {

MeshPtr plainScalp(const ScalpMesh& scalp) {
    auto plain = std::make_shared<ScalpMesh>(scalp);
    for (const std::string& set : scalp.colorSetNames()) plain->removeColorSet(set);
    return plain;
}

namespace {

// `file` (a groom on the same points and faces) on `mesh`, its painted vertex maps its own.
void standOn(GroomFile& file, const GroomMesh& mesh) {
    auto scalp = std::make_shared<ScalpMesh>(*plainScalp(*mesh.scalp));
    const ScalpMesh& own = *file.data.scalp;
    for (const std::string& set : own.colorSetNames()) scalp->setCornerColors(set, *own.cornerColors(set));
    file.data.scalp = scalp;
    file.data.scalpFingerprint = scalp->topologyFingerprint();
    file.scalpCache = mesh.cache;
    file.source = mesh.source;
}

}  // namespace

GroomMesh GroomDocument::mesh() const {
    GroomMesh out{file().data.scalp, file().scalpCache, file().source};
    const std::filesystem::path cache = std::filesystem::u8path(out.cache.file);
    if (!cache.empty() && cache.is_relative()) {
        const std::string folder = !file().directory.empty() ? file().directory : std::filesystem::u8path(path_).parent_path().u8string();
        out.cache.file = (std::filesystem::u8path(folder) / cache).lexically_normal().generic_u8string();
    }
    return out;
}

MeshPtr GroomDocument::meshNow() { return scene_->scalpAt(time_); }

std::unique_ptr<GroomDocument> GroomDocument::fromLibrary(GroomFile file, const std::string& name, const std::string& documentPath,
                                                          const GroomMesh* on, std::vector<std::string>* warnings) {
    if (!file.data.scalp) throw std::runtime_error("the library's groom has no scalp");
    convertUpAxis(file, "Y");
    std::string root, maps, files, base;
    if (documentPath.empty()) {
        root = newUntitledFolder();
        maps = root + "/masks/" + fileSafeName(name);
        files = root + "/files/" + fileSafeName(name);
    } else {
        base = std::filesystem::absolute(std::filesystem::u8path(documentPath)).parent_path().generic_u8string();
        maps = groomFileFolder(documentPath, name, "masks");
        files = groomFileFolder(documentPath, name, "files");
    }
    takeGroomFiles(file, maps, files, base, warnings);
    if (on) standOn(file, *on);
    file.name = name;
    auto groom = std::unique_ptr<GroomDocument>(new GroomDocument(std::move(file), documentPath));
    groom->untitledRoot_ = root;
    groom->dirty_ = true;
    return groom;
}

std::string GroomDocument::moveOnto(const GroomMesh& mesh) {
    if (!mesh.scalp || mesh.scalp->topologyFingerprint() != scene_->file().data.scalp->topologyFingerprint()) {
        return "the mesh is another than the groom's scalp";
    }
    GroomFile file = currentFile();
    // (The size it has now, whatever the pose does to the area it is measured by.)
    const double was = restSurfaceArea(*file.data.scalp), now = restSurfaceArea(*mesh.scalp);
    if (file.data.scaleReference > 0.0 && was > 0.0 && now > 0.0) file.data.scaleReference *= now / was;
    standOn(file, mesh);
    return replaceScene(std::move(file));
}

}  // namespace groomlab::app
