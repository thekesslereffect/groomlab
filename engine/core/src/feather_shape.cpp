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

float FeatherNotch::keep(float share) const {
    const float from = at - 0.5f * width, to = at + 0.5f * width;
    if (share <= from) return 1.0f;
    float t = 1.0f;
    if (share < to && to > from) {
        t = (share - from) / (to - from);
        t = t * t * (3.0f - 2.0f * t);
    }
    return 1.0f - std::clamp(depth, 0.0f, 1.0f) * t;
}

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
        for (const FeatherNotch& n : shape.notches) notches.push_back({{"side", n.side}, {"at", written(n.at)}, {"width", written(n.width)}, {"depth", written(n.depth)}});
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
            if (n.contains("depth")) {
                if (!n["depth"].is_number()) throw std::runtime_error("a notch's depth must be a number");
                const auto depth = static_cast<float>(n["depth"].get<double>());
                notch.depth = std::isfinite(depth) ? std::clamp(depth, 0.0f, 1.0f) : notch.depth;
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
    return hit(FeatherPoint{along, 0.0f}, dirAlong, dirOut, distance, at);
}

bool FeatherOutline::hit(const FeatherPoint& from, float dirAlong, float dirOut, float* distance, float* at) const {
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
        const float ox = p[0] - from[0], oy = p[1] - from[1];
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

constexpr float kHalfTurn = 3.14159265f;

namespace {

// `count` points evenly along a vane's outline curve (by arc length), its first and last kept.
std::vector<FeatherPoint> resampled(const std::vector<FeatherPoint>& points, std::size_t count) {
    const FeatherOutline outline(points);
    if (!outline.valid()) return {};
    std::vector<FeatherPoint> out;
    for (std::size_t i = 0; i < count; ++i) out.push_back(outline.pointAt(static_cast<float>(i) / static_cast<float>(count - 1)));
    out.front()[1] = 0.0f;  // (on the shaft at both ends, as drawn)
    out.back()[1] = 0.0f;
    return out;
}

}  // namespace

FeatherShape featherShapeBlend(const FeatherShape& a, const FeatherShape& b, float w) {
    const float t = std::clamp(w, 0.0f, 1.0f);
    if (b.empty() || t <= 0.0f) return a;
    if (a.empty() || t >= 1.0f) return b;
    constexpr std::size_t kPoints = 17;
    FeatherShape out;
    out.flow = a.flow;
    for (const int side : {-1, 1}) {
        const std::vector<FeatherPoint> pa = resampled(a.outline(side), kPoints), pb = resampled(b.outline(side), kPoints);
        std::vector<FeatherPoint>& to = side < 0 ? out.left : out.right;
        if (pa.empty() || pb.empty()) {
            to = pa.empty() ? pb : pa;
            continue;
        }
        for (std::size_t i = 0; i < kPoints; ++i) to.push_back({pa[i][0] + (pb[i][0] - pa[i][0]) * t, pa[i][1] + (pb[i][1] - pa[i][1]) * t});
    }
    if (a.left.size() < 2 && b.left.size() < 2) out.left.clear();  // both mirrored: so is the blend
    for (FeatherNotch n : a.notches) {
        n.depth *= 1.0f - t;
        if (n.depth > 1e-4f) out.notches.push_back(n);
    }
    for (FeatherNotch n : b.notches) {
        n.depth *= t;
        if (n.depth > 1e-4f) out.notches.push_back(n);
    }
    out.down = a.down + (b.down - a.down) * t;
    return out;
}

std::vector<FeatherPoint> featherFlowCurve(const FeatherFlow& line) {
    if (line.points.size() < 2) return {};
    std::vector<FeatherPoint> drawn = line.points;
    if (drawn.front()[1] > drawn.back()[1]) std::reverse(drawn.begin(), drawn.end());  // drawn tip first
    return smoothCurve(drawn);
}

FeatherFlowField::FeatherFlowField(const FeatherShape& shape) {
    for (const FeatherFlow& f : shape.flow) {
        if (f.points.size() < 2) continue;
        std::vector<FeatherPoint> curve;
        for (const FeatherPoint& p : featherFlowCurve(f)) {  // (no pieces of no length: no way)
            if (curve.empty() || std::abs(p[0] - curve.back()[0]) + std::abs(p[1] - curve.back()[1]) > 1e-6f) curve.push_back(p);
        }
        if (curve.size() < 2) continue;
        // On straight from its end to its vane's outline (when it ends inside it).
        const std::size_t n = curve.size();
        const float endAlong = curve[n - 1][0] - curve[n - 2][0], endOut = curve[n - 1][1] - curve[n - 2][1];
        float distance = 0.0f, at = 0.0f;
        if (FeatherOutline(shape.outline(f.side)).hit(curve.back(), endAlong, endOut, &distance, &at)) {
            curve.push_back({curve.back()[0] + endAlong * distance, curve.back()[1] + endOut * distance});
        }
        // The way each piece heads (unwound: no jumps of a whole turn), and the length to its end.
        std::vector<float> heading(curve.size() - 1), arc(curve.size(), 0.0f);
        for (std::size_t i = 1; i < curve.size(); ++i) {
            float h = pm::atan2(curve[i][1] - curve[i - 1][1], curve[i][0] - curve[i - 1][0]);
            if (i > 1) {
                while (h - heading[i - 2] > kHalfTurn) h -= 2.0f * kHalfTurn;
                while (h - heading[i - 2] < -kHalfTurn) h += 2.0f * kHalfTurn;
            }
            heading[i - 1] = h;
            arc[i] = arc[i - 1] + std::hypot(curve[i][0] - curve[i - 1][0], curve[i][1] - curve[i - 1][1]);
        }
        Line line{curve.front()[0], heading.front(), {}};
        std::size_t piece = 0;
        for (int k = 0; k < kTurns; ++k) {
            const float s = arc.back() * static_cast<float>(k) / static_cast<float>(kTurns - 1);
            while (piece + 1 < heading.size() && arc[piece + 1] < s) ++piece;
            line.turn[static_cast<std::size_t>(k)] = line.angle - heading[piece];
        }
        line.turn[0] = 0.0f;
        (f.side < 0 ? left_ : right_).push_back(line);
    }
    for (std::vector<Line>* lines : {&left_, &right_}) {
        std::stable_sort(lines->begin(), lines->end(), [](const Line& a, const Line& b) { return a.along < b.along; });
    }
}

FeatherFlowField::FeatherFlowField(const FeatherShape& a, const FeatherShape& b, float w) : FeatherFlowField(a) {
    w_ = std::clamp(w, 0.0f, 1.0f);
    if (w_ > 0.0f) toward_ = std::make_shared<const FeatherFlowField>(b);
}

bool FeatherFlowField::at(int side, float along, const Base& base, float* angle, Turn* turn) const {
    const bool mine = own(side, along, base, angle, turn);
    if (!toward_) return mine;
    float other = 0.0f;
    Turn otherTurn{};
    const bool theirs = toward_->own(side, along, base, &other, &otherTurn);
    if (!mine && !theirs) return false;
    auto params = [&](float* a, Turn* t) {  // a shape with no lines: the params'
        float curl = 0.0f;
        base(along, a, &curl);
        for (int k = 0; k < kTurns; ++k) (*t)[static_cast<std::size_t>(k)] = curl * static_cast<float>(k) / static_cast<float>(kTurns - 1);
    };
    if (!mine) params(angle, turn);
    if (!theirs) params(&other, &otherTurn);
    *angle += (other - *angle) * w_;
    for (std::size_t k = 0; k < turn->size(); ++k) (*turn)[k] += (otherTurn[k] - (*turn)[k]) * w_;
    return true;
}

bool FeatherFlowField::own(int side, float along, const Base& base, float* angle, Turn* turn) const {
    const std::vector<Line>& drawn = side < 0 ? left_ : right_;
    const std::vector<Line>& lines = !drawn.empty() ? drawn : (side < 0 ? right_ : left_);
    if (lines.empty()) return false;
    auto t = [](int k) { return static_cast<float>(k) / static_cast<float>(kTurns - 1); };
    // How far a line moves the params' angle and turn where it leaves the shaft, blended by f.
    float byAngle = 0.0f;
    Turn byTurn{};
    auto add = [&](const Line& line, float f) {
        float a = 0.0f, c = 0.0f;
        base(line.along, &a, &c);
        byAngle += (line.angle - a) * f;
        for (int k = 0; k < kTurns; ++k) byTurn[static_cast<std::size_t>(k)] += (line.turn[static_cast<std::size_t>(k)] - c * t(k)) * f;
    };
    if (along <= lines.front().along) {
        add(lines.front(), 1.0f);
    } else if (along >= lines.back().along) {
        add(lines.back(), 1.0f);
    } else {
        const auto it = std::upper_bound(lines.begin(), lines.end(), along, [](float a, const Line& l) { return a < l.along; });
        const float span = it->along - (it - 1)->along;
        const float f = span > 0.0f ? (along - (it - 1)->along) / span : 0.0f;
        add(*(it - 1), 1.0f - f);
        add(*it, f);
    }
    float curl = 0.0f;
    base(along, angle, &curl);
    *angle += byAngle;
    for (int k = 0; k < kTurns; ++k) (*turn)[static_cast<std::size_t>(k)] = curl * t(k) + byTurn[static_cast<std::size_t>(k)];
    return true;
}

float FeatherFlowField::turnAt(const Turn& turn, float t) {
    const float x = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(kTurns - 1);
    const int k = std::min(static_cast<int>(x), kTurns - 2);
    const float f = x - static_cast<float>(k);
    return turn[static_cast<std::size_t>(k)] + (turn[static_cast<std::size_t>(k + 1)] - turn[static_cast<std::size_t>(k)]) * f;
}

}  // namespace groomlab
