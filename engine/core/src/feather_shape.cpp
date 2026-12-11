// SPDX-License-Identifier: Apache-2.0
#include "groomlab/feather_shape.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

#include "groomlab/curve.h"
#include "groomlab/math.h"
#include "groomlab/portable_math.h"

namespace groomlab {

namespace {

using nlohmann::json;

constexpr int kSubdivisions = 32;  // smooth-curve pieces between two drawn points

int sideOf(const json& j) {
    if (!j.is_number()) throw std::runtime_error("a side must be -1 (left) or 1 (right)");
    return j.get<double>() < 0.0 ? -1 : 1;
}

std::vector<FeatherPoint> pointsOf(const json& j, const char* what) {
    if (!j.is_array()) throw std::runtime_error(std::string(what) + " must be a list of [along, out] points");
    std::vector<FeatherPoint> out;
    for (const json& p : j) {
        if (!p.is_array() || p.size() != 2 || !p[0].is_number() || !p[1].is_number()) {
            throw std::runtime_error(std::string(what) + " must be a list of [along, out] points");
        }
        const auto along = static_cast<float>(p[0].get<double>());
        const auto outward = static_cast<float>(p[1].get<double>());
        if (!std::isfinite(along) || !std::isfinite(outward)) continue;
        out.push_back({along, std::max(outward, 0.0f)});
    }
    return out;
}

// A value as the text writes it: to 6 decimals (a millionth of the shaft), as a double, so a float
// of 0.3 is written 0.3, not 0.30000001192092896.
double written(float v) { return std::round(static_cast<double>(v) * 1e6) / 1e6; }

json pointsJson(const std::vector<FeatherPoint>& points) {
    json out = json::array();
    for (const FeatherPoint& p : points) out.push_back({written(p[0]), written(p[1])});
    return out;
}

// The smooth curve through `points` (point i of them is point i * kSubdivisions of it).
std::vector<FeatherPoint> smoothCurve(const std::vector<FeatherPoint>& points) {
    std::vector<Vec3f> in;
    in.reserve(points.size());
    for (const FeatherPoint& p : points) in.push_back({p[0], p[1], 0.0f});
    const std::vector<Vec3f> curve = smoothPolyline(in.data(), in.size(), kSubdivisions);
    std::vector<FeatherPoint> out;
    out.reserve(curve.size());
    for (const Vec3f& p : curve) out.push_back({p.x, std::max(p.y, 0.0f)});
    return out;
}

float cross(float ax, float ay, float bx, float by) { return ax * by - ay * bx; }

}  // namespace

const std::vector<FeatherPoint>& FeatherShape::outline(int side) const {
    if (side < 0) return left.size() >= 2 ? left : right;
    return right.size() >= 2 ? right : left;
}

std::string featherShapeToJson(const FeatherShape& shape) {
    json j = json::object();
    if (!shape.left.empty()) j["left"] = pointsJson(shape.left);
    if (!shape.right.empty()) j["right"] = pointsJson(shape.right);
    if (!shape.flow.empty()) {
        json lines = json::array();
        for (const FeatherFlow& f : shape.flow) lines.push_back({{"side", f.side}, {"points", pointsJson(f.points)}});
        j["flow"] = std::move(lines);
    }
    if (!shape.notches.empty()) {
        json notches = json::array();
        for (const FeatherNotch& n : shape.notches) notches.push_back({{"side", n.side}, {"at", written(n.at)}, {"width", written(n.width)}});
        j["notches"] = std::move(notches);
    }
    if (shape.down > 0.0f) j["down"] = written(shape.down);
    return j.empty() ? std::string() : j.dump();
}

FeatherShape featherShapeFromJson(const std::string& text) {
    FeatherShape shape;
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) return shape;
    json j;
    try {
        j = json::parse(text);
    } catch (const json::parse_error& e) {
        throw std::runtime_error(std::string("a feather shape is not valid text: ") + e.what());
    }
    if (!j.is_object()) throw std::runtime_error("a feather shape must be an object");
    if (j.contains("left")) shape.left = pointsOf(j["left"], "left");
    if (j.contains("right")) shape.right = pointsOf(j["right"], "right");
    if (j.contains("flow")) {
        if (!j["flow"].is_array()) throw std::runtime_error("flow must be a list of lines");
        for (const json& line : j["flow"]) {
            if (!line.is_object() || !line.contains("points")) throw std::runtime_error("a flow line needs its points");
            FeatherFlow f;
            f.side = line.contains("side") ? sideOf(line["side"]) : 1;
            f.points = pointsOf(line["points"], "a flow line");
            if (f.points.size() >= 2) shape.flow.push_back(std::move(f));
        }
    }
    if (j.contains("notches")) {
        if (!j["notches"].is_array()) throw std::runtime_error("notches must be a list");
        for (const json& n : j["notches"]) {
            if (!n.is_object() || !n.contains("at") || !n["at"].is_number()) throw std::runtime_error("a notch needs its at");
            FeatherNotch notch;
            notch.side = n.contains("side") ? sideOf(n["side"]) : 1;
            const auto at = static_cast<float>(n["at"].get<double>());
            if (!std::isfinite(at)) continue;
            notch.at = std::clamp(at, 0.0f, 1.0f);
            if (n.contains("width")) {
                if (!n["width"].is_number()) throw std::runtime_error("a notch's width must be a number");
                const auto width = static_cast<float>(n["width"].get<double>());
                notch.width = std::isfinite(width) ? std::clamp(width, 0.0f, 0.5f) : notch.width;
            }
            shape.notches.push_back(notch);
        }
    }
    if (j.contains("down")) {
        if (!j["down"].is_number()) throw std::runtime_error("down must be a number");
        const auto down = static_cast<float>(j["down"].get<double>());
        shape.down = std::isfinite(down) ? std::max(down, 0.0f) : 0.0f;
    }
    return shape;
}

// ---- FeatherOutline ---------------------------------------------------------------------------

FeatherOutline::FeatherOutline(const std::vector<FeatherPoint>& points) {
    if (points.size() < 2) return;
    std::vector<FeatherPoint> drawn = points;
    if (drawn.front()[0] > drawn.back()[0]) std::reverse(drawn.begin(), drawn.end());  // drawn tip first
    curve_ = smoothCurve(drawn);
    arc_.assign(curve_.size(), 0.0f);
    for (std::size_t i = 1; i < curve_.size(); ++i) {
        const float da = curve_[i][0] - curve_[i - 1][0], dout = curve_[i][1] - curve_[i - 1][1];
        arc_[i] = arc_[i - 1] + std::sqrt(da * da + dout * dout);
    }
}

bool FeatherOutline::hit(float along, float dirAlong, float dirOut, float* distance, float* at) const {
    if (!valid()) return false;
    const float dirLength = std::sqrt(dirAlong * dirAlong + dirOut * dirOut);
    if (!(dirLength > 0.0f)) return false;
    float best = std::numeric_limits<float>::infinity();
    float bestAt = 0.0f;
    const float total = arc_.back();
    for (std::size_t i = 1; i < curve_.size(); ++i) {
        const FeatherPoint& p = curve_[i - 1];
        const FeatherPoint& q = curve_[i];
        const float ex = q[0] - p[0], ey = q[1] - p[1];
        const float denom = cross(dirAlong, dirOut, ex, ey);
        if (std::abs(denom) < 1e-12f * dirLength * (std::abs(ex) + std::abs(ey) + 1e-12f)) continue;  // parallel
        const float ox = p[0] - along, oy = p[1];
        const float t = cross(ox, oy, ex, ey) / denom;
        const float s = cross(ox, oy, dirAlong, dirOut) / denom;
        if (s < 0.0f || s > 1.0f || !(t > 1e-7f) || t >= best) continue;
        best = t;
        const float segment = arc_[i] - arc_[i - 1];
        bestAt = total > 0.0f ? (arc_[i - 1] + s * segment) / total : 0.0f;
    }
    if (!std::isfinite(best)) return false;
    *distance = best;
    *at = bestAt;
    return true;
}

FeatherPoint FeatherOutline::pointAt(float share) const {
    if (!valid()) return {0.0f, 0.0f};
    const float s = std::clamp(share, 0.0f, 1.0f) * arc_.back();
    const auto it = std::upper_bound(arc_.begin(), arc_.end(), s);
    const std::size_t i = std::min(static_cast<std::size_t>(std::max<std::ptrdiff_t>(it - arc_.begin(), 1)), curve_.size() - 1);
    const float span = arc_[i] - arc_[i - 1];
    const float f = span > 0.0f ? std::clamp((s - arc_[i - 1]) / span, 0.0f, 1.0f) : 0.0f;
    return {curve_[i - 1][0] + (curve_[i][0] - curve_[i - 1][0]) * f, curve_[i - 1][1] + (curve_[i][1] - curve_[i - 1][1]) * f};
}

// ---- FeatherFlowField -------------------------------------------------------------------------

FeatherFlowField::FeatherFlowField(const FeatherShape& shape) {
    for (const FeatherFlow& f : shape.flow) {
        if (f.points.size() < 2) continue;
        std::vector<FeatherPoint> drawn = f.points;
        if (drawn.front()[1] > drawn.back()[1]) std::reverse(drawn.begin(), drawn.end());  // drawn tip first
        const std::vector<FeatherPoint> curve = smoothCurve(drawn);
        // Its way at each end: the first and the last pieces long enough to have one.
        auto heading = [&](std::size_t a, std::size_t b) {
            return pm::atan2(curve[b][1] - curve[a][1], curve[b][0] - curve[a][0]);
        };
        std::size_t first = 1;
        while (first + 1 < curve.size() && std::abs(curve[first][0] - curve[0][0]) + std::abs(curve[first][1] - curve[0][1]) < 1e-6f) ++first;
        std::size_t last = curve.size() - 2;
        while (last > 0 && std::abs(curve.back()[0] - curve[last][0]) + std::abs(curve.back()[1] - curve[last][1]) < 1e-6f) --last;
        const float angle = heading(0, first);
        const float end = heading(last, curve.size() - 1);
        (f.side < 0 ? left_ : right_).push_back({curve.front()[0], angle, angle - end});
    }
    for (std::vector<Line>* lines : {&left_, &right_}) {
        std::stable_sort(lines->begin(), lines->end(), [](const Line& a, const Line& b) { return a.along < b.along; });
    }
}

bool FeatherFlowField::at(int side, float along, float* angle, float* curl) const {
    const std::vector<Line>& own = side < 0 ? left_ : right_;
    const std::vector<Line>& lines = !own.empty() ? own : (side < 0 ? right_ : left_);
    if (lines.empty()) return false;
    if (along <= lines.front().along) {
        *angle = lines.front().angle;
        *curl = lines.front().curl;
        return true;
    }
    if (along >= lines.back().along) {
        *angle = lines.back().angle;
        *curl = lines.back().curl;
        return true;
    }
    const auto it = std::upper_bound(lines.begin(), lines.end(), along, [](float a, const Line& l) { return a < l.along; });
    const Line& b = *it;
    const Line& a = *(it - 1);
    const float span = b.along - a.along;
    const float f = span > 0.0f ? (along - a.along) / span : 0.0f;
    *angle = a.angle + (b.angle - a.angle) * f;
    *curl = a.curl + (b.curl - a.curl) * f;
    return true;
}

}  // namespace groomlab
