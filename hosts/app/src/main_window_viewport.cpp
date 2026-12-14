// SPDX-License-Identifier: Apache-2.0
// MainWindow: surfaces and props, messages and stats, tools and strokes, look and camera.

#include "main_window_internal.h"
#include "guides_panel.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <vector>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QLocale>
#include <QSignalBlocker>
#include <QTimer>

#include "groom_tools.h"
#include "node_graph.h"
#include "cards_panel.h"
#include "export_panel.h"
#include "glass.h"
#include "look_panel.h"
#include "maps_panel.h"
#include "mesh_io.h"
#include "overlay.h"
#include "theme.h"
#include "tube_panel.h"
#include "viewport.h"

namespace groomlab::app {

// ---- Surfaces -----------------------------------------------------------------------------------

void MainWindow::refreshSurfaces() {
    std::vector<std::pair<QString, SurfaceMaterial>> surfaces{{tr("scalp"), viewport_->renderer().scalpMaterial()}};
    for (const SurfacePtr& p : props_) surfaces.emplace_back(QString::fromStdString(p->name), p->material);
    updatingLook_ = true;
    look_->setSurfaces(surfaces);
    shell_->lookCard()->setSurfaces(surfaces);
    updatingLook_ = false;
}

void MainWindow::refreshDisplayChoices() {
    // The color sources (the scalp's color sets and the painted maps for the color set mode, the
    // strands' channels for the attribute mode) and the maps the scalp can show, from the groom.
    const QSignalBlocker blockSource(colorSource_), blockMap(scalpMap_), blockCards(cardsView_);
    const QString source = colorSource_->currentText();
    colorSource_->clear();
    const int mode = colorMode_->currentData().toInt();
    if (document_) {
        if (mode == kColorSetColors) {
            for (const PaintedMap& m : document_->maps()) {
                if (m.kind == "vertices") colorSource_->addItem(QString::fromStdString(m.name));
            }
            for (const std::string& set : document_->colorSetNames()) colorSource_->addItem(QString::fromStdString(set));
        } else {
            for (const std::string& channel : document_->strandChannelNames()) colorSource_->addItem(QString::fromStdString(channel));
        }
    }
    colorSource_->setEditText(source.isEmpty() ? QString::fromStdString(settings_.colorSource) : source);
    const QString shown = document_ ? QString::fromStdString(document_->scalpMapDisplay()) : QString();
    scalpMap_->clear();
    scalpMap_->addItem(tr("(none)"), QString());
    if (document_) {
        for (const PaintedMap& m : document_->maps()) scalpMap_->addItem(QString::fromStdString(m.name), QString::fromStdString(m.name));
    }
    scalpMap_->setCurrentIndex(std::max(0, scalpMap_->findData(shown)));
    // The guide layers Guide Color's Painted Layer can show.
    {
        const QSignalBlocker blockLayer(guideColorLayer_);
        guideColorLayer_->clear();
        guideColorLayer_->addItem(tr("(none)"), QString());
        if (document_) {
            for (const PaintedMap& m : document_->maps()) {
                if (m.kind == "guides") guideColorLayer_->addItem(QString::fromStdString(m.name), QString::fromStdString(m.name));
            }
        }
        guideColorLayer_->setCurrentIndex(std::max(0, guideColorLayer_->findData(QString::fromStdString(settings_.guideColorLayer))));
    }
    if (document_) scalpMapChannel_->setCurrentText(QString::fromStdString(document_->scalpMapChannel()));
    const bool cards = document_ && document_->session().hasCardsNode();
    cardsView_->setEnabled(cards);
    if (!cards) cardsView_->setChecked(false);
    // The groom's scale with its scalp.
    const QSignalBlocker blockScale(scaleSource_);
    scaleSource_->setCurrentIndex(std::max(0, scaleSource_->findData(static_cast<int>(
                                                  document_ ? document_->session().scaleSource() : ScaleSource::Area))));
    groomScale_->setText(QString::number(document_ ? document_->session().groomScale() : 1.0, 'f', 2) + QStringLiteral("x"));
    refreshProperties();  // the rest of the Properties dock that follows the groom
}

void MainWindow::applyDisplayOptions() {
    const int mode = colorMode_->currentData().toInt();
    const bool modeChanged = mode != settings_.colorMode;
    settings_.colorMode = mode;
    settings_.colorSource = colorSource_->currentText().trimmed().toStdString();
    settings_.colorMin = static_cast<float>(colorMin_->value());
    settings_.colorMax = static_cast<float>(colorMax_->value());
    settings_.guidePoints = guidePoints_->currentIndex();
    settings_.guideWidth = static_cast<float>(guideWidth_->value());
    const bool cardsWanted = cardsView_->isChecked() && cardsView_->isEnabled();
    const bool cardsChanged = cardsWanted != settings_.cardsView;
    settings_.cardsView = cardsWanted;
    settings_.drawCards = cardsWanted;
    if (document_) document_->setScalpMapDisplay(scalpMap_->currentData().toString().toStdString(), scalpMapChannel_->currentText().toStdString());
    // The colored modes are the line path's (the builder colors the lines): the lookdev ribbons
    // step aside while one is on and come back with the solid mode.
    applyLookdev();
    if (modeChanged) refreshDisplayChoices();
    if (maps_) maps_->invalidate();
    refreshClumpColored();
    if (cardsChanged) reevaluate();  // the view builds the cards (ViewRequest::wantCards)
    else redisplay();
}

std::string MainWindow::clumpChannelOf(const std::string& node, bool* isClump) const {
    if (isClump) *isClump = false;
    if (!document_ || node.empty()) return {};
    for (const nlohmann::json& n : document_->graph().value("nodes", nlohmann::json::array())) {
        if (n.value("name", std::string()) != node) continue;
        if (n.value("type", std::string()) != "Clump") return {};
        if (isClump) *isClump = true;
        const nlohmann::json params = n.value("params", nlohmann::json::object());
        const auto it = params.find("clumpChannel");
        return it != params.end() && it->is_string() ? it->get<std::string>() : std::string("clumpId");
    }
    return {};
}

void MainWindow::refreshClumpColored() {
    if (!graph_) return;
    std::vector<std::string> lit;
    if (document_ && settings_.colorMode == kClumpColors) {
        const GraphEdit edit(document_->graph().dump());
        for (const nlohmann::json& n : document_->graph().value("nodes", nlohmann::json::array())) {
            const std::string name = n.value("name", std::string());
            // Its own source ("<channel>@<node>"), or a bare channel's last writer (GraphEdit::clumpColored).
            if (n.value("type", std::string()) == "Clump" && edit.clumpColored(name, settings_.colorSource)) lit.push_back(name);
        }
    }
    graph_->setClumpColoredNodes(std::move(lit));
}

void MainWindow::followRenamedNode(const std::string& from, const std::string& to) {
    // The node shown on the scalp (its Show on Scalp lit) follows it.
    if (document_ && document_->scalpViewNode() == from) {
        document_->showNodeOnScalp(to);
        if (graph_) graph_->setScalpViewNode(to);
    }
    // A color source naming the node (Clump Colors, "<channel>@<node>") follows it.
    const std::string renamed = renamedColorSource(settings_.colorSource, from, to);
    if (renamed == settings_.colorSource || !colorSource_) return;
    {
        const QSignalBlocker block(colorSource_);
        colorSource_->setEditText(QString::fromStdString(renamed));
    }
    applyDisplayOptions();
}

void MainWindow::toggleScalpView(const std::string& node) {
    if (!document_) return;
    const bool on = document_->scalpViewNode() != node;
    document_->showNodeOnScalp(on ? node : std::string());
    if (graph_) graph_->setScalpViewNode(on ? node : std::string());
    if (maps_) maps_->invalidate();
    redisplay();
    report(on ? tr("The scalp shows %1's maps combined").arg(QString::fromStdString(node))
              : tr("%1 no longer shown on the scalp").arg(QString::fromStdString(node)),
           false);
}

void MainWindow::toggleBraidTubes(const std::string& node) {
    if (!document_) return;
    document_->toggleBraidTubes(node);
    if (refreshBraidTubes()) redisplay();
    refreshTitle();  // (saved with the groom: the document is changed)
}

bool MainWindow::refreshBraidTubes() {
    const std::string shown = document_ ? document_->braidTubes() : std::string();
    if (graph_) {
        std::vector<std::string> lit;
        if (document_ && !shown.empty()) {
            const GraphEdit edit(document_->graph().dump());
            for (const std::string& name : braidTubeNames(shown)) {
                if (edit.braidTubesShown(name, shown)) lit.push_back(name);
            }
        }
        graph_->setBraidTubeNodes(std::move(lit));
    }
    if (shown == settings_.braidTubes) return false;
    settings_.braidTubes = shown;
    applyLookdev();  // (the tubes are the line path's to draw)
    return true;
}

void MainWindow::toggleClumpColors(const std::string& node) {
    if (!graph_ || !colorMode_) return;
    if (graph_->clumpColored(node)) {
        // Off: the colors as they were before.
        colorMode_->setCurrentIndex(std::max(0, colorMode_->findData(colorModeBeforeClump_ == kClumpColors ? kSolidColors : colorModeBeforeClump_)));
        refreshClumpColored();
        return;
    }
    const std::string channel = clumpChannelOf(node);
    if (channel.empty()) {
        report(tr("%1 writes no clump channel (its clumpChannel is empty)").arg(QString::fromStdString(node)));
        return;
    }
    const int mode = colorMode_->currentData().toInt();
    if (mode != kClumpColors) colorModeBeforeClump_ = mode;
    {
        // The node's own clumps ("<channel>@<node>", issue #77), though a later Clump writes the same channel.
        const QSignalBlocker block(colorSource_);
        colorSource_->setEditText(QString::fromStdString(GraphEdit(document_->graph().dump()).clumpColorSource(node)));
    }
    if (mode != kClumpColors) colorMode_->setCurrentIndex(std::max(0, colorMode_->findData(kClumpColors)));
    else applyDisplayOptions();
    refreshClumpColored();
}

std::string MainWindow::channelColored(const std::string& node) const {
    if (settings_.colorMode != kAttributeColors) return {};
    return channelColoredAt(settings_.colorSource, node);
}

void MainWindow::colorByChannel(const std::string& node, const std::string& channel, bool on) {
    if (!colorMode_ || node.empty() || channel.empty()) return;
    if (!on) {
        colorMode_->setCurrentIndex(
            std::max(0, colorMode_->findData(colorModeBeforeChannel_ == kAttributeColors ? kSolidColors : colorModeBeforeChannel_)));
        return;
    }
    const int mode = colorMode_->currentData().toInt();
    if (mode != kAttributeColors) colorModeBeforeChannel_ = mode;
    {
        const QSignalBlocker a(colorSource_), b(colorMin_), c(colorMax_);
        colorSource_->setEditText(QString::fromStdString(nodeColorSource(channel, node)));
        colorMin_->setValue(0.0);
        colorMax_->setValue(0.0);  // equal: the values' own range
    }
    if (mode != kAttributeColors) colorMode_->setCurrentIndex(std::max(0, colorMode_->findData(kAttributeColors)));
    else applyDisplayOptions();
    report(tr("Strands colored by %1 at %2, blue to red over its range").arg(QString::fromStdString(channel), QString::fromStdString(node)));
}

MainWindow::PaintView MainWindow::currentPaintView() const {
    PaintView v;
    v.colorMode = settings_.colorMode;
    v.colorSource = settings_.colorSource;
    v.colorMin = settings_.colorMin;
    v.colorMax = settings_.colorMax;
    v.guideColorMode = settings_.guideColorMode;
    v.guideColorLayer = settings_.guideColorLayer;
    return v;
}

void MainWindow::setPaintView(const PaintView& v) {
    // Through the display panel's controls, so they show it (applyDisplayOptions reads them).
    {
        const QSignalBlocker a(colorMode_), b(colorSource_), c(colorMin_), d(colorMax_), e(guideColorMode_), f(guideColorLayer_);
        colorMode_->setCurrentIndex(std::max(0, colorMode_->findData(v.colorMode)));
        refreshDisplayChoices();  // the sources the mode offers
        colorSource_->setEditText(QString::fromStdString(v.colorSource));
        colorMin_->setValue(v.colorMin);
        colorMax_->setValue(v.colorMax);
        settings_.guideColorMode = v.guideColorMode;
        settings_.guideColorLayer = v.guideColorLayer;
        guideColorMode_->setCurrentIndex(v.guideColorMode == 1 ? 1 : 0);
        guideColorLayer_->setCurrentIndex(std::max(0, guideColorLayer_->findData(QString::fromStdString(v.guideColorLayer))));
    }
    applyDisplayOptions();
    refreshProperties();
}

void MainWindow::showPaintView(const std::string& map, const std::string& kind) {
    if (map.empty()) return;
    if (!paintBefore_) paintBefore_ = currentPaintView();
    // Where it is painted, alone (Maya's show_painted_map): a guide map on the guides, each point its
    // gray; a vertex or texture map on the scalp (the Maps panel shows it there). The strands keep
    // what they showed.
    PaintView v = currentPaintView();
    if (kind == "guides") {
        v.guideColorMode = 1;
        v.guideColorLayer = map;
    } else if (v.guideColorMode == 1 && v.guideColorLayer == map) {
        v.guideColorMode = 0;
    }
    setPaintView(v);
    paintShown_ = currentPaintView();
}

void MainWindow::endPaintView() {
    if (!paintBefore_) return;
    const PaintView before = *paintBefore_;
    paintBefore_.reset();
    // What painting set and nobody changed since goes back; what the artist changed stays.
    const PaintView now = currentPaintView();
    PaintView v = now;
    if (now.colorMode == paintShown_.colorMode && now.colorSource == paintShown_.colorSource && now.colorMin == paintShown_.colorMin &&
        now.colorMax == paintShown_.colorMax) {
        v.colorMode = before.colorMode;
        v.colorSource = before.colorSource;
        v.colorMin = before.colorMin;
        v.colorMax = before.colorMax;
    }
    if (now.guideColorMode == paintShown_.guideColorMode && now.guideColorLayer == paintShown_.guideColorLayer) {
        v.guideColorMode = before.guideColorMode;
        v.guideColorLayer = before.guideColorLayer;
    }
    if (!(v == now)) setPaintView(v);
}

void MainWindow::applyProps() {
    setRendererProps();
    // Every prop is a collider by its name (a head loaded beside the scalp): a ColliderMesh node
    // naming it keeps the hair out of it, as Maya's collider inputs do. The groom file's own
    // colliders stay, a prop of the same name in their place.
    if (document_) {
        std::map<std::string, MeshPtr> meshes = document_->file().data.meshes;
        for (const SurfacePtr& p : props_) {
            if (p->mesh && !p->isEye) meshes[p->name] = p->mesh;
        }
        document_->session().setMeshes(std::move(meshes));
    }
}

void MainWindow::setRendererProps() {
    // The props, and the textured cards among them while they show (and the hair does).
    std::vector<SurfacePtr> props = props_;
    if (cardSurface_ && hairVisible_) props.push_back(cardSurface_);
    for (const OtherGroomView& other : otherViews_) {  // the document's other grooms' scalps
        if (other.surface) props.push_back(other.surface);
    }
    viewport_->renderer().setProps(props);
    if (headless_) headless_->renderer.setProps(props);
}

Bounds MainWindow::sceneBounds() const {
    Bounds b = document_ ? document_->sceneBounds() : Bounds();
    // The props, and the document's other grooms' scalps (Frame All fits every groom).
    std::vector<SurfacePtr> surfaces = props_;
    for (const OtherGroomView& other : otherViews_) {
        if (other.surface) surfaces.push_back(other.surface);
    }
    for (const SurfacePtr& p : surfaces) {
        if (!p->mesh) continue;
        for (const Vec3f& v : p->mesh->points()) {
            if (!b.valid) {
                b.lo = b.hi = v;
                b.valid = true;
            } else {
                b.lo = {std::min(b.lo.x, v.x), std::min(b.lo.y, v.y), std::min(b.lo.z, v.z)};
                b.hi = {std::max(b.hi.x, v.x), std::max(b.hi.y, v.y), std::max(b.hi.z, v.z)};
            }
        }
    }
    return b;
}

bool MainWindow::addProp(const QString& path, const QString& materialPreset, int occlusionRays) {
    SurfacePtr surface;
    try {
        SurfaceMaterial base = surfacePreset(materialPreset.toStdString());
        if (base.presetName.empty() && !materialPreset.isEmpty()) {
            report(tr("No surface preset '%1' (clay, scalp, plastic, metal, skin, skin light, skin dark)").arg(materialPreset));
            return false;
        }
        surface = std::make_shared<Surface>(readObjSurface(path.toStdString(), base));
    } catch (const std::exception& e) {
        report(tr("Cannot load the prop %1: %2").arg(path, QString::fromUtf8(e.what())));
        return false;
    }
    props_.push_back(surface);
    if (occlusionRays > 0) {
        // Each prop's occlusion against every prop loaded so far, the new one among them: a
        // head's own sockets and nostrils, and what the props hide of each other.
        std::vector<MeshPtr> occluders;
        for (const SurfacePtr& p : props_) occluders.push_back(p->mesh);
        const Bounds b = sceneBounds();
        const float reach = b.valid ? (b.hi - b.lo).length() * 0.5f : 10.0f;
        for (const SurfacePtr& p : props_) {
            if (p->isEye) continue;
            p->vertexOcclusion = bakeVertexOcclusion(*p->mesh, occluders, occlusionRays, reach);
            ++p->version;
        }
    }
    applyProps();
    refreshSurfaces();
    frameAll();
    report(tr("Loaded the prop %1 (%2 triangles)").arg(path).arg(surface->mesh->triangleCount()), false);
    return true;
}

bool MainWindow::addEye(const QVector3D& center, const QVector3D& forward, float radius, const QString& materialPreset, int occlusionRays) {
    SurfaceMaterial material = surfacePreset(materialPreset.isEmpty() ? "eye brown" : materialPreset.toStdString());
    if (material.kind != SurfaceKind::Eye) {
        report(tr("No eye preset '%1' (eye brown, eye blue, eye green)").arg(materialPreset));
        return false;
    }
    auto eye = std::make_shared<Surface>(makeEyeSurface({center.x(), center.y(), center.z()}, {forward.x(), forward.y(), forward.z()},
                                                        {0.0f, 1.0f, 0.0f}, radius, material));
    eye->name = "eye " + std::to_string(std::count_if(props_.begin(), props_.end(), [](const SurfacePtr& p) { return p->isEye; }) + 1);
    if (occlusionRays > 0) {
        // The lids: what the head hides of the eye from each of its points.
        std::vector<MeshPtr> occluders;
        for (const SurfacePtr& p : props_) {
            if (!p->isEye) occluders.push_back(p->mesh);
        }
        eye->vertexOcclusion = bakeVertexOcclusion(*eye->mesh, occluders, occlusionRays, radius * 4.0f);
    }
    props_.push_back(eye);
    applyProps();
    refreshSurfaces();
    viewport_->renderer().invalidateAccumulation();
    viewport_->update();
    return true;
}

bool MainWindow::addEyeText(const QString& text) {
    // As the command line's --eye: cx,cy,cz,fx,fy,fz,r.
    const QStringList parts = QString(text).replace(QLatin1Char(';'), QLatin1Char(',')).split(QLatin1Char(','), Qt::SkipEmptyParts);
    float v[7] = {};
    bool ok = parts.size() == 7;
    for (int i = 0; ok && i < 7; ++i) v[i] = parts[i].trimmed().toFloat(&ok);
    if (!ok || v[6] <= 0.0f) {
        report(tr("An eye takes its center, the way it looks and its radius: cx, cy, cz, fx, fy, fz, r (got %1)").arg(text));
        return false;
    }
    if (!addEye(QVector3D(v[0], v[1], v[2]), QVector3D(v[3], v[4], v[5]), v[6], QString())) return false;
    notify(tr("Added an eye (Look Settings > Surfaces sets its iris)"));
    return true;
}

void MainWindow::chooseProp() {
    if (!interactive_) {
        report(tr("Add a prop from the command line in a scripted run: --prop mesh.obj"));
        return;
    }
    const QString path = QFileDialog::getOpenFileName(this, tr("Add Prop Mesh"), QString(), tr("Meshes (*.obj)"));
    if (path.isEmpty()) return;
    const BusyCursor wait;  // (its occlusion is baked)
    if (addProp(path, QString())) notify(tr("Added the prop %1 (Look Settings > Surfaces shades it)").arg(QFileInfo(path).fileName()));
}

void MainWindow::askEye() {
    // A guess in front of the scene (+z, as the heads the presets are made on face): a portrait's
    // left eye, its radius an eighth of the scene's width; the numbers are the user's to fix.
    const Bounds b = sceneBounds();
    QString initial = QStringLiteral("0, 0, 1, 0, 0, 1, 0.12");
    if (b.valid) {
        const Vec3f size = b.hi - b.lo;
        const Vec3f c = (b.lo + b.hi) * 0.5f;
        auto n = [](float x) { return QString::number(x, 'g', 4); };
        initial = QStringLiteral("%1, %2, %3, 0, 0, 1, %4")
                      .arg(n(c.x + size.x * 0.17f), n(c.y - size.y * 0.05f), n(b.hi.z - size.z * 0.08f), n(size.x * 0.06f));
    }
    host_->showTextPrompt(tr("Add an eye"),
                          tr("Its center, the way it looks and its radius (scene units): cx, cy, cz, fx, fy, fz, r. "
                             "Add another for the other eye."),
                          initial, tr("Add Eye"), [this](const QString& text) { addEyeText(text); });
}

void MainWindow::chooseSaveImage() {
    if (!document_) return;
    if (!interactive_) {
        report(tr("Save an image from the command line in a scripted run: --screenshot out.png"));
        return;
    }
    const QString base = document_->path().empty() ? QStringLiteral("groom") : QFileInfo(QString::fromStdString(document_->path())).completeBaseName();
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Image"), base + QStringLiteral(".png"), tr("Images (*.png *.jpg)"));
    if (!path.isEmpty()) saveImage(path);
}

bool MainWindow::saveImage(const QString& path) {
    if (!document_) {
        report(tr("No groom open: no image to save"));
        return false;
    }
    // The view at the viewport's size; refined over frames in Look mode (what Render accumulates).
    const BusyCursor wait;
    const QSize size = viewport_->size() * viewport_->devicePixelRatioF();
    const int frames = shell_->mode() == OverlayHost::Mode::Look ? 32 : 1;
    const QImage image = renderOffscreen(size.isEmpty() ? QSize(1280, 720) : size, frames);
    if (image.isNull()) {
        report(tr("Cannot render the view to an image (no offscreen device)"));
        return false;
    }
    if (!image.save(path)) {
        report(tr("Cannot write the image %1").arg(path));
        return false;
    }
    notify(tr("Saved the image %1 (%2x%3)").arg(QFileInfo(path).fileName()).arg(image.width()).arg(image.height()));
    return true;
}

bool MainWindow::setPropParam(const QString& text) {
    const int equals = text.indexOf(QLatin1Char('='));
    if (props_.empty() || equals <= 0) {
        report(tr("Expected name=value on a loaded prop, got %1").arg(text));
        return false;
    }
    SurfacePtr prop = props_.back();
    if (!setSurfaceParam(prop->material, text.left(equals).toStdString(), text.mid(equals + 1).toStdString())) {
        report(tr("Cannot set %1 on %2").arg(text, QString::fromStdString(prop->name)));
        return false;
    }
    viewport_->renderer().propsChanged();
    refreshSurfaces();
    viewport_->update();
    return true;
}

void MainWindow::setScalpMaterial(const QString& preset) {
    const SurfaceMaterial m = surfacePreset(preset.toStdString());
    if (m.presetName.empty()) {
        report(tr("No surface preset '%1'").arg(preset));
        return;
    }
    viewport_->renderer().setScalpMaterial(m);
    refreshSurfaces();
    viewport_->update();
}

// ---- Messages and stats -----------------------------------------------------------------------

void MainWindow::report(const QString& text, bool error) {
    lastReport_ = text;
    std::fprintf(stderr, "GroomLab: %s\n", qPrintable(text));
    if (error && isVisible()) host_->toast(text, true);
}

void MainWindow::notify(const QString& text) {
    lastReport_ = text;
    std::fprintf(stderr, "GroomLab: %s\n", qPrintable(text));
    if (interactive_ && isVisible()) host_->toast(text, false);
}

void MainWindow::scheduleStats() {
    if (!statsAge_.isValid() || statsAge_.elapsed() >= kStatsMaxAgeMs) {
        refreshStats();
        return;
    }
    statsTimer_->start();  // (again: once the frames stop)
}

void MainWindow::refreshStats() {
    statsAge_.start();
    if (statsTimer_) statsTimer_->stop();
    const GroomRenderer& r = viewport_->renderer();
    const ViewResult* view = document_ ? &document_->lastView() : nullptr;
    const std::size_t strands = view && view->strands ? view->strands->strandCount() : 0;
    const bool gpu = r.lookdevActive();
    if (strandCount_) strandCount_->setText(QLocale().toString(static_cast<qulonglong>(strands)));
    // The guides the groom has (every level), as Maya's Strand Count HUD says them.
    std::size_t guides = static_cast<std::size_t>(-1);
    if (view && view->hierarchy) guides = view->hierarchy->guides().size();
    else if (document_ && document_->session().authoredHierarchy()) guides = document_->session().authoredHierarchy()->guides().size();
    else if (document_ && document_->file().data.guides) guides = document_->file().data.guides->guides().size();
    refreshStarter();  // a groom that opened with hair: past its first steps once it shows
    // Guides the graph makes while the groom has none of its own to brush: said so, so the count
    // agrees with Guide Groups and Inputs.
    const HierarchyPtr authored = document_ ? document_->session().authoredHierarchy() : nullptr;
    const bool graphGuides = document_ && (!authored || authored->guides().empty());
    // Where those come from: the graph's evaluation, else the file's own guides.
    const QString guidesFrom = !graphGuides ? QString() : view && view->hierarchy ? tr("the graph") : tr("the file");
    // Guide Groups says where the guides shown come from (and offers Bake to Guides) once they show.
    if (guidesPanel_ && guidesPanel_->property("graphGuides").toInt() != (graphGuides ? static_cast<int>(guides) : 0)) {
        guidesPanel_->setProperty("graphGuides", graphGuides ? static_cast<int>(guides) : 0);
        guidesPanel_->refresh();
    }
    // Inputs > Guides says the same once the graph has made them (it was written before the evaluation).
    if (graphGuides && guides != static_cast<std::size_t>(-1) && guides > 0 && inputsBlock_) {
        if (auto* l = inputsBlock_->findChild<QLabel*>(QStringLiteral("inputs_guides")); l && l->text().startsWith(tr("none yet"))) {
            l->setText(tr("%1 from %2").arg(guides).arg(guidesFrom));
            l->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textSoft().name()));
        }
    }
    // The artist's numbers always; the time per dab (and the draw path) once a brush has worked.
    // Zoomed into a locked photo's view (the camera kept): how far, and the key back to all of it.
    const OrbitCamera& camera = viewport_->camera();
    const QString view2D = camera.zoomed2D() ? tr("2D %1% · F whole view").arg(qRound(camera.zoom2D() * 100.0f)) : QString();
    host_->setStats(strands, lastDabMs_ > 0.0 ? lastDabMs_ : 0.0, gpu ? tr("GPU") : tr("LINES"),
                    gpu ? theme::purple() : theme::textMuted(), guides, guidesFrom, view2D);
    const bool refining = r.lookdev() && r.lighting().quality == Quality::Refine;
    host_->setRefine(refining, r.accumulatedFrames(), std::clamp(r.lighting().refineFrames, 1, LookdevRenderer::kMaxAccumulatedFrames),
                     viewport_->lastFrameMs());
}

void MainWindow::refreshTool() {
    // The Groom Tools' tile and card follow the tool the viewport has (and the settings it uses).
    const Viewport::ToolMode mode = viewport_->toolMode();
    shell_->setTool(mode == Viewport::ToolMode::Brush ? brush_.toolId() : std::string(), mode == Viewport::ToolMode::Select);
    if (maps_) maps_->refreshPaintToggle();  // the Maps' Paint toggle pressed while painting
    // The tubes (the core's display, every host's): shown as the Tubes switch says (settings_.tubes)
    // whichever tool is up, the Tube and Roots brushes too (issue #145: the switch hides them there
    // as well); drawn with their look (the guides display's Shaded, Wireframe, Colors, Level colors).
    const TubePanel* tubes = groomTools_ ? groomTools_->tubePanel() : nullptr;
    const bool toolTubes = toolTubesUp();
    // One of those brushes starting with the switch off turns it on, and ending turns it off again
    // (left on if it was on before): Maya's tool_tubes.
    if (tubes_ && toolTubes && !toolTubesEye_ && !tubes_->isChecked()) {
        toolTubesEye_ = true;
        tubes_->setChecked(true);
    } else if (tubes_ && !toolTubes && toolTubesEye_) {
        toolTubesEye_ = false;
        if (tubes_->isChecked()) tubes_->setChecked(false);
    }
    const bool wires = tubes && tubes->wireframe(), shaded = tubes && tubes->shaded();
    const bool colors = tubes && tubes->colors();
    const bool levelColors = tubes && tubes->levelColors();
    const std::string tubeView = document_ ? document_->tubeViewGroup() : std::string();
    const std::string mixedView = document_ ? document_->mixedView() : std::string();
    const bool hidden = brush_.rootMode() && brush_.roots().hidesGuides();
    if (settings_.toolTubes != toolTubes || settings_.tubeWires != wires || settings_.tubeShaded != shaded ||
        settings_.tubeColors != colors || hidden != rootsHide_ || settings_.tubeLevelColors != levelColors ||
        settings_.tubeViewGroup != tubeView || settings_.mixedView != mixedView) {
        settings_.toolTubes = toolTubes;
        settings_.tubeWires = wires;
        settings_.tubeShaded = shaded;
        settings_.tubeColors = colors;
        settings_.tubeLevelColors = levelColors;
        settings_.tubeViewGroup = tubeView;
        settings_.mixedView = mixedView;
        rootsHide_ = hidden;
        redisplay();
    }
}

bool MainWindow::toolTubesUp() const {
    return viewport_->toolMode() == Viewport::ToolMode::Brush && (brush_.toolId() == "shape" || brush_.toolId() == "roots");
}

void MainWindow::setHairVisible(bool on) {
    if (hairVisible_ == on) return;
    hairVisible_ = on;
    groomTools_->setHairVisible(on);
    // The renderers hide the hair's items and the lookdev's strands themselves (the guides and
    // overlays drawn as ever), the textured cards with the props.
    viewport_->renderer().setHairShown(on);
    if (headless_) headless_->renderer.setHairShown(on);
    if (cardSurface_) setRendererProps();
    viewport_->update();
}

void MainWindow::setGuidesVisible(bool on) {
    // Properties > Guides: the Groom Tools' guides eye and GroomLab > Display follow it.
    if (guides_->isChecked() != on) guides_->setChecked(on);
    groomTools_->setGuidesVisible(on);
}

bool MainWindow::guidesVisible() const { return guides_->isChecked(); }

void MainWindow::toggleSymmetry() {
    BrushToolSettings& s = brush_.settings();
    const bool on = s.brush.mirrorTopology || s.brush.mirrorAxis >= 0;
    if (on) lastSymmetry_ = s.symmetryName();
    s.setSymmetry(on ? std::string("none") : lastSymmetry_);
    const std::string name = on ? lastSymmetry_ : s.symmetryName();
    const QString shown = name == "topology" ? tr("Topology") : tr("World %1").arg(QString::fromStdString(name).toUpper());
    viewport_->syncView();
    viewport_->refreshOverlay();
    groomTools_->refresh();
    refreshTool();
    notify(on ? tr("Symmetry: %1 off").arg(shown) : tr("Symmetry: %1 on").arg(shown));
}

void MainWindow::setTurntable(bool on) {
    if (on) turntable_->start();
    else turntable_->stop();
}

bool MainWindow::turntable() const { return turntable_->isActive(); }

bool MainWindow::setToolMode(const QString& name) {
    const QString n = name.toLower();
    if (n == QStringLiteral("camera")) viewport_->setToolMode(Viewport::ToolMode::Camera);
    else if (n == QStringLiteral("brush")) viewport_->setToolMode(Viewport::ToolMode::Brush);
    else if (n == QStringLiteral("select")) viewport_->setToolMode(Viewport::ToolMode::Select);
    else {
        report(tr("No tool mode '%1' (camera, brush, select)").arg(name));
        return false;
    }
    return true;
}

bool MainWindow::setBrushText(const QString& text) {
    const int equals = text.indexOf(QLatin1Char('='));
    if (equals <= 0) {
        report(tr("Expected name=value for the brush, got %1").arg(text));
        return false;
    }
    const QString name = text.left(equals).trimmed().toLower(), value = text.mid(equals + 1).trimmed();
    BrushToolSettings& s = brush_.settings();
    bool ok = true;
    auto number = [&](float* out) {
        const float v = value.toFloat(&ok);
        if (ok) *out = v;
    };
    auto flag = [&](bool* out) {
        const QString v = value.toLower();
        ok = v == QStringLiteral("1") || v == QStringLiteral("0") || v == QStringLiteral("true") || v == QStringLiteral("false") ||
             v == QStringLiteral("on") || v == QStringLiteral("off");
        if (ok) *out = v == QStringLiteral("1") || v == QStringLiteral("true") || v == QStringLiteral("on");
    };
    try {
        if (name == QStringLiteral("mode")) brush_.setTool(value.toStdString());
        else if (name == QStringLiteral("radius")) number(&s.screenRadius);
        else if (name == QStringLiteral("strength")) number(&s.brush.strength);
        else if (name == QStringLiteral("hardness")) number(&s.brush.hardness);
        else if (name == QStringLiteral("strengthprofile")) s.setStrengthProfile(value.toStdString());
        else if (name == QStringLiteral("falloffprofile")) s.setFalloffProfile(value.toStdString());
        else if (name == QStringLiteral("symmetry")) s.setSymmetry(value.toStdString());
        else if (name == QStringLiteral("symmetrycenter")) number(&s.brush.mirrorCenter);
        else if (name == QStringLiteral("level")) s.brush.level = value.toInt(&ok);
        else if (name == QStringLiteral("group")) s.brush.group = value.toStdString();
        else if (name == QStringLiteral("pressure")) flag(&s.pressure);
        else if (name == QStringLiteral("maskbyscalp")) flag(&s.maskByScalp);
        else if (name == QStringLiteral("selectedonly")) flag(&s.selectedOnly);
        else if (name == QStringLiteral("collide")) flag(&s.brush.collide);
        else if (name == QStringLiteral("stretch")) flag(&s.brush.stretch);
        else if (name == QStringLiteral("stretchaddspoints")) flag(&s.brush.stretchAddsPoints);
        else if (name == QStringLiteral("sculptdensity")) number(&brush_.sculptDensity);
        else if (name == QStringLiteral("sculptsegments")) {
            const int v = value.toInt(&ok);
            if (ok && v >= 0) brush_.sculptSegments = v;
            ok = ok && v >= 0;
        }
        else if (name == QStringLiteral("length")) number(&s.place.length);
        else if (name == QStringLiteral("spacing")) number(&s.place.spacing);
        else if (name == QStringLiteral("solonewguides")) flag(&s.place.soloNewGuides);
        else if (name == QStringLiteral("clonereplace")) flag(&s.cloneReplace);
        else if (name == QStringLiteral("attribute")) s.brush.attribute = value.toStdString();
        else if (name == QStringLiteral("paintkind")) {  // where the painted map lives: guides, vertices or texture
            ok = value == QStringLiteral("guides") || value == QStringLiteral("vertices") || value == QStringLiteral("texture");
            if (ok) s.paintKind = value.toStdString();
        }
        else if (name == QStringLiteral("value")) number(&s.brush.value);
        else if (name == QStringLiteral("tubechannel")) s.brush.tubeChannel = tubeChannelFromString(value.toStdString());
        else if (name == QStringLiteral("smoothmode")) s.brush.smoothMode = smoothModeFromString(value.toStdString());
        else if (name == QStringLiteral("select")) {
            // The guide selection: "all", "none" or guide IDs ("3,4,9"); a scripted run's Tubes targets.
            ok = document_ != nullptr;
            const HierarchyPtr h = ok ? document_->session().authoredHierarchy() : nullptr;
            std::vector<GuideId> ids;
            if (value.toLower() == QStringLiteral("all")) {
                if (h) {
                    for (const HierarchyGuide& g : h->guides()) ids.push_back(g.id);
                }
            } else if (value.toLower() != QStringLiteral("none")) {
                for (const QString& word : value.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                    bool isId = false;
                    const qulonglong id = word.trimmed().toULongLong(&isId);
                    if (!isId || !h || !h->guide(static_cast<GuideId>(id))) ok = false;
                    else ids.push_back(static_cast<GuideId>(id));
                }
            }
            if (ok) {
                document_->setSelection(std::move(ids));
                redisplay();
            }
        }
        else ok = false;
    } catch (const std::invalid_argument& e) {
        report(tr("Cannot set the brush's %1: %2").arg(name, QString::fromUtf8(e.what())));
        return false;
    }
    if (!ok) {
        report(tr("Cannot set the brush's %1 to %2").arg(name, value));
        return false;
    }
    groomTools_->refresh();
    viewport_->refreshOverlay();
    refreshTool();
    return true;
}

bool MainWindow::applyStroke(const std::vector<QPointF>& points, const QSize& size, bool ctrl, bool shift, bool drawDabs) {
    if (!document_) {
        report(tr("No groom open to stroke"));
        return false;
    }
    if (points.empty()) {
        report(tr("A stroke needs at least one point"));
        return false;
    }
    if (drawDabs && !ensureHeadless(size)) return false;
    if (drawDabs) {
        headlessFrame();  // the strands before the stroke drawn (uploads done)
        warmStroke();     // as the window does between strokes in brush mode: the press makes again only what it changes
    }
    brush_.setView(viewport_->camera(), size.width(), size.height());
    const unsigned modifiers = (ctrl ? kStrokeCtrl : 0u) | (shift ? kStrokeShift : 0u);
    // As the mouse: each point evaluates the preview and builds its display, timed (the dab's
    // latency is what the artist waits for; the frame's draw comes on top, counted when the
    // dabs are drawn).
    QElapsedTimer timer;
    double total = 0.0, slowest = 0.0, evaluated = 0.0, pressMs = 0.0, drawn = 0.0;
    int dabs = 0, gpuDabs = 0;
    std::vector<double> dabMs;
    const std::size_t evaluations0 = document_->session().evaluationCount(), incrementals0 = document_->session().incrementalCount();
    auto dab = [&](bool press) {
        if (!brush_.stroking()) return;
        timer.start();
        reevaluate(true);
        if (drawDabs) {
            // The frame as the artist sees it: the GPU waited for. A run put off to the next
            // frame (the press's upload landing first) is drawn there and counted here.
            headlessFrame();
            if (headless_->renderer.wantsAnotherFrame() && !headless_->renderer.gpuRanLastFrame()) headlessFrame();
            if (headless_->renderer.gpuRanLastFrame()) ++gpuDabs;
        }
        const double ms = timer.nsecsElapsed() / 1e6;
        if (press) {
            pressMs = ms;
        } else {
            total += ms;
            evaluated += lastEvaluateMs_;
            slowest = std::max(slowest, ms);
            dabMs.push_back(ms);
            ++dabs;
        }
    };
    if (!brush_.press(points.front(), 1.0f, modifiers)) {
        report(tr("Cannot start the stroke: %1").arg(QString::fromStdString(brush_.lastError())));
        return false;
    }
    dab(true);
    for (std::size_t i = 1; i < points.size(); ++i) {
        brush_.move(points[i], 1.0f);
        if (!brush_.lastError().empty()) break;
        dab(false);
    }
    timer.start();
    brush_.release();
    const double releaseMs = timer.nsecsElapsed() / 1e6;
    for (const std::string& warning : brush_.takeWarnings()) report(QString::fromStdString(warning));
    if (!brush_.lastError().empty()) {
        report(tr("The stroke was dropped: %1").arg(QString::fromStdString(brush_.lastError())));
        guidesEdited();
        return false;
    }
    if (dabs > 0) lastDabMs_ = total / dabs;
    timer.start();
    guidesEdited();
    if (brush_.rootMode()) {
        // The Tube tool's root mode (--brush mode=roots): its outlines shown and its card, as a
        // click in the viewport shows them.
        if (viewport_->toolMode() != Viewport::ToolMode::Brush) viewport_->setToolMode(Viewport::ToolMode::Brush);
        viewport_->refreshOverlay();
        groomTools_->refresh();
        refreshTool();
        redisplay();
    }
    if (drawDabs) headlessFrame();
    const double fullViewMs = timer.nsecsElapsed() / 1e6;
    const ViewResult& view = document_->lastView();
    const GroomSession& session = document_->session();
    report(tr("Stroke (%1): %2 dabs, %3 ms a dab (%4 evaluating, the slowest dab %5), the commit %6 ms and the full view %7 ms; "
              "%8 strands; %9 node evaluations, %10 of them incremental")
               .arg(QString::fromStdString(brush_.settings().modeName()))
               .arg(dabs)
               .arg(dabs > 0 ? total / dabs : 0.0, 0, 'f', 1)
               .arg(dabs > 0 ? evaluated / dabs : 0.0, 0, 'f', 1)
               .arg(slowest, 0, 'f', 1)
               .arg(releaseMs, 0, 'f', 1)
               .arg(fullViewMs, 0, 'f', 1)
               .arg(view.strands ? view.strands->strandCount() : 0)
               .arg(session.evaluationCount() - evaluations0)
               .arg(session.incrementalCount() - incrementals0),
           false);
    if (drawDabs) {
        std::sort(dabMs.begin(), dabMs.end());
        const double median = dabMs.empty() ? 0.0 : dabMs[dabMs.size() / 2];
        const GroomRenderer& r = headless_->renderer;
        const char* path = r.lookdevActive() ? "lookdev" : "lines";
        const bool partial = r.lookdevActive() ? r.lookdevRenderer().lastUploadPartial() : r.lastUploadPartial();
        const std::size_t uploaded = r.lookdevActive() ? r.lookdevRenderer().lastUploadStrands() : r.lastUploadStrands();
        const double uploadMs = r.lookdevActive() ? r.lookdevRenderer().lastUploadMs() : r.lastUploadMs();
        std::printf("GroomLab: benchmark stroke (%s, %s): press %.2f ms to the drawn frame; %d dabs, median %.2f ms [%.2f-%.2f] to the "
                    "drawn frame (%d drawn by the GPU); release + full view %.2f ms; the last upload: %zu strands%s in %.2f ms\n",
                    brush_.settings().modeName().c_str(), path, pressMs, dabs, median, dabMs.empty() ? 0.0 : dabMs.front(),
                    dabMs.empty() ? 0.0 : dabMs.back(), gpuDabs, releaseMs + fullViewMs, uploaded, partial ? " (partial)" : "", uploadMs);
        (void)drawn;
    }
    viewport_->syncView();
    return true;
}

void MainWindow::redisplay() {
    if (!document_) return;
    DisplaySettings shown = settings_;
    if (brush_.rootMode() && brush_.roots().hidesGuides()) {
        // Edit roots: the guides and their tubes hidden, only the roots' outlines (Maya's too).
        shown.guides = shown.tubes = shown.toolTubes = shown.tubeWires = shown.tubeShaded = false;
    }
    const DisplayFrame& frame = document_->updateDisplay(shown);
    viewport_->renderer().setHairLook(document_->session().hairLook());
    // The coverage at the render's density: the density the shown strands were evaluated at.
    const float density = settings_.coverageDensity ? document_->lastView().density : 1.0f;
    viewport_->renderer().setWidthCoverage(settings_.widthCoverage, settings_.ribbonWidthScale, density);
    viewport_->renderer().setClumpLod(settings_.clumpLod, settings_.clumpLodError);
    applyLook();
    viewport_->renderer().setScalpMap(document_->shownScalpMap());
    viewport_->setFrame(frame);
    // The headless view sees the same frame (its rebuilt flags hold until the next update).
    if (headless_) {
        headless_->renderer.setScalpMap(document_->shownScalpMap());
        headless_->renderer.setHairLook(document_->session().hairLook());
        headless_->renderer.setWidthCoverage(settings_.widthCoverage, settings_.ribbonWidthScale, density);
        headless_->renderer.setClumpLod(settings_.clumpLod, settings_.clumpLodError);
        headless_->renderer.setFrame(frame);
    }
}

void MainWindow::setGpuPreview(bool on) {
    if (gpuPreview_ && gpuPreview_->isChecked() != on) {
        gpuPreview_->setChecked(on);  // comes back here through the toggle
        return;
    }
    gpu_.setEnabled(on);
    viewport_->update();
}

void MainWindow::applyLook() {
    HairMaterial material = look_->material();
    if (document_ && material.pigment != HairMaterial::Pigment::Material) {
        // The groom's HairColor highlight, as create_hair_shader maps it to the Arnold shader.
        const HairLook look = document_->session().hairLook();
        applyGroomLook(material, look.specular, look.roughness, look.tilt);
        material.iridescenceColor = look.iridescenceColor;
        material.iridescenceShift = look.iridescenceShift;
        // Colored by more than the pigment (a map, bands, a feather pattern...): its RGB, as
        // create_hair_shader gives Arnold the base color over no melanin.
        if (look.colorsByRgb && material.pigment == HairMaterial::Pigment::GroomMelanin) material.pigment = HairMaterial::Pigment::GroomColor;
    }
    viewport_->renderer().setMaterial(material);
    viewport_->renderer().setLighting(look_->lighting());
    viewport_->update();
    scheduleStats();
}

void MainWindow::adjustCamera(float yawDegrees, float pitchDegrees, float dolly) {
    viewport_->camera().orbit(yawDegrees, pitchDegrees);
    if (dolly > 0.0f) viewport_->camera().dolly(dolly);
    viewport_->renderer().invalidateAccumulation();
    viewport_->syncView();
    viewport_->update();
}

void MainWindow::lookAt(const QVector3D& target, float distance) {
    viewport_->camera().setTarget(target);
    if (distance > 0.0f) viewport_->camera().setDistance(distance);
    viewport_->renderer().invalidateAccumulation();
    viewport_->syncView();
    viewport_->update();
}

void MainWindow::applyMaterialPreset(const QString& name) { look_->applyMaterialPreset(name); }

void MainWindow::applyLightingPreset(const QString& name) { look_->applyLightingPreset(name); }

void MainWindow::setToneMap(const QString& name) {
    LightingSetup lighting = look_->lighting();
    const QString n = name.toLower();
    lighting.toneMap = n == QStringLiteral("none") ? ToneMap::None : n == QStringLiteral("agx") ? ToneMap::AgX : ToneMap::ACES;
    look_->setLighting(lighting);
    shell_->lookCard()->setLighting(lighting);
    applyLook();
}

void MainWindow::setBackground(const QString& name) {
    LightingSetup lighting = look_->lighting();
    const QString n = name.toLower();
    lighting.background = n == QStringLiteral("solid")         ? Background::Solid
                          : n == QStringLiteral("environment") ? Background::Environment
                                                               : Background::Gradient;
    look_->setLighting(lighting);
    shell_->lookCard()->setLighting(lighting);
    applyLook();
}

void MainWindow::setQuality(const QString& name) {
    LightingSetup lighting = look_->lighting();
    lighting.quality = name.compare(QStringLiteral("interactive"), Qt::CaseInsensitive) == 0 ? Quality::Interactive : Quality::Refine;
    look_->setLighting(lighting);
    shell_->lookCard()->setLighting(lighting);
    applyLook();
}

void MainWindow::setInteractiveQuality(const QString& name) {
    LightingSetup lighting = look_->lighting();
    lighting.interactiveQuality = name.compare(QStringLiteral("full"), Qt::CaseInsensitive) == 0 ? InteractiveQuality::Full : InteractiveQuality::Adaptive;
    look_->setLighting(lighting);
    shell_->lookCard()->setLighting(lighting);
    applyLook();
}

void MainWindow::setShowScalp(bool on) {
    scalp_->setChecked(on);  // the toggle reaches the renderer
}

void MainWindow::setLookdev(bool on) {
    if (lookdev_->isChecked() != on) {
        lookdev_->setChecked(on);  // comes back here through the toggle
        return;
    }
    lookdevWanted_ = on;
    applyLookdev();
    viewport_->update();
}

void MainWindow::applyLookdev() {
    viewport_->renderer().setLookdev(lookdevWanted_ && settings_.colorMode == kSolidColors && settings_.braidTubes.empty());
}

}  // namespace groomlab::app
