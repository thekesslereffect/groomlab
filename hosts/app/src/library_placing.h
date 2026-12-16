// SPDX-License-Identifier: Apache-2.0
#pragma once

// A library groom being set down by hand in the viewport: the asset drawn where it lies on the
// mesh, a ring round it, its mirrored copy on the other side, all moved by the pointer (click: set
// down; drag: move; Ctrl: turn; Shift: size; Enter: done; Esc: not). Where it goes is the core's
// (GroomPlacing, groom_placing.h, every host's); the window brings it in for good when it ended
// (MainWindow::finishLibraryPlacing).

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <QTemporaryDir>

#include "groomlab/groom_placing.h"
#include "renderer.h"
#include "viewport.h"

namespace groomlab::app {

class LibraryPlacing : public ViewportTool {
public:
    // The asset at `path` (a groom file) over `target`, the mesh as posed now. Throws
    // std::runtime_error (a file that does not read).
    LibraryPlacing(const std::string& path, MeshPtr target);

    std::function<void()> changed;           // it moved, was turned, sized or mirrored
    std::function<void(bool done)> ended;    // Done or Enter (true), Cancel or Esc; it may delete this

    const groomlab::GroomPlacing& placing() const { return placing_; }
    const std::string& path() const { return path_; }  // the asset's
    bool ready() const { return placing_.placer().onMesh(); }  // it lies somewhere: Done can be pressed
    void setTurn(float degrees);
    void setSize(float size);
    void setMirror(bool on);
    void put(const Vec3f& point);  // set down at the mesh's point nearest `point` (a script's click)

    // The grooms of one side as their file has them (Y up): the asset's, or its mirrored copy's.
    // `side` as GroomPlacing::spots.
    std::vector<GroomFile> grooms(std::size_t side) const;
    // The hair where it lies, both sides, for the renderer.
    std::vector<GroomRenderer::OtherGroom> lines() const { return lines_; }

    void hover(const Pointer& at) override;
    void press(const Pointer& at) override;
    void drag(const Pointer& at) override;
    void release() override;
    void finish() override;
    void cancel() override;
    const DisplayGeometry& overlay() const override { return overlay_; }
    std::uint64_t overlayVersion() const override { return version_; }

private:
    using Lines = std::vector<std::shared_ptr<const DisplayGeometry>>;
    LibraryPlacing(const std::string& path, std::vector<GroomFile> grooms, MeshPtr target);
    static Lines hairOf(const std::string& path);  // every groom of the file, on its own scalp
    void end(bool done);
    void moved();

    std::string path_;
    std::unique_ptr<QTemporaryDir> folder_;  // the mirrored copy's
    std::string mirrored_;
    groomlab::GroomPlacing placing_;
    std::vector<Lines> hair_;  // a side: its grooms' hair on their own scalps
    std::vector<GroomRenderer::OtherGroom> lines_;
    DisplayGeometry overlay_;
    std::uint64_t version_ = 1;
};

}  // namespace groomlab::app
