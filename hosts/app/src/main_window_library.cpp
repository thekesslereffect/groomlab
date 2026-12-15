// SPDX-License-Identifier: Apache-2.0
// The Groom Library in the document (main_window.h "The Groom Library"): what a library groom can
// stand on here, the asset brought in on it, set down by hand, and the document's grooms saved.
// What is where in the library and how a groom goes on a mesh is the core's (groom_library.h,
// groom_placing.h), every host's; its window: library_window.h.
#include "main_window_internal.h"

#include <algorithm>
#include <filesystem>
#include <set>
#include <stdexcept>

#include "groomlab/groom_package.h"
#include "groomlab/groom_placing.h"
#include "groomlab/groom_transfer.h"
#include "library_picture.h"
#include "library_placing.h"
#include "library_window.h"
#include "transfer_window.h"
#include "viewport.h"

namespace groomlab::app {

namespace {

// Whether a groom has a name of its own, or its file's ("groom" stands for neither).
bool named(const GroomDocument& g) { return !g.name().empty() || !g.path().empty(); }

// A groom moved by `pose` with its own scalp (the hair on it as it is).
void movePosed(GroomFile& file, const Similarity& pose) {
    const MovedScalp there = movedScalp(*file.data.scalp, file.data.hierarchyJson, file.data.guides,
                                        [&pose](const Vec3f& p) { return pose.apply(p); });
    file.data.scalp = there.scalp;
    file.data.hierarchyJson = there.hierarchyJson;
    file.data.guides = there.guides;
}

}  // namespace

LibraryWindow* MainWindow::openLibrary() {
    if (!libraryWindow_) {
        libraryWindow_ = new LibraryWindow(this, this);  // a window of its own (Qt::Window), owned here
        fitWindowToScreen(libraryWindow_, libraryWindow_->size());
    } else {
        libraryWindow_->reload();
    }
    libraryWindow_->show();
    libraryWindow_->raise();
    return libraryWindow_;
}

std::vector<LibraryTarget> MainWindow::libraryTargets() const {
    std::vector<LibraryTarget> out;
    std::vector<MeshPtr> seen;
    auto groom = [&](int i) {
        const GroomDocument* g = groomAt(i);
        const MeshPtr scalp = g ? g->file().data.scalp : nullptr;
        if (!scalp) return;
        for (const MeshPtr& s : seen) {  // a scalp several grooms share: once
            if (s->topologyFingerprint() == scalp->topologyFingerprint() && s->points() == scalp->points()) return;
        }
        seen.push_back(scalp);
        // The mesh by name (as the Outliner has it), and whose it is once the groom has a name.
        const QString mesh = scalpName(*g);
        out.push_back({LibraryTarget::On::Groom, i, named(*g) ? tr("%1 (%2)").arg(mesh, QString::fromStdString(g->displayName())) : mesh});
    };
    groom(activeGroom_);
    for (int i = 0; i < groomCount(); ++i) groom(i);
    for (int p = 0; p < static_cast<int>(props_.size()); ++p) {
        const SurfacePtr& prop = props_[static_cast<std::size_t>(p)];
        if (document_ && prop->mesh && !prop->isEye) out.push_back({LibraryTarget::On::Prop, p, QString::fromStdString(prop->name)});
    }
    return out;
}

GroomMesh MainWindow::libraryMesh(const LibraryTarget& target, MeshPtr* now) {
    GroomMesh mesh;
    if (target.on == LibraryTarget::On::Groom) {
        if (GroomDocument* g = groomAt(target.index)) {
            if (document_) g->setTime(document_->time());
            mesh = g->mesh();
            if (now) *now = plainScalp(*g->meshNow());
        }
    } else if (target.on == LibraryTarget::On::Prop && target.index >= 0 && target.index < static_cast<int>(props_.size())) {
        const SurfacePtr& prop = props_[static_cast<std::size_t>(target.index)];
        mesh = {prop->mesh, {}, prop->name};
        if (now) *now = prop->mesh;
    }
    return mesh;
}

void MainWindow::dropProp(const MeshPtr& mesh) {
    const auto it = std::find_if(props_.begin(), props_.end(), [&](const SurfacePtr& p) { return p->mesh == mesh; });
    if (it == props_.end()) return;
    props_.erase(it);
    applyProps();
    refreshSurfaces();
}

std::string MainWindow::freeLibraryName(const std::string& base, std::set<std::string>* taken) const {
    std::string name = freeGroomName(fileSafeName(base));
    for (int k = 2; taken->count(name); ++k) name = freeGroomName(fileSafeName(base) + std::to_string(k));
    taken->insert(name);
    return name;
}

void MainWindow::adoptGrooms(std::vector<std::unique_ptr<GroomDocument>> grooms) {
    if (grooms.empty()) return;
    const bool opened = document_ == nullptr;
    const std::size_t first = opened ? 0 : grooms_.size();
    if (opened) {
        setDocument(std::move(grooms.front()));
        grooms.erase(grooms.begin());
    } else if (GroomDocument* before = groomAt(0); before && before->name().empty()) {
        before->setName(before->displayName());
    }
    for (std::unique_ptr<GroomDocument>& g : grooms) {
        g->setTime(document_->time());
        grooms_.push_back(std::move(g));
    }
    groomsChanged_ = true;
    if (opened) {
        refreshOtherGrooms();
        refreshOutliner();
        frameAll();
    } else {
        activateGroom(static_cast<int>(first));
    }
    refreshTitle();
    viewport_->update();
}

LibraryAdded MainWindow::addFromLibrary(const QString& path, const LibraryTarget& target) {
    if (refuseWhileBusy(tr("adding a groom"))) throw std::runtime_error(lastReport_.toStdString());
    settleCommit();
    const BusyCursor wait;
    const GroomAsset asset = readGroomAsset(path.toStdString());
    std::vector<GroomFile> files = readGroomFiles(asset.path);
    for (GroomFile& f : files) convertUpAxis(f, "Y");
    const std::string document = document_ ? document_->path() : std::string();
    LibraryAdded out;
    std::set<std::string> taken;
    std::vector<std::unique_ptr<GroomDocument>> made;
    if (asset.kind == "scalp") {
        if (files.empty() || !files.front().data.scalp) throw std::runtime_error("the library's file has no mesh");
        auto groom = GroomDocument::newOnMesh(plainScalp(*files.front().data.scalp), asset.name);
        groom->setName(freeLibraryName(asset.name, &taken));
        groom->setPathFrom(document);
        made.push_back(std::move(groom));
        adoptGrooms(std::move(made));
        return out;
    }
    GroomMesh on = libraryMesh(target);
    const GroomAssetPlan plan = planGroomAsset(files, on.scalp.get(), "Y", asset.name, false);
    out.way = QString::fromStdString(plan.way);
    bool stood = false;
    for (const GroomAssetPart& part : plan.grooms) {
        const GroomFile& file = files[static_cast<std::size_t>(part.index)];
        const std::string name = freeLibraryName(part.name, &taken);
        std::unique_ptr<GroomDocument> groom = GroomDocument::fromLibrary(file, name, document, part.way == "same" ? &on : nullptr, &out.left);
        bool there = part.way == "same";
        if (part.way == "bounds") {
            TransferOptions options;
            options.method = TransferMethod::Bounds;
            options.fitSize = true;
            std::vector<std::string> warnings;
            std::string error = groom->transferToScalp(plainScalp(*on.scalp), options, true, &warnings);
            if (error.empty()) error = groom->moveOnto(on);
            there = error.empty();
            if (!there) {  // it does not fit by itself: on its own scalp, for the points to be matched
                report(QString::fromStdString(error), false);
                groom = GroomDocument::fromLibrary(file, name, document);
                out.way = QStringLiteral("markers");
            }
            for (const std::string& w : warnings) report(QString::fromStdString(w), false);
        }
        stood = stood || there;
        made.push_back(std::move(groom));
    }
    if (stood && target.on == LibraryTarget::On::Prop) dropProp(on.scalp);
    adoptGrooms(std::move(made));
    return out;
}

void MainWindow::matchLibraryPoints(const LibraryTarget& target) {
    const GroomMesh on = libraryMesh(target);
    if (!on.scalp || !document_) return;
    TransferWindow* window = openTransferWindow();
    window->reloadGroom();
    window->setMethod(TransferMethod::MarkersWarp);
    window->setNewScalp(on, target.name);
}

// ---- Set down by hand ----------------------------------------------------------------------------

QString MainWindow::libraryWay(const QString& path, const LibraryTarget& target) {
    const GroomMesh on = libraryMesh(target);
    return QString::fromStdString(planGroomAsset(readGroomFiles(path.toStdString()), on.scalp.get(), "Y", "groom").way);
}

LibraryPlacing* MainWindow::startLibraryPlacing(const QString& path, const LibraryTarget& target) {
    if (refuseWhileBusy(tr("placing a groom"))) throw std::runtime_error(lastReport_.toStdString());
    endLibraryPlacing(false);
    const BusyCursor wait;
    MeshPtr now;
    const GroomMesh on = libraryMesh(target, &now);
    if (!now) throw std::runtime_error("there is no mesh to place it on");
    auto placing = std::make_unique<LibraryPlacing>(path.toStdString(), now);
    libraryPlacing_ = std::move(placing);
    placingOn_ = on;
    placingNow_ = now;
    libraryPlacing_->changed = [this] {
        setOtherLines();
        viewport_->refreshOverlay();
        if (libraryWindow_) libraryWindow_->refreshPlacing();
    };
    libraryPlacing_->ended = [this](bool done) { endLibraryPlacing(done); };
    viewport_->setTool(libraryPlacing_.get());
    viewport_->setFocus();
    libraryPlacing_->changed();
    return libraryPlacing_.get();
}

bool MainWindow::endLibraryPlacing(bool done) {
    if (!libraryPlacing_) return false;
    const std::unique_ptr<LibraryPlacing> placing = std::move(libraryPlacing_);  // (first: adding its grooms changes the document)
    const GroomMesh on = std::move(placingOn_);
    const MeshPtr now = std::move(placingNow_);
    placingOn_ = {};
    placingNow_.reset();
    viewport_->setTool(nullptr);
    setOtherLines();
    bool made = false;
    QString failed;
    try {
        if (done) finishLibraryPlacing(*placing, on, now);
        made = done;
    } catch (const std::exception& e) {
        failed = tr("Cannot place the groom: %1").arg(QString::fromUtf8(e.what()));
        report(failed);
    }
    if (libraryWindow_) libraryWindow_->placingEnded(made, placing->placing().mirror(), failed);
    return made;
}

void MainWindow::finishLibraryPlacing(const LibraryPlacing& placing, const GroomMesh& on, const MeshPtr& now) {
    settleCommit();
    const BusyCursor wait;
    const std::string document = document_ ? document_->path() : std::string();
    std::set<std::string> taken;
    std::vector<std::unique_ptr<GroomDocument>> made;
    const std::vector<groomlab::GroomPlacing::Spot> spots = placing.placing().spots();
    for (std::size_t side = 0; side < spots.size(); ++side) {
        std::vector<GroomFile> files = placing.grooms(side);
        std::vector<std::string> names;
        for (const GroomFile& f : files) names.push_back(f.name);
        names = groomAssetNames(names);
        for (std::size_t i = 0; i < files.size(); ++i) {
            // Its own scalp, the hair on it, where the artist left it; then the closest point from there.
            movePosed(files[i], spots[side].pose);
            auto groom = GroomDocument::fromLibrary(std::move(files[i]), freeLibraryName(names[i], &taken), document);
            std::vector<std::string> warnings;
            std::string error = groom->transferToScalp(now, patchTransferOptions(spots[side].radius, spots[side].normal), true, &warnings);
            if (error.empty()) error = groom->moveOnto(on);
            if (!error.empty()) throw std::runtime_error(error);
            for (const std::string& w : warnings) report(QString::fromStdString(w), false);
            made.push_back(std::move(groom));
        }
    }
    dropProp(on.scalp);  // (a prop it stands on is its scalp now)
    adoptGrooms(std::move(made));
}

// ---- Saving --------------------------------------------------------------------------------------

namespace {

GroomAsset keepInLibrary(std::vector<GroomFile> files, const GroomAssetInfo& info, const std::string& folder, const std::string& over,
                         const QImage& picture, std::vector<std::string>* left) {
    const std::string staged = beginGroomAssetSave(info.name, folder, over);
    try {
        writeGroomFiles(staged, files);
        if (!picture.isNull()) picture.save(QString::fromStdString(groomAssetPicturePath(staged)));
        return finishGroomAssetSave(staged, info, over, left);
    } catch (...) {
        cancelGroomAssetSave(staged);
        throw;
    }
}

}  // namespace

GroomAsset MainWindow::saveGroomsToLibrary(const std::vector<int>& grooms, const GroomAssetInfo& info, const std::string& folder,
                                           const std::string& over, const QImage& picture, std::vector<std::string>* left) {
    if (refuseWhileBusy(tr("saving to the library"))) throw std::runtime_error(lastReport_.toStdString());
    settleCommit();
    const BusyCursor wait;
    std::vector<GroomFile> files;
    std::vector<std::string> names;
    for (const int i : grooms) {
        const GroomDocument* g = groomAt(i);
        if (!g) continue;
        GroomFile file = g->currentFile();
        // Its files are read from where it keeps them (their paths start at its own folder).
        std::vector<std::string> from;
        if (!g->file().directory.empty()) from.push_back(g->file().directory);
        if (!g->path().empty()) from.push_back(std::filesystem::absolute(std::filesystem::u8path(g->path())).parent_path().generic_u8string());
        file.searchPaths.insert(file.searchPaths.begin(), from.begin(), from.end());
        names.push_back(named(*g) ? g->displayName() : std::string());
        files.push_back(std::move(file));
    }
    if (files.empty()) throw std::runtime_error("there is no groom to save");
    names = groomAssetNames(names, info.name);
    for (std::size_t i = 0; i < files.size(); ++i) files[i].name = names[i];
    return keepInLibrary(std::move(files), info, folder, over, picture, left);
}

GroomAsset MainWindow::saveScalpToLibrary(const LibraryTarget& target, GroomAssetInfo info, const std::string& folder,
                                          const std::string& over, const QImage& picture) {
    MeshPtr now;
    libraryMesh(target, &now);
    if (!now) throw std::runtime_error("there is no mesh to save");
    GroomFile file;
    file.data.scalp = plainScalp(*now);
    file.data.graphJson = "{}";
    file.name = "scalp";
    info.kind = "scalp";
    std::vector<GroomFile> files;
    files.push_back(std::move(file));
    return keepInLibrary(std::move(files), info, folder, over, picture, nullptr);
}

QImage MainWindow::libraryPictureOf(const std::vector<int>& grooms, bool fromView) {
    settleCommit();
    const BusyCursor wait;
    std::vector<PictureGroom> shown;
    for (const int i : grooms) {
        GroomDocument* g = groomAt(i);
        if (!g) continue;
        if (document_) g->setTime(document_->time());
        shown.push_back({g->fullDensityStrands(), g->session().hairLook(), g->meshNow()});
    }
    return libraryPicture(shown, fromView ? &viewport_->camera() : nullptr);
}

QImage MainWindow::libraryPictureOf(const LibraryTarget& target) {
    const BusyCursor wait;
    MeshPtr now;
    libraryMesh(target, &now);
    return now ? libraryPicture({{nullptr, {}, now}}) : QImage();
}

}  // namespace groomlab::app
