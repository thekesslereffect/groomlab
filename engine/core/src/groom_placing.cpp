// SPDX-License-Identifier: Apache-2.0
#include "groomlab/groom_placing.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

#include "groomlab/groom_library.h"
#include "groomlab/groom_package.h"

namespace groomlab {

namespace {

Aabb boxOf(const ScalpMesh& mesh) {
    Aabb box;
    for (const Vec3f& p : mesh.points()) box.expand(p);
    return box;
}

// The scalps of `grooms` in a world of `upAxis`.
std::vector<MeshPtr> scalpsIn(const std::vector<GroomFile>& grooms, const std::string& upAxis) {
    std::vector<MeshPtr> out;
    for (const GroomFile& given : grooms) {
        GroomFile file = given;
        convertUpAxis(file, upAxis == "Z" || upAxis == "z" ? "Z" : "Y");
        out.push_back(file.data.scalp);
    }
    return out;
}

}  // namespace

// ---- Adding ----

std::vector<std::string> groomAssetNames(const std::vector<std::string>& names, const std::string& fallback) {
    auto safe = [](std::string text) {
        for (char& c : text) {
            const auto u = static_cast<unsigned char>(c);
            if (u < 128 && !std::isalnum(u)) c = '_';
        }
        return text;
    };
    std::vector<std::string> out;
    for (const std::string& name : names) {
        std::string base = safe(name.empty() ? fallback : name);
        if (base.empty()) base = "groom";
        std::string free = base;
        for (int k = 2; std::find(out.begin(), out.end(), free) != out.end(); ++k) free = base + "_" + std::to_string(k);
        out.push_back(free);
    }
    return out;
}

GroomAssetPlan planGroomAsset(const std::vector<GroomFile>& grooms, const ScalpMesh* target, const std::string& upAxis,
                              const std::string& fallback, bool byHand) {
    GroomAssetPlan plan;
    std::vector<std::string> names;
    for (const GroomFile& g : grooms) names.push_back(g.name);
    names = groomAssetNames(names, fallback);
    const std::vector<int> shared = sharedGroomScalps(grooms);
    const std::vector<MeshPtr> scalps = scalpsIn(grooms, upAxis);
    static const std::vector<std::string> kRank = {"own", "same", "bounds", "markers"};
    auto rank = [](const std::string& way) { return std::find(kRank.begin(), kRank.end(), way) - kRank.begin(); };
    Aabb to;
    if (target) to = boxOf(*target);
    for (std::size_t i = 0; i < grooms.size(); ++i) {
        GroomAssetPart part{static_cast<int>(i), names[i], shared[i], "own"};
        if (target) {
            const MeshPtr& own = scalps[i];
            const bool same = scalpMismatch(target, own.get()).empty();
            const Aabb from = own ? boxOf(*own) : to;
            part.way = groomAssetPlacement(same, from.lo, from.hi, to.lo, to.hi);
        }
        if (rank(part.way) > rank(plan.way)) plan.way = part.way;
        plan.grooms.push_back(std::move(part));
    }
    if (byHand && (plan.way == "bounds" || plan.way == "markers")) {
        plan.anchor = groomAssetAnchor(grooms, upAxis);
        if (plan.anchor.patch) plan.way = "hand";
    }
    return plan;
}

// ---- By hand ----

PatchPlacer::Drag placingDrag(bool ctrl, bool shift) {
    return ctrl ? PatchPlacer::Drag::Turn : shift ? PatchPlacer::Drag::Size : PatchPlacer::Drag::Move;
}

PatchPlacer::Drag placingDragFromName(const std::string& name) {
    if (name == "move") return PatchPlacer::Drag::Move;
    if (name == "turn") return PatchPlacer::Drag::Turn;
    if (name == "size") return PatchPlacer::Drag::Size;
    throw std::invalid_argument("a drag is move, turn or size, not " + name);
}

GroomPlacing::GroomPlacing(const std::vector<GroomFile>& grooms, MeshPtr target, const std::string& upAxis)
    : target_(std::move(target)), placer_(groomAssetAnchor(grooms, upAxis)) {
    if (!target_ || target_->triangleCount() == 0) throw std::invalid_argument("the mesh to put the groom on has no faces");
    Aabb box;
    for (const MeshPtr& scalp : scalpsIn(grooms, upAxis)) {
        if (!scalp) continue;
        for (const Vec3f& p : scalp->points()) box.expand(p);
    }
    lo_ = box.lo;
    hi_ = box.hi;
}

GroomPlacing::Held GroomPlacing::held(const SurfacePoint& at) const {
    return {at.position, facingOverPatch(*target_, at, placer_.anchor().radius * placer_.size())};
}

std::optional<GroomPlacing::Held> GroomPlacing::under(const Vec3f& origin, const Vec3f& direction) const {
    if (!(direction.length() > 0.0f)) return {};
    const Vec3f way = direction.normalized();
    SurfacePoint at;
    float t = 0.0f;
    bool hit = target_->intersectRay(origin, way, &at, &t);
    if (!hit || at.normal.dot(way) > 0.0f) {
        // Nothing, or the mesh's far side from within: the ray may have gone between two faces, right
        // along their edge (the middle of a symmetric face). A hair beside it, what is nearer is meant.
        const Vec3f side = way.cross(std::abs(way.x) < 0.5f ? Vec3f{1, 0, 0} : Vec3f{0, 1, 0}).normalized();
        const Vec3f up = way.cross(side);
        for (const Vec3f& off : {side + up, side - up, up - side, -side - up}) {
            SurfacePoint near;
            float s = 0.0f;
            if (!target_->intersectRay(origin, (way + off * 1e-4f).normalized(), &near, &s) || (hit && s >= t)) continue;
            at = near, t = s, hit = true;
        }
    }
    if (!hit) return {};
    return held(at);
}

bool GroomPlacing::fit() {
    const Aabb to = boxOf(*target_);
    if (groomAssetPlacement(false, lo_, hi_, to.lo, to.hi) != "bounds") return false;
    const float scale = to.diagonal() / (hi_ - lo_).length();
    placer_.setSize(scale);
    put(to.center() + (placer_.anchor().point - (lo_ + hi_) * 0.5f) * scale);
    return true;
}

void GroomPlacing::put(const Vec3f& point, const std::optional<Vec3f>& normal) {
    const Held at = held(target_->closestPoint(point));
    placer_.setDown(false);
    placer_.hover(at.point, normal ? *normal : at.normal);
    placer_.setDown(true);
}

bool GroomPlacing::hover(const Vec3f& origin, const Vec3f& direction) {
    if (placer_.down()) return false;
    const std::optional<Held> at = under(origin, direction);
    return at && placer_.hover(at->point, at->normal);
}

bool GroomPlacing::press(PatchPlacer::Drag drag, float x, float y, const Vec3f& origin, const Vec3f& direction) {
    if (!placer_.down()) {
        const std::optional<Held> at = under(origin, direction);
        if (!at) return false;
        placer_.hover(at->point, at->normal);
    }
    placer_.press(drag, x, y);
    return true;
}

bool GroomPlacing::drag(float x, float y, const Vec3f& origin, const Vec3f& direction) {
    const std::optional<Held> at = under(origin, direction);
    return placer_.drag(x, y, at ? &at->point : nullptr, at ? &at->normal : nullptr);
}

std::vector<GroomPlacing::Spot> GroomPlacing::spots() const {
    std::vector<Spot> out;
    if (!placer_.onMesh()) return out;
    const PatchAnchor& anchor = placer_.anchor();
    auto spot = [&](const Similarity& pose, const Vec3f& point, const Vec3f& normal) {
        out.push_back({pose, pose.apply(point), (pose.rotation * normal).normalized(), anchor.reach() * pose.scale});
    };
    const Similarity pose = placer_.pose();
    spot(pose, anchor.point, anchor.normal);
    if (mirror_) {
        auto flipped = [](const Vec3f& v) { return Vec3f{-v.x, v.y, v.z}; };
        spot(mirroredPose(pose, anchor, *target_), flipped(anchor.point), flipped(anchor.normal));
    }
    return out;
}

}  // namespace groomlab
