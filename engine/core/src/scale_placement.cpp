// SPDX-License-Identifier: Apache-2.0
#include "groomlab/scale_placement.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include <nlohmann/json.hpp>

#include "groomlab/frames.h"
#include "groomlab/graph.h"
#include "groomlab/instances.h"
#include "groomlab/operators.h"
#include "groomlab/portable_math.h"
#include "groomlab/random.h"
#include "groomlab/scalp_mesh.h"

namespace groomlab {

namespace {

constexpr float kDegrees = 0.017453293f;

// The skin's frame at `root`: its normal and the fixed direction across it (acrossAt), at right angles.
bool skinFrame(const ScalpMesh& scalp, const StrandRoot& root, Vec3f* normal, Vec3f* across) {
    if (!scalp.contains(root)) return false;
    Vec3f n = scalp.normal(root);
    if (n.length() < 1e-12f) return false;
    n = n.normalized();
    Vec3f a = scalp.acrossAt(root);
    a = a - n * a.dot(n);
    if (a.length() < 1e-12f) a = anyPerpendicular(n);
    *normal = n;
    *across = a.normalized();
    return true;
}

}  // namespace

std::vector<PlacedScale> placedScalesFromJson(const std::string& text, std::uint64_t* scalp) {
    std::vector<PlacedScale> out;
    if (scalp) *scalp = 0;
    if (text.empty()) return out;
    const nlohmann::json data = nlohmann::json::parse(text, nullptr, false);
    const nlohmann::json* list = &data;
    if (data.is_object()) {
        const auto topology = data.find("scalp");
        if (scalp && topology != data.end() && topology->is_number_unsigned()) *scalp = topology->get<std::uint64_t>();
        const auto scales = data.find("scales");
        if (scales == data.end()) return out;
        list = &*scales;
    }
    if (!list->is_array()) return out;
    out.reserve(list->size());
    for (const nlohmann::json& e : *list) {
        if (!e.is_array() || e.size() < 6) continue;
        bool numbers = true;
        for (const nlohmann::json& v : e) numbers = numbers && v.is_number();
        if (!numbers) continue;
        PlacedScale s;
        s.root.face = e[0].get<std::int32_t>();
        s.root.u = e[1].get<float>();
        s.root.v = e[2].get<float>();
        s.angle = e[3].get<float>();
        s.length = e[4].get<float>();
        s.mesh = e[5].get<int>();
        s.id = e.size() > 6 && e[6].is_number_unsigned() ? e[6].get<std::uint64_t>() : 0;
        if (e.size() > 9) s.position = {e[7].get<float>(), e[8].get<float>(), e[9].get<float>()};
        if (s.root.face < 0 || !std::isfinite(s.root.u) || !std::isfinite(s.root.v) || !std::isfinite(s.angle) ||
            !std::isfinite(s.length) || !(s.length > 0.0f)) {
            continue;
        }
        out.push_back(s);
    }
    // Ids missing (or repeated) get the next free ones, in order.
    std::uint64_t next = nextPlacedScaleId(out);
    for (std::size_t i = 0; i < out.size(); ++i) {
        bool taken = out[i].id == 0;
        for (std::size_t j = 0; !taken && j < i; ++j) taken = out[j].id == out[i].id;
        if (taken) out[i].id = next++;
    }
    return out;
}

std::string placedScalesJson(const std::vector<PlacedScale>& scales, std::uint64_t scalp) {
    nlohmann::json list = nlohmann::json::array();
    for (const PlacedScale& s : scales) {
        list.push_back({s.root.face, s.root.u, s.root.v, s.angle, s.length, s.mesh, s.id, s.position.x, s.position.y, s.position.z});
    }
    return nlohmann::json{{"scalp", scalp}, {"scales", list}}.dump();
}

std::vector<PlacedScale> placedScalesOn(const ScalpMesh& mesh, std::vector<PlacedScale> scales, std::uint64_t topology) {
    if (topology != 0 && topology == mesh.topologyHash()) return scales;
    std::vector<PlacedScale> out;
    out.reserve(scales.size());
    for (PlacedScale s : scales) {
        // (Saved without a topology, rooted where they are: when the root is on the mesh, kept.)
        if (topology == 0 && mesh.contains(s.root)) {
            out.push_back(s);
            continue;
        }
        const SurfacePoint near = mesh.closestPoint(s.position);
        if (!mesh.contains(near.root)) continue;
        s.root = near.root;
        out.push_back(s);
    }
    return out;
}

Vec3f placedScaleDirection(const ScalpMesh& scalp, const PlacedScale& scale) {
    Vec3f n, a;
    if (!skinFrame(scalp, scale.root, &n, &a)) return {};
    const float c = pm::cos(scale.angle), s = pm::sin(scale.angle);
    return (a * c + n.cross(a) * s).normalized();
}

float placedScaleAngle(const ScalpMesh& scalp, const StrandRoot& root, const Vec3f& direction) {
    Vec3f n, a;
    if (!skinFrame(scalp, root, &n, &a)) return 0.0f;
    const Vec3f d = direction - n * direction.dot(n);
    if (d.length() < 1e-12f) return 0.0f;
    return pm::atan2(d.dot(n.cross(a)), d.dot(a));
}

PlacedScale placeScaleByDrag(const ScalpMesh& scalp, const StrandRoot& root, const Vec3f& screenDown, float length,
                             float turnDegrees) {
    PlacedScale out;
    out.root = root;
    out.length = std::abs(length);
    Vec3f n, a;
    if (!skinFrame(scalp, root, &n, &a)) return out;
    Vec3f d = screenDown - n * screenDown.dot(n);
    // Looking straight down the normal at the screen's down: any way across.
    if (d.length() < 1e-6f * std::max(screenDown.length(), 1e-12f)) d = a;
    d = d.normalized();
    // Turned about the normal (counter-clockwise from outside for a positive turn).
    const float t = turnDegrees * kDegrees, c = pm::cos(t), s = pm::sin(t);
    d = d * c + n.cross(d) * s;
    out.angle = placedScaleAngle(scalp, root, d);
    return out;
}

int pickPlacingMesh(int count, bool random, const std::vector<float>& shares, float draw, int current) {
    if (count <= 1) return 0;
    if (!random) return std::clamp(current, 0, count - 1);
    auto share = [&](int i) {
        const float w = static_cast<std::size_t>(i) < shares.size() ? shares[static_cast<std::size_t>(i)] : 1.0f;
        return std::isfinite(w) ? std::max(w, 0.0f) : 0.0f;
    };
    float sum = 0.0f;
    for (int i = 0; i < count; ++i) sum += share(i);
    const float pick = std::clamp(draw, 0.0f, 1.0f);
    if (!(sum > 0.0f)) return std::min(static_cast<int>(pick * static_cast<float>(count)), count - 1);
    const float target = pick * sum;
    float upTo = 0.0f;
    int which = 0;
    for (int i = 0; i < count; ++i) {
        if (share(i) <= 0.0f) continue;
        which = i;  // (the last with any: rounding past the end)
        upTo += share(i);
        if (target < upTo) break;
    }
    return which;
}

std::uint64_t nextPlacedScaleId(const std::vector<PlacedScale>& scales) {
    std::uint64_t most = 0;
    for (const PlacedScale& s : scales) most = std::max(most, s.id);
    return most + 1;
}

int nearestPlacedScale(const ScalpMesh& scalp, const std::vector<PlacedScale>& scales, const Vec3f& point, float radius) {
    int best = -1;
    float bestDistance = radius;
    for (std::size_t i = 0; i < scales.size(); ++i) {
        if (!scalp.contains(scales[i].root)) continue;
        const float d = (scalp.position(scales[i].root) - point).length();
        if (d <= bestDistance) {
            bestDistance = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

std::vector<Vec3f> placedScaleOutline(const ScalpMesh& scalp, const PlacedScale& scale, float breadthRatio) {
    Vec3f n, a;
    if (!skinFrame(scalp, scale.root, &n, &a)) return {};
    const Vec3f y = placedScaleDirection(scalp, scale);
    const Vec3f x = y.cross(n).normalized();
    const Vec3f base = scalp.position(scale.root);
    const Vec3f half = x * (0.5f * scale.length * std::max(breadthRatio, 0.0f));
    const Vec3f tip = y * scale.length;
    return {base - half, base + half, base + tip + half, base + tip - half};
}

namespace {

// Where the ray under (x, y) meets `scalp`, false when it misses.
bool hitSkin(const ToolView& view, const ScalpMesh& scalp, float x, float y, SurfacePoint* hit, Vec3f* direction = nullptr) {
    Vec3f origin, dir;
    if (!view.ray(x, y, origin, dir)) return false;
    if (!scalp.intersectRay(origin, dir, hit) || !scalp.contains(hit->root)) return false;
    if (direction) *direction = dir;
    return true;
}

// The world offset of `pixels` (dx, dy) on screen from `at`: the ray there met with the plane through
// `at` facing the camera (zero when it meets none).
Vec3f screenOffset(const ToolView& view, const Vec3f& at, const Vec3f& look, float x, float y) {
    Vec3f o, d;
    if (!view.ray(x, y, o, d) || std::abs(d.dot(look)) <= 1e-9f) return {};
    const float t = (at - o).dot(look) / d.dot(look);
    return o + d * t - at;
}

}  // namespace

bool ScalePlacingTool::press(const ToolView& view, const ScalpMesh& scalp, float x, float y, bool remove) {
    active_ = false;
    SurfacePoint hit;
    Vec3f direction;
    if (!hitSkin(view, scalp, x, y, &hit, &direction)) return false;
    Vec3f eye, look;
    bool ortho = false;
    if (!view.camera(eye, look, ortho) || look.length() < 1e-12f) look = direction;
    look = look.normalized();
    // A pixel's size at the press, and the screen's down there (view y is up: 100 pixels below).
    const Vec3f right = screenOffset(view, hit.position, look, x + 100.0f, y);
    const Vec3f down = screenOffset(view, hit.position, look, x, y - 100.0f);
    if (right.length() < 1e-12f || down.length() < 1e-12f) return false;
    perPixel_ = right.length() / 100.0f;
    down_ = down.normalized();
    root_ = hit.root;
    hit_ = current_ = hit.position;
    path_.assign(1, hit.position);
    pressX_ = x_ = x;
    pressY_ = y_ = y;
    remove_ = remove;
    dragged_ = false;
    removeRadius_ = kRemovePixels * perPixel_;
    active_ = true;
    return true;
}

void ScalePlacingTool::drag(const ToolView& view, const ScalpMesh& scalp, float x, float y) {
    if (!active_) return;
    x_ = x;
    y_ = y;
    if (std::abs(x - pressX_) >= kPlaceDeadZone || std::abs(y - pressY_) >= kPlaceDeadZone) dragged_ = true;
    if (remove_) {
        // The path the removing stroke paints over (points a third of its reach apart, filled in).
        SurfacePoint hit;
        if (!hitSkin(view, scalp, x, y, &hit)) return;
        current_ = hit.position;
        const Vec3f last = path_.empty() ? hit.position : path_.back();
        const float gap = (hit.position - last).length(), step = std::max(removeRadius_ / 3.0f, 1e-6f);
        if (path_.empty()) {
            path_.push_back(hit.position);
        } else if (gap >= step) {
            const int steps = std::min(static_cast<int>(gap / step), 256);
            for (int k = 1; k <= steps; ++k) path_.push_back(last + (hit.position - last) * (static_cast<float>(k) / static_cast<float>(steps)));
        }
    }
}

PlacedScale ScalePlacingTool::preview(const ScalpMesh& scalp, const PlacingSettings& settings) const {
    float length = 0.0f, turn = 0.0f;
    const float lastLength = hasLast_ ? lastLength_ : std::max(settings.firstLength, 0.0f);
    if (dragged_) {
        // The run across the screen (either way) is the length; only a rise yet: the last length.
        length = std::abs(x_ - pressX_) >= kPlaceDeadZone ? std::abs(x_ - pressX_) * perPixel_ : lastLength;
        turn = (y_ - pressY_) * kPlaceTurnPerPixel;
    } else {
        length = lastLength;
        turn = hasLast_ ? lastTurn_ : 0.0f;
    }
    return placeScaleByDrag(scalp, root_, down_, length, turn);
}

std::vector<Vec3f> ScalePlacingTool::previewOutline(const ScalpMesh& scalp, const PlacingSettings& settings) const {
    if (!active_ || remove_) return {};
    const PlacedScale s = preview(scalp, settings);
    if (!(s.length > 0.0f)) return {};
    return placedScaleOutline(scalp, s, settings.breadthRatio);
}

std::vector<int> ScalePlacingTool::removing(const ScalpMesh& scalp, const std::vector<PlacedScale>& scales) const {
    std::vector<int> out;
    if (!active_ || !remove_) return out;
    if (!dragged_) {  // a click: the nearest
        const int nearest = nearestPlacedScale(scalp, scales, hit_, removeRadius_);
        if (nearest >= 0) out.push_back(nearest);
        return out;
    }
    for (std::size_t i = 0; i < scales.size(); ++i) {
        if (!scalp.contains(scales[i].root)) continue;
        const Vec3f base = scalp.position(scales[i].root);
        for (const Vec3f& p : path_) {
            if ((base - p).length() <= removeRadius_) {
                out.push_back(static_cast<int>(i));
                break;
            }
        }
    }
    return out;
}

std::string ScalePlacingTool::release(const ScalpMesh& scalp, const std::string& placed, const PlacingSettings& settings) {
    if (!active_) return {};
    std::uint64_t topology = 0;
    std::vector<PlacedScale> scales = placedScalesFromJson(placed, &topology);
    scales = placedScalesOn(scalp, std::move(scales), topology);
    if (remove_) {
        const std::vector<int> gone = removing(scalp, scales);
        active_ = false;
        if (gone.empty()) return {};
        for (auto it = gone.rbegin(); it != gone.rend(); ++it) scales.erase(scales.begin() + *it);
        return placedScalesJson(scales, scalp.topologyHash());
    }
    active_ = false;
    PlacedScale s = preview(scalp, settings);
    s.position = hit_;
    if (!(s.length > 0.0f) || !std::isfinite(s.length)) return {};
    if (dragged_) {  // its like the next click places
        lastLength_ = s.length;
        lastTurn_ = (y_ - pressY_) * kPlaceTurnPerPixel;
        hasLast_ = true;
    }
    s.id = nextPlacedScaleId(scales);
    const float draw = unitFloat(hash64(s.id ^ settings.seed ^ 0x9ACE5EEDull));
    // Cycle: the mesh after the last placed one's (round the list); random: by the shares.
    const int count = std::max(settings.meshes, 1);
    const int next = scales.empty() ? 0 : (std::max(scales.back().mesh, 0) + 1) % count;
    s.mesh = pickPlacingMesh(count, settings.random, settings.shares, draw, next);
    scales.push_back(s);
    return placedScalesJson(scales, scalp.topologyHash());
}

bool placingSettingsOf(const std::string& graphJson, const std::string& node, std::string* placed, PlacingSettings* settings) {
    const nlohmann::json graph = nlohmann::json::parse(graphJson, nullptr, false);
    if (!graph.is_object() || !graph.contains("nodes") || !graph["nodes"].is_array()) return false;
    const nlohmann::json* found = nullptr;
    for (const nlohmann::json& n : graph["nodes"]) {
        if (n.is_object() && n.value("name", std::string()) == node && n.value("type", std::string()) == op::kScales) found = &n;
    }
    if (!found) return false;
    const nlohmann::json params = found->value("params", nlohmann::json::object());
    const std::unique_ptr<Operator> defaults = OperatorRegistry::instance().create(op::kScales);
    auto number = [&](const std::string& name) {
        const auto it = params.find(name);
        return it != params.end() && it->is_number() ? it->get<double>() : defaults->params().getDouble(name);
    };
    auto text = [&](const std::string& name) {
        const auto it = params.find(name);
        return it != params.end() && it->is_string() ? it->get<std::string>() : defaults->params().getString(name);
    };
    if (placed) *placed = text("placed");
    if (!settings) return true;
    std::vector<std::string> meshes = instancePrototypeNames(text("placeMeshes"));
    meshes.erase(std::remove_if(meshes.begin(), meshes.end(), [](const std::string& m) { return m.empty(); }), meshes.end());
    if (meshes.empty()) meshes = instancePrototypeNames(text("prototype"));
    settings->meshes = std::max<int>(1, static_cast<int>(meshes.size()));
    settings->random = text("placeOrder") == "random";
    settings->shares.clear();
    for (int i = 0; i < 8; ++i) settings->shares.push_back(static_cast<float>(number("placeShare" + std::to_string(i + 1))));
    const bool byNode = text("sizeBy") == "node";
    const double length = byNode ? number("plateLength") : 1.0;
    settings->breadthRatio = static_cast<float>(byNode ? number("breadth") / std::max(length, 1e-6) : number("aspect"));
    settings->firstLength = static_cast<float>(std::max(length, 1e-4));
    const auto seed = params.find("seed");
    settings->seed = seed != params.end() && seed->is_number_integer() ? seed->get<std::uint64_t>() : 0;
    return true;
}

}  // namespace groomlab
