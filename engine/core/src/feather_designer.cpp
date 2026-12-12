// SPDX-License-Identifier: Apache-2.0
#include "groomlab/feather_designer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "groomlab/export_view.h"
#include "groomlab/feather_designs.h"
#include "groomlab/graph.h"
#include "groomlab/graph_io.h"
#include "groomlab/operators.h"
#include "groomlab/scalp_mesh.h"

namespace groomlab {

namespace {

using json = nlohmann::json;

constexpr float kMinFlowStroke = 0.02f;  // shaft lengths: a shorter stroke is a click, not a flow line

float distance(const CanvasPoint& a, const CanvasPoint& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); }

int sideSign(int side) { return side < 0 ? -1 : 1; }

std::vector<FeatherPoint>& pointsOf(FeatherShape& shape, int side) { return side < 0 ? shape.left : shape.right; }

// The side holding the points `side` shows (its own when drawn, else the other).
int owner(const FeatherShape& shape, int side) {
    const std::vector<FeatherPoint>& own = side < 0 ? shape.left : shape.right;
    return own.size() >= 2 ? sideSign(side) : -sideSign(side);
}

// A canvas place as a point of `side`'s outline: (along, out), out never below 0.
FeatherPoint onSide(const CanvasPoint& at, int side) { return {at[0], std::max(0.0f, at[1] * static_cast<float>(sideSign(side)))}; }

CanvasPoint onCanvas(const FeatherPoint& p, int side) { return {p[0], p[1] * static_cast<float>(sideSign(side))}; }

// The canvas sides a drawn side shows on (both when the other mirrors it).
std::vector<int> shownSides(const FeatherShape& shape, int drawn) {
    std::vector<int> out;
    for (const int s : {-1, 1}) {
        if (owner(shape, s) == drawn) out.push_back(s);
    }
    return out;
}

// The arc-length share along a sampled curve nearest `p`, and how far it is.
std::pair<float, float> nearestOnCurve(const std::vector<FeatherPoint>& curve, const CanvasPoint& p, int side) {
    if (curve.size() < 2) return {0.0f, std::numeric_limits<float>::infinity()};
    std::vector<float> arc(curve.size(), 0.0f);
    for (std::size_t i = 1; i < curve.size(); ++i) arc[i] = arc[i - 1] + distance(curve[i - 1], curve[i]);
    float best = std::numeric_limits<float>::infinity(), bestArc = 0.0f;
    for (std::size_t i = 1; i < curve.size(); ++i) {
        const CanvasPoint a = onCanvas(curve[i - 1], side), b = onCanvas(curve[i], side);
        const float dx = b[0] - a[0], dy = b[1] - a[1];
        const float length2 = dx * dx + dy * dy;
        const float t = length2 > 0.0f ? std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length2, 0.0f, 1.0f) : 0.0f;
        const float d = distance(p, {a[0] + dx * t, a[1] + dy * t});
        if (d < best) {
            best = d;
            bestArc = arc[i - 1] + (arc[i] - arc[i - 1]) * t;
        }
    }
    return {arc.back() > 0.0f ? bestArc / arc.back() : 0.0f, best};
}

}  // namespace

// ---- Hits and edits

FeatherHit featherShapeHit(const FeatherShape& shape, const CanvasPoint& at, float reach) {
    FeatherHit hit;
    float best = reach;
    auto take = [&](float d, FeatherHit h) {
        if (d <= best) {
            best = d;
            hit = h;
        }
    };
    // Handles: the outlines' points (on every side they show), the notches, the flow lines' points.
    for (const int drawn : {1, -1}) {
        const std::vector<FeatherPoint>& points = drawn < 0 ? shape.left : shape.right;
        if (points.size() < 2) continue;
        for (const int s : shownSides(shape, drawn)) {
            for (std::size_t i = 0; i < points.size(); ++i) {
                take(distance(at, onCanvas(points[i], s)), {FeatherPart::outlinePoint, drawn, static_cast<int>(i), -1, 0.0f});
            }
        }
    }
    if (hit.part != FeatherPart::none) return hit;
    for (std::size_t n = 0; n < shape.notches.size(); ++n) {
        const FeatherNotch& notch = shape.notches[n];
        const int s = sideSign(notch.side);
        const FeatherPoint p = FeatherOutline(shape.outline(s)).pointAt(notch.at);
        take(distance(at, onCanvas(p, s)), {FeatherPart::notch, s, static_cast<int>(n), -1, notch.at});
    }
    for (std::size_t l = 0; l < shape.flow.size(); ++l) {
        const FeatherFlow& line = shape.flow[l];
        for (std::size_t i = 0; i < line.points.size(); ++i) {
            take(distance(at, onCanvas(line.points[i], line.side)),
                 {FeatherPart::flowPoint, sideSign(line.side), static_cast<int>(l), static_cast<int>(i), 0.0f});
        }
    }
    if (hit.part != FeatherPart::none) return hit;
    // The down line: across the vanes' width at its along.
    if (shape.down > 0.0f) {
        float wide = 0.05f;
        for (const int s : {-1, 1}) {
            for (const FeatherPoint& p : shape.outline(s)) wide = std::max(wide, p[1]);
        }
        if (std::abs(at[1]) <= wide) take(std::abs(at[0] - shape.down), {FeatherPart::down, 0, -1, -1, shape.down});
    }
    if (hit.part != FeatherPart::none) return hit;
    // The outlines' curves.
    for (const int s : {-1, 1}) {
        if (shape.outline(s).size() < 2) continue;
        const auto [share, d] = nearestOnCurve(FeatherOutline(shape.outline(s)).curve(), at, s);
        take(d, {FeatherPart::outlineSpan, s, -1, -1, share});
    }
    // (A span reports the side it shows on: a notch goes there; a handle added goes on the drawn side.)
    return hit;
}

bool featherShapeMirrored(const FeatherShape& shape) { return shape.left.size() < 2 || shape.right.size() < 2; }

void setFeatherShapeMirrored(FeatherShape& shape, bool mirrored) {
    if (mirrored) {
        if (shape.right.size() < 2 && shape.left.size() >= 2) shape.right = shape.left;
        shape.left.clear();
    } else if (shape.left.size() < 2 && shape.right.size() >= 2) {
        shape.left = shape.right;
    } else if (shape.right.size() < 2 && shape.left.size() >= 2) {
        shape.right = shape.left;
    }
}

void moveFeatherOutlinePoint(FeatherShape& shape, int side, int index, const CanvasPoint& to) {
    std::vector<FeatherPoint>& points = pointsOf(shape, side);
    if (index < 0 || index >= static_cast<int>(points.size())) return;
    // A handle dragged on the mirrored side moves as its image: the out is taken whichever side it is on.
    points[static_cast<std::size_t>(index)] = {to[0], std::abs(to[1])};
}

int addFeatherOutlinePoint(FeatherShape& shape, int side, const CanvasPoint& at) {
    std::vector<FeatherPoint>& points = pointsOf(shape, shape.empty() ? sideSign(side) : owner(shape, side));
    const FeatherPoint p{at[0], std::abs(at[1])};
    if (points.size() < 2) {
        points.push_back(p);
        return static_cast<int>(points.size()) - 1;
    }
    std::size_t best = 1;
    float added = std::numeric_limits<float>::infinity();
    for (std::size_t i = 1; i < points.size(); ++i) {
        const float d = distance(points[i - 1], p) + distance(p, points[i]) - distance(points[i - 1], points[i]);
        if (d < added) {
            added = d;
            best = i;
        }
    }
    points.insert(points.begin() + static_cast<std::ptrdiff_t>(best), p);
    return static_cast<int>(best);
}

bool removeFeatherOutlinePoint(FeatherShape& shape, int side, int index) {
    std::vector<FeatherPoint>& points = pointsOf(shape, side);
    if (points.size() <= 3 || index < 0 || index >= static_cast<int>(points.size())) return false;
    points.erase(points.begin() + index);
    return true;
}

int addFeatherFlowLine(FeatherShape& shape, const std::vector<CanvasPoint>& stroke) {
    if (stroke.size() < 2) return -1;
    float length = 0.0f;
    for (std::size_t i = 1; i < stroke.size(); ++i) length += distance(stroke[i - 1], stroke[i]);
    if (length < kMinFlowStroke) return -1;
    const int side = stroke.back()[1] < 0.0f ? -1 : 1;
    // At most 4 points, evenly along the stroke: its start (set on the shaft), its end and two between.
    std::vector<float> arc(stroke.size(), 0.0f);
    for (std::size_t i = 1; i < stroke.size(); ++i) arc[i] = arc[i - 1] + distance(stroke[i - 1], stroke[i]);
    const int count = std::clamp(static_cast<int>(stroke.size()), 2, 4);
    FeatherFlow line;
    line.side = side;
    for (int k = 0; k < count; ++k) {
        const float s = length * static_cast<float>(k) / static_cast<float>(count - 1);
        std::size_t i = 1;
        while (i + 1 < stroke.size() && arc[i] < s) ++i;
        const float span = arc[i] - arc[i - 1];
        const float f = span > 0.0f ? std::clamp((s - arc[i - 1]) / span, 0.0f, 1.0f) : 0.0f;
        const CanvasPoint p{stroke[i - 1][0] + (stroke[i][0] - stroke[i - 1][0]) * f, stroke[i - 1][1] + (stroke[i][1] - stroke[i - 1][1]) * f};
        line.points.push_back(onSide(p, side));
    }
    line.points.front()[1] = 0.0f;  // it leaves the shaft
    shape.flow.push_back(std::move(line));
    return static_cast<int>(shape.flow.size()) - 1;
}

void moveFeatherFlowPoint(FeatherShape& shape, int line, int point, const CanvasPoint& to) {
    if (line < 0 || line >= static_cast<int>(shape.flow.size())) return;
    FeatherFlow& flow = shape.flow[static_cast<std::size_t>(line)];
    if (point < 0 || point >= static_cast<int>(flow.points.size())) return;
    FeatherPoint& p = flow.points[static_cast<std::size_t>(point)];
    p = point == 0 ? FeatherPoint{to[0], 0.0f} : onSide(to, flow.side);
}

void removeFeatherFlowLine(FeatherShape& shape, int line) {
    if (line >= 0 && line < static_cast<int>(shape.flow.size())) shape.flow.erase(shape.flow.begin() + line);
}

int addFeatherNotch(FeatherShape& shape, int side, float share) {
    FeatherNotch notch;
    notch.side = sideSign(side);
    notch.at = std::clamp(share, 0.0f, 1.0f);
    shape.notches.push_back(notch);
    return static_cast<int>(shape.notches.size()) - 1;
}

void moveFeatherNotch(FeatherShape& shape, int notch, float share) {
    if (notch >= 0 && notch < static_cast<int>(shape.notches.size())) shape.notches[static_cast<std::size_t>(notch)].at = std::clamp(share, 0.0f, 1.0f);
}

float featherOutlineShare(const FeatherShape& shape, int side, const CanvasPoint& at) {
    const int s = sideSign(side);
    if (shape.outline(s).size() < 2) return 0.0f;
    return nearestOnCurve(FeatherOutline(shape.outline(s)).curve(), at, s).first;
}

void setFeatherNotchWidth(FeatherShape& shape, int notch, float width) {
    if (notch >= 0 && notch < static_cast<int>(shape.notches.size())) {
        // (A hair's width from 0 is 0: a step at once, as a slider or the wheel steps down to it.)
        shape.notches[static_cast<std::size_t>(notch)].width = std::isfinite(width) && width >= 0.001f ? std::min(width, 0.5f) : 0.0f;
    }
}

void setFeatherNotchDepth(FeatherShape& shape, int notch, float depth) {
    if (notch >= 0 && notch < static_cast<int>(shape.notches.size())) {
        shape.notches[static_cast<std::size_t>(notch)].depth = std::isfinite(depth) && depth >= 0.001f ? std::min(depth, 1.0f) : 0.0f;
    }
}

void removeFeatherNotch(FeatherShape& shape, int notch) {
    if (notch >= 0 && notch < static_cast<int>(shape.notches.size())) shape.notches.erase(shape.notches.begin() + notch);
}

void setFeatherDown(FeatherShape& shape, float along) { shape.down = std::isfinite(along) ? std::clamp(along, 0.0f, 1.0f) : 0.0f; }

FeatherShape starterFeatherShape() {
    FeatherShape shape;
    shape.right = {{0.12f, 0.0f}, {0.35f, 0.27f}, {0.75f, 0.25f}, {1.04f, 0.0f}};
    return shape;
}

// ---- The preview

FeatherPreview featherDesignPreview(const std::string& designParams, const std::optional<std::string>& shapeJson, float shaftLength) {
    FeatherPreview out;
    try {
        // (Its vane's barbs told apart by a groupId none sets: groupId's last.)
        constexpr int kVaneGroup = (1 << 20) - 1;
        nlohmann::json params = nlohmann::json::parse(
            withFeatherVaneGroup(shapeJson ? withFeatherShape(designParams, *shapeJson) : designParams, kVaneGroup));
        // Grown here as a Grow Feathers node grows it: unmarked, a Compound of its parts.
        if (params.contains("definition") && params["definition"].is_object()) params["definition"].erase(kFeatherDesignMark);
        const std::unique_ptr<Operator> design = operatorFromJson(op::kCompound, params.dump());
        const float length = shaftLength > 0.0f && std::isfinite(shaftLength) ? shaftLength : 1.0f;
        // A flat scalp (normal +Y) under one straight shaft along +X: its right vane toward +Z.
        const float half = 2.0f * length;
        const MeshPtr scalp = std::make_shared<const ScalpMesh>(
            std::vector<Vec3f>{{-half, 0.0f, -half}, {half, 0.0f, -half}, {-half, 0.0f, half}, {half, 0.0f, half}},
            std::vector<ScalpMesh::Triangle>{{0, 2, 1}, {2, 3, 1}});
        auto shaft = std::make_shared<StrandSet>();
        std::vector<Vec3f> points;
        constexpr int kShaftPoints = 16;
        for (int i = 0; i <= kShaftPoints; ++i) points.push_back({length * static_cast<float>(i) / kShaftPoints, 0.0f, 0.0f});
        shaft->addStrand(1, points, std::vector<float>(points.size(), 0.01f * length), scalp->closestPoint(points.front()).root);
        ExternalInputs externals;
        externals.set("scalp", scalp, 1);
        EvalContext context;
        context.externals = &externals;
        const StrandsPtr barbs = valueAs<StrandsPtr>(design->evaluate(context, {Value(StrandsPtr(shaft))}));
        if (!barbs || barbs->strandCount() == 0) {
            out.error = "the design grows no barbs";
            return out;
        }
        const std::vector<float>* isShaft = barbs->strandChannel("isShaft");
        const std::vector<float>* isDown = barbs->strandChannel("isDown");
        const std::vector<float>* group = barbs->strandChannel("groupId");
        std::array<const std::vector<float>*, 3> strandColor{}, pointColor{};
        bool colored = false;
        for (int k = 0; k < 3; ++k) {
            strandColor[k] = barbs->strandChannel(kColorChannels[k]);
            pointColor[k] = barbs->pointChannel(kColorChannels[k]);
            colored = colored || strandColor[k] || pointColor[k];
        }
        for (std::size_t s = 0; s < barbs->strandCount(); ++s) {
            std::vector<CanvasPoint> line;
            std::vector<std::array<float, 3>> colors;
            const Vec3f* p = barbs->strandPoints(s);
            const std::size_t begin = barbs->strandBegin(s);
            for (std::size_t i = 0; i < barbs->strandPointCount(s); ++i) {
                line.push_back({p[i].x / length, p[i].z / length});
                if (!colored) continue;
                std::array<float, 3> c{0.5f, 0.5f, 0.5f};
                for (int k = 0; k < 3; ++k) {
                    if (pointColor[k]) c[static_cast<std::size_t>(k)] = (*pointColor[k])[begin + i];
                    else if (strandColor[k]) c[static_cast<std::size_t>(k)] = (*strandColor[k])[s];
                }
                colors.push_back(c);
            }
            out.lines.push_back(std::move(line));
            out.kinds.push_back(isShaft && (*isShaft)[s] > 0.5f  ? FeatherPreview::shaft
                                : isDown && (*isDown)[s] > 0.5f ? FeatherPreview::down
                                                                : FeatherPreview::barb);
            if (colored) out.colors.push_back(std::move(colors));
            out.vane.push_back(!group || (*group)[s] == static_cast<float>(kVaneGroup) ? 1 : 0);
        }
    } catch (const std::exception& e) {
        out = FeatherPreview{};
        out.error = e.what();
    }
    return out;
}

FeatherShape traceFeatherShape(const FeatherPreview& preview, int handles, int flowLines) {
    FeatherShape shape;
    const int between = std::clamp(handles, 1, 8);
    const int lines = std::clamp(flowLines, 0, 8);
    auto ofVane = [&](std::size_t i) { return i >= preview.vane.size() || preview.vane[i] != 0; };
    // The down zone: from where the first down barb leaves the shaft to where the last does.
    float downFrom = std::numeric_limits<float>::infinity(), downTo = 0.0f;
    for (std::size_t i = 0; i < preview.lines.size(); ++i) {
        if (preview.kinds[i] != FeatherPreview::down || preview.lines[i].size() < 2 || !ofVane(i)) continue;
        downFrom = std::min(downFrom, preview.lines[i].front()[0]);
        downTo = std::max(downTo, preview.lines[i].front()[0]);
    }
    std::vector<FeatherFlow> leftFlow, rightFlow;
    for (const int side : {-1, 1}) {
        // The side's vane barbs (by where their tips lie), by where they leave the shaft.
        struct Tip {
            float first;         // where it leaves the shaft
            FeatherPoint second;  // its tip, (along, out)
            std::size_t line;    // its line in the preview
        };
        std::vector<Tip> tips;
        for (std::size_t i = 0; i < preview.lines.size(); ++i) {
            const std::vector<CanvasPoint>& line = preview.lines[i];
            if (line.size() < 2) continue;
            const CanvasPoint& tip = line.back();
            if (preview.kinds[i] != FeatherPreview::barb || !ofVane(i) || (tip[1] < 0.0f) != (side < 0)) continue;
            tips.push_back({line.front()[0], {tip[0], std::abs(tip[1])}, i});
        }
        if (tips.empty()) continue;
        std::sort(tips.begin(), tips.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        // Flow lines along barbs spread over the vane (not its first and last): from the shaft
        // through the barb's points a third and two thirds along, to its tip.
        for (int k = 1; k <= lines && tips.size() >= 3; ++k) {
            const auto at = static_cast<std::size_t>(std::lround(static_cast<double>(k) / (lines + 1) * static_cast<double>(tips.size() - 1)));
            const std::vector<CanvasPoint>& barb = preview.lines[tips[at].line];
            FeatherFlow flow{side, {{barb.front()[0], 0.0f}}};
            for (const std::size_t p : {barb.size() / 3, (2 * barb.size()) / 3, barb.size() - 1}) {
                if (p == 0) continue;
                const FeatherPoint q{barb[p][0], std::abs(barb[p][1])};
                if (std::abs(q[0] - flow.points.back()[0]) + std::abs(q[1] - flow.points.back()[1]) > 1e-4f) flow.points.push_back(q);
            }
            if (flow.points.size() >= 2) (side < 0 ? leftFlow : rightFlow).push_back(std::move(flow));
        }
        std::vector<FeatherPoint>& points = pointsOf(shape, side);
        points.push_back({std::min(tips.front().first, downFrom), 0.0f});  // (from the down zone's start: down grows there)
        for (int k = 1; k <= between; ++k) {
            const auto at = static_cast<std::size_t>(std::lround(static_cast<double>(k) / (between + 1) * static_cast<double>(tips.size() - 1)));
            points.push_back(tips[at].second);
        }
        points.push_back({tips.back().second[0], 0.0f});
    }
    if (shape.left.size() >= 2 && shape.right.size() >= 2 && shape.left.size() == shape.right.size()) {
        bool same = true;
        for (std::size_t i = 0; i < shape.left.size() && same; ++i) {
            same = std::abs(shape.left[i][0] - shape.right[i][0]) < 0.02f && std::abs(shape.left[i][1] - shape.right[i][1]) < 0.02f;
        }
        if (same) shape.left.clear();
    }
    shape.flow = std::move(rightFlow);
    if (shape.left.size() >= 2 || shape.right.size() < 2) shape.flow.insert(shape.flow.end(), leftFlow.begin(), leftFlow.end());
    if (!shape.empty() && downTo > 0.0f) shape.down = std::min(1.0f, downTo);
    return shape;
}

}  // namespace groomlab
