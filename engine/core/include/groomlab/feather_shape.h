// SPDX-License-Identifier: Apache-2.0
#pragma once

// A feather drawn flat (issue 178: the Feather Designer): its vanes' outlines, the barbs' flow,
// the notches where the vane parts and the down zone, in the feather's own 2D space. A Propagate
// node with a `shape` grows each shaft's barbs to reach the outline: a barb's length is where
// its tip, curled as designed, lands on its vane's edge.
//
// The space: `along` the shaft from its root and `out` from it (toward the vane's own side, so
// never below 0), both in shaft lengths: the shape scales with every shaft it is grown on (a
// shaft twice as long, a feather twice as big). The shaft runs from along 0 to along 1; a vane
// may reach past its tip.
//
// Outlines and flow lines are points a smooth curve runs through (centripetal Catmull-Rom, as
// guides are drawn): the handles an editor drags, kept as they are.

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace groomlab {

// {along, out}: shaft lengths along the shaft from its root, and out from it (0 on it).
using FeatherPoint = std::array<float, 2>;

// A barb drawn on a vane, from the shaft out: the barbs near it leave the shaft at its angle and
// curl as it does (its turn from root to tip).
struct FeatherFlow {
    int side = 1;  // -1 the left vane, +1 the right one
    std::vector<FeatherPoint> points;
    bool operator==(const FeatherFlow& o) const { return side == o.side && points == o.points; }
};

// Where a vane parts, as a V cut into its edge: the barbs whose tips reach the outline near `at`
// turn away from it about their roots (their tips staying on the outline), leaving a gap of
// `width` there that closes over three widths either side, and the barbs on either side fall into
// different splits (clumpId).
// A notch: where a vane steps narrower and stays so out to the tip, as a flight feather's notched
// or emarginated edge does (the wingtip's slotted primaries). Its step runs from at - width / 2
// to at + width / 2 along the outline; past it the barbs are `depth` shorter.
struct FeatherNotch {
    int side = 1;         // -1 the left vane, +1 the right one
    float at = 0.5f;      // the step's middle on that vane's outline, 0 its start .. 1 its end, by arc length
    float width = 0.04f;  // the step's length along the outline, a share of the outline's (0: at once)
    float depth = 0.4f;   // how much shorter the barbs are past it, a share of their length (0: none)
    bool operator==(const FeatherNotch& o) const { return side == o.side && at == o.at && width == o.width && depth == o.depth; }
    // How long the vane's barbs are where they meet the outline at `share`: 1 before the step,
    // 1 - depth past it, a smooth step between.
    float keep(float share) const;
};

struct FeatherShape {
    // Each vane's edge, from where it leaves the shaft (its first point: where the vane's barbs
    // begin along the shaft) to where it ends (its last: past the shaft's tip, or back on it).
    // A side with fewer than 2 points takes the other's (a symmetric feather draws one).
    std::vector<FeatherPoint> left, right;
    std::vector<FeatherFlow> flow;
    std::vector<FeatherNotch> notches;
    // The down zone (afterfeather): the barbs from the vane's start up to here along the shaft
    // are down (0: none).
    float down = 0.0f;

    bool empty() const { return left.size() < 2 && right.size() < 2; }
    // The outline of a side (-1 left, +1 right; 0, barbs around the shaft: the right's): its own,
    // else the other side's.
    const std::vector<FeatherPoint>& outline(int side) const;
    bool operator==(const FeatherShape& o) const {
        return left == o.left && right == o.right && flow == o.flow && notches == o.notches && down == o.down;
    }
};

// The shape as text: {"left": [[along, out], ...], "right": [...], "flow": [{"side": 1,
// "points": [...]}], "notches": [{"side": -1, "at": 0.4, "width": 0.04, "depth": 0.4}], "down": 0.2}, the parts it has only;
// an empty shape is "".
std::string featherShapeToJson(const FeatherShape& shape);
// Blank text: the empty shape. Throws std::runtime_error for text that is not a shape. Out of
// range values are clamped (out and down at least 0, a notch's at 0-1, width 0-0.5 and depth 0-1, a side's sign); points
// that are not finite are dropped.
FeatherShape featherShapeFromJson(const std::string& text);

// A shape `w` of the way (0..1) from `a` to `b`, for a feather between two designs: each vane's
// outline point by point (both resampled evenly along their curves), the notches of each faded
// (a's depth times 1 - w, b's times w), the down line between theirs; mirrored when both are.
// The flow lines are a's: FeatherFlowField(a, b, w) blends the two shapes' lines.
FeatherShape featherShapeBlend(const FeatherShape& a, const FeatherShape& b, float w);

// A flow line as the smooth curve through its points, from the shaft out (drawn tip first: turned
// round), what the barbs near it run along.
std::vector<FeatherPoint> featherFlowCurve(const FeatherFlow& line);

// A vane's outline as the smooth curve through its points, for finding where barbs end.
class FeatherOutline {
public:
    FeatherOutline() = default;
    explicit FeatherOutline(const std::vector<FeatherPoint>& points);
    bool valid() const { return curve_.size() >= 2; }
    // Where the vane's barbs grow along the shaft: from its first point's along to its last's
    // (the outline drawn tip first is turned round).
    float from() const { return valid() ? curve_.front()[0] : 0.0f; }
    float to() const { return valid() ? curve_.back()[0] : 0.0f; }
    // The first place the ray from the shaft at `along` heading (dirAlong, dirOut) crosses the
    // outline: `distance` along the ray (in its direction's lengths) and `at`, the place on the
    // outline (0 its start .. 1 its end, by arc length). False when the ray misses it.
    bool hit(float along, float dirAlong, float dirOut, float* distance, float* at) const;
    // The same from any point `from` (along, out) of the vane.
    bool hit(const FeatherPoint& from, float dirAlong, float dirOut, float* distance, float* at) const;
    // The point `share` of the way along the outline (0 its start .. 1 its end), by arc length.
    FeatherPoint pointAt(float share) const;
    // The smooth curve, densely sampled (its first point the outline's first).
    const std::vector<FeatherPoint>& curve() const { return curve_; }

private:
    std::vector<FeatherPoint> curve_;
    std::vector<float> arc_;  // the arc length to each curve point
};

// The flow lines as the barbs' angle (radians from the shaft toward the vane's side, where a
// barb leaves it) and turn (radians it has turned back toward the shaft's tip at each point along
// its length), along the shaft. A line's turn is its own, drawn: the way it heads at each point of
// its length, carried on straight past its end to the outline, so a barb leaving the shaft where
// a line does, as long as the line (to the outline), runs along it. The lines bend the design's
// own angle and curl (its params', which change along the shaft and curl a barb evenly): a line's
// own where it leaves the shaft; between two lines, the params' moved by what each line moves
// them, blended linearly; past the first and the last, the params' moved as much as the nearest
// line moves them. So one line turns the barbs all along the vane as it turns those near it, and
// they keep changing root to tip as the params have them; with lines all along the shaft, the
// lines alone set them.
class FeatherFlowField {
public:
    // A barb's turn at kTurns points evenly along its length (root to tip; the first 0).
    static constexpr int kTurns = 17;
    using Turn = std::array<float, kTurns>;
    // The params' angle and curl at `along` (radians; a curl turns the barb evenly), what the
    // lines bend.
    using Base = std::function<void(float along, float* angle, float* curl)>;
    explicit FeatherFlowField(const FeatherShape& shape);
    // Shape a's lines `w` of the way to shape b's (featherShapeBlend): the angle and turn each
    // gives (the params' where one has no lines), blended.
    FeatherFlowField(const FeatherShape& a, const FeatherShape& b, float w);
    // On `side` (-1, +1; 0: the right's) at `along`: false when no flow line was drawn (on
    // either side: a side without lines takes the other's).
    bool at(int side, float along, const Base& base, float* angle, Turn* turn) const;
    // The turn `t` of the way along a barb (0 root .. 1 tip), between the points of `turn`.
    static float turnAt(const Turn& turn, float t);

private:
    struct Line {
        float along, angle;
        Turn turn;
    };
    std::vector<Line> left_, right_;  // sorted by along
    std::shared_ptr<const FeatherFlowField> toward_;  // a blend's other shape's lines (w_ of the way)
    float w_ = 0.0f;
    bool own(int side, float along, const Base& base, float* angle, Turn* turn) const;
};

}  // namespace groomlab
