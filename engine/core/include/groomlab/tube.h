// SPDX-License-Identifier: Apache-2.0
#pragma once

// Tube guides: the tube round a guide, the volume its child guides are made in (GH-3) and the
// one Interpolate's fillTubes fills with strands (anime and cartoon hair: a lock shaped as a
// whole, its hair staying inside it to the tip).
//
// A tube is a cross-section carried along the guide. Its outline is one SHAPE for the whole tube
// (round, ribbon, teardrop, blade, or a custom shape from the groom's library: CustomTubeShape),
// drawn in a unit domain: section coordinates (u, v) with the outline touching -1 and 1 on both
// axes, centered on the guide. Along the guide the
// section changes by three lists, each evenly spaced root to tip and linear between (one value: the
// same all along; the lists may differ in length):
//   width   the section's half-width in scene units: u = 1 lies this far from the guide (a round
//           tube's radius, as tubes had before sections);
//   aspect  the section's height over its width, whatever the shape: 1 as drawn, toward 0 a flat
//           ribbon (clamped to kMinTubeAspect .. kMaxTubeAspect);
//   twist   radians, the section turned about the guide at that point: absolute at each sample,
//           not accumulated (a list 0, 3.14 turns the section half a turn from root to tip; a
//           brush or a ramp sets each sample on its own).
// The world point of section coordinates (u, v) at t (0 root, 1 tip) on a guide is
//   spine(t) + frame(t) * rotate(twist(t)) * (u * width(t), v * width(t) * aspect(t))
// where frame(t) is the guide's rotation-minimizing frame (frames.h) from its frameUp: x along the
// frame's normal, y along its binormal. So a point inside the outline at the root stays inside the
// outline all the way to the tip, however the tube flattens, twists or tapers. t runs over the
// guide's samples by index (evenly spaced samples: evenly along its length).
//
// Profiles along the tube (GH-59): the shape above is the ROOT's profile; a tube may also give a
// MID profile (at t midAt, 0.5 by default) and a TIP profile (at t 1), and its outline then
// changes smoothly from one to the next. The outlines are matched along their edges, as a shape
// morph is: each is walked evenly round its perimeter from where the +u ray crosses it
// (TubeOutline::perimeter), and a section between two profiles is the point-by-point mix of their
// perimeters, so each profile is exactly its own shape at its key, corners and all. A point given
// in the root's section coordinates (what strands, children and clumps carry) is taken as where
// its ray out from the guide crosses the root's perimeter (s) and how far out it lies (r, 0 at the
// guide to 1 on the outline); a profile places it at r times its own perimeter's point s
// (TubeBlendPoint, tubeBlendAt). When: each profile HOLDS its shape over a share of the tube
// (rootHold from the root, tipHold up to the tip, midHold centered on midAt) and between the held
// stretches the shape changes smoothly (smoothstep); holds that meet change it at once. No mid:
// one change from the root's to the tip's; no tip: the root's again. Neither: one shape all
// along, as before profiles.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "groomlab/frames.h"
#include "groomlab/math.h"

namespace groomlab {

enum class TubeShape : std::uint8_t { Round, Ribbon, Teardrop, Blade };

// "round", "ribbon", "teardrop", "blade" (the JSON and API names).
const char* tubeShapeName(TubeShape shape);
// False (shape untouched) for an unknown name.
bool parseTubeShape(const std::string& name, TubeShape* shape);
const std::vector<std::string>& tubeShapeNames();
// A new library shape's name, every host's: "<base> 1", "<base> 2"... the first no built-in shape
// (tubeShapeNames) nor one of `library` has.
std::string freeTubeShapeName(const std::string& base, const std::vector<std::string>& library);

constexpr float kMinTubeAspect = 0.01f;
constexpr float kMaxTubeAspect = 100.0f;

// A point in section coordinates.
struct SectionPoint {
    float u = 0.0f, v = 0.0f;
};

// A cross-section editor's Mirror, every host's (Maya's, the app's, the Blender add-on's tube shape
// editor): points within kMirrorAxis of the v axis are on it.
constexpr float kMirrorAxis = 0.02f;
// The points made symmetric about the v axis from their right side (u > 0): the right chain in
// order, the points on the axis at its ends set on it, its mirror image closing the outline. Points
// with nothing right of the axis come back mirrored from the left. Fewer than 3 after: as they were.
std::vector<SectionPoint> mirroredSectionPoints(const std::vector<SectionPoint>& points);
// Each point's mirror image among the points (its own index on the axis; -1 when it has none).
std::vector<int> mirrorPartners(const std::vector<SectionPoint>& points);

// A shape's outline and what is measured on it once: a closed polygon, counter-clockwise, in the
// unit domain (its bounding box -1 to 1 on both axes); its corners and edge points (indices into
// the polygon: where its silhouette turns, what a wire view draws lines along the tube through);
// its deepest point (the farthest from the outline) and how deep that lies.
struct TubeOutline {
    std::vector<SectionPoint> points;
    std::vector<std::size_t> corners;
    SectionPoint deepest;
    float depth = 1.0f;
    // The outline's radius from the center each way out: kTubeRadialBins evenly round from angle
    // 0 (+u) counter-clockwise, each the farthest the outline lies along that ray (what profiles
    // blend: tube.h's top).
    std::vector<float> radius;
    float radiusAt(float u, float v) const;  // the ray through (u, v), between bins linearly
    // The outline walked evenly round its perimeter (kTubePerimeterPoints, counter-clockwise) from
    // where the +u ray crosses it: what profiles are matched along (tube.h's top); and for each bin
    // of `radius`, where along it (0 to 1) that bin's ray crosses it.
    std::vector<SectionPoint> perimeter;
    std::vector<float> perimeterAt;
    SectionPoint perimeterPoint(float s) const;   // s 0 to 1 round it (wrapped), between points linearly
    float perimeterParam(float u, float v) const;  // where the ray through (u, v) crosses it
};

// Bins round an outline's radius table, and points round its perimeter.
constexpr std::size_t kTubeRadialBins = 256;
constexpr std::size_t kTubePerimeterPoints = 256;

// A custom tube shape: one entry of a groom's shape library (GuideHierarchy::setTubeShape), which
// guides take by name as they take a built-in shape. Drawn by its control points, in order round
// the outline: with `smooth` a smooth closed curve through them (a centripetal Catmull-Rom spline),
// else straight edges between them. Made by makeCustomTubeShape, which checks and fits it;
// never changed after (a library edit makes a new one), so guides and evaluations share it.
struct CustomTubeShape {
    std::string name;
    std::vector<SectionPoint> points;  // fitted: the outline's box -1 to 1, counter-clockwise
    bool smooth = true;
    // Its origin kept (a cut's cell, a split's half: its guide leaves the middle of its root, the
    // area's centroid, not its box's): the points scaled about (0, 0) so the farthest reaches 1
    // each way, not moved onto the box's middle. Saved ("origin").
    bool origin = false;
    std::uint64_t hash = 0;  // the points, smooth and origin (not the name)
    TubeOutline outline;     // sampled: kTubeOutlinePoints evenly along it, the corners in place
};
using CustomTubeShapePtr = std::shared_ptr<const CustomTubeShape>;
// A groom's custom shapes by name.
using TubeShapeLibrary = std::map<std::string, CustomTubeShapePtr>;

// A library shape whose name starts so belongs to the guides that take it (a root-first tube's
// root outline, "rootTube_<n>"): removed from the library with the last of them
// (GuideHierarchy::removeGuides, removeGroup).
constexpr const char* kOwnedTubeShapePrefix = "rootTube_";
// Whether a library shape's name is an owned one (kOwnedTubeShapePrefix): a root tube's drawn root,
// which only the root tools make and change. Never listed as a library shape (Shape's pickers and
// library menu, GuideHierarchy::libraryTubeShapes), nor renamed, edited or removed as one.
bool isOwnedTubeShape(const std::string& name);
// How much larger than its outline as drawn a root-first tube's shape is laid, about its guide
// (root_tubes.py ROOT_OVERLAP: sealed neighbours' footprints overlap rather than leave a crack).
// fillTubes takes it off again to tell which outline a root in the overlap was drawn in.
constexpr float kRootTubeOverlap = 0.015f;
// A root-first tube (a level-0 guide whose shape is its drawn root outline: kOwnedTubeShapePrefix),
// whose footprint stays fixed on the scalp (TubeSpine::setRootOnScalp).
struct TubeProfile;
bool isRootTube(const TubeProfile& tube, int depth);
// The roll (radians per point of `points`, as TubeProfile::roll) that turns a tube along `points`
// (frames from `frameUp`, no roll) so its sections lie as `other`'s do at the same share of the
// way (its frames from `otherPoints` and `otherUp`, turned by its roll): a slice of `other`
// turned with it all along. Unwrapped (no jump of a turn between points) and smoothed along it
// (no jitter point to point). Empty for fewer than 2.
std::vector<float> rollToMatch(const std::vector<Vec3f>& points, const Vec3f& frameUp, const std::vector<Vec3f>& otherPoints,
                               const Vec3f& otherUp, const TubeProfile& other);

// Points round every outline, built-in or custom.
constexpr std::size_t kTubeOutlinePoints = 96;
// The most control points a custom shape takes.
constexpr std::size_t kMaxTubeShapePoints = 64;

// A custom shape from control points (at least 3, at most kMaxTubeShapePoints, anywhere: the
// outline is fitted into the unit domain, its box -1 to 1 on both axes, and turned counter-
// clockwise). Throws std::invalid_argument, saying what to fix, when the name is not a good one
// (checkTubeShapeName), the points are too few or too many, not numbers or all on a line, the
// outline crosses itself, or it does not enclose its center (the guide runs through the center).
// `origin`: the points' (0, 0) kept as the center, the outline scaled about it so its farthest
// point each way is at 1 (CustomTubeShape::origin), not centered on its box.
CustomTubeShapePtr makeCustomTubeShape(const std::string& name, const std::vector<SectionPoint>& points, bool smooth,
                                       bool origin = false);
// Throws std::invalid_argument unless `name` can name a library shape: 1 to 64 characters, letters,
// digits, spaces, '_', '-' and '.', not starting or ending with a space, not a built-in's name.
void checkTubeShapeName(const std::string& name);
// The closed curve through control points as makeCustomTubeShape samples it, without checking or
// fitting it (what an editor draws while points are dragged). Fewer than 3 points: them.
std::vector<SectionPoint> sampleTubeShapeCurve(const std::vector<SectionPoint>& points, bool smooth);
// Control points that draw a built-in shape closely (an editor's "Edit as custom" starts from
// them), and whether they are meant smooth.
std::vector<SectionPoint> builtinTubeShapePoints(TubeShape shape, bool* smooth);

// One cross-section of a tube, at some t.
struct TubeSection {
    float width = 0.1f;  // scene units
    float aspect = 1.0f;
    float twist = 0.0f;  // radians
};

// One profile: a built-in shape, or a library shape (`custom`, `shape` then not read).
struct TubeShapeRef {
    TubeShape shape = TubeShape::Round;
    CustomTubeShapePtr custom;

    std::string name() const;
    bool roundShape() const { return !custom && shape == TubeShape::Round; }
    // The same shape: the same built-in, or library shapes of the same name.
    bool sameShape(const TubeShapeRef& o) const {
        return custom ? o.custom && o.custom->name == custom->name : !o.custom && shape == o.shape;
    }
    // The same shape drawn the same (a library shape's points too).
    bool operator==(const TubeShapeRef& o) const {
        return custom ? o.custom && custom->name == o.custom->name && custom->hash == o.custom->hash
                      : !o.custom && shape == o.shape;
    }
    bool operator!=(const TubeShapeRef& o) const { return !(*this == o); }
};
const TubeOutline& tubeShapeOutline(const TubeShapeRef& shape);
// A built-in's name or a library shape's: false (`into` untouched) for one neither knows.
bool tubeShapeByName(const std::string& name, const std::map<std::string, CustomTubeShapePtr>* library, TubeShapeRef* into);

// When a tube's profiles change along it (TubeProfile::blendTiming): the root's shape up to t
// rootEnd, changing to the mid's by midStart, the mid's up to midEnd, changing to the tip's by
// tipStart, the tip's after. No mid (midStart < 0): the root's changing to the tip's between
// rootEnd and tipStart. rootEnd above 1: one profile all along (none).
struct TubeBlendTiming {
    float rootEnd = 2.0f, midStart = -1.0f, midEnd = -1.0f, tipStart = 1.0f;
    bool none() const { return rootEnd > 1.0f; }
    bool hasMid() const { return midStart >= 0.0f; }
};
// How much of each profile the section at t is (summing to 1): smoothstep across each change, a
// step where the held stretches meet. (look.slang's tubeBlendWeights is the same.)
struct TubeBlendWeights {
    float root = 1.0f, mid = 0.0f, tip = 0.0f;
};
TubeBlendWeights tubeBlendWeights(const TubeBlendTiming& timing, float t);
// A point of the root's section carried along the profiles (TubeProfile::blendPoint): where it
// lies in the mid's and the tip's outlines (section coordinates), and the tube's timing.
struct TubeBlendPoint {
    SectionPoint mid, tip;
    TubeBlendTiming timing;
    bool none() const { return timing.none(); }
};
// Its section coordinates at t, given its root coordinates (u, v): the weights' mix of (u, v), mid
// and tip. Exactly (u, v) for none(). (look.slang's tubeBlendAt is the same.)
SectionPoint tubeBlendAt(const TubeBlendPoint& point, float u, float v, float t);

// A guide's tube: its shape and the sections along it (see above).
struct TubeProfile {
    TubeShape shape = TubeShape::Round;  // a built-in shape, unless `custom`
    std::vector<float> width{0.1f, 0.1f};
    std::vector<float> aspect{1.0f};
    std::vector<float> twist{0.0f};
    // A library shape (shared with the library and every guide that takes it); `shape` is then
    // not read. A guide hierarchy keeps it pointing at its library's entry of that name.
    CustomTubeShapePtr custom;
    // The mid's and the tip's profiles (tube.h's top); unset: blended (mid) or the root's (tip).
    // A guide hierarchy keeps their library shapes pointing at its entries, as `custom`.
    std::optional<TubeShapeRef> midShape, tipShape;
    // How much of the tube each profile holds its shape over (shares of its length, 0 to 1:
    // tube.h's top), and where the mid's is (0 to 1).
    float rootHold = 0.0f, midHold = 0.0f, tipHold = 0.0f, midAt = 0.5f;

    // The root's profile (`shape` and `custom`), and setting it.
    TubeShapeRef rootShape() const { return {shape, custom}; }
    void setRootShape(const TubeShapeRef& s) { shape = s.custom ? TubeShape::Round : s.shape, custom = s.custom; }
    // More than one profile along it: a mid or tip set to another shape than the root's (or than
    // the mid's, for a tip).
    bool blended() const;
    // When its profiles change (none: one profile).
    TubeBlendTiming blendTiming() const;
    // A point at section coordinates (u, v) of the root's outline carried along the profiles.
    TubeBlendPoint blendPoint(float u, float v) const;
    // The inverse at t: the root's section coordinates of the point that lies at (u, v) there.
    SectionPoint unblend(float u, float v, float t) const;
    // Every library shape among its profiles (root, mid, tip) given to f(CustomTubeShapePtr&).
    template <typename F>
    void forEachCustom(F&& f) {
        if (custom) f(custom);
        if (midShape && midShape->custom) f(midShape->custom);
        if (tipShape && tipShape->custom) f(tipShape->custom);
    }
    // Whether any of its profiles is the library shape `name`.
    bool usesShape(const std::string& name) const;
    // Radians per guide point (evenly spaced root to tip, as the lists): how far the sections turn
    // from the guide's rotation-minimizing frame to lie as the scalp does (a guide hierarchy works
    // it out on the scalp at each evaluate: GuideHierarchy::evaluate), added to the twist by
    // sectionAt, so twist 0 lays the section's width along the scalp all along the guide. Worked
    // out, not authored: not saved, not compared, not in hashTube. Empty: 0.
    std::vector<float> roll;
    // Whether the sections roll on the scalp (above). Off: they follow the guide's rotation-
    // minimizing frames alone, as a section swept from its root out (a root-first tube: its root
    // outline drawn on the scalp, the tube extruded from it with no twist). Saved when off.
    bool rollOnScalp = true;
    // How far its root joins its sections, against its own root's size (TubeSpine::rootJoin): 1 its
    // own; a slice of a drawn root's tube its level 1 root's (GuideHierarchy::evaluate lays it, not
    // saved), so the slices leave the root as the whole tube does, bending no other way.
    float joinScale = 1.0f;

    float widthAt(float t) const;
    float aspectAt(float t) const;  // clamped
    float twistAt(float t) const;  // the twist as authored (no roll)
    float rollAt(float t) const;
    // Width, aspect, and twist plus roll: the section as placed.
    TubeSection sectionAt(float t) const;
    // The shape's name: the built-in's, or the library shape's.
    std::string shapeName() const;
    // The built-in round shape (not a library shape).
    bool roundShape() const { return !custom && shape == TubeShape::Round; }
    // The same shape: the same built-in, or library shapes of the same name.
    bool sameShape(const TubeProfile& o) const {
        return custom ? o.custom && o.custom->name == custom->name : !o.custom && shape == o.shape;
    }
    // Anything but a plain round tube: another shape, an aspect other than 1 or a twist.
    bool shaped() const;
    // Set by hand: shaped, or a round tube whose width is not the default one (a tube someone
    // sized, which Scatter's guideRadius fills as it fills a shaped one). A width within a
    // ten-thousandth of the default counts as the default (a scale round trip's rounding).
    bool edited() const { return editedAt(1.0f); }
    // edited() for widths taken at `scale` (Guide::tubeScale: a guide hierarchy's flatten scales
    // its tubes with the groom): each width divided by it is measured against the default, so a
    // groom scaled to 2 does not make every untouched tube a sized one.
    bool editedAt(float scale) const;
    // Every width times k (a tube scaled with its guide).
    void scaleWidth(float k);
    bool operator==(const TubeProfile& o) const {
        const bool sameCustom = custom ? o.custom && custom->name == o.custom->name && custom->hash == o.custom->hash
                                       : !o.custom && shape == o.shape;
        return sameCustom && width == o.width && aspect == o.aspect && twist == o.twist && midShape == o.midShape &&
               tipShape == o.tipShape && rootHold == o.rootHold && midHold == o.midHold && tipHold == o.tipHold &&
               midAt == o.midAt && rollOnScalp == o.rollOnScalp;
    }
    bool operator!=(const TubeProfile& o) const { return !(*this == o); }
};

// h combined with everything the tube holds (cache keys).
std::uint64_t hashTube(std::uint64_t h, const TubeProfile& tube);

// The shape's outline: a closed polygon, counter-clockwise, in the unit domain (its bounding box
// -1 to 1 on both axes). What hosts draw, and the domain children and strands fill.
const std::vector<SectionPoint>& tubeOutline(TubeShape shape);
// The outline's corners and edge points, as indices into tubeOutline: where its silhouette turns
// (a blade's two points and its sides' crests, a ribbon's four corners, a teardrop's point; none
// for round), what a wire view draws lines along the tube through, so the shape reads.
const std::vector<std::size_t>& tubeOutlineCorners(TubeShape shape);
bool insideTubeShape(TubeShape shape, float u, float v);
// How central (u, v) lies: its distance from the outline over the largest such distance in the
// shape: 1 at the shape's deepest point, 0 on the outline, below 0 outside. A round tube's is
// 1 - sqrt(u^2 + v^2): one minus the normalized radius.
float tubeShapeDepth(TubeShape shape, float u, float v);
// How far (u, v) lies outside the shape's outline, in half-widths: the distance in the section
// plane (u across the width, v times `aspect` across the height) to the outline drawn at that
// aspect, over the half-width. 0 inside or on it. So a band of one such distance round the outline
// is equally thick all round, however flat the tube. Beyond `limit` it may give any value above
// `limit` (the outline is not walked there).
float tubeOutsideDistance(TubeShape shape, float aspect, float u, float v,
                          float limit = std::numeric_limits<float>::max());
// A point inside the shape, uniform over its area, from `seed` (the same seed: the same point).
SectionPoint randomPointInTubeShape(TubeShape shape, std::uint64_t seed);
// The same for a tube's shape, built-in or custom (what fill, children, clumps and the wire use).
const TubeOutline& tubeShapeOutline(const TubeProfile& tube);
const std::vector<SectionPoint>& tubeOutline(const TubeProfile& tube);
const std::vector<std::size_t>& tubeOutlineCorners(const TubeProfile& tube);
bool insideTubeShape(const TubeProfile& tube, float u, float v);
float tubeShapeDepth(const TubeProfile& tube, float u, float v);
float tubeOutsideDistance(const TubeProfile& tube, float aspect, float u, float v,
                          float limit = std::numeric_limits<float>::max());
SectionPoint randomPointInTubeShape(const TubeProfile& tube, std::uint64_t seed);

// Section coordinates to the offset in a frame's cross-section plane (x along the frame's normal,
// y along its binormal; z 0): rotate(twist) * (u * w, v * w * aspect), w = width * scale.
Vec3f sectionOffset(const TubeSection& section, float u, float v, float scale = 1.0f);
// The inverse: an offset (x, y) in the cross-section plane to section coordinates (a width or
// height below 1e-6 is taken as 1e-6).
SectionPoint sectionCoords(const TubeSection& section, float x, float y, float scale = 1.0f);

// A tube laid along a curve, ready to place points: each sample's center and the world axes u and
// v map to there, worked out once (Interpolate's fillTubes, the display).
class TubeSpine {
public:
    TubeSpine() = default;
    // `points` (2 or more) evenly spaced along the guide; frames from frameUp; widths times scale.
    TubeSpine(const Vec3f* points, std::size_t count, const Vec3f& frameUp, const TubeProfile& tube, float scale = 1.0f);

    std::size_t samples() const { return centers_.size(); }
    bool empty() const { return centers_.empty(); }
    const TubeProfile& tube() const { return tube_; }
    // The world point of section coordinates (u, v) at t (0 root, 1 tip; linear between samples):
    // (u, v) in the root's outline, carried along the profiles (tube.h's top).
    Vec3f at(float t, float u, float v) const;
    Vec3f at(float t, float u, float v, const TubeBlendPoint& blend) const;
    // The same at sample i.
    Vec3f atSample(std::size_t i, float u, float v) const {
        return blended_ ? atSample(i, u, v, tube_.blendPoint(u, v)) : centers_[i] + axisU_[i] * u + axisV_[i] * v;
    }
    Vec3f atSample(std::size_t i, float u, float v, const TubeBlendPoint& blend) const;
    // Whether the tube's profiles change along it (TubeProfile::blended).
    bool blended() const { return blended_; }
    // Sample i's center and section axes (atSample's: center + axisU u + axisV v).
    const Vec3f& center(std::size_t i) const { return centers_[i]; }
    const Vec3f& axisU(std::size_t i) const { return axisU_[i]; }
    const Vec3f& axisV(std::size_t i) const { return axisV_[i]; }
    // Lays the tube's root footprint on the surface the guide grows from, its normal there
    // `normal`: the root section turned from the guide's root direction onto the normal (the
    // smallest turn), so it lies flat in the surface's tangent plane however steeply or shallowly
    // the guide leaves it, with the section's area. Across the guide stays across; the section's
    // side away from the surface (a guide lying down) comes to lie behind the root and its side
    // toward the surface ahead of it, as hair rooted behind a lock lies over the hair rooted
    // ahead. Without it (or with a zero normal, or one against the guide's direction) the
    // footprint is the root section itself, in the plane across the guide's root.
    void setRootSurface(const Vec3f& normal);
    // A root-first tube's footprint (isRootTube): its root outline as drawn, fixed on the scalp of
    // normal `normal` along `across` (ScalpMesh::acrossAt), turned by the tube's authored twist
    // (no roll): however the guide is combed, its root area stays where it was drawn. The tube
    // still leaves the root along the guide, joined from this footprint over rootJoin. Without a
    // direction across (zero, or along the normal), laid as setRootSurface lays it.
    void setRootOnScalp(const Vec3f& normal, const Vec3f& across);
    // The root footprint `other` lays (its axes and normal: a spine of the same root), so a tube
    // along a guide's resampled, smoothed shape lies on the scalp as the guide's own points lay it
    // (Scatter's footprints, and the root outline a root tube was fitted to: the first span's
    // way decides how the footprint turns, and a smoothed one turns it a little otherwise).
    void setFootprint(const TubeSpine& other) {
        if (empty() || other.empty()) return;
        footU_ = other.footU_;
        footV_ = other.footV_;
        footNormal_ = other.footNormal_;
    }
    // Where world point p lies on the root footprint: its section coordinates there (p taken into
    // the footprint's plane along its normal), and (with `along`) how far off that plane it lies
    // (signed, scene units).
    SectionPoint rootCoords(const Vec3f& p, float* along = nullptr) const;
    // The world point of section coordinates (u, v) on the root footprint.
    Vec3f footprintAt(float u, float v) const { return footOrigin() + footU_ * u + footV_ * v; }
    // The footprint centered on `center` instead of the guide's root point (a slice of a drawn
    // root's tube: its place in its level 1 root's footprint, GuideHierarchy's rootFoot).
    void setFootprintCenter(const Vec3f& center) {
        footCenter_ = center;
        footCentered_ = true;
    }
    // The root section's half-width and half-height in scene units.
    float rootWidth() const { return rootWidth_; }
    float rootHeight() const { return rootHeight_; }
    // The share of the guide (in t) over which a strand rooted on the footprint joins the tube's
    // sections: a few of the root section's larger half-extents along the guide, at most all of it.
    float rootJoin() const { return rootJoin_; }
    // The root footprint's normal (its outward side: setRootOnScalp's, setRootSurface's).
    const Vec3f& footprintNormal() const { return footNormal_; }

private:
    TubeProfile tube_;
    bool blended_ = false;
    std::vector<Vec3f> centers_, axisU_, axisV_;
    Vec3f footU_, footV_, footNormal_;
    Vec3f footCenter_;
    bool footCentered_ = false;
    Vec3f footOrigin() const { return footCentered_ ? footCenter_ : centers_.front(); }
    float rootWidth_ = 0.0f, rootHeight_ = 0.0f, rootJoin_ = 1.0f;
};

// The tube as JSON ({"shape", "width", "aspect", "twist"}, and "midShape" and "tipShape" where
// set; widths times scale; a library shape: its name), and a tube from such JSON over `base`: what
// a key gives replaces it (a "shape", "midShape" or "tipShape": a built-in's name or one of
// `library`'s; "midShape" or "tipShape" null or "": unset; "rootHold", "midHold", "tipHold", "midAt":
// 0 to 1, written where not 0, 0, 0, 0.5) (a number: that value all along; a list:
// evenly spaced root to tip), what it leaves out stays; "scaleWidth" multiplies every width (after
// "width": a tube scaled as a whole, its taper kept); "fitWidth" scales it so its widest section
// is that (times scale; the Tube tool's Fill, every tube its own factor); "samples" (2 or more) resamples all three
// lists to that many; "smooth" ("width", "aspect", "twist" or "all") smooths those lists
// (smoothedTube, at `points` samples or the lists' own count where that is more) "passes" times
// (default 3). Widths are divided by scale (a host's shown size to the stored).
// Throws std::invalid_argument on a bad shape, a negative width or an empty list.
//
// tubeSmoothEdit: the Tube card's Smooth (every host's) as that edit's JSON text: `channel` the
// Shape brush's name ("width", "flatness", "twist", "all"; "aspect", flatness' list, too) smoothed
// `passes` times (kept to 1 to 100). std::invalid_argument for another channel.
std::string tubeToJson(const TubeProfile& tube, float scale = 1.0f);
TubeProfile editedTube(const TubeProfile& base, const std::string& editJson, float scale = 1.0f, std::size_t points = 0,
                       const TubeShapeLibrary* library = nullptr);
std::string tubeSmoothEdit(const std::string& channel, int passes = 3);
// tubeFillEdit: the Tube tool's Fill (issue #135, every host's) as that edit's JSON text: one
// channel set root to tip: "width" (fitWidth `value`, in the edit's scale: each tube scaled so its
// widest section is that, its taper kept), "flatness" (0 as drawn .. 0.99: the aspect it sets) or
// "twist" (radians). std::invalid_argument for another channel or a negative width.
std::string tubeFillEdit(const std::string& channel, float value);

// The Tube card's Width, Flatness and Twist (every host's) for a tube's lists: its widest width
// (0.1 for none: what Width scales from), 1 - its mean aspect (0 to 0.99) and its mean twist
// (radians, -pi to pi). tubeAspectOfFlatness: the aspect Flatness sets (1 - it, at least 0.01).
struct TubeCardValues {
    float width = 0.1f, flatness = 0.0f, twist = 0.0f;
};
TubeCardValues tubeCardValues(const std::vector<float>& width, const std::vector<float>& aspect, const std::vector<float>& twist);
float tubeAspectOfFlatness(float flatness);

// The lists a tube holds, as a mask (smoothedTube).
enum TubeLists : unsigned { kTubeWidthList = 1u, kTubeAspectList = 2u, kTubeTwistList = 4u, kTubeAllLists = 7u };

// The tube with the lists in `lists` smoothed along the guide: each resampled to `samples` values
// (2 or more: one per guide point), then `passes` times each inner value moved toward its two
// neighbours' mean by `amount` (0 to 1; times weights[i] where `weights` gives one per sample: a
// brush's falloff), the root's and the tip's kept. Lists not smoothed stay as they were.
TubeProfile smoothedTube(const TubeProfile& tube, unsigned lists, std::size_t samples, int passes, float amount = 0.5f,
                         const std::vector<float>* weights = nullptr);

// A tube blended from others (a new guide's from its neighbours'): the first's shape (built-in or custom), and each
// list the weighted mean of theirs at `samples` evenly spaced points (2 or more), stored as one
// value where all are equal and as root and tip where they lie on a line. Empty `tubes`: the
// default tube.
TubeProfile blendedTube(const std::vector<const TubeProfile*>& tubes, const std::vector<float>& weights, std::size_t samples);

}  // namespace groomlab
