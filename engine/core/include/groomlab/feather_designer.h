// SPDX-License-Identifier: Apache-2.0
#pragma once

// The Feather Designer's canvas (issue 178), every host's: what a press on the drawn feather
// hits, the edits a drag, a click or a stroke makes to the shape, and the feather a design grows
// there, so the app, Maya and Blender draw the same canvas and edit it alike. The hosts draw and
// turn their pixels into the canvas' space; this header holds the rest.
//
// The canvas' space is the shape's (feather_shape.h): `along` the shaft from its root, in shaft
// lengths, and `x` across it, signed: the right vane at x > 0, the left one at x < 0 (a point of
// side s's outline (along, out) is at x = s * out). A side drawn with fewer than 2 points shows
// the other's mirrored (FeatherShape::outline): its handles edit the drawn side's points.

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "groomlab/feather_shape.h"

namespace groomlab {

// A place on the canvas: {along, x}.
using CanvasPoint = std::array<float, 2>;

// What a press hits.
enum class FeatherPart {
    none,
    outlinePoint,  // side, index: a handle of that side's outline (side: the side holding the points)
    outlineSpan,   // side, share: the outline between handles (share: 0 its start .. 1 its end)
    flowPoint,     // index (the flow line), point (its point)
    notch,         // index (the notch)
    down,          // the down zone's line
};

struct FeatherHit {
    FeatherPart part = FeatherPart::none;
    int side = 0;
    int index = -1;
    int point = -1;
    float share = 0.0f;
};

// What is within `reach` (canvas units) of `at`: a handle first (outline points, then notches,
// then flow points), then the down line, then an outline's curve. Nothing: part none.
FeatherHit featherShapeHit(const FeatherShape& shape, const CanvasPoint& at, float reach);

// Whether the shape draws one side only, the other mirroring it.
bool featherShapeMirrored(const FeatherShape& shape);
// Mirror on: the right vane (the left's when only it is drawn) shapes both, the left's points
// dropped; off: the left vane drawn as its own, a copy of the right's to start from. Flow lines and
// notches stay on their sides.
void setFeatherShapeMirrored(FeatherShape& shape, bool mirrored);

// The edits. `side` is the side holding the points (featherShapeHit's: a handle's); `to` and `at`
// are canvas places, their x turned to that side's out (never below 0).
void moveFeatherOutlinePoint(FeatherShape& shape, int side, int index, const CanvasPoint& to);
// A handle added where it lengthens the outline least (between the two handles it falls between),
// on the outline shown on `side` (an outlineSpan hit's side: the drawn side's points when it
// mirrors); returns its index.
int addFeatherOutlinePoint(FeatherShape& shape, int side, const CanvasPoint& at);
// False when the outline would keep fewer than 3 handles.
bool removeFeatherOutlinePoint(FeatherShape& shape, int side, int index);
// A flow line from a stroke drawn out from the shaft (canvas places, in drawing order; its side
// that of its end): its first point set on the shaft, the stroke thinned to at most 4 points.
// Returns its index, or -1 for a stroke too short to be one (under 0.02 shaft lengths).
int addFeatherFlowLine(FeatherShape& shape, const std::vector<CanvasPoint>& stroke);
// A flow line's point moved (its first stays on the shaft: only its along moves).
void moveFeatherFlowPoint(FeatherShape& shape, int line, int point, const CanvasPoint& to);
void removeFeatherFlowLine(FeatherShape& shape, int line);
// A notch on `side`'s outline at `share` of its length (0-1), its width the default; returns its index.
int addFeatherNotch(FeatherShape& shape, int side, float share);
void moveFeatherNotch(FeatherShape& shape, int notch, float share);
// The share (0-1, by length) along `side`'s outline nearest canvas place `at`: where a notch
// dragged there goes.
float featherOutlineShare(const FeatherShape& shape, int side, const CanvasPoint& at);
// A notch's step length along the outline (0: it steps at once) and its depth (0: none).
void setFeatherNotchWidth(FeatherShape& shape, int notch, float width);
void setFeatherNotchDepth(FeatherShape& shape, int notch, float depth);
void removeFeatherNotch(FeatherShape& shape, int notch);
// The down zone up to `along` (0 none, at most 1).
void setFeatherDown(FeatherShape& shape, float along);

// The shape a new drawing starts from: a contour feather's leaf, one side drawn (mirrored).
FeatherShape starterFeatherShape();

// ---- The feather a design grows on the canvas

// A design's barbs grown on one straight shaft and laid on the canvas (seen from above: the
// barbs' lift dropped).
struct FeatherPreview {
    enum Kind : unsigned char { barb = 0, down = 1, shaft = 2 };
    std::vector<std::vector<CanvasPoint>> lines;  // each barb (and the shaft) from its root
    std::vector<Kind> kinds;
    // Each line's points' colors (linear RGB; empty: the design colors none).
    std::vector<std::vector<std::array<float, 3>>> colors;
    // Each line: whether the design's vane grew it (feather_designs.h withFeatherShape: what its
    // drawing shapes), not another of its Propagates (an afterfeather's fluff, barbules).
    std::vector<unsigned char> vane;
    std::string error;  // why the design grew nothing ("" it did)
};

// The barbs design `designParams` (a design's Compound params, JSON text: featherDesignsOf's
// slot params) grows on a straight shaft `shaftLength` long (scene units: a design drawn as a
// shape looks the same at any length; one shaped by params grows the lengths it gives), with
// `shapeJson` in place of its own shape when set ("" none: its params shape it).
FeatherPreview featherDesignPreview(const std::string& designParams, const std::optional<std::string>& shapeJson = std::nullopt,
                                    float shaftLength = 1.0f);

// A shape drawn from a preview's vane's barbs (FeatherPreview::vane): each vane's outline through its barbs' tips (`handles`
// points between where its first barb leaves the shaft and its tip), `flowLines` flow lines along
// barbs spread over each vane (how they turn root to tip, to bend from there), one side when the
// two match (mirrored), the down zone where the down barbs end. Empty for a preview with no vane
// barbs.
FeatherShape traceFeatherShape(const FeatherPreview& preview, int handles = 4, int flowLines = 3);

}  // namespace groomlab
