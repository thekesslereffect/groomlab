// SPDX-License-Identifier: Apache-2.0
#pragma once

// Feather designs (issue 178): a groom's feather designs in one node, each shaft growing the
// design whose ID it carries.
//
// The node is a Compound ("Feather Designs") whose inner graph this header writes and reads, so
// everything a compound has (maps, fitting to a scalp, channels, the hosts' graph editors) holds
// for it as it is:
//
//   shafts (Input) -> pick (PickDesign: each shaft's featherDesign) -> keep_<design> (KeepDesign:
//   the shafts of that design's ID) -> <design> (a Compound: Propagate with its shape, the nodes
//   shaping its barbs) -> merge, merge2... (Merge: every design's feathers) -> the output
//
// Each design is named (its Compound's name), numbered (its ID: the featherDesign value of the
// shafts it grows, 1 and up, kept when others are added or taken away) and has a share of the
// shafts (picked at random by shaft ID, or by a 0-1 map). Its barbs carry the ID on (Propagate
// copies the shaft's channels), so nodes after can tell the designs apart.

#include <cstdint>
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

// One design of a Feather Designs compound.
struct FeatherDesignSlot {
    std::string name;     // its Compound's name in the inner graph (letters, digits, _; not a letter first: _ added)
    int id = 1;           // the featherDesign of the shafts it grows: 1 and up, one a design
    double weight = 1.0;  // its share of the shafts (PickDesign's random and map picks; maps: its map's weight)
    std::string params;   // its Compound's params, JSON text: {"definition": {...}, exposed values...}
    // Where it grows (pickBy maps): its map param's value as JSON text, a number or a map
    // ({"texture": ...}, {"guide": ...}); empty: its default (the first design 1 everywhere, the
    // others 0: the designs are layers, the first the base). The node shows it as <name>Map.
    std::string map;
};

// How the shafts are shared out: PickDesign's pickBy ("random": by shaft ID, "map": by its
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
// PickDesign's param for design `id`'s map (pickBy maps): "map<id>"; and the Feather Designs
// node's for the design named `name`: "<name>Map".
inline std::string designMapParam(int id) { return "map" + std::to_string(id); }
inline std::string designMapExposed(const std::string& name) { return name + "Map"; }

// The Feather Designs compound's params as JSON text (its definition, and its exposed pickBy,
// channel, seed, blend and each design's map set). GraphError for no design, a name or ID used twice, a name the inner graph
// takes (shafts, pick, keep_..., merge...), an ID below 1, or a design's params with no definition.
std::string featherDesignsParams(const std::vector<FeatherDesignSlot>& designs, const FeatherDesignsSettings& settings = {});

// Whether a Compound's params (JSON text) are a Feather Designs compound's.
bool isFeatherDesigns(const std::string& compoundParams);

// Painting a design (pickBy maps): the scalp maps a stroke on vertex map `map` lowers as it raises
// it (BrushTool's covers), so the design shows through the ones layered above it. When a Feather
// Designs node of `graphJson` (inside compounds too) reads `map` as a design's map (in the param:
// {"colorSet": map}, or a Map node of it wired into the param), the vertex maps the designs after
// it read the same way, in order; else none.
std::vector<std::string> featherDesignCovers(const std::string& graphJson, const std::string& map);

// The designs a Feather Designs compound's params hold, in order, and its settings. GraphError for
// params that are not one.
std::vector<FeatherDesignSlot> featherDesignsOf(const std::string& compoundParams, FeatherDesignsSettings* settings = nullptr);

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

// The ID for a design added to `designs`: one above the highest (1 for none).
int nextFeatherDesignId(const std::vector<FeatherDesignSlot>& designs);

// `name` made a node name for a design (letters, digits and _; "_" before a digit first; "design"
// for none), and one no other of `designs` has (name2, name3...).
std::string featherDesignName(const std::vector<FeatherDesignSlot>& designs, const std::string& name);

}  // namespace groomlab
