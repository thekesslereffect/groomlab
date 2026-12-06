// SPDX-License-Identifier: Apache-2.0
#pragma once

// Groom to cards (game hair): strands grouped into clumps, each clump into
// `cardsPerClump` x `layers` groups of strands lying together (k-means over
// where they run in the clump's cross-section, in depth bands), each group a
// ribbon card following its own strands' mean curve, turned the way they lie
// (their principal direction across, per station), as wide and as long as
// they reach, with a place in a UV atlas. Built from the evaluated strands,
// so cards follow every grooming change live.
//
// Texture space: cards share a few texture variations (`variations`): cards
// alike in length, width, the way their strands lie and their color use one
// texture, baked from the most typical of them (shareByCoverage: of the fuller half),
// each of the others mirrored where its strands match the mirrored texture
// better. Variations are packed by their size in the world,
// so texel density is even over the atlas. `variations` 0 gives every card
// its own texture.
//
// bakeCardTextures renders the strands into the atlas in Unreal's hair card
// layout: depth, coverage, tangent, attribute (root UV, seed, coordU) and
// color, plus ambient occlusion and the strands' normal.
//
// Feathers (a Propagate node's barbs: the featherId, shaftU, side and isShaft channels) are
// carded the way games do them: one alpha-tested strip per feather along its shaft, bending
// with it, lying in the vane plane and as wide as both vanes reach (the texture shows the
// barbs and the rachis), sharing a few baked feathers (`variations`) mirrored left to right as
// their vanes need; with `featherSpine` a vertex column runs down the shaft and each half folds
// to its vane's shape. Down feathers (barbs all around the shaft) get crossed cards.

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "groomlab/math.h"
#include "groomlab/ramp.h"

namespace groomlab {

class ScalpMesh;
class StrandSet;

// A 3x3 color matrix, row-major: out[i] = sum_j m[i * 3 + j] in[j].
using ColorMatrix = std::array<float, 9>;
constexpr ColorMatrix kIdentityColorMatrix = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};

struct CardSettings {
    // Strands are grouped by this per-strand channel (Clump writes "clumpId");
    // without it, spread-out strands are picked as centers and every strand
    // joins the nearest: as many as maxCards allows (over the cards each takes,
    // cardsPerClump x layers; 0: 60).
    std::string channel = "clumpId";
    // Cards from guides (the Cards node's cardsFrom guides; empty: cards from the strands): each
    // strand joins the guide whose root is nearest its own, and each guide holding `minStrands`
    // or more is one card (or a cross, as crossStyle says) along the guide itself, its smooth
    // curve rooted where the guide grows, as wide as its strands and baked from them. Clumps,
    // sub-cards, layers and flyaway cards don't apply (feathers and braids are carded as ever).
    std::vector<std::vector<Vec3f>> guideSpines;
    // At most this many cards (the one budget; sub-cards, crossed and flyaway cards count) (0: no
    // limit): neighbouring clumps merge to keep within it.
    int maxCards = 0;
    // Cards per clump: each clump's strands split into this many groups of strands lying
    // together (k-means over their offsets from the clump's mean curve, at several heights),
    // each group its own card along its own mean curve. 1: one card per clump (the old
    // single-card look); a hero groom wants 4 to 8. Within `maxCards`, clumps with the fewest
    // strands per card give up sub-cards first.
    int cardsPerClump = 1;
    // Depth layers per clump (1 to 3): the clump's strands are banded by their depth (along the
    // clump's normal, out of the scalp) before they are split into sub-cards, so a clump gets
    // inner and outer shells of cards, each showing only its own strands, alternately turned
    // (`ruffle`), for depth. Cards per clump in all: cardsPerClump x layers.
    int layers = 1;
    // Fit: card width per station covers every member strand across it (plus `margin` of the
    // width kept clear each side, so the bake never touches the cell's edges) and the length
    // covers the longest member. `fitTwist` (0..1) rotates the whole card, including its freely
    // turning root row, toward the strands' principal direction across (a PCA of their offsets);
    // 0 keeps the rotation-minimizing frame facing out of the scalp (the old look).
    float margin = 0.1f;
    float fitTwist = 1.0f;
    // How much a hair card uses one best-fit plane along its centerline: 1 removes the
    // station-to-station twist that makes non-planar quads show a wavy diagonal, 0 follows the
    // rotation-minimizing frame. The overall plane still follows fitTwist's card-wide rotation.
    float flatten = 1.0f;
    // Ruffle (0..1): alternate cards of a clump push in and out along their normal (a share of
    // their width) and turn a little the other way, so layered cards never lie in one plane
    // (no z-fighting, more volume).
    float ruffle = 0.3f;
    // Strands no card holds (clumps and groups under `minStrands`, strands without a clump):
    // the farthest from any card get thin flyaway cards of their own, up to this many (within
    // `maxCards`); the rest join the nearest card within reach (widening it) or are dropped.
    int flyawayCards = 0;
    int segments = 8;          // quads along each card
    float widthScale = 1.0f;   // times the strands' spread
    Ramp widthProfile = Ramp::constant(1.0f);  // width along the card, root to tip (taper)
    float twist = 0.0f;        // degrees the card turns around its length, root to tip (on top of the fit)
    float curvature = 0.0f;    // 0 flat, 1 a half-tube bowed out of the scalp (less flat-looking cards)
    int widthSegments = 2;     // quads across; one center edge loop by default
    float minWidth = 0.002f;   // scene units
    int minStrands = 3;        // smaller groups make no card (their strands are flyaways)
    // Cards per group of strands: a single ribbon, or `crossCount` crossed around
    // its axis (2 an X, 3 a star...). Auto crosses round tufts standing off the
    // scalp (spikes, fur tufts), which a single ribbon shows as a flat blade, and
    // keeps one ribbon for hair lying along the head.
    enum class CrossStyle { Auto, Single, Cross };
    CrossStyle crossStyle = CrossStyle::Auto;
    int crossCount = 2;
    // Braids: strands a Braid node wove (its per-strand "braidId" channel, -1 for the
    // rest) leave the clumps and make one card set per braid, whatever crossStyle says:
    // a cross of crossCount (at least 2) cards along the braid's axis, or, for a braid
    // lying on the scalp (a cornrow, "braidFlat" 1), one ribbon along it facing out of
    // the skin. No sub-cards, layers or ruffle; they take their cards from `maxCards`
    // first. Off: braided strands are carded by their clumps like any other.
    bool braids = true;
    // What a braid becomes. Sections (the default): a tube along each of its sections (the
    // Braid node's braidSection channel), winding over and under the others as the section does,
    // so the weave is in the mesh; each texture is its section's hair unrolled. Tube: one tube
    // around the whole braid, its texture the braid unrolled (a cornrow, braidFlat, gets the
    // upper part of one, open toward the scalp). Cross: crossed cards along it (the cards above).
    // Tubes are `braidSides` quads around, elliptical (as flat as their strands lie) and as thick
    // as most of their strands at each station; their texture's across is the way around, the
    // outermost strands on top. A section's tube has as many edge loops as its turns need. With
    // tubes, the hair's way into a braid (fed hair along the scalp, a box braid's gather) gets feed
    // cards of its own: flat on the scalp from the roots into the braid, grouped by where the hair
    // comes from and where it joins.
    enum class BraidCards { Sections, Tube, Cross };
    BraidCards braidCards = BraidCards::Sections;
    int braidSides = 6;
    // Segments by length: each card gets segments in proportion to its length
    // (`segments` for the longest, at least `minSegments`); the UVs don't change.
    bool segmentsByLength = true;
    int minSegments = 2;
    // Vertex normals: true bends them to the hair volume (out from the scalp
    // under each station), so cards shade like the strands around them instead
    // of like flat planes; false keeps each card's own (geometric) normals.
    bool volumeNormals = true;
    int variations = 0;        // textures the cards share (0: each its own)
    bool mirror = true;        // cards sharing a texture show it mirrored where that matches them better
    // Sharing by coverage (the Cards node from its version 42): the cards' description for grouping
    // takes in a coarse map of where their strands lie on their texture (kCardCoverageAcross x
    // kCardCoverageAlong cells, each strand a line one cell wide), and each group's texture is baked
    // from the most typical of its fuller half (the cards covering at least the group's median of
    // those cells), so a card shown with another's texture rarely looks thinner than its own
    // strands. Not the fullest outright: that is the card whose strands stray most across it, a
    // tangle on every card of its group. False: the most typical of all.
    bool shareByCoverage = false;
    // Bake smoothing (0..0.3): a hair card's centerline (the strands' median curve) smoothed by a
    // Gaussian over its arc length, sigma this share of the card's length (the ends held), before
    // the card is framed, sized and baked against it: the mesh runs along the curl's axis and the
    // curl itself goes into the texture (the strands drawn across the card as they wind), which a
    // card of a few segments could never follow. 0: the median curve as it is. Not for braids,
    // guides' cards (they follow their guide), tubes or feathers.
    float bakeSmoothing = 0.0f;
    float padding = 0.004f;    // atlas units between textures
    // Feathers: strands with a featherId (Propagate's barbs and kept shafts, told apart by the
    // shaft's featherId and root) are carded per feather: a strip along the shaft of
    // `featherSegments` quads, spanning both vanes in their plane (the shaft off the middle
    // when the vanes differ), its texture the feather's barbs and rachis; a down feather
    // (barbs all around, side 0) a cross of `crossCount` cards along its shaft. Feathers take
    // their cards from `maxCards` first, the shortest going first past it; feathers shorter
    // than `featherMinLength` x the longest make no card. `variations` alike feathers (length,
    // vane outline, asymmetry, barb angle and curl, color) share a texture, each scaled to its
    // own length and mirrored when its longer vane is on the other side (down feathers
    // cluster apart). Auto: feathers per feather, the rest as hair; PerFeather: only the
    // feathers (hair in the input makes no card); PerVane: everything as hair (a card per
    // clumpId, i.e. per vane or split); Off: only the hair (feathers make no card, e.g. for
    // a hair Cards node after the feathers were carded by their own node).
    enum class FeatherMode { Auto, PerFeather, PerVane, Off };
    FeatherMode featherMode = FeatherMode::Auto;
    int featherSegments = 6;
    bool featherSegmentsByLength = true;
    int featherMinSegments = 2;
    float featherFollowBarbs = 0.5f;
    float featherMinLength = 0.0f;
    // A spine down each vaned feather's card: a column of vertices on the shaft (each segment two
    // quads, 4 x featherSegments triangles a card), each half folding out of the vane plane to
    // follow its own vane (lift, droop, a cupped vane, one vane up and the other down), so the
    // card bends along the rachis as the groom's feather does (Card::spine). Off: a flat strip of
    // one quad per segment. Down feathers' crossed cards stay flat either way.
    bool featherSpine = true;
    // Flatten (0..1): each vaned feather's card toward one plane along its shaft (its side the
    // feather's mean) and each spine half toward one fold, so its quads lie flat instead of
    // twisting with the barbs station by station (a twisted quad shows the texture faceted along
    // its diagonal). 0 follows the barbs; 1 a single plane, every quad flat (the Cards node's
    // default since its version 2). The root row then seats as a whole (seatCard's rigid).
    float featherFlatten = 0.0f;
    // Separation: cards closer than a gap to another card, or passing through it, are pushed apart
    // along their normals (separateCards), roots held. The gap is a share of the narrower card's
    // width: `separation` for hair cards (0: none), `featherSeparation` for feather cards (the
    // larger share between a hair and a feather card), in `separationIterations` passes. The
    // texture is baked against the separated final card so it lines up with the mesh.
    float separation = 0.0f;
    float featherSeparation = 0.0f;
    int separationIterations = 8;
};

// Stations along a card its color is kept at (Card::colors), root to tip.
constexpr int kCardColorStations = 8;
// The most a tint lightens a texture (and the scale of its vertex color: 0.5 x the tint, so 0.5
// is none and 1 is kCardTintMax).
constexpr float kCardTintMax = 2.0f;

struct CardMesh {
    std::vector<Vec3f> positions;        // (widthSegments + 1) per station, across the card
    std::vector<Vec3f> normals;
    std::vector<float> u, v;             // shared-variation atlas UVs per vertex
    // Unique, non-overlapping UVs for every card. AO_world uses these so neighbouring cards can
    // occlude one another without changing the reusable variation textures above.
    std::vector<float> worldU, worldV;
    // Per vertex, linear RGB: the color the card's own strands have there over its texture's
    // (Card::colors), 0..kCardTintMax, 1 none. A host multiplies the texture's color by it; the
    // exports carry it as a vertex color of half its value (1 = twice the texture).
    std::vector<std::array<float, 3>> tints;
    // Per vertex, the card's iridescence (Card::iridescence: how much structural color the hair
    // shading mixes in; across a feather's card from its left vane's to its right's); empty when
    // no card has any.
    std::vector<float> iridescence;
    std::vector<std::uint32_t> quads;    // 4 vertex indices per quad

    struct Card {
        std::uint32_t firstVertex = 0;
        int stations = 0;
        float cell[4] = {0, 0, 1, 1};    // atlas cell: u0, v0, u1, v1 (v0 at the root)
        std::vector<Vec3f> center, side, normal;  // per station (side: unit, toward u1)
        std::vector<Vec3f> shading;      // per station: the vertex normal (empty: the card's own)
        // The card at a fixed resolution, whatever `stations` is: the stations above are
        // sampled from it, and its texture (layout, bake) is made from it, so changing the
        // segments only adds or removes edge loops and the UVs stay as they are.
        std::vector<Vec3f> refCenter, refSide, refNormal, refShading;
        std::vector<float> refWidth;
        // Per reference station, how far the card's mesh moved off its strands to clear the cards
        // around it (separateCards; empty: none): the stations carry it, the texture doesn't.
        std::vector<Vec3f> refShift;
        // The card's widest station, used to size its atlas cell and as the bake's stable frame.
        // Hair UV rows are compensated relative to that card's own widest final row, so a
        // tip-only taper leaves the root on its cell boundaries and cannot enter adjacent cells.
        float textureWidth = 0.0f;
        // Width at the reference stations of the card this texture was baked from. For a
        // shared or reapplied cell this can differ from refWidth.
        std::vector<float> textureRefWidth;
        std::vector<float> width;        // per station
        std::vector<std::size_t> strands;  // member strand indices (into `source`)
        int clump = -1;                  // the clump (cluster) the card was made from (-1: a flyaway or braid card)
        int layer = 0;                   // its depth layer in the clump (0 innermost)
        bool flyaway = false;            // a thin card for strands no clump card held
        int braid = -1;                  // the braid it stands for (a Braid node's braidId; -1: none)
        // The feather it stands for: its index among the node's feathers (the cards of a down
        // feather's cross share it); -1: hair.
        int feather = -1;
        // A feather card's spine (CardSettings::featherSpine; across 2, the columns left edge,
        // spine, right edge): the middle column lies on the shaft, `spineOffset` along `side`
        // from `center` (scene units, one place all along, so the rachis bakes straight at
        // u = 0.5 + spineOffset / textureWidth of the unmirrored cell). Each half folds out of the
        // card's plane to follow its vane: its outer edge sits where the flat card has it, lifted
        // along `normal` by its distance from the spine x its fold (the tangent of the half's
        // angle out of the plane; negative: down), so every vertex keeps the flat card's texture
        // coordinate and a barb lying in its folded half shows exactly where it is. The bake
        // projects onto the flat card as ever (across and along), with depth and tangent in each
        // half's own frame, which is what the half's vertex normals shade with. Per station
        // (fold*) and at the fixed resolution (refFold*); right is the half toward +side.
        bool spine = false;
        float spineOffset = 0.0f;
        // Per final/reference station and vane, how far the feather's own outer barbs travel
        // along its curved shaft. Feather-spine rows use the two measured profiles independently
        // so an asymmetric feather's cross edges follow both vane directions.
        std::vector<float> featherBarbShiftRight, featherBarbShiftLeft;
        std::vector<float> refFeatherBarbShiftRight, refFeatherBarbShiftLeft;
        // Normalized positions of the final rows along the reference card. Hair is uniform;
        // feathers distribute rows toward outline changes and the root.
        std::vector<float> stationAlong;
        // Final feather outer-edge samples, equally spaced by each silhouette's physical
        // arc length. The shaft samples solve Follow Barbs against these fixed edge samples.
        std::vector<float> featherEdgeAlongRight, featherEdgeAlongLeft;
        std::vector<float> foldRight, foldLeft, refFoldRight, refFoldLeft;
        int across = 1;                  // quads across
        float curvature = 0.0f;
        // A tube (a braid's: CardSettings::braidCards): its rows wrap this angle (radians) around
        // the center line instead of lying flat across it; 0: a flat card. 2 pi a closed tube (its
        // last column on its first, the texture's seam), less an open one facing `normal` (a
        // cornrow's, open toward the scalp). `width` is its diameter; across the texture is the
        // angle, from -tubeArc / 2 (u0) to tubeArc / 2 (u1) around from `normal` toward `side`.
        float tubeArc = 0.0f;
        // Whether the tube goes all the way round (its arc a full turn, less a rounding): the one
        // answer for the cards, their bake and the atlas.
        bool tubeClosed() const { return tubeArc >= 6.28318530718f - 1e-4f; }
        // A tube's cross-section is an ellipse: `width` across it along `normal`, tubeAspect times
        // that along `side` (a flat braid's: wider than it is deep, turned with the braid). The angle
        // around it is the ellipse's parameter (a point at angle t lies at cos t along the normal's
        // half-axis, sin t along the side's).
        float tubeAspect = 1.0f;
        int braidSection = -1;           // a section's tube: the section of its braid (-1: none)
        // A braid's feed card: flat on the scalp, holding its strands' way in (from their roots to
        // where they join the braid: the Braid node's braidWoven under a half), baked from that
        // part alone.
        bool braidFeed = false;
        // Its base: where the root row's vertices sit (left edge to right, as across the
        // stations), on the scalp its strands grow from, a strand's width above the skin (plus
        // the node's offset), following the scalp under the card (one standing on edge: its
        // lowest vertex there): the stations' row is straight across, bowed and turned with the
        // card, and floated over a curved head or cut into it. The mesh bends from the stations'
        // rows to it over the first tenth of the card; the UVs stay. Empty: the stations' row
        // (no scalp, or strands rooted elsewhere).
        std::vector<Vec3f> base;
        // The card whose texture this one shows (an index into the same list;
        // -1: its own), and whether it shows it mirrored across.
        int variationOf = -1;
        bool mirrored = false;
        // The bake draws one of this many of its strands (thinCardBakes: a texture too crowded to
        // show its strands apart), picked by a hash of each strand's ID (cardStrandKept), so a rebake
        // draws the same ones; the card itself keeps them all. 1: every strand.
        int thinBy = 1;
        // Its root at the cell's top (v1) and its tip at the bottom (v0), as hand-made card
        // atlases lay hair out (the Card Atlas' blocks: card_blocks.h rootAtTop); the bake writes
        // it so (the along direction in its tangent and normal maps turned with it) and its UVs
        // run so. False: the root at v0 (the Cards node's cards).
        bool flipAlong = false;
        // Hair past the card's edges (across it or beyond its tip) left out of the bake, cut where
        // it leaves (the Card Atlas' blocks: their cards are the frame chosen for the hair). False:
        // held inside the cell, squeezed against its edge (the Cards node's cards, sized from
        // their own strands).
        bool clip = false;
        // Its strands' mean color (linear RGB) at kCardColorStations along them, root to tip
        // (a tip blend, bands, feather patterns included), and the same of the strands its texture was baked
        // from (its own, the card's it shares, or the baked atlas entry's: CardAtlas::Entry::colors).
        // Their ratio is the card's tint (CardMesh::tints): textures stay shared, each card
        // shows its own strands' color. Empty: no tint.
        std::vector<std::array<float, 3>> colors, textureColors;
        // Its strands' mean iridescence (FeatherColor's channel, 0-1) on its left and right edges: a
        // feather's left and right vanes' (one vane iridescent, say), else the same both sides.
        // The card's own, not its texture's.
        std::array<float, 2> iridescence{0.0f, 0.0f};
        int node = 0;                    // the Cards node it came from: an index into CardMesh::nodes
        // Per Cards-node coverage fades. Negative means use CardBakeSettings (cards made
        // directly through the core API rather than by a Cards operator).
        float strandsRootFade = -1.0f;
        float featherRootFade = -1.0f;
        // The strands the card was made from, for baking; null: the strands
        // given to bakeCardTextures.
        std::shared_ptr<const StrandSet> source;
    };
    std::vector<Card> cards;
    // The Cards nodes the cards came from, by name (a node inside a compound: "compound/inner";
    // an unnamed one's layer: "#<its index>", see combineCardLayers). The baked atlas and the
    // bake's stale check go by it, so each node keeps its own cells and its own stamp. Empty:
    // one unnamed node (cardNodeOf gives "").
    std::vector<std::string> nodes;
    float padding = 0.004f;              // atlas units between textures (layoutCards)
    int atlasSize = 0;                   // suggested bake resolution (0: none)
    float thinnestStrand = 0.0f;         // the narrowest a strand bakes, in texels (CardBakeSettings::minStrandTexels)
    bool dilate = true;                  // bake values outside coverage: true infinite, false none
    std::size_t vertexCount() const { return positions.size(); }
    std::size_t triangleCount() const { return quads.size() / 2; }
    std::size_t textureCount() const;    // cards with a texture of their own
};

// Pushes apart cards closer than their gap (a share of the narrower card's width: `hairGap` for
// hair cards, `featherGap` for feather cards, between the two kinds the larger), or passing
// through each other, along their normals,
// in `iterations` passes: each pass moves every card along its own normal by one smooth curve
// (held at the root, free from a third of the way along) fitted to what its neighbours ask of its
// stations, so a card bends as a whole and never twists or kinks. A pair keeps the side it is mostly on (a card through another goes to that side).
// Cards of one feather (a down feather's cross) never push each other. Writes Card::refShift and
// samples the stations again. Deterministic: the same cards give the same result.
void separateCards(std::vector<CardMesh::Card>& cards, float hairGap, float featherGap, int iterations);
// The cards of a strand set, without atlas cells or vertices (layoutCards adds
// them). With settings.variations, cards are grouped into that many shared textures.
std::vector<CardMesh::Card> makeCards(const StrandSet& strands, const ScalpMesh* scalp, const CardSettings& settings);
// Groups `cards` into `variations` shared textures (see CardSettings):
// variationOf and mirrored. Strands come from each card's source, else `strands`. `byCoverage`:
// CardSettings::shareByCoverage.
void shareCardTextures(std::vector<CardMesh::Card>& cards, const StrandSet* strands, int variations, bool mirror,
                       bool byCoverage = false);
// The coverage map shareByCoverage groups and picks by: kCardCoverageAcross x kCardCoverageAlong
// cells over the card's texture (across first, root row first), 1 where a strand passes (each a
// line one cell wide), else 0.
constexpr int kCardCoverageAcross = 8, kCardCoverageAlong = 24;
std::vector<float> cardCoverageMap(const CardMesh::Card& card, const StrandSet& strands);

// Strand thinning for crowded textures (the Cards node's thinStrands): a texture whose strands
// lie fewer than `minTexels` texels apart across it (its cell's width in texels at `atlasSize`,
// the cards laid out alone with `padding`, over how many strands cross a row of it on average:
// their summed length over the card's) bakes one in 2, 3 or 4 of them (Card::thinBy: the fewest
// skipped that bring it to `minTexels`, at most 4), else they bake to solid coverage. Hair cards
// with a texture of their own only (not tubes or feathers); the cards themselves keep every
// strand. `minTexels` 0: none thinned. Strands come from each card's source, else `strands`.
struct CardThinning {
    std::size_t strands = 0;   // the strands of the textures (cards with their own)
    std::size_t kept = 0;      // of them, those the bake draws
    std::size_t textures = 0;  // textures thinned
};
CardThinning thinCardBakes(std::vector<CardMesh::Card>& cards, const StrandSet* strands, int atlasSize, float padding,
                           float minTexels);
// Whether the bake draws strand `id` of a card thinned by `thinBy` (Card::thinBy): one in thinBy by
// a hash of the ID, the strands kept at 4 among those kept at 3 and at 2.
bool cardStrandKept(std::uint64_t id, int thinBy);
// Several layers' cards in one list (variation indices follow), each card keeping the Cards
// node it came from (a layer's nodes; an unnamed layer is "#<its index>"). All the layers
// share one atlas and one bake: the atlas size is the largest any layer asks for, the padding
// the smallest.
CardMesh combineCardLayers(const std::vector<std::shared_ptr<const CardMesh>>& layers);
// The name of the Cards node `card` came from ("" when the mesh names none).
const std::string& cardNodeOf(const CardMesh& mesh, const CardMesh::Card& card);

// Each Cards node's share of a laid-out mesh, in the order of mesh.nodes (one unnamed entry
// when it names none): its cards, triangles, textures (cards with a texture of their own) and
// what a bake of them is made from (`bakeHash`: the strands its cards are made of, their
// source, and its cards' vertices), so a bake can tell which nodes changed since.
struct CardNodeSummary {
    std::string node;
    std::size_t cards = 0, triangles = 0, textures = 0;
    std::size_t feathers = 0;  // feathers carded (a down feather's crossed cards count once)
    std::uint64_t bakeHash = 0;
};
std::vector<CardNodeSummary> summarizeCardNodes(const CardMesh& mesh, const StrandSet* strands);
// Packs the cards' textures into the atlas (by their size in the world) and
// builds the vertices, normals, UVs and quads. Rebuilds from scratch.
void layoutCards(CardMesh& mesh, float padding);
// Gives every card its own cell (no shared variations) and rebuilds its vertices and UVs.
// The cards' second, unique UV set (AO_world's: every card its own non-overlapping island), every
// host's card mesh (Maya's, the Blender helper's, the FBX and glTF writers): the bake's worldU/V,
// else the cards laid out again when every card carries its stations (layoutCardsUnique). False,
// `u` and `v` empty, when neither: a mesh made by hand keeps its one atlas.
bool cardsUniqueUVs(const CardMesh& cards, std::vector<float>& u, std::vector<float>& v);
void layoutCardsUnique(CardMesh& mesh, float padding);

// makeCards + layoutCards.
CardMesh buildCards(const StrandSet& strands, const ScalpMesh* scalp, const CardSettings& settings);

// A baked atlas: where each card's texture sits, remembered by the strands the
// card was made of. Cards rebuilt later (guides brushed, the groom re-evaluated)
// take the cell they were baked with, so the maps keep fitting until the next
// bake instead of every rebuild shuffling the atlas. Saved next to the maps as
// JSON.
struct CardAtlas {
    struct Entry {
        std::string node;                    // the Cards node the card came from (CardMesh::nodes)
        std::vector<std::uint64_t> strands;  // IDs of the card's strands
        float cell[4] = {0, 0, 1, 1};        // u0, v0, u1, v1
        bool mirrored = false;
        float textureWidth = 0.0f;           // the card's texture-space width at the bake
        std::vector<float> textureRefWidth;   // baked card's taper, root to tip
        bool flyaway = false;
        bool feather = false;                // a feather's card (a card with no strands in common takes one of its kind)
        // The mean color of the strands the cell was baked from, root to tip (Card::colors):
        // what a card taking the cell tints from. Empty: its own (no tint).
        std::vector<std::array<float, 3>> colors;
    };
    std::vector<Entry> entries;
    bool empty() const { return entries.empty(); }
    std::string toJson() const;
    static CardAtlas fromJson(const std::string& json);  // throws std::runtime_error
};
// The atlas of a laid-out mesh (each card's strands from its source, else `strands`).
CardAtlas captureCardAtlas(const CardMesh& mesh, const StrandSet* strands);
// Gives each card of a laid-out mesh the cell, mirroring and texture width of the entry
// of its own Cards node sharing the most of its strands (none shared: an entry of the same
// kind, by a hash of the card's strands, so it still shows hair) and rebuilds the vertices,
// UVs held inside the cell. Layered Cards nodes card the same strands, so entries are only
// matched within the card's node; a node the bake never saw (added or renamed since) matches
// against every entry. Ties (the cards of a cross hold the same strands) go to an entry no
// card took yet. Returns how many cards matched an entry by shared strands.
std::size_t applyCardAtlas(CardMesh& mesh, const CardAtlas& atlas, const StrandSet* strands);

// How far the strands lie from the cards (how much the cards look like the
// groom): `samples` points along each strand of every card (or of `strands`
// when `allStrands`), each measured to the nearest card surface (past a
// card's edge or ends: to that edge). Sorted ascending, in scene units.
std::vector<float> cardFitDistances(const StrandSet& strands, const CardMesh& cards, int samples = 12,
                                    bool allStrands = false);

struct CardBakeSettings {
    int size = 2048;
    const ScalpMesh* scalp = nullptr;             // root UVs (attribute map); null: zeros
    std::array<float, 3> color = {0.3f, 0.2f, 0.12f};  // linear, for strands without melanin channels
    float strandWidth = 0.0f;                     // scene units; 0: the strands' own (or a fallback)
    // The narrowest a strand bakes, in texels, at full coverage. 0 preserves the upstream Width
    // node exactly: subpixel strands use antialiased fractional coverage and retain their taper.
    // Raise this only when an alpha-tested material deliberately needs minimum solid pixels.
    float minStrandTexels = 0.0f;
    float occlusion = 1.0f;                       // ambient occlusion strength (0: none)
    bool worldOcclusion = false;                  // direct bake mode: one global field from the original groom
    // Texels the values (every map but the coverage) spread past the strands, so mip maps and
    // filtering at the cards' edges don't pull in the empty texels' (mip padding). -1: all the way
    // (two averaged rings, then each empty texel takes its nearest strand texel's values), so
    // neighbouring cards meet halfway and the most mipped-down level still holds the hair's colors.
    int dilate = -1;
    // Share of the card, from its root, over which coverage fades in, so the
    // cards' root ends blend into each other and the scalp instead of reading
    // as edges (0: none).
    float rootFade = 0.06f;
    // Feather cards begin at their shaft root and normally remain opaque there. Kept
    // separate from rootFade so one Cards node can mix hair and feathers.
    float featherRootFade = 0.0f;
    // The strands' colors (linear, the host's rendering space) to linear Rec.709, sRGB's primaries,
    // which an sRGB color map holds: a host that reads the map converts it back to its rendering
    // space (Maya under ACES: ACEScg; a map written with ACEScg's values read as sRGB came out
    // greyer and less red than the groom, issue #33). Identity: the colors are Rec.709 already.
    ColorMatrix colorToRec709 = kIdentityColorMatrix;
};

// Images row 0 at v = 1 (top), `size` square, in Unreal's hair card layout.
struct CardTextures {
    int size = 0;
    std::vector<std::uint8_t> coverage;   // 1 channel: opacity
    std::vector<std::uint8_t> depth;      // 1: distance off the card plane (128: on it, higher: in front)
    // 3: each strand's own direction in card space (x across, y along the card root to tip, z out):
    // a feather's barbs run diagonal to its shaft, and so does their tangent.
    std::vector<std::uint8_t> tangent;
    // 3: the strands' normal as round fibers in card tangent space (x across, y along the card
    // root to tip, z out), with DirectX's green as Unreal reads it (y down: 255 - an OpenGL map's;
    // cardNormalOpenGl turns it for glTF and Unity).
    std::vector<std::uint8_t> normal;
    // 4: root U, root V, seed, coordU (0 root .. 1 tip along each strand: along each barb, from
    // the shaft out, on a feather's card; the gradient along the shaft is the card's own V).
    std::vector<std::uint8_t> attribute;
    std::vector<std::uint8_t> color;      // 3: base color (sRGB)
    std::vector<std::uint8_t> occlusion;  // 1: ambient occlusion (255: open)
    std::vector<std::uint8_t> worldOcclusion;  // 1: low-poly card-to-card AO in CardMesh::worldU/worldV
    // 1: the strands' iridescence (FeatherColor's channel: 255 full); empty when they have none.
    // Written as the Color map's alpha (Unity's: its Mask map's red, the metallic it leaves at 0).
    std::vector<std::uint8_t> iridescence;
};
CardTextures bakeCardTextures(const StrandSet& strands, const CardMesh& cards, const CardBakeSettings& settings);
// The normal map with OpenGL's green (y up), as glTF and Unity read it.
std::vector<std::uint8_t> cardNormalOpenGl(const CardTextures& textures);

// The groom baked onto its scalp (a hair cap): the hair near the skin, seen
// from outside, in the scalp's UVs. Low card LODs leave the skin showing
// between cards; the cap (the scalp, or a copy just above it) textured with
// this shows hair color there instead.
struct ScalpBakeSettings {
    int size = 2048;
    float reach = 0.0f;                           // how far off the skin hair counts; 0: 3% of the scalp's size
    std::array<float, 3> color = {0.3f, 0.2f, 0.12f};  // linear, for strands without melanin channels
    float strandWidth = 0.0f;                     // scene units; 0: the strands' own (or a fallback)
    bool fill = true;                             // spread the color over the whole map (skin between roots, seams)
    ColorMatrix colorToRec709 = kIdentityColorMatrix;  // as CardBakeSettings::colorToRec709
};
struct ScalpTextures {
    int size = 0;
    std::vector<std::uint8_t> color;     // 3: the hair's color there (sRGB), filled everywhere with `fill`
    std::vector<std::uint8_t> coverage;  // 1: how much hair covers the skin (255: none shows)
};
// Throws std::invalid_argument when the scalp has no UVs.
ScalpTextures bakeScalpTextures(const StrandSet& strands, const ScalpMesh& scalp, const ScalpBakeSettings& settings);

// Writes an uncompressed TGA (1 channel: grayscale; 3: RGB; 4: RGBA). Throws std::runtime_error.
void writeTga(const std::string& path, int width, int height, int channels, const std::vector<std::uint8_t>& pixels);

}  // namespace groomlab
