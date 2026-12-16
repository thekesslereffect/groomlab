// SPDX-License-Identifier: Apache-2.0
// A library groom as one of the document's (groom_document.h "The Groom Library"): made from what
// the asset's file holds, its files the document's own, on its own scalp or a mesh of the scene.
#include "groom_document.h"

#include <filesystem>
#include <stdexcept>

#include "groomlab/asset_files.h"
#include "groomlab/groom_library.h"
#include "groomlab/groom_link.h"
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

// ---- Linked ---------------------------------------------------------------------------------------

void GroomDocument::setLink(const std::string& link) {
    link_ = link;
    linkRefusal_.clear();
    try {
        const GroomLink to = groomLinkFromJson(link);
        if (to.linked()) linkRefusal_ = linkedGroomRefusal(to);
    } catch (const std::invalid_argument&) {  // (no link this GroomLab reads: the groom is edited as any other)
    }
}

std::string GroomDocument::movedLink(const TransferOptions& options, const ScalpMesh& from, const ScalpMesh& to) const {
    const GroomLink link = groomLinkFromJson(link_);
    const std::optional<GroomAsset> asset = findLinkedAsset(link, groomLibraryDirs());
    if (!asset) throw std::runtime_error(link.name + " is not in the library: make the groom local first");
    return groomLinkToJson(movedGroomLink(link, options, from, readGroomFiles(asset->path), "Y", &to));
}

std::string GroomDocument::updateFromLibrary(const GroomAsset& asset, std::vector<std::string>* warnings) {
    commitPreview();
    const auto before = std::make_shared<const GroomFile>(currentFile());
    std::shared_ptr<const GroomFile> after;
    try {
        const std::string base = path_.empty() ? std::string() : std::filesystem::absolute(std::filesystem::u8path(path_)).parent_path().generic_u8string();
        after = std::make_shared<const GroomFile>(updatedLinkedGroom(*before, asset, groomFolder("masks"), groomFolder("files"), base, warnings));
    } catch (const std::exception& e) {
        return e.what();
    }
    if (const std::string error = setScene(*after); !error.empty()) return error;
    Edit edit;
    edit.label = "update from library";
    edit.file = std::make_pair(before, after);
    record(std::move(edit));
    return {};
}

void GroomDocument::makeLocal() {
    if (link_.empty()) return;
    Edit edit;
    edit.label = "make local";
    edit.side = true;
    edit.link = std::make_pair(link_, std::string());
    setLink({});
    record(std::move(edit));
    dirty_ = true;
}

}  // namespace groomlab::app
