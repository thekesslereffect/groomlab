// SPDX-License-Identifier: Apache-2.0
#pragma once

// Strands as plain geometry for hosts: which strands to keep under a budget, and the strands
// as one polygon mesh (tubes or flat ribbons) with UVs. Used by the Maya utilities that turn a
// groom into curves or a mesh (groomLabConvert).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "groomlab/feathers.h"
#include "groomlab/scales.h"
#include "groomlab/strand_set.h"

namespace groomlab {

class GuideSet;
class ParamSet;
class ScalpMesh;
using StrandsPtr = std::shared_ptr<const StrandSet>;

// At most `maxCount` strands of `strands`, by ID: the strands whose hashed IDs are lowest,
// the ones a lower preview density keeps longest (keepAtDensity), so a smaller budget keeps a
// subset of a larger one's and nothing depends on the strands' order. Indices ascending; every
// strand when there are no more than maxCount.
std::vector<std::size_t> thinStrandsById(const StrandSet& strands, std::size_t maxCount);

// How a To Mesh lays out its mesh's UVs (its uvMode, as last applied: the node's uvApplied, set by
// a host's Mesh in Scene and Export buttons, so editing the settings builds nothing). Keep: each
// piece's UVs as it is made (a scale's plate, a strand's tube). Tile: every piece (a scale, a
// strand's tube, an instance, a card) as an island filling the 0-1 tile; UDIM: across the UDIMs
// `from` to `to`, the pieces in the order of their `keys` (the first attribute, then the next...).
// Neither turns an island: each keeps its way up, sized by its surface's area (every piece the same
// texel density) and packed in rows, as large as fits, `padding` pixels of a `resolution` map apart.
struct MeshUvLayout {
    enum class Mode { Keep, Tile, Udim };
    Mode mode = Mode::Keep;
    int from = 1001, to = 1001;  // the UDIMs (from 1001, ten to a row; Tile: 1001)
    int resolution = 4096;       // the map's size the padding is in, and the report's
    int padding = 16;            // pixels (of a `resolution` map) between islands and round a tile
    // The attributes' names, for the report ("Scales: Bulge"), and each strand's values of them
    // (by its ID, in the same order); a piece of no strand, or of a strand left out, goes last.
    std::vector<std::string> by;
    std::shared_ptr<const std::unordered_map<std::uint64_t, std::vector<float>>> keys;
    // Per attribute (as `by`), whether it is strict: the pieces it raises above its lowest value
    // (painted, where the rest are not) never share a UDIM with the others (each kind its own
    // tiles, a new one where the kind changes). Missing: strict.
    std::vector<char> strict;
    bool strictAt(std::size_t i) const { return i >= strict.size() || strict[i] != 0; }
    // What makes the layout: equal hashes, the same UVs of the same mesh.
    std::uint64_t hash() const;
};
// What a layout made: its islands, the tiles they filled, the texel density (pixels per scene
// unit at `resolution`) and the islands per tile; `text` says so for a host's report.
struct MeshUvReport {
    std::size_t islands = 0;
    int tiles = 0;
    float pixelsPerUnit = 0.0f;
    float perTile = 0.0f;
    std::string text;
};
// A To Mesh's uvApplied (JSON: {"mode", "from", "to", "resolution", "by": ["node.param"...],
// "strict": [true...]}) as a
// layout without its keys (GroomSession::meshUvLayout reads those). Empty or "keep": Keep.
MeshUvLayout meshUvLayoutFromJson(const std::string& applied);

struct StrandMeshOptions {
    // What the mesh is made of (a ToMesh node's `make`): Auto picks by what the strands carry
    // (scales, else other instances, else cards, else feathers with a rachis, else the strands);
    // Strands: tubes or ribbons round every strand; Scales: the scales' plates bent onto the skin
    // (scales.h buildScaleMesh); Feathers: the barbs as tubes or ribbons and the rachis tubes
    // (buildRachisMesh); Cards: the Cards nodes' cards (their quads, laid out in one atlas);
    // Instances: every instance's prototype mesh where it sits (scales and bent ones as Scales);
    // Tubes: the guides' tubes (`tubes`: a ToMesh node's guides input), closed (buildTubeMesh).
    // Auto never picks Tubes: only a ToMesh node set to them makes them.
    enum class Make { Auto, Strands, Scales, Feathers, Cards, Instances, Tubes };
    Make make = Make::Auto;
    enum class Style { Tube, Ribbon };
    Style style = Style::Tube;
    int sides = 4;            // a tube's sides (3 or more)
    float widthScale = 1.0f;  // times each point's width (a diameter)
    float minWidth = 0.0f;    // no ring narrower than this (0: as the widths say)
    bool strandUVs = false;   // also lay every strand out in its own cell of a grid (uv2)
    MeshUvLayout uv;          // the UVs' layout (Keep: as each piece is made)
    // Make::Tubes: the guides whose tubes make the mesh (a ToMesh node's guides input, as the
    // session evaluated it: GroomSession::evaluateStrandMeshes); null: none, an empty mesh.
    std::shared_ptr<const GuideSet> tubes;
};

// The strands as one mesh (RachisMesh's layout, buildRachisMesh's geometry): per strand a ring
// at every point, `sides` vertices round a tube (a fan closing the tip) or two across a ribbon,
// the ring's width the point's width times widthScale. A ribbon lies in the plane of the
// strand and its side vector: the scalp's normal at the root (when the strand is rooted and a
// scalp is given, else any direction across the root), carried along by rotation-minimizing
// frames, so ribbons lie flat along the scalp. UVs: u across (0..1 round a tube, a seam
// column of its own), v root (0) to tip (1) by arc length. `featherIndex` holds each vertex's
// strand (its index in `strands`), `faceFeather` each face's. With strandUVs, u2/v2 (parallel
// to mesh.u/v, the same faceUVs) put strand k in cell k of a ceil(sqrt(n)) square grid.
// Strands with fewer than two points are skipped.
// Each face's part of the mesh (StrandMesh::faceParts): a host's face sets or groups.
enum class MeshPart : int { Strands = 0, Scales = 1, Rachis = 2, Cards = 3, Instances = 4, Tubes = 5 };
struct StrandMesh {
    RachisMesh mesh;
    std::vector<float> u2, v2;
    std::string uv2Name;         // strandUVs for strands/feathers, aoWorld for cards
    std::vector<int> faceParts;  // per face: its MeshPart
    // Per piece (a face's faceFeather): the ID of the strand it is of (a strand's tube, a scale's,
    // an instance's), kNoStrand for one of none (a card, a rachis).
    static constexpr std::uint64_t kNoStrand = ~std::uint64_t{0};
    std::vector<std::uint64_t> pieceStrands;
    MeshUvReport uvReport;  // what options.uv made (Keep: nothing)
};
// The mesh's UVs laid out by `layout` (MeshUvLayout): each piece's corners given UVs of their own,
// moved and sized into its island. Keep: nothing. buildStrandMesh does it with options.uv.
MeshUvReport layoutMeshUvs(StrandMesh& mesh, const MeshUvLayout& layout);
// What `options.make` makes of these strands (Auto resolved; never Auto).
StrandMeshOptions::Make resolveMeshMake(const StrandSet& strands, const StrandMeshOptions& options);

// The guides' tubes (tube.h; plain tubes and root-first ones alike: every guide with hasTube and
// two or more points) as one closed mesh, each tube as the Tube brush draws its surface (display.h
// appendTubeSurface): its shape's outline at rings along its guide, turned, flattened and sized as
// its sections say, rising from its root (a root-first tube's root loop as drawn, else its
// footprint on `scalp` as its hair fills it: layGuideFootprint) and capped at both ends. Round a
// ring: a plain round tube's 16 points, a shaped one's every other outline point and its corners;
// a ring on each guide point and more between, about 24 spans along a tube. Every face along the
// tube a quad, each cap a fan of quads round its middle (one triangle where a ring has an odd
// count), all facing out. UVs: u round the ring (0..1, a seam column of its own), v root (0) to
// tip (1), a cap's middle at u 0.5. featherIndex and faceFeather: the guide's index in `guides`;
// featherCount: the tubes made.
RachisMesh buildTubeMesh(const GuideSet& guides, const ScalpMesh* scalp);

// To Mesh as every host asks for it (Maya's groomLabConvert -strandMesh, the Blender helper's
// strand_mesh, the app's Strands to Mesh): `make` auto, strands, scales, feathers, cards,
// instances or tubes (the caller sets StrandMeshOptions::tubes: a node's guides); `style` tube or ribbon; a tube's `sides` 3 to kMaxMeshSides; `widthScale` above 0;
// `minWidth` 0 or more. Throws std::invalid_argument saying which is wrong.
constexpr int kMaxMeshSides = 64;
constexpr std::size_t kDefaultMeshStrands = 20000;  // a To Mesh's strands at most, by default
StrandMeshOptions strandMeshOptionsFrom(const std::string& make, const std::string& style = "tube", int sides = 4,
                                        double widthScale = 1.0, double minWidth = 0.0, bool strandUVs = false);
// The strands a To Mesh builds its mesh of, every host's: scales, feathers, cards and instances
// whole (their plates and rachis are the strand set's), strands as tubes or ribbons thinned to
// `maxStrands` by ID (thinStrandsById) with their channels. None: every strand of `all` as it is.
std::optional<StrandSet> strandsForMesh(const StrandSet& all, const StrandMeshOptions& options, std::size_t maxStrands);
// The mesh `options.make` asks for. Scales and instances: their prototypes' meshes (the built-in
// ones, else `prototypes`, the host's scene meshes; a scale without one is a quad, an instance
// without one is left out), quads where a prototype's triangles pair into them (the built-in
// plates are quads but for a tip), featherIndex and faceFeather the instance's index. Feathers:
// the barbs' tubes, then the rachis tubes. Cards: the strands' card layers (built when the
// evaluation built cards), laid out in one atlas.
StrandMesh buildStrandMesh(const StrandSet& strands, const ScalpMesh* scalp, const StrandMeshOptions& options,
                           const PrototypeLookup& prototypes = {});

// buildStrandMesh's points alone, for a frame where only the strands' points moved (the same
// strands, the same point counts: the topology and UVs stay): the very values buildStrandMesh
// gives mesh.points, in its order, the strands in parallel. `out` holds
// strandMeshPointCount(strands, options) of them. (For scales and feathers these build the whole
// mesh: their key changes with every new strand set.)
std::size_t strandMeshPointCount(const StrandSet& strands, const StrandMeshOptions& options,
                                 const PrototypeLookup& prototypes = {});
void strandMeshPoints(const StrandSet& strands, const ScalpMesh* scalp, const StrandMeshOptions& options, Vec3f* out,
                      const PrototypeLookup& prototypes = {});
// What makes the mesh's topology and UVs: the style and sides, strandUVs, each strand's ID and point
// count. Equal keys: strandMeshPoints of the new strands fits the old mesh.
std::uint64_t strandMeshTopologyKey(const StrandSet& strands, const StrandMeshOptions& options);

// The attributes a To Mesh's UDIM layout can order its pieces by: every mappable number param of
// the nodes upstream of node `toMesh` in graph JSON `graphJson` (its strands' way), nearest first,
// as {"key": "node.param", "label": "Node: Param label"} (JSON array). Unknown node: [].
std::string meshUvAttributesJson(const std::string& graphJson, const std::string& toMesh);
// What a host's Mesh in Scene or Export Mesh stores in ToMesh node `toMesh`'s uvApplied: its UV
// settings now (uvMode, udimFrom, udimTo, padding, the udimBy shown), as
// meshUvLayoutFromJson reads them. Unknown node: "".
std::string meshUvSettingsJson(const std::string& graphJson, const std::string& toMesh);

// A StrandMesh node's settings (its params, strand_mesh_op.cpp): the mesh options, the preview
// density its strands are evaluated at (0..1) and at most how many of them make the mesh (0: all).
struct StrandMeshSettings {
    StrandMeshOptions options;
    float density = 1.0f;
    std::size_t maxStrands = 0;
};
StrandMeshSettings strandMeshSettings(const ParamSet& params);

// A StrandMesh node's strands as a session evaluated them (GroomSession::evaluateStrandMeshes) and
// the options its mesh is made with.
struct StrandMeshSource {
    std::string node;
    StrandsPtr strands;
    StrandMeshOptions options;
};
// Whether two lists of sources make the same mesh (the same strands, by pointer, and options).
bool sameStrandMeshes(const std::vector<StrandMeshSource>& a, const std::vector<StrandMeshSource>& b);

// The Output node's rootDepth: each strand with a point `depth` under its root, inside the skin,
// so a render shows hair growing out of the scalp instead of sitting on it. The point carries on
// the strand's own line through its root: the way from the strand's point `depth` along it (or its
// last) back to its root, so the hair under the skin mirrors the hair just above it. Where that
// line would not go into the skin (a strand leaving it flat or turning into it), it is tilted just
// enough to: at least about 5 degrees under the skin at its root on `scalp`. Roots, IDs and per-strand values stay; the width and point channels are
// the root's. Strands carrying instances or feathers (placed by where they sit along the strand)
// and strands shorter than two points are handed on as they are; `depth` 0 or less: the same set.
StrandsPtr withRootDepth(const StrandsPtr& strands, const ScalpMesh* scalp, float depth);
// The Output node's rootDepth for a view: its depth where it applies (`viewport`: only with
// rootDepthInViewport), else 0. Read by the session after the graph (GroomSession::evaluate).
float outputRootDepth(const ParamSet& outputParams, bool viewport);

}  // namespace groomlab
