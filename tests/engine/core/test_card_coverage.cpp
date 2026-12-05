// SPDX-License-Identifier: Apache-2.0
// The cards' coverage error (card_coverage.h): each card's strands against its quads in 13
// orthographic views; the display's colors by it.

#include <algorithm>
#include <chrono>
#include <cstdio>

#include <gtest/gtest.h>

#include "groomlab/card_coverage.h"
#include "groomlab/cards.h"
#include "groomlab/display.h"
#include "groomlab/groom.h"
#include "groomlab/groom_session.h"
#include "groomlab/strand_set.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

// A flat sheet of straight strands side by side (x across, y along, z 0): one lock a card holds.
StrandsPtr sheet(int count = 16, float width = 0.4f, float length = 2.0f, float x = 0.0f) {
    auto s = std::make_shared<StrandSet>();
    for (int i = 0; i < count; ++i) {
        const float at = x - 0.5f * width + width * static_cast<float>(i) / static_cast<float>(count - 1);
        std::vector<Vec3f> points;
        for (int k = 0; k <= 12; ++k) points.push_back({at, length * static_cast<float>(k) / 12.0f, 0.0f});
        s->addStrand(static_cast<StrandId>(i + 1), points);
    }
    return s;
}

CardSettings oneCard() {
    CardSettings settings;
    settings.maxCards = 1;
    settings.crossStyle = CardSettings::CrossStyle::Single;
    settings.margin = 0.0f;
    settings.segments = 6;
    return settings;
}

StrandsPtr clumpedFur() {
    GroomData d;
    d.scalp = test::makePlane(16);
    d.graphJson = R"j({"version": 1, "output": "out", "nodes": [
        {"name": "scalp", "type": "Scalp"},
        {"name": "scatter", "type": "Scatter", "params": {"density": 800.0}},
        {"name": "clump", "type": "Clump", "params": {"count": 12, "strength": 0.8}},
        {"name": "out", "type": "Output"}],
      "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"},
        {"from": "scatter", "to": "clump", "input": "strands"},
        {"from": "clump", "to": "out", "input": "strands"}]})j";
    return Groom(d).evaluate(1.0f, 0.0);
}

CardSettings furCards() {
    CardSettings settings;
    settings.segments = 6;
    settings.crossStyle = CardSettings::CrossStyle::Single;
    return settings;
}

// Card c's vertices moved by `f` (each vertex, given the card's row it is in and the row's middle).
template <typename F>
void moveCard(CardMesh& mesh, std::size_t c, F&& f) {
    const CardMesh::Card& card = mesh.cards[c];
    const std::size_t columns = static_cast<std::size_t>(std::max(card.across, 1) + 1);
    for (int k = 0; k < card.stations; ++k) {
        const std::size_t row = card.firstVertex + static_cast<std::size_t>(k) * columns;
        Vec3f middle;
        for (std::size_t e = 0; e < columns; ++e) middle += mesh.positions[row + e];
        middle = middle / static_cast<float>(columns);
        for (std::size_t e = 0; e < columns; ++e) mesh.positions[row + e] = f(mesh.positions[row + e], middle, static_cast<std::size_t>(k));
    }
}

TEST(CardCoverage, ThirteenViewsOneWayEach) {
    const std::vector<Vec3f>& views = cardCoverageViews();
    ASSERT_EQ(views.size(), 13u);
    for (std::size_t a = 0; a < views.size(); ++a) {
        EXPECT_NEAR(views[a].length(), 1.0f, 1e-5f);
        for (std::size_t b = a + 1; b < views.size(); ++b) EXPECT_LT(std::abs(views[a].dot(views[b])), 0.999f);  // no view twice, either way
    }
}

TEST(CardCoverage, ACardExactlyOverItsStrandsScoresNearPerfect) {
    const StrandsPtr s = sheet();
    const CardMesh mesh = buildCards(*s, nullptr, oneCard());
    ASSERT_EQ(mesh.cards.size(), 1u);
    const CardCoverage c = measureCardCoverage(mesh, s.get());
    ASSERT_EQ(c.cards.size(), 1u);
    EXPECT_EQ(c.views, 13);
    EXPECT_EQ(c.resolution, 160);
    // (The card's edges and the strands' lines differ by a pixel's rounding; the views edge-on
    // to the sheet see a line of each.)
    EXPECT_GT(c.cards[0].iou, 0.85f) << c.cards[0].excess << " " << c.cards[0].seeThrough;
    EXPECT_LT(c.cards[0].excess, 0.12f);
    EXPECT_LT(c.cards[0].seeThrough, 0.12f);
    EXPECT_NEAR(c.total.iou, c.cards[0].iou, 1e-6f);  // one card: the groom is it
    EXPECT_TRUE(cardCoverageMatches(c, mesh));
    // Green on the display's ramp.
    const std::array<float, 3> green = cardCoverageColor(c.cards[0].error());
    EXPECT_GT(green[1], green[0]);
}

TEST(CardCoverage, ACardOffItsStrandsScoresWorseAndIsNamedTheWorst) {
    const StrandsPtr s = clumpedFur();
    const auto plane = test::makePlane(16);
    const CardMesh mesh = buildCards(*s, plane.get(), furCards());
    ASSERT_GE(mesh.cards.size(), 8u);
    const CardCoverage before = measureCardCoverage(mesh, s.get());
    // The card most in the middle of the list moved off its strands by twice its width, sideways.
    const std::size_t moved = mesh.cards.size() / 2;
    CardMesh shifted = mesh;
    const CardMesh::Card& card = mesh.cards[moved];
    const float width = *std::max_element(card.width.begin(), card.width.end());
    moveCard(shifted, moved, [&](const Vec3f& p, const Vec3f&, std::size_t k) { return p + card.side[k] * (2.5f * width) + card.normal[k] * (2.5f * width); });
    EXPECT_FALSE(cardCoverageMatches(before, shifted));
    const CardCoverage after = measureCardCoverage(shifted, s.get());
    EXPECT_LT(after.cards[moved].iou, 0.5f * before.cards[moved].iou);
    EXPECT_GT(after.cards[moved].excess, before.cards[moved].excess + 0.3f);
    EXPECT_GT(after.cards[moved].seeThrough, before.cards[moved].seeThrough + 0.3f);
    ASSERT_FALSE(after.worst.empty());
    EXPECT_EQ(after.worst.front(), moved);
    EXPECT_LT(after.total.iou, before.total.iou);
    // The others are as they were (each card is measured on its own).
    for (std::size_t c = 0; c < mesh.cards.size(); ++c) {
        if (c != moved) EXPECT_EQ(after.cards[c].both, before.cards[c].both) << c;
    }
    // The text names it first.
    const std::string text = cardCoverageText(shifted, after);
    EXPECT_NE(text.find("Worst (error): card " + std::to_string(moved)), std::string::npos) << text;
    // Red on the ramp; its vertices red in the display's colors.
    const std::vector<float> colors = cardCoverageVertexColors(shifted, after);
    ASSERT_EQ(colors.size(), shifted.positions.size() * 4);
    const float* red = colors.data() + static_cast<std::size_t>(shifted.cards[moved].firstVertex) * 4;
    EXPECT_GT(red[0], red[1]);
    EXPECT_TRUE(cardCoverageVertexColors(mesh, after).empty());  // not these cards'
}

TEST(CardCoverage, SeeThroughRisesWhenACardIsTooNarrow) {
    const StrandsPtr s = sheet();
    const CardMesh mesh = buildCards(*s, nullptr, oneCard());
    ASSERT_EQ(mesh.cards.size(), 1u);
    const CardCoverage full = measureCardCoverage(mesh, s.get());
    CardMesh narrow = mesh;
    moveCard(narrow, 0, [](const Vec3f& p, const Vec3f& middle, std::size_t) { return middle + (p - middle) * 0.4f; });
    const CardCoverage thin = measureCardCoverage(narrow, s.get());
    EXPECT_GT(thin.cards[0].seeThrough, full.cards[0].seeThrough + 0.3f);
    EXPECT_LT(thin.cards[0].excess, 0.15f);  // what is left of it is over hair
    EXPECT_LT(thin.cards[0].iou, full.cards[0].iou);
    // Too wide: excess rises instead.
    CardMesh wide = mesh;
    moveCard(wide, 0, [](const Vec3f& p, const Vec3f& middle, std::size_t) { return middle + (p - middle) * 2.5f; });
    const CardCoverage broad = measureCardCoverage(wide, s.get(), [] {
        CardCoverageSettings opaque;
        opaque.opacity = false;  // (the texture's map would cut the widened card back to its hair)
        return opaque;
    }());
    EXPECT_GT(broad.cards[0].excess, full.cards[0].excess + 0.3f);
    EXPECT_LT(broad.cards[0].seeThrough, 0.12f);
}

TEST(CardCoverage, ATextureWithLessHairThanTheCardShowsAsExcess) {
    // A sheet with a gap down its middle: the card spans it, its texture (the coverage map) shows
    // hair either side only, so with opacity the gap is no excess, without it it is.
    auto s = std::make_shared<StrandSet>();
    for (int i = 0; i < 16; ++i) {
        const float at = (i < 8 ? -0.3f : 0.1f) + 0.2f * static_cast<float>(i % 8) / 7.0f;
        std::vector<Vec3f> points;
        for (int k = 0; k <= 12; ++k) points.push_back({at, 2.0f * static_cast<float>(k) / 12.0f, 0.0f});
        s->addStrand(static_cast<StrandId>(i + 1), points);
    }
    const CardMesh mesh = buildCards(*s, nullptr, oneCard());
    ASSERT_EQ(mesh.cards.size(), 1u);
    CardCoverageSettings opaque;
    opaque.opacity = false;
    const CardCoverage cut = measureCardCoverage(mesh, s.get());
    const CardCoverage whole = measureCardCoverage(mesh, s.get(), opaque);
    EXPECT_GT(whole.cards[0].excess, cut.cards[0].excess + 0.1f);
}

TEST(CardCoverage, DeterministicRunToRun) {
    const StrandsPtr s = clumpedFur();
    const auto plane = test::makePlane(16);
    const CardMesh mesh = buildCards(*s, plane.get(), furCards());
    const auto t0 = std::chrono::steady_clock::now();
    const CardCoverage a = measureCardCoverage(mesh, s.get());
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[ coverage ] %zu cards, %zu strands: %.1f ms\n", mesh.cards.size(), s->strandCount(), ms);
    for (int run = 0; run < 3; ++run) {
        const CardCoverage b = measureCardCoverage(mesh, s.get());
        ASSERT_EQ(a.cards.size(), b.cards.size());
        for (std::size_t c = 0; c < a.cards.size(); ++c) {
            EXPECT_EQ(a.cards[c].strandPixels, b.cards[c].strandPixels);
            EXPECT_EQ(a.cards[c].cardPixels, b.cards[c].cardPixels);
            EXPECT_EQ(a.cards[c].both, b.cards[c].both);
        }
        EXPECT_EQ(a.total.both, b.total.both);
        EXPECT_EQ(a.total.strandPixels, b.total.strandPixels);
        EXPECT_EQ(a.worst, b.worst);
        EXPECT_EQ(a.cardsDigest, b.cardsDigest);
    }
    // The JSON every host reads.
    const std::string json = cardCoverageJson(mesh, a, 3);
    EXPECT_NE(json.find("\"worst\""), std::string::npos);
    EXPECT_NE(json.find("\"seeThrough\""), std::string::npos);
}

StrandsPtr clumpedHead(float density) {
    GroomData d;
    d.scalp = test::makeSphere(16, 24, 1.0f);
    d.graphJson = std::string(R"j({"version": 1, "output": "out", "nodes": [
        {"name": "scalp", "type": "Scalp"},
        {"name": "scatter", "type": "Scatter", "params": {"density": )j") + std::to_string(density) + R"j(}},
        {"name": "clump", "type": "Clump", "version": 1, "params": {"count": 24, "strength": 0.7}},
        {"name": "out", "type": "Output"}, {"name": "resolution", "type": "Resample", "params": {"segments": 12}}],
      "connections": [{"from": "scalp", "to": "scatter", "input": "scalp"},
        {"from": "scatter", "to": "clump", "input": "strands"},
        {"from": "clump", "to": "out", "input": "strands"}]})j";
    return Groom(d).evaluate(1.0f, 0.0);
}

TEST(CardCoverage, SubCardsCoverAClumpedHeadBetterThanOneCardAClump) {
    // One flat card a loose, round clump leaves much of it uncovered and covers air beside it;
    // cards along the clump's own locks, in two layers, follow it.
    const StrandsPtr s = clumpedHead(40.0f);
    const auto sphere = test::makeSphere(16, 24, 1.0f);
    CardSettings single;
    single.crossStyle = CardSettings::CrossStyle::Single;
    single.fitTwist = 0.0f;
    single.ruffle = 0.0f;
    single.margin = 0.0f;
    CardSettings hero = single;
    hero.cardsPerClump = 4;
    hero.layers = 2;
    hero.fitTwist = 1.0f;
    const CardMesh one = buildCards(*s, sphere.get(), single);
    const CardMesh many = buildCards(*s, sphere.get(), hero);
    const CardCoverage a = measureCardCoverage(one, s.get());
    const CardCoverage b = measureCardCoverage(many, s.get());
    std::printf("[ coverage ] head %zu strands: one a clump %zu cards IoU %.3f excess %.3f see-through %.3f (%.1f ms); "
                "hero %zu cards IoU %.3f excess %.3f see-through %.3f (%.1f ms)\n",
                s->strandCount(), one.cards.size(), a.total.iou, a.total.excess, a.total.seeThrough, a.milliseconds, many.cards.size(),
                b.total.iou, b.total.excess, b.total.seeThrough, b.milliseconds);
    EXPECT_GT(b.total.iou, a.total.iou);
    // The cards' own scores too: their mean.
    auto mean = [](const CardCoverage& c) {
        double sum = 0.0;
        for (const CardCoverageScore& s : c.cards) sum += s.iou;
        return c.cards.empty() ? 0.0 : sum / static_cast<double>(c.cards.size());
    };
    std::printf("[ coverage ] mean card IoU: one a clump %.3f, hero %.3f; worst %.3f / %.3f\n", mean(a), mean(b),
                a.cards[a.worst.front()].iou, b.cards[b.worst.front()].iou);
    // A denser groom: how long the measure takes (on demand only).
    const StrandsPtr dense = clumpedHead(400.0f);
    const CardMesh denseCards = buildCards(*dense, sphere.get(), hero);
    const CardCoverage d = measureCardCoverage(denseCards, dense.get());
    std::printf("[ coverage ] head %zu strands, %zu cards: IoU %.3f (mean card %.3f, worst %.3f), %.1f ms\n", dense->strandCount(),
                denseCards.cards.size(), d.total.iou, mean(d), d.cards[d.worst.front()].iou, d.milliseconds);
}

TEST(CardCoverage, TheCacheMeasuresOnlyWhenAskedAndForOtherCards) {
    const StrandsPtr s = sheet();
    auto mesh = std::make_shared<const CardMesh>(buildCards(*s, nullptr, oneCard()));
    CardCoverageCache cache;
    EXPECT_EQ(cache.update(mesh, s.get(), false), nullptr);  // not asked: nothing measured
    const auto first = cache.update(mesh, s.get(), true);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(cache.update(mesh, s.get(), true), first);  // the same cards: kept
    auto other = std::make_shared<const CardMesh>(*mesh);
    EXPECT_EQ(cache.update(other, s.get(), false), first);  // a stroke: the last kept, not measured
    const auto second = cache.update(other, s.get(), true);
    EXPECT_NE(second, first);
    EXPECT_TRUE(cardCoverageMatches(*second, *other));
}

TEST(CardCoverage, TheCardsDisplayColorsEachCardByItsError) {
    const StrandsPtr s = clumpedFur();
    const auto plane = test::makePlane(16);
    CardMesh mesh = buildCards(*s, plane.get(), furCards());
    const std::size_t moved = 0;
    const CardMesh::Card& card = mesh.cards[moved];
    const float width = *std::max_element(card.width.begin(), card.width.end());
    moveCard(mesh, moved, [&](const Vec3f& p, const Vec3f&, std::size_t k) { return p + card.normal[k] * (3.0f * width); });
    auto cards = std::make_shared<const CardMesh>(mesh);
    auto coverage = std::make_shared<const CardCoverage>(measureCardCoverage(*cards, s.get()));
    const DisplayGeometry plain = cardGeometry(*cards, false);
    EXPECT_TRUE(plain.cardTextures);
    const DisplayGeometry colored = cardGeometry(*cards, false, coverage.get());
    EXPECT_FALSE(colored.cardTextures);  // a lit surface in its vertices' colors
    EXPECT_TRUE(colored.scaleSurface);
    ASSERT_EQ(colored.colors.size(), cards->positions.size() * 4);
    const std::array<float, 3> expected = cardCoverageColor(coverage->cards[moved].error());
    const std::size_t v = cards->cards[moved].firstVertex;
    EXPECT_FLOAT_EQ(colored.colors[v * 4], expected[0]);
    EXPECT_FLOAT_EQ(colored.colors[v * 4 + 1], expected[1]);
    // Through the builder: the Cards item in the error's colors while the display asks for them.
    DisplayBuilder builder;
    DisplayInputs in;
    in.cards = cards;
    in.cardsVersion = 1;
    in.cardCoverage = coverage;
    DisplaySettings settings;
    settings.cardsView = settings.drawCards = true;
    settings.cardCoverage = true;
    const DisplayFrame& frame = builder.update(in, settings);
    const DisplayItem& item = frame.items[static_cast<std::size_t>(DisplayItemId::Cards)];
    ASSERT_TRUE(item.geometry);
    EXPECT_TRUE(item.geometry->scaleSurface);
    settings.cardCoverage = false;
    const DisplayFrame& off = builder.update(in, settings);
    EXPECT_TRUE(off.items[static_cast<std::size_t>(DisplayItemId::Cards)].geometry->cardTextures);
}

}  // namespace
}  // namespace groomlab
