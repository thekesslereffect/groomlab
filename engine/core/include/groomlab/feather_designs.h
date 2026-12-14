// SPDX-License-Identifier: Apache-2.0
#pragma once

// Feather designs (issue 178): feathers grown on shafts, each shaft growing one of the designs
// wired into a Grow Feathers node.
//
//   featherGuides (shafts) ──shafts──▶ growFeathers (GrowFeathers) ──▶ the output
//   contour (Feather Design) ──design1──▶ growFeathers
//   Map "contourMap" ──────────map1────▶ growFeathers   (where design 1 grows, pickBy maps)
//   down (Feather Design) ─────design2──▶ growFeathers
//
// A Feather Design node is a Compound marked a design ({"featherDesign": 1} in its definition):
// the standard feather's parts (Shaft, Vane, Down...) as its exposed params, its drawn shape on its
// vane. It grows nothing itself: it gives its params (a FeatherDesign value) to the Grow Feathers
// node, which picks each shaft's design (by shares, a map, each design's own map or a channel:
// its pickBy), morphs the feathers across the transitions between designs, and grows them: each
// design's inner graph run on its own shafts (featherGrowParams below).
//
// A design's ID is the number of the Grow Feathers input it is wired into (design1: 1): the
// featherDesign value its shafts and their barbs carry, so nodes after can tell the designs apart.

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace groomlab {

// The strand channel holding the design a shaft grows (PickDesign writes it; 0: none).
constexpr const char* kFeatherDesignChannel = "featherDesign";
// A shaft on a transition between two designs (PickDesign's blend): the other design's ID (0:
// none), and how far (0-1) its feather morphs toward that design's: its drawn shape, its plumage
// (its vane's grow params: Propagate's morphDesigns) and its shading (the other design's color
// nodes' channels, mixed in: BlendShading). Each written with a blend and its own amount above 0.
constexpr const char* kFeatherMorphToChannel = "featherMorphTo";
constexpr const char* kFeatherMorphShapeChannel = "featherMorphShape";
constexpr const char* kFeatherMorphPlumageChannel = "featherMorphPlumage";
constexpr const char* kFeatherMorphShadingChannel = "featherMorphShading";

// The mark of a Feather Design node: a key of its Compound's definition.
constexpr const char* kFeatherDesignMark = "featherDesign";

// One design a Grow Feathers node grows.
struct FeatherDesignSlot {
    std::string name;     // its Feather Design node's name
    int id = 1;           // the Grow Feathers input it feeds (design<id>): the featherDesign of its shafts
    double weight = 1.0;  // its share of the shafts (share<id>: pickBy random and map)
    std::string params;   // its Compound's params, JSON text: {"definition": {...}, exposed values...}
    // Where it grows (pickBy maps): the Grow Feathers node's map<id> as JSON text, a number or a map
    // ({"colorSet": ...}, {"texture": ...}); empty: unset (the first design 1 everywhere, the others
    // 0: the designs are layers, the first the base) or a Map node wired into it.
    std::string map;
};

// How the shafts are shared out (a Grow Feathers node's params, as PickDesign's): pickBy ("random": by shaft ID, "map": by its
// select param, "maps": by each design's own map, "channel": the ID a channel of the shafts
// holds), the channel for "channel", the seed for "random" (and a transition's mix), the
// transitions' width for "map", "maps" and "channel".
struct FeatherDesignsSettings {
    std::string pickBy = "random";
    std::string channel = kFeatherDesignChannel;
    std::int64_t seed = 0;
    double blend = 0.0;
    // How much of the way across a transition each part morphs (0: not at all).
    double shapeBlend = 1.0, plumageBlend = 1.0, shadingBlend = 1.0;
};

// PickDesign's `designs` text: "id:weight" a design, in order ("1:3 2:1"); and back (an id alone
// has weight 1; ids below 1 and weights below 0 are GraphErrors).
std::string designWeightsText(const std::vector<std::pair<int, double>>& weights);
std::vector<std::pair<int, double>> parseDesignWeights(const std::string& text);
// A Grow Feathers node's (and PickDesign's) params for design `id`: its input ("design<id>"), its
// map (pickBy maps: "map<id>") and its share (pickBy random and map: "share<id>"); and the most
// inputs it has.
inline std::string designInput(int id) { return "design" + std::to_string(id); }
inline std::string designMapParam(int id) { return "map" + std::to_string(id); }
inline std::string designShareParam(int id) { return "share" + std::to_string(id); }
constexpr int kMaxFeatherDesigns = 32;

// What a Grow Feathers node runs on its shafts once each carries its design (PickDesign's
// featherDesign and morph channels): a Compound's params, JSON text, whose inner graph is
//
//   shafts (Input) -> keep_<design> (KeepDesign: the shafts of its ID) -> <design> (its Compound,
//   its vane given the other designs' to morph toward) -> merge, merge2... (Merge: every design's
//   feathers) -> shade_<design>... (BlendShading: the shading transitions) -> the output
//
// GraphError for no design, a name or ID used twice, an ID below 1 or a design's params with no
// definition.
std::string featherGrowParams(const std::vector<FeatherDesignSlot>& designs);

// Whether a Compound's params (JSON text) are a Feather Design node's (marked kFeatherDesignMark).
bool isFeatherDesign(const std::string& compoundParams);

// Painting a design (pickBy maps): the scalp maps a stroke on vertex map `map` lowers as it raises
// it (BrushTool's covers), so the design shows through the ones layered above it. When a Grow
// Feathers node of `graphJson` (inside compounds too) reads `map` as a design's map (in its map<id>:
// {"colorSet": map}, or a Map node of it wired into it), the vertex maps the designs after it read
// the same way, in order; else none.
std::vector<std::string> featherDesignCovers(const std::string& graphJson, const std::string& map);

// A design's drawn shape (feather_shape.h text, "" none): its vane's `shape`; and its Compound
// params (JSON text) with `shapeJson` set on its vane ("" none; any other Propagate's shape
// cleared). The vane is the Propagate the drawing shapes: the first growing off the design's own
// shafts (its `shafts` input fed by the design's Input), else its first Propagate. A design's other
// Propagates (an afterfeather's fluff, barbules grown on barbs) keep their params. GraphError for
// params that are not JSON, or (setting) a design with no Propagate.
std::string featherShapeOf(const std::string& designParams);
std::string withFeatherShape(const std::string& designParams, const std::string& shapeJson);
// The design's params with its vane's `groupId` set to `groupId`: what the Feather Designer's
// preview tells the vane's barbs by. GraphError as withFeatherShape.
std::string withFeatherVaneGroup(const std::string& designParams, int groupId);

// ---- The parts of a feather (the Feather Designer's controls). Every design is one standard
// Compound: the same nodes, the same exposed params, only their values differ, so any feather is
// made by setting values and a preset is only a design's starting values:
//
//   shafts (Input) -> shaftLength (Length) -> vane (Propagate: the barbs, their splits, the down
//   zone, the shaft) -> ruffle (Noise) -> frizz (Curl) -> unzip (Curl, at the base: unzipMask) ->
//   color (HairColor) -> pattern (FeatherColor: the pattern, the down's color, iridescence) ->
//   width (Width) -> merge
//   shaftLength -> afterShaft (Propagate: the afterfeather's own shaft, one from a point under the
//   vane's base) -> afterfeather (Propagate: its downy barbs, none at count 0) -> fluff (Curl) ->
//   fluffFrizz (Noise) -> barbules (Propagate, none at count 0) -> fluffColor (HairColor) ->
//   fluffWidth (Width) -> merge
//
// Each part's controls are exposed params of the Compound (its own values, else its inner node's).

// One control of a design: an exposed param, under its part (group), with its value.
struct FeatherDesignControl {
    std::string group;        // the part: "Shaft", "Vane", "Down", "Afterfeather", "Color", "Underside", "Pattern", "Iridescence"
    std::string name;         // the exposed param ("count")
    std::string label;        // what the designer shows ("Barbs")
    std::string description;  // its tip
    std::string kind;         // "float", "int", "bool", "choice", "color" or "ramp" (a curve root to tip)
    std::string unit;         // the inner param's unit ("degrees", "fraction", "length"...; "" none)
    std::string value;        // JSON text: a number, true/false, a choice's name, [r, g, b], a ramp's keys
    std::vector<std::string> choices;              // a choice's
    std::optional<double> min, max;                // the most it takes
    std::optional<double> softMin, softMax;        // where a slider runs
};

// A new design's params: the standard Compound with its plain feather's values (a contour feather,
// no down, no afterfeather, one color, no pattern).
std::string standardFeatherDesignParams();
// Whether a design's params are the standard Compound's (its nodes and exposed params).
bool isStandardFeatherDesign(const std::string& designParams);
// The design's controls, part by part in the designer's order. GraphError for a design that is not
// standard (its own graph: its params only through its node). With `shaftLength` (the shafts' the
// designer previews on: featherShaftLength), the fine lengths' sliders (ruffle, frizz, widths...)
// reach a share of it rather than their params' head-sized ranges.
std::vector<FeatherDesignControl> featherDesignControls(const std::string& designParams, double shaftLength = 0.0);
// The design's params with control `name` set to `valueJson` (a number for a float or int, rounded
// for an int; true/false; one of a choice's; [r, g, b] 0-1; within its min and max). GraphError for
// a design that is not standard, no such control or a value it cannot take.
std::string withFeatherDesignValue(const std::string& designParams, const std::string& name, const std::string& valueJson);
// Design `designParams` started again from `fromParams` (a preset's design, standard too): every
// value from it, the design's own drawn shape and groom groups kept. GraphError for one not standard.
std::string featherDesignStartedFrom(const std::string& designParams, const std::string& fromParams);

// The ID for a design added to `designs`: one above the highest (1 for none).
int nextFeatherDesignId(const std::vector<FeatherDesignSlot>& designs);

// `name` made a node name for a design (letters, digits and _; "_" before a digit first; "design"
// for none), and one no other of `designs` has (name2, name3...).
std::string featherDesignName(const std::vector<FeatherDesignSlot>& designs, const std::string& name);

}  // namespace groomlab
