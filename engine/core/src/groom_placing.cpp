// SPDX-License-Identifier: Apache-2.0
#include "groomlab/groom_placing.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>

#include "groomlab/frames.h"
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
    if (byHand && target && !grooms.empty()) {
        plan.anchor = groomAssetAnchor(grooms, upAxis);
        if (plan.anchor.patch || plan.way != "markers") plan.way = "hand";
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
    planned_ = planGroomAsset(grooms, target_.get(), upAxis, {}, false).way;
    Aabb box;
    for (const MeshPtr& scalp : scalpsIn(grooms, upAxis)) {
        if (!scalp) continue;
        if (!own_) own_ = scalp;
        for (const Vec3f& p : scalp->points()) box.expand(p);
    }
    lo_ = box.lo;
    hi_ = box.hi;
}

GroomPlacing::Held GroomPlacing::held(const SurfacePoint& at) const {
    return {at.position, facingOverPatch(*target_, at, placer_.anchor().radius * placer_.size())};
}

std::optional<SurfacePoint> GroomPlacing::under(const Vec3f& origin, const Vec3f& direction) const {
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
    return at;
}

void GroomPlacing::layAsOnItsOwn() {
    const PatchAnchor& anchor = placer_.anchor();
    // How the skin under the hair went from its own mesh to this one; the whole mesh where that is too
    // little to tell.
    const std::vector<Vec3f>&own = own_->points(), &now = target_->points();
    std::vector<Vec3f> from, to;
    for (std::size_t i = 0; i < own.size(); ++i) {
        if ((own[i] - anchor.point).length() > 1.5f * anchor.reach()) continue;
        from.push_back(own[i]);
        to.push_back(now[i]);
    }
    Similarity went;
    try {
        went = from.size() < 12 ? fitSimilarity(own, now) : fitSimilarity(from, to);
    } catch (const std::invalid_argument&) {  // (flattened to a line)
    }
    const StrandRoot root = own_->closestPoint(anchor.point).root;
    placer_.setSize(std::abs(went.scale - 1.0f) < 1e-3f ? 1.0f : went.scale);
    placer_.lay(target_->position(root), went.rotation * anchor.normal, went.rotation);
}

bool GroomPlacing::fit() {
    if (planned_ == "same") {
        layAsOnItsOwn();
        start_ = placer_.pose();
        return true;
    }
    const Aabb to = boxOf(*target_);
    if (groomAssetPlacement(false, lo_, hi_, to.lo, to.hi) != "bounds") return false;
    const float scale = to.diagonal() / (hi_ - lo_).length();
    placer_.setSize(scale);
    put(to.center() + (placer_.anchor().point - (lo_ + hi_) * 0.5f) * scale);
    start_ = placer_.pose();
    return true;
}

std::string GroomPlacing::way() const {
    if (!start_ || (planned_ != "same" && (planned_ != "bounds" || placer_.anchor().patch))) return "hand";
    const Similarity now = placer_.pose();
    const float far = std::max((hi_ - lo_).length(), 1e-20f) * start_->scale;
    for (const Vec3f& p : {lo_, hi_, Vec3f{lo_.x, hi_.y, lo_.z}, Vec3f{hi_.x, lo_.y, lo_.z}}) {
        if ((now.apply(p) - start_->apply(p)).length() > 1e-5f * far) return "hand";
    }
    return planned_;
}

void GroomPlacing::put(const Vec3f& point, const std::optional<Vec3f>& normal) {
    const Held at = held(target_->closestPoint(point));
    placer_.setDown(false);
    placer_.hover(at.point, normal ? *normal : at.normal);
    placer_.setDown(true);
}

bool GroomPlacing::hover(const Vec3f& origin, const Vec3f& direction) {
    if (placer_.down()) return false;
    const std::optional<SurfacePoint> at = under(origin, direction);
    if (!at) return false;
    const Held there = held(*at);
    return placer_.hover(there.point, there.normal);
}

void GroomPlacing::grab(const SurfacePoint& at) {
    const Similarity pose = placer_.pose();
    grab_ = Grab{at, pose, pose.apply(placer_.anchor().point)};
    // Well beside a patch: it is fetched to the pointer.
    if (placer_.anchor().patch && (at.position - grab_->point).length() > placer_.anchor().reach() * placer_.size()) grab_->point = at.position;
}

bool GroomPlacing::press(PatchPlacer::Drag drag, float x, float y, const Vec3f& origin, const Vec3f& direction) {
    const std::optional<SurfacePoint> at = under(origin, direction);
    moving_ = !placer_.down() || drag == PatchPlacer::Drag::Move;
    if (!placer_.down()) {
        if (!at) return false;
        const Held there = held(*at);
        placer_.hover(there.point, there.normal);
    }
    placer_.press(drag, x, y);
    grab_.reset();
    if (moving_ && at) grab(*at);
    return true;
}

void GroomPlacing::release() {
    placer_.release();
    grab_.reset();
    moving_ = false;
}

bool GroomPlacing::drag(float x, float y, const Vec3f& origin, const Vec3f& direction) {
    if (!moving_) return placer_.drag(x, y, nullptr, nullptr);
    const std::optional<SurfacePoint> at = under(origin, direction);
    if (!at) return false;
    if (!grab_) grab(*at);  // (pressed beside the mesh)
    if (!placer_.anchor().patch) {
        // Round the middle of the mesh, all of it together.
        const Vec3f middle = boxOf(*target_).center();
        const Vec3f was = (grab_->at.position - middle).normalized(), now = (at->position - middle).normalized();
        if (!(was.length() > 0.0f) || !(now.length() > 0.0f)) return false;
        Similarity round;
        Mat3f& r = round.rotation;
        const std::array<Vec3f, 3> axes = {rotateBetween({1, 0, 0}, was, now), rotateBetween({0, 1, 0}, was, now), rotateBetween({0, 0, 1}, was, now)};
        for (std::size_t k = 0; k < 3; ++k) {
            const auto of = [k](const Vec3f& v) { return k == 0 ? v.x : k == 1 ? v.y : v.z; };
            r.rows[k] = {of(axes[0]), of(axes[1]), of(axes[2])};
        }
        const Vec3f to = middle + r * (grab_->point - middle);
        Mat3f turned;
        const Mat3f& held = grab_->pose.rotation;
        for (std::size_t k = 0; k < 3; ++k) {
            turned.rows[k] = held.rows[0] * r.rows[k].x + held.rows[1] * r.rows[k].y + held.rows[2] * r.rows[k].z;
        }
        placer_.lay(target_->closestPoint(to).position, turned * placer_.anchor().normal, turned);
        return true;
    }
    // As far from the pointer as it was pressed, along the skin.
    const auto out = [&](const SurfacePoint& p) { return p.root.face >= 0 ? target_->normal(p.root).normalized() : p.normal; };
    const Vec3f beside = rotateBetween(grab_->point - grab_->at.position, out(grab_->at), out(*at));
    const Held there = held(beside.length() > 0.0f ? target_->closestPoint(at->position + beside) : *at);
    return placer_.drag(x, y, &there.point, &there.normal);
}

std::vector<GroomPlacing::Spot> GroomPlacing::spots() const {
    std::vector<Spot> out;
    if (!placer_.onMesh()) return out;
    const PatchAnchor& anchor = placer_.anchor();
    auto spot = [&](const Similarity& pose, const Vec3f& point, const Vec3f& normal) {
        const Vec3f way = (pose.rotation * normal).normalized();
        out.push_back({pose, pose.apply(point), way, anchor.reach() * pose.scale, anchor.patch ? way : Vec3f{}});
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
