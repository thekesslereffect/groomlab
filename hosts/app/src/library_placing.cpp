// SPDX-License-Identifier: Apache-2.0
#include "library_placing.h"

#include <cmath>
#include <stdexcept>

#include "groom_document.h"
#include "groomlab/editor/tool_overlay.h"
#include "groomlab/patch_placement.h"
#include "main_window_internal.h"

namespace groomlab::app {

namespace {

constexpr double kPointsShown = 400000.0;  // of the asset's hair while it is placed
constexpr int kRingSides = 64;
constexpr std::array<float, 4> kHair{0.42f, 0.33f, 0.22f, 1.0f};  // light: it reads on a scalp and over dark hair
constexpr std::array<float, 3> kRing{1.0f, 0.55f, 0.15f};

std::vector<GroomFile> readUpright(const std::string& path) {
    std::vector<GroomFile> grooms = readGroomFiles(path);
    for (GroomFile& g : grooms) convertUpAxis(g, "Y");
    return grooms;
}

}  // namespace

LibraryPlacing::LibraryPlacing(const std::string& path, MeshPtr target) : LibraryPlacing(path, readUpright(path), std::move(target)) {}

LibraryPlacing::LibraryPlacing(const std::string& path, std::vector<GroomFile> grooms, MeshPtr target)
    : path_(path), placing_(grooms, std::move(target), "Y") {
    hair_.push_back(hairOf(path_));
    placing_.fit();
    moved();
}

LibraryPlacing::Lines LibraryPlacing::hairOf(const std::string& path) {
    Lines out;
    const int count = GroomDocument::groomCount(path);
    for (int i = 0; i < count; ++i) {
        const std::unique_ptr<GroomDocument> groom = GroomDocument::open(path, i);
        ViewRequest request;
        request.viewport = true;
        request.pointBudget = kPointsShown / count;
        out.push_back(strandLines(groom->evaluate(request).strands));
    }
    return out;
}

std::vector<GroomFile> LibraryPlacing::grooms(std::size_t side) const { return readUpright(side == 0 ? path_ : mirrored_); }

void LibraryPlacing::setTurn(float degrees) {
    placing_.placer().setTurn(degrees);
    moved();
}

void LibraryPlacing::setSize(float size) {
    placing_.placer().setSize(size);
    moved();
}

void LibraryPlacing::setMirror(bool on) {
    if (on == placing_.mirror()) return;
    if (on && hair_.size() < 2) {
        // The mirrored copy, written once beside nothing of the user's (its images read where they are).
        folder_ = std::make_unique<QTemporaryDir>();
        if (!folder_->isValid()) throw std::runtime_error("no temporary folder for the mirrored copy");
        mirrored_ = folder_->filePath(QStringLiteral("mirrored.groom")).toStdString();
        writeMirroredGroomFile(path_, mirrored_);
        hair_.push_back(hairOf(mirrored_));
    }
    placing_.setMirror(on);
    moved();
}

void LibraryPlacing::put(const Vec3f& point) {
    placing_.put(point);
    moved();
}

void LibraryPlacing::moved() {
    lines_.clear();
    overlay_ = DisplayGeometry();
    overlay_.overlay = true;
    const std::vector<groomlab::GroomPlacing::Spot> spots = placing_.spots();
    for (std::size_t side = 0; side < spots.size() && side < hair_.size(); ++side) {
        const groomlab::GroomPlacing::Spot& spot = spots[side];
        for (const std::shared_ptr<const DisplayGeometry>& own : hair_[side]) {
            if (!own) continue;
            auto there = std::make_shared<DisplayGeometry>(*own);
            for (std::size_t i = 0; i + 2 < there->positions.size(); i += 3) {
                const Vec3f p = spot.pose.apply({there->positions[i], there->positions[i + 1], there->positions[i + 2]});
                there->positions[i] = p.x;
                there->positions[i + 1] = p.y;
                there->positions[i + 2] = p.z;
            }
            lines_.push_back({there, kHair});
        }
        // The ring round the hair, its top marked, so a turn is seen.
        const Vec3f top = (spot.pose.rotation * Vec3f{0.0f, 1.0f, 0.0f});
        Vec3f up = top - spot.normal * top.dot(spot.normal);
        if (up.length() < 1e-3f) {
            const Vec3f front = spot.pose.rotation * Vec3f{0.0f, 0.0f, -1.0f};
            up = front - spot.normal * front.dot(spot.normal);
        }
        up = up.normalized();
        const Vec3f across = spot.normal.cross(up);
        std::vector<Vec3f> ring;
        for (int k = 0; k <= kRingSides; ++k) {
            const float a = 6.2831853f * static_cast<float>(k) / kRingSides;
            ring.push_back(spot.point + (up * std::cos(a) + across * std::sin(a)) * spot.radius);
        }
        appendColoredLine(overlay_, ring, kRing);
        appendColoredLine(overlay_, {spot.point + up * spot.radius, spot.point + up * (spot.radius * 1.25f)}, kRing);
    }
    ++version_;
    if (changed) changed();
}

void LibraryPlacing::hover(const Pointer& at) {
    if (placing_.hover(at.origin, at.direction)) moved();
}

void LibraryPlacing::press(const Pointer& at) {
    const bool was = placing_.placer().down();
    if (placing_.press(placingDrag(at.ctrl, at.shift), at.x, at.y, at.origin, at.direction) || placing_.placer().down() != was) moved();
}

void LibraryPlacing::drag(const Pointer& at) {
    if (placing_.drag(at.x, at.y, at.origin, at.direction)) moved();
}

void LibraryPlacing::release() { placing_.release(); }

void LibraryPlacing::finish() {
    if (ready()) end(true);
}

void LibraryPlacing::cancel() { end(false); }

void LibraryPlacing::end(bool done) {
    const std::function<void(bool)> tell = ended;  // (it may delete this)
    if (tell) tell(done);
}

}  // namespace groomlab::app
