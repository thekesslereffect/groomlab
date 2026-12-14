// SPDX-License-Identifier: Apache-2.0
#pragma once

// How well the cards cover their strands, card by card (the cards' coverage error): every host's
// "Coverage error" display colors each card by it and names the worst, and the card benches read
// the groom's totals. Measured, never optimized: nothing here changes a card.
//
// The groom is drawn from a fixed set of orthographic views round its bounds (cardCoverageViews:
// 13 directions, the faces', the edges' and the corners' of a cube, each one way since a picture
// with no depth test is the same from behind), each `resolution` pixels a side, the same scale for
// every view (the strands' bounds' sphere fills it). In each view each card's strands are drawn (a
// pixel-wide line a segment, the picture closed by a couple of pixels: the lock's outline) and so are
// its quads, where its texture shows hair (the opacity: the coverage map
// of the strands its texture is baked from, cardCoverageMap, its own or the card's it shares, at the
// pixel's UV; a column of the card never thinner than a line, so a card thinner than a pixel still
// shows). No depth test: a card is measured against its own strands only, in every view. Per card,
// over all the views:
// - IoU: pixels both drew over pixels either drew (1 a perfect fit);
// - excess: the share of the card's pixels its strands are not in (card where there is no hair);
// - see-through: the share of its strands' pixels its card is not in (hair the card misses).
// The groom's totals the same of every card's strands against every card (each view's union).
// Deterministic (whole-pixel counts, each card's on its own, the views' summed in order) and run on
// demand only: never by an evaluation or a brush stroke's rebuild.

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "groomlab/cards.h"
#include "groomlab/math.h"

namespace groomlab {

class StrandSet;

struct CardCoverageSettings {
    int resolution = 160;          // pixels a side of each view (the groom's bounds' sphere across it)
    float strandRadius = 0.5f;     // a strand's line, pixels round its middle (0.5: a pixel wide)
    // The strands' picture closed by this many pixels (grown, then shrunk back): the gaps between a
    // lock's neighbouring strands filled, so a card is measured against its lock's outline (its
    // wisp), not against the lines and the gaps between them.
    int closePixels = 2;
    bool opacity = true;           // the cards' quads only where their texture shows hair (false: whole quads)
    // At most this many of a card's strands drawn (an even share of them, by their order; 0: all):
    // past a few hundred a card's strands fill the same pixels.
    int maxStrandsPerCard = 400;
};

// One card's score (or the groom's).
struct CardCoverageScore {
    std::uint64_t strandPixels = 0, cardPixels = 0, both = 0;  // summed over the views
    float iou = 1.0f;         // both / (strands + card - both); 1 when neither drew anything
    float excess = 0.0f;      // (card - both) / card
    float seeThrough = 0.0f;  // (strands - both) / strands
    float error() const { return 1.0f - iou; }
};

struct CardCoverage {
    std::vector<CardCoverageScore> cards;  // as CardMesh::cards
    CardCoverageScore total;               // every card's strands against every card
    std::vector<std::size_t> worst;        // card indices, the highest error first (ties: the lower index)
    int views = 0, resolution = 0;
    std::uint64_t cardsDigest = 0;         // cardCoverageDigest of the cards measured
    double milliseconds = 0.0;             // how long the measure took (not part of the result's meaning)
};

// The views' directions (unit; 13: 3 faces, 6 edges, 4 corners of a cube, one way each).
const std::vector<Vec3f>& cardCoverageViews();

// The cards' coverage error (above). A card's strands come from its source, else `strands`; a card
// with neither scores as no strands. Empty cards: no scores, total IoU 1.
CardCoverage measureCardCoverage(const CardMesh& cards, const StrandSet* strands, const CardCoverageSettings& settings = {});

// What the measure saw of the cards (their vertices, quads and count): a coverage is of the cards
// shown when its cardsDigest equals theirs (cardCoverageMatches).
std::uint64_t cardCoverageDigest(const CardMesh& cards);
bool cardCoverageMatches(const CardCoverage& coverage, const CardMesh& cards);

// The display's ramp, by error (1 - IoU): green up to kCardCoverageGood, yellow between, red from
// kCardCoverageBad on (linear RGB). A flat card well over a dense lock scores about 0.3-0.4 by
// itself (the views that see it edge on see its lock's depth and only its edge), so its error is
// for comparing cards; the groom's total, where the cards cover one another's edges, reads higher.
constexpr float kCardCoverageGood = 0.3f, kCardCoverageBad = 0.7f;
std::array<float, 3> cardCoverageColor(float error);
// Each card's vertices in its card's color (RGBA, alpha 1, 4 floats a vertex of `cards`); empty when
// the coverage is not of these cards.
std::vector<float> cardCoverageVertexColors(const CardMesh& cards, const CardCoverage& coverage);

// The numbers as every host shows them. JSON: {"cards", "views", "resolution", "ms", "total": {iou,
// excess, seeThrough, error}, "good", "fair", "bad" (cards by the ramp's bands), "worst": [{card,
// node, kind (hair, flyaway, feather, braid, tube), iou, excess, seeThrough, error}] (up to
// `worst`)}. Text: two lines, the totals and the worst cards ("card 12 (cards) 0.62", ...).
std::string cardCoverageJson(const CardMesh& cards, const CardCoverage& coverage, int worst = 5);
std::string cardCoverageText(const CardMesh& cards, const CardCoverage& coverage, int worst = 3);

// A host's last coverage, measured again only when asked and the cards are others than it measured
// (by pointer: a rebuild makes new cards). Thread-safe.
class CardCoverageCache {
public:
    // `measure`: measure `cards` now unless the last result is theirs. Returns the last result (null:
    // none yet), which may be of other cards (cardCoverageMatches tells).
    std::shared_ptr<const CardCoverage> update(const std::shared_ptr<const CardMesh>& cards, const StrandSet* strands,
                                               bool measure, const CardCoverageSettings& settings = {});
    std::shared_ptr<const CardCoverage> last() const;
    void clear();

private:
    mutable std::mutex mutex_;
    std::shared_ptr<const CardMesh> cards_;
    std::shared_ptr<const CardCoverage> coverage_;
};

}  // namespace groomlab
