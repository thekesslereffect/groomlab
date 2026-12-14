// SPDX-License-Identifier: Apache-2.0
// ToMesh: what it is handed as a polygon mesh (strand_geometry.h buildStrandMesh): the strands as
// tubes or flat ribbons, the scales as their plates bent onto the skin, feathers as their barbs and
// rachis tubes, a Cards node's cards, an Instance node's meshes; `make` auto picks by what the
// strands carry. `make` tubes: the tubes of the guides plugged into its guides input (a Guides
// node's: plain tubes and root-first ones, closed, buildTubeMesh). The mesh follows the groom's animation
// (the scalp, Simulate, keyed params). The node hands its strands on as they are, so it sits
// anywhere in the chain, like Cards: where it sits decides what the mesh shows (after Simulate,
// before Noise...). Hosts make the mesh, only while something takes it
// (GroomSession::evaluateStrandMeshes; Maya's groom outMesh), from an evaluation at the node's
// density; a frame where only the strands' points moved keeps a tube mesh's topology and UVs.

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "groomlab/graph.h"
#include "groomlab/guide_set.h"
#include "groomlab/operators.h"
#include "internal.h"

namespace groomlab {

namespace {

class ToMeshOp : public Operator {
public:
    std::string typeName() const override { return op::kToMesh; }
    std::string category() const override { return "convert"; }
    // guides: the guides whose tubes `make` tubes makes the mesh of (a Guides node's); read only then.
    std::vector<PortSpec> inputs() const override { return {{"strands", PortType::Strands}, {"guides", PortType::Guides, true}}; }
    static constexpr int kUdimAttributes = 8;  // the most attributes a UDIM layout is ordered by

    std::vector<ParamSpec> paramSpecs() const override {
        std::vector<ParamSpec> out = {
            notAnimatable({"make", std::string("auto"), "What the mesh is made of. auto: the scales when there are some, "
                                                        "else other instances, else cards (a Cards node before it), else "
                                                        "feathers (barbs and rachis), else the strands; strands: tubes or "
                                                        "ribbons round every strand; scales: the scales' plates bent onto "
                                                        "the skin; feathers: the barbs as tubes or ribbons and the rachis "
                                                        "tubes; cards: the Cards nodes' cards, in one atlas; instances: "
                                                        "every instance's mesh where it sits; tubes: the tubes of the "
                                                        "guides plugged into guides (a Guides node: its groups' tubes, "
                                                        "plain or drawn from the root), closed at both ends",
                           "", {"auto", "strands", "scales", "feathers", "cards", "instances", "tubes"}}),
            notAnimatable({"style", std::string("tube"), "tube: a closed tube round each strand (sides around, a fan at the "
                                                         "tip); ribbon: a flat strip lying along the scalp",
                           "", {"tube", "ribbon"}})
                .when("make", {"auto", "strands", "feathers"}),
            notAnimatable({"sides", std::int64_t{4}, "A tube's sides"}).range(3, 64).soft(3, 12).when("style", {"tube"}),
            ParamSpec{"widthScale", 1.0, "Times each point's width (the strand's diameter)"}
                .range(0.0001, 1000)
                .soft(0.1, 10)
                .when("make", {"auto", "strands", "feathers"}),
            notAnimatable({"density", 1.0, "The share of the strands evaluated for the mesh (as the preview density thins "
                                           "them: a subset of a higher density's)",
                           "fraction"})
                .range(0.0001, 1),
            notAnimatable({"maxStrands", std::int64_t{20000}, "At most this many strands make the mesh (by ID, as density "
                                                              "picks them; 0: all). Tube meshes are heavy: 4 sides make "
                                                              "about 4 vertices per strand point"})
                .range(0, 100000000)
                .soft(0, 100000),
            notAnimatable({"strandUVs", false, "A second UV set (strandUVs) laying every strand out in its own cell of a "
                                               "grid, for baking per strand"})
                .when("make", {"auto", "strands", "feathers"}),
        };
        // The UVs' layout (mesh_uv_layout.cpp): set here, made when a host's Mesh in Scene or
        // Export takes them (into uvApplied), so editing them builds nothing.
        const std::vector<ParamSpec> uvs = {
            notAnimatable({"uvMode", std::string("keep"),
                           "How the mesh's UVs are laid out, when Mesh in Scene or Export Mesh takes these settings. "
                           "keep: each piece's UVs as made (every scale's plate the whole tile); tile: every piece (a "
                           "scale, a strand's tube, an instance) an island of its own, all filling the 0-1 tile at one "
                           "texel density, never turned; udim: so across the UDIMs From to To, in the order of the "
                           "attributes picked",
                           "", {"keep", "tile", "udim"}})
                .choicesNamed({"Keep", "Single Tile", "UDIMs"})
                .named("UV Mode")
                .in("UVs"),
            notAnimatable({"udimFrom", std::int64_t{1001}, "The first UDIM the pieces fill"})
                .range(1001, 1999)
                .asNumberField()
                .named("UDIMs From")
                .in("UVs")
                .when("uvMode", {"udim"}),
            notAnimatable({"udimTo", std::int64_t{1010}, "The last UDIM the pieces may fill (they fill as many as they "
                                                         "need, as large as they fit)"})
                .range(1001, 1999)
                .asNumberField()
                .named("to")
                .onRowOf("udimFrom")
                .in("UVs")
                .when("uvMode", {"udim"}),
            notAnimatable({"padding", std::int64_t{16}, "The space between islands and round each tile, in pixels of a "
                                                        "4K map (16: safe for a 4K map's mipmaps; a 2K map gets half as "
                                                        "many)",
                           "pixels"})
                .atLeast(0)
                .in("UVs")
                .when("uvMode", {"tile", "udim"}),
            ParamSpec{"udimAttributes", std::int64_t{2}, "How many attributes order the UDIMs (Add Attribute adds one)"}
                .range(1, kUdimAttributes)
                .data(),
            ParamSpec{"uvApplied", std::string(), "The UV settings Mesh in Scene or Export Mesh last took (JSON)"}.data(),
        };
        out.insert(out.end(), uvs.begin(), uvs.end());
        for (int i = 1; i <= kUdimAttributes; ++i) {
            out.push_back(ParamSpec{"udimBy" + std::to_string(i), std::string(),
                                    "An attribute of the nodes upstream the pieces are ordered by across the UDIMs: the "
                                    "first picked decides, the next where it ties..."}
                              .upstreamAttribute()
                              .named("Attribute " + std::to_string(i))
                              .in("UVs")
                              .whenAbove("udimAttributes", i - 1)
                              .alsoWhen("uvMode", {"udim"}));
            out.push_back(notAnimatable({"udimStrict" + std::to_string(i), true,
                                         "Grouped: the pieces this attribute raises above its lowest value (painted, where "
                                         "the rest are not) never share a UDIM with the others; off: they mix"})
                              .named("Grouped")
                              .onRowOf("udimBy" + std::to_string(i))
                              .in("UVs")
                              .whenAbove("udimAttributes", i - 1)
                              .alsoWhen("uvMode", {"udim"}));
        }
        return out;
    }

    // Its strands as they came: the mesh is the host's, made from them (GroomSession::evaluateStrandMeshes).
    Value evaluate(const EvalContext& ctx, const std::vector<Value>& inputs) const override {
        if (params().getString("make") == "tubes") {
            const GuidesPtr guides = inputs.size() > 1 ? valueAs<GuidesPtr>(inputs[1]) : GuidesPtr{};
            if (!guides) {
                ctx.note("make tubes: plug guides (a Guides node) into its guides input; it makes no mesh");
            } else if (std::none_of(guides->guides().begin(), guides->guides().end(),
                                    [](const Guide& g) { return g.hasTube && g.points.size() >= 2; })) {
                ctx.note("make tubes: its guides have no tubes (a Guides node's guides from the hierarchy have)");
            }
        }
        return requireStrands(inputs, op::kToMesh);
    }
};

}  // namespace

void registerToMeshOperator(OperatorRegistry& registry) {
    registry.registerType(op::kToMesh,
                          {"convert",
                           "What it is handed as a polygon mesh that follows the animation: the strands as tubes or "
                           "ribbons, the scales as their plates, feathers as barbs and rachis, cards, instances, or the "
                           "tubes of the guides plugged in. Show it "
                           "in the viewport, "
                           "put it in the scene (Maya's groom outMesh) or export it (OBJ, FBX, Alembic): for ZBrush, "
                           "baking, printing or a renderer without curves.",
                           "polygon mesh tubes ribbons scales feathers cards instances guide tubes root tubes geometry convert export obj fbx"},
                          [] { return std::make_unique<ToMeshOp>(); });
}

}  // namespace groomlab
